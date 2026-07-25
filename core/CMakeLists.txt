add_library(nespole_core STATIC
    common/patch.cpp
    nes/apu.cpp
    nes/cartridge.cpp
    nes/cartridge_memory.cpp
    nes/cpu.cpp
    nes/fds_board.cpp
    nes/fds_disk.cpp
    nes/nes.cpp
    nes/ppu.cpp
    nes/rom_header.cpp
    nes/state.cpp
    nes/vs_system.cpp
)
target_include_directories(nespole_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(nespole_core PUBLIC cxx_std_20)
set_target_properties(nespole_core PROPERTIES CXX_EXTENSIONS OFF)
