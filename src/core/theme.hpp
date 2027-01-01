#pragma once

#include "../common.hpp"
#include <string>

namespace winlite {

// Default WinLite++ palettes from Material 3 Expressive design spec
Palette defaultDarkPalette(float surfaceAlpha = 0.94f);
Palette defaultLightPalette(float surfaceAlpha = 0.94f);

// Generates a full WCAG-friendly M3 tonal palette from a seed hue (0..360)
// and saturation/chroma hint (0..1).
Palette generatePaletteFromSeed(float hueDeg, float saturationHint, bool dark, float surfaceAlpha = 0.94f);

// Returns current Windows wallpaper path (prefers TranscodedWallpaper, falls back to SPI_GETDESKWALLPAPER).
std::wstring getWallpaperPath();

// Extracts dominant vibrant hue & saturation from an image file using WIC (64x64 downsample).
// Returns false if image could not be decoded or was completely neutral/grayscale.
bool extractWallpaperSeed(const std::wstring& imagePath, float& outHueDeg, float& outSat);

// Convenience: updates state.targetPalette & state.seedHue from config + wallpaper.
// If instant is true, also snaps state.palette immediately.
void refreshTheme(AppState& state, bool instant = false, bool forceReextract = false);

// Helper that smoothly crossfades state.palette toward state.targetPalette
// using expressiveSlowEffects (300ms * animScale).
class PaletteAnimator {
public:
    void start(const Palette& current, const Palette& target, float animScale);
    bool update(float dt, Palette& outPalette);
    bool isActive() const noexcept { return active_; }
    void snap(const Palette& target, Palette& outPalette);

private:
    Palette from_;
    Palette to_;
    float elapsed_  = 0.0f;
    float duration_ = 0.30f;
    bool active_    = false;
};

} // namespace winlite
