// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#include <twink/evaluation.hpp>

#include <array>
#include <atomic>
#include <cstdlib>
#include <cstdint>
#include <memory>
#include <limits>
#include <new>
#if defined(TWINK_TEST_CONCURRENT_SAMPLING)
#include <thread>
#endif

#include "test_helpers.hpp"

namespace {
std::atomic_size_t allocations{0};

void* allocate(std::size_t size) noexcept {
    allocations.fetch_add(1, std::memory_order_relaxed);
    return std::malloc(size == 0 ? 1 : size);
}

// Count aligned allocations too, using a portable malloc-backed allocator.
void* allocate_aligned(std::size_t size, std::size_t alignment) noexcept {
    allocations.fetch_add(1, std::memory_order_relaxed);
    if (alignment < alignof(void*)) {
        alignment = alignof(void*);
    }
    size = size == 0 ? 1 : size;
    if (size > std::numeric_limits<std::size_t>::max() - (alignment - 1) - sizeof(void*)) {
        return nullptr;
    }
    auto* base = std::malloc(size + alignment - 1 + sizeof(void*));
    if (!base) {
        return nullptr;
    }
    void* result = static_cast<unsigned char*>(base) + sizeof(void*);
    std::size_t space = size + alignment - 1;
    result = std::align(alignment, size, result, space);
    // Header storage is aligned for a pointer and explicitly constructed.
    ::new (static_cast<unsigned char*>(result) - sizeof(void*)) void*(base);
    return result;
}

void free_aligned(void* ptr) noexcept {
    if (ptr) {
        auto* header = static_cast<unsigned char*>(ptr) - sizeof(void*);
        std::free(*std::launder(reinterpret_cast<void**>(header)));
    }
}

void* or_abort(void* ptr) {
    if (!ptr) {
        std::abort();
    }
    return ptr;
}
}

void* operator new(std::size_t size) { return or_abort(allocate(size)); }
void* operator new[](std::size_t size) { return ::operator new(size); }
void* operator new(std::size_t size, const std::nothrow_t&) noexcept { return allocate(size); }
void* operator new[](std::size_t size, const std::nothrow_t&) noexcept { return allocate(size); }
void operator delete(void* ptr) noexcept { std::free(ptr); }
void operator delete[](void* ptr) noexcept { std::free(ptr); }
void operator delete(void* ptr, std::size_t) noexcept { std::free(ptr); }
void operator delete[](void* ptr, std::size_t) noexcept { std::free(ptr); }
void operator delete(void* ptr, const std::nothrow_t&) noexcept { std::free(ptr); }
void operator delete[](void* ptr, const std::nothrow_t&) noexcept { std::free(ptr); }

void* operator new(std::size_t size, std::align_val_t align) {
    return or_abort(allocate_aligned(size, static_cast<std::size_t>(align)));
}
void* operator new[](std::size_t size, std::align_val_t align) { return ::operator new(size, align); }
void* operator new(std::size_t size, std::align_val_t align, const std::nothrow_t&) noexcept {
    return allocate_aligned(size, static_cast<std::size_t>(align));
}
void* operator new[](std::size_t size, std::align_val_t align, const std::nothrow_t& tag) noexcept {
    return ::operator new(size, align, tag);
}
void operator delete(void* ptr, std::align_val_t) noexcept { free_aligned(ptr); }
void operator delete[](void* ptr, std::align_val_t) noexcept { free_aligned(ptr); }
void operator delete(void* ptr, std::size_t, std::align_val_t) noexcept { free_aligned(ptr); }
void operator delete[](void* ptr, std::size_t, std::align_val_t) noexcept { free_aligned(ptr); }
void operator delete(void* ptr, std::align_val_t, const std::nothrow_t&) noexcept { free_aligned(ptr); }
void operator delete[](void* ptr, std::align_val_t, const std::nothrow_t&) noexcept { free_aligned(ptr); }

namespace {
using namespace twink;
using twink_test::require;
constexpr Time ns(std::int64_t n) { return Time::from_nanoseconds(n); }
Duration dur(std::int64_t n) { return Duration::from_nanoseconds(n).value(); }

void transparent_and_scoped_groups() {
    const auto id = ChannelId::named("blend");
    TimelineBuilder group;
    require(group.add(id, ns(0), Tween<double>::create(0, 0, dur(10)).value()).has_value(), "first leaf");
    require(group.add(id, ns(0), Tween<double>::create(10, 10, dur(10)).value()).has_value(), "second leaf");
    TimelineBuilder root;
    require(root.add_group(ns(0), group).has_value(), "transparent group");
    require(root.add(id, ns(0), Tween<double>::create(20, 20, dur(10)).value()).has_value(), "sibling");
    require(!root.build(), "transparent potential overlap rejected without policy");
    require(root.set_blend(id, BlendPolicy<double>::weighted()).has_value(), "weighted parent");
    auto timeline = root.build().value();
    auto handle = timeline.channel<double>(id).value();
    require(timeline.sample_channel(handle, ns(5)).value() == 10, "transparent leaves share reduction");
    require(group.set_blend(id, BlendPolicy<double>::weighted()).has_value(), "scoped group reduction");
    TimelineBuilder scoped;
    require(scoped.add_group(ns(0), group).has_value() &&
            scoped.add(id, ns(0), Tween<double>::create(20, 20, dur(10)).value()).has_value() &&
            scoped.set_blend(id, BlendPolicy<double>::weighted()).has_value(), "scoped root");
    auto reduced = scoped.build().value();
    auto reduced_h = reduced.channel<double>(id).value();
    auto reduced_buffer = EvaluationBuffer::create(reduced.output_layout()).value();
    const auto count = allocations.load(std::memory_order_relaxed);
    for (int i = 0; i < 100; ++i) {
        const auto at = ns((i * 7) % 11);
        const auto sample = reduced.sample_channel(reduced_h, at);
        require(sample.is_present() && sample.value() == 12.5 &&
                reduced.evaluate(at, reduced_buffer).has_value(), "explicit scoped group counts once");
        auto bulk = reduced_buffer.read(reduced_h);
        require(bulk.is_present() && bulk.value() == 12.5, "nested bulk reduction agrees");
    }
    require(allocations.load(std::memory_order_relaxed) == count, "nested blend sampling allocates no memory");
}

void composition_and_boundaries() {
    const auto x = ChannelId::named("x");
    const auto y = ChannelId::named("y");
    const auto z = ChannelId::named("z");
    auto leaf = [&](const ChannelId& id, double v, std::int64_t span,
                    SegmentExtrapolation post = SegmentExtrapolation::Hold) {
        TimelineBuilder draft;
        require(draft.add(id, ns(0), Tween<double>::create(v, v, dur(span)).value(), post).has_value(), "leaf");
        return draft;
    };
    KeyframeTrackBuilder<double> keyframes;
    keyframes.keys() = {{ns(0), 0.0}, {ns(10), 10.0}};
    TimelineBuilder keys;
    require(keys.add(x, ns(0), keyframes.build().value()).has_value(), "nested keyframes");
    keys.set_duration(dur(15));
    TimelineBuilder procedural;
    require(procedural.add(x, ns(0), make_procedural<double>(dur(10), [](Time t) noexcept {
        return 20.0 + double(t.nanoseconds());
    }).value()).has_value(), "nested procedural definition");
    auto sequence = TimelineBuilder::sequence({keys, procedural}).value();
    auto stagger = TimelineBuilder::stagger(dur(4), {leaf(y, 3, 2), leaf(z, 9, 2)}).value();
    auto group = TimelineBuilder::parallel({sequence, stagger}).value();
    require(group.resolved_duration().value() == dur(25), "nested group natural extent");
    group.set_duration(dur(30));
    TimelineBuilder root;
    require(root.add_group(ns(5), group).has_value(), "explicit placement of nested group");
    auto timeline = root.build().value();
    auto hx = timeline.channel<double>(x).value();
    auto hy = timeline.channel<double>(y).value();
    auto hz = timeline.channel<double>(z).value();
    require(timeline.duration() == dur(35) && timeline.authored()->groups()[0].offset == ns(5) &&
            timeline.authored()->groups()[0].authored->composition_kind() == CompositionKind::Parallel &&
            timeline.authored()->groups()[0].authored->authored_duration() == dur(30) &&
            timeline.authored()->groups()[0].authored->groups()[0].authored->composition_kind() == CompositionKind::Sequence &&
            timeline.authored()->groups()[0].authored->groups()[1].authored->groups()[1].offset == ns(4),
            "authored hierarchy, group kinds, resolved offsets and declared duration retained");
    require(timeline.sample_channel(hx, ns(24)).value() == 24 &&
            timeline.sample_channel(hx, ns(8)).value() == 3 &&
            timeline.sample_channel(hx, ns(19)).value() == 10 &&
            timeline.sample_channel(hx, ns(20)).value() == 20 &&
            timeline.sample_channel(hx, ns(37)).value() == 30,
            "nested arbitrary-time keyframes, procedural, declared gap and holds");
    require(timeline.sample_channel(hy, ns(5)).value() == 3 &&
            timeline.sample_channel(hz, ns(8)).is_absent() &&
            timeline.sample_channel(hz, ns(9)).value() == 9, "stagger uses start spacing");
    group.set_duration(dur(24));
    require(!group.build() && !root.add_group(ns(0), group), "short group duration rejected");
    require(!root.add_group(Time::max(), keys), "group placement overflow rejected");
    require(!TimelineBuilder::stagger(Duration::max(), {leaf(x, 1, 0), leaf(y, 2, 0), leaf(z, 3, 0)}),
            "stagger offset overflow rejected");
    require(!TimelineBuilder::sequence({leaf(x, 1, Time::max().nanoseconds()), leaf(y, 2, 1)}),
            "sequence extent overflow rejected");
    TimelineBuilder wrong;
    require(wrong.declare_channel<int>(x).has_value() && !wrong.add_group(ns(0), keys) &&
            wrong.channel_count() == 1 && wrong.groups().empty(), "group type mismatch transactional");

    const auto a = leaf(x, 1, 5);
    const auto b = leaf(x, 2, 0);
    const auto c = leaf(x, 3, 0);
    const auto d = leaf(x, 4, 5);
    auto ordered = TimelineBuilder::sequence({a, b, c, d}).value().build().value();
    const auto ho = ordered.channel<double>(x).value();
    require(ordered.sample_channel(ho, ns(4)).value() == 1 &&
            ordered.sample_channel(ho, ns(5)).value() == 4 &&
            ordered.sample_channel(ho, ns(6)).value() == 4, "ordered instants hand off to later nonzero segment");
    auto terminal = TimelineBuilder::sequence({a, b, c}).value().build().value();
    const auto ht = terminal.channel<double>(x).value();
    require(terminal.sample_channel(ht, ns(5)).value() == 3 &&
            terminal.sample_channel(ht, ns(6)).value() == 3, "last ordered terminal instant wins and holds");
    auto simultaneous = TimelineBuilder::parallel({b, c}).value();
    require(!simultaneous.build(), "unordered simultaneous instants rejected");
    require(simultaneous.set_blend(x, BlendPolicy<double>::priority()).has_value(), "resolve simultaneous instants");
    auto resolved = simultaneous.build().value();
    require(resolved.sample_channel(resolved.channel<double>(x).value(), ns(0)).value() == 3, "priority ties favor later authored");

    TimelineBuilder repeat;
    keyframes.set_extrapolation(KeyframeExtrapolation::Hold, KeyframeExtrapolation::Repeat);
    require(repeat.add(x, ns(0), keyframes.build().value(), SegmentExtrapolation::Definition).has_value(), "delegate extrapolation");
    repeat.set_duration(dur(15));
    TimelineBuilder held;
    require(held.add_group(ns(2), repeat, SegmentExtrapolation::Hold).has_value(), "explicit parent hold");
    auto held_t = held.build().value();
    auto hh = held_t.channel<double>(x).value();
    require(held_t.sample_channel(hh, ns(14)).value() == 2 &&
            held_t.sample_channel(hh, ns(25)).value() == 5, "parent holds extrapolated value at group terminal");
    TimelineBuilder absent;
    require(absent.add_group(ns(2), repeat, SegmentExtrapolation::NoContribution).has_value(), "parent absence");
    auto absent_t = absent.build().value();
    auto ha = absent_t.channel<double>(x).value();
    require(absent_t.sample_channel(ha, ns(17)).value() == 5 &&
            absent_t.sample_channel(ha, ns(18)).is_absent(), "inclusive parent boundary then absence");
    TimelineBuilder outer;
    require(outer.add_group(ns(0), absent, SegmentExtrapolation::Hold).has_value(), "outer hold over inner absence");
    auto outer_t = outer.build().value();
    auto frozen = outer_t.sample_channel(outer_t.channel<double>(x).value(), ns(99));
    require(frozen.is_present() && frozen.value() == 5,
            "outer clamp is applied before inner absence gate");

    TimelineBuilder overlap;
    require(overlap.add(x, ns(0), Tween<double>::create(2, 2, dur(10)).value()).has_value() &&
            overlap.add(x, ns(5), Tween<double>::create(8, 8, dur(5)).value()).has_value(), "transparent terminal overlap");
    TimelineBuilder frozen_blend;
    require(frozen_blend.add_group(ns(0), overlap, SegmentExtrapolation::Hold).has_value() &&
            frozen_blend.set_blend(x, BlendPolicy<double>::weighted()).has_value(), "explicit transparent group hold with parent blend");
    auto frozen_t = frozen_blend.build().value();
    auto frozen_h = frozen_t.channel<double>(x).value();
    auto terminal_sample = frozen_t.sample_channel(frozen_h, ns(10));
    auto frozen_sample = frozen_t.sample_channel(frozen_h, ns(11));
    require(terminal_sample.is_present() && terminal_sample.value() == 5 &&
            frozen_sample.is_present() && frozen_sample.value() == 5,
            "explicit transparent hold preserves terminal leaf contributors without creating a blend scope");

    auto no_hold = leaf(x, 7, 2, SegmentExtrapolation::NoContribution);
    TimelineBuilder transparent;
    require(transparent.add_group(ns(0), no_hold).has_value(), "default transparent group");
    auto t = transparent.build().value();
    require(t.sample_channel(t.channel<double>(x).value(), ns(3)).is_absent(), "transparent group introduces no implicit hold");
    require(no_hold.set_blend(x, BlendPolicy<double>::priority()).has_value(), "scoped group");
    TimelineBuilder scoped;
    require(scoped.add_group(ns(0), no_hold).has_value(), "default scoped group");
    auto sc = scoped.build().value();
    require(sc.sample_channel(sc.channel<double>(x).value(), ns(3)).value() == 7, "scoped group holds terminal result");
}

struct alignas(64) BlendValue {
    int value;
    explicit BlendValue(int v) noexcept : value(v) {}
    BlendValue(const BlendValue&) = default;
    BlendValue(BlendValue&&) = default;
    BlendValue& operator=(const BlendValue&) = delete;
};

void blend_policies_and_allocations() {
    using Vec = std::array<double, 2>;
    const auto scalar = ChannelId::compact(1);
    const auto vector = ChannelId::compact(2);
    const auto custom = ChannelId::compact(3);
    const auto priority = ChannelId::compact(4);
    const auto zero = ChannelId::compact(5);
    const auto empty = ChannelId::compact(6);
    TimelineBuilder draft;
    const auto one = Tween<double>::create(2, 2, dur(10)).value();
    const auto two = Tween<double>::create(8, 8, dur(10)).value();
    require(draft.add(scalar, ns(0), one, SegmentExtrapolation::Hold, {0, 1}).has_value() &&
            draft.add(scalar, ns(0), two, SegmentExtrapolation::Hold, {0, 3}).has_value() &&
            draft.set_blend(scalar, BlendPolicy<double>::weighted()).has_value(), "scalar weighted blend");
    require(draft.add(vector, ns(0), Tween<Vec>::create({1, 2}, {1, 2}, dur(10)).value()).has_value() &&
            draft.add(vector, ns(0), Tween<Vec>::create({3, 4}, {3, 4}, dur(10)).value()).has_value() &&
            draft.set_blend(vector, BlendPolicy<Vec>::additive()).has_value(), "array additive blend");
    auto combine = [](const BlendValue& a, const BlendValue& b) noexcept {
        return Result<BlendValue>::ok(BlendValue(a.value * 10 + b.value));
    };
    auto identity = []() noexcept { return BlendValue(9); };
    auto custom_policy = BlendPolicy<BlendValue>::additive(combine, identity);
    require(draft.add(custom, ns(0), make_procedural<BlendValue>(dur(10), [](Time) noexcept { return BlendValue(1); }).value()).has_value() &&
            draft.add(custom, ns(0), make_procedural<BlendValue>(dur(10), [](Time) noexcept { return BlendValue(2); }).value()).has_value() &&
            draft.set_blend(custom, custom_policy).has_value() && draft.set_blend(empty, custom_policy).has_value(),
            "nondefault identity and nonassignable values");
    require(draft.add(priority, ns(0), one, SegmentExtrapolation::Hold, {3, 1}).has_value() &&
            draft.add(priority, ns(0), two, SegmentExtrapolation::Hold, {3, 1}).has_value() &&
            draft.add(priority, ns(0), make_procedural<double>(dur(10), [](Time) noexcept { return Sample<double>::absent(); }).value(),
                      SegmentExtrapolation::Hold, {4, 1}).has_value() &&
            draft.set_blend(priority, BlendPolicy<double>::priority()).has_value(), "priority absence and authored tie");
    require(draft.add(zero, ns(0), one, SegmentExtrapolation::Hold, {0, 0}).has_value() &&
            draft.set_blend(zero, BlendPolicy<double>::weighted()).has_value(), "zero total");
    require(!draft.add(scalar, ns(0), two, SegmentExtrapolation::Hold, {0, -1}) &&
            !draft.add(scalar, ns(0), two, SegmentExtrapolation::Hold, {0, std::numeric_limits<double>::infinity()}) &&
            !draft.add(scalar, ns(0), two, SegmentExtrapolation::Hold, {0, std::numeric_limits<double>::quiet_NaN()}) &&
            !draft.set_blend(custom, BlendPolicy<BlendValue>::weighted()), "invalid weights and unsupported value operations");
    auto timeline = draft.build().value();
    auto hs = timeline.channel<double>(scalar).value();
    auto hv = timeline.channel<Vec>(vector).value();
    auto hc = timeline.channel<BlendValue>(custom).value();
    auto hp = timeline.channel<double>(priority).value();
    auto hz = timeline.channel<double>(zero).value();
    auto he = timeline.channel<BlendValue>(empty).value();
    auto buffer = EvaluationBuffer::create(timeline.output_layout()).value();
    auto before = allocations.load(std::memory_order_relaxed);
    for (int i = 0; i < 100; ++i) {
        auto time = ns((i * 7) % 11);
        const auto sample = timeline.sample_channel(hs, time);
        require(sample.is_present() && sample.value() == 6.5 &&
                timeline.evaluate(time, buffer).has_value(), "typed and bulk reductions");
        const auto scalar_sample = buffer.read(hs);
        const auto vector_sample = buffer.read(hv);
        const auto custom_sample = buffer.read(hc);
        const auto priority_sample = buffer.read(hp);
        require(scalar_sample.is_present() && scalar_sample.value() == 6.5 &&
                vector_sample.is_present() && vector_sample.value() == Vec{4, 6} &&
                custom_sample.is_present() && custom_sample.value().value == 912 &&
                reinterpret_cast<std::uintptr_t>(custom_sample.ptr()) % alignof(BlendValue) == 0 &&
                priority_sample.is_present() && priority_sample.value() == 8 &&
                buffer.read(hz).is_absent() && buffer.read(he).is_absent(), "typed bulk reductions");
    }
    require(allocations.load(std::memory_order_relaxed) == before, "blending requires no per-sample heap allocation");
    TimelineBuilder no_identity;
    require(no_identity.add(custom, ns(1), make_procedural<BlendValue>(dur(2), [](Time) noexcept { return BlendValue(3); }).value()).has_value() &&
            no_identity.add(custom, ns(0), make_procedural<BlendValue>(dur(2), [](Time) noexcept { return BlendValue(4); }).value()).has_value() &&
            no_identity.set_blend(custom, BlendPolicy<BlendValue>::additive(combine)).has_value(), "custom first contributor seed");
    auto noid = no_identity.build().value();
    auto authored_order = noid.sample_channel(noid.channel<BlendValue>(custom).value(), ns(1));
    require(authored_order.is_present() && authored_order.value().value == 34,
            "no implicit default identity; order follows authoring, not offsets");

    TimelineBuilder active;
    require(active.add(scalar, ns(0), one).has_value() &&
            active.add(scalar, ns(4), make_procedural<double>(dur(2), [](Time) noexcept { return Sample<double>::absent(); }).value()).has_value() &&
            active.set_blend(scalar, BlendPolicy<double>::weighted()).has_value(), "conditional active overlap");
    auto act = active.build().value();
    auto h = act.channel<double>(scalar).value();
    require(act.sample_channel(h, ns(5)).value() == 2 && act.sample_channel(h, ns(10)).value() == 2 &&
            act.sample_channel(h, ns(11)).is_absent(), "active present writer contributes but superseded old hold never returns");
}

void marker_queries() {
    const auto m0 = MarkerId::compact(0);
    const auto m1 = MarkerId::compact(1);
    const auto m2 = MarkerId::compact(2);
    const auto m3 = MarkerId::compact(3);
    TimelineBuilder inner;
    require(inner.add_marker(Marker::with_payload(ns(0), m1, std::string("payload"))).has_value() &&
            inner.add_marker(Marker(ns(4), m3)).has_value(), "nested Markers");
    inner.set_duration(dur(4));
    TimelineBuilder root;
    require(root.add_marker(Marker(ns(0), m0)).has_value() &&
            root.add_group(ns(2), inner).has_value() &&
            root.add_marker(Marker(ns(2), m2)).has_value(), "authored marker/group interleave");
    require(!root.add_marker(Marker(ns(-1), m0)) && !root.add_group(Time::max(), inner), "invalid marker and group time");
    root.set_duration(dur(5));
    require(!root.build(), "marker extent cannot be truncated");
    root.set_duration(std::nullopt);
    auto t = root.build().value();
    const auto& track = t.definition().marker_track();
    require(t.duration() == dur(6) && track.markers().size() == 4 &&
            track.markers()[1].time() == ns(2) && track.markers()[1].id() == m1 &&
            track.markers()[2].id() == m2 && track.markers()[3].time() == ns(6) &&
            *track.markers()[1].payload<std::string>() == "payload" && !track.markers()[1].payload<int>(),
            "composed marker order, time, extent and typed payload");
    MarkerCrossings zero(0), one(1), all(4);
    require(track.crossings(ns(0), ns(0), zero).has_value() && zero.valid() && zero.size() == 0, "stationary traversal empty");
    require(track.at(ns(0), one).has_value() && one.at(0)->id() == m0, "activation includes initial marker");
    require(track.crossings(ns(0), ns(2), one).error() == ErrorCode::EventCapacityExceeded &&
            !one.valid() && one.size() == 0 && !one.at(0) && one.required_capacity() == 2, "insufficient capacity invalidates prior result");
    require(track.at(ns(0), zero).error() == ErrorCode::EventCapacityExceeded && !zero.valid(), "zero capacity fails atomically");
    require(track.crossings(ns(0), ns(6), all).has_value() && all.size() == 3 &&
            all.at(0)->id() == m1 && all.at(1)->id() == m2 && all.at(2)->id() == m3, "forward excludes departure, includes terminal");
    require(track.crossings(ns(6), ns(0), all).has_value() && all.size() == 3 &&
            all.at(0)->id() == m1 && all.at(1)->id() == m2 && all.at(2)->id() == m0, "reverse preserves equal-time authored order");
    require(track.crossings(Time::max(), Time::min(), all).has_value() && all.size() == 4 &&
            all.at(0)->id() == m3 && all.at(1)->id() == m1 && all.at(2)->id() == m2 && all.at(3)->id() == m0,
            "reverse from signed extremes");
    const auto before = allocations.load(std::memory_order_relaxed);
    for (int i = 0; i < 100; ++i)
        require(track.crossings(ns(6), ns(0), all).has_value() && all.size() == 3, "reusable marker query");
    evaluation::MarkerCrossing repeated[12]{};
    const evaluation::PlaybackPolicy policy{ns(0), ns(6), {}, {}, 3};
    for (int i = 0; i < 100; ++i) {
        const auto batch = evaluation::playback_crossings(track, policy, {{ns(0), 0}, {ns(18), 0},
            evaluation::Direction::Forward, true}, {repeated, 12});
        require(batch && batch.size() == 12, "reusable repeated Marker query");
    }
    require(allocations.load(std::memory_order_relaxed) == before, "local and repeated Marker queries allocate no memory");
    t = {};
    root = {};
    inner = {};
    require(all.at(0)->id() == m1 && *all.at(0)->payload<std::string>() == "payload", "crossing results retain payload ownership");
    auto moved = std::move(all);
    require(!all.valid() && !all.at(0) && moved.valid() && moved.at(0)->id() == m1, "crossing buffer move transfers ownership");
}

void placement_and_inspection() {
    TimelineBuilder builder;
    const auto id = ChannelId::named("gain");
    require(builder.add(id, ns(10), Tween<double>::create(0, 10, dur(10)).value()).has_value(),
            "place Tween at explicit offset");
    builder.set_duration(dur(40));
    auto timeline = builder.build().value();
    auto handle = timeline.channel<double>(id).value();
    require(timeline.duration() == dur(40) && timeline.channels().size() == 1 &&
            timeline.children().size() == 1 && timeline.children()[0].offset == ns(10) &&
            timeline.children()[0].duration == dur(10), "inspect authored placement and extent");
    require(timeline.sample_channel(handle, ns(9)).is_absent(), "no contribution before activation");
    require(timeline.sample_channel(handle, ns(15)).value() == 5, "sample at translated time");
    require(timeline.sample_channel(handle, ns(35)).value() == 10 &&
            timeline.sample_channel(handle, ns(99)).value() == 10,
            "terminal value holds through extended authored duration and beyond");
    require(timeline.definition().sample_channel(handle, ns(15)).value() == 5,
            "shared heterogeneous definition uses identical handles and schedule");
    auto buffer = EvaluationBuffer::create(timeline.output_layout()).value();
    require(timeline.evaluate(ns(15), buffer).has_value() && buffer.read(handle).value() == 5,
            "evaluate into shared buffer");
    require(timeline.evaluate(ns(0), buffer).has_value() && buffer.read(handle).is_absent(),
            "out-of-order evaluation clears old presence");
}
void boundaries_and_validation() {
    const auto id = ChannelId::compact(7);
    const auto tween = Tween<double>::create(0, 10, dur(10)).value();
    const auto next = Tween<double>::create(100, 200, dur(10)).value();
    const auto instant = Tween<double>::create(300, 400, dur(0)).value();
    TimelineBuilder builder;
    require(builder.add(id, ns(20), next).has_value(), "author out of time order");
    require(builder.add(id, ns(0), tween).has_value(), "author earlier segment");
    require(builder.add(id, ns(30), instant, SegmentExtrapolation::NoContribution).has_value(),
            "instant after active segment with no terminal hold");
    builder.set_duration(dur(50));
    const auto timeline = builder.build().value();
    const auto h = timeline.channel<double>(id).value();
    require(timeline.authored_duration() == dur(50) && timeline.duration() == dur(50),
            "explicit duration extends schedule");
    require(timeline.children()[0].offset == ns(20) && timeline.children()[1].offset == ns(0),
            "inspection preserves authored order rather than schedule order");
    require(timeline.sample_channel(h, ns(10)).value() == 10 &&
            timeline.sample_channel(h, ns(19)).value() == 10, "gap holds previous terminal value");
    require(timeline.sample_channel(h, ns(20)).value() == 100, "later activation supersedes hold");
    require(timeline.sample_channel(h, ns(29)).value() == 190, "active value before handoff");
    require(timeline.sample_channel(h, ns(30)).value() == 400, "terminal instant wins exact boundary");
    require(timeline.sample_channel(h, ns(31)).is_absent() &&
            timeline.sample_channel(h, ns(50)).is_absent(), "instant no-contribution clears hold");

    builder.set_duration(dur(29));
    require(!builder.build(), "duration cannot truncate children");
    builder.set_duration(std::nullopt);
    require(builder.build().value().duration() == dur(30), "default extent includes instant");
    require(timeline.duration() == dur(50), "prior immutable snapshot unchanged");

    TimelineBuilder adjacent;
    require(adjacent.add(id, ns(0), tween).has_value(), "first adjacent segment");
    require(adjacent.add(id, ns(10), next, SegmentExtrapolation::NoContribution).has_value(), "second adjacent segment");
    auto built = adjacent.build().value();
    auto a = built.channel<double>(id).value();
    require(built.sample_channel(a, ns(10)).value() == 100, "later nonzero segment wins shared boundary");
    require(built.sample_channel(a, ns(20)).value() == 200 &&
            built.sample_channel(a, ns(21)).is_absent(), "no contribution only after inclusive terminal timestamp");

    auto rejects_overlap = [&](Time start, bool zero) {
        auto draft = adjacent;
        require(draft.add(id, start, zero ? instant : next).has_value(), "author ambiguous child");
        require(!draft.build(), "ambiguous potential writers rejected at preparation");
    };
    rejects_overlap(ns(5), false);
    rejects_overlap(ns(5), true);
    rejects_overlap(ns(10), true);
    require(adjacent.add(id, ns(20), instant).has_value() && adjacent.add(id, ns(20), instant).has_value(),
            "author simultaneous instants");
    require(!adjacent.build(), "reject ambiguous simultaneous instantaneous writers");

    TimelineBuilder invalid;
    require(invalid.add(id, ns(-1), tween).error() == ErrorCode::InvalidArgument, "negative offset rejected");
    require(invalid.add(id, Time::max(), tween).error() == ErrorCode::TimeOverflow, "child end overflow rejected");
    require(invalid.add(id, ns(0), tween, static_cast<SegmentExtrapolation>(99)).error() ==
            ErrorCode::UnsupportedPolicy, "invalid segment policy rejected");
    require(invalid.add(id, ns(0), TypedDefinition<double>{}).error() == ErrorCode::InvalidDefinition,
            "empty typed definition rejected");
    require(invalid.build().value().children().empty() && invalid.build().value().channels().empty(),
            "failed adds do not create children or channels");
    require(invalid.add(id, Time::max(), instant).has_value(), "representable last instant");
    const auto last = invalid.build().value();
    require(last.duration().as_time() == Time::max() &&
            last.sample_channel(last.channel<double>(id).value(), Time::max()).value() == 400,
            "maximum time can be sampled without overflow");
}

void absence_supersedes_and_potential_overlap() {
    const auto id = ChannelId::named("conditional");
    TimelineBuilder builder;
    require(builder.add(id, ns(0), Tween<int, DiscreteInterpolation>::create(1, 2, dur(5)).value()).has_value(),
            "first writer");
    int invocations = 0;
    const auto conditional = make_procedural<int>(dur(10), [&](Time t) noexcept {
        ++invocations;
        return t == ns(3) ? Sample<int>::present(9) : Sample<int>::absent();
    }).value();
    require(builder.add(id, ns(10), conditional).has_value(), "place conditional writer");
    auto timeline = builder.build().value();
    require(invocations == 0, "preparation does not invoke user sampler");
    auto h = timeline.channel<int>(id).value();
    require(timeline.sample_channel(h, ns(9)).value() == 2, "hold before new writer activates");
    require(timeline.sample_channel(h, ns(10)).is_absent(), "absent activation supersedes old hold");
    require(timeline.sample_channel(h, ns(13)).value() == 9, "later procedural present");
    require(timeline.sample_channel(h, ns(20)).is_absent() &&
            timeline.sample_channel(h, ns(40)).is_absent(), "absent terminal creates no hold");
    const auto before = invocations;
    require(builder.add(id, ns(12), conditional).has_value() && !builder.build(),
            "reject potential overlap even when samplers might be absent");
    require(invocations == before, "overlap rejection uses declared intervals only");
}

enum class State { Idle, Done };

struct alignas(64) CustomValue {
    static int live;
    int number;
    explicit CustomValue(int n) noexcept : number(n) { ++live; }
    CustomValue(const CustomValue& other) noexcept : number(other.number) { ++live; }
    CustomValue(CustomValue&& other) noexcept : number(other.number) { ++live; }
    ~CustomValue() noexcept { --live; }
};
int CustomValue::live = 0;

void mixed_channels_and_transactional_buffer() {
    const auto scalar = ChannelId::named("1");
    const auto discrete = ChannelId::compact(1);
    const auto custom = ChannelId::named("custom");
    const auto empty = ChannelId::named("empty");
    const auto fault = ChannelId::named("fault");
    TimelineBuilder builder;
    KeyframeTrackBuilder<double> track;
    track.keys() = {{ns(0), 0.0}, {ns(10), 10.0}};
    require(builder.add(scalar, ns(0), track.build().value()).has_value(), "place Keyframe Track");
    require(builder.add(discrete, ns(0), Tween<State, DiscreteInterpolation>::create(
        State::Idle, State::Done, dur(10)).value()).has_value(), "place discrete Tween");
    int calls = 0;
    require(builder.add(custom, ns(0), make_procedural<CustomValue>(dur(10), [&](Time t) noexcept {
        ++calls;
        return t < ns(5) ? Sample<CustomValue>::present(CustomValue(7)) : Sample<CustomValue>::absent();
    }).value()).has_value(), "place nontrivial aligned value");
    require(builder.declare_channel<int>(empty).has_value(), "declare empty Channel");
    require(builder.add(fault, ns(0), make_procedural<int>(dur(10), [](Time t) noexcept {
        return t == ns(4) ? Sample<int>::failure(ErrorCode::InvalidArgument) : Sample<int>::present(2);
    }).value()).has_value(), "place potentially failing sampler");
    require(builder.declare_channel<int>(scalar).error() == ErrorCode::TypeMismatch &&
            builder.add(scalar, ns(20), Tween<State, DiscreteInterpolation>::create(
                State::Idle, State::Done, dur(1)).value()).error() == ErrorCode::TypeMismatch,
            "same identity cannot change type");
    auto timeline = builder.build().value();
    require(timeline.channels().size() == 5 && timeline.children().size() == 4,
            "mixed channels, distinct string/integer IDs, empty channel, no rejected child");
    auto hs = timeline.channel<double>(scalar).value();
    auto hd = timeline.channel<State>(discrete).value();
    auto hc = timeline.channel<CustomValue>(custom).value();
    auto he = timeline.channel<int>(empty).value();
    auto hf = timeline.channel<int>(fault).value();
    require(timeline.channel<int>(scalar).error() == ErrorCode::TypeMismatch &&
            timeline.channel<int>(ChannelId::named("unknown")).error() == ErrorCode::InvalidHandle &&
            timeline.child_definition<State>(0).error() == ErrorCode::TypeMismatch &&
            timeline.child_definition<double>(0).value().sample(ns(3)).value() == 3 &&
            timeline.child_definition<double>(100).error() == ErrorCode::InvalidHandle,
            "typed lookup and authored child access checked");
    require(timeline.sample_channel(hs, ns(4)).value() == 4 && calls == 0,
            "independent channel avoids unrelated sampler and error");
    require(timeline.sample_channel(ChannelHandle<double>{}, ns(0)).is_error(), "invalid handle rejected");
    {
        auto owned = timeline.sample_channel(hc, ns(2));
        require(owned.is_present() && owned.value().number == 7 && CustomValue::live == 1,
                "typed custom sample owns correctly aligned independent value");
    }
    require(CustomValue::live == 0, "independent sample destroys owned value");
    auto buffer = EvaluationBuffer::create(timeline.output_layout()).value();
    require(buffer.read(hs).error() == ErrorCode::NoValidSample, "uninitialized buffer");
    require(timeline.evaluate(ns(2), buffer).has_value() &&
            buffer.read(hs).value() == 2 && buffer.read(hd).value() == State::Idle &&
            buffer.read(he).is_absent() && buffer.read(hc).value().number == 7 &&
            reinterpret_cast<std::uintptr_t>(buffer.read(hc).ptr()) % alignof(CustomValue) == 0 &&
            CustomValue::live == 1, "one playhead has scalar, discrete, absent and aligned custom value");
    require(timeline.evaluate(ns(4), buffer).error() == ErrorCode::InvalidArgument &&
            !buffer.has_valid_sample() && buffer.read(hs).is_error() &&
            buffer.read(hc).is_error() && buffer.read(hd).is_error() &&
            buffer.read(he).is_error() && buffer.read(hf).is_error() && CustomValue::live == 0,
            "late sampling error invalidates prior and partial samples and destroys objects");
    require(timeline.evaluate(ns(3), buffer).has_value() && CustomValue::live == 1 &&
            timeline.evaluate(ns(5), buffer).has_value() && buffer.read(hc).is_absent() &&
            CustomValue::live == 0, "successful absence destroys prior object");
    auto copy = timeline;
    require(copy.evaluate(ns(1), buffer).has_value() && copy.sample_channel(hs, ns(1)).value() == 1,
            "copy shares prepared layout");
    auto foreign = builder.build().value();
    auto foreign_h = foreign.channel<double>(scalar).value();
    require(foreign.sample_channel(hs, ns(1)).error() == ErrorCode::IncompatibleLayout &&
            buffer.read(foreign_h).error() == ErrorCode::IncompatibleLayout,
            "identical separately prepared layout is foreign");
    require(foreign.evaluate(ns(1), buffer).error() == ErrorCode::IncompatibleLayout &&
            !buffer.has_valid_sample() && CustomValue::live == 0 && buffer.read(hc).is_error(),
            "incompatible bulk attempt invalidates whole old sample");
    require(timeline.evaluate(ns(1), buffer).has_value() && CustomValue::live == 1 &&
            !Timeline{}.evaluate(ns(1), buffer) && !buffer.has_valid_sample() && CustomValue::live == 0,
            "invalid Timeline also invalidates buffer");
    require(timeline.evaluate(ns(1), buffer).has_value(), "reuse after rejection");
    buffer.clear();
    require(CustomValue::live == 0 && !buffer.has_valid_sample(), "explicit clear destroys sample");
}

void snapshot_ownership() {
    const auto id = ChannelId::named("owned");
    const auto timeline = [&] {
        TimelineBuilder builder;
        const auto owned = make_procedural<int>(dur(10), [state = std::make_unique<int>(8)](Time) noexcept {
            return *state;
        }).value();
        require(builder.add(id, ns(5), owned).has_value(), "retain move-only callable");
        return builder.build().value();
    }();
    const auto handle = timeline.channel<int>(id).value();
    require(timeline.sample_channel(handle, ns(8)).value() == 8 &&
            timeline.child_definition<int>(0).value().sample(ns(1)).value() == 8,
            "Timeline and child definition retain owned state after builder destruction");
}

void allocation_and_concurrent_sampling() {
    const auto a = ChannelId::compact(1);
    const auto b = ChannelId::compact(2);
    TimelineBuilder builder;
    for (int i = 0; i < 128; ++i) {
        require(builder.add(a, ns(i * 4), Tween<double>::create(0, 4, dur(4)).value()).has_value(),
                "prepare many adjacent children");
    }
    using Vec = std::array<double, 2>;
    require(builder.add(b, ns(0), Tween<Vec>::create({0, 2}, {512, 514}, dur(512)).value()).has_value(),
            "prepare array channel");
    const auto timeline = builder.build().value();
    const auto ha = timeline.channel<double>(a).value();
    const auto hb = timeline.channel<Vec>(b).value();
    auto buffer = EvaluationBuffer::create(timeline.output_layout()).value();
    const auto before = allocations.load(std::memory_order_relaxed);
    for (int i = 0; i < 4096; ++i) {
        const int t = (i * 79) % 512;
        require(timeline.sample_channel(ha, ns(t)).value() == t % 4, "nonsequential typed sample");
        require(timeline.evaluate(ns(t), buffer).has_value() &&
                buffer.read(ha).value() == t % 4 && buffer.read(hb).value() == Vec{double(t), double(t + 2)},
                "nonsequential bulk sample");
    }
    require(allocations.load(std::memory_order_relaxed) == before,
            "prepared typed and bulk sampling allocate no library heap memory");

#if defined(TWINK_TEST_CONCURRENT_SAMPLING)
    auto other = EvaluationBuffer::create(timeline.output_layout()).value();
    std::thread thread([&] {
        for (int t = 0; t < 512; ++t) {
            require(timeline.evaluate(ns(t), other).has_value() && other.read(ha).value() == t % 4,
                    "concurrent bulk sample in separate buffer");
        }
    });
    for (int t = 511; t >= 0; --t) {
        require(timeline.evaluate(ns(t), buffer).has_value() &&
                timeline.sample_channel(hb, ns(t)).value() == Vec{double(t), double(t + 2)},
                "concurrent independent and bulk sample");
    }
    thread.join();
#endif
}
}

int main() {
    transparent_and_scoped_groups();
    composition_and_boundaries();
    blend_policies_and_allocations();
    marker_queries();
    placement_and_inspection();
    boundaries_and_validation();
    absence_supersedes_and_potential_overlap();
    mixed_channels_and_transactional_buffer();
    snapshot_ownership();
    allocation_and_concurrent_sampling();
}
