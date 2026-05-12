# 音频：录音 + 播放（M5StickS3）

StickS3 上有 **ES8311 codec + MEMS 麦 + AW8737 功放 + 内置小喇叭**，是这代唯一能做"真语音"的型号。M5Unified 把这些封装成 `M5.Mic` 和 `M5.Speaker` 两个对象，常规使用基本不需要碰底层 I2S。

## 核心 API

```cpp
// 麦克风
M5.Mic.begin();
M5.Mic.end();
M5.Mic.record(buf, length, samplerate);   // 阻塞采样
M5.Mic.isRecording();
M5.Mic.isEnabled();
auto cfg = M5.Mic.config();               // 取配置（噪声滤波等级等）
M5.Mic.config(cfg);                       // 写回

// 扬声器
M5.Speaker.begin();
M5.Speaker.end();
M5.Speaker.setVolume(0~255);              // **电池供电时建议 ≤ 191（≈75%）**
M5.Speaker.tone(freq, ms);                // 蜂鸣
M5.Speaker.playRaw(buf, len, samplerate, isStereo, repeat, channel);
M5.Speaker.playWav(buf, len);             // 自动解析 WAV 头
M5.Speaker.isPlaying();
```

**重要约束**（M5Unified 内部限制）：**麦克风和扬声器不能同时开**。要先 `M5.Mic.end()` 再 `M5.Speaker.begin()`，反之亦然。这是 ES8311 单声道 codec 的物理限制。

## 录音 → 回放（最小示例）

下面是 M5Unified 官方 Microphone 示例的精简版，已在 StickS3 上工作。完整版见 `references/` 之外的官方仓库：
<https://github.com/m5stack/M5Unified/blob/master/examples/Basic/Microphone/Microphone.ino>

```cpp
#include <M5Unified.h>

static constexpr size_t SR        = 16000;          // 采样率 16 kHz（人声足够）
static constexpr size_t REC_SEC   = 3;              // 录 3 秒
static constexpr size_t REC_SAMPS = SR * REC_SEC;
static int16_t* buf = nullptr;

void setup() {
  auto cfg = M5.config();
  M5.begin(cfg);
  M5.Display.setTextSize(2);

  buf = (int16_t*)heap_caps_malloc(REC_SAMPS * sizeof(int16_t), MALLOC_CAP_8BIT);
  M5.Speaker.setVolume(180);
  M5.Speaker.end();
  M5.Mic.begin();
  M5.Display.print("Press A to record");
}

void loop() {
  M5.update();

  if (M5.BtnA.wasClicked()) {
    M5.Display.clear(); M5.Display.print("REC...");
    M5.Mic.record(buf, REC_SAMPS, SR);              // 阻塞采集
    while (M5.Mic.isRecording()) M5.delay(1);

    M5.Mic.end();
    M5.Speaker.begin();
    M5.Display.clear(); M5.Display.print("PLAY");
    M5.Speaker.playRaw(buf, REC_SAMPS, SR, false, 1, 0);
    while (M5.Speaker.isPlaying()) M5.delay(1);
    M5.Speaker.end();
    M5.Mic.begin();
    M5.Display.clear(); M5.Display.print("Press A to record");
  }
}
```

## 实际项目要解决的问题

### 1. 流式传输（不是先录完再发）

为了让"远方手机端听到狗叫"延迟低，不要先把整段录完再上传——边录边发。

思路：

```cpp
// 双缓冲，半满时回调把数据丢进 MQTT/WebSocket 发送队列
static int16_t bufA[CHUNK], bufB[CHUNK];
static volatile int writeBuf = 0;

void audio_task(void*) {
  while (true) {
    int16_t* dst = writeBuf ? bufB : bufA;
    M5.Mic.record(dst, CHUNK, SR);
    xQueueSend(g_audio_queue, &dst, 0);            // 发给网络任务
    writeBuf ^= 1;
  }
}
```

注意 `M5.Mic.record()` 内部已经是 I2S DMA 双缓冲，所以每次调用 CHUNK 长度建议 **256~1024 samples**（16~64 ms @ 16kHz），延迟低且不丢帧。

### 2. 压缩

PCM 16-bit @ 16kHz = **32 KB/s**，对 WiFi 完全没压力，对 BLE 5（MTU ≈ 247 字节、吞吐 ~30~80 KB/s）也勉强够。如果走 BLE 或想省流量，加 [Opus](https://github.com/xiph/opus) 或 G.711（μ-law）：

- **μ-law**：硬件容易、半带宽（16 KB/s），手机端浏览器 / Android 都解。
- **Opus**：质量好得多，但 ESP32-S3 编码器要找成熟实现，第一版可以先跳过。

第一版直接发原始 PCM 16-bit @ 16kHz 最简单。

### 3. 从手机端"对讲"到狗

反方向：手机录音 → 服务端中转 / 直连 → 狗 → 喇叭播放。可用：

- **MP3 流播放**：M5Unified 当前不带 MP3 解码器，需要 `ESP32-audioI2S` 之类的库（复杂）。
- **WAV / PCM**：手机端直接编码成 16kHz 16-bit PCM 发过来，狗收到调 `M5.Speaker.playRaw()` 播放——**第一版用这个**。
- **TTS 服务**：在云端把文字合成 PCM 发给狗，省手机端编码工作。

### 4. 音量与掉电（重要）

电池供电时音量 ≤ 75%（即 `setVolume(<=191)`）。否则瞬时大电流让 PMU 触发欠压保护重启——官方原话强调过两次。

### 5. 红外不能和功放同时用

如果你想加"狗听到电视红外信号会摇尾巴"之类的玩法，开 IR 接收时要 `M5.Speaker.end()`。同样是硬件限制。

## 资料来源

- M5Unified Mic Class：<https://docs.m5stack.com/en/arduino/m5unified/mic_class>
- M5Unified Speaker Class：<https://docs.m5stack.com/en/arduino/m5unified/speaker_class>
- 官方 Microphone 示例：<https://github.com/m5stack/M5Unified/blob/master/examples/Basic/Microphone/Microphone.ino>
- 官方 Speaker SD WAV 示例：<https://github.com/m5stack/M5Unified/blob/master/examples/Advanced/Speaker_SD_wav_file/Speaker_SD_wav_file.ino>
- ESP32-S3 I2S codec 例程（底层兜底用）：<https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-reference/peripherals/i2s.html>
- DeepWiki 上 M5Unified Speaker 介绍：<https://deepwiki.com/m5stack/M5Unified/4.2-speaker-interface-and-multi-channel-mixing>
