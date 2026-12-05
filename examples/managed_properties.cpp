// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#include <chrono>
#include <iostream>
#include <twink/twink.hpp>

int main() {
    using namespace twink;
    using namespace std::chrono_literals;
    double opacity = 0.;
    Manager manager;
    ManagedEvent events[8]{};
    const ManagedEventBuffer output{events, 8};
    const auto duration = Duration::from_chrono(500ms).value();
    const auto added = animate(opacity).to(1.).over(duration)
        .ease(Easing(EasingPreset::QuadOut)).add(manager);
    if (!added) return 1;
    const auto handle = added.value();
    if (!manager.play(handle, output) || !manager.update(Time::from_chrono(250ms).value(), output)) return 1;
    std::cout << "Midpoint: " << opacity << '\n';
    if (!manager.retarget(handle, 0., duration, output) || !manager.finish(handle, output)) return 1;
    std::cout << "Finished: " << opacity << '\n';
    if (manager.status(handle).value() != PlayerState::Completed || opacity != 0.) return 1;
    return manager.release(handle) ? 0 : 1;
}
