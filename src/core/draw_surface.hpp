#pragma once

#include "../common.hpp"
#include <memory>

namespace winlite {

// Shared GPU/Direct2D/DirectWrite/WIC/DirectComposition device singleton.
// Created once at startup by main.cpp and shared across all DrawSurfaces.
class GraphicsDevice {
public:
    GraphicsDevice();
    ~GraphicsDevice();

    GraphicsDevice(const GraphicsDevice&) = delete;
    GraphicsDevice& operator=(const GraphicsDevice&) = delete;

    bool init(const ShellConfig& cfg);
    void shutdown();
    bool isValid() const noexcept;

    void setFontConfig(const std::wstring& sans, const std::wstring& mono, const std::wstring& icon);
    void clearIconCache();
    void clearCaches();
    void commit();

    struct Impl;
    Impl* impl() const noexcept { return impl_.get(); }

private:
    std::unique_ptr<Impl> impl_;
};

// Per-window DirectComposition + DXGI premultiplied alpha Direct2D surface.
// Supports WS_EX_NOREDIRECTIONBITMAP for ultra-fast, zero-flicker 100Hz rendering.
class DrawSurface {
public:
    DrawSurface();
    ~DrawSurface();

    DrawSurface(const DrawSurface&) = delete;
    DrawSurface& operator=(const DrawSurface&) = delete;

    bool init(GraphicsDevice& device, HWND hwnd, int width, int height, float dpiScale = 1.0f);
    void shutdown();
    bool isValid() const noexcept;

    bool resize(int width, int height, float dpiScale = 1.0f);

    // Begins a frame, clears to clearColor (default fully transparent premultiplied),
    // and returns a ready RenderCtx. Call endDraw() when done.
    RenderCtx* beginDraw(const Color& clearColor = Color::transparent());

    // Ends drawing and presents via DXGI swapchain, optionally committing DirectComposition.
    // Returns false if device was lost.
    bool endDraw(bool waitVSync = false, bool autoCommit = true);

    int width() const noexcept { return width_; }
    int height() const noexcept { return height_; }
    float dpiScale() const noexcept { return dpiScale_; }

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
    RenderCtx ctx_;
    int width_       = 0;
    int height_      = 0;
    float dpiScale_  = 1.0f;
};

// Helper for creating a clean borderless popup window ready for DrawSurface.
// clickThrough=true sets WS_EX_TRANSPARENT so all mouse clicks pass straight through.
HWND createOverlayWindow(HINSTANCE hInstance, const wchar_t* className, const wchar_t* title,
                         int x, int y, int w, int h,
                         bool clickThrough, bool noActivate, WNDPROC wndProc, void* userData = nullptr);

// Carves a true Win32 HRGN cutout out of FrameWindow so the desktop center
// physically does not exist for cross-process hit-testing (zero click-blocking!).
void applyHollowFrameRegion(HWND hwnd, int w, int h, int thickness, int barW, int innerRounding,
                            const std::vector<Rect>& extraBoxes);

// Restricts PassiveOverlay's Win32 HRGN strictly to the active OSD/Toast rects.
void applyRectsRegion(HWND hwnd, const std::vector<Rect>& rects);

} // namespace winlite
