// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#include <twink/evaluation/timeline.hpp>

#include <algorithm>
#include <iterator>

namespace twink {
namespace {

struct PreparedSegment {
    Time offset;
    Time end;
    SegmentExtrapolation post;
    std::shared_ptr<const detail::ErasedChannelConcept> definition;
};

class ScheduledChannel final : public detail::ErasedChannelConcept {
public:
    ScheduledChannel(const TypeOps& ops, std::vector<PreparedSegment> segments)
        : ops_(&ops), segments_(std::move(segments)) {}

    Duration duration() const noexcept override {
        return segments_.empty() ? Duration::zero()
            : Duration::from_nanoseconds(segments_.back().end.nanoseconds()).value();
    }

    const TypeOps& type_ops() const noexcept override { return *ops_; }

    Result<bool> sample_into(Time time, void* slot) const noexcept override {
        // Only the latest activation can contribute, even when absent.
        // Prepared offsets are strictly increasing.
        const auto next = std::upper_bound(segments_.begin(), segments_.end(), time,
            [](Time t, const PreparedSegment& segment) { return t < segment.offset; });
        if (next == segments_.begin()) {
            return Result<bool>::ok(false);
        }
        const auto& segment = *std::prev(next);
        if (time > segment.end && segment.post == SegmentExtrapolation::NoContribution) {
            return Result<bool>::ok(false);
        }
        // Both operands are nonnegative and ordered; subtraction cannot overflow.
        const auto local = Time::from_nanoseconds(
            std::min(time, segment.end).nanoseconds() - segment.offset.nanoseconds());
        return segment.definition->sample_into(local, slot);
    }

private:
    const TypeOps* ops_;
    std::vector<PreparedSegment> segments_;
};

} // namespace

const HeterogeneousDefinition& Timeline::definition() const noexcept {
    static const HeterogeneousDefinition empty;
    return data_ ? data_->definition : empty;
}

const std::vector<TimelineChannel>& Timeline::channels() const noexcept {
    static const std::vector<TimelineChannel> empty;
    return data_ ? data_->channels : empty;
}

const std::vector<ScheduledSegment>& Timeline::children() const noexcept {
    static const std::vector<ScheduledSegment> empty;
    return data_ ? data_->children : empty;
}

std::optional<Duration> Timeline::authored_duration() const noexcept {
    return data_ ? data_->authored_duration : std::nullopt;
}

Result<std::size_t> TimelineBuilder::ensure_channel(ChannelId id, const TypeOps& ops) {
    for (std::size_t i = 0; i < channels_.size(); ++i) {
        if (channels_[i].info.id == id) {
            if (channels_[i].info.type != ops.type_id) {
                return Result<std::size_t>::err(ErrorCode::TypeMismatch, "Timeline Channel already has a different type.");
            }
            return Result<std::size_t>::ok(i);
        }
    }
    const auto index = channels_.size();
    channels_.push_back({{std::move(id), ops.type_id}, &ops});
    return Result<std::size_t>::ok(index);
}

Result<void> TimelineBuilder::add_erased(ChannelId id, Time offset,
    std::shared_ptr<const detail::ErasedChannelConcept> definition, SegmentExtrapolation post) {
    if (offset < Time::zero()) {
        return Result<void>::err(ErrorCode::InvalidArgument, "Timeline offset must be nonnegative.");
    }
    if (post != SegmentExtrapolation::Hold && post != SegmentExtrapolation::NoContribution) {
        return Result<void>::err(ErrorCode::UnsupportedPolicy, "Invalid segment extrapolation.");
    }
    const auto duration = definition->duration();
    const auto end = checked_add(offset, duration);
    if (!end) {
        return Result<void>::err(end.error());
    }
    const auto index = ensure_channel(std::move(id), definition->type_ops());
    if (!index) {
        return Result<void>::err(index.error());
    }
    children_.push_back({{index.value(), offset, duration, post}, std::move(definition)});
    return Result<void>::ok();
}

Result<Timeline> TimelineBuilder::build() const {
    std::vector<std::vector<PreparedSegment>> schedules(channels_.size());
    Time extent = Time::zero();
    for (const auto& child : children_) {
        const auto& info = child.info;
        const auto end = checked_add(info.offset, info.duration);
        if (!end) {
            return Result<Timeline>::err(end.error());
        }
        extent = std::max(extent, end.value());
        schedules[info.channel_index].push_back({info.offset, end.value(), info.post, child.definition});
    }
    if (authored_duration_ && authored_duration_->as_time() < extent) {
        return Result<Timeline>::err(ErrorCode::InvalidDefinition, "Timeline duration is shorter than its children.");
    }

    for (auto& schedule : schedules) {
        std::sort(schedule.begin(), schedule.end(), [](const auto& a, const auto& b) {
            return a.offset < b.offset;
        });
        for (std::size_t i = 1; i < schedule.size(); ++i) {
            const auto& previous = schedule[i - 1];
            const auto& current = schedule[i];
            if (current.offset == previous.offset || current.offset < previous.end) {
                return Result<Timeline>::err(ErrorCode::InvalidDefinition, "Ambiguous overlapping Timeline writers.");
            }
        }
    }

    std::vector<const TypeOps*> ops;
    ops.reserve(channels_.size());
    for (const auto& channel : channels_) {
        ops.push_back(channel.ops);
    }
    auto layout = OutputLayout::build(LayoutId::next(), ops);
    if (!layout) {
        return Result<Timeline>::err(layout.error());
    }
    auto evaluated = std::make_shared<HeterogeneousDefinition::Data>();
    evaluated->layout = std::move(layout.value());
    evaluated->duration = authored_duration_.value_or(Duration::from_nanoseconds(extent.nanoseconds()).value());
    evaluated->channels.reserve(channels_.size());

    auto data = std::make_shared<Timeline::Data>();
    data->authored_duration = authored_duration_;
    data->channels.reserve(channels_.size());
    for (std::size_t i = 0; i < channels_.size(); ++i) {
        data->channels.push_back(channels_[i].info);
        evaluated->channels.push_back(std::make_shared<ScheduledChannel>(*ops[i], std::move(schedules[i])));
    }
    data->children.reserve(children_.size());
    data->definitions.reserve(children_.size());
    for (const auto& child : children_) {
        data->children.push_back(child.info);
        data->definitions.push_back(child.definition);
    }
    data->definition = HeterogeneousDefinition(std::move(evaluated));
    return Result<Timeline>::ok(Timeline(std::move(data)));
}

} // namespace twink
