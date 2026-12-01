## SonicWave Demo APP 协议（与固件对齐）

> 状态：当前参考（2026-12-01 文档整理补标，依据文档自述与最后修改日期；未逐条对照源码）

本文件以 `src/` 当前实现为准，作为 Android demo 联调协议说明。

当前交付边界说明：

- 本文描述的是当前 Demo APP 仍然兼容的主协议面。
- 当前统一固件同时覆盖 `BASE`、`PLUS`、J100(P)-485 和 CYD3S1612-IIC 测量链；真机验收状态见统一施工蓝图第 12 节。
- `SW APP` 继续只消费正式状态，不消费 Demo 的距离/体重校准字段。

### 1. BLE 基本信息

- Service UUID: `6E400001-B5A3-F393-E0A9-E50E24DCCA9E`
- RX Characteristic（APP -> ESP32）: `6E400002-B5A3-F393-E0A9-E50E24DCCA9E`（Write）
- TX Characteristic（ESP32 -> APP）: `6E400003-B5A3-F393-E0A9-E50E24DCCA9E`（Notify）
- 设备名: `SonicWave_Hub`

### 2. 主协议（Primary）

#### 2.1 能力探测
- 请求: `CAP?`
- 预期回包:
  - `ACK:CAP fw=SW-HUB-1.0.0 proto=2 platform_model=<BASE|PLUS|PRO|ULTRA> laser_installed=<0|1> ... cue_supported=<0|1>`

#### 2.2 设备配置
- 写入设备画像:
  - `DEVICE:SET_CONFIG platform_model=<BASE|PLUS|PRO|ULTRA>,laser_installed=<0|1>`
- 一致性规则:
  - `BASE` 必须搭配 `laser_installed=0`
  - `PLUS/PRO/ULTRA` 当前要求 `laser_installed=1`
- 固件成功回包:
  - `ACK:DEVICE_CONFIG platform_model=<...> laser_installed=<0|1>`

#### 2.3 运行时快照
- 请求: `SNAPSHOT?`
- 预期回包:
  - `SNAPSHOT: top_state=... runtime_ready=... start_ready=... baseline_ready=... platform_model=... laser_installed=... laser_available=... degraded_start_available=... degraded_start_enabled=...`

控制确认约定：
- `ACK:OK` 只表示 command accepted，不表示启动/停止已经成功。
- `top_state=RUNNING` 只表示状态机进入运行态，不等价于物理输出已生效。
- `wave_output_active=1` 才是 Demo APP 判断“波形输出已真正生效”的正式 truth。

启动按钮约定：
- `BASE`：连接后即可开始。
- `PLUS` 且 `sensor_profile=NONE`：是合法的固件自动降级配置；以 firmware `start_ready` 为准，APP 不发送降级授权。
- `PLUS` 且已设置传感器型号：激光正常时按固件 `start_ready`；激光故障或未可用时仍由固件自动决定是否可开始，APP 只渲染 `start_ready`。
- `degraded_start_available` / `degraded_start_enabled` 仅用于兼容和诊断，不能替代 `start_ready`。

#### 2.4 波形控制
- 设置参数: `WAVE:SET f=<freq>,i=<intensity>`
  - 兼容输入键：`freq` 和 `amp`
- 启动: `WAVE:START`
- 停止: `WAVE:STOP`

#### 2.5 连接提示音
- 固件在当前 BLE 连接生命周期事件通过控制任务确认后，由 `HubHandler::onBleConnected()` 本地触发一次连接提示音。APP 继续按原来的 `CAP? / SNAPSHOT? / WAVE:*` 协议通讯，不再发送 `AUDIO:CUE id=CONNECT`。
- `AUDIO:CUE id=CONNECT` 仍保留为旧 APP 的兼容入口；旧命令与本地连接事件使用同一 `sessionId` 去重，返回 `DUPLICATE` 时不重复播放。
- 断开提示音由 ESP32 在真实 BLE 断开后本地播放；APP 不发送 `DISCONNECT` 命令。
- 提示音失败不影响连接、WAVE、停止和 Plus 运行状态判断。

#### 2.5 测重与校准
- 归零: `SCALE:ZERO`
- 校准: `SCALE:CAL z=<zeroDistance>,k=<scaleFactor>`
- 参数归零/清除体重模型: `CAL:CLEAR_WEIGHT_MODEL`
- 空载距离读取/设置/清除: `EMPTY:GET` / `EMPTY:SET distance_mm=<finite>` / `EMPTY:CLEAR`
- 记录校准点: `CAL:CAPTURE w=<referenceWeightKg>`
- 读取模型: `CAL:GET_MODEL`
- 写入模型: `CAL:SET_MODEL type=<LINEAR|QUADRATIC>,ref=<runtimeDistance>,c0=<...>,c1=<...>,c2=<...>`

说明：

- `CAL:CLEAR_WEIGHT_MODEL` 只清空 ESP32 已保存的体重模型 `a/b/c`，保留型号页独立设置的空载距离 `D_e`。
- `EMPTY:SET` 只写入用户确认的空载距离；设置后 APP 必须再发 `EMPTY:GET`，只有设备回读一致才显示“已设置”。
- `EMPTY:CLEAR` 清除 `D_e`，并使依赖该 `D_e` 的已部署体重模型失效；它不等同于体重模型归零。需要保留 `D_e` 时使用 `CAL:CLEAR_WEIGHT_MODEL`。
- `CAL:CAPTURE w=0` 在激光后端只要求距离稳定，是体重拟合样本，不会隐式修改 `D_e`；非零重量还要求有人基线稳定。
- `CAL:SET_MODEL` 成功后 Demo APP 必须继续发送 `CAL:GET_MODEL`，收到 `ACK:CAL_MODEL ... ready=1` 且参数逐项一致后，才显示模型已经部署。
- `CAL:SET_MODEL` 不会隐式设置空载距离；必须先完成型号页 `EMPTY:SET` 和 `EMPTY:GET` 回读。

### 3. Legacy 兼容协议

当 `CAP?` 无响应时，可降级 legacy：

- 波形：`F:<freq>,I:<intensity>`（字段可部分出现）
- 启停：`E:1`（start） / `E:0`（stop）
- 归零：`ZERO`
- 标定：`SET_PS:<zeroDistance>,<scaleFactor>`

说明：若 `CAP?` 收到 `NACK/ERR/不可识别响应`，说明链路可用但协议不匹配，不应静默降级。

### 4. 固件回包与事件

#### 4.1 ACK / NACK / ERR
- `ACK:OK`
- `ACK:CAP fw=... proto=... platform_model=... laser_installed=...`
- `ACK:DEVICE_CONFIG platform_model=... laser_installed=...`
- `NACK:<reason>`（例如 `NACK:INVALID_PARAM` / `NACK:NOT_ARMED` / `NACK:FAULT_LOCKED` / `NACK:UNKNOWN_CMD`）

#### 4.2 事件（固件输出）
- `EVT:STATE IDLE|ARMED|RUNNING|FAULT_STOP`
- `EVT:WAVE_OUTPUT active=<0|1>`
- `EVT:FAULT <code>`（例如 `100` 表示 USER_OFF）
- `EVT:STABLE:<weightKg>`
- `EVT:PARAM:<zeroDistance>,<scaleFactor>`
- formal measurement carrier:
  - valid sample:
    - `EVT:STREAM seq=<n> ts_ms=<deviceMs> valid=<0|1> distance_valid=1 weight_valid=<0|1> ma12_ready=<0|1> distance_mm=<physicalMillimetres> [weight=<weightKg>] [ma12=<ma12Kg>] backend=<...>`
  - invalid sample:
    - `EVT:STREAM seq=<n> ts_ms=<deviceMs> valid=0 distance_valid=0 weight_valid=0 ma12_ready=0 reason=<READ_FAIL|DISTANCE_OUT_OF_RANGE|...> backend=<...>`
- `SNAPSHOT: ... platform_model=... laser_installed=... laser_available=... degraded_start_available=... degraded_start_enabled=...`

说明：

- `EVT:STREAM` 是 measurement plane 的唯一正式 continuous carrier。
- `EVT:STREAM distance` 保留旧运行时单位以兼容既有协议；`distance_mm` 是 ESP32 输出的统一物理毫米字段。Demo APP 只读取并记录 `distance_mm`，不按传感器类型自行换算；没有该字段时，样本视为不完整。
- `distance_valid`、`weight_valid` 和 `distance_reason`/`weight_reason` 分别表达两条测量链；距离有效但体重未校准时，Demo 仍显示和保存距离，不把缺失体重写成 0 或沿用上一帧。
- `distance / weight / MA12 / valid / reason / seq` 归属于同一 plane、同一 sample 序列。
- `STABLE` 仍只是离散事件，不等于连续 plane。
- Demo APP 在 `PRIMARY/UNKNOWN` 模式下只消费 formal `EVT:STREAM` carrier。
- 当前 `BASE / PLUS degraded-start` 子集不依赖 `EVT:STREAM` 作为 start-path 成立条件。
- Demo 仍兼容解析裸 CSV：`<distance>,<weightKg>`，但只作为 `LEGACY` mode fallback，不再视为 formal carrier，也不会在 primary consume 路径中继续驱动 UI / session truth。
- `EVT:WAVE_OUTPUT` 与 `SNAPSHOT.wave_output_active` 共同构成 control confirmation plane：
  - start success: `wave_output_active=1`
  - stop success: `wave_output_active=0`
  - reconnect 恢复以最新 `SNAPSHOT` 为准

### 4.3 Demo APP consume layering

- Layer A: background full-truth ingest
  - formal `EVT:STREAM` 全量进入 Demo ingest。
  - recorder、test session、motion sampling 继续保留全量样本能力。
- Layer B: display snapshot / throttled chart stream
  - 前台 distance / weight / ma12 / chart 改为节流后的 display snapshot。
  - `MainScreen` 不再被每个 sample 的 `uiState` 更新拖动。
  - 对 `BASE` 与 `PLUS degraded-start` 当前交付子集，测量图表和校准区域可以在主界面让位于 delivery-boundary 提示。
- Layer C: raw console / developer log
  - raw log 使用 capped buffer + throttled publish。
  - verbose stream log 仍可手动开启，但不再默认压垮主 UI。

### 5. Primary / Legacy 判定策略

- Primary: 在超时窗口内收到 `ACK:CAP ...`
- Unknown(协议不匹配): 收到 `NACK/ERR/其他无法识别响应`
- Legacy: 超时窗口内完全无响应（无任何 notify）

### 6. 当前子集最小联调流程（建议）

1. 连接并订阅 notify。
2. `CAP?`（确认 primary）。
3. （可选）`DEVICE:SET_CONFIG platform_model=BASE,laser_installed=0` 或 `platform_model=PLUS,laser_installed=1`。
4. `SNAPSHOT?`（确认 `platform_model` / `laser_installed` / `laser_available` / `start_ready`；降级字段只作诊断）。
5. `WAVE:SET f=20,i=80`。
6. `WAVE:START`。
7. `WAVE:STOP`。

断连时固件会安全停机；断连瞬间可能收不到完整 `EVT`，以固件停机行为为准。

### 7. 当前子集下不应作为阻塞项的现象

- `laser_available=0`
- 无持续有效 `EVT:STREAM`
- 图表区没有 measurement samples
- 无法完成真实校准闭环

这些现象在当前 bench 和当前交付边界下不应单独构成 `BASE / PLUS degraded-start` 子集阻塞。
