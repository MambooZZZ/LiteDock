#pragma once

#include "core/DockItem.h"

#include <d2d1.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <string>
#include <unordered_map>

namespace litedock {

class IconCache {
public:
    bool Initialize(ID2D1RenderTarget* renderTarget, IWICImagingFactory* wicFactory);
    void Clear();

    // Returns cached D2D bitmap for a DockItem (or nullptr if built-in vector icon should be drawn).
    ID2D1Bitmap* GetIcon(const DockItem& item);

private:
    Microsoft::WRL::ComPtr<ID2D1Bitmap> LoadFromImageFile(const std::wstring& filePath);
    Microsoft::WRL::ComPtr<ID2D1Bitmap> LoadFromAumid(const std::wstring& aumid);
    Microsoft::WRL::ComPtr<ID2D1Bitmap> LoadFromExecutableDirect(const std::wstring& path, int iconIndex = 0);
    Microsoft::WRL::ComPtr<ID2D1Bitmap> LoadFromShellPath(const std::wstring& path);
    Microsoft::WRL::ComPtr<ID2D1Bitmap> LoadFromWindowHandle(HWND hwnd);
    Microsoft::WRL::ComPtr<ID2D1Bitmap> CreateBitmapFromHIcon(HICON hIcon);
    Microsoft::WRL::ComPtr<ID2D1Bitmap> CreateBitmapFromHBitmap(HBITMAP hBmp);
    Microsoft::WRL::ComPtr<ID2D1Bitmap> CreateBitmapFromWicSource(IWICBitmapSource* source);

    ID2D1RenderTarget* renderTarget_ = nullptr; // Non-owning
    IWICImagingFactory* wicFactory_ = nullptr;  // Non-owning
    std::unordered_map<std::wstring, Microsoft::WRL::ComPtr<ID2D1Bitmap>> cache_;
};

} // namespace litedock
