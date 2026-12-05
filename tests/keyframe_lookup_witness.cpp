// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <new>

#include <twink/evaluation/keyframe.hpp>
#include <valgrind/callgrind.h>

namespace {

std::size_t allocations = 0;

void* count_allocation(std::size_t size) noexcept {
    ++allocations;
    return std::malloc(size == 0 ? 1 : size);
}

} // namespace

void* operator new(std::size_t size) {
    if (auto* memory = count_allocation(size)) {
        return memory;
    }
    std::abort();
}

void* operator new[](std::size_t size) { return ::operator new(size); }
void* operator new(std::size_t size, const std::nothrow_t&) noexcept { return count_allocation(size); }
void* operator new[](std::size_t size, const std::nothrow_t&) noexcept { return count_allocation(size); }
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete[](void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }
void operator delete[](void* memory, std::size_t) noexcept { std::free(memory); }
void operator delete(void* memory, const std::nothrow_t&) noexcept { std::free(memory); }
void operator delete[](void* memory, const std::nothrow_t&) noexcept { std::free(memory); }

int main(int argc, char* argv[]) {
    if (argc != 2) {
        return 1;
    }
    const auto key_count = std::atoi(argv[1]);
    if (key_count != 1024 && key_count != 131072) {
        return 1;
    }

    twink::KeyframeTrackBuilder<double> builder;
    builder.keys().reserve(static_cast<std::size_t>(key_count));
    for (int i = 0; i < key_count; ++i) {
        builder.keys().push_back({twink::Time::from_nanoseconds(2 * i), 2.0 * i});
    }
    const auto prepared = builder.build();
    if (!prepared) {
        return 1;
    }

    std::array<twink::Time, 2048> queries;
    std::uint32_t random = 42;
    double expected = 0;
    const auto span_keys = static_cast<std::uint32_t>(key_count - 1);
    for (auto& query : queries) {
        random = random * 1664525u + 1013904223u;
        // Odd ticks land between keys. Use the same seed at both sizes and
        // probe across the track in nonsequential order.
        const auto tick = static_cast<std::int64_t>(2u * (random % span_keys) + 1u);
        query = twink::Time::from_nanoseconds(tick);
        expected += static_cast<double>(tick);
    }

    const std::size_t before = allocations;
    CALLGRIND_START_INSTRUMENTATION;
    double sum = 0;
    for (const auto query : queries) {
        const auto sample = prepared.value().sample(query);
        if (!sample.is_present()) {
            return 1;
        }
        sum += sample.value();
    }
    CALLGRIND_DUMP_STATS;
    CALLGRIND_STOP_INSTRUMENTATION;

    return (allocations == before && sum == expected) ? 0 : 1;
}
