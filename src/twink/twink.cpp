// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#include <twink/twink.hpp>

namespace twink {

ComponentBuildInfo twink_build_info() noexcept {
    return ComponentBuildInfo{
        BuildConfig::cxx_standard,
        BuildConfig::strict_enforced,
        BuildConfig::rtti_enabled,
        BuildConfig::exceptions_enabled,
    };
}

} // namespace twink
