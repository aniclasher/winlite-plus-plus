#include "session.hpp"

#include <algorithm>
#include <cmath>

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

inline float cubicBezierOvershoot(float t) noexcept {
    t = clamp01(t);
    const float c1 = 1.35f;
    const float c3 = c1 + 1.0f;
    float u = t - 1.0f;
    return 1.0f + c3 * u * u * u + c1 * u * u;
}

inline float effectiveBorder(const AppState& state) noexcept {
    return (state.config.borderEnabled && !state.fullscreenHidden) ? state.config.borderThickness : 0.0f;
}

struct SessionItemSpec {
    const wchar_t* label;
    wchar_t glyph;
    ActionKind action;
    bool destructive;
};

constexpr SessionItemSpec kItems[5] = {
    { L"Shutdown", icons::Power,   ActionKind::PowerShutdown, true  },
    { L"Restart",  icons::Restart, ActionKind::PowerRestart,  true  },
    { L"Sign Out", icons::SignOut, ActionKind::PowerSignOut,  true  },
    { L"Sleep",    icons::Sleep,   ActionKind::PowerSleep,    false },
    { L"Lock",     icons::Lock,    ActionKind::PowerLock,     false },
};

} // namespace

Rect SessionModule::itemRect(int idx) const noexcept {
    const float padX = 14.0f;
    const float padY = 18.0f;
    const float gap = 10.0f;
    const float btnW = kWidth - padX * 2.0f;
    const float btnH = 52.0f;
    return {
        padX,
        padY + static_cast<float>(idx) * (btnH + gap),
        btnW,
        btnH
    };
}

int SessionModule::hitTest(float x, float y) const noexcept {
    for (int i = 0; i < kItemCount; ++i) {
        if (itemRect(i).contains(x, y)) return i;
    }
    return -1;
}

Rect SessionModule::getBounds(const AppState& state) const {
    float b = effectiveBorder(state);
    return {
        state.monitorW - b - kWidth,
        (state.monitorH - kHeight) * 0.5f,
        kWidth,
        kHeight
    };
}

void SessionModule::layout(const AppState& state) {
    (void)state;
}

void SessionModule::onOpen(const AppState& state) {
    (void)state;
    open_ = true;
    openAnim_ = 0.0f;
    hoverIdx_ = -1;
    focusedIdx_ = 0;
    confirmIdx_ = -1;
    confirmTimerSec_ = 0.0f;
    confirmAnim_.fill(0.0f);
}

void SessionModule::onClose() {
    open_ = false;
    hoverIdx_ = -1;
    confirmIdx_ = -1;
    confirmTimerSec_ = 0.0f;
    confirmAnim_.fill(0.0f);
}

bool SessionModule::update(float dt, const AppState& state) {
    dt = clampf(dt, 0.0005f, 0.05f);
    const float scale = (state.config.animScale > 0.05f) ? state.config.animScale : 1.0f;
    const float spFast = 18.0f / scale;

    bool animating = false;
    if (open_) {
        animating |= stepToward(openAnim_, 1.0f, dt, 14.0f / scale, 0.002f);
    }

    if (confirmIdx_ >= 0) {
        confirmTimerSec_ -= dt;
        if (confirmTimerSec_ <= 0.0f) {
            confirmIdx_ = -1;
            confirmTimerSec_ = 0.0f;
        } else {
            animating = true;
        }
    }

    for (int i = 0; i < kItemCount; ++i) {
        bool highlighted = (hoverIdx_ == i) || (hoverIdx_ < 0 && focusedIdx_ == i);
        animating |= stepToward(hoverAnim_[i], highlighted ? 1.0f : 0.0f, dt, spFast);
        animating |= stepToward(confirmAnim_[i], (confirmIdx_ == i) ? 1.0f : 0.0f, dt, spFast);
    }

    return animating;
}

void SessionModule::render(RenderCtx& ctx, const AppState& state) {
    const Palette& p = state.palette;
    const float R = clampf(state.config.drawerCornerRadius, 0.0f, 36.0f);

    const float openEased = cubicBezierOvershoot(openAnim_);
    const float slideX = (1.0f - openEased) * 18.0f;
    const bool useOpenAnim = openAnim_ < 0.998f;

    ctx.pushClipRect({ 0.0f, 0.0f, kWidth, kHeight });
    if (useOpenAnim) {
        ctx.pushOpacity(clamp01(openAnim_));
        ctx.pushTranslate(slideX, 0.0f);
    }

    // Drawer background melting into right frame edge (left corners rounded R=22)
    Color baseSurface = p.surface.withAlpha(clampf(state.config.surfaceAlpha, 0.85f, 1.0f));
    ctx.fillRoundedRect({ 0.0f, 0.0f, kWidth + R, kHeight }, R, baseSurface);
    ctx.strokeRoundedRect({ 0.5f, 0.5f, kWidth + R, kHeight - 1.0f }, R, 1.0f, p.outlineVariant.mulAlpha(0.45f));

    for (int i = 0; i < kItemCount; ++i) {
        const auto& spec = kItems[i];
        Rect base = itemRect(i);
        const float hov = hoverAnim_[i];
        const float conf = confirmAnim_[i];

        // Expressive pill expand on hover/focus
        float expandX = 2.0f * hov;
        float expandY = 1.0f * hov;
        Rect r = { base.x - expandX, base.y - expandY, base.w + expandX * 2.0f, base.h + expandY * 2.0f };

        Color normalHover = spec.destructive ? p.error.withAlpha(0.20f) : p.primaryContainer;
        Color normalBg = Color::lerp(p.surfaceContainerHigh, normalHover, hov);
        Color confirmBg = p.error.withAlpha(0.92f);
        Color bg = Color::lerp(normalBg, confirmBg, conf);

        Color normalFg = Color::lerp(p.onSurface,
                                     spec.destructive ? p.error : p.onPrimaryContainer, hov);
        Color fg = Color::lerp(normalFg, p.onError, conf);

        Color badgeBg = Color::lerp(
            Color::lerp(p.surfaceContainerHighest.mulAlpha(0.75f),
                        spec.destructive ? p.error.mulAlpha(0.20f) : p.primary.mulAlpha(0.22f),
                        hov),
            p.onError.mulAlpha(0.18f),
            conf);

        Color iconFg = Color::lerp(
            Color::lerp(spec.destructive ? p.error.mulAlpha(0.85f) : p.onSurfaceVariant,
                        spec.destructive ? p.error : p.primary,
                        hov),
            p.onError,
            conf);

        // Clip rounded pill for draining confirm progress bar
        ctx.pushClipRounded(r, 18.0f);
        ctx.fillRoundedRect(r, 18.0f, bg);

        if (conf > 0.05f && confirmIdx_ == i) {
            const float confirmWindow = clampf(state.config.sessionConfirmTimeoutSec, 1.0f, 10.0f);
            float frac = clamp01(confirmTimerSec_ / confirmWindow);
            ctx.fillRect({ r.x, r.bottom() - 3.5f, r.w * frac, 3.5f }, p.onError.mulAlpha(0.75f));
        }
        ctx.popClip();

        if (hov > 0.05f || conf > 0.05f) {
            Color strokeCol = Color::lerp(
                (spec.destructive ? p.error : p.primary).mulAlpha(0.32f * hov),
                p.onError.mulAlpha(0.35f),
                conf);
            ctx.strokeRoundedRect(r.inset(0.5f), 17.5f, 1.0f, strokeCol);
        }

        // Left icon circle
        Rect iconBox = { r.x + 9.0f, r.centerY() - 15.0f, 30.0f, 30.0f };
        ctx.fillCircle(iconBox.centerX(), iconBox.centerY(), 15.0f, badgeBg);
        ctx.drawIconGlyph(spec.glyph, iconBox, 14.0f, iconFg);

        // Label (switches to "Click again" when armed)
        std::wstring text = (confirmIdx_ == i) ? L"Click again" : spec.label;
        ctx.drawText(text,
                     { iconBox.right() + 10.0f, r.y, r.right() - iconBox.right() - 16.0f, r.h },
                     (confirmIdx_ == i) ? 11.5f : 12.5f,
                     FontWeight::SemiBold,
                     fg,
                     HAlign::Left, VAlign::Center, FontFamily::Sans, true, false);
    }

    if (useOpenAnim) {
        ctx.popTransform();
        ctx.popOpacity();
    }
    ctx.popClipRect();
}

void SessionModule::triggerItem(int idx, const AppState& state) {
    if (idx < 0 || idx >= kItemCount) return;
    const auto& spec = kItems[idx];

    if (spec.destructive && confirmIdx_ != idx) {
        confirmIdx_ = idx;
        confirmTimerSec_ = clampf(state.config.sessionConfirmTimeoutSec, 1.0f, 10.0f);
        return;
    }

    confirmIdx_ = -1;
    confirmTimerSec_ = 0.0f;
    state.emit(Action::closeDrawer());
    state.emit(Action::simple(spec.action));
}

bool SessionModule::onMouseMove(float x, float y, const AppState& state) {
    (void)state;
    int idx = hitTest(x, y);
    if (idx != hoverIdx_) {
        hoverIdx_ = idx;
        if (idx >= 0) focusedIdx_ = idx;
        return true;
    }
    return false;
}

void SessionModule::onMouseLeave() {
    hoverIdx_ = -1;
}

bool SessionModule::onMouseDown(float x, float y, int button, const AppState& state) {
    if (button != 0) return false;
    int idx = hitTest(x, y);
    if (idx >= 0) {
        focusedIdx_ = idx;
        triggerItem(idx, state);
        return true;
    }
    if (confirmIdx_ >= 0) {
        confirmIdx_ = -1;
        confirmTimerSec_ = 0.0f;
        return true;
    }
    return false;
}

bool SessionModule::onKeyDown(UINT vk, bool ctrl, bool shift, bool alt, const AppState& state) {
    (void)ctrl; (void)shift; (void)alt;
    switch (vk) {
        case VK_UP:
            focusedIdx_ = (focusedIdx_ - 1 + kItemCount) % kItemCount;
            hoverIdx_ = -1;
            if (confirmIdx_ >= 0 && confirmIdx_ != focusedIdx_) {
                confirmIdx_ = -1;
                confirmTimerSec_ = 0.0f;
            }
            return true;
        case VK_DOWN:
            focusedIdx_ = (focusedIdx_ + 1) % kItemCount;
            hoverIdx_ = -1;
            if (confirmIdx_ >= 0 && confirmIdx_ != focusedIdx_) {
                confirmIdx_ = -1;
                confirmTimerSec_ = 0.0f;
            }
            return true;
        case VK_RETURN:
        case VK_SPACE:
            triggerItem(focusedIdx_, state);
            return true;
        case VK_ESCAPE:
            if (confirmIdx_ >= 0) {
                confirmIdx_ = -1;
                confirmTimerSec_ = 0.0f;
            } else {
                state.emit(Action::closeDrawer());
            }
            return true;
        default:
            return false;
    }
}

} // namespace winlite
