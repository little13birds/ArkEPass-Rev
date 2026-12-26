"""Verify the profile and the boot payloads embedded in a generated SD image."""

import json
from pathlib import Path
import struct
import subprocess
import sys


def property_value(dtb, node, prop, value_type="s"):
    return subprocess.check_output(
        ["fdtget", "-t", value_type, dtb, node, prop], text=True
    ).strip()


def verify_profile(dtb, board, common, rev):
    def symbol(label):
        return property_value(dtb, "/__symbols__", label)

    def cells(node, prop):
        return [int(cell, 16) for cell in property_value(dtb, node, prop, "x").split()]

    adc = board["battery_adc"]
    assert property_value(dtb, "/chosen", "passport,board-revision") == rev
    assert cells(symbol("vbat_sense"), "io-channels") == [
        cells(symbol("rtp"), "phandle")[0], adc["channel"],
    ]
    adc_pins = symbol("rtp_pins_0")
    assert property_value(dtb, adc_pins, "pins") == adc["pin"]
    assert property_value(dtb, adc_pins, "function") == "rtp"
    expected = [cells(adc_pins, "phandle")[0]]
    if "PA0" in board["keep_high_impedance"]:
        parked = symbol("passport_pa0_hiz")
        assert property_value(dtb, parked, "pins") == "PA0"
        assert property_value(dtb, parked, "function") == "gpio_in"
        assert property_value(dtb, parked, "bias-disable", "x") == ""
        expected += cells(parked, "phandle")
    assert cells(symbol("rtp"), "pinctrl-0") == expected

    spi = symbol(common["imu"]["controller"])
    assert property_value(dtb, spi, "status") == "okay"
    imu = f"{spi}/spidev@0"
    assert property_value(dtb, imu, "compatible") == "st,lsm6ds3tr-c"
    assert cells(imu, "spi-max-frequency") == [common["imu"]["initial_max_speed_hz"]]

    i2s = common["i2s"]
    assert property_value(dtb, symbol(i2s["controller"]), "status") == "okay"
    assert property_value(dtb, symbol(i2s["pinctrl"]), "pins").split() == [
        i2s["bclk"], i2s["soc_data_in"], i2s["soc_data_out"], i2s["lrclk_output"],
    ]
    cpu = "/passport-sound/simple-audio-card,cpu"
    assert cells(cpu, "dai-tdm-slot-num") == [i2s["slots"]]
    assert cells(cpu, "dai-tdm-slot-width") == [i2s["slot_width_bits"]]
    for prop in ("bitclock-master", "frame-master"):
        assert cells("/passport-sound", f"simple-audio-card,{prop}") == cells(cpu, "phandle")


def verify_sd(output):
    with (output / "sd_image.img").open("rb") as image:
        mbr = image.read(512)
        assert mbr[510:512] == b"\x55\xaa"
        parts = [struct.unpack_from("<II", mbr, 446 + index * 16 + 8) for index in range(4)]
        assert parts[:3] == [(2048, 16384), (18432, 81920), (100352, 524288)]
        assert parts[3] == (624640, 4294342655)
        for offset, name in [
            (8192, "u-boot-sunxi-with-spl.bin"),
            (512 * parts[0][0], "bootfs.vfat"),
            (512 * parts[1][0], "rootfs.ext4"),
        ]:
            image.seek(offset)
            data = (output / name).read_bytes()
            assert image.read(len(data)) == data, name


if __name__ == "__main__":
    directory, dtb, manifest, rev = sys.argv[1:]
    configuration = json.loads(Path(manifest).read_text(encoding="utf-8"))
    verify_profile(dtb, configuration["revisions"][rev], configuration["common"], rev)
    verify_sd(Path(directory))
    print(f"{rev}: ADC, pinctrl, SPI1, I2S and embedded SD payloads verified")
