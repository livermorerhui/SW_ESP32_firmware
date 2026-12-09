# 固件仓主线任务与支线任务进度表

> 状态：当前参考｜本轮主线（固件架构梳理、文档整理、架构评估、测试）与支线任务的进度和优先级｜核对：2026-12-01 按本地分支与 main@f79dd05 核对

## 使用规则

- **主线任务**围绕本轮对话的主题，只包含用户提出的目标及其必要步骤。按顺序推进，每完成一步更新状态和证据（提交号）。
- **支线任务**是推进主线时发现、需要优化或修复，但不属于主线的事项。只记录、评估优先级、给出建议，**不自行处理**。
- 支线任务由用户判断处理方式：`一并处理`（并入当前主线步骤）、`优先处理`（暂停主线先做）、`后续处理`（主线完成后再议）。用户决定后填入“用户决定”列；被采纳为一并或优先处理的支线，届时移入主线。
- 状态只用：`已完成`、`进行中`、`下一步`、`未开始`、`暂停`。

## 主线任务

**主题**：梳理 ESP32 固件架构，按功能分区和模块组织，并在文档中体现；说明 Demo APP 的作用（设置参数、采集数据、控制律动输出）；评估文档和架构是否合理；整理完成后再做测试。

| # | 阶段 | 任务 | 状态 | 证据 |
|---|---|---|---|---|
| M1 | 文档整理 | 审计文档与固件代码、Demo APP 是否一致 | 已完成 | 本对话审计结论 |
| M2 | 文档整理 | 固件架构总入口：10 个功能区、模块清单、启动顺序、主链路 | 已完成 | `docs/firmware_architecture.md`，main `dfa4379` |
| M3 | 文档整理 | Demo APP 三类功能与固件功能区的对应 | 已完成 | `firmware_architecture.md` 第 9 节，main `dfa4379` |
| M4 | 文档整理 | 修正 4 处与代码不符的描述 | 已完成 | main `56dd5be` |
| M5 | 文档整理 | 统一全部文档状态行（6 类） | 已完成 | main `4beda74` |
| M6 | 文档整理 | 各模块设计与并发模型 | 已完成 | `firmware_architecture.md` 第 5、6 节，main `641b5af` |
| M7 | 架构评估 | 架构评价与 7 项调整建议 | 已完成 | `firmware_architecture.md` 第 10 节，main `641b5af` |
| M8 | 文档整理 | `docs/system/` 按功能区分子目录，README 导航按功能区重排；同步修正 SW 仓引用 | 已完成 | 固件 `7e03d50`（随 `docs/firmware-docs-zone-layout` 合入 main）；SW main `d5d234b90`（50 个文件） |
| M9 | 文档整理 | 合并同主题重复文档（架构 5 份、运动安全 6 份等），保留历史版本入口 | 已完成 | 固件 `61d20d1`（随 `docs/m9-merge-duplicates` 合入 main）；SW 仓无引用这 5 个归档路径，无需修改 |
| M10 | 测试 | 状态机单线程单元测试 | 已完成 | `tools/run_state_machine_unit_tests.py`，main `9d212a9`；23 场景 / 147 检查，5 个注入缺陷均被测出 |
| M11 | 测试 | 状态机并发场景测试，验证 `BleCtrl` 与 `LaserTask` 交错调用的风险（第 10 节第 1 项） | 已完成 | `tools/run_state_machine_concurrency_tests.py`（`9efce12`，随 `test/state-machine-concurrency` 合入 main）；结论：数据竞争 9 处，交错 135 种中 20 种结果不同于任何先后顺序（见固件架构 §6.4） |

主线完成标准：M8、M9 完成后，文档可按功能区查找且无重复入口；M11 完成后，并发风险有测试结论（存在或不存在），据此决定是否把 S5 提为优先处理。

## 第二轮主线：完整重构收尾

**用户已定目标（2026-12-09）**：本轮达到[重构蓝图](00_overview/firmware_refactor_blueprint.md)第 10 节“完整重构完成标准”。AI 自动施工到可统一测试，用户最后统一做真机测试。

**范围**：不改 BLE 外部合同（命令字、回包、`EVT:*`、`SNAPSHOT` 字段与含义），按 [BLE 重构冻结清单](01_ble_protocol/esp32_ble_safe_refactor_freeze_checklist.md) 只做内部改动。不含：1.1.5 发布（S1/S2）、授权开发（蓝图阶段 10）、授权分支（S7）、`src/` 目录调整（S5f）。

**分支**：`refactor/complete-refactor-round2`，工作树 `/Users/sonicwave/dev/SW_ESP32_firmware_worktrees/complete-refactor-round2`，基于 main `3174668`。按蓝图第 11 节，真机统一测试通过前不合入 main。

**基线**：`esp32s3_unified` 构建通过，RAM 49780 B（15.2%），Flash 1038169 B（15.8%）；5 套主机单测通过；并发检测报数据竞争（M11 结论）。

| # | 任务 | 对应完成标准 / 支线 | 验收方法 | 状态 |
|---|---|---|---|---|
| R1 | 全部主机单测接入 CI | 标准 8；S3 | CI 新增 host-tests 任务；本地逐个运行通过 | 已完成 `6dfb6a9`（GitHub 上未实跑） |
| R2 | 状态机并发保护：公开方法统一持有递归互斥锁；锁顺序 `profileTransitionMutex → 状态机锁`，状态机持锁期间不得取激光配置锁 | 标准 6；S5a | `run_state_machine_concurrency_tests.py` 两部分均无问题；单线程单测仍 147/147 | 已完成 `38e165a`；待真机验证 |
| R3 | 死代码与命名：删 `ProtocolCodec`（核实无引用后）、`WaveModule::setWave`、`onFallSuspected`、`FALL_DW_DT_SUSPECT_TH`；`GlobalConfig.h` 拆出安全策略文件；距离安全带/危险带常量移入配置 | 标准 1–3；S5d、S5e（不含与 1.1.5 冲突的文件） | 构建通过；`git grep` 无残留引用；数值逐项对照不变 | 部分完成 `9c550ac`：距离安全带常量在 `LaserModule.cpp`，与 1.1.5 冲突，移入 R7 |
| R4 | 补主机测试：`CommandDecoder` 全命令 golden、`RhythmStateJudge` | 标准 8；S6 | 新测试接入 CI | 已完成 `4c548cf`（77 + 70 项） |
| R5 | 超长函数拆分：`WaveModule::audioTask`、`BleTransport::controlTaskLoop` | 可维护性 | 构建通过；独立逐路径比对；行为由真机统一测试确认 | 部分完成 `9072aee`：`audioTask` 已拆，独立审查无行为差异；`controlTaskLoop` 与 1.1.5 冲突，移入 R7 |
| R6 | 项目源码开启 `-Wall -Wextra` 并清零告警 | 代码质量 | 构建无项目源码告警 | 已完成 `3285fde`（原本即零告警，改为 `-Werror` 防回退） |
| R7 | `LaserModule` 拆分（去掉引用别名成员、拆 `taskLoop`）、开始就绪收敛单一出口、命令解析改为按字段匹配、`LegacyCommandAdapter` 更名、`HubAckBuilder.h` 归位 | 标准 5；S5b、S5c、S5e | 见下方“待用户决定” | **暂停：与 1.1.5 冲突** |
| R8 | 文档更新、产品构建、真机测试矩阵与日志采集脚本 | 标准 7、8 | 交付测试清单；用户统一真机测试后复核日志 | 进行中：文档与测试清单已完成，待真机统一测试 |

**R7 并入项**：`BleTransport::controlTaskLoop` 拆分、`LaserModule.cpp` 内距离安全带/危险带常量移入配置、`LaserModule` 对外事实改为一致快照（锁之外的剩余并发缺口，见固件架构 §6.2）。

**待用户决定**：未合并的 1.1.5 分支改动了 `LaserModule.cpp`（约 990 行）、`CommandDecoder.cpp`、`HubAckBuilder.h` 等，与 R7 大面积重叠。R7 需要先定顺序：先把 1.1.5 合入本分支再重构（统一测试一起覆盖 1.1.5），或先重构、之后手工移植 1.1.5。R1–R6 与 1.1.5 不冲突，先行施工。

## 第二轮真机统一测试清单（R8）

**进入真机验证阶段。** 本轮改动不改 BLE 合同，测试重点是：加锁后的启停与保护、拆分后的波形输出、以及 10 月重构一直欠着的第 9 阶段回归。

**前置条件**

| 项 | 是否需要 |
|---|---|
| 重新烧录 ESP32 | **需要**：在工作树 `/Users/sonicwave/dev/SW_ESP32_firmware_worktrees/complete-refactor-round2` 执行 `pio run -e esp32s3_unified -t upload` |
| 重装 APP | 不需要（Demo APP 与 SW APP 用现有版本；BLE 命令与回包未变） |
| 重启手机 | 不需要 |
| 重启 ESP32 | 烧录后自动重启，不需要额外操作 |
| 清 APP 数据 / 重新登录 / 切网络 / 连服务器 | 不需要；本轮不采服务器日志 |
| 设备 | Plus（J100 485 激光正常）一台；有 Base 再加测第 1、2、6 组 |

**采集（AI 准备，用户只需在每组开始时告诉 AI 或自己执行 mark）**：使用 SW 仓现成脚本，不自写采集器。

```bash
cd /Users/sonicwave/dev/SW-Co-development && scripts/device_test_capture.sh devices
```

```bash
cd /Users/sonicwave/dev/SW-Co-development && scripts/device_test_capture.sh start --profile esp32_plus_normal --app-package com.sonicwave.demo --esp32-mode platformio --scenario refactor_round2
```

每组开始前：

```bash
cd /Users/sonicwave/dev/SW-Co-development && scripts/device_test_capture.sh mark --note "组1 开始"
```

全部结束：

```bash
cd /Users/sonicwave/dev/SW-Co-development && scripts/device_test_capture.sh stop --result observe --summary "第二轮重构统一测试"
```

测 SW APP 时把 `--app-package` 去掉（默认即 SW APP 包名）。

**测试组（用户操作并凭体感判断；AI 之后复核串口与 APP 日志）**

| 组 | 操作 | 预期 | 覆盖 |
|---|---|---|---|
| 1 | 上电，Demo APP 连接；断开；再连接，重复 3 次 | 每次连接/断开都有提示音；名称为 `SonicWave_Plus` | 提示音拆分、连接生命周期 |
| 2 | 站上平台，站稳后点开始；律动 30 秒内调频率和强度；点停止 | 站稳后才能开始；渐强起振、调参平滑；停止时渐弱无爆音 | 波形任务拆分、开始门禁 |
| 3 | **刚站稳的一瞬间**连续点开始（重复 5 次） | 要么被拒绝，要么开始后持续输出；不出现“APP 显示已开始但设备没有律动” | 并发问题 A（R2 修复点） |
| 4 | 律动中下平台 | 停波（可恢复暂停）；重新站稳后可再开始 | 离台保护 |
| 5 | 律动中下平台的同时关闭 APP 蓝牙（或拉开距离断连） | 停波；重连后 APP 显示的暂停原因合理，可恢复开始 | 并发问题 B（R2 修复点） |
| 6 | 律动中关闭/打开离台保护、摔倒保护开关；断连后重连 | 开关回包正常；断连即停波 | 保护命令、断连语义 |
| 7 | Demo APP 型号页读配置、记录空载距离；体重校准页清零、采点；采样页开关运动采样 | 各命令回包与改动前一致 | 命令解析、配置链路 |
| 8 | 律动中模拟大幅动作（单脚、下蹲）不下平台 | 与改动前固件体感一致；不应频繁误停 | 律动判定未变 |
| 9 | （本轮不测）OTA 由 SW APP 发起，需要后端提供本次构建的固件包 | — | 蓝图第 9 阶段 OTA 回归仍待单独安排；本轮未改 OTA 代码 |

**AI 复核要点**：串口有 `[FSM]` 状态转换、开始放行/拒绝、`[CUE]`、`[WAVE]` 渐变与 `[WAVE_OUTPUT_STOP_COMPLETE]`；组 3、5 无“RUNNING 但无输出”；无看门狗或 panic 重启（`[BOOT_DIAG] reset_reason`）；BLE 控制任务的栈余量日志无异常下降。产品镜像默认只打印人话日志，若证据不足再改用详细日志构建复测。

## 支线任务

优先级定义：

- **P0 立即**：影响安全或数据正确性，或阻塞主线。建议优先处理。
- **P1 高**：主线收尾前处理更稳妥，或成本低、收益明确。建议一并处理。
- **P2 中**：有价值，但不影响主线。建议主线完成后处理。
- **P3 低**：清理类，随时可做或可不做。

| # | 支线任务 | 现状 | 优先级 | 建议 | 理由 | 用户决定 |
|---|---|---|---|---|---|---|
| S1 | 固件 1.1.5（Base 迁移、蓝牙型号修复）发布 | 集成分支 `integrate/1.1.5-model-repair` 已构建、单测通过；暂停，待真机验收 | P1 | 后续处理（单独一轮） | 是产品发布，需真机验收和跨仓发布流程，不宜混入文档主线；但它决定 S5f 目录调整能否开始 | |
| S2 | 1.1.5 镜像 SHA（`06a4a5d6…`）与分支记录（`65bf87c0…`）不同，构建号相同 | 原因未查 | P1 | 随 S1 一起处理 | 发布验收要绑定实际镜像，原因不清会影响“同源构建”的可信度 | |
| S3 | 主机单元测试接入 CI | CI 只跑固件构建和 BLE 运行器自检 | P1 | 一并处理 | 成本低；保证 M10 及已有单测在每次提交都运行，防止回退 | |
| S4 | Demo 校准页死代码清理分支 `fix/demo-calibration-dead-paths` | 未合并；与 main 无冲突，与 1.1.5 在 `DemoViewModel.kt` 冲突 | P2 | 后续处理，与 S1 一起定合并顺序 | 只影响 Demo APP；先后顺序决定谁来解决冲突 | |
| S5a | 状态机并发保护（输入串行化或加锁） | 未施工；M11 已测出“开始被悄悄撤销”“暂停原因被覆盖”两类问题 | **P0（建议上调）** | 优先处理 | 影响对外状态正确性：APP 收到开始 ACK 后设备实际停波、或状态 RUNNING 但无输出；未测到物理安全方向失效；`run_state_machine_concurrency_tests.py` 可直接验证修复 | |
| S5b | 拆分 `LaserModule`（测量 / 判定 / 配置运行时） | 未施工 | P2 | 后续处理 | 降低维护风险，但改动大，需完整回归 | |
| S5c | 开始就绪写入收敛为单一出口 | 未施工 | P2 | 后续处理，可与 S5b 一起 | 13 处写入，漏复位会误判就绪 | |
| S5d | `GlobalConfig.h` 按功能区拆分，安全策略单独成文件；`LaserModule.cpp` 中写死的距离模式安全带 / 危险带（CYD 0.10/0.30、J100 0.01/0.03）移入配置（M9 核对发现） | 未施工 | P3 | 后续处理 | 可读性和审查便利 | |
| S5e | 命名与死代码：`LegacyCommandAdapter` 更名、删除 `ProtocolCodec` 与 `WaveModule::setEnable/setWave`、`HubAckBuilder.h` 归位；删除无用的 `FALL_DW_DT_SUSPECT_TH` 与 `SystemStateMachine::onFallSuspected()`（M9 核对发现） | 未施工 | P3 | 后续处理 | 降低误读；需同步主机测试里的引用 | |
| S5f | `src/` 按功能区调整目录 | 未施工 | P2 | 后续处理，S1 定案后 | 与 1.1.5、授权分支大量冲突 | |
| S6 | `LaserModule`、`BleTransport`、`WaveModule`、`RhythmStateJudge`（摔倒判定）主机测试 | 未施工 | P2 | 后续处理，S5b 前补齐 | 拆分重构前需要安全网 | |
| S7 | 授权版固件分支 `codex/authorization-mvp-main-sync`、`codex/authorization-mvp-implementation` | 按 AGENTS 规则冻结 | P3 | 保持冻结 | 属于另一条产品线 | |
| S8 | 清理已并入 main 的分支与工作树：`docs/ble-contract-gap-fill`（工作树 `.claude/worktrees/beautiful-sammet-2494c1`）、`claude/beautiful-sammet-2494c1` | 已确认均已并入 main | P3 | 随时可做 | 零风险清理 | |
| S9 | `tools/test_bootchain_baseline_build_flags.py` 本机缺 SCons 无法运行 | main 上同样存在 | P3 | 后续处理 | 只影响本机能否跑这一项测试 | |
| S10 | `.gitignore` 中两条已删 CYD 草稿条目 | 未处理 | P3 | 随时可做 | 文件已移入废纸篓，条目已无作用 | |
| S11 | 本地 `stash@{0}`（`pre-unified-rebase-20260920`） | 用途未核对 | P3 | 后续处理 | 需先看内容再决定保留或删除 | |
| S12 | 两仓历史报告 `reports/` 仍写旧文档路径（固件 12 个文件、SW 19 个文件 26 处） | 按“历史记录保持原文”未改 | P3 | 后续处理 | 只影响翻看旧报告时点路径；如需可加一份旧→新路径对照 | |
| S13 | 未合并分支仍改动旧路径文档：1.1.5 集成分支、`fix/demo-calibration-dead-paths`、授权分支；SW 其他并行工作树可能新增旧路径引用 | git 合并能识别大部分改名；新引用需在合并时复查 | P2 | 随 S1、S4 合并时一起处理 | 迁移后旧路径引用会失效 | |

## 变更记录

- 2026-12-01：建立本表。
- 2026-12-01：M10（原 T1）合并进 main（`9d212a9`）。
- 2026-12-01：改为主线 / 支线结构；支线加优先级与建议；原 F1–F11 重编为 S1–S11，架构调整拆为 S5a–S5f。
- 2026-12-01：M8 开始：90 份文档按功能区迁移，链接改写并校验。
- 2026-12-01：M8 完成，两仓合并推送。
- 2026-12-01：M9 开始：架构、摔倒、开始就绪、测试四组去重，5 份归档、1 份拆分；S5d、S5e、S6 补充核对发现。
- 2026-12-01：M9 完成，合并推送。
- 2026-12-01：M11 完成测试与结论（待合并）；S5a 建议由 P1 上调为 P0。
- 2026-12-01：M11 合并推送，主线 M1–M11 全部完成。
