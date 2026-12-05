// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#pragma once

#include <array>
#include <limits>
#include <optional>

#include <twink/playback/event.hpp>
#include <twink/evaluation/detail/traversal.hpp>

namespace twink {

enum class PlayerState { Idle, Playing, Paused, Completed, Cancelled };
enum class SeekMode { Silent, Traverse };
enum class FinishMode { SkipMarkers, TraverseMarkers };

namespace detail {

struct PlayerUpdate {
    std::array<Event, 2> events{};
    std::size_t count = 0;
    bool evaluate = false;
    std::optional<evaluation::TraversalQuery> traversal;
    bool events_first = false;
    std::optional<evaluation::detail::TraversalSides> sides;
};

// A Player proposes transport changes on a copy, then commits them together
// with its evaluated sample and preflighted Event Batch.
class PlayerTransport {
public:
    explicit PlayerTransport(evaluation::PlaybackPolicy policy) noexcept;

    PlayerState state() const noexcept { return state_; }
    FixedRate rate() const noexcept { return rate_; }
    const evaluation::MappedTime& position() const noexcept { return position_; }
    evaluation::PlaybackPolicy policy() const noexcept { return policy_; }
    ScaledCoordinate coordinate() const noexcept { return coordinate_; }
    evaluation::Direction orientation() const noexcept { return orientation_; }
    evaluation::Direction travel_direction() const noexcept { return travel_; }

    Result<PlayerUpdate> set_rate(double rate) noexcept;
    Result<PlayerUpdate> set_policy(evaluation::PlaybackPolicy policy) noexcept;
    Result<PlayerUpdate> play() noexcept;
    Result<PlayerUpdate> restart() noexcept;
    Result<PlayerUpdate> cancel() noexcept;
    Result<PlayerUpdate> finish(FinishMode mode, std::optional<std::uint64_t> terminal) noexcept;
    Result<PlayerUpdate> pause() noexcept;
    Result<PlayerUpdate> resume() noexcept;
    Result<PlayerUpdate> seek(Time local_time, std::uint64_t iteration, SeekMode mode) noexcept;
    Result<PlayerUpdate> seek_transport(ScaledCoordinate coordinate, SeekMode mode) noexcept;
    Result<PlayerUpdate> advance(Time delta) noexcept;

private:
    bool has_traversal() const noexcept {
        return state_ == PlayerState::Playing || state_ == PlayerState::Paused;
    }
    Result<PlayerUpdate> change_state(PlayerState from, PlayerState to, EventKind event) noexcept;
    Result<void> map_position(bool settle) noexcept;
    PlayerUpdate seek_update(ScaledCoordinate previous, std::uint64_t previous_iteration, SeekMode mode) noexcept;

    evaluation::PlaybackPolicy policy_;
    ScaledCoordinate coordinate_{};
    evaluation::Direction orientation_ = evaluation::Direction::Forward;
    // Physical sign of the last nonzero configured rate, not the reflected
    // local direction of a ping-pong leg.
    evaluation::Direction travel_ = evaluation::Direction::Forward;
    evaluation::MappedTime position_{};
    FixedRate rate_ = FixedRate::one();
    PlayerState state_ = PlayerState::Idle;
};

} // namespace detail
} // namespace twink
