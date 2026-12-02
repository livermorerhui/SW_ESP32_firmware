#pragma once

// Shared fakes for the SystemStateMachine host tests.
//
// - FakeWave / FakeMeasurement / CaptureSink replace WaveModule, LaserModule
//   and the BLE event sink.
// - Every call the state machine makes into a collaborator goes through
//   callout(). The concurrency test uses it as a preemption point: another
//   "task" can run in the middle of a state-machine method there.
// - The fakes are thread-safe so ThreadSanitizer only reports races inside
//   the production SystemStateMachine.

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <vector>

#include "core/FirmwareDiagnostics.h"
#include "core/SystemStateMachine.h"

extern uint32_t g_fakeNowMs;

// Called at every collaborator entry point. Empty unless a test installs one.
inline std::function<void()> g_callout;
inline void callout() {
  if (g_callout) g_callout();
}

// ---- FirmwareDiagnostics fakes (logging content is irrelevant here) ----
namespace FirmwareDiagnostics {
bool begin() { return true; }
Health health() { return Health{}; }
bool detailEnabled(const char*) { return false; }
Admission record(EventKind, const char*, const char*, float, float, int32_t) {
  callout();
  return Admission::Accepted;
}
Admission detailf(const char*, const char*, ...) { return Admission::Accepted; }
Admission bootDiagnostic(const char*, int, const char*, uint32_t, uint32_t, uint32_t,
                         uint32_t, bool) {
  return Admission::Accepted;
}
}  // namespace FirmwareDiagnostics

class FakeWave : public WaveControl {
 public:
  void start() override {
    callout();
    ++startCount;
    active = true;
  }
  void stopSoft() override {
    callout();
    ++stopCount;
    active = false;
  }
  bool isOutputActive() const override { return active; }
  void getSummaryParams(float& hz, int& intensity, float& normalized) override {
    hz = 0;
    intensity = 0;
    normalized = 0;
  }
  std::atomic<int> startCount{0};
  std::atomic<int> stopCount{0};
  std::atomic<bool> active{false};
};

// Defaults describe a Plus with a healthy, accepted laser profile: the
// protected start path, where user presence and start_ready are required.
class FakeMeasurement : public MeasurementFacts {
 public:
  bool isUserPresent() const override { callout(); return userPresent; }
  bool baselineReady() const override { callout(); return baseline; }
  float stableWeightKg() const override { callout(); return 60.0f; }
  PlatformModel platformModel() const override { callout(); return model; }
  bool laserInstalled() const override { callout(); return installed; }
  bool laserProfileConfigured() const override { callout(); return profileConfigured; }
  bool laserAvailable() const override { callout(); return available; }
  MeasurementHealthState measurementHealth() const override {
    callout();
    return MeasurementHealthState::READY;
  }
  bool measurementFaultConfirmed() const override { callout(); return faultConfirmed; }
  bool measurementStartupResolved() const override { callout(); return startupResolved; }
  bool configurationValid() const override { callout(); return configValid; }
  bool startConfigurationComplete() const override { callout(); return startConfigComplete; }
  bool protectedStartPolicyAvailable() const override { callout(); return protectedPolicy; }

  std::atomic<bool> userPresent{false};
  std::atomic<bool> baseline{false};
  PlatformModel model = PlatformModel::PLUS;
  std::atomic<bool> installed{true};
  std::atomic<bool> profileConfigured{true};
  std::atomic<bool> available{true};
  std::atomic<bool> faultConfirmed{false};
  std::atomic<bool> startupResolved{true};
  std::atomic<bool> configValid{true};
  std::atomic<bool> startConfigComplete{true};
  std::atomic<bool> protectedPolicy{true};
};

class CaptureSink : public EventSink {
 public:
  void onEvent(const Event& e) override {
    callout();
    std::lock_guard<std::mutex> lock(mutex);
    events.push_back(e);
  }
  int count(EventType type) {
    std::lock_guard<std::mutex> lock(mutex);
    int n = 0;
    for (const Event& e : events) n += (e.type == type) ? 1 : 0;
    return n;
  }
  bool last(EventType type, Event& out) {
    std::lock_guard<std::mutex> lock(mutex);
    for (auto it = events.rbegin(); it != events.rend(); ++it) {
      if (it->type == type) {
        out = *it;
        return true;
      }
    }
    return false;
  }
  std::mutex mutex;
  std::vector<Event> events;
};

// A state machine wired the way main.cpp wires it.
struct Fixture {
  Fixture() {
    g_fakeNowMs = 1000;
    bus.setSink(&sink);
    sm.begin(&bus, &wave);
    sm.attachMeasurementFacts(&measurement);
  }

  // Laser reports the user standing still with a stable weight.
  void userReady() {
    measurement.userPresent = true;
    measurement.baseline = true;
    sm.setRuntimeReady(true);
    sm.setStartReadiness(true, 60.0f);
  }

  bool startRunning() {
    userReady();
    FaultCode reason = FaultCode::NONE;
    return sm.requestStart(reason) && sm.state() == TopState::RUNNING;
  }

  void advance(uint32_t ms) { g_fakeNowMs += ms; }

  EventBus bus;
  CaptureSink sink;
  FakeWave wave;
  FakeMeasurement measurement;
  SystemStateMachine sm;
};
