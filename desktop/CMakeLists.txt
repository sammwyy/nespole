include("${PROJECT_SOURCE_DIR}/cmake/DesktopDependencies.cmake")

add_library(nespole_desktop_data STATIC
    files/mods.cpp
    files/patch_file.cpp
    files/rom_registry.cpp
    services/desktop_settings.cpp
    cli/png.cpp
    cli/commands.cpp
)
target_include_directories(nespole_desktop_data PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${PROJECT_BINARY_DIR}/generated")
target_link_libraries(nespole_desktop_data PUBLIC
    nespole_core
    nespole_mappers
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
    target_link_options(nespole PRIVATE -municode)
endif()

if(NESPOLE_BUILD_DESKTOP)
    file(GLOB NESPOLE_UI_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/ui/*.cpp")
    list(SORT NESPOLE_UI_SOURCES)
    target_sources(nespole PRIVATE services/audio.cpp ${NESPOLE_UI_SOURCES})
    target_link_libraries(nespole PRIVATE wx::core wx::adv wx::base nespole_miniaudio)
    if(WIN32)
        target_link_libraries(nespole PRIVATE shell32)
    endif()
endif()

if(BUILD_TESTING)
    add_test(NAME nespole-version COMMAND nespole --version)
    string(REPLACE "." "[.]" version_pattern "${PROJECT_VERSION}")
    set_tests_properties(nespole-version PROPERTIES PASS_REGULAR_EXPRESSION "Nespole ${version_pattern}")

    add_executable(nespole-patch-tests "${PROJECT_SOURCE_DIR}/tests/patch.cpp")
    target_link_libraries(nespole-patch-tests PRIVATE nespole_desktop_data)
    nespole_warnings(nespole-patch-tests)
    add_test(NAME patch COMMAND nespole-patch-tests)
endif()
