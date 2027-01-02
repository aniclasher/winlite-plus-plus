#include "alttab.hpp"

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

// Exact cubic-bezier evaluator with Newton-Raphson + bisection fallback (self-contained)
float evalCubicBezier(float t, float x1, float y1, float x2, float y2) noexcept {
    t = clamp01(t);
    auto sampleX = [&](float u) {
        float m = 1.0f - u;
        return 3.0f * m * m * u * x1 + 3.0f * m * u * u * x2 + u * u * u;
    };
    auto sampleDX = [&](float u) {
        float m = 1.0f - u;
        return 3.0f * m * m * x1 + 6.0f * m * u * (x2 - x1) + 3.0f * u * u * (1.0f - x2);
    };
    auto sampleY = [&](float u) {
        float m = 1.0f - u;
        return 3.0f * m * m * u * y1 + 3.0f * m * u * u * y2 + u * u * u;
    };

    float u = t;
    for (int i = 0; i < 6; ++i) {
        float err = sampleX(u) - t;
        if (std::fabs(err) < 1e-5f) return sampleY(u);
        float dx = sampleDX(u);
        if (std::fabs(dx) < 1e-5f) break;
        u = clamp01(u - err / dx);
    }
    float lo = 0.0f, hi = 1.0f;
    u = t;
    for (int i = 0; i < 10; ++i) {
        float x = sampleX(u);
        if (std::fabs(x - t) < 1e-5f) break;
        if (x < t) lo = u;
        else hi = u;
        u = 0.5f * (lo + hi);
    }
    return sampleY(u);
}

// M3 ExpressiveDefaultSpatial: cubic-bezier(0.38, 1.21, 0.22, 1.00)
inline float expressiveDefaultSpatial(float t) noexcept {
    return evalCubicBezier(t, 0.38f, 1.21f, 0.22f, 1.00f);
}

std::wstring desktopLabel(int idx, const AppState& state) {
    if (idx >= 0 && static_cast<size_t>(idx) < state.desktopNames.size() &&
        !state.desktopNames[idx].empty()) {
        return state.desktopNames[idx];
    }
    wchar_t buf[32]{};
    std::swprintf(buf, 32, L"Desktop %d", idx + 1);
    return buf;
}

std::wstring fallbackMonogram(const WindowItem& w) {
    const std::wstring& src = !w.appName.empty() ? w.appName : w.title;
    for (wchar_t ch : src) {
        if (ch > L' ') {
            if (ch >= L'a' && ch <= L'z') ch = static_cast<wchar_t>(ch - (L'a' - L'A'));
            return std::wstring(1, ch);
        }
    }
    return L"?";
}

} // namespace

std::vector<AltTabModule::FilteredEntry> AltTabModule::buildFiltered(const AppState& state) const {
    std::vector<FilteredEntry> out;
    out.reserve(state.windows.size());
    for (size_t i = 0; i < state.windows.size(); ++i) {
        const auto& w = state.windows[i];
        if (!w.hwnd) continue;
        if (desktopFilter_ >= 0 && w.desktopIndex != desktopFilter_) continue;
        out.push_back({ static_cast<int>(i), &w });
    }
    return out;
}

AltTabModule::LayoutInfo AltTabModule::computeLayout(const AppState& state,
                                                     const std::vector<FilteredEntry>& filtered) const {
    LayoutInfo L{};
    const int deskCount = std::max(1, state.ws.count);
    const int winCount = static_cast<int>(filtered.size());

    // Count windows per desktop
    std::vector<int> deskCounts(static_cast<size_t>(deskCount), 0);
    int totalCount = 0;
    for (const auto& w : state.windows) {
        if (!w.hwnd) continue;
        ++totalCount;
        if (w.desktopIndex >= 0 && w.desktopIndex < deskCount) {
            ++deskCounts[static_cast<size_t>(w.desktopIndex)];
        }
    }

    // Columns & rows
    if (winCount == 0) {
        L.cols = 1;
        L.rows = 1;
        L.contentH = 128.0f;
    } else {
        L.cols = std::clamp(winCount, 1, kMaxCols);
        L.rows = (winCount + L.cols - 1) / L.cols;
        L.contentH = static_cast<float>(L.rows) * kCardH +
                     static_cast<float>(std::max(0, L.rows - 1)) * kCardGap;
    }

    float maxGridH = static_cast<float>(kMaxVisibleRows) * kCardH +
                     static_cast<float>(kMaxVisibleRows - 1) * kCardGap;
    float visibleGridH = std::min(L.contentH, maxGridH);
    L.maxScroll = std::max(0.0f, L.contentH - visibleGridH);

    // Estimate width needed for desktop strip so tabs don't feel cramped
    float desiredTabW = 78.0f + static_cast<float>(deskCount) * 108.0f + 44.0f;
    float gridInnerW = (winCount == 0)
        ? 460.0f
        : static_cast<float>(L.cols) * kCardW + static_cast<float>(std::max(0, L.cols - 1)) * kCardGap;
    float innerW = std::max({ gridInnerW, std::min(desiredTabW, kMaxPanelW - kPadX * 2.0f),
                              kMinPanelW - kPadX * 2.0f });
    L.panelW = std::clamp(innerW + kPadX * 2.0f, kMinPanelW,
                          std::min(kMaxPanelW, state.monitorW - 80.0f));
    innerW = L.panelW - kPadX * 2.0f;

    L.panelH = kPadTop + kStripH + kStripGap + visibleGridH + kHintGap + kHintBarH + kPadBottom;
    L.panelRect = { kShadowPad, kShadowPad, L.panelW, L.panelH };
    L.stripRect = { L.panelRect.x + kPadX, L.panelRect.y + kPadTop, innerW, kStripH };

    // Build desktop tabs + '+' button
    const float addBtnSz = 30.0f;
    L.addDesktopBtn = {
        L.stripRect.right() - addBtnSz,
        L.stripRect.centerY() - addBtnSz * 0.5f,
        addBtnSz,
        addBtnSz
    };

    const float tabsAvailW = L.addDesktopBtn.x - L.stripRect.x - 10.0f;
    const float tabGap = 6.0f;
    const int tabTotal = deskCount + 1;
    // Give "All" a compact width, share rest equally among desktops (clamped nicely)
    float allW = std::clamp(70.0f, 56.0f, tabsAvailW * 0.28f);
    float deskW = (tabsAvailW - allW - tabGap * static_cast<float>(tabTotal - 1)) /
                  static_cast<float>(deskCount);
    deskW = std::clamp(deskW, 64.0f, 138.0f);

    float tx = L.stripRect.x;
    TabRect allTab{};
    allTab.filter = -1;
    allTab.label = L"All";
    allTab.count = totalCount;
    allTab.isCurrentDesktop = false;
    allTab.rect = { tx, L.stripRect.y + 3.0f, allW, kStripH - 6.0f };
    L.tabs.push_back(allTab);
    tx += allW + tabGap;

    for (int d = 0; d < deskCount; ++d) {
        TabRect tr{};
        tr.filter = d;
        tr.label = (deskW < 88.0f) ? (L"D" + std::to_wstring(d + 1)) : desktopLabel(d, state);
        tr.count = deskCounts[static_cast<size_t>(d)];
        tr.isCurrentDesktop = (d == state.ws.current);
        tr.rect = { tx, L.stripRect.y + 3.0f, deskW, kStripH - 6.0f };
        L.tabs.push_back(std::move(tr));
        tx += deskW + tabGap;
    }

    L.gridClipRect = {
        L.panelRect.x + kPadX,
        L.stripRect.bottom() + kStripGap,
        innerW,
        visibleGridH
    };

    // Center card grid horizontally inside gridClipRect when tab strip makes panel wider
    float usedGridW = static_cast<float>(L.cols) * kCardW +
                      static_cast<float>(std::max(0, L.cols - 1)) * kCardGap;
    float gridStartX = (innerW - usedGridW) * 0.5f;

    L.cardRects.reserve(filtered.size());
    for (int i = 0; i < winCount; ++i) {
        int col = i % L.cols;
        int row = i / L.cols;
        L.cardRects.push_back({
            gridStartX + static_cast<float>(col) * (kCardW + kCardGap),
            static_cast<float>(row) * (kCardH + kCardGap),
            kCardW,
            kCardH
        });
    }

    return L;
}

Rect AltTabModule::cardScreenRect(const LayoutInfo& L, int idx) const noexcept {
    if (idx < 0 || static_cast<size_t>(idx) >= L.cardRects.size()) return {};
    const Rect& local = L.cardRects[static_cast<size_t>(idx)];
    return {
        L.gridClipRect.x + local.x,
        L.gridClipRect.y + local.y - scrollY_,
        local.w,
        local.h
    };
}

Rect AltTabModule::closeBtnRect(const Rect& cardR) const noexcept {
    return { cardR.x + 12.0f, cardR.y + 12.0f, 22.0f, 22.0f };
}

void AltTabModule::ensureSelectionVisible(const LayoutInfo& L) {
    if (selectedIdx_ < 0 || static_cast<size_t>(selectedIdx_) >= L.cardRects.size()) {
        scrollTarget_ = 0.0f;
        return;
    }
    const Rect& cr = L.cardRects[static_cast<size_t>(selectedIdx_)];
    float viewH = L.gridClipRect.h;
    if (cr.top() < scrollTarget_) {
        scrollTarget_ = cr.top();
    } else if (cr.bottom() > scrollTarget_ + viewH) {
        scrollTarget_ = cr.bottom() - viewH;
    }
    scrollTarget_ = clampf(scrollTarget_, 0.0f, L.maxScroll);
}

void AltTabModule::syncSelectionFromHwnd(const std::vector<FilteredEntry>& filtered) {
    if (filtered.empty()) {
        selectedIdx_ = -1;
        selectedHwnd_ = nullptr;
        return;
    }
    if (selectedHwnd_) {
        for (size_t i = 0; i < filtered.size(); ++i) {
            if (filtered[i].item->hwnd == selectedHwnd_) {
                selectedIdx_ = static_cast<int>(i);
                return;
            }
        }
    }
    selectedIdx_ = std::clamp(selectedIdx_, 0, static_cast<int>(filtered.size()) - 1);
    selectedHwnd_ = filtered[static_cast<size_t>(selectedIdx_)].item->hwnd;
}

Rect AltTabModule::getBounds(const AppState& state) const {
    auto filtered = buildFiltered(state);
    LayoutInfo L = computeLayout(state, filtered);
    float totalW = L.panelW + kShadowPad * 2.0f;
    float totalH = L.panelH + kShadowPad * 2.0f;
    return {
        (state.monitorW - totalW) * 0.5f,
        (state.monitorH - totalH) * 0.5f,
        totalW,
        totalH
    };
}

void AltTabModule::layout(const AppState& state) {
    auto filtered = buildFiltered(state);
    syncSelectionFromHwnd(filtered);
    LayoutInfo L = computeLayout(state, filtered);
    scrollTarget_ = clampf(scrollTarget_, 0.0f, L.maxScroll);
    scrollY_ = clampf(scrollY_, 0.0f, L.maxScroll);
}

void AltTabModule::onOpen(const AppState& state) {
    open_ = true;
    openT_ = 0.0f;
    firstFrame_ = true;
    hoverCardIdx_ = -1;
    hoverCloseIdx_ = -1;
    hoverTabIdx_ = -1;
    hoverAddBtn_ = false;
    selInitialized_ = false;
    tabPillInitialized_ = false;

    // Initialize desktop filter from AppState & config
    if (state.altTabDesktopFilter >= -1 && state.altTabDesktopFilter < std::max(1, state.ws.count)) {
        desktopFilter_ = state.altTabDesktopFilter;
    } else if (state.config.altTabShowAllDesktops && state.altTabAllDesktops) {
        desktopFilter_ = -1;
    } else {
        desktopFilter_ = state.ws.current;
    }

    auto filtered = buildFiltered(state);
    if (!filtered.empty()) {
        int startIdx = std::clamp(state.altTabSelectedIndex, 0, static_cast<int>(filtered.size()) - 1);
        if (state.altTabSelectedIndex == 0) {
            // Skip topmost non-active windows (e.g. PiP/widgets) so a single Alt+Tab
            // always steps off the currently focused window rather than onto it.
            for (size_t i = 0; i < filtered.size(); ++i) {
                if (filtered[i].item->active) {
                    startIdx = static_cast<int>(i);
                    break;
                }
            }
        }
        selectedIdx_ = startIdx;
        selectedHwnd_ = filtered[static_cast<size_t>(startIdx)].item->hwnd;
    } else {
        selectedIdx_ = -1;
        selectedHwnd_ = nullptr;
    }

    LayoutInfo L = computeLayout(state, filtered);
    scrollY_ = scrollTarget_ = 0.0f;
    ensureSelectionVisible(L);
    scrollY_ = scrollTarget_;
}

void AltTabModule::onClose() {
    open_ = false;
    hoverCardIdx_ = -1;
    hoverCloseIdx_ = -1;
    hoverTabIdx_ = -1;
    hoverAddBtn_ = false;
    cardHoverAnims_.clear();
    closeHoverAnims_.clear();
}

HWND AltTabModule::selectedHwnd() const noexcept {
    return selectedHwnd_;
}

void AltTabModule::setDesktopFilter(int filter, const AppState& state) {
    int deskCount = std::max(1, state.ws.count);
    if (filter < -1 || filter >= deskCount) filter = -1;
    desktopFilter_ = filter;
    hoverCardIdx_ = -1;
    hoverCloseIdx_ = -1;
    auto filtered = buildFiltered(state);
    if (!filtered.empty()) {
        selectedIdx_ = 0;
        selectedHwnd_ = filtered[0].item->hwnd;
    } else {
        selectedIdx_ = -1;
        selectedHwnd_ = nullptr;
    }
    scrollTarget_ = 0.0f;
}

void AltTabModule::stepSelection(int delta, const AppState& state) {
    auto filtered = buildFiltered(state);
    if (filtered.empty()) {
        selectedIdx_ = -1;
        selectedHwnd_ = nullptr;
        return;
    }
    syncSelectionFromHwnd(filtered);
    int n = static_cast<int>(filtered.size());
    selectedIdx_ = (selectedIdx_ + delta) % n;
    if (selectedIdx_ < 0) selectedIdx_ += n;
    selectedHwnd_ = filtered[static_cast<size_t>(selectedIdx_)].item->hwnd;
    LayoutInfo L = computeLayout(state, filtered);
    ensureSelectionVisible(L);
}

void AltTabModule::moveGridSelection(int dCol, int dRow, const AppState& state) {
    auto filtered = buildFiltered(state);
    if (filtered.empty()) return;
    syncSelectionFromHwnd(filtered);
    LayoutInfo L = computeLayout(state, filtered);
    int n = static_cast<int>(filtered.size());
    int cur = selectedIdx_;
    int col = cur % L.cols;
    int row = cur / L.cols;

    if (dCol != 0) {
        int next = (cur + dCol + n) % n;
        selectedIdx_ = next;
    } else if (dRow != 0) {
        int nextRow = row + dRow;
        if (nextRow < 0) nextRow = L.rows - 1;
        else if (nextRow >= L.rows) nextRow = 0;
        int next = nextRow * L.cols + col;
        if (next >= n) next = n - 1;
        selectedIdx_ = next;
    }
    selectedHwnd_ = filtered[static_cast<size_t>(selectedIdx_)].item->hwnd;
    ensureSelectionVisible(L);
}

void AltTabModule::commitSelection(const AppState& state) {
    auto filtered = buildFiltered(state);
    syncSelectionFromHwnd(filtered);
    if (selectedIdx_ >= 0 && static_cast<size_t>(selectedIdx_) < filtered.size()) {
        const auto& fe = filtered[static_cast<size_t>(selectedIdx_)];
        state.emit(Action::switchToWindow(fe.item->hwnd, fe.stateIndex));
        state.emit(Action::closeDrawer());
    } else if (desktopFilter_ >= 0 && desktopFilter_ != state.ws.current) {
        state.emit(Action::switchWorkspace(desktopFilter_));
        state.emit(Action::closeDrawer());
    } else {
        state.emit(Action::closeDrawer());
    }
}

void AltTabModule::closeSelectedWindow(const AppState& state) {
    auto filtered = buildFiltered(state);
    syncSelectionFromHwnd(filtered);
    if (selectedIdx_ >= 0 && static_cast<size_t>(selectedIdx_) < filtered.size()) {
        HWND hwnd = filtered[static_cast<size_t>(selectedIdx_)].item->hwnd;
        state.emit(Action::closeWindow(hwnd));
    }
}

bool AltTabModule::update(float dt, const AppState& state) {
    dt = clampf(dt, 0.0005f, 0.05f);
    const float scale = (state.config.animScale > 0.05f) ? state.config.animScale : 1.0f;
    bool animating = false;

    // Open entrance animation (~280ms * animScale using ExpressiveDefaultSpatial)
    if (open_ && openT_ < 1.0f) {
        float dur = 0.28f * scale;
        openT_ = std::min(1.0f, openT_ + dt / std::max(0.05f, dur));
        if (openT_ < 1.0f) animating = true;
    }

    auto filtered = buildFiltered(state);
    syncSelectionFromHwnd(filtered);
    LayoutInfo L = computeLayout(state, filtered);

    scrollTarget_ = clampf(scrollTarget_, 0.0f, L.maxScroll);
    animating |= stepToward(scrollY_, scrollTarget_, dt, 18.0f / scale, 0.25f);

    // Gliding active tab pill
    for (const auto& tr : L.tabs) {
        if (tr.filter == desktopFilter_) {
            if (!tabPillInitialized_) {
                tabPillInitialized_ = true;
                tabPillX_ = tr.rect.x;
                tabPillW_ = tr.rect.w;
            } else {
                animating |= stepToward(tabPillX_, tr.rect.x, dt, 20.0f / scale, 0.2f);
                animating |= stepToward(tabPillW_, tr.rect.w, dt, 20.0f / scale, 0.2f);
            }
            break;
        }
    }

    // Gliding selection highlight frame
    if (selectedIdx_ >= 0 && static_cast<size_t>(selectedIdx_) < L.cardRects.size()) {
        Rect target = L.cardRects[static_cast<size_t>(selectedIdx_)];
        if (!selInitialized_ || firstFrame_) {
            selInitialized_ = true;
            selX_ = target.x;
            selY_ = target.y;
            selW_ = target.w;
            selH_ = target.h;
            selAlpha_ = 1.0f;
        } else {
            animating |= stepToward(selX_, target.x, dt, 22.0f / scale, 0.2f);
            animating |= stepToward(selY_, target.y, dt, 22.0f / scale, 0.2f);
            animating |= stepToward(selW_, target.w, dt, 22.0f / scale, 0.2f);
            animating |= stepToward(selH_, target.h, dt, 22.0f / scale, 0.2f);
            animating |= stepToward(selAlpha_, 1.0f, dt, 20.0f / scale, 0.01f);
        }
    } else {
        animating |= stepToward(selAlpha_, 0.0f, dt, 18.0f / scale, 0.01f);
    }

    // Per-card hover & close-button hover animations
    if (cardHoverAnims_.size() != filtered.size()) {
        cardHoverAnims_.assign(filtered.size(), 0.0f);
        closeHoverAnims_.assign(filtered.size(), 0.0f);
    }
    for (size_t i = 0; i < filtered.size(); ++i) {
        float hTarget = (hoverCardIdx_ == static_cast<int>(i)) ? 1.0f : 0.0f;
        float cTarget = (hoverCloseIdx_ == static_cast<int>(i)) ? 1.0f : 0.0f;
        animating |= stepToward(cardHoverAnims_[i], hTarget, dt, 18.0f / scale, 0.005f);
        animating |= stepToward(closeHoverAnims_[i], cTarget, dt, 20.0f / scale, 0.005f);
    }

    animating |= stepToward(addBtnHoverAnim_, hoverAddBtn_ ? 1.0f : 0.0f, dt, 18.0f / scale, 0.005f);
    firstFrame_ = false;
    return animating;
}

void AltTabModule::render(RenderCtx& ctx, const AppState& state) {
    auto filtered = buildFiltered(state);
    LayoutInfo L = computeLayout(state, filtered);
    const Palette& p = state.palette;

    const float alpha = clamp01(openT_ * 1.15f);
    const float eased = expressiveDefaultSpatial(openT_);
    const float scaleVal = 0.94f + 0.06f * eased;
    const bool useOpenTransform = openT_ < 0.999f;

    if (useOpenTransform) {
        ctx.pushOpacity(alpha);
        ctx.pushScale(scaleVal, scaleVal, L.panelRect.centerX(), L.panelRect.centerY());
    }

    // Elevated container shadow + base surface
    ctx.drawSoftShadow(L.panelRect, kPanelRadius, 14.0f, 0.34f * alpha);
    Color panelBg = p.surface.withAlpha(clampf(state.config.surfaceAlpha + 0.02f, 0.92f, 0.99f));
    ctx.fillRoundedRect(L.panelRect, kPanelRadius, panelBg);
    ctx.strokeRoundedRect(L.panelRect.inset(0.5f), kPanelRadius - 0.5f, 1.0f,
                          p.outlineVariant.mulAlpha(0.52f));

    // ========================================================================
    // Top Virtual Desktop Strip
    // ========================================================================
    {
        // Subtle pill track behind desktop tabs
        Rect track = {
            L.stripRect.x - 2.0f, L.stripRect.y,
            L.addDesktopBtn.x - L.stripRect.x - 6.0f, kStripH
        };
        ctx.fillRoundedRect(track, kStripH * 0.5f, p.surfaceContainerLow);

        // Gliding active filter pill
        if (tabPillInitialized_) {
            Rect activePill = { tabPillX_, L.stripRect.y + 3.0f, tabPillW_, kStripH - 6.0f };
            ctx.fillRoundedRect(activePill, (kStripH - 6.0f) * 0.5f, p.primaryContainer);
            ctx.strokeRoundedRect(activePill.inset(0.5f), (kStripH - 6.0f) * 0.5f - 0.5f,
                                  1.0f, p.primary.mulAlpha(0.38f));
        }

        // Tabs
        for (size_t i = 0; i < L.tabs.size(); ++i) {
            const auto& tr = L.tabs[i];
            const bool isSelected = (tr.filter == desktopFilter_);
            const bool isHover = (hoverTabIdx_ == static_cast<int>(i));

            if (!isSelected && isHover) {
                ctx.fillRoundedRect(tr.rect, tr.rect.h * 0.5f, p.surfaceContainerHigh.mulAlpha(0.85f));
            }

            Color textCol = isSelected
                ? p.onPrimaryContainer
                : (isHover ? p.onSurface : p.onSurfaceVariant);

            // Reserve space on right for count badge
            float badgeW = (tr.count >= 10) ? 22.0f : 18.0f;
            float leftPad = tr.isCurrentDesktop ? 16.0f : 10.0f;

            if (tr.isCurrentDesktop) {
                ctx.fillCircle(tr.rect.x + 10.0f, tr.rect.centerY(), 3.0f,
                               isSelected ? p.primary : p.primary.mulAlpha(0.85f));
            }

            Rect labelR = {
                tr.rect.x + leftPad,
                tr.rect.y,
                std::max(16.0f, tr.rect.w - leftPad - badgeW - 8.0f),
                tr.rect.h
            };
            ctx.drawText(tr.label, labelR, 11.5f,
                         isSelected ? FontWeight::SemiBold : FontWeight::Medium,
                         textCol, HAlign::Center, VAlign::Center, FontFamily::Sans, true, false);

            // Count badge pill
            Rect badgeR = {
                tr.rect.right() - badgeW - 6.0f,
                tr.rect.centerY() - 8.0f,
                badgeW,
                16.0f
            };
            ctx.fillRoundedRect(badgeR, 8.0f,
                                isSelected ? p.primary.mulAlpha(0.24f) : p.surfaceContainerHighest);
            ctx.drawText(std::to_wstring(tr.count), badgeR, 9.5f, FontWeight::SemiBold,
                         isSelected ? p.onPrimaryContainer : p.onSurfaceVariant,
                         HAlign::Center, VAlign::Center, FontFamily::Sans, false, true);
        }

        // '+' Add Virtual Desktop button
        Color addBg = Color::lerp(p.surfaceContainerHigh, p.primaryContainer, addBtnHoverAnim_);
        Color addFg = Color::lerp(p.onSurfaceVariant, p.onPrimaryContainer, addBtnHoverAnim_);
        ctx.fillCircle(L.addDesktopBtn.centerX(), L.addDesktopBtn.centerY(), 15.0f, addBg);
        ctx.strokeCircle(L.addDesktopBtn.centerX(), L.addDesktopBtn.centerY(), 14.5f, 1.0f,
                         Color::lerp(p.outlineVariant.mulAlpha(0.35f), p.primary.mulAlpha(0.45f),
                                     addBtnHoverAnim_));
        float cx = L.addDesktopBtn.centerX();
        float cy = L.addDesktopBtn.centerY();
        ctx.fillLine({ cx - 5.0f, cy }, { cx + 5.0f, cy }, 1.8f, addFg);
        ctx.fillLine({ cx, cy - 5.0f }, { cx, cy + 5.0f }, 1.8f, addFg);
    }

    // ========================================================================
    // Window Cards Grid
    // ========================================================================
    ctx.pushClipRect(L.gridClipRect);

    if (filtered.empty()) {
        Rect emptyBox = {
            L.gridClipRect.x + 24.0f,
            L.gridClipRect.y + 10.0f,
            L.gridClipRect.w - 48.0f,
            L.gridClipRect.h - 20.0f
        };
        ctx.fillRoundedRect(emptyBox, 18.0f, p.surfaceContainerLow);
        ctx.strokeRoundedRect(emptyBox.inset(0.5f), 17.5f, 1.0f, p.outlineVariant.mulAlpha(0.3f));

        ctx.drawIconGlyph(icons::Apps,
                          { emptyBox.centerX() - 20.0f, emptyBox.y + 18.0f, 40.0f, 34.0f },
                          24.0f, p.onSurfaceVariant.mulAlpha(0.65f));
        std::wstring msg = (desktopFilter_ >= 0)
            ? L"No windows on " + desktopLabel(desktopFilter_, state)
            : L"No open application windows";
        ctx.drawText(msg, { emptyBox.x + 16.0f, emptyBox.y + 52.0f, emptyBox.w - 32.0f, 22.0f },
                     13.0f, FontWeight::SemiBold, p.onSurface,
                     HAlign::Center, VAlign::Center, FontFamily::Sans, true, false);
        if (desktopFilter_ >= 0 && desktopFilter_ != state.ws.current) {
            ctx.drawText(L"Press Enter to switch to this desktop",
                         { emptyBox.x + 16.0f, emptyBox.y + 74.0f, emptyBox.w - 32.0f, 18.0f },
                         11.0f, FontWeight::Regular, p.primary,
                         HAlign::Center, VAlign::Center, FontFamily::Sans, true, false);
        }
    } else {
        // Draw idle card bases first
        for (size_t i = 0; i < filtered.size(); ++i) {
            Rect cardR = cardScreenRect(L, static_cast<int>(i));
            if (cardR.bottom() < L.gridClipRect.top() - 8.0f ||
                cardR.top() > L.gridClipRect.bottom() + 8.0f) {
                continue;
            }
            float hov = (i < cardHoverAnims_.size()) ? cardHoverAnims_[i] : 0.0f;
            Color cardBg = Color::lerp(p.surfaceContainer, p.surfaceContainerHigh, hov);
            ctx.fillRoundedRect(cardR, 18.0f, cardBg);
            ctx.strokeRoundedRect(cardR.inset(0.5f), 17.5f, 1.0f,
                                  p.outlineVariant.mulAlpha(0.28f + 0.16f * hov));
        }

        // Gliding selection highlight underneath card content
        if (selAlpha_ > 0.02f) {
            Rect glideR = {
                L.gridClipRect.x + selX_,
                L.gridClipRect.y + selY_ - scrollY_,
                selW_,
                selH_
            };
            ctx.fillRoundedRect(glideR.expanded(2.0f), 20.0f, p.primary.mulAlpha(0.14f * selAlpha_));
            ctx.fillRoundedRect(glideR, 18.0f, p.primaryContainer.mulAlpha(0.92f * selAlpha_));
            ctx.strokeRoundedRect(glideR.inset(1.0f), 17.0f, 2.0f, p.primary.mulAlpha(selAlpha_));
        }

        // Card contents (hero icon preview, badges, close button, app name + title)
        for (size_t i = 0; i < filtered.size(); ++i) {
            Rect cardR = cardScreenRect(L, static_cast<int>(i));
            if (cardR.bottom() < L.gridClipRect.top() - 8.0f ||
                cardR.top() > L.gridClipRect.bottom() + 8.0f) {
                continue;
            }
            const WindowItem& w = *filtered[i].item;
            const bool isSel = (static_cast<int>(i) == selectedIdx_);
            const float hov = (i < cardHoverAnims_.size()) ? cardHoverAnims_[i] : 0.0f;
            const float closeHov = (i < closeHoverAnims_.size()) ? closeHoverAnims_[i] : 0.0f;

            // Hero preview area
            Rect hero = { cardR.x + 8.0f, cardR.y + 8.0f, cardR.w - 16.0f, 76.0f };
            Color heroBg = isSel
                ? (w.active ? p.primary.mulAlpha(0.18f) : p.surfaceContainerLowest.mulAlpha(0.40f))
                : (w.active ? p.primary.mulAlpha(0.11f) : p.surfaceContainerHigh.mulAlpha(0.75f));
            ctx.fillRoundedRect(hero, 13.0f, heroBg);

            // Large centered app icon (or crisp monogram fallback)
            Rect iconR = { hero.centerX() - 22.0f, hero.centerY() - 22.0f, 44.0f, 44.0f };
            if (w.iconHandle) {
                ctx.drawHIcon(w.iconHandle, iconR, w.minimized ? 0.68f : 1.0f);
            } else {
                ctx.fillCircle(hero.centerX(), hero.centerY(), 20.0f,
                               isSel ? p.primary.mulAlpha(0.26f) : p.surfaceContainerHighest);
                ctx.drawText(fallbackMonogram(w), iconR, 18.0f, FontWeight::Bold,
                             isSel ? p.onPrimaryContainer : p.onSurfaceVariant,
                             HAlign::Center, VAlign::Center, FontFamily::Sans, false, false);
            }

            // Desktop badge chip (top-right inside hero)
            wchar_t deskBuf[16]{};
            std::swprintf(deskBuf, 16, L"D%d", w.desktopIndex + 1);
            Rect deskBadge = { hero.right() - 28.0f, hero.y + 6.0f, 22.0f, 16.0f };
            Color deskBg = w.isCurrentDesktop
                ? p.primary.mulAlpha(isSel ? 0.34f : 0.22f)
                : p.surfaceContainerHighest.mulAlpha(0.92f);
            Color deskFg = w.isCurrentDesktop
                ? (isSel ? p.onPrimaryContainer : p.primary)
                : p.onSurfaceVariant;
            ctx.fillRoundedRect(deskBadge, 6.0f, deskBg);
            ctx.drawText(deskBuf, deskBadge, 9.0f, FontWeight::SemiBold, deskFg,
                         HAlign::Center, VAlign::Center, FontFamily::Sans, false, true);

            // Subtle minimized chip (bottom-left inside hero)
            if (w.minimized) {
                Rect minChip = { hero.x + 6.0f, hero.bottom() - 20.0f, 34.0f, 14.0f };
                ctx.fillRoundedRect(minChip, 5.0f, p.surfaceContainerLowest.mulAlpha(0.75f));
                ctx.drawText(L"Min", minChip, 8.5f, FontWeight::Medium, p.onSurfaceVariant,
                             HAlign::Center, VAlign::Center, FontFamily::Sans, false, false);
            }

            // Hover / selected close '×' button (top-left)
            float showClose = std::max(hov, isSel ? 0.72f : 0.0f);
            if (showClose > 0.05f) {
                Rect cb = closeBtnRect(cardR);
                Color cbBg = Color::lerp(
                    p.surfaceContainerLowest.mulAlpha(0.72f * showClose),
                    p.error.withAlpha(0.92f),
                    closeHov);
                Color cbFg = Color::lerp(
                    p.onSurfaceVariant.mulAlpha(showClose),
                    p.onError,
                    closeHov);
                ctx.fillCircle(cb.centerX(), cb.centerY(), 10.5f, cbBg);
                ctx.drawIconGlyph(icons::Close, cb, 8.5f, cbFg);
            }

            // App name + truncated window title
            std::wstring appLabel = !w.appName.empty() ? w.appName : L"Application";
            std::wstring titleLabel = !w.title.empty() ? w.title : appLabel;
            float tx = cardR.x + 12.0f;
            float tw = cardR.w - 24.0f;
            ctx.drawText(appLabel, { tx, hero.bottom() + 6.0f, tw, 15.0f },
                         10.2f, FontWeight::SemiBold,
                         isSel ? p.onPrimaryContainer.mulAlpha(0.82f) : p.onSurfaceVariant,
                         HAlign::Left, VAlign::Center, FontFamily::Sans, true, false);
            ctx.drawText(titleLabel, { tx, hero.bottom() + 21.0f, tw, 20.0f },
                         12.0f, isSel ? FontWeight::SemiBold : FontWeight::Medium,
                         isSel ? p.onPrimaryContainer : p.onSurface,
                         HAlign::Left, VAlign::Center, FontFamily::Sans, true, false);
        }

        // Thin scrollbar when overflowing > 3 rows
        if (L.maxScroll > 1.0f) {
            float barX = L.gridClipRect.right() + 5.0f;
            float barH = L.gridClipRect.h;
            float thumbH = std::max(28.0f, barH * (barH / L.contentH));
            float frac = clamp01(scrollY_ / L.maxScroll);
            float thumbY = L.gridClipRect.y + frac * (barH - thumbH);
            ctx.fillRoundedRect({ barX, L.gridClipRect.y, 4.0f, barH }, 2.0f,
                                p.surfaceContainerHighest.mulAlpha(0.35f));
            ctx.fillRoundedRect({ barX, thumbY, 4.0f, thumbH }, 2.0f, p.primary.mulAlpha(0.65f));
        }
    }

    ctx.popClipRect();

    // ========================================================================
    // Bottom Micro-Hint Bar
    // ========================================================================
    float divY = L.gridClipRect.bottom() + kHintGap * 0.5f;
    ctx.fillLine({ L.panelRect.x + kPadX, divY },
                 { L.panelRect.right() - kPadX, divY },
                 1.0f, p.outlineVariant.mulAlpha(0.28f), false);

    Rect hintR = {
        L.panelRect.x + kPadX,
        divY + 4.0f,
        L.panelRect.w - kPadX * 2.0f,
        kHintBarH - 2.0f
    };
    ctx.drawText(
        L"Tab next  \u00b7  Shift+Tab prev  \u00b7  \u2190\u2192\u2191\u2193 move  \u00b7  0\u20139 desktop  \u00b7  W close  \u00b7  Enter / release Alt switch  \u00b7  Esc cancel",
        hintR, 10.5f, FontWeight::Regular, p.onSurfaceVariant.mulAlpha(0.82f),
        HAlign::Center, VAlign::Center, FontFamily::Sans, true, false);

    if (useOpenTransform) {
        ctx.popTransform();
        ctx.popOpacity();
    }
}

bool AltTabModule::onMouseMove(float x, float y, const AppState& state) {
    auto filtered = buildFiltered(state);
    LayoutInfo L = computeLayout(state, filtered);
    bool changed = false;

    int nextTab = -1;
    for (size_t i = 0; i < L.tabs.size(); ++i) {
        if (L.tabs[i].rect.contains(x, y)) {
            nextTab = static_cast<int>(i);
            break;
        }
    }
    if (nextTab != hoverTabIdx_) {
        hoverTabIdx_ = nextTab;
        changed = true;
    }

    bool nextAdd = L.addDesktopBtn.contains(x, y);
    if (nextAdd != hoverAddBtn_) {
        hoverAddBtn_ = nextAdd;
        changed = true;
    }

    int nextCard = -1;
    int nextClose = -1;
    if (L.gridClipRect.contains(x, y)) {
        for (size_t i = 0; i < filtered.size(); ++i) {
            Rect cr = cardScreenRect(L, static_cast<int>(i));
            if (cr.contains(x, y)) {
                nextCard = static_cast<int>(i);
                Rect cb = closeBtnRect(cr);
                if (cb.contains(x, y)) {
                    nextClose = static_cast<int>(i);
                }
                break;
            }
        }
    }

    if (nextCard != hoverCardIdx_) {
        hoverCardIdx_ = nextCard;
        if (nextCard >= 0) {
            selectedIdx_ = nextCard;
            selectedHwnd_ = filtered[static_cast<size_t>(nextCard)].item->hwnd;
        }
        changed = true;
    }
    if (nextClose != hoverCloseIdx_) {
        hoverCloseIdx_ = nextClose;
        changed = true;
    }
    return changed;
}

void AltTabModule::onMouseLeave() {
    hoverCardIdx_ = -1;
    hoverCloseIdx_ = -1;
    hoverTabIdx_ = -1;
    hoverAddBtn_ = false;
}

bool AltTabModule::onMouseDown(float x, float y, int button, const AppState& state) {
    auto filtered = buildFiltered(state);
    LayoutInfo L = computeLayout(state, filtered);

    // '+' Create Virtual Desktop
    if (button == 0 && L.addDesktopBtn.contains(x, y)) {
        state.emit(Action::simple(ActionKind::CreateDesktop));
        return true;
    }

    // Desktop strip tabs
    for (size_t i = 0; i < L.tabs.size(); ++i) {
        const auto& tr = L.tabs[i];
        if (tr.rect.contains(x, y)) {
            if (button == 2 && tr.filter >= 0) {
                // Middle-click switches actual Windows desktop immediately
                state.emit(Action::switchWorkspace(tr.filter));
                state.emit(Action::closeDrawer());
                return true;
            }
            if (button == 0) {
                bool isDouble = (tr.filter >= 0 && tr.filter == lastClickTabFilter_ &&
                                 state.nowMs >= lastClickTabMs_ &&
                                 (state.nowMs - lastClickTabMs_) <= 380);
                lastClickTabFilter_ = tr.filter;
                lastClickTabMs_ = state.nowMs;
                if (isDouble) {
                    state.emit(Action::switchWorkspace(tr.filter));
                    state.emit(Action::closeDrawer());
                } else {
                    setDesktopFilter(tr.filter, state);
                }
                return true;
            }
            return false;
        }
    }

    // Window cards
    if (L.gridClipRect.contains(x, y)) {
        for (size_t i = 0; i < filtered.size(); ++i) {
            Rect cr = cardScreenRect(L, static_cast<int>(i));
            if (!cr.contains(x, y)) continue;

            if (button == 2) {
                // Middle-click card closes window
                state.emit(Action::closeWindow(filtered[i].item->hwnd));
                return true;
            }
            if (button == 0) {
                Rect cb = closeBtnRect(cr);
                if (cb.contains(x, y)) {
                    state.emit(Action::closeWindow(filtered[i].item->hwnd));
                    return true;
                }
                selectedIdx_ = static_cast<int>(i);
                selectedHwnd_ = filtered[i].item->hwnd;
                state.emit(Action::switchToWindow(filtered[i].item->hwnd, filtered[i].stateIndex));
                state.emit(Action::closeDrawer());
                return true;
            }
        }
    }

    return false;
}

bool AltTabModule::onMouseWheel(float x, float y, float delta, const AppState& state) {
    (void)x; (void)y;
    auto filtered = buildFiltered(state);
    LayoutInfo L = computeLayout(state, filtered);
    if (L.maxScroll <= 0.5f) {
        // When grid doesn't scroll, wheel cycles selection smoothly!
        stepSelection(delta > 0.0f ? -1 : 1, state);
        return true;
    }
    scrollTarget_ = clampf(scrollTarget_ - delta * 64.0f, 0.0f, L.maxScroll);
    return true;
}

bool AltTabModule::onKeyDown(UINT vk, bool ctrl, bool shift, bool alt, const AppState& state) {
    (void)ctrl; (void)alt;
    switch (vk) {
        case VK_TAB:
            stepSelection(shift ? -1 : 1, state);
            return true;
        case VK_RIGHT:
            moveGridSelection(1, 0, state);
            return true;
        case VK_LEFT:
            moveGridSelection(-1, 0, state);
            return true;
        case VK_DOWN:
            moveGridSelection(0, 1, state);
            return true;
        case VK_UP:
            moveGridSelection(0, -1, state);
            return true;
        case VK_RETURN:
        case VK_SPACE:
            commitSelection(state);
            return true;
        case VK_ESCAPE:
            state.emit(Action::closeDrawer());
            return true;
        case 'W':
        case VK_DELETE:
            closeSelectedWindow(state);
            return true;
        case '0':
        case VK_NUMPAD0:
            setDesktopFilter(-1, state);
            return true;
        default:
            if (vk >= '1' && vk <= '9') {
                int deskIdx = static_cast<int>(vk - '1');
                if (deskIdx < std::max(1, state.ws.count)) {
                    setDesktopFilter(deskIdx, state);
                }
                return true;
            }
            if (vk >= VK_NUMPAD1 && vk <= VK_NUMPAD9) {
                int deskIdx = static_cast<int>(vk - VK_NUMPAD1);
                if (deskIdx < std::max(1, state.ws.count)) {
                    setDesktopFilter(deskIdx, state);
                }
                return true;
            }
            return false;
    }
}

} // namespace winlite
