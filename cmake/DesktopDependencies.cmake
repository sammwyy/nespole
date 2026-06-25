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
