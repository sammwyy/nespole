cmake_minimum_required(VERSION 3.25)

file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" NESPOLE_VERSION ENCODING UTF-8)
if(NOT NESPOLE_VERSION MATCHES "^(0|[1-9][0-9]*)\\.(0|[1-9][0-9]*)\\.(0|[1-9][0-9]*)$")
    message(FATAL_ERROR "VERSION must contain a stable semantic version (MAJOR.MINOR.PATCH)")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS VERSION)

project(Nespole VERSION "${NESPOLE_VERSION}" LANGUAGES C CXX)

if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

function(nespole_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endfunction()

configure_file(cmake/version.hpp.in generated/version.hpp @ONLY)

add_subdirectory(core)
nespole_warnings(nespole_core)

add_subdirectory(mappers)
nespole_warnings(nespole_mappers)

include(CTest)
if(BUILD_TESTING)
    function(nespole_add_core_test target source test_name)
        add_executable(${target} ${source})
        target_link_libraries(${target} PRIVATE nespole_core nespole_mappers)
        nespole_warnings(${target})
        add_test(NAME ${test_name} COMMAND ${target} ${ARGN})
    endfunction()

    nespole_add_core_test(nespole-core-tests tests/nes.cpp nes-core)
endif()
