#!/usr/bin/env python3
"""Read or set the minute refresh mode of the SG3P/SG3Q e-paper clock firmware.

Modes: 0 = full three-colour refresh every minute
       1 = black/white partial refresh, waveform for 90 C
       2 = black/white partial refresh, waveform for the built-in sensor temperature
       3 = black/white partial refresh, waveform for --temp degrees C (SG3Q and later)
       4 = black/white partial refresh with the firmware's own waveform table (SG3S; default from SG3T)
A full refresh still happens on every hour and after every portal sync.
"""
import asyncio
from argparse import ArgumentParser

from bleak import BleakClient, BleakScanner

CONTROL = "62750002-d828-918d-fb46-b6c11c675aec"
VERSION = "62750003-d828-918d-fb46-b6c11c675aec"
STATES = {0: "not tested yet", 1: "working", 2: "switched off automatically (BUSY time out of range)"}


def describe(raw):
    if raw[:3] not in (b"SP1", b"SP2", b"SP3") or len(raw) < 11:
        raise SystemExit(f"Unexpected reply: {raw.hex(' ')}")
    mode, state = raw[3], raw[4]
    busy, partial, full = (raw[5] << 8 | raw[6]), (raw[7] << 8 | raw[8]), (raw[9] << 8 | raw[10])
    line = f"Mode {mode}"
    if raw[:3] in (b"SP2", b"SP3") and len(raw) >= 13:
        if mode == 3:
            line += f" ({raw[11]} C waveform)"
        sensor = raw[12] - 256 if raw[12] > 127 else raw[12]
        if mode == 4 and len(raw) >= 14:
            line += f" ({'uploaded' if raw[13] else 'built-in'} waveform table)"
    print(f"{line}; partial refresh {STATES.get(state, state)}.")
    print(f"Last partial BUSY time {busy} ms. Partial refreshes {partial}, full refreshes {full} since restart.")


async def main(args):
    device = await BleakScanner.find_device_by_filter(
        lambda d, a: args.device in (d.name, a.local_name), timeout=30)
    if device is None:
        raise SystemExit(f"{args.device} not found. Close the portal connection and try again.")
    queue = asyncio.Queue()
    async with BleakClient(device, timeout=15) as client:
        version = bytes(await client.read_gatt_char(VERSION)).rstrip(b"\0")
        if version not in (b"SG3P-nrf52811", b"SG3Q-nrf52811", b"SG3R-nrf52811", b"SG3S-nrf52811", b"SG3T-nrf52811"):
            raise SystemExit(f"This clock runs {version!r}; the 0x26 command needs SG3P or SG3Q.")
        if args.mode == 3 and version not in (b"SG3Q-nrf52811", b"SG3R-nrf52811", b"SG3S-nrf52811", b"SG3T-nrf52811"):
            raise SystemExit("Mode 3 needs SG3Q or SG3R.")
        await client.start_notify(CONTROL, lambda _, v: queue.put_nowait(bytes(v)))
        await asyncio.sleep(1.5)
        while not queue.empty():
            queue.get_nowait()  # discard the greeting sent when notifications start
        if args.mode is None:
            command = b"\x26"
        elif args.mode == 3:
            command = bytes([0x26, 3, args.temp])
        else:
            command = bytes([0x26, args.mode])
        await client.write_gatt_char(CONTROL, command, response=True)
        while True:
            raw = await asyncio.wait_for(queue.get(), 10)
            if raw[:2] == b"SP":
                break
        print(f"Firmware {version.decode()}.")
        describe(raw)
        if args.mode is not None:
            print("Saved in the clock settings. The next minute is a full refresh, then partial refresh starts.")


if __name__ == "__main__":
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("--device", required=True, help="Exact Bluetooth name of the clock")
    parser.add_argument("--mode", type=int, choices=(0, 1, 2, 3, 4), help="Omit to only read the status")
    parser.add_argument("--temp", type=int, default=None, help="Waveform temperature for mode 3 (0-100 C)")
    args = parser.parse_args()
    if args.mode == 3 and (args.temp is None or not 0 <= args.temp <= 100):
        parser.error("--mode 3 needs --temp between 0 and 100")
    asyncio.run(main(args))
