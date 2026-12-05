// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#pragma once

#include <cstdint>
#include <new>
#include <type_traits>
#include <utility>

#include <twink/math/config.hpp>

namespace twink {

enum class ErrorCode : std::uint16_t {
    Ok = 0,
    InvalidArgument,
    NonFiniteValue,
    NegativeDuration,
    NegativeDelta,
    TimeOverflow,
    RateOutOfRange,
    RateQuantizedToZero,
    InvalidControlPoint,
    DegenerateRange,
    UnsupportedPolicy,
    InvalidDefinition,
    IncompatibleLayout,
    InvalidHandle,
    TypeMismatch,
    NoValidSample,
    AllocationFailed,
    EventCapacityExceeded,
    EventCountOverflow,
};

struct Error {
    ErrorCode code = ErrorCode::Ok;
    const char* message = "";

    constexpr bool ok() const noexcept { return code == ErrorCode::Ok; }

    constexpr bool operator==(ErrorCode other) const noexcept { return code == other; }
    constexpr bool operator!=(ErrorCode other) const noexcept { return code != other; }
    constexpr bool operator==(const Error& other) const noexcept { return code == other.code; }
    constexpr bool operator!=(const Error& other) const noexcept { return code != other.code; }
};

template <typename T>
class Result {
public:
    using value_type = T;

    static Result ok(T value) noexcept(std::is_nothrow_move_constructible_v<T>) {
        return Result(OkTag{}, std::move(value));
    }

    static Result err(Error error) noexcept {
        return Result(ErrTag{}, error);
    }

    static Result err(ErrorCode code, const char* message = "") noexcept {
        return Result(ErrTag{}, Error{code, message});
    }

    Result(const Result& other) noexcept(std::is_nothrow_copy_constructible_v<T>)
        : has_value_(other.has_value_), error_(other.error_) {
        if (has_value_) {
            ::new (storage_ptr()) T(*other.value_ptr());
        }
    }

    Result(Result&& other) noexcept(std::is_nothrow_move_constructible_v<T>)
        : has_value_(other.has_value_), error_(other.error_) {
        if (has_value_) {
            ::new (storage_ptr()) T(std::move(*other.value_ptr()));
        }
    }

    Result& operator=(const Result& other) noexcept(std::is_nothrow_copy_constructible_v<T> &&
                                                    std::is_nothrow_copy_assignable_v<T>) {
        if (this == &other) {
            return *this;
        }
        if (has_value_ && other.has_value_) {
            *value_ptr() = *other.value_ptr();
        } else if (has_value_) {
            destroy_value();
            error_ = other.error_;
        } else if (other.has_value_) {
            ::new (storage_ptr()) T(*other.value_ptr());
            has_value_ = true;
            error_ = Error{};
        } else {
            error_ = other.error_;
        }
        return *this;
    }

    Result& operator=(Result&& other) noexcept(std::is_nothrow_move_constructible_v<T> &&
                                               std::is_nothrow_move_assignable_v<T>) {
        if (this == &other) {
            return *this;
        }
        if (has_value_ && other.has_value_) {
            *value_ptr() = std::move(*other.value_ptr());
        } else if (has_value_) {
            destroy_value();
            error_ = other.error_;
        } else if (other.has_value_) {
            ::new (storage_ptr()) T(std::move(*other.value_ptr()));
            has_value_ = true;
            error_ = Error{};
        } else {
            error_ = other.error_;
        }
        return *this;
    }

    ~Result() noexcept {
        if (has_value_) {
            destroy_value();
        }
    }

    constexpr bool has_value() const noexcept { return has_value_; }
    constexpr explicit operator bool() const noexcept { return has_value_; }

    T& value() & noexcept { return *value_ptr(); }
    const T& value() const& noexcept { return *value_ptr(); }
    T&& value() && noexcept { return std::move(*value_ptr()); }

    const Error& error() const noexcept { return error_; }

private:
    struct OkTag {};
    struct ErrTag {};

    Result(OkTag, T&& value) noexcept(std::is_nothrow_move_constructible_v<T>)
        : has_value_(true), error_{} {
        ::new (storage_ptr()) T(std::move(value));
    }

    Result(ErrTag, Error error) noexcept : has_value_(false), error_(error) {}

    void* storage_ptr() noexcept { return static_cast<void*>(storage_); }
    const void* storage_ptr() const noexcept { return static_cast<const void*>(storage_); }
    T* value_ptr() noexcept { return std::launder(reinterpret_cast<T*>(storage_)); }
    const T* value_ptr() const noexcept { return std::launder(reinterpret_cast<const T*>(storage_)); }

    void destroy_value() noexcept {
        value_ptr()->~T();
        has_value_ = false;
    }

    alignas(T) unsigned char storage_[sizeof(T)];
    bool has_value_ = false;
    Error error_{};
};

template <>
class Result<void> {
public:
    using value_type = void;

    static constexpr Result ok() noexcept { return Result(true, Error{}); }

    static constexpr Result err(Error error) noexcept { return Result(false, error); }

    static constexpr Result err(ErrorCode code, const char* message = "") noexcept {
        return Result(false, Error{code, message});
    }

    constexpr bool has_value() const noexcept { return has_value_; }
    constexpr explicit operator bool() const noexcept { return has_value_; }
    constexpr const Error& error() const noexcept { return error_; }

private:
    constexpr Result(bool has_value, Error error) noexcept
        : has_value_(has_value), error_(error) {}

    bool has_value_ = false;
    Error error_{};
};

} // namespace twink
