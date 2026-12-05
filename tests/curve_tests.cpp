// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#include <twink/evaluation.hpp>

#include <array>
#include <limits>

#include "test_helpers.hpp"

struct Coordinate {
    explicit Coordinate(double v) noexcept : x(v) {}
    double x;
};

struct LinearOnly {
    explicit LinearOnly(double v) noexcept : x(v) {}
    double x;
};

namespace twink {
template <>
struct CurveTraits<Coordinate> {
    static constexpr bool supported = true;
    static constexpr std::size_t components = 1;
    static double get(const Coordinate& value, std::size_t) noexcept { return value.x; }
    static bool set(Coordinate& value, std::size_t, double x) noexcept {
        if (!std::isfinite(x)) return false;
        value.x = x;
        return true;
    }
};
}

namespace {
using namespace twink;
using twink_test::require;
using twink_test::require_near;

constexpr Time ns(std::int64_t ticks) noexcept { return Time::from_nanoseconds(ticks); }
constexpr Time seconds(std::int64_t s) noexcept { return ns(s * 1000000000); }

Duration duration_ns(std::int64_t ticks) { return Duration::from_nanoseconds(ticks).value(); }

void explicit_tangents() {
    KeyframeTrackBuilder<double> builder;
    builder.keys() = {{ns(0), 2.0, KeyframeSegment::CubicHermite}, {seconds(2), 10.0}};
    builder.keys()[0].outgoing = {TangentMode::Explicit, 6.0};
    builder.keys()[1].incoming = {TangentMode::Explicit, -2.0};
    const auto track = builder.build();
    require(track.has_value(), "explicit tangents build");
    // The cubic matching f(0)=2, f(1)=10, f'(0)=12, f'(1)=-4 is
    // f(u) = -8u^3 + 4u^2 + 12u + 2. Test independently evaluated values.
    require_near(track.value().sample(ns(500000000)).value(), 5.125, 1e-14, "quarter Hermite");
    require_near(track.value().sample(seconds(1)).value(), 8.0, 1e-14,
                 "Hermite scales value-per-second tangents by duration");
    require_near(track.value().sample(ns(1500000000)).value(), 9.875, 1e-14, "three-quarter Hermite");
    require(track.value().sample(ns(0)).value() == 2.0 &&
            track.value().sample(seconds(2)).value() == 10.0, "exact authored endpoints");

    const auto* prepared = track.value().prepared_segment(0);
    require(prepared && prepared->from() == 2.0 && prepared->to() == 10.0 &&
            prepared->outgoing()[0] == 12.0 && prepared->incoming()[0] == -4.0,
            "prepared endpoint values and scaled tangents inspectable");
    require(!track.value().prepared_segment(1) && !track.value().prepared_segment(99),
            "no prepared curve for nonexistent segment");
    builder.keys()[0].outgoing.value = 0.0;
    const auto edited = builder.build();
    require(edited.has_value() && edited.value().sample(seconds(1)).value() == 6.5,
            "editing a builder prepares a new snapshot");
    require(track.value().keys()[0].outgoing.value == 6.0 &&
            track.value().sample(seconds(1)).value() == 8.0, "original snapshot is unchanged");
}

void nonuniform_automatic_and_flat() {
    KeyframeTrackBuilder<double> builder;
    builder.keys() = {{ns(0), 0.0, KeyframeSegment::CubicHermite},
                      {seconds(2), 2.0, KeyframeSegment::CubicHermite}, {seconds(5), 8.0}};
    const auto automatic = builder.build();
    require(automatic.has_value(), "automatic curve builds");
    // One-sided endpoint slopes 1,2; interior centered secant 8/5.
    require_near(automatic.value().sample(seconds(1)).value(), 0.85, 1e-14, "nonuniform automatic first edge");
    require_near(automatic.value().sample(ns(3500000000)).value(), 4.85, 1e-14, "nonuniform automatic second edge");
    require_near(automatic.value().prepared_segment(0)->incoming()[0] / 2, 1.6, 1e-14,
                 "incoming automatic derivative uses both neighbor times");
    require_near(automatic.value().prepared_segment(1)->outgoing()[0] / 3, 1.6, 1e-14,
                 "outgoing derivative matches at the interior key");

    builder.keys()[0].outgoing.mode = TangentMode::Flat;
    builder.keys()[1].incoming.mode = TangentMode::Flat;
    builder.keys()[0].easing = EasingPreset::QuadIn;
    const auto flat = builder.build();
    require(flat.has_value(), "flat tangents build");
    // At t=1s, QuadIn remaps 1/2 to 1/4; flat Hermite is 2*(3u²-2u³).
    require_near(flat.value().sample(seconds(1)).value(), 0.3125, 1e-14,
                 "ease remaps time before cubic interpolation");
    require(flat.value().sample(seconds(2)).value() == 2.0, "interior key overrides easing");
    require_near(flat.value().sample(ns(3500000000)).value(), 4.85, 1e-14,
                 "incoming and outgoing tangent modes are independent");
}

void monotonic_curves() {
    KeyframeTrackBuilder<double> builder;
    builder.keys() = {{ns(0), 0.0, KeyframeSegment::CubicHermite},
                      {seconds(2), 2.0, KeyframeSegment::CubicHermite}, {seconds(5), 8.0}};
    for (auto& key : builder.keys()) {
        key.incoming.mode = key.outgoing.mode = TangentMode::Monotonic;
    }
    const auto track = builder.build();
    require(track.has_value(), "monotonic nonuniform track builds");
    // Weighted harmonic mean of slopes 1 and 2, with weights 8/15, 7/15,
    // is 30/23. Midpoint reference from the resulting cubic.
    require_near(track.value().sample(seconds(1)).value(), 1.25 - 60.0 / 184.0, 1e-14,
                 "nonuniform monotonic derivative");
    require_near(track.value().sample(ns(3500000000)).value(), 4.25 + 90.0 / 184.0, 1e-14,
                 "monotonic derivative scales separately for each segment");
    double previous = 0;
    for (int i = 1; i <= 500; ++i) {
        const auto sample = track.value().sample(ns(i * 10000000LL));
        require(sample.is_present() && sample.value() >= previous && sample.value() <= 8,
                "underlying nonuniform curve is monotone");
        previous = sample.value();
    }
    builder.keys()[1].easing = EasingPreset::BackOut;
    const auto overshooting = builder.build();
    require(overshooting.has_value() && overshooting.value().sample(ns(3500000000)).value() > 8.0,
            "overshooting ease is intentionally not constrained by the value curve");
    require(overshooting.value().sample(seconds(5)).value() == 8.0, "overshoot does not change exact end");

    builder.keys()[1].easing = Easing{};
    builder.keys()[2].value = 1.0;
    const auto turning = builder.build();
    require(turning.has_value() && turning.value().prepared_segment(0)->incoming()[0] == 0.0 &&
            turning.value().prepared_segment(1)->outgoing()[0] == 0.0,
            "monotonic tangents flatten at extrema");
    builder.keys()[2].value = 2.0;
    const auto plateau = builder.build();
    require(plateau.has_value() && plateau.value().sample(ns(3500000000)).value() == 2.0,
            "monotonic plateau is constant");
    builder.keys()[0].outgoing = {TangentMode::Explicit, -1.0};
    require(builder.build().error() == ErrorCode::InvalidArgument,
            "a conflicting explicit tangent cannot invalidate a requested monotonic segment");
    builder.keys()[0].outgoing = {TangentMode::Explicit, 3.0};
    require(builder.build().has_value(), "compatible explicit tangent is retained in a monotonic segment");
}

void monotonic_extreme_scales() {
    using Vec = std::array<double, 3>;
    KeyframeTrackBuilder<Vec> builder;
    builder.keys() = {{ns(0), {0.0, 4.0, 2.0}, KeyframeSegment::CubicHermite},
                      {ns(2), {8e307, 2.0, 2.0}, KeyframeSegment::CubicHermite},
                      {ns(6), {1.6e308, 0.0, 2.0}}};
    for (auto& key : builder.keys()) {
        key.incoming.mode = key.outgoing.mode = TangentMode::Monotonic;
    }
    const auto track = builder.build();
    require(track.has_value(), "monotonic preparation does not overflow value-per-second secants");
    Vec previous{0.0, 4.0, 2.0};
    for (int i = 1; i <= 6; ++i) {
        const auto sample = track.value().sample(ns(i));
        require(sample.is_present() && sample.value()[0] >= previous[0] &&
                sample.value()[1] <= previous[1] && sample.value()[2] == 2.0,
                "componentwise monotonicity across extreme scales");
        previous = sample.value();
    }
    // First edge d0=4e307/ns, second d1=2e307/ns, weights 5/9 and 4/9.
    // The scaled derivative at the common key is 8e307 * 9/13.
    require_near(track.value().prepared_segment(0)->incoming()[0] / 8e307,
                 9.0 / 13.0, 1e-14, "normalized harmonic derivative at extreme scale");

    const auto huge = HermiteSegment<double>::create(-1e308, 1e308, {0}, {0}, true);
    require(huge.has_value() && huge.value().sample(0.5).value() == 0.0,
            "flat Hermite handles opposite-sign endpoints without a representable secant");
}

void arrays_and_mixed_segments() {
    using Vec = std::array<float, 2>;
    KeyframeTrackBuilder<Vec> builder;
    builder.keys() = {{ns(0), {0.0f, 4.0f}, KeyframeSegment::CubicHermite},
                      {seconds(2), {8.0f, 0.0f}, KeyframeSegment::Step},
                      {seconds(3), {2.0f, 6.0f}, KeyframeSegment::Linear},
                      {seconds(5), {4.0f, 0.0f}}};
    builder.keys()[0].outgoing = {TangentMode::Explicit, Vec{4.0f, -4.0f}};
    builder.keys()[1].incoming.mode = TangentMode::Flat;
    builder.set_extrapolation(KeyframeExtrapolation::Repeat, KeyframeExtrapolation::Linear);
    const auto track = builder.build();
    require(track.has_value(), "array cubic, step and linear edges compose");
    require(track.value().sample(seconds(1)).value() == Vec{5.0f, 1.0f}, "array component Hermite");
    require(track.value().sample(ns(2500000000)).value() == Vec{8.0f, 0.0f}, "step after cubic");
    require(track.value().sample(seconds(3)).value() == Vec{2.0f, 6.0f}, "exact step boundary");
    require(track.value().sample(seconds(4)).value() == Vec{3.0f, 3.0f}, "linear after step");
    require(track.value().sample(seconds(-4)).value() == Vec{5.0f, 1.0f}, "repeat evaluates cubic");
    require(track.value().sample(seconds(6)).value() == Vec{5.0f, -3.0f}, "linear extrapolation is unchanged");
    require(!track.value().prepared_segment(1) && !track.value().prepared_segment(2),
            "only cubic segments have prepared Hermite data");

    KeyframeTrackBuilder<double> cubic;
    cubic.keys() = {{seconds(1), 2.0, KeyframeSegment::CubicHermite}, {seconds(3), 6.0}};
    cubic.keys()[0].outgoing.mode = cubic.keys()[1].incoming.mode = TangentMode::Flat;
    cubic.set_extrapolation(KeyframeExtrapolation::Linear, KeyframeExtrapolation::Linear);
    const auto extrapolated = cubic.build();
    require(extrapolated.has_value() && extrapolated.value().sample(ns(0)).value() == 0.0 &&
            extrapolated.value().sample(seconds(4)).value() == 8.0,
            "linear extrapolation extends endpoint secants, not cubic polynomial");
}

struct LinearOnlyPolicy {
    LinearOnly interpolate(const LinearOnly& a, const LinearOnly& b, double t) const noexcept {
        return LinearOnly(a.x + (b.x - a.x) * t);
    }
};

void custom_opt_in_and_invalid_modes() {
    KeyframeTrackBuilder<Coordinate> custom;
    custom.keys() = {{ns(0), Coordinate(2), KeyframeSegment::CubicHermite},
                     {seconds(2), Coordinate(10)}};
    custom.keys()[0].outgoing = {TangentMode::Explicit, Coordinate(6)};
    custom.keys()[1].incoming = {TangentMode::Explicit, Coordinate(-2)};
    const auto cubic = custom.build();
    require(cubic.has_value() && cubic.value().sample(seconds(1)).value().x == 8.0,
            "non-default-constructible type can opt into cubic alone");
    custom.keys()[0].segment = KeyframeSegment::Linear;
    require(custom.build().error() == ErrorCode::UnsupportedPolicy, "cubic opt-in does not imply linear support");
    custom.keys()[0].segment = KeyframeSegment::CubicHermite;
    custom.set_extrapolation(KeyframeExtrapolation::Linear, KeyframeExtrapolation::Hold);
    require(custom.build().error() == ErrorCode::UnsupportedPolicy,
            "linear extrapolation needs its own policy support");

    KeyframeTrackBuilder<LinearOnly, LinearOnlyPolicy> linear;
    linear.keys() = {{ns(0), LinearOnly(2)}, {seconds(2), LinearOnly(10)}};
    require(linear.build().has_value(), "linear-only custom type builds");
    linear.keys()[0].segment = KeyframeSegment::CubicHermite;
    require(linear.build().error() == ErrorCode::UnsupportedPolicy, "linear-only type cannot use cubic");

    KeyframeTrackBuilder<double> invalid;
    invalid.keys() = {{ns(0), 0.0, KeyframeSegment::CubicHermite}, {seconds(2), 1.0}};
    invalid.keys()[0].outgoing.mode = static_cast<TangentMode>(99);
    require(invalid.build().error() == ErrorCode::InvalidArgument, "invalid tangent mode");
    invalid.keys()[0].outgoing.mode = TangentMode::Explicit;
    require(invalid.build().error() == ErrorCode::InvalidArgument, "missing explicit derivative");
    invalid.keys()[0].outgoing.value = std::numeric_limits<double>::infinity();
    require(invalid.build().error() == ErrorCode::NonFiniteValue, "nonfinite derivative");
    invalid.keys()[0].outgoing = {TangentMode::Flat, 1.0};
    require(invalid.build().error() == ErrorCode::InvalidArgument, "non-explicit tangent cannot carry a value");
    invalid.keys()[0].outgoing = {TangentMode::Explicit, std::numeric_limits<double>::max()};
    require(invalid.build().error() == ErrorCode::NonFiniteValue, "overflowed prepared derivative rejected");
    invalid.keys()[0].outgoing = {};
    invalid.keys()[0].easing = Easing::from_function([](double) noexcept {
        return std::numeric_limits<double>::infinity();
    }).value();
    const auto nonfinite_ease = invalid.build();
    require(nonfinite_ease.has_value() && nonfinite_ease.value().sample(seconds(1)).is_error(),
            "dynamic nonfinite easing returns a sample error");

    KeyframeTrackBuilder<double, DiscreteInterpolation> discrete;
    discrete.keys() = {{ns(0), 0.0, KeyframeSegment::CubicHermite}, {seconds(1), 1.0}};
    require(discrete.build().error() == ErrorCode::UnsupportedPolicy, "discrete policy cannot use cubic");
}

void waypoint_paths() {
    const auto duration = duration_ns(12);
    const auto path = WaypointPath<double>::create({0.0, 4.0, 0.0}, duration, WaypointInterpolation::CatmullRom);
    require(path.has_value(), "Catmull-Rom path builds");
    // Duplicated first endpoint gives normalized derivatives 2 and 0;
    // the midpoint is 2 + 2/8 = 2.25.
    require_near(path.value().sample(ns(9)).value(), 2.25, 1e-14, "last Catmull-Rom segment");
    require_near(path.value().sample(ns(3)).value(), 2.25, 1e-14, "first Catmull-Rom segment");
    require(path.value().sample(ns(6)).value() == 4.0, "exact interior waypoint");
    require(path.value().sample(ns(-1)).value() == 0.0 && path.value().sample(ns(12)).value() == 0.0 &&
            path.value().sample(ns(13)).value() == 0.0, "exact path endpoints and hold");

    using Vec = std::array<double, 2>;
    const auto array = WaypointPath<Vec>::create({{0, 0}, {4, 0}, {4, 8}, {12, 8}}, duration,
                                                  WaypointInterpolation::CatmullRom);
    require(array.has_value(), "array Catmull-Rom path builds");
    // On middle edge, Catmull-Rom control points yield x = 4 + 2u - 8u² + 6u³
    // and y = 4u + 12u² - 8u³; at u=1/2 these are 3.75 and 4.
    const auto mid = array.value().sample(ns(6));
    require(mid.is_present() && mid.value() == Vec{3.75, 4.0}, "middle Catmull-Rom reference");
    require(array.value().points()[2] == Vec{4, 8} && array.value().prepared_segment(1),
            "waypoint authored and prepared data inspectable");

    const auto uneven = WaypointPath<double>::create({0.0, 10.0, 110.0}, duration_ns(5));
    require(uneven.has_value(), "duration not divisible by segment count");
    require_near(uneven.value().sample(ns(2)).value(), 8.0, 1e-14, "equal time, not equal path distance");
    require_near(uneven.value().sample(ns(3)).value(), 30.0, 1e-14, "fractional canonical segment boundary");

    const auto two = WaypointPath<double>::create({2.0, 8.0}, duration, WaypointInterpolation::CatmullRom);
    require(two.has_value() && !two.value().prepared_segment(0) &&
            two.value().sample(ns(3)).value() == 3.5 && two.value().sample(ns(12)).value() == 8.0,
            "two points fall back to linear, including exact end");
    const auto one = WaypointPath<bool>::create({true}, Duration::zero(), WaypointInterpolation::CatmullRom);
    require(one.has_value() && one.value().sample(Time::min()).value() &&
            one.value().sample(Time::max()).value(), "one point is constant even without a cubic policy");
    require(!WaypointPath<double>::create({}, duration), "empty path rejected");
    require(!WaypointPath<double>::create({0, 1}, Duration::zero()), "multi-point zero duration rejected");
    require(!WaypointPath<double>::create({1}, duration, static_cast<WaypointInterpolation>(99)), "invalid path mode");
    require(!WaypointPath<double>::create({1, std::numeric_limits<double>::quiet_NaN()}, duration), "invalid point");
    require(!WaypointPath<double, DiscreteInterpolation>::create({1, 2}, duration), "discrete path rejected");

    const auto custom = WaypointPath<Coordinate>::create({Coordinate(0), Coordinate(4), Coordinate(0)}, duration,
                                                         WaypointInterpolation::CatmullRom);
    require(custom.has_value() && custom.value().sample(ns(3)).value().x == 2.25, "custom cubic-only path");
    require(!WaypointPath<Coordinate>::create({Coordinate(0), Coordinate(4)}, duration, WaypointInterpolation::CatmullRom),
            "two-point fallback requires linear capability");
    const auto linear = WaypointPath<LinearOnly, LinearOnlyPolicy>::create({LinearOnly(0), LinearOnly(4)}, duration);
    require(linear.has_value() && linear.value().sample(ns(3)).value().x == 1.0, "custom linear path");
    require(!WaypointPath<LinearOnly, LinearOnlyPolicy>::create({LinearOnly(0), LinearOnly(4), LinearOnly(0)}, duration,
                                                               WaypointInterpolation::CatmullRom),
            "Catmull-Rom cannot silently use linear-only policy");

    const auto erased = TypedDefinition<double>::from(path.value());
    require(erased.has_value() && erased.value().duration() == duration &&
            erased.value().sample(ns(3)).value() == 2.25, "path uses shared typed definition contract");
}

struct BoundaryProbe {
    double interpolate(double, double, double) const noexcept { return -123.0; }
};

void exact_path_timing_at_signed_limit() {
    const auto segment = Time::max().nanoseconds() / 5;
    const auto duration = duration_ns(segment * 5);
    const auto path = WaypointPath<double, BoundaryProbe>::create({0, 1, 2, 3, 4, 5}, duration);
    require(path.has_value(), "large duration path builds");
    // The scaled product here exceeds 64 bits. Only a true integer boundary
    // bypasses the custom policy and returns the authored waypoint.
    require(path.value().sample(ns(segment * 4)).value() == 4.0, "exact large waypoint boundary");
    require(path.value().sample(ns(segment * 4 - 1)).value() == -123.0 &&
            path.value().sample(ns(segment * 4 + 1)).value() == -123.0,
            "adjacent canonical ticks do not round into exact waypoint boundary");
}

} // namespace

int main() {
    static_assert(!BuildConfig::strict_enforced ||
                  (BuildConfig::cxx_standard == 201703L && !BuildConfig::rtti_enabled &&
                   !BuildConfig::exceptions_enabled));
    explicit_tangents();
    nonuniform_automatic_and_flat();
    monotonic_curves();
    monotonic_extreme_scales();
    arrays_and_mixed_segments();
    custom_opt_in_and_invalid_modes();
    waypoint_paths();
    exact_path_timing_at_signed_limit();
}
