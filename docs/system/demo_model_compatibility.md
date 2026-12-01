# Demo 型号设置施工蓝图

> 状态：当前参考（2026-12-01 文档整理补标，依据文档自述与最后修改日期；未逐条对照源码）

2026-11-18。用户已确认目标：工作人员用同一个 Demo 连接 1.0.0、1.1.0、1.1.1、1.1.2、1.1.3 或 1.1.4，设备空闲时可以切换 Base 和 Plus，确认后的 Plus 显示该设备支持的设置。手机直接通过蓝牙操作 ESP32。

## 工作人员看到什么

1. 连上设备，读取当前型号和运行状态。如果当前已经是 Plus，直接显示可用的 Plus 设置。
2. 选另一型号只是选中。点「确认」才写设备。写入期间显示原来已确认的型号，锁定重复操作。
3. ESP32 执行，Demo 在同一次连接重新读取设备的实际值。与请求一致才报成功。确认 Base 后收起 Plus 参数，确认 Plus 后逐项开放。
4. 老版可调摔倒停波、律动离开保护，保护开关还要求激光可用。支持新版配置的 Plus 可单独选择实际安装的激光型号。确认激光型号、有有效实测距离后才允许设置空载距离。
5. 超时显示重读入口和原因，等待说明随当前步骤结束。重读只发查询。已有型号但缺运行状态时，仅重读运行状态。断线和换机撤销上一台的回包和待办操作。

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
