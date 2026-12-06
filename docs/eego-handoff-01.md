# EEGO 对接文档 01 · 遥控 24 B 帧与真机界面

**签发**：2026-12-06 ｜ **文档号**：`eego-handoff-01`
**对端**：EEGO（接收端）
**设备基线**：固件 `0.3.9-pico26.12.7-release`（app `232fde92…`、factory `6889de4e…`）
**其他真相源**：APK `6248d4d6…`、发布页 `fcdd8a6`
**适用范围**：遥控事件（24 B STATUS 裸帧）、真机遥控页、体感（倾斜）链路。

> 本文只描述**已经在真机固件里生效**的契约。每一行结论都给出文件 + 行号 + 原文；
> 不引用旧稿，不凭记忆补字段。第 5 节的十条漂移表就是给「旧稿与现状不一致」留的账。

---

## 0. 与 46 批施工的关系（先读这一节）

46 批只改阅读页的进度锚点，**遥控面零改动**：

| 面 | 46 批是否触碰 | 证据 |
|---|---|---|
| `components/push_sink/**`（含 `remote_evt.*`） | 否 | `git diff --stat cca2bc6 -- components/push_sink` 为空 |
| `main/apps/app_remote.c` / `main/apps/rm_tilt_logic.h` / `main/apps/app_remote_tilt.c` | 否 | `git diff --stat cca2bc6 -- main/apps/app_remote.c main/apps/rm_tilt_logic.h main/apps/app_remote_tilt.c` 为空 |
| `main/app/app_main.c` / `main/lock_screen.c` / `main/ui/ui_wallpaper.c` | 否 | 冻结锚 15 件校验 OK（`tools/check_frozen_anchor.sh`） |
| `main/apps/app_book.c` / `main/book/book_layout.{c,h}` | 是 | 46 批施工面，只在阅读页 |
| `CMakeLists.txt` | 只改 `PROJECT_VER` | `0.3.9-pico26.12.7-release` → `0.3.9-pico26.12.8-anchor` |

**结论**：本文所有关于遥控/体感的取证，在发布标签 `v1.9.28-release`（`cca2bc6`）上
逐字节仍然成立；46 批的固件（`26.12.8-anchor`）**尚未发布**，两条 OTA feed 未动，
EEGO 侧按 `26.12.7-release` 对接即可。

---

## 1. 信号对齐：24 B 帧字段表

### 1.1 通道与帧族

- 传输：BLE **STATUS 特征**的裸 notify（与状态帧同一条通道，不同帧族）。
- 帧长：**固定 24 B**（`REMOTE_EVT_LEN 24u`，`remote_evt.h:41`）。
- 帧族：`magic = 0x50 0x52`（`'P''R'`）、`op = 0x1F`、`ver = 1`
  （`remote_evt.h:43-46`）。
- 为什么不用 STATUS 编码器：`push_status_encode` 的上限是 16 B，24 B 帧会被判超长
  直接拒绝（`remote_evt.h:5-9`）。遥控帧因此有独立编码器、独立发送入口，只共用
  STATUS 的 notify 通道。

### 1.2 字段表（逐字节）

| 偏移 | 长度 | 字段 | 取值 / 编码 | 说明 |
|---:|---:|---|---|---|
| 0 | 1 | `magic0` | `0x50`（`'P'`） | 帧族标识 |
| 1 | 1 | `magic1` | `0x52`（`'R'`） | 帧族标识 |
| 2 | 1 | `op` | `0x1F` | 与 STATUS `0x10..0x1E` 零重叠 |
| 3 | 1 | `ver` | `1` | 不匹配由接收端拒收 |
| 4 | 1 | `event` | `1..11` | 事件号，见 1.3 |
| 5 | 1 | `flags` | `0` | 本代恒 0 |
| 6 | 8 | `ts` | u64 LE | 开机毫秒；低 4 B 来自 `millis()`，高 4 B 恒 0 |
| 14 | 4 | `param` | u32 LE | 低 2 位模式 + bit2..3 步长，见 1.4 |
| 18 | 4 | `seq` | u32 LE | 上电从 0 起，不写 NVS，32 位自然回绕 |
| 22 | 2 | `reserved` | `0` | 接收端忽略、不校验 |

编码顺序的原文（`remote_evt.c:26-38`）：

```c
memset(out, 0, REMOTE_EVT_LEN); // reserved[22..23] 恒 0 由清零保证
out[0] = (uint8_t)REMOTE_EVT_MAGIC0;
out[1] = (uint8_t)REMOTE_EVT_MAGIC1;
out[2] = (uint8_t)REMOTE_EVT_OP;
out[3] = (uint8_t)REMOTE_EVT_VER;
out[4] = event;
out[5] = flags;
put_u32le(out + 6, ts_ms);  // ts 低 4 字节
put_u32le(out + 10, 0u);    // ts 高 4 字节恒 0
put_u32le(out + 14, param);
put_u32le(out + 18, seq);
```

### 1.3 事件号（1..9 冻结，10/11 追加）

| event | 名称 | 视频态语义 | 鼠标态语义 |
|---:|---|---|---|
| 1 | `PLAY` | 播放/暂停 | 播放/暂停 toggle |
| 2 | `PAUSE` | 暂停 | 翻页（键面改「翻页」） |
| 3 | `PREV` | 上一 | 光标上移 |
| 4 | `NEXT` | 下一 | 光标下移 |
| 5 | `VOL_UP` | 音量+ | 光标左移 |
| 6 | `VOL_DOWN` | 音量- | 光标右移 |
| 7 | `PAGE` | 翻页 | 轻点（键面改「轻点」） |
| 8 | `BACK` | 返回 | 返回 |
| 9 | `HOME` | 主页 | 主页 |
| 10 | `TILT_L` | 体感左倾 | 体感左倾 |
| 11 | `TILT_R` | 体感右倾 | 体感右倾 |

定义见 `remote_evt.h:50-65`；九键顺序见 `app_remote.c:83-93`。**事件号本身不携带
模式**，同一个键在两种模式下做不同的事，由 `param` 路由（`app_remote.c:245-259`）。

### 1.4 `param` 位域

`app_remote.c:166-172`：

```c
#define RM_PARAM_MODE_MASK 0x3u
#define RM_PARAM_STEP_SHIFT 2
#define RM_PARAM_MEDIA_OVERRIDE 0x10u
```

| 位 | 含义 | 当前取值 |
|---|---|---|
| bit0..1 | 模式 | `0` 视频 / `1` 鼠标 |
| bit2..3 | 步长档 | `0` 大 / `1` 中 / `2` 小（仅鼠标态有效） |
| bit4 | 媒体覆盖 | **41 批废弃，不再置位**；保留位只为识别旧帧 |

发送规则（`app_remote.c:252-259`）：

- `ev1/2`：鼠标态带 `1`，视频态 `0`（toggle/翻页不用步长）。
- `ev3..7`：鼠标态带「模式 1 + 步长」，视频态 `0`。
- `ev8/9`：恒 `0`。
- `ev10/11`：恒带模式（`rm_mode_param()`），视频态 `0`、鼠标态 `1|步长`。

接收端只需取 `param & 0x3` 判模式；**未知值按视频处理**（`app_remote.c:174-176`
同口径）。老接收端只取低 2 位也天然兼容（`app_remote.c:167-169`）。

### 1.5 样例帧

`event=1, flags=0, ts=100 ms, param=0, seq=0`：

```
50 52 1F 01 01 00 64 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00
│  │  │  │  │  │  └──────────┬──────────┘ └────┬────┘ └────┬────┘ └──┬──┘
│  │  │  │  │  │           ts u64 LE        param       seq      reserved
│  │  │  │  │  flags
│  │  │  │  event
│  │  │  ver=1
│  │  op=0x1F
│  magic 'P''R'
```

### 1.6 接收端判据（建议按此顺序）

1. 长度必须 `== 24`，否则丢弃（编码器保证成功恒 24，`remote_evt.h:68-74`）。
2. `[0..1] == 50 52` 且 `[2] == 1F` 且 `[3] == 1`，否则不是本帧族。
3. `event` 必须在 `1..11`；未知事件号忽略但**不要断链**。
4. `seq` 只用于判重/乱序：首帧无条件接受；之后 `diff==0` 视为重复。
   `seq` 不持久化，设备重启归零（`remote_evt.h:76-80`）。
5. `param & 0x3` 判模式；`param` 的步长位只在鼠标态有意义。
6. 体感事件 `10/11` 与按键事件走同一条帧、同一个 `param`，不要另开通道。

### 1.7 发送时机与可靠性

- 遥控帧**不重投**：按键是即时意图，隔一拍补发等于重复触发
  （`push_sink.c:3445-3450`）。
- **不写** `s_last_status`：按键一旦写进状态缓存，只读回退会把按键当状态帧重放
  （`push_sink.c:3441-3445`）。
- 链路未就绪时返回失败并打 `REMOTE_EVT drop event=… not_ready`，**不静默吞掉**
  （`push_sink.c:3470-3476`）。
- 现场对账日志：`REMOTE_EVT seq=%u event=%u len=%u param=%u`
  （`push_sink.c:3503-3505`）。

---

## 2. 真机界面实现（EEGO 侧照此复刻）

### 2.1 入口

设备首页从屏幕顶部边缘向下滑出快捷条 → 点第 5 个圆钮（最右侧、虚线方框图标）
→ 进入「遥控 Remote」页。该钮是**双功能**：首页进遥控，阅读页变框选段落，图标不变，
功能随所在界面切换。发布页原文：`index.html:412-425`、`444`。

### 2.2 版面

- 3 × 3 九宫格，键高 184 px、间距 22 px（`app_remote.c:55-58`）。
- 状态区高 190 px，固定在九宫格下方；`_Static_assert` 咬住 200 px 预算
  （`app_remote.c:61-66`）。
- 九宫格在页眉与状态区之间居中；触控热区比视觉框四边各外扩 4 px，间距 22 > 8，
  相邻热区不重叠（`app_remote.c:274-300`）。
- 状态区一行链路态 + 一行回执 + 两个切换 + 两行退出提示（`app_remote.c:62-66`）。

### 2.3 九键与二态换字

- 视频态键面：上一 / 播放 / 下一 / 音量+ / 主页 / 音量- / 翻页 / 返回 / 暂停。
- 鼠标态逐格换字：上移 / 播放暂停 / 下移 / 左移 / 主页 / 右移 / 轻点 / 返回 / 翻页
  （`app_remote.c:195-235`）。
- **只改显示，事件号一个不变**；接收端靠 `param` 判语义（`app_remote.c:199-201`）。
- 跨态换字先按背景色擦掉九宫格整块，再逐键重画；只重画不擦会在墨水屏上叠字
  （`app_remote.c:421-425`）。

### 2.4 状态区、开关、步长、长按

- 两个切换：体感开关、模式键，均留在墨水屏页面内；手机面板零新增设置项
  （`app_remote.c:1-6`）。
- 短按模式键切模式；**长按 600 ms** 调步长（`RM_LONG_MS 600`，`app_remote.c:161`）。
- 步长只显示「大/中/小」，不显示像素——像素由接收端按屏宽换算（W/12、W/24、W/48，
  夹 20..320），设备显示像素会重演「显示值 ≠ 真实值」（`app_remote.c:188-193`）。
- 切档瞬间提示行临时换成「步长→中/小/大」，1.6 s 后复原
  （`RM_STEP_FLASH_MS 1600`，`app_remote.c:164`、`587-594`）。
- 提示行只写按钮字面表达不了的信息：`长按模式键=调步长`（`app_remote.c:267-271`）。

### 2.5 刷新纪律

- 状态区一律「先 fill 再画」，避免局部刷新残影（`app_remote.c:410-425`）。
- 状态区单行文案**测量先行**：按字模量宽，放不下按码点截断补省略号，绝不越过
  右边界（`rm_text_fit`，`app_remote.c:433-470`）。
- 键面只允许经 `rm_redraw_keys` 重画；`draw_key(` 的直接调用点只有 `render` 与
  `rm_redraw_keys` 两处（结构牙 40b，`app_remote.c:415-417`）。

### 2.6 退出与链路

- 进页即补链路；链路态变化自己刷状态区，不要求退页重进（`app_remote.c:28`）。
- 30 min 补链窗口，10 s 节流重试（`RM_ARM_WINDOW_MS` / `RM_REARM_MS`，
  `app_remote.c:69-73`）。
- 模式持久化，体感开关不持久化：开关是「这一次用不用」，模式是「习惯」
  （`app_remote.c:30`）。

---

## 3. 无体感裁剪（倾斜链路必须整条保留）

> 「无体感裁剪」= 不得为了省事只做九键、把倾斜拿掉；也不得把四道闸简化成
> 「越阈值就发」。下面每一项都是真机调试出来的，缺一项就会误触发或连发。

### 3.1 判定链（四道闸）

`rm_tilt_logic.h:25-29`、`116-151`：

1. **EMA 低通**：`α=0.35`，25 Hz 下约 3 拍收敛，压手抖（`rm_tilt_logic.h:54`）。
2. **同侧保持 ≥ 200 ms**：甩一下不触发（`RM_TILT_HOLD_MS`，`rm_tilt_logic.h:48`）。
3. **触发后冷却 1500 ms**：`RM_TILT_CD_MS`（`rm_tilt_logic.h:50`）。
4. **冷却到期还要回中 < 15°** 才重新武装：歪住不连发（`RM_TILT_REARM_DEG`，
   `rm_tilt_logic.h:52`；执行点在 `rm_tilt_logic.h:122-131`）。

参考轴是**长轴 x**：竖屏文字方向直立时 roll=0°；左右歪 ±25° 触发
（`rm_tilt_logic.h:15-22`、`95-99`）。阈值默认 25°，可在 20/25/30 三档里选
（`rm_tilt_logic.h:41-46`）。

### 3.2 采样与电源

- 采样 25 Hz（`cfg.odr = SC7A20H_ODR_25`，`app_remote_tilt.c:75`）。
- 关 → 删任务 → 传感器下电；不留在「任务停了但传感器还在 25 Hz 空转」
  （`app_remote_tilt.c:6-12`）。
- 体感开关**进页默认关**、退页与断连强制关（`app_remote.c:29`）。
- 开关开着但没链路时，倾斜照发，走 `not_ready` 回执，不静默吞掉
  （`app_remote.c:31`）。
- 倾斜回调在任务上下文，只做「发帧 + 置待回执」，画屏与 NVS 全回主循环
  （`app_remote.c:32-33`）。

### 3.3 事件与 `param`

- 左倾 = `10`，右倾 = `11`；`param` 恒带当前模式（`app_remote.c:512-519`）。
- 接收端按 `param & 0x3` 路由：视频态上下翻页，鼠标态上下翻页（41 批收敛后
  体感不再移光标）（`app_remote.c:11-13`）。
- 不得把 `10/11` 映射成 `3/4` 或另发一条私有帧——事件号是两端唯一共用的语义。

### 3.4 不裁剪清单

- [ ] 事件 `10` 与 `11` 都在。
- [ ] `param` 低 2 位模式随帧携带。
- [ ] EMA + 同侧保持 + 冷却 + 回中重新武装，四道闸齐全。
- [ ] 25 Hz 采样；退页传感器下电。
- [ ] 无链路时倾斜仍尝试发送并回 `not_ready`，不静默。

---

## 4. 取证索引（文件 + 行号）

| 结论 | 文件:行 | 原文（节选） |
|---|---|---|
| 帧长 24 B | `components/push_sink/include/remote_evt.h:41` | `#define REMOTE_EVT_LEN 24u` |
| magic / op / ver | `remote_evt.h:43-46` | `0x50u` / `0x52u` / `0x1Fu` / `1u` |
| 事件号 1..9 + 10/11 | `remote_evt.h:50-65` | `REMOTE_EV_PLAY 1u` … `REMOTE_EV_TILT_R 11u` |
| 字节布局 | `components/push_sink/src/remote_evt.c:26-38` | `put_u32le(out + 6, ts_ms);` … `put_u32le(out + 18, seq);` |
| 独立编码器原因（16 B 上限） | `remote_evt.h:5-9` | `PUSH_STATUS_MAX = 16u` … `24 B 帧…直接拒绝` |
| 三条独立性（不重投/不写状态） | `components/push_sink/src/push_sink.c:3441-3455` | ①不复用 `notify_status` ②不复用 `push_status_encode` ③不排重投 |
| 发送入口 | `push_sink.c:3456-3515` | `push_sink_remote_evt_send2` … `remote_evt_encode` |
| `param` 位域 | `main/apps/app_remote.c:166-172` | `RM_PARAM_MODE_MASK 0x3u` / `RM_PARAM_STEP_SHIFT 2` |
| 模式载荷 | `app_remote.c:236-242` | `p = (mode & 0x3)`；鼠标态 `|= step << 2` |
| 九键 `param` 规则 | `app_remote.c:245-259` | `ev3..7` 鼠标态带模式+步长… |
| 九键顺序 | `app_remote.c:83-93` | `{REMOTE_EV_PREV, "上一", "PREV"}` … |
| 二态换字 | `app_remote.c:195-235` | 鼠标态 `PREV → "上移"` … `PAUSE → "翻页"` |
| 3×3 / 184 px / 22 px | `app_remote.c:55-58` | `#define RM_COLS 3` … `RM_KEY_H 184` |
| 状态区 190 px | `app_remote.c:61-66` | `#define RM_STATUS_H 190` + `_Static_assert` |
| 长按 600 ms | `app_remote.c:161` | `#define RM_LONG_MS 600` |
| 切档提示 1.6 s | `app_remote.c:164` | `#define RM_STEP_FLASH_MS 1600` |
| 测量先行 | `app_remote.c:433-470` | `rm_text_fit`：`max_w` 内截断补省略号 |
| 体感四道闸 | `main/apps/rm_tilt_logic.h:25-29`、`116-151` | EMA → 同侧保持 → 冷却 → 回中 |
| 体感常量 | `rm_tilt_logic.h:41-54` | 25° / 200 ms / 1500 ms / 15° / 0.35 |
| 参考轴长轴 x | `rm_tilt_logic.h:15-22`、`95-99` | `roll = atan2(ay, sqrt(ax²+az²))` |
| 25 Hz 采样 | `main/apps/app_remote_tilt.c:75` | `cfg.odr = SC7A20H_ODR_25;` |
| 入口路径 | 发布页 `index.html:412-425` | 顶部边缘下滑 → 第 5 个圆钮 → 遥控页 |
| 双功能键 | 发布页 `index.html:425` | 首页进遥控 / 阅读页框选段落 |

---

## 5. 十条漂移对照表（旧稿 vs 现状）

> 每行都是「旧值确实在代码历史里存在过」的漂移，不是假设。旧值出处写在括号里。

| # | 项 | 当前值（证据） | 旧值 / 漂移 | 漂移后果 |
|---:|---|---|---|---|
| 1 | 帧长 | 24 B（`remote_evt.h:41`） | STATUS 编码器上限 16 B（`remote_evt.h:5-9`） | 24 B 走 `push_status_encode` 必判超长，手机「发了没反应」 |
| 2 | 帧族 | `50 52` + `op 1F` + `ver 1`（`remote_evt.h:43-46`） | 按 STATUS `0x10..0x1E` 解析 | 帧被当状态帧，事件号读成别的字段 |
| 3 | 时间戳 | `ts` u64 LE，`[6..13]`，高 4 B=0（`remote_evt.c:34-35`） | 旧稿按 4 B 时间戳排布，`seq` 提前到 `[14..17]` | `param`/`seq` 整体错位 4 B |
| 4 | 事件号 | `1..9` 冻结 + `10/11` 倾斜（`remote_evt.h:50-65`） | 34 批基线只有 `1..9`（`remote_evt.h:49-58`） | 倾斜被当未知事件丢弃 |
| 5 | 模式数 | 二态：`0` 视频 / `1` 鼠标（`app_remote.c:11-13`、`157`） | 39 批三态（+网格=`2`）、40 批四态（+阅读）（`app_remote.c:7-11`） | 把 `2/3` 当合法模式，路由到已下线页面 |
| 6 | `param` 语义 | 低 2 位模式 + bit2..3 步长（`app_remote.c:166-172`） | 39/40 批把 `param` 当纯模式值（`0..3`） | 步长位被误判成模式 |
| 7 | bit4 媒体覆盖 | 41 批废弃，不置位（`app_remote.c:169-172`、`651-652`） | 40 批启用（长按 VOL 媒体覆盖） | 旧接收端把普通音量键当媒体覆盖 |
| 8 | 体感参考轴 | 长轴 x：竖屏直立 = 0°（`rm_tilt_logic.h:15-22`） | 短轴 y：0° 在横屏，竖屏钉在 ±90°，两侧同号（`rm_tilt_logic.h:15-22` 原文） | 一侧永不触发、另一侧阈值外反复触发 |
| 9 | 重新武装 | 冷却到期 + 回中 <15° 才再武装（`rm_tilt_logic.h:52`、`122-131`） | 三道闸：冷却到期即可再触发（无 ④；`rm_tilt_logic.h:25-29` 补上了 ④） | 歪住连发，一次倾斜翻好几页 |
| 10 | 发送路径 | 独立 24 B 编码器 + STATUS 裸 notify + 不重投 + 不写 `s_last_status`（`push_sink.c:3441-3455`） | 复用 `notify_status` / `push_status_encode` + 重投 | 按键被只读回退重放；16 B 截断 |

---

## 6. EEGO 侧验收清单

- [ ] 收到 24 B 帧，`magic/op/ver` 三项全对。
- [ ] `event 1..11` 全部有明确落点；未知号忽略但不断链。
- [ ] `param & 0x3` 路由二态；步长位只在鼠标态读。
- [ ] `seq` 判重：首帧接受，`diff==0` 丢弃。
- [ ] 九键在两种模式下的语义与 2.3 表一致。
- [ ] 体感 `10/11` 能用；四道闸没有被简化。
- [ ] 无链路时倾斜仍尝试发送并回 `not_ready`（不静默）。
- [ ] 状态区「测量先行」，长文案截断补省略号，不越界。

---

## 7. 未覆盖 / 禁区

- 本文不覆盖阅读页（46 批施工面），EEGO 侧无需实现进度锚点。
- 不新增事件号、不改 24 B 帧布局、不做 HID。
- 46 批固件 `0.3.9-pico26.12.8-anchor` **未发布**；两条 OTA feed 保持
  `26.12.7-release`，不得据本文自动更新 feed。
- 真机验证（倾斜手感、九键触控容差、状态区截断）仍以肉眼可见动作为准；
  `DELIVER` 类日志只证明「交了桥」，不等于验收通过（`app_remote.c:32-33`）。
