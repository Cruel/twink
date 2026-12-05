// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <string>
#include <type_traits>

#include <twink/evaluation.hpp>

#include "test_helpers.hpp"

namespace {

using twink::ChannelHandle;
using twink::ContractDefinitionBuilder;
using twink::CubicBezierEasing;
using twink::DefinitionMetadata;
using twink::DiscreteInterpolation;
using twink::DiscreteMode;
using twink::Duration;
using twink::Easing;
using twink::EasingPreset;
using twink::ErrorCode;
using twink::EvaluationBuffer;
using twink::HeterogeneousDefinition;
using twink::LinearInterpolation;
using twink::OutputLayout;
using twink::Sample;
using twink::SampleStatus;
using twink::Time;
using twink::Tween;
using twink::TypedDefinition;
using twink::TypeId;
using twink_test::require;
using twink_test::require_near;

void test_strict_build_witness() {
    const auto math_info = twink::math_build_info();
    const auto eval_info = twink::evaluation_build_info();
    require(eval_info.cxx_standard >= 201703L, "evaluation library C++17+");
    if (twink::BuildConfig::strict_enforced) {
        require(math_info.strict_enforced && eval_info.strict_enforced, "strict enforced across components");
        require(eval_info.cxx_standard == 201703L, "evaluation library exact C++17");
        require(!eval_info.rtti_enabled && !eval_info.exceptions_enabled, "evaluation no-RTTI no-exceptions");
        require(!twink::BuildConfig::rtti_enabled && !twink::BuildConfig::exceptions_enabled,
                "evaluation_tests no-RTTI no-exceptions");
    }
}

enum class Phase : std::uint8_t { Idle = 0, Active = 1 };

struct CustomVec2 {
    double x = 0.0;
    double y = 0.0;
};

struct OvershootObservingPolicy {
    double* last_progress = nullptr;

    CustomVec2 interpolate(const CustomVec2& a, const CustomVec2& b, double progress) const noexcept {
        if (last_progress != nullptr) {
            *last_progress = progress;
        }
        return CustomVec2{a.x + (b.x - a.x) * progress, a.y + (b.y - a.y) * progress};
    }
};

void test_pure_tween_semantics() {
    // Nonzero-duration double tween holds endpoints outside [0, duration]
    const auto dur_1s = Duration::from_chrono(std::chrono::seconds(1)).value();
    const auto tween_res = Tween<double>::create(10.0, 30.0, dur_1s, Easing(EasingPreset::QuadIn));
    require(tween_res.has_value(), "double tween created");
    const auto& tween = tween_res.value();

    require(tween.duration() == dur_1s, "tween duration preserved");

    // Out-of-order arbitrary-time sampling
    const auto s_late = tween.sample(Time::from_chrono(std::chrono::milliseconds(1500)).value());
    const auto s_early = tween.sample(Time::from_chrono(std::chrono::milliseconds(-500)).value());
    const auto s_mid = tween.sample(Time::from_chrono(std::chrono::milliseconds(500)).value());
    const auto s_start = tween.sample(Time::zero());
    const auto s_end = tween.sample(dur_1s.as_time());
    const auto s_mid_again = tween.sample(Time::from_chrono(std::chrono::milliseconds(500)).value());

    require(s_early.is_present() && s_early.value() == 10.0, "holds exact start before 0");
    require(s_start.is_present() && s_start.value() == 10.0, "exact start at 0");
    require(s_mid.is_present(), "midpoint present");
    require_near(s_mid.value(), 15.0, 1e-14, "QuadIn midpoint 10 + 20 * 0.25 = 15");
    require(s_mid_again.is_present() && s_mid_again.value() == s_mid.value(), "out-of-order sampling deterministic");
    require(s_end.is_present() && s_end.value() == 30.0, "exact end at duration");
    require(s_late.is_present() && s_late.value() == 30.0, "holds exact end after duration");

    // Zero-duration tween: source before 0, destination at/after 0
    const auto zero_tween = Tween<double>::create(5.0, 99.0, Duration::zero()).value();
    require(zero_tween.sample(Time::from_nanoseconds(-1)).value() == 5.0, "zero-duration < 0 returns source");
    require(zero_tween.sample(Time::zero()).value() == 99.0, "zero-duration == 0 returns destination");
    require(zero_tween.sample(Time::from_nanoseconds(1)).value() == 99.0, "zero-duration > 0 returns destination");
    require(zero_tween.normalized_progress(Time::from_nanoseconds(-1)) == 0.0, "zero-duration normalized_progress < 0 is 0");
    require(zero_tween.normalized_progress(Time::zero()) == 1.0, "zero-duration normalized_progress == 0 is 1");

    // Fixed-size numeric array Tween
    const std::array<float, 3> start3{0.0f, 10.0f, -5.0f};
    const std::array<float, 3> end3{10.0f, 30.0f, 5.0f};
    const auto arr_tween = Tween<std::array<float, 3>>::create(start3, end3, std::chrono::milliseconds(200)).value();
    const auto arr_mid = arr_tween.sample(Time::from_chrono(std::chrono::milliseconds(100)).value());
    require(arr_mid.is_present(), "array tween midpoint present");
    require_near(arr_mid.value()[0], 5.0, 1e-6, "array tween [0]");
    require_near(arr_mid.value()[1], 20.0, 1e-6, "array tween [1]");
    require_near(arr_mid.value()[2], 0.0, 1e-6, "array tween [2]");

    // Discrete Tween (RightContinuous and LeftContinuous)
    const auto disc_rc = Tween<Phase, DiscreteInterpolation>::create(
        Phase::Idle, Phase::Active, std::chrono::milliseconds(100)).value();
    require(disc_rc.sample(Time::zero()).value() == Phase::Idle, "discrete RC at 0");
    require(disc_rc.sample(Time::from_chrono(std::chrono::milliseconds(99)).value()).value() == Phase::Idle,
            "discrete RC before end");
    require(disc_rc.sample(Time::from_chrono(std::chrono::milliseconds(100)).value()).value() == Phase::Active,
            "discrete RC at end");

    const auto disc_lc = Tween<Phase, DiscreteInterpolation>::create(
        Phase::Idle, Phase::Active, std::chrono::milliseconds(100), Easing{},
        DiscreteInterpolation{DiscreteMode::LeftContinuous}).value();
    require(disc_lc.sample(Time::zero()).value() == Phase::Idle, "discrete LC at 0");
    require(disc_lc.sample(Time::from_nanoseconds(1)).value() == Phase::Active, "discrete LC after 0");

    // Custom value type + custom policy receives UNCLAMPED overshooting progress
    double observed_eased = 0.0;
    const auto overshoot_ease = CubicBezierEasing::create(0.34, 1.56, 0.64, 1.0).value();
    const auto custom_tween = Tween<CustomVec2, OvershootObservingPolicy>::create(
        CustomVec2{0.0, 0.0},
        CustomVec2{10.0, 20.0},
        std::chrono::seconds(1),
        Easing(overshoot_ease),
        OvershootObservingPolicy{&observed_eased}).value();

    const Time half_sec = Time::from_chrono(std::chrono::milliseconds(500)).value();
    require_near(custom_tween.normalized_progress(half_sec), 0.5, 1e-15, "normalized_progress stays uneased 0.5");
    const auto custom_mid = custom_tween.sample(half_sec);
    require(custom_mid.is_present(), "custom tween midpoint present");
    require(observed_eased > 1.0, "custom policy receives unclamped overshoot > 1");
    require(custom_mid.value().x > 10.0 && custom_mid.value().y > 20.0, "custom output preserves overshoot");

    // Also test BackIn undershoot < 0 passed unclamped to custom policy
    const auto undershoot_tween = Tween<CustomVec2, OvershootObservingPolicy>::create(
        CustomVec2{0.0, 0.0},
        CustomVec2{10.0, 20.0},
        std::chrono::seconds(1),
        Easing(EasingPreset::BackIn),
        OvershootObservingPolicy{&observed_eased}).value();
    const auto custom_q = undershoot_tween.sample(Time::from_chrono(std::chrono::milliseconds(250)).value());
    require(custom_q.is_present() && observed_eased < 0.0, "custom policy receives unclamped undershoot < 0");
    require(custom_q.value().x < 0.0, "custom output preserves undershoot");

    // Validation errors on Tween::create
    const auto neg_dur = Tween<double>::create(0.0, 1.0, std::chrono::milliseconds(-10));
    require(!neg_dur.has_value() && neg_dur.error() == ErrorCode::NegativeDuration, "reject negative tween duration");
    const auto nan_from = Tween<double>::create(std::numeric_limits<double>::quiet_NaN(), 1.0, dur_1s);
    require(!nan_from.has_value() && nan_from.error() == ErrorCode::NonFiniteValue, "reject NaN tween endpoint");
    const auto unsupported = Tween<CustomVec2, LinearInterpolation>::create(CustomVec2{}, CustomVec2{}, dur_1s);
    require(!unsupported.has_value() && unsupported.error() == ErrorCode::UnsupportedPolicy,
            "reject unsupported value-policy combination at construction");
    const auto bad_preset = Tween<double>::create(0.0, 1.0, dur_1s, Easing(static_cast<EasingPreset>(255)));
    require(!bad_preset.has_value() && bad_preset.error() == ErrorCode::InvalidArgument,
            "reject invalid EasingPreset at Tween construction");

    // Discrete Tween exact canonical integer boundaries even at Duration::max() (> 2^53 ns)
    const auto long_disc = Tween<Phase, DiscreteInterpolation>::create(
        Phase::Idle, Phase::Active, Duration::max()).value();
    const Time one_ns_before_end = Time::from_nanoseconds(Duration::max().nanoseconds() - 1);
    require(long_disc.sample(one_ns_before_end).value() == Phase::Idle,
            "right-continuous discrete Tween holds source 1 ns before Duration::max()");
    require(long_disc.sample(Duration::max().as_time()).value() == Phase::Active,
            "right-continuous discrete Tween reaches destination at exact Duration::max()");

    const auto long_disc_lc = Tween<Phase, DiscreteInterpolation>::create(
        Phase::Idle, Phase::Active, Duration::max(), Easing{},
        DiscreteInterpolation{DiscreteMode::LeftContinuous}).value();
    require(long_disc_lc.sample(Time::zero()).value() == Phase::Idle,
            "left-continuous discrete Tween holds source at exact 0");
    require(long_disc_lc.sample(Time::from_nanoseconds(1)).value() == Phase::Active,
            "left-continuous discrete Tween switches at 1 ns even for Duration::max()");

    // Overshooting easing must not prematurely trigger a right-continuous discrete Tween
    const auto overshoot_disc = Tween<Phase, DiscreteInterpolation>::create(
        Phase::Idle, Phase::Active, dur_1s, Easing(overshoot_ease)).value();
    require(overshoot_disc.sample(half_sec).value() == Phase::Idle,
            "overshooting easing does not flip discrete Tween before duration");
    require(overshoot_disc.sample(dur_1s.as_time()).value() == Phase::Active,
            "discrete Tween with overshooting easing flips at exact duration");

    // Extreme finite double Tween midpoint does not overflow, and overshooting past DBL_MAX errors cleanly
    const double dmax = std::numeric_limits<double>::max();
    const auto extreme_tween = Tween<double>::create(-dmax, dmax, dur_1s).value();
    const auto extreme_mid = extreme_tween.sample(half_sec);
    require(extreme_mid.is_present(), "extreme double Tween midpoint present");
    require_near(extreme_mid.value(), 0.0, 1e-12, "extreme double Tween midpoint == 0.0");

    const auto extreme_overshoot = Tween<double>::create(-dmax, dmax, dur_1s, Easing(overshoot_ease)).value();
    const auto extreme_ovf = extreme_overshoot.sample(half_sec);
    require(extreme_ovf.is_error() && extreme_ovf.error() == ErrorCode::NonFiniteValue,
            "Tween returns NonFiniteValue error if overshooting linear interpolation overflows double");
}

struct SameSizeA { std::int32_t v = 0; };
struct SameSizeB { std::int32_t v = 0; };

void test_non_rtti_type_id_and_typed_definition() {
    static_assert(sizeof(SameSizeA) == sizeof(SameSizeB) && alignof(SameSizeA) == alignof(SameSizeB),
                  "types share size and alignment");
    require(TypeId::of<SameSizeA>() == TypeId::of<const SameSizeA&>(), "decayed type identity matches");
    require(TypeId::of<SameSizeA>() != TypeId::of<SameSizeB>(), "distinct types with same size/align differ");
    require(TypeId::of<int>() != TypeId::of<float>(), "int and float differ");

    TypedDefinition<double> shared_copy;
    {
        auto tween = Tween<double>::create(2.0, 6.0, std::chrono::milliseconds(400)).value();
        auto def = TypedDefinition<double>::from(std::move(tween));
        require(def.has_value() && def.value().valid(), "TypedDefinition created from Tween");
        shared_copy = def.value();
    }
    // Original went out of scope; shared immutable copy remains alive and sampleable.
    require(shared_copy.duration() == Duration::from_chrono(std::chrono::milliseconds(400)).value(),
            "shared TypedDefinition retains duration");
    require(shared_copy.value_type_id() == TypeId::of<double>(), "TypedDefinition reports exact TypeId");
    const auto mid = shared_copy.sample(Time::from_chrono(std::chrono::milliseconds(200)).value());
    require(mid.is_present(), "shared TypedDefinition sample present");
    require_near(mid.value(), 4.0, 1e-14, "shared TypedDefinition midpoint");
}

// Nontrivial, over-aligned (64-byte) custom type with strict lifetime counters.
struct alignas(64) AlignedTracked {
    inline static int live_count = 0;
    inline static int construct_count = 0;
    inline static int destroy_count = 0;

    std::string label;
    int sequence = 0;

    AlignedTracked(std::string text, int seq) noexcept : label(std::move(text)), sequence(seq) {
        ++live_count;
        ++construct_count;
    }
    AlignedTracked(const AlignedTracked& other) noexcept : label(other.label), sequence(other.sequence) {
        ++live_count;
        ++construct_count;
    }
    AlignedTracked(AlignedTracked&& other) noexcept
        : label(std::move(other.label)), sequence(other.sequence) {
        ++live_count;
        ++construct_count;
    }
    AlignedTracked& operator=(const AlignedTracked&) = default;
    AlignedTracked& operator=(AlignedTracked&&) noexcept = default;
    ~AlignedTracked() noexcept {
        --live_count;
        ++destroy_count;
    }
};

void test_shared_heterogeneous_contract_fixture() {
    AlignedTracked::live_count = 0;
    AlignedTracked::construct_count = 0;
    AlignedTracked::destroy_count = 0;

    int scalar_calls = 0;
    int discrete_calls = 0;
    int absent_calls = 0;
    int aligned_calls = 0;

    const auto dur_1s = Duration::from_chrono(std::chrono::seconds(1)).value();
    const auto dur_500ms = Duration::from_chrono(std::chrono::milliseconds(500)).value();

    ContractDefinitionBuilder builder;

    // 1. Scalar channel (Tween<double> wrapped with call counter to test single-channel isolation)
    const auto scalar_tween = Tween<double>::create(0.0, 100.0, dur_1s).value();
    const auto h_scalar = builder.add_sampler_channel<double>(
        dur_1s, [&scalar_calls, scalar_tween](Time t) noexcept -> Sample<double> {
            ++scalar_calls;
            return scalar_tween.sample(t);
        }).value();

    // 2. Discrete output channel
    const auto discrete_tween = Tween<Phase, DiscreteInterpolation>::create(Phase::Idle, Phase::Active, dur_500ms).value();
    const auto h_discrete = builder.add_sampler_channel<Phase>(
        dur_500ms, [&discrete_calls, discrete_tween](Time t) noexcept -> Sample<Phase> {
            ++discrete_calls;
            return discrete_tween.sample(t);
        }).value();

    // 3. Absent contribution channel: absent for t < 500ms, present(0) at t >= 500ms (proving absence != 0!),
    //    and returns Error at t == 999ms to verify all-or-nothing bulk error rollback.
    const auto h_optional = builder.add_sampler_channel<int>(
        dur_1s, [&absent_calls](Time t) noexcept -> Sample<int> {
            ++absent_calls;
            if (t == Time::from_chrono(std::chrono::milliseconds(999)).value()) {
                return Sample<int>::failure(ErrorCode::InvalidArgument, "injected channel error");
            }
            if (t < Time::from_chrono(std::chrono::milliseconds(500)).value()) {
                return Sample<int>::absent();
            }
            return Sample<int>::present(0);
        }).value();

    // 4. Nontrivial over-aligned (alignas(64)) custom value channel
    const auto h_aligned = builder.add_sampler_channel<AlignedTracked>(
        dur_1s, [&aligned_calls](Time t) noexcept -> Sample<AlignedTracked> {
            ++aligned_calls;
            if (t < Time::zero()) {
                return Sample<AlignedTracked>::absent();
            }
            const int ms = static_cast<int>(t.nanoseconds() / 1000000LL);
            return Sample<AlignedTracked>::present(AlignedTracked("frame-" + std::to_string(ms), ms));
        }).value();

    const auto def_res = builder.build();
    require(def_res.has_value(), "contract fixture builds successfully");
    const HeterogeneousDefinition& def = def_res.value();

    // Transport-agnostic metadata exposes duration without scalar assumption
    const DefinitionMetadata meta = def.metadata();
    require(meta.duration == dur_1s, "heterogeneous definition duration matches longest channel");
    require(def.output_layout().channel_count() == 4, "4 heterogeneous channels");
    require(def.output_layout().buffer_alignment() >= alignof(AlignedTracked),
            "buffer alignment honors over-aligned 64-byte channel");

    // Layout copy compatibility
    const OutputLayout layout_copy = def.output_layout();
    require(def.output_layout().compatible_with(layout_copy), "copied OutputLayout is compatible");

    // Single-channel query does NOT invoke unrelated channel samplers!
    scalar_calls = discrete_calls = absent_calls = aligned_calls = 0;
    const auto single_s = def.sample_channel(h_scalar, Time::from_chrono(std::chrono::milliseconds(250)).value());
    require(single_s.is_present(), "single-channel scalar present");
    require_near(single_s.value(), 25.0, 1e-14, "single-channel scalar value");
    require(scalar_calls == 1 && discrete_calls == 0 && absent_calls == 0 && aligned_calls == 0,
            "single-channel query does not invoke unrelated samplers");

    // Bulk evaluation into reusable EvaluationBuffer
    {
        auto buf_res = EvaluationBuffer::create(layout_copy);
        require(buf_res.has_value(), "EvaluationBuffer created from compatible layout copy");
        EvaluationBuffer buffer = std::move(buf_res.value());
        require(!buffer.has_valid_sample(), "fresh buffer has no valid sample");
        require(buffer.read(h_scalar).error() == ErrorCode::NoValidSample, "reading fresh buffer returns NoValidSample");

        // Evaluate at t = 250ms: scalar=25.0, discrete=Idle, optional=ABSENT, aligned="frame-250" (64-byte aligned!)
        const auto ev1 = def.evaluate(Time::from_chrono(std::chrono::milliseconds(250)).value(), buffer);
        require(ev1.has_value() && buffer.has_valid_sample(), "bulk evaluate at 250ms ok");

        const auto r_s1 = buffer.read(h_scalar);
        const auto r_d1 = buffer.read(h_discrete);
        const auto r_o1 = buffer.read(h_optional);
        const auto r_a1 = buffer.read(h_aligned);

        require(r_s1.is_present(), "250ms scalar present");
        require_near(r_s1.value(), 25.0, 1e-14, "250ms scalar value");
        require(r_d1.is_present() && r_d1.value() == Phase::Idle, "250ms discrete Idle");
        require(r_o1.is_absent() && r_o1.ok(), "250ms optional channel is absent (not error, not 0)");
        require(r_a1.is_present() && r_a1.value().label == "frame-250" && r_a1.value().sequence == 250,
                "250ms aligned custom value present");
        require((reinterpret_cast<std::uintptr_t>(r_a1.ptr()) % alignof(AlignedTracked)) == 0,
                "custom value stored at exact 64-byte alignment");
        require(AlignedTracked::live_count == 1, "exactly 1 live AlignedTracked in buffer");

        // Evaluate at t = 600ms: optional becomes present(0), discrete becomes Active
        const auto ev2 = def.evaluate(Time::from_chrono(std::chrono::milliseconds(600)).value(), buffer);
        require(ev2.has_value(), "bulk evaluate at 600ms ok");
        require(buffer.read(h_discrete).value() == Phase::Active, "600ms discrete Active");
        const auto r_o2 = buffer.read(h_optional);
        require(r_o2.is_present() && r_o2.value() == 0, "600ms optional present with value 0");
        require(buffer.read(h_aligned).value().sequence == 600, "600ms aligned value updated");
        require(AlignedTracked::live_count == 1, "previous AlignedTracked destroyed before new value");

        // Re-evaluate at t = -100ms (out of order!): optional AND aligned both become ABSENT;
        // verify NO stale presence survives and AlignedTracked was destroyed!
        const auto ev3 = def.evaluate(Time::from_chrono(std::chrono::milliseconds(-100)).value(), buffer);
        require(ev3.has_value(), "bulk evaluate at -100ms ok");
        require(buffer.read(h_optional).is_absent(), "stale optional value cleared to absent");
        require(buffer.read(h_aligned).is_absent(), "stale aligned value cleared to absent");
        require(AlignedTracked::live_count == 0, "destroyed AlignedTracked when channel became absent");

        // Populate again at 600ms, then trigger an error at 999ms:
        // Verify ALL slots (including scalar & aligned) are invalidated and NO slot is readable!
        require(def.evaluate(Time::from_chrono(std::chrono::milliseconds(600)).value(), buffer).has_value(),
                "repopulate at 600ms");
        require(AlignedTracked::live_count == 1, "live before error");

        const auto ev_err = def.evaluate(Time::from_chrono(std::chrono::milliseconds(999)).value(), buffer);
        require(!ev_err.has_value() && ev_err.error() == ErrorCode::InvalidArgument, "channel error surfaced");
        require(!buffer.has_valid_sample(), "buffer invalidated on bulk error");
        require(AlignedTracked::live_count == 0, "all live objects destroyed on bulk error");
        require(buffer.read(h_scalar).is_error(), "scalar slot NOT readable after bulk error");
        require(buffer.read(h_discrete).is_error(), "discrete slot NOT readable after bulk error");
        require(buffer.read(h_optional).is_error(), "optional slot NOT readable after bulk error");
        require(buffer.read(h_aligned).is_error(), "aligned slot NOT readable after bulk error");

        // Populate once more and verify buffer destructor destroys live AlignedTracked cleanly
        require(def.evaluate(Time::from_chrono(std::chrono::milliseconds(100)).value(), buffer).has_value(),
                "populate before buffer destruction");
        require(AlignedTracked::live_count == 1, "1 live before scope exit");
    }
    require(AlignedTracked::live_count == 0, "zero leaks after EvaluationBuffer destruction");
    require(AlignedTracked::construct_count == AlignedTracked::destroy_count,
            "every constructed AlignedTracked was destroyed");

    // Independently prepared layout with identical types is NOT implicitly compatible!
    ContractDefinitionBuilder other_builder;
    const auto h_other_scalar = other_builder.add_channel(Tween<double>::create(0.0, 1.0, dur_1s).value()).value();
    const auto other_def = other_builder.build().value();

    require(!def.output_layout().compatible_with(other_def.output_layout()),
            "independently prepared layouts are NOT implicitly compatible");

    auto other_buf = EvaluationBuffer::create(other_def.output_layout()).value();
    require(other_def.evaluate(Time::zero(), other_buf).has_value(), "other_buf populated");
    require(other_buf.has_valid_sample(), "other_buf valid before mismatched evaluate");

    // Evaluating `def` into `other_buf` must fail AND invalidate `other_buf`!
    const auto bad_eval = def.evaluate(Time::zero(), other_buf);
    require(!bad_eval.has_value() && bad_eval.error() == ErrorCode::IncompatibleLayout,
            "mismatched buffer layout rejected");
    require(!other_buf.has_valid_sample(), "failed mismatched bulk evaluate invalidates previous sample");

    // Foreign handle rejected by both buffer.read and def.sample_channel
    auto valid_buf = EvaluationBuffer::create(def.output_layout()).value();
    require(def.evaluate(Time::zero(), valid_buf).has_value(), "valid_buf populated");
    require(valid_buf.read(h_other_scalar).error() == ErrorCode::IncompatibleLayout,
            "foreign handle rejected by buffer.read");
    require(def.sample_channel(h_other_scalar, Time::zero()).error() == ErrorCode::IncompatibleLayout,
            "foreign handle rejected by sample_channel");

    // Explicit duration shorter than channel duration is rejected
    ContractDefinitionBuilder short_dur_builder;
    require(short_dur_builder.add_channel(Tween<double>::create(0.0, 1.0, dur_1s).value()).has_value(),
            "add 1s channel");
    short_dur_builder.set_duration(dur_500ms);
    const auto short_res = short_dur_builder.build();
    require(!short_res.has_value() && short_res.error() == ErrorCode::InvalidDefinition,
            "reject explicit authored duration shorter than channel duration");

    // Explicit authored duration longer than channel duration is preserved
    ContractDefinitionBuilder long_dur_builder;
    const auto dur_2s = Duration::from_chrono(std::chrono::seconds(2)).value();
    require(long_dur_builder.add_channel(Tween<double>::create(0.0, 1.0, dur_1s).value()).has_value(),
            "add 1s channel for extended duration");
    long_dur_builder.set_duration(dur_2s);
    const auto long_def = long_dur_builder.build();
    require(long_def.has_value() && long_def.value().duration() == dur_2s,
            "explicit authored duration longer than channels preserved");

    // EvaluationBuffer move construction and move assignment preserve nontrivial lifetime invariants
    AlignedTracked::live_count = 0;
    AlignedTracked::construct_count = 0;
    AlignedTracked::destroy_count = 0;
    {
        auto b1 = EvaluationBuffer::create(def.output_layout()).value();
        require(def.evaluate(Time::from_chrono(std::chrono::milliseconds(150)).value(), b1).has_value(),
                "populate b1");
        require(AlignedTracked::live_count == 1, "b1 owns 1 live AlignedTracked");

        EvaluationBuffer b2(std::move(b1));
        require(!b1.valid() && !b1.has_valid_sample(), "moved-from b1 cleared");
        require(b2.has_valid_sample() && b2.read(h_aligned).value().sequence == 150,
                "move-constructed b2 retains sample");
        require(AlignedTracked::live_count == 1, "move-construct did not duplicate or leak");

        auto b3 = EvaluationBuffer::create(def.output_layout()).value();
        require(def.evaluate(Time::from_chrono(std::chrono::milliseconds(300)).value(), b3).has_value(),
                "populate b3");
        require(AlignedTracked::live_count == 2, "b2 and b3 each own 1 live object");

        b3 = std::move(b2);
        require(AlignedTracked::live_count == 1, "move-assign destroyed previous b3 object");
        require(b3.read(h_aligned).value().sequence == 150, "b3 now holds b2 sample");
    }
    require(AlignedTracked::live_count == 0, "all moved buffer objects destroyed cleanly");
    require(AlignedTracked::construct_count == AlignedTracked::destroy_count,
            "moved buffer construct/destroy counts match");

    // ContractDefinitionBuilder is non-copyable (prevents layout-identity aliasing) and
    // moving a builder transfers identity while assigning a fresh distinct identity to moved-from.
    static_assert(!std::is_copy_constructible_v<ContractDefinitionBuilder>,
                  "ContractDefinitionBuilder must not be copy-constructible");
    static_assert(!std::is_copy_assignable_v<ContractDefinitionBuilder>,
                  "ContractDefinitionBuilder must not be copy-assignable");
    static_assert(std::is_move_constructible_v<ContractDefinitionBuilder>,
                  "ContractDefinitionBuilder must be move-constructible");
    static_assert(std::is_move_assignable_v<ContractDefinitionBuilder>,
                  "ContractDefinitionBuilder must be move-assignable");

    ContractDefinitionBuilder src_builder;
    const auto moved_handle = src_builder.add_channel(Tween<double>::create(0.0, 10.0, dur_1s).value()).value();
    ContractDefinitionBuilder dst_builder(std::move(src_builder));

    // Reusing moved-from builder produces an independent layout that is incompatible with dst_builder's layout.
    const auto reused_handle1 = src_builder.add_channel(Tween<double>::create(0.0, 1.0, dur_1s).value()).value();
    const auto reused_handle2 = src_builder.add_channel(Tween<double>::create(0.0, 2.0, dur_1s).value()).value();
    (void)reused_handle1;
    (void)reused_handle2;

    const auto dst_def = dst_builder.build().value();
    const auto reused_def = src_builder.build().value();
    require(!dst_def.output_layout().compatible_with(reused_def.output_layout()),
            "moved-from builder produces distinct incompatible OutputLayout");

    auto dst_buf = EvaluationBuffer::create(dst_def.output_layout()).value();
    require(dst_def.evaluate(Time::from_chrono(std::chrono::milliseconds(500)).value(), dst_buf).has_value(),
            "moved-to definition evaluates into its buffer");
    require_near(dst_buf.read(moved_handle).value(), 5.0, 1e-14,
                 "handle obtained before move remains valid on moved-to definition");

    const auto mismatch_eval = reused_def.evaluate(Time::zero(), dst_buf);
    require(!mismatch_eval.has_value() && mismatch_eval.error() == ErrorCode::IncompatibleLayout,
            "reused moved-from definition rejects moved-to buffer cleanly without memory error");
    require(!dst_buf.has_valid_sample(), "rejected evaluate invalidates buffer");
}

} // namespace

int main() {
    test_strict_build_witness();
    test_pure_tween_semantics();
    test_non_rtti_type_id_and_typed_definition();
    test_shared_heterogeneous_contract_fixture();
    std::cout << "twink_evaluation_tests passed\n";
    return 0;
}
