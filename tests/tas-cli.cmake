function(run expected)
    execute_process(COMMAND "${CLI}" run ${ARGN}
        WORKING_DIRECTORY "${FIXTURES}"
        RESULT_VARIABLE code OUTPUT_VARIABLE output ERROR_VARIABLE error
        OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT code EQUAL 0 OR NOT output STREQUAL expected)
        message(FATAL_ERROR "Expected '${expected}', got '${output}' (exit ${code}): ${error}")
    endif()
    message(STATUS "${output}")
endfunction()

run("Played 3 / 3 TAS frames" pad.nes --movie pad.fm2)
if(UNIX AND EXISTS "/dev/stdin")
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E cat pad.nes
        COMMAND "${CLI}" run /dev/stdin --movie pad.fm2
        WORKING_DIRECTORY "${FIXTURES}"
        RESULTS_VARIABLE codes OUTPUT_VARIABLE output ERROR_VARIABLE error
        OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT codes STREQUAL "0;0" OR NOT output STREQUAL "Played 3 / 3 TAS frames")
        message(FATAL_ERROR "Expected 3 TAS frames from a piped ROM, got '${output}' (exit ${codes}): ${error}")
    endif()
    message(STATUS "Piped ROM: ${output}")
endif()
execute_process(COMMAND "${CLI}" run pad.nes --movie pad.fm2 --dip 0
    WORKING_DIRECTORY "${FIXTURES}" RESULT_VARIABLE dip_code ERROR_VARIABLE dip_error)
if(NOT dip_code EQUAL 1 OR NOT dip_error MATCHES "Cartridge has no DIP switches")
    message(FATAL_ERROR "Expected a DIP error for a TAS cartridge without switches: ${dip_error}")
endif()
run("Played 1 / 1 TAS frames" pad.nes --movie pad-binary.fm2)
file(COPY_FILE "${FIXTURES}/pad.fm2" "${FIXTURES}/映画.fm2")
run("Played 3 / 3 TAS frames" pad.nes --movie "映画.fm2")
set(save "${FIXTURES}/pad.sfc.sav")
file(WRITE "${save}" "existing save")
run("Played 2 / 3 TAS frames" pad.sfc --movie pad.bk2 --frames 2)
file(READ "${save}" contents)
if(NOT contents STREQUAL "existing save")
    message(FATAL_ERROR "TAS playback changed the normal SRAM file")
endif()
file(REMOVE "${save}")
run("Played 3 / 3 TAS frames" pad.sfc --movie pad.bk2)
if(EXISTS "${save}")
    message(FATAL_ERROR "TAS playback created a normal SRAM file")
endif()
