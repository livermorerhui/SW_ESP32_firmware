#!/usr/bin/env python3
"""Characterisation tests for CommandDecoder (every CmdType, plus edge cases).

These pin the CURRENT parse result of every BLE command family, including the
legacy F/I/E fallback and its known quirks, so a later rewrite of the parser
(docs/progress_firmware_docs_architecture.md, R7) cannot change what an
existing APP command means without a test failing. A case marked QUIRK records
present behaviour that is not a contract; changing it is allowed only together
with an explicit protocol note.

The production CommandDecoder.cpp / ProtocolSupport.cpp are compiled
unchanged against the Arduino stub shared with run_evaluator_unit_tests.py.
"""

from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
from run_evaluator_unit_tests import ARDUINO_STUB  # noqa: E402

TEST_MAIN = r"""
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>

#include "core/CommandDecoder.h"

static int g_checks = 0;
static int g_failures = 0;

static const char* typeName(CmdType t) {
  switch (t) {
#define N(x) case CmdType::x: return #x;
    N(CAP_QUERY) N(DEVICE_IDENTITY_QUERY) N(DEVICE_SECURITY_QUERY) N(DEVICE_GET_CONFIG)
    N(DEVICE_SET_PROFILE_CONFIG) N(DEVICE_SET_CONFIG) N(DEGRADED_START_SET) N(WAVE_SET)
    N(WAVE_START) N(WAVE_STOP) N(AUDIO_CUE) N(SCALE_ZERO) N(CAL_ZERO) N(SCALE_CAL)
    N(CAL_CAPTURE) N(CAL_GET_MODEL) N(CAL_SET_MODEL) N(EMPTY_DISTANCE_GET)
    N(EMPTY_DISTANCE_SET_CURRENT) N(EMPTY_DISTANCE_SET) N(EMPTY_DISTANCE_CLEAR)
    N(CAL_CLEAR_WEIGHT_MODEL) N(FALL_STOP_SET) N(LEAVE_PROTECTION_SET)
    N(MOTION_SAMPLING_MODE_SET) N(STREAM_SET) N(LEGACY_FIE)
    N(DEVICE_INFO_QUERY) N(DEVICE_MODEL_QUERY) N(DEVICE_SET_MODEL) N(DEVICE_RESET_MODEL)
#undef N
  }
  return "?";
}

static bool near(float a, float b) { return std::fabs(a - b) < 1e-4f; }

using Check = std::function<bool(const Command&)>;

// Expect a successful parse with the given type and field check.
static void ok(const char* input, CmdType type, Check check = nullptr) {
  ++g_checks;
  Command c{};
  String err;
  const bool parsed = CommandDecoder::decode(String(input), c, err);
  if (!parsed || c.type != type || (check && !check(c))) {
    ++g_failures;
    std::printf("FAIL ok  \"%s\": parsed=%d type=%s err=%s (want %s)\n", input, parsed ? 1 : 0,
                typeName(c.type), err.c_str(), typeName(type));
  }
}

// Expect a rejected parse with exactly this error text.
static void bad(const char* input, const char* error) {
  ++g_checks;
  Command c{};
  String err;
  const bool parsed = CommandDecoder::decode(String(input), c, err);
  if (parsed || !(err == error)) {
    ++g_failures;
    std::printf("FAIL bad \"%s\": parsed=%d type=%s err=%s (want %s)\n", input, parsed ? 1 : 0,
                typeName(c.type), err.c_str(), error);
  }
}

int main() {
  // ---- queries and fixed words ----
  ok("CAP?", CmdType::CAP_QUERY);
  ok("  cap?  ", CmdType::CAP_QUERY);
  ok("DEVICE:IDENTITY?", CmdType::DEVICE_IDENTITY_QUERY);
  ok("DEVICE:SECURITY?", CmdType::DEVICE_SECURITY_QUERY);
  ok("DEVICE:GET_CONFIG", CmdType::DEVICE_GET_CONFIG);
  bad("DEVICE:GET_CONFIG x=1", "DEVICE_CONFIG op=GET reason=INVALID_PARAM");
  ok("WAVE:START", CmdType::WAVE_START);
  ok("wave:stop", CmdType::WAVE_STOP);
  ok("SCALE:ZERO", CmdType::SCALE_ZERO);
  ok("ZERO", CmdType::SCALE_ZERO);
  ok("CAL:ZERO", CmdType::CAL_ZERO);
  ok("CAL:GET_MODEL", CmdType::CAL_GET_MODEL);
  ok("CAL:CLEAR_WEIGHT_MODEL", CmdType::CAL_CLEAR_WEIGHT_MODEL);
  ok("EMPTY:GET", CmdType::EMPTY_DISTANCE_GET);
  ok("EMPTY:CLEAR", CmdType::EMPTY_DISTANCE_CLEAR);
  ok("EMPTY:SET_CURRENT", CmdType::EMPTY_DISTANCE_SET_CURRENT);
  bad("EMPTY:SET_CURRENT distance_mm=1", "INVALID_PARAM");
  bad("", "EMPTY");
  bad("   ", "EMPTY");
  bad("HELLO", "UNKNOWN_CMD");

  // ---- 1.1.5 model read / repair ----
  ok("DEVICE:INFO?", CmdType::DEVICE_INFO_QUERY);
  ok("DEVICE:MODEL?", CmdType::DEVICE_MODEL_QUERY);
  ok("DEVICE:RESET_MODEL", CmdType::DEVICE_RESET_MODEL);
  ok("DEVICE:SET_MODEL platform_model=PLUS", CmdType::DEVICE_SET_MODEL,
     [](const Command& c) { return c.modelTarget == PlatformModel::PLUS; });
  ok("DEVICE:SET_MODEL platform_model=BASE", CmdType::DEVICE_SET_MODEL,
     [](const Command& c) { return c.modelTarget == PlatformModel::BASE; });
  bad("DEVICE:SET_MODEL platform_model=PRO", "DEVICE_MODEL op=SET reason=INVALID_PARAM");
  bad("DEVICE:SET_MODEL", "DEVICE_MODEL op=SET reason=INVALID_PARAM");
  bad("DEVICE:SET_MODEL platform_model=BASE,platform_model=PLUS",
      "DEVICE_MODEL op=SET reason=INVALID_PARAM");
  bad("DEVICE:RESET_MODEL platform_model=PLUS", "DEVICE_MODEL op=RESET reason=INVALID_PARAM");
  bad("DEVICE:MODEL? 1", "DEVICE_MODEL op=GET reason=INVALID_PARAM");

  // ---- device configuration ----
  ok("DEVICE:SET_CONFIG platform_model=PLUS,sensor_profile=J100_485",
     CmdType::DEVICE_SET_PROFILE_CONFIG, [](const Command& c) {
       return c.deviceProfileConfig.platformModel == PlatformModel::PLUS &&
              c.deviceProfileConfig.sensorProfile == SensorProfileId::J100_485;
     });
  ok("DEVICE:SET_CONFIG platform_model=BASE,sensor_profile=NONE",
     CmdType::DEVICE_SET_PROFILE_CONFIG, [](const Command& c) {
       return c.deviceProfileConfig.platformModel == PlatformModel::BASE &&
              c.deviceProfileConfig.sensorProfile == SensorProfileId::NONE;
     });
  ok("DEVICE:SET_CONFIG platform_model=PLUS,sensor_profile=CYD3S1612_IIC",
     CmdType::DEVICE_SET_PROFILE_CONFIG, [](const Command& c) {
       return c.deviceProfileConfig.sensorProfile == SensorProfileId::CYD3S1612_IIC;
     });
  bad("DEVICE:SET_CONFIG platform_model=BASE,sensor_profile=J100_485",
      "DEVICE_CONFIG op=SET reason=INVALID_COMBINATION");
  bad("DEVICE:SET_CONFIG platform_model=PRO,sensor_profile=NONE",
      "DEVICE_CONFIG op=SET reason=UNSUPPORTED_MODEL");
  bad("DEVICE:SET_CONFIG platform_model=PLUS,sensor_profile=LIDAR",
      "DEVICE_CONFIG op=SET reason=UNSUPPORTED_PROFILE");
  bad("DEVICE:SET_CONFIG platform_model=PLUS,sensor_profile=NONE,sensor_profile=NONE",
      "DEVICE_CONFIG op=SET reason=INVALID_PARAM");
  bad("DEVICE:SET_CONFIG sensor_profile=NONE", "DEVICE_CONFIG op=SET reason=INVALID_PARAM");
  // Legacy configuration command: never selects a sensor profile.
  ok("DEVICE:SET_CONFIG platform_model=PLUS,laser_installed=1", CmdType::DEVICE_SET_CONFIG,
     [](const Command& c) {
       return c.deviceConfig.platformModel == PlatformModel::PLUS && c.deviceConfig.laserInstalled;
     });
  ok("DEVICE:SET_CONFIG model=BASE laser=false", CmdType::DEVICE_SET_CONFIG,
     [](const Command& c) {
       return c.deviceConfig.platformModel == PlatformModel::BASE && !c.deviceConfig.laserInstalled;
     });
  bad("DEVICE:SET_CONFIG platform_model=PLUS", "INVALID_PARAM");

  // ---- wave ----
  ok("WAVE:SET f=40.5,i=80", CmdType::WAVE_SET,
     [](const Command& c) { return near(c.wave.freqHz, 40.5f) && c.wave.intensity == 80; });
  ok("WAVE:SET freq=12.25 amp=30", CmdType::WAVE_SET,
     [](const Command& c) { return near(c.wave.freqHz, 12.25f) && c.wave.intensity == 30; });
  ok("WAVE:SET i=0,f=0", CmdType::WAVE_SET,
     [](const Command& c) { return near(c.wave.freqHz, 0.0f) && c.wave.intensity == 0; });
  ok("WAVE:SET f=50,i=120", CmdType::WAVE_SET);
  bad("WAVE:SET f=50.1,i=80", "INVALID_PARAM");
  bad("WAVE:SET f=40,i=121", "INVALID_PARAM");
  bad("WAVE:SET f=40", "INVALID_PARAM");
  bad("WAVE:SET f=abc,i=80", "INVALID_PARAM");
  ok("AUDIO:CUE id=CONNECT", CmdType::AUDIO_CUE,
     [](const Command& c) { return c.audioCue.id == AudioCueId::CONNECT; });
  ok("AUDIO:CUE id=disconnect", CmdType::AUDIO_CUE,
     [](const Command& c) { return c.audioCue.id == AudioCueId::DISCONNECT; });
  bad("AUDIO:CUE", "INVALID_PARAM");
  bad("AUDIO:CUE id=BEEP", "INVALID_PARAM");

  // ---- calibration and empty distance ----
  ok("SCALE:CAL z=1.5 k=2.25", CmdType::SCALE_CAL,
     [](const Command& c) { return near(c.p1, 1.5f) && near(c.p2, 2.25f); });
  bad("SCALE:CAL z=1.5", "INVALID_PARAM");
  ok("SET_PS:1.5,2.25", CmdType::SCALE_CAL,
     [](const Command& c) { return near(c.p1, 1.5f) && near(c.p2, 2.25f); });
  bad("SET_PS:1.5", "INVALID_PARAM");
  ok("CAL:CAPTURE w=60.5", CmdType::CAL_CAPTURE,
     [](const Command& c) { return near(c.capture.referenceWeightKg, 60.5f); });
  ok("CAL:CAPTURE ref=70", CmdType::CAL_CAPTURE,
     [](const Command& c) { return near(c.capture.referenceWeightKg, 70.0f); });
  bad("CAL:CAPTURE", "INVALID_PARAM");
  ok("CAL:SET_MODEL type=LINEAR,ref=1.0,c0=0.5,c1=1.5,c2=0", CmdType::CAL_SET_MODEL,
     [](const Command& c) {
       return c.model.type == 1 && near(c.model.referenceDistance, 1.0f) &&
              near(c.model.coefficients[0], 0.5f) && near(c.model.coefficients[1], 1.5f) &&
              near(c.model.coefficients[2], 0.0f);
     });
  ok("CAL:SET_MODEL type=2,ref=1,c0=1,c1=2,c2=3", CmdType::CAL_SET_MODEL,
     [](const Command& c) { return c.model.type == 2 && near(c.model.coefficients[2], 3.0f); });
  bad("CAL:SET_MODEL type=CUBIC,ref=1,c0=1,c1=2,c2=3", "INVALID_PARAM");
  bad("CAL:SET_MODEL type=1,ref=1,c0=1,c1=2", "INVALID_PARAM");
  ok("EMPTY:SET distance_mm=112.55", CmdType::EMPTY_DISTANCE_SET,
     [](const Command& c) { return near(c.emptyDistance.distanceMm, 112.55f); });
  bad("EMPTY:SET", "INVALID_PARAM");

  // ---- protection, sampling, stream ----
  ok("DEBUG:FALL_STOP enabled=0", CmdType::FALL_STOP_SET,
     [](const Command& c) { return !c.fallStop.enabled; });
  ok("DEBUG:FALL_STOP mode=enabled", CmdType::FALL_STOP_SET,
     [](const Command& c) { return c.fallStop.enabled; });
  bad("DEBUG:FALL_STOP", "INVALID_PARAM");
  ok("SAFETY:LEAVE_PROTECTION enabled=off", CmdType::LEAVE_PROTECTION_SET,
     [](const Command& c) { return !c.leaveProtection.enabled; });
  ok("DEBUG:LEAVE_STOP enabled=1", CmdType::LEAVE_PROTECTION_SET,
     [](const Command& c) { return c.leaveProtection.enabled; });
  ok("DEBUG:MOTION_SAMPLING enabled=true", CmdType::MOTION_SAMPLING_MODE_SET,
     [](const Command& c) { return c.motionSamplingMode.enabled; });
  bad("DEBUG:MOTION_SAMPLING enabled=maybe", "INVALID_PARAM");
  ok("DEBUG:DEGRADED_START enabled=true", CmdType::DEGRADED_START_SET,
     [](const Command& c) { return c.degradedStart.enabled; });
  ok("STREAM:SET enabled=1,rate_hz=20", CmdType::STREAM_SET,
     [](const Command& c) { return c.streamSubscription.enabled && c.streamSubscription.rateHz == 20; });
  ok("STREAM:SET enabled=0", CmdType::STREAM_SET,
     [](const Command& c) { return !c.streamSubscription.enabled && c.streamSubscription.rateHz == 10; });
  ok("STREAM:SET mode=on hz=5", CmdType::STREAM_SET,
     [](const Command& c) { return c.streamSubscription.enabled && c.streamSubscription.rateHz == 5; });
  bad("STREAM:SET enabled=1,rate_hz=21", "INVALID_PARAM");
  bad("STREAM:SET enabled=1,rate_hz=0", "INVALID_PARAM");
  bad("STREAM:SET rate_hz=10", "INVALID_PARAM");

  // ---- legacy F/I/E ----
  ok("F:40,I:90,E:1", CmdType::LEGACY_FIE, [](const Command& c) {
    return near(c.wave.freqHz, 40.0f) && c.wave.intensity == 90 && c.wave.hasEnable &&
           c.wave.enable;
  });
  ok("I:50", CmdType::LEGACY_FIE, [](const Command& c) {
    return c.wave.freqHz < 0 && c.wave.intensity == 50 && !c.wave.hasEnable;
  });
  ok("E:0", CmdType::LEGACY_FIE, [](const Command& c) {
    return c.wave.freqHz < 0 && c.wave.intensity < 0 && c.wave.hasEnable && !c.wave.enable;
  });
  bad("F:abc", "INVALID_PARAM");
  // QUIRK: the legacy fallback matches "F:", "I:" or "E:" anywhere, so an
  // unknown command containing one of them is reported as INVALID_PARAM, not
  // UNKNOWN_CMD. DEVICE:GET_CONFIG is safe only because it is matched first.
  bad("DEVICE:FOO", "INVALID_PARAM");
  bad("WAVE:STARTX", "INVALID_PARAM");
  // QUIRK: ...and one that happens to end in a valid E:<int> parses as legacy.
  ok("XE:1", CmdType::LEGACY_FIE,
     [](const Command& c) { return c.wave.hasEnable && c.wave.enable; });

  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  if (g_failures) return 1;
  std::printf("command decoder characterisation tests passed\n");
  return 0;
}
"""


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="sw_decoder_tests_") as temp_dir:
        temp = Path(temp_dir)
        (temp / "Arduino.h").write_text(ARDUINO_STUB, encoding="utf-8")
        main_cpp = temp / "decoder_tests.cpp"
        main_cpp.write_text(TEST_MAIN, encoding="utf-8")
        binary = temp / "decoder_tests"
        subprocess.run(
            ["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
             '-DFW_VER="SW-ESP32-0.0.0"', '-DFW_BUILD_ID="host-decoder-test"',
             "-I", str(temp), "-I", str(ROOT / "src"),
             str(main_cpp),
             str(ROOT / "src/core/CommandDecoder.cpp"),
             str(ROOT / "src/core/ProtocolSupport.cpp"),
             "-o", str(binary)],
            check=True, cwd=ROOT,
        )
        return subprocess.run([str(binary)], cwd=ROOT).returncode


if __name__ == "__main__":
    sys.exit(main())
