#!/usr/bin/env python3
"""Build the current charger firmware."""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import subprocess
from pathlib import Path
from tempfile import TemporaryDirectory

HERE = Path(__file__).resolve().parent
SOURCE_ROOT = HERE.parent
OUT = HERE / "build"
APP_BASE = 0x0800C000

# The target implements ARMv7-M without the DSP extension.
CPU_FLAGS = ("-march=armv7-m", "-mthumb")
CFLAGS = CPU_FLAGS + (
    "-std=c11", "-ffreestanding",
    "-fno-builtin", "-fno-common", "-fdata-sections", "-ffunction-sections",
    "-Os", "-Wall", "-Wextra", "-Werror", "-pedantic",
)
SOURCES = (
    HERE / "startup.S",
    HERE / "freestanding_memory.c",
    HERE / "safe_io.c",
    HERE / "clock.c",
    HERE / "fwdgt.c",
    HERE / "backlight.c",
    HERE / "buzzer.c",
    HERE / "fan_driver.c",
    HERE / "fan_sensor.c",
    HERE / "fan_thermal.c",
    HERE / "calibration_block.c",
    HERE / "input_measure.c",
    HERE / "input_limits.c",
    HERE / "source_status.c",
    HERE / "pd_status_port.c",
    HERE / "battery_measure.c",
    HERE / "output_current.c",
    HERE / "lithium_logic.c",
    HERE / "nickel_lead_logic.c",
    HERE / "dc_regulation_core.c",
    HERE / "dc_power_control.c",
    HERE / "dc_power_device.c",
    HERE / "control_adc.c",
    HERE / "power_stage.c",
    HERE / "balancer.c",
    HERE / "error_messages.c",
    HERE / "lcd_keys.c",
    HERE / "settings_draw.c",
    HERE / "settings_binding.c",
    HERE / "settings_journal.c",
    HERE / "settings_flash.c",
    HERE / "settings_store.c",
    HERE / "dirty_refresh.c",
    HERE / "key_events.c",
    HERE / "update_chord.c",
    HERE / "update_marker.c",
    HERE / "monotonic.c",
    HERE / "program_screen.c",
    HERE / "main.c",
    SOURCE_ROOT / "ui" / "text_format.c",
    SOURCE_ROOT / "ui" / "settings_page.c",
    SOURCE_ROOT / "ui" / "renderer_aa_font.c",
    HERE / "discharge_control.c",
    HERE / "discharge_controller.c",
    HERE / "charge_control.c",
    HERE / "charge_controller.c",
    HERE / "balance_only.c",
    HERE / "nickel_device.c",
    HERE / "resistance_math.c",
    HERE / "resistance_baseline.c",
    HERE / "usb_clock.c",
    HERE / "usb_hid_device.c",
    HERE / "usb_hid_ep0.c",
    HERE / "usb_hid_hw.c",
    HERE / "usb_diag_protocol.c",
    HERE / "usb_diag_service.c",
    HERE / "battery_log.c",
    HERE / "lcd_dma.c",
)


def run(*args: str) -> None:
    subprocess.run(args, check=True, cwd=HERE)


def compile_application(
    sources: tuple[Path, ...], binary: Path
) -> None:
    objects = []
    for source in sources:
        obj = binary.parent / f"{source.parent.name}_{source.stem}.o"
        run("arm-none-eabi-gcc", *CFLAGS, "-c", str(source), "-o", str(obj))
        objects.append(str(obj))

    elf = binary.with_suffix(".elf")
    link_map = binary.with_suffix(".map")
    run("arm-none-eabi-gcc", *CPU_FLAGS, "-nostdlib",
        "-Wl,--gc-sections", "-Wl,--fatal-warnings", "-Wl,-T,app.ld",
        f"-Wl,-Map,{link_map}", *objects, "-o", str(elf))
    run("arm-none-eabi-objcopy", "-O", "binary", str(elf), str(binary))


def main() -> int:
    version_header = (SOURCE_ROOT / "firmware_version.h").read_text(encoding="utf-8")
    version_line = re.search(
        r'^#define FIRMWARE_VERSION "(v[0-9]+\.[0-9]{2})"$', version_header, re.MULTILINE
    )
    if version_line is None:
        raise ValueError("FIRMWARE_VERSION must have the format vMAJOR.MM in firmware_version.h")
    version = version_line.group(1)
    filename = f"b6neo_{version.replace('.', '')}.bin"
    OUT.mkdir(exist_ok=True)
    with TemporaryDirectory(prefix=".firmware-", dir=OUT) as staging:
        binary = Path(staging) / filename
        compile_application(SOURCES, binary)

        app = binary.read_bytes()
        digest = hashlib.sha256(app).hexdigest()
        manifest = {
            "version": version,
            "format": f"raw Cortex-M app at 0x{APP_BASE:08X}",
            "app_payload_bytes": len(app),
            "sha256": digest,
            "padding": "none",
            "runtime_usb_hid": True,
            "lcd_dma": True,
            "adc_dma": True,
            "source_files": [str(source.relative_to(SOURCE_ROOT)) for source in SOURCES],
        }
        metadata = binary.with_suffix(".bin.json")
        metadata.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
        for artifact in (binary.with_suffix(".elf"), binary.with_suffix(".map"), metadata, binary):
            artifact.replace(OUT / artifact.name)

    print(f"{OUT / filename} ({len(app):,} bytes, {version})")
    print(f"SHA-256 {digest}")
    return 0


if __name__ == "__main__":
    argparse.ArgumentParser(description=__doc__).parse_args()
    raise SystemExit(main())
