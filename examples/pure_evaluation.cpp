// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

// Pure evaluation example demonstrating canonical time, cubic Bezier easing,
// fixed-size array Tween, and reusable typed EvaluationBuffer sampling without
// any clock, manager, binding, RTTI, or exceptions.

#include <array>
#include <chrono>
#include <iostream>

#include <twink/evaluation.hpp>

int main() {
    using twink::ContractDefinitionBuilder;
    using twink::CubicBezierEasing;
    using twink::DiscreteInterpolation;
    using twink::Duration;
    using twink::Easing;
    using twink::EvaluationBuffer;
    using twink::Time;
    using twink::Tween;

    const auto dur = Duration::from_chrono(std::chrono::milliseconds(500));
    const auto curve = CubicBezierEasing::create(0.25, 0.1, 0.25, 1.0);
    if (!dur || !curve) {
        std::cerr << "Failed to initialize duration or easing.\n";
        return 1;
    }

    const auto position_tween = Tween<std::array<double, 2>>::create(
        std::array<double, 2>{0.0, 0.0},
        std::array<double, 2>{100.0, 200.0},
        dur.value(),
        Easing(curve.value()));
    const auto active_tween = Tween<bool, DiscreteInterpolation>::create(false, true, dur.value());
    if (!position_tween || !active_tween) {
        std::cerr << "Failed to create tweens.\n";
        return 1;
    }

    ContractDefinitionBuilder builder;
    const auto pos_handle = builder.add_channel(position_tween.value());
    const auto active_handle = builder.add_channel(active_tween.value());
    const auto definition = builder.build();
    if (!pos_handle || !active_handle || !definition) {
        std::cerr << "Failed to build heterogeneous contract definition.\n";
        return 1;
    }

    auto buffer = EvaluationBuffer::create(definition.value().output_layout());
    if (!buffer) {
        std::cerr << "Failed to allocate evaluation buffer.\n";
        return 1;
    }

    // Sample out of order at arbitrary canonical timestamps.
    const int timestamps_ms[] = {500, 0, 250, 750, -100};
    for (int ms : timestamps_ms) {
        const auto t = Time::from_chrono(std::chrono::milliseconds(ms));
        if (!t || !definition.value().evaluate(t.value(), buffer.value())) {
            std::cerr << "Evaluation failed.\n";
            return 1;
        }
        const auto pos = buffer.value().read(pos_handle.value());
        const auto active = buffer.value().read(active_handle.value());
        if (pos.is_present() && active.is_present()) {
            std::cout << "t=" << ms << "ms -> pos=(" << pos.value()[0] << ", " << pos.value()[1]
                      << "), active=" << (active.value() ? "true" : "false") << '\n';
        }
    }
    return 0;
}
