// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#pragma once

#include <algorithm>
#include <array>
#include <cfenv>
#include <cmath>
#include <cstddef>
#include <limits>
#include <optional>
#include <type_traits>

#include <twink/math/error.hpp>
#include <twink/math/time.hpp>

#if defined(_MSC_VER)
#define TWINK_DETAIL_NOINLINE __declspec(noinline)
#elif defined(__GNUC__) || defined(__clang__)
#define TWINK_DETAIL_NOINLINE __attribute__((noinline))
#else
#define TWINK_DETAIL_NOINLINE
#endif

namespace twink {

namespace detail {

inline bool is_nearest_rounding(int rounding) noexcept {
#ifdef FE_TONEAREST
    return rounding == FE_TONEAREST;
#else
    (void)rounding;
    return false;
#endif
}

constexpr bool wide_ld_exponent =
    std::numeric_limits<long double>::digits > std::numeric_limits<double>::digits &&
    std::numeric_limits<long double>::min_exponent <= -4096 &&
    std::numeric_limits<long double>::max_exponent >= 4096;

constexpr bool dekker_fma_supported =
    wide_ld_exponent &&
    std::numeric_limits<long double>::radix == 2 &&
    std::numeric_limits<long double>::is_iec559 &&
    std::numeric_limits<long double>::digits == 64;

constexpr long double power_of_two_ld(int exponent) noexcept {
    long double value = 1.0L;
    for (int i = 0; i < exponent; ++i) {
        value *= 2.0L;
    }
    return value;
}

inline bool dekker_operand_ordinary(long double x) noexcept {
    // Do not spell extended-range literals: even an unused branch must parse
    // on targets where long double is binary64 (notably MSVC).
    constexpr int bound_exponent = wide_ld_exponent ? 4000 : 0;
    constexpr long double bound = power_of_two_ld(bound_exponent);
    const long double magnitude = std::abs(x);
    return dekker_fma_supported && (magnitude == 0 || (magnitude >= 1.0L / bound && magnitude <= bound));
}

inline void split_ld(long double x, long double& hi, long double& lo) noexcept {
    constexpr int half = (std::numeric_limits<long double>::digits + 1) / 2;
    constexpr long double factor = power_of_two_ld(half) + 1.0L;
    const long double scaled = factor * x;
    hi = scaled - (scaled - x);
    lo = x - hi;
}

inline void two_prod_ld(long double a, long double b, long double& hi, long double& lo) noexcept {
    hi = a * b;
    long double a_hi = 0;
    long double a_lo = 0;
    long double b_hi = 0;
    long double b_lo = 0;
    split_ld(a, a_hi, a_lo);
    split_ld(b, b_hi, b_lo);
    lo = ((a_hi * b_hi - hi) + a_hi * b_lo + a_lo * b_hi) + a_lo * b_lo;
}

inline void two_sum_ld(long double a, long double b, long double& sum, long double& err) noexcept {
    sum = a + b;
    const long double virtual_b = sum - a;
    err = (a - (sum - virtual_b)) + (b - virtual_b);
}

// Computes exact round-to-nearest long double fma(a, b, c) using Dekker-Veltkamp
// splitting and Knuth TwoSum when the final rounding is unambiguously certified.
// Caller must ensure FE_TONEAREST is active and dekker_fma_supported is true.
inline bool dekker_fma_exact(long double a, long double b, long double c, long double& out) noexcept {
    if (!dekker_operand_ordinary(a) || !dekker_operand_ordinary(b) || !dekker_operand_ordinary(c)) {
        return false;
    }
    if (a == 0 || b == 0) {
        out = a * b + c;
        return true;
    }
    long double p_hi = 0;
    long double p_lo = 0;
    two_prod_ld(a, b, p_hi, p_lo);
    long double s_hi = 0;
    long double s_lo = 0;
    two_sum_ld(p_hi, c, s_hi, s_lo);
    long double r_hi = 0;
    long double r_lo = 0;
    two_sum_ld(s_lo, p_lo, r_hi, r_lo);
    long double t_hi = 0;
    long double t_lo = 0;
    two_sum_ld(s_hi, r_hi, t_hi, t_lo);
    // Exact real identity: a * b + c == t_hi + (t_lo + r_lo).
    // With rem = fl(t_lo + r_lo), |rem - (t_lo + r_lo)| <= 0.5 * eps * |rem|.
    // Bracketing rem by +/- 2 * eps * |rem| guarantees monotonic RN containment.
    const long double rem = t_lo + r_lo;
    constexpr long double eps = std::numeric_limits<long double>::epsilon();
    const long double margin = (2.0L * eps) * std::abs(rem);
    const long double lo = t_hi + (rem - margin);
    const long double hi = t_hi + (rem + margin);
    if (lo == hi && lo != 0 && std::isfinite(lo)) {
        out = lo;
        return true;
    }
    return false;
}

// The wide fused operation is the reference, including range and cancellation
// behavior. On 64-bit extended long double in FE_TONEAREST, exact Dekker FMA
// avoids slow software fmal floating-point environment switches while preserving
// bit-identical 64-bit results.
struct WideFma {
    bool try_dekker = false;

    long double operator()(long double a, long double b, long double c) const noexcept {
        if constexpr (dekker_fma_supported) {
            if (try_dekker) {
                long double exact = 0;
                if (dekker_fma_exact(a, b, c, exact)) {
                    return exact;
                }
            }
        }
        return std::fma(a, b, c);
    }
};

template <typename T>
struct ReactiveTraits {
    using Scalar = T;
    static constexpr std::size_t size = 1;

    static T& at(T& value, std::size_t) noexcept { return value; }
    static const T& at(const T& value, std::size_t) noexcept { return value; }
};

template <typename T, std::size_t N>
struct ReactiveTraits<std::array<T, N>> {
    using Scalar = T;
    static constexpr std::size_t size = N;

    static T& at(std::array<T, N>& value, std::size_t i) noexcept { return value[i]; }
    static const T& at(const std::array<T, N>& value, std::size_t i) noexcept { return value[i]; }
};

template <typename T>
struct ReactiveValues : ReactiveTraits<T> {
    using Traits = ReactiveTraits<T>;
    using Scalar = typename Traits::Scalar;
    using Wide = std::array<long double, Traits::size>;

    static_assert(std::is_same_v<Scalar, float> || std::is_same_v<Scalar, double>,
                  "Reactive state must be float, double, or a std::array of those types.");

    static bool finite(const T& value) noexcept {
        for (std::size_t i = 0; i < Traits::size; ++i) {
            if (!std::isfinite(Traits::at(value, i))) {
                return false;
            }
        }
        return true;
    }

    static long double distance(const T& a, const T& b) noexcept {
        long double length = 0;
        for (std::size_t i = 0; i < Traits::size; ++i) {
            length = std::hypot(length, static_cast<long double>(Traits::at(a, i)) - Traits::at(b, i));
        }
        return length;
    }

    static Result<T> narrow(const Wide& values) noexcept {
        T result{};
        for (std::size_t i = 0; i < Traits::size; ++i) {
            if (!(std::abs(values[i]) <= std::numeric_limits<Scalar>::max())) {
                return Result<T>::err(ErrorCode::NonFiniteValue, "Reactive step exceeds the state range.");
            }
            Traits::at(result, i) = static_cast<Scalar>(values[i]);
        }
        return Result<T>::ok(result);
    }

    struct Displacement {
        Wide direction{};
        long double scale = 0;
        long double length = 0;
        long double divisor = 1;

        long double budget(long double speed, long double seconds) const noexcept {
            return scale == 0 ? 0 : ((speed / scale) / divisor) * seconds;
        }
    };

    static Displacement displacement(const T& origin, const Wide& candidate) noexcept {
        Displacement result;
        for (std::size_t i = 0; i < Traits::size; ++i) {
            result.direction[i] = candidate[i] - Traits::at(origin, i);
            if (!std::isfinite(result.direction[i])) {
                result.divisor = 2;
            }
        }
        if (result.divisor == 2) {
            // Some platforms give long double the same exponent range as double.
            for (std::size_t i = 0; i < Traits::size; ++i) {
                result.direction[i] = candidate[i] * 0.5L - Traits::at(origin, i) * 0.5L;
            }
        }
        for (const auto component : result.direction) {
            result.scale = (std::max)(result.scale, std::abs(component));
        }
        if (result.scale != 0) {
            for (auto& component : result.direction) {
                component /= result.scale;
                result.length = std::hypot(result.length, component);
            }
        }
        return result;
    }

    static bool within_speed(const T& origin, const T& destination, long double speed,
                             long double seconds) noexcept {
        Wide candidate{};
        for (std::size_t i = 0; i < Traits::size; ++i) {
            candidate[i] = Traits::at(destination, i);
        }
        const auto step = displacement(origin, candidate);
        return step.length <= step.budget(speed, seconds);
    }

    static Result<T> limit(const T& origin, Wide candidate, long double speed, long double seconds,
                           bool nearest_rounding = false) noexcept {
        for (const auto component : candidate) {
            if (!std::isfinite(component)) {
                return Result<T>::err(ErrorCode::NonFiniteValue, "Reactive step exceeds the working range.");
            }
        }
        // Compare in units of the largest displacement component. The actual
        // norm and speed times seconds may both exceed the working range.
        const auto step = displacement(origin, candidate);
        const auto budget = step.budget(speed, seconds);
        if (step.length > budget) {
            const long double fraction = (budget / step.length) * step.divisor;
            const WideFma fma{nearest_rounding};
            for (std::size_t i = 0; i < Traits::size; ++i) {
                // Keep all three operands wide. Some libc++ versions route the
                // mixed-type overload through double fma, losing range/precision.
                candidate[i] = fma(step.direction[i] * fraction, step.scale,
                                   static_cast<long double>(Traits::at(origin, i)));
            }
        }

        auto rounded = narrow(candidate);
        if (rounded && !within_speed(origin, rounded.value(), speed, seconds)) {
            // Storage rounding can move a component away from the origin by one extra ULP.
            for (std::size_t i = 0; i < Traits::size; ++i) {
                auto& component = Traits::at(rounded.value(), i);
                component = std::nextafter(component, Traits::at(origin, i));
            }
            if (!within_speed(origin, rounded.value(), speed, seconds)) {
                return Result<T>::ok(origin);
            }
        }
        return rounded;
    }
};

inline bool reactive_positive(double value) noexcept {
    return std::isfinite(value) && value > 0;
}

inline bool reactive_tolerance(double value) noexcept {
    return std::isfinite(value) && value >= 0;
}

template <typename T>
Result<void> validate_reactive_value(const T& value) noexcept {
    if (!ReactiveValues<T>::finite(value)) {
        return Result<void>::err(ErrorCode::NonFiniteValue, "Reactive state and target must be finite.");
    }
    return Result<void>::ok();
}

template <typename T>
Result<void> validate_reactive_update(const T& target, Time delta) noexcept {
    if (delta < Time::zero()) {
        return Result<void>::err(ErrorCode::NegativeDelta, "Reactive delta must be nonnegative.");
    }
    return validate_reactive_value(target);
}

// Both weights are supplied so a tiny weight survives when its complement rounds to 1.
template <typename Fma>
long double reactive_blend(long double from, long double to, long double retained,
                           long double progress, Fma& fma) noexcept {
    const long double difference = to - from;
    if (std::isfinite(difference)) {
        if (std::abs(progress) <= std::abs(retained)) {
            return fma(difference, progress, from);
        }
        return fma(-difference, retained, to);
    }
    return from * retained + to * progress;
}

template <typename Scalar>
using ProjectionWork = std::conditional_t<std::is_same_v<Scalar, float>, double, long double>;

template <typename Scalar>
constexpr bool fast_projection_supported =
    wide_ld_exponent &&
    std::numeric_limits<ProjectionWork<Scalar>>::digits >= std::numeric_limits<Scalar>::digits + 8;

template <typename Scalar>
inline bool projection_coeff_ordinary(long double x) noexcept {
    const long double magnitude = std::abs(x);
    if constexpr (std::is_same_v<Scalar, float>) {
        // Finite float inputs are in [2^-149, 2^128]; products and error bounds
        // stay normal in binary64 when coefficients are 0 or in [2^-256, 2^256].
        return magnitude == 0 || (magnitude >= 0x1p-256L && magnitude <= 0x1p256L);
    } else {
        // Finite double inputs are in [2^-1074, 2^1024]; products and error
        // bounds stay normal in 15-bit-exponent long double when coefficients
        // are 0 or in [2^-2048, 2^2048].
        constexpr int bound_exponent = wide_ld_exponent ? 2048 : 0;
        constexpr long double bound = power_of_two_ld(bound_exponent);
        return wide_ld_exponent && (magnitude == 0 || (magnitude >= 1.0L / bound && magnitude <= bound));
    }
}

template <typename Scalar>
inline bool certify_projection_interval(ProjectionWork<Scalar> candidate,
                                        ProjectionWork<Scalar> radius,
                                        Scalar& out) noexcept {
    using Work = ProjectionWork<Scalar>;
    if (radius == 0) {
        // All products and addends were exact zero; candidate preserves exact
        // IEEE signed zero across all rounding modes.
        out = static_cast<Scalar>(candidate);
        return true;
    }
    const Work low = candidate - radius;
    const Work high = candidate + radius;
    constexpr Work max = std::numeric_limits<Scalar>::max();
    if (low >= -max && high <= max && (low > 0 || high < 0)) {
        const Scalar rounded_low = static_cast<Scalar>(low);
        if (rounded_low == static_cast<Scalar>(high)) {
            out = rounded_low;
            return true;
        }
    }
    return false;
}

TWINK_DETAIL_NOINLINE inline long double fallback_blend(long double from, long double to,
                                                        long double retained, long double progress,
                                                        bool nearest_rounding) noexcept {
    WideFma reference{nearest_rounding};
    return reactive_blend(from, to, retained, progress, reference);
}

// Apply three retained factors after including the state magnitude. Splitting
// the exponent prevents a tiny weight from underflowing before a large state
// component brings the result back into range.
inline long double decayed_product(long double a, long double b, long double decay) noexcept {
    int a_exponent = 0;
    int b_exponent = 0;
    int decay_exponent = 0;
    const long double a_fraction = std::frexp(a, &a_exponent);
    const long double b_fraction = std::frexp(b, &b_exponent);
    const long double decay_fraction = std::frexp(decay, &decay_exponent);
    return std::scalbn(a_fraction * b_fraction * decay_fraction * decay_fraction * decay_fraction,
                       a_exponent + b_exponent + 3 * decay_exponent);
}

inline long double decayed_difference(long double a, long double b, long double weight,
                                      long double decay) noexcept {
    const auto difference = a - b;
    if (std::isfinite(difference)) {
        return decayed_product(difference, weight, decay);
    }
    return decayed_product(a, weight, decay) - decayed_product(b, weight, decay);
}

} // namespace detail

// First-order exponential target tracking. Times are in seconds and optional
// settling is an absolute position tolerance (Euclidean for arrays).
template <typename T>
class DampedValue {
public:
    static Result<DampedValue> from_half_life(T initial_value, double half_life_seconds,
                                             std::optional<double> position_tolerance = {}) noexcept {
        return create(initial_value, half_life_seconds, 0.693147180559945309417L, position_tolerance);
    }

    static Result<DampedValue> from_time_constant(T initial_value, double time_constant_seconds,
                                                 std::optional<double> position_tolerance = {}) noexcept {
        return create(initial_value, time_constant_seconds, 1, position_tolerance);
    }

    const T& value() const noexcept { return value_; }

    Result<void> replace_value(const T& value) noexcept {
        const auto valid = detail::validate_reactive_value(value);
        if (valid) {
            value_ = value;
        }
        return valid;
    }

    Result<void> snap(const T& value) noexcept { return replace_value(value); }

    Result<void> update(const T& target, Time delta) noexcept {
        const auto valid = detail::validate_reactive_update(target, delta);
        if (!valid || delta == Time::zero()) {
            return valid;
        }

        const int rounding = std::fegetround();
        const bool nearest_rounding = detail::is_nearest_rounding(rounding);
        const bool cache_hit = rounding >= 0 && delta == cached_delta_ && rounding == cached_rounding_;
        DampedStep step{};
        bool split_decay = false;
        long double quarter = 1;
        if (cache_hit) {
            step = cached_step_;
        } else {
            const long double exponent = -decay_ * (delta.to_seconds() / static_cast<long double>(seconds_));
            step.retained = std::exp(exponent);
            step.progress = -std::expm1(exponent);
            split_decay = step.retained < std::numeric_limits<long double>::min();
            quarter = split_decay ? std::exp(exponent * 0.25L) : 1;
            step.fast_ready = !split_decay &&
                detail::fast_projection_supported<Scalar> &&
                detail::projection_coeff_ordinary<Scalar>(step.retained) &&
                detail::projection_coeff_ordinary<Scalar>(step.progress);
            step.use_progress = std::abs(step.progress) <= std::abs(step.retained);
        }

        T candidate_value{};
        if constexpr (detail::fast_projection_supported<Scalar>) {
            if (step.fast_ready) {
                using Work = detail::ProjectionWork<Scalar>;
                constexpr Work eps = std::numeric_limits<Work>::epsilon();
                for (std::size_t i = 0; i < Values::size; ++i) {
                    const long double from = Values::at(value_, i);
                    const long double to = Values::at(target, i);
                    const long double diff = to - from;
                    const long double a = step.use_progress ? diff : -diff;
                    const long double b = step.use_progress ? step.progress : step.retained;
                    const long double c = step.use_progress ? from : to;
                    Work sum{};
                    Work radius{};
                    if constexpr (std::is_same_v<Work, long double>) {
                        const long double product = a * b;
                        sum = product + c;
                        radius = (2.5L * eps) * (std::abs(product) + std::abs(sum));
                    } else {
                        const double product = static_cast<double>(a) * static_cast<double>(b);
                        const double addend = static_cast<double>(c);
                        sum = product + addend;
                        radius = (16.0 * eps) * (std::abs(product) + std::abs(addend));
                    }
                    Scalar projected{};
                    if (!detail::certify_projection_interval<Scalar>(sum, radius, projected)) {
                        const long double ref = detail::fallback_blend(from, to, step.retained, step.progress,
                                                                       nearest_rounding);
                        if (!(std::abs(ref) <= std::numeric_limits<Scalar>::max())) {
                            return Result<void>::err(ErrorCode::NonFiniteValue, "Reactive step exceeds the state range.");
                        }
                        projected = static_cast<Scalar>(ref);
                    }
                    Values::at(candidate_value, i) = projected;
                }
                value_ = tolerance_ && Values::distance(candidate_value, target) <= *tolerance_
                    ? target
                    : candidate_value;
                if (!cache_hit && rounding >= 0) {
                    cached_delta_ = delta;
                    cached_rounding_ = rounding;
                    cached_step_ = step;
                }
                return Result<void>::ok();
            }
        }

        typename Values::Wide next{};
        detail::WideFma reference{nearest_rounding};
        for (std::size_t i = 0; i < Values::size; ++i) {
            const long double from = Values::at(value_, i);
            const long double to = Values::at(target, i);
            next[i] = split_decay
                ? to + detail::decayed_difference(from, to, quarter, quarter)
                : detail::reactive_blend(from, to, step.retained, step.progress, reference);
        }

        const auto candidate = Values::narrow(next);
        if (!candidate) {
            return Result<void>::err(candidate.error());
        }
        value_ = tolerance_ && Values::distance(candidate.value(), target) <= *tolerance_
            ? target
            : candidate.value();
        if (!cache_hit && !split_decay && rounding >= 0) {
            cached_delta_ = delta;
            cached_rounding_ = rounding;
            cached_step_ = step;
        }
        return Result<void>::ok();
    }

    Result<void> update(const T& target, Duration delta) noexcept { return update(target, delta.as_time()); }

private:
    using Values = detail::ReactiveValues<T>;
    using Scalar = typename Values::Scalar;

    struct DampedStep {
        long double retained = 1;
        long double progress = 0;
        bool fast_ready = false;
        bool use_progress = false;
    };

    static Result<DampedValue> create(T initial_value, double seconds, long double decay,
                                      std::optional<double> tolerance) noexcept {
        const auto valid = detail::validate_reactive_value(initial_value);
        if (!valid) {
            return Result<DampedValue>::err(valid.error());
        }
        if (!detail::reactive_positive(seconds) ||
            (tolerance && !detail::reactive_tolerance(*tolerance))) {
            return Result<DampedValue>::err(ErrorCode::InvalidArgument, "Invalid damping time or tolerance.");
        }
        return Result<DampedValue>::ok(DampedValue(initial_value, seconds, decay, tolerance));
    }

    DampedValue(T initial_value, double seconds, long double decay, std::optional<double> tolerance) noexcept
        : value_(initial_value), seconds_(seconds), decay_(decay), tolerance_(tolerance) {}

    T value_;
    double seconds_;
    long double decay_;
    std::optional<double> tolerance_;
    Time cached_delta_{Time::from_nanoseconds(-1)};
    int cached_rounding_ = -1;
    DampedStep cached_step_{};
};

// Position is in value units, velocity is in value units per second.
// Each tolerance is absolute for scalars and Euclidean for arrays.
struct SettlingTolerance {
    double position = 0;
    double velocity = 0;
};

template <typename T>
struct ReactiveState {
    T value{};
    T velocity{};
};

namespace detail {

struct MotionStep {
    long double retained_position;
    long double position_progress;
    long double velocity_to_position;
    long double offset_to_velocity;
    long double retained_velocity;
    long double remaining_decay = 1;
};

MotionStep critical_step(long double seconds, long double phase) noexcept;
MotionStep spring_step(long double seconds, long double frequency, long double damping_ratio) noexcept;

inline bool valid_settling(const std::optional<SettlingTolerance>& settling) noexcept {
    return !settling || (reactive_tolerance(settling->position) && reactive_tolerance(settling->velocity));
}

inline long double scaled_difference(long double a, long double b, long double scale) noexcept {
    const long double difference = a - b;
    return std::isfinite(difference) ? difference * scale : a * scale - b * scale;
}

TWINK_DETAIL_NOINLINE inline long double fallback_motion_position(long double from, long double to,
                                                                  long double initial_velocity,
                                                                  const MotionStep& step,
                                                                  bool nearest_rounding) noexcept {
    WideFma reference{nearest_rounding};
    return reference(step.velocity_to_position, initial_velocity,
                     reactive_blend(from, to, step.retained_position, step.position_progress, reference));
}

TWINK_DETAIL_NOINLINE inline long double fallback_motion_velocity(long double from, long double to,
                                                                  long double initial_velocity,
                                                                  const MotionStep& step,
                                                                  bool nearest_rounding) noexcept {
    WideFma reference{nearest_rounding};
    return reference(step.retained_velocity, initial_velocity,
                     scaled_difference(from, to, step.offset_to_velocity));
}

template <typename T>
class ReactiveMotion {
public:
    ReactiveMotion(T value, std::optional<SettlingTolerance> settling) noexcept
        : state_{value, T{}}, settling_(settling) {}

    const T& value() const noexcept { return state_.value; }
    const T& velocity() const noexcept { return state_.velocity; }
    ReactiveState<T> state() const noexcept { return state_; }

    Result<void> replace_state(const ReactiveState<T>& state) noexcept {
        if (!Values::finite(state.value) || !Values::finite(state.velocity)) {
            return Result<void>::err(ErrorCode::NonFiniteValue, "Reactive value and velocity must be finite.");
        }
        state_ = state;
        return Result<void>::ok();
    }

    template <typename ComputeStep>
    Result<void> update_step(const T& target, Time delta, ComputeStep compute_step,
                             std::optional<double> max_speed = {}) noexcept {
        const auto valid = validate_reactive_update(target, delta);
        if (!valid || delta == Time::zero()) {
            return valid;
        }

        const int rounding = std::fegetround();
        const bool nearest_rounding = is_nearest_rounding(rounding);
        const bool cache_hit = rounding >= 0 && delta == cached_delta_ && rounding == cached_rounding_;
        MotionStep step{};
        bool fast_ready = false;
        bool use_progress = false;
        long double seconds = 0;
        if (cache_hit) {
            step = {
                cached_step_.retained_position,
                cached_step_.position_progress,
                cached_step_.velocity_to_position,
                cached_step_.offset_to_velocity,
                cached_step_.retained_velocity,
                1,
            };
            fast_ready = cached_step_.fast_ready;
            use_progress = cached_step_.use_progress;
            if (max_speed) {
                seconds = delta.to_seconds();
            }
        } else {
            seconds = delta.to_seconds();
            step = compute_step(seconds);
            fast_ready = step.remaining_decay == 1 &&
                fast_projection_supported<Scalar> &&
                projection_coeff_ordinary<Scalar>(step.retained_position) &&
                projection_coeff_ordinary<Scalar>(step.position_progress) &&
                projection_coeff_ordinary<Scalar>(step.velocity_to_position) &&
                projection_coeff_ordinary<Scalar>(step.offset_to_velocity) &&
                projection_coeff_ordinary<Scalar>(step.retained_velocity);
            use_progress = std::abs(step.position_progress) <= std::abs(step.retained_position);
        }

        const auto result = advance(target, step, fast_ready, use_progress, seconds, nearest_rounding, max_speed);
        if (result && !cache_hit && step.remaining_decay == 1 && rounding >= 0) {
            cached_delta_ = delta;
            cached_rounding_ = rounding;
            cached_step_ = {
                step.retained_position,
                step.position_progress,
                step.velocity_to_position,
                step.offset_to_velocity,
                step.retained_velocity,
                fast_ready,
                use_progress,
            };
        }
        return result;
    }

private:
    using Values = ReactiveValues<T>;
    using Scalar = typename Values::Scalar;

    struct CachedStep {
        long double retained_position = 1;
        long double position_progress = 0;
        long double velocity_to_position = 0;
        long double offset_to_velocity = 0;
        long double retained_velocity = 1;
        bool fast_ready = false;
        bool use_progress = false;
    };

    Result<void> advance(const T& target, const MotionStep& step, bool fast_ready, bool use_progress,
                         long double seconds, bool nearest_rounding, std::optional<double> max_speed) noexcept {
        if constexpr (fast_projection_supported<Scalar>) {
            if (!max_speed && fast_ready) {
                using Work = ProjectionWork<Scalar>;
                constexpr Work eps = std::numeric_limits<Work>::epsilon();
                T next_position{};
                T next_velocity{};
                for (std::size_t i = 0; i < Values::size; ++i) {
                    const long double from = Values::at(state_.value, i);
                    const long double to = Values::at(target, i);
                    const long double initial_velocity = Values::at(state_.velocity, i);
                    // Keep to - from and from - to separate for exact signed zero and directed rounding.
                    const long double diff_to_from = to - from;
                    const long double diff_from_to = from - to;

                    {
                        const long double a1 = use_progress ? diff_to_from : -diff_to_from;
                        const long double b1 = use_progress ? step.position_progress : step.retained_position;
                        const long double c1 = use_progress ? from : to;
                        Work sum{};
                        Work radius{};
                        if constexpr (std::is_same_v<Work, long double>) {
                            const long double p1 = a1 * b1;
                            const long double blended = p1 + c1;
                            const long double p2 = step.velocity_to_position * initial_velocity;
                            sum = p2 + blended;
                            radius = (2.5L * eps) *
                                (std::abs(p1) + std::abs(blended) + std::abs(p2) + std::abs(sum));
                        } else {
                            const double p1 = static_cast<double>(a1) * static_cast<double>(b1);
                            const double c1_d = static_cast<double>(c1);
                            const double blended = p1 + c1_d;
                            const double p2 = static_cast<double>(step.velocity_to_position) *
                                static_cast<double>(initial_velocity);
                            sum = p2 + blended;
                            radius = (16.0 * eps) *
                                (std::abs(p1) + std::abs(c1_d) + std::abs(p2) + std::abs(blended));
                        }
                        Scalar projected{};
                        if (!certify_projection_interval<Scalar>(sum, radius, projected)) {
                            const long double ref = fallback_motion_position(from, to, initial_velocity, step,
                                                                             nearest_rounding);
                            if (!(std::abs(ref) <= std::numeric_limits<Scalar>::max())) {
                                return Result<void>::err(ErrorCode::NonFiniteValue, "Reactive step exceeds the state range.");
                            }
                            projected = static_cast<Scalar>(ref);
                        }
                        Values::at(next_position, i) = projected;
                    }

                    {
                        const long double scaled = diff_from_to * step.offset_to_velocity;
                        Work sum{};
                        Work radius{};
                        if constexpr (std::is_same_v<Work, long double>) {
                            const long double pv = step.retained_velocity * initial_velocity;
                            sum = pv + scaled;
                            radius = (2.5L * eps) * (std::abs(pv) + std::abs(sum));
                        } else {
                            const double pv = static_cast<double>(step.retained_velocity) *
                                static_cast<double>(initial_velocity);
                            const double sd = static_cast<double>(scaled);
                            sum = pv + sd;
                            radius = (16.0 * eps) * (std::abs(pv) + std::abs(sd));
                        }
                        Scalar projected{};
                        if (!certify_projection_interval<Scalar>(sum, radius, projected)) {
                            const long double ref = fallback_motion_velocity(from, to, initial_velocity, step,
                                                                             nearest_rounding);
                            if (!(std::abs(ref) <= std::numeric_limits<Scalar>::max())) {
                                return Result<void>::err(ErrorCode::NonFiniteValue, "Reactive step exceeds the state range.");
                            }
                            projected = static_cast<Scalar>(ref);
                        }
                        Values::at(next_velocity, i) = projected;
                    }
                }

                if (settling_ && Values::distance(next_position, target) <= settling_->position &&
                    Values::distance(next_velocity, T{}) <= settling_->velocity) {
                    state_ = {target, T{}};
                } else {
                    state_ = {next_position, next_velocity};
                }
                return Result<void>::ok();
            }
        }

        typename Values::Wide position{};
        typename Values::Wide velocity{};
        WideFma reference{nearest_rounding};
        if (step.remaining_decay == 1) {
            for (std::size_t i = 0; i < Values::size; ++i) {
                const long double from = Values::at(state_.value, i);
                const long double to = Values::at(target, i);
                const long double initial_velocity = Values::at(state_.velocity, i);
                position[i] = reference(step.velocity_to_position, initial_velocity,
                                        reactive_blend(from, to, step.retained_position, step.position_progress,
                                                       reference));
                velocity[i] = reference(step.retained_velocity, initial_velocity,
                                        scaled_difference(from, to, step.offset_to_velocity));
            }
        } else {
            for (std::size_t i = 0; i < Values::size; ++i) {
                const long double from = Values::at(state_.value, i);
                const long double to = Values::at(target, i);
                const long double initial_velocity = Values::at(state_.velocity, i);
                position[i] = to + (decayed_difference(from, to, step.retained_position, step.remaining_decay)
                    + decayed_product(initial_velocity, step.velocity_to_position, step.remaining_decay));
                velocity[i] = decayed_difference(from, to, step.offset_to_velocity, step.remaining_decay)
                    + decayed_product(initial_velocity, step.retained_velocity, step.remaining_decay);
            }
        }

        const auto next_position = max_speed
            ? Values::limit(state_.value, position, *max_speed, seconds, nearest_rounding)
            : Values::narrow(position);
        if (!next_position) {
            return Result<void>::err(next_position.error());
        }
        const auto next_velocity = max_speed
            ? Values::limit(T{}, velocity, *max_speed, 1, nearest_rounding)
            : Values::narrow(velocity);
        if (!next_velocity) {
            return Result<void>::err(next_velocity.error());
        }
        if (settling_ && Values::distance(next_position.value(), target) <= settling_->position &&
            Values::distance(next_velocity.value(), T{}) <= settling_->velocity &&
            (!max_speed || Values::within_speed(state_.value, target, *max_speed, seconds))) {
            state_ = {target, T{}};
        } else {
            state_ = {next_position.value(), next_velocity.value()};
        }
        return Result<void>::ok();
    }

    ReactiveState<T> state_;
    std::optional<SettlingTolerance> settling_;
    Time cached_delta_{Time::from_nanoseconds(-1)};
    int cached_rounding_ = -1;
    CachedStep cached_step_{};
};

} // namespace detail

// Velocity-aware critical damping with an explicit time constant in seconds.
// If max_speed is set (value units per second), each stored step is limited
// to max_speed * elapsed seconds and stored velocity is limited to max_speed.
// Limits apply to magnitudes, and also constrain the displacement from settling.
template <typename T>
class SmoothDamp {
public:
    static Result<SmoothDamp> create(T initial_value, double time_constant_seconds,
                                     std::optional<double> max_speed = {},
                                     std::optional<SettlingTolerance> settling = {}) noexcept {
        const auto valid = detail::validate_reactive_value(initial_value);
        if (!valid) {
            return Result<SmoothDamp>::err(valid.error());
        }
        if (!detail::reactive_positive(time_constant_seconds) ||
            (max_speed && !detail::reactive_positive(*max_speed)) || !detail::valid_settling(settling)) {
            return Result<SmoothDamp>::err(ErrorCode::InvalidArgument, "Invalid SmoothDamp time, speed, or tolerance.");
        }
        return Result<SmoothDamp>::ok(SmoothDamp(initial_value, time_constant_seconds, max_speed, settling));
    }

    const T& value() const noexcept { return motion_.value(); }
    const T& velocity() const noexcept { return motion_.velocity(); }
    ReactiveState<T> state() const noexcept { return motion_.state(); }

    Result<void> replace_state(const ReactiveState<T>& state) noexcept { return motion_.replace_state(state); }
    Result<void> snap(const T& value) noexcept { return replace_state({value, T{}}); }

    Result<void> update(const T& target, Time delta) noexcept {
        return motion_.update_step(target, delta, [this](long double seconds) noexcept {
            return detail::critical_step(seconds, seconds / time_constant_seconds_);
        }, max_speed_);
    }

    Result<void> update(const T& target, Duration delta) noexcept { return update(target, delta.as_time()); }

private:
    SmoothDamp(T initial_value, double time_constant_seconds, std::optional<double> max_speed,
               std::optional<SettlingTolerance> settling) noexcept
        : motion_(initial_value, settling), time_constant_seconds_(time_constant_seconds), max_speed_(max_speed) {}

    detail::ReactiveMotion<T> motion_;
    double time_constant_seconds_;
    std::optional<double> max_speed_;
};

// Unit-mass damped oscillator. Natural frequency is in radians per second,
// stiffness is frequency squared, and damping ratio is dimensionless.
template <typename T>
class Spring {
public:
    static Result<Spring> from_natural_frequency(T initial_value, double radians_per_second, double damping_ratio,
                                                 std::optional<SettlingTolerance> settling = {}) noexcept {
        const auto valid = detail::validate_reactive_value(initial_value);
        if (!valid) {
            return Result<Spring>::err(valid.error());
        }
        if (!detail::reactive_positive(radians_per_second) || !detail::reactive_positive(damping_ratio) ||
            !detail::valid_settling(settling)) {
            return Result<Spring>::err(ErrorCode::InvalidArgument, "Invalid spring frequency, damping ratio, or tolerance.");
        }
        return Result<Spring>::ok(Spring(initial_value, radians_per_second, damping_ratio, settling));
    }

    static Result<Spring> from_stiffness(T initial_value, double stiffness, double damping_ratio,
                                        std::optional<SettlingTolerance> settling = {}) noexcept {
        if (!detail::reactive_positive(stiffness)) {
            return Result<Spring>::err(ErrorCode::InvalidArgument, "Invalid spring stiffness.");
        }
        return from_natural_frequency(initial_value, std::sqrt(stiffness), damping_ratio, settling);
    }

    const T& value() const noexcept { return motion_.value(); }
    const T& velocity() const noexcept { return motion_.velocity(); }
    ReactiveState<T> state() const noexcept { return motion_.state(); }

    Result<void> replace_state(const ReactiveState<T>& state) noexcept { return motion_.replace_state(state); }
    Result<void> snap(const T& value) noexcept { return replace_state({value, T{}}); }

    Result<void> update(const T& target, Time delta) noexcept {
        return motion_.update_step(target, delta, [this](long double seconds) noexcept {
            return detail::spring_step(seconds, frequency_, damping_ratio_);
        });
    }

    Result<void> update(const T& target, Duration delta) noexcept { return update(target, delta.as_time()); }

private:
    Spring(T initial_value, double frequency, double damping_ratio,
           std::optional<SettlingTolerance> settling) noexcept
        : motion_(initial_value, settling), frequency_(frequency), damping_ratio_(damping_ratio) {}

    detail::ReactiveMotion<T> motion_;
    double frequency_;
    double damping_ratio_;
};

} // namespace twink

#undef TWINK_DETAIL_NOINLINE
