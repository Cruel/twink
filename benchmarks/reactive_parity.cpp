// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

// Differential witness: compare the same public inputs on the certified
// implementation and candidate, on the same compiler and platform.
#include <twink/math/reactive.hpp>

#include <array>
#include <cfenv>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <type_traits>

namespace {
using twink::Time;

std::uint32_t random_word() {
    static std::uint32_t seed = 0x731c4025;
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed;
}

std::uint64_t hash = 14695981039346656037ULL;
void add_byte(unsigned char b) {
    hash = (hash ^ b) * 1099511628211ULL;
}

template <typename T>
void observe(const T& value) {
    if constexpr (std::is_arithmetic_v<T>) {
        unsigned char bytes[sizeof(T)];
        std::memcpy(bytes, &value, sizeof(T));
        for (auto b : bytes) {
            add_byte(b);
        }
    } else {
        for (auto component : value) {
            observe(component);
        }
    }
}

template <typename T>
T sample(int exponent) {
    if constexpr (std::is_arithmetic_v<T>) {
        const auto bits = random_word();
        const double mantissa = static_cast<double>(bits & 0xffff) / 32768 - 1;
        return static_cast<T>(std::ldexp(mantissa, exponent));
    } else {
        T result{};
        for (auto& component : result) {
            component = sample<typename T::value_type>(exponent);
        }
        return result;
    }
}

void observe_result(const twink::Result<void>& result) {
    // Include the success/error distinction and exact public error code.
    observe(result.has_value());
    if (!result) {
        observe(static_cast<int>(result.error().code));
    }
}

template <typename T, typename Motion>
void step(Motion motion, const T& value, const T& velocity, const T& target, Time delta) {
    observe_result(motion.replace_state({value, velocity}));
    observe_result(motion.update(target, delta));
    observe(motion.value());
    observe(motion.velocity());
    observe_result(motion.update(target, Time::min()));
    observe(motion.value());
    observe(motion.velocity());
}

template <typename T>
void cases(const char* name) {
    for (int exponent : {-100, -66, -65, -64, -63, -32, 0, 32, 60, 63, 64, 65, 100}) {
        for (int i = 0; i < 256; ++i) {
            const auto value = sample<T>(exponent);
            const auto velocity = sample<T>(exponent);
            const auto target = sample<T>(exponent);
            const auto delta = Time::from_nanoseconds(i % 8 == 0 ? 1 : i % 8 == 1 ? 0 :
                1 + random_word() % 2'000'000'000);
            const double parameter = std::ldexp(0.75, i % 15 - 7);

            auto damped = twink::DampedValue<T>::from_half_life(value, parameter).value();
            observe_result(damped.update(target, delta));
            observe(damped.value());
            auto settled = twink::DampedValue<T>::from_time_constant(value, parameter, 0.25).value();
            observe_result(settled.update(target, delta));
            observe(settled.value());
            step<T>(twink::SmoothDamp<T>::create(value, parameter).value(), value, velocity, target, delta);
            step<T>(twink::SmoothDamp<T>::create(value, parameter, 2.0,
                twink::SettlingTolerance{0.25, 0.25}).value(), value, velocity, target, delta);
            for (double ratio : {0.25, 0.999999999999, 1.0, 1.000000000001, 2.0, 1e12}) {
                step<T>(twink::Spring<T>::from_natural_frequency(value, parameter, ratio).value(),
                        value, velocity, target, delta);
            }
        }
    }
    std::printf("%s,%016llx\n", name, static_cast<unsigned long long>(hash));
}

void run(const char* rounding) {
    hash = 14695981039346656037ULL;
    std::puts(rounding);
    cases<float>("float");
    cases<std::array<float, 3>>("float3");
    cases<double>("double");
    cases<std::array<double, 3>>("double3");
}
} // namespace

int main() {
    run("default");
    // Not all targets implement directed rounding (notably WebAssembly).
    // Compare on each mode the platform actually supports.
    const int original = std::fegetround();
#ifdef FE_DOWNWARD
    if (std::fesetround(FE_DOWNWARD) == 0) {
        run("downward");
    }
#endif
#ifdef FE_UPWARD
    if (std::fesetround(FE_UPWARD) == 0) {
        run("upward");
    }
#endif
#ifdef FE_TOWARDZERO
    if (std::fesetround(FE_TOWARDZERO) == 0) {
        run("towardzero");
    }
#endif
    if (original != -1) {
        std::fesetround(original);
    }
}
