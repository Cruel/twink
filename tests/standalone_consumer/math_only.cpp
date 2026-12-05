// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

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

    std::cout << "standalone_math_consumer passed\n";
    return 0;
}
