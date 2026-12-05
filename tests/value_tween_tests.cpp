// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#include <chrono>
#include <cstdlib>
#include <limits>
#include <new>

#if defined(_MSC_VER)
#include <malloc.h>
#endif

#include <twink/evaluation.hpp>

#include "test_helpers.hpp"

namespace {

// This executable is single-threaded. Count ordinary and aligned allocations,
// including those made through the library's default nothrow and array forms.
std::size_t allocations = 0;

void* count_allocation(void* memory) {
    if (memory == nullptr) {
#if defined(__cpp_exceptions) || defined(_CPPUNWIND)
        throw std::bad_alloc{};
#else
        std::abort();
#endif
    }
    ++allocations;
    return memory;
}

} // namespace

void* operator new(std::size_t size) {
    return count_allocation(std::malloc(size == 0 ? 1 : size));
}

void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { ::operator delete(memory); }

void* operator new(std::size_t size, std::align_val_t alignment) {
    const auto align = static_cast<std::size_t>(alignment);
#if defined(_MSC_VER)
    return count_allocation(_aligned_malloc(size == 0 ? 1 : size, align));
#else
    // aligned_alloc requires a positive multiple of alignment.
    const auto remainder = size % align;
    const auto padding = size == 0 ? align : (align - remainder) % align;
    if (size > std::numeric_limits<std::size_t>::max() - padding) {
        return count_allocation(nullptr);
    }
    return count_allocation(std::aligned_alloc(align, size + padding));
#endif
}

void operator delete(void* memory, std::align_val_t) noexcept {
#if defined(_MSC_VER)
    _aligned_free(memory);
#else
    std::free(memory);
#endif
}

void operator delete(void* memory, std::size_t, std::align_val_t alignment) noexcept {
    ::operator delete(memory, alignment);
}

namespace {

using namespace std::chrono_literals;
using twink::Duration;
using twink::Easing;
using twink::EasingPreset;
using twink::ErrorCode;
using twink::Result;
using twink::Time;
using twink::Tween;
using twink::ValueTween;
using twink::ValueTweenStatus;
using twink_test::require;
using twink_test::require_near;

struct NoAllocations {
    const std::size_t initial = allocations;

    ~NoAllocations() {
        require(allocations == initial, "scalar Value Tween operations allocate no C++ heap storage");
    }
};

void test_sine_fade() {
    ValueTween<double> opacity(0.25);
    const NoAllocations no_allocations;
    require(opacity.value() == 0.25 && opacity.progress() == 1.0 &&
                opacity.status() == ValueTweenStatus::Idle && !opacity.active() && !opacity.completed(),
            "initial value is idle and settled");

    auto fade = Tween<double>::create(0.0, 1.0, 500ms, EasingPreset::SineIn).value();
    opacity.start(fade);
    require(opacity.value() == 0.0 && opacity.progress() == 0.0 &&
                opacity.status() == ValueTweenStatus::Active && opacity.active() && !opacity.completed(),
            "explicit transition starts at its authored source and progress zero");

    require(opacity.update(Duration::from_chrono(250ms).value()).has_value(), "fade advances");
    require_near(opacity.value(), 0.2928932188134524, 1e-15, "sine-in fade value at 250 ms");
    require(opacity.progress() == 0.5 && opacity.active(), "fade progress is raw elapsed time");

    require(opacity.update(Duration::from_nanoseconds(249999999).value()).has_value() && opacity.active(),
            "fade is still active one tick before the endpoint");
    require(opacity.update(Duration::from_nanoseconds(1).value()).has_value(), "fade reaches its endpoint");
    require(opacity.value() == 1.0 && opacity.progress() == 1.0 &&
                opacity.status() == ValueTweenStatus::Completed && opacity.completed() && !opacity.active(),
            "fade completes at the exact canonical boundary");
}

void test_interrupt_and_restart() {
    ValueTween<double> value(0.0);
    const NoAllocations no_allocations;
    require(value.retarget(8.0, 100ms).has_value(), "retarget starts from an idle value");
    require(value.update(Duration::from_chrono(25ms).value()).has_value(), "advance first transition");
    require(value.value() == 2.0 && value.progress() == 0.25, "first transition at quarter time");

    require(value.retarget(10.0, 100ms).has_value(), "retarget while active");
    require(value.value() == 2.0 && value.progress() == 0.0 && value.active(),
            "retarget starts at the current interpolated value");
    require(value.update(Duration::from_chrono(50ms).value()).has_value(), "advance new transition");
    require(value.value() == 6.0 && value.progress() == 0.5, "new transition begins at retarget value");

    value.cancel();
    value.cancel();
    require(value.update(Duration::max()).has_value(), "cancelled tween ignores a valid delta");
    require(value.value() == 6.0 && value.progress() == 0.5 &&
                value.status() == ValueTweenStatus::Cancelled && !value.active() && !value.completed(),
            "cancel retains value and progress with a distinct terminal status");

    require(value.restart().has_value(), "cancel retains the transition for restart");
    require(value.value() == 2.0 && value.progress() == 0.0 && value.active(),
            "restart after cancellation restores the retained source");
    require(value.update(Duration::from_chrono(150ms).value()).has_value(), "advance beyond duration");
    require(value.value() == 10.0 && value.progress() == 1.0 && value.completed(),
            "a representable overshoot in elapsed time completes at the destination");
    value.cancel();
    require(value.completed(), "cancelling a completed tween preserves completion");

    require(value.restart().has_value() && value.value() == 2.0 && value.active(),
            "completed transition can restart");
    value.snap(5.0);
    value.cancel();
    require(value.update(Duration::max()).has_value(), "idle tween ignores a valid delta");
    require(value.value() == 5.0 && value.progress() == 1.0 &&
                value.status() == ValueTweenStatus::Idle && !value.active() && !value.completed(),
            "snap assigns the exact value and clears the transition");
    const auto restart = value.restart();
    require(!restart && restart.error() == ErrorCode::InvalidDefinition && value.value() == 5.0,
            "restart fails after snap without changing the settled value");

    require(value.retarget(9.0, Duration::zero()).has_value(), "start zero-duration transition");
    require(value.value() == 9.0 && value.progress() == 1.0 && value.completed() && !value.active(),
            "zero duration immediately completes");
    require(value.restart().has_value() && value.value() == 9.0 && value.completed(),
            "restarting zero duration immediately completes again");
}

void require_error(const Result<void>& result, ErrorCode expected, const char* message) {
    require(!result && result.error() == expected, message);
}

void test_invalid_operations_preserve_transition() {
    ValueTween<double> value(2.0);
    const NoAllocations no_allocations;
    require_error(value.update(-1ns), ErrorCode::NegativeDelta, "validate deltas even when idle");
    require(value.retarget(10.0, 100ms).has_value(), "start transition for invalid-operation test");
    require(value.update(25ms).has_value(), "advance before invalid operations");

    require_error(value.update(Time::from_nanoseconds(-1)), ErrorCode::NegativeDelta,
                  "reject a negative canonical delta");
    require_error(value.update(std::chrono::duration<double, std::nano>(-0.25)), ErrorCode::NegativeDelta,
                  "reject a negative chrono delta before rounding");
    require_error(value.update(std::chrono::duration<double>(std::numeric_limits<double>::quiet_NaN())),
                  ErrorCode::NonFiniteValue, "reject a nonfinite chrono delta");
    require_error(value.update(std::chrono::duration<double>(std::numeric_limits<double>::infinity())),
                  ErrorCode::NonFiniteValue, "reject an infinite chrono delta");
    require_error(value.update(std::chrono::duration<double>(1e12)),
                  ErrorCode::TimeOverflow, "reject overflow converting delta to canonical time");
    require_error(value.update(Time::max()), ErrorCode::TimeOverflow, "reject overflow adding elapsed time");
    require_error(value.retarget(100.0, -1ns), ErrorCode::NegativeDuration, "reject negative retarget duration");
    require_error(value.retarget(std::numeric_limits<double>::infinity(), 100ms),
                  ErrorCode::NonFiniteValue, "reject nonfinite retarget endpoint");
    require_error(value.retarget(100.0, 100ms, static_cast<EasingPreset>(255)),
                  ErrorCode::InvalidArgument, "reject invalid retarget easing");
    require(value.update(std::chrono::duration<double, std::nano>(0.75)).has_value(),
            "positive sub-nanosecond delta rounds to zero");
    require(value.value() == 4.0 && value.progress() == 0.25 && value.active(),
            "invalid operations and a zero delta preserve the active state");
    require(value.update(75ms).has_value() && value.value() == 10.0 && value.completed(),
            "original transition remains available after rejected operations");

    const auto bad_easing = Easing::from_function([](double) noexcept {
        return std::numeric_limits<double>::quiet_NaN();
    }).value();
    require(value.retarget(20.0, 100ms, bad_easing).has_value(), "start transition with a custom ease");
    require_error(value.update(50ms), ErrorCode::NonFiniteValue, "propagate a failed interior sample");
    require(value.value() == 10.0 && value.progress() == 0.0 && value.active(),
            "failed evaluation does not commit elapsed time, value or status");
    require(value.update(100ms).has_value() && value.value() == 20.0 && value.completed(),
            "exact endpoint can still be reached after a failed interior sample");

    require_error(value.update(-1ns), ErrorCode::NegativeDelta, "validate deltas after completion");
    require(value.update(Duration::max()).has_value() &&
                value.value() == 20.0 && value.progress() == 1.0 && value.completed(),
            "completed tween preserves its endpoint, including after a valid maximum delta");
    require(value.restart().has_value(), "restart before cancelling");
    value.cancel();
    require_error(value.update(-1ns), ErrorCode::NegativeDelta, "validate deltas after cancellation");
    require(value.value() == 10.0 && value.progress() == 0.0 && value.status() == ValueTweenStatus::Cancelled,
            "invalid deltas leave a cancelled tween unchanged");
}

void test_arbitrary_time_sampling_and_partitioned_updates() {
    ValueTween<double> one_step(0.0);
    ValueTween<double> three_steps(0.0);
    const NoAllocations no_allocations;
    const auto definition = Tween<double>::create(0.0, 16.0, 500ms, EasingPreset::QuadIn).value();
    one_step.start(definition);
    three_steps.start(definition);
    require(one_step.update(250ms).has_value(), "advance one canonical partition");
    require(three_steps.update(71ms).has_value() && three_steps.update(101ms).has_value() &&
                three_steps.update(78ms).has_value(),
            "advance multiple canonical partitions");

    const auto late = definition.sample(Time::from_chrono(750ms).value());
    const auto half = definition.sample(Time::from_chrono(250ms).value());
    const auto early = definition.sample(Time::from_nanoseconds(-1));
    const auto half_again = definition.sample(Time::from_chrono(250ms).value());
    require(late.is_present() && late.value() == 16.0 && early.is_present() && early.value() == 0.0,
            "pure transition samples hold endpoints outside the interval");
    require(half.is_present() && half.value() == 4.0 && half_again.is_present() && half_again.value() == 4.0,
            "out-of-order pure sampling returns the same value at the same instant");
    require(one_step.value() == 4.0 && three_steps.value() == 4.0 &&
                one_step.progress() == 0.5 && three_steps.progress() == 0.5,
            "sampling leaves controllers unchanged and equal canonical times yield identical results");

    const auto instant = Tween<double>::create(4.0, 9.0, Duration::zero()).value();
    const auto before_instant = instant.sample(Time::from_nanoseconds(-1));
    const auto at_instant = instant.sample(Time::zero());
    require(before_instant.is_present() && before_instant.value() == 4.0 &&
                at_instant.is_present() && at_instant.value() == 9.0,
            "pure zero-duration sampling switches values at time zero");
}

struct Point {
    double x;
    double y;
};

struct PointInterpolation {
    explicit PointInterpolation(double scale) noexcept : scale(scale) {}
    PointInterpolation(PointInterpolation&&) noexcept = default;

    Point interpolate(const Point& from, const Point& to, double progress) const noexcept {
        return Point{from.x + (to.x - from.x) * progress * scale,
                     from.y + (to.y - from.y) * progress * scale};
    }

    double scale;
};

void test_custom_interpolation_and_overshooting_ease() {
    ValueTween<Point, PointInterpolation> value(Point{1.0, 2.0});
    const auto overshoot = Easing::from_function([](double progress) noexcept { return 3.0 * progress; }).value();
    {
        PointInterpolation policy(2.0);
        require(value.retarget(Point{3.0, 6.0}, 100ms, overshoot, std::move(policy)).has_value(),
                "retarget owns a move-only custom interpolation policy");
        policy.scale = 100.0;
    }
    require(value.update(50ms).has_value(), "advance using the retained policy");
    require(value.value().x == 7.0 && value.value().y == 14.0 && value.progress() == 0.5 && value.active(),
            "custom value overshoots while raw progress remains bounded");
    require(value.update(50ms).has_value(), "complete the custom transition");
    require(value.value().x == 3.0 && value.value().y == 6.0 && value.progress() == 1.0 && value.completed(),
            "custom interpolation settles at the exact destination");
}

} // namespace

int main() {
    test_sine_fade();
    test_interrupt_and_restart();
    test_invalid_operations_preserve_transition();
    test_arbitrary_time_sampling_and_partitioned_updates();
    test_custom_interpolation_and_overshooting_ease();
}
