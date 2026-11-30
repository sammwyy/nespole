include(FetchContent)

function(nespole_desktop_dep name url digest)
    FetchContent_Declare(${name}
        URL "${url}"
        URL_HASH "SHA256=${digest}"
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE ${ARGN})
    FetchContent_MakeAvailable(${name})
    set(${name}_SOURCE_DIR "${${name}_SOURCE_DIR}" PARENT_SCOPE)
endfunction()

set(JSON_BuildTests OFF CACHE BOOL "" FORCE)
nespole_desktop_dep(json
    https://codeload.github.com/nlohmann/json/tar.gz/refs/tags/v3.11.3
    0d8ef5af7f9794e3263480193c491549b2ba6cc74bb018906202ada498a79406)

if(NESPOLE_BUILD_DESKTOP)
    set(wxBUILD_SHARED OFF CACHE BOOL "Build wxWidgets statically" FORCE)
    set(wxBUILD_SAMPLES OFF CACHE BOOL "Do not build wxWidgets samples" FORCE)
    set(wxBUILD_TESTS OFF CACHE BOOL "Do not build wxWidgets tests" FORCE)
    set(wxBUILD_DEMOS OFF CACHE BOOL "Do not build wxWidgets demos" FORCE)
    set(wxBUILD_BENCHMARKS OFF CACHE BOOL "Do not build wxWidgets benchmarks" FORCE)
    set(wxBUILD_LOCALES OFF CACHE BOOL "Do not build wxWidgets translation catalogs" FORCE)
    set(wxBUILD_INSTALL OFF CACHE BOOL "Do not install wxWidgets" FORCE)
    set(wxUSE_OPENGL ON CACHE BOOL "Enable wxGLCanvas hardware-accelerated OpenGL presenter" FORCE)
    set(wxUSE_EXPAT OFF CACHE BOOL "Do not build the unused XML/expat dependency" FORCE)
    set(wxUSE_NANOSVG OFF CACHE BOOL "Do not build unused SVG support" FORCE)
    set(wxUSE_XML OFF CACHE BOOL "Do not build wxXML" FORCE)
    set(wxUSE_XRC OFF CACHE BOOL "Do not build wxXRC" FORCE)
    set(wxUSE_HTML OFF CACHE BOOL "Do not build wxHTML" FORCE)
    set(wxUSE_HELP OFF CACHE BOOL "Do not build the wxWidgets help subsystem" FORCE)
    set(wxUSE_WXHTML_HELP OFF CACHE BOOL "Do not build wxHTML help" FORCE)
    set(wxUSE_AUI OFF CACHE BOOL "Do not build wxAUI" FORCE)
    set(wxUSE_PROPGRID OFF CACHE BOOL "Do not build wxPropertyGrid" FORCE)
    set(wxUSE_RIBBON OFF CACHE BOOL "Do not build wxRibbon" FORCE)
    set(wxUSE_STC OFF CACHE BOOL "Do not build wxStyledTextCtrl" FORCE)
    set(wxUSE_MEDIACTRL OFF CACHE BOOL "Do not build wxMediaCtrl" FORCE)
    set(wxUSE_RICHTEXT OFF CACHE BOOL "Do not build wxRichTextCtrl" FORCE)
    set(wxUSE_WEBVIEW OFF CACHE BOOL "Do not build wxWebView" FORCE)
    set(wxUSE_DEBUGREPORT OFF CACHE BOOL "Do not build wxDebugReport" FORCE)
    set(wxUSE_WEBREQUEST OFF CACHE BOOL "The frontend does not use wxWebRequest" FORCE)
    set(wxUSE_SOUND OFF CACHE BOOL "Emulator audio uses miniaudio instead of wxSound" FORCE)
    set(wxUSE_LIBSDL OFF CACHE BOOL "Do not link SDL for unused wxSound support" FORCE)
    set(wxUSE_LIBNOTIFY OFF CACHE BOOL "Do not link libnotify for unused notifications" FORCE)
    set(wxUSE_XTEST OFF CACHE BOOL "Do not link XTest for unused UI simulation support" FORCE)
    set(wxUSE_SECRETSTORE OFF CACHE BOOL "The frontend does not use wxSecretStore" FORCE)
    set(wxUSE_GTKPRINT OFF CACHE BOOL "The frontend does not print" FORCE)

    nespole_desktop_dep(wxWidgets
        https://github.com/wxWidgets/wxWidgets/releases/download/v3.2.8/wxWidgets-3.2.8.tar.bz2
        c74784904109d7229e6894c85cfa068f1106a4a07c144afd78af41f373ee0fe6)
    nespole_desktop_dep(miniaudio
        https://codeload.github.com/mackron/miniaudio/tar.gz/refs/tags/0.11.25
        b900edcffe979816e2560a0580b9b1216d674b4f17fbadeca8f777a7f8ab0274
        SOURCE_SUBDIR unused)
    nespole_desktop_dep(stb
        https://codeload.github.com/nothings/stb/tar.gz/6b5799bae8a1fe3792691ef4b72ae26434c3e799
        87e9ecd2d2e0cb8fa35bf5a93ea6ca3999595ea4f0a4738ed1aac0a34cbd4da9)

    find_package(Threads REQUIRED)
    add_library(nespole_miniaudio STATIC "${miniaudio_SOURCE_DIR}/miniaudio.c")
    target_include_directories(nespole_miniaudio SYSTEM PUBLIC "${miniaudio_SOURCE_DIR}")
    target_link_libraries(nespole_miniaudio PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
    if(UNIX)
        target_link_libraries(nespole_miniaudio PRIVATE m)
    endif()
endif()
