#include "ui/DockRenderer.h"
#include "utils/Logger.h"

#include <algorithm>
#include <cmath>

using Microsoft::WRL::ComPtr;

namespace litedock {

namespace {

D2D1_COLOR_F ParseHexRgb(const std::string& hex) {
    auto hexVal = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
        if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
        return -1;
    };
    size_t start = (!hex.empty() && hex[0] == '#') ? 1 : 0;
    if (hex.size() - start == 6) {
        int r1 = hexVal(hex[start + 0]), r2 = hexVal(hex[start + 1]);
        int g1 = hexVal(hex[start + 2]), g2 = hexVal(hex[start + 3]);
        int b1 = hexVal(hex[start + 4]), b2 = hexVal(hex[start + 5]);
        if (r1 >= 0 && r2 >= 0 && g1 >= 0 && g2 >= 0 && b1 >= 0 && b2 >= 0) {
            return D2D1::ColorF(
                static_cast<float>((r1 << 4) | r2) / 255.0f,
                static_cast<float>((g1 << 4) | g2) / 255.0f,
                static_cast<float>((b1 << 4) | b2) / 255.0f,
                1.0f);
        }
    }
    return D2D1::ColorF(1.0f, 0.68f, 0.20f, 1.0f); // Default warm amber (#FFAD33)
}

D2D1_COLOR_F MixWithWhite(const D2D1_COLOR_F& c, float whiteAmount, float alpha) {
    float k = std::clamp(whiteAmount, 0.0f, 1.0f);
    return D2D1::ColorF(
        c.r + (1.0f - c.r) * k,
        c.g + (1.0f - c.g) * k,
        c.b + (1.0f - c.b) * k,
        alpha);
}

} // namespace

DockRenderer::~DockRenderer() {
    Release();
}

bool DockRenderer::Initialize(HWND hwnd, UINT widthPx, UINT heightPx, UINT dpi) {
    hwnd_ = hwnd;
    dpi_ = (dpi > 0) ? dpi : 96;

    if (!d2dFactory_) {
        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2dFactory_.GetAddressOf()))) {
            Logger::Error(L"D2D1CreateFactory failed.");
            return false;
        }
    }
    if (!wicFactory_) {
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wicFactory_)))) {
            Logger::Error(L"Create WICImagingFactory failed.");
            return false;
        }
    }

    return CreateRenderSurface(std::max(1u, widthPx), std::max(1u, heightPx));
}

void DockRenderer::ReleaseSurface() {
    iconCache_.Clear();
    reflectionLayer_.Reset();
    renderTarget_.Reset();
    wicBitmap_.Reset();

    if (memDC_) {
        if (oldBitmap_) {
            SelectObject(memDC_, oldBitmap_);
            oldBitmap_ = nullptr;
        }
        DeleteDC(memDC_);
        memDC_ = nullptr;
    }
    if (dibBitmap_) {
        DeleteObject(dibBitmap_);
        dibBitmap_ = nullptr;
    }
    dibPixels_ = nullptr;
}

bool DockRenderer::CreateRenderSurface(UINT widthPx, UINT heightPx) {
    ReleaseSurface();

    widthPx_ = std::max(1u, widthPx);
    heightPx_ = std::max(1u, heightPx);

    HRESULT hr = wicFactory_->CreateBitmap(
        widthPx_, heightPx_, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnDemand, &wicBitmap_);
    if (FAILED(hr)) {
        Logger::Error(L"CreateBitmap (WIC) failed.");
        return false;
    }

    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        static_cast<float>(dpi_),
        static_cast<float>(dpi_),
        D2D1_RENDER_TARGET_USAGE_NONE,
        D2D1_FEATURE_LEVEL_DEFAULT);

    hr = d2dFactory_->CreateWicBitmapRenderTarget(wicBitmap_.Get(), props, &renderTarget_);
    if (FAILED(hr)) {
        Logger::Error(L"CreateWicBitmapRenderTarget failed.");
        return false;
    }

    renderTarget_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    renderTarget_->CreateLayer(&reflectionLayer_);

    // Create matching 32-bit top-down DIB for fast UpdateLayeredWindow blitting
    HDC screenDC = GetDC(nullptr);
    memDC_ = CreateCompatibleDC(screenDC);
    ReleaseDC(nullptr, screenDC);

    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = static_cast<LONG>(widthPx_);
    bi.bmiHeader.biHeight = -static_cast<LONG>(heightPx_); // Top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    dibBitmap_ = CreateDIBSection(memDC_, &bi, DIB_RGB_COLORS, &dibPixels_, nullptr, 0);
    if (!dibBitmap_ || !dibPixels_) {
        Logger::Error(L"CreateDIBSection failed.");
        return false;
    }
    oldBitmap_ = SelectObject(memDC_, dibBitmap_);

    iconCache_.Initialize(renderTarget_.Get(), wicFactory_.Get());
    return true;
}

bool DockRenderer::Resize(UINT widthPx, UINT heightPx, UINT dpi) {
    dpi_ = (dpi > 0) ? dpi : dpi_;
    widthPx = std::max(1u, widthPx);
    heightPx = std::max(1u, heightPx);

    if (widthPx == widthPx_ && heightPx == heightPx_ && renderTarget_) {
        renderTarget_->SetDpi(static_cast<float>(dpi_), static_cast<float>(dpi_));
        return true;
    }
    return CreateRenderSurface(widthPx, heightPx);
}

void DockRenderer::Release() {
    ReleaseSurface();
    wicFactory_.Reset();
    d2dFactory_.Reset();
}

void DockRenderer::PresentToLayeredWindow() {
    if (!hwnd_ || !wicBitmap_ || !dibPixels_ || !memDC_) return;

    WICRect rc = {0, 0, static_cast<INT>(widthPx_), static_cast<INT>(heightPx_)};
    UINT stride = widthPx_ * 4;
    UINT bufSize = stride * heightPx_;
    if (FAILED(wicBitmap_->CopyPixels(&rc, stride, bufSize, static_cast<BYTE*>(dibPixels_)))) {
        return;
    }

    POINT ptSrc = {0, 0};
    SIZE sz = {static_cast<LONG>(widthPx_), static_cast<LONG>(heightPx_)};
    BLENDFUNCTION bf = {};
    bf.BlendOp = AC_SRC_OVER;
    bf.SourceConstantAlpha = 255;
    bf.AlphaFormat = AC_SRC_ALPHA;

    UpdateLayeredWindow(hwnd_, nullptr, nullptr, &sz, memDC_, &ptSrc, 0, &bf, ULW_ALPHA);
}

void DockRenderer::DrawStartMenuVector(const D2D1_RECT_F& rect, float opacity) {
    float w = rect.right - rect.left;
    float h = rect.bottom - rect.top;
    float pad = w * 0.10f;
    float gap = w * 0.06f;
    float cellW = (w - 2.0f * pad - gap) * 0.5f;
    float cellH = (h - 2.0f * pad - gap) * 0.5f;

    D2D1_GRADIENT_STOP stops[2] = {
        {0.0f, D2D1::ColorF(0.32f, 0.78f, 1.0f, opacity)},
        {1.0f, D2D1::ColorF(0.05f, 0.48f, 0.88f, opacity)}
    };
    ComPtr<ID2D1GradientStopCollection> coll;
    ComPtr<ID2D1LinearGradientBrush> brush;
    if (FAILED(renderTarget_->CreateGradientStopCollection(stops, 2, &coll))) return;
    if (FAILED(renderTarget_->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(
                D2D1::Point2F(rect.left, rect.top), D2D1::Point2F(rect.right, rect.bottom)),
            coll.Get(), &brush))) return;

    float r = std::max(1.5f, w * 0.06f);
    for (int row = 0; row < 2; ++row) {
        for (int col = 0; col < 2; ++col) {
            float x = rect.left + pad + col * (cellW + gap);
            float y = rect.top + pad + row * (cellH + gap);
            renderTarget_->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(x, y, x + cellW, y + cellH), r, r),
                brush.Get());
        }
    }
}

void DockRenderer::DrawTrayToggleVector(const D2D1_RECT_F& rect, bool active, float opacity) {
    float w = rect.right - rect.left;
    float h = rect.bottom - rect.top;
    float r = w * 0.24f;

    D2D1_COLOR_F bgColor = active
        ? D2D1::ColorF(0.18f, 0.58f, 0.98f, 0.90f * opacity)
        : D2D1::ColorF(0.16f, 0.18f, 0.22f, 0.80f * opacity);
    D2D1_COLOR_F borderColor = active
        ? D2D1::ColorF(0.55f, 0.84f, 1.0f, 0.95f * opacity)
        : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.30f * opacity);

    ComPtr<ID2D1SolidColorBrush> bgBrush, borderBrush, fgBrush;
    if (FAILED(renderTarget_->CreateSolidColorBrush(bgColor, &bgBrush)) ||
        FAILED(renderTarget_->CreateSolidColorBrush(borderColor, &borderBrush)) ||
        FAILED(renderTarget_->CreateSolidColorBrush(D2D1::ColorF(0.96f, 0.98f, 1.0f, 0.96f * opacity), &fgBrush))) {
        return;
    }

    D2D1_RECT_F inner = D2D1::RectF(rect.left + 1.5f, rect.top + 1.5f, rect.right - 1.5f, rect.bottom - 1.5f);
    renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(inner, r, r), bgBrush.Get());
    renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(inner, r, r), borderBrush.Get(), 1.2f);

    float cx = (rect.left + rect.right) * 0.5f;
    float cy = (rect.top + rect.bottom) * 0.5f - h * 0.04f;
    float armX = w * 0.20f;
    float armY = h * 0.13f;
    float stroke = std::max(1.8f, w * 0.075f);

    ComPtr<ID2D1StrokeStyle> roundStyle;
    D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
        D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
    d2dFactory_->CreateStrokeStyle(props, nullptr, 0, &roundStyle);

    if (!active) {
        renderTarget_->DrawLine(D2D1::Point2F(cx - armX, cy + armY * 0.6f), D2D1::Point2F(cx, cy - armY), fgBrush.Get(), stroke, roundStyle.Get());
        renderTarget_->DrawLine(D2D1::Point2F(cx, cy - armY), D2D1::Point2F(cx + armX, cy + armY * 0.6f), fgBrush.Get(), stroke, roundStyle.Get());
    } else {
        renderTarget_->DrawLine(D2D1::Point2F(cx - armX, cy - armY * 0.6f), D2D1::Point2F(cx, cy + armY), fgBrush.Get(), stroke, roundStyle.Get());
        renderTarget_->DrawLine(D2D1::Point2F(cx, cy + armY), D2D1::Point2F(cx + armX, cy - armY * 0.6f), fgBrush.Get(), stroke, roundStyle.Get());
    }

    float barY = rect.bottom - h * 0.24f;
    renderTarget_->DrawLine(
        D2D1::Point2F(cx - armX * 1.15f, barY),
        D2D1::Point2F(cx + armX * 1.15f, barY),
        fgBrush.Get(), stroke * 0.85f, roundStyle.Get());
}

void DockRenderer::DrawFallbackAppVector(const D2D1_RECT_F& rect, float opacity) {
    float r = (rect.right - rect.left) * 0.22f;
    ComPtr<ID2D1SolidColorBrush> bg, fg;
    if (FAILED(renderTarget_->CreateSolidColorBrush(D2D1::ColorF(0.28f, 0.34f, 0.44f, 0.90f * opacity), &bg)) ||
        FAILED(renderTarget_->CreateSolidColorBrush(D2D1::ColorF(0.88f, 0.92f, 0.98f, 0.90f * opacity), &fg))) {
        return;
    }
    renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(rect, r, r), bg.Get());
    float pad = (rect.right - rect.left) * 0.28f;
    renderTarget_->DrawRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(rect.left + pad, rect.top + pad, rect.right - pad, rect.bottom - pad), 3.0f, 3.0f),
        fg.Get(), 1.6f);
}

void DockRenderer::DrawItemVisual(const DockItem& item, bool trayPeekActive, float opacity) {
    D2D1_RECT_F rect = D2D1::RectF(item.drawX, item.drawY, item.drawX + item.drawSize, item.drawY + item.drawSize);

    if (item.kind == DockItemKind::TrayToggle) {
        DrawTrayToggleVector(rect, trayPeekActive, opacity);
        return;
    }

    if (ID2D1Bitmap* bmp = iconCache_.GetIcon(item)) {
        renderTarget_->DrawBitmap(bmp, rect, opacity, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        return;
    }

    if (item.kind == DockItemKind::StartMenu) {
        DrawStartMenuVector(rect, opacity);
    } else {
        DrawFallbackAppVector(rect, opacity);
    }
}

void DockRenderer::DrawRunningIndicator(
    float centerX, float yDip, bool flashing, float flashPhase, const D2D1_COLOR_F& flashRgb, float opacity) {
    float pulse = flashing ? (0.5f + 0.5f * std::sin(flashPhase)) : 1.0f;
    float glowAlpha = (flashing ? (0.45f + 0.55f * pulse) : 0.85f) * opacity;

    // Custom color alert glow when flashing, cool soft white glow when normally running
    D2D1_GRADIENT_STOP stops[3] = {
        {0.0f, flashing ? MixWithWhite(flashRgb, 0.50f, glowAlpha) : D2D1::ColorF(1.0f, 1.0f, 1.0f, glowAlpha)},
        {0.45f, flashing ? D2D1::ColorF(flashRgb.r, flashRgb.g, flashRgb.b, glowAlpha * 0.78f) : D2D1::ColorF(0.75f, 0.85f, 1.0f, glowAlpha * 0.55f)},
        {1.0f, flashing ? D2D1::ColorF(flashRgb.r, flashRgb.g, flashRgb.b, 0.0f) : D2D1::ColorF(0.60f, 0.70f, 1.0f, 0.0f)}
    };
    float radiusX = flashing ? (12.0f + 4.0f * pulse) : 11.0f;
    float radiusY = flashing ? (3.8f + 1.4f * pulse) : 3.2f;
    ComPtr<ID2D1GradientStopCollection> coll;
    ComPtr<ID2D1RadialGradientBrush> radial;
    if (SUCCEEDED(renderTarget_->CreateGradientStopCollection(stops, 3, &coll))) {
        if (SUCCEEDED(renderTarget_->CreateRadialGradientBrush(
                D2D1::RadialGradientBrushProperties(D2D1::Point2F(centerX, yDip), D2D1::Point2F(0, 0), radiusX, radiusY),
                coll.Get(), &radial))) {
            renderTarget_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(centerX, yDip), radiusX, radiusY), radial.Get());
        }
    }

    ComPtr<ID2D1SolidColorBrush> core;
    D2D1_COLOR_F coreColor = flashing
        ? MixWithWhite(flashRgb, 0.32f, glowAlpha)
        : D2D1::ColorF(1.0f, 1.0f, 1.0f, glowAlpha);
    if (SUCCEEDED(renderTarget_->CreateSolidColorBrush(coreColor, &core))) {
        float halfW = flashing ? 5.0f : 3.5f;
        renderTarget_->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(centerX - halfW, yDip - 1.2f, centerX + halfW, yDip + 1.2f), 1.2f, 1.2f),
            core.Get());
    }
}

void DockRenderer::DrawSeparator(float centerX, float topY, float height) {
    D2D1_GRADIENT_STOP stops[3] = {
        {0.0f, D2D1::ColorF(0.55f, 0.58f, 0.64f, 0.0f)},
        {0.5f, D2D1::ColorF(0.78f, 0.80f, 0.85f, 0.72f)},
        {1.0f, D2D1::ColorF(0.55f, 0.58f, 0.64f, 0.0f)}
    };
    ComPtr<ID2D1GradientStopCollection> coll;
    ComPtr<ID2D1LinearGradientBrush> brush;
    if (FAILED(renderTarget_->CreateGradientStopCollection(stops, 3, &coll))) return;
    if (FAILED(renderTarget_->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(
                D2D1::Point2F(centerX, topY), D2D1::Point2F(centerX, topY + height)),
            coll.Get(), &brush))) return;

    renderTarget_->DrawLine(
        D2D1::Point2F(centerX, topY + 2.0f),
        D2D1::Point2F(centerX, topY + height - 2.0f),
        brush.Get(), 1.4f);
}

void DockRenderer::DrawOptionalBackground(
    const std::vector<DockItem>& items, const DockConfig& config, float baselineYDip) {
    if (!config.showBackground || items.empty()) return;

    float minX = items.front().drawX - 12.0f;
    float maxX = items.back().drawX + items.back().drawSize + 12.0f;
    float topY = baselineYDip - config.iconSize - 6.0f;
    float botY = baselineYDip + (config.showReflection ? config.iconSize * config.reflectionRatio * 0.55f : 8.0f);

    ComPtr<ID2D1SolidColorBrush> fill, border;
    if (FAILED(renderTarget_->CreateSolidColorBrush(D2D1::ColorF(0.11f, 0.12f, 0.15f, std::clamp(config.backgroundAlpha, 0.05f, 0.85f)), &fill)) ||
        FAILED(renderTarget_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.18f), &border))) {
        return;
    }

    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(D2D1::RectF(minX, topY, maxX, botY), 14.0f, 14.0f);
    renderTarget_->FillRoundedRectangle(rr, fill.Get());
    renderTarget_->DrawRoundedRectangle(rr, border.Get(), 1.0f);
}

void DockRenderer::Render(
    const std::vector<DockItem>& items,
    const DockConfig& config,
    float baselineYDip,
    int /*hoveredIndex*/,
    bool trayPeekActive,
    int draggingIndex,
    float dragCursorXDip) {

    if (!renderTarget_) return;

    renderTarget_->BeginDraw();
    renderTarget_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));

    DrawOptionalBackground(items, config, baselineYDip);

    // Paint an invisible (alpha=1/255) hit-test strip across the icon span so moving between
    // icons over transparent gaps stays smooth without firing spurious WM_MOUSELEAVE events.
    if (!items.empty()) {
        float minX = items.front().drawX - 8.0f;
        float maxX = items.back().drawX + items.back().drawSize + 8.0f;
        float topY = baselineYDip - config.magnifiedSize - 4.0f;
        float botY = baselineYDip + 14.0f;
        ComPtr<ID2D1SolidColorBrush> hitBrush;
        if (SUCCEEDED(renderTarget_->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 1.0f / 255.0f), &hitBrush))) {
            renderTarget_->FillRectangle(D2D1::RectF(minX, topY, maxX, botY), hitBrush.Get());
        }
    }

    const float reflRatio = config.showReflection ? std::clamp(config.reflectionRatio, 0.0f, 1.0f) : 0.0f;
    const D2D1_COLOR_F flashRgb = ParseHexRgb(config.flashColor);

    auto drawOneItem = [&](const DockItem& item, float opacityOverride) {
        const float itemOpacity = std::clamp(opacityOverride, 0.0f, 1.0f);
        if (itemOpacity <= 0.01f) return;

        // 1. Draw 60% vertical mirror reflection with smooth fade-out gradient
        if (reflRatio > 0.02f && reflectionLayer_) {
            float reflTop = baselineYDip + 1.5f;
            float reflHeight = item.drawSize * reflRatio;
            float reflBottom = reflTop + reflHeight;

            D2D1_GRADIENT_STOP stops[2] = {
                {0.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.44f * itemOpacity)},
                {1.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.0f)}
            };
            ComPtr<ID2D1GradientStopCollection> coll;
            ComPtr<ID2D1LinearGradientBrush> maskBrush;
            if (SUCCEEDED(renderTarget_->CreateGradientStopCollection(stops, 2, &coll)) &&
                SUCCEEDED(renderTarget_->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(
                        D2D1::Point2F(item.drawX, reflTop),
                        D2D1::Point2F(item.drawX, reflBottom)),
                    coll.Get(), &maskBrush))) {

                D2D1_RECT_F clipRect = D2D1::RectF(
                    item.drawX - 2.0f, reflTop, item.drawX + item.drawSize + 2.0f, reflBottom);
                D2D1_LAYER_PARAMETERS layerParams = D2D1::LayerParameters(
                    clipRect, nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                    D2D1::IdentityMatrix(), 1.0f, maskBrush.Get(), D2D1_LAYER_OPTIONS_NONE);

                renderTarget_->PushLayer(layerParams, reflectionLayer_.Get());

                float mirrorY = baselineYDip + 0.75f;
                D2D1::Matrix3x2F flip =
                    D2D1::Matrix3x2F::Translation(0.0f, -mirrorY) *
                    D2D1::Matrix3x2F::Scale(1.0f, -1.0f) *
                    D2D1::Matrix3x2F::Translation(0.0f, mirrorY);

                renderTarget_->SetTransform(flip);
                DrawItemVisual(item, trayPeekActive, 1.0f);
                renderTarget_->SetTransform(D2D1::IdentityMatrix());
                renderTarget_->PopLayer();
            }
        }

        // 2. Subtle custom-color halo behind flashing icon
        if (item.isFlashing) {
            float pulse = 0.5f + 0.5f * std::sin(item.flashPhase);
            float cx = item.drawX + item.drawSize * 0.5f;
            float cy = item.drawY + item.drawSize * 0.5f;
            float rad = item.drawSize * 0.68f;
            D2D1_GRADIENT_STOP stops[2] = {
                {0.0f, D2D1::ColorF(flashRgb.r, flashRgb.g, flashRgb.b, 0.40f * pulse * itemOpacity)},
                {1.0f, D2D1::ColorF(flashRgb.r, flashRgb.g, flashRgb.b, 0.0f)}
            };
            ComPtr<ID2D1GradientStopCollection> coll;
            ComPtr<ID2D1RadialGradientBrush> glow;
            if (SUCCEEDED(renderTarget_->CreateGradientStopCollection(stops, 2, &coll)) &&
                SUCCEEDED(renderTarget_->CreateRadialGradientBrush(
                    D2D1::RadialGradientBrushProperties(D2D1::Point2F(cx, cy), D2D1::Point2F(0, 0), rad, rad),
                    coll.Get(), &glow))) {
                renderTarget_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rad, rad), glow.Get());
            }
        }

        // 3. Draw crisp foreground icon
        DrawItemVisual(item, trayPeekActive, itemOpacity);

        // 4. Draw running indicator glow below active icons
        if (item.isRunning || item.isFlashing) {
            DrawRunningIndicator(
                item.drawX + item.drawSize * 0.5f,
                baselineYDip + 4.0f,
                item.isFlashing,
                item.flashPhase,
                flashRgb,
                itemOpacity);
        }
    };

    for (size_t i = 0; i < items.size(); ++i) {
        const auto& item = items[i];
        if (item.kind == DockItemKind::Separator) {
            DrawSeparator(item.drawX + item.drawSize * 0.5f, baselineYDip - config.iconSize, config.iconSize);
            continue;
        }
        if (static_cast<int>(i) == draggingIndex) {
            continue; // Drawn last on top following cursor
        }
        drawOneItem(item, item.drawAlpha);
    }

    // Draw actively dragged pinned icon lifted slightly above the row following the cursor
    if (draggingIndex >= 0 && draggingIndex < static_cast<int>(items.size())) {
        DockItem ghost = items[draggingIndex];
        float dragSize = std::max(ghost.drawSize, config.iconSize * 1.15f);
        ghost.drawSize = dragSize;
        ghost.drawX = dragCursorXDip - dragSize * 0.5f;
        ghost.drawY = baselineYDip - dragSize - 5.0f;
        drawOneItem(ghost, 0.92f);
    }

    if (SUCCEEDED(renderTarget_->EndDraw())) {
        PresentToLayeredWindow();
    }
}

} // namespace litedock
