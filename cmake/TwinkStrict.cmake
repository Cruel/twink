# Copyright (c) 2026 Thomas Edvalson
# SPDX-License-Identifier: MIT

include_guard(GLOBAL)

function(twink_configure_strict_toolchain)
    if(NOT TWINK_STRICT)
        return()
    endif()

    set(_is_msvc_frontend FALSE)
    if(MSVC OR CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
        set(_is_msvc_frontend TRUE)
    endif()

    if(_is_msvc_frontend)
        # Strip conflicting default CMake flags on MSVC/clang-cl so /GR- and /EHs-c-
        # take effect cleanly without D9025 override warnings.
        foreach(_flags_var
            CMAKE_CXX_FLAGS
            CMAKE_CXX_FLAGS_DEBUG
            CMAKE_CXX_FLAGS_RELEASE
            CMAKE_CXX_FLAGS_RELWITHDEBINFO
            CMAKE_CXX_FLAGS_MINSIZEREL
        )
            if(DEFINED ${_flags_var})
                string(REGEX REPLACE "(^| )[-/]EH[a-zA-Z0-9_-]*" "" _cleaned "${${_flags_var}}")
                string(REGEX REPLACE "(^| )[-/]GR-?" "" _cleaned "${_cleaned}")
                set(${_flags_var} "${_cleaned}" PARENT_SCOPE)
            endif()
        endforeach()
        set(TWINK_STRICT_COMPILE_OPTIONS "/permissive-" "/GR-" "/EHs-c-" "/Zc:__cplusplus" PARENT_SCOPE)
        set(TWINK_STRICT_COMPILE_DEFINITIONS "_HAS_EXCEPTIONS=0" "TWINK_STRICT_ENFORCED=1" PARENT_SCOPE)
        set(TWINK_STRICT_TOOLCHAIN_DESC "MSVC-frontend (${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION})" PARENT_SCOPE)
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|Clang|AppleClang)$")
        set(TWINK_STRICT_COMPILE_OPTIONS "-fno-rtti" "-fno-exceptions" PARENT_SCOPE)
        set(TWINK_STRICT_COMPILE_DEFINITIONS "TWINK_STRICT_ENFORCED=1" PARENT_SCOPE)
        set(TWINK_STRICT_TOOLCHAIN_DESC "GNU/Clang-frontend (${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION})" PARENT_SCOPE)
    else()
        message(FATAL_ERROR
            "TWINK_STRICT=ON cannot be enforced for unsupported C++ compiler "
            "'${CMAKE_CXX_COMPILER_ID}' (frontend='${CMAKE_CXX_COMPILER_FRONTEND_VARIANT}'). "
            "Supported toolchains: GNU, Clang, AppleClang, Emscripten (Clang), MSVC, clang-cl."
        )
    endif()
endfunction()

function(twink_apply_strict_settings target_name)
    set_target_properties(${target_name} PROPERTIES
        CXX_STANDARD 17
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
    )

    if(TWINK_STRICT)
        if(NOT DEFINED TWINK_STRICT_COMPILE_OPTIONS)
            message(FATAL_ERROR "twink_configure_strict_toolchain() must be called before twink_apply_strict_settings().")
        endif()
        target_compile_options(${target_name} PRIVATE ${TWINK_STRICT_COMPILE_OPTIONS})
        target_compile_definitions(${target_name} PRIVATE ${TWINK_STRICT_COMPILE_DEFINITIONS})
    endif()
endfunction()

function(twink_record_strict_report output_file)
    if(NOT TWINK_STRICT)
        return()
    endif()

    set(_targets ${ARGN})
    string(CONCAT _content
        "TWINK_STRICT=ON\n"
        "Compiler: ${CMAKE_CXX_COMPILER} (${TWINK_STRICT_TOOLCHAIN_DESC})\n"
        "Config: $<CONFIG>\n"
        "CMAKE_CXX_FLAGS: ${CMAKE_CXX_FLAGS}\n"
        "CMAKE_CXX_FLAGS_DEBUG: ${CMAKE_CXX_FLAGS_DEBUG}\n"
        "CMAKE_CXX_FLAGS_RELEASE: ${CMAKE_CXX_FLAGS_RELEASE}\n"
    )
    foreach(_t ${_targets})
        if(TARGET ${_t})
            string(APPEND _content
                "\n[target: ${_t}]\n"
                "  CXX_STANDARD=$<TARGET_PROPERTY:${_t},CXX_STANDARD>\n"
                "  CXX_STANDARD_REQUIRED=$<TARGET_PROPERTY:${_t},CXX_STANDARD_REQUIRED>\n"
                "  CXX_EXTENSIONS=$<TARGET_PROPERTY:${_t},CXX_EXTENSIONS>\n"
                "  COMPILE_OPTIONS=$<JOIN:$<TARGET_PROPERTY:${_t},COMPILE_OPTIONS>, >\n"
                "  COMPILE_DEFINITIONS=$<JOIN:$<TARGET_PROPERTY:${_t},COMPILE_DEFINITIONS>, >\n"
            )
        endif()
    endforeach()

    file(GENERATE OUTPUT "${output_file}" CONTENT "${_content}")
    string(JOIN " " _opts ${TWINK_STRICT_COMPILE_OPTIONS})
    string(JOIN " " _defs ${TWINK_STRICT_COMPILE_DEFINITIONS})
    message(STATUS "Twink strict build enabled: ${TWINK_STRICT_TOOLCHAIN_DESC}; options=[${_opts}]; defines=[${_defs}]")
endfunction()
