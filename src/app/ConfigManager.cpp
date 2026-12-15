#include "app/ConfigManager.h"
#include "utils/Logger.h"
#include "utils/SimpleJson.h"
#include "utils/Win32Helpers.h"

#include <windows.h>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>

namespace litedock {

namespace {

std::wstring ReadRegString(HKEY hKey, const wchar_t* valueName) {
    DWORD type = 0;
    DWORD bytes = 0;
    if (RegQueryValueExW(hKey, valueName, nullptr, &type, nullptr, &bytes) != ERROR_SUCCESS) {
        return {};
    }
    if (type != REG_SZ && type != REG_EXPAND_SZ) return {};
    std::wstring out(bytes / sizeof(wchar_t), L'\0');
    if (RegQueryValueExW(hKey, valueName, nullptr, &type, reinterpret_cast<LPBYTE>(out.data()), &bytes) != ERROR_SUCCESS) {
        return {};
    }
    while (!out.empty() && out.back() == L'\0') out.pop_back();
    return out;
}

int ReadRegInt(HKEY hKey, const wchar_t* valueName, int defVal) {
    DWORD type = 0;
    DWORD bytes = 0;
    if (RegQueryValueExW(hKey, valueName, nullptr, &type, nullptr, &bytes) != ERROR_SUCCESS) {
        return defVal;
    }
    if (type == REG_DWORD && bytes == sizeof(DWORD)) {
        DWORD val = 0;
        RegQueryValueExW(hKey, valueName, nullptr, nullptr, reinterpret_cast<LPBYTE>(&val), &bytes);
        return static_cast<int>(val);
    }
    if (type == REG_SZ) {
        std::wstring s = ReadRegString(hKey, valueName);
        try {
            return std::stoi(s);
        } catch (...) {
            return defVal;
        }
    }
    return defVal;
}

std::string KindToString(DockItemKind k) {
    switch (k) {
        case DockItemKind::StartMenu: return "start_menu";
        case DockItemKind::PinnedApp: return "app";
        case DockItemKind::Separator: return "separator";
        case DockItemKind::TrayToggle: return "tray_toggle";
        default: return "app";
    }
}

DockItemKind StringToKind(const std::string& s) {
    if (s == "start_menu") return DockItemKind::StartMenu;
    if (s == "separator") return DockItemKind::Separator;
    if (s == "tray_toggle") return DockItemKind::TrayToggle;
    return DockItemKind::PinnedApp;
}

} // namespace

ConfigManager::ConfigManager(std::wstring configPath)
    : configPath_(std::move(configPath)) {}

void ConfigManager::ResolveItemExePath(DockItem& item) {
    if (item.kind != DockItemKind::PinnedApp || item.targetPath.empty()) {
        item.resolvedExePath.clear();
        return;
    }
    std::wstring lower = NormalizePathLower(item.targetPath);
    if (lower.size() > 4 && lower.substr(lower.size() - 4) == L".lnk") {
        ShortcutInfo info;
        if (ResolveShortcut(item.targetPath, info)) {
            item.resolvedExePath = NormalizePathLower(info.targetPath);
            if (item.arguments.empty()) item.arguments = info.arguments;
            if (item.workingDir.empty()) item.workingDir = info.workingDir;
            return;
        }
    }
    item.resolvedExePath = lower;
}

bool ConfigManager::Load(DockConfig& config) {
    std::ifstream ifs(configPath_, std::ios::binary);
    if (!ifs) {
        Logger::Info(L"config.json not found, importing from Nexus registry...");
        if (!ImportFromNexusRegistry(config) || config.pinnedItems.empty()) {
            PopulateFallbackItems(config);
        }
        Save(config);
        return true;
    }

    std::ostringstream ss;
    ss << ifs.rdbuf();
    JsonValue root;
    if (!JsonValue::Parse(ss.str(), root) || !root.IsObject()) {
        Logger::Error(L"Failed to parse config.json, using fallback.");
        PopulateFallbackItems(config);
        return false;
    }

    if (auto* v = root.Find("iconSize")) config.iconSize = static_cast<float>(v->AsDouble(32.0));
    if (auto* v = root.Find("magnifiedSize")) config.magnifiedSize = static_cast<float>(v->AsDouble(43.0));
    if (auto* v = root.Find("iconSpacing")) config.iconSpacing = static_cast<float>(v->AsDouble(12.0));
    if (auto* v = root.Find("reflectionRatio")) config.reflectionRatio = static_cast<float>(v->AsDouble(0.60));
    if (auto* v = root.Find("showReflection")) config.showReflection = v->AsBool(true);
    if (auto* v = root.Find("showBackground")) config.showBackground = v->AsBool(false);
    if (auto* v = root.Find("backgroundAlpha")) config.backgroundAlpha = static_cast<float>(v->AsDouble(0.28));
    if (auto* v = root.Find("flashColor"); v && v->IsString() && !v->AsString().empty()) {
        config.flashColor = v->AsString();
    }
    if (auto* v = root.Find("xOffsetPercent")) config.xOffsetPercent = static_cast<float>(v->AsDouble(0.0));
    if (auto* v = root.Find("bottomEdgeOffset")) config.bottomEdgeOffset = v->AsInt(0);

    if (auto* v = root.Find("autoHideOnMaximized")) config.autoHideOnMaximized = v->AsBool(true);
    if (auto* v = root.Find("hideOnFullscreen")) config.hideOnFullscreen = v->AsBool(true);
    if (auto* v = root.Find("edgeSummonWhenHidden")) config.edgeSummonWhenHidden = v->AsBool(false);
    if (auto* v = root.Find("swipeEdgeActivation")) config.swipeEdgeActivation = v->AsBool(true);
    if (auto* v = root.Find("keepVisibleOnShowDesktop")) config.keepVisibleOnShowDesktop = v->AsBool(true);
    if (auto* v = root.Find("singleInstanceLaunch")) config.singleInstanceLaunch = v->AsBool(true);
    if (auto* v = root.Find("lockIcons")) config.lockIcons = v->AsBool(true);
    if (auto* v = root.Find("showRunningApps")) config.showRunningApps = v->AsBool(true);
    if (auto* v = root.Find("showWindowPreview")) config.showWindowPreview = v->AsBool(true);
    if (auto* v = root.Find("monitorIndex")) config.monitorIndex = v->AsInt(-1);

    if (auto* v = root.Find("hideSystemTaskbar")) config.hideSystemTaskbar = v->AsBool(false);
    if (auto* v = root.Find("trayAutoRehideMs")) config.trayAutoRehideMs = v->AsInt(900);

    // Clamp numeric values so malformed manual edits in config.json can never push Dock off-screen or break layout
    auto safeFloat = [](float val, float lo, float hi, float def) {
        if (!std::isfinite(val)) return def;
        return std::clamp(val, lo, hi);
    };
    config.iconSize = safeFloat(config.iconSize, 20.0f, 96.0f, 32.0f);
    config.magnifiedSize = safeFloat(config.magnifiedSize, config.iconSize, 128.0f, std::max(41.0f, config.iconSize));
    config.iconSpacing = safeFloat(config.iconSpacing, 2.0f, 48.0f, 17.0f);
    config.reflectionRatio = safeFloat(config.reflectionRatio, 0.0f, 1.0f, 0.60f);
    config.backgroundAlpha = safeFloat(config.backgroundAlpha, 0.05f, 0.95f, 0.28f);
    config.xOffsetPercent = safeFloat(config.xOffsetPercent, -100.0f, 100.0f, 0.0f);
    config.bottomEdgeOffset = std::clamp(config.bottomEdgeOffset, -32, 240);
    config.trayAutoRehideMs = std::clamp(config.trayAutoRehideMs, 250, 10000);

    config.pinnedItems.clear();
    if (auto* arr = root.Find("pinnedItems"); arr && arr->IsArray()) {
        for (const auto& entry : arr->AsArray()) {
            if (!entry.IsObject()) continue;
            DockItem item;
            if (auto* k = entry.Find("kind")) item.kind = StringToKind(k->AsString());
            if (auto* l = entry.Find("label")) item.label = Utf8ToWide(l->AsString());
            if (auto* p = entry.Find("targetPath")) item.targetPath = Utf8ToWide(p->AsString());
            if (auto* a = entry.Find("arguments")) item.arguments = Utf8ToWide(a->AsString());
            if (auto* w = entry.Find("workingDir")) item.workingDir = Utf8ToWide(w->AsString());
            if (auto* i = entry.Find("customIconPath")) item.customIconPath = Utf8ToWide(i->AsString());
            if (auto* u = entry.Find("aumid")) item.aumid = Utf8ToWide(u->AsString());
            ResolveItemExePath(item);
            config.pinnedItems.push_back(std::move(item));
        }
    }

    if (config.pinnedItems.empty()) {
        PopulateFallbackItems(config);
    }
    return true;
}

bool ConfigManager::Save(const DockConfig& config) const {
    JsonValue root = JsonValue::Object{};
    root["iconSize"] = config.iconSize;
    root["magnifiedSize"] = config.magnifiedSize;
    root["iconSpacing"] = config.iconSpacing;
    root["reflectionRatio"] = config.reflectionRatio;
    root["showReflection"] = config.showReflection;
    root["showBackground"] = config.showBackground;
    root["backgroundAlpha"] = config.backgroundAlpha;
    root["flashColor"] = config.flashColor;
    root["xOffsetPercent"] = config.xOffsetPercent;
    root["bottomEdgeOffset"] = config.bottomEdgeOffset;

    root["autoHideOnMaximized"] = config.autoHideOnMaximized;
    root["hideOnFullscreen"] = config.hideOnFullscreen;
    root["edgeSummonWhenHidden"] = config.edgeSummonWhenHidden;
    root["swipeEdgeActivation"] = config.swipeEdgeActivation;
    root["keepVisibleOnShowDesktop"] = config.keepVisibleOnShowDesktop;
    root["singleInstanceLaunch"] = config.singleInstanceLaunch;
    root["lockIcons"] = config.lockIcons;
    root["showRunningApps"] = config.showRunningApps;
    root["showWindowPreview"] = config.showWindowPreview;
    root["monitorIndex"] = config.monitorIndex;

    root["hideSystemTaskbar"] = config.hideSystemTaskbar;
    root["trayAutoRehideMs"] = config.trayAutoRehideMs;

    JsonValue::Array items;
    for (const auto& item : config.pinnedItems) {
        JsonValue obj = JsonValue::Object{};
        obj["kind"] = KindToString(item.kind);
        obj["label"] = WideToUtf8(item.label);
        if (!item.targetPath.empty()) obj["targetPath"] = WideToUtf8(item.targetPath);
        if (!item.arguments.empty()) obj["arguments"] = WideToUtf8(item.arguments);
        if (!item.workingDir.empty()) obj["workingDir"] = WideToUtf8(item.workingDir);
        if (!item.customIconPath.empty()) obj["customIconPath"] = WideToUtf8(item.customIconPath);
        if (!item.aumid.empty()) obj["aumid"] = WideToUtf8(item.aumid);
        items.push_back(std::move(obj));
    }
    root["pinnedItems"] = std::move(items);

    std::ofstream ofs(configPath_, std::ios::binary | std::ios::trunc);
    if (!ofs) {
        Logger::Error(L"Failed to write config.json");
        return false;
    }
    std::string dump = root.Dump(2);
    ofs.write(dump.data(), static_cast<std::streamsize>(dump.size()));
    return true;
}

bool ConfigManager::ImportFromNexusRegistry(DockConfig& config) const {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\WinSTEP2000\\NeXuS\\Docks", 0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return false;
    }

    int count = ReadRegInt(hKey, L"DockNoItems1", -1);
    if (count < 0 || count > 64) {
        RegCloseKey(hKey);
        return false;
    }

    int iconSize = ReadRegInt(hKey, L"DockIconSize1", 32);
    int magPixels = ReadRegInt(hKey, L"DockMagPixels1", 43);
    int spacing = ReadRegInt(hKey, L"DockIconSpacing1", 12);
    int align = ReadRegInt(hKey, L"DockAlignment1", -4);
    int refl = ReadRegInt(hKey, L"DockReflectionSize1", 153);

    if (iconSize >= 20 && iconSize <= 96) config.iconSize = static_cast<float>(iconSize);
    if (magPixels >= iconSize && magPixels <= 128) config.magnifiedSize = static_cast<float>(magPixels);
    if (spacing >= 2 && spacing <= 48) config.iconSpacing = static_cast<float>(spacing);
    config.xOffsetPercent = static_cast<float>(align);
    config.reflectionRatio = static_cast<float>(refl) / 255.0f;
    if (config.reflectionRatio < 0.0f) config.reflectionRatio = 0.0f;
    if (config.reflectionRatio > 1.0f) config.reflectionRatio = 1.0f;

    config.pinnedItems.clear();
    for (int i = 0; i <= count; ++i) {
        std::wstring idx = std::to_wstring(i);
        std::wstring label = ReadRegString(hKey, (L"1Label" + idx).c_str());
        std::wstring path = ReadRegString(hKey, (L"1Path" + idx).c_str());
        std::wstring iconPath = ReadRegString(hKey, (L"1IconPath" + idx).c_str());
        std::wstring startPath = ReadRegString(hKey, (L"1StartPath" + idx).c_str());

        if (path.empty() && label.empty()) continue;

        DockItem item;
        item.label = label;
        item.customIconPath = iconPath;
        item.workingDir = startPath;

        if (path == L"*20") {
            item.kind = DockItemKind::StartMenu;
            if (item.label.empty()) item.label = L"开始菜单";
        } else {
            item.kind = DockItemKind::PinnedApp;
            item.targetPath = path;
            ResolveItemExePath(item);
        }
        config.pinnedItems.push_back(std::move(item));
    }

    RegCloseKey(hKey);
    Logger::Info(L"Imported " + std::to_wstring(config.pinnedItems.size()) + L" items from Nexus registry.");
    return !config.pinnedItems.empty();
}

void ConfigManager::PopulateFallbackItems(DockConfig& config) {
    config.pinnedItems.clear();
    // Unlock icons on brand-new installations so users can immediately drag apps onto the Dock
    config.lockIcons = false;
    config.xOffsetPercent = 0.0f;

    DockItem start;
    start.kind = DockItemKind::StartMenu;
    start.label = L"开始菜单";
    config.pinnedItems.push_back(std::move(start));

    auto addIfExists = [&](const wchar_t* label, const std::wstring& path) {
        if (path.empty()) return;
        DWORD attr = GetFileAttributesW(path.c_str());
        if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY)) return;
        DockItem item;
        item.kind = DockItemKind::PinnedApp;
        item.label = label;
        item.targetPath = path;
        ResolveItemExePath(item);
        config.pinnedItems.push_back(std::move(item));
    };

    addIfExists(L"文件资源管理器", L"C:\\Windows\\explorer.exe");
    addIfExists(L"Microsoft Edge", L"C:\\Program Files (x86)\\Microsoft\\Edge\\Application\\msedge.exe");
    addIfExists(L"记事本", L"C:\\Windows\\System32\\notepad.exe");

    wchar_t wtPath[MAX_PATH * 2] = {};
    if (ExpandEnvironmentStringsW(L"%LOCALAPPDATA%\\Microsoft\\WindowsApps\\wt.exe", wtPath, MAX_PATH * 2) > 0 &&
        GetFileAttributesW(wtPath) != INVALID_FILE_ATTRIBUTES) {
        addIfExists(L"终端", wtPath);
    } else {
        addIfExists(L"PowerShell", L"C:\\Windows\\System32\\WindowsPowerShell\\v1.0\\powershell.exe");
    }
}

} // namespace litedock
