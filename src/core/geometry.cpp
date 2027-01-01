#include "geometry.hpp"
#include <algorithm>
#include <cmath>

namespace winlite::geom {

float effectiveBorderThickness(const ShellConfig& cfg, bool fullscreenHidden) noexcept {
    if (!cfg.borderEnabled || fullscreenHidden) return 0.0f;
    return std::max(0.0f, cfg.borderThickness);
}

Rect frameInnerRect(float monW, float monH, const ShellConfig& cfg) {
    float t = cfg.borderEnabled ? std::max(0.0f, cfg.borderThickness) : 0.0f;
    float left = std::max(t, cfg.barWidth);
    return {
        left,
        t,
        std::max(0.0f, monW - left - t),
        std::max(0.0f, monH - t * 2.0f)
    };
}

Rect barRect(float monW, float monH, const ShellConfig& cfg) {
    (void)monW;
    float w = std::max(36.0f, cfg.barWidth);
    return { 0.0f, 0.0f, w, monH };
}

Rect dashboardRect(float monW, float monH, const ShellConfig& cfg) {
    float t = cfg.borderEnabled ? std::max(0.0f, cfg.borderThickness) : 0.0f;
    float w = std::min(760.0f, std::max(460.0f, monW - cfg.barWidth - 120.0f));
    float h = std::min(268.0f, std::max(220.0f, monH * 0.28f));
    float x = cfg.barWidth + (monW - cfg.barWidth - t - w) * 0.5f;
    return { std::round(x), std::round(t), std::round(w), std::round(h) };
}

Rect launcherRect(float monW, float monH, const ShellConfig& cfg) {
    float t = cfg.borderEnabled ? std::max(0.0f, cfg.borderThickness) : 0.0f;
    float w = std::min(580.0f, std::max(400.0f, monW - cfg.barWidth - 120.0f));
    float h = std::min(436.0f, std::max(320.0f, monH * 0.45f));
    float x = cfg.barWidth + (monW - cfg.barWidth - t - w) * 0.5f;
    float y = monH - t - h;
    return { std::round(x), std::round(y), std::round(w), std::round(h) };
}

Rect controlCenterRect(float monW, float monH, const ShellConfig& cfg) {
    float t = cfg.borderEnabled ? std::max(0.0f, cfg.borderThickness) : 0.0f;
    float w = std::min(372.0f, std::max(310.0f, monW * 0.24f));
    float h = std::min(410.0f, std::max(330.0f, monH * 0.42f));
    float x = monW - t - w;
    float y = monH - t - h;
    return { std::round(x), std::round(y), std::round(w), std::round(h) };
}

Rect sessionRect(float monW, float monH, const ShellConfig& cfg) {
    float t = cfg.borderEnabled ? std::max(0.0f, cfg.borderThickness) : 0.0f;
    float w = 132.0f;
    float h = 340.0f;
    float x = monW - t - w;
    float y = (monH - h) * 0.5f;
    return { std::round(x), std::round(y), std::round(w), std::round(h) };
}

Rect notificationsRect(float monW, float monH, const ShellConfig& cfg) {
    float t = cfg.borderEnabled ? std::max(0.0f, cfg.borderThickness) : 0.0f;
    float w = std::min(372.0f, std::max(320.0f, monW * 0.22f));
    float h = std::min(490.0f, std::max(360.0f, monH * 0.48f));
    float x = monW - t - w;
    float y = t;
    return { std::round(x), std::round(y), std::round(w), std::round(h) };
}

Rect trayRect(float monW, float monH, const ShellConfig& cfg) {
    (void)monW;
    float t = cfg.borderEnabled ? std::max(0.0f, cfg.borderThickness) : 0.0f;
    float x = t + std::max(36.0f, cfg.barWidth);
    float w = 264.0f;
    float h = 232.0f;
    float y = monH - t - h;
    return { std::round(x), std::round(y), std::round(w), std::round(h) };
}

Rect altTabRect(float monW, float monH, const ShellConfig& cfg) {
    float t = cfg.borderEnabled ? std::max(0.0f, cfg.borderThickness) : 0.0f;
    float usableW = monW - cfg.barWidth - t;
    float w = std::min(780.0f, std::max(460.0f, usableW * 0.52f));
    float h = std::min(440.0f, std::max(280.0f, monH * 0.44f));
    float x = cfg.barWidth + (usableW - w) * 0.5f;
    float y = (monH - h) * 0.5f;
    return { std::round(x), std::round(y), std::round(w), std::round(h) };
}

Rect drawerRect(DrawerId id, float monW, float monH, const ShellConfig& cfg) {
    switch (id) {
        case DrawerId::Dashboard:     return dashboardRect(monW, monH, cfg);
        case DrawerId::Launcher:      return launcherRect(monW, monH, cfg);
        case DrawerId::ControlCenter: return controlCenterRect(monW, monH, cfg);
        case DrawerId::Session:       return sessionRect(monW, monH, cfg);
        case DrawerId::Notifications: return notificationsRect(monW, monH, cfg);
        case DrawerId::Tray:          return trayRect(monW, monH, cfg);
        case DrawerId::AltTab:        return altTabRect(monW, monH, cfg);
        case DrawerId::None:
        default:                      return {};
    }
}

Rect topEdgeTriggerRect(float monW, float monH, const ShellConfig& cfg) {
    (void)monH;
    float w = std::min(420.0f, monW * 0.26f);
    float h = std::max(2.0f, cfg.edgeTriggerHeight);
    float x = cfg.barWidth + (monW - cfg.barWidth - w) * 0.5f;
    return { x, 0.0f, w, h };
}

Rect bottomEdgeTriggerRect(float monW, float monH, const ShellConfig& cfg) {
    float w = std::min(420.0f, monW * 0.26f);
    float h = std::max(2.0f, cfg.edgeTriggerHeight);
    float x = cfg.barWidth + (monW - cfg.barWidth - w) * 0.5f;
    return { x, monH - h, w, h };
}

std::vector<FilletPlacement> getDrawerFillets(
    DrawerId id, const Rect& r, const ShellConfig& cfg,
    float monW, float monH, float progress)
{
    std::vector<FilletPlacement> out;
    if (id == DrawerId::None || r.empty() || progress <= 0.01f) return out;

    float fr = std::max(0.0f, cfg.borderRounding) * clamp01(progress);
    if (fr < 1.0f) return out;

    float t = cfg.borderEnabled ? std::max(0.0f, cfg.borderThickness) : 0.0f;

    switch (id) {
        case DrawerId::Dashboard:
            // Attached to top edge: fillets flare outward along top frame edge
            out.push_back({ r.left() - fr, t, fr, Corner::TR });
            out.push_back({ r.right(),     t, fr, Corner::TL });
            break;

        case DrawerId::Launcher:
            // Attached to bottom edge: fillets flare outward along bottom frame edge
            out.push_back({ r.left() - fr, monH - t - fr, fr, Corner::BR });
            out.push_back({ r.right(),     monH - t - fr, fr, Corner::BL });
            break;

        case DrawerId::ControlCenter:
            // Attached to bottom-right corner: one fillet above along right edge, one left along bottom edge
            out.push_back({ monW - t - fr, r.top() - fr,  fr, Corner::BR });
            out.push_back({ r.left() - fr, monH - t - fr, fr, Corner::BR });
            break;

        case DrawerId::Notifications:
            // Attached to top-right corner: one fillet left along top edge, one below along right edge
            out.push_back({ r.left() - fr, t,          fr, Corner::TR });
            out.push_back({ monW - t - fr, r.bottom(), fr, Corner::TR });
            break;

        case DrawerId::Tray:
            // Attached to bottom-left bar edge: one fillet above along bar edge, one right along bottom edge
            out.push_back({ r.left(),  r.top() - fr,  fr, Corner::BL });
            out.push_back({ r.right(), monH - t - fr, fr, Corner::BL });
            break;

        case DrawerId::Session:
            // Attached to right edge: fillets above and below along right frame edge
            out.push_back({ monW - t - fr, r.top() - fr, fr, Corner::BR });
            out.push_back({ monW - t - fr, r.bottom(),   fr, Corner::TR });
            break;

        case DrawerId::AltTab:
        case DrawerId::None:
        default:
            break;
    }

    return out;
}

bool hitRoundedRect(float px, float py, const Rect& r, float radius) noexcept {
    if (!r.contains(px, py)) return false;
    float rad = std::clamp(radius, 0.0f, std::min(r.w, r.h) * 0.5f);
    if (rad <= 0.0f) return true;

    float cx = 0.0f, cy = 0.0f;
    bool inCorner = false;
    if (px < r.x + rad && py < r.y + rad) {
        cx = r.x + rad; cy = r.y + rad; inCorner = true;
    } else if (px > r.right() - rad && py < r.y + rad) {
        cx = r.right() - rad; cy = r.y + rad; inCorner = true;
    } else if (px < r.x + rad && py > r.bottom() - rad) {
        cx = r.x + rad; cy = r.bottom() - rad; inCorner = true;
    } else if (px > r.right() - rad && py > r.bottom() - rad) {
        cx = r.right() - rad; cy = r.bottom() - rad; inCorner = true;
    }

    if (!inCorner) return true;
    float dx = px - cx;
    float dy = py - cy;
    return (dx * dx + dy * dy) <= (rad * rad);
}

bool hitCircle(float px, float py, float cx, float cy, float radius) noexcept {
    float dx = px - cx;
    float dy = py - cy;
    return (dx * dx + dy * dy) <= (radius * radius);
}

} // namespace winlite::geom
