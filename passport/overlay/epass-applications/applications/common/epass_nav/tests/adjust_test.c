#include "epass_adjust.h"
#include <assert.h>
#include <stdio.h>

int main(void)
{
    epass_adjust_t a = {0};
    epass_adjust_begin(&a, 1, 1000);
    assert(!epass_adjust_poll(&a, 1399, NULL));
    assert(epass_adjust_end(&a, 1, 1399) == EPASS_ADJUST_SHORT);
    assert(a.dir == 0);

    epass_adjust_begin(&a, -1, 2000);
    assert(epass_adjust_end(&a, -1, 2500) == EPASS_ADJUST_LONG);
    assert(a.dir == 0);

    epass_adjust_begin(&a, 1, 3000);
    uint32_t held = 0;
    assert(epass_adjust_poll(&a, 3400, &held) && held == 400);
    assert(!epass_adjust_poll(&a, 3400, &held));
    assert(epass_adjust_poll(&a, 3580, &held) && held == 580);
    assert(epass_adjust_end(&a, 1, 3590) == EPASS_ADJUST_LONG);
    assert(!epass_adjust_poll(&a, 4000, &held));

    puts("adjust_test passed");
    return 0;
}
