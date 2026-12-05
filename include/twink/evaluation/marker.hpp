// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT
#pragma once

#include <algorithm>
#include <memory>
#include <vector>
#include <twink/evaluation/channel_id.hpp>
#include <twink/evaluation/type_id.hpp>
#include <twink/math/time.hpp>

namespace twink {
using MarkerId = ChannelId;

// Payloads are immutable and owned by the Marker; the ID may instead be used
// for caller lookup. Copies share payload ownership.
class Marker {
public:
    Marker(Time time, MarkerId id) : time_(time), id_(std::move(id)) {}
    template <typename T>
    static Marker with_payload(Time time, MarkerId id, T payload) {
        Marker marker(time, std::move(id));
        marker.payload_ = std::make_shared<const T>(std::move(payload));
        marker.type_ = TypeId::of<T>();
        return marker;
    }
    Time time() const noexcept { return time_; }
    const MarkerId& id() const noexcept { return id_; }
    TypeId payload_type() const noexcept { return type_; }
    template <typename T>
    const T* payload() const noexcept {
        static_assert(std::is_same_v<T, std::decay_t<T>>, "Marker payload types must be unqualified value types.");
        return type_ == TypeId::of<T>() ? static_cast<const T*>(payload_.get()) : nullptr;
    }
private:
    friend class TimelineBuilder;
    Time time_;
    MarkerId id_;
    TypeId type_;
    std::shared_ptr<const void> payload_;
};

namespace detail {

// Shared indexed Marker traversal for both local and playback-policy queries.
inline std::size_t marker_lower(const std::vector<Marker>& markers, Time time) noexcept {
    return static_cast<std::size_t>(std::lower_bound(markers.begin(), markers.end(), time,
        [](const Marker& marker, Time t) { return marker.time() < t; }) - markers.begin());
}
inline std::size_t marker_upper(const std::vector<Marker>& markers, Time time) noexcept {
    return static_cast<std::size_t>(std::upper_bound(markers.begin(), markers.end(), time,
        [](Time t, const Marker& marker) { return t < marker.time(); }) - markers.begin());
}
template <typename Visit>
void visit_marker_indices(const std::vector<Marker>& markers, std::size_t first, std::size_t last,
                          bool reverse, Visit visit) noexcept {
    if (!reverse) {
        for (auto i = first; i < last; ++i) visit(i);
    } else {
        while (last > first) {
            auto begin = last - 1;
            while (begin > first && markers[begin - 1].time() == markers[last - 1].time()) --begin;
            for (auto i = begin; i < last; ++i) visit(i);
            last = begin;
        }
    }
}

} // namespace detail

class MarkerCrossings {
public:
    explicit MarkerCrossings(std::size_t capacity) : indices_(capacity) {}
    MarkerCrossings(const MarkerCrossings&) = default;
    MarkerCrossings& operator=(const MarkerCrossings&) = default;
    MarkerCrossings(MarkerCrossings&& other) noexcept { *this = std::move(other); }
    MarkerCrossings& operator=(MarkerCrossings&& other) noexcept {
        if (this != &other) {
            indices_ = std::move(other.indices_);
            owner_ = std::move(other.owner_);
            count_ = other.count_;
            required_ = other.required_;
            valid_ = other.valid_;
            other.count_ = other.required_ = 0;
            other.valid_ = false;
        }
        return *this;
    }
    std::size_t capacity() const noexcept { return indices_.size(); }
    // Exact required size of the most recent query, including capacity rejection.
    std::size_t required_capacity() const noexcept { return required_; }
    bool valid() const noexcept { return valid_; }
    std::size_t size() const noexcept { return valid_ ? count_ : 0; }
    // Pointers remain valid while a result (or its copy) retains the snapshot;
    // reusing this result invalidates its previous entries.
    const Marker* at(std::size_t index) const noexcept {
        return index < size() ? &(*owner_)[indices_[index]] : nullptr;
    }
private:
    friend class MarkerTrack;
    std::vector<std::size_t> indices_;
    std::shared_ptr<const std::vector<Marker>> owner_;
    std::size_t count_ = 0;
    std::size_t required_ = 0;
    bool valid_ = false;
};

class MarkerTrack {
public:
    MarkerTrack() = default;
    static Result<MarkerTrack> create(std::vector<Marker> markers) {
        for (const auto& marker : markers)
            if (marker.time() < Time::zero())
                return Result<MarkerTrack>::err(ErrorCode::InvalidArgument, "Negative Marker time.");
        std::stable_sort(markers.begin(), markers.end(), [](const auto& a, const auto& b) {
            return a.time() < b.time();
        });
        MarkerTrack track;
        track.markers_ = std::make_shared<const std::vector<Marker>>(std::move(markers));
        return Result<MarkerTrack>::ok(std::move(track));
    }
    const std::vector<Marker>& markers() const noexcept {
        static const std::vector<Marker> empty;
        return markers_ ? *markers_ : empty;
    }
    // Forward (from,to], reverse [to,from), equal endpoints empty.
    // Equal timestamps always retain authored order, even in reverse.
    Result<void> crossings(Time from, Time to, MarkerCrossings& output) const noexcept {
        if (from == to) return collect(0, 0, false, output);
        if (from < to) return collect(upper(from), upper(to), false, output);
        return collect(lower(to), lower(from), true, output);
    }
    // Activation and arriving wrap start use at(); turns use crossings only.
    // Delay holds and stationary advances do not cross any Marker.
    Result<void> at(Time time, MarkerCrossings& output) const noexcept {
        return collect(lower(time), upper(time), false, output);
    }
private:
    std::size_t lower(Time time) const noexcept { return detail::marker_lower(markers(), time); }
    std::size_t upper(Time time) const noexcept { return detail::marker_upper(markers(), time); }
    Result<void> collect(std::size_t first, std::size_t last, bool reverse,
                         MarkerCrossings& output) const noexcept {
        output.valid_ = false;
        output.count_ = 0;
        output.required_ = last - first;
        output.owner_.reset();
        if (output.required_ > output.capacity())
            return Result<void>::err(ErrorCode::EventCapacityExceeded, "Marker crossing capacity exceeded.");
        output.owner_ = markers_;
        detail::visit_marker_indices(markers(), first, last, reverse, [&](std::size_t index) {
            output.indices_[output.count_++] = index;
        });
        output.valid_ = true;
        return Result<void>::ok();
    }
    std::shared_ptr<const std::vector<Marker>> markers_;
};
} // namespace twink
