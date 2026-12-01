#!/usr/bin/env python3
"""Host unit tests for SystemStateMachine.

Compiles the production src/core/SystemStateMachine.cpp and its two policy
helpers unchanged, with fake wave/measurement/BLE collaborators and a
controllable clock (tools/tests/state_machine_test.cpp). Covers state
transitions, the start gate, safety actions, fault recovery timing and the
"output on only while RUNNING" invariant. It does not cover multi-task
concurrency or real hardware timing.
"""

from pathlib import Path
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[1]
STUBS = ROOT / "tools/tests/state_machine_stubs"
TEST = ROOT / "tools/tests/state_machine_test.cpp"
SOURCES = [
    ROOT / "src/core/SystemStateMachine.cpp",
    ROOT / "src/core/RuntimeProtectionPolicy.cpp",
    ROOT / "src/core/SafetyActionContractEvaluator.cpp",
]


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="state-machine-") as temporary:
        binary = Path(temporary) / "state_machine_test"
        subprocess.run(
            [
                "c++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                '-DFW_VER="SW-ESP32-0.0.0"', '-DFW_BUILD_ID="host-state-machine-test"',
                "-I", str(STUBS), "-I", str(ROOT / "src"), "-I", str(ROOT / "src/core"),
                "-I", str(ROOT / "src/config"),
                str(TEST), *map(str, SOURCES), "-o", str(binary),
            ],
            check=True,
        )
        subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    main()
