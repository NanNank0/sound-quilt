cmake_minimum_required(VERSION 3.20)
project(SoundQuilt VERSION 0.1.0 LANGUAGES CXX)

add_subdirectory(src)
add_subdirectory(apps/cli)

include(CTest)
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
endif()
