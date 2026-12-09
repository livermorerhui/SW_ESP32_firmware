#pragma once
#include <stdint.h>

// BLE GATT identifiers and OTA transport defaults. These are part of the
// external BLE contract: do not change them without a protocol change review
// (docs/01_ble_protocol/esp32_ble_safe_refactor_freeze_checklist.md).

// ===== BLE =====
#define BLE_DEVICE_NAME "SonicWave_Hub"

#define SERVICE_UUID           "6E400001-B5A3-F393-E0A9-E50E24DCCA9E"
#define CHAR_UUID_RX           "6E400002-B5A3-F393-E0A9-E50E24DCCA9E"
#define CHAR_UUID_TX           "6E400003-B5A3-F393-E0A9-E50E24DCCA9E"

// ===== BLE Firmware OTA =====
#define OTA_SERVICE_UUID        "7D2A0001-3F6A-4F1D-9B2C-0D9A5E7C0001"
#define OTA_CHAR_UUID_CONTROL   "7D2A0002-3F6A-4F1D-9B2C-0D9A5E7C0001"
#define OTA_CHAR_UUID_DATA      "7D2A0003-3F6A-4F1D-9B2C-0D9A5E7C0001"
#define OTA_CHAR_UUID_STATUS    "7D2A0004-3F6A-4F1D-9B2C-0D9A5E7C0001"
static constexpr uint16_t OTA_PROTOCOL_VERSION = 1;
static constexpr uint16_t OTA_DEFAULT_CHUNK_SIZE = 244;
static constexpr uint8_t OTA_DEFAULT_WINDOW_SIZE = 4;
static constexpr uint16_t OTA_DEFAULT_ACK_INTERVAL_CHUNKS = 16;
