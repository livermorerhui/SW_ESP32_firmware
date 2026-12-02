// Host unit tests for SystemStateMachine (the safety and start-gate owner).
//
// The production SystemStateMachine.cpp is compiled unchanged. WaveModule,
// LaserModule and the BLE sink are replaced by fakes, and time is driven by
// g_fakeNowMs. Expected values follow the current source and
// docs/firmware_architecture.md §8.1; the default SAFETY_POLICY_* constants in
// src/config/GlobalConfig.h are assumed.

#include <cstdarg>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "core/FirmwareDiagnostics.h"
#include "core/SystemStateMachine.h"

uint32_t g_fakeNowMs = 1000;

// ---- FirmwareDiagnostics fakes (logging is irrelevant to these tests) ----
namespace FirmwareDiagnostics {
bool begin() { return true; }
Health health() { return Health{}; }
bool detailEnabled(const char*) { return false; }
Admission record(EventKind, const char*, const char*, float, float, int32_t) {
  return Admission::Accepted;
}
Admission detailf(const char*, const char*, ...) { return Admission::Accepted; }
Admission bootDiagnostic(const char*, int, const char*, uint32_t, uint32_t, uint32_t,
                         uint32_t, bool) {
  return Admission::Accepted;
}
}  // namespace FirmwareDiagnostics

namespace {

class FakeWave : public WaveControl {
 public:
  void start() override {
    ++startCount;
    active = true;
  }
  void stopSoft() override {
    ++stopCount;
    active = false;
  }
  bool isOutputActive() const override { return active; }
  void getSummaryParams(float& hz, int& intensity, float& normalized) override {
    hz = 0;
    intensity = 0;
    normalized = 0;
  }
  int startCount = 0;
  int stopCount = 0;
  bool active = false;
};

// Defaults describe a Plus with a healthy, accepted laser profile: the
// protected start path, where user presence and start_ready are required.
class FakeMeasurement : public MeasurementFacts {
 public:
  bool isUserPresent() const override { return userPresent; }
  bool baselineReady() const override { return baseline; }
  float stableWeightKg() const override { return 60.0f; }
  PlatformModel platformModel() const override { return model; }
  bool laserInstalled() const override { return installed; }
  bool laserProfileConfigured() const override { return profileConfigured; }
  bool laserAvailable() const override { return available; }
  MeasurementHealthState measurementHealth() const override {
    return MeasurementHealthState::READY;
  }
  bool measurementFaultConfirmed() const override { return faultConfirmed; }
  bool measurementStartupResolved() const override { return startupResolved; }
  bool configurationValid() const override { return configValid; }
  bool startConfigurationComplete() const override { return startConfigComplete; }
  bool protectedStartPolicyAvailable() const override { return protectedPolicy; }

  bool userPresent = false;
  bool baseline = false;
  PlatformModel model = PlatformModel::PLUS;
  bool installed = true;
  bool profileConfigured = true;
  bool available = true;
  bool faultConfirmed = false;
  bool startupResolved = true;
  bool configValid = true;
  bool startConfigComplete = true;
  bool protectedPolicy = true;
};

class CaptureSink : public EventSink {
 public:
  void onEvent(const Event& e) override { events.push_back(e); }
  int count(EventType type) const {
    int n = 0;
    for (const Event& e : events) n += (e.type == type) ? 1 : 0;
    return n;
  }
  const Event* last(EventType type) const {
    for (auto it = events.rbegin(); it != events.rend(); ++it) {
      if (it->type == type) return &*it;
    }
    return nullptr;
  }
  std::vector<Event> events;
};

int g_failures = 0;
int g_checks = 0;
std::string g_currentTest;

#define CHECK(cond)                                                              \
  do {                                                                           \
    ++g_checks;                                                                  \
    if (!(cond)) {                                                               \
      ++g_failures;                                                              \
      std::printf("FAIL [%s] %s:%d: %s\n", g_currentTest.c_str(), __FILE__,     \
                  __LINE__, #cond);                                              \
    }                                                                            \
  } while (0)

// Every test gets a fresh machine wired the way main.cpp wires it.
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

  bool start(FaultCode& reason) { return sm.requestStart(reason); }

  void startRunning() {
    userReady();
    FaultCode reason = FaultCode::NONE;
    CHECK(sm.requestStart(reason));
    CHECK(sm.state() == TopState::RUNNING);
  }

  void advance(uint32_t ms) { g_fakeNowMs += ms; }

  // The output gate invariant: waveform output is on exactly when RUNNING.
  void checkOutputGate() const {
    CHECK(wave.active == (sm.state() == TopState::RUNNING));
  }

  EventBus bus;
  CaptureSink sink;
  FakeWave wave;
  FakeMeasurement measurement;
  SystemStateMachine sm;
};

void run(const char* name, const std::function<void()>& body) {
  g_currentTest = name;
  const int before = g_failures;
  body();
  std::printf("%s %s\n", g_failures == before ? "PASS" : "FAIL", name);
}

}  // namespace

int main() {
  run("begin starts IDLE with output off and publishes a state", [] {
    Fixture f;
    CHECK(f.sm.state() == TopState::IDLE);
    CHECK(f.wave.startCount == 0);
    CHECK(!f.wave.active);
    CHECK(f.sm.fallStopEnabled());
    CHECK(f.sm.leaveStopEnabled());
    CHECK(f.sink.count(EventType::STATE) >= 1);
  });

  run("protected Plus rejects start until user is present and start_ready", [] {
    Fixture f;
    FaultCode reason = FaultCode::NONE;
    CHECK(!f.start(reason));
    CHECK(reason == FaultCode::NOT_ARMED);
    CHECK(f.wave.startCount == 0);

    f.sm.setRuntimeReady(true);  // present but not yet stable
    CHECK(f.sm.state() == TopState::IDLE);
    CHECK(!f.start(reason));
    CHECK(reason == FaultCode::NOT_ARMED);
    f.checkOutputGate();
  });

  run("ready user arms, start runs, stop returns to ARMED", [] {
    Fixture f;
    f.userReady();
    CHECK(f.sm.state() == TopState::ARMED);
    CHECK(f.sm.startReady());

    FaultCode reason = FaultCode::INVALID_PARAM;
    CHECK(f.start(reason));
    CHECK(reason == FaultCode::NONE);
    CHECK(f.sm.state() == TopState::RUNNING);
    CHECK(f.wave.startCount == 1);
    f.checkOutputGate();

    f.sm.requestStop();
    CHECK(f.sm.state() == TopState::ARMED);
    CHECK(!f.wave.active);
    const Event* stop = f.sink.last(EventType::STOP);
    CHECK(stop != nullptr);
    CHECK(stop && std::string(stop->stopReasonText) == "MANUAL_STOP");
    f.checkOutputGate();
  });

  run("losing start_ready while ARMED drops back to IDLE", [] {
    Fixture f;
    f.userReady();
    CHECK(f.sm.state() == TopState::ARMED);
    f.sm.setStartReadiness(false, 0.0f);
    CHECK(f.sm.state() == TopState::IDLE);
    f.checkOutputGate();
  });

  run("user leaves while RUNNING -> recoverable pause, no FAULT_STOP", [] {
    Fixture f;
    f.startRunning();
    f.sm.onUserOff();
    CHECK(f.sm.state() == TopState::IDLE);
    CHECK(!f.sm.isFaultLocked());
    CHECK(f.sm.activeFault() == FaultCode::USER_LEFT_PLATFORM);
    CHECK(f.sm.lastStopSafetyEffect() == SafetySignalKind::RECOVERABLE_PAUSE);
    const Event* stop = f.sink.last(EventType::STOP);
    CHECK(stop && stop->safety == SafetySignalKind::RECOVERABLE_PAUSE);
    CHECK(stop && stop->fault == FaultCode::USER_LEFT_PLATFORM);
    f.checkOutputGate();

    FaultCode reason = FaultCode::NONE;
    CHECK(!f.start(reason));
    CHECK(reason == FaultCode::NOT_ARMED);
    CHECK(f.wave.startCount == 1);
  });

  run("leave pause clears when the user is back and ready; no auto-resume", [] {
    Fixture f;
    f.startRunning();
    f.sm.onUserOff();
    f.userReady();
    CHECK(f.sm.activeFault() == FaultCode::NONE);
    CHECK(f.sm.state() == TopState::ARMED);
    CHECK(f.wave.startCount == 1);  // must not restart by itself
    f.checkOutputGate();
  });

  run("user leaves with leave protection off -> warning only, keeps RUNNING", [] {
    Fixture f;
    f.sm.setLeaveStopEnabled(false);
    f.sm.setFallStopEnabled(false);  // both off: no-protection start path
    f.startRunning();
    f.sm.onUserOff();
    CHECK(f.sm.state() == TopState::RUNNING);
    CHECK(f.wave.active);
    const Event* safety = f.sink.last(EventType::SAFETY);
    CHECK(safety && safety->fault == FaultCode::USER_LEFT_PLATFORM);
    CHECK(safety && safety->safety == SafetySignalKind::WARNING_ONLY);
    f.checkOutputGate();
  });

  run("user leaves while not RUNNING -> not eligible, no fault", [] {
    Fixture f;
    f.userReady();
    f.sm.onUserOff();
    CHECK(f.sm.activeFault() == FaultCode::NONE);
    CHECK(!f.sm.isFaultLocked());
    CHECK(f.sm.state() == TopState::IDLE);
    f.checkOutputGate();
  });

  run("suspected fall while RUNNING -> FAULT_STOP and start is FAULT_LOCKED", [] {
    Fixture f;
    f.startRunning();
    f.sm.applyFallSuspectedAction(f.sm.decideFallSuspectedAction());
    CHECK(f.sm.state() == TopState::FAULT_STOP);
    CHECK(f.sm.isFaultLocked());
    CHECK(f.sm.activeFault() == FaultCode::FALL_SUSPECTED);
    const Event* stop = f.sink.last(EventType::STOP);
    CHECK(stop && stop->safety == SafetySignalKind::ABNORMAL_STOP);
    f.checkOutputGate();

    FaultCode reason = FaultCode::NONE;
    CHECK(!f.start(reason));
    CHECK(reason == FaultCode::FAULT_LOCKED);
    CHECK(f.wave.startCount == 1);
  });

  run("fall fault clears only after user left, 3s cooldown and 1s confirm", [] {
    Fixture f;
    f.startRunning();
    f.sm.applyFallSuspectedAction(f.sm.decideFallSuspectedAction());

    // User still present: recovery condition not met even after cooldown.
    f.advance(FAULT_COOLDOWN_MS + CLEAR_CONFIRM_MS + 100);
    f.sm.onWeightSample(60.0f);
    f.advance(CLEAR_CONFIRM_MS + 100);
    f.sm.onWeightSample(60.0f);
    CHECK(f.sm.state() == TopState::FAULT_STOP);

    f.sm.setRuntimeReady(false);  // user stepped off
    f.sm.onWeightSample(0.0f);     // opens the confirm window
    CHECK(f.sm.state() == TopState::FAULT_STOP);
    f.advance(CLEAR_CONFIRM_MS - 1);
    f.sm.onWeightSample(0.0f);
    CHECK(f.sm.state() == TopState::FAULT_STOP);
    f.advance(2);
    f.sm.onWeightSample(0.0f);
    CHECK(!f.sm.isFaultLocked());
    CHECK(f.sm.state() == TopState::IDLE);
    f.checkOutputGate();
  });

  run("fall fault does not clear before the cooldown", [] {
    Fixture f;
    f.startRunning();
    f.sm.applyFallSuspectedAction(f.sm.decideFallSuspectedAction());
    f.sm.setRuntimeReady(false);
    for (uint32_t t = 0; t + 100 < FAULT_COOLDOWN_MS; t += 100) {
      f.advance(100);
      f.sm.onWeightSample(0.0f);
    }
    CHECK(f.sm.state() == TopState::FAULT_STOP);
    CHECK(f.sm.isFaultLocked());
  });

  run("suspected fall with fall stop off -> warning only, keeps RUNNING", [] {
    Fixture f;
    f.sm.setFallStopEnabled(false);
    f.startRunning();
    f.sm.applyFallSuspectedAction(f.sm.decideFallSuspectedAction());
    CHECK(f.sm.state() == TopState::RUNNING);
    CHECK(!f.sm.isFaultLocked());
    const Event* safety = f.sink.last(EventType::SAFETY);
    CHECK(safety && safety->fault == FaultCode::FALL_SUSPECTED);
    CHECK(safety && safety->safety == SafetySignalKind::WARNING_ONLY);
    f.checkOutputGate();
  });

  run("BLE disconnect while RUNNING -> pause; reconnect clears without resume", [] {
    Fixture f;
    f.startRunning();
    f.sm.onBleDisconnected();
    CHECK(f.sm.state() == TopState::IDLE);
    CHECK(!f.sm.isFaultLocked());
    CHECK(f.sm.activeFault() == FaultCode::BLE_DISCONNECTED);
    f.checkOutputGate();

    FaultCode reason = FaultCode::NONE;
    CHECK(!f.start(reason));
    CHECK(reason == FaultCode::NOT_ARMED);

    f.sm.onBleConnected();
    CHECK(f.sm.activeFault() == FaultCode::NONE);
    CHECK(f.sm.state() == TopState::ARMED);
    CHECK(f.wave.startCount == 1);
    f.checkOutputGate();
  });

  run("sensor unhealthy while RUNNING -> warning only by default", [] {
    Fixture f;
    f.sm.setSensorHealthy(true);
    f.startRunning();
    f.sm.setSensorHealthy(false);
    CHECK(f.sm.state() == TopState::RUNNING);
    CHECK(!f.sm.isFaultLocked());
    CHECK(f.sm.activeFault() == FaultCode::MEASUREMENT_UNAVAILABLE);
    f.checkOutputGate();

    f.sm.setSensorHealthy(true);
    CHECK(f.sm.activeFault() == FaultCode::NONE);
    CHECK(f.sm.state() == TopState::RUNNING);
  });

  run("Base (no laser) starts on the local degraded path without readiness", [] {
    Fixture f;
    f.measurement.model = PlatformModel::BASE;
    f.measurement.installed = false;
    f.measurement.profileConfigured = false;
    f.measurement.available = false;
    FaultCode reason = FaultCode::INVALID_PARAM;
    CHECK(f.start(reason));
    CHECK(reason == FaultCode::NONE);
    CHECK(f.sm.state() == TopState::RUNNING);
    f.checkOutputGate();
  });

  run("Plus with unavailable laser after startup uses the degraded path", [] {
    Fixture f;
    f.measurement.available = false;
    FaultCode reason = FaultCode::NONE;
    CHECK(f.start(reason));
    CHECK(f.sm.state() == TopState::RUNNING);
    CHECK(f.sm.degradedStartAvailable());
  });

  run("degraded path is withheld while laser startup is unresolved", [] {
    Fixture f;
    f.measurement.available = false;
    f.measurement.startupResolved = false;
    FaultCode reason = FaultCode::NONE;
    CHECK(!f.start(reason));
    CHECK(reason == FaultCode::NOT_ARMED);
    CHECK(f.wave.startCount == 0);
  });

  run("invalid configuration blocks start even when the user is ready", [] {
    Fixture f;
    f.userReady();
    f.measurement.configValid = false;
    FaultCode reason = FaultCode::NONE;
    CHECK(!f.start(reason));
    CHECK(reason == FaultCode::NOT_ARMED);
    CHECK(f.wave.startCount == 0);
    f.checkOutputGate();
  });

  run("unaccepted protection policy (e.g. CYD) blocks start while protection is on", [] {
    Fixture f;
    f.measurement.protectedPolicy = false;
    f.userReady();
    FaultCode reason = FaultCode::NONE;
    CHECK(!f.start(reason));
    CHECK(reason == FaultCode::NOT_ARMED);

    f.sm.setFallStopEnabled(false);
    f.sm.setLeaveStopEnabled(false);
    CHECK(f.start(reason));
    CHECK(f.sm.state() == TopState::RUNNING);
    f.checkOutputGate();
  });

  run("both protections off skips the start_ready requirement", [] {
    Fixture f;
    f.sm.setFallStopEnabled(false);
    f.sm.setLeaveStopEnabled(false);
    FaultCode reason = FaultCode::NONE;
    CHECK(f.start(reason));
    CHECK(f.sm.state() == TopState::RUNNING);
  });

  run("configuration fault stop reports CONFIG_ERROR without a safety effect", [] {
    Fixture f;
    f.startRunning();
    f.sm.stopForConfigurationFault();
    CHECK(f.sm.state() != TopState::RUNNING);
    CHECK(!f.sm.isFaultLocked());
    const Event* stop = f.sink.last(EventType::STOP);
    CHECK(stop && std::string(stop->stopReasonText) == "CONFIG_ERROR");
    CHECK(stop && stop->safety == SafetySignalKind::NONE);
    CHECK(std::string(f.sm.lastStopReasonText()) == "CONFIG_ERROR");
    f.checkOutputGate();
  });

  run("stop while fault-locked keeps FAULT_STOP and output off", [] {
    Fixture f;
    f.startRunning();
    f.sm.applyFallSuspectedAction(f.sm.decideFallSuspectedAction());
    f.sm.requestStop();
    CHECK(f.sm.state() == TopState::FAULT_STOP);
    CHECK(f.sm.isFaultLocked());
    f.checkOutputGate();
  });

  run("snapshot reflects state, readiness and the visible reason", [] {
    Fixture f;
    f.startRunning();
    PlatformSnapshot running = f.sm.snapshot();
    CHECK(running.topState == TopState::RUNNING);
    CHECK(running.startReady);
    f.sm.onUserOff();
    PlatformSnapshot paused = f.sm.snapshot();
    CHECK(paused.topState == TopState::IDLE);
    CHECK(f.sm.currentReasonCode() == FaultCode::USER_LEFT_PLATFORM);
    CHECK(f.sm.currentSafetyEffect() == SafetySignalKind::RECOVERABLE_PAUSE);
  });

  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  if (g_failures) return 1;
  std::printf("state machine unit tests passed\n");
  return 0;
}
