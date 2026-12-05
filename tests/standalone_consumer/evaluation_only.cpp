// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#include <chrono>
#include <cmath>
#include <iostream>

#include <twink/evaluation.hpp>

int main() {
    const auto info = twink::evaluation_build_info();
    if (!info.strict_enforced || info.rtti_enabled || info.exceptions_enabled || info.cxx_standard != 201703L) {
        std::cerr << "twink::evaluation archive did not satisfy strict C++17/no-RTTI/no-exceptions.\n";
        return 1;
    }
    if (!twink::BuildConfig::strict_enforced || twink::BuildConfig::rtti_enabled ||
        twink::BuildConfig::exceptions_enabled || twink::BuildConfig::cxx_standard != 201703L) {
        std::cerr << "Standalone evaluation consumer did not satisfy strict C++17/no-RTTI/no-exceptions.\n";
        return 1;
    }

    const auto tween = twink::Tween<double>::create(0.0, 10.0, std::chrono::seconds(1));
    if (!tween) {
        return 1;
    }
    const auto mid = tween.value().sample(twink::Time::from_seconds(0.5).value());
    if (!mid.is_present() || std::fabs(mid.value() - 5.0) > 1e-14) {
        return 1;
    }

    std::cout << "standalone_evaluation_consumer passed\n";
    return 0;
}
