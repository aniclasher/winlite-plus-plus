#pragma once

#include "../common.hpp"

namespace winlite {

class OsdModule : public IUiModule {
public:
    OsdModule() = default;
    ~OsdModule() override = default;

    void layout(const AppState& state) override;
    bool update(float dt, const AppState& state) override;
    void render(RenderCtx& ctx, const AppState& state) override;

    Rect getBounds(const AppState& state) const override;
    bool wantsFocus() const override { return false; }

    bool isVisible() const noexcept { return showAnim_ > 0.005f; }

private:
    static constexpr float kWidth = 54.0f;
    static constexpr float kHeight = 196.0f;
    static constexpr float kTilingWidth = 122.0f;
    static constexpr float kTilingHeight = 44.0f;
    static constexpr float kRightGap = 12.0f;
    static constexpr float kPillRadius = 24.0f;

    float showAnim_ = 0.0f;
    float valueAnim_ = 0.0f;
    float mutedAnim_ = 0.0f;
    bool initialized_ = false;
    OsdKind lastKind_ = OsdKind::Volume;
};

} // namespace winlite
