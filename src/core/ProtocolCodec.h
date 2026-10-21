#pragma once
#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "CommandBus.h"
#include "EventBus.h"
#include "PlatformSnapshot.h"
#include "config/GlobalConfig.h"
#include "core/VerboseSerial.h"

class ProtocolCodec {
public:
  static constexpr uint16_t kSingleNotifyBudgetMtu = 185;
  static constexpr uint16_t kSingleNotifyPayloadBudget = kSingleNotifyBudgetMtu - 3;
  static constexpr size_t kCapTruthPayloadBudgetBytes = kSingleNotifyPayloadBudget;
  static constexpr size_t kConnectSnapshotPayloadBudgetBytes = kSingleNotifyPayloadBudget;
  static constexpr uint8_t kStreamDefaultRateHz = 10;
  static constexpr uint8_t kStreamMinRateHz = 1;
  static constexpr uint8_t kStreamMaxRateHz = 20;

  static bool isSnapshotQuery(const String& in) {
    String s = in;
    s.trim();
    return s.equalsIgnoreCase("SNAPSHOT?");
  }

  static void logTruthPayloadBudgetWarningIfNeeded(const char* frameKind,
                                                   size_t framedLen,
                                                   size_t budgetBytes,
                                                   const String& payload) {
    if (framedLen <= budgetBytes) return;
    SW_VERBOSE_SERIAL_PRINTF(
        "[PROTO] warn=%s_budget_exceeded framed_len=%u budget=%u payload=%s\n",
        frameKind,
        static_cast<unsigned>(framedLen),
        static_cast<unsigned>(budgetBytes),
        payload.c_str());
  }

  static String encodeSnapshot(const PlatformSnapshot& snapshot) {
    String s;
    // Keep connect-time snapshot within a single BLE notify frame for the
    // common MTU=185 path. Startup/start-button truth must not depend on a
    // multi-fragment SNAPSHOT.
    s.reserve(160);
    s = "SNAPSHOT:";
    s += "top_state=";
    s += topStateName(snapshot.topState);
    s += " start_ready=";
    s += snapshot.startReady ? "1" : "0";
    s += " laser_available=";
    s += snapshot.laserAvailable ? "1" : "0";
    s += " measurement_health=";
    s += measurementHealthStateName(snapshot.measurementHealth);
    s += " degraded_start_available=";
    s += snapshot.degradedStartAvailable ? "1" : "0";
    s += " degraded_start_enabled=";
    s += snapshot.degradedStartEnabled ? "1" : "0";
    s += " leave_stop_enabled=";
    s += snapshot.leaveStopEnabled ? "1" : "0";
    logTruthPayloadBudgetWarningIfNeeded(
        "runtime_truth",
        s.length() + 1,
        kConnectSnapshotPayloadBudgetBytes,
        s);
    return s;
  }

  // 当前只做最小兼容增强，不改 stop/state owner，也不删 Demo 兼容链。
  // formal current branch 仍通过 Event.Fault.reason 识别关键停波语义，
  // 因此这里只在目标场景给 EVT:FAULT 追加 reason 文本，同时保留 numeric code
  // 作为前缀，避免误伤 Demo / legacy parser 现有对数字 fault 的依赖。
  // 这是一层兼容桥接，不代表最终 canonical 协议；后续统一治理应在
  // formal 正式切到 STOP/SAFETY/BASELINE owner 后再做。
  static const char* minimalCompatFaultReason(FaultCode code) {
    switch (code) {
      case FaultCode::USER_LEFT_PLATFORM:
        return "USER_LEFT_PLATFORM";
      case FaultCode::FALL_SUSPECTED:
        return "FALL_SUSPECTED";
      default:
        return nullptr;
    }
  }

  static bool parseStrictFloat(const String& raw, float& out) {
    if (raw.length() == 0) return false;

    char* end = nullptr;
    errno = 0;
    const float value = strtof(raw.c_str(), &end);
    if (end == raw.c_str() || *end != '\0' || errno == ERANGE || !isfinite(value)) {
      return false;
    }

    out = value;
    return true;
  }

  static bool parseStrictInt(const String& raw, int& out) {
    if (raw.length() == 0) return false;

    char* end = nullptr;
    errno = 0;
    const long value = strtol(raw.c_str(), &end, 10);
    if (end == raw.c_str() || *end != '\0' || errno == ERANGE) {
      return false;
    }
    if (value < INT_MIN || value > INT_MAX) {
      return false;
    }

    out = static_cast<int>(value);
    return true;
  }

  static bool containsAsciiIgnoreCase(const String& text, const char* needle) {
    if (!needle) return false;
    const size_t needleLen = strlen(needle);
    if (needleLen == 0 || needleLen > text.length()) return false;
    const char* haystack = text.c_str();
    for (size_t start = 0; start + needleLen <= text.length(); ++start) {
      size_t matched = 0;
      while (matched < needleLen &&
          tolower(static_cast<unsigned char>(haystack[start + matched])) ==
              tolower(static_cast<unsigned char>(needle[matched]))) {
        ++matched;
      }
      if (matched == needleLen) return true;
    }
    return false;
  }

  // 返回 true = 成功解析
  static bool parseCommand(const String& in, Command& out, String& err) {
    String s = in; s.trim();
    if (s.length() == 0) { err = "EMPTY"; return false; }

    auto readParam = [&](const String& key, String& valueOut) -> bool {
      int idx = s.indexOf(key);
      if (idx < 0) return false;
      int beg = idx + key.length();
      int end = s.length();

      int comma = s.indexOf(',', beg);
      if (comma >= 0 && comma < end) end = comma;
      int space = s.indexOf(' ', beg);
      if (space >= 0 && space < end) end = space;

      valueOut = s.substring(beg, end);
      valueOut.trim();
      return valueOut.length() > 0;
    };

    auto parseBoolValue = [&](const String& raw, bool& valueOut) -> bool {
      if (raw.equalsIgnoreCase("1") ||
          raw.equalsIgnoreCase("true") ||
          raw.equalsIgnoreCase("on") ||
          raw.equalsIgnoreCase("enable") ||
          raw.equalsIgnoreCase("enabled")) {
        valueOut = true;
        return true;
      }
      if (raw.equalsIgnoreCase("0") ||
          raw.equalsIgnoreCase("false") ||
          raw.equalsIgnoreCase("off") ||
          raw.equalsIgnoreCase("disable") ||
          raw.equalsIgnoreCase("disabled")) {
        valueOut = false;
        return true;
      }
      return false;
    };

    // CAP
    if (s.equalsIgnoreCase("CAP?")) { out.type = CmdType::CAP_QUERY; return true; }
    if (s.equalsIgnoreCase("DEVICE:IDENTITY?")) {
      out.type = CmdType::DEVICE_IDENTITY_QUERY;
      return true;
    }
    if (s.equalsIgnoreCase("DEVICE:SECURITY?")) {
      out.type = CmdType::DEVICE_SECURITY_QUERY;
      return true;
    }
    if (s.equalsIgnoreCase("AUTH:STATUS?")) {
      out.type = CmdType::AUTH_STATUS_QUERY;
      return true;
    }
    if (s.startsWith("AUTH:BEGIN")) {
      out.type = CmdType::AUTH_BEGIN;
      String transferId, total, grantVersion, sha256;
      if (!readParam("transfer_id=", transferId) ||
          !readParam("total=", total) ||
          !readParam("grant_version=", grantVersion) ||
          !readParam("sha256=", sha256)) {
        err = "INVALID_PARAM";
        return false;
      }
      int totalValue = 0;
      int grantVersionValue = 0;
      if (!parseStrictInt(total, totalValue) || totalValue <= 0 ||
          !parseStrictInt(grantVersion, grantVersionValue) || grantVersionValue <= 0 ||
          sha256.length() != 64) {
        err = "INVALID_PARAM";
        return false;
      }
      out.authorization.transferId = transferId;
      out.authorization.totalBytes = static_cast<uint32_t>(totalValue);
      out.authorization.grantVersion = static_cast<uint32_t>(grantVersionValue);
      out.authorization.sha256 = sha256;
      return true;
    }
    if (s.startsWith("AUTH:CHUNK")) {
      out.type = CmdType::AUTH_CHUNK;
      String transferId, index, data;
      if (!readParam("transfer_id=", transferId) ||
          !readParam("index=", index) || !readParam("data=", data)) {
        err = "INVALID_PARAM";
        return false;
      }
      int indexValue = 0;
      if (!parseStrictInt(index, indexValue) || indexValue < 0 ||
          data.length() == 0 || (data.length() % 2) != 0) {
        err = "INVALID_PARAM";
        return false;
      }
      out.authorization.transferId = transferId;
      out.authorization.chunkIndex = static_cast<uint32_t>(indexValue);
      out.authorization.dataHex = data;
      return true;
    }
    if (s.startsWith("AUTH:COMMIT")) {
      out.type = CmdType::AUTH_COMMIT;
      String transferId;
      if (!readParam("transfer_id=", transferId)) {
        err = "INVALID_PARAM";
        return false;
      }
      out.authorization.transferId = transferId;
      return true;
    }
    // Keep this exact query ahead of the legacy F/I/E substring parser below:
    // DEVICE:GET_CONFIG contains "E:" and would otherwise be mistaken for a
    // legacy wave command.
    if (s.equalsIgnoreCase("DEVICE:GET_CONFIG")) {
      out.type = CmdType::DEVICE_GET_CONFIG;
      return true;
    }
    if (s.startsWith("DEVICE:GET_CONFIG")) {
      err = "DEVICE_CONFIG op=GET reason=INVALID_PARAM";
      return false;
    }
    if (s.startsWith("DEVICE:SET_CONFIG ") &&
        containsAsciiIgnoreCase(s, "sensor_profile")) {
      // Profile-aware SET has exactly two named fields. The old SET parser
      // intentionally remains separate so laser_installed cannot act as an
      // implicit sensor selection. Reject duplicate/unknown fields instead of
      // allowing a misleading ACK after ignoring part of the request.
      const String prefix = "DEVICE:SET_CONFIG ";
      String params = s.substring(prefix.length());
      String modelRaw;
      String profileRaw;
      bool seenModel = false;
      bool seenProfile = false;
      int fieldCount = 0;

      while (params.length() > 0) {
        const int comma = params.indexOf(',');
        String field = (comma < 0) ? params : params.substring(0, comma);
        field.trim();
        if (field.length() == 0) {
          err = "DEVICE_CONFIG op=SET reason=INVALID_PARAM";
          return false;
        }
        if (field.startsWith("platform_model=")) {
          if (seenModel) {
            err = "DEVICE_CONFIG op=SET reason=INVALID_PARAM";
            return false;
          }
          modelRaw = field.substring(String("platform_model=").length());
          seenModel = true;
        } else if (field.startsWith("sensor_profile=")) {
          if (seenProfile) {
            err = "DEVICE_CONFIG op=SET reason=INVALID_PARAM";
            return false;
          }
          profileRaw = field.substring(String("sensor_profile=").length());
          seenProfile = true;
        } else {
          err = "DEVICE_CONFIG op=SET reason=INVALID_PARAM";
          return false;
        }
        ++fieldCount;
        if (comma < 0) break;
        params = params.substring(comma + 1);
        if (params.length() == 0) {
          err = "DEVICE_CONFIG op=SET reason=INVALID_PARAM";
          return false;
        }
      }

      if (fieldCount != 2 || !seenModel || !seenProfile ||
          modelRaw.length() == 0 || profileRaw.length() == 0) {
        err = "DEVICE_CONFIG op=SET reason=INVALID_PARAM";
        return false;
      }

      PlatformModel model = PlatformModel::BASE;
      if (!parsePlatformModel(modelRaw, model) ||
          (model != PlatformModel::BASE && model != PlatformModel::PLUS)) {
        err = "DEVICE_CONFIG op=SET reason=UNSUPPORTED_MODEL";
        return false;
      }

      SensorProfileId profile = SensorProfileId::NONE;
      if (!parseSensorProfile(profileRaw, profile)) {
        err = "DEVICE_CONFIG op=SET reason=UNSUPPORTED_PROFILE";
        return false;
      }

      if (model == PlatformModel::BASE && profile != SensorProfileId::NONE) {
        err = "DEVICE_CONFIG op=SET reason=INVALID_COMBINATION";
        return false;
      }
      out.type = CmdType::DEVICE_SET_PROFILE_CONFIG;
      out.deviceProfileConfig.platformModel = model;
      out.deviceProfileConfig.sensorProfile = profile;
      return true;
    }
    if (s.startsWith("DEVICE:SET_CONFIG")) {
      out.type = CmdType::DEVICE_SET_CONFIG;

      String modelStr, laserInstalledStr;
      bool hasModel = readParam("platform_model=", modelStr) || readParam("model=", modelStr);
      bool hasLaserInstalled =
          readParam("laser_installed=", laserInstalledStr) || readParam("laser=", laserInstalledStr);
      if (!hasModel || !hasLaserInstalled) {
        err = "INVALID_PARAM";
        return false;
      }

      PlatformModel platformModel = PlatformModel::PLUS;
      if (!parsePlatformModel(modelStr, platformModel)) {
        err = "INVALID_PARAM";
        return false;
      }

      bool laserInstalled = false;
      if (!parseBoolValue(laserInstalledStr, laserInstalled)) {
        err = "INVALID_PARAM";
        return false;
      }

      out.deviceConfig.platformModel = platformModel;
      out.deviceConfig.laserInstalled = laserInstalled;
      return true;
    }
    if (s.startsWith("DEBUG:DEGRADED_START")) {
      out.type = CmdType::DEGRADED_START_SET;

      String enabledStr;
      bool hasEnabled = readParam("enabled=", enabledStr) || readParam("mode=", enabledStr);
      if (!hasEnabled) { err = "INVALID_PARAM"; return false; }

      bool enabled = false;
      if (!parseBoolValue(enabledStr, enabled)) {
        err = "INVALID_PARAM";
        return false;
      }
      out.degradedStart.enabled = enabled;
      return true;
    }
    if (s.startsWith("STREAM:SET")) {
      out.type = CmdType::STREAM_SET;

      String enabledStr, rateStr;
      bool hasEnabled = readParam("enabled=", enabledStr) || readParam("mode=", enabledStr);
      if (!hasEnabled) { err = "INVALID_PARAM"; return false; }

      bool enabled = false;
      if (!parseBoolValue(enabledStr, enabled)) {
        err = "INVALID_PARAM";
        return false;
      }

      int rateHz = kStreamDefaultRateHz;
      if (readParam("rate_hz=", rateStr) || readParam("rate=", rateStr) || readParam("hz=", rateStr)) {
        if (!parseStrictInt(rateStr, rateHz)) {
          err = "INVALID_PARAM";
          return false;
        }
      }
      if (rateHz < kStreamMinRateHz || rateHz > kStreamMaxRateHz) {
        err = "INVALID_PARAM";
        return false;
      }

      out.streamSubscription.enabled = enabled;
      out.streamSubscription.rateHz = static_cast<uint8_t>(rateHz);
      return true;
    }

    // New protocol.
    // Accept both:
    //  - WAVE:SET f=<float>,i=<int>   (v1 minimal set)
    //  - WAVE:SET freq=<float> amp=<int> (compat)
    if (s.startsWith("WAVE:SET")) {
      out.type = CmdType::WAVE_SET;

      String fStr, iStr;
      bool hasF = readParam("f=", fStr) || readParam("freq=", fStr);
      bool hasI = readParam("i=", iStr) || readParam("amp=", iStr);
      if (!hasF || !hasI) { err = "INVALID_PARAM"; return false; }

      float f = 0.0f;
      int a = 0;
      if (!parseStrictFloat(fStr, f) || !parseStrictInt(iStr, a)) {
        err = "INVALID_PARAM";
        return false;
      }
      if (f < 0 || f > 50.0f || a < 0 || a > 120) { err = "INVALID_PARAM"; return false; }
      out.wave.freqHz = f; out.wave.intensity = a;
      return true;
    }
    if (s.equalsIgnoreCase("WAVE:START")) { out.type = CmdType::WAVE_START; return true; }
    if (s.equalsIgnoreCase("WAVE:STOP"))  { out.type = CmdType::WAVE_STOP;  return true; }
    if (s.startsWith("AUDIO:CUE ") || s.equalsIgnoreCase("AUDIO:CUE")) {
      out.type = CmdType::AUDIO_CUE;

      // Keep this command deliberately strict. CUE is optional and one-shot;
      // accepting a partially parsed or unknown id could produce an audible
      // event for a stale/typoed command.
      String rest = s.substring(String("AUDIO:CUE").length());
      rest.trim();
      if (!rest.startsWith("id=")) {
        err = "INVALID_PARAM";
        return false;
      }
      String id = rest.substring(3);
      id.trim();
      if (id.length() == 0 || id.indexOf(' ') >= 0 || id.indexOf(',') >= 0) {
        err = "INVALID_PARAM";
        return false;
      }
      if (id.equalsIgnoreCase("CONNECT")) {
        out.audioCue.id = AudioCueId::CONNECT;
        return true;
      }
      if (id.equalsIgnoreCase("DISCONNECT")) {
        out.audioCue.id = AudioCueId::DISCONNECT;
        return true;
      }
      err = "INVALID_PARAM";
      return false;
    }
    if (s.equalsIgnoreCase("SCALE:ZERO")) { out.type = CmdType::SCALE_ZERO; return true; }
    if (s.equalsIgnoreCase("CAL:ZERO"))   { out.type = CmdType::CAL_ZERO; return true; }
    if (s.startsWith("SCALE:CAL")) {
      out.type = CmdType::SCALE_CAL;
      String zStr, kStr;
      bool hasZ = readParam("z=", zStr);
      bool hasK = readParam("k=", kStr);
      if (!hasZ || !hasK) { err = "INVALID_PARAM"; return false; }
      if (!parseStrictFloat(zStr, out.p1) || !parseStrictFloat(kStr, out.p2)) {
        err = "INVALID_PARAM";
        return false;
      }
      return true;
    }
    if (s.startsWith("CAL:CAPTURE")) {
      out.type = CmdType::CAL_CAPTURE;
      String wStr;
      bool hasW = readParam("w=", wStr) || readParam("ref=", wStr);
      if (!hasW) { err = "INVALID_PARAM"; return false; }
      if (!parseStrictFloat(wStr, out.capture.referenceWeightKg)) {
        err = "INVALID_PARAM";
        return false;
      }
      return true;
    }
    if (s.equalsIgnoreCase("CAL:GET_MODEL")) {
      out.type = CmdType::CAL_GET_MODEL;
      return true;
    }
    if (s.equalsIgnoreCase("EMPTY:GET")) {
      out.type = CmdType::EMPTY_DISTANCE_GET;
      return true;
    }
    if (s.equalsIgnoreCase("EMPTY:SET_CURRENT")) {
      out.type = CmdType::EMPTY_DISTANCE_SET_CURRENT;
      return true;
    }
    if (s.startsWith("EMPTY:SET_CURRENT")) {
      err = "INVALID_PARAM";
      return false;
    }
    if (s.startsWith("EMPTY:SET")) {
      out.type = CmdType::EMPTY_DISTANCE_SET;
      String distanceStr;
      if (!readParam("distance_mm=", distanceStr)) {
        err = "INVALID_PARAM";
        return false;
      }
      if (!parseStrictFloat(distanceStr, out.emptyDistance.distanceMm) ||
          !isfinite(out.emptyDistance.distanceMm) ||
          out.emptyDistance.distanceMm <= 0.0f) {
        err = "INVALID_PARAM";
        return false;
      }
      return true;
    }
    if (s.equalsIgnoreCase("EMPTY:CLEAR")) {
      out.type = CmdType::EMPTY_DISTANCE_CLEAR;
      return true;
    }
    if (s.equalsIgnoreCase("CAL:CLEAR_WEIGHT_MODEL")) {
      out.type = CmdType::CAL_CLEAR_WEIGHT_MODEL;
      return true;
    }
    if (s.startsWith("CAL:SET_MODEL")) {
      out.type = CmdType::CAL_SET_MODEL;

      String typeStr, refStr, c0Str, c1Str, c2Str;
      bool hasType = readParam("type=", typeStr) || readParam("t=", typeStr);
      bool hasRef = readParam("ref=", refStr);
      bool hasC0 = readParam("c0=", c0Str) || readParam("a=", c0Str);
      bool hasC1 = readParam("c1=", c1Str) || readParam("b=", c1Str);
      bool hasC2 = readParam("c2=", c2Str) || readParam("c=", c2Str);
      if (!hasType || !hasRef || !hasC0 || !hasC1 || !hasC2) {
        err = "INVALID_PARAM";
        return false;
      }

      if (typeStr.equalsIgnoreCase("LINEAR") || typeStr == "1") {
        out.model.type = 1;
      } else if (typeStr.equalsIgnoreCase("QUADRATIC") || typeStr == "2") {
        out.model.type = 2;
      } else {
        err = "INVALID_PARAM";
        return false;
      }

      if (!parseStrictFloat(refStr, out.model.referenceDistance) ||
          !parseStrictFloat(c0Str, out.model.coefficients[0]) ||
          !parseStrictFloat(c1Str, out.model.coefficients[1]) ||
          !parseStrictFloat(c2Str, out.model.coefficients[2])) {
        err = "INVALID_PARAM";
        return false;
      }
      return true;
    }
    if (s.startsWith("DEBUG:FALL_STOP")) {
      out.type = CmdType::FALL_STOP_SET;

      String enabledStr;
      bool hasEnabled = readParam("enabled=", enabledStr) || readParam("mode=", enabledStr);
      if (!hasEnabled) { err = "INVALID_PARAM"; return false; }

      bool enabled = false;
      if (!parseBoolValue(enabledStr, enabled)) {
        err = "INVALID_PARAM";
        return false;
      }
      out.fallStop.enabled = enabled;
      return true;
    }
    if (s.startsWith("SAFETY:LEAVE_PROTECTION") || s.startsWith("DEBUG:LEAVE_STOP")) {
      out.type = CmdType::LEAVE_PROTECTION_SET;

      String enabledStr;
      bool hasEnabled = readParam("enabled=", enabledStr) || readParam("mode=", enabledStr);
      if (!hasEnabled) { err = "INVALID_PARAM"; return false; }

      bool enabled = false;
      if (!parseBoolValue(enabledStr, enabled)) {
        err = "INVALID_PARAM";
        return false;
      }
      out.leaveProtection.enabled = enabled;
      return true;
    }
    if (s.startsWith("DEBUG:MOTION_SAMPLING")) {
      out.type = CmdType::MOTION_SAMPLING_MODE_SET;

      String enabledStr;
      bool hasEnabled = readParam("enabled=", enabledStr) || readParam("mode=", enabledStr);
      if (!hasEnabled) { err = "INVALID_PARAM"; return false; }

      bool enabled = false;
      if (!parseBoolValue(enabledStr, enabled)) {
        err = "INVALID_PARAM";
        return false;
      }
      out.motionSamplingMode.enabled = enabled;
      return true;
    }

    // Legacy scale
    if (s.equalsIgnoreCase("ZERO")) { out.type = CmdType::SCALE_ZERO; return true; }
    if (s.startsWith("SET_PS:")) {
      out.type = CmdType::SCALE_CAL;
      String p = s.substring(7);
      int idx = p.indexOf(',');
      if (idx <= 0) { err = "INVALID_PARAM"; return false; }
      if (!parseStrictFloat(p.substring(0, idx), out.p1) ||
          !parseStrictFloat(p.substring(idx + 1), out.p2)) {
        err = "INVALID_PARAM";
        return false;
      }
      return true;
    }

    // Legacy wave: F/I/E
    if (s.indexOf("F:") != -1 || s.indexOf("I:") != -1 || s.indexOf("E:") != -1) {
      out.type = CmdType::LEGACY_FIE;
      // 默认沿用当前值由 handler 自己处理；这里先解析可能出现的字段
      // freq
      int fIndex = s.indexOf("F:");
      if (fIndex != -1) {
        int comma = s.indexOf(",", fIndex);
        String sub = (comma == -1) ? s.substring(fIndex + 2) : s.substring(fIndex + 2, comma);
        if (!parseStrictFloat(sub, out.wave.freqHz)) {
          err = "INVALID_PARAM";
          return false;
        }
      } else out.wave.freqHz = -1; // 表示“未触碰”
      // intensity
      int iIndex = s.indexOf("I:");
      if (iIndex != -1) {
        int comma = s.indexOf(",", iIndex);
        String sub = (comma == -1) ? s.substring(iIndex + 2) : s.substring(iIndex + 2, comma);
        if (!parseStrictInt(sub, out.wave.intensity)) {
          err = "INVALID_PARAM";
          return false;
        }
      } else out.wave.intensity = -1;
      // enable
      int eIndex = s.indexOf("E:");
      if (eIndex != -1) {
        int comma = s.indexOf(",", eIndex);
        String sub = (comma == -1) ? s.substring(eIndex + 2) : s.substring(eIndex + 2, comma);
        int enableInt = 0;
        if (!parseStrictInt(sub, enableInt)) {
          err = "INVALID_PARAM";
          return false;
        }
        out.wave.enable = (enableInt != 0);
        out.wave.hasEnable = true;
      } else {
        out.wave.hasEnable = false;
      }
      return true;
    }

    err = "UNKNOWN_CMD";
    return false;
  }

  static String encodeEvent(const Event& e) {
    String s;
    switch (e.type) {
      case EventType::STATE:
        s = "EVT:STATE ";
        s += (e.state == TopState::IDLE ? "IDLE" :
              e.state == TopState::ARMED ? "ARMED" :
              e.state == TopState::RUNNING ? "RUNNING" : "FAULT_STOP");
        return s;
      case EventType::WAVE_OUTPUT:
        s = "EVT:WAVE_OUTPUT active=";
        s += e.waveOutputActive ? "1" : "0";
        return s;
      case EventType::FAULT:
        s = "EVT:FAULT ";
        s += String((uint16_t)e.fault);
        if (const char* compatReason = minimalCompatFaultReason(e.fault)) {
          s += " reason=";
          s += compatReason;
          SW_VERBOSE_SERIAL_PRINTF("[FAULT_COMPAT] export code=%u reason=%s route=EVT:FAULT\n",
                        static_cast<unsigned>(e.fault),
                        compatReason);
        }
        return s;
      case EventType::SAFETY:
        s = "EVT:SAFETY reason=";
        s += faultCodeName(e.fault);
        s += " code=";
        s += String((uint16_t)e.fault);
        s += " effect=";
        s += safetySignalName(e.safety);
        s += " state=";
        s += topStateName(e.state);
        s += " wave=";
        s += e.waveStopped ? "STOPPED" : "RUNNING";
        return s;
      case EventType::STABLE_WEIGHT:
        s = "EVT:STABLE:";
        s += String(e.v1, 2);
        return s;
      case EventType::PARAMS:
        s = "EVT:PARAM:";
        s += String(e.v1, 2);
        s += ",";
        s += String(e.v2, 4);
        return s;
      case EventType::STREAM:
        // Older producers only populated measurementValid. Infer a complete
        // pair for that legacy shape; new producers set the two explicit
        // quality bits and can therefore represent distance-only samples.
        {
        const bool legacyComplete = e.measurementValid &&
            !e.distanceValid && !e.weightValid;
        const bool encodedDistanceValid = e.distanceValid || legacyComplete;
        const bool encodedWeightValid = e.weightValid || legacyComplete;
        s = "EVT:STREAM ";
        s += "seq=";
        s += String(e.sampleSeq);
        s += " ts_ms=";
        s += String(e.ts_ms);
        s += " valid=";
        s += e.measurementValid ? "1" : "0";
        s += " distance_valid=";
        s += encodedDistanceValid ? "1" : "0";
        s += " weight_valid=";
        s += encodedWeightValid ? "1" : "0";
        s += " ma12_ready=";
        s += e.ma12Ready ? "1" : "0";
        if (encodedDistanceValid) {
          s += " distance_mm=";
          s += String(e.distance * LASER_DISTANCE_RUNTIME_DIVISOR, 2);
        }
        if (encodedWeightValid) {
          s += " weight=";
          s += String(e.weightKg, 2);
          if (e.ma12Ready) {
            s += " ma12=";
            s += String(e.ma12WeightKg, 2);
          }
        }
        // Keep the normal complete frame compact. A reason is emitted for
        // transport/quality failures and partial samples only.
        if ((!e.measurementValid || !encodedDistanceValid || !encodedWeightValid) &&
            e.measurementReason[0] != '\0') {
          s += " reason=";
          s += e.measurementReason;
        }
        if (e.distanceReason[0] != '\0') {
          s += " distance_reason=";
          s += e.distanceReason;
        }
        if (e.weightReason[0] != '\0') {
          s += " weight_reason=";
          s += e.weightReason;
        }
        if (e.sensorBackend[0] != '\0') {
          s += " backend=";
          s += e.sensorBackend;
        }
        return s;
        }
      case EventType::BASELINE_MAIN:
        s = "EVT:BASELINE ";
        s += "start_ready=";
        s += e.startReady ? "1" : "0";
        s += " ";
        s += "baseline_ready=";
        s += e.baselineReady ? "1" : "0";
        s += " stable_weight=";
        s += String(e.stableWeightKg, 2);
        s += " ma12=";
        s += String(e.mainMa12WeightKg, 2);
        s += " deviation=";
        s += String(e.deviationKg, 2);
        s += " ratio=";
        s += String(e.ratio, 4);
        s += " main_state=";
        s += (e.mainState[0] != '\0') ? e.mainState : "BASELINE_PENDING";
        s += " abnormal_duration_ms=";
        s += String(e.abnormalDurationMs);
        s += " danger_duration_ms=";
        s += String(e.dangerDurationMs);
        s += " stop_reason=";
        s += (e.stopReasonText[0] != '\0') ? e.stopReasonText : "NONE";
        s += " stop_source=";
        s += (e.stopSourceText[0] != '\0') ? e.stopSourceText : "NONE";
        return s;
      case EventType::STOP:
        s = "EVT:STOP ";
        s += "stop_reason=";
        s += (e.stopReasonText[0] != '\0') ? e.stopReasonText : "NONE";
        s += " stop_source=";
        s += (e.stopSourceText[0] != '\0') ? e.stopSourceText : "NONE";
        s += " code=";
        s += String((uint16_t)e.fault);
        s += " effect=";
        s += safetySignalName(e.safety);
        s += " state=";
        s += topStateName(e.state);
        return s;
      case EventType::SNAPSHOT:
        return "EVT:UNKNOWN";
    }
    return "EVT:UNKNOWN";
  }
};
