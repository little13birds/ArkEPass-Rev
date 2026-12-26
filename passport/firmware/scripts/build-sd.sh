#!/usr/bin/env bash
set -euo pipefail

if [[ $# != 2 || $1 != --rev ]]; then
    echo "Usage: $0 --rev rev1|rev2" >&2
    exit 2
fi
rev=$2
case "$rev" in
    rev1|rev2) ;;
    *) echo "Unknown board revision: $rev" >&2; exit 2 ;;
esac

root=$(cd -- "$(dirname -- "$0")/../.." && pwd)
stock="$root/sdk/a3.0-rc2-lf"
linux="$stock/build/linux-5.4.99"
images="$stock/images"
host="$stock/host"
fw="$root/firmware"
drivers="$fw/drivers"
overlay="$fw/rootfs-overlay"
scripts="$fw/scripts"
board_cfg="$root/hardware/board-revisions.json"
dest_dir="$root/out/sd-profiles"
jobs=${JOBS:-24}
export PATH="$host/bin:$host/sbin:$PATH"

[[ -f "$linux/Module.symvers" && -f "$images/rootfs.tar" ]]
mkdir -p "$dest_dir"
work=$(mktemp -d "$dest_dir/.working-$rev.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
out="$work/output"
mkdir -p "$out" "$work/modules" "$work/rootfs"

python3 - "$board_cfg" "$rev" >"$work/profile.h" <<'PY'
import json
import sys

config = json.load(open(sys.argv[1], encoding="utf-8"))
version = sys.argv[2]
board = config["revisions"][version]
adc = board["battery_adc"]
print(f'#define PASSPORT_REV "{version}"')
print(f'#define PASSPORT_ADC_PIN "{adc["pin"]}"')
print(f'#define PASSPORT_ADC_CHANNEL {adc["channel"]}')
print(f'#define PASSPORT_PARK_PA0 {int("PA0" in board["keep_high_impedance"])}')
PY

cpp -nostdinc -undef -x assembler-with-cpp -P -include "$work/profile.h" \
    "$drivers/profile.dts" >"$work/profile.dts"
dtc -@ -I dts -O dtb -o "$out/passport-$rev.dtbo" "$work/profile.dts"
cp -a "$images/dt" "$out/dt"
cp "$images/dtbs.its" "$out/"
cp "$images/"*.rgb565.gz "$out/"
base="$out/dt/base/devicetree-0.6.dtb"
fdtoverlay -i "$base" -o "$work/devicetree-0.6.dtb" "$out/passport-$rev.dtbo"
mv -- "$work/devicetree-0.6.dtb" "$base"

cp "$linux/sound/soc/sunxi/sun4i-i2s.c" "$work/modules/"
"$host/bin/arm-linux-gcc" -Os -Wall -Werror -s "$drivers/passport-screen.c" -o "$work/passport-screen"
cp "$drivers/passport-tac5242.c" "$work/modules/"
"$host/bin/arm-linux-gcc" -Os -Wall -Werror -s "$drivers/passport-clock.c" -ltinyalsa -o "$work/passport-clock"
patch --directory "$work/modules" -p1 <"$drivers/suniv-i2s-wss.patch"
printf '%s\n' 'obj-m := sun4i-i2s.o passport-tac5242.o' >"$work/modules/Makefile"
make -C "$linux" -j"$jobs" ARCH=arm CROSS_COMPILE="$host/bin/arm-linux-" \
    M="$work/modules" modules
"$host/bin/arm-linux-strip" --strip-debug \
    "$work/modules/sun4i-i2s.ko" "$work/modules/passport-tac5242.ko"

fakeroot -- bash -e -s -- "$images" "$work" "$overlay" "$rev" "$jobs" "$host" <<'SH'
images=$1 work=$2 overlay=$3 rev=$4 jobs=$5 host=$6
tree="$work/rootfs"
tar -xf "$images/rootfs.tar" -C "$tree"
version=5.4.99
moddir="$tree/lib/modules/$version/kernel/sound/soc"
install -m 0644 "$work/modules/sun4i-i2s.ko" "$moddir/sunxi/sun4i-i2s.ko"
install -m 0644 "$work/modules/passport-tac5242.ko" "$moddir/codecs/passport-tac5242.ko"
install -m 0755 "$overlay/S18passport-hw" "$tree/etc/init.d/S18passport-hw"
install -m 0755 "$work/passport-clock" "$tree/usr/bin/passport-clock"
install -m 0755 "$overlay/S17passport-screen" "$tree/etc/init.d/S17passport-screen"
install -m 0755 "$work/passport-screen" "$tree/usr/bin/passport-screen"
chown 0:0 "$tree/usr/bin/passport-clock" "$tree/usr/bin/passport-screen" "$tree/etc/init.d/S17passport-screen"
printf '%s\n' "$rev" >"$tree/etc/passport-revision"
chown 0:0 "$moddir/sunxi/sun4i-i2s.ko" "$moddir/codecs/passport-tac5242.ko" \
    "$tree/etc/init.d/S18passport-hw" "$tree/etc/passport-revision"
"$host/sbin/depmod" -a -b "$tree" "$version"
mksquashfs "$tree" "$work/out.squashfs" -noappend -comp lzo -processors "$jobs" -no-progress
SH

cp "$images/"{bootfs.vfat,rootfs.ext4,u-boot-sunxi-with-spl.bin,gensdimage.py} "$out/"
(
    cd "$out"
    mkimage -f dtbs.its dtbs.itb >"$work/mkimage.log"
    mcopy -o -i bootfs.vfat dtbs.itb ::dtbs.itb
    debugfs -w -R 'rm /rootfs.squashfs' rootfs.ext4
    debugfs -w -R "write $work/out.squashfs rootfs.squashfs" rootfs.ext4
    e2fsck -fn rootfs.ext4
    python3 gensdimage.py
)

fdtoverlay -i "$base" -o "$work/hsd.dtb" "$out/dt/screen/hsd.dtbo"
python3 "$scripts/verify-sd.py" "$out" "$work/hsd.dtb" "$board_cfg" "$rev"
mv -- "$out/sd_image.img" "$out/passport-a3.0-rc2-$rev-sd.img"
(
    cd "$out"
    sha256sum "passport-a3.0-rc2-$rev-sd.img" passport-"$rev".dtbo > SHA256SUMS
)
final="$dest_dir/a3.0-rc2-$rev-$(date +%Y%m%d-%H%M%S)"
mv -T --no-clobber -- "$out" "$final"
printf 'Verified SD profile: %s\n' "$final"
