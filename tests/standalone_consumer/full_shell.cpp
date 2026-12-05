// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#include <iostream>

#include <twink/twink.hpp>
#include "integrated_fixture.hpp"

int main() {
    const auto info = twink::twink_build_info();
    if (!info.strict_enforced || info.rtti_enabled || info.exceptions_enabled || info.cxx_standard != 201703L) {
        std::cerr << "twink::twink archive did not satisfy strict C++17/no-RTTI/no-exceptions.\n";
        return 1;
    }
    if (!twink::BuildConfig::strict_enforced || twink::BuildConfig::rtti_enabled ||
        twink::BuildConfig::exceptions_enabled || twink::BuildConfig::cxx_standard != 201703L) {
        std::cerr << "Standalone full consumer did not satisfy strict C++17/no-RTTI/no-exceptions.\n";
        return 1;
    }

    const auto duration = twink::Duration::from_nanoseconds(8).value();
    const auto fade = twink::Tween<double>::create(0.0, 1.0, duration).value();
    const auto definition = twink::TypedDefinition<double>::from(fade).value();
    auto player = twink::Player<twink::TypedDefinition<double>>::create(definition).value();
    twink::Event events[2]{};
    const twink::EventBuffer output{events, 2};
    if (!player.play(output) || player.advance(duration.as_time(), output).size() != 2 ||
        player.state() != twink::PlayerState::Completed ||
        !player.seek(twink::Time::from_nanoseconds(4)) || player.state() != twink::PlayerState::Idle ||
        player.current_sample().value() != 0.5) {
        std::cerr << "Standalone Player did not retain a silent idle preview.\n";
        return 1;
    }

    double bound = 0.;
    twink::Manager manager;
    twink::ManagedEvent managed_events[2]{};
    const twink::ManagedEventBuffer managed_output{managed_events, 2, twink::EventDelivery::Dispatch};
    const auto registration = twink::animate(bound).to(1.).over(duration).add(manager);
    int completions = 0;
    if (!registration || !manager.reserve_dispatch(2) ||
        !manager.on_complete(registration.value(), [&](const twink::Event& event) {
            if (event.completion == twink::CompletionReason::Natural && bound == 1.) ++completions;
        }) || !manager.play(registration.value(), managed_output) ||
        manager.update(duration.as_time(), managed_output).size() != 2 || bound != 1. || completions != 1 ||
        manager.status(registration.value()).value() != twink::PlayerState::Completed ||
        !manager.release(registration.value()) || manager.status(registration.value())) {
        std::cerr << "Standalone Manager did not apply and retain the terminal sample.\n";
        return 1;
    }

    const auto integrated = twink_cert::make_timeline();
    if (!integrated) return 1;
    const auto& timeline = integrated.value();
    auto first = twink::Player<twink::HeterogeneousDefinition>::create(timeline.definition()).value();
    auto second = twink::Player<twink::HeterogeneousDefinition>::create(timeline.definition()).value();
    for (const auto& expected : twink_cert::samples) {
        if (!first.seek(twink_cert::ns(expected.time)) ||
            !twink_cert::matches(first.current_sample(), timeline, expected) ||
            second.state() != twink::PlayerState::Idle) return 1;
    }
    if (!second.seek(twink_cert::ns(2)) ||
        !twink_cert::matches(second.current_sample(), timeline, twink_cert::samples[1]) ||
        !twink_cert::matches(first.current_sample(), timeline, twink_cert::samples[6])) return 1;
    double gain = -1.;
    twink_cert::Vec position{};
    bool enabled = false;
    twink::TimelineBindings bindings;
    if (!bindings.add(timeline.channel<double>(twink_cert::gain()).value(), twink::Binding<double>::reference(gain)) ||
        !bindings.add(timeline.channel<twink_cert::Vec>(twink_cert::path()).value(), twink::Binding<twink_cert::Vec>::reference(position)) ||
        !bindings.add(timeline.channel<bool>(twink_cert::mode()).value(), twink::Binding<bool>::reference(enabled))) return 1;
    auto handle = manager.add(timeline.definition(), bindings);
    if (!handle || !manager.reserve_dispatch(8)) return 1;
    int markers = 0, finished = 0;
    auto observer = manager.subscribe(handle.value(), twink::EventKind::Marker, [&] { ++markers; });
    if (!observer || !manager.on_complete(handle.value(), [&] {
        if (gain == 0. && position == twink_cert::Vec{4.,0.} && enabled) ++finished;
    })) return 1;
    const auto delivery = twink::ManagedEventBuffer::dispatch_only();
    if (!manager.play(handle.value(), delivery) || !manager.update(twink_cert::ns(2), delivery) ||
        std::fabs(gain - 3.) > 1e-12 || position != twink_cert::Vec{0.875,2.25} || enabled ||
        !manager.update(twink_cert::ns(14), delivery) || markers != 2 || finished != 1) return 1;

    std::cout << "standalone_full_consumer passed\n";
    return 0;
}
