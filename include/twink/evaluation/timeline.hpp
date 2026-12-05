// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#pragma once

#include <optional>
#include <twink/evaluation/blend.hpp>
#include <twink/evaluation/channel_id.hpp>

#include <twink/evaluation/definition.hpp>

namespace twink {

enum class SegmentExtrapolation {
    Hold,
    NoContribution,
    Definition, // Delegate post-extent sampling to the definition.
    GroupDefault, // Transparent groups delegate; scoped groups hold.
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
    ContributionOptions options{};
};

enum class CompositionKind { Placement, Sequence, Parallel, Stagger };
class TimelineBuilder;

struct ScheduledGroup {
    Time offset;
    Duration duration;
    SegmentExtrapolation post;
    ContributionOptions options;
    std::shared_ptr<const TimelineBuilder> authored;
};

enum class AuthoredEntryKind { Segment, Group, Marker };
struct AuthoredEntry {
    AuthoredEntryKind kind;
    std::size_t index;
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
    const TimelineBuilder* authored() const noexcept;
    const MarkerTrack& marker_track() const noexcept { return definition().marker_track(); }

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
        std::shared_ptr<const TimelineBuilder> authored;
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
// Potentially overlapping writers require explicit ordering or a Blend Policy.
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
                     SegmentExtrapolation post = SegmentExtrapolation::Hold, ContributionOptions options = {}) {
        static_assert(std::is_same_v<T, std::decay_t<T>>, "Channel types must be unqualified value types.");
        if (!definition.valid()) {
            return Result<void>::err(ErrorCode::InvalidDefinition, "Cannot schedule an empty definition.");
        }
        auto* raw = new (std::nothrow) detail::TypedChannelAdapter<T>(std::move(definition));
        if (!raw) {
            return Result<void>::err(ErrorCode::AllocationFailed, "Failed to allocate Timeline child.");
        }
        return add_erased(std::move(id), offset,
                          std::shared_ptr<const detail::ErasedChannelConcept>(raw), post, options);
    }

    // Accept any concrete typed Animation Definition satisfying the common
    // value_type, duration() and sample(Time) contract.
    template <typename Definition>
    Result<void> add(ChannelId id, Time offset, Definition definition,
                     SegmentExtrapolation post = SegmentExtrapolation::Hold, ContributionOptions options = {}) {
        auto erased = TypedDefinition<typename Definition::value_type>::from(std::move(definition));
        if (!erased) {
            return Result<void>::err(erased.error());
        }
        return add(std::move(id), offset, std::move(erased.value()), post, options);
    }

    // Group placement is transparent unless the child declares a Channel Blend Policy.
    // Definition delegates to the children without adding a new terminal hold.
    Result<void> add_group(Time offset, TimelineBuilder group,
                           SegmentExtrapolation post = SegmentExtrapolation::GroupDefault,
                           ContributionOptions options = {});
    static Result<TimelineBuilder> sequence(std::vector<TimelineBuilder> children);
    static Result<TimelineBuilder> parallel(std::vector<TimelineBuilder> children);
    static Result<TimelineBuilder> stagger(Duration spacing, std::vector<TimelineBuilder> children);

    template <typename T>
    Result<void> set_blend(ChannelId id, BlendPolicy<T> policy) {
        static_assert(std::is_same_v<T, std::decay_t<T>>, "Channel types must be unqualified value types.");
        if (!policy.valid()) {
            return Result<void>::err(ErrorCode::UnsupportedPolicy, "Invalid Blend Policy.");
        }
        auto index = ensure_channel(std::move(id), type_ops_of<T>());
        if (!index) return Result<void>::err(index.error());
        channels_[index.value()].blend = std::make_shared<detail::TypedBlendReducer<T>>(std::move(policy));
        return Result<void>::ok();
    }

    Result<void> add_marker(Marker marker);
    void set_duration(std::optional<Duration> duration) noexcept { authored_duration_ = duration; }
    std::optional<Duration> authored_duration() const noexcept { return authored_duration_; }
    Result<Duration> resolved_duration() const noexcept;
    CompositionKind composition_kind() const noexcept { return kind_; }
    const std::vector<ScheduledGroup>& groups() const noexcept { return groups_; }
    const std::vector<AuthoredEntry>& entries() const noexcept { return entries_; }
    const std::vector<Marker>& authored_markers() const noexcept { return markers_; }
    std::size_t channel_count() const noexcept { return channels_.size(); }
    const TimelineChannel& channel_info(std::size_t index) const noexcept { return channels_[index].info; }
    std::optional<BlendKind> blend_kind(std::size_t index) const noexcept {
        return channels_[index].blend ? std::optional<BlendKind>(channels_[index].blend->kind()) : std::nullopt;
    }
    std::size_t child_count() const noexcept { return children_.size(); }
    const ScheduledSegment& child_info(std::size_t index) const noexcept { return children_[index].info; }
    template <typename T>
    Result<TypedDefinition<T>> child_definition(std::size_t index) const noexcept {
        static_assert(std::is_same_v<T, std::decay_t<T>>, "Channel types must be unqualified value types.");
        if (index >= children_.size()) return Result<TypedDefinition<T>>::err(ErrorCode::InvalidHandle);
        const auto& child = children_[index].definition;
        if (child->type_ops().type_id != TypeId::of<T>()) return Result<TypedDefinition<T>>::err(ErrorCode::TypeMismatch);
        return Result<TypedDefinition<T>>::ok(static_cast<const detail::TypedChannelAdapter<T>&>(*child).definition());
    }
    Result<Timeline> build() const;

private:
    struct DraftChannel {
        TimelineChannel info;
        const TypeOps* ops;
        std::shared_ptr<const detail::BlendReducer> blend;
    };

    struct DraftChild {
        ScheduledSegment info;
        std::shared_ptr<const detail::ErasedChannelConcept> definition;
    };

    Result<std::size_t> ensure_channel(ChannelId id, const TypeOps& ops);
    Result<void> add_erased(ChannelId id, Time offset,
                           std::shared_ptr<const detail::ErasedChannelConcept> definition,
                           SegmentExtrapolation post, ContributionOptions options);

    std::optional<Duration> authored_duration_;
    std::vector<DraftChannel> channels_;
    std::vector<DraftChild> children_;
    std::vector<ScheduledGroup> groups_;
    std::vector<Marker> markers_;
    std::vector<AuthoredEntry> entries_;
    CompositionKind kind_ = CompositionKind::Placement;
    std::size_t sequence_count_ = 0;
};

} // namespace twink
