// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT
#pragma once

#include <array>
#include <functional>
#include <optional>
#include <twink/evaluation/definition.hpp>
#include <twink/math/interpolation.hpp>

namespace twink {

enum class BlendKind { Priority, Weighted, Additive };

struct ContributionOptions {
    int priority = 0;
    double weight = 1.0;
};

namespace detail {
template <typename T> class TypedBlendReducer;
template <typename T> struct NumericAddition {
    static constexpr bool supported = std::is_same_v<T, float> || std::is_same_v<T, double>;
    static T add(const T& a, const T& b) noexcept { return a + b; }
};
template <typename T, std::size_t N> struct NumericAddition<std::array<T, N>> {
    static constexpr bool supported = NumericAddition<T>::supported;
    static std::array<T, N> add(const std::array<T, N>& a, const std::array<T, N>& b) noexcept {
        std::array<T, N> out{};
        for (std::size_t i = 0; i < N; ++i) out[i] = NumericAddition<T>::add(a[i], b[i]);
        return out;
    }
};
}

// Owned, immutable operations. Custom operations are copyable callables and
// must be nonthrowing and pure. Any explicitly borrowed state must outlive use.
// Weighted combines the running average with the next contributor using its
// normalized share of the accumulated positive weight. Additive folds in
// authored order, starting with the first real value or an explicit identity.
template <typename T>
class BlendPolicy {
public:
    using WeightedOperation = std::function<Result<T>(const T&, const T&, double)>;
    using AddOperation = std::function<Result<T>(const T&, const T&)>;
    using Identity = std::function<T()>;

    static BlendPolicy priority() { return BlendPolicy(BlendKind::Priority); }
    static BlendPolicy weighted(WeightedOperation op) {
        BlendPolicy p(BlendKind::Weighted);
        p.weighted_ = std::move(op);
        return p;
    }
    static BlendPolicy weighted() {
        if constexpr (LinearTraits<T>::supported) {
            auto policy = weighted([](const T& a, const T& b, double share) noexcept {
                return LinearInterpolation{}.interpolate(a, b, share);
            });
            policy.validate_numeric_ = true;
            return policy;
        } else return weighted({});
    }
    static BlendPolicy additive(AddOperation op, Identity identity = {}) {
        BlendPolicy p(BlendKind::Additive);
        p.add_ = std::move(op);
        p.identity_ = std::move(identity);
        return p;
    }
    static BlendPolicy additive() {
        if constexpr (detail::NumericAddition<T>::supported) {
            auto policy = additive([](const T& a, const T& b) noexcept {
                auto out = detail::NumericAddition<T>::add(a, b);
                if (!LinearTraits<T>::is_valid(out))
                    return Result<T>::err(ErrorCode::NonFiniteValue, "Nonfinite additive blend.");
                return Result<T>::ok(std::move(out));
            });
            policy.validate_numeric_ = true;
            return policy;
        } else return additive({});
    }
    BlendKind kind() const noexcept { return kind_; }
    bool valid() const noexcept {
        return kind_ == BlendKind::Priority || (kind_ == BlendKind::Weighted && weighted_) ||
            (kind_ == BlendKind::Additive && add_);
    }
private:
    friend class detail::TypedBlendReducer<T>;
    explicit BlendPolicy(BlendKind kind) : kind_(kind) {}
    BlendKind kind_;
    WeightedOperation weighted_;
    AddOperation add_;
    Identity identity_;
    bool validate_numeric_ = false;
};

namespace detail {
class ContributionSource {
public:
    virtual ~ContributionSource() = default;
    virtual std::size_t size() const noexcept = 0;
    virtual ContributionOptions options(std::size_t index) const noexcept = 0;
    virtual Result<bool> sample(std::size_t index, void* slot) const noexcept = 0;
};

class BlendReducer {
public:
    virtual ~BlendReducer() = default;
    virtual BlendKind kind() const noexcept = 0;
    virtual Result<bool> reduce(const ContributionSource& source, void* slot) const noexcept = 0;
};

template <typename T>
class TypedBlendReducer final : public BlendReducer {
public:
    explicit TypedBlendReducer(BlendPolicy<T> policy) : policy_(std::move(policy)) {}
    BlendKind kind() const noexcept override { return policy_.kind(); }
    Result<bool> reduce(const ContributionSource& source, void* slot) const noexcept override {
        std::optional<T> accumulated;
        double max_weight = 0.0, scaled_total = 0.0;
        for (std::size_t i = 0; i < source.size(); ++i) {
            const double weight = source.options(i).weight;
            if (policy_.kind_ == BlendKind::Weighted && weight == 0.0) continue;
            alignas(T) unsigned char raw[sizeof(T)];
            auto sampled = source.sample(i, raw);
            if (!sampled) return sampled;
            if (!sampled.value()) continue;
            auto* ptr = std::launder(reinterpret_cast<T*>(raw));
            T value(std::move(*ptr));
            ptr->~T();
            if constexpr (LinearTraits<T>::supported) {
                if (policy_.validate_numeric_ && !LinearTraits<T>::is_valid(value))
                    return Result<bool>::err(ErrorCode::NonFiniteValue, "Nonfinite blend contributor.");
            }
            if (policy_.kind_ == BlendKind::Priority) {
                // Source is sorted highest priority / latest authored first.
                if (!accumulated) accumulated.emplace(std::move(value));
                continue;
            }
            if (policy_.kind_ == BlendKind::Weighted) {
                if (!accumulated) {
                    accumulated.emplace(std::move(value));
                    max_weight = weight;
                    scaled_total = 1.0;
                    continue;
                }
                if (weight > max_weight) {
                    scaled_total *= max_weight / weight;
                    max_weight = weight;
                }
                const double scaled = weight / max_weight;
                scaled_total += scaled;
                auto next = policy_.weighted_(*accumulated, value, scaled / scaled_total);
                if (!next) return Result<bool>::err(next.error());
                accumulated.emplace(std::move(next.value()));
            } else {
                if (!accumulated) {
                    if (!policy_.identity_) {
                        accumulated.emplace(std::move(value));
                        continue;
                    }
                    accumulated.emplace(policy_.identity_());
                }
                auto next = policy_.add_(*accumulated, value);
                if (!next) return Result<bool>::err(next.error());
                accumulated.emplace(std::move(next.value()));
            }
        }
        if (!accumulated) return Result<bool>::ok(false);
        ::new (slot) T(std::move(*accumulated));
        return Result<bool>::ok(true);
    }
private:
    BlendPolicy<T> policy_;
};
} // namespace detail
} // namespace twink
