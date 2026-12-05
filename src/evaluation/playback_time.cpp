// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#include <twink/evaluation/detail/playback_schedule.hpp>

namespace twink::evaluation::detail {

Result<PlaybackSchedule> PlaybackSchedule::create(PlaybackPolicy policy) noexcept {
    if (policy.start < Time::zero() || policy.end < policy.start ||
        (policy.loop != LoopMode::Repeat && policy.loop != LoopMode::PingPong)) {
        return Result<PlaybackSchedule>::err(ErrorCode::InvalidArgument, "Invalid playback range or loop mode.");
    }
    PlaybackSchedule s{policy};
    s.length = static_cast<std::uint64_t>(policy.end.nanoseconds() - policy.start.nanoseconds());
    s.initial = static_cast<std::uint64_t>(policy.initial_delay.nanoseconds());
    s.period = s.length + static_cast<std::uint64_t>(policy.repeat_delay.nanoseconds());
    if (s.length == 0 && s.infinite())
        return Result<PlaybackSchedule>::err(ErrorCode::InvalidArgument, "Infinite instant playback is not supported.");
    if (s.length > max_coordinate - s.initial)
        return Result<PlaybackSchedule>::err(ErrorCode::TimeOverflow, "Playback span overflow.");
    if (s.infinite()) {
        s.limit = max_coordinate;
        s.last = (s.limit - s.initial) / s.period;
    } else {
        s.last = policy.iterations - 1;
        if (s.period && s.last > (max_coordinate - s.initial - s.length) / s.period)
            return Result<PlaybackSchedule>::err(ErrorCode::TimeOverflow, "Playback span overflow.");
        s.limit = s.initial + s.last * s.period + s.length;
    }
    return Result<PlaybackSchedule>::ok(s);
}

bool PlaybackSchedule::below_origin(ScaledCoordinate c, Direction orientation) const noexcept {
    return orientation == Direction::Forward ? c.whole < Time::zero()
        : c.whole > Time::zero() || (c.whole == Time::zero() && c.remainder != 0);
}

bool PlaybackSchedule::beyond_limit(ScaledCoordinate c, Direction orientation) const noexcept {
    const auto end = coordinate(limit, orientation).whole;
    return orientation == Direction::Forward
        ? c.whole > end || (c.whole == end && c.remainder != 0)
        : c.whole < end;
}

SchedulePoint PlaybackSchedule::clamp(ScaledCoordinate c, Direction orientation) const noexcept {
    if (below_origin(c, orientation)) return {};
    if (beyond_limit(c, orientation)) return {limit, 0};
    if (orientation == Direction::Forward)
        return {static_cast<std::uint64_t>(c.whole.nanoseconds()), c.remainder};
    // Negate the exact Euclidean fixed-point coordinate without signed overflow.
    auto magnitude = std::uint64_t{0} - static_cast<std::uint64_t>(c.whole.nanoseconds());
    if (c.remainder == 0) return {magnitude, 0};
    return {magnitude - 1, static_cast<std::uint32_t>(FixedRate::kUnit - c.remainder)};
}

MappedTime PlaybackSchedule::position(std::uint64_t iteration, std::uint64_t offset,
                                      Direction orientation, bool advancing, PlaybackPhase phase,
                                      std::uint32_t fraction) const noexcept {
    const auto base = base_direction(iteration, orientation);
    // The canonical local timestamp is floor(local), even on a reverse leg.
    const auto local = base == Direction::Forward
        ? policy.start.nanoseconds() + static_cast<std::int64_t>(offset)
        : policy.end.nanoseconds() - static_cast<std::int64_t>(offset) - (fraction != 0 ? 1 : 0);
    const double progress = length == 0 ? 1.0
        : static_cast<double>(local - policy.start.nanoseconds()) / static_cast<double>(length);
    return {Time::from_nanoseconds(local), iteration, advancing ? base : opposite(base), phase, progress};
}

} // namespace twink::evaluation::detail

namespace twink::evaluation {

Result<void> PlaybackPolicy::validate() const noexcept {
    const auto s = detail::PlaybackSchedule::create(*this);
    return s ? Result<void>::ok() : Result<void>::err(s.error());
}

Result<Duration> PlaybackPolicy::span() const noexcept {
    const auto s = detail::PlaybackSchedule::create(*this);
    if (!s) return Result<Duration>::err(s.error());
    if (s.value().infinite())
        return Result<Duration>::err(ErrorCode::InvalidArgument, "Infinite playback has no finite span.");
    return Duration::from_nanoseconds(static_cast<std::int64_t>(s.value().limit));
}

Result<MappedTime> map_playback(PlaybackPolicy policy, ScaledCoordinate coordinate,
                               Direction orientation, Direction direction) noexcept {
    using detail::PlaybackSchedule;
    if (!detail::valid_direction(orientation) || !detail::valid_direction(direction))
        return Result<MappedTime>::err(ErrorCode::InvalidArgument, "Invalid playback direction.");
    const auto checked = PlaybackSchedule::create(policy);
    if (!checked) return Result<MappedTime>::err(checked.error());
    const auto& s = checked.value();
    if (s.infinite() && s.beyond_limit(coordinate, orientation))
        return Result<MappedTime>::err(ErrorCode::TimeOverflow, "Infinite transport coordinate overflow.");
    const auto p = s.clamp(coordinate, orientation);
    const bool advancing = direction == orientation;
    const bool completed = advancing ? (!s.infinite() && p.whole == s.limit)
                                     : (p.whole == 0 && p.fraction == 0);
    if (p.whole < s.initial) {
        auto position = s.position(0, 0, orientation, advancing,
            completed ? PlaybackPhase::Completed : PlaybackPhase::Delayed);
        if (s.length == 0 && !completed) position.progress = 0.0;
        return Result<MappedTime>::ok(position);
    }
    const auto elapsed = p.whole - s.initial;
    auto iteration = s.period ? elapsed / s.period : s.last;
    auto offset = s.period ? elapsed % s.period : 0;
    auto fraction = p.fraction;
    bool entering_reverse_delay = false;
    if (iteration > s.last) {
        iteration = s.last;
        offset = s.length;
        fraction = 0;
    } else if (!advancing && iteration != 0 && s.period != 0 &&
               offset == 0 && fraction == 0 && (p.whole != s.limit || s.infinite())) {
        // Retracing wraps into the prior terminal hold at the next leg's
        // activation coordinate. At the finite natural end keep the final leg.
        --iteration;
        offset = s.length;
        entering_reverse_delay = s.period > s.length;
    }
    const bool delayed = entering_reverse_delay || offset > s.length ||
                         (offset == s.length && fraction != 0);
    if (delayed) {
        offset = s.length;
        fraction = 0;
    }
    return Result<MappedTime>::ok(s.position(iteration, offset, orientation, advancing,
        completed ? PlaybackPhase::Completed : delayed ? PlaybackPhase::Delayed : PlaybackPhase::Active, fraction));
}

Result<ScaledCoordinate> coordinate_at(PlaybackPolicy policy, Time local_time,
                                       std::uint64_t iteration, Direction orientation) noexcept {
    const auto checked = detail::PlaybackSchedule::create(policy);
    if (!checked) return Result<ScaledCoordinate>::err(checked.error());
    const auto& s = checked.value();
    if (!detail::valid_direction(orientation) || local_time < policy.start || local_time > policy.end ||
        !s.iteration_exists(iteration))
        return Result<ScaledCoordinate>::err(ErrorCode::InvalidArgument, "Position outside playback policy.");
    const auto start = s.initial + iteration * s.period;
    const auto offset = s.offset(local_time, iteration, orientation);
    if (offset > s.limit - start)
        return Result<ScaledCoordinate>::err(ErrorCode::TimeOverflow, "Playback position overflow.");
    return Result<ScaledCoordinate>::ok(s.coordinate(start + offset, orientation));
}

Result<MappedTime> map_once(OncePlayback policy, ScaledCoordinate coordinate,
                           Direction orientation, Direction direction) noexcept {
    return map_playback({Time::zero(), policy.duration.as_time(), policy.initial_delay},
                        coordinate, orientation, direction);
}

} // namespace twink::evaluation
