// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

#include <twink/math/config.hpp>
#include <twink/math/error.hpp>

namespace twink {

// All 31 built-in easing presets: Linear plus In/Out/InOut for 10 families.
enum class EasingPreset : std::uint8_t {
    Linear = 0,
    QuadIn,
    QuadOut,
    QuadInOut,
    CubicIn,
    CubicOut,
    CubicInOut,
    QuartIn,
    QuartOut,
    QuartInOut,
    QuintIn,
    QuintOut,
    QuintInOut,
    SineIn,
    SineOut,
    SineInOut,
    ExpoIn,
    ExpoOut,
    ExpoInOut,
    CircIn,
    CircOut,
    CircInOut,
    BackIn,
    BackOut,
    BackInOut,
    BounceIn,
    BounceOut,
    BounceInOut,
    ElasticIn,
    ElasticOut,
    ElasticInOut,
};

inline constexpr std::size_t kEasingPresetCount = 31;

constexpr bool is_valid_easing_preset(EasingPreset preset) noexcept {
    return static_cast<std::size_t>(preset) < kEasingPresetCount;
}

const char* easing_preset_name(EasingPreset preset) noexcept;

// Evaluates a built-in easing preset in double precision.
// Preserves exact endpoints (0.0 -> 0.0, 1.0 -> 1.0) and intentional overshoot.
double ease(EasingPreset preset, double t) noexcept;

// Float convenience overload; evaluates in double precision and converts to float.
inline float ease(EasingPreset preset, float t) noexcept {
    return static_cast<float>(ease(preset, static_cast<double>(t)));
}

// Validated evaluation for normalized progress in [0.0, 1.0].
Result<double> try_ease(EasingPreset preset, double t) noexcept;

// Custom cubic Bezier easing curve with endpoints (0, 0) and (1, 1) and
// control points (x1, y1), (x2, y2). Control x coordinates must be finite
// and in [0.0, 1.0]; y coordinates may lie outside [0.0, 1.0] for overshoot.
class CubicBezierEasing {
public:
    constexpr CubicBezierEasing() noexcept = default;
    static Result<CubicBezierEasing> create(double x1, double y1, double x2, double y2) noexcept;

    double evaluate(double x) const noexcept;
    float evaluate(float x) const noexcept {
        return static_cast<float>(evaluate(static_cast<double>(x)));
    }
    Result<double> try_evaluate(double x) const noexcept;

    constexpr double x1() const noexcept { return x1_; }
    constexpr double y1() const noexcept { return y1_; }
    constexpr double x2() const noexcept { return x2_; }
    constexpr double y2() const noexcept { return y2_; }

private:
    constexpr CubicBezierEasing(double x1, double y1, double x2, double y2) noexcept
        : x1_(x1), y1_(y1), x2_(x2), y2_(y2) {}

    double x1_ = 0.0;
    double y1_ = 0.0;
    double x2_ = 1.0;
    double y2_ = 1.0;
};

// Lightweight, allocation-free easing value holding a built-in preset,
// validated cubic Bezier curve, or custom function pointer.
class Easing {
public:
    using FunctionPtr = double (*)(double) noexcept;

    constexpr Easing() noexcept : kind_(Kind::Preset), preset_(EasingPreset::Linear) {}
    constexpr Easing(EasingPreset preset) noexcept : kind_(Kind::Preset), preset_(preset) {}
    constexpr Easing(CubicBezierEasing bezier) noexcept : kind_(Kind::Bezier), bezier_(bezier) {}

    static Result<Easing> from_function(FunctionPtr fn) noexcept {
        if (fn == nullptr) {
            return Result<Easing>::err(ErrorCode::InvalidArgument, "Easing function pointer must not be null.");
        }
        return Result<Easing>::ok(Easing(fn));
    }

    constexpr bool valid() const noexcept {
        switch (kind_) {
        case Kind::Preset:
            return is_valid_easing_preset(preset_);
        case Kind::Bezier:
            return true;
        case Kind::Function:
            return fn_ != nullptr;
        }
        return false;
    }

    // Inspect the original inputs used to construct this easing.
    constexpr std::optional<EasingPreset> preset() const noexcept {
        if (kind_ == Kind::Preset) {
            return preset_;
        }
        return std::nullopt;
    }

    constexpr std::optional<CubicBezierEasing> bezier() const noexcept {
        if (kind_ == Kind::Bezier) {
            return bezier_;
        }
        return std::nullopt;
    }

    constexpr FunctionPtr function() const noexcept { return fn_; }

    double evaluate(double t) const noexcept;
    float evaluate(float t) const noexcept {
        return static_cast<float>(evaluate(static_cast<double>(t)));
    }
    Result<double> try_evaluate(double t) const noexcept;

private:
    enum class Kind : std::uint8_t {
        Preset,
        Bezier,
        Function,
    };

    explicit constexpr Easing(FunctionPtr fn) noexcept : kind_(Kind::Function), fn_(fn) {}

    Kind kind_ = Kind::Preset;
    EasingPreset preset_ = EasingPreset::Linear;
    CubicBezierEasing bezier_{};
    FunctionPtr fn_ = nullptr;
};

} // namespace twink
