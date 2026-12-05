// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#include <twink/math/easing.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>

namespace twink {
namespace {

constexpr double kPi = 3.141592653589793238462643383279502884;
constexpr double kHalfPi = 1.570796326794896619231321691639751442;
constexpr double kTwoPi = 6.283185307179586476925286766559005768;

double linear(double t) noexcept { return t; }
double quad_in(double t) noexcept { return t * t; }
double quad_out(double t) noexcept { return -t * (t - 2.0); }
double quad_in_out(double t) noexcept {
    const double u = t * 2.0;
    if (u < 1.0) {
        return 0.5 * u * u;
    }
    return -0.5 * ((u - 1.0) * (u - 3.0) - 1.0);
}
double cubic_in(double t) noexcept { return t * t * t; }
double cubic_out(double t) noexcept {
    const double u = t - 1.0;
    return u * u * u + 1.0;
}
double cubic_in_out(double t) noexcept {
    double u = t * 2.0;
    if (u < 1.0) {
        return 0.5 * u * u * u;
    }
    u -= 2.0;
    return 0.5 * (u * u * u + 2.0);
}
double quart_in(double t) noexcept { return t * t * t * t; }
double quart_out(double t) noexcept {
    const double u = t - 1.0;
    return -(u * u * u * u - 1.0);
}
double quart_in_out(double t) noexcept {
    double u = t * 2.0;
    if (u < 1.0) {
        return 0.5 * u * u * u * u;
    }
    u -= 2.0;
    return -0.5 * (u * u * u * u - 2.0);
}
double quint_in(double t) noexcept { return t * t * t * t * t; }
double quint_out(double t) noexcept {
    const double u = t - 1.0;
    return u * u * u * u * u + 1.0;
}
double quint_in_out(double t) noexcept {
    double u = t * 2.0;
    if (u < 1.0) {
        return 0.5 * u * u * u * u * u;
    }
    u -= 2.0;
    return 0.5 * (u * u * u * u * u + 2.0);
}
double sine_in(double t) noexcept { return 1.0 - std::cos(t * kHalfPi); }
double sine_out(double t) noexcept { return std::sin(t * kHalfPi); }
double sine_in_out(double t) noexcept { return -0.5 * (std::cos(kPi * t) - 1.0); }
double expo_in(double t) noexcept { return std::pow(2.0, 10.0 * (t - 1.0)); }
double expo_out(double t) noexcept { return -std::pow(2.0, -10.0 * t) + 1.0; }
double expo_in_out(double t) noexcept {
    const double u = t * 2.0;
    if (u < 1.0) {
        return 0.5 * std::pow(2.0, 10.0 * (u - 1.0));
    }
    return 0.5 * (-std::pow(2.0, -10.0 * (u - 1.0)) + 2.0);
}
double circ_in(double t) noexcept { return 1.0 - std::sqrt(1.0 - t * t); }
double circ_out(double t) noexcept {
    const double u = t - 1.0;
    return std::sqrt(1.0 - u * u);
}
double circ_in_out(double t) noexcept {
    double u = t * 2.0;
    if (u < 1.0) {
        return -0.5 * (std::sqrt(1.0 - u * u) - 1.0);
    }
    u -= 2.0;
    return 0.5 * (std::sqrt(1.0 - u * u) + 1.0);
}
double back_in(double t) noexcept {
    constexpr double s = 1.70158;
    return t * t * ((s + 1.0) * t - s);
}
double back_out(double t) noexcept {
    constexpr double s = 1.70158;
    const double u = t - 1.0;
    return u * u * ((s + 1.0) * u + s) + 1.0;
}
double back_in_out(double t) noexcept {
    constexpr double s = 1.70158 * 1.525;
    double u = t * 2.0;
    if (u < 1.0) {
        return 0.5 * (u * u * ((s + 1.0) * u - s));
    }
    u -= 2.0;
    return 0.5 * (u * u * ((s + 1.0) * u + s) + 2.0);
}
double bounce_out(double t) noexcept {
    if (t == 0.0) {
        return 0.0;
    }
    if (t == 1.0) {
        return 1.0;
    }
    if (t < 1.0 / 2.75) {
        return 7.5625 * t * t;
    }
    if (t < 2.0 / 2.75) {
        const double u = t - 1.5 / 2.75;
        return 7.5625 * u * u + 0.75;
    }
    if (t < 2.5 / 2.75) {
        const double u = t - 2.25 / 2.75;
        return 7.5625 * u * u + 0.9375;
    }
    const double u = t - 2.625 / 2.75;
    return 7.5625 * u * u + 0.984375;
}
double bounce_in(double t) noexcept { return 1.0 - bounce_out(1.0 - t); }
double bounce_in_out(double t) noexcept {
    if (t < 0.5) {
        return bounce_in(t * 2.0) * 0.5;
    }
    return bounce_out(t * 2.0 - 1.0) * 0.5 + 0.5;
}
double elastic_in(double t) noexcept {
    constexpr double p = 0.3;
    constexpr double s = p / 4.0;
    const double u = t - 1.0;
    return -(std::pow(2.0, 10.0 * u) * std::sin((u - s) * kTwoPi / p));
}
double elastic_out(double t) noexcept {
    constexpr double p = 0.3;
    constexpr double s = p / 4.0;
    return std::pow(2.0, -10.0 * t) * std::sin((t - s) * kTwoPi / p) + 1.0;
}
double elastic_in_out(double t) noexcept {
    constexpr double p = 0.3 * 1.5;
    constexpr double s = p / 4.0;
    const double u = t * 2.0 - 1.0;
    if (u < 0.0) {
        return -0.5 * (std::pow(2.0, 10.0 * u) * std::sin((u - s) * kTwoPi / p));
    }
    return std::pow(2.0, -10.0 * u) * std::sin((u - s) * kTwoPi / p) * 0.5 + 1.0;
}

struct EasingDescriptor {
    const char* name;
    double (*fn)(double) noexcept;
};

constexpr EasingDescriptor kPresets[kEasingPresetCount] = {
    {"Linear", &linear},
    {"QuadIn", &quad_in},
    {"QuadOut", &quad_out},
    {"QuadInOut", &quad_in_out},
    {"CubicIn", &cubic_in},
    {"CubicOut", &cubic_out},
    {"CubicInOut", &cubic_in_out},
    {"QuartIn", &quart_in},
    {"QuartOut", &quart_out},
    {"QuartInOut", &quart_in_out},
    {"QuintIn", &quint_in},
    {"QuintOut", &quint_out},
    {"QuintInOut", &quint_in_out},
    {"SineIn", &sine_in},
    {"SineOut", &sine_out},
    {"SineInOut", &sine_in_out},
    {"ExpoIn", &expo_in},
    {"ExpoOut", &expo_out},
    {"ExpoInOut", &expo_in_out},
    {"CircIn", &circ_in},
    {"CircOut", &circ_out},
    {"CircInOut", &circ_in_out},
    {"BackIn", &back_in},
    {"BackOut", &back_out},
    {"BackInOut", &back_in_out},
    {"BounceIn", &bounce_in},
    {"BounceOut", &bounce_out},
    {"BounceInOut", &bounce_in_out},
    {"ElasticIn", &elastic_in},
    {"ElasticOut", &elastic_out},
    {"ElasticInOut", &elastic_in_out},
};

const EasingDescriptor* lookup_preset(EasingPreset preset) noexcept {
    const auto idx = static_cast<std::size_t>(preset);
    if (idx >= kEasingPresetCount) {
        return nullptr;
    }
    return &kPresets[idx];
}

double bezier_sample(double a, double b, double c, double u) noexcept {
    return ((a * u + b) * u + c) * u;
}

double bezier_derivative(double a, double b, double c, double u) noexcept {
    return (3.0 * a * u + 2.0 * b) * u + c;
}

} // namespace

const char* easing_preset_name(EasingPreset preset) noexcept {
    const EasingDescriptor* desc = lookup_preset(preset);
    return desc != nullptr ? desc->name : "Unknown";
}

double ease(EasingPreset preset, double t) noexcept {
    if (!std::isfinite(t)) {
        return std::numeric_limits<double>::quiet_NaN();
    }
    const EasingDescriptor* desc = lookup_preset(preset);
    if (desc == nullptr) {
        return std::numeric_limits<double>::quiet_NaN();
    }
    if (t == 0.0) {
        return 0.0;
    }
    if (t == 1.0) {
        return 1.0;
    }
    return desc->fn(t);
}

Result<double> try_ease(EasingPreset preset, double t) noexcept {
    if (!std::isfinite(t)) {
        return Result<double>::err(ErrorCode::NonFiniteValue, "Easing input must be finite.");
    }
    if (t < 0.0 || t > 1.0) {
        return Result<double>::err(ErrorCode::InvalidArgument, "Easing input must lie in [0, 1].");
    }
    const double value = ease(preset, t);
    if (!std::isfinite(value)) {
        return Result<double>::err(ErrorCode::InvalidArgument, "Unknown easing preset.");
    }
    return Result<double>::ok(value);
}

Result<CubicBezierEasing> CubicBezierEasing::create(double x1,
                                                    double y1,
                                                    double x2,
                                                    double y2) noexcept {
    if (!std::isfinite(x1) || !std::isfinite(y1) || !std::isfinite(x2) || !std::isfinite(y2)) {
        return Result<CubicBezierEasing>::err(ErrorCode::NonFiniteValue,
                                              "Cubic Bezier control points must be finite.");
    }
    if (x1 < 0.0 || x1 > 1.0 || x2 < 0.0 || x2 > 1.0) {
        return Result<CubicBezierEasing>::err(ErrorCode::InvalidControlPoint,
                                              "Cubic Bezier x control points must lie in [0, 1].");
    }
    return Result<CubicBezierEasing>::ok(CubicBezierEasing(x1, y1, x2, y2));
}

double CubicBezierEasing::evaluate(double x) const noexcept {
    if (!std::isfinite(x)) {
        return std::numeric_limits<double>::quiet_NaN();
    }
    if (x <= 0.0) {
        return 0.0;
    }
    if (x >= 1.0) {
        return 1.0;
    }
    if (x1_ == y1_ && x2_ == y2_) {
        return x;
    }

    const double cx = 3.0 * x1_;
    const double bx = 3.0 * (x2_ - x1_) - cx;
    const double ax = 1.0 - cx - bx;

    const double cy = 3.0 * y1_;
    const double by = 3.0 * (y2_ - y1_) - cy;
    const double ay = 1.0 - cy - by;

    // Solve B_x(u) = x on (0, 1) using safeguarded Newton-Raphson with bisection
    // fallback. Stop on exact zero residual or full double-precision bracket width
    // on u so regions with near-zero slope B_x'(u) ≈ 0 never terminate prematurely.
    double lo = 0.0;
    double hi = 1.0;
    double u = x;
    constexpr double kEps = std::numeric_limits<double>::epsilon();

    for (int iter = 0; iter < 80; ++iter) {
        const double fx = bezier_sample(ax, bx, cx, u) - x;
        if (fx == 0.0) {
            break;
        }
        if (fx < 0.0) {
            lo = u;
        } else {
            hi = u;
        }
        if ((hi - lo) <= 4.0 * kEps * std::max(u, 1e-300)) {
            break;
        }

        const double dfx = bezier_derivative(ax, bx, cx, u);
        double next_u = 0.5 * (lo + hi);
        if (dfx > 0.0) {
            const double newton = u - fx / dfx;
            if (newton > lo && newton < hi) {
                next_u = newton;
            }
        }
        if (next_u == u) {
            break;
        }
        u = next_u;
    }

    return bezier_sample(ay, by, cy, u);
}

Result<double> CubicBezierEasing::try_evaluate(double x) const noexcept {
    if (!std::isfinite(x)) {
        return Result<double>::err(ErrorCode::NonFiniteValue, "Cubic Bezier input must be finite.");
    }
    if (x < 0.0 || x > 1.0) {
        return Result<double>::err(ErrorCode::InvalidArgument, "Cubic Bezier input must lie in [0, 1].");
    }
    return Result<double>::ok(evaluate(x));
}

double Easing::evaluate(double t) const noexcept {
    switch (kind_) {
    case Kind::Preset:
        return ease(preset_, t);
    case Kind::Bezier:
        return bezier_.evaluate(t);
    case Kind::Function:
        if (fn_ == nullptr) {
            return std::numeric_limits<double>::quiet_NaN();
        }
        return fn_(t);
    }
    return std::numeric_limits<double>::quiet_NaN();
}

Result<double> Easing::try_evaluate(double t) const noexcept {
    if (!valid()) {
        return Result<double>::err(ErrorCode::InvalidArgument, "Easing is not valid.");
    }
    if (!std::isfinite(t)) {
        return Result<double>::err(ErrorCode::NonFiniteValue, "Easing input must be finite.");
    }
    if (t < 0.0 || t > 1.0) {
        return Result<double>::err(ErrorCode::InvalidArgument, "Easing input must lie in [0, 1].");
    }
    const double value = evaluate(t);
    if (!std::isfinite(value)) {
        return Result<double>::err(ErrorCode::NonFiniteValue, "Easing produced a non-finite output.");
    }
    return Result<double>::ok(value);
}

} // namespace twink
