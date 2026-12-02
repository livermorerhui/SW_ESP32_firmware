# SonicWave Android Demo

当前维护入口：[ESP32、Demo APP 与工厂交付维护说明](../../docs/05_release_ota/esp32_demo_release_maintenance.md)。本文负责 Demo APP 的操作和协议入口；历史蓝图、源码事实与验收范围按该维护入口核对。

## Requirements
- Android Studio (latest stable)
- JDK 17
- Android phone with BLE enabled
- Android 12+ devices must grant `BLUETOOTH_SCAN` and `BLUETOOTH_CONNECT`
- Android 11 and below must grant Location permission for BLE scan

## Build
```bash
cd tools/android_demo
./gradlew :app-demo:assembleDebug
```

## Protocol Tests
```bash
cd tools/android_demo
./gradlew :sonicwave-protocol:test
```

## Run And Scan/Connect
1. Open `tools/android_demo` in Android Studio and run `app-demo` on device.
2. On the main screen, grant BLE permissions when prompted.
3. Tap `Search & Connect`.
4. In the bottom sheet, pick a device:
- Primary match: advertises service UUID `6E400001-B5A3-F393-E0A9-E50E24DCCA9E`
- Secondary match: device name contains `Sonicwave`/`SonicWave`/`Vibrate`
5. Tap `Connect` on target device.
6. After connected, app auto-enables TX notify (CCCD), requests MTU (target 185), probes `CAP?`, enables Demo realtime stream with `STREAM:SET enabled=1,rate_hz=10` when `stream_control_supported=1`, then refreshes `SNAPSHOT?`.
- If no stream data arrives in 3 seconds, screen shows:
  `未收到测重数据（请确认已开启通知/固件在发送）`
- `设备原始日志` can be expanded to confirm both outgoing and incoming lines.
7. After connected, use:
- Scale: `ZERO`, `CALIBRATE` (`z`, `k` inputs)
- Wave: set `f`, `i`, then `START`, `STOP`
  - `START` sends `WAVE:SET f=<freq> i=<intensity>` then `WAVE:START` back-to-back.
  - `STOP` sends `WAVE:STOP`. If device replies `NACK:UNSUPPORTED`, demo falls back to legacy `E:0`.
8. Tap `Disconnect` to close BLE session.

## BLE UUIDs
- Service: `6E400001-B5A3-F393-E0A9-E50E24DCCA9E`
- RX (APP -> FW Write): `6E400002-B5A3-F393-E0A9-E50E24DCCA9E`
- TX (FW -> APP Notify): `6E400003-B5A3-F393-E0A9-E50E24DCCA9E`

## Framing Contract (Uplink)
- Firmware TX 每条逻辑消息末尾必须带 `\n`。
- Android transport 按 `\n` 做行重组；只上抛完整行。
- 解析前会剥离行尾 `\r`/`\n`，解析后的行不含换行符。
- MTU 请求失败不影响连接建立；分帧可靠性由 `\n` 重组保证。

## Canonical Incoming Messages
- ACK/NACK:
  - `ACK:CAP fw=SW-HUB-1.0.0 proto=2 platform_model=BASE laser_installed=0`
  - `ACK:OK`
  - `NACK:NOT_ARMED`
- Snapshot:
  - `SNAPSHOT: top_state=IDLE runtime_ready=1 start_ready=1 baseline_ready=0 platform_model=BASE laser_installed=0 laser_available=0 degraded_start_available=0 degraded_start_enabled=0`
- Live stream:
  - `ACK:STREAM enabled=1 supported=1 rate_hz=10`
  - `EVT:STREAM seq=<n> ts_ms=<deviceMs> valid=1 ma12_ready=<0|1> distance_mm=<mm> weight=<kg> ma12=<kg>`
- Stable weight:
  - `EVT:STABLE:<weight>`
- Calibration:
  - `EVT:PARAM:<zero>,<factor>`
- State/Fault:
  - `EVT:STATE ...`
  - `EVT:FAULT ...`
  - `EVT:SAFETY reason=<reason> code=<code> effect=<effect> state=<state> wave=<wave>`

## Raw Console Debugging
- Open `设备原始日志` panel on the main screen.
- Prefix semantics:
  - `[RX-RAW]` notify raw chunk（传输层回调原始分片）
  - `[RX]` delimiter 重组后的完整协议行
  - `[TX]` app 发出的命令行
  - `[SYS]` 连接/MTU/诊断信息
- Use `复制` to export all current lines and `清空` to reset.
- Typical notify/stream verification path:
  1. After connection, check `TX CAP?`.
  2. Confirm `RX ACK:CAP ... platform_model=... laser_installed=...`.
  3. Confirm `TX SNAPSHOT?` follows and `RX SNAPSHOT: ...` returns runtime truth.
  4. If `ACK:CAP` contains `stream_control_supported=1`, confirm `TX STREAM:SET enabled=1,rate_hz=10` and `RX ACK:STREAM enabled=1 ...`.
  5. Confirm subsequent `RX-RAW` chunks and `RX` complete lines continue normally.
  6. Confirm stream lines (`EVT:STREAM`) appear continuously when measurement plane is active.

## Init Contract
- `ACK:CAP` is bootstrap truth only. It identifies the device.
- `SNAPSHOT` is runtime truth. The connect-time path is intentionally trimmed to
  the start-gate subset so it remains single-frame on the common MTU path.
- Do not keep adding runtime or peripheral-health fields into `ACK:CAP`.
- After notifications are enabled, the Demo reads `CAP?`, then `DEVICE:GET_CONFIG`. A valid profile response leads to device identity verification. An explicit legacy rejection on the same SonicWave link can confirm the basic model from CAP. A timeout offers a read-only retry.
- After identifying the configuration protocol, the Demo requests runtime state and subscribes to the measurement stream when supported. For profile writes it verifies the SET with `DEVICE:GET_CONFIG`. For legacy model writes it waits for the matching SET ACK, then verifies the model and laser flag with a new `CAP?`.

## Model Settings And Start Readiness Contract

1. 工作人员连接设备，在「型号」页看「当前设备」。设备空闲时，选另一型号，点「确认」。
2. ESP32 保存，Demo 再读一次。设备回复与选择一致时，才显示新型号。只点选、正在写入、重复回包，都不会提前切换卡片。
3. 确认 Base 后收起 Plus 设置。确认 Plus 后，旧配置协议提供摔倒停波和律动离开保护；支持新版配置协议的设备还可设置激光型号、按有效实测距离设置空载距离。激光可用时才能操作保护开关。
4. 型号读取失败时点「重新读取」。重读只查询设备，避免重复写入。若已经读到型号但还缺运行状态，重读只查询运行状态。
5. ESP32 独立判断 `start_ready`。型号页不参与设备的开始授权。

六个目标版本、历史源码、旧机日志与本轮验证记录见[型号兼容施工蓝图](../../docs/06_demo_app/demo_model_compatibility.md)。CYD 保护策略及各版本真机验收以对应记录为准。

详细规则见 [Start Readiness Contract](../../docs/02_safety_state/start-readiness-contract.md)。

## Main Screen Notes
- Connection status is always one of `Disconnected`, `Scanning`, `Connecting`, `Connected`.
- Status area also shows `Notify` enable state and capability probe result.
- System status now shows engineering-facing safety visibility for:
  - safety reason
  - effect
  - runtime state
  - wave state
  - transport-derived BLE disconnect reminder when `EVT:SAFETY` is not the first observable signal
- Scale area shows live `distance`, `weight`, `stable weight`, and calibration state.
- Wave area highlights latest ACK/NACK/ERR with friendly Chinese hints for:
  - `NOT_ARMED`
  - `FAULT_LOCKED`
  - `UNSUPPORTED`
