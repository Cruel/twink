// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#include <array>
#include <cfenv>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <new>

#include <twink/math.hpp>

#include "test_helpers.hpp"

#include "allocation_probe.hpp"

namespace {

using twink::Time;
using twink_test::require;
using twink_test::require_near;

void damping_halves_distance_and_tracks_target() {
    auto result = twink::DampedValue<double>::from_half_life(0.0, 0.25);
    require(result.has_value(), "create a damped value");
    auto& damped = result.value();
    constexpr auto delta = Time::from_nanoseconds(250'000'000);
    require(damped.update(8.0, delta).has_value(), "damp toward first target");
    require_near(damped.value(), 4.0, 1e-14, "one half-life moves halfway");
    require(damped.update(-4.0, delta).has_value(), "damp toward new target");
    require_near(damped.value(), 0.0, 1e-14, "retarget from current value");
}

void smooth_damp_preserves_velocity_across_updates() {
    auto result = twink::SmoothDamp<double>::create(2.0, 0.5);
    require(result.has_value(), "create SmoothDamp");
    auto& smooth = result.value();
    require(smooth.replace_state({2.0, 3.0}).has_value(), "supply value and velocity together");
    constexpr auto delta = Time::from_nanoseconds(250'000'000);
    require(smooth.update(5.0, delta).has_value(), "SmoothDamp step");
    require_near(smooth.value(), 2.725510026077625, 1e-13, "critical reference position");
    require_near(smooth.velocity(), 2.7293879687068503, 1e-13, "critical reference velocity");

    require(smooth.update(2.8, Time::zero()).has_value(), "zero delta with a new target");
    require_near(smooth.velocity(), 2.7293879687068503, 1e-13, "zero delta preserves velocity");
    require(smooth.update(2.8, delta).has_value(), "retarget without clearing velocity");
    require(smooth.value() > 2.8, "supplied momentum can carry SmoothDamp past a target");
    require(smooth.snap(8.0).has_value(), "Snap SmoothDamp");
    require(smooth.value() == 8.0 && smooth.velocity() == 0.0, "Snap clears velocity");
}

void smooth_damp_caps_vector_motion_and_defers_settling() {
    using Vec = std::array<double, 2>;
    auto result = twink::SmoothDamp<Vec>::create({0, 0}, 0.1, 1.0, twink::SettlingTolerance{5.0, 1.0});
    require(result.has_value(), "create capped SmoothDamp");
    auto& smooth = result.value();
    constexpr auto delta = Time::from_nanoseconds(500'000'000);
    require(smooth.update({3, 4}, delta).has_value(), "capped array step");
    require_near(smooth.value()[0], 0.3, 1e-14, "capped displacement keeps x direction");
    require_near(smooth.value()[1], 0.4, 1e-14, "capped displacement keeps y direction");
    require_near(smooth.velocity()[0], 0.6, 1e-14, "capped velocity keeps x direction");
    require_near(smooth.velocity()[1], 0.8, 1e-14, "capped velocity keeps y direction");
    require(std::hypot(smooth.value()[0], smooth.value()[1]) <= 0.5, "displacement magnitude obeys cap");
    require(std::hypot(smooth.velocity()[0], smooth.velocity()[1]) <= 1.0, "velocity magnitude obeys cap");

    const Vec nearby{0.54, 0.72};
    require(smooth.update(nearby, delta).has_value(), "target within settling budget");
    require(smooth.value() == nearby && smooth.velocity() == Vec{}, "settle exactly with zero velocity");

    auto rounded = twink::SmoothDamp<float>::create(1.0f, 0.01, 1.8e-7);
    require(rounded.has_value(), "create capped float SmoothDamp");
    require(rounded.value().update(10.0f, delta).has_value(), "capped float step");
    require(rounded.value().value() == 1.0f, "rounding cannot move farther than the budget");

    const double largest = std::numeric_limits<double>::max();
    auto extreme = twink::SmoothDamp<double>::create(-largest, 0.001, largest).value();
    require(extreme.update(largest, Time::from_nanoseconds(1'000'000'000)).has_value(),
            "speed cap handles opposite finite scalar endpoints");
    require(extreme.value() == 0.0, "one step travels half the distance across the scalar range");
}

void spring_matches_state_space_reference() {
    using twink::Spring;
    struct Reference {
        double damping_ratio;
        double value;
        double velocity;
    };
    // Matrix exponential reference of [x', v'] = [v, -4x - 4*zeta*v],
    // with x measured relative to the target.
    constexpr Reference cases[] = {
        {0.25, 2.9749094131823104, 4.570368872860827},
        {0.999999999999, 2.725510026077890, 2.729387968708594},
        {1.0, 2.725510026077625, 2.729387968706850},
        {1.000000000001, 2.725510026077359, 2.729387968705106},
        {2.0, 2.520830559686912, 1.5440246143699865},
        {1e12, 2.0000000000015, 2.9999999999985e-12},
    };
    constexpr auto delta = Time::from_nanoseconds(250'000'000);
    for (const auto& reference : cases) {
        auto result = Spring<double>::from_natural_frequency(2.0, 2.0, reference.damping_ratio);
        require(result.has_value(), "create spring at natural frequency 2 rad/s");
        auto& spring = result.value();
        require(spring.replace_state({2.0, 3.0}).has_value(), "supply spring velocity");
        require(spring.update(5.0, delta).has_value(), "step spring toward target");
        require_near(spring.value(), reference.value, 1e-14, "spring reference position");
        require_near(spring.velocity(), reference.velocity, 1e-14 * reference.velocity,
                     "spring reference velocity");
    }

    auto extreme = Spring<double>::from_natural_frequency(0.0, 1e150, 1e300);
    require(extreme.has_value(), "create strongly overdamped spring with finite parameters");
    require(extreme.value().update(1.0, Time::from_nanoseconds(1'000'000'000)).has_value(),
            "spring retains the slow mode even when the fast exponent exceeds double range");
    require_near(extreme.value().value(), 5e-151, 1e-165, "strongly overdamped spring position");
    require_near(extreme.value().velocity(), 5e-151, 1e-165, "strongly overdamped spring velocity");
}

void damping_partition_and_parameterizations() {
    using Vec = std::array<double, 2>;
    auto whole = twink::DampedValue<Vec>::from_half_life({3.0, 1.5}, 0.5).value();
    auto split = whole;
    auto time_constant = twink::DampedValue<double>::from_time_constant(3.0, 0.7213475204444817).value();
    const Vec target{7.0, 3.5};
    const auto elapsed = twink::Duration::from_nanoseconds(500'000'000).value();
    const auto part = twink::Duration::from_nanoseconds(10'000'000).value();

    require(whole.update(target, elapsed).has_value(), "damping in one step");
    for (int i = 0; i < 50; ++i) {
        require(split.update(target, part).has_value(), "damping in small steps");
    }
    require(time_constant.update(target[0], elapsed).has_value(), "equivalent time-constant damping");
    require_near(whole.value()[0], 5.0, 2e-13, "damped array reference");
    require_near(whole.value()[1], 2.5, 2e-13, "second damped array component");
    require_near(split.value()[0], whole.value()[0], 2e-13, "damping partition invariance");
    require_near(time_constant.value(), whole.value()[0], 2e-13, "equivalent half-life and time constant");
}

template <typename ScalarMotion, typename VectorMotion>
void compare_motion_partitions(ScalarMotion whole, VectorMotion split) {
    require(whole.replace_state({2.0, -3.0}).has_value(), "scalar initial value and velocity");
    require(split.replace_state({{2.0, -2.0}, {-3.0, 3.0}}).has_value(), "array initial value and velocity");
    require(whole.update(6.0, Time::from_nanoseconds(500'000'000)).has_value(), "scalar one-step advance");

    for (int i = 0; i < 50; ++i) {
        require(split.update({6.0, -6.0}, Time::from_nanoseconds(10'000'000)).has_value(),
                "array partitioned advance");
    }
    require_near(split.value()[0], whole.value(), 2e-13, "analytic position is partition invariant");
    require_near(split.velocity()[0], whole.velocity(), 2e-13, "analytic velocity is partition invariant");
    require_near(split.value()[1], -whole.value(), 2e-13, "array position follows scalar motion");
    require_near(split.velocity()[1], -whole.velocity(), 2e-13, "array velocity follows scalar motion");
}

void velocity_aware_partition_and_parameterizations() {
    using Vec = std::array<double, 2>;
    compare_motion_partitions(twink::SmoothDamp<double>::create(0.0, 0.5).value(),
                              twink::SmoothDamp<Vec>::create({}, 0.5).value());
    for (double ratio : {0.3, 1.0, 2.0, 1e6}) {
        compare_motion_partitions(twink::Spring<double>::from_natural_frequency(0.0, 2.0, ratio).value(),
                                  twink::Spring<Vec>::from_stiffness({}, 4.0, ratio).value());
    }
}

void spring_tracks_changing_targets_and_settles() {
    using twink::Spring;
    auto tracking = Spring<double>::from_stiffness(0.0, 4.0, 0.3).value();
    constexpr auto part = Time::from_nanoseconds(50'000'000);
    for (double target : {1.0, -1.0, 2.0, 7.0}) {
        require(tracking.update(target, part).has_value(), "spring follows continuously supplied targets");
    }
    // Independent matrix-exponential reference across the four target intervals.
    require_near(tracking.value(), 0.07076035166688173, 1e-14, "retargeted spring position");
    require_near(tracking.velocity(), 1.7028829906170946, 1e-14, "retargeted spring velocity");

    auto settled = Spring<float>::from_stiffness(0.0f, 16.0, 0.3,
                                                  twink::SettlingTolerance{0.001, 0.001}).value();
    require(settled.replace_state({1.0f, 5.0f}).has_value(), "supply velocity exactly at target");
    require(settled.update(1.0f, Time::zero()).has_value(), "zero delta leaves settling inactive");
    require(settled.value() == 1.0f && settled.velocity() == 5.0f, "zero delta leaves both state fields");

    require(settled.update(1.0f, Time::from_nanoseconds(1'000)).has_value(), "check settling after a small step");
    require(settled.value() > 1.0f && settled.velocity() > 4.99f, "position tolerance alone cannot settle");

    require(settled.snap(0.0f).has_value(), "reset spring before convergence check");
    require(settled.value() == 0.0f && settled.velocity() == 0.0f, "spring Snap resets position and velocity");
    bool overshot = false;
    for (int i = 0; i < 250; ++i) {
        require(settled.update(1.0f, part).has_value(), "spring converges toward constant target");
        overshot = overshot || settled.value() > 1.0f;
    }
    require(overshot, "underdamped spring overshoots from rest");
    require(settled.value() == 1.0f && settled.velocity() == 0.0f, "spring settles exactly");

    for (double ratio : {1.0, 2.0}) {
        auto crossing = Spring<double>::from_stiffness(0.99, 1.0, ratio).value();
        require(crossing.replace_state({0.99, 1.0}).has_value(), "supply velocity toward target");
        require(crossing.update(1.0, part).has_value(), "step with supplied momentum");
        require(crossing.value() > 1.0, "supplied velocity crosses even with critical or overdamping");
    }
}

void extreme_reactive_steps_preserve_finite_results() {
    const auto second = Time::from_nanoseconds(1'000'000'000);
    const auto half = Time::from_nanoseconds(500'000'000);
    using twink::DampedValue;
    auto damped = DampedValue<double>::from_time_constant(1e308, 1.0 / 746).value();
    require(damped.update(0, second).has_value(), "large initial damped value evolves");
    require_near(damped.value(), 1.0382848095152928e-16, 2e-28, "damped value retains nonzero residual");

    auto whole = twink::Spring<double>::from_natural_frequency(1e308, 746, 1).value();
    auto split = whole;
    require(whole.update(0, second) && split.update(0, half) && split.update(0, half),
            "large initial state produces representable decay");
    require_near(whole.value(), 7.755987527083237e-14, 1e-26, "decay retains nonzero position");
    require_near(whole.value(), split.value(), 1e-26, "partitioned extreme position");
    require_near(whole.velocity(), split.velocity(), 1e-23, "partitioned extreme velocity");

    auto tiny = twink::Spring<double>::from_natural_frequency(1e300, 1e-155, 1).value();
    require(tiny.update(0, Time::from_nanoseconds(1)).has_value(), "tiny phase evolves finite state");
    require_near(tiny.velocity(), -1e-19, 1e-23, "velocity survives the tiny squared frequency");

    auto fast = twink::Spring<double>::from_natural_frequency(1, 1e308, 1e-309).value();
    require(fast.update(1.0, Time::from_nanoseconds(10'000'000'000)).has_value() &&
                fast.value() == 1 && fast.velocity() == 0,
            "huge oscillation phase keeps equilibrium finite");

    using Vec = std::array<double, 2>;
    const double max = std::numeric_limits<double>::max();
    auto capped = twink::SmoothDamp<Vec>::create({-max, -max}, 0.01, max).value();
    require(capped.update({max, max}, Time::from_nanoseconds(2'000'000'000)).has_value(),
            "large vector step has a representable capped endpoint");
    require_near(capped.value()[0] / max, std::sqrt(2.0) - 1, 1e-14, "large capped vector x");
    require_near(capped.value()[1] / max, std::sqrt(2.0) - 1, 1e-14, "large capped vector y");
}

// Scale the independent matrix-exponential witnesses through the ordinary
// projection range and beyond both boundaries. Scaling by powers of two
// does not introduce additional rounding into the supplied inputs.
template <typename Scalar>
void projection_range_references() {
    using Vec = std::array<Scalar, 2>;
    constexpr auto delta = Time::from_nanoseconds(250'000'000);
    const double tolerance = std::is_same_v<Scalar, float> ? 1e-6 : 2e-14;
    struct Reference { double ratio, position, velocity; };
    constexpr Reference cases[] = {
        {0.25, 2.9749094131823104, 4.570368872860827},
        {1.0, 2.725510026077625, 2.729387968706850},
        {2.0, 2.520830559686912, 1.5440246143699865},
    };
    for (int exponent : {-66, -63, 0, 60, 65}) {
        const Scalar scale = std::ldexp(Scalar(1), exponent);
        auto damped = twink::DampedValue<Vec>::from_half_life({2 * scale, -2 * scale}, 0.25).value();
        auto scalar_damped = twink::DampedValue<Scalar>::from_half_life(2 * scale, 0.25).value();
        require(damped.update({4 * scale, -4 * scale}, delta) && scalar_damped.update(4 * scale, delta),
                "scaled damping update");
        require_near(damped.value()[0] / scale, 3, tolerance, "scaled half-life reference");
        require(damped.value()[0] == scalar_damped.value() && damped.value()[1] == -scalar_damped.value(),
                "scaled damping scalar/array parity");

        for (const auto& reference : cases) {
            auto motion = twink::Spring<Vec>::from_natural_frequency({}, 2, reference.ratio).value();
            auto scalar = twink::Spring<Scalar>::from_natural_frequency(0, 2, reference.ratio).value();
            require(motion.replace_state({{2 * scale, -2 * scale}, {3 * scale, -3 * scale}}) &&
                        scalar.replace_state({2 * scale, 3 * scale}), "scaled spring state");
            auto partitioned = motion;
            require(motion.update({5 * scale, -5 * scale}, delta) && scalar.update(5 * scale, delta),
                    "scaled spring update");
            for (int i = 0; i < 25; ++i) {
                require(partitioned.update({5 * scale, -5 * scale}, Time::from_nanoseconds(10'000'000)).has_value(),
                        "scaled partition");
            }
            require_near(motion.value()[0] / scale, reference.position, tolerance, "scaled spring position");
            require_near(motion.velocity()[0] / scale, reference.velocity, tolerance, "scaled spring velocity");
            require(motion.value()[0] == scalar.value() && motion.velocity()[0] == scalar.velocity() &&
                        motion.value()[1] == -scalar.value() && motion.velocity()[1] == -scalar.velocity(),
                    "scaled spring scalar/array parity");
            require_near(partitioned.value()[0] / scale, reference.position, 5 * tolerance, "scaled position partition");
            require_near(partitioned.velocity()[0] / scale, reference.velocity, 5 * tolerance, "scaled velocity partition");
        }
    }
}

void projection_cancellation_and_rounding() {
    constexpr auto second = Time::from_nanoseconds(1'000'000'000);
    const double residual = std::ldexp(1.0, -30);
    auto damped = twink::DampedValue<double>::from_half_life(1, 1).value();
    require(damped.update(-1 + residual, second).has_value(), "damping cancellation step");
    require_near(damped.value(), residual / 2, 2e-16, "small residual survives opposite-sign blend");

    auto spring = twink::Spring<double>::from_natural_frequency(1, 2, 1).value();
    const double velocity_residual = std::ldexp(1.0, -20);
    require(spring.replace_state({1, -3 + velocity_residual}) && spring.update(0, second),
            "spring cancellation step");
    // Independent critical solution: x(t) = (x0 + (v0 + w*x0)*t)*exp(-w*t).
    require_near(spring.value(), 1.2906578372632284e-7, 2e-16, "nested projection preserves cancellation residual");

    const float min = std::numeric_limits<float>::denorm_min();
    auto tiny = twink::DampedValue<float>::from_half_life(4 * min, 1).value();
    require(tiny.update(0, second) && tiny.value() == 2 * min,
            "subnormal state retains representable result");

    // Exactly representable floats on either side of a storage midpoint.
    // Choose weights sufficiently far from the tie that libm variation is immaterial.
    const float next = std::nextafter(1.0f, 2.0f);
    auto below = twink::DampedValue<float>::from_half_life(1, 1).value();
    auto above = below;
    require(below.update(next, Time::from_nanoseconds(999'000'000)) && below.value() == 1.0f,
            "projection rounds below midpoint");
    require(above.update(next, Time::from_nanoseconds(1'001'000'000)) && above.value() == next,
            "projection rounds above midpoint");

    // Zero-component signed-zero preservation across repeated steps and rounding modes.
    using Vec3 = std::array<double, 3>;
    const auto frame = Time::from_nanoseconds(16'000'000);
    auto check_signed_zero_step = [&]() {
        const Vec3 neg_zero{-0.0, 0.0, -0.0};
        const Vec3 pos_zero{0.0, -0.0, 0.0};
        auto sp_reused = twink::Spring<Vec3>::from_natural_frequency(neg_zero, 5.0, 0.4).value();
        require(sp_reused.update(pos_zero, frame).has_value(), "zero-component spring first step");
        const auto after_first = sp_reused.state();
        require(sp_reused.update(neg_zero, frame).has_value(), "zero-component spring second step");
        auto sp_fresh = twink::Spring<Vec3>::from_natural_frequency(after_first.value, 5.0, 0.4).value();
        require(sp_fresh.replace_state(after_first).has_value(), "fresh spring copies state");
        require(sp_fresh.update(neg_zero, frame).has_value(), "fresh spring matches reused second step");
        require(std::memcmp(&sp_reused.value(), &sp_fresh.value(), sizeof(Vec3)) == 0 &&
                    std::memcmp(&sp_reused.velocity(), &sp_fresh.velocity(), sizeof(Vec3)) == 0,
                "zero-component signed-zero bits match fresh instance");
    };
    check_signed_zero_step();

    // Repeated delta, varied delta, snap, and mid-stream rounding-mode transitions must match fresh steps.
    auto check_reused_matches_fresh = [&](const Vec3& target, Time dt,
                                          twink::DampedValue<Vec3>& damped,
                                          twink::SmoothDamp<Vec3>& smooth,
                                          twink::Spring<Vec3>& spring) {
        auto fresh_damped = twink::DampedValue<Vec3>::from_half_life(damped.value(), 0.25, 1e-6).value();
        auto fresh_smooth = twink::SmoothDamp<Vec3>::create(smooth.value(), 0.2, {},
                                                            twink::SettlingTolerance{1e-6, 1e-6}).value();
        auto fresh_spring = twink::Spring<Vec3>::from_natural_frequency(spring.value(), 5.0, 0.4,
                                                                        twink::SettlingTolerance{1e-6, 1e-6}).value();
        require(fresh_smooth.replace_state(smooth.state()).has_value() &&
                    fresh_spring.replace_state(spring.state()).has_value(),
                "copy reactive state to fresh reference");
        require(damped.update(target, dt).has_value() && fresh_damped.update(target, dt).has_value(),
                "damped step succeeds");
        require(smooth.update(target, dt).has_value() && fresh_smooth.update(target, dt).has_value(),
                "smooth step succeeds");
        require(spring.update(target, dt).has_value() && fresh_spring.update(target, dt).has_value(),
                "spring step succeeds");
        require(std::memcmp(&damped.value(), &fresh_damped.value(), sizeof(Vec3)) == 0,
                "cached damped value matches fresh computation bit-for-bit");
        require(std::memcmp(&smooth.value(), &fresh_smooth.value(), sizeof(Vec3)) == 0 &&
                    std::memcmp(&smooth.velocity(), &fresh_smooth.velocity(), sizeof(Vec3)) == 0,
                "cached smooth state matches fresh computation bit-for-bit");
        require(std::memcmp(&spring.value(), &fresh_spring.value(), sizeof(Vec3)) == 0 &&
                    std::memcmp(&spring.velocity(), &fresh_spring.velocity(), sizeof(Vec3)) == 0,
                "cached spring state matches fresh computation bit-for-bit");
    };

    auto damped3 = twink::DampedValue<Vec3>::from_half_life({1.0, -0.5, 0.0}, 0.25, 1e-6).value();
    auto smooth3 = twink::SmoothDamp<Vec3>::create({1.0, -0.5, 0.0}, 0.2, {},
                                                   twink::SettlingTolerance{1e-6, 1e-6}).value();
    auto spring3 = twink::Spring<Vec3>::from_natural_frequency({1.0, -0.5, 0.0}, 5.0, 0.4,
                                                               twink::SettlingTolerance{1e-6, 1e-6}).value();
    const auto half_frame = Time::from_nanoseconds(8'000'000);
    check_reused_matches_fresh({2.3, -1.7, 0.0}, frame, damped3, smooth3, spring3);
    check_reused_matches_fresh({-0.4, 3.2, 0.5}, frame, damped3, smooth3, spring3);
    check_reused_matches_fresh({0.9, -2.1, 0.0}, half_frame, damped3, smooth3, spring3);
    require(damped3.snap({0.0, 0.0, 0.0}).has_value() &&
                smooth3.snap({0.0, 0.0, 0.0}).has_value() &&
                spring3.snap({0.0, 0.0, 0.0}).has_value(),
            "snap preserves cache validity");
    check_reused_matches_fresh({1.25, -0.75, 0.0}, frame, damped3, smooth3, spring3);

    const int original_rounding = std::fegetround();
#ifdef FE_DOWNWARD
    if (std::fesetround(FE_DOWNWARD) == 0) {
        check_signed_zero_step();
        check_reused_matches_fresh({-1.1, 2.4, -0.0}, frame, damped3, smooth3, spring3);
    }
#endif
#ifdef FE_UPWARD
    if (std::fesetround(FE_UPWARD) == 0) {
        check_signed_zero_step();
        check_reused_matches_fresh({3.7, -0.9, 0.0}, frame, damped3, smooth3, spring3);
    }
#endif
#ifdef FE_TOWARDZERO
    if (std::fesetround(FE_TOWARDZERO) == 0) {
        check_signed_zero_step();
        check_reused_matches_fresh({-2.2, 1.8, -0.0}, frame, damped3, smooth3, spring3);
    }
#endif
    if (original_rounding != -1) {
        std::fesetround(original_rounding);
    }
    check_reused_matches_fresh({0.25, -0.125, 0.0}, frame, damped3, smooth3, spring3);
}

void invalid_damping_leaves_state_unchanged() {
    using Damped = twink::DampedValue<double>;
    using twink::ErrorCode;
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double infinity = std::numeric_limits<double>::infinity();
    require(!Damped::from_half_life(0.0, infinity), "reject nonfinite half-life");
    require(!Damped::from_time_constant(0.0, 0.0), "reject zero time constant");
    require(!Damped::from_time_constant(0.0, 1.0, -1.0), "reject negative position tolerance");
    require(!Damped::from_half_life(nan, 1.0), "reject nonfinite initial value");

    auto damped = Damped::from_half_life(2.0, 1.0, 5.0).value();
    require(!damped.replace_value(infinity), "reject nonfinite replacement");
    require(damped.update(4.0, Time::from_nanoseconds(-1)).error() == ErrorCode::NegativeDelta,
            "reject negative canonical delta");
    require(!damped.update(nan, Time::zero()), "validate targets even at zero delta");
    require(damped.update(4.0, Time::zero()).has_value(), "accept valid zero delta");
    require(damped.value() == 2.0, "invalid inputs and zero delta leave position unchanged");

    require(damped.update(4.0, Time::from_nanoseconds(1)).has_value(), "damping settles on positive delta");
    require(damped.value() == 4.0, "damping settles exactly to target");
    require(damped.replace_value(5.0).has_value() && damped.value() == 5.0, "replace damping value");
    require(damped.snap(6.0).has_value() && damped.value() == 6.0, "Snap damping");
}

template <typename Motion>
void check_velocity_aware_validation(Motion motion) {
    using Vec = std::array<double, 2>;
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const Vec value{1.0, 2.0};
    const Vec velocity{3.0, 4.0};
    require(motion.replace_state({value, velocity}).has_value(), "replace full array state");
    require(!motion.replace_state({{5.0, 6.0}, {7.0, nan}}), "reject partially invalid velocity");
    require(!motion.snap({nan, 1.0}), "reject invalid Snap");
    require(!motion.update({1.0, nan}, Time::from_nanoseconds(1)), "reject invalid array target");
    require(motion.update({}, Time::from_nanoseconds(-1)).error() == twink::ErrorCode::NegativeDelta,
            "reject negative delta with valid state");
    require(motion.state().value == value && motion.state().velocity == velocity,
            "failed updates and replacements preserve both state fields");
}

void invalid_velocity_aware_parameters_and_state() {
    using Vec = std::array<double, 2>;
    using twink::SmoothDamp;
    using twink::Spring;
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double infinity = std::numeric_limits<double>::infinity();
    require(!SmoothDamp<Vec>::create({0.0, infinity}, 1.0), "reject nonfinite SmoothDamp initial value");
    require(!SmoothDamp<double>::create(0.0, -1.0), "reject negative SmoothDamp time constant");
    require(!SmoothDamp<double>::create(0.0, 1.0, 0.0), "reject zero SmoothDamp speed cap");
    require(!SmoothDamp<double>::create(0.0, 1.0, infinity), "reject infinite SmoothDamp speed cap");
    require(!SmoothDamp<double>::create(0.0, 1.0, {}, twink::SettlingTolerance{1.0, nan}),
            "reject nonfinite velocity tolerance");

    require(!Spring<Vec>::from_stiffness({nan, 0.0}, 1.0, 1.0), "reject nonfinite spring initial value");
    require(!Spring<double>::from_stiffness(0.0, -1.0, 1.0), "reject negative stiffness");
    require(!Spring<double>::from_natural_frequency(0.0, nan, 1.0), "reject nonfinite natural frequency");
    require(!Spring<double>::from_natural_frequency(0.0, 1.0, 0.0), "reject zero damping ratio");
    require(!Spring<double>::from_natural_frequency(0.0, 1.0, infinity), "reject infinite damping ratio");
    require(!Spring<double>::from_stiffness(0.0, 1.0, 1.0, twink::SettlingTolerance{-1.0, 1.0}),
            "reject negative position tolerance");

    check_velocity_aware_validation(SmoothDamp<Vec>::create({}, 1.0).value());
    check_velocity_aware_validation(Spring<Vec>::from_stiffness({}, 1.0, 0.5).value());

    const auto delta = twink::Duration::from_nanoseconds(10'000'000'000).value();
    auto overflow = SmoothDamp<float>::create(0.0f, 100.0).value();
    const float largest = std::numeric_limits<float>::max();
    require(overflow.replace_state({0.0f, largest}).has_value(), "finite maximum velocity can be supplied");
    require(!overflow.update(0.0f, delta), "reject a step whose position exceeds the state range");
    require(overflow.value() == 0.0f && overflow.velocity() == largest,
            "failed step does not commit either state field");
}

template <typename Motion, typename T>
void require_allocation_free(Motion motion, const T& target) {
    constexpr auto delta = Time::from_nanoseconds(16'000'000);
    const auto before = allocations.load(std::memory_order_relaxed);
    bool valid = motion.snap(T{}).has_value();
    for (int i = 0; i < 100; ++i) {
        valid = motion.update(target, delta).has_value() && valid;
    }
    const auto count = allocations.load(std::memory_order_relaxed) - before;
    require(valid && motion.value() != T{}, "measured updates execute and affect state");
    require(count == 0, "ordinary Snap and repeated steps allocate no heap memory");
    std::cout << "Reactive window (snap + 100 updates): " << count << " allocations\n";
}

template <typename T>
void allocation_windows() {
    using Vec = std::array<T, 2>;
    const Vec target{T(3), T(-4)};
    require_allocation_free(twink::DampedValue<T>::from_half_life(T(0), 0.5).value(), T(2));
    require_allocation_free(twink::DampedValue<Vec>::from_half_life({}, 0.5).value(), target);
    for (double max_speed : {1.0, 10.0}) {
        require_allocation_free(twink::SmoothDamp<T>::create(T(0), 0.5, max_speed).value(), T(2));
        require_allocation_free(twink::SmoothDamp<Vec>::create({}, 0.5, max_speed).value(), target);
    }
    require_allocation_free(twink::SmoothDamp<T>::create(T(0), 0.5).value(), T(2));
    require_allocation_free(twink::SmoothDamp<Vec>::create({}, 0.5).value(), target);
    for (double ratio : {0.4, 1.0, 1.4}) {
        require_allocation_free(twink::Spring<T>::from_stiffness(T(0), 4.0, ratio).value(), T(2));
        require_allocation_free(twink::Spring<Vec>::from_stiffness({}, 4.0, ratio).value(), target);
    }
}

void allocation_free_scalar_and_array_motion() {
    allocation_windows<float>();
    allocation_windows<double>();
}

} // namespace

int main() {
    damping_halves_distance_and_tracks_target();
    smooth_damp_preserves_velocity_across_updates();
    smooth_damp_caps_vector_motion_and_defers_settling();
    spring_matches_state_space_reference();
    damping_partition_and_parameterizations();
    velocity_aware_partition_and_parameterizations();
    spring_tracks_changing_targets_and_settles();
    extreme_reactive_steps_preserve_finite_results();
    projection_range_references<float>();
    projection_range_references<double>();
    projection_cancellation_and_rounding();
    invalid_damping_leaves_state_unchanged();
    invalid_velocity_aware_parameters_and_state();
    allocation_free_scalar_and_array_motion();
}
