#!/usr/bin/env python3
"""Generate the synthetic ARINC-622 application payloads used in fixtures.h.

Nothing here is a real reception. The payloads are encoded from first
principles so that libacars decodes them successfully, with a valid
ARINC-622 CRC:

* ADS-C periodic (tag 7) basic report, downlink, ARINC 745 field layout
  as decoded by libacars adsc.c (21-bit lat/lon, 16-bit alt / 4 ft,
  15-bit timestamp / 0.125 s, 7 flag bits).
* FANS-1/A CPDLC uplink, unaligned PER: header with message id 1 and no
  optional fields, element uM0 (UNABLE), no further elements.

ARINC-622 CRC: CRC-16/CCITT-FALSE over IMI + air registration + payload,
transmitted inverted, big-endian; libacars accepts a residue of 0x1D0F.

    python3 tests/acars_meta/gen_app_fixtures.py --check
re-derives the strings and checks them against fixtures.h.
"""
import re
import sys
from pathlib import Path


def crc16_ccitt_false(data, crc=0xFFFF):
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


def arinc_hex(imi, air_reg, payload):
    head = (imi + air_reg).encode("ascii")
    crc = crc16_ccitt_false(head + payload) ^ 0xFFFF
    full = payload + bytes([crc >> 8, crc & 0xFF])
    assert crc16_ccitt_false(head + full) == 0x1D0F, "CRC residue"
    return full.hex().upper()


def twos(v, bits):
    return v & ((1 << bits) - 1)


def adsc_basic_report(lat, lon, alt_ft, ts_s, flags):
    scale = 0xFFFFF / (180.0 - 90.0 / 2 ** 19)
    fields = [
        (twos(round(lat * scale), 21), 21),
        (twos(round(lon * scale), 21), 21),
        (twos(alt_ft // 4, 16), 16),
        (round(ts_s / 0.125), 15),
        (flags, 7),
    ]
    acc, n = 0, 0
    for v, bits in fields:
        acc = (acc << bits) | v
        n += bits
    assert n == 80
    return bytes([7]) + acc.to_bytes(10, "big")   # tag 7 + 10-byte report


AIR_REG = ".N123AB"
# accuracy 3, TCAS ok, no redundancy: (tcas << 4) | (accuracy << 1) | redundancy
ADSC = arinc_hex("ADS", AIR_REG, adsc_basic_report(18.4655, -66.1057, 35000, 1234.5, 0x16))
# uplink: 1 bit (no element sequence) + 2 bits (no ref no / timestamp)
#         + 6 bits msg id 1 + 8 bits element index 0 (uM0 UNABLE), padded
CPDLC = arinc_hex("AT1", AIR_REG, bytes([0x00, 0x80, 0x00]))

STRINGS = {
    "ADSC_TEXT": "M20AAB1234/PIKCPYA.ADS" + AIR_REG + ADSC,
    "CPDLC_TEXT": "- #MD/AA ATLXXYA.AT1" + AIR_REG + CPDLC,
}

if __name__ == "__main__":
    if "--check" in sys.argv:
        src = (Path(__file__).parent / "fixtures.h").read_text()
        bad = [k for k, v in STRINGS.items() if f'"{v}"' not in src]
        print("fixtures.h up to date" if not bad else f"stale: {bad}")
        sys.exit(1 if bad else 0)
    for k, v in STRINGS.items():
        print(f'#define FX_{k} "{v}"')
