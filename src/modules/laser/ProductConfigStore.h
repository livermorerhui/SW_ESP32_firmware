#pragma once

#include <nvs.h>
#include "DeviceConfigStore.h"
#include "CalibrationModelStore.h"
#include "ProfileEmptyDistanceStore.h"

// The product namespace is the sole runtime source. The old namespace is
// consulted during Base import, model diagnostics and compatibility writes.
class ProductConfigStore {
public:
  ProductConfigStore() = default;
  ProductConfigStore(const ProductConfigStore&) = delete;
  ProductConfigStore& operator=(const ProductConfigStore&) = delete;
  ~ProductConfigStore();
  bool begin();
  const char* activeNamespace() const;
  DeviceConfigLoadResult initialize(bool (*hasFactoryLayout)() = nullptr);
  DeviceConfigLoadResult load() const;
  bool records(ModelRecordsSnapshot& out) const;
  bool saveIdentity(PlatformModel model, SensorProfileId profile, bool changeProfile,
                    String& reason, bool advanceGeneration = false);
  ProfileEmptyLoadResult empty(const DeviceConfigSnapshot& config) const;
  bool saveEmpty(const DeviceConfigSnapshot& config, float distanceMm,
                 ProfileEmptyDistanceRecord& out);
  ModelRecordState weightModel(float reference, CalibrationModel& out) const;
  bool saveWeightModel(const CalibrationModel& model);
  bool clearWeightModel();

private:
  bool readRecords(ModelRecordsSnapshot& out, uint32_t& highestLegacyGeneration) const;
  bool finishIdentity(uint64_t intent);
  nvs_handle_t active_ = 0;
};
