// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#include <twink/playback/detail/player_transport.hpp>
#include <twink/evaluation/detail/playback_schedule.hpp>

#include <algorithm>

namespace twink::detail {

using evaluation::Direction;
using evaluation::PlaybackPhase;
using evaluation::detail::PlaybackSchedule;

namespace {
PlayerUpdate lifecycle(Event event, bool evaluate = false) noexcept {
    PlayerUpdate update;
    update.events[0] = event;
    update.count = 1;
    update.evaluate = evaluate;
    return update;
}
bool valid_seek_mode(SeekMode mode) noexcept {
    return mode == SeekMode::Silent || mode == SeekMode::Traverse;
}
} // namespace

PlayerTransport::PlayerTransport(evaluation::PlaybackPolicy policy) noexcept : policy_(policy) {
    // Policy validated at construction.
    (void)map_position(false);
}

Result<void> PlayerTransport::map_position(bool settle) noexcept {
    const auto mapped = evaluation::map_playback(policy_, coordinate_, orientation_, travel_);
    if (!mapped) return Result<void>::err(mapped.error());
    position_ = mapped.value();
    if (!settle && position_.phase == PlaybackPhase::Completed) position_.phase = PlaybackPhase::Active;
    return Result<void>::ok();
}

Result<PlayerUpdate> PlayerTransport::set_rate(double rate) noexcept {
    const auto checked = FixedRate::from_double(rate);
    if (!checked) return Result<PlayerUpdate>::err(checked.error());
    rate_ = checked.value();
    if (rate_.is_zero() || !has_traversal()) return Result<PlayerUpdate>::ok({});
    const auto direction = rate_.is_negative() ? Direction::Reverse : Direction::Forward;
    if (direction == travel_) return Result<PlayerUpdate>::ok({});
    // At a ping-pong turn the physical rate can reverse while the next
    // local motion retains its sign. Derive direction from the canonical
    // mapping, but never relocate or resample on a rate change.
    const auto mapped = evaluation::map_playback(policy_, coordinate_, orientation_, direction);
    if (!mapped) return Result<PlayerUpdate>::err(mapped.error());
    travel_ = direction;
    position_.direction = mapped.value().direction;
    return Result<PlayerUpdate>::ok(lifecycle({EventKind::Reversed, position_}));
}

Result<PlayerUpdate> PlayerTransport::set_policy(evaluation::PlaybackPolicy policy) noexcept {
    if (has_traversal())
        return Result<PlayerUpdate>::err(ErrorCode::InvalidArgument, "Cancel or complete playback before changing its policy.");
    const auto checked = policy.validate();
    if (!checked) return Result<PlayerUpdate>::err(checked.error());
    const auto local = std::clamp(position_.local_time, policy.start, policy.end);
    policy_ = policy;
    orientation_ = travel_ = rate_.is_negative() ? Direction::Reverse : Direction::Forward;
    return seek(local, 0, SeekMode::Silent);
}

Result<PlayerUpdate> PlayerTransport::play() noexcept {
    if (has_traversal()) return Result<PlayerUpdate>::ok({});
    return restart();
}

Result<PlayerUpdate> PlayerTransport::restart() noexcept {
    orientation_ = travel_ = rate_.is_negative() ? Direction::Reverse : Direction::Forward;
    coordinate_ = {};
    state_ = PlayerState::Playing;
    const auto mapped = map_position(false);
    if (!mapped) return Result<PlayerUpdate>::err(mapped.error());
    auto started = position_;
    if (policy_.initial_delay == Duration::zero()) {
        const auto s = PlaybackSchedule::create(policy_).value();
        started = s.position(0, 0, orientation_, true);
    }
    auto update = lifecycle({EventKind::Started, started}, true);
    update.events_first = true;
    if (policy_.initial_delay == Duration::zero())
        update.traversal = evaluation::TraversalQuery{coordinate_, coordinate_, orientation_, true};
    return Result<PlayerUpdate>::ok(update);
}

Result<PlayerUpdate> PlayerTransport::cancel() noexcept {
    if (!has_traversal()) return Result<PlayerUpdate>::ok({});
    state_ = PlayerState::Cancelled;
    return Result<PlayerUpdate>::ok(lifecycle({EventKind::Cancelled, position_}));
}

Result<PlayerUpdate> PlayerTransport::finish(FinishMode mode, std::optional<std::uint64_t> terminal) noexcept {
    if (mode != FinishMode::SkipMarkers && mode != FinishMode::TraverseMarkers)
        return Result<PlayerUpdate>::err(ErrorCode::InvalidArgument, "Invalid finish mode.");
    if (!has_traversal()) return Result<PlayerUpdate>::ok({});
    const auto s = PlaybackSchedule::create(policy_).value();
    if (s.infinite() && !terminal)
        return Result<PlayerUpdate>::err(ErrorCode::InvalidArgument, "Infinite playback requires an explicit terminal iteration.");
    const bool advancing = travel_ == orientation_;
    const auto iteration = terminal.value_or(advancing ? s.last : 0);
    if (!s.iteration_exists(iteration))
        return Result<PlayerUpdate>::err(ErrorCode::InvalidArgument, "Terminal iteration outside playback policy.");
    const auto offset = advancing ? s.length : std::uint64_t{0};
    const auto target = s.position(iteration, offset, orientation_, advancing, PlaybackPhase::Completed);
    const auto at = evaluation::coordinate_at(policy_, target.local_time, iteration, orientation_);
    if (!at) return Result<PlayerUpdate>::err(at.error());
    const auto previous = coordinate_;
    const auto previous_iteration = position_.iteration;
    // Natural reverse settlement includes the initial delay back to origin.
    const auto destination = !terminal && !advancing ? ScaledCoordinate{} : at.value();
    const auto from = s.clamp(previous, orientation_);
    const auto to = s.clamp(destination, orientation_);
    const bool before = to < from || (to == from && iteration < previous_iteration);
    const bool after = from < to || (from == to && previous_iteration < iteration);
    if ((advancing && before) || (!advancing && after))
        return Result<PlayerUpdate>::err(ErrorCode::InvalidArgument, "Terminal position is behind the current traversal.");
    coordinate_ = destination;
    position_ = target;
    state_ = PlayerState::Completed;
    auto update = lifecycle({EventKind::Completed, position_, CompletionReason::Forced}, true);
    if (mode == FinishMode::TraverseMarkers) {
        update.traversal = evaluation::TraversalQuery{previous, coordinate_, orientation_};
        update.sides = evaluation::detail::TraversalSides{previous_iteration, iteration};
    }
    return Result<PlayerUpdate>::ok(update);
}

Result<PlayerUpdate> PlayerTransport::change_state(PlayerState from, PlayerState to, EventKind event) noexcept {
    if (state_ != from) return Result<PlayerUpdate>::ok({});
    state_ = to;
    return Result<PlayerUpdate>::ok(lifecycle({event, position_}));
}

Result<PlayerUpdate> PlayerTransport::pause() noexcept {
    return change_state(PlayerState::Playing, PlayerState::Paused, EventKind::Paused);
}

Result<PlayerUpdate> PlayerTransport::resume() noexcept {
    return change_state(PlayerState::Paused, PlayerState::Playing, EventKind::Resumed);
}

PlayerUpdate PlayerTransport::seek_update(ScaledCoordinate previous, std::uint64_t previous_iteration,
                                          SeekMode mode) noexcept {
    if (!has_traversal()) state_ = PlayerState::Idle;
    PlayerUpdate update;
    update.evaluate = true;
    if (mode == SeekMode::Traverse) {
        update.traversal = evaluation::TraversalQuery{previous, coordinate_, orientation_};
        update.sides = evaluation::detail::TraversalSides{previous_iteration, position_.iteration};
    }
    return update;
}

Result<PlayerUpdate> PlayerTransport::seek(Time local_time, std::uint64_t iteration, SeekMode mode) noexcept {
    if (!valid_seek_mode(mode))
        return Result<PlayerUpdate>::err(ErrorCode::InvalidArgument, "Invalid seek mode.");
    const auto at = evaluation::coordinate_at(policy_, local_time, iteration, orientation_);
    if (!at) return Result<PlayerUpdate>::err(at.error());
    const auto previous = coordinate_;
    const auto previous_iteration = position_.iteration;
    coordinate_ = at.value();
    const auto s = PlaybackSchedule::create(policy_).value();
    position_ = s.position(iteration, s.offset(local_time, iteration, orientation_),
                           orientation_, travel_ == orientation_);
    return Result<PlayerUpdate>::ok(seek_update(previous, previous_iteration, mode));
}

Result<PlayerUpdate> PlayerTransport::seek_transport(ScaledCoordinate coordinate, SeekMode mode) noexcept {
    if (!valid_seek_mode(mode))
        return Result<PlayerUpdate>::err(ErrorCode::InvalidArgument, "Invalid seek mode.");
    const auto s = PlaybackSchedule::create(policy_).value();
    if (s.below_origin(coordinate, orientation_) || s.beyond_limit(coordinate, orientation_))
        return Result<PlayerUpdate>::err(ErrorCode::InvalidArgument, "Seek coordinate outside playback policy.");
    const auto previous = coordinate_;
    const auto previous_iteration = position_.iteration;
    // Transport seek selects a canonical whole coordinate and resets carry.
    // Its public argument is a whole signed Time (fraction is always zero).
    coordinate_ = coordinate;
    const auto mapped = map_position(false);
    if (!mapped) return Result<PlayerUpdate>::err(mapped.error());
    return Result<PlayerUpdate>::ok(seek_update(previous, previous_iteration, mode));
}

Result<PlayerUpdate> PlayerTransport::advance(Time delta) noexcept {
    if (delta < Time::zero())
        return Result<PlayerUpdate>::err(ErrorCode::NegativeDelta, "Advance delta must be nonnegative.");
    if (state_ != PlayerState::Playing) return Result<PlayerUpdate>::ok({});
    const auto previous = coordinate_;
    const auto previous_iteration = position_.iteration;
    if (delta > Time::zero() && !rate_.is_zero()) {
        const auto scaled = advance_coordinate(coordinate_, delta, rate_);
        if (!scaled) return Result<PlayerUpdate>::err(scaled.error());
        const auto mapped = map_position(true);
        if (!mapped) return Result<PlayerUpdate>::err(mapped.error());
    } else if (policy_.start == policy_.end && position_.phase != PlaybackPhase::Delayed) {
        const auto mapped = evaluation::map_playback(policy_, coordinate_, orientation_, travel_);
        if (!mapped) return Result<PlayerUpdate>::err(mapped.error());
        // A stationary instant settles if it is at a terminal boundary.
        // Other stationary repeat activations retain their selected leg.
        if (mapped.value().phase == PlaybackPhase::Completed) position_ = mapped.value();
    }
    if (position_.phase == PlaybackPhase::Completed) {
        const auto s = PlaybackSchedule::create(policy_).value();
        coordinate_ = s.coordinate(travel_ == orientation_ ? s.limit : 0, orientation_);
        state_ = PlayerState::Completed;
    }
    auto update = lifecycle({EventKind::Updated, position_}, true);
    if (state_ == PlayerState::Completed) {
        update.events[1] = {EventKind::Completed, position_, CompletionReason::Natural};
        update.count = 2;
    }
    if (previous != coordinate_) {
        update.traversal = evaluation::TraversalQuery{previous, coordinate_, orientation_};
        update.sides = evaluation::detail::TraversalSides{previous_iteration, position_.iteration};
    }
    return Result<PlayerUpdate>::ok(update);
}

} // namespace twink::detail
