#pragma once

#include "../common.hpp"
#include <vector>

namespace winlite {

class TrayPopupModule : public IUiModule {
public:
    TrayPopupModule() = default;
    ~TrayPopupModule() override = default;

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

private:
    static constexpr float kWidth = 296.0f;
    static constexpr float kMinHeight = 196.0f;
    static constexpr float kMaxHeight = 360.0f;
    static constexpr float kCornerR = 22.0f;
    static constexpr float kPadX = 16.0f;
    static constexpr float kHeaderH = 46.0f;
    static constexpr float kStatusBarH = 34.0f;
    static constexpr int kCols = 5;
    static constexpr float kTileSize = 46.0f;
    static constexpr float kTileGap = 7.0f;

    struct LayoutInfo {
        float w = kWidth;
        float h = kMinHeight;
        Rect refreshBtn;
        Rect gridRect;
        float contentH = 0.0f;
        float maxScroll = 0.0f;
        Rect statusBar;
        std::vector<Rect> tileRects; // pre-scroll local coords relative to gridRect top-left
    };

    LayoutInfo computeLayout(const AppState& state) const;
    Rect tileScreenRect(const LayoutInfo& L, int idx) const noexcept;
    void emitTrayClick(const TrayIconItem& item, float btnVal, const AppState& state);

    bool open_ = false;
    float openAnim_ = 1.0f;
    float scrollY_ = 0.0f;
    float scrollTarget_ = 0.0f;

    int hoverIdx_ = -1;
    bool hoverRefresh_ = false;
    float refreshHoverAnim_ = 0.0f;
    float refreshSpinDeg_ = 0.0f;
    float refreshSpinTargetDeg_ = 0.0f;
    std::vector<float> tileHoverAnims_;

    HWND lastClickHwnd_ = nullptr;
    UINT lastClickUid_ = 0;
    uint64_t lastClickMs_ = 0;
};

} // namespace winlite
