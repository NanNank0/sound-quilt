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
endif()
