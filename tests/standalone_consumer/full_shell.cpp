// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#include <chrono>
#include <iostream>

#include <twink/twink.hpp>

int main() {
    const auto info = twink::twink_build_info();
    if (!info.strict_enforced || info.rtti_enabled || info.exceptions_enabled || info.cxx_standard != 201703L) {
        std::cerr << "twink::twink archive did not satisfy strict C++17/no-RTTI/no-exceptions.\n";
        return 1;
    }
    if (!twink::BuildConfig::strict_enforced || twink::BuildConfig::rtti_enabled ||
        twink::BuildConfig::exceptions_enabled || twink::BuildConfig::cxx_standard != 201703L) {
        std::cerr << "Standalone full consumer did not satisfy strict C++17/no-RTTI/no-exceptions.\n";
        return 1;
    }

    std::cout << "standalone_full_consumer passed\n";
    return 0;
}
