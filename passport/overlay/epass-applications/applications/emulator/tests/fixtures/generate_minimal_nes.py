#!/usr/bin/env python3
"""Build a tiny original iNES test ROM (no asset or code copied from any game).

Output: minimal.nes (24 KiB = 16-byte header + 16 KiB PRG + 8 KiB CHR).
The 6502 program clears nametable 0, installs four background colours, enables
the background/left column, and loops forever. CHR-ROM has a 4-colour pattern.
It exists only to validate core loading/video in the host tests.
"""
from pathlib import Path
import sys

out = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().with_name("minimal.nes")
code = bytearray()
labels = {}
fixups = []
ORG = 0x8000


def pc():
    return ORG + len(code)


def emit(*b):
    code.extend(b)


def label(n):
    labels[n] = pc()


def branch(op, inst):
    emit(op, 0)
    fixups.append((len(code) - 1, inst))


def absop(op, addr):
    emit(op, addr & 0xff, addr >> 8)


emit(0x78, 0xD8)                      # SEI; CLD
emit(0xA2, 0x40); absop(0x8E, 0x4017)  # LDX #$40; STX $4017
emit(0xA2, 0xFF, 0x9A, 0xE8)          # LDX #$FF; TXS; INX
absop(0x8E, 0x2000); absop(0x8E, 0x2001); absop(0x8E, 0x4010)  # PPU/APU off
label("vwait1"); absop(0x2C, 0x2002); branch(0x10, "vwait1")
label("vwait2"); absop(0x2C, 0x2002); branch(0x10, "vwait2")
# Clear nametable 0 + attribute table: 1024 zero bytes through $2007.
emit(0xA9, 0x20); absop(0x8D, 0x2006)
emit(0xA9, 0x00); absop(0x8D, 0x2006)
emit(0xA9, 0x00, 0xA2, 0x00, 0xA0, 0x04)
label("clear"); absop(0x8D, 0x2007); emit(0xE8); branch(0xD0, "clear"); emit(0x88); branch(0xD0, "clear")
# Background palette $3F00: backdrop/black, brick red, green, white.
emit(0xA9, 0x3F); absop(0x8D, 0x2006)
emit(0xA9, 0x00); absop(0x8D, 0x2006)
for color in (0x0F, 0x16, 0x2A, 0x30):
    emit(0xA9, color); absop(0x8D, 0x2007)
emit(0xA9, 0x00); absop(0x8D, 0x2000)  # PPUCTRL: nametable 0, pattern table 0
emit(0xA9, 0x0A); absop(0x8D, 0x2001)  # PPUMASK: bg + left column
# Poll controller 1's A button and toggle PPUMASK grayscale while it is held.
# This makes the fixture verify the front-end -> core input path too.
label("forever")
emit(0xA9, 0x01); absop(0x8D, 0x4016)  # controller strobe high
emit(0xA9, 0x00); absop(0x8D, 0x4016)  # latch buttons
absop(0xAD, 0x4016)                    # A = controller 1 first button (bit 0)
emit(0x29, 0x01)                       # AND #$01
branch(0xF0, "not_a")
emit(0xA9, 0x0B)                       # bg + left column + grayscale
branch(0xD0, "set_mask")
label("not_a")
emit(0xA9, 0x0A)                       # bg + left column, colour
label("set_mask")
absop(0x8D, 0x2001)                    # PPUMASK
absop(0x4C, labels["forever"])
label("rti"); emit(0x40)                # NMI/IRQ: return

for pos, inst in fixups:
    target = labels[inst]
    code[pos] = (target - (ORG + pos + 1)) & 0xff

prg = bytearray(code + b"\xea" * (0x4000 - len(code)))
assert len(prg) == 0x4000


def put_vector(addr, target):
    # 16 KiB PRG is mirrored at $8000-$BFFF and $C000-$FFFF.
    off = (addr - 0xC000) & 0x3FFF
    prg[off:off + 2] = bytes([target & 0xff, target >> 8])


put_vector(0xFFFA, labels["rti"])
put_vector(0xFFFC, ORG)
put_vector(0xFFFE, labels["rti"])

# 512 CHR tiles. Each tile stores 8 low-plane bytes followed by 8 high-plane
# bytes. Every pixel uses colour index 0..3, so all four palette entries show.
chr_rom = bytearray()
for tile in range(512):
    low = [0xAA if row % 2 == 0 else 0x55 for row in range(8)]
    high = [0xF0 if row < 4 else 0x0F for row in range(8)]
    chr_rom += bytes(low + high)
assert len(chr_rom) == 8192

header = bytes([0x4E, 0x45, 0x53, 0x1A, 1, 1, 0x01, 0, 0, 0, 0, 0, 0, 0, 0, 0])
out.write_bytes(header + bytes(prg) + bytes(chr_rom))
print(f"wrote {out} ({out.stat().st_size} bytes), code={len(code)} bytes")
