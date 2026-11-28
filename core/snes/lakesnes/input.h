
#ifndef INPUT_H
#define INPUT_H

#include <stdint.h>
#include <stdbool.h>

typedef struct Input Input;

#include "snes.h"
#include "statehandler.h"

struct Input {
  Snes* snes;
  uint8_t type; // 0 = unplugged, 1 = joypad, 2 = mouse, 3 = superscope
  // latchline
  bool latchLine;
  // for controller
  uint16_t currentState; // actual state
  uint16_t latchedState;
  // for mouse / superscope
  uint32_t latched32;
  int16_t pointerX;
  int16_t pointerY;
  int16_t deltaX;
  int16_t deltaY;
  uint8_t extraButtons; // bit0=LMB/Fire, bit1=RMB/Cursor, bit2=Turbo, bit3=Pause
  uint8_t sensitivity;
};

Input* input_init(Snes* snes);
void input_free(Input* input);
void input_reset(Input* input);
void input_handleState(Input* input, StateHandler* sh);
void input_latch(Input* input, bool value);
uint8_t input_read(Input* input);

#endif
