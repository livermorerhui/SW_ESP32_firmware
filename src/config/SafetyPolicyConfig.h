#pragma once
#include <stdint.h>

// Safety timing and policy switches owned by SystemStateMachine and the
// runtime protection policy. Changing a value here changes device safety
// behaviour: review against docs/02_safety_state/firmware_safety_behavior.md.

// ===== Safety =====
#define FAULT_COOLDOWN_MS     3000
#define CLEAR_CONFIRM_MS      1000
static constexpr uint32_t MOTION_SAMPLING_SUPPRESSED_FALL_NOTICE_INTERVAL_MS = 1000UL;
static constexpr bool MOTION_SAFETY_SHADOW_RUNTIME_ENABLED = true;
static constexpr uint32_t MOTION_SAFETY_SHADOW_LOG_INTERVAL_MS = 2000UL;
static constexpr bool MOTION_SAFETY_SHADOW_VERBOSE_RESET_LOG = false;
// 摔倒停波保护默认开启：达到跌倒危险停波候选时执行真实停波动作。
static constexpr bool FALL_STOP_ENABLED_DEFAULT = true;
// 律动离开保护默认开启：用户离开平台时执行可恢复暂停 / 停波动作。
static constexpr bool LEAVE_STOP_ENABLED_DEFAULT = true;

// ===== Safety Policy（Task-4 对齐）=====
// 用户离台默认走“可恢复暂停”风格：停波，但不进入异常停机。
static constexpr bool SAFETY_POLICY_USER_LEFT_RECOVERABLE_PAUSE = true;
// 跌倒疑似默认走“异常停机”风格：停波并进入 FAULT_STOP。
static constexpr bool SAFETY_POLICY_FALL_ABNORMAL_STOP = true;
// BLE 断连策略需要显式区分：
// - WARNING_ONLY：仅提醒，不主动停波（更接近未来 device-owned session 方向）
// - RECOVERABLE_PAUSE：断连即停波，但不进入 fault cooldown（当前 APP-driven 默认）
// - BLOCKING_FAULT：断连即停波，并进入 fault cooldown
enum class BleDisconnectWavePolicy : uint8_t {
  WARNING_ONLY = 0,
  RECOVERABLE_PAUSE = 1,
  BLOCKING_FAULT = 2,
};
static constexpr BleDisconnectWavePolicy SAFETY_POLICY_BLE_DISCONNECT_WAVE_POLICY =
    BleDisconnectWavePolicy::RECOVERABLE_PAUSE;
// The disconnect cue contract requires WAVE to be silent before the cue is
// emitted. A WARNING_ONLY BLE disconnect policy would leave WAVE running and
// violate that ordering, so reject that combination at compile time.
static_assert(
    SAFETY_POLICY_BLE_DISCONNECT_WAVE_POLICY != BleDisconnectWavePolicy::WARNING_ONLY,
    "WARNING_ONLY BLE disconnect policy is incompatible with disconnect cue sequencing");
// 测量不可用默认仅告警，不强制停波；产品策略可按需改为 true。
static constexpr bool SAFETY_POLICY_MEASUREMENT_UNAVAILABLE_STOPS_WAVE = false;
