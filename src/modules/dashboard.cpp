#include "dashboard.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace winlite {

namespace {

inline float clampf(float v, float lo, float hi) noexcept {
    return v < lo ? lo : (v > hi ? hi : v);
}

inline float clamp01(float v) noexcept {
    return clampf(v, 0.0f, 1.0f);
}

inline float lerpf(float a, float b, float t) noexcept {
    return a + (b - a) * t;
}

inline float cubicBezierCoord(float u, float p1, float p2) noexcept {
    const float inv = 1.0f - u;
    return 3.0f * inv * inv * u * p1 + 3.0f * inv * u * u * p2 + u * u * u;
}

inline float cubicBezierDeriv(float u, float p1, float p2) noexcept {
    const float inv = 1.0f - u;
    return 3.0f * inv * inv * p1 + 6.0f * inv * u * (p2 - p1) + 3.0f * u * u * (1.0f - p2);
}

float solveCubicBezier(float t, float x1, float y1, float x2, float y2) noexcept {
    if (t <= 0.0f) return 0.0f;
    if (t >= 1.0f) return 1.0f;
    float u = t;
    for (int i = 0; i < 6; ++i) {
        const float err = cubicBezierCoord(u, x1, x2) - t;
        if (std::fabs(err) < 1e-5f) break;
        const float dx = cubicBezierDeriv(u, x1, x2);
        if (std::fabs(dx) < 1e-6f) break;
        u = clamp01(u - err / dx);
    }
    if (std::fabs(cubicBezierCoord(u, x1, x2) - t) > 1e-3f) {
        float lo = 0.0f, hi = 1.0f;
        u = t;
        for (int i = 0; i < 12; ++i) {
            if (cubicBezierCoord(u, x1, x2) < t) lo = u;
            else hi = u;
            u = 0.5f * (lo + hi);
        }
    }
    return cubicBezierCoord(u, y1, y2);
}

float evalLocalCurve(AnimCurve c, float t) noexcept {
    switch (c) {
        case AnimCurve::ExpressiveFastSpatial:    return solveCubicBezier(t, 0.42f, 1.67f, 0.21f, 0.90f);
        case AnimCurve::ExpressiveDefaultSpatial: return solveCubicBezier(t, 0.38f, 1.21f, 0.22f, 1.00f);
        case AnimCurve::ExpressiveSlowSpatial:    return solveCubicBezier(t, 0.39f, 1.29f, 0.35f, 0.98f);
        case AnimCurve::ExpressiveFastEffects:    return solveCubicBezier(t, 0.31f, 0.94f, 0.34f, 1.00f);
        case AnimCurve::ExpressiveDefaultEffects: return solveCubicBezier(t, 0.34f, 0.80f, 0.34f, 1.00f);
        case AnimCurve::ExpressiveSlowEffects:    return solveCubicBezier(t, 0.34f, 0.88f, 0.34f, 1.00f);
        case AnimCurve::Linear:
        default:                                  return clamp01(t);
    }
}

float curveBaseDuration(AnimCurve c) noexcept {
    switch (c) {
        case AnimCurve::ExpressiveFastSpatial:    return 0.350f;
        case AnimCurve::ExpressiveDefaultSpatial: return 0.500f;
        case AnimCurve::ExpressiveSlowSpatial:    return 0.650f;
        case AnimCurve::ExpressiveFastEffects:    return 0.150f;
        case AnimCurve::ExpressiveDefaultEffects: return 0.200f;
        case AnimCurve::ExpressiveSlowEffects:    return 0.300f;
        case AnimCurve::Linear:
        default:                                  return 0.200f;
    }
}

float effBorder(const AppState& state) noexcept {
    return (state.config.borderEnabled && !state.fullscreenHidden)
        ? state.config.borderThickness
        : 0.0f;
}

bool isLeapYear(int y) noexcept {
    return (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
}

int getDaysInMonth(int y, int m) noexcept {
    static constexpr int kDays[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (m < 1 || m > 12) return 30;
    if (m == 2 && isLeapYear(y)) return 29;
    return kDays[m - 1];
}

// Sakamoto's algorithm: 0 = Sunday .. 6 = Saturday
int dayOfWeek(int y, int m, int d) noexcept {
    static constexpr int t[12] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    if (m < 3) y -= 1;
    return (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7;
}

std::wstring formatTimeMmSs(double sec) {
    if (sec < 0.0 || !std::isfinite(sec)) sec = 0.0;
    const int total = static_cast<int>(sec + 0.5);
    const int m = total / 60;
    const int s = total % 60;
    wchar_t buf[24];
    std::swprintf(buf, 24, L"%d:%02d", m, s);
    return buf;
}

std::wstring formatUptime(uint64_t seconds) {
    const uint64_t mins = seconds / 60;
    const uint64_t hrs = mins / 60;
    const uint64_t days = hrs / 24;
    wchar_t buf[48];
    if (days > 0) {
        std::swprintf(buf, 48, L"up %llud %lluh",
                      static_cast<unsigned long long>(days),
                      static_cast<unsigned long long>(hrs % 24));
    } else if (hrs > 0) {
        std::swprintf(buf, 48, L"up %lluh %llum",
                      static_cast<unsigned long long>(hrs),
                      static_cast<unsigned long long>(mins % 60));
    } else {
        std::swprintf(buf, 48, L"up %llum", static_cast<unsigned long long>(std::max<uint64_t>(1, mins)));
    }
    return buf;
}

bool useFahrenheit(const AppState& state) noexcept {
    const auto& u = state.config.weatherUnit;
    return !u.empty() && (u[0] == L'F' || u[0] == L'f');
}

float convertTemp(float c, bool toF) noexcept {
    return toF ? (c * 9.0f / 5.0f + 32.0f) : c;
}

std::wstring formatTemp(float c, bool toF) {
    wchar_t buf[24];
    std::swprintf(buf, 24, L"%.0f\u00B0", convertTemp(c, toF));
    return buf;
}

std::wstring formatPct(float pct) {
    wchar_t buf[16];
    std::swprintf(buf, 16, L"%.0f%%", clampf(pct, 0.0f, 100.0f));
    return buf;
}

// Smooth exponential approach that snaps when converged so update() stops ticking!
bool smoothApproach(float& cur, float target, float dt, float rate) noexcept {
    const float diff = target - cur;
    if (std::fabs(diff) < 0.25f) {
        cur = target;
        return false;
    }
    const float k = 1.0f - std::exp(-rate * std::max(0.0f, dt));
    cur += diff * k;
    return true;
}

// Helper to draw a rounded drawer base flush with the top edge (no rounding on top corners!)
void fillTopAttachedDrawer(RenderCtx& ctx, const Rect& r, float bottomRadius, const Color& col) {
    const float rad = std::min({ bottomRadius, r.w * 0.5f, r.h * 0.5f });
    ctx.fillRoundedRect(r, rad, col);
    // Square off the top two corners so drawer melts seamlessly into the top screen frame border
    ctx.fillRect({ r.x, r.y, r.w, rad }, col);
}

} // namespace

void DashboardModule::LocalTween::to(float t, AnimCurve c, float animScale) noexcept {
    if (std::fabs(t - target) < 0.0005f) return;
    if (animScale <= 0.01f) {
        snap(t);
        return;
    }
    from = current;
    target = t;
    elapsed = 0.0f;
    duration = std::max(0.02f, curveBaseDuration(c) * animScale);
    curve = c;
    active = true;
}

bool DashboardModule::LocalTween::step(float dt) noexcept {
    if (!active) return false;
    elapsed += std::max(0.0f, dt);
    if (elapsed >= duration) {
        current = target;
        active = false;
        return false;
    }
    const float e = evalLocalCurve(curve, clamp01(elapsed / duration));
    current = from + (target - from) * e;
    return true;
}

DashboardModule::DashboardModule() {
    refreshDateTimeCache();
    computeLayout(lay_);
    revealSpring_.snap(0.0f);
    opacityT_ = opacity_ = 0.0f;
}

float DashboardModule::currentSlideY() const noexcept {
    const float maxOvershoot = kOvershootPad / (kHeight + 10.0f);
    const float eased = clampf(revealSpring_.value(), 0.0f, 1.0f + maxOvershoot);
    return -(1.0f - eased) * (kHeight + 10.0f);
}

Rect DashboardModule::getNominalBounds(const AppState& state) {
    const float bt = effBorder(state);
    const float w = std::min(kWidth, std::max(400.0f, state.monitorW - 120.0f));
    const float x = (state.monitorW - w) * 0.5f;
    return { x, bt, w, kHeight };
}

Rect DashboardModule::getBounds(const AppState& state) const {
    if (!isVisibleOrAnimating()) return {};
    Rect nom = getNominalBounds(state);
    nom.h += kOvershootPad;
    return nom;
}

Rect DashboardModule::getPanelRect(const AppState& state) const {
    if (!isVisibleOrAnimating()) return {};
    Rect nom = getNominalBounds(state);
    const float slideY = currentSlideY();
    const float visibleH = clampf(kHeight + slideY, 0.0f, kHeight + kOvershootPad);
    if (visibleH <= 0.5f) return {};
    return { nom.x, nom.y, nom.w, visibleH };
}

void DashboardModule::setRevealTarget(bool show, const AppState& state) {
    if (revealTarget_ != show) {
        revealTarget_ = show;
        isOpen_ = show;
        if (show) {
            revealSpring_.setParams(210.0f, 24.5f);
            refreshDateTimeCache();
            computeLayout(lay_);
            if (!initialized_) {
                cpuAnim_ = state.sys.cpuPercent;
                ramAnim_ = state.sys.ramPercent;
                diskAnim_ = state.sys.diskPercent;
                batAnim_ = state.sys.batteryPercent;
                initialized_ = true;
            }
        } else {
            revealSpring_.setParams(260.0f, 31.0f);
            pointerInside_ = false;
            hover_ = HoverTarget::None;
            refreshHoverT_.to(0.0f, AnimCurve::ExpressiveFastEffects, 1.0f);
            playHoverT_.to(0.0f, AnimCurve::ExpressiveFastEffects, 1.0f);
            weatherHoverT_.to(0.0f, AnimCurve::ExpressiveFastEffects, 1.0f);
        }
        const float scale = state.config.animScale;
        if (scale <= 0.05f) {
            revealSpring_.snap(show ? 1.0f : 0.0f);
            opacityT_ = opacity_ = show ? 1.0f : 0.0f;
        } else {
            revealSpring_.setTarget(show ? 1.0f : 0.0f);
        }
    }
}

bool DashboardModule::isVisibleOrAnimating() const noexcept {
    return revealTarget_ || revealSpring_.isActive() || revealSpring_.value() > 0.004f || opacity_ > 0.004f;
}

void DashboardModule::computeLayout(DashLayout& out) const {
    out = DashLayout{};
    out.root = { 0.0f, 0.0f, kWidth, kHeight };

    const float padX = 16.0f;
    const float topY = 12.0f;
    const float headerH = 34.0f;
    out.refreshBtn = { kWidth - padX - 28.0f, topY + 3.0f, 28.0f, 28.0f };

    const float contentY = topY + headerH + 8.0f; // 54
    const float contentH = kHeight - contentY - 16.0f; // 208
    const float gap = 12.0f;

    // Left column (248px): Media (114px) + Weather / Ambient art (82px)
    const float colLeftW = 248.0f;
    const float mediaH = 114.0f;
    out.mediaCard = { padX, contentY, colLeftW, mediaH };
    out.weatherCard = { padX, contentY + mediaH + gap, colLeftW, contentH - mediaH - gap };

    // Media control buttons & progress bar
    const float btnY = out.mediaCard.y + 62.0f;
    const float playSize = 28.0f;
    const float sideBtn = 24.0f;
    const float ctrlCenterX = out.mediaCard.right() - 56.0f;
    out.playBtn = { ctrlCenterX - playSize * 0.5f, btnY - playSize * 0.5f, playSize, playSize };
    out.prevBtn = { out.playBtn.left() - 6.0f - sideBtn, btnY - sideBtn * 0.5f, sideBtn, sideBtn };
    out.nextBtn = { out.playBtn.right() + 6.0f, btnY - sideBtn * 0.5f, sideBtn, sideBtn };
    out.progressBar = { out.mediaCard.x + 12.0f, out.mediaCard.bottom() - 22.0f,
                        out.mediaCard.w - 24.0f, 12.0f };

    // Center column (216px): Calendar mini-grid
    const float colMidX = out.mediaCard.right() + gap;
    const float colMidW = 216.0f;
    out.calendarCard = { colMidX, contentY, colMidW, contentH };

    // Right column (220px): System gauges card
    const float colRightX = out.calendarCard.right() + gap;
    const float colRightW = kWidth - padX - colRightX;
    out.gaugesCard = { colRightX, contentY, colRightW, contentH };
}

void DashboardModule::refreshDateTimeCache() {
    static constexpr const wchar_t* kMonths[12] = {
        L"January", L"February", L"March", L"April", L"May", L"June",
        L"July", L"August", L"September", L"October", L"November", L"December"
    };
    static constexpr const wchar_t* kWeekdays[7] = {
        L"Sunday", L"Monday", L"Tuesday", L"Wednesday", L"Thursday", L"Friday", L"Saturday"
    };

    SYSTEMTIME st{};
    GetLocalTime(&st);

    if (st.wHour != cachedHour_) {
        cachedHour_ = st.wHour;
        if (st.wHour < 5)       greetingPrefix_ = L"Good night";
        else if (st.wHour < 12) greetingPrefix_ = L"Good morning";
        else if (st.wHour < 18) greetingPrefix_ = L"Good afternoon";
        else                    greetingPrefix_ = L"Good evening";
    }

    if (st.wDay != cachedDay_ || st.wMonth != cachedMonth_ || st.wYear != cachedYear_) {
        cachedDay_ = st.wDay;
        cachedMonth_ = st.wMonth;
        cachedYear_ = st.wYear;

        daysInMonth_ = getDaysInMonth(cachedYear_, cachedMonth_);
        const int pm = (cachedMonth_ == 1) ? 12 : (cachedMonth_ - 1);
        const int py = (cachedMonth_ == 1) ? (cachedYear_ - 1) : cachedYear_;
        prevMonthDays_ = getDaysInMonth(py, pm);
        firstWeekday_ = dayOfWeek(cachedYear_, cachedMonth_, 1);

        const int wd = dayOfWeek(cachedYear_, cachedMonth_, cachedDay_);
        fullDateStr_ = std::wstring(kWeekdays[wd]) + L", " +
                       kMonths[cachedMonth_ - 1] + L" " +
                       std::to_wstring(cachedDay_);
        monthYearStr_ = std::wstring(kMonths[cachedMonth_ - 1]) + L" " +
                        std::to_wstring(cachedYear_);
    }
}

void DashboardModule::layout(const AppState& state) {
    (void)state;
    refreshDateTimeCache();
    computeLayout(lay_);
    if (!initialized_) {
        cpuAnim_ = state.sys.cpuPercent;
        ramAnim_ = state.sys.ramPercent;
        diskAnim_ = state.sys.diskPercent;
        batAnim_ = state.sys.batteryPercent;
        initialized_ = true;
    }
}

void DashboardModule::onOpen(const AppState& state) {
    setRevealTarget(true, state);
    state.animTick();
    state.redraw();
}

void DashboardModule::onClose() {
    revealTarget_ = false;
    isOpen_ = false;
    revealSpring_.setParams(260.0f, 31.0f);
    revealSpring_.setTarget(0.0f);
    pointerInside_ = false;
    hover_ = HoverTarget::None;
    refreshHoverT_.to(0.0f, AnimCurve::ExpressiveFastEffects, 1.0f);
    playHoverT_.to(0.0f, AnimCurve::ExpressiveFastEffects, 1.0f);
    weatherHoverT_.to(0.0f, AnimCurve::ExpressiveFastEffects, 1.0f);
}

bool DashboardModule::update(float dt, const AppState& state) {
    refreshDateTimeCache();

    dt = clampf(dt, 0.0005f, 0.05f);
    const float rawScale = state.config.animScale;
    const float scale = (rawScale > 0.05f) ? rawScale : 1.0f;
    bool animating = false;

    // Velocity-preserving plush spring slide + continuous smoothstep opacity fade (matches DockModule)
    if (rawScale <= 0.05f) {
        revealSpring_.snap(revealTarget_ ? 1.0f : 0.0f);
        opacityT_ = opacity_ = revealTarget_ ? 1.0f : 0.0f;
    } else {
        const float springDt = dt / clampf(rawScale, 0.25f, 3.0f);
        animating |= revealSpring_.update(springDt);
        if (!revealTarget_ && !revealSpring_.isActive() && revealSpring_.value() <= 0.004f) {
            revealSpring_.snap(0.0f);
        }
        const float opDur = (revealTarget_ ? 0.30f : 0.24f) * scale;
        const float opStep = dt / std::max(0.05f, opDur);
        const float opTarget = revealTarget_ ? 1.0f : 0.0f;
        if (std::fabs(opacityT_ - opTarget) > 0.001f) {
            if (opacityT_ < opTarget) opacityT_ = std::min(opTarget, opacityT_ + opStep);
            else opacityT_ = std::max(opTarget, opacityT_ - opStep);
            animating = true;
        } else {
            opacityT_ = opTarget;
        }
        const float t = clamp01(opacityT_);
        opacity_ = t * t * (3.0f - 2.0f * t);
        if (revealTarget_ && opacity_ >= 0.995f) opacity_ = 1.0f;
        else if (!revealTarget_ && opacity_ <= 0.005f) opacity_ = 0.0f;
    }

    animating |= refreshHoverT_.step(dt);
    animating |= playHoverT_.step(dt);
    animating |= weatherHoverT_.step(dt);

    const bool visible = isVisibleOrAnimating();
    if (visible) {
        animating |= smoothApproach(cpuAnim_, clampf(state.sys.cpuPercent, 0.0f, 100.0f), dt, 7.0f);
        animating |= smoothApproach(ramAnim_, clampf(state.sys.ramPercent, 0.0f, 100.0f), dt, 7.0f);
        animating |= smoothApproach(diskAnim_, clampf(state.sys.diskPercent, 0.0f, 100.0f), dt, 6.0f);
        if (state.sys.hasBattery) {
            animating |= smoothApproach(batAnim_, clampf(state.sys.batteryPercent, 0.0f, 100.0f), dt, 6.0f);
        }

        if (state.config.showWeather) {
            if (state.weather.loading) {
                refreshSpinDeg_ = std::fmod(refreshSpinDeg_ + dt * 360.0f, 360.0f);
                animating = true;
            } else if (refreshSpinDeg_ > 0.5f) {
                refreshSpinDeg_ += dt * 420.0f;
                if (refreshSpinDeg_ >= 360.0f) {
                    refreshSpinDeg_ = 0.0f;
                } else {
                    animating = true;
                }
            }
        } else {
            refreshSpinDeg_ = 0.0f;
            if (hover_ == HoverTarget::Refresh) hover_ = HoverTarget::None;
            if (refreshHoverT_.target != 0.0f) {
                refreshHoverT_.to(0.0f, AnimCurve::ExpressiveFastEffects, scale);
            }
        }

        if (revealTarget_ && state.media.available && state.media.playing) {
            eqPhase_ = std::fmod(eqPhase_ + dt * 4.8f, 6.2831853f * 4.0f);
            animating = true;
        }

        if (!state.config.showWeather) {
            ambientTime_ += dt;
            if (ambientTime_ > 3600.0f) {
                ambientTime_ = std::fmod(ambientTime_, 3600.0f);
            }
            if (modeFlashT_ > 0.001f) {
                modeFlashT_ = std::max(0.0f, modeFlashT_ - dt * 2.8f);
            }
            animating = true;
        }
    }

    return animating;
}

void DashboardModule::render(RenderCtx& ctx, const AppState& state) {
    if (!isVisibleOrAnimating()) return;

    const float effAlpha = (opacity_ >= 0.995f) ? 1.0f : clamp01(opacity_);
    if (effAlpha <= 0.005f) return;

    const Palette& p = state.palette;
    const float slideY = currentSlideY();
    const float sx = (ctx.width() > 0.0f) ? (ctx.width() / kWidth) : 1.0f;

    ctx.pushOpacity(effAlpha);
    ctx.pushClipRect({ 0.0f, 0.0f, std::max(kWidth, ctx.width()), kHeight + kOvershootPad });
    if (std::fabs(sx - 1.0f) > 0.005f) {
        ctx.pushScale(sx, 1.0f, 0.0f, 0.0f);
    }
    ctx.pushTranslate(0.0f, slideY);

    // Drawer base surface (top corners square to melt into border fillets, bottom corners R=drawerCornerRadius)
    const float cornerR = clampf(state.config.drawerCornerRadius, 0.0f, 36.0f);
    const Color bg = p.surface.withAlpha(state.config.surfaceAlpha);
    // Top extension hides any gap against the top screen border during bouncy overshoot
    ctx.fillRect({ 0.0f, -24.0f, kWidth, 24.0f + std::min(cornerR, kHeight * 0.5f) }, bg);
    fillTopAttachedDrawer(ctx, lay_.root, cornerR, bg);

    // Subtle inner bottom rim highlight
    ctx.strokeRoundedRect({ 0.5f, -cornerR, kWidth - 1.0f, kHeight + cornerR - 0.5f },
                          cornerR, 1.0f, p.outlineVariant.withAlpha(0.18f));

    renderHeader(ctx, state, lay_);
    renderMediaCard(ctx, state, lay_);
    if (state.config.showWeather) {
        renderWeatherCard(ctx, state, lay_);
    } else {
        renderAmbientCard(ctx, state, lay_);
    }
    renderCalendarCard(ctx, state, lay_);
    renderGaugesCard(ctx, state, lay_);

    ctx.popTransform();
    if (std::fabs(sx - 1.0f) > 0.005f) {
        ctx.popTransform();
    }
    ctx.popClipRect();
    ctx.popOpacity();
}

void DashboardModule::renderHeader(RenderCtx& ctx, const AppState& state, const DashLayout& lay) {
    const Palette& p = state.palette;
    const std::wstring user = state.sys.userName.empty() ? L"User" : state.sys.userName;
    const std::wstring greeting = greetingPrefix_ + L", " + user;

    const Rect greetR{ 18.0f, 10.0f, 360.0f, 22.0f };
    ctx.drawText(greeting, greetR, 15.0f, FontWeight::SemiBold, p.onSurface,
                 HAlign::Left, VAlign::Center, FontFamily::Sans, true, false);

    const Rect dateR{ 18.0f, 31.0f, 320.0f, 16.0f };
    ctx.drawText(fullDateStr_, dateR, 11.5f, FontWeight::Medium, p.onSurfaceVariant,
                 HAlign::Left, VAlign::Center, FontFamily::Sans, true, false);

    // Uptime badge
    const bool showWeather = state.config.showWeather;
    const uint64_t upSec = hasUptimeOverride_ ? uptimeOverrideSec_ : state.sys.uptimeSeconds;
    if (upSec > 0) {
        const std::wstring upStr = formatUptime(upSec);
        const Vec2 sz = ctx.measureText(upStr, 11.0f, FontWeight::Medium, FontFamily::Mono);
        const float pillW = std::max(64.0f, sz.x + 18.0f);
        const float pillRight = showWeather ? (lay.refreshBtn.left() - 10.0f) : lay.refreshBtn.right();
        const Rect upR{ pillRight - pillW, lay.refreshBtn.y + 3.0f, pillW, 22.0f };
        ctx.fillRoundedRect(upR, 11.0f, p.surfaceContainer.withAlpha(0.95f));
        ctx.strokeRoundedRect(upR, 11.0f, 1.0f, p.outlineVariant.withAlpha(0.18f));
        ctx.drawText(upStr, upR, 10.5f, FontWeight::Medium, p.onSurfaceVariant,
                     HAlign::Center, VAlign::Center, FontFamily::Mono, false, true);
    }

    // Weather refresh button (only shown when opt-in weather is enabled)
    if (showWeather) {
        const Rect& rb = lay.refreshBtn;
        const float hov = clamp01(refreshHoverT_.current);
        const Color rBg = Color::lerp(p.surfaceContainer, p.surfaceContainerHigh, hov);
        ctx.fillRoundedRect(rb, 14.0f, rBg);
        ctx.strokeRoundedRect(rb, 14.0f, 1.0f, p.outlineVariant.withAlpha(0.18f + 0.25f * hov));

        const Color rIcon = Color::lerp(p.onSurfaceVariant, p.primary, state.weather.loading ? 1.0f : hov);
        ctx.pushRotate(refreshSpinDeg_, rb.centerX(), rb.centerY());
        ctx.drawIconGlyph(icons::Refresh, rb, 12.5f, rIcon);
        ctx.popTransform();
    }
}

void DashboardModule::renderMediaCard(RenderCtx& ctx, const AppState& state, const DashLayout& lay) {
    const Palette& p = state.palette;
    const Rect& mc = lay.mediaCard;

    ctx.fillRoundedRect(mc, 18.0f, p.surfaceContainer);
    ctx.strokeRoundedRect(mc, 18.0f, 1.0f, p.outlineVariant.withAlpha(0.14f));

    // Album art / Music icon badge
    const Rect artR{ mc.x + 12.0f, mc.y + 12.0f, 50.0f, 50.0f };
    const Color artBg = state.media.available
        ? p.primaryContainer
        : p.surfaceContainerHigh;
    ctx.fillRoundedRect(artR, 14.0f, artBg);
    ctx.drawMediaIcon(MediaIconKind::MusicNote, artR.inset(13.0f),
                      state.media.available ? p.primary : p.onSurfaceVariant.withAlpha(0.55f));

    // Title & Artist
    const float textX = artR.right() + 10.0f;
    const float textW = mc.right() - 12.0f - textX;
    if (state.media.available) {
        const std::wstring title = state.media.title.empty() ? L"Unknown title" : state.media.title;
        const std::wstring artist = !state.media.artist.empty()
            ? state.media.artist
            : (!state.media.sourceApp.empty() ? state.media.sourceApp : L"Media");

        ctx.drawText(title, { textX, mc.y + 13.0f, textW - 26.0f, 19.0f },
                     13.0f, FontWeight::SemiBold, p.onSurface,
                     HAlign::Left, VAlign::Center, FontFamily::Sans, true, false);
        ctx.drawText(artist, { textX, mc.y + 32.0f, textW - 26.0f, 16.0f },
                     11.0f, FontWeight::Medium, p.onSurfaceVariant,
                     HAlign::Left, VAlign::Center, FontFamily::Sans, true, false);

        // Animated equalizer bars ONLY when playing
        if (state.media.playing) {
            const float eqBaseY = mc.y + 38.0f;
            const float eqRightX = mc.right() - 13.0f;
            for (int i = 0; i < 4; ++i) {
                const float wave = 0.5f + 0.5f * std::sin(eqPhase_ + static_cast<float>(i) * 1.45f);
                const float bh = 4.0f + wave * 13.0f;
                const float bx = eqRightX - static_cast<float>(3 - i) * 5.0f - 3.0f;
                ctx.fillRoundedRect({ bx, eqBaseY - bh, 3.0f, bh }, 1.5f,
                                    p.primary.withAlpha(0.75f + 0.25f * wave));
            }
        }
    } else {
        ctx.drawText(L"Nothing playing", { textX, mc.y + 16.0f, textW, 19.0f },
                     13.0f, FontWeight::SemiBold, p.onSurfaceVariant,
                     HAlign::Left, VAlign::Center, FontFamily::Sans, true, false);
        ctx.drawText(L"Media controls ready", { textX, mc.y + 35.0f, textW, 16.0f },
                     11.0f, FontWeight::Regular, p.onSurfaceVariant.withAlpha(0.65f),
                     HAlign::Left, VAlign::Center, FontFamily::Sans, true, false);
    }

    // Transport buttons
    const Color sideCol = state.media.available
        ? p.onSurfaceVariant
        : p.onSurfaceVariant.withAlpha(0.45f);

    if (hover_ == HoverTarget::Prev) {
        ctx.fillCircle(lay.prevBtn.centerX(), lay.prevBtn.centerY(), 12.0f, p.surfaceContainerHighest);
    }
    ctx.drawMediaIcon(MediaIconKind::Prev, lay.prevBtn.inset(6.0f), sideCol);

    const float pHov = clamp01(playHoverT_.current);
    const float playR = 14.0f + pHov * 1.2f;
    const Color playBg = state.media.available
        ? p.primary
        : p.surfaceContainerHighest;
    const Color playFg = state.media.available
        ? p.onPrimary
        : p.onSurfaceVariant;
    ctx.fillCircle(lay.playBtn.centerX(), lay.playBtn.centerY(), playR, playBg);
    ctx.drawMediaIcon(state.media.playing ? MediaIconKind::Pause : MediaIconKind::Play,
                      lay.playBtn.inset(7.5f), playFg);

    if (hover_ == HoverTarget::Next) {
        ctx.fillCircle(lay.nextBtn.centerX(), lay.nextBtn.centerY(), 12.0f, p.surfaceContainerHighest);
    }
    ctx.drawMediaIcon(MediaIconKind::Next, lay.nextBtn.inset(6.0f), sideCol);

    // Sleek linear progress bar + timestamps
    const float prog = (state.media.available && state.media.durationSec > 0.5)
        ? clamp01(static_cast<float>(state.media.positionSec / state.media.durationSec))
        : 0.0f;

    const Rect barR{ lay.progressBar.x, lay.progressBar.centerY() - 2.0f, lay.progressBar.w, 4.0f };
    ctx.fillLinearBar(barR, prog, p.surfaceContainerHighest,
                      state.media.available ? p.primary : p.outlineVariant.withAlpha(0.4f), 2.0f);

    if (state.media.available && state.media.durationSec > 0.5) {
        const std::wstring curStr = formatTimeMmSs(state.media.positionSec);
        const std::wstring durStr = formatTimeMmSs(state.media.durationSec);
        const float timeY = lay.progressBar.top() - 12.0f;
        ctx.drawText(curStr, { barR.x, timeY, 44.0f, 12.0f }, 9.5f, FontWeight::Medium,
                     p.onSurfaceVariant.withAlpha(0.75f), HAlign::Left, VAlign::Center,
                     FontFamily::Mono, false, true);
        ctx.drawText(durStr, { barR.right() - 44.0f, timeY, 44.0f, 12.0f }, 9.5f, FontWeight::Medium,
                     p.onSurfaceVariant.withAlpha(0.75f), HAlign::Right, VAlign::Center,
                     FontFamily::Mono, false, true);
    }
}

void DashboardModule::renderWeatherCard(RenderCtx& ctx, const AppState& state, const DashLayout& lay) {
    const Palette& p = state.palette;
    const Rect& wc = lay.weatherCard;
    const float hov = clamp01(weatherHoverT_.current);

    ctx.fillRoundedRect(wc, 18.0f, Color::lerp(p.surfaceContainer, p.surfaceContainerHigh, hov * 0.55f));
    ctx.strokeRoundedRect(wc, 18.0f, 1.0f, p.outlineVariant.withAlpha(0.14f + 0.14f * hov));

    const Rect iconR{ wc.x + 12.0f, wc.centerY() - 22.0f, 44.0f, 44.0f };

    if (state.weather.available) {
        const bool isF = useFahrenheit(state);
        ctx.drawWeatherIcon(state.weather.iconKind, iconR, p.tertiary, p.primary);

        const float x = iconR.right() + 8.0f;
        ctx.drawText(formatTemp(state.weather.tempC, isF), { x, wc.y + 12.0f, 64.0f, 30.0f },
                     24.0f, FontWeight::Bold, p.onSurface,
                     HAlign::Left, VAlign::Center, FontFamily::Sans, false, true);

        const std::wstring cond = state.weather.condition.empty() ? L"Clear" : state.weather.condition;
        ctx.drawText(cond, { x, wc.y + 42.0f, 118.0f, 16.0f },
                     11.0f, FontWeight::Medium, p.onSurfaceVariant,
                     HAlign::Left, VAlign::Center, FontFamily::Sans, true, false);

        wchar_t hlBuf[48];
        std::swprintf(hlBuf, 48, L"H:%.0f\u00B0  L:%.0f\u00B0",
                      convertTemp(state.weather.highC, isF),
                      convertTemp(state.weather.lowC, isF));
        ctx.drawText(hlBuf, { x, wc.y + 57.0f, 110.0f, 15.0f },
                     10.0f, FontWeight::Medium, p.onSurfaceVariant.withAlpha(0.75f),
                     HAlign::Left, VAlign::Center, FontFamily::Sans, false, true);

        // Right meta: city, humidity & wind
        const float rx = wc.right() - 88.0f;
        const std::wstring city = state.weather.city.empty() ? L"Local" : state.weather.city;
        ctx.drawText(city, { rx, wc.y + 16.0f, 76.0f, 16.0f },
                     10.5f, FontWeight::SemiBold, p.primary,
                     HAlign::Right, VAlign::Center, FontFamily::Sans, true, false);

        wchar_t humBuf[32];
        std::swprintf(humBuf, 32, L"%d%% hum", state.weather.humidity);
        ctx.drawText(humBuf, { rx, wc.y + 34.0f, 76.0f, 14.0f },
                     10.0f, FontWeight::Regular, p.onSurfaceVariant.withAlpha(0.8f),
                     HAlign::Right, VAlign::Center, FontFamily::Sans, false, true);

        wchar_t windBuf[32];
        if (isF) {
            std::swprintf(windBuf, 32, L"%.0f mph", state.weather.windKmh * 0.621371f);
        } else {
            std::swprintf(windBuf, 32, L"%.0f km/h", state.weather.windKmh);
        }
        ctx.drawText(windBuf, { rx, wc.y + 49.0f, 76.0f, 14.0f },
                     10.0f, FontWeight::Regular, p.onSurfaceVariant.withAlpha(0.8f),
                     HAlign::Right, VAlign::Center, FontFamily::Sans, false, true);
    } else {
        ctx.drawWeatherIcon(WeatherIconKind::Unknown, iconR,
                            p.onSurfaceVariant.withAlpha(0.55f), p.outlineVariant);
        const float x = iconR.right() + 10.0f;
        const std::wstring title = state.weather.loading ? L"Updating weather..." : L"Offline";
        const std::wstring sub = state.weather.loading ? L"Fetching forecast" : L"Click to refresh";
        ctx.drawText(title, { x, wc.y + 22.0f, wc.right() - x - 12.0f, 20.0f },
                     13.0f, FontWeight::SemiBold, p.onSurfaceVariant,
                     HAlign::Left, VAlign::Center, FontFamily::Sans, true, false);
        ctx.drawText(sub, { x, wc.y + 42.0f, wc.right() - x - 12.0f, 16.0f },
                     11.0f, FontWeight::Regular, p.onSurfaceVariant.withAlpha(0.65f),
                     HAlign::Left, VAlign::Center, FontFamily::Sans, true, false);
    }
}

void DashboardModule::renderAmbientCelestia(RenderCtx& ctx, const Rect& wc,
                                            const Palette& p, bool darkMode) {
    constexpr float kTwoPi = 6.2831853f;
    const float t = ambientTime_;

    // Rich velvety atmospheric vertical gradient backdrop
    const Color topSky = darkMode
        ? Color::lerp(p.surfaceContainerLowest, p.primaryContainer, 0.28f)
        : Color::lerp(p.surfaceContainerLow, p.primaryContainer, 0.42f);
    const Color botSky = darkMode
        ? Color::lerp(p.surfaceContainerLowest, p.tertiary, 0.14f)
        : Color::lerp(p.surfaceContainer, Color::lerp(p.primaryContainer, p.tertiary, 0.35f), 0.32f);
    ctx.fillVerticalGradientRect(wc, topSky, botSky);

    // Soft drifting radial nebula glow (zero hard edges!)
    ctx.fillRadialGlow(wc.x + 56.0f + std::sin(t * 0.35f) * 8.0f,
                       wc.y + 28.0f + std::cos(t * 0.28f) * 4.0f,
                       76.0f, p.primary.withAlpha(darkMode ? 0.26f : 0.20f), p.primary.withAlpha(0.0f));
    ctx.fillRadialGlow(wc.x + 190.0f + std::cos(t * 0.25f) * 14.0f,
                       wc.y + 22.0f + std::sin(t * 0.31f) * 5.0f,
                       84.0f, p.tertiary.withAlpha(darkMode ? 0.22f : 0.16f), p.tertiary.withAlpha(0.0f));
    ctx.fillRadialGlow(wc.x + 128.0f + std::sin(t * 0.22f + 1.2f) * 18.0f,
                       wc.y + 66.0f,
                       88.0f, p.secondary.withAlpha(darkMode ? 0.18f : 0.14f), p.secondary.withAlpha(0.0f));

    // Deterministic twinkling starfield
    struct Star { float x, y, r, phase, speed; bool sparkle; };
    static constexpr Star kStars[16] = {
        {  20.0f, 14.0f, 0.9f, 0.4f, 1.5f, false },
        {  34.0f, 44.0f, 0.8f, 1.8f, 1.2f, false },
        {  82.0f, 13.0f, 1.0f, 2.5f, 1.9f, false },
        {  98.0f, 28.0f, 0.8f, 0.9f, 1.3f, false },
        { 118.0f, 11.0f, 1.3f, 3.1f, 1.7f, true  },
        { 139.0f, 24.0f, 0.8f, 4.2f, 1.4f, false },
        { 156.0f, 15.0f, 1.0f, 5.1f, 2.1f, false },
        { 176.0f, 31.0f, 0.9f, 1.2f, 1.6f, false },
        { 196.0f, 12.0f, 1.4f, 0.1f, 1.8f, true  },
        { 214.0f, 26.0f, 0.9f, 2.8f, 1.5f, false },
        { 232.0f, 16.0f, 0.8f, 4.7f, 2.0f, false },
        { 226.0f, 38.0f, 0.8f, 3.6f, 1.1f, false },
        {  72.0f, 38.0f, 0.7f, 5.5f, 1.4f, false },
        { 148.0f, 39.0f, 0.7f, 2.1f, 1.3f, false },
        {  14.0f, 34.0f, 0.7f, 1.5f, 1.7f, false },
        { 186.0f, 42.0f, 0.7f, 4.0f, 1.2f, false },
    };

    const Color starCol = darkMode ? Color::lerp(p.onSurface, p.tertiary, 0.35f)
                                   : Color::lerp(p.primary, p.tertiary, 0.4f);
    for (const auto& s : kStars) {
        const float tw = 0.35f + 0.65f * (0.5f + 0.5f * std::sin(t * s.speed + s.phase));
        const float sx = wc.x + s.x;
        const float sy = wc.y + s.y;
        ctx.fillCircle(sx, sy, s.r * (0.85f + 0.3f * tw), starCol.withAlpha(0.28f + 0.62f * tw));
        if (s.sparkle && tw > 0.5f) {
            const float arm = 3.2f * tw;
            ctx.fillLine({ sx - arm, sy }, { sx + arm, sy }, 0.9f, starCol.withAlpha(0.55f * tw));
            ctx.fillLine({ sx, sy - arm }, { sx, sy + arm }, 0.9f, starCol.withAlpha(0.55f * tw));
        }
    }

    // Subtle periodic shooting star across the upper sky
    const float shootCycle = std::fmod(t, 6.8f);
    if (shootCycle < 0.85f) {
        const float u = shootCycle / 0.85f;
        const float ease = 1.0f - (1.0f - u) * (1.0f - u);
        const float hx = wc.x + 122.0f + ease * 118.0f;
        const float hy = wc.y + 8.0f + ease * 26.0f;
        const float alpha = std::sin(u * 3.14159265f);
        ctx.fillLine({ hx - 26.0f, hy - 5.7f }, { hx, hy }, 1.2f,
                     p.tertiary.withAlpha(0.45f * alpha));
        ctx.fillCircle(hx, hy, 1.5f, starCol.withAlpha(0.9f * alpha));
    }

    // Signature ringed celestial orb (upper-left focal point)
    const float px = wc.x + 54.0f;
    const float py = wc.y + 29.0f + std::sin(t * 0.8f) * 1.6f;
    const float pulse = 0.5f + 0.5f * std::sin(t * 1.4f);
    ctx.fillRadialGlow(px, py, 28.0f + pulse * 5.0f,
                       p.primary.withAlpha(0.32f), p.primary.withAlpha(0.0f));

    // Tilted back orbital ring
    const float ringRx = 18.5f;
    const float ringRy = 5.8f;
    const float tilt = -0.36f;
    const float cosT = std::cos(tilt);
    const float sinT = std::sin(tilt);
    auto ringPt = [&](float ang) -> Vec2 {
        const float lx = std::cos(ang) * ringRx;
        const float ly = std::sin(ang) * ringRy;
        return { px + lx * cosT - ly * sinT, py + lx * sinT + ly * cosT };
    };
    Vec2 backArc[17];
    for (int i = 0; i <= 16; ++i) {
        backArc[i] = ringPt(3.14159265f + static_cast<float>(i) * (3.14159265f / 16.0f));
    }
    ctx.strokePolyline(backArc, 17, 1.4f, p.tertiary.withAlpha(0.32f));

    // Planet body with soft lit crescent highlight
    const Color orbBase = Color::lerp(p.primary, p.secondary, 0.25f);
    ctx.fillCircle(px, py, 8.8f, orbBase);
    ctx.fillRadialGlow(px - 2.6f, py - 2.8f, 6.2f,
                       Color::lerp(orbBase, darkMode ? p.onSurface : Color{ 1, 1, 1, 1 }, 0.55f).withAlpha(0.75f),
                       orbBase.withAlpha(0.0f));

    // Front orbital ring arc (smooth polyline, zero joint beading)
    Vec2 frontArc[17];
    for (int i = 0; i <= 16; ++i) {
        frontArc[i] = ringPt(static_cast<float>(i) * (3.14159265f / 16.0f));
    }
    ctx.strokePolyline(frontArc, 17, 1.55f, p.tertiary.withAlpha(0.90f));

    // Orbiting moon dot
    const float moonAng = std::fmod(t * 1.15f, kTwoPi);
    const Vec2 mp = ringPt(moonAng);
    const bool moonFront = std::sin(moonAng) >= 0.0f;
    if (moonFront || std::hypot(mp.x - px, mp.y - py) > 9.4f) {
        ctx.fillCircle(mp.x, mp.y, moonFront ? 2.2f : 1.7f,
                       Color::lerp(p.onSurface, p.tertiary, 0.4f).withAlpha(moonFront ? 0.95f : 0.6f));
    }

    // 3 flowing harmonic aurora silk waves sweeping across the lower canvas
    struct WaveDef {
        float baseY, amp1, freq1, speed1, amp2, freq2, speed2, phase;
        float fillAlpha, crestAlpha;
        int colIdx;
    };
    static constexpr WaveDef kWaves[3] = {
        { 51.0f, 8.5f, 0.024f, 0.85f, 3.8f, 0.052f, -1.25f, 0.0f, 0.20f, 0.68f, 2 },
        { 59.0f, 7.2f, 0.030f, -1.05f, 3.2f, 0.060f, 0.90f, 1.9f, 0.24f, 0.78f, 1 },
        { 67.0f, 5.5f, 0.036f, 1.35f, 2.4f, 0.072f, -1.45f, 3.4f, 0.28f, 0.92f, 0 },
    };

    const Color waveCols[3] = { p.primary, p.secondary, p.tertiary };
    static constexpr int kPts = 49;
    Vec2 ridge[kPts];
    const float step = wc.w / static_cast<float>(kPts - 1);
    for (const auto& w : kWaves) {
        const Color col = waveCols[w.colIdx];
        const Color crest = Color::lerp(col, darkMode ? p.onSurface : Color{ 1, 1, 1, 1 }, 0.38f);
        for (int i = 0; i < kPts; ++i) {
            const float lx = static_cast<float>(i) * step;
            const float wy = wc.y + w.baseY
                           + std::sin(lx * w.freq1 + t * w.speed1 + w.phase) * w.amp1
                           + std::sin(lx * w.freq2 + t * w.speed2 + w.phase * 1.7f) * w.amp2;
            ridge[i] = { wc.x + lx, wy };
        }

        // True smooth GPU-filled linear gradient wave (zero seams or vertical stripes)
        ctx.fillWaveArea(ridge, kPts, wc.bottom() + 2.0f,
                         col.withAlpha(w.fillAlpha * 1.4f),
                         col.withAlpha(0.02f));

        // Continuous silky outer glow + razor-smooth luminous crest (zero joint beading!)
        ctx.strokePolyline(ridge, kPts, 4.0f, col.withAlpha(w.crestAlpha * 0.22f));
        ctx.strokePolyline(ridge, kPts, 1.5f, crest.withAlpha(w.crestAlpha));
    }
}

void DashboardModule::renderAmbientAscii(RenderCtx& ctx, const Rect& wc,
                                         const Palette& p, bool darkMode) {
    const float t = ambientTime_;

    // Recessed terminal-inspired surface
    const Color bg = darkMode
        ? Color::lerp(p.surfaceContainerLow, Color{ 0.02f, 0.03f, 0.06f, 1.0f }, 0.68f)
        : Color::lerp(p.surfaceContainerLow, p.surfaceContainerHighest, 0.35f);
    ctx.fillRect(wc, bg);

    // Soft radial ambient glows behind moon & horizon (zero hard edges)
    ctx.fillRadialGlow(wc.x + 188.0f, wc.y + 24.0f, 66.0f,
                       p.tertiary.withAlpha(darkMode ? 0.22f : 0.16f), p.tertiary.withAlpha(0.0f));
    ctx.fillRadialGlow(wc.x + 86.0f, wc.y + 68.0f, 82.0f,
                       p.primary.withAlpha(darkMode ? 0.20f : 0.14f), p.primary.withAlpha(0.0f));

    // Ultra-subtle horizontal scanlines
    const Color scanCol = (darkMode ? Color{ 1, 1, 1, 1 } : Color{ 0, 0, 0, 1 }).withAlpha(0.025f);
    for (float y = wc.y + 2.0f; y < wc.bottom(); y += 3.0f) {
        ctx.fillRect({ wc.x, y, wc.w, 1.0f }, scanCol);
    }

    // Build 6 clean rows of 34-char animated ASCII landscape + moon + twinkling stars + ocean
    static constexpr int kCols = 34;
    auto blankRow = []() -> std::wstring { return std::wstring(kCols, L' '); };

    std::wstring r0 = blankRow();
    std::wstring r1 = blankRow();
    std::wstring r2 = blankRow();
    std::wstring r3 = blankRow();
    std::wstring r4 = blankRow();
    std::wstring r5 = blankRow();

    // Twinkling stars
    static constexpr wchar_t kStarFrames[4] = { L' ', L'.', L'+', L'*' };
    struct AsciiStar { int row, col; float speed, phase; };
    static constexpr AsciiStar kAS[11] = {
        { 0,  3, 1.3f, 0.2f }, { 0,  9, 1.8f, 1.4f }, { 0, 16, 1.1f, 3.0f },
        { 0, 30, 1.5f, 4.1f }, { 1,  5, 1.6f, 2.2f }, { 1, 13, 1.2f, 0.8f },
        { 1, 20, 1.9f, 3.7f }, { 1, 32, 1.4f, 5.0f }, { 2,  2, 1.7f, 1.1f },
        { 2, 15, 1.3f, 4.6f }, { 2, 31, 1.2f, 2.6f },
    };
    std::wstring* skyRows[3] = { &r0, &r1, &r2 };
    for (const auto& s : kAS) {
        const float v = 0.5f + 0.5f * std::sin(t * s.speed + s.phase);
        const int idx = std::clamp(static_cast<int>(v * 4.0f), 0, 3);
        (*skyRows[s.row])[s.col] = kStarFrames[idx];
    }

    // Drifting ASCII crescent moon / ringed orb
    const int moonOffset = static_cast<int>(std::round(std::sin(t * 0.45f) * 1.0f));
    const int mc = 24 + moonOffset;
    auto putStr = [&](std::wstring& row, int start, const wchar_t* s) {
        for (int i = 0; s[i] != L'\0'; ++i) {
            const int c = start + i;
            if (c >= 0 && c < kCols) row[c] = s[i];
        }
    };
    putStr(r0, mc, L".-.");
    putStr(r1, mc - 1, L"-(o)-");
    putStr(r2, mc, L"`-'");

    // Subtle periodic comet gliding across row 0 (passes cleanly behind planet)
    const float cometCycle = std::fmod(t * 6.5f, 62.0f);
    if (cometCycle < kCols - 2) {
        const int cx = static_cast<int>(cometCycle);
        if (cx >= 2 && r0[cx - 2] == L' ') r0[cx - 2] = L'-';
        if (cx >= 1 && r0[cx - 1] == L' ') r0[cx - 1] = L'=';
        if (r0[cx] == L' ') r0[cx] = L'*';
    }

    // Stylized alpine mountain silhouette on rows 2–3 (exact aligned slopes)
    //        0123456789012345678901234567890123
    const wchar_t* mtn2 = L"    /\\        /\\                  ";
    const wchar_t* mtn3 = L"  _/  \\  /\\  /  \\   /\\____/\\      ";
    for (int i = 0; i < kCols; ++i) {
        if (mtn2[i] != L' ' && mtn2[i] != L'\0') r2[i] = mtn2[i];
        if (mtn3[i] != L' ' && mtn3[i] != L'\0') r3[i] = mtn3[i];
    }

    // Animated rolling ASCII ocean waves on rows 4–5
    static constexpr wchar_t kWaveChars[5] = { L'~', L'~', L'-', L'\u2248', L'=' };
    for (int i = 0; i < kCols; ++i) {
        const float w4 = 0.5f + 0.5f * std::sin(static_cast<float>(i) * 0.42f - t * 2.4f);
        const float w5 = 0.5f + 0.5f * std::sin(static_cast<float>(i) * 0.34f + t * 1.9f + 1.4f);
        r4[i] = (w4 > 0.72f) ? L'\u2248' : (w4 > 0.35f ? L'~' : L'-');
        r5[i] = kWaveChars[std::clamp(static_cast<int>(w5 * 5.0f), 0, 4)];
    }

    // Exact monospace box centered in card with HAlign::Left so DirectWrite never shifts rows!
    const Vec2 gridSz = ctx.measureText(std::wstring(kCols, L'M'), 10.2f, FontWeight::Medium, FontFamily::Mono);
    const float gridW = std::min(wc.w - 16.0f, gridSz.x + 2.0f);
    const float gridX = wc.x + (wc.w - gridW) * 0.5f;
    const float lineH = 11.2f;
    const float startY = wc.y + (wc.h - lineH * 6.0f) * 0.5f;
    const Rect rowRect{ gridX, startY, gridW, lineH };

    const Color skyCol = Color::lerp(p.tertiary, darkMode ? p.onSurface : p.primary, 0.28f);
    const Color mtnCol = Color::lerp(p.secondary, p.onSurfaceVariant, 0.32f);
    ctx.drawText(r0, rowRect, 10.2f, FontWeight::Medium, skyCol.withAlpha(0.85f),
                 HAlign::Left, VAlign::Center, FontFamily::Mono, false, true);
    ctx.drawText(r1, { rowRect.x, startY + lineH * 1.0f, rowRect.w, lineH },
                 10.2f, FontWeight::SemiBold, skyCol,
                 HAlign::Left, VAlign::Center, FontFamily::Mono, false, true);
    ctx.drawText(r2, { rowRect.x, startY + lineH * 2.0f, rowRect.w, lineH },
                 10.2f, FontWeight::Medium, Color::lerp(skyCol, mtnCol, 0.55f),
                 HAlign::Left, VAlign::Center, FontFamily::Mono, false, true);
    ctx.drawText(r3, { rowRect.x, startY + lineH * 3.0f, rowRect.w, lineH },
                 10.2f, FontWeight::SemiBold, mtnCol,
                 HAlign::Left, VAlign::Center, FontFamily::Mono, false, true);
    ctx.drawText(r4, { rowRect.x, startY + lineH * 4.0f, rowRect.w, lineH },
                 10.2f, FontWeight::SemiBold, p.primary,
                 HAlign::Left, VAlign::Center, FontFamily::Mono, false, true);
    ctx.drawText(r5, { rowRect.x, startY + lineH * 5.0f, rowRect.w, lineH },
                 10.2f, FontWeight::Medium, p.primary.withAlpha(0.62f),
                 HAlign::Left, VAlign::Center, FontFamily::Mono, false, true);
}

void DashboardModule::renderAmbientOrbit(RenderCtx& ctx, const Rect& wc,
                                         const Palette& p, bool darkMode) {
    const float t = ambientTime_;
    const float cx = wc.centerX();
    const float cy = wc.centerY();

    // Rich vertical gradient backdrop
    const Color topBg = darkMode
        ? Color::lerp(p.surfaceContainerLowest, p.primaryContainer, 0.22f)
        : Color::lerp(p.surfaceContainerLow, Color::lerp(p.primaryContainer, p.secondary, 0.25f), 0.34f);
    const Color botBg = darkMode
        ? Color::lerp(p.surfaceContainerLowest, p.secondary, 0.12f)
        : Color::lerp(p.surfaceContainer, p.primaryContainer, 0.22f);
    ctx.fillVerticalGradientRect(wc, topBg, botBg);

    // Soft smooth radial core glow (zero hard edges)
    const float breathe = 0.5f + 0.5f * std::sin(t * 1.5f);
    ctx.fillRadialGlow(cx, cy, 86.0f + breathe * 10.0f,
                       p.primary.withAlpha(darkMode ? 0.24f : 0.16f), p.primary.withAlpha(0.0f));
    ctx.fillRadialGlow(cx, cy, 42.0f + breathe * 6.0f,
                       p.tertiary.withAlpha(darkMode ? 0.26f : 0.18f), p.tertiary.withAlpha(0.0f));

    // Delicate orbital guide rings + rotating arc sweeps
    ctx.strokeCircle(cx, cy, 20.0f, 1.0f, p.outlineVariant.withAlpha(0.18f));
    ctx.strokeCircle(cx, cy, 34.0f, 1.0f, p.outlineVariant.withAlpha(0.13f));
    ctx.strokeArc(cx, cy, 20.0f, std::fmod(t * 48.0f, 360.0f), 115.0f, 1.6f, p.primary.withAlpha(0.75f), true);
    ctx.strokeArc(cx, cy, 20.0f, std::fmod(t * 48.0f + 180.0f, 360.0f), 55.0f, 1.4f, p.tertiary.withAlpha(0.65f), true);
    ctx.strokeArc(cx, cy, 34.0f, std::fmod(-t * 28.0f, 360.0f), 90.0f, 1.3f, p.secondary.withAlpha(0.55f), true);

    // 9 harmonic constellation nodes drifting across full 248x82 canvas
    struct NodeDef { float rx, ry, fx, fy, px, py, r; int col; };
    static constexpr NodeDef kNodes[9] = {
        { 98.0f, 24.0f, 0.42f, 0.65f, 0.0f, 0.4f, 2.7f, 0 },
        { 90.0f, 27.0f, 0.36f, 0.54f, 1.7f, 2.1f, 2.2f, 2 },
        { 84.0f, 21.0f, 0.51f, 0.72f, 3.2f, 0.9f, 2.4f, 1 },
        { 72.0f, 29.0f, 0.45f, 0.39f, 4.5f, 2.8f, 2.1f, 0 },
        { 64.0f, 22.0f, 0.62f, 0.88f, 0.9f, 4.1f, 2.6f, 2 },
        { 56.0f, 26.0f, 0.55f, 0.47f, 2.4f, 5.2f, 2.0f, 1 },
        { 102.0f, 19.0f, 0.29f, 0.61f, 5.1f, 1.3f, 2.3f, 0 },
        { 78.0f, 25.0f, 0.33f, 0.81f, 1.2f, 3.4f, 2.0f, 2 },
        { 46.0f, 18.0f, 0.74f, 0.58f, 3.8f, 0.6f, 2.4f, 1 },
    };

    const Color cols[3] = { p.primary, p.secondary, p.tertiary };
    Vec2 pos[9];
    for (int i = 0; i < 9; ++i) {
        const auto& n = kNodes[i];
        pos[i] = {
            cx + std::sin(t * n.fx + n.px) * n.rx,
            cy + std::cos(t * n.fy + n.py) * n.ry
        };
    }

    // Proximity constellation filaments
    constexpr float kMaxDist = 72.0f;
    for (int i = 0; i < 9; ++i) {
        for (int j = i + 1; j < 9; ++j) {
            const float dx = pos[j].x - pos[i].x;
            const float dy = pos[j].y - pos[i].y;
            const float d = std::sqrt(dx * dx + dy * dy);
            if (d < kMaxDist) {
                const float strength = 1.0f - (d / kMaxDist);
                ctx.fillLine(pos[i], pos[j], 0.95f,
                             Color::lerp(cols[kNodes[i].col], cols[kNodes[j].col], 0.5f)
                                 .withAlpha(0.46f * strength * strength));
            }
        }
    }

    // Draw nodes with smooth soft radial halos
    for (int i = 0; i < 9; ++i) {
        const Color c = cols[kNodes[i].col];
        ctx.fillRadialGlow(pos[i].x, pos[i].y, kNodes[i].r * 4.2f,
                           c.withAlpha(0.45f), c.withAlpha(0.0f));
        ctx.fillCircle(pos[i].x, pos[i].y, kNodes[i].r,
                       Color::lerp(c, darkMode ? p.onSurface : Color{ 1, 1, 1, 1 }, 0.28f));
    }

    // Rotating central 4-point celestial spark
    ctx.pushRotate(std::fmod(t * 22.0f, 360.0f), cx, cy);
    const float arm = 6.8f + breathe * 1.6f;
    const Color sparkCol = Color::lerp(p.primary, p.onSurface, darkMode ? 0.45f : 0.15f);
    ctx.fillLine({ cx - arm, cy }, { cx + arm, cy }, 1.5f, sparkCol.withAlpha(0.9f));
    ctx.fillLine({ cx, cy - arm }, { cx, cy + arm }, 1.5f, sparkCol.withAlpha(0.9f));
    ctx.fillCircle(cx, cy, 3.0f, sparkCol);
    ctx.popTransform();
}

void DashboardModule::renderAmbientCard(RenderCtx& ctx, const AppState& state, const DashLayout& lay) {
    const Palette& p = state.palette;
    const Rect& wc = lay.weatherCard;
    const float hov = clamp01(weatherHoverT_.current);
    const bool darkMode = state.config.darkMode;

    // Clipped rounded ambient art canvas (zero bleed past 18px corners)
    ctx.pushClipRounded(wc, 18.0f);
    if (ambientMode_ == 1) {
        renderAmbientAscii(ctx, wc, p, darkMode);
    } else if (ambientMode_ == 2) {
        renderAmbientOrbit(ctx, wc, p, darkMode);
    } else {
        renderAmbientCelestia(ctx, wc, p, darkMode);
    }

    // Subtle soft flash pulse when cycling modes
    if (modeFlashT_ > 0.005f) {
        ctx.fillRect(wc, p.primary.withAlpha(0.18f * modeFlashT_));
    }

    // Tiny frosted mode indicator pill shown ONLY on hover (resting card is pure art!)
    if (hov > 0.02f) {
        static constexpr const wchar_t* kNames[3] = { L"Celestia", L"ASCII", L"Orbit" };
        const int modeIdx = std::clamp(ambientMode_, 0, 2);
        const std::wstring label = std::wstring(kNames[modeIdx]) + L"  " +
                                   std::to_wstring(modeIdx + 1) + L"/3";
        const Vec2 sz = ctx.measureText(label, 9.5f, FontWeight::SemiBold, FontFamily::Sans);
        const float pw = std::max(58.0f, sz.x + 14.0f);
        const Rect pillR{ wc.right() - 8.0f - pw, wc.bottom() - 8.0f - 18.0f, pw, 18.0f };
        ctx.fillRoundedRect(pillR, 9.0f, p.surfaceContainer.withAlpha(0.84f * hov));
        ctx.strokeRoundedRect(pillR, 9.0f, 1.0f, p.outlineVariant.withAlpha(0.28f * hov));
        ctx.drawText(label, pillR, 9.5f, FontWeight::SemiBold, p.onSurface.withAlpha(0.92f * hov),
                     HAlign::Center, VAlign::Center, FontFamily::Sans, false, true);
    }
    ctx.popClip();

    // Crisp outer glass rim matching sibling dashboard cards
    ctx.strokeRoundedRect(wc, 18.0f, 1.0f, p.outlineVariant.withAlpha(0.18f + 0.18f * hov));
}

void DashboardModule::renderCalendarCard(RenderCtx& ctx, const AppState& state, const DashLayout& lay) {
    (void)state;
    const Palette& p = state.palette;
    const Rect& cc = lay.calendarCard;

    ctx.fillRoundedRect(cc, 18.0f, p.surfaceContainer);
    ctx.strokeRoundedRect(cc, 18.0f, 1.0f, p.outlineVariant.withAlpha(0.14f));

    // Month & Year header
    ctx.drawText(monthYearStr_, { cc.x + 14.0f, cc.y + 10.0f, cc.w - 28.0f, 20.0f },
                 13.0f, FontWeight::SemiBold, p.onSurface,
                 HAlign::Left, VAlign::Center, FontFamily::Sans, true, false);

    // Day-of-week header
    static constexpr const wchar_t* kDow[7] = { L"Su", L"Mo", L"Tu", L"We", L"Th", L"Fr", L"Sa" };
    const float gridX = cc.x + 10.0f;
    const float gridW = cc.w - 20.0f;
    const float cellW = gridW / 7.0f;
    const float dowY = cc.y + 34.0f;

    for (int col = 0; col < 7; ++col) {
        const Color c = (col == 0 || col == 6)
            ? p.tertiary.withAlpha(0.85f)
            : p.onSurfaceVariant.withAlpha(0.80f);
        ctx.drawText(kDow[col], { gridX + static_cast<float>(col) * cellW, dowY, cellW, 18.0f },
                     10.0f, FontWeight::SemiBold, c,
                     HAlign::Center, VAlign::Center, FontFamily::Sans, false, false);
    }

    // 6x7 day grid
    const float gridY = dowY + 20.0f;
    const float cellH = (cc.bottom() - 10.0f - gridY) / 6.0f;

    for (int i = 0; i < 42; ++i) {
        const int row = i / 7;
        const int col = i % 7;
        const int dayOffset = i - firstWeekday_ + 1;

        int displayDay = dayOffset;
        bool inMonth = true;
        if (dayOffset <= 0) {
            displayDay = prevMonthDays_ + dayOffset;
            inMonth = false;
        } else if (dayOffset > daysInMonth_) {
            displayDay = dayOffset - daysInMonth_;
            inMonth = false;
        }

        const bool isToday = inMonth && (displayDay == cachedDay_);
        const Rect cell{ gridX + static_cast<float>(col) * cellW,
                         gridY + static_cast<float>(row) * cellH,
                         cellW, cellH };

        if (isToday) {
            const float rad = std::min(cellW, cellH) * 0.44f;
            ctx.fillCircle(cell.centerX(), cell.centerY(), rad, p.primary);
        }

        wchar_t numBuf[8];
        std::swprintf(numBuf, 8, L"%d", displayDay);

        Color textCol = isToday
            ? p.onPrimary
            : (inMonth ? p.onSurface : p.onSurfaceVariant.withAlpha(0.28f));

        ctx.drawText(numBuf, cell, 10.5f,
                     isToday ? FontWeight::Bold : FontWeight::Medium,
                     textCol, HAlign::Center, VAlign::Center,
                     FontFamily::Sans, false, true);
    }
}

void DashboardModule::drawRingGauge(RenderCtx& ctx, float cx, float cy, float radius, float strokeW,
                                    float percent, const Color& trackCol, const Color& accentCol,
                                    const std::wstring& label, const std::wstring& subLabel,
                                    const Palette& p) {
    const float pct = clampf(percent, 0.0f, 100.0f);
    ctx.strokeCircle(cx, cy, radius, strokeW, trackCol);
    if (pct > 0.5f) {
        ctx.strokeArc(cx, cy, radius, 0.0f, pct * 3.6f, strokeW, accentCol, true);
    }

    ctx.drawText(formatPct(pct), { cx - radius, cy - 10.0f, radius * 2.0f, 20.0f },
                 radius >= 24.0f ? 13.0f : 10.5f,
                 FontWeight::Bold, p.onSurface,
                 HAlign::Center, VAlign::Center, FontFamily::Sans, false, true);

    if (!label.empty()) {
        ctx.drawText(label, { cx - 42.0f, cy + radius + 5.0f, 84.0f, 15.0f },
                     10.5f, FontWeight::SemiBold, p.onSurfaceVariant,
                     HAlign::Center, VAlign::Center, FontFamily::Sans, false, false);
    }
    if (!subLabel.empty()) {
        ctx.drawText(subLabel, { cx - 46.0f, cy + radius + 19.0f, 92.0f, 13.0f },
                     9.5f, FontWeight::Regular, p.onSurfaceVariant.withAlpha(0.70f),
                     HAlign::Center, VAlign::Center, FontFamily::Sans, true, true);
    }
}

void DashboardModule::renderGaugesCard(RenderCtx& ctx, const AppState& state, const DashLayout& lay) {
    const Palette& p = state.palette;
    const Rect& gc = lay.gaugesCard;

    ctx.fillRoundedRect(gc, 18.0f, p.surfaceContainer);
    ctx.strokeRoundedRect(gc, 18.0f, 1.0f, p.outlineVariant.withAlpha(0.14f));

    ctx.drawText(L"System", { gc.x + 14.0f, gc.y + 10.0f, gc.w - 28.0f, 18.0f },
                 13.0f, FontWeight::SemiBold, p.onSurface,
                 HAlign::Left, VAlign::Center, FontFamily::Sans, false, false);

    const Color track = p.surfaceContainerHighest;

    wchar_t ramSub[48];
    if (state.sys.ramTotalGB > 0.1f) {
        std::swprintf(ramSub, 48, L"%.1f/%.1f GB", state.sys.ramUsedGB, state.sys.ramTotalGB);
    } else {
        ramSub[0] = L'\0';
    }

    wchar_t diskSub[48];
    if (state.sys.diskTotalGB > 0.1f) {
        std::swprintf(diskSub, 48, L"%.0f / %.0f GB", state.sys.diskUsedGB, state.sys.diskTotalGB);
    } else {
        diskSub[0] = L'\0';
    }

    if (state.sys.hasBattery) {
        // 2x2 ring gauge layout for laptops
        const float colL = gc.x + gc.w * 0.27f;
        const float colR = gc.x + gc.w * 0.73f;
        const float rowT = gc.y + 66.0f;
        const float rowB = gc.y + 148.0f;
        const float r = 22.0f;

        drawRingGauge(ctx, colL, rowT, r, 4.5f, cpuAnim_, track, p.primary, L"CPU", L"", p);
        drawRingGauge(ctx, colR, rowT, r, 4.5f, ramAnim_, track, p.tertiary, L"RAM", ramSub, p);
        drawRingGauge(ctx, colL, rowB, r, 4.5f, diskAnim_, track, p.secondary, L"Disk", L"", p);

        const Color batCol = state.sys.batteryCharging
            ? p.primary
            : (state.sys.batteryPercent < 20.0f ? p.error : p.secondary);
        drawRingGauge(ctx, colR, rowB, r, 4.5f, batAnim_, track, batCol,
                      state.sys.batteryCharging ? L"Charging" : L"Battery", L"", p);
    } else {
        // Balanced desktop layout: 2 large hero rings (CPU + RAM) + sleek bottom Disk pill card
        const float colL = gc.x + gc.w * 0.27f;
        const float colR = gc.x + gc.w * 0.73f;
        const float ringY = gc.y + 72.0f;
        const float r = 28.0f;

        drawRingGauge(ctx, colL, ringY, r, 5.5f, cpuAnim_, track, p.primary, L"CPU", L"Processor", p);
        drawRingGauge(ctx, colR, ringY, r, 5.5f, ramAnim_, track, p.tertiary, L"RAM", ramSub, p);

        // Sleek Disk row card at the bottom
        const Rect diskBox{ gc.x + 12.0f, gc.bottom() - 62.0f, gc.w - 24.0f, 50.0f };
        ctx.fillRoundedRect(diskBox, 13.0f, p.surfaceContainerLow);
        ctx.strokeRoundedRect(diskBox, 13.0f, 1.0f, p.outlineVariant.withAlpha(0.12f));

        const float dcx = diskBox.x + 26.0f;
        const float dcy = diskBox.centerY();
        drawRingGauge(ctx, dcx, dcy, 16.0f, 3.8f, diskAnim_, track, p.secondary, L"", L"", p);

        const float tx = diskBox.x + 52.0f;
        const float tw = diskBox.right() - 12.0f - tx;
        ctx.drawText(L"Disk C:", { tx, diskBox.y + 8.0f, 60.0f, 16.0f },
                     11.5f, FontWeight::SemiBold, p.onSurface,
                     HAlign::Left, VAlign::Center, FontFamily::Sans, false, false);
        ctx.drawText(diskSub, { tx + 52.0f, diskBox.y + 8.0f, tw - 52.0f, 16.0f },
                     10.0f, FontWeight::Medium, p.onSurfaceVariant.withAlpha(0.8f),
                     HAlign::Right, VAlign::Center, FontFamily::Sans, true, true);

        ctx.fillLinearBar({ tx, diskBox.bottom() - 15.0f, tw, 5.0f },
                          clamp01(diskAnim_ * 0.01f), track, p.secondary, 2.5f);
    }
}

bool DashboardModule::onMouseMove(float x, float y, const AppState& state) {
    const Rect nom = getNominalBounds(state);
    const float sx = (nom.w > 1.0f) ? (nom.w / kWidth) : 1.0f;
    const float slideY = currentSlideY();
    const float lx = x / sx;
    const float ly = y - slideY;

    const bool inside = isVisibleOrAnimating() && lay_.root.contains(lx, ly);
    const bool insideChanged = (inside != pointerInside_);
    pointerInside_ = inside;

    const HoverTarget prev = hover_;
    if (state.config.showWeather && lay_.refreshBtn.contains(lx, ly)) hover_ = HoverTarget::Refresh;
    else if (lay_.prevBtn.contains(lx, ly))       hover_ = HoverTarget::Prev;
    else if (lay_.playBtn.contains(lx, ly))       hover_ = HoverTarget::PlayPause;
    else if (lay_.nextBtn.contains(lx, ly))       hover_ = HoverTarget::Next;
    else if (lay_.progressBar.contains(lx, ly))   hover_ = HoverTarget::ProgressBar;
    else if (lay_.weatherCard.contains(lx, ly))   hover_ = HoverTarget::WeatherCard;
    else                                          hover_ = HoverTarget::None;

    if (hover_ != prev) {
        const float scale = state.config.animScale;
        refreshHoverT_.to(hover_ == HoverTarget::Refresh ? 1.0f : 0.0f, AnimCurve::ExpressiveFastEffects, scale);
        playHoverT_.to(hover_ == HoverTarget::PlayPause ? 1.0f : 0.0f, AnimCurve::ExpressiveFastSpatial, scale);
        weatherHoverT_.to(hover_ == HoverTarget::WeatherCard ? 1.0f : 0.0f, AnimCurve::ExpressiveFastEffects, scale);
        state.animTick();
        state.redraw();
        return true;
    }
    return insideChanged;
}

void DashboardModule::onMouseLeave() {
    pointerInside_ = false;
    hover_ = HoverTarget::None;
    refreshHoverT_.to(0.0f, AnimCurve::ExpressiveFastEffects, 1.0f);
    playHoverT_.to(0.0f, AnimCurve::ExpressiveFastEffects, 1.0f);
    weatherHoverT_.to(0.0f, AnimCurve::ExpressiveFastEffects, 1.0f);
}

bool DashboardModule::onMouseDown(float x, float y, int button, const AppState& state) {
    if (button != 0) return false;
    const Rect nom = getNominalBounds(state);
    const float sx = (nom.w > 1.0f) ? (nom.w / kWidth) : 1.0f;
    const float slideY = currentSlideY();
    const float lx = x / sx;
    const float ly = y - slideY;

    if (!lay_.root.contains(lx, ly)) return false;

    if (state.config.showWeather && lay_.refreshBtn.contains(lx, ly)) {
        refreshSpinDeg_ = 1.0f; // Immediate visual kick
        state.emit(Action::simple(ActionKind::RefreshWeather));
        state.animTick();
        state.redraw();
        return true;
    }
    if (lay_.weatherCard.contains(lx, ly)) {
        if (state.config.showWeather) {
            refreshSpinDeg_ = 1.0f; // Immediate visual kick
            state.emit(Action::simple(ActionKind::RefreshWeather));
            state.animTick();
            state.redraw();
        } else {
            ambientMode_ = (ambientMode_ + 1) % 3;
            modeFlashT_ = 1.0f;
            state.animTick();
            state.redraw();
        }
        return true;
    }
    if (lay_.prevBtn.contains(lx, ly)) {
        state.emit(Action::simple(ActionKind::MediaPrev));
        return true;
    }
    if (lay_.playBtn.contains(lx, ly)) {
        state.emit(Action::simple(ActionKind::MediaPlayPause));
        return true;
    }
    if (lay_.nextBtn.contains(lx, ly)) {
        state.emit(Action::simple(ActionKind::MediaNext));
        return true;
    }
    if (lay_.progressBar.contains(lx, ly) && state.media.available && state.media.durationSec > 0.5) {
        const float t = clamp01((lx - lay_.progressBar.x) / std::max(1.0f, lay_.progressBar.w));
        Action a;
        a.kind = ActionKind::MediaSeek;
        a.floatVal = static_cast<float>(t * state.media.durationSec);
        state.emit(a);
        return true;
    }
    return true; // Consume clicks inside drawer
}

bool DashboardModule::onKeyDown(UINT vk, bool ctrl, bool shift, bool alt, const AppState& state) {
    (void)ctrl;
    (void)shift;
    (void)alt;
    if (vk == VK_ESCAPE) {
        state.emit(Action::closeDrawer());
        return true;
    }
    return false;
}

} // namespace winlite
