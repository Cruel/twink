# Standalone comparison harness: both sides compile this identical source.
cmake_minimum_required(VERSION 3.16)
project(twink_reactive_benchmarks LANGUAGES CXX)

set(TWINK_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/.." CACHE PATH "Twink checkout to benchmark")
set(TWINK_STRICT ON)
set(TWINK_BUILD_TESTS OFF)
set(TWINK_BUILD_EXAMPLES OFF)
set(TWINK_INSTALL OFF)
include("${TWINK_SOURCE_DIR}/cmake/TwinkStrict.cmake")
twink_configure_strict_toolchain()
add_subdirectory("${TWINK_SOURCE_DIR}" twink)

foreach(name reactive reactive_parity)
    add_executable(twink_${name} ${name}.cpp)
    target_link_libraries(twink_${name} PRIVATE twink::math)
    twink_apply_strict_settings(twink_${name})
    if(EMSCRIPTEN)
        # Keep function names in Node CPU profiles.
        target_link_options(twink_${name} PRIVATE --profiling-funcs)
    endif()
endforeach()
# The parity executable changes the active rounding mode mid-stream. Without
# fenv-aware compilation, GCC may fold a constant Time::to_seconds() assuming
# round-to-nearest in one implementation but evaluate it at runtime in the
# other. Keep the timing executable on the normal optimization flags.
if(NOT EMSCRIPTEN)
    if(MSVC OR CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
        target_compile_options(twink_reactive_parity PRIVATE /fp:strict)
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(twink_reactive_parity PRIVATE -frounding-math)
    endif()
endif()
twink_record_strict_report("${CMAKE_CURRENT_BINARY_DIR}/twink_benchmark_flags_Release.txt" twink_reactive twink_reactive_parity)
