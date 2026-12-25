#include "core/IconCache.h"
#include "utils/Logger.h"
#include "utils/Win32Helpers.h"

#include <commctrl.h>
#include <commoncontrols.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <algorithm>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace litedock {

namespace {
constexpr UINT kCachedIconMaxDim = 96; // Crisp even at 150% DPI magnified 43 DIP (~65 px)
}

bool IconCache::Initialize(ID2D1RenderTarget* renderTarget, IWICImagingFactory* wicFactory) {
    renderTarget_ = renderTarget;
    wicFactory_ = wicFactory;
    cache_.clear();
    return renderTarget_ != nullptr && wicFactory_ != nullptr;
}

void IconCache::Clear() {
    cache_.clear();
}

ID2D1Bitmap* IconCache::GetIcon(const DockItem& item) {
    if (!renderTarget_ || !wicFactory_) return nullptr;
    if (item.kind == DockItemKind::Separator || item.kind == DockItemKind::TrayToggle) {
        return nullptr;
    }

    std::wstring cacheKey;
    const bool isPackagedAumid = (!item.aumid.empty() && item.aumid.find(L'!') != std::wstring::npos);
    if (!item.customIconPath.empty()) {
        cacheKey = L"img:" + NormalizePathLower(item.customIconPath);
    } else if (item.kind == DockItemKind::StartMenu) {
        return nullptr;
    } else if (isPackagedAumid) {
        cacheKey = L"aumid:" + ToLower(item.aumid);
    } else if (item.kind == DockItemKind::PinnedApp && !item.targetPath.empty()) {
        cacheKey = L"path:" + NormalizePathLower(item.targetPath);
    } else if (!item.aumid.empty()) {
        cacheKey = L"aumid:" + ToLower(item.aumid);
    } else if (item.kind == DockItemKind::RunningApp && !item.resolvedExePath.empty()) {
        // Use stable groupKey (includes #aux# hash for WeChat preview windows) so each distinct window gets its own icon
        cacheKey = L"run:" + item.resolvedExePath;
    } else if (!item.targetPath.empty()) {
        cacheKey = L"path:" + NormalizePathLower(item.targetPath);
    } else if (!item.resolvedExePath.empty()) {
        cacheKey = L"exe:" + item.resolvedExePath;
    } else if (!item.windows.empty()) {
        cacheKey = L"hwnd:" + std::to_wstring(reinterpret_cast<uintptr_t>(item.windows.front()));
    } else {
        return nullptr;
    }

    auto it = cache_.find(cacheKey);
    if (it != cache_.end()) {
        return it->second.Get();
    }

    ComPtr<ID2D1Bitmap> bmp;
    if (!item.customIconPath.empty() && FileExists(item.customIconPath)) {
        bmp = LoadFromImageFile(item.customIconPath);
        if (!bmp) {
            bmp = LoadFromShellPath(item.customIconPath);
        }
    }
    if (!bmp && !item.aumid.empty()) {
        bmp = LoadFromAumid(item.aumid);
    }
    if (!bmp && !item.windows.empty() && item.kind == DockItemKind::RunningApp) {
        // Prefer real window icon for dynamic apps when not UWP (catches apps whose exe lacks an embedded icon)
        bmp = LoadFromWindowHandle(item.windows.front());
    }
    if (!bmp && !item.targetPath.empty()) {
        bmp = LoadFromShellPath(item.targetPath);
    }
    if (!bmp && !item.resolvedExePath.empty() && item.resolvedExePath != NormalizePathLower(item.targetPath)) {
        bmp = LoadFromShellPath(item.resolvedExePath);
    }
    if (!bmp && !item.windows.empty()) {
        bmp = LoadFromWindowHandle(item.windows.front());
    }

    cache_[cacheKey] = bmp;
    return bmp.Get();
}

ComPtr<ID2D1Bitmap> IconCache::CreateBitmapFromHBitmap(HBITMAP hBmp) {
    if (!hBmp || !renderTarget_) return nullptr;

    BITMAP bm = {};
    if (GetObjectW(hBmp, sizeof(bm), &bm) == 0 || bm.bmWidth <= 0 || bm.bmHeight <= 0) {
        return nullptr;
    }

    const UINT w = static_cast<UINT>(bm.bmWidth);
    const UINT h = static_cast<UINT>(bm.bmHeight);
    std::vector<uint8_t> pixels(static_cast<size_t>(w) * h * 4);

    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = static_cast<LONG>(w);
    bi.bmiHeader.biHeight = -static_cast<LONG>(h); // Top-down DIB
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    HDC hdc = GetDC(nullptr);
    int rows = GetDIBits(hdc, hBmp, 0, h, pixels.data(), &bi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, hdc);
    if (rows == 0) return nullptr;

    bool hasAlpha = false;
    for (size_t i = 3; i < pixels.size(); i += 4) {
        if (pixels[i] != 0) {
            hasAlpha = true;
            break;
        }
    }

    if (!hasAlpha) {
        for (size_t i = 3; i < pixels.size(); i += 4) {
            pixels[i] = 255;
        }
    } else {
        // Premultiply alpha for Direct2D
        for (size_t i = 0; i < pixels.size(); i += 4) {
            uint32_t a = pixels[i + 3];
            pixels[i + 0] = static_cast<uint8_t>((pixels[i + 0] * a + 127) / 255);
            pixels[i + 1] = static_cast<uint8_t>((pixels[i + 1] * a + 127) / 255);
            pixels[i + 2] = static_cast<uint8_t>((pixels[i + 2] * a + 127) / 255);
        }
    }

    D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));

    ComPtr<ID2D1Bitmap> d2dBmp;
    HRESULT hr = renderTarget_->CreateBitmap(D2D1::SizeU(w, h), pixels.data(), w * 4, &props, &d2dBmp);
    return SUCCEEDED(hr) ? d2dBmp : nullptr;
}

ComPtr<ID2D1Bitmap> IconCache::LoadFromAumid(const std::wstring& aumid) {
    if (aumid.empty()) return nullptr;
    std::wstring parsingName = L"shell:AppsFolder\\" + aumid;
    ComPtr<IShellItemImageFactory> factory;
    if (FAILED(SHCreateItemFromParsingName(parsingName.c_str(), nullptr, IID_PPV_ARGS(&factory)))) {
        return nullptr;
    }

    HBITMAP hBmp = nullptr;
    SIZE sz = {static_cast<LONG>(kCachedIconMaxDim), static_cast<LONG>(kCachedIconMaxDim)};
    HRESULT hr = factory->GetImage(sz, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &hBmp);
    if (FAILED(hr) || !hBmp) {
        hr = factory->GetImage(sz, SIIGBF_BIGGERSIZEOK, &hBmp);
    }
    if (SUCCEEDED(hr) && hBmp) {
        auto bmp = CreateBitmapFromHBitmap(hBmp);
        DeleteObject(hBmp);
        return bmp;
    }
    return nullptr;
}

ComPtr<ID2D1Bitmap> IconCache::CreateBitmapFromWicSource(IWICBitmapSource* source) {
    if (!source || !renderTarget_ || !wicFactory_) return nullptr;

    IWICBitmapSource* current = source;
    ComPtr<IWICBitmapScaler> scaler;

    UINT w = 0, h = 0;
    if (SUCCEEDED(source->GetSize(&w, &h)) && (w > kCachedIconMaxDim || h > kCachedIconMaxDim)) {
        float ratio = static_cast<float>(kCachedIconMaxDim) / static_cast<float>(std::max(w, h));
        UINT nw = std::max(1u, static_cast<UINT>(w * ratio + 0.5f));
        UINT nh = std::max(1u, static_cast<UINT>(h * ratio + 0.5f));
        if (SUCCEEDED(wicFactory_->CreateBitmapScaler(&scaler)) &&
            SUCCEEDED(scaler->Initialize(source, nw, nh, WICBitmapInterpolationModeFant))) {
            current = scaler.Get();
        }
    }

    ComPtr<IWICFormatConverter> converter;
    if (FAILED(wicFactory_->CreateFormatConverter(&converter))) return nullptr;

    HRESULT hr = converter->Initialize(
        current,
        GUID_WICPixelFormat32bppPBGRA,
        WICBitmapDitherTypeNone,
        nullptr,
        0.0f,
        WICBitmapPaletteTypeMedianCut);
    if (FAILED(hr)) return nullptr;

    ComPtr<ID2D1Bitmap> d2dBmp;
    if (FAILED(renderTarget_->CreateBitmapFromWicBitmap(converter.Get(), nullptr, &d2dBmp))) {
        return nullptr;
    }
    return d2dBmp;
}

ComPtr<ID2D1Bitmap> IconCache::LoadFromImageFile(const std::wstring& filePath) {
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wicFactory_->CreateDecoderFromFilename(
            filePath.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder))) {
        return nullptr;
    }

    // For multi-frame .ico files, pick the highest-resolution frame for crisp rendering
    UINT frameCount = 1;
    decoder->GetFrameCount(&frameCount);
    ComPtr<IWICBitmapFrameDecode> bestFrame;
    uint64_t bestArea = 0;
    for (UINT i = 0; i < frameCount; ++i) {
        ComPtr<IWICBitmapFrameDecode> f;
        if (SUCCEEDED(decoder->GetFrame(i, &f)) && f) {
            UINT w = 0, h = 0;
            f->GetSize(&w, &h);
            uint64_t area = static_cast<uint64_t>(w) * static_cast<uint64_t>(h);
            if (!bestFrame || area >= bestArea) {
                bestFrame = f;
                bestArea = area;
            }
        }
    }
    if (!bestFrame) return nullptr;
    return CreateBitmapFromWicSource(bestFrame.Get());
}

ComPtr<ID2D1Bitmap> IconCache::CreateBitmapFromHIcon(HICON hIcon) {
    if (!hIcon || !wicFactory_) return nullptr;
    ComPtr<IWICBitmap> wicBmp;
    if (FAILED(wicFactory_->CreateBitmapFromHICON(hIcon, &wicBmp))) {
        return nullptr;
    }
    return CreateBitmapFromWicSource(wicBmp.Get());
}

ComPtr<ID2D1Bitmap> IconCache::LoadFromExecutableDirect(const std::wstring& path, int iconIndex) {
    if (path.empty() || !FileExists(path)) return nullptr;

    std::wstring lower = ToLower(path);
    auto hasExt = [&](const wchar_t* ext) {
        size_t elen = wcslen(ext);
        return lower.size() > elen && lower.compare(lower.size() - elen, elen, ext) == 0;
    };
    if (!hasExt(L".exe") && !hasExt(L".dll")) {
        return nullptr;
    }

    // Pure Win32 PE icon resource extraction: zero Shell32 COM, zero third-party Shell Extensions loaded!
    HICON hIcon = nullptr;
    UINT iconId = 0;
    UINT extracted = PrivateExtractIconsW(path.c_str(), iconIndex, 64, 64, &hIcon, &iconId, 1, LR_DEFAULTCOLOR);
    if (extracted == 0 || extracted == 0xFFFFFFFF || !hIcon) {
        hIcon = nullptr;
        extracted = PrivateExtractIconsW(path.c_str(), iconIndex, 48, 48, &hIcon, &iconId, 1, LR_DEFAULTCOLOR);
    }
    if (extracted > 0 && extracted != 0xFFFFFFFF && hIcon) {
        auto bmp = CreateBitmapFromHIcon(hIcon);
        DestroyIcon(hIcon);
        if (bmp) return bmp;
    }
    return nullptr;
}

ComPtr<ID2D1Bitmap> IconCache::LoadFromShellPath(const std::wstring& path) {
    if (path.empty()) return nullptr;

    // 1. Prefer pure Win32 / WIC extraction to avoid loading third-party Shell Extensions into LiteDock
    std::wstring lower = ToLower(path);
    auto hasExt = [&](const wchar_t* ext) {
        size_t elen = wcslen(ext);
        return lower.size() > elen && lower.compare(lower.size() - elen, elen, ext) == 0;
    };

    if (hasExt(L".exe") || hasExt(L".dll")) {
        if (auto bmp = LoadFromExecutableDirect(path, 0)) {
            return bmp;
        }
    } else if (hasExt(L".ico") || hasExt(L".png") || hasExt(L".bmp") || hasExt(L".jpg") || hasExt(L".jpeg")) {
        if (auto bmp = LoadFromImageFile(path)) {
            return bmp;
        }
    } else if (hasExt(L".lnk")) {
        ShortcutInfo info;
        if (ResolveShortcut(path, info)) {
            if (!info.iconPath.empty()) {
                wchar_t expanded[MAX_PATH * 2] = {};
                std::wstring iconFile = info.iconPath;
                if (ExpandEnvironmentStringsW(info.iconPath.c_str(), expanded, MAX_PATH * 2) > 0) {
                    iconFile = expanded;
                }
                if (auto bmp = LoadFromExecutableDirect(iconFile, info.iconIndex)) {
                    return bmp;
                }
                if (FileExists(iconFile)) {
                    if (auto bmp = LoadFromImageFile(iconFile)) {
                        return bmp;
                    }
                }
            }
            if (!info.targetPath.empty()) {
                if (auto bmp = LoadFromExecutableDirect(info.targetPath, 0)) {
                    return bmp;
                }
            }
        }
    }

    // 2. Fallback to lightweight shared system ImageList (48px EXTRALARGE / 256px JUMBO) for non-PE/virtual targets
    SHFILEINFOW sfi = {};
    if (SHGetFileInfoW(path.c_str(), 0, &sfi, sizeof(sfi), SHGFI_SYSICONINDEX)) {
        // Try SHIL_EXTRALARGE (48x48) first; on 150% DPI Win11 this is crisp and avoids 256px jumbo padding issues
        int listSizes[] = {SHIL_EXTRALARGE, SHIL_JUMBO};
        for (int ilType : listSizes) {
            ComPtr<IImageList> imgList;
            if (SUCCEEDED(SHGetImageList(ilType, IID_PPV_ARGS(&imgList)))) {
                HICON hIcon = nullptr;
                if (SUCCEEDED(imgList->GetIcon(sfi.iIcon, ILD_TRANSPARENT, &hIcon)) && hIcon) {
                    auto bmp = CreateBitmapFromHIcon(hIcon);
                    DestroyIcon(hIcon);
                    if (bmp) return bmp;
                }
            }
        }
    }

    // Fallback to classic SHGetFileInfoW
    SHFILEINFOW sfi2 = {};
    if (SHGetFileInfoW(path.c_str(), 0, &sfi2, sizeof(sfi2), SHGFI_ICON | SHGFI_LARGEICON) && sfi2.hIcon) {
        auto bmp = CreateBitmapFromHIcon(sfi2.hIcon);
        DestroyIcon(sfi2.hIcon);
        return bmp;
    }
    return nullptr;
}

ComPtr<ID2D1Bitmap> IconCache::LoadFromWindowHandle(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return nullptr;

    HICON hIcon = nullptr;
    DWORD_PTR result = 0;
    if (SendMessageTimeoutW(hwnd, WM_GETICON, ICON_BIG, 0, SMTO_ABORTIFHUNG, 100, &result) && result) {
        hIcon = reinterpret_cast<HICON>(result);
    }
    if (!hIcon) {
        hIcon = reinterpret_cast<HICON>(GetClassLongPtrW(hwnd, GCLP_HICON));
    }
    if (!hIcon && SendMessageTimeoutW(hwnd, WM_GETICON, ICON_SMALL2, 0, SMTO_ABORTIFHUNG, 100, &result) && result) {
        hIcon = reinterpret_cast<HICON>(result);
    }
    if (!hIcon) {
        hIcon = reinterpret_cast<HICON>(GetClassLongPtrW(hwnd, GCLP_HICONSM));
    }
    return hIcon ? CreateBitmapFromHIcon(hIcon) : nullptr;
}

} // namespace litedock
