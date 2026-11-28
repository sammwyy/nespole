
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>

#include "input.h"
#include "ppu.h"
#include "snes.h"
#include "statehandler.h"

static uint8_t reverse_byte(uint8_t b) {
  b = (uint8_t)(((b & 0xf0u) >> 4) | ((b & 0x0fu) << 4));
  b = (uint8_t)(((b & 0xccu) >> 2) | ((b & 0x33u) << 2));
  b = (uint8_t)(((b & 0xaau) >> 1) | ((b & 0x55u) << 1));
  return b;
}

static uint8_t encode_snes_delta(int16_t d) {
  bool neg = d < 0;
  int mag = neg ? -d : d;
  if(mag > 127) mag = 127;
  return reverse_byte((uint8_t)((neg ? 0x80u : 0x00u) | (uint8_t)mag));
}

static void reload_extended(Input* input) {
  if(input->type == 2) {
    // SNES Mouse: byte0=0x00, byte1=RMB|LMB|sens|0001, byte2=dy, byte3=dx (all MSB-first on wire)
    uint8_t b1 = reverse_byte((uint8_t)(
      ((input->extraButtons & 2u) ? 0x80u : 0u) |
      ((input->extraButtons & 1u) ? 0x40u : 0u) |
      ((input->sensitivity & 3u) << 4) | 0x01u
    ));
    uint8_t dy = encode_snes_delta(input->deltaY);
    uint8_t dx = encode_snes_delta(input->deltaX);
    input->latched32 = ((uint32_t)dx << 24) | ((uint32_t)dy << 16) | ((uint32_t)b1 << 8);
    input->deltaX = 0;
    input->deltaY = 0;
  } else if(input->type == 3) {
    // Super Scope: Fire, Cursor, Turbo, Pause, 0, 0, Offscreen, Noise(0), then 1s
    bool offscreen = (input->pointerX < 0 || input->pointerX >= 256 ||
                      input->pointerY < 0 || input->pointerY >= 239);
    uint8_t pkt = (uint8_t)(
      ((input->extraButtons & 1u) ? 0x01u : 0u) | // Fire
      ((input->extraButtons & 2u) ? 0x02u : 0u) | // Cursor
      ((input->extraButtons & 4u) ? 0x04u : 0u) | // Turbo
      ((input->extraButtons & 8u) ? 0x08u : 0u) | // Pause
      (offscreen ? 0x40u : 0u)
    );
    input->latched32 = 0xffffff00u | pkt;
    if(!offscreen && input->snes && input->snes->ppu) {
      input->snes->ppu->hCount = (uint16_t)(input->pointerX + 40);
      input->snes->ppu->vCount = (uint16_t)(input->pointerY + 1);
      input->snes->ppu->countersLatched = true;
      input->snes->ppu->ppu2openBus |= 0x40u;
    }
  }
}

Input* input_init(Snes* snes) {
  Input* input = calloc(1, sizeof(Input));
  input->snes = snes;
  input->type = 1;
  input->pointerX = -1;
  input->pointerY = -1;
  return input;
}

void input_free(Input* input) {
  free(input);
}

void input_reset(Input* input) {
  input->latchLine = false;
  input->latchedState = 0;
  input->latched32 = 0xffffffffu;
}

void input_handleState(Input* input, StateHandler* sh) {
  sh_handleBytes(sh, &input->type, NULL);
  sh_handleBools(sh, &input->latchLine, NULL);
  sh_handleWords(sh, &input->currentState, &input->latchedState, NULL);
  if(input->type != 1) {
    sh_handleInts(sh, &input->latched32, NULL);
    sh_handleWords(sh, (uint16_t*)&input->pointerX, (uint16_t*)&input->pointerY,
                       (uint16_t*)&input->deltaX, (uint16_t*)&input->deltaY, NULL);
    sh_handleBytes(sh, &input->extraButtons, &input->sensitivity, NULL);
  }
}

void input_latch(Input* input, bool value) {
  bool falling = input->latchLine && !value;
  input->latchLine = value;
  if(input->latchLine || falling) {
    input->latchedState = input->currentState;
    if(input->type >= 2) reload_extended(input);
  }
}

uint8_t input_read(Input* input) {
  if(input->type == 0) return 0;
  if(input->type == 1) {
    if(input->latchLine) input->latchedState = input->currentState;
    uint8_t ret = input->latchedState & 1;
    input->latchedState >>= 1;
    input->latchedState |= 0x8000;
    return ret;
  }
  if(input->latchLine) {
    if(input->type == 2) input->sensitivity = (uint8_t)((input->sensitivity + 1) % 3);
    return (uint8_t)(input->latched32 & 1u);
  }
  uint8_t ret = (uint8_t)(input->latched32 & 1u);
  uint32_t fill = (input->type == 2) ? 0u : 0x80000000u;
  input->latched32 = (input->latched32 >> 1) | fill;
  return ret;
}
