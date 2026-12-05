// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT
#include <array>
#include <limits>
#include <vector>
#include <twink/evaluation.hpp>
#include "test_helpers.hpp"
#include "consumers/playback_mapping_cases.hpp"

using namespace twink;
using namespace twink::evaluation;
using namespace twink_test;

namespace {
constexpr auto half = std::uint32_t{1} << 31;
ScaledCoordinate at(std::int64_t whole, std::uint32_t fraction = 0) { return {ns(whole), fraction}; }

void test_mapper() {
    for (const auto& fixture : playback_mapping_cases) {
        const auto rate = FixedRate::from_double(fixture.orientation == Direction::Forward ? 0.5 : -0.5).value();
        ScaledCoordinate coordinate;
        require(advance_coordinate(coordinate, ns(fixture.delta), rate).has_value(), "scale fixture exactly once");
        const auto mapped = map_playback(repeated_policy(fixture.loop), coordinate, fixture.orientation,
                                         fixture.orientation);
        require(mapped && mapped.value().local_time == ns(fixture.local) &&
                mapped.value().iteration == fixture.iteration && mapped.value().direction == fixture.direction &&
                mapped.value().phase == fixture.phase && mapped.value().progress == (fixture.local - 2) / 4.0,
                "pure mapping fixture");
    }
    auto policy = repeated_policy(LoopMode::Repeat);
    auto mapped = map_playback(policy, at(9), Direction::Forward, Direction::Reverse);
    require(mapped && mapped.value().local_time == ns(6) && mapped.value().iteration == 0 &&
            mapped.value().phase == PlaybackPhase::Delayed && mapped.value().direction == Direction::Reverse,
            "reverse enters prior hold at wrap boundary");
    policy.iterations = 0;
    policy.initial_delay = policy.repeat_delay = Duration::zero();
    mapped = map_playback(policy, at(8000000000000000000LL), Direction::Forward, Direction::Forward);
    require(mapped && mapped.value().iteration == 2000000000000000000ULL &&
            mapped.value().local_time == ns(2), "huge iteration maps without enumeration");
    require(map_playback(policy, {Time::min(), 0}, Direction::Reverse, Direction::Reverse).error() ==
            ErrorCode::TimeOverflow, "infinite reverse overflow");
    policy.iterations = std::numeric_limits<std::uint64_t>::max();
    require(policy.validate().error() == ErrorCode::TimeOverflow, "finite schedule overflow");
    policy = {ns(2), ns(2), duration_ns(3), duration_ns(2), 3};
    require(map_playback(policy, at(4), Direction::Forward, Direction::Forward).value().progress == 1,
            "repeat delay after initial instant retains progress one");
    policy.iterations = 0;
    require(!policy.validate(), "infinite zero-length repeat rejected");
}

void check_ids(const MarkerCrossing* events, std::size_t count, std::initializer_list<std::uint64_t> ids) {
    require(count == ids.size(), "crossing count");
    auto i = std::size_t{0};
    for (auto id : ids) {
        require(events[i].marker && events[i].marker->id() == MarkerId::compact(id) &&
                events[i].marker->time() == events[i].position.local_time, "crossing identity and local timestamp");
        ++i;
    }
}

void test_crossings() {
    const auto track = playback_markers();
    PlaybackPolicy policy{ns(2), ns(6), {}, {}, 3};
    MarkerCrossing output[20]{};
    const MarkerCrossingBuffer buffer{output, 20};
    auto batch = playback_crossings(track, policy, {at(0), at(12), Direction::Forward, true}, buffer);
    require(static_cast<bool>(batch), "forward wrap query");
    check_ids(output, batch.size(), {1,2,3,4,1,2,3,4,1,2,3,4});
    require(output[3].transport_time == ns(4) && output[4].transport_time == ns(4) &&
            output[3].position.iteration == 0 && output[4].position.iteration == 1 &&
            *output[1].marker->payload<int>() == 42, "zero-delay wrap departing terminal before arriving start");
    batch = playback_crossings(track, policy, {at(12), at(0)}, buffer);
    require(static_cast<bool>(batch), "retracing wrap query");
    check_ids(output, batch.size(), {2,3,1,4,2,3,1,4,2,3,1});
    require(output[2].position.iteration == 2 && output[3].position.iteration == 1 &&
            output[2].transport_time == ns(8) && output[3].transport_time == ns(8) &&
            output[0].position.direction == Direction::Reverse, "reverse shared wrap authored ordering");
    batch = playback_crossings(track, policy, {at(0), at(-12), Direction::Reverse, true}, buffer);
    require(static_cast<bool>(batch), "negative initial orientation wrap");
    check_ids(output, batch.size(), {4,2,3,1,4,2,3,1,4,2,3,1});
    require(output[0].position.direction == Direction::Reverse && output[3].transport_time == ns(-4),
            "negative orientation uses signed transport coordinate");

    policy = repeated_policy(LoopMode::PingPong);
    batch = playback_crossings(track, policy, {at(0), at(19)}, buffer);
    require(static_cast<bool>(batch), "delayed ping-pong query");
    check_ids(output, batch.size(), {1,2,3,4,2,3,1,2,3,4});
    require(output[0].transport_time == ns(3) && output[3].transport_time == ns(7) &&
            output[4].transport_time == ns(11) && output[4].position.direction == Direction::Reverse,
            "turn visits shared endpoint once and honors delay");
    const auto full_count = batch.size();
    std::array<MarkerCrossing,20> expected{};
    std::copy_n(output, full_count, expected.begin());
    auto previous = at(0);
    auto count = std::size_t{0};
    for (int i = 1; i <= 19; ++i) {
        const auto part = playback_crossings(track, policy, {previous, at(i)},
                                             {output + count, 20 - count});
        require(static_cast<bool>(part), "partition query");
        count += part.size();
        previous = at(i);
    }
    require(count == full_count, "partitioned crossing count equals whole");
    for (std::size_t i = 0; i < count; ++i)
        require(output[i].marker == expected[i].marker &&
                output[i].transport_time == expected[i].transport_time &&
                output[i].position.iteration == expected[i].position.iteration, "partitioned crossing order");
    batch = playback_crossings(track, policy, {at(19), at(0)}, buffer);
    require(static_cast<bool>(batch), "reverse ping-pong query");
    check_ids(output, batch.size(), {2,3,1,2,3,4,2,3,1});
    require(output[2].transport_time == ns(15) && output[2].position.iteration == 2 &&
            output[5].transport_time == ns(9), "reverse shared turns observed at entry into hold");
    batch = playback_crossings(track, policy, {at(8), at(7)}, buffer);
    require(batch && batch.size() == 0, "no recross on leaving delay hold backward");
    batch = playback_crossings(track, policy, {at(4, half), at(5)}, buffer);
    require(batch && batch.size() == 2, "fractional crossing arrival at exact tick");
    batch = playback_crossings(track, policy, {at(5), at(4, half)}, buffer);
    require(batch && batch.size() == 0, "fractional crossing excludes exact departure");
    policy.loop = LoopMode::Repeat;
    batch = playback_crossings(track, policy, {at(10), at(8)}, buffer);
    require(static_cast<bool>(batch), "reverse delayed wrap");
    check_ids(output, batch.size(), {1,4});
    require(output[0].transport_time == ns(9) && output[1].transport_time == ns(9),
            "reverse wrap enters prior terminal hold at shared activation");
}

void test_bounded_queries() {
    const auto track = playback_markers();
    PlaybackPolicy policy{ns(2), ns(6), {}, {}, 0};
    MarkerCrossing storage[1]{{&track.markers()[0]}};
    const auto old = storage[0].marker;
    auto batch = playback_crossings(track, policy, {at(0), at(4000000000000LL)}, {storage, 1});
    if (std::numeric_limits<std::size_t>::max() >= 4000000000000ULL)
        require(!batch && batch.error() == ErrorCode::EventCapacityExceeded &&
                batch.required_capacity() == 4000000000000ULL && batch.size() == 0, "arithmetic exact huge count");
    else
        require(!batch && batch.error() == ErrorCode::EventCountOverflow, "huge count overflow on narrow size_t");
    require(storage[0].marker == old, "rejected crossing leaves output untouched");
    const auto outside = MarkerTrack::create({Marker(ns(8), MarkerId::compact(5))}).value();
    batch = playback_crossings(outside, policy, {at(0), {Time::max(),0}}, {});
    require(batch && batch.size() == 0, "huge marker-free subrange returns immediately");
    const auto sparse = MarkerTrack::create({Marker(ns(4), MarkerId::compact(2))}).value();
    batch = playback_crossings(sparse, policy, {at(3999999999999LL), at(4000000000002LL)}, {storage,1});
    require(batch && batch.size() == 1 && storage[0].position.iteration == 1000000000000ULL,
            "sparse huge-coordinate query skips preceding iterations");
    policy = {ns(4),ns(4),{},{},std::numeric_limits<std::uint64_t>::max()};
    batch = playback_crossings(track, policy, {at(0),at(0),Direction::Forward,true}, {});
    require(!batch && batch.error() == ErrorCode::EventCountOverflow, "coincident repeat count overflow");
    policy.loop = LoopMode::PingPong;
    MarkerCrossing two[2]{};
    batch = playback_crossings(track, policy, {at(0),at(0),Direction::Forward,true}, {two,2});
    require(batch && batch.size() == 2, "zero-duration ping-pong shared turn counted once without scanning repeats");
}
} // namespace

int main() {
    require(evaluation_build_info().strict_enforced == BuildConfig::strict_enforced, "evaluation strict parity");
    if (BuildConfig::strict_enforced)
        require(!BuildConfig::rtti_enabled && !BuildConfig::exceptions_enabled &&
                !evaluation_build_info().rtti_enabled && !evaluation_build_info().exceptions_enabled,
                "evaluation-only traversal compiles without RTTI or exceptions");
    test_mapper();
    test_crossings();
    test_bounded_queries();
    std::cout << "twink_playback_evaluation_tests passed\n";
}
