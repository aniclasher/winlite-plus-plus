#include "launcher.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwctype>

namespace winlite {

namespace {

inline float clampf(float v, float lo, float hi) noexcept {
    return v < lo ? lo : (v > hi ? hi : v);
}

inline float clamp01(float v) noexcept {
    return clampf(v, 0.0f, 1.0f);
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
    if (std::fabs(cubicBezierCoord(u, x1, x2) - t) > 1e-3f) {
        float lo = 0.0f, hi = 1.0f;
        u = t;
        for (int i = 0; i < 12; ++i) {
            if (cubicBezierCoord(u, x1, x2) < t) lo = u;
            else hi = u;
            u = 0.5f * (lo + hi);
        }
    }
    return cubicBezierCoord(u, y1, y2);
}

float evalLocalCurve(AnimCurve c, float t) noexcept {
    switch (c) {
        case AnimCurve::ExpressiveFastSpatial:    return solveCubicBezier(t, 0.42f, 1.67f, 0.21f, 0.90f);
        case AnimCurve::ExpressiveDefaultSpatial: return solveCubicBezier(t, 0.38f, 1.21f, 0.22f, 1.00f);
        case AnimCurve::ExpressiveSlowSpatial:    return solveCubicBezier(t, 0.39f, 1.29f, 0.35f, 0.98f);
        case AnimCurve::ExpressiveFastEffects:    return solveCubicBezier(t, 0.31f, 0.94f, 0.34f, 1.00f);
        case AnimCurve::ExpressiveDefaultEffects: return solveCubicBezier(t, 0.34f, 0.80f, 0.34f, 1.00f);
        case AnimCurve::ExpressiveSlowEffects:    return solveCubicBezier(t, 0.34f, 0.88f, 0.34f, 1.00f);
        case AnimCurve::Linear:
        default:                                  return clamp01(t);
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

// Square off bottom edge so drawer melts cleanly into bottom screen frame border
void fillBottomAttachedDrawer(RenderCtx& ctx, const Rect& r, float topRadius, const Color& col) {
    const float rad = std::min({ topRadius, r.w * 0.5f, r.h * 0.5f });
    ctx.fillRoundedRect(r, rad, col);
    ctx.fillRect({ r.x, r.bottom() - rad, r.w, rad }, col);
}

// Simple fuzzy subsequence matcher for fallback when no SearchFilterFn is wired
int fuzzyMatch(const std::wstring& query, const std::wstring& text, std::vector<int>& outIndices) {
    outIndices.clear();
    if (query.empty()) return 1;

    size_t qi = 0;
    int score = 0;
    int consecutive = 0;

    for (size_t ti = 0; ti < text.size() && qi < query.size(); ++ti) {
        const wchar_t qc = static_cast<wchar_t>(std::towlower(query[qi]));
        const wchar_t tc = static_cast<wchar_t>(std::towlower(text[ti]));
        if (qc == tc) {
            outIndices.push_back(static_cast<int>(ti));
            score += 10 + consecutive * 6;
            if (ti == 0 || text[ti - 1] == L' ' || text[ti - 1] == L'-' || text[ti - 1] == L'_') {
                score += 12; // Word boundary bonus
            }
            ++consecutive;
            ++qi;
        } else {
            consecutive = 0;
        }
    }

    if (qi < query.size()) {
        outIndices.clear();
        return -1;
    }
    // Prefer shorter tight matches
    score -= static_cast<int>(text.size() - query.size()) / 2;
    return std::max(1, score);
}

bool isIndexMatched(int idx, const std::vector<int>& indices) noexcept {
    return std::binary_search(indices.begin(), indices.end(), idx);
}

std::wstring toLowerTrimmed(const std::wstring& s) {
    size_t start = 0;
    while (start < s.size() && std::iswspace(s[start])) ++start;
    size_t end = s.size();
    while (end > start && std::iswspace(s[end - 1])) --end;
    std::wstring out;
    out.reserve(end - start);
    for (size_t i = start; i < end; ++i) {
        out.push_back(static_cast<wchar_t>(std::towlower(s[i])));
    }
    return out;
}

std::vector<AppEntry> buildKeysCheatsheet() {
    struct KeyHint {
        const wchar_t* title;
        const wchar_t* desc;
        const wchar_t* chord;
        const wchar_t* actionCmd; // empty = info only
    };
    static constexpr KeyHint kHints[] = {
        { L"Launcher",               L"Search apps, >commands, =math",        L"Win+S / Win",      L"__drawer_launcher" },
        { L"Control Center",         L"Quick toggles, volume & brightness",   L"Win+A",            L"__drawer_cc" },
        { L"Notifications",          L"Notification center & DND toggle",     L"Win+N",            L"__drawer_notifications" },
        { L"Session / Power Menu",   L"Lock, sleep, sign out, restart",       L"Win+X",            L"__drawer_session" },
        { L"Dock Apps",              L"Open or focus pinned dock app",        L"Win+1..9",         L"" },
        { L"Dashboard",              L"Media, status, calendar & gauges",     L"Win+Shift+D",      L"__drawer_dashboard" },
        { L"Desktop Switcher",       L"All-desktop Alt+Tab (Ctrl sticky)",    L"Alt+Tab",          L"" },
        { L"Native Window Snap",     L"Snap focused window left/right/max",   L"Win+Arrow",        L"" },
        { L"Hide / Show Shell",      L"Toggle full shell visibility",       L"Alt+Shift+S",      L"" },
        { L"Exit Shell",             L"Cleanly quit and restore taskbar",   L"Alt+Shift+Q",      L"exit" },
    };
    std::vector<AppEntry> out;
    out.reserve(sizeof(kHints) / sizeof(kHints[0]));
    for (const auto& k : kHints) {
        AppEntry e;
        e.name = k.title;
        e.args = k.desc;
        e.category = k.chord;
        e.path = k.actionCmd[0] ? k.actionCmd : L"__keys_noop";
        e.isCommand = true;
        e.matchScore = 100;
        out.push_back(std::move(e));
    }
    return out;
}

} // namespace

void LauncherModule::LocalTween::to(float t, AnimCurve c, float animScale) noexcept {
    if (std::fabs(t - target) < 0.05f && c != AnimCurve::ExpressiveFastEffects &&
        c != AnimCurve::ExpressiveDefaultEffects && c != AnimCurve::ExpressiveSlowEffects) {
        return;
    }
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

bool LauncherModule::LocalTween::step(float dt) noexcept {
    if (!active) return false;
    elapsed += std::max(0.0f, dt);
    if (elapsed >= duration) {
        current = target;
        active = false;
        return false;
    }
    const float e = evalLocalCurve(curve, clamp01(elapsed / duration));
    current = from + (target - from) * e;
    return true;
}

LauncherModule::LauncherModule() {
    computeLayout(lay_);
    revealSpring_.snap(0.0f);
    opacityT_ = opacity_ = 0.0f;
    scrollT_.snap(0.0f);
    selYT_.snap(0.0f);
    selAlphaT_.snap(0.0f);
}

bool LauncherModule::isVisibleOrAnimating() const noexcept {
    return isOpen_ || revealSpring_.isActive() || revealSpring_.value() > 0.004f || opacity_ > 0.004f;
}

Rect LauncherModule::getBounds(const AppState& state) const {
    const float bt = effBorder(state);
    const float w = std::min(kWidth, std::max(360.0f, state.monitorW - 120.0f));
    const float x = (state.monitorW - w) * 0.5f;
    const float y = state.monitorH - bt - kHeight;
    return { x, y, w, kHeight };
}

void LauncherModule::computeLayout(LauncherLayout& out) const {
    out = LauncherLayout{};
    out.root = { 0.0f, 0.0f, kWidth, kHeight };

    const float padX = 14.0f;
    out.searchBox = { padX, 14.0f, kWidth - padX * 2.0f, 46.0f };
    out.clearBtn = { out.searchBox.right() - 36.0f, out.searchBox.centerY() - 13.0f, 26.0f, 26.0f };
    out.footer = { padX, kHeight - 28.0f, kWidth - padX * 2.0f, 20.0f };

    // Exact 7-row viewport (7 * 46 = 322px) so no partial row ever peeks above the footer
    const float listTop = out.searchBox.bottom() + 8.0f; // 68
    const float listH = kRowH * 7.0f;                    // 322 -> bottom 390
    out.listViewport = { padX, listTop, kWidth - padX * 2.0f, listH };
}

std::vector<AppEntry> LauncherModule::fallbackFilter(const std::wstring& q, const AppState& state) const {
    std::vector<AppEntry> out;

    // Minimal built-in command hints if user types '>' with no external filter wired
    if (!q.empty() && q[0] == L'>') {
        static constexpr const wchar_t* kCmds[][2] = {
            { L"dark",     L"Switch to dark mode" },
            { L"light",    L"Switch to light mode" },
            { L"wall",     L"Reload wallpaper palette" },
            { L"taskbar",  L"Toggle Windows taskbar" },
            { L"border",   L"Toggle screen frame border" },
            { L"weather",  L"Refresh weather (requires showWeather: true)" },
            { L"lock",     L"Lock workstation" },
            { L"sleep",    L"Sleep computer" },
            { L"restart",  L"Restart computer" },
            { L"shutdown", L"Shut down computer" },
            { L"settings", L"Open Windows Settings" },
            { L"startup",  L"Toggle launch on Windows startup" },
            { L"keys",     L"Show keyboard shortcuts cheatsheet" },
            { L"exit",     L"Exit Shell" },
        };
        const std::wstring sub = q.substr(1);
        for (const auto& cmd : kCmds) {
            std::vector<int> idx;
            const int score = fuzzyMatch(sub, cmd[0], idx);
            if (score > 0) {
                AppEntry e;
                e.name = cmd[0];
                e.path = cmd[0];
                e.args = cmd[1];
                e.category = L"Command";
                e.isCommand = true;
                e.matchScore = score;
                e.matchIndices = std::move(idx);
                out.push_back(std::move(e));
            }
        }
        std::sort(out.begin(), out.end(), [](const AppEntry& a, const AppEntry& b) {
            return a.matchScore > b.matchScore;
        });
        return out;
    }

    for (const auto& src : state.apps) {
        if (q.empty()) {
            AppEntry copy = src;
            copy.matchIndices.clear();
            copy.matchScore = copy.launchCount * 10;
            out.push_back(std::move(copy));
        } else {
            std::vector<int> idx;
            const int score = fuzzyMatch(q, src.name, idx);
            if (score > 0) {
                AppEntry copy = src;
                copy.matchScore = score + copy.launchCount * 8;
                copy.matchIndices = std::move(idx);
                out.push_back(std::move(copy));
            }
        }
    }

    std::sort(out.begin(), out.end(), [](const AppEntry& a, const AppEntry& b) {
        if (a.matchScore != b.matchScore) return a.matchScore > b.matchScore;
        return a.name < b.name;
    });
    return out;
}

void LauncherModule::refreshResults(const AppState& state, bool resetSelection) {
    lastAppsCount_ = state.apps.size();

    const std::wstring qLower = toLowerTrimmed(query_);
    const bool isKeysQuery = (qLower.rfind(L">keys", 0) == 0);
    if (isKeysQuery && state.config.launcherShowCommands) {
        results_ = buildKeysCheatsheet();
        // Optional sub-filter after ">keys "
        if (qLower.size() > 5) {
            const std::wstring sub = toLowerTrimmed(qLower.substr(5));
            if (!sub.empty()) {
                std::vector<AppEntry> filtered;
                for (auto& entry : results_) {
                    std::vector<int> idx;
                    if (fuzzyMatch(sub, entry.name, idx) > 0 ||
                        toLowerTrimmed(entry.args).find(sub) != std::wstring::npos ||
                        toLowerTrimmed(entry.category).find(sub) != std::wstring::npos) {
                        entry.matchIndices = std::move(idx);
                        filtered.push_back(std::move(entry));
                    }
                }
                results_ = std::move(filtered);
            }
        }
    } else {
        if (searchFilter_) {
            results_ = searchFilter_(query_);
        } else {
            results_ = fallbackFilter(query_, state);
        }

        // Respect launcherShowMath / launcherShowCommands config options
        if (!state.config.launcherShowMath || !state.config.launcherShowCommands) {
            results_.erase(
                std::remove_if(results_.begin(), results_.end(), [&](const AppEntry& e) {
                    if (!state.config.launcherShowMath && e.isMath) return true;
                    if (!state.config.launcherShowCommands && e.isCommand) return true;
                    return false;
                }),
                results_.end());
        }

        // Always inject built-in ">keys" command when query is ">" or matches "keys"
        if (state.config.launcherShowCommands && !qLower.empty() && qLower[0] == L'>') {
            const std::wstring sub = qLower.substr(1);
            bool hasKeys = false;
            for (const auto& r : results_) {
                if (r.isCommand && (r.path == L"keys" || r.name == L"keys")) {
                    hasKeys = true;
                    break;
                }
            }
            if (!hasKeys) {
                std::vector<int> idx;
                const int score = sub.empty() ? 5 : fuzzyMatch(sub, L"keys", idx);
                if (score > 0) {
                    AppEntry e;
                    e.name = L"keys";
                    e.path = L"keys";
                    e.args = L"Show keyboard shortcuts cheatsheet";
                    e.category = L"Help";
                    e.isCommand = true;
                    e.matchScore = score + 20;
                    e.matchIndices = std::move(idx);
                    if (sub.empty()) {
                        results_.push_back(std::move(e));
                    } else {
                        results_.insert(results_.begin(), std::move(e));
                    }
                }
            }
        }

        const bool isBrowsingAll = qLower.empty() || qLower == L">";
        if (!isBrowsingAll) {
            const size_t maxResults = static_cast<size_t>(std::clamp(state.config.launcherMaxResults, 4, 32));
            if (results_.size() > maxResults) {
                results_.resize(maxResults);
            }
        }
    }

    if (resetSelection || results_.empty()) {
        selectedIdx_ = 0;
        scrollTarget_ = 0.0f;
        scrollT_.snap(0.0f);
        selYT_.snap(0.0f);
    } else {
        selectedIdx_ = std::max(0, std::min(static_cast<int>(results_.size()) - 1, selectedIdx_));
    }

    const float scale = state.config.animScale;
    selAlphaT_.to(results_.empty() ? 0.0f : 1.0f, AnimCurve::ExpressiveFastEffects, scale);
    ensureSelectionVisible(scale);
}

void LauncherModule::ensureSelectionVisible(float animScale) {
    if (results_.empty()) {
        scrollTarget_ = 0.0f;
        scrollT_.to(0.0f, AnimCurve::ExpressiveFastEffects, animScale);
        return;
    }

    const float totalH = static_cast<float>(results_.size()) * kRowH;
    const float viewH = lay_.listViewport.h;
    const float maxScroll = std::max(0.0f, totalH - viewH);

    const float rowTop = static_cast<float>(selectedIdx_) * kRowH;
    const float rowBot = rowTop + kRowH;

    if (rowTop < scrollTarget_) {
        scrollTarget_ = rowTop;
    } else if (rowBot > scrollTarget_ + viewH) {
        scrollTarget_ = rowBot - viewH;
    }
    scrollTarget_ = clampf(scrollTarget_, 0.0f, maxScroll);

    scrollT_.to(scrollTarget_, AnimCurve::ExpressiveFastEffects, animScale);
    selYT_.to(static_cast<float>(selectedIdx_) * kRowH, AnimCurve::ExpressiveFastSpatial, animScale);
}

void LauncherModule::executeSelected(const AppState& state) {
    if (selectedIdx_ < 0 || selectedIdx_ >= static_cast<int>(results_.size())) return;
    const AppEntry& e = results_[selectedIdx_];

    if (e.isMath) {
        Action a;
        a.kind = ActionKind::CopyToClipboard;
        a.strVal = !e.args.empty() ? e.args : (!e.path.empty() ? e.path : e.name);
        state.emit(a);
        state.emit(Action::pushToast(L"Copied result", a.strVal, ToastKind::Success));
    } else if (e.isCommand) {
        if (e.path == L"keys") {
            query_ = L">keys";
            caretTimer_ = 0.0f;
            caretVisible_ = true;
            refreshResults(state, true);
            state.animTick();
            state.redraw();
            return;
        }
        if (e.path == L"__keys_noop") {
            return;
        }
        if (e.path == L"__drawer_launcher") {
            return;
        }
        if (e.path == L"__drawer_dashboard") {
            state.emit(Action::openDrawer(DrawerId::Dashboard));
            return;
        }
        if (e.path == L"__drawer_cc") {
            state.emit(Action::openDrawer(DrawerId::ControlCenter));
            return;
        }
        if (e.path == L"__drawer_notifications") {
            state.emit(Action::openDrawer(DrawerId::Notifications));
            return;
        }
        if (e.path == L"__drawer_session") {
            state.emit(Action::openDrawer(DrawerId::Session));
            return;
        }
        if (e.path == L"__focus_bar_0") {
            state.emit(Action::closeDrawer());
            Action a; a.kind = ActionKind::FocusBar; a.intVal = 0;
            state.emit(a);
            return;
        }
        if (e.path == L"__focus_bar_4") {
            state.emit(Action::closeDrawer());
            Action a; a.kind = ActionKind::FocusBar; a.intVal = 4;
            state.emit(a);
            return;
        }
        state.emit(Action::runCommand(!e.path.empty() ? e.path : e.name));
    } else {
        state.emit(Action::launchApp(e.path, e.args));
    }

    state.emit(Action::closeDrawer());
}

void LauncherModule::layout(const AppState& state) {
    (void)state;
    computeLayout(lay_);
}

void LauncherModule::onOpen(const AppState& state) {
    isOpen_ = true;
    searchFocused_ = true;
    query_.clear();
    caretTimer_ = 0.0f;
    caretVisible_ = true;
    hoverIdx_ = -1;
    ctxMenuOpen_ = false;
    ctxTargetIdx_ = -1;
    ctxMenuT_.snap(0.0f);
    computeLayout(lay_);
    refreshResults(state, true);

    const float scale = state.config.animScale;
    revealSpring_.setParams(210.0f, 27.0f);
    if (scale <= 0.05f) {
        revealSpring_.snap(1.0f);
        opacityT_ = opacity_ = 1.0f;
    } else {
        revealSpring_.setTarget(1.0f);
    }
    selAlphaT_.snap(results_.empty() ? 0.0f : 1.0f);
    state.animTick();
    state.redraw();
}

void LauncherModule::reopenFromClose(const AppState& state) {
    isOpen_ = true;
    searchFocused_ = true;
    const float scale = state.config.animScale;
    revealSpring_.setParams(210.0f, 27.0f);
    if (scale <= 0.05f) {
        revealSpring_.snap(1.0f);
        opacityT_ = opacity_ = 1.0f;
    } else {
        revealSpring_.setTarget(1.0f);
    }
    state.animTick();
    state.redraw();
}

void LauncherModule::refreshIfOpen(const AppState& state) {
    if (!isOpen_) return;
    if (ctxMenuOpen_) {
        closeContextMenu(state.config.animScale);
    }
    refreshResults(state, false);
}

void LauncherModule::onClose() {
    isOpen_ = false;
    query_.clear();
    hoverIdx_ = -1;
    ctxMenuOpen_ = false;
    ctxTargetIdx_ = -1;
    ctxMenuT_.snap(0.0f);
    caretVisible_ = false;
    revealSpring_.setParams(260.0f, 31.0f);
    revealSpring_.setTarget(0.0f);
}

int LauncherModule::findDockIndex(const std::wstring& path, const AppState& state) const {
    const std::wstring pLow = toLowerTrimmed(path);
    if (pLow.empty()) return -1;
    for (int i = 0; i < static_cast<int>(state.dockItems.size()); ++i) {
        if (toLowerTrimmed(state.dockItems[i].path) == pLow) return i;
    }
    return -1;
}

void LauncherModule::openContextMenu(int rowIdx, float px, float py, const AppState& state) {
    if (rowIdx < 0 || rowIdx >= static_cast<int>(results_.size())) return;
    const AppEntry& e = results_[rowIdx];
    if (e.isCommand || e.isMath || e.path.empty()) return;

    ctxTargetIdx_ = rowIdx;
    selectedIdx_ = rowIdx;
    ctxSelIdx_ = 0;
    ctxMenuOpen_ = true;

    constexpr float kMenuW = 208.0f;
    constexpr float kMenuH = 172.0f; // 5 * 32 + 12 pad
    float mx = px + 6.0f;
    float my = py + 4.0f;
    if (mx + kMenuW > kWidth - 10.0f) mx = kWidth - 10.0f - kMenuW;
    if (mx < 10.0f) mx = 10.0f;
    // Flip upward cleanly when near the bottom of Launcher
    if (my + kMenuH > kHeight - 10.0f) my = py - kMenuH - 4.0f;
    if (my < 10.0f) my = 10.0f;
    ctxMenuRect_ = { mx, my, kMenuW, kMenuH };

    ctxMenuT_.to(1.0f, AnimCurve::ExpressiveFastSpatial, state.config.animScale);
    state.animTick();
    state.redraw();
}

void LauncherModule::closeContextMenu(float animScale) {
    if (!ctxMenuOpen_ && ctxMenuT_.target <= 0.001f) return;
    ctxMenuOpen_ = false;
    ctxMenuT_.to(0.0f, AnimCurve::ExpressiveFastEffects, animScale);
}

void LauncherModule::executeContextItem(int menuIdx, const AppState& state) {
    if (ctxTargetIdx_ < 0 || ctxTargetIdx_ >= static_cast<int>(results_.size())) {
        closeContextMenu(state.config.animScale);
        return;
    }
    const AppEntry e = results_[ctxTargetIdx_];
    closeContextMenu(state.config.animScale);

    switch (menuIdx) {
        case 0: // Open
            state.emit(Action::launchApp(e.path, e.args));
            state.emit(Action::closeDrawer());
            break;
        case 1: { // Run as administrator
            Action a;
            a.kind = ActionKind::LaunchAppElevated;
            a.strVal = e.path;
            a.strVal2 = e.args;
            state.emit(a);
            state.emit(Action::closeDrawer());
            break;
        }
        case 2: { // Pin / Unpin from Dock
            const int dockIdx = findDockIndex(e.path, state);
            if (dockIdx >= 0) {
                Action a;
                a.kind = ActionKind::UnpinFromDock;
                a.intVal = dockIdx;
                state.emit(a);
                state.emit(Action::pushToast(L"Unpinned from Dock", e.name, ToastKind::Info));
            } else {
                Action a;
                a.kind = ActionKind::PinToDock;
                a.strVal = e.path;
                a.strVal2 = e.name;
                state.emit(a);
                state.emit(Action::pushToast(L"Pinned to Dock", e.name, ToastKind::Success));
            }
            break;
        }
        case 3: { // Open file location
            Action a;
            a.kind = ActionKind::OpenFileLocation;
            a.strVal = e.path;
            state.emit(a);
            state.emit(Action::closeDrawer());
            break;
        }
        case 4: { // Copy path
            Action a;
            a.kind = ActionKind::CopyToClipboard;
            a.strVal = e.path;
            state.emit(a);
            state.emit(Action::pushToast(L"Copied path", e.name, ToastKind::Success));
            break;
        }
        default:
            break;
    }
    state.animTick();
    state.redraw();
}

bool LauncherModule::update(float dt, const AppState& state) {
    // Re-filter cleanly if background app indexer finishes populating state.apps while open
    if (isOpen_ && state.apps.size() != lastAppsCount_) {
        refreshResults(state, false);
    }

    dt = clampf(dt, 0.0005f, 0.05f);
    const float rawScale = state.config.animScale;
    const float scale = (rawScale > 0.05f) ? rawScale : 1.0f;

    bool animating = false;
    if (rawScale <= 0.05f) {
        revealSpring_.snap(isOpen_ ? 1.0f : 0.0f);
        opacityT_ = opacity_ = isOpen_ ? 1.0f : 0.0f;
    } else {
        const float springDt = dt / clampf(rawScale, 0.25f, 3.0f);
        animating |= revealSpring_.update(springDt);
        if (!isOpen_ && !revealSpring_.isActive() && revealSpring_.value() <= 0.004f) {
            revealSpring_.snap(0.0f);
        }
        const float opDur = (isOpen_ ? 0.30f : 0.24f) * scale;
        const float opStep = dt / std::max(0.05f, opDur);
        const float opTarget = isOpen_ ? 1.0f : 0.0f;
        if (std::fabs(opacityT_ - opTarget) > 0.001f) {
            if (opacityT_ < opTarget) opacityT_ = std::min(opTarget, opacityT_ + opStep);
            else opacityT_ = std::max(opTarget, opacityT_ - opStep);
            animating = true;
        } else {
            opacityT_ = opTarget;
        }
        const float t = clamp01(opacityT_);
        opacity_ = t * t * (3.0f - 2.0f * t);
        if (isOpen_ && opacity_ >= 0.995f) opacity_ = 1.0f;
        else if (!isOpen_ && opacity_ <= 0.005f) opacity_ = 0.0f;
    }
    animating |= scrollT_.step(dt);
    animating |= selYT_.step(dt);
    animating |= selAlphaT_.step(dt);
    animating |= ctxMenuT_.step(dt);

    if (isOpen_ && searchFocused_) {
        caretTimer_ += std::max(0.0f, dt);
        if (caretTimer_ >= 0.53f) {
            caretTimer_ = std::fmod(caretTimer_, 0.53f);
            caretVisible_ = !caretVisible_;
        }
        animating = true; // Keep caret blinking ONLY while launcher is open & focused
    }

    return animating;
}

void LauncherModule::drawHighlightedText(RenderCtx& ctx, const std::wstring& text,
                                         const std::vector<int>& matchIndices,
                                         const Rect& r, float fontSize,
                                         const Color& baseCol, const Color& hiCol) const {
    if (text.empty()) return;
    if (matchIndices.empty()) {
        ctx.drawText(text, r, fontSize, FontWeight::Medium, baseCol,
                     HAlign::Left, VAlign::Center, FontFamily::Sans, true, false);
        return;
    }

    // Group contiguous matched / unmatched character runs
    float x = r.x;
    const float maxX = r.right();
    size_t i = 0;
    while (i < text.size() && x < maxX) {
        const bool isHi = isIndexMatched(static_cast<int>(i), matchIndices);
        size_t j = i + 1;
        while (j < text.size() && isIndexMatched(static_cast<int>(j), matchIndices) == isHi) {
            ++j;
        }
        const std::wstring run = text.substr(i, j - i);
        const FontWeight wt = isHi ? FontWeight::Bold : FontWeight::Medium;
        const Vec2 sz = ctx.measureText(run, fontSize, wt, FontFamily::Sans);
        const float drawW = std::min(maxX - x, sz.x + 2.0f);
        ctx.drawText(run, { x, r.y, drawW, r.h }, fontSize, wt,
                     isHi ? hiCol : baseCol,
                     HAlign::Left, VAlign::Center, FontFamily::Sans,
                     (x + sz.x >= maxX), false);
        x += sz.x;
        i = j;
    }
}

void LauncherModule::render(RenderCtx& ctx, const AppState& state) {
    if (!isVisibleOrAnimating()) return;
    const float effAlpha = (opacity_ >= 0.995f) ? 1.0f : clamp01(opacity_);
    if (effAlpha <= 0.005f) return;

    // Plush full-height slide up/down from below the bottom border (zero top-edge clip)
    const float eased = clampf(revealSpring_.value(), 0.0f, 1.0f);
    const Palette& p = state.palette;
    const float slideY = (1.0f - eased) * (kHeight + 10.0f);
    const float sx = (ctx.width() > 0.0f) ? (ctx.width() / kWidth) : 1.0f;

    ctx.pushOpacity(effAlpha);
    ctx.pushClipRect({ 0.0f, 0.0f, std::max(kWidth, ctx.width()), kHeight });
    if (std::fabs(sx - 1.0f) > 0.005f) {
        ctx.pushScale(sx, 1.0f, 0.0f, 0.0f);
    }
    ctx.pushTranslate(0.0f, slideY);

    // Drawer base surface (bottom edge flush with bottom border, top corners R=drawerCornerRadius)
    const float cornerR = clampf(state.config.drawerCornerRadius, 0.0f, 36.0f);
    const Color bg = p.surface.withAlpha(state.config.surfaceAlpha);
    // Bottom extension prevents any border gap during gentle overshoot
    ctx.fillRect({ 0.0f, kHeight - cornerR, kWidth, cornerR + 24.0f }, bg);
    fillBottomAttachedDrawer(ctx, lay_.root, cornerR, bg);
    ctx.strokeRoundedRect({ 0.5f, 0.5f, kWidth - 1.0f, kHeight + cornerR },
                          cornerR, 1.0f, p.outlineVariant.withAlpha(0.18f));

    // ------------------------------------------------------------------------
    // 1. Sleek Recessed Search Pill
    // ------------------------------------------------------------------------
    {
        const Rect& sb = lay_.searchBox;
        ctx.fillRoundedRect(sb, 16.0f, p.surfaceContainerLowest);
        ctx.strokeRoundedRect(sb, 16.0f, searchFocused_ ? 1.6f : 1.0f,
                              searchFocused_ ? p.primary.withAlpha(0.85f) : p.outlineVariant.withAlpha(0.35f));

        // Left mode icon (Search / Terminal for > / Calculator for =)
        const Rect iconR{ sb.x + 14.0f, sb.centerY() - 9.0f, 18.0f, 18.0f };
        if (!query_.empty() && query_[0] == L'>') {
            ctx.drawIconGlyph(icons::Terminal, iconR, 15.0f, p.tertiary);
        } else if (!query_.empty() && query_[0] == L'=') {
            ctx.drawIconGlyph(icons::Calculator, iconR, 15.0f, p.primary);
        } else {
            ctx.drawBrandIcon(BrandIcon::Search, iconR,
                              searchFocused_ ? p.primary : p.onSurfaceVariant);
        }

        // Right controls: count badge + clear button when non-empty
        float rightReserved = 14.0f;
        if (!query_.empty()) {
            ctx.fillCircle(lay_.clearBtn.centerX(), lay_.clearBtn.centerY(), 11.0f, p.surfaceContainerHigh);
            ctx.drawIconGlyph(icons::Close, lay_.clearBtn, 9.5f, p.onSurfaceVariant);
            rightReserved = 42.0f;
        }
        if (!results_.empty()) {
            wchar_t cntBuf[16];
            std::swprintf(cntBuf, 16, L"%zu", results_.size());
            const float badgeW = 28.0f;
            const float bx = sb.right() - rightReserved - badgeW;
            const Rect br{ bx, sb.centerY() - 10.0f, badgeW, 20.0f };
            ctx.fillRoundedRect(br, 10.0f, p.surfaceContainer);
            ctx.drawText(cntBuf, br, 10.0f, FontWeight::SemiBold, p.onSurfaceVariant,
                         HAlign::Center, VAlign::Center, FontFamily::Mono, false, true);
            rightReserved += badgeW + 8.0f;
        }

        // Query text or placeholder hint
        const Rect textR{ sb.x + 42.0f, sb.y + 4.0f, sb.w - 42.0f - rightReserved, sb.h - 8.0f };
        ctx.pushClipRect(textR);
        if (query_.empty()) {
            std::wstring placeholder = L"Search apps";
            if (state.config.launcherShowCommands) placeholder += L", >commands";
            if (state.config.launcherShowMath) placeholder += L", =math";
            ctx.drawText(placeholder, textR, 14.0f, FontWeight::Regular,
                         p.onSurfaceVariant.withAlpha(0.58f), HAlign::Left, VAlign::Center,
                         FontFamily::Sans, true, false);
            if (isOpen_ && searchFocused_ && caretVisible_) {
                ctx.fillRect({ textR.x, textR.centerY() - 9.0f, 1.8f, 18.0f }, p.primary);
            }
        } else {
            const Vec2 qSz = ctx.measureText(query_, 14.5f, FontWeight::Medium, FontFamily::Sans);
            const float scrollTextX = (qSz.x > textR.w - 4.0f) ? (textR.w - 4.0f - qSz.x) : 0.0f;
            ctx.drawText(query_, { textR.x + scrollTextX, textR.y, qSz.x + 8.0f, textR.h },
                         14.5f, FontWeight::Medium, p.onSurface,
                         HAlign::Left, VAlign::Center, FontFamily::Sans, false, false);
            if (isOpen_ && searchFocused_ && caretVisible_) {
                const float caretX = textR.x + scrollTextX + qSz.x + 1.5f;
                ctx.fillRect({ caretX, textR.centerY() - 9.0f, 1.8f, 18.0f }, p.primary);
            }
        }
        ctx.popClipRect();
    }

    // ------------------------------------------------------------------------
    // 2. Scrollable Results List + Gliding Selection Pill
    // ------------------------------------------------------------------------
    const Rect& vp = lay_.listViewport;
    std::wstring emptySub;
    if (state.config.launcherShowCommands && state.config.launcherShowMath) {
        emptySub = L"Try > for commands or = for math";
    } else if (state.config.launcherShowCommands) {
        emptySub = L"Try > for commands";
    } else if (state.config.launcherShowMath) {
        emptySub = L"Try = for math";
    }
    if (results_.empty()) {
        // Empty state
        const Rect iconR{ vp.centerX() - 20.0f, vp.centerY() - 36.0f, 40.0f, 40.0f };
        ctx.drawBrandIcon(BrandIcon::Search, iconR, p.onSurfaceVariant.withAlpha(0.28f));
        ctx.drawText(L"No matches found", { vp.x, vp.centerY() + 10.0f, vp.w, 22.0f },
                     14.0f, FontWeight::SemiBold, p.onSurfaceVariant,
                     HAlign::Center, VAlign::Center, FontFamily::Sans, false, false);
        if (!emptySub.empty()) {
            ctx.drawText(emptySub, { vp.x, vp.centerY() + 32.0f, vp.w, 18.0f },
                         11.5f, FontWeight::Regular, p.onSurfaceVariant.withAlpha(0.65f),
                         HAlign::Center, VAlign::Center, FontFamily::Sans, false, false);
        }
    } else {
        const float scrollY = scrollT_.current;
        const float totalH = static_cast<float>(results_.size()) * kRowH;
        const bool showScrollbar = (totalH > vp.h + 1.0f);
        const float rowW = showScrollbar ? (vp.w - 10.0f) : vp.w;

        ctx.pushClipRect(vp);

        // Gliding selection pill (behind row content)
        const float selAlpha = clamp01(selAlphaT_.current);
        if (selAlpha > 0.01f) {
            const float pillY = vp.y + selYT_.current - scrollY;
            const Rect selR{ vp.x, pillY + 2.0f, rowW, kRowH - 4.0f };
            ctx.fillRoundedRect(selR, 14.0f, p.primaryContainer.withAlpha(0.92f * selAlpha));
            ctx.strokeRoundedRect(selR, 14.0f, 1.0f, p.primary.withAlpha(0.28f * selAlpha));
            // Signature left accent bar
            ctx.fillRoundedRect({ selR.x + 3.0f, selR.centerY() - 9.0f, 3.0f, 18.0f },
                                1.5f, p.primary.withAlpha(selAlpha));
        }

        // Render visible rows only (fast at 100Hz!)
        const int firstVis = std::max(0, static_cast<int>(std::floor(scrollY / kRowH)) - 1);
        const int lastVis = std::min(static_cast<int>(results_.size()) - 1,
                                     static_cast<int>(std::ceil((scrollY + vp.h) / kRowH)) + 1);

        for (int i = firstVis; i <= lastVis; ++i) {
            const AppEntry& e = results_[i];
            const bool isSel = (i == selectedIdx_);
            const float ry = vp.y + static_cast<float>(i) * kRowH - scrollY;
            const Rect rowR{ vp.x, ry, rowW, kRowH };

            // Icon badge
            const Rect badgeR{ rowR.x + 12.0f, rowR.centerY() - 13.0f, 26.0f, 26.0f };
            if (e.isMath) {
                ctx.fillRoundedRect(badgeR, 8.0f, p.primary.withAlpha(isSel ? 0.28f : 0.16f));
                ctx.drawIconGlyph(icons::Calculator, badgeR, 13.0f, p.primary);
            } else if (e.isCommand) {
                ctx.fillRoundedRect(badgeR, 8.0f, p.tertiary.withAlpha(isSel ? 0.28f : 0.16f));
                ctx.drawIconGlyph(icons::Terminal, badgeR, 13.0f, p.tertiary);
            } else if (e.iconHandle != nullptr) {
                ctx.drawHIcon(e.iconHandle, badgeR.inset(1.0f), 1.0f);
            } else {
                ctx.fillRoundedRect(badgeR, 8.0f, p.surfaceContainerHigh);
                ctx.drawIconGlyph(icons::Apps, badgeR, 13.0f, p.onSurfaceVariant);
            }

            // Right-side category / shortcut chord / enter hint
            const std::wstring hint = e.isMath
                ? L"Copy"
                : (!e.category.empty() ? e.category : (e.isCommand ? L"Command" : L"App"));
            const bool isWideChord = (hint.size() > 9);
            const float baseW = isWideChord ? 124.0f : 78.0f;
            const float rightW = isSel ? (baseW + 18.0f) : baseW;
            const Rect hintR{ rowR.right() - 12.0f - rightW, rowR.y, rightW, rowR.h };
            const bool isKeysRow = (e.path == L"__keys_noop" || e.path.rfind(L"__drawer_", 0) == 0 ||
                                    e.path.rfind(L"__focus_bar_", 0) == 0);
            ctx.drawText(isSel && !isKeysRow ? (hint + L"  \u21B5") : hint, hintR,
                         10.5f, isKeysRow ? FontWeight::SemiBold : FontWeight::Medium,
                         isKeysRow
                             ? (isSel ? p.primary : p.onSurfaceVariant.withAlpha(0.90f))
                             : (isSel ? p.onPrimaryContainer.withAlpha(0.85f) : p.onSurfaceVariant.withAlpha(0.65f)),
                         HAlign::Right, VAlign::Center,
                         isKeysRow ? FontFamily::Mono : FontFamily::Sans, true, false);

            // Title (+ optional subtitle for commands/math)
            const float tx = badgeR.right() + 12.0f;
            const float tw = hintR.left() - 8.0f - tx;
            const Color baseCol = isSel ? p.onPrimaryContainer : p.onSurface;
            const Color hiCol = p.primary;

            const bool showSub = (e.isCommand || e.isMath) && !e.args.empty();
            if (showSub) {
                drawHighlightedText(ctx, e.name, e.matchIndices,
                                    { tx, rowR.y + 5.0f, tw, 18.0f }, 13.0f, baseCol, hiCol);
                ctx.drawText(e.args, { tx, rowR.y + 22.0f, tw, 16.0f },
                             10.5f, FontWeight::Regular,
                             isSel ? p.onPrimaryContainer.withAlpha(0.75f) : p.onSurfaceVariant.withAlpha(0.72f),
                             HAlign::Left, VAlign::Center, e.isMath ? FontFamily::Mono : FontFamily::Sans,
                             true, e.isMath);
            } else {
                drawHighlightedText(ctx, e.name, e.matchIndices,
                                    { tx, rowR.y, tw, rowR.h }, 13.5f, baseCol, hiCol);
            }
        }

        ctx.popClipRect();

        // Sleek thin scrollbar
        if (showScrollbar) {
            const float trackX = vp.right() - 4.0f;
            const Rect trackR{ trackX, vp.y + 4.0f, 4.0f, vp.h - 8.0f };
            ctx.fillRoundedRect(trackR, 2.0f, p.onSurfaceVariant.withAlpha(0.12f));

            const float ratio = clamp01(vp.h / totalH);
            const float thumbH = std::max(28.0f, trackR.h * ratio);
            const float maxScroll = std::max(1.0f, totalH - vp.h);
            const float thumbY = trackR.y + (trackR.h - thumbH) * clamp01(scrollY / maxScroll);
            ctx.fillRoundedRect({ trackX, thumbY, 4.0f, thumbH }, 2.0f, p.primary.withAlpha(0.55f));
        }
    }

    // ------------------------------------------------------------------------
    // 3. Footer Hint Bar
    // ------------------------------------------------------------------------
    ctx.fillRect({ lay_.footer.x, lay_.footer.top() - 4.0f, lay_.footer.w, 1.0f },
                 p.outlineVariant.withAlpha(0.14f));
    std::wstring footerText = L"\u2191\u2193 navigate   \u21B5 open   ctrl+p pin";
    if (state.config.launcherShowCommands) footerText += L"   > keys";
    if (state.config.launcherShowMath) footerText += L"   = math";
    footerText += L"   esc close";
    ctx.drawText(footerText,
                 lay_.footer, 10.5f, FontWeight::Medium, p.onSurfaceVariant.withAlpha(0.65f),
                 HAlign::Center, VAlign::Center, FontFamily::Sans, true, false);

    // ------------------------------------------------------------------------
    // 4. Right-click M3 Context Menu (rendered above list)
    // ------------------------------------------------------------------------
    renderContextMenu(ctx, state);

    ctx.popTransform();
    if (std::fabs(sx - 1.0f) > 0.005f) {
        ctx.popTransform();
    }
    ctx.popClipRect();
    ctx.popOpacity();
}

void LauncherModule::renderContextMenu(RenderCtx& ctx, const AppState& state) {
    const float t = ctxMenuT_.current;
    const float alpha = clamp01(t);
    if (alpha <= 0.01f || ctxTargetIdx_ < 0 || ctxTargetIdx_ >= static_cast<int>(results_.size())) return;

    const Palette& p = state.palette;
    const Rect& mr = ctxMenuRect_;
    const bool pinned = (findDockIndex(results_[ctxTargetIdx_].path, state) >= 0);

    const float sc = 0.94f + 0.06f * t;
    ctx.pushOpacity(alpha);
    ctx.pushScale(sc, sc, mr.x + 12.0f, mr.y + 12.0f);

    ctx.drawSoftShadow(mr, 14.0f, 8.0f, 0.30f * alpha);
    ctx.fillRoundedRect(mr, 14.0f, p.surfaceContainerHigh);
    ctx.strokeRoundedRect(mr, 14.0f, 1.0f, p.outlineVariant.withAlpha(0.32f));

    struct MenuItemDef {
        wchar_t glyph;
        const wchar_t* label;
        bool accent;
    };
    const MenuItemDef items[5] = {
        { icons::Apps,      L"Open",                 false },
        { icons::Shield,    L"Run as administrator", true  },
        { icons::Border,    pinned ? L"Unpin from Dock" : L"Pin to Dock", false },
        { L'\uE8B7',        L"Open file location",   false },
        { L'\uE8C8',        L"Copy path",            false },
    };

    const float itemH = 32.0f;
    for (int i = 0; i < 5; ++i) {
        const Rect ir{ mr.x + 6.0f, mr.y + 6.0f + static_cast<float>(i) * itemH, mr.w - 12.0f, itemH };
        const bool sel = (i == ctxSelIdx_);
        if (sel) {
            ctx.fillRoundedRect(ir, 9.0f, p.primaryContainer);
        }
        const Color fg = sel
            ? p.onPrimaryContainer
            : (items[i].accent ? p.primary : p.onSurface);
        const Color ig = sel ? p.primary : (items[i].accent ? p.primary : p.onSurfaceVariant);

        ctx.drawIconGlyph(items[i].glyph, { ir.x + 6.0f, ir.y, 24.0f, ir.h }, 12.5f, ig);
        ctx.drawText(items[i].label, { ir.x + 34.0f, ir.y, ir.w - 40.0f, ir.h },
                     12.0f, sel ? FontWeight::SemiBold : FontWeight::Medium, fg,
                     HAlign::Left, VAlign::Center, FontFamily::Sans, true, false);
    }

    ctx.popTransform();
    ctx.popOpacity();
}

bool LauncherModule::onMouseMove(float x, float y, const AppState& state) {
    if (ctxMenuOpen_) {
        if (ctxMenuRect_.contains(x, y)) {
            const int idx = std::max(0, std::min(4, static_cast<int>((y - ctxMenuRect_.y - 6.0f) / 32.0f)));
            if (idx != ctxSelIdx_) {
                ctxSelIdx_ = idx;
                state.redraw();
                return true;
            }
        }
        return true;
    }

    if (!lay_.listViewport.contains(x, y) || results_.empty()) {
        hoverIdx_ = -1;
        return false;
    }

    const float relY = y - lay_.listViewport.y + scrollT_.current;
    const int idx = static_cast<int>(relY / kRowH);
    if (idx >= 0 && idx < static_cast<int>(results_.size())) {
        if (idx != hoverIdx_) {
            hoverIdx_ = idx;
            selectedIdx_ = idx;
            selYT_.to(static_cast<float>(selectedIdx_) * kRowH,
                      AnimCurve::ExpressiveFastSpatial, state.config.animScale);
            state.animTick();
            state.redraw();
            return true;
        }
    }
    return false;
}

void LauncherModule::onMouseLeave() {
    hoverIdx_ = -1;
}

bool LauncherModule::onMouseDown(float x, float y, int button, const AppState& state) {
    if (ctxMenuOpen_) {
        if (button == 0 && ctxMenuRect_.contains(x, y)) {
            const int idx = std::max(0, std::min(4, static_cast<int>((y - ctxMenuRect_.y - 6.0f) / 32.0f)));
            executeContextItem(idx, state);
            return true;
        }
        closeContextMenu(state.config.animScale);
        state.animTick();
        state.redraw();
        if (button != 1) return true;
    }

    if (button == 1) { // Right-click opens M3 context menu on app rows
        if (lay_.listViewport.contains(x, y) && !results_.empty()) {
            const float relY = y - lay_.listViewport.y + scrollT_.current;
            const int idx = static_cast<int>(relY / kRowH);
            if (idx >= 0 && idx < static_cast<int>(results_.size())) {
                openContextMenu(idx, x, y, state);
                return true;
            }
        }
        return true;
    }

    if (button != 0) return false;

    if (!query_.empty() && lay_.clearBtn.contains(x, y)) {
        query_.clear();
        caretTimer_ = 0.0f;
        caretVisible_ = true;
        refreshResults(state, true);
        state.animTick();
        state.redraw();
        return true;
    }

    if (lay_.searchBox.contains(x, y)) {
        searchFocused_ = true;
        caretTimer_ = 0.0f;
        caretVisible_ = true;
        state.redraw();
        return true;
    }

    if (lay_.listViewport.contains(x, y) && !results_.empty()) {
        const float relY = y - lay_.listViewport.y + scrollT_.current;
        const int idx = static_cast<int>(relY / kRowH);
        if (idx >= 0 && idx < static_cast<int>(results_.size())) {
            selectedIdx_ = idx;
            executeSelected(state);
            return true;
        }
    }

    return true;
}

bool LauncherModule::onMouseWheel(float x, float y, float delta, const AppState& state) {
    (void)x;
    (void)y;
    if (results_.empty() || std::fabs(delta) < 0.01f) return false;

    const float totalH = static_cast<float>(results_.size()) * kRowH;
    const float maxScroll = std::max(0.0f, totalH - lay_.listViewport.h);
    if (maxScroll <= 0.5f) return false;

    const float step = (delta > 0.0f ? -1.0f : 1.0f) * kRowH * 1.5f;
    scrollTarget_ = clampf(scrollTarget_ + step, 0.0f, maxScroll);
    scrollT_.to(scrollTarget_, AnimCurve::ExpressiveFastEffects, state.config.animScale);
    state.animTick();
    state.redraw();
    return true;
}

bool LauncherModule::onKeyDown(UINT vk, bool ctrl, bool shift, bool alt, const AppState& state) {
    (void)shift;
    (void)alt;
    const float scale = state.config.animScale;

    if (ctxMenuOpen_) {
        if (vk == VK_ESCAPE) {
            closeContextMenu(scale);
            state.animTick();
            state.redraw();
            return true;
        }
        if (vk == VK_UP) {
            ctxSelIdx_ = (ctxSelIdx_ + 4) % 5;
            state.redraw();
            return true;
        }
        if (vk == VK_DOWN) {
            ctxSelIdx_ = (ctxSelIdx_ + 1) % 5;
            state.redraw();
            return true;
        }
        if (vk == VK_RETURN || vk == VK_SPACE) {
            executeContextItem(ctxSelIdx_, state);
            return true;
        }
        return true;
    }

    if (vk == VK_ESCAPE) {
        if (!query_.empty()) {
            query_.clear();
            caretTimer_ = 0.0f;
            caretVisible_ = true;
            refreshResults(state, true);
            state.animTick();
            state.redraw();
        } else {
            state.emit(Action::closeDrawer());
        }
        return true;
    }

    if (vk == VK_RETURN) {
        executeSelected(state);
        return true;
    }

    if (ctrl && (vk == 'P' || vk == 'p')) {
        if (selectedIdx_ >= 0 && selectedIdx_ < static_cast<int>(results_.size())) {
            const AppEntry& e = results_[selectedIdx_];
            if (!e.isCommand && !e.isMath && !e.path.empty()) {
                Action pin;
                pin.kind = ActionKind::PinToDock;
                pin.strVal = e.path;
                pin.strVal2 = e.name;
                state.emit(pin);
                state.emit(Action::pushToast(L"Pinned to Dock", e.name, ToastKind::Success));
            }
        }
        return true;
    }

    if (vk == VK_UP) {
        if (!results_.empty()) {
            selectedIdx_ = (selectedIdx_ <= 0)
                ? static_cast<int>(results_.size()) - 1
                : (selectedIdx_ - 1);
            ensureSelectionVisible(scale);
            state.animTick();
            state.redraw();
        }
        return true;
    }

    if (vk == VK_DOWN) {
        if (!results_.empty()) {
            selectedIdx_ = (selectedIdx_ + 1) % static_cast<int>(results_.size());
            ensureSelectionVisible(scale);
            state.animTick();
            state.redraw();
        }
        return true;
    }

    if (vk == VK_PRIOR) { // Page Up
        if (!results_.empty()) {
            const int page = std::max(1, static_cast<int>(lay_.listViewport.h / kRowH) - 1);
            selectedIdx_ = std::max(0, selectedIdx_ - page);
            ensureSelectionVisible(scale);
            state.animTick();
            state.redraw();
        }
        return true;
    }

    if (vk == VK_NEXT) { // Page Down
        if (!results_.empty()) {
            const int page = std::max(1, static_cast<int>(lay_.listViewport.h / kRowH) - 1);
            selectedIdx_ = std::min(static_cast<int>(results_.size()) - 1, selectedIdx_ + page);
            ensureSelectionVisible(scale);
            state.animTick();
            state.redraw();
        }
        return true;
    }

    if (vk == VK_HOME && (ctrl || query_.empty())) {
        if (!results_.empty()) {
            selectedIdx_ = 0;
            ensureSelectionVisible(scale);
            state.animTick();
            state.redraw();
        }
        return true;
    }

    if (vk == VK_END && (ctrl || query_.empty())) {
        if (!results_.empty()) {
            selectedIdx_ = static_cast<int>(results_.size()) - 1;
            ensureSelectionVisible(scale);
            state.animTick();
            state.redraw();
        }
        return true;
    }

    if (vk == VK_BACK) {
        if (!query_.empty()) {
            if (ctrl) {
                // Delete previous word
                while (!query_.empty() && query_.back() == L' ') query_.pop_back();
                while (!query_.empty() && query_.back() != L' ') query_.pop_back();
            } else {
                query_.pop_back();
            }
            caretTimer_ = 0.0f;
            caretVisible_ = true;
            refreshResults(state, true);
            state.animTick();
            state.redraw();
        }
        return true;
    }

    return false;
}

bool LauncherModule::onChar(wchar_t ch, const AppState& state) {
    if (ctxMenuOpen_) {
        closeContextMenu(state.config.animScale);
    }
    // Ignore control characters (Enter/Esc/Backspace handled in onKeyDown, Ctrl+A etc.)
    if (ch < 32 || ch == 127) return false;
    if (query_.size() >= 120) return true;

    query_.push_back(ch);
    searchFocused_ = true;
    caretTimer_ = 0.0f;
    caretVisible_ = true;
    refreshResults(state, true);
    state.animTick();
    state.redraw();
    return true;
}

} // namespace winlite
