# BLE Init Contract

> 状态：当前参考（2026-12-01 文档整理补标，依据文档自述与最后修改日期；未逐条对照源码）

## Purpose

This document fixes the responsibilities and boundaries of the BLE initialization flow between the ESP32 firmware and the Demo APP.

The goal is to keep connection bootstrap stable, short, and extensible, and to avoid reintroducing failures caused by oversized first-response packets.

## Responsibility Split

### `ACK:CAP`

`ACK:CAP` is reserved for bootstrap truth only.

It answers one question:

- What device is this?

Allowed fields:

- `fw`
- `proto`
- `platform_model`
- `laser_installed`
- static protocol capabilities, when they are short and explicitly reviewed,
  for example `stream_control_supported`

- `cue_supported`：静态提示音能力；值为 `1` 时表示固件会在有效 `BLE_CONNECTED` 生命周期事件中本地播放连接提示音。`AUDIO:CUE id=CONNECT` 仍保留为旧 APP 的兼容入口，但正式 APP 不需要发送它。

If compatibility requires temporary retention of additional fields, they must remain few, short, and explicitly reviewed.

### `SNAPSHOT`

`SNAPSHOT` is reserved for runtime truth.

It answers one question:

- What is the device's current runtime state?

Current connect-time/start-gate subset:

- `top_state`
- `start_ready`
- `laser_available`
- `measurement_health`
- `degraded_start_available`
- `leave_stop_enabled`

This subset is intentionally constrained to stay within the common
single-notify MTU path.

Fields that are useful but not allowed to push `SNAPSHOT` beyond the
single-frame safety budget include:

- `wave_output_active`
- `current_reason_code`
- `current_safety_effect`
- `stable_weight`
- `current_frequency`
- `current_intensity`
- `runtime_ready`
- `baseline_ready`
- `platform_model`
- `laser_installed`
- `protection_degraded`
- `degraded_start_enabled`
- `leave_stop_supported`

`measurement_health` is runtime measurement-chain truth, not bootstrap truth.
It is intentionally kept in `SNAPSHOT` rather than `ACK:CAP`.
Current values:

- `BOOTING`
- `PROBING`
- `READY`
- `TRANSIENT_UNAVAILABLE`
- `FAULT`

Only `FAULT` represents confirmed measurement-chain fault for APP product UI.
`BOOTING` / `PROBING` are startup readiness states and must not be upgraded
into user-visible laser fault by the APP.

`start_ready` remains the only start-button projection. The degraded-start
fields are compatibility/diagnostic projections; the legacy
`DEGRADED_START_SET` command is acknowledged without changing the ESP32
readiness decision. Plus without a selected `sensor_profile` is a valid
degraded configuration, while blocking faults, disconnect pause, and config
transitions still force `start_ready=0`.

If richer runtime health needs to grow again, it must move to a dedicated
query/event plane rather than inflating connect-time `SNAPSHOT`.

## Prohibited Additions To `ACK:CAP`

The following classes of fields must not be added to `ACK:CAP`:

- runtime state
- readiness state
- peripheral health state
- mutable feature flags
- mutable subscription state
- protection degradation state
- measurement-plane state
- future peripheral status fields

Examples of prohibited fields:

- `laser_available`
- `protection_degraded`
- `measurement_health`
- `runtime_ready`
- `start_ready`
- `baseline_ready`
- `degraded_start_available`
- `degraded_start_enabled`
- `motion_sampling_mode`
- `fall_action_suppressed`
- `max485_available`
- `pcm5102_available`
- `temperature_sensor_available`
- `stream_enabled`
- `stream_rate_hz`

## APP Initialization Order

After BLE connection is established, the APP must initialize in this order:

1. Connect GATT.
2. Complete TX notify subscription.
3. Send `CAP?`.
4. Update bootstrap truth from `ACK:CAP`.
5. Send `SNAPSHOT?`.
6. Update runtime truth from `SNAPSHOT`.
7. Enter normal control and data flow.

`CAP?` must not be treated as the only initialization source.

## Device Profile Refresh Order

After every successful `DEVICE:SET_CONFIG`, the APP must refresh both layers:

1. `CAP?`
2. `SNAPSHOT?`

This ensures:

- bootstrap truth is updated
- runtime truth is updated

## First-Packet Size Rule

The first critical control response after connection must satisfy:

- preferably single-frame
- comfortably below `MTU - 3`
- not used as an extensible dump for future fields

Do not assume that a larger negotiated MTU makes an oversized bootstrap packet acceptable.

The same rule now applies to connect-time `SNAPSHOT` truth that the APP relies
on for start-gate decisions.

## Extension Rules

When adding new information:

- identity-level information belongs to `CAP`
- static protocol capability belongs to `CAP` only when it is short and reviewed
- runtime health belongs to `SNAPSHOT`
- mutable stream subscription result belongs to a dedicated ACK, for example `ACK:STREAM`
- continuous changing data belongs to `EVT:*`
- command results belong to dedicated ACKs or events

Default rule:

- If a new field is not clearly bootstrap truth, it must not be added to `ACK:CAP`.

## Review Checklist

Before merging protocol changes, verify:

- whether `ACK:CAP` length increased
- whether runtime truth was pushed back into the bootstrap packet
- whether initialization again depends on a single oversized first response
- whether the `CAP? -> SNAPSHOT?` APP flow still holds

## Fixed Principle

`CAP` answers "what device is this".

`SNAPSHOT` answers "what is the device doing right now".
