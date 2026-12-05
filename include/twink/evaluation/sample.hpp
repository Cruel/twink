// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#pragma once

#include <cstdint>
#include <new>
#include <type_traits>
#include <utility>

#include <twink/math/config.hpp>
#include <twink/math/error.hpp>

namespace twink {

enum class SampleStatus : std::uint8_t {
    Present = 0,
    Absent = 1,
    Error = 2,
};

// Outcome of sampling a typed Animation Definition at a local timestamp.
// Explicitly distinguishes a present value T, successful absence (no contribution),
// and a structured evaluation error.
template <typename T>
class Sample {
public:
    using value_type = T;

    static Sample present(T value) noexcept(std::is_nothrow_move_constructible_v<T>) {
        return Sample(PresentTag{}, std::move(value));
    }

    static Sample absent() noexcept { return Sample(SampleStatus::Absent, Error{}); }

    static Sample failure(Error error) noexcept { return Sample(SampleStatus::Error, error); }

    static Sample failure(ErrorCode code, const char* message = "") noexcept {
        return Sample(SampleStatus::Error, Error{code, message});
    }

    Sample(const Sample& other) noexcept(std::is_nothrow_copy_constructible_v<T>)
        : status_(other.status_), error_(other.error_) {
        if (status_ == SampleStatus::Present) {
            ::new (storage_ptr()) T(*other.value_ptr());
        }
    }

    Sample(Sample&& other) noexcept(std::is_nothrow_move_constructible_v<T>)
        : status_(other.status_), error_(other.error_) {
        if (status_ == SampleStatus::Present) {
            ::new (storage_ptr()) T(std::move(*other.value_ptr()));
        }
    }

    Sample& operator=(const Sample& other) noexcept(std::is_nothrow_copy_constructible_v<T> &&
                                                    std::is_nothrow_copy_assignable_v<T>) {
        if (this == &other) {
            return *this;
        }
        if (status_ == SampleStatus::Present && other.status_ == SampleStatus::Present) {
            *value_ptr() = *other.value_ptr();
        } else {
            destroy_if_present();
            status_ = other.status_;
            error_ = other.error_;
            if (status_ == SampleStatus::Present) {
                ::new (storage_ptr()) T(*other.value_ptr());
            }
        }
        return *this;
    }

    Sample& operator=(Sample&& other) noexcept(std::is_nothrow_move_constructible_v<T> &&
                                               std::is_nothrow_move_assignable_v<T>) {
        if (this == &other) {
            return *this;
        }
        if (status_ == SampleStatus::Present && other.status_ == SampleStatus::Present) {
            *value_ptr() = std::move(*other.value_ptr());
        } else {
            destroy_if_present();
            status_ = other.status_;
            error_ = other.error_;
            if (status_ == SampleStatus::Present) {
                ::new (storage_ptr()) T(std::move(*other.value_ptr()));
            }
        }
        return *this;
    }

    ~Sample() noexcept { destroy_if_present(); }

    constexpr SampleStatus status() const noexcept { return status_; }
    constexpr bool is_present() const noexcept { return status_ == SampleStatus::Present; }
    constexpr bool is_absent() const noexcept { return status_ == SampleStatus::Absent; }
    constexpr bool is_error() const noexcept { return status_ == SampleStatus::Error; }
    constexpr bool ok() const noexcept { return status_ != SampleStatus::Error; }

    T& value() & noexcept { return *value_ptr(); }
    const T& value() const& noexcept { return *value_ptr(); }
    T&& value() && noexcept { return std::move(*value_ptr()); }

    const Error& error() const noexcept { return error_; }

private:
    struct PresentTag {};

    Sample(PresentTag, T&& value) noexcept(std::is_nothrow_move_constructible_v<T>)
        : status_(SampleStatus::Present), error_{} {
        ::new (storage_ptr()) T(std::move(value));
    }

    Sample(SampleStatus status, Error error) noexcept : status_(status), error_(error) {}

    void* storage_ptr() noexcept { return static_cast<void*>(storage_); }
    const void* storage_ptr() const noexcept { return static_cast<const void*>(storage_); }
    T* value_ptr() noexcept { return std::launder(reinterpret_cast<T*>(storage_)); }
    const T* value_ptr() const noexcept { return std::launder(reinterpret_cast<const T*>(storage_)); }

    void destroy_if_present() noexcept {
        if (status_ == SampleStatus::Present) {
            value_ptr()->~T();
            status_ = SampleStatus::Absent;
        }
    }

    alignas(T) unsigned char storage_[sizeof(T)];
    SampleStatus status_ = SampleStatus::Absent;
    Error error_{};
};

// Non-owning view into a typed slot of an EvaluationBuffer.
// References are invalidated by any subsequent bulk evaluation attempt, clear,
// move or destruction of the buffer.
template <typename T>
class SampleRef {
public:
    static constexpr SampleRef present(const T& value) noexcept {
        return SampleRef(SampleStatus::Present, &value, Error{});
    }

    static constexpr SampleRef absent() noexcept {
        return SampleRef(SampleStatus::Absent, nullptr, Error{});
    }

    static constexpr SampleRef failure(Error error) noexcept {
        return SampleRef(SampleStatus::Error, nullptr, error);
    }

    static constexpr SampleRef failure(ErrorCode code, const char* message = "") noexcept {
        return SampleRef(SampleStatus::Error, nullptr, Error{code, message});
    }

    constexpr SampleStatus status() const noexcept { return status_; }
    constexpr bool is_present() const noexcept { return status_ == SampleStatus::Present; }
    constexpr bool is_absent() const noexcept { return status_ == SampleStatus::Absent; }
    constexpr bool is_error() const noexcept { return status_ == SampleStatus::Error; }
    constexpr bool ok() const noexcept { return status_ != SampleStatus::Error; }

    constexpr const T& value() const noexcept { return *ptr_; }
    constexpr const T* ptr() const noexcept { return ptr_; }
    constexpr const Error& error() const noexcept { return error_; }

private:
    constexpr SampleRef(SampleStatus status, const T* ptr, Error error) noexcept
        : status_(status), ptr_(ptr), error_(error) {}

    SampleStatus status_ = SampleStatus::Absent;
    const T* ptr_ = nullptr;
    Error error_{};
};

} // namespace twink
