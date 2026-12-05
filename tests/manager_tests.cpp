// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#include <array>
#include <memory>
#include <string>
#include <twink/twink.hpp>
#include "test_helpers.hpp"

using namespace twink;
using namespace twink::evaluation;
using namespace twink_test;

namespace {
Time ns(std::int64_t tick) { return Time::from_nanoseconds(tick); }
Duration dur(std::int64_t tick) { return Duration::from_nanoseconds(tick).value(); }

template <typename T>
TypedDefinition<T> typed(T from, T to) {
    return TypedDefinition<T>::from(Tween<T>::create(from, to, dur(10)).value()).value();
}

void test_transitions_and_batch() {
    Manager manager;
    double direct = 0;
    struct Target { double member = 0; double nested[2]{}; } target;
    double setter = -1;
    unsigned writes = 0;
    bool reentry_rejected = false;
    bool all_committed = false;
    auto first = animate(direct).to(10).over(dur(10)).add(manager).value();
    auto second = manager.add(typed(0., 20.),
        Binding<double>::member(target, &Target::member)).value();
    unsigned samples = 0;
    auto procedural = TypedDefinition<double>::from_sampler(dur(10), [&](Time time) {
        ++samples; // Instrument evaluation without changing the returned value.
        return Sample<double>::present(static_cast<double>(time.nanoseconds()) * 3.);
    }).value();
    auto third = manager.add(procedural, Binding<double>::accessor(target,
        [](Target& object) -> double& { return object.nested[1]; })).value();
    auto fourth = animate(Binding<double>::setter([&](const double& value) {
        ++writes;
        setter = value;
        reentry_rejected = !manager.update(ns(1), {}) && !manager.clear() && !manager.release(first) &&
                           !manager.cancel(second, {}) && !manager.add(typed(1., 2.), Binding<double>::reference(direct));
        all_committed = manager.sample(first).value()->value() == value / 4;
    }), 0.).to(40).over(dur(10)).add(manager).value();
    ManagedEvent events[12]{};
    const ManagedEventBuffer output{events, 12};
    require(manager.retarget(first, 3., dur(10), output).error() == ErrorCode::NoValidSample &&
            manager.status(first).value() == PlayerState::Idle && direct == 0, "idle Retarget requires a committed source");
    require(manager.play(first, output) && manager.play(second, output) && manager.play(third, output) &&
            manager.play(fourth, output), "start independent bound Players");
    require(writes == 1 && reentry_rejected && all_committed && manager.size() == 4, "setter reentry rejected");
    const auto last = events[0];
    const auto failed = manager.update(ns(5), {events, 3});
    require(!failed && failed.error() == ErrorCode::EventCapacityExceeded && failed.required_capacity() == 4 &&
            failed.size() == 0 && events[0].player == last.player && events[0].event.kind == last.event.kind &&
            direct == 0 && target.member == 0 && target.nested[1] == 0 && setter == 0 && writes == 1 && samples == 1 &&
            manager.position(first).value().local_time == ns(0), "capacity failure rolls back whole batch");
    require(manager.update(ns(5), output).size() == 4 && direct == 5 && target.member == 10 &&
            target.nested[1] == 15 && setter == 20 && writes == 2 && all_committed &&
            events[0].player == first.id() && events[1].player == second.id() &&
            events[2].player == third.id() && events[3].player == fourth.id(),
            "all samples commit before writes; stable registration order");
    require(manager.cancel(first, output).size() == 1 && events[0].event.kind == EventKind::Cancelled &&
            direct == 5 && manager.sample(first).value()->value() == 5, "cancel holds sample");
    require(manager.finish(second, output).size() == 1 && target.member == 20 &&
            events[0].event.completion == CompletionReason::Forced &&
            manager.status(second).value() == PlayerState::Completed, "finish applies exact endpoint");
    require(!manager.retarget(third, 2., dur(10), output) &&
            manager.retarget(fourth, true, dur(10), output).error() == ErrorCode::TypeMismatch,
            "arbitrary definitions and incompatible destinations reject Retarget");
    setter = 999; // Retarget must use the committed value, not read the destination.
    require(!manager.retarget(fourth, 60., dur(10), {}) && setter == 999 &&
            manager.sample(fourth).value()->value() == 20, "Retarget failure leaves old traversal intact");
    require(manager.retarget(fourth, 60., dur(10), output).size() == 1 && setter == 20 &&
            events[0].event.kind == EventKind::Started, "setter-only Retarget starts at committed value");
    require(manager.update(ns(5), output) && setter == 40 && direct == 5 && target.member == 20 &&
            target.nested[1] == 30 && manager.status(third).value() == PlayerState::Completed,
            "terminal Players are retained and not written by later updates");
    require(manager.finish(fourth, output) && setter == 60 && manager.status(fourth).value() == PlayerState::Completed,
            "retargeted transition settles at new destination");
    require(manager.retarget(first, 15., dur(10), output) && direct == 5 &&
            manager.update(ns(10), output) && direct == 15, "retarget cancelled transition");
    require(manager.retarget(second, 25., dur(10), output) && target.member == 20 &&
            manager.finish(second, output) && target.member == 25, "erased Tween retains destination provenance");
    require(manager.release(second).has_value() && !manager.sample(second) && manager.size() == 3,
            "explicit release invalidates one handle");
    Manager moved(std::move(manager));
    require(!manager.status(first) && moved.status(first) && moved.sample(first).value()->value() == 15,
            "move transfers handle identity");
    Manager other;
    auto foreign = animate(direct).to(3).over(dur(2)).add(other).value();
    require(!other.status(first) && !moved.status(foreign), "cross-manager handles rejected");
    other = std::move(moved);
    require(!moved.status(first) && !other.status(foreign) && other.status(first), "move assignment transfers identity");
    require(other.clear().has_value() && !other.status(first) && other.size() == 0, "clear invalidates all handles");
    auto fresh = animate(direct).to(2).over(dur(2)).add(other).value();
    require(fresh.id() != first.id() && !other.status(first), "no stale handle resurrection");
}

struct alignas(64) Custom {
    inline static int live = 0;
    std::string text;
    explicit Custom(std::string text) : text(std::move(text)) { ++live; }
    Custom(const Custom& other) : text(other.text) { ++live; }
    Custom(Custom&& other) noexcept : text(std::move(other.text)) { ++live; }
    Custom& operator=(const Custom&) = delete;
    Custom& operator=(Custom&&) = delete;
    ~Custom() { --live; }
};

void test_mixed_and_validation() {
    double scalar = -1;
    bool visible = false;
    std::string custom;
    unsigned custom_writes = 0;
    TimelineBuilder builder;
    auto custom_definition = TypedDefinition<Custom>::from_sampler(dur(10), [](Time time) {
        if (time == ns(5)) return Sample<Custom>::absent();
        if (time == ns(8)) return Sample<Custom>::failure(ErrorCode::InvalidArgument);
        return Sample<Custom>::present(Custom(time == ns(10) ? "end" : "start"));
    }).value();
    const auto scalar_id = ChannelId::compact(1), bool_id = ChannelId::compact(2), custom_id = ChannelId::compact(3);
    require(builder.add(scalar_id, ns(0), Tween<double>::create(0, 10, dur(10)).value()).has_value() &&
            builder.add(bool_id, ns(0), Tween<bool, DiscreteInterpolation>::create(false, true, dur(10)).value()).has_value() &&
            builder.add(custom_id, ns(0), custom_definition).has_value(), "build mixed Timeline");
    auto timeline = builder.build().value();
    auto scalar_channel = timeline.channel<double>(scalar_id).value();
    auto bool_channel = timeline.channel<bool>(bool_id).value();
    auto custom_channel = timeline.channel<Custom>(custom_id).value();
    TimelineBindings bindings;
    require(bindings.add(scalar_channel, Binding<double>::reference(scalar)).has_value() &&
            bindings.add(bool_channel, Binding<bool>::reference(visible)).has_value() &&
            bindings.add(custom_channel, Binding<Custom>::setter([&](const Custom& value) {
                require(reinterpret_cast<std::uintptr_t>(&value) % alignof(Custom) == 0, "custom storage alignment");
                custom = value.text;
                ++custom_writes;
            })).has_value(), "bind heterogeneous channels");
    auto pure = EvaluationBuffer::create(timeline.output_layout()).value();
    require(!bindings.apply(pure) && scalar == -1 && custom_writes == 0, "invalid sample cannot write targets");
    require(timeline.evaluate(ns(5), pure).has_value() && scalar == -1 && custom_writes == 0,
            "pure sampling cannot write targets");
    require(bindings.apply(pure).has_value() && scalar == 5 && custom_writes == 0, "absence skips setter");
    auto unrelated = builder.build().value();
    auto wrong = EvaluationBuffer::create(unrelated.output_layout()).value();
    require(unrelated.evaluate(ns(0), wrong).has_value() && !bindings.apply(wrong) && scalar == 5,
            "incompatible layout rejected before any write");
    Manager manager;
    require(!manager.add(unrelated.definition(), bindings) && manager.size() == 0, "reject mismatched layout at admission");
    auto independent = animate(scalar).to(15).over(dur(10)).add(manager).value();
    auto mixed = manager.add(timeline.definition(), bindings).value();
    ManagedEvent events[8]{};
    const ManagedEventBuffer output{events, 8};
    require(manager.play(independent, output) && manager.play(mixed, output) && custom == "start" &&
            custom_writes == 1 && Custom::live >= 1, "managed mixed sample writes all present channels");
    require(manager.update(ns(5), output) && scalar == 5 && !visible && custom == "start" &&
            custom_writes == 1 && manager.sample(mixed).value()->read(custom_channel).is_absent(), "absence invalidates previous sample");
    const auto before = events[0];
    const auto failure = manager.update(ns(3), output);
    require(!failure && failure.error() == ErrorCode::InvalidArgument && scalar == 5 &&
            manager.position(independent).value().local_time == ns(5) && manager.position(mixed).value().local_time == ns(5) &&
            events[0].player == before.player && events[0].event.coordinate == before.event.coordinate &&
            custom_writes == 1, "late sampling failure rolls back earlier Player and preserves events");
    require(!manager.retarget(mixed, 2., dur(10), output), "heterogeneous Retarget rejected");
    require(manager.update(ns(5), output).size() == 4 && scalar == 10 && visible && custom == "end" &&
            custom_writes == 2 && manager.status(mixed).value() == PlayerState::Completed, "exact mixed terminal values");
    pure.clear(); wrong.clear();
    require(manager.clear().has_value() && Custom::live == 0, "clear promptly destroys custom sample storage");
}

void test_instant_and_retarget_policy() {
    double value = 0.;
    Manager manager;
    const auto handle = animate(value).to(10.).over(dur(10)).add(manager).value();
    ManagedEvent events[16]{};
    const ManagedEventBuffer output{events, 16};
    const PlaybackPolicy policy{ns(0), ns(10), dur(2), dur(1), 3, LoopMode::PingPong};
    require(manager.set_policy(handle, policy) && manager.set_rate(handle, -1) &&
            manager.play(handle, output) && manager.update(ns(5), output) && value == 7,
            "reverse delayed repeated traversal supplies current source");
    require(manager.pause(handle, output) &&
            manager.retarget(handle, 15., ns(-1), output).error() == ErrorCode::NegativeDuration &&
            manager.status(handle).value() == PlayerState::Paused && value == 7,
            "invalid Retarget preserves paused traversal");
    require(manager.retarget(handle, 15., dur(8), output) && value == 7 &&
            manager.position(handle).value().direction == Direction::Forward &&
            manager.position(handle).value().phase == PlaybackPhase::Active &&
            manager.update(ns(4), output) && value == 11,
            "Retarget starts fresh forward once policy without old delays");
    require(manager.retarget(handle, 20., Duration::zero(), output) && value == 20 &&
            manager.update(ns(0), output).size() == 2 && manager.status(handle).value() == PlayerState::Completed &&
            events[1].event.completion == CompletionReason::Natural,
            "zero-duration Retarget applies exact value and settles on zero update");
    require(!manager.add(typed(0., 1.), Binding<double>{}) && manager.size() == 1,
            "invalid explicit Binding rejects admission");
}

void test_policies_and_lifetime() {
    TimelineBuilder builder;
    const auto channel = ChannelId::compact(1);
    require(builder.add(channel, ns(0), Tween<double>::create(0, 10, dur(10)).value()).has_value() &&
            builder.add_marker(Marker(ns(5), MarkerId::compact(7))).has_value(), "marked Timeline");
    const auto timeline = builder.build().value();
    double target = -1;
    TimelineBindings bindings;
    require(bindings.add(timeline.channel<double>(channel).value(), Binding<double>::reference(target)).has_value(), "bind marked Timeline");
    Manager manager;
    const PlaybackPolicy infinite{ns(0), ns(10), dur(2), dur(1), 0, LoopMode::Repeat};
    auto player = Player<HeterogeneousDefinition>::create(timeline.definition(), infinite).value();
    require(player.set_rate(-1).size() == 0, "initial reverse orientation");
    auto handle = manager.add(std::move(player), bindings).value();
    ManagedEvent events[32]{};
    const ManagedEventBuffer output{events, 32};
    require(manager.play(handle, output) && target == 10 && manager.update(ns(1), output) &&
            target == 10 && manager.position(handle).value().phase == PlaybackPhase::Delayed,
            "initial delay holds reverse endpoint");
    require(!manager.finish(handle, output) && target == 10 &&
            manager.status(handle).value() == PlayerState::Playing, "infinite natural finish rejected");
    const auto fail = manager.finish(handle, {events, 1}, FinishMode::TraverseMarkers, 1);
    require(!fail && fail.error() == ErrorCode::EventCapacityExceeded && target == 10, "finish capacity failure transactional");
    auto batch = manager.finish(handle, output, FinishMode::TraverseMarkers, 1);
    require(batch.size() == 4 && events[0].event.kind == EventKind::Marker &&
            events[1].event.kind == EventKind::Repeated && events[2].event.kind == EventKind::Marker &&
            events[3].event.kind == EventKind::Completed && events[3].event.completion == CompletionReason::Forced &&
            target == 0 && manager.sample(handle).value()->read(timeline.channel<double>(channel).value()).value() == 0,
            "explicit reverse finite finish traverses both markers and completes");
    require(manager.restart(handle, output) && manager.finish(handle, output, FinishMode::SkipMarkers, 0).size() == 1 &&
            events[0].event.kind == EventKind::Completed && target == 0, "skip finish emits forced completion only");
    require(manager.restart(handle, output) && manager.cancel(handle, output).size() == 1 &&
            events[0].event.kind == EventKind::Cancelled && target == 10, "cancel emits no remaining Markers");
    auto retained = manager.definition(handle).value();
    require(manager.release(handle).has_value() && retained.valid() && !manager.status(handle), "explicit lifetime for borrowed Event Markers");

    std::weak_ptr<int> weak;
    {
        auto owned = std::make_shared<int>(3);
        weak = owned;
        auto abandoned = animate(Binding<double>::setter([owned](double) {}), 0.);
        owned.reset();
        require(!weak.expired() && manager.size() == 0, "abandoned fluent builder owns callable only");
    }
    require(weak.expired(), "abandoned builder releases callable");
    {
        Manager scoped;
        auto owned = std::make_shared<int>(3);
        weak = owned;
        auto registered = animate(Binding<double>::setter([owned](double) {}), 0.).to(10).over(dur(10)).add(scoped).value();
        owned.reset();
        require(scoped.play(registered, output) && !weak.expired(), "Manager owns descriptor");
    }
    require(weak.expired() && target == 10, "unfinished Manager destruction releases owned state, not borrowed target");
}
}

int main() {
    test_transitions_and_batch();
    test_mixed_and_validation();
    test_instant_and_retarget_policy();
    test_policies_and_lifetime();
}
