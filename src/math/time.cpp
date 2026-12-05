// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#include <twink/math/time.hpp>

#include <cmath>
#include <cstdint>
#include <limits>

namespace twink {
namespace {

struct Uint128 {
    std::uint64_t hi = 0;
    std::uint64_t lo = 0;
};

struct SignedMagnitude {
    bool negative = false;
    std::uint64_t magnitude = 0;
};

constexpr std::uint64_t kInt64MaxU64 = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
constexpr std::uint64_t kInt64MinMagU64 = kInt64MaxU64 + 1ULL;

Uint128 mul_u64(std::uint64_t a, std::uint64_t b) noexcept {
    const std::uint64_t a_lo = a & 0xFFFFFFFFULL;
    const std::uint64_t a_hi = a >> 32;
    const std::uint64_t b_lo = b & 0xFFFFFFFFULL;
    const std::uint64_t b_hi = b >> 32;

    const std::uint64_t p0 = a_lo * b_lo;
    const std::uint64_t p1 = a_lo * b_hi;
    const std::uint64_t p2 = a_hi * b_lo;
    const std::uint64_t p3 = a_hi * b_hi;

    const std::uint64_t mid = (p0 >> 32) + (p1 & 0xFFFFFFFFULL) + (p2 & 0xFFFFFFFFULL);
    const std::uint64_t lo = (p0 & 0xFFFFFFFFULL) | (mid << 32);
    const std::uint64_t hi = p3 + (p1 >> 32) + (p2 >> 32) + (mid >> 32);
    return Uint128{hi, lo};
}

Uint128 add_u128_u64(Uint128 value, std::uint64_t addend) noexcept {
    const std::uint64_t lo = value.lo + addend;
    const std::uint64_t carry = (lo < value.lo) ? 1ULL : 0ULL;
    return Uint128{value.hi + carry, lo};
}

Uint128 sub_u128_u64(Uint128 value, std::uint64_t subtrahend) noexcept {
    const std::uint64_t borrow = (value.lo < subtrahend) ? 1ULL : 0ULL;
    return Uint128{value.hi - borrow, value.lo - subtrahend};
}

Result<std::uint64_t> div_u128_by_u64(Uint128 dividend, std::uint64_t divisor,
                                      std::uint64_t* remainder_out = nullptr) noexcept {
    if (divisor == 0) {
        return Result<std::uint64_t>::err(ErrorCode::InvalidArgument, "Division by zero.");
    }
    if (dividend.hi >= divisor) {
        return Result<std::uint64_t>::err(ErrorCode::TimeOverflow, "Quotient exceeds 64-bit unsigned range.");
    }

    std::uint64_t quotient = 0;
    std::uint64_t remainder = dividend.hi;
    for (int bit_index = 63; bit_index >= 0; --bit_index) {
        const std::uint64_t next_bit = (dividend.lo >> bit_index) & 1ULL;
        const bool high_bit = (remainder >> 63) != 0;
        remainder = (remainder << 1) | next_bit;
        if (high_bit || remainder >= divisor) {
            remainder -= divisor;
            quotient |= (std::uint64_t{1} << bit_index);
        }
    }
    if (remainder_out) *remainder_out = remainder;
    return Result<std::uint64_t>::ok(quotient);
}

Result<std::int64_t> signed_from_magnitude(SignedMagnitude value) noexcept {
    if (!value.negative) {
        if (value.magnitude > kInt64MaxU64) {
            return Result<std::int64_t>::err(ErrorCode::TimeOverflow, "Positive time exceeds INT64_MAX.");
        }
        return Result<std::int64_t>::ok(static_cast<std::int64_t>(value.magnitude));
    }
    if (value.magnitude > kInt64MinMagU64) {
        return Result<std::int64_t>::err(ErrorCode::TimeOverflow, "Negative time is below INT64_MIN.");
    }
    if (value.magnitude == kInt64MinMagU64) {
        return Result<std::int64_t>::ok(std::numeric_limits<std::int64_t>::min());
    }
    return Result<std::int64_t>::ok(-static_cast<std::int64_t>(value.magnitude));
}

struct SignedQuotientStep {
    SignedMagnitude whole{};
    std::uint32_t remainder = 0;
};

// Computes exact Euclidean division of (delta * rate.raw() + carry) by 2^32.
// Result satisfies: delta * rate.raw() + carry == (+/-magnitude) * 2^32 + remainder,
// with 0 <= remainder < 2^32.
Result<SignedQuotientStep> compute_euclidean_scaled_step(std::uint64_t delta_ns,
                                                         FixedRate rate,
                                                         std::uint32_t carry) noexcept {
    const std::int64_t raw = rate.raw();
    if (delta_ns == 0 || raw == 0) {
        return Result<SignedQuotientStep>::ok(SignedQuotientStep{SignedMagnitude{false, 0}, carry});
    }

    const bool rate_neg = raw < 0;
    const std::uint64_t rate_mag =
        rate_neg ? (0ULL - static_cast<std::uint64_t>(raw)) : static_cast<std::uint64_t>(raw);
    const Uint128 prod = mul_u64(delta_ns, rate_mag);

    if (!rate_neg) {
        const Uint128 sum = add_u128_u64(prod, static_cast<std::uint64_t>(carry));
        if ((sum.hi >> 32) != 0) {
            return Result<SignedQuotientStep>::err(ErrorCode::TimeOverflow,
                                                   "Scaled step overflows 64-bit nanoseconds.");
        }
        const std::uint64_t whole_mag = (sum.hi << 32) | (sum.lo >> 32);
        const std::uint32_t rem = static_cast<std::uint32_t>(sum.lo & 0xFFFFFFFFULL);
        return Result<SignedQuotientStep>::ok(SignedQuotientStep{SignedMagnitude{false, whole_mag}, rem});
    }

    // Negative rate: compute Euclidean division of (-prod + carry) by 2^32.
    if (prod.hi == 0 && prod.lo <= static_cast<std::uint64_t>(carry)) {
        const std::uint32_t rem = static_cast<std::uint32_t>(static_cast<std::uint64_t>(carry) - prod.lo);
        return Result<SignedQuotientStep>::ok(SignedQuotientStep{SignedMagnitude{false, 0}, rem});
    }

    const Uint128 net_neg = sub_u128_u64(prod, static_cast<std::uint64_t>(carry));
    if ((net_neg.hi >> 32) != 0) {
        return Result<SignedQuotientStep>::err(ErrorCode::TimeOverflow,
                                               "Negative scaled step overflows 64-bit nanoseconds.");
    }
    std::uint64_t q_mag = (net_neg.hi << 32) | (net_neg.lo >> 32);
    const std::uint32_t r_neg = static_cast<std::uint32_t>(net_neg.lo & 0xFFFFFFFFULL);
    if (r_neg == 0) {
        return Result<SignedQuotientStep>::ok(SignedQuotientStep{SignedMagnitude{true, q_mag}, 0});
    }
    if (q_mag == std::numeric_limits<std::uint64_t>::max()) {
        return Result<SignedQuotientStep>::err(ErrorCode::TimeOverflow,
                                               "Negative scaled step overflows 64-bit nanoseconds.");
    }
    ++q_mag;
    const std::uint32_t rem = static_cast<std::uint32_t>((std::uint64_t{1} << 32) - r_neg);
    return Result<SignedQuotientStep>::ok(SignedQuotientStep{SignedMagnitude{true, q_mag}, rem});
}

Result<std::int64_t> checked_add_i64_signed_u64(std::int64_t base, SignedMagnitude step) noexcept {
    if (!step.negative) {
        const std::uint64_t room = kInt64MaxU64 - static_cast<std::uint64_t>(base);
        if (step.magnitude > room) {
            return Result<std::int64_t>::err(ErrorCode::TimeOverflow, "Coordinate addition overflow.");
        }
        return Result<std::int64_t>::ok(
            static_cast<std::int64_t>(static_cast<std::uint64_t>(base) + step.magnitude));
    }

    const std::uint64_t room = static_cast<std::uint64_t>(base) - kInt64MinMagU64;
    if (step.magnitude > room) {
        return Result<std::int64_t>::err(ErrorCode::TimeOverflow, "Coordinate subtraction underflow.");
    }
    return Result<std::int64_t>::ok(
        static_cast<std::int64_t>(static_cast<std::uint64_t>(base) - step.magnitude));
}

} // namespace

namespace detail {

UniformSegmentPosition uniform_segment_position(std::uint64_t elapsed,
                                                std::uint64_t segments,
                                                std::uint64_t duration) noexcept {
    const auto product = mul_u64(elapsed, segments);
    if (product.hi == 0) {
        return {product.lo / duration, product.lo % duration};
    }
    std::uint64_t remainder = 0;
    // elapsed < duration implies the quotient is strictly less than segments.
    const auto quotient = div_u128_by_u64(product, duration, &remainder);
    return {quotient.value(), remainder};
}

Result<std::int64_t> checked_scale_int_to_i64(bool negative,
                                              std::uint64_t magnitude,
                                              std::uint64_t num,
                                              std::uint64_t den) noexcept {
    if (den == 0) {
        return Result<std::int64_t>::err(ErrorCode::InvalidArgument, "Denominator must be nonzero.");
    }
    if (magnitude == 0 || num == 0) {
        return Result<std::int64_t>::ok(0);
    }
    const Uint128 product = mul_u64(magnitude, num);
    const auto quotient = div_u128_by_u64(product, den);
    if (!quotient) {
        return Result<std::int64_t>::err(quotient.error());
    }
    return signed_from_magnitude(SignedMagnitude{negative, quotient.value()});
}

Result<std::int64_t> checked_scale_float_to_i64(long double count,
                                                std::uint64_t num,
                                                std::uint64_t den) noexcept {
    if (!std::isfinite(count)) {
        return Result<std::int64_t>::err(ErrorCode::NonFiniteValue, "Time input must be finite.");
    }
    if (den == 0) {
        return Result<std::int64_t>::err(ErrorCode::InvalidArgument, "Denominator must be nonzero.");
    }
    const long double scaled =
        (count * static_cast<long double>(num)) / static_cast<long double>(den);
    if (!std::isfinite(scaled)) {
        return Result<std::int64_t>::err(ErrorCode::TimeOverflow, "Scaled floating-point time overflow.");
    }
    const long double truncated = std::trunc(scaled);
    constexpr long double kMinI64 = -9223372036854775808.0L;
    constexpr long double kMaxBoundI64 = 9223372036854775808.0L;
    if (truncated < kMinI64 || truncated >= kMaxBoundI64) {
        return Result<std::int64_t>::err(ErrorCode::TimeOverflow, "Floating-point time exceeds 64-bit nanosecond range.");
    }
    return Result<std::int64_t>::ok(static_cast<std::int64_t>(truncated));
}

} // namespace detail

Result<Time> checked_add(Time a, Time b) noexcept {
    const std::int64_t lhs = a.nanoseconds();
    const std::int64_t rhs = b.nanoseconds();
    if (rhs > 0 && lhs > std::numeric_limits<std::int64_t>::max() - rhs) {
        return Result<Time>::err(ErrorCode::TimeOverflow, "Time addition overflow.");
    }
    if (rhs < 0 && lhs < std::numeric_limits<std::int64_t>::min() - rhs) {
        return Result<Time>::err(ErrorCode::TimeOverflow, "Time addition underflow.");
    }
    return Result<Time>::ok(Time::from_nanoseconds(lhs + rhs));
}

Result<Time> checked_sub(Time a, Time b) noexcept {
    const std::int64_t lhs = a.nanoseconds();
    const std::int64_t rhs = b.nanoseconds();
    if (rhs < 0 && lhs > std::numeric_limits<std::int64_t>::max() + rhs) {
        return Result<Time>::err(ErrorCode::TimeOverflow, "Time subtraction overflow.");
    }
    if (rhs > 0 && lhs < std::numeric_limits<std::int64_t>::min() + rhs) {
        return Result<Time>::err(ErrorCode::TimeOverflow, "Time subtraction underflow.");
    }
    return Result<Time>::ok(Time::from_nanoseconds(lhs - rhs));
}

Result<Time> checked_neg(Time a) noexcept {
    if (a == Time::min()) {
        return Result<Time>::err(ErrorCode::TimeOverflow, "Cannot negate Time::min().");
    }
    return Result<Time>::ok(Time::from_nanoseconds(-a.nanoseconds()));
}

Result<Duration> checked_add(Duration a, Duration b) noexcept {
    const auto sum = checked_add(a.as_time(), b.as_time());
    if (!sum) {
        return Result<Duration>::err(sum.error());
    }
    return Duration::from_nanoseconds(sum.value().nanoseconds());
}

Result<Time> checked_add(Time a, Duration b) noexcept {
    return checked_add(a, b.as_time());
}

Result<Time> checked_sub(Time a, Duration b) noexcept {
    return checked_sub(a, b.as_time());
}

Result<FixedRate> FixedRate::from_double(double rate) noexcept {
    if (!std::isfinite(rate)) {
        return Result<FixedRate>::err(ErrorCode::NonFiniteValue, "Playback rate must be finite.");
    }
    if (rate == 0.0) {
        return Result<FixedRate>::ok(FixedRate::zero());
    }
    const double scaled = std::ldexp(rate, kFractionBits);
    constexpr double kMinI64 = -9223372036854775808.0;
    constexpr double kMaxBoundI64 = 9223372036854775808.0;
    if (!std::isfinite(scaled) || scaled < kMinI64 || scaled >= kMaxBoundI64) {
        return Result<FixedRate>::err(ErrorCode::RateOutOfRange, "Playback rate exceeds Q31.32 range.");
    }
    const std::int64_t raw = static_cast<std::int64_t>(std::trunc(scaled));
    if (raw == 0) {
        return Result<FixedRate>::err(ErrorCode::RateQuantizedToZero,
                                      "Nonzero playback rate quantized to zero in Q31.32.");
    }
    return Result<FixedRate>::ok(FixedRate(raw));
}

Result<FixedRate> FixedRate::negated() const noexcept {
    if (raw_ == std::numeric_limits<std::int64_t>::min()) {
        return Result<FixedRate>::err(ErrorCode::RateOutOfRange, "Cannot negate minimum Q31.32 rate.");
    }
    return Result<FixedRate>::ok(FixedRate(-raw_));
}

Result<ScaledStep> scale_step(Duration delta, FixedRate rate, std::uint32_t carry) noexcept {
    const auto step = compute_euclidean_scaled_step(static_cast<std::uint64_t>(delta.nanoseconds()), rate, carry);
    if (!step) {
        return Result<ScaledStep>::err(step.error());
    }
    const auto signed_whole = signed_from_magnitude(step.value().whole);
    if (!signed_whole) {
        return Result<ScaledStep>::err(signed_whole.error());
    }
    return Result<ScaledStep>::ok(ScaledStep{Time::from_nanoseconds(signed_whole.value()), step.value().remainder});
}

Result<ScaledStep> scale_step(Time delta, FixedRate rate, std::uint32_t carry) noexcept {
    if (delta.nanoseconds() < 0) {
        return Result<ScaledStep>::err(ErrorCode::NegativeDelta, "Advance delta must be nonnegative.");
    }
    return scale_step(Duration::from_nanoseconds(delta.nanoseconds()).value(), rate, carry);
}

Result<void> advance_coordinate(ScaledCoordinate& coord, Duration delta, FixedRate rate) noexcept {
    const auto step = compute_euclidean_scaled_step(
        static_cast<std::uint64_t>(delta.nanoseconds()), rate, coord.remainder);
    if (!step) {
        return Result<void>::err(step.error());
    }
    const auto next_whole = checked_add_i64_signed_u64(coord.whole.nanoseconds(), step.value().whole);
    if (!next_whole) {
        return Result<void>::err(next_whole.error());
    }
    coord.whole = Time::from_nanoseconds(next_whole.value());
    coord.remainder = step.value().remainder;
    return Result<void>::ok();
}

Result<void> advance_coordinate(ScaledCoordinate& coord, Time delta, FixedRate rate) noexcept {
    if (delta.nanoseconds() < 0) {
        return Result<void>::err(ErrorCode::NegativeDelta, "Advance delta must be nonnegative.");
    }
    return advance_coordinate(coord, Duration::from_nanoseconds(delta.nanoseconds()).value(), rate);
}

} // namespace twink
