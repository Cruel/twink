// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#pragma once

#include <cmath>
#include <cstdlib>
#include <iostream>

namespace twink_test {

inline void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

inline void require_near(double actual, double expected, double tolerance, const char* message) {
    if (!std::isfinite(actual) || !std::isfinite(expected) || std::fabs(actual - expected) > tolerance) {
        std::cerr << "FAIL: " << message << " (actual=" << actual << ", expected=" << expected
                  << ", diff=" << std::fabs(actual - expected) << ", tol=" << tolerance << ")\n";
        std::exit(1);
    }
}

} // namespace twink_test
