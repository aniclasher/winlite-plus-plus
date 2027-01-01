#pragma once

#include "../common.hpp"
#include <vector>

namespace winlite {

class NotificationsModule : public IUiModule {
public:
    NotificationsModule() = default;
    ~NotificationsModule() override = default;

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
    static constexpr float kWidth = 368.0f;
    static constexpr float kHeight = 480.0f;
    static constexpr float kCornerR = 22.0f;
    static constexpr float kPadX = 16.0f;
    static constexpr float kHeaderH = 54.0f;
    static constexpr float kCardGap = 8.0f;

    struct CardLayout {
        int id = 0;
        const NotificationItem* item = nullptr;
        Rect rect;       // pre-scroll local rect relative to listRect top-left
        Rect closeBtn;   // pre-scroll local rect relative to listRect top-left
        bool hasBody = false;
    };

    struct LayoutInfo {
        Rect dndBtn;
        Rect clearBtn;
        Rect listRect;
        float contentH = 0.0f;
        float maxScroll = 0.0f;
        std::vector<CardLayout> cards;
    };

    LayoutInfo computeLayout(const AppState& state) const;
    Color accentColor(ToastKind kind, const Palette& p, bool isDark) const noexcept;
    wchar_t kindGlyph(ToastKind kind) const noexcept;

    bool open_ = false;
    float openAnim_ = 1.0f;
    float scrollY_ = 0.0f;
    float scrollTarget_ = 0.0f;

    bool hoverDnd_ = false;
    bool hoverClear_ = false;
    int hoverCardId_ = -1;
    int hoverCloseId_ = -1;

    float dndHoverAnim_ = 0.0f;
    float dndActiveAnim_ = 0.0f;
    float clearHoverAnim_ = 0.0f;
};

} // namespace winlite
