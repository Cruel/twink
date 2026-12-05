// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#include <twink/evaluation.hpp>

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <new>
#include <type_traits>
#if defined(TWINK_TEST_CONCURRENT_SAMPLING)
#include <thread>
#endif

#include "test_helpers.hpp"

namespace {
std::atomic_size_t allocations{0};

void* count_allocation(std::size_t size) noexcept {
    allocations.fetch_add(1, std::memory_order_relaxed);
    return std::malloc(size == 0 ? 1 : size);
}
}

void* operator new(std::size_t size) {
    if (auto* memory = count_allocation(size)) {
        return memory;
    }
    std::abort();
}

void* operator new[](std::size_t size) { return ::operator new(size); }
void* operator new(std::size_t size, const std::nothrow_t&) noexcept { return count_allocation(size); }
void* operator new[](std::size_t size, const std::nothrow_t&) noexcept { return count_allocation(size); }
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete[](void* memory) noexcept { ::operator delete(memory); }
void operator delete(void* memory, std::size_t) noexcept { ::operator delete(memory); }
void operator delete[](void* memory, std::size_t) noexcept { ::operator delete(memory); }
void operator delete(void* memory, const std::nothrow_t&) noexcept { ::operator delete(memory); }
void operator delete[](void* memory, const std::nothrow_t&) noexcept { ::operator delete(memory); }

namespace {

using namespace twink;
using twink_test::require;
using twink_test::require_near;

constexpr Time ns(std::int64_t ticks) noexcept {
    return Time::from_nanoseconds(ticks);
}

void test_builder_snapshots_edited_keys() {
    KeyframeTrackBuilder<double> builder;
    builder.keys().push_back({ns(3), 12.0, KeyframeSegment::Linear, EasingPreset::QuadIn});
    builder.keys().push_back({ns(11), 28.0});
    const auto original = builder.build();
    require(original.has_value(), "ordered keys build");
    const auto& track = original.value();
    static_assert(std::is_const_v<std::remove_reference_t<decltype(track.keys()[0])>>);
    require(track.duration().as_time() == ns(11), "natural duration measured from origin");
    require(track.keys().size() == 2 && track.keys()[0].time == ns(3) &&
                track.keys()[0].segment == KeyframeSegment::Linear &&
                track.keys()[0].easing.preset() == EasingPreset::QuadIn,
            "authored key time, easing and outgoing mode are inspectable");

    builder.keys()[0].value = 20.0;
    auto bezier = CubicBezierEasing::create(0.1, 0.2, 0.3, 1.2);
    require(bezier.has_value(), "custom cubic Bézier is valid");
    builder.keys()[0].easing = bezier.value();
    builder.set_duration(Duration::from_nanoseconds(14).value());
    const auto edited = builder.build();
    require(edited.has_value(), "edited keys build again");
    require(edited.value().duration().as_time() == ns(14) && edited.value().keys()[0].value == 20.0,
            "edited definition retains explicit duration and revised value");
    const auto edited_easing = edited.value().keys()[0].easing.bezier();
    require(edited_easing && edited_easing->x1() == 0.1 && edited_easing->y1() == 0.2 &&
                edited_easing->x2() == 0.3 && edited_easing->y2() == 1.2,
            "editor can inspect the original cubic Bézier controls");
    require(track.duration().as_time() == ns(11) && track.keys()[0].value == 12.0,
            "builder edits leave prior definition intact");
}

template <typename T>
void require_value(const Sample<T>& sample, const T& expected, const char* message) {
    require(sample.is_present() && sample.value() == expected, message);
}

void test_scrub_mixed_segments() {
    KeyframeTrackBuilder<double> builder;
    builder.keys() = {{ns(4), 0.0, KeyframeSegment::Linear, EasingPreset::QuadIn},
                      {ns(12), 16.0, KeyframeSegment::Step},
                      {ns(17), 30.0},
                      {ns(21), 50.0}};
    builder.set_duration(Duration::from_nanoseconds(29).value());
    const auto built = builder.build();
    require(built.has_value(), "mixed track builds");
    const auto track = built.value();
    require_value(track.sample(ns(16)), 16.0, "step holds until the next key");
    require_value(track.sample(ns(8)), 4.0, "eased segment uses outgoing QuadIn easing");
    require_value(track.sample(ns(17)), 30.0, "right-continuous step changes at the key time");
    require_value(track.sample(ns(19)), 40.0, "next linear segment can be scrubbed in any order");
    require_value(track.sample(ns(12)), 16.0, "continuous segment ends at authored value");
    require_value(track.sample(ns(-1)), 0.0, "default pre-extrapolation holds first value");
    require_value(track.sample(ns(29)), 50.0, "default post-extrapolation holds through duration");
}

void test_left_continuous_step_boundaries() {
    enum class State { First, Middle, Last };
    KeyframeTrackBuilder<State> builder;
    builder.set_discrete_mode(DiscreteMode::LeftContinuous);
    builder.keys() = {{ns(4), State::First, KeyframeSegment::Step},
                      {ns(12), State::Middle, KeyframeSegment::Step},
                      {ns(17), State::Last}};
    const auto built = builder.build();
    require(built.has_value(), "opaque enum is supported by step segments");
    const auto track = built.value();
    require_value(track.sample(ns(4)), State::First, "exact first key keeps its authored value");
    require_value(track.sample(ns(5)), State::First, "first key holds after its timestamp");
    require_value(track.sample(ns(11)), State::First, "left-continuous step holds before interior key");
    require_value(track.sample(ns(12)), State::First, "interior key takes the left limit");
    require_value(track.sample(ns(13)), State::Middle, "changed value begins one tick later");
    require_value(track.sample(ns(16)), State::Middle, "interior value holds until final key");
    require_value(track.sample(ns(17)), State::Last, "final key keeps its authored value");
    require_value(track.sample(ns(18)), State::Last, "final value holds after its timestamp");

    builder.keys().pop_back();
    const auto two = builder.build();
    require(two.has_value(), "two-key left-continuous step builds");
    require_value(two.value().sample(ns(11)), State::First, "hold one tick before terminal");
    require_value(two.value().sample(ns(12)), State::Middle, "two-key terminal takes authored value");
    builder.keys().pop_back();
    const auto one = builder.build();
    require(one.has_value(), "single discrete key builds");
    require_value(one.value().sample(ns(4)), State::First, "single exact key takes authored value");
}

template <typename T>
void require_error(const Result<T>& result, ErrorCode code, const char* message) {
    require(!result && result.error() == code, message);
}

void test_builder_rejects_invalid_keys() {
    KeyframeTrackBuilder<double> builder;
    require_error(builder.build(), ErrorCode::InvalidDefinition, "empty track rejected");

    builder.keys() = {{ns(-1), 0.0}, {ns(3), 2.0}};
    require_error(builder.build(), ErrorCode::InvalidArgument, "negative key rejected");
    builder.keys()[0].time = ns(3);
    require_error(builder.build(), ErrorCode::InvalidArgument, "duplicate timestamp rejected");
    builder.keys()[0].time = ns(4);
    require_error(builder.build(), ErrorCode::InvalidArgument, "descending timestamp rejected");
    builder.keys()[0].time = ns(0);
    builder.set_duration(Duration::from_nanoseconds(2).value());
    require_error(builder.build(), ErrorCode::InvalidArgument, "too-short authored duration rejected");
    builder.set_duration(std::nullopt);
    builder.keys()[0].easing = static_cast<EasingPreset>(255);
    require_error(builder.build(), ErrorCode::InvalidArgument, "invalid easing rejected");
    builder.keys()[0].easing = Easing{};
    builder.keys()[0].segment = static_cast<KeyframeSegment>(99);
    require_error(builder.build(), ErrorCode::InvalidArgument, "invalid outgoing segment rejected");
    builder.keys()[0].segment = KeyframeSegment::Step;
    builder.keys()[1].value = std::numeric_limits<double>::infinity();
    require_error(builder.build(), ErrorCode::NonFiniteValue, "non-finite step endpoint rejected");
    builder.keys()[1].value = 2.0;
    builder.set_discrete_mode(static_cast<DiscreteMode>(255));
    require_error(builder.build(), ErrorCode::InvalidArgument, "invalid step mode rejected");

    KeyframeTrackBuilder<bool> unsupported;
    unsupported.keys() = {{ns(0), false}, {ns(1), true}};
    require_error(unsupported.build(), ErrorCode::UnsupportedPolicy, "bool linear segment rejected");
}

void test_wrapping_uses_key_span() {
    KeyframeTrackBuilder<double> builder;
    builder.keys() = {{ns(4), 0.0}, {ns(12), 16.0}, {ns(17), 31.0}};
    builder.set_duration(Duration::from_nanoseconds(30).value());
    builder.set_extrapolation(KeyframeExtrapolation::Repeat, KeyframeExtrapolation::PingPong);
    const auto built = builder.build();
    require(built.has_value(), "nonuniform keys with independent wrapping policies build");
    const auto track = built.value();
    require_value(track.sample(ns(-1)), 16.0, "negative repeat uses Euclidean modulo");
    require_value(track.sample(ns(0)), 19.0, "clip origin is inside pre-repeat space");
    require_value(track.sample(ns(1)), 22.0, "pre-repeat continues after clip origin");
    require_value(track.sample(ns(3)), 28.0, "first key minus a tick wraps to last minus a tick");
    require_value(track.sample(ns(4)), 0.0, "exact first key takes precedence");
    require_value(track.sample(ns(5)), 2.0, "first key plus a tick continues forward");
    require_value(track.sample(ns(16)), 28.0, "last key minus a tick continues forward");
    require_value(track.sample(ns(17)), 31.0, "exact last key takes precedence");
    require_value(track.sample(ns(18)), 28.0, "ping-pong reflects from the last key");
    require_value(track.sample(ns(29)), 2.0, "ping-pong before authored duration");
    require_value(track.sample(ns(30)), 0.0, "ping-pong turns at the exact key span period");
    require_value(track.sample(ns(31)), 2.0, "ping-pong continues beyond authored duration");
    require_value(track.sample(ns(43)), 31.0, "ping-pong includes the final key turn");

    builder.set_extrapolation(KeyframeExtrapolation::PingPong, KeyframeExtrapolation::Repeat);
    const auto swapped = builder.build();
    require(swapped.has_value(), "wrapping policies can be swapped");
    require_value(swapped.value().sample(ns(3)), 2.0, "negative ping-pong reflects at first key");
    require_value(swapped.value().sample(ns(17)), 31.0, "post-repeat preserves exact final key");
    require_value(swapped.value().sample(ns(18)), 2.0, "post-repeat restarts just after final key");
    require_value(swapped.value().sample(ns(30)), 0.0, "exact repeat cycle maps to first key");
}

void test_linear_extension_and_successful_absence() {
    KeyframeTrackBuilder<double> builder;
    builder.keys() = {{ns(4), 8.0, KeyframeSegment::Linear, EasingPreset::QuadIn},
                      {ns(12), 24.0, KeyframeSegment::Step}, {ns(17), 39.0}};
    builder.set_duration(Duration::from_nanoseconds(25).value());
    builder.set_extrapolation(KeyframeExtrapolation::Linear, KeyframeExtrapolation::NoContribution);
    const auto built = builder.build();
    require(built.has_value(), "linear pre-extension and absent post-extension build");
    const auto track = built.value();
    require_value(track.sample(ns(0)), 0.0, "linear extrapolation uses raw progress and can return zero");
    require_value(track.sample(ns(3)), 6.0, "linear extrapolation extends the first pair's slope");
    require_value(track.sample(ns(8)), 12.0, "ordinary segment still uses easing");
    require_value(track.sample(ns(17)), 39.0, "no-contribution starts strictly outside keys");
    require(track.sample(ns(18)).is_absent(), "absent sample within authored duration");
    require(track.sample(ns(25)).is_absent(), "absent sample at authored duration");
    require(track.sample(ns(26)).is_absent(), "absent sample beyond authored duration");

    builder.set_extrapolation(KeyframeExtrapolation::NoContribution, KeyframeExtrapolation::Linear);
    const auto swapped = builder.build();
    require(swapped.has_value(), "linear extrapolation can extend an edge pair with an authored step");
    require(swapped.value().sample(ns(0)).is_absent(), "pre-extrapolation can be absent");
    require_value(swapped.value().sample(ns(16)), 24.0, "edge step keeps its authored interpolation");
    require_value(swapped.value().sample(ns(18)), 42.0, "linear extrapolation extends the last pair's slope");

    const auto overflow = track.sample(Time::min());
    require(overflow.is_error() && overflow.error() == ErrorCode::TimeOverflow,
            "unrepresentable linear time offset yields a sample error");

    KeyframeTrackBuilder<bool> unsupported;
    unsupported.keys() = {{ns(0), false, KeyframeSegment::Step}, {ns(1), true}};
    unsupported.set_extrapolation(KeyframeExtrapolation::Hold, KeyframeExtrapolation::Linear);
    require_error(unsupported.build(), ErrorCode::UnsupportedPolicy, "bool linear extrapolation rejected");
}

void test_zero_duration_and_signed_limits() {
    KeyframeTrackBuilder<bool> single;
    single.keys() = {{Time::zero(), true}};
    for (auto mode : {KeyframeExtrapolation::Hold, KeyframeExtrapolation::Repeat,
                      KeyframeExtrapolation::PingPong, KeyframeExtrapolation::Linear}) {
        single.set_extrapolation(mode, mode);
        const auto built = single.build();
        require(built.has_value(), "single key needs no continuous interpolation policy");
        const auto track = built.value();
        require(track.duration() == Duration::zero(), "key at origin permits zero-duration track");
        require_value(track.sample(Time::min()), true, "single key holds arbitrarily far before origin");
        require_value(track.sample(Time::zero()), true, "single key at origin is present");
        require_value(track.sample(Time::max()), true, "single key holds arbitrarily far after origin");
    }
    single.set_extrapolation(KeyframeExtrapolation::NoContribution, KeyframeExtrapolation::NoContribution);
    const auto absent = single.build();
    require(absent.has_value(), "single key with absence builds");
    require(absent.value().sample(ns(-1)).is_absent() && absent.value().sample(ns(1)).is_absent(),
            "single key contributes only at its own timestamp under no-contribution");

    KeyframeTrackBuilder<double> limits;
    limits.keys() = {{ns(4), 0.0}, {ns(12), 16.0}, {ns(17), 31.0}};
    limits.set_extrapolation(KeyframeExtrapolation::Repeat, KeyframeExtrapolation::PingPong);
    const auto track = limits.build();
    require(track.has_value(), "small period supports full signed time range");
    require_value(track.value().sample(Time::min()), 2.0, "repeat handles minimum time with positive key origin");
    require_value(track.value().sample(Time::max()), 6.0, "ping-pong handles maximum time");

    limits.keys() = {{Time::zero(), 0.0}, {Time::max(), 1.0}};
    require_error(limits.build(), ErrorCode::TimeOverflow, "oversized ping-pong period rejected");
    limits.set_extrapolation(KeyframeExtrapolation::Repeat, KeyframeExtrapolation::Hold);
    const auto widest = limits.build();
    require(widest.has_value(), "maximum key range is representable with repeat");
    require_value(widest.value().sample(Time::max()), 1.0, "maximum timestamp is an exact endpoint");

    limits.set_extrapolation(static_cast<KeyframeExtrapolation>(99), KeyframeExtrapolation::Hold);
    require_error(limits.build(), ErrorCode::InvalidArgument, "invalid extrapolation enum rejected");

    limits.keys() = {{ns(0), 0.0}, {ns(1), std::numeric_limits<double>::max()}};
    limits.set_extrapolation(KeyframeExtrapolation::Hold, KeyframeExtrapolation::Linear);
    const auto numeric_limit = limits.build();
    require(numeric_limit.has_value(), "finite values build");
    const auto overflow = numeric_limit.value().sample(ns(2));
    require(overflow.is_error() && overflow.error() == ErrorCode::NonFiniteValue,
            "numeric overflow yields a sample error");
}

struct Amount {
    explicit Amount(double units_) noexcept : units(units_) {}
    double units;
};

struct AmountInterpolation {
    double extra;

    Result<void> validate(const Amount& value) const noexcept {
        if (value.units < 0.0) {
            return Result<void>::err(ErrorCode::InvalidArgument, "Amounts must be nonnegative.");
        }
        return Result<void>::ok();
    }

    Result<Amount> interpolate(const Amount& from, const Amount& to, double progress) const noexcept {
        return Result<Amount>::ok(Amount(lerp(from.units, to.units, progress) + extra));
    }
};

struct AmountValidation {
    Result<void> validate(const Amount& value) const noexcept {
        return AmountInterpolation{0}.validate(value);
    }
};

struct IncreasingAmounts {
    Result<void> validate(const Amount& from, const Amount& to) const noexcept {
        return from.units < to.units
            ? Result<void>::ok()
            : Result<void>::err(ErrorCode::InvalidArgument, "Endpoints must increase.");
    }

    Amount interpolate(const Amount& from, const Amount& to, double progress) const noexcept {
        return Amount(lerp(from.units, to.units, progress));
    }
};

void test_custom_values_are_validated_independent_of_segments() {
    const auto step = KeyframeSegment::Step;
    KeyframeTrackBuilder<Amount, AmountInterpolation> mixed(AmountInterpolation{0});
    mixed.keys() = {{ns(0), Amount(0)}, {ns(2), Amount(1), step}, {ns(4), Amount(-1)}};
    require_error(mixed.build(), ErrorCode::InvalidArgument, "mixed track rejects an invalid discrete key");

    KeyframeTrackBuilder<Amount, AmountValidation> discrete;
    discrete.keys() = {{ns(0), Amount(-1), step}};
    require_error(discrete.build(), ErrorCode::InvalidArgument, "single custom key is validated");
    discrete.keys().push_back({ns(2), Amount(1), step});
    require_error(discrete.build(), ErrorCode::InvalidArgument, "step-only custom keys are validated");
    discrete.keys().front().value = Amount(0);
    const auto track = discrete.build();
    require(track.has_value() && track.value().sample(ns(1)).value().units == 0,
            "validation-only policy supports prepared Step samples");
    discrete.keys().front().segment = KeyframeSegment::Linear;
    require_error(discrete.build(), ErrorCode::UnsupportedPolicy, "validation alone cannot interpolate");
    require_error(Tween<Amount, AmountValidation>::create(Amount(-1), Amount(1), Duration::from_nanoseconds(1).value()),
                  ErrorCode::UnsupportedPolicy, "validation-only policy is rejected for Tween interpolation");

    KeyframeTrackBuilder<Amount, IncreasingAmounts> pair_policy;
    pair_policy.keys() = {{ns(0), Amount(2), step}, {ns(2), Amount(1)}, {ns(4), Amount(3)}};
    const auto valid_pairs = pair_policy.build();
    require(valid_pairs.has_value() && valid_pairs.value().sample(ns(3)).value().units == 2,
            "pair-only validation checks interpolation pairs without inventing pairs for Step keys");
    pair_policy.keys().back().value = Amount(0);
    require_error(pair_policy.build(), ErrorCode::InvalidArgument, "pair validation still rejects invalid pairs");
}

double overshooting_ease(double) noexcept { return 1.25; }
double invalid_ease(double) noexcept { return std::numeric_limits<double>::quiet_NaN(); }

void test_custom_policy_and_easing() {
    KeyframeTrackBuilder<Amount, AmountInterpolation> builder(AmountInterpolation{2.0});
    const auto easing = Easing::from_function(overshooting_ease);
    require(easing.has_value(), "function easing created");
    builder.keys() = {{ns(0), Amount(10.0), KeyframeSegment::Linear, easing.value()},
                      {ns(8), Amount(30.0)}};
    const auto built = builder.build();
    require(built.has_value(), "custom non-default-constructible value builds with policy");
    const auto track = built.value();
    require(track.keys()[0].easing.function() == overshooting_ease &&
                !track.keys()[0].easing.preset() && !track.keys()[0].easing.bezier(),
            "authored function easing is inspectable");
    const auto interior = track.sample(ns(4));
    require(interior.is_present() && interior.value().units == 37.0,
            "custom interpolation receives unclamped eased progress and owns policy state");
    const auto endpoint = track.sample(ns(8));
    require(endpoint.is_present() && endpoint.value().units == 30.0, "exact key bypasses custom policy");
    builder.set_extrapolation(KeyframeExtrapolation::Hold, KeyframeExtrapolation::Linear);
    const auto extension = builder.build().value().sample(ns(12));
    require(extension.is_present() && extension.value().units == 42.0,
            "custom linear extrapolation uses the interpolation policy with raw progress");
    builder.keys()[1].value = Amount(-1.0);
    require_error(builder.build(), ErrorCode::InvalidArgument, "custom policy rejects invalid endpoint");

    KeyframeTrackBuilder<double> failing_ease;
    failing_ease.keys() = {{ns(0), 0.0, KeyframeSegment::Linear, Easing::from_function(invalid_ease).value()},
                           {ns(2), 1.0}};
    const auto failing = failing_ease.build();
    require(failing.has_value(), "preparation does not execute user easing");
    const auto sample = failing.value().sample(ns(1));
    require(sample.is_error() && sample.error() == ErrorCode::NonFiniteValue,
            "sampling reports invalid progress from user easing");
}

void test_shared_definition_preserves_authored_duration() {
    KeyframeTrackBuilder<double> builder;
    builder.keys() = {{ns(4), 0.0}, {ns(12), 16.0}, {ns(17), 31.0}};
    builder.set_duration(Duration::from_nanoseconds(30).value());
    builder.set_extrapolation(KeyframeExtrapolation::Repeat, KeyframeExtrapolation::Hold);
    const auto built = builder.build();
    require(built.has_value(), "track for shared evaluation builds");
    const auto erased = TypedDefinition<double>::from(built.value());
    require(erased.has_value(), "track implements shared definition contract");
    const auto first = erased.value();
    const auto second = first;
    builder.keys().clear();
    require(first.duration().as_time() == ns(30), "erasure carries authored duration for placement and transport");

    // A consumer places this track at tick 100 and repeats the authored clip
    // every 30 ticks. Its key range alone is only 13 ticks long.
    const auto local_at = [&](Time playhead) {
        const auto elapsed = checked_sub(playhead, ns(100)).value();
        return ns(elapsed.nanoseconds() % first.duration().nanoseconds());
    };
    require_value(first.sample(local_at(ns(129))), 31.0, "first consumer holds through clip end");
    require_value(second.sample(local_at(ns(130))), 19.0, "clip restarts at authored-duration boundary");
    require_value(first.sample(local_at(ns(134))), 0.0, "first key retains its position after the clip wraps");
    require_value(second.sample(local_at(ns(108))), 8.0, "independent consumer scrubs earlier local time");
}

void test_prepared_scalar_and_array_sampling_does_not_allocate() {
    using Pair = std::array<float, 2>;
    KeyframeTrackBuilder<Pair> array;
    array.keys() = {{ns(4), {0.0f, 8.0f}, KeyframeSegment::Linear, EasingPreset::QuadIn},
                    {ns(12), {16.0f, 0.0f}, KeyframeSegment::Step},
                    {ns(17), {3.0f, 1.0f}}};
    array.set_extrapolation(KeyframeExtrapolation::Repeat, KeyframeExtrapolation::PingPong);
    const auto prepared = array.build();
    require(prepared.has_value(), "array with mixed segments builds");
    const auto track = prepared.value();
    const auto shared = track;

    KeyframeTrackBuilder<double> scalar;
    scalar.keys() = {{ns(0), 0.0}, {ns(8), 16.0}};
    scalar.set_extrapolation(KeyframeExtrapolation::NoContribution, KeyframeExtrapolation::Linear);
    const auto prepared_scalar = scalar.build();
    require(prepared_scalar.has_value(), "scalar track builds");

    const auto before = allocations.load(std::memory_order_relaxed);
    for (int i = 0; i < 100; ++i) {
        require_value(shared.sample(ns(8)), Pair{4.0f, 6.0f}, "array eased interpolation");
        require_value(track.sample(ns(18)), Pair{16.0f, 0.0f}, "array reflected step");
        require_value(shared.sample(ns(-1)), Pair{16.0f, 0.0f}, "array repeat to exact step key");
        require_value(track.sample(ns(17)), Pair{3.0f, 1.0f}, "array exact final endpoint");
        require_value(prepared_scalar.value().sample(ns(3)), 6.0, "scalar linear interpolation");
        require_value(prepared_scalar.value().sample(ns(9)), 18.0, "scalar linear extrapolation");
        require(prepared_scalar.value().sample(ns(-1)).is_absent(), "scalar absence");
    }
    require(allocations.load(std::memory_order_relaxed) == before,
            "prepared scalar and array samples allocate no ordinary heap storage");
}

void test_prepared_curves_and_paths_do_not_allocate() {
    using Vec = std::array<double, 2>;
    KeyframeTrackBuilder<Vec> builder;
    builder.keys() = {{ns(0), {0.0, 0.0}, KeyframeSegment::CubicHermite},
                      {ns(8), {4.0, 8.0}, KeyframeSegment::CubicHermite},
                      {ns(16), {0.0, 0.0}}};
    const auto track = builder.build();
    const auto path = WaypointPath<Vec>::create({{0.0, 0.0}, {4.0, 8.0}, {0.0, 0.0}},
        Duration::from_nanoseconds(16).value(), WaypointInterpolation::CatmullRom);
    require(track.has_value() && path.has_value(), "prepared cubic definitions build");
    const auto before = allocations.load(std::memory_order_relaxed);
    for (int i = 0; i < 1000; ++i) {
        const auto time = ns((i * 13) % 17);
        require(track.value().sample(time).is_present() && path.value().sample(time).is_present(),
                "out-of-order curve and path queries succeed");
    }
    require(allocations.load(std::memory_order_relaxed) == before,
            "prepared curve and path sampling allocates no ordinary heap storage");
}

#if defined(TWINK_TEST_CONCURRENT_SAMPLING)
void test_shared_track_supports_concurrent_sampling() {
    KeyframeTrackBuilder<double> builder;
    builder.keys() = {{ns(0), 0.0}, {ns(8), 16.0}};
    const auto track = builder.build().value();
    std::atomic<int> ready{0};
    const auto sample = [&ready, track](int offset) {
        ++ready;
        while (ready.load() < 2) {
            std::this_thread::yield();
        }
        for (int i = 0; i < 1000; ++i) {
            const auto tick = (i + offset) % 9;
            require_value(track.sample(ns(tick)), 2.0 * tick, "independent concurrent sample");
        }
    };
    std::thread first(sample, 0);
    std::thread second(sample, 4);
    first.join();
    second.join();
}
#endif

} // namespace

int main() {
    static_assert(!BuildConfig::strict_enforced ||
                  (BuildConfig::cxx_standard == 201703L && !BuildConfig::rtti_enabled &&
                   !BuildConfig::exceptions_enabled));
    if (BuildConfig::strict_enforced) {
        const auto info = evaluation_build_info();
        require(info.strict_enforced && info.cxx_standard == 201703L &&
                    !info.rtti_enabled && !info.exceptions_enabled,
                "evaluation archive uses strict C++17 without RTTI or exceptions");
    }
    test_builder_snapshots_edited_keys();
    test_scrub_mixed_segments();
    test_left_continuous_step_boundaries();
    test_builder_rejects_invalid_keys();
    test_wrapping_uses_key_span();
    test_linear_extension_and_successful_absence();
    test_zero_duration_and_signed_limits();
    test_custom_policy_and_easing();
    test_custom_values_are_validated_independent_of_segments();
    test_shared_definition_preserves_authored_duration();
    test_prepared_scalar_and_array_sampling_does_not_allocate();
    test_prepared_curves_and_paths_do_not_allocate();
#if defined(TWINK_TEST_CONCURRENT_SAMPLING)
    test_shared_track_supports_concurrent_sampling();
#endif
}
