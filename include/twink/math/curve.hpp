// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <optional>
#include <type_traits>
#include <utility>

#include <twink/math/interpolation.hpp>

namespace twink {

// Opt in only for values whose coordinates form a real vector space and for
// which componentwise cubic interpolation (including overshoot) is meaningful.
// get reads a finite coordinate; set writes a coordinate or returns false if
// unrepresentable. Both must be deterministic and nonthrowing. No requirement
// to opt in to linear interpolation follows from this trait.
template <typename T, typename Enable = void>
struct CurveTraits {
    static constexpr bool supported = false;
    static constexpr std::size_t components = 0;
};

template <typename T>
struct CurveTraits<T, std::enable_if_t<std::is_same_v<T, float> || std::is_same_v<T, double>>> {
    static constexpr bool supported = true;
    static constexpr std::size_t components = 1;
    static double get(T value, std::size_t) noexcept { return value; }
    static bool set(T& value, std::size_t, double coordinate) noexcept {
        if (!std::isfinite(coordinate) || std::fabs(coordinate) > std::numeric_limits<T>::max()) {
            return false;
        }
        value = static_cast<T>(coordinate);
        return true;
    }
};

template <typename T, std::size_t N>
struct CurveTraits<std::array<T, N>, std::enable_if_t<CurveTraits<T>::supported>> {
    static constexpr bool supported = true;
    static constexpr std::size_t components = N * CurveTraits<T>::components;
    static double get(const std::array<T, N>& value, std::size_t i) noexcept {
        if constexpr (components != 0) {
            return CurveTraits<T>::get(value[i / CurveTraits<T>::components], i % CurveTraits<T>::components);
        }
        return 0.0;
    }
    static bool set(std::array<T, N>& value, std::size_t i, double coordinate) noexcept {
        if constexpr (components != 0) {
            return CurveTraits<T>::set(value[i / CurveTraits<T>::components], i % CurveTraits<T>::components,
                                       coordinate);
        }
        return false;
    }
};

enum class TangentMode { Automatic, Explicit, Monotonic, Flat };

template <typename T>
struct Tangent {
    TangentMode mode = TangentMode::Automatic;
    // Required only for Explicit. Coordinates are value units per second.
    std::optional<T> value{};
};

namespace detail {

template <typename T>
bool valid_curve_value(const T& value) noexcept {
    if constexpr (CurveTraits<T>::supported) {
        for (std::size_t i = 0; i < CurveTraits<T>::components; ++i) {
            if (!std::isfinite(CurveTraits<T>::get(value, i))) {
                return false;
            }
        }
    }
    return true;
}

template <typename T>
Result<void> validate_tangent(const Tangent<T>& tangent) noexcept {
    switch (tangent.mode) {
    case TangentMode::Automatic:
    case TangentMode::Monotonic:
    case TangentMode::Flat:
        if (tangent.value) {
            return Result<void>::err(ErrorCode::InvalidArgument, "Only explicit tangents carry a value.");
        }
        break;
    case TangentMode::Explicit:
        if (!tangent.value) {
            return Result<void>::err(ErrorCode::InvalidArgument, "Explicit tangent requires a value.");
        }
        if (!valid_curve_value(*tangent.value)) {
            return Result<void>::err(ErrorCode::NonFiniteValue, "Tangent coordinates must be finite.");
        }
        break;
    default:
        return Result<void>::err(ErrorCode::InvalidArgument, "Invalid tangent mode.");
    }
    if constexpr (!CurveTraits<T>::supported) {
        if (tangent.mode != TangentMode::Automatic) {
            return Result<void>::err(ErrorCode::UnsupportedPolicy, "Value type does not support cubic tangents.");
        }
    }
    return Result<void>::ok();
}

inline bool finite_double(long double value) noexcept {
    return std::isfinite(value) && std::fabs(value) <= std::numeric_limits<double>::max();
}

// Represent a difference as a fraction and exponent so the difference or
// value-per-second secant need not itself fit in a double. This matters on
// platforms where long double has the same range as double.
struct CurveDifference {
    long double fraction;
    int exponent;

    long double scaled(long double scale) const noexcept {
        return std::ldexp(fraction * scale, exponent);
    }
};

inline CurveDifference curve_difference(long double from, long double to) noexcept {
    const auto delta = to - from;
    int exponent = 0;
    if (std::isfinite(delta)) {
        const auto fraction = std::frexp(delta, &exponent);
        return {fraction, exponent};
    }
    const auto fraction = std::frexp(to * 0.5L - from * 0.5L, &exponent);
    return {fraction, exponent + 1};
}

// Weighted harmonic mean (PCHIP interior derivative) in the current segment's
// normalized coordinates. Use the smaller-magnitude secant in the numerator,
// avoiding overflowing value-per-second secants at tiny canonical intervals.
inline long double monotonic_tangent(CurveDifference current, CurveDifference adjacent,
                                     long double seconds, long double neighbor_seconds) noexcept {
    if (current.fraction == 0 || adjacent.fraction == 0 ||
        (current.fraction < 0) != (adjacent.fraction < 0)) {
        return 0;
    }
    const auto w_current = (seconds + 2 * neighbor_seconds) / (3 * (seconds + neighbor_seconds));
    const auto w_adjacent = 1 - w_current;
    const auto ratio = std::ldexp(std::fabs(current.fraction / adjacent.fraction) *
        (neighbor_seconds / seconds), current.exponent - adjacent.exponent);
    if (ratio <= 1) {
        return current.scaled(1 / (w_current + w_adjacent * ratio));
    }
    return adjacent.scaled((seconds / neighbor_seconds) / (w_adjacent + w_current / ratio));
}

} // namespace detail

// Immutable prepared cubic in normalized segment coordinates. Tangents here
// are derivatives with respect to normalized progress, not elapsed seconds.
// Keyframe builders convert authored derivatives to these at preparation.
template <typename T>
class HermiteSegment {
public:
    using Coordinates = std::array<double, CurveTraits<T>::components>;

    static Result<HermiteSegment> create(T from, T to, Coordinates outgoing,
                                         Coordinates incoming, bool monotonic = false) {
        if constexpr (!CurveTraits<T>::supported) {
            return Result<HermiteSegment>::err(ErrorCode::UnsupportedPolicy, "Value type does not support cubic curves.");
        } else {
            if (!detail::valid_curve_value(from) || !detail::valid_curve_value(to)) {
                return Result<HermiteSegment>::err(ErrorCode::NonFiniteValue, "Curve endpoints must be finite.");
            }
            for (std::size_t i = 0; i < outgoing.size(); ++i) {
                if (!std::isfinite(outgoing[i]) || !std::isfinite(incoming[i])) {
                    return Result<HermiteSegment>::err(ErrorCode::NonFiniteValue, "Prepared tangents must be finite.");
                }
                if (monotonic) {
                    const long double delta = static_cast<long double>(CurveTraits<T>::get(to, i)) -
                                              CurveTraits<T>::get(from, i);
                    if (!bounded_slope(outgoing[i], delta) || !bounded_slope(incoming[i], delta)) {
                        return Result<HermiteSegment>::err(ErrorCode::InvalidArgument,
                            "Monotonic segment requires both slopes to agree with its secant and be at most three times it.");
                    }
                }
            }
            return Result<HermiteSegment>::ok(HermiteSegment(std::move(from), std::move(to),
                                                              outgoing, incoming, monotonic));
        }
    }

    // Uniform Catmull-Rom segment from p1 to p2, using adjacent controls.
    static Result<HermiteSegment> catmull_rom(const T& p0, const T& p1, const T& p2, const T& p3) {
        if constexpr (!CurveTraits<T>::supported) {
            return Result<HermiteSegment>::err(ErrorCode::UnsupportedPolicy, "Value type does not support Catmull-Rom.");
        } else {
            if (!detail::valid_curve_value(p0) || !detail::valid_curve_value(p3)) {
                return Result<HermiteSegment>::err(ErrorCode::NonFiniteValue, "Curve controls must be finite.");
            }
            Coordinates outgoing{}, incoming{};
            for (std::size_t i = 0; i < outgoing.size(); ++i) {
                const auto half_difference = [i](const T& a, const T& b) {
                    const auto av = CurveTraits<T>::get(a, i);
                    const auto bv = CurveTraits<T>::get(b, i);
                    const auto delta = bv - av;
                    return std::isfinite(delta) ? delta * 0.5 : bv * 0.5 - av * 0.5;
                };
                outgoing[i] = half_difference(p0, p2);
                incoming[i] = half_difference(p1, p3);
            }
            return create(p1, p2, outgoing, incoming);
        }
    }

    const T& from() const noexcept { return from_; }
    const T& to() const noexcept { return to_; }
    const Coordinates& outgoing() const noexcept { return outgoing_; }
    const Coordinates& incoming() const noexcept { return incoming_; }
    bool monotonic() const noexcept { return monotonic_; }

    // Intentional progress overshoot is not clamped. Monotonicity refers to
    // the underlying curve on [0, 1], not the easing applied by a caller.
    Result<T> sample(double progress) const noexcept {
        if constexpr (!CurveTraits<T>::supported) {
            return Result<T>::err(ErrorCode::UnsupportedPolicy, "Value type does not support cubic curves.");
        } else {
            if (!std::isfinite(progress)) {
                return Result<T>::err(ErrorCode::NonFiniteValue, "Curve progress must be finite.");
            }
            if (progress == 0) return Result<T>::ok(from_);
            if (progress == 1) return Result<T>::ok(to_);
            T result = from_;
            const long double u = progress;
            const auto v = 1 - u;
            const auto smooth = u * u * (3 - 2 * u);
            for (std::size_t i = 0; i < outgoing_.size(); ++i) {
                const long double a = CurveTraits<T>::get(from_, i);
                const long double b = CurveTraits<T>::get(to_, i);
                // A constant curve remains constant even at extreme progress.
                long double value = a;
                if (a != b || outgoing_[i] != 0 || incoming_[i] != 0) {
                    const auto base = a == b ? a : (1 - smooth) * a + smooth * b;
                    value = base + u * v * (v * outgoing_[i] - u * incoming_[i]);
                    if (monotonic_ && progress > 0 && progress < 1 && std::isfinite(value)) {
                        // Guard only against floating-point rounding at the range limits.
                        value = std::clamp(value, std::min(a, b), std::max(a, b));
                    }
                }
                if (!detail::finite_double(value) || !CurveTraits<T>::set(result, i, static_cast<double>(value))) {
                    return Result<T>::err(ErrorCode::NonFiniteValue, "Curve sample is not representable.");
                }
            }
            return Result<T>::ok(std::move(result));
        }
    }

private:
    static bool bounded_slope(double tangent, long double delta) noexcept {
        if (tangent == 0) return true;
        if (delta == 0 || (tangent < 0) != (delta < 0)) return false;
        return std::fabs(static_cast<long double>(tangent) / delta) <= 3;
    }

    HermiteSegment(T from, T to, Coordinates outgoing, Coordinates incoming, bool monotonic)
        : from_(std::move(from)), to_(std::move(to)), outgoing_(outgoing), incoming_(incoming), monotonic_(monotonic) {}

    T from_;
    T to_;
    Coordinates outgoing_;
    Coordinates incoming_;
    bool monotonic_;
};

namespace detail {

// Adjacent value and positive time distance from the endpoint (seconds).
template <typename T>
struct CurveNeighbor {
    const T* value = nullptr;
    long double seconds = 0;
};

template <typename T>
Result<HermiteSegment<T>> prepare_hermite(const T& from, const T& to,
    const Tangent<T>& outgoing, const Tangent<T>& incoming, long double seconds,
    CurveNeighbor<T> previous, CurveNeighbor<T> next) {
    using Segment = HermiteSegment<T>;
    if constexpr (!CurveTraits<T>::supported) {
        return Result<Segment>::err(ErrorCode::UnsupportedPolicy, "Value type does not support cubic curves.");
    } else {
        typename Segment::Coordinates left{}, right{};
        for (std::size_t i = 0; i < left.size(); ++i) {
            const long double a = CurveTraits<T>::get(from, i);
            const long double b = CurveTraits<T>::get(to, i);
            const auto delta = curve_difference(a, b);
            const auto scaled_tangent = [&](const Tangent<T>& tangent, bool at_left) {
                switch (tangent.mode) {
                case TangentMode::Explicit:
                    return static_cast<long double>(CurveTraits<T>::get(*tangent.value, i)) * seconds;
                case TangentMode::Flat:
                    return 0.0L;
                case TangentMode::Automatic:
                case TangentMode::Monotonic:
                    break;
                }
                const auto neighbor = at_left ? previous : next;
                if (!neighbor.value) {
                    return delta.scaled(1);
                }
                const long double other = CurveTraits<T>::get(*neighbor.value, i);
                if (tangent.mode == TangentMode::Automatic) {
                    const auto centered = at_left ? curve_difference(other, b) : curve_difference(a, other);
                    return centered.scaled(seconds / (seconds + neighbor.seconds));
                }
                const auto adjacent = at_left ? curve_difference(other, a) : curve_difference(b, other);
                return monotonic_tangent(delta, adjacent, seconds, neighbor.seconds);
            };
            const auto m0 = scaled_tangent(outgoing, true);
            const auto m1 = scaled_tangent(incoming, false);
            if (!finite_double(m0) || !finite_double(m1)) {
                return Result<Segment>::err(ErrorCode::NonFiniteValue, "Prepared tangent is not representable.");
            }
            left[i] = static_cast<double>(m0);
            right[i] = static_cast<double>(m1);
        }
        return Segment::create(from, to, left, right,
            outgoing.mode == TangentMode::Monotonic || incoming.mode == TangentMode::Monotonic);
    }
}

} // namespace detail
} // namespace twink
