#!/usr/bin/env python3
"""OTA 中止策略原生测试；只用已安装的 C++ 编译器，不构建固件、不下载依赖。

覆盖 `src/ota/FirmwareOtaAbortPolicy.*`：各 OTA 状态收到 ABORT / 失败时的处理
（READY_TO_REBOOT 恢复启动分区）、`ota_abort.reason` 映射和错误码名称；
以及 `src/ota/FirmwareOtaRxOverflowLatch.h`：BLE 回调只记录被拒的数据写入，
由 OTA 任务统一取走（多线程计数不丢不重）。
FirmwareOtaManager 带 ESP-IDF 桩的整链测试在 `tools/run_evaluator_unit_tests.py`。
"""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SOURCES = [
    ROOT / "tools/tests/ota_abort_policy_test.cpp",
    ROOT / "src/ota/FirmwareOtaAbortPolicy.cpp",
    ROOT / "src/ota/FirmwareOtaTypes.cpp",
]


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default=os.environ.get("CXX", "c++"),
                        help="已安装的 C++ 编译器路径；不会自动安装")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="sw_ota_abort_policy_tests_") as directory:
        binary = Path(directory) / "ota_abort_policy_test"
        command = [args.cxx, "-std=c++17", "-Wall", "-Wextra", "-Werror",
                   "-pthread", "-I", str(ROOT / "src"), *map(str, SOURCES), "-o", str(binary)]
        print("编译并运行：ota_abort_policy", flush=True)
        subprocess.run(command, check=True, cwd=ROOT, timeout=60)
        subprocess.run([str(binary)], check=True, cwd=ROOT, timeout=60)
    print("OTA 中止策略原生测试通过；不代表完整固件构建或真机 OTA 通过。")


if __name__ == "__main__":
    main()
