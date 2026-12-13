## SonicWave Demo APP 协议（与固件对齐）

> 状态：当前参考｜Demo APP 联调协议｜核对：2026-12-01 修正设备名与 CAP 版本字段，其余未逐条对照源码

本文件以 `src/` 当前实现为准，作为 Android demo 联调协议说明。

当前交付边界说明：

- 本文描述的是当前 Demo APP 仍然兼容的主协议面。
- 当前统一固件同时覆盖 `BASE`、`PLUS`、J100(P)-485 和 CYD3S1612-IIC 测量链；真机验收状态见统一施工蓝图第 12 节。
- `SW APP` 继续只消费正式状态，不消费 Demo 的距离/体重校准字段。

### 1. BLE 基本信息

- Service UUID: `6E400001-B5A3-F393-E0A9-E50E24DCCA9E`
- RX Characteristic（APP -> ESP32）: `6E400002-B5A3-F393-E0A9-E50E24DCCA9E`（Write）
- TX Characteristic（ESP32 -> APP）: `6E400003-B5A3-F393-E0A9-E50E24DCCA9E`（Notify）
- 设备名（广播名，按已保存型号生成，见 `src/transport/ble/BleDeviceConfigEffects.cpp`）:
  - `SonicWave_Base` / `SonicWave_Plus` / `SonicWave_Pro` / `SonicWave_Ultra`
  - 型号配置无效或未配置时为 `SonicWave_Service`
  - Demo 扫描时优先按 Service UUID 匹配，其次按名称包含 `SonicWave` 匹配

### 2. 主协议（Primary）

#### 2.1 能力探测
- 请求: `CAP?`
- 预期回包（`fw` 取自 `firmware_release.json` 的 `version`，随发布变化，APP 不得写死）:
  - `ACK:CAP fw=<产品版本，如 SW-ESP32-1.1.4> proto=2 platform_model=<BASE|PLUS|PRO|ULTRA> laser_installed=<0|1> ... cue_supported=<0|1>`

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

### 8. 源码已存在、此前未登记的 Demo 命令与回包（2026-12-01 补录）

> 只登记现状，不改变 wire 语义。依据：静态阅读当前 `src/` 与 `tools/android_demo/sonicwave-protocol/.../ProtocolCodec.kt`、`app-demo/.../DemoViewModel.kt`；未做真机验证。正式 SW APP 只读核对：除 `CAL:ZERO` / `ACK:CAL_POINT` 在 SW 协议库里有编解码外，以下各项 SW APP 业务层均未见调用。通用失败回包与防御值见 [通讯语义 §10](../01_ble_protocol/esp32_app_communication_semantics.md#10-源码已存在此前未登记的命令与回包2026-12-01-补录)。复核命令：`python3 tools/ble_contract_gap_audit.py`。

分类：**Demo 正式**＝Demo APP 按字段解析并驱动 UI/流程，改字段需同步 Demo；**Demo debug**＝工程调试用途，不得被正式 SW APP 当作产品状态；**兼容**＝仅为旧 APP 保留的入口。

#### 8.1 型号与传感器配置（schema=1）

| 帧 | 字段与取值 | 分类 | 源码 |
| --- | --- | --- | --- |
| `DEVICE:GET_CONFIG` | 精确匹配；带任何尾随内容回 `NACK:DEVICE_CONFIG op=GET reason=INVALID_PARAM`。须在旧 `F/I/E` 子串解析之前匹配（命令里含 `E:`） | Demo 正式（Demo 型号发现与配置回读使用） | `src/core/CommandDecoder.cpp:57-67` |
| `DEVICE:SET_CONFIG platform_model=<BASE\|PLUS>,sensor_profile=<ID>` | 含 `sensor_profile` 时走 profile 解析：必须恰好这两个字段，重复/未知字段 → `INVALID_PARAM`；`BASE` 只能配 `NONE` → `INVALID_COMBINATION` | Demo 正式 | `src/core/CommandDecoder.cpp:68-144` |
| `ACK:DEVICE_CONFIG op=<GET\|SET> schema=1 platform_model=<...> sensor_profile=<ID> laser_installed=<0\|1> generation=<uint32>` | profile 版回包；旧版 `ACK:DEVICE_CONFIG platform_model=... laser_installed=...`（§2.2）保持逐字节不变 | Demo 正式 | `src/services/CommandAckBuilder.h:139-154` |
| `NACK:DEVICE_CONFIG op=<GET\|SET> reason=<code>` | GET：`CONFIG_ERROR`、`UNSUPPORTED_MODEL`、`INVALID_PARAM`；SET：解析期 `INVALID_PARAM`、`UNSUPPORTED_MODEL`、`UNSUPPORTED_PROFILE`、`INVALID_COMBINATION`，执行期由配置 owner 返回（阶段 A 合同列出 `NOT_IDLE`、`STORAGE_FAILED`、`VERIFY_FAILED` 等） | Demo 正式；完整 reason 集合以 [阶段 A 合同](../04_measurement/esp32_base_plus_sensor_profile_stage_a_contract_20261013.md) 为准，源码中的其余值未逐一冻结 | `src/services/CommandAckBuilder.h:156-162`、`src/services/DeviceConfigCommandService.cpp:51-109` |

#### 8.2 空载距离

| 帧 | 字段与取值 | 分类 | 源码 |
| --- | --- | --- | --- |
| `EMPTY:SET_CURRENT` | 精确匹配（带参数 → `NACK:INVALID_PARAM`）。ESP32 在处理时取当前 profile 的新鲜有效实测值写入 `D_e`，不接受 APP 传值 | Demo 正式 | `src/core/CommandDecoder.cpp:304-311`、`src/services/CalibrationCommandService.cpp:184-196` |
| `ACK:EMPTY op=<GET\|SET_CURRENT\|CLEAR> status=<SET\|UNSET> [distance_mm=<f2> tolerance_mm=<f2>] sensor_profile=<ID> generation=<uint32> empty_revision=<uint32>` | profile 版（设备处于 schema=1 管理时）；`UNSET` 时不带距离和容差 | Demo 正式（Demo 以 `sensor_profile/generation/empty_revision` 判别 profile 版） | `src/services/CommandAckBuilder.h:244-266` |
| `ACK:EMPTY op=<GET\|SET\|CLEAR> supported=<0\|1> status=<SET\|UNSET\|UNSUPPORTED> [distance_mm=...] [tolerance_mm=...] backend=<...>` | 旧版回包，非 schema=1 设备使用 | 兼容 | `src/services/CommandAckBuilder.h:224-240` |
| `NACK:EMPTY op=<op> [supported=<0\|1>] reason=<code>` | `SET_CURRENT` 失败不带 `supported`；reason 例：`UNSUPPORTED_PROFILE`、`CONFIG_ERROR`、`NOT_IDLE`、`BUSY`、`NO_FRESH_SAMPLE`、`NVS_WRITE_FAILED`、`USE_SET_CURRENT`（新 profile 设备收到旧 `EMPTY:SET`） | Demo 正式；reason 集合未冻结 | `src/services/CommandAckBuilder.h:268-279`、`src/services/CalibrationCommandService.cpp:188`、`src/modules/laser/LaserModule.cpp:740-800`、`:844` |

注意：无 payload 的 `NACK:EMPTY` 是解析器对空行的回复（见通讯语义 §10.2），与带 `op=` 的空载 NACK 同前缀，Demo 必须按是否带 `op=` 区分。

#### 8.3 校准

| 帧 | 字段与取值 | 分类 | 源码 |
| --- | --- | --- | --- |
| `CAL:ZERO` → `ACK:CAL_ZERO` | 与 `SCALE:ZERO` 走同一 owner（`LaserModule::clearCalibrationParameters()` → `clearWeightModel()`，保留 `D_e`），区别只是成功回 `ACK:CAL_ZERO` 而非 `ACK:OK` | Demo 正式 | `src/core/CommandDecoder.cpp:272`、`src/services/CalibrationCommandService.cpp:40-51`、`src/services/CommandAckBuilder.h:45-47` |
| `CAL:ZERO` 失败 | 固件回 `NACK:<reason>`（如 `NACK:NOT_IDLE`、`NACK:CONFIG_ERROR`、`NACK:NVS_WRITE_FAILED`），**不是** `NACK:CAL_ZERO ...` | 正式失败回包 | `src/services/CalibrationCommandService.cpp:43-46` |
| `ACK:CAL_POINT idx=<n> ts=<ms> d_mm=<f2> ref_kg=<f2> pred_kg=<f2> stable=<0\|1> valid=<0\|1>` | `CAL:CAPTURE` 成功回包；失败回 `NACK:<reason>` | Demo 正式 | `src/services/CommandAckBuilder.h:172-190` |
| `ACK:CAL_SET_MODEL type=<LINEAR\|QUADRATIC> ref=<f4> c0=<f6> c1=<f6> c2=<f6> ready=1` | `CAL:SET_MODEL` 成功；Demo 仍须再发 `CAL:GET_MODEL` 回读（§2.5） | Demo 正式 | `src/services/CommandAckBuilder.h:204-214` |
| `NACK:CAL_GET_MODEL reason=<CONFIG_ERROR\|READ_FAILED>` | 1.1.5 起：型号配置无效、激光字段无效（`CONFIG_ERROR`）或存储读取失败（`READ_FAILED`）时，`CAL:GET_MODEL` 不再返回模型而回此 NACK | Demo 正式；1.1.5 新增失败路径 | `src/services/CalibrationCommandService.cpp:84-90`、`src/modules/laser/LaserModule.cpp` `readCalibrationModel` |
| `NACK:CAL_SET_MODEL type=<...> reason=<code>` | reason 由 `LaserModule::setCalibrationModel()` 返回，未冻结 | Demo 正式 | `src/services/CommandAckBuilder.h:216-222` |
| `ACK:CAL_CLEAR_WEIGHT_MODEL ready=0` | `CAL:CLEAR_WEIGHT_MODEL` 成功 | Demo 正式 | `src/services/CommandAckBuilder.h:281-285` |
| `NACK:CAL_CLEAR_WEIGHT_MODEL supported=<0\|1> reason=<code>` | `reason=UNSUPPORTED` 时 `supported=0` | Demo 正式 | `src/services/CommandAckBuilder.h:287-293`、`src/services/CalibrationCommandService.cpp:123-132` |

#### 8.4 连接提示音（兼容入口）

| 帧 | 字段与取值 | 分类 | 源码 |
| --- | --- | --- | --- |
| `ACK:AUDIO_CUE id=CONNECT result=<ACCEPTED\|DUPLICATE>` | 旧 APP 发 `AUDIO:CUE id=CONNECT` 时回复 | 兼容；当前 Demo / SW APP 均不再发送 `AUDIO:CUE`，回包也无解析器。仍依赖它的旧 APP 版本：尚未核实 | `src/services/CommandAckBuilder.h:59-65`、`src/services/WaveCommandService.cpp:98-125` |
| `NACK:AUDIO_CUE id=<CONNECT\|DISCONNECT> reason=<LOCAL_ONLY\|BUSY_WAVE\|BUSY_CUE\|INVALID>` | `id=DISCONNECT` 固定 `LOCAL_ONLY`（断开音只由 ESP32 本地触发） | 兼容 | `src/services/CommandAckBuilder.h:67-73`、`src/services/WaveCommandService.cpp:100-102` |

#### 8.5 运动采样调试开关

| 帧 | 字段与取值 | 分类 | 源码 |
| --- | --- | --- | --- |
| `DEBUG:MOTION_SAMPLING enabled=<0\|1>` | 也接受 `mode=`，布尔取值同其他 DEBUG 开关；不要求 `laser_available` | Demo debug（冻结清单 §5.1 已冻结命令名） | `src/core/CommandDecoder.cpp:397-410` |
| `ACK:MOTION_SAMPLING enabled=<0\|1> fall_action_suppressed=<0\|1>` | `fall_action_suppressed = !fallStopEnabled()`，即当前摔倒自动停波是否被关闭 | Demo debug；Demo 按通用 ACK 记录，未按字段解析；SW APP 不消费 | `src/services/CommandAckBuilder.h:312-318`、`src/services/ProtectionCommandService.cpp:50-55` |

#### 8.7 型号读取与修复（1.1.5 起，工作人员 Demo 专用）

> 新增命令，不改变既有 `CAP? / SNAPSHOT / WAVE:* / EVT:* / DEVICE:GET_CONFIG / DEVICE:SET_CONFIG` 的字段与含义。1.1.4 及更早固件会对这些命令回 `NACK`，Demo 需按“未提供”处理。完整存储与恢复规则见 [型号设置蓝图](demo_model_compatibility.md)，示例见 [协议 §2.11](../archive/01_ble_protocol/protocol.md)。

| 帧 | 字段与取值 | 分类 | 源码 |
| --- | --- | --- | --- |
| `DEVICE:INFO?` | 精确匹配；型号配置异常时仍可查询 | Demo 正式 | `src/core/CommandDecoder.cpp`、`src/services/CapabilityCommandService.cpp` |
| `ACK:DEVICE_INFO fw=<产品版本> app_sv=<uint\|READ_FAILED> config_ns=<参数区名\|READ_FAILED> model_repair=1` | `fw` 来自运行镜像；`app_sv` 来自镜像安全版本；`config_ns` 为当前打开的参数区（1.1.5 为 `device_cfg`）；`model_repair=1` 表示支持本节其余命令 | Demo 正式 | `src/services/CommandAckBuilder.h` `deviceInfo` |
| `DEVICE:MODEL?` | 精确匹配；带尾随内容 → `NACK:DEVICE_MODEL op=GET reason=INVALID_PARAM` | Demo 正式 | `src/core/CommandDecoder.cpp` |
| `ACK:DEVICE_MODEL op=GET active=<M> legacy=<M> slot0=<M> slot1=<M> sync=<0\|1> laser_state=<S>` | `M` 为 `BASE\|PLUS\|PRO\|ULTRA` 或状态 `ABSENT\|INVALID\|READ_FAILED`；`S` 为 `VALID\|ABSENT\|INVALID\|READ_FAILED`；`sync=1` 表示新区与旧区各型号记录一致 | Demo 正式 | `src/services/CommandAckBuilder.h` `deviceModelRecords` |
| `DEVICE:SET_MODEL platform_model=<BASE\|PLUS>` | 只接受 BASE/PLUS；其他值或格式 → `NACK:DEVICE_MODEL op=SET reason=INVALID_PARAM` | Demo 正式 | `src/core/CommandDecoder.cpp` |
| `DEVICE:RESET_MODEL` | 精确匹配；把整机型号重置为 BASE，保留独立激光、空载、体重模型 | Demo 正式 | `src/core/CommandDecoder.cpp` |
| `ACK:DEVICE_MODEL op=<SET\|RESET> platform_model=<BASE\|PLUS>` | 全部型号记录持久化并回读后才返回；Demo 须再发 `DEVICE:MODEL?` 核对 `sync=1` | Demo 正式 | `src/services/CommandAckBuilder.h` `deviceModelWrite` |
| `NACK:DEVICE_MODEL op=<GET\|SET\|RESET> reason=<code>` | 例：`INVALID_PARAM`、`UNSUPPORTED_MODEL`、`READ_FAILED`、`STORAGE_FAILED`、`VERIFY_FAILED`，以及配置事务的执行条件原因（如输出未停止） | Demo 正式；reason 集合未冻结 | `src/services/CommandAckBuilder.h` `deviceModelNack`、`src/modules/laser/ProductConfigStore.cpp` |

正式 SW APP 不使用本节命令。

#### 8.6 本次补录发现的 Demo 消费层差异（只登记，未改）

- Demo `ProtocolCodec.parseCalibrationZeroResult()` 只识别 `ACK:CAL_ZERO` 与 `NACK:CAL_ZERO ...`，而固件 `CAL:ZERO` 失败回的是 `NACK:<reason>`（见 8.3）。失败时 Demo 收到的是通用 `Event.Nack`，`awaitingCalibrationZeroResult` 的收口方式与 UI 提示尚未核实。修正方向（改 Demo 解析或改固件回包）需用户决定；改固件属于协议变更。
