# 固件仓文档整理、架构评估与测试进度表

> 状态：当前参考｜本轮“整理文档 → 评估架构 → 补测试”的进度表与后续工作清单｜核对：2026-12-01 按本地分支与 main@641b5af 核对

## 使用规则

- **主目标**只包含用户在本轮明确提出的事项。每完成一步，更新状态和证据（提交号或分支）。
- 过程中发现、但不属于主目标的问题，一律记入“后续工作”，**不在本轮顺手处理**。用户认为需要马上处理时会单独提出，届时再移入主目标。
- 状态只用：`已完成`、`待合并`（已提交到分支，未进 main）、`进行中`、`未开始`、`待用户决定`。

## 主目标

用户原始需求：梳理 ESP32 固件架构，按功能分区分模块，并在文档中体现；说明 Demo APP 的作用（设置参数、采集数据、控制律动输出）；评估文档和架构是否合理；整理完成后再做测试。

| # | 事项 | 状态 | 证据 |
|---|---|---|---|
| A1 | 审计文档与固件代码、Demo APP 是否一致 | 已完成 | 本对话审计结论 |
| A2 | 新增固件架构总入口：10 个功能区、模块清单、启动顺序、主链路 | 已完成 | `docs/firmware_architecture.md`，main `dfa4379` |
| A3 | 写明 Demo APP 的三类功能与固件功能区的对应 | 已完成 | `firmware_architecture.md` 第 9 节，main `dfa4379` |
| A4 | 修正 4 处与代码不符的描述（Demo 协议、开发指南、运行架构） | 已完成 | main `56dd5be` |
| A5 | 统一全部文档状态行（6 类） | 已完成 | main `4beda74` |
| A6 | 补“各模块设计”和“并发模型” | 已完成 | `firmware_architecture.md` 第 5、6 节，main `641b5af` |
| A7 | 架构评价与调整建议（7 项，按优先级） | 已完成 | `firmware_architecture.md` 第 10 节，main `641b5af` |
| A8 | `docs/system/` 按功能区分子目录 | 待用户决定 | 已提出建议，未施工 |
| A9 | 合并同主题重复文档（架构 5 份、运动安全 6 份等） | 待用户决定 | 已提出建议，未施工 |
| T1 | 状态机单线程单元测试 | 已完成 | `tools/run_state_machine_unit_tests.py`，main `9d212a9`；23 场景 / 147 检查通过，5 个注入缺陷均被测出 |
| T2 | 状态机并发场景测试（对应第 10 节第 1 项风险） | 待用户决定 | 未开始 |

## 后续工作（过程中发现，未处理）

| # | 事项 | 现状 | 来源 |
|---|---|---|---|
| F1 | 固件 1.1.5（Base 迁移、蓝牙型号修复）发布 | 集成分支 `integrate/1.1.5-model-repair` 已构建、单测通过；**暂停**，待真机验收后再决定合并 | 分支审计 |
| F2 | Demo 校准页死代码清理分支 `fix/demo-calibration-dead-paths` | 未合并；与 main 无冲突，与 1.1.5 在 `DemoViewModel.kt` 冲突 | 分支审计 |
| F3 | 授权版固件分支 `codex/authorization-mvp-main-sync`、`codex/authorization-mvp-implementation` | 按 AGENTS 规则冻结，不合并 | 分支审计 |
| F4 | 清理已并入 main 的分支与工作树：`docs/ble-contract-gap-fill`（工作树 `.claude/worktrees/beautiful-sammet-2494c1`）、`claude/beautiful-sammet-2494c1` | 已确认均已并入 main，未清理 | 分支审计 |
| F5 | 架构调整第 1、2、4、5、6、7 项（并发保护、拆分 LaserModule、就绪出口、拆分配置、命名与死代码、目录分区） | 未施工；目录分区需等 F1 去留确定 | `firmware_architecture.md` 第 10 节 |
| F6 | 主机单元测试接入 CI | CI 目前只跑固件构建 | T1 |
| F7 | `tools/test_bootchain_baseline_build_flags.py` 本机缺 SCons 无法运行 | 环境问题，main 上同样存在 | F1 验证 |
| F8 | 1.1.5 本次构建镜像 SHA（`06a4a5d6…`）与分支文档记录（`65bf87c0…`）不同，构建号相同 | 原因未查 | F1 验证 |
| F9 | `.gitignore` 中仍保留两份已移入废纸篓的 CYD 草稿条目 | 未处理 | 坏链清理 |
| F10 | 本地 `stash@{0}`（`pre-unified-rebase-20260920`，来自 `feature/unified-distance-backend`） | 未核对用途 | 分支审计 |
| F11 | `LaserModule`、`BleTransport`、`WaveModule` 无主机测试 | 未处理 | T1 |

## 变更记录

- 2026-12-01：建立本表。
- 2026-12-01：T1 合并进 main（`9d212a9`）。
