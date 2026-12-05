// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#include <chrono>
#include <initializer_list>
#include <iostream>

#include <twink/evaluation.hpp>

int main() {
    using namespace std::chrono_literals;
    using twink::Duration;
    using twink::Time;

    const auto duration = Duration::from_chrono(1300ms).value();
    const auto period = Duration::from_chrono(800ms).value();
    const auto phase = Time::from_chrono(200ms).value();
    const auto sine = twink::make_sine(2.0, 0.5, period, phase, duration);
    const auto squared_time = twink::make_procedural<double>(duration, [](Time time) noexcept {
        const double seconds = time.to_seconds();
        return seconds * seconds;
    }, twink::ProceduralExtrapolation::Absent);
    if (!sine || !squared_time) {
        std::cerr << "Could not create the procedural definitions.\n";
        return 1;
    }

    for (const auto query : {1300ms, 0ms, 250ms, 1500ms, -100ms}) {
        const auto time = Time::from_chrono(query).value();
        const auto wave = sine.value().sample(time);
        const auto square = squared_time.value().sample(time);
        if (!wave.is_present() || square.is_error()) {
            std::cerr << "Procedural sampling failed.\n";
            return 1;
        }

        std::cout << query.count() << " ms: sine = " << wave.value() << ", squared time = ";
        if (square.is_present()) {
            std::cout << square.value();
        } else {
            std::cout << "absent";
        }
        std::cout << '\n';
    }
}
