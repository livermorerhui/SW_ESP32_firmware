# SonicWave ESP32S3 固件业务模块架构与重构设计

状态：`design`（设计稿，尚未施工）
日期：2026-10-21
适用范围：ESP32S3 固件、SW APP、后台授权链路

## 1. 先用人话说明

律动仪可以先按用户能理解的业务拆成几块：

```text
蓝牙连接
  -> 传输协议
  -> 设备身份 / 授权
  -> 律动会话
  -> 正弦波输出
  -> 激光传感器持续监测
  -> 安全保护决定继续、暂停或停止
```

用户在 APP 上点击“开始”后，不是 APP 直接让正弦波输出，而是：

```text
用户点击开始
  -> APP 通过 BLE 发送命令
  -> ESP32 判断设备授权、用户在位和安全状态
  -> 律动会话批准启动
  -> 正弦波模块执行输出
  -> 激光模块持续提供传感器事实
  -> 安全模块必要时通知会话停止输出
  -> ESP32 通过 BLE 把结果返回 APP
```

后台只负责账号、订单、付款和授权签发；正常律动期间，ESP32 不依赖后台实时在线。

本文件是目标设计，不代表代码已经按此结构完成。当前实际运行结构仍以 [`architecture.md`](./architecture.md) 和 [`architecture_runtime.md`](./architecture_runtime.md) 为准。

## 2. 当前固件已经有什么

当前代码已经具备这些主要模块：

| 业务功能 | 当前代码入口 | 当前职责 |
| --- | --- | --- |
| 蓝牙连接 | `src/transport/ble/BleTransport.*` | BLE 服务、连接、断开、收发 |
| 传输协议 | `src/core/ProtocolCodec.h` | 命令解析、事件编码、旧协议兼容 |
| 命令分发 | `src/core/CommandBus.h`、`src/main.cpp` | 将命令交给具体模块 |
| 律动会话 | `src/core/SystemStateMachine.*` | `IDLE/ARMED/RUNNING/FAULT_STOP` 和启动、停止 |
| 正弦波输出 | `src/modules/wave/WaveModule.*` | LUT/DDS、参数平滑、I2S/DMA、软停 |
| 激光传感器 | `src/modules/laser/LaserModule.*` | Modbus 读取、重量、稳定、离位、测量事件 |
| 事件回传 | `src/core/EventBus.h` | 将状态、测量、安全事件送往 BLE |
| 配置与校准 | `src/modules/laser/*Store.*` 等 | 设备配置、校准、传感器参数 |
| OTA 与诊断 | `src/modules/ota/`、`src/diagnostics/` | 升级、日志、诊断 |

当前的主要集中点是：

1. `main.cpp` 中的 `HubHandler` 仍负责较多命令协调。
2. `ProtocolCodec` 同时承担协议解析、编码和兼容处理。
3. `LaserModule` 对外是一个较大的综合门面，内部虽已有多个子模块。

这说明固件已经有模块化基础，但业务边界还需要继续收口。

## 3. 目标业务模块地图

```text
ESP32S3 固件
├── A. 蓝牙连接
│   ├── 连接 / 断开 / 重连
│   ├── RX 接收 / TX 通知
│   └── 连接会话编号
├── B. 传输协议
│   ├── 帧解析与组装
│   ├── 命令与 ACK/NACK
│   ├── 事件编码
│   └── 旧协议兼容
├── C. 设备身份
│   ├── 固件设备 ID
│   ├── 型号与能力
│   └── 固件版本
├── D. 律动授权（新增）
│   ├── 授权凭证验签
│   ├── 设备绑定校验
│   ├── 全款 / 分期状态
│   ├── 授权持久化
│   └── 是否允许商业使用
├── E. 律动会话
│   ├── 空闲 / 准备 / 运行 / 暂停 / 停止
│   ├── 开始 / 停止 / 恢复
│   └── 综合授权与安全条件
├── F. 正弦波输出
│   ├── 频率 / 强度
│   ├── 波形生成
│   ├── I2S / DMA
│   └── 平滑启动 / 软停止
├── G. 激光传感器
│   ├── Modbus 采集
│   ├── 距离 / 重量
│   ├── 在位 / 离位
│   └── 稳定与测量健康
├── H. 安全保护
│   ├── 离台保护
│   ├── 摔倒保护
│   ├── 传感器异常
│   └── BLE 断开停波
├── I. 配置与校准
├── J. OTA 升级
└── K. 日志与诊断
```

## 4. 用户、APP、后台、ESP32 的交互

### 4.1 连接与授权

```text
用户打开 SW APP
  -> APP 扫描并连接 ESP32
  -> ESP32 返回设备身份和能力
  -> APP 将设备 ID、订单号发送后台
  -> 后台核实订单并签发授权凭证
  -> APP 通过 BLE 将凭证发送 ESP32
  -> ESP32 验签、校验设备绑定并保存
  -> ESP32 返回“已生效”的实际状态
  -> APP 展示授权结果
```

必须区分：

```text
后台已签发
APP 已发送
ESP32 已验证并生效
```

### 4.2 律动使用

```text
用户点击开始
  -> APP 发送 WAVE:START
  -> 律动会话检查授权是否有效
  -> 激光模块提供用户在位 / 测量事实
  -> 安全保护检查是否存在故障
  -> SystemStateMachine 统一决定是否启动
  -> WaveModule 输出正弦波
  -> LaserModule 持续监测
  -> 状态变化通过 BLE 返回 APP
```

### 4.3 到期或撤销

```text
后台更新设备授权目标状态
  -> 用户下次连接 APP
  -> APP 读取后台状态
  -> APP 通过 BLE 同步新授权
  -> ESP32 验证并报告实际状态
  -> 律动会话拒绝新的启动请求
```

授权限制不能伪装成 `FAULT` 或安全故障；安全保护仍由固件安全链路独立负责。

## 5. 重新设计的模块及职责

### 5.1 蓝牙连接模块

建议内部拆为：

```text
BleConnectionManager
BleRxQueue
BleTxQueue
BleSessionTracker
BleDisconnectSafetyBridge
```

禁止蓝牙回调直接执行大量业务、验签或 NVS 写入；回调只接收数据并投递控制队列。

### 5.2 传输协议模块

建议拆为：

```text
FrameParser
CommandDecoder
CommandRouter
EventEncoder
LegacyProtocolAdapter
TransferSession
```

现有 `CAP?`、`SNAPSHOT`、`WAVE:*`、`EVT:*` 的字段和语义先冻结。授权凭证如果超过单帧容量，应使用独立传输会话、分片序号、确认和重传，不复用律动命令。

### 5.3 设备身份模块

建议拆为：

```text
FirmwareDeviceIdentityProvider
DeviceCapabilityProvider
DeviceVersionProvider
```

设备身份是设备事实，不等于用户账号、蓝牙 UUID 或授权凭证。

### 5.4 律动授权模块

建议新增：

```text
AuthorizationVerifier
AuthorizationStore
AuthorizationPolicy
CommercialAdmissionPolicy
AuthorizationStatusPublisher
```

授权模块负责“当前有没有商业使用资格”，不负责：

- 生成正弦波。
- 读取激光传感器。
- 判断摔倒或离台。
- 直接调用 `WaveModule::start()`。

### 5.5 律动会话模块

建议将当前 `SystemStateMachine` 明确为会话唯一 owner，并增加窄输入：

```text
StartContext
├── user_present
├── measurement_ready
├── safety_clear
├── ble_session_valid
└── commercial_start_allowed
```

会话模块综合这些事实后，才允许进入 `RUNNING`。

### 5.6 正弦波输出模块

目标职责：

```text
WaveParameterStore
WaveSynthesizer
WaveOutputController
I2sDmaAdapter
```

它只接收已经被会话批准的输出状态，不读取订单、授权或后台数据。

### 5.7 激光传感器模块

建议逐步拆为：

```text
LaserModbusDriver
LaserMeasurementService
PresenceDetector
StabilityDetector
MeasurementHealthStateMachine
LaserConfigStore
LaserStreamPublisher
```

`LaserModule` 可以暂时保留为兼容门面，内部逐步转发到上述子模块，避免一次性破坏现有行为。

### 5.8 安全保护模块

建议明确：

```text
SafetyEventDetector
SafetyPolicy
SafetyReasonMapper
SafetyActionCoordinator
```

安全模块可以提出“需要停止”的事实，但最终停波仍由 `SystemStateMachine` 执行。

### 5.9 配置、OTA、诊断模块

这些模块不参与正常业务判断：

- 配置模块只负责配置读写和校验。
- OTA 模块只负责升级生命周期。
- 诊断模块只负责记录和导出事实。

授权数据必须使用独立的 `AuthorizationStore`，不能复用激光配置存储。

## 6. 目标调用关系

```text
APP
 ↓ BLE
蓝牙连接模块
 ↓
传输协议模块
 ↓
命令路由
 ├── 设备身份服务
 ├── 律动授权服务
 ├── 律动会话服务
 ├── 配置 / 校准服务
 └── OTA 服务
        ↓
律动会话
 ├── 查询授权策略
 ├── 查询安全策略
 ├── 查询激光事实
 └── 批准或拒绝启动
        ↓
正弦波输出

激光传感器
  -> 测量事实
  -> 安全保护
  -> 律动会话
  -> 事件编码
  -> BLE
  -> APP
```

`main.cpp` 最终只保留对象组装和任务启动，不再承载大量业务分支。

## 7. 重构顺序

### 第 1 步：冻结旧行为

- 冻结旧 APP 依赖的 BLE 命令和事件。
- 记录连接、断开、开始、停止、离台、故障的现有行为。
- 不先改变 `WAVE:*`、`EVT:*` 的含义。

### 第 2 步：整理命令路由

- 保留 `HubHandler` 作为过渡适配器。
- 将命令分支逐个移动到业务服务。
- `main.cpp` 只负责组装。

### 第 3 步：整理协议和 BLE

- 拆出帧处理、命令解码、事件编码和旧协议适配。
- 保持旧协议测试夹具通过。

### 第 4 步：整理激光和会话

- 先抽测量健康、在位、稳定等纯策略。
- 再把 `LaserModule` 变成兼容门面。
- 保持 `SystemStateMachine` 作为最终启停 owner。

### 第 5 步：加入授权模块

先做技术闭环：

```text
后台测试签发
 -> APP BLE 传输
 -> ESP32 验签保存
 -> ESP32 回读确认
 -> APP 展示实际生效状态
```

支付、订单、催缴和管理后台放在技术闭环之后接入。

## 8. 不干扰原有功能的约束

1. 授权模块不得修改正弦波算法。
2. 授权模块不得修改激光采样算法。
3. 授权失败不得伪装成安全故障。
4. BLE 回调不得阻塞实时任务。
5. 授权写入不得复用激光配置存储。
6. 旧 APP 仍可使用旧协议，直到迁移完成。
7. 新授权功能应支持关闭或回滚。
8. 断连停波、离台保护、摔倒保护语义保持不变。

## 9. 验收矩阵

| 场景 | 必须证明 |
| --- | --- |
| 旧 APP 连接 | 蓝牙连接和旧协议仍可用 |
| 普通开始 | 设备身份、测量、安全和会话链路正常 |
| 授权成功 | ESP32 验签、保存、回读均成功 |
| 授权失败 | 只拒绝商业启动，不生成安全故障 |
| 训练中离台 | 安全链路立即执行原有停波流程 |
| BLE 断开 | 原有断连停波语义不变 |
| 激光异常 | 原有测量健康和安全事件不变 |
| NVS 异常 | 授权数据损坏有明确拒绝和恢复行为 |
| 旧协议 | `CAP?`、`SNAPSHOT`、`WAVE:*`、`EVT:*` 兼容测试通过 |

## 10. 待产品确认的事项

以下内容属于产品合同，不能由固件重构自行决定：

- 未授权设备首次启动时显示什么、是否允许演示模式。
- 分期到期后离线设备何时限制。
- 全款、分期结清后基础律动权限的最终表达。
- 旧设备是否需要迁移授权。
- 授权失效时正在运行的会话如何安全结束。
- 授权凭证的有效期、续期和撤销规则。

在这些事项确定前，本文件只作为技术结构设计，不作为商业规则最终合同。

## 11. 参考入口

- 当前固件事实：[`architecture.md`](./architecture.md)
- 当前任务和线程：[`architecture_runtime.md`](./architecture_runtime.md)
- BLE 安全重构冻结清单：[`system/esp32_ble_safe_refactor_freeze_checklist.md`](./system/esp32_ble_safe_refactor_freeze_checklist.md)
- 设备身份合同：[`system/esp32_firmware_device_identity_contract_proposal.md`](./system/esp32_firmware_device_identity_contract_proposal.md)
- 跨端功能域地图：SW 仓库 [`ESP32功能域架构与Owner补齐路线图.md`](../../SW/docs/system/ESP32功能域架构与Owner补齐路线图.md)
