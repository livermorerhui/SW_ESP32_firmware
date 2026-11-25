# 产品构建与工厂导出

2026 年 10 月，用户确认工厂 1.1.3 通过 APP 升至 1.1.4。发布归档的构建号为 `u114-a15d71403ddb`。两版当时的构建输入只差 `firmware_release.json`。原工厂 1.1.3 可通过已归档的工厂 ZIP 复现。[该次升级验证](https://github.com/livermorerhui/SW-Co-development/blob/main/docs/system/firmware-release/esp32-113-to-114-factory-ota-validation.md)

## 产品线边界（2026-11-25）

本说明当前默认构建入口对应现有非授权统一版：一个产品固件同时支持 Base 和 Plus，空白板默认为 Base，型号和 Plus 参数由 Demo APP 设置。该产品线继续沿用原来的固件名称、版本号和升级路径。

未来授权产品不改变这条在售路线。授权 Base 和授权 Plus 使用新的产品命名和独立构建目标，分别发布、分别升级；`esp32s3_auth_test` 仅是 TEST 验证环境，不能作为授权生产或工厂镜像。授权生产构建入口、正式信任锚和对应构建身份需在授权发布蓝图中另行冻结。

## 操作顺序

1. VSCode 打开固件仓 `main`，使用默认 `esp32s3_unified` 环境。产品版本、板型及构建环境以 [`firmware_release.json`](../../firmware_release.json) 为准。
2. Build/Upload 读取当前源码与固定构建配置，生成 `u<去掉点的版本数字>-<源码摘要前12位>` 构建号。例如 1.1.4 使用 `u114-` 前缀。文档或 Git 提交号变化不改构建号；源码、版本文件、CMake、平台配置、引脚或分区变化会改构建号。
3. 构建入口把版本、构建号、UNIFIED 后端选择写入构建目录中的生成头；`src/CMakeLists.txt` 强制让每个应用编译单元包含它。根 CMake 也使用同一产品版本设置 ESP-IDF app descriptor。
4. 构建成功后，检查实际 component 编译命令、当前源码清单、实际 SDK 配置和镜像内身份，生成 `.pio/build/esp32s3_unified/product_build.json`。
5. 用户在对应硬件上验收此候选；验收记录必须绑定构建号和应用 SHA-256。
6. SW 仓的工厂导出器读取这份凭据并原样复制四个镜像。OTA 入口复用同一个 `firmware.bin`；工厂包和 OTA 不再各自重编译。

默认 Upload 始终构建当前工作区，不能自动知道用户是否验收过新改动。要称为“最新验证过的固件”，必须同时具有构建凭据与对应二进制的验收记录。

## 唯一入口和校验

```bash
# 构建（VSCode Build/Upload 使用同一默认环境）
~/.platformio/penv/bin/pio run

# 查看当前源码应生成的产品身份，不触发构建
python3 tools/product_build_contract.py --identity-only

# 核对已经完成的产品构建，不重编译、不烧录
python3 tools/product_build_contract.py
```

正式导出和 OTA 打包使用 SW 仓的 `scripts/ota/` 工具，合同见
[`esp32-unified-upload-factory-contract.md`](https://github.com/livermorerhui/SW-Co-development/blob/main/docs/system/firmware-release/esp32-unified-upload-factory-contract.md)。

Windows 工厂操作使用同一四镜像的预配置图形包：软件、固件路径和地址已放好，操作员按包内说明选芯片/接口/COM 后点 START，不重新编译。入口见 [Windows 包合同](https://github.com/livermorerhui/SW-Co-development/blob/main/docs/system/firmware-release/esp32-windows-factory-package.md)及[工厂操作说明](https://github.com/livermorerhui/SW-Co-development/blob/main/docs/system/firmware-release/esp32-factory-flashing-operator-guide.md)。图形工具不提供原脚本的旧分区/目标容量预检，限指定 N16R8 空白板或工程人员已确认兼容的板；软件包装修订不改变固件版本或构建号。

早期工厂 `SW-ESP32-1.1.3 / u113-77d0f0df57ec` 的镜像检查、Windows 首件与后续 OTA 按设备和构建分别登记。工厂证据见 [交付凭据](https://github.com/livermorerhui/SW-Co-development/blob/main/docs/system/firmware-release/esp32-1.1.3-unified-delivery-evidence.json)及 [Windows 包凭据](https://github.com/livermorerhui/SW-Co-development/blob/main/docs/system/firmware-release/esp32-windows-factory-evidence.json)，后续维护从 [统一维护入口](esp32_demo_release_maintenance.md)开始。

旧 `.github/workflows/release.yml` 已删除：它曾取任意找到的 `firmware.bin`，再用 Git tag/SHA 填清单，未证明清单身份与应用身份相同。GitHub tag 不再自动生成另一种发布包。

`product_build.json` 记录 schema、版本、构建号、环境、板型、构建校验时源码提交、全部仓内构建输入摘要、实际 SDK 配置摘要，以及 `firmware.bin / bootloader.bin / partitions.bin / ota_data_initial.bin` 的 SHA-256 与长度。构建校验提交与导出提交可能因纯文档提交不同，源码内容摘要必须一致。

固定 SDK 配置从已提交的 `sdkconfig.esp32s3` 复制到构建目录；忽略文件 `sdkconfig.esp32s3_unified` 不再决定产品配置。这里归档的 1.1.3、1.1.4 兼容构建开启 rollback、关闭硬件 anti-rollback，镜像安全版本为 0。新版本从本次镜像及其构建配置核对实际值。关闭编译日期时间嵌入，避免同源码重编译仅因时钟变化产生新镜像；这不是对任意机器/工具链完全字节重现的承诺。

## 公司固件发布交接

1. 固件维护者在保留了产品构建的固件仓根目录运行上面的校验。向 SW 制包人员交接该次构建的原始 `firmware.bin`、同次 `product_build.json`、所需构建配置及按构建号和 SHA-256 对应的设备验收记录。
2. 制包人员在 SW 仓登记版本，使用已验镜像按实际安全版本签名，归档整包。普通新版使用公司正式渠道 `stable`。历史已发版本修复下载地址时，按手册中的历史 HTTPS 修复流程保留既有签名原件和固件字节。
3. 发布人在 M4 的 SW 发布分支运行 `scripts/deploy/deploy-firmware-company.sh`，先预演，再按实际范围确认发布到 `company-prod`。公司公网可下载、APP 查到目标、设备重启后读回目标分别验收。旧 `deploy_esp32_release_aliyun.sh` 属于个人服务器的历史 SSH 工具。

参数、失败后的处理和各阶段验收以 [SW 仓公司固件发布手册](https://github.com/livermorerhui/SW-Co-development/blob/main/docs/system/firmware-release/esp32-ota-release-runbook.md) 为准。在本地独立检出的 SW 仓中，打开 `docs/system/firmware-release/esp32-ota-release-runbook.md` 即可。

## 失败与受控测试

- 每次真实构建尝试先写 `product_build.pending` 并撤销旧凭据；失败或取消后禁止借旧凭据导出。成功校验后才移除标记。
- 源码改变、实际宏缺失、SDK 配置选用错误、镜像身份或哈希不符，一律拒绝产品导出。
- 显式 `SW_FIRMWARE_RELEASE_VERSION` 与 `SW_FIRMWARE_RELEASE_BUILD_ID` 仍可共同指定受控版本，但标为 `explicit`，不生成默认产品凭据。请移除临时环境变量后再运行正式产品 Build/Upload。
- 单后端兼容环境与 USB 回退测试环境保留，均不属于默认产品工厂导出。USB 测试继续使用 `SW_FIRMWARE_TEST_VERSION/BUILD_ID`，故障注入仅属于专用测试环境。
- 工厂工具只复制镜像、调用官方 esptool 分段写入；不清空整片，不把已有 NVS 中 Plus 配置当作固件版本的一部分。

## 证据范围

此前测试的“unified”名称、或 CMake 的 `compile_commands.json` 单独都不能证明最终编译宏：PlatformIO 会在 CMake 配置之后补充 SCons 参数，必须结合最终编译命令或预处理结果核对。此次把身份和后端配置显式绑定到 component 并检查生成头，因此新产物仍需绑定本次二进制的真机验证，旧 Base/Plus、正弦波或 1.1.2 OTA 反馈不能自动覆盖新 1.1.3。不能仅因旧 CMake 清单未显示宏，就断言此前测试的固件缺少 UNIFIED 后端。

主机 focused tests 覆盖源码漂移、漏宏、缓存源清单遗漏、错误身份、SDK 选用、被改镜像、缺文件与未成功构建；编译和真实设备验证分别记录在 SW 施工文档。构建凭据不等于硬件验收证明。

## 官方资料

- [PlatformIO Pre & Post Actions](https://docs.platformio.org/en/stable/scripting/actions.html)：构建后与 Upload 前附加检查。
- [ESP-IDF 4.4.7 构建系统](https://docs.espressif.com/projects/esp-idf/en/v4.4.7/esp32s3/api-guides/build-system.html)：component 编译配置与 PROJECT_VER。
- [ESP-IDF 4.4.7 配置参考](https://docs.espressif.com/projects/esp-idf/en/v4.4.7/esp32s3/api-reference/kconfig.html#config-app-compile-time-date)：编译日期时间开关。
- [esptool v4 基本命令](https://docs.espressif.com/projects/esptool/en/release-v4/esp32s3/esptool/basic-commands.html)：按地址写入与擦除边界。

最终实施使用 post hook `tools/product_build_evidence.py`：应用对象显式依赖生成头，独立 AlwaysBuild 验证目标依赖四个镜像，并接入 buildprog/upload。已用首次构建、noop 和提交后 noop 验证四镜像哈希不变、凭据重新生成、pending 清除。`firmware_commit` 表示该次校验所对应源码提交，不是每个镜像首次编译时间；最终归档与真机验收状态见 SW 合同第 10 节。
