# 开发环境（M5StickS3）

M5StickS3 官方支持四种开发框架。给"电子宠物狗"项目，**推荐 PlatformIO + Arduino + M5Unified**，理由在下文。

## 框架对比

| 框架 | 上手 | 适合什么 | 我们用它做什么 |
|---|---|---|---|
| **Arduino IDE + M5Unified** | ★★★★★ | 玩示例、小项目 | 跑通官方 Mic / Speaker 示例 |
| **PlatformIO + Arduino + M5Unified** | ★★★★ | 中型项目，依赖管理清晰 | **主力开发环境** |
| ESP-IDF | ★★ | 性能敏感、底层控制 | 暂不用 |
| UIFlow2（图形化 / MicroPython） | ★★★★★ | 极速原型、不写代码 | 早期 demo 给女朋友看可以 |

## 推荐方案：PlatformIO + Arduino

### 安装步骤

```bash
# 1) 装 VS Code（如未装）：https://code.visualstudio.com
# 2) 在 VS Code 扩展商店搜 "PlatformIO IDE" 装上
# 3) 或者只装 CLI：
pip install -U platformio
```

USB 驱动：M5StickS3 用 ESP32-S3 内置的 USB-Serial-JTAG，**Linux/macOS 免驱**；Windows 10/11 一般免驱，若不识别装一遍 [CP210x VCP](https://www.silabs.com/developers/usb-to-uart-bridge-vcp-drivers)。

### PlatformIO 板配置（StickS3 专用）

新建 `platformio.ini`：

```ini
[env:m5stick-s3]
platform = espressif32
board = m5stack-stamps3      ; StickS3 暂用兼容的 stamps3 板定义
framework = arduino
monitor_speed = 115200
upload_speed = 921600
board_build.filesystem = littlefs
board_build.partitions = default_8MB.csv  ; 8MB Flash
board_build.f_cpu = 240000000L

build_flags =
    -DBOARD_HAS_PSRAM
    -DCORE_DEBUG_LEVEL=0
    -DARDUINO_USB_CDC_ON_BOOT=1     ; USB-CDC 直接打串口

lib_deps =
    m5stack/M5Unified @ ^0.2.0      ; 主驱动库（按需更新到最新）
    bblanchon/ArduinoJson @ ^7.0.0  ; JSON 通信用
    knolleary/PubSubClient @ ^2.8   ; MQTT
    bitbank2/AnimatedGIF @ ^2.1.1   ; 表情动画
```

> `board = m5stack-stamps3` 是 PlatformIO 当前内置最接近 StickS3 的板定义（同样的 S3-PICO-N8R8 + 8MB PSRAM）。若官方后续加了 `m5stick-s3`，替换即可。

### 烧录与监控

```bash
pio run                # 编译
pio run -t upload      # 烧录
pio device monitor     # 看串口日志
```

如果之前烧过旧固件，先擦干净：

```bash
pio run -t erase && pio run -t upload
```

## Arduino IDE 路线（备用 / 快速验证）

1. **File → Preferences → Additional Boards Manager URLs** 加：
   `https://m5stack.oss-cn-shenzhen.aliyuncs.com/resource/arduino/package_m5stack_index.json`
2. **Boards Manager** 搜 `M5Stack` 装上（包含 StickS3）。
3. 选板：`Tools → Board → M5Stack → M5StickS3`。
4. **Library Manager** 装：`M5Unified`、`M5GFX`、`ArduinoJson`、`PubSubClient`、`AnimatedGIF`。
5. **File → Examples → M5Unified → Basic** 里有 `Microphone`、`Speaker`、`Displays`、`Imu`、`Button` 等示例——先跑一遍。

## Hello World（最小可运行模板）

新建 `src/main.cpp`：

```cpp
#include <M5Unified.h>

void setup() {
  auto cfg = M5.config();
  M5.begin(cfg);

  M5.Display.setRotation(3);            // 横屏；设 0/1/2/3 调方向
  M5.Display.setTextSize(2);
  M5.Display.setCursor(10, 40);
  M5.Display.print("Hello, ");
  M5.Display.setTextColor(TFT_RED);
  M5.Display.print("puppy!");
}

void loop() {
  M5.update();
  if (M5.BtnA.wasPressed()) {
    M5.Speaker.tone(880, 200);          // S3 用真扬声器，能听到悦耳"叮"
  }
}
```

烧上去能看到屏幕显示 "Hello, puppy!"、按 A 键发声，开发环境就通了。

## 资料来源

- M5StickS3 Arduino 烧录文档：<https://docs.m5stack.com/en/arduino/m5sticks3/program>
- M5Unified 仓库：<https://github.com/m5stack/M5Unified>
- M5Unified 文档站：<https://docs.m5stack.com/en/arduino/m5unified/>
- M5GFX：<https://github.com/m5stack/M5GFX>
- PlatformIO ESP32 平台：<https://github.com/platformio/platform-espressif32>
