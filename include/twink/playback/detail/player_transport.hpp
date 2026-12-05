// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#pragma once

#include <array>

#include <twink/playback/event.hpp>

namespace twink {

enum class PlayerState { Idle, Playing, Paused, Completed, Cancelled };

namespace detail {

struct PlayerUpdate {
    std::array<Event, 2> events{};
    std::size_t count = 0;
    bool evaluate = false;
};

// A Player proposes transport changes on a copy, then commits them together
// with its evaluated sample and Event Batch.
class PlayerTransport {
public:
    explicit PlayerTransport(evaluation::OncePlayback policy) noexcept;

    PlayerState state() const noexcept { return state_; }
    FixedRate rate() const noexcept { return rate_; }
    const evaluation::MappedTime& position() const noexcept { return position_; }

    Result<PlayerUpdate> set_rate(double rate) noexcept;
    Result<PlayerUpdate> play() noexcept;
    Result<PlayerUpdate> restart() noexcept;
    Result<PlayerUpdate> cancel() noexcept;
    Result<PlayerUpdate> finish() noexcept;
    Result<PlayerUpdate> pause() noexcept;
    Result<PlayerUpdate> resume() noexcept;
    Result<PlayerUpdate> seek(Time local_time) noexcept;
    Result<PlayerUpdate> advance(Time delta) noexcept;

private:
    bool has_traversal() const noexcept {
        return state_ == PlayerState::Playing || state_ == PlayerState::Paused;
    }

    Result<PlayerUpdate> change_state(PlayerState from, PlayerState to, EventKind event) noexcept;
    void map_position(bool settle) noexcept;
    void settle() noexcept;

    evaluation::OncePlayback policy_;
    ScaledCoordinate coordinate_{};
    evaluation::Direction orientation_ = evaluation::Direction::Forward;
    evaluation::MappedTime position_{};
    FixedRate rate_ = FixedRate::one();
    PlayerState state_ = PlayerState::Idle;
};

} // namespace detail
} // namespace twink
