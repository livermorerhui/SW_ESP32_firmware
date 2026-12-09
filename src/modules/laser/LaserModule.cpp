#include "LaserModule.h"
#include "core/HumanReadableLog.h"
#include "core/LogMarkers.h"
#include "core/VerboseSerial.h"
#include <esp_ota_ops.h>
#include <esp_app_format.h>
#include <math.h>
#include <string.h>

namespace {
constexpr uint32_t kLaserLoopIntervalNoLaserMs = 200UL;
constexpr uint32_t kLaserLoopIntervalUnavailableIdleMs = 250UL;
constexpr uint32_t kLaserUnavailableIdleReadBackoffMs = 3000UL;
constexpr uint32_t kLaserRuntimeReadFailBackoffMs = 0UL;
constexpr float kModelReferenceEpsilonRuntime = 0.00001f;
// Temporary transport freshness guard derived from the existing poll periods.
// Product acceptance must replace/confirm it with each sensor's captured
// inter-sample distribution; it is not a CYD state-classification threshold.
uint32_t sampleFreshnessLimitMs(SensorProfileId profile) {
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
bool hasFactorySlotLayout() {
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

}  // namespace

const char* LaserModule::calibrationModelTypeName(CalibrationModelType type) {
  switch (type) {
    case CalibrationModelType::LINEAR:
      return "LINEAR";
    case CalibrationModelType::QUADRATIC:
      return "QUADRATIC";
  }
  return "UNKNOWN";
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

void LaserModule::begin(EventBus* eb, LaserStatePort* statePortArg, WaveObservation* waveObservation) {
  bus = eb;
  statePort = statePortArg;
  this->waveObservation = waveObservation;
  lastObservedTopState = statePort ? statePort->state() : TopState::IDLE;
  phase2Thresholds = phase2ThresholdConfig();

  configurationRuntime.profileTransitionMutex = xSemaphoreCreateMutex();
  configurationRuntime.productStore.begin();
  loadDeviceConfig();
  resetMeasurementHealth("boot", millis());
  // The persistent profile selects one physical reader. Base does not touch
  // UART/IIC or wait for either external sensor during startup.
  const bool bootConfigReadable = configIdentityValid();
  const SensorProfileId bootProfile = bootConfigReadable
      ? configurationRuntime.deviceConfig.sensorProfile
      : SensorProfileId::NONE;
  if (!measurementRuntime.reader().configure(bootProfile)) {
    configurationRuntime.configStatus = DeviceConfigStoreStatus::UNSUPPORTED_PROFILE;
    measurementRuntime.reader().stop();
  }
  loadEmptyDistance();
  loadCalibrationModel();

  SW_VERBOSE_SERIAL_PRINTF("\n=== LaserModule boot ===\nZero=%.2f K=%.4f\n", configurationRuntime.zeroDistance, configurationRuntime.scaleFactor);
  SW_VERBOSE_SERIAL_PRINTF("[DEVICE] CONFIG platform_model=%s laser_installed=%d\n",
      platformModelName(configurationRuntime.deviceConfig.platformModel),
      configurationRuntime.deviceConfig.laserInstalled ? 1 : 0);
  logConfigTruth("boot");
  SW_VERBOSE_SERIAL_PRINTF("[CAL] MODEL type=%s ref=%.2f c0=%.6f c1=%.6f c2=%.6f\n",
      calibrationModelTypeName(configurationRuntime.calibrationModel.type),
      configurationRuntime.calibrationModel.referenceDistance,
      configurationRuntime.calibrationModel.coefficients[0],
      configurationRuntime.calibrationModel.coefficients[1],
      configurationRuntime.calibrationModel.coefficients[2]);
  HumanReadableLog::measurement("激光测量模块已初始化");

  configureDistanceStateChainForProfile("boot");

  needSendParams = true;
  decisionRuntime.rhythmStateJudge.configure(phase2Thresholds.rhythm);
  decisionRuntime.rhythmStateJudge.reset("boot");
  refreshEffectiveZero();
  resetStableSignalFilter();
  syncStableLiveContract(millis());
  clearStableContractBridge("boot");
  resetMeasurementPlane("boot", false);
}

void LaserModule::startTask() {
  xTaskCreatePinnedToCore(taskThunk, "LaserTask", 4096, this, 2, NULL, 1);
  SW_VERBOSE_SERIAL_PRINTLN("[OK] LaserModule started");
  HumanReadableLog::measurement("测量任务已启动");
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

float LaserModule::getWeightKg() const {
  return latestWeightKg;
}

bool LaserModule::isUserPresent() const {
  return stabilityRuntime.stableContract.userPresent;
}

bool LaserModule::baselineReady() const {
  return stabilityRuntime.stableContract.baselineReadyLatched;
}

float LaserModule::stableWeightKg() const {
  return stabilityRuntime.stableContract.stableReadyLive ? stabilityRuntime.stableBaselineWeight : 0.0f;
}

PlatformModel LaserModule::platformModel() const {
  return configurationRuntime.deviceConfig.platformModel;
}

bool LaserModule::laserInstalled() const {
  return configurationRuntime.deviceConfig.laserInstalled;
}

bool LaserModule::laserProfileConfigured() const {
  // Keep laserInstalled() as the legacy hardware-capability field. The actual
  // Plus configuration fact is the persisted, known sensor profile.
  return configurationRuntime.deviceConfig.platformModel == PlatformModel::PLUS &&
      configurationRuntime.deviceConfig.sensorProfile != SensorProfileId::NONE &&
      isKnownSensorProfile(configurationRuntime.deviceConfig.sensorProfile);
}

bool LaserModule::laserAvailable() const {
  return configOperational() && configurationRuntime.deviceConfig.laserInstalled &&
      lastMeasurementValid &&
      measurementRuntime.health().state() == MeasurementHealthState::READY &&
      currentSampleValid &&
      currentSampleProfile == configurationRuntime.deviceConfig.sensorProfile &&
      currentSampleReaderEpoch == measurementRuntime.reader().readerEpoch() &&
      currentSampleAtMs != 0 &&
      (millis() - currentSampleAtMs) <=
          sampleFreshnessLimitMs(configurationRuntime.deviceConfig.sensorProfile);
}

MeasurementHealthState LaserModule::measurementHealth() const {
  if (!configurationRuntime.deviceConfig.laserInstalled) {
    return MeasurementHealthState::FAULT;
  }
  return measurementRuntime.health().state();
}

bool LaserModule::measurementFaultConfirmed() const {
  return configOperational() && configurationRuntime.deviceConfig.laserInstalled &&
      measurementRuntime.health().faultConfirmed();
}

bool LaserModule::measurementStartupResolved() const {
  if (!configOperational() || !configurationRuntime.deviceConfig.laserInstalled ||
      configurationRuntime.deviceConfig.sensorProfile == SensorProfileId::NONE) {
    return true;
  }
  return measurementRuntime.health().startupResolved();
}

bool LaserModule::configurationValid() const {
  return configOperational();
}

bool LaserModule::protectionDegraded() const {
  if (!configurationRuntime.deviceConfig.laserInstalled) {
    return true;
  }
  if (!configOperational()) return false;
  return measurementFaultConfirmed();
}

void LaserModule::getDeviceConfig(DeviceConfigSnapshot& out) const {
  out = configurationRuntime.deviceConfig;
}

void LaserModule::attachFactsMailbox(MeasurementFactsMailbox* mailbox) {
  factsMailbox = mailbox;
  publishMeasurementFacts();
}

MeasurementFactsSnapshot LaserModule::captureMeasurementFacts() const {
  MeasurementFactsSnapshot facts{};
  facts.userPresent = isUserPresent();
  facts.baselineReady = baselineReady();
  facts.stableWeightKg = stableWeightKg();
  facts.platformModel = platformModel();
  facts.laserInstalled = laserInstalled();
  facts.laserProfileConfigured = laserProfileConfigured();
  // Same conditions as laserAvailable() minus the age check, which the
  // mailbox evaluates at read time with the same limit.
  facts.laserAvailableIgnoringAge = configOperational() && configurationRuntime.deviceConfig.laserInstalled &&
      lastMeasurementValid &&
      measurementRuntime.health().state() == MeasurementHealthState::READY &&
      currentSampleValid &&
      currentSampleProfile == configurationRuntime.deviceConfig.sensorProfile &&
      currentSampleReaderEpoch == measurementRuntime.reader().readerEpoch() &&
      currentSampleAtMs != 0;
  facts.sampleAtMs = currentSampleAtMs;
  facts.sampleFreshnessLimitMs = sampleFreshnessLimitMs(configurationRuntime.deviceConfig.sensorProfile);
  facts.measurementHealth = measurementHealth();
  facts.measurementFaultConfirmed = measurementFaultConfirmed();
  facts.measurementStartupResolved = measurementStartupResolved();
  facts.configurationValid = configurationValid();
  facts.startConfigurationComplete = startConfigurationComplete();
  facts.protectedStartPolicyAvailable = protectedStartPolicyAvailable();
  return facts;
}

void LaserModule::publishMeasurementFacts() {
  if (factsMailbox) factsMailbox->publish(captureMeasurementFacts());
}

LaserStatePort* LaserModule::syncedStatePort() {
  publishMeasurementFacts();
  return statePort;
}

void LaserModule::writeStartReadiness(
    uint32_t now,
    const char* logSource,
    TopState topState,
    bool ready,
    float stableWeightKgValue,
    const char* bridge) {
  if (!statePort) return;
  if (logSource) {
    logStartReadyWriteback(now, logSource, topState, ready, stableWeightKgValue, bridge);
  }
  syncedStatePort()->setStartReadiness(ready, stableWeightKgValue);
}

bool LaserModule::configOperational() const {
  if (!configurationRuntime.profileTransitionMutex || configurationRuntime.configTransitionActive ||
      !configIdentityValid() || configurationRuntime.configStatus == DeviceConfigStoreStatus::LEGACY_RESERVED ||
      configurationRuntime.deviceConfig.laserState == ModelRecordState::INVALID ||
      configurationRuntime.deviceConfig.laserState == ModelRecordState::READ_FAILED) {
    return false;
  }
  if (configurationRuntime.deviceConfig.platformModel == PlatformModel::BASE) {
    return configurationRuntime.deviceConfig.sensorProfile == SensorProfileId::NONE;
  }
  // Plus without a selected laser profile is a valid degraded configuration.
  // The reader remains stopped and the ESP32 owns the degraded start decision.
  if (configurationRuntime.deviceConfig.platformModel == PlatformModel::PLUS &&
      configurationRuntime.deviceConfig.sensorProfile == SensorProfileId::NONE) {
    return true;
  }
  return configurationRuntime.deviceConfig.platformModel == PlatformModel::PLUS &&
      configurationRuntime.deviceConfig.sensorProfile != SensorProfileId::NONE &&
      isKnownSensorProfile(configurationRuntime.deviceConfig.sensorProfile) &&
      measurementRuntime.reader().selectedProfile() == configurationRuntime.deviceConfig.sensorProfile;
}

bool LaserModule::configIdentityValid() const {
  return configurationRuntime.configStatus == DeviceConfigStoreStatus::LEGACY_RESERVED ||
      configurationRuntime.configStatus == DeviceConfigStoreStatus::READY;
}

bool LaserModule::startConfigurationComplete() const {
  if (!configOperational()) return false;
  if (configurationRuntime.deviceConfig.platformModel == PlatformModel::BASE) {
    return true;
  }
  if (configurationRuntime.deviceConfig.platformModel == PlatformModel::PLUS &&
      configurationRuntime.deviceConfig.sensorProfile == SensorProfileId::NONE) {
    return true;
  }
  return configurationRuntime.deviceConfig.platformModel == PlatformModel::PLUS &&
      configurationRuntime.emptyDistanceReady &&
      isfinite(configurationRuntime.emptyDistanceRecord.distanceRuntime) &&
      isfinite(configurationRuntime.emptyDistanceRecord.toleranceRuntime);
}

bool LaserModule::protectedStartPolicyAvailable() const {
  if (!configOperational()) return false;
  if (configurationRuntime.deviceConfig.platformModel == PlatformModel::BASE) return true;
  // J100 is the sole current profile with an accepted protected path.
  // CYD can collect measurements/D_e but its protection policy awaits
  // labelled, real-device validation.
  return configurationRuntime.deviceConfig.platformModel == PlatformModel::PLUS &&
      configurationRuntime.deviceConfig.sensorProfile == SensorProfileId::J100_485;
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

bool LaserModule::setStreamSubscription(bool enabled, uint8_t rateHz, String& reason) {
  if (rateHz < ProtocolSupport::kStreamMinRateHz || rateHz > ProtocolSupport::kStreamMaxRateHz) {
    reason = "INVALID_PARAM";
    return false;
  }
  streamEnabled = enabled;
  streamRateHz = rateHz;
  lastStreamPublishedAtMs = 0;
  SW_VERBOSE_SERIAL_PRINTF(
      "[STREAM_CONTROL] action=set enabled=%d rate_hz=%u source=STREAM_SET\n",
      streamEnabled ? 1 : 0,
      static_cast<unsigned>(streamRateHz));
  return true;
}

void LaserModule::resetStreamSubscription(const char* reason) {
  const bool wasEnabled = streamEnabled;
  streamEnabled = false;
  streamRateHz = ProtocolSupport::kStreamDefaultRateHz;
  lastStreamPublishedAtMs = 0;
  SW_VERBOSE_SERIAL_PRINTF(
      "[STREAM_CONTROL] action=reset enabled=0 rate_hz=%u previous_enabled=%d reason=%s\n",
      static_cast<unsigned>(streamRateHz),
      wasEnabled ? 1 : 0,
      reason ? reason : "unspecified");
}

bool LaserModule::streamSubscriptionEnabled() const {
  return streamEnabled;
}

uint8_t LaserModule::streamSubscriptionRateHz() const {
  return streamRateHz;
}

float LaserModule::getMean(const float* values) const {
  float sum = 0;
  for (int i = 0; i < stabilityRuntime.bufCount; i++) sum += values[i];
  return (stabilityRuntime.bufCount == 0) ? 0 : (sum / stabilityRuntime.bufCount);
}

float LaserModule::getStdDev(const float* values) const {
  if (stabilityRuntime.bufCount < 2) return 999.0f;
  float mean = getMean(values);
  float sumSqDiff = 0;
  for (int i = 0; i < stabilityRuntime.bufCount; i++) sumSqDiff += pow(values[i] - mean, 2);
  return sqrt(sumSqDiff / stabilityRuntime.bufCount);
}

void LaserModule::taskThunk(void* arg) {
  static_cast<LaserModule*>(arg)->taskLoop();
}

void LaserModule::resetMeasurementPlane(const char* reason, bool logReset) {
  measurementRuntime.plane().reset(reason, logReset);
}

void LaserModule::resetMeasurementHealth(const char* reason, uint32_t now) {
  const MeasurementHealthTransition transition =
      measurementRuntime.health().reset(now, configurationRuntime.deviceConfig.laserInstalled);
  if (transition.changed) {
    logMeasurementHealthChange(now, transition.previous, transition.next, reason);
  }
}

void LaserModule::logMeasurementHealthChange(
    uint32_t now,
    MeasurementHealthState previous,
    MeasurementHealthState next,
    const char* reason) const {
  SW_VERBOSE_SERIAL_PRINTF(
      "[MEASUREMENT_HEALTH] state=%s previous=%s reason=%s ever_ready=%d success=%u failure=%u uptime_ms=%lu\n",
      measurementHealthStateName(next),
      measurementHealthStateName(previous),
      reason ? reason : "unknown",
      measurementRuntime.health().everReady() ? 1 : 0,
      static_cast<unsigned>(measurementRuntime.health().successSamples()),
      static_cast<unsigned>(measurementRuntime.health().failureSamples()),
      static_cast<unsigned long>(now));
  if (next == MeasurementHealthState::READY) {
    HumanReadableLog::measurement("激光传感器已恢复，可以继续测量");
  } else if (next == MeasurementHealthState::FAULT) {
    HumanReadableLog::measurement("激光传感器暂不可用，正在等待恢复");
  }
}

void LaserModule::syncSensorHealthToStateMachine() {
  if (!statePort) return;
  if (!configurationRuntime.deviceConfig.laserInstalled) {
    syncedStatePort()->setSensorHealthy(false);
    return;
  }
  if (measurementRuntime.health().state() == MeasurementHealthState::READY) {
    syncedStatePort()->setSensorHealthy(true);
    return;
  }
  if (measurementRuntime.health().state() == MeasurementHealthState::FAULT) {
    syncedStatePort()->setSensorHealthy(false);
  }
}

void LaserModule::updateMeasurementHealth(
    uint32_t now,
    bool transportOk,
    bool validDistance,
    const char* reason) {
  const MeasurementHealthTransition transition =
      measurementRuntime.health().observe(
          now,
          configurationRuntime.deviceConfig.laserInstalled,
          transportOk,
          validDistance);
  if (transition.changed) {
    logMeasurementHealthChange(now, transition.previous, transition.next, reason);
  }
  syncSensorHealthToStateMachine();
}

void LaserModule::publishMeasurementSample(
    uint32_t now,
    bool valid,
    float distance,
    float weight,
    const char* reason) {
  publishMeasurementSample(now, valid, valid, distance, weight, reason, reason);
}

void LaserModule::publishMeasurementSample(
    uint32_t now,
    bool distanceValid,
    bool weightValid,
    float distance,
    float weight,
    const char* distanceReason,
    const char* weightReason) {
  const MeasurementPlaneRecordResult sample =
      measurementRuntime.plane().record(
          now,
          distanceValid,
          weightValid,
          distance,
          weight,
          distanceReason,
          weightReason,
          laserMeasurementBackendName(measurementRuntime.reader().backend()));
  if (!sample.shouldPublish) {
    return;
  }
  if (!shouldPublishStreamSample(now)) {
    return;
  }
  if (bus) {
    bus->publish(sample.event);
  }
  measurementRuntime.plane().notePublished(sample);
}

bool LaserModule::shouldPublishStreamSample(uint32_t now) {
  if (!streamEnabled) {
    return false;
  }
  const uint8_t rateHz = streamRateHz;
  if (rateHz == 0) {
    return false;
  }
  const uint32_t minIntervalMs = 1000UL / static_cast<uint32_t>(rateHz);
  if (lastStreamPublishedAtMs != 0 && (now - lastStreamPublishedAtMs) < minIntervalMs) {
    return false;
  }
  lastStreamPublishedAtMs = now;
  return true;
}

void LaserModule::logLatestMeasurementPlaneSummary(const char* trigger) {
  measurementRuntime.plane().logLatest(trigger);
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
  latestWeightKg = 0.0f;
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

float LaserModule::computeUnlockedEffectiveZeroDistance() const {
  EffectiveZeroInput input{};
  input.calibrationZeroDistance = configurationRuntime.dualZero.calibrationZeroDistance;
  input.calibrationModelReferenceDistance = configurationRuntime.calibrationModel.referenceDistance;
  input.legacyZeroDistance = configurationRuntime.zeroDistance;
  input.applyRuntimeZero = phase2Thresholds.runtimeZero.applyToWeightConversion;
  input.runtimeZeroValid = configurationRuntime.dualZero.runtimeZeroValid;
  input.runtimeZeroDistance = configurationRuntime.dualZero.runtimeZeroDistance;
  input.clampMaxOffsetFromCalibration =
      phase2Thresholds.runtimeZero.clampMaxOffsetFromCalibration;
  return CalibrationRuntime::computeUnlockedEffectiveZero(input).effectiveZeroDistance;
}

float LaserModule::computeEffectiveZeroDistance() const {
  EffectiveZeroInput input{};
  input.calibrationZeroDistance = configurationRuntime.dualZero.calibrationZeroDistance;
  input.calibrationModelReferenceDistance = configurationRuntime.calibrationModel.referenceDistance;
  input.legacyZeroDistance = configurationRuntime.zeroDistance;
  input.applyRuntimeZero = phase2Thresholds.runtimeZero.applyToWeightConversion;
  input.runtimeZeroValid = configurationRuntime.dualZero.runtimeZeroValid;
  input.runtimeZeroDistance = configurationRuntime.dualZero.runtimeZeroDistance;
  input.clampMaxOffsetFromCalibration =
      phase2Thresholds.runtimeZero.clampMaxOffsetFromCalibration;
  input.effectiveZeroLocked = configurationRuntime.dualZero.effectiveZeroLocked;
  input.lockedEffectiveZeroDistance = configurationRuntime.dualZero.effectiveZeroDistance;
  return CalibrationRuntime::computeEffectiveZero(input).effectiveZeroDistance;
}

void LaserModule::refreshEffectiveZero() {
  configurationRuntime.dualZero.effectiveZeroDistance = computeEffectiveZeroDistance();
}

void LaserModule::resetStableSignalFilter() {
  stabilityRuntime.resetSignalFilter();
}

bool LaserModule::updateStableSignalFilter(
    float distance,
    float& filteredDistance,
    float& filteredWeight) {
  if (!isfinite(distance)) {
    resetStableSignalFilter();
    filteredDistance = NAN;
    filteredWeight = NAN;
    return false;
  }

  const float alpha = phase2Thresholds.stable.filterDistanceAlpha;
  if (!stabilityRuntime.stableFilterValid || !isfinite(stabilityRuntime.stableFilteredDistance)) {
    stabilityRuntime.stableFilteredDistance = distance;
    stabilityRuntime.stableFilterValid = true;
  } else {
    stabilityRuntime.stableFilteredDistance =
        stabilityRuntime.stableFilteredDistance + alpha * (distance - stabilityRuntime.stableFilteredDistance);
  }

  stabilityRuntime.stableFilteredWeight = evaluateCalibrationWeight(stabilityRuntime.stableFilteredDistance);
  if (!isfinite(stabilityRuntime.stableFilteredWeight)) {
    resetStableSignalFilter();
    filteredDistance = NAN;
    filteredWeight = NAN;
    return false;
  }

  filteredDistance = stabilityRuntime.stableFilteredDistance;
  filteredWeight = stabilityRuntime.stableFilteredWeight;
  return true;
}

void LaserModule::lockEffectiveZeroForOccupiedCycle(uint32_t now, const char* reason) {
  if (configurationRuntime.dualZero.effectiveZeroLocked) {
    return;
  }

  configurationRuntime.dualZero.occupiedCycleActive = true;
  configurationRuntime.dualZero.effectiveZeroLocked = true;
  configurationRuntime.dualZero.effectiveZeroDistance = computeUnlockedEffectiveZeroDistance();
  configurationRuntime.dualZero.effectiveZeroUsesRuntime =
      phase2Thresholds.runtimeZero.applyToWeightConversion &&
      configurationRuntime.dualZero.runtimeZeroValid &&
      fabsf(configurationRuntime.dualZero.effectiveZeroDistance - configurationRuntime.dualZero.calibrationZeroDistance) > 0.0001f;
  configurationRuntime.dualZero.effectiveZeroLockedAtMs = now;

  SW_VERBOSE_SERIAL_PRINTF(
      "[ZERO_EFFECTIVE] action=lock reason=%s occupied_cycle=1 source=%s effective_zero=%.2f calibration_zero=%.2f runtime_zero=%.2f\n",
      reason ? reason : "occupied_cycle_start",
      configurationRuntime.dualZero.effectiveZeroUsesRuntime ? "runtime_zero" : "calibration_zero",
      configurationRuntime.dualZero.effectiveZeroDistance,
      configurationRuntime.dualZero.calibrationZeroDistance,
      configurationRuntime.dualZero.runtimeZeroValid ? configurationRuntime.dualZero.runtimeZeroDistance : configurationRuntime.dualZero.calibrationZeroDistance);
}

void LaserModule::releaseOccupiedCycle(const char* reason, uint32_t now) {
  const bool wasLocked = configurationRuntime.dualZero.effectiveZeroLocked || configurationRuntime.dualZero.occupiedCycleActive;
  configurationRuntime.dualZero.occupiedCycleActive = false;
  configurationRuntime.dualZero.effectiveZeroLocked = false;
  configurationRuntime.dualZero.effectiveZeroUsesRuntime = false;
  configurationRuntime.dualZero.effectiveZeroLockedAtMs = 0;
  resetStableSignalFilter();
  refreshEffectiveZero();

  if (wasLocked) {
    SW_VERBOSE_SERIAL_PRINTF(
        "[ZERO_EFFECTIVE] action=unlock reason=%s occupied_cycle=0 effective_zero=%.2f now_ms=%lu\n",
        reason ? reason : "occupied_cycle_clear",
        configurationRuntime.dualZero.effectiveZeroDistance,
        static_cast<unsigned long>(now));
  }
}

void LaserModule::resetRuntimeZero(const char* reason) {
  const bool hadRuntimeZero = configurationRuntime.dualZero.runtimeZeroValid;
  configurationRuntime.dualZero.runtimeZeroDistance = 0.0f;
  configurationRuntime.dualZero.runtimeZeroValid = false;
  configurationRuntime.dualZero.effectiveZeroUsesRuntime = false;
  configurationRuntime.dualZero.runtimeZeroCapturedAtMs = 0;
  configurationRuntime.dualZero.lastRuntimeZeroCandidateDistance = 0.0f;
  configurationRuntime.dualZero.runtimeZeroWindowStartedAtMs = 0;
  runtimeZeroRuntime.resetWindow();
  refreshEffectiveZero();

  if (hadRuntimeZero) {
    SW_VERBOSE_SERIAL_PRINTF(
        "[ZERO_RUNTIME] CLEAR reason=%s calibration_zero=%.2f effective_zero=%.2f\n",
        reason ? reason : "unspecified",
        configurationRuntime.dualZero.calibrationZeroDistance,
        configurationRuntime.dualZero.effectiveZeroDistance);
  }
}

void LaserModule::observeRuntimeZero(float distance, float weight, uint32_t now) {
  const LaserRuntimeZeroThresholdConfig& runtimeZeroCfg = phase2Thresholds.runtimeZero;
  const TopState currentTopState = statePort ? statePort->state() : TopState::IDLE;
  RuntimeZeroEligibilityInput eligibilityInput{};
  eligibilityInput.distance = distance;
  eligibilityInput.weight = weight;
  eligibilityInput.topState = currentTopState;
  eligibilityInput.userPresent = stabilityRuntime.stableContract.userPresent;
  eligibilityInput.stableCandidate = stabilityRuntime.stableContract.stableCandidate;
  eligibilityInput.occupiedCycleActive = configurationRuntime.dualZero.occupiedCycleActive;
  eligibilityInput.effectiveZeroLocked = configurationRuntime.dualZero.effectiveZeroLocked;
  eligibilityInput.baselineReadyLatched = stabilityRuntime.stableContract.baselineReadyLatched;
  const RuntimeZeroDecision eligibility =
      runtimeZeroRuntime.observer.evaluateEligibility(runtimeZeroCfg, eligibilityInput);
  if (!eligibility.eligible) {
    if (eligibility.shouldResetWindow) {
      runtimeZeroRuntime.resetWindow();
      configurationRuntime.dualZero.runtimeZeroWindowStartedAtMs = 0;
    }
    runtimeZeroRuntime.observer.noteDecision(now, eligibility);
    return;
  }

  if (eligibility.shouldResetWindow) {
    runtimeZeroRuntime.resetWindow();
    configurationRuntime.dualZero.runtimeZeroWindowStartedAtMs = 0;
  }

  if (runtimeZeroRuntime.empty()) {
    configurationRuntime.dualZero.runtimeZeroWindowStartedAtMs = now;
  }

  runtimeZeroRuntime.push(distance);
  const RuntimeZeroWindowInput windowInput =
      runtimeZeroRuntime.window(configurationRuntime.dualZero.calibrationZeroDistance);
  const RuntimeZeroDecision decision =
      runtimeZeroRuntime.observer.evaluateWindow(runtimeZeroCfg, windowInput);
  if (!decision.shouldRefresh) {
    runtimeZeroRuntime.observer.noteDecision(now, decision);
    return;
  }

  configurationRuntime.dualZero.lastRuntimeZeroCandidateDistance = decision.stats.mean;
  const bool changed =
      !configurationRuntime.dualZero.runtimeZeroValid ||
      fabsf(configurationRuntime.dualZero.runtimeZeroDistance - decision.stats.mean) > 0.0001f;
  configurationRuntime.dualZero.runtimeZeroDistance = decision.stats.mean;
  configurationRuntime.dualZero.runtimeZeroValid = true;
  configurationRuntime.dualZero.runtimeZeroCapturedAtMs = now;
  configurationRuntime.dualZero.effectiveZeroUsesRuntime = runtimeZeroCfg.applyToWeightConversion;
  refreshEffectiveZero();
  runtimeZeroRuntime.observer.noteDecision(now, decision);

  if (changed) {
    SW_VERBOSE_SERIAL_PRINTF(
        "[ZERO_RUNTIME] REFRESH runtime_zero=%.2f calibration_zero=%.2f effective_zero=%.2f "
        "samples=%u std=%.4f range=%.4f window_ms=%lu apply_to_weight=%d\n",
        configurationRuntime.dualZero.runtimeZeroDistance,
        configurationRuntime.dualZero.calibrationZeroDistance,
        configurationRuntime.dualZero.effectiveZeroDistance,
        static_cast<unsigned>(decision.requiredSamples),
        decision.stats.stddev,
        decision.stats.range,
        static_cast<unsigned long>(
            configurationRuntime.dualZero.runtimeZeroWindowStartedAtMs > 0 && now >= configurationRuntime.dualZero.runtimeZeroWindowStartedAtMs
                ? (now - configurationRuntime.dualZero.runtimeZeroWindowStartedAtMs)
                : 0),
        runtimeZeroCfg.applyToWeightConversion ? 1 : 0);
  }
}

void LaserModule::noteDistanceValidity(
    bool valid,
    uint16_t rawRegister,
    int16_t signedRaw,
    float scaledDistance,
    bool sentinel,
    const char* reason,
    uint32_t now) {
  if (valid) {
    if (!lastMeasurementValid) {
      LaserDiagnostics::logDistanceValid(rawRegister, signedRaw, scaledDistance);
    }
    lastMeasurementValid = true;
    lastInvalidReason = nullptr;
    return;
  }

  if (reason && strcmp(reason, "READ_FAIL") == 0) {
    lastMeasurementValid = false;
    currentSampleValid = false;
    lastInvalidReason = reason;
    return;
  }

  const bool shouldLog =
      lastMeasurementValid ||
      lastInvalidReason != reason ||
      (now - lastValidityLogMs) >= LASER_INVALID_LOG_INTERVAL_MS;

  if (shouldLog) {
    LaserDiagnostics::logDistanceInvalid(
        rawRegister,
        signedRaw,
        scaledDistance,
        sentinel,
        reason);
    lastValidityLogMs = now;
  }

  lastMeasurementValid = false;
  currentSampleValid = false;
  lastInvalidReason = reason;
}

void LaserModule::pushStableSample(float distance, float weight) {
  stabilityRuntime.pushSample(distance, weight);
}

bool LaserModule::updatePresenceState(float weight) {
  const LaserPresenceThresholdConfig& presence = phase2Thresholds.presence;

  PresenceCounterInput input{};
  input.weightKg = weight;
  input.currentUserPresent = stabilityRuntime.stableContract.userPresent;
  input.currentEnterConfirmCount = stabilityRuntime.presenceEnterConfirmCount;
  input.currentExitConfirmCount = stabilityRuntime.presenceExitConfirmCount;
  const PresenceCounterResult result =
      PresenceContractEvaluator::evaluateWithCounters(presence, input);

  stabilityRuntime.presenceEnterConfirmCount = result.nextEnterConfirmCount;
  stabilityRuntime.presenceExitConfirmCount = result.nextExitConfirmCount;
  stabilityRuntime.stableContract.userPresent = result.decision.nextUserPresent;
  if (result.decision.changed && stabilityRuntime.stableContract.userPresent) {
    stabilityRuntime.invalidPresenceSamples = 0;
  }
  return result.decision.changed;
}

void LaserModule::noteInvalidPresenceSample(uint32_t now, const char* reason) {
  const LaserPresenceThresholdConfig& presence = phase2Thresholds.presence;
  if (presence.invalidExitSamples == 0) {
    return;
  }

  if (stabilityRuntime.invalidPresenceSamples < 0xFF) {
    stabilityRuntime.invalidPresenceSamples++;
  }

  const TopState currentTopState = statePort ? statePort->state() : TopState::IDLE;
  if (currentTopState == TopState::RUNNING) {
    return;
  }

  if (!stabilityRuntime.stableContract.userPresent || stabilityRuntime.invalidPresenceSamples < presence.invalidExitSamples) {
    return;
  }

  stabilityRuntime.stableContract.userPresent = false;
  stabilityRuntime.presenceEnterConfirmCount = 0;
  stabilityRuntime.presenceExitConfirmCount = 0;
  SW_VERBOSE_SERIAL_PRINTF(
      "[PRESENCE] exit reason=%s invalid_samples=%u now_ms=%lu\n",
      reason ? reason : "measurement_invalid",
      static_cast<unsigned>(stabilityRuntime.invalidPresenceSamples),
      static_cast<unsigned long>(now));
}

void LaserModule::syncStableLiveContract(uint32_t now) {
  stabilityRuntime.stableContract.stableCandidate = (stabilityRuntime.stableState == StableState::STABLE_CANDIDATE);
  stabilityRuntime.stableContract.stableReadyLive = (stabilityRuntime.stableState == StableState::STABLE_LATCHED);

  if (stabilityRuntime.stableContract.stableReadyLive) {
    stabilityRuntime.stableContract.stableReadyWeightKg = stabilityRuntime.stableBaselineWeight;
    stabilityRuntime.stableContract.stableReadyDistance = stabilityRuntime.stableBaselineDistance;
    stabilityRuntime.stableContract.stableReadyAtMs = stabilityRuntime.stableLatchedAtMs ? stabilityRuntime.stableLatchedAtMs : now;
  } else {
    stabilityRuntime.stableContract.stableReadyWeightKg = 0.0f;
    stabilityRuntime.stableContract.stableReadyDistance = 0.0f;
    stabilityRuntime.stableContract.stableReadyAtMs = 0;
  }
}

void LaserModule::latchBaselineReadyFromStable(
    uint32_t now,
    const char* source,
    float distance,
    float weight) {
  stabilityRuntime.stableContract.baselineReadyLatched = true;
  stabilityRuntime.stableContract.baselineReadyWeightKg = weight;
  stabilityRuntime.stableContract.baselineReadyDistance = distance;
  stabilityRuntime.stableContract.baselineReadyAtMs = now;
  logBaselineContractLatch(now, source, distance, weight);
}

void LaserModule::syncStartReadyContract(
    uint32_t now,
    TopState currentTopState,
    const RhythmStateUpdateResult& result) {
  (void)result;

  // baselineReadyLatched is the durable owner-side evidence that a valid
  // pre-start baseline has been established for the current occupied cycle.
  // start_ready stays separate from baseline_ready because it still requires
  // user presence and measurement health, but it no longer collapses back to a
  // short idle live-stable window once that baseline has been accepted.
  StartGateContractInput input{};
  // A single frame after a gap cannot reuse a previously latched baseline
  // to reopen the start gate before the measurement-health confirmation has
  // seen consecutive fresh samples again.
  input.measurementValid = lastMeasurementValid && laserAvailable();
  input.userPresent = stabilityRuntime.stableContract.userPresent;
  input.baselineReadyLatched = stabilityRuntime.stableContract.baselineReadyLatched;
  input.stableReadyLive = stabilityRuntime.stableContract.stableReadyLive;
  input.useDistance = configurationRuntime.deviceConfig.laserInstalled &&
      (measurementRuntime.reader().backend() == LaserMeasurementBackend::CYD3S1612_IIC ||
       measurementRuntime.reader().backend() == LaserMeasurementBackend::LASER_485);
  input.baselineReadyWeightKg = stabilityRuntime.stableContract.baselineReadyWeightKg;
  input.baselineReadyDistance = stabilityRuntime.stableContract.baselineReadyDistance;
  input.topState = currentTopState;
  StartGateContractResult evaluation =
      StartGateContractEvaluator::evaluate(phase2Thresholds.startGate, input);

  // No CYD protected-running algorithm has passed real-device acceptance.
  // The healthy, both-switches-off path is owned separately by the FSM; raw
  // readiness must never derive from these provisional distance thresholds.
  if (configurationRuntime.deviceConfig.sensorProfile == SensorProfileId::CYD3S1612_IIC) {
    evaluation.startReady = false;
    evaluation.startReadyWeightKg = 0.0f;
    evaluation.reason = "cyd_protected_policy_unvalidated";
  }
  stabilityRuntime.stableContract.startReady = evaluation.startReady;
  stabilityRuntime.stableContract.startReadyWeightKg = evaluation.startReadyWeightKg;
  stabilityRuntime.stableContract.startReadyBridge = evaluation.reason;
  observeStartGateDiagnostics(now, input, evaluation);
}

void LaserModule::resetStartGateDiagnosticsWindow(uint32_t now) {
  startGateDiagWindowStartedAtMs = now;
  startGateDiagEvaluations = 0;
  startGateDiagReady = 0;
  startGateDiagMeasurementInvalid = 0;
  startGateDiagUserNotPresent = 0;
  startGateDiagBaselineNotReady = 0;
  startGateDiagLiveStableNotReady = 0;
  startGateDiagRunningHold = 0;
  startGateDiagIdleReady = 0;
}

void LaserModule::observeStartGateDiagnostics(
    uint32_t now,
    const StartGateContractInput& input,
    const StartGateContractResult& evaluation) {
  if (!START_GATE_DIAG_ENABLED) {
    return;
  }

  if (startGateDiagWindowStartedAtMs == 0) {
    resetStartGateDiagnosticsWindow(now);
  }

  ++startGateDiagEvaluations;
  if (evaluation.startReady) {
    ++startGateDiagReady;
  }

  const char* reason = evaluation.reason ? evaluation.reason : "unknown";
  if (strcmp(reason, "measurement_invalid") == 0) {
    ++startGateDiagMeasurementInvalid;
  } else if (strcmp(reason, "user_not_present") == 0) {
    ++startGateDiagUserNotPresent;
  } else if (strcmp(reason, "baseline_not_ready") == 0) {
    ++startGateDiagBaselineNotReady;
  } else if (strcmp(reason, "live_stable_not_ready") == 0) {
    ++startGateDiagLiveStableNotReady;
  } else if (strcmp(reason, "running_contract_hold") == 0) {
    ++startGateDiagRunningHold;
  } else if (strcmp(reason, "idle_contract_ready") == 0) {
    ++startGateDiagIdleReady;
  }

  if (startGateDiagLastLogMs == 0 ||
      now - startGateDiagLastLogMs >= START_GATE_DIAG_LOG_INTERVAL_MS) {
    logStartGateDiagnostics(now, "periodic", input, evaluation);
    startGateDiagLastLogMs = now;
    resetStartGateDiagnosticsWindow(now);
  }
}

void LaserModule::logStartGateDiagnostics(
    uint32_t now,
    const char* trigger,
    const StartGateContractInput& input,
    const StartGateContractResult& evaluation) {
  const uint32_t windowMs =
      startGateDiagWindowStartedAtMs == 0 ? 0 : (now - startGateDiagWindowStartedAtMs);
  SW_VERBOSE_SERIAL_PRINTF(
      "[START_GATE_DIAG] trigger=%s window_ms=%lu evals=%lu ready=%lu "
      "reason=%s start_ready=%d start_weight=%.2f "
      "measurement_valid=%d user_present=%d baseline_latched=%d stable_live=%d "
      "baseline_weight=%.2f top_state=%s "
      "measurement_invalid=%lu user_not_present=%lu baseline_not_ready=%lu "
      "live_stable_not_ready=%lu running_hold=%lu idle_ready=%lu\n",
      trigger ? trigger : "unknown",
      static_cast<unsigned long>(windowMs),
      static_cast<unsigned long>(startGateDiagEvaluations),
      static_cast<unsigned long>(startGateDiagReady),
      evaluation.reason ? evaluation.reason : "unknown",
      evaluation.startReady ? 1 : 0,
      evaluation.startReadyWeightKg,
      input.measurementValid ? 1 : 0,
      input.userPresent ? 1 : 0,
      input.baselineReadyLatched ? 1 : 0,
      input.stableReadyLive ? 1 : 0,
      input.baselineReadyWeightKg,
      topStateName(input.topState),
      static_cast<unsigned long>(startGateDiagMeasurementInvalid),
      static_cast<unsigned long>(startGateDiagUserNotPresent),
      static_cast<unsigned long>(startGateDiagBaselineNotReady),
      static_cast<unsigned long>(startGateDiagLiveStableNotReady),
      static_cast<unsigned long>(startGateDiagRunningHold),
      static_cast<unsigned long>(startGateDiagIdleReady));
}

void LaserModule::syncStableContractBridge(
    uint32_t now,
    const RhythmStateUpdateResult& result) {
  syncStableLiveContract(now);
  if (!stabilityRuntime.stableContract.baselineReadyLatched && result.evidence.baselineReady) {
    latchBaselineReadyFromStable(
        result.evidence.baselineCapturedAtMs ? result.evidence.baselineCapturedAtMs : now,
        "rhythm_bridge",
        result.evidence.baselineDistance,
        result.evidence.baselineWeightKg);
  } else if (stabilityRuntime.stableContract.baselineReadyLatched &&
             result.evidence.baselineReady &&
             stabilityRuntime.stableContract.baselineReadyWeightKg <= 0.0f) {
    stabilityRuntime.stableContract.baselineReadyWeightKg = result.evidence.baselineWeightKg;
    stabilityRuntime.stableContract.baselineReadyDistance = result.evidence.baselineDistance;
  }
  syncStartReadyContract(now, statePort ? statePort->state() : TopState::IDLE, result);
}

void LaserModule::clearStableContractBridge(const char* reason) {
  const StableContractState before = stabilityRuntime.stableContract;
  stabilityRuntime.stableContract.stableCandidate = false;
  stabilityRuntime.stableContract.stableReadyLive = false;
  stabilityRuntime.stableContract.baselineReadyLatched = false;
  stabilityRuntime.stableContract.startReady = false;
  stabilityRuntime.stableContract.stableReadyWeightKg = 0.0f;
  stabilityRuntime.stableContract.stableReadyDistance = 0.0f;
  stabilityRuntime.stableContract.baselineReadyWeightKg = 0.0f;
  stabilityRuntime.stableContract.baselineReadyDistance = 0.0f;
  stabilityRuntime.stableContract.startReadyWeightKg = 0.0f;
  stabilityRuntime.stableContract.stableReadyAtMs = 0;
  stabilityRuntime.stableContract.baselineReadyAtMs = 0;
  stabilityRuntime.stableContract.startReadyBridge = "not_ready";
  logBaselineContractClear(millis(), reason, before);
}

BaselineContractStateView LaserModule::captureBaselineContractView(
    const StableContractState& state) const {
  BaselineContractStateView view{};
  view.userPresent = state.userPresent;
  view.stableCandidate = state.stableCandidate;
  view.stableReadyLive = state.stableReadyLive;
  view.baselineReadyLatched = state.baselineReadyLatched;
  view.startReady = state.startReady;
  view.baselineReadyWeightKg = state.baselineReadyWeightKg;
  view.startReadyWeightKg = state.startReadyWeightKg;
  view.startReadyBridge = state.startReadyBridge ? state.startReadyBridge : "unknown";
  return view;
}

void LaserModule::logBaselineContractLatch(
    uint32_t now,
    const char* source,
    float distance,
    float weight) const {
  decisionRuntime.baselineContractDiagnostics.logLatch(
      now,
      source,
      distance,
      weight,
      captureBaselineContractView(stabilityRuntime.stableContract));
}

void LaserModule::logBaselineContractClear(
    uint32_t now,
    const char* reason,
    const StableContractState& before) const {
  decisionRuntime.baselineContractDiagnostics.logClear(
      now,
      reason,
      captureBaselineContractView(before));
}

void LaserModule::logStartReadyWriteback(
    uint32_t now,
    const char* source,
    TopState topState,
    bool ready,
    float stableWeightKg,
    const char* reason) {
  BaselineContractWritebackInput input{};
  input.now = now;
  input.source = source ? source : "unknown";
  input.topState = topState;
  input.startReady = ready;
  input.startReadyWeightKg = ready ? stableWeightKg : 0.0f;
  input.reason = reason ? reason : "unknown";
  input.state = captureBaselineContractView(stabilityRuntime.stableContract);
  decisionRuntime.baselineContractDiagnostics.logStartReadyWriteback(input);
}

void LaserModule::resetStableTracking(const char* reason, bool logIfActive) {
  const bool exitedStableStage = stabilityRuntime.stableState != StableState::UNSTABLE;
  if (logIfActive && stabilityRuntime.stableState != StableState::UNSTABLE) {
    SW_VERBOSE_SERIAL_PRINTF("[STABLE] CLEAR reason=%s\n", reason ? reason : "unspecified");
    HumanReadableLog::baseline("稳定测量已清除，等待重新建立");
  }

  stabilityRuntime.resetTracking();
  syncStableLiveContract(millis());

  if (exitedStableStage) {
    logLatestMeasurementPlaneSummary("stable_exit");
  }
}

void LaserModule::beginStableCandidate(float distance, float weight) {
  if (stabilityRuntime.stableState != StableState::STABLE_CANDIDATE) {
    // 当前约 3 秒体感优化优先落在 stable build，而不是 baseline_ready/start_ready 后半段。
    // 这里记录 build 入口，便于现场直接看出候选开始到 latch 的真实耗时。
    SW_VERBOSE_SERIAL_PRINTF(
        "[STABLE] CANDIDATE state_eval_interval_ms=%lu early_samples=%u legacy_window=%d\n",
        static_cast<unsigned long>(phase2Thresholds.stable.evalIntervalStableBuildMs),
        static_cast<unsigned int>(phase2Thresholds.stable.earlyAcceptSamples),
        phase2Thresholds.stable.enterWindowSamples);
    HumanReadableLog::baseline("开始判断重量是否稳定");
    stabilityRuntime.beginCandidate(millis());
    logLatestMeasurementPlaneSummary("stable_enter");
  }

  stabilityRuntime.invalidStableSamples = 0;
  pushStableSample(distance, weight);
  syncStableLiveContract(millis());
}

bool LaserModule::shouldClearLatchedStable(float distance, float weight, const char*& reason) const {
  if (weight < phase2Thresholds.stable.exitLeaveThresholdKg) {
    reason = "leave_threshold";
    return true;
  }

  if (fabsf(weight - stabilityRuntime.stableBaselineWeight) >= phase2Thresholds.stable.exitWeightDeltaKg) {
    reason = "weight_delta";
    return true;
  }

  if (fabsf(distance - stabilityRuntime.stableBaselineDistance) >= phase2Thresholds.stable.exitDistanceDelta) {
    reason = "distance_delta";
    return true;
  }

  reason = nullptr;
  return false;
}

bool LaserModule::shouldUseFastStableBuildReadInterval() const {
  const TopState currentTopState = statePort ? statePort->state() : TopState::IDLE;
  const bool baselineReady = stabilityRuntime.stableContract.baselineReadyLatched;
  return currentTopState != TopState::RUNNING &&
      (stabilityRuntime.stableState != StableState::STABLE_LATCHED || !baselineReady);
}

void LaserModule::latchStable(uint32_t now, const char* mode, float stddev) {
  const int sampleCount = min<int>(stabilityRuntime.bufCount, phase2Thresholds.stable.enterWindowSamples);
  const int trimCount = min<int>(phase2Thresholds.stable.trimmedMeanDropSamples, sampleCount / 2);
  float finalWeight = LaserStableWindow::computeTrimmedMean(
      stabilityRuntime.weightBuffer,
      stabilityRuntime.bufHead,
      stabilityRuntime.bufCount,
      WINDOW_N,
      sampleCount,
      trimCount);
  float finalDistance = LaserStableWindow::computeTrimmedMean(
      stabilityRuntime.distanceBuffer,
      stabilityRuntime.bufHead,
      stabilityRuntime.bufCount,
      WINDOW_N,
      sampleCount,
      trimCount);
  if (!isfinite(finalWeight)) {
    finalWeight = getMean(stabilityRuntime.weightBuffer);
  }
  if (!isfinite(finalDistance)) {
    finalDistance = getMean(stabilityRuntime.distanceBuffer);
  }
  const uint32_t buildLatencyMs =
      stabilityRuntime.stableCandidateStartedAtMs > 0 && now >= stabilityRuntime.stableCandidateStartedAtMs
          ? (now - stabilityRuntime.stableCandidateStartedAtMs)
          : 0;

  stabilityRuntime.stableState = StableState::STABLE_LATCHED;
  stabilityRuntime.stableBaselineWeight = finalWeight;
  stabilityRuntime.stableBaselineDistance = finalDistance;
  stabilityRuntime.stableBaselineDistanceMm = finalDistance * LASER_DISTANCE_RUNTIME_DIVISOR;
  stabilityRuntime.stableLatchedAtMs = now;
  stabilityRuntime.invalidStableSamples = 0;
  stabilityRuntime.stableConfirmCount = 0;
  stabilityRuntime.stableEarlyCheckpointLogged = false;
  stabilityRuntime.stableExitConfirmCount = 0;
  stabilityRuntime.stableExitPendingReason = nullptr;
  syncStableLiveContract(now);

  SW_VERBOSE_SERIAL_PRINTF(
      "[STABLE] LATCH mode=%s samples=%d std=%.3f weight=%.2f dist=%.2f build_ms=%lu\n",
      mode ? mode : "unknown",
      stabilityRuntime.bufCount,
      stddev,
      finalWeight,
      finalDistance,
      static_cast<unsigned long>(buildLatencyMs));
  HumanReadableLog::baselineEstablished(finalWeight, finalDistance);
  logLatestMeasurementPlaneSummary("stable_latched");
  const TopState currentTopState = statePort ? statePort->state() : TopState::IDLE;
  const bool shouldCapturePrimaryBaseline =
      currentTopState != TopState::RUNNING &&
      !stabilityRuntime.stableContract.baselineReadyLatched;

  if (!shouldCapturePrimaryBaseline) {
    return;
  }

  SW_VERBOSE_SERIAL_PRINTF("[STABLE] EMIT weight=%.2f\n", finalWeight);

  Event e{};
  e.type = EventType::STABLE_WEIGHT;
  e.v1 = finalWeight;
  e.ts_ms = now;
  if (bus) bus->publish(e);

  // stable_weight：稳定体重。
  // 只在未律动且稳定站立时锁定一次，直到确认离台后才允许清空。
  latchBaselineReadyFromStable(now, "stable_primary", finalDistance, finalWeight);
  decisionRuntime.rhythmStateJudge.refreshBaselineFromStable(finalDistance, finalWeight, now);
  emitBaselineReadyLog(now);
}

void LaserModule::emitBaselineReadyLog(uint32_t now) const {
  const RhythmStateEvidence& evidence = decisionRuntime.rhythmStateJudge.lastResult().evidence;
  SW_VERBOSE_SERIAL_PRINTF(
      "%s [BASELINE_READY] stable_weight_kg=%.2f stable_distance=%.2f captured_ms=%lu\n",
      LogMarker::kBaselineReady,
      evidence.baselineWeightKg,
      evidence.baselineDistance,
      static_cast<unsigned long>(evidence.baselineCapturedAtMs ? evidence.baselineCapturedAtMs : now));
  HumanReadableLog::baselineReady(evidence.baselineWeightKg, evidence.baselineDistance);
}

void LaserModule::publishBaselineMainVerification(
    uint32_t now,
    const RhythmStateUpdateResult& result) const {
  if (!bus) return;

  Event e{};
  e.type = EventType::BASELINE_MAIN;
  e.ts_ms = now;
  e.startReady = stabilityRuntime.stableContract.startReady;
  e.baselineReady = result.evidence.baselineReady;
  e.stableWeightKg = result.evidence.baselineWeightKg;
  e.mainMa12WeightKg = result.evidence.ma12WeightKg;
  e.deviationKg = result.evidence.deviationKg;
  e.ratio = result.evidence.ratio;
  e.abnormalDurationMs = result.evidence.abnormalDurationMs;
  e.dangerDurationMs = result.evidence.dangerDurationMs;
  strlcpy(e.mainState, rhythmStateName(result.status), sizeof(e.mainState));
  strlcpy(
      e.stopReasonText,
      result.stopReason ? result.stopReason : "NONE",
      sizeof(e.stopReasonText));
  strlcpy(
      e.stopSourceText,
      result.shouldStopByDanger ? verificationStopSourceName(VerificationStopSource::BASELINE_MAIN_LOGIC) : "NONE",
      sizeof(e.stopSourceText));
  bus->publish(e);
}

void LaserModule::startRunSummary(uint32_t now, const RhythmStateUpdateResult& rhythmResult) {
  RunSummaryStartSnapshot snapshot{};
  snapshot.now = now;
  snapshot.baselineReady = rhythmResult.evidence.baselineReady;
  snapshot.baselineWeightKg =
      rhythmResult.evidence.baselineReady ? rhythmResult.evidence.baselineWeightKg : stabilityRuntime.stableBaselineWeight;
  snapshot.baselineDistance =
      rhythmResult.evidence.baselineReady ? rhythmResult.evidence.baselineDistance : stabilityRuntime.stableBaselineDistance;
  snapshot.fallStopEnabled = statePort ? statePort->fallStopEnabled() : FALL_STOP_ENABLED_DEFAULT;
  if (waveObservation) {
    waveObservation->getSummaryParams(
        snapshot.freqHz, snapshot.intensity, snapshot.intensityNormalized);
  }
  decisionRuntime.runSummaryCollector.start(snapshot, rhythmResult);
}

void LaserModule::accumulateRunSummary(uint32_t now,
                                       float distance,
                                       float weight,
                                       const RhythmStateUpdateResult& rhythmResult) {
  decisionRuntime.runSummaryCollector.accumulate(now, distance, weight, rhythmResult);
}

void LaserModule::finishRunSummary(uint32_t now,
                                   FaultCode stopReason,
                                   const RhythmStateUpdateResult& rhythmResult) {
  const bool abnormalStop = (stopReason != FaultCode::NONE);
  RunSummaryStopSnapshot snapshot{};
  snapshot.now = now;
  snapshot.stopReason = stopReason;
  snapshot.stopEffect = statePort ? statePort->lastStopSafetyEffect() : SafetySignalKind::NONE;
  snapshot.stopReasonText = statePort ? statePort->lastStopReasonText() : (abnormalStop ? faultCodeName(stopReason) : "NONE");
  snapshot.stopSourceText = statePort ? statePort->lastStopSourceText() : "NONE";
  snapshot.fallStopEnabled = statePort ? statePort->fallStopEnabled() : FALL_STOP_ENABLED_DEFAULT;
  decisionRuntime.runSummaryCollector.finish(snapshot, rhythmResult);
}

void LaserModule::handleRunSummaryState(TopState currentTopState,
                                        uint32_t now,
                                        float distance,
                                        float weight,
                                        const RhythmStateUpdateResult& rhythmResult) {
  const TopState previousTopState = lastObservedTopState;

  if (previousTopState != currentTopState) {
    if (previousTopState == TopState::RUNNING && currentTopState != TopState::RUNNING) {
      finishRunSummary(now, statePort ? statePort->activeFault() : FaultCode::NONE, rhythmResult);
    }

    if (currentTopState == TopState::RUNNING) {
      startRunSummary(now, rhythmResult);
    }

    lastObservedTopState = currentTopState;
  }

  if (currentTopState == TopState::RUNNING) {
    if (!decisionRuntime.runSummaryCollector.active()) {
      startRunSummary(now, rhythmResult);
    }
    accumulateRunSummary(now, distance, weight, rhythmResult);
  }
}

void LaserModule::handleInvalidMeasurement(const char* reason) {
  decisionRuntime.rhythmStateJudge.noteInvalidMeasurement();
  resetStableSignalFilter();
  noteInvalidPresenceSample(millis(), reason);
  const TopState currentTopState = statePort ? statePort->state() : TopState::IDLE;

  if (currentTopState != TopState::RUNNING) {
    stabilityRuntime.stableContract.startReady = false;
    stabilityRuntime.stableContract.startReadyWeightKg = 0.0f;
    stabilityRuntime.stableContract.startReadyBridge = "measurement_invalid";
    if (statePort) {
      writeStartReadiness(
          millis(),
          "measurement_invalid",
          currentTopState,
          false,
          0.0f,
          stabilityRuntime.stableContract.startReadyBridge);
    }
  }

  if (stabilityRuntime.stableState == StableState::STABLE_CANDIDATE) {
    resetStableTracking(reason, true);
  } else if (stabilityRuntime.stableState == StableState::STABLE_LATCHED) {
    if (stabilityRuntime.invalidStableSamples < 0xFF) stabilityRuntime.invalidStableSamples++;
    if (stabilityRuntime.invalidStableSamples >= phase2Thresholds.stable.invalidGraceSamples) {
      resetStableTracking(reason, true);
    }
  }

  if (!stabilityRuntime.stableContract.userPresent && currentTopState != TopState::RUNNING) {
    if (!stabilityRuntime.stableContract.baselineReadyLatched) {
      releaseOccupiedCycle(reason, millis());
    }
    if (statePort) {
      syncedStatePort()->setRuntimeReady(false);
      writeStartReadiness(
          millis(),
          "user_not_present_invalid",
          currentTopState,
          false,
          0.0f,
          "user_not_present");
    }
  }
}

void LaserModule::updateStableState(float distance, float weight, uint32_t now) {
  const TopState currentTopState = statePort ? statePort->state() : TopState::IDLE;
  stabilityRuntime.invalidStableSamples = 0;

  if (currentTopState == TopState::RUNNING && stabilityRuntime.stableState == StableState::STABLE_CANDIDATE) {
    resetStableTracking("running_started", true);
    return;
  }

  if (stabilityRuntime.stableState == StableState::STABLE_LATCHED) {
    const char* clearReason = nullptr;
    if (shouldClearLatchedStable(distance, weight, clearReason)) {
      if (stabilityRuntime.stableExitPendingReason == clearReason) {
        if (stabilityRuntime.stableExitConfirmCount < 0xFF) {
          stabilityRuntime.stableExitConfirmCount++;
        }
      } else {
        stabilityRuntime.stableExitPendingReason = clearReason;
        stabilityRuntime.stableExitConfirmCount = 1;
      }

      if (stabilityRuntime.stableExitConfirmCount >= phase2Thresholds.stable.exitConfirmSamples) {
        resetStableTracking(clearReason, true);
      }
      if (currentTopState != TopState::RUNNING &&
          stabilityRuntime.stableContract.userPresent &&
          weight > phase2Thresholds.presence.enterThresholdKg) {
        beginStableCandidate(distance, weight);
      }
    } else {
      stabilityRuntime.stableExitConfirmCount = 0;
      stabilityRuntime.stableExitPendingReason = nullptr;
    }
    return;
  }

  if (currentTopState == TopState::RUNNING || !stabilityRuntime.stableContract.userPresent) {
    if (stabilityRuntime.stableState == StableState::STABLE_CANDIDATE) {
      resetStableTracking(
          currentTopState == TopState::RUNNING ? "running_started" : "user_not_present",
          true);
    }
    return;
  }

  if (weight <= phase2Thresholds.presence.enterThresholdKg) {
    if (stabilityRuntime.stableState == StableState::STABLE_CANDIDATE) {
      resetStableTracking("below_entry_threshold", true);
    }
    return;
  }

  beginStableCandidate(distance, weight);
  const LaserStableWindowMetrics metrics = LaserStableWindow::computeMetrics(
      stabilityRuntime.weightBuffer,
      stabilityRuntime.bufHead,
      stabilityRuntime.bufCount,
      WINDOW_N,
      phase2Thresholds.stable.enterWindowSamples);
  if (!metrics.valid) {
    return;
  }

  BaselineEvidenceInput baselineInput{};
  baselineInput.metrics.valid = metrics.valid;
  baselineInput.metrics.stddev = metrics.stddev;
  baselineInput.metrics.range = metrics.range;
  baselineInput.metrics.drift = metrics.drift;
  baselineInput.currentStableConfirmCount = stabilityRuntime.stableConfirmCount;
  const BaselineEvidenceResult baselineResult =
      BaselineEvidenceEvaluator::evaluate(phase2Thresholds.stable, baselineInput);
  if (!baselineResult.stableEligible) {
    stabilityRuntime.stableConfirmCount = baselineResult.nextStableConfirmCount;
    if (!stabilityRuntime.stableEarlyCheckpointLogged) {
      stabilityRuntime.stableEarlyCheckpointLogged = true;
      SW_VERBOSE_SERIAL_PRINTF(
          "[STABLE] HOLD mode=combined_window samples=%d std=%.3f range=%.3f drift=%.3f std_ok=%d range_ok=%d drift_ok=%d\n",
          stabilityRuntime.bufCount,
          metrics.stddev,
          metrics.range,
          metrics.drift,
          baselineResult.stddevOk ? 1 : 0,
          baselineResult.rangeOk ? 1 : 0,
          baselineResult.driftOk ? 1 : 0);
    }
    return;
  }

  stabilityRuntime.stableEarlyCheckpointLogged = false;
  stabilityRuntime.stableConfirmCount = baselineResult.nextStableConfirmCount;
  if (!baselineResult.baselineEligible) {
    return;
  }

  latchStable(now, "combined_window", metrics.stddev);
}

void LaserModule::logRhythmStateUpdate(const RhythmStateUpdateResult& result) const {
  if (result.formalEventCandidate) {
    SW_VERBOSE_SERIAL_PRINTF(
        "%s [EVENT_AUX] formal_event_candidate=1 action_owner=baseline_main stable_weight_kg=%.2f ma12_weight_kg=%.2f deviation_kg=%.2f ratio=%.4f\n",
        LogMarker::kResearch,
        result.evidence.baselineWeightKg,
        result.evidence.ma12WeightKg,
        result.evidence.deviationKg,
        result.evidence.ratio);
  }

  if (result.advisory.shouldLog) {
    SW_VERBOSE_SERIAL_PRINTF(
        "%s [RISK_ADVISORY] advisory_state=%s advisory_type=%s advisory_level=%s advisory_reason=%s "
        "stable_weight_kg=%.2f ma12_weight_kg=%.2f deviation_kg=%.2f ratio=%.4f peak_ratio=%.4f "
        "abnormal_duration_ms=%lu danger_duration_ms=%lu event_aux_seen=%d final_stop=0 action=advisory_only\n",
        LogMarker::kSafety,
        result.advisory.active ? "ACTIVE" : "NONE",
        riskAdvisoryTypeName(result.advisory.type),
        riskAdvisoryLevelName(result.advisory.level),
        result.advisory.reason ? result.advisory.reason : "none",
        result.evidence.baselineWeightKg,
        result.evidence.ma12WeightKg,
        result.evidence.deviationKg,
        result.evidence.ratio,
        result.advisory.peakRatio,
        static_cast<unsigned long>(result.advisory.abnormalDurationMs),
        static_cast<unsigned long>(result.advisory.dangerDurationMs),
        result.advisory.eventAuxSeen ? 1 : 0);
  }

  if (!result.logShouldEmit) return;

  const char* previousStatusName =
      result.hasPreviousLoggedStatus ? rhythmStateName(result.previousLoggedStatus) : "UNSET";
  const char* nextStatusName = rhythmStateName(result.status);

  SW_VERBOSE_SERIAL_PRINTF(
      "%s [BASELINE_MAIN_STATE] prev=%s next=%s cause=%s reason=%s stable_weight_kg=%.2f ma12_weight_kg=%.2f "
      "deviation_kg=%.2f ratio=%.4f abnormal_duration_ms=%lu danger_duration_ms=%lu user_present=%d\n",
      LogMarker::kResearch,
      previousStatusName,
      nextStatusName,
      result.logCause ? result.logCause : "transition",
      result.reason ? result.reason : "n/a",
      result.evidence.baselineWeightKg,
      result.evidence.ma12WeightKg,
      result.evidence.deviationKg,
      result.evidence.ratio,
      static_cast<unsigned long>(result.evidence.abnormalDurationMs),
      static_cast<unsigned long>(result.evidence.dangerDurationMs),
      stabilityRuntime.stableContract.userPresent ? 1 : 0);

  if (!result.shouldStopByDanger) {
    return;
  }

  const char* stopSource =
      result.evidence.directDangerBandTriggered
          ? "ratio_above_danger_band"
          : "abnormal_exceeded_recovery_and_danger_hold";
  SW_VERBOSE_SERIAL_PRINTF(
      "%s [AUTO_STOP_BY_DANGER] stop_reason=%s stop_source=%s stop_detail=%s stable_weight_kg=%.2f ma12_weight_kg=%.2f "
      "deviation_kg=%.2f ratio=%.4f abnormal_duration_ms=%lu danger_duration_ms=%lu fall_stop_enabled=%d\n",
      LogMarker::kSafety,
      result.stopReason ? result.stopReason : "danger_stop",
      verificationStopSourceName(VerificationStopSource::BASELINE_MAIN_LOGIC),
      stopSource,
      result.evidence.baselineWeightKg,
      result.evidence.ma12WeightKg,
      result.evidence.deviationKg,
      result.evidence.ratio,
      static_cast<unsigned long>(result.evidence.abnormalDurationMs),
      static_cast<unsigned long>(result.evidence.dangerDurationMs),
      statePort && statePort->fallStopEnabled() ? 1 : 0);
}

void LaserModule::logFallStopSuppressed(
    const RhythmStateUpdateResult& rhythmResult,
    const FallStopActionDecision& actionDecision) const {
  const char* stopSource =
      rhythmResult.evidence.directDangerBandTriggered
          ? "ratio_above_danger_band"
          : "abnormal_exceeded_recovery_and_danger_hold";
  SW_VERBOSE_SERIAL_PRINTF(
      "%s [AUTO_STOP_SUPPRESSED] stop_reason=%s stop_source=%s stop_detail=%s stable_weight_kg=%.2f ma12_weight_kg=%.2f "
      "deviation_kg=%.2f ratio=%.4f abnormal_duration_ms=%lu danger_duration_ms=%lu "
      "fall_stop_enabled=%d should_execute_stop=%d stop_suppressed_by_switch=%d detail=%s\n",
      LogMarker::kSafety,
      rhythmResult.stopReason ? rhythmResult.stopReason : "danger_stop",
      verificationStopSourceName(VerificationStopSource::BASELINE_MAIN_LOGIC),
      stopSource,
      rhythmResult.evidence.baselineWeightKg,
      rhythmResult.evidence.ma12WeightKg,
      rhythmResult.evidence.deviationKg,
      rhythmResult.evidence.ratio,
      static_cast<unsigned long>(rhythmResult.evidence.abnormalDurationMs),
      static_cast<unsigned long>(rhythmResult.evidence.dangerDurationMs),
      actionDecision.fallStopEnabled ? 1 : 0,
      actionDecision.shouldExecuteStop ? 1 : 0,
      actionDecision.stopSuppressedBySwitch ? 1 : 0,
      actionDecision.detail ? actionDecision.detail : "n/a");
}

void LaserModule::handleFallStopCandidate(const RhythmStateUpdateResult& rhythmResult) {
  if (!rhythmResult.shouldStopByDanger || !statePort) return;

  FallStopActionDecision actionDecision = syncedStatePort()->decideFallSuspectedAction();
  actionDecision.verificationStopSource = VerificationStopSource::BASELINE_MAIN_LOGIC;
  if (actionDecision.stopSuppressedBySwitch) {
    logFallStopSuppressed(rhythmResult, actionDecision);
  }
  syncedStatePort()->applyFallSuspectedAction(actionDecision);
}

void LaserModule::taskLoop() {
  LoopState loop{};
  loop.readerEpoch = measurementRuntime.reader().readerEpoch();

  while (true) {
    vTaskDelay(pdMS_TO_TICKS(loopDelayMs(loop)));
    // The config transaction takes this lock before stopping the old reader.
    // Never hold it across vTaskDelay; a completed old read and all resulting
    // state/stream work finish before the profile SET may be ACKed.
    ScopedSemaphore iterationLock(configurationRuntime.profileTransitionMutex);
    if (!iterationLock.held()) continue;
    // Every exit from this iteration publishes the facts while the iteration
    // still holds the configuration lock.
    const FactsPublishOnExit publishFactsOnExit(*this);
    runLoopIteration(loop);
  }
}

uint32_t LaserModule::loopDelayMs(const LoopState& loop) const {
  const bool noLaserConfigured = !configurationRuntime.deviceConfig.laserInstalled;
  const TopState loopTopState = statePort ? statePort->state() : TopState::IDLE;
  const bool unavailableIdleBackoffActive =
      configurationRuntime.deviceConfig.laserInstalled &&
      loop.nextReadEligibleAtMs != 0 &&
      loopTopState != TopState::RUNNING;
  return noLaserConfigured
      ? kLaserLoopIntervalNoLaserMs
      : (unavailableIdleBackoffActive ? kLaserLoopIntervalUnavailableIdleMs : 20UL);
}

// One LaserTask iteration, run with the configuration lock held. Each step
// returns false when the iteration ends early (the old loop's `continue`).
void LaserModule::runLoopIteration(LoopState& loop) {
  const uint32_t activeReaderEpoch = measurementRuntime.reader().readerEpoch();
  if (loop.readerEpoch != activeReaderEpoch) {
    loop.readerEpoch = activeReaderEpoch;
    loop.lastReadMs = 0;
    loop.lastStateEvalMs = 0;
    loop.nextReadEligibleAtMs = 0;
  }

#if DIAG_DISABLE_LASER_SAFETY
  if (!loop.diagBannerPrinted) {
    SW_VERBOSE_SERIAL_PRINTLN("[DIAG] Laser safety triggers disabled");
    loop.diagBannerPrinted = true;
  }
#endif

  publishPendingParams();

  uint32_t now = millis();
  if (!readDue(loop, now)) return;
  loop.lastReadMs = now;

  if (!configurationRuntime.deviceConfig.laserInstalled) {
    handleNoLaserConfigured(loop, now);
    return;
  }

  if (!hasLoggedMeasurementBypassState || lastLoggedMeasurementBypassState) {
    logConfigTruth("measurement_bypass_changed");
  }

  MeasurementReadResult readResult{};
  TopState readAttemptTopState = TopState::IDLE;
  if (!readValidDistance(loop, now, readResult, readAttemptTopState)) return;
  acceptValidSample(readResult, now);

  SampleContext sample{};
  sample.now = now;
  sample.distance = readResult.scaledDistance;
  sample.readAttemptTopState = readAttemptTopState;
  if (!isfinite(sample.distance)) {
    handleNonFiniteDistance(readResult, now, readAttemptTopState);
    return;
  }

  applySampleToPresence(readResult, sample);

  const uint32_t stateEvalIntervalMs =
      shouldUseFastStableBuildReadInterval()
          ? phase2Thresholds.stable.evalIntervalStableBuildMs
          : phase2Thresholds.stable.evalIntervalDefaultMs;
  if (now - loop.lastStateEvalMs < stateEvalIntervalMs) return;
  loop.lastStateEvalMs = now;

  if (!evaluateStableAndRhythm(sample)) return;
  releaseAfterConfirmedLeave(sample);
  logDistanceChange(sample);
}

void LaserModule::publishPendingParams() {
  if (!needSendParams) return;
  // 发布参数事件（由 BLE Transport 发给 App）
  float z, k; getParams(z, k);
  Event e{}; e.type = EventType::PARAMS; e.v1 = z; e.v2 = k; e.ts_ms = millis();
  if (bus) bus->publish(e);
  needSendParams = false;
}

bool LaserModule::readDue(const LoopState& loop, uint32_t now) const {
  const uint32_t readIntervalMs =
      measurementRuntime.reader().backend() == LaserMeasurementBackend::CYD3S1612_IIC
          ? LASER_IIC_MEASUREMENT_READ_INTERVAL_MS
          : LASER_MEASUREMENT_READ_INTERVAL_MS;
  if (now - loop.lastReadMs < readIntervalMs) return false;
  if (loop.nextReadEligibleAtMs != 0 &&
      now < loop.nextReadEligibleAtMs &&
      measurementRuntime.probePolicy().state() != MeasurementProbeState::OPEN_UNAVAILABLE) {
    return false;
  }
  return true;
}

void LaserModule::handleNoLaserConfigured(LoopState& loop, uint32_t now) {
  measurementRuntime.reader().clearFailureBurst(now, true);
  measurementRuntime.probePolicy().reset();
  loop.nextReadEligibleAtMs = 0;
  lastMeasurementValid = false;
  lastInvalidReason = "LASER_NOT_INSTALLED";
  updateMeasurementHealth(now, false, false, "LASER_NOT_INSTALLED");
  resetMeasurementPlane("no_laser_config", false);
  if (!hasLoggedMeasurementBypassState || !lastLoggedMeasurementBypassState) {
    logConfigTruth("measurement_bypass_changed", "no_laser_config");
  }
}

void LaserModule::observeProbeAfterRead(
    uint32_t now,
    bool transportOk,
    const MeasurementReadResult& readResult,
    TopState readAttemptTopState) {
  const MeasurementProbeObservation probeObservation =
      measurementRuntime.probePolicy().afterRead(
          now,
          configurationRuntime.deviceConfig.laserInstalled,
          measurementRuntime.health().faultConfirmed(),
          transportOk,
          readResult.modbusResult,
          readAttemptTopState);
  LaserDiagnostics::logMeasurementProbeObservation(probeObservation, readAttemptTopState);
}

// Probe gate, sensor read and validity checks. Returns true only for a fresh,
// in-range distance from the active reader; `now` becomes the read time.
bool LaserModule::readValidDistance(
    LoopState& loop,
    uint32_t& now,
    MeasurementReadResult& readResult,
    TopState& readAttemptTopState) {
  readAttemptTopState = statePort ? statePort->state() : TopState::IDLE;
  const MeasurementProbeDecision probeDecision =
      measurementRuntime.probePolicy().beforeRead(
          now,
          configurationRuntime.deviceConfig.laserInstalled,
          measurementRuntime.health().faultConfirmed(),
          readAttemptTopState);
  LaserDiagnostics::logMeasurementProbeDecision(probeDecision, readAttemptTopState);
  if (!probeDecision.shouldRead) {
    loop.nextReadEligibleAtMs = measurementRuntime.probePolicy().nextProbeAtMs();
    return false;
  }

  const uint32_t nextReadBackoffMs =
      loop.nextReadEligibleAtMs != 0 && loop.nextReadEligibleAtMs > now
          ? (loop.nextReadEligibleAtMs - now)
          : 0;
  readResult =
      measurementRuntime.reader().read(readAttemptTopState, configurationRuntime.deviceConfig.laserInstalled, nextReadBackoffMs);
  if (readResult.readerEpoch != measurementRuntime.reader().readerEpoch() ||
      readResult.sensorProfile != configurationRuntime.deviceConfig.sensorProfile) {
    SW_VERBOSE_SERIAL_PRINTF(
        "[MEASUREMENT] discard_stale_reader_frame result_epoch=%lu active_epoch=%lu result_profile=%s active_profile=%s\n",
        static_cast<unsigned long>(readResult.readerEpoch),
        static_cast<unsigned long>(measurementRuntime.reader().readerEpoch()),
        sensorProfileName(readResult.sensorProfile),
        sensorProfileName(configurationRuntime.deviceConfig.sensorProfile));
    return false;
  }
  now = readResult.readCompletedAtMs;
  if (!readResult.transportOk) {
    handleReadTransportFailure(loop, readResult, now, readAttemptTopState);
    return false;
  }

  loop.nextReadEligibleAtMs = 0;

  if (!readResult.validDistance || !readResult.sampleFresh ||
      readResult.sampleSequence <= currentSampleSequence) {
    handleInvalidDistanceRead(readResult, now, readAttemptTopState);
    return false;
  }
  return true;
}

void LaserModule::handleReadTransportFailure(
    LoopState& loop,
    const MeasurementReadResult& readResult,
    uint32_t now,
    TopState readAttemptTopState) {
  const char* transportReason =
      readResult.invalidReason ? readResult.invalidReason : "READ_FAIL";
  noteDistanceValidity(false, 0, 0, NAN, false, transportReason, now);
  updateMeasurementHealth(now, false, false, transportReason);
  observeProbeAfterRead(now, false, readResult, readAttemptTopState);
  const bool runtimeFaultPath = measurementRuntime.health().everReady();
  const uint32_t readFailBackoffMs = runtimeFaultPath
      ? kLaserRuntimeReadFailBackoffMs
      : kLaserUnavailableIdleReadBackoffMs;
  if (measurementRuntime.probePolicy().state() == MeasurementProbeState::OPEN_UNAVAILABLE) {
    loop.nextReadEligibleAtMs = measurementRuntime.probePolicy().nextProbeAtMs();
  } else {
    loop.nextReadEligibleAtMs =
        readAttemptTopState == TopState::RUNNING || readFailBackoffMs == 0
            ? 0
            : (now + readFailBackoffMs);
  }
  resetMeasurementPlane(transportReason, false);
  handleInvalidMeasurement(transportReason);
  publishMeasurementSample(now, false, 0.0f, 0.0f, transportReason);
}

void LaserModule::handleInvalidDistanceRead(
    const MeasurementReadResult& readResult,
    uint32_t now,
    TopState readAttemptTopState) {
  const char* validityReason = readResult.invalidReason;
  if (readResult.validDistance &&
      (!readResult.sampleFresh || readResult.sampleSequence <= currentSampleSequence)) {
    validityReason = "SAMPLE_NOT_FRESH";
  }
  noteDistanceValidity(
      false,
      readResult.rawRegister,
      readResult.signedRaw,
      readResult.scaledDistance,
      readResult.sentinel,
      validityReason,
      now);
  updateMeasurementHealth(now, true, false, validityReason);
  observeProbeAfterRead(now, true, readResult, readAttemptTopState);
  resetMeasurementPlane(readResult.sentinel ? "distance_sentinel" : "distance_out_of_range", false);
  handleInvalidMeasurement(readResult.sentinel ? "distance_sentinel" : "distance_out_of_range");
  publishMeasurementSample(now, false, 0.0f, 0.0f, validityReason);
}

// Record a valid read as the current sample. A long gap since the previous
// sample first resets continuity so the new run does not inherit READY.
void LaserModule::acceptValidSample(const MeasurementReadResult& readResult, uint32_t now) {
  const uint32_t freshLimitMs =
      sampleFreshnessLimitMs(configurationRuntime.deviceConfig.sensorProfile);
  if (currentSampleValid && currentSampleAtMs != 0 &&
      freshLimitMs != 0 && now - currentSampleAtMs > freshLimitMs) {
    // A valid response after a long silent interval starts a new
    // consecutive-sample run; it must not inherit READY from the old run.
    const uint32_t gapAgeMs = now - currentSampleAtMs;
    noteDistanceValidity(
        false, readResult.rawRegister, readResult.signedRaw,
        readResult.scaledDistance, false, "SAMPLE_GAP", now);
    updateMeasurementHealth(now, false, false, "SAMPLE_GAP");
    handleInvalidMeasurement("SAMPLE_GAP");
    resetMeasurementPlane("sample_gap", false);
    SW_VERBOSE_SERIAL_PRINTF(
        "[MEASUREMENT] continuity_reset reason=SAMPLE_GAP age_ms=%lu limit_ms=%lu profile=%s\n",
        static_cast<unsigned long>(gapAgeMs),
        static_cast<unsigned long>(freshLimitMs),
        sensorProfileName(configurationRuntime.deviceConfig.sensorProfile));
  }

  noteDistanceValidity(
      true,
      readResult.rawRegister,
      readResult.signedRaw,
      readResult.scaledDistance,
      false,
      nullptr,
      now);
  currentSampleValid = true;
  currentSamplePhysicalMm = readResult.physicalDistanceMm;
  currentSampleAtMs = now;
  currentSampleSequence = readResult.sampleSequence;
  currentSampleReaderEpoch = readResult.readerEpoch;
  currentSampleProfile = readResult.sensorProfile;
  currentSampleConfigGeneration = configurationRuntime.deviceConfig.generation;
}

void LaserModule::handleNonFiniteDistance(
    const MeasurementReadResult& readResult,
    uint32_t now,
    TopState readAttemptTopState) {
  noteDistanceValidity(
      false,
      readResult.rawRegister,
      readResult.signedRaw,
      readResult.scaledDistance,
      false,
      "DISTANCE_NONFINITE",
      now);
  updateMeasurementHealth(now, true, false, "DISTANCE_NONFINITE");
  observeProbeAfterRead(now, true, readResult, readAttemptTopState);
  resetMeasurementPlane("distance_invalid", false);
  handleInvalidMeasurement("distance_invalid");
  publishMeasurementSample(now, false, 0.0f, 0.0f, "DISTANCE_NONFINITE");
}

// Weight, health, stream sample and the user on/off supervisor for one valid
// distance. Fills the weight fields of `sample`.
void LaserModule::applySampleToPresence(
    const MeasurementReadResult& readResult,
    SampleContext& sample) {
  const uint32_t now = sample.now;
  const float dist = sample.distance;
  sample.distanceStateEnabled =
      measurementRuntime.reader().backend() == LaserMeasurementBackend::CYD3S1612_IIC ||
      measurementRuntime.reader().backend() == LaserMeasurementBackend::LASER_485;
  const DistanceStateChainResult distanceState =
      distanceStateChain.update(dist, now, statePort && statePort->state() == TopState::RUNNING);
  sample.weightValid = configurationRuntime.calibrationModelReady && isfinite(evaluateCalibrationWeight(dist));
  sample.weight = sample.weightValid ? evaluateCalibrationWeight(dist) : NAN;
  const bool weightValid = sample.weightValid;
  const float weight = sample.weight;
  // Sensor transport and distance validity determine measurement health.
  // A missing calibration model is a weight-quality problem and must not
  // suppress the independent distance state chain.
  updateMeasurementHealth(now, true, true, weightValid ? nullptr : "WEIGHT_INVALID");
  observeProbeAfterRead(now, true, readResult, sample.readAttemptTopState);
  latestWeightKg = weightValid ? weight : 0.0f;
  stabilityRuntime.invalidPresenceSamples = 0;
  publishMeasurementSample(
      now,
      true,
      weightValid,
      dist,
      weightValid ? weight : 0.0f,
      nullptr,
      weightValid ? nullptr : "WEIGHT_INVALID");

  // ===== Safety supervisor: user on/off =====
  // Laser paths use distance-only presence. BASE keeps the existing owner.
  const bool presenceChanged = sample.distanceStateEnabled
      ? distanceState.presenceChanged
      : updatePresenceState(weight);
  if (sample.distanceStateEnabled) {
    stabilityRuntime.stableContract.userPresent = distanceState.userPresent;
    stabilityRuntime.stableContract.stableReadyLive = distanceState.stable;
    stabilityRuntime.stableContract.stableReadyDistance = distanceState.stable
        ? distanceState.distance
        : 0.0f;
    if (distanceState.baselineReady) {
      stabilityRuntime.stableContract.baselineReadyLatched = true;
      stabilityRuntime.stableContract.baselineReadyDistance = distanceState.baselineDistance;
      stabilityRuntime.stableBaselineDistance = distanceState.baselineDistance;
      stabilityRuntime.stableBaselineDistanceMm = distanceState.baselineDistance * LASER_DISTANCE_RUNTIME_DIVISOR;
      if (!decisionRuntime.rhythmStateJudge.lastResult().evidence.baselineReady) {
        decisionRuntime.rhythmStateJudge.refreshBaselineFromStable(
            distanceState.baselineDistance,
            weightValid ? weight : 0.0f,
            now);
      }
    } else if (stabilityRuntime.stableContract.userPresent &&
               !distanceState.baselineReady &&
               statePort && statePort->state() != TopState::RUNNING) {
      // DistanceStateChain invalidates its baseline when the user shifts
      // beyond baselineExitDelta. Do not leave the owner-side latch alive,
      // otherwise StartGateContractEvaluator could keep start_ready=true
      // from a stale baseline.
      stabilityRuntime.stableContract.baselineReadyLatched = false;
      stabilityRuntime.stableContract.baselineReadyWeightKg = 0.0f;
      stabilityRuntime.stableContract.baselineReadyDistance = 0.0f;
      stabilityRuntime.stableBaselineDistance = 0.0f;
      stabilityRuntime.stableBaselineDistanceMm = 0.0f;
    }
    if (!distanceState.userPresent && !distanceState.baselineReady) {
      stabilityRuntime.stableContract.baselineReadyLatched = false;
      stabilityRuntime.stableContract.baselineReadyWeightKg = 0.0f;
      stabilityRuntime.stableContract.baselineReadyDistance = 0.0f;
    }
  }
  if (presenceChanged && stabilityRuntime.stableContract.userPresent) {
    lockEffectiveZeroForOccupiedCycle(now, "presence_enter");
  }
  if (presenceChanged && !stabilityRuntime.stableContract.userPresent) {
#if !DIAG_DISABLE_LASER_SAFETY
    if (statePort) syncedStatePort()->onUserOff();
#endif
  }
  if (statePort) syncedStatePort()->setRuntimeReady(stabilityRuntime.stableContract.userPresent);
  if (weightValid) observeRuntimeZero(dist, weight, now);

  // ===== Fault clear feed (Gemini rule) =====
  if (statePort && weightValid) syncedStatePort()->onWeightSample(weight);
}

// Stable filter, rhythm judge, motion shadow, start-readiness writeback, fall
// candidate and run summary. Returns false when the stable filter rejects the
// sample (the iteration ends there, as before).
bool LaserModule::evaluateStableAndRhythm(SampleContext& sample) {
  const uint32_t now = sample.now;
  const float dist = sample.distance;
  const bool weightValid = sample.weightValid;
  const float weight = sample.weight;

  float stableEvalDistance = dist;
  float stableEvalWeight = weight;
  if (weightValid && !updateStableSignalFilter(dist, stableEvalDistance, stableEvalWeight)) {
    handleInvalidMeasurement("stable_filter_invalid");
    return false;
  }

  if (weightValid) {
    updateStableState(stableEvalDistance, stableEvalWeight, now);
  }

  // LaserModule remains the measurement owner. The dedicated rhythm-state
  // judge consumes normalized context only and never owns final actions.
  TopState currentTopState = statePort ? statePort->state() : TopState::IDLE;

  RhythmStateJudgeInput rhythmInput{};
  rhythmInput.nowMs = now;
  rhythmInput.distance = dist;
  rhythmInput.weightKg = weightValid ? weight : 0.0f;
  rhythmInput.sampleValid = true;
  rhythmInput.useDistance = sample.distanceStateEnabled;
  if (sample.distanceStateEnabled) {
    const RhythmDistanceBands& bands =
        measurementRuntime.reader().backend() == LaserMeasurementBackend::CYD3S1612_IIC
            ? kRhythmDistanceBandsCyd3s1612
            : kRhythmDistanceBandsJ100;
    rhythmInput.distanceSafeBand = bands.safeBand;
    rhythmInput.distanceDangerBand = bands.dangerBand;
    rhythmInput.distanceAdvisoryBand = bands.advisoryBand;
    rhythmInput.distanceNearDangerBand = bands.nearDangerBand;
    rhythmInput.distanceFallRateThreshold = bands.fallRateThreshold;
    rhythmInput.distanceMinimumCumulativeDrop = bands.minimumCumulativeDrop;
  }
  rhythmInput.userPresent = stabilityRuntime.stableContract.userPresent;
  rhythmInput.topState = currentTopState;
  const RhythmStateUpdateResult& rhythmResult = decisionRuntime.rhythmStateJudge.update(rhythmInput);
  MotionSafetyShadowInput shadowInput{};
  shadowInput.nowMs = now;
  shadowInput.sampleValid = true;
  shadowInput.topState = currentTopState;
  shadowInput.userPresent = stabilityRuntime.stableContract.userPresent;
  shadowInput.baselineReady = rhythmResult.evidence.baselineReady;
  shadowInput.distance = dist;
  shadowInput.weightKg = weight;
  shadowInput.baselineDistance = rhythmResult.evidence.baselineDistance;
  shadowInput.baselineWeightKg = rhythmResult.evidence.baselineWeightKg;
  decisionRuntime.motionSafetyShadow.update(shadowInput);
  syncStableContractBridge(now, rhythmResult);
  if (statePort) {
    // baseline_ready 才是正式 start/leave gate；
    // runtime_ready 仍仅表示人在平台上，不再单独承担“可开始”语义。
    writeStartReadiness(
        now,
        "loop_contract_writeback",
        statePort->state(),
        stabilityRuntime.stableContract.startReady,
        stabilityRuntime.stableContract.startReadyWeightKg,
        stabilityRuntime.stableContract.startReadyBridge);
  }
  logRhythmStateUpdate(rhythmResult);
  publishBaselineMainVerification(now, rhythmResult);
  if (rhythmResult.shouldStopByDanger) {
#if !DIAG_DISABLE_LASER_SAFETY
    handleFallStopCandidate(rhythmResult);
#endif
  }

  currentTopState = statePort ? statePort->state() : currentTopState;
  handleRunSummaryState(currentTopState, now, dist, weightValid ? weight : 0.0f, rhythmResult);
  sample.topStateAfterEvaluation = currentTopState;
  return true;
}

// After a confirmed leave outside RUNNING, clear the baseline, the rhythm
// judge and start readiness; or release an occupied cycle with no baseline.
void LaserModule::releaseAfterConfirmedLeave(const SampleContext& sample) {
  const uint32_t now = sample.now;
  const TopState currentTopState = sample.topStateAfterEvaluation;
  if (!stabilityRuntime.stableContract.userPresent &&
      currentTopState != TopState::RUNNING &&
      stabilityRuntime.stableContract.baselineReadyLatched) {
    // stable_weight：稳定体重。
    // 只有确认离台后，才清空当前主判断基线。
    // 这里同步清掉正式 start readiness，避免只靠首秒屏蔽或阈值调高来掩盖问题。
    releaseOccupiedCycle("user_left_platform_confirmed", now);
    decisionRuntime.rhythmStateJudge.reset("user_left_platform_confirmed");
    clearStableContractBridge("user_left_platform_confirmed");
    if (statePort) {
      writeStartReadiness(
          now,
          "user_left_platform_confirmed",
          currentTopState,
          false,
          0.0f,
          "user_left_platform_confirmed");
    }
  } else if (!stabilityRuntime.stableContract.userPresent &&
             currentTopState != TopState::RUNNING &&
             configurationRuntime.dualZero.occupiedCycleActive &&
             !stabilityRuntime.stableContract.baselineReadyLatched) {
    releaseOccupiedCycle("occupied_cycle_clear_without_baseline", now);
  }
}

void LaserModule::logDistanceChange(const SampleContext& sample) {
  // ===== Silent log =====
  const float dist = sample.distance;
  if (fabsf(dist - lastLogDist) > LOG_TH) {
#if DEBUG_LASER_STREAM
    SW_VERBOSE_SERIAL_PRINTF(">> Dist %6.2f -> %6.2f | W %5.2f\n",
      lastLogDist == -999.0f ? 0 : lastLogDist, dist, sample.weight);
#endif
    lastLogDist = dist;
  }
}
