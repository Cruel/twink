// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#pragma once

#include <cstddef>
#include <functional>
#include <new>
#include <type_traits>

#include <twink/math/config.hpp>

namespace twink {

namespace detail {

template <typename T>
struct TypeIdentityTag {
    inline static const char tag = 0;
};

} // namespace detail

// Exact non-RTTI type identity within a single linked-program boundary.
//
// Ownership and module-boundary contract:
// - Identity is exact per decayed C++ type (not size/alignment or a string hash)
//   within a single linked executable / unified symbol-visibility domain.
// - Independently loaded dynamic modules (DLLs/DSOs without unified symbol
//   visibility for inline variable templates) require an explicit shared
//   identity/lifetime contract or are unsupported.
class TypeId {
public:
    constexpr TypeId() noexcept = default;

    template <typename T>
    static TypeId of() noexcept {
        return TypeId(&detail::TypeIdentityTag<std::decay_t<T>>::tag);
    }

    constexpr bool valid() const noexcept { return id_ != nullptr; }

    constexpr bool operator==(TypeId other) const noexcept { return id_ == other.id_; }
    constexpr bool operator!=(TypeId other) const noexcept { return id_ != other.id_; }
    bool operator<(TypeId other) const noexcept { return std::less<const void*>{}(id_, other.id_); }

private:
    explicit constexpr TypeId(const void* id) noexcept : id_(id) {}

    const void* id_ = nullptr;
};

// Non-RTTI runtime lifetime operations table for a concrete value type stored in
// reusable aligned buffers (e.g., EvaluationBuffer).
struct TypeOps {
    TypeId type_id{};
    std::size_t size = 0;
    std::size_t alignment = 0;
    void (*destroy)(void* ptr) noexcept = nullptr;
};

template <typename T>
const TypeOps& type_ops_of() noexcept {
    using Value = std::decay_t<T>;
    static_assert(std::is_move_constructible_v<Value>,
                  "Channel value types must be move-constructible.");
    static_assert(std::is_nothrow_destructible_v<Value>,
                  "Channel value types must be nothrow-destructible.");
    static const TypeOps ops{
        TypeId::of<Value>(),
        sizeof(Value),
        alignof(Value),
        [](void* ptr) noexcept {
            std::launder(reinterpret_cast<Value*>(ptr))->~Value();
        },
    };
    return ops;
}

} // namespace twink
