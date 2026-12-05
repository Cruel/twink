// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#pragma once

#include <algorithm>
#include <limits>
#include <optional>
#include <utility>

#include <twink/evaluation/definition.hpp>
#include <twink/evaluation/detail/traversal.hpp>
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
    const MarkerTrack& markers() const noexcept {
        static const MarkerTrack empty;
        return empty;
    }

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
    const MarkerTrack& markers() const noexcept { return definition_.marker_track(); }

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

// Independent playback over a retained immutable Animation Definition.
// Pure arbitrary-time queries remain available through definition().
template <typename Definition>
class Player {
public:
    static Result<Player> create(Definition definition, Duration initial_delay = Duration::zero()) {
        const auto end = definition.duration().as_time();
        return create(std::move(definition), evaluation::PlaybackPolicy{Time::zero(), end, initial_delay});
    }

    static Result<Player> create(Definition definition, evaluation::PlaybackPolicy policy) {
        if (!definition.valid()) {
            return Result<Player>::err(ErrorCode::InvalidDefinition, "Player requires a valid definition.");
        }
        if (policy.end > definition.duration().as_time()) {
            return Result<Player>::err(ErrorCode::InvalidArgument, "Playback range exceeds the definition.");
        }
        const auto validated = policy.validate();
        if (!validated) {
            return Result<Player>::err(validated.error());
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
    evaluation::PlaybackPolicy policy() const noexcept { return transport_.policy(); }
    ScaledCoordinate coordinate() const noexcept { return transport_.coordinate(); }
    evaluation::Direction orientation() const noexcept { return transport_.orientation(); }
    evaluation::Direction travel_direction() const noexcept { return transport_.travel_direction(); }

    // Policy changes require an inactive Player; commit an idle preview
    // clamped to the new range. Play/Restart will begin a new traversal.
    EventBatch set_policy(evaluation::PlaybackPolicy policy) noexcept {
        if (policy.end > definition().duration().as_time())
            return EventBatch(0, {ErrorCode::InvalidArgument, "Playback range exceeds the definition."});
        return apply({}, [policy](auto& next) { return next.set_policy(policy); });
    }
    EventBatch set_range(Time start, Time end) noexcept {
        auto selected = policy();
        selected.start = start;
        selected.end = end;
        return set_policy(selected);
    }

    // Typed Players expose a Sample<T> and heterogeneous Players expose an
    // EvaluationBuffer. Value references last until a sample is replaced or
    // the Player is destroyed. Marker Event pointers remain valid while the
    // originating immutable definition (or a copy) is retained.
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

    // Settles a playing or paused traversal in its current schedule direction.
    // Infinite playback requires an explicit terminal iteration. SkipMarkers
    // bypasses traversal; TraverseMarkers includes intervening lifecycle boundaries.
    EventBatch finish(EventBuffer output, FinishMode mode = FinishMode::SkipMarkers,
                      std::optional<std::uint64_t> terminal_iteration = std::nullopt) noexcept {
        return apply(output, [mode, terminal_iteration](auto& next) {
            return next.finish(mode, terminal_iteration);
        });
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
        return seek(local_time, position().iteration);
    }

    EventBatch seek(Time local_time, SeekMode mode, EventBuffer output = {}) noexcept {
        return seek(local_time, position().iteration, mode, output);
    }

    // An explicit iteration disambiguates repeated local times. Traversal
    // uses the coordinate interval, excluding the departure as usual.
    EventBatch seek(Time local_time, std::uint64_t iteration, SeekMode mode = SeekMode::Silent,
                    EventBuffer output = {}) noexcept {
        return apply(output, [local_time, iteration, mode](auto& next) {
            return next.seek(local_time, iteration, mode);
        });
    }

    EventBatch seek_transport(Time coordinate, SeekMode mode = SeekMode::Silent,
                              EventBuffer output = {}) noexcept {
        return apply(output, [coordinate, mode](auto& next) {
            return next.seek_transport({coordinate, 0}, mode);
        });
    }

    EventBatch advance(Time delta, EventBuffer output) noexcept {
        return apply(output, [delta](auto& next) { return next.advance(delta); });
    }

private:
    Player(detail::PlayerSamples<Definition> samples, evaluation::PlaybackPolicy policy)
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
        using evaluation::detail::TraversalPlan;
        std::optional<TraversalPlan> traversal;
        auto count = update.count;
        if (update.traversal) {
            auto prepared = TraversalPlan::prepare(samples_.markers(), next.policy(), *update.traversal,
                true, update.min_iteration, update.max_iteration);
            if (!prepared) return EventBatch(0, prepared.error());
            if (prepared.value().count() > std::numeric_limits<std::size_t>::max() - count)
                return EventBatch(0, {ErrorCode::EventCountOverflow, "Event count overflow."});
            count += prepared.value().count();
            traversal.emplace(std::move(prepared).value());
        }
        if (count > output.capacity) {
            return EventBatch(count, {ErrorCode::EventCapacityExceeded, "Event storage is too small."});
        }
        if (update.evaluate) {
            const auto evaluated = samples_.evaluate(next.position().local_time);
            if (!evaluated) return EventBatch(0, evaluated.error());
        }
        transport_ = next;
        auto* destination = output.data;
        const auto append_lifecycle = [&] {
            if (update.count != 0) {
                std::copy_n(update.events.begin(), update.count, destination);
                for (std::size_t i = 0; i < update.count; ++i)
                    destination[i].coordinate = next.coordinate();
                destination += update.count;
            }
        };
        if (update.events_first) append_lifecycle();
        if (traversal) {
            traversal->emit(&destination, [](void* context, const evaluation::detail::TraversalObservation& item) noexcept {
                auto& dest = *static_cast<Event**>(context);
                using evaluation::detail::TraversalKind;
                const auto kind = item.kind == TraversalKind::Marker ? EventKind::Marker
                    : item.kind == TraversalKind::Repeated ? EventKind::Repeated : EventKind::Reversed;
                *dest++ = {kind, item.crossing.position, CompletionReason::None, item.crossing.marker,
                           {item.crossing.transport_time, 0}};
            });
        }
        if (!update.events_first) append_lifecycle();
        return EventBatch(count);
    }

    detail::PlayerSamples<Definition> samples_;
    detail::PlayerTransport transport_;
};

} // namespace twink
