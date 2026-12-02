import asyncio
from argparse import ArgumentParser
from datetime import datetime
from struct import unpack
from zoneinfo import ZoneInfo

from bleak import BleakClient, BleakScanner

CONTROL = '62750002-d828-918d-fb46-b6c11c675aec'
VERSION = '62750003-d828-918d-fb46-b6c11c675aec'
SG = ZoneInfo('Asia/Singapore')

async def main(clock_name):
    device = await BleakScanner.find_device_by_filter(
        lambda d, a: clock_name in (d.name, a.local_name), timeout=35,
    )
    if not device:
        raise SystemExit('The clock was not rediscovered after resync.')
    loop = asyncio.get_running_loop()
    deadline = loop.time() + 185
    queue = asyncio.Queue()

    async with BleakClient(device, timeout=15) as c:
        assert bytes(await c.read_gatt_char(VERSION)).startswith(b'SG3'), 'Not an SG3 English clock'
        await c.start_notify(CONTROL, lambda _, v: queue.put_nowait(bytes(v)))
        config = await asyncio.wait_for(queue.get(), 25)
        assert len(config) >= 13 and config[7] == 0x16 and config[11] == 2, config.hex(' ')

        previous_count = None
        previous_change = None
        while loop.time() < deadline:
            await c.write_gatt_char(CONTROL, b'\x25', response=True)
            raw = await asyncio.wait_for(queue.get(), 35)
            assert raw.startswith(b'SG3') and len(raw) == 20, raw.hex(' ')
            flags, _, _, *weather = unpack('>BIH7BbH', raw[3:])
            assert flags == 0
            count = weather[-1]
            if previous_count is None:
                print(f'Clock mode verified. Starting at {count} completed full redraws.')
            elif count != previous_count:
                now = loop.time()
                print(f'Completed full redraw {count} at {datetime.now(SG):%H:%M:%S} Singapore time.')
                if previous_change is not None:
                    interval = now - previous_change
                    if (count - previous_count) % 65536 == 1 and 48 <= interval <= 72:
                        print(f'Two consecutive full redraws confirmed, approximately {interval:.0f} seconds apart.')
                        return
                previous_change = now
            previous_count = count
            await asyncio.sleep(4)
    raise SystemExit('Could not verify the minute cadence before the observation ended.')

if __name__ == "__main__":
    parser = ArgumentParser(description="Observe two consecutive automatic full redraws without changing clock settings.")
    parser.add_argument("--device", required=True, help="Exact Bluetooth name of the clock")
    asyncio.run(main(parser.parse_args().device))
