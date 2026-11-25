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
