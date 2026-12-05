// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#include <iostream>

#include <twink/twink.hpp>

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

    std::cout << "standalone_full_consumer passed\n";
    return 0;
}
