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

接手型号设置、开始就绪、Demo 或工厂交付前，先读 [当前维护与证据入口](docs/05_release_ota/esp32_demo_release_maintenance.md)。成功经验、失败修正与待验范围均从该入口查阅，历史通过不自动覆盖新的镜像。

正式产品入口是 `esp32s3_unified`（默认环境）。VSCode 选择 `Default` 或
`esp32s3_unified` 后点击 Upload，与以下命令使用同一套构建。
产品版本读取 [`firmware_release.json`](firmware_release.json)，构建号由本次源码和构建配置自动生成。
工厂包必须复制这次构建的镜像，不再另选维护环境重编译。
操作、导出校验与验收边界见 [产品构建与交付说明](docs/05_release_ota/product_build_and_factory_export.md)。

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

> 三个文档入口各管一件事：[README](README.md) 管目录导航和常用入口；[固件架构第 11 节](docs/firmware_architecture.md) 管每个功能区有哪些文档；[维护与证据入口](docs/05_release_ota/esp32_demo_release_maintenance.md) 管交付、验收与证据。

### 目录结构

`docs/` 先按功能区分目录，再在目录内用状态行区分合同、参考和蓝图；历史与记录统一放在 `docs/archive/<功能区>/`，不参与日常查阅。

```text
docs/
├── firmware_architecture.md     固件架构总入口（功能区、模块设计、并发模型、调整建议）
├── progress_firmware_docs_architecture.md   主线 / 支线任务进度表
├── 00_overview/       总览：运行架构、开发指南、重构蓝图
├── 01_ble_protocol/   ①② BLE 通信与协议：通讯语义、冻结清单、实时流订阅合同
├── 02_safety_state/   ④ 安全与状态：开始就绪合同、安全行为、运动安全设计
├── 03_wave_output/    ⑤ 律动输出：输出幅值、连接提示音
├── 04_measurement/    ⑥⑦⑧ 测量、判定、校准：激光语义、传感器配置、IIC 施工
├── 05_release_ota/    ⑨ 发布与 OTA：维护入口、产品构建、OTA 合同
├── 06_demo_app/       Demo APP：协议、型号兼容、校准指南、工程控制台
├── 07_hardware/       硬件与引脚
├── 08_dev_test/       ⑩ 日志与开发测试：CI、测试计划、日志策略、模拟固件
├── architecture/      架构图（SVG）
├── protocol/          协议样本数据（golden frames / vectors）
└── archive/           历史与记录，按功能区分子目录
```

### 常用入口

| 想做什么 | 先读 |
|---|---|
| 了解固件整体架构 | [固件架构](docs/firmware_architecture.md) |
| 看本轮工作进度 | [主线 / 支线进度表](docs/progress_firmware_docs_architecture.md) |
| 维护型号设置、开始就绪、工厂交付 | [维护与证据入口](docs/05_release_ota/esp32_demo_release_maintenance.md) |
| 构建、上传、工厂导出 | [产品构建与工厂导出](docs/05_release_ota/product_build_and_factory_export.md) |
| 改 BLE 命令、回包或事件 | [BLE 重构冻结清单](docs/01_ble_protocol/esp32_ble_safe_refactor_freeze_checklist.md)、[通讯语义](docs/01_ble_protocol/esp32_app_communication_semantics.md)、[Demo APP 协议](docs/06_demo_app/demo_app_protocol.md) |
| 改开始条件或保护逻辑 | [开始就绪合同](docs/02_safety_state/start-readiness-contract.md)、[固件安全行为](docs/02_safety_state/firmware_safety_behavior.md) |
| 改引脚或接线 | [硬件说明](docs/07_hardware/hardware.md)、[引脚 profile](docs/07_hardware/esp32s3_pin_profiles.md) |
| 开发入门、任务与线程细节 | [开发指南](docs/00_overview/firmware_developer_guide.md)、[固件架构第 5–8 节](docs/firmware_architecture.md) |

每个功能区的完整文档清单见[固件架构第 11 节](docs/firmware_architecture.md)；历史文档在 `docs/archive/` 对应子目录中。

## 项目结构（简要）

- `src/`：固件源码，按 10 个功能区组织，见 [固件架构](docs/firmware_architecture.md)
- `tools/android_demo`：Demo APP（设置参数、采集数据、控制律动输出）
- `docs/`：项目文档
- `reports/`：审计与文档生成报告
- `platformio.ini`：PlatformIO 构建入口

## DevOps / CI

- [公司固件发布交接](docs/05_release_ota/product_build_and_factory_export.md#公司固件发布交接)
- [GitHub CI、夜间构建与测试](docs/08_dev_test/devops.md)
- BLE 自动化运行器与主机单元测试清单：[`docs/08_dev_test/devops.md`](docs/08_dev_test/devops.md) 第 9、10 节

## Roadmap

- SonicWave Firmware v1.0 路线图：[`docs/archive/00_overview/roadmap_v1.md`](docs/archive/00_overview/roadmap_v1.md)
- ESP32 BLE OTA 正式规划：[`docs/05_release_ota/esp32_ble_ota_development_plan.md`](docs/05_release_ota/esp32_ble_ota_development_plan.md)
