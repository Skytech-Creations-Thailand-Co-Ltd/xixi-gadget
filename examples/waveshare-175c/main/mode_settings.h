#pragma once
#include <stdbool.h>
#include <stdint.h>

// Bits 0 and 1 allow meeting and translation voice proposals respectively.
uint8_t og_board_mode_flags(void);
bool og_board_mode_save(unsigned index, bool voice);
