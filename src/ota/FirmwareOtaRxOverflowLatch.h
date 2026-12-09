#pragma once

#include <atomic>
#include <stdint.h>

// Cross-task hand-off for "an OTA data write was rejected because the OTA
// queue could not take it".
//
// Producer: the BLE stack callback (Bluedroid BTC task, core 0). Consumer:
// the BleOta task (core 1), the only task that changes OTA state, calls the
// ESP-IDF OTA APIs or sends OTA status. The producer only counts; it never
// touches OTA state, so a rejection can no longer run esp_ota_abort() or the
// boot-partition restore while the OTA task is inside esp_ota_write() /
// esp_ota_end(). Rejections that pile up before the consumer runs collapse
// into one pending failure.
//
// Pure C++ (no Arduino / ESP-IDF) so it is compiled and tested on the host.
class FirmwareOtaRxOverflowLatch {
public:
  // Any task. Never blocks.
  void noteRejectedWrite() { rejectedWrites.fetch_add(1); }

  // OTA task only. Returns the writes rejected since the previous call and
  // clears the count.
  uint32_t takeRejectedWrites() { return rejectedWrites.exchange(0); }

private:
  // 32-bit so the atomic stays lock-free on the Xtensa core.
  std::atomic<uint32_t> rejectedWrites{0};
};
