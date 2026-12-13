#!/usr/bin/env python3
"""Run every firmware host test in one go (local use and CI).

Each entry is an independent script that exits 0 on success. The list is
explicit so a new test is added on purpose, not picked up by a file name.

tools/test_bootchain_baseline_build_flags.py is NOT a test: it is the
PlatformIO pre-build script of env:esp32s3_rollback_usb_baseline and only runs
inside SCons. It is deliberately absent from this list.
"""

from pathlib import Path
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[1]

TESTS = [
    "tools/run_state_machine_unit_tests.py",
    "tools/run_state_machine_concurrency_tests.py",
    "tools/run_measurement_facts_mailbox_tests.py",
    "tools/test_laser_facts_publish_gate.py",
    "tools/run_command_decoder_unit_tests.py",
    "tools/run_rhythm_state_judge_unit_tests.py",
    "tools/run_evaluator_unit_tests.py",
    "tools/run_ota_abort_policy_unit_tests.py",
    "tools/run_laser_reader_unit_tests.py",
    "tools/run_device_config_store_unit_tests.py",
    "tools/run_firmware_log_policy_unit_tests.py",
    "tools/test_profile_empty_distance_store.py",
    "tools/test_stage_b_stream_and_stop.py",
    "tools/test_e8_legacy_bridge.py",
    "tools/test_esp32_demo_telemetry_calibration_audit.py",
    "tools/test_product_build_contract.py",
    "tools/test_release_build_contract.py",
    "tools/test_archived_model_readers.py",
]


def main() -> int:
    failed = []
    for rel in TESTS:
        script = ROOT / rel
        if not script.exists():
            print(f"MISSING {rel}")
            failed.append(rel)
            continue
        started = time.monotonic()
        result = subprocess.run([sys.executable, str(script)], cwd=ROOT,
                                capture_output=True, text=True)
        elapsed = time.monotonic() - started
        status = "PASS" if result.returncode == 0 else "FAIL"
        print(f"{status} {rel} ({elapsed:.1f}s)")
        if result.returncode != 0:
            failed.append(rel)
            print(result.stdout[-4000:], end="")
            print(result.stderr[-4000:], end="")
    print(f"\n{len(TESTS) - len(failed)}/{len(TESTS)} host test scripts passed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
