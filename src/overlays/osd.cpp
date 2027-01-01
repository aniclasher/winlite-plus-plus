#include "osd.hpp"

#include <cmath>
#include <cstdio>

namespace winlite {
namespace {

inline float clampf(float v, float lo, float hi) noexcept {
    return v < lo ? lo : (v > hi ? hi : v);
}

inline float clamp01(float v) noexcept {
    return clampf(v, 0.0f, 1.0f);
}

inline bool stepToward(float& cur, float target, float dt, float speed, float eps = 0.001f) noexcept {
    float diff = target - cur;
    if (std::fabs(diff) <= eps) {
        cur = target;
        return false;
    }
    float k = 1.0f - std::exp(-speed * dt);
    cur += diff * k;
    if (std::fabs(target - cur) <= eps) {
        cur = target;
        return false;
    }
    return true;
}

inline float effectiveBorder(const AppState& state) noexcept {
    return (state.config.borderEnabled && !state.fullscreenHidden) ? state.config.borderThickness : 0.0f;
}

inline wchar_t osdGlyph(OsdKind kind, float value, bool muted) noexcept {
    if (kind == OsdKind::Brightness) return icons::Brightness;
    if (muted || value <= 0.001f) return icons::Mute;
    if (value < 0.34f) return icons::Volume1;
    if (value < 0.67f) return icons::Volume2;
    return icons::Volume3;
}

} // namespace

void OsdModule::layout(const AppState& state) {
    (void)state;
}

Rect OsdModule::getBounds(const AppState& state) const {
    if (!state.config.osdEnabled || (showAnim_ <= 0.002f && !state.osd.active)) {
        return {};
    }
    const bool isTiling = (state.osd.active ? state.osd.kind : lastKind_) == OsdKind::Tiling;
    const float w = isTiling ? kTilingWidth : kWidth;
    const float h = isTiling ? kTilingHeight : kHeight;
    float b = effectiveBorder(state);
    float shadowPad = 10.0f;
    return {
        state.monitorW - b - kRightGap - w - shadowPad,
        (state.monitorH - h) * 0.5f - shadowPad,
        w + shadowPad * 2.0f + kRightGap,
        h + shadowPad * 2.0f
    };
}

bool OsdModule::update(float dt, const AppState& state) {
    if (!state.config.osdEnabled) {
        showAnim_ = 0.0f;
        return false;
    }
    dt = clampf(dt, 0.0005f, 0.05f);
    const float scale = (state.config.animScale > 0.05f) ? state.config.animScale : 1.0f;

    bool shouldShow = state.osd.active && (state.osd.hideAtMs == 0 || state.nowMs < state.osd.hideAtMs);
    float targetShow = shouldShow ? 1.0f : 0.0f;
    float targetVal = clamp01(state.osd.value);
    float targetMuted = (state.osd.kind == OsdKind::Volume && state.osd.muted) ? 1.0f : 0.0f;

    if (!initialized_) {
        initialized_ = true;
        valueAnim_ = targetVal;
        mutedAnim_ = targetMuted;
        lastKind_ = state.osd.kind;
    } else if (lastKind_ != state.osd.kind) {
        lastKind_ = state.osd.kind;
        valueAnim_ = targetVal;
    }

    bool animating = false;
    animating |= stepToward(showAnim_, targetShow, dt, shouldShow ? (16.0f / scale) : (12.0f / scale), 0.002f);
    animating |= stepToward(valueAnim_, targetVal, dt, 22.0f / scale);
    animating |= stepToward(mutedAnim_, targetMuted, dt, 16.0f / scale);

    return animating;
}

void OsdModule::render(RenderCtx& ctx, const AppState& state) {
    if (!state.config.osdEnabled || showAnim_ <= 0.005f) return;

    const Palette& p = state.palette;
    const float shadowPad = 10.0f;
    const float alpha = clamp01(showAnim_);
    // Smooth slide-in from right edge
    const float slideX = (1.0f - alpha) * 28.0f;

    const OsdKind renderKind = state.osd.active ? state.osd.kind : lastKind_;
    if (renderKind == OsdKind::Tiling) {
        const float radius = kTilingHeight * 0.5f;
        Rect pill = { shadowPad + slideX, shadowPad, kTilingWidth, kTilingHeight };
        const bool isFloating = state.osd.muted || (state.osd.value < 0.5f);

        ctx.pushOpacity(alpha);
        ctx.drawSoftShadow(pill, radius, 8.0f, 0.24f * alpha);
        Color bg = p.surfaceContainer.withAlpha(clampf(state.config.surfaceAlpha + 0.03f, 0.90f, 1.0f));
        ctx.fillRoundedRect(pill, radius, bg);
        ctx.strokeRoundedRect(pill.inset(0.5f), radius - 0.5f, 1.0f,
                              isFloating ? p.outlineVariant.mulAlpha(0.55f) : p.primary.mulAlpha(0.45f));

        const Color iconCol = isFloating ? p.onSurfaceVariant : p.primary;
        const float icx = pill.x + 24.0f;
        const float icy = pill.centerY();
        if (!isFloating) {
            const float x0 = icx - 7.5f;
            const float y0 = icy - 6.0f;
            ctx.fillRoundedRect({ x0, y0, 7.0f, 12.0f }, 1.8f, iconCol);
            ctx.fillRoundedRect({ x0 + 9.0f, y0, 6.0f, 12.0f }, 1.8f, iconCol.withAlpha(0.88f));
        } else {
            const Rect backSq{ icx - 2.0f, icy - 6.5f, 9.0f, 9.0f };
            const Rect frontSq{ icx - 7.0f, icy - 2.5f, 9.0f, 9.0f };
            ctx.strokeRoundedRect(backSq, 1.8f, 1.4f, iconCol.withAlpha(0.75f));
            ctx.fillRoundedRect(frontSq, 1.8f, bg);
            ctx.strokeRoundedRect(frontSq, 1.8f, 1.5f, iconCol);
        }

        Rect textRect = { pill.x + 40.0f, pill.y, pill.w - 52.0f, pill.h };
        ctx.drawText(isFloating ? L"Floating" : L"Tiled", textRect, 13.5f,
                     FontWeight::SemiBold, isFloating ? p.onSurface : p.primary,
                     HAlign::Left, VAlign::Center, FontFamily::Sans, false, false);

        ctx.popOpacity();
        return;
    }

    Rect pill = { shadowPad + slideX, shadowPad, kWidth, kHeight };

    ctx.pushOpacity(alpha);

    // Elevated pill container
    ctx.drawSoftShadow(pill, kPillRadius, 8.0f, 0.24f * alpha);
    Color bg = p.surfaceContainer.withAlpha(clampf(state.config.surfaceAlpha + 0.03f, 0.90f, 1.0f));
    ctx.fillRoundedRect(pill, kPillRadius, bg);
    ctx.strokeRoundedRect(pill.inset(0.5f), kPillRadius - 0.5f, 1.0f, p.outlineVariant.mulAlpha(0.45f));

    const float val = clamp01(valueAnim_);
    const bool isVolMuted = (state.osd.kind == OsdKind::Volume) && state.osd.muted;
    Color accentBase = (state.osd.kind == OsdKind::Brightness) ? p.tertiary : p.primary;
    Color accent = Color::lerp(accentBase, p.error, mutedAnim_);

    // Top icon
    Rect iconRect = { pill.x, pill.y + 12.0f, pill.w, 32.0f };
    ctx.drawIconGlyph(osdGlyph(state.osd.kind, val, isVolMuted), iconRect, 18.0f, accent);

    // Center vertical rounded pill bar
    const float barW = 12.0f;
    Rect barRect = { pill.centerX() - barW * 0.5f, pill.y + 52.0f, barW, 102.0f };
    ctx.fillVerticalBar(barRect, isVolMuted ? 0.0f : val, p.surfaceContainerHighest, accent, barW * 0.5f);

    // Crisp subtle cap dot when muted so bar still communicates state cleanly
    if (mutedAnim_ > 0.05f) {
        ctx.fillRoundedRect({ barRect.x, barRect.bottom() - 10.0f, barW, 10.0f }, 5.0f,
                            p.error.mulAlpha(0.55f * mutedAnim_));
    }

    // Bottom numeric percentage (tabular nums for zero jitter)
    int pct = static_cast<int>(val * 100.0f + 0.5f);
    wchar_t numBuf[16]{};
    std::swprintf(numBuf, 16, L"%d", isVolMuted ? 0 : pct);
    Rect numRect = { pill.x, pill.bottom() - 36.0f, pill.w, 26.0f };
    ctx.drawText(numBuf, numRect, 13.0f, FontWeight::SemiBold,
                 Color::lerp(p.onSurface, p.error, mutedAnim_),
                 HAlign::Center, VAlign::Center, FontFamily::Sans, false, true);

    ctx.popOpacity();
}

} // namespace winlite
