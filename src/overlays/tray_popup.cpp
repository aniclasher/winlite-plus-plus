#include "tray_popup.hpp"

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

inline bool stepToward(float& cur, float target, float dt, float speed, float eps = 0.002f) noexcept {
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
    const float c1 = 1.28f;
    const float c3 = c1 + 1.0f;
    float u = t - 1.0f;
    return 1.0f + c3 * u * u * u + c1 * u * u;
}

inline float effectiveBorder(const AppState& state) noexcept {
    return (state.config.borderEnabled && !state.fullscreenHidden) ? state.config.borderThickness : 0.0f;
}

std::wstring trayDisplayLabel(const TrayIconItem& item) {
    if (!item.tooltip.empty()) return item.tooltip;
    if (!item.exePath.empty()) {
        size_t pos = item.exePath.find_last_of(L"\\/");
        std::wstring base = (pos == std::wstring::npos) ? item.exePath : item.exePath.substr(pos + 1);
        size_t dot = base.find_last_of(L'.');
        if (dot != std::wstring::npos && dot > 0) base = base.substr(0, dot);
        if (!base.empty()) return base;
    }
    return L"Tray Icon";
}

std::wstring monogramFor(const std::wstring& label) {
    for (wchar_t ch : label) {
        if (ch > L' ') {
            if (ch >= L'a' && ch <= L'z') ch = static_cast<wchar_t>(ch - (L'a' - L'A'));
            return std::wstring(1, ch);
        }
    }
    return L"?";
}

} // namespace

TrayPopupModule::LayoutInfo TrayPopupModule::computeLayout(const AppState& state) const {
    LayoutInfo L{};
    L.w = kWidth;

    const int count = static_cast<int>(state.trayIcons.size());
    const int rows = (count > 0) ? ((count + kCols - 1) / kCols) : 0;
    float gridInnerH = (rows > 0)
        ? (static_cast<float>(rows) * kTileSize + static_cast<float>(rows - 1) * kTileGap)
        : 92.0f;

    float desiredH = kHeaderH + 10.0f + gridInnerH + 12.0f + kStatusBarH;
    L.h = clampf(desiredH, kMinHeight, kMaxHeight);

    L.refreshBtn = { kWidth - kPadX - 28.0f, (kHeaderH - 28.0f) * 0.5f + 2.0f, 28.0f, 28.0f };
    L.statusBar = { kPadX, L.h - kStatusBarH, kWidth - kPadX * 2.0f, kStatusBarH };

    const float gridTop = kHeaderH + 10.0f;
    const float gridBottom = L.statusBar.y - 8.0f;
    L.gridRect = { kPadX, gridTop, kWidth - kPadX * 2.0f, std::max(46.0f, gridBottom - gridTop) };

    L.contentH = (rows > 0) ? gridInnerH : 0.0f;
    L.maxScroll = std::max(0.0f, L.contentH - L.gridRect.h);

    float totalRowW = static_cast<float>(kCols) * kTileSize +
                      static_cast<float>(kCols - 1) * kTileGap;
    float startX = (L.gridRect.w - totalRowW) * 0.5f;

    L.tileRects.reserve(state.trayIcons.size());
    for (int i = 0; i < count; ++i) {
        int col = i % kCols;
        int row = i / kCols;
        L.tileRects.push_back({
            startX + static_cast<float>(col) * (kTileSize + kTileGap),
            static_cast<float>(row) * (kTileSize + kTileGap),
            kTileSize,
            kTileSize
        });
    }
    return L;
}

Rect TrayPopupModule::tileScreenRect(const LayoutInfo& L, int idx) const noexcept {
    if (idx < 0 || static_cast<size_t>(idx) >= L.tileRects.size()) return {};
    const Rect& local = L.tileRects[static_cast<size_t>(idx)];
    return {
        L.gridRect.x + local.x,
        L.gridRect.y + local.y - scrollY_,
        local.w,
        local.h
    };
}

Rect TrayPopupModule::getBounds(const AppState& state) const {
    LayoutInfo L = computeLayout(state);
    float b = effectiveBorder(state);
    float barW = state.config.barWidth;
    return {
        b + barW,
        state.monitorH - b - L.h - 14.0f,
        L.w,
        L.h
    };
}

void TrayPopupModule::layout(const AppState& state) {
    LayoutInfo L = computeLayout(state);
    scrollTarget_ = clampf(scrollTarget_, 0.0f, L.maxScroll);
    scrollY_ = clampf(scrollY_, 0.0f, L.maxScroll);
}

void TrayPopupModule::onOpen(const AppState& state) {
    open_ = true;
    openAnim_ = 0.0f;
    hoverIdx_ = -1;
    hoverRefresh_ = false;
    scrollY_ = 0.0f;
    scrollTarget_ = 0.0f;
    tileHoverAnims_.assign(state.trayIcons.size(), 0.0f);
    state.emit(Action::simple(ActionKind::RefreshTray));
}

void TrayPopupModule::onClose() {
    open_ = false;
    hoverIdx_ = -1;
    hoverRefresh_ = false;
    tileHoverAnims_.clear();
}

bool TrayPopupModule::update(float dt, const AppState& state) {
    dt = clampf(dt, 0.0005f, 0.05f);
    const float scale = (state.config.animScale > 0.05f) ? state.config.animScale : 1.0f;
    const float spFast = 19.0f / scale;

    bool animating = false;
    if (open_) {
        animating |= stepToward(openAnim_, 1.0f, dt, 15.0f / scale, 0.002f);
    }

    LayoutInfo L = computeLayout(state);
    scrollTarget_ = clampf(scrollTarget_, 0.0f, L.maxScroll);
    animating |= stepToward(scrollY_, scrollTarget_, dt, 18.0f / scale, 0.25f);

    if (tileHoverAnims_.size() != state.trayIcons.size()) {
        tileHoverAnims_.assign(state.trayIcons.size(), 0.0f);
    }
    if (hoverIdx_ >= static_cast<int>(state.trayIcons.size())) {
        hoverIdx_ = -1;
    }
    for (size_t i = 0; i < state.trayIcons.size(); ++i) {
        float hTarget = (hoverIdx_ == static_cast<int>(i)) ? 1.0f : 0.0f;
        animating |= stepToward(tileHoverAnims_[i], hTarget, dt, spFast, 0.004f);
    }

    animating |= stepToward(refreshHoverAnim_, hoverRefresh_ ? 1.0f : 0.0f, dt, spFast);
    if (stepToward(refreshSpinDeg_, refreshSpinTargetDeg_, dt, 10.0f / scale, 0.5f)) {
        animating = true;
    } else {
        refreshSpinDeg_ = std::fmod(refreshSpinDeg_, 360.0f);
        refreshSpinTargetDeg_ = refreshSpinDeg_;
    }

    return animating;
}

void TrayPopupModule::render(RenderCtx& ctx, const AppState& state) {
    const LayoutInfo L = computeLayout(state);
    const Palette& p = state.palette;
    const float R = clampf(state.config.drawerCornerRadius, 0.0f, 36.0f);

    const float openEased = cubicBezierOvershoot(openAnim_);
    const float slideX = (1.0f - openEased) * -14.0f;
    const float slideY = (1.0f - openEased) * 10.0f;
    const bool useOpenAnim = openAnim_ < 0.998f;

    ctx.pushClipRect({ 0.0f, 0.0f, L.w, L.h });
    if (useOpenAnim) {
        ctx.pushOpacity(clamp01(openAnim_));
        ctx.pushTranslate(slideX, slideY);
    }

    // Popover base attached cleanly to left Bar edge (top-right & bottom-right rounded R=22)
    Color baseSurface = p.surface.withAlpha(clampf(state.config.surfaceAlpha + 0.02f, 0.90f, 0.99f));
    ctx.fillRoundedRect({ -R, 0.0f, L.w + R, L.h }, R, baseSurface);
    ctx.strokeRoundedRect({ -R, 0.5f, L.w + R - 0.5f, L.h - 1.0f }, R, 1.0f,
                          p.outlineVariant.mulAlpha(0.46f));

    // ========================================================================
    // Header: Title + Icon Count Pill + Refresh Button
    // ========================================================================
    {
        std::wstring title = L"System Tray";
        Vec2 tSz = ctx.measureText(title, 14.0f, FontWeight::SemiBold, FontFamily::Sans);
        Rect titleR = { kPadX, 2.0f, tSz.x + 2.0f, kHeaderH - 2.0f };
        ctx.drawText(title, titleR, 14.0f, FontWeight::SemiBold, p.onSurface,
                     HAlign::Left, VAlign::Center, FontFamily::Sans, false, false);

        if (!state.trayIcons.empty()) {
            int n = static_cast<int>(state.trayIcons.size());
            float bw = (n >= 10) ? 24.0f : 20.0f;
            Rect badge = { titleR.right() + 7.0f, titleR.centerY() - 9.0f, bw, 18.0f };
            ctx.fillRoundedRect(badge, 9.0f, p.primaryContainer);
            ctx.drawText(std::to_wstring(n), badge, 9.8f, FontWeight::SemiBold, p.onPrimaryContainer,
                         HAlign::Center, VAlign::Center, FontFamily::Sans, false, true);
        }

        Color refBg = Color::lerp(p.surfaceContainerHigh, p.primaryContainer, refreshHoverAnim_);
        ctx.fillCircle(L.refreshBtn.centerX(), L.refreshBtn.centerY(), 14.0f, refBg);
        ctx.pushRotate(refreshSpinDeg_, L.refreshBtn.centerX(), L.refreshBtn.centerY());
        ctx.drawIconGlyph(icons::Refresh, L.refreshBtn, 12.0f,
                          Color::lerp(p.onSurfaceVariant, p.onPrimaryContainer, refreshHoverAnim_));
        ctx.popTransform();
    }

    ctx.fillLine({ kPadX, kHeaderH }, { L.w - kPadX, kHeaderH },
                 1.0f, p.outlineVariant.mulAlpha(0.28f), false);

    // ========================================================================
    // Tray Icons Grid or Empty State
    // ========================================================================
    ctx.pushClipRect(L.gridRect);

    if (state.trayIcons.empty()) {
        float cx = L.gridRect.centerX();
        float cy = L.gridRect.centerY() - 10.0f;
        ctx.fillCircle(cx, cy, 24.0f, p.surfaceContainer);
        ctx.drawIconGlyph(icons::Apps, { cx - 15.0f, cy - 15.0f, 30.0f, 30.0f },
                          16.0f, p.onSurfaceVariant.mulAlpha(0.75f));
        ctx.drawText(L"No tray icons found",
                     { L.gridRect.x, cy + 30.0f, L.gridRect.w, 18.0f },
                     12.5f, FontWeight::SemiBold, p.onSurface,
                     HAlign::Center, VAlign::Center, FontFamily::Sans, false, false);
        ctx.drawText(L"Click refresh to scan Windows tray",
                     { L.gridRect.x, cy + 48.0f, L.gridRect.w, 16.0f },
                     10.5f, FontWeight::Regular, p.onSurfaceVariant.mulAlpha(0.78f),
                     HAlign::Center, VAlign::Center, FontFamily::Sans, true, false);
    } else {
        for (size_t i = 0; i < state.trayIcons.size(); ++i) {
            Rect tile = tileScreenRect(L, static_cast<int>(i));
            if (tile.bottom() < L.gridRect.top() - 6.0f ||
                tile.top() > L.gridRect.bottom() + 6.0f) {
                continue;
            }
            const TrayIconItem& item = state.trayIcons[i];
            float hov = (i < tileHoverAnims_.size()) ? tileHoverAnims_[i] : 0.0f;

            Color tileBg = Color::lerp(p.surfaceContainer, p.primaryContainer, hov);
            ctx.fillRoundedRect(tile, 14.0f, tileBg);
            ctx.strokeRoundedRect(tile.inset(0.5f), 13.5f, 1.0f,
                                  Color::lerp(p.outlineVariant.mulAlpha(0.22f),
                                              p.primary.mulAlpha(0.45f), hov));

            float sc = 1.0f + 0.09f * hov;
            ctx.pushScale(sc, sc, tile.centerX(), tile.centerY());
            Rect iconR = tile.inset(11.0f);
            if (item.icon) {
                ctx.drawHIcon(item.icon, iconR, 1.0f);
            } else {
                std::wstring label = trayDisplayLabel(item);
                ctx.fillCircle(tile.centerX(), tile.centerY(), 12.0f,
                               Color::lerp(p.surfaceContainerHighest, p.primary.mulAlpha(0.25f), hov));
                ctx.drawText(monogramFor(label), iconR, 12.0f, FontWeight::Bold,
                             Color::lerp(p.onSurfaceVariant, p.onPrimaryContainer, hov),
                             HAlign::Center, VAlign::Center, FontFamily::Sans, false, false);
            }
            ctx.popTransform();
        }

        if (L.maxScroll > 1.0f) {
            float barX = L.gridRect.right() + 4.0f;
            float barH = L.gridRect.h;
            float thumbH = std::max(22.0f, barH * (barH / L.contentH));
            float frac = clamp01(scrollY_ / L.maxScroll);
            float thumbY = L.gridRect.y + frac * (barH - thumbH);
            ctx.fillRoundedRect({ barX, L.gridRect.y, 3.5f, barH }, 1.75f,
                                p.surfaceContainerHighest.mulAlpha(0.32f));
            ctx.fillRoundedRect({ barX, thumbY, 3.5f, thumbH }, 1.75f, p.primary.mulAlpha(0.62f));
        }
    }

    ctx.popClipRect();

    // ========================================================================
    // Bottom Tooltip Status Bar
    // ========================================================================
    ctx.fillLine({ kPadX, L.statusBar.y }, { L.w - kPadX, L.statusBar.y },
                 1.0f, p.outlineVariant.mulAlpha(0.25f), false);

    if (hoverIdx_ >= 0 && static_cast<size_t>(hoverIdx_) < state.trayIcons.size()) {
        std::wstring tip = trayDisplayLabel(state.trayIcons[static_cast<size_t>(hoverIdx_)]);
        ctx.drawText(tip, L.statusBar, 11.2f, FontWeight::Medium, p.onSurface,
                     HAlign::Left, VAlign::Center, FontFamily::Sans, true, false);
    } else {
        ctx.drawText(L"Left click open  \u00b7  Right click menu", L.statusBar,
                     10.2f, FontWeight::Regular, p.onSurfaceVariant.mulAlpha(0.78f),
                     HAlign::Center, VAlign::Center, FontFamily::Sans, true, false);
    }

    if (useOpenAnim) {
        ctx.popTransform();
        ctx.popOpacity();
    }
    ctx.popClipRect();
}

void TrayPopupModule::emitTrayClick(const TrayIconItem& item, float btnVal, const AppState& state) {
    Action a;
    a.kind = ActionKind::TrayIconClick;
    a.hwndVal = item.hwnd;
    a.intVal = static_cast<int>(item.uid);
    a.floatVal = btnVal;
    a.strVal = std::to_wstring(item.callbackMsg);
    state.emit(a);
}

bool TrayPopupModule::onMouseMove(float x, float y, const AppState& state) {
    LayoutInfo L = computeLayout(state);
    bool nextRef = L.refreshBtn.contains(x, y);
    int nextIdx = -1;
    if (L.gridRect.contains(x, y)) {
        for (size_t i = 0; i < state.trayIcons.size(); ++i) {
            if (tileScreenRect(L, static_cast<int>(i)).contains(x, y)) {
                nextIdx = static_cast<int>(i);
                break;
            }
        }
    }
    if (nextRef != hoverRefresh_ || nextIdx != hoverIdx_) {
        hoverRefresh_ = nextRef;
        hoverIdx_ = nextIdx;
        return true;
    }
    return false;
}

void TrayPopupModule::onMouseLeave() {
    hoverIdx_ = -1;
    hoverRefresh_ = false;
}

bool TrayPopupModule::onMouseDown(float x, float y, int button, const AppState& state) {
    LayoutInfo L = computeLayout(state);
    if (button == 0 && L.refreshBtn.contains(x, y)) {
        refreshSpinTargetDeg_ += 360.0f;
        state.emit(Action::simple(ActionKind::RefreshTray));
        return true;
    }

    if (L.gridRect.contains(x, y)) {
        for (size_t i = 0; i < state.trayIcons.size(); ++i) {
            if (!tileScreenRect(L, static_cast<int>(i)).contains(x, y)) continue;
            const TrayIconItem& item = state.trayIcons[i];
            if (button == 1) {
                emitTrayClick(item, 1.0f, state);
                return true;
            }
            if (button == 2) {
                emitTrayClick(item, 2.0f, state);
                return true;
            }
            if (button == 0) {
                bool isDouble = (item.hwnd == lastClickHwnd_ && item.uid == lastClickUid_ &&
                                 state.nowMs >= lastClickMs_ && (state.nowMs - lastClickMs_) <= 380);
                lastClickHwnd_ = item.hwnd;
                lastClickUid_ = item.uid;
                lastClickMs_ = state.nowMs;
                emitTrayClick(item, isDouble ? 2.0f : 0.0f, state);
                return true;
            }
        }
    }
    return false;
}

bool TrayPopupModule::onMouseWheel(float x, float y, float delta, const AppState& state) {
    (void)x; (void)y;
    LayoutInfo L = computeLayout(state);
    if (L.maxScroll <= 0.5f) return false;
    scrollTarget_ = clampf(scrollTarget_ - delta * 44.0f, 0.0f, L.maxScroll);
    return true;
}

bool TrayPopupModule::onKeyDown(UINT vk, bool ctrl, bool shift, bool alt, const AppState& state) {
    (void)ctrl; (void)shift; (void)alt;
    if (vk == VK_ESCAPE) {
        state.emit(Action::closeDrawer());
        return true;
    }
    return false;
}

} // namespace winlite
