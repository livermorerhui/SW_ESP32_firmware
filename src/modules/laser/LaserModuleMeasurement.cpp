#include "LaserModule.h"
#include "LaserModuleInternal.h"
#include "core/HumanReadableLog.h"
#include "core/LogMarkers.h"
#include "core/VerboseSerial.h"
#include <esp_ota_ops.h>
#include <esp_app_format.h>
#include <math.h>
#include <string.h>

// LaserModule: Measurement health, measurement plane and the realtime stream.

using namespace laser_module_internal;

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
