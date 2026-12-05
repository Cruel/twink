// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT
#pragma once

#include <array>
#include <cmath>
#include <twink/evaluation.hpp>

namespace twink_cert {
using namespace twink;
using namespace twink::evaluation;
using Vec = std::array<double, 2>;
inline Time ns(std::int64_t n) { return Time::from_nanoseconds(n); }
inline Duration dur(std::int64_t n) { return Duration::from_nanoseconds(n).value(); }
inline ChannelId gain() { return ChannelId::compact(1); }
inline ChannelId path() { return ChannelId::compact(2); }
inline ChannelId mode() { return ChannelId::compact(3); }

// One immutable heterogeneous snapshot shared by pure and managed consumers.
// Parallel sine, Catmull-Rom and discrete channels followed by a fade, with
// an explicit duration extending beyond authored content.
inline Result<Timeline> make_timeline() {
    TimelineBuilder tone, motion, toggle, tail, root;
    const auto sine = make_sine(2., 1., dur(8), ns(0), dur(8));
    const auto curve = WaypointPath<Vec>::create({Vec{0., 0.}, Vec{2., 4.}, Vec{4., 0.}},
        dur(8), WaypointInterpolation::CatmullRom);
    const auto discrete = Tween<bool, DiscreteInterpolation>::create(false, true, dur(8));
    const auto fade = Tween<double>::create(2., 0., dur(4));
    if (!sine || !curve || !discrete || !fade ||
        !tone.add(gain(), ns(0), sine.value()) || !motion.add(path(), ns(0), curve.value()) ||
        !toggle.add(mode(), ns(0), discrete.value()) || !tail.add(gain(), ns(0), fade.value()) ||
        !motion.add_marker(Marker::with_payload(ns(4), MarkerId::compact(1), 42)) ||
        !tail.add_marker(Marker(ns(4), MarkerId::compact(2))))
        return Result<Timeline>::err(ErrorCode::InvalidDefinition, "Integrated fixture authoring failed.");
    const auto parallel = TimelineBuilder::parallel({tone, motion, toggle});
    if (!parallel) return Result<Timeline>::err(parallel.error());
    const auto sequence = TimelineBuilder::sequence({parallel.value(), tail});
    if (!sequence) return Result<Timeline>::err(sequence.error());
    const auto placed = root.add_group(ns(0), sequence.value());
    if (!placed) return Result<Timeline>::err(placed.error());
    root.set_duration(dur(16));
    return root.build();
}

struct Expected {
    int time;
    double gain;
    Vec path;
    bool mode;
};

// Independent literal fixtures, queried out of order. At t=2 the cubic
// Catmull-Rom segment uses duplicated first control point (0,0).
inline constexpr Expected samples[] = {
    {16, 0., {4.,0.}, true},
    {2, 3., {0.875,2.25}, false},
    {8, 2., {4.,0.}, true},
    {0, 2., {0.,0.}, false},
    {10, 1., {4.,0.}, true},
    {4, 2., {2.,4.}, false},
    {12, 0., {4.,0.}, true},
};

inline bool matches(const EvaluationBuffer& buffer, const Timeline& timeline, const Expected& expected) {
    const auto g = buffer.read(timeline.channel<double>(gain()).value());
    const auto p = buffer.read(timeline.channel<Vec>(path()).value());
    const auto m = buffer.read(timeline.channel<bool>(mode()).value());
    return g.is_present() && p.is_present() && m.is_present() &&
        std::fabs(g.value() - expected.gain) < 1e-12 &&
        std::fabs(p.value()[0] - expected.path[0]) < 1e-12 &&
        std::fabs(p.value()[1] - expected.path[1]) < 1e-12 && m.value() == expected.mode;
}

inline bool pure_contract(const Timeline& timeline, EvaluationBuffer& buffer) {
    if (timeline.duration() != dur(16) || timeline.marker_track().markers().size() != 2) return false;
    for (const auto& expected : samples)
        if (!timeline.evaluate(ns(expected.time), buffer) || !matches(buffer, timeline, expected)) return false;
    const PlaybackPolicy policy{ns(0), ns(16), {}, {}, 2, LoopMode::PingPong};
    const auto mapped = map_playback(policy, {ns(20),0}, Direction::Forward, Direction::Forward);
    if (!mapped || mapped.value().local_time != ns(12) || mapped.value().iteration != 1 ||
        mapped.value().direction != Direction::Reverse || mapped.value().progress != .75) return false;
    MarkerCrossing crossings[3]{};
    const auto crossed = playback_crossings(timeline.marker_track(), policy,
        {{ns(0),0}, {ns(20),0}, Direction::Forward}, {crossings,3});
    return crossed && crossed.size() == 3 && crossings[0].transport_time == ns(4) &&
        crossings[1].transport_time == ns(12) && crossings[2].transport_time == ns(20) &&
        crossings[0].marker->payload<int>() && *crossings[0].marker->payload<int>() == 42;
}

} // namespace twink_cert
