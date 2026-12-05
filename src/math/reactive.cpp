// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#include <twink/math/reactive.hpp>

namespace twink::detail {

namespace {

// 1 - (1 + phase) * exp(-phase), without cancelling the quadratic term
// for short steps. The Taylor polynomial is used for phase <= 0.001.
long double critical_progress(long double phase, long double decay) noexcept {
    if (phase <= 0.001L) {
        return phase * phase *
            (0.5L + phase * (-1.0L / 3 + phase * (0.125L + phase * (-1.0L / 30 + phase / 144))));
    }
    return -std::expm1(-phase) - phase * decay;
}

// 1 - sin(x)/x and 1 - (1 - exp(-x))/x for short steps. Keeping the
// small differences separate preserves the initial acceleration from rest.
long double sinc_loss(long double x, long double sinc) noexcept {
    if (std::abs(x) <= 0.001L) {
        const long double square = x * x;
        return square * (1.0L / 6 - square * (1.0L / 120 - square / 5040));
    }
    return 1 - sinc;
}

long double exponential_average_loss(long double x, long double average) noexcept {
    if (x <= 0.001L) {
        return x * (0.5L + x * (-1.0L / 6 + x * (1.0L / 24 + x * (-1.0L / 120 + x / 720))));
    }
    return 1 - average;
}

constexpr MotionStep fully_decayed{0, 1, 0, 0, 0};

struct Decay {
    long double weight;
    long double remaining = 1;
};

Decay motion_decay(long double phase) noexcept {
    const auto weight = std::exp(-phase);
    if (weight >= std::numeric_limits<long double>::min()) {
        return {weight};
    }
    // Keep decay applied to the coefficients normal as long as the full
    // result could still be representable after scaling by the initial state.
    const auto quarter = std::exp(-phase * 0.25L);
    return quarter < std::numeric_limits<long double>::min() ? Decay{0} : Decay{quarter, quarter};
}

MotionStep wide_angle_step(long double seconds, long double frequency, long double ratio,
                           long double oscillation_factor, Decay decay) noexcept {
    // Preserve a finite trigonometric argument when long double has the range
    // of double. The canonical delta bounds the number of doublings.
    int exponent = 0;
    const long double fraction = std::frexp(seconds, &exponent);
    const long double angle = (frequency * oscillation_factor) * fraction;
    long double sine = std::sin(angle);
    long double cosine = std::cos(angle);
    for (int i = 0; i < exponent; ++i) {
        const long double next_cosine = cosine * cosine - sine * sine;
        sine = 2 * sine * cosine;
        cosine = next_cosine;
    }

    const long double scaled_sine = decay.weight * sine / oscillation_factor;
    const long double correction = ratio * scaled_sine;
    const long double retained = decay.weight * cosine + correction;
    return {retained, 1 - retained, scaled_sine / frequency, -frequency * scaled_sine,
            decay.weight * cosine - correction, decay.remaining};
}

MotionStep underdamped_step(long double seconds, long double frequency,
                            long double ratio) noexcept {
    const long double decay_phase = (frequency * ratio) * seconds;
    const auto damping = motion_decay(decay_phase);
    const long double decay = damping.weight;
    if (decay == 0) {
        return fully_decayed;
    }

    const long double oscillation_factor = std::sqrt((1 - ratio) * (1 + ratio));
    const long double angle = (frequency * oscillation_factor) * seconds;
    if (!std::isfinite(angle)) {
        return wide_angle_step(seconds, frequency, ratio, oscillation_factor, damping);
    }
    const long double sinc = angle == 0 ? 1 : std::sin(angle) / angle;
    const long double half_sine = std::sin(angle / 2);
    const long double damped_cosine = decay * std::cos(angle);
    const long double correction = decay * decay_phase * sinc;
    const long double damped_time = seconds * decay * sinc;
    return {
        damped_cosine + correction,
        critical_progress(decay_phase, decay)
            + decay * (2 * half_sine * half_sine + decay_phase * sinc_loss(angle, sinc)),
        damped_time,
        -frequency * (damped_time * frequency),
        damped_cosine - correction,
        damping.remaining,
    };
}

MotionStep overdamped_step(long double seconds, long double frequency, long double ratio) noexcept {
    // The slow root uses the reciprocal of the fast root's magnitude in
    // frequency units. Subtracting the two large terms would erase it.
    const long double root = ratio < 2
        ? std::sqrt((ratio - 1) * (ratio + 1))
        : ratio * std::sqrt(1 - (1 / ratio) * (1 / ratio));
    const long double inverse_fast = (1 / ratio) / (1 + root / ratio);
    const long double phase = seconds * frequency;
    const long double slow_phase = std::isfinite(phase)
        ? phase * inverse_fast
        : (frequency * inverse_fast) * seconds;
    const auto damping = motion_decay(slow_phase);
    const long double slow_decay = damping.weight;
    if (slow_decay == 0) {
        return fully_decayed;
    }

    const long double gap = 2 * (phase * root);
    const long double gap_progress = -std::expm1(-gap);
    const long double gap_average = gap == 0 ? 1 : gap_progress / gap;
    const long double correction = slow_decay * slow_phase * gap_average;
    const long double damped_phase = gap <= 1
        ? (slow_decay * seconds * gap_average) * frequency
        : (slow_decay * gap_progress / root) * 0.5L;
    return {
        slow_decay + correction,
        critical_progress(slow_phase, slow_decay)
            + slow_decay * slow_phase * exponential_average_loss(gap, gap_average),
        gap <= 1 ? slow_decay * seconds * gap_average : damped_phase / frequency,
        -frequency * damped_phase,
        slow_decay * std::exp(-gap) - correction,
        damping.remaining,
    };
}

} // namespace

MotionStep critical_step(long double seconds, long double phase) noexcept {
    const auto damping = motion_decay(phase);
    const long double decay = damping.weight;
    if (decay == 0) {
        return fully_decayed;
    }

    const long double damped_phase = phase * decay;
    return {
        decay + damped_phase,
        critical_progress(phase, decay),
        seconds * decay,
        -(phase / seconds) * damped_phase,
        decay - damped_phase,
        damping.remaining,
    };
}

MotionStep spring_step(long double seconds, long double frequency, long double damping_ratio) noexcept {
    if (damping_ratio < 1) {
        return underdamped_step(seconds, frequency, damping_ratio);
    }
    if (damping_ratio > 1) {
        return overdamped_step(seconds, frequency, damping_ratio);
    }
    return critical_step(seconds, seconds * frequency);
}

} // namespace twink::detail
