// Host unit tests for SystemStateMachine (the safety and start-gate owner).
//
// The production SystemStateMachine.cpp is compiled unchanged. WaveModule,
// LaserModule and the BLE sink are replaced by fakes, and time is driven by
// g_fakeNowMs. Expected values follow the current source and
// docs/firmware_architecture.md §8.1; the default SAFETY_POLICY_* constants in
// src/config/GlobalConfig.h are assumed.

#include <cstdio>
#include <functional>
#include <map>
#include <string>

#include "state_machine_fakes.h"

uint32_t g_fakeNowMs = 1000;

namespace {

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
struct TestFixture : Fixture {
  bool start(FaultCode& reason) { return sm.requestStart(reason); }

  void startRunning() {
    userReady();
    FaultCode reason = FaultCode::NONE;
    CHECK(sm.requestStart(reason));
    CHECK(sm.state() == TopState::RUNNING);
  }

  // The output gate invariant: waveform output is on exactly when RUNNING.
  void checkOutputGate() const {
    CHECK(wave.active == (sm.state() == TopState::RUNNING));
  }

  const Event* last(EventType type) {
    Event& slot = lastStore[type];
    return sink.last(type, slot) ? &slot : nullptr;
  }

  std::map<EventType, Event> lastStore;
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
    TestFixture f;
    CHECK(f.sm.state() == TopState::IDLE);
    CHECK(f.wave.startCount == 0);
    CHECK(!f.wave.active);
    CHECK(f.sm.fallStopEnabled());
    CHECK(f.sm.leaveStopEnabled());
    CHECK(f.sink.count(EventType::STATE) >= 1);
  });

  run("protected Plus rejects start until user is present and start_ready", [] {
    TestFixture f;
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
    TestFixture f;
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
    const Event* stop = f.last(EventType::STOP);
    CHECK(stop != nullptr);
    CHECK(stop && std::string(stop->stopReasonText) == "MANUAL_STOP");
    f.checkOutputGate();
  });

  run("losing start_ready while ARMED drops back to IDLE", [] {
    TestFixture f;
    f.userReady();
    CHECK(f.sm.state() == TopState::ARMED);
    f.sm.setStartReadiness(false, 0.0f);
    CHECK(f.sm.state() == TopState::IDLE);
    f.checkOutputGate();
  });

  run("user leaves while RUNNING -> recoverable pause, no FAULT_STOP", [] {
    TestFixture f;
    f.startRunning();
    f.sm.onUserOff();
    CHECK(f.sm.state() == TopState::IDLE);
    CHECK(!f.sm.isFaultLocked());
    CHECK(f.sm.activeFault() == FaultCode::USER_LEFT_PLATFORM);
    CHECK(f.sm.lastStopSafetyEffect() == SafetySignalKind::RECOVERABLE_PAUSE);
    const Event* stop = f.last(EventType::STOP);
    CHECK(stop && stop->safety == SafetySignalKind::RECOVERABLE_PAUSE);
    CHECK(stop && stop->fault == FaultCode::USER_LEFT_PLATFORM);
    f.checkOutputGate();

    FaultCode reason = FaultCode::NONE;
    CHECK(!f.start(reason));
    CHECK(reason == FaultCode::NOT_ARMED);
    CHECK(f.wave.startCount == 1);
  });

  run("leave pause clears when the user is back and ready; no auto-resume", [] {
    TestFixture f;
    f.startRunning();
    f.sm.onUserOff();
    f.userReady();
    CHECK(f.sm.activeFault() == FaultCode::NONE);
    CHECK(f.sm.state() == TopState::ARMED);
    CHECK(f.wave.startCount == 1);  // must not restart by itself
    f.checkOutputGate();
  });

  run("user leaves with leave protection off -> warning only, keeps RUNNING", [] {
    TestFixture f;
    f.sm.setLeaveStopEnabled(false);
    f.sm.setFallStopEnabled(false);  // both off: no-protection start path
    f.startRunning();
    f.sm.onUserOff();
    CHECK(f.sm.state() == TopState::RUNNING);
    CHECK(f.wave.active);
    const Event* safety = f.last(EventType::SAFETY);
    CHECK(safety && safety->fault == FaultCode::USER_LEFT_PLATFORM);
    CHECK(safety && safety->safety == SafetySignalKind::WARNING_ONLY);
    f.checkOutputGate();
  });

  run("user leaves while not RUNNING -> not eligible, no fault", [] {
    TestFixture f;
    f.userReady();
    f.sm.onUserOff();
    CHECK(f.sm.activeFault() == FaultCode::NONE);
    CHECK(!f.sm.isFaultLocked());
    CHECK(f.sm.state() == TopState::IDLE);
    f.checkOutputGate();
  });

  run("suspected fall while RUNNING -> FAULT_STOP and start is FAULT_LOCKED", [] {
    TestFixture f;
    f.startRunning();
    f.sm.applyFallSuspectedAction(f.sm.decideFallSuspectedAction());
    CHECK(f.sm.state() == TopState::FAULT_STOP);
    CHECK(f.sm.isFaultLocked());
    CHECK(f.sm.activeFault() == FaultCode::FALL_SUSPECTED);
    const Event* stop = f.last(EventType::STOP);
    CHECK(stop && stop->safety == SafetySignalKind::ABNORMAL_STOP);
    f.checkOutputGate();

    FaultCode reason = FaultCode::NONE;
    CHECK(!f.start(reason));
    CHECK(reason == FaultCode::FAULT_LOCKED);
    CHECK(f.wave.startCount == 1);
  });

  run("handleFallSuspected decides and applies in one call (protection on)", [] {
    TestFixture f;
    f.startRunning();
    const FallStopActionDecision d =
        f.sm.handleFallSuspected(VerificationStopSource::BASELINE_MAIN_LOGIC);
    CHECK(d.shouldExecuteStop);
    CHECK(!d.stopSuppressedBySwitch);
    CHECK(d.verificationStopSource == VerificationStopSource::BASELINE_MAIN_LOGIC);
    CHECK(f.sm.state() == TopState::FAULT_STOP);
    CHECK(f.sm.activeFault() == FaultCode::FALL_SUSPECTED);
    CHECK(std::string(f.sm.lastStopSourceText()) ==
          verificationStopSourceName(VerificationStopSource::BASELINE_MAIN_LOGIC));
    f.checkOutputGate();
  });

  run("handleFallSuspected with protection off only warns and keeps RUNNING", [] {
    TestFixture f;
    f.startRunning();
    f.sm.setFallStopEnabled(false);
    const FallStopActionDecision d =
        f.sm.handleFallSuspected(VerificationStopSource::BASELINE_MAIN_LOGIC);
    CHECK(d.stopSuppressedBySwitch);
    CHECK(!d.shouldExecuteStop);
    CHECK(f.sm.state() == TopState::RUNNING);
    CHECK(f.sm.activeFault() == FaultCode::NONE);
    const Event* safety = f.last(EventType::SAFETY);
    CHECK(safety && safety->safety == SafetySignalKind::WARNING_ONLY);
    f.checkOutputGate();
  });

  run("fall fault clears only after user left, 3s cooldown and 1s confirm", [] {
    TestFixture f;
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
    TestFixture f;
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
    TestFixture f;
    f.sm.setFallStopEnabled(false);
    f.startRunning();
    f.sm.applyFallSuspectedAction(f.sm.decideFallSuspectedAction());
    CHECK(f.sm.state() == TopState::RUNNING);
    CHECK(!f.sm.isFaultLocked());
    const Event* safety = f.last(EventType::SAFETY);
    CHECK(safety && safety->fault == FaultCode::FALL_SUSPECTED);
    CHECK(safety && safety->safety == SafetySignalKind::WARNING_ONLY);
    f.checkOutputGate();
  });

  run("BLE disconnect while RUNNING -> pause; reconnect clears without resume", [] {
    TestFixture f;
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
    TestFixture f;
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
    TestFixture f;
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
    TestFixture f;
    f.measurement.available = false;
    FaultCode reason = FaultCode::NONE;
    CHECK(f.start(reason));
    CHECK(f.sm.state() == TopState::RUNNING);
    CHECK(f.sm.degradedStartAvailable());
  });

  run("degraded path is withheld while laser startup is unresolved", [] {
    TestFixture f;
    f.measurement.available = false;
    f.measurement.startupResolved = false;
    FaultCode reason = FaultCode::NONE;
    CHECK(!f.start(reason));
    CHECK(reason == FaultCode::NOT_ARMED);
    CHECK(f.wave.startCount == 0);
  });

  run("invalid configuration blocks start even when the user is ready", [] {
    TestFixture f;
    f.userReady();
    f.measurement.configValid = false;
    FaultCode reason = FaultCode::NONE;
    CHECK(!f.start(reason));
    CHECK(reason == FaultCode::NOT_ARMED);
    CHECK(f.wave.startCount == 0);
    f.checkOutputGate();
  });

  run("unaccepted protection policy (e.g. CYD) blocks start while protection is on", [] {
    TestFixture f;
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
    TestFixture f;
    f.sm.setFallStopEnabled(false);
    f.sm.setLeaveStopEnabled(false);
    FaultCode reason = FaultCode::NONE;
    CHECK(f.start(reason));
    CHECK(f.sm.state() == TopState::RUNNING);
  });

  run("configuration fault stop reports CONFIG_ERROR without a safety effect", [] {
    TestFixture f;
    f.startRunning();
    f.sm.stopForConfigurationFault();
    CHECK(f.sm.state() != TopState::RUNNING);
    CHECK(!f.sm.isFaultLocked());
    const Event* stop = f.last(EventType::STOP);
    CHECK(stop && std::string(stop->stopReasonText) == "CONFIG_ERROR");
    CHECK(stop && stop->safety == SafetySignalKind::NONE);
    CHECK(std::string(f.sm.lastStopReasonText()) == "CONFIG_ERROR");
    f.checkOutputGate();
  });

  run("stop while fault-locked keeps FAULT_STOP and output off", [] {
    TestFixture f;
    f.startRunning();
    f.sm.applyFallSuspectedAction(f.sm.decideFallSuspectedAction());
    f.sm.requestStop();
    CHECK(f.sm.state() == TopState::FAULT_STOP);
    CHECK(f.sm.isFaultLocked());
    f.checkOutputGate();
  });

  run("snapshot reflects state, readiness and the visible reason", [] {
    TestFixture f;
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
