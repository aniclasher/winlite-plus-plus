#include "controlcenter.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace winlite {
namespace {

inline constexpr wchar_t kNightLightGlyph = L'\uEC8A'; // BlueLight glyph (verified in Win10 segmdl2.ttf)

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
    // Smooth M3 expressive fast spatial overshoot approximation
    t = clamp01(t);
    const float c1 = 1.35f;
    const float c3 = c1 + 1.0f;
    float u = t - 1.0f;
    return 1.0f + c3 * u * u * u + c1 * u * u;
}

inline float effectiveBorder(const AppState& state) noexcept {
    return (state.config.borderEnabled && !state.fullscreenHidden) ? state.config.borderThickness : 0.0f;
}

std::wstring formatUptime(uint64_t secs) {
    uint64_t days = secs / 86400;
    uint64_t hours = (secs % 86400) / 3600;
    uint64_t mins = (secs % 3600) / 60;
    wchar_t buf[64]{};
    if (days > 0) {
        std::swprintf(buf, 64, L"Up %llud %lluh",
                      static_cast<unsigned long long>(days),
                      static_cast<unsigned long long>(hours));
    } else if (hours > 0) {
        std::swprintf(buf, 64, L"Up %lluh %llum",
                      static_cast<unsigned long long>(hours),
                      static_cast<unsigned long long>(mins));
    } else {
        std::swprintf(buf, 64, L"Up %llum", static_cast<unsigned long long>(mins));
    }
    return buf;
}

std::wstring formatPercent(float v01) {
    int pct = static_cast<int>(clamp01(v01) * 100.0f + 0.5f);
    wchar_t buf[16]{};
    std::swprintf(buf, 16, L"%d%%", pct);
    return buf;
}

wchar_t volumeGlyph(float vol, bool muted) noexcept {
    if (muted || vol <= 0.001f) return icons::Mute;
    if (vol < 0.34f) return icons::Volume1;
    if (vol < 0.67f) return icons::Volume2;
    return icons::Volume3;
}

} // namespace

void ControlCenterModule::openNetworkMenu(bool open) noexcept {
    if (inNetworkMenu_ != open) {
        inNetworkMenu_ = open;
        hover_ = {};
        dragging_ = HitKind::None;
        if (open) {
            netScrollY_ = 0.0f;
            netScrollTarget_ = 0.0f;
        }
    }
}

ControlCenterModule::LayoutRects ControlCenterModule::computeLayout(const AppState& state) const {
    LayoutRects L{};
    const float pad = 16.0f;
    const float gap = 8.0f;
    const float innerW = kWidth - pad * 2.0f;

    float y = 14.0f;

    // Header
    L.header = { pad, y, innerW, 42.0f };
    L.avatar = { pad, y + 1.0f, 40.0f, 40.0f };
    L.exitBtn = { pad + innerW - 32.0f, y + 5.0f, 32.0f, 32.0f };
    L.settingsBtn = { L.exitBtn.x - 38.0f, y + 5.0f, 32.0f, 32.0f };
    y += 42.0f + 12.0f;

    // 2x4 Quick Settings Toggle Grid (4 rows x 2 cols)
    const float tileW = (innerW - gap) * 0.5f;
    const float tileH = 44.0f;
    for (int i = 0; i < kTileCount; ++i) {
        int row = i / 2;
        int col = i % 2;
        L.tiles[i] = {
            pad + static_cast<float>(col) * (tileW + gap),
            y + static_cast<float>(row) * (tileH + gap),
            tileW,
            tileH
        };
    }
    y += 4.0f * tileH + 3.0f * gap + 12.0f;

    // Sliders Card
    const bool hasBright = state.sys.brightnessSupported;
    const float cardH = hasBright ? 84.0f : 64.0f;
    L.slidersCard = { pad, y, innerW, cardH };

    // Volume row
    const float volRowY = y + 8.0f;
    const float rowH = 30.0f;
    L.muteBtn = { pad + 10.0f, volRowY + 1.0f, 28.0f, 28.0f };
    const float pctW = 38.0f;
    const float trackX = L.muteBtn.right() + 8.0f;
    const float trackW = (L.slidersCard.right() - 12.0f - pctW - 6.0f) - trackX;
    L.volumeHit = { trackX - 4.0f, volRowY, trackW + 8.0f, rowH };
    L.volumeTrack = { trackX, volRowY + (rowH - 10.0f) * 0.5f, trackW, 10.0f };

    if (hasBright) {
        const float bRowY = y + 45.0f;
        L.brightnessIcon = { pad + 10.0f, bRowY + 1.0f, 28.0f, 28.0f };
        L.brightnessHit = { trackX - 4.0f, bRowY, trackW + 8.0f, rowH };
        L.brightnessTrack = { trackX, bRowY + (rowH - 10.0f) * 0.5f, trackW, 10.0f };
        L.brightnessUnavailableStrip = {};
    } else {
        L.brightnessIcon = { pad + 12.0f, y + 41.0f, 16.0f, 16.0f };
        L.brightnessHit = {};
        L.brightnessTrack = {};
        L.brightnessUnavailableStrip = { pad + 10.0f, y + 40.0f, innerW - 20.0f, 20.0f };
    }
    y += cardH + 10.0f;

    // Autostart Toggle Strip
    L.autoStartStrip = { pad, y, innerW, 40.0f };
    L.autoStartToggleBtn = { L.autoStartStrip.right() - 62.0f, y + 7.0f, 54.0f, 26.0f };
    y += 40.0f + 10.0f;

    // Theme / Wallpaper Footer Strip
    L.footerStrip = { pad, y, innerW, 40.0f };
    L.themeToggleBtn = { L.footerStrip.right() - 62.0f, y + 7.0f, 54.0f, 26.0f };
    L.wallRefreshBtn = { L.themeToggleBtn.x - 34.0f, y + 5.0f, 30.0f, 30.0f };
    y += 40.0f + 14.0f;

    L.w = kWidth;
    L.h = y;

    // ========================================================================
    // Network Submenu Layout (shares identical drawer frame)
    // ========================================================================
    L.netBackBtn = { pad, 16.0f, 32.0f, 32.0f };
    float toggleW = state.sys.wifiAvailable ? 54.0f : 62.0f;
    L.netWifiToggle = { pad + innerW - toggleW, 19.0f, toggleW, 26.0f };
    L.netRefreshBtn = { L.netWifiToggle.x - 36.0f, 17.0f, 30.0f, 30.0f };

    L.netFooterBtn = { pad, L.h - 14.0f - 38.0f, innerW, 38.0f };
    const float listTop = 62.0f;
    const float listBottom = L.netFooterBtn.y - 10.0f;
    L.netListRect = { pad, listTop, innerW, std::max(40.0f, listBottom - listTop) };

    const float netRowH = 54.0f;
    const float netRowGap = 7.0f;
    float ny = 0.0f;
    L.netRows.reserve(state.networks.size());
    for (size_t i = 0; i < state.networks.size(); ++i) {
        L.netRows.push_back({ static_cast<int>(i), { 0.0f, ny, innerW, netRowH } });
        ny += netRowH + netRowGap;
    }
    if (!state.networks.empty()) ny -= netRowGap;
    L.netContentH = ny;
    L.netMaxScroll = std::max(0.0f, L.netContentH - L.netListRect.h);

    return L;
}

Rect ControlCenterModule::getBounds(const AppState& state) const {
    LayoutRects L = computeLayout(state);
    float b = effectiveBorder(state);
    return {
        state.monitorW - b - L.w,
        state.monitorH - b - L.h,
        L.w,
        L.h
    };
}

void ControlCenterModule::layout(const AppState& state) {
    LayoutRects L = computeLayout(state);
    cachedW_ = L.w;
    cachedH_ = L.h;
    netScrollTarget_ = clampf(netScrollTarget_, 0.0f, L.netMaxScroll);
    netScrollY_ = clampf(netScrollY_, 0.0f, L.netMaxScroll);
}

void ControlCenterModule::onOpen(const AppState& state) {
    open_ = true;
    openAnim_ = 0.0f;
    hover_ = {};
    dragging_ = HitKind::None;
    firstSync_ = true;
    netMenuT_ = inNetworkMenu_ ? 1.0f : 0.0f;
    layout(state);
}

void ControlCenterModule::onClose() {
    open_ = false;
    hover_ = {};
    dragging_ = HitKind::None;
    inNetworkMenu_ = false;
    netMenuT_ = 0.0f;
    netScrollY_ = 0.0f;
    netScrollTarget_ = 0.0f;
}

bool ControlCenterModule::update(float dt, const AppState& state) {
    dt = clampf(dt, 0.0005f, 0.05f);
    const float scale = (state.config.animScale > 0.05f) ? state.config.animScale : 1.0f;
    const float spFast = 18.0f / scale;
    const float spMed = 13.0f / scale;

    std::array<bool, kTileCount> tileActive = {
        state.sys.netConnected || state.sys.wifiEnabled,
        state.sys.btEnabled,
        state.isDark,
        state.dnd,
        state.keepAwake,
        state.taskbarHidden,
        state.config.borderEnabled,
        state.sys.nightLightEnabled,
    };

    if (firstSync_) {
        firstSync_ = false;
        volAnim_ = clamp01(state.audio.volume);
        brightAnim_ = clamp01(state.sys.brightnessPercent / 100.0f);
        muteAnim_ = state.audio.muted ? 1.0f : 0.0f;
        themePillAnim_ = state.isDark ? 1.0f : 0.0f;
        autoStartPillAnim_ = state.autoStart ? 1.0f : 0.0f;
        netWifiToggleAnim_ = state.sys.wifiEnabled ? 1.0f : 0.0f;
        for (int i = 0; i < kTileCount; ++i) {
            tileActiveAnim_[i] = tileActive[i] ? 1.0f : 0.0f;
        }
    }

    bool animating = false;
    if (open_) {
        animating |= stepToward(openAnim_, 1.0f, dt, 14.0f / scale, 0.002f);
    }

    // Main <-> Network submenu slide transition
    animating |= stepToward(netMenuT_, inNetworkMenu_ ? 1.0f : 0.0f, dt, 16.0f / scale, 0.002f);

    // Network submenu animations
    LayoutRects L = computeLayout(state);
    netScrollTarget_ = clampf(netScrollTarget_, 0.0f, L.netMaxScroll);
    animating |= stepToward(netScrollY_, netScrollTarget_, dt, 18.0f / scale, 0.25f);
    animating |= stepToward(netWifiToggleAnim_, state.sys.wifiEnabled ? 1.0f : 0.0f, dt, spMed);
    animating |= stepToward(netBackHoverAnim_, hover_.kind == HitKind::NetBackBtn ? 1.0f : 0.0f, dt, spFast);
    animating |= stepToward(netRefreshHoverAnim_, hover_.kind == HitKind::NetRefreshBtn ? 1.0f : 0.0f, dt, spFast);
    animating |= stepToward(netFooterHoverAnim_, hover_.kind == HitKind::NetSettingsFooter ? 1.0f : 0.0f, dt, spFast);
    if (stepToward(netRefreshSpinDeg_, netRefreshSpinTargetDeg_, dt, 10.0f / scale, 0.5f)) {
        animating = true;
    } else {
        netRefreshSpinDeg_ = std::fmod(netRefreshSpinDeg_, 360.0f);
        netRefreshSpinTargetDeg_ = netRefreshSpinDeg_;
    }

    // Sliders & mute
    if (dragging_ != HitKind::VolumeSlider) {
        animating |= stepToward(volAnim_, clamp01(state.audio.volume), dt, spFast);
    }
    if (dragging_ != HitKind::BrightnessSlider) {
        animating |= stepToward(brightAnim_, clamp01(state.sys.brightnessPercent / 100.0f), dt, spFast);
    }
    animating |= stepToward(muteAnim_, state.audio.muted ? 1.0f : 0.0f, dt, spMed);

    float volThumbTarget = (dragging_ == HitKind::VolumeSlider) ? 1.32f
                         : (hover_.kind == HitKind::VolumeSlider ? 1.15f : 1.0f);
    float brightThumbTarget = (dragging_ == HitKind::BrightnessSlider) ? 1.32f
                            : (hover_.kind == HitKind::BrightnessSlider ? 1.15f : 1.0f);
    animating |= stepToward(volThumbScale_, volThumbTarget, dt, spFast, 0.004f);
    animating |= stepToward(brightThumbScale_, brightThumbTarget, dt, spFast, 0.004f);

    // Theme toggle, autostart toggle & refresh icon spin
    animating |= stepToward(themePillAnim_, state.isDark ? 1.0f : 0.0f, dt, spMed);
    animating |= stepToward(autoStartPillAnim_, state.autoStart ? 1.0f : 0.0f, dt, spMed);
    animating |= stepToward(autoStartHoverAnim_, hover_.kind == HitKind::AutoStartToggle ? 1.0f : 0.0f, dt, spFast);
    if (stepToward(refreshSpinDeg_, refreshSpinTargetDeg_, dt, 10.0f / scale, 0.5f)) {
        animating = true;
    } else {
        refreshSpinDeg_ = std::fmod(refreshSpinDeg_, 360.0f);
        refreshSpinTargetDeg_ = refreshSpinDeg_;
    }

    // Tile active & hover animations
    for (int i = 0; i < kTileCount; ++i) {
        animating |= stepToward(tileActiveAnim_[i], tileActive[i] ? 1.0f : 0.0f, dt, spMed);
        float hTarget = (hover_.kind == HitKind::Tile && hover_.index == i) ? 1.0f : 0.0f;
        animating |= stepToward(tileHoverAnim_[i], hTarget, dt, spFast);
    }

    animating |= stepToward(settingsHoverAnim_, hover_.kind == HitKind::SettingsBtn ? 1.0f : 0.0f, dt, spFast);
    animating |= stepToward(exitHoverAnim_, hover_.kind == HitKind::ExitBtn ? 1.0f : 0.0f, dt, spFast);
    animating |= stepToward(muteHoverAnim_, hover_.kind == HitKind::MuteBtn ? 1.0f : 0.0f, dt, spFast);
    animating |= stepToward(refreshHoverAnim_, hover_.kind == HitKind::WallRefreshBtn ? 1.0f : 0.0f, dt, spFast);
    animating |= stepToward(themeBtnHoverAnim_, hover_.kind == HitKind::ThemeToggleBtn ? 1.0f : 0.0f, dt, spFast);

    return animating;
}

void ControlCenterModule::drawSignalBars(RenderCtx& ctx, float x, float cy, int signalPct,
                                         const Color& activeCol, const Color& inactiveCol) const {
    const float barW = 3.0f;
    const float barGap = 2.0f;
    const float heights[4] = { 4.5f, 7.5f, 10.5f, 13.5f };
    int filled = 0;
    if (signalPct >= 75) filled = 4;
    else if (signalPct >= 50) filled = 3;
    else if (signalPct >= 25) filled = 2;
    else if (signalPct > 0) filled = 1;

    float baseBottom = cy + 6.5f;
    for (int i = 0; i < 4; ++i) {
        float h = heights[i];
        Rect br = { x + static_cast<float>(i) * (barW + barGap), baseBottom - h, barW, h };
        ctx.fillRoundedRect(br, 1.5f, (i < filled) ? activeCol : inactiveCol);
    }
}

void ControlCenterModule::renderMainView(RenderCtx& ctx, const LayoutRects& L, const AppState& state) {
    const Palette& p = state.palette;

    // ========================================================================
    // Header: User Avatar + Name/Computer/Uptime + Admin Badge + Settings/Exit
    // ========================================================================
    {
        ctx.fillCircle(L.avatar.centerX(), L.avatar.centerY(), 20.0f, p.primaryContainer);
        ctx.strokeCircle(L.avatar.centerX(), L.avatar.centerY(), 20.0f, 1.0f, p.primary.mulAlpha(0.40f));
        ctx.drawIconGlyph(icons::User, L.avatar, 18.0f, p.onPrimaryContainer);

        std::wstring user = state.sys.userName.empty() ? L"User" : state.sys.userName;
        const float textX = L.avatar.right() + 12.0f;
        const float maxTextW = L.settingsBtn.x - textX - 8.0f;

        Vec2 userSz = ctx.measureText(user, 14.0f, FontWeight::SemiBold, FontFamily::Sans);
        bool isElevated = hasElevatedOverride_ ? elevatedOverride_ : state.isElevated;
        float badgeReserve = isElevated ? 58.0f : 0.0f;
        float userDrawW = std::min(userSz.x + 2.0f, std::max(40.0f, maxTextW - badgeReserve));
        Rect userRect = { textX, L.header.y + 3.0f, userDrawW, 20.0f };
        ctx.drawText(user, userRect, 14.0f, FontWeight::SemiBold, p.onSurface,
                     HAlign::Left, VAlign::Center, FontFamily::Sans, true, false);

        if (isElevated) {
            Rect badge = { userRect.right() + 6.0f, L.header.y + 5.0f, 50.0f, 17.0f };
            if (badge.right() <= L.settingsBtn.x - 4.0f) {
                ctx.fillRoundedRect(badge, 8.5f, p.primaryContainer);
                ctx.strokeRoundedRect(badge, 8.5f, 1.0f, p.primary.mulAlpha(0.45f));
                ctx.fillCircle(badge.x + 9.0f, badge.centerY(), 3.0f, p.primary);
                ctx.drawText(L"Admin", { badge.x + 15.0f, badge.y, badge.w - 18.0f, badge.h },
                             9.5f, FontWeight::SemiBold, p.onPrimaryContainer,
                             HAlign::Left, VAlign::Center, FontFamily::Sans, false, false);
            }
        }

        std::wstring sub;
        if (!state.sys.computerName.empty()) {
            sub = state.sys.computerName + L"  \u2022  ";
        }
        sub += formatUptime(state.sys.uptimeSeconds);
        ctx.drawText(sub, { textX, L.header.y + 23.0f, maxTextW, 16.0f },
                     11.0f, FontWeight::Regular, p.onSurfaceVariant,
                     HAlign::Left, VAlign::Center, FontFamily::Sans, true, true);

        Color setBg = Color::lerp(p.surfaceContainerHigh, p.surfaceContainerHighest, settingsHoverAnim_);
        ctx.fillCircle(L.settingsBtn.centerX(), L.settingsBtn.centerY(), 16.0f, setBg);
        ctx.drawIconGlyph(icons::Settings, L.settingsBtn, 14.0f,
                          Color::lerp(p.onSurfaceVariant, p.onSurface, settingsHoverAnim_));

        Color exitBg = Color::lerp(p.surfaceContainerHigh, p.error.withAlpha(0.24f), exitHoverAnim_);
        ctx.fillCircle(L.exitBtn.centerX(), L.exitBtn.centerY(), 16.0f, exitBg);
        ctx.drawIconGlyph(icons::Power, L.exitBtn, 14.0f,
                          Color::lerp(p.onSurfaceVariant, p.error, exitHoverAnim_));
    }

    // ========================================================================
    // 2x4 Quick Settings Toggle Pills
    // ========================================================================
    struct TileSpec {
        wchar_t glyph;
        std::wstring title;
        std::wstring sub;
        bool isNetwork = false;
        bool isNightLight = false;
    };

    std::wstring netTitle = (state.sys.netConnected && !state.sys.netIsWifi) ? L"Ethernet" : L"Wi-Fi";
    std::wstring netSub = !state.sys.netConnected
        ? (state.sys.wifiEnabled ? L"On" : L"Off")
        : (state.sys.netName.empty() ? L"Connected" : state.sys.netName);

    std::array<TileSpec, kTileCount> specs = {{
        { (state.sys.netConnected && !state.sys.netIsWifi) ? icons::Ethernet
            : (state.sys.netConnected || state.sys.wifiEnabled ? icons::Wifi : icons::WifiOff),
          netTitle, netSub, true, false },
        { icons::Bluetooth, L"Bluetooth",
          state.sys.btEnabled ? L"On" : (state.sys.btAvailable ? L"Off" : L"Settings"), false, false },
        { state.isDark ? icons::DarkMode : icons::LightMode,
          state.isDark ? L"Dark Mode" : L"Light Mode",
          state.isDark ? L"Dark" : L"Light", false, false },
        { state.dnd ? icons::BellOff : icons::Bell, L"DND",
          state.dnd ? L"Silent" : L"Off", false, false },
        { icons::Timer, L"Keep Awake",
          state.keepAwake ? L"Active" : L"Off", false, false },
        { icons::Taskbar,
          state.taskbarHidden ? L"Bar Hidden" : L"Hide Bar",
          state.taskbarHidden ? L"Hidden" : L"Visible", false, false },
        { icons::Border, L"Border",
          state.config.borderEnabled ? L"On" : L"Off", false, false },
        { kNightLightGlyph, L"Night Light",
          !state.sys.nightLightSupported ? L"N/A" : (state.sys.nightLightEnabled ? L"On" : L"Off"),
          false, true },
    }};

    for (int i = 0; i < kTileCount; ++i) {
        const Rect& tr = L.tiles[i];
        const float act = tileActiveAnim_[i];
        const float hov = tileHoverAnim_[i];

        // Warm amber-tertiary tint for Night Light when active
        Color activeContainer = specs[i].isNightLight
            ? Color::lerp(p.primaryContainer,
                          state.isDark ? Color::fromHex(0x523E27) : Color::fromHex(0xFFE0B2), 0.72f)
            : p.primaryContainer;
        Color activeAccent = specs[i].isNightLight
            ? (state.isDark ? Color::fromHex(0xFFBE76) : Color::fromHex(0x9E5A00))
            : p.primary;
        Color activeFg = specs[i].isNightLight
            ? (state.isDark ? Color::fromHex(0xFFE8C8) : Color::fromHex(0x3D2200))
            : p.onPrimaryContainer;

        Color offBg = Color::lerp(p.surfaceContainerHigh, p.surfaceContainerHighest, hov);
        Color onBg = Color::lerp(activeContainer, Color::lerp(activeContainer, activeAccent, 0.16f), hov);
        Color bg = Color::lerp(offBg, onBg, act);
        Color fg = Color::lerp(p.onSurface, activeFg, act);
        Color subFg = Color::lerp(p.onSurfaceVariant, activeFg.mulAlpha(0.82f), act);

        ctx.fillRoundedRect(tr, 16.0f, bg);
        if (act > 0.02f) {
            ctx.strokeRoundedRect(tr.inset(0.5f), 15.5f, 1.0f, activeAccent.mulAlpha(0.32f * act));
        }

        Rect iconBox = { tr.x + 10.0f, tr.centerY() - 14.0f, 28.0f, 28.0f };
        Color iconBg = Color::lerp(p.surfaceContainerHighest.mulAlpha(0.6f),
                                   activeAccent.mulAlpha(0.22f), act);
        ctx.fillCircle(iconBox.centerX(), iconBox.centerY(), 13.0f, iconBg);
        Color iconFg = Color::lerp(p.onSurfaceVariant, activeAccent, act);
        ctx.drawIconGlyph(specs[i].glyph, iconBox, 13.5f, iconFg);

        float chevronReserve = specs[i].isNetwork ? 16.0f : 0.0f;
        float tx = iconBox.right() + 9.0f;
        float tw = tr.right() - tx - 8.0f - chevronReserve;
        ctx.drawText(specs[i].title, { tx, tr.y + 6.0f, tw, 17.0f },
                     12.0f, FontWeight::SemiBold, fg,
                     HAlign::Left, VAlign::Center, FontFamily::Sans, true, false);
        ctx.drawText(specs[i].sub, { tx, tr.y + 22.0f, tw, 15.0f },
                     10.0f, FontWeight::Regular, subFg,
                     HAlign::Left, VAlign::Center, FontFamily::Sans, true, false);

        // Subtle chevron hinting that Network pill opens an in-drawer submenu
        if (specs[i].isNetwork) {
            ctx.drawIconGlyph(icons::ChevronRight,
                              { tr.right() - 20.0f, tr.y, 14.0f, tr.h },
                              9.5f, subFg.mulAlpha(0.85f));
        }
    }

    // ========================================================================
    // Sliders Card (Volume + Brightness)
    // ========================================================================
    ctx.fillRoundedRect(L.slidersCard, 18.0f, p.surfaceContainerLow);
    ctx.strokeRoundedRect(L.slidersCard.inset(0.5f), 17.5f, 1.0f, p.outlineVariant.mulAlpha(0.25f));

    {
        Color muteBg = Color::lerp(
            Color::lerp(Color::transparent(), p.surfaceContainerHighest, muteHoverAnim_),
            p.error.withAlpha(0.22f + 0.12f * muteHoverAnim_),
            muteAnim_);
        ctx.fillCircle(L.muteBtn.centerX(), L.muteBtn.centerY(), 14.0f, muteBg);
        Color muteFg = Color::lerp(
            Color::lerp(p.onSurfaceVariant, p.onSurface, muteHoverAnim_),
            p.error, muteAnim_);
        ctx.drawIconGlyph(volumeGlyph(volAnim_, state.audio.muted), L.muteBtn, 14.0f, muteFg);

        Color fillCol = Color::lerp(p.primary, p.error, muteAnim_);
        float drawVol = clamp01(volAnim_);
        ctx.fillLinearBar(L.volumeTrack, drawVol, p.surfaceContainerHighest, fillCol, 5.0f);

        float thumbX = L.volumeTrack.x + drawVol * L.volumeTrack.w;
        float thumbY = L.volumeTrack.centerY();
        float thumbR = 7.0f * volThumbScale_;
        ctx.fillCircle(thumbX, thumbY, thumbR + 2.0f, fillCol.mulAlpha(0.22f));
        ctx.fillCircle(thumbX, thumbY, thumbR, fillCol);
        ctx.fillCircle(thumbX, thumbY, thumbR * 0.42f, Color::lerp(p.onPrimary, p.onError, muteAnim_));

        Rect pctRect = { L.volumeTrack.right() + 6.0f, L.volumeTrack.y - 8.0f, 38.0f, 26.0f };
        std::wstring pctText = state.audio.muted ? L"Mute" : formatPercent(drawVol);
        ctx.drawText(pctText, pctRect, 11.0f, FontWeight::SemiBold,
                     state.audio.muted ? p.error : p.onSurfaceVariant,
                     HAlign::Right, VAlign::Center, FontFamily::Sans, false, true);
    }

    if (state.sys.brightnessSupported) {
        ctx.drawIconGlyph(icons::Brightness, L.brightnessIcon, 14.0f, p.onSurfaceVariant);

        float drawBr = clamp01(brightAnim_);
        ctx.fillLinearBar(L.brightnessTrack, drawBr, p.surfaceContainerHighest, p.tertiary, 5.0f);

        float thumbX = L.brightnessTrack.x + drawBr * L.brightnessTrack.w;
        float thumbY = L.brightnessTrack.centerY();
        float thumbR = 7.0f * brightThumbScale_;
        ctx.fillCircle(thumbX, thumbY, thumbR + 2.0f, p.tertiary.mulAlpha(0.22f));
        ctx.fillCircle(thumbX, thumbY, thumbR, p.tertiary);
        ctx.fillCircle(thumbX, thumbY, thumbR * 0.42f, p.onTertiary);

        Rect pctRect = { L.brightnessTrack.right() + 6.0f, L.brightnessTrack.y - 8.0f, 38.0f, 26.0f };
        ctx.drawText(formatPercent(drawBr), pctRect, 11.0f, FontWeight::SemiBold,
                     p.onSurfaceVariant, HAlign::Right, VAlign::Center, FontFamily::Sans, false, true);
    } else {
        ctx.drawIconGlyph(icons::Brightness, L.brightnessIcon, 12.5f, p.onSurfaceVariant.mulAlpha(0.55f));
        Rect noteRect = {
            L.brightnessIcon.right() + 8.0f,
            L.brightnessUnavailableStrip.y,
            L.brightnessUnavailableStrip.w - 28.0f,
            L.brightnessUnavailableStrip.h
        };
        ctx.drawText(L"Desktop display \u2022 Hardware brightness N/A",
                     noteRect, 10.5f, FontWeight::Regular, p.onSurfaceVariant.mulAlpha(0.68f),
                     HAlign::Left, VAlign::Center, FontFamily::Sans, true, false);
    }

    // ========================================================================
    // Autostart Toggle Strip
    // ========================================================================
    {
        Color asBg = Color::lerp(p.surfaceContainer, p.surfaceContainerHigh, autoStartHoverAnim_);
        ctx.fillRoundedRect(L.autoStartStrip, 14.0f, asBg);
        if (state.autoStart || autoStartHoverAnim_ > 0.02f) {
            ctx.strokeRoundedRect(L.autoStartStrip.inset(0.5f), 13.5f, 1.0f,
                                  Color::lerp(p.outlineVariant.mulAlpha(0.28f),
                                              p.primary.mulAlpha(0.32f),
                                              autoStartPillAnim_));
        }

        Rect asIconBox = { L.autoStartStrip.x + 9.0f, L.autoStartStrip.centerY() - 12.0f, 24.0f, 24.0f };
        ctx.fillCircle(asIconBox.centerX(), asIconBox.centerY(), 11.5f,
                       Color::lerp(p.surfaceContainerHighest.mulAlpha(0.65f),
                                   p.primary.mulAlpha(0.22f),
                                   autoStartPillAnim_));
        ctx.drawIconGlyph(icons::Play, asIconBox, 10.5f,
                          Color::lerp(p.onSurfaceVariant, p.primary, autoStartPillAnim_));

        float asTextX = asIconBox.right() + 9.0f;
        float asTextW = L.autoStartToggleBtn.x - asTextX - 8.0f;
        ctx.drawText(L"Autostart",
                     { asTextX, L.autoStartStrip.y + 4.0f, asTextW, 17.0f },
                     11.8f, FontWeight::SemiBold, p.onSurface,
                     HAlign::Left, VAlign::Center, FontFamily::Sans, true, false);
        ctx.drawText(state.autoStart ? L"Starts on sign-in" : L"Off",
                     { asTextX, L.autoStartStrip.y + 20.0f, asTextW, 14.0f },
                     9.8f, FontWeight::Regular,
                     state.autoStart ? p.primary : p.onSurfaceVariant,
                     HAlign::Left, VAlign::Center, FontFamily::Sans, true, false);

        ctx.fillPillToggle(L.autoStartToggleBtn, autoStartPillAnim_,
                           Color::lerp(p.surfaceContainerHighest, p.primaryContainer, autoStartHoverAnim_ * 0.4f),
                           p.primaryContainer,
                           p.onSurfaceVariant,
                           p.primary);
    }

    // ========================================================================
    // Theme / Wallpaper Seed Footer Strip
    // ========================================================================
    ctx.fillRoundedRect(L.footerStrip, 14.0f, p.surfaceContainer);

    float dotCx = L.footerStrip.x + 18.0f;
    float dotCy = L.footerStrip.centerY();
    ctx.fillCircle(dotCx, dotCy, 6.5f, p.primary);
    ctx.fillCircle(dotCx + 10.0f, dotCy, 5.5f, p.tertiary);
    ctx.strokeCircle(dotCx + 10.0f, dotCy, 5.5f, 1.2f, p.surfaceContainer);

    std::wstring seedLabel = state.usingWallpaperSeed ? L"Dynamic Wallpaper" : L"Default Palette";
    float labelX = dotCx + 22.0f;
    ctx.drawText(seedLabel,
                 { labelX, L.footerStrip.y, L.wallRefreshBtn.x - labelX - 6.0f, L.footerStrip.h },
                 11.5f, FontWeight::Medium, p.onSurface,
                 HAlign::Left, VAlign::Center, FontFamily::Sans, true, false);

    Color refBg = Color::lerp(p.surfaceContainerHigh, p.primaryContainer, refreshHoverAnim_);
    ctx.fillCircle(L.wallRefreshBtn.centerX(), L.wallRefreshBtn.centerY(), 14.0f, refBg);
    ctx.pushRotate(refreshSpinDeg_, L.wallRefreshBtn.centerX(), L.wallRefreshBtn.centerY());
    ctx.drawIconGlyph(icons::Refresh, L.wallRefreshBtn, 12.5f,
                      Color::lerp(p.onSurfaceVariant, p.onPrimaryContainer, refreshHoverAnim_));
    ctx.popTransform();

    ctx.fillPillToggle(L.themeToggleBtn, themePillAnim_,
                       Color::lerp(p.surfaceContainerHighest, p.primaryContainer, themeBtnHoverAnim_ * 0.4f),
                       p.primaryContainer,
                       p.onSurfaceVariant,
                       p.primary);
    Rect glyphRect = state.isDark
        ? Rect{ L.themeToggleBtn.x + 5.0f, L.themeToggleBtn.y, 18.0f, L.themeToggleBtn.h }
        : Rect{ L.themeToggleBtn.right() - 23.0f, L.themeToggleBtn.y, 18.0f, L.themeToggleBtn.h };
    ctx.drawIconGlyph(state.isDark ? icons::DarkMode : icons::LightMode, glyphRect, 10.5f,
                      state.isDark ? p.onPrimaryContainer : p.onSurfaceVariant);
}

void ControlCenterModule::renderNetworkView(RenderCtx& ctx, const LayoutRects& L, const AppState& state) {
    const Palette& p = state.palette;
    const float pad = 16.0f;

    // Header: Back + Title + Refresh + Wi-Fi Toggle / No Wi-Fi badge
    Color backBg = Color::lerp(p.surfaceContainerHigh, p.surfaceContainerHighest, netBackHoverAnim_);
    ctx.fillCircle(L.netBackBtn.centerX(), L.netBackBtn.centerY(), 16.0f, backBg);
    ctx.drawIconGlyph(icons::ChevronLeft, L.netBackBtn, 13.0f,
                      Color::lerp(p.onSurfaceVariant, p.onSurface, netBackHoverAnim_));

    float titleX = L.netBackBtn.right() + 10.0f;
    float titleW = L.netRefreshBtn.x - titleX - 8.0f;
    ctx.drawText(L"Network", { titleX, 14.0f, titleW, 20.0f },
                 15.0f, FontWeight::SemiBold, p.onSurface,
                 HAlign::Left, VAlign::Center, FontFamily::Sans, false, false);
    std::wstring netStatus = state.sys.netConnected
        ? (state.sys.netName.empty() ? L"Connected" : state.sys.netName)
        : L"Offline";
    ctx.drawText(netStatus, { titleX, 33.0f, titleW, 15.0f },
                 10.5f, FontWeight::Regular, state.sys.netConnected ? p.primary : p.onSurfaceVariant,
                 HAlign::Left, VAlign::Center, FontFamily::Sans, true, false);

    Color refBg = Color::lerp(p.surfaceContainerHigh, p.primaryContainer, netRefreshHoverAnim_);
    ctx.fillCircle(L.netRefreshBtn.centerX(), L.netRefreshBtn.centerY(), 14.5f, refBg);
    ctx.pushRotate(netRefreshSpinDeg_, L.netRefreshBtn.centerX(), L.netRefreshBtn.centerY());
    ctx.drawIconGlyph(icons::Refresh, L.netRefreshBtn, 12.5f,
                      Color::lerp(p.onSurfaceVariant, p.onPrimaryContainer, netRefreshHoverAnim_));
    ctx.popTransform();

    if (state.sys.wifiAvailable) {
        ctx.fillPillToggle(L.netWifiToggle, netWifiToggleAnim_,
                           p.surfaceContainerHighest, p.primaryContainer,
                           p.onSurfaceVariant, p.primary);
    } else {
        ctx.fillRoundedRect(L.netWifiToggle, 13.0f, p.surfaceContainerHigh);
        ctx.drawText(L"No Wi-Fi", L.netWifiToggle, 9.5f, FontWeight::SemiBold,
                     p.onSurfaceVariant.mulAlpha(0.75f),
                     HAlign::Center, VAlign::Center, FontFamily::Sans, false, false);
    }

    // Divider
    ctx.fillLine({ pad, 56.0f }, { L.w - pad, 56.0f }, 1.0f, p.outlineVariant.mulAlpha(0.28f), false);

    // Scrollable Connections List
    ctx.pushClipRect(L.netListRect);

    if (L.netRows.empty()) {
        float cx = L.netListRect.centerX();
        float cy = L.netListRect.centerY() - 12.0f;
        ctx.fillCircle(cx, cy, 26.0f, p.surfaceContainer);
        ctx.drawIconGlyph(icons::WifiOff, { cx - 16.0f, cy - 16.0f, 32.0f, 32.0f },
                          18.0f, p.onSurfaceVariant.mulAlpha(0.7f));
        ctx.drawText(L"No networks found", { L.netListRect.x, cy + 34.0f, L.netListRect.w, 20.0f },
                     13.0f, FontWeight::SemiBold, p.onSurface,
                     HAlign::Center, VAlign::Center, FontFamily::Sans, false, false);
        ctx.drawText(L"Click refresh to scan adapters & Wi-Fi",
                     { L.netListRect.x + 8.0f, cy + 54.0f, L.netListRect.w - 16.0f, 18.0f },
                     10.8f, FontWeight::Regular, p.onSurfaceVariant.mulAlpha(0.78f),
                     HAlign::Center, VAlign::Center, FontFamily::Sans, true, false);
    } else {
        for (const auto& nr : L.netRows) {
            const NetworkConnection& c = state.networks[static_cast<size_t>(nr.stateIdx)];
            Rect row = {
                L.netListRect.x + nr.rect.x,
                L.netListRect.y + nr.rect.y - netScrollY_,
                nr.rect.w,
                nr.rect.h
            };
            if (row.bottom() < L.netListRect.top() - 6.0f ||
                row.top() > L.netListRect.bottom() + 6.0f) {
                continue;
            }

            bool isHover = (hover_.kind == HitKind::NetRow && hover_.index == nr.stateIdx);
            Color rowBg = c.connected
                ? Color::lerp(p.primaryContainer.mulAlpha(0.85f), p.primaryContainer, isHover ? 1.0f : 0.0f)
                : (isHover ? p.surfaceContainerHigh : p.surfaceContainer);
            ctx.fillRoundedRect(row, 14.0f, rowBg);
            if (c.connected) {
                ctx.strokeRoundedRect(row.inset(0.5f), 13.5f, 1.0f, p.primary.mulAlpha(0.40f));
            } else {
                ctx.strokeRoundedRect(row.inset(0.5f), 13.5f, 1.0f,
                                      p.outlineVariant.mulAlpha(isHover ? 0.42f : 0.22f));
            }

            // Icon circle
            Rect iconBox = { row.x + 11.0f, row.centerY() - 15.0f, 30.0f, 30.0f };
            ctx.fillCircle(iconBox.centerX(), iconBox.centerY(), 15.0f,
                           c.connected ? p.primary.mulAlpha(0.22f) : p.surfaceContainerHighest.mulAlpha(0.75f));
            ctx.drawIconGlyph(c.isWifi ? icons::Wifi : icons::Ethernet, iconBox, 14.0f,
                              c.connected ? p.primary : p.onSurfaceVariant);

            // Right indicators reserve
            float rightEdge = row.right() - 12.0f;
            if (c.connected) {
                Rect badge = { rightEdge - 66.0f, row.centerY() - 10.0f, 66.0f, 20.0f };
                ctx.fillRoundedRect(badge, 10.0f, p.primary);
                ctx.drawText(L"Connected", badge, 9.5f, FontWeight::SemiBold, p.onPrimary,
                             HAlign::Center, VAlign::Center, FontFamily::Sans, false, false);
                rightEdge = badge.x - 8.0f;
            } else if (c.isWifi && c.signalPercent > 0) {
                // Signal bars + optional lock icon
                float barsW = 18.0f;
                drawSignalBars(ctx, rightEdge - barsW, row.centerY(), c.signalPercent,
                               p.onSurface, p.surfaceContainerHighest);
                rightEdge -= (barsW + 6.0f);
                if (c.secured) {
                    Rect lockR = { rightEdge - 14.0f, row.centerY() - 8.0f, 14.0f, 16.0f };
                    ctx.drawIconGlyph(icons::Lock, lockR, 9.5f, p.onSurfaceVariant.mulAlpha(0.78f));
                    rightEdge -= 18.0f;
                }
            } else if (c.secured && c.isWifi) {
                Rect lockR = { rightEdge - 14.0f, row.centerY() - 8.0f, 14.0f, 16.0f };
                ctx.drawIconGlyph(icons::Lock, lockR, 9.5f, p.onSurfaceVariant.mulAlpha(0.78f));
                rightEdge -= 18.0f;
            }

            float tx = iconBox.right() + 10.0f;
            float tw = std::max(40.0f, rightEdge - tx - 4.0f);
            Color titleCol = c.connected ? p.onPrimaryContainer : p.onSurface;
            Color detailCol = c.connected ? p.onPrimaryContainer.mulAlpha(0.80f) : p.onSurfaceVariant;

            std::wstring detail = c.detail;
            if (detail.empty()) {
                if (c.isWifi) {
                    wchar_t buf[64]{};
                    std::swprintf(buf, 64, L"%s \u2022 %d%%",
                                  c.secured ? L"Secured" : L"Open", c.signalPercent);
                    detail = buf;
                } else {
                    detail = L"Wired Ethernet";
                }
            }
            ctx.drawText(c.name, { tx, row.y + 9.0f, tw, 18.0f },
                         12.5f, FontWeight::SemiBold, titleCol,
                         HAlign::Left, VAlign::Center, FontFamily::Sans, true, false);
            ctx.drawText(detail, { tx, row.y + 27.0f, tw, 16.0f },
                         10.2f, FontWeight::Regular, detailCol,
                         HAlign::Left, VAlign::Center, FontFamily::Sans, true, true);
        }

        if (L.netMaxScroll > 1.0f) {
            float barX = L.netListRect.right() + 4.0f;
            float barH = L.netListRect.h;
            float thumbH = std::max(24.0f, barH * (barH / L.netContentH));
            float frac = clamp01(netScrollY_ / L.netMaxScroll);
            float thumbY = L.netListRect.y + frac * (barH - thumbH);
            ctx.fillRoundedRect({ barX, L.netListRect.y, 3.5f, barH }, 1.75f,
                                p.surfaceContainerHighest.mulAlpha(0.32f));
            ctx.fillRoundedRect({ barX, thumbY, 3.5f, thumbH }, 1.75f, p.primary.mulAlpha(0.62f));
        }
    }

    ctx.popClipRect();

    // Footer Quick Link: Open Windows Network Settings
    Color footBg = Color::lerp(p.surfaceContainer, p.surfaceContainerHigh, netFooterHoverAnim_);
    ctx.fillRoundedRect(L.netFooterBtn, 14.0f, footBg);
    ctx.strokeRoundedRect(L.netFooterBtn.inset(0.5f), 13.5f, 1.0f,
                          p.outlineVariant.mulAlpha(0.26f + 0.16f * netFooterHoverAnim_));
    ctx.drawIconGlyph(icons::Globe,
                      { L.netFooterBtn.x + 10.0f, L.netFooterBtn.y, 20.0f, L.netFooterBtn.h },
                      12.5f, Color::lerp(p.onSurfaceVariant, p.primary, netFooterHoverAnim_));
    ctx.drawText(L"Open Windows Network Settings",
                 { L.netFooterBtn.x + 36.0f, L.netFooterBtn.y, L.netFooterBtn.w - 64.0f, L.netFooterBtn.h },
                 11.5f, FontWeight::Medium, p.onSurface,
                 HAlign::Left, VAlign::Center, FontFamily::Sans, true, false);
    ctx.drawIconGlyph(icons::ChevronRight,
                      { L.netFooterBtn.right() - 24.0f, L.netFooterBtn.y, 16.0f, L.netFooterBtn.h },
                      10.0f, p.onSurfaceVariant);
}

void ControlCenterModule::render(RenderCtx& ctx, const AppState& state) {
    const LayoutRects L = computeLayout(state);
    const Palette& p = state.palette;
    const float R = clampf(state.config.drawerCornerRadius, 0.0f, 36.0f);

    const float openEased = cubicBezierOvershoot(openAnim_);
    const float slideX = (1.0f - openEased) * 14.0f;
    const float slideY = (1.0f - openEased) * 18.0f;
    const bool useOpenAnim = openAnim_ < 0.998f;

    ctx.pushClipRect({ 0.0f, 0.0f, L.w, L.h });
    if (useOpenAnim) {
        ctx.pushOpacity(clamp01(openAnim_));
        ctx.pushTranslate(slideX, slideY);
    }

    // Drawer base melting seamlessly into bottom and right frame border (only top-left rounded!)
    Color baseSurface = p.surface.withAlpha(clampf(state.config.surfaceAlpha, 0.85f, 1.0f));
    ctx.fillRoundedRect({ 0.0f, 0.0f, L.w + R, L.h + R }, R, baseSurface);
    ctx.strokeRoundedRect({ 0.5f, 0.5f, L.w + R, L.h + R }, R, 1.0f, p.outlineVariant.mulAlpha(0.45f));

    // Horizontal slide + crossfade between Main view and Network submenu
    const float t = clamp01(netMenuT_);
    if (t < 0.998f) {
        if (t > 0.002f) {
            ctx.pushOpacity(1.0f - t);
            ctx.pushTranslate(-t * 42.0f, 0.0f);
        }
        renderMainView(ctx, L, state);
        if (t > 0.002f) {
            ctx.popTransform();
            ctx.popOpacity();
        }
    }
    if (t > 0.002f) {
        if (t < 0.998f) {
            ctx.pushOpacity(t);
            ctx.pushTranslate((1.0f - t) * 42.0f, 0.0f);
        }
        renderNetworkView(ctx, L, state);
        if (t < 0.998f) {
            ctx.popTransform();
            ctx.popOpacity();
        }
    }

    if (useOpenAnim) {
        ctx.popTransform();
        ctx.popOpacity();
    }
    ctx.popClipRect();
}

ControlCenterModule::HitTarget ControlCenterModule::hitTest(float x, float y, const LayoutRects& L,
                                                            const AppState& state) const {
    if (inNetworkMenu_) {
        if (L.netBackBtn.contains(x, y)) return { HitKind::NetBackBtn, -1 };
        if (L.netRefreshBtn.contains(x, y)) return { HitKind::NetRefreshBtn, -1 };
        if (state.sys.wifiAvailable && L.netWifiToggle.contains(x, y)) {
            return { HitKind::NetWifiToggle, -1 };
        }
        if (L.netFooterBtn.contains(x, y)) return { HitKind::NetSettingsFooter, -1 };
        if (L.netListRect.contains(x, y)) {
            for (const auto& nr : L.netRows) {
                Rect row = {
                    L.netListRect.x + nr.rect.x,
                    L.netListRect.y + nr.rect.y - netScrollY_,
                    nr.rect.w,
                    nr.rect.h
                };
                if (row.contains(x, y)) return { HitKind::NetRow, nr.stateIdx };
            }
        }
        return {};
    }

    if (L.settingsBtn.contains(x, y)) return { HitKind::SettingsBtn, -1 };
    if (L.exitBtn.contains(x, y)) return { HitKind::ExitBtn, -1 };
    for (int i = 0; i < kTileCount; ++i) {
        if (L.tiles[i].contains(x, y)) return { HitKind::Tile, i };
    }
    if (L.muteBtn.contains(x, y)) return { HitKind::MuteBtn, -1 };
    if (L.volumeHit.contains(x, y)) return { HitKind::VolumeSlider, -1 };
    if (state.sys.brightnessSupported && L.brightnessHit.contains(x, y)) {
        return { HitKind::BrightnessSlider, -1 };
    }
    if (L.autoStartStrip.contains(x, y)) return { HitKind::AutoStartToggle, -1 };
    if (L.wallRefreshBtn.contains(x, y)) return { HitKind::WallRefreshBtn, -1 };
    if (L.themeToggleBtn.contains(x, y)) return { HitKind::ThemeToggleBtn, -1 };
    return {};
}

void ControlCenterModule::activateTile(int idx, const AppState& state) {
    switch (idx) {
        case 0:
            openNetworkMenu(true);
            state.emit(Action::simple(ActionKind::RefreshNetworks));
            break;
        case 1:
            state.emit(Action::simple(ActionKind::ToggleBluetooth));
            break;
        case 2:
            state.emit(Action::simple(ActionKind::ToggleDarkMode));
            break;
        case 3:
            state.emit(Action::simple(ActionKind::ToggleDnd));
            break;
        case 4:
            state.emit(Action::simple(ActionKind::ToggleKeepAwake));
            break;
        case 5:
            state.emit(Action::simple(ActionKind::ToggleTaskbar));
            break;
        case 6:
            state.emit(Action::simple(ActionKind::ToggleBorder));
            break;
        case 7:
            state.emit(Action::simple(ActionKind::ToggleNightLight));
            break;
        default:
            break;
    }
}

void ControlCenterModule::applySliderFromX(HitKind slider, float x, const LayoutRects& L,
                                           const AppState& state) {
    if (slider == HitKind::VolumeSlider) {
        float v = clamp01((x - L.volumeTrack.x) / std::max(1.0f, L.volumeTrack.w));
        volAnim_ = v;
        state.emit(Action::setVolume(v));
    } else if (slider == HitKind::BrightnessSlider && state.sys.brightnessSupported) {
        float v = clamp01((x - L.brightnessTrack.x) / std::max(1.0f, L.brightnessTrack.w));
        brightAnim_ = v;
        state.emit(Action::setBrightness(v));
    }
}

bool ControlCenterModule::onMouseMove(float x, float y, const AppState& state) {
    LayoutRects L = computeLayout(state);
    if (dragging_ != HitKind::None) {
        applySliderFromX(dragging_, x, L, state);
        return true;
    }
    HitTarget next = hitTest(x, y, L, state);
    if (next.kind != hover_.kind || next.index != hover_.index) {
        hover_ = next;
        return true;
    }
    return false;
}

void ControlCenterModule::onMouseLeave() {
    if (dragging_ == HitKind::None) {
        hover_ = {};
    }
}

bool ControlCenterModule::onMouseDown(float x, float y, int button, const AppState& state) {
    if (button != 0) return false;
    LayoutRects L = computeLayout(state);
    HitTarget hit = hitTest(x, y, L, state);
    hover_ = hit;

    switch (hit.kind) {
        case HitKind::SettingsBtn:
            state.emit(Action::simple(ActionKind::OpenSettings));
            return true;
        case HitKind::ExitBtn:
            state.emit(Action::simple(ActionKind::ExitShell));
            return true;
        case HitKind::Tile:
            activateTile(hit.index, state);
            return true;
        case HitKind::MuteBtn:
            state.emit(Action::toggleMute());
            return true;
        case HitKind::VolumeSlider:
            dragging_ = HitKind::VolumeSlider;
            applySliderFromX(dragging_, x, L, state);
            return true;
        case HitKind::BrightnessSlider:
            dragging_ = HitKind::BrightnessSlider;
            applySliderFromX(dragging_, x, L, state);
            return true;
        case HitKind::AutoStartToggle:
            state.emit(Action::simple(ActionKind::ToggleAutoStart));
            return true;
        case HitKind::WallRefreshBtn:
            refreshSpinTargetDeg_ += 360.0f;
            state.emit(Action::simple(ActionKind::ReloadWallpaper));
            return true;
        case HitKind::ThemeToggleBtn:
            state.emit(Action::simple(ActionKind::ToggleDarkMode));
            return true;
        case HitKind::NetBackBtn:
            openNetworkMenu(false);
            return true;
        case HitKind::NetRefreshBtn:
            netRefreshSpinTargetDeg_ += 360.0f;
            state.emit(Action::simple(ActionKind::RefreshNetworks));
            return true;
        case HitKind::NetWifiToggle: {
            Action a;
            a.kind = ActionKind::SetWifiEnabled;
            a.boolVal = !state.sys.wifiEnabled;
            state.emit(a);
            return true;
        }
        case HitKind::NetRow:
            if (hit.index >= 0 && static_cast<size_t>(hit.index) < state.networks.size()) {
                const auto& c = state.networks[static_cast<size_t>(hit.index)];
                if (c.isWifi) {
                    Action a;
                    a.kind = ActionKind::ConnectNetwork;
                    a.strVal = c.name;
                    state.emit(a);
                }
            }
            return true;
        case HitKind::NetSettingsFooter: {
            Action a;
            a.kind = ActionKind::OpenSettings;
            a.strVal = L"ms-settings:network-status";
            state.emit(a);
            return true;
        }
        case HitKind::None:
        default:
            return false;
    }
}

bool ControlCenterModule::onMouseUp(float x, float y, int button, const AppState& state) {
    if (dragging_ != HitKind::None) {
        dragging_ = HitKind::None;
        hover_ = hitTest(x, y, computeLayout(state), state);
        return true;
    }
    return false;
}

bool ControlCenterModule::onMouseWheel(float x, float y, float delta, const AppState& state) {
    LayoutRects L = computeLayout(state);
    if (inNetworkMenu_) {
        if (L.netMaxScroll <= 0.5f) return false;
        netScrollTarget_ = clampf(netScrollTarget_ - delta * 44.0f, 0.0f, L.netMaxScroll);
        return true;
    }
    float step = (delta > 0.0f) ? 0.04f : -0.04f;
    if (L.volumeHit.contains(x, y) || L.muteBtn.contains(x, y)) {
        float nextV = clamp01(state.audio.volume + step);
        volAnim_ = nextV;
        state.emit(Action::setVolume(nextV));
        return true;
    }
    if (state.sys.brightnessSupported && (L.brightnessHit.contains(x, y) || L.brightnessIcon.contains(x, y))) {
        float nextB = clamp01(state.sys.brightnessPercent / 100.0f + step);
        brightAnim_ = nextB;
        state.emit(Action::setBrightness(nextB));
        return true;
    }
    return false;
}

bool ControlCenterModule::onKeyDown(UINT vk, bool ctrl, bool shift, bool alt, const AppState& state) {
    if (vk == VK_ESCAPE) {
        if (inNetworkMenu_) {
            openNetworkMenu(false);
        } else {
            state.emit(Action::closeDrawer());
        }
        return true;
    }
    return false;
}

} // namespace winlite
