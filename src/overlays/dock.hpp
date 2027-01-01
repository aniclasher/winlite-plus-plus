#pragma once

#include "../common.hpp"
#include <string>
#include <vector>

namespace winlite {

class DockModule : public IUiModule {
public:
    DockModule() = default;
    ~DockModule() override = default;

    void layout(const AppState& state) override;
    bool update(float dt, const AppState& state) override;
    void render(RenderCtx& ctx, const AppState& state) override;

    bool onMouseMove(float x, float y, const AppState& state) override;
    void onMouseLeave() override;
    bool onMouseDown(float x, float y, int button, const AppState& state) override;

    Rect getBounds(const AppState& state) const override;
    bool wantsFocus() const override { return false; }

    // Auto-show / auto-hide control API for main.cpp
    void setRevealTarget(bool show, const AppState& state);
    bool isVisibleOrAnimating() const noexcept;
    float revealProgress() const noexcept { return revealT_; }
    bool isHoveringPanel() const noexcept {
        return hoverSlot_ >= 0 || hoverPinBtn_ || flyoutOpen_ || hoverInsideFlyout_;
    }

    // Exact screen-space rectangle of the visible dock pill (excludes left tooltip/flyout gutter)
    Rect getDockPanelRect(const AppState& state) const;

private:
    static constexpr int kMaxPinnedSlots = 9;
    static constexpr int kMaxRunningSlots = 6;
    static constexpr int kMaxFlyoutRows = 10;

    static constexpr float kDockW = 58.0f;
    static constexpr float kCornerR = 22.0f;
    static constexpr float kSlotSize = 38.0f;
    static constexpr float kSlotPitch = 46.0f;
    static constexpr float kPadY = 12.0f;
    static constexpr float kDividerH = 11.0f;
    static constexpr float kPinBtnSize = 34.0f;
    static constexpr float kTooltipGutter = 306.0f;
    static constexpr float kShadowPad = 14.0f;
    static constexpr float kMinSurfaceH = 360.0f;

    static constexpr float kFlyoutW = 278.0f;
    static constexpr float kFlyoutGap = 14.0f;
    static constexpr float kFlyoutHeaderH = 38.0f;
    static constexpr float kFlyoutPad = 7.0f;
    static constexpr float kFlyoutRowH = 34.0f;
    static constexpr float kFlyoutRowGap = 2.0f;
    static constexpr float kFlyoutFooterH = 22.0f;

    struct DisplayEntry {
        bool isPinned = false;
        int pinnedIndex = -1;
        std::wstring key;
        std::wstring name;
        std::wstring path;
        std::wstring args;
        HICON iconHandle = nullptr;
        bool running = false;
        bool active = false;
        std::vector<HWND> hwnds;
    };

    struct FlyoutLayout {
        bool valid = false;
        int entryIndex = -1;
        Rect rect;
        Rect newBtn;
        Rect bridge;
        int visibleCount = 0;
        int hiddenCount = 0;
        std::vector<Rect> rows;
        std::vector<Rect> closeBtns;
    };

    struct DockLayout {
        std::vector<DisplayEntry> entries;
        int pinnedCount = 0;
        int runningCount = 0;
        float panelH = 120.0f;
        float totalH = kMinSurfaceH;
        Rect panel;           // local coords inside DockWindow surface
        std::vector<Rect> slots;
        Rect runningDivider;
        Rect pinDivider;
        Rect pinBtn;
        float slideX = 0.0f;  // current horizontal slide offset (>= 0 means shifted right off-screen)
        FlyoutLayout flyout;
    };

    std::vector<DisplayEntry> buildEntries(const AppState& state, int& outPinnedCount, int& outRunningCount) const;
    int findEntryIndexByKey(const std::vector<DisplayEntry>& entries, const std::wstring& key) const;
    DockLayout computeLayout(const AppState& state) const;
    void drawTooltip(RenderCtx& ctx, const Rect& anchorSlot, const std::wstring& label,
                     const std::wstring& keyBadge, float alpha, const AppState& state) const;
    void drawFlyout(RenderCtx& ctx, const DockLayout& L, const AppState& state) const;

    bool revealTarget_ = false;
    float revealT_ = 0.0f;       // 0 = tucked off right edge, 1 = fully visible
    float slideAnim_ = 0.0f;     // eased position 0..1 (supports slight overshoot)
    int hoverSlot_ = -1;
    bool hoverPinBtn_ = false;
    bool hoverInsideFlyout_ = false;

    bool flyoutOpen_ = false;
    std::wstring flyoutKey_;
    float flyoutAlpha_ = 0.0f;
    int flyoutHoverRow_ = -1;
    bool flyoutHoverClose_ = false;
    bool flyoutHoverNewBtn_ = false;

    int activeTooltipSlot_ = -1; // -1 = none, -2 = pin button, >=0 = entry index
    float tooltipAlpha_ = 0.0f;
    float pinHoverAnim_ = 0.0f;
    std::vector<float> slotHoverAnims_;
};

} // namespace winlite
