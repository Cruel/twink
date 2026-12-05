// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#pragma once

#include <optional>
#include <string>
#include <variant>

#include <twink/evaluation/definition.hpp>

namespace twink {

// Caller-owned namespace of opaque names and compact IDs. Numeric IDs and
// strings occupy distinct namespaces; no registry or application naming rules.
class ChannelId {
public:
    static ChannelId named(std::string name) { return ChannelId(std::move(name)); }
    static ChannelId compact(std::uint64_t id) noexcept { return ChannelId(id); }

    bool operator==(const ChannelId& other) const noexcept { return value_ == other.value_; }
    bool operator!=(const ChannelId& other) const noexcept { return !(*this == other); }
    const std::string* name() const noexcept { return std::get_if<std::string>(&value_); }
    const std::uint64_t* compact_id() const noexcept { return std::get_if<std::uint64_t>(&value_); }

private:
    explicit ChannelId(std::string name) : value_(std::move(name)) {}
    explicit ChannelId(std::uint64_t id) noexcept : value_(id) {}
    std::variant<std::string, std::uint64_t> value_;
};

enum class SegmentExtrapolation {
    Hold,
    NoContribution,
};

struct TimelineChannel {
    ChannelId id;
    TypeId type;
};

struct ScheduledSegment {
    std::size_t channel_index;
    Time offset;
    Duration duration;
    SegmentExtrapolation post;
};

// Immutable, shareable Timeline. The authored children retain insertion order;
// sampling uses a separately prepared per-Channel schedule. The definition()
// view shares the same output layout and evaluator (e.g. for a Player).
// Sampling is allocation-free for ordinary values and policies and may occur
// concurrently with separate buffers if caller values/policies are thread-safe.
class Timeline {
public:
    Timeline() noexcept = default;

    bool valid() const noexcept { return data_ != nullptr; }
    explicit operator bool() const noexcept { return valid(); }
    Duration duration() const noexcept { return definition().duration(); }
    DefinitionMetadata metadata() const noexcept { return definition().metadata(); }
    const OutputLayout& output_layout() const noexcept { return definition().output_layout(); }
    const HeterogeneousDefinition& definition() const noexcept;

    const std::vector<TimelineChannel>& channels() const noexcept;
    const std::vector<ScheduledSegment>& children() const noexcept;
    std::optional<Duration> authored_duration() const noexcept;

    template <typename T>
    Result<ChannelHandle<T>> channel(const ChannelId& id) const noexcept {
        for (std::size_t i = 0; i < channels().size(); ++i) {
            if (channels()[i].id == id) {
                return output_layout().handle<T>(i);
            }
        }
        return Result<ChannelHandle<T>>::err(ErrorCode::InvalidHandle, "Unknown Timeline Channel.");
    }

    template <typename T>
    Result<TypedDefinition<T>> child_definition(std::size_t index) const noexcept {
        static_assert(std::is_same_v<T, std::decay_t<T>>, "Channel types must be unqualified value types.");
        if (!data_ || index >= data_->definitions.size()) {
            return Result<TypedDefinition<T>>::err(ErrorCode::InvalidHandle, "Unknown Timeline child.");
        }
        const auto& child = data_->definitions[index];
        if (child->type_ops().type_id != TypeId::of<T>()) {
            return Result<TypedDefinition<T>>::err(ErrorCode::TypeMismatch, "Timeline child has a different type.");
        }
        // All authored definitions are installed via the matching TypedChannelAdapter<T>.
        return Result<TypedDefinition<T>>::ok(
            static_cast<const detail::TypedChannelAdapter<T>&>(*child).definition());
    }

    template <typename T>
    Sample<T> sample_channel(ChannelHandle<T> handle, Time local_time) const noexcept {
        return definition().sample_channel(handle, local_time);
    }

    Result<void> evaluate(Time local_time, EvaluationBuffer& buffer) const noexcept {
        return definition().evaluate(local_time, buffer);
    }

private:
    friend class TimelineBuilder;

    struct Data {
        HeterogeneousDefinition definition;
        std::optional<Duration> authored_duration;
        std::vector<TimelineChannel> channels;
        std::vector<ScheduledSegment> children;
        std::vector<std::shared_ptr<const detail::ErasedChannelConcept>> definitions;
    };

    explicit Timeline(std::shared_ptr<const Data> data) noexcept : data_(std::move(data)) {}
    std::shared_ptr<const Data> data_;
};

// Mutable authoring draft. Each successful build creates a fresh immutable
// layout; copies of that Timeline share it. Rebuilding never mutates snapshots.
// Same-Channel intervals cannot overlap; nonzero segments may meet at a
// boundary. An instant can follow an ending segment but cannot coincide with
// another activation or fall inside another active interval. Explicit ordering
// and Blend Policies are separate composition features.
class TimelineBuilder {
public:
    template <typename T>
    Result<void> declare_channel(ChannelId id) {
        static_assert(std::is_same_v<T, std::decay_t<T>>, "Channel types must be unqualified value types.");
        const auto result = ensure_channel(std::move(id), type_ops_of<T>());
        return result ? Result<void>::ok() : Result<void>::err(result.error());
    }

    template <typename T>
    Result<void> add(ChannelId id, Time offset, TypedDefinition<T> definition,
                     SegmentExtrapolation post = SegmentExtrapolation::Hold) {
        static_assert(std::is_same_v<T, std::decay_t<T>>, "Channel types must be unqualified value types.");
        if (!definition.valid()) {
            return Result<void>::err(ErrorCode::InvalidDefinition, "Cannot schedule an empty definition.");
        }
        auto* raw = new (std::nothrow) detail::TypedChannelAdapter<T>(std::move(definition));
        if (!raw) {
            return Result<void>::err(ErrorCode::AllocationFailed, "Failed to allocate Timeline child.");
        }
        return add_erased(std::move(id), offset,
                          std::shared_ptr<const detail::ErasedChannelConcept>(raw), post);
    }

    // Accept any concrete typed Animation Definition satisfying the common
    // value_type, duration() and sample(Time) contract.
    template <typename Definition>
    Result<void> add(ChannelId id, Time offset, Definition definition,
                     SegmentExtrapolation post = SegmentExtrapolation::Hold) {
        auto erased = TypedDefinition<typename Definition::value_type>::from(std::move(definition));
        if (!erased) {
            return Result<void>::err(erased.error());
        }
        return add(std::move(id), offset, std::move(erased.value()), post);
    }

    void set_duration(std::optional<Duration> duration) noexcept { authored_duration_ = duration; }
    Result<Timeline> build() const;

private:
    struct DraftChannel {
        TimelineChannel info;
        const TypeOps* ops;
    };

    struct DraftChild {
        ScheduledSegment info;
        std::shared_ptr<const detail::ErasedChannelConcept> definition;
    };

    Result<std::size_t> ensure_channel(ChannelId id, const TypeOps& ops);
    Result<void> add_erased(ChannelId id, Time offset,
                           std::shared_ptr<const detail::ErasedChannelConcept> definition,
                           SegmentExtrapolation post);

    std::optional<Duration> authored_duration_;
    std::vector<DraftChannel> channels_;
    std::vector<DraftChild> children_;
};

} // namespace twink
