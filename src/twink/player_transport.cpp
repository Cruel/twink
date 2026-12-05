// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#include <twink/playback/detail/player_transport.hpp>

namespace twink::detail {

using evaluation::Direction;
using evaluation::PlaybackPhase;

PlayerTransport::PlayerTransport(evaluation::OncePlayback policy) noexcept : policy_(policy) {
    map_position(false);
}

void PlayerTransport::map_position(bool settle) noexcept {
    // The policy span was checked at Player creation.
    position_ = evaluation::map_once(policy_, coordinate_, orientation_, position_.direction).value();
    if (!settle && position_.phase == PlaybackPhase::Completed) {
        position_.phase = PlaybackPhase::Active;
    }
}

Result<PlayerUpdate> PlayerTransport::set_rate(double rate) noexcept {
    const auto checked = FixedRate::from_double(rate);
    if (!checked) {
        return Result<PlayerUpdate>::err(checked.error());
    }
    rate_ = checked.value();
    if (rate_.is_zero() || !has_traversal()) {
        return Result<PlayerUpdate>::ok({});
    }
    const auto direction = rate_.is_negative() ? Direction::Reverse : Direction::Forward;
    if (direction == position_.direction) {
        return Result<PlayerUpdate>::ok({});
    }
    position_.direction = direction;
    return Result<PlayerUpdate>::ok({{Event{EventKind::Reversed, position_}}, 1, false});
}

Result<PlayerUpdate> PlayerTransport::play() noexcept {
    if (has_traversal()) {
        return Result<PlayerUpdate>::ok({});
    }
    return restart();
}

Result<PlayerUpdate> PlayerTransport::restart() noexcept {
    orientation_ = rate_.is_negative() ? Direction::Reverse : Direction::Forward;
    position_.direction = orientation_;
    coordinate_ = {};
    state_ = PlayerState::Playing;
    map_position(false);
    return Result<PlayerUpdate>::ok({{Event{EventKind::Started, position_}}, 1, true});
}

void PlayerTransport::settle() noexcept {
    const auto span = policy_.span().value().nanoseconds();
    const auto end = orientation_ == Direction::Forward ? span : -span;
    coordinate_ = {position_.direction == orientation_ ? Time::from_nanoseconds(end)
                                                       : Time::zero(), 0};
    map_position(true);
    state_ = PlayerState::Completed;
}

Result<PlayerUpdate> PlayerTransport::cancel() noexcept {
    if (!has_traversal()) {
        return Result<PlayerUpdate>::ok({});
    }
    state_ = PlayerState::Cancelled;
    return Result<PlayerUpdate>::ok({{Event{EventKind::Cancelled, position_}}, 1, false});
}

Result<PlayerUpdate> PlayerTransport::finish() noexcept {
    if (!has_traversal()) {
        return Result<PlayerUpdate>::ok({});
    }
    settle();
    return Result<PlayerUpdate>::ok({{Event{EventKind::Completed, position_, CompletionReason::Forced}}, 1, true});
}

Result<PlayerUpdate> PlayerTransport::change_state(PlayerState from, PlayerState to, EventKind event) noexcept {
    if (state_ != from) {
        return Result<PlayerUpdate>::ok({});
    }
    state_ = to;
    return Result<PlayerUpdate>::ok({{Event{event, position_}}, 1, false});
}

Result<PlayerUpdate> PlayerTransport::pause() noexcept {
    return change_state(PlayerState::Playing, PlayerState::Paused, EventKind::Paused);
}

Result<PlayerUpdate> PlayerTransport::resume() noexcept {
    return change_state(PlayerState::Paused, PlayerState::Playing, EventKind::Resumed);
}

Result<PlayerUpdate> PlayerTransport::seek(Time local_time) noexcept {
    if (local_time < Time::zero() || local_time > policy_.duration.as_time()) {
        return Result<PlayerUpdate>::err(ErrorCode::InvalidArgument, "Seek time is outside the definition.");
    }
    const auto local = local_time.nanoseconds();
    const auto scaled = orientation_ == Direction::Forward ? local + policy_.initial_delay.nanoseconds()
                                                            : local - policy_.span().value().nanoseconds();
    coordinate_ = {Time::from_nanoseconds(scaled), 0};
    if (!has_traversal()) {
        state_ = PlayerState::Idle;
    }
    map_position(false);
    return Result<PlayerUpdate>::ok({{}, 0, true});
}

Result<PlayerUpdate> PlayerTransport::advance(Time delta) noexcept {
    if (delta < Time::zero()) {
        return Result<PlayerUpdate>::err(ErrorCode::NegativeDelta, "Advance delta must be nonnegative.");
    }
    if (state_ != PlayerState::Playing) {
        return Result<PlayerUpdate>::ok({});
    }
    if (delta > Time::zero() && !rate_.is_zero()) {
        const auto scaled = advance_coordinate(coordinate_, delta, rate_);
        if (!scaled) {
            return Result<PlayerUpdate>::err(scaled.error());
        }
        map_position(true);
    }

    const bool activated_instant = policy_.duration == Duration::zero() &&
                                   position_.phase != PlaybackPhase::Delayed;
    if (position_.phase == PlaybackPhase::Completed || activated_instant) {
        settle();
        return Result<PlayerUpdate>::ok({{Event{EventKind::Updated, position_},
                                          Event{EventKind::Completed, position_, CompletionReason::Natural}},
                                         2, true});
    }
    return Result<PlayerUpdate>::ok({{Event{EventKind::Updated, position_}}, 1, true});
}

} // namespace twink::detail
