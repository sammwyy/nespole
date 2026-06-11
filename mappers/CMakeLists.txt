file(GLOB NESPOLE_MAPPER_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/nes/*.cpp")
list(SORT NESPOLE_MAPPER_SOURCES)

add_library(nespole_mappers STATIC ${NESPOLE_MAPPER_SOURCES})
target_link_libraries(nespole_mappers PUBLIC nespole_core)
target_include_directories(nespole_mappers PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(nespole_mappers PUBLIC cxx_std_20)
set_target_properties(nespole_mappers PROPERTIES CXX_EXTENSIONS OFF)

target_link_libraries(nespole_core INTERFACE nespole_mappers)
