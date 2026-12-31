#include "modules/laser/CalibrationModelStore.h"

#include <math.h>
#include "config/GlobalConfig.h"

bool CalibrationModelStore::isModelFinite(const CalibrationModel& model) {
  const uint8_t type = static_cast<uint8_t>(model.type);
  if (type != static_cast<uint8_t>(CalibrationModelType::LINEAR) &&
      type != static_cast<uint8_t>(CalibrationModelType::QUADRATIC)) {
    return false;
  }

  if (!isfinite(model.referenceDistance)) return false;
  if (!isfinite(model.coefficients[0])) return false;
  if (!isfinite(model.coefficients[1])) return false;
  if (!isfinite(model.coefficients[2])) return false;
  return true;
}

bool CalibrationModelStore::isModelMonotonic(const CalibrationModel& model) {
  return isModelMonotonic(
      model,
      LASER_VALID_RUNTIME_DISTANCE_MIN,
      LASER_VALID_RUNTIME_DISTANCE_MAX);
}

bool CalibrationModelStore::isModelMonotonic(
    const CalibrationModel& model,
    float minDistance,
    float maxDistance) {
  const float xMin = minDistance - model.referenceDistance;
  const float xMax = maxDistance - model.referenceDistance;
  const float kSlopeTolerance = 0.0001f;

  if (model.type == CalibrationModelType::LINEAR) {
    return fabsf(model.coefficients[1]) >= kSlopeTolerance;
  }

  const float dMin = 2.0f * model.coefficients[0] * xMin + model.coefficients[1];
  const float dMax = 2.0f * model.coefficients[0] * xMax + model.coefficients[1];
  return (dMin >= kSlopeTolerance && dMax >= kSlopeTolerance) ||
      (dMin <= -kSlopeTolerance && dMax <= -kSlopeTolerance);
}
