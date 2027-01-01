#include "bar.hpp"

#include <algorithm>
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

inline float lerpf(float a, float b, float t) noexcept {
    return a + (b - a) * t;
}

inline float cubicBezierCoord(float u, float p1, float p2) noexcept {
    const float inv = 1.0f - u;
    return 3.0f * inv * inv * u * p1 + 3.0f * inv * u * u * p2 + u * u * u;
}

inline float cubicBezierDeriv(float u, float p1, float p2) noexcept {
    const float inv = 1.0f - u;
    return 3.0f * inv * inv * p1 + 6.0f * inv * u * (p2 - p1) + 3.0f * u * u * (1.0f - p2);
}

float solveCubicBezier(float t, float x1, float y1, float x2, float y2) noexcept {
    if (t <= 0.0f) return 0.0f;
    if (t >= 1.0f) return 1.0f;

    float u = t;
    for (int i = 0; i < 6; ++i) {
        const float err = cubicBezierCoord(u, x1, x2) - t;
        if (std::fabs(err) < 1e-5f) break;
        const float dx = cubicBezierDeriv(u, x1, x2);
        if (std::fabs(dx) < 1e-6f) break;
        u = clamp01(u - err / dx);
    }

    // Bisection fallback for extreme overshoot curves
    float check = cubicBezierCoord(u, x1, x2) - t;
    if (std::fabs(check) > 1e-3f) {
        float lo = 0.0f, hi = 1.0f;
        u = t;
        for (int i = 0; i < 12; ++i) {
            const float x = cubicBezierCoord(u, x1, x2);
            if (x < t) lo = u;
            else hi = u;
            u = 0.5f * (lo + hi);
        }
    }

    return cubicBezierCoord(u, y1, y2);
}

float evalLocalCurve(AnimCurve c, float t) noexcept {
    switch (c) {
        case AnimCurve::ExpressiveFastSpatial:
            return solveCubicBezier(t, 0.42f, 1.67f, 0.21f, 0.90f);
        case AnimCurve::ExpressiveDefaultSpatial:
            return solveCubicBezier(t, 0.38f, 1.21f, 0.22f, 1.00f);
        case AnimCurve::ExpressiveSlowSpatial:
            return solveCubicBezier(t, 0.39f, 1.29f, 0.35f, 0.98f);
        case AnimCurve::ExpressiveFastEffects:
            return solveCubicBezier(t, 0.31f, 0.94f, 0.34f, 1.00f);
        case AnimCurve::ExpressiveDefaultEffects:
            return solveCubicBezier(t, 0.34f, 0.80f, 0.34f, 1.00f);
        case AnimCurve::ExpressiveSlowEffects:
            return solveCubicBezier(t, 0.34f, 0.88f, 0.34f, 1.00f);
        case AnimCurve::Linear:
        default:
            return clamp01(t);
    }
}

float curveBaseDuration(AnimCurve c) noexcept {
    switch (c) {
        case AnimCurve::ExpressiveFastSpatial:    return 0.350f;
        case AnimCurve::ExpressiveDefaultSpatial: return 0.500f;
        case AnimCurve::ExpressiveSlowSpatial:    return 0.650f;
        case AnimCurve::ExpressiveFastEffects:    return 0.150f;
        case AnimCurve::ExpressiveDefaultEffects: return 0.200f;
        case AnimCurve::ExpressiveSlowEffects:    return 0.300f;
        case AnimCurve::Linear:
        default:                                  return 0.200f;
    }
}

float effBorder(const AppState& state) noexcept {
    return (state.config.borderEnabled && !state.fullscreenHidden)
        ? state.config.borderThickness
        : 0.0f;
}

std::wstring formatTwoDigits(int v) {
    wchar_t buf[8];
    std::swprintf(buf, 8, L"%02d", v);
    return buf;
}

} // namespace

void BarModule::LocalTween::to(float t, AnimCurve c, float animScale) noexcept {
    if (std::fabs(t - target) < 0.0005f) return;
    if (animScale <= 0.01f) {
        snap(t);
        return;
    }
    from = current;
    target = t;
    elapsed = 0.0f;
    duration = std::max(0.02f, curveBaseDuration(c) * animScale);
    curve = c;
    active = true;
}

bool BarModule::LocalTween::step(float dt) noexcept {
    if (!active) return false;
    elapsed += std::max(0.0f, dt);
    if (elapsed >= duration) {
        current = target;
        active = false;
        return false;
    }
    const float u = clamp01(elapsed / duration);
    const float e = evalLocalCurve(curve, u);
    current = from + (target - from) * e;
    return true;
}

BarModule::BarModule() {
    refreshClockCache(false);
    for (int i = 0; i < kMaxWsDots; ++i) {
        wsHeightT_[i].snap(8.0f);
        wsWidthT_[i].snap(8.0f);
        wsActiveT_[i].snap(0.0f);
        wsHoverT_[i].snap(0.0f);
    }
}

void BarModule::refreshClockCache(bool clock24Hour) {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    if (st.wHour != cachedHour_ || clock24Hour != cached24Hour_) {
        cachedHour_ = st.wHour;
        cached24Hour_ = clock24Hour;
        if (clock24Hour) {
            hourStr_ = formatTwoDigits(cachedHour_);
            ampmStr_.clear();
        } else {
            int h12 = cachedHour_ % 12;
            if (h12 == 0) h12 = 12;
            hourStr_ = formatTwoDigits(h12);
            ampmStr_ = (cachedHour_ < 12) ? L"AM" : L"PM";
        }
    }
    if (st.wMinute != cachedMin_) {
        cachedMin_ = st.wMinute;
        minStr_ = formatTwoDigits(cachedMin_);
    }
    if (st.wSecond != cachedSec_) {
        cachedSec_ = st.wSecond;
        secStr_ = formatTwoDigits(cachedSec_);
    }
}

Rect BarModule::getBounds(const AppState& state) const {
    const float bt = effBorder(state);
    const float bw = std::max(36.0f, state.config.barWidth);
    const float bh = std::max(120.0f, state.monitorH - 2.0f * bt);
    return { bt, bt, bw, bh };
}

void BarModule::computeLayout(const AppState& state, BarLayout& out) const {
    const Rect b = getBounds(state);
    const float w = b.w;
    const float h = b.h;
    const float cx = w * 0.5f;

    out = BarLayout{};
    out.width = w;
    out.height = h;

    // Top: WinLite++ Brand icon button
    const float brandSize = 34.0f;
    out.brandRect = { cx - brandSize * 0.5f, 8.0f, brandSize, brandSize };

    // Upper-mid: Workspace indicator pill container
    const int maxWs = std::max(1, std::min(kMaxWsDots, state.config.maxWorkspaces));
    out.wsCount = std::max(1, std::min(maxWs, std::max(1, state.ws.count)));

    const float wsPillW = 28.0f;
    const float wsPadY = 9.0f;
    const float wsGap = 7.0f;
    float totalDotsH = 0.0f;
    for (int i = 0; i < out.wsCount; ++i) {
        totalDotsH += std::max(6.0f, wsHeightT_[i].current);
    }
    totalDotsH += wsGap * std::max(0, out.wsCount - 1);

    const float wsContainerH = totalDotsH + wsPadY * 2.0f;
    const float wsTop = out.brandRect.bottom() + 10.0f;
    out.wsContainerRect = { cx - wsPillW * 0.5f, wsTop, wsPillW, wsContainerH };

    float dy = wsTop + wsPadY;
    for (int i = 0; i < out.wsCount; ++i) {
        const float dh = std::max(6.0f, wsHeightT_[i].current);
        const float hitH = dh + wsGap;
        out.wsDotRects[i] = { cx - wsPillW * 0.5f, dy - wsGap * 0.5f, wsPillW, hitH };
        dy += dh + wsGap;
    }

    // Tiling mode toggle pill right under workspace container (28x24px)
    const float tilingW = 28.0f;
    const float tilingH = 24.0f;
    out.tilingRect = { cx - tilingW * 0.5f, out.wsContainerRect.bottom() + 8.0f, tilingW, tilingH };

    // Bottom: Power button (optional)
    const float powerSize = 34.0f;
    float bottomCursor = h - 8.0f;
    if (state.config.showPowerButton) {
        out.powerRect = { cx - powerSize * 0.5f, bottomCursor - powerSize, powerSize, powerSize };
        bottomCursor = out.powerRect.top() - 8.0f;
    } else {
        out.powerRect = {};
    }

    // Lower: Status pill group (Notifications Bell, Network, Audio, optional Battery)
    out.showBattery = state.sys.hasBattery;
    if (state.config.showStatusPill) {
        const float slotH = 26.0f;
        const float statusPadY = 6.0f;
        const int slotCount = out.showBattery ? 4 : 3;
        const float statusW = 32.0f;
        const float statusH = statusPadY * 2.0f + slotH * static_cast<float>(slotCount);
        const float statusY = bottomCursor - statusH;
        out.statusPillRect = { cx - statusW * 0.5f, statusY, statusW, statusH };

        float sy = statusY + statusPadY;
        out.bellSlotRect = { out.statusPillRect.x, sy, statusW, slotH };
        sy += slotH;
        out.netSlotRect = { out.statusPillRect.x, sy, statusW, slotH };
        sy += slotH;
        out.audioSlotRect = { out.statusPillRect.x, sy, statusW, slotH };
        sy += slotH;
        if (out.showBattery) {
            out.batterySlotRect = { out.statusPillRect.x, sy, statusW, slotH };
        }
        bottomCursor = out.statusPillRect.top() - 6.0f;
    } else {
        out.statusPillRect = {};
        out.bellSlotRect = {};
        out.netSlotRect = {};
        out.audioSlotRect = {};
        out.batterySlotRect = {};
    }

    // Tiny System Tray chevron pill right above the status pill
    const float trayW = 28.0f;
    const float trayH = 20.0f;
    const float trayY = bottomCursor - trayH;
    out.trayChevronRect = { cx - trayW * 0.5f, trayY, trayW, trayH };

    // Lower-mid: Stacked tabular clock
    const float clockW = 36.0f;
    const float clockH = state.config.showClockSeconds
        ? (state.config.clock24Hour ? 68.0f : 78.0f)
        : (state.config.clock24Hour ? 52.0f : 62.0f);
    const float clockY = out.trayChevronRect.top() - 8.0f - clockH;
    out.clockRect = { cx - clockW * 0.5f, clockY, clockW, clockH };

    // Center: Active window indicator filling remaining vertical space
    const float awTop = out.tilingRect.bottom() + 10.0f;
    const float awBot = out.clockRect.top() - 12.0f;
    const float awH = awBot - awTop;
    if (awH >= 36.0f) {
        const float awW = 32.0f;
        out.activeWinRect = { cx - awW * 0.5f, awTop, awW, awH };
    } else {
        out.activeWinRect = {};
    }
}

void BarModule::layout(const AppState& state) {
    refreshClockCache(state.config.clock24Hour);
    if (!initialized_) {
        const int maxWs = std::max(1, std::min(kMaxWsDots, state.config.maxWorkspaces));
        const int wsCount = std::max(1, std::min(maxWs, std::max(1, state.ws.count)));
        const int active = std::max(0, std::min(wsCount - 1, state.ws.current));
        const float activeW = state.config.showWorkspaceNumbers ? 15.0f : 12.0f;
        for (int i = 0; i < kMaxWsDots; ++i) {
            const bool isAct = (i == active);
            const bool isOcc = (i < static_cast<int>(state.ws.occupied.size())) && state.ws.occupied[i];
            wsHeightT_[i].snap(isAct ? 28.0f : (isOcc ? 9.5f : 8.0f));
            wsWidthT_[i].snap(isAct ? activeW : (isOcc ? 9.5f : 8.0f));
            wsActiveT_[i].snap(isAct ? 1.0f : 0.0f);
        }
        lastActiveWs_ = active;
        lastDrawer_ = state.activeDrawer;
        brandOpenT_.snap(state.activeDrawer == DrawerId::Launcher ? 1.0f : 0.0f);
        brandRotT_.snap(state.activeDrawer == DrawerId::Launcher ? 45.0f : 0.0f);
        tilingOnT_.snap(state.tilingEnabled ? 1.0f : 0.0f);
        clockOpenT_.snap(state.activeDrawer == DrawerId::Dashboard ? 1.0f : 0.0f);
        trayOpenT_.snap(state.activeDrawer == DrawerId::Tray ? 1.0f : 0.0f);
        trayRotT_.snap(state.activeDrawer == DrawerId::Tray ? 180.0f : 0.0f);
        bellOpenT_.snap(state.activeDrawer == DrawerId::Notifications ? 1.0f : 0.0f);
        statusOpenT_.snap(state.activeDrawer == DrawerId::ControlCenter ? 1.0f : 0.0f);
        powerOpenT_.snap(state.activeDrawer == DrawerId::Session ? 1.0f : 0.0f);
        initialized_ = true;
    }
    computeLayout(state, layout_);
}

bool BarModule::update(float dt, const AppState& state) {
    refreshClockCache(state.config.clock24Hour);
    if (!initialized_) {
        layout(state);
    }

    const float scale = state.config.animScale;
    bool animating = false;

    // Retarget drawer highlight tweens when active drawer changes
    if (state.activeDrawer != lastDrawer_) {
        lastDrawer_ = state.activeDrawer;
        const bool lOpen = (lastDrawer_ == DrawerId::Launcher);
        const bool dOpen = (lastDrawer_ == DrawerId::Dashboard);
        const bool tOpen = (lastDrawer_ == DrawerId::Tray);
        const bool nOpen = (lastDrawer_ == DrawerId::Notifications);
        const bool cOpen = (lastDrawer_ == DrawerId::ControlCenter);
        const bool sOpen = (lastDrawer_ == DrawerId::Session);

        brandOpenT_.to(lOpen ? 1.0f : 0.0f, AnimCurve::ExpressiveFastEffects, scale);
        brandRotT_.to(lOpen ? 45.0f : (hoverZone_ == HoverZone::Brand ? 18.0f : 0.0f),
                      AnimCurve::ExpressiveFastSpatial, scale);
        clockOpenT_.to(dOpen ? 1.0f : 0.0f, AnimCurve::ExpressiveFastEffects, scale);
        trayOpenT_.to(tOpen ? 1.0f : 0.0f, AnimCurve::ExpressiveFastEffects, scale);
        trayRotT_.to(tOpen ? 180.0f : 0.0f, AnimCurve::ExpressiveFastSpatial, scale);
        bellOpenT_.to(nOpen ? 1.0f : 0.0f, AnimCurve::ExpressiveFastEffects, scale);
        statusOpenT_.to(cOpen ? 1.0f : 0.0f, AnimCurve::ExpressiveFastEffects, scale);
        powerOpenT_.to(sOpen ? 1.0f : 0.0f, AnimCurve::ExpressiveFastEffects, scale);
    }

    // Retarget workspace pill morph tweens on active/occupied/hover change
    const int maxWs = std::max(1, std::min(kMaxWsDots, state.config.maxWorkspaces));
    const int wsCount = std::max(1, std::min(maxWs, std::max(1, state.ws.count)));
    const int active = std::max(0, std::min(wsCount - 1, state.ws.current));
    lastActiveWs_ = active;

    for (int i = 0; i < wsCount; ++i) {
        const bool isAct = (i == active);
        const bool isOcc = (i < static_cast<int>(state.ws.occupied.size())) && state.ws.occupied[i];
        const bool isHov = (hoverZone_ == HoverZone::WorkspaceDot && hoverWsIdx_ == i);

        const float activeW = state.config.showWorkspaceNumbers ? 15.0f : 12.0f;
        const float targetH = isAct ? 28.0f : (isHov ? 12.0f : (isOcc ? 9.5f : 8.0f));
        const float targetW = isAct ? activeW : (isHov ? 11.0f : (isOcc ? 9.5f : 8.0f));

        wsHeightT_[i].to(targetH, AnimCurve::ExpressiveFastSpatial, scale);
        wsWidthT_[i].to(targetW, AnimCurve::ExpressiveFastSpatial, scale);
        wsActiveT_[i].to(isAct ? 1.0f : 0.0f, AnimCurve::ExpressiveFastEffects, scale);
        wsHoverT_[i].to(isHov ? 1.0f : 0.0f, AnimCurve::ExpressiveFastEffects, scale);

        animating |= wsHeightT_[i].step(dt);
        animating |= wsWidthT_[i].step(dt);
        animating |= wsActiveT_[i].step(dt);
        animating |= wsHoverT_[i].step(dt);
    }

    // Step UI element hover/open tweens
    tilingOnT_.to(state.tilingEnabled ? 1.0f : 0.0f, AnimCurve::ExpressiveFastEffects, scale);
    clockOpenT_.to((state.activeDrawer == DrawerId::Dashboard || state.dashboardVisible) ? 1.0f : 0.0f,
                   AnimCurve::ExpressiveFastEffects, scale);
    animating |= brandHoverT_.step(dt);
    animating |= brandOpenT_.step(dt);
    animating |= brandRotT_.step(dt);
    animating |= tilingHoverT_.step(dt);
    animating |= tilingOnT_.step(dt);
    animating |= clockHoverT_.step(dt);
    animating |= clockOpenT_.step(dt);
    animating |= trayHoverT_.step(dt);
    animating |= trayOpenT_.step(dt);
    animating |= trayRotT_.step(dt);
    animating |= bellOpenT_.step(dt);
    animating |= statusHoverT_.step(dt);
    animating |= statusOpenT_.step(dt);
    animating |= powerHoverT_.step(dt);
    animating |= powerOpenT_.step(dt);
    animating |= kbFocusT_.step(dt);

    computeLayout(state, layout_);
    return animating;
}

void BarModule::render(RenderCtx& ctx, const AppState& state) {
    const Palette& p = state.palette;
    const float w = (ctx.width() > 0.0f) ? ctx.width() : layout_.width;
    const float h = (ctx.height() > 0.0f) ? ctx.height() : layout_.height;

    // Seamless bar surface flowing straight into the left frame border
    ctx.fillRect({ 0.0f, 0.0f, w, h }, p.surface.withAlpha(state.config.surfaceAlpha));

    // Subtle right hairline divider to separate bar gently from desktop windows
    ctx.fillRect({ w - 1.0f, 0.0f, 1.0f, h }, p.outlineVariant.withAlpha(0.14f));

    // ------------------------------------------------------------------------
    // 1. Top: WinLite++ Brand Icon Button
    // ------------------------------------------------------------------------
    {
        const Rect& br = layout_.brandRect;
        const float hov = clamp01(brandHoverT_.current);
        const float opn = clamp01(brandOpenT_.current);

        const float pillR = lerpf(17.0f, 11.0f, opn);
        if (opn > 0.01f || hov > 0.01f) {
            Color bg = Color::lerp(
                p.surfaceContainerHigh.withAlpha(hov * 0.85f),
                p.primaryContainer.withAlpha(0.95f),
                opn);
            ctx.fillRoundedRect(br, pillR, bg);
            if (opn > 0.02f) {
                ctx.strokeRoundedRect(br, pillR, 1.0f, p.primary.withAlpha(0.45f * opn));
            }
        }

        const float iconScale = 1.0f + hov * 0.09f + opn * 0.05f;
        const Color iconCol = Color::lerp(
            Color::lerp(p.onSurface, p.primary, hov * 0.55f),
            p.primary,
            opn);

        const Rect iconR = br.inset(7.0f);
        ctx.pushRotate(brandRotT_.current, br.centerX(), br.centerY());
        ctx.pushScale(iconScale, iconScale, br.centerX(), br.centerY());
        ctx.drawBrandIcon(BrandIcon::WinLite, iconR, iconCol);
        ctx.popTransform();
        ctx.popTransform();
    }

    // ------------------------------------------------------------------------
    // 2. Upper-mid: Workspace Indicator Pill Container
    // ------------------------------------------------------------------------
    {
        const Rect& wc = layout_.wsContainerRect;
        const float r = wc.w * 0.5f;
        ctx.fillRoundedRect(wc, r, p.surfaceContainer.withAlpha(0.92f));
        ctx.strokeRoundedRect(wc, r, 1.0f, p.outlineVariant.withAlpha(0.18f));

        const int wsCount = layout_.wsCount;
        for (int i = 0; i < wsCount; ++i) {
            const Rect& hit = layout_.wsDotRects[i];
            const float cx = hit.centerX();
            const float cy = hit.centerY();

            const float act = clamp01(wsActiveT_[i].current);
            const float hov = clamp01(wsHoverT_[i].current);
            const float dotW = std::max(5.0f, wsWidthT_[i].current);
            const float dotH = std::max(5.0f, wsHeightT_[i].current);
            const bool occ = (i < static_cast<int>(state.ws.occupied.size())) && state.ws.occupied[i];

            if (hov > 0.01f && act < 0.5f) {
                ctx.fillCircle(cx, cy, 9.0f, p.surfaceContainerHighest.withAlpha(hov * 0.75f));
            }

            Color dotCol = occ
                ? p.onSurfaceVariant.withAlpha(0.86f)
                : p.outlineVariant.withAlpha(0.55f);
            dotCol = Color::lerp(dotCol, p.onSurface, hov * 0.45f);
            dotCol = Color::lerp(dotCol, p.primary, act);

            const Rect pill{ cx - dotW * 0.5f, cy - dotH * 0.5f, dotW, dotH };
            const float pillRadius = std::min(dotW, dotH) * 0.5f;
            ctx.fillRoundedRect(pill, pillRadius, dotCol);

            // Active workspace indicator content (number or subtle sheen dot)
            if (act > 0.4f && dotH > 20.0f) {
                if (state.config.showWorkspaceNumbers) {
                    wchar_t wsNum[8];
                    std::swprintf(wsNum, 8, L"%d", i + 1);
                    ctx.drawText(wsNum, pill, 9.0f, FontWeight::Bold,
                                 p.onPrimary.withAlpha(0.95f * act),
                                 HAlign::Center, VAlign::Center, FontFamily::Sans, false, true);
                } else {
                    ctx.fillCircle(cx, cy, 2.0f, p.onPrimary.withAlpha(0.42f * act));
                }
            }
        }
    }

    // ------------------------------------------------------------------------
    // 2b. Tiling / Floating Mode Toggle Pill (28x24px)
    // ------------------------------------------------------------------------
    {
        const Rect& tr = layout_.tilingRect;
        const float hov = clamp01(tilingHoverT_.current);
        const float on  = clamp01(tilingOnT_.current);
        const float rad = tr.h * 0.5f;

        Color baseBg = Color::lerp(
            p.surfaceContainer.withAlpha(0.90f),
            p.surfaceContainerHigh,
            hov * 0.85f);
        Color bg = Color::lerp(baseBg, p.primaryContainer.withAlpha(0.95f), on);
        Color border = Color::lerp(
            p.outlineVariant.withAlpha(0.18f + 0.14f * hov),
            p.primary.withAlpha(0.50f),
            on);
        ctx.fillRoundedRect(tr, rad, bg);
        ctx.strokeRoundedRect(tr, rad, 1.0f, border);

        const Color fg = Color::lerp(
            Color::lerp(p.onSurfaceVariant, p.onSurface, hov * 0.70f),
            p.primary,
            on);

        const float cx = tr.centerX();
        const float cy = tr.centerY();
        if (state.tilingEnabled) {
            // Crisp 2-pane tiled layout icon (left master + right stack)
            const float totalW = 13.0f;
            const float totalH = 10.0f;
            const float x0 = cx - totalW * 0.5f;
            const float y0 = cy - totalH * 0.5f;
            const Rect leftPane{ x0, y0, 6.0f, totalH };
            const Rect rightPane{ x0 + 8.0f, y0, 5.0f, totalH };
            ctx.fillRoundedRect(leftPane, 1.6f, fg);
            ctx.fillRoundedRect(rightPane, 1.6f, fg.withAlpha(0.88f));
        } else {
            // Crisp overlapping-squares icon for floating mode
            const Rect backSq{ cx - 2.0f, cy - 5.5f, 8.0f, 8.0f };
            const Rect frontSq{ cx - 6.0f, cy - 2.5f, 8.0f, 8.0f };
            ctx.strokeRoundedRect(backSq, 1.6f, 1.3f, fg.withAlpha(0.75f));
            ctx.fillRoundedRect(frontSq, 1.6f, bg);
            ctx.strokeRoundedRect(frontSq, 1.6f, 1.4f, fg);
        }
    }

    // ------------------------------------------------------------------------
    // 3. Center: Active Window Indicator (icon + rotated truncated title)
    // ------------------------------------------------------------------------
    if (!layout_.activeWinRect.empty() &&
        (state.config.showActiveWindowTitle || state.config.showActiveWindowIcon)) {
        const Rect& aw = layout_.activeWinRect;
        const bool hasTitle = state.config.showActiveWindowTitle && !state.ws.activeTitle.empty();
        const bool hasIcon = state.config.showActiveWindowIcon && (state.ws.activeIconHandle != nullptr);
        const bool wantIcon = state.config.showActiveWindowIcon;

        if (hasTitle || wantIcon) {
            // Compute tight pill height so it looks crisp rather than empty space
            const bool showTitle = (aw.h >= 112.0f && hasTitle);
            float pillH = showTitle ? std::min(aw.h, 240.0f) : 34.0f;
            const Rect pill{ aw.x, aw.centerY() - pillH * 0.5f, aw.w, pillH };

            ctx.fillRoundedRect(pill, pill.w * 0.5f, p.surfaceContainer.withAlpha(0.52f));
            ctx.strokeRoundedRect(pill, pill.w * 0.5f, 1.0f, p.outlineVariant.withAlpha(0.12f));

            // App icon positioned near top of pill (or centered when icon-only)
            const float iconSize = 18.0f;
            float textTop = pill.top() + 10.0f;
            if (wantIcon) {
                const Rect iconR = showTitle
                    ? Rect{ pill.centerX() - iconSize * 0.5f, pill.top() + 8.0f, iconSize, iconSize }
                    : Rect{ pill.centerX() - iconSize * 0.5f, pill.centerY() - iconSize * 0.5f, iconSize, iconSize };

                if (hasIcon) {
                    ctx.drawHIcon(state.ws.activeIconHandle, iconR, 0.95f);
                } else {
                    ctx.drawIconGlyph(icons::Apps, iconR, 13.0f, p.onSurfaceVariant.withAlpha(0.8f));
                }
                textTop = iconR.bottom() + 8.0f;
            }

            // Rotated compact title along the bar
            if (showTitle) {
                const float textBot = pill.bottom() - 10.0f;
                const float availLen = textBot - textTop;
                if (availLen >= 28.0f) {
                    const float tcx = pill.centerX();
                    const float tcy = (textTop + textBot) * 0.5f;

                    ctx.pushClipRect({ pill.x + 2.0f, textTop, pill.w - 4.0f, availLen });
                    ctx.pushRotate(-90.0f, tcx, tcy);
                    const Rect rotR{ tcx - availLen * 0.5f, tcy - 9.0f, availLen, 18.0f };
                    ctx.drawText(state.ws.activeTitle, rotR, 11.0f, FontWeight::Medium,
                                 p.onSurfaceVariant.withAlpha(0.90f),
                                 HAlign::Center, VAlign::Center,
                                 FontFamily::Sans, true, false);
                    ctx.popTransform();
                    ctx.popClipRect();
                }
            }
        }
    }

    // ------------------------------------------------------------------------
    // 4. Lower-mid: Stacked Tabular Clock (HH / mm [+ optional ss])
    // ------------------------------------------------------------------------
    {
        const Rect& cr = layout_.clockRect;
        const float hov = clamp01(clockHoverT_.current);
        const float opn = clamp01(clockOpenT_.current);

        const Color bg = Color::lerp(
            p.surfaceContainerHigh.withAlpha(hov * 0.80f),
            p.primaryContainer.withAlpha(0.95f),
            opn);
        if (hov > 0.01f || opn > 0.01f) {
            ctx.fillRoundedRect(cr, 12.0f, bg);
            if (opn > 0.02f) {
                ctx.strokeRoundedRect(cr, 12.0f, 1.0f, p.primary.withAlpha(0.40f * opn));
            }
        } else {
            ctx.fillRoundedRect(cr, 12.0f, p.surfaceContainer.withAlpha(0.60f));
        }

        const Color fgTop = Color::lerp(p.onSurface, p.onPrimaryContainer, opn);
        const Color fgBot = Color::lerp(p.primary, p.onPrimaryContainer, opn);

        const bool showSec = state.config.showClockSeconds;
        if (showSec) {
            ctx.drawText(hourStr_, { cr.x, cr.y + 4.0f, cr.w, 20.0f },
                         14.0f, FontWeight::Bold, fgTop,
                         HAlign::Center, VAlign::Center, FontFamily::Sans, false, true);
            ctx.drawText(minStr_, { cr.x, cr.y + 24.0f, cr.w, 20.0f },
                         14.0f, FontWeight::Medium, fgBot,
                         HAlign::Center, VAlign::Center, FontFamily::Sans, false, true);
            ctx.drawText(secStr_, { cr.x, cr.y + 44.0f, cr.w, 16.0f },
                         10.0f, FontWeight::Medium, p.onSurfaceVariant.withAlpha(0.75f),
                         HAlign::Center, VAlign::Center, FontFamily::Mono, false, true);
            if (!ampmStr_.empty()) {
                ctx.drawText(ampmStr_, { cr.x, cr.y + 60.0f, cr.w, 12.0f },
                             8.5f, FontWeight::SemiBold, p.onSurfaceVariant.withAlpha(0.70f),
                             HAlign::Center, VAlign::Center, FontFamily::Sans, false, false);
            }
        } else {
            ctx.drawText(hourStr_, { cr.x, cr.y + 5.0f, cr.w, 19.0f },
                         14.5f, FontWeight::Bold, fgTop,
                         HAlign::Center, VAlign::Center, FontFamily::Sans, false, true);

            // Subtle dual dot separator
            const Color sepCol = Color::lerp(p.outlineVariant.withAlpha(0.75f), p.primary, opn);
            ctx.fillCircle(cr.centerX() - 3.0f, cr.y + 26.0f, 1.25f, sepCol);
            ctx.fillCircle(cr.centerX() + 3.0f, cr.y + 26.0f, 1.25f, sepCol);

            ctx.drawText(minStr_, { cr.x, cr.y + 28.0f, cr.w, 19.0f },
                         14.5f, FontWeight::Medium, fgBot,
                         HAlign::Center, VAlign::Center, FontFamily::Sans, false, true);
            if (!ampmStr_.empty()) {
                ctx.drawText(ampmStr_, { cr.x, cr.y + 46.0f, cr.w, 12.0f },
                             8.5f, FontWeight::SemiBold, p.onSurfaceVariant.withAlpha(0.70f),
                             HAlign::Center, VAlign::Center, FontFamily::Sans, false, false);
            }
        }
    }

    // ------------------------------------------------------------------------
    // 4b. System Tray Overflow Chevron (toggles DrawerId::Tray)
    // ------------------------------------------------------------------------
    {
        const Rect& tr = layout_.trayChevronRect;
        const float hov = clamp01(trayHoverT_.current);
        const float opn = clamp01(trayOpenT_.current);
        const Color bg = Color::lerp(
            Color::lerp(p.surfaceContainer.withAlpha(0.75f), p.surfaceContainerHigh, hov * 0.85f),
            p.primaryContainer.withAlpha(0.95f),
            opn);
        ctx.fillRoundedRect(tr, tr.h * 0.5f, bg);
        ctx.strokeRoundedRect(tr, tr.h * 0.5f, 1.0f,
                              Color::lerp(p.outlineVariant.withAlpha(0.16f), p.primary.withAlpha(0.45f), opn));
        const Color iconCol = Color::lerp(
            Color::lerp(p.onSurfaceVariant, p.onSurface, hov * 0.6f),
            p.primary,
            opn);
        ctx.pushRotate(trayRotT_.current, tr.centerX(), tr.centerY());
        ctx.drawIconGlyph(icons::ChevronUp, tr, 10.5f, iconCol);
        ctx.popTransform();
    }

    // ------------------------------------------------------------------------
    // 5. Lower: Status Pill Group (Bell, Network, Audio, optional Battery)
    // ------------------------------------------------------------------------
    if (!layout_.statusPillRect.empty()) {
        const Rect& sr = layout_.statusPillRect;
        const float hov = clamp01(statusHoverT_.current);
        const float opn = clamp01(statusOpenT_.current);
        const float r = sr.w * 0.5f;

        Color bg = Color::lerp(
            Color::lerp(p.surfaceContainer.withAlpha(0.92f), p.surfaceContainerHigh, hov * 0.65f),
            p.primaryContainer.withAlpha(0.95f),
            opn);
        ctx.fillRoundedRect(sr, r, bg);
        ctx.strokeRoundedRect(sr, r, 1.0f,
                              Color::lerp(p.outlineVariant.withAlpha(0.18f), p.primary.withAlpha(0.45f), opn));

        const Color baseIconCol = Color::lerp(p.onSurfaceVariant, p.onPrimaryContainer, opn);
        const float bellOpn = clamp01(bellOpenT_.current);

        // Notification Bell slot (toggles Notifications drawer)
        if (bellOpn > 0.02f) {
            ctx.fillRoundedRect(layout_.bellSlotRect.inset(3.0f, 1.0f), 10.0f,
                                p.primaryContainer.withAlpha(0.95f * bellOpn));
            ctx.strokeRoundedRect(layout_.bellSlotRect.inset(3.0f, 1.0f), 10.0f, 1.0f,
                                  p.primary.withAlpha(0.45f * bellOpn));
        } else if (hoverZone_ == HoverZone::BellSlot && opn < 0.5f) {
            ctx.fillRoundedRect(layout_.bellSlotRect.inset(3.0f, 1.0f), 10.0f,
                                p.surfaceContainerHighest.withAlpha(0.85f));
        }
        const wchar_t bellGlyph = state.dnd ? icons::BellOff : icons::Bell;
        const Color bellCol = Color::lerp(
            state.dnd ? baseIconCol.withAlpha(0.55f) : Color::lerp(p.onSurface, p.onPrimaryContainer, opn),
            p.primary,
            bellOpn);
        ctx.drawIconGlyph(bellGlyph, layout_.bellSlotRect, 13.0f, bellCol);
        if (state.unreadNotifications > 0) {
            const float bx = layout_.bellSlotRect.centerX() + 5.5f;
            const float by = layout_.bellSlotRect.centerY() - 5.5f;
            ctx.fillCircle(bx, by, 3.8f, p.surfaceContainer);
            ctx.fillCircle(bx, by, 2.5f, state.dnd ? p.onSurfaceVariant : p.primary);
        }

        // Network glyph
        wchar_t netGlyph = icons::WifiOff;
        Color netCol = baseIconCol.withAlpha(0.50f);
        if (state.sys.netConnected) {
            netGlyph = state.sys.netIsWifi ? icons::Wifi : icons::Ethernet;
            netCol = Color::lerp(p.onSurface, p.onPrimaryContainer, opn);
        }
        ctx.drawIconGlyph(netGlyph, layout_.netSlotRect, 13.5f, netCol);

        // Audio glyph (with subtle hover pill when pointer is over audio slot)
        if (hoverZone_ == HoverZone::AudioSlot && opn < 0.5f) {
            ctx.fillRoundedRect(layout_.audioSlotRect.inset(3.0f, 1.0f), 10.0f,
                                p.surfaceContainerHighest.withAlpha(0.85f));
        }

        wchar_t volGlyph = icons::Volume2;
        Color volCol = Color::lerp(p.onSurface, p.onPrimaryContainer, opn);
        if (state.audio.muted || state.audio.volume <= 0.001f) {
            volGlyph = icons::Mute;
            volCol = p.error;
        } else if (state.audio.volume >= 0.66f) {
            volGlyph = icons::Volume3;
        } else if (state.audio.volume >= 0.33f) {
            volGlyph = icons::Volume2;
        } else {
            volGlyph = icons::Volume1;
        }
        ctx.drawIconGlyph(volGlyph, layout_.audioSlotRect, 13.5f, volCol);

        // Battery glyph — ONLY when hardware actually has a battery
        if (layout_.showBattery) {
            wchar_t batGlyph = state.sys.batteryCharging ? icons::BatteryCharge : icons::Battery;
            Color batCol = baseIconCol;
            if (state.sys.batteryCharging) {
                batCol = p.primary;
            } else if (state.sys.batteryPercent < 20.0f) {
                batCol = p.error;
            }
            ctx.drawIconGlyph(batGlyph, layout_.batterySlotRect, 13.5f, batCol);
        }
    }

    // ------------------------------------------------------------------------
    // 6. Bottom: Power Button
    // ------------------------------------------------------------------------
    if (!layout_.powerRect.empty()) {
        const Rect& pr = layout_.powerRect;
        const float hov = clamp01(powerHoverT_.current);
        const float opn = clamp01(powerOpenT_.current);
        const float rad = pr.w * 0.5f;

        if (hov > 0.01f || opn > 0.01f) {
            const float a = std::max(hov * 0.22f, opn * 0.30f);
            ctx.fillRoundedRect(pr, rad, p.error.withAlpha(a));
            if (opn > 0.02f) {
                ctx.strokeRoundedRect(pr, rad, 1.0f, p.error.withAlpha(0.55f * opn));
            }
        } else {
            ctx.fillRoundedRect(pr, rad, p.surfaceContainer.withAlpha(0.75f));
        }

        const Color iconCol = Color::lerp(p.onSurfaceVariant, p.error, std::max(hov, opn));
        ctx.drawMediaIcon(MediaIconKind::Power, pr.inset(8.5f), iconCol);
    }

    // ------------------------------------------------------------------------
    // 7. Keyboard Focus Ring (Alt+T / Alt+B taskbar-style navigation)
    // ------------------------------------------------------------------------
    const float kbAlpha = clamp01(kbFocusT_.current);
    if (kbAlpha > 0.01f) {
        Rect fr{};
        float frRad = 12.0f;
        switch (kbZone_) {
            case 0: fr = layout_.brandRect;        frRad = 17.0f; break;
            case 1: fr = layout_.wsContainerRect;  frRad = fr.w * 0.5f; break;
            case 2: fr = layout_.clockRect;        frRad = 12.0f; break;
            case 3: fr = layout_.bellSlotRect.inset(2.0f, 0.5f); frRad = 10.0f; break;
            case 4: fr = layout_.statusPillRect;   frRad = fr.w * 0.5f; break;
            case 5: fr = layout_.powerRect;        frRad = 17.0f; break;
            default: break;
        }
        if (!fr.empty()) {
            // Soft outer primary glow halo + crisp 2px primary ring
            ctx.strokeRoundedRect(fr.expanded(2.5f), frRad + 2.5f, 3.0f, p.primary.withAlpha(0.28f * kbAlpha));
            ctx.strokeRoundedRect(fr.expanded(1.0f), frRad + 1.0f, 1.8f, p.primary.withAlpha(0.95f * kbAlpha));
        }
    }
}

void BarModule::updateHoverFromPoint(float x, float y, const AppState& state) {
    const float scale = state.config.animScale;
    HoverZone newZone = HoverZone::None;
    int newWs = -1;

    if (layout_.brandRect.contains(x, y)) {
        newZone = HoverZone::Brand;
    } else if (layout_.wsContainerRect.contains(x, y)) {
        newZone = HoverZone::WorkspacePill;
        for (int i = 0; i < layout_.wsCount; ++i) {
            if (layout_.wsDotRects[i].contains(x, y)) {
                newZone = HoverZone::WorkspaceDot;
                newWs = i;
                break;
            }
        }
    } else if (layout_.tilingRect.contains(x, y)) {
        newZone = HoverZone::Tiling;
    } else if (!layout_.activeWinRect.empty() && layout_.activeWinRect.contains(x, y)) {
        newZone = HoverZone::ActiveWindow;
    } else if (layout_.clockRect.contains(x, y)) {
        newZone = HoverZone::Clock;
    } else if (layout_.trayChevronRect.contains(x, y)) {
        newZone = HoverZone::TrayChevron;
    } else if (!layout_.statusPillRect.empty() && layout_.statusPillRect.contains(x, y)) {
        if (layout_.bellSlotRect.contains(x, y)) {
            newZone = HoverZone::BellSlot;
        } else if (layout_.audioSlotRect.contains(x, y)) {
            newZone = HoverZone::AudioSlot;
        } else {
            newZone = HoverZone::StatusPill;
        }
    } else if (!layout_.powerRect.empty() && layout_.powerRect.contains(x, y)) {
        newZone = HoverZone::Power;
    }

    const bool changed = (newZone != hoverZone_) || (newWs != hoverWsIdx_);
    hoverZone_ = newZone;
    hoverWsIdx_ = newWs;

    if (changed) {
        const bool lOpen = (state.activeDrawer == DrawerId::Launcher);
        brandHoverT_.to(hoverZone_ == HoverZone::Brand ? 1.0f : 0.0f,
                        AnimCurve::ExpressiveFastEffects, scale);
        brandRotT_.to(lOpen ? 45.0f : (hoverZone_ == HoverZone::Brand ? 18.0f : 0.0f),
                      AnimCurve::ExpressiveFastSpatial, scale);
        tilingHoverT_.to(hoverZone_ == HoverZone::Tiling ? 1.0f : 0.0f,
                         AnimCurve::ExpressiveFastEffects, scale);
        clockHoverT_.to(hoverZone_ == HoverZone::Clock ? 1.0f : 0.0f,
                        AnimCurve::ExpressiveFastEffects, scale);
        trayHoverT_.to(hoverZone_ == HoverZone::TrayChevron ? 1.0f : 0.0f,
                       AnimCurve::ExpressiveFastEffects, scale);
        const bool stHov = (hoverZone_ == HoverZone::StatusPill ||
                            hoverZone_ == HoverZone::AudioSlot ||
                            hoverZone_ == HoverZone::BellSlot);
        statusHoverT_.to(stHov ? 1.0f : 0.0f, AnimCurve::ExpressiveFastEffects, scale);
        powerHoverT_.to(hoverZone_ == HoverZone::Power ? 1.0f : 0.0f,
                        AnimCurve::ExpressiveFastEffects, scale);
    }
}

bool BarModule::onMouseMove(float x, float y, const AppState& state) {
    const HoverZone prevZone = hoverZone_;
    const int prevWs = hoverWsIdx_;
    updateHoverFromPoint(x, y, state);
    if (prevZone != hoverZone_ || prevWs != hoverWsIdx_) {
        state.animTick();
        state.redraw();
        return true;
    }
    return false;
}

void BarModule::onMouseLeave() {
    hoverZone_ = HoverZone::None;
    hoverWsIdx_ = -1;
    brandHoverT_.to(0.0f, AnimCurve::ExpressiveFastEffects, 1.0f);
    brandRotT_.to(lastDrawer_ == DrawerId::Launcher ? 45.0f : 0.0f,
                  AnimCurve::ExpressiveFastSpatial, 1.0f);
    tilingHoverT_.to(0.0f, AnimCurve::ExpressiveFastEffects, 1.0f);
    clockHoverT_.to(0.0f, AnimCurve::ExpressiveFastEffects, 1.0f);
    trayHoverT_.to(0.0f, AnimCurve::ExpressiveFastEffects, 1.0f);
    statusHoverT_.to(0.0f, AnimCurve::ExpressiveFastEffects, 1.0f);
    powerHoverT_.to(0.0f, AnimCurve::ExpressiveFastEffects, 1.0f);
}

bool BarModule::onMouseDown(float x, float y, int button, const AppState& state) {
    computeLayout(state, layout_);
    if (kbFocused_) {
        clearKeyboardFocus();
        state.animTick();
        state.redraw();
    }

    if (button == 0) { // Left click
        if (layout_.brandRect.contains(x, y)) {
            state.emit(Action::toggleDrawer(DrawerId::Launcher));
            return true;
        }
        if (layout_.wsContainerRect.contains(x, y)) {
            for (int i = 0; i < layout_.wsCount; ++i) {
                if (layout_.wsDotRects[i].contains(x, y)) {
                    state.emit(Action::switchWorkspace(i));
                    return true;
                }
            }
            return true;
        }
        if (layout_.tilingRect.contains(x, y)) {
            state.emit(Action::simple(ActionKind::ToggleTiling));
            return true;
        }
        if (layout_.clockRect.contains(x, y)) {
            state.emit(Action::toggleDrawer(DrawerId::Dashboard));
            return true;
        }
        if (layout_.trayChevronRect.contains(x, y)) {
            state.emit(Action::toggleDrawer(DrawerId::Tray));
            return true;
        }
        if (!layout_.statusPillRect.empty() && layout_.statusPillRect.contains(x, y)) {
            if (layout_.bellSlotRect.contains(x, y)) {
                state.emit(Action::toggleDrawer(DrawerId::Notifications));
            } else {
                state.emit(Action::toggleDrawer(DrawerId::ControlCenter));
            }
            return true;
        }
        if (!layout_.powerRect.empty() && layout_.powerRect.contains(x, y)) {
            state.emit(Action::toggleDrawer(DrawerId::Session));
            return true;
        }
    } else if (button == 1) { // Right-click context menu on built-in bar zones
        if (layout_.tilingRect.contains(x, y)) {
            state.emit(Action::simple(ActionKind::RetileNow));
            return true;
        }
        int zone = -1;
        if (layout_.brandRect.contains(x, y))            zone = 0;
        else if (layout_.clockRect.contains(x, y))       zone = 2;
        else if (!layout_.bellSlotRect.empty() && layout_.bellSlotRect.contains(x, y))    zone = 3;
        else if (!layout_.statusPillRect.empty() && layout_.statusPillRect.contains(x, y))  zone = 4;
        else if (!layout_.powerRect.empty() && layout_.powerRect.contains(x, y))       zone = 5;
        if (zone >= 0) {
            Action a;
            a.kind = ActionKind::OpenBarContextMenu;
            a.intVal = zone;
            state.emit(a);
            return true;
        }
    } else if (button == 2) { // Middle click on audio slot toggles mute
        if (!layout_.audioSlotRect.empty() && layout_.audioSlotRect.contains(x, y)) {
            state.emit(Action::toggleMute());
            return true;
        }
    }
    return false;
}

bool BarModule::onMouseUp(float x, float y, int button, const AppState& state) {
    (void)x;
    (void)y;
    (void)button;
    (void)state;
    return false;
}

bool BarModule::onMouseWheel(float x, float y, float delta, const AppState& state) {
    computeLayout(state, layout_);
    if (std::fabs(delta) < 0.01f) return false;

    if (layout_.wsContainerRect.expanded(4.0f).contains(x, y)) {
        // Scroll up -> previous workspace (-1), scroll down -> next workspace (+1)
        const int dir = (delta > 0.0f) ? -1 : 1;
        state.emit(Action::cycleWorkspace(dir));
        return true;
    }

    if (!layout_.statusPillRect.empty() &&
        (layout_.audioSlotRect.expanded(4.0f).contains(x, y) ||
         layout_.statusPillRect.expanded(2.0f).contains(x, y))) {
        Action a;
        a.kind = ActionKind::AdjustVolume;
        a.floatVal = (delta > 0.0f) ? 0.05f : -0.05f;
        state.emit(a);
        return true;
    }

    return false;
}

void BarModule::focusZone(int zone) {
    const int clamped = ((zone % kNumKbZones) + kNumKbZones) % kNumKbZones;
    kbZone_ = clamped;
    kbFocused_ = true;
    kbFocusT_.to(1.0f, AnimCurve::ExpressiveFastEffects, 1.0f);
}

void BarModule::focusNext(const AppState& state) {
    if (!kbFocused_) {
        kbZone_ = 0;
        kbFocused_ = true;
    } else {
        kbZone_ = (kbZone_ + 1) % kNumKbZones;
    }
    kbFocusT_.to(1.0f, AnimCurve::ExpressiveFastEffects, state.config.animScale);
    state.animTick();
    state.redraw();
}

void BarModule::focusPrev(const AppState& state) {
    if (!kbFocused_) {
        kbZone_ = kNumKbZones - 1;
        kbFocused_ = true;
    } else {
        kbZone_ = (kbZone_ + kNumKbZones - 1) % kNumKbZones;
    }
    kbFocusT_.to(1.0f, AnimCurve::ExpressiveFastEffects, state.config.animScale);
    state.animTick();
    state.redraw();
}

void BarModule::clearKeyboardFocus() {
    if (!kbFocused_ && kbFocusT_.target <= 0.001f) return;
    kbFocused_ = false;
    kbFocusT_.to(0.0f, AnimCurve::ExpressiveFastEffects, 1.0f);
}

bool BarModule::onKeyDown(UINT vk, bool ctrl, bool shift, bool alt, const AppState& state) {
    (void)ctrl;
    (void)alt;
    if (!kbFocused_) return false;

    if (vk == VK_ESCAPE) {
        clearKeyboardFocus();
        state.animTick();
        state.redraw();
        return true;
    }
    if (vk == VK_UP || (vk == VK_TAB && shift)) {
        focusPrev(state);
        return true;
    }
    if (vk == VK_DOWN || (vk == VK_TAB && !shift)) {
        focusNext(state);
        return true;
    }
    if (vk == VK_LEFT || vk == VK_RIGHT) {
        if (kbZone_ == 1) {
            state.emit(Action::cycleWorkspace(vk == VK_LEFT ? -1 : 1));
            return true;
        }
        if (vk == VK_LEFT) focusPrev(state);
        else focusNext(state);
        return true;
    }
    if (vk == VK_RETURN || vk == VK_SPACE) {
        switch (kbZone_) {
            case 0:
                clearKeyboardFocus();
                state.emit(Action::toggleDrawer(DrawerId::Launcher));
                break;
            case 1:
                state.emit(Action::cycleWorkspace(1));
                break;
            case 2:
                clearKeyboardFocus();
                state.emit(Action::toggleDrawer(DrawerId::Dashboard));
                break;
            case 3:
                clearKeyboardFocus();
                state.emit(Action::toggleDrawer(DrawerId::Notifications));
                break;
            case 4:
                clearKeyboardFocus();
                state.emit(Action::toggleDrawer(DrawerId::ControlCenter));
                break;
            case 5:
                clearKeyboardFocus();
                state.emit(Action::toggleDrawer(DrawerId::Session));
                break;
            default:
                break;
        }
        state.animTick();
        state.redraw();
        return true;
    }
    return false;
}

} // namespace winlite
