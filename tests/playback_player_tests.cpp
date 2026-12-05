// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT
#include <array>
#include <limits>
#include <vector>
#include <twink/twink.hpp>
#include "test_helpers.hpp"
#include "consumers/playback_mapping_cases.hpp"

using namespace twink;
using namespace twink::evaluation;
using namespace twink_test;

namespace {
using TimelinePlayer = Player<HeterogeneousDefinition>;

Timeline marked_timeline() {
    TimelineBuilder builder;
    const auto channel = ChannelId::compact(77);
    auto definition = Tween<double>::create(0.0, 8.0, duration_ns(8)).value();
    require(builder.add(channel, Time::zero(), definition).has_value(), "author playback sample channel");
    const auto track = playback_markers();
    for (const auto& marker : track.markers())
        require(builder.add_marker(marker).has_value(), "author playback Marker");
    return builder.build().value();
}

void test_mapping_parity() {
    auto timeline = marked_timeline();
    const auto handle = timeline.channel<double>(ChannelId::compact(77)).value();
    Event events[64]{};
    for (const auto& fixture : playback_mapping_cases) {
        const auto policy = repeated_policy(fixture.loop);
        auto player = TimelinePlayer::create(timeline.definition(), policy).value();
        const auto rate = fixture.orientation == Direction::Forward ? 0.5 : -0.5;
        require(player.set_rate(rate) && player.play({events,64}), "start shared policy fixture");
        const auto advanced = player.advance(ns(fixture.delta), {events,64});
        require(advanced && player.position().local_time == ns(fixture.local) &&
                player.position().iteration == fixture.iteration && player.position().direction == fixture.direction &&
                player.position().phase == fixture.phase && player.position().progress == (fixture.local - 2) / 4.0 &&
                player.current_sample().read(handle).value() == static_cast<double>(fixture.local),
                "full Player matches independent shared mapping fixture");
        const auto mapped = map_playback(policy, player.coordinate(), player.orientation(), player.travel_direction());
        require(mapped && mapped.value().local_time == player.position().local_time &&
                mapped.value().direction == player.position().direction &&
                mapped.value().iteration == player.position().iteration &&
                mapped.value().phase == player.position().phase, "Player reuses canonical pure mapping");
        require(events[advanced.size() - 1].coordinate == player.coordinate(), "lifecycle retains exact carry");
        if (fixture.phase == PlaybackPhase::Completed) {
            require(player.state() == PlayerState::Completed && events[advanced.size()-2].kind == EventKind::Updated &&
                    events[advanced.size()-1].kind == EventKind::Completed &&
                    events[advanced.size()-1].completion == CompletionReason::Natural, "natural completion ordering");
        } else {
            require(player.state() == PlayerState::Playing &&
                    events[advanced.size()-1].kind == EventKind::Updated, "active Advance ends in Updated");
        }
    }
}

void expect_events(const Event* events, std::size_t size, std::initializer_list<EventKind> expected) {
    require(size == expected.size(), "event batch size");
    std::size_t index = 0;
    for (const auto kind : expected)
        require(events[index++].kind == kind, "ordered event kind");
}

void expect_markers(const Event* events, std::size_t size, std::initializer_list<std::uint64_t> expected) {
    auto next = expected.begin();
    for (std::size_t i = 0; i < size; ++i) {
        const auto& event = events[i];
        if (event.kind != EventKind::Marker) {
            require(event.marker == nullptr, "non-marker has no Marker pointer");
            continue;
        }
        require(next != expected.end() && event.marker && event.marker->id() == MarkerId::compact(*next++) &&
                event.marker->time() == event.position.local_time, "ordered Marker identity and timestamp");
    }
    require(next == expected.end(), "all expected Markers observed");
}

void test_wrap_and_retrace() {
    const auto timeline = marked_timeline();
    const PlaybackPolicy policy{ns(2),ns(6),{},{},3};
    auto player = TimelinePlayer::create(timeline.definition(), policy).value();
    Event events[32]{};
    const EventBuffer buffer{events,32};
    auto batch = player.play(buffer);
    expect_events(events,batch.size(),{EventKind::Started,EventKind::Marker});
    expect_markers(events,batch.size(),{1});
    batch = player.advance(ns(4),buffer);
    expect_events(events,batch.size(),{EventKind::Marker,EventKind::Marker,EventKind::Marker,
        EventKind::Repeated,EventKind::Marker,EventKind::Updated});
    expect_markers(events,batch.size(),{2,3,4,1});
    require(events[2].position.iteration == 0 && events[4].position.iteration == 1 &&
            events[2].coordinate.whole == ns(4) && events[4].coordinate.whole == ns(4) &&
            player.position().local_time == ns(2), "departing terminal before arriving start at same tick");
    require(player.advance(ns(1),buffer).size() == 1, "advance beyond wrap");
    require(player.set_rate(-1.0,buffer).size() == 1 && events[0].kind == EventKind::Reversed &&
            player.position().local_time == ns(3), "sign change retraces without seek");
    batch = player.advance(ns(1),buffer);
    expect_events(events,batch.size(),{EventKind::Marker,EventKind::Repeated,EventKind::Marker,EventKind::Updated});
    expect_markers(events,batch.size(),{1,4});
    require(player.position().local_time == ns(6) && player.position().iteration == 0 &&
            player.position().direction == Direction::Reverse, "retracing arrives on earlier iteration");
    batch = player.advance(ns(4),buffer);
    expect_events(events,batch.size(),{EventKind::Marker,EventKind::Marker,EventKind::Marker,
        EventKind::Updated,EventKind::Completed});
    expect_markers(events,batch.size(),{2,3,1});
    require(player.position().local_time == ns(2) && player.state() == PlayerState::Completed,
            "retracing saturates at original endpoint");
    require(player.set_rate(-1.0) && player.restart(buffer).size() == 2 &&
            player.orientation() == Direction::Reverse && player.position().local_time == ns(6),
            "restart selects negative orientation");
    batch = player.advance(ns(12),buffer);
    expect_markers(events,batch.size(),{2,3,1,4,2,3,1,4,2,3,1});
    require(player.position().local_time == ns(2) && player.position().iteration == 2 &&
            events[batch.size()-1].completion == CompletionReason::Natural,
            "large reverse-oriented advance crosses all repeats");
}

void test_ping_pong_partition() {
    const auto timeline = marked_timeline();
    const auto policy = repeated_policy(LoopMode::PingPong);
    auto whole = TimelinePlayer::create(timeline.definition(),policy).value();
    auto split = TimelinePlayer::create(timeline.definition(),policy).value();
    Event expected[32]{}, part[32]{};
    require(whole.play({part,32}) && split.play({part,32}), "initial delay has no start Marker");
    const auto batch = whole.advance(ns(19),{expected,32});
    expect_events(expected,batch.size(),{EventKind::Marker,EventKind::Marker,EventKind::Marker,EventKind::Marker,
        EventKind::Repeated,EventKind::Reversed,EventKind::Marker,EventKind::Marker,EventKind::Marker,
        EventKind::Repeated,EventKind::Reversed,EventKind::Marker,EventKind::Marker,EventKind::Marker,
        EventKind::Updated,EventKind::Completed});
    expect_markers(expected,batch.size(),{1,2,3,4,2,3,1,2,3,4});
    require(expected[4].position.direction == Direction::Reverse &&
            expected[5].coordinate.whole == ns(9) && expected[9].coordinate.whole == ns(15),
            "ping-pong reversal follows delay and Repeated");
    std::size_t index = 0;
    for (int i = 0; i < 19; ++i) {
        const auto result = split.advance(ns(1),{part,32});
        require(static_cast<bool>(result), "partitioned advance");
        for (std::size_t j = 0; j < result.size(); ++j) {
            if (part[j].kind == EventKind::Updated) continue;
            while (expected[index].kind == EventKind::Updated) ++index;
            const auto& a = expected[index++];
            const auto& b = part[j];
            require(a.kind == b.kind && a.marker == b.marker && a.position.direction == b.position.direction &&
                    a.coordinate == b.coordinate && a.position.iteration == b.position.iteration,
                    "partition preserves non-Updated event traversal");
        }
    }
    require(index == batch.size() && split.position().local_time == whole.position().local_time,
            "partition preserves full traversal and sample");

    require(split.restart({part,32}) && split.advance(ns(11),{part,32}), "start on reflected leg");
    require(split.set_rate(0.0) && split.position().direction == Direction::Reverse &&
            split.advance(ns(100),{part,32}).size() == 1, "zero rate preserves reflected direction and hold");
    require(split.set_rate(-1.0,{part,32}).size() == 1 && part[0].position.direction == Direction::Forward,
            "physical reversal reflects current local direction once");
    const auto backwards = split.advance(ns(2),{part,32});
    expect_events(part,backwards.size(),{EventKind::Marker,EventKind::Repeated,EventKind::Reversed,EventKind::Updated});
    expect_markers(part,backwards.size(),{4});
    require(split.position().phase == PlaybackPhase::Delayed && split.position().iteration == 0 &&
            split.position().direction == Direction::Reverse, "retracing enters prior hold and reverses once");
    require(split.advance(ns(2),{part,32}).size() == 1, "leaving reverse hold does not recross shared turn");
    const PlaybackPolicy no_delay{ns(2),ns(6),{},{},3,LoopMode::PingPong};
    auto turn = TimelinePlayer::create(timeline.definition(),no_delay).value();
    require(turn.play({part,32}) && turn.advance(ns(4),{part,32}) &&
            turn.position().direction == Direction::Reverse, "exact ping-pong turn reached");
    require(turn.set_rate(-1.0,{part,32}).size() == 1 && part[0].kind == EventKind::Reversed &&
            turn.position().direction == Direction::Reverse && turn.position().local_time == ns(6),
            "physical reversal at turn retains effective next local motion and sample");
    require(turn.advance(ns(1),{part,32}).size() == 1 && turn.position().local_time == ns(5) &&
            turn.position().direction == Direction::Reverse, "turn retrace excludes departure");
    auto zero = TimelinePlayer::create(timeline.definition(),no_delay).value();
    require(zero.set_rate(0.0) && zero.play({part,32}) && !zero.set_rate(-1.0,{}) &&
            zero.rate().is_zero() && zero.orientation() == Direction::Forward,
            "zero-rate repeated startup reversal is transactional");
    require(zero.set_rate(-1.0,{part,32}).size() == 1 && zero.advance(ns(1),{part,32}).size() == 2 &&
            zero.state() == PlayerState::Completed && zero.position().local_time == ns(2),
            "zero-to-negative repeated startup settles at original range start");
}

void test_atomicity_seek_finish() {
    auto timeline = marked_timeline();
    const auto handle = timeline.channel<double>(ChannelId::compact(77)).value();
    const PlaybackPolicy policy{ns(2),ns(6),{},{},3};
    auto player = TimelinePlayer::create(timeline.definition(),policy).value();
    Event events[32]{};
    const EventBuffer buffer{events,32};
    events[0].kind = EventKind::Cancelled;
    auto rejected = player.play({events,1});
    require(!rejected && rejected.required_capacity() == 2 && rejected.size() == 0 &&
            events[0].kind == EventKind::Cancelled && player.state() == PlayerState::Idle &&
            !player.current_sample().has_valid_sample(), "activation capacity failure preserves everything");
    require(player.play(buffer).size() == 2, "retry activation");
    require(player.set_rate(0.5) && player.advance(ns(1),buffer).size() == 1,
            "retain fractional carry before capacity failure");
    const auto before = player.coordinate();
    const auto previous = events[0];
    rejected = player.advance(ns(7),{events,1});
    require(!rejected && rejected.required_capacity() == 6 && player.coordinate() == before &&
            player.current_sample().read(handle).value() == 2 && events[0].kind == previous.kind &&
            events[0].coordinate == previous.coordinate, "advance rejection preserves carry, sample, output and state");
    require(player.advance(ns(7),buffer).size() == 6 && player.position().iteration == 1,
            "advance retry delivers complete batch");
    const auto before_seek = player.coordinate();
    rejected = player.seek(ns(6),2,SeekMode::Traverse,{});
    require(!rejected && rejected.error() == ErrorCode::EventCapacityExceeded && player.coordinate() == before_seek,
            "traversing Seek capacity failure");
    const auto sought = player.seek(ns(6),2,SeekMode::Traverse,buffer);
    expect_markers(events,sought.size(),{2,3,4,1,2,3,4});
    require(player.state() == PlayerState::Playing && player.position().phase == PlaybackPhase::Active &&
            player.current_sample().read(handle).value() == 6, "seek selects sample without natural completion");
    require(player.seek(ns(2),0) && player.position().iteration == 0 && player.coordinate().remainder == 0,
            "silent seek clears carry");
    const auto before_finish = player.coordinate();
    rejected = player.finish({events,1},FinishMode::TraverseMarkers);
    require(!rejected && rejected.required_capacity() == 14 && player.coordinate() == before_finish &&
            player.state() == PlayerState::Playing && player.current_sample().read(handle).value() == 2,
            "forced finish capacity failure leaves traversal alive");
    require(player.cancel(buffer).size() == 1 && events[0].kind == EventKind::Cancelled &&
            events[0].marker == nullptr && player.current_sample().read(handle).value() == 2,
            "cancel after rejected finish never traverses remaining Markers");
    require(player.restart(buffer) && player.finish(buffer,FinishMode::TraverseMarkers).size() == 14 &&
            events[13].kind == EventKind::Completed && events[13].completion == CompletionReason::Forced &&
            player.current_sample().read(handle).value() == 6, "forced finish retry delivers traversal then completion");
    require(player.restart(buffer) && player.finish({events,1},FinishMode::SkipMarkers).size() == 1 &&
            events[0].kind == EventKind::Completed && events[0].completion == CompletionReason::Forced,
            "skip finish emits only forced completion");
    require(player.set_range(ns(3),ns(5)) && player.state() == PlayerState::Idle &&
            player.position().local_time == ns(5) && player.current_sample().read(handle).value() == 5,
            "inactive policy change clamps to new idle preview");
    require(player.play(buffer) && !player.set_range(ns(1),ns(7)) &&
            player.policy().start == ns(3), "active range change rejected transactionally");
    require(player.seek(ns(3)) && player.seek_transport(ns(1)) &&
            player.position().local_time == ns(4), "seek exact local and transport coordinates");
    require(!player.seek(ns(2)) && !player.seek_transport(ns(-1)), "seek bounds checked");

    auto infinite_policy = policy;
    infinite_policy.iterations = 0;
    auto infinite = TimelinePlayer::create(timeline.definition(),infinite_policy).value();
    require(infinite.play(buffer) && !infinite.finish(buffer) && infinite.state() == PlayerState::Playing,
            "infinite natural-end finish rejected");
    rejected = infinite.finish({events,1},FinishMode::TraverseMarkers,2);
    require(!rejected && rejected.required_capacity() == 14 && infinite.position().iteration == 0,
            "infinite explicit finish preflights bounded traversal");
    const auto finished = infinite.finish(buffer,FinishMode::TraverseMarkers,2);
    expect_markers(events,finished.size(),{2,3,4,1,2,3,4,1,2,3,4});
    require(finished.size() == 14 && infinite.position().iteration == 2 &&
            infinite.position().local_time == ns(6) && infinite.coordinate().whole == ns(12),
            "explicit infinite terminal iteration excludes next wrap start");
    require(infinite.restart(buffer) && infinite.advance(ns(9),buffer) &&
            !infinite.finish(buffer,FinishMode::SkipMarkers,0), "terminal behind current traversal rejected");
    require(infinite.set_rate(-1.0,buffer) &&
            infinite.finish(buffer,FinishMode::TraverseMarkers,1).size() == 7 &&
            infinite.position().iteration == 1 && infinite.position().local_time == ns(2),
            "reverse explicit finish selects iteration start without crossing next lower wrap");
}

void test_selected_wrap_sides() {
    const auto timeline = marked_timeline();
    const auto channel = timeline.channel<double>(ChannelId::compact(77)).value();
    const PlaybackPolicy policy{ns(2), ns(6), {}, {}, 2};
    Event events[32]{};
    const EventBuffer output{events, 32};
    for (auto orientation : {Direction::Forward, Direction::Reverse}) {
        const auto sign = orientation == Direction::Forward ? 1 : -1;
        const auto start = orientation == Direction::Forward ? ns(2) : ns(6);
        const auto end = orientation == Direction::Forward ? ns(6) : ns(2);
        const auto start_marker = orientation == Direction::Forward ? 1u : 4u;
        const auto end_marker = orientation == Direction::Forward ? 4u : 1u;
        auto player = TimelinePlayer::create(timeline.definition(), policy).value();
        const auto at = [&](std::uint64_t iteration, Time local, ScaledCoordinate coordinate, PlayerState state) {
            require(player.position().iteration == iteration && player.position().local_time == local &&
                    player.coordinate() == coordinate && player.current_sample().read(channel).value() == local.nanoseconds() &&
                    player.state() == state, "selected logical position, sample, coordinate and status");
        };
        const ScaledCoordinate wrap{ns(sign * 4), 0};
        require(player.set_rate(sign) && player.play(output) && player.advance(ns(4), output), "arrive at canonical wrap");
        at(1, start, wrap, PlayerState::Playing);
        const auto sentinel = events[0];
        for (auto mode : {FinishMode::TraverseMarkers, FinishMode::SkipMarkers}) {
            const auto rejected = player.finish(output, mode, 0);
            require(!rejected && rejected.error() == ErrorCode::InvalidArgument &&
                    events[0].kind == sentinel.kind && events[0].coordinate == sentinel.coordinate,
                    "Finish cannot move behind the selected side at equal coordinate");
            at(1, start, wrap, PlayerState::Playing);
        }
        require(player.restart(output) && player.seek(end, 0), "select departing side silently");
        at(0, end, wrap, PlayerState::Playing);
        require(player.seek(end, 0, SeekMode::Traverse, output).size() == 0, "same-side traversal is silent");
        const auto seek_sentinel = events[0];
        const auto rejected_seek = player.seek(start, 1, SeekMode::Traverse, {events, 1});
        require(!rejected_seek && rejected_seek.required_capacity() == 2 &&
                events[0].kind == seek_sentinel.kind && events[0].coordinate == seek_sentinel.coordinate,
                "cross-side Seek preflight counts both events and preserves output");
        at(0, end, wrap, PlayerState::Playing);
        auto batch = player.seek(start, 1, SeekMode::Traverse, output);
        expect_events(events, batch.size(), {EventKind::Repeated, EventKind::Marker});
        expect_markers(events, batch.size(), {start_marker});
        require(events[0].position.iteration == 1 && events[1].position.iteration == 1 &&
                events[0].coordinate == wrap && events[1].coordinate == wrap, "arriving side owns wrap observations");
        at(1, start, wrap, PlayerState::Playing);
        batch = player.seek(end, 0, SeekMode::Traverse, output);
        expect_events(events, batch.size(), {EventKind::Repeated, EventKind::Marker});
        expect_markers(events, batch.size(), {end_marker});
        at(0, end, wrap, PlayerState::Playing);
        require(bool(player.set_rate(sign * 0.5)), "fractional forward rate");
        const auto advance_sentinel = std::array<Event, 2>{events[0], events[1]};
        const auto rejected_advance = player.advance(ns(1), {events, 2});
        require(!rejected_advance && rejected_advance.required_capacity() == 3 &&
                player.rate().to_double() == sign * 0.5 &&
                events[0].kind == advance_sentinel[0].kind && events[0].coordinate == advance_sentinel[0].coordinate &&
                events[1].kind == advance_sentinel[1].kind && events[1].marker == advance_sentinel[1].marker,
                "fractional Advance preflight includes wrap and preserves output");
        at(0, end, wrap, PlayerState::Playing);
        batch = player.advance(ns(1), output);
        expect_events(events, batch.size(), {EventKind::Repeated, EventKind::Marker, EventKind::Updated});
        expect_markers(events, batch.size(), {start_marker});
        require(player.position().iteration == 1 && player.coordinate().remainder != 0 &&
                player.state() == PlayerState::Playing, "fractional movement crosses wrap once");
        const auto fractional = player.coordinate();
        const auto fractional_sample = player.current_sample().read(channel).value();
        const auto fractional_rejection = player.seek(end, 0, SeekMode::Traverse, {});
        require(!fractional_rejection && fractional_rejection.required_capacity() == 3 &&
                player.coordinate() == fractional && player.current_sample().read(channel).value() == fractional_sample &&
                player.rate().to_double() == sign * 0.5 && player.state() == PlayerState::Playing,
                "cross-wrap Seek failure preserves existing fractional carry");
        batch = player.advance(ns(1), output);
        expect_events(events, batch.size(), {EventKind::Updated});
        at(1, ns(start.nanoseconds() + sign), {ns(sign * 5), 0}, PlayerState::Playing);
        require(player.seek(start, 1) && player.set_rate(-sign, output), "reverse at selected arriving side");
        at(1, start, wrap, PlayerState::Playing);
        batch = player.finish(output, FinishMode::TraverseMarkers, 1);
        expect_events(events, batch.size(), {EventKind::Completed});
        require(player.state() == PlayerState::Completed && player.position().iteration == 1,
                "valid selected-side Finish settles without relocation");

        require(player.set_rate(sign) && player.restart(output) && player.seek(start, 1) &&
                player.set_rate(-sign, output), "reverse from arriving side");
        batch = player.advance(ns(1), output);
        expect_events(events, batch.size(), {EventKind::Repeated, EventKind::Marker, EventKind::Updated});
        expect_markers(events, batch.size(), {end_marker});
        at(0, ns(end.nanoseconds() - sign), {ns(sign * 3), 0}, PlayerState::Playing);
        require(bool(player.seek(end, 0)), "select prior side");
        require(!player.finish(output, FinishMode::TraverseMarkers, 1), "reverse Finish behind logical side rejected");
        at(0, end, wrap, PlayerState::Playing);
        require(bool(player.set_rate(sign, output)), "reverse back at prior side");
        const auto finish_sentinel = events[0];
        const auto rejected_finish = player.finish({events, 1}, FinishMode::TraverseMarkers, 1);
        require(!rejected_finish && rejected_finish.required_capacity() == 6 &&
                player.rate().to_double() == sign && events[0].kind == finish_sentinel.kind &&
                events[0].coordinate == finish_sentinel.coordinate, "Finish counts departure wrap and preserves output");
        at(0, end, wrap, PlayerState::Playing);
        batch = player.finish(output, FinishMode::TraverseMarkers, 1);
        expect_events(events, batch.size(), {EventKind::Repeated, EventKind::Marker, EventKind::Marker,
                    EventKind::Marker, EventKind::Marker, EventKind::Completed});
        require(events[5].completion == CompletionReason::Forced, "forced completion after wrap observations");
        at(1, end, {ns(sign * 8), 0}, PlayerState::Completed);

        require(player.restart(output) && player.seek(end, 0), "select prior terminal");
        batch = player.finish(output, FinishMode::TraverseMarkers, 0);
        expect_events(events, batch.size(), {EventKind::Completed});
        at(0, end, wrap, PlayerState::Completed);
        require(player.restart(output) && player.seek(end, 0), "select prior terminal before canonical Seek");
        batch = player.seek_transport(wrap.whole, SeekMode::Traverse, output);
        expect_events(events, batch.size(), {EventKind::Repeated, EventKind::Marker});
        expect_markers(events, batch.size(), {start_marker});
        at(1, start, wrap, PlayerState::Playing);
        MarkerCrossing pure[8]{};
        const auto coordinate_only = playback_crossings(timeline.marker_track(), policy,
            {wrap, wrap, orientation}, {pure, 8});
        require(coordinate_only && coordinate_only.size() == 0, "pure coordinate-only equality remains empty");
    }
}

void test_zero_length_and_huge_capacity() {
    const auto timeline = marked_timeline();
    Event events[32]{};
    const EventBuffer buffer{events,32};
    PlaybackPolicy policy{ns(4),ns(4),{},{},3};
    auto instant = TimelinePlayer::create(timeline.definition(),policy).value();
    auto batch = instant.play(buffer);
    expect_events(events,batch.size(),{EventKind::Started,EventKind::Marker,EventKind::Marker,
        EventKind::Repeated,EventKind::Marker,EventKind::Marker,
        EventKind::Repeated,EventKind::Marker,EventKind::Marker});
    require(events[0].position.iteration == 0 && instant.position().iteration == 2,
            "coincident instant activations bounded and ordered");
    require(instant.advance(ns(0),buffer).size() == 2 && instant.state() == PlayerState::Completed &&
            instant.position().progress == 1, "instant finite schedule settles on zero advance");
    require(instant.restart(buffer) && instant.seek(ns(4), 0), "select first coincident instant");
    batch = instant.seek(ns(4), 2, SeekMode::Traverse, buffer);
    expect_events(events, batch.size(), {EventKind::Repeated, EventKind::Marker, EventKind::Marker,
        EventKind::Repeated, EventKind::Marker, EventKind::Marker});
    require(instant.position().iteration == 2 && instant.coordinate().whole == ns(0),
            "explicit coincident instant seek observes only later iterations");
    batch = instant.seek(ns(4), 0, SeekMode::Traverse, buffer);
    expect_events(events, batch.size(), {EventKind::Repeated, EventKind::Marker, EventKind::Marker,
        EventKind::Repeated, EventKind::Marker, EventKind::Marker});
    require(instant.position().iteration == 0, "explicit instant retraversal observes earlier iterations");
    policy.initial_delay = duration_ns(2);
    policy.repeat_delay = duration_ns(3);
    auto delayed = TimelinePlayer::create(timeline.definition(),policy).value();
    require(delayed.play(buffer).size() == 1 && delayed.position().progress == 0 &&
            delayed.advance(ns(2),buffer).size() == 3 && delayed.position().progress == 1 &&
            delayed.advance(ns(3),buffer).size() == 4 && delayed.position().iteration == 1 &&
            delayed.advance(ns(3),buffer).size() == 5 && delayed.state() == PlayerState::Completed,
            "zero-duration finite delayed repeats progress and complete exactly");
    policy.iterations = 0;
    require(!TimelinePlayer::create(timeline.definition(),policy), "zero-duration infinite policy rejected");
    policy = {ns(4),ns(4),{},{},std::numeric_limits<std::uint64_t>::max()};
    auto huge = TimelinePlayer::create(timeline.definition(),policy).value();
    require(huge.play({}).error() == ErrorCode::EventCountOverflow && huge.state() == PlayerState::Idle,
            "coincident repeat overflow never partially activates");

    const auto definition = TypedDefinition<double>::from(Tween<double>::create(0,8,duration_ns(8)).value()).value();
    policy = {ns(2),ns(6),{},{},0};
    auto empty = Player<TypedDefinition<double>>::create(definition,policy).value();
    require(empty.play(buffer).size() == 1, "marker-free infinite starts");
    auto rejected = empty.advance(ns(4000000000000LL),{events,1});
    if (std::numeric_limits<std::size_t>::max() > 1000000000000ULL)
        require(!rejected && rejected.required_capacity() == 1000000000001ULL,
                "huge marker-free Player counts Repeated arithmetically");
    else
        require(!rejected && rejected.error() == ErrorCode::EventCountOverflow, "huge Player count overflow");
    require(empty.position().iteration == 0 && empty.coordinate().whole == Time::zero() &&
            empty.current_sample().value() == 2, "huge rejection retains initial state");
    require(empty.finish({events,1},FinishMode::SkipMarkers,1000000000000ULL).size() == 1 &&
            empty.position().iteration == 1000000000000ULL && empty.position().local_time == ns(6),
            "huge explicit skip finish requires no iteration traversal");
    require(empty.restart(buffer) && empty.seek_transport(Time::max()) &&
            empty.advance(ns(1),buffer).error() == ErrorCode::TimeOverflow &&
            empty.coordinate().whole == Time::max(), "infinite coordinate overflow transactional");
}

void test_marker_sample_failure() {
    TimelineBuilder builder;
    auto definition = TypedDefinition<int>::from_sampler(duration_ns(8),[](Time time) {
        return time == ns(6) ? Sample<int>::failure(ErrorCode::InvalidArgument,"deliberate sample failure")
                             : Sample<int>::present(static_cast<int>(time.nanoseconds()));
    }).value();
    require(builder.add(ChannelId::compact(1),Time::zero(),definition).has_value(), "failing sample definition");
    require(builder.add_marker(Marker(ns(4),MarkerId::compact(1))).has_value(), "sample failure Marker");
    auto timeline = builder.build().value();
    auto player = TimelinePlayer::create(timeline.definition(),PlaybackPolicy{ns(2),ns(6),{},{},1}).value();
    auto handle = timeline.channel<int>(ChannelId::compact(1)).value();
    Event events[8]{};
    require(static_cast<bool>(player.play({events,8})), "start sample transaction");
    const auto old = events[0];
    const auto failed = player.advance(ns(4),{events,8});
    require(!failed && failed.error() == ErrorCode::InvalidArgument && failed.size() == 0 &&
            events[0].kind == old.kind && events[0].coordinate == old.coordinate &&
            player.state() == PlayerState::Playing && player.current_sample().read(handle).value() == 2,
            "sampling failure after traversal preflight publishes no Marker or lifecycle events");
    require(player.advance(ns(2),{events,8}).size() == 2 && events[0].kind == EventKind::Marker,
            "retry from preserved state reaches Marker");
}
} // namespace

int main() {
    if (BuildConfig::strict_enforced)
        require(!BuildConfig::rtti_enabled && !BuildConfig::exceptions_enabled &&
                !twink_build_info().rtti_enabled && !twink_build_info().exceptions_enabled,
                "full traversal compiled strictly");
    test_mapping_parity();
    test_wrap_and_retrace();
    test_ping_pong_partition();
    test_atomicity_seek_finish();
    test_selected_wrap_sides();
    test_zero_length_and_huge_capacity();
    test_marker_sample_failure();
    std::cout << "twink_playback_player_tests passed\n";
}
