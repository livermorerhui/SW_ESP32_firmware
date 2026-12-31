#!/usr/bin/env python3
"""Host tests for MeasurementFactsMailbox (docs/firmware_architecture.md §6.6).

Compiles tools/tests/measurement_facts_mailbox_test.cpp against the production
header twice: once normally, once with ThreadSanitizer. Both must pass with no
sanitizer report.
"""

from pathlib import Path
import os
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[1]
STUBS = ROOT / "tools/tests/state_machine_stubs"
TEST = ROOT / "tools/tests/measurement_facts_mailbox_test.cpp"


def build(out: Path, extra: list) -> None:
    subprocess.run(
        ["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-pthread", *extra,
         "-I", str(STUBS), "-I", str(ROOT / "src"), "-I", str(ROOT / "src/core"),
         str(TEST), "-o", str(out)],
        check=True,
    )


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="facts-mailbox-") as temporary:
        plain = Path(temporary) / "plain"
        build(plain, [])
        first = subprocess.run([str(plain)])

        tsan = Path(temporary) / "tsan"
        build(tsan, ["-fsanitize=thread", "-g", "-O1"])
        env = dict(os.environ, TSAN_OPTIONS="halt_on_error=0 report_signal_unsafe=0")
        second = subprocess.run([str(tsan)], capture_output=True, text=True, env=env)
        print(second.stdout, end="")
        races = second.stderr.count("WARNING: ThreadSanitizer")
        print(f"ThreadSanitizer reports: {races}")

    ok = first.returncode == 0 and second.returncode == 0 and races == 0
    print("measurement facts mailbox tests", "passed" if ok else "FAILED")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
