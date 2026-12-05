// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#include <chrono>
#include <cmath>
#include <iomanip>
#include <iostream>

#include <twink/math.hpp>

int main() {
    const auto interval = twink::Duration::from_chrono(std::chrono::milliseconds(20));
    auto damped = twink::DampedValue<double>::from_half_life(0.0, 0.15, 0.001);
    auto smooth = twink::SmoothDamp<double>::create(0.0, 0.12, 3.0, twink::SettlingTolerance{0.001, 0.001});
    auto spring = twink::Spring<double>::from_natural_frequency(0.0, 10.0, 0.65,
                                                                twink::SettlingTolerance{0.001, 0.001});
    if (!interval || !damped || !smooth || !spring) {
        return 1;
    }

    std::cout << "seconds\ttarget\tdamped\tsmooth\tspring\n" << std::fixed << std::setprecision(3);
    for (int frame = 1; frame <= 180; ++frame) {
        const auto delta = interval.value();
        const double elapsed = frame * delta.to_seconds();
        const double target = elapsed < 2.0 ? std::sin(3.0 * elapsed) : 0.0;
        if (!damped.value().update(target, delta) ||
            !smooth.value().update(target, delta) ||
            !spring.value().update(target, delta)) {
            return 1;
        }
        if (frame % 10 == 0) {
            std::cout << elapsed << '\t' << target << '\t' << damped.value().value()
                      << '\t' << smooth.value().value() << '\t' << spring.value().value() << '\n';
        }
    }
}
