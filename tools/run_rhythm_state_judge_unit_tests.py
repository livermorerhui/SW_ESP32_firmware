#!/usr/bin/env python3
"""Host tests for RhythmStateJudge (danger stop and fall candidate decisions).

RhythmStateJudge decides when LaserModule should ask SystemStateMachine for a
danger stop (shouldStopByDanger) or report a suspected fall
(formalEventCandidate). The production RhythmStateJudge.cpp is compiled
unchanged with default RhythmStateJudgeParams; timings and thresholds below
are derived from src/config/RhythmStateConfig.h, not invented.
"""

from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
from run_evaluator_unit_tests import ARDUINO_STUB  # noqa: E402

TEST_MAIN = r"""
#include <cstdio>
#include <cstring>

#include "modules/laser/RhythmStateJudge.h"

static int g_checks = 0;
static int g_failures = 0;
static const char* g_case = "";

#define CHECK(cond)                                                     \
  do {                                                                  \
    ++g_checks;                                                         \
    if (!(cond)) {                                                      \
      ++g_failures;                                                     \
      std::printf("FAIL [%s] line %d: %s\n", g_case, __LINE__, #cond);  \
    }                                                                   \
  } while (0)

// Weight mode, baseline 60 kg at distance 10 (runtime units), 100 ms samples.
struct Rig {
  RhythmStateJudge judge;
  uint32_t now = 1000;
  explicit Rig(bool baseline = true) {
    judge.configure(RhythmStateJudgeParams{});
    judge.reset("test");
    if (baseline) judge.refreshBaselineFromStable(10.0f, 60.0f, now);
  }
  const RhythmStateUpdateResult& feed(float weightKg, float distance = 10.0f,
                                      TopState state = TopState::RUNNING,
                                      bool present = true, bool valid = true,
                                      bool useDistance = false,
                                      const RhythmDistanceBands* bands = nullptr) {
    now += 100;
    RhythmStateJudgeInput in{};
    if (bands) in.applyDistanceBands(*bands);
    in.nowMs = now;
    in.weightKg = weightKg;
    in.distance = distance;
    in.sampleValid = valid;
    in.userPresent = present;
    in.topState = state;
    in.useDistance = useDistance;
    return judge.update(in);
  }
};

int main() {
  {
    g_case = "no baseline stays pending";
    Rig r(false);
    const auto& out = r.feed(30.0f);
    CHECK(out.status == RhythmStateStatus::BASELINE_PENDING);
    CHECK(!out.shouldStopByDanger);
  }
  {
    g_case = "steady weight is normal";
    Rig r;
    bool stopped = false;
    for (int i = 0; i < 30; ++i) stopped |= r.feed(60.0f).shouldStopByDanger;
    CHECK(r.judge.lastResult().status == RhythmStateStatus::NORMAL);
    CHECK(!stopped);
  }
  {
    g_case = "not running or not present is never evaluated";
    Rig r;
    CHECK(r.feed(20.0f, 10.0f, TopState::ARMED).status == RhythmStateStatus::NORMAL);
    CHECK(std::strcmp(r.judge.lastResult().reason, "baseline_ready_idle") == 0);
    CHECK(r.feed(20.0f, 10.0f, TopState::RUNNING, false).status == RhythmStateStatus::NORMAL);
    CHECK(std::strcmp(r.judge.lastResult().reason, "user_not_present") == 0);
  }
  {
    g_case = "ratio beyond danger band stops after dangerHoldTimeMs (700 ms)";
    Rig r;
    // 30 kg against a 60 kg baseline: ratio 0.5 > 0.28.
    for (int i = 0; i < 7; ++i) {
      const auto& out = r.feed(30.0f);
      CHECK(out.status == RhythmStateStatus::DANGER);
      CHECK(!out.shouldStopByDanger);
    }
    const auto& stop = r.feed(30.0f);  // 700 ms after danger began
    CHECK(stop.shouldStopByDanger);
    CHECK(stop.status == RhythmStateStatus::STOPPED_BY_DANGER);
    CHECK(stop.stopReason && std::strcmp(stop.stopReason, "RATIO_EXCEEDS_DANGER_BAND_HOLD") == 0);
    // The stop request is a one-shot; the state stays latched.
    const auto& after = r.feed(60.0f);
    CHECK(!after.shouldStopByDanger);
    CHECK(after.status == RhythmStateStatus::STOPPED_BY_DANGER);
    // A new stable baseline releases the latch.
    r.judge.refreshBaselineFromStable(10.0f, 60.0f, r.now);
    CHECK(r.feed(60.0f).status == RhythmStateStatus::NORMAL);
  }
  {
    g_case = "abnormal that recovers within 1500 ms does not stop";
    Rig r;
    bool stopped = false;
    // 48 kg: ratio 0.20, between safe (0.16) and danger (0.28).
    for (int i = 0; i < 10; ++i) {
      const auto& out = r.feed(48.0f);
      stopped |= out.shouldStopByDanger;
      CHECK(out.status == RhythmStateStatus::ABNORMAL_RECOVERABLE);
    }
    for (int i = 0; i < 12; ++i) stopped |= r.feed(60.0f).shouldStopByDanger;
    CHECK(!stopped);
    CHECK(r.judge.lastResult().status == RhythmStateStatus::NORMAL);
  }
  {
    g_case = "abnormal that persists becomes danger and stops";
    Rig r;
    RhythmStateStatus at1500 = RhythmStateStatus::NORMAL;
    RhythmStateStatus at1600 = RhythmStateStatus::NORMAL;
    bool stoppedEarly = false;
    for (int i = 1; i <= 23; ++i) {  // sample i is (i-1)*100 ms after the first
      const auto& out = r.feed(48.0f);
      if (i == 16) at1500 = out.status;
      if (i == 17) at1600 = out.status;
      stoppedEarly |= out.shouldStopByDanger;
    }
    CHECK(at1500 == RhythmStateStatus::ABNORMAL_RECOVERABLE);
    CHECK(at1600 == RhythmStateStatus::DANGER_CANDIDATE);
    CHECK(!stoppedEarly);
    const auto& stop = r.feed(48.0f);  // sample 24: 700 ms after the candidate began
    CHECK(stop.shouldStopByDanger);
    CHECK(stop.stopReason &&
          std::strcmp(stop.stopReason, "ABNORMAL_UNRECOVERED_HOLD_TIMEOUT") == 0);
  }
  {
    g_case = "fast sustained drop raises a fall candidate after the hold sample";
    Rig r;
    r.feed(60.0f, 10.0f);
    // -50 kg/s for three samples, 15 kg and 1.5 distance units in total.
    CHECK(!r.feed(55.0f, 9.5f).formalEventCandidate);
    CHECK(!r.feed(50.0f, 9.0f).formalEventCandidate);
    CHECK(!r.feed(45.0f, 8.5f).formalEventCandidate);
    CHECK(r.feed(45.0f, 8.5f).formalEventCandidate);
  }
  {
    g_case = "drop that rebounds before the hold sample is not a fall";
    Rig r;
    r.feed(60.0f, 10.0f);
    r.feed(55.0f, 9.5f);
    r.feed(50.0f, 9.0f);
    r.feed(45.0f, 8.5f);
    CHECK(!r.feed(60.0f, 10.0f).formalEventCandidate);
  }
  {
    g_case = "two fast samples are not enough (confirmSamples = 3)";
    Rig r;
    r.feed(60.0f, 10.0f);
    r.feed(52.0f, 9.2f);
    r.feed(44.0f, 8.4f);
    CHECK(!r.feed(44.0f, 8.4f).formalEventCandidate);
  }
  {
    g_case = "an invalid sample clears a pending fall";
    Rig r;
    r.feed(60.0f, 10.0f);
    r.feed(55.0f, 9.5f);
    r.feed(50.0f, 9.0f);
    r.feed(45.0f, 8.5f);
    r.feed(45.0f, 8.5f, TopState::RUNNING, true, false);
    CHECK(!r.feed(45.0f, 8.5f).formalEventCandidate);
  }
  {
    g_case = "falls are not tracked outside RUNNING";
    Rig r;
    bool candidate = false;
    r.feed(60.0f, 10.0f, TopState::ARMED);
    candidate |= r.feed(55.0f, 9.5f, TopState::ARMED).formalEventCandidate;
    candidate |= r.feed(50.0f, 9.0f, TopState::ARMED).formalEventCandidate;
    candidate |= r.feed(45.0f, 8.5f, TopState::ARMED).formalEventCandidate;
    candidate |= r.feed(45.0f, 8.5f, TopState::ARMED).formalEventCandidate;
    CHECK(!candidate);
  }
  {
    g_case = "distance mode uses the absolute distance bands";
    Rig r;
    // Default distanceDangerBand 0.03: a 0.05 offset is danger.
    for (int i = 0; i < 7; ++i) {
      const auto& out = r.feed(60.0f, 10.05f, TopState::RUNNING, true, true, true);
      CHECK(out.status == RhythmStateStatus::DANGER);
      CHECK(!out.shouldStopByDanger);
    }
    CHECK(r.feed(60.0f, 10.05f, TopState::RUNNING, true, true, true).shouldStopByDanger);
    Rig calm;
    bool stopped = false;
    for (int i = 0; i < 20; ++i) {
      stopped |= calm.feed(60.0f, 10.005f, TopState::RUNNING, true, true, true).shouldStopByDanger;
    }
    CHECK(!stopped);
    CHECK(calm.judge.lastResult().status == RhythmStateStatus::NORMAL);
  }
  {
    g_case = "input defaults equal the production J100 bands";
    const RhythmStateJudgeInput in{};
    CHECK(in.distanceSafeBand == kRhythmDistanceBandsJ100.safeBand);
    CHECK(in.distanceDangerBand == kRhythmDistanceBandsJ100.dangerBand);
    CHECK(in.distanceAdvisoryBand == kRhythmDistanceBandsJ100.advisoryBand);
    CHECK(in.distanceNearDangerBand == kRhythmDistanceBandsJ100.nearDangerBand);
    CHECK(in.distanceFallRateThreshold == kRhythmDistanceBandsJ100.fallRateThreshold);
    CHECK(in.distanceMinimumCumulativeDrop == kRhythmDistanceBandsJ100.minimumCumulativeDrop);
  }
  {
    g_case = "CYD3S1612 bands: J100 danger offset is normal, 0.35 offset stops";
    const RhythmDistanceBands& cyd = kRhythmDistanceBandsCyd3s1612;
    Rig calm;
    bool stopped = false;
    for (int i = 0; i < 20; ++i) {
      stopped |= calm.feed(60.0f, 10.05f, TopState::RUNNING, true, true, true, &cyd).shouldStopByDanger;
    }
    CHECK(!stopped);
    CHECK(calm.judge.lastResult().status == RhythmStateStatus::NORMAL);
    Rig r;
    for (int i = 0; i < 7; ++i) {
      const auto& out = r.feed(60.0f, 10.35f, TopState::RUNNING, true, true, true, &cyd);
      CHECK(out.status == RhythmStateStatus::DANGER);
      CHECK(!out.shouldStopByDanger);
    }
    CHECK(r.feed(60.0f, 10.35f, TopState::RUNNING, true, true, true, &cyd).shouldStopByDanger);
  }
  {
    g_case = "J100 bands applied explicitly behave like the defaults";
    Rig r;
    for (int i = 0; i < 7; ++i) {
      CHECK(r.feed(60.0f, 10.05f, TopState::RUNNING, true, true, true, &kRhythmDistanceBandsJ100).status ==
            RhythmStateStatus::DANGER);
    }
    CHECK(r.feed(60.0f, 10.05f, TopState::RUNNING, true, true, true, &kRhythmDistanceBandsJ100).shouldStopByDanger);
  }

  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  if (g_failures) return 1;
  std::printf("rhythm state judge tests passed\n");
  return 0;
}
"""


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="sw_rhythm_tests_") as temp_dir:
        temp = Path(temp_dir)
        (temp / "Arduino.h").write_text(ARDUINO_STUB, encoding="utf-8")
        main_cpp = temp / "rhythm_tests.cpp"
        main_cpp.write_text(TEST_MAIN, encoding="utf-8")
        binary = temp / "rhythm_tests"
        subprocess.run(
            ["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
             "-I", str(temp), "-I", str(ROOT / "src"),
             str(main_cpp),
             str(ROOT / "src/modules/laser/RhythmStateJudge.cpp"),
             "-o", str(binary)],
            check=True, cwd=ROOT,
        )
        return subprocess.run([str(binary)], cwd=ROOT).returncode


if __name__ == "__main__":
    sys.exit(main())
