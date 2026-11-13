#!/usr/bin/env python3
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
STUBS = ROOT / "tools/tests/authorization_store_stubs"
TEST = ROOT / "tools/tests/authorization_store_test.cpp"
STORE = ROOT / "src/auth/AuthorizationStore.cpp"

with tempfile.TemporaryDirectory() as directory:
    binary = Path(directory) / "authorization_store_test"
    subprocess.run([
        "c++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
        "-I", str(STUBS), "-I", str(ROOT / "src"),
        str(TEST), str(STORE), "-o", str(binary),
    ], check=True)
    subprocess.run([str(binary)], check=True)
