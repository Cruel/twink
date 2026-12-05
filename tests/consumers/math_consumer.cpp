// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

// Standalone consumer linking ONLY twink::math (no evaluation or playback linkage).

#include <array>
#include <chrono>
#include <iostream>

#include <twink/math.hpp>

#include "../test_helpers.hpp"

int main() {
    using twink::CubicBezierEasing;
    using twink::Duration;
    using twink::Easing;
    using twink::EasingPreset;
    using twink::FixedRate;
    using twink::ScaledCoordinate;
    using twink::Time;
    using twink_test::require;
    using twink_test::require_near;

    // Verify strict build settings on both consumer and twink::math archive.
    const auto info = twink::math_build_info();
    require(info.cxx_standard >= 201703L, "twink::math C++17+");
    if (twink::BuildConfig::strict_enforced) {
        require(info.strict_enforced && !info.rtti_enabled && !info.exceptions_enabled,
                "twink::math compiled strictly");
        require(!twink::BuildConfig::rtti_enabled && !twink::BuildConfig::exceptions_enabled,
                "math consumer compiled strictly");
    }

    const auto bezier = CubicBezierEasing::create(0.25, 0.1, 0.25, 1.0);
    require(bezier.has_value(), "bezier created");
    const auto remapped = twink::remap(
        0.5, 0.0, 1.0, std::array<double, 2>{0.0, 10.0}, std::array<double, 2>{100.0, 20.0},
        Easing(bezier.value()));
    require(remapped.has_value(), "math-only remap succeeds");
    require(remapped.value()[0] > 50.0 && remapped.value()[1] > 15.0, "eased array remap values");

    const auto dur = Duration::from_chrono(std::chrono::nanoseconds(3)).value();
    const auto rate = FixedRate::from_double(0.5).value();
    ScaledCoordinate coord{};
    require(twink::advance_coordinate(coord, dur, rate).has_value(), "rate advance succeeds");
    require(coord.whole == Time::from_nanoseconds(1), "whole coordinate is 1 ns");
    require(coord.remainder == (std::uint32_t{1} << 31), "half carry preserved");

    require_near(twink::ease(EasingPreset::CubicOut, 0.5), 0.875, 1e-15, "CubicOut(0.5) == 0.875");

    const auto curve = twink::HermiteSegment<double>::create(2.0, 10.0, {12.0}, {-4.0});
    require(curve.has_value(), "math-only cubic segment builds");
    require_near(curve.value().sample(0.25).value(), 5.125, 1e-14, "math-only cubic sampling");

    std::cout << "twink_math_consumer passed\n";
    return 0;
}
