// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <ratio>

#include <twink/math.hpp>

#include "test_helpers.hpp"

namespace {

using twink::ClampMode;
using twink::CubicBezierEasing;
using twink::DiscreteInterpolation;
using twink::DiscreteMode;
using twink::Duration;
using twink::Easing;
using twink::EasingPreset;
using twink::ErrorCode;
using twink::FixedRate;
using twink::LinearInterpolation;
using twink::ScaledCoordinate;
using twink::Time;
using twink_test::require;
using twink_test::require_near;

constexpr double kPi = 3.141592653589793238462643383279502884;

void test_strict_build_witness() {
    const auto info = twink::math_build_info();
    require(info.cxx_standard >= 201703L, "math library compiled with C++17+");
    require(twink::BuildConfig::cxx_standard >= 201703L, "consumer compiled with C++17+");
    if (twink::BuildConfig::strict_enforced) {
        require(info.strict_enforced, "math library strict_enforced matches");
        require(info.cxx_standard == 201703L, "math library exact C++17");
        require(!info.rtti_enabled, "math library RTTI disabled");
        require(!info.exceptions_enabled, "math library exceptions disabled");
        require(!twink::BuildConfig::rtti_enabled, "consumer RTTI disabled");
        require(!twink::BuildConfig::exceptions_enabled, "consumer exceptions disabled");
    }
}

void test_chrono_conversions_and_rounding() {
    const auto s1 = Time::from_chrono(std::chrono::seconds(2));
    require(s1.has_value() && s1.value().nanoseconds() == 2000000000LL, "2s -> 2e9 ns");

    const auto neg_ms = Time::from_chrono(std::chrono::milliseconds(-15));
    require(neg_ms.has_value() && neg_ms.value().nanoseconds() == -15000000LL, "-15ms -> -15e6 ns");

    using Picoseconds = std::chrono::duration<std::int64_t, std::pico>;
    const auto pos_ps = Time::from_chrono(Picoseconds(1999));
    require(pos_ps.has_value() && pos_ps.value().nanoseconds() == 1, "+1999ps rounds toward zero to +1ns");

    const auto neg_ps = Time::from_chrono(Picoseconds(-1999));
    require(neg_ps.has_value() && neg_ps.value().nanoseconds() == -1, "-1999ps rounds toward zero to -1ns");

    const auto neg_sub_ns = Time::from_chrono(Picoseconds(-999));
    require(neg_sub_ns.has_value() && neg_sub_ns.value().nanoseconds() == 0, "-999ps rounds toward zero to 0ns");

    using Thirds = std::chrono::duration<std::int64_t, std::ratio<1, 3>>;
    const auto pos_third = Time::from_chrono(Thirds(1));
    require(pos_third.has_value() && pos_third.value().nanoseconds() == 333333333LL, "+1/3s rounds toward zero");
    const auto neg_third = Time::from_chrono(Thirds(-1));
    require(neg_third.has_value() && neg_third.value().nanoseconds() == -333333333LL, "-1/3s rounds toward zero");

    const auto fp_pos = Time::from_chrono(std::chrono::duration<double, std::nano>(1.9));
    require(fp_pos.has_value() && fp_pos.value().nanoseconds() == 1, "+1.9ns rounds toward zero to +1ns");
    const auto fp_neg = Time::from_chrono(std::chrono::duration<double, std::nano>(-1.9));
    require(fp_neg.has_value() && fp_neg.value().nanoseconds() == -1, "-1.9ns rounds toward zero to -1ns");

    const auto u_sec = Time::from_chrono(std::chrono::duration<std::uint64_t>(5));
    require(u_sec.has_value() && u_sec.value().nanoseconds() == 5000000000LL, "unsigned 5s");

    const auto nan_t = Time::from_seconds(std::numeric_limits<double>::quiet_NaN());
    require(!nan_t.has_value() && nan_t.error() == ErrorCode::NonFiniteValue, "reject NaN time");
    const auto inf_t = Time::from_seconds(std::numeric_limits<double>::infinity());
    require(!inf_t.has_value() && inf_t.error() == ErrorCode::NonFiniteValue, "reject +Inf time");
    const auto ninf_t = Time::from_seconds(-std::numeric_limits<double>::infinity());
    require(!ninf_t.has_value() && ninf_t.error() == ErrorCode::NonFiniteValue, "reject -Inf time");

    const auto big_int = Time::from_chrono(std::chrono::seconds(std::numeric_limits<std::int64_t>::max()));
    require(!big_int.has_value() && big_int.error() == ErrorCode::TimeOverflow, "reject int64 seconds overflow");
    const auto big_neg_int = Time::from_chrono(std::chrono::seconds(std::numeric_limits<std::int64_t>::min()));
    require(!big_neg_int.has_value() && big_neg_int.error() == ErrorCode::TimeOverflow, "reject int64 min seconds overflow");
    const auto big_uint = Time::from_chrono(std::chrono::duration<std::uint64_t, std::nano>(
        static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) + 1ULL));
    require(!big_uint.has_value() && big_uint.error() == ErrorCode::TimeOverflow, "reject uint64 ns > INT64_MAX");
    const auto big_fp = Time::from_seconds(1e12);
    require(!big_fp.has_value() && big_fp.error() == ErrorCode::TimeOverflow, "reject out-of-range double seconds");
    const auto exact_pow2_63 = Time::from_chrono(std::chrono::duration<double, std::nano>(9223372036854775808.0));
    require(!exact_pow2_63.has_value() && exact_pow2_63.error() == ErrorCode::TimeOverflow, "reject +2^63 ns double");
    const auto exact_neg_pow2_63 = Time::from_chrono(std::chrono::duration<double, std::nano>(-9223372036854775808.0));
    require(exact_neg_pow2_63.has_value() && exact_neg_pow2_63.value() == Time::min(), "accept exact -2^63 ns double");

    const auto neg_dur_ns = Duration::from_nanoseconds(-1);
    require(!neg_dur_ns.has_value() && neg_dur_ns.error() == ErrorCode::NegativeDuration, "reject negative duration ns");
    const auto neg_dur_sub = Duration::from_chrono(std::chrono::duration<double, std::nano>(-0.25));
    require(!neg_dur_sub.has_value() && neg_dur_sub.error() == ErrorCode::NegativeDuration, "reject -0.25ns duration");
    const auto neg_dur_ps = Duration::from_chrono(Picoseconds(-1));
    require(!neg_dur_ps.has_value() && neg_dur_ps.error() == ErrorCode::NegativeDuration, "reject -1ps duration");
    const auto neg_zero_dur = Duration::from_seconds(-0.0);
    require(neg_zero_dur.has_value() && neg_zero_dur.value() == Duration::zero(), "-0.0s is valid zero duration");
}

void test_checked_time_arithmetic() {
    const auto max_t = Time::max();
    const auto min_t = Time::min();
    const auto one_ns = Time::from_nanoseconds(1);
    const auto neg_one_ns = Time::from_nanoseconds(-1);

    require(!twink::checked_add(max_t, one_ns).has_value(), "max + 1 overflows");
    require(twink::checked_add(max_t, one_ns).error() == ErrorCode::TimeOverflow, "max + 1 error code");
    require(!twink::checked_add(min_t, neg_one_ns).has_value(), "min + (-1) overflows");
    require(!twink::checked_sub(min_t, one_ns).has_value(), "min - 1 overflows");
    require(!twink::checked_sub(max_t, neg_one_ns).has_value(), "max - (-1) overflows");
    require(!twink::checked_neg(min_t).has_value(), "-INT64_MIN overflows");

    const auto ok_neg = twink::checked_neg(max_t);
    require(ok_neg.has_value() && ok_neg.value().nanoseconds() == -std::numeric_limits<std::int64_t>::max(), "-max ok");
    const auto ok_add = twink::checked_add(min_t, max_t);
    require(ok_add.has_value() && ok_add.value().nanoseconds() == -1, "min + max == -1");
}

void test_fixed_rate_and_euclidean_carry() {
    const auto r_zero = FixedRate::from_double(0.0);
    require(r_zero.has_value() && r_zero.value().is_zero(), "zero rate allowed");

    const auto r_nan = FixedRate::from_double(std::numeric_limits<double>::quiet_NaN());
    require(!r_nan.has_value() && r_nan.error() == ErrorCode::NonFiniteValue, "reject NaN rate");

    const auto r_inf = FixedRate::from_double(std::numeric_limits<double>::infinity());
    require(!r_inf.has_value() && r_inf.error() == ErrorCode::NonFiniteValue, "reject Inf rate");

    const auto r_tiny_pos = FixedRate::from_double(1e-12);
    require(!r_tiny_pos.has_value() && r_tiny_pos.error() == ErrorCode::RateQuantizedToZero,
            "reject nonzero positive rate quantized to zero");

    const auto r_tiny_neg = FixedRate::from_double(-1e-12);
    require(!r_tiny_neg.has_value() && r_tiny_neg.error() == ErrorCode::RateQuantizedToZero,
            "reject nonzero negative rate quantized to zero");

    const auto r_huge = FixedRate::from_double(3e9);
    require(!r_huge.has_value() && r_huge.error() == ErrorCode::RateOutOfRange, "reject out-of-range rate");

    const auto half = FixedRate::from_double(0.5);
    const auto neg_half = FixedRate::from_double(-0.5);
    require(half.has_value() && neg_half.has_value(), "0.5 and -0.5 rates valid");
    constexpr std::uint32_t kHalfCarry = std::uint32_t{1} << 31;

    ScaledCoordinate coord{};
    const auto d3 = Duration::from_nanoseconds(3).value();
    const auto d1 = Duration::from_nanoseconds(1).value();
    const auto d2 = Duration::from_nanoseconds(2).value();

    require(twink::advance_coordinate(coord, d3, half.value()).has_value(), "step 1 succeeds");
    require(coord.whole.nanoseconds() == 1 && coord.remainder == kHalfCarry,
            "0.5 rate on 3 ns -> 1 ns plus half carry");

    require(twink::advance_coordinate(coord, d1, neg_half.value()).has_value(), "step 2 succeeds");
    require(coord.whole.nanoseconds() == 1 && coord.remainder == 0,
            "reversed 1 ns -> 1 ns, zero carry");

    require(twink::advance_coordinate(coord, d2, neg_half.value()).has_value(), "step 3 succeeds");
    require(coord.whole.nanoseconds() == 0 && coord.remainder == 0,
            "reversed 2 ns -> 0 ns, zero carry");

    require(twink::advance_coordinate(coord, d1, neg_half.value()).has_value(), "step 4 crosses below 0");
    require(coord.whole.nanoseconds() == -1 && coord.remainder == kHalfCarry,
            "0 - 0.5 ns -> whole=-1 ns, remainder=+0.5");

    require(twink::advance_coordinate(coord, d1, half.value()).has_value(), "step 5 returns to 0");
    require(coord.whole.nanoseconds() == 0 && coord.remainder == 0,
            "-0.5 + 0.5 -> whole=0 ns, remainder=0");

    const auto rate_third = FixedRate::from_double(1.0 / 3.0).value();
    const auto rate_neg_third = FixedRate::from_double(-1.0 / 3.0).value();
    ScaledCoordinate whole_run{};
    require(twink::advance_coordinate(whole_run, Duration::from_nanoseconds(100).value(), rate_third).has_value(),
            "whole 100ns run");

    ScaledCoordinate split_run{};
    const std::int64_t parts[] = {1, 2, 3, 7, 13, 24, 50};
    for (std::int64_t p : parts) {
        require(twink::advance_coordinate(split_run, Duration::from_nanoseconds(p).value(), rate_third).has_value(),
                "split forward step");
    }
    require(whole_run == split_run, "equal fixed-rate forward partitions match exactly");

    ScaledCoordinate neg_whole_run{};
    require(twink::advance_coordinate(neg_whole_run, Duration::from_nanoseconds(100).value(), rate_neg_third).has_value(),
            "whole -100ns run");
    ScaledCoordinate neg_split_run{};
    for (std::int64_t p : parts) {
        require(twink::advance_coordinate(neg_split_run, Duration::from_nanoseconds(p).value(), rate_neg_third).has_value(),
                "split reverse step");
    }
    require(neg_whole_run == neg_split_run, "equal fixed-rate reverse partitions match exactly");

    const ScaledCoordinate before_neg = split_run;
    const auto bad_delta = twink::advance_coordinate(split_run, Time::from_nanoseconds(-5), rate_third);
    require(!bad_delta.has_value() && bad_delta.error() == ErrorCode::NegativeDelta, "reject negative delta");
    require(split_run == before_neg, "negative delta does not mutate coordinate");

    ScaledCoordinate near_max{Time::from_nanoseconds(std::numeric_limits<std::int64_t>::max() - 2), kHalfCarry};
    const ScaledCoordinate saved_max = near_max;
    const auto rate_two = FixedRate::from_double(2.0).value();
    const auto ovf_pos = twink::advance_coordinate(near_max, Duration::from_nanoseconds(5).value(), rate_two);
    require(!ovf_pos.has_value() && ovf_pos.error() == ErrorCode::TimeOverflow, "positive overflow rejected");
    require(near_max == saved_max, "positive overflow does not commit");

    ScaledCoordinate near_min{Time::from_nanoseconds(std::numeric_limits<std::int64_t>::min() + 1), kHalfCarry};
    const ScaledCoordinate saved_min = near_min;
    const auto rate_neg_two = FixedRate::from_double(-2.0).value();
    const auto ovf_neg = twink::advance_coordinate(near_min, Duration::from_nanoseconds(5).value(), rate_neg_two);
    require(!ovf_neg.has_value() && ovf_neg.error() == ErrorCode::TimeOverflow, "negative overflow rejected");
    require(near_min == saved_min, "negative overflow does not commit");

    ScaledCoordinate origin{};
    const auto huge_rate = FixedRate::from_double(1000.0).value();
    const auto ovf_mul = twink::advance_coordinate(origin, Duration::max(), huge_rate);
    require(!ovf_mul.has_value() && ovf_mul.error() == ErrorCode::TimeOverflow, "product overflow rejected");
    require(origin == ScaledCoordinate{}, "product overflow does not commit");
}

// Independent mathematical reference formulas for all 31 Penner easing presets.
double ref_bounce_out(double t) {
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

double reference_easing(EasingPreset preset, double t) {
    if (t == 0.0) {
        return 0.0;
    }
    if (t == 1.0) {
        return 1.0;
    }
    switch (preset) {
    case EasingPreset::Linear:
        return t;
    case EasingPreset::QuadIn:
        return std::pow(t, 2.0);
    case EasingPreset::QuadOut:
        return 1.0 - std::pow(1.0 - t, 2.0);
    case EasingPreset::QuadInOut:
        return t < 0.5 ? 2.0 * std::pow(t, 2.0) : 1.0 - 2.0 * std::pow(1.0 - t, 2.0);
    case EasingPreset::CubicIn:
        return std::pow(t, 3.0);
    case EasingPreset::CubicOut:
        return 1.0 - std::pow(1.0 - t, 3.0);
    case EasingPreset::CubicInOut:
        return t < 0.5 ? 4.0 * std::pow(t, 3.0) : 1.0 - 4.0 * std::pow(1.0 - t, 3.0);
    case EasingPreset::QuartIn:
        return std::pow(t, 4.0);
    case EasingPreset::QuartOut:
        return 1.0 - std::pow(1.0 - t, 4.0);
    case EasingPreset::QuartInOut:
        return t < 0.5 ? 8.0 * std::pow(t, 4.0) : 1.0 - 8.0 * std::pow(1.0 - t, 4.0);
    case EasingPreset::QuintIn:
        return std::pow(t, 5.0);
    case EasingPreset::QuintOut:
        return 1.0 - std::pow(1.0 - t, 5.0);
    case EasingPreset::QuintInOut:
        return t < 0.5 ? 16.0 * std::pow(t, 5.0) : 1.0 - 16.0 * std::pow(1.0 - t, 5.0);
    case EasingPreset::SineIn:
        return 1.0 - std::cos(t * kPi * 0.5);
    case EasingPreset::SineOut:
        return std::sin(t * kPi * 0.5);
    case EasingPreset::SineInOut:
        return 0.5 * (1.0 - std::cos(kPi * t));
    case EasingPreset::ExpoIn:
        return std::pow(2.0, 10.0 * (t - 1.0));
    case EasingPreset::ExpoOut:
        return 1.0 - std::pow(2.0, -10.0 * t);
    case EasingPreset::ExpoInOut:
        return t < 0.5 ? 0.5 * std::pow(2.0, 20.0 * t - 10.0)
                       : 1.0 - 0.5 * std::pow(2.0, -20.0 * t + 10.0);
    case EasingPreset::CircIn:
        return 1.0 - std::sqrt(1.0 - t * t);
    case EasingPreset::CircOut:
        return std::sqrt(1.0 - (t - 1.0) * (t - 1.0));
    case EasingPreset::CircInOut:
        return t < 0.5 ? 0.5 * (1.0 - std::sqrt(1.0 - 4.0 * t * t))
                       : 0.5 * (std::sqrt(1.0 - 4.0 * (t - 1.0) * (t - 1.0)) + 1.0);
    case EasingPreset::BackIn: {
        constexpr double s = 1.70158;
        return t * t * ((s + 1.0) * t - s);
    }
    case EasingPreset::BackOut: {
        constexpr double s = 1.70158;
        const double u = t - 1.0;
        return 1.0 + u * u * ((s + 1.0) * u + s);
    }
    case EasingPreset::BackInOut: {
        constexpr double s = 1.70158 * 1.525;
        if (t < 0.5) {
            const double u = 2.0 * t;
            return 0.5 * (u * u * ((s + 1.0) * u - s));
        }
        const double u = 2.0 * t - 2.0;
        return 0.5 * (u * u * ((s + 1.0) * u + s) + 2.0);
    }
    case EasingPreset::BounceIn:
        return 1.0 - ref_bounce_out(1.0 - t);
    case EasingPreset::BounceOut:
        return ref_bounce_out(t);
    case EasingPreset::BounceInOut:
        return t < 0.5 ? 0.5 * (1.0 - ref_bounce_out(1.0 - 2.0 * t))
                       : 0.5 * ref_bounce_out(2.0 * t - 1.0) + 0.5;
    case EasingPreset::ElasticIn: {
        constexpr double p = 0.3;
        constexpr double s = p / 4.0;
        return -std::pow(2.0, 10.0 * (t - 1.0)) * std::sin(((t - 1.0) - s) * (2.0 * kPi) / p);
    }
    case EasingPreset::ElasticOut: {
        constexpr double p = 0.3;
        constexpr double s = p / 4.0;
        return std::pow(2.0, -10.0 * t) * std::sin((t - s) * (2.0 * kPi) / p) + 1.0;
    }
    case EasingPreset::ElasticInOut: {
        constexpr double p = 0.45;
        constexpr double s = p / 4.0;
        const double u = 2.0 * t - 1.0;
        if (u < 0.0) {
            return -0.5 * std::pow(2.0, 10.0 * u) * std::sin((u - s) * (2.0 * kPi) / p);
        }
        return 0.5 * std::pow(2.0, -10.0 * u) * std::sin((u - s) * (2.0 * kPi) / p) + 1.0;
    }
    }
    return 0.0;
}

void test_all_31_easing_presets_double_precision() {
    const EasingPreset all_presets[] = {
        EasingPreset::Linear,
        EasingPreset::QuadIn, EasingPreset::QuadOut, EasingPreset::QuadInOut,
        EasingPreset::CubicIn, EasingPreset::CubicOut, EasingPreset::CubicInOut,
        EasingPreset::QuartIn, EasingPreset::QuartOut, EasingPreset::QuartInOut,
        EasingPreset::QuintIn, EasingPreset::QuintOut, EasingPreset::QuintInOut,
        EasingPreset::SineIn, EasingPreset::SineOut, EasingPreset::SineInOut,
        EasingPreset::ExpoIn, EasingPreset::ExpoOut, EasingPreset::ExpoInOut,
        EasingPreset::CircIn, EasingPreset::CircOut, EasingPreset::CircInOut,
        EasingPreset::BackIn, EasingPreset::BackOut, EasingPreset::BackInOut,
        EasingPreset::BounceIn, EasingPreset::BounceOut, EasingPreset::BounceInOut,
        EasingPreset::ElasticIn, EasingPreset::ElasticOut, EasingPreset::ElasticInOut,
    };
    static_assert(sizeof(all_presets) / sizeof(all_presets[0]) == twink::kEasingPresetCount,
                  "All 31 presets covered");

    for (EasingPreset preset : all_presets) {
        // Exact endpoints
        require(twink::ease(preset, 0.0) == 0.0, "exact easing start 0.0");
        require(twink::ease(preset, 1.0) == 1.0, "exact easing end 1.0");
        require(twink::ease(preset, 0.0f) == 0.0f, "exact float easing start 0.0f");
        require(twink::ease(preset, 1.0f) == 1.0f, "exact float easing end 1.0f");

        // Compare against independent double-precision reference across [0, 1]
        for (int i = 0; i <= 100; ++i) {
            const double t = static_cast<double>(i) / 100.0;
            require_near(twink::ease(preset, t), reference_easing(preset, t), 1e-13,
                         twink::easing_preset_name(preset));
        }

        // Validated try_ease rejects NaN and out-of-domain inputs
        const auto nan_r = twink::try_ease(preset, std::numeric_limits<double>::quiet_NaN());
        require(!nan_r.has_value() && nan_r.error() == ErrorCode::NonFiniteValue, "try_ease rejects NaN");
        const auto neg_r = twink::try_ease(preset, -0.01);
        require(!neg_r.has_value() && neg_r.error() == ErrorCode::InvalidArgument, "try_ease rejects t < 0");
        const auto hi_r = twink::try_ease(preset, 1.01);
        require(!hi_r.has_value() && hi_r.error() == ErrorCode::InvalidArgument, "try_ease rejects t > 1");
    }

    // Verify intentional overshoot on Back and Elastic
    require(twink::ease(EasingPreset::BackIn, 0.25) < 0.0, "BackIn overshoots below 0");
    require(twink::ease(EasingPreset::BackOut, 0.75) > 1.0, "BackOut overshoots above 1");
    require(twink::ease(EasingPreset::ElasticOut, 0.2) > 1.0, "ElasticOut overshoots above 1");

    // Verify double precision does NOT round through float (test non-float-representable t)
    const double t_double = 0.30000000000000004;
    const double t_float_rounded = static_cast<double>(static_cast<float>(t_double));
    require(t_double != t_float_rounded, "test input is not float-representable");
    const double q_double = twink::ease(EasingPreset::QuadIn, t_double);
    const double q_expected = t_double * t_double;
    const double q_if_float = t_float_rounded * t_float_rounded;
    require_near(q_double, q_expected, 1e-15, "QuadIn retains full double precision");
    require(std::fabs(q_double - q_if_float) > 1e-10, "QuadIn did not round input through float");
}

void test_cubic_bezier_easing() {
    // Reject invalid x control points and nonfinite values
    require(CubicBezierEasing::create(-0.1, 0.0, 0.5, 1.0).error() == ErrorCode::InvalidControlPoint,
            "reject x1 < 0");
    require(CubicBezierEasing::create(1.1, 0.0, 0.5, 1.0).error() == ErrorCode::InvalidControlPoint,
            "reject x1 > 1");
    require(CubicBezierEasing::create(0.2, 0.0, -0.01, 1.0).error() == ErrorCode::InvalidControlPoint,
            "reject x2 < 0");
    require(CubicBezierEasing::create(0.2, 0.0, 1.01, 1.0).error() == ErrorCode::InvalidControlPoint,
            "reject x2 > 1");
    require(CubicBezierEasing::create(std::numeric_limits<double>::quiet_NaN(), 0.0, 0.5, 1.0).error() ==
                ErrorCode::NonFiniteValue,
            "reject NaN control point");
    require(CubicBezierEasing::create(0.5, std::numeric_limits<double>::infinity(), 0.5, 1.0).error() ==
                ErrorCode::NonFiniteValue,
            "reject Inf y1");

    // Known analytic cubic Bezier: x1=0.25, y1=0.1, x2=0.25, y2=1.0 (CSS ease)
    // Verify parametric ground truth: for any u in [0, 1], evaluate(B_x(u)) == B_y(u) to double precision!
    const auto ease_css = CubicBezierEasing::create(0.25, 0.1, 0.25, 1.0);
    require(ease_css.has_value(), "CSS ease bezier valid");
    require(ease_css.value().evaluate(0.0) == 0.0, "bezier exact 0");
    require(ease_css.value().evaluate(1.0) == 1.0, "bezier exact 1");

    auto eval_poly = [](double p1, double p2, double u) {
        const double omt = 1.0 - u;
        return 3.0 * omt * omt * u * p1 + 3.0 * omt * u * u * p2 + u * u * u;
    };

    const double test_us[] = {0.0, 0.05, 0.123456789012345, 0.3333333333333333, 0.5, 0.7777777777777777, 0.99, 1.0};
    for (double u : test_us) {
        const double x = eval_poly(0.25, 0.25, u);
        const double y_expected = eval_poly(0.1, 1.0, u);
        const double y_actual = ease_css.value().evaluate(x);
        require_near(y_actual, y_expected, 1e-13, "cubic bezier double-precision inversion");
    }

    // Zero-slope endpoint control points (x1=0, x2=1 and x1=0, x2=0) where Newton derivative vanishes
    const auto steep = CubicBezierEasing::create(0.0, 0.0, 0.0, 1.0);
    require(steep.has_value(), "zero-slope bezier valid");
    for (double u : test_us) {
        const double x = eval_poly(0.0, 0.0, u);
        const double y_expected = eval_poly(0.0, 1.0, u);
        require_near(steep.value().evaluate(x), y_expected, 1e-12, "zero-slope bezier inversion");
    }

    // Extreme near-zero-slope point: (0, 1, 0, 1) has B_x(u) = u^3, so at x = 1e-15,
    // true u = 1e-5 and B_y(u) = 3*(1-u)^2*u + 3*(1-u)*u^2 + u^3 ≈ 3e-5.
    const auto flat_start = CubicBezierEasing::create(0.0, 1.0, 0.0, 1.0).value();
    const double u_tiny = 1e-5;
    const double x_tiny = eval_poly(0.0, 0.0, u_tiny); // 1e-15
    const double y_tiny_expected = eval_poly(1.0, 1.0, u_tiny);
    require_near(flat_start.evaluate(x_tiny), y_tiny_expected, 1e-12,
                 "zero-slope bezier does not terminate prematurely at x=1e-15");

    // Intentional overshoot via y1/y2 outside [0, 1]
    const auto overshoot = CubicBezierEasing::create(0.34, 1.56, 0.64, 1.0);
    require(overshoot.has_value(), "overshooting bezier valid");
    require(overshoot.value().evaluate(0.5) > 1.0, "bezier preserves intentional overshoot");
    require(overshoot.value().evaluate(0.0) == 0.0, "overshooting bezier exact 0");
    require(overshoot.value().evaluate(1.0) == 1.0, "overshooting bezier exact 1");

    // Check double precision is not degraded through float on interior non-float x
    const double u_exact = 0.4123456789012345;
    const double x_exact = eval_poly(0.42, 0.58, u_exact);
    const double x_float = static_cast<double>(static_cast<float>(x_exact));
    require(x_exact != x_float, "bezier x input is not float-representable");
    const auto ease_io = CubicBezierEasing::create(0.42, 0.0, 0.58, 1.0).value();
    const double y_exact = ease_io.evaluate(x_exact);
    const double y_truth = eval_poly(0.0, 1.0, u_exact);
    const double y_if_float = ease_io.evaluate(x_float);
    require_near(y_exact, y_truth, 1e-13, "bezier double precision accuracy");
    require(std::fabs(y_exact - y_if_float) > 1e-10, "bezier did not round x through float");
}

struct RecordingPolicy {
    double* last_progress = nullptr;

    double interpolate(double from, double to, double progress) const noexcept {
        if (last_progress != nullptr) {
            *last_progress = progress;
        }
        return from + (to - from) * progress;
    }
};

struct NonNumericTag {
    int id = 0;
    bool operator==(const NonNumericTag& other) const noexcept { return id == other.id; }
};

void test_interpolation_and_remap() {
    // Exact endpoints and linear interpolation for float, double, and fixed-size arrays
    require(twink::lerp(10.0, 20.0, 0.0) == 10.0, "double lerp exact start");
    require(twink::lerp(10.0, 20.0, 1.0) == 20.0, "double lerp exact end");
    require_near(twink::lerp(10.0, 20.0, 0.25), 12.5, 1e-15, "double lerp interior");
    require_near(twink::lerp(10.0, 20.0, 1.5), 25.0, 1e-15, "double lerp unclamped overshoot");
    require_near(twink::lerp(10.0, 20.0, -0.5), 5.0, 1e-15, "double lerp unclamped undershoot");

    require(twink::lerp(1.0f, 3.0f, 0.0) == 1.0f, "float lerp exact start");
    require(twink::lerp(1.0f, 3.0f, 1.0) == 3.0f, "float lerp exact end");
    require_near(twink::lerp(1.0f, 3.0f, 0.5), 2.0, 1e-6, "float lerp midpoint");

    const std::array<double, 3> a3{0.0, -10.0, 100.0};
    const std::array<double, 3> b3{10.0, 10.0, 200.0};
    const auto mid3 = twink::lerp(a3, b3, 0.5);
    require_near(mid3[0], 5.0, 1e-15, "array3[0] lerp");
    require_near(mid3[1], 0.0, 1e-15, "array3[1] lerp");
    require_near(mid3[2], 150.0, 1e-15, "array3[2] lerp");

    // Discrete interpolation (right-continuous default, left-continuous optional)
    require(twink::discrete_interpolate(NonNumericTag{1}, NonNumericTag{2}, 0.0) == NonNumericTag{1},
            "discrete right-continuous at 0");
    require(twink::discrete_interpolate(NonNumericTag{1}, NonNumericTag{2}, 0.999) == NonNumericTag{1},
            "discrete right-continuous before 1");
    require(twink::discrete_interpolate(NonNumericTag{1}, NonNumericTag{2}, 1.0) == NonNumericTag{2},
            "discrete right-continuous at 1");
    require(twink::discrete_interpolate(NonNumericTag{1}, NonNumericTag{2}, 0.0, DiscreteMode::LeftContinuous) ==
                NonNumericTag{1},
            "discrete left-continuous at 0");
    require(twink::discrete_interpolate(NonNumericTag{1}, NonNumericTag{2}, 0.001, DiscreteMode::LeftContinuous) ==
                NonNumericTag{2},
            "discrete left-continuous after 0");

    // Eased range remapping
    const auto remapped = twink::remap(50.0, 0.0, 100.0, 10.0, 20.0, Easing(EasingPreset::QuadIn));
    require(remapped.has_value(), "remap quad in valid");
    require_near(remapped.value(), 12.5, 1e-15, "remap(50, [0,100], [10,20], QuadIn) == 12.5");

    // Clamping outside input range
    const auto clamped_lo = twink::remap(-50.0, 0.0, 100.0, 10.0, 20.0, Easing(EasingPreset::QuadIn), ClampMode::ClampInput);
    require(clamped_lo.has_value() && clamped_lo.value() == 10.0, "remap clamps below in_min");
    const auto clamped_hi = twink::remap(150.0, 0.0, 100.0, 10.0, 20.0, Easing(EasingPreset::QuadIn), ClampMode::ClampInput);
    require(clamped_hi.has_value() && clamped_hi.value() == 20.0, "remap clamps above in_max");

    // Reversed input range [100, 0] -> [0, 10]
    const auto rev = twink::remap(25.0, 100.0, 0.0, 0.0, 10.0);
    require(rev.has_value(), "reversed input domain works");
    require_near(rev.value(), 7.5, 1e-15, "remap reversed range");

    // Custom policy receives unclamped overshooting eased progress!
    double observed_progress = 0.0;
    const auto overshooting_bezier = CubicBezierEasing::create(0.34, 1.56, 0.64, 1.0).value();
    const auto custom_res = twink::remap(
        0.5, 0.0, 1.0, 0.0, 100.0, Easing(overshooting_bezier), ClampMode::ClampInput, RecordingPolicy{&observed_progress});
    require(custom_res.has_value(), "custom policy remap ok");
    require(observed_progress > 1.0, "custom policy receives unclamped overshoot > 1.0");
    require(custom_res.value() > 100.0, "custom policy output reflects overshoot");

    // Invalid remap inputs rejected with structured errors
    const auto deg = twink::remap(5.0, 10.0, 10.0, 0.0, 1.0);
    require(!deg.has_value() && deg.error() == ErrorCode::DegenerateRange, "reject degenerate range");
    const auto bad_policy = twink::remap(0.5, 0.0, 1.0, NonNumericTag{1}, NonNumericTag{2});
    require(!bad_policy.has_value() && bad_policy.error() == ErrorCode::UnsupportedPolicy,
            "reject LinearInterpolation on unsupported custom type");
    const auto nan_end = twink::remap(0.5, 0.0, 1.0, 0.0, std::numeric_limits<double>::quiet_NaN());
    require(!nan_end.has_value() && nan_end.error() == ErrorCode::NonFiniteValue, "reject NaN output endpoint");
    const auto null_fn = Easing::from_function(nullptr);
    require(!null_fn.has_value() && null_fn.error() == ErrorCode::InvalidArgument, "reject null easing fn");

    // Invalid EasingPreset enum rejected up front by Easing::valid() and remap()
    const auto bogus_preset = static_cast<EasingPreset>(255);
    require(!Easing(bogus_preset).valid(), "out-of-range EasingPreset is invalid");
    const auto bad_preset_remap = twink::remap(0.5, 0.0, 1.0, 0.0, 10.0, Easing(bogus_preset));
    require(!bad_preset_remap.has_value() && bad_preset_remap.error() == ErrorCode::InvalidArgument,
            "remap rejects invalid EasingPreset");

    // Extreme finite double interpolation & remap overflow robustness
    const double dmax = std::numeric_limits<double>::max();
    require_near(twink::lerp(-dmax, dmax, 0.5), 0.0, 1e-12, "lerp(-DBL_MAX, DBL_MAX, 0.5) == 0.0");
    require(twink::lerp(-dmax, dmax, 0.0) == -dmax, "lerp(-DBL_MAX, DBL_MAX, 0.0) exact");
    require(twink::lerp(-dmax, dmax, 1.0) == dmax, "lerp(-DBL_MAX, DBL_MAX, 1.0) exact");
    require_near(twink::lerp(-dmax, dmax, 0.25), -0.5 * dmax, dmax * 1e-14,
                 "lerp(-DBL_MAX, DBL_MAX, 0.25) == -0.5*DBL_MAX");

    const auto remap_extreme = twink::remap(0.0, -dmax, dmax, 0.0, 1.0);
    require(remap_extreme.has_value(), "remap midpoint of [-DBL_MAX, DBL_MAX] succeeds");
    require_near(remap_extreme.value(), 0.5, 1e-14, "remap(0, [-DBL_MAX, DBL_MAX], [0, 1]) == 0.5");

    const auto remap_extreme_out = twink::remap(0.5, 0.0, 1.0, -dmax, dmax);
    require(remap_extreme_out.has_value(), "remap into [-DBL_MAX, DBL_MAX] succeeds");
    require_near(remap_extreme_out.value(), 0.0, 1e-12, "remap(0.5, [0, 1], [-DBL_MAX, DBL_MAX]) == 0.0");

    // Genuine output overflow under unclamped overshoot returns structured NonFiniteValue error
    const auto remap_overflow = twink::remap(
        0.75, 0.0, 1.0, -dmax, dmax, Easing(EasingPreset::BackOut), ClampMode::ClampInput);
    require(!remap_overflow.has_value() && remap_overflow.error() == ErrorCode::NonFiniteValue,
            "remap rejects non-finite overflowed output");
}

} // namespace

int main() {
    test_strict_build_witness();
    test_chrono_conversions_and_rounding();
    test_checked_time_arithmetic();
    test_fixed_rate_and_euclidean_carry();
    test_all_31_easing_presets_double_precision();
    test_cubic_bezier_easing();
    test_interpolation_and_remap();
    std::cout << "twink_math_tests passed\n";
    return 0;
}
