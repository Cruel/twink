// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>

#include <twink/evaluation/sample.hpp>
#include <twink/math/curve.hpp>
#include <twink/math/easing.hpp>
#include <twink/math/error.hpp>
#include <twink/math/interpolation.hpp>
#include <twink/math/time.hpp>

namespace twink {

enum class KeyframeSegment {
    Linear,
    Step,
    CubicHermite,
};

enum class KeyframeExtrapolation {
    Hold,
    NoContribution,
    Linear,
    Repeat,
    PingPong,
};

template <typename T>
struct Keyframe {
    Time time;
    T value;
    // Outgoing segment to the next key. Easing remaps continuous progress and is
    // retained as authored metadata on Step and final keys.
    KeyframeSegment segment = KeyframeSegment::Linear;
    Easing easing{};
    Tangent<T> incoming{};
    Tangent<T> outgoing{};
};

template <typename T, typename Policy = LinearInterpolation>
class KeyframeTrackBuilder;

// An immutable snapshot of an authored track. Copies share the prepared data.
// Value copies and policy operations must be nonthrowing. Policy (or code reached
// by an easing function) must be deterministic for deterministic sampling.
// An optional Result<void> Policy::validate(const T&) const noexcept checks
// every authored value. Pair validation is reserved for edges the policy
// interpolates. A validator can omit interpolate for Step-only tracks.
template <typename T, typename Policy = LinearInterpolation>
class KeyframeTrack {
public:
    using value_type = T;
    using policy_type = Policy;

    KeyframeTrack(const KeyframeTrack&) noexcept = default;
    KeyframeTrack& operator=(const KeyframeTrack&) noexcept = default;

    Duration duration() const noexcept { return data_->duration; }
    // The inspected keys share the prepared track's lifetime.
    const std::vector<Keyframe<T>>& keys() const noexcept { return data_->keys; }
    // Indexed by the left authored key. Null for noncubic or nonexistent edges.
    const HermiteSegment<T>* prepared_segment(std::size_t left_index) const noexcept {
        if (left_index >= data_->curves.size() || !data_->curves[left_index]) return nullptr;
        return &*data_->curves[left_index];
    }
    DiscreteMode discrete_mode() const noexcept { return data_->discrete_mode; }
    KeyframeExtrapolation pre_extrapolation() const noexcept { return data_->pre; }
    KeyframeExtrapolation post_extrapolation() const noexcept { return data_->post; }

    // Independent of sampling order. Concurrent reads require a thread-safe
    // value type and interpolation/easing policies.
    Sample<T> sample(Time local_time) const noexcept {
        if (local_time < keys().front().time) {
            return extrapolate(local_time, pre_extrapolation(), true);
        }
        if (local_time > keys().back().time) {
            return extrapolate(local_time, post_extrapolation(), false);
        }
        return sample_key_interval(local_time);
    }

private:
    friend class KeyframeTrackBuilder<T, Policy>;

    // local_time belongs to the closed key interval, including wrapped queries.
    Sample<T> sample_key_interval(Time local_time) const noexcept {
        if (local_time == keys().front().time) {
            return Sample<T>::present(keys().front().value);
        }
        if (local_time == keys().back().time) {
            return Sample<T>::present(keys().back().value);
        }

        const auto right = std::lower_bound(keys().begin(), keys().end(), local_time,
            [](const Keyframe<T>& key, Time time) { return key.time < time; });
        const auto& left = *(right - 1);
        if (right->time == local_time &&
            (left.segment != KeyframeSegment::Step || discrete_mode() == DiscreteMode::RightContinuous)) {
            return Sample<T>::present(right->value);
        }
        if (left.segment == KeyframeSegment::Step) {
            return Sample<T>::present(left.value);
        }
        const auto elapsed = local_time.nanoseconds() - left.time.nanoseconds();
        const auto span = right->time.nanoseconds() - left.time.nanoseconds();
        const double progress = static_cast<double>(elapsed) / static_cast<double>(span);
        const double eased = left.easing.evaluate(progress);
        if (!std::isfinite(eased)) {
            return Sample<T>::failure(ErrorCode::NonFiniteValue, "Keyframe easing produced non-finite progress.");
        }
        if (left.segment == KeyframeSegment::CubicHermite) {
            auto value = prepared_segment(static_cast<std::size_t>(right - keys().begin() - 1))->sample(eased);
            return value ? Sample<T>::present(std::move(value).value()) : Sample<T>::failure(value.error());
        }
        return interpolate(left, *right, eased);
    }

    Sample<T> interpolate(const Keyframe<T>& left, const Keyframe<T>& right, double progress) const noexcept {
        auto value = detail::invoke_policy_interpolate(data_->policy, left.value, right.value, progress);
        if (!value) {
            return Sample<T>::failure(value.error());
        }
        return Sample<T>::present(std::move(value).value());
    }

    static std::int64_t euclidean_mod(std::int64_t value, std::int64_t modulus) noexcept {
        const auto remainder = value % modulus;
        return remainder < 0 ? remainder + modulus : remainder;
    }

    Sample<T> extrapolate(Time time, KeyframeExtrapolation mode, bool before) const noexcept {
        if (mode == KeyframeExtrapolation::NoContribution) {
            return Sample<T>::absent();
        }
        if (mode == KeyframeExtrapolation::Hold || data_->span == 0) {
            return Sample<T>::present(before ? keys().front().value : keys().back().value);
        }
        if (mode == KeyframeExtrapolation::Linear) {
            const auto& left = before ? keys().front() : keys()[keys().size() - 2];
            const auto& right = before ? keys()[1] : keys().back();
            const auto elapsed = checked_sub(time, left.time);
            if (!elapsed) {
                return Sample<T>::failure(elapsed.error());
            }
            const auto span = right.time.nanoseconds() - left.time.nanoseconds();
            const double progress = static_cast<double>(elapsed.value().nanoseconds()) / static_cast<double>(span);
            return interpolate(left, right, progress);
        }

        const auto first = keys().front().time.nanoseconds();
        const auto span = data_->span;
        const auto period = mode == KeyframeExtrapolation::Repeat ? span : span * 2;
        // Reduce before subtracting so even Time::min() can wrap relative to a
        // positive origin. Both residues are in [0, period).
        const auto offset = euclidean_mod(euclidean_mod(time.nanoseconds(), period) -
                                          euclidean_mod(first, period), period);
        const auto position = offset <= span ? offset : period - offset;
        return sample_key_interval(Time::from_nanoseconds(first + position));
    }

    struct Data {
        std::vector<Keyframe<T>> keys;
        Duration duration;
        Policy policy;
        DiscreteMode discrete_mode;
        KeyframeExtrapolation pre;
        KeyframeExtrapolation post;
        std::int64_t span;
        std::vector<std::optional<HermiteSegment<T>>> curves;
    };

    explicit KeyframeTrack(std::shared_ptr<const Data> data) noexcept : data_(std::move(data)) {}

    std::shared_ptr<const Data> data_;
};

template <typename T, typename Policy>
class KeyframeTrackBuilder {
public:
    explicit KeyframeTrackBuilder(Policy policy = Policy{}) : policy_(std::move(policy)) {}

    // Edit the authored keys in place. build() validates their ordering and
    // copies the data and continuous policy into a new immutable snapshot.
    std::vector<Keyframe<T>>& keys() noexcept { return keys_; }
    const std::vector<Keyframe<T>>& keys() const noexcept { return keys_; }

    // Pass std::nullopt to use the last key's timestamp as the duration.
    void set_duration(std::optional<Duration> duration) noexcept { duration_ = duration; }

    // At an exact interior key reached by a Step, left continuity keeps the
    // preceding value until the following tick. First and final keys are exact.
    void set_discrete_mode(DiscreteMode mode) noexcept { discrete_mode_ = mode; }

    // Applied outside the first/final keys, regardless of authored duration.
    // Repeat wraps to [first, last); PingPong includes both turn endpoints.
    // Linear uses the first or last pair with raw progress and the builder's
    // continuous policy. Custom policies used here must support extrapolation.
    // A single key is constant for every mode except NoContribution.
    // PingPong requires twice the key span to fit in signed canonical time.
    void set_extrapolation(KeyframeExtrapolation pre, KeyframeExtrapolation post) noexcept {
        pre_ = pre;
        post_ = post;
    }

    Result<KeyframeTrack<T, Policy>> build() const {
        using Track = KeyframeTrack<T, Policy>;
        if (keys_.empty()) {
            return Result<Track>::err(ErrorCode::InvalidDefinition, "Keyframe Track requires a key.");
        }
        if (discrete_mode_ != DiscreteMode::RightContinuous && discrete_mode_ != DiscreteMode::LeftContinuous) {
            return Result<Track>::err(ErrorCode::InvalidArgument, "Invalid Keyframe Track step mode.");
        }
        if (!valid_extrapolation(pre_) || !valid_extrapolation(post_)) {
            return Result<Track>::err(ErrorCode::InvalidArgument, "Invalid Keyframe Track extrapolation.");
        }
        for (std::size_t index = 0; index < keys_.size(); ++index) {
            const auto& key = keys_[index];
            if (key.time < Time::zero() || (index != 0 && key.time <= keys_[index - 1].time)) {
                return Result<Track>::err(ErrorCode::InvalidArgument,
                                         "Key times must be nonnegative and strictly increasing.");
            }
            if (!key.easing.valid() ||
                (key.segment != KeyframeSegment::Linear && key.segment != KeyframeSegment::Step &&
                 key.segment != KeyframeSegment::CubicHermite)) {
                return Result<Track>::err(ErrorCode::InvalidArgument, "Invalid outgoing key segment or easing.");
            }
            const auto valid_value = detail::validate_policy_value(policy_, key.value);
            if (!valid_value) {
                return Result<Track>::err(valid_value.error());
            }
            if (!detail::valid_curve_value(key.value)) {
                return Result<Track>::err(ErrorCode::NonFiniteValue, "Curve coordinates must be finite.");
            }
            for (const auto* tangent : {&key.incoming, &key.outgoing}) {
                const auto valid = detail::validate_tangent(*tangent);
                if (!valid) return Result<Track>::err(valid.error());
            }
            if (index + 1 < keys_.size() && key.segment == KeyframeSegment::CubicHermite &&
                (!CurveTraits<T>::supported || std::is_same_v<Policy, DiscreteInterpolation>)) {
                return Result<Track>::err(ErrorCode::UnsupportedPolicy, "Cubic segment requires a curve-capable value and nondiscrete policy.");
            }
            if (index != 0 && uses_linear_pair(index)) {
                const auto valid = validate_linear_pair(keys_[index - 1], key);
                if (!valid) {
                    return Result<Track>::err(valid.error());
                }
            }
        }
        const auto natural_duration = Duration::from_nanoseconds(keys_.back().time.nanoseconds()).value();
        const Duration duration = duration_.value_or(natural_duration);
        if (duration < natural_duration) {
            return Result<Track>::err(ErrorCode::InvalidArgument, "Duration is shorter than the final key time.");
        }
        const auto span = keys_.back().time.nanoseconds() - keys_.front().time.nanoseconds();
        if ((pre_ == KeyframeExtrapolation::PingPong || post_ == KeyframeExtrapolation::PingPong) &&
            span > Time::max().nanoseconds() / 2) {
            return Result<Track>::err(ErrorCode::TimeOverflow, "Ping-pong period exceeds canonical time range.");
        }
        std::vector<std::optional<HermiteSegment<T>>> curves;
        for (std::size_t i = 0; i + 1 < keys_.size(); ++i) {
            if (keys_[i].segment != KeyframeSegment::CubicHermite) continue;
            if (curves.empty()) curves.resize(keys_.size() - 1);
            const auto curve = prepare_curve(i);
            if (!curve) return Result<Track>::err(curve.error());
            curves[i].emplace(curve.value());
        }
        return Result<Track>::ok(Track(std::make_shared<const typename Track::Data>(
            typename Track::Data{keys_, duration, policy_, discrete_mode_, pre_, post_, span, std::move(curves)})));
    }

private:
    long double seconds_between(std::size_t left, std::size_t right) const noexcept {
        return static_cast<long double>(keys_[right].time.nanoseconds() - keys_[left].time.nanoseconds()) / 1e9L;
    }

    Result<HermiteSegment<T>> prepare_curve(std::size_t left) const {
        const auto right = left + 1;
        const detail::CurveNeighbor<T> previous = left == 0 ? detail::CurveNeighbor<T>{} :
            detail::CurveNeighbor<T>{&keys_[left - 1].value, seconds_between(left - 1, left)};
        const detail::CurveNeighbor<T> next = right + 1 == keys_.size() ? detail::CurveNeighbor<T>{} :
            detail::CurveNeighbor<T>{&keys_[right + 1].value, seconds_between(right, right + 1)};
        return detail::prepare_hermite(keys_[left].value, keys_[right].value,
            keys_[left].outgoing, keys_[right].incoming, seconds_between(left, right), previous, next);
    }

    bool uses_linear_pair(std::size_t right) const noexcept {
        return keys_[right - 1].segment == KeyframeSegment::Linear ||
            (right == 1 && pre_ == KeyframeExtrapolation::Linear) ||
            (right == keys_.size() - 1 && post_ == KeyframeExtrapolation::Linear);
    }

    static bool valid_extrapolation(KeyframeExtrapolation mode) noexcept {
        switch (mode) {
        case KeyframeExtrapolation::Hold:
        case KeyframeExtrapolation::NoContribution:
        case KeyframeExtrapolation::Linear:
        case KeyframeExtrapolation::Repeat:
        case KeyframeExtrapolation::PingPong:
            return true;
        }
        return false;
    }

    Result<void> validate_linear_pair(const Keyframe<T>& from, const Keyframe<T>& to) const noexcept {
        if constexpr (std::is_same_v<Policy, DiscreteInterpolation>) {
            return Result<void>::err(ErrorCode::UnsupportedPolicy,
                                     "DiscreteInterpolation cannot act as a continuous segment policy.");
        }
        return detail::validate_policy_pair(policy_, from.value, to.value);
    }

    std::vector<Keyframe<T>> keys_;
    std::optional<Duration> duration_;
    Policy policy_;
    DiscreteMode discrete_mode_ = DiscreteMode::RightContinuous;
    KeyframeExtrapolation pre_ = KeyframeExtrapolation::Hold;
    KeyframeExtrapolation post_ = KeyframeExtrapolation::Hold;
};

} // namespace twink
