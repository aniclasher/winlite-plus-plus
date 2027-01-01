#include "anim.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>

namespace winlite {

namespace {

inline float bezierSample(float u, float p1, float p2) noexcept {
    // B(u) = 3(1-u)^2 u p1 + 3(1-u) u^2 p2 + u^3
    float inv = 1.0f - u;
    return (3.0f * inv * inv * u * p1) + (3.0f * inv * u * u * p2) + (u * u * u);
}

inline float bezierSlope(float u, float p1, float p2) noexcept {
    // dB/du = 3(1-u)^2 p1 + 6(1-u) u (p2-p1) + 3 u^2 (1-p2)
    float inv = 1.0f - u;
    return 3.0f * inv * inv * p1 + 6.0f * inv * u * (p2 - p1) + 3.0f * u * u * (1.0f - p2);
}

std::atomic<bool> g_frameAnimActive{ false };

} // namespace

float cubicBezier(float t, float x1, float y1, float x2, float y2) noexcept {
    if (t <= 0.0f) return 0.0f;
    if (t >= 1.0f) return 1.0f;

    // Solve bezierSample(u, x1, x2) == t using Newton-Raphson with bisection fallback
    float u = t;
    float lo = 0.0f;
    float hi = 1.0f;

    for (int i = 0; i < 8; ++i) {
        float x = bezierSample(u, x1, x2) - t;
        if (std::fabs(x) < 1e-5f) {
            return bezierSample(u, y1, y2);
        }
        if (x < 0.0f) lo = u;
        else hi = u;

        float dx = bezierSlope(u, x1, x2);
        if (std::fabs(dx) < 1e-6f) {
            u = 0.5f * (lo + hi);
        } else {
            float next = u - x / dx;
            if (next <= lo || next >= hi) {
                u = 0.5f * (lo + hi);
            } else {
                u = next;
            }
        }
    }

    return bezierSample(u, y1, y2);
}

float evalCurve(AnimCurve curve, float t) noexcept {
    switch (curve) {
        case AnimCurve::ExpressiveFastSpatial:
            return cubicBezier(t, 0.42f, 1.67f, 0.21f, 0.90f);
        case AnimCurve::ExpressiveDefaultSpatial:
            return cubicBezier(t, 0.38f, 1.21f, 0.22f, 1.00f);
        case AnimCurve::ExpressiveSlowSpatial:
            return cubicBezier(t, 0.39f, 1.29f, 0.35f, 0.98f);
        case AnimCurve::ExpressiveFastEffects:
            return cubicBezier(t, 0.31f, 0.94f, 0.34f, 1.00f);
        case AnimCurve::ExpressiveDefaultEffects:
            return cubicBezier(t, 0.34f, 0.80f, 0.34f, 1.00f);
        case AnimCurve::ExpressiveSlowEffects:
            return cubicBezier(t, 0.34f, 0.88f, 0.34f, 1.00f);
        case AnimCurve::Linear:
        default:
            return std::clamp(t, 0.0f, 1.0f);
    }
}

float curveDurationSec(AnimCurve curve) noexcept {
    switch (curve) {
        case AnimCurve::ExpressiveFastSpatial:    return 0.350f;
        case AnimCurve::ExpressiveDefaultSpatial: return 0.500f;
        case AnimCurve::ExpressiveSlowSpatial:    return 0.650f;
        case AnimCurve::ExpressiveFastEffects:    return 0.150f;
        case AnimCurve::ExpressiveDefaultEffects: return 0.200f;
        case AnimCurve::ExpressiveSlowEffects:    return 0.300f;
        case AnimCurve::Linear:
        default:                                  return 0.150f;
    }
}

// ============================================================================
// Tween
// ============================================================================

void Tween::to(float target, AnimCurve curve, float animScale) noexcept {
    toDuration(target, curveDurationSec(curve), curve, animScale);
}

void Tween::toDuration(float target, float durationSec, AnimCurve curve, float animScale) noexcept {
    if (std::fabs(target - target_) < 1e-5f && active_) {
        return;
    }
    if (std::fabs(target - current_) < 1e-5f && !active_) {
        target_ = target;
        return;
    }

    float scaled = durationSec * std::max(0.0f, animScale);
    if (scaled <= 0.001f) {
        snap(target);
        return;
    }

    from_ = current_;
    target_ = target;
    curve_ = curve;
    elapsed_ = 0.0f;
    duration_ = scaled;
    active_ = true;
}

bool Tween::update(float dt) noexcept {
    if (!active_) return false;
    elapsed_ += std::max(0.0f, dt);
    if (elapsed_ >= duration_) {
        current_ = target_;
        active_ = false;
        return false;
    }
    float t = elapsed_ / duration_;
    float eased = evalCurve(curve_, t);
    current_ = from_ + (target_ - from_) * eased;
    animMarkActive();
    return true;
}

// ============================================================================
// SpringValue
// ============================================================================

bool SpringValue::update(float dt) noexcept {
    if (!active_) return false;
    float step = std::clamp(dt, 0.0f, 0.05f);
    if (step <= 0.0f) {
        animMarkActive();
        return true;
    }
    // Adaptive semi-implicit Euler sub-stepping (~<=4ms per step) for stability
    // across both soft and stiff springs, even during single-frame hitches.
    int subSteps = std::clamp(static_cast<int>(std::ceil(step / 0.004f)), 2, 16);
    float h = step / static_cast<float>(subSteps);
    for (int i = 0; i < subSteps; ++i) {
        float disp = value_ - target_;
        float accel = -stiffness_ * disp - damping_ * velocity_;
        velocity_ += accel * h;
        value_ += velocity_ * h;
    }

    if (std::fabs(value_ - target_) < 0.0008f && std::fabs(velocity_) < 0.002f) {
        value_ = target_;
        velocity_ = 0.0f;
        active_ = false;
        return false;
    }

    animMarkActive();
    return true;
}

// ============================================================================
// Global Activity Tracking
// ============================================================================

void animResetFrameActive() noexcept {
    g_frameAnimActive.store(false, std::memory_order_relaxed);
}

void animMarkActive() noexcept {
    g_frameAnimActive.store(true, std::memory_order_relaxed);
}

bool animAnyActive() noexcept {
    return g_frameAnimActive.load(std::memory_order_relaxed);
}

} // namespace winlite
