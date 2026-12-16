cmake_minimum_required(VERSION 3.20)
project(SoundQuilt VERSION 0.2.0 LANGUAGES CXX)
if(MSVC)
    add_compile_options(/utf-8)
endif()

add_subdirectory(src)
add_subdirectory(apps/cli)

include(CTest)
include(GNUInstallDirs)

option(SOUNDQUILT_BUILD_GUI "Build the Qt desktop application" OFF)
if(SOUNDQUILT_BUILD_GUI)
    if(CMAKE_VERSION VERSION_LESS 3.22)
        message(FATAL_ERROR "The desktop target needs CMake 3.22 or later")
    endif()
    add_subdirectory(apps/desktop)
endif()

install(TARGETS soundquilt RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(FILES LICENSE README.md DESTINATION "${CMAKE_INSTALL_DOCDIR}")

if(BUILD_TESTING)
    add_test(
        NAME soundquilt_wav_cli
        COMMAND "${CMAKE_COMMAND}"
            "-DSOUNDQUILT=$<TARGET_FILE:soundquilt>"
            "-DPCM16_FIXTURE=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/pcm16.wav"
            "-DCASE_DIR=${CMAKE_CURRENT_BINARY_DIR}/wav-cli-tests"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_wav_cli.cmake"
    )

    add_executable(soundquilt_time_offset_test tests/time_offset_test.cpp)
    target_link_libraries(soundquilt_time_offset_test PRIVATE soundquilt_core)
    add_test(NAME soundquilt_time_offset COMMAND soundquilt_time_offset_test)

    add_executable(soundquilt_audio_quality_test tests/audio_quality_test.cpp)
    target_link_libraries(soundquilt_audio_quality_test PRIVATE soundquilt_core)
    add_test(NAME soundquilt_audio_quality COMMAND soundquilt_audio_quality_test)

    add_executable(soundquilt_audio_stitch_test tests/audio_stitch_test.cpp)
    target_link_libraries(soundquilt_audio_stitch_test PRIVATE soundquilt_core)
    add_test(NAME soundquilt_audio_stitch COMMAND soundquilt_audio_stitch_test)

    add_executable(soundquilt_audio_order_test tests/audio_order_test.cpp)
    target_link_libraries(soundquilt_audio_order_test PRIVATE soundquilt_core)
    add_test(NAME soundquilt_audio_order COMMAND soundquilt_audio_order_test)

    add_executable(soundquilt_audio_quality_plateau_test tests/audio_quality_plateau_test.cpp)
    target_link_libraries(soundquilt_audio_quality_plateau_test PRIVATE soundquilt_core)
    add_test(NAME soundquilt_audio_quality_plateau COMMAND soundquilt_audio_quality_plateau_test)

    add_executable(soundquilt_audio_quality_cluster_test tests/audio_quality_cluster_test.cpp)
    target_link_libraries(soundquilt_audio_quality_cluster_test PRIVATE soundquilt_core)
    add_test(NAME soundquilt_audio_quality_cluster COMMAND soundquilt_audio_quality_cluster_test)

    # The desktop session plan is a pure C++ helper and can be tested without Qt.
    add_executable(soundquilt_session_plan_test apps/desktop/session_plan_test.cpp)
    target_link_libraries(soundquilt_session_plan_test PRIVATE soundquilt_core)
    add_test(NAME soundquilt_session_plan COMMAND soundquilt_session_plan_test)

    file(GLOB regression_tests CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/*_regression_test.cpp")
    foreach(test_file IN LISTS regression_tests)
        get_filename_component(test_name "${test_file}" NAME_WE)
        add_executable(soundquilt_${test_name} "${test_file}")
        target_link_libraries(soundquilt_${test_name} PRIVATE soundquilt_core)
        add_test(NAME soundquilt_${test_name} COMMAND soundquilt_${test_name})
    endforeach()
endif()

set(CPACK_PACKAGE_NAME SoundQuilt)
set(CPACK_GENERATOR ZIP)
include(CPack)
