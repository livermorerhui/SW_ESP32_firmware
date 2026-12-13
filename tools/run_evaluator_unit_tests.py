#!/usr/bin/env python3
"""Host-side unit tests for pure firmware evaluators.

The firmware project is Arduino/ESP32 based, but these evaluator classes are
pure C++ and should stay testable without hardware. This script compiles only
the evaluator sources with a tiny Arduino.h stub and runs focused assertions.
"""

from __future__ import annotations

import json
import hashlib
import re
import subprocess
import tempfile
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
GOLDEN_FRAME_FIXTURE = ROOT / "docs/protocol/golden_frames/sonicwave_ble_frames_v1.jsonl"
IDENTITY_TAG_VECTOR_FIXTURE = ROOT / "docs/protocol/golden_vectors/identity_tag_v1_vectors.json"


ARDUINO_STUB = r"""
#pragma once
#include <cstdint>
#include <cmath>
#include <cstddef>
#include <cstdarg>
#include <cstdio>
#include <climits>
#include <string>
#include <algorithm>
#include <cctype>

#ifndef NAN
#define NAN __builtin_nanf("")
#endif

// The ESP32 Arduino core exposes the C math names globally (math.h). glibc's
// <cmath> only guarantees std::isfinite / std::isnan, so mirror the core here.
using std::isfinite;
using std::isnan;

using std::uint8_t;
using std::uint16_t;
using std::uint32_t;

#define I2S_NUM_0 0
#define SERIAL_8N1 0x800001c

class String {
public:
  String() = default;
  String(const char* value) : data(value ? value : "") {}
  String(const std::string& value) : data(value) {}
  String(char value) : data(1, value) {}
  String(int value) : data(std::to_string(value)) {}
  String(unsigned value) : data(std::to_string(value)) {}
  String(uint16_t value) : data(std::to_string(value)) {}
  String(unsigned long value) : data(std::to_string(value)) {}
  String(float value, unsigned int decimals) {
    char buffer[48]{};
    std::snprintf(buffer, sizeof(buffer), "%.*f", static_cast<int>(decimals), value);
    data = buffer;
  }

  size_t length() const { return data.length(); }
  const char* c_str() const { return data.c_str(); }
  void reserve(size_t size) { data.reserve(size); }

  void trim() {
    size_t first = 0;
    while (first < data.size() && std::isspace(static_cast<unsigned char>(data[first]))) {
      ++first;
    }
    size_t last = data.size();
    while (last > first && std::isspace(static_cast<unsigned char>(data[last - 1]))) {
      --last;
    }
    data = data.substr(first, last - first);
  }

  bool equalsIgnoreCase(const char* other) const {
    return equalsIgnoreCase(String(other));
  }

  bool equalsIgnoreCase(const String& other) const {
    if (data.size() != other.data.size()) return false;
    for (size_t i = 0; i < data.size(); ++i) {
      if (std::tolower(static_cast<unsigned char>(data[i])) !=
          std::tolower(static_cast<unsigned char>(other.data[i]))) {
        return false;
      }
    }
    return true;
  }

  bool startsWith(const char* prefix) const {
    const std::string target(prefix ? prefix : "");
    return data.rfind(target, 0) == 0;
  }

  int indexOf(char needle, int from = 0) const {
    if (from < 0) from = 0;
    const size_t found = data.find(needle, static_cast<size_t>(from));
    return found == std::string::npos ? -1 : static_cast<int>(found);
  }

  int indexOf(const char* needle, int from = 0) const {
    if (from < 0) from = 0;
    const size_t found = data.find(needle ? needle : "", static_cast<size_t>(from));
    return found == std::string::npos ? -1 : static_cast<int>(found);
  }

  int indexOf(const String& needle, int from = 0) const {
    return indexOf(needle.c_str(), from);
  }

  String substring(int begin) const {
    if (begin < 0) begin = 0;
    if (static_cast<size_t>(begin) >= data.size()) return String("");
    return String(data.substr(static_cast<size_t>(begin)));
  }

  String substring(int begin, int end) const {
    if (begin < 0) begin = 0;
    if (end < begin) end = begin;
    const size_t start = std::min(static_cast<size_t>(begin), data.size());
    const size_t stop = std::min(static_cast<size_t>(end), data.size());
    return String(data.substr(start, stop - start));
  }

  bool operator==(const char* other) const { return data == (other ? other : ""); }
  bool operator!=(const char* other) const { return !(*this == other); }
  bool operator==(const String& other) const { return data == other.data; }
  bool operator!=(const String& other) const { return data != other.data; }

  String& operator=(const char* value) {
    data = value ? value : "";
    return *this;
  }

  String& operator+=(const String& other) {
    data += other.data;
    return *this;
  }

  String& operator+=(const char* value) {
    data += value ? value : "";
    return *this;
  }

  String& operator+=(char value) {
    data += value;
    return *this;
  }

  String& operator+=(int value) {
    data += std::to_string(value);
    return *this;
  }

  String& operator+=(unsigned long value) {
    data += std::to_string(value);
    return *this;
  }

private:
  std::string data;
};

inline String operator+(const char* lhs, const String& rhs) {
  String result(lhs);
  result += rhs;
  return result;
}

struct SerialStub {
  void printf(const char*, ...) {}
  void println(const char*) {}
  void println(const String&) {}
};

// inline (C++17), not static: gcc -Werror rejects an unused static object.
inline SerialStub Serial;

inline void delay(unsigned long) {}

struct EspStub {
  void restart() {}
};

inline EspStub ESP;
"""


PREFERENCES_STUB = r"""
#pragma once

class Preferences {};
"""


ESP_ERR_STUB = r"""
#pragma once

typedef int esp_err_t;

#define ESP_OK 0
"""


ESP_HEAP_CAPS_STUB = r"""
#pragma once
#include <cstddef>

#define MALLOC_CAP_8BIT 0x01

inline size_t heap_caps_get_free_size(int) {
  return 64U * 1024U;
}
"""


ESP_PARTITION_STUB = r"""
#pragma once
#include <cstdint>

typedef struct {
  const char* label;
  uint8_t subtype;
  uint32_t address;
  uint32_t size;
} esp_partition_t;
"""


ESP_OTA_OPS_STUB = r"""
#pragma once
#include <cstddef>
#include <cstdint>
#include "esp_err.h"
#include "esp_partition.h"

typedef int esp_ota_handle_t;

#define ESP_ERR_OTA_ROLLBACK_FAILED (-5)
#define ESP_ERR_OTA_SMALL_SEC_VER (-6)

typedef struct {
  uint32_t magic_word;
  uint32_t secure_version;
} esp_app_desc_t;

static esp_app_desc_t app_desc_stub{0, 3};

typedef enum {
  ESP_OTA_IMG_UNDEFINED = 0,
  ESP_OTA_IMG_VALID = 1,
  ESP_OTA_IMG_INVALID = 2,
  ESP_OTA_IMG_ABORTED = 3,
  ESP_OTA_IMG_NEW = 4,
  ESP_OTA_IMG_PENDING_VERIFY = 5,
  ESP_OTA_IMG_INVALID_ROLLBACK = 6,
} esp_ota_img_states_t;

// `inline` (not `static`) so the test and FirmwareOtaManager.cpp share one
// fake flash/otadata state across translation units.
inline esp_partition_t running_partition_stub{"app0", 16, 0x10000, 0x640000};
inline esp_partition_t update_partition_stub{"app1", 17, 0x650000, 0x640000};
inline esp_partition_t boot_partition_stub{"app0", 16, 0x10000, 0x640000};
inline esp_err_t set_boot_partition_result_stub = ESP_OK;
inline int set_boot_partition_calls_stub = 0;
inline int ota_begin_calls_stub = 0;
inline int ota_abort_calls_stub = 0;
inline int mark_valid_calls_stub = 0;
inline esp_ota_img_states_t running_image_state_stub = ESP_OTA_IMG_VALID;

inline const esp_partition_t* esp_ota_get_running_partition() { return &running_partition_stub; }
inline const esp_app_desc_t* esp_ota_get_app_description() { return &app_desc_stub; }
inline const esp_partition_t* esp_ota_get_next_update_partition(const void*) { return &update_partition_stub; }
inline const esp_partition_t* esp_ota_get_boot_partition() { return &boot_partition_stub; }
inline esp_err_t esp_ota_begin(const esp_partition_t*, size_t, esp_ota_handle_t* handle) {
  ota_begin_calls_stub += 1;
  if (handle) *handle = 1;
  return ESP_OK;
}
inline esp_err_t esp_ota_write(esp_ota_handle_t, const void*, size_t) { return ESP_OK; }
inline esp_err_t esp_ota_end(esp_ota_handle_t) { return ESP_OK; }
inline esp_err_t esp_ota_set_boot_partition(const esp_partition_t* partition) {
  set_boot_partition_calls_stub += 1;
  if (set_boot_partition_result_stub != ESP_OK) return set_boot_partition_result_stub;
  if (partition) boot_partition_stub = *partition;
  return ESP_OK;
}
inline esp_err_t esp_ota_abort(esp_ota_handle_t) {
  ota_abort_calls_stub += 1;
  return ESP_OK;
}
inline esp_err_t esp_ota_get_state_partition(const esp_partition_t*, esp_ota_img_states_t* state) {
  if (state) *state = running_image_state_stub;
  return ESP_OK;
}
inline esp_err_t esp_ota_mark_app_valid_cancel_rollback() {
  mark_valid_calls_stub += 1;
  return ESP_OK;
}
inline esp_err_t esp_ota_mark_app_invalid_rollback_and_reboot() {
  return ESP_ERR_OTA_ROLLBACK_FAILED;
}
"""


MBEDTLS_SHA256_STUB_PREFIX = r"""
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

typedef struct {
  uint8_t bytes[32];
} mbedtls_sha256_context;

inline void mbedtls_sha256_init(mbedtls_sha256_context*) {}
inline void mbedtls_sha256_free(mbedtls_sha256_context*) {}
inline int mbedtls_sha256_starts(mbedtls_sha256_context*, int) { return 0; }
inline int mbedtls_sha256_update(mbedtls_sha256_context*, const uint8_t*, size_t) { return 0; }
inline int mbedtls_sha256_finish(mbedtls_sha256_context*, uint8_t output[32]) {
  for (size_t i = 0; i < 32; ++i) output[i] = 0;
  return 0;
}

inline int mbedtls_sha256_ret(const uint8_t* input, size_t length, uint8_t output[32], int) {
  static const uint8_t identityInput[] = {
    'S','W','-','F','I','R','M','W','A','R','E','-','D','E','V','I','C','E','-','I','D','-','V','1',':',
    0x24, 0x6f, 0x28, 0x12, 0x34, 0x56,
  };
  static const uint8_t identityDigest[] = {
    0xb2,0xde,0x0c,0xaf,0xc1,0x5d,0x6c,0x4e,0x6c,0x1b,0xb7,0x0d,0xb3,0x4f,0xaf,0xaf,
    0x6f,0x00,0xd1,0x94,0xa5,0x4e,0xc4,0xdc,0xb4,0xb5,0xc4,0x21,0x8a,0x21,0x6b,0xce,
  };
  if (length == sizeof(identityInput) && std::memcmp(input, identityInput, sizeof(identityInput)) == 0) {
    std::memcpy(output, identityDigest, sizeof(identityDigest));
    return 0;
  }
"""


MBEDTLS_SHA256_STUB_SUFFIX = r"""
  return -1;
}
"""


ESP_MAC_STUB = r"""
#pragma once
#include <cstdint>
#include "esp_err.h"

inline esp_err_t esp_efuse_mac_get_default(uint8_t mac[6]) {
  const uint8_t fixture[6] = {0x24, 0x6f, 0x28, 0x12, 0x34, 0x56};
  for (int index = 0; index < 6; ++index) mac[index] = fixture[index];
  return ESP_OK;
}
"""


ESP_EFUSE_STUB = r"""
#pragma once
#include <cstdint>
inline uint32_t esp_efuse_read_secure_version() { return 2; }
"""


TEST_MAIN = r"""
#include <cassert>
#include <cstdio>
#include <cstring>
#include <iostream>

#include "core/ProtocolBoundary.h"
#include "core/ProtocolSupport.h"
#include "GoldenFrames.h"
#include "IdentityTagVectors.h"
#include "services/CommandAckBuilder.h"
#include "services/DeviceConfigCommandService.h"
#include "core/FirmwareDeviceIdentityProvider.h"
#include "core/FirmwareSecurityVersionProvider.h"
#include "transport/ble/BleIdentityTag.h"
#include "ota/FirmwareOtaManager.h"
#include "modules/laser/BaselineEvidenceEvaluator.h"
#include "modules/laser/CalibrationRuntime.h"
#include "modules/laser/LaserStableWindow.h"
#include "modules/laser/LaserSensorProfile.h"
#include "modules/laser/MeasurementAvailabilityProbePolicy.h"
#include "modules/laser/MeasurementHealthStateMachine.h"
#include "modules/laser/PresenceContractEvaluator.h"
#include "modules/laser/StopOutcomeSummaryEvaluator.h"
#include "core/RuntimeProtectionPolicy.h"
#include "core/SafetyActionContractEvaluator.h"

namespace {

void expect_reason(const char* actual, const char* expected) {
  assert(actual != nullptr);
  assert(std::strcmp(actual, expected) == 0);
}

void expect_contains(const String& actual, const char* expected) {
  assert(actual.indexOf(expected) >= 0);
}

void expect_not_contains(const String& actual, const char* unexpected) {
  assert(actual.indexOf(unexpected) < 0);
}

void expect_float_close(float actual, float expected) {
  assert(std::fabs(actual - expected) < 0.0001f);
}

void expect_no_laser_sensor_profile_fields(const String& actual) {
  expect_not_contains(actual, "sensor_profile=");
  expect_not_contains(actual, "laser_profile=");
  expect_not_contains(actual, "profile_id=");
  expect_not_contains(actual, "sensor_supplier=");
  expect_not_contains(actual, "laser_supplier=");
  expect_not_contains(actual, "supplier=");
  expect_not_contains(actual, "sensor_model=");
  expect_not_contains(actual, "laser_model=");
  expect_not_contains(actual, "WANG_WTX_J100_485");
  expect_not_contains(actual, "WTX-J100");
  expect_not_contains(actual, "AUTO");
}

void test_presence_enter_exit() {
  LaserPresenceThresholdConfig config{};
  config.enterThresholdKg = 5.0f;
  config.exitThresholdKg = 3.0f;
  config.confirmSamples = 2;

  PresenceContractInput input{};
  input.weightKg = 6.0f;
  input.currentUserPresent = false;
  input.enterConfirmCount = 1;
  PresenceContractResult result = PresenceContractEvaluator::evaluate(config, input);
  assert(!result.nextUserPresent);
  assert(!result.changed);
  expect_reason(result.reason, "enter_pending");

  input.enterConfirmCount = 2;
  result = PresenceContractEvaluator::evaluate(config, input);
  assert(result.nextUserPresent);
  assert(result.changed);
  expect_reason(result.reason, "enter_confirmed");

  input.currentUserPresent = true;
  input.enterConfirmCount = 3;
  result = PresenceContractEvaluator::evaluate(config, input);
  assert(result.nextUserPresent);
  assert(!result.changed);
  expect_reason(result.reason, "present_hold");

  input.weightKg = 2.0f;
  input.exitConfirmCount = 1;
  result = PresenceContractEvaluator::evaluate(config, input);
  assert(result.nextUserPresent);
  assert(!result.changed);
  expect_reason(result.reason, "exit_pending");

  input.exitConfirmCount = 2;
  result = PresenceContractEvaluator::evaluate(config, input);
  assert(!result.nextUserPresent);
  assert(result.changed);
  expect_reason(result.reason, "exit_confirmed");
}

void test_presence_deadband_and_zero_confirm() {
  LaserPresenceThresholdConfig config{};
  config.enterThresholdKg = 5.0f;
  config.exitThresholdKg = 3.0f;
  config.confirmSamples = 0;

  PresenceContractInput input{};
  input.weightKg = 4.0f;
  input.currentUserPresent = true;
  PresenceContractResult result = PresenceContractEvaluator::evaluate(config, input);
  assert(result.nextUserPresent);
  assert(!result.changed);
  expect_reason(result.reason, "threshold_deadband");

  input.weightKg = 5.0f;
  input.currentUserPresent = false;
  input.enterConfirmCount = 1;
  result = PresenceContractEvaluator::evaluate(config, input);
  assert(result.nextUserPresent);
  assert(result.changed);
  expect_reason(result.reason, "enter_confirmed");
}

void test_presence_counter_wrapper_enter_exit() {
  LaserPresenceThresholdConfig config{};
  config.enterThresholdKg = 5.0f;
  config.exitThresholdKg = 3.0f;
  config.confirmSamples = 2;

  PresenceCounterInput input{};
  input.weightKg = 6.0f;
  input.currentUserPresent = false;
  PresenceCounterResult result = PresenceContractEvaluator::evaluateWithCounters(config, input);
  assert(result.nextEnterConfirmCount == 1);
  assert(result.nextExitConfirmCount == 0);
  assert(!result.decision.nextUserPresent);
  assert(!result.decision.changed);
  expect_reason(result.decision.reason, "enter_pending");

  input.currentEnterConfirmCount = result.nextEnterConfirmCount;
  result = PresenceContractEvaluator::evaluateWithCounters(config, input);
  assert(result.nextEnterConfirmCount == 2);
  assert(result.nextExitConfirmCount == 0);
  assert(result.decision.nextUserPresent);
  assert(result.decision.changed);
  expect_reason(result.decision.reason, "enter_confirmed");

  input.weightKg = 2.0f;
  input.currentUserPresent = true;
  input.currentEnterConfirmCount = result.nextEnterConfirmCount;
  input.currentExitConfirmCount = result.nextExitConfirmCount;
  result = PresenceContractEvaluator::evaluateWithCounters(config, input);
  assert(result.nextEnterConfirmCount == 0);
  assert(result.nextExitConfirmCount == 1);
  assert(result.decision.nextUserPresent);
  assert(!result.decision.changed);
  expect_reason(result.decision.reason, "exit_pending");

  input.currentEnterConfirmCount = result.nextEnterConfirmCount;
  input.currentExitConfirmCount = result.nextExitConfirmCount;
  result = PresenceContractEvaluator::evaluateWithCounters(config, input);
  assert(result.nextEnterConfirmCount == 0);
  assert(result.nextExitConfirmCount == 2);
  assert(!result.decision.nextUserPresent);
  assert(result.decision.changed);
  expect_reason(result.decision.reason, "exit_confirmed");
}

void test_presence_counter_wrapper_deadband_reset_and_saturation() {
  LaserPresenceThresholdConfig config{};
  config.enterThresholdKg = 5.0f;
  config.exitThresholdKg = 3.0f;
  config.confirmSamples = 2;

  PresenceCounterInput input{};
  input.weightKg = 4.0f;
  input.currentUserPresent = true;
  input.currentEnterConfirmCount = 4;
  input.currentExitConfirmCount = 3;
  PresenceCounterResult result = PresenceContractEvaluator::evaluateWithCounters(config, input);
  assert(result.nextEnterConfirmCount == 0);
  assert(result.nextExitConfirmCount == 0);
  assert(result.decision.nextUserPresent);
  assert(!result.decision.changed);
  expect_reason(result.decision.reason, "threshold_deadband");

  input.weightKg = 6.0f;
  input.currentUserPresent = false;
  input.currentEnterConfirmCount = 0xFF;
  input.currentExitConfirmCount = 7;
  result = PresenceContractEvaluator::evaluateWithCounters(config, input);
  assert(result.nextEnterConfirmCount == 0xFF);
  assert(result.nextExitConfirmCount == 0);
  assert(result.decision.nextUserPresent);
  assert(result.decision.changed);
  expect_reason(result.decision.reason, "enter_confirmed");
}

void test_baseline_window_hold() {
  LaserStableThresholdConfig config{};
  config.enterStdDevKg = 0.20f;
  config.enterRangeKg = 0.40f;
  config.enterDriftKg = 0.16f;
  config.enterConfirmWindows = 2;

  BaselineEvidenceInput input{};
  input.currentStableConfirmCount = 2;
  input.metrics.valid = true;
  input.metrics.stddev = 0.21f;
  input.metrics.range = 0.30f;
  input.metrics.drift = 0.10f;

  BaselineEvidenceResult result = BaselineEvidenceEvaluator::evaluate(config, input);
  assert(result.windowReady);
  assert(!result.stableEligible);
  assert(!result.baselineEligible);
  assert(!result.stddevOk);
  assert(result.rangeOk);
  assert(result.driftOk);
  assert(result.nextStableConfirmCount == 0);
  expect_reason(result.reason, "stable_window_hold");
}

void test_baseline_confirm_and_latch() {
  LaserStableThresholdConfig config{};
  config.enterStdDevKg = 0.20f;
  config.enterRangeKg = 0.40f;
  config.enterDriftKg = 0.16f;
  config.enterConfirmWindows = 2;

  BaselineEvidenceInput input{};
  input.metrics.valid = true;
  input.metrics.stddev = 0.08f;
  input.metrics.range = 0.20f;
  input.metrics.drift = 0.05f;
  input.currentStableConfirmCount = 0;

  BaselineEvidenceResult result = BaselineEvidenceEvaluator::evaluate(config, input);
  assert(result.windowReady);
  assert(result.stableEligible);
  assert(!result.baselineEligible);
  assert(result.nextStableConfirmCount == 1);
  expect_reason(result.reason, "stable_confirm_pending");

  input.currentStableConfirmCount = 1;
  result = BaselineEvidenceEvaluator::evaluate(config, input);
  assert(result.stableEligible);
  assert(result.baselineEligible);
  assert(result.nextStableConfirmCount == 2);
  expect_reason(result.reason, "baseline_eligible");
}

void test_baseline_invalid_and_saturation() {
  LaserStableThresholdConfig config{};
  config.enterStdDevKg = 0.20f;
  config.enterRangeKg = 0.40f;
  config.enterDriftKg = 0.16f;
  config.enterConfirmWindows = 2;

  BaselineEvidenceInput input{};
  input.metrics.valid = false;
  input.currentStableConfirmCount = 7;
  BaselineEvidenceResult result = BaselineEvidenceEvaluator::evaluate(config, input);
  assert(!result.windowReady);
  assert(!result.stableEligible);
  assert(!result.baselineEligible);
  assert(result.nextStableConfirmCount == 7);
  expect_reason(result.reason, "window_not_ready");

  input.metrics.valid = true;
  input.metrics.stddev = 0.08f;
  input.metrics.range = 0.20f;
  input.metrics.drift = 0.05f;
  input.currentStableConfirmCount = 0xFF;
  result = BaselineEvidenceEvaluator::evaluate(config, input);
  assert(result.stableEligible);
  assert(result.baselineEligible);
  assert(result.nextStableConfirmCount == 0xFF);
  expect_reason(result.reason, "baseline_eligible");
}

void test_stable_window_metrics_current_window() {
  const float values[10] = {
      60.0f, 60.1f, 59.9f, 60.0f, 60.1f,
      60.2f, 60.3f, 60.2f, 60.4f, 60.3f};

  const LaserStableWindowMetrics metrics =
      LaserStableWindow::computeMetrics(values, 0, 10, 10, 10);
  assert(metrics.valid);
  assert(std::fabs(metrics.mean - 60.15f) < 0.0001f);
  assert(std::fabs(metrics.range - 0.5f) < 0.0001f);
  assert(std::fabs(metrics.drift - 0.26f) < 0.0001f);
  assert(metrics.stddev > 0.14f && metrics.stddev < 0.16f);
}

void test_stable_window_metrics_ring_head() {
  const float values[10] = {
      60.2f, 60.3f, 60.4f, 60.5f, 60.6f,
      59.8f, 59.9f, 60.0f, 60.1f, 60.2f};

  const LaserStableWindowMetrics metrics =
      LaserStableWindow::computeMetrics(values, 5, 10, 10, 6);
  assert(metrics.valid);
  assert(std::fabs(metrics.mean - 60.36667f) < 0.0001f);
  assert(std::fabs(metrics.range - 0.4f) < 0.0001f);
  assert(std::fabs(metrics.drift - 0.26667f) < 0.0001f);
}

void test_stable_window_invalid_window() {
  const float values[4] = {60.0f, 60.1f, 60.2f, 60.3f};

  LaserStableWindowMetrics metrics =
      LaserStableWindow::computeMetrics(values, 0, 4, 4, 5);
  assert(!metrics.valid);

  metrics = LaserStableWindow::computeMetrics(values, 0, 4, 4, 1);
  assert(!metrics.valid);
}

void test_stable_window_trimmed_mean() {
  const float values[10] = {
      60.0f, 60.2f, 59.8f, 80.0f, 60.1f,
      59.9f, 60.3f, 60.0f, 40.0f, 60.1f};

  const float trimmed =
      LaserStableWindow::computeTrimmedMean(values, 0, 10, 10, 10, 1);
  assert(std::fabs(trimmed - 60.05f) < 0.0001f);

  const float full =
      LaserStableWindow::computeTrimmedMean(values, 0, 10, 10, 10, 5);
  assert(std::fabs(full - 60.04f) < 0.0001f);
}

void test_calibration_runtime_weight_and_clamp() {
  CalibrationModel model{};
  model.type = CalibrationModelType::QUADRATIC;
  model.referenceDistance = 10.0f;
  model.coefficients[0] = 0.5f;
  model.coefficients[1] = 2.0f;
  model.coefficients[2] = 1.0f;

  const float raw = CalibrationRuntime::evaluateWeight(model, 14.0f, 10.0f);
  assert(std::fabs(raw - 17.0f) < 0.0001f);

  model.coefficients[0] = 0.0f;
  model.coefficients[1] = -2.0f;
  model.coefficients[2] = -1.0f;
  const float clamped = CalibrationRuntime::evaluateClampedWeight(model, 14.0f, 10.0f);
  assert(clamped == 0.0f);
}

void test_calibration_runtime_effective_zero() {
  EffectiveZeroInput input{};
  input.calibrationZeroDistance = 100.0f;
  input.calibrationModelReferenceDistance = 90.0f;
  input.legacyZeroDistance = 80.0f;
  input.applyRuntimeZero = true;
  input.runtimeZeroValid = true;
  input.runtimeZeroDistance = 106.0f;
  input.clampMaxOffsetFromCalibration = 3.0f;

  EffectiveZeroResult result = CalibrationRuntime::computeUnlockedEffectiveZero(input);
  assert(result.calibrationZeroDistance == 100.0f);
  assert(result.effectiveZeroDistance == 103.0f);
  assert(result.usesRuntimeZero);

  input.runtimeZeroDistance = 101.0f;
  result = CalibrationRuntime::computeUnlockedEffectiveZero(input);
  assert(result.effectiveZeroDistance == 101.0f);
  assert(result.usesRuntimeZero);

  input.applyRuntimeZero = false;
  result = CalibrationRuntime::computeUnlockedEffectiveZero(input);
  assert(result.effectiveZeroDistance == 100.0f);
  assert(!result.usesRuntimeZero);
}

void test_calibration_runtime_effective_zero_fallback_and_lock() {
  EffectiveZeroInput input{};
  input.calibrationZeroDistance = NAN;
  input.calibrationModelReferenceDistance = 90.0f;
  input.legacyZeroDistance = 80.0f;
  input.applyRuntimeZero = true;
  input.runtimeZeroValid = true;
  input.runtimeZeroDistance = 91.0f;
  input.clampMaxOffsetFromCalibration = 3.0f;

  EffectiveZeroResult result = CalibrationRuntime::computeUnlockedEffectiveZero(input);
  assert(result.calibrationZeroDistance == 90.0f);
  assert(result.effectiveZeroDistance == 91.0f);

  input.effectiveZeroLocked = true;
  input.lockedEffectiveZeroDistance = 88.0f;
  result = CalibrationRuntime::computeEffectiveZero(input);
  assert(result.calibrationZeroDistance == 90.0f);
  assert(result.effectiveZeroDistance == 88.0f);
  assert(result.usesRuntimeZero);
}

void test_laser_sensor_profile_wang_wtx_j100_decode_contract() {
  const LaserSensorProfile& profile = activeLaserSensorProfile();
  assert(profile.id == LaserSensorProfileId::WANG_WTX_J100_485);
  expect_reason(profile.stableName, "WANG_WTX_J100_485");
  expect_reason(laserSensorProfileIdName(profile.id), "WANG_WTX_J100_485");
  expect_reason(laserSensorProfileIdName(static_cast<LaserSensorProfileId>(255)), "UNKNOWN");
  assert(profile.serial.baud == 9600);
  assert(profile.serial.serialConfig == SERIAL_8N1);
  assert(profile.modbus.slaveId == 1);
  assert(profile.modbus.distanceReadFunction == LaserModbusReadFunction::READ_INPUT_REGISTERS);
  assert(static_cast<uint8_t>(LaserModbusReadFunction::READ_HOLDING_REGISTERS) == 0x03);
  assert(static_cast<uint8_t>(profile.modbus.distanceReadFunction) == 0x04);
  assert(profile.modbus.distanceRegister == 0x0064);
  assert(profile.modbus.distanceRegisterCount == 1);
  assert(profile.decode.signedRaw16);
  assert(profile.decode.scaleDivisor == -10000.0f);
  assert(profile.decode.offset == 1.0f);
  assert(profile.decode.validMinRaw == -3570);
  assert(profile.decode.validMaxRaw == 3570);
  assert(profile.decode.sentinelOverRangeRaw == 32767);

  LaserDistanceDecodeResult decoded = decodeLaserDistanceRaw(profile, 0);
  assert(decoded.validDistance);
  assert(!decoded.sentinel);
  assert(decoded.signedRaw == 0);
  expect_float_close(decoded.scaledDistance, 1.0f);
  assert(decoded.invalidReason == nullptr);

  decoded = decodeLaserDistanceRaw(profile, static_cast<uint16_t>(static_cast<int16_t>(-2200)));
  assert(decoded.validDistance);
  assert(decoded.signedRaw == -2200);
  expect_float_close(decoded.scaledDistance, 1.22f);

  decoded = decodeLaserDistanceRaw(profile, static_cast<uint16_t>(static_cast<int16_t>(-3570)));
  assert(decoded.validDistance);
  assert(!decoded.sentinel);
  assert(decoded.signedRaw == -3570);
  expect_float_close(decoded.scaledDistance, 1.357f);
  assert(decoded.invalidReason == nullptr);

  decoded = decodeLaserDistanceRaw(profile, 3500);
  assert(decoded.validDistance);
  assert(decoded.signedRaw == 3500);
  expect_float_close(decoded.scaledDistance, 0.65f);

  decoded = decodeLaserDistanceRaw(profile, 3570);
  assert(decoded.validDistance);
  assert(!decoded.sentinel);
  assert(decoded.signedRaw == 3570);
  expect_float_close(decoded.scaledDistance, 0.643f);
  assert(decoded.invalidReason == nullptr);

  decoded = decodeLaserDistanceRaw(profile, static_cast<uint16_t>(static_cast<int16_t>(-3571)));
  assert(!decoded.validDistance);
  assert(!decoded.sentinel);
  expect_reason(decoded.invalidReason, "OUT_OF_RANGE_LOW");

  decoded = decodeLaserDistanceRaw(profile, 3571);
  assert(!decoded.validDistance);
  assert(!decoded.sentinel);
  expect_reason(decoded.invalidReason, "OUT_OF_RANGE_HIGH");

  decoded = decodeLaserDistanceRaw(profile, 32767);
  assert(!decoded.validDistance);
  assert(decoded.sentinel);
  expect_reason(decoded.invalidReason, "SENTINEL_OVER_RANGE");
  expect_float_close(decoded.scaledDistance, -2.2767f);
}

void test_fall_stop_action_decision() {
  FallStopActionDecision result = SafetyActionContractEvaluator::decideFallSuspected(true, true);
  assert(result.stopCandidateDetected);
  assert(result.shouldExecuteStop);
  assert(!result.stopSuppressedBySwitch);
  assert(result.fallStopEnabled);
  assert(result.stopReason == FaultCode::FALL_SUSPECTED);
  assert(result.safetySignal == SafetySignalKind::ABNORMAL_STOP);
  expect_reason(result.detail, "fall_stop_active");

  result = SafetyActionContractEvaluator::decideFallSuspected(false, true);
  assert(result.stopCandidateDetected);
  assert(!result.shouldExecuteStop);
  assert(result.stopSuppressedBySwitch);
  assert(!result.fallStopEnabled);
  assert(result.safetySignal == SafetySignalKind::WARNING_ONLY);
  expect_reason(result.detail, "fall_stop_disabled");

  result = SafetyActionContractEvaluator::decideFallSuspected(true, false);
  assert(result.shouldExecuteStop);
  assert(!result.stopSuppressedBySwitch);
  assert(result.safetySignal == SafetySignalKind::RECOVERABLE_PAUSE);
  expect_reason(result.detail, "fall_pause_override");
}

void test_stop_reason_and_source_fallbacks() {
  expect_reason(
      SafetyActionContractEvaluator::resolveStopReasonText(
          "UPSTREAM_REASON",
          FaultCode::FALL_SUSPECTED,
          "FALLBACK_REASON"),
      "UPSTREAM_REASON");
  expect_reason(
      SafetyActionContractEvaluator::resolveStopReasonText(
          nullptr,
          FaultCode::FALL_SUSPECTED,
          "FALLBACK_REASON"),
      "FALLBACK_REASON");
  expect_reason(
      SafetyActionContractEvaluator::resolveStopReasonText(
          "",
          FaultCode::FALL_SUSPECTED,
          nullptr),
      "FALL_SUSPECTED");
  expect_reason(
      SafetyActionContractEvaluator::resolveStopReasonText(
          nullptr,
          FaultCode::NONE,
          nullptr),
      "MANUAL_STOP");

  assert(SafetyActionContractEvaluator::resolveStopSource(
      VerificationStopSource::BASELINE_MAIN_LOGIC,
      VerificationStopSource::FORMAL_SAFETY_OTHER) ==
      VerificationStopSource::BASELINE_MAIN_LOGIC);
  assert(SafetyActionContractEvaluator::resolveStopSource(
      VerificationStopSource::NONE,
      VerificationStopSource::FORMAL_SAFETY_OTHER) ==
      VerificationStopSource::FORMAL_SAFETY_OTHER);
  assert(SafetyActionContractEvaluator::resolveStopSource(
      VerificationStopSource::NONE,
      VerificationStopSource::NONE) ==
      VerificationStopSource::USER_MANUAL_OTHER);
}

void test_stop_outcome_summary_evaluator() {
  StopOutcomeSummaryDecision result = StopOutcomeSummaryEvaluator::evaluate(
      FaultCode::NONE,
      SafetySignalKind::NONE,
      "MANUAL_STOP",
      "USER_MANUAL_OTHER");
  assert(result.kind == StopOutcomeSummaryKind::STOP_SUMMARY);
  expect_reason(result.result, "NORMAL");
  expect_reason(result.stopReasonText, "MANUAL_STOP");
  expect_reason(result.stopSourceText, "USER_MANUAL_OTHER");

  result = StopOutcomeSummaryEvaluator::evaluate(
      FaultCode::USER_LEFT_PLATFORM,
      SafetySignalKind::RECOVERABLE_PAUSE,
      "USER_LEFT_PLATFORM",
      "FORMAL_SAFETY_OTHER");
  assert(result.kind == StopOutcomeSummaryKind::STOP_SUMMARY);
  expect_reason(result.result, "RECOVERABLE_PAUSE");
  expect_reason(result.stopReasonText, "USER_LEFT_PLATFORM");
  expect_reason(result.stopSourceText, "FORMAL_SAFETY_OTHER");

  result = StopOutcomeSummaryEvaluator::evaluate(
      FaultCode::FALL_SUSPECTED,
      SafetySignalKind::ABNORMAL_STOP,
      "FALL_SUSPECTED",
      "BASELINE_MAIN_LOGIC");
  assert(result.kind == StopOutcomeSummaryKind::ABORT_SUMMARY);
  expect_reason(result.result, "ABNORMAL_STOP");
  expect_reason(result.stopReasonText, "FALL_SUSPECTED");
  expect_reason(result.stopSourceText, "BASELINE_MAIN_LOGIC");

  result = StopOutcomeSummaryEvaluator::evaluate(
      FaultCode::FALL_SUSPECTED,
      SafetySignalKind::WARNING_ONLY,
      nullptr,
      nullptr);
  assert(result.kind == StopOutcomeSummaryKind::STOP_SUMMARY);
  expect_reason(result.result, "WARNING_ONLY");
  expect_reason(result.stopReasonText, "FALL_SUSPECTED");
  expect_reason(result.stopSourceText, "NONE");
}

void test_measurement_health_startup_and_ready() {
  MeasurementHealthConfig config{};
  config.startupGraceMs = 1000;
  config.transientGraceMs = 300;
  config.runtimeFaultGraceMs = 100;
  config.readySuccessSamples = 2;
  config.startupFaultFailureSamples = 3;
  config.runtimeFaultFailureSamples = 2;

  MeasurementHealthStateMachine machine(config);
  MeasurementHealthTransition transition = machine.reset(10, true);
  assert(machine.state() == MeasurementHealthState::BOOTING);
  assert(!transition.changed);
  assert(!machine.startupResolved());

  transition = machine.observe(100, true, false, false);
  assert(machine.state() == MeasurementHealthState::PROBING);
  assert(transition.changed);
  assert(machine.failureSamples() == 1);
  assert(!machine.startupResolved());

  transition = machine.observe(200, true, true, true);
  assert(machine.state() == MeasurementHealthState::PROBING);
  assert(!transition.changed);
  assert(machine.successSamples() == 1);

  transition = machine.observe(220, true, true, true);
  assert(machine.state() == MeasurementHealthState::READY);
  assert(transition.changed);
  assert(machine.everReady());
  assert(machine.startupResolved());
}

void test_measurement_health_startup_fault_after_grace() {
  MeasurementHealthConfig config{};
  config.startupGraceMs = 1000;
  config.startupFaultFailureSamples = 3;

  MeasurementHealthStateMachine machine(config);
  machine.reset(0, true);

  machine.observe(100, true, false, false);
  assert(machine.state() == MeasurementHealthState::PROBING);
  MeasurementHealthTransition transition = machine.observe(1200, true, false, false);
  assert(machine.state() == MeasurementHealthState::FAULT);
  assert(transition.changed);
  assert(machine.faultConfirmed());
  assert(machine.startupResolved());
}

void test_measurement_health_runtime_fault_and_recovery() {
  MeasurementHealthConfig config{};
  config.startupGraceMs = 1000;
  config.runtimeFaultGraceMs = 100;
  config.readySuccessSamples = 2;
  config.runtimeFaultFailureSamples = 2;

  MeasurementHealthStateMachine machine(config);
  machine.reset(0, true);
  machine.observe(10, true, true, true);
  machine.observe(20, true, true, true);
  assert(machine.state() == MeasurementHealthState::READY);

  MeasurementHealthTransition transition = machine.observe(40, true, false, false);
  assert(machine.state() == MeasurementHealthState::TRANSIENT_UNAVAILABLE);
  assert(transition.changed);

  transition = machine.observe(150, true, false, false);
  assert(machine.state() == MeasurementHealthState::FAULT);
  assert(transition.changed);

  transition = machine.observe(170, true, true, true);
  assert(machine.state() == MeasurementHealthState::FAULT);
  assert(!transition.changed);
  transition = machine.observe(190, true, true, true);
  assert(machine.state() == MeasurementHealthState::READY);
  assert(transition.changed);
}

void test_measurement_health_no_laser_is_fault() {
  MeasurementHealthStateMachine machine;
  MeasurementHealthTransition transition = machine.reset(5, false);
  assert(machine.state() == MeasurementHealthState::FAULT);
  assert(transition.changed);
  assert(machine.faultConfirmed());
  assert(machine.startupResolved());

  transition = machine.observe(20, false, true, true);
  assert(machine.state() == MeasurementHealthState::FAULT);
  assert(!transition.changed);
}

void test_measurement_probe_policy_waits_for_confirmed_fault() {
  MeasurementAvailabilityProbeConfig config{};
  config.timeoutCode = 0xE2;
  config.openAfterConsecutiveTimeouts = 2;
  config.probeIntervalMs = 5000;
  MeasurementAvailabilityProbePolicy policy(config);

  MeasurementProbeObservation observation =
      policy.afterRead(100, true, false, false, 0xE2, TopState::RUNNING);
  assert(observation.event == MeasurementProbeEvent::NONE);
  assert(policy.state() == MeasurementProbeState::CLOSED);
  assert(policy.consecutiveTimeouts() == 0);

  observation = policy.afterRead(200, false, true, false, 0xE2, TopState::RUNNING);
  assert(observation.event == MeasurementProbeEvent::NONE);
  assert(policy.state() == MeasurementProbeState::CLOSED);
  assert(policy.consecutiveTimeouts() == 0);
}

void test_measurement_probe_policy_opens_after_timeout_threshold() {
  MeasurementAvailabilityProbeConfig config{};
  config.timeoutCode = 0xE2;
  config.openAfterConsecutiveTimeouts = 2;
  config.probeIntervalMs = 5000;
  MeasurementAvailabilityProbePolicy policy(config);

  MeasurementProbeObservation observation =
      policy.afterRead(100, true, true, false, 0xE2, TopState::RUNNING);
  assert(observation.event == MeasurementProbeEvent::NONE);
  assert(policy.state() == MeasurementProbeState::CLOSED);
  assert(policy.consecutiveTimeouts() == 1);

  observation = policy.afterRead(200, true, true, false, 0xE2, TopState::RUNNING);
  assert(observation.event == MeasurementProbeEvent::OPEN);
  assert(policy.state() == MeasurementProbeState::OPEN_UNAVAILABLE);
  assert(policy.nextProbeAtMs() == 5200);
  assert(observation.consecutiveTimeouts == 2);
}

void test_measurement_probe_policy_skips_until_probe_due() {
  MeasurementAvailabilityProbeConfig config{};
  config.timeoutCode = 0xE2;
  config.openAfterConsecutiveTimeouts = 2;
  config.probeIntervalMs = 5000;
  config.skipLogIntervalMs = 1000;
  MeasurementAvailabilityProbePolicy policy(config);

  policy.afterRead(100, true, true, false, 0xE2, TopState::RUNNING);
  policy.afterRead(200, true, true, false, 0xE2, TopState::RUNNING);

  MeasurementProbeDecision decision = policy.beforeRead(300, true, true, TopState::RUNNING);
  assert(!decision.shouldRead);
  assert(decision.event == MeasurementProbeEvent::SKIP);
  assert(decision.nextProbeInMs == 4900);

  decision = policy.beforeRead(800, true, true, TopState::RUNNING);
  assert(!decision.shouldRead);
  assert(decision.event == MeasurementProbeEvent::NONE);

  decision = policy.beforeRead(5300, true, true, TopState::RUNNING);
  assert(decision.shouldRead);
  assert(decision.event == MeasurementProbeEvent::PROBE);
}

void test_measurement_probe_policy_probe_failure_and_recovery() {
  MeasurementAvailabilityProbeConfig config{};
  config.timeoutCode = 0xE2;
  config.openAfterConsecutiveTimeouts = 2;
  config.probeIntervalMs = 5000;
  MeasurementAvailabilityProbePolicy policy(config);

  policy.afterRead(100, true, true, false, 0xE2, TopState::RUNNING);
  policy.afterRead(200, true, true, false, 0xE2, TopState::RUNNING);

  MeasurementProbeObservation observation =
      policy.afterRead(5300, true, true, false, 0xE2, TopState::RUNNING);
  assert(observation.event == MeasurementProbeEvent::STILL_UNAVAILABLE);
  assert(policy.state() == MeasurementProbeState::OPEN_UNAVAILABLE);
  assert(policy.nextProbeAtMs() == 10300);

  observation = policy.afterRead(10400, true, true, true, 0x00, TopState::RUNNING);
  assert(observation.event == MeasurementProbeEvent::RECOVERED);
  assert(policy.state() == MeasurementProbeState::CLOSED);
  assert(policy.consecutiveTimeouts() == 0);
}

void test_measurement_probe_policy_open_non_timeout_failure_stays_low_frequency() {
  MeasurementAvailabilityProbeConfig config{};
  config.timeoutCode = 0xE2;
  config.openAfterConsecutiveTimeouts = 2;
  config.probeIntervalMs = 5000;
  MeasurementAvailabilityProbePolicy policy(config);

  policy.afterRead(100, true, true, false, 0xE2, TopState::RUNNING);
  policy.afterRead(200, true, true, false, 0xE2, TopState::RUNNING);

  MeasurementProbeObservation observation =
      policy.afterRead(5300, true, true, false, 0xE1, TopState::RUNNING);
  assert(observation.event == MeasurementProbeEvent::STILL_UNAVAILABLE);
  assert(policy.state() == MeasurementProbeState::OPEN_UNAVAILABLE);
  assert(policy.nextProbeAtMs() == 10300);

  MeasurementProbeDecision decision = policy.beforeRead(5400, true, true, TopState::RUNNING);
  assert(!decision.shouldRead);
  assert(decision.nextProbeInMs == 4900);
}

void test_measurement_probe_policy_ignores_non_timeout_and_resets_when_ineligible() {
  MeasurementAvailabilityProbeConfig config{};
  config.timeoutCode = 0xE2;
  config.openAfterConsecutiveTimeouts = 2;
  config.probeIntervalMs = 5000;
  MeasurementAvailabilityProbePolicy policy(config);

  MeasurementProbeObservation observation =
      policy.afterRead(100, true, true, false, 0xE1, TopState::RUNNING);
  assert(observation.event == MeasurementProbeEvent::NONE);
  assert(policy.state() == MeasurementProbeState::CLOSED);
  assert(policy.consecutiveTimeouts() == 0);

  policy.afterRead(200, true, true, false, 0xE2, TopState::RUNNING);
  policy.afterRead(300, true, true, false, 0xE2, TopState::RUNNING);
  assert(policy.state() == MeasurementProbeState::OPEN_UNAVAILABLE);

  MeasurementProbeDecision decision = policy.beforeRead(400, false, true, TopState::RUNNING);
  assert(decision.event == MeasurementProbeEvent::RESET);
  assert(policy.state() == MeasurementProbeState::CLOSED);
  assert(policy.consecutiveTimeouts() == 0);
}

void test_degraded_start_policy_profiles() {
  DegradedStartPolicyInput input{};
  input.configurationValid = true;
  input.laserConfiguredInstalled = false;
  input.laserProfileConfigured = false;
  input.laserAvailable = false;
  input.measurementFaultConfirmed = false;
  input.measurementStartupResolved = true;
  input.protectedStartRequired = true;
  input.degradedStartAuthorized = false;
  input.runtimeReady = false;
  input.startReady = false;

  DegradedStartPolicyDecision decision =
      RuntimeProtectionPolicy::evaluateDegradedStart(input);
  assert(decision.noLaserStartBypassActive);
  assert(!decision.degradedStartAvailable);
  assert(!decision.degradedStartEnabled);
  assert(decision.effectiveRuntimeReady);
  assert(decision.effectiveStartReady);
  assert(decision.protectionDegraded);

  input.laserConfiguredInstalled = true;
  input.laserProfileConfigured = true;
  input.laserAvailable = true;
  input.measurementFaultConfirmed = false;
  input.measurementStartupResolved = true;
  input.protectedStartRequired = true;
  input.runtimeReady = true;
  input.startReady = false;
  decision = RuntimeProtectionPolicy::evaluateDegradedStart(input);
  assert(!decision.noLaserStartBypassActive);
  assert(!decision.degradedStartAvailable);
  assert(!decision.degradedStartEnabled);
  assert(decision.effectiveRuntimeReady);
  assert(!decision.effectiveStartReady);
  assert(!decision.protectionDegraded);

  // A storage/configuration error cannot be bypassed by a missing laser or by
  // disabling both protection switches.
  input.configurationValid = false;
  input.laserProfileConfigured = false;
  input.laserAvailable = false;
  input.protectedStartRequired = false;
  input.runtimeReady = false;
  input.startReady = false;
  decision = RuntimeProtectionPolicy::evaluateDegradedStart(input);
  assert(!decision.startConfigurationBypassActive);
  assert(!decision.effectiveRuntimeReady);
  assert(!decision.effectiveStartReady);

  input.configurationValid = true;
  input.laserProfileConfigured = true;
  input.laserAvailable = true;
  input.protectedStartRequired = true;
  input.runtimeReady = true;
  input.startReady = false;

  // A healthy Plus laser still requires the baseline when either protection
  // switch is enabled.
  input.laserAvailable = true;
  input.measurementFaultConfirmed = false;
  input.runtimeReady = true;
  input.startReady = false;
  input.protectedStartRequired = true;
  decision = RuntimeProtectionPolicy::evaluateDegradedStart(input);
  assert(!decision.effectiveStartReady);

  // With both protection switches disabled, a healthy laser may start without
  // a stable baseline. This bypass is owned by the ESP32 policy.
  input.protectedStartRequired = false;
  decision = RuntimeProtectionPolicy::evaluateDegradedStart(input);
  assert(decision.effectiveRuntimeReady);
  assert(decision.effectiveStartReady);
  assert(!decision.protectionDegraded);

  input.protectedStartRequired = true;

  input.measurementFaultConfirmed = true;
  input.laserAvailable = false;
  input.degradedStartAuthorized = false;
  input.runtimeReady = false;
  input.startReady = false;
  decision = RuntimeProtectionPolicy::evaluateDegradedStart(input);
  assert(decision.degradedStartAvailable);
  assert(decision.degradedStartEnabled);
  assert(decision.effectiveRuntimeReady);
  assert(decision.effectiveStartReady);
  assert(decision.protectionDegraded);

  input.degradedStartAuthorized = true;
  decision = RuntimeProtectionPolicy::evaluateDegradedStart(input);
  assert(decision.degradedStartAvailable);
  assert(decision.degradedStartEnabled);
  assert(decision.effectiveRuntimeReady);
  assert(decision.effectiveStartReady);
  assert(decision.protectionDegraded);

  // Plus without a selected laser profile is a valid local degraded path.
  input.laserProfileConfigured = false;
  input.measurementFaultConfirmed = false;
  input.laserAvailable = false;
  input.degradedStartAuthorized = false;
  decision = RuntimeProtectionPolicy::evaluateDegradedStart(input);
  assert(decision.degradedStartAvailable);
  assert(decision.degradedStartEnabled);
  assert(decision.effectiveStartReady);

  // Startup/configuration is still a hard gate; do not publish a transient
  // degraded result before the reader has resolved.
  input.laserProfileConfigured = true;
  input.measurementStartupResolved = false;
  input.laserAvailable = false;
  input.runtimeReady = false;
  input.startReady = false;
  decision = RuntimeProtectionPolicy::evaluateDegradedStart(input);
  assert(!decision.degradedStartAvailable);
  assert(!decision.degradedStartEnabled);
  assert(!decision.effectiveRuntimeReady);
  assert(!decision.effectiveStartReady);

  // The legacy APP authorization bit has no effect on the local decision.
  input.measurementStartupResolved = true;
  input.laserAvailable = false;
  input.degradedStartAuthorized = false;
  const DegradedStartPolicyDecision withoutAuth =
      RuntimeProtectionPolicy::evaluateDegradedStart(input);
  input.degradedStartAuthorized = true;
  const DegradedStartPolicyDecision withAuth =
      RuntimeProtectionPolicy::evaluateDegradedStart(input);
  assert(withoutAuth.effectiveStartReady == withAuth.effectiveStartReady);
  assert(withoutAuth.degradedStartEnabled == withAuth.degradedStartEnabled);
}

void test_user_left_policy_actions() {
  UserLeftProtectionInput input{};
  input.topState = TopState::IDLE;
  input.laserConfiguredInstalled = true;
  input.startReady = true;
  input.leaveStopEnabled = true;
  input.recoverablePausePolicy = true;

  UserLeftProtectionDecision decision = RuntimeProtectionPolicy::decideUserLeft(input);
  assert(decision.action == UserLeftProtectionAction::NOT_ELIGIBLE);
  assert(!decision.eligible);
  assert(decision.safetySignal == SafetySignalKind::NONE);
  expect_reason(decision.suppressReason, "not_running");

  input.topState = TopState::RUNNING;
  input.startReady = false;
  decision = RuntimeProtectionPolicy::decideUserLeft(input);
  assert(decision.action == UserLeftProtectionAction::NOT_ELIGIBLE);
  assert(!decision.eligible);
  expect_reason(decision.suppressReason, "baseline_not_ready");

  input.startReady = true;
  input.leaveStopEnabled = false;
  decision = RuntimeProtectionPolicy::decideUserLeft(input);
  assert(decision.action == UserLeftProtectionAction::WARNING_ONLY);
  assert(decision.eligible);
  assert(decision.safetySignal == SafetySignalKind::WARNING_ONLY);

  input.leaveStopEnabled = true;
  input.recoverablePausePolicy = true;
  decision = RuntimeProtectionPolicy::decideUserLeft(input);
  assert(decision.action == UserLeftProtectionAction::RECOVERABLE_PAUSE);
  assert(decision.eligible);
  assert(decision.safetySignal == SafetySignalKind::RECOVERABLE_PAUSE);

  input.recoverablePausePolicy = false;
  decision = RuntimeProtectionPolicy::decideUserLeft(input);
  assert(decision.action == UserLeftProtectionAction::BLOCKING_FAULT);
  assert(decision.eligible);
  assert(decision.safetySignal == SafetySignalKind::ABNORMAL_STOP);
}

void test_protocol_parse_core_commands() {
  Command command{};
  String error;

  assert(CommandDecoder::decode(" CAP? ", command, error));
  assert(command.type == CmdType::CAP_QUERY);

  assert(ProtocolSupport::isSnapshotQuery(" SNAPSHOT?\r\n"));

  assert(CommandDecoder::decode("WAVE:SET f=40.5,i=80", command, error));
  assert(command.type == CmdType::WAVE_SET);
  assert(command.wave.freqHz > 40.49f && command.wave.freqHz < 40.51f);
  assert(command.wave.intensity == 80);

  assert(CommandDecoder::decode("WAVE:SET freq=12.25 amp=30", command, error));
  assert(command.type == CmdType::WAVE_SET);
  assert(command.wave.freqHz > 12.24f && command.wave.freqHz < 12.26f);
  assert(command.wave.intensity == 30);

  assert(CommandDecoder::decode("WAVE:START", command, error));
  assert(command.type == CmdType::WAVE_START);

  assert(CommandDecoder::decode("WAVE:STOP", command, error));
  assert(command.type == CmdType::WAVE_STOP);

  assert(CommandDecoder::decode("AUDIO:CUE id=CONNECT", command, error));
  assert(command.type == CmdType::AUDIO_CUE);
  assert(command.audioCue.id == AudioCueId::CONNECT);
  assert(CommandDecoder::decode("AUDIO:CUE id=DISCONNECT", command, error));
  assert(command.audioCue.id == AudioCueId::DISCONNECT);
  assert(!CommandDecoder::decode("AUDIO:CUE id=UNKNOWN", command, error));
  expect_reason(error.c_str(), "INVALID_PARAM");
  assert(!CommandDecoder::decode("AUDIO:CUE", command, error));
  expect_reason(error.c_str(), "INVALID_PARAM");

  assert(CommandDecoder::decode("STREAM:SET enabled=1,rate_hz=10", command, error));
  assert(command.type == CmdType::STREAM_SET);
  assert(command.streamSubscription.enabled);
  assert(command.streamSubscription.rateHz == 10);

  assert(CommandDecoder::decode("STREAM:SET enabled=off", command, error));
  assert(command.type == CmdType::STREAM_SET);
  assert(!command.streamSubscription.enabled);
  assert(command.streamSubscription.rateHz == ProtocolSupport::kStreamDefaultRateHz);

  assert(!CommandDecoder::decode("STREAM:SET enabled=1,rate_hz=0", command, error));
  expect_reason(error.c_str(), "INVALID_PARAM");

  assert(!CommandDecoder::decode("WAVE:SET f=60,i=80", command, error));
  expect_reason(error.c_str(), "INVALID_PARAM");
}

void test_model_repair_commands() {
  struct Config : IDeviceConfigOwner {
    ModelRecordsSnapshot records{};
    bool writable = false;
    int writes = 0;
    const char* activeConfigNamespace() const override { return "device_cfg"; }
    bool getModelRecords(ModelRecordsSnapshot& out, String&) override {
      out = records;
      return true;
    }
    bool setPlatformModel(PlatformModel target, String& reason) override {
      if (!writable) { reason = "BUSY"; return false; }
      ++writes;
      records.active = records.legacy = records.slot0 = records.slot1 =
          ModelRecord{ModelRecordState::VALID, target};
      records.synchronized = true;
      records.laserState = ModelRecordState::ABSENT;
      return true;
    }
    bool getProfileConfig(DeviceConfigSnapshot&, String&) override { assert(false); return false; }
    bool setProfileConfig(PlatformModel, SensorProfileId, String&) override { assert(false); return false; }
    bool setDeviceConfig(PlatformModel, bool, String&) override { assert(false); return false; }
    PlatformModel platformModel() const override { return records.active.model; }
    bool laserInstalled() const override { return false; }
  } config;
  struct Effects : IStreamFrameFence, IAdvertisingIdentityUpdater, PlatformSnapshotOwner {
    int fences = 0;
    int advertisements = 0;
    PlatformModel last = PlatformModel::BASE;
    void invalidatePendingStreamFrames() override { ++fences; }
    void applyAdvertisingIdentity(PlatformModel model) override { ++advertisements; last = model; }
    PlatformSnapshot snapshot() const override { return {}; }
  } effects;
  DeviceConfigCommandService service(&config, &effects, &effects, &effects);
  Command command{};
  String error, reply;
  auto send = [&](const char* payload) {
    assert(CommandDecoder::decode(payload, command, error));
    assert(service.handles(command.type));
    return service.handle(command, reply);
  };
  assert(CommandDecoder::decode("DEVICE:INFO?", command, error));
  assert(command.type == CmdType::DEVICE_INFO_QUERY);
  for (const char* malformed : {
      "DEVICE:INFO? extra", "DEVICE:SET_MODEL platform_model=PRO",
      "DEVICE:RESET_MODEL platform_model=PLUS", "DEVICE:MODEL? 1",
      "DEVICE:SET_MODEL platform_model=BASE,platform_model=PLUS"}) {
    assert(!CommandDecoder::decode(malformed, command, error));
  }
  config.records.legacy = {ModelRecordState::VALID, PlatformModel::BASE};
  config.records.slot0.state = ModelRecordState::ABSENT;
  config.records.slot1.state = ModelRecordState::INVALID;
  assert(send("DEVICE:MODEL?"));
  expect_reason(reply.c_str(),
      "ACK:DEVICE_MODEL op=GET active=READ_FAILED legacy=BASE slot0=ABSENT slot1=INVALID sync=0 laser_state=READ_FAILED");
  assert(!send("DEVICE:RESET_MODEL"));
  expect_reason(reply.c_str(), "NACK:DEVICE_MODEL op=RESET reason=BUSY");
  assert(config.writes == 0 && effects.advertisements == 0);
  config.writable = true;
  assert(send("DEVICE:SET_MODEL platform_model=PLUS"));
  expect_reason(reply.c_str(), "ACK:DEVICE_MODEL op=SET platform_model=PLUS");
  assert(send("DEVICE:MODEL?"));
  expect_reason(reply.c_str(), "ACK:DEVICE_MODEL op=GET active=PLUS legacy=PLUS slot0=PLUS slot1=PLUS sync=1 laser_state=ABSENT");
  assert(effects.last == PlatformModel::PLUS);
  assert(send("DEVICE:RESET_MODEL"));
  expect_reason(reply.c_str(), "ACK:DEVICE_MODEL op=RESET platform_model=BASE");
  assert(send("DEVICE:MODEL?"));
  expect_reason(reply.c_str(), "ACK:DEVICE_MODEL op=GET active=BASE legacy=BASE slot0=BASE slot1=BASE sync=1 laser_state=ABSENT");
  assert(config.writes == 2 && effects.advertisements == 2 && effects.last == PlatformModel::BASE);
  const uint32_t zero = 0;
  expect_reason(CommandAckBuilder::deviceInfo("SW-ESP32-1.1.5", &zero, "device_cfg").c_str(),
      "ACK:DEVICE_INFO fw=SW-ESP32-1.1.5 app_sv=0 config_ns=device_cfg model_repair=1");
  expect_reason(CommandAckBuilder::deviceInfo("test", nullptr, nullptr).c_str(),
      "ACK:DEVICE_INFO fw=test app_sv=READ_FAILED config_ns=READ_FAILED model_repair=1");
}

void test_protocol_parse_config_and_safety_commands() {
  Command command{};
  String error;

  assert(CommandDecoder::decode("DEVICE:GET_CONFIG", command, error));
  assert(command.type == CmdType::DEVICE_GET_CONFIG);
  assert(!CommandDecoder::decode("DEVICE:GET_CONFIG unexpected=1", command, error));
  expect_reason(error.c_str(), "DEVICE_CONFIG op=GET reason=INVALID_PARAM");

  assert(CommandDecoder::decode(
      "DEVICE:SET_CONFIG platform_model=BASE,sensor_profile=NONE", command, error));
  assert(command.type == CmdType::DEVICE_SET_PROFILE_CONFIG);
  assert(command.deviceProfileConfig.platformModel == PlatformModel::BASE);
  assert(command.deviceProfileConfig.sensorProfile == SensorProfileId::NONE);

  assert(CommandDecoder::decode(
      "DEVICE:SET_CONFIG sensor_profile=J100_485,platform_model=PLUS", command, error));
  assert(command.type == CmdType::DEVICE_SET_PROFILE_CONFIG);
  assert(command.deviceProfileConfig.platformModel == PlatformModel::PLUS);
  assert(command.deviceProfileConfig.sensorProfile == SensorProfileId::J100_485);

  assert(CommandDecoder::decode(
      "DEVICE:SET_CONFIG platform_model=PLUS,sensor_profile=CYD3S1612_IIC", command, error));
  assert(command.deviceProfileConfig.sensorProfile == SensorProfileId::CYD3S1612_IIC);

  assert(!CommandDecoder::decode(
      "DEVICE:SET_CONFIG platform_model=PRO,sensor_profile=NONE", command, error));
  expect_reason(error.c_str(), "DEVICE_CONFIG op=SET reason=UNSUPPORTED_MODEL");
  assert(!CommandDecoder::decode(
      "DEVICE:SET_CONFIG platform_model=PLUS,sensor_profile=UNKNOWN", command, error));
  expect_reason(error.c_str(), "DEVICE_CONFIG op=SET reason=UNSUPPORTED_PROFILE");
  assert(!CommandDecoder::decode(
      "DEVICE:SET_CONFIG platform_model=BASE,sensor_profile=J100_485", command, error));
  expect_reason(error.c_str(), "DEVICE_CONFIG op=SET reason=INVALID_COMBINATION");
  assert(!CommandDecoder::decode(
      "DEVICE:SET_CONFIG platform_model=PLUS,sensor_profile=J100_485,laser_installed=1",
      command, error));
  expect_reason(error.c_str(), "DEVICE_CONFIG op=SET reason=INVALID_PARAM");
  assert(!CommandDecoder::decode(
      "DEVICE:SET_CONFIG platform_model=PLUS,sensor_profile=J100_485,sensor_profile=NONE",
      command, error));
  expect_reason(error.c_str(), "DEVICE_CONFIG op=SET reason=INVALID_PARAM");
  assert(!CommandDecoder::decode(
      "DEVICE:SET_CONFIG platform_model=PLUS,laser_installed=1,SENSOR_PROFILE=J100_485",
      command, error));
  expect_reason(error.c_str(), "DEVICE_CONFIG op=SET reason=INVALID_PARAM");

  assert(CommandDecoder::decode(
      "DEVICE:SET_CONFIG platform_model=PLUS,laser_installed=1",
      command,
      error));
  assert(command.type == CmdType::DEVICE_SET_CONFIG);
  assert(command.deviceConfig.platformModel == PlatformModel::PLUS);
  assert(command.deviceConfig.laserInstalled);

  assert(CommandDecoder::decode("EMPTY:SET_CURRENT", command, error));
  assert(command.type == CmdType::EMPTY_DISTANCE_SET_CURRENT);
  assert(!CommandDecoder::decode("EMPTY:SET_CURRENT distance_mm=112.55", command, error));
  expect_reason(error.c_str(), "INVALID_PARAM");
  assert(CommandDecoder::decode("EMPTY:SET distance_mm=112.55", command, error));
  assert(command.type == CmdType::EMPTY_DISTANCE_SET);
  expect_float_close(command.emptyDistance.distanceMm, 112.55f);

  assert(CommandDecoder::decode("DEBUG:DEGRADED_START enabled=true", command, error));
  assert(command.type == CmdType::DEGRADED_START_SET);
  assert(command.degradedStart.enabled);

  assert(CommandDecoder::decode("SAFETY:LEAVE_PROTECTION enabled=off", command, error));
  assert(command.type == CmdType::LEAVE_PROTECTION_SET);
  assert(!command.leaveProtection.enabled);

  assert(CommandDecoder::decode("DEBUG:FALL_STOP mode=disabled", command, error));
  assert(command.type == CmdType::FALL_STOP_SET);
  assert(!command.fallStop.enabled);

  assert(!CommandDecoder::decode("DEBUG:DEGRADED_START enabled=maybe", command, error));
  expect_reason(error.c_str(), "INVALID_PARAM");
}

void test_protocol_parse_legacy_commands() {
  Command command{};
  String error;

  assert(CommandDecoder::decode("F:40,I:90,E:1", command, error));
  assert(command.type == CmdType::LEGACY_FIE);
  assert(command.wave.freqHz > 39.99f && command.wave.freqHz < 40.01f);
  assert(command.wave.intensity == 90);
  assert(command.wave.hasEnable);
  assert(command.wave.enable);

  assert(CommandDecoder::decode("I:50", command, error));
  assert(command.type == CmdType::LEGACY_FIE);
  assert(command.wave.freqHz == -1);
  assert(command.wave.intensity == 50);
  assert(!command.wave.hasEnable);

  assert(CommandDecoder::decode("E:0", command, error));
  assert(command.type == CmdType::LEGACY_FIE);
  assert(command.wave.freqHz == -1);
  assert(command.wave.intensity == -1);
  assert(command.wave.hasEnable);
  assert(!command.wave.enable);
}

void test_protocol_encode_snapshot_contract() {
  PlatformSnapshot snapshot{};
  snapshot.topState = TopState::RUNNING;
  snapshot.startReady = true;
  snapshot.laserAvailable = false;
  snapshot.measurementHealth = MeasurementHealthState::FAULT;
  snapshot.degradedStartAvailable = true;
  snapshot.degradedStartEnabled = true;
  snapshot.leaveStopEnabled = false;

  const String encoded = EventEncoder::encodeSnapshot(snapshot);
  expect_contains(encoded, "SNAPSHOT:");
  expect_contains(encoded, "top_state=RUNNING");
  expect_contains(encoded, "start_ready=1");
  expect_contains(encoded, "laser_available=0");
  expect_contains(encoded, "measurement_health=FAULT");
  expect_contains(encoded, "degraded_start_available=1");
  expect_contains(encoded, "degraded_start_enabled=1");
  expect_contains(encoded, "leave_stop_enabled=0");
  assert(encoded.length() + 1 <= ProtocolSupport::kConnectSnapshotPayloadBudgetBytes);
  expect_not_contains(encoded, "platform_model=");
  expect_not_contains(encoded, "laser_installed=");
  expect_not_contains(encoded, "runtime_ready=");
  expect_not_contains(encoded, "baseline_ready=");
  expect_no_laser_sensor_profile_fields(encoded);
}

void test_protocol_snapshot_contract_spec_required_slim_fields() {
  PlatformSnapshot snapshot{};
  snapshot.topState = TopState::FAULT_STOP;
  snapshot.startReady = false;
  snapshot.laserAvailable = false;
  snapshot.measurementHealth = MeasurementHealthState::TRANSIENT_UNAVAILABLE;
  snapshot.degradedStartAvailable = true;
  snapshot.degradedStartEnabled = false;
  snapshot.leaveStopEnabled = true;

  const String encoded = EventEncoder::encodeSnapshot(snapshot);
  expect_contains(encoded, "SNAPSHOT:");
  expect_contains(encoded, "top_state=FAULT_STOP");
  expect_contains(encoded, "start_ready=0");
  expect_contains(encoded, "laser_available=0");
  expect_contains(encoded, "measurement_health=TRANSIENT_UNAVAILABLE");
  expect_contains(encoded, "degraded_start_available=1");
  expect_contains(encoded, "degraded_start_enabled=0");
  expect_contains(encoded, "leave_stop_enabled=1");
  expect_no_laser_sensor_profile_fields(encoded);
  assert(encoded.length() + 1 <= ProtocolSupport::kConnectSnapshotPayloadBudgetBytes);
}

void test_protocol_ack_cap_contract_stays_bootstrap_truth() {
  const String encoded = CommandAckBuilder::cap(
      "SW-HUB-1.0.0",
      "dev-local",
      "sonicwave_esp32s3_n16r8",
      1,
      PlatformModel::PLUS,
      true);

  expect_reason(encoded.c_str(), GoldenFrames::ack_cap_plus_v1);
  expect_contains(encoded, "ACK:CAP ");
  expect_contains(encoded, "fw=SW-HUB-1.0.0");
  expect_contains(encoded, "build=dev-local");
  expect_contains(encoded, "board=sonicwave_esp32s3_n16r8");
  expect_contains(encoded, "proto=1");
  expect_contains(encoded, "platform_model=PLUS");
  expect_contains(encoded, "laser_installed=1");
  expect_contains(encoded, "leave_stop_supported=1");
  expect_contains(encoded, "stream_control_supported=1");
  expect_not_contains(encoded, "measurement_health=");
  expect_not_contains(encoded, "degraded_start_available=");
  expect_not_contains(encoded, "degraded_start_enabled=");
  expect_not_contains(encoded, "ota_slot=");
  expect_no_laser_sensor_profile_fields(encoded);
  assert(encoded.length() + 1 <= ProtocolSupport::kCapTruthPayloadBudgetBytes);
}

void test_protocol_golden_frame_fixture_core_cases() {
  {
    const String encoded = CommandAckBuilder::cap(
        "SW-HUB-1.0.0",
        "dev-local",
        "sonicwave_esp32s3_n16r8",
        1,
        PlatformModel::PLUS,
        true);
    expect_reason(encoded.c_str(), GoldenFrames::ack_cap_plus_v1);
  }

  {
    PlatformSnapshot snapshot{};
    snapshot.topState = TopState::ARMED;
    snapshot.startReady = true;
    snapshot.laserAvailable = true;
    snapshot.measurementHealth = MeasurementHealthState::READY;
    snapshot.degradedStartAvailable = false;
    snapshot.degradedStartEnabled = false;
    snapshot.leaveStopEnabled = true;
    const String encoded = EventEncoder::encodeSnapshot(snapshot);
    expect_reason(encoded.c_str(), GoldenFrames::snapshot_slim_ready_v1);
  }

  {
    PlatformSnapshot snapshot{};
    snapshot.topState = TopState::FAULT_STOP;
    snapshot.startReady = false;
    snapshot.laserAvailable = false;
    snapshot.measurementHealth = MeasurementHealthState::FAULT;
    snapshot.degradedStartAvailable = true;
    snapshot.degradedStartEnabled = false;
    snapshot.leaveStopEnabled = true;
    const String encoded = EventEncoder::encodeSnapshot(snapshot);
    expect_reason(encoded.c_str(), GoldenFrames::snapshot_slim_fault_v1);
  }

  {
    Event stop{};
    stop.type = EventType::STOP;
    stop.fault = FaultCode::FALL_SUSPECTED;
    stop.safety = SafetySignalKind::ABNORMAL_STOP;
    stop.state = TopState::FAULT_STOP;
    std::snprintf(stop.stopReasonText, sizeof(stop.stopReasonText), "%s", "FALL_SUSPECTED");
    std::snprintf(stop.stopSourceText, sizeof(stop.stopSourceText), "%s", "BASELINE_MAIN_LOGIC");
    const String encoded = EventEncoder::encode(stop);
    expect_reason(encoded.c_str(), GoldenFrames::evt_stop_fall_suspected_v1);
  }
}

void test_protocol_encode_stream_contract() {
  Event event{};
  event.type = EventType::STREAM;
  event.sampleSeq = 7;
  event.ts_ms = 1234;
  event.measurementValid = false;
  event.ma12Ready = false;
  std::snprintf(event.measurementReason, sizeof(event.measurementReason), "%s", "READ_FAIL");

  String encoded = EventEncoder::encode(event);
  expect_contains(encoded, "EVT:STREAM ");
  expect_contains(encoded, "seq=7");
  expect_contains(encoded, "ts_ms=1234");
  expect_contains(encoded, "valid=0");
  expect_contains(encoded, "ma12_ready=0");
  expect_contains(encoded, "reason=READ_FAIL");
  expect_not_contains(encoded, "distance=");

  event.measurementValid = true;
  event.ma12Ready = true;
  event.distance = 12.345f;
  event.weightKg = 67.891f;
  event.ma12WeightKg = 66.543f;
  encoded = EventEncoder::encode(event);
  expect_contains(encoded, "valid=1");
  expect_contains(encoded, "distance_mm=1234.50");
  expect_not_contains(encoded, "distance=");
  expect_contains(encoded, "weight=67.89");
  expect_contains(encoded, "ma12=66.54");
  expect_not_contains(encoded, "reason=");
}

void test_protocol_encode_stop_and_safety_contract() {
  Event safety{};
  safety.type = EventType::SAFETY;
  safety.fault = FaultCode::USER_LEFT_PLATFORM;
  safety.safety = SafetySignalKind::RECOVERABLE_PAUSE;
  safety.state = TopState::RUNNING;
  safety.waveStopped = true;

  String encoded = EventEncoder::encode(safety);
  expect_contains(encoded, "EVT:SAFETY ");
  expect_contains(encoded, "reason=USER_LEFT_PLATFORM");
  expect_contains(encoded, "code=100");
  expect_contains(encoded, "effect=RECOVERABLE_PAUSE");
  expect_contains(encoded, "state=RUNNING");
  expect_contains(encoded, "wave=STOPPED");

  Event stop{};
  stop.type = EventType::STOP;
  stop.fault = FaultCode::FALL_SUSPECTED;
  stop.safety = SafetySignalKind::ABNORMAL_STOP;
  stop.state = TopState::FAULT_STOP;
  std::snprintf(stop.stopReasonText, sizeof(stop.stopReasonText), "%s", "FALL_SUSPECTED");
  std::snprintf(stop.stopSourceText, sizeof(stop.stopSourceText), "%s", "BASELINE_MAIN_LOGIC");

  encoded = EventEncoder::encode(stop);
  expect_contains(encoded, "EVT:STOP ");
  expect_contains(encoded, "stop_reason=FALL_SUSPECTED");
  expect_contains(encoded, "stop_source=BASELINE_MAIN_LOGIC");
  expect_contains(encoded, "code=101");
  expect_contains(encoded, "effect=ABNORMAL_STOP");
  expect_contains(encoded, "state=FAULT_STOP");
}

void test_hub_ack_builder_core_contracts() {
  String encoded = CommandAckBuilder::cap("1.2.3", "build-1", "sonicwave_esp32s3_n16r8", 1, PlatformModel::PLUS, true);
  expect_reason(encoded.c_str(), "ACK:CAP fw=1.2.3 build=build-1 board=sonicwave_esp32s3_n16r8 proto=1 platform_model=PLUS laser_installed=1 leave_stop_supported=1 stream_control_supported=1 cue_supported=1");

  encoded = CommandAckBuilder::cap("1.2.3", "build-1", "sonicwave_esp32s3_n16r8", 1, PlatformModel::BASE, false);
  expect_reason(encoded.c_str(), "ACK:CAP fw=1.2.3 build=build-1 board=sonicwave_esp32s3_n16r8 proto=1 platform_model=BASE laser_installed=0 leave_stop_supported=1 stream_control_supported=1 cue_supported=1");
  expect_not_contains(encoded, "measurement_health=");
  expect_not_contains(encoded, "degraded_start_available=");
  expect_not_contains(encoded, "degraded_start_enabled=");
  expect_not_contains(encoded, "ota_slot=");
  assert(encoded.length() + 1 <= ProtocolSupport::kCapTruthPayloadBudgetBytes);

  encoded = CommandAckBuilder::deviceConfig(PlatformModel::BASE, false);
  expect_reason(encoded.c_str(), "ACK:DEVICE_CONFIG platform_model=BASE laser_installed=0");

  encoded = CommandAckBuilder::deviceConfig(PlatformModel::PLUS, true);
  expect_reason(encoded.c_str(), "ACK:DEVICE_CONFIG platform_model=PLUS laser_installed=1");

  encoded = CommandAckBuilder::deviceProfileConfig(
      "GET", PlatformModel::BASE, SensorProfileId::NONE, 0);
  expect_reason(encoded.c_str(),
      "ACK:DEVICE_CONFIG op=GET schema=1 platform_model=BASE sensor_profile=NONE laser_installed=0 generation=0");
  assert(encoded.length() + 1 <= ProtocolSupport::kSingleNotifyPayloadBudget);

  encoded = CommandAckBuilder::deviceProfileConfig(
      "SET", PlatformModel::PLUS, SensorProfileId::CYD3S1612_IIC, UINT32_MAX);
  expect_reason(encoded.c_str(),
      "ACK:DEVICE_CONFIG op=SET schema=1 platform_model=PLUS sensor_profile=CYD3S1612_IIC laser_installed=1 generation=4294967295");
  assert(encoded.length() + 1 <= ProtocolSupport::kSingleNotifyPayloadBudget);

  encoded = CommandAckBuilder::deviceProfileConfigNack("SET", "INVALID_COMBINATION");
  expect_reason(encoded.c_str(), "NACK:DEVICE_CONFIG op=SET reason=INVALID_COMBINATION");
  encoded = CommandAckBuilder::deviceProfileConfigNack("GET", "CONFIG_ERROR");
  expect_reason(encoded.c_str(), "NACK:DEVICE_CONFIG op=GET reason=CONFIG_ERROR");

  PlatformSnapshot snapshot{};
  snapshot.degradedStartEnabled = true;
  snapshot.degradedStartAvailable = true;
  encoded = CommandAckBuilder::degradedStart(snapshot);
  expect_reason(encoded.c_str(), "ACK:DEGRADED_START enabled=1 available=1");

  snapshot.degradedStartEnabled = false;
  snapshot.degradedStartAvailable = false;
  encoded = CommandAckBuilder::degradedStart(snapshot);
  expect_reason(encoded.c_str(), "ACK:DEGRADED_START enabled=0 available=0");

  expect_reason(CommandAckBuilder::ok().c_str(), "ACK:OK");
  expect_reason(CommandAckBuilder::unsupported().c_str(), "NACK:UNSUPPORTED");
  expect_reason(CommandAckBuilder::simpleNack("INVALID_PARAM").c_str(), "NACK:INVALID_PARAM");
  expect_reason(CommandAckBuilder::simpleNack("").c_str(), "NACK:");
  expect_reason(CommandAckBuilder::startRejected(FaultCode::FAULT_LOCKED).c_str(), "NACK:FAULT_LOCKED");
  expect_reason(CommandAckBuilder::startRejected(FaultCode::NOT_ARMED).c_str(), "NACK:NOT_ARMED");

  encoded = CommandAckBuilder::deviceIdentity("sw1_b2de0cafc15d6c4e6c1bb70db34fafaf", 1);
  expect_reason(encoded.c_str(), GoldenFrames::ack_device_identity_v1);

  encoded = CommandAckBuilder::deviceSecurity(3, 2, 3, false);
  expect_reason(encoded.c_str(), "ACK:DEVICE_SECURITY v=1 app_sv=3 efuse_sv=2 floor_sv=3 app_gate=0");
}

void test_firmware_device_identity_contract() {
  const uint8_t baseMac[] = {0x24, 0x6f, 0x28, 0x12, 0x34, 0x56};
  String deviceId;
  assert(FirmwareDeviceIdentityProvider::deriveFromBaseMac(baseMac, deviceId));
  expect_reason(deviceId.c_str(), "sw1_b2de0cafc15d6c4e6c1bb70db34fafaf");
  String efuseDeviceId;
  assert(FirmwareDeviceIdentityProvider::readFromEfuse(efuseDeviceId));
  expect_reason(efuseDeviceId.c_str(), deviceId.c_str());
  assert(FirmwareDeviceIdentityProvider::isValid(deviceId));
  expect_reason(FirmwareDeviceIdentityProvider::logSuffix(deviceId).c_str(), "b34fafaf");
  assert(!FirmwareDeviceIdentityProvider::isValid("sw1_B2DE0CAFC15D6C4E6C1BB70DB34FAFAF"));
  assert(!FirmwareDeviceIdentityProvider::isValid("24:6f:28:12:34:56"));

  Command command{};
  String error;
  assert(CommandDecoder::decode("DEVICE:IDENTITY?", command, error));
  assert(command.type == CmdType::DEVICE_IDENTITY_QUERY);
  assert(!CommandDecoder::decode("DEVICE:IDENTITY? extra=1", command, error));
  assert(CommandDecoder::decode("DEVICE:SECURITY?", command, error));
  assert(command.type == CmdType::DEVICE_SECURITY_QUERY);
  assert(!CommandDecoder::decode("DEVICE:SECURITY? extra=1", command, error));

  FirmwareSecurityVersionFacts securityFacts{};
  assert(FirmwareSecurityVersionProvider::read(securityFacts));
  assert(securityFacts.appSecurityVersion == 3);
  assert(securityFacts.efuseSecurityVersion == 2);
  assert(securityFacts.currentSecurityVersion == 3);
  assert(!securityFacts.appAntiRollbackGate);
  expect_reason(FirmwareOtaManager::errorCodeName(FirmwareOtaError::ANTI_ROLLBACK_BLOCKED), "ANTI_ROLLBACK_BLOCKED");
}

void test_ble_identity_tag_contract() {
  for (size_t index = 0; index < IdentityTagVectors::kCount; ++index) {
    const auto& vector = IdentityTagVectors::kVectors[index];
    uint8_t payload[BleIdentityTag::kPayloadBytes]{};
    assert(BleIdentityTag::build(vector.firmwareDeviceId, vector.modelName, payload));
    assert(payload[0] == BleIdentityTag::kVersion);
    assert(payload[1] == vector.modelCode);
    assert(std::memcmp(payload, vector.payload, sizeof(payload)) == 0);
    assert(BleIdentityTag::isValidPayload(payload, sizeof(payload)));
    const std::string serviceData = BleIdentityTag::serviceData(payload);
    assert(serviceData.size() == BleIdentityTag::kPayloadBytes);
    assert(std::memcmp(serviceData.data(), payload, sizeof(payload)) == 0);
  }
  assert(BleIdentityTag::modelCodeForName("plus") == 2);
  assert(BleIdentityTag::modelCodeForName("unknown") == 0);
  assert(BleIdentityTag::kFlagsAdBytes + BleIdentityTag::kServiceDataAdBytes <=
         BleIdentityTag::kLegacyBlePayloadLimit);
}

void test_hub_ack_builder_calibration_contracts() {
  String encoded = CommandAckBuilder::calibrationPoint(
      3,
      1234,
      12.345f,
      67.891f,
      66.543f,
      true,
      false);
  expect_reason(
      encoded.c_str(),
      "ACK:CAL_POINT idx=3 ts=1234 d_mm=12.35 ref_kg=67.89 pred_kg=66.54 stable=1 valid=0");

  CalibrationModel model{};
  model.type = CalibrationModelType::QUADRATIC;
  model.referenceDistance = 10.12345f;
  model.coefficients[0] = 1.234567f;
  model.coefficients[1] = 2.345678f;
  model.coefficients[2] = 3.456789f;

  encoded = CommandAckBuilder::calibrationModel(model);
  expect_reason(
      encoded.c_str(),
      "ACK:CAL_MODEL type=QUADRATIC ref=10.1235 c0=1.234567 c1=2.345678 c2=3.456789 ready=1");

  encoded = CommandAckBuilder::calibrationSetModel(model);
  expect_reason(
      encoded.c_str(),
      "ACK:CAL_SET_MODEL type=QUADRATIC ref=10.1235 c0=1.234567 c1=2.345678 c2=3.456789 ready=1");

  encoded = CommandAckBuilder::calibrationSetModelRejected(CalibrationModelType::LINEAR, "NON_MONOTONIC");
  expect_reason(encoded.c_str(), "NACK:CAL_SET_MODEL type=LINEAR reason=NON_MONOTONIC");

  encoded = CommandAckBuilder::calibrationSetModelRejected(CalibrationModelType::QUADRATIC, "");
  expect_reason(encoded.c_str(), "NACK:CAL_SET_MODEL type=QUADRATIC reason=");
}

void test_hub_ack_builder_safety_contracts() {
  String encoded = CommandAckBuilder::fallStop(false, "WARNING_ONLY");
  expect_reason(encoded.c_str(), "ACK:FALL_STOP enabled=0 mode=WARNING_ONLY");

  encoded = CommandAckBuilder::fallStop(true, "ABNORMAL_STOP");
  expect_reason(encoded.c_str(), "ACK:FALL_STOP enabled=1 mode=ABNORMAL_STOP");

  encoded = CommandAckBuilder::leaveProtection(true, "ENABLED_PAUSE");
  expect_reason(
      encoded.c_str(),
      "ACK:LEAVE_PROTECTION enabled=1 supported=1 effect=ENABLED_PAUSE");

  encoded = CommandAckBuilder::leaveProtection(false, "WARNING_ONLY");
  expect_reason(
      encoded.c_str(),
      "ACK:LEAVE_PROTECTION enabled=0 supported=1 effect=WARNING_ONLY");

  encoded = CommandAckBuilder::motionSampling(true, true);
  expect_reason(encoded.c_str(), "ACK:MOTION_SAMPLING enabled=1 fall_action_suppressed=1");

  encoded = CommandAckBuilder::motionSampling(false, false);
  expect_reason(encoded.c_str(), "ACK:MOTION_SAMPLING enabled=0 fall_action_suppressed=0");

  encoded = CommandAckBuilder::streamSubscription(true, 10);
  expect_reason(encoded.c_str(), "ACK:STREAM enabled=1 supported=1 rate_hz=10");

  encoded = CommandAckBuilder::streamSubscription(false, ProtocolSupport::kStreamDefaultRateHz);
  expect_reason(encoded.c_str(), "ACK:STREAM enabled=0 supported=1 rate_hz=10");
}

void test_firmware_ota_begin_parser_and_data_frame() {
  FirmwareOtaBeginRequest request{};
  FirmwareOtaError error = FirmwareOtaError::NONE;
  const bool ok = FirmwareOtaManager::parseBeginRequest(
      "{\"type\":\"ota_begin\",\"protocol\":1,\"version\":\"1.0.1\",\"build_id\":\"build-1\",\"board\":\"sonicwave_esp32s3_n16r8\",\"size\":12,\"sha256\":\"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\",\"chunk_size\":244}",
      request,
      error);
  assert(ok);
  assert(error == FirmwareOtaError::NONE);
  assert(request.protocol == 1);
  expect_reason(request.version.c_str(), "1.0.1");
  expect_reason(request.buildId.c_str(), "build-1");
  expect_reason(request.board.c_str(), "sonicwave_esp32s3_n16r8");
  assert(request.size == 12);
  assert(request.chunkSize == 244);

  FirmwareOtaBeginRequest v2Request{};
  error = FirmwareOtaError::NONE;
  const bool v2Ok = FirmwareOtaManager::parseBeginRequest(
      "{\"type\":\"ota_begin\",\"p\":1,\"v\":\"SW-ESP32-1.0.2\",\"b\":\"ota-speed-v1\",\"bd\":\"sonicwave_esp32s3_n16r8\",\"s\":1063216,\"h\":\"5ce133b13ddce445bf8b596ff9e7a294adc63102db3d8e944a6eaf1d0213df0d\",\"c\":234,\"m\":\"wc\",\"w\":4,\"a\":16}",
      v2Request,
      error);
  assert(v2Ok);
  assert(error == FirmwareOtaError::NONE);
  assert(v2Request.protocol == 1);
  expect_reason(v2Request.version.c_str(), "SW-ESP32-1.0.2");
  expect_reason(v2Request.buildId.c_str(), "ota-speed-v1");
  expect_reason(v2Request.board.c_str(), "sonicwave_esp32s3_n16r8");
  assert(v2Request.size == 1063216);
  assert(v2Request.chunkSize == 234);
  assert(v2Request.transferMode == FirmwareOtaTransferMode::WRITE_COMMAND);
  assert(v2Request.windowSize == 4);
  assert(v2Request.ackIntervalChunks == 16);

  const uint8_t raw[] = {
      0x02, 0x00, 0x00, 0x00,
      0x0c, 0x00, 0x00, 0x00,
      0x03, 0x00,
      0xaa, 0xbb, 0xcc,
  };
  FirmwareOtaDataFrame frame{};
  assert(FirmwareOtaManager::parseDataFrame(raw, sizeof(raw), frame));
  assert(frame.seq == 2);
  assert(frame.offset == 12);
  assert(frame.length == 3);
  assert(frame.payload[0] == 0xaa);
  assert(frame.payload[2] == 0xcc);
}

void test_firmware_ota_runtime_status_frames_fit_att_budget() {
  constexpr size_t kAttPayloadBudget = 244;
  const char* states[] = {
      "PREPARED",
      "VERIFYING",
      "READY_TO_REBOOT",
      "REBOOTING",
  };
  for (const char* state : states) {
    String frame = "{\"type\":\"ota_status\",\"st\":\"";
    frame += state;
    frame += "\",\"r\":1066992,\"s\":1066992}";
    assert(frame.length() <= kAttPayloadBudget);
  }
}

class RecordingOtaSink : public FirmwareOtaStatusSink {
public:
  void notifyOtaStatus(const String& json) override {
    last = json;
    frames += 1;
  }
  String last;
  int frames = 0;
};

constexpr const char* kOtaZeroSha256 =
    "0000000000000000000000000000000000000000000000000000000000000000";

void reset_ota_stubs() {
  boot_partition_stub = running_partition_stub;
  set_boot_partition_result_stub = ESP_OK;
  set_boot_partition_calls_stub = 0;
  ota_begin_calls_stub = 0;
  ota_abort_calls_stub = 0;
  mark_valid_calls_stub = 0;
  running_image_state_stub = ESP_OTA_IMG_VALID;
}

bool boot_selects(const esp_partition_t& partition) {
  return boot_partition_stub.address == partition.address;
}

String ota_begin_json() {
  String json = "{\"type\":\"ota_begin\",\"protocol\":1,\"version\":\"1.0.1\",\"build_id\":\"b1\",";
  json += "\"board\":\"sonicwave_esp32s3_n16r8\",\"size\":3,\"sha256\":\"";
  json += kOtaZeroSha256;
  json += "\",\"chunk_size\":244}";
  return json;
}

// The mbedtls host stub finishes every digest as 32 zero bytes, so the zero
// sha256 above is the "matching" image hash for this fake transfer.
void drive_ota_to_receiving(FirmwareOtaManager& manager, RecordingOtaSink& sink) {
  manager.begin(nullptr, &sink);
  assert(manager.handleControlJson(ota_begin_json()) == FirmwareOtaError::NONE);
  const uint8_t frame[] = {0, 0, 0, 0, 0, 0, 0, 0, 3, 0, 0x11, 0x22, 0x33};
  assert(manager.handleDataFrame(frame, sizeof(frame)) == FirmwareOtaError::NONE);
  assert(manager.state() == FirmwareOtaState::RECEIVING);
}

void drive_ota_to_ready_to_reboot(FirmwareOtaManager& manager, RecordingOtaSink& sink) {
  drive_ota_to_receiving(manager, sink);
  String end = "{\"type\":\"ota_end\",\"size\":3,\"sha256\":\"";
  end += kOtaZeroSha256;
  end += "\"}";
  assert(manager.handleControlJson(end) == FirmwareOtaError::NONE);
  assert(manager.state() == FirmwareOtaState::READY_TO_REBOOT);
  assert(boot_selects(update_partition_stub));
}

void test_firmware_ota_abort_after_verify_restores_boot_partition() {
  reset_ota_stubs();
  FirmwareOtaManager manager;
  RecordingOtaSink sink;
  drive_ota_to_ready_to_reboot(manager, sink);
  const int bootSetsBeforeAbort = set_boot_partition_calls_stub;

  manager.handleControlJson("{\"type\":\"ota_abort\",\"reason\":\"USER_CANCEL\"}");
  assert(manager.state() == FirmwareOtaState::FAILED);
  assert(boot_selects(running_partition_stub));
  assert(set_boot_partition_calls_stub == bootSetsBeforeAbort + 1);
  assert(mark_valid_calls_stub == 1);
  expect_contains(sink.last, "\"code\":\"USER_CANCEL\"");
  expect_contains(sink.last, "\"state\":\"FAILED\"");
}

void test_firmware_ota_app_abort_after_verify_keeps_current_version() {
  reset_ota_stubs();
  FirmwareOtaManager manager;
  RecordingOtaSink sink;
  drive_ota_to_ready_to_reboot(manager, sink);
  manager.handleControlJson("{\"type\":\"ota_abort\",\"reason\":\"APP_ABORT\"}");
  assert(manager.state() == FirmwareOtaState::FAILED);
  assert(boot_selects(running_partition_stub));
  expect_contains(sink.last, "\"code\":\"APP_ABORT\"");
}

void test_firmware_ota_disconnect_after_verify_keeps_current_version() {
  reset_ota_stubs();
  FirmwareOtaManager manager;
  RecordingOtaSink sink;
  drive_ota_to_ready_to_reboot(manager, sink);
  manager.onBleDisconnected();
  assert(manager.state() == FirmwareOtaState::FAILED);
  assert(boot_selects(running_partition_stub));
  expect_contains(sink.last, "\"code\":\"BLE_DISCONNECTED\"");
}

void test_firmware_ota_pending_verify_running_image_is_not_reconfirmed() {
  reset_ota_stubs();
  FirmwareOtaManager manager;
  RecordingOtaSink sink;
  drive_ota_to_ready_to_reboot(manager, sink);
  running_image_state_stub = ESP_OTA_IMG_PENDING_VERIFY;
  manager.handleControlJson("{\"type\":\"ota_abort\",\"reason\":\"USER_CANCEL\"}");
  assert(boot_selects(running_partition_stub));
  assert(mark_valid_calls_stub == 0);
}

void test_firmware_ota_restore_failure_is_reported_and_retried_before_begin() {
  reset_ota_stubs();
  FirmwareOtaManager manager;
  RecordingOtaSink sink;
  drive_ota_to_ready_to_reboot(manager, sink);

  set_boot_partition_result_stub = -1;
  manager.handleControlJson("{\"type\":\"ota_abort\",\"reason\":\"USER_CANCEL\"}");
  assert(manager.state() == FirmwareOtaState::FAILED);
  assert(boot_selects(update_partition_stub));
  expect_contains(sink.last, "\"code\":\"BOOT_SWITCH_FAILED\"");
  expect_contains(sink.last, "\"message\":\"abort_restore_failed\"");
  expect_not_contains(sink.last, "USER_CANCEL");

  // A retry must not erase the partition the bootloader is still told to start.
  const int beginsBeforeRetry = ota_begin_calls_stub;
  assert(manager.handleControlJson(ota_begin_json()) == FirmwareOtaError::BOOT_SWITCH_FAILED);
  assert(ota_begin_calls_stub == beginsBeforeRetry);
  expect_contains(sink.last, "\"message\":\"begin_boot_restore_failed\"");

  // Once the restore succeeds the retry proceeds.
  set_boot_partition_result_stub = ESP_OK;
  assert(manager.handleControlJson(ota_begin_json()) == FirmwareOtaError::NONE);
  assert(boot_selects(running_partition_stub));
  assert(ota_begin_calls_stub == beginsBeforeRetry + 1);
  assert(manager.state() == FirmwareOtaState::PREPARED);
}

void test_firmware_ota_abort_during_transfer_only_releases_handle() {
  reset_ota_stubs();
  FirmwareOtaManager manager;
  RecordingOtaSink sink;
  drive_ota_to_receiving(manager, sink);
  manager.handleControlJson("{\"type\":\"ota_abort\",\"reason\":\"SOMETHING_NEW\"}");
  assert(manager.state() == FirmwareOtaState::FAILED);
  assert(ota_abort_calls_stub == 1);
  assert(set_boot_partition_calls_stub == 0);
  assert(boot_selects(running_partition_stub));
  expect_contains(sink.last, "\"code\":\"APP_ABORT\"");

  // FAILED -> abort again: no further flash side effect.
  manager.handleControlJson("{\"type\":\"ota_abort\",\"reason\":\"USER_CANCEL\"}");
  assert(ota_abort_calls_stub == 1);
  assert(set_boot_partition_calls_stub == 0);
}

void test_firmware_ota_abort_in_idle_is_status_only() {
  reset_ota_stubs();
  FirmwareOtaManager manager;
  RecordingOtaSink sink;
  manager.begin(nullptr, &sink);
  assert(manager.handleControlJson("{\"type\":\"ota_abort\",\"reason\":\"USER_CANCEL\"}") == FirmwareOtaError::NONE);
  assert(manager.state() == FirmwareOtaState::IDLE);
  expect_contains(sink.last, "\"type\":\"ota_status\"");
  expect_contains(sink.last, "\"st\":\"IDLE\"");
  assert(set_boot_partition_calls_stub == 0);
  assert(ota_abort_calls_stub == 0);
}

// A data write dropped by the BLE callback (Bluedroid BTC task, core 0) is
// only recorded there; the session fails when the OTA task services the
// record, so esp_ota_abort() / the boot restore never run beside the OTA
// task's own esp_ota_write() / esp_ota_end().
void test_firmware_ota_rx_overflow_while_receiving_fails_on_ota_task() {
  reset_ota_stubs();
  FirmwareOtaManager manager;
  RecordingOtaSink sink;
  drive_ota_to_receiving(manager, sink);
  const int framesBeforeOverflow = sink.frames;

  // Producer side: several rejected writes, no OTA side effect.
  manager.noteRxQueueRejected();
  manager.noteRxQueueRejected();
  manager.noteRxQueueRejected();
  assert(manager.state() == FirmwareOtaState::RECEIVING);
  assert(ota_abort_calls_stub == 0);
  assert(sink.frames == framesBeforeOverflow);

  // OTA task side: one RX_QUEUE_FULL failure for all of them.
  assert(manager.servicePendingRxOverflow());
  assert(manager.state() == FirmwareOtaState::FAILED);
  assert(ota_abort_calls_stub == 1);
  assert(set_boot_partition_calls_stub == 0);
  assert(boot_selects(running_partition_stub));
  assert(sink.frames == framesBeforeOverflow + 1);
  expect_contains(sink.last, "\"code\":\"RX_QUEUE_FULL\"");
  expect_contains(sink.last, "\"message\":\"rx_queue_full\"");
  expect_contains(sink.last, "\"state\":\"FAILED\"");

  // Serviced once: nothing pending afterwards.
  assert(!manager.servicePendingRxOverflow());
  assert(ota_abort_calls_stub == 1);
  assert(sink.frames == framesBeforeOverflow + 1);
}

void test_firmware_ota_rx_overflow_after_verify_keeps_current_version() {
  reset_ota_stubs();
  FirmwareOtaManager manager;
  RecordingOtaSink sink;
  drive_ota_to_ready_to_reboot(manager, sink);
  const int bootSetsBeforeOverflow = set_boot_partition_calls_stub;

  manager.noteRxQueueRejected();
  assert(manager.state() == FirmwareOtaState::READY_TO_REBOOT);
  assert(boot_selects(update_partition_stub));
  assert(set_boot_partition_calls_stub == bootSetsBeforeOverflow);

  assert(manager.servicePendingRxOverflow());
  assert(manager.state() == FirmwareOtaState::FAILED);
  assert(boot_selects(running_partition_stub));
  assert(set_boot_partition_calls_stub == bootSetsBeforeOverflow + 1);
  assert(mark_valid_calls_stub == 1);
  expect_contains(sink.last, "\"code\":\"RX_QUEUE_FULL\"");
}

void test_firmware_ota_rx_overflow_after_verify_restore_failure_is_reported() {
  reset_ota_stubs();
  FirmwareOtaManager manager;
  RecordingOtaSink sink;
  drive_ota_to_ready_to_reboot(manager, sink);

  set_boot_partition_result_stub = -1;
  manager.noteRxQueueRejected();
  assert(manager.servicePendingRxOverflow());
  assert(manager.state() == FirmwareOtaState::FAILED);
  assert(boot_selects(update_partition_stub));
  expect_contains(sink.last, "\"code\":\"BOOT_SWITCH_FAILED\"");
  expect_contains(sink.last, "\"message\":\"abort_restore_failed\"");
  expect_not_contains(sink.last, "RX_QUEUE_FULL");
}

void test_firmware_ota_rx_overflow_without_transfer_is_dropped() {
  reset_ota_stubs();
  FirmwareOtaManager manager;
  RecordingOtaSink sink;
  manager.begin(nullptr, &sink);

  // Data written with no session (IDLE): serviced as a no-op and cleared, so
  // it cannot fail a session that starts afterwards.
  manager.noteRxQueueRejected();
  assert(!manager.servicePendingRxOverflow());
  assert(manager.state() == FirmwareOtaState::IDLE);
  assert(sink.frames == 0);
  assert(ota_abort_calls_stub == 0);

  assert(manager.handleControlJson(ota_begin_json()) == FirmwareOtaError::NONE);
  assert(!manager.servicePendingRxOverflow());
  assert(manager.state() == FirmwareOtaState::PREPARED);
}

}  // namespace

int main() {
  test_presence_enter_exit();
  test_presence_deadband_and_zero_confirm();
  test_presence_counter_wrapper_enter_exit();
  test_presence_counter_wrapper_deadband_reset_and_saturation();
  test_baseline_window_hold();
  test_baseline_confirm_and_latch();
  test_baseline_invalid_and_saturation();
  test_stable_window_metrics_current_window();
  test_stable_window_metrics_ring_head();
  test_stable_window_invalid_window();
  test_stable_window_trimmed_mean();
  test_calibration_runtime_weight_and_clamp();
  test_calibration_runtime_effective_zero();
  test_calibration_runtime_effective_zero_fallback_and_lock();
  test_laser_sensor_profile_wang_wtx_j100_decode_contract();
  test_fall_stop_action_decision();
  test_stop_reason_and_source_fallbacks();
  test_stop_outcome_summary_evaluator();
  test_measurement_health_startup_and_ready();
  test_measurement_health_startup_fault_after_grace();
  test_measurement_health_runtime_fault_and_recovery();
  test_measurement_health_no_laser_is_fault();
  test_measurement_probe_policy_waits_for_confirmed_fault();
  test_measurement_probe_policy_opens_after_timeout_threshold();
  test_measurement_probe_policy_skips_until_probe_due();
  test_measurement_probe_policy_probe_failure_and_recovery();
  test_measurement_probe_policy_open_non_timeout_failure_stays_low_frequency();
  test_measurement_probe_policy_ignores_non_timeout_and_resets_when_ineligible();
  test_degraded_start_policy_profiles();
  test_user_left_policy_actions();
  test_protocol_parse_core_commands();
  test_model_repair_commands();
  test_protocol_parse_config_and_safety_commands();
  test_protocol_parse_legacy_commands();
  test_protocol_encode_snapshot_contract();
  test_protocol_snapshot_contract_spec_required_slim_fields();
  test_protocol_ack_cap_contract_stays_bootstrap_truth();
  test_protocol_golden_frame_fixture_core_cases();
  test_protocol_encode_stream_contract();
  test_protocol_encode_stop_and_safety_contract();
  test_hub_ack_builder_core_contracts();
  test_firmware_device_identity_contract();
  test_ble_identity_tag_contract();
  test_hub_ack_builder_calibration_contracts();
  test_hub_ack_builder_safety_contracts();
  test_firmware_ota_begin_parser_and_data_frame();
  test_firmware_ota_runtime_status_frames_fit_att_budget();
  test_firmware_ota_abort_after_verify_restores_boot_partition();
  test_firmware_ota_app_abort_after_verify_keeps_current_version();
  test_firmware_ota_disconnect_after_verify_keeps_current_version();
  test_firmware_ota_pending_verify_running_image_is_not_reconfirmed();
  test_firmware_ota_restore_failure_is_reported_and_retried_before_begin();
  test_firmware_ota_abort_during_transfer_only_releases_handle();
  test_firmware_ota_abort_in_idle_is_status_only();
  test_firmware_ota_rx_overflow_while_receiving_fails_on_ota_task();
  test_firmware_ota_rx_overflow_after_verify_keeps_current_version();
  test_firmware_ota_rx_overflow_after_verify_restore_failure_is_reported();
  test_firmware_ota_rx_overflow_without_transfer_is_dropped();
  std::cout << "evaluator unit tests passed\n";
  return 0;
}
"""


def load_golden_frames() -> list[dict[str, object]]:
  if not GOLDEN_FRAME_FIXTURE.exists():
    raise FileNotFoundError(f"golden frame fixture not found: {GOLDEN_FRAME_FIXTURE}")

  cases: list[dict[str, object]] = []
  seen_ids: set[str] = set()
  for line_number, raw_line in enumerate(GOLDEN_FRAME_FIXTURE.read_text(encoding="utf-8").splitlines(), start=1):
    line = raw_line.strip()
    if not line or line.startswith("#"):
      continue
    case = json.loads(line)
    case_id = required_string(case, "id", line_number)
    if case_id in seen_ids:
      raise AssertionError(f"duplicate golden frame id: {case_id}")
    seen_ids.add(case_id)

    frame = required_string(case, "frame", line_number)
    direction = required_string(case, "direction", line_number)
    required_string(case, "kind", line_number)
    required_int(case, "budget_bytes", line_number)
    required_string_list(case, "required", line_number)
    required_string_list(case, "forbidden", line_number)

    if direction != "device_to_app":
      raise AssertionError(f"{case_id}: Phase 2 only validates device_to_app frames")
    if len(frame) + 1 > required_int(case, "budget_bytes", line_number):
      raise AssertionError(f"{case_id}: frame exceeds payload budget")
    for field in required_string_list(case, "required", line_number):
      if f"{field}=" not in frame:
        raise AssertionError(f"{case_id}: missing required field {field}")
    for field in required_string_list(case, "forbidden", line_number):
      if f"{field}=" in frame:
        raise AssertionError(f"{case_id}: forbidden field present {field}")
    cases.append(case)

  if not cases:
    raise AssertionError("golden frame fixture is empty")
  return cases


def load_identity_tag_vectors() -> list[dict[str, object]]:
  if not IDENTITY_TAG_VECTOR_FIXTURE.exists():
    raise FileNotFoundError(f"identity tag vector fixture not found: {IDENTITY_TAG_VECTOR_FIXTURE}")

  document = json.loads(IDENTITY_TAG_VECTOR_FIXTURE.read_text(encoding="utf-8"))
  if document.get("schemaVersion") != 1 or document.get("contract") != "identity_tag_v1":
    raise AssertionError("identity tag vector fixture has an unsupported contract")
  vectors = document.get("vectors")
  if not isinstance(vectors, list) or not vectors:
    raise AssertionError("identity tag vector fixture has no vectors")

  seen_ids: set[str] = set()
  for index, vector in enumerate(vectors, start=1):
    if not isinstance(vector, dict):
      raise AssertionError(f"identity tag vector {index}: expected object")
    vector_id = required_string(vector, "vectorId", index)
    if vector_id in seen_ids:
      raise AssertionError(f"duplicate identity tag vector id: {vector_id}")
    seen_ids.add(vector_id)
    firmware_device_id = required_string(vector, "firmwareDeviceId", index)
    model_name = required_string(vector, "modelName", index)
    model_code = required_int(vector, "modelCode", index)
    tag_hex = required_string(vector, "tagHex", index)
    payload_hex = required_string(vector, "payloadHex", index)
    if not re.fullmatch(r"sw1_[a-f0-9]{32}", firmware_device_id):
      raise AssertionError(f"{vector_id}: invalid firmwareDeviceId")
    if not 0 <= model_code <= 255:
      raise AssertionError(f"{vector_id}: invalid modelCode")
    if not re.fullmatch(r"[A-F0-9]{16}", tag_hex):
      raise AssertionError(f"{vector_id}: invalid tagHex")
    if not re.fullmatch(r"[A-F0-9]{20}", payload_hex):
      raise AssertionError(f"{vector_id}: invalid payloadHex")
    if payload_hex[:2] != "01" or int(payload_hex[2:4], 16) != model_code or payload_hex[4:] != tag_hex:
      raise AssertionError(f"{vector_id}: payload fields do not match vector metadata")
    calculated_tag = hashlib.sha256(
        f"SW-BLE-IDENTITY-TAG-V1:{firmware_device_id}".encode("utf-8")
    ).hexdigest()[:16].upper()
    if calculated_tag != tag_hex:
      raise AssertionError(f"{vector_id}: tagHex does not match the identity tag algorithm")
    if model_name not in {"BASE", "PLUS", "PRO", "ULTRA"}:
      raise AssertionError(f"{vector_id}: unsupported modelName")
  return vectors


def required_string(case: dict[str, object], field: str, line_number: int) -> str:
  value = case.get(field)
  if not isinstance(value, str) or not value:
    raise AssertionError(f"line {line_number}: missing string field {field}")
  return value


def required_int(case: dict[str, object], field: str, line_number: int) -> int:
  value = case.get(field)
  if not isinstance(value, int):
    raise AssertionError(f"line {line_number}: missing int field {field}")
  return value


def required_string_list(case: dict[str, object], field: str, line_number: int) -> list[str]:
  value = case.get(field)
  if not isinstance(value, list) or any(not isinstance(item, str) for item in value):
    raise AssertionError(f"line {line_number}: missing string list field {field}")
  return value


def golden_frame_constants(cases: list[dict[str, object]]) -> str:
  by_id = {required_string(case, "id", 0): required_string(case, "frame", 0) for case in cases}
  required_ids = [
    "ack_cap_plus_v1",
    "ack_device_identity_v1",
    "snapshot_slim_ready_v1",
    "snapshot_slim_fault_v1",
    "evt_stop_fall_suspected_v1",
  ]
  missing = [case_id for case_id in required_ids if case_id not in by_id]
  if missing:
    raise AssertionError(f"missing golden frame ids: {', '.join(missing)}")

  lines = [
    "#pragma once",
    "",
    "namespace GoldenFrames {",
  ]
  for case_id in required_ids:
    lines.append(f'constexpr const char* {case_id} = "{escape_cpp_string(by_id[case_id])}";')
  lines.append("}  // namespace GoldenFrames")
  lines.append("")
  return "\n".join(lines)


def identity_tag_vector_constants(vectors: list[dict[str, object]]) -> str:
  lines = [
    "#pragma once",
    "",
    "#include <cstddef>",
    "#include <cstdint>",
    "",
    "namespace IdentityTagVectors {",
    "struct Vector {",
    "  const char* firmwareDeviceId;",
    "  const char* modelName;",
    "  uint8_t modelCode;",
    "  uint8_t payload[10];",
    "};",
    "",
    "constexpr Vector kVectors[] = {",
  ]
  for vector in vectors:
    payload = bytes.fromhex(required_string(vector, "payloadHex", 0))
    values = ", ".join(f"0x{value:02x}" for value in payload)
    lines.append(
        "  {"
        f'"{escape_cpp_string(required_string(vector, "firmwareDeviceId", 0))}", '
        f'"{escape_cpp_string(required_string(vector, "modelName", 0))}", '
        f'{required_int(vector, "modelCode", 0)}, '
        f"{{{values}}}"
        "},"
    )
  lines.extend([
    "};",
    "constexpr size_t kCount = sizeof(kVectors) / sizeof(kVectors[0]);",
    "}  // namespace IdentityTagVectors",
    "",
  ])
  return "\n".join(lines)


def mbedtls_sha256_stub(vectors: list[dict[str, object]]) -> str:
  lines = [MBEDTLS_SHA256_STUB_PREFIX]
  for index, vector in enumerate(vectors):
    source = (
        "SW-BLE-IDENTITY-TAG-V1:"
        + required_string(vector, "firmwareDeviceId", index)
    ).encode("utf-8")
    digest = hashlib.sha256(source).digest()
    input_values = ",".join(f"0x{value:02x}" for value in source)
    digest_values = ",".join(f"0x{value:02x}" for value in digest)
    lines.extend([
      f"  static const uint8_t tagInput{index}[] = {{{input_values}}};",
      f"  static const uint8_t tagDigest{index}[] = {{{digest_values}}};",
      f"  if (length == sizeof(tagInput{index}) && std::memcmp(input, tagInput{index}, sizeof(tagInput{index})) == 0) {{",
      f"    std::memcpy(output, tagDigest{index}, sizeof(tagDigest{index}));",
      "    return 0;",
      "  }",
    ])
  lines.append(MBEDTLS_SHA256_STUB_SUFFIX)
  return "\n".join(lines)


def escape_cpp_string(value: str) -> str:
  return value.replace("\\", "\\\\").replace('"', '\\"')


def run() -> None:
  golden_frames = load_golden_frames()
  identity_tag_vectors = load_identity_tag_vectors()
  with tempfile.TemporaryDirectory(prefix="sw_eval_tests_") as temp_dir:
    temp = Path(temp_dir)
    (temp / "Arduino.h").write_text(ARDUINO_STUB, encoding="utf-8")
    (temp / "Preferences.h").write_text(PREFERENCES_STUB, encoding="utf-8")
    (temp / "esp_err.h").write_text(ESP_ERR_STUB, encoding="utf-8")
    (temp / "esp_heap_caps.h").write_text(ESP_HEAP_CAPS_STUB, encoding="utf-8")
    (temp / "esp_partition.h").write_text(ESP_PARTITION_STUB, encoding="utf-8")
    (temp / "esp_ota_ops.h").write_text(ESP_OTA_OPS_STUB, encoding="utf-8")
    (temp / "esp_mac.h").write_text(ESP_MAC_STUB, encoding="utf-8")
    (temp / "esp_efuse.h").write_text(ESP_EFUSE_STUB, encoding="utf-8")
    (temp / "mbedtls").mkdir()
    (temp / "mbedtls/sha256.h").write_text(
        mbedtls_sha256_stub(identity_tag_vectors), encoding="utf-8"
    )
    (temp / "GoldenFrames.h").write_text(golden_frame_constants(golden_frames), encoding="utf-8")
    (temp / "IdentityTagVectors.h").write_text(
        identity_tag_vector_constants(identity_tag_vectors), encoding="utf-8"
    )
    main_cpp = temp / "evaluator_tests.cpp"
    main_cpp.write_text(TEST_MAIN, encoding="utf-8")
    binary = temp / "evaluator_tests"

    cmd = [
      "g++",
      "-std=c++17",
      '-DFW_VER="SW-ESP32-0.0.0"', '-DFW_BUILD_ID="host-evaluator-test"',
      "-Wall",
      "-Wextra",
      "-Werror",
      "-I",
      str(temp),
      "-I",
      str(ROOT / "src"),
      str(main_cpp),
      str(ROOT / "src/core/ProtocolSupport.cpp"),
      str(ROOT / "src/core/ProtocolBoundary.cpp"),
      str(ROOT / "src/core/CommandDecoder.cpp"),
      str(ROOT / "src/services/DeviceConfigCommandService.cpp"),
      str(ROOT / "src/core/EventEncoder.cpp"),
      str(ROOT / "src/modules/laser/PresenceContractEvaluator.cpp"),
      str(ROOT / "src/modules/laser/BaselineEvidenceEvaluator.cpp"),
      str(ROOT / "src/modules/laser/LaserStableWindow.cpp"),
      str(ROOT / "src/modules/laser/LaserSensorProfile.cpp"),
      str(ROOT / "src/modules/laser/CalibrationRuntime.cpp"),
      str(ROOT / "src/modules/laser/MeasurementAvailabilityProbePolicy.cpp"),
      str(ROOT / "src/modules/laser/MeasurementHealthStateMachine.cpp"),
      str(ROOT / "src/modules/laser/StopOutcomeSummaryEvaluator.cpp"),
      str(ROOT / "src/core/RuntimeProtectionPolicy.cpp"),
      str(ROOT / "src/core/SafetyActionContractEvaluator.cpp"),
      str(ROOT / "src/core/FirmwareDeviceIdentityProvider.cpp"),
      str(ROOT / "src/core/FirmwareSecurityVersionProvider.cpp"),
      str(ROOT / "src/transport/ble/BleIdentityTag.cpp"),
      str(ROOT / "src/ota/FirmwareRollbackConfirmation.cpp"),
      str(ROOT / "src/ota/FirmwareOtaManager.cpp"),
      str(ROOT / "src/ota/FirmwareOtaAbortPolicy.cpp"),
      str(ROOT / "src/ota/FirmwareOtaTypes.cpp"),
      "-o",
      str(binary),
    ]
    subprocess.run(cmd, check=True, cwd=ROOT)
    subprocess.run([str(binary)], check=True, cwd=ROOT)


if __name__ == "__main__":
  run()
