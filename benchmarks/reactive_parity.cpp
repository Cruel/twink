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
    // Repeat identical delta (exercises cached step reuse), then vary delta and snap.
    observe_result(motion.update(value, delta));
    observe(motion.value());
    observe(motion.velocity());
    observe_result(motion.snap(value));
    observe_result(motion.update(target, delta));
    observe(motion.value());
    observe(motion.velocity());
    const auto alt_delta = Time::from_nanoseconds(delta.nanoseconds() == 16'000'000 ? 8'000'000 : 16'000'000);
    observe_result(motion.update(target, alt_delta));
    observe(motion.value());
    observe(motion.velocity());
    observe_result(motion.update(target, Time::min()));
    observe(motion.value());
    observe(motion.velocity());
}

template <typename T>
T make_signed_zero(bool neg_first, bool neg_rest) {
    if constexpr (std::is_arithmetic_v<T>) {
        return neg_first ? T(-0.0) : T(0.0);
    } else {
        using Scalar = typename T::value_type;
        T value{};
        for (std::size_t i = 0; i < value.size(); ++i) {
            value[i] = (i == 0 ? neg_first : neg_rest) ? Scalar(-0.0) : Scalar(0.0);
        }
        return value;
    }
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
            observe_result(damped.update(value, delta));
            observe(damped.value());
            auto settled = twink::DampedValue<T>::from_time_constant(value, parameter, 0.25).value();
            observe_result(settled.update(target, delta));
            observe(settled.value());
            observe_result(settled.update(value, delta));
            observe(settled.value());
            step<T>(twink::SmoothDamp<T>::create(value, parameter).value(), value, velocity, target, delta);
            step<T>(twink::SmoothDamp<T>::create(value, parameter, {},
                twink::SettlingTolerance{0.25, 0.25}).value(), value, velocity, target, delta);
            step<T>(twink::SmoothDamp<T>::create(value, parameter, 2.0,
                twink::SettlingTolerance{0.25, 0.25}).value(), value, velocity, target, delta);
            for (double ratio : {0.25, 0.999999999999, 1.0, 1.000000000001, 2.0, 1e12}) {
                step<T>(twink::Spring<T>::from_natural_frequency(value, parameter, ratio).value(),
                        value, velocity, target, delta);
            }
            step<T>(twink::Spring<T>::from_natural_frequency(value, parameter, 0.4,
                twink::SettlingTolerance{0.25, 0.25}).value(), value, velocity, target, delta);
        }
    }
    // Signed-zero and zero-component checks.
    const auto fixed_dt = Time::from_nanoseconds(16'000'000);
    for (int mask = 0; mask < 8; ++mask) {
        const auto v0 = make_signed_zero<T>((mask & 1) != 0, (mask & 2) != 0);
        const auto t0 = make_signed_zero<T>((mask & 4) != 0, (mask & 1) != 0);
        auto d = twink::DampedValue<T>::from_half_life(v0, 0.25).value();
        observe_result(d.update(t0, fixed_dt));
        observe(d.value());
        observe_result(d.update(v0, fixed_dt));
        observe(d.value());
        auto sp = twink::Spring<T>::from_natural_frequency(v0, 5.0, 0.4).value();
        step<T>(sp, v0, v0, t0, fixed_dt);
    }
    std::printf("%s,%016llx\n", name, static_cast<unsigned long long>(hash));
}

void run_rounding_transition() {
    hash = 14695981039346656037ULL;
    constexpr auto fixed_dt = Time::from_nanoseconds(16'000'000);
    using Vec = std::array<double, 3>;
    auto damped = twink::DampedValue<Vec>::from_half_life({1.0, -0.5, 0.0}, 0.25).value();
    auto smooth = twink::SmoothDamp<Vec>::create({1.0, -0.5, 0.0}, 0.2).value();
    auto spring = twink::Spring<Vec>::from_natural_frequency({1.0, -0.5, 0.0}, 5.0, 0.4).value();

    auto advance_all = [&](const Vec& target) {
        observe_result(damped.update(target, fixed_dt));
        observe(damped.value());
        observe_result(smooth.update(target, fixed_dt));
        observe(smooth.value());
        observe(smooth.velocity());
        observe_result(spring.update(target, fixed_dt));
        observe(spring.value());
        observe(spring.velocity());
    };

    const int original = std::fegetround();
    advance_all({2.3, -1.7, 0.0});
#ifdef FE_DOWNWARD
    if (std::fesetround(FE_DOWNWARD) == 0) {
        advance_all({-0.9, 3.1, -0.0});
    }
#endif
#ifdef FE_UPWARD
    if (std::fesetround(FE_UPWARD) == 0) {
        advance_all({4.2, -2.8, 0.0});
    }
#endif
#ifdef FE_TOWARDZERO
    if (std::fesetround(FE_TOWARDZERO) == 0) {
        advance_all({-3.5, 0.25, -0.0});
    }
#endif
    if (original != -1) {
        std::fesetround(original);
    }
    advance_all({0.5, -0.25, 0.0});
    std::printf("rounding_transition,%016llx\n", static_cast<unsigned long long>(hash));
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
    run_rounding_transition();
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
