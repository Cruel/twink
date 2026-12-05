// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <type_traits>

#include <twink/math/config.hpp>
#include <twink/math/easing.hpp>
#include <twink/math/error.hpp>

namespace twink {

// Extension point for types supporting built-in linear interpolation.
// Built-in support covers float, double, and fixed-size std::array of those types.
template <typename T, typename Enable = void>
struct LinearTraits {
    static constexpr bool supported = false;
};

namespace detail {

inline double lerp_double_safe(double from, double to, double progress) noexcept {
    if (progress == 0.0) {
        return from;
    }
    if (progress == 1.0) {
        return to;
    }
    if (from == to) {
        return from;
    }
    if ((from <= 0.0 && to >= 0.0) || (from >= 0.0 && to <= 0.0)) {
        return progress * to + (1.0 - progress) * from;
    }
    const double diff = to - from;
    const double candidate = from + diff * progress;
    if (std::isfinite(candidate)) {
        return candidate;
    }
    return progress * to + (1.0 - progress) * from;
}

inline double normalized_ratio_safe(double value, double in_min, double in_max) noexcept {
    const double span = in_max - in_min;
    const double offset = value - in_min;
    if (std::isfinite(span) && std::isfinite(offset)) {
        return offset / span;
    }
    const double half_min = in_min * 0.5;
    const double half_max = in_max * 0.5;
    const double half_val = value * 0.5;
    return (half_val - half_min) / (half_max - half_min);
}

} // namespace detail

template <>
struct LinearTraits<double> {
    static constexpr bool supported = true;

    static bool is_valid(double value) noexcept { return std::isfinite(value); }

    static double interpolate(double from, double to, double progress) noexcept {
        return detail::lerp_double_safe(from, to, progress);
    }
};

template <>
struct LinearTraits<float> {
    static constexpr bool supported = true;

    static bool is_valid(float value) noexcept { return std::isfinite(value); }

    static float interpolate(float from, float to, double progress) noexcept {
        if (progress == 0.0) {
            return from;
        }
        if (progress == 1.0) {
            return to;
        }
        if (from == to) {
            return from;
        }
        return static_cast<float>(
            detail::lerp_double_safe(static_cast<double>(from), static_cast<double>(to), progress));
    }
};

template <typename T, std::size_t N>
struct LinearTraits<std::array<T, N>, std::enable_if_t<LinearTraits<T>::supported>> {
    static constexpr bool supported = true;

    static bool is_valid(const std::array<T, N>& value) noexcept {
        for (std::size_t i = 0; i < N; ++i) {
            if (!LinearTraits<T>::is_valid(value[i])) {
                return false;
            }
        }
        return true;
    }

    static std::array<T, N> interpolate(const std::array<T, N>& from,
                                        const std::array<T, N>& to,
                                        double progress) noexcept {
        if (progress == 0.0) {
            return from;
        }
        if (progress == 1.0) {
            return to;
        }
        std::array<T, N> out{};
        for (std::size_t i = 0; i < N; ++i) {
            out[i] = LinearTraits<T>::interpolate(from[i], to[i], progress);
        }
        return out;
    }
};

template <typename T>
inline constexpr bool is_linear_interpolable_v = LinearTraits<T>::supported;

struct LinearInterpolation {
    template <typename T>
    static constexpr bool supports() noexcept {
        return LinearTraits<T>::supported;
    }

    template <typename T>
    Result<void> validate(const T& from, const T& to) const noexcept {
        if constexpr (!LinearTraits<T>::supported) {
            return Result<void>::err(ErrorCode::UnsupportedPolicy,
                                     "LinearInterpolation does not support this value type.");
        } else {
            if (!LinearTraits<T>::is_valid(from) || !LinearTraits<T>::is_valid(to)) {
                return Result<void>::err(ErrorCode::NonFiniteValue,
                                         "LinearInterpolation endpoints must be finite.");
            }
            return Result<void>::ok();
        }
    }

    template <typename T>
    Result<T> interpolate(const T& from, const T& to, double progress) const noexcept {
        static_assert(LinearTraits<T>::supported,
                      "LinearInterpolation requires a type with LinearTraits support.");
        const T result = LinearTraits<T>::interpolate(from, to, progress);
        if (!LinearTraits<T>::is_valid(result)) {
            return Result<T>::err(ErrorCode::NonFiniteValue,
                                  "LinearInterpolation produced a non-finite value.");
        }
        return Result<T>::ok(result);
    }
};

enum class DiscreteMode : std::uint8_t {
    // Returns 'from' for progress < 1.0 and 'to' for progress >= 1.0.
    RightContinuous = 0,
    // Returns 'from' for progress <= 0.0 and 'to' for progress > 0.0.
    LeftContinuous = 1,
};

struct DiscreteInterpolation {
    DiscreteMode mode = DiscreteMode::RightContinuous;

    template <typename T>
    static constexpr bool supports() noexcept {
        return true;
    }

    template <typename T>
    Result<void> validate(const T&, const T&) const noexcept {
        return Result<void>::ok();
    }

    template <typename T>
    T interpolate(const T& from, const T& to, double progress) const noexcept {
        if (mode == DiscreteMode::LeftContinuous) {
            return (progress <= 0.0) ? from : to;
        }
        return (progress < 1.0) ? from : to;
    }
};

namespace detail {

template <typename Policy, typename T, typename = void>
struct HasValueValidation : std::false_type {};

template <typename Policy, typename T>
struct HasValueValidation<Policy, T, std::void_t<decltype(
    std::declval<const Policy&>().validate(std::declval<const T&>()))>> : std::true_type {};

template <typename Policy, typename T, typename = void>
struct HasPairValidation : std::false_type {};

template <typename Policy, typename T>
struct HasPairValidation<
    Policy,
    T,
    std::void_t<decltype(std::declval<const Policy&>().validate(std::declval<const T&>(),
                                                                std::declval<const T&>()))>>
    : std::true_type {};

template <typename Policy, typename T, typename = void>
struct HasSupports : std::false_type {};

template <typename Policy, typename T>
struct HasSupports<Policy, T, std::void_t<decltype(Policy::template supports<T>())>>
    : std::true_type {};

template <typename Policy, typename T, typename = void>
struct HasInterpolation : std::false_type {};

template <typename Policy, typename T>
struct HasInterpolation<Policy, T, std::void_t<decltype(std::declval<const Policy&>().interpolate(
    std::declval<const T&>(), std::declval<const T&>(), 0.0))>> : std::true_type {};

template <typename Policy, typename T>
constexpr bool policy_supports_type() noexcept {
    if constexpr (HasSupports<Policy, T>::value) {
        return Policy::template supports<T>() && HasInterpolation<Policy, T>::value;
    } else {
        return HasInterpolation<Policy, T>::value;
    }
}

template <typename Policy, typename T>
Result<void> validate_policy_value(const Policy& policy, const T& value) noexcept {
    if constexpr (is_linear_interpolable_v<T>) {
        if (!LinearTraits<T>::is_valid(value)) {
            return Result<void>::err(ErrorCode::NonFiniteValue, "Invalid animation value.");
        }
    }
    if constexpr (HasValueValidation<Policy, T>::value) {
        return policy.validate(value);
    }
    return Result<void>::ok();
}

template <typename Policy, typename T>
Result<void> validate_policy_pair(const Policy& policy, const T& from, const T& to) noexcept {
    if constexpr (!policy_supports_type<Policy, T>()) {
        return Result<void>::err(ErrorCode::UnsupportedPolicy,
                                 "Interpolation policy does not support this value type.");
    } else if constexpr (HasPairValidation<Policy, T>::value) {
        return policy.validate(from, to);
    } else {
        return Result<void>::ok();
    }
}

template <typename Policy, typename T>
Result<void> validate_policy_endpoints(const Policy& policy, const T& from, const T& to) noexcept {
    if constexpr (!policy_supports_type<Policy, T>()) {
        return Result<void>::err(ErrorCode::UnsupportedPolicy,
                                 "Interpolation policy does not support this value type.");
    } else {
        const auto source = validate_policy_value(policy, from);
        if (!source) {
            return source;
        }
        const auto destination = validate_policy_value(policy, to);
        return destination ? validate_policy_pair(policy, from, to) : destination;
    }
}

template <typename Policy, typename T>
Result<T> invoke_policy_interpolate(const Policy& policy,
                                    const T& from,
                                    const T& to,
                                    double progress) noexcept {
    if constexpr (!policy_supports_type<Policy, T>()) {
        return Result<T>::err(ErrorCode::UnsupportedPolicy,
                              "Interpolation policy does not support this value type.");
    } else {
        using Ret = decltype(policy.interpolate(from, to, progress));
        if constexpr (std::is_same_v<Ret, Result<T>>) {
            return policy.interpolate(from, to, progress);
        } else {
            return Result<T>::ok(policy.interpolate(from, to, progress));
        }
    }
}

} // namespace detail

template <typename T>
inline T lerp(const T& from, const T& to, double progress) noexcept {
    static_assert(LinearTraits<T>::supported, "lerp requires a type with LinearTraits support.");
    return LinearTraits<T>::interpolate(from, to, progress);
}

template <typename T>
inline T discrete_interpolate(const T& from,
                              const T& to,
                              double progress,
                              DiscreteMode mode = DiscreteMode::RightContinuous) noexcept {
    return DiscreteInterpolation{mode}.interpolate(from, to, progress);
}

enum class ClampMode : std::uint8_t {
    ClampInput = 0,
    Unclamped = 1,
};

// Remaps `value` from [in_min, in_max] to [out_min, out_max] through `easing`
// and `policy` in double precision. Clamps input normalized progress to [0, 1]
// when ClampMode::ClampInput is selected, while passing unclamped eased progress
// (including intentional overshoot) to the interpolation policy.
template <typename T, typename Policy = LinearInterpolation>
Result<T> remap(double value,
                double in_min,
                double in_max,
                const T& out_min,
                const T& out_max,
                Easing easing = Easing{},
                ClampMode clamp_mode = ClampMode::ClampInput,
                const Policy& policy = Policy{}) noexcept {
    if (!std::isfinite(value) || !std::isfinite(in_min) || !std::isfinite(in_max)) {
        return Result<T>::err(ErrorCode::NonFiniteValue, "Remap input and domain bounds must be finite.");
    }
    if (in_min == in_max) {
        return Result<T>::err(ErrorCode::DegenerateRange, "Remap input domain must have nonzero span.");
    }
    if (!easing.valid()) {
        return Result<T>::err(ErrorCode::InvalidArgument, "Easing must be valid.");
    }

    const auto endpoints_ok = detail::validate_policy_endpoints(policy, out_min, out_max);
    if (!endpoints_ok) {
        return Result<T>::err(endpoints_ok.error());
    }

    double t = 0.0;
    if (clamp_mode == ClampMode::ClampInput) {
        if (in_min < in_max) {
            if (value <= in_min) {
                t = 0.0;
            } else if (value >= in_max) {
                t = 1.0;
            } else {
                t = detail::normalized_ratio_safe(value, in_min, in_max);
            }
        } else {
            if (value >= in_min) {
                t = 0.0;
            } else if (value <= in_max) {
                t = 1.0;
            } else {
                t = detail::normalized_ratio_safe(value, in_min, in_max);
            }
        }
    } else {
        t = detail::normalized_ratio_safe(value, in_min, in_max);
    }
    if (!std::isfinite(t)) {
        return Result<T>::err(ErrorCode::NonFiniteValue, "Normalized remap progress overflowed.");
    }
    if (clamp_mode == ClampMode::ClampInput) {
        if (t < 0.0) {
            t = 0.0;
        } else if (t > 1.0) {
            t = 1.0;
        }
    }

    const double eased = easing.evaluate(t);
    if (!std::isfinite(eased)) {
        return Result<T>::err(ErrorCode::NonFiniteValue, "Easing produced a non-finite progress value.");
    }
    return detail::invoke_policy_interpolate(policy, out_min, out_max, eased);
}

} // namespace twink
