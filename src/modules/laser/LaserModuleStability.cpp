#include "LaserModule.h"
#include "LaserModuleInternal.h"
#include "core/HumanReadableLog.h"
#include "core/LogMarkers.h"
#include "core/VerboseSerial.h"
#include <esp_ota_ops.h>
#include <esp_app_format.h>
#include <math.h>
#include <string.h>

// LaserModule: Zero tracking, stable/presence detection and the start-readiness contract.

using namespace laser_module_internal;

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
