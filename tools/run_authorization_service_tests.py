#!/usr/bin/env python3
"""Run the authorization service tests on the host, without ESP32 hardware."""

from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
STUBS = ROOT / "tools/tests/authorization_store_stubs"


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="authorization-service-") as directory:
        binary = Path(directory) / "authorization_service_test"
        subprocess.run(
            [
                "c++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                "-I", str(STUBS), "-I", str(ROOT / "src"),
                str(ROOT / "tools/tests/authorization_service_test.cpp"),
                str(ROOT / "src/auth/AuthorizationService.cpp"),
                str(ROOT / "src/auth/AuthorizationStore.cpp"),
                str(ROOT / "src/auth/AuthorizationUsageMeter.cpp"),
                "-o", str(binary),
            ],
            check=True,
        )
        subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    main()
