#pragma once

#include <Arduino.h>

enum class CalibrationModelType : uint8_t {
  LINEAR = 1,
  QUADRATIC = 2
};

struct CalibrationModel {
  CalibrationModelType type = CalibrationModelType::LINEAR;
  float referenceDistance = 0.0f;
  float coefficients[3] = {0.0f, 1.0f, 0.0f};
};

// Independent physical empty-distance record. The value is kept in the
// firmware's runtime distance unit (millimetres / 100) so state-chain and
// calibration validation use one representation; the BLE contract exposes
// physical millimetres.
struct EmptyDistanceRecord {
  float distanceRuntime = NAN;
  float toleranceRuntime = NAN;
  uint8_t backend = 0;
};

// Calibration model validity checks. Persistence lives in ProductConfigStore.
class CalibrationModelStore {
public:
  static bool isModelFinite(const CalibrationModel& model);
  static bool isModelMonotonic(const CalibrationModel& model);
  static bool isModelMonotonic(
      const CalibrationModel& model,
      float minDistance,
      float maxDistance);
};
