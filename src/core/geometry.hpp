#pragma once

#include "../common.hpp"
#include <vector>

namespace winlite {

struct FilletPlacement {
    float x = 0.0f;
    float y = 0.0f;
    float r = 16.0f;
    Corner solidCorner = Corner::TL;
};

namespace geom {

// Helper math
inline float clamp01(float v) noexcept { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
inline float clamp(float v, float lo, float hi) noexcept { return v < lo ? lo : (v > hi ? hi : v); }
inline float lerpf(float a, float b, float t) noexcept { return a + (b - a) * t; }
inline float remap(float v, float inMin, float inMax, float outMin, float outMax) noexcept {
    if (std::fabs(inMax - inMin) < 1e-6f) return outMin;
    return outMin + (v - inMin) / (inMax - inMin) * (outMax - outMin);
}

// Effective border thickness (0 when border disabled or fullscreen hidden)
float effectiveBorderThickness(const ShellConfig& cfg, bool fullscreenHidden = false) noexcept;

// Inner desktop cutout rectangle inside the screen frame
Rect frameInnerRect(float monW, float monH, const ShellConfig& cfg);

// Left vertical bar bounds (screen coordinates)
Rect barRect(float monW, float monH, const ShellConfig& cfg);

// Nominal screen-space rectangle for each attached drawer
Rect dashboardRect(float monW, float monH, const ShellConfig& cfg);
Rect launcherRect(float monW, float monH, const ShellConfig& cfg);
Rect controlCenterRect(float monW, float monH, const ShellConfig& cfg);
Rect sessionRect(float monW, float monH, const ShellConfig& cfg);
Rect notificationsRect(float monW, float monH, const ShellConfig& cfg);
Rect trayRect(float monW, float monH, const ShellConfig& cfg);
Rect altTabRect(float monW, float monH, const ShellConfig& cfg);
Rect drawerRect(DrawerId id, float monW, float monH, const ShellConfig& cfg);

// Edge trigger strip rectangles (top-center for dashboard, bottom-center for launcher)
Rect topEdgeTriggerRect(float monW, float monH, const ShellConfig& cfg);
Rect bottomEdgeTriggerRect(float monW, float monH, const ShellConfig& cfg);

// Computes signature WinLite++ concave fillet placements for an attached drawer.
// progress in [0..1] scales the fillet radius smoothly during drawer open/close!
std::vector<FilletPlacement> getDrawerFillets(
    DrawerId id, const Rect& currentDrawerRect, const ShellConfig& cfg,
    float monW, float monH, float progress = 1.0f);

// Hit testing
bool hitRoundedRect(float px, float py, const Rect& r, float radius) noexcept;
bool hitCircle(float px, float py, float cx, float cy, float radius) noexcept;

} // namespace geom

} // namespace winlite
