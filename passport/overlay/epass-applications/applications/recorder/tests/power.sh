#!/bin/sh
# Run in a fresh temporary directory. Redirect sysfs access to fixture files.
set -eu
src=$1
mkdir -p power/BAT0
sed 's|/sys/class/power_supply/|power/|g' "$src/storage.c" > storage-power.c
cat > power-test.c <<'EOF'
#include "recorder.h"
#include <assert.h>
#include <string.h>
static void set(const char *file, const char *s)
{
    FILE *f = fopen(file, "w");
    assert(f && fputs(s, f) >= 0 && !fclose(f));
}
int main(void)
{
    assert(!battery_critical());
    set("power/BAT0/type","Battery\n");
    set("power/BAT0/status","Discharging\n");
    set("power/BAT0/capacity","3\n");
    assert(battery_critical());
    set("power/BAT0/status","Charging\n");
    assert(!battery_critical());
    set("power/BAT0/status","Discharging\n");
    set("power/BAT0/capacity","4\n");
    assert(!battery_critical());
    set("power/BAT0/capacity","?\n");
    assert(!battery_critical());
    puts("PASS critical battery, charging, unavailable and invalid capacity");
}
EOF
cc -O2 -ffunction-sections -fdata-sections -Wl,--gc-sections -I"$src" -I"$src/../common/epass_storage" power-test.c storage-power.c -o power-test
./power-test
