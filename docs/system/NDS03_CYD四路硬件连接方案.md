# 四路 CYD3S1612-IIC 硬件连接方案

> 状态：讨论方案；未实施，未完成硬件验收（2026-12-01 文档整理补标，依据文档自述与最后修改日期；未逐条对照源码）

日期：2026-11-07
目标平台：ESP32-S3-N16R8。
推荐方案：ESP32-S3 + TCA9548A + 4 个 CYD3S1612-IIC。

## 1. 推荐硬件数量

| 硬件 | 数量 | 说明 |
|---|---:|---|
| ESP32-S3-N16R8 | 1 | 主控和 I²C 主机 |
| TCA9548A | 1 | 四路 I²C 通道隔离，解决同地址冲突 |
| CYD3S1612-IIC | 4 | 四路测距 |
| 3.3 V 稳压电源 | 1 套 | 给 ESP32、TCA 和四个 CYD 供电 |
| SDA/SCL 上拉电阻 | 按模块设计 | 主总线和下游总线按电容配置 |
| CYD 连接线 | 4 组 | 每个 CYD 使用 V、G、C、D |
| 固定支架 | 1 套 | 保持四路相对位置和角度 |

## 2. 主总线连接

当前固件使用：

- ESP32 GPIO16：SDA
- ESP32 GPIO15：SCL

连接关系：

```text
ESP32 GPIO16 SDA ── TCA9548A 主 SDA
ESP32 GPIO15 SCL ── TCA9548A 主 SCL
ESP32 3.3V       ── TCA9548A VCC
ESP32 GND        ── TCA9548A GND
```

ESP32 数据通信只占用两个 GPIO。ESP32-S3 芯片有两个 I²C 控制器，但第一版不需要启用第二个控制器。

## 3. 下游通道连接

```text
TCA9548A 通道 0 ── CYD1
TCA9548A 通道 1 ── CYD2
TCA9548A 通道 2 ── CYD3
TCA9548A 通道 3 ── CYD4
```

每个 CYD 只有四根外部线：

```text
CYD V ── 3.3V
CYD G ── GND
CYD C ── 对应通道 SCL
CYD D ── 对应通道 SDA
```

四个 CYD 可以全部保持默认 7 位地址 `0x30`，因为 TCA9548A 每次只打开一个下游通道。

## 4. 软件读取流程

```text
选择 TCA 通道 0 → 读取 CYD1 的 0x01、0x02
选择 TCA 通道 1 → 读取 CYD2 的 0x01、0x02
选择 TCA 通道 2 → 读取 CYD3 的 0x01、0x02
选择 TCA 通道 3 → 读取 CYD4 的 0x01、0x02
```

TCA9548A 选择的是硬件下游通道，不是让 ESP32 轮换 SDA/SCL 引脚。

## 5. GPIO1 和中断边界

CYD3S1612-IIC 模组没有把 NDS03 裸芯片的 GPIO1 引出。因此本方案：

- 不连接 GPIO1。
- 不使用数据就绪中断。
- 第一版由 ESP32 轮询四个 TCA 下游通道。
- 不额外占用四个 ESP32 GPIO。

“中断”指传感器主动通知主控有新数据。CYD 模组没有这个外部引脚，所以不能按裸 NDS03 方案使用。

## 6. 地址方案对比

### 方案 A：TCA9548A 隔离

- 四个 CYD 都使用 `0x30`。
- 使用一颗 TCA9548A。
- 不依赖地址掉电保存。
- 推荐作为第一版。

### 方案 B：直接并联和改地址

```text
ESP32 SDA ── 四个 CYD SDA
ESP32 SCL ── 四个 CYD SCL
```

前提是四个 CYD 必须稳定使用不同地址。公开手册只明确展示 `0x30 → 0x31`，没有明确证明 `0x32`、`0x33` 和掉电保持。因此暂不作为已确认方案。

### 方案 C：ESP32 两个 I²C 控制器

```text
I2C0 → CYD1、CYD2
I2C1 → CYD3、CYD4
```

仍然需要每组内地址不同，不能自动解决两个 `0x30` 的冲突。第一版不采用。

## 7. 公开器件资料依据

- TI TCA9548A 是 1-to-8 I²C 开关，官方应用包含多个相同地址的 I²C 设备。[TI 数据手册](https://www.ti.com/lit/ds/symlink/tca9548a.pdf)
- ESP32-S3 有两个 I²C 控制器，I²C 信号可通过 GPIO Matrix 映射到可用 GPIO。[Espressif I²C 文档](https://docs.espressif.com/projects/esp-idf/en/v5.4/esp32s3/api-reference/peripherals/i2c.html)、[Espressif GPIO Matrix 文档](https://docs.espressif.com/projects/esp-hardware-design-guidelines/en/latest/esp32s3/schematic-checklist.html)
