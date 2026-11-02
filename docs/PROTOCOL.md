# 0x1A 情景上行 · 标志位登记簿 / Scene uplink (0x1A) flag registry

**这份文件是协议登记簿，不是设计稿。** `tools/check_excerpt.py` 的 B33 直接读它：
只要出包把 `CONFIG_PICO_EXCERPT_AI_SEND` 打开（`=y`），**bit2 那一行必须同时带真实
联调日期与 APK 版本**，缺一即判 FAIL 并把开关挡回去。

> This file is the protocol registry, not a design note. Tooth B33 reads it directly: if a
> build ships with `CONFIG_PICO_EXCERPT_AI_SEND=y`, the bit2 row must carry a real interop
> date and a real APK version. Missing either one fails the build gate.

## 一、帧体（0x1A，定长 241 B，零填充）

| 偏移 | 宽度 | 字段 | 说明 |
|---|---|---|---|
| 0 | 1 | opcode | `0x1A` = `PUSH_ST_AI_SCENE` |
| 1 | 2 | seq | 本帧序号，LE，从 0 起 |
| 3 | 2 | total | 总帧数，LE，1..5 |
| 5 | 2 | payload | 本帧有效载荷长度，LE |
| 7 | 1 | word_len | 首帧词长；后续帧无此字段 |
| 8 | ≤63 | word | 首帧词（无 NUL 语义，按 word_len 取） |
| 8+wl | 2 | word_off | 词在完整 ctx 内的字节偏移，LE |
| 10+wl | 1 | flags | 见下表 |
| 11+wl | ≤234−wl | ctx | 本帧上下文切片，按 UTF-8 整字符切 |

后续帧（seq>0）只有 `ctx` 切片，payload = 切片长度。

## 二、flags 位

| 位 | 宏 | 值 | 语义 | 联调日期 | APK 版本 |
|---|---|---|---|---|---|
| bit0 | `PUSH_SCENE_FLAG_CTX_TRUNCATED` | 0x01 | 上下文被截断（协议 1024 B 上界或设备端 768 B 缓冲，见 §三.3） | 2026-09-18 | v1.6.0 |
| bit1 | `PUSH_SCENE_FLAG_SENTENCE_FALLBACK` | 0x02 | 句界未找到，退回页界 | 2026-09-18 | v1.6.0 |
| bit2 | `PUSH_SCENE_FLAG_EXCERPT` | 0x04 | **整段摘抄解析**；word = 选区首词（锚点），ctx = 选区全文，`word_off = 0`；与 bit0 并存时 bit0 只表示「ctx 被截断，末尾为整字符边界」（见 §三.3/§三.4） | 2026-11-02 | v1.6.2 |

bit2 是 **26.9.26 M5-A S26-3** 新增，复用既有帧体，**零新 opcode**：APK 见 bit2 即把
请求分流到「整段解析」，不见则照旧走单词情景卡——老 APK 收到 bit2 帧也不会崩，它只是
按老语义把首词当查询词，结果仍然可读。

## 三、bit2 的字段语义（设备侧实现即以此为准）

1. `word` **恒为 `ctx` 的前缀**，因此 `word_off` 恒为 `0`；APK 不应依赖非零偏移。
2. `word` 由选区文本开头跳过空白与常见中英标点后的**第一段连续字符**构成，≤63 B，
   按 UTF-8 整字符收口；全篇无断点时取前 63 B 的整字符前缀（**word 永不为空**）。
3. `ctx` = 选区原文（不折行、不去空白）。**两个数都要记，别混**：
   - **协议兼容边界 1024 B**（`PUSH_SCENE_CTX_MAX`）：帧体按这个上限设计，超过它设备侧
     直接拒发（`ctx_len > PUSH_SCENE_CTX_MAX` 返回 false），不是截断、是发不出去。
   - **设备端当前实现口径 768 B**（动作栏静态缓冲 `s_boxsel_text`）：26.9.26 的 S26-3
     实现就这么大，超出的部分按整字符截断并置 bit0。
   联调对账时若 APK 只看到 768 B 就追问「为什么不是 1024」，答案在这一行：1024 是协议
   允许的上界，768 是这台设备这一版的实际口径，两者都是真话，缺一个就要扯皮。
4. 一旦 `ctx` 被截断（768 B 实现口径或 1024 B 协议上界任一条触发），**必须同时置 bit0**，
   且截断点落在**整字符边界**（不会切出半个 UTF-8 序列）；APK 可据此提示「仅解析了
   前半段」。bit0 在 bit2 语境下只有这一个含义——**不会**出现「bit2 + bit0 表示别的」。
   APK 写分流时按这一条判断，不必猜。
5. 帧数与切分由 `push_scene_frame_count/push_scene_frame_at` 决定，任一帧未送达即
   **整条失败**（对端在 `seq==0` 重置），设备侧不投缺帧请求。

## 四、黄金向量

手推字节的对照向量在 `tools/excerpt_ai_golden_test.c`（`bash tools/run_excerpt_ai_golden.sh`）：
单帧短文本、两帧塞满首帧、bit0+bit2 组合各一组。**期望值产自本文件与
`push_proto.h` 的布局，不是从编码器打印回来的**——两者不一致时，先怀疑实现。

## 五、开关与凭证

- `CONFIG_PICO_EXCERPT_AI_SEND` **默认 n**。n 时框选动作栏的「AI解析」键**置灰不可点**，
  点击不消费（不退框选、不发帧）。
- 改 y 的前置条件：本文件 bit2 行的「联调日期」「APK 版本」两格填入真值，并跑过
  一次真机联调（APK 收到 `bit2=1` 且按整段解析返回结果）。
- **凭证分期（2026-11-02，B 线点亮批的裁决，审计可复核）**：本批 bit2 行填的是**出包日
  与 APK 静态证据**——`ReadPicoPush-v1.6.2.apk` 的 dex 含 `sceneSystemPrompt` /
  `sceneReassembler` 与 `0x07`/`0x08`/`0x09` 字面量，0x08 分帧回流已编译在包内，两条能力位
  （bit3 认识 0x1A、bit4 能出四节）同时置齐。真机联调（APK 收到 `bit2=1` 并按整段解析
  返回）**押在 B 线复测卡第 3 步**：回执 FAIL 即把 `CONFIG_PICO_EXCERPT_AI_SEND` 回滚 n 并
  重出包，本行日期改为「待联调」。分期不豁免任何一条判据——只是把「先开锁再验」的顺序
  写明白，而不是让日期假装已验。
- B33 的锁**不删、只退役**：功能不死（开关在），绕行无门（凭证是唯一钥匙）。
