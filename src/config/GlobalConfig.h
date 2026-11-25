#pragma once
#include <Arduino.h>
#include "FirmwareIdentity.h"

// ===== Versions =====
#ifndef FW_BOARD_ID
#define FW_BOARD_ID   "sonicwave_esp32s3_n16r8"
#endif
#define PROTO_VER     2

// ===== I2S =====
#define I2S_PORT        I2S_NUM_0
#define SAMPLE_RATE     16000
#define BUFFER_LEN      128
#define WAVE_I2S_SAMPLE_BITS 16
#define WAVE_INTENSITY_MAX 120

#define I2S_BCLK_PIN    1
#define I2S_LRCK_PIN    21
#define I2S_DOUT_PIN    2

// ===== Wave Ramp =====
static constexpr uint32_t RAMP_START_TIME_MS = 800UL;
static constexpr uint32_t RAMP_STOP_TIME_MS = 500UL;
static constexpr uint32_t RAMP_UPDATE_INTERVAL_MS = 10UL;
static constexpr float RAMP_FREQ_STEP_HZ = 0.5f;

// ===== Laser / Modbus =====
#define RX_PIN 17
#define TX_PIN 18
#define I2C_SCL_PIN 15
#define I2C_SDA_PIN 16
#define MODBUS_BAUD 9600
#define MODBUS_SLAVE_ID 1
#define REG_DISTANCE 0x0064

// Legacy images select one compile-time backend. The unified image compiles
// both transports and selects exactly one at boot after an explicit probe.
#if (defined(SW_DISTANCE_BACKEND_CYD3S1612_IIC) && defined(SW_DISTANCE_BACKEND_485)) || \
    (defined(SW_DISTANCE_BACKEND_UNIFIED) && \
     (defined(SW_DISTANCE_BACKEND_CYD3S1612_IIC) || defined(SW_DISTANCE_BACKEND_485)))
#error "Select one distance backend mode"
#endif
#if !defined(SW_DISTANCE_BACKEND_CYD3S1612_IIC) && \
    !defined(SW_DISTANCE_BACKEND_485) && !defined(SW_DISTANCE_BACKEND_UNIFIED)
#define SW_DISTANCE_BACKEND_485 1
#endif
#if defined(SW_DISTANCE_BACKEND_CYD3S1612_IIC)
static constexpr bool DISTANCE_BACKEND_CYD3S1612_IIC = true;
#else
static constexpr bool DISTANCE_BACKEND_CYD3S1612_IIC = false;
#endif
#if defined(SW_DISTANCE_BACKEND_UNIFIED)
static constexpr bool DISTANCE_BACKEND_UNIFIED = true;
#else
static constexpr bool DISTANCE_BACKEND_UNIFIED = false;
#endif

// ===== Board indicators =====
static constexpr uint8_t BOARD_RGB_LED_PIN = 48;
// Continuous measurement plane now polls independently from the slower
// baseline/rhythm-state evaluation path. This keeps live distance/weight/MA12
// samples flowing without forcing the legacy stable/baseline semantics to run
// at the same cadence.
static constexpr uint32_t LASER_MEASUREMENT_READ_INTERVAL_MS = 20UL;
static constexpr uint32_t LASER_IIC_MEASUREMENT_READ_INTERVAL_MS = 33UL;
static constexpr uint32_t LASER_STATE_EVAL_INTERVAL_DEFAULT_MS = 100UL;
static constexpr uint32_t LASER_STATE_EVAL_INTERVAL_STABLE_BUILD_MS = 80UL;
// The sensor register is currently treated as a signed fixed-point value with
// two decimal places of displayed distance/displacement resolution.
static constexpr int16_t LASER_VALID_MEASUREMENT_MIN_RAW = -3570;
static constexpr int16_t LASER_VALID_MEASUREMENT_MAX_RAW = 3570;
static constexpr uint16_t LASER_SENTINEL_OVER_RANGE_RAW = 32767;
static constexpr float LASER_DISTANCE_RUNTIME_DIVISOR = 100.0f;
static constexpr float LASER_DISTANCE_MM_TO_RUNTIME_UNITS =
    1.0f / LASER_DISTANCE_RUNTIME_DIVISOR;
// Wang WTX-J100 reports signed relative displacement around its 100 mm
// mechanical center. A negative displacement means the target is farther
// away, so physical distance is 100 mm minus the reported displacement.
static constexpr float LASER_WANG_REFERENCE_DISTANCE_RUNTIME = 1.0f;
static constexpr float LASER_WANG_VALID_RUNTIME_DISTANCE_MIN =
    LASER_WANG_REFERENCE_DISTANCE_RUNTIME +
    static_cast<float>(LASER_VALID_MEASUREMENT_MAX_RAW) /
        -(LASER_DISTANCE_RUNTIME_DIVISOR * LASER_DISTANCE_RUNTIME_DIVISOR);
static constexpr float LASER_WANG_VALID_RUNTIME_DISTANCE_MAX =
    LASER_WANG_REFERENCE_DISTANCE_RUNTIME +
    static_cast<float>(LASER_VALID_MEASUREMENT_MIN_RAW) /
        -(LASER_DISTANCE_RUNTIME_DIVISOR * LASER_DISTANCE_RUNTIME_DIVISOR);
#if defined(SW_DISTANCE_BACKEND_CYD3S1612_IIC)
// CYD3S1612-IIC reports absolute millimetres. Keep its calibration validation
// range independent from the legacy signed fixed-point 485 sensor range.
static constexpr float LASER_VALID_RUNTIME_DISTANCE_MIN = 0.20f;  // 20 mm
static constexpr float LASER_VALID_RUNTIME_DISTANCE_MAX = 50.0f;  // 5000 mm
#elif defined(SW_DISTANCE_BACKEND_UNIFIED)
// Both unified backends expose physical distance to the business layer.
static constexpr float LASER_VALID_RUNTIME_DISTANCE_MIN = 0.20f;
static constexpr float LASER_VALID_RUNTIME_DISTANCE_MAX = 50.0f;
#else
static constexpr float LASER_VALID_RUNTIME_DISTANCE_MIN = 0.20f;
static constexpr float LASER_VALID_RUNTIME_DISTANCE_MAX = 50.0f;
#endif
static constexpr uint32_t LASER_INVALID_LOG_INTERVAL_MS = 1000UL;
static constexpr uint32_t LASER_STARTUP_GRACE_MS = 10000UL;
static constexpr uint32_t BLE_STARTUP_MEASUREMENT_READY_WAIT_MS = 12000UL;
static constexpr uint32_t BLE_STARTUP_MEASUREMENT_READY_POLL_MS = 100UL;
static constexpr uint32_t LASER_HEALTH_TRANSIENT_GRACE_MS = 3000UL;
static constexpr uint32_t LASER_HEALTH_RUNTIME_FAULT_GRACE_MS = 1000UL;
static constexpr uint8_t LASER_HEALTH_READY_SUCCESS_SAMPLES = 2;
static constexpr uint8_t LASER_HEALTH_FAULT_FAILURE_SAMPLES = 3;
static constexpr uint8_t LASER_HEALTH_RUNTIME_FAULT_FAILURE_SAMPLES = 2;

// ===== Scale Algo =====
#define WINDOW_N 10
#define MIN_WEIGHT 5.0f
#define LEAVE_TH 3.0f
#define STD_TH 0.20f
static constexpr float STABLE_FILTER_DISTANCE_ALPHA = 0.18f;
static constexpr float STABLE_RANGE_TH = 0.40f;
static constexpr float STABLE_DRIFT_TH = 0.16f;
static constexpr uint8_t STABLE_CONFIRM_WINDOWS = 2;
static constexpr uint8_t STABLE_TRIMMED_MEAN_DROP_SAMPLES = 1;
// 不能简单粗暴把所有窗口统一缩短。
// 因此保留 legacy 满窗 10 样本 + STD_TH 的兜底路径，只额外增加一个更保守的
// “9 样本提前锁定”分支：只有离散度更小、且最新样本没有明显偏离均值时才允许提前 latch。
// 这些值是把体感从约 3 秒压到约 2 秒级的当前参数，不代表最终全局最优。
// 当前 baseline build 时延点位只做小范围兜底：
// 主问题不是 fallback 缺失，而是 early_strict 现场命中率仍然偏低。
// 因此这里只补一个“整窗略松、尾段更严”的 guarded 条件，专门兜住
// “整体已接近 legacy 合格，但 recent tail 明显已经站稳”的 case。
// 如果现场之后仍主要落在 legacy_full_window，就应视为本点位收益不足并停止继续投入。
static constexpr uint8_t STABLE_EARLY_LATCH_SAMPLES = 9;
static constexpr float STABLE_EARLY_STRICT_STD_TH = 0.16f;
static constexpr float STABLE_EARLY_STRICT_LATEST_DELTA_TH = 0.18f;
static constexpr float STABLE_EARLY_GUARDED_STD_TH = STD_TH;
static constexpr float STABLE_EARLY_GUARDED_LATEST_DELTA_TH = 0.24f;
static constexpr uint8_t STABLE_EARLY_GUARDED_RECENT_SAMPLES = 4;
static constexpr float STABLE_EARLY_GUARDED_RECENT_STD_TH = 0.10f;
static constexpr float STABLE_EARLY_GUARDED_RECENT_RANGE_TH = 0.22f;
static constexpr float STABLE_EARLY_GUARDED_RECENT_MEAN_DELTA_TH = 0.12f;
#define STABLE_REARM_DISTANCE_DELTA_TH 1.0f
#define STABLE_REARM_WEIGHT_DELTA_TH 0.5f
#define STABLE_INVALID_GRACE_SAMPLES 2
#define LOG_TH 1.0f
static constexpr float CALIBRATION_TARGET_RANGE_MIN_KG = 40.0f;
static constexpr float CALIBRATION_TARGET_RANGE_MAX_KG = 120.0f;
static constexpr float CALIBRATION_QUADRATIC_RMSE_IMPROVEMENT_RATIO = 0.15f;

// ===== Stream telemetry policy (Phase-1 stabilization) =====
#define DEBUG_STREAM false
#define STREAM_KEEPALIVE_MS 500UL
#define STREAM_DISTANCE_DELTA_TH 1.0f
#define STREAM_WEIGHT_DELTA_TH 0.2f
#define MEASUREMENT_MA12_WINDOW 12
static constexpr uint32_t MEASUREMENT_INVALID_KEEPALIVE_MS = 250UL;
static constexpr uint32_t MEASUREMENT_PLANE_LOG_INTERVAL_MS = 2000UL;
static constexpr uint32_t MEASUREMENT_NO_LASER_BYPASS_LOG_INTERVAL_MS = 5000UL;
static constexpr bool DEBUG_MEASUREMENT_PLANE_VERBOSE = false;
static constexpr bool START_GATE_DIAG_ENABLED = false;
static constexpr uint32_t START_GATE_DIAG_LOG_INTERVAL_MS = 5000UL;
static constexpr bool BASELINE_CONTRACT_DIAG_ENABLED = false;
#define DEBUG_LASER_STREAM 0
#define DEBUG_BLE_TX_VERBOSE 0

// UART/USB 串口默认只显示人话运行日志。需要排查底层时临时改为 true，
// 不影响 BLE 通信、状态机和波形控制。
#ifndef SERIAL_VERBOSE_DIAGNOSTICS
#define SERIAL_VERBOSE_DIAGNOSTICS 0
#endif

// 静态诊断profile：0=普通中文，1=全部详细，2=波形，3=测量，4=BLE，5=OTA。
// 只控制日志；不支持采集端stop动态关闭，也不影响正式BLE订阅。
#ifndef SW_DIAGNOSTIC_PROFILE
#define SW_DIAGNOSTIC_PROFILE SERIAL_VERBOSE_DIAGNOSTICS
#endif
#if SW_DIAGNOSTIC_PROFILE < 0 || SW_DIAGNOSTIC_PROFILE > 5
#error "SW_DIAGNOSTIC_PROFILE must be 0..5"
#endif

// ===== Diagnostic Flags =====
#define DIAG_DISABLE_LASER_SAFETY 0
#define DIAG_DISABLE_WAVE_RAMP 0

// ===== Safety =====
#define FALL_DW_DT_SUSPECT_TH 25.0f   // kg/s（先用保守默认，后续真机调）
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

// ===== BLE =====
#define BLE_DEVICE_NAME "SonicWave_Hub"

#define SERVICE_UUID           "6E400001-B5A3-F393-E0A9-E50E24DCCA9E"
#define CHAR_UUID_RX           "6E400002-B5A3-F393-E0A9-E50E24DCCA9E"
#define CHAR_UUID_TX           "6E400003-B5A3-F393-E0A9-E50E24DCCA9E"

// ===== BLE Firmware OTA =====
#define OTA_SERVICE_UUID        "7D2A0001-3F6A-4F1D-9B2C-0D9A5E7C0001"
#define OTA_CHAR_UUID_CONTROL   "7D2A0002-3F6A-4F1D-9B2C-0D9A5E7C0001"
#define OTA_CHAR_UUID_DATA      "7D2A0003-3F6A-4F1D-9B2C-0D9A5E7C0001"
#define OTA_CHAR_UUID_STATUS    "7D2A0004-3F6A-4F1D-9B2C-0D9A5E7C0001"

// Independent authorization transport. The legacy Nordic UART service and
// OTA service keep their UUIDs and semantics unchanged.
#define AUTH_SERVICE_UUID       "7D2A1001-3F6A-4F1D-9B2C-0D9A5E7C0001"
#define AUTH_CHAR_UUID_RX       "7D2A1002-3F6A-4F1D-9B2C-0D9A5E7C0001"
#define AUTH_CHAR_UUID_TX       "7D2A1003-3F6A-4F1D-9B2C-0D9A5E7C0001"
static constexpr uint16_t OTA_PROTOCOL_VERSION = 1;
static constexpr uint16_t OTA_DEFAULT_CHUNK_SIZE = 244;
static constexpr uint8_t OTA_DEFAULT_WINDOW_SIZE = 4;
static constexpr uint16_t OTA_DEFAULT_ACK_INTERVAL_CHUNKS = 16;

// ===== WDT (optional) =====
#define ENABLE_WDT 1
static const int WDT_TIMEOUT_S = 5;
