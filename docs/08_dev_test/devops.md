# SonicWave DevOps / CI-CD Guide

> 状态：当前参考｜CI、夜间构建、BLE 自动化运行器与主机单元测试清单｜核对：2026-12-01 第 9、10 节对照 tools/ 复核，其余未逐条对照源码

## 1. Workflow 总览

本仓库提供四类 GitHub Actions 流水线：

1. CI（`.github/workflows/ci.yml`）
- 触发：`push(main)`、`pull_request`
- 作用：固件构建 + Python BLE test runner 健康检查 + artifact 上传

2. Nightly（`.github/workflows/nightly.yml`）
- 触发：每天 UTC `00:00`、手动 `workflow_dispatch`
- 作用：每日定时构建并上传固件，附 nightly build report

3. Lint（[`lint.yml`](../../.github/workflows/lint.yml)）
- 推送到 main、提交 PR 或手动触发时检查 Markdown、工作流 YAML 和测试工具 Python 代码。

4. Hardware Integration（`.github/workflows/hw_integration.yml`）
- 触发：手动、每周定时（可选）
- 运行器：`self-hosted`
- 作用：运行安全联锁类硬件集成测试，上传测试报告

## 2. 固件产物位置

本地或 Actions 构建后的固件产物路径：

- `.pio/build/<env>/firmware.bin`

工作流中的 artifact 收集逻辑会从 `.pio/build/*/firmware.bin` 自动收集。

## 3. CI 说明（无硬件也可通过）

CI 包含两部分：
1. `pio run` 固件构建
2. `tools/test_runner` 的 BLE sanity check

sanity check 使用示例配置 `targets.example.yaml`，按 dry-run 模式执行：
- 不依赖真实 BLE 设备
- 生成测试报告目录
- 返回成功（用于保证 CI 可稳定通过）

## 4. Nightly 说明

Nightly 会上传：
- 固件 artifact（包含日期与 commit sha）
- `reports/nightly/build_report.md`（commit、环境、时间戳、产物路径）

适用于追踪每日构建稳定性与固件留档。

## 5. 公司固件发布

旧 GitHub Release 工作流曾在推送 `v*` 标签时重编固件，现已移除。发布人取得通过样机验收的原始镜像和构建凭据后，到 SW 仓按公司流程制包、签名、发布并回读结果。[公司固件发布交接](../05_release_ota/product_build_and_factory_export.md#公司固件发布交接)

## 6. Self-hosted Runner 启用指南（硬件集成）

### 6.1 在 GitHub 仓库创建 runner
1. 进入仓库 `Settings -> Actions -> Runners`
2. 添加 self-hosted runner（Linux）
3. 按 GitHub 指引下载安装并注册

### 6.2 建议标签
- `self-hosted`
- `linux`
- （可选）`ble-lab`、`sonicwave`

### 6.3 设备接入建议
- 连接真实 BLE 目标设备与传感器硬件
- 维护本地私有 `tools/test_runner/config/targets.yaml`
- 确保 runner 用户具备 BLE 访问权限

## 7. 常见问题

1. PlatformIO 缓存导致异常
- 处理：清理 `~/.platformio` 后重试构建。

2. 依赖下载慢
- 处理：利用 Actions cache；必要时切换镜像源。

3. `firmware.bin` 找不到
- 检查 `pio run` 是否成功。
- 检查 `platformio.ini` 的 env 名称与 `.pio/build/<env>/` 路径。
- 查看 workflow 的 artifact 收集步骤日志。

4. BLE sanity check 在 CI 失败
- 检查是否使用 `targets.example.yaml`。
- 检查 `run_tests.py` dry-run 路径是否被改动。

## 8. 扩展建议

- 增加 SBOM/依赖漏洞扫描
- 将 nightly 报告汇总为趋势面板

## 9. BLE 自动化测试运行器（需真机）

由原 `testing_automation.md` 并入（2026-12-01，M9，已对照 `tools/test_runner` 复核）。运行器通过 BLE 连接真实设备，依赖 `bleak`。

```bash
python3 -m venv .venv && source .venv/bin/activate
pip install -r tools/test_runner/requirements.txt
cp tools/test_runner/config/targets.example.yaml tools/test_runner/config/targets.yaml
python3 tools/test_runner/run_tests.py --config tools/test_runner/config/targets.yaml --suite all
```

- `targets.yaml` 填写 `device_name`、`service_uuid`、`rx_char_uuid`、`tx_char_uuid`、`connect_timeout_s`、`reconnect_retry`、`notify_timeout_ms`、`optional_serial_port`（可选）；个人设备配置不要提交。
- `--suite` 可选 `all`、`ble`、`wave`、`laser`、`safety`（用例在 `tools/test_runner/test_cases/`）。
- 每次运行在 `tools/test_runner/reports/<时间戳>/` 生成 `results.md`、`raw_log.txt`、`session.json`。
- `ci.yml` 用示例配置以 `--suite ble` 做一次无设备的运行器自检；`hw_integration.yml` 在自托管机器上以 `--suite safety` 连真机运行（第 6 节）。

## 10. 主机单元测试清单（无需硬件）

这些测试在电脑上直接编译生产源码（配假对象或桩），不烧录、不连设备。`python3 tools/run_host_tests.py` 一次跑完下表中的测试脚本（表末 `test_bootchain_baseline_build_flags.py` 与 `ble_contract_gap_audit.py` 两行除外，需单独运行）；CI 的 `host-tests` 任务运行同一命令（2026-12-09，R1）。新增主机测试时把脚本加进 `tools/run_host_tests.py` 的列表。`tools/test_bootchain_baseline_build_flags.py` 名字像测试，实际是回滚基线环境的 PlatformIO 预构建脚本，不在列表中。

| 命令 | 测什么 |
|---|---|
| `python3 tools/run_state_machine_unit_tests.py` | `SystemStateMachine`：开始门禁、就绪转换、离台/摔倒/断连/测量不可用的动作、故障恢复计时（单线程） |
| `python3 tools/run_state_machine_concurrency_tests.py` | 状态机并发：交错注入（模拟遇锁阻塞）与 ThreadSanitizer 双线程压测；R2 加锁后应通过（固件架构 §6.5） |
| `python3 tools/run_measurement_facts_mailbox_tests.py` | 测量事实信箱：往返、读取时判样本时效、发布等状态机锁、双线程不混读（含 ThreadSanitizer）；固件架构 §6.6 |
| `python3 tools/test_laser_facts_publish_gate.py` | 源码门禁：`LaserModule` 改状态机前先发布测量事实；配置锁后紧跟 `FactsPublishOnExit`（含植入违规自检） |
| `python3 tools/test_archived_model_readers.py` | 1.1.5 修复型号后，原版 1.1.2–1.1.4 读取器仍读到正确型号 |
| `python3 tools/run_command_decoder_unit_tests.py` | 全部 BLE 命令的解析结果与错误文案（特征测试，含旧 F/I/E 回退的已知怪癖） |
| `python3 tools/run_rhythm_state_judge_unit_tests.py` | 律动判定：危险带停波、异常未恢复转危险、摔倒候选确认与排除；距离模式用正式 J100 与 CYD3S1612 阈值 |
| `python3 tools/run_evaluator_unit_tests.py` | 纯判定组件、编解码、协议 golden frames、OTA 管理、身份标签等 |
| `python3 tools/run_device_config_store_unit_tests.py` | 型号/传感器配置的 NVS 事务、迁移与断电切点 |
| `python3 tools/run_laser_reader_unit_tests.py` | 统一测距 reader（485 / IIC）切换与读取 |
| `python3 tools/run_firmware_log_policy_unit_tests.py` | 日志策略、诊断缓冲与 verbose 门控 |
| `python3 tools/test_profile_empty_distance_store.py` | 按传感器画像保存的空载距离记录 |
| `python3 tools/test_stage_b_stream_and_stop.py` | BLE 发送队列与停止流程（对生产方法配确定性假对象） |
| `python3 tools/test_e8_legacy_bridge.py` | 旧机过桥维护镜像的 NVS 故障注入 |
| `python3 tools/test_product_build_contract.py` | 产品构建凭据：旧镜像、缺失真实编译参数、失败构建 |
| `python3 tools/test_release_build_contract.py` | 兼容发布构建边界 |
| `python3 tools/test_esp32_demo_telemetry_calibration_audit.py` | Demo 遥测/校准日志审计脚本 |
| `tools/test_bootchain_baseline_build_flags.py` | 回滚基线构建参数；依赖 PlatformIO 的 SCons，普通 Python 环境无法直接运行（支线 S9） |
| `python3 tools/ble_contract_gap_audit.py` | 源码中的 BLE 命令/回包是否都登记在正式合同文档 |
