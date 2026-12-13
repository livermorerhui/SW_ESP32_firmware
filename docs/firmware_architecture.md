# SonicWave ESP32 固件架构：功能分区与模块

> 状态：当前参考｜固件功能分区、各模块设计、并发模型、状态转换与调用链路总入口，含 Demo APP 对应关系｜核对：2026-12-01 按 main@b7a61d2 逐文件核对；第 5、6 节与第 10 节按 main@4beda74 核对；第 8 节（由运行架构并入）按 main@14070cf 核对并修正；第 6.4 节为 M11 并发测试结论；第 5、6、10 节随第二轮重构（分支 `refactor/complete-refactor-round2`，R2–R6）更新；1.1.5 合入与 R7（`LaserModule` 拆分、事实信箱、开始就绪单一出口）后再次更新第 4–7、10 节

> 本文回答五件事：固件分成哪几个功能区、每个区由哪些源码模块组成、每个模块怎么设计、任务之间怎么并发、Demo APP 在调试中用到哪些区。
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
| `services/CommandAckBuilder.h` | `ACK:*` / `NACK:*` 文本构造 |
| `core/CommandBus`、`core/EventBus` | 命令分发、事件发布（当前单 sink = BLE） |

### ③ 命令服务区（`CommandDispatcher` 按命令类型只分派一次）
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
| `ProductConfigStore` | 运行期唯一的持久化入口（1.1.5 起）：NVS 命名空间 `device_cfg`，保存型号/传感器画像、空载距离、体重模型；旧命名空间 `scale_cal` 只在 Base 导入、型号诊断和兼容写入时访问 |
| `DeviceConfigStore`、`core/DeviceConfig`、`core/DeviceConfigPorts` | 型号、激光安装、传感器配置的记录类型、状态名与校验；`load/save` 目前只有主机测试调用 |
| `ProfileEmptyDistanceStore` | 空载距离记录的编码与校验，供 `ProductConfigStore` 使用；`load/set/clear` 目前只有主机测试调用 |
| `CalibrationModelStore`、`CalibrationRuntime` | 校准模型（线性/二次）的类型与有效性检查（有限、单调），以及有效零点；模型的读写在 `ProductConfigStore` |
| `LaserConfigurationRuntime` | 上述配置在运行时的组合视图 |

### ⑨ OTA 与设备身份区
`ota/FirmwareOtaManager`、`ota/FirmwareRollbackConfirmation`、`core/FirmwareDeviceIdentityProvider`、`core/FirmwareSecurityVersionProvider`、`config/FirmwareIdentity.h`。

其中 `ota/FirmwareOtaTypes`（OTA 状态与错误码名称）、`ota/FirmwareOtaAbortPolicy`（各状态收到 ABORT / 失败时的处理，READY_TO_REBOOT 恢复启动分区）和 `ota/FirmwareOtaRxOverflowLatch`（BLE 回调把被拒的数据写入交给 OTA 任务）是不依赖 ESP-IDF 的纯判定层，由 `FirmwareOtaManager` 执行；主机测试 `python3 tools/run_ota_abort_policy_unit_tests.py`，带桩整链测试在 `python3 tools/run_evaluator_unit_tests.py`。

### ⑩ 诊断与日志区
`core/FirmwareDiagnostics*`（任务 `DiagnosticLog`）、`core/FirmwareLogPolicy`、`core/HumanReadableLog`、`core/VerboseSerial`、`core/LogMarkers`。

### 参数配置（横向）
`config/GlobalConfig.h`（引脚、音频、测量与流参数，并包含下面两个文件）、`config/SafetyPolicyConfig.h`（故障冷却、离台/摔倒/断连/测量不可用策略）、`config/BleConfig.h`（GATT UUID、OTA 默认值）、`config/LaserPhase2Config.h`（在台/稳定/零点阈值）、`config/RhythmStateConfig.h`（律动判定参数）。

### 统筹者：`LaserModule`
`LaserModule`（任务 `LaserTask`）把 ⑥⑦⑧ 串起来：读样本 → 判定 → 通过 `LaserStatePort` 把在台、就绪、故障告诉 ④ → 发布事件。
它实现 `IDeviceConfigOwner`（供 ③ 写配置），并把测量事实发布到 `core/MeasurementFactsMailbox`，④ 只从信箱读取（第 6.6 节）。

2026-12-09（R7）起，`LaserModule` 仍是一个类，但定义按功能区分成五个文件，数据按所属运行时访问（不再有引用别名成员）：

| 文件 | 内容 | 主要数据 |
|---|---|---|
| `LaserModule.cpp` | 生命周期、事实发布、`LaserTask` 循环（`taskLoop` → `runLoopIteration` 及各步骤） | `LoopState`、`SampleContext` |
| `LaserModuleConfiguration.cpp` | 型号/传感器配置、校准模型、空载距离的命令与存储 | `configurationRuntime` |
| `LaserModuleMeasurement.cpp` | 测量健康、测量平面、实时流 | `measurementRuntime` |
| `LaserModuleStability.cpp` | 零点、稳定与在台判断、开始就绪合同 | `stabilityRuntime`、`runtimeZeroRuntime` |
| `LaserModuleDecision.cpp` | 律动日志、摔倒候选、基线核验、运行摘要 | `decisionRuntime` |

共享常量与工具（采样新鲜度时限、`ScopedSemaphore` 等）在私有头 `LaserModuleInternal.h`。

## 5. 各模块设计【代码已证实，main@4beda74；R7 改动处按 `refactor/complete-refactor-round2` 更新】

本节说明每个功能区内部怎么工作：运行在哪个任务、数据怎么流、状态存在哪里、靠什么保证正确。任务和锁的全局关系见第 6 节。

### 5.1 ① BLE 通信：回调只投递，三个任务分工

| 项 | 设计 |
|---|---|
| 协议栈 | Arduino ESP32 BLE（`BLEDevice/BLEServer`）。业务服务为 NUS 风格的 RX(Write)/TX(Notify)；OTA 为独立服务 `7D2A0001-…`（Control/Data/Status 三个特征） |
| 回调 | `onConnect/onDisconnect/onWrite` 只记录连接身份（`sessionId`、`connId`）和原始数据，投递到队列后立即返回，不做业务 |
| `BleCtrl` 任务 | core 1，优先级 3，栈 12KB。从 `controlQueue`（长度 8）按顺序取：连接、断连、命令。先校验消息仍属于当前会话（session/connection fence），再调用 `CommandDecoder` → `CommandBus` → 命令服务；连接/断连交给 `BleLifecycleCoordinator`。空闲时处理广播参数放宽、卡死连接恢复 |
| `BleTx` 任务 | core 1，优先级 3。两条发送队列，入队后用任务通知唤醒（两队列都空才休眠）：控制队列（长度 64，ACK/NACK/关键事件）优先；实时流队列长度 1，`xQueueOverwrite` 只保留最新一帧。发送前再次核对会话，旧会话的回包丢弃并计数 |
| `BleOta` 任务 | core 1，优先级 3，独立 `otaQueue`（长度 `kOtaQueueLen`=8），与普通命令隔离。OTA 状态、ESP-IDF OTA 调用和 OTA 状态通知只在本任务执行；OTA 数据写入入队失败时，回调只在 `FirmwareOtaRxOverflowLatch`（原子计数）里记一笔并尝试投递无负载的 `RX_OVERFLOW` 唤醒事件，由本任务在处理下一条消息前判为 `RX_QUEUE_FULL` |
| 可观测性 | 控制丢弃、关键丢弃、流替换、发送跳过等计数，在 `[BLE_TX_PRESSURE]`、`[BLE_LIFECYCLE]` 日志中输出 |

设计意图：BLE 栈回调不阻塞；命令严格串行；控制回包不会被实时流挤掉；断开重连后旧请求的回包不会发给新连接。

### 5.2 ② 协议：文本行 ↔ 结构体

| 项 | 设计 |
|---|---|
| 上行格式 | 每条消息一行文本，`\n` 结尾；APP 端按行重组 |
| 解码 | `CommandDecoder::decode()` 把一行解析成统一的 `Command` 结构（`CmdType` + 各命令族载荷）。精确匹配的查询命令放在旧 `F/I/E` 子串解析之前，避免 `DEVICE:GET_CONFIG` 中的 `E:` 被误判 |
| 编码 | `EventEncoder::encode/encodeSnapshot` 生成 `EVT:*` 与 `SNAPSHOT`；`services/CommandAckBuilder.h` 生成 `ACK:*`/`NACK:*` |
| 兼容 | 旧 `F/I/E`、`SCALE:*`、旧 ACK 形态在协议层保留，含义不得在固件侧单独改变（见 BLE 冻结清单） |
| 合同检查 | `tools/ble_contract_gap_audit.py` 比对源码里的命令/回包与正式合同文档 |

### 5.3 ③ 命令服务：按命令族拆分，只调公开接口

每个服务实现 `handles(type)` 与 `handle(command, outAck)`，由 `CommandDispatcher`（R7 前名为 `LegacyCommandAdapter`）对每条命令只分派一次。服务持有状态机、`LaserModule`、`WaveModule` 的指针，只调用它们的公开接口，回包文本统一由 `CommandAckBuilder` 构造。服务全部运行在 `BleCtrl` 任务里。

### 5.4 ④ 安全与状态裁决：一个 Owner，三类原因

| 项 | 设计 |
|---|---|
| 状态 | 顶层 `IDLE/ARMED/RUNNING/FAULT_STOP`；另有阻断故障、可恢复暂停、仅告警三个原因字段。转换条件见第 8.1 节 |
| 输入 | 测量侧经 `LaserStatePort`（在台、就绪、离台、摔倒、传感器健康、体重样本）；命令侧经公开方法（开始、停止、保护开关、运动采样）；连接侧经 `BleLifecycleCoordinator` |
| 输出闸门 | `requestStart()` 是开始律动的唯一入口；`setState()` 是唯一调用 `WaveControl::start/stopSoft` 的地方 |
| 策略 | 离台、断连、摔倒、测量不可用的处理方式是 `config/SafetyPolicyConfig.h` 中的编译期常量（`SAFETY_POLICY_*`）；离台/摔倒的具体决策委托给 `RuntimeProtectionPolicy`、`SafetyActionContractEvaluator` 两个纯函数类 |
| 恢复 | 阻断故障至少冷却 `FAULT_COOLDOWN_MS`（3000ms），再连续满足恢复条件 `CLEAR_CONFIRM_MS`（1000ms） |
| 对外 | `snapshot()` 生成 `PlatformSnapshot`；状态、故障、安全、停止事件经 `EventBus` 发布 |

### 5.5 ⑤ 律动输出：DDS 查表 + 渐变，无锁交接

| 项 | 设计 |
|---|---|
| 任务 | `I2S_Audio`，core 1，优先级 4（全系统最高），持续写 I2S DMA，靠 `i2s_write` 阻塞节拍 |
| 合成 | 256 点正弦查找表 + 32 位相位累加器（DDS），采样率 16kHz；最大幅值 `MAX_AMPLITUDE=8826`，推导见[输出幅值设计](03_wave_output/audio_output_amplitude_design.md) |
| 渐变 | 起振 `RAMP_START_TIME_MS=800`、软停 `RAMP_STOP_TIME_MS=500`、每 10ms 更新；变频每步 0.5Hz |
| 交接 | 外部只写目标值（相位增量、强度、运行请求），用 `portMUX` 临界区和 `volatile` 交给音频任务，不在音频任务里等锁 |
| 提示音 | 连接/断开提示音在同一任务里合成，按 BLE 会话去重；律动输出时拒绝提示音，`isOutputActive()` 只表示律动 |
| 数据链 | `WaveModule → DDS/LUT → I2S DMA → PCM5102A → TPA3255 → 平台` |
| 约束 | 只有状态机调用 `start/stopSoft`；`setEnable` 为私有，只由 `start/stopSoft` 调用（`setWave` 已删除） |

### 5.6 ⑥⑦⑧ 测量、判定、存储：`LaserTask` 单循环流水线

| 项 | 设计 |
|---|---|
| 任务 | `LaserTask`，core 1，优先级 2，每轮 `vTaskDelay(20ms)`；按传感器读取（485 每 20ms、IIC 每 33ms），未配置激光 200ms、不可用且空闲 250ms 并退避 |
| 每样本流水线 | 读取（`LaserMeasurementReader`）→ 健康状态与退避探测（`MeasurementHealthStateMachine`、`MeasurementAvailabilityProbePolicy`）→ 发布测量样本（`MeasurementPlane`，`EVT:STREAM`）→ 体重换算（`CalibrationRuntime`）→ 稳定判定（`LaserStableWindow`、`LaserStabilityRuntime`）→ 在台判定（`PresenceContractEvaluator`）→ 距离状态链（`DistanceStateChain`）→ 律动中判定（`RhythmStateJudge`）→ 摔倒候选 → 影子评估（`MotionSafetyShadowEvaluator`）→ 运行总结（`RunSummaryCollector`）→ 经 `LaserStatePort` 通知 ④ |
| 判定组件 | 大多是“输入结构体 → 结果结构体”的纯逻辑类，不持有 BLE 或波形，便于主机单测；动作统一交给 ④ |
| 配置事务 | 型号/传感器/空载/校准写入在 `BleCtrl` 里执行，由 `profileTransitionMutex` 与采样循环互斥（循环每轮持锁，不跨 `vTaskDelay`）；切换传感器时用 `readerEpoch` 让旧样本作废 |
| 存储 | `LaserModule` 通过 `ProductConfigStore` 读写 NVS 命名空间 `device_cfg`（型号/画像、空载距离、体重模型）；旧命名空间 `scale_cal` 只用于 Base 导入、型号诊断和兼容写入 |
| 对外接口 | 实现 `MeasurementFacts`（供 ④ 查询在台、基线、配置是否有效等）和 `IDeviceConfigOwner`（供 ③ 写配置） |

### 5.7 ⑨ OTA 与设备身份

`FirmwareOtaManager` 状态：`IDLE → PREPARED → RECEIVING → VERIFYING → READY_TO_REBOOT → REBOOTING`，任一步失败进入 `FAILED`；律动运行中拒绝开始（`BUSY_RUNNING`），断连终止传输。启动时 `FirmwareRollbackConfirmation` 在传感器初始化之前确认新镜像，保证可回滚判断不受外部传感器影响。身份与安全版本由 `FirmwareDeviceIdentityProvider`、`FirmwareSecurityVersionProvider` 提供。合同见 [BLE OTA 合同](05_release_ota/esp32_ble_firmware_ota_contract.md)。

### 5.8 ⑩ 诊断与日志

`DiagnosticLog` 任务使用静态分配的栈和缓冲（优先级 1，不绑核），业务任务只把日志放进缓冲，不等待串口。`FirmwareLogPolicy` 按类别限频；`GlobalConfig.h` 的诊断 profile（0 普通中文、1 全部详细、2 波形、3 测量、4 BLE、5 OTA）决定输出范围。规则见[日志策略](08_dev_test/firmware_log_policy.md)。

## 6. 并发模型【代码已证实；状态机并发问题已由 R2 修复，主机测试通过】

### 6.1 任务一览

| 任务 | 核 | 优先级 | 职责 | 会调用状态机吗 |
|---|---|---|---|---|
| `I2S_Audio` | 1 | 4 | 波形与提示音合成 | 否（只发布输出事件） |
| `BleCtrl` | 1 | 3 | 命令、连接/断连 | **是**：开始、停止、保护开关、运动采样、连接/断连、快照 |
| `BleTx` / `BleOta` | 1 | 3 | 发送 / OTA | `BleOta` 读快照 |
| `LaserTask` | 1 | 2 | 测量与判定流水线 | **是**：在台、就绪、离台、摔倒、传感器健康、体重样本、配置故障停止 |
| `DiagnosticLog` | 不绑 | 1 | 日志输出 | 否 |
| Arduino `loop()` | — | — | 只 `delay(20)` | 否 |
| BLE 栈回调（Bluedroid `BTC_TASK`） | 0 | 19 | 只投递队列；OTA 数据写入被拒时只记原子计数 | 否 |

### 6.2 共享数据与保护方式

| 共享对象 | 写入方 | 读取方 | 保护 |
|---|---|---|---|
| 波形目标参数 | 状态机（在 `BleCtrl` 或 `LaserTask` 中） | `I2S_Audio` | `portMUX` 临界区 + `volatile` ✅ |
| 激光配置、传感器 reader | `BleCtrl`（配置/校准命令） | `LaserTask` | `profileTransitionMutex` ✅；reader 另有读写锁 |
| BLE 发送队列 | 所有发布事件的任务 | `BleTx` | FreeRTOS 队列 ✅ |
| OTA 会话状态（`FirmwareOtaManager`：状态、写句柄、计数、启动分区） | 只有 `BleOta` | `BleOta`；`BleCtrl` 只读 `state()` 判断是否拦截业务命令 | 写入单任务 ✅；BLE 回调的数据写入被拒只经 `FirmwareOtaRxOverflowLatch` 原子计数交给 `BleOta`（A10，2026-12-09）；`BleCtrl` 的单字节只读无锁，最多读到旧状态 |
| 状态机内部字段 | `BleCtrl` 与 `LaserTask` | 两者 + `BleOta` | 递归互斥锁 `StateMachineLock`，每个公开方法持有 ✅（R2） |
| 测量事实（`isUserPresent`、`baselineReady`、`laserAvailable` 等） | `LaserTask`；配置命令期间的 `BleCtrl` | 状态机（两个任务） | `MeasurementFactsMailbox`：一次发布一整组，发布时持状态机锁 ✅（R7，第 6.6 节） |

### 6.3 已识别的风险【已由 6.4 测试确认】

两个任务都在 core 1。`BleCtrl` 优先级高于 `LaserTask`，可以在 `LaserTask` 执行状态机方法到一半时抢占，再调用 `requestStart()` 等方法；`requestStart()` 还会读取 `LaserModule` 正在更新的字段。理论上可能出现“判定离台的暂停刚设置一半时开始被放行”或快照字段不一致。

### 6.4 并发测试结论（2026-12-01，M11，主机测试）

运行 `python3 tools/run_state_machine_concurrency_tests.py`（不改固件源码）：

1. **数据竞争已确认。** 用 ThreadSanitizer 让两个线程按两个任务的方式调用状态机，报告 9 处数据竞争，涉及 `requestStart`、`requestStop`、`snapshot`、`onUserOff`、`applyFallSuspectedAction`、`onBleDisconnected`、`setSensorHealthy` 等 15 个方法。
2. **按真实抢占方向做交错测试。** 设备上是 `BleCtrl`（优先级 3）打断 `LaserTask`（优先级 2）。测试在 `LaserTask` 侧调用的每个外部调用点插入一次完整的 `BleCtrl` 侧调用，共 13 组场景、135 种交错，与两种先后顺序的结果对比：
   - **问题 A：开始被悄悄撤销。** 用户刚站稳（`setStartReadiness(true)` 把状态从 `IDLE` 推向 `ARMED`）时收到 `WAVE:START`：21 个交错点中有 19 个结果不同于任何先后顺序。其中 18 个是 `requestStart` 已返回成功、APP 收到 ACK、波形已开始，随后 `LaserTask` 继续执行把状态改回 `ARMED` 并停波，不发停止原因；1 个是状态停在 `RUNNING` 但波形已停（“只有 RUNNING 才输出”被破坏）。
   - **问题 B：暂停原因被覆盖。** 律动中用户离台的同时 BLE 断开：1 个交错点结果为暂停原因 `USER_LEFT_PLATFORM`，而两种先后顺序都是 `BLE_DISCONNECTED`。波形已停，但重连后不会自动解除这个暂停，需等用户重新站稳。
   - 其余 11 组场景（离台/摔倒/测量不可用/配置故障 与 开始、停止、保护开关）全部与某种先后顺序一致。所有交错中**没有出现“非 RUNNING 却在输出”或“暂停/故障期间被放行开始”**。
3. **未覆盖：** 两条普通语句之间的抢占、`BleCtrl` 因等待而让出 CPU 的情况、真机时序。问题 A 只在“刚站稳”这一刻收到开始命令时出现，窗口很窄。

结论：并发问题真实存在，目前测到的后果是对外状态不一致（APP 以为已开始、实际已停；或暂停原因错），没有测到物理安全方向的失效。

### 6.5 修复（2026-12-09，R2）【代码已证实；主机测试通过；待真机验证】

- `SystemStateMachine` 每个公开方法持有同一把 FreeRTOS 递归互斥锁（`src/core/StateMachineLock.h`，静态分配，`begin()` 时创建）。选锁而不选队列：队列会改变 `requestStart()` 同步返回原因码的行为，牵连 ACK 时序。
- 递归的原因：公开方法互相调用（如 `requestStart` 调 `snapshot`），且状态机发布 `SNAPSHOT` 事件时 BLE 在同一任务里同步回读 `snapshot()`。
- 锁顺序（防死锁）：可以先持 `LaserModule` 的 `profileTransitionMutex` 再取状态机锁，反过来不行。状态机持锁期间只调用无锁的 `MeasurementFacts` 读取、`WaveControl`（短临界区）和事件发布（BLE 入队最多等 10 ms），都不取激光配置锁。
- 验证：`run_state_machine_concurrency_tests.py` 的交错测试改为模拟“高优先级任务遇锁阻塞、释放后立即运行”，135 种交错 0 个异常；ThreadSanitizer 双线程压测 0 个报告；单线程单测 147/147。
- 交错测试的局限（独立审查，2026-12-09）：加锁后，所有协作者调用都发生在锁内，交错测试实际上只会走到“先 `LaserTask` 后 `BleCtrl`”这一种串行顺序。它能发现“某个方法漏了锁”，但不再探索真正的交错；跨多次调用的序列也不在它的覆盖范围内。审查据此找出“摔倒判定与执行分两次调用，中间可插入开关命令”，已合并为一次调用，并新增“保护关闭时摔倒 vs 打开保护”场景。
- 未覆盖：真机上的锁等待时长与任务栈余量，需统一真机测试确认。

### 6.6 测量事实信箱（2026-12-09，R7）【代码已证实；主机测试通过；待真机验证】

R2 之后剩下的缺口：状态机在 `BleCtrl` 里读 `LaserModule` 的多个事实时，`LaserTask` 可能正改到一半，读到的组合在任何时刻都不曾同时成立。

- 边界：`core/MeasurementFactsMailbox.h`。状态机只从信箱读事实；`LaserModule` 不再实现 `MeasurementFacts`，避免绕过信箱接线。
- 发布时机：每轮 `LaserTask` 结束（含所有提前结束的分支，此时仍持配置锁）；每次调用状态机之前（`syncedStatePort()`，状态机看到的就是本任务正在依据的值）；每个持配置锁的方法结束时（`FactsPublishOnExit`）。
- 策略：只保留最新一组，不排队，不阻塞发布方（除取状态机锁外）。发布时持状态机锁，所以一次状态机调用不会混读两次发布。`laserAvailable()` 的样本时效在读取时按发布的时限判断，与原实现一致。
- 锁顺序不变：可先持配置锁再取状态机锁；状态机持锁时只读信箱，不取配置锁。
- 与原行为的差别：`BleCtrl` 发起的状态机调用（开始、快照、断连）看到的是最近一次发布，最多晚一轮 `LaserTask`（20–250 ms），而原来是正在被改写的字段；`LaserTask` 发起的调用前先发布，与原来一致。
- 开始就绪：9 处写入统一经 `LaserModule::writeStartReadiness()`，`[START_READY]` 日志与原来一致（原来不打日志的 2 处仍不打）。
- 验证：`run_measurement_facts_mailbox_tests.py`（往返、读取时判时效、发布等锁、双线程 20 万次读取不混读，含 ThreadSanitizer；去掉锁的变异版本测出 138861 次混读）。`LaserModule` 本身不在主机上编译，所以“先发布再调用状态机”由源码门禁 `test_laser_facts_publish_gate.py` 检查：可变的 `LaserStatePort` 方法只能经 `syncedStatePort()` 调用；每处配置锁后紧跟 `FactsPublishOnExit`；植入违规时该脚本会失败。
- 配置切换开始时（`configTransitionActive=true`）立即发布一次，读方在写 NVS 期间看到“配置无效”，与改信箱前一致（独立审查发现，2026-12-09 补）。

### 6.7 跨任务边界一览（蓝图完成标准第 6 条）【代码已证实，2026-12-09】

| 边界 | 机制 | 发送方是否等待 | 满或冲突时 |
|---|---|---|---|
| BLE 写回调（Arduino BLE 库） → `BleCtrl`（命令行） | `controlQueue`，深 8 | 不等待 | 回 `NACK:BUSY`；若发送队列也满，记 `rx_busy_nack` 发送失败 |
| BLE 连接回调 → `BleCtrl` | 同上 | 不等待 | 记生命周期入队失败日志 |
| BLE 断连回调 → `BleCtrl` | 同上，插到队首 | 不等待 | 丢弃最旧消息后再插入，断连优先（`disconnect_priority_recovered`） |
| BLE OTA 写 → `BleOta` | `otaQueue`，深 8 | 不等待 | 数据包：OTA 以 `RX_QUEUE_FULL` 失败；控制包：记日志丢弃 |
| 任意任务 → `BleTx`（ACK / NACK / 事件） | `txControlQueue`，深 64 | 最多 10 ms | 丢弃并计数（`[BLE TX] queue=control overflow=1`） |
| `LaserTask` → `BleTx`（`EVT:STREAM`） | `txStreamQueue`，深 1 | 不等待 | 覆盖，只保留最新一帧 |
| 事件总线 | 同步调用，无自身队列 | 在发布方任务执行 | 最终落入上面两条发送队列 |
| 状态机 → `I2S_Audio`（波形目标、提示音） | `portMUX` 临界区，最新值 | 短自旋 | 覆盖 |
| `BleCtrl` ↔ `LaserTask`（激光配置、读取器） | `profileTransitionMutex` | 无超时；`LaserTask` 不跨 `vTaskDelay` 持锁 | 配置命令等当前一轮测量结束 |
| 任意任务 → 状态机 | `StateMachineLock` 递归互斥锁 | 无超时 | 每次调用整体执行（第 6.5 节）。跨多次调用的序列不是原子的；需要原子的“摔倒判定 + 执行”已合并为一次调用 `handleFallSuspected()` |
| `LaserTask` / `BleCtrl` → 状态机（测量事实） | `MeasurementFactsMailbox`，最新值 | 只等状态机锁 | 覆盖（第 6.6 节）；启动等待也从这里读 |
| `BleCtrl` → `LaserTask`（实时流订阅 `streamEnabled`、`streamRateHz`、`lastStreamPublishedAtMs`） | 字段直接读写，前两个为 `volatile`，无锁 | 不等待 | 最新值覆盖；开关与频率之间不保证同一时刻，最多影响一帧 `EVT:STREAM` 的节奏；不影响测量与安全判断 |
| `I2S_Audio` → 其他任务（`WaveModule::isOutputActive()` 读 `run_state`） | 单个 `volatile bool` | 不等待 | 最新值；只用于“是否正在输出”的判断，例如配置命令拒绝 |
| 启动时主任务读 `LaserModule` 配置（`main.cpp` 选广播名） | 直接读字段 | 不等待 | 此时 BLE 尚未启动，配置只会被 BLE 配置命令改写，所以没有并发写入方 |
| 任意任务 → `DiagnosticLog` | 环形队列 + 关键事件预留 | 不等待 | 普通 / 关键事件分别丢弃计数（`[诊断状态] normal_dropped / critical_dropped`） |

事件发布是同步的：`EventBus::publish()` 在发布方任务里直接调用 `BleTransport::onEvent()` 编码并入队，`SNAPSHOT` 类事件还会在发布方任务中读取状态机快照。

## 7. 启动装配顺序【代码已证实，见 `src/main.cpp`】

1. 串口与诊断日志
2. `SystemStateMachine.begin` → 回滚确认（新镜像可启动性不依赖传感器）
3. `WaveModule.begin` → `LaserModule.begin` → 信箱绑定状态机锁 → `LaserModule` 挂接信箱并首次发布 → 状态机挂接信箱 → 启动 `LaserTask`
4. 命令总线挂接 `CommandDispatcher`；BLE 挂接断连协调器和快照源
5. 等待测量启动结果，按型号确定广播名
6. `BleTransport.begin` → 事件总线接到 BLE（启动期样本由 `SNAPSHOT` 补齐）

## 8. 状态转换与关键调用链路【代码已证实，main@14070cf】

本节由原运行架构文档并入（原文已归档到 `archive/00_overview/architecture_runtime.md`），调用链路按当前源码修正。状态转换由主机单测覆盖：`python3 tools/run_state_machine_unit_tests.py`。

### 8.1 状态与转换条件（`src/core/SystemStateMachine.cpp`）

顶层状态 `TopState`（`src/core/Types.h`）：`IDLE`、`ARMED`、`RUNNING`、`FAULT_STOP`。`ARMED` 表示“已具备开始条件”，`IDLE` 表示未就绪或处于可恢复暂停。顶层状态之外还有三类原因：阻断故障（`blocking_fault_code`，对应 `FAULT_STOP`）、可恢复暂停（`pause_reason_code`，停波但不进入 `FAULT_STOP`）、仅告警（`warning_fault_code`，不停波）。

- `IDLE ↔ ARMED`（`syncReadyState()`）：无阻断故障、无可恢复暂停，且 `runtime_ready`（激光判定用户在台）与有效 `start_ready`（就绪证据、配置完整、保护策略准入，见 `effectiveStartReady()`）同时成立 → `ARMED`；否则 → `IDLE`
- `IDLE/ARMED → RUNNING`：`requestStart()` 通过开始门禁：无阻断故障、型号/传感器配置完整、保护策略可用、就绪成立。拒绝时回 `NACK` 原因码，见[开始就绪合同](02_safety_state/start-readiness-contract.md)
- `RUNNING → ARMED/IDLE`：`requestStop()`（手动停止、配置故障停止 `stopForConfigurationFault()`，或进入可恢复暂停时内部调用）；目标按 `canEnterArmedState()` 决定
- `任意 → FAULT_STOP`（`enterBlockingFault()`）：
  - 疑似摔倒：摔倒保护开启且 `SAFETY_POLICY_FALL_ABNORMAL_STOP=true`（默认）；开关关闭时只发 `WARNING_ONLY`
  - BLE 断连：仅当 `SAFETY_POLICY_BLE_DISCONNECT_WAVE_POLICY=BLOCKING_FAULT`（当前默认不是）
  - 用户离台：仅当 `SAFETY_POLICY_USER_LEFT_RECOVERABLE_PAUSE=false`（当前默认不是）
- 可恢复暂停（停波，进入 `IDLE`；`enterRecoverablePause()`）：
  - 用户离台：律动中、离台保护开启且满足条件时（默认）；保护关闭只告警，不在律动中不动作（`decideUserLeftAction()`）
  - BLE 断连：当前默认 `RECOVERABLE_PAUSE`；重连后清除，不自动恢复律动
  - 恢复：离台暂停在 `runtime_ready=1` 且 `start_ready=1` 时清除
- 测量不可用：只标记传感器不健康；默认 `SAFETY_POLICY_MEASUREMENT_UNAVAILABLE_STOPS_WAVE=false`，只告警不停波
- `FAULT_STOP → ARMED/IDLE`（`maybeClearBlockingFault()`）：故障后至少 `FAULT_COOLDOWN_MS`（3000ms），且满足该故障的恢复条件（`recoveryConditionMet()`：离台需重新在台且就绪；摔倒需用户已离台；测量故障需传感器恢复），再持续 `CLEAR_CONFIRM_MS`（1000ms）后清除；由 `onWeightSample()`、`setRuntimeReady()` 或下一次 `requestStart()` 触发检查
- 输出闸门：`setState()` 是唯一启停波形的地方，进入 `RUNNING` 调 `WaveControl::start()`，其他状态调 `stopSoft()`

### 8.2 关键调用链路

```text
开始律动
APP WAVE:SET + WAVE:START → BLE RX 回调入控制队列 → BleCtrl 校验会话
→ CommandDecoder::decode → CommandBus → CommandDispatcher → WaveCommandService
→ SystemStateMachine::requestStart（开始门禁）→ setState(RUNNING) → WaveModule::start
→ BleTx 回 ACK（拒绝时回 NACK:<原因>）

停止律动
APP WAVE:STOP → …同上… → WaveCommandService → SystemStateMachine::requestStop
→ setState(ARMED 或 IDLE) → WaveModule::stopSoft → BleTx 回 ACK

用户离台
LaserTask 每样本 → DistanceStateChain 判定在台 → 不在台
→ LaserStatePort::onUserOff → SystemStateMachine::onUserOff → decideUserLeftAction
→ 默认：可恢复暂停 → requestStop → WaveModule::stopSoft

疑似摔倒（详见固件安全行为“当前摔倒判定路径”）
LaserTask → RhythmStateJudge 偏离超出并持续 → LaserModule::handleFallStopCandidate
→ SystemStateMachine::decideFallSuspectedAction → applyFallSuspectedAction
→ 默认：FAULT_STOP → WaveModule::stopSoft；摔倒保护关闭时只发 WARNING_ONLY

BLE 断开
BLE onDisconnect 回调 → 记录 sessionId/connId，投递控制队列 → BleCtrl 校验仍属当前会话
→ BleLifecycleCoordinator::onBleDisconnect：
   1. LaserModule::resetStreamSubscription（取消实时流订阅）
   2. SystemStateMachine::onBleDisconnected → 默认可恢复暂停 → WaveModule::stopSoft
   3. WaveModule::requestCue(DISCONNECT) → I2S_Audio 软停后播放断开提示音

BLE 连接
BLE onConnect 回调 → 投递控制队列 → BleCtrl 校验当前连接
→ BleLifecycleCoordinator::onBleConnected：
   1. LaserModule::resetStreamSubscription
   2. WaveModule::resetCuesForNewSession → requestCue(CONNECT)
   3. SystemStateMachine::onBleConnected（清除断连暂停，不自动恢复律动）
```

`AUDIO:CUE id=CONNECT` 仍是旧 APP 的兼容入口；固件按当前 `sessionId` 去重，重复请求返回 `DUPLICATE`，不重复发声。

### 8.3 关键接口索引

| 用途 | 接口 |
|---|---|
| 编解码 | `CommandDecoder::decode`、`EventEncoder::encode` / `encodeSnapshot` |
| 命令分派 | `CommandBus::dispatch` → `CommandDispatcher` → `services/*CommandService::handle` |
| 事件 | `EventBus::publish` → `BleTransport::onEvent` |
| 连接生命周期 | `BleLifecycleCoordinator::onBleConnected` / `onBleDisconnect` |
| 状态机 | `requestStart` / `requestStop` / `onUserOff` / `setRuntimeReady` / `setStartReadiness` / `decideFallSuspectedAction` / `applyFallSuspectedAction` / `onBleConnected` / `onBleDisconnected` / `setSensorHealthy` / `snapshot` |
| 输出 | `WaveControl::start` / `stopSoft`、`WaveModule::requestCue` |
| 测量循环 | `LaserModule::taskLoop`、`handleFallStopCandidate` |

## 9. Demo APP 与固件功能区的对应【代码已证实】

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

## 10. 当前差距与调整建议【建议】

按优先级排列。第 1 项涉及安全裁决本身，其余为内部重构。

| # | 差距 | 现状（代码已证实） | 建议 |
|---|---|---|---|
| 1 | 状态机并发保护（**已修复，R2；待真机冒烟**） | 修复前：`SystemStateMachine` 内无锁，被 `BleCtrl`（优先级 3）和 `LaserTask`（优先级 2）同时调用；M11 测出“开始被悄悄撤销”“暂停原因被覆盖”。现状：每个公开方法持递归锁，测量事实经信箱读取（第 6.5、6.6 节） | 已按“给公开方法加锁”实施；输入队列方案未采用，因为会改变 `requestStart()` 同步返回原因码的 ACK 时序 |
| 2 | `LaserModule` 过大（**部分完成，R7**：按功能区拆为五个文件、去掉 43 个引用别名、`taskLoop` 拆为按步骤命名的方法；仍是一个类） | main 上 `LaserModule.cpp` 3315 行；合入 1.1.5 后约 2840 行，横跨 ⑥⑦⑧，并直接打开 NVS | 拆出“测量运行时”“判定运行时”“配置运行时”，`LaserModule` 只做调度 |
| 3 | 核心状态机单测（**已补单线程与并发检测**） | 2026-12-01 新增 `python3 tools/run_state_machine_unit_tests.py`：原样编译 `SystemStateMachine.cpp`，23 个场景、147 项检查，覆盖开始门禁、离台/摔倒/断连/测量不可用、降级路径、故障恢复计时、“只有 RUNNING 才输出”不变式；5 个人为注入的缺陷均被测出。2026-12-09 补充：并发检测已通过（第 6.5 节）；新增命令解析特征测试与 `RhythmStateJudge` 测试；全部主机测试经 `tools/run_host_tests.py` 接入 CI。仍未覆盖：真机时序；`LaserModule`、`BleTransport`、`WaveModule` 仍无主机测试 | 原计划在 `LaserModule` 拆分前补齐其主机测试；R7 实际未补（S6 仍未完成），改用逐行比对与独立审查确认行为不变。再拆成多个类前必须补齐 |
| 4 | 开始就绪写入点分散（**已完成，R7**：统一经 `writeStartReadiness()`） | 1.1.5 合入后剩 9 处 `setStartReadiness` | 收敛为一个就绪事实出口，④ 仍是最终裁决 |
| 5 | 配置集中在一个文件（**部分完成，R3 + R7**：安全策略与 BLE 标识已拆出；距离模式各带阈值移入 `RhythmStateConfig.h`；测量阈值仍在 `GlobalConfig.h`） | 原 `GlobalConfig.h` 240 行，混放引脚、阈值、UUID、安全策略；现 192 行。CYD 距离链预设仍写在 `LaserModuleConfiguration.cpp`（`configureDistanceStateChain`） | 按功能区拆分，安全策略单独成文件 |
| 6 | 命名与死代码（**已完成，R3 + R7**：已删 `ProtocolCodec`、`setWave`、状态机三个空壳方法；`LegacyCommandAdapter` 更名 `CommandDispatcher`；`HubAckBuilder.h` 移到 `services/CommandAckBuilder.h`） | 原 `LegacyCommandAdapter` 实为主分派器；`ProtocolCodec` 无引用；`WaveModule::setEnable/setWave` 无调用；原 `HubAckBuilder.h` 位于 `src/` 根 | 更名、删除或归位 |
| 7 | 目录不反映分区 | ⑥⑦⑧ 的 30 多个文件都在 `modules/laser/`；`core/` 混放协议、裁决、诊断、接口 | 分到 `modules/measurement/`、`judgement/`、`storage/` 与 `core/` 子目录；1.1.5 已合入；目录调整（S5f）不在第二轮范围，单独排期 |

第 2–7 项属于内部重构：不改 BLE 命令、回包字段、事件含义，按 [BLE 重构冻结清单](01_ble_protocol/esp32_ble_safe_refactor_freeze_checklist.md) 审计后分批施工，每批用 `esp32s3_unified` 构建和主机单测验证。

## 11. 专题文档（按功能区）

三个文档入口各管一件事：[README](../README.md) 管目录导航和常用入口；[固件架构第 11 节](firmware_architecture.md) 管每个功能区有哪些文档；[维护与证据入口](05_release_ota/esp32_demo_release_maintenance.md) 管交付、验收与证据。本节只列各功能区的现行文档；历史与记录在 `archive/` 对应子目录。

| 区 | 文档 |
|---|---|
| 总览 | [开发指南](00_overview/firmware_developer_guide.md)、[重构蓝图](00_overview/firmware_refactor_blueprint.md)（蓝图） |
| ①② BLE 通信与协议 | [SW APP 通讯语义](01_ble_protocol/esp32_app_communication_semantics.md)、[实时流订阅合同](01_ble_protocol/esp32_realtime_stream_subscription_contract.md)（正式合同）、[BLE 初始化](01_ble_protocol/ble-init-contract.md)、[BLE 重构冻结清单](01_ble_protocol/esp32_ble_safe_refactor_freeze_checklist.md)、[Demo APP 协议](06_demo_app/demo_app_protocol.md) |
| ④ 安全与状态 | [开始就绪合同](02_safety_state/start-readiness-contract.md)、[固件安全行为](02_safety_state/firmware_safety_behavior.md)；研究线（蓝图，未接入 runtime）：[运动安全框架](02_safety_state/motion_safety_framework.md) |
| ⑤ 律动输出 | [输出幅值设计](03_wave_output/audio_output_amplitude_design.md)、[连接提示音蓝图](03_wave_output/esp32连接提示音施工蓝图.md) |
| ⑥⑦⑧ 测量、判定、校准 | [激光测量语义](04_measurement/laser_measurement_semantics.md)、[校准记录归属](04_measurement/calibration_recording_ownership.md)；施工蓝图见 `04_measurement/` |
| ⑨ 发布与 OTA | [BLE OTA 合同](05_release_ota/esp32_ble_firmware_ota_contract.md)（正式合同）、[产品构建与工厂导出](05_release_ota/product_build_and_factory_export.md)、[维护与证据入口](05_release_ota/esp32_demo_release_maintenance.md) |
| Demo APP | [Demo APP 协议](06_demo_app/demo_app_protocol.md)、[型号兼容](06_demo_app/demo_model_compatibility.md)、[校准指南](06_demo_app/demo_app_calibration_guide_zh.md)、[工程控制台](06_demo_app/demo_app_engineering_console.md) |
| 硬件 | [硬件说明](07_hardware/hardware.md)、[引脚 profile](07_hardware/esp32s3_pin_profiles.md) |
| ⑩ 日志与开发测试 | [日志策略](08_dev_test/firmware_log_policy.md)、[CI 与测试清单](08_dev_test/devops.md) |
