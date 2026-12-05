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
#include <twink/playback/callback.hpp>

namespace twink {
class Manager;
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

    Result<void> stage(Time time) noexcept {
        auto sample = definition_.sample(time);
        if (sample.is_error()) {
            return Result<void>::err(sample.error());
        }
        scratch_.emplace(std::move(sample));
        return Result<void>::ok();
    }

    void commit() noexcept {
        current_.emplace(std::move(*scratch_));
        scratch_.reset();
    }
    void discard() noexcept { scratch_.reset(); }

private:
    explicit PlayerSamples(TypedDefinition<T> definition) noexcept : definition_(std::move(definition)) {
        current_.emplace(Sample<T>::failure(ErrorCode::NoValidSample, "Player has no current sample."));
    }

    TypedDefinition<T> definition_;
    std::optional<Sample<T>> current_, scratch_;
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

    Result<void> stage(Time time) noexcept { return definition_.evaluate(time, scratch_); }
    void commit() noexcept {
        std::swap(current_, scratch_);
        scratch_.clear();
    }
    void discard() noexcept { scratch_.clear(); }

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

    Player(const Player&) = delete;
    Player& operator=(const Player&) = delete;
    Player(Player&&) = default;
    Player& operator=(Player&&) = default;

    // Explicit dispatch storage, independent of caller-owned Event output.
    Result<void> reserve_dispatch(std::size_t capacity) {
        if (busy_) return Result<void>::err(detail::callback_busy_error());
        return dispatch_.reserve(capacity);
    }

    template <typename Fn>
    Result<Subscription> subscribe(Fn fn) { return subscribe(std::nullopt, std::move(fn)); }

    template <typename Fn>
    Result<Subscription> subscribe(std::optional<EventKind> kind, Fn fn) {
        if (busy_) return Result<Subscription>::err(detail::callback_busy_error());
        detail::PlaybackMutationGuard guard(busy_);
        return callbacks_.subscribe(kind, std::move(fn));
    }

    template <typename Fn>
    Result<Subscription> on_update(Fn fn) { return subscribe(EventKind::Updated, std::move(fn)); }

    template <typename Fn>
    Result<void> once(EventKind kind, Fn fn) {
        if (busy_) return Result<void>::err(detail::callback_busy_error());
        detail::PlaybackMutationGuard guard(busy_);
        return callbacks_.once(kind, std::move(fn));
    }

    template <typename Fn>
    Result<void> on_complete(Fn fn) { return once(EventKind::Completed, std::move(fn)); }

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
    // the Player is destroyed. Marker Events retain their own immutable snapshot.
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

    // An explicit iteration disambiguates repeated local times. At a Repeat
    // wrap the departing end and arriving start may share a coordinate.
    // Traverse visits the unvisited arriving side, not the departing Marker;
    // selecting the same logical side is silent. Ping-pong turns stay shared.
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
        if (dispatch_.active()) return EventBatch(0, detail::callback_busy_error());
        return apply(output, [delta](auto& next) { return next.advance(delta); });
    }

private:
    Player(detail::PlayerSamples<Definition> samples, evaluation::PlaybackPolicy policy)
        : samples_(std::move(samples)), transport_(policy) {}

    friend class Manager;

    struct Prepared {
        detail::PlayerTransport next;
        detail::PlayerUpdate update;
        std::optional<evaluation::detail::TraversalPlan> traversal;
    };

    // Manager stages every affected Player before committing any of them.
    // Preparation counts the traversal; staging uses reusable sample storage only
    // after the entire operation has enough Event capacity.
    template <typename Operation>
    EventBatch prepare(Operation operation, std::size_t capacity) noexcept {
        discard_prepared();
        if (!definition().valid()) {
            return EventBatch(0, {ErrorCode::InvalidDefinition, "Player requires a valid definition."});
        }
        auto next = transport_;
        const auto result = operation(next);
        if (!result) return EventBatch(0, result.error());
        const auto& update = result.value();
        using evaluation::detail::TraversalPlan;
        std::optional<TraversalPlan> traversal;
        auto count = update.count;
        if (update.traversal) {
            auto prepared = TraversalPlan::prepare(samples_.markers(), next.policy(), *update.traversal,
                true, update.sides);
            if (!prepared) return EventBatch(0, prepared.error());
            if (prepared.value().count() > std::numeric_limits<std::size_t>::max() - count)
                return EventBatch(0, {ErrorCode::EventCountOverflow, "Event count overflow."});
            count += prepared.value().count();
            traversal.emplace(std::move(prepared).value());
        }
        if (count > capacity)
            return EventBatch(count, {ErrorCode::EventCapacityExceeded, "Event storage is too small."});
        prepared_.emplace(Prepared{next, update, std::move(traversal)});
        return EventBatch(count);
    }

    Result<void> stage_prepared() noexcept {
        if (!prepared_evaluates()) return Result<void>::ok();
        return samples_.stage(prepared_->next.position().local_time);
    }

    void discard_prepared() noexcept {
        if (prepared_ && prepared_->update.evaluate) samples_.discard();
        prepared_.reset();
    }

    bool prepared_evaluates() const noexcept { return prepared_->update.evaluate; }

    void commit_prepared() noexcept {
        if (prepared_evaluates()) samples_.commit();
        transport_ = prepared_->next;
    }

    template <typename Sink>
    void emit_prepared(Sink sink) noexcept {
        const auto& next = prepared_->next;
        const auto& update = prepared_->update;
        const auto append_lifecycle = [&] {
            for (std::size_t i = 0; i < update.count; ++i) {
                auto event = update.events[i];
                event.coordinate = next.coordinate();
                sink(event);
            }
        };
        if (update.events_first) append_lifecycle();
        if (prepared_->traversal) {
            auto emit = [&](const evaluation::detail::TraversalObservation& item) noexcept {
                using evaluation::detail::TraversalKind;
                const auto kind = item.kind == TraversalKind::Marker ? EventKind::Marker
                    : item.kind == TraversalKind::Repeated ? EventKind::Repeated : EventKind::Reversed;
                sink({kind, item.crossing.position, CompletionReason::None, item.crossing.marker,
                      {item.crossing.transport_time, 0}, item.crossing.marker ? samples_.markers() : MarkerTrack{}});
            };
            prepared_->traversal->emit(&emit, [](void* context, const evaluation::detail::TraversalObservation& item) noexcept {
                (*static_cast<decltype(emit)*>(context))(item);
            });
        }
        if (!update.events_first) append_lifecycle();
        prepared_.reset();
    }

    template <typename Operation>
    EventBatch apply(EventBuffer output, Operation operation) noexcept {
        if (busy_) return EventBatch(0, detail::callback_busy_error());
        if (const auto error = detail::validate_event_output(output); !error.ok()) return EventBatch(0, error);
        if (const auto error = dispatch_.validate_collection(output); !error.ok()) return EventBatch(0, error);
        detail::PlaybackMutationGuard guard(busy_);
        const auto result = prepare(operation, detail::collection_capacity(output));
        if (!result) return result;
        if (detail::dispatches_events(output.delivery)) {
            const auto capacity = dispatch_.check(result.size());
            if (!capacity) {
                discard_prepared();
                return capacity;
            }
        }
        const auto staged = stage_prepared();
        if (!staged) {
            discard_prepared();
            return EventBatch(0, staged.error());
        }
        commit_prepared();
        auto* destination = output.data;
        emit_prepared([&](Event event) noexcept {
            if (detail::collects_events(output.delivery)) *destination++ = event;
            if (detail::dispatches_events(output.delivery)) dispatch_.append(event, callbacks_);
        });
        guard.release();
        dispatch_.drain(output, result.size());
        return result;
    }

    detail::PlayerSamples<Definition> samples_;
    detail::PlayerTransport transport_;
    std::optional<Prepared> prepared_;
    detail::CallbackSource callbacks_;
    detail::DispatchQueue dispatch_;
    bool busy_ = false;
};

} // namespace twink
