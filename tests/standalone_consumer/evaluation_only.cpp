// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#include <chrono>
#include <cmath>
#include <iostream>

#include <twink/evaluation.hpp>
#include "integrated_fixture.hpp"

int main() {
    const auto info = twink::evaluation_build_info();
    if (!info.strict_enforced || info.rtti_enabled || info.exceptions_enabled || info.cxx_standard != 201703L) {
        std::cerr << "twink::evaluation archive did not satisfy strict C++17/no-RTTI/no-exceptions.\n";
        return 1;
    }
    if (!twink::BuildConfig::strict_enforced || twink::BuildConfig::rtti_enabled ||
        twink::BuildConfig::exceptions_enabled || twink::BuildConfig::cxx_standard != 201703L) {
        std::cerr << "Standalone evaluation consumer did not satisfy strict C++17/no-RTTI/no-exceptions.\n";
        return 1;
    }

    const auto tween = twink::Tween<double>::create(0.0, 10.0, std::chrono::seconds(1));
    if (!tween) {
        return 1;
    }
    const auto mid = tween.value().sample(twink::Time::from_seconds(0.5).value());
    if (!mid.is_present() || std::fabs(mid.value() - 5.0) > 1e-14) {
        return 1;
    }

    auto fade = twink::ValueTween<double>::create(0.0).value();
    fade.start(tween.value());
    if (!fade.update(std::chrono::milliseconds(500)) || fade.value() != 5.0 ||
        !fade.retarget(15.0, std::chrono::milliseconds(250)) || fade.value() != 5.0 || fade.progress() != 0.0) {
        return 1;
    }
    const auto original_end = tween.value().sample(twink::Time::from_nanoseconds(1000000000));
    if (!original_end.is_present() || original_end.value() != 10.0 ||
        !fade.update(std::chrono::milliseconds(250)) || fade.value() != 15.0 || !fade.completed()) {
        return 1;
    }

    const auto id = twink::ChannelId::compact(123);
    twink::TimelineBuilder timeline_builder;
    if (!timeline_builder.add(id, twink::Time::from_nanoseconds(100), tween.value())) {
        return 1;
    }
    auto timeline = timeline_builder.build();
    if (!timeline) {
        return 1;
    }
    auto handle = timeline.value().channel<double>(id);
    auto buffer = twink::EvaluationBuffer::create(timeline.value().output_layout());
    if (!handle || !buffer || !timeline.value().evaluate(twink::Time::zero(), buffer.value()) ||
        !buffer.value().read(handle.value()).is_absent() ||
        !timeline.value().evaluate(twink::Time::from_nanoseconds(500000100), buffer.value()) ||
        !buffer.value().read(handle.value()).is_present() ||
        buffer.value().read(handle.value()).value() != 5.0) {
        return 1;
    }

    // The composition and local Marker crossing seam must link without Player.
    twink::TimelineBuilder nested;
    if (!nested.add(id, twink::Time::zero(), tween.value()) ||
        !nested.add_marker(twink::Marker::with_payload(twink::Time::from_nanoseconds(10),
                                                      twink::MarkerId::compact(8), 42))) {
        return 1;
    }
    auto parallel = twink::TimelineBuilder::parallel({nested, nested});
    if (!parallel || !parallel.value().set_blend(id, twink::BlendPolicy<double>::weighted())) return 1;
    twink::TimelineBuilder composed;
    if (!composed.add_group(twink::Time::from_nanoseconds(100), parallel.value())) return 1;
    auto snapshot = composed.build();
    if (!snapshot) return 1;
    const auto h = snapshot.value().channel<double>(id);
    if (!h) return 1;
    const auto sample = snapshot.value().sample_channel(h.value(), twink::Time::from_nanoseconds(500000100));
    twink::MarkerCrossings crossings(2);
    if (!sample.is_present() || sample.value() != 5.0 ||
        !snapshot.value().definition().marker_track().crossings(twink::Time::zero(), twink::Time::from_nanoseconds(110), crossings) ||
        crossings.size() != 2 || !crossings.at(0)->payload<int>() || *crossings.at(0)->payload<int>() != 42) return 1;

    const auto integrated = twink_cert::make_timeline();
    if (!integrated) return 1;
    auto integrated_buffer = twink::EvaluationBuffer::create(integrated.value().output_layout());
    if (!integrated_buffer || !twink_cert::pure_contract(integrated.value(), integrated_buffer.value())) return 1;

    std::cout << "standalone_evaluation_consumer passed\n";
    return 0;
}
