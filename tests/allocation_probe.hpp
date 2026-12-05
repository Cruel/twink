// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT
#pragma once

// Include in exactly one translation unit per test executable. All replaceable
// C++ allocation forms are counted, including aligned and nothrow operations.
// No production instrumentation or platform-specific allocator required.
#include <atomic>
#include <cstdlib>
#include <limits>
#include <memory>
#include <new>

namespace {
std::atomic_size_t allocations{0};

void* allocate(std::size_t size) noexcept {
    allocations.fetch_add(1, std::memory_order_relaxed);
    return std::malloc(size == 0 ? 1 : size);
}

// Count aligned allocations too, using a portable malloc-backed allocator.
void* allocate_aligned(std::size_t size, std::size_t alignment) noexcept {
    allocations.fetch_add(1, std::memory_order_relaxed);
    if (alignment < alignof(void*)) {
        alignment = alignof(void*);
    }
    size = size == 0 ? 1 : size;
    if (size > std::numeric_limits<std::size_t>::max() - (alignment - 1) - sizeof(void*)) {
        return nullptr;
    }
    auto* base = std::malloc(size + alignment - 1 + sizeof(void*));
    if (!base) {
        return nullptr;
    }
    void* result = static_cast<unsigned char*>(base) + sizeof(void*);
    std::size_t space = size + alignment - 1;
    result = std::align(alignment, size, result, space);
    // Header storage is aligned for a pointer and explicitly constructed.
    ::new (static_cast<unsigned char*>(result) - sizeof(void*)) void*(base);
    return result;
}

void free_aligned(void* ptr) noexcept {
    if (ptr) {
        auto* header = static_cast<unsigned char*>(ptr) - sizeof(void*);
        std::free(*std::launder(reinterpret_cast<void**>(header)));
    }
}

void* or_abort(void* ptr) {
    if (!ptr) {
        std::abort();
    }
    return ptr;
}
}

void* operator new(std::size_t size) { return or_abort(allocate(size)); }
void* operator new[](std::size_t size) { return ::operator new(size); }
void* operator new(std::size_t size, const std::nothrow_t&) noexcept { return allocate(size); }
void* operator new[](std::size_t size, const std::nothrow_t&) noexcept { return allocate(size); }
void operator delete(void* ptr) noexcept { std::free(ptr); }
void operator delete[](void* ptr) noexcept { std::free(ptr); }
void operator delete(void* ptr, std::size_t) noexcept { std::free(ptr); }
void operator delete[](void* ptr, std::size_t) noexcept { std::free(ptr); }
void operator delete(void* ptr, const std::nothrow_t&) noexcept { std::free(ptr); }
void operator delete[](void* ptr, const std::nothrow_t&) noexcept { std::free(ptr); }

void* operator new(std::size_t size, std::align_val_t align) {
    return or_abort(allocate_aligned(size, static_cast<std::size_t>(align)));
}
void* operator new[](std::size_t size, std::align_val_t align) { return ::operator new(size, align); }
void* operator new(std::size_t size, std::align_val_t align, const std::nothrow_t&) noexcept {
    return allocate_aligned(size, static_cast<std::size_t>(align));
}
void* operator new[](std::size_t size, std::align_val_t align, const std::nothrow_t& tag) noexcept {
    return ::operator new(size, align, tag);
}
void operator delete(void* ptr, std::align_val_t) noexcept { free_aligned(ptr); }
void operator delete[](void* ptr, std::align_val_t) noexcept { free_aligned(ptr); }
void operator delete(void* ptr, std::size_t, std::align_val_t) noexcept { free_aligned(ptr); }
void operator delete[](void* ptr, std::size_t, std::align_val_t) noexcept { free_aligned(ptr); }
void operator delete(void* ptr, std::align_val_t, const std::nothrow_t&) noexcept { free_aligned(ptr); }
void operator delete[](void* ptr, std::align_val_t, const std::nothrow_t&) noexcept { free_aligned(ptr); }
