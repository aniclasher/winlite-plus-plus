#pragma once

#include "../common.hpp"
#include <array>
#include <vector>

namespace winlite {

class ControlCenterModule : public IUiModule {
public:
    ControlCenterModule() = default;
    ~ControlCenterModule() override = default;

    void layout(const AppState& state) override;
    bool update(float dt, const AppState& state) override;
    void render(RenderCtx& ctx, const AppState& state) override;

    void onOpen(const AppState& state) override;
    void onClose() override;

    bool onMouseMove(float x, float y, const AppState& state) override;
    void onMouseLeave() override;
    bool onMouseDown(float x, float y, int button, const AppState& state) override;
    bool onMouseUp(float x, float y, int button, const AppState& state) override;
    bool onMouseWheel(float x, float y, float delta, const AppState& state) override;
    bool onKeyDown(UINT vk, bool ctrl, bool shift, bool alt, const AppState& state) override;

    Rect getBounds(const AppState& state) const override;
    bool wantsFocus() const override { return true; }

    // Optional explicit elevation badge setter (synced with state.isElevated when available)
    void setElevated(bool elevated) noexcept { elevatedOverride_ = elevated; hasElevatedOverride_ = true; }

    // In-drawer Network submenu control (e.g. for CLI/IPC `--open controlcenter-net`)
    void openNetworkMenu(bool open) noexcept;
    bool isNetworkMenuOpen() const noexcept { return inNetworkMenu_; }

private:
    static constexpr int kTileCount = 8;
    static constexpr float kWidth = 368.0f;
    static constexpr float kCornerRadius = 22.0f;

    enum class HitKind {
        None,
        SettingsBtn,
        ExitBtn,
        Tile,
        MuteBtn,
        VolumeSlider,
        BrightnessSlider,
        AutoStartToggle,
        WallRefreshBtn,
        ThemeToggleBtn,
        // Network submenu
        NetBackBtn,
        NetRefreshBtn,
        NetWifiToggle,
        NetRow,
        NetSettingsFooter,
    };

    struct HitTarget {
        HitKind kind = HitKind::None;
        int index = -1;
    };

    struct NetRowRect {
        int stateIdx = -1;
        Rect rect;
    };

    struct LayoutRects {
        float w = kWidth;
        float h = 426.0f;
        // Main view
        Rect header;
        Rect avatar;
        Rect settingsBtn;
        Rect exitBtn;
        std::array<Rect, kTileCount> tiles;
        Rect slidersCard;
        Rect muteBtn;
        Rect volumeHit;
        Rect volumeTrack;
        Rect brightnessIcon;
        Rect brightnessHit;
        Rect brightnessTrack;
        Rect brightnessUnavailableStrip;
        Rect autoStartStrip;
        Rect autoStartToggleBtn;
        Rect footerStrip;
        Rect wallRefreshBtn;
        Rect themeToggleBtn;
        // Network submenu view
        Rect netBackBtn;
        Rect netRefreshBtn;
        Rect netWifiToggle;
        Rect netListRect;
        Rect netFooterBtn;
        float netContentH = 0.0f;
        float netMaxScroll = 0.0f;
        std::vector<NetRowRect> netRows;
    };

    LayoutRects computeLayout(const AppState& state) const;
    HitTarget hitTest(float x, float y, const LayoutRects& L, const AppState& state) const;
    void activateTile(int idx, const AppState& state);
    void applySliderFromX(HitKind slider, float x, const LayoutRects& L, const AppState& state);
    void renderMainView(RenderCtx& ctx, const LayoutRects& L, const AppState& state);
    void renderNetworkView(RenderCtx& ctx, const LayoutRects& L, const AppState& state);
    void drawSignalBars(RenderCtx& ctx, float x, float cy, int signalPct, const Color& activeCol,
                        const Color& inactiveCol) const;

    bool elevatedOverride_ = false;
    bool hasElevatedOverride_ = false;

    // Interactive state
    HitTarget hover_{};
    HitKind dragging_ = HitKind::None;
    bool firstSync_ = true;
    bool open_ = false;

    // In-drawer Network submenu state
    bool inNetworkMenu_ = false;
    float netMenuT_ = 0.0f;       // 0 = main view, 1 = network submenu
    float netScrollY_ = 0.0f;
    float netScrollTarget_ = 0.0f;
    float netRefreshSpinDeg_ = 0.0f;
    float netRefreshSpinTargetDeg_ = 0.0f;
    float netWifiToggleAnim_ = 0.0f;
    float netBackHoverAnim_ = 0.0f;
    float netRefreshHoverAnim_ = 0.0f;
    float netFooterHoverAnim_ = 0.0f;

    // Smooth animation states (all 0..1 unless noted)
    float openAnim_ = 1.0f;
    float volAnim_ = 0.5f;
    float brightAnim_ = 1.0f;
    float muteAnim_ = 0.0f;
    float volThumbScale_ = 1.0f;
    float brightThumbScale_ = 1.0f;
    float refreshSpinDeg_ = 0.0f;
    float refreshSpinTargetDeg_ = 0.0f;
    float themePillAnim_ = 1.0f;
    float autoStartPillAnim_ = 0.0f;
    float autoStartHoverAnim_ = 0.0f;
    std::array<float, kTileCount> tileActiveAnim_{};
    std::array<float, kTileCount> tileHoverAnim_{};
    float settingsHoverAnim_ = 0.0f;
    float exitHoverAnim_ = 0.0f;
    float muteHoverAnim_ = 0.0f;
    float refreshHoverAnim_ = 0.0f;
    float themeBtnHoverAnim_ = 0.0f;

    float cachedW_ = kWidth;
    float cachedH_ = 426.0f;
};

} // namespace winlite
