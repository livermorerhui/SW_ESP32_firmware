#pragma once

#include <Arduino.h>

#include "core/MeasurementFacts.h"
#include "core/StateMachineLock.h"

// One coherent set of measurement facts, captured at a single point in time:
// by LaserTask while it holds the laser configuration lock for its loop
// iteration, or by BleCtrl while it holds the same lock for a configuration
// command. Field meanings match the MeasurementFacts getters.
struct MeasurementFactsSnapshot {
  bool userPresent = false;
  bool baselineReady = false;
  float stableWeightKg = 0.0f;
  PlatformModel platformModel = PlatformModel::PLUS;
  bool laserInstalled = false;
  bool laserProfileConfigured = false;
  // Every laserAvailable() condition except the sample-age check, which the
  // mailbox evaluates when it is read, exactly as the live getter did.
  bool laserAvailableIgnoringAge = false;
  uint32_t sampleAtMs = 0;
  uint32_t sampleFreshnessLimitMs = 0;
  MeasurementHealthState measurementHealth = MeasurementHealthState::FAULT;
  bool measurementFaultConfirmed = false;
  bool measurementStartupResolved = true;
  bool configurationValid = false;
  bool startConfigurationComplete = false;
  bool protectedStartPolicyAvailable = false;
};

// Cross-task boundary between the laser module (producer, LaserTask and
// BleCtrl) and SystemStateMachine (consumer, BleCtrl and LaserTask).
//
// Policy: latest value wins. Nothing is queued and nothing is lost except
// superseded values; the producer never waits for the consumer beyond the
// state machine lock. publish() takes the state machine lock, so a single
// state machine method never mixes facts from two publications. The getters
// read without locking and must be called with that lock held: the state
// machine always holds it, and the boot-time wait in main.cpp takes it before
// copying latest().
//
// Lock order is unchanged: the laser configuration lock may be held while
// publish() takes the state machine lock, never the reverse.
class MeasurementFactsMailbox final : public MeasurementFacts {
public:
  void bindLock(StateMachineLock* lock) { lock_ = lock; }

  void publish(const MeasurementFactsSnapshot& facts) {
    if (lock_) {
      const StateMachineLock::Guard guard(*lock_);
      facts_ = facts;
    } else {
      facts_ = facts;
    }
  }

  const MeasurementFactsSnapshot& latest() const { return facts_; }

  bool isUserPresent() const override { return facts_.userPresent; }
  bool baselineReady() const override { return facts_.baselineReady; }
  float stableWeightKg() const override { return facts_.stableWeightKg; }
  PlatformModel platformModel() const override { return facts_.platformModel; }
  bool laserInstalled() const override { return facts_.laserInstalled; }
  bool laserProfileConfigured() const override { return facts_.laserProfileConfigured; }
  bool laserAvailable() const override {
    return facts_.laserAvailableIgnoringAge &&
        (millis() - facts_.sampleAtMs) <= facts_.sampleFreshnessLimitMs;
  }
  MeasurementHealthState measurementHealth() const override { return facts_.measurementHealth; }
  bool measurementFaultConfirmed() const override { return facts_.measurementFaultConfirmed; }
  bool measurementStartupResolved() const override { return facts_.measurementStartupResolved; }
  bool configurationValid() const override { return facts_.configurationValid; }
  bool startConfigurationComplete() const override { return facts_.startConfigurationComplete; }
  bool protectedStartPolicyAvailable() const override {
    return facts_.protectedStartPolicyAvailable;
  }

private:
  StateMachineLock* lock_ = nullptr;
  MeasurementFactsSnapshot facts_{};
};
