#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <sysutil/sysutil.h>
#include <io/pad.h>
#include <sys/process.h>
#include "game.h"
#include "game_view.h"
#include "gpu_renderer.h"
#include "game_audio.h"
#include "menu_audio.h"
#include "data_files.h"
#include "ps3_platform.h"

static volatile int app_exit;
static void sysutil_callback(uint64_t status, uint64_t param, void *userdata) {
    (void)param; (void)userdata;
    if (status == SYSUTIL_EXIT_GAME) app_exit = 1;
}
static unsigned map_buttons(uint32_t b) {
    unsigned v = 0;
    if (b & CELL_PAD_CTRL_UP) v |= IN_UP;
    if (b & CELL_PAD_CTRL_DOWN) v |= IN_DOWN;
    if (b & CELL_PAD_CTRL_LEFT) v |= IN_LEFT;
    if (b & CELL_PAD_CTRL_RIGHT) v |= IN_RIGHT;
    if (b & CELL_PAD_CTRL_CROSS) v |= IN_OK;
    if (b & CELL_PAD_CTRL_CIRCLE) v |= IN_BACK;
    if (b & CELL_PAD_CTRL_L1) v |= IN_L;
    if (b & CELL_PAD_CTRL_R1) v |= IN_R;
    if (b & CELL_PAD_CTRL_SQUARE) v |= IN_LIGHT;
    if (b & CELL_PAD_CTRL_TRIANGLE) v |= IN_PHONE;
    if (b & CELL_PAD_CTRL_START) v |= IN_PAUSE;
    if (b & CELL_PAD_CTRL_SELECT) v |= IN_HELP;
    return v;
}
int main(int argc, char **argv) {
    (void)argc; (void)argv;
    sysUtilRegisterCallback(0, sysutil_callback, NULL);
    ioPadInit(7);
    ps3_platform_init();
    if (gpu_init() < 0) return 1;
    game_audio_start();
    menu_audio_start();

    GameSave save;
    game_defaults(&save);
    ps3_load_save(&save);
    Game game;
    game_init(&game, &save, ps3_millis() ^ 0x51f15eedu);

    uint32_t previous = ps3_millis();
    uint32_t frame_accum = 0, frames = 0;
    unsigned fps = 60;
    uint32_t last_fps = previous;
    while (!app_exit && !game.quit) {
        sysUtilCheckCallback();
        uint32_t now = ps3_millis();
        uint32_t delta = now - previous;
        previous = now;
        if (delta > 100) delta = 100;

        CellPadData pad;
        memset(&pad, 0, sizeof(pad));
        ioPadGetData(0, &pad);
        unsigned pressed = 0, held = 0;
        if (pad.len) {
            held = map_buttons(pad.button[2]);
            pressed = map_buttons(pad.button[2] & ~ps3_previous_buttons());
            ps3_set_previous_buttons(pad.button[2]);
            int analog = (int)pad.button[6] - 128;
            if (analog > 18 || analog < -18)
                game_input(&game, 0, 0, analog);
        }
        game_input(&game, pressed, held, 0);
        game_tick(&game, delta);

        game_view_prepare(&game, now, now, 0);
        gpu_begin();
        game_view_draw(&game, fps, 0);
        gpu_end();

        frame_accum += delta;
        ++frames;
        if (now - last_fps >= 1000) {
            fps = frame_accum ? (frames * 1000u) / frame_accum : 60;
            frame_accum = frames = 0;
            last_fps = now;
        }
        if (game.dirty) {
            if (ps3_save_game(&game.save) == 0) game.dirty = 0;
        }
        ps3_sleep_until(previous + 16);
    }

    ps3_save_game(&game.save);
    menu_audio_stop();
    game_audio_stop();
    gpu_shutdown();
    ioPadEnd();
    ps3_platform_shutdown();
    sysProcessExit(0);
    return 0;
}
