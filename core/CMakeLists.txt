add_subdirectory(snes)

include(FetchContent)
FetchContent_Declare(miniz
    URL https://codeload.github.com/richgel999/miniz/tar.gz/refs/tags/3.1.2
    URL_HASH SHA256=98468f8924934b723276680f85238b6c78bf1f8b49b4459cc9b7214a20e2e9fb
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(miniz)
target_compile_definitions(miniz PUBLIC MINIZ_NO_STDIO INTERFACE MINIZ_NO_ZLIB_COMPATIBLE_NAMES)

add_library(nespole_core STATIC
    common/cheat.cpp
    common/patch.cpp
    common/tas.cpp
    nes/apu.cpp
    nes/cartridge.cpp
    nes/cartridge_memory.cpp
    nes/controllers.cpp
    nes/cpu.cpp
    nes/fds_board.cpp
    nes/fds_disk.cpp
    nes/nes.cpp
    nes/nsf.cpp
    nes/onebus.cpp
    nes/ppu.cpp
    nes/rom_header.cpp
    nes/state.cpp
    nes/vs_system.cpp
    snes/cartridge.cpp
    snes/disassembly.cpp
    snes/snes.cpp
)
target_link_libraries(nespole_core PRIVATE nespole_snes_hardware miniz)
target_include_directories(nespole_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(nespole_core PUBLIC cxx_std_20)
set_target_properties(nespole_core PROPERTIES CXX_EXTENSIONS OFF)
