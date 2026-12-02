#!/usr/bin/env python3
"""Build the v1.10 nRF52811 application using GNU Arm Embedded GCC."""
from argparse import ArgumentParser
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from subprocess import run
from xml.etree import ElementTree

parser = ArgumentParser(description=__doc__)
parser.add_argument("source", type=Path, help="Path to the patched EPD-nRF5 v1.10 source")
parser.add_argument("output", type=Path, help="Directory for the application and build files")
parser.add_argument("--prefix", default="arm-none-eabi-", help="Toolchain executable prefix")
args = parser.parse_args()
source = args.source.resolve()
output = args.output.resolve()
output.mkdir(parents=True, exist_ok=True)
keil_path = source / "Keil"
project = ElementTree.parse(keil_path / "EPD-nRF52.uvprojx")
target = next(t for t in project.findall("./Targets/Target") if t.findtext("TargetName") == "nRF52811_xxAA")
options = target.find("./TargetOption/TargetArmAds/Cads/VariousControls")

def project_path(value):
    return (keil_path / value.replace("\\", "/")).resolve()

includes = [project_path(p) for p in options.findtext("IncludePath").split(";") if p]
defines = options.findtext("Define").split()
sdk = source / "SDK/17.1.0_ddde560"
mdk = sdk / "modules/nrfx/mdk"
common = ["-mcpu=cortex-m4", "-mthumb", "-mabi=aapcs", "-mfloat-abi=soft", "-flto"]
# The SDK is written for pre-C23 GNU extensions.
cflags = common + ["-std=gnu11", "-Oz", "-ffunction-sections", "-fdata-sections"]
cflags += [f"-D{value}" for value in defines]
cflags += [f"-I{path}" for path in includes]
sources = []
for element in target.findall(".//FilePath"):
    file = project_path(element.text)
    if file.name == "arm_startup_nrf52811.s":
        file = mdk / "gcc_startup_nrf52811.S"
    if file.name == "app_error_handler_keil.c":
        file = file.with_name("app_error_handler_gcc.c")
    if file.name == "SEGGER_RTT_Syscalls_KEIL.c":
        continue
    if file.suffix in {".c", ".S"}:
        sources.append(file)

def compile_source(file):
    object_file = output / (file.stem + ".o")
    run([args.prefix + "gcc", *cflags, "-c", str(file), "-o", str(object_file)], check=True)
    return str(object_file)

with ThreadPoolExecutor(max_workers=6) as pool:
    objects = list(pool.map(compile_source, sources))

elf = output / "EPD-nRF52811-English.elf"
hexfile = elf.with_suffix(".hex")
run([args.prefix + "gcc", *common, "--specs=nano.specs", "--specs=nosys.specs",
     "-L", str(mdk), "-T", str(sdk / "gcc_nrf52.ld"),
     f"-Wl,--gc-sections,-Map={elf.with_suffix('.map')}", *objects, "-o", str(elf)], check=True)
run([args.prefix + "size", str(elf)], check=True)
run([args.prefix + "objcopy", "-O", "ihex", str(elf), str(hexfile)], check=True)
