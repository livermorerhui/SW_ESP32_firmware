// Concurrency tests for SystemStateMachine (firmware_architecture.md §6.3).
//
// On the device, LaserTask (priority 2) and BleCtrl (priority 3) both call the
// state machine on core 1. BleCtrl can preempt LaserTask at any point.
//
// Part 1 - interleaving (default build): a LaserTask-side call is started and,
// at the n-th point where the state machine calls a collaborator (measurement
// facts, wave output, event sink, readable log), BleCtrl wakes up. If the
// state-machine lock is free it runs its call to completion right there; if
// the lock is held (the host FreeRTOS stub reports this) it blocks and runs as
// soon as the lock is released, as a higher-priority FreeRTOS task would.
// Every n is tried. The result must equal one of the two serial orders
// (LaserTask first, or BleCtrl first); otherwise the interleaving produced a
// state no serial run can, and the case is reported. Preemption between two
// plain statements is not modelled.
//
// Part 2 - stress (built with -fsanitize=thread, run with --stress): two real
// threads call the state machine the way the two tasks do. ThreadSanitizer
// reports unsynchronised access inside SystemStateMachine.

#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#include "state_machine_fakes.h"

uint32_t g_fakeNowMs = 1000;

namespace {

struct Outcome {
  TopState state;
  bool output;
  FaultCode fault;
  bool locked;
  bool otherResult;
  bool operator==(const Outcome& o) const {
    return state == o.state && output == o.output && fault == o.fault &&
           locked == o.locked && otherResult == o.otherResult;
  }
};

std::string describe(const Outcome& o) {
  char buf[160];
  std::snprintf(buf, sizeof(buf), "state=%s output=%d fault=%s locked=%d ble_call_result=%d",
                topStateName(o.state), o.output ? 1 : 0, faultCodeName(o.fault),
                o.locked ? 1 : 0, o.otherResult ? 1 : 0);
  return buf;
}

Outcome snapshotOf(Fixture& f, bool otherResult) {
  return Outcome{f.sm.state(), f.wave.active.load(), f.sm.activeFault(), f.sm.isFaultLocked(),
                 otherResult};
}

using Setup = std::function<void(Fixture&)>;
using Action = std::function<void(Fixture&)>;          // LaserTask side
using Other = std::function<bool(Fixture&)>;           // BleCtrl side, returns its result

struct Scenario {
  const char* name;
  Setup setup;
  Action laser;
  Other ble;
};

struct Finding {
  std::string scenario;
  int point;
  int points;
  std::string got;
  std::string serialA;
  std::string serialB;
  bool gateBroken;
};

int g_points = 0;
std::vector<Finding> g_findings;

void runScenario(const Scenario& s) {
  Fixture serialA;  // LaserTask call, then BleCtrl call
  s.setup(serialA);
  s.laser(serialA);
  const Outcome a = snapshotOf(serialA, s.ble(serialA));

  Fixture serialB;  // BleCtrl call, then LaserTask call
  s.setup(serialB);
  const bool bResult = s.ble(serialB);
  s.laser(serialB);
  const Outcome b = snapshotOf(serialB, bResult);

  int points = 0;
  {
    Fixture probe;
    s.setup(probe);
    g_callout = [&points] { ++points; };
    s.laser(probe);
    g_callout = nullptr;
  }

  int bad = 0;
  for (int n = 1; n <= points; ++n) {
    Fixture f;
    s.setup(f);
    int countdown = n;
    bool armed = true;
    bool fired = false;
    bool blocked = false;
    bool result = false;
    g_callout = [&] {
      if (!armed || --countdown != 0) return;
      armed = false;  // the preempting call itself is not interrupted
      fired = true;
      if (g_fakeMutexDepth > 0) {
        blocked = true;  // BleCtrl waits for the state-machine lock
        return;
      }
      result = s.ble(f);
    };
    g_onFakeMutexReleased = [&] {
      if (!blocked) return;
      blocked = false;
      result = s.ble(f);
    };
    s.laser(f);
    g_callout = nullptr;
    g_onFakeMutexReleased = nullptr;
    if (!fired) continue;
    ++g_points;
    const Outcome got = snapshotOf(f, result);
    const bool gateBroken = got.output != (got.state == TopState::RUNNING);
    if (got == a || got == b) {
      if (!gateBroken) continue;
    }
    ++bad;
    g_findings.push_back({s.name, n, points, describe(got), describe(a), describe(b), gateBroken});
  }
  std::printf("%-4s %s (%d preemption points, %d non-serial results)\n", bad ? "FIND" : "OK",
              s.name, points, bad);
}

void setupRunning(Fixture& f) { f.startRunning(); }

void setupArmed(Fixture& f) { f.userReady(); }

// Production path: LaserModule::handleFallStopCandidate calls handleFallSuspected().
void fall(Fixture& f) { f.sm.handleFallSuspected(VerificationStopSource::BASELINE_MAIN_LOGIC); }

void setupRunningFallOff(Fixture& f) {
  f.startRunning();
  f.sm.setFallStopEnabled(false);
}

bool start(Fixture& f) {
  FaultCode reason = FaultCode::NONE;
  return f.sm.requestStart(reason);
}

bool stop(Fixture& f) {
  f.sm.requestStop();
  return true;
}

int runInterleaving() {
  const std::vector<Scenario> scenarios = {
      {"RUNNING: user leaves  vs  WAVE:START", setupRunning,
       [](Fixture& f) { f.measurement.userPresent = false; f.sm.onUserOff(); }, start},
      {"RUNNING: user leaves  vs  WAVE:STOP", setupRunning,
       [](Fixture& f) { f.measurement.userPresent = false; f.sm.onUserOff(); }, stop},
      {"RUNNING: user leaves  vs  leave protection off", setupRunning,
       [](Fixture& f) { f.measurement.userPresent = false; f.sm.onUserOff(); },
       [](Fixture& f) { f.sm.setLeaveStopEnabled(false); return true; }},
      {"RUNNING: user leaves  vs  BLE disconnect", setupRunning,
       [](Fixture& f) { f.measurement.userPresent = false; f.sm.onUserOff(); },
       [](Fixture& f) { f.sm.onBleDisconnected(); return true; }},
      {"RUNNING: suspected fall  vs  WAVE:START", setupRunning, fall, start},
      {"RUNNING: suspected fall  vs  WAVE:STOP", setupRunning, fall, stop},
      {"RUNNING: suspected fall  vs  fall protection off", setupRunning, fall,
       [](Fixture& f) { f.sm.setFallStopEnabled(false); return true; }},
      {"RUNNING (fall protection off): suspected fall  vs  fall protection on", setupRunningFallOff, fall,
       [](Fixture& f) { f.sm.setFallStopEnabled(true); return true; }},
      {"RUNNING: sensor unhealthy  vs  WAVE:STOP", setupRunning,
       [](Fixture& f) { f.sm.setSensorHealthy(false); }, stop},
      {"RUNNING: configuration fault stop  vs  WAVE:START", setupRunning,
       [](Fixture& f) { f.measurement.configValid = false; f.sm.stopForConfigurationFault(); }, start},
      {"ARMED: start_ready lost  vs  WAVE:START", setupArmed,
       [](Fixture& f) { f.sm.setStartReadiness(false, 0.0f); }, start},
      {"ARMED: user presence lost  vs  WAVE:START", setupArmed,
       [](Fixture& f) { f.measurement.userPresent = false; f.sm.setRuntimeReady(false); }, start},
      {"ARMED: user leaves (not running)  vs  WAVE:START", setupArmed,
       [](Fixture& f) { f.measurement.userPresent = false; f.sm.onUserOff(); }, start},
      {"IDLE: start_ready gained  vs  WAVE:START",
       [](Fixture& f) {
         f.measurement.userPresent = true;
         f.measurement.baseline = true;
         f.sm.setRuntimeReady(true);
       },
       [](Fixture& f) { f.sm.setStartReadiness(true, 60.0f); }, start},
  };

  std::printf("== Part 1: interleaving at collaborator calls ==\n");
  for (const Scenario& s : scenarios) runScenario(s);
  std::printf("\n%d interleavings checked, %zu produced a result no serial order produces\n",
              g_points, g_findings.size());
  for (const Finding& x : g_findings) {
    std::printf("\n[%s] preempted at point %d/%d%s\n  got:      %s\n  serial L>B: %s\n  serial B>L: %s\n",
                x.scenario.c_str(), x.point, x.points,
                x.gateBroken ? "  ** output on/off does not match RUNNING **" : "",
                x.got.c_str(), x.serialA.c_str(), x.serialB.c_str());
  }
  return g_findings.empty() ? 0 : 1;
}

int runStress() {
  std::printf("== Part 2: two-thread stress (run under ThreadSanitizer) ==\n");
  Fixture f;
  f.userReady();
  std::atomic<bool> go{false};
  constexpr int kIterations = 20000;

  std::thread laser([&] {
    while (!go) {}
    for (int i = 0; i < kIterations; ++i) {
      switch (i % 6) {
        case 0: f.sm.setRuntimeReady(true); break;
        case 1: f.sm.setStartReadiness(true, 60.0f); break;
        case 2: f.sm.onUserOff(); break;
        case 3: f.sm.setSensorHealthy(i % 12 != 3); break;
        case 4: f.sm.onWeightSample(60.0f); break;
        case 5: if (i % 60 == 5) fall(f); break;
      }
    }
  });
  std::thread ble([&] {
    while (!go) {}
    for (int i = 0; i < kIterations; ++i) {
      switch (i % 5) {
        case 0: start(f); break;
        case 1: stop(f); break;
        case 2: (void)f.sm.snapshot(); break;
        case 3: f.sm.setLeaveStopEnabled(i % 10 != 3); break;
        case 4: if (i % 50 == 4) { f.sm.onBleDisconnected(); f.sm.onBleConnected(); } break;
      }
    }
  });
  go = true;
  laser.join();
  ble.join();
  std::printf("stress finished: state=%s output=%d\n", topStateName(f.sm.state()),
              f.wave.active.load() ? 1 : 0);
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc > 1 && std::strcmp(argv[1], "--stress") == 0) return runStress();
  return runInterleaving();
}
