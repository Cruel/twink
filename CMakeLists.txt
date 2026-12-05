cmake_minimum_required(VERSION 3.16)

project(twink VERSION 0.2.2 LANGUAGES CXX)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
include(CheckIncludeFileCXX)
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/TwinkStrict.cmake)

option(TWINK_STRICT "Enforce strict C++17 (no extensions), no-RTTI, and no-exceptions settings" OFF)
option(TWINK_BUILD_TESTS "Build twink tests" OFF)
option(TWINK_BUILD_EXAMPLES "Build twink examples" OFF)
option(TWINK_CALLGRIND_WITNESS "Enable optional native Callgrind scaling test" ON)
option(TWINK_INSTALL "Install twink targets and package files" ON)

twink_configure_strict_toolchain()

function(twink_apply_warnings target_name)
    if(MSVC OR CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
        target_compile_options(${target_name} PRIVATE /W4)
    else()
        target_compile_options(${target_name} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endfunction()

# Component 1: twink::math
# Canonical time, structured errors, fixed-point rate scaling, easing, curves,
# range remapping, interpolation, and reactive primitives.
add_library(twink_math
    src/math/config.cpp
    src/math/time.cpp
    src/math/easing.cpp
    src/math/reactive.cpp
)
add_library(twink::math ALIAS twink_math)
set_target_properties(twink_math PROPERTIES EXPORT_NAME math)

target_compile_features(twink_math PUBLIC cxx_std_17)
target_include_directories(twink_math
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
twink_apply_warnings(twink_math)
twink_apply_strict_settings(twink_math)

# Component 2: twink::evaluation
# Pure Animation Definitions, non-RTTI erasure seam, OutputLayout/EvaluationBuffer,
# Tweens, keyframes, procedural definitions, Timelines, playback-policy time mapping and Marker traversal.
add_library(twink_evaluation
    src/evaluation/evaluation.cpp
    src/evaluation/playback_time.cpp
    src/evaluation/playback_traversal.cpp
    src/evaluation/procedural.cpp
    src/evaluation/timeline.cpp
)
add_library(twink::evaluation ALIAS twink_evaluation)
set_target_properties(twink_evaluation PROPERTIES EXPORT_NAME evaluation)

target_link_libraries(twink_evaluation PUBLIC twink_math)
target_compile_features(twink_evaluation PUBLIC cxx_std_17)
twink_apply_warnings(twink_evaluation)
twink_apply_strict_settings(twink_evaluation)

# Component 3: twink::twink (full library)
# Standalone Players and lifecycle Events. Depends on twink::evaluation -> twink::math.
add_library(twink
    src/twink/twink.cpp
    src/twink/player_transport.cpp
)
add_library(twink::twink ALIAS twink)
set_target_properties(twink PROPERTIES EXPORT_NAME twink)

target_link_libraries(twink PUBLIC twink_evaluation)
target_compile_features(twink PUBLIC cxx_std_17)
twink_apply_warnings(twink)
twink_apply_strict_settings(twink)

if(TWINK_BUILD_TESTS)
    enable_testing()

    add_executable(twink_math_tests tests/math_tests.cpp)
    target_link_libraries(twink_math_tests PRIVATE twink::math)
    twink_apply_warnings(twink_math_tests)
    twink_apply_strict_settings(twink_math_tests)
    add_test(NAME twink_math_tests COMMAND twink_math_tests)

    add_executable(twink_reactive_tests tests/reactive_tests.cpp)
    target_link_libraries(twink_reactive_tests PRIVATE twink::math)
    twink_apply_warnings(twink_reactive_tests)
    twink_apply_strict_settings(twink_reactive_tests)
    # The reactive tests deliberately switch the floating-point environment.
    if(NOT EMSCRIPTEN)
        if(MSVC OR CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
            target_compile_options(twink_reactive_tests PRIVATE /fp:strict)
        elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
            target_compile_options(twink_reactive_tests PRIVATE -frounding-math)
        endif()
    endif()
    add_test(NAME twink_reactive_tests COMMAND twink_reactive_tests)

    add_executable(twink_evaluation_tests tests/evaluation_tests.cpp)
    target_link_libraries(twink_evaluation_tests PRIVATE twink::evaluation)
    twink_apply_warnings(twink_evaluation_tests)
    twink_apply_strict_settings(twink_evaluation_tests)
    add_test(NAME twink_evaluation_tests COMMAND twink_evaluation_tests)

    add_executable(twink_timeline_tests tests/timeline_tests.cpp)
    target_link_libraries(twink_timeline_tests PRIVATE twink::evaluation)
    if(NOT EMSCRIPTEN)
        find_package(Threads REQUIRED)
        target_link_libraries(twink_timeline_tests PRIVATE Threads::Threads)
        target_compile_definitions(twink_timeline_tests PRIVATE TWINK_TEST_CONCURRENT_SAMPLING=1)
    endif()
    twink_apply_warnings(twink_timeline_tests)
    twink_apply_strict_settings(twink_timeline_tests)
    add_test(NAME twink_timeline_tests COMMAND twink_timeline_tests)

    add_executable(twink_procedural_tests tests/procedural_tests.cpp)
    target_link_libraries(twink_procedural_tests PRIVATE twink::evaluation)
    twink_apply_warnings(twink_procedural_tests)
    twink_apply_strict_settings(twink_procedural_tests)
    add_test(NAME twink_procedural_tests COMMAND twink_procedural_tests)

    add_executable(twink_value_tween_tests tests/value_tween_tests.cpp)
    target_link_libraries(twink_value_tween_tests PRIVATE twink::evaluation)
    twink_apply_warnings(twink_value_tween_tests)
    twink_apply_strict_settings(twink_value_tween_tests)
    add_test(NAME twink_value_tween_tests COMMAND twink_value_tween_tests)

    add_executable(twink_curve_tests tests/curve_tests.cpp)
    target_link_libraries(twink_curve_tests PRIVATE twink::evaluation)
    twink_apply_warnings(twink_curve_tests)
    twink_apply_strict_settings(twink_curve_tests)
    add_test(NAME twink_curve_tests COMMAND twink_curve_tests)

    add_executable(twink_keyframe_tests tests/keyframe_tests.cpp)
    target_link_libraries(twink_keyframe_tests PRIVATE twink::evaluation)
    if(NOT EMSCRIPTEN)
        find_package(Threads REQUIRED)
        target_link_libraries(twink_keyframe_tests PRIVATE Threads::Threads)
        target_compile_definitions(twink_keyframe_tests PRIVATE TWINK_TEST_CONCURRENT_SAMPLING=1)
    endif()
    twink_apply_warnings(twink_keyframe_tests)
    twink_apply_strict_settings(twink_keyframe_tests)
    add_test(NAME twink_keyframe_tests COMMAND twink_keyframe_tests)

    if(TWINK_CALLGRIND_WITNESS AND NOT EMSCRIPTEN AND UNIX AND NOT APPLE)
        find_program(TWINK_VALGRIND_EXECUTABLE valgrind)
        find_program(TWINK_BASH_EXECUTABLE bash)
        check_include_file_cxx("valgrind/callgrind.h" TWINK_HAVE_CALLGRIND_H)
        if(TWINK_VALGRIND_EXECUTABLE AND TWINK_BASH_EXECUTABLE AND TWINK_HAVE_CALLGRIND_H)
            add_executable(twink_keyframe_lookup_witness tests/keyframe_lookup_witness.cpp)
            target_link_libraries(twink_keyframe_lookup_witness PRIVATE twink::evaluation)
            twink_apply_warnings(twink_keyframe_lookup_witness)
            twink_apply_strict_settings(twink_keyframe_lookup_witness)
            add_test(
                NAME twink_keyframe_lookup_witness
                COMMAND "${TWINK_BASH_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/keyframe_lookup_witness.sh"
                    --binary "$<TARGET_FILE:twink_keyframe_lookup_witness>"
            )
        endif()
    endif()

    add_executable(twink_math_consumer tests/consumers/math_consumer.cpp)
    target_link_libraries(twink_math_consumer PRIVATE twink::math)
    twink_apply_warnings(twink_math_consumer)
    twink_apply_strict_settings(twink_math_consumer)
    add_test(NAME twink_math_consumer COMMAND twink_math_consumer)

    add_executable(twink_evaluation_consumer tests/consumers/evaluation_consumer.cpp)
    target_link_libraries(twink_evaluation_consumer PRIVATE twink::evaluation)
    twink_apply_warnings(twink_evaluation_consumer)
    twink_apply_strict_settings(twink_evaluation_consumer)
    add_test(NAME twink_evaluation_consumer COMMAND twink_evaluation_consumer)

    add_executable(twink_playback_evaluation_tests tests/playback_evaluation_tests.cpp)
    target_link_libraries(twink_playback_evaluation_tests PRIVATE twink::evaluation)
    twink_apply_warnings(twink_playback_evaluation_tests)
    twink_apply_strict_settings(twink_playback_evaluation_tests)
    add_test(NAME twink_playback_evaluation_tests COMMAND twink_playback_evaluation_tests)

    add_executable(twink_playback_player_tests tests/playback_player_tests.cpp)
    target_link_libraries(twink_playback_player_tests PRIVATE twink::twink)
    twink_apply_warnings(twink_playback_player_tests)
    twink_apply_strict_settings(twink_playback_player_tests)
    add_test(NAME twink_playback_player_tests COMMAND twink_playback_player_tests)

    add_executable(twink_callback_tests tests/callback_tests.cpp)
    target_link_libraries(twink_callback_tests PRIVATE twink::twink)
    twink_apply_warnings(twink_callback_tests)
    twink_apply_strict_settings(twink_callback_tests)
    add_test(NAME twink_callback_tests COMMAND twink_callback_tests)

    add_executable(twink_manager_tests tests/manager_tests.cpp)
    target_link_libraries(twink_manager_tests PRIVATE twink::twink)
    twink_apply_warnings(twink_manager_tests)
    twink_apply_strict_settings(twink_manager_tests)
    add_test(NAME twink_manager_tests COMMAND twink_manager_tests)

    if(TWINK_STRICT)
        foreach(component math evaluation twink)
            if(component STREQUAL "twink")
                set(fixture full_shell)
            else()
                set(fixture ${component}_only)
            endif()
            add_executable(twink_certify_${component} tests/standalone_consumer/${fixture}.cpp)
            target_link_libraries(twink_certify_${component} PRIVATE twink::${component})
            twink_apply_warnings(twink_certify_${component})
            twink_apply_strict_settings(twink_certify_${component})
            add_test(NAME twink_certify_${component} COMMAND twink_certify_${component})
        endforeach()
    endif()

    add_executable(twink_full_consumer tests/consumers/full_consumer.cpp)
    target_link_libraries(twink_full_consumer PRIVATE twink::twink)
    twink_apply_warnings(twink_full_consumer)
    twink_apply_strict_settings(twink_full_consumer)
    add_test(NAME twink_full_consumer COMMAND twink_full_consumer)
endif()

if(TWINK_BUILD_EXAMPLES)
    add_executable(twink_managed_properties_example examples/managed_properties.cpp)
    target_link_libraries(twink_managed_properties_example PRIVATE twink::twink)
    twink_apply_warnings(twink_managed_properties_example)
    twink_apply_strict_settings(twink_managed_properties_example)

    add_executable(twink_pure_evaluation_example examples/pure_evaluation.cpp)
    target_link_libraries(twink_pure_evaluation_example PRIVATE twink::evaluation)
    twink_apply_warnings(twink_pure_evaluation_example)
    twink_apply_strict_settings(twink_pure_evaluation_example)

    add_executable(twink_procedural_example examples/procedural.cpp)
    target_link_libraries(twink_procedural_example PRIVATE twink::evaluation)
    twink_apply_warnings(twink_procedural_example)
    twink_apply_strict_settings(twink_procedural_example)

    add_executable(twink_keyframe_scrubbing_example examples/keyframe_scrubbing.cpp)
    target_link_libraries(twink_keyframe_scrubbing_example PRIVATE twink::evaluation)
    twink_apply_warnings(twink_keyframe_scrubbing_example)
    twink_apply_strict_settings(twink_keyframe_scrubbing_example)

    add_executable(twink_curve_path_example examples/curve_path.cpp)
    target_link_libraries(twink_curve_path_example PRIVATE twink::evaluation)
    twink_apply_warnings(twink_curve_path_example)
    twink_apply_strict_settings(twink_curve_path_example)

    add_executable(twink_timeline_scrubbing_example examples/timeline_scrubbing.cpp)
    target_link_libraries(twink_timeline_scrubbing_example PRIVATE twink::evaluation)
    twink_apply_warnings(twink_timeline_scrubbing_example)
    twink_apply_strict_settings(twink_timeline_scrubbing_example)

    add_executable(twink_target_tracking_example examples/target_tracking.cpp)
    target_link_libraries(twink_target_tracking_example PRIVATE twink::math)
    twink_apply_warnings(twink_target_tracking_example)
    twink_apply_strict_settings(twink_target_tracking_example)

    if(TWINK_BUILD_TESTS)
        foreach(example managed_properties pure_evaluation procedural keyframe_scrubbing curve_path timeline_scrubbing target_tracking)
            add_test(NAME twink_${example}_example COMMAND twink_${example}_example)
        endforeach()
    endif()
endif()

twink_record_strict_report(
    "${CMAKE_CURRENT_BINARY_DIR}/twink_strict_flags_$<IF:$<BOOL:$<CONFIG>>,$<CONFIG>,default>.txt"
    twink_math
    twink_evaluation
    twink
    twink_math_tests
    twink_reactive_tests
    twink_evaluation_tests
    twink_procedural_tests
    twink_timeline_tests
    twink_value_tween_tests
    twink_keyframe_tests
    twink_curve_tests
    twink_keyframe_lookup_witness
    twink_math_consumer
    twink_evaluation_consumer
    twink_full_consumer
    twink_certify_math
    twink_certify_evaluation
    twink_certify_twink
    twink_playback_evaluation_tests
    twink_playback_player_tests
    twink_manager_tests
    twink_callback_tests
    twink_managed_properties_example
    twink_pure_evaluation_example
    twink_procedural_example
    twink_keyframe_scrubbing_example
    twink_curve_path_example
    twink_target_tracking_example
    twink_timeline_scrubbing_example
)

if(TWINK_INSTALL)
    install(TARGETS twink_math twink_evaluation twink
        EXPORT TwinkTargets
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
        INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    )
    install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
    install(EXPORT TwinkTargets
        NAMESPACE twink::
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/twink
    )

    configure_package_config_file(
        cmake/TwinkConfig.cmake.in
        ${CMAKE_CURRENT_BINARY_DIR}/TwinkConfig.cmake
        INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/twink
    )
    write_basic_package_version_file(
        ${CMAKE_CURRENT_BINARY_DIR}/TwinkConfigVersion.cmake
        VERSION ${PROJECT_VERSION}
        COMPATIBILITY SameMajorVersion
    )
    configure_file(${CMAKE_CURRENT_BINARY_DIR}/TwinkConfig.cmake ${CMAKE_CURRENT_BINARY_DIR}/twink-config.cmake COPYONLY)
    configure_file(${CMAKE_CURRENT_BINARY_DIR}/TwinkConfigVersion.cmake ${CMAKE_CURRENT_BINARY_DIR}/twink-config-version.cmake COPYONLY)
    install(FILES
        ${CMAKE_CURRENT_BINARY_DIR}/TwinkConfig.cmake
        ${CMAKE_CURRENT_BINARY_DIR}/TwinkConfigVersion.cmake
        ${CMAKE_CURRENT_BINARY_DIR}/twink-config.cmake
        ${CMAKE_CURRENT_BINARY_DIR}/twink-config-version.cmake
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/twink
    )
endif()
