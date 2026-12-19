# ESP32 授权开发分支迁移记录

日期：2026-11-25
范围：ESP32-S3 授权 MVP 固件

## 1. 迁移目标

以固件仓库本地最新 `main` 为基线，建立 `codex/authorization-mvp-main-sync`，再迁移原 `codex/authorization-mvp-implementation` 的授权提交。原分支保留为历史分支，不继续开发。

## 2. 提交关系

| 项目 | 提交 |
|---|---|
| `main` 基线 | `ab3eab2` |
| 原授权分支迁移前端 | `205b9b6` |
| 新授权分支合并提交 | `9ab86a7` |
| 新分支 | `codex/authorization-mvp-main-sync` |

`git rev-list --left-right --count main...codex/authorization-mvp-main-sync` 结果为 `0 32`：新分支已包含 `main` 的全部提交，并保留 32 个授权分支独有提交。

## 3. 冲突处理

本次固件仓库合并没有文本冲突，Git 使用 `ort` 完成合并。授权源码、向量工程、测试工具和生产阻断记录均保留。

## 4. 旧分支

`codex/authorization-mvp-implementation` 保留，不删除、不继续写入，待新分支完成目标板验收并合并到 `main` 后再决定是否归档或删除。

## 5. 验证边界

本次只完成分支迁移和提交关系检查，没有执行烧录、目标板测试或生产发布。后续固件开发和验收统一在 `codex/authorization-mvp-main-sync` 进行。

## 2026-12-18 阻断问题修复

依据 2026-12-17 代码质量审计，在 `claude/authorization-blocker-fixes` 分支修复固件侧 3 个阻断问题。正式规则写在主仓《SW 律动仪授权三端接口合同 v1》第 7.3.1、8 节和第 12 节。

| 问题 | 修复 | 位置 |
| --- | --- | --- |
| 写入授权时断电后，设备再也写不进任何授权，离线用量也不再累计 | 以提交记录为唯一依据，忽略并覆盖未提交记录；首次写入中断仍视为空白 | `src/auth/AuthorizationStore.cpp` |
| 离线额度用完后，联网也不能启动 | 只在离线状态检查离线额度 | `src/auth/AuthorizationService.cpp` `evaluate` |
| 合同到期日只保存、不检查 | 用已验签的服务器时间判断到期，新增原因码授权已到期（`AUTHORIZATION_EXPIRED`） | 同上 |

验证：`tools/run_authorization_store_tests.py`、`tools/run_authorization_service_tests.py`（新增）、`tools/run_authorization_usage_meter_tests.py`、`tools/run_evaluator_unit_tests.py` 通过；`esp32s3_auth_test`、`esp32s3_unified` 构建通过。目标板断电、烧录和真机未验证。
