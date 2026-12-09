#include "LaserModule.h"
#include "LaserModuleInternal.h"
#include "core/HumanReadableLog.h"
#include "core/LogMarkers.h"
#include "core/VerboseSerial.h"
#include <esp_ota_ops.h>
#include <esp_app_format.h>
#include <math.h>
#include <string.h>

// LaserModule: Lifecycle, measurement-facts publication and the LaserTask loop (scheduling only).

using namespace laser_module_internal;

const char* LaserModule::calibrationModelTypeName(CalibrationModelType type) {
  switch (type) {
    case CalibrationModelType::LINEAR:
      return "LINEAR";
    case CalibrationModelType::QUADRATIC:
      return "QUADRATIC";
  }
  return "UNKNOWN";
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

void LaserModule::taskThunk(void* arg) {
  static_cast<LaserModule*>(arg)->taskLoop();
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
