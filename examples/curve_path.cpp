// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#include <array>
#include <chrono>
#include <iostream>

#include <twink/evaluation.hpp>

int main() {
    using namespace twink;
    using namespace std::chrono_literals;
    using Point = std::array<double, 2>;
    const auto time = [](auto t) { return Time::from_chrono(t).value(); };

    // Explicit nonuniform timing; flat tangents on both ends of each move.
    // The repeated value expresses move-hold-move without a specialized preset.
    KeyframeTrackBuilder<Point> builder;
    builder.keys() = {{time(0ms), {0, 0}, KeyframeSegment::CubicHermite},
                      {time(500ms), {3, 2}, KeyframeSegment::Step},
                      {time(900ms), {3, 2}, KeyframeSegment::CubicHermite},
                      {time(2s), {8, 0}}};
    for (auto& key : builder.keys()) {
        key.incoming.mode = key.outgoing.mode = TangentMode::Flat;
    }
    const auto track = builder.build();
    const auto path = WaypointPath<Point>::create({{0, 0}, {3, 2}, {8, 0}},
        Duration::from_chrono(2s).value(), WaypointInterpolation::CatmullRom);
    if (!track || !path) return 1;

    // Scrub in arbitrary order. The waypoint path allocates the same amount of
    // time to both adjacent pairs, regardless of their distance.
    for (auto t : {1500ms, 250ms, 700ms, 1000ms, 2000ms}) {
        const auto authored = track.value().sample(time(t));
        const auto waypoint = path.value().sample(time(t));
        if (!authored.is_present() || !waypoint.is_present()) return 1;
        const auto& a = authored.value();
        const auto& b = waypoint.value();
        std::cout << t.count() << " ms: authored (" << a[0] << ", " << a[1]
                  << "), waypoint (" << b[0] << ", " << b[1] << ")\n";
    }
    return 0;
}
