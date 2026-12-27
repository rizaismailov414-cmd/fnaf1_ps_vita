#ifndef FNAF_PS3_PLATFORM_H
#define FNAF_PS3_PLATFORM_H
#include <stdint.h>
#include "game.h"
int ps3_platform_init(void);
void ps3_platform_shutdown(void);
uint32_t ps3_millis(void);
void ps3_sleep_until(uint32_t deadline);
uint32_t ps3_previous_buttons(void);
void ps3_set_previous_buttons(uint32_t buttons);
int ps3_load_save(GameSave *save);
int ps3_save_game(const GameSave *save);
#endif
