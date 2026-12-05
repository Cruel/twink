// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#include <twink/math/reactive.hpp>

#include "../tests/allocation_probe.hpp"

#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <type_traits>

namespace {

using Clock = std::chrono::steady_clock;
constexpr auto delta = twink::Time::from_nanoseconds(16'000'000);
volatile double observed = 0;

enum class Kind { damping, smooth, under, critical, over };

// Keep construction and replacement as observable operations, rather than
// letting the optimizer remove the unused parts of a freshly created object.
#if defined(_MSC_VER)
#define TWINK_NOINLINE __declspec(noinline)
#else
#define TWINK_NOINLINE __attribute__((noinline))
#endif

template <typename T>
T sample(double v) {
    if constexpr (std::is_arithmetic_v<T>) {
        return static_cast<T>(v);
    } else {
        using Scalar = typename T::value_type;
        return {static_cast<Scalar>(v), static_cast<Scalar>(-v * 0.5), static_cast<Scalar>(v * 0.25)};
    }
}

template <typename T>
double first(const T& value) {
    if constexpr (std::is_arithmetic_v<T>) {
        return value;
    } else {
        return value[0];
    }
}

template <Kind K, typename T>
TWINK_NOINLINE auto create(T value) {
    if constexpr (K == Kind::damping) {
        return twink::DampedValue<T>::from_half_life(value, 0.25).value();
    } else if constexpr (K == Kind::smooth) {
        return twink::SmoothDamp<T>::create(value, 0.2).value();
    } else {
        constexpr double ratio = K == Kind::under ? 0.4 : K == Kind::critical ? 1.0 : 2.0;
        return twink::Spring<T>::from_natural_frequency(value, 5.0, ratio).value();
    }
}

template <Kind K, typename T, typename Motion>
TWINK_NOINLINE bool replace(Motion& motion, const T& value) {
    if constexpr (K == Kind::damping) {
        return motion.replace_value(value).has_value();
    } else {
        return motion.replace_state({value, value}).has_value();
    }
}

template <Kind K, typename Motion>
double checksum(const Motion& motion) {
    if constexpr (K == Kind::damping) {
        return first(motion.value());
    } else {
        return first(motion.value()) + 0.125 * first(motion.velocity());
    }
}

template <typename Operation>
void measure(const char* name, const char* operation, int count, double scale, Operation run) {
    double sum = 0;
    bool valid = true;
    const auto before = allocations.load(std::memory_order_relaxed);
    const auto start = Clock::now();
    for (int i = 0; i < count; ++i) {
        valid = run(i, sum) && valid;
    }
    const auto elapsed = std::chrono::duration<double, std::nano>(Clock::now() - start).count();
    const auto allocated = allocations.load(std::memory_order_relaxed) - before;
    observed = sum;
    if (!valid || !std::isfinite(sum) || allocated != 0) {
        std::fprintf(stderr, "Invalid benchmark: %s/%s\n", name, operation);
        std::exit(1);
    }
    std::printf("%s,%s,%.3f,%zu,%.12g\n", name, operation, elapsed / count, allocated, sum / scale);
}

template <Kind K, typename T>
void run(const char* name, double scale, int count, const char* filter) {
    if (*filter && !std::strstr(name, filter)) {
        return;
    }
    auto motion = create<K>(sample<T>(scale));
    // Read a volatile value to prevent folding an identical input/operation.
    volatile double input = scale;
    measure(name, "construct", count, scale, [&](int i, double& sum) {
        const auto value = sample<T>(input * (1 + (i % 17) * 0.03125));
        auto fresh = create<K>(value);
        sum += checksum<K>(fresh);
        return true;
    });
    measure(name, "replace", count, scale, [&](int i, double& sum) {
        const auto value = sample<T>(input * (1 + (i % 17) * 0.03125));
        const bool valid = replace<K>(motion, value);
        sum += checksum<K>(motion);
        return valid;
    });
    measure(name, "update", count, scale, [&](int i, double& sum) {
        const auto target = sample<T>(input * ((i % 127) - 63) * 0.015625);
        const bool valid = motion.update(target, delta).has_value();
        sum += checksum<K>(motion);
        return valid;
    });
}

template <typename T>
void cases(const char* type, double scale, const char* range, int count, const char* filter) {
    char name[96];
#define TWINK_CASE(kind) \
    std::snprintf(name, sizeof(name), "%s/%s/%s", type, range, #kind); \
    run<Kind::kind, T>(name, scale, count, filter)
    TWINK_CASE(damping);
    TWINK_CASE(smooth);
    TWINK_CASE(under);
    TWINK_CASE(critical);
    TWINK_CASE(over);
#undef TWINK_CASE
}

} // namespace

int main(int argc, char** argv) {
    const int count = argc > 1 ? std::atoi(argv[1]) : 20'000;
    const char* filter = argc > 2 ? argv[2] : "";
    if (count <= 0) {
        return 1;
    }
    std::puts("case,operation,ns_per_operation,allocations,normalized_checksum");
    cases<float>("float", 1, "ordinary", count, filter);
    cases<std::array<float, 3>>("float3", 1, "ordinary", count, filter);
    cases<double>("double", 1, "ordinary", count, filter);
    cases<std::array<double, 3>>("double3", 1, "ordinary", count, filter);
    cases<float>("float", 1e30, "extreme", count, filter);
    cases<std::array<float, 3>>("float3", 1e30, "extreme", count, filter);
    cases<double>("double", 1e250, "extreme", count, filter);
    cases<std::array<double, 3>>("double3", 1e250, "extreme", count, filter);
}
