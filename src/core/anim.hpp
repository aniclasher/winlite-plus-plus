#pragma once

#include "../common.hpp"

namespace winlite {

// Evaluates a cubic-bezier(x1, y1, x2, y2) curve at normalized time t in [0,1].
// Supports overshoot (y < 0 or y > 1) used by M3 Expressive spatial curves.
float cubicBezier(float t, float x1, float y1, float x2, float y2) noexcept;

// Evaluates one of the predefined M3 Expressive curves at t in [0,1].
float evalCurve(AnimCurve curve, float t) noexcept;

// Base duration (seconds) for an M3 Expressive curve (before animScale).
float curveDurationSec(AnimCurve curve) noexcept;

// Smooth timed interpolation supporting retargeting and overshoot.
class Tween {
public:
    Tween() = default;
    explicit Tween(float initial) noexcept
        : current_(initial), from_(initial), target_(initial) {}

    void snap(float value) noexcept {
        current_ = from_ = target_ = value;
        elapsed_ = duration_;
        active_ = false;
    }

    // Retarget to a new value using curve's default duration * animScale.
    void to(float target, AnimCurve curve, float animScale = 1.0f) noexcept;

    // Retarget with an explicit duration in seconds (scaled by animScale).
    void toDuration(float target, float durationSec, AnimCurve curve, float animScale = 1.0f) noexcept;

    // Advance by dt seconds. Returns true if still animating.
    bool update(float dt) noexcept;

    float value() const noexcept { return current_; }
    float target() const noexcept { return target_; }
    bool isActive() const noexcept { return active_; }

private:
    float current_  = 0.0f;
    float from_     = 0.0f;
    float target_   = 0.0f;
    float elapsed_  = 0.0f;
    float duration_ = 0.0f;
    AnimCurve curve_ = AnimCurve::ExpressiveDefaultSpatial;
    bool active_    = false;
};

// Damped harmonic spring (smooth continuous velocity for interactive controls).
class SpringValue {
public:
    SpringValue() = default;
    explicit SpringValue(float initial, float stiffness = 360.0f, float damping = 28.0f) noexcept
        : value_(initial), target_(initial), stiffness_(stiffness), damping_(damping) {}

    void snap(float v) noexcept {
        value_ = target_ = v;
        velocity_ = 0.0f;
        active_ = false;
    }

    void setTarget(float t) noexcept {
        if (std::fabs(t - target_) > 0.0001f) {
            target_ = t;
            active_ = true;
        }
    }

    void setParams(float stiffness, float damping) noexcept {
        stiffness_ = stiffness;
        damping_ = damping;
    }

    bool update(float dt) noexcept;

    float value() const noexcept { return value_; }
    float target() const noexcept { return target_; }
    float velocity() const noexcept { return velocity_; }
    bool isActive() const noexcept { return active_; }

private:
    float value_     = 0.0f;
    float target_    = 0.0f;
    float velocity_  = 0.0f;
    float stiffness_ = 360.0f;
    float damping_   = 28.0f;
    bool active_     = false;
};

// Simple active-animation counter so main loop sleeps at 0% CPU when idle.
void animResetFrameActive() noexcept;
void animMarkActive() noexcept;
bool animAnyActive() noexcept;

} // namespace winlite
