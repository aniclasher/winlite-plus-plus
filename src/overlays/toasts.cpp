#include "toasts.hpp"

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
    const float c1 = 1.18f;
    const float c3 = c1 + 1.0f;
    float u = t - 1.0f;
    return 1.0f + c3 * u * u * u + c1 * u * u;
}

inline float effectiveBorder(const AppState& state) noexcept {
    return (state.config.borderEnabled && !state.fullscreenHidden) ? state.config.borderThickness : 0.0f;
}

} // namespace

void ToastsModule::layout(const AppState& state) {
    syncFromState(state);
}

Color ToastsModule::accentColor(ToastKind kind, const Palette& p, bool isDark) const noexcept {
    switch (kind) {
        case ToastKind::Success:
            return isDark ? Color::fromHex(0x7ED6A7) : Color::fromHex(0x1E7E4D);
        case ToastKind::Warning:
            return isDark ? Color::fromHex(0xF5C77E) : Color::fromHex(0x9A6300);
        case ToastKind::Error:
            return p.error;
        case ToastKind::Info:
        default:
            return p.primary;
    }
}

wchar_t ToastsModule::kindGlyph(ToastKind kind) const noexcept {
    switch (kind) {
        case ToastKind::Success: return icons::CheckMark;
        case ToastKind::Warning: return icons::Warning;
        case ToastKind::Error:   return icons::Error;
        case ToastKind::Info:
        default:                 return icons::Info;
    }
}

Rect ToastsModule::closeBtnRect(const VisualToast& vt) const noexcept {
    return {
        kShadowPad + kCardWidth - 32.0f,
        kShadowPad + vt.y + 10.0f,
        22.0f,
        22.0f
    };
}

void ToastsModule::syncFromState(const AppState& state) {
    for (auto& vt : items_) {
        vt.presentInState = false;
    }

    if (!state.config.toastsEnabled) {
        for (auto& vt : items_) {
            vt.exiting = true;
        }
        return;
    }

    const int maxAllowed = std::clamp(state.config.maxToasts, 1, 10);
    int activeSynced = 0;
    float nextTargetY = 0.0f;
    for (const auto& st : state.toasts) {
        if (!st.dismissing && activeSynced >= maxAllowed) {
            continue;
        }
        if (!st.dismissing) ++activeSynced;
        auto it = std::find_if(items_.begin(), items_.end(),
                               [&](const VisualToast& v) { return v.id == st.id; });
        if (it == items_.end()) {
            VisualToast vt{};
            vt.id = st.id;
            vt.title = st.title;
            vt.body = st.body;
            vt.kind = st.kind;
            vt.createdAtMs = (st.createdAtMs != 0) ? st.createdAtMs : state.nowMs;
            vt.durationMs = st.durationMs;
            vt.hasBody = !st.body.empty();
            vt.cardH = vt.hasBody ? 76.0f : 52.0f;
            vt.enterT = 0.0f;
            vt.y = nextTargetY;
            vt.targetY = nextTargetY;
            vt.progress = 1.0f;
            vt.exiting = st.dismissing;
            vt.presentInState = true;
            items_.push_back(std::move(vt));
        } else {
            it->title = st.title;
            it->body = st.body;
            it->kind = st.kind;
            it->hasBody = !st.body.empty();
            it->cardH = it->hasBody ? 76.0f : 52.0f;
            if (st.durationMs > 0) it->durationMs = st.durationMs;
            if (st.createdAtMs > 0) it->createdAtMs = st.createdAtMs;
            if (st.dismissing) it->exiting = true;
            it->presentInState = true;
        }
    }

    // Recompute target Y positions for active toasts in state order
    float cursorY = 0.0f;
    for (auto& vt : items_) {
        if (!vt.presentInState) {
            vt.exiting = true;
        }
        if (!vt.exiting) {
            bool isBrandNew = (vt.enterT == 0.0f && vt.y == 0.0f && vt.yVel == 0.0f && cursorY > 0.0f);
            vt.targetY = cursorY;
            if (isBrandNew) {
                vt.y = cursorY;
            }
            cursorY += vt.cardH + kCardGap;
        }
    }
}

Rect ToastsModule::getBounds(const AppState& state) const {
    if (!state.config.toastsEnabled || (items_.empty() && state.toasts.empty())) {
        return {};
    }
    float maxBottom = 0.0f;
    for (const auto& vt : items_) {
        float b = std::max(vt.y, vt.targetY) + vt.cardH;
        if (b > maxBottom) maxBottom = b;
    }
    if (maxBottom <= 1.0f && !state.toasts.empty()) {
        maxBottom = static_cast<float>(state.toasts.size()) * 86.0f;
    }
    float b = effectiveBorder(state);
    return {
        state.monitorW - b - kRightGap - kCardWidth - kShadowPad,
        b + kTopGap - kShadowPad,
        kCardWidth + kShadowPad * 2.0f + kRightGap,
        maxBottom + kShadowPad * 2.0f
    };
}

bool ToastsModule::update(float dt, const AppState& state) {
    if (!state.config.toastsEnabled) {
        items_.clear();
        return false;
    }
    syncFromState(state);
    if (items_.empty()) return false;

    dt = clampf(dt, 0.0005f, 0.05f);
    const float scale = (state.config.animScale > 0.05f) ? state.config.animScale : 1.0f;
    bool animating = false;

    // Damped spring constants for staggered vertical stacking
    const float stiffness = 280.0f / (scale * scale);
    const float damping = 26.0f / scale;

    for (auto& vt : items_) {
        // Timeout progress bar & auto-expire
        if (vt.durationMs > 0 && !vt.exiting) {
            uint64_t elapsed = (state.nowMs >= vt.createdAtMs) ? (state.nowMs - vt.createdAtMs) : 0;
            float remaining = 1.0f - static_cast<float>(elapsed) / static_cast<float>(vt.durationMs);
            vt.progress = clamp01(remaining);
            if (elapsed >= vt.durationMs) {
                vt.exiting = true;
                if (vt.presentInState) {
                    Action dismiss;
                    dismiss.kind = ActionKind::DismissToast;
                    dismiss.intVal = vt.id;
                    state.emit(dismiss);
                }
            } else {
                animating = true; // Keep draining bar silky smooth
            }
        }

        // Slide-in / snappy ~160ms ease-out slide-out animation
        if (vt.exiting) {
            if (vt.enterT > 0.0f) {
                vt.enterT = std::max(0.0f, vt.enterT - dt / std::max(0.04f, 0.16f * scale));
                animating = true;
            }
        } else {
            animating |= stepToward(vt.enterT, 1.0f, dt, 16.0f / scale, 0.003f);
        }

        // Vertical spring spacing
        float disp = vt.targetY - vt.y;
        if (std::fabs(disp) > 0.2f || std::fabs(vt.yVel) > 0.5f) {
            float accel = disp * stiffness - vt.yVel * damping;
            vt.yVel += accel * dt;
            vt.y += vt.yVel * dt;
            animating = true;
        } else {
            vt.y = vt.targetY;
            vt.yVel = 0.0f;
        }

        // Close button hover
        float closeTarget = (hoveredCloseId_ == vt.id) ? 1.0f : 0.0f;
        animating |= stepToward(vt.closeHover, closeTarget, dt, 18.0f / scale);
    }

    // Remove finished exiting toasts
    items_.erase(
        std::remove_if(items_.begin(), items_.end(),
                       [](const VisualToast& vt) { return vt.exiting && vt.enterT <= 0.005f; }),
        items_.end());

    return animating;
}

void ToastsModule::render(RenderCtx& ctx, const AppState& state) {
    if (!state.config.toastsEnabled || items_.empty()) return;

    const Palette& p = state.palette;
    for (const auto& vt : items_) {
        const float exitEase = 1.0f - (1.0f - vt.enterT) * (1.0f - vt.enterT) * (1.0f - vt.enterT);
        const float eased = vt.exiting ? exitEase : cubicBezierOvershoot(vt.enterT);
        const float alpha = clamp01(vt.exiting ? (vt.enterT * vt.enterT) : vt.enterT);
        const float slideX = (1.0f - eased) * (kCardWidth + 24.0f);

        Rect card = { kShadowPad + slideX, kShadowPad + vt.y, kCardWidth, vt.cardH };
        Color accent = accentColor(vt.kind, p, state.isDark);

        ctx.pushOpacity(alpha);
        ctx.drawSoftShadow(card, kCornerRadius, 8.0f, 0.22f * alpha);

        ctx.pushClipRounded(card, kCornerRadius);
        Color bg = p.surfaceContainer.withAlpha(clampf(state.config.surfaceAlpha + 0.03f, 0.92f, 1.0f));
        ctx.fillRoundedRect(card, kCornerRadius, bg);

        // Left colored accent strip
        ctx.fillRoundedRect({ card.x + 1.0f, card.y + 10.0f, 3.5f, card.h - 20.0f }, 1.75f, accent);

        // Icon badge
        Rect badge = { card.x + 14.0f, card.y + (vt.hasBody ? 16.0f : 12.0f), 28.0f, 28.0f };
        ctx.fillCircle(badge.centerX(), badge.centerY(), 14.0f, accent.mulAlpha(0.18f));
        ctx.drawIconGlyph(kindGlyph(vt.kind), badge, 13.0f, accent);

        // Text block
        float tx = badge.right() + 11.0f;
        float tw = card.right() - tx - 36.0f;
        if (vt.hasBody) {
            ctx.drawText(vt.title, { tx, card.y + 11.0f, tw, 20.0f },
                         12.5f, FontWeight::SemiBold, p.onSurface,
                         HAlign::Left, VAlign::Center, FontFamily::Sans, true, false);
            ctx.drawText(vt.body, { tx, card.y + 32.0f, tw, 34.0f },
                         11.2f, FontWeight::Regular, p.onSurfaceVariant,
                         HAlign::Left, VAlign::Top, FontFamily::Sans, true, false);
        } else {
            ctx.drawText(vt.title, { tx, card.y + 10.0f, tw, card.h - 22.0f },
                         12.5f, FontWeight::SemiBold, p.onSurface,
                         HAlign::Left, VAlign::Center, FontFamily::Sans, true, false);
        }

        // Bottom draining timeout progress bar
        if (vt.durationMs > 0) {
            float barH = 3.0f;
            ctx.fillRect({ card.x, card.bottom() - barH, card.w, barH },
                         p.surfaceContainerHighest.mulAlpha(0.55f));
            ctx.fillRect({ card.x, card.bottom() - barH, card.w * clamp01(vt.progress), barH },
                         accent.mulAlpha(0.92f));
        }

        ctx.popClip();

        // Crisp subtle border around card
        ctx.strokeRoundedRect(card.inset(0.5f), kCornerRadius - 0.5f, 1.0f,
                              p.outlineVariant.mulAlpha(0.42f));

        // Dismiss close button (positioned relative to animated card)
        Rect closeR = { card.right() - 32.0f, card.y + 10.0f, 22.0f, 22.0f };
        if (vt.closeHover > 0.02f) {
            ctx.fillCircle(closeR.centerX(), closeR.centerY(), 11.0f,
                           p.surfaceContainerHighest.mulAlpha(0.9f * vt.closeHover));
        }
        ctx.drawIconGlyph(icons::Close, closeR, 9.5f,
                          Color::lerp(p.onSurfaceVariant.mulAlpha(0.75f), p.onSurface, vt.closeHover));

        ctx.popOpacity();
    }
}

bool ToastsModule::onMouseMove(float x, float y, const AppState& state) {
    (void)state;
    int hitId = -1;
    for (const auto& vt : items_) {
        if (!vt.exiting && closeBtnRect(vt).contains(x, y)) {
            hitId = vt.id;
            break;
        }
    }
    if (hitId != hoveredCloseId_) {
        hoveredCloseId_ = hitId;
        return true;
    }
    return false;
}

void ToastsModule::onMouseLeave() {
    hoveredCloseId_ = -1;
}

bool ToastsModule::onMouseDown(float x, float y, int button, const AppState& state) {
    if (button != 0) return false;
    for (auto& vt : items_) {
        if (vt.exiting) continue;
        if (closeBtnRect(vt).contains(x, y)) {
            vt.exiting = true;
            Action a;
            a.kind = ActionKind::DismissToast;
            a.intVal = vt.id;
            state.emit(a);
            return true;
        }
    }
    return false;
}

} // namespace winlite
