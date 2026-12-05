// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#pragma once

#include <chrono>
#include <cmath>
#include <type_traits>
#include <utility>

#include <twink/evaluation/sample.hpp>
#include <twink/math/config.hpp>
#include <twink/math/easing.hpp>
#include <twink/math/error.hpp>
#include <twink/math/interpolation.hpp>
#include <twink/math/time.hpp>

namespace twink {

// Pure, immutable, allocation-free two-endpoint Animation Definition.
// Contains no clock, target reads/writes, callbacks, manager, or playback state.
//
// Sampling contract:
// - Nonzero duration: holds exact `from` for local_time <= 0 and exact `to` for
//   local_time >= duration; evaluates double-precision eased progress in (0, duration)
//   and passes unclamped eased progress (including intentional overshoot) to Policy.
// - Zero duration: returns exact `from` for local_time < 0 and exact `to` for
//   local_time >= 0.
template <typename T, typename Policy = LinearInterpolation>
class Tween {
public:
    using value_type = T;
    using policy_type = Policy;

    static Result<Tween> create(T from,
                                T to,
                                Duration duration,
                                Easing easing = Easing{},
                                Policy policy = Policy{}) noexcept(
        std::is_nothrow_move_constructible_v<T> && std::is_nothrow_move_constructible_v<Policy>) {
        if (!easing.valid()) {
            return Result<Tween>::err(ErrorCode::InvalidArgument, "Tween easing must be valid.");
        }
        const auto valid = detail::validate_policy_endpoints(policy, from, to);
        if (!valid) {
            return Result<Tween>::err(valid.error());
        }
        return Result<Tween>::ok(
            Tween(std::move(from), std::move(to), duration, easing, std::move(policy)));
    }

    static Result<Tween> create(T from,
                                T to,
                                Time duration,
                                Easing easing = Easing{},
                                Policy policy = Policy{}) noexcept(
        std::is_nothrow_move_constructible_v<T> && std::is_nothrow_move_constructible_v<Policy>) {
        const auto checked_dur = Duration::from_nanoseconds(duration.nanoseconds());
        if (!checked_dur) {
            return Result<Tween>::err(checked_dur.error());
        }
        return create(std::move(from), std::move(to), checked_dur.value(), easing, std::move(policy));
    }

    template <typename Rep, typename Period>
    static Result<Tween> create(T from,
                                T to,
                                std::chrono::duration<Rep, Period> duration,
                                Easing easing = Easing{},
                                Policy policy = Policy{}) noexcept(
        std::is_nothrow_move_constructible_v<T> && std::is_nothrow_move_constructible_v<Policy>) {
        const auto checked_dur = Duration::from_chrono(duration);
        if (!checked_dur) {
            return Result<Tween>::err(checked_dur.error());
        }
        return create(std::move(from), std::move(to), checked_dur.value(), easing, std::move(policy));
    }

    constexpr Duration duration() const noexcept { return duration_; }
    const T& from() const noexcept { return from_; }
    const T& to() const noexcept { return to_; }
    const Easing& easing() const noexcept { return easing_; }
    const Policy& policy() const noexcept { return policy_; }

    // Raw uneased Normalized Progress in [0.0, 1.0].
    double normalized_progress(Time local_time) const noexcept {
        if (duration_.nanoseconds() == 0) {
            return (local_time < Time::zero()) ? 0.0 : 1.0;
        }
        if (local_time <= Time::zero()) {
            return 0.0;
        }
        if (local_time >= duration_.as_time()) {
            return 1.0;
        }
        return static_cast<double>(local_time.nanoseconds()) /
               static_cast<double>(duration_.nanoseconds());
    }

    // Pure arbitrary-time sampling; safe for out-of-order and concurrent calls
    // when Policy is thread-safe. Endpoint and built-in discrete boundary decisions
    // use exact canonical integer timestamps rather than floating-point progress.
    Sample<T> sample(Time local_time) const noexcept {
        if (duration_.nanoseconds() == 0) {
            return (local_time < Time::zero()) ? Sample<T>::present(from_) : Sample<T>::present(to_);
        }

        if (local_time <= Time::zero()) {
            return Sample<T>::present(from_);
        }
        if (local_time >= duration_.as_time()) {
            return Sample<T>::present(to_);
        }

        // Strictly interior: 0 < local_time < duration in canonical nanoseconds.
        if constexpr (std::is_same_v<std::decay_t<Policy>, DiscreteInterpolation>) {
            if (policy_.mode == DiscreteMode::LeftContinuous) {
                return Sample<T>::present(to_);
            }
            return Sample<T>::present(from_);
        } else {
            const double progress = static_cast<double>(local_time.nanoseconds()) /
                                    static_cast<double>(duration_.nanoseconds());
            const double eased_t = easing_.evaluate(progress);
            if (!std::isfinite(eased_t)) {
                return Sample<T>::failure(ErrorCode::NonFiniteValue,
                                          "Tween easing produced a non-finite progress value.");
            }
            const auto interpolated = detail::invoke_policy_interpolate(policy_, from_, to_, eased_t);
            if (!interpolated) {
                return Sample<T>::failure(interpolated.error());
            }
            return Sample<T>::present(std::move(interpolated.value()));
        }
    }

private:
    Tween(T from, T to, Duration duration, Easing easing, Policy policy) noexcept(
        std::is_nothrow_move_constructible_v<T> && std::is_nothrow_move_constructible_v<Policy>)
        : from_(std::move(from)),
          to_(std::move(to)),
          duration_(duration),
          easing_(easing),
          policy_(std::move(policy)) {}

    T from_;
    T to_;
    Duration duration_ = Duration::zero();
    Easing easing_{};
    Policy policy_{};
};

} // namespace twink
