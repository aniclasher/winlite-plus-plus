#pragma once

#include "../common.hpp"

#include <array>

namespace winlite {

class BarModule : public IUiModule {
public:
    BarModule();
    ~BarModule() override = default;

    void layout(const AppState& state) override;
    bool update(float dt, const AppState& state) override;
    void render(RenderCtx& ctx, const AppState& state) override;

    bool onMouseMove(float x, float y, const AppState& state) override;
    void onMouseLeave() override;
    bool onMouseDown(float x, float y, int button, const AppState& state) override;
    bool onMouseUp(float x, float y, int button, const AppState& state) override;
    bool onMouseWheel(float x, float y, float delta, const AppState& state) override;
    bool onKeyDown(UINT vk, bool ctrl, bool shift, bool alt, const AppState& state) override;

    Rect getBounds(const AppState& state) const override;
    bool wantsFocus() const override { return kbFocused_; }

    // Windows-taskbar-style keyboard navigation (Alt+T / Alt+B)
    void focusNext(const AppState& state);
    void focusPrev(const AppState& state);
    void focusZone(int zone); // 0=Launcher, 1=Workspaces, 2=Clock, 3=Notifications, 4=Status/Tray, 5=Power
    void clearKeyboardFocus();
    bool isKeyboardFocused() const noexcept { return kbFocused_; }

private:
    static constexpr int kMaxWsDots = 12;
    static constexpr int kNumKbZones = 6; // 0=Launcher, 1=Workspaces, 2=Clock, 3=Notifications, 4=Status/Tray, 5=Power

    enum class HoverZone {
        None,
        Brand,
        WorkspacePill,
        WorkspaceDot,
        Tiling,
        ActiveWindow,
        Clock,
        TrayChevron,
        BellSlot,
        StatusPill,
        AudioSlot,
        Power,
    };

    struct LocalTween {
        float current = 0.0f;
        float from = 0.0f;
        float target = 0.0f;
        float elapsed = 0.0f;
        float duration = 0.0f;
        AnimCurve curve = AnimCurve::ExpressiveDefaultSpatial;
        bool active = false;

        void snap(float v) noexcept {
            current = from = target = v;
            elapsed = duration = 0.0f;
            active = false;
        }
        void to(float t, AnimCurve c, float animScale) noexcept;
        bool step(float dt) noexcept;
    };

    struct BarLayout {
        float width = 46.0f;
        float height = 1068.0f;
        Rect brandRect{};
        Rect wsContainerRect{};
        std::array<Rect, kMaxWsDots> wsDotRects{};
        int wsCount = 0;
        Rect tilingRect{};
        Rect activeWinRect{};
        Rect clockRect{};
        Rect trayChevronRect{};
        Rect statusPillRect{};
        Rect bellSlotRect{};
        Rect netSlotRect{};
        Rect audioSlotRect{};
        Rect batterySlotRect{};
        bool showBattery = false;
        Rect powerRect{};
    };

    void computeLayout(const AppState& state, BarLayout& out) const;
    void refreshClockCache(bool clock24Hour);
    void updateHoverFromPoint(float x, float y, const AppState& state);

    BarLayout layout_{};

    // Cached local clock strings (updated in update() / layout(), zero idle churn)
    std::wstring hourStr_ = L"00";
    std::wstring minStr_ = L"00";
    std::wstring secStr_ = L"00";
    std::wstring ampmStr_ = L"";
    int cachedHour_ = -1;
    int cachedMin_ = -1;
    int cachedSec_ = -1;
    bool cached24Hour_ = false;

    // Hover & state tracking
    HoverZone hoverZone_ = HoverZone::None;
    int hoverWsIdx_ = -1;
    int lastActiveWs_ = -1;
    DrawerId lastDrawer_ = DrawerId::None;
    bool initialized_ = false;

    // Keyboard focus state (Alt+T / Alt+B)
    bool kbFocused_ = false;
    int kbZone_ = 0; // 0..5
    LocalTween kbFocusT_{};

    // Smooth M3 Expressive animation tweens
    LocalTween brandHoverT_{};
    LocalTween brandOpenT_{};
    LocalTween brandRotT_{};
    LocalTween tilingHoverT_{};
    LocalTween tilingOnT_{};
    std::array<LocalTween, kMaxWsDots> wsHeightT_{};
    std::array<LocalTween, kMaxWsDots> wsWidthT_{};
    std::array<LocalTween, kMaxWsDots> wsActiveT_{};
    std::array<LocalTween, kMaxWsDots> wsHoverT_{};
    LocalTween clockHoverT_{};
    LocalTween clockOpenT_{};
    LocalTween trayHoverT_{};
    LocalTween trayOpenT_{};
    LocalTween trayRotT_{};
    LocalTween bellOpenT_{};
    LocalTween statusHoverT_{};
    LocalTween statusOpenT_{};
    LocalTween powerHoverT_{};
    LocalTween powerOpenT_{};
};

} // namespace winlite
