// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#pragma once

#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <ratio>
#include <type_traits>

#include <twink/math/config.hpp>
#include <twink/math/error.hpp>

namespace twink {

namespace detail {

// Converts signed/unsigned integer count * (num / den) toward zero into int64_t,
// rejecting overflow with ErrorCode::TimeOverflow.
Result<std::int64_t> checked_scale_int_to_i64(bool negative,
                                              std::uint64_t magnitude,
                                              std::uint64_t num,
                                              std::uint64_t den) noexcept;

// Exact quotient and remainder of elapsed * segments / duration. Caller
// supplies 0 <= elapsed < duration and a positive segment count.
struct UniformSegmentPosition {
    std::uint64_t index;
    std::uint64_t remainder;
};
UniformSegmentPosition uniform_segment_position(std::uint64_t elapsed,
                                                std::uint64_t segments,
                                                std::uint64_t duration) noexcept;

// Converts a floating-point duration count scaled by (num / den) toward zero
// into int64_t, rejecting non-finite and out-of-range values before cast.
Result<std::int64_t> checked_scale_float_to_i64(long double count,
                                                std::uint64_t num,
                                                std::uint64_t den) noexcept;

} // namespace detail

// Canonical signed 64-bit nanosecond timestamp relative to an origin.
// Precision is 1 ns; range is [INT64_MIN, INT64_MAX] nanoseconds (~ +/-292.47 years).
// Chrono conversions round toward zero and reject non-finite or out-of-range inputs.
class Time {
public:
    constexpr Time() noexcept = default;

    static constexpr Time zero() noexcept { return Time(0); }
    static constexpr Time min() noexcept { return Time(std::numeric_limits<std::int64_t>::min()); }
    static constexpr Time max() noexcept { return Time(std::numeric_limits<std::int64_t>::max()); }
    static constexpr Time from_nanoseconds(std::int64_t ns) noexcept { return Time(ns); }

    template <typename Rep, typename Period>
    static Result<Time> from_chrono(std::chrono::duration<Rep, Period> duration) noexcept {
        using Ratio = std::ratio_divide<Period, std::nano>;
        static_assert(Ratio::num > 0 && Ratio::den > 0, "Chrono period must be positive.");

        if constexpr (std::is_floating_point_v<Rep>) {
            const auto ns = detail::checked_scale_float_to_i64(
                static_cast<long double>(duration.count()),
                static_cast<std::uint64_t>(Ratio::num),
                static_cast<std::uint64_t>(Ratio::den));
            if (!ns) {
                return Result<Time>::err(ns.error());
            }
            return Result<Time>::ok(Time(ns.value()));
        } else {
            static_assert(std::is_integral_v<Rep>, "Unsupported chrono duration representation.");
            const auto count = duration.count();
            bool negative = false;
            std::uint64_t magnitude = 0;
            if constexpr (std::is_signed_v<Rep>) {
                if (count < 0) {
                    negative = true;
                    magnitude = 0ULL - static_cast<std::uint64_t>(static_cast<std::int64_t>(count));
                } else {
                    magnitude = static_cast<std::uint64_t>(count);
                }
            } else {
                magnitude = static_cast<std::uint64_t>(count);
            }
            const auto ns = detail::checked_scale_int_to_i64(
                negative,
                magnitude,
                static_cast<std::uint64_t>(Ratio::num),
                static_cast<std::uint64_t>(Ratio::den));
            if (!ns) {
                return Result<Time>::err(ns.error());
            }
            return Result<Time>::ok(Time(ns.value()));
        }
    }

    static Result<Time> from_seconds(double seconds) noexcept {
        return from_chrono(std::chrono::duration<double>(seconds));
    }

    constexpr std::int64_t nanoseconds() const noexcept { return ns_; }
    constexpr double to_seconds() const noexcept { return static_cast<double>(ns_) * 1e-9; }
    constexpr std::chrono::nanoseconds to_chrono() const noexcept {
        return std::chrono::nanoseconds(ns_);
    }

    constexpr bool operator==(Time other) const noexcept { return ns_ == other.ns_; }
    constexpr bool operator!=(Time other) const noexcept { return ns_ != other.ns_; }
    constexpr bool operator<(Time other) const noexcept { return ns_ < other.ns_; }
    constexpr bool operator<=(Time other) const noexcept { return ns_ <= other.ns_; }
    constexpr bool operator>(Time other) const noexcept { return ns_ > other.ns_; }
    constexpr bool operator>=(Time other) const noexcept { return ns_ >= other.ns_; }

private:
    explicit constexpr Time(std::int64_t ns) noexcept : ns_(ns) {}

    std::int64_t ns_ = 0;
};

// Nonnegative canonical nanosecond duration in [0, INT64_MAX].
// Rejects negative inputs (including negative sub-nanosecond inputs before truncation).
class Duration {
public:
    constexpr Duration() noexcept = default;

    static constexpr Duration zero() noexcept { return Duration(0); }
    static constexpr Duration max() noexcept { return Duration(std::numeric_limits<std::int64_t>::max()); }

    static Result<Duration> from_nanoseconds(std::int64_t ns) noexcept {
        if (ns < 0) {
            return Result<Duration>::err(ErrorCode::NegativeDuration, "Duration must be nonnegative.");
        }
        return Result<Duration>::ok(Duration(ns));
    }

    template <typename Rep, typename Period>
    static Result<Duration> from_chrono(std::chrono::duration<Rep, Period> duration) noexcept {
        if constexpr (std::is_floating_point_v<Rep>) {
            if (!std::isfinite(duration.count())) {
                return Result<Duration>::err(ErrorCode::NonFiniteValue, "Duration must be finite.");
            }
            if (duration.count() < static_cast<Rep>(0)) {
                return Result<Duration>::err(ErrorCode::NegativeDuration, "Duration must be nonnegative.");
            }
        } else if constexpr (std::is_signed_v<Rep>) {
            if (duration.count() < static_cast<Rep>(0)) {
                return Result<Duration>::err(ErrorCode::NegativeDuration, "Duration must be nonnegative.");
            }
        }

        const auto time = Time::from_chrono(duration);
        if (!time) {
            return Result<Duration>::err(time.error());
        }
        return from_nanoseconds(time.value().nanoseconds());
    }

    static Result<Duration> from_seconds(double seconds) noexcept {
        return from_chrono(std::chrono::duration<double>(seconds));
    }

    constexpr std::int64_t nanoseconds() const noexcept { return ns_; }
    constexpr Time as_time() const noexcept { return Time::from_nanoseconds(ns_); }
    constexpr double to_seconds() const noexcept { return static_cast<double>(ns_) * 1e-9; }
    constexpr std::chrono::nanoseconds to_chrono() const noexcept {
        return std::chrono::nanoseconds(ns_);
    }

    constexpr bool operator==(Duration other) const noexcept { return ns_ == other.ns_; }
    constexpr bool operator!=(Duration other) const noexcept { return ns_ != other.ns_; }
    constexpr bool operator<(Duration other) const noexcept { return ns_ < other.ns_; }
    constexpr bool operator<=(Duration other) const noexcept { return ns_ <= other.ns_; }
    constexpr bool operator>(Duration other) const noexcept { return ns_ > other.ns_; }
    constexpr bool operator>=(Duration other) const noexcept { return ns_ >= other.ns_; }

private:
    explicit constexpr Duration(std::int64_t ns) noexcept : ns_(ns) {}

    std::int64_t ns_ = 0;
};

Result<Time> checked_add(Time a, Time b) noexcept;
Result<Time> checked_sub(Time a, Time b) noexcept;
Result<Time> checked_neg(Time a) noexcept;
Result<Duration> checked_add(Duration a, Duration b) noexcept;
Result<Time> checked_add(Time a, Duration b) noexcept;
Result<Time> checked_sub(Time a, Duration b) noexcept;

// Checked signed 64-bit Q31.32 fixed-point playback rate (32 fractional bits).
// Converts finite floating-point rates toward zero. Zero is allowed; nonzero
// rates that quantize to zero are rejected.
class FixedRate {
public:
    static constexpr int kFractionBits = 32;
    static constexpr std::uint64_t kUnit = std::uint64_t{1} << kFractionBits;

    constexpr FixedRate() noexcept = default;

    static constexpr FixedRate zero() noexcept { return FixedRate(0); }
    static constexpr FixedRate one() noexcept {
        return FixedRate(static_cast<std::int64_t>(kUnit));
    }
    static constexpr FixedRate negative_one() noexcept {
        return FixedRate(-static_cast<std::int64_t>(kUnit));
    }
    static constexpr FixedRate from_raw(std::int64_t raw) noexcept { return FixedRate(raw); }

    static Result<FixedRate> from_double(double rate) noexcept;

    constexpr std::int64_t raw() const noexcept { return raw_; }
    constexpr double to_double() const noexcept {
        return static_cast<double>(raw_) / static_cast<double>(kUnit);
    }

    constexpr bool is_zero() const noexcept { return raw_ == 0; }
    constexpr bool is_positive() const noexcept { return raw_ > 0; }
    constexpr bool is_negative() const noexcept { return raw_ < 0; }

    Result<FixedRate> negated() const noexcept;

    constexpr bool operator==(FixedRate other) const noexcept { return raw_ == other.raw_; }
    constexpr bool operator!=(FixedRate other) const noexcept { return raw_ != other.raw_; }
    constexpr bool operator<(FixedRate other) const noexcept { return raw_ < other.raw_; }
    constexpr bool operator<=(FixedRate other) const noexcept { return raw_ <= other.raw_; }
    constexpr bool operator>(FixedRate other) const noexcept { return raw_ > other.raw_; }
    constexpr bool operator>=(FixedRate other) const noexcept { return raw_ >= other.raw_; }

private:
    explicit constexpr FixedRate(std::int64_t raw) noexcept : raw_(raw) {}

    std::int64_t raw_ = 0;
};

struct ScaledStep {
    Time whole_delta = Time::zero();
    std::uint32_t remainder = 0;
};

// Exact scaled coordinate representing whole.nanoseconds() + remainder / 2^32
// using Euclidean division (whole is floor, remainder is in [0, 2^32 - 1]).
struct ScaledCoordinate {
    Time whole = Time::zero();
    std::uint32_t remainder = 0;

    constexpr void reset_remainder() noexcept { remainder = 0; }

    constexpr bool operator==(const ScaledCoordinate& other) const noexcept {
        return whole == other.whole && remainder == other.remainder;
    }
    constexpr bool operator!=(const ScaledCoordinate& other) const noexcept {
        return !(*this == other);
    }
};

Result<ScaledStep> scale_step(Duration delta, FixedRate rate, std::uint32_t carry = 0) noexcept;
Result<ScaledStep> scale_step(Time delta, FixedRate rate, std::uint32_t carry = 0) noexcept;

// Advances coord atomically by delta * rate with Euclidean fractional carry.
// On overflow or negative delta, returns an error without mutating coord.
Result<void> advance_coordinate(ScaledCoordinate& coord, Duration delta, FixedRate rate) noexcept;
Result<void> advance_coordinate(ScaledCoordinate& coord, Time delta, FixedRate rate) noexcept;

} // namespace twink
