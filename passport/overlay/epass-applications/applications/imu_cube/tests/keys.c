#define main imu_firmware_main
#include <assert.h>
static int held = -1, start = -1, repeat = -1;
#include "epass_game.h"
#define game_key_down(platform,key) ((int)(key) == held)
#define game_key_pressed(platform,key) ((int)(key) == start)
#define game_key_repeated(platform,key) ((int)(key) == repeat)
#include "epass_game.h"
#define game_input_update(p) ((void)0)
#include "../src/main.c"
#undef main
static app_t a;

static bool input(int down, int first, int re, unsigned ms)
{
    held = down;
    start = first;
    repeat = re;
    return process_imu_keys(&a, ms);
}

int main(void)
{
    a.view.online = true;
    attitude_reset(&a.attitude);
    assert(input(2,2,-1,10) && a.attitude.ready);
    assert(input(-1,-1,-1,30) && !a.view.locked);
    assert(input(0,0,-1,40) && input(0,-1,0,440) && input(-1,-1,-1,450));
    assert(a.view.tool == 0 && a.recenter_speed_idx == 1);
    assert(input(-1,1,-1,500) && a.view.tool == 1);
    assert(input(2,2,-1,510) && input(-1,-1,-1,590) && a.view.locked);
    assert(input(2,2,-1,620) && input(2,-1,-1,1200) && input(-1,-1,-1,1220));
    assert(a.view.relative && !a.view.locked);
    assert(input(-1,1,-1,1300) && a.view.tool == 2 && !a.view.relative);
    assert(input(3,3,-1,1500) && input(3,-1,-1,2050) && input(-1,-1,-1,2100));
    assert(a.view.show_data && input(-1,3,-1,2150) && !a.view.show_data);
    assert(!input(-1,3,-1,2180));
    puts("PASS IMU keys, calibration skip, speed, tool, hold, zero, debug, exit");
}
