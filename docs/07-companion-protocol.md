# 07 · 异地陪伴版：交互设计 + 通信契约（v2）

> 本文件是固件（src/）与手机 PWA（web/）之间的**唯一契约**。两边实现都必须严格按这里来；
> 改契约先改这里。

## 0. 角色

- **设备（M5StickS3）** 在对象那里，屏幕上是「我」的像素分身（src/buddies/avatar.cpp）。
- **手机 PWA** 在我这里：切换分身状态（同步我本人）、收发文字/语音、看设备状态与互动记录、周报。
- 无后端服务器：只有 MQTT broker（HiveMQ Cloud，设备 TLS 8883，PWA WSS 8884）。

## 1. 通用约定

- 所有 topic 前缀 `pet/<PET_ID>/`，下文只写后缀。
- 时间戳 `ts` 一律 **Unix 秒**（UTC）。设备用 NTP 校时（时区见 config.h `TZ_INFO`，默认 `CST-8`）。
  设备未校时前 `ts` 填 0，接收方用本地接收时间兜底。
- 消息 ID：`<来源前缀>_<base36 毫秒时间>_<4位随机>`，来源前缀 `p`=手机，`d`=设备。最长 23 字符。
- JSON 均为 UTF-8。设备侧单条 MQTT 消息 ≤ 4096 B（`NET_MQTT_BUFFER_SIZE`）。
- 设备连 broker：**固定 clientId**（`pet-<PET_ID>`）、`cleanSession=false`，对下行 topic 以 **QoS1** 订阅，
  设备离线期间的下行消息由 broker 暂存、上线后补收。PWA 下行发布用 QoS1。
- 设备上行只能 QoS0（PubSubClient 限制），所以关键上行（事件）有**补拉**机制（见 §6）。

## 2. Topic 一览

| 后缀 | 方向 | 类型 | retain | 说明 |
|---|---|---|---|---|
| `online` | 设备→手机 | `"1"`/`"0"` | ✔ | 连上时发 `"1"`；LWT（遗嘱）为 `"0"` |
| `status` | 设备→手机 | JSON §5 | ✔ | 每 7 s 心跳 + 任何关键变化立即发 |
| `presence` | 手机→设备 | JSON §4 | ✔ | 我当前状态（同步模式/自由模式） |
| `inbox/to-pet` | 手机→设备 | JSON §3.1 | ✘ QoS1 | 文字/语音消息元数据（含定时） |
| `voice/to-pet` | 手机→设备 | 二进制 WUF2 §3.3 | ✘ QoS1 | 语音分块 |
| `inbox/from-pet` | 设备→手机 | JSON §3.1 | ✘ | 设备发来的语音元数据 / 快捷文字回复 |
| `voice/from-pet` | 设备→手机 | 二进制 WUF2 | ✘ | 设备录的语音分块 |
| `receipt` | 设备→手机 | JSON §3.4 | ✘ | 对手机消息的 delivered / read / played |
| `receipt/to-pet` | 手机→设备 | JSON §3.4 | ✘ QoS1 | 手机已读/已听设备发来的消息 |
| `event` | 设备→手机 | JSON §6 | ✘ | 实时互动事件 |
| `log/req` | 手机→设备 | JSON §6 | ✘ QoS1 | 补拉事件 |
| `log` | 设备→手机 | JSON §6 | ✘ | 补拉结果分批 |
| `inbox/req` | 手机→设备 | `{}` §3.5 | ✘ QoS1 | 补拉设备尚未收到回执的发件（快捷回复/语音） |
| `mb/to/#` | 手机→设备 | JSON / WUF2 §3.6 | ✔ QoS1 | **永久云端信箱**：`mb/to/<id>`（文字/语音元数据）与 `mb/to/<id>/<seq>`（语音分块），永不过期；设备存下后发空 retain 清空 |
| `mb/from/#` | 设备→手机 | JSON / WUF2 §3.6 | ✔ | **永久云端信箱**：`mb/from/<id>` / `<seq>`（回复/语音）、`mb/from/_rcpt/<id>`（离线回执）、`mb/from/_miss`（想你），设备发完即关机手机也能随时拉取；手机存下后发空 retain 清空 |
| `cmd` | 手机→设备 | JSON §7 | ✘ QoS1 | 一次性动作（爱心、拍一拍、想你回应、推送配置、皮肤切换…） |

旧 topic（`state`、`msg/to-pet`、`msg/from-pet`、`audio/*` 实时流）**废弃**，固件可删除对应处理；PWA 不再使用。

## 3. 消息（文字 / 语音）

### 3.1 元数据 JSON（`inbox/to-pet`、`inbox/from-pet`）

```json
{ "id": "p_lq2x9a1b_k3f9", "type": "text",  "text": "晚上吃了啥", "ts": 1789012345, "show_at": 0 }
{ "id": "p_lq2x9a1c_a0z1", "type": "voice", "dur_ms": 8200, "sr": 8000, "chunks": 65, "ts": 1789012345, "show_at": 0 }
```

- `text` ≤ 200 个字符（UTF-8 ≤ 600 B）。
- `show_at`：0 = 立即；否则为 Unix 秒，**定时留言**，设备收下但到点才「出现」（提醒+可见）。
  设备未校时则一直保留到校时后再判断。只有手机→设备支持 `show_at`。
- 设备→手机的 `type:"text"` 只用于**快捷回复**（固定短语，见 §8.3）。
- 语音：手机→设备 `sr` 固定 **8000**（省存储），设备→手机 `sr` **16000**。单条最长 **20 s**。

### 3.2 发送顺序

先发元数据 JSON，再按 seq 顺序发全部 WUF2 分块。但接收方**不得依赖到达顺序**：
分块可能先于元数据到达，接收方按 `id` 缓存，二者齐全（或最后一块到达后 10 s 超时）即视为完成；
缺块用静音补齐、标记 `partial`，仍可播放。

### 3.3 WUF2 二进制帧

```
off  len  字段
0    4    magic 'W','U','F','2'
4    2    sample_rate  u16 LE   (8000 / 16000)
6    1    channels     u8       (1)
7    1    bits         u8       (16)
8    2    seq          u16 LE   (0-based)
10   2    total        u16 LE   (总块数)
12   24   id           ASCII，右侧 0 填充
36   ..   PCM int16 LE，单声道，每块 ≤ 1024 samples（最后一块可更短）
```

### 3.4 回执（`receipt`、`receipt/to-pet`）

```json
{ "id": "p_lq2x9a1b_k3f9", "status": "delivered", "ts": 1789012350 }
```

- 设备→手机：`delivered`（已存入设备；语音为收齐/超时完成后）、`read`（文字被打开）、`played`（语音播完）。
  定时留言：存下即 `delivered`，到点出现不另发；打开发 `read`。
- 手机→设备：`read`（文字）/ `played`（语音）。设备在「已发」列表显示「已读」。

### 3.5 设备发件离线补拉（`inbox/req`）

因为设备端发出的语音和快捷回复是 QoS0，手机网页关闭或切后台时会漏收。设备本地持久化已发出的快捷回复与语音 PCM（共享 900 KB 预算，优先淘汰已收/已听项）。

- 手机 PWA 每次连上 broker、回到前台或检测到设备重新上线时，发 `inbox/req`：`{}`。
- 设备按时间先后重新通过 `inbox/from-pet` / `voice/from-pet` 发送所有尚未收到 `read`/`played` 回执的设备发件。
- 手机按 `id` 去重，并在已读/已听时回复 `receipt/to-pet`，设备标为已读后不再重复补发。

## 4. 我的状态同步（`presence`，retained）

```json
{ "mode": "sync", "act": "eat", "label": "我在吃饭", "since": 1789012345, "until": 1789015945 }
{ "mode": "free", "since": 1789012345 }
```

- `until` = 0 表示手动结束。设备在 `until` 到点后自动回到自由模式（本地判断，不必等手机）。
- `label` ≤ 16 字，设备在顶部条显示。

| act | 默认 label | 分身动画 | PWA 默认时长 |
|---|---|---|---|
| `xmas` | 圣诞快乐 | XMAS（深松夜空 + 实时飘雪） | 手动 |
| `eat` | 我在吃饭 | EAT | 60 min |
| `hungry` | 我饿啦 | HUNGRY | 30 min |
| `drink` | 在喝奶茶 | DRINK | 30 min |
| `work` | 我在上班 | WORK | 手动 |
| `code` | 我在写代码 | CODING | 手动 |
| `drive` | 在开车 | DRIVE | 60 min |
| `music` | 我在听歌 | HEADPHONE | 120 min |
| `game` | 打游戏中 | GAME | 60 min |
| `movie` | 在看剧 | MOVIE | 120 min |
| `workout` | 在运动 | WORKOUT | 60 min |
| `tired` | 好累呀 | TIRED | 60 min |
| `sleep` | 我睡啦 | SLEEP（屏幕调暗） | 到次日 08:00 |
| `miss` | 想你了 | PET | 10 min |
| `hug` | 抱抱 | HUG | 15 min |
| `happy` | 好开心 | HAPPY | 30 min |
| `sad` | 有点难过 | SAD | 30 min |
| `angry` | 哼 | ANGRY | 30 min |
| `idle` | 在发呆 | IDLE | 30 min |

未知 act → 按 `idle` 处理。

**自由模式**：分身自己生活。默认 IDLE 动画，并按 §8.4 的属性与随机事件插播 WALK / SIT / WAG / HAPPY / SAD 等。

## 5. 设备状态（`status`，retained，7 s 心跳）

```json
{
  "fw": "2.0.0", "ts": 1789012345, "uptime": 3600,
  "battery": 87, "charging": false, "rssi": -55,
  "anim": "eat", "mode": "sync", "act": "eat",
  "unread": 1, "page": "pet", "asleep": false,
  "stats": { "food": 72, "mood": 80, "energy": 64, "love": 91 },
  "time_synced": true, "last_event_seq": 1234, "volume": 150
}
```

`volume`（0..255）为可选字段；自由模式下 `act` 为 `""`。

PWA：retained 的旧 `status` 也会立即收到，用 `ts` 与 `online` 判断是否在线（`online=="1"` 且 30 s 内收到过心跳）。

## 6. 互动事件（`event` / `log/req` / `log`）

设备把每个事件写进本地环形日志（≥ 500 条，掉电保留），`seq` 单调递增（掉电保留），同时实时发 `event`：

```json
{ "seq": 1234, "ts": 1789012345, "type": "pat", "data": {} }
```

| type | 触发 | data |
|---|---|---|
| `boot` | 开机 | `{ "fw": "2.0.0" }` |
| `pat` | 宠物页 A 短按（摸头） | `{}` |
| `feed` | 互动菜单喂食 | `{ "item": "rice" \| "snack" }` |
| `play` | 互动菜单玩球 | `{ "item": "ball" }` |
| `poke` | 轻摇（拍一拍） | `{}` |
| `dizzy` | 猛摇 | `{}` |
| `miss_you` | 想你按钮（B 双击） | `{}` |
| `read` | 打开手机发来的文字 | `{ "id": "..." }` |
| `played` | 播完手机发来的语音 | `{ "id": "...", "dur_ms": 8200 }` |
| `voice_sent` | 设备发出语音 | `{ "id": "...", "dur_ms": 5100 }` |
| `reply_sent` | 设备发出快捷回复 | `{ "id": "...", "text": "收到啦" }` |
| `sleep` / `wake` | 倒扣睡觉 / 唤醒 | `{}` |
| `low_battery` | 电量 ≤15% 且未充电（连续 2 次采样） | `{ "battery": 12 }` |

补拉：手机发 `log/req`：`{ "since_seq": 1200 }` → 设备从 `since_seq+1` 起按 seq 升序，
每批 ≤ 20 条发到 `log`：`{ "events": [ ... ], "upto": 1220, "more": true }`；`more:false` 为最后一批。
设备对一次请求**连续发完所有批次**（无需手机逐批确认）；因上行是 QoS0 可能丢批，手机若在 `more:true` 后约 2 s
没等到下一批，会用 `since_seq = upto` 重新请求，设备照常处理即可。没有新事件时可回 `{ "events": [], "upto": <当前 seq>, "more": false }`（可选，手机不依赖）。
设备只保留最近的环形窗口，早于窗口的不再返回。手机按 `seq` 去重并本地持久化（IndexedDB/localStorage）。

## 7. 一次性指令（`cmd`）

```json
{ "cmd": "heart" }                                  // 分身冒爱心（PET 动画 5 s）
{ "cmd": "miss_back" }                              // 回应「想你」：爱心 + 顶部「他也想你」5 s
{ "cmd": "poke" }                                   // 手机拍一拍设备：WAG + 「他拍了拍你」
{ "cmd": "celebrate" }                              // HAPPY 5 s
{ "cmd": "volume", "value": 0..255 }
{ "cmd": "ota", "url": "https://.../firmware.bin" } // HTTP(S) 远程固件升级（需电量 ≥30% 或充电中）
{ "cmd": "push_cfg", "token": "...", "url": "https://...", "test": true } // 配置微信离线推送（PushPlus / Server酱 / Bark）
```

动作类 cmd 可带 `ttl`（秒），结束后回到 presence 指定的动画。设备收到 cmd 会亮屏，但**不**响提示音（`poke` 和 `miss_back` 除外，各响一声短音）。

## 8. 设备端交互规格

### 8.1 页面与按键

页面：**PET**（默认）→ **INBOX**（消息列表）→ **STATUS**（属性条、我的状态、电量、Wi-Fi、时间），用 B 单击循环切换。

| 场景 | A 单击 | A 长按（≥600 ms） | B 单击 | B 双击 | B 长按 |
|---|---|---|---|---|---|
| PET 页 | 有未读 → 打开最早一条未读；否则抱抱（`pat`，HUG 动画 + 小爱心） | 录语音，松手发送（≤20 s，<1 s 取消） | 下一页 | 想你（`miss_you`，PET 动画 + 「已告诉他」） | 互动菜单 |
| 消息详情 | 文字：关闭并打开下一条未读（无则回列表）；语音：播放/停止 | 录语音回复 | 下一条（更旧） | 回 PET 页 | 快捷回复菜单 |
| INBOX 列表 | 打开选中项 | 录语音 | 光标下移（到底则下一页） | 回 PET 页 | — |
| STATUS 页 | — | 录语音 | 下一页（回 PET） | 回 PET 页 | 系统菜单（WiFi 配网 / 重启） |
| 菜单 | 确认 | — | 光标下移 | 关闭 | — |

- 屏幕暗着时，第一次按键只负责**亮屏**，不触发动作。
- 非 PET 页 20 s 无操作自动回 PET 页；菜单 5 s 无操作自动关闭。
- 录音中：分身 HEADPHONE 动画，顶部红点 +「录音中 3s / 松开发送」；超过 20 s 自动发送。
- 「<1 s 取消」按**整个按压时长**（按下到松开）计：长按 600 ms 起开始录音，所以实际录音 ≥0.4 s 才发送。

### 8.2 新消息提醒（定时留言到点时也一样）

1. 亮屏；若不在静音时段（`QUIET_START_HOUR`=23 到 `QUIET_END_HOUR`=8）响一声短提示音（`M5.Speaker.tone`）。
2. 分身播 WALK 2 s 后回当前动画；头顶画对话气泡 + 未读数；底部状态栏显示信封 + 数字。
3. 仍未读则每 30 s 再响一次，最多 3 次（静音时段只闪气泡）。

### 8.3 快捷回复菜单

`收到啦` / `好哒` / `想你啦` / `晚安` / `抱抱`。选中即发 `inbox/from-pet`（type text）+ 事件 `reply_sent`。

### 8.4 互动菜单与属性（养成，轻量、无惩罚）

菜单项：`喂饭`（food +30，EAT 3 s）/ `零食`（food +10，mood +10，EAT 3 s）/ `玩球`（mood +20，energy −10，HAPPY 3 s）。

| 属性 | 0–100 | 自然变化 | 上涨 |
|---|---|---|---|
| food 饱食 | | −8 / 小时 | 喂饭、零食 |
| mood 心情 | | −4 / 小时；饱食 <20 时额外 −4 / 小时；猛摇 −10 | 玩球、摸头 +3、拍一拍 +2、收到消息 +5 |
| energy 精力 | | 醒着 −5 / 小时；睡觉 +20 / 小时 | 睡觉 |
| love 亲密 | | 24 h 无互动后 −2 / 小时 | 摸头 +2（每小时最多 5 次）、读/听消息 +3、发语音 +5、想你 +3 |

- 最低 5（不归零），属性持久化，开机按离线时长补算（离线按「醒着」算，最多补 48 h）。
- 只影响**自由模式**下的待机表现：food<30 → 时不时 SAD；mood>70 → 时不时 HAPPY / WAG；energy<20 → 自动 SLEEP 动画。
  同步模式下动画只听 presence。

### 8.5 体感

- **轻摇（拍一拍）**：加速度峰值 1.4–2.2 g、持续 <300 ms → `poke`，WAG 1.5 s。2 s 冷却。
- **猛摇**：>2.2 g 持续 ≥300 ms → `dizzy`，SAD 3 s（再摇则 ANGRY）。
- **倒扣**：z < −0.8 持续 5 s → `sleep`，屏幕调暗；任意键 / 翻回 → `wake`。

### 8.6 屏幕与功耗

- 60 s 无操作且无未读 → 亮度降到很低（`M5.Display.setBrightness`）；任意按键、摇动、新消息、cmd 会恢复。
- 有未读时保持亮屏最多 5 min，之后也调暗（气泡/信封角标照常绘制）；调暗期间刷新降到约 5 fps、主循环休眠更久以省电。
- 中文文本使用 M5GFX 自带 `efontCN_12`（正文）。

## 9. PWA 规格摘要

- **聊天页**：气泡时间线（我发的 / 设备发的）；文字输入；按住录音（≤20 s，8 kHz 发送）；语音气泡可播放；
  我发的消息显示 `发送中 → 已送达 → 已读/已听` 回执；可选「定时发送」（日期时间选择）。
  定时消息显示「定时 · 明早 08:00」；设备发来的消息自动回 `receipt/to-pet`（打开或播放时）。
- **我的状态页**：§4 的 12 个状态大按钮 + 自由模式；可改时长；显示当前同步中的状态和剩余时间。
- **设备页**：在线状态、电量、信号、分身当前动画、属性条、未读数、最后互动时间。
- **互动记录**：时间线（中文描述，如「21:03 她摸了摸你的头 ×3」，连续同类事件合并）。
- **周报**：最近 7 天按类型计数 + 每日条形图 + 一句话总结。
- **想你按钮**：收到 `miss_you` 事件时页面高亮提示，`navigator.vibrate` 震动（支持的平台），一键回 `miss_back`；
  另有「拍一拍」按钮（发 `poke` cmd）。
- **URL 快捷同步**：`index.html?act=eat`、`?act=work&dur=0`、`?act=free` → 打开即连接并发布 presence，
  显示「已同步」。供 iOS 快捷指令 / 安卓 Tasker 自动化调用（README 写配置步骤）。
- **一键配置链接**：设置弹窗支持「复制配置链接」（`index.html#cfg=<base64url>`，走 `#hash` 不发往服务器），用于快速同步配置到 iOS Safari 与主屏 PWA。
- **远程 OTA**：设备页折叠面板支持推送固件 URL（`cmd: "ota"`）。
- 离线时消息进入本地待发队列，连上后自动发出。

## 10. 固件实现说明

模块：`src/core.{h,cpp}`（纯逻辑：WUF2 解析/组装、事件环、属性衰减、presence、按键/体感/低电状态机，主机可测）、
`store.cpp`（LittleFS：`/inbox.bin` 消息、`/v/<id>` 语音 ≤900 KB 超出淘汰最旧、`/ev.bin` 512 条事件环、`/stats.bin`）、
`inbox.cpp`（收发消息/语音/回执、定时、播放、录音）、`pet.cpp`（presence、自由模式、属性、低电提醒、事件与补拉、cmd、体感、status）、
`ui.cpp`（页面/按键/菜单/提醒/调暗/配网与升级界面）、`net.cpp`（NVS 多 WiFi + MQTT TLS + NTP；`-DNET_SERIAL_BRIDGE` 时走 USB 串口桥）、
`portal.cpp`（SoftAP 热点 `Buddy-XXXX` + Captive Portal 网页配网，最多保存 3 个 WiFi，并支持高级配置 MQTT/PET_ID）、
`ota.cpp`（HTTP(S) OTA 远程升级，带电量保护与屏幕进度条）。

### WiFi 配网
- 未配置有效 WiFi（NVS 为空且 `secrets.h` 仍为模板）时，开机自动启动热点 `Buddy-XXXX`（无密码），手机连上自动弹出配网页（或访问 `192.168.4.1`）。
- 任何时候在设备 **STATUS 页长按 B** → 选「WiFi 配网」也可随时进入热点增删 WiFi（最多保存 3 个，支持多地点自动切换）；按 B 退出。

按键速查：

| | A 单击 | A 长按 | B 单击 | B 双击 | B 长按 |
|---|---|---|---|---|---|
| 宠物页 | 看未读 / 摸头 | 录音，松手发 | 消息列表 | 想你 | 互动菜单 |
| 消息详情 | 文字:下一条未读 / 语音:播放停止 | 录音回复 | 更早一条 | 回宠物页 | 快捷回复 |
| 消息列表 | 打开 | 录音 | 光标下移(到底→状态页) | 回宠物页 | — |
| 状态页 | — | 录音 | 回宠物页 | 回宠物页 | 系统菜单(配网/重启) |
| 菜单 | 确认 | — | 下移 | 关闭 | — |

屏幕变暗时第一次按键只亮屏。PWR 键只亮屏。

测试：
- 主机单测：`test/host/run.sh`（g++ + ASan/UBSan）。
- 真机端到端：`cd tools/device-probe && npm install --no-bin-links`，然后
  - 设备连 WiFi + 真 broker：`node probe.js`（凭据从 `src/secrets.h` 读取，不打印）；
  - 无 WiFi/凭据的台架：`pio run -e bridge -t upload` 后 `node probe.js --bridge --local`
    （串口桥 + 进程内 aedes broker，固件应用逻辑完全相同，仅链路不同）；
  - bridge 固件额外接受仅供台架使用的 cmd：`_btn`（注入按键，走同一按键状态机）、`_shot`（截屏）、`_test_events`；
    探针借此自动测完 §8.1 的按键流程（读/听回执、摸头、想你、菜单、快捷回复、设备录音），截图存 `tools/device-probe/out/`。
    WiFi 正式固件不含这些指令。
  - 真机 × 真 PWA 联调：设备刷 bridge 固件后 `cd tools/e2e && npm ci --no-bin-links && npm run test:device`
    （无头 Chrome 跑 web/ ⇄ 本地 aedes(WS+TCP) ⇄ bridge.js ⇄ 设备；覆盖收发文字/语音与回执、presence、cmd、事件/想你、补拉）。
  - `--watch 120` 额外监听设备上行，用于人工按键测试（校验设备语音 WUF2、自动回 receipt/to-pet）。
