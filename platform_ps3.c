#include "ps3_platform.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/time.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sysutil/sysutil_sysparam.h>
#include <sysutil/sysutil_common.h>

static uint32_t previous_buttons;
int ps3_platform_init(void) {
    mkdir("/dev_hdd0/game/FNAF10001", 0777);
    mkdir("/dev_hdd0/game/FNAF10001/USRDIR", 0777);
    mkdir("/dev_hdd0/game/FNAF10001/USRDIR/data", 0777);
    return 0;
}
void ps3_platform_shutdown(void) {}
uint32_t ps3_millis(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (uint32_t)(tv.tv_sec * 1000u + tv.tv_usec / 1000u);
}
void ps3_sleep_until(uint32_t deadline) {
    uint32_t now = ps3_millis();
    if ((int32_t)(deadline - now) > 0) usleep((deadline - now) * 1000u);
}
uint32_t ps3_previous_buttons(void) { return previous_buttons; }
void ps3_set_previous_buttons(uint32_t b) { previous_buttons = b; }
static const char *save_path(void) {
    return "/dev_hdd0/game/FNAF10001/USRDIR/progress.sav";
}
int ps3_load_save(GameSave *save) {
    unsigned char data[128];
    FILE *f = fopen(save_path(), "rb");
    if (!f) return -1;
    size_t n = fread(data, 1, sizeof(data), f);
    fclose(f);
    return n == sizeof(data) ? game_decode_save(save, data) : -1;
}
int ps3_save_game(const GameSave *save) {
    unsigned char data[128];
    game_encode_save(save, data);
    FILE *f = fopen(save_path(), "wb");
    if (!f) return -1;
    size_t n = fwrite(data, 1, sizeof(data), f);
    int ok = n == sizeof(data) && fflush(f) == 0;
    fclose(f);
    return ok ? 0 : -1;
}
