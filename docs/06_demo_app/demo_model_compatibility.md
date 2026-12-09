# Demo 型号设置施工蓝图

> 状态：蓝图｜1.1.5 候选已施工；已售 Base 保留数据升级和 1.1.5 现场误设后重置，待实机验收｜核对：文档自述，未逐条对照源码

文档类型：施工蓝图。
Owner：Android Demo APP 与 ESP32 固件维护者。
更新日期：2026-11-20。
真相源：本轮用户决定、固件与 Demo 源码。
证据源：本仓 `e1ebedca8d66877bd67f1fd8e188cec275864fc1`、原版归档源码与现有测试入口。
工作树：`/Volumes/MACminiSSD/SW_ESP3_Firmware_worktrees/demo-model-record-repair`。
分支：`codex/demo-model-record-repair`。

## 2026-11-20 当前施工范围

### 1. 工作人员操作和最终画面

工作人员给设备正常供电，打开 Demo 的「型号」页并连接设备。Demo 先按既有流程读型号和运行状态，再补读当前固件的显示信息。设备回读为 Base 时，型号卡片显示如下。

```text
设置型号
当前设备：Base 1.1.5-0 device_cfg
选择型号：[Base] [Plus] [Pro禁用] [Ultra禁用]
[确认] [重置设备型号]
现有操作状态／重新读取入口
```

**用户已定 UI 变化为扩展「当前设备」这一行，并在型号卡片增加「重置设备型号」。** 蓝图示例将新增按钮放在「确认」旁边。原有型号确认、激光传感器、空载距离、保护卡片及其独立按钮和排列继续使用现有交互。Plus 卡片仍在设备回读确认 Plus 后展开；Pro/Ultra 仍按现有支持范围禁用。此前讨论的统一卡片、底部共同确认、空载手工输入框已由本决定替代。型号确认与型号重置的行为见下方 4.1、4.2，设置条件见 4.1、4.2。

工作人员选中另一个型号时，这一行继续显示上次设备确认值；SET 后独立 GET 匹配，才更新型号。显示信息读取失败时，已有型号设置仍按原有门禁判断。手机直接通过 BLE 操作 ESP32。现场供电及激光接线沿用各实物条件，具体接线本轮尚未核实。

### 2. 施工前代码基线（e1ebedc）

| 项目 | 当前实现 | 本次对应工作 |
|---|---|---|
| 当前设备行 | `DeviceProfileSection` 只用 `confirmedPlatformModel` 显示型号 | 在原 Text 中增加固件版本、镜像安全版本和实际参数区 |
| 型号识别 | CAP 后紧接 GET_CONFIG；旧协议用这对请求的顺序判断兼容 | 显示查询在本次识别完成或明确失败后执行，保留既有请求顺序 |
| 设置型号 | `sendDeviceConfig` 新协议路径固定传 `SensorProfile.NONE`；只在选定值不同于当前值时写 | 1.1.5 型号修正允许未知／冲突记录按实物设置，已确认同值禁用，并同步相关存储 |
| 激光、空载 | 各自有卡片和独立写入、回读流程；空载取 ESP32 当前有效距离 | 本 UI 包沿用该行为 |
| 固件版本 | CAP 已含 `fw`；型号卡片尚无结构化版本展示 | 新增当前连接的显示状态与格式转换 |
| 安全版本 | 固件已有 DEVICE:SECURITY?，返回 app_sv、efuse_sv、floor_sv；Demo 尚无对应类型化命令与消费 | 本行的连字符后明确使用 app_sv |
| 参数区 | 固件通过 Preferences 打开 scale_cal；没有正式参数区查询回包 | 新增只读设备信息查询，从实际打开的参数存储返回名称 |
| 存储 | 产品入口仍为 1.1.4；设备配置、空载、模型仍有旧代次及绑定依赖 | 1.1.5 存储隔离作为独立固件施工包 |

依据：[卡片布局](../../tools/android_demo/app-demo/src/main/java/com/sonicwave/demo/ui/components/DeviceProfileSection.kt)、[卡片排列](../../tools/android_demo/app-demo/src/main/java/com/sonicwave/demo/ui/screens/MainScreen.kt)、[读写调度](../../tools/android_demo/app-demo/src/main/java/com/sonicwave/demo/DemoViewModel.kt)、[型号识别顺序](../../tools/android_demo/app-demo/src/main/java/com/sonicwave/demo/DeviceModelDiscovery.kt)、[安全版本查询](../../src/services/CapabilityCommandService.cpp)、[安全版本来源](../../src/core/FirmwareSecurityVersionProvider.cpp)、[当前参数存储](../../src/modules/laser/LaserModule.cpp)。

### 3. 当前设备行的显示合同

| 内容 | 显示规则与来源 |
|---|---|
| Base / Plus | 来自设备确认的型号，沿用现有 confirmedPlatformModel；选择中的型号只改变选项状态 |
| 1.1.5 | 当前连接设备报告的固件产品版本。显示时可去掉已知的 SW-ESP32- 前缀，保留原始值供日志核对 |
| -0 | 当前镜像 app_sv 的十进制数值；与芯片 efuse_sv、设备下限 floor_sv 分别处理。读失败不能补 0 |
| device_cfg | 设备实际使用的参数区，由只读接口报告。报告 scale_cal 时原样显示 scale_cal |
| 未完成或异常 | 按项显示「读取中」「读取失败」「未提供」；例如「当前设备：Base 1.1.2-读取失败 参数区未提供」 |

固件版本成功而安全版本失败时，保留已确认的版本。未获得型号时，沿用现有型号未知提示；型号失败不阻止读取版本等只读诊断信息。换设备、断线、连接代次改变时撤销本轮请求和旧显示数据，下一次连接重新读取。

**当前只读接口为 `DEVICE:INFO?`。** 成功回包示例如下。每个字段独立报告可用性。

```text
ACK:DEVICE_INFO fw=SW-ESP32-1.1.5 app_sv=0 config_ns=device_cfg model_repair=1
```

fw 来自运行镜像的产品身份，app_sv 复用 FirmwareSecurityVersionProvider 的实际读数，config_ns 来自当前参数存储 Owner 打开的分组。查询允许在配置错误时执行，读取动作与配置有效性分别处理。既有 DEVICE:SECURITY?、CAP、SNAPSHOT、WAVE 和 EVT 的字段及语义按原合同消费。

旧版明确拒绝 DEVICE:INFO? 后，Demo 用当前连接已有 CAP 的 fw，并串行查询 DEVICE:SECURITY? 取 app_sv。旧版没有参数区回报能力时显示「参数区未提供」。明确不支持与超时读取失败分别记录，通用 NACK 只在能对应当前请求时消费。避免以产品版本、广播名或手机缓存推断参数区。

连接识别完成后执行一次只读查询，失败时在本次识别结束后同样允许查询；切页和界面重绘复用本连接结果。复用现有重读入口时刷新显示信息，入口不可见时可通过重连再读。显示查询等待业务写入完成，避免插入 CAP/GET_CONFIG 或 SET/GET 事务中间；显示查询的 NACK、超时只更新显示状态，业务 ACK 仍由原有事务消费。

### 4. 已定的 1.1.5 参数隔离合同

在售设备全部为 Base。客户保留数据升级时应继续得到 Base。1.1.5 出厂或维修时，工作人员按实物设置型号；误设后由「重置设备型号」恢复 Base。1.0.0 继续先到 1.1.2；1.1.5 的直接升级来源为 1.1.2、1.1.3、1.1.4。公司固件分发、签名、Backend、Admin Web 和正式用户 APP 的升级工作由原对话负责。

| 阶段 | 参数区行为 | 应看到的结果 |
|---|---|---|
| Base 首次升到 1.1.5 | 确认新区尚无任何配置记录且读取正常时，确认旧 scale_cal/cfg_model 存在、类型正确且为 0，再复制到 device_cfg/cfg_model，持久化并回读 | Base；Plus 参数未设置 |
| 板上同时有旧 Base 和旧槽 Plus | 迁移读取合法 cfg_model=0；历史槽保留在 scale_cal | Base，历史 Plus 不参与 1.1.5 运行判断 |
| 1.1.5 日常启动、Demo 写参数 | 运行读写统一使用 device_cfg；新区已有值时优先读取新区 | 显示、执行和回读来自同一参数区 |
| 1.1.5 Plus 升到后续版本 | 后续固件继续使用 device_cfg 及相同字段含义 | 型号、激光、空载和模型完整继承 |

scale_cal 的旧参数保留。新区键缺失作为未设置，新区读失败或损坏作为错误；这些状态分别处理。新区已存在而读取异常时，工作人员使用下方型号「确认」修正，运行读取仍与旧参数隔离。旧 cfg_model 缺失、非法或为 Plus 时超出已售 Base 自动继承路线，应保留事实并由工作人员确认。新旧参数均无记录、旧命名空间不存在且镜像布局符合工厂条件时按 Base 初始化；整片擦除后的默认值验证与客户保留数据升级分别验收。

### 4.1 型号确认同时修正相关字段

**用户已定目标**为工作人员选 Base 或 Plus，直接点现有「确认」，即可保存正确型号并修正相关字段。连接设备正常、输出已停止时，旧型号冲突、旧键类型错误、激光未选择、空载异常或体重模型异常均不能阻止基本型号设置。型号读取明确失败或记录冲突时标记为未确认，允许按实物选择并确认；这种情况与重复确认已生效型号分别处理。

型号已确认且本次同步已完成时，选择与当前型号相同则禁用「确认」。点击提交后立即锁定重复提交，成功回读后仍按同值禁用。固件收到重复请求时核对已有值，一致则只回读返回结果，跳过写入。上一笔失败或中断、各型号记录尚未一致时保持未确认，按本笔目标继续恢复；任何一步与目标一致都无需重复写。

该操作复用现有型号选项和「确认」。设备输出尚未停止、存在独立安全故障、BLE 断开、其他写入在途或真实存储读写故障时仍返回相应原因。配置异常与这些执行条件分别判断，按当前故障原因解除配置依赖门禁。

| 工作人员选择并确认 | device_cfg 运行值 | scale_cal 中供原版读取的兼容记录 |
|---|---|---|
| Base | cfg_model=0；激光及测重按 Base 停用 | cfg_model=0、cfg_laser=0，cfg_slot0/1 的兼容配置保存 Base/NONE，提交标记及校验有效 |
| Plus | cfg_model=1；独立激光设置照常处理，合法且仍适用的记录保留；未选或异常时显示相应状态 | cfg_model=1、cfg_laser=1，cfg_slot0/1 的兼容配置保存 Plus，使用能核实的合法激光档案；缺失或异常时为 NONE |

这补充了此前的隔离决定。1.1.5 日常运行只消费 device_cfg；scale_cal 的型号相关键作为兼容输出同步写入。保留其中其他旧参数，写入方向从已确认的新区目标型号到旧版记录。遇到无法读取的旧空载时，旧槽可投影为 Plus/NONE，避免旧固件套用未经核实的激光校准。旧记录不再反向参与新区运行判断。两个旧配置槽均重建为同一代、同一内容的有效兼容记录。兼容代次避开旧空载记录使用的代次，防止回到旧固件时启用不匹配的称重参数。兼容槽的 schema、代次、提交标记和 CRC 沿用旧格式规则，由固件编码生成，和新区七项业务字段分别维护。

实际写入需要串行执行。先持久化并回读新区目标型号，再同步旧版记录。若后续步骤失败，报告未完成；1.1.5 根据已保存的目标型号继续修正，幂等重试。Demo 只有在新区和各项兼容记录均独立回读一致后才显示成功。失败和中断时的双区状态必须可采集。具体提交与恢复编码在 C 包落实并做切点故障注入，不能把多次 NVS 写入视为天然原子操作。

**不同版本读取正确型号的验收边界**为这次 1.1.5 设置完整成功后，分别用原版 1.1.2、1.1.3、1.1.4 读取同一型号，再回到 1.1.5 仍相同。原版 1.1.2 自身后续重新设置型号时只会写旧键；它无法同步新槽或 device_cfg。这条原包能力限制需明确保留，旧固件独立改写后的恢复由再次进入 1.1.5 型号确认完成。验收用兼容的同板固件来源，镜像安全版本与 OTA 可达性分别核实。

依据：[原版 1.1.2 读写](https://github.com/livermorerhui/SW_ESP32_firmware/blob/33213a1e30dff9361e23906da47087f90d0f7041/src/modules/laser/DeviceConfigStore.cpp)、[原版新槽与旧键核对](../../src/modules/laser/DeviceConfigStore.cpp)、[现有 Demo 按钮门禁](../../tools/android_demo/app-demo/src/main/java/com/sonicwave/demo/UiModels.kt)。

**配套版本。** 1.1.5 使用本次工作人员 Demo。旧 Demo 在 Base 切回 Plus 时固定期待激光为 NONE，如果 1.1.5 恢复了先前设置的 J100，旧 Demo 可能显示写入未确认。配套 Demo 会重新读取实际保存的激光。原版 1.1.2 至 1.1.4 的识别和设置走原协议。1.1.6 及后续维护者继续使用同一参数区、键和编码；继承验收应取一份有完整 Plus 设置的 1.1.5 数据测试。

### 4.2 重置设备型号

**用户已定按钮名为「重置设备型号」，只重置整机型号并统一为 Base。** 用户此前提出清空全部参数的选项已被本决定替代。工作人员点按钮，确认重置设备型号后，由 ESP32 执行型号修复事务，Demo 独立回读全部相关型号记录，成功后更新当前设备行及选项为 Base。

| 保存位置 | 本次修改 |
|---|---|
| device_cfg/cfg_model | 重建合法值 0，回读为 Base |
| scale_cal/cfg_model | 重建合法值 0，供原版读取 Base |
| scale_cal/cfg_laser | 设为 0，满足原版 Base 的配套检查 |
| scale_cal/cfg_slot0/1 | 重建两份有效的 Base/NONE 兼容记录，提交标记、代次和校验按原格式写入 |

device_cfg 内独立保存的 laser_model、empty_distance_mm、model_type、a/b/c，以及旧区独立空载和校准记录均保留原值。旧配置槽里的 sensor_profile 必须投影为 Base 允许的 NONE；Plus 实际激光选择继续保存在 device_cfg/laser_model。当前 Base 模式停用激光和测重，收起原有 Plus 卡片；以后确认切回 Plus 时，重新加载仍适用的原激光、空载和体重模型。仅改变整机型号不应按更换激光或重设空载处理，不能借现有统一配置转换路径清除或破坏这些数据。

型号异常、未知或记录冲突时允许重置，激光／空载／体重模型的异常不作为拒绝原因。仍核对目标设备、输出已停止、写入空闲和实际存储可写。提交期间锁定重复点击；所有型号记录已确认一致为 Base 时禁用重复重置。失败时报告未完成，按 4.1 的持久目标值恢复，全部型号回读确认后才显示成功。

本操作的断电恢复需要保留独立 Plus 参数，并在校准加载路径核对其适用性。验证包含重置前后参数内容逐项相等、断电恢复后 Base、再选 Plus 后原配置可读，以及旧版本读取器均报告 Base。

device_cfg 的业务字段为 cfg_model、laser_model、empty_distance_mm、model_type、a、b、c。model_type 默认 1，工作人员可手动选 2；默认选择与模型是否已校准分别表达。空载重量固定 0 kg，Demo 使用已确认空载点参与拟合。ref 从空载距离除以 100 得出。激光／空载／模型可以未设置，不增加 laser_revision、empty_revision 或 weight_revision 作为本方案的必填字段。

| 工作人员操作 | 1.1.5 持久化结果 |
|---|---|
| 选 Base／Plus 或重置设备型号 | `device_cfg/cfg_model` 保存 0／1。显式确认或重置也修正旧区两键和两槽 |
| 给 Plus 选激光 | `device_cfg/laser_model` 保存无、J100-485 或 CYD-IIC，编码依次为 0、1、2 |
| 台面空载，点设置并回读 | `device_cfg/empty_dist_mm` 保存毫米值及协议已使用的空载代次。0 kg 是固定参照 |
| J100-485 放已知砝码、采点、确认写入 | `device_cfg/weight_model` 一次提交类型及 a、b、c。一次模型 a=0，空载定点 c=0 |

`cfg_gen` 和写入期间的 `model_target` 由固件维护。前者让旧协议识别配置变更，后者让固件在两区写到一半断电时识别目标并继续。工作人员只操作上表业务值。明确损坏的空载记录重建时，固件切换配置代次，防止旧采样点被误用。真正的读取失败需先恢复读取。ESP-IDF 的 NVS 键长上限是 15 字符，多键操作需要应用自行恢复。[Espressif NVS](https://docs.espressif.com/projects/esp-idf/en/v4.4.7/esp32s3/api-reference/storage/nvs_flash.html)

Plus 的激光或空载变化会撤销原测重模型。只重置整机型号时，激光、空载、模型均保留。独立清除模型保留空载。Demo 从设备回读的空载距离组成零点，一次拟合再采一个非零重量，二次拟合再采两个不同的非零重量。已保存的历史点可查看，参与新拟合的点与当前设备、激光及空载设置对应。

### 5. 实施入口

| 工作 | 代码入口 |
|---|---|
| 当前镜像、实际参数区和型号诊断回包 | [固件命令服务](../../src/services/DeviceConfigCommandService.cpp)、[设备信息](../../src/services/CapabilityCommandService.cpp)、[协议](../archive/01_ble_protocol/protocol.md) |
| 当前设备行、设置与回读 | [型号卡片](../../tools/android_demo/app-demo/src/main/java/com/sonicwave/demo/ui/components/DeviceProfileSection.kt)、[Demo 维修命令](../../tools/android_demo/sonicwave-sdk/src/main/java/com/sonicwave/sdk/DeviceModelMaintenance.kt) |
| 新区和旧版型号兼容写入 | [产品配置存储](../../src/modules/laser/ProductConfigStore.cpp)、[运行态切换](../../src/modules/laser/LaserModule.cpp) |
| Plus 空载和体重拟合 | [校准会话](../../tools/android_demo/app-demo/src/main/java/com/sonicwave/demo/CalibrationSessionStore.kt)、[拟合](../../tools/android_demo/sonicwave-protocol/src/main/kotlin/com/sonicwave/protocol/CalibrationComparison.kt) |

### 6. 复核结果与现场验收

| 已核对的路径 | 主机证据 |
|---|---|
| 用户升级 Base | 模拟旧键 Base、旧键与槽同为 Base、旧 Base 与历史 Plus 槽并存。1.1.5 均从合法旧型号继承 Base；已有新区记录时不再向旧区取运行值 |
| 工厂／维修设置错误 | Plus → 重置 Base → 再选 Plus。型号事务中每次写入和提交都注入失败，再次启动恢复；旧空载与模型保持有效的适用边界。重复确认已同步的同一型号，存储写次数为零 |
| 跨版读取 | 用测试板保存的 NVS 和 Espressif 4.4.7 的真实 NVS 实现在电脑上回放，分别设为 Base 和 Plus；重开分区，三个归档固件的读取代码共六次全部得到目标型号 |
| Android 交互 | 四个模块的 204 项 JVM 测试通过，覆盖旧版发现顺序、型号冲突、单次确认、独立 GET、旧连接回包、损坏与读取失败、空载点及采样适用性 |

本地候选 `SW-ESP32-1.1.5 / u115-fd1d22535872`，统一环境 `esp32s3_unified`，应用镜像 SHA-256 为 `65bf87c0835a9e8fb37d0e7a4e40dd5607893f77070393ba9357097389fd32e0`。硬件验收须记录实际设备回复及对应镜像。[构建凭据](../../.pio/build/esp32s3_unified/product_build.json)、[断电切点测试](../../tools/tests/product_config_store_test.cpp)、[原版读取回放](../../tools/test_archived_model_readers.py)

**两项现场验收。** ① 分别从 1.1.2、1.1.3、1.1.4 的正常在售 Base 保留数据升级，首次启动、断电重连均为 Base。② 在运行 1.1.5 的测试机上模拟产线误设为 Plus，保存一套已知激光、空载和校准值。点「重置设备型号」并回读，再断电重连，检查型号均为 Base；按实物切回 Plus 后核对原值。另在实际升级到 Plus 的设备上验证工作人员主动确认 Plus 的正向流程。

**历史测试资料。** 原版 1.1.4 冲突来自测试板使用历史，仅用于离线复现和兼容回归。该样板已擦空重烧 1.1.3。普通 APP 的更新入口要求协议已就绪；给这块原版测试板增设升级入口不在本次销售功能验收范围内。[故障数据](/Volumes/MACminiSSD/SW/.artifacts/ble-post-ota-diagnostics/20261118-114-9vjpq5w1/诊断摘要.md)、[原版读取器回归](../../tools/test_archived_model_readers.py)

**真机准备。** 从本工作树的 `tools/android_demo` 用 Android Studio Run 更新工作人员 Demo。验证旧版兼容读取时保留原设备固件。验证新增维修功能时需保留 NVS 装入对应的受信 1.1.5 镜像。配置阶段手机和 ESP32 直接通过蓝牙交互，无需清理 APP 数据、登录、重启手机、访问服务器或更换网络。写入回读后重启 ESP32、重新连接同一台设备。升级包获取条件由升级入口提供。

**采集命令。** 在 Mac 上使用已有采集器，手机须可经 ADB 采集。以下记录免 USB 维修过程，ESP32 使用独立供电。结束后核对手机日志里设备回传的型号记录、提交前后激光与校准值及重启后独立读数。需要另一份串口观测时在单独的台架复测中启用串口，并标明这是另一轮。

```sh
cd /Volumes/MACminiSSD/SW
scripts/device_test_capture.sh start --profile esp32_base --app-package com.sonicwave.demo --mode manual --strategy ESP32_RUNTIME --scenario demo_model_repair_115 --backend-mode skip --esp32-mode skip --full-logcat
scripts/device_test_capture.sh mark --note "按实物设置或重置，已见设备独立回读"
scripts/device_test_capture.sh mark --note "ESP32 已重新上电，Demo 已重连同一设备"
scripts/device_test_capture.sh stop --result observe --summary "等待核对型号、新旧记录与 Plus 参数"
```

依据：[现有回归测试](../../tools/android_demo/app-demo/src/test/java/com/sonicwave/demo/DeviceModelDiscoveryTest.kt)、[配置事务回归](../../tools/android_demo/app-demo/src/test/java/com/sonicwave/demo/ProfileDeviceTransactionsTest.kt)、[协议回归](../../tools/android_demo/sonicwave-protocol/src/test/kotlin/com/sonicwave/protocol/ProtocolCodecTest.kt)、[BLE 冻结清单](../01_ble_protocol/esp32_ble_safe_refactor_freeze_checklist.md)、[Espressif NVS](https://docs.espressif.com/projects/esp-idf/en/v4.4.7/esp32s3/api-reference/storage/nvs_flash.html)、[Android BLE 数据收发](https://developer.android.com/develop/connectivity/bluetooth/ble/transfer-ble-data)。

## 2026-11-18 已实现基线与早期讨论留档

以下记录保留当时方案和证据。当前 UI 范围及 1.1.5 参数区决定以本文上方 2026-11-20 节为准。

2026-11-18。用户已确认目标：工作人员用同一个 Demo 连接 1.0.0、1.1.0、1.1.1、1.1.2、1.1.3 或 1.1.4，设备空闲时可以切换 Base 和 Plus，确认后的 Plus 显示该设备支持的设置。手机直接通过蓝牙操作 ESP32。

## 工作人员看到什么

1. 连上设备，读取当前型号和运行状态。如果当前已经是 Plus，直接显示可用的 Plus 设置。
2. 选另一型号只是选中。点「确认」才写设备。写入期间显示原来已确认的型号，锁定重复操作。
3. ESP32 执行，Demo 在同一次连接重新读取设备的实际值。与请求一致才报成功。确认 Base 后收起 Plus 参数，确认 Plus 后逐项开放。
4. 老版可调摔倒停波、律动离开保护，保护开关还要求激光可用。支持新版配置的 Plus 可单独选择实际安装的激光型号。确认激光型号、有有效实测距离后才允许设置空载距离。
5. 超时显示重读入口和原因，等待说明随当前步骤结束。重读只发查询。已有型号但缺运行状态时，仅重读运行状态。断线和换机撤销上一台的回包和待办操作。

## 2026-11-20 型号记录查看与修复

早期讨论留档。四例逐版升降级与 USB 选项记录当时讨论；后续用户已收敛为在售 Base 升到 1.1.5、旧区保留隔离、新版本共用 device_cfg，见本文顶部当前施工范围。下文 USB 路线不作为本次蓝牙施工入口。

工作人员打开 Demo 型号页，查看设备实际保存的「旧格式型号」和「新格式型号」。新格式显示最新一条已生效记录的型号。读取方确认设备上没有该记录时显示「无」。固件不提供读取能力时显示「当前固件不支持读取」，断线或读取失败时显示「读取失败，请重试」。

下表是本次新增的验收目标。表中「退回 1.1.2」指保留设备配置的普通刷机。整片擦除会清掉原来的记录。

| 原记录 | 工作人员操作 | 期望回读 |
|---|---|---|
| 原生 1.1.2，旧 Base、新无 | 选择 Plus 并确认 | 旧 Plus、新无 |
| 1.1.2 只有旧 Base | 升到使用新格式的固件，查看型号，再设为 Plus | 首次查看为旧 Base、新 Base；保存后为旧 Plus、新 Plus |
| 1.1.3 已存旧 Plus、新 Plus | 保留配置退回 1.1.2，查看型号，再设为 Base | 首次查看为旧 Plus、新 Plus；保存后为旧 Base、新 Base |
| 1.1.4 旧 Base、新 Plus | 查看冲突，按设备实际型号选择「统一为 Base」或「统一为 Plus」 | 两项都是选定的值；重启后回读仍一致 |

**已发布固件的限制。** 1.1.2 向手机返回正在使用的型号，只会写旧格式。即使板上留有新记录，原包的蓝牙接口也无法分别读出两份。1.1.3 和 1.1.4 首次加载有效旧记录时直接沿用；空板首次启动才主动写入两份 Base。发现两份型号冲突时，两版的普通配置查询和修改都会拒绝。[1.1.2 的读写实现](https://github.com/livermorerhui/SW_ESP32_firmware/blob/33213a1e30dff9361e23906da47087f90d0f7041/src/modules/laser/DeviceConfigStore.cpp) · [初始化](../../src/modules/laser/LaserModule.cpp) · [型号读取与保存](../../src/modules/laser/DeviceConfigStore.cpp) · [蓝牙回包](../../src/services/DeviceConfigCommandService.cpp)

**维修操作。** 打开页面只读取。选定型号并确认后，由维修入口按本次读到的记录执行写入，再独立读取两项；读回与所选值一致才显示成功。新格式原本不存在的旧机保留旧格式。正式引入新格式时，需要把已保存的合法旧型号写入新格式，并在首次展示前核实。配置已冲突时，仍允许工作人员明确选定型号。修复要保留同板其他配置，沿用设备空闲及正常运行保护。验收覆盖两种修复方向、断电后重试及重启后的读回。

**实施状态。** 已核对归档源码。现有 USB 维护程序能补齐旧字段，遇到已存在的相反型号会拒绝写入。原包设备采用 USB 维修，或安装可通过蓝牙维修的新构建，将决定开发和验收入口。后一种方案的真机记录应注明实际运行的新构建。实机数据变更、固件发布和四例验收分别记录。[旧设备维护程序](../../test_firmware/e8_legacy_config_bridge/main.cpp)

## 型号页的判断顺序

```text
手机连接 ESP32
├─ 读取型号和状态成功
│  ├─ 选择另一型号 → 点「确认」 → ESP32 保存 → Demo 重新读取
│  │  ├─ 与选择一致 → 显示新型号
│  │  └─ 不一致或未读到 → 提示原因，只重读，不重复写
│  └─ 已确认的型号
│     ├─ Base → 收起 Plus 参数
│     └─ Plus → 显示本机支持的设置，激光可用时可设置保护
└─ 读取失败 → 显示原因和重读按钮
```

## 三轮复核与施工决定

| 核对对象 | 发现 | 落地方式 |
|---|---|---|
| 现场和旧固件 | 11 月 18 日修复前，手机收到 1.0.0 / ota-test-a 的 CAP，报告 Plus，随后收到 INVALID_PARAM。界面「确认」禁用。旧固件支持携带型号与激光安装标记的 SET，保护开关也有独立命令。紧凑 SNAPSHOT 可能没有型号。 | 旧协议按同连接 CAP 的合法型号与对应激光安装位确认基本型号。SET 后重新发 CAP，核对实际型号和激光位。激光健康由设备实时状态决定。|
| 版本与协议 | 已查的 1.0.0 测试镜像及 1.1.0～1.1.2 归档支持旧写法。1.1.3、1.1.4 正式归档支持新版配置。老新均可报 proto=2，且有同版本同 build 的测试构建。 | 以实际只读配置查询的结果区分协议。新版成功配置回复走身份及配置核对。同一 SonicWave 板在本轮查询明确返回旧版拒绝、且没有其他命令插入时，走旧路径。版本号和构建号只用于验收记录。首次无回应、新版报告配置出错或错误归属不清时，只允许重读。|
| APP 状态与回包 | 现状把旧写入放在正式身份与配置代次的门槛之后，CAP 键转为大写但旧分支读小写。普通 ACK 可提前结束旧写入。晚到回复、写入中的卡片和跨连接回调影响页面。 | 连接探测、基本型号和新版完整配置分开。ViewModel 调度请求，协议解析器解码，页面只展示和提交意图。UI 和提交函数共用可写条件。一次只做一笔型号写入，按当前连接绑定读回。普通 ACK 不报告成功。|

仅修改 Demo。ESP32 负责保存型号、保护与开始就绪，沿用既有命令。旧版写入不产生新版配置代次、传感器档案、身份或校准历史。读到配置错误的新版设备不得转用旧写法。型号与激光型号只允许在 IDLE / ARMED 且相关操作空闲时提交。运行、故障、状态未知和写入中会锁住型号确认按钮。

## 验证

- 自动检查旧查询被明确拒绝、新查询成功、迟到回复、超时、换机、配置出错与读重试。
- 型号覆盖 Base → Plus → Base、同型号、选择未提交、普通 ACK、读回相反值、写入失败和断线。保护覆盖激光可用或不可用，验证旧 Plus 与新 Plus 的参数范围。
- 本轮以 1.0.0 的用户实测和六个目标版本的协议复核收口。旧版存储函数未检查每次写入返回值，断电保存需要单独的证据。
- 本文末尾记录修复后的用户反馈。下文留存的 1.0.0 双端日志来自修复前。

## 参考资料

- [Demo 连接与型号写入](../../tools/android_demo/app-demo/src/main/java/com/sonicwave/demo/DemoViewModel.kt)、[协议编码](../../tools/android_demo/sonicwave-protocol/src/main/kotlin/com/sonicwave/protocol/ProtocolCodec.kt)
- [1.0.0 测试镜像源码](https://github.com/livermorerhui/SW_ESP32_firmware/blob/a00495b3d7b311fe65bda213294beb991bec02ee/src/core/ProtocolCodec.h)、[1.1.2 归档源码](https://github.com/livermorerhui/SW_ESP32_firmware/blob/33213a1e30dff9361e23906da47087f90d0f7041/src/main.cpp)、[当前固件的配置执行与回包](../../src/services/DeviceConfigCommandService.cpp)
- [新版配置解码规则](../../src/core/CommandDecoder.cpp)、[1.1.3 归档源码](https://github.com/livermorerhui/SW_ESP32_firmware/tree/aa36ca7d1eab03ba1189b8b58027d618eaa7ecfa/src)、[1.1.4 归档源码](https://github.com/livermorerhui/SW_ESP32_firmware/tree/aebdb1039583e33a8707d6a2c33e6a41467bdd5e/src)
- [设备版本台账](https://github.com/livermorerhui/SW-Co-development/blob/main/docs/system/firmware-release/esp32-firmware-version-ledger.json)、[1.0.0 两种测试镜像](https://github.com/livermorerhui/SW-Co-development/blob/main/firmware-history/esp32-test-fixtures/README.md)
- [Android 官方 BLE 数据收发](https://developer.android.com/develop/connectivity/bluetooth/ble/transfer-ble-data)、[Android 官方 UI 状态与单向数据流](https://developer.android.com/topic/architecture/ui-layer)

## 真机验收与日志（供后续复用）

**准备**　Android Studio 打开本次工作树的 `tools/android_demo`，选择 `app-demo` 并点 Run 更新手机上的 Demo。首次用当前 1.0.0 设备。无需重新烧录、重启、清 APP 数据、登录、连接服务器或更换网络。验证掉电保存时，再单独重启 ESP32。

**工作人员操作**　若当前是 Plus，先切 Base 并确认，检查 Plus 参数收起。再切 Plus 并确认，检查参数出现。若当前是 Base，反过来。激光可用时，先设一个保护开关，等设备回复后再设另一个。若设备报告激光不可用，记录页面原因。支持激光型号的版本另验激光型号和空载距离。激光状态缺失时可以单独重读运行状态。断开重连后应显示设备保存的值。运行期间禁止改型号。

**采集**　AI 在 Run 更新后、手机重连之前启动项目已有的双端采集。结果按实际观察填写，核对 Demo 收发、串口执行与屏幕。当串口不包含逐条命令时，记录其能证明的设备状态。每次只标记实际操作的版本和功能。

```sh
cd /Volumes/MACminiSSD/SW
scripts/esp32_demo_start_ready_acceptance_capture.sh start --no-clear-logcat --logcat-transport stream
scripts/esp32_demo_start_ready_acceptance_capture.sh mark --note "ACCEPT_CONNECTED"
# 型号回读和参数操作后，按实际观察添加 mark。
scripts/esp32_demo_start_ready_acceptance_capture.sh stop --result observe --summary "本轮型号和参数操作已结束，待核对双端日志"
```

修复前 1.0.0 证据位于 SW 的 `.artifacts/device-test-captures/20261118_023608__HUAWEI_LIO-AL00__esp32_plus_normal__ESP32-1.0.0__manual__ESP32_RUNTIME__demo_start_ready_acceptance`。其中 `android_logcat_focus.log` 第 291、293 行是能力回复与拒绝，`model_page_observed.txt` 第 5～7 行是按钮和两句提示。当轮缺少相应的 TX 原始行，具体旧命令拒绝路径以源码为据。

## 施工结果与质量复查（2026-11-18）

- **已完成**　改动位于 Android Demo。用「实际发出的查询 + 同一次蓝牙连接」选择协议。新旧型号写入分别走原有固件命令，页面保留上次确认的型号，收到新读回后才切换。旧 Plus 未报告保护开关值时，工作人员可直接选「开启」或「关闭」。已确认但缺设备状态时可重新读取。
- **主机测试**　Demo 124 项、协议解析 42 项、SDK 14 项、蓝牙传输 8 项，共 188 项通过，无跳过。六个目标版本按归档协议做模拟回包。覆盖重复确认、设备拒绝、读回不符、断线换机、通知分片和乱序风险，以及先于 Android 写入回调到达的有效设备回复。回归入口见[型号识别](../../tools/android_demo/app-demo/src/test/java/com/sonicwave/demo/DeviceModelDiscoveryTest.kt)、[页面和开关](../../tools/android_demo/app-demo/src/test/java/com/sonicwave/demo/DemoStartReadyRegressionTest.kt)、[配置和运行状态读回](../../tools/android_demo/app-demo/src/test/java/com/sonicwave/demo/ProfileDeviceTransactionsTest.kt)、[旧协议写入](../../tools/android_demo/sonicwave-sdk/src/test/java/com/sonicwave/sdk/LegacyPlatformModelTest.kt)、[蓝牙回包顺序](../../tools/android_demo/sonicwave-transport/src/test/java/com/sonicwave/transport/NotifyLineQueueTest.kt)。
- **代码质量**　逐项对比施工基线 `8b251f4d` 的 Android Lint。原来有 6 项错误、199 项警告，本次剩 3 项错误、198 项警告，无新增。剩余 3 项均在原有日志或采样导出功能，使用了 Android 10 才有的下载接口，项目最低支持 Android 8。整项目 Lint 仍报错。`git diff --check` 通过。
- **用户实测**　用户通过 Android Studio Run 更新 Demo，在手头 1.0.0 上确认连接正常，Plus → Base 和 Base → Plus 均成功。实测时工程位于提交 `889e6f5`。当次手机日志和串口未留下可核对的写入回包。Plus 保护参数、重连及断电保存没有本次独立真机结果。
- **验收范围**　按用户决定，1.1.0、1.1.1、1.1.2、1.1.3、1.1.4 以归档协议和主机回归核对，本轮不安排逐版真机测试。
- **合并复核**　摔倒停波和离开保护曾只核对当前连接，同一连接中已经收到、延后处理的旧回复可能更新开关。两种开关现在只接收带有本次发包记录的回复，页面在确认后才更新。新增三项自动测试覆盖两种开关的旧回复、当前拒绝和超时，合并候选共 191 项主机测试通过。[保护开关回归](../../tools/android_demo/sonicwave-sdk/src/test/java/com/sonicwave/sdk/ProtectionCommandRepliesTest.kt)

在本工程的 `tools/android_demo` 目录用 JDK 17 可重复主机检查。

```sh
./gradlew :app-demo:testDebugUnitTest :sonicwave-protocol:test :sonicwave-sdk:testDebugUnitTest :sonicwave-transport:testDebugUnitTest
./gradlew :app-demo:lintDebug
```
