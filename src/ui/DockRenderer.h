#pragma once

#include "app/ConfigManager.h"
#include "core/DockItem.h"
#include "core/IconCache.h"

#include <d2d1.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <vector>

namespace litedock {

// Ultra-lightweight Direct2D WIC + UpdateLayeredWindow renderer.
// Avoids loading D3D11/DXGI GPU driver stack (~50MB RAM savings) while delivering crisp
// anti-aliased icons, 60% gradient mirror reflections, and per-pixel alpha transparency.
class DockRenderer {
public:
    ~DockRenderer();

    bool Initialize(HWND hwnd, UINT widthPx, UINT heightPx, UINT dpi);
    bool Resize(UINT widthPx, UINT heightPx, UINT dpi);
    void Release();

    void Render(
        const std::vector<DockItem>& items,
        const DockConfig& config,
        float baselineYDip,
        int hoveredIndex,
        bool trayPeekActive,
        int draggingIndex = -1,
        float dragCursorXDip = 0.0f);

    IconCache& GetIconCache() { return iconCache_; }

private:
    bool CreateRenderSurface(UINT widthPx, UINT heightPx);
    void ReleaseSurface();
    void PresentToLayeredWindow();

    void DrawItemVisual(const DockItem& item, bool trayPeekActive, float opacity = 1.0f);
    void DrawStartMenuVector(const D2D1_RECT_F& rect, float opacity = 1.0f);
    void DrawTrayToggleVector(const D2D1_RECT_F& rect, bool active, float opacity = 1.0f);
    void DrawFallbackAppVector(const D2D1_RECT_F& rect, float opacity = 1.0f);
    void DrawRunningIndicator(float centerX, float yDip, bool flashing, float flashPhase, const D2D1_COLOR_F& flashRgb, float opacity = 1.0f);
    void DrawSeparator(float centerX, float topY, float height);
    void DrawOptionalBackground(const std::vector<DockItem>& items, const DockConfig& config, float baselineYDip);

    HWND hwnd_ = nullptr;
    UINT widthPx_ = 0;
    UINT heightPx_ = 0;
    UINT dpi_ = 96;

    Microsoft::WRL::ComPtr<ID2D1Factory> d2dFactory_;
    Microsoft::WRL::ComPtr<IWICImagingFactory> wicFactory_;
    Microsoft::WRL::ComPtr<IWICBitmap> wicBitmap_;
    Microsoft::WRL::ComPtr<ID2D1RenderTarget> renderTarget_;
    Microsoft::WRL::ComPtr<ID2D1Layer> reflectionLayer_;

    // GDI DIB section for zero-allocation UpdateLayeredWindow presentation
    HDC memDC_ = nullptr;
    HBITMAP dibBitmap_ = nullptr;
    HGDIOBJ oldBitmap_ = nullptr;
    void* dibPixels_ = nullptr;

    IconCache iconCache_;
};

} // namespace litedock
