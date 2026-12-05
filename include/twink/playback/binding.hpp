// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#pragma once

#include <functional>
#include <memory>
#include <utility>
#include <type_traits>
#include <vector>

#include <twink/evaluation/definition.hpp>

namespace twink {

// An owned setter descriptor, not an owned application target. Setters must
// be nonthrowing/nonfailing. Captured references must remain alive through use.
template <typename T>
class Binding {
public:
    Binding() = default;

    template <typename Fn>
    static Binding setter(Fn fn) {
        if constexpr (std::is_pointer_v<Fn> || std::is_member_pointer_v<Fn>) {
            if (fn == nullptr) return {};
        } else if constexpr (std::is_same_v<Fn, std::function<void(const T&)>>) {
            if (!fn) return {};
        }
        // Shared callable ownership also permits move-only captures.
        auto owned = std::make_shared<Fn>(std::move(fn));
        return Binding([owned = std::move(owned)](const T& value) noexcept {
            std::invoke(*owned, value);
        });
    }

    static Binding reference(T& target) {
        return setter([&target](const T& value) noexcept { target = value; });
    }

    template <typename Object, typename Owner>
    static Binding member(Object& object, T Owner::* member) {
        if (!member) return {};
        return setter([&object, member](const T& value) noexcept { object.*member = value; });
    }

    // Access a nested or computed lvalue at application time, never at sampling time.
    template <typename Object, typename Accessor>
    static Binding accessor(Object& object, Accessor accessor) {
        static_assert(std::is_lvalue_reference_v<std::invoke_result_t<Accessor&, Object&>>,
                      "Binding accessor must return an assignable lvalue.");
        if constexpr (std::is_pointer_v<Accessor> || std::is_member_pointer_v<Accessor>) {
            if (accessor == nullptr) return {};
        }
        return setter([&object, accessor = std::move(accessor)](const T& value) mutable noexcept {
            std::invoke(accessor, object) = value;
        });
    }

    bool valid() const noexcept { return static_cast<bool>(setter_); }

    Result<void> apply(const Sample<T>& sample) const noexcept { return apply_sample(sample); }
    Result<void> apply(const SampleRef<T>& sample) const noexcept { return apply_sample(sample); }

private:
    template <typename S>
    Result<void> apply_sample(const S& sample) const noexcept {
        if (!valid()) return Result<void>::err(ErrorCode::InvalidArgument, "Binding has no setter.");
        if (sample.is_error()) return Result<void>::err(sample.error());
        if (sample.is_present()) setter_(sample.value());
        return Result<void>::ok();
    }

    explicit Binding(std::function<void(const T&)> setter) : setter_(std::move(setter)) {}
    std::function<void(const T&)> setter_;
};

// A heterogeneous binding set validates every Channel Handle and the whole
// sample before any setter runs. Duplicate bindings are allowed (fan-out).
class TimelineBindings {
public:
    template <typename T>
    Result<void> add(ChannelHandle<T> channel, Binding<T> binding) {
        if (!channel.valid() || !binding.valid())
            return Result<void>::err(ErrorCode::InvalidArgument, "Invalid channel or Binding.");
        entries_.push_back({
            [channel](const OutputLayout& layout) { return layout.validate_handle(channel); },
            [channel, binding = std::move(binding)](const EvaluationBuffer& sample) noexcept {
                (void)binding.apply(sample.read(channel));
            }
        });
        return Result<void>::ok();
    }

    Result<void> validate(const OutputLayout& layout) const noexcept {
        if (!layout.valid()) return Result<void>::err(ErrorCode::IncompatibleLayout, "Invalid output layout.");
        for (const auto& entry : entries_) {
            const auto valid = entry.validate(layout);
            if (!valid) return valid;
        }
        return Result<void>::ok();
    }

    Result<void> apply(const EvaluationBuffer& sample) const noexcept {
        const auto valid = validate(sample.layout());
        if (!valid) return valid;
        if (!sample.has_valid_sample())
            return Result<void>::err(ErrorCode::NoValidSample, "Binding requires a successful bulk sample.");
        apply_validated(sample);
        return Result<void>::ok();
    }

private:
    friend class Manager;
    void apply_validated(const EvaluationBuffer& sample) const noexcept {
        for (const auto& entry : entries_) entry.apply(sample);
    }
    struct Entry {
        std::function<Result<void>(const OutputLayout&)> validate;
        std::function<void(const EvaluationBuffer&)> apply;
    };
    std::vector<Entry> entries_;
};

} // namespace twink
