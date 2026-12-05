// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#pragma once

#include <algorithm>
#include <functional>
#include <type_traits>
#include <utility>

#include <twink/evaluation/definition.hpp>

namespace twink {

enum class ProceduralExtrapolation {
    Hold,
    Absent,
};

// Creates an immutable TypedDefinition from a const-invocable sampler returning T
// or Sample<T>. The inclusive domain [0, duration] is also the composition span.
// Hold samples the nearest endpoint outside the domain, including time zero for
// a zero-duration definition. Absent returns absence without invoking the sampler.
// The sampler's value, absence, or error is preserved at every valid local time.
//
// The definition copies an lvalue sampler or moves an rvalue sampler into shared
// ownership. The caller keeps borrowed state (references, pointers, or reference
// wrappers) valid for all copies. Samplers must be deterministic, side-effect-free,
// and nonthrowing. Concurrent sampling requires a thread-safe sampler and state.
template <typename T, typename Sampler>
Result<TypedDefinition<T>> make_procedural(
    Duration duration,
    Sampler&& sampler,
    ProceduralExtrapolation extrapolation = ProceduralExtrapolation::Hold) {
    if (extrapolation != ProceduralExtrapolation::Hold && extrapolation != ProceduralExtrapolation::Absent) {
        return Result<TypedDefinition<T>>::err(ErrorCode::UnsupportedPolicy, "Invalid procedural extrapolation.");
    }
    using SamplerType = std::remove_reference_t<Sampler>;
    if constexpr (std::is_pointer_v<SamplerType> || std::is_member_pointer_v<SamplerType>) {
        if (sampler == nullptr) {
            return Result<TypedDefinition<T>>::err(ErrorCode::InvalidArgument, "Procedural sampler is null.");
        }
    }
    return TypedDefinition<T>::from_sampler(
        duration, [duration, extrapolation, sampler = std::forward<Sampler>(sampler)](Time local_time) noexcept {
            const auto clamped = std::clamp(local_time, Time::zero(), duration.as_time());
            if (extrapolation == ProceduralExtrapolation::Absent && clamped != local_time) {
                return Sample<T>::absent();
            }
            if constexpr (std::is_same_v<decltype(std::invoke(sampler, clamped)), Sample<T>>) {
                return std::invoke(sampler, clamped);
            } else {
                return Sample<T>::present(std::invoke(sampler, clamped));
            }
        });
}

// Samples baseline + amplitude * sin(2*pi*(local_time + phase_offset)/period).
// The phase offset is signed canonical time. The positive period and phase wrap
// in integer nanoseconds before conversion to radians. Duration is independent
// of period and controls the domain as in make_procedural. Baseline and amplitude
// must be finite. Nonfinite sample values return ErrorCode::NonFiniteValue.
Result<TypedDefinition<double>> make_sine(
    double baseline,
    double amplitude,
    Duration period,
    Time phase_offset,
    Duration duration,
    ProceduralExtrapolation extrapolation = ProceduralExtrapolation::Hold);

} // namespace twink
