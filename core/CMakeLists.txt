add_library(nespole_core STATIC
    nes/cartridge_memory.cpp
    nes/rom_header.cpp
)
target_include_directories(nespole_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(nespole_core PUBLIC cxx_std_20)
set_target_properties(nespole_core PROPERTIES CXX_EXTENSIONS OFF)
