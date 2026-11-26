function(check_cli expected_code stdout_pattern stderr_pattern)
    execute_process(
        COMMAND "${SOUNDQUILT}" ${ARGN}
        RESULT_VARIABLE code
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error
    )
    if(NOT "${code}" STREQUAL "${expected_code}"
        OR NOT "${output}" MATCHES "${stdout_pattern}"
        OR NOT "${error}" MATCHES "${stderr_pattern}")
        message(FATAL_ERROR
            "soundquilt ${ARGN} returned ${code} (expected ${expected_code})\n"
            "stdout:\n${output}\nstderr:\n${error}")
    endif()
endfunction()

file(MAKE_DIRECTORY "${CASE_DIR}")
set(valid_file "${CASE_DIR}/声织 测试.wav")
set(invalid_file "${CASE_DIR}/invalid.wav")
configure_file("${PCM16_FIXTURE}" "${valid_file}" COPYONLY)
file(WRITE "${invalid_file}" "This is an ordinary text file.\n")

check_cli(0
    "Format: 16-bit PCM[\r\n]+Channels: 1[\r\n]+Sample rate: 8000 Hz[\r\n]+Frames: 8[\r\n]+Duration: 0[.]001 s"
    "^$"
    "${valid_file}")
check_cli(2 "^$" "Usage: soundquilt <wav-file>")
check_cli(2 "^$" "Usage: soundquilt <wav-file>" "${valid_file}" "${valid_file}")
check_cli(1 "^$" "Could not read the file" "${CASE_DIR}/missing.wav")
check_cli(1 "^$" "Could not read the file" "${invalid_file}")

check_cli(0 "start_s\tend_s.*score\tflags[\r\n]+0[.]000000\t0[.]001000" "^$" analyze "${valid_file}")
check_cli(2 "^$" "soundquilt analyze" analyze)
check_cli(2 "^$" "segment-seconds" analyze "${valid_file}" "0")
check_cli(1 "^$" "Could not read the file" analyze "${invalid_file}")
