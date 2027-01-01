#pragma once

#include "../common.hpp"
#include <vector>

namespace winlite {

class ToastsModule : public IUiModule {
public:
    ToastsModule() = default;
    ~ToastsModule() override = default;

    void layout(const AppState& state) override;
    bool update(float dt, const AppState& state) override;
    void render(RenderCtx& ctx, const AppState& state) override;

    bool onMouseMove(float x, float y, const AppState& state) override;
    void onMouseLeave() override;
    bool onMouseDown(float x, float y, int button, const AppState& state) override;

    Rect getBounds(const AppState& state) const override;
    bool wantsFocus() const override { return false; }

    bool hasVisibleToasts() const noexcept { return !items_.empty(); }

private:
    static constexpr float kCardWidth = 344.0f;
    static constexpr float kCardGap = 10.0f;
    static constexpr float kShadowPad = 10.0f;
    static constexpr float kRightGap = 14.0f;
    static constexpr float kTopGap = 14.0f;
    static constexpr float kCornerRadius = 16.0f;

    struct VisualToast {
        int id = 0;
        std::wstring title;
        std::wstring body;
        ToastKind kind = ToastKind::Info;
        uint64_t createdAtMs = 0;
        uint64_t durationMs = 4000;
        bool hasBody = false;

        float cardH = 74.0f;
        float enterT = 0.0f;    // 0 = offscreen right, 1 = seated
        float y = 0.0f;         // animated Y offset inside stack
        float yVel = 0.0f;      // spring velocity
        float targetY = 0.0f;
        float progress = 1.0f;  // 1..0 remaining fraction
        float closeHover = 0.0f;
        bool exiting = false;
        bool presentInState = true;
    };

    void syncFromState(const AppState& state);
    Rect closeBtnRect(const VisualToast& vt) const noexcept;
    Color accentColor(ToastKind kind, const Palette& p, bool isDark) const noexcept;
    wchar_t kindGlyph(ToastKind kind) const noexcept;

    std::vector<VisualToast> items_;
    int hoveredCloseId_ = -1;
};

} // namespace winlite
