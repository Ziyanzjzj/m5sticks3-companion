# 集成评审报告

## 时间线

| 阶段 | commit | 内容 |
|---|---|---|
| 1. base | `38d083a` | 初始 docs + references |
| 2. Agent A | `c7c2987` | platformio.ini, main.cpp, net.{cpp,h}, config.h, secrets.example.h, audio.h/buddy.h stubs, _stubs.cpp |
| 3. Agent B *(网络中断重启)* | `d173301` | audio.{cpp,h} 半双工录音/播放 |
| 4. Agent C *(网络中断主 agent 兜底)* | `0ed0926` | buddy.{cpp,h}, buddy_common.{cpp,h}, buddies/dog.cpp |
| 5. Agent D | `79826df` | web/ 全套（PWA + MQTT-over-WSS + Web Audio 对讲） |
| 6. Merge A | `d200a8d` | fast-merge |
| 7. Merge B | `6c7a96d` | audio.h 冲突，让 B 版本（含文档注释）胜出 |
| 8. Merge C | `abd4022` | buddy.h 冲突，让 C 版本胜出 |
| 9. cleanup | `a5afdf2` | 删 _stubs.cpp（B/C 已经提供真实现，否则重复符号） |
| 10. Merge D | `dadd930` | 零冲突（独立 web/ 目录） |
| 11. integration fix | 最新 | 跨模块 wiring 3 处 + 设备端 PTT |

## 各模块完成度

### A — 骨架 / 网络 ✅
- platformio.ini 用 `m5stack-stamps3` 板（最接近 StickS3 的 PIO 板定义）
- net 层 WiFi 指数退避重连、MQTT TLS（`setInsecure`，MVP 偷懒）、自动按 `pet/<id>/<suffix>` 订阅、周期 status JSON
- 状态心跳间隔从 30s 调到 7s（D 的网页 30s 判离线）
- handler 三路（cmd/msg/audio）应用层胶水完整

### B — 音频 ✅
- 单 task 在 core 1，统一管 Mic+Speaker，强制半双工
- 双缓冲 PSRAM 录音；播放队列 8 深度，每块 enqueue 时拷贝（caller 可复用 buffer）
- 电池模式音量 clamp `<= 191`（≈75%），`tick()` 每秒重检
- 预占策略：录音中拒绝播放；播放中接到录音指令则中止播放

### C — 角色 / 状态机 ✅
- PSRAM-backed M5Canvas 双缓冲，30 FPS
- 7 个情绪状态 + TTL 自动回 IDLE
- IMU：摇晃 →DIZZY 3 s；面朝下 5 s → SLEEP；任意按键醒
- ASCII 狗（DOG_BODY = 金毛色 RGB565 0xEF49）
- 顶部 16 px 滚动消息，底部 12 px 电池百分比

### D — 网页 ✅
- 原生 ES module，无构建
- `mqtt.js` over WSS，订阅 state/status/msg/audio
- AudioWorklet（fallback ScriptProcessor）重采样到 16 kHz int16 mono，1024 samples/chunk + WUFF header
- 接收端 AudioBufferSourceNode 串接队列，`_nextStartTime` 防漂移
- PWA + manifest + sw.js（应用外壳缓存）
- README 写清 iOS 限制和部署

## 跨模块协议（最终对齐）

| 项 | 值 | 来源 |
|---|---|---|
| 音频帧 | 16 kHz / 16-bit / mono PCM | docs/03 + B + D |
| Chunk size | 1024 samples (= 64 ms) | docs/03 + B + D |
| 帧头 | 8B `'WUFF' + sr_u16le + ch_u8 + bits_u8` | A 的 config.h，B/D 都遵守 |
| 心跳 | 设备 7s 一次 status，网页 30s 无心跳判离线 | A + D 协调后 |
| State 推送 | buddy 状态变化时单次 publish `pet/<id>/state` | 集成补丁 |
| PTT | 设备按住 B 录、网页按住"按住说话" | 集成补丁 + D |

## 验证

- ✅ `cppcheck --enable=warning,style,performance --std=c++17 src/` 静默通过
- ✅ `node --check` 全部 4 个 JS 文件通过
- ✅ `web/manifest.webmanifest` JSON 解析通过
- ✅ Agent A 用 g++ -fsyntax-only 验证过 TU 编译通过（带 Arduino 头桩）
- ❌ **真编译未做**（机器无 PlatformIO）—— 你要 `pip install -U platformio && pio run` 才能确认链接通过
- ❌ **真机未测**（没有 StickS3 在手）—— 期待你拿到手后跑

## 已知待办

### MUST 上手后做
1. **WiFi/MQTT 凭证**：拷 `src/secrets.example.h` → `src/secrets.h`，填 SSID/PASS、broker、PET_ID。`secrets.h` 已在 .gitignore。
2. **HiveMQ Cloud 注册**（5 分钟）：免费 broker，记下 WSS 端口和凭证给网页用。
3. **PlatformIO 装上 + `pio run -t upload`**。第一次烧需要把 StickS3 用 USB-C 接电脑，免驱。
4. **网页配置页**：打开 PWA → 填同样的 broker/用户名/密码/PET_ID → 把 PWA 添加到主屏幕。

### SHOULD 在送出去前调
1. 屏幕字号：默认 6×8 在 1.14" 屏上可能小，必要时 `setTextSize(2)` 重排 ASCII。
2. IMU 朝向：M5StickS3 上 `az < -0.8` 是否真等于"面朝下"，第一次跑要验证。
3. 录音电平：MEMS 麦灵敏度看实测；偏低时 `M5.Mic.config()` 调 noise_filter_level。
4. 跨边界：用 Speaker 播放高音量时若重启，把 BATTERY_VOLUME_CAP 再调低。

### COULD 之后再加
1. 设备端"低电警告" → ATTENTION + 闪 LED
2. WiFi SmartConfig 配网页面（避免每换地方重烧）
3. OTA（更新 ASCII 狗动画不用拆机）
4. 像素 GIF 角色包推送（参考 references/claude-desktop-buddy/REFERENCE.md 的 folder push 协议）

## Worktree 清理

4 个 worktree 仍在父目录（`/media/telephix/Zj_HDD/mk5sticks3-wt-{A,B,C,D}`），分支保留为 `dev/{A-skeleton,B-audio,C-buddy,D-web}`。需要回看任何 agent 的原始产出都还能 `git diff main dev/B-audio` 看。

可以随时 `git worktree remove ../mk5sticks3-wt-A` 等清理掉。
