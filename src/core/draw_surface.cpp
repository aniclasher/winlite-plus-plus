#include "draw_surface.hpp"

#include <d3d11.h>
#include <dxgi1_2.h>
#include <d2d1_1.h>
#include <d2d1helper.h>
#include <dcomp.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <unordered_map>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace winlite {

namespace {

inline D2D1_COLOR_F toD2D(const Color& c) noexcept {
    return D2D1::ColorF(c.r, c.g, c.b, c.a);
}

inline D2D1_RECT_F toD2DRect(const Rect& r) noexcept {
    return D2D1::RectF(r.x, r.y, r.x + r.w, r.y + r.h);
}

inline D2D1_ROUNDED_RECT toD2DRounded(const Rect& r, float rx, float ry) noexcept {
    float maxRx = std::max(0.0f, r.w * 0.5f);
    float maxRy = std::max(0.0f, r.h * 0.5f);
    return D2D1::RoundedRect(toD2DRect(r), std::clamp(rx, 0.0f, maxRx), std::clamp(ry, 0.0f, maxRy));
}

inline DWRITE_FONT_WEIGHT toDWriteWeight(FontWeight w) noexcept {
    switch (w) {
        case FontWeight::Regular:  return DWRITE_FONT_WEIGHT_REGULAR;
        case FontWeight::Medium:   return DWRITE_FONT_WEIGHT_MEDIUM;
        case FontWeight::SemiBold: return DWRITE_FONT_WEIGHT_SEMI_BOLD;
        case FontWeight::Bold:     return DWRITE_FONT_WEIGHT_BOLD;
        default:                   return DWRITE_FONT_WEIGHT_REGULAR;
    }
}

bool fontFamilyInstalled(IDWriteFactory* dw, const std::wstring& family) {
    if (!dw || family.empty()) return false;
    ComPtr<IDWriteFontCollection> coll;
    if (FAILED(dw->GetSystemFontCollection(&coll, FALSE)) || !coll) return false;
    UINT32 index = 0;
    BOOL exists = FALSE;
    if (FAILED(coll->FindFamilyName(family.c_str(), &index, &exists))) return false;
    return exists != FALSE;
}

std::wstring pickFirstInstalled(IDWriteFactory* dw, std::initializer_list<std::wstring> candidates, const std::wstring& fallback) {
    for (const auto& name : candidates) {
        if (fontFamilyInstalled(dw, name)) return name;
    }
    return fallback;
}

struct TextFormatKey {
    std::wstring family;
    int weight;
    int sizeTimes10;
    int hAlign;
    int vAlign;
    bool ellipsis;

    bool operator==(const TextFormatKey& o) const noexcept {
        return weight == o.weight && sizeTimes10 == o.sizeTimes10 &&
               hAlign == o.hAlign && vAlign == o.vAlign &&
               ellipsis == o.ellipsis && family == o.family;
    }
};

struct TextFormatKeyHash {
    size_t operator()(const TextFormatKey& k) const noexcept {
        size_t h = std::hash<std::wstring>{}(k.family);
        h ^= (std::hash<int>{}(k.weight) + 0x9e3779b9 + (h << 6) + (h >> 2));
        h ^= (std::hash<int>{}(k.sizeTimes10) + 0x9e3779b9 + (h << 6) + (h >> 2));
        h ^= (std::hash<int>{}((k.hAlign << 4) | (k.vAlign << 1) | (k.ellipsis ? 1 : 0)) + 0x9e3779b9 + (h << 6) + (h >> 2));
        return h;
    }
};

struct FilletKey {
    int radiusPx;
    Corner corner;

    bool operator==(const FilletKey& o) const noexcept {
        return radiusPx == o.radiusPx && corner == o.corner;
    }
};

struct FilletKeyHash {
    size_t operator()(const FilletKey& k) const noexcept {
        return (std::hash<int>{}(k.radiusPx) << 2) ^ static_cast<size_t>(k.corner);
    }
};

} // namespace

// ============================================================================
// Internal Implementation Structs
// ============================================================================

struct GraphicsDevice::Impl {
    ComPtr<ID3D11Device> d3dDevice;
    ComPtr<IDXGIDevice> dxgiDevice;
    ComPtr<IDXGIFactory2> dxgiFactory;
    ComPtr<ID2D1Factory1> d2dFactory;
    ComPtr<ID2D1Device> d2dDevice;
    ComPtr<IDCompositionDevice> dcompDevice;
    ComPtr<IDWriteFactory> dwriteFactory;
    ComPtr<IWICImagingFactory> wicFactory;

    // Resolved installed fonts
    std::wstring fontSans = L"Segoe UI";
    std::wstring fontMono = L"Consolas";
    std::wstring fontIcon = L"Segoe MDL2 Assets";

    // Cached text formats
    std::unordered_map<TextFormatKey, ComPtr<IDWriteTextFormat>, TextFormatKeyHash> textFormats;
    // Cached tabular figures typography
    ComPtr<IDWriteTypography> tabularTypography;
    // Cached concave fillet geometries keyed by (radiusPx, Corner)
    std::unordered_map<FilletKey, ComPtr<ID2D1PathGeometry>, FilletKeyHash> filletCache;
    // Cached round-cap stroke style
    ComPtr<ID2D1StrokeStyle> roundCapStyle;
    // Per-device HICON bitmap cache (note: ID2D1Bitmap is bound to a DeviceContext's target device;
    // here we cache WIC-decoded 32bppPBGRA pixel buffers and create ID2D1Bitmaps per DrawSurface
    // OR share across same ID2D1Device — actually ID2D1Bitmap created on a DC from the same ID2D1Device
    // is valid across all DCs on that device!).
    std::unordered_map<HICON, ComPtr<ID2D1Bitmap>> iconCache;

    std::wstring resolveFamily(FontFamily f) const {
        switch (f) {
            case FontFamily::Sans: return fontSans;
            case FontFamily::Mono: return fontMono;
            case FontFamily::Icon: return fontIcon;
            default:               return fontSans;
        }
    }

    IDWriteTextFormat* getTextFormat(const std::wstring& family, float size, FontWeight weight,
                                     HAlign ha, VAlign va, bool ellipsis) {
        TextFormatKey key;
        key.family = family;
        key.weight = static_cast<int>(weight);
        key.sizeTimes10 = static_cast<int>(std::round(std::clamp(size, 6.0f, 128.0f) * 10.0f));
        key.hAlign = static_cast<int>(ha);
        key.vAlign = static_cast<int>(va);
        key.ellipsis = ellipsis;

        auto it = textFormats.find(key);
        if (it != textFormats.end()) return it->second.Get();

        if (textFormats.size() > 160) {
            textFormats.clear();
        }

        ComPtr<IDWriteTextFormat> fmt;
        HRESULT hr = dwriteFactory->CreateTextFormat(
            family.c_str(),
            nullptr,
            toDWriteWeight(weight),
            DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL,
            static_cast<float>(key.sizeTimes10) * 0.1f,
            L"",
            &fmt);
        if (FAILED(hr) || !fmt) return nullptr;

        switch (ha) {
            case HAlign::Left:   fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING); break;
            case HAlign::Center: fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER); break;
            case HAlign::Right:  fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING); break;
        }
        switch (va) {
            case VAlign::Top:    fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR); break;
            case VAlign::Center: fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER); break;
            case VAlign::Bottom: fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_FAR); break;
        }

        if (ellipsis) {
            fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            DWRITE_TRIMMING trim{};
            trim.granularity = DWRITE_TRIMMING_GRANULARITY_CHARACTER;
            ComPtr<IDWriteInlineObject> sign;
            if (SUCCEEDED(dwriteFactory->CreateEllipsisTrimmingSign(fmt.Get(), &sign)) && sign) {
                fmt->SetTrimming(&trim, sign.Get());
            }
        } else {
            fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        }

        IDWriteTextFormat* raw = fmt.Get();
        textFormats.emplace(std::move(key), std::move(fmt));
        return raw;
    }

    IDWriteTypography* getTabularTypography() {
        if (tabularTypography) return tabularTypography.Get();
        if (!dwriteFactory) return nullptr;
        ComPtr<IDWriteTypography> typo;
        if (FAILED(dwriteFactory->CreateTypography(&typo)) || !typo) return nullptr;
        DWRITE_FONT_FEATURE feat{};
        feat.nameTag = DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES;
        feat.parameter = 1;
        if (FAILED(typo->AddFontFeature(feat))) return nullptr;
        tabularTypography = std::move(typo);
        return tabularTypography.Get();
    }

    ID2D1PathGeometry* getFilletGeometry(int radiusPx, Corner solidCorner) {
        if (!d2dFactory || radiusPx <= 0) return nullptr;
        FilletKey key{ radiusPx, solidCorner };
        auto it = filletCache.find(key);
        if (it != filletCache.end()) return it->second.Get();

        if (filletCache.size() >= 32) {
            filletCache.clear();
        }

        const float r = static_cast<float>(radiusPx);
        ComPtr<ID2D1PathGeometry> path;
        if (FAILED(d2dFactory->CreatePathGeometry(&path)) || !path) return nullptr;
        ComPtr<ID2D1GeometrySink> sink;
        if (FAILED(path->Open(&sink)) || !sink) return nullptr;

        D2D1_ARC_SEGMENT arc{};
        arc.size = D2D1::SizeF(r, r);
        arc.rotationAngle = 0.0f;
        arc.arcSize = D2D1_ARC_SIZE_SMALL;

        switch (solidCorner) {
            case Corner::TL:
                sink->BeginFigure(D2D1::Point2F(0.0f, 0.0f), D2D1_FIGURE_BEGIN_FILLED);
                sink->AddLine(D2D1::Point2F(r, 0.0f));
                arc.point = D2D1::Point2F(0.0f, r);
                arc.sweepDirection = D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE;
                sink->AddArc(arc);
                break;

            case Corner::TR:
                sink->BeginFigure(D2D1::Point2F(r, 0.0f), D2D1_FIGURE_BEGIN_FILLED);
                sink->AddLine(D2D1::Point2F(r, r));
                arc.point = D2D1::Point2F(0.0f, 0.0f);
                arc.sweepDirection = D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE;
                sink->AddArc(arc);
                break;

            case Corner::BR:
                sink->BeginFigure(D2D1::Point2F(r, r), D2D1_FIGURE_BEGIN_FILLED);
                sink->AddLine(D2D1::Point2F(0.0f, r));
                arc.point = D2D1::Point2F(r, 0.0f);
                arc.sweepDirection = D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE;
                sink->AddArc(arc);
                break;

            case Corner::BL:
                sink->BeginFigure(D2D1::Point2F(0.0f, r), D2D1_FIGURE_BEGIN_FILLED);
                sink->AddLine(D2D1::Point2F(0.0f, 0.0f));
                arc.point = D2D1::Point2F(r, r);
                arc.sweepDirection = D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE;
                sink->AddArc(arc);
                break;
        }

        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        if (FAILED(sink->Close())) return nullptr;

        ID2D1PathGeometry* raw = path.Get();
        filletCache.emplace(key, std::move(path));
        return raw;
    }

    ID2D1Bitmap* getOrLoadIcon(HICON hIcon, ID2D1DeviceContext* dc) {
        if (!hIcon || !dc || !wicFactory) return nullptr;
        auto it = iconCache.find(hIcon);
        if (it != iconCache.end()) return it->second.Get();

        if (iconCache.size() > 160) {
            iconCache.clear();
        }

        ComPtr<IWICBitmap> wicBmp;
        if (FAILED(wicFactory->CreateBitmapFromHICON(hIcon, &wicBmp)) || !wicBmp) {
            return nullptr;
        }

        ComPtr<IWICFormatConverter> conv;
        if (FAILED(wicFactory->CreateFormatConverter(&conv)) || !conv) {
            return nullptr;
        }

        if (FAILED(conv->Initialize(wicBmp.Get(), GUID_WICPixelFormat32bppPBGRA,
                                    WICBitmapDitherTypeNone, nullptr, 0.0,
                                    WICBitmapPaletteTypeCustom))) {
            return nullptr;
        }

        ComPtr<ID2D1Bitmap> d2dBmp;
        if (FAILED(dc->CreateBitmapFromWicBitmap(conv.Get(), nullptr, &d2dBmp)) || !d2dBmp) {
            return nullptr;
        }

        ID2D1Bitmap* raw = d2dBmp.Get();
        iconCache.emplace(hIcon, std::move(d2dBmp));
        return raw;
    }
};

struct RenderCtxImpl {
    GraphicsDevice::Impl* dev = nullptr;
    ID2D1DeviceContext* dc = nullptr;
    ID2D1SolidColorBrush* brush = nullptr;
    float width = 0.0f;
    float height = 0.0f;
    float dpiScale = 1.0f;

    std::vector<D2D1_MATRIX_3X2_F> transformStack;
    std::vector<ComPtr<ID2D1Layer>> layerStack;
    std::vector<ComPtr<ID2D1Layer>> layerPool;
    std::vector<bool> layerPushed;

    ComPtr<ID2D1Layer> acquireLayer() {
        if (!layerPool.empty()) {
            ComPtr<ID2D1Layer> layer = std::move(layerPool.back());
            layerPool.pop_back();
            return layer;
        }
        ComPtr<ID2D1Layer> layer;
        if (!dc || FAILED(dc->CreateLayer(nullptr, &layer))) return nullptr;
        return layer;
    }

    void releaseLayer(ComPtr<ID2D1Layer>&& layer) {
        if (layer && layerPool.size() < 16) {
            layerPool.push_back(std::move(layer));
        }
    }

    void popTrackedLayer() {
        if (layerPushed.empty()) return;
        bool pushed = layerPushed.back();
        layerPushed.pop_back();
        if (!pushed || layerStack.empty()) return;
        if (dc) dc->PopLayer();
        ComPtr<ID2D1Layer> layer = std::move(layerStack.back());
        layerStack.pop_back();
        releaseLayer(std::move(layer));
    }

    void setColor(const Color& c) {
        if (brush) brush->SetColor(toD2D(c));
    }
};

struct DrawSurface::Impl {
    GraphicsDevice::Impl* dev = nullptr;
    HWND hwnd = nullptr;
    ComPtr<IDXGISwapChain1> swapChain;
    ComPtr<ID2D1DeviceContext> dc;
    ComPtr<ID2D1Bitmap1> targetBitmap;
    ComPtr<ID2D1SolidColorBrush> brush;
    ComPtr<IDCompositionTarget> dcompTarget;
    ComPtr<IDCompositionVisual> dcompVisual;
    RenderCtxImpl ctxImpl;
    bool inDraw = false;

    bool createTargetBitmap(float dpiScale) {
        if (!swapChain || !dc) return false;
        ComPtr<IDXGISurface> dxgiBuf;
        HRESULT hr = swapChain->GetBuffer(0, IID_PPV_ARGS(&dxgiBuf));
        if (FAILED(hr) || !dxgiBuf) return false;

        float dpi = 96.0f * std::max(0.5f, dpiScale);
        D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            dpi, dpi);

        targetBitmap.Reset();
        hr = dc->CreateBitmapFromDxgiSurface(dxgiBuf.Get(), &props, &targetBitmap);
        if (FAILED(hr) || !targetBitmap) return false;

        dc->SetTarget(targetBitmap.Get());
        dc->SetDpi(dpi, dpi);
        return true;
    }
};

// ============================================================================
// GraphicsDevice
// ============================================================================

GraphicsDevice::GraphicsDevice() : impl_(std::make_unique<Impl>()) {}
GraphicsDevice::~GraphicsDevice() { shutdown(); }

bool GraphicsDevice::init(const ShellConfig& cfg) {
    shutdown();

    // D3D11 device (hardware first, WARP software fallback)
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    D3D_FEATURE_LEVEL featureLevels[] = {
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0,
    };
    D3D_FEATURE_LEVEL obtained = D3D_FEATURE_LEVEL_11_0;

    HRESULT hr = D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
        featureLevels, static_cast<UINT>(sizeof(featureLevels) / sizeof(featureLevels[0])),
        D3D11_SDK_VERSION, &impl_->d3dDevice, &obtained, nullptr);

    if (FAILED(hr) || !impl_->d3dDevice) {
        hr = D3D11CreateDevice(
            nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags,
            featureLevels, static_cast<UINT>(sizeof(featureLevels) / sizeof(featureLevels[0])),
            D3D11_SDK_VERSION, &impl_->d3dDevice, &obtained, nullptr);
    }
    if (FAILED(hr) || !impl_->d3dDevice) return false;

    if (FAILED(impl_->d3dDevice.As(&impl_->dxgiDevice)) || !impl_->dxgiDevice) return false;

    ComPtr<IDXGIAdapter> adapter;
    if (FAILED(impl_->dxgiDevice->GetAdapter(&adapter)) || !adapter) return false;
    if (FAILED(adapter->GetParent(IID_PPV_ARGS(&impl_->dxgiFactory))) || !impl_->dxgiFactory) return false;

    // D2D1 Factory & Device
    D2D1_FACTORY_OPTIONS opts{};
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,
                                 __uuidof(ID2D1Factory1), &opts,
                                 reinterpret_cast<void**>(impl_->d2dFactory.GetAddressOf())))) {
        return false;
    }

    if (FAILED(impl_->d2dFactory->CreateDevice(impl_->dxgiDevice.Get(), &impl_->d2dDevice))) {
        return false;
    }

    // Round-cap stroke style for arcs, bars, and icons
    D2D1_STROKE_STYLE_PROPERTIES strokeProps = D2D1::StrokeStyleProperties(
        D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
        D2D1_LINE_JOIN_ROUND, 10.0f, D2D1_DASH_STYLE_SOLID, 0.0f);
    impl_->d2dFactory->CreateStrokeStyle(&strokeProps, nullptr, 0, &impl_->roundCapStyle);

    // DirectComposition Device
    if (FAILED(DCompositionCreateDevice(impl_->dxgiDevice.Get(),
                                        __uuidof(IDCompositionDevice),
                                        reinterpret_cast<void**>(impl_->dcompDevice.GetAddressOf())))) {
        return false;
    }

    // DirectWrite Factory
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,
                                   __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(impl_->dwriteFactory.GetAddressOf())))) {
        return false;
    }

    // WIC Imaging Factory
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&impl_->wicFactory)))) {
        return false;
    }

    setFontConfig(cfg.fontSans, cfg.fontMono, cfg.fontIcon);
    return true;
}

void GraphicsDevice::shutdown() {
    if (!impl_) return;
    clearCaches();
    impl_->roundCapStyle.Reset();
    impl_->wicFactory.Reset();
    impl_->dwriteFactory.Reset();
    impl_->dcompDevice.Reset();
    impl_->d2dDevice.Reset();
    impl_->d2dFactory.Reset();
    impl_->dxgiFactory.Reset();
    impl_->dxgiDevice.Reset();
    impl_->d3dDevice.Reset();
}

bool GraphicsDevice::isValid() const noexcept {
    return impl_ && impl_->d2dDevice && impl_->dcompDevice && impl_->dwriteFactory;
}

void GraphicsDevice::setFontConfig(const std::wstring& sans, const std::wstring& mono, const std::wstring& icon) {
    if (!impl_ || !impl_->dwriteFactory) return;
    impl_->fontSans = pickFirstInstalled(impl_->dwriteFactory.Get(),
                                         { sans, L"Inter", L"Segoe UI Variable Text", L"Segoe UI" },
                                         L"Segoe UI");
    impl_->fontMono = pickFirstInstalled(impl_->dwriteFactory.Get(),
                                         { mono, L"Cascadia Mono", L"JetBrains Mono", L"Consolas" },
                                         L"Consolas");
    impl_->fontIcon = pickFirstInstalled(impl_->dwriteFactory.Get(),
                                         { icon, L"Segoe MDL2 Assets", L"Segoe Fluent Icons" },
                                         L"Segoe MDL2 Assets");
    impl_->textFormats.clear();
}

void GraphicsDevice::clearIconCache() {
    if (impl_) impl_->iconCache.clear();
}

void GraphicsDevice::clearCaches() {
    if (!impl_) return;
    impl_->iconCache.clear();
    impl_->textFormats.clear();
    impl_->filletCache.clear();
    impl_->tabularTypography.Reset();
}

void GraphicsDevice::commit() {
    if (impl_ && impl_->dcompDevice) {
        impl_->dcompDevice->Commit();
    }
}

// ============================================================================
// DrawSurface
// ============================================================================

DrawSurface::DrawSurface() : impl_(std::make_unique<Impl>()) {}
DrawSurface::~DrawSurface() { shutdown(); }

bool DrawSurface::init(GraphicsDevice& device, HWND hwnd, int width, int height, float dpiScale) {
    shutdown();
    if (!device.isValid() || !hwnd) return false;

    auto* dev = device.impl();
    impl_->dev = dev;
    impl_->hwnd = hwnd;
    width_ = std::max(1, width);
    height_ = std::max(1, height);
    dpiScale_ = std::max(0.5f, dpiScale);

    // Create Direct2D DeviceContext
    if (FAILED(dev->d2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &impl_->dc))) {
        shutdown();
        return false;
    }
    impl_->dc->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    impl_->dc->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE); // Best for alpha surfaces!

    if (FAILED(impl_->dc->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &impl_->brush))) {
        shutdown();
        return false;
    }

    // Create premultiplied-alpha DXGI composition swapchain
    DXGI_SWAP_CHAIN_DESC1 scDesc{};
    scDesc.Width = static_cast<UINT>(width_);
    scDesc.Height = static_cast<UINT>(height_);
    scDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    scDesc.Stereo = FALSE;
    scDesc.SampleDesc.Count = 1;
    scDesc.SampleDesc.Quality = 0;
    scDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scDesc.BufferCount = 2;
    scDesc.Scaling = DXGI_SCALING_STRETCH;
    scDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    scDesc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    scDesc.Flags = 0;

    if (FAILED(dev->dxgiFactory->CreateSwapChainForComposition(
            dev->dxgiDevice.Get(), &scDesc, nullptr, &impl_->swapChain))) {
        shutdown();
        return false;
    }

    if (!impl_->createTargetBitmap(dpiScale_)) {
        shutdown();
        return false;
    }

    // Bind swapchain to DirectComposition visual attached to HWND
    if (FAILED(dev->dcompDevice->CreateTargetForHwnd(hwnd, TRUE, &impl_->dcompTarget))) {
        shutdown();
        return false;
    }
    if (FAILED(dev->dcompDevice->CreateVisual(&impl_->dcompVisual))) {
        shutdown();
        return false;
    }
    if (FAILED(impl_->dcompVisual->SetContent(impl_->swapChain.Get()))) {
        shutdown();
        return false;
    }
    if (FAILED(impl_->dcompTarget->SetRoot(impl_->dcompVisual.Get()))) {
        shutdown();
        return false;
    }
    dev->dcompDevice->Commit();

    impl_->ctxImpl.dev = dev;
    impl_->ctxImpl.dc = impl_->dc.Get();
    impl_->ctxImpl.brush = impl_->brush.Get();
    impl_->ctxImpl.width = static_cast<float>(width_) / dpiScale_;
    impl_->ctxImpl.height = static_cast<float>(height_) / dpiScale_;
    impl_->ctxImpl.dpiScale = dpiScale_;
    ctx_.setImpl(&impl_->ctxImpl);

    return true;
}

void DrawSurface::shutdown() {
    ctx_.setImpl(nullptr);
    if (!impl_) return;
    if (impl_->inDraw && impl_->dc) {
        impl_->dc->EndDraw();
        impl_->inDraw = false;
    }
    impl_->ctxImpl = RenderCtxImpl{};
    impl_->dcompVisual.Reset();
    impl_->dcompTarget.Reset();
    impl_->targetBitmap.Reset();
    impl_->brush.Reset();
    if (impl_->dc) impl_->dc->SetTarget(nullptr);
    impl_->dc.Reset();
    impl_->swapChain.Reset();
    impl_->dev = nullptr;
    impl_->hwnd = nullptr;
    width_ = 0;
    height_ = 0;
}

bool DrawSurface::isValid() const noexcept {
    return impl_ && impl_->swapChain && impl_->dc && impl_->targetBitmap;
}

bool DrawSurface::resize(int width, int height, float dpiScale) {
    if (!isValid()) return false;
    int nw = std::max(1, width);
    int nh = std::max(1, height);
    float ndpi = std::max(0.5f, dpiScale);

    if (nw == width_ && nh == height_ && std::fabs(ndpi - dpiScale_) < 0.001f) {
        return true;
    }

    width_ = nw;
    height_ = nh;
    dpiScale_ = ndpi;

    impl_->dc->SetTarget(nullptr);
    impl_->targetBitmap.Reset();

    HRESULT hr = impl_->swapChain->ResizeBuffers(
        0, static_cast<UINT>(nw), static_cast<UINT>(nh), DXGI_FORMAT_UNKNOWN, 0);
    if (FAILED(hr)) return false;

    if (!impl_->createTargetBitmap(ndpi)) return false;

    impl_->ctxImpl.width = static_cast<float>(nw) / ndpi;
    impl_->ctxImpl.height = static_cast<float>(nh) / ndpi;
    impl_->ctxImpl.dpiScale = ndpi;
    return true;
}

RenderCtx* DrawSurface::beginDraw(const Color& clearColor) {
    if (!isValid()) return nullptr;
    impl_->ctxImpl.transformStack.clear();
    while (!impl_->ctxImpl.layerStack.empty()) {
        impl_->ctxImpl.releaseLayer(std::move(impl_->ctxImpl.layerStack.back()));
        impl_->ctxImpl.layerStack.pop_back();
    }
    impl_->ctxImpl.layerPushed.clear();

    impl_->dc->BeginDraw();
    impl_->inDraw = true;
    impl_->dc->SetTransform(D2D1::Matrix3x2F::Identity());
    // Clear in premultiplied alpha space
    D2D1_COLOR_F cc = D2D1::ColorF(
        clearColor.r * clearColor.a,
        clearColor.g * clearColor.a,
        clearColor.b * clearColor.a,
        clearColor.a);
    impl_->dc->Clear(cc);
    return &ctx_;
}

bool DrawSurface::endDraw(bool waitVSync, bool autoCommit) {
    if (!isValid() || !impl_->inDraw) return false;

    // Drain any unbalanced transforms/layers gracefully
    while (!impl_->ctxImpl.layerStack.empty()) {
        impl_->dc->PopLayer();
        impl_->ctxImpl.releaseLayer(std::move(impl_->ctxImpl.layerStack.back()));
        impl_->ctxImpl.layerStack.pop_back();
    }
    impl_->ctxImpl.layerPushed.clear();
    impl_->ctxImpl.transformStack.clear();

    HRESULT hr = impl_->dc->EndDraw();
    impl_->inDraw = false;
    if (hr == D2DERR_RECREATE_TARGET) {
        impl_->ctxImpl.layerPool.clear();
        return false;
    }

    HRESULT phr = impl_->swapChain->Present(waitVSync ? 1 : 0, 0);
    if (phr == DXGI_ERROR_DEVICE_REMOVED || phr == DXGI_ERROR_DEVICE_RESET) {
        impl_->ctxImpl.layerPool.clear();
        return false;
    }

    if (autoCommit && impl_->dev && impl_->dev->dcompDevice) {
        impl_->dev->dcompDevice->Commit();
    }
    return SUCCEEDED(hr) && SUCCEEDED(phr);
}

// ============================================================================
// Window Creation Helper
// ============================================================================

HWND createOverlayWindow(HINSTANCE hInstance, const wchar_t* className, const wchar_t* title,
                         int x, int y, int w, int h,
                         bool clickThrough, bool noActivate, WNDPROC wndProc, void* userData)
{
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = wndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = className;
    wc.style = CS_HREDRAW | CS_VREDRAW;

    ATOM atom = RegisterClassExW(&wc);
    if (!atom && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return nullptr;
    }

    DWORD exStyle = WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOPMOST | WS_EX_TOOLWINDOW;
    if (clickThrough) exStyle |= WS_EX_TRANSPARENT;
    if (noActivate)   exStyle |= WS_EX_NOACTIVATE;

    DWORD style = WS_POPUP;
    HWND hwnd = CreateWindowExW(exStyle, className, title, style,
                                x, y, w, h, nullptr, nullptr, hInstance, userData);
    return hwnd;
}

void applyHollowFrameRegion(HWND hwnd, int w, int h, int thickness, int barW, int innerRounding,
                            const std::vector<Rect>& extraBoxes)
{
    if (!hwnd || w <= 0 || h <= 0) return;

    if (thickness <= 0 && extraBoxes.empty()) {
        HRGN empty = CreateRectRgn(0, 0, 0, 0);
        SetWindowRgn(hwnd, empty, FALSE);
        return;
    }

    HRGN frameRgn = CreateRectRgn(0, 0, 0, 0);
    if (thickness > 0) {
        HRGN outer = CreateRectRgn(0, 0, w, h);
        int left = thickness + std::max(0, barW);
        int top = thickness;
        int right = std::max(left, w - thickness);
        int bottom = std::max(top, h - thickness);
        // Include a +1px allowance so curved corners aren't clipped tightly inside D2D anti-aliasing
        int dia = std::max(0, innerRounding * 2);
        HRGN inner = (dia > 0)
            ? CreateRoundRectRgn(left, top, right + 1, bottom + 1, dia, dia)
            : CreateRectRgn(left, top, right, bottom);
        CombineRgn(frameRgn, outer, inner, RGN_DIFF);
        DeleteObject(outer);
        DeleteObject(inner);

        // Also exclude BarWindow strip [thickness, thickness, thickness + barW, h - thickness]
        // so FrameWindow never overlaps BarWindow (zero double-alpha and zero click conflict!)
        if (barW > 0) {
            HRGN barCut = CreateRectRgn(thickness, top, thickness + barW, bottom);
            CombineRgn(frameRgn, frameRgn, barCut, RGN_DIFF);
            DeleteObject(barCut);
        }
    }

    for (const auto& r : extraBoxes) {
        if (r.empty()) continue;
        int x0 = static_cast<int>(std::floor(r.x));
        int y0 = static_cast<int>(std::floor(r.y));
        int x1 = static_cast<int>(std::ceil(r.right()));
        int y1 = static_cast<int>(std::ceil(r.bottom()));
        if (x1 > x0 && y1 > y0) {
            HRGN box = CreateRectRgn(x0, y0, x1, y1);
            CombineRgn(frameRgn, frameRgn, box, RGN_OR);
            DeleteObject(box);
        }
    }

    // System takes ownership of frameRgn on success
    if (!SetWindowRgn(hwnd, frameRgn, FALSE)) {
        DeleteObject(frameRgn);
    }
}

void applyRectsRegion(HWND hwnd, const std::vector<Rect>& rects) {
    if (!hwnd) return;
    HRGN rgn = CreateRectRgn(0, 0, 0, 0);
    for (const auto& r : rects) {
        if (r.empty()) continue;
        int x0 = static_cast<int>(std::floor(r.x)) - 2;
        int y0 = static_cast<int>(std::floor(r.y)) - 2;
        int x1 = static_cast<int>(std::ceil(r.right())) + 2;
        int y1 = static_cast<int>(std::ceil(r.bottom())) + 2;
        if (x1 > x0 && y1 > y0) {
            HRGN box = CreateRectRgn(x0, y0, x1, y1);
            CombineRgn(rgn, rgn, box, RGN_OR);
            DeleteObject(box);
        }
    }
    if (!SetWindowRgn(hwnd, rgn, FALSE)) {
        DeleteObject(rgn);
    }
}

// ============================================================================
// RenderCtx Implementation
// ============================================================================

void RenderCtx::fillRect(const Rect& r, const Color& col) {
    if (!impl_ || r.empty() || col.a <= 0.001f) return;
    impl_->setColor(col);
    impl_->dc->FillRectangle(toD2DRect(r), impl_->brush);
}

void RenderCtx::strokeRect(const Rect& r, float strokeWidth, const Color& col) {
    if (!impl_ || r.empty() || strokeWidth <= 0.0f || col.a <= 0.001f) return;
    impl_->setColor(col);
    impl_->dc->DrawRectangle(toD2DRect(r.inset(strokeWidth * 0.5f)), impl_->brush, strokeWidth);
}

void RenderCtx::fillRoundedRect(const Rect& r, float radius, const Color& col) {
    fillRoundedRect(r, radius, radius, col);
}

void RenderCtx::fillRoundedRect(const Rect& r, float rx, float ry, const Color& col) {
    if (!impl_ || r.empty() || col.a <= 0.001f) return;
    impl_->setColor(col);
    impl_->dc->FillRoundedRectangle(toD2DRounded(r, rx, ry), impl_->brush);
}

void RenderCtx::strokeRoundedRect(const Rect& r, float radius, float strokeWidth, const Color& col) {
    if (!impl_ || r.empty() || strokeWidth <= 0.0f || col.a <= 0.001f) return;
    impl_->setColor(col);
    Rect insetR = r.inset(strokeWidth * 0.5f);
    float rad = std::max(0.0f, radius - strokeWidth * 0.5f);
    impl_->dc->DrawRoundedRectangle(toD2DRounded(insetR, rad, rad), impl_->brush, strokeWidth);
}

void RenderCtx::fillLine(Vec2 a, Vec2 b, float strokeWidth, const Color& col, bool roundCap) {
    if (!impl_ || strokeWidth <= 0.0f || col.a <= 0.001f) return;
    impl_->setColor(col);
    impl_->dc->DrawLine(D2D1::Point2F(a.x, a.y), D2D1::Point2F(b.x, b.y),
                        impl_->brush, strokeWidth,
                        roundCap ? impl_->dev->roundCapStyle.Get() : nullptr);
}

void RenderCtx::fillVerticalGradientRect(const Rect& r, const Color& topCol, const Color& bottomCol) {
    if (!impl_ || r.empty() || (topCol.a <= 0.001f && bottomCol.a <= 0.001f)) return;
    D2D1_GRADIENT_STOP stops[2] = {
        { 0.0f, toD2D(topCol) },
        { 1.0f, toD2D(bottomCol) },
    };
    ComPtr<ID2D1GradientStopCollection> coll;
    if (FAILED(impl_->dc->CreateGradientStopCollection(stops, 2, &coll)) || !coll) return;
    ComPtr<ID2D1LinearGradientBrush> grad;
    if (FAILED(impl_->dc->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(r.x, r.y),
                                                D2D1::Point2F(r.x, r.bottom())),
            coll.Get(), &grad)) || !grad) return;
    impl_->dc->FillRectangle(toD2DRect(r), grad.Get());
}

void RenderCtx::fillRadialGlow(float cx, float cy, float radius, const Color& innerCol, const Color& outerCol) {
    if (!impl_ || radius <= 0.1f || (innerCol.a <= 0.001f && outerCol.a <= 0.001f)) return;
    D2D1_GRADIENT_STOP stops[3] = {
        { 0.0f, toD2D(innerCol) },
        { 0.45f, toD2D(Color::lerp(innerCol, outerCol, 0.58f)) },
        { 1.0f, toD2D(outerCol) },
    };
    ComPtr<ID2D1GradientStopCollection> coll;
    if (FAILED(impl_->dc->CreateGradientStopCollection(stops, 3, &coll)) || !coll) return;
    ComPtr<ID2D1RadialGradientBrush> grad;
    if (FAILED(impl_->dc->CreateRadialGradientBrush(
            D2D1::RadialGradientBrushProperties(D2D1::Point2F(cx, cy), D2D1::Point2F(0.0f, 0.0f), radius, radius),
            coll.Get(), &grad)) || !grad) return;
    impl_->dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius), grad.Get());
}

void RenderCtx::strokePolyline(const Vec2* pts, size_t count, float strokeWidth, const Color& col, bool roundCap) {
    if (!impl_ || !pts || count < 2 || strokeWidth <= 0.0f || col.a <= 0.001f) return;
    ComPtr<ID2D1PathGeometry> geom;
    if (FAILED(impl_->dev->d2dFactory->CreatePathGeometry(&geom)) || !geom) return;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(geom->Open(&sink)) || !sink) return;
    sink->BeginFigure(D2D1::Point2F(pts[0].x, pts[0].y), D2D1_FIGURE_BEGIN_HOLLOW);
    for (size_t i = 1; i < count; ++i) {
        sink->AddLine(D2D1::Point2F(pts[i].x, pts[i].y));
    }
    sink->EndFigure(D2D1_FIGURE_END_OPEN);
    if (FAILED(sink->Close())) return;
    impl_->setColor(col);
    impl_->dc->DrawGeometry(geom.Get(), impl_->brush, strokeWidth,
                            roundCap ? impl_->dev->roundCapStyle.Get() : nullptr);
}

void RenderCtx::fillWaveArea(const Vec2* ridgePts, size_t count, float bottomY,
                             const Color& topCol, const Color& bottomCol) {
    if (!impl_ || !ridgePts || count < 2 || (topCol.a <= 0.001f && bottomCol.a <= 0.001f)) return;
    float minY = ridgePts[0].y;
    for (size_t i = 1; i < count; ++i) {
        if (ridgePts[i].y < minY) minY = ridgePts[i].y;
    }
    if (bottomY <= minY + 0.1f) return;

    ComPtr<ID2D1PathGeometry> geom;
    if (FAILED(impl_->dev->d2dFactory->CreatePathGeometry(&geom)) || !geom) return;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(geom->Open(&sink)) || !sink) return;

    sink->BeginFigure(D2D1::Point2F(ridgePts[0].x, bottomY), D2D1_FIGURE_BEGIN_FILLED);
    for (size_t i = 0; i < count; ++i) {
        sink->AddLine(D2D1::Point2F(ridgePts[i].x, ridgePts[i].y));
    }
    sink->AddLine(D2D1::Point2F(ridgePts[count - 1].x, bottomY));
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    if (FAILED(sink->Close())) return;

    D2D1_GRADIENT_STOP stops[2] = {
        { 0.0f, toD2D(topCol) },
        { 1.0f, toD2D(bottomCol) },
    };
    ComPtr<ID2D1GradientStopCollection> coll;
    if (FAILED(impl_->dc->CreateGradientStopCollection(stops, 2, &coll)) || !coll) return;
    ComPtr<ID2D1LinearGradientBrush> grad;
    if (FAILED(impl_->dc->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(ridgePts[0].x, minY),
                                                D2D1::Point2F(ridgePts[0].x, bottomY)),
            coll.Get(), &grad)) || !grad) return;
    impl_->dc->FillGeometry(geom.Get(), grad.Get());
}

void RenderCtx::fillCircle(float cx, float cy, float radius, const Color& col) {
    if (!impl_ || radius <= 0.0f || col.a <= 0.001f) return;
    impl_->setColor(col);
    impl_->dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius), impl_->brush);
}

void RenderCtx::strokeCircle(float cx, float cy, float radius, float strokeWidth, const Color& col) {
    if (!impl_ || radius <= 0.0f || strokeWidth <= 0.0f || col.a <= 0.001f) return;
    impl_->setColor(col);
    impl_->dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius), impl_->brush, strokeWidth);
}

void RenderCtx::strokeArc(float cx, float cy, float radius, float startDeg, float sweepDeg,
                          float strokeWidth, const Color& col, bool roundCap) {
    if (!impl_ || radius <= 0.0f || strokeWidth <= 0.0f || col.a <= 0.001f) return;
    float absSweep = std::fabs(sweepDeg);
    if (absSweep < 0.1f) return;
    if (absSweep >= 359.9f) {
        strokeCircle(cx, cy, radius, strokeWidth, col);
        return;
    }

    constexpr float kDegToRad = 3.14159265358979323846f / 180.0f;
    // 0 degrees = 12 o'clock (top), clockwise positive
    float a0 = (startDeg - 90.0f) * kDegToRad;
    float a1 = (startDeg + sweepDeg - 90.0f) * kDegToRad;

    D2D1_POINT_2F p0 = D2D1::Point2F(cx + std::cos(a0) * radius, cy + std::sin(a0) * radius);
    D2D1_POINT_2F p1 = D2D1::Point2F(cx + std::cos(a1) * radius, cy + std::sin(a1) * radius);

    ComPtr<ID2D1PathGeometry> path;
    if (FAILED(impl_->dev->d2dFactory->CreatePathGeometry(&path)) || !path) return;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(path->Open(&sink)) || !sink) return;

    sink->BeginFigure(p0, D2D1_FIGURE_BEGIN_HOLLOW);
    D2D1_ARC_SEGMENT arc{};
    arc.point = p1;
    arc.size = D2D1::SizeF(radius, radius);
    arc.rotationAngle = 0.0f;
    arc.sweepDirection = (sweepDeg >= 0.0f) ? D2D1_SWEEP_DIRECTION_CLOCKWISE : D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE;
    arc.arcSize = (absSweep > 180.0f) ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL;
    sink->AddArc(arc);
    sink->EndFigure(D2D1_FIGURE_END_OPEN);
    sink->Close();

    impl_->setColor(col);
    impl_->dc->DrawGeometry(path.Get(), impl_->brush, strokeWidth,
                            roundCap ? impl_->dev->roundCapStyle.Get() : nullptr);
}

void RenderCtx::fillConcaveFillet(float x, float y, float r, Corner solidCorner, const Color& col) {
    if (!impl_ || r <= 0.25f || col.a <= 0.001f) return;

    const int radiusPx = std::max(1, static_cast<int>(std::lround(r)));
    ID2D1PathGeometry* path = impl_->dev->getFilletGeometry(radiusPx, solidCorner);
    if (!path) return;

    D2D1_MATRIX_3X2_F prevTf;
    impl_->dc->GetTransform(&prevTf);

    const float rf = static_cast<float>(radiusPx);
    if (std::fabs(r - rf) > 0.001f) {
        const float s = r / rf;
        impl_->dc->SetTransform(D2D1::Matrix3x2F::Scale(s, s) * D2D1::Matrix3x2F::Translation(x, y) * prevTf);
    } else {
        impl_->dc->SetTransform(D2D1::Matrix3x2F::Translation(x, y) * prevTf);
    }

    impl_->setColor(col);
    impl_->dc->FillGeometry(path, impl_->brush);
    impl_->dc->SetTransform(prevTf);
}

void RenderCtx::drawFrameWithCutout(float w, float h, float thickness, float innerRounding, const Color& col) {
    if (!impl_ || w <= 0.0f || h <= 0.0f || thickness <= 0.0f || col.a <= 0.001f) return;

    ComPtr<ID2D1RectangleGeometry> outer;
    if (FAILED(impl_->dev->d2dFactory->CreateRectangleGeometry(D2D1::RectF(0, 0, w, h), &outer)) || !outer) return;

    Rect innerRect{ thickness, thickness, std::max(0.0f, w - thickness * 2.0f), std::max(0.0f, h - thickness * 2.0f) };
    float r = std::clamp(innerRounding, 0.0f, std::min(innerRect.w, innerRect.h) * 0.5f);

    ComPtr<ID2D1RoundedRectangleGeometry> inner;
    if (FAILED(impl_->dev->d2dFactory->CreateRoundedRectangleGeometry(
            D2D1::RoundedRect(toD2DRect(innerRect), r, r), &inner)) || !inner) return;

    ComPtr<ID2D1PathGeometry> combined;
    if (FAILED(impl_->dev->d2dFactory->CreatePathGeometry(&combined)) || !combined) return;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(combined->Open(&sink)) || !sink) return;

    HRESULT hr = outer->CombineWithGeometry(inner.Get(), D2D1_COMBINE_MODE_EXCLUDE, nullptr, sink.Get());
    sink->Close();
    if (FAILED(hr)) return;

    impl_->setColor(col);
    impl_->dc->FillGeometry(combined.Get(), impl_->brush);
}

void RenderCtx::fillPillToggle(const Rect& r, float progress, const Color& trackOff, const Color& trackOn,
                               const Color& knobOff, const Color& knobOn) {
    if (!impl_ || r.empty()) return;
    float p = std::clamp(progress, 0.0f, 1.0f);
    float rad = r.h * 0.5f;
    Color trackCol = Color::lerp(trackOff, trackOn, p);
    fillRoundedRect(r, rad, trackCol);

    float pad = std::max(2.5f, r.h * 0.14f);
    float knobSize = std::max(4.0f, r.h - pad * 2.0f);
    // Subtle M3 knob expand when active
    float knobRadOff = knobSize * 0.42f;
    float knobRadOn  = knobSize * 0.50f;
    float knobRad = knobRadOff + (knobRadOn - knobRadOff) * p;
    float cxMin = r.x + pad + knobSize * 0.5f;
    float cxMax = r.right() - pad - knobSize * 0.5f;
    float cx = cxMin + (cxMax - cxMin) * p;
    float cy = r.centerY();

    fillCircle(cx, cy, knobRad, Color::lerp(knobOff, knobOn, p));
}

void RenderCtx::fillLinearBar(const Rect& r, float value01, const Color& trackCol, const Color& fillCol, float radius) {
    if (!impl_ || r.empty()) return;
    float rad = (radius < 0.0f) ? (r.h * 0.5f) : radius;
    fillRoundedRect(r, rad, trackCol);
    float v = std::clamp(value01, 0.0f, 1.0f);
    if (v > 0.002f) {
        float fw = std::max(std::min(r.w, r.h * 0.8f), r.w * v);
        if (v < 0.02f) fw = r.w * v;
        fillRoundedRect({ r.x, r.y, std::min(r.w, fw), r.h }, rad, fillCol);
    }
}

void RenderCtx::fillVerticalBar(const Rect& r, float value01, const Color& trackCol, const Color& fillCol, float radius) {
    if (!impl_ || r.empty()) return;
    float rad = (radius < 0.0f) ? (r.w * 0.5f) : radius;
    fillRoundedRect(r, rad, trackCol);
    float v = std::clamp(value01, 0.0f, 1.0f);
    if (v > 0.002f) {
        float fh = std::max(std::min(r.h, r.w * 0.8f), r.h * v);
        if (v < 0.02f) fh = r.h * v;
        fh = std::min(r.h, fh);
        fillRoundedRect({ r.x, r.bottom() - fh, r.w, fh }, rad, fillCol);
    }
}

void RenderCtx::drawText(const std::wstring& text, const Rect& r, float size,
                         FontWeight weight, const Color& col,
                         HAlign hAlign, VAlign vAlign, FontFamily family,
                         bool ellipsis, bool tabularNums) {
    if (!impl_ || text.empty() || r.empty() || col.a <= 0.001f) return;

    std::wstring fam = impl_->dev->resolveFamily(family);
    IDWriteTextFormat* fmt = impl_->dev->getTextFormat(fam, size, weight, hAlign, vAlign, ellipsis);
    if (!fmt) return;

    impl_->setColor(col);

    if (!tabularNums) {
        impl_->dc->DrawText(text.c_str(), static_cast<UINT32>(text.size()),
                            fmt, toD2DRect(r), impl_->brush,
                            D2D1_DRAW_TEXT_OPTIONS_CLIP | D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
        return;
    }

    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(impl_->dev->dwriteFactory->CreateTextLayout(
            text.c_str(), static_cast<UINT32>(text.size()), fmt,
            std::max(1.0f, r.w), std::max(1.0f, r.h), &layout)) || !layout) {
        impl_->dc->DrawText(text.c_str(), static_cast<UINT32>(text.size()),
                            fmt, toD2DRect(r), impl_->brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
        return;
    }

    if (IDWriteTypography* typo = impl_->dev->getTabularTypography()) {
        DWRITE_TEXT_RANGE range{ 0, static_cast<UINT32>(text.size()) };
        layout->SetTypography(typo, range);
    }

    impl_->dc->DrawTextLayout(D2D1::Point2F(r.x, r.y), layout.Get(), impl_->brush,
                              D2D1_DRAW_TEXT_OPTIONS_CLIP | D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
}

Vec2 RenderCtx::measureText(const std::wstring& text, float size, FontWeight weight, FontFamily family) {
    if (!impl_ || text.empty()) return { 0.0f, 0.0f };
    std::wstring fam = impl_->dev->resolveFamily(family);
    IDWriteTextFormat* fmt = impl_->dev->getTextFormat(fam, size, weight, HAlign::Left, VAlign::Top, false);
    if (!fmt) return { 0.0f, 0.0f };

    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(impl_->dev->dwriteFactory->CreateTextLayout(
            text.c_str(), static_cast<UINT32>(text.size()), fmt, 4096.0f, 4096.0f, &layout)) || !layout) {
        return { 0.0f, 0.0f };
    }

    DWRITE_TEXT_METRICS m{};
    if (FAILED(layout->GetMetrics(&m))) return { 0.0f, 0.0f };
    return { m.widthIncludingTrailingWhitespace, m.height };
}

void RenderCtx::drawIconGlyph(wchar_t glyph, const Rect& r, float size, const Color& col,
                              HAlign hAlign, VAlign vAlign) {
    std::wstring s(1, glyph);
    drawText(s, r, size, FontWeight::Regular, col, hAlign, vAlign, FontFamily::Icon, false, false);
}

void RenderCtx::drawBrandIcon(BrandIcon icon, const Rect& r, const Color& col) {
    if (!impl_ || r.empty() || col.a <= 0.001f) return;
    float cx = r.centerX();
    float cy = r.centerY();
    float rad = std::min(r.w, r.h) * 0.42f;
    impl_->setColor(col);

    switch (icon) {
        case BrandIcon::WinLite: {
            // Original sleek WinLite++ ringed celestial planet orb + tiny orbiting moon
            // Drawn in tilted space (-22°) so back half of ring sweeps cleanly behind the planet.
            const float planetR = rad * 0.56f;
            const float ringRx  = rad * 1.06f;
            const float ringRy  = rad * 0.34f;
            const float ringW   = std::max(1.5f, rad * 0.16f);

            D2D1_MATRIX_3X2_F prevTf;
            impl_->dc->GetTransform(&prevTf);
            impl_->dc->SetTransform(D2D1::Matrix3x2F::Rotation(-22.0f, D2D1::Point2F(cx, cy)) * prevTf);

            // Back arc of orbital ring (top half: 180° -> 360°)
            ComPtr<ID2D1PathGeometry> backArc;
            if (SUCCEEDED(impl_->dev->d2dFactory->CreatePathGeometry(&backArc)) && backArc) {
                ComPtr<ID2D1GeometrySink> sink;
                if (SUCCEEDED(backArc->Open(&sink)) && sink) {
                    sink->BeginFigure(D2D1::Point2F(cx - ringRx, cy), D2D1_FIGURE_BEGIN_HOLLOW);
                    D2D1_ARC_SEGMENT seg{};
                    seg.point = D2D1::Point2F(cx + ringRx, cy);
                    seg.size = D2D1::SizeF(ringRx, ringRy);
                    seg.rotationAngle = 0.0f;
                    seg.sweepDirection = D2D1_SWEEP_DIRECTION_CLOCKWISE;
                    seg.arcSize = D2D1_ARC_SIZE_SMALL;
                    sink->AddArc(seg);
                    sink->EndFigure(D2D1_FIGURE_END_OPEN);
                    sink->Close();
                    impl_->setColor(col.withAlpha(col.a * 0.52f));
                    impl_->dc->DrawGeometry(backArc.Get(), impl_->brush, ringW, impl_->dev->roundCapStyle.Get());
                }
            }

            // Solid celestial core orb
            fillCircle(cx, cy, planetR, col);

            // Front arc of orbital ring (bottom half: 0° -> 180°, crisp full alpha)
            ComPtr<ID2D1PathGeometry> frontArc;
            if (SUCCEEDED(impl_->dev->d2dFactory->CreatePathGeometry(&frontArc)) && frontArc) {
                ComPtr<ID2D1GeometrySink> sink;
                if (SUCCEEDED(frontArc->Open(&sink)) && sink) {
                    sink->BeginFigure(D2D1::Point2F(cx + ringRx, cy), D2D1_FIGURE_BEGIN_HOLLOW);
                    D2D1_ARC_SEGMENT seg{};
                    seg.point = D2D1::Point2F(cx - ringRx, cy);
                    seg.size = D2D1::SizeF(ringRx, ringRy);
                    seg.rotationAngle = 0.0f;
                    seg.sweepDirection = D2D1_SWEEP_DIRECTION_CLOCKWISE;
                    seg.arcSize = D2D1_ARC_SIZE_SMALL;
                    sink->AddArc(seg);
                    sink->EndFigure(D2D1_FIGURE_END_OPEN);
                    sink->Close();
                    impl_->setColor(col);
                    impl_->dc->DrawGeometry(frontArc.Get(), impl_->brush, ringW, impl_->dev->roundCapStyle.Get());
                }
            }

            // Tiny orbiting moon dot on upper-right edge
            fillCircle(cx + ringRx * 0.72f, cy - ringRy * 0.68f, std::max(1.4f, rad * 0.14f), col);

            impl_->dc->SetTransform(prevTf);
            break;
        }
        case BrandIcon::Sparkle: {
            // 4-petal smooth sparkle
            ComPtr<ID2D1PathGeometry> path;
            if (FAILED(impl_->dev->d2dFactory->CreatePathGeometry(&path)) || !path) return;
            ComPtr<ID2D1GeometrySink> sink;
            if (FAILED(path->Open(&sink)) || !sink) return;

            float k = rad * 0.28f;
            sink->BeginFigure(D2D1::Point2F(cx, cy - rad), D2D1_FIGURE_BEGIN_FILLED);
            sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(
                D2D1::Point2F(cx + k, cy - k), D2D1::Point2F(cx + rad, cy)));
            sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(
                D2D1::Point2F(cx + k, cy + k), D2D1::Point2F(cx, cy + rad)));
            sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(
                D2D1::Point2F(cx - k, cy + k), D2D1::Point2F(cx - rad, cy)));
            sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(
                D2D1::Point2F(cx - k, cy - k), D2D1::Point2F(cx, cy - rad)));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
            impl_->dc->FillGeometry(path.Get(), impl_->brush);
            break;
        }

        case BrandIcon::Windows: {
            float gap = std::max(1.5f, rad * 0.16f);
            float cell = rad * 0.78f - gap * 0.5f;
            float cr = std::max(1.0f, cell * 0.18f);
            fillRoundedRect({ cx - gap * 0.5f - cell, cy - gap * 0.5f - cell, cell, cell }, cr, col);
            fillRoundedRect({ cx + gap * 0.5f,        cy - gap * 0.5f - cell, cell, cell }, cr, col);
            fillRoundedRect({ cx - gap * 0.5f - cell, cy + gap * 0.5f,        cell, cell }, cr, col);
            fillRoundedRect({ cx + gap * 0.5f,        cy + gap * 0.5f,        cell, cell }, cr, col);
            break;
        }

        case BrandIcon::Search: {
            float lr = rad * 0.58f;
            float lcx = cx - rad * 0.14f;
            float lcy = cy - rad * 0.14f;
            float sw = std::max(1.6f, rad * 0.18f);
            strokeCircle(lcx, lcy, lr, sw, col);
            fillLine({ lcx + lr * 0.72f, lcy + lr * 0.72f }, { cx + rad * 0.78f, cy + rad * 0.78f }, sw, col, true);
            break;
        }
    }
}

void RenderCtx::drawWeatherIcon(WeatherIconKind kind, const Rect& r, const Color& primary, const Color& accent) {
    if (!impl_ || r.empty()) return;
    float cx = r.centerX();
    float cy = r.centerY();
    float s = std::min(r.w, r.h);

    auto drawCloud = [&](float ox, float oy, float cw, const Color& col) {
        float ch = cw * 0.56f;
        fillRoundedRect({ ox - cw * 0.5f, oy - ch * 0.30f, cw, ch * 0.68f }, ch * 0.34f, col);
        fillCircle(ox - cw * 0.16f, oy - ch * 0.22f, cw * 0.23f, col);
        fillCircle(ox + cw * 0.14f, oy - ch * 0.14f, cw * 0.19f, col);
    };

    switch (kind) {
        case WeatherIconKind::ClearDay: {
            float sr = s * 0.22f;
            fillCircle(cx, cy, sr, accent);
            constexpr float kPi = 3.14159265f;
            for (int i = 0; i < 8; ++i) {
                float ang = i * (kPi * 0.25f);
                float r0 = sr * 1.38f;
                float r1 = s * 0.43f;
                fillLine({ cx + std::cos(ang) * r0, cy + std::sin(ang) * r0 },
                         { cx + std::cos(ang) * r1, cy + std::sin(ang) * r1 },
                         std::max(1.6f, s * 0.055f), accent, true);
            }
            break;
        }
        case WeatherIconKind::ClearNight: {
            // Crescent moon using two circles excluded
            float mr = s * 0.30f;
            ComPtr<ID2D1EllipseGeometry> g1, g2;
            impl_->dev->d2dFactory->CreateEllipseGeometry(D2D1::Ellipse(D2D1::Point2F(cx, cy), mr, mr), &g1);
            impl_->dev->d2dFactory->CreateEllipseGeometry(D2D1::Ellipse(D2D1::Point2F(cx + mr * 0.42f, cy - mr * 0.28f), mr * 0.85f, mr * 0.85f), &g2);
            if (g1 && g2) {
                ComPtr<ID2D1PathGeometry> out;
                impl_->dev->d2dFactory->CreatePathGeometry(&out);
                ComPtr<ID2D1GeometrySink> sink;
                if (out && SUCCEEDED(out->Open(&sink))) {
                    g1->CombineWithGeometry(g2.Get(), D2D1_COMBINE_MODE_EXCLUDE, nullptr, sink.Get());
                    sink->Close();
                    impl_->setColor(accent);
                    impl_->dc->FillGeometry(out.Get(), impl_->brush);
                }
            }
            fillCircle(cx + s * 0.26f, cy - s * 0.26f, std::max(1.4f, s * 0.04f), primary);
            break;
        }
        case WeatherIconKind::PartlyCloudy:
            fillCircle(cx - s * 0.14f, cy - s * 0.14f, s * 0.19f, accent);
            drawCloud(cx + s * 0.04f, cy + s * 0.12f, s * 0.66f, primary);
            break;

        case WeatherIconKind::Cloudy:
        case WeatherIconKind::Unknown:
            drawCloud(cx, cy + s * 0.04f, s * 0.72f, primary);
            break;

        case WeatherIconKind::Rain:
            drawCloud(cx, cy - s * 0.06f, s * 0.68f, primary);
            for (int i = -1; i <= 1; ++i) {
                float dx = cx + i * s * 0.18f;
                fillLine({ dx, cy + s * 0.20f }, { dx - s * 0.06f, cy + s * 0.36f },
                         std::max(1.8f, s * 0.06f), accent, true);
            }
            break;

        case WeatherIconKind::Storm:
            drawCloud(cx, cy - s * 0.08f, s * 0.70f, primary);
            fillLine({ cx + s * 0.02f, cy + s * 0.12f }, { cx - s * 0.08f, cy + s * 0.26f }, std::max(2.0f, s * 0.065f), accent, true);
            fillLine({ cx - s * 0.08f, cy + s * 0.26f }, { cx + s * 0.06f, cy + s * 0.26f }, std::max(2.0f, s * 0.065f), accent, true);
            fillLine({ cx + s * 0.06f, cy + s * 0.26f }, { cx - s * 0.06f, cy + s * 0.42f }, std::max(2.0f, s * 0.065f), accent, true);
            break;

        case WeatherIconKind::Snow:
            drawCloud(cx, cy - s * 0.06f, s * 0.68f, primary);
            for (int i = -1; i <= 1; ++i) {
                fillCircle(cx + i * s * 0.19f, cy + s * 0.28f + (i == 0 ? s * 0.06f : 0.0f),
                           std::max(1.8f, s * 0.055f), accent);
            }
            break;

        case WeatherIconKind::Fog:
            for (int i = -1; i <= 1; ++i) {
                float dy = cy + i * s * 0.16f;
                float hw = s * (i == 0 ? 0.34f : 0.26f);
                fillLine({ cx - hw, dy }, { cx + hw, dy }, std::max(2.0f, s * 0.065f), primary, true);
            }
            break;

        case WeatherIconKind::Wind:
            fillLine({ cx - s * 0.32f, cy - s * 0.12f }, { cx + s * 0.22f, cy - s * 0.12f }, std::max(1.8f, s * 0.06f), primary, true);
            fillLine({ cx - s * 0.26f, cy + s * 0.04f }, { cx + s * 0.30f, cy + s * 0.04f }, std::max(1.8f, s * 0.06f), accent, true);
            fillLine({ cx - s * 0.18f, cy + s * 0.20f }, { cx + s * 0.16f, cy + s * 0.20f }, std::max(1.8f, s * 0.06f), primary, true);
            break;
    }
}

void RenderCtx::drawMediaIcon(MediaIconKind kind, const Rect& r, const Color& col) {
    if (!impl_ || r.empty() || col.a <= 0.001f) return;
    float cx = r.centerX();
    float cy = r.centerY();
    float rad = std::min(r.w, r.h) * 0.38f;
    impl_->setColor(col);

    auto fillTriangle = [&](Vec2 a, Vec2 b, Vec2 c) {
        ComPtr<ID2D1PathGeometry> path;
        if (FAILED(impl_->dev->d2dFactory->CreatePathGeometry(&path)) || !path) return;
        ComPtr<ID2D1GeometrySink> sink;
        if (FAILED(path->Open(&sink)) || !sink) return;
        sink->BeginFigure(D2D1::Point2F(a.x, a.y), D2D1_FIGURE_BEGIN_FILLED);
        sink->AddLine(D2D1::Point2F(b.x, b.y));
        sink->AddLine(D2D1::Point2F(c.x, c.y));
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        sink->Close();
        impl_->dc->FillGeometry(path.Get(), impl_->brush);
    };

    switch (kind) {
        case MediaIconKind::Play:
            fillTriangle({ cx - rad * 0.45f, cy - rad * 0.72f },
                         { cx + rad * 0.78f, cy },
                         { cx - rad * 0.45f, cy + rad * 0.72f });
            break;
        case MediaIconKind::Pause: {
            float bw = std::max(2.5f, rad * 0.42f);
            float bh = rad * 1.40f;
            float gap = std::max(2.2f, rad * 0.28f);
            fillRoundedRect({ cx - gap * 0.5f - bw, cy - bh * 0.5f, bw, bh }, bw * 0.35f, col);
            fillRoundedRect({ cx + gap * 0.5f,      cy - bh * 0.5f, bw, bh }, bw * 0.35f, col);
            break;
        }
        case MediaIconKind::Next:
            fillTriangle({ cx - rad * 0.62f, cy - rad * 0.62f },
                         { cx + rad * 0.36f, cy },
                         { cx - rad * 0.62f, cy + rad * 0.62f });
            fillRoundedRect({ cx + rad * 0.40f, cy - rad * 0.62f, std::max(2.0f, rad * 0.26f), rad * 1.24f }, 1.2f, col);
            break;
        case MediaIconKind::Prev:
            fillTriangle({ cx + rad * 0.62f, cy - rad * 0.62f },
                         { cx - rad * 0.36f, cy },
                         { cx + rad * 0.62f, cy + rad * 0.62f });
            fillRoundedRect({ cx - rad * 0.66f, cy - rad * 0.62f, std::max(2.0f, rad * 0.26f), rad * 1.24f }, 1.2f, col);
            break;
        case MediaIconKind::MusicNote: {
            float sw = std::max(1.8f, rad * 0.22f);
            fillCircle(cx - rad * 0.35f, cy + rad * 0.52f, rad * 0.28f, col);
            fillCircle(cx + rad * 0.42f, cy + rad * 0.34f, rad * 0.28f, col);
            fillLine({ cx - rad * 0.14f, cy + rad * 0.48f }, { cx - rad * 0.14f, cy - rad * 0.56f }, sw, col, true);
            fillLine({ cx + rad * 0.63f, cy + rad * 0.30f }, { cx + rad * 0.63f, cy - rad * 0.72f }, sw, col, true);
            fillLine({ cx - rad * 0.14f, cy - rad * 0.56f }, { cx + rad * 0.63f, cy - rad * 0.72f }, sw * 1.4f, col, true);
            break;
        }
        case MediaIconKind::Power: {
            float sw = std::max(1.8f, rad * 0.22f);
            strokeArc(cx, cy + rad * 0.06f, rad * 0.74f, 38.0f, 284.0f, sw, col, true);
            fillLine({ cx, cy - rad * 0.85f }, { cx, cy - rad * 0.06f }, sw, col, true);
            break;
        }
        case MediaIconKind::VolumeHigh:
            drawIconGlyph(icons::Volume3, r, std::min(r.w, r.h) * 0.78f, col);
            break;
        case MediaIconKind::VolumeLow:
            drawIconGlyph(icons::Volume1, r, std::min(r.w, r.h) * 0.78f, col);
            break;
        case MediaIconKind::VolumeMute:
            drawIconGlyph(icons::Mute, r, std::min(r.w, r.h) * 0.78f, col);
            break;
    }
}

void RenderCtx::drawHIcon(HICON hIcon, const Rect& r, float alpha) {
    if (!impl_ || !hIcon || r.empty() || alpha <= 0.001f) return;
    ID2D1Bitmap* bmp = impl_->dev->getOrLoadIcon(hIcon, impl_->dc);
    if (!bmp) return;
    impl_->dc->DrawBitmap(bmp, toD2DRect(r), std::clamp(alpha, 0.0f, 1.0f),
                          D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
}

void RenderCtx::pushClipRect(const Rect& r) {
    if (!impl_) return;
    impl_->dc->PushAxisAlignedClip(toD2DRect(r), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
}

void RenderCtx::popClipRect() {
    if (!impl_) return;
    impl_->dc->PopAxisAlignedClip();
}

void RenderCtx::pushClipRounded(const Rect& r, float radius) {
    if (!impl_) return;
    ComPtr<ID2D1RoundedRectangleGeometry> geom;
    if (FAILED(impl_->dev->d2dFactory->CreateRoundedRectangleGeometry(
            toD2DRounded(r, radius, radius), &geom)) || !geom) {
        impl_->layerPushed.push_back(false);
        return;
    }

    ComPtr<ID2D1Layer> layer = impl_->acquireLayer();
    if (!layer) {
        impl_->layerPushed.push_back(false);
        return;
    }

    D2D1_LAYER_PARAMETERS lp = D2D1::LayerParameters(
        toD2DRect(r), geom.Get(), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
        D2D1::IdentityMatrix(), 1.0f, nullptr, D2D1_LAYER_OPTIONS_NONE);
    impl_->dc->PushLayer(&lp, layer.Get());
    impl_->layerStack.push_back(std::move(layer));
    impl_->layerPushed.push_back(true);
}

void RenderCtx::popClip() {
    if (!impl_) return;
    impl_->popTrackedLayer();
}

void RenderCtx::pushTranslate(float dx, float dy) {
    if (!impl_) return;
    D2D1_MATRIX_3X2_F prev;
    impl_->dc->GetTransform(&prev);
    impl_->transformStack.push_back(prev);
    impl_->dc->SetTransform(D2D1::Matrix3x2F::Translation(dx, dy) * prev);
}

void RenderCtx::pushScale(float sx, float sy, float cx, float cy) {
    if (!impl_) return;
    D2D1_MATRIX_3X2_F prev;
    impl_->dc->GetTransform(&prev);
    impl_->transformStack.push_back(prev);
    impl_->dc->SetTransform(D2D1::Matrix3x2F::Scale(sx, sy, D2D1::Point2F(cx, cy)) * prev);
}

void RenderCtx::pushRotate(float degrees, float cx, float cy) {
    if (!impl_) return;
    D2D1_MATRIX_3X2_F prev;
    impl_->dc->GetTransform(&prev);
    impl_->transformStack.push_back(prev);
    impl_->dc->SetTransform(D2D1::Matrix3x2F::Rotation(degrees, D2D1::Point2F(cx, cy)) * prev);
}

void RenderCtx::popTransform() {
    if (!impl_ || impl_->transformStack.empty()) return;
    D2D1_MATRIX_3X2_F prev = impl_->transformStack.back();
    impl_->transformStack.pop_back();
    impl_->dc->SetTransform(prev);
}

void RenderCtx::pushOpacity(float alpha) {
    if (!impl_) return;
    if (alpha >= 0.995f) {
        impl_->layerPushed.push_back(false);
        return;
    }
    ComPtr<ID2D1Layer> layer = impl_->acquireLayer();
    if (!layer) {
        impl_->layerPushed.push_back(false);
        return;
    }
    D2D1_LAYER_PARAMETERS lp = D2D1::LayerParameters(
        D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
        D2D1::IdentityMatrix(), std::clamp(alpha, 0.0f, 1.0f), nullptr, D2D1_LAYER_OPTIONS_NONE);
    impl_->dc->PushLayer(&lp, layer.Get());
    impl_->layerStack.push_back(std::move(layer));
    impl_->layerPushed.push_back(true);
}

void RenderCtx::popOpacity() {
    if (!impl_) return;
    impl_->popTrackedLayer();
}

void RenderCtx::drawSoftShadow(const Rect& r, float radius, float spread, float alpha) {
    if (!impl_ || r.empty() || spread <= 0.0f || alpha <= 0.001f) return;
    // Ultra-light 2-pass shadow optimized for GT 710 100Hz fillrate (zero Gaussian blur cost!)
    const float outerExpand = std::min(spread, 10.0f);
    const float innerExpand = outerExpand * 0.45f;
    fillRoundedRect({ r.x - outerExpand, r.y - outerExpand * 0.5f + 3.0f,
                      r.w + outerExpand * 2.0f, r.h + outerExpand * 1.5f },
                    radius + outerExpand, Color{ 0.0f, 0.0f, 0.0f, alpha * 0.34f });
    fillRoundedRect({ r.x - innerExpand, r.y - innerExpand * 0.4f + 1.5f,
                      r.w + innerExpand * 2.0f, r.h + innerExpand * 1.2f },
                    radius + innerExpand, Color{ 0.0f, 0.0f, 0.0f, alpha * 0.46f });
}

float RenderCtx::width() const noexcept { return impl_ ? impl_->width : 0.0f; }
float RenderCtx::height() const noexcept { return impl_ ? impl_->height : 0.0f; }
float RenderCtx::dpiScale() const noexcept { return impl_ ? impl_->dpiScale : 1.0f; }

} // namespace winlite
