# SonicWave Runtime Architecture

> 状态：历史｜原任务、线程与状态转换说明；内容已并入 firmware_architecture.md 第 5、6、8 节（2026-12-01，M9）｜核对：第 1.2 节与第 2 节曾按 main@dfa4379 复核；第 3 节调用链路在并入时按源码修正，本文未同步

本文基于当前仓库源码（`src/`）提取真实运行结构，不使用假设模型。

## 1. 任务结构

### 1.1 `audioTask`（`WaveModule::audioTask`）
- 创建位置：`WaveModule::begin()`
- 创建方式：`xTaskCreatePinnedToCore(..., "I2S_Audio", ..., priority=4, core=1)`
- 源码：`src/modules/wave/WaveModule.cpp`
- 周期特征：无显式 `vTaskDelay`，持续循环生成 DDS 数据并 `i2s_write(..., portMAX_DELAY)` 阻塞等待 DMA
- 职责：WAVE LUT 正弦合成、频率/强度平滑、软停静音、独立 CONNECT/DISCONNECT CUE 合成、I2S DMA 输出
- 约束：WAVE 和 CUE 共用这一个 I2S 写入 owner；CUE 不改变 WAVE 参数，也不改变 `isOutputActive()` 的 WAVE-only 含义

### 1.2 `laserTask`（`LaserModule::taskLoop`）
- 创建位置：`LaserModule::startTask()`
- 创建方式：`xTaskCreatePinnedToCore(..., "LaserTask", ..., priority=2, core=1)`
- 源码：`src/modules/laser/LaserModule.cpp`
- 周期特征：每轮 `vTaskDelay(20ms)`；传感器读取间隔 485 Modbus 为 `LASER_MEASUREMENT_READ_INTERVAL_MS=20ms`、CYD IIC 为 `LASER_IIC_MEASUREMENT_READ_INTERVAL_MS=33ms`（`src/config/GlobalConfig.h`）。未配置激光时循环放慢到 `200ms`；激光不可用且未在律动时放慢到 `250ms` 并按退避重试（`src/modules/laser/LaserModule.cpp` 顶部常量）
- 职责：485 Modbus / CYD IIC 距离读取、重量换算、稳定判定、离开检测、故障触发、事件发布

### 1.3 BLE callbacks（`BleTransport`）
- 回调：`onConnect` / `onDisconnect` / `onWrite`
- 源码：`src/transport/ble/BleTransport.cpp`
- Core：源码未硬编码绑定 core（由 BLE 协议栈调度）
- 触发特征：事件驱动
- BLE 回调只捕获连接身份、session/connection fence 和原始数据，并投递对应队列。
- `BleCtrl` 校验事件是否仍属于当前连接，再调用 `CommandDecoder`、`CommandBus` 和命令服务；`BleTx` 负责 notify。
- 连接/断连业务动作通过 `BleDisconnectSink` 进入 `BleLifecycleCoordinator`，由状态机处理联锁、由 `WaveModule` 处理提示音。

### 1.4 `main loop`（Arduino `loop()`）
- 源码：`src/main.cpp`
- Core：源码未显式 pin（Arduino 主循环上下文）
- 周期特征：`delay(20)`
- 职责：保持主循环轻量，实时工作由 FreeRTOS 任务与 BLE 回调承担

## 2. 状态机

### 2.1 真实状态（源码）
`TopState` 定义在 `src/core/Types.h`：
- `IDLE`
- `ARMED`
- `RUNNING`
- `FAULT_STOP`

> 说明：`ARMED` 表示“已具备开始条件”，`IDLE` 表示未就绪或处于可恢复暂停。顶层状态之外，状态机还维护三类原因：阻断故障（`blocking_fault_code`，对应 `FAULT_STOP`）、可恢复暂停（`pause_reason_code`，停波但不进入 `FAULT_STOP`）、仅告警（`warning_fault_code`，不停波）。

### 2.2 转换条件（`src/core/SystemStateMachine.cpp`）
- `IDLE <-> ARMED`（`syncReadyState()`）
  - 无阻断故障、无可恢复暂停，且 `runtime_ready`（激光判定用户在台，`onUserOn()` 只置此位）与有效 `start_ready`（就绪证据、配置完整、保护策略准入，见 `effectiveStartReady()`）同时成立 → `ARMED`；否则 → `IDLE`
- `IDLE/ARMED -> RUNNING`
  - 条件：`requestStart()` 通过开始门禁：无阻断故障、型号/传感器配置完整、保护策略可用、就绪成立。拒绝时回 `NACK` 原因码，详见[开始就绪合同](../../02_safety_state/start-readiness-contract.md)
- `RUNNING -> ARMED/IDLE`
  - 条件：`requestStop()`（手动停止、配置故障停止 `stopForConfigurationFault()`，或进入可恢复暂停时内部调用）；目标按 `canEnterArmedState()` 决定
- `ANY -> FAULT_STOP`（`enterBlockingFault()`）
  - 疑似摔倒：摔倒保护开启且策略为 `ABNORMAL_STOP`（默认 `SAFETY_POLICY_FALL_ABNORMAL_STOP=true`）；开关关闭时只发 `WARNING_ONLY`
  - BLE 断连：仅当 `SAFETY_POLICY_BLE_DISCONNECT_WAVE_POLICY=BLOCKING_FAULT`（当前默认不是）
  - 用户离台：仅当 `SAFETY_POLICY_USER_LEFT_RECOVERABLE_PAUSE=false`（当前默认不是）
- 可恢复暂停（停波，进入 `IDLE`，不进 `FAULT_STOP`；`enterRecoverablePause()`）
  - 用户离台：离台保护开启且满足条件时（默认策略）；保护关闭或不满足条件时只告警或不动作（`decideUserLeftAction()`）
  - BLE 断连：当前默认策略 `RECOVERABLE_PAUSE`；重连后清除，不自动恢复律动
  - 恢复：离台暂停在 `runtime_ready=1` 且 `start_ready=1` 时清除
- 测量不可用：`onSensorErr()` 只标记传感器不健康；默认 `SAFETY_POLICY_MEASUREMENT_UNAVAILABLE_STOPS_WAVE=false`，只告警不停波
- `FAULT_STOP -> ARMED/IDLE`（`maybeClearBlockingFault()`）
  - 故障后至少 `FAULT_COOLDOWN_MS`（3000ms），且按故障类型满足恢复条件（`recoveryConditionMet()`：离台需重新在台且就绪；摔倒需用户已离台；测量故障需传感器恢复），再持续 `CLEAR_CONFIRM_MS`（1000ms）后清除
  - 由 `onWeightSample()`、`setRuntimeReady()` 或下一次 `requestStart()` 触发检查

### 2.3 输出闸门
- `SystemStateMachine::setState()` 是唯一启停波形输出的闸门：
  - 进入 `RUNNING` -> `WaveModule.start()`
  - 其他状态 -> `WaveModule.stopSoft()`

## 3. 四条关键调用路径

### 3.1 WAVE START
```text
APP
-> BLE RX callback 入控制队列
-> `BleCtrl` 校验 session/connection fence
-> `CommandDecoder::decode()`
-> CommandBus::dispatch()
-> LegacyCommandAdapter -> WaveCommandService
-> SystemStateMachine::requestStart()
-> SystemStateMachine::setState(RUNNING)
-> WaveModule.start()
-> `BleTx` 回传兼容 ACK/NACK
```

### 3.2 WAVE STOP
```text
APP
-> BLE RX callback 入控制队列
-> `BleCtrl` 校验 session/connection fence
-> `CommandDecoder::decode()`
-> CommandBus::dispatch()
-> LegacyCommandAdapter -> WaveCommandService
-> SystemStateMachine::requestStop()
-> SystemStateMachine::setState(IDLE)
-> WaveModule.stopSoft()
-> `BleTx` 回传兼容 ACK/NACK
```

### 3.3 USER LEAVE
```text
LaserModule::taskLoop()
-> weight < LEAVE_TH && userPresent
-> LaserStatePort::onUserOff()
-> SystemStateMachine::onUserOff()
-> 按既有离位策略更新状态并调用唯一停波 owner
-> WaveModule.stopSoft()
```

### 3.4 BLE DISCONNECT
```text
BleTransport::MyServerCallbacks::onDisconnect()
-> 捕获 sessionId/connId 后将 BLE_DISCONNECTED 投递到控制队列
-> `BleCtrl` 校验断连事件仍属于当前 session
-> BleDisconnectSink::onBleDisconnect(sessionId, connId, connIdKnown)
-> BleLifecycleCoordinator
-> SystemStateMachine::onBleDisconnected()
-> WaveModule.stopSoft()
-> WaveModule 请求 DISCONNECT CUE
-> `I2S_Audio` 任务按既有顺序完成软停、I2S 和提示音处理
```

### 3.5 CONNECT CUE
```text
BleTransport::MyServerCallbacks::onConnect()
-> 捕获当前 sessionId/connId，并将 BLE_CONNECTED 投递到控制队列
-> BleTransport::controlTaskLoop() 校验当前连接生命周期
-> BleDisconnectSink::onBleConnected()
-> BleLifecycleCoordinator
-> WaveModule::requestCue(CONNECT, 当前 sessionId)
-> `I2S_Audio` 任务播放 CONNECT CUE
```

`AUDIO:CUE id=CONNECT` 仍保留为旧 APP 的兼容入口。旧 APP 可能在协议确认后发送该命令；固件按当前 `sessionId` 去重，返回 `DUPLICATE` 时不重复发声。正式 APP 不再发送连接提示音命令，CAP/SNAPSHOT/WAVE 等正常通讯仍按原协议运行。

## 4. Control Plane 与 Data Plane 对应

### 4.1 Control Plane
`APP -> BLE RX callback/queue -> BleCtrl -> CommandDecoder -> CommandBus -> LegacyCommandAdapter -> command service -> SystemStateMachine/WaveModule/LaserModule`

### 4.2 Data Plane
`WaveModule（WAVE/CUE） -> DDS/LUT -> I2S DMA -> PCM5102A -> TPA3255 -> Platform`

### 4.3 Event Flow
`LaserModule + SystemStateMachine -> EventBus -> BleTransport -> APP`

## 5. 关键接口索引
- `CommandDecoder::decode`、`EventEncoder::encode` / `encodeSnapshot`
- `ProtocolCodec::parseCommand` / `encodeEvent` 作为旧调用兼容门面
- `LegacyCommandAdapter` 与各命令服务
- `CommandBus::dispatch`
- `EventBus::publish`
- `BleLifecycleCoordinator::onBleConnected` / `onBleDisconnect`
- `SystemStateMachine::requestStart` / `requestStop` / `onUserOff` / `onBleDisconnected` / `onSensorErr`
- `WaveModule::start` / `stopSoft`
- `LaserModule::taskLoop`（触发在位、离位、故障、稳定事件）
