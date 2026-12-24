# Demo APP 研发模式与采样施工蓝图

> 状态：已施工、未真机验证｜2026-12-24｜分支 `feat/demo-research-mode`｜核对：对照当前源码写成，主机测试通过；真机和采集证据都还没有

范围：只改 `tools/android_demo/app-demo`。
不包含：固件 `src/`、协议模块、SW 仓；新激光型号的判断逻辑（要先有采集数据才能定）。

## 1. 为什么做

Demo 是调试 ESP32（尤其 Plus）的工具。调试新激光型号时要能不受保护逻辑限制地出波、采数据、打标签，之后再用数据去设计判断功能。

## 2. 研发模式

用户已定目标：一键让设备“不等站稳就能开始”，并且随时看得出保护是关着的。

代码已证实的固件事实：

- 摔倒停波和离开保护都关闭、配置有效、激光可用时，固件直接判就绪，不再要求基线。见 `src/core/RuntimeProtectionPolicy.cpp` 的 `noProtectionBaselineRequired`。J100 和 CYD 都适用。
- CYD 只要开着任一保护就不能开始，因为它的保护判断尚未验收。见 `src/modules/laser/LaserModule.cpp` 的 `protectedStartPolicyAvailable`。
- 两个开关只存在内存里，设备重启后恢复默认开启；蓝牙断线不会恢复。

Demo 的做法：

```text
点“进入研发模式” → 确认框
  → SAFETY:LEAVE_PROTECTION enabled=0  （等 ACK）
  → DEBUG:FALL_STOP enabled=0          （等 ACK）
  → CAP? 回读两个开关
  → 回读都为关：显示“已开启”，所有页面顶部出现红色提示条
```

- 研发模式不是 APP 自己记的状态，而是由设备回读的两个开关推导出来的。只关了一项时显示“部分关闭”。
- Demo 不在本地绕过任何门禁，开始按钮仍只看设备的 `start_ready`。
- 出波中、断连、非 Plus、激光不可用、固件不支持离开保护开关时，不能切换，并显示原因。
- 状态推导在 `ResearchModeState.kt`，写入顺序在 `DemoViewModel.setResearchModeEnabled`，界面在 `ui/components/ResearchModeSection.kt`。

## 3. 采样

- 采样频率可选 10 Hz 或 20 Hz，默认 10 Hz。切换时重发 `STREAM:SET`，以 `ACK:STREAM` 为准。采样或录制进行中不能切换。
- 待验证：选 20 Hz 时设备实际每秒能发多少行。固件按激光读数节拍发送（J100 每 20 ms 读一次，CYD 每 33 ms 读一次），实际行数要以真机采集为准。
- 标签新增：主标签“未律动”，子标签“空载”“站稳”。
- 页面去掉了“采样模式”开关（`DEBUG:MOTION_SAMPLING`）。固件收到后只存一个标记，没有任何作用。协议模块里的命令定义没有动。
- 导出的会话 JSON 新增四个字段；CSV 的列没有变：

| 字段 | 含义 | 没有数据时 |
| --- | --- | --- |
| `leave_protection_enabled` | 开始采样时设备回读的离开保护开关 | `null` |
| `research_mode_active` | 开始采样时两项保护是否都已关闭 | `null`（开关状态未知） |
| `sensor_profile` | 设备回读的激光型号 | `null` |
| `stream_rate_hz` | 已被设备确认的订阅频率 | `null`（订阅未确认） |

## 4. 页面

| 标签页 | 内容 |
| --- | --- |
| 设置（原“型号”） | 连接、Base / Plus、激光型号、空载距离 |
| 校准 | 体重校准 |
| 研发（原“采样”） | 研发模式卡片 → 摔倒停波 / 离开保护开关（仅 Plus）→ 采样与导出 |
| 运行、日志 | 不变 |

底部的频率 / 强度栏没有改。

## 5. 显示

- 开始按钮不可用时，底部栏说出原因，例如“需要有人在平台上站稳后才能开始”“这种激光的保护判断尚未验收，请到‘研发’页进入研发模式”。只用 Demo 实际收到的事实；设备没给原因时写“设备未就绪，未给出原因”。仅用于显示，不参与门禁。见 `StartNotReadyReason.kt`。
- 连接时的 `SNAPSHOT` 不带“是否有人”字段，所以“没人”和“还没站稳”合并成一句，不分开猜。
- 保护开关状态只显示四种：已开启、已关闭、切换中、未知。
- 统一叫法：摔倒停波、离开保护、主协议、实时数据。
- 删除了 157 条没有任何引用的文案（单独一个提交）。

## 6. 没做的

- 页面里写死在 Kotlin 源码中的中文没有搬进资源文件。
- 体重模型 a/b/c 与 ref/c0..c2 两套命名没有统一。
- 摔倒停波、离开保护、研发模式三处写入流程没有抽成公共函数。原因：另有两条未合并的 Demo 分支大幅改动 `DemoViewModel.kt`，抽取会放大冲突。
- 高于 20 Hz 的采集、固件侧的判断参数热调，都需要改固件，本轮不做。

## 7. 验证状态

- 主机测试：`tools/android_demo` 下 `./gradlew :app-demo:testDebugUnitTest :sonicwave-sdk:testDebugUnitTest :sonicwave-protocol:test :app-demo:assembleDebug` 通过；`app-demo` 147 项，无失败、无跳过。
- 真机：未做。
- 采集：未做。

真机要看的点：

1. Plus + J100：进入研发模式后空台能否开始出波；退出后是否恢复“需站稳”。
2. Plus + CYD：保护开着时底部栏是否提示去研发页；进入研发模式后能否开始。
3. 重启设备后红色提示条是否消失、两个开关是否回到开启。
4. 10 Hz 与 20 Hz 下导出文件的实际每秒行数。
5. 导出 JSON 的四个新字段是否与设备状态一致。
