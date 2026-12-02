"""Install an application-only Nordic DFU package on an EPD-nRF5 e-paper clock over Bluetooth (macOS/Linux/Windows with bleak).

Example (first install from the factory firmware):
  python3 install_clock.py --device NRF_EPD_XXXX --install ../firmware/sg3t-dfu.zip --sha256 <value from SHA256SUMS>
"""
import asyncio
import json
import struct
from argparse import ArgumentParser
from hashlib import sha256
from pathlib import Path
from zipfile import ZipFile
from zlib import crc32

from bleak import BleakClient, BleakScanner

DFU = "0000fe59-0000-1000-8000-00805f9b34fb"
TRIGGER = "8ec90003-f315-4f60-9fb8-838830daea50"
CONTROL = "8ec90001-f315-4f60-9fb8-838830daea50"
PACKET = "8ec90002-f315-4f60-9fb8-838830daea50"
VERSION = "62750003-d828-918d-fb46-b6c11c675aec"
CAPABILITY = "62750004-d828-918d-fb46-b6c11c675aec"


async def scan(seconds):
    return await BleakScanner.discover(timeout=seconds, return_adv=True)


async def application_status(clock_name, timeout=18):
    device = await BleakScanner.find_device_by_filter(
        lambda dev, adv: clock_name in (dev.name, adv.local_name), timeout=timeout
    )
    if device is None:
        return None
    async with BleakClient(device, timeout=8) as client:
        version = bytes(await client.read_gatt_char(VERSION)).rstrip(b"\0")
        feature = client.services.get_characteristic(CAPABILITY)
        capability = bytes(await client.read_gatt_char(feature)).rstrip(b"\0") if feature else b""
        return version, capability


async def enter_update(clock_name, from_version):
    before = await scan(8)
    apps = [d for d, adv in before.values() if clock_name in (d.name, adv.local_name)]
    if not apps:
        found = await BleakScanner.find_device_by_filter(
            lambda dev, adv: clock_name in (dev.name, adv.local_name), timeout=28
        )
        if found is not None:
            apps.append(found)
    if len(apps) != 1:
        raise RuntimeError(f"Expected one {clock_name}, found {len(apps)}.")
    app = apps[0]
    response = asyncio.Queue()
    disconnected = asyncio.Event()
    async with BleakClient(app, disconnected_callback=lambda _: disconnected.set(), timeout=10) as client:
        version = bytes(await client.read_gatt_char(VERSION)).rstrip(b"\0")
        print(f"Current firmware version on {clock_name}: {version!r}")
        if from_version != b"any" and version != from_version:
            raise RuntimeError(f"Unexpected firmware on the selected clock: {version!r}")
        trigger = client.services.get_characteristic(TRIGGER)
        if trigger is None or trigger.service_uuid.lower() != DFU:
            raise RuntimeError("Expected Nordic Bluetooth update trigger is absent.")
        print(f"Verified {clock_name} and its update service. Requesting update mode.")
        await client.start_notify(trigger, lambda _, value: response.put_nowait(bytes(value)))
        await client.write_gatt_char(trigger, b"\x01", response=True)
        answer = await asyncio.wait_for(response.get(), timeout=8)
        if answer != b"\x20\x01\x01":
            raise RuntimeError(f"Clock did not accept update mode: {answer.hex(' ')}")
        await asyncio.wait_for(disconnected.wait(), timeout=12)
    after = await scan(22)
    candidates = [
        device for device, adv in after.values()
        if device.address not in before and "DfuTarg" in (adv.local_name, device.name) and DFU in adv.service_uuids
    ]
    if len(candidates) != 1:
        raise RuntimeError(f"Expected one newly appearing DfuTarg, found {len(candidates)}.")
    print("Found the Nordic update endpoint after the clock restarted.")
    return candidates[0]


class Transfer:
    def __init__(self, client):
        self.client = client
        self.responses = asyncio.Queue()
        self.control = client.services.get_characteristic(CONTROL)
        self.packet = client.services.get_characteristic(PACKET)
        if (self.control is None or self.packet is None
                or self.control.service_uuid.lower() != DFU or self.packet.service_uuid.lower() != DFU):
            raise RuntimeError("Expected Nordic update characteristics are absent.")
        self.chunk_size = min(self.packet.max_write_without_response_size, 100)

    async def start(self):
        await self.client.start_notify(self.control, lambda _, value: self.responses.put_nowait(bytes(value)))
        await self.request(0x02, struct.pack("<H", 0), "Configure packet reporting")

    async def request(self, opcode, payload, stage):
        await asyncio.wait_for(
            self.client.write_gatt_char(self.control, bytes([opcode]) + payload, response=True),
            timeout=12,
        )
        answer = await asyncio.wait_for(self.responses.get(), timeout=18)
        if len(answer) < 3 or answer[:2] != bytes([0x60, opcode]):
            raise RuntimeError(f"{stage}: unexpected response {answer.hex(' ')}")
        if answer[2] != 1:
            extended = f", detail 0x{answer[3]:02x}" if len(answer) >= 4 else ""
            raise RuntimeError(f"{stage}: updater rejected request (0x{answer[2]:02x}{extended}).")
        return answer[3:]

    async def select(self, kind, label):
        reply = await self.request(0x06, bytes([kind]), "Select " + label)
        return struct.unpack("<III", reply)

    async def send_object(self, kind, content, start, end, label):
        await self.request(0x01, struct.pack("<BI", kind, end - start), "Prepare " + label)
        for offset in range(start, end, self.chunk_size):
            await self.client.write_gatt_char(
                self.packet, content[offset:min(end, offset + self.chunk_size)], response=False
            )
            await asyncio.sleep(0.024)
        await asyncio.sleep(0.12)
        reply = await self.request(0x03, b"", "Verify " + label)
        offset, checksum = struct.unpack("<II", reply)
        if offset != end or checksum != crc32(content[:end]):
            raise RuntimeError(f"{label}: clock returned the wrong byte count or checksum at offset {offset}.")
        await self.request(0x04, b"", "Accept " + label)


async def install(args):
    if args.sha256 and sha256(args.install.read_bytes()).hexdigest() != args.sha256.lower():
        raise RuntimeError("The DFU package does not match the expected SHA-256.")
    with ZipFile(args.install) as archive:
        package = json.loads(archive.read("manifest.json"))["manifest"]
        if set(package) != {"application"}:
            raise RuntimeError("Expected an application-only package.")
        image = package["application"]
        init_packet = archive.read(image["dat_file"])
        application = archive.read(image["bin_file"])
    if not 0 < len(application) <= 57344:
        raise RuntimeError("Application exceeds the 56 KiB flash budget.")

    device = await enter_update(args.device, args.from_version.encode())
    all_bytes_sent = False
    try:
        async with BleakClient(device, timeout=12) as client:
            transfer = Transfer(client)
            await transfer.start()
            maximum, offset, checksum = await transfer.select(1, "update metadata")
            if len(init_packet) > maximum or len(init_packet) == 0:
                raise RuntimeError("Update metadata is outside the bootloader's supported size.")
            if offset > len(init_packet) or checksum != crc32(init_packet[:offset]):
                raise RuntimeError("Bootloader already has metadata for a different transfer.")
            await transfer.send_object(1, init_packet, 0, len(init_packet), "update metadata")
            print("The bootloader accepted the application metadata.")
            maximum, offset, checksum = await transfer.select(2, "application")
            if not 0 < maximum <= 65536 or offset or checksum:
                raise RuntimeError("Unexpected transfer state in the bootloader.")
            for start in range(0, len(application), maximum):
                end = min(start + maximum, len(application))
                try:
                    await transfer.send_object(2, application, start, end, f"application bytes {start}–{end}")
                except (asyncio.TimeoutError, TimeoutError):
                    if end != len(application) or client.is_connected:
                        raise
                    print("The updater disconnected during the final acknowledgement. Checking the running firmware.")
                    break
                print(f"Transferred and verified {end:,}/{len(application):,} bytes.")
            all_bytes_sent = True
    except Exception as exc:
        print(f"Transfer stopped: {exc}", flush=True)
    if all_bytes_sent:
        print("Checking the clock after restart.")
    else:
        print("Waiting for the clock's updater to time out and return to the clock.")
    loop = asyncio.get_running_loop()
    deadline = loop.time() + 140
    while loop.time() < deadline:
        try:
            status = await application_status(args.device, timeout=10)
        except Exception as exc:
            print(f"Reconnect check: {exc}")
            await asyncio.sleep(3)
            continue
        if status is None:
            continue
        version, capability = status
        print(f"Clock online. Version {version!r}, capability {capability!r}.")
        return all_bytes_sent and version == args.expected_version.encode()
    print("Clock did not reappear in normal mode before the reconnect deadline.")
    return False


if __name__ == "__main__":
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("--install", type=Path, required=True, help="The application-only DFU zip to install")
    parser.add_argument("--device", required=True, help="Exact Bluetooth name of the clock")
    parser.add_argument("--from-version", default="any",
                        help="Refuse to start unless the clock reports this version (default: any)")
    parser.add_argument("--expected-version", default="SG3T-nrf52811", help="Version the clock must report afterwards")
    parser.add_argument("--sha256", help="Expected SHA-256 of the DFU zip (recommended; see firmware/SHA256SUMS)")
    args = parser.parse_args()
    try:
        raise SystemExit(0 if asyncio.run(install(args)) else 1)
    except Exception as exc:
        raise SystemExit(str(exc))
