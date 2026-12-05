// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#include <twink/evaluation.hpp>

#include <chrono>
#include <iostream>
#include <string>

int main() {
    using namespace std::chrono_literals;
    using namespace twink;

    const auto gain = ChannelId::named("gain");
    const auto mode = ChannelId::compact(17);
    const auto label = ChannelId::named("label");
    const auto time = [](auto d) { return Time::from_chrono(d).value(); };
    const auto duration = [](auto d) { return Duration::from_chrono(d).value(); };

    TimelineBuilder ramp;
    KeyframeTrackBuilder<double> keys;
    keys.keys() = {{time(0ms), 0.0}, {time(200ms), 1.0}, {time(400ms), 0.5}};
    auto track = keys.build();
    if (!track || !ramp.add(gain, time(0ms), track.value()) ||
        !ramp.add_marker(Marker(time(400ms), MarkerId::named("ramp-end")))) return 1;

    TimelineBuilder modulation;
    auto procedural = make_sine(0.5, 0.25, duration(200ms), time(0ms), duration(400ms));
    if (!procedural || !modulation.add(gain, time(0ms), procedural.value())) return 1;
    auto blended = TimelineBuilder::parallel({ramp, modulation});
    if (!blended || !blended.value().set_blend(gain, BlendPolicy<double>::weighted())) return 1;

    TimelineBuilder finish;
    auto tail = Tween<double>::create(0.5, 0.0, 200ms);
    if (!tail || !finish.add(gain, time(0ms), tail.value()) ||
        !finish.add_marker(Marker::with_payload(time(200ms), MarkerId::named("finished"), std::string("Ready"))))
        return 1;
    auto sequence = TimelineBuilder::sequence({blended.value(), finish});
    if (!sequence) return 1;

    TimelineBuilder switch_mode;
    auto discrete = Tween<bool, DiscreteInterpolation>::create(false, true, 200ms);
    if (!discrete || !switch_mode.add(mode, time(0ms), discrete.value())) return 1;
    TimelineBuilder caption;
    auto message = make_procedural<std::string>(duration(200ms), [](Time) noexcept {
        return std::string("Ready");
    });
    if (!message || !caption.add(label, time(0ms), message.value(), SegmentExtrapolation::NoContribution))
        return 1;
    auto stagger = TimelineBuilder::stagger(duration(300ms), {switch_mode, caption});
    if (!stagger) return 1;

    TimelineBuilder draft;
    if (!draft.add_group(time(0ms), sequence.value()) || !draft.add_group(time(200ms), stagger.value()))
        return 1;
    draft.set_duration(duration(1s));
    auto prepared = draft.build();
    if (!prepared) {
        std::cerr << prepared.error().message << '\n';
        return 1;
    }

    const auto& timeline = prepared.value();
    const auto gain_handle = timeline.channel<double>(gain).value();
    const auto mode_handle = timeline.channel<bool>(mode).value();
    const auto label_handle = timeline.channel<std::string>(label).value();
    auto storage = EvaluationBuffer::create(timeline.output_layout());
    if (!storage) return 1;

    std::cout << timeline.authored()->groups().size() << " top-level groups, "
              << timeline.duration().to_seconds() << " seconds\n";
    // Arbitrary playheads, not incremental playback.
    for (auto playhead : {600ms, 200ms, 500ms, 900ms, 0ms}) {
        if (!timeline.evaluate(time(playhead), storage.value())) return 1;
        const auto value = storage.value().read(gain_handle);
        const auto enabled = storage.value().read(mode_handle);
        const auto name = storage.value().read(label_handle);
        std::cout << playhead.count() << " ms: gain=" << value.value()
                  << ", mode=" << (enabled.is_present() ? (enabled.value() ? "on" : "off") : "(absent)")
                  << ", label=" << (name.is_present() ? name.value() : "(absent)") << '\n';
    }

    MarkerCrossings crossed(2);
    if (!timeline.marker_track().crossings(time(0ms), time(600ms), crossed)) return 1;
    for (std::size_t i = 0; i < crossed.size(); ++i) {
        const auto& marker = *crossed.at(i);
        std::cout << "Marker " << *marker.id().name() << " at " << marker.time().to_seconds() << "s\n";
    }
}
