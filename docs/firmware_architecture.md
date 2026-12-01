# SonicWave ESP32 固件架构：功能分区与模块

> 状态：当前参考｜固件功能分区与模块总入口，含 Demo APP 对应关系｜核对：2026-12-01 按 main@b7a61d2 逐文件核对

> 本文回答三件事：固件分成哪几个功能区、每个区由哪些源码模块组成、Demo APP 在调试中用到哪些区。
> 协议字段细节、开始就绪规则、OTA 合同等不在本文重复，见文末“专题文档”。
> 标记含义：**【代码已证实】** 已对照当前源码；**【建议】** 目标形态，尚未施工；**【待核实】** 现场细节未确认。

## 1. 一句话结论

ESP32 固件按“**通信 → 命令 → 裁决 → 执行/测量**”分层，共 10 个功能区。
振动输出只能经 **安全与状态裁决区**（`SystemStateMachine`）放行；测量区只提供事实，不直接启停振动。【代码已证实】

Demo APP 是工厂/工程调试工具，做三类事：**设置参数**、**采集数据**、**控制律动输出**；它只发命令、看回包，不替固件做授权判断。【代码已证实】

## 2. 现场使用路线（谁在用固件）

| 场景 | 操作者 | APP | 用到的固件功能区 |
|---|---|---|---|
| 出厂/维修调试 | 工作人员 | Demo APP | 全部：型号设置、传感器配置、空载距离、体重校准、采样导出、律动启停、日志 |
| 日常使用 | 终端用户 | SW APP（正式 APP，另仓） | 连接、状态快照、律动启停、安全事件；不使用校准和调试命令 |

工作人员调试的大致顺序（Demo APP 页签顺序）：
1. 上电，手机打开 Demo APP → `Search & Connect` 连接设备（BLE 名 `SonicWave_Base/Plus/Pro/Ultra`，未配置型号时为 `SonicWave_Service`）。
2. **型号**页：写入型号和传感器配置，记录空载距离，设置离台/摔倒保护开关。
3. **体重校准**页：清零、采集标定点、写入校准模型。
4. **采样**页：开启运动采样，导出数据文件。
5. **运行**页 + 底部律动控制条：设定频率/强度，开始/停止律动，同时看实时曲线和状态。
6. **日志**页：查看收发原始行。

设备安装方式、激光传感器的物理位置、工位是否固定使用某型号：【待核实】。

## 3. 固件功能分区总览

```text
                 ┌──────────────────────────────────────────────┐
  Demo APP /     │ ① BLE 通信区   transport/ble                  │
  SW APP  ──BLE──│   连接生命周期、收发队列、广播名、OTA 通道        │
                 └──────────────┬───────────────────────────────┘
                                │ 文本行
                 ┌──────────────▼───────────────────────────────┐
                 │ ② 协议区       命令解码 / 事件编码 / ACK 构造     │
                 └──────────────┬───────────────────────────────┘
                                │ Command 结构体
                 ┌──────────────▼───────────────────────────────┐
                 │ ③ 命令服务区   services/  按命令族分 6 个服务     │
                 └───┬──────────────┬───────────────┬───────────┘
                     │ 启停请求      │ 配置/校准      │ 订阅/查询
        ┌────────────▼─────────┐    │               │
        │ ④ 安全与状态裁决区     │◄───┼── 测量事实 ────┤
        │ SystemStateMachine   │    │               │
        └───┬──────────────────┘    │               │
            │ 放行/停止              │               │
   ┌────────▼────────┐   ┌──────────▼───────────────▼─────────────┐
   │ ⑤ 律动输出区     │   │ ⑥ 测量区 → ⑦ 判定区   (LaserModule 统筹) │
   │ WaveModule (I2S) │   │ ⑧ 校准与配置存储区 (NVS)                 │
   └─────────────────┘   └─────────────────────────────────────────┘

   横向支撑：⑨ OTA 与设备身份区    ⑩ 诊断与日志区    参数配置 config/
   装配入口：main.cpp（创建对象、按顺序 begin、连线）
```

| 区 | 职责 | 不负责 |
|---|---|---|
| ① BLE 通信 | 连接/断连、会话隔离、收发队列、广播名、OTA 特征 | 解析业务含义、做安全判断 |
| ② 协议 | 文本命令 ↔ 结构体，事件 ↔ 文本，ACK/NACK 格式 | 执行命令 |
| ③ 命令服务 | 每个命令族的执行和回包 | 自己裁决能否振动 |
| ④ 安全与状态裁决 | 顶层状态、开始放行、故障/暂停/告警、断连停机、对外快照 | 采样、算法细节 |
| ⑤ 律动输出 | I2S 波形合成、频率/强度平滑、软停、连接提示音 | 决定何时可以输出 |
| ⑥ 测量 | 读激光（485 Modbus / CYD IIC）、测量健康、实时流 | 判断用户状态 |
| ⑦ 判定 | 稳定体重、在台/离台、开始就绪证据、运行零点、律动中异常、运行总结 | 直接停机（只上报给 ④） |
| ⑧ 校准与配置存储 | 型号/传感器配置、空载距离、校准模型的持久化 | 运行时判定 |
| ⑨ OTA 与设备身份 | BLE OTA、回滚确认、身份/安全版本查询 | — |
| ⑩ 诊断与日志 | 串口分级日志、限频、诊断缓冲 | — |

## 4. 各区源码模块清单【代码已证实】

### ① BLE 通信区
| 模块 | 说明 |
|---|---|
| `transport/ble/BleTransport` | GATT 服务；任务 `BleCtrl`（命令顺序处理）、`BleTx`（notify）、`BleOta`；会话/连接校验 |
| `transport/ble/BleDeviceConfigEffects` | 型号变化后更新广播名 |
| `transport/ble/BleIdentityTag` | 广播身份标签 |
| `core/BleLifecycleCoordinator` | 连接/断连业务动作：通知 ④ 停机、通知 ⑤ 提示音 |

### ② 协议区
| 模块 | 说明 |
|---|---|
| `core/CommandDecoder` | 文本命令 → `Command`（命令全集见 `CommandBus.h` 的 `CmdType`） |
| `core/EventEncoder` | `Event` → `EVT:*` / `SNAPSHOT` 文本 |
| `core/ProtocolSupport`、`ProtocolBoundary` | 查询类命令识别（如 `SNAPSHOT?`）、编解码统一入口 |
| `HubAckBuilder.h` | `ACK:*` / `NACK:*` 文本构造 |
| `core/CommandBus`、`core/EventBus` | 命令分发、事件发布（当前单 sink = BLE） |
| `core/ProtocolCodec` | **遗留**：当前无其他源码引用，待确认后删除 |

### ③ 命令服务区（`LegacyCommandAdapter` 按命令类型只分派一次）
| 服务 | 命令 | 调用的区 |
|---|---|---|
| `WaveCommandService` | `WAVE:SET/START/STOP`、`AUDIO:CUE`、旧 F/I/E | ④ → ⑤ |
| `CapabilityCommandService` | `CAP?`、`DEVICE:IDENTITY?`、`DEVICE:SECURITY?`、`DEBUG:DEGRADED_START` | ④ ⑥ ⑨ |
| `DeviceConfigCommandService` | `DEVICE:GET_CONFIG/SET_CONFIG` | ⑧ ④ ① |
| `CalibrationCommandService` | `CAL:*`、`SCALE:*`、`EMPTY:*` | ⑥⑦⑧（经 `LaserModule`） |
| `MeasurementStreamCommandService` | `STREAM:SET` | ⑥ |
| `ProtectionCommandService` | `SAFETY:LEAVE_PROTECTION`、`DEBUG:FALL_STOP`、`DEBUG:MOTION_SAMPLING` | ④ |

### ④ 安全与状态裁决区
| 模块 | 说明 |
|---|---|
| `core/SystemStateMachine` | 顶层状态 `IDLE/ARMED/RUNNING/FAULT_STOP`；`requestStart()` 是振动放行的唯一入口；处理阻断故障、可恢复暂停、告警、断连 |
| `core/RuntimeProtectionPolicy` | 降级启动、离台保护的策略判断 |
| `core/SafetyActionContractEvaluator` | 疑似摔倒时的动作决策 |
| `core/PlatformSnapshot(Owner)` | 对外状态快照 |
| 接口 `LaserStatePort`、`MeasurementFacts`、`WaveControl` | ④ 与 ⑤⑥⑦ 之间只通过这些接口交互 |

### ⑤ 律动输出区
| 模块 | 说明 |
|---|---|
| `modules/wave/WaveModule` | 任务 `I2S_Audio`（优先级 4，core 1）：查表正弦合成、平滑、软停、提示音 |
| 接口 `WaveControl` / `WaveObservation` | ④ 可控制；⑦ 只能只读观察 |

### ⑥ 测量区（目前都在 `modules/laser/`）
| 模块 | 说明 |
|---|---|
| `LaserMeasurementReader`、`Cyd3s1612I2cReader`、`LaserSensorProfile` | 485 Modbus（20ms）/ CYD IIC（33ms）读取与传感器画像 |
| `MeasurementHealthStateMachine`、`MeasurementAvailabilityProbePolicy` | 传感器健康与可用性探测 |
| `MeasurementPlane`、`LaserMeasurementRuntime` | 测量样本平面、实时流 `EVT:STREAM` |
| `LaserDiagnostics` | 测量链日志 |

### ⑦ 判定区（目前都在 `modules/laser/`）
| 模块 | 说明 |
|---|---|
| `LaserStableWindow`、`LaserStabilityRuntime` | 稳定窗口、稳定体重 |
| `DistanceStateChain`、`PresenceContractEvaluator` | 距离状态链、在台/离台 |
| `StartGateContractEvaluator`、`BaselineEvidenceEvaluator`、`BaselineContractDiagnostics` | 开始就绪证据与基线 |
| `RuntimeZeroObserver`、`LaserRuntimeZeroRuntime` | 运行中零点观察 |
| `RhythmStateJudge`、`MotionSafetyShadowEvaluator` | 律动中状态/异常判定（只出证据，动作归 ④） |
| `RunSummaryCollector`、`StopOutcomeSummaryEvaluator`、`LaserDecisionRuntime` | 单次运行总结 |

### ⑧ 校准与配置存储区（目前都在 `modules/laser/` 与 `core/`）
| 模块 | 说明 |
|---|---|
| `DeviceConfigStore`、`core/DeviceConfig`、`core/DeviceConfigPorts` | 型号、激光安装、传感器配置持久化 |
| `ProfileEmptyDistanceStore` | 分传感器画像的空载距离 |
| `CalibrationModelStore`、`CalibrationRuntime` | 校准模型（线性/二次）与有效零点 |
| `LaserConfigurationRuntime` | 上述配置在运行时的组合视图 |

### ⑨ OTA 与设备身份区
`ota/FirmwareOtaManager`、`ota/FirmwareRollbackConfirmation`、`core/FirmwareDeviceIdentityProvider`、`core/FirmwareSecurityVersionProvider`、`config/FirmwareIdentity.h`。

### ⑩ 诊断与日志区
`core/FirmwareDiagnostics*`（任务 `DiagnosticLog`）、`core/FirmwareLogPolicy`、`core/HumanReadableLog`、`core/VerboseSerial`、`core/LogMarkers`。

### 参数配置（横向）
`config/GlobalConfig.h`（引脚、阈值、超时、UUID）、`config/LaserPhase2Config.h`（在台/稳定/零点阈值）、`config/RhythmStateConfig.h`（律动判定参数）。

### 统筹者：`LaserModule`
`LaserModule`（任务 `LaserTask`）把 ⑥⑦⑧ 串起来：读样本 → 判定 → 通过 `LaserStatePort` 把在台、就绪、故障告诉 ④ → 发布事件。
它同时实现 `MeasurementFacts`（供 ④ 查询）和 `IDeviceConfigOwner`（供 ③ 写配置）。

## 5. 启动装配顺序【代码已证实，见 `src/main.cpp`】

1. 串口与诊断日志
2. `SystemStateMachine.begin` → 回滚确认（新镜像可启动性不依赖传感器）
3. `WaveModule.begin` → `LaserModule.begin` → 状态机挂接测量事实 → 启动 `LaserTask`
4. 命令总线挂接 `LegacyCommandAdapter`；BLE 挂接断连协调器和快照源
5. 等待测量启动结果，按型号确定广播名
6. `BleTransport.begin` → 事件总线接到 BLE（启动期样本由 `SNAPSHOT` 补齐）

## 6. 三条主链路

**律动启动**：APP `WAVE:SET` + `WAVE:START` → ① `BleCtrl` → ② 解码 → ③ `WaveCommandService` → ④ `requestStart()` 检查故障锁、配置完整、保护策略、就绪 → 放行则 ⑤ 输出 → ② 回 `ACK`，④ 发 `EVT:STATE`；拒绝则回 `NACK:<原因>`。

**测量与保护**：⑥ `LaserTask` 读样本 → ⑦ 判定在台/稳定/异常 → `LaserStatePort` 通知 ④ → ④ 决定暂停/停止并控制 ⑤ → 事件经 ② ① 上报。

**断连**：① 断连回调 → `BleLifecycleCoordinator` → ④ 停止律动（重连不自动恢复）、⑤ 播提示音。

## 7. Demo APP 与固件功能区的对应【代码已证实】

Demo APP 源码在 `tools/android_demo`，分 4 个 Gradle 模块：`app-demo`（界面与业务）、`sonicwave-sdk`（命令/回包追踪）、`sonicwave-protocol`（文本协议编解码）、`sonicwave-transport`（BLE GATT 与按行重组）。

| Demo 功能 | 界面位置 | 发送的命令 | 固件区 |
|---|---|---|---|
| **设置参数**：型号与传感器 | 型号页 | `DEVICE:GET_CONFIG`、`DEVICE:SET_CONFIG` | ③ → ⑧ ④ ① |
| **设置参数**：空载距离 | 型号页 | `EMPTY:GET/SET/SET_CURRENT/CLEAR` | ③ → ⑧ |
| **设置参数**：保护开关 | 型号页 | `SAFETY:LEAVE_PROTECTION`、`DEBUG:FALL_STOP`、`DEBUG:DEGRADED_START` | ③ → ④ |
| **设置参数**：体重校准 | 体重校准页 | `CAL:ZERO`、`CAL:CAPTURE`、`CAL:GET_MODEL/SET_MODEL`、`CAL:CLEAR_WEIGHT_MODEL`、旧 `SCALE:ZERO/CAL` | ③ → ⑥⑦⑧ |
| **采集数据**：实时流 | 连接后自动、运行页曲线 | `STREAM:SET enabled=1,rate_hz=10` → `EVT:STREAM` | ③ → ⑥ |
| **采集数据**：运动采样 | 采样页 | `DEBUG:MOTION_SAMPLING` + 本地导出 | ③ → ④ ⑦ |
| **采集数据**：测试会话 | 运行页 | 本地记录并导出收到的事件 | — |
| **控制律动输出** | 底部律动控制条 | `WAVE:SET`、`WAVE:START`、`WAVE:STOP` | ③ → ④ → ⑤ |
| 状态查询（各页共用） | 连接后、状态卡片 | `CAP?`、`SNAPSHOT?`、`DEVICE:IDENTITY?` | ③ ② ④ ⑨ |

边界：Demo 的故障弹窗只是通知；能否开始由固件 ④ 判断。是否上行实时流只由 `STREAM:SET` 订阅决定，不按 APP 名称区分（见实时流订阅合同）。

## 8. 当前差距与目标形态【建议】

| 差距 | 现状 | 建议 |
|---|---|---|
| 目录不反映分区 | ⑥⑦⑧ 的 30 多个文件都在 `modules/laser/` | 分到 `modules/measurement/`、`modules/judgement/`、`modules/storage/`，`modules/laser/` 只留 `LaserModule` 统筹 |
| `LaserModule` 过大 | `LaserModule.cpp` 3315 行，约 61 个公开方法 | 拆出“测量运行时”“判定运行时”“配置运行时”三个对象，`LaserModule` 只做调度 |
| 开始就绪写入点分散 | `LaserModule.cpp` 内 13 处 `setStartReadiness` | 收敛为一个“就绪事实出口”，④ 仍是最终裁决 |
| 遗留代码 | `ProtocolCodec` 无引用 | 确认后删除 |
| `core/` 混放 | 协议、裁决、诊断、接口都在 `core/` | 按 ② ④ ⑩ 分子目录 |

以上目录调整属于内部重构：不改 BLE 命令、回包字段、事件含义，按 [BLE 重构冻结清单](system/esp32_ble_safe_refactor_freeze_checklist.md) 审计后分批施工，每批用 `esp32s3_unified` 构建和主机单测验证。

## 9. 专题文档（按功能区）

| 区 | 文档 |
|---|---|
| ① BLE 通信 | [BLE 初始化合同](ble-init-contract.md)、[BLE 重构冻结清单](system/esp32_ble_safe_refactor_freeze_checklist.md) |
| ② 协议 | [Demo APP 协议](demo_app_protocol.md)、[SW APP 通讯语义](system/esp32_app_communication_semantics.md)、[实时流订阅合同](system/esp32_realtime_stream_subscription_contract.md) |
| ④ 安全与状态 | [开始就绪合同](start-readiness-contract.md)、[固件安全行为](system/firmware_safety_behavior.md) |
| ⑤ 律动输出 | [音频输出幅度设计](audio_output_amplitude_design.md) |
| ⑥⑦ 测量与判定 | [激光测量语义](system/laser_measurement_semantics.md)、[稳定体重定义](system/stable_weight_definition.md)、[运动安全框架](system/motion_safety_framework.md) |
| ⑧ 校准与配置 | [校准边界](system/esp32_calibration_boundary.md)、[型号兼容](system/demo_model_compatibility.md) |
| ⑨ OTA | [BLE OTA 合同](system/esp32_ble_firmware_ota_contract.md) |
| ⑩ 日志 | [日志策略](system/firmware_log_policy.md) |
| 硬件 | [硬件说明](hardware.md)、[引脚 profile](system/esp32s3_pin_profiles.md) |
| 任务与线程细节 | [运行架构](architecture_runtime.md) |
| 构建与交付 | [产品构建与工厂导出](system/product_build_and_factory_export.md)、[维护入口](system/esp32_demo_release_maintenance.md) |
