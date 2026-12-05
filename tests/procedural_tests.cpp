// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#include <cstdint>
#include <initializer_list>
#include <limits>
#include <memory>

#include <twink/evaluation.hpp>

#include "test_helpers.hpp"

namespace {

using twink::Duration;
using twink::Time;
using twink_test::require;
using twink_test::require_near;

void verify_strict_evaluation_consumer() {
    if (twink::BuildConfig::strict_enforced) {
        static_assert(!twink::BuildConfig::strict_enforced ||
                       (twink::BuildConfig::cxx_standard == 201703L &&
                        !twink::BuildConfig::rtti_enabled && !twink::BuildConfig::exceptions_enabled));
        const auto info = twink::evaluation_build_info();
        require(info.strict_enforced && info.cxx_standard == 201703L &&
                    !info.rtti_enabled && !info.exceptions_enabled,
                "procedural consumer links a strict evaluation library");
    }
}

struct Point {
    int x;
    int y;
};

void sample_typed_procedural_definition() {
    const auto duration = Duration::from_nanoseconds(12).value();
    const auto generated = twink::make_procedural<Point>(duration, [](Time t) noexcept {
        const auto x = static_cast<int>(t.nanoseconds());
        return Point{x, x * x};
    });
    require(generated.has_value(), "create procedural definition for a custom value type");

    const twink::TypedDefinition<Point> definition = generated.value();
    require(definition.duration() == duration, "typed definition exposes its authored duration");
    const auto read = [&definition](Time t, int x, int y) {
        const auto sample = definition.sample(t);
        require(sample.is_present() && sample.value().x == x && sample.value().y == y,
                "custom curve is independent of query order");
    };
    read(Time::from_nanoseconds(7), 7, 49);
    read(Time::from_nanoseconds(2), 2, 4);
    read(Time::from_nanoseconds(7), 7, 49);

    twink::ContractDefinitionBuilder builder;
    const auto channel = builder.add_channel(definition);
    const auto composite = builder.build();
    require(channel.has_value() && composite.has_value(), "procedural channel uses the shared contract");
    require(composite.value().duration() == duration, "composition sees the procedural duration");
    const auto sample = composite.value().sample_channel(channel.value(), Time::from_nanoseconds(4));
    require(sample.is_present() && sample.value().y == 16, "shared channel sampling preserves custom values");
}

void hold_procedural_endpoints() {
    const auto sampler = [](Time t) noexcept { return t.nanoseconds(); };
    const auto definition = twink::make_procedural<std::int64_t>(Duration::from_nanoseconds(12).value(),
                                                               sampler);
    require(definition.has_value(), "create procedural definition with endpoint hold");
    for (Time time : {Time::min(), Time::zero()}) {
        const auto sample = definition.value().sample(time);
        require(sample.is_present() && sample.value() == 0, "start and pre-domain samples use local time zero");
    }
    for (Time time : {Time::from_nanoseconds(12), Time::max()}) {
        const auto sample = definition.value().sample(time);
        require(sample.is_present() && sample.value() == 12, "end and post-domain samples use authored duration");
    }

    const auto instant = twink::make_procedural<std::int64_t>(Duration::zero(), sampler);
    require(instant.has_value(), "zero duration is a valid procedural domain");
    for (Time time : {Time::min(), Time::zero(), Time::max()}) {
        const auto sample = instant.value().sample(time);
        require(sample.is_present() && sample.value() == 0, "instant definitions hold the single valid sample");
    }
}

void sample_optional_procedural_values() {
    const auto end = Duration::from_nanoseconds(5).value();
    const auto sampler = [end](Time t) noexcept {
        using Sample = twink::Sample<int>;
        if (t == Time::zero() || t == end.as_time()) {
            return Sample::present(7);
        }
        if (t == Time::from_nanoseconds(1)) {
            return Sample::absent();
        }
        return Sample::failure(twink::ErrorCode::InvalidArgument, "Curve has no solution at this time.");
    };
    const auto definition = twink::make_procedural<int>(end, sampler, twink::ProceduralExtrapolation::Absent);
    require(definition.has_value(), "create procedural definition with optional contribution");
    require(definition.value().sample(Time::min()).is_absent(), "pre-domain sample is absent");
    require(definition.value().sample(Time::max()).is_absent(), "post-domain sample is absent");
    require(definition.value().sample(Time::zero()).is_present(), "start endpoint is in the domain");
    require(definition.value().sample(end.as_time()).is_present(), "end endpoint is in the domain");
    require(definition.value().sample(Time::from_nanoseconds(1)).is_absent(), "sampler can return absence");
    const auto failure = definition.value().sample(Time::from_nanoseconds(2));
    require(failure.is_error() && failure.error() == twink::ErrorCode::InvalidArgument,
            "sampler error survives erasure");

    const auto instant = twink::make_procedural<int>(Duration::zero(), sampler,
                                                      twink::ProceduralExtrapolation::Absent);
    require(instant.has_value() && instant.value().sample(Time::zero()).is_present() &&
                instant.value().sample(Time::from_nanoseconds(1)).is_absent(),
            "zero-duration domain includes only time zero");
}

void sample_periodic_sine() {
    const auto period = Duration::from_nanoseconds(8).value();
    const auto duration = Duration::from_nanoseconds(12).value();
    const auto phase = Time::from_nanoseconds(2);
    const auto sine = twink::make_sine(10.0, 3.0, period, phase, duration);
    require(sine.has_value(), "create sine with independent period and duration");
    const auto& definition = sine.value();
    require(definition.duration() == duration, "sine declares the authored duration for composition");
    for (Time t : {duration.as_time(), Time::max(), Time::from_nanoseconds(4)}) {
        const auto sample = definition.sample(t);
        require(sample.is_present(), "trough sample is present");
        require_near(sample.value(), 7.0, 1e-14, "sine trough uses baseline, amplitude and phase");
    }
    for (Time t : {Time::min(), Time::zero(), Time::from_nanoseconds(8)}) {
        const auto sample = definition.sample(t);
        require(sample.is_present(), "peak sample is present");
        require_near(sample.value(), 13.0, 1e-14, "sine starts one quarter period into the cycle");
    }
    const auto crossing = definition.sample(Time::from_nanoseconds(2));
    require(crossing.is_present(), "baseline sample is present");
    require_near(crossing.value(), 10.0, 1e-14, "sine crosses its nonzero baseline");
}

void wrap_sine_phase_at_canonical_limits() {
    const auto period = Duration::from_nanoseconds(8).value();
    const auto phase = Time::from_nanoseconds(Time::min().nanoseconds() + 2);
    const auto sine = twink::make_sine(10.0, 3.0, period, phase, Duration::max());
    require(sine.has_value(), "create sine with extreme negative phase and large domain");
    const auto distant = sine.value().sample(Time::from_nanoseconds(Time::max().nanoseconds() - 6));
    const auto nearby = sine.value().sample(Time::from_nanoseconds(1));
    require(distant.is_present() && nearby.is_present() && distant.value() == nearby.value(),
            "whole periods preserve the identical fractional phase at distant timestamps");
    require_near(distant.value(), 12.121320343559642, 1e-14,
                 "extreme negative canonical offset wraps to the correct phase");

    const auto long_period = twink::make_sine(0.0, 1.0, Duration::max(),
        Time::from_nanoseconds(Time::max().nanoseconds() - 1), Duration::max());
    require(long_period.has_value(), "create sine with the longest canonical period");
    const auto after_wrap = long_period.value().sample(Time::from_nanoseconds(2));
    require(after_wrap.is_present(), "phase that wraps beyond Time::max() is present");
    require_near(after_wrap.value(), 6.812243160173109e-19, 1e-33,
                 "positive phase addition wraps without signed overflow or losing a nanosecond");
    const auto before_wrap = long_period.value().sample(Time::zero());
    require(before_wrap.is_present(), "phase just before wrap is present");
    require_near(before_wrap.value(), -6.812243160173109e-19, 1e-33,
                 "one nanosecond before wrap retains a negative phase");
}

void reject_malformed_procedural_inputs() {
    const auto negative_duration = Duration::from_nanoseconds(-1);
    require(!negative_duration && negative_duration.error() == twink::ErrorCode::NegativeDuration,
            "checked canonical duration rejects negative procedural domains or periods");

    const auto zero_period = twink::make_sine(0.0, 1.0, Duration::zero(), Time::zero(), Duration::zero());
    require(!zero_period && zero_period.error() == twink::ErrorCode::InvalidArgument,
            "zero period is invalid even for an instantaneous sine");

    const auto period = Duration::from_nanoseconds(4).value();
    const auto nonfinite = twink::make_sine(0.0, std::numeric_limits<double>::infinity(),
                                          period, Time::zero(), Duration::zero());
    require(!nonfinite && nonfinite.error() == twink::ErrorCode::NonFiniteValue,
            "sine rejects nonfinite parameters");

    const auto extreme = std::numeric_limits<double>::max();
    const auto overflow = twink::make_sine(extreme, extreme, period, Time::from_nanoseconds(1), Duration::zero());
    require(overflow.has_value(), "finite sine parameters can be authored");
    const auto overflow_sample = overflow.value().sample(Time::zero());
    require(overflow_sample.is_error() && overflow_sample.error() == twink::ErrorCode::NonFiniteValue,
            "a sine sample outside the finite range returns a structured error");

    const auto invalid_extrapolation = static_cast<twink::ProceduralExtrapolation>(100);
    const auto unsupported = twink::make_sine(0.0, 1.0, period, Time::zero(), Duration::zero(),
                                            invalid_extrapolation);
    require(!unsupported && unsupported.error() == twink::ErrorCode::UnsupportedPolicy,
            "unsupported procedural extrapolation returns a structured error");

    const auto null_sampler = twink::make_procedural<int>(Duration::zero(), static_cast<int (*)(Time)>(nullptr));
    require(!null_sampler && null_sampler.error() == twink::ErrorCode::InvalidArgument,
            "null sampler function pointer returns a structured error");
}

void reject_empty_callable_forms() {
    using twink::Sample;
    using twink::TypedDefinition;
    using twink::ErrorCode;
    const auto duration = Duration::from_nanoseconds(10).value();
    using SamplePointer = Sample<int> (*)(Time);
    using ValuePointer = int (*)(Time);
    SamplePointer null_sample = nullptr;
    const std::function<Sample<int>(Time)> empty_sample;
    const std::function<int(Time)> empty_value;
    const auto invalid = [](const auto& result) {
        return !result && result.error() == ErrorCode::InvalidArgument;
    };
    require(invalid(TypedDefinition<int>::from_sampler(duration, null_sample)), "direct null function pointer rejected");
    require(invalid(TypedDefinition<int>::from_sampler(duration, empty_sample)), "direct empty function rejected");
    require(invalid(twink::make_procedural<int>(duration, null_sample)), "procedural null Sample pointer rejected");
    require(invalid(twink::make_procedural<int>(duration, ValuePointer{})), "procedural null value pointer rejected");
    require(invalid(twink::make_procedural<int>(duration, empty_sample)), "procedural empty Sample function rejected");
    require(invalid(twink::make_procedural<int>(duration, empty_value)), "procedural empty value function rejected");
    require(invalid(TypedDefinition<int>::from_sampler(duration, std::cref(empty_sample))) &&
            invalid(twink::make_procedural<int>(duration, std::cref(empty_value))),
            "detectably empty borrowed standard wrappers rejected");
    twink::ContractDefinitionBuilder builder;
    require(invalid(builder.add_sampler_channel<int>(duration, null_sample)) &&
            invalid(builder.add_sampler_channel<int>(duration, empty_sample)), "builder forwards validation");
    struct Custom {
        explicit operator bool() const noexcept { return false; }
        Sample<int> operator()(Time) const noexcept { return Sample<int>::present(23); }
    };
    const auto custom = TypedDefinition<int>::from_sampler(duration, Custom{});
    require(custom && custom.value().sample(Time::zero()).value() == 23, "custom callable truthiness is irrelevant");
    const auto wrapped = twink::make_procedural<int>(duration, Custom{});
    require(wrapped && wrapped.value().sample(Time::zero()).value() == 23, "custom callable survives wrapping");
    auto unique = TypedDefinition<int>::from_sampler(duration,
        [value = std::make_unique<int>(42)](Time) noexcept { return Sample<int>::present(*value); });
    require(unique && unique.value().sample(Time::zero()).value() == 42, "direct move-only callable retained");
    int calls = 0;
    std::function<Sample<int>(Time)> good = [&calls](Time) noexcept {
        ++calls; return Sample<int>::present(7);
    };
    const auto good_definition = TypedDefinition<int>::from_sampler(duration, good);
    require(good_definition && calls == 0, "no sampling on factory validation");
    require(good_definition.value().sample(Time::zero()).value() == 7 && calls == 1, "valid function retained");
    const auto handle = builder.add_sampler_channel<int>(duration, [](Time) noexcept {
        return Sample<int>::present(9);
    });
    const auto built = builder.build();
    require(handle && built && built.value().output_layout().channel_count() == 1, "invalid additions leave builder unchanged");
}

void own_procedural_sampler_state() {
    std::weak_ptr<const int> captured_state;
    twink::TypedDefinition<int> definition;
    {
        const auto input = std::make_shared<const int>(17);
        captured_state = input;
        auto sampler = [input, bias = std::make_unique<const int>(2)](Time t) noexcept {
            return *input + *bias + static_cast<int>(t.nanoseconds());
        };
        const auto original = twink::make_procedural<int>(Duration::from_nanoseconds(10).value(),
                                                         std::move(sampler));
        require(original.has_value(), "definition can own a move-only sampler");
        definition = original.value();
    }
    require(!captured_state.expired(), "copied typed definition keeps the sampler's state alive");
    const auto sample = definition.sample(Time::from_nanoseconds(3));
    require(sample.is_present() && sample.value() == 22, "owned sampler remains usable after authoring scope ends");
    definition = {};
    require(captured_state.expired(), "releasing the last definition releases the sampler state");
}

} // namespace

int main() {
    verify_strict_evaluation_consumer();
    sample_typed_procedural_definition();
    hold_procedural_endpoints();
    sample_optional_procedural_values();
    sample_periodic_sine();
    wrap_sine_phase_at_canonical_limits();
    reject_malformed_procedural_inputs();
    reject_empty_callable_forms();
    own_procedural_sampler_state();
}
