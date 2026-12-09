#!/usr/bin/env python3
"""Compile and run the firmware's host tests."""

from __future__ import annotations

import os
import shlex
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory


ROOT = Path(__file__).resolve().parents[1]
SOURCE_DIR = ROOT / "firmware" / "src"
TEST_DIR = ROOT / "tests" / "firmware"
UI = "../ui/"
INPUT = "input_limits.c"
LIMITS = f"{INPUT} lithium_logic.c dc_regulation_core.c"
PROGRAM = f"program_screen.c error_messages.c {LIMITS} {UI}text_format.c {UI}renderer_aa_font.c"
SETTINGS = f"settings_store.c settings_journal.c {LIMITS} {UI}text_format.c"
SETTINGS_UI = UI + "settings_page.c"
USB_DIAGNOSTICS = "usb_diag_protocol.c usb_diag_service.c usb_hid_device.c battery_log.c"

# Each entry lists the linked sources and the host-only hardware stub macros.
TESTS = {
    "balancer_test.c": ("balancer.c lithium_logic.c", ""),
    "balance_only_test.c": (f"balance_only.c balancer.c safe_io.c error_messages.c {LIMITS}", "SAFE_IO_TEST"),
    "battery_measure_test.c": ("battery_measure.c calibration_block.c", "BATTERY_MEASURE_TEST"),
    "calibration_block_test.c": ("calibration_block.c", ""),
    "charge_control_test.c": (f"charge_control.c {LIMITS}", ""),
    "dc_power_control_test.c": ("dc_power_control.c dc_regulation_core.c", ""),
    "control_adc_test.c": ("control_adc.c", "CONTROL_ADC_TEST"),
    "dirty_refresh_test.c": ("dirty_refresh.c", ""),
    "discharge_control_test.c": (f"discharge_control.c {LIMITS}", ""),
    "error_messages_test.c": ("error_messages.c", ""),
    "fan_thermal_test.c": ("fan_thermal.c", ""),
    "input_limits_test.c": (INPUT, ""),
    "key_events_test.c": ("key_events.c", ""),
    "nickel_lead_logic_test.c": ("nickel_lead_logic.c", ""),
    "pd_status_port_test.c": (f"pd_status_port.c source_status.c {INPUT}", "PD_STATUS_PORT_TEST"),
    "power_stage_test.c": (
        f"power_stage.c dc_power_control.c discharge_control.c charge_control.c balancer.c {LIMITS}",
        "POWER_STAGE_TEST",
    ),
    "program_profiles_test.c": (PROGRAM, ""),
    "program_screen_ir_test.c": (PROGRAM, ""),
    "program_screen_test.c": (PROGRAM, ""),
    "resistance_math_test.c": ("resistance_math.c", ""),
    "resistance_baseline_test.c": ("resistance_baseline.c", ""),
    "settings_end_to_end_test.c": (
        f"{PROGRAM} {SETTINGS} settings_binding.c {SETTINGS_UI}", "SETTINGS_STORE_TEST",
    ),
    "settings_flash_test.c": ("settings_flash.c", "SETTINGS_FLASH_TEST"),
    "settings_journal_test.c": ("settings_journal.c", ""),
    "settings_store_test.c": (SETTINGS, "SETTINGS_STORE_TEST"),
    "settings_actions_test.c": (f"{SETTINGS_UI} {UI}renderer_aa_font.c", ""),
    "settings_global_test.c": (f"{SETTINGS_UI} {UI}renderer_aa_font.c", ""),
    "usb_diag_protocol_test.c": (USB_DIAGNOSTICS, ""),
    "usb_hid_device_test.c": ("usb_hid_device.c", "USB_HID_TEST_FIXTURE"),
    "usb_hid_ep0_test.c": (f"usb_hid_ep0.c {USB_DIAGNOSTICS}", ""),
}


def main() -> int:
    compiler = shlex.split(os.environ.get("CC", "cc"))
    flags = ["-std=c11", "-Wall", "-Wextra", "-Werror", "-pedantic",
             "-ffunction-sections", "-fdata-sections", "-I.", f"-I{UI}",
             "-Wl,-dead_strip" if sys.platform == "darwin" else "-Wl,--gc-sections"]
    failed = []
    with TemporaryDirectory(prefix="b6neo-tests-") as temp:
        for test, (sources, defines) in TESTS.items():
            name = Path(test).stem
            executable = Path(temp) / name
            print(f"Running {name}", flush=True)
            inputs = list(dict.fromkeys(sources.split()))
            command = [*compiler, *flags, *(f"-D{name}" for name in defines.split()),
                       str(TEST_DIR / test), *inputs, "-o", str(executable)]
            try:
                subprocess.run(command, cwd=SOURCE_DIR, check=True)
                subprocess.run([str(executable)], cwd=temp, check=True)
            except subprocess.CalledProcessError:
                failed.append(name)
    if failed:
        print("Failed: " + ", ".join(failed), file=sys.stderr)
        return 1
    print(f"{len(TESTS)} host tests passed.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
