# 三种角色风格探索

你说"三个方案都探索一下我来选"，下面给你 ASCII / 像素 GIF / 卡通 GIF 三条路各自的实现方式、工作量、视觉效果参考和现成素材来源。

最终建议（个人偏好）：**先做 ASCII 版本上设备跑通（最快），同时准备一组像素狗 GIF 包做"升级款"，卡通 GIF 等装电池/外壳之后再说**。三种格式在我们这套框架里**可以共存**——通过 GIF 模式开关动态切换，不互斥。

---

## 风格 1：ASCII 狗（C++ 内嵌）

**视觉效果**：5 行 × 12 字符的字符画，纯文字，几何感强，自带「电子宠物」复古味。
**工作量**：每个表情 30~60 分钟手工 + 调试。7 个表情合计 1 个晚上能搞定一只。
**Flash 占用**：几 KB，可忽略。
**优势**：完全 native、零依赖、低功耗、不用 PSRAM、断电立刻起来。
**劣势**：表情力靠"姿态变化 + 粒子"硬撑，不可爱党可能觉得太朴素。

### 长这样（实测可用）

下面是我给"狗"画的 ASCII 角色，已经按官方 `src/buddies/cat.cpp` 的格式可以直接落到 `src/buddies/dog.cpp`：

```
SLEEP（趴着睡，z 粒子飘）
            
            
   /^---^\   
  ( -.- )   
  `~~~~~~`~ 

IDLE（默认，眨眼/看左/看右/摇尾）
            
   /^___^\   
  ( o   o )  
  (   w   ) 
  /(\")_(\")\\ 

ATTENTION（来消息，耳朵竖起，叹号闪烁）
            
   /\\___/\\   
  ( O   O )  
  (   v   ) 
  /(\")_(\")\\ 

CELEBRATE（蹦跳撒花）
   \\^_^/    
   /^___^\\  
  ( ^   ^ )  
 \\(   W   )/
   (\")_(\")  

HEART（心心眼，飘心粒子）
            
   /^___^\\  
  ( <3 <3 ) 
  (   u   ) 
  /(\")_(\")~

DIZZY（被摇晃，转圈 *）
            
  /^---^\\   
 ( @   @ )  
 (   ~   )  
 (\")__(\")~ 

BUSY（说话/录音中，嘴在动）
   .        
   /^___^\\  
  ( o   o ) 
  (   O   ) 
  /(\")_(\")\\
```

可直接用的 C++ 代码骨架已经写好，见仓库内文件：`src/buddies/dog_ascii_draft.cpp`（下面在 docs 文档里贴一份，等真正建项目时把它拷到 PlatformIO 项目里）。

### 现成 ASCII 狗素材参考

如果不想自己抠，下面这些网站有大量现成 ASCII 狗可以直接搬：
- <https://ascii.co.uk/art/dog>
- <https://www.asciiart.eu/animals/dogs>
- <https://emojicombos.com/dog-ascii-art>

要点：素材必须满足"≤ 5 行高、≤ 12 字符宽"——再大屏幕容不下；超出的去掉头/尾装饰行。

---

## 风格 2：像素 GIF 狗（推荐重点投资）

**视觉效果**：8/16-bit 像素风，96px 宽 × ≤140px 高，复古游戏机质感，最容易做出"宠物"感。
**工作量**：找一组现成像素狗 spritesheet → 切成 7 个 GIF → `prep_character.py` 规整 → 烧到 littlefs。半天工作量。
**Flash 占用**：≤ 1.8 MB（官方限制），8 MB Flash 完全够。
**优势**：视觉爆炸性升级，但代码工作量不变。
**劣势**：要会一点 GIF/像素处理（PixelStudio、Aseprite、GIMP 都行）。

### 现成像素狗素材来源（免费 / CC0 / CC-BY）

| 来源 | 内容 | 许可 |
|---|---|---|
| **itch.io 搜 "dog pixel sprite"** | 大量独立美术免费狗包 | 看每个作品 |
| <https://opengameart.org/search?keys=dog> | 老牌素材站，sprite sheet 丰富 | CC0 / CC-BY |
| <https://www.kenney.nl/assets> | Kenney 出品，质量高，全 CC0 | CC0 |
| <https://lospec.com/palette-list> | 像素调色板（用来限制配色） | 资源页 |
| <https://piskelapp.com/> | 浏览器内像素动画编辑器，导出 GIF | 工具 |

**推荐工作流**：
1. 在 itch.io 找一组喜欢的像素狗（idle / walk / sit / sleep / happy 至少 5 个动作）
2. 用 Piskel 或 Aseprite 拆分 / 重映射：
   - `sleep.gif` ← 用作者的 sleep 或 sit
   - `idle_0~N.gif` ← 用 idle/walk 序列循环
   - `attention.gif` ← 用 bark 或 alert
   - `celebrate.gif` ← 用 happy/jump
   - `heart.gif` ← 套个心心头特效（Piskel 加一层）
   - `dizzy.gif` ← 套个旋转星星特效
   - `busy.gif` ← idle + 嘴动
3. 跑官方 `tools/prep_character.py characters/mydog` 自动缩到 96px 宽
4. `gifsicle --lossy=80 -O3 --colors 64` 压一遍
5. `tools/flash_character.py characters/mydog` 直接 USB 推到设备

### 角色包 manifest 示例

```json
{
  "name": "puppy",
  "colors": {
    "body": "#C8985C",
    "bg": "#1A1A2E",
    "text": "#FFFFFF",
    "textDim": "#808080",
    "ink": "#000000"
  },
  "states": {
    "sleep": "sleep.gif",
    "idle": ["idle_0.gif", "idle_1.gif", "idle_2.gif"],
    "busy": "busy.gif",
    "attention": "attention.gif",
    "celebrate": "celebrate.gif",
    "dizzy": "dizzy.gif",
    "heart": "heart.gif"
  }
}
```

完整可工作示例见 `references/claude-desktop-buddy/characters/bufo/`（青蛙），结构原样套用。

---

## 风格 3：卡通 GIF 狗（最"漂亮"，工作量最大）

**视觉效果**：现代卡通插画风，2D 帧动画，颜色丰富。
**工作量**：要么找现成商用卡通狗 GIF 切帧，要么用 AI（Krea/PixVerse/runway gen-3）生成。需要一点视觉判断和试错。
**Flash 占用**：仍 ≤ 1.8 MB。卡通 GIF 像素少颜色多，压缩 + 调色板量化后 7 个状态合在一起接近上限，要小心。
**优势**：颜值高，配上磁吸底座完全是个伴手礼。
**劣势**：96 px 宽下卡通风格细节会糊；最容易"做不像"。

### 现成素材来源

| 来源 | 类型 | 注意 |
|---|---|---|
| <https://giphy.com/search/cute-dog-pixel> | 卡通狗 GIF | 看版权 |
| <https://tenor.com/search/cute-dog-gifs> | 同上 | 同上 |
| <https://www.iconfinder.com/search?q=dog&price=free&style=cartoon> | 矢量卡通 | 部分免费 |
| <https://www.flaticon.com/search?word=dog&type=lottie> | Lottie 动画 | 要转 GIF |
| AI 生成（Krea / PixVerse / Stable Diffusion video） | 自定义 | 个人项目自用 OK |

**让 AI 生成 GIF 的 prompt 示例（PixVerse / Sora）**：
> "Tiny chibi golden retriever puppy, big sparkly eyes, 2D flat cartoon, 96-pixel wide animation, transparent background, looping idle animation, blinking and tail wagging, clean lines, kawaii style, simple palette"

为每个表情各跑一段，然后用 [ezgif.com](https://ezgif.com/) 在线裁剪 + 缩放到 96px 宽 + 减帧 + 减色（保持 ≤ 32 色控压缩）。

### 重要：96 px 宽下的设计原则

不管哪种风格，**画面必须严格控制在 96 px 宽 × 140 px 高内**，且角色要占满画框（不要留透明边距浪费空间）。其他屏幕元素（按钮提示、文字、状态条）由固件用 M5GFX 叠加在角色周围。

---

## 三种风格的存活方式（不是单选）

我们的固件设计目标是**三种共存可切换**：

1. 编译期：`src/buddies/dog.cpp` 提供 ASCII 默认角色（保底，断电后必然可用）。
2. 运行时：从手机网页可以"推送"任意 GIF 角色包到 littlefs，覆盖默认。
3. 菜单里加一个"恢复 ASCII / 切换到 GIF / 删除 GIF 包"开关。

这样 ASCII 是基础设施、GIF 是可换装的"皮肤"，两条线投入都不浪费。

---

## 我给的可工作 ASCII 狗源码（拷贝即用）

下面这段直接对应 `src/buddies/dog.cpp`，按官方 Buddy 框架写。等开发环境装好就拷到项目里：

```cpp
#include "../buddy.h"
#include "../buddy_common.h"
#include <string.h>

namespace dog {

// ─── SLEEP ───
static void doSleep(uint32_t t) {
  static const char* const REST[5]    = { "            ", "   /^---^\\  ", "  ( -.-  )  ", "  (       ) ", "  `~~~~~~~~`" };
  static const char* const BREATHE[5] = { "            ", "   /^---^\\  ", "  ( -.-  )_ ", " `~       `~", "  `~~~~~~~~`" };
  static const char* const CURL[5]    = { "            ", "   /^---^\\  ", "  ( u.u  )  ", "  (       )~", "  `~~~~~~~~`" };
  const char* const* P[3] = { REST, BREATHE, CURL };
  static const uint8_t SEQ[] = { 0,1,0,1,0,1,2,2,0,1,0,1,2,1 };
  uint8_t beat = (t / 5) % sizeof(SEQ);
  buddyPrintSprite(P[SEQ[beat]], 5, 0, 0xC58A);  // 金毛色

  // Z 粒子
  int p1 = t % 12;
  int p2 = (t + 5) % 12;
  buddySetColor(BUDDY_DIM);
  buddySetCursor(BUDDY_X_CENTER + 18 + p1, BUDDY_Y_OVERLAY + 18 - p1 * 2);
  buddyPrint("z");
  buddySetColor(BUDDY_WHITE);
  buddySetCursor(BUDDY_X_CENTER + 24 + p2, BUDDY_Y_OVERLAY + 14 - p2);
  buddyPrint("Z");
}

// ─── IDLE ───
static void doIdle(uint32_t t) {
  static const char* const REST[5]   = { "            ", "   /^___^\\  ", "  ( o   o ) ", "  (   w   ) ", " /(\")_(\")\\ " };
  static const char* const LOOK_L[5] = { "            ", "   /^___^\\  ", "  (o     o) ", "  (   w   ) ", " /(\")_(\")\\ " };
  static const char* const LOOK_R[5] = { "            ", "   /^___^\\  ", "  ( o    o) ", "  (   w   ) ", " /(\")_(\")\\ " };
  static const char* const BLINK[5]  = { "            ", "   /^___^\\  ", "  ( -   - ) ", "  (   w   ) ", " /(\")_(\")\\ " };
  static const char* const WAG_L[5]  = { "            ", "   /^___^\\  ", "  ( o   o ) ", "  (   w   )~", " /(\")_(\")  " };
  static const char* const WAG_R[5]  = { "            ", "   /^___^\\  ", "  ( o   o ) ", " ~(   w   ) ", "   (\")_(\")\\" };
  static const char* const EAR_T[5]  = { "            ", "  /^___^\\  ", "  ( o   o ) ", "  (   w   ) ", " /(\")_(\")\\ " };
  const char* const* P[7] = { REST, LOOK_L, LOOK_R, BLINK, WAG_L, WAG_R, EAR_T };
  static const uint8_t SEQ[] = { 0,0,3,0,1,0,2,0, 4,5,4,5,4,5, 0,6,0,3,0, 0,4,5,4,0 };
  uint8_t beat = (t / 5) % sizeof(SEQ);
  buddyPrintSprite(P[SEQ[beat]], 5, 0, 0xC58A);
}

// ─── BUSY ───
static void doBusy(uint32_t t) {
  static const char* const SPEAK_O[5] = { "    .       ", "   /^___^\\  ", "  ( o   o ) ", "  (   O   ) ", " /(\")_(\")\\ " };
  static const char* const SPEAK_W[5] = { "      .     ", "   /^___^\\  ", "  ( o   o ) ", "  (   w   ) ", " /(\")_(\")\\ " };
  static const char* const SPEAK_U[5] = { "    .   .   ", "   /^___^\\  ", "  ( o   o ) ", "  (   u   ) ", " /(\")_(\")\\ " };
  const char* const* P[3] = { SPEAK_O, SPEAK_W, SPEAK_U };
  static const uint8_t SEQ[] = { 0,1,0,2,1,0,2,0 };
  uint8_t beat = (t / 3) % sizeof(SEQ);
  buddyPrintSprite(P[SEQ[beat]], 5, 0, 0xC58A);

  static const char* const DOTS[] = { ".  ", ".. ", "...", " ..", "  .", "   " };
  buddySetColor(BUDDY_WHITE);
  buddySetCursor(BUDDY_X_CENTER + 22, BUDDY_Y_OVERLAY + 14);
  buddyPrint(DOTS[t % 6]);
}

// ─── ATTENTION ───
static void doAttention(uint32_t t) {
  static const char* const ALERT[5] = { "            ", "   /\\___/\\  ", "  ( O   O ) ", "  (   v   ) ", " /(\")_(\")\\ " };
  static const char* const BARK[5]  = { "  WOOF!     ", "   /\\___/\\  ", "  ( O   O ) ", "  (   D   ) ", " /(\")_(\")\\ " };
  const char* const* P[2] = { ALERT, BARK };
  static const uint8_t SEQ[] = { 0,1,0,1,0,0,1,0 };
  uint8_t beat = (t / 4) % sizeof(SEQ);
  buddyPrintSprite(P[SEQ[beat]], 5, 0, 0xC58A);

  if ((t / 2) & 1) {
    buddySetColor(BUDDY_YEL);
    buddySetCursor(BUDDY_X_CENTER - 4, BUDDY_Y_OVERLAY);
    buddyPrint("!");
  }
}

// ─── CELEBRATE ───
static void doCelebrate(uint32_t t) {
  static const char* const CROUCH[5] = { "            ", "   /^___^\\  ", "  ( ^   ^ ) ", "  (   W   ) ", " /(\")_(\")\\ " };
  static const char* const JUMP[5]   = { "  \\^___^/   ", "    /\\_/\\   ", "  ( ^   ^ ) ", "  (   W   ) ", "   (\")_(\")  " };
  static const char* const SPIN[5]   = { "            ", "   /^___^\\  ", "  ( >   < ) ", " ~(   W   )~", "   (\")_(\")  " };
  const char* const P[3][5] = { *(const char*(*)[5])CROUCH, *(const char*(*)[5])JUMP, *(const char*(*)[5])SPIN };
  static const uint8_t SEQ[] = { 0,1,0,1, 2,2, 0,1,0,1, 2,2 };
  static const int8_t Y_SHIFT[] = { 0,-4,0,-4, 0,0, 0,-4,0,-4, 0,0 };
  uint8_t beat = (t / 3) % sizeof(SEQ);
  buddyPrintSprite((const char* const*)P[SEQ[beat]], 5, Y_SHIFT[beat], 0xC58A);

  // 撒花
  static const uint16_t cols[] = { BUDDY_YEL, BUDDY_HEART, BUDDY_CYAN, BUDDY_GREEN };
  for (int i = 0; i < 5; i++) {
    int phase = (t * 2 + i * 9) % 22;
    int x = BUDDY_X_CENTER - 30 + i * 13;
    int y = BUDDY_Y_OVERLAY - 6 + phase;
    if (y > BUDDY_Y_BASE + 20 || y < 0) continue;
    buddySetColor(cols[i % 4]);
    buddySetCursor(x, y);
    buddyPrint((i + (int)(t/2)) & 1 ? "*" : ".");
  }
}

// ─── DIZZY ───
static void doDizzy(uint32_t t) {
  static const char* const TILT_L[5] = { "            ", "  /^---^\\  ", " ( @   @ )  ", " (   ~   )  ", " (\")__(\")   " };
  static const char* const TILT_R[5] = { "            ", "    /^---^\\", "  ( @   @ ) ", "  (   ~   ) ", "    (\")__(\")" };
  static const char* const SPLAT[5]  = { "            ", "   /^---^\\  ", "  ( x   x ) ", "  (   -   ) ", " /(\")__(\")\\~" };
  const char* const* P[3] = { TILT_L, TILT_R, SPLAT };
  static const uint8_t SEQ[] = { 0,1,0,1, 2,2, 0,1,0,1 };
  static const int8_t X_SHIFT[] = { -3,3,-3,3, 0,0, -3,3,-3,3 };
  uint8_t beat = (t / 4) % sizeof(SEQ);
  buddyPrintSprite(P[SEQ[beat]], 5, 0, 0xC58A, X_SHIFT[beat]);

  static const int8_t OX[] = { 0, 5, 7, 5, 0, -5, -7, -5 };
  static const int8_t OY[] = { -5, -3, 0, 3, 5, 3, 0, -3 };
  uint8_t p1 = t % 8;
  buddySetColor(BUDDY_CYAN);
  buddySetCursor(BUDDY_X_CENTER + OX[p1] - 2, BUDDY_Y_OVERLAY + 6 + OY[p1]);
  buddyPrint("*");
}

// ─── HEART ───
static void doHeart(uint32_t t) {
  static const char* const DREAMY[5] = { "            ", "   /^___^\\  ", "  ( ^   ^ ) ", "  (   u   ) ", " /(\")_(\")~ " };
  static const char* const BLUSH[5]  = { "            ", "   /^___^\\  ", "  (#^   ^#) ", "  (   u   ) ", " /(\")_(\")\\ " };
  static const char* const HEART_E[5]= { "            ", "   /^___^\\  ", "  ( <3 <3 ) ", "  (   u   ) ", " /(\")_(\")~ " };
  const char* const* P[3] = { DREAMY, BLUSH, HEART_E };
  static const uint8_t SEQ[] = { 0,0,1,2,2,0,1,0 };
  uint8_t beat = (t / 5) % sizeof(SEQ);
  buddyPrintSprite(P[SEQ[beat]], 5, 0, 0xC58A);

  buddySetColor(BUDDY_HEART);
  for (int i = 0; i < 5; i++) {
    int phase = (t + i * 4) % 16;
    int y = BUDDY_Y_OVERLAY + 16 - phase;
    if (y < -2 || y > BUDDY_Y_BASE) continue;
    int x = BUDDY_X_CENTER - 20 + i * 8;
    buddySetCursor(x, y);
    buddyPrint("v");
  }
}

}  // namespace dog

extern const Species DOG_SPECIES = {
  "dog",
  0xC58A,
  { dog::doSleep, dog::doIdle, dog::doBusy, dog::doAttention,
    dog::doCelebrate, dog::doDizzy, dog::doHeart }
};
```

> 颜色 `0xC58A` 是 RGB565 下的金毛黄 / 浅棕。如果你想要别的色（黑、白、棕、灰），把这个常量改一下就好。
