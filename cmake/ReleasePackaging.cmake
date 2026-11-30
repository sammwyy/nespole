include(FetchContent)

if(NESPOLE_BUILD_DESKTOP AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set_target_properties(nespole PROPERTIES INSTALL_RPATH "$ORIGIN/lib")
    target_link_options(nespole PRIVATE "LINKER:--disable-new-dtags")
    install(TARGETS nespole RUNTIME_DEPENDENCY_SET release_libraries RUNTIME DESTINATION .)
    install(RUNTIME_DEPENDENCY_SET release_libraries
        PRE_EXCLUDE_REGEXES
            "^linux-vdso" "^ld-linux"
            "^lib(c|m|dl|pthread|rt|resolv|util|stdc[+][+]|gcc_s)\\.so"
        LIBRARY DESTINATION lib)

    find_path(gtk_schemas org.gtk.Settings.FileChooser.gschema.xml PATH_SUFFIXES share/glib-2.0/schemas)
    find_program(compile_schemas glib-compile-schemas)
    if(gtk_schemas AND compile_schemas)
        file(GLOB gtk_schema_files "${gtk_schemas}/org.gtk.Settings.*.gschema.xml")
        set(schema_output "${PROJECT_BINARY_DIR}/schemas")
        add_custom_command(OUTPUT "${schema_output}/gschemas.compiled"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${schema_output}"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${gtk_schema_files} "${schema_output}"
            COMMAND "${compile_schemas}" --strict "${schema_output}"
            DEPENDS ${gtk_schema_files} VERBATIM)
        add_custom_target(nespole_schemas DEPENDS "${schema_output}/gschemas.compiled")
        add_dependencies(nespole nespole_schemas)
        install(FILES "${schema_output}/gschemas.compiled" DESTINATION schemas)
    endif()
else()
    install(TARGETS nespole RUNTIME DESTINATION .)
endif()

install(FILES "${PROJECT_SOURCE_DIR}/README.md" "${PROJECT_SOURCE_DIR}/THIRD-PARTY.md" "${PROJECT_SOURCE_DIR}/VERSION" DESTINATION .)
install(FILES "${PROJECT_SOURCE_DIR}/LICENSE" DESTINATION . OPTIONAL)
install(FILES "${PROJECT_SOURCE_DIR}/core/snes/lakesnes/LICENSE.txt" DESTINATION licenses RENAME LakeSnes.txt)

FetchContent_GetProperties(miniz SOURCE_DIR miniz_SOURCE_DIR)
install(FILES "${miniz_SOURCE_DIR}/LICENSE" DESTINATION licenses RENAME miniz.txt)

FetchContent_GetProperties(nuked_opll SOURCE_DIR nuked_opll_SOURCE_DIR)
install(FILES "${nuked_opll_SOURCE_DIR}/LICENSE" DESTINATION licenses RENAME Nuked-OPLL.txt)

FetchContent_GetProperties(json SOURCE_DIR json_SOURCE_DIR)
install(FILES "${json_SOURCE_DIR}/LICENSE.MIT" DESTINATION licenses RENAME nlohmann-json.txt)

if(NESPOLE_BUILD_DESKTOP)
    FetchContent_GetProperties(wxWidgets SOURCE_DIR wxWidgets_SOURCE_DIR)
    FetchContent_GetProperties(miniaudio SOURCE_DIR miniaudio_SOURCE_DIR)
    install(FILES "${wxWidgets_SOURCE_DIR}/docs/licence.txt" DESTINATION licenses RENAME wxWidgets.txt)
    install(FILES "${miniaudio_SOURCE_DIR}/LICENSE" DESTINATION licenses RENAME miniaudio.txt)
endif()
