#include "LaserModule.h"
#include "LaserModuleInternal.h"
#include "core/HumanReadableLog.h"
#include "core/LogMarkers.h"
#include "core/VerboseSerial.h"
#include <esp_ota_ops.h>
#include <esp_app_format.h>
#include <math.h>
#include <string.h>

// LaserModule: Model/profile configuration, calibration model and empty-distance commands and storage.

using namespace laser_module_internal;

// Factory image layout check for first-boot config initialisation (only user:
// productStore.initialize below).
static bool hasFactorySlotLayout() {
  const auto* running = esp_ota_get_running_partition();
  if (!running || running->subtype != ESP_PARTITION_SUBTYPE_APP_OTA_0) return false;
  const auto* other = esp_ota_get_next_update_partition(running);
  uint8_t header[sizeof(esp_image_header_t)]{};
  if (!other || other->subtype != ESP_PARTITION_SUBTYPE_APP_OTA_1 ||
      esp_partition_read(other, 0, header, sizeof(header)) != ESP_OK) return false;
  for (auto byte : header) {
    if (byte != 0xff) return false;
  }
  return true;
}

bool LaserModule::measurementBypassActive() const {
  return !configurationRuntime.deviceConfig.laserInstalled;
}

void LaserModule::logConfigTruth(const char* source, const char* reason) {
  const bool measurementBypass = measurementBypassActive();
  SW_VERBOSE_SERIAL_PRINTF(
      "[LAYER:CONFIG_TRUTH] measurement_bypass=%d platform_model=%s laser_installed=%d laser_available=%d measurement_health=%s protection_degraded=%d source=%s",
      measurementBypass ? 1 : 0,
      platformModelName(configurationRuntime.deviceConfig.platformModel),
      configurationRuntime.deviceConfig.laserInstalled ? 1 : 0,
      laserAvailable() ? 1 : 0,
      measurementHealthStateName(measurementHealth()),
      protectionDegraded() ? 1 : 0,
      source ? source : "unknown");
  if (reason && reason[0] != '\0') {
    SW_VERBOSE_SERIAL_PRINTF(" reason=%s", reason);
  }
  SW_VERBOSE_SERIAL_PRINTF("\n");
  hasLoggedMeasurementBypassState = true;
  lastLoggedMeasurementBypassState = measurementBypass;
}

bool LaserModule::setParams(float zero, float factor, String& reason) {
  ScopedSemaphore lock(configurationRuntime.profileTransitionMutex);
  const FactsPublishOnExit publishFactsOnExit(*this);
  if (!lock.held()) {
    reason = "CONFIG_ERROR";
    return false;
  }
  if (configurationMutationBlocked(reason)) return false;
  // Guard calibration factor from invalid/non-positive input.
  if (factor <= 0.0f) factor = 1.0f;

  CalibrationModel model{};
  model.type = CalibrationModelType::LINEAR;
  model.referenceDistance = zero;
  model.coefficients[0] = 0.0f;
  model.coefficients[1] = factor;
  model.coefficients[2] = 0.0f;

  if (!applyCalibrationModel(model, true, "scale_cal", reason)) {
    SW_VERBOSE_SERIAL_PRINTF("[CAL] SET legacy linear rejected reason=%s\n", reason.c_str());
    return false;
  }

  resetStableTracking("scale_cal", true);
  resetMeasurementPlane("scale_cal", true);
  releaseOccupiedCycle("scale_cal", millis());
  decisionRuntime.rhythmStateJudge.reset("scale_cal_reset");
  clearStableContractBridge("scale_cal");
  if (statePort) {
    writeStartReadiness(millis(), "scale_cal", statePort->state(), false, 0.0f, "scale_cal");
  }
  needSendParams = true;
  return true;
}

void LaserModule::getParams(float &zero, float &factor) const {
  zero = configurationRuntime.zeroDistance;
  factor = configurationRuntime.scaleFactor;
}

bool LaserModule::getProfileConfig(DeviceConfigSnapshot& out, String& reason) {
  ScopedSemaphore lock(configurationRuntime.profileTransitionMutex);
  const FactsPublishOnExit publishFactsOnExit(*this);
  if (!lock.held()) {
    reason = "CONFIG_ERROR";
    return false;
  }
  const auto persisted = configurationRuntime.productStore.load();
  if (persisted.status == DeviceConfigStoreStatus::LEGACY_RESERVED) {
    reason = "UNSUPPORTED_MODEL";
    return false;
  }
  if (!adoptDeviceConfig(persisted, "config_get", reason)) return false;
  out = configurationRuntime.deviceConfig;
  return true;
}

bool LaserModule::setProfileConfig(
    PlatformModel nextPlatformModel,
    SensorProfileId nextSensorProfile,
    String& reason) {
  return applyStoredConfigTransition(
      nextPlatformModel, nextSensorProfile, true, "device_set_profile", reason);
}

bool LaserModule::setDeviceConfig(
    PlatformModel nextPlatformModel,
    bool nextLaserInstalled,
    String& reason) {
  if (!isKnownPlatformModel(nextPlatformModel)) {
    reason = "INVALID_PLATFORM_MODEL";
    return false;
  }

  if (!isLaserInstallAllowedForPlatformModel(nextPlatformModel, nextLaserInstalled)) {
    reason = "LASER_INSTALL_CONSTRAINT_VIOLATION";
    SW_VERBOSE_SERIAL_PRINTF(
        "[DEVICE] CONFIG REJECT source=device_set_config platform_model=%s laser_installed=%d constraint=%s\n",
        platformModelName(nextPlatformModel),
        nextLaserInstalled ? 1 : 0,
        laserInstallConstraintName(platformModelLaserInstallConstraint(nextPlatformModel)));
    return false;
  }

  return applyStoredConfigTransition(nextPlatformModel, SensorProfileId::NONE, false,
                                     "device_set_config_legacy", reason);
}

const char* LaserModule::activeConfigNamespace() const {
  return configurationRuntime.productStore.activeNamespace();
}

bool LaserModule::getModelRecords(ModelRecordsSnapshot& out, String& reason) {
  ScopedSemaphore lock(configurationRuntime.profileTransitionMutex);
  const FactsPublishOnExit publishFactsOnExit(*this);
  if (!lock.held() || !configurationRuntime.productStore.records(out)) {
    reason = "READ_FAILED";
    return false;
  }
  // A previous flash/ACK failure may have left a stale runtime cache even
  // though every persisted record now agrees. Reconcile before reporting OK.
  if (out.synchronized && !adoptDeviceConfig(configurationRuntime.productStore.load(), "model_readback", reason)) {
    return false;
  }
  return true;
}

bool LaserModule::setPlatformModel(PlatformModel target, String& reason) {
  if (target != PlatformModel::BASE && target != PlatformModel::PLUS) {
    reason = "UNSUPPORTED_MODEL";
    return false;
  }
  return applyStoredConfigTransition(target, SensorProfileId::NONE, false,
                                     "device_set_model", reason);
}

bool LaserModule::applyStoredConfigTransition(
    PlatformModel target, SensorProfileId profile, bool profileCommand,
    const char* source, String& reason) {
  ScopedSemaphore lock(configurationRuntime.profileTransitionMutex);
  const FactsPublishOnExit publishFactsOnExit(*this);
  if (!lock.held() || !statePort || !waveObservation) {
    reason = "CONFIG_ERROR";
    return false;
  }
  if (configurationMutationBlocked(reason)) return false;
  if (statePort->state() == TopState::FAULT_STOP) {
    reason = "FAULT_LOCKED";
    return false;
  }
  if (profileCommand && target != PlatformModel::BASE && target != PlatformModel::PLUS) {
    reason = "UNSUPPORTED_MODEL";
    return false;
  }
  if (!LaserMeasurementReader::supportsProfile(profile) ||
      (target != PlatformModel::PLUS && profile != SensorProfileId::NONE)) {
    reason = "INVALID_COMBINATION";
    return false;
  }
  // Historical Demo submits PLUS/NONE for a platform change. Restore the
  // saved laser in that case. PLUS/NONE on an existing Plus clears its laser.
  const bool changeProfile = profileCommand && target == PlatformModel::PLUS &&
      (profile != SensorProfileId::NONE || configurationRuntime.deviceConfig.platformModel == PlatformModel::PLUS);
  configurationRuntime.configTransitionActive = true;
  publishMeasurementFacts();  // readers see configurationValid=false during the write, as before the mailbox
  const bool written = configurationRuntime.productStore.saveIdentity(target, profile, changeProfile, reason);
  String readReason;
  const bool applied = adoptDeviceConfig(configurationRuntime.productStore.load(), source, readReason);
  configurationRuntime.configTransitionActive = false;
  SW_VERBOSE_SERIAL_PRINTF(
      "[DEVICE] CONFIG SET source=%s result=%s model=%s profile=%s generation=%lu status=%s\n",
      source, written ? "ok" : reason.c_str(), platformModelName(configurationRuntime.deviceConfig.platformModel),
      sensorProfileName(configurationRuntime.deviceConfig.sensorProfile), static_cast<unsigned long>(configurationRuntime.deviceConfig.generation),
      DeviceConfigStore::statusName(configurationRuntime.configStatus));
  if (!written) return false;
  if (!applied || configurationRuntime.deviceConfig.platformModel != target ||
      (changeProfile && (configurationRuntime.deviceConfig.sensorProfile != profile ||
                         configurationRuntime.deviceConfig.laserState != ModelRecordState::VALID))) {
    reason = "VERIFY_FAILED";
    return false;
  }
  return true;
}

bool LaserModule::adoptDeviceConfig(const DeviceConfigLoadResult& loaded, const char* source,
                                  String& reason) {
  const bool changed = loaded.status != configurationRuntime.configStatus ||
      loaded.config.platformModel != configurationRuntime.deviceConfig.platformModel ||
      loaded.config.sensorProfile != configurationRuntime.deviceConfig.sensorProfile ||
      loaded.config.laserState != configurationRuntime.deviceConfig.laserState ||
      loaded.config.generation != configurationRuntime.deviceConfig.generation;
  if (changed) {
    // Readback can detect a read failure while a wave is running. Stop
    // physical output before switching readers, including during soft stop.
    stopWaveForConfigurationFault(source);
    if (waveObservation && waveObservation->isOutputActive()) {
      configurationRuntime.configStatus = DeviceConfigStoreStatus::CONFIG_ERROR;
      reason = "BUSY";
      return false;
    }
    configurationRuntime.configTransitionActive = true;
    publishMeasurementFacts();  // readers see configurationValid=false during the transition
    resetStreamSubscription(source);
    measurementRuntime.reader().stop();
    currentSampleValid = false;
    configurationRuntime.deviceConfig = loaded.config;
    configurationRuntime.configStatus = loaded.status;
    if (configurationRuntime.configStatus == DeviceConfigStoreStatus::READY &&
        !measurementRuntime.reader().configure(configurationRuntime.deviceConfig.sensorProfile)) {
      configurationRuntime.configStatus = DeviceConfigStoreStatus::UNSUPPORTED_PROFILE;
    }
    loadEmptyDistance();
    loadCalibrationModel();
    configurationRuntime.configTransitionActive = false;
    applyDeviceConfigRuntimeEffects(source);
  }
  if (!configIdentityValid()) {
    reason = "CONFIG_ERROR";
    return false;
  }
  return true;
}

bool LaserModule::readCalibrationModel(CalibrationModel& out, bool& ready, String& reason) {
  ScopedSemaphore lock(configurationRuntime.profileTransitionMutex);
  const FactsPublishOnExit publishFactsOnExit(*this);
  ready = false;
  out = CalibrationModel{};
  if (!lock.held() || !configIdentityValid()) { reason = "CONFIG_ERROR"; return false; }
  if (configurationRuntime.deviceConfig.platformModel == PlatformModel::PLUS &&
      (configurationRuntime.deviceConfig.laserState == ModelRecordState::INVALID ||
       configurationRuntime.deviceConfig.laserState == ModelRecordState::READ_FAILED)) {
    reason = configurationRuntime.deviceConfig.laserState == ModelRecordState::INVALID ? "CONFIG_ERROR" : "READ_FAILED";
    return false;
  }
  if (!laserProfileConfigured()) return true;
  CalibrationModel stored{};
  const auto state = configurationRuntime.productStore.weightModel(configurationRuntime.emptyDistanceRecord.distanceRuntime, stored);
  if (state == ModelRecordState::ABSENT && !configurationRuntime.calibrationModelReady) return true;
  if (state != ModelRecordState::VALID || !configurationRuntime.calibrationModelReady ||
      stored.type != configurationRuntime.calibrationModel.type ||
      memcmp(stored.coefficients, configurationRuntime.calibrationModel.coefficients, sizeof(stored.coefficients)) != 0) {
    reason = state == ModelRecordState::READ_FAILED ? "READ_FAILED" : "CONFIG_ERROR";
    return false;
  }
  out = stored;
  ready = true;
  return true;
}

const char* LaserModule::sensorBackendName() const {
  return laserMeasurementBackendName(measurementRuntime.reader().backend());
}

bool LaserModule::getEmptyDistance(EmptyDistanceRecord& out) const {
  if (!configurationRuntime.emptyDistanceReady ||
      !isfinite(configurationRuntime.emptyDistanceRecord.distanceRuntime) ||
      !isfinite(configurationRuntime.emptyDistanceRecord.toleranceRuntime)) {
    out = EmptyDistanceRecord{};
    return false;
  }
  out = configurationRuntime.emptyDistanceRecord;
  return true;
}

bool LaserModule::getProfileEmptyDistance(
    ProfileEmptyDistanceRecord& out, String& reason) {
  ScopedSemaphore lock(configurationRuntime.profileTransitionMutex);
  const FactsPublishOnExit publishFactsOnExit(*this);
  if (!lock.held() || !configurationRuntime.deviceConfig.schema1Managed) {
    reason = "UNSUPPORTED";
    return false;
  }
  if (configurationRuntime.configStatus != DeviceConfigStoreStatus::READY) {
    reason = "CONFIG_ERROR";
    return false;
  }
  if (!laserProfileConfigured() || configurationRuntime.deviceConfig.laserState != ModelRecordState::VALID) {
    reason = configurationRuntime.deviceConfig.laserState == ModelRecordState::READ_FAILED ? "READ_FAILED" : "CONFIG_ERROR";
    return false;
  }
  const ProfileEmptyLoadResult loaded = configurationRuntime.productStore.empty(configurationRuntime.deviceConfig);
  if (loaded.status == ProfileEmptyStoreStatus::STORAGE_UNAVAILABLE ||
      loaded.status == ProfileEmptyStoreStatus::CONFIG_ERROR ||
      loaded.status == ProfileEmptyStoreStatus::UNSUPPORTED_SCHEMA ||
      loaded.status == ProfileEmptyStoreStatus::UNSUPPORTED_PROFILE) {
    invalidateEmptyReferenceAfterStorageFailure("empty_get_storage_error");
    reason = loaded.status == ProfileEmptyStoreStatus::STORAGE_UNAVAILABLE
        ? "READ_FAILED" : "INVALID_EMPTY_RECORD";
    return false;
  }
  out = ProfileEmptyDistanceRecord{};
  out.sensorProfile = configurationRuntime.deviceConfig.sensorProfile;
  out.configGeneration = configurationRuntime.deviceConfig.generation;
  out.emptyRevision = loaded.record.emptyRevision;
  if (loaded.status == ProfileEmptyStoreStatus::SET) {
    const float runtimeDistance =
        loaded.record.distanceMm * LASER_DISTANCE_MM_TO_RUNTIME_UNITS;
    if (!configurationRuntime.emptyDistanceReady) {
      // Re-read after a transient I/O failure. Loading also validates the
      // range and active physical reader before re-enabling the anchor.
      applyEmptyRecord(loaded);
      if (configurationRuntime.emptyDistanceReady) {
        loadCalibrationModel();
        applyDeviceConfigRuntimeEffects("empty_read_recovered");
      }
    }
    if (!configurationRuntime.emptyDistanceReady || !isfinite(configurationRuntime.emptyDistanceRecord.distanceRuntime) ||
        fabsf(runtimeDistance - configurationRuntime.emptyDistanceRecord.distanceRuntime) > kModelReferenceEpsilonRuntime) {
      invalidateEmptyReferenceAfterStorageFailure("empty_get_mismatch");
      reason = "INVALID_EMPTY_RECORD";
      return false;
    }
    out = loaded.record;
  } else if (configurationRuntime.emptyDistanceReady) {
    invalidateEmptyReferenceAfterStorageFailure("empty_get_unexpected_unset");
    reason = "CONFIG_ERROR";
    return false;
  }
  return true;
}

bool LaserModule::setEmptyDistanceFromCurrent(
    EmptyDistanceRecord& out, String& reason) {
  ProfileEmptyDistanceRecord profileRecord{};
  if (!setEmptyDistanceFromCurrent(profileRecord, reason)) return false;
  return getEmptyDistance(out);
}

bool LaserModule::setEmptyDistanceFromCurrent(
    ProfileEmptyDistanceRecord& out, String& reason) {
  ScopedSemaphore lock(configurationRuntime.profileTransitionMutex);
  const FactsPublishOnExit publishFactsOnExit(*this);
  if (!lock.held()) {
    reason = "CONFIG_ERROR";
    return false;
  }
  if (configurationMutationBlocked(reason)) return false;
  if (!configurationRuntime.deviceConfig.schema1Managed ||
      configurationRuntime.deviceConfig.platformModel != PlatformModel::PLUS ||
      configurationRuntime.deviceConfig.sensorProfile == SensorProfileId::NONE) {
    reason = "UNSUPPORTED_PROFILE";
    return false;
  }
  if (!configOperational()) {
    reason = "CONFIG_ERROR";
    return false;
  }
  const uint32_t now = millis();
  const uint32_t freshLimitMs = sampleFreshnessLimitMs(configurationRuntime.deviceConfig.sensorProfile);
  if (!currentSampleValid || !lastMeasurementValid ||
      measurementRuntime.health().state() != MeasurementHealthState::READY ||
      !isfinite(currentSamplePhysicalMm) || currentSamplePhysicalMm <= 0.0f ||
      currentSampleAtMs == 0 || freshLimitMs == 0 ||
      now - currentSampleAtMs > freshLimitMs ||
      currentSampleSequence == 0 ||
      currentSampleReaderEpoch != measurementRuntime.reader().readerEpoch() ||
      currentSampleProfile != configurationRuntime.deviceConfig.sensorProfile ||
      currentSampleConfigGeneration != configurationRuntime.deviceConfig.generation) {
    reason = "NO_FRESH_SAMPLE";
    return false;
  }

  if (!configurationRuntime.productStore.saveEmpty(configurationRuntime.deviceConfig, currentSamplePhysicalMm, out)) {
    adoptDeviceConfig(configurationRuntime.productStore.load(), "empty_set_reload", reason);
    invalidateEmptyReferenceAfterStorageFailure("empty_set_storage_failed");
    reason = "NVS_WRITE_FAILED";
    return false;
  }
  if (configurationRuntime.deviceConfig.generation != out.configGeneration) currentSampleValid = false;
  configurationRuntime.deviceConfig.generation = out.configGeneration;
  configurationRuntime.emptyDistanceRecord.distanceRuntime = out.distanceMm * LASER_DISTANCE_MM_TO_RUNTIME_UNITS;
  configurationRuntime.emptyDistanceRecord.toleranceRuntime = out.toleranceMm * LASER_DISTANCE_MM_TO_RUNTIME_UNITS;
  configurationRuntime.emptyDistanceRecord.backend = static_cast<uint8_t>(measurementRuntime.reader().backend());
  configurationRuntime.emptyDistanceReady = true;
  // Re-measuring empty invalidates any previously fitted weight model.
  configurationRuntime.calibrationModelReady = false;
  configurationRuntime.dualZero.calibrationZeroDistance = configurationRuntime.emptyDistanceRecord.distanceRuntime;
  refreshEffectiveZero();
  distanceStateChain.reset("empty_set_current");
  distanceStateChain.setEmptyReference(configurationRuntime.emptyDistanceRecord.distanceRuntime, true);
  resetRuntimeZero("empty_set_current");
  resetStableTracking("empty_set_current", true);
  resetMeasurementPlane("empty_set_current", true);
  decisionRuntime.rhythmStateJudge.reset("empty_set_current");
  clearStableContractBridge("empty_set_current");
  if (statePort) {
    syncedStatePort()->setRuntimeReady(false);
    writeStartReadiness(millis(), nullptr, TopState::IDLE, false, 0.0f, nullptr);
  }
  SW_VERBOSE_SERIAL_PRINTF(
      "[EMPTY_DISTANCE] action=set_current result=ok distance_mm=%.2f tolerance_mm=%.2f profile=%s generation=%lu empty_revision=%lu sample_seq=%lu sample_age_ms=%lu\n",
      out.distanceMm,
      out.toleranceMm,
      sensorProfileName(out.sensorProfile),
      static_cast<unsigned long>(out.configGeneration),
      static_cast<unsigned long>(out.emptyRevision),
      static_cast<unsigned long>(currentSampleSequence),
      static_cast<unsigned long>(now - currentSampleAtMs));
  return true;
}

bool LaserModule::setEmptyDistance(float, String& reason) {
  reason = "USE_SET_CURRENT";
  return false;
}

bool LaserModule::clearEmptyDistance(String& reason) {
  ScopedSemaphore lock(configurationRuntime.profileTransitionMutex);
  const FactsPublishOnExit publishFactsOnExit(*this);
  if (!lock.held() || !configIdentityValid()) { reason = "CONFIG_ERROR"; return false; }
  if (configurationMutationBlocked(reason)) return false;
  if (!laserProfileConfigured()) { reason = "UNSUPPORTED_PROFILE"; return false; }
  ProfileEmptyDistanceRecord out{};
  if (!configurationRuntime.productStore.saveEmpty(configurationRuntime.deviceConfig, 0.0f, out)) {
    adoptDeviceConfig(configurationRuntime.productStore.load(), "empty_clear_reload", reason);
    invalidateEmptyReferenceAfterStorageFailure("empty_clear_storage_failed");
    reason = "NVS_WRITE_FAILED";
    return false;
  }
  if (configurationRuntime.deviceConfig.generation != out.configGeneration) currentSampleValid = false;
  configurationRuntime.deviceConfig.generation = out.configGeneration;
  configurationRuntime.emptyDistanceRecord = EmptyDistanceRecord{};
  configurationRuntime.emptyDistanceReady = false;
  configurationRuntime.calibrationModelReady = false;
  configurationRuntime.dualZero.calibrationZeroDistance = 0.0f;
  refreshEffectiveZero();
  applyDeviceConfigRuntimeEffects("empty_distance_clear");
  return true;
}

bool LaserModule::clearWeightModel(String& reason) {
  ScopedSemaphore lock(configurationRuntime.profileTransitionMutex);
  const FactsPublishOnExit publishFactsOnExit(*this);
  if (!lock.held()) {
    reason = "CONFIG_ERROR";
    return false;
  }
  if (configurationMutationBlocked(reason)) return false;
  if (!configurationRuntime.productStore.activeNamespace() || !configIdentityValid()) {
    reason = "CONFIG_ERROR";
    return false;
  }
  if (!configurationRuntime.productStore.clearWeightModel()) {
    configurationRuntime.calibrationModelReady = false;
    reason = "NVS_WRITE_FAILED";
    return false;
  }
  configurationRuntime.calibrationModelReady = false;
  configurationRuntime.calibrationModel = CalibrationModel{};
  configurationRuntime.calibrationModel.referenceDistance = configurationRuntime.emptyDistanceReady
      ? configurationRuntime.emptyDistanceRecord.distanceRuntime
      : 0.0f;
  configurationRuntime.calibrationModel.coefficients[0] = 0.0f;
  configurationRuntime.calibrationModel.coefficients[1] = 0.0f;
  configurationRuntime.calibrationModel.coefficients[2] = 0.0f;
  configurationRuntime.zeroDistance = configurationRuntime.calibrationModel.referenceDistance;
  configurationRuntime.scaleFactor = 1.0f;
  configurationRuntime.dualZero.calibrationZeroDistance = configurationRuntime.calibrationModel.referenceDistance;
  refreshEffectiveZero();
  distanceStateChain.reset("weight_model_clear");
  distanceStateChain.setEmptyReference(
      configurationRuntime.emptyDistanceRecord.distanceRuntime,
      configurationRuntime.emptyDistanceReady && isfinite(configurationRuntime.emptyDistanceRecord.distanceRuntime));
  resetRuntimeZero("weight_model_clear");
  resetStableTracking("weight_model_clear", true);
  resetMeasurementPlane("weight_model_clear", true);
  decisionRuntime.rhythmStateJudge.reset("weight_model_clear");
  clearStableContractBridge("weight_model_clear");
  if (statePort) {
    syncedStatePort()->setRuntimeReady(false);
    writeStartReadiness(millis(), nullptr, TopState::IDLE, false, 0.0f, nullptr);
  }
  // CAL:ZERO/SCALE:ZERO used to publish EVT:PARAM after the asynchronous
  // reset. Keep that existing consumer update, but only after NVS confirms
  // the synchronous clear succeeded.
  needSendParams = true;
  SW_VERBOSE_SERIAL_PRINTF(
      "[CAL] CLEAR_WEIGHT_MODEL result=success empty_distance_ready=%d\n",
      configurationRuntime.emptyDistanceReady ? 1 : 0);
  return true;
}

bool LaserModule::clearCalibrationParameters(String& reason) {
  // Parameter reset is independent of both the selected reader and D_e.
  // The command handler can acknowledge only after NVS readback succeeds.
  return clearWeightModel(reason);
}

bool LaserModule::setCalibrationModel(const CalibrationModel& model, String& reason) {
  ScopedSemaphore lock(configurationRuntime.profileTransitionMutex);
  const FactsPublishOnExit publishFactsOnExit(*this);
  if (!lock.held() || !configOperational()) {
    reason = "CONFIG_ERROR";
    return false;
  }
  if (configurationMutationBlocked(reason)) return false;
  if (!applyCalibrationModel(model, true, "cal_set_model", reason)) {
    return false;
  }

  resetStableTracking("cal_model", true);
  resetMeasurementPlane("cal_model", true);
  releaseOccupiedCycle("cal_model", millis());
  decisionRuntime.rhythmStateJudge.reset("cal_model_reset");
  clearStableContractBridge("cal_model");
  if (statePort) {
    writeStartReadiness(millis(), "cal_model", statePort->state(), false, 0.0f, "cal_model");
  }
  needSendParams = true;
  return true;
}

bool LaserModule::captureCalibrationPoint(float referenceWeightKg, CalibrationCapture& out, String& reason) {
  ScopedSemaphore lock(configurationRuntime.profileTransitionMutex);
  const FactsPublishOnExit publishFactsOnExit(*this);
  if (!lock.held() || !configOperational()) {
    reason = "CONFIG_ERROR";
    return false;
  }
  if (!isfinite(referenceWeightKg) || referenceWeightKg < 0.0f) {
    reason = "INVALID_REFERENCE_WEIGHT";
    return false;
  }

  if (!laserAvailable()) {
    reason = "INVALID_SAMPLE";
    return false;
  }

  // Laser calibration is distance-owned. This path remains usable after
  // CAL:ZERO, when no weight model exists yet, so the APP can first record
  // the device-specific 0 kg distance and then record loaded points.
  const bool distanceBackendActive =
      configurationRuntime.deviceConfig.laserInstalled &&
      (measurementRuntime.reader().backend() == LaserMeasurementBackend::CYD3S1612_IIC ||
       measurementRuntime.reader().backend() == LaserMeasurementBackend::LASER_485);
  if (distanceBackendActive) {
    const DistanceStateChainResult& distanceState = distanceStateChain.last();
    const bool isEmptyAnchor = referenceWeightKg <= 0.0001f;
    // The 0 kg point is recorded while the platform is empty, so there is no
    // occupied/user baseline yet. Non-zero points still require the normal
    // occupied baseline contract.
    const bool captureReady = isEmptyAnchor
        ? (distanceState.valid && distanceState.stable && isfinite(distanceState.distance))
        : (distanceState.valid && distanceState.baselineReady &&
           isfinite(distanceState.baselineDistance));
    if (!captureReady) {
      reason = "NOT_STABLE";
      return false;
    }

    calibrationCaptureCounter++;
    out.index = calibrationCaptureCounter;
    out.ts_ms = millis();
    const float capturedDistance = isEmptyAnchor
        ? distanceState.distance
        : distanceState.baselineDistance;
    out.distanceMm = capturedDistance * LASER_DISTANCE_RUNTIME_DIVISOR;
    out.referenceWeightKg = referenceWeightKg;
    const float predicted = configurationRuntime.calibrationModelReady
        ? evaluateCalibrationWeight(distanceState.baselineDistance)
        : NAN;
    out.predictedWeightKg = isfinite(predicted) ? predicted : 0.0f;
    out.stableFlag = true;
    out.validFlag = true;

    SW_VERBOSE_SERIAL_PRINTF("[CAL] CAPTURE idx=%lu dist_mm=%.2f ref_kg=%.2f pred_kg=%.2f source=DISTANCE_CHAIN\n",
        (unsigned long)out.index,
        out.distanceMm,
        out.referenceWeightKg,
        out.predictedWeightKg);
    return true;
  }

  if (stabilityRuntime.stableState != StableState::STABLE_LATCHED) {
    reason = "NOT_STABLE";
    return false;
  }

  if (!isfinite(stabilityRuntime.stableBaselineDistanceMm) || !isfinite(stabilityRuntime.stableBaselineWeight)) {
    reason = "INVALID_STABLE_BASELINE";
    return false;
  }

  calibrationCaptureCounter++;
  out.index = calibrationCaptureCounter;
  out.ts_ms = stabilityRuntime.stableLatchedAtMs ? stabilityRuntime.stableLatchedAtMs : millis();
  out.distanceMm = stabilityRuntime.stableBaselineDistanceMm;
  out.referenceWeightKg = referenceWeightKg;
  out.predictedWeightKg = stabilityRuntime.stableBaselineWeight;
  out.stableFlag = true;
  out.validFlag = true;

  SW_VERBOSE_SERIAL_PRINTF("[CAL] CAPTURE idx=%lu dist_mm=%.2f ref_kg=%.2f pred_kg=%.2f\n",
      (unsigned long)out.index, out.distanceMm, out.referenceWeightKg, out.predictedWeightKg);

  return true;
}

void LaserModule::loadDeviceConfig() {
  const auto result = configurationRuntime.productStore.initialize(hasFactorySlotLayout);
  configurationRuntime.deviceConfig = result.config;
  configurationRuntime.configStatus = result.status;
  SW_VERBOSE_SERIAL_PRINTF(
      "[DEVICE] CONFIG LOAD status=%s model=%s profile=%s generation=%lu\n",
      DeviceConfigStore::statusName(configurationRuntime.configStatus), platformModelName(configurationRuntime.deviceConfig.platformModel),
      sensorProfileName(configurationRuntime.deviceConfig.sensorProfile), static_cast<unsigned long>(configurationRuntime.deviceConfig.generation));
}

void LaserModule::loadEmptyDistance() {
  const auto loaded = configIdentityValid() && laserProfileConfigured()
      ? configurationRuntime.productStore.empty(configurationRuntime.deviceConfig) : ProfileEmptyLoadResult{};
  applyEmptyRecord(loaded);
}

void LaserModule::applyEmptyRecord(const ProfileEmptyLoadResult& loaded) {
  configurationRuntime.emptyDistanceRecord = EmptyDistanceRecord{};
  configurationRuntime.emptyDistanceReady = false;
  if (loaded.status != ProfileEmptyStoreStatus::SET) return;
  const auto backend = measurementRuntime.reader().backend();
  const bool j100 = configurationRuntime.deviceConfig.sensorProfile == SensorProfileId::J100_485;
  if (backend != (j100 ? LaserMeasurementBackend::LASER_485 : LaserMeasurementBackend::CYD3S1612_IIC))
    return;
  const float distance = loaded.record.distanceMm * LASER_DISTANCE_MM_TO_RUNTIME_UNITS;
  const float min = j100 ? LASER_WANG_VALID_RUNTIME_DISTANCE_MIN : LASER_VALID_RUNTIME_DISTANCE_MIN;
  const float max = j100 ? LASER_WANG_VALID_RUNTIME_DISTANCE_MAX : LASER_VALID_RUNTIME_DISTANCE_MAX;
  if (!isfinite(distance) || distance < min || distance > max) return;
  configurationRuntime.emptyDistanceRecord.distanceRuntime = distance;
  configurationRuntime.emptyDistanceRecord.toleranceRuntime = loaded.record.toleranceMm * LASER_DISTANCE_MM_TO_RUNTIME_UNITS;
  configurationRuntime.emptyDistanceRecord.backend = static_cast<uint8_t>(backend);
  configurationRuntime.emptyDistanceReady = true;
}

void LaserModule::configureDistanceStateChainForProfile(const char* source) {
  DistanceStateChainConfig distanceConfig{};
  if (configurationRuntime.deviceConfig.sensorProfile == SensorProfileId::CYD3S1612_IIC) {
    // This is a provisional observation preset, not an accepted CYD safety
    // policy. Protected CYD starts remain blocked pending labelled data.
    distanceConfig.emptyEnterDelta = 0.10f;
    distanceConfig.emptyExitDelta = 0.05f;
    distanceConfig.stableRange = 0.10f;
    distanceConfig.stableDrift = 0.10f;
    distanceConfig.baselineExitDelta = 0.20f;
  }
  distanceStateChain.configure(distanceConfig);
  distanceStateChain.reset(source ? source : "device_config");
  distanceStateChain.setEmptyReference(
      configurationRuntime.emptyDistanceRecord.distanceRuntime,
      configurationRuntime.emptyDistanceReady && isfinite(configurationRuntime.emptyDistanceRecord.distanceRuntime));
}

bool LaserModule::configurationMutationBlocked(String& reason) const {
  if (statePort && statePort->state() == TopState::RUNNING) {
    reason = "NOT_IDLE";
    return true;
  }
  // stopSoft() can leave the actuator physically active after the state
  // machine has already entered IDLE. Do not change reader/calibration then.
  if (waveObservation && waveObservation->isOutputActive()) {
    reason = "BUSY";
    return true;
  }
  return false;
}

void LaserModule::applyDeviceConfigRuntimeEffects(const char* source) {
  releaseOccupiedCycle(source, millis());
  resetStableTracking(source, true);
  resetRuntimeZero(source);
  resetStableSignalFilter();
  resetMeasurementPlane(source, true);
  configureDistanceStateChainForProfile(source);
  measurementRuntime.probePolicy().reset();
  decisionRuntime.rhythmStateJudge.reset(source ? source : "device_config");
  clearStableContractBridge(source ? source : "device_config");
  stabilityRuntime.stableContract.userPresent = false;
  stabilityRuntime.presenceEnterConfirmCount = 0;
  stabilityRuntime.presenceExitConfirmCount = 0;
  stabilityRuntime.invalidPresenceSamples = 0;
  stabilityRuntime.stableExitConfirmCount = 0;
  stabilityRuntime.stableExitPendingReason = nullptr;
  lastMeasurementValid = false;
  currentSampleValid = false;
  currentSamplePhysicalMm = NAN;
  currentSampleAtMs = 0;
  currentSampleSequence = 0;
  currentSampleReaderEpoch = measurementRuntime.reader().readerEpoch();
  currentSampleProfile = configurationRuntime.deviceConfig.sensorProfile;
  currentSampleConfigGeneration = configurationRuntime.deviceConfig.generation;
  lastInvalidReason = configurationRuntime.deviceConfig.laserInstalled ? nullptr : "LASER_NOT_INSTALLED";
  lastLogDist = -999.0f;
  resetMeasurementHealth(source ? source : "device_config", millis());

  logConfigTruth(source ? source : "device_config");

  if (!statePort) return;

  syncedStatePort()->setRuntimeReady(false);
  writeStartReadiness(
      millis(),
      source ? source : "device_config",
      statePort->state(),
      false,
      0.0f,
      source ? source : "device_config");
  syncSensorHealthToStateMachine();
}

void LaserModule::stopWaveForConfigurationFault(const char* source) {
  if (!statePort || statePort->state() != TopState::RUNNING) return;
  SW_VERBOSE_SERIAL_PRINTF(
      "[DEVICE] CONFIG_FAULT source=%s action=stop_for_config_fault reason=CONFIG_ERROR\n",
      source ? source : "unknown");
  syncedStatePort()->stopForConfigurationFault();
}

void LaserModule::invalidateEmptyReferenceAfterStorageFailure(
    const char* source) {
  // An anchor write or its independent readback failed. Reconcile flash
  // before using the cached anchor or coefficients for another start.
  configurationRuntime.emptyDistanceRecord = EmptyDistanceRecord{};
  configurationRuntime.emptyDistanceReady = false;
  configurationRuntime.calibrationModelReady = false;
  stopWaveForConfigurationFault(source);
  applyDeviceConfigRuntimeEffects(source);
  SW_VERBOSE_SERIAL_PRINTF(
      "[EMPTY_DISTANCE] action=invalidate reason=%s profile=%s generation=%lu\n",
      source ? source : "storage_error",
      sensorProfileName(configurationRuntime.deviceConfig.sensorProfile),
      static_cast<unsigned long>(configurationRuntime.deviceConfig.generation));
}

void LaserModule::loadCalibrationModel() {
  configurationRuntime.calibrationModelReady = false;
  configurationRuntime.calibrationModel = CalibrationModel{};
  configurationRuntime.zeroDistance = configurationRuntime.emptyDistanceReady ? configurationRuntime.emptyDistanceRecord.distanceRuntime : 0.0f;
  configurationRuntime.scaleFactor = 1.0f;
  configurationRuntime.dualZero.calibrationZeroDistance = configurationRuntime.zeroDistance;
  if (!configurationRuntime.emptyDistanceReady) return;
  CalibrationModel model{};
  String reason;
  if (configurationRuntime.productStore.weightModel(configurationRuntime.zeroDistance, model) == ModelRecordState::VALID) {
    applyCalibrationModel(model, false, "load", reason);
  }
}

void LaserModule::syncLegacyParamsFromModel() {
  configurationRuntime.zeroDistance = configurationRuntime.calibrationModel.referenceDistance;
  configurationRuntime.scaleFactor = (configurationRuntime.calibrationModel.type == CalibrationModelType::LINEAR)
      ? configurationRuntime.calibrationModel.coefficients[1]
      : 0.0f;
  configurationRuntime.dualZero.calibrationZeroDistance = configurationRuntime.calibrationModel.referenceDistance;
  refreshEffectiveZero();
}

bool LaserModule::applyCalibrationModel(
    const CalibrationModel& model,
    bool persist,
    const char* source,
    String& reason) {
  if (!CalibrationModelStore::isModelFinite(model)) {
    reason = "INVALID_MODEL";
    return false;
  }

  // Linear and quadratic APP fits both pass through the explicit 0 kg point.
  // Reject a non-zero intercept at the firmware boundary as a final guard
  // against empty-load drift from an old or manually entered model.
  if (fabsf(model.coefficients[2]) > 0.0001f) {
    reason = "EMPTY_ANCHOR_REQUIRED";
    return false;
  }

  const bool wangBackend =
      measurementRuntime.reader().backend() == LaserMeasurementBackend::LASER_485 ||
      (!DISTANCE_BACKEND_UNIFIED && !DISTANCE_BACKEND_CYD3S1612_IIC);
  const float monotonicMin = wangBackend
      ? LASER_WANG_VALID_RUNTIME_DISTANCE_MIN
      : LASER_VALID_RUNTIME_DISTANCE_MIN;
  const float monotonicMax = wangBackend
      ? LASER_WANG_VALID_RUNTIME_DISTANCE_MAX
      : LASER_VALID_RUNTIME_DISTANCE_MAX;
  if (!CalibrationModelStore::isModelMonotonic(model, monotonicMin, monotonicMax)) {
    reason = "NON_MONOTONIC";
    return false;
  }

  if (configurationRuntime.emptyDistanceReady && isfinite(configurationRuntime.emptyDistanceRecord.distanceRuntime)) {
    if (fabsf(model.referenceDistance - configurationRuntime.emptyDistanceRecord.distanceRuntime) >
        (configurationRuntime.emptyDistanceRecord.toleranceRuntime + kModelReferenceEpsilonRuntime)) {
      reason = "EMPTY_DISTANCE_MISMATCH";
      return false;
    }
  } else {
    // D_e is an explicit型号页 setting. A CAL:SET_MODEL reference is never
    // promoted to D_e, including for legacy callers; this keeps the weight
    // model and the distance-state anchor independent.
    reason = "EMPTY_DISTANCE_REQUIRED";
    return false;
  }

  CalibrationModel anchored = model;
  anchored.referenceDistance = configurationRuntime.emptyDistanceRecord.distanceRuntime;
  if (anchored.type == CalibrationModelType::LINEAR && anchored.coefficients[0] != 0.0f) {
    reason = "INVALID_MODEL";
    return false;
  }
  if (persist) {
    const auto anchor = configurationRuntime.productStore.empty(configurationRuntime.deviceConfig);
    if (anchor.status != ProfileEmptyStoreStatus::SET ||
        anchor.record.distanceMm * LASER_DISTANCE_MM_TO_RUNTIME_UNITS != anchored.referenceDistance) {
      invalidateEmptyReferenceAfterStorageFailure("cal_model_empty_readback");
      reason = anchor.status == ProfileEmptyStoreStatus::STORAGE_UNAVAILABLE ? "READ_FAILED" : "EMPTY_DISTANCE_MISMATCH";
      return false;
    }
    if (!configurationRuntime.productStore.saveWeightModel(anchored)) {
      configurationRuntime.calibrationModelReady = false;
      reason = "NVS_WRITE_FAILED";
      return false;
    }
  }
  configurationRuntime.calibrationModel = anchored;
  configurationRuntime.calibrationModelReady = true;
  syncLegacyParamsFromModel();
  distanceStateChain.reset(source ? source : "model_apply");
  distanceStateChain.setEmptyReference(
      configurationRuntime.emptyDistanceRecord.distanceRuntime,
      configurationRuntime.emptyDistanceReady && isfinite(configurationRuntime.emptyDistanceRecord.distanceRuntime));
  resetRuntimeZero(source);

  SW_VERBOSE_SERIAL_PRINTF("[CAL] MODEL APPLY source=%s type=%s ref=%.2f c0=%.6f c1=%.6f c2=%.6f\n",
      source ? source : "unknown",
      calibrationModelTypeName(configurationRuntime.calibrationModel.type),
      configurationRuntime.calibrationModel.referenceDistance,
      configurationRuntime.calibrationModel.coefficients[0],
      configurationRuntime.calibrationModel.coefficients[1],
      configurationRuntime.calibrationModel.coefficients[2]);
  return true;
}

float LaserModule::evaluateCalibrationWeight(
    const CalibrationModel& model,
    float distance,
    float zeroReferenceDistance) const {
  return CalibrationRuntime::evaluateWeight(model, distance, zeroReferenceDistance);
}

float LaserModule::evaluateCalibrationWeight(const CalibrationModel& model, float distance) const {
  return evaluateCalibrationWeight(model, distance, model.referenceDistance);
}

float LaserModule::evaluateCalibrationWeight(float distance) const {
  if (!configurationRuntime.calibrationModelReady) {
    return NAN;
  }
  // The persisted calibration reference is the only formal zero used by the
  // model. Runtime-zero observation remains diagnostic state and must never
  // move the deployed model's intercept after calibration.
  return CalibrationRuntime::evaluateClampedWeight(
      configurationRuntime.calibrationModel,
      distance,
      configurationRuntime.calibrationModel.referenceDistance);
}
