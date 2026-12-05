// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#include <twink/evaluation/procedural.hpp>

#include <cmath>

namespace twink {

Result<TypedDefinition<double>> make_sine(
    double baseline,
    double amplitude,
    Duration period,
    Time phase_offset,
    Duration duration,
    ProceduralExtrapolation extrapolation) {
    if (period == Duration::zero()) {
        return Result<TypedDefinition<double>>::err(ErrorCode::InvalidArgument, "Sine period must be positive.");
    }
    if (!std::isfinite(baseline) || !std::isfinite(amplitude)) {
        return Result<TypedDefinition<double>>::err(ErrorCode::NonFiniteValue, "Sine parameters must be finite.");
    }

    const auto period_ticks = period.nanoseconds();
    auto phase_ticks = phase_offset.nanoseconds() % period_ticks;
    if (phase_ticks < 0) {
        phase_ticks += period_ticks;
    }

    return make_procedural<double>(duration, [=](Time local_time) noexcept {
        auto ticks = local_time.nanoseconds() % period_ticks;
        // Add two nonnegative remainders without forming a sum that could exceed INT64_MAX.
        const auto until_wrap = period_ticks - phase_ticks;
        ticks = ticks >= until_wrap ? ticks - until_wrap : ticks + phase_ticks;
        // Center the phase before conversion so ticks near the wrap retain their precision.
        if (ticks > period_ticks / 2) {
            ticks -= period_ticks;
        }
        constexpr double two_pi = 6.283185307179586476925286766559;
        const double angle = two_pi * (static_cast<double>(ticks) / static_cast<double>(period_ticks));
        const double value = baseline + amplitude * std::sin(angle);
        if (!std::isfinite(value)) {
            return Sample<double>::failure(ErrorCode::NonFiniteValue, "Sine sample exceeds the finite range.");
        }
        return Sample<double>::present(value);
    }, extrapolation);
}

} // namespace twink
