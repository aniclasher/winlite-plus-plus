#pragma once

#include "../common.hpp"
#include <vector>

namespace winlite {

class AltTabModule : public IUiModule {
public:
    AltTabModule() = default;
    ~AltTabModule() override = default;

    void layout(const AppState& state) override;
    bool update(float dt, const AppState& state) override;
    void render(RenderCtx& ctx, const AppState& state) override;

    void onOpen(const AppState& state) override;
    void onClose() override;

    bool onMouseMove(float x, float y, const AppState& state) override;
    void onMouseLeave() override;
    bool onMouseDown(float x, float y, int button, const AppState& state) override;
    bool onMouseWheel(float x, float y, float delta, const AppState& state) override;
    bool onKeyDown(UINT vk, bool ctrl, bool shift, bool alt, const AppState& state) override;

    Rect getBounds(const AppState& state) const override;
    bool wantsFocus() const override { return true; }

    // Helpers for main.cpp Alt+Tab hook & quick desktop switching
    void stepSelection(int delta, const AppState& state);
    void commitSelection(const AppState& state);
    HWND selectedHwnd() const noexcept;
    void setDesktopFilter(int filter, const AppState& state);
    int desktopFilter() const noexcept { return desktopFilter_; }

private:
    static constexpr float kShadowPad = 18.0f;
    static constexpr float kPadX = 20.0f;
    static constexpr float kPadTop = 16.0f;
    static constexpr float kPadBottom = 10.0f;
    static constexpr float kPanelRadius = 24.0f;
    static constexpr float kCardW = 196.0f;
    static constexpr float kCardH = 136.0f;
    static constexpr float kCardGap = 12.0f;
    static constexpr int kMaxCols = 5;
    static constexpr int kMaxVisibleRows = 3;
    static constexpr float kStripH = 36.0f;
    static constexpr float kStripGap = 14.0f;
    static constexpr float kHintBarH = 28.0f;
    static constexpr float kHintGap = 12.0f;
    static constexpr float kMinPanelW = 540.0f;
    static constexpr float kMaxPanelW = 1120.0f;

    struct FilteredEntry {
        int stateIndex = -1;
        const WindowItem* item = nullptr;
    };

    struct TabRect {
        int filter = -1; // -1 = All, 0..N-1 = desktop index
        std::wstring label;
        int count = 0;
        bool isCurrentDesktop = false;
        Rect rect;
    };

    struct LayoutInfo {
        float panelW = kMinPanelW;
        float panelH = 260.0f;
        Rect panelRect; // local coords inside shadow-padded surface
        Rect stripRect;
        std::vector<TabRect> tabs;
        Rect addDesktopBtn;
        Rect gridClipRect;
        int cols = 1;
        int rows = 1;
        float contentH = kCardH;
        float maxScroll = 0.0f;
        std::vector<Rect> cardRects; // pre-scroll local coords relative to gridClipRect top-left
    };

    std::vector<FilteredEntry> buildFiltered(const AppState& state) const;
    LayoutInfo computeLayout(const AppState& state, const std::vector<FilteredEntry>& filtered) const;
    Rect cardScreenRect(const LayoutInfo& L, int idx) const noexcept;
    Rect closeBtnRect(const Rect& cardR) const noexcept;
    void ensureSelectionVisible(const LayoutInfo& L);
    void syncSelectionFromHwnd(const std::vector<FilteredEntry>& filtered);
    void moveGridSelection(int dCol, int dRow, const AppState& state);
    void closeSelectedWindow(const AppState& state);

    int desktopFilter_ = -1; // -1 = All, 0..N-1 = specific Windows desktop
    int selectedIdx_ = 0;
    HWND selectedHwnd_ = nullptr;
    int hoverCardIdx_ = -1;
    int hoverCloseIdx_ = -1;
    int hoverTabIdx_ = -1;
    bool hoverAddBtn_ = false;
    int lastClickTabFilter_ = -999;
    uint64_t lastClickTabMs_ = 0;

    // Animation state (0% idle CPU: update() returns true only while moving)
    bool open_ = false;
    bool firstFrame_ = true;
    float openT_ = 1.0f;         // linear progress 0..1 driven by openAnim
    float scrollY_ = 0.0f;
    float scrollTarget_ = 0.0f;

    float selX_ = 0.0f;
    float selY_ = 0.0f;
    float selW_ = kCardW;
    float selH_ = kCardH;
    float selAlpha_ = 0.0f;
    bool selInitialized_ = false;

    float tabPillX_ = 0.0f;
    float tabPillW_ = 64.0f;
    bool tabPillInitialized_ = false;

    float addBtnHoverAnim_ = 0.0f;
    std::vector<float> cardHoverAnims_;
    std::vector<float> closeHoverAnims_;
};

} // namespace winlite
