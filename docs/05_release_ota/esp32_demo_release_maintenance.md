# ESP32 / Demo APP 当前维护与证据入口

> 状态：当前参考｜ESP32 与 Demo APP 维护与证据总入口｜核对：文档自述，未逐条对照源码

文档类型：维护索引 / 产品合同导航。
Owner：ESP32 与 Demo APP 维护者。
更新日期：2026-11-18。
真相源：用户最终规则、当前 main、设备正式状态和配置持久化。
证据源：下列源码/合同、SW 仓对应日志与发布凭据。

> 三个文档入口各管一件事：[README](../../README.md) 管目录导航和常用入口；[固件架构第 11 节](../firmware_architecture.md) 管每个功能区有哪些文档；[维护与证据入口](esp32_demo_release_maintenance.md) 管交付、验收与证据。本页只负责交付与证据，不做全量文档导航。

先看[跨仓维护总表](../../../SW/docs/system/firmware-release/esp32-demo-maintenance-entry.md)，再按任务进入本仓文件。总表负责当前剩余项；历史阶段报告不再担任当前状态入口。

| 任务 | 本仓入口 |
|---|---|
| 了解重构与模块职责 | [重构蓝图](../00_overview/firmware_refactor_blueprint.md)、[固件架构](../firmware_architecture.md)（功能分区、模块设计、并发模型、状态转换） |
| Demo 连接新旧设备、修改 Base/Plus、设置 Plus 参数 | [型号兼容施工蓝图与验收](../06_demo_app/demo_model_compatibility.md) |
| 型号与开始就绪 | [自主判断施工蓝图](../02_safety_state/esp32_demo_start_ready_independent_judgment施工蓝图.md)、[开始就绪合同](../02_safety_state/start-readiness-contract.md) |
| Demo 操作和实现 | [Demo README](../../tools/android_demo/README.md)、[工程控制台说明](../06_demo_app/demo_app_engineering_console.md) |
| Base / Plus 持久化与旧镜像升级 | [1.1.5 产品配置和迁移](../../src/modules/laser/ProductConfigStore.cpp)、[旧槽格式](../../src/modules/laser/DeviceConfigStore.cpp)、[运行态](../../src/modules/laser/LaserModule.cpp) |
| 默认 Upload / 1.1.3 / 工厂与 OTA 同源 | [产品构建说明](product_build_and_factory_export.md)、[SW 发布合同](../../../SW/docs/system/firmware-release/esp32-unified-upload-factory-contract.md) |
| 日志是否真的通过 | [专项采集说明](../../../SW/docs/system/Demo%20APP%E4%B8%8EESP32%E5%BC%80%E5%A7%8B%E5%B0%B1%E7%BB%AA%E9%AA%8C%E6%94%B6%E9%87%87%E9%9B%86%E8%AF%B4%E6%98%8E.md) |
| 整段成功、失败与 AI 候选 | [整段复盘](../../../SW/reports/2026-10-25-esp32-demo-factory-dialogue-retrospective.md)、[AI 资料卡](../../../SW/docs/system/native-translation-toolkit/model-assets/retrospectives/esp32-demo-factory-20261025.md) |

## 本轮稳定边界

- ESP32 是 `start_ready` 的唯一裁决源。Demo 的故障弹窗只通知，不授权；旧命令兼容解析/ACK 不等于旧授权仍控制 ready，也不能据此声称所有旧字段/setter已经删除。
- 型号页面选择不写设备；匹配回读后才切换正式型号及卡片。11 月 18 日的兼容修复与六个版本的验证进度见[专项蓝图](../06_demo_app/demo_model_compatibility.md)。总表 R1/R3 记录 10 月基线。
- 两保护都关可绕过站稳；任一开走保护链。CYD 的保护策略准入仍有边界，见总表 R2，不能借 APP 放行解决。
- 10 月复盘的正式候选是 `SW-ESP32-1.1.3 / u113-77d0f0df57ec`；应用 SHA 以发布凭据为准。用户之前的 Base、波形、旧 1.1.2 OTA 反馈和 1.0.0 测试日志不自动覆盖该候选。
- 日志业务观测通过与完整性通过分开。后两轮采集为业务 PASS、总体 PARTIAL，不能称完整日志验收。
- 当前 main 不包含商业分期授权技术原型；历史归档分支保留并不等于污染主线。此结论和激光降级授权是两个不同主题。

后续按专项蓝图核对型号验收，其余历史项仍按总表跟进。
