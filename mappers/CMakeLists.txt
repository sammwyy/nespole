include(FetchContent)
FetchContent_Declare(nuked_opll
    URL https://codeload.github.com/nukeykt/Nuked-OPLL/tar.gz/1269cf5a783b65583b50fa2464d08be75830aaa0
    URL_HASH SHA256=a0c8f63205f85c745627cfe5f4dc8fbe7d506ea63b2f086ccab62c631e714833
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(nuked_opll)
add_library(nespole_opll STATIC "${nuked_opll_SOURCE_DIR}/opll.c")
target_include_directories(nespole_opll PUBLIC "${nuked_opll_SOURCE_DIR}")
set_target_properties(nespole_opll PROPERTIES POSITION_INDEPENDENT_CODE ON)

file(GLOB NESPOLE_MAPPER_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/nes/*.cpp")
list(SORT NESPOLE_MAPPER_SOURCES)

add_library(nespole_mappers STATIC ${NESPOLE_MAPPER_SOURCES})
target_link_libraries(nespole_mappers PUBLIC nespole_core PRIVATE nespole_opll)
target_include_directories(nespole_mappers PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(nespole_mappers PUBLIC cxx_std_20)
set_target_properties(nespole_mappers PROPERTIES CXX_EXTENSIONS OFF)

# Provide the mapper registry implementation to nespole_core consumers transparently.
target_link_libraries(nespole_core INTERFACE nespole_mappers)
