#!/usr/bin/env python3
"""Replay the four non-identifying model records through the real writers/readers.

The input contains just cfg_model, cfg_laser and both 20-byte slots from the
retained 1.1.4 conflict. This is a host NVS-key replay, not an OTA/device test.
Pass --capture-dir to cross-check the two blob values and the saved read receipt.
"""

import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
STUBS = ROOT / "tools/tests/device_config_store_stubs"
ARCHIVES = {
    "1.1.2": "33213a1e30dff9361e23906da47087f90d0f7041",
    "1.1.3": "aa36ca7d1eab03ba1189b8b58027d618eaa7ecfa",
    "1.1.4": "aebdb1039583e33a8707d6a2c33e6a41467bdd5e",
}
SLOT0 = bytes.fromhex("53574346010100001a000000434d5431d18fb8f1")
SLOT1 = bytes.fromhex("535743460100000019000000434d5431f257b9be")
FAULT = b"\x00\x00" + SLOT0 + SLOT1

READER = r"""
#include <cassert>
#include <cstdio>
#include "modules/laser/DeviceConfigStore.h"

int main() {
  uint8_t bytes[42]{};
  assert(std::fread(bytes, sizeof(bytes), 1, stdin) == 1);
  Preferences legacy;
  legacy.putUChar("cfg_model", bytes[0]);
  legacy.putUChar("cfg_laser", bytes[1]);
  legacy.putBytes("cfg_slot0", bytes + 2, 20);
  legacy.putBytes("cfg_slot1", bytes + 22, 20);
  DeviceConfigStore store;
#ifdef LEGACY_112
  auto result = store.load(legacy);
#else
  auto result = store.load(legacy, true);
  if (result.status != DeviceConfigStoreStatus::READY) {
    std::puts(DeviceConfigStore::statusName(result.status));
    return 0;
  }
#endif
  std::puts(platformModelName(result.config.platformModel));
}
"""

WRITER = r"""
#include <cassert>
#include <cstdio>
#include <cstring>
#include "modules/laser/ProductConfigStore.h"

int main(int argc, char** argv) {
  assert(argc == 2);
  const PlatformModel target = std::strcmp(argv[1], "BASE") == 0
      ? PlatformModel::BASE : PlatformModel::PLUS;
  uint8_t bytes[42]{};
  assert(std::fread(bytes, sizeof(bytes), 1, stdin) == 1);
  nvs_handle_t old = 0;
  assert(nvs_open("scale_cal", NVS_READWRITE, &old) == ESP_OK);
  assert(nvs_set_u8(old, "cfg_model", bytes[0]) == ESP_OK);
  assert(nvs_set_u8(old, "cfg_laser", bytes[1]) == ESP_OK);
  assert(nvs_set_blob(old, "cfg_slot0", bytes + 2, 20) == ESP_OK);
  assert(nvs_set_blob(old, "cfg_slot1", bytes + 22, 20) == ESP_OK);
  assert(nvs_commit(old) == ESP_OK);
  ProductConfigStore store;
  assert(store.begin());
  auto initial = store.initialize();
  assert(initial.status == DeviceConfigStoreStatus::READY);
  assert(initial.config.platformModel == PlatformModel::BASE);
  ModelRecordsSnapshot before{};
  assert(store.records(before) && !before.synchronized);
  assert(before.legacy.model == PlatformModel::BASE && before.slot0.model == PlatformModel::PLUS);
  String reason;
  assert(store.saveIdentity(target, SensorProfileId::NONE, false, reason));
  ProductConfigStore reboot;
  assert(reboot.begin());
  auto final = reboot.initialize();
  assert(final.status == DeviceConfigStoreStatus::READY && final.config.platformModel == target);
  ModelRecordsSnapshot after{};
  assert(reboot.records(after) && after.synchronized);
  assert(nvs_get_u8(old, "cfg_model", bytes) == ESP_OK);
  assert(nvs_get_u8(old, "cfg_laser", bytes + 1) == ESP_OK);
  size_t length = 20;
  assert(nvs_get_blob(old, "cfg_slot0", bytes + 2, &length) == ESP_OK && length == 20);
  assert(nvs_get_blob(old, "cfg_slot1", bytes + 22, &length) == ESP_OK && length == 20);
  nvs_close(old);
  assert(std::fwrite(bytes, sizeof(bytes), 1, stdout) == 1);
}
"""


def compile_program(temp, name, main, src, cpp, flags=()):
    source = temp / f"{name}.cpp"
    source.write_text(main, encoding="utf-8")
    binary = temp / name
    subprocess.run(["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-include", "cmath",
                    *flags, "-I", STUBS, "-I", src, source, *cpp, "-o", binary], check=True)
    return binary


def archived_reader(temp, version, ref):
    src = temp / version / "src"
    # Each archive uses its own enum/struct declarations and implementation.
    for name in ("core/DeviceConfig.h", "modules/laser/DeviceConfigStore.h",
                 "modules/laser/DeviceConfigStore.cpp"):
        path = src / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(subprocess.check_output(["git", "show", f"{ref}:src/{name}"], cwd=ROOT))
    return compile_program(temp, f"reader-{version}", READER, src,
                           [src / "modules/laser/DeviceConfigStore.cpp"],
                           ["-DLEGACY_112"] if version == "1.1.2" else [])


def build_sdk_replay(temp, idf):
    """Use the installed SDK's original NVS core, page manager and SPI emulator."""
    components = idf / "components"
    nvs = components / "nvs_flash"
    host = nvs / "test_nvs_host"
    sdk = temp / "sdk"
    sdk.mkdir()
    # The field capture is unencrypted. The original host fixture additionally
    # links an encrypted-partition test. Its Catch v1 dependency only emits WARN
    # in the SPI emulator. Keep the diagnostic and every flash assertion.
    config = (host / "sdkconfig.h").read_text().replace("#define CONFIG_NVS_ENCRYPTION 1", "")
    (sdk / "sdkconfig.h").write_text(config)
    (sdk / "catch.hpp").write_text(
        '#pragma once\n#include <cassert>\n#include <cstdio>\n#include <cstdlib>\n#include <iostream>\n'
        '#define WARN(message) do { std::cerr << message << "\\n"; } while (false)\n')
    includes = [sdk, nvs / "private_include", nvs / "include", nvs / "src",
                components / "esp_rom/include", components / "esp_rom/include/linux",
                components / "log/include", host, components / "esp_common/include",
                components / "mbedtls/mbedtls/include", components / "spi_flash/include",
                components / "hal/include", components / "xtensa/include", ROOT / "src", STUBS]
    flags = ["-DLINUX_TARGET", *(f"-I{path}" for path in includes)]
    crc = sdk / "crc.o"
    subprocess.run(["cc", *flags, "-c", components / "esp_rom/linux/esp_rom_crc.c", "-o", crc],
                   check=True)
    nvs_sources = ["nvs_types", "nvs_api", "nvs_page", "nvs_pagemanager", "nvs_storage",
                   "nvs_item_hash_list", "nvs_handle_simple", "nvs_handle_locked",
                   "nvs_partition_manager", "nvs_partition", "nvs_cxx_api"]
    laser = ROOT / "src/modules/laser"
    binary = sdk / "partition-replay"
    subprocess.run(["c++", "-std=c++17", "-Wno-deprecated-declarations", "-include", "cmath",
                    "-include", "cstring", *flags, host / "esp_error_check_stub.cpp",
                    *(nvs / "src" / f"{name}.cpp" for name in nvs_sources),
                    host / "spi_flash_emulation.cpp", laser / "DeviceConfigStore.cpp",
                    laser / "ProductConfigStore.cpp", ROOT / "tools/tests/archived_model_partition_replay.cpp",
                    crc, "-o", binary], check=True)
    return binary


def verify_capture(directory):
    raw = (directory / "nvs.bin").read_bytes()
    receipt = json.loads((directory / "read-receipt.json").read_text())
    diagnosis = json.loads((directory / "diagnosis.json").read_text())
    assert len(raw) == receipt["nvs_bytes"] == 5 * 4096
    assert hashlib.sha256(raw).hexdigest() == receipt["nvs_sha256"]
    assert receipt["nvs_second_read_identical"]
    assert diagnosis["prior_model_keys"] == {"cfg_model": 0, "cfg_laser": 0}
    assert raw.count(SLOT0) == raw.count(SLOT1) == 1
    print("PASS input slots match captured NVS bytes and read receipt")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--capture-dir", type=Path)
    parser.add_argument("--idf-root", type=Path,
                        help="Optional ESP-IDF 4.4.x tree. Replays the entire capture in SDK NVS.")
    args = parser.parse_args()
    if args.idf_root and not args.capture_dir:
        parser.error("--idf-root requires --capture-dir")
    if args.capture_dir:
        verify_capture(args.capture_dir)
    with tempfile.TemporaryDirectory(prefix="model-readers-") as directory:
        temp = Path(directory)
        readers = {version: archived_reader(temp, version, ref) for version, ref in ARCHIVES.items()}
        for version, reader in readers.items():
            observed = subprocess.check_output([reader], input=FAULT).decode().strip()
            assert observed == ("BASE" if version == "1.1.2" else "CONFIG_ERROR"), (version, observed)
            print(f"PASS conflict input, released {version} reads {observed}")
        laser = ROOT / "src/modules/laser"
        writer = compile_program(temp, "writer", WRITER, ROOT / "src",
                                 [laser / "ProductConfigStore.cpp", laser / "DeviceConfigStore.cpp"])
        sdk = build_sdk_replay(temp, args.idf_root) if args.idf_root else None
        for target in ("BASE", "PLUS"):
            repaired = subprocess.check_output([writer, target], input=FAULT)
            if sdk:
                actual = subprocess.check_output([sdk, args.capture_dir / "nvs.bin", target])
                assert repaired == actual, f"host fake and SDK NVS disagree for {target}"
                repaired = actual
                print(f"PASS complete partition, SDK NVS rescan after repair to {target}")
            assert len(repaired) == len(FAULT)
            for version, reader in readers.items():
                observed = subprocess.check_output([reader], input=repaired).decode().strip()
                assert observed == target, (version, target, observed)
                print(f"PASS repaired {target}, released {version} reads {observed}")


if __name__ == "__main__":
    main()
