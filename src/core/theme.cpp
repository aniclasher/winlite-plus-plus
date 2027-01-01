#include "theme.hpp"
#include "anim.hpp"

#include <wincodec.h>
#include <wrl/client.h>
#include <array>
#include <cmath>
#include <shlobj.h>

using Microsoft::WRL::ComPtr;

namespace winlite {

namespace {

constexpr float wrapHue(float h) noexcept {
    while (h < 0.0f) h += 360.0f;
    while (h >= 360.0f) h -= 360.0f;
    return h;
}

// Convert HSL (h in [0,360), s,l in [0,1]) to sRGB Color
Color hslToColor(float h, float s, float l, float alpha = 1.0f) noexcept {
    h = wrapHue(h);
    s = std::clamp(s, 0.0f, 1.0f);
    l = std::clamp(l, 0.0f, 1.0f);

    float c = (1.0f - std::fabs(2.0f * l - 1.0f)) * s;
    float hp = h / 60.0f;
    float x = c * (1.0f - std::fabs(std::fmod(hp, 2.0f) - 1.0f));

    float r = 0, g = 0, b = 0;
    if (hp < 1.0f)      { r = c; g = x; b = 0; }
    else if (hp < 2.0f) { r = x; g = c; b = 0; }
    else if (hp < 3.0f) { r = 0; g = c; b = x; }
    else if (hp < 4.0f) { r = 0; g = x; b = c; }
    else if (hp < 5.0f) { r = x; g = 0; b = c; }
    else                { r = c; g = 0; b = x; }

    float m = l - c * 0.5f;
    return { r + m, g + m, b + m, alpha };
}

void rgbToHsv(float r, float g, float b, float& h, float& s, float& v) noexcept {
    float mx = std::max({ r, g, b });
    float mn = std::min({ r, g, b });
    float d = mx - mn;
    v = mx;
    s = (mx > 1e-5f) ? (d / mx) : 0.0f;
    if (d < 1e-5f) {
        h = 0.0f;
    } else if (mx == r) {
        h = 60.0f * std::fmod((g - b) / d + 6.0f, 6.0f);
    } else if (mx == g) {
        h = 60.0f * ((b - r) / d + 2.0f);
    } else {
        h = 60.0f * ((r - g) / d + 4.0f);
    }
}

Color pickOnColor(const Color& bg) noexcept {
    return (bg.luminance() > 0.45f)
        ? Color::fromHex(0x14151C, 1.0f)
        : Color::fromHex(0xF6F7FF, 1.0f);
}

// Track cached wallpaper path + timestamp to avoid redundant WIC decodes
std::wstring g_lastWallPath;
FILETIME g_lastWallTime{};
bool g_lastWallValid = false;
float g_lastWallHue = 230.0f;
float g_lastWallSat = 0.55f;

} // namespace

// ============================================================================
// Default WinLite++ Dark & Light Palettes (exact M3 Expressive tokens from spec)
// ============================================================================

Palette defaultDarkPalette(float surfaceAlpha) {
    Palette p;
    p.surface                 = Color::fromHex(0x121318, surfaceAlpha);
    p.surfaceContainerLowest  = Color::fromHex(0x0D0E13, 1.0f);
    p.surfaceContainerLow     = Color::fromHex(0x1A1B21, 1.0f);
    p.surfaceContainer        = Color::fromHex(0x1E1F25, 1.0f);
    p.surfaceContainerHigh    = Color::fromHex(0x282930, 1.0f);
    p.surfaceContainerHighest = Color::fromHex(0x33343B, 1.0f);

    p.primary                 = Color::fromHex(0xB8C4FF, 1.0f);
    p.onPrimary               = Color::fromHex(0x202C61, 1.0f);
    p.primaryContainer        = Color::fromHex(0x374479, 1.0f);
    p.onPrimaryContainer      = Color::fromHex(0xDCE1FF, 1.0f);

    p.secondary               = Color::fromHex(0xC3C5DD, 1.0f);
    p.onSecondary             = Color::fromHex(0x2C2F42, 1.0f);
    p.tertiary                = Color::fromHex(0xE4BAD9, 1.0f);
    p.onTertiary              = Color::fromHex(0x44263E, 1.0f);

    p.error                   = Color::fromHex(0xFFB4AB, 1.0f);
    p.onError                 = Color::fromHex(0x690005, 1.0f);

    p.onSurface               = Color::fromHex(0xE3E1E9, 1.0f);
    p.onSurfaceVariant        = Color::fromHex(0xC6C5D0, 1.0f);
    p.outlineVariant          = Color::fromHex(0x45464F, 1.0f);
    p.shadow                  = Color::fromHex(0x000000, 0.55f);
    return p;
}

Palette defaultLightPalette(float surfaceAlpha) {
    Palette p;
    p.surface                 = Color::fromHex(0xFAF8FF, surfaceAlpha);
    p.surfaceContainerLowest  = Color::fromHex(0xFFFFFF, 1.0f);
    p.surfaceContainerLow     = Color::fromHex(0xF4F2FA, 1.0f);
    p.surfaceContainer        = Color::fromHex(0xEEECF4, 1.0f);
    p.surfaceContainerHigh    = Color::fromHex(0xE8E6EE, 1.0f);
    p.surfaceContainerHighest = Color::fromHex(0xE2E1E9, 1.0f);

    p.primary                 = Color::fromHex(0x4E5B92, 1.0f);
    p.onPrimary               = Color::fromHex(0xFFFFFF, 1.0f);
    p.primaryContainer        = Color::fromHex(0xDCE1FF, 1.0f);
    p.onPrimaryContainer      = Color::fromHex(0x07164B, 1.0f);

    p.secondary               = Color::fromHex(0x5A5D72, 1.0f);
    p.onSecondary             = Color::fromHex(0xFFFFFF, 1.0f);
    p.tertiary                = Color::fromHex(0x75546F, 1.0f);
    p.onTertiary              = Color::fromHex(0xFFFFFF, 1.0f);

    p.error                   = Color::fromHex(0xBA1A1A, 1.0f);
    p.onError                 = Color::fromHex(0xFFFFFF, 1.0f);

    p.onSurface               = Color::fromHex(0x1A1B21, 1.0f);
    p.onSurfaceVariant        = Color::fromHex(0x45464F, 1.0f);
    p.outlineVariant          = Color::fromHex(0xC6C5D0, 1.0f);
    p.shadow                  = Color::fromHex(0x000000, 0.22f);
    return p;
}

// ============================================================================
// Dynamic Tonal Palette Generator (WCAG-friendly M3 Expressive ramps)
// ============================================================================

Palette generatePaletteFromSeed(float hueDeg, float saturationHint, bool dark, float surfaceAlpha) {
    float h = wrapHue(hueDeg);
    float sPrimary = std::clamp(0.45f + saturationHint * 0.42f, 0.42f, 0.85f);
    float sSurface = std::clamp(0.08f + saturationHint * 0.08f, 0.06f, 0.16f); // Subtle 4-6% visual chroma
    float hTert = wrapHue(h + 62.0f); // Analogous expressive accent
    float hSec  = wrapHue(h + 12.0f);

    Palette p;
    if (dark) {
        p.surface                 = hslToColor(h, sSurface, 0.082f, surfaceAlpha);
        p.surfaceContainerLowest  = hslToColor(h, sSurface, 0.055f, 1.0f);
        p.surfaceContainerLow     = hslToColor(h, sSurface, 0.108f, 1.0f);
        p.surfaceContainer        = hslToColor(h, sSurface, 0.132f, 1.0f);
        p.surfaceContainerHigh    = hslToColor(h, sSurface * 1.05f, 0.172f, 1.0f);
        p.surfaceContainerHighest = hslToColor(h, sSurface * 1.10f, 0.215f, 1.0f);

        p.primary                 = hslToColor(h, sPrimary, 0.80f, 1.0f);
        p.onPrimary               = hslToColor(h, std::min(0.65f, sPrimary), 0.20f, 1.0f);
        p.primaryContainer        = hslToColor(h, std::clamp(sPrimary * 0.65f, 0.26f, 0.56f), 0.30f, 1.0f);
        p.onPrimaryContainer      = hslToColor(h, std::min(0.85f, sPrimary), 0.90f, 1.0f);

        p.secondary               = hslToColor(hSec, 0.26f, 0.79f, 1.0f);
        p.onSecondary             = hslToColor(hSec, 0.24f, 0.21f, 1.0f);
        p.tertiary                = hslToColor(hTert, std::clamp(sPrimary * 0.65f, 0.36f, 0.70f), 0.80f, 1.0f);
        p.onTertiary              = hslToColor(hTert, 0.34f, 0.20f, 1.0f);

        p.error                   = Color::fromHex(0xFFB4AB, 1.0f);
        p.onError                 = Color::fromHex(0x690005, 1.0f);

        p.onSurface               = hslToColor(h, 0.14f, 0.90f, 1.0f);
        p.onSurfaceVariant        = hslToColor(h, 0.12f, 0.76f, 1.0f);
        p.outlineVariant          = hslToColor(h, 0.10f, 0.30f, 1.0f);
        p.shadow                  = Color::fromHex(0x000000, 0.55f);

        // Contrast guard for onPrimary / onPrimaryContainer
        if (p.primary.luminance() - p.onPrimary.luminance() < 0.35f) {
            p.onPrimary = pickOnColor(p.primary);
        }
    } else {
        p.surface                 = hslToColor(h, sSurface * 1.4f, 0.975f, surfaceAlpha);
        p.surfaceContainerLowest  = hslToColor(h, 0.0f, 1.00f, 1.0f);
        p.surfaceContainerLow     = hslToColor(h, sSurface * 1.2f, 0.955f, 1.0f);
        p.surfaceContainer        = hslToColor(h, sSurface * 1.15f, 0.935f, 1.0f);
        p.surfaceContainerHigh    = hslToColor(h, sSurface * 1.15f, 0.910f, 1.0f);
        p.surfaceContainerHighest = hslToColor(h, sSurface * 1.15f, 0.880f, 1.0f);

        p.primary                 = hslToColor(h, std::clamp(sPrimary * 0.72f, 0.34f, 0.65f), 0.40f, 1.0f);
        p.onPrimary               = Color::fromHex(0xFFFFFF, 1.0f);
        p.primaryContainer        = hslToColor(h, std::clamp(sPrimary * 0.85f, 0.40f, 0.85f), 0.90f, 1.0f);
        p.onPrimaryContainer      = hslToColor(h, std::clamp(sPrimary * 0.70f, 0.30f, 0.75f), 0.16f, 1.0f);

        p.secondary               = hslToColor(hSec, 0.18f, 0.39f, 1.0f);
        p.onSecondary             = Color::fromHex(0xFFFFFF, 1.0f);
        p.tertiary                = hslToColor(hTert, 0.34f, 0.40f, 1.0f);
        p.onTertiary              = Color::fromHex(0xFFFFFF, 1.0f);

        p.error                   = Color::fromHex(0xBA1A1A, 1.0f);
        p.onError                 = Color::fromHex(0xFFFFFF, 1.0f);

        p.onSurface               = hslToColor(h, 0.14f, 0.11f, 1.0f);
        p.onSurfaceVariant        = hslToColor(h, 0.10f, 0.30f, 1.0f);
        p.outlineVariant          = hslToColor(h, 0.10f, 0.78f, 1.0f);
        p.shadow                  = Color::fromHex(0x000000, 0.22f);
    }
    return p;
}

// ============================================================================
// Live Wallpaper Extraction via WIC
// ============================================================================

std::wstring getWallpaperPath() {
    // 1. Prefer TranscodedWallpaper (reflects current displayed image even for slideshows/themes)
    wchar_t appData[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, appData))) {
        std::wstring transcoded = std::wstring(appData) + L"\\Microsoft\\Windows\\Themes\\TranscodedWallpaper";
        DWORD attr = GetFileAttributesW(transcoded.c_str());
        if (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
            return transcoded;
        }
    }

    // 2. Fallback to SPI_GETDESKWALLPAPER
    wchar_t wall[MAX_PATH] = {};
    if (SystemParametersInfoW(SPI_GETDESKWALLPAPER, MAX_PATH, wall, 0) && wall[0] != L'\0') {
        return std::wstring(wall);
    }
    return {};
}

bool extractWallpaperSeed(const std::wstring& imagePath, float& outHueDeg, float& outSat) {
    if (imagePath.empty()) return false;

    ComPtr<IWICImagingFactory> wic;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&wic));
    if (FAILED(hr) || !wic) return false;

    ComPtr<IWICBitmapDecoder> decoder;
    hr = wic->CreateDecoderFromFilename(imagePath.c_str(), nullptr, GENERIC_READ,
                                        WICDecodeMetadataCacheOnLoad, &decoder);
    if (FAILED(hr) || !decoder) return false;

    ComPtr<IWICBitmapFrameDecode> frame;
    hr = decoder->GetFrame(0, &frame);
    if (FAILED(hr) || !frame) return false;

    constexpr UINT kSample = 64;
    ComPtr<IWICBitmapScaler> scaler;
    hr = wic->CreateBitmapScaler(&scaler);
    if (FAILED(hr) || !scaler) return false;

    hr = scaler->Initialize(frame.Get(), kSample, kSample, WICBitmapInterpolationModeFant);
    if (FAILED(hr)) return false;

    ComPtr<IWICFormatConverter> converter;
    hr = wic->CreateFormatConverter(&converter);
    if (FAILED(hr) || !converter) return false;

    hr = converter->Initialize(scaler.Get(), GUID_WICPixelFormat32bppBGRA,
                               WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom);
    if (FAILED(hr)) return false;

    std::array<uint8_t, kSample * kSample * 4> pixels{};
    hr = converter->CopyPixels(nullptr, kSample * 4, static_cast<UINT>(pixels.size()), pixels.data());
    if (FAILED(hr)) return false;

    // 36 hue buckets (10 degrees each) weighted by saturation^1.3 * value
    constexpr int kBins = 36;
    std::array<double, kBins> weight{};
    std::array<double, kBins> satSum{};
    std::array<double, kBins> sinSum{};
    std::array<double, kBins> cosSum{};

    constexpr double kPi = 3.14159265358979323846;
    for (UINT i = 0; i < kSample * kSample; ++i) {
        float b = pixels[i * 4 + 0] / 255.0f;
        float g = pixels[i * 4 + 1] / 255.0f;
        float r = pixels[i * 4 + 2] / 255.0f;
        float a = pixels[i * 4 + 3] / 255.0f;
        if (a < 0.5f) continue;

        float h = 0.0f, s = 0.0f, v = 0.0f;
        rgbToHsv(r, g, b, h, s, v);

        // Ignore near-black, near-white, and desaturated neutral pixels
        if (v < 0.10f || s < 0.12f) continue;
        // Downweight blown-out highlights slightly
        float vWeight = (v > 0.92f) ? (1.0f - (v - 0.92f) * 4.0f) : v;
        if (vWeight < 0.05f) continue;

        double w = static_cast<double>(std::pow(s, 1.3f) * vWeight * a);
        int bin = static_cast<int>(h / 10.0f) % kBins;
        if (bin < 0) bin += kBins;

        double rad = h * (kPi / 180.0);
        weight[bin] += w;
        satSum[bin] += w * s;
        sinSum[bin] += w * std::sin(rad);
        cosSum[bin] += w * std::cos(rad);
    }

    int bestBin = -1;
    double bestScore = 0.0;
    for (int i = 0; i < kBins; ++i) {
        // Slight smoothing with neighboring bins so split hues win fairly
        int prev = (i + kBins - 1) % kBins;
        int next = (i + 1) % kBins;
        double score = weight[i] + 0.35 * (weight[prev] + weight[next]);
        if (score > bestScore) {
            bestScore = score;
            bestBin = i;
        }
    }

    if (bestBin < 0 || bestScore < 4.0) {
        return false; // Mostly monochrome / greyscale wallpaper
    }

    // Circular weighted mean around winning bin + its neighbors
    int prev = (bestBin + kBins - 1) % kBins;
    int next = (bestBin + 1) % kBins;
    double tw = weight[prev] + weight[bestBin] + weight[next];
    if (tw <= 1e-6) return false;

    double sx = cosSum[prev] + cosSum[bestBin] + cosSum[next];
    double sy = sinSum[prev] + sinSum[bestBin] + sinSum[next];
    double meanHue = std::atan2(sy, sx) * (180.0 / kPi);
    if (meanHue < 0.0) meanHue += 360.0;

    double meanSat = (satSum[prev] + satSum[bestBin] + satSum[next]) / tw;
    outHueDeg = static_cast<float>(meanHue);
    outSat = static_cast<float>(std::clamp(meanSat, 0.20, 0.95));
    return true;
}

void refreshTheme(AppState& state, bool instant, bool forceReextract) {
    state.isDark = state.config.darkMode;

    bool gotWall = false;
    if (state.config.dynamicWallpaper) {
        std::wstring path = getWallpaperPath();
        if (!path.empty()) {
            WIN32_FILE_ATTRIBUTE_DATA fad{};
            bool statOk = GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad) != 0;
            bool unchanged = g_lastWallValid && !forceReextract && statOk &&
                             path == g_lastWallPath &&
                             fad.ftLastWriteTime.dwLowDateTime == g_lastWallTime.dwLowDateTime &&
                             fad.ftLastWriteTime.dwHighDateTime == g_lastWallTime.dwHighDateTime;

            if (unchanged) {
                gotWall = true;
            } else {
                float hue = 0.0f, sat = 0.0f;
                if (extractWallpaperSeed(path, hue, sat)) {
                    g_lastWallPath = path;
                    if (statOk) g_lastWallTime = fad.ftLastWriteTime;
                    g_lastWallHue = hue;
                    g_lastWallSat = sat;
                    g_lastWallValid = true;
                    gotWall = true;
                } else {
                    g_lastWallValid = false;
                }
            }
        }
    }

    Palette target;
    if (gotWall) {
        state.seedHue = g_lastWallHue;
        state.usingWallpaperSeed = true;
        target = generatePaletteFromSeed(g_lastWallHue, g_lastWallSat, state.config.darkMode, state.config.surfaceAlpha);
    } else {
        state.seedHue = state.config.fallbackSeedHue;
        state.usingWallpaperSeed = false;
        target = state.config.darkMode
            ? defaultDarkPalette(state.config.surfaceAlpha)
            : defaultLightPalette(state.config.surfaceAlpha);
    }

    state.targetPalette = target;
    if (instant) {
        state.palette = target;
    }
}

// ============================================================================
// PaletteAnimator
// ============================================================================

void PaletteAnimator::start(const Palette& current, const Palette& target, float animScale) {
    from_ = current;
    to_ = target;
    elapsed_ = 0.0f;
    duration_ = curveDurationSec(AnimCurve::ExpressiveSlowEffects) * std::max(0.0f, animScale);
    if (duration_ <= 0.001f || current.approxEqual(target, 0.001f)) {
        active_ = false;
    } else {
        active_ = true;
    }
}

bool PaletteAnimator::update(float dt, Palette& outPalette) {
    if (!active_) return false;
    elapsed_ += dt;
    if (elapsed_ >= duration_) {
        outPalette = to_;
        active_ = false;
        return false;
    }
    float t = elapsed_ / duration_;
    float eased = evalCurve(AnimCurve::ExpressiveSlowEffects, t);
    outPalette = Palette::lerp(from_, to_, eased);
    animMarkActive();
    return true;
}

void PaletteAnimator::snap(const Palette& target, Palette& outPalette) {
    from_ = target;
    to_ = target;
    outPalette = target;
    active_ = false;
}

} // namespace winlite
