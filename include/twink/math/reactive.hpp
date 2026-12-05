// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <optional>
#include <type_traits>

#include <twink/math/error.hpp>
#include <twink/math/time.hpp>

namespace twink {

namespace detail {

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

    static Result<T> limit(const T& origin, Wide candidate, long double speed, long double seconds) noexcept {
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
            for (std::size_t i = 0; i < Traits::size; ++i) {
                // Keep all three operands wide. Some libc++ versions route the
                // mixed-type overload through double fma, losing range/precision.
                candidate[i] = std::fma(step.direction[i] * fraction, step.scale,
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

// The wide fused operation is the reference, including range and cancellation
// behavior. For ordinary uncapped steps, certify the *stored* rounding before
// accepting cheaper arithmetic. No approximation is used for cap/settling.
struct WideFma {
    long double operator()(long double a, long double b, long double c) const noexcept {
        return std::fma(a, b, c);
    }
};

template <typename Scalar>
struct ReactiveProjectionTrial {
    // Float state has ample spare precision in double. Double state needs
    // extra precision in long double; on equal-precision platforms use FMA.
    using Work = std::conditional_t<std::is_same_v<Scalar, float>, double, long double>;
    static constexpr bool supported =
        std::numeric_limits<Work>::digits >= std::numeric_limits<Scalar>::digits + 8 &&
        std::numeric_limits<long double>::digits > std::numeric_limits<double>::digits;

    static bool ordinary(long double x) noexcept {
        const auto magnitude = std::abs(x);
        return magnitude == 0 || (magnitude >= 0x1p-64L && magnitude <= 0x1p64L);
    }

    long double operator()(long double a, long double b, long double c) noexcept {
        if (!valid || !ordinary(a) || !ordinary(b) || !ordinary(c)) {
            valid = false;
            return 0;
        }
        const Work product = static_cast<Work>(a) * static_cast<Work>(b);
        const Work addend = static_cast<Work>(c);
        const Work sum = product + addend;
        // All nonzero operands lie in [2^-64, 2^64]; conversions, products,
        // sums and error bounds are normal in Work. Allow for directed
        // rounding, input conversion, the multiply/add and the reference
        // wide FMA rounding. Nested FMA uses the previous result only as
        // its addend, so the absolute error bounds add without amplification.
        error += 16 * std::numeric_limits<Work>::epsilon() *
            (std::abs(product) + std::abs(addend));
        return sum;
    }

    bool certifies(long double candidate) const noexcept {
        if (!valid || !std::isfinite(candidate)) {
            return false;
        }
        if (error == 0) {
            // Preserve signed-zero behavior through the reference path.
            return candidate != 0 && std::abs(candidate) <= std::numeric_limits<Scalar>::max();
        }
        // Inflate once more to cover rounding in bound accumulation and
        // endpoint arithmetic. An interval crossing zero cannot certify
        // signed zero. Avoid any out-of-range floating-point conversion.
        // A nonzero error means the trial executed a guarded multiply/add,
        // and candidate is exactly a widened Work value.
        const Work center = static_cast<Work>(candidate);
        const Work radius = 2 * error;
        const Work low = center - radius;
        const Work high = center + radius;
        const Work max = std::numeric_limits<Scalar>::max();
        return low >= -max && high <= max && (low > 0 || high < 0) &&
            static_cast<Scalar>(low) == static_cast<Scalar>(high);
    }

    Work error = 0;
    bool valid = true;
};

template <typename Scalar, typename Projection>
long double reactive_projection(bool ordinary_allowed, Projection project) noexcept {
    if constexpr (ReactiveProjectionTrial<Scalar>::supported) {
        if (ordinary_allowed) {
            ReactiveProjectionTrial<Scalar> trial;
            const auto candidate = project(trial);
            if (trial.certifies(candidate)) {
                return candidate;
            }
        }
    }
    WideFma reference;
    return project(reference);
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

        const long double exponent = -decay_ * (delta.to_seconds() / static_cast<long double>(seconds_));
        const long double retained = std::exp(exponent);
        const long double progress = -std::expm1(exponent);
        const bool split_decay = retained < std::numeric_limits<long double>::min();
        const long double quarter = split_decay ? std::exp(exponent * 0.25L) : 1;
        typename Values::Wide next{};
        for (std::size_t i = 0; i < Values::size; ++i) {
            const long double from = Values::at(value_, i);
            const long double to = Values::at(target, i);
            next[i] = split_decay ? to + detail::decayed_difference(from, to, quarter, quarter)
                                  : detail::reactive_projection<typename Values::Scalar>(!tolerance_, [&](auto& fma) {
                                        return detail::reactive_blend(from, to, retained, progress, fma);
                                    });
        }

        const auto candidate = Values::narrow(next);
        if (!candidate) {
            return Result<void>::err(candidate.error());
        }
        value_ = tolerance_ && Values::distance(candidate.value(), target) <= *tolerance_
            ? target
            : candidate.value();
        return Result<void>::ok();
    }

    Result<void> update(const T& target, Duration delta) noexcept { return update(target, delta.as_time()); }

private:
    using Values = detail::ReactiveValues<T>;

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

    Result<void> advance(const T& target, const MotionStep& step, long double seconds,
                         std::optional<double> max_speed = {}) noexcept {
        typename Values::Wide position{};
        typename Values::Wide velocity{};
        for (std::size_t i = 0; i < Values::size; ++i) {
            const long double from = Values::at(state_.value, i);
            const long double to = Values::at(target, i);
            const long double initial_velocity = Values::at(state_.velocity, i);
            if (step.remaining_decay == 1) {
                const bool ordinary_allowed = !max_speed && !settling_;
                position[i] = reactive_projection<typename Values::Scalar>(ordinary_allowed, [&](auto& fma) {
                    return fma(step.velocity_to_position, initial_velocity,
                               reactive_blend(from, to, step.retained_position, step.position_progress, fma));
                });
                velocity[i] = reactive_projection<typename Values::Scalar>(ordinary_allowed, [&](auto& fma) {
                    return fma(step.retained_velocity, initial_velocity,
                               scaled_difference(from, to, step.offset_to_velocity));
                });
            } else {
                position[i] = to + (decayed_difference(from, to, step.retained_position, step.remaining_decay)
                    + decayed_product(initial_velocity, step.velocity_to_position, step.remaining_decay));
                velocity[i] = decayed_difference(from, to, step.offset_to_velocity, step.remaining_decay)
                    + decayed_product(initial_velocity, step.retained_velocity, step.remaining_decay);
            }
        }

        const auto next_position = max_speed
            ? Values::limit(state_.value, position, *max_speed, seconds)
            : Values::narrow(position);
        if (!next_position) {
            return Result<void>::err(next_position.error());
        }
        const auto next_velocity = max_speed
            ? Values::limit(T{}, velocity, *max_speed, 1)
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

private:
    using Values = ReactiveValues<T>;

    ReactiveState<T> state_;
    std::optional<SettlingTolerance> settling_;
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
        const auto valid = detail::validate_reactive_update(target, delta);
        if (!valid || delta == Time::zero()) {
            return valid;
        }
        const long double seconds = delta.to_seconds();
        return motion_.advance(target, detail::critical_step(seconds, seconds / time_constant_seconds_),
                               seconds, max_speed_);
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
        const auto valid = detail::validate_reactive_update(target, delta);
        if (!valid || delta == Time::zero()) {
            return valid;
        }
        const long double seconds = delta.to_seconds();
        return motion_.advance(target, detail::spring_step(seconds, frequency_, damping_ratio_), seconds);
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
