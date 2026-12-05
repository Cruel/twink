// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <variant>

namespace twink {

// Caller-owned namespace of opaque names and compact IDs. Numeric IDs and
// strings occupy distinct namespaces; no registry or application naming rules.
class ChannelId {
public:
    static ChannelId named(std::string name) { return ChannelId(std::move(name)); }
    static ChannelId compact(std::uint64_t id) noexcept { return ChannelId(id); }

    bool operator==(const ChannelId& other) const noexcept { return value_ == other.value_; }
    bool operator!=(const ChannelId& other) const noexcept { return !(*this == other); }
    const std::string* name() const noexcept { return std::get_if<std::string>(&value_); }
    const std::uint64_t* compact_id() const noexcept { return std::get_if<std::uint64_t>(&value_); }

private:
    explicit ChannelId(std::string name) : value_(std::move(name)) {}
    explicit ChannelId(std::uint64_t id) noexcept : value_(id) {}
    std::variant<std::string, std::uint64_t> value_;
};

} // namespace twink
