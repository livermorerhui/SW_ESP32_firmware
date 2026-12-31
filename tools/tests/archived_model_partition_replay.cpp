// Host-only. Espressif's SPI emulator loads the captured partition into RAM.
// Output the repaired compatibility keys for the archived reader executables.
#include <cassert>
#include <cstdio>
#include <cstring>
#include "nvs_partition_manager.hpp"
#include "test_fixtures.hpp"
#include "modules/laser/ProductConfigStore.h"

int main(int argc, char** argv) {
  assert(argc == 3);
  const PlatformModel target = std::strcmp(argv[2], "BASE") == 0
      ? PlatformModel::BASE : PlatformModel::PLUS;
  constexpr size_t sectors = 5;
  PartitionEmulationFixture flash(0, sectors);
  flash.emu.load(argv[1]);
  auto* manager = nvs::NVSPartitionManager::get_instance();
  assert(manager->init_custom(&flash.part, 0, sectors) == ESP_OK);

  ProductConfigStore product;
  assert(product.begin());
  const auto migrated = product.initialize();
  assert(migrated.status == DeviceConfigStoreStatus::READY);
  assert(migrated.config.platformModel == PlatformModel::BASE);
  ModelRecordsSnapshot before{};
  assert(product.records(before) && !before.synchronized);
  assert(before.legacy.model == PlatformModel::BASE && before.slot0.model == PlatformModel::PLUS &&
         before.slot1.model == PlatformModel::BASE);
  String reason;
  assert(product.saveIdentity(target, SensorProfileId::NONE, false, reason));

  assert(nvs_flash_deinit() == ESP_OK);
  assert(manager->init_custom(&flash.part, 0, sectors) == ESP_OK);
  ProductConfigStore reboot;
  assert(reboot.begin() && reboot.initialize().config.platformModel == target);
  ModelRecordsSnapshot after{};
  assert(reboot.records(after) && after.synchronized && after.active.model == target);
  nvs_handle_t old;
  assert(nvs_open("scale_cal", NVS_READONLY, &old) == ESP_OK);
  uint8_t bytes[42]{};
  assert(nvs_get_u8(old, "cfg_model", bytes) == ESP_OK);
  assert(nvs_get_u8(old, "cfg_laser", bytes + 1) == ESP_OK);
  size_t length = 20;
  assert(nvs_get_blob(old, "cfg_slot0", bytes + 2, &length) == ESP_OK && length == 20);
  assert(nvs_get_blob(old, "cfg_slot1", bytes + 22, &length) == ESP_OK && length == 20);
  nvs_close(old);
  assert(std::fwrite(bytes, sizeof(bytes), 1, stdout) == 1);
}
