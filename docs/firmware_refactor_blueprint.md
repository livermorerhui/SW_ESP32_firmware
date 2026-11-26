# ESP32-S3 固件完整重构施工蓝图

版本：2026-11-05
状态：重构主线源码施工和构建门禁完成；2026-10-24 已完成 ESP32 独立 `start_ready`/自动降级施工；阶段 9 仍等待目标板回归。授权 MVP 第一包、签名验签、Auth BLE 传输、在线时间辅助、离线计量和运行事实观察边界已施工；2026-11-07 三端审计发现 `ONLINE_CHECK` 重传幂等仍未闭合，生产信任锚仍待施工，三端真实闭环和目标板验收仍待施工。
适用分支：`codex/authorization-mvp-implementation`（基于 `codex/construct/esp32-architecture`）

## 1. 目标

围绕“律动仪后续需要接入设备授权，但不能破坏现有律动、声音、激光和安全功能”的需求，完成 ESP32-S3 固件结构重构。

本蓝图的最终目标不是简单拆文件，而是实现：

- 每个模块只有一个明确职责和 Owner。
- 模块之间只通过窄接口、命令或事件通信。
- BLE、协议、授权、律动会话、安全、激光、波形和硬件相互隔离。
- 原有 APP 协议和设备行为保持兼容。
- 重构完成后可以构建、烧录，并由用户统一进行真实设备验收。

## 2. 用户需求对应的设备闭环

```text
客户使用 APP
  ↓ BLE 连接
ESP32 识别设备和会话
  ↓
APP/后端完成订单授权后，APP 下发签名授权凭据
  ↓
ESP32 保存并核验设备授权状态
  ↓
用户发送 WAVE_START
  ↓
授权资格 + 在位 + 稳定 + 传感器健康 + 安全状态
  ↓
SystemStateMachine 决定是否允许启动
  ↓
WaveModule 输出律动
  ↑
LaserModule 持续报告在位、稳定、离位和测量故障事实
```

关键边界：

- 后端是订单、支付和合同状态的真相源。
- APP 是联网核验和 BLE 传输的当前主链。
- ESP32 是本地设备身份、凭据核验、实时安全和输出执行的真相源。
- ESP32 首版不自行通过 Wi-Fi 核验授权。
- 授权失败不能伪装成 `FAULT_STOP`、传感器故障或离位故障。

## 3. 当前源码事实

| 区域 | 当前实现 | 重构判断 |
|---|---|---|
| BLE | `BleTransport` 保留 RX、控制、OTA、TX 任务和 session/conn fence；快照通过 `PlatformSnapshotOwner` 获取 | 连接和发送归 BLE，业务状态不再由传输层直接依赖具体状态机 |
| 命令 | `main.cpp` 组装多个命令服务，`LegacyCommandAdapter` 只负责按命令类型转交 | 服务承担命令族业务，旧命令入口保留兼容 |
| 协议 | `CommandDecoder`、`EventEncoder` 已承载真实解析和编码；`ProtocolCodec` 保留旧调用门面及通用解析/兼容工具 | 旧 APP 字段与语义保持，避免双份解析/编码实现 |
| 状态 | `SystemStateMachine` 管理启停、保护、恢复和快照 | 保留为唯一安全启停 Owner |
| 波形 | `WaveModule` 独占 I2S/DDS/Cue 任务 | 保留，禁止其他模块直接启动/停止 |
| 激光 | `LaserModule` 通过测量、稳定、配置、判断和运行零点 runtime 子对象持有职责，门面仍负责编排和兼容字段 | 保留门面作为调用入口，不重复拥有运行零点观察器 |
| 事件 | `EventBus` 固定容量多 sink、同步发布；当前接入 BLE 与授权观察者 | 每个 sink 只做有界、非阻塞事实接收；禁止在事件回调中写 NVS、发 BLE 或停止波形 |
| 授权 | 旧授权原型仍在归档分支；当前授权施工代码位于隔离的 `authorization-mvp-implementation` 分支，尚未合并重构主线 | 当前实现按独立 Auth Service/Store/Transfer 边界施工；不得把归档原型直接搬运，也不得在证据完成前合并 `main` |

当前架构裁决：`source-and-build-pass / target-board-pending`。阶段 1–8 的源码施工、主机构建及已有主机测试已通过；阶段 9 仍需用户按既定流程烧录后检查声音、连接、律动、激光、安全和 OTA。目标板证据未回收前，不宣称运行验收完成；授权施工已在独立实现分支推进，仍按本节的源码、构建、三端和目标板证据分层放行。

## 4. 目标分层

```text
┌──────────────────────────────────────┐
│ 接入层                                │
│ BleTransport / OTA / BLE session      │
└──────────────────┬───────────────────┘
                   │ raw frame / event
┌──────────────────▼───────────────────┐
│ 协议层                                │
│ CommandDecoder / EventEncoder /       │
│ LegacyProtocolAdapter                 │
└──────────────────┬───────────────────┘
                   │ typed command
┌──────────────────▼───────────────────┐
│ 应用编排层                            │
│ CommandRouter / CapabilityService /   │
│ ConfigService / CalibrationService    │
└─────────────┬──────────────┬──────────┘
              │              │
┌─────────────▼──────┐ ┌─────▼────────────┐
│ 资格与会话层        │ │ 安全状态层       │
│ Authorization       │ │ SystemStateMachine│
│ Session/StartPolicy │ │ Safety/Fault      │
└─────────────┬──────┘ └─────┬────────────┘
              │              │
┌─────────────▼──────────────▼────────────┐
│ 设备能力层                              │
│ WaveModule / LaserModule / Calibration  │
└──────────────────┬───────────────────────┘
                   │
┌──────────────────▼───────────────────────┐
│ 硬件与系统基础层                          │
│ I2S / Modbus / NVS / FreeRTOS / logging   │
└───────────────────────────────────────────┘
```

## 5. 模块接口合同

| 模块 | 允许输入 | 允许输出 | 可依赖 | 禁止事项 |
|---|---|---|---|---|
| `BleTransport` | BLE 回调、原始帧、Event | typed command、发送帧 | 协议边界、CommandBus、EventBus | 不调用 Wave/Laser/FSM |
| `CommandDecoder` | 原始命令字符串 | `Command` 或解析错误 | 类型和协议常量 | 不判断业务资格 |
| `EventEncoder` | Event、Snapshot | 旧协议字符串 | 类型和协议常量 | 不读取硬件或状态内部字段 |
| `LegacyProtocolAdapter` | 旧命令/旧 ACK | 标准命令/兼容响应 | Decoder/Encoder | 不新增业务规则 |
| `CommandRouter` | typed command | ServiceResult/ACK | 各服务接口 | 不直接碰硬件 |
| `AuthorizationService` | 凭据、设备身份、时间事实、当前周期额度总量与累计使用量 | `AuthorizationSnapshot` | Store、Verifier、Policy | 不直接停波、不改安全故障；不要求持久化“剩余额度”字段 |
| `SystemStateMachine` | 用户启停、授权资格、在位、传感器和安全事实 | 状态、输出许可、事件 | WaveControl、EventBus | 不解析 BLE、不读订单 |
| `WaveModule` | 波形参数、FSM 输出许可、Cue | I2S、波形事件、只读摘要 | I2S、FreeRTOS | 不读授权、不读订单 |
| `LaserMeasurementReader` | 传感器配置 | 原始/有效测量 | Modbus/I2C、锁 | 不调用 Wave/FSM |
| `LaserModule` | 测量输入、配置命令 | 测量和安全事实 | Reader、纯策略、事实 Sink | 不直接停波 |
| `NvsStore` | 版本化记录 | 读写结果 | NVS | 不持有业务 Owner |
| `FirmwareDiagnostics` | 低频诊断事实 | 有界日志 | 非阻塞队列、时间源 | 不阻塞实时任务 |

## 6. 唯一 Owner 规则

| 事实/动作 | 唯一 Owner |
|---|---|
| BLE 连接生命周期 | `BleTransport` |
| 原始字符串解析 | `CommandDecoder` |
| 旧协议兼容 | `LegacyProtocolAdapter` |
| 命令分类 | `CommandRouter` |
| 授权凭据有效性 | `AuthorizationService` |
| 设备身份 | `FirmwareDeviceIdentityProvider` |
| 是否允许开始 | `SystemStateMachine` + `StartPolicy` |
| 波形启动/停止 | `SystemStateMachine` |
| I2S/DDS 输出 | `WaveModule` |
| 激光原始采样 | `LaserMeasurementReader` |
| 在位/稳定事实 | `LaserModule` 内部纯策略 |
| 设备持久化 | 对应 Store，不由页面/Router直接写 NVS |
| 对外事件编码 | `EventEncoder` |

## 7. 关键状态与时序

### 7.1 设备运行状态

```text
IDLE
  └─ 用户在位且满足准备条件 → ARMED
ARMED
  └─ 用户启动 + 授权有效 + 无故障 → RUNNING
RUNNING
  ├─ 用户停止 → IDLE
  ├─ 离位/断连/传感器保护 → FAULT_STOP 或既有恢复态
  └─ 授权失效 → 按产品规则拒绝下一次启动；运行中按安全停机合同执行
FAULT_STOP
  └─ 满足既有恢复窗口 → IDLE
```

授权状态不得替代设备运行状态；授权状态必须单独投影：

```text
AuthorizationSnapshot {
  deviceId
  mode: FULL / INSTALLMENT
  status: VALID / EXPIRED / REVOKED / INVALID / UNKNOWN
  effectiveAt
  expiresAt
  contractVersion
  credentialVersion
}
```

### 7.2 首次授权路线

```text
APP 登录并输入订单号
  → 后端核验订单、付款、设备唯一识别码
  → 后端签发授权凭据
  → APP 通过 BLE 发送授权命令
  → ESP32 校验设备 ID、签名、版本、时间策略
  → 独立 Store 原子保存
  → 读回校验成功
  → 返回授权 ACK
  → APP 再查询 CAP/SNAPSHOT
```

“收到授权码”不等于“授权已生效”；只有 ESP32 写入并读回校验成功，才返回成功 ACK。

## 8. 分阶段施工顺序

### 阶段 0：基线冻结

- 既有 BLE 协议 golden frames、旧 APP 行为合同和回归工具作为行为基线。
- 已新增任务、队列、锁和构建资源源码审计；目标板高水位和等待数据待采集。
- 重构前构建产物与固件哈希仍需从可确认的基线提交/产物中核对归档；不可追溯时明确登记证据缺口，不以当前产物代替。
- 本阶段的剩余基线证据纳入阶段 9 对照，不改变业务行为。

### 阶段 1：入口和生命周期收口

- 已完成 `BleLifecycleCoordinator`；BLE 连接/断连事件经控制队列交由协调器。
- `LegacyCommandAdapter` 不承载 BLE 连接/断连动作。
- 保持旧协议和状态机行为，目标板连接提示音/断连提示音仍待阶段 9 验收。

### 阶段 2：协议边界

- 已完成真实实现拆分：`CommandDecoder.cpp` 负责命令解析，`EventEncoder.cpp` 负责事件和快照编码。
- `ProtocolCodec` 的旧 API 委托给新实现，作为兼容门面；共享的严格数值解析、协议常量和兼容文案由 `ProtocolSupport` 提供。
- `BleTransport` 已改为消费解码器、编码器及注入的快照接口，不直接依赖具体状态机。

### 阶段 3：设备能力依赖隔离

- 已完成 `WaveControl`、`WaveObservation`、`MeasurementFacts`、`LaserStatePort` 等窄接口。
- `LaserModule` 使用事实接口向状态机报告测量/状态，不直接控制波形输出。
- `SystemStateMachine` 继续是启动、停止和安全动作的唯一 Owner。

### 阶段 4：命令服务拆分

- 按能力拆出 `CapabilityService`、`WaveCommandService`、`ConfigService`、`CalibrationService`、`ProtectionService`。
- `HubHandler` 变为 `LegacyCommandAdapter`。
- 服务目前以 `bool handle(command, outAck)` 维持兼容 ACK/NACK；尚未改成统一 `ServiceResult`，这不改变旧协议，但属于未来授权接入前可再评审的接口整洁度事项。

当前进度：已迁移波形、能力/身份、安全版本/降级启动、校准与空载、设备配置、实时流、保护命令；`LegacyCommandAdapter` 对每条命令只做一次服务分派，不保留重复业务 fallback。

`DEGRADED_START_SET` 仍可被旧客户端解析并返回当前兼容 ACK，但不再调用状态机授权接口，也不能改变 `start_ready`。Plus 未设置激光型号和已设置型号但测量不可用时，降级是否可开始由 ESP32 本地策略决定。

### 阶段 5：状态机接口化

- 保留 `SystemStateMachine` 为唯一安全 Owner。
- 已使用 `WaveControl`、`MeasurementFacts`、`LaserStatePort` 和 `PlatformSnapshotOwner` 收窄模块依赖。
- `AuthorizationGate` 是后续接口预留方向，当前未实现、未接入启动判定；不以空壳代码提前改变旧行为。
- 源码审计确认 BLE 传输不再直接依赖 `SystemStateMachine` 具体类型。

### 阶段 6：LaserModule 内部拆分

- 已拆分 `LaserMeasurementRuntime`、`LaserStabilityRuntime`、`LaserConfigurationRuntime`、`LaserDecisionRuntime`、`LaserRuntimeZeroRuntime`，分别持有测量、稳定、配置/存储、判断/摘要和运行零点窗口职责。
- `LaserModule` 保留编排、对外 `MeasurementFacts` 和兼容访问外观；运行零点观察器仅由 `LaserRuntimeZeroRuntime` 拥有。
- 此次为结构迁移，未改变激光阈值、状态判断和波形控制合同。

### 阶段 7：协议实现拆分

- `CommandDecoder`、`EventEncoder` 已是真实解析/编码实现；旧 ACK/NACK 兼容路由由 `LegacyCommandAdapter` 提供。
- 保留旧字符串、字段顺序、错误文案和事件语义；golden frame 与主机测试作为源码级证据。

### 阶段 8：任务与资源审计

- 已完成任务/队列/阻塞点源码盘点并记录构建 RAM/Flash 占用，见 [`firmware_task_resource_audit.md`](firmware_task_resource_audit.md)。
- 已区分控制帧与可覆盖测量流的满队策略，并确认当前重构未新增任务、队列或长等待点。
- 任务栈高水位、队列峰值、事件延迟、锁/I2S 等待时长及最低堆内存必须由目标板采集，源码盘点不等于运行时审计完成。

### 阶段 9：重构完成评审

- 源码评审和 `esp32s3_unified` 编译已通过；Evaluator、E8 maintenance bridge、Stage B stream/stop 主机测试已有通过记录。
- 仍需目标板回归 BLE 连接/断开提示音、旧 APP 命令、波形输出/软停、激光在位/稳定/离位保护、安全恢复、OTA，以及任务资源数据。
- 重构前固件哈希若无法从既有记录追溯，应登记该对照证据缺口。
- 目标板验收由用户统一执行；结果未回收前，阶段 9 保持“待目标板验收”，授权不开始。

### 阶段 10：授权模块开发

当前结论：授权 MVP 固件第一包已经在本独立授权分支完成源码和编译闭环，包含签名验签、设备绑定、授权/额度持久化、离线计量、在线时间辅助、运行中额度耗尽软停和独立 Auth BLE 传输。三端真实闭环、目标板行为证据和量产安全仍未完成；因此当前状态是“源码/构建已完成，集成与现场验收待完成”，不能据此宣称重构或产品验收完成。

授权施工在独立分支按协议和兼容边界推进。阶段 9 的目标板证据仍是放行前置条件，但不阻止先完成可回滚的协议和固件施工；授权分支不得在三端闭环和目标板证据完成前合并 `main` 或作为量产固件发布。ESP32 自行 Wi-Fi/MQTT 核验仍为后续备用能力。

本阶段施工范围：

- `AuthorizationService`（唯一业务编排入口，不新增独立线程）
- `AuthorizationTransferManager`（授权传输层组件，负责有界分片、ACK/NACK、重试和资源上限）
- `AuthorizationVerifier`
- `AuthorizationPolicy`
- `AuthorizationStore`
- `UsageMeter`（纯逻辑组件，根据运行事实更新内存用量并触发检查点）
- `AuthorizationSnapshotProjection`
- 授权命令和 ACK/NACK
- 启动资格接入 `SystemStateMachine`

授权功能在业务上保持为一个 `AuthorizationService`，固件内部只按职责拆分组件，不为每个组件新增任务或线程：

```text
AuthorizationService
  ├─ AuthorizationTransferManager
  ├─ AuthorizationVerifier
  ├─ AuthorizationPolicy
  ├─ AuthorizationStore
  └─ UsageMeter

AuthorizationEligibilityPort       → SystemStateMachine 的窄接口
AuthorizationSnapshotProjection    → 查询/回报的只读投影
```

边界约束：

- `AuthorizationTransferManager` 只处理授权二进制分片、ACK/NACK、重试、超时和资源上限，不解析业务授权字段；
- `AuthorizationVerifier` 负责严格 CBOR/COSE 验签、环境、用途、设备绑定和版本输入校验；
- `AuthorizationPolicy` 负责授权状态、版本回退、额度和操作号判断；
- `AuthorizationStore` 负责版本化记录、双槽/提交标记、CRC、读回和失败恢复，不直接做业务决策；
- `UsageMeter` 只接收实际开始、暂停、继续、停止、断连和离线确认等运行事实，更新内存用量并按检查点触发保存，不单独建立任务；
- `AuthorizationEligibilityPort` 只向 `SystemStateMachine` 提供是否允许启动/恢复和商业原因，不是独立业务模块；
- `AuthorizationSnapshotProjection` 负责生成查询和实际回报，原先的 `AuthorizationReport` 不单独建立 Owner；
- 授权组件不得直接操作 `WaveModule`、I2S 或 `LaserModule`，启停和受控停机仍由 `SystemStateMachine` 统一负责。

授权 BLE 传输的施工候选已归档：新增独立 Auth GATT Service，保留旧 NUS/WAVE 和 OTA 通道；唯一工作流为 `BEGIN → CHUNK → COMMIT → ACK/NACK`，用于传输完整 COSE 包。MVP 候选上限为 COSE 1536 字节、传输总长 2048 字节、有效 MTU 至少 64、单连接一个 transfer、约 2KB 临时重组缓冲；未提交数据不得写入正式授权区。具体 UUID、帧头布局、端序、CRC、错误码和兼容矩阵以 SW 三端接口合同 v1 为准，当前不代表已实现。

授权施工还必须满足以下运行约束：旧/新 APP 的原有 WAVE 和设备功能保持兼容；Auth Service 不改变广播、NUS 或 OTA 合同；BLE callback 不执行验签、NVS 或耗时策略；授权处理不得等待或占用 I2S、Wave、Laser 和安全状态机的实时资源；单连接资源有界，忙时返回明确 `BUSY`；授权传输与波形、激光测量、安全停波并发时不得产生欠载、延迟或语义变化。阶段 10 的性能验收必须与无授权基线对照，不能只凭编译通过。

## 9. 测试蓝图

### 9.1 主机/纯策略测试

- 命令解析、路由和旧协议兼容。
- 状态机合法/非法转换。
- 授权签名、版本、设备 ID、过期、撤销、重复和篡改。
- NVS 记录版本、校验、读回失败和迁移失败。
- session/conn 乱序、迟到命令和重复断连。

### 9.2 目标板测试

- 冷启动、BLE 连接/断开/重连。
- CAP、SNAPSHOT、WAVE 全命令矩阵。
- 连接音、断开音、软停和 I2S 独占。
- 在位、稳定、离位、传感器故障和恢复。
- 任务栈、队列、堆和长时间运行。
- 授权写入、重启、掉电、无网络、无效凭据。

### 9.3 烧录和 OTA 测试

- 构建 `esp32s3_unified`。
- 烧录并记录固件哈希、设备身份和分区状态。
- 启动自检、BLE ready、传感器 ready。
- 首次 OTA 启动成功后确认有效。
- 首次启动期间断电/崩溃，确认回滚到旧版本。
- OTA 不破坏授权 Store、配置 Store 和旧协议。

## 10. 完整重构完成标准

只有以下条件全部满足，才称为“完整重构完成”：

1. `main.cpp` 只负责初始化和依赖组装。
2. `HubHandler` 已退化为旧协议兼容适配器。
3. 协议解码、编码和兼容实现分离。
4. `SystemStateMachine` 是唯一启停和安全 Owner。
5. `LaserModule` 不直接控制 Wave，不持有不必要的具体实现依赖。
6. 所有跨任务边界都有队列、阻塞和丢失策略。
7. 旧 APP 全部核心功能与重构前一致。
8. 编译、主机测试、目标板测试、烧录测试和 OTA 回滚证据齐全。
9. 授权门禁只能经独立 capability/`authorization_required` 路径接入，不能改变未启用授权设备的旧启动行为；当前授权分支已完成源码接入，仍待三端和目标板证据。

## 11. 施工与交付规则

- 所有代码在独立 worktree/分支施工。
- 每个阶段独立提交，失败可单阶段回滚。
- 不把未完成重构合并到 `main`。
- 用户不需要逐批确认；只有产品规则、现场设备结果或不可推断的硬件问题才需要用户参与。
- 真机测试由用户统一执行；我负责准备构建产物、测试矩阵、串口观察点和结果解释。

## 12. 依赖图与初始化顺序

### 12.1 目标依赖方向

```text
main / CompositionRoot
  ├─ BleTransport → ProtocolBoundary → CommandBus
  ├─ CommandRouter → Capability/Config/Calibration/Protection Services
  ├─ AuthorizationService → Verifier + AuthorizationStore + DeviceIdentity
  ├─ SystemStateMachine → WaveControl + MeasurementFacts + EventSink
  ├─ LaserModule → MeasurementReader + PurePolicies + MeasurementFactsSink
  └─ WaveModule → I2S Driver + AudioTask
```

禁止形成以下反向依赖：

- `WaveModule → AuthorizationService`
- `LaserModule → WaveModule` 具体类型
- `BleTransport → SystemStateMachine/WaveModule/LaserModule` 具体业务对象
- `ProtocolCodec → 业务状态或硬件`
- `AuthorizationService → WaveModule/LaserModule`
- 任意模块绕过 `SystemStateMachine` 直接启停波形

### 12.2 初始化顺序

```text
基础日志/时间/硬件
  → DeviceIdentity
  → Stores（只打开，不执行业务迁移）
  → WaveModule/I2S task
  → SystemStateMachine
  → LaserMeasurementReader/LaserModule task
  → AuthorizationService（加载并校验快照）
  → CommandRouter/CommandBus
  → BleTransport queues/tasks
  → Event sink
  → BLE advertising/ready
```

启动失败必须有明确阶段原因；不得把授权存储失败伪造成激光故障，也不得在 Wave task 未就绪前接受启动。

## 13. 任务、队列和事件资源基线

现有任务和队列必须在阶段 A 记录实际配置；以下是施工时必须填写的合同，不允许只写“异步处理”。

| 任务/队列 | 当前角色 | 必填记录 | 满队/阻塞策略 |
|---|---|---|---|
| BLE callback | 捕获 BLE 事件 | 不分配大对象、不调用业务耗时函数 | 只入控制队列；失败记录并返回 |
| `BleCtrl` / controlQueue | 命令顺序处理 | 栈、优先级、长度、消息 sizeof、最大处理时长 | 控制命令不可静默丢失；满队返回明确 NACK |
| `BleTx` / control TX | ACK、NACK、关键事件 | 栈、优先级、长度、峰值水位 | 控制消息优先；失败有诊断 |
| `BleTx` / stream TX | 测量流 | 栈、队列长度、覆盖规则 | 允许按策略覆盖旧流帧，不影响控制帧 |
| `BleOta` / OTA queue | OTA | 栈、块大小、队列长度 | 与普通命令隔离，断连终止并清理 |
| `I2S_Audio` | DDS/Cue/I2S | 栈、优先级、DMA、写入阻塞时长 | 不等待授权、日志或 BLE 锁 |
| `LaserTask` | 采样与事实生成 | 栈、周期、传感器读耗时 | 采样失败按既有健康状态处理 |
| DiagnosticLog | 日志写入 | 栈、容量、写入延迟 | 队满丢低优先级日志，不阻塞业务 |

所有 `portMAX_DELAY`、互斥锁和同步 `EventBus::publish` 调用必须列出调用上下文和最坏等待时间。事件同步发布不得直接在实时任务中执行 BLE notify 或文件写入。

## 14. 命令与事件矩阵要求

阶段 A 必须生成并维护 golden matrix，至少覆盖以下命令族：

| 命令族 | 唯一 Owner | 成功结果 | 失败结果 | 兼容要求 |
|---|---|---|---|---|
| `CAP?`/身份/安全查询 | CapabilityService | 旧 ACK 字段 | 原 NACK 原因 | 字段顺序和预算不变 |
| `DEVICE_*` | ConfigService | 读回后 ACK | 配置/存储 NACK | 旧 APP 可用 |
| `WAVE:SET` | WaveCommandService | 参数 ACK | 参数错误 NACK | 不改参数语义 |
| `WAVE:START` | StartAdmission + FSM | `RUNNING`/ACK | 启动原因 NACK | 不绕过安全门 |
| `WAVE:STOP` | FSM | 受控停波/ACK | 仅报告实际失败 | 停波原因不混用 |
| `AUDIO:CUE` | CueService/Wave | 去重 ACK | 本地/忙/无效 NACK | session 规则不变 |
| 校准/空载/流 | Calibration/Stream Service | 读回 ACK | 原因码 NACK | 不改变测量时序 |
| 保护开关 | ProtectionService/FSM | 状态 ACK | 参数 NACK | 安全语义不扩张 |

事件矩阵必须列出：来源任务、事件身份、是否可丢、编码器、TX 队列、旧 APP 展示和恢复行为。协议 golden frame 以文件回放对比，不以“编译通过”代替。

## 15. LaserModule 拆分边界

`LaserModule` 当前是过渡门面；后续按以下顺序拆分，数据所有权不得重复：

1. `MeasurementRuntime`：原始采样、有效性、健康状态。
2. `PresenceStabilityPolicy`：在位、稳定、baseline、start-ready。
3. `CalibrationService`：模型、空载距离、校准捕获。
4. `LaserConfigStore`：设备/传感器配置和版本迁移。
5. `StreamPublisher`：采样流订阅、节流和 BLE 发布请求。
6. `RunSummaryCollector`：运行摘要和停止摘要。
7. `SafetyFactsSink`：向 FSM 提交 typed 事实，不暴露 FSM 内部字段。

拆分期间 `LaserModule` 继续作为兼容门面；每次只迁移一组职责，先由 focused tests 证明输入/输出一致，再删除门面内部旧实现。

## 16. 授权前置设计（重构完成后才实施）

### 16.1 业务边界

- 本固件授权只承载律动仪设备合约资格：全款、分期、结清、到期、撤销等。
- 音乐订阅是独立业务，不进入设备授权状态机。
- 每台设备单独保存和同步授权，不设置全局授权开关。

### 16.2 授权接口

```text
ProtocolBoundary
  → CommandRouter
  → AuthorizationTransferManager
  → AuthorizationService
      ├─ AuthorizationVerifier
      ├─ AuthorizationPolicy
      ├─ AuthorizationStore
      └─ DeviceIdentityProvider
  → CommercialEntitlementSnapshot
  → StartAdmissionPolicy
  → SystemStateMachine
```

推荐凭据字段：

```text
schema_version, device_id, grant_id, grant_version,
contract_mode, entitlement, valid_from, valid_until,
settled, revoked, issued_at, issuer, key_id,
algorithm, nonce, signature
```

设备只内置公钥/验证材料，服务器私钥不进入 APP 或 ESP32。授权 Store 必须独立命名空间、版本化、双槽/原子提交、读回校验和失败回滚。

### 16.3 旧授权原型不得直接合并的原因

- 原型的完整性校验不能替代签名真实性。
- 原型缺少有效期、撤销、签发者、算法和 key_id 等合同字段。
- 分片传输缺少完整的大小、超时、乱序、重连和 BLE session 约束。
- 原型与 `HubHandler`、FSM 商业启动开关耦合，不能作为最终 Owner。

授权传输必须单独由 `AuthorizationTransferManager` 管理：

- `BEGIN` 绑定 `transportSessionId/connectionId`、`transfer_id`、总长度、哈希和凭据版本。
- `CHUNK` 有固定最大长度、顺序/幂等规则和总大小上限，禁止无限 `String` 拼接。
- `COMMIT` 先验证长度、哈希、签名、设备 ID 和版本，再执行原子写入和读回校验。
- 支持 `ABORT`、超时清理、断连清理和旧 session 拒绝；半包不得落盘为有效授权。

### 16.4 当前授权施工进度（2026-11-05）

#### 16.4.1 施工进度跟踪

| 施工项 | 状态 | 当前证据/边界 |
|---|---|---|
| ESP32 授权验签、设备绑定、持久化、离线计量、运行中软停 | ✅ | 当前分支源码已施工；主机 focused tests 与构建证据已归档 |
| TEST 固定向量固件验证工程 | ✅ | 4 个正向向量、1 个篡改向量；独立 PlatformIO 工程已编译 |
| ESP32 产品构建 | ✅ | `esp32s3_unified` 与 `esp32s3_auth_test` 已编译；不等于真机验收 |
| 本轮 ESP32 固件代码改动 | ✅ | 新增连接会话内 `ONLINE_CHECK` 重放缓存、ACK v2 用量回报、授权测试镜像空快照门禁、用量检查点失败保护和主机契约测试；两套固件及向量工程已复编译 |
| APP 连接 epoch Gate | ⏳ | 属于 SW 分支的 opt-in 边界；固件未自动接入全局连接链 |
| Backend/APP/ESP32 真实闭环 | ⏳ | 需要页面挂载、测试/生产 Signer、真实设备和用户 Run |
| 目标板资源高水位与运行行为 | ⏳ | 需用户烧录后采集任务栈、队列、延迟、堆和原有功能回归 |
| 受管设备的 NVS 不可用策略 | ⏳ | 当前 `AuthorizationService::begin()` 在无快照时按历史全款兼容放行；若 NVS 打不开，受管设备存在 fail-open 风险。量产前必须增加可区分的受管标记/安全启动策略，或明确并验证 fail-closed 边界 |
| 生产信任锚 | ⏳ | `esp32s3_auth_test` 仅注入 TEST 公钥；默认 `esp32s3_unified` 未注入生产公钥，验签会返回 `AUTH_TRUST_ANCHOR_UNAVAILABLE`。生产公钥注入、轮换和防测试密钥混入仍未完成 |
| 量产 Secure Boot/Flash Encryption/生产信任锚 | ⏳ | 不属于当前 MVP 证据，另行施工 |

#### 16.4.2 2026-11-07 三端审计新增固件问题

| 优先级 | 问题 | 影响 | 跟踪状态 |
|---|---|---|---|
| P0 | `AuthorizationTransferManager` 在 `ONLINE_CHECK` 应用前先消费 challenge；同一签名包因 ACK 丢失重传时，第二次没有可消费 challenge，服务层的重复 `response_id` 分支无法到达 | 在线恢复重试不能满足三端幂等合同 | ✅ 已增加连接会话内的有界 `AuthorizationOnlineCheckReplay`：同一 `session_id + operation_id + payload_digest` 返回原 ACK，不重复消费 challenge、不重复写 `TimeAssistSlot`；断开重连清空缓存并要求新 challenge/新 operation |
| P1 | `ONLINE_CHECK` 目前只检查 `expires_at >= server_time_utc`，没有使用设备可信时间判断回包是否已过期 | 过期时间字段不能独立形成有效期限门禁 | ⏳ 作为量产前时间安全审计项；MVP 需明确只作辅助信息还是增加可信时间比较 |
| P1 | `esp32s3_unified` 不包含正式授权信任锚，`esp32s3_auth_test` 只能用于 TEST | 当前只能验证测试镜像，不能作为生产授权固件 | ⏳ 保持为发布门禁；本轮不把 TEST 公钥混入产品镜像。生产公钥注入、key rotation、构建门禁和 Secure Boot/Flash Encryption 待施工 |

本节与 SW 主项目的[三端全面审计记录](../../../../SW_worktrees/authorization-mvp-implementation/docs/system/SW律动仪授权三端交互复核与修复方案-20261106.md#13-2026-11-07-三端全面审计结果)保持一致。目标板未烧录前，不把上述问题写成运行失败；它们属于源码合同和发布门禁缺口。

### 16.4.3 2026-11-07 固件闭环复核结果

- `AuthorizationOnlineCheckReplay` 只保留当前 BLE 会话的最后一次成功 `ONLINE_CHECK` 结果，绑定 `session_id`、`operation_id` 和完整包 SHA-256；相同请求在 ACK 丢失后可重放，其他请求仍必须通过当前 challenge。
- 该缓存不落 NVS。断开/重连由 `onAuthorizationSessionStarted()` 清除，重连必须重新获取 challenge 并由 Backend 生成新的 `operation_id`。这样避免增加写放大，也不把传输重放缓存伪装成长期授权状态。
- 已补充主机契约测试，覆盖同会话同请求命中、错会话、错 operation、错包摘要和清除后拒绝。
- 仍需在三端合同中保持同一规则：ACK 丢失时 APP 在同一 BLE 连接复用原 `operation_id` 和原签名包；若连接已断开，必须重新走 challenge/ONLINE_CHECK，不得复用旧包。

已施工的第一包：

- `AuthorizationStatePort`：只向 `SystemStateMachine` 暴露“是否允许新启动”和原因码；不改写安全故障、不直接控制 Wave。
- `AuthorizationStore`：独立 `sw_auth` NVS 命名空间，授权快照和用量快照分别双槽保存，带 generation、提交标记、CRC 和写后读回。
- `AuthorizationService`：恢复授权总量与累计用量；无授权快照时保持历史全款设备的免授权兼容；分期设备在 entitlement、设备绑定和额度均满足时才允许启动。
- `SystemStateMachine`：保留既有故障、配置、Plus 安全和 start-ready 判断顺序，最后才执行授权启动门禁。
- `BleTransport`：新增独立 Auth GATT Service、RX 有界队列和 TX 通知入口；BLE 回调只复制并排队，授权业务线程才消费，旧 NUS/WAVE 与 OTA 通道未改。
- `AuthorizationTransferManager`：已加入 `BEGIN → CHUNK → COMMIT` 的固定长度/顺序/会话围栏/SHA-256 检查；完整包现在会进入验签、设备绑定、用途/版本检查和授权服务，只有 NVS 写入并读回成功才返回 ACK。
- `AuthorizationVerifier`：已使用 ESP-IDF 自带 TinyCBOR + mbedTLS 建立 COSE_Sign1/ES256 验签和 payload 字段边界；仅 `esp32s3_auth_test` 构建注入 TEST 公钥，默认产品环境无 TEST 信任锚，避免把测试密钥带入生产固件。
- `AuthorizationService` 存储故障边界：当前无授权快照会保持历史全款免授权兼容；这能保护已售旧全款设备，但在 NVS 不可用且设备本应受管时无法区分两者，量产前必须补充受管标记或明确的 fail-closed 策略。
- `AuthorizationService`：已区分 `INITIAL_AUTH/AUTH_UPDATE` 与 `QUOTA_TOPUP`；补额只替换当前周期额度并清零当前周期用量，同一 `quota_update_id` 幂等，不覆盖分期资格。
- `AuthorizationService`：离线运行累计采用 next-usage 写入成功后再替换内存快照；同一 `grant_version` 重传比较完整快照，避免同版本不同权益或额度被误判为幂等。
- `AuthorizationTransferManager`：增加单次传输 15 秒空闲、60 秒总时长上限；超时/过期清理临时包并返回独立错误码。
- `AuthorizationService`：已建立 `AuthorizationConnectionStatePort`，只接收 APP 后续确认的网络状态边界；未引入无签名的在线放行逻辑。
- `AuthorizationTransferManager`：已加入独立 `OFFLINE_REQUEST` 状态帧；只允许把已有有效分期授权降为离线状态，重复请求只回报状态，不写授权或用量；在线恢复仍只接受签名 `ONLINE_CHECK`。
- `EventBus`：已改为固定容量多 sink；授权服务只观察 `WAVE_OUTPUT` 事实并记录轻量内存状态，不从实时回调执行 NVS、BLE 或停波。
- `AuthorizationUsageMeter`：已接入 `AuthorizationService::tick` 和轻量主循环；离线且实际输出上升沿记一次会话，按单调毫秒累计输出秒数，默认 300 秒检查点，停止/恢复在线时刷新，额度截断，持久化失败保留 pending 供重试；一次检查点合并写入 `UsageSlot`。
- `AuthorizationStatePort` / `SystemStateMachine`：已增加运行中资格查询和受控停机边界；额度耗尽时沿现有 `stopSoft()` 路径停止，原因保留授权码，来源和安全效果均为 `NONE`，不生成安全故障。
- `test_firmware/auth_vector_smoke`：新增独立 TEST 向量验证工程；直接编译生产 `AuthorizationVerifier` 与 4 个正向/1 个篡改 COSE 样本（含全款长期授权），输出验签结果；该工程只用于联调验证，不属于产品或工厂烧录目标。施工检查命令：`cd test_firmware/auth_vector_smoke && python3 -m platformio run -e esp32s3_auth_vector_test`。
- `esp32s3_auth_test` 与正式 `esp32s3_unified` 均已完成编译；TEST 构建只用于主机/静态联调，不是生产或烧录目标。

尚未施工：

- Backend/APP/ESP32 三端真实设备闭环和设备验收仍待施工，真实设备计量、额度耗尽停机和 APP 用户可见结果仍待验收。

因此，当前固件包已经完成“签名授权包可验证、可按用途应用、可安全持久化并接入现有启动 Owner”的源码和编译闭环；本轮又完成了“在线签名时间回包→TimeAssistSlot→重启恢复”“Wave 输出事实→授权观察边界”“离线输出→UsageSlot 检查点写回”“额度耗尽→授权原因软停”和“固定 COSE 向量→固件 verifier 编译验证”的源码闭环。仍不代表 APP/Backend 联调、目标板行为或量产安全已经通过，也不能单独作为量产固件。特别是 NVS 不可用时受管设备的 fail-open 边界和生产 trust anchor 尚未收口。上述安全稳定修正已通过静态不变量检查，`esp32s3_auth_test`、`esp32s3_unified`、独立向量验证工程、UsageMeter focused test 和评估器单元测试均已复跑通过。
- ACK 只有在持久化成功并读回一致后才能表示“授权生效”。

#### 16.4.4 2026-11-25 三端修复后的固件边界

- ACK v2 在 `grant_version` 后追加 `used_session_count`、`used_runtime_sec` 两个大端 U32；ACK v1 仍可由 APP 解析并将用量视为 0。固件成功、拒绝、离线和同会话重放结果都填入当前用量快照，APP 再上报 Backend。
- `AuthorizationService::tick()` 现在返回检查点写入结果。签名授权或额度更新应用前，若待写 `UsageSlot` 无法持久化，返回 `AUTH_USAGE_PERSIST_FAILED`，不继续替换授权基线；同版本快照但用量 grant/period 不一致返回 `AUTH_USAGE_BASELINE_MISMATCH`，不清零已用量。
- `SW_AUTH_REQUIRED_BUILD` 仅加入 `esp32s3_auth_test`，授权测试镜像无授权快照时拒绝启动；`esp32s3_unified` 未定义该宏，继续保护已售全款旧固件的免授权兼容路线。该门禁已完成编译检查，尚未做目标板首次启动验收。
- 当前固件资源开销仍是有界的。授权不新增实时任务，BLE 回调只排队，NVS 仍按检查点低频写入。ESP-IDF 官方文档说明 NVS 适合小数据、低频写入，约 500ms 高频写入会快速损耗闪存，因此当前默认检查点仍为 300 秒。参考 [ESP-IDF 文件系统注意事项](https://docs.espressif.com/projects/esp-idf/en/v5.4/esp32s3/api-guides/file-system-considerations.html)。

授权拒绝建议通过独立的 `StartAdmissionDecision` 返回“商业资格不足”，不新增安全 `FaultCode`，不进入 `FAULT_STOP`，不触发安全停波事件。

### 16.4 尚待产品决定的授权规则

- 无网络时设备可使用多久。
- 到期时正在训练的处理方式。
- 设备本地时间不可信时的策略。
- 分期结清、撤销和争议状态的生效时点。

这些规则未确认前，只能设计接口和测试桩，不能写入固件默认行为。

### 16.5 旧设备兼容与能力开关

- 重构阶段不得把默认授权拒绝直接接入现有 `requestStart()`，否则旧 APP/旧设备会被意外锁死。
- 授权能力必须通过版本化 capability/feature gate 显式启用；未启用授权能力的旧固件保持原有启动行为。
- `CAP/SNAPSHOT` 的旧字段语义和首包长度不能静默改变。
- 授权状态优先通过版本化能力查询或独立状态命令返回，不直接塞入固定长度的旧 `SNAPSHOT`，除非完成 MTU、字段兼容和旧 APP 忽略规则评审。
- 设备身份始终由 `FirmwareDeviceIdentityProvider` 提供，APP 传入的设备 ID 只作为匹配条件，不能成为真相源。

当前业务存量边界：目前没有已销售的分期设备；已售设备全部是全款旧固件设备。因此，旧固件默认保持原有启动和输出行为，不能因授权模块尚未存在而锁定。未来分期设备只有在新固件具备 Auth Service、配套 APP 能完成 `BEGIN/CHUNK/COMMIT`、首次授权已持久化并回报成功后，Backend 才能启用 `authorization_required=true`。

当前产品线与版本组合原则（2026-11-25）：

| 产品线 | 固件形态 | 型号与升级路线 |
| --- | --- | --- |
| 现有非授权统一版 | 一个固件支持 Base/Plus；空白板默认 Base，Demo APP 可设置型号和 Plus 参数 | 继续原名称和原版本路线，例如 `1.1.3 → 1.1.4 → 1.1.5` |
| 授权版 Base | 独立授权 Base 构建 | 只走 `SW-ESP32-AUTH-BASE-*` 后续版本 |
| 授权版 Plus | 独立授权 Plus 构建 | 只走 `SW-ESP32-AUTH-PLUS-*` 后续版本 |

现有非授权统一版不因授权施工改变原有启动、输出、名称或升级路径。授权 Base、授权 Plus 的生产构建和升级目标分开管理；三条路线之间不进行普通互升。源码可以共享公共模块，发布产物、版本记录和设备匹配必须按产品线与型号分开。

此前“旧/新 APP 与旧/新固件”的组合表只作为历史审计材料，不再作为当前在售或授权产品的升级路线。存量设备迁移需要独立产品决定和专项验收。

固件只执行签名授权凭据中的实际资格，不直接执行 Backend 的 `authorization_required` 布尔目标。首次授权、授权更新、锁定、结清和存量迁移都必须经过 `AuthorizationVerifier`、`AuthorizationPolicy`、`AuthorizationStore`，成功持久化后再通过 `AuthorizationEligibilityPort` 提供给 `SystemStateMachine`；目标值未送达时不得覆盖本机当前有效状态。`authorization_required=false` 表示全款或已结清长期授权：离线额度字段填 0 并忽略，不启动离线计量和额度门禁。

ESP32本地授权快照建议保存设备绑定、`authorization_required`、`entitlement`、`contract_mode`、`grant_id`、`grant_version`、payload 指纹、有效期、当前周期额度总量、累计次数/秒数、已处理 `quota_update_id`、运行同步状态以及 generation/提交标记/CRC。`QUOTA_TOPUP` 在当前周期内替换额度基线并将当前周期已用次数/秒数重置为 0，同一 `quota_update_id` 不能重复生效；月份切换由 `AUTH_UPDATE` 建立新周期。订单手机号、验证码、付款流水不进入快照。上电时只恢复最新完整快照；不清零用量、不降低版本、不自动恢复中断训练；快照损坏时保留旧有效快照并对已启用授权门禁的设备拒绝启动。旧全款免授权设备的存量迁移另列为 MVP 后专题。

NVS施工建议：授权/额度更新写入非活动槽位，完成读回和完整性校验后再切换活动槽位；用量检查点使用有界的小记录，不能按秒写Flash；所有写入在非实时上下文完成，Wave/I2S、Laser和BLE callback不直接写NVS。掉电时无提交标记的新槽位必须被丢弃，不能覆盖旧有效授权。NVS的掉电恢复和磨损均衡能力不能替代生产阶段的NVS Encryption、Flash Encryption和防整片回滚措施。

当前固件的 `DeviceConfigStore` 已采用双槽、generation、提交标记和 CRC；授权建议复用这一存储模式，但使用独立 `AuthorizationStore`、独立 namespace 和独立字段。推荐把授权资格/额度放在 `AuthSlot` 双槽，把累计次数/秒数放在带 `auth_generation`、`grant_version` 和 `quota_period_id` 绑定的 `UsageSlot` 双槽。这样授权更新只在必要时写大记录，离线检查点只写小记录；上电发现两者代际不一致时，使用授权快照定义的安全基线，不把旧周期用量套入新授权。

## 17. 证据与放行门禁

每一阶段必须分别提供：

| 证据层 | 证明内容 | 不能替代 |
|---|---|---|
| 源码审计 | Owner、依赖、状态和调用路径 | 真机行为 |
| 主机测试 | 纯策略、协议、存储边界 | BLE/I2S/传感器时序 |
| 编译产物 | 可链接、分区、资源预算 | 设备可用 |
| 目标板测试 | 任务、BLE、I2S、传感器、回滚 | APP 体验 |
| APP 联调 | 用户操作到设备结果 | 生产部署 |
| 真机验收 | 指定设备上的可见/可听结果 | 代码结构正确性 |

必须保留：固件哈希、构建环境、配置文件、串口原始日志、golden frame 回放、测试结果和失败回滚记录。

## 18. 文档同步事项

`docs/architecture_runtime.md` 当前有两处需要在后续文档施工中同步核实：

- 用户离位源码实际调用 `SystemStateMachine::onUserOff()`，不能写成 BLE 断连入口。
- BLE 断连入口现在由 `BleLifecycleCoordinator`，不是旧的 `HubHandler`。

历史说明、归档授权原型和候选蓝图不能覆盖当前源码事实；每次阶段收口时同步架构说明、施工蓝图和测试证据。

## 19. 实际施工记录

### 阶段 1–8 施工收口（历史记录，2026-10-22）

> 本节只记录重构阶段 1–8 当日的基线事实；授权施工随后在独立实现分支推进，以下“未新增/未接入”不代表当前授权分支状态。

- 分支：`codex/construct/esp32-architecture`，独立 worktree；主仓和 `main` 未修改。
- 命令服务：波形、能力、校准、设备配置、测量流和保护命令分别由服务承接，旧入口只分派。
- 协议边界：命令解码、事件/快照编码各有真实实现；BLE 使用边界实现，快照通过 `PlatformSnapshotOwner` 注入接口获取。
- 状态边界：激光通过窄接口提供测量事实；状态机仍唯一决定运行与安全动作。
- 激光职责：测量、稳定、配置、判断、运行零点窗口分别拆到 runtime 子对象；去除重复的运行零点观察器所有权。
- 资源审计：新增 [`firmware_task_resource_audit.md`](firmware_task_resource_audit.md)，明确源码已知配置和需真机采集的指标。
- 授权：未新增授权服务、授权命令、授权 Store 或启动门禁。

验证记录：`python3 -m platformio run -e esp32s3_unified` 通过；Evaluator、E8 maintenance bridge 和 Stage B stream/stop 主机测试通过。构建/主机测试不代表目标板功能验收。

### 20. 2026-11-25 授权模块架构与代码质量复核

本节记录授权开发分支本轮复核后的源码事实，不代表 `main` 已合并，也不代表目标板/APP 真机验收。

| 模块 | 本轮结论与修正 | 证据/边界 |
| --- | --- | --- |
| `AuthorizationService` / `AuthorizationPolicy` | 每个授权 BLE 会话开始时，受管设备连接状态重置为 `UNKNOWN`；只有签名 `ONLINE_CHECK` 或已接受的 `OFFLINE_REQUEST` 才能恢复启动资格；当前连接成功应用授权/补额也视为在线观察。旧全款 `authorization_required=false` 路线不受影响。 | `esp32s3_auth_test`、`esp32s3_unified` 构建；需真机重连、断网和启动门禁验收 |
| `AuthorizationStore` | `TimeAssistSlot` generation 到 `UINT32_MAX` 时拒绝递增写入，保留旧记录；不会回绕覆盖可信时间。 | 编译通过；边界注入仍待目标板 |
| `AuthorizationTransferManager` | challenge 首次通知失败时保留未消费 challenge，按 250ms 有界重试；不会在控制循环中无限刷通知。 | 编译通过；需真机验证 MTU 协商和迟到 ACK |
| `BleTransport` | 二进制授权通知按 `negotiatedMtu - 3` 检查，超长直接拒绝并记录；不截断、不复用旧文本分片器。 | 编译通过；低 MTU ACK 分片仍未实现 |
| 现有律动链 | 授权使用独立 Auth GATT；`WAVE:*`、参数、Base/Plus、激光和安全状态模块未改协议。 | 本轮未做 APP Run/目标板回归 |

安全边界：Backend 的 `device-report` 仍是登录 APP 代报，ESP32 ACK 尚未带设备级签名/硬件证明；MVP 只把账号、设备、操作号和历史留痕作为审计围栏，不能作为量产防伪完成证明。量产前必须另行完成设备密钥/签名、Secure Boot/Flash Encryption、存储防回滚和物理刷机测试。

低 MTU 处理边界：当前实现拒绝超长授权通知并等待/重试 challenge；如果产品要支持无法容纳 ACK 的低 MTU 对端，必须先冻结 ACK 分片帧、重组、超时、去重和三端测试向量，再施工，不能仅提高缓冲区大小。

### 阶段 4 第一子批次：波形命令服务化

- 新增 `src/services/WaveCommandService.h/.cpp`。
- `HubHandler` 先按 `handles()` 将波形、启动、停止、Cue 和旧 F/I/E 命令转交给服务。
- 保留原 `SystemStateMachine::requestStart/requestStop`、`WaveModule`、ACK/NACK、session Cue 和日志语义。
- 未接入授权门禁，未改变旧启动行为。

验证：`python3 -m platformio run -e esp32s3_unified` 通过；RAM 15.1%，Flash 15.8%。

### 阶段 4 第二子批次：能力命令服务化

- 新增 `src/services/CapabilityCommandService.h/.cpp`。
- 已迁移 `CAP_QUERY`、`DEVICE_IDENTITY_QUERY`、`DEVICE_SECURITY_QUERY`、`DEGRADED_START_SET`。
- `HubHandler` 保留旧命令入口和兼容 ACK/NACK，但不再承载这些能力业务实现。
- 未改变 CAP、设备身份、安全版本和降级启动的协议字段或状态语义。

验证：`python3 -m platformio run -e esp32s3_unified` 通过；RAM 15.1%，Flash 15.8%。

