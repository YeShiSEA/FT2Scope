#!/usr/bin/env python3
"""Generate a tiny 4-channel XM demo module so the player can be tested immediately."""
import math
import struct
import sys

out = sys.argv[1] if len(sys.argv) > 1 else "demo.xm"

channels = 4
rows = 64
orders = [0, 0, 0, 0]

# --- module header (336 bytes) ---
hdr = bytearray()
hdr += b"Extended Module: "
hdr += b"FT2Scope Demo".ljust(20, b"\x00")
hdr += bytes([0x1A])
hdr += b"FastTracker v2.00   "
hdr += struct.pack("<H", 0x0104)
hdr += struct.pack("<I", 276)
hdr += struct.pack("<H", len(orders))
hdr += struct.pack("<H", 0)
hdr += struct.pack("<H", channels)
hdr += struct.pack("<H", 1)   # patterns
hdr += struct.pack("<H", 1)   # instruments
hdr += struct.pack("<H", 1)   # linear frequency table
hdr += struct.pack("<H", 6)   # speed
hdr += struct.pack("<H", 125) # BPM
hdr += bytes(orders) + bytes(256 - len(orders))
assert len(hdr) == 336, len(hdr)

# --- pattern (packed with leading 0 = uncompressed) ---
pat = bytearray()
pat += struct.pack("<I", 9)
pat += bytes([0])
pat += struct.pack("<h", rows)
pat += struct.pack("<H", 0)  # filled later
data = bytearray()
for r in range(rows):
    for c in range(channels):
        if c == 0 and r % 8 == 0:
            data += bytes([49, 1, 64, 0, 0])  # C-4, instrument 1, vol 64
        elif c == 1 and r % 16 == 8:
            data += bytes([52, 1, 48, 0, 0])  # E-4
        else:
            data += bytes(5)
pat += data
struct.pack_into("<H", pat, 7, len(data))

# --- instrument + one 16-bit sine sample ---
srate_len = 4410
sine = bytearray()
for i in range(srate_len):
    v = int(12000 * math.sin(2 * math.pi * 220 * i / 44100))
    sine += struct.pack("<h", v)

ins = bytearray(263)
ins[0:12] = b"Demo Sine\x00"[:12].ljust(12, b"\x00")
ins[22] = 0                       # type
struct.pack_into("<h", ins, 23, 1)  # numSamples
struct.pack_into("<i", ins, 25, 40) # sample header size

smp = bytearray(40)
struct.pack_into("<I", smp, 0, srate_len)
struct.pack_into("<I", smp, 4, 0)
struct.pack_into("<I", smp, 8, 0)
smp[12] = 64   # volume
smp[13] = 0    # finetune
smp[14] = 16   # 16-bit
smp[15] = 128  # panning
smp[16] = 0    # relative note
smp[17] = 10
smp[18:28] = b"Sine wave\x00"[:10].ljust(10, b"\x00")

with open(out, "wb") as f:
    f.write(hdr)
    f.write(pat)
    f.write(struct.pack("<I", 263))
    f.write(ins[:259])
    f.write(smp)
    f.write(sine)

print(f"Wrote {out} ({len(hdr) + len(pat) + 4 + len(ins) + len(smp) + len(sine)} bytes)")
