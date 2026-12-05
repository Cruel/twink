// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <utility>

#include <twink/evaluation/tween.hpp>

namespace twink {

enum class ValueTweenStatus : std::uint8_t { Idle, Active, Completed, Cancelled };

// A local transition controller over a pure Tween definition. Use Tween::sample
// for arbitrary local-time queries on an independent definition.
// T must support nonthrowing copies, moves and assignments, and policy operations
// must be nonthrowing. Borrowed data inside a policy must outlive its retained use.
template <typename T, typename Policy = LinearInterpolation>
class ValueTween {
public:
    using definition_type = Tween<T, Policy>;

    // The supplied policy validates values written by create and snap.
    // Each transition owns its own interpolation policy.
    static Result<ValueTween> create(T initial, Policy value_policy = Policy{}) noexcept {
        const auto valid = detail::validate_policy_value(value_policy, initial);
        if (!valid) {
            return Result<ValueTween>::err(valid.error());
        }
        return Result<ValueTween>::ok(ValueTween(std::move(initial), std::move(value_policy)));
    }

    const T& value() const noexcept { return value_; }
    ValueTweenStatus status() const noexcept { return status_; }
    bool active() const noexcept { return status_ == ValueTweenStatus::Active; }
    bool completed() const noexcept { return status_ == ValueTweenStatus::Completed; }

    // Raw normalized elapsed time. An idle or zero-duration tween is settled at 1.
    double progress() const noexcept {
        return transition_ ? transition_->normalized_progress(elapsed_) : 1.0;
    }

    // Takes ownership of the validated definition, including its interpolation policy.
    void start(definition_type transition) noexcept {
        transition_.emplace(std::move(transition));
        begin_transition();
    }

    // Uses the currently committed value as the source of a new transition.
    // The duration accepts the same canonical and chrono inputs as Tween::create.
    template <typename DurationInput>
    Result<void> retarget(T to,
                          DurationInput duration,
                          Easing easing = Easing{},
                          Policy policy = Policy{}) noexcept {
        auto transition = definition_type::create(value_, std::move(to), duration, easing, std::move(policy));
        if (!transition) {
            return Result<void>::err(transition.error());
        }
        start(std::move(transition).value());
        return Result<void>::ok();
    }

    // Adds a nonnegative canonical delta with an overflow check before clamping
    // to the endpoint. Conversion, arithmetic and sampling errors preserve state.
    Result<void> update(Duration delta) noexcept {
        if (!active() || delta == Duration::zero()) {
            return Result<void>::ok();
        }

        const auto next = checked_add(elapsed_, delta);
        if (!next) {
            return Result<void>::err(next.error());
        }
        const auto end = transition_->duration().as_time();
        const auto local_time = next.value() < end ? next.value() : end;
        auto sample = transition_->sample(local_time);
        if (sample.is_error()) {
            return Result<void>::err(sample.error());
        }

        value_ = std::move(sample).value();
        elapsed_ = local_time;
        if (elapsed_ == end) {
            status_ = ValueTweenStatus::Completed;
        }
        return Result<void>::ok();
    }

    Result<void> update(Time delta) noexcept {
        return update_checked_delta(Duration::from_nanoseconds(delta.nanoseconds()));
    }

    template <typename Rep, typename Period>
    Result<void> update(std::chrono::duration<Rep, Period> delta) noexcept {
        return update_checked_delta(Duration::from_chrono(delta));
    }

    void cancel() noexcept {
        if (active()) {
            status_ = ValueTweenStatus::Cancelled;
        }
    }

    // Starts the retained definition from time zero, including after cancellation
    // or completion. An idle controller has no definition to restart.
    Result<void> restart() noexcept {
        if (!transition_) {
            return Result<void>::err(ErrorCode::InvalidDefinition, "Value Tween has no transition to restart.");
        }
        begin_transition();
        return Result<void>::ok();
    }

    // Sets an exact value and discards the retained definition on success.
    Result<void> snap(T value) noexcept {
        const auto valid = detail::validate_policy_value(value_policy_, value);
        if (!valid) {
            return valid;
        }
        value_ = std::move(value);
        transition_.reset();
        elapsed_ = Time::zero();
        status_ = ValueTweenStatus::Idle;
        return Result<void>::ok();
    }

private:
    ValueTween(T initial, Policy value_policy) noexcept
        : value_(std::move(initial)), value_policy_(std::move(value_policy)) {}

    Result<void> update_checked_delta(const Result<Duration>& delta) noexcept {
        if (delta) {
            return update(delta.value());
        }
        if (delta.error() == ErrorCode::NegativeDuration) {
            return Result<void>::err(ErrorCode::NegativeDelta, "Value Tween delta must be nonnegative.");
        }
        return Result<void>::err(delta.error());
    }

    void begin_transition() noexcept {
        elapsed_ = Time::zero();
        if (transition_->duration() == Duration::zero()) {
            value_ = transition_->to();
            status_ = ValueTweenStatus::Completed;
        } else {
            value_ = transition_->from();
            status_ = ValueTweenStatus::Active;
        }
    }

    T value_;
    Policy value_policy_;
    std::optional<definition_type> transition_;
    Time elapsed_ = Time::zero();
    ValueTweenStatus status_ = ValueTweenStatus::Idle;
};

} // namespace twink
