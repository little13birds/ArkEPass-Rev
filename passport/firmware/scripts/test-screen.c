/* Run in a temporary directory, never touch the real backlight. */
#define SCREEN_TEST
#define POWER_PATH "bl_power"
#include "passport-screen.c"
#include <assert.h>

static void key(int code, int value, int ms)
{
    struct input_event e = {.type=EV_KEY, .code=code, .value=value};
    e.input_event_sec = ms/1000;
    e.input_event_usec = ms%1000*1000;
    handle(e);
}

int main(void)
{
    FILE *f = fopen(POWER_PATH, "wx");
    assert(f && fputs("0\n",f) >= 0 && !fclose(f));
    key(KEY_0,0,10);
    key(KEY_1,1,20); key(KEY_1,0,40);
    assert(panel()==0);
    key(KEY_0,1,100); key(KEY_0,2,150); key(KEY_0,0,180);
    assert(panel()==4);
    key(KEY_0,1,190); key(KEY_0,0,205);
    assert(panel()==4);
    key(KEY_0,1,800); key(KEY_0,0,910);
    assert(panel()==0);
    key(KEY_0,1,1100); key(KEY_0,0,1900);
    assert(panel()==0);
    key(KEY_0,1,2200);
    handle((struct input_event){.type=EV_SYN,.code=SYN_DROPPED});
    handle((struct input_event){.type=EV_SYN,.code=SYN_REPORT});
    key(KEY_0,0,2350);
    assert(panel()==0);
    puts("PASS screen short toggle, repeat, bounce, orphan, long hold and lost events");
}
