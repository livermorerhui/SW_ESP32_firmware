#!/usr/bin/env python3
"""Run the pure authorization usage meter tests without ESP32 hardware."""

from pathlib import Path
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[1]


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="authorization-usage-meter-") as temporary:
        binary = Path(temporary) / "authorization_usage_meter_test"
        subprocess.run(
            [
                "c++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                "-I", str(ROOT / "src"),
                str(ROOT / "tools/tests/authorization_usage_meter_test.cpp"),
                str(ROOT / "src/auth/AuthorizationUsageMeter.cpp"),
                "-o", str(binary),
            ],
            check=True,
        )
        subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    main()
