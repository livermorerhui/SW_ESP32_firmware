#!/usr/bin/env python3
"""Concurrency checks for SystemStateMachine (docs/firmware_architecture.md §6.3).

Part 1 compiles tools/tests/state_machine_concurrency_test.cpp normally and
interleaves a BleCtrl-side call into every collaborator call of a
LaserTask-side call, comparing the result with the two serial orders.
Part 2 rebuilds it with ThreadSanitizer and runs two real threads.

Exit code is 0 only when neither part finds a problem. Use --report to always
exit 0 (print findings only). Production sources are compiled unchanged.
"""

from collections import Counter
from pathlib import Path
import os
import re
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[1]
STUBS = ROOT / "tools/tests/state_machine_stubs"
TEST = ROOT / "tools/tests/state_machine_concurrency_test.cpp"
SOURCES = [
    ROOT / "src/core/SystemStateMachine.cpp",
    ROOT / "src/core/RuntimeProtectionPolicy.cpp",
    ROOT / "src/core/SafetyActionContractEvaluator.cpp",
]


def compile_test(out: Path, extra: list) -> None:
    subprocess.run(
        ["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-pthread", *extra,
         '-DFW_VER="SW-ESP32-0.0.0"', '-DFW_BUILD_ID="host-state-machine-concurrency"',
         "-I", str(STUBS), "-I", str(ROOT / "tools/tests"), "-I", str(ROOT / "src"),
         "-I", str(ROOT / "src/core"), "-I", str(ROOT / "src/config"),
         str(TEST), *map(str, SOURCES), "-o", str(out)],
        check=True,
    )


def main() -> int:
    report_only = "--report" in sys.argv
    with tempfile.TemporaryDirectory(prefix="state-machine-concurrency-") as temporary:
        plain = Path(temporary) / "interleave"
        compile_test(plain, [])
        part1 = subprocess.run([str(plain)])

        tsan = Path(temporary) / "stress_tsan"
        compile_test(tsan, ["-fsanitize=thread", "-g", "-O1"])
        env = dict(os.environ, TSAN_OPTIONS="halt_on_error=0 report_signal_unsafe=0")
        part2 = subprocess.run([str(tsan), "--stress"], capture_output=True, text=True, env=env)
        print(part2.stdout, end="")
        races = part2.stderr.count("WARNING: ThreadSanitizer: data race")
        frames = Counter()
        for block in part2.stderr.split("WARNING: ThreadSanitizer: data race")[1:]:
            hit = re.findall(r"#\d+ (SystemStateMachine::\w+)", block)
            frames.update(set(hit))
        print(f"ThreadSanitizer data-race reports: {races}")
        for name, count in frames.most_common(15):
            print(f"  {count:3d} reports involve {name}")

    problems = part1.returncode != 0 or races > 0
    print("\nRESULT:", "problems found (see above)" if problems else "no problems found")
    return 0 if report_only or not problems else 1


if __name__ == "__main__":
    sys.exit(main())
