// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#include <twink/twink.hpp>
#include <vector>
#include <string>
#include <memory>
#include "test_helpers.hpp"

using namespace twink;
using namespace twink_test;

namespace {
Time ns(std::int64_t tick) { return Time::from_nanoseconds(tick); }
Duration dur(std::int64_t tick) { return Duration::from_nanoseconds(tick).value(); }

TypedDefinition<double> fade() {
    return TypedDefinition<double>::from(Tween<double>::create(0., 10., dur(10)).value()).value();
}

void test_player_delivery() {
    auto player = Player<TypedDefinition<double>>::create(fade()).value();
    require(player.reserve_dispatch(8).has_value(), "prepare bounded dispatch");
    unsigned calls = 0, completed = 0;
    auto persistent = player.subscribe([&](const Event&) { ++calls; }).value();
    require(player.on_complete([&](const Event&) {
        require(player.current_sample().value() == 10., "terminal sample before callback");
        ++completed;
    }).has_value(), "owned one-off completion");
    Event events[4]{};
    require(player.play({events,4}) && calls == 0, "collection without dispatch");
    require(player.advance(ns(10), {events,4, EventDelivery::Dispatch}).size() == 2 &&
            calls == 2 && completed == 1 && events[1].kind == EventKind::Completed, "dispatch matches committed Events");
    require(player.restart({events,4,EventDelivery::Dispatch}) &&
            player.advance(ns(10), {events,4,EventDelivery::Dispatch}) && calls == 5 && completed == 1,
            "persistent subscription survives restart, one-off does not");
    persistent.disconnect();
    require(!persistent.connected() && player.restart({events,4,EventDelivery::Dispatch}) &&
            calls == 5, "disconnect suppresses delivery");
    auto self = player.on_update([&] {
        require(!player.advance(ns(1),EventBuffer::dispatch_only()), "recursive standalone Advance rejected");
        require(player.cancel(EventBuffer::dispatch_only()).size() == 1, "standalone callback can cancel");
    }).value();
    std::vector<EventKind> ordered;
    auto all = player.subscribe([&](const Event& event) { ordered.push_back(event.kind); }).value();
    require(player.advance(ns(1),EventBuffer::dispatch_only()).size() == 1 &&
            player.state() == PlayerState::Cancelled &&
            ordered == std::vector<EventKind>{EventKind::Updated, EventKind::Cancelled},
            "standalone nested lifecycle appends after existing Event");
}


void test_manager_chaining() {
    using D = TypedDefinition<double>;
    Manager manager;
    require(manager.reserve_dispatch(16).has_value(), "reserve cascade budget");
    double first_value = 0, second_value = 0, third_value = 0, fourth_value = 0;
    auto first = animate(first_value).to(10.).over(dur(10)).add(manager).value();
    auto second = animate(second_value).to(20.).over(dur(10)).add(manager).value();
    auto third = animate(third_value).to(30.).over(dur(10)).add(manager).value();
    ManagedHandle<D> fourth;
    std::vector<std::string> seen;
    Subscription removed, added, fourth_subscription;
    bool reentered = false;
    ManagedEvent events[16]{}, nested[8]{};
    const ManagedEventBuffer output{events,16,EventDelivery::Dispatch};
    const ManagedEventBuffer inner{nested,8,EventDelivery::Dispatch};
    auto observer = manager.subscribe(first, [&](const Event& e) {
        if (e.kind == EventKind::Updated) {
            seen.push_back("first update");
            require(first_value == 5 && second_value == 10 && third_value == 15, "all Players and targets committed before first callback");
            require(manager.status(first).value() == PlayerState::Playing, "first still active");
            reentered = !manager.update(ns(1), inner) && !manager.reserve_dispatch(100);
            removed.disconnect();
            require(manager.release(second).has_value(), "remove other Player during dispatch");
            added = manager.subscribe(third, [&](const Event&) { seen.push_back("new third listener"); }).value();
            require(manager.cancel(first, {events + 1, 2}).error() == ErrorCode::InvalidArgument &&
                    manager.status(first).value() == PlayerState::Playing, "nested command cannot overwrite outer collection batch");
            require(manager.cancel(first, ManagedEventBuffer::dispatch_only()).size() == 1 && manager.status(first).value() == PlayerState::Cancelled,
                    "self-cancellation accepted at safe callback boundary");
            fourth = animate(fourth_value).to(40.).over(dur(10)).add(manager).value();
            fourth_subscription = manager.subscribe(fourth, [&](const Event& event) {
                seen.push_back(event.kind == EventKind::Started ? "fourth start" : "fourth update");
            }).value();
            require(manager.play(fourth, ManagedEventBuffer::dispatch_only()).size() == 1 && fourth_value == 0., "start chained Player without advancing it");
        } else if (e.kind == EventKind::Cancelled) {
            seen.push_back("first cancel");
        }
    }).value();
    removed = manager.subscribe(first, EventKind::Updated, [&] { seen.push_back("removed listener"); }).value();
    auto other = manager.subscribe(second, [&](const Event&) { seen.push_back("removed Player"); }).value();
    auto third_observer = manager.subscribe(third, [&](const Event& e) {
        if (e.kind == EventKind::Updated) seen.push_back("third update");
    }).value();
    require(manager.play(first, {events,16}) && manager.play(second, {events,16}) &&
            manager.play(third, {events,16}) && seen.empty(), "collect-only play");
    auto batch = manager.update(ns(5), output);
    require(batch.size() == 3 && reentered && first_value == 5 && second_value == 10 &&
            fourth_value == 0. && !manager.status(second) && !other.connected(), "safe callback mutations");
    require(seen == std::vector<std::string>{"first update","third update","first cancel","fourth start"},
            "committed order, suppression, subscription cutoff and appended Events");
    require(events[0].player == first.id() && events[1].player == second.id() &&
            events[2].player == third.id() && events[1].event.kind == EventKind::Updated,
            "collected Events unchanged despite removal");
    seen.clear();
    require(manager.update(ns(5), output).size() == 3 && fourth_value == 20 && third_value == 30,
            "new Player first advances next update");
    require(seen == std::vector<std::string>{"third update","new third listener","new third listener","fourth update"},
            "new listener sees next dispatch batch only");
}

void test_capacity_and_clear() {
    Manager manager;
    double value = 0, other = 0;
    auto a = animate(value).to(10.).over(dur(10)).add(manager).value();
    auto b = animate(other).to(10.).over(dur(10)).add(manager).value();
    ManagedEvent outer[8]{}, inner[8]{};
    const ManagedEventBuffer output{outer,8,EventDelivery::Dispatch};
    const ManagedEventBuffer nested{inner,8,EventDelivery::Dispatch};
    require(manager.reserve_dispatch(1).has_value(), "small queue");
    require(manager.play(a,{outer,8}) && manager.play(b,{outer,8}), "start without delivery");
    int calls = 0;
    auto token = manager.on_update(a, [&](const Event&) { ++calls; }).value();
    auto failed = manager.update(ns(5), output);
    require(!failed && failed.required_capacity() == 2 && calls == 0 && value == 0 && other == 0 &&
            manager.position(a).value().local_time == ns(0) && outer[0].event.kind == EventKind::Started,
            "aggregate dispatch capacity preflight commits nothing");
    require(manager.reserve_dispatch(2).has_value(), "exact outer batch budget");
    bool capacity_rejected = false;
    auto nested_token = manager.on_update(a, [&] {
        auto cancellation = manager.cancel(a, nested);
        capacity_rejected = !cancellation && cancellation.error() == ErrorCode::EventCapacityExceeded &&
            cancellation.required_capacity() == 3 && manager.status(a).value() == PlayerState::Playing;
    }).value();
    require(manager.update(ns(5), output).size() == 2 && capacity_rejected && calls == 1 && value == 5,
            "nested command rejects insufficient remaining cascade budget");
    nested_token.disconnect();
    require(manager.reserve_dispatch(8).has_value(), "resize between batches");
    unsigned suppressed = 0;
    auto later = manager.subscribe(b, [&](const Event&) { ++suppressed; }).value();
    auto clear = manager.subscribe(a, EventKind::Updated, [&] {
        require(value == 10 && other == 10, "clear after all terminal writes");
        require(manager.clear().has_value(), "clear from callback");
    }).value();
    require(manager.update(ns(5), output).size() == 4 && manager.size() == 0 &&
            !clear.connected() && !token.connected() && !later.connected() && suppressed == 0 &&
            outer[3].event.kind == EventKind::Completed, "clear suppresses undelivered callbacks, not collected Events");
}

void test_markers_and_finish() {
    using namespace twink::evaluation;
    TimelineBuilder builder;
    const auto id = ChannelId::compact(1);
    require(builder.add(id, ns(0), Tween<double>::create(0.,10.,dur(10)).value()).has_value() &&
            builder.add_marker(Marker::with_payload(ns(5), MarkerId::compact(7), std::string("owned"))).has_value(),
            "marked Timeline");
    auto timeline = builder.build().value();
    const auto channel = timeline.channel<double>(id).value();
    double value = 0;
    TimelineBindings bindings;
    require(bindings.add(channel, Binding<double>::reference(value)).has_value(), "bind timeline");
    Manager manager;
    require(manager.reserve_dispatch(32).has_value(), "dispatch budget");
    auto player = Player<HeterogeneousDefinition>::create(timeline.definition(),
        PlaybackPolicy{ns(0),ns(10),{}, {},0}).value();
    auto handle = manager.add(std::move(player), std::move(bindings)).value();
    timeline = {};
    std::vector<EventKind> observed;
    auto observer = manager.subscribe(handle, [&](const Event& e) {
        observed.push_back(e.kind);
        if (e.kind == EventKind::Marker)
            require(e.marker && *e.marker->payload<std::string>() == "owned", "marker payload alive in callback");
        if (e.kind == EventKind::Completed)
            require(value == 10 && e.completion == CompletionReason::Forced, "terminal value before forced callback");
    }).value();
    ManagedEvent events[16]{};
    const ManagedEventBuffer output{events,16,EventDelivery::Dispatch};
    require(manager.play(handle,output) && !manager.finish(handle,output) &&
            observed == std::vector<EventKind>{EventKind::Started}, "infinite natural end rejects without dispatch");
    observed.clear();
    auto batch = manager.finish(handle,output,FinishMode::TraverseMarkers,1);
    require(batch.size() == 4 && observed == std::vector<EventKind>{EventKind::Marker,EventKind::Repeated,
            EventKind::Marker,EventKind::Completed}, "traverse finish callback parity");
    auto retained = events[0].event;
    observed.clear();
    require(manager.restart(handle,output) && manager.finish(handle,output,FinishMode::SkipMarkers,0).size() == 1 &&
            observed == std::vector<EventKind>{EventKind::Started,EventKind::Completed}, "skip finish callback parity");
    observed.clear();
    require(manager.restart(handle,output) && manager.cancel(handle,output) &&
            observed == std::vector<EventKind>{EventKind::Started,EventKind::Cancelled}, "cancel has no Marker delivery");
    require(static_cast<bool>(manager.restart(handle,output)), "restart for removal during Marker delivery");
    auto release = manager.subscribe(handle, EventKind::Marker, [&] {
        require(manager.release(handle).has_value(), "release current publisher inside Marker callback");
    }).value();
    observed.clear();
    batch = manager.finish(handle,output,FinishMode::TraverseMarkers,1);
    require(batch.size() == 4 && observed == std::vector<EventKind>{EventKind::Marker} &&
            !release.connected() && !observer.connected() && manager.size() == 0 &&
            *events[0].event.marker->payload<std::string>() == "owned" &&
            *retained.marker->payload<std::string>() == "owned", "queued and collected marker snapshots survive release");
}

void test_nested_finish_and_retarget() {
    double first = 0., second = 0.;
    Manager manager;
    require(manager.reserve_dispatch(16).has_value(), "reserve nested finish budget");
    const auto a = animate(first).to(10.).over(dur(10)).add(manager).value();
    const auto b = animate(second).to(20.).over(dur(10)).add(manager).value();
    const auto delivery = ManagedEventBuffer::dispatch_only();
    std::vector<std::string> order;
    auto first_observer = manager.on_update(a, [&] {
        order.push_back("a update");
        require(manager.finish(b,delivery).size() == 1 && second == 20.,
                "nested finish commits terminal Binding before returning");
    }).value();
    auto second_observer = manager.subscribe(b, [&](const Event& event) {
        if (event.kind == EventKind::Updated) {
            require(event.position.local_time == ns(5) && second == 20.,
                    "prior Updated event retains its observed position after nested finish");
            order.push_back("b update");
        } else if (event.kind == EventKind::Completed) {
            require(event.completion == CompletionReason::Forced && second == 20.,
                    "forced completion after prior Events and terminal write");
            order.push_back("b complete");
        } else if (event.kind == EventKind::Started) {
            order.push_back("b restart");
        }
    }).value();
    require(manager.on_complete(b, [&] {
        order.push_back("b retarget");
        require(manager.retarget(b,0.,dur(10),delivery).size() == 1 && second == 20.,
                "one-off completion callback chains Retarget");
    }).has_value(), "register owned completion");
    ManagedEvent events[4]{};
    require(manager.play(a,{events,4}) && manager.play(b,{events,4}), "start prior batch");
    require(manager.update(ns(5),{events,4,EventDelivery::Dispatch}).size() == 2 &&
            order == std::vector<std::string>{"a update","b update","b complete","b retarget","b restart"} &&
            events[1].event.kind == EventKind::Updated && second == 20.,
            "nested finish and retarget append Events behind committed batch");
    first_observer.disconnect();
    second_observer.disconnect();
    require(manager.update(ns(10),delivery).size() == 4 && second == 0. &&
            manager.status(b).value() == PlayerState::Completed,
            "chained traversal first advances next update and one-off completion stays consumed");
}

void test_managed_selected_wrap_sides() {
    using namespace twink::evaluation;
    TimelineBuilder builder;
    const auto channel = ChannelId::compact(1);
    require(builder.add(channel, ns(0), Tween<double>::create(0., 10., dur(10)).value()).has_value() &&
            builder.add_marker(Marker(ns(0), MarkerId::compact(1))).has_value() &&
            builder.add_marker(Marker(ns(10), MarkerId::compact(2))).has_value(), "author marked repeat");
    const auto timeline = builder.build().value();
    const auto key = timeline.channel<double>(channel).value();
    double target = -1;
    int writes = 0;
    TimelineBindings bindings;
    require(bindings.add(key, Binding<double>::setter([&](double value) noexcept {
        target = value; ++writes;
    })).has_value(), "bind marked channel");
    auto player = Player<HeterogeneousDefinition>::create(timeline.definition(),
        PlaybackPolicy{ns(0), ns(10), {}, {}, 2}).value();
    Manager manager;
    auto handle = manager.add(std::move(player), bindings).value();
    require(manager.reserve_dispatch(8).has_value(), "reserve wrap dispatch");
    std::vector<EventKind> seen;
    double expected = 0;
    auto subscription = manager.subscribe(handle, [&](const Event& event) {
        require(target == expected && manager.sample(handle).value()->read(key).value() == expected,
                "bound and sampled values committed before wrap callback");
        seen.push_back(event.kind);
    }).value();
    ManagedEvent events[8]{};
    const ManagedEventBuffer output{events, 8, EventDelivery::Dispatch};
    require(manager.play(handle, output).size() == 2, "play");
    require(manager.seek(handle, ns(10), 0).size() == 0 && target == 10., "silent departing-side Seek writes only");
    seen.clear();
    const auto before_writes = writes;
    const auto sentinel = events[0];
    const auto rejected_seek = manager.seek(handle, ns(0), 1, SeekMode::Traverse, {events, 1, EventDelivery::Dispatch});
    require(!rejected_seek && rejected_seek.required_capacity() == 2 && seen.empty() &&
            writes == before_writes && target == 10. &&
            manager.position(handle).value().iteration == 0 && manager.sample(handle).value()->read(key).value() == 10. &&
            events[0].player == sentinel.player && events[0].event.kind == sentinel.event.kind &&
            events[0].event.coordinate == sentinel.event.coordinate, "managed wrap Seek rejects atomically");
    expected = 0.;
    require(manager.seek(handle, ns(0), 1, SeekMode::Traverse, output).size() == 2 &&
            seen == std::vector<EventKind>{EventKind::Repeated, EventKind::Marker} &&
            events[1].event.marker->id() == MarkerId::compact(1), "managed wrap Seek commits then dispatches");
    seen.clear();
    require(!manager.finish(handle, output, FinishMode::TraverseMarkers, 0) &&
            target == 0. && seen.empty() && manager.status(handle).value() == PlayerState::Playing,
            "managed Finish behind coincident side rejected");
    require(manager.seek(handle, ns(10), 0).size() == 0 && target == 10., "restore departing side");
    const auto before_advance = writes;
    const auto rejected_advance = manager.update(ns(1), {events, 2, EventDelivery::Dispatch});
    require(!rejected_advance && rejected_advance.required_capacity() == 3 && target == 10. &&
            writes == before_advance && seen.empty() && manager.position(handle).value().iteration == 0,
            "managed wrap Advance rejects before write or dispatch");
    expected = 1.;
    require(manager.update(ns(1), output).size() == 3 &&
            seen == std::vector<EventKind>{EventKind::Repeated, EventKind::Marker, EventKind::Updated} &&
            events[0].event.coordinate.whole == ns(10) && events[1].event.marker->id() == MarkerId::compact(1),
            "managed Advance retries full ordered wrap batch");
    seen.clear();
    require(manager.seek(handle, ns(10), 0).size() == 0 && target == 10., "restore departing side before Finish");
    const auto before_finish = writes;
    const auto rejected_finish = manager.finish(handle, {events, 3, EventDelivery::Dispatch}, FinishMode::TraverseMarkers, 1);
    require(!rejected_finish && rejected_finish.required_capacity() == 4 && writes == before_finish &&
            seen.empty() && manager.position(handle).value().iteration == 0 &&
            manager.status(handle).value() == PlayerState::Playing, "managed Finish capacity rollback");
    expected = 10.;
    require(manager.finish(handle, output, FinishMode::TraverseMarkers, 1).size() == 4 &&
            seen == std::vector<EventKind>{EventKind::Repeated, EventKind::Marker, EventKind::Marker, EventKind::Completed} &&
            events[1].event.marker->id() == MarkerId::compact(1) &&
            events[2].event.marker->id() == MarkerId::compact(2) &&
            manager.status(handle).value() == PlayerState::Completed,
            "managed Finish delivers both arriving and terminal Markers");
}

void test_subscription_lifetime_and_moves() {
    Subscription expired, transferred;
    std::weak_ptr<int> weak;
    int hits = 0;
    {
        auto player = Player<TypedDefinition<double>>::create(fade()).value();
        auto shared = std::make_shared<int>(4);
        weak = shared;
        expired = player.subscribe([shared](const Event&) {}).value();
        shared.reset();
        require(expired.connected() && !weak.expired(), "publisher owns callback");
    }
    require(!expired.connected() && weak.expired(), "token outlives Player without owning callable");
    expired.disconnect();
    double target = 0;
    {
        Manager manager;
        auto player = Player<TypedDefinition<double>>::create(fade()).value();
        transferred = player.on_update([&] { ++hits; }).value();
        auto handle = manager.add(std::move(player), Binding<double>::reference(target)).value();
        require(manager.reserve_dispatch(8).has_value(), "prepare managed dispatch");
        Manager moved(std::move(manager));
        ManagedEvent events[8]{};
        const ManagedEventBuffer output{events,8,EventDelivery::Dispatch};
        require(moved.play(handle,output) && moved.update(ns(5),output) && hits == 1 && transferred.connected(),
                "subscription follows Player registration and Manager move");
        require(moved.retarget(handle,20.,dur(10),output) && moved.update(ns(5),output) &&
                hits == 2 && target == 12.5, "persistent subscription survives Retarget");
        {
            auto scoped = moved.subscribe(handle, [](const Event&) {}).value();
            require(scoped.connected(), "scoped subscription");
        }
    }
    require(!transferred.connected(), "token outlives Manager");
}
}

int main() {
    test_player_delivery();
    test_manager_chaining();
    test_capacity_and_clear();
    test_markers_and_finish();
    test_nested_finish_and_retarget();
    test_managed_selected_wrap_sides();
    test_subscription_lifetime_and_moves();
}
