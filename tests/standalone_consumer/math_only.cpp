// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#include <array>
#include <chrono>
#include <cmath>
#include <iostream>

#include <twink/math.hpp>

int main() {
    const auto info = twink::math_build_info();
    if (!info.strict_enforced || info.rtti_enabled || info.exceptions_enabled || info.cxx_standard != 201703L) {
        std::cerr << "twink::math archive did not satisfy strict C++17/no-RTTI/no-exceptions.\n";
        return 1;
    }
    if (!twink::BuildConfig::strict_enforced || twink::BuildConfig::rtti_enabled ||
        twink::BuildConfig::exceptions_enabled || twink::BuildConfig::cxx_standard != 201703L) {
        std::cerr << "Standalone math consumer did not satisfy strict C++17/no-RTTI/no-exceptions.\n";
        return 1;
    }

    const auto bezier = twink::CubicBezierEasing::create(0.0, 1.0, 0.0, 1.0);
    if (!bezier) {
        return 1;
    }
    const double y = bezier.value().evaluate(1e-15);
    if (std::fabs(y - 3e-5) > 1e-8) {
        std::cerr << "Unexpected cubic bezier inversion result: " << y << '\n';
        return 1;
    }

    using Vec = std::array<double, 2>;
    auto damped = twink::DampedValue<double>::from_half_life(0.0, 0.5);
    auto smooth = twink::SmoothDamp<Vec>::create({}, 0.5);
    auto spring = twink::Spring<Vec>::from_stiffness({}, 4.0, 1.0);
    const auto step = twink::Duration::from_chrono(std::chrono::milliseconds(500));
    if (!damped || !smooth || !spring || !step ||
        !damped.value().update(2.0, step.value()) ||
        !smooth.value().update({1.0, -1.0}, step.value()) ||
        !spring.value().update({1.0, -1.0}, step.value())) {
        std::cerr << "Math-only reactive update failed.\n";
        return 1;
    }
    if (!(std::abs(damped.value().value() - 1.0) <= 1e-14 &&
          std::abs(smooth.value().value()[0] - 0.26424111765711536) <= 1e-14 &&
          std::abs(spring.value().velocity()[1] + 0.73575888234288464) <= 1e-14)) {
        std::cerr << "Unexpected math-only reactive state.\n";
        return 1;
    }

    std::cout << "standalone_math_consumer passed\n";
    return 0;
}
