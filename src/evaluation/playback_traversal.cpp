// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT
#include <twink/evaluation/detail/traversal.hpp>

#include <algorithm>

namespace twink::evaluation::detail {
using twink::detail::marker_lower;
using twink::detail::marker_upper;
using twink::detail::visit_marker_indices;

bool TraversalPlan::add_count(std::uint64_t iterations, std::size_t markers_per_iteration,
                              std::uint64_t first, std::uint64_t last) noexcept {
    if (iterations == 0 || markers_per_iteration == 0) return true;
    if (iterations > (std::numeric_limits<std::size_t>::max() - count_) / markers_per_iteration)
        return false;
    count_ += static_cast<std::size_t>(iterations) * markers_per_iteration;
    first_ = std::min(first_, first);
    last_ = std::max(last_, last);
    return true;
}

bool TraversalPlan::add_stream(std::uint64_t offset, std::uint64_t first, std::uint64_t last,
                               unsigned stride, unsigned parity, std::size_t multiplicity) noexcept {
    first = std::max(first, min_iteration_);
    last = std::min(last, max_iteration_);
    if (first > last) return true;
    const auto origin = schedule_.initial + offset;
    if (high_ < origin) return true;
    if (schedule_.period == 0) {
        if (!contains(origin)) return true;
    } else {
        const auto period = schedule_.period;
        if (low_ > origin) {
            const auto distance = low_ - origin;
            first = std::max(first, distance / period + (distance % period != 0 ? 1 : 0));
        }
        last = std::min(last, (high_ - origin) / period);
    }
    if (first > last) return true;
    if (stride == 2) {
        if (first % 2 != parity) ++first;
        if (last % 2 != parity) {
            if (last == 0) return true;
            --last;
        }
        if (first > last) return true;
    }
    return add_count((last - first) / stride + 1, multiplicity, first, last);
}

bool TraversalPlan::add_regular_markers(std::size_t begin, std::size_t end,
                                        unsigned stride, unsigned parity) noexcept {
    if (begin == end) return true;
    const auto& s = schedule_;
    if (s.period == 0)
        return add_stream(0, 0, s.last, stride, parity, end - begin);

    const auto& markers = *markers_;
    const bool base_forward = s.base_direction(parity, orientation_) == Direction::Forward;
    const auto first_offset = s.offset(markers[base_forward ? begin : end - 1].time(), parity, orientation_);
    const auto last_offset = s.offset(markers[base_forward ? end - 1 : begin].time(), parity, orientation_);
    const auto earliest = s.initial + first_offset;
    const auto latest = s.initial + last_offset;
    if (high_ < earliest) return true;
    auto first = min_iteration_;
    if (low_ > latest) {
        const auto distance = low_ - latest;
        first = std::max(first, distance / s.period + (distance % s.period != 0 ? 1 : 0));
    }
    auto last = std::min(max_iteration_, (high_ - earliest) / s.period);
    if (first > last) return true;
    if (stride == 2) {
        if (first % 2 != parity) ++first;
        if (last % 2 != parity) {
            if (last == 0) return true;
            --last;
        }
        if (first > last) return true;
    }

    // At most two iterations are partial. Binary-search their marker
    // windows; all intervening iterations contribute the whole indexed range.
    // No iteration or Marker scan is needed to reject an enormous batch.
    const auto partial = [&](std::uint64_t iteration) {
        const auto start = s.initial + iteration * s.period;
        const auto lo = low_ > start ? low_ - start : 0;
        const auto hi = std::min(high_ - start, s.length);
        const auto local_min = s.position(iteration, base_forward ? lo : hi, orientation_, advancing_).local_time;
        const auto local_max = s.position(iteration, base_forward ? hi : lo, orientation_, advancing_).local_time;
        const auto b = std::max(begin, marker_lower(markers, local_min));
        const auto e = std::min(end, marker_upper(markers, local_max));
        return add_count(1, b < e ? e - b : 0, iteration, iteration);
    };
    if (!partial(first)) return false;
    if (first == last) return true;
    if (!partial(last)) return false;
    if (last - first > stride) {
        const auto middle_first = first + stride;
        const auto middle_last = last - stride;
        return add_count((middle_last - middle_first) / stride + 1, end - begin,
                         middle_first, middle_last);
    }
    return true;
}

Result<TraversalPlan> TraversalPlan::prepare(const MarkerTrack& track, PlaybackPolicy policy,
        TraversalQuery query, bool lifecycle, std::optional<TraversalSides> sides) noexcept {
    const auto checked = PlaybackSchedule::create(policy);
    if (!checked) return Result<TraversalPlan>::err(checked.error());
    if (!valid_direction(query.orientation))
        return Result<TraversalPlan>::err(ErrorCode::InvalidArgument, "Invalid traversal orientation.");
    TraversalPlan plan;
    plan.schedule_ = checked.value();
    const auto& s = plan.schedule_;
    if (s.infinite() && (s.beyond_limit(query.from, query.orientation) || s.beyond_limit(query.to, query.orientation)))
        return Result<TraversalPlan>::err(ErrorCode::TimeOverflow, "Infinite traversal coordinate overflow.");
    plan.orientation_ = query.orientation;
    plan.lifecycle_ = lifecycle;
    plan.min_iteration_ = 0;
    plan.max_iteration_ = s.last;
    plan.markers_ = &track.markers();
    plan.marker_first_ = marker_lower(*plan.markers_, policy.start);
    plan.marker_last_ = marker_upper(*plan.markers_, policy.end);
    const auto from = s.clamp(query.from, query.orientation);
    const auto to = s.clamp(query.to, query.orientation);
    const bool same_coordinate = from == to;
    const bool side_change = sides && !s.ping_pong() && same_coordinate && sides->from != sides->to && from.fraction == 0;
    if (same_coordinate && !side_change && (!query.include_departure || from.fraction != 0))
        return Result<TraversalPlan>::ok(plan);
    plan.advancing_ = same_coordinate && side_change ? sides->from < sides->to : !(to < from);

    if (sides) {
        // A local Seek/Finish selects the destination iteration explicitly.
        // At a coincident coordinate, this clips the unvisited side of arrival.
        if (plan.advancing_) plan.max_iteration_ = std::min(s.last, sides->to);
        else plan.min_iteration_ = sides->to;

        // At an exact activation coordinate a selected prior terminal/hold
        // and the next iteration's start can both be valid. Only include the
        // departure coordinate if movement crosses to the other side; clip
        // the departing iteration so its Marker group is never re-emitted.
        if (!s.ping_pong() && from.fraction == 0 && from.whole >= s.initial) {
            if (s.period == 0 && from.whole == s.initial && side_change) {
                query.include_departure = true;
                if (plan.advancing_) plan.min_iteration_ = sides->from + 1;
                else plan.max_iteration_ = sides->from - 1;
            } else if (s.period != 0) {
                const auto elapsed = from.whole - s.initial;
                const auto boundary = elapsed / s.period;
                if (elapsed % s.period == 0 && boundary != 0 && boundary <= s.last) {
                    if (plan.advancing_ && sides->from < boundary) {
                        query.include_departure = true;
                        plan.min_iteration_ = boundary;
                    } else if (!plan.advancing_ && sides->from >= boundary) {
                        query.include_departure = true;
                        plan.max_iteration_ = std::min(plan.max_iteration_, boundary - 1);
                    }
                }
            }
        }
        // Ping-pong has a shared turn, not a discontinuous wrap: its
        // departure remains excluded even after an exact rate reversal.
        // A same-coordinate query only traverses if it selected a real
        // logical boundary, not merely a phase/direction change.
        if (same_coordinate && !query.include_departure)
            return Result<TraversalPlan>::ok(plan);
    }
    if (plan.advancing_) {
        plan.low_ = from.whole + (from.fraction != 0 || !query.include_departure ? 1 : 0);
        plan.high_ = to.whole;
    } else {
        plan.low_ = to.whole + (to.fraction != 0 ? 1 : 0);
        // A decreasing nonempty interval necessarily has from > 0.
        plan.high_ = from.whole - (from.fraction == 0 && !query.include_departure ? 1 : 0);
    }
    if (plan.low_ > plan.high_ || plan.min_iteration_ > plan.max_iteration_)
        return Result<TraversalPlan>::ok(plan);

    const auto overflow = [] {
        return Result<TraversalPlan>::err(ErrorCode::EventCountOverflow, "Traversal event count overflow.");
    };
    if (lifecycle && s.last != 0) {
        const auto first = plan.advancing_ ? std::uint64_t{1} : std::uint64_t{0};
        const auto last = plan.advancing_ ? s.last : s.last - 1;
        if (!plan.add_stream(plan.advancing_ ? 0 : s.period, first, last, 1, 0, s.ping_pong() ? 2 : 1))
            return overflow();
    }
    // The indexed marker range is shared by all legs of a parity. Treat
    // exceptional activation/turn endpoints as separate arithmetic streams.
    const auto& markers = *plan.markers_;
    const unsigned stride = s.ping_pong() ? 2 : 1;
    for (unsigned parity = 0; parity < stride; ++parity) {
        auto begin = plan.marker_first_, end = plan.marker_last_;
        const bool base_forward = s.base_direction(parity, query.orientation) == Direction::Forward;
        if (plan.advancing_ && s.ping_pong()) {
            const auto start_time = base_forward ? policy.start : policy.end;
            const auto b = marker_lower(markers, start_time), e = marker_upper(markers, start_time);
            if (e != b && !plan.add_stream(0, 0, 0, stride, parity, e - b)) return overflow();
            if (base_forward) begin = e;
            else end = b;
        } else if (!plan.advancing_) {
            const auto end_time = base_forward ? policy.end : policy.start;
            const auto b = marker_lower(markers, end_time), e = marker_upper(markers, end_time);
            if (e != b) {
                if (!s.ping_pong() && s.last != 0 &&
                    !plan.add_stream(s.period, 0, s.last - 1, stride, parity, e - b))
                    return overflow();
                if (!plan.add_stream(s.length, s.last, s.last, stride, parity, e - b))
                    return overflow();
            }
            if (base_forward) end = b;
            else begin = e;
        }
        if (!plan.add_regular_markers(begin, end, stride, parity)) return overflow();
    }
    return Result<TraversalPlan>::ok(plan);
}

void TraversalPlan::emit(void* context, Sink sink) const noexcept {
    if (count_ == 0) return;
    const auto& s = schedule_;
    const auto& markers = *markers_;
    // Every full iteration in this envelope has at least one occurrence
    // (at worst every other one for endpoint-only ping-pong). The envelope
    // is empty when there are none, even across billions of empty cycles.
    auto iteration = advancing_ ? first_ : last_;
    for (;;) {
        const auto start = s.initial + iteration * s.period;
        const auto end = start + s.length;
        const auto base = s.base_direction(iteration, orientation_);
        const auto direction = advancing_ ? base : opposite(base);
        const auto observe = [&](TraversalKind kind, std::uint64_t offset, const Marker* marker,
                                 std::uint64_t at) {
            sink(context, {kind, {marker, s.position(iteration, offset, orientation_, advancing_),
                s.coordinate(at, orientation_).whole}});
        };
        const auto arrival_offset = advancing_ ? std::uint64_t{0} : s.length;
        const bool repeat = advancing_ ? iteration != 0 : iteration != s.last;
        // The offset of a reverse arrival in the schedule includes the hold,
        // whereas its definition-local position is the terminal endpoint.
        const auto arrival = advancing_ || !repeat ? start : start + s.period;
        if (lifecycle_ && repeat && contains(arrival)) {
            observe(TraversalKind::Repeated, arrival_offset, nullptr, arrival);
            if (s.ping_pong()) observe(TraversalKind::Turn, arrival_offset, nullptr, arrival);
        }
        if (!advancing_ && repeat && !s.ping_pong() && contains(arrival)) {
            const auto time = s.position(iteration, s.length, orientation_, false).local_time;
            for (auto i = marker_lower(markers, time), last = marker_upper(markers, time); i < last; ++i)
                observe(TraversalKind::Marker, s.length, &markers[i], arrival);
        }
        if (marker_first_ != marker_last_ && start <= high_ && end >= low_) {
            const auto lo = low_ > start ? low_ - start : 0;
            const auto hi = std::min(high_ - start, s.length);
            const auto local_min = s.position(iteration, base == Direction::Forward ? lo : hi,
                                               orientation_, advancing_).local_time;
            const auto local_max = s.position(iteration, base == Direction::Forward ? hi : lo,
                                               orientation_, advancing_).local_time;
            auto first = std::max(marker_first_, marker_lower(markers, local_min));
            auto last = std::min(marker_last_, marker_upper(markers, local_max));
            // Remove the already-observed shared/held endpoint before walking
            // the indexed range, including arbitrarily large equal-time groups.
            if ((advancing_ && s.ping_pong() && iteration != 0) ||
                (!advancing_ && iteration != s.last)) {
                const auto excluded = s.position(iteration, advancing_ ? 0 : s.length,
                                                 orientation_, advancing_).local_time;
                if (excluded == s.policy.start)
                    first = std::max(first, marker_upper(markers, excluded));
                else
                    last = std::min(last, marker_lower(markers, excluded));
            }
            if (first < last) {
                visit_marker_indices(markers, first, last, direction == Direction::Reverse, [&](std::size_t i) {
                    const auto offset = s.offset(markers[i].time(), iteration, orientation_);
                    observe(TraversalKind::Marker, offset, &markers[i], start + offset);
                });
            }
        }
        if (iteration == (advancing_ ? last_ : first_)) break;
        if (advancing_) ++iteration;
        else --iteration;
    }
}

} // namespace twink::evaluation::detail

namespace twink::evaluation {

CrossingBatch playback_crossings(const MarkerTrack& track, PlaybackPolicy policy,
                                 TraversalQuery query, MarkerCrossingBuffer output) noexcept {
    if (output.capacity != 0 && output.data == nullptr)
        return CrossingBatch(0, {ErrorCode::InvalidArgument, "Invalid crossing storage."});
    const auto plan = detail::TraversalPlan::prepare(track, policy, query, false);
    if (!plan) return CrossingBatch(0, plan.error());
    const auto count = plan.value().count();
    if (count > output.capacity)
        return CrossingBatch(count, {ErrorCode::EventCapacityExceeded, "Marker crossing capacity exceeded."});
    auto* next = output.data;
    plan.value().emit(&next, [](void* context, const detail::TraversalObservation& observation) noexcept {
        auto& destination = *static_cast<MarkerCrossing**>(context);
        *destination++ = observation.crossing;
    });
    return CrossingBatch(count);
}

} // namespace twink::evaluation
