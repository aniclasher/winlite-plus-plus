#pragma once

#include "../common.hpp"
#include <array>

namespace winlite {

class SessionModule : public IUiModule {
public:
    SessionModule() = default;
    ~SessionModule() override = default;

    void layout(const AppState& state) override;
    bool update(float dt, const AppState& state) override;
    void render(RenderCtx& ctx, const AppState& state) override;

    void onOpen(const AppState& state) override;
    void onClose() override;

    bool onMouseMove(float x, float y, const AppState& state) override;
    void onMouseLeave() override;
    bool onMouseDown(float x, float y, int button, const AppState& state) override;
    bool onKeyDown(UINT vk, bool ctrl, bool shift, bool alt, const AppState& state) override;

    Rect getBounds(const AppState& state) const override;
    bool wantsFocus() const override { return true; }

private:
    static constexpr int kItemCount = 5;
    static constexpr float kWidth = 168.0f;
    static constexpr float kHeight = 336.0f;
    static constexpr float kCornerRadius = 22.0f;
    static constexpr float kConfirmWindowSec = 3.0f;

    Rect itemRect(int idx) const noexcept;
    int hitTest(float x, float y) const noexcept;
    void triggerItem(int idx, const AppState& state);

    int hoverIdx_ = -1;
    int focusedIdx_ = 0;
    int confirmIdx_ = -1;
    float confirmTimerSec_ = 0.0f;

    bool open_ = false;
    float openAnim_ = 1.0f;
    std::array<float, kItemCount> hoverAnim_{};
    std::array<float, kItemCount> confirmAnim_{};
};

} // namespace winlite
