// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#include <twink/evaluation.hpp>

#include <chrono>
#include <iostream>

int main() {
    using namespace std::chrono_literals;
    using namespace twink;

    KeyframeTrackBuilder<double> gain;
    gain.keys() = {{Time::from_chrono(100ms).value(), 0.0, KeyframeSegment::Linear, EasingPreset::QuadIn},
                   {Time::from_chrono(500ms).value(), 1.0, KeyframeSegment::Step},
                   {Time::from_chrono(800ms).value(), 0.25}};
    gain.set_duration(Duration::from_chrono(1s).value());
    gain.set_extrapolation(KeyframeExtrapolation::NoContribution, KeyframeExtrapolation::Hold);
    const auto original = gain.build();
    if (!original) {
        std::cerr << original.error().message << '\n';
        return 1;
    }

    // An editor can revise the draft and keep sampling the previous snapshot.
    gain.keys()[1].value = 0.75;
    const auto revised = gain.build();
    if (!revised) {
        std::cerr << revised.error().message << '\n';
        return 1;
    }

    for (auto playhead : {950ms, 300ms, 500ms, 50ms, 799ms, 800ms}) {
        const auto time = Time::from_chrono(playhead).value();
        const auto before = original.value().sample(time);
        const auto after = revised.value().sample(time);
        if (before.is_error() || after.is_error()) {
            std::cerr << (before.is_error() ? before.error().message : after.error().message) << '\n';
            return 1;
        }

        std::cout << playhead.count() << " ms";
        if (before.is_present() && after.is_present()) {
            std::cout << "  original " << before.value() << "  revised " << after.value() << '\n';
        } else {
            std::cout << "  no contribution\n";
        }
    }
}
