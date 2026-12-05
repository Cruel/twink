// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

// Standalone consumer linking ONLY twink::evaluation (depends on twink::math,
// never links full playback / twink::twink).

#include <chrono>
#include <iostream>

#include <twink/evaluation.hpp>

#include "../test_helpers.hpp"

int main() {
    using twink::ContractDefinitionBuilder;
    using twink::DiscreteInterpolation;
    using twink::Duration;
    using twink::Easing;
    using twink::EasingPreset;
    using twink::EvaluationBuffer;
    using twink::Sample;
    using twink::Time;
    using twink::Tween;
    using twink_test::require;
    using twink_test::require_near;

    const auto eval_info = twink::evaluation_build_info();
    require(eval_info.cxx_standard >= 201703L, "twink::evaluation C++17+");
    if (twink::BuildConfig::strict_enforced) {
        require(eval_info.strict_enforced && !eval_info.rtti_enabled && !eval_info.exceptions_enabled,
                "twink::evaluation compiled strictly");
        require(!twink::BuildConfig::rtti_enabled && !twink::BuildConfig::exceptions_enabled,
                "evaluation consumer compiled strictly");
    }

    const auto dur = Duration::from_chrono(std::chrono::milliseconds(400)).value();
    const auto fade = Tween<double>::create(0.0, 1.0, dur, Easing(EasingPreset::SineInOut)).value();
    require_near(fade.sample(Time::from_chrono(std::chrono::milliseconds(200)).value()).value(),
                 0.5, 1e-14, "SineInOut midpoint");

    ContractDefinitionBuilder builder;
    const auto h_opacity = builder.add_channel(fade).value();
    const auto h_visible =
        builder.add_channel(Tween<bool, DiscreteInterpolation>::create(false, true, dur).value()).value();
    const auto h_optional = builder.add_sampler_channel<int>(dur, [](Time t) noexcept {
        return (t >= Time::from_chrono(std::chrono::milliseconds(200)).value())
                   ? Sample<int>::present(42)
                   : Sample<int>::absent();
    }).value();
    const auto def = builder.build().value();

    auto buffer = EvaluationBuffer::create(def.output_layout()).value();
    require(def.evaluate(Time::from_chrono(std::chrono::milliseconds(100)).value(), buffer).has_value(),
            "evaluate 100ms");
    require(buffer.read(h_opacity).is_present(), "opacity present");
    require(buffer.read(h_visible).is_present() && !buffer.read(h_visible).value(), "visible false at 100ms");
    require(buffer.read(h_optional).is_absent(), "optional absent at 100ms");

    require(def.evaluate(Time::from_chrono(std::chrono::milliseconds(400)).value(), buffer).has_value(),
            "evaluate 400ms");
    require(buffer.read(h_opacity).value() == 1.0, "opacity 1.0 at end");
    require(buffer.read(h_visible).value() == true, "visible true at end");
    require(buffer.read(h_optional).is_present() && buffer.read(h_optional).value() == 42,
            "optional 42 at end");

    std::cout << "twink_evaluation_consumer passed\n";
    return 0;
}
