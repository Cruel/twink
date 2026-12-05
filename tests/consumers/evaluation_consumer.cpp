// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

// Standalone consumer linking ONLY twink::evaluation (depends on twink::math,
// never links full playback / twink::twink).

#include <chrono>
#include <iostream>

#include <twink/evaluation.hpp>

#include "../test_helpers.hpp"
#include "once_mapping_cases.hpp"

int main() {
    using twink::ContractDefinitionBuilder;
    using twink::DiscreteInterpolation;
    using twink::Duration;
    using twink::Easing;
    using twink::EasingPreset;
    using twink::EvaluationBuffer;
    using twink::Sample;
    using twink::Time;
    using twink::Tween;
    using twink_test::require;
    using twink_test::require_near;

    const auto eval_info = twink::evaluation_build_info();
    require(eval_info.cxx_standard >= 201703L, "twink::evaluation C++17+");
    if (twink::BuildConfig::strict_enforced) {
        require(eval_info.strict_enforced && !eval_info.rtti_enabled && !eval_info.exceptions_enabled,
                "twink::evaluation compiled strictly");
        require(!twink::BuildConfig::rtti_enabled && !twink::BuildConfig::exceptions_enabled,
                "evaluation consumer compiled strictly");
    }

    const auto dur = Duration::from_chrono(std::chrono::milliseconds(400)).value();
    const auto fade = Tween<double>::create(0.0, 1.0, dur, Easing(EasingPreset::SineInOut)).value();
    require_near(fade.sample(Time::from_chrono(std::chrono::milliseconds(200)).value()).value(),
                 0.5, 1e-14, "SineInOut midpoint");

    ContractDefinitionBuilder builder;
    const auto h_opacity = builder.add_channel(fade).value();
    const auto h_visible =
        builder.add_channel(Tween<bool, DiscreteInterpolation>::create(false, true, dur).value()).value();
    const auto h_optional = builder.add_sampler_channel<int>(dur, [](Time t) noexcept {
        return (t >= Time::from_chrono(std::chrono::milliseconds(200)).value())
                   ? Sample<int>::present(42)
                   : Sample<int>::absent();
    }).value();
    const auto def = builder.build().value();

    auto buffer = EvaluationBuffer::create(def.output_layout()).value();
    require(def.evaluate(Time::from_chrono(std::chrono::milliseconds(100)).value(), buffer).has_value(),
            "evaluate 100ms");
    require(buffer.read(h_opacity).is_present(), "opacity present");
    require(buffer.read(h_visible).is_present() && !buffer.read(h_visible).value(), "visible false at 100ms");
    require(buffer.read(h_optional).is_absent(), "optional absent at 100ms");

    require(def.evaluate(Time::from_chrono(std::chrono::milliseconds(400)).value(), buffer).has_value(),
            "evaluate 400ms");
    require(buffer.read(h_opacity).value() == 1.0, "opacity 1.0 at end");
    require(buffer.read(h_visible).value() == true, "visible true at end");
    require(buffer.read(h_optional).is_present() && buffer.read(h_optional).value() == 42,
            "optional 42 at end");

    {
        const auto id = twink::ChannelId::compact(91);
        twink::TimelineBuilder child;
        require(child.add(id, Time::zero(), fade).has_value(), "evaluation-only child");
        require(child.add_marker(twink::Marker::with_payload(Time::zero(), twink::MarkerId::compact(7), 42)).has_value(),
                "evaluation-only Marker");
        auto parallel = twink::TimelineBuilder::parallel({child, child}).value();
        require(parallel.set_blend(id, twink::BlendPolicy<double>::weighted()).has_value(), "evaluation-only blend");
        twink::TimelineBuilder root;
        require(root.add_group(Time::from_nanoseconds(1), parallel).has_value(), "evaluation-only composition");
        auto timeline = root.build().value();
        auto handle = timeline.channel<double>(id).value();
        auto sample = timeline.sample_channel(handle, Time::from_nanoseconds(200000001));
        require(sample.is_present(), "evaluation-only nested sample present");
        require_near(sample.value(), 0.5, 1e-14, "evaluation-only weighted sample");
        twink::MarkerCrossings markers(2);
        require(timeline.definition().marker_track().crossings(Time::zero(), Time::from_nanoseconds(1), markers).has_value() &&
                markers.size() == 2 && *markers.at(0)->payload<int>() == 42, "evaluation-only local Marker query");
    }

    using namespace twink::evaluation;
    using twink_test::duration_ns;
    using twink_test::ns;
    for (const auto& test : twink_test::once_mapping_cases) {
        const auto mapped = map_once({duration_ns(test.duration), duration_ns(test.initial_delay)}, {ns(test.coordinate), 0},
                                     test.direction, test.direction);
        require(mapped.has_value(), "once mapping accepts signed coordinate");
        require(mapped.value().local_time == ns(test.local_time) &&
                    mapped.value().direction == test.direction && mapped.value().iteration == 0 &&
                    mapped.value().phase == test.phase && mapped.value().progress == test.progress,
                "once mapping matches reference position and phase");
    }

    const auto half = std::uint32_t{1} << 31;
    const auto before_reverse_activation =
        map_once({duration_ns(8), duration_ns(3)}, {ns(-3), half}, Direction::Reverse, Direction::Reverse);
    require(before_reverse_activation.value().phase == PlaybackPhase::Delayed &&
                before_reverse_activation.value().local_time == ns(8),
            "reverse traversal holds its local endpoint during scaled delay");
    const auto reverse_activation =
        map_once({duration_ns(8), duration_ns(3)}, {ns(-3), 0}, Direction::Reverse, Direction::Reverse);
    require(reverse_activation.value().phase == PlaybackPhase::Active &&
                reverse_activation.value().local_time == ns(8),
            "reverse traversal activates at exact delay boundary");
    const auto delayed_instant =
        map_once({duration_ns(0), duration_ns(3)}, {ns(2), 0}, Direction::Forward, Direction::Forward);
    require(delayed_instant.value().phase == PlaybackPhase::Delayed && delayed_instant.value().progress == 0.0,
            "delayed instant has no progress yet");
    const auto instant_activation =
        map_once({duration_ns(0), duration_ns(3)}, {ns(3), 0}, Direction::Forward, Direction::Forward);
    require(instant_activation.value().phase == PlaybackPhase::Completed &&
                instant_activation.value().progress == 1.0,
            "instant settles at activation boundary");
    const auto invalid_policy =
        map_once({duration_ns(Time::max().nanoseconds()), duration_ns(1)}, {},
                 Direction::Forward, Direction::Forward);
    require(!invalid_policy && invalid_policy.error() == twink::ErrorCode::TimeOverflow,
            "unrepresentable schedule is rejected");

    const auto invalid_direction =
        map_once({duration_ns(8)}, {}, Direction::Forward, static_cast<Direction>(42));
    require(!invalid_direction && invalid_direction.error() == twink::ErrorCode::InvalidArgument,
            "invalid direction is rejected");

    const auto easing = Tween<double>::create(0.0, 1.0, duration_ns(8), Easing(EasingPreset::BackOut)).value();
    const auto overshooting_time =
        map_once({duration_ns(8)}, {ns(5), 0}, Direction::Forward, Direction::Forward);
    require(overshooting_time.value().progress == 0.625 &&
                easing.sample(overshooting_time.value().local_time).value() > 1.0,
            "mapping reports local progress independently of overshooting eased samples");

    const auto path = twink::WaypointPath<double>::create({0.0, 4.0, 0.0}, duration_ns(12),
        twink::WaypointInterpolation::CatmullRom);
    require(path.has_value(), "evaluation-only waypoint definition builds");
    const auto typed_path = twink::TypedDefinition<double>::from(path.value());
    require(typed_path.has_value(), "waypoint implements shared typed definition");
    require_near(typed_path.value().sample(ns(3)).value(), 2.25, 1e-14, "evaluation-only path sample");

    std::cout << "twink_evaluation_consumer passed\n";
    return 0;
}
