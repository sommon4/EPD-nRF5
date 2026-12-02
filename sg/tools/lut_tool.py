#!/usr/bin/env python3
"""Load a mode 4 waveform table into the SG3S clock (RAM only) and switch to mode 4.

The table drives only pixels that change. Options let you correct the two facts that
come from related panels, not from this exact panel:
  --polarity        normal or swap (default swap: VSH1 drives white on this panel, tested 2 Dec 2026)
  --order last      LUTC block last instead of first
  --frames/--repeat drive strength (frames per repeat)
  --white-extra     extra frames that act only on pixels turning white (removes grey ghosts)
--builtin restores the firmware's own table (same as the defaults here).
"""
import asyncio
from argparse import ArgumentParser

from bleak import BleakClient, BleakScanner

CONTROL = "62750002-d828-918d-fb46-b6c11c675aec"
VERSION = "62750003-d828-918d-fb46-b6c11c675aec"
ROW, BLOCK, SIZE = 7, 42, 227
VSH1, VSL = 1, 2


def make_table(polarity, order, frames, repeat, white_extra=0):
    black, white = (VSH1, VSL) if polarity == "normal" else (VSL, VSH1)
    # RAM 0x26 old / 0x24 new: 00 LUTBB, 01 LUTWB (black->white), 10 LUTBW (white->black), 11 LUTWW
    pixel_luts = [0, white, black, 0]
    vs = [0] + pixel_luts if order == "first" else pixel_luts + [0]
    table = bytearray(SIZE)
    for block, code in enumerate(vs):
        base = block * BLOCK
        # Phase A: both changes. Phase B (optional): extra drive only for pixels that turn white.
        extra = (code << 6 if code == white else 0) | white_extra
        table[base:base + ROW] = bytes([repeat, code << 6 | frames, extra if white_extra else 0, 0, 0, 1, 1])
    table[224] = 0x02  # 50 Hz
    return bytes(table)


async def main(args):
    device = await BleakScanner.find_device_by_filter(
        lambda d, a: args.device in (d.name, a.local_name), timeout=30)
    if device is None:
        raise SystemExit(f"{args.device} not found. Close the portal connection and try again.")
    async with BleakClient(device, timeout=15) as client:
        version = bytes(await client.read_gatt_char(VERSION)).rstrip(b"\0")
        if version not in (b"SG3S-nrf52811", b"SG3T-nrf52811"):
            raise SystemExit(f"This clock runs {version!r}; mode 4 needs SG3S or SG3T.")
        if args.builtin:
            await client.write_gatt_char(CONTROL, b"\x27\xff", response=True)
            print("Restored the built-in table.")
        else:
            table = make_table(args.polarity, args.order, args.frames, args.repeat, args.white_extra)
            for start in range(0, SIZE, 16):
                chunk = table[start:start + 16]
                await client.write_gatt_char(CONTROL, bytes([0x27, start]) + chunk, response=True)
            print(f"Loaded table: polarity {args.polarity}, LUTC {args.order}, "
                  f"{args.frames} frames x {args.repeat}, extra white phase {args.white_extra} frames.")
        await client.write_gatt_char(CONTROL, b"\x26\x04", response=True)
        print("Mode 4 set. The next minute is a full refresh, then the table is used.")


if __name__ == "__main__":
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("--device", required=True)
    parser.add_argument("--polarity", choices=("normal", "swap"), default="swap")
    parser.add_argument("--order", choices=("first", "last"), default="first")
    parser.add_argument("--frames", type=int, default=15, choices=range(1, 64), metavar="1-63")
    parser.add_argument("--repeat", type=int, default=2, choices=range(1, 256), metavar="1-255")
    parser.add_argument("--white-extra", type=int, default=30, choices=range(0, 64), metavar="0-63",
                        help="extra frames per repeat that drive only pixels turning white")
    parser.add_argument("--builtin", action="store_true")
    asyncio.run(main(parser.parse_args()))
