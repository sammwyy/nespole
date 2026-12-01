cmake_minimum_required(VERSION 3.25)

file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" NESPOLE_VERSION ENCODING UTF-8)
if(NOT NESPOLE_VERSION MATCHES "^(0|[1-9][0-9]*)\\.(0|[1-9][0-9]*)\\.(0|[1-9][0-9]*)$")
    message(FATAL_ERROR "VERSION must contain a stable semantic version (MAJOR.MINOR.PATCH)")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS VERSION)

project(Nespole VERSION "${NESPOLE_VERSION}" LANGUAGES C CXX)

if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
elseif(MINGW)
    add_link_options(-static)
endif()

function(nespole_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endfunction()

option(NESPOLE_CORE_ONLY "Build only the emulation core, mappers, and core tests" OFF)
option(NESPOLE_BUILD_DESKTOP "Build the wxWidgets desktop UI alongside the desktop CLI" ON)

configure_file(cmake/version.hpp.in generated/version.hpp @ONLY)

add_subdirectory(core)
nespole_warnings(nespole_core)

add_subdirectory(mappers)
nespole_warnings(nespole_mappers)

include(CTest)
if(BUILD_TESTING)
    function(nespole_add_core_test target source test_name)
        add_executable(${target} ${source})
        target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/desktop")
        target_link_libraries(${target} PRIVATE nespole_core nespole_mappers)
        if(MINGW)
            target_link_options(${target} PRIVATE -Wl,--stack,8388608)
        elseif(MSVC)
            target_link_options(${target} PRIVATE /STACK:8388608)
        endif()
        nespole_warnings(${target})
        add_test(NAME ${test_name} COMMAND ${target} ${ARGN})
    endfunction()

    nespole_add_core_test(nespole-core-tests tests/nes.cpp nes-core)
    nespole_add_core_test(nespole-cheat-tests tests/cheats.cpp cheats)
    nespole_add_core_test(nespole-mapper-tests tests/mappers.cpp nes-mappers)
    nespole_add_core_test(nespole-ntdec-tests tests/ntdec.cpp nes-ntdec)
    nespole_add_core_test(nespole-txc-multicart-tests tests/txc_multicarts.cpp nes-txc-multicarts)
    nespole_add_core_test(nespole-sunsoft-fme7-tests tests/sunsoft_fme7.cpp nes-sunsoft-fme7)
    nespole_add_core_test(nespole-namco163-tests tests/namco163.cpp nes-namco163)
    nespole_add_core_test(nespole-bandai-tests tests/bandai.cpp nes-bandai "${CMAKE_CURRENT_BINARY_DIR}/bandai-fixtures")
    nespole_add_core_test(nespole-jy-asic-tests tests/jy_asic.cpp nes-jy-asic)
    nespole_add_core_test(nespole-txc-tests tests/txc.cpp nes-txc)
    nespole_add_core_test(nespole-homebrew-peripheral-tests tests/homebrew_peripherals.cpp nes-homebrew-peripherals)
    nespole_add_core_test(nespole-snes-tests tests/snes.cpp snes-core)
    nespole_add_core_test(nespole-fds-tests tests/fds.cpp nes-fds "${CMAKE_CURRENT_BINARY_DIR}/fds-fixtures")
    set_tests_properties(nes-fds PROPERTIES FIXTURES_SETUP fds-files)

    set(mapper_result_args)
    if(NOT NESPOLE_CORE_ONLY AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/desktop/CMakeLists.txt")
        list(APPEND mapper_result_args "-DCLI=$<TARGET_FILE:nespole>")
    endif()
    add_test(NAME nes-mapper-results COMMAND "${CMAKE_COMMAND}"
        "-DRUNNER=$<TARGET_FILE:nespole-mapper-tests>"
        "-DROOT=${CMAKE_CURRENT_BINARY_DIR}/mapper-result-fixtures" ${mapper_result_args}
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/mapper-result-tests.cmake")
    include(tests/mapper-fixtures.cmake)
endif()

if(NESPOLE_CORE_ONLY)
    return()
endif()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/desktop/CMakeLists.txt")
    add_subdirectory(desktop)
endif()
