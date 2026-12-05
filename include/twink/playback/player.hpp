// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#pragma once

#include <algorithm>
#include <optional>
#include <utility>

#include <twink/evaluation/definition.hpp>
#include <twink/playback/detail/player_transport.hpp>

namespace twink {
namespace detail {

template <typename Definition>
class PlayerSamples;

template <typename T>
class PlayerSamples<TypedDefinition<T>> {
public:
    static Result<PlayerSamples> prepare(TypedDefinition<T> definition) noexcept {
        return Result<PlayerSamples>::ok(PlayerSamples(std::move(definition)));
    }

    const TypedDefinition<T>& definition() const noexcept { return definition_; }
    const Sample<T>& current() const noexcept { return *current_; }

    Result<void> evaluate(Time time) noexcept {
        auto sample = definition_.sample(time);
        if (sample.is_error()) {
            return Result<void>::err(sample.error());
        }
        current_.emplace(std::move(sample));
        return Result<void>::ok();
    }

private:
    explicit PlayerSamples(TypedDefinition<T> definition) noexcept : definition_(std::move(definition)) {
        current_.emplace(Sample<T>::failure(ErrorCode::NoValidSample, "Player has no current sample."));
    }

    TypedDefinition<T> definition_;
    std::optional<Sample<T>> current_;
};

template <>
class PlayerSamples<HeterogeneousDefinition> {
public:
    static Result<PlayerSamples> prepare(HeterogeneousDefinition definition) {
        auto current = EvaluationBuffer::create(definition.output_layout());
        if (!current) {
            return Result<PlayerSamples>::err(current.error());
        }
        auto scratch = EvaluationBuffer::create(definition.output_layout());
        if (!scratch) {
            return Result<PlayerSamples>::err(scratch.error());
        }
        return Result<PlayerSamples>::ok(
            PlayerSamples(std::move(definition), std::move(current).value(), std::move(scratch).value()));
    }

    const HeterogeneousDefinition& definition() const noexcept { return definition_; }
    const EvaluationBuffer& current() const noexcept { return current_; }

    Result<void> evaluate(Time time) noexcept {
        const auto result = definition_.evaluate(time, scratch_);
        if (result) {
            std::swap(current_, scratch_);
            scratch_.clear();
        }
        return result;
    }

private:
    PlayerSamples(HeterogeneousDefinition definition, EvaluationBuffer current, EvaluationBuffer scratch) noexcept
        : definition_(std::move(definition)), current_(std::move(current)), scratch_(std::move(scratch)) {}

    HeterogeneousDefinition definition_;
    EvaluationBuffer current_;
    EvaluationBuffer scratch_;
};

} // namespace detail

// Independent once playback over a retained immutable Animation Definition.
// Pure arbitrary-time queries remain available through definition().
template <typename Definition>
class Player {
public:
    static Result<Player> create(Definition definition, Duration initial_delay = Duration::zero()) {
        if (!definition.valid()) {
            return Result<Player>::err(ErrorCode::InvalidDefinition, "Player requires a valid definition.");
        }
        const evaluation::OncePlayback policy{definition.duration(), initial_delay};
        const auto span = policy.span();
        if (!span) {
            return Result<Player>::err(span.error());
        }
        auto samples = detail::PlayerSamples<Definition>::prepare(std::move(definition));
        if (!samples) {
            return Result<Player>::err(samples.error());
        }
        return Result<Player>::ok(Player(std::move(samples).value(), policy));
    }

    PlayerState state() const noexcept { return transport_.state(); }
    FixedRate rate() const noexcept { return transport_.rate(); }
    const evaluation::MappedTime& position() const noexcept { return transport_.position(); }
    const Definition& definition() const noexcept { return samples_.definition(); }

    // Typed Players expose a Sample<T> and heterogeneous Players expose an
    // EvaluationBuffer. Value references last until a sample is replaced or
    // the Player is destroyed.
    const auto& current_sample() const noexcept { return samples_.current(); }

    // A direction change during a traversal requires room for Reversed.
    EventBatch set_rate(double rate, EventBuffer output = {}) noexcept {
        return apply(output, [rate](auto& next) { return next.set_rate(rate); });
    }

    // Play starts an idle or terminal Player. Restart starts a new traversal
    // even when playing or paused. Both select the orientation from the rate.
    EventBatch play(EventBuffer output) noexcept {
        return apply(output, [](auto& next) { return next.play(); });
    }

    EventBatch restart(EventBuffer output) noexcept {
        return apply(output, [](auto& next) { return next.restart(); });
    }

    EventBatch cancel(EventBuffer output) noexcept {
        return apply(output, [](auto& next) { return next.cancel(); });
    }

    // Settles a playing or paused traversal at the endpoint in its current direction.
    EventBatch finish(EventBuffer output) noexcept {
        return apply(output, [](auto& next) { return next.finish(); });
    }

    EventBatch pause(EventBuffer output) noexcept {
        return apply(output, [](auto& next) { return next.pause(); });
    }

    EventBatch resume(EventBuffer output) noexcept {
        return apply(output, [](auto& next) { return next.resume(); });
    }

    // Silently relocates the playhead and clears fractional carry on success.
    // Playing and paused traversals retain their state. Idle, completed and
    // cancelled Players become idle previews. The mapped phase is Active
    // at the sought time, including endpoints. Play or Restart from idle
    // starts a new traversal using the configured rate.
    // An invalid time or failed sample preserves the committed state.
    EventBatch seek(Time local_time) noexcept {
        return apply({}, [local_time](auto& next) { return next.seek(local_time); });
    }

    EventBatch advance(Time delta, EventBuffer output) noexcept {
        return apply(output, [delta](auto& next) { return next.advance(delta); });
    }

private:
    Player(detail::PlayerSamples<Definition> samples, evaluation::OncePlayback policy)
        : samples_(std::move(samples)), transport_(policy) {}

    template <typename Operation>
    EventBatch apply(EventBuffer output, Operation operation) noexcept {
        if (!definition().valid()) {
            return EventBatch(0, {ErrorCode::InvalidDefinition, "Player requires a valid definition."});
        }
        if (output.capacity != 0 && output.data == nullptr) {
            return EventBatch(0, {ErrorCode::InvalidArgument, "Event storage must hold the supplied capacity."});
        }
        auto next = transport_;
        const auto result = operation(next);
        if (!result) {
            return EventBatch(0, result.error());
        }
        const auto& update = result.value();
        if (update.count > output.capacity) {
            return EventBatch(update.count, {ErrorCode::EventCapacityExceeded, "Event storage is too small."});
        }
        if (update.evaluate) {
            const auto evaluated = samples_.evaluate(next.position().local_time);
            if (!evaluated) {
                return EventBatch(0, evaluated.error());
            }
        }
        transport_ = next;
        if (update.count != 0) {
            std::copy_n(update.events.begin(), update.count, output.data);
        }
        return EventBatch(update.count);
    }

    detail::PlayerSamples<Definition> samples_;
    detail::PlayerTransport transport_;
};

} // namespace twink
