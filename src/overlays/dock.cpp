#include "dock.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwctype>
#include <unordered_map>
#include <unordered_set>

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

inline float expressiveDefaultSpatial(float t) noexcept {
    return evalCubicBezier(t, 0.38f, 1.21f, 0.22f, 1.00f);
}

inline float expressiveFastEffects(float t) noexcept {
    return evalCubicBezier(t, 0.31f, 0.94f, 0.34f, 1.00f);
}

inline float effectiveBorder(const AppState& state) noexcept {
    return (state.config.borderEnabled && !state.fullscreenHidden) ? state.config.borderThickness : 0.0f;
}

std::wstring toLowerW(std::wstring s) {
    for (auto& ch : s) ch = static_cast<wchar_t>(towlower(ch));
    return s;
}

std::wstring normalizePathKey(std::wstring s) {
    while (!s.empty() && iswspace(s.front())) s.erase(s.begin());
    while (!s.empty() && iswspace(s.back())) s.pop_back();
    if (s.size() >= 2 && s.front() == L'"' && s.back() == L'"') {
        s = s.substr(1, s.size() - 2);
    }
    for (auto& ch : s) {
        if (ch == L'/') ch = L'\\';
    }
    return toLowerW(s);
}

std::wstring baseNameLower(const std::wstring& p) {
    size_t slash = p.find_last_of(L"\\/");
    return toLowerW((slash != std::wstring::npos) ? p.substr(slash + 1) : p);
}

std::wstring monogramFor(const std::wstring& name) {
    for (wchar_t ch : name) {
        if (ch > L' ') {
            if (ch >= L'a' && ch <= L'z') ch = static_cast<wchar_t>(ch - (L'a' - L'A'));
            return std::wstring(1, ch);
        }
    }
    return L"?";
}

const WindowItem* findWindowByHwnd(const AppState& state, HWND hwnd) {
    for (const auto& w : state.windows) {
        if (w.hwnd == hwnd) return &w;
    }
    return nullptr;
}

struct DockMetrics {
    float slotSize;
    float slotPitch;
    float dockW;
    float pinBtnSize;
};

inline void hashMix(uint64_t& h, uint64_t v) noexcept {
    h ^= v;
    h *= 1099511628211ULL;
}

inline void hashWStr(uint64_t& h, const std::wstring& s) noexcept {
    hashMix(h, static_cast<uint64_t>(s.size()));
    for (wchar_t ch : s) {
        hashMix(h, static_cast<uint64_t>(ch));
    }
}

uint64_t computeDockEntriesSig(const AppState& state) noexcept {
    uint64_t h = 14695981039346656037ULL;
    hashMix(h, static_cast<uint64_t>(state.dockItems.size()));
    hashMix(h, static_cast<uint64_t>(state.windows.size()));
    hashMix(h, reinterpret_cast<uintptr_t>(state.ws.activeHwnd));
    hashMix(h, static_cast<uint64_t>(state.config.dockMaxPinned));
    hashMix(h, static_cast<uint64_t>(state.config.dockMaxRunning));
    hashMix(h, static_cast<uint64_t>(std::lround(state.monitorH)));
    hashMix(h, static_cast<uint64_t>(std::lround(state.config.dockIconSize * 10.0f)));
    for (const auto& d : state.dockItems) {
        hashMix(h, static_cast<uint64_t>(d.running) | (static_cast<uint64_t>(d.active) << 1));
        hashMix(h, reinterpret_cast<uintptr_t>(d.iconHandle));
        hashMix(h, reinterpret_cast<uintptr_t>(d.lastHwnd));
        hashMix(h, static_cast<uint64_t>(d.hwnds.size()));
        for (HWND hw : d.hwnds) hashMix(h, reinterpret_cast<uintptr_t>(hw));
        hashWStr(h, d.path);
        hashWStr(h, d.name);
        hashWStr(h, d.args);
    }
    for (const auto& w : state.windows) {
        hashMix(h, reinterpret_cast<uintptr_t>(w.hwnd));
        hashMix(h, static_cast<uint64_t>(w.active) | (static_cast<uint64_t>(w.minimized) << 1));
        hashMix(h, reinterpret_cast<uintptr_t>(w.iconHandle));
        hashWStr(h, w.title);
        hashWStr(h, w.appName);
        hashWStr(h, w.exePath);
    }
    return h;
}

DockMetrics getDockMetrics(const AppState& state) noexcept {
    const float slot = clampf(state.config.dockIconSize, 28.0f, 56.0f);
    return { slot, slot + 8.0f, slot + 20.0f, clampf(slot - 4.0f, 26.0f, 44.0f) };
}

} // namespace

const std::vector<DockModule::DisplayEntry>& DockModule::getCachedEntries(const AppState& state,
                                                                           int& outPinnedCount,
                                                                           int& outRunningCount) const {
    const uint64_t sig = computeDockEntriesSig(state);
    if (!cacheValid_ || sig != cachedSig_) {
        cachedEntries_ = buildEntries(state, cachedPinnedCount_, cachedRunningCount_);
        cachedSig_ = sig;
        cacheValid_ = true;
    }
    outPinnedCount = cachedPinnedCount_;
    outRunningCount = cachedRunningCount_;
    return cachedEntries_;
}

std::vector<DockModule::DisplayEntry> DockModule::buildEntries(const AppState& state,
                                                               int& outPinnedCount,
                                                               int& outRunningCount) const {
    const DockMetrics dm = getDockMetrics(state);
    const int maxPinned = std::clamp(state.config.dockMaxPinned, 1, 15);
    const int maxRunning = std::clamp(state.config.dockMaxRunning, 0, 12);

    std::vector<DisplayEntry> entries;
    int pinnedN = std::min(static_cast<int>(state.dockItems.size()), maxPinned);
    entries.reserve(static_cast<size_t>(pinnedN + maxRunning));

    std::unordered_set<HWND> claimedHwnds;
    std::unordered_map<HWND, const WindowItem*> winByHwnd;
    winByHwnd.reserve(state.windows.size());
    for (const auto& w : state.windows) {
        if (w.hwnd) winByHwnd[w.hwnd] = &w;
    }

    // 1. Pinned apps (preserving dock.json order and Win+1..9 indices)
    for (int i = 0; i < pinnedN; ++i) {
        const DockItem& d = state.dockItems[static_cast<size_t>(i)];
        DisplayEntry e;
        e.isPinned = true;
        e.pinnedIndex = i;
        e.key = L"p:" + std::to_wstring(i) + L":" + normalizePathKey(d.path);
        e.name = d.name.empty() ? L"Pinned App" : d.name;
        e.path = d.path;
        e.args = d.args;
        e.iconHandle = d.iconHandle;
        e.running = d.running;
        e.active = d.active;

        // Use exact hwnd list populated by refreshDockItemIconsAndStatus when available
        if (!d.hwnds.empty()) {
            for (HWND hw : d.hwnds) {
                if (!hw || !IsWindow(hw)) continue;
                e.hwnds.push_back(hw);
                claimedHwnds.insert(hw);
                auto wit = winByHwnd.find(hw);
                if (wit != winByHwnd.end()) {
                    if (wit->second->active) e.active = true;
                    if (!e.iconHandle && wit->second->iconHandle) e.iconHandle = wit->second->iconHandle;
                }
            }
            e.running = !e.hwnds.empty();
        } else {
            // Fallback matching against state.windows if caller didn't pre-populate hwnds
            std::wstring pKey = normalizePathKey(d.path);
            std::wstring pBase = baseNameLower(pKey);
            bool isSettings = (pKey.rfind(L"ms-settings:", 0) == 0);
            bool isWt = (pBase == L"wt.exe");
            for (const auto& w : state.windows) {
                if (!w.hwnd || claimedHwnds.count(w.hwnd)) continue;
                std::wstring wKey = normalizePathKey(w.exePath);
                std::wstring wBase = baseNameLower(wKey);
                bool hit = false;
                if (isSettings) {
                    hit = (wBase == L"applicationframehost.exe" && toLowerW(w.title) == L"settings");
                } else if (!pKey.empty() && !wKey.empty() && wKey == pKey) {
                    hit = true;
                } else if (!pBase.empty() && wBase == pBase) {
                    hit = true;
                } else if (isWt && wBase == L"windowsterminal.exe") {
                    hit = true;
                }
                if (hit) {
                    e.hwnds.push_back(w.hwnd);
                    claimedHwnds.insert(w.hwnd);
                    e.running = true;
                    if (w.active) e.active = true;
                    if (!e.iconHandle && w.iconHandle) e.iconHandle = w.iconHandle;
                }
            }
            if (e.hwnds.empty() && d.running && d.lastHwnd && IsWindow(d.lastHwnd)) {
                e.hwnds.push_back(d.lastHwnd);
                claimedHwnds.insert(d.lastHwnd);
            }
        }

        entries.push_back(std::move(e));
    }
    outPinnedCount = pinnedN;

    // 2. Unpinned running apps grouped Windows-taskbar style
    std::unordered_map<std::wstring, size_t> groupIdxByKey;
    int runCount = 0;

    // Respect monitor height so the dock never overflows vertically
    int maxTotalSlots = std::max(pinnedN, static_cast<int>((state.monitorH - 120.0f) / dm.slotPitch));
    int maxRunningHere = std::min(maxRunning, std::max(0, maxTotalSlots - pinnedN));

    for (const auto& w : state.windows) {
        if (!w.hwnd || !IsWindow(w.hwnd) || claimedHwnds.count(w.hwnd)) continue;

        std::wstring wKey = normalizePathKey(w.exePath);
        std::wstring wBase = baseNameLower(wKey);
        std::wstring groupKey;
        std::wstring displayName = w.appName.empty() ? L"App" : w.appName;

        if (wBase == L"applicationframehost.exe") {
            std::wstring titleKey = toLowerW(w.title);
            groupKey = L"r:uwp:" + (titleKey.empty() ? toLowerW(displayName) : titleKey);
            if (!w.title.empty()) displayName = w.title;
        } else if (!wKey.empty()) {
            groupKey = L"r:" + wKey;
        } else {
            groupKey = L"r:name:" + toLowerW(displayName);
        }

        auto git = groupIdxByKey.find(groupKey);
        if (git != groupIdxByKey.end()) {
            DisplayEntry& grp = entries[git->second];
            grp.hwnds.push_back(w.hwnd);
            if (w.active) grp.active = true;
            if (!grp.iconHandle && w.iconHandle) grp.iconHandle = w.iconHandle;
            continue;
        }

        if (runCount >= maxRunningHere) continue;

        DisplayEntry e;
        e.isPinned = false;
        e.pinnedIndex = -1;
        e.key = groupKey;
        e.name = displayName;
        e.path = w.exePath;
        e.iconHandle = w.iconHandle;
        e.running = true;
        e.active = w.active;
        e.hwnds.push_back(w.hwnd);

        groupIdxByKey[groupKey] = entries.size();
        entries.push_back(std::move(e));
        ++runCount;
    }
    outRunningCount = runCount;

    return entries;
}

int DockModule::findEntryIndexByKey(const std::vector<DisplayEntry>& entries, const std::wstring& key) const {
    if (key.empty()) return -1;
    for (size_t i = 0; i < entries.size(); ++i) {
        if (entries[i].key == key) return static_cast<int>(i);
    }
    return -1;
}

DockModule::DockLayout DockModule::computeLayout(const AppState& state) const {
    const DockMetrics dm = getDockMetrics(state);
    DockLayout L{};
    L.entries = getCachedEntries(state, L.pinnedCount, L.runningCount);
    const int totalSlots = static_cast<int>(L.entries.size());
    const bool hasRunningSection = (L.runningCount > 0);
    const bool hasPinnedAndRunning = (L.pinnedCount > 0 && L.runningCount > 0);

    float pinnedH = (L.pinnedCount > 0)
        ? (static_cast<float>(L.pinnedCount) * dm.slotPitch - (dm.slotPitch - dm.slotSize))
        : 0.0f;
    float runningH = hasRunningSection
        ? (static_cast<float>(L.runningCount) * dm.slotPitch - (dm.slotPitch - dm.slotSize))
        : 0.0f;

    L.panelH = kPadY + pinnedH
        + (hasPinnedAndRunning ? kDividerH : 0.0f)
        + runningH
        + (totalSlots > 0 ? kDividerH : 0.0f)
        + dm.pinBtnSize + kPadY;

    // Pre-compute needed flyout height so DockWindow never clips a multi-window picker
    int flyoutIdx = -1;
    float neededFlyoutH = 0.0f;
    if (flyoutOpen_ && !flyoutKey_.empty()) {
        flyoutIdx = findEntryIndexByKey(L.entries, flyoutKey_);
        if (flyoutIdx >= 0 && L.entries[static_cast<size_t>(flyoutIdx)].hwnds.size() >= 2) {
            const size_t nWin = L.entries[static_cast<size_t>(flyoutIdx)].hwnds.size();
            const int visCount = static_cast<int>(std::min(nWin, static_cast<size_t>(kMaxFlyoutRows)));
            const bool hasMore = nWin > static_cast<size_t>(kMaxFlyoutRows);
            neededFlyoutH = kFlyoutHeaderH + 1.0f + kFlyoutPad
                + static_cast<float>(visCount) * kFlyoutRowH
                + static_cast<float>(std::max(0, visCount - 1)) * kFlyoutRowGap
                + kFlyoutPad + (hasMore ? kFlyoutFooterH : 0.0f);
        } else {
            flyoutIdx = -1;
        }
    }

    L.totalH = std::max({ L.panelH + kShadowPad * 2.0f, kMinSurfaceH, neededFlyoutH + kShadowPad * 2.0f });
    L.totalH = std::min(L.totalH, std::max(L.panelH + kShadowPad * 2.0f, state.monitorH - 24.0f));

    // Slide offset from velocity-preserving spring (clamped so overshoot stays subtle)
    const float maxOvershoot = 10.0f / (dm.dockW + 10.0f);
    const float eased = clampf(revealSpring_.value(), 0.0f, 1.0f + maxOvershoot);
    L.slideX = (1.0f - eased) * (dm.dockW + 10.0f);

    float panelX = kTooltipGutter + L.slideX;
    float panelY = (L.totalH - L.panelH) * 0.5f;
    L.panel = { panelX, panelY, dm.dockW, L.panelH };

    float slotX = panelX + (dm.dockW - dm.slotSize) * 0.5f;
    float y = panelY + kPadY;
    L.slots.reserve(static_cast<size_t>(totalSlots));

    for (int i = 0; i < L.pinnedCount; ++i) {
        L.slots.push_back({ slotX, y, dm.slotSize, dm.slotSize });
        y += dm.slotPitch;
    }
    if (L.pinnedCount > 0) y -= (dm.slotPitch - dm.slotSize);

    if (hasPinnedAndRunning) {
        L.runningDivider = { panelX + 14.0f, y + kDividerH * 0.5f, dm.dockW - 28.0f, 1.0f };
        y += kDividerH;
    }

    for (int i = 0; i < L.runningCount; ++i) {
        L.slots.push_back({ slotX, y, dm.slotSize, dm.slotSize });
        y += dm.slotPitch;
    }
    if (hasRunningSection) y -= (dm.slotPitch - dm.slotSize);

    if (totalSlots > 0) {
        L.pinDivider = { panelX + 14.0f, y + kDividerH * 0.5f, dm.dockW - 28.0f, 1.0f };
        y += kDividerH;
    }

    L.pinBtn = {
        panelX + (dm.dockW - dm.pinBtnSize) * 0.5f,
        y,
        dm.pinBtnSize,
        dm.pinBtnSize
    };

    // Multi-window flyout layout
    if (flyoutIdx >= 0 && flyoutIdx < totalSlots) {
        const DisplayEntry& fe = L.entries[static_cast<size_t>(flyoutIdx)];
        const Rect& anchor = L.slots[static_cast<size_t>(flyoutIdx)];
        const int nWin = static_cast<int>(fe.hwnds.size());
        const int visCount = std::min(nWin, kMaxFlyoutRows);
        const int hiddenCount = std::max(0, nWin - visCount);

        float fh = kFlyoutHeaderH + 1.0f + kFlyoutPad
            + static_cast<float>(visCount) * kFlyoutRowH
            + static_cast<float>(std::max(0, visCount - 1)) * kFlyoutRowGap
            + kFlyoutPad + (hiddenCount > 0 ? kFlyoutFooterH : 0.0f);

        float slide = (1.0f - flyoutAlpha_) * 10.0f;
        float fx = std::max(kShadowPad * 0.5f, L.panel.x - kFlyoutGap - kFlyoutW) + slide;
        float fy = anchor.centerY() - fh * 0.5f;
        fy = clampf(fy, kShadowPad, std::max(kShadowPad, L.totalH - kShadowPad - fh));

        L.flyout.valid = true;
        L.flyout.entryIndex = flyoutIdx;
        L.flyout.rect = { fx, fy, kFlyoutW, fh };
        L.flyout.visibleCount = visCount;
        L.flyout.hiddenCount = hiddenCount;

        if (fe.isPinned) {
            L.flyout.newBtn = { fx + kFlyoutW - 30.0f, fy + (kFlyoutHeaderH - 22.0f) * 0.5f, 22.0f, 22.0f };
        }

        float ry = fy + kFlyoutHeaderH + 1.0f + kFlyoutPad;
        L.flyout.rows.reserve(static_cast<size_t>(visCount));
        L.flyout.closeBtns.reserve(static_cast<size_t>(visCount));
        for (int r = 0; r < visCount; ++r) {
            Rect row = { fx + kFlyoutPad, ry, kFlyoutW - kFlyoutPad * 2.0f, kFlyoutRowH };
            Rect closeR = { row.right() - 26.0f, row.centerY() - 10.0f, 20.0f, 20.0f };
            L.flyout.rows.push_back(row);
            L.flyout.closeBtns.push_back(closeR);
            ry += kFlyoutRowH + kFlyoutRowGap;
        }

        // Invisible hover bridge spanning the gap between dock slot and flyout
        float bridgeTop = std::min(anchor.y - 6.0f, fy);
        float bridgeBottom = std::max(anchor.bottom() + 6.0f, fy + fh);
        float bridgeLeft = L.flyout.rect.right() - 4.0f;
        float bridgeRight = L.panel.x + 4.0f;
        L.flyout.bridge = {
            bridgeLeft,
            bridgeTop,
            std::max(0.0f, bridgeRight - bridgeLeft),
            std::max(0.0f, bridgeBottom - bridgeTop)
        };
    }

    return L;
}

Rect DockModule::getDockPanelRect(const AppState& state) const {
    const DockMetrics dm = getDockMetrics(state);
    DockLayout L = computeLayout(state);
    float b = effectiveBorder(state);
    float surfaceY = (state.monitorH - L.totalH) * 0.5f;
    return {
        state.monitorW - b - dm.dockW + L.slideX,
        surfaceY + L.panel.y,
        dm.dockW,
        L.panelH
    };
}

Rect DockModule::getTargetPanelRect(const AppState& state) const {
    const DockMetrics dm = getDockMetrics(state);
    DockLayout L = computeLayout(state);
    float b = effectiveBorder(state);
    float surfaceY = (state.monitorH - L.totalH) * 0.5f;
    return {
        state.monitorW - b - dm.dockW,
        surfaceY + L.panel.y,
        dm.dockW,
        L.panelH
    };
}

Rect DockModule::getBounds(const AppState& state) const {
    if (!isVisibleOrAnimating()) return {};
    const DockMetrics dm = getDockMetrics(state);
    DockLayout L = computeLayout(state);
    float b = effectiveBorder(state);
    float totalW = kTooltipGutter + dm.dockW;
    return {
        state.monitorW - b - totalW,
        (state.monitorH - L.totalH) * 0.5f,
        totalW,
        L.totalH
    };
}

void DockModule::setRevealTarget(bool show, const AppState& state) {
    if (revealTarget_ != show) {
        revealTarget_ = show;
        if (show) {
            revealSpring_.setParams(210.0f, 24.5f);
        } else {
            revealSpring_.setParams(260.0f, 31.0f);
            hoverSlot_ = -1;
            hoverPinBtn_ = false;
            hoverInsideFlyout_ = false;
            activeTooltipSlot_ = -1;
            flyoutOpen_ = false;
            flyoutKey_.clear();
            flyoutHoverRow_ = -1;
            flyoutHoverClose_ = false;
            flyoutHoverNewBtn_ = false;
        }
        const float scale = state.config.animScale;
        if (scale <= 0.05f) {
            revealSpring_.snap(show ? 1.0f : 0.0f);
            opacityT_ = opacity_ = show ? 1.0f : 0.0f;
        } else {
            revealSpring_.setTarget(show ? 1.0f : 0.0f);
        }
    }
}

bool DockModule::isVisibleOrAnimating() const noexcept {
    return revealTarget_ || revealSpring_.isActive() || revealSpring_.value() > 0.004f || opacity_ > 0.004f;
}

void DockModule::layout(const AppState& state) {
    cacheValid_ = false;
    int pinned = 0, running = 0;
    const auto& entries = getCachedEntries(state, pinned, running);
    int n = static_cast<int>(entries.size());
    if (static_cast<int>(slotHoverAnims_.size()) != n) {
        slotHoverAnims_.assign(static_cast<size_t>(n), 0.0f);
    }

    // If the flyout's app dropped below 2 windows (e.g. user closed one), close flyout cleanly
    if (flyoutOpen_) {
        int fidx = findEntryIndexByKey(entries, flyoutKey_);
        if (fidx < 0 || entries[static_cast<size_t>(fidx)].hwnds.size() < 2) {
            flyoutOpen_ = false;
            flyoutKey_.clear();
            hoverInsideFlyout_ = false;
            flyoutHoverRow_ = -1;
            flyoutHoverClose_ = false;
            flyoutHoverNewBtn_ = false;
        }
    }
}

bool DockModule::update(float dt, const AppState& state) {
    dt = clampf(dt, 0.0005f, 0.05f);
    const float rawScale = state.config.animScale;
    const float scale = (rawScale > 0.05f) ? rawScale : 1.0f;
    bool animating = false;

    // Velocity-preserving plush spring slide + continuous smoothstep opacity fade
    if (rawScale <= 0.05f) {
        revealSpring_.snap(revealTarget_ ? 1.0f : 0.0f);
        opacityT_ = opacity_ = revealTarget_ ? 1.0f : 0.0f;
    } else {
        const float springDt = dt / clampf(rawScale, 0.25f, 3.0f);
        animating |= revealSpring_.update(springDt);
        if (!revealTarget_ && !revealSpring_.isActive() && revealSpring_.value() <= 0.004f) {
            revealSpring_.snap(0.0f);
        }
        const float opDur = (revealTarget_ ? 0.30f : 0.24f) * scale;
        const float opStep = dt / std::max(0.05f, opDur);
        const float opTarget = revealTarget_ ? 1.0f : 0.0f;
        if (std::fabs(opacityT_ - opTarget) > 0.001f) {
            if (opacityT_ < opTarget) opacityT_ = std::min(opTarget, opacityT_ + opStep);
            else opacityT_ = std::max(opTarget, opacityT_ - opStep);
            animating = true;
        } else {
            opacityT_ = opTarget;
        }
        const float t = clamp01(opacityT_);
        opacity_ = t * t * (3.0f - 2.0f * t);
        if (revealTarget_ && opacity_ >= 0.995f) opacity_ = 1.0f;
        else if (!revealTarget_ && opacity_ <= 0.005f) opacity_ = 0.0f;
    }

    int pinned = 0, running = 0;
    const auto& entries = getCachedEntries(state, pinned, running);
    int n = static_cast<int>(entries.size());
    if (static_cast<int>(slotHoverAnims_.size()) != n) {
        slotHoverAnims_.assign(static_cast<size_t>(n), 0.0f);
    }

    int flyoutIdx = flyoutOpen_ ? findEntryIndexByKey(entries, flyoutKey_) : -1;
    if (flyoutOpen_ && (flyoutIdx < 0 || entries[static_cast<size_t>(flyoutIdx)].hwnds.size() < 2)) {
        flyoutOpen_ = false;
        flyoutKey_.clear();
        flyoutIdx = -1;
    }

    for (int i = 0; i < n; ++i) {
        float hTarget = (hoverSlot_ == i || (flyoutOpen_ && flyoutIdx == i)) ? 1.0f : 0.0f;
        animating |= stepToward(slotHoverAnims_[static_cast<size_t>(i)], hTarget, dt, 20.0f / scale, 0.004f);
    }

    animating |= stepToward(pinHoverAnim_, hoverPinBtn_ ? 1.0f : 0.0f, dt, 20.0f / scale, 0.004f);

    float flyTarget = flyoutOpen_ ? 1.0f : 0.0f;
    animating |= stepToward(flyoutAlpha_, flyTarget, dt, 22.0f / scale, 0.005f);

    bool showSingleTooltip = !flyoutOpen_ && (hoverSlot_ >= 0 || hoverPinBtn_);
    float tipTarget = showSingleTooltip ? 1.0f : 0.0f;
    if (!flyoutOpen_) {
        if (hoverSlot_ >= 0) activeTooltipSlot_ = hoverSlot_;
        else if (hoverPinBtn_) activeTooltipSlot_ = -2;
    } else {
        activeTooltipSlot_ = -1;
    }
    animating |= stepToward(tooltipAlpha_, tipTarget, dt, 18.0f / scale, 0.005f);
    if (tooltipAlpha_ <= 0.01f && tipTarget == 0.0f) {
        activeTooltipSlot_ = -1;
    }

    return animating;
}

void DockModule::drawTooltip(RenderCtx& ctx, const Rect& anchorSlot, const std::wstring& label,
                             const std::wstring& keyBadge, float alpha, const AppState& state) const {
    if (alpha <= 0.01f || label.empty()) return;
    const Palette& p = state.palette;

    Vec2 labelSz = ctx.measureText(label, 12.0f, FontWeight::SemiBold, FontFamily::Sans);
    Vec2 badgeSz = keyBadge.empty()
        ? Vec2{ 0.0f, 0.0f }
        : ctx.measureText(keyBadge, 10.0f, FontWeight::SemiBold, FontFamily::Mono);

    float badgeW = keyBadge.empty() ? 0.0f : (badgeSz.x + 12.0f);
    float tipW = std::min(kTooltipGutter - 20.0f,
                          12.0f + labelSz.x + (badgeW > 0.0f ? (8.0f + badgeW) : 0.0f) + 10.0f);
    float tipH = 30.0f;
    float slide = (1.0f - alpha) * 8.0f;
    Rect tip = {
        anchorSlot.x - 18.0f - tipW + slide,
        anchorSlot.centerY() - tipH * 0.5f,
        tipW,
        tipH
    };

    ctx.pushOpacity(alpha);
    ctx.drawSoftShadow(tip, 10.0f, 6.0f, 0.25f * alpha);
    ctx.fillRoundedRect(tip, 10.0f, p.surfaceContainer.withAlpha(0.97f));
    ctx.strokeRoundedRect(tip.inset(0.5f), 9.5f, 1.0f, p.outlineVariant.mulAlpha(0.45f));

    float textMaxW = tipW - 20.0f - (badgeW > 0.0f ? (badgeW + 8.0f) : 0.0f);
    ctx.drawText(label, { tip.x + 10.0f, tip.y, std::max(24.0f, textMaxW), tip.h },
                 12.0f, FontWeight::SemiBold, p.onSurface,
                 HAlign::Left, VAlign::Center, FontFamily::Sans, true, false);

    if (badgeW > 0.0f) {
        Rect br = { tip.right() - badgeW - 6.0f, tip.centerY() - 9.5f, badgeW, 19.0f };
        ctx.fillRoundedRect(br, 6.0f, p.primaryContainer);
        ctx.drawText(keyBadge, br, 10.0f, FontWeight::SemiBold, p.onPrimaryContainer,
                     HAlign::Center, VAlign::Center, FontFamily::Mono, false, false);
    }

    ctx.popOpacity();
}

void DockModule::drawFlyout(RenderCtx& ctx, const DockLayout& L, const AppState& state) const {
    if (!L.flyout.valid || flyoutAlpha_ <= 0.01f) return;
    if (L.flyout.entryIndex < 0 || L.flyout.entryIndex >= static_cast<int>(L.entries.size())) return;

    const Palette& p = state.palette;
    const DisplayEntry& entry = L.entries[static_cast<size_t>(L.flyout.entryIndex)];
    const Rect& fr = L.flyout.rect;
    const float alpha = clamp01(flyoutAlpha_);

    ctx.pushOpacity(alpha);
    ctx.drawSoftShadow(fr, 14.0f, 9.0f, 0.30f * alpha);
    ctx.fillRoundedRect(fr, 14.0f, p.surfaceContainer.withAlpha(0.98f));
    ctx.strokeRoundedRect(fr.inset(0.5f), 13.5f, 1.0f, p.outlineVariant.mulAlpha(0.50f));

    // Header: icon + app name + count badge + optional '+' new window button
    Rect hdrIcon = { fr.x + 11.0f, fr.y + (kFlyoutHeaderH - 18.0f) * 0.5f, 18.0f, 18.0f };
    if (entry.iconHandle) {
        ctx.drawHIcon(entry.iconHandle, hdrIcon, 1.0f);
    } else {
        ctx.fillCircle(hdrIcon.centerX(), hdrIcon.centerY(), 8.5f, p.primaryContainer);
        ctx.drawText(monogramFor(entry.name), hdrIcon, 10.0f, FontWeight::Bold,
                     p.onPrimaryContainer, HAlign::Center, VAlign::Center, FontFamily::Sans, false, false);
    }

    wchar_t countBuf[24]{};
    std::swprintf(countBuf, 24, L"%zu", entry.hwnds.size());
    Vec2 countSz = ctx.measureText(countBuf, 10.0f, FontWeight::Bold, FontFamily::Mono);
    float countBadgeW = std::max(20.0f, countSz.x + 10.0f);
    float rightReserve = (entry.isPinned ? 36.0f : 12.0f) + countBadgeW + 6.0f;

    Rect titleR = { hdrIcon.right() + 8.0f, fr.y, std::max(40.0f, fr.right() - rightReserve - (hdrIcon.right() + 8.0f)), kFlyoutHeaderH };
    ctx.drawText(entry.name, titleR, 12.5f, FontWeight::SemiBold, p.onSurface,
                 HAlign::Left, VAlign::Center, FontFamily::Sans, true, false);

    Rect countR = {
        (entry.isPinned ? L.flyout.newBtn.x - 8.0f : fr.right() - 10.0f) - countBadgeW,
        fr.y + (kFlyoutHeaderH - 18.0f) * 0.5f,
        countBadgeW,
        18.0f
    };
    ctx.fillRoundedRect(countR, 9.0f, entry.active ? p.primary : p.surfaceContainerHighest);
    ctx.drawText(countBuf, countR, 10.0f, FontWeight::Bold,
                 entry.active ? p.onPrimary : p.onSurfaceVariant,
                 HAlign::Center, VAlign::Center, FontFamily::Mono, false, true);

    if (entry.isPinned) {
        const Rect& nb = L.flyout.newBtn;
        Color nbBg = flyoutHoverNewBtn_ ? p.primaryContainer : p.surfaceContainerHigh;
        Color nbFg = flyoutHoverNewBtn_ ? p.onPrimaryContainer : p.onSurfaceVariant;
        ctx.fillCircle(nb.centerX(), nb.centerY(), nb.w * 0.5f, nbBg);
        ctx.fillLine({ nb.centerX() - 4.5f, nb.centerY() }, { nb.centerX() + 4.5f, nb.centerY() }, 1.6f, nbFg);
        ctx.fillLine({ nb.centerX(), nb.centerY() - 4.5f }, { nb.centerX(), nb.centerY() + 4.5f }, 1.6f, nbFg);
    }

    // Header divider
    float divY = fr.y + kFlyoutHeaderH;
    ctx.fillLine({ fr.x + 10.0f, divY }, { fr.right() - 10.0f, divY },
                 1.0f, p.outlineVariant.mulAlpha(0.35f), false);

    // Window rows
    for (int r = 0; r < L.flyout.visibleCount; ++r) {
        HWND hw = entry.hwnds[static_cast<size_t>(r)];
        const WindowItem* wi = findWindowByHwnd(state, hw);
        const Rect& row = L.flyout.rows[static_cast<size_t>(r)];
        const Rect& closeR = L.flyout.closeBtns[static_cast<size_t>(r)];

        bool isHovered = (flyoutHoverRow_ == r);
        bool isActive = wi ? wi->active : false;
        bool isMin = wi ? wi->minimized : false;
        bool otherDesk = (wi && !wi->isCurrentDesktop && state.ws.count > 1);

        Color rowBg = Color::transparent();
        if (isHovered) {
            rowBg = isActive ? p.primaryContainer.mulAlpha(0.85f) : p.surfaceContainerHighest.mulAlpha(0.92f);
        } else if (isActive) {
            rowBg = p.primaryContainer.mulAlpha(0.45f);
        }
        if (rowBg.a > 0.001f) {
            ctx.fillRoundedRect(row, 9.0f, rowBg);
        }

        // Active indicator pill on left edge of row
        if (isActive) {
            Rect ind = { row.x + 2.5f, row.centerY() - 7.5f, 3.0f, 15.0f };
            ctx.fillRoundedRect(ind, 1.5f, p.primary);
        }

        Rect wIconR = { row.x + 10.0f, row.centerY() - 8.0f, 16.0f, 16.0f };
        HICON ico = (wi && wi->iconHandle) ? wi->iconHandle : entry.iconHandle;
        if (ico) {
            ctx.drawHIcon(ico, wIconR, isMin ? 0.65f : 1.0f);
        } else {
            ctx.fillCircle(wIconR.centerX(), wIconR.centerY(), 7.5f, p.surfaceContainerHigh);
            ctx.drawText(monogramFor(entry.name), wIconR, 9.0f, FontWeight::Bold,
                         p.onSurfaceVariant, HAlign::Center, VAlign::Center, FontFamily::Sans, false, false);
        }

        float textRightLimit = closeR.x - 4.0f;
        if (otherDesk && wi) {
            wchar_t dBuf[16]{};
            std::swprintf(dBuf, 16, L"D%d", wi->desktopIndex + 1);
            Rect dR = { closeR.x - 28.0f, row.centerY() - 8.5f, 24.0f, 17.0f };
            ctx.fillRoundedRect(dR, 5.0f, p.surfaceContainerHigh);
            ctx.drawText(dBuf, dR, 9.5f, FontWeight::SemiBold, p.onSurfaceVariant,
                         HAlign::Center, VAlign::Center, FontFamily::Mono, false, false);
            textRightLimit = dR.x - 5.0f;
        }

        std::wstring winTitle;
        if (wi && !wi->title.empty()) {
            winTitle = wi->title;
        } else {
            wchar_t tb[256]{};
            int len = IsWindow(hw) ? GetWindowTextW(hw, tb, 255) : 0;
            winTitle = (len > 0) ? std::wstring(tb, static_cast<size_t>(len)) : entry.name;
        }

        Color textCol = isActive
            ? p.onPrimaryContainer
            : (isMin ? p.onSurfaceVariant.mulAlpha(0.75f) : p.onSurface);
        Rect wTextR = { wIconR.right() + 8.0f, row.y, std::max(24.0f, textRightLimit - (wIconR.right() + 8.0f)), row.h };
        ctx.drawText(winTitle, wTextR, 11.5f,
                     isActive ? FontWeight::SemiBold : FontWeight::Medium,
                     textCol, HAlign::Left, VAlign::Center, FontFamily::Sans, true, false);

        // Close button '×' (always subtly discoverable on hover, vivid red when directly hovered)
        if (isHovered || isActive) {
            bool closeHov = isHovered && flyoutHoverClose_;
            if (closeHov) {
                ctx.fillCircle(closeR.centerX(), closeR.centerY(), 9.5f, p.error);
            } else if (isHovered) {
                ctx.fillCircle(closeR.centerX(), closeR.centerY(), 9.5f, p.surfaceContainerHigh.mulAlpha(0.85f));
            }
            Color xCol = closeHov ? p.onError : (isHovered ? p.onSurface : p.onSurfaceVariant.mulAlpha(0.55f));
            float xc = closeR.centerX(), yc = closeR.centerY();
            ctx.fillLine({ xc - 3.5f, yc - 3.5f }, { xc + 3.5f, yc + 3.5f }, 1.5f, xCol);
            ctx.fillLine({ xc + 3.5f, yc - 3.5f }, { xc - 3.5f, yc + 3.5f }, 1.5f, xCol);
        }
    }

    if (L.flyout.hiddenCount > 0) {
        wchar_t moreBuf[40]{};
        std::swprintf(moreBuf, 40, L"+%d more window%s",
                      L.flyout.hiddenCount, L.flyout.hiddenCount == 1 ? L"" : L"s");
        Rect footR = { fr.x + 12.0f, fr.bottom() - kFlyoutFooterH - 2.0f, fr.w - 24.0f, kFlyoutFooterH };
        ctx.drawText(moreBuf, footR, 10.5f, FontWeight::Medium, p.onSurfaceVariant,
                     HAlign::Center, VAlign::Center, FontFamily::Sans, true, false);
    }

    ctx.popOpacity();
}

void DockModule::render(RenderCtx& ctx, const AppState& state) {
    if (!isVisibleOrAnimating()) return;

    const DockLayout L = computeLayout(state);
    const Palette& p = state.palette;
    const float R = clampf(state.config.drawerCornerRadius, 0.0f, 36.0f);
    const float alpha = (opacity_ >= 0.995f) ? 1.0f : clamp01(opacity_);
    if (alpha <= 0.005f) return;
    const int totalSlots = static_cast<int>(L.entries.size());

    ctx.pushOpacity(alpha);

    // Clip dock panel flush on right edge so left corners are rounded R=drawerCornerRadius and right edge melts seamlessly
    ctx.drawSoftShadow(L.panel, R, 9.0f, 0.28f * alpha);
    ctx.pushClipRect({ L.panel.x - 2.0f, L.panel.y - 2.0f, L.panel.w + 2.0f, L.panel.h + 4.0f });
    Color bg = p.surface.withAlpha(clampf(state.config.surfaceAlpha + 0.02f, 0.90f, 0.99f));
    ctx.fillRoundedRect({ L.panel.x, L.panel.y, L.panel.w + R, L.panel.h }, R, bg);
    ctx.strokeRoundedRect({ L.panel.x + 0.5f, L.panel.y + 0.5f, L.panel.w + R, L.panel.h - 1.0f },
                          R, 1.0f, p.outlineVariant.mulAlpha(0.46f));
    ctx.popClipRect();

    // Divider between pinned and unpinned running apps
    if (L.pinnedCount > 0 && L.runningCount > 0) {
        ctx.fillLine({ L.runningDivider.x, L.runningDivider.y },
                     { L.runningDivider.right(), L.runningDivider.y },
                     1.0f, p.outlineVariant.mulAlpha(0.42f), false);
    }

    // App slots (pinned + unpinned running)
    for (int i = 0; i < totalSlots; ++i) {
        const DisplayEntry& item = L.entries[static_cast<size_t>(i)];
        const Rect& sr = L.slots[static_cast<size_t>(i)];
        const int winCount = static_cast<int>(item.hwnds.size());
        float hov = (static_cast<size_t>(i) < slotHoverAnims_.size())
            ? slotHoverAnims_[static_cast<size_t>(i)] : 0.0f;

        float sc = 1.0f + 0.10f * hov;
        Color baseBg = item.active
            ? p.primaryContainer.mulAlpha(0.58f)
            : (item.running ? p.surfaceContainerHigh.mulAlpha(0.72f) : Color::transparent());
        Color slotBg = Color::lerp(baseBg, p.primaryContainer, hov);

        ctx.pushScale(sc, sc, sr.centerX(), sr.centerY());
        ctx.fillRoundedRect(sr, 12.0f, slotBg);
        if (hov > 0.04f || item.active) {
            float ringA = item.active ? std::max(0.28f, 0.40f * hov) : (0.35f * hov);
            ctx.strokeRoundedRect(sr.inset(0.5f), 11.5f, 1.0f, p.primary.mulAlpha(ringA));
        }

        const float iconInset = clampf(sr.w * 0.16f, 4.0f, 9.0f);
        Rect iconR = sr.inset(iconInset);
        if (item.iconHandle) {
            ctx.drawHIcon(item.iconHandle, iconR, 1.0f);
        } else {
            ctx.fillCircle(sr.centerX(), sr.centerY(), sr.w * 0.34f,
                           Color::lerp(p.surfaceContainerHighest, p.primary.mulAlpha(0.28f), hov));
            ctx.drawText(monogramFor(item.name), iconR, clampf(sr.w * 0.34f, 11.0f, 18.0f), FontWeight::Bold,
                         Color::lerp(p.onSurfaceVariant, p.onPrimaryContainer, hov),
                         HAlign::Center, VAlign::Center, FontFamily::Sans, false, false);
        }

        // Crisp multi-window count badge at bottom-right of slot when >= 2 windows open
        if (state.config.dockShowWindowCount && winCount >= 2) {
            wchar_t badgeBuf[8]{};
            if (winCount > 9) std::swprintf(badgeBuf, 8, L"9+");
            else std::swprintf(badgeBuf, 8, L"%d", winCount);

            float bw = (winCount > 9) ? 18.0f : 15.0f;
            float bh = 15.0f;
            Rect br = { sr.right() - bw + 2.0f, sr.bottom() - bh + 2.0f, bw, bh };
            ctx.fillRoundedRect(br.expanded(1.2f), (bh + 2.4f) * 0.5f, bg);
            ctx.fillRoundedRect(br, bh * 0.5f, item.active ? p.primary : p.surfaceContainerHighest);
            ctx.drawText(badgeBuf, br, 9.0f, FontWeight::Bold,
                         item.active ? p.onPrimary : p.onSurface,
                         HAlign::Center, VAlign::Center, FontFamily::Mono, false, true);
        }

        ctx.popTransform();

        // Windows taskbar-style running indicator pills on right edge of slot
        if (item.running) {
            Color pillCol = item.active ? p.primary : p.onSurfaceVariant.mulAlpha(0.78f);
            float px = L.panel.right() - 5.5f;
            float pw = 3.5f;

            if (winCount <= 1) {
                float dotH = 10.0f + 6.0f * hov;
                ctx.fillRoundedRect({ px, sr.centerY() - dotH * 0.5f, pw, dotH }, pw * 0.5f, pillCol);
            } else if (winCount == 2) {
                float dotH = 8.0f + 1.5f * hov;
                float gap = 3.0f;
                float topY = sr.centerY() - dotH - gap * 0.5f;
                ctx.fillRoundedRect({ px, topY, pw, dotH }, pw * 0.5f, pillCol);
                ctx.fillRoundedRect({ px, topY + dotH + gap, pw, dotH }, pw * 0.5f,
                                    item.active ? pillCol.mulAlpha(0.72f) : pillCol.mulAlpha(0.65f));
            } else {
                float dotH = 6.0f + 0.8f * hov;
                float gap = 2.6f;
                float totalPillH = dotH * 3.0f + gap * 2.0f;
                float topY = sr.centerY() - totalPillH * 0.5f;
                for (int k = 0; k < 3; ++k) {
                    float a = (k == 0 || item.active) ? (1.0f - 0.14f * k) : (0.72f - 0.12f * k);
                    ctx.fillRoundedRect({ px, topY + k * (dotH + gap), pw, dotH },
                                        pw * 0.5f, pillCol.mulAlpha(a));
                }
            }
        }
    }

    // Divider above '+' pin button
    if (totalSlots > 0) {
        ctx.fillLine({ L.pinDivider.x, L.pinDivider.y }, { L.pinDivider.right(), L.pinDivider.y },
                     1.0f, p.outlineVariant.mulAlpha(0.36f), false);
    }

    // '+' Pin active window button
    {
        Color pinBg = Color::lerp(p.surfaceContainerHigh, p.primaryContainer, pinHoverAnim_);
        Color pinFg = Color::lerp(p.onSurfaceVariant, p.onPrimaryContainer, pinHoverAnim_);
        ctx.fillCircle(L.pinBtn.centerX(), L.pinBtn.centerY(), L.pinBtn.w * 0.5f, pinBg);
        float cx = L.pinBtn.centerX();
        float cy = L.pinBtn.centerY();
        ctx.fillLine({ cx - 5.5f, cy }, { cx + 5.5f, cy }, 1.8f, pinFg);
        ctx.fillLine({ cx, cy - 5.5f }, { cx, cy + 5.5f }, 1.8f, pinFg);
    }

    // Multi-window flyout OR single-line tooltip pill
    if (L.flyout.valid && flyoutAlpha_ > 0.01f) {
        drawFlyout(ctx, L, state);
    } else if (state.config.dockShowTooltips && activeTooltipSlot_ >= 0 && activeTooltipSlot_ < totalSlots) {
        const DisplayEntry& item = L.entries[static_cast<size_t>(activeTooltipSlot_)];
        std::wstring badge;
        if (item.isPinned) {
            wchar_t keyBuf[16]{};
            std::swprintf(keyBuf, 16, L"Win+%d", item.pinnedIndex + 1);
            badge = keyBuf;
        } else if (item.active) {
            badge = L"Active";
        } else if (item.running) {
            badge = L"Running";
        }
        std::wstring label = item.name.empty() ? L"App" : item.name;
        drawTooltip(ctx, L.slots[static_cast<size_t>(activeTooltipSlot_)], label, badge,
                    tooltipAlpha_, state);
    } else if (state.config.dockShowTooltips && activeTooltipSlot_ == -2) {
        drawTooltip(ctx, L.pinBtn, L"Pin active app", L"", tooltipAlpha_, state);
    }

    ctx.popOpacity();
}

bool DockModule::onMouseMove(float x, float y, const AppState& state) {
    if (!isVisibleOrAnimating()) return false;
    DockLayout L = computeLayout(state);
    const int totalSlots = static_cast<int>(L.entries.size());

    int nextSlot = -1;
    bool nextPin = false;
    bool nextInFlyout = false;
    int nextRow = -1;
    bool nextClose = false;
    bool nextNewBtn = false;

    // 1. Check active flyout and bridge first so crossing the gap never dismisses it
    if (L.flyout.valid) {
        if (L.flyout.rect.contains(x, y)) {
            nextInFlyout = true;
            if (!L.flyout.newBtn.empty() && L.flyout.newBtn.expanded(2.0f).contains(x, y)) {
                nextNewBtn = true;
            }
            for (int r = 0; r < L.flyout.visibleCount; ++r) {
                if (L.flyout.rows[static_cast<size_t>(r)].contains(x, y)) {
                    nextRow = r;
                    if (L.flyout.closeBtns[static_cast<size_t>(r)].expanded(3.0f).contains(x, y)) {
                        nextClose = true;
                    }
                    break;
                }
            }
        } else if (L.flyout.bridge.contains(x, y)) {
            nextInFlyout = true;
            nextSlot = L.flyout.entryIndex;
        }
    }

    // 2. Check dock panel slots and pin button
    if (!nextInFlyout) {
        for (int i = 0; i < totalSlots; ++i) {
            if (L.slots[static_cast<size_t>(i)].expanded(3.0f).contains(x, y)) {
                nextSlot = i;
                break;
            }
        }
        if (nextSlot < 0 && L.pinBtn.expanded(3.0f).contains(x, y)) {
            nextPin = true;
        }
    }

    bool changed = (nextSlot != hoverSlot_) ||
                   (nextPin != hoverPinBtn_) ||
                   (nextInFlyout != hoverInsideFlyout_) ||
                   (nextRow != flyoutHoverRow_) ||
                   (nextClose != flyoutHoverClose_) ||
                   (nextNewBtn != flyoutHoverNewBtn_);

    hoverSlot_ = nextSlot;
    hoverPinBtn_ = nextPin;
    hoverInsideFlyout_ = nextInFlyout;
    flyoutHoverRow_ = nextRow;
    flyoutHoverClose_ = nextClose;
    flyoutHoverNewBtn_ = nextNewBtn;

    // 3. Auto-open / switch / close multi-window flyout on hover
    if (nextSlot >= 0 && nextSlot < totalSlots) {
        const DisplayEntry& e = L.entries[static_cast<size_t>(nextSlot)];
        if (e.hwnds.size() >= 2) {
            if (!flyoutOpen_ || flyoutKey_ != e.key) {
                flyoutOpen_ = true;
                flyoutKey_ = e.key;
                flyoutHoverRow_ = -1;
                flyoutHoverClose_ = false;
                flyoutHoverNewBtn_ = false;
                changed = true;
            }
        } else if (flyoutOpen_) {
            flyoutOpen_ = false;
            flyoutKey_.clear();
            changed = true;
        }
    } else if (!nextInFlyout && flyoutOpen_) {
        flyoutOpen_ = false;
        flyoutKey_.clear();
        changed = true;
    }

    return changed;
}

void DockModule::onMouseLeave() {
    hoverSlot_ = -1;
    hoverPinBtn_ = false;
    hoverInsideFlyout_ = false;
    flyoutOpen_ = false;
    flyoutKey_.clear();
    flyoutHoverRow_ = -1;
    flyoutHoverClose_ = false;
    flyoutHoverNewBtn_ = false;
}

bool DockModule::onMouseDown(float x, float y, int button, const AppState& state) {
    if (!isVisibleOrAnimating()) return false;
    DockLayout L = computeLayout(state);
    const int totalSlots = static_cast<int>(L.entries.size());

    // 1. Flyout clicks
    if (L.flyout.valid && L.flyout.rect.contains(x, y)) {
        const DisplayEntry& entry = L.entries[static_cast<size_t>(L.flyout.entryIndex)];
        if (button == 0) {
            if (entry.isPinned && !L.flyout.newBtn.empty() && L.flyout.newBtn.expanded(2.0f).contains(x, y)) {
                flyoutOpen_ = false;
                flyoutKey_.clear();
                hoverInsideFlyout_ = false;
                state.emit(Action::launchApp(entry.path, entry.args));
                return true;
            }
            for (int r = 0; r < L.flyout.visibleCount; ++r) {
                if (!L.flyout.rows[static_cast<size_t>(r)].contains(x, y)) continue;
                HWND hw = entry.hwnds[static_cast<size_t>(r)];
                if (L.flyout.closeBtns[static_cast<size_t>(r)].expanded(3.0f).contains(x, y)) {
                    state.emit(Action::closeWindow(hw));
                    return true;
                }
                flyoutOpen_ = false;
                flyoutKey_.clear();
                hoverInsideFlyout_ = false;
                state.emit(Action::switchToWindow(hw));
                return true;
            }
        }
        return true;
    }

    // 2. Slot clicks
    for (int i = 0; i < totalSlots; ++i) {
        if (!L.slots[static_cast<size_t>(i)].expanded(3.0f).contains(x, y)) continue;
        const DisplayEntry& entry = L.entries[static_cast<size_t>(i)];

        if (button == 0) {
            // Multiple windows open -> always show window picker flyout like Windows taskbar
            if (entry.hwnds.size() >= 2) {
                flyoutOpen_ = true;
                flyoutKey_ = entry.key;
                flyoutHoverRow_ = -1;
                flyoutHoverClose_ = false;
                flyoutHoverNewBtn_ = false;
                return true;
            }
            if (entry.isPinned) {
                Action a;
                a.kind = ActionKind::LaunchOrFocusDock;
                a.intVal = entry.pinnedIndex;
                state.emit(a);
                return true;
            }
            if (!entry.hwnds.empty()) {
                state.emit(Action::switchToWindow(entry.hwnds[0]));
                return true;
            }
            return false;
        }

        if (button == 1) {
            if (entry.isPinned) {
                Action a;
                a.kind = ActionKind::UnpinFromDock;
                a.intVal = entry.pinnedIndex;
                state.emit(a);
                state.emit(Action::pushToast(L"Unpinned from Dock", entry.name, ToastKind::Info));
                return true;
            }
            if (!entry.path.empty()) {
                Action a;
                a.kind = ActionKind::PinToDock;
                a.strVal = entry.path;
                a.strVal2 = entry.name;
                state.emit(a);
                return true;
            }
        }
        return false;
    }

    // 3. '+' Pin active window button
    if (button == 0 && L.pinBtn.expanded(3.0f).contains(x, y)) {
        state.emit(Action::simple(ActionKind::PinActiveWindowToDock));
        return true;
    }

    return false;
}

} // namespace winlite
