set(NESPOLE_MAPPER_FIXTURE_DIR "" CACHE PATH "Directory with optional externally supplied mapper test ROMs")

function(nespole_mapper_fixture name file sha256 frames)
    add_test(NAME "nes-mapper-fixture-${name}" COMMAND "${CMAKE_COMMAND}"
        "-DRUNNER=$<TARGET_FILE:nespole-mapper-tests>" "-DROOT=${NESPOLE_MAPPER_FIXTURE_DIR}"
        "-DFILE=${file}" "-DSHA256=${sha256}" "-DFRAMES=${frames}"
        -P "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/run-mapper-fixture.cmake")
    set_tests_properties("nes-mapper-fixture-${name}" PROPERTIES
        SKIP_REGULAR_EXPRESSION "^MAPPER FIXTURE NOT PROVIDED:")
endfunction()

# nes-test-roms@95d8f621ae55cee0d09b91519a8989ae0e64753b/mmc3_test/1-clocking.nes
nespole_mapper_fixture(mmc3-clocking mmc3-1-clocking.nes
    57c77c66edde8c45e17bda02691dd3c7fd0b270c1ec024dff4e11a7778dfaa37 300)

# nes-test-roms@95d8f621ae55cee0d09b91519a8989ae0e64753b/mmc3_test/4-scanline_timing.nes
nespole_mapper_fixture(mmc3-scanline-timing mmc3-4-scanline_timing.nes
    0474550dbf811bf1acda2178bf355edd5c100088479a09d881f84994c1690b82 600)
