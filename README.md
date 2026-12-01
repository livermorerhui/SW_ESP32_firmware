# SonicWave ESP32 Firmware
[![CI](https://github.com/livermorerhui/SW_ESP32_firmware/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/livermorerhui/SW_ESP32_firmware/actions/workflows/ci.yml)
[![Lint](https://github.com/livermorerhui/SW_ESP32_firmware/actions/workflows/lint.yml/badge.svg?branch=main)](https://github.com/livermorerhui/SW_ESP32_firmware/actions/workflows/lint.yml)

SonicWave 是一个基于 ESP32-S3 的理疗振动控制固件项目。系统通过 BLE 与 Android App 通信，结合 I2S 音频输出链路和激光测重链路，实现可控振动输出与安全联锁停机。

ESP32 在系统中的角色：
- BLE 通信网关：接收 App 指令并返回 ACK/NACK 与事件。
- 实时控制核心：驱动 Wave 输出（I2S）与 Laser 监测（UART/Modbus）。
- 安全治理中心：通过 `SystemStateMachine` 决定系统是否允许振动输出。

> [!WARNING]
> **Safety First**
> 所有振动输出必须经过 `SystemStateMachine`。App 不得绕过状态机直接启停振动。

## Quick Start

接手型号设置、开始就绪、Demo 或工厂交付前，先读 [当前维护与证据入口](docs/system/esp32_demo_release_maintenance.md)。成功经验、失败修正与待验范围均从该入口查阅，历史通过不自动覆盖新的镜像。

正式产品入口是 `esp32s3_unified`（默认环境）。VSCode 选择 `Default` 或
`esp32s3_unified` 后点击 Upload，与以下命令使用同一套构建。
产品版本读取 [`firmware_release.json`](firmware_release.json)，构建号由本次源码和构建配置自动生成。
工厂包必须复制这次构建的镜像，不再另选维护环境重编译。
操作、导出校验与验收边界见 [产品构建与交付说明](docs/system/product_build_and_factory_export.md)。

### 1) Build
```bash
# 如果 pio 已在 PATH
pio run

# 常见本机路径
~/.platformio/penv/bin/pio run
```

### 2) Upload
```bash
pio run -t upload --upload-port <PORT>
```

Upload 编译当前工作区。修改代码后，它是新的待验候选；构建成功不等于真机通过。
默认生成的 `.pio/build/esp32s3_unified/product_build.json` 记录该次构建的版本、
源码摘要和四个镜像哈希。正式工厂导出会复核当前代码与这些镜像一致。

### 3) Monitor
```bash
pio device monitor -b 115200 --port <PORT>
```

## Android Demo (`tools/android_demo`)

### Open In Android Studio
1. Open Android Studio.
2. Choose `Open` and select `tools/android_demo`.
3. Set Gradle JDK to `17` in project settings.

### Build / Run
```bash
cd tools/android_demo
./gradlew :app-demo:assembleDebug
```

Install/run `app-demo` from Android Studio on a BLE-capable Android device.

### One-Click Validation Flow
Use the demo app controls in this order:
- `CAP?`
- `WAVE:SET f=<freq>,i=<intensity>`
- `WAVE:START`
- `WAVE:STOP`
- `SCALE:ZERO`
- `(Optional) observe EVT:STREAM / CSV`

Disconnect note:
- BLE disconnect may not always deliver a final `EVT` to app.
- In the current APP-driven delivery path, firmware default policy is:
  - disconnect stops wave output
  - reconnect does not auto-resume the previous session
  - app/device should resync from the latest stopped snapshot before a new start

## 关键特性

- BLE 控制协议：文本指令 + ACK/NACK + 事件上报
- I2S Wave Engine：DDS 正弦生成、DMA 输出
- Laser 监测链路：UART/Modbus 采样、稳定体重判定、离位检测
- Safety Interlock：离位/断连/传感器异常/疑似摔倒触发停机

## 文档导航

每份文档标题下第一行是统一格式的状态行：`> 状态：<类别>｜<说明>｜核对：<核对情况>`。

| 类别 | 含义 | 下游能否依赖 |
|---|---|---|
| 正式合同 | 跨端协议或行为合同，改动必须说明兼容影响并同步相关仓 | 可以 |
| 当前参考 | 描述当前实现的说明、指南、入口或模板；与源码冲突时以源码为准 | 作参考，关键结论对照源码 |
| 蓝图 | 目标设计、施工计划或提案；说明中写明施工与验收进度 | 不可当作已实现行为 |
| 记录 | 某次审计、观测、讨论或阶段进度的带日期快照，之后不再更新 | 只代表当时那一轮 |
| 历史 | 已被取代，保留演进背景 | 不可 |
| 待复核 | 可能早于当前重构，尚未确认 | 引用前先对照源码 |

“核对”说明这份文档是否、何时对照过源码。“未逐条对照源码”表示状态类别只按文档自述判断，内容本身未经核实。新增文档必须写这一行；改变类别时同步更新说明和核对。

### 当前入口
- 本轮文档整理、架构评估与测试进度表：[docs/progress_firmware_docs_architecture.md](docs/progress_firmware_docs_architecture.md)
- 维护与证据总入口：[docs/system/esp32_demo_release_maintenance.md](docs/system/esp32_demo_release_maintenance.md)
- 产品构建与工厂导出：[docs/system/product_build_and_factory_export.md](docs/system/product_build_and_factory_export.md)
- 开发指南：[docs/firmware_developer_guide.md](docs/firmware_developer_guide.md)
- **固件架构（功能分区、各模块设计、并发模型、调整建议，含 Demo APP 对应关系）：[docs/firmware_architecture.md](docs/firmware_architecture.md)**；按功能区查专题文档见其第 11 节
- 任务与线程细节：[docs/architecture_runtime.md](docs/architecture_runtime.md)、重构蓝图：[docs/firmware_refactor_blueprint.md](docs/firmware_refactor_blueprint.md)
- BLE 通讯语义（正式 SW APP）：[docs/system/esp32_app_communication_semantics.md](docs/system/esp32_app_communication_semantics.md)
- BLE 重构冻结清单：[docs/system/esp32_ble_safe_refactor_freeze_checklist.md](docs/system/esp32_ble_safe_refactor_freeze_checklist.md)
- Demo APP 协议：[docs/demo_app_protocol.md](docs/demo_app_protocol.md)、BLE 初始化：[docs/ble-init-contract.md](docs/ble-init-contract.md)
- 实时流订阅：[docs/system/esp32_realtime_stream_subscription_contract.md](docs/system/esp32_realtime_stream_subscription_contract.md)
- 开始就绪合同：[docs/start-readiness-contract.md](docs/start-readiness-contract.md)
- 硬件与引脚：[docs/hardware.md](docs/hardware.md)、[docs/system/esp32s3_pin_profiles.md](docs/system/esp32s3_pin_profiles.md)
- BLE OTA 合同：[docs/system/esp32_ble_firmware_ota_contract.md](docs/system/esp32_ble_firmware_ota_contract.md)
- 日志策略：[docs/system/firmware_log_policy.md](docs/system/firmware_log_policy.md)
- 架构图索引：[docs/architecture/diagrams.md](docs/architecture/diagrams.md)

### 历史参考（不作为现行合同）
- 旧版 BLE 协议与 GATT 说明：[docs/protocol.md](docs/protocol.md)
- 早期架构与总览：[docs/architecture.md](docs/architecture.md)、[docs/system_overview.md](docs/system_overview.md)
- 阶段进度与路线图：[docs/project_status.md](docs/project_status.md)、[docs/roadmap_v1.md](docs/roadmap_v1.md)
- 安全设计：[docs/safety_design.md](docs/safety_design.md)
- 开发工作流：[docs/development_workflow.md](docs/development_workflow.md)

## 项目结构（简要）

- `src/`：固件源码，按 10 个功能区组织，见 [固件架构](docs/firmware_architecture.md)
- `tools/android_demo`：Demo APP（设置参数、采集数据、控制律动输出）
- `docs/`：项目文档
- `reports/`：审计与文档生成报告
- `platformio.ini`：PlatformIO 构建入口

## DevOps / CI

- [公司固件发布交接](docs/system/product_build_and_factory_export.md#公司固件发布交接)
- [GitHub CI、夜间构建与测试](docs/devops.md)
- 自动化测试工具说明：[`docs/testing_automation.md`](docs/testing_automation.md)

## Roadmap

- SonicWave Firmware v1.0 路线图：[`docs/roadmap_v1.md`](docs/roadmap_v1.md)
- ESP32 BLE OTA 正式规划：[`docs/system/esp32_ble_ota_development_plan.md`](docs/system/esp32_ble_ota_development_plan.md)
