#!/usr/bin/env python3
"""Make an application-only Nordic Secure DFU package for the e-paper clock.

The init packet copies the field layout of the package the clock accepted on
30 November 2026 (hardware 52, S112 0x126, CRC boot validation) and is signed with
the EPD-nRF5 repository key tools/priv.pem (ECDSA P-256, SHA-256).
"""
from argparse import ArgumentParser
from hashlib import sha256
from json import dumps
from pathlib import Path
from zipfile import ZIP_DEFLATED, ZipFile

from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec, utils


def varint(value):
    out = bytearray()
    while True:
        byte = value & 0x7F
        value >>= 7
        out.append(byte | (0x80 if value else 0))
        if not value:
            return bytes(out)


def field(number, wire, payload):
    key = varint(number << 3 | wire)
    return key + (varint(payload) if wire == 0 else varint(len(payload)) + payload)


def init_command(app, fw_version):
    digest = sha256(app).digest()[::-1]  # Nordic stores the SHA-256 little-endian
    return b"".join([
        field(1, 0, fw_version), field(2, 0, 52), field(3, 2, varint(0x126)),
        field(4, 0, 0), field(5, 0, 0), field(6, 0, 0), field(7, 0, len(app)),
        field(8, 2, field(1, 0, 3) + field(2, 2, digest)), field(9, 0, 0),
        field(10, 2, field(1, 0, 1) + field(2, 2, b"")),
    ])


def main():
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("bin", type=Path, help="Application binary that starts at 0x19000")
    parser.add_argument("key", type=Path, help="EPD-nRF5 tools/priv.pem")
    parser.add_argument("output", type=Path)
    parser.add_argument("--fw-version", type=lambda v: int(v, 0), default=0x21)
    args = parser.parse_args()

    app = args.bin.read_bytes()
    if not 0 < len(app) <= 0x27000 - 0x19000:
        raise SystemExit("Application does not fit below 0x27000.")
    init = init_command(app, args.fw_version)
    key = serialization.load_pem_private_key(args.key.read_bytes(), None)
    r, s = utils.decode_dss_signature(key.sign(init, ec.ECDSA(hashes.SHA256())))
    signature = r.to_bytes(32, "little") + s.to_bytes(32, "little")
    command = field(1, 0, 1) + field(2, 2, init)
    packet = field(2, 2, field(1, 2, command) + field(2, 0, 0) + field(3, 2, signature))

    name = "EPD-nRF52811-English"
    manifest = {"manifest": {"application": {"bin_file": name + ".bin", "dat_file": name + ".dat"}}}
    with ZipFile(args.output, "w", ZIP_DEFLATED) as archive:
        archive.writestr(name + ".bin", app)
        archive.writestr(name + ".dat", packet)
        archive.writestr("manifest.json", dumps(manifest, indent=4))
    print(f"{args.output}: {len(app)} bytes, fw_version 0x{args.fw_version:x}, "
          f"SHA-256 {sha256(args.output.read_bytes()).hexdigest()}")


if __name__ == "__main__":
    main()
