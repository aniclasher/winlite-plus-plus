#pragma once

#include "../common.hpp"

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
    bool wantsFocus() const override { return true; }

    // Optional override hook (defaults to state.sys.uptimeSeconds)
    void setSystemUptime(uint64_t uptimeSeconds) noexcept {
        hasUptimeOverride_ = true;
        uptimeOverrideSec_ = uptimeSeconds;
    }
    void clearSystemUptimeOverride() noexcept { hasUptimeOverride_ = false; }

private:
    static constexpr float kWidth = 740.0f;
    static constexpr float kHeight = 278.0f;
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
        WeatherCard,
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
    void refreshDateTimeCache();
    void renderHeader(RenderCtx& ctx, const AppState& state, const DashLayout& lay);
    void renderMediaCard(RenderCtx& ctx, const AppState& state, const DashLayout& lay);
    void renderWeatherCard(RenderCtx& ctx, const AppState& state, const DashLayout& lay);
    void renderCalendarCard(RenderCtx& ctx, const AppState& state, const DashLayout& lay);
    void renderGaugesCard(RenderCtx& ctx, const AppState& state, const DashLayout& lay);
    void drawRingGauge(RenderCtx& ctx, float cx, float cy, float radius, float strokeW,
                       float percent, const Color& trackCol, const Color& accentCol,
                       const std::wstring& label, const std::wstring& subLabel,
                       const Palette& p);

    DashLayout lay_{};
    bool isOpen_ = false;
    bool initialized_ = false;

    // Entrance/exit animation
    LocalTween openT_{};
    LocalTween alphaT_{};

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
