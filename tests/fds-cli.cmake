function(run_ok)
    execute_process(COMMAND "${CLI}" run ${ARGN}
        WORKING_DIRECTORY "${FIXTURES}"
        RESULT_VARIABLE code OUTPUT_VARIABLE output ERROR_VARIABLE error
        OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT code EQUAL 0)
        message(FATAL_ERROR "Expected success for 'nespole run ${ARGN}', got exit ${code}: ${error}")
    endif()
    message(STATUS "${output}")
endfunction()

set(ENV{XDG_CONFIG_HOME} "${FIXTURES}/empty-config")
set(ENV{APPDATA} "${FIXTURES}/empty-config")
file(REMOVE_RECURSE "${FIXTURES}/empty-config")
file(MAKE_DIRECTORY "${FIXTURES}/empty-config")

# Missing BIOS fails cleanly when no explicit BIOS is given and config dir has none
execute_process(COMMAND "${CLI}" run game.fds --frames 2
    WORKING_DIRECTORY "${FIXTURES}"
    RESULT_VARIABLE no_bios_code ERROR_VARIABLE no_bios_error)
if(NOT no_bios_code EQUAL 1 OR NOT no_bios_error MATCHES "BIOS")
    message(FATAL_ERROR "Expected BIOS error without --bios, got exit ${no_bios_code}: ${no_bios_error}")
endif()

# Headered .fds with --bios and --disk-side
run_ok(game.fds --bios disksys.rom --disk-side 1B --frames 3)

# Headerless .fds with --bios and scripted disk swaps
run_ok(game-headerless.fds --bios disksys.rom --input swap.txt --frames 4)

# Quick Disk .qd with --bios and --disk-side eject
run_ok(game.qd --bios disksys.rom --disk-side eject --frames 2)

# Out-of-range --disk-side fails cleanly
execute_process(COMMAND "${CLI}" run game.fds --bios disksys.rom --disk-side 2A --frames 1
    WORKING_DIRECTORY "${FIXTURES}"
    RESULT_VARIABLE bad_side_code ERROR_VARIABLE bad_side_error)
if(NOT bad_side_code EQUAL 1 OR NOT bad_side_error MATCHES "Disk side")
    message(FATAL_ERROR "Expected disk side error for 2A on 2-side disk, got exit ${bad_side_code}: ${bad_side_error}")
endif()
