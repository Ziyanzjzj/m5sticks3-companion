# M5StickS3 硬件规格

发布时间：2026-01-23（M5Stack 官方）。SKU: K150。官方副标题 "Claude Desktop Buddy"。

## 核心参数

| 项目 | 规格 |
|---|---|
| 主控 | **ESP32-S3-PICO-1-N8R8**（Xtensa LX7 双核，最高 240 MHz） |
| Flash / PSRAM | 8MB Flash + 8MB PSRAM |
| 无线 | 2.4 GHz Wi-Fi + BLE 5（ESP32-S3 内置） |
| 显示屏 | 1.14" TFT LCD，**ST7789P3 控制器**，135 × 240 |
| 音频 codec | **ES8311** 单声道（24-bit I2S） |
| 麦克风 | 高灵敏度 MEMS 麦（数字输出，经 ES8311 走 I2S） |
| 功放 | **AW8737** 单声道功放（驱动板载小喇叭） |
| IMU | 6 轴（加速度计 + 陀螺仪） |
| 红外 | IR 发射 + IR 接收 |
| 按键 | 可编程按键（A/B/Power），与前代 StickC 系列一致 |
| 电池 | 250 mAh 锂电（前代 PLUS2 是 200 mAh） |
| 接口 | USB Type-C；HY2.0-4P（Grove 类）；Hat2 总线 2.54-16P 排针 |
| 安装 | 磁吸背面 |
| 尺寸 / 重量 | 48 × 24 × 15 mm / 20 g |
| 工作温度 | 0–40 °C |

## 与前代型号的关键差异

| 能力 | StickC PLUS | StickC PLUS2 | **StickS3** |
|---|---|---|---|
| SoC | ESP32-PICO-D4 | ESP32-PICO-V3-02 | **ESP32-S3-PICO（更强）** |
| 真扬声器 | ❌（仅 buzzer） | ❌（仅 buzzer） | ✅ **AW8737 + 小喇叭** |
| 音频 codec | ❌ | ❌ | ✅ **ES8311** |
| BLE 版本 | BLE 4.2 | BLE 4.2 | **BLE 5.0** |
| Flash / PSRAM | 4MB / 0 | 8MB / 2MB | **8MB / 8MB** |
| 红外接收 | ❌（只发） | ❌ | ✅ |
| 电池 | 120 mAh | 200 mAh | **250 mAh** |

**结论**：StickS3 是这一代唯一能"放出像样语音"的型号，对做语音宠物狗特别合适。

## 关于音频的两个工程提醒（官方明确强调）

1. **靠电池供电时，扬声器音量建议保持在 75% 以下**，否则功放瞬时大电流会让 PMU 触发掉电重启。
2. **红外接收功能开启时必须关闭扬声器功放**，否则功放噪声会干扰 IR 解调。

## 引脚 / GPIO（待 PlatformIO 板定义到位后再补全）

M5StickS3 的精确 GPIO 映射官方文档主要靠库封装（M5Unified 自动选择），公开网页未给完整表格。建议方式：

- 直接用 `M5.begin()` 和 `M5.Mic` / `M5.Speaker` / `M5.Display` / `M5.BtnA/BtnB` 等 M5Unified 高级 API，避免手动配 GPIO。
- 若需要底层 I2S 引脚（接外置 codec / Hat），等开发环境装好后从 `M5Unified` 的板支持文件里读出来；本仓库 `docs/02-dev-setup.md` 会记录这一步。
- 红外、按键、PMU 也都封装在 M5Unified 内，不必关心物理引脚。

## 资料来源

- 官方产品页：<https://shop.m5stack.com/products/m5sticks3-esp32s3-mini-iot-dev-kit>
- 官方文档：<https://docs.m5stack.com/en/core/StickS3>
- 官方文档（产品 SKU K150）：<https://docs.m5stack.com/en/products/sku/K150>
- 发布报道：<https://www.cnx-software.com/2026/01/23/m5stack-sticks3-esp32-s3-mini-iot-dev-kit-features-1-14-inch-color-display-speaker-and-mic-for-voice-interaction/>
- 用户手册：<https://manuals.plus/m5stack/sticks3-compact-and-high-performance-programmable-controller-manual>
