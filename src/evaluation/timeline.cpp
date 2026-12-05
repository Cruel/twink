// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#include <twink/evaluation/timeline.hpp>

#include <algorithm>
#include <iterator>
#include <limits>

namespace twink {
namespace {

using ErasedDefinition = std::shared_ptr<const detail::ErasedChannelConcept>;
using Reducer = std::shared_ptr<const detail::BlendReducer>;

bool valid_post(SegmentExtrapolation post) noexcept {
    return post == SegmentExtrapolation::Hold || post == SegmentExtrapolation::NoContribution ||
        post == SegmentExtrapolation::Definition;
}

bool valid_options(ContributionOptions options) noexcept {
    return std::isfinite(options.weight) && options.weight >= 0.0;
}

struct SequenceBranch {
    std::size_t scope;
    std::size_t branch;
};

struct GroupGate {
    Time end;
    SegmentExtrapolation post;
    std::size_t hold_group = 0;
};

struct PreparedSegment {
    Time offset;
    Time end;
    SegmentExtrapolation post;
    ContributionOptions options;
    ErasedDefinition definition;
    std::size_t authored_order;
    std::vector<SequenceBranch> sequence;
    // Apply outer gates first: an outer Hold at the same endpoint as an
    // inner NoContribution must freeze that inner endpoint, not discard it.
    std::vector<GroupGate> gates;

    bool instant() const noexcept { return offset == end; }
    Result<bool> sample(Time time, void* slot) const noexcept {
        for (const auto& gate : gates) {
            if (time <= gate.end) continue;
            if (gate.post == SegmentExtrapolation::NoContribution) return Result<bool>::ok(false);
            time = gate.end;
        }
        if (time > end) {
            if (post == SegmentExtrapolation::NoContribution) return Result<bool>::ok(false);
            if (post == SegmentExtrapolation::Hold) time = end;
        }
        return definition->sample_into(Time::from_nanoseconds(time.nanoseconds() - offset.nanoseconds()), slot);
    }
};

// Sequence ordering belongs to a common authored sequence, not to the mere
// fact that two unrelated placements happened to be inserted consecutively.
bool ordered_before(const PreparedSegment& a, const PreparedSegment& b) noexcept {
    for (const auto& left : a.sequence) {
        for (const auto& right : b.sequence) {
            if (left.scope == right.scope && left.branch != right.branch)
                return left.branch < right.branch;
        }
    }
    return false;
}

bool ordered_instant(const PreparedSegment& a, const PreparedSegment& b) noexcept {
    return a.offset == b.offset &&
        ((a.instant() && ordered_before(a, b)) || (b.instant() && ordered_before(b, a)));
}

struct ScheduleWindow {
    Time start;
    std::vector<std::size_t> contributors;
};

class ScheduledChannel final : public detail::ErasedChannelConcept {
public:
    ScheduledChannel(const TypeOps& ops, Duration duration, std::vector<PreparedSegment> segments,
                     std::vector<ScheduleWindow> windows, Reducer reducer)
        : ops_(&ops), duration_(duration), segments_(std::move(segments)),
          windows_(std::move(windows)), reducer_(std::move(reducer)) {}

    Duration duration() const noexcept override { return duration_; }
    const TypeOps& type_ops() const noexcept override { return *ops_; }

    Result<bool> sample_into(Time time, void* slot) const noexcept override {
        const auto next = std::upper_bound(windows_.begin(), windows_.end(), time,
            [](Time t, const ScheduleWindow& window) { return t < window.start; });
        if (next == windows_.begin()) return Result<bool>::ok(false);
        const auto& indices = std::prev(next)->contributors;
        if (indices.empty()) return Result<bool>::ok(false);
        if (!reducer_) return segments_[indices.front()].sample(time, slot);
        const Source source(segments_, indices, time);
        return reducer_->reduce(source, slot);
    }
private:
    class Source final : public detail::ContributionSource {
    public:
        Source(const std::vector<PreparedSegment>& segments, const std::vector<std::size_t>& indices, Time time)
            : segments_(segments), indices_(indices), time_(time) {}
        std::size_t size() const noexcept override { return indices_.size(); }
        ContributionOptions options(std::size_t i) const noexcept override { return segments_[indices_[i]].options; }
        Result<bool> sample(std::size_t i, void* slot) const noexcept override {
            return segments_[indices_[i]].sample(time_, slot);
        }
    private:
        const std::vector<PreparedSegment>& segments_;
        const std::vector<std::size_t>& indices_;
        Time time_;
    };
    const TypeOps* ops_;
    Duration duration_;
    std::vector<PreparedSegment> segments_;
    std::vector<ScheduleWindow> windows_;
    Reducer reducer_;
};

// Explicit transparent Hold freezes the terminal *set* of leaf contributions,
// not a reduced value. The parent's Blend Policy still combines them. These
// sets are computed bottom-up once, including nested Hold/absence gates.
struct FrozenGroup {
    Time end;
    std::vector<std::size_t> members;
    std::vector<std::size_t> terminal;
};

std::vector<std::size_t> remove_ordered_instants(const std::vector<PreparedSegment>& segments,
                                                  const std::vector<std::size_t>& candidates) {
    std::vector<std::size_t> selected;
    for (const auto i : candidates) {
        const auto& current = segments[i];
        const bool superseded = current.instant() && std::any_of(candidates.begin(), candidates.end(), [&](auto j) {
            return i != j && current.offset == segments[j].offset && ordered_before(current, segments[j]);
        });
        if (!superseded) selected.push_back(i);
    }
    return selected;
}

std::vector<std::size_t> expand_frozen(const std::vector<PreparedSegment>& segments,
                                       const std::vector<FrozenGroup>& groups,
                                       const std::vector<std::size_t>& candidates,
                                       Time time, std::optional<std::size_t> within = std::nullopt) {
    std::vector<std::size_t> selected;
    for (const auto i : candidates) {
        bool expanded = false;
        bool inside = !within;
        for (const auto& gate : segments[i].gates) {
            if (!inside) {
                if (gate.post == SegmentExtrapolation::Hold && gate.hold_group == *within)
                    inside = true;
                continue;
            }
            if (time <= gate.end) continue;
            if (gate.post == SegmentExtrapolation::Hold) {
                const auto& terminal = groups[gate.hold_group].terminal;
                selected.insert(selected.end(), terminal.begin(), terminal.end());
                expanded = true;
            }
            // An outer absence gate takes precedence over any inner freeze.
            break;
        }
        if (!expanded) selected.push_back(i);
    }
    std::sort(selected.begin(), selected.end());
    selected.erase(std::unique(selected.begin(), selected.end()), selected.end());
    return selected;
}

void prepare_frozen_groups(const std::vector<PreparedSegment>& segments,
                           std::vector<FrozenGroup>& groups) {
    for (std::size_t i = 0; i < segments.size(); ++i) {
        for (const auto& gate : segments[i].gates) {
            if (gate.post == SegmentExtrapolation::Hold) groups[gate.hold_group].members.push_back(i);
        }
    }
    // A parent's index precedes all its descendants.
    for (std::size_t n = groups.size(); n > 0; --n) {
        const auto index = n - 1;
        auto& group = groups[index];
        if (group.members.empty()) continue;
        std::vector<std::size_t> candidates;
        const auto latest = segments[group.members.back()].offset;
        const bool activation_at_end = latest == group.end;
        for (auto i : group.members) {
            const auto& segment = segments[i];
            if (segment.end == group.end && (!activation_at_end || segment.offset == group.end))
                candidates.push_back(i);
        }
        if (candidates.empty()) {
            for (auto i : group.members) {
                if (segments[i].offset == latest) candidates.push_back(i);
            }
            candidates = remove_ordered_instants(segments, candidates);
            candidates = expand_frozen(segments, groups, candidates, group.end, index);
        }
        group.terminal = remove_ordered_instants(segments, candidates);
    }
}

// Compile time windows once. At a boundary, newly activated writers supersede
// ending segments; ordered instants yield to their later sequence siblings.
// In a gap only the latest activation cohort can hold, even if now absent.
// No sampler or value-combination operation runs during preparation.
Result<ErasedDefinition> prepare_channel(const TypeOps& ops, Duration duration,
                                         std::vector<PreparedSegment> segments, Reducer reducer,
                                         std::vector<FrozenGroup> frozen_groups) {
    std::stable_sort(segments.begin(), segments.end(), [](const auto& a, const auto& b) {
        return a.offset < b.offset;
    });
    prepare_frozen_groups(segments, frozen_groups);
    std::vector<Time> boundaries;
    for (const auto& group : frozen_groups) {
        if (group.end != Time::max())
            boundaries.push_back(Time::from_nanoseconds(group.end.nanoseconds() + 1));
    }
    for (const auto& segment : segments) {
        boundaries.push_back(segment.offset);
        boundaries.push_back(segment.end);
        if (segment.end != Time::max())
            boundaries.push_back(Time::from_nanoseconds(segment.end.nanoseconds() + 1));
    }
    std::sort(boundaries.begin(), boundaries.end());
    boundaries.erase(std::unique(boundaries.begin(), boundaries.end()), boundaries.end());

    std::vector<std::size_t> active;
    std::vector<ScheduleWindow> windows;
    std::size_t next = 0, latest_begin = 0, latest_end = 0;
    for (const auto time : boundaries) {
        active.erase(std::remove_if(active.begin(), active.end(), [&](auto i) {
            return segments[i].end < time;
        }), active.end());
        const auto start = next;
        while (next < segments.size() && segments[next].offset == time) ++next;
        if (start != next) {
            latest_begin = start;
            latest_end = next;
            // Nonzero adjacent writers are not overlapping. Instantaneous
            // writers at this same activation still require order or a policy.
            active.erase(std::remove_if(active.begin(), active.end(), [&](auto i) {
                return segments[i].end == time;
            }), active.end());
            for (auto i = start; i < next; ++i) {
                if (!reducer) {
                    for (const auto j : active) {
                        if (!ordered_instant(segments[i], segments[j]))
                            return Result<ErasedDefinition>::err(ErrorCode::InvalidDefinition,
                                "Ambiguous overlapping Timeline writers.");
                    }
                }
                active.push_back(i);
            }
        }
        auto candidates = active;
        if (candidates.empty()) {
            for (auto i = latest_begin; i < latest_end; ++i) candidates.push_back(i);
            // First suppress explicitly ordered instants; a superseded instant
            // must not expand its former Hold group and resurrect old writers.
            candidates = remove_ordered_instants(segments, candidates);
            candidates = expand_frozen(segments, frozen_groups, candidates, time);
        }
        auto selected = remove_ordered_instants(segments, candidates);
        if (reducer && reducer->kind() == BlendKind::Priority) {
            std::sort(selected.begin(), selected.end(), [&](auto a, auto b) {
                if (segments[a].options.priority != segments[b].options.priority)
                    return segments[a].options.priority > segments[b].options.priority;
                return segments[a].authored_order > segments[b].authored_order;
            });
        } else {
            std::sort(selected.begin(), selected.end(), [&](auto a, auto b) {
                return segments[a].authored_order < segments[b].authored_order;
            });
        }
        if (windows.empty() || windows.back().contributors != selected)
            windows.push_back({time, std::move(selected)});
    }
    return Result<ErasedDefinition>::ok(std::make_shared<ScheduledChannel>(
        ops, duration, std::move(segments), std::move(windows), std::move(reducer)));
}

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

const TimelineBuilder* Timeline::authored() const noexcept {
    return data_ ? data_->authored.get() : nullptr;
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
    channels_.push_back({{std::move(id), ops.type_id}, &ops, {}});
    return Result<std::size_t>::ok(index);
}

Result<void> TimelineBuilder::add_erased(ChannelId id, Time offset,
    ErasedDefinition definition, SegmentExtrapolation post, ContributionOptions options) {
    if (offset < Time::zero()) {
        return Result<void>::err(ErrorCode::InvalidArgument, "Timeline offset must be nonnegative.");
    }
    if (!valid_post(post)) {
        return Result<void>::err(ErrorCode::UnsupportedPolicy, "Invalid segment extrapolation.");
    }
    if (!valid_options(options)) {
        return Result<void>::err(ErrorCode::InvalidArgument, "Blend weight must be finite and nonnegative.");
    }
    const auto duration = definition->duration();
    const auto end = checked_add(offset, duration);
    if (!end) return Result<void>::err(end.error());
    const auto index = ensure_channel(std::move(id), definition->type_ops());
    if (!index) return Result<void>::err(index.error());
    entries_.push_back({AuthoredEntryKind::Segment, children_.size()});
    children_.push_back({{index.value(), offset, duration, post, options}, std::move(definition)});
    return Result<void>::ok();
}

Result<void> TimelineBuilder::add_marker(Marker marker) {
    if (marker.time() < Time::zero()) return Result<void>::err(ErrorCode::InvalidArgument, "Negative Marker time.");
    entries_.push_back({AuthoredEntryKind::Marker, markers_.size()});
    markers_.push_back(std::move(marker));
    return Result<void>::ok();
}

Result<Duration> TimelineBuilder::resolved_duration() const noexcept {
    Time extent = Time::zero();
    for (const auto& child : children_) {
        const auto end = checked_add(child.info.offset, child.info.duration);
        if (!end) return Result<Duration>::err(end.error());
        extent = std::max(extent, end.value());
    }
    for (const auto& group : groups_) {
        const auto end = checked_add(group.offset, group.duration);
        if (!end) return Result<Duration>::err(end.error());
        extent = std::max(extent, end.value());
    }
    for (const auto& marker : markers_) extent = std::max(extent, marker.time());
    if (authored_duration_ && authored_duration_->as_time() < extent)
        return Result<Duration>::err(ErrorCode::InvalidDefinition, "Timeline duration is shorter than its children or Markers.");
    return Result<Duration>::ok(authored_duration_.value_or(Duration::from_nanoseconds(extent.nanoseconds()).value()));
}

Result<void> TimelineBuilder::add_group(Time offset, TimelineBuilder group,
                                        SegmentExtrapolation post, ContributionOptions options) {
    if (offset < Time::zero() || !valid_options(options))
        return Result<void>::err(ErrorCode::InvalidArgument, "Invalid group offset or weight.");
    if (!valid_post(post) && post != SegmentExtrapolation::GroupDefault)
        return Result<void>::err(ErrorCode::UnsupportedPolicy, "Invalid group extrapolation.");
    const auto span = group.resolved_duration();
    if (!span) return Result<void>::err(span.error());
    const auto end = checked_add(offset, span.value());
    if (!end) return Result<void>::err(end.error());
    // Validate all channel types before mutating the receiving draft.
    for (const auto& channel : group.channels_) {
        if (!channel.blend && (options.priority != 0 || options.weight != 1.0))
            return Result<void>::err(ErrorCode::InvalidArgument, "Group contribution options require a scoped Blend Policy.");
        for (const auto& existing : channels_) {
            if (existing.info.id == channel.info.id && existing.info.type != channel.info.type)
                return Result<void>::err(ErrorCode::TypeMismatch, "Group Channel has a different type.");
        }
    }
    for (const auto& channel : group.channels_) {
        const auto added = ensure_channel(channel.info.id, *channel.ops);
        if (!added) return Result<void>::err(added.error());
    }
    entries_.push_back({AuthoredEntryKind::Group, groups_.size()});
    groups_.push_back({offset, span.value(), post, options, std::make_shared<const TimelineBuilder>(std::move(group))});
    return Result<void>::ok();
}

Result<TimelineBuilder> TimelineBuilder::sequence(std::vector<TimelineBuilder> children) {
    TimelineBuilder group;
    group.kind_ = CompositionKind::Sequence;
    Time offset = Time::zero();
    for (auto& child : children) {
        auto duration = child.resolved_duration();
        if (!duration) return Result<TimelineBuilder>::err(duration.error());
        auto added = group.add_group(offset, std::move(child));
        if (!added) return Result<TimelineBuilder>::err(added.error());
        auto end = checked_add(offset, duration.value());
        if (!end) return Result<TimelineBuilder>::err(end.error());
        offset = end.value();
    }
    group.sequence_count_ = group.entries_.size();
    return Result<TimelineBuilder>::ok(std::move(group));
}

Result<TimelineBuilder> TimelineBuilder::parallel(std::vector<TimelineBuilder> children) {
    TimelineBuilder group;
    group.kind_ = CompositionKind::Parallel;
    for (auto& child : children) {
        auto added = group.add_group(Time::zero(), std::move(child));
        if (!added) return Result<TimelineBuilder>::err(added.error());
    }
    return Result<TimelineBuilder>::ok(std::move(group));
}

Result<TimelineBuilder> TimelineBuilder::stagger(Duration spacing, std::vector<TimelineBuilder> children) {
    TimelineBuilder group;
    group.kind_ = CompositionKind::Stagger;
    Time offset = Time::zero();
    for (std::size_t i = 0; i < children.size(); ++i) {
        auto added = group.add_group(offset, std::move(children[i]));
        if (!added) return Result<TimelineBuilder>::err(added.error());
        if (i + 1 < children.size()) {
            const auto next = checked_add(offset, spacing);
            if (!next) return Result<TimelineBuilder>::err(next.error());
            offset = next.value();
        }
    }
    return Result<TimelineBuilder>::ok(std::move(group));
}

Result<Timeline> TimelineBuilder::build() const {
    const auto duration = resolved_duration();
    if (!duration) return Result<Timeline>::err(duration.error());

    // Compile independently per Channel. A scoped child is a prepared channel
    // definition; transparent descendants instead append their leaves to the
    // current scope in depth-first authored order.
    std::size_t next_scope = 0;
    const auto compile = [&](auto&& self, const TimelineBuilder& draft, const DraftChannel& channel,
                             Duration span) -> Result<ErasedDefinition> {
        std::vector<PreparedSegment> segments;
        std::vector<FrozenGroup> frozen_groups;
        const auto flatten = [&](auto&& walk, const TimelineBuilder& node, Time base,
                                 const std::vector<GroupGate>& gates, const std::vector<SequenceBranch>& path) -> Result<void> {
            const auto scope = next_scope++;
            for (std::size_t entry_index = 0; entry_index < node.entries_.size(); ++entry_index) {
                const auto entry = node.entries_[entry_index];
                if (entry.kind == AuthoredEntryKind::Marker) continue;
                if (entry.kind == AuthoredEntryKind::Segment) {
                    const auto& child = node.children_[entry.index];
                    if (node.channels_[child.info.channel_index].info.id != channel.info.id) continue;
                    auto offset = checked_add(base, child.info.offset);
                    if (!offset) return Result<void>::err(offset.error());
                    auto end = checked_add(offset.value(), child.info.duration);
                    if (!end) return Result<void>::err(end.error());
                    segments.push_back({offset.value(), end.value(), child.info.post, child.info.options,
                                        child.definition, segments.size(), path, gates});
                    continue;
                }
                const auto& group = node.groups_[entry.index];
                const auto& nested = *group.authored;
                const auto found = std::find_if(nested.channels_.begin(), nested.channels_.end(), [&](const auto& c) {
                    return c.info.id == channel.info.id;
                });
                if (found == nested.channels_.end()) continue;
                auto offset = checked_add(base, group.offset);
                if (!offset) return Result<void>::err(offset.error());
                auto end = checked_add(offset.value(), group.duration);
                if (!end) return Result<void>::err(end.error());
                auto child_path = path;
                if (entry_index < node.sequence_count_) child_path.push_back({scope, entry_index});
                if (found->blend) {
                    auto prepared = self(self, nested, *found, group.duration);
                    if (!prepared) return Result<void>::err(prepared.error());
                    auto post = group.post == SegmentExtrapolation::GroupDefault ? SegmentExtrapolation::Hold : group.post;
                    segments.push_back({offset.value(), end.value(), post, group.options,
                                        std::move(prepared.value()), segments.size(), std::move(child_path), gates});
                } else {
                    auto child_gates = gates;
                    if (group.post == SegmentExtrapolation::Hold) {
                        child_gates.push_back({end.value(), group.post, frozen_groups.size()});
                        frozen_groups.push_back({end.value(), {}, {}});
                    } else if (group.post == SegmentExtrapolation::NoContribution) {
                        child_gates.push_back({end.value(), group.post, 0});
                    }
                    auto status = walk(walk, nested, offset.value(), child_gates, child_path);
                    if (!status) return status;
                }
            }
            return Result<void>::ok();
        };
        auto flattened = flatten(flatten, draft, Time::zero(), {}, {});
        if (!flattened) return Result<ErasedDefinition>::err(flattened.error());
        return prepare_channel(*channel.ops, span, std::move(segments), channel.blend, std::move(frozen_groups));
    };

    std::vector<Marker> markers;
    const auto collect_markers = [&](auto&& self, const TimelineBuilder& node, Time base) -> Result<void> {
        for (const auto entry : node.entries_) {
            if (entry.kind == AuthoredEntryKind::Marker) {
                auto marker = node.markers_[entry.index];
                auto time = checked_add(base, marker.time());
                if (!time) return Result<void>::err(time.error());
                marker.time_ = time.value();
                markers.push_back(std::move(marker));
            } else if (entry.kind == AuthoredEntryKind::Group) {
                const auto& group = node.groups_[entry.index];
                auto offset = checked_add(base, group.offset);
                if (!offset) return Result<void>::err(offset.error());
                auto result = self(self, *group.authored, offset.value());
                if (!result) return result;
            }
        }
        return Result<void>::ok();
    };
    auto collected = collect_markers(collect_markers, *this, Time::zero());
    if (!collected) return Result<Timeline>::err(collected.error());
    auto marker_track = MarkerTrack::create(std::move(markers));
    if (!marker_track) return Result<Timeline>::err(marker_track.error());

    std::vector<const TypeOps*> ops;
    ops.reserve(channels_.size());
    for (const auto& channel : channels_) ops.push_back(channel.ops);
    auto layout = OutputLayout::build(LayoutId::next(), ops);
    if (!layout) return Result<Timeline>::err(layout.error());
    auto evaluated = std::make_shared<HeterogeneousDefinition::Data>();
    evaluated->layout = std::move(layout.value());
    evaluated->duration = duration.value();
    evaluated->markers = std::move(marker_track.value());
    evaluated->channels.reserve(channels_.size());

    auto data = std::make_shared<Timeline::Data>();
    data->authored_duration = authored_duration_;
    data->authored = std::make_shared<const TimelineBuilder>(*this);
    data->channels.reserve(channels_.size());
    for (const auto& channel : channels_) {
        auto prepared = compile(compile, *this, channel, duration.value());
        if (!prepared) return Result<Timeline>::err(prepared.error());
        data->channels.push_back(channel.info);
        evaluated->channels.push_back(std::move(prepared.value()));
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
