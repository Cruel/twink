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
    placement_and_inspection();
    boundaries_and_validation();
    absence_supersedes_and_potential_overlap();
    mixed_channels_and_transactional_buffer();
    snapshot_ownership();
    allocation_and_concurrent_sampling();
}
