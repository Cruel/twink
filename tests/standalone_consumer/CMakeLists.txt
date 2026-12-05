cmake_minimum_required(VERSION 3.16)

project(twink_standalone_consumer LANGUAGES CXX)

# Exercise both lowercase and capitalized package discovery with COMPONENTS.
find_package(twink CONFIG REQUIRED COMPONENTS math evaluation twink)
find_package(Twink CONFIG REQUIRED COMPONENTS math evaluation twink)

function(consumer_apply_strict target_name)
    set_target_properties(${target_name} PROPERTIES
        CXX_STANDARD 17
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
    )
    if(MSVC OR CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
        target_compile_options(${target_name} PRIVATE /W4 /permissive- /GR- /EHs-c- /Zc:__cplusplus)
        target_compile_definitions(${target_name} PRIVATE _HAS_EXCEPTIONS=0 TWINK_STRICT_ENFORCED=1)
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|Clang|AppleClang)$")
        target_compile_options(${target_name} PRIVATE -Wall -Wextra -Wpedantic -fno-rtti -fno-exceptions)
        target_compile_definitions(${target_name} PRIVATE TWINK_STRICT_ENFORCED=1)
    else()
        message(FATAL_ERROR "Unsupported compiler '${CMAKE_CXX_COMPILER_ID}' for strict standalone consumer.")
    endif()
endfunction()

add_executable(standalone_math_consumer math_only.cpp)
target_link_libraries(standalone_math_consumer PRIVATE twink::math)
consumer_apply_strict(standalone_math_consumer)

add_executable(standalone_evaluation_consumer evaluation_only.cpp)
target_link_libraries(standalone_evaluation_consumer PRIVATE twink::evaluation)
consumer_apply_strict(standalone_evaluation_consumer)

add_executable(standalone_full_consumer full_shell.cpp)
target_link_libraries(standalone_full_consumer PRIVATE twink::twink)
consumer_apply_strict(standalone_full_consumer)
