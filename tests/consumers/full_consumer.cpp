// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

// Standalone consumer linking the full twink::twink target.

#include <chrono>
#include <iostream>
#include <limits>

#include <twink/twink.hpp>

#include "../test_helpers.hpp"
#include "once_mapping_cases.hpp"

namespace {

using namespace twink;
using namespace twink::evaluation;
using twink_test::duration_ns;
using twink_test::ns;
using twink_test::require;

auto make_fade() {
    return TypedDefinition<double>::from(Tween<double>::create(0.0, 1.0, duration_ns(8)).value()).value();
}

void test_zero_rate_orientation_and_capacity() {
    auto player = Player<TypedDefinition<double>>::create(make_fade()).value();
    Event events[2]{{EventKind::Cancelled}, {EventKind::Paused}};
    EventBuffer output{events, 2};

    require(player.set_rate(0.0).size() == 0, "idle rate zero configures playback silently");
    const auto no_start = player.play({});
    require(!no_start && no_start.error() == ErrorCode::EventCapacityExceeded &&
                no_start.size() == 0 && no_start.required_capacity() == 1 &&
                player.state() == PlayerState::Idle && player.current_sample().error() == ErrorCode::NoValidSample,
            "zero-slot Play rejects the batch and leaves playback idle");
    require(player.play(output).size() == 1 && events[0].kind == EventKind::Started &&
                events[0].position.local_time == ns(0) && events[0].position.direction == Direction::Forward &&
                player.current_sample().is_present() && player.current_sample().value() == 0.0,
            "zero-rate Play starts forward at the source value");
    require(player.play({}).size() == 0, "repeated active Play is idempotent");

    const auto no_reverse = player.set_rate(-1.0);
    require(!no_reverse && no_reverse.error() == ErrorCode::EventCapacityExceeded &&
                no_reverse.size() == 0 && no_reverse.required_capacity() == 1 && player.rate().is_zero() &&
                player.position().direction == Direction::Forward && player.position().local_time == ns(0) &&
                player.current_sample().value() == 0.0 && player.state() == PlayerState::Playing,
            "capacity rejection preserves rate, direction, playhead and sample");
    require(player.advance(ns(1), output).size() == 1 && events[0].kind == EventKind::Updated &&
                player.position().progress == 0.0 && player.state() == PlayerState::Playing,
            "positive delta at zero rate still updates once without settling");
    require(player.set_rate(-1.0, output).size() == 1 && events[0].kind == EventKind::Reversed &&
                events[0].position.direction == Direction::Reverse && events[0].position.local_time == ns(0) &&
                player.current_sample().value() == 0.0 && player.position().progress == 0.0,
            "first negative rate reverses at the same zero-rate start time");
    require(player.set_rate(0.0).size() == 0 && player.position().direction == Direction::Reverse &&
                player.set_rate(-1.0).size() == 0,
            "zero retains the last effective direction and the same negative direction emits no event");
    require(player.advance(ns(0), output).size() == 1 && events[0].kind == EventKind::Updated &&
                player.state() == PlayerState::Playing,
            "zero delta does not settle a nonzero-duration traversal after reversal");

    const auto rejected = player.advance(ns(1), {events, 1});
    require(!rejected && rejected.error() == ErrorCode::EventCapacityExceeded &&
                rejected.size() == 0 && rejected.required_capacity() == 2 &&
                player.state() == PlayerState::Playing && player.rate().to_double() == -1.0 &&
                player.position().direction == Direction::Reverse && player.position().progress == 0.0 &&
                player.current_sample().value() == 0.0 &&
                events[0].kind == EventKind::Updated && events[0].position.phase == PlaybackPhase::Active &&
                events[1].kind == EventKind::Paused,
            "one-slot terminal Advance writes no partial event and preserves active state");
    require(player.advance(ns(1), output).size() == 2 && events[0].kind == EventKind::Updated &&
                events[1].kind == EventKind::Completed && events[1].completion == CompletionReason::Natural &&
                events[0].position.local_time == ns(0) && events[1].position.local_time == ns(0) &&
                player.state() == PlayerState::Completed && player.current_sample().value() == 0.0 &&
                player.position().local_time == ns(0) && player.position().progress == 0.0,
            "retry settles exactly once at the start after attempted outward movement");
    require(player.advance(ns(1), {}).size() == 0, "completed Advance is idempotent");

    require(player.set_rate(0.0).size() == 0 && player.play(output).size() == 1 &&
                player.position().direction == Direction::Forward && player.position().local_time == ns(0),
            "a new zero-rate traversal selects forward orientation");
    require(player.set_rate(1.0).size() == 0 && player.advance(ns(1), output).size() == 1 &&
                player.position().local_time == ns(1) && player.current_sample().value() == 0.125,
            "changing from zero to positive starts movement without Reversed");
}

void test_stationary_update_during_delay() {
    auto player = Player<TypedDefinition<double>>::create(make_fade(), duration_ns(3)).value();
    Event events[2]{};
    EventBuffer output{events, 2};
    require(player.set_rate(0.0) && player.play(output) && player.set_rate(-1.0, output) &&
                player.position().phase == PlaybackPhase::Delayed,
            "zero-rate traversal can reverse at the schedule origin during its initial delay");
    require(player.advance(ns(0), output).size() == 1 && events[0].kind == EventKind::Updated &&
                events[0].position.phase == PlaybackPhase::Delayed && player.state() == PlayerState::Playing,
            "stationary update after reversal preserves delayed phase");
    require(player.advance(ns(1), output).size() == 2 && player.state() == PlayerState::Completed &&
                player.position().local_time == ns(0),
            "moving out of the schedule origin during delay settles at the initial sample");
}

void test_independent_players_pause_and_seek() {
    const auto definition = make_fade();
    auto player = Player<TypedDefinition<double>>::create(definition).value();
    auto other = Player<TypedDefinition<double>>::create(definition).value();
    Event events[2]{};
    EventBuffer output{events, 2};

    require(player.set_rate(0.5) && player.play(output) && other.play(output),
            "separate Players start on a shared definition");
    require(player.advance(ns(3), output).size() == 1 && player.position().local_time == ns(1) &&
                player.current_sample().value() == 0.125 && other.position().local_time == ns(0) &&
                other.current_sample().value() == 0.0,
            "one advancing playhead does not affect another Player");
    const auto no_update = player.advance(ns(1), {});
    require(!no_update && no_update.required_capacity() == 1 &&
                player.position().local_time == ns(1) && player.current_sample().value() == 0.125,
            "zero-slot Advance rejects motion that would consume the retained carry");
    const auto no_pause = player.pause({});
    require(!no_pause && no_pause.error() == ErrorCode::EventCapacityExceeded &&
                events[0].kind == EventKind::Updated && player.state() == PlayerState::Playing,
            "rejected Pause preserves playback and prior event storage");
    require(player.pause(output).size() == 1 && events[0].kind == EventKind::Paused &&
                events[0].position.local_time == ns(1) && player.state() == PlayerState::Paused,
            "Pause emits one Paused event at the current timestamp");
    require(player.pause({}).size() == 0 && player.play({}).size() == 0 && player.advance(ns(7), {}).size() == 0 &&
                player.current_sample().value() == 0.125,
            "paused Player retains its sample and ignores elapsed time");

    const auto no_reverse = player.set_rate(-0.5);
    require(!no_reverse && player.rate().to_double() == 0.5 && player.state() == PlayerState::Paused,
            "rejected paused reversal preserves configured rate");
    require(player.set_rate(-0.5, output).size() == 1 && events[0].kind == EventKind::Reversed &&
                events[0].position.local_time == ns(1) && player.state() == PlayerState::Paused,
            "rate can reverse while paused without advancing or resuming");
    require(!player.resume({}) && player.state() == PlayerState::Paused &&
                player.resume(output).size() == 1 && events[0].kind == EventKind::Resumed &&
                player.resume({}).size() == 0,
            "Resume is transactional and emits only on the state transition");
    require(player.advance(ns(1), output).size() == 1 && player.position().local_time == ns(1),
            "3ns at half rate then 1ns at negative half retains the carry across a pause");
    require(player.advance(ns(1), output).size() == 1 && player.position().local_time == ns(0) &&
                player.state() == PlayerState::Playing,
            "reverse movement decreases raw progress but stays active half a tick before completion");
    require(!player.seek(ns(-1)) && !player.seek(ns(9)) && player.position().local_time == ns(0) &&
                player.state() == PlayerState::Playing && player.current_sample().value() == 0.0,
            "out-of-range Seek preserves the playhead and sample");
    require(player.seek(ns(6)) && player.position().local_time == ns(6) && player.position().progress == 0.75 &&
                player.current_sample().value() == 0.75 && events[0].kind == EventKind::Updated &&
                events[0].position.local_time == ns(0),
            "Seek silently relocates playhead and commits sample with no new Event");
    require(player.advance(ns(1), output).size() == 1 && player.position().local_time == ns(5),
            "Seek clears fractional carry before reverse movement");
    require(other.advance(ns(4), output).size() == 1 && other.position().local_time == ns(4) &&
                player.position().local_time == ns(5),
            "second Player can advance independently after the first seeks");
}

void test_restart_cancel_and_finish() {
    auto player = Player<TypedDefinition<double>>::create(make_fade()).value();
    Event events[2]{};
    EventBuffer output{events, 2};
    require(player.cancel({}).size() == 0 && player.finish({}).size() == 0,
            "idle Player has no traversal to cancel or finish");
    require(player.set_rate(0.5) && player.play(output) && player.advance(ns(3), output) &&
                player.set_rate(-0.5, output) && player.pause(output),
            "start, reverse and pause with a fractional coordinate");
    require(!player.restart({}) && player.state() == PlayerState::Paused &&
                player.position().local_time == ns(1) && player.current_sample().value() == 0.125,
            "rejected Restart retains the old traversal");
    require(player.restart(output).size() == 1 && events[0].kind == EventKind::Started &&
                events[0].position.local_time == ns(8) && events[0].position.direction == Direction::Reverse &&
                player.state() == PlayerState::Playing && player.current_sample().value() == 1.0,
            "Restart selects a fresh negative orientation without a Reversed event");
    require(player.advance(ns(1), output).size() == 1 && player.position().local_time == ns(7),
            "Restart clears old carry and reverse travel begins from the endpoint");
    require(!player.cancel({}) && player.state() == PlayerState::Playing &&
                player.cancel(output).size() == 1 && events[0].kind == EventKind::Cancelled &&
                events[0].completion == CompletionReason::None && player.state() == PlayerState::Cancelled &&
                player.current_sample().value() == 0.875 && player.cancel({}).size() == 0 &&
                player.finish({}).size() == 0 && player.advance(ns(1), {}).size() == 0,
            "Cancel holds the current sample, emits once, and rejects further transport");

    require(player.play(output).size() == 1 && player.advance(ns(3), output).size() == 1 &&
                player.set_rate(1.0, output).size() == 1 && player.pause(output).size() == 1,
            "a new traversal can play after cancellation and reverse toward its starting endpoint");
    require(!player.finish({}) && player.state() == PlayerState::Paused &&
                player.current_sample().value() == 0.75 && events[0].kind == EventKind::Paused,
            "Finish capacity failure preserves paused state and sample");
    require(player.finish(output).size() == 1 && events[0].kind == EventKind::Completed &&
                events[0].completion == CompletionReason::Forced && events[0].position.local_time == ns(8) &&
                player.current_sample().value() == 1.0 && player.state() == PlayerState::Completed &&
                player.finish({}).size() == 0 && player.cancel({}).size() == 0,
            "forced Finish samples the endpoint in the effective direction, then emits Completed once");
}

void test_seek_from_all_player_states() {
    for (const auto direction : {Direction::Forward, Direction::Reverse}) {
        const auto start = direction == Direction::Forward ? 0 : 8;
        const auto end = 8 - start;
        auto player = Player<TypedDefinition<double>>::create(make_fade()).value();
        Event events[2]{{EventKind::Cancelled}, {EventKind::Paused}};
        const EventBuffer output{events, 2};
        const auto expect_seek = [&](int tick, PlayerState state, Direction expected_direction) {
            const auto previous_event = events[0];
            const auto result = player.seek(ns(tick));
            require(result && result.size() == 0 && player.state() == state &&
                        player.position().phase == PlaybackPhase::Active &&
                        player.position().local_time == ns(tick) && player.position().direction == expected_direction &&
                        player.position().progress == tick / 8.0 && player.current_sample().value() == tick / 8.0 &&
                        events[0].kind == previous_event.kind &&
                        events[0].position.local_time == previous_event.position.local_time,
                    "Seek commits the requested sample without emitting events");
        };
        const auto expect_idle_preview = [&](int tick) {
            require(player.resume(output).size() == 0 && player.advance(ns(10), output).size() == 0 &&
                        player.cancel(output).size() == 0 && player.finish(output).size() == 0 &&
                        player.state() == PlayerState::Idle && player.position().local_time == ns(tick) &&
                        player.current_sample().value() == tick / 8.0,
                    "idle preview stays in place through lifecycle commands that require a traversal");
        };

        expect_seek(4, PlayerState::Idle, Direction::Forward);
        expect_idle_preview(4);
        require(player.set_rate(direction == Direction::Forward ? 0.5 : -0.5) &&
                    player.play(output).size() == 1 && events[0].kind == EventKind::Started &&
                    player.position().local_time == ns(start),
                "Play starts a fresh traversal from the configured endpoint");
        expect_seek(end, PlayerState::Playing, direction);
        expect_seek(start, PlayerState::Playing, direction);
        require(player.advance(ns(1), output).size() == 1 && player.pause(output).size() == 1,
                "pause a traversal with fractional carry");
        expect_seek(4, PlayerState::Paused, direction);
        require(player.advance(ns(4), output).size() == 0 && player.position().local_time == ns(4) &&
                    player.resume(output).size() == 1 && events[0].kind == EventKind::Resumed &&
                    player.advance(ns(1), output).size() == 1 &&
                    player.position().local_time == ns(direction == Direction::Forward ? 4 : 3),
                "paused Seek resets carry and Resume advances from the previewed coordinate");

        require(player.advance(ns(16), output).size() == 2 && player.state() == PlayerState::Completed &&
                    player.position().local_time == ns(end) && player.position().phase == PlaybackPhase::Completed,
                "advance commits a natural terminal sample");
        expect_seek(4, PlayerState::Idle, direction);
        expect_idle_preview(4);
        require(player.restart(output).size() == 1 && events[0].kind == EventKind::Started &&
                    player.position().local_time == ns(start) && player.cancel(output).size() == 1 &&
                    player.state() == PlayerState::Cancelled,
                "Restart begins a fresh traversal which may be cancelled");
        expect_seek(4, PlayerState::Idle, direction);
        expect_idle_preview(4);
        expect_seek(0, PlayerState::Idle, direction);
        expect_idle_preview(0);
        expect_seek(8, PlayerState::Idle, direction);
        expect_idle_preview(8);
        require(player.play(output).size() == 1 && player.finish(output).size() == 1 &&
                    events[0].completion == CompletionReason::Forced && player.position().local_time == ns(end),
                "Play restores traversal and Finish settles in its configured direction");
    }
}

void test_zero_duration_at_zero_rate() {
    const auto instant = TypedDefinition<int>::from(Tween<int, DiscreteInterpolation>::create(
        10, 20, Duration::zero()).value()).value();
    auto player = Player<TypedDefinition<int>>::create(instant).value();
    Event events[2]{};
    EventBuffer output{events, 2};
    require(player.set_rate(0.0) && player.play(output).size() == 1 &&
                events[0].kind == EventKind::Started && player.current_sample().value() == 20 &&
                player.state() == PlayerState::Playing,
            "instant Play exposes the destination immediately and starts the lifecycle");
    const auto rejected = player.advance(ns(0), {events, 1});
    require(!rejected && rejected.required_capacity() == 2 && events[0].kind == EventKind::Started &&
                player.state() == PlayerState::Playing && player.current_sample().value() == 20,
            "zero-duration terminal update also needs a complete event batch");
    require(player.advance(ns(0), output).size() == 2 &&
                events[0].kind == EventKind::Updated && events[1].kind == EventKind::Completed &&
                events[1].completion == CompletionReason::Natural && player.position().progress == 1.0 &&
                player.state() == PlayerState::Completed && player.advance(ns(0), {}).size() == 0,
            "first active zero-duration Advance completes even at zero delta and rate");
}

void test_partitioning_and_checked_arithmetic() {
    const auto definition = make_fade();
    Event events[2]{};
    EventBuffer output{events, 2};
    for (const double rate : {0.5, -0.5}) {
        auto whole = Player<TypedDefinition<double>>::create(definition).value();
        auto split = Player<TypedDefinition<double>>::create(definition).value();
        require(whole.set_rate(rate) && split.set_rate(rate) && whole.play(output) && split.play(output),
                "set equal initial orientations for partitioning");
        require(whole.advance(ns(5), output) && split.advance(ns(1), output) &&
                    split.advance(ns(3), output) && split.advance(ns(1), output),
                "advance five elapsed ticks with equivalent partitions");
        const auto expected = rate > 0.0 ? ns(2) : ns(5);
        require(whole.position().local_time == expected && split.position().local_time == expected &&
                    whole.position().progress == split.position().progress &&
                    whole.current_sample().value() == split.current_sample().value(),
                "positive and negative partitions match the expected Euclidean whole timestamp");

        require(whole.set_rate(-rate, output).size() == 1 && split.set_rate(-rate, output).size() == 1 &&
                    whole.advance(ns(1), output) && split.advance(ns(1), output),
                "equivalent fractional rate histories survive a sign change");
        require(whole.position().local_time == (rate > 0.0 ? ns(2) : ns(6)) &&
                    whole.position().local_time == split.position().local_time &&
                    whole.current_sample().value() == split.current_sample().value(),
                "a half-tick reversal yields equivalent state across prior partitions");
        require(whole.advance(ns(4), output).size() == 2 && split.advance(ns(1), output).size() == 1 &&
                    split.advance(ns(3), output).size() == 2 &&
                    split.state() == PlayerState::Completed && whole.state() == PlayerState::Completed &&
                    whole.position().local_time == (rate > 0.0 ? ns(0) : ns(8)) &&
                    whole.position().local_time == split.position().local_time,
                "both partitions settle at the original endpoint after retracing");
    }

    auto player = Player<TypedDefinition<double>>::create(definition).value();
    require(player.play(output) && player.seek(ns(1)), "position away from origin for checked addition");
    require(player.set_rate(std::numeric_limits<double>::infinity(), output).error() == ErrorCode::NonFiniteValue &&
                player.set_rate(3e9, output).error() == ErrorCode::RateOutOfRange &&
                player.set_rate(1e-12, output).error() == ErrorCode::RateQuantizedToZero &&
                player.rate() == FixedRate::one(),
            "invalid floating rates preserve the configured rate");
    require(player.advance(ns(-1), output).error() == ErrorCode::NegativeDelta &&
                player.advance(Time::max(), output).error() == ErrorCode::TimeOverflow &&
                player.position().local_time == ns(1) && player.current_sample().value() == 0.125 &&
                events[0].kind == EventKind::Started && player.state() == PlayerState::Playing,
            "invalid delta and coordinate overflow leave playhead, sample, state and events unchanged");
    require(player.set_rate(3.0) && player.advance(Time::max(), output).error() == ErrorCode::TimeOverflow &&
                player.position().local_time == ns(1) && player.current_sample().value() == 0.125,
            "scaling overflow also leaves playback unchanged");

    require(player.set_rate(-2147483648.0, output).size() == 1 && player.restart(output).size() == 1 &&
                player.position().local_time == ns(8) && player.advance(ns(1), output).size() == 2 &&
                player.position().local_time == ns(0),
            "minimum fixed rate selects reverse orientation without negating its representation");
}

void test_sample_transactions() {
    const auto duration = duration_ns(2);
    const auto intermittent = TypedDefinition<int>::from_sampler(duration, [](Time time) {
        if (time == ns(1)) {
            return Sample<int>::absent();
        }
        if (time == ns(2)) {
            return Sample<int>::failure(ErrorCode::InvalidArgument, "No value at endpoint.");
        }
        return Sample<int>::present(42);
    }).value();

    auto typed = Player<TypedDefinition<int>>::create(intermittent).value();
    Event events[2]{};
    EventBuffer output{events, 2};
    require(typed.definition().sample(ns(1)).is_absent() &&
                typed.definition().sample(ns(2)).error() == ErrorCode::InvalidArgument &&
                typed.state() == PlayerState::Idle && typed.current_sample().error() == ErrorCode::NoValidSample,
            "pure typed sampling returns absence and error without changing idle Player state");
    require(typed.play(output) && typed.current_sample().is_present() && typed.current_sample().value() == 42,
            "Play commits the initial typed sample");
    require(typed.advance(ns(1), output) && typed.current_sample().is_absent(),
            "typed Advance replaces a present value with successful absence");
    const auto failed = typed.advance(ns(1), output);
    require(!failed && failed.error() == ErrorCode::InvalidArgument && failed.size() == 0 &&
                typed.state() == PlayerState::Playing && typed.position().local_time == ns(1) &&
                typed.current_sample().is_absent() && events[0].position.local_time == ns(1),
            "terminal evaluation failure preserves the prior typed sample, state and event storage");

    ContractDefinitionBuilder builder;
    const auto strength = builder.add_channel(Tween<double>::create(0.0, 1.0, duration).value()).value();
    const auto optional = builder.add_channel(intermittent).value();
    const auto visible = builder.add_channel(Tween<bool, DiscreteInterpolation>::create(false, true, duration)
                                                .value()).value();
    const auto mixed = builder.build().value();
    auto player = Player<HeterogeneousDefinition>::create(mixed).value();
    require(player.play(output) && player.current_sample().read(optional).is_present() &&
                player.current_sample().read(strength).value() == 0.0 &&
                !player.current_sample().read(visible).value(),
            "heterogeneous Play commits multiple channel types");
    require(player.advance(ns(1), output) && player.current_sample().read(optional).is_absent() &&
                player.current_sample().read(strength).value() == 0.5,
            "heterogeneous Advance commits current values and clears successful absence");
    auto pure_buffer = EvaluationBuffer::create(mixed.output_layout()).value();
    require(player.definition().evaluate(ns(2), pure_buffer).error() == ErrorCode::InvalidArgument &&
                !pure_buffer.has_valid_sample() && player.current_sample().has_valid_sample(),
            "pure evaluation invalidates its own failed output without changing the Player sample");
    const auto rejected = player.advance(ns(1), output);
    require(!rejected && rejected.error() == ErrorCode::InvalidArgument && rejected.size() == 0 &&
                player.state() == PlayerState::Playing && player.position().local_time == ns(1) &&
                player.current_sample().read(strength).value() == 0.5 &&
                player.current_sample().read(optional).is_absent() &&
                events[0].position.local_time == ns(1),
            "heterogeneous endpoint error preserves all committed channels and publishes no event");

    require(typed.cancel(output) && player.cancel(output), "cancel both definition shapes before seeking");
    const auto failed_typed_seek = typed.seek(ns(2));
    const auto failed_mixed_seek = player.seek(ns(2));
    require(!failed_typed_seek && !failed_mixed_seek &&
                failed_typed_seek.error() == ErrorCode::InvalidArgument &&
                failed_mixed_seek.error() == ErrorCode::InvalidArgument &&
                !typed.seek(ns(-1)) && !player.seek(ns(3)) &&
                typed.state() == PlayerState::Cancelled && player.state() == PlayerState::Cancelled &&
                typed.position().local_time == ns(1) && player.position().local_time == ns(1) &&
                typed.position().progress == 0.5 && player.position().progress == 0.5 &&
                typed.current_sample().is_absent() && player.current_sample().read(optional).is_absent() &&
                player.current_sample().read(strength).value() == 0.5 && events[0].kind == EventKind::Cancelled,
            "failed terminal Seek preserves committed position, samples and cancellation in both shapes");
    require(player.seek(ns(0)).size() == 0 && player.state() == PlayerState::Idle &&
                player.position().phase == PlaybackPhase::Active && player.position().progress == 0.0 &&
                player.current_sample().read(optional).value() == 42 &&
                !player.current_sample().read(visible).value() && events[0].kind == EventKind::Cancelled,
            "successful heterogeneous terminal Seek publishes a complete idle preview silently");
}

} // namespace

int main() {
    using twink::Duration;
    using twink::Easing;
    using twink::EasingPreset;
    using twink::Time;
    using twink::Tween;
    using twink_test::require;
    using twink_test::require_near;

    const auto math_info = twink::math_build_info();
    const auto eval_info = twink::evaluation_build_info();
    const auto full_info = twink::twink_build_info();
    require(full_info.cxx_standard >= 201703L, "twink::twink C++17+");
    if (twink::BuildConfig::strict_enforced) {
        require(math_info.strict_enforced && eval_info.strict_enforced && full_info.strict_enforced,
                "all component archives compiled strictly");
        require(!full_info.rtti_enabled && !full_info.exceptions_enabled,
                "twink::twink archive no-RTTI no-exceptions");
        require(!twink::BuildConfig::rtti_enabled && !twink::BuildConfig::exceptions_enabled,
                "full consumer no-RTTI no-exceptions");
    }

    const auto dur = Duration::from_chrono(std::chrono::milliseconds(500)).value();
    const auto tween = Tween<double>::create(0.0, 100.0, dur, Easing(EasingPreset::QuadOut)).value();
    const auto sample = tween.sample(Time::from_chrono(std::chrono::milliseconds(250)).value());
    require(sample.is_present(), "sample present");
    require_near(sample.value(), 75.0, 1e-14, "QuadOut(0.5) * 100 == 75");

    using namespace twink::evaluation;
    using twink::Event;
    using twink::EventKind;
    using twink::Player;
    using twink::PlayerState;
    using twink::TypedDefinition;
    using twink_test::duration_ns;
    using twink_test::ns;

    for (const auto& test : twink_test::once_mapping_cases) {
        const auto fade = Tween<double>::create(0.0, 1.0, duration_ns(test.duration),
                                                Easing(EasingPreset::BackOut)).value();
        auto player = Player<TypedDefinition<double>>::create(TypedDefinition<double>::from(fade).value(),
                                                             duration_ns(test.initial_delay)).value();
        Event events[2]{};
        const auto rate = player.set_rate(test.direction == Direction::Forward ? 1.0 : -1.0);
        require(rate && rate.size() == 0, "configuring the initial orientation emits no events");
        const auto started = player.play({events, 2});
        require(started && started.size() == 1 && events[0].kind == EventKind::Started &&
                    events[0].position.direction == test.direction,
                "Play starts with the configured direction");

        const auto delta = ns(test.direction == Direction::Forward ? test.coordinate : -test.coordinate);
        const auto advanced = player.advance(delta, {events, 2});
        const bool completed = test.phase == PlaybackPhase::Completed;
        require(advanced && advanced.size() == (completed ? 2U : 1U) && events[0].kind == EventKind::Updated,
                "Advance reports Updated and optionally a terminal event");
        require(player.position().local_time == ns(test.local_time) &&
                    player.position().progress == test.progress &&
                    player.position().direction == test.direction &&
                    player.position().iteration == 0 && player.position().phase == test.phase &&
                    player.state() == (completed ? PlayerState::Completed : PlayerState::Playing),
                "Player matches independent once mapping cases");
        require(player.current_sample().is_present() &&
                    player.current_sample().value() == fade.sample(ns(test.local_time)).value(),
                "Player sample is the pure definition sample at the expected timestamp");
        if (test.coordinate == 5) {
            require(player.current_sample().value() > 1.0, "raw Player progress is 0.625 despite overshoot");
        }
        if (completed) {
            require(events[1].kind == EventKind::Completed &&
                        events[1].completion == twink::CompletionReason::Natural &&
                        events[1].position.local_time == ns(test.local_time),
                    "terminal sample and timestamp precede natural Completed");
        }
    }

    test_sample_transactions();
    test_zero_rate_orientation_and_capacity();
    test_independent_players_pause_and_seek();
    test_stationary_update_during_delay();
    test_restart_cancel_and_finish();
    test_seek_from_all_player_states();
    test_zero_duration_at_zero_rate();
    test_partitioning_and_checked_arithmetic();

    std::cout << "twink_full_consumer passed\n";
    return 0;
}
