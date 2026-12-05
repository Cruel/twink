// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#pragma once

// Compile-time verification for C++17 and (when TWINK_STRICT_ENFORCED is set)
// strict C++17 (no extensions), disabled RTTI, and disabled exceptions.

#if defined(_MSVC_LANG)
#define TWINK_CPLUSPLUS _MSVC_LANG
#else
#define TWINK_CPLUSPLUS __cplusplus
#endif

#if TWINK_CPLUSPLUS < 201703L
#error "Twink requires C++17 or later."
#endif

#if defined(TWINK_STRICT_ENFORCED) && TWINK_STRICT_ENFORCED
#if TWINK_CPLUSPLUS != 201703L
#error "TWINK_STRICT requires exact C++17 standard (__cplusplus == 201703L)."
#endif

#if (defined(__GNUC__) || defined(__clang__)) && !defined(_MSC_VER)
#if !defined(__STRICT_ANSI__)
#error "TWINK_STRICT requires compiler extensions to be disabled (-std=c++17, not gnu++17)."
#endif
#if defined(__GXX_RTTI) || defined(__cpp_rtti)
#error "TWINK_STRICT requires RTTI to be disabled (-fno-rtti)."
#endif
#if defined(__EXCEPTIONS) || defined(__cpp_exceptions)
#error "TWINK_STRICT requires C++ exceptions to be disabled (-fno-exceptions)."
#endif
#elif defined(_MSC_VER)
#if defined(_CPPRTTI)
#error "TWINK_STRICT requires RTTI to be disabled (/GR-)."
#endif
#if defined(_CPPUNWIND)
#error "TWINK_STRICT requires C++ exceptions to be disabled (/EHs-c-)."
#endif
#if !defined(_HAS_EXCEPTIONS) || (_HAS_EXCEPTIONS != 0)
#error "TWINK_STRICT requires _HAS_EXCEPTIONS=0 on MSVC."
#endif
#else
#error "TWINK_STRICT compile-time verification does not recognize this compiler."
#endif
#endif

namespace twink {

struct BuildConfig {
    static constexpr long cxx_standard = TWINK_CPLUSPLUS;
#if defined(TWINK_STRICT_ENFORCED) && TWINK_STRICT_ENFORCED
    static constexpr bool strict_enforced = true;
#else
    static constexpr bool strict_enforced = false;
#endif
#if defined(__GXX_RTTI) || defined(__cpp_rtti) || defined(_CPPRTTI)
    static constexpr bool rtti_enabled = true;
#else
    static constexpr bool rtti_enabled = false;
#endif
#if defined(__EXCEPTIONS) || defined(__cpp_exceptions) || defined(_CPPUNWIND)
    static constexpr bool exceptions_enabled = true;
#else
    static constexpr bool exceptions_enabled = false;
#endif
};

// Runtime-linkable library build witnesses compiled inside each component archive.
// Calling these proves both linkage against the component and the actual flags
// used to compile the library archive itself.
struct ComponentBuildInfo {
    long cxx_standard;
    bool strict_enforced;
    bool rtti_enabled;
    bool exceptions_enabled;
};

ComponentBuildInfo math_build_info() noexcept;

} // namespace twink
