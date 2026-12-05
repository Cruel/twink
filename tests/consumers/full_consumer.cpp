// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

// Standalone consumer linking the full twink::twink target (buildable shell until
// playback lands in #10-#13).

#include <chrono>
#include <iostream>

#include <twink/twink.hpp>

#include "../test_helpers.hpp"

int main() {
    using twink::Duration;
    using twink::Easing;
    using twink::EasingPreset;
    using twink::Time;
    using twink::Tween;
    using twink_test::require;
    using twink_test::require_near;

    const auto math_info = twink::math_build_info();
    const auto eval_info = twink::evaluation_build_info();
    const auto full_info = twink::twink_build_info();
    require(full_info.cxx_standard >= 201703L, "twink::twink C++17+");
    if (twink::BuildConfig::strict_enforced) {
        require(math_info.strict_enforced && eval_info.strict_enforced && full_info.strict_enforced,
                "all component archives compiled strictly");
        require(!full_info.rtti_enabled && !full_info.exceptions_enabled,
                "twink::twink archive no-RTTI no-exceptions");
        require(!twink::BuildConfig::rtti_enabled && !twink::BuildConfig::exceptions_enabled,
                "full consumer no-RTTI no-exceptions");
    }

    const auto dur = Duration::from_chrono(std::chrono::milliseconds(500)).value();
    const auto tween = Tween<double>::create(0.0, 100.0, dur, Easing(EasingPreset::QuadOut)).value();
    const auto sample = tween.sample(Time::from_chrono(std::chrono::milliseconds(250)).value());
    require(sample.is_present(), "sample present");
    require_near(sample.value(), 75.0, 1e-14, "QuadOut(0.5) * 100 == 75");

    std::cout << "twink_full_consumer passed\n";
    return 0;
}
