#pragma once

// Private to the LaserModule*.cpp files: shared constants and helpers that
// used to sit in LaserModule.cpp's anonymous namespace.

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include "config/GlobalConfig.h"
#include "core/DeviceConfig.h"

namespace laser_module_internal {

constexpr uint32_t kLaserLoopIntervalNoLaserMs = 200UL;
constexpr uint32_t kLaserLoopIntervalUnavailableIdleMs = 250UL;
constexpr uint32_t kLaserUnavailableIdleReadBackoffMs = 3000UL;
constexpr uint32_t kLaserRuntimeReadFailBackoffMs = 0UL;
constexpr float kModelReferenceEpsilonRuntime = 0.00001f;
// Temporary transport freshness guard derived from the existing poll periods.
// Product acceptance must replace/confirm it with each sensor's captured
// inter-sample distribution; it is not a CYD state-classification threshold.
inline uint32_t sampleFreshnessLimitMs(SensorProfileId profile) {
  switch (profile) {
    case SensorProfileId::J100_485:
      return LASER_MEASUREMENT_READ_INTERVAL_MS * 3UL;
    case SensorProfileId::CYD3S1612_IIC:
      return LASER_IIC_MEASUREMENT_READ_INTERVAL_MS * 3UL;
    case SensorProfileId::NONE:
      return 0;
  }
  return 0;
}

// A retained-data OTA leaves the previous image in the other slot. Both
// missing configuration namespaces alone are insufficient factory evidence.

class ScopedSemaphore {
public:
  explicit ScopedSemaphore(SemaphoreHandle_t semaphore)
      : semaphore_(semaphore),
        held_(semaphore && xSemaphoreTake(semaphore, portMAX_DELAY) == pdTRUE) {}
  ~ScopedSemaphore() {
    if (held_) xSemaphoreGive(semaphore_);
  }
  bool held() const { return held_; }

private:
  SemaphoreHandle_t semaphore_ = nullptr;
  bool held_ = false;
};


}  // namespace laser_module_internal
