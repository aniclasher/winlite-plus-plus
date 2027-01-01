#pragma once

#include "../common.hpp"
#include "../core/anim.hpp"

namespace winlite {

class DashboardModule : public IUiModule {
public:
    DashboardModule();
    ~DashboardModule() override = default;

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
    bool wantsFocus() const override { return false; }

    // Dock-matching auto-show / auto-hide control API for main.cpp
    void setRevealTarget(bool show, const AppState& state);
    bool isVisibleOrAnimating() const noexcept;
    bool isRevealing() const noexcept { return revealTarget_; }
    float revealProgress() const noexcept {
        float v = revealSpring_.value();
        return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
    }
    bool isHoveringPanel() const noexcept { return pointerInside_; }

    // Exact screen-space rectangle of the visible dashboard panel (excludes transparent overshoot pad)
    Rect getPanelRect(const AppState& state) const;
    // Nominal screen-space rectangle when fully revealed (valid even while hidden)
    static Rect getNominalBounds(const AppState& state);

    // Optional override hook (defaults to state.sys.uptimeSeconds)
    void setSystemUptime(uint64_t uptimeSeconds) noexcept {
        hasUptimeOverride_ = true;
        uptimeOverrideSec_ = uptimeSeconds;
    }
    void clearSystemUptimeOverride() noexcept { hasUptimeOverride_ = false; }

private:
    static constexpr float kWidth = 740.0f;
    static constexpr float kHeight = 278.0f;
    static constexpr float kOvershootPad = 14.0f;
    static constexpr float kCornerR = 22.0f;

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

    enum class HoverTarget {
        None,
        Refresh,
        Prev,
        PlayPause,
        Next,
        ProgressBar,
        WeatherCard, // Bottom-left slot: Weather card (opt-in) or Animated ambient card (default)
    };

    struct DashLayout {
        Rect root{};
        Rect refreshBtn{};
        Rect mediaCard{};
        Rect prevBtn{};
        Rect playBtn{};
        Rect nextBtn{};
        Rect progressBar{};
        Rect weatherCard{};
        Rect calendarCard{};
        Rect gaugesCard{};
    };

    void computeLayout(DashLayout& out) const;
    float currentSlideY() const noexcept;
    void refreshDateTimeCache();
    void renderHeader(RenderCtx& ctx, const AppState& state, const DashLayout& lay);
    void renderMediaCard(RenderCtx& ctx, const AppState& state, const DashLayout& lay);
    void renderWeatherCard(RenderCtx& ctx, const AppState& state, const DashLayout& lay);
    void renderAmbientCard(RenderCtx& ctx, const AppState& state, const DashLayout& lay);
    void renderAmbientCelestia(RenderCtx& ctx, const Rect& wc, const Palette& p, bool darkMode);
    void renderAmbientAscii(RenderCtx& ctx, const Rect& wc, const Palette& p, bool darkMode);
    void renderAmbientOrbit(RenderCtx& ctx, const Rect& wc, const Palette& p, bool darkMode);
    void renderCalendarCard(RenderCtx& ctx, const AppState& state, const DashLayout& lay);
    void renderGaugesCard(RenderCtx& ctx, const AppState& state, const DashLayout& lay);
    void drawRingGauge(RenderCtx& ctx, float cx, float cy, float radius, float strokeW,
                       float percent, const Color& trackCol, const Color& accentCol,
                       const std::wstring& label, const std::wstring& subLabel,
                       const Palette& p);

    DashLayout lay_{};
    bool isOpen_ = false;
    bool initialized_ = false;

    // Dock-matching velocity-preserving plush spring reveal animation
    bool revealTarget_ = false;
    SpringValue revealSpring_{ 0.0f, 210.0f, 24.5f }; // plush glide-in / damped glide-out
    float opacityT_ = 0.0f;      // linear progress 0..1 for continuous reversal
    float opacity_ = 0.0f;       // smoothstep(opacityT_), hits exact 1.0f for zero-layer fast path
    bool pointerInside_ = false;

    // Smoothed system gauge values (0..100)
    float cpuAnim_ = 0.0f;
    float ramAnim_ = 0.0f;
    float diskAnim_ = 0.0f;
    float batAnim_ = 0.0f;

    // Hover & subtle visual feedback
    HoverTarget hover_ = HoverTarget::None;
    LocalTween refreshHoverT_{};
    LocalTween playHoverT_{};
    LocalTween weatherHoverT_{};
    float refreshSpinDeg_ = 0.0f;
    float eqPhase_ = 0.0f;
    float ambientTime_ = 0.0f;
    float modeFlashT_ = 0.0f;
    int ambientMode_ = 0; // 0 = Celestia, 1 = ASCII, 2 = Orbit

    // Cached date strings
    int cachedDay_ = -1;
    int cachedMonth_ = -1;
    int cachedYear_ = -1;
    int cachedHour_ = -1;
    int firstWeekday_ = 0;   // 0=Sun..6=Sat
    int daysInMonth_ = 30;
    int prevMonthDays_ = 30;
    std::wstring greetingPrefix_ = L"Hello";
    std::wstring fullDateStr_;
    std::wstring monthYearStr_;

    // Optional uptime override
    bool hasUptimeOverride_ = false;
    uint64_t uptimeOverrideSec_ = 0;
};

} // namespace winlite
