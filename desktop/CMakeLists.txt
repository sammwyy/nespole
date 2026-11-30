include("${PROJECT_SOURCE_DIR}/cmake/DesktopDependencies.cmake")

add_library(nespole_desktop_data STATIC
    files/mods.cpp
    files/patch_file.cpp
    files/tas_file.cpp
    files/rom_registry.cpp
    services/desktop_settings.cpp
    tools/extractor.cpp
    cli/png.cpp
    cli/commands.cpp
)
target_include_directories(nespole_desktop_data PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${PROJECT_BINARY_DIR}/generated")
target_link_libraries(nespole_desktop_data PUBLIC
    nespole_core
    nespole_mappers
    miniz
    nlohmann_json::nlohmann_json)
target_compile_features(nespole_desktop_data PUBLIC cxx_std_20)
if(NESPOLE_BUILD_DESKTOP)
    target_compile_definitions(nespole_desktop_data PUBLIC NESPOLE_BUILD_DESKTOP)
endif()
nespole_warnings(nespole_desktop_data)

add_executable(nespole main.cpp)
target_link_libraries(nespole PRIVATE nespole_desktop_data)
set_target_properties(nespole PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}")
nespole_warnings(nespole)
if(MINGW)
    set(nespole_mingw_subsys)
    if(NESPOLE_BUILD_DESKTOP)
        set(nespole_mingw_subsys -Wl,--subsystem,windows)
    endif()
    target_link_options(nespole PRIVATE -municode ${nespole_mingw_subsys} -static-libgcc -static-libstdc++ -Wl,-Bstatic -lpthread -Wl,-Bdynamic -Wl,--stack,8388608)
elseif(MSVC)
    if(NESPOLE_BUILD_DESKTOP)
        target_link_options(nespole PRIVATE /STACK:8388608 /SUBSYSTEM:WINDOWS /ENTRY:wmainCRTStartup)
    else()
        target_link_options(nespole PRIVATE /STACK:8388608)
    endif()
endif()

if(NESPOLE_BUILD_DESKTOP)
    find_package(Threads REQUIRED)
    if(WIN32)
        set(nespole_http_transport winhttp)
    else()
        find_package(CURL QUIET)
        if(CURL_FOUND)
            set(nespole_http_transport CURL::libcurl)
            set(nespole_has_curl ON)
        endif()
    endif()

    add_library(nespole_updates STATIC services/updates.cpp services/http.cpp)
    target_include_directories(nespole_updates PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}" "${PROJECT_BINARY_DIR}/generated")
    target_compile_features(nespole_updates PUBLIC cxx_std_20)
    target_link_libraries(nespole_updates PRIVATE nlohmann_json::nlohmann_json Threads::Threads ${nespole_http_transport})
    if(NOT WIN32 AND NOT nespole_has_curl)
        target_compile_definitions(nespole_updates PRIVATE NESPOLE_NO_LIBCURL)
    endif()
    nespole_warnings(nespole_updates)

    add_library(nespole_covers STATIC services/covers.cpp)
    target_include_directories(nespole_covers PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
    target_include_directories(nespole_covers SYSTEM PRIVATE "${stb_SOURCE_DIR}")
    target_link_libraries(nespole_covers PUBLIC nespole_core nespole_updates Threads::Threads)
    target_compile_features(nespole_covers PUBLIC cxx_std_20)
    nespole_warnings(nespole_covers)

    file(GLOB NESPOLE_UI_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/ui/*.cpp")
    list(SORT NESPOLE_UI_SOURCES)
    target_sources(nespole PRIVATE services/audio.cpp ${NESPOLE_UI_SOURCES})
    target_link_libraries(nespole PRIVATE wx::core wx::adv wx::base nespole_miniaudio nespole_covers nespole_updates ${CMAKE_DL_LIBS})
    if(TARGET wx::gl)
        target_link_libraries(nespole PRIVATE wx::gl)
    endif()
    if(WIN32)
        target_link_libraries(nespole PRIVATE shell32 winmm)
    endif()
endif()

if(BUILD_TESTING)
    add_test(NAME nespole-version COMMAND nespole --version)
    string(REPLACE "." "[.]" version_pattern "${PROJECT_VERSION}")
    set_tests_properties(nespole-version PROPERTIES PASS_REGULAR_EXPRESSION "Nespole ${version_pattern}")

    add_test(NAME nespole-help COMMAND nespole --help)
    set_tests_properties(nespole-help PROPERTIES PASS_REGULAR_EXPRESSION "nespole accuracycoin")

    if(NESPOLE_BUILD_DESKTOP)
        add_test(NAME desktop-help-after-option COMMAND nespole --null-audio --help)
        set_tests_properties(desktop-help-after-option PROPERTIES PASS_REGULAR_EXPRESSION "nespole accuracycoin")

        add_executable(nespole-update-tests "${PROJECT_SOURCE_DIR}/tests/updates.cpp")
        target_link_libraries(nespole-update-tests PRIVATE nespole_updates)
        nespole_warnings(nespole-update-tests)
        add_test(NAME release-version-comparison COMMAND nespole-update-tests)
    endif()

    add_test(NAME unicode-paths
        COMMAND "${CMAKE_COMMAND}"
            "-DCLI=$<TARGET_FILE:nespole>"
            "-DFIXTURE=$<TARGET_FILE:nespole-snes-tests>"
            -P "${PROJECT_SOURCE_DIR}/tests/unicode-paths.cmake")

    add_executable(nespole-patch-tests "${PROJECT_SOURCE_DIR}/tests/patch.cpp")
    target_link_libraries(nespole-patch-tests PRIVATE nespole_desktop_data)
    nespole_warnings(nespole-patch-tests)
    add_test(NAME patch COMMAND nespole-patch-tests)

    add_executable(nespole-tas-tests "${PROJECT_SOURCE_DIR}/tests/tas.cpp")
    target_link_libraries(nespole-tas-tests PRIVATE nespole_desktop_data miniz)
    nespole_warnings(nespole-tas-tests)
    add_test(NAME tas-playback COMMAND nespole-tas-tests "${PROJECT_BINARY_DIR}/tas-fixtures")
    set_tests_properties(tas-playback PROPERTIES FIXTURES_SETUP tas-files)

    add_test(NAME tas-cli COMMAND "${CMAKE_COMMAND}"
        "-DCLI=$<TARGET_FILE:nespole>"
        "-DFIXTURES=${PROJECT_BINARY_DIR}/tas-fixtures"
        -P "${PROJECT_SOURCE_DIR}/tests/tas-cli.cmake")
    set_tests_properties(tas-cli PROPERTIES FIXTURES_REQUIRED tas-files)

    add_test(NAME fds-cli COMMAND "${CMAKE_COMMAND}"
        "-DCLI=$<TARGET_FILE:nespole>"
        "-DFIXTURES=${PROJECT_BINARY_DIR}/fds-fixtures"
        -P "${PROJECT_SOURCE_DIR}/tests/fds-cli.cmake")
    set_tests_properties(fds-cli PROPERTIES FIXTURES_REQUIRED fds-files)

    set(NESPOLE_ACCURACYCOIN_ROM "" CACHE FILEPATH "Optional AccuracyCoin ROM for CTest")
    if(NESPOLE_ACCURACYCOIN_ROM)
        add_test(NAME accuracycoin COMMAND nespole accuracycoin "${NESPOLE_ACCURACYCOIN_ROM}"
            --png "${PROJECT_BINARY_DIR}/accuracycoin.png")
    endif()
endif()

include("${PROJECT_SOURCE_DIR}/cmake/ReleasePackaging.cmake")
