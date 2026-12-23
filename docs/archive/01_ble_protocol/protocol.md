# SonicWave BLE 协议文档

> 状态：历史｜旧版 BLE 协议与 GATT 说明，仅作兼容参考｜核对：文档自述，未逐条对照源码

> 当前 BLE 正式合同优先以 `docs/01_ble_protocol/esp32_app_communication_semantics.md`、`docs/01_ble_protocol/esp32_ble_safe_refactor_freeze_checklist.md`、`docs/protocol/golden_frames/sonicwave_ble_frames_v1.jsonl` 和 host-side protocol tests 为准。本文仍保留 GATT、legacy 命令和历史说明，但旧 `STATE / FAULT / STABLE / PARAM / STREAM` 兼容链不得被误读为新的 canonical 合同。
>
> 若后续修改 `CAP? / SNAPSHOT / WAVE:* / EVT:* / ACK:* / NACK:*` 字段或语义，必须先更新 canonical golden frame fixture，再同步 SW APP mirror fixture。

## 1. GATT 服务结构

- Service UUID
  - `6E400001-B5A3-F393-E0A9-E50E24DCCA9E`
- RX Characteristic（App -> Firmware）
  - UUID: `6E400002-B5A3-F393-E0A9-E50E24DCCA9E`
  - 属性: `Write`
- TX Characteristic（Firmware -> App）
  - UUID: `6E400003-B5A3-F393-E0A9-E50E24DCCA9E`
  - 属性: `Notify`

说明：
- BLE 广播名默认使用 `SonicWave_<Model>` 格式，例如 `SonicWave_Pro` / `SonicWave_Ultra`。
- App 通过 RX 写入字符串命令。
- 固件通过 TX 通知 ACK/NACK 和事件。
- TX uplink 分帧规则：**每条逻辑消息都以 `\n` 结尾**（例如 `ACK:OK\n`）。
- Android 侧按 `\n` 做重组，解析时去掉行尾 `\r`/`\n`。

## 2. 控制指令

### 2.1 `CAP?`
- 格式：`CAP?`
- 作用：查询固件版本与协议版本。
- 示例：
  - 请求：`CAP?`
  - 响应：`ACK:CAP fw=SW-HUB-1.0.0 proto=1`
- 当前固件还会在能力字段中返回 `cue_supported=1`，表示支持 ESP32 侧连接/断开提示音。连接成功提示音由 ESP32 在有效 BLE_CONNECTED 生命周期事件中本地触发；APP 不再发送连接提示音命令。旧 APP 仍可能发送 `AUDIO:CUE id=CONNECT`，固件保留该入口作为兼容请求，并按当前 session 去重，不会重复播放或影响正常连接和控制。
- 错误情况：一般无参数错误；若链路异常可能无响应。

### 2.2 `WAVE:SET`
- 推荐格式：`WAVE:SET f=<float>,i=<int>`
- 兼容格式：`WAVE:SET freq=<float> amp=<int>`
- 参数：
  - `f` / `freq`: 0 ~ 50
  - `i` / `amp`: 0 ~ 120
- 强度的数字样本、PCM5102A 名义电压和 0.8V 峰值推导见 [ESP32 到 PCM5102A 输出幅值设计说明](../../03_wave_output/audio_output_amplitude_design.md)。
- 示例：
  - 请求：`WAVE:SET f=40,i=80`
  - 响应：`ACK:OK`
- 错误情况：
  - 缺失参数或越界：`NACK:INVALID_PARAM`

### 2.3 `WAVE:START`
- 格式：`WAVE:START`
- 作用：请求进入运行状态并启用输出。
- 示例：
  - 请求：`WAVE:START`
  - 响应：`ACK:OK`
- 错误情况：
  - 未满足启动条件：`NACK:NOT_ARMED`
  - 故障锁定窗口：`NACK:FAULT_LOCKED`

### 2.4 `WAVE:STOP`
- 格式：`WAVE:STOP`
- 作用：请求停止输出。
- 示例：
  - 请求：`WAVE:STOP`
  - 响应：`ACK:OK`

### 2.5 `AUDIO:CUE`
- 格式：`AUDIO:CUE id=CONNECT`
- 作用：兼容入口，用于请求当前 BLE session 播放一次连接成功提示音。正式连接链路由 ESP32 在有效 BLE_CONNECTED 生命周期事件中本地触发；APP 不再发送该命令。收到旧 APP 的同 session 请求时，固件按 session 去重并返回 `ACCEPTED` 或 `DUPLICATE`。断开提示音由 ESP32 的真实 BLE 断开事件本地触发，不由 APP 发送。
- 响应：`ACK:AUDIO_CUE id=CONNECT result=ACCEPTED|DUPLICATE`
- 拒绝：`NACK:AUDIO_CUE id=CONNECT reason=BUSY_WAVE|BUSY_CUE|INVALID`；`DISCONNECT` 仅由固件 BLE 生命周期内部触发，APP 发送时返回 `reason=LOCAL_ONLY`。
- CUE 与 `WAVE:SET` 的 0~50 Hz、0~120 强度范围无关，也不改变 WAVE 状态。

### 2.6 `STREAM:SET`
- 格式：`STREAM:SET enabled=<0|1>,rate_hz=<1..20>`
- 参数：
  - `enabled`: 是否通过 BLE 上行实时 `EVT:STREAM`。
  - `rate_hz`: 上行实时流目标频率；缺省为 `10`。
- 默认行为：
  - 每次 BLE 连接建立或断开后，固件将 stream subscription 重置为关闭。
  - 关闭 stream 只停止 BLE 上行 `EVT:STREAM`，不停止 MAX485 测量、测量健康、稳定体重、baseline 或安全判断。
- 推荐使用：
  - Demo APP 进入遥测 / 校准调试链路时发送 `STREAM:SET enabled=1,rate_hz=10`。
  - 正式 SW APP 如不需要实时距离/体重曲线，可不发送该命令。
- 响应：
  - `ACK:STREAM enabled=<0|1> supported=1 rate_hz=<rate>`
- 错误情况：
  - 缺失参数、布尔值无效或 `rate_hz` 越界：`NACK:INVALID_PARAM`

### 2.7 `SCALE:ZERO`
- 格式：`SCALE:ZERO`
- 作用：触发零点校准。
- 示例：
  - 请求：`SCALE:ZERO`
  - 响应：`ACK:OK`

### 2.8 `SCALE:CAL`
- 格式：`SCALE:CAL z=<float> k=<float>`
- 参数：
  - `z`: zeroDistance
  - `k`: scaleFactor
- 示例：
  - 请求：`SCALE:CAL z=-22.0 k=1.0`
  - 请求：`SCALE:CAL z=-22.0,k=1.0`
  - 响应：`ACK:OK`
- 错误情况：
  - 缺失 `z` 或 `k`：`NACK:INVALID_PARAM`

### 2.9 激光校准模型命令

- `CAL:ZERO`
  - 兼容入口：清空体重模型和运行时体重状态；独立空载距离 `D_e` 不受影响。
  - 不读取当前距离，也不自动生成 0kg 定点。
  - 新 Demo APP 的“参数归零”使用 `CAL:CLEAR_WEIGHT_MODEL`，以便明确表达只清除 `a/b/c`。
- `CAL:CAPTURE w=<referenceWeightKg>`
  - 作用：由 ESP32 返回当前稳定的物理距离快照。
  - `w=0` 时只要求距离稳定，作为体重拟合样本；独立空载距离由 `EMPTY:SET` 设置，不由录点隐式写入。
  - 成功响应：`ACK:CAL_POINT idx=<n> ts=<ms> d_mm=<physicalMm> ref_kg=<kg> pred_kg=<kg> stable=1 valid=1`。
- `CAL:GET_MODEL`
  - 成功响应：`ACK:CAL_MODEL type=<LINEAR|QUADRATIC> ref=<runtimeDistance> c0=<...> c1=<...> c2=<...> ready=<0|1>`。
- `CAL:SET_MODEL type=<LINEAR|QUADRATIC>,ref=<runtimeDistance>,c0=<...>,c1=<...>,c2=<...>`
  - 固件重复校验有限值、`c2=0` 和选定传感器范围内的单调性。
  - 必须先由型号页 `EMPTY:SET` 设置并回读独立 `D_e`；`ref` 只用于校验模型坐标，不会反向创建空载距离。
  - 成功响应：`ACK:CAL_SET_MODEL ... ready=1`；失败响应：`NACK:CAL_SET_MODEL ... reason=<...>`。
  - Demo APP 收到成功响应后必须再发 `CAL:GET_MODEL`，逐项比对后才显示模型部署成功。

### 2.10 独立空载距离与体重模型清除

- `EMPTY:GET`
  - 读取独立空载距离、容差和传感器后端。
  - 示例：`ACK:EMPTY op=GET supported=1 status=SET distance_mm=112.56 tolerance_mm=0.10 backend=LASER_485`。
- `EMPTY:SET distance_mm=<finite>`
  - 把用户确认的当前真实距离写入 `D_e`；运行中拒绝。
  - 成功后必须再用 `EMPTY:GET` 回读确认。
- `EMPTY:CLEAR`
  - 清除 `D_e` 及其运行时引用，并使依赖该 `D_e` 的已部署体重模型失效；不清除其他 BLE/波形状态，运行中拒绝。需要保留 `D_e` 时，应使用 `CAL:CLEAR_WEIGHT_MODEL`。
- `CAL:CLEAR_WEIGHT_MODEL`
  - 只清除体重模型 `a/b/c`，保留 `D_e`。
  - 成功响应：`ACK:CAL_CLEAR_WEIGHT_MODEL ready=0`；不支持或失败响应为 `NACK:CAL_CLEAR_WEIGHT_MODEL ...`。

没有 `D_e` 时，距离仍可作为有效测量上报和保存，但固件不应把状态链报告为已就绪；没有体重模型时，`weight_valid=0`，不应把距离改写成无效。

### 2.11 工作人员 Demo 读取和修复设备型号（1.1.5 起）

| Demo 命令 | ESP32 回复示例 |
|---|---|
| `DEVICE:INFO?` | `ACK:DEVICE_INFO fw=SW-ESP32-1.1.5 app_sv=0 config_ns=device_cfg model_repair=1` |
| `DEVICE:MODEL?` | `ACK:DEVICE_MODEL op=GET active=BASE legacy=BASE slot0=PLUS slot1=BASE sync=0 laser_state=ABSENT` |
| `DEVICE:SET_MODEL platform_model=PLUS` | `ACK:DEVICE_MODEL op=SET platform_model=PLUS` |
| `DEVICE:RESET_MODEL` | `ACK:DEVICE_MODEL op=RESET platform_model=BASE` |
| 设置因设备仍有输出而失败 | `NACK:DEVICE_MODEL op=SET reason=BUSY` |

`app_sv` 来自运行镜像，`config_ns` 来自已打开的配置存储。某一项读取失败时，该项返回 `READ_FAILED`。型号异常时仍可查询这两项。`model_repair=1` 表明设备支持表中的型号专用命令。

`active` 是当前参数区的型号，`legacy` 是旧区的型号键，`slot0/slot1` 分别是旧区两条配置记录。各位置独立报告型号、`ABSENT`（确认缺失）、`INVALID`（记录无效）或 `READ_FAILED`（读取故障）。`sync=1` 表明新区型号、旧型号及其配套字段、两个已提交的兼容槽全部核对一致。`laser_state` 另报独立激光字段的状态。原配置查询 `DEVICE:GET_CONFIG` 的 `sensor_profile` 仍为当前运行所用档案。旧固件明确拒绝该查询时，Demo 标为「未提供」。超时显示「读取失败」。

工作人员按实物确认 Base/Plus，或点「重置设备型号」修回 Base。设备持久化目标并回读兼容记录后返回写入结果。Demo 再发 `DEVICE:MODEL?`，核对本次目标和 `sync=1`。断电重连后可用同一查询复核。型号写入保留独立 Plus 参数。存储与恢复规则见[型号设置蓝图](../../06_demo_app/demo_model_compatibility.md)。

## 3. Legacy 协议

兼容命令：
- `ZERO`
- `SET_PS:<zero>,<factor>`
- `F:<freq>,I:<intensity>,E:<0|1>`（字段可部分出现）

`F/I/E` 字段说明：
- `F:` 频率
- `I:` 强度
- `E:` 启停位（`1` 启动，`0` 停止）

兼容原因：
- 旧版 App/调试工具仍使用历史文本协议。
- 固件保留兼容解析，降低现场升级切换成本。
- Legacy 启停已接入状态机联锁，避免绕过安全策略。

## 4. ACK / NACK

### 4.1 ACK
- `ACK:OK`
  - 命令执行成功。
- `ACK:CAP fw=<ver> proto=<ver>`
  - 能力查询成功返回。
- 当前包含 `stream_control_supported=1`，表示设备支持 `STREAM:SET` 显式实时流订阅；支持提示音的固件还包含 `cue_supported=1`。
- `ACK:AUDIO_CUE id=CONNECT result=ACCEPTED|DUPLICATE`
  - 兼容请求已接受或已在当前 BLE session 播放过；APP 不需要发送该命令。
- `ACK:STREAM enabled=<0|1> supported=1 rate_hz=<rate>`
  - 实时测量流订阅设置成功。
- 线上传输示例（含帧结尾）：
  - `ACK:CAP fw=SW-HUB-1.0.0 proto=1\n`
  - `ACK:OK\n`

### 4.2 NACK
- `NACK:INVALID_PARAM`
  - 参数缺失、格式错误或越界。
- `NACK:AUDIO_CUE id=CONNECT reason=BUSY_WAVE|BUSY_CUE|INVALID`（APP 的 `DISCONNECT` 还会返回 `reason=LOCAL_ONLY`）
  - 提示音请求被拒绝；不影响连接、WAVE 或安全停波主链。
- `NACK:FAULT_LOCKED`
  - 当前处于故障锁定窗口。
- 常见补充：
  - `NACK:BUSY`
  - `NACK:NOT_ARMED`
  - `NACK:UNKNOWN_CMD`
  - `NACK:UNSUPPORTED`
  - `NACK:EMPTY`
- 线上传输示例（含帧结尾）：
  - `NACK:NOT_ARMED\n`

## 5. 事件

### 5.1 `EVT:STATE`
- 格式：`EVT:STATE IDLE|ARMED|RUNNING|FAULT_STOP`
- 含义：系统主状态变化。

### 5.2 `EVT:FAULT`
- 格式：`EVT:FAULT <code>`
- 含义：故障触发，`code` 对应故障枚举（如用户离位、跌倒怀疑、传感器异常）。

### 5.3 `EVT:STABLE`
- 格式：`EVT:STABLE:<weight>`
- 含义：稳定体重判定结果。

### 5.4 `EVT:PARAM`
- 格式：`EVT:PARAM:<zero>,<factor>`
- 含义：当前校准参数上报。

### 5.5 `EVT:STREAM`
- 正式格式：
  - valid sample:
    - `EVT:STREAM seq=<n> ts_ms=<deviceMs> valid=<0|1> distance_valid=1 weight_valid=<0|1> ma12_ready=<0|1> distance=<legacyRuntimeDistance> distance_mm=<physicalMillimetres> [weight=<weightKg>] [ma12=<ma12Kg>] backend=<...>`
  - invalid sample:
    - `EVT:STREAM seq=<n> ts_ms=<deviceMs> valid=0 distance_valid=0 weight_valid=0 ma12_ready=0 reason=<READ_FAIL|DISTANCE_OUT_OF_RANGE|...> backend=<...>`
- 含义：measurement plane 的唯一正式 continuous carrier。
- 说明：
  - 只有当前 BLE session 通过 `STREAM:SET enabled=1` 订阅后，固件才通过 BLE 上行该实时流。
  - stream 订阅关闭时，固件内部测量、baseline、安全判断仍继续运行。
  - `distance` 保留旧运行时单位，用于兼容既有协议；`distance_mm` 是 ESP32 输出的统一物理毫米字段。Demo APP 只读取并记录 `distance_mm`，不按传感器类型自行换算；缺少该字段时样本视为不完整。
  - `distance_valid`、`weight_valid`、`distance_reason`、`weight_reason` 和 `backend` 是新增的分离质量字段。距离有效但体重模型未准备时，距离仍可进入 Demo 显示、采样和日志。
  - `distance / distance_mm / weight / ma12 / valid / reason / seq` 属于同一 formal sample。
  - 裸 CSV `<dist>,<weight>` 仅保留为 legacy/fallback，不再是 primary 协议的正式载体。

常见 uplink 示例（解析前原始帧）：
- `EVT:STREAM seq=42 ts_ms=1234 valid=1 distance_valid=1 weight_valid=1 ma12_ready=1 distance=1.12 distance_mm=112.25 weight=0.00 ma12=0.00 backend=LASER_485\n`
- `EVT:STREAM seq=43 ts_ms=1260 valid=0 distance_valid=0 weight_valid=0 ma12_ready=0 reason=READ_FAIL backend=LASER_485\n`
- `EVT:STABLE:65.20\n`
- `EVT:PARAM:-22.00,1.0000\n`
- `EVT:STATE RUNNING\n`
- `EVT:FAULT 2\n`

## 6. App 与固件通信流程

### 6.1 App -> Command -> ESP32

```text
App 生成命令字符串
    -> 写入 BLE RX Characteristic
    -> 固件 parseCommand
    -> CommandBus dispatch
    -> HubHandler 调用状态机/模块
    -> TX Notify ACK/NACK
```

### 6.2 ESP32 -> Event -> App

```text
模块或状态机产生事件
    -> EventBus::publish
    -> BleTransport::onEvent
    -> encodeEvent
    -> TX Notify 发送事件
    -> App 更新状态/显示数据
```

通信建议：
- App 侧为命令设置超时重试。
- 对 `EVT:STREAM` 采用节流显示，避免 UI 线程拥塞。
- 对 `FAULT_STOP` 事件使用高优先级提醒并禁止继续启动。

## 7. Android 传输重组与 MTU 说明

- Android 传输层规则：
  - 回调中收到的 notify 字节块先追加到残片缓冲区。
  - 仅当检测到 `\n` 时才切出完整逻辑行并上抛给上层。
  - 行末 `\r` 会被剥离；未完整行会保留到下一个回调继续拼接。
- MTU：
  - Android 在服务发现后会尝试请求更大 MTU（当前目标值 185）。
  - MTU 请求失败不影响连接建立，仍依赖 `\n` 分帧保证正确性。
