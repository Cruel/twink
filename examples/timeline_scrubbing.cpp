// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#include <twink/evaluation.hpp>

#include <chrono>
#include <iostream>
#include <string>

namespace {
struct Label {
    std::string text;
};
}

int main() {
    using namespace std::chrono_literals;
    using namespace twink;

    const auto gain = ChannelId::named("gain");
    const auto mode = ChannelId::compact(17);
    const auto label = ChannelId::named("label");
    const auto time = [](auto d) { return Time::from_chrono(d).value(); };
    const auto duration = [](auto d) { return Duration::from_chrono(d).value(); };

    TimelineBuilder draft;
    KeyframeTrackBuilder<double> keys;
    keys.keys() = {{time(0ms), 0.0}, {time(400ms), 1.0}, {time(800ms), 0.5}};
    auto track = keys.build();
    auto discrete = Tween<bool, DiscreteInterpolation>::create(false, true, 400ms);
    auto caption = make_procedural<Label>(duration(200ms), [](Time) noexcept {
        return Label{"Ready"};
    });
    if (!track || !discrete || !caption ||
        !draft.add(gain, time(0ms), track.value()) ||
        !draft.add(mode, time(0ms), discrete.value()) ||
        !draft.add(label, time(500ms), caption.value(), SegmentExtrapolation::NoContribution)) {
        return 1;
    }
    draft.set_duration(duration(1s));
    auto prepared = draft.build();
    if (!prepared) {
        std::cerr << prepared.error().message << '\n';
        return 1;
    }

    const auto& timeline = prepared.value();
    const auto gain_handle = timeline.channel<double>(gain).value();
    const auto mode_handle = timeline.channel<bool>(mode).value();
    const auto label_handle = timeline.channel<Label>(label).value();
    auto storage = EvaluationBuffer::create(timeline.output_layout());
    if (!storage) {
        return 1;
    }
    auto& buffer = storage.value();

    std::cout << timeline.children().size() << " authored children, "
              << timeline.duration().to_seconds() << " seconds\n";
    // Arbitrary playheads, not incremental playback.
    for (auto playhead : {600ms, 200ms, 500ms, 900ms, 0ms}) {
        const auto sampled = timeline.evaluate(time(playhead), buffer);
        if (!sampled) {
            std::cerr << sampled.error().message << '\n';
            return 1;
        }
        const auto name = buffer.read(label_handle);
        std::cout << playhead.count() << " ms: gain=" << buffer.read(gain_handle).value()
                  << ", mode=" << (buffer.read(mode_handle).value() ? "on" : "off")
                  << ", label=" << (name.is_present() ? name.value().text : "(absent)") << '\n';
    }
}
