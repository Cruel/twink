// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#pragma once

#include <cstddef>
#include <memory>
#include <type_traits>
#include <utility>
#include <vector>

#include <twink/evaluation/sample.hpp>
#include <twink/math/curve.hpp>
#include <twink/math/time.hpp>

namespace twink {

enum class WaypointInterpolation { Linear, CatmullRom };

// Immutable, seekable equal-time waypoint definition. Segment selection uses
// exact canonical integer quotient/remainder, even when the duration is not
// divisible by the number of segments. Timing is not arc-length based.
template <typename T, typename Policy = LinearInterpolation>
class WaypointPath {
public:
    using value_type = T;
    using policy_type = Policy;

    WaypointPath(const WaypointPath&) noexcept = default;
    WaypointPath& operator=(const WaypointPath&) noexcept = default;

    static Result<WaypointPath> create(std::vector<T> points, Duration duration,
                                       WaypointInterpolation mode = WaypointInterpolation::Linear,
                                       Policy policy = Policy{}) {
        if (points.empty()) {
            return Result<WaypointPath>::err(ErrorCode::InvalidDefinition, "Waypoint Path requires a point.");
        }
        if (mode != WaypointInterpolation::Linear && mode != WaypointInterpolation::CatmullRom) {
            return Result<WaypointPath>::err(ErrorCode::InvalidArgument, "Invalid waypoint interpolation.");
        }
        if (points.size() > 1 && duration == Duration::zero()) {
            return Result<WaypointPath>::err(ErrorCode::InvalidArgument, "A multi-point path requires positive duration.");
        }
        for (const auto& point : std::as_const(points)) {
            const auto valid = detail::validate_policy_value(policy, point);
            if (!valid) return Result<WaypointPath>::err(valid.error());
            if (!detail::valid_curve_value(point)) {
                return Result<WaypointPath>::err(ErrorCode::NonFiniteValue, "Waypoint coordinates must be finite.");
            }
        }
        std::vector<HermiteSegment<T>> curves;
        const bool cubic = mode == WaypointInterpolation::CatmullRom && points.size() >= 3;
        if (points.size() > 1 && std::is_same_v<Policy, DiscreteInterpolation>) {
            return Result<WaypointPath>::err(ErrorCode::UnsupportedPolicy, "Waypoint interpolation must be continuous.");
        }
        if (cubic) {
            if constexpr (!CurveTraits<T>::supported) {
                return Result<WaypointPath>::err(ErrorCode::UnsupportedPolicy, "Catmull-Rom requires a curve-capable value.");
            } else {
                curves.reserve(points.size() - 1);
                for (std::size_t i = 0; i + 1 < points.size(); ++i) {
                    const auto& p0 = points[i == 0 ? i : i - 1];
                    const auto& p3 = points[i + 2 < points.size() ? i + 2 : i + 1];
                    auto curve = HermiteSegment<T>::catmull_rom(p0, points[i], points[i + 1], p3);
                    if (!curve) return Result<WaypointPath>::err(curve.error());
                    curves.push_back(std::move(curve).value());
                }
            }
        } else {
            for (std::size_t i = 0; i + 1 < points.size(); ++i) {
                const T& from = points[i];
                const T& to = points[i + 1];
                const auto valid = detail::validate_policy_pair(policy, from, to);
                if (!valid) return Result<WaypointPath>::err(valid.error());
            }
        }
        return Result<WaypointPath>::ok(WaypointPath(std::make_shared<const Data>(
            Data{std::move(points), duration, mode, std::move(policy), std::move(curves)})));
    }

    Duration duration() const noexcept { return data_->duration; }
    const std::vector<T>& points() const noexcept { return data_->points; }
    WaypointInterpolation mode() const noexcept { return data_->mode; }
    const Policy& policy() const noexcept { return data_->policy; }
    const HermiteSegment<T>* prepared_segment(std::size_t left_index) const noexcept {
        return left_index < data_->curves.size() ? &data_->curves[left_index] : nullptr;
    }

    // Hold endpoints outside the definition interval. A single waypoint is
    // constant for every timestamp, including a zero-duration definition.
    Sample<T> sample(Time local_time) const noexcept {
        if (points().size() == 1 || local_time <= Time::zero()) {
            return Sample<T>::present(points().front());
        }
        if (local_time >= duration().as_time()) {
            return Sample<T>::present(points().back());
        }
        const auto position = detail::uniform_segment_position(
            static_cast<std::uint64_t>(local_time.nanoseconds()),
            static_cast<std::uint64_t>(points().size() - 1),
            static_cast<std::uint64_t>(duration().nanoseconds()));
        const auto i = static_cast<std::size_t>(position.index);
        if (position.remainder == 0) {
            return Sample<T>::present(points()[i]);
        }
        const auto progress = static_cast<double>(position.remainder) /
                              static_cast<double>(duration().nanoseconds());
        const auto* curve = prepared_segment(i);
        if (curve) {
            auto value = curve->sample(progress);
            return value ? Sample<T>::present(std::move(value).value()) : Sample<T>::failure(value.error());
        }
        const T& from = points()[i];
        const T& to = points()[i + 1];
        auto value = detail::invoke_policy_interpolate(data_->policy, from, to, progress);
        return value ? Sample<T>::present(std::move(value).value()) : Sample<T>::failure(value.error());
    }

private:
    struct Data {
        std::vector<T> points;
        Duration duration;
        WaypointInterpolation mode;
        Policy policy;
        std::vector<HermiteSegment<T>> curves;
    };

    explicit WaypointPath(std::shared_ptr<const Data> data) noexcept : data_(std::move(data)) {}
    std::shared_ptr<const Data> data_;
};

} // namespace twink
