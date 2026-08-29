add_library(nespole_snes_hardware STATIC
    lakesnes/apu.c lakesnes/cart.c lakesnes/cpu.c lakesnes/dma.c lakesnes/dsp.c
    lakesnes/input.c lakesnes/ppu.c lakesnes/snes.c lakesnes/spc.c lakesnes/statehandler.c)
set_target_properties(nespole_snes_hardware PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
