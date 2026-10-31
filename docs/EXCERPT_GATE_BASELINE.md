# 26.9.26 M5-A 门禁清单（冻结 baseline）

**冻结日期**：2026-10-31（S26-3 同日增补；S26-4 收口再增补；**S26-5 换血后重冻结**）｜ **适用**：S26-2 ~ S26-5 回归基线
**冻结理由**：M101 的教训——清单不冻结，靶点照样漂。常量写在用例里会被改走，
清单没写下来就会被扩得很随意。以下条目改动**必须提交说明**，不得静默增删。

## 一、S26-1 摘抄落盘 · 宿主用例（tools/excerpt_store_host_test.c，13 组）

| # | 用例 | 覆盖纪律 |
|---|---|---|
| 1 | case_refuse_new | 队列满拒新、十条不少、不得假亮勾、被拒条目不落卡（11 连摘） |
| 2 | case_no_mem | PSRAM 申请失败 = 拒新 + 不得入队 |
| 3 | case_utf8_boundaries | 中文 3B / emoji 4B / 正好卡上限 / 混排，**整行 UTF-8 合法性** |
| 4 | case_missing_dir | 目录缺失 → 首次冲账靠 mkdir 自愈；目录再被删仍能自愈 |
| 5 | case_half_line **（S26-5 换血）** | 短写 / flush 失败 → 残行补 `\n` 收口 + 弃 + 弃计数 +1 + 不亮勾；弃完之后队列照常干活、不泄漏 |
| 6 | case_mount_yield | 挂载后 5s 让行窗（边界 10,000 / 14,999 / 15,000 ms） |
| 7 | case_one_per_slot | 一个家务片至多落一条 |
| 8 | case_line_budget | 长书名 + 长正文：单行恒 ≤1,023B，实测 889B |
| 9 | case_seq_and_fields | `[书名] p=页 #序号 内容` 字段与开机序号递增 +1 |
| 10 | case_mount_backlog **（S26-4）** | 插卡 + 9 条积压 + 立即回书架：窗口内零字节写入、窗口外一片一条按序冲完、九行不重不漏、拔插重起窗口、空队列插卡不产空转 |
| 11 | case_two_beats **（S26-4）** | 两拍时序：存后立翻（落盘前不许有勾）/ 落盘后翻（勾一次消费即清、三条积压逐条对应） |
| 12 | case_pre_write_failure **（S26-5）** | 写入前失败（open / mkdir 非 EEXIST）= 零字节 → 留队、不亮勾、**必须留 W 日志**（26.9.28 连一行都没有） |
| 13 | case_durability_branches **（S26-5）** | 持久性三档：fsync+close 都失败 → 留队；fsync 失败但 close 成功 → 算成功；close 单独失败 → 算成功。判据是同一条不变式「留队 ⟺ 卡上可见内容不含本行」 |

**冻结常量**（用例内静态断言，改实现必须改紫色✓… = 必须显式改这两个地方）：
`EXCERPT_QUEUE_MAX=10 / TITLE_MAX=160 / TEXT_MAX=700 / LINE_MAX=1024`

**运行**：`bash tools/run_excerpt_host_tests.sh`（ASAN+UBSAN，`-Werror`）

**桩纪律（S26-5 新增，永久）**：桩的**每个参数要么断言、要么显式声明不关心**。
26.9.28 的桩把 `path` `(void)` 掉，而 path 正是唯一错的东西——那种绿没有意义。
现在 `ex_mkdir` / `ex_open_append` 都断言路径以 `/sdcard/` 开头。

## 一·五、IO 契约用例（tools/excerpt_io_contract/，S26-5 新增，常驻）

桩层测逻辑，这一层测**桩与真系统之间的契约**。用设备同源的 `ff.c` 在 RAM 盘上跑
（`tools/run_excerpt_io_contract.sh`，找不到 IDF 时打印 SKIP）。

| # | 用例 | 钉住什么 |
|---|---|---|
| A | vfs-path-is-foreign | 裸 FatFs 收到 `"/sdcard/..."` 恒 `FR_NO_PATH`；且它把 `/sdcard` 当成卡根下一个**可创建**的目录名 |
| B | failed-open-frees-fp-buf | `f_open` 早失败时**真的**会 `ff_memfree(fp->buf)`；清零 FIL 走同一路径不产生陌生释放 |
| C | drive-prefix-works | 清零 FIL + `"0:/..."` 能写通并回读一致 |
| D | 常量冻结 | `FR_OK/FR_NO_PATH/FR_NO_FILESYSTEM/FR_MKFS_ABORTED` 数值与 `FF_USE_DYN_BUFFER=1` 静态断言 |

## 二、S26-1 变异靶点（tools/run_excerpt_mutations.sh，17 条，必须全 killed）

| 靶 | 变异内容 |
|---|---|
| M101 | 队列上限漂移 10→11 |
| M102 | PSRAM 失败不拒新 |
| M103 | 冲账不再先 mkdir（目录被删永不愈合） |
| M104 | 忽略 fsync 结果（失败假装成功） |
| M105 | 半行也当成功（弃档整段跳过） |
| M106 | 一个家务片抽干整队 |
| M107 | 取消挂载让行窗 |
| M108 | UTF-8 截断不回退（切半个汉字） |
| M109 | 不拒空文本 |
| M110 | 书名不按 160B 硬截 |
| M111 | 开机序号不递增 |
| M112 | 不打 `[截]` 标记 |
| M113 | `fopen` 不带 append（覆盖历史） |
| M114 | 落盘成功不置 saved 闩 |
| M115 **（S26-5）** | 尾巴不再 `fsync`（先写后亮的物理心跳被拿掉） |
| M116 **（S26-5）** | 路径改回盘符 `"0:/..."`（26.9.28 那个错，原样重犯） |
| M117 **（S26-5）** | `fclose` 失败也留队（数据已持久却重试 = 写重复行） |

**串行纪律**：与其他变异脚本共用工作区，并发会互相覆盖备份（26.9.24 事故）。

---

## 二·五、push_sink 侧的靶点与用例（26.9.30 待上线，**登记即冻结**）

状态：**未上线**。26.9.29 包冻结期只读，push 任何改动都是 bin 改动。本节先登记编号与判据，
落码时按此对表，不许"写了再想编号"。

**为什么先登记**：M101 的清单教训——靶点清单漏一条，下一轮就变成"记得的在跑、不记得的没人知道有没有跑过"。
登记成本一条一行，漏登记成本是一次假绿。

| 靶 | 变异内容 | 咬哪条用例 |
|---|---|---|
| M118 | 删掉"捡回"分支（提交拍 0 或开机清理，共两处） | 18 / 19 |
| M118b | 删掉拍 2 失败后的回滚分支 | 14 |
| M119 | 删掉提交前的 `book_release_hold()` | 15 |
| M120 | 欠账包未补写就处理新包（字节序） | 16 |
| M121 | 删掉 `part_rewind()` 里的 `truncate`（只 fclose 重开） | 16c |
| M121b | 删掉 `try_adopt()` 里的 `s_part_len = nv.received`（起点不赋值） | 16e |
| M122 | 删掉 `exec_actions()` wrapper 尾部的 `part_close()` 收口 | 21 / 22 |

| # | 用例 | 断言要点 |
|---|---|---|
| 14 | 拍 2 两次 `rename` 都失败 → 回滚 | `push.txt` 可读、内容是**旧书**；`.bak` 在；回 `ERR` |
| 15 | 读者开着 text → 提交 | 先 `book_release_hold` 后 `rename`；释放后 `holds==false` |
| 16 | ①即时重试成功 ②进欠账后被 drain 补上 ③drain 也失败 | ①② `.part` 与原始流**逐字节相等**；③ 回 `ERR`、句柄已关（`s_part==NULL`），而 `.part` **保留**（CANCEL 不删，留给 `try_adopt` 续传） |
| 16c | `fwrite` 返 `len-3`（部分落地），`truncate` 正常 | 重试前 `truncate` 参数 == 本包起点；最终流无重复字节 |
| 16d | 短写 + `truncate` 返 `EIO` | 返回 `false` → `CANCEL`；**不许进欠账态** |
| 17 | `.bak` 残留 + `push.txt` 在 → 提交 | 拍 0 清掉 bak，提交成功 |
| 18 | `.bak` 在 + `push.txt` 不在 → 提交 | 先 `rename(BAK→TEXT)` 再走拍 1/2，新书完整 |
| 19 | `.bak` 在 + `push.txt` 不在 → 开机清理 | `push.txt` 回位、内容==旧书；**`remove` 调用次数为 0** |
| 20 | 直接调 `exec_actions(COMMIT)` | `take_commit_request()==true`，且 `rename/remove/fclose` 次数全为 0 |
| 16e | `nv.received=10000` → adopt → 首包 `fwrite` 返 `len-3` | `truncate` 参数 **== 10000**（不是 0）；`[0,10000)` 前缀逐字节完好；重写后总长 == 10000+len |
| 21 | RECEIVING → `PUSH_EVT_DISCONNECT` → 立即重推 | 断连返回后 `s_part==NULL`；随后 `try_adopt()` 的 `truncate` **成功**，按 `nv.received` 续上 |
| 22 | PROCESSING → TICK 宽限到期 | 同上：`s_part==NULL`，再次 ARM 的 adopt 成功 |

对应的静态牙见 §三 B40（`(void)` 禁列 + 成品路径零 remove/truncate，**先剥注释再匹配**）与 B41（`exec_actions` **及 `exec_actions_body`** 两个函数体都零存储调用——只判 wrapper 会假绿）。

## 三、结构牙

| 牙 | 文件 | 判据 | 验咬记录 |
|---|---|---|---|
| B31 | tools/check_boxsel.py | ① 出口函数体必须 `boxsel_reset()` + `APP_REDRAW_PAGE`；② 裸 `boxsel_reset()` 只许出现在 `boxsel_exit()` 内；③ `boxsel_action()` 每个 return 必须带 BOXSEL_EXIT_ 标签（S26-3 起允许单层委托，但被委托的助手逐条同审——委托不洗标签） | 上线即咬出 on_key/on_key_long 两处真无标签出口；三例假违规全咬、现场还原；S26-3 补第四例（`boxsel_ai_send` 裸返回 APP_REDRAW_NONE）被咬 |
| B32' | tools/check_excerpt.py | ① 文件 IO 只准出现在白名单（**S26-5 起清空**——本仓已无裸 FatFs 落盘点；旧 `push_sink.c` 条目本就是错的，它一直用 VFS，只是注释在讲 f_write/f_sync）；② **点击路径函数体**（boxsel_action/boxsel_touch/on_key/on_key_long）禁 IO 与 tick；③ 反证：on_tick 必须驱动 excerpt_footer_tick | 两例假违规（点击路径 tick、家务片不驱动）全咬、现场还原 |
| B33 | tools/check_excerpt.py | sdkconfig 放开 bit2(=y) 时，**docs/PROTOCOL.md 的 bit2 那一行**必须同时带真实联调日期（YYYY-MM-DD）与 APK 版本（vX.Y.Z），缺一强制回 n；占位词（待联调/待定）一律不认 | 牙先于码（S26-3 才写发送逻辑）；S26-3 收紧为「同一行 + 真值」，正反两向各验一次（y+占位 → 咬；y+真凭证 → 放行） |
| B34 | tools/check_excerpt.py | ① `PUSH_SCENE_FLAG_EXCERPT` 的每一处都必须在 `#if CONFIG_PICO_EXCERPT_AI_SEND` 里；② 至少有一处 `push_sink_ai_scene_send(` 在该守卫内；③ `boxsel_draw` 与 `boxsel_touch` 都必须调 `excerpt_ai_enabled()`（置灰的**画**与**不消费**同源）；④ **按键线（S26-4）**：`on_key` / `on_key_long` 不许调 `boxsel_action()`（实体键只许关框选，不许按动作栏键） | S26-3 上线即验三例假违规全咬、现场还原；S26-4 补第四例（on_key 里插 `boxsel_action(0)`）被咬 |
| B35 | tools/check_excerpt.py | **挂载接线（S26-4）**：`poll_media()` 里让行必须挂在 `if (gained)` 上；且 `if (ready)` 块内不许出现 notify（那是每拍重起窗口，队列永不落盘） | 两例假违规被咬（改挂 ready / 删掉调用）；排版容忍验过一次（带花括号仍 PASS） |
| B36 | tools/check_excerpt.py | **页脚契约（S26-4）**：① `reader_footer_band_paint()` 必须调 `excerpt_footer_prefix()`（常显的载体）；② 该函数必须读 `excerpt_store_pending()`（常显的真值）；③ 回执必须「设时盖页号、画时比页号」（`excerpt_hint_set` 写 `s_excerpt_hint_page = s_page`，前缀比较 `== s_page`） | 两例假违规被咬（去掉页号比较 / 页脚带不画前缀） |
| B38 **（S26-5）** | tools/check_excerpt.py | **路径口径**：① `main/` + `components/`（第三方 `espressif__*` 除外）禁裸 FatFs 调用（`f_open/f_write/f_read/f_sync/f_close/f_mkdir/f_opendir/f_closedir/f_stat/f_unlink/f_rename/f_getfree/f_mount/f_lseek/f_truncate`）与 `#include "ff.h"`；白名单只剩 `components/read_pico/read_pico_sd.c`（SD 驱动层：盘号运行期由 `ff_diskio_get_pdrv_card()` 取、路径 `"%u:"` 拼）；② `excerpt_store.c` 必须 `ex_sync`→`fsync(fileno())`、`fopen "ab"`、`mkdir` 返回值被判；③ `EXCERPT_PATH` 必须以 `/sdcard/` 开头。**挂载点改名时本牙同步** | 上线即验：M115/M116 各被咬一次；另手工验一例（`f_open` 插回业务代码 → 红） |
| B39 **（S26-5）** | tools/check_release_claim.py | **出包口径**：台账最新一行不是 `PASS`/`CARRIED` 时，出包说明"状态"列不许写「生效」（只许「待验证」）。不给文件 = 打印 SKIP | 上线即验：拿 26.9.28 那份原件跑一次（PENDING + 全量生效 → 红），改后放行 |
| B37 | tools/check_excerpt.py | **回执等级（S26-4）**：每个 `excerpt_hint_set()` 调用都必须带等级；`已存 ✓ / AI 已发` = INFO，`未发送 / 摘抄已满 / 内存不足 / [截] 已按上限摘录 / **存储失败**（S26-5 四分法②档）/ 无选中文本` = ALERT；设置函数必须实现「ALERT 不被 INFO 顶掉」 | 两例假违规被咬（`摘抄已满` 记成 INFO / `已存 ✓` 丢等级）；S26-5 补「存储失败」入 ALERT 清单 |
| B40 **（登记，未上线）** | tools/check_excerpt.py（待加） | **写返回不许被吞**：`main/` + `components/`（vendor 除外）内 `(void)` 不许套在 `fwrite` / `fputs` / `fprintf` / `fflush` / `fclose` / `fsync` / **`rename`** 上。暂留白名单 `push_sink.c` 五处（:423 :424 :469 :999 :1015），目标 `26.9.30`，改完清零。**为什么不锁 `fsync`**：`fclose` 内部就有 `f_sync`，18 处靠它收口合法；锁 `fsync` 一次误咬 18 点，锁 `(void)` 只咬 5 个真缺陷。**为什么 `remove` 不在禁列、`rename` 在**：`(void)remove(.part)` 失败可自愈（下次 `try_adopt` 再删），`(void)rename(BAK→TEXT)` 失败是唯一数据停在用户看不见的名字上、不自愈。另加：**成品路径（`PUSH_TEXT_PATH` / `EXCERPT_PATH`）零 `remove` / `truncate`**，`strip_comments()` 后再匹配 | 未上线。上线条件：与 `push_sink` 修复同一提交，不许"牙先红着等修"。预演数据见 `26.9.29-push_txt-调查-20261031.md` §十二；判据修订与靶点/用例登记见 §二·五 与 `26.9.30-push-执行计划-20261031.md` §十二 |
| B41 **（登记，未上线）** | tools/check_excerpt.py（待加） | **提交不在 BLE 任务里**：`exec_actions()` **与 `exec_actions_body()`** 两个函数体内都零 `rename(` / `remove(` / `truncate(` / `fclose(` / `do_commit`（`strip_comments()` 后按大括号配平取函数体）。**必须管两个**：commit 1 已把 `exec_actions` 拆成 wrapper（只做 `body(act)` + 按状态 `part_close()`）+ body，只判 wrapper 时 `part_close` 不在禁列、判据当场假绿。四拍搬进 `push_sink_run_commit()` 之后，这个函数本来就该只剩状态机 + 投递。**为什么不咬"COMMIT 分支内"**：切块要处理嵌套 `{}`、提前 `return`、`else if` 链，脆的判据等于没判据；"整个函数体零存储调用"是它的充分条件且好判 | 未上线。上线条件同 B40（与修复同一提交）。与用例 20 分工：B41 静态防"回填 `do_commit`"，20 行为防"执行体被拆散"。**预演（commit 1 `a06a261` 之后实测）**：wrapper 零命中；`exec_actions_body` = `:1157-1260`，不剥注释 2 处、剥后 1 处（`:1227` 是注释 `previously a failed rename (EEXIST)…`，`:1230` 是 `do_commit()`）。前者正是 M115 那种骗法的同族；剥后那 1 处由 commit 2（封送）消掉 |

白色清单以外的任何新增都得同时改清单与提交说明——**双留痕**。

> **B41 的登记理由（2026-10-31）**：§八 验收判据 3 写着"静态牙 + 用例 20 双向咬"，但 §六.2 的牙表里
> 当时没有对应条目——判据声称存在的东西必须真存在，否则下一轮读判据的人会以为已经被咬了。
> 这是"清单漏一条"（M101 教训）的另一种形态：不是漏靶点，是**漏牙**。

> **B40 的登记理由（2026-10-31，审计 §四 建议级）**：B38 管的是**用哪套词汇**（禁 `f_*`），
> 管不到**用了正确词汇之后有没有检查返回**。实测本仓 21 处业务写点里 7 个写文件、20 处调用
> 都检查了返回值，唯独 `push_sink.c` 五处 `(void)` —— 说明这条纪律是被自然遵守的、只是没长成牙，
> 于是唯一不守的那处一直没被发现。缝隙真实存在，但远比"没人守"要窄。

## 四、S26-2 接线清单（宿主测不到，靠牙 + 符号 + 真机）

- 符号核对：产物 ELF 必须含 `excerpt_store_enqueue / pending / take_saved / tick`
  （**S26-4 起 `notify_mounted` 也必须在**——它由 `poll_media()` 的 `gained` 边沿调用，
  缺席就是让行窗口根本没接上）
- 真机冒烟：存一条 → SD 上见文件（行为级兜底）
- 时序验证：存后立翻 vs 落盘后翻，回执都挂当前页页脚
- 「半接线」防线：以上两条同时成立才算接线完成

## 五、S26-3 bit2 黄金向量（tools/excerpt_ai_golden_test.c，3 组）

**规则**：期望字节由**人按布局手推**（spec 侧），固件编码器的输出必须逐字节等于它；
不一致时先怀疑实现。运行：`bash tools/run_excerpt_ai_golden.sh`（ASan/UBSan，`-Werror`）。

| # | 向量 | 手推要点 |
|---|---|---|
| 1 | 单帧短文本 | word="读"(E8 AF BB)、ctx="读书破万卷。"(18B)、payload=25=0x19、flags 落在 out[13]=0x04 |
| 2 | 两帧塞满首帧 | word="ab" → 首帧 ctx 预算 228；payload=234=0xEA，ctx 恰好铺满 [13,241)；帧1 payload=3 |
| 3 | bit0+bit2 组合 | flags=0x05；首帧 flag 偏移 = 10+word_len；后续帧不带 flags |

冻结断言（编译期）：`PUSH_SCENE_FLAG_EXCERPT == 4`（bit2，值不许漂）、
`PUSH_ST_AI_SCENE == 0x1A`（零新 opcode）、`PUSH_ST_SCENE_FRAME_MAX == 241`。

## 六、S26-3 形态与宽度预算（书面定案）

**AI 按钮形态：置灰不可点**。`CONFIG_PICO_EXCERPT_AI_SEND=n` 时边框与字一起用
`UI_GRAY_LIGHT`，命中被 `boxsel_touch` 挡下（不退框选、不发帧）。S26-2 交付的
「可点 + 页脚『AI 解析未开放』」按形态偏差归档作废。

页脚多警示并存宽度预算（24 px 字号，CJK 全宽 24、ASCII 半宽 12 的保守模型）：

| 档 | 内容 | 模型宽度 | 何时采用 |
|---|---|---|---|
| L0 | `未保存 · 回执 · 待落盘 N · ` | 96+102+126 = **324** | 默认 |
| L1 | `未保存 · 回执 · 待N · ` | 96+102+78 = **276** | L0 超预算 |
| L2 | `未保存 · 待落盘 N · ` | 96+126 = **222** | L1 仍超 |
| L3 | `未保存 · 待N · ` | 96+78 = **174** | 回执让位后仍超 |

可用宽度 = 728 − 进度串（最坏 ≈270）− 16 ≈ **442 px**；扣留章节名 6 个全宽字
（144 px）后前缀预算 ≈ **298 px** —— L0 放不下、L1 刚好，所以降级链不是摆设。
运行时用 `ui_text_fixed_width_px()` 现算，不信任上表；**未保存与待落盘任何一档都不丢**。

## 七、S26-4 收口（挂载让行 / 回执等级 / 页脚两半）

**7.1 挂载让行接在边沿上。** `main/app/app_loop.c` 的 `poll_media()` 在
`gained`（`!*mounted && ready`）那一拍调 `excerpt_store_notify_mounted(ctx->now_ms)`，
窗口 5 s 由家务片状态机计（`EXCERPT_MOUNT_YIELD_MS`），**不起软件定时器**。
边沿由三处同时看着：B35 静态牙、`tools/app_loop_host_test.c` 的「无卡→插卡→继续在位」
三样本（计数必须恰好 1，`if (ready)` 写法会数出 2）、`case_mount_backlog` 行为用例。

**7.2 回执等级：坏消息优先。** `excerpt_hint_set(text, cls)` 两参数，
`EXCERPT_HINT_ALERT` 不会被 `EXCERPT_HINT_INFO` 顶掉（同级可互相顶掉，最新为准）。
这不是 y 才有的问题：n 口径下「超长摘录 `[截]` + 同一拍冲账成功 `已存 ✓`」已经能撞上。

**7.3 页脚的两半。** 持久警示（`待落盘 N`）靠页脚带读队列深度，天然每页常显；
回执靠「设时盖页号、画时比页号」按页作废。两半各自有牙（B36）、各自有真机步（见交付
文档「真机四项」）。

**7.4 仍是红线的两条。** largest 对照「稳态 −128B」预期、`_heap_start` 一字不动
（−512B 红线不动）。S26-4 只加一个 `uint8_t` 静态量，若 `.bss` 落到 padding 里则为 0。

## 八、框选变异（tools/run_boxsel_mutations.sh，9 靶点，必须全 killed）

**为什么在这里**：这套变异扫描从 S26-2 起就在跑，但它一直只活在脚本里——**门禁套件
也要冻结**，新增的门禁和新增的牙同标准：清单进基线、靶点入册、每次交付必跑。否则
「9/9 killed」只是一个没人能复核的数字。

| # | 靶点（被打掉的判定） | 破坏后的产品症状 | 谁擒 |
|---|---|---|---|
| M1 | 去掉单指早退 `if (boxsel_active()) return boxsel_touch(...)` | 框选态下事件漏到翻页 / 点词 | 结构牙 E-S2（`check_boxsel.py`） |
| M2 | 反向选不交换（`if (0)` 顶掉条件） | 先点后行再点前行，选区错位 | `boxsel_host_test` E-R1 |
| M3 | 超时边界 `<` 改成 `<=` | 到点不过期 / 提前一格过期 | `boxsel_host_test` 超时边界 |
| M4 | 删掉容量检查 | 装不下也写半截（截断拷贝） | `boxsel_host_test` |
| M5 | 句首不跳行首缩进 | 全角空格被选进句子 | `boxsel_host_test` |
| M6 | 尾点不含句末标点 | 句子在标点前被截断 | `boxsel_host_test` |
| M7 | 跨页不截断 | 选区越过页尾跑到下一页 | `boxsel_host_test` |
| M8 | 英文句号不判后跟空白 | `3.14`、`Mr.` 被切成两句 | `boxsel_host_test` |
| M9 | 反色底退回裸 `line_width` | 两端对齐后右侧少盖半个字（26.9.11 原样） | `book_layout` 宿主测试 |

**运行方式**：`bash tools/run_boxsel_mutations.sh`（自动备份/还原三个源文件）。判据是
「每一条都必须 caught」，输出 `-- caught: 9 / 9 --` 与 `all mutations caught`。
**残留意**：脚本用 `trap` 还原 + 每例后立刻恢复，可与其他门禁并行；但**同一源文件上
的变异必须串行**（26.9.22 曾因并发导致 M43 残留、bin 作废——那条教训现在写进基线）。

## 九、S26-4 结账：账期、门禁条数、归档（2026-10-31）

1. **登记簿有账期**：`tools/KNOWN_FAILURES.md §7` **五套**黑测试（`ui_kit` /
   `book_ui` / `book_layout_draw` / `sd_media_guard` / `home_recent`）逐条登记影响面、
   补偿方、还账触发、还账日期；`tools/check_known_failures.py` 校验字段齐全、
   **条数等于所有 runner 里的 `# known-fail: KF-x.y` 标记数**、**无过期条目**、
   **每个放行点被一条标记认领**（第四方向，`tolerant` 调用与内联 `KNOWN-FAIL` 分支
   两种形态都扫，一条标记只认领一个，反向咬悬空标记）。
   到期未还账 = 门禁红，不存在「永久登记」。共十例验咬：六例账本方向（删行 / 过期 /
   空字段 / 「永久」/ 非日期 / 空账）+ 四例第四方向（无标记的 tolerant 调用 /
   内联分支丢标记（ui_kit 原样）/ 一条标记罩两个放行点 / 悬空标记），外加一例反向
   不误咬（注释里提 `KNOWN-FAIL` 不算放行点）。
2. **门禁打印条数**：`run_book_management_tests.sh` 开头打
   `known-failures: N registered (earliest due …)`，两个 runner 末尾各打
   `known-failures: N tolerated this run`。同一屏里对得上（5 = 1 + 4）。
3. **检查单显式结账**：`docs/AI_LINK_PREFLIGHT.md` 的 send 非阻塞性拆成三格
   （静态 ✓ / 真机时延 ✗ / 防御性 init ✗），✗ 必须带「谁在什么时候做」。
4. **归档**：门禁日志（含上述两条 `known-failures` 行）与三树哈希、`.bss` /
   `_heap_start` 台账一并存入出包记录，让「绿」保留它当时的含义。

## 十、候选包的有效性边界（2026-10-31 定档：验收对象是当时的 bin）

**为什么单列一节**：物理六步的结论只对**跑六步当时的那个 `Read_Pico.bin`** 成立，不对
「某个版本号」成立。不写死这一条，11-14 还账那天「包变了六步还算不算」必成扯皮账；写死之后，
争的是事实（sha256 同不同），不是记忆。

**分类（唯一判据 = sha256，不看版本号、不看 changelog 措辞）**

| 变更类型 | 六步结论 | 台账状态 | 附加要求 |
|---|---|---|---|
| bin 不变（文档 / harness / 登记簿 / 结构牙） | 可沿续 | `CARRIED` | 理由 ≥10 字符，且上一行 sha256 相同 |
| bin 变一字节（产品代码 / Kconfig / 编译选项） | **作废重跑** | `PENDING` 或 `VOID` | 不许写 `CARRIED` |

**载体与牙**

- 台账：`docs/ACCEPTANCE_LEDGER.md`（`PENDING` / `PASS` / `CARRIED` / `VOID` 四枚举，理由一律必填）；
- 牙：`tools/check_pkg_validity.py`，已接进 `run_book_management_tests.sh`（紧跟账本牙）：
  ① 最新一行的 sha256 必须等于当前构建产物（`build_*/Read_Pico.bin` 中 mtime 最新那份）；
  ② `CARRIED` 必须真沿续（上一行 sha256 相同 + 理由够长），**bin 变了写 `CARRIED` 即红**；
  ③ 日期 `YYYY-MM-DD` 且不晚于今天；④ 状态只认四个词；⑤ 无产物打印 `SKIP`（**必须可见**，不静默）。
- **验咬六例（五咬 + 一反）**：⑫ bin 变了还写 `CARRIED`（同时报「沿续非法」与「台账 ≠ 产物」）/
  ⑬ `CARRIED` 理由写「ok」/ ⑭ 第一行就 `CARRIED`（没有可沿续的上一次）/ ⑮ 状态写成「沿用」
  （枚举外）/ ⑯ 送验日期写到 2027-01-01 / ⑰ 合法的 `CARRIED`（sha 相同 + 理由充分）**不咬**。

**与门禁的关系**：这条牙不判「六步有没有跑」（那是人的证据），只判「声明与产物是否同一个
东西」——**声明可以撒谎，哈希不行**。它进的是每次全门禁，不是出包清单：绑错对象这件事，
越早发现越便宜。



---

## 十·五、档案合流说明（2026-10-31 立：一个档案管）

从本节起，**本文件（26.9.30 主线工作树内的这一份）= 唯一在册门禁档案**，覆盖两条车道：

| 车道 | 分支 | 节 |
|---|---|---|
| 26.9.29 / 26.9.31a（掉盘） | `fix/pico26.9.31a-sd-deadlock` | §十一 ~ §十四 |
| 26.9.30（push 四拍 / DMA 观测） | `wip/pico26.9.12-boxfix` | §二·五、§十七 |

**31a 分支里的同名文件是出包时的冻结快照**（`read-pico-pico26.9.31a-acceptance.zip`
包内那份），内容停在 §十六；它不随主线增补，也无须追平——包内文件与包一起冻结，
这正是「声明与产物是同一个东西」的反向要求：**封版快照不许事后改写**。

合流前的事实（留档，免得被读成「本来就是这样」）：两份文件曾各自增补，主线从 §十
直接跳到 §十七，编号断裂六节——**哪一半都不是完整档案**。审计「分支两线的门禁资产
一个档案管」这条，在文档层面曾经是分裂的；本节把 §十一~§十六 并入主线，编号回复
连续（一 → 十七），此后新节只加在本文件。

---

## 十一、26.9.31a 物理拔卡死锁（S1–S4 / M123–M126，2026-10-31 冻结）

**为什么这一节进基线**：本轮真机把「在看书界面物理拔卡」打成了两件事——屏幕弹回书架（观感
即闪退），以及**插回后彻底不认卡、必须重启**。后者的判据此前一条都没有：`sd_probe_host_test`
只模拟「卡没了 → 掉盘 → 重挂」的事件序列，真机给的是「CD 弹跳 + 首发挂载失败 + 封面任务在读」
的状态交叠。四条用例咬的就是这个交叠，不是任何一个事件。

| 用例 | 造什么 | 断言 | 现场对应 |
|---|---|---|---|
| S1(a) | 3 次采样里第 2 次 absent | `sd_present_stable()` 返回 `ESP_ERR_INVALID_STATE`（**无判决**）；稳定时返回 `ESP_OK` | 344796 ms 那次单点 `present=0` |
| S1(b) | 探测期（`probe_state==1`）一次 absent / 已挂载卡消失 | 前者**不置位** `media_invalidated`；后者必须置位且快照落成「卡不在」 | 91855 ms 那次锁存 |
| S2 | 锁存为真 + `present` 上升沿（无残留句柄） | 闩被清除、`probe_state=0`、`start_probe()` 必须真的建任务 | 插回后不认卡 |
| S3 | 20 轮「CD 抖 + 四档全失败」 | 每一轮 `remount()` 都返回 `NOT_FINISHED`；`start_probe()` 不再吐 `INVALID_STATE` | 382146 ms 那条无限重复 |
| S4 | 锁存期内 `publish_info(mounted=true, error=OK)` | 闩被握手清掉，发布结果**不得**被抹成未挂载 | 环③（挂载成功 vs 宣布无卡） |
| S5（app_loop） | 卡在位、挂载硬失败（`ESP_ERR_TIMEOUT`）×32 步 / 12 s | 重试次数 ≥5——三次快速重试之后**还在重试** | 「只能重启才恢复」 |

**变异（`tools/run_sd_mutations.sh`，4 靶点，必须全 killed）**

| 编号 | 变异 | 咬它的用例 |
|---|---|---|
| M123 | 锁存判据放回 `\|\| probe_state == 1` | S1(b) |
| M124 | 删掉上升沿清锁存 | S2 |
| M125 | `SD_CD_SAMPLES` 退化成 1（单采样） | S1(a) |
| M126 | 看门狗退回「上限 3 次」 | S5（app_loop） |

**修前必红**：M123 与 M125 逐字复刻 26.9.29 的语义，S1/S3 在它们下面各自 Aborted——
这就是「先红后绿」在本轮咬的活物（第三次：前两次是 B31 咬 `on_key`、M115 骗过牙）。

**驱动事实（读码结论，行号可查，不许「读过了」）**

| 事实 | 出处 |
|---|---|
| 单条 SD 命令上限 1,000 ms | `esp_private/sdmmc_common.h:46`（`SDMMC_DEFAULT_CMD_TIMEOUT_MS`）→ `sdmmc_cmd.c:49-52` 取值 |
| 一次 `read_blocks` 失败可能花 2×1,000 ms（失败后还发一条 CMD13 取状态） | `sdmmc_cmd.c:643`（`sdmmc_read_sectors`）→ `:659` → `:713`（`_dma`）→ `:740`（`sdmmc_send_cmd_send_status`） |
| 真机实测单次失败 ≈ 117 ms | 现场 344796 ms（判 `NOT_FOUND`）→ 344913 ms（`returned 0x107`） |
| `sdmmc_host_init()` 幂等 | `esp_driver_sdmmc/legacy/src/sdmmc_host.c:78-83`（`if (s_ctlr) return ESP_OK`） |
| `sdmmc_host_deinit()` **不**幂等，第二次返回 `INVALID_ARG`（不二次释放） | 同上 `:173-189` + `esp_driver_sd_intf/sd_host.c:19-24`、`:65-71` |
| deinit 之后必须重新 init 才能 `init_slot` | `sdmmc_host.c:146`（`add_slot` 直接吃 `s_ctlr`） |

**8 次超时账（P1-1 的答复）**：8 × 2,000 ms = 16 s，**装不进「3 s 内判 lost」**；8 × 117 ms ≈ 0.94 s
才装得进。所以判据只能按墙钟写（`now - t0 ≥ 3 s` 无条件判 lost），重试次数只是快路径，
不许当时间预算用——两处参数打架的写法本批不落。

**bss 纪律**：31a 目标 +0。看门狗**没有新增静态量**：它复用 `s_retries` / `s_next_retry_us`
（三次快速重试与看门狗是同一条阶梯的两段），补卸载闩锁只是不再置 `false`。

---

## 十二、机器证据：31a 符号差集（2026-10-31）

`.dram0.bss 0x21430 → 0x21430` 只证明段值不变，不证明零新增符号（S26-4 有 `uint8_t` 落
padding、段值不动的先例）。补一份 ELF 级差集，`nm -S --defined-only -C` 两份 ELF，
按「名字 + 类型 + 尺寸」比较、地址一律剔除（text 增长必然平移地址）。

| 类别 | 新增 | 消失 | 尺寸变化 | 净字节 |
|---|---|---|---|---|
| code (t/T) | 1 | 0 | 9 | +423 |
| data (d/D) | 0 | 0 | 0 | 0 |
| **bss (b/B)** | **0** | **0** | **0** | **0** |
| rodata (r/R) | 0 | 0 | 0 | 0 |
| other (a/A) | 0 | 0 | 0 | 0 |

符号总数 13,514 → 13,515（+1 = 新函数 `sd_present_stable`，126 B，flash text）。
9 个尺寸变化全部可归属：`poll_media`(+168)、`read_pico_sd_start_probe`(+82)、
`close_card`(+60)、`mount_card`(+55)、`publish_info`(+24)、`app_loop_run`(+20)、
`observe_media_locked`(+8)、`read_pico_sd_remount`(+5)、`read_pico_sd_format`(+1，非语义)。

**看门狗的退避没有新增静态量**：两个常量是宏（`app_loop.c:546-547`），状态复用
`s_retries` / `s_next_retry_us`（`:564-565`）。符号表证明而不是段值证明——段值可能骗人，
符号表不会。明细与复跑脚本见包内 `26.9.31a-符号差异集.txt`。

`IRAM` 段逐字节相同（`.iram0.text` 0x40374404 + 0x182c3）：拔卡路径不进中断上下文。

## 十三、门禁制度增补（2026-10-31 立）

### 13.1 复刻型变异（升格为常规）

**每个修掉的生产缺陷，必须留一个逐字复刻该缺陷语义的变异靶。** 「随手改一行」不算；
复刻靶的注释要写清它复刻的是哪一版、哪一行的语义，并由一个具名用例咬死。

| 缺陷 | 复刻靶 | 咬它的用例 | 状态 |
|---|---|---|---|
| 26.9.28 路径错层（VFS 路径喂裸 FatFs） | M116 | 宿主 `case_pre_write_failure` | 已上线 |
| 26.9.29 `fsync` 返回值被日志串掩盖 | M115 | 静态牙 B33 | 已上线 |
| 26.9.29 掉盘锁存（`probe_state == 1` 参与判据） | M123 | S1(b) / S3 | 已上线 |
| 26.9.29 掉盘锁存（CD 单采样） | M125 | S1(a) | 已上线 |

### 13.2 B42 / B43 登记（未上线，先冻判据）

| 编号 | 形态 | 判据 | 上线批次 |
|---|---|---|---|
| B42 | 静态牙 | `book_cover_jobs_quiesce(0)` 在 `main/` + `components/`（vendor 除外）**零命中** | 31b |
| B43 | 宿主断言 | `excerpt_store_enqueue("a\nb\tc")` 产出行内 `\n` 恰好 1 个（结尾）、`\t` 恰好 3 个 | 31c |

### 13.3 超集代验（台账规则，替代「回旧包跑一遍」）

- **定义**：新包若是旧包的功能超集，且差异可机器证明（符号差集 / 段对账 / `git diff`），
  则旧包判据可在新包上一次跑完，台账两行同结，不多花一次刷机。
- **绑定**：两行都绑新包 bin 哈希；旧包行备注「由 `<新包>` 超集代验，`<路径>` 零改动
  （`<commit>` diff 为证）」。
- **失效条件**：新包若动了旧包判据涉及的任何路径（哪怕一行），代验作废，必须回旧包跑。
- **31a 的具体适用**：摘抄七条 + 死锁三判据全在 31a bin（`aea69a2f…`）上一次跑完；
  26.9.29 行绑同一哈希并注明「摘抄路径零改动（`390189f` diff：`excerpt_store.*` /
  `check_excerpt.py` / 13 组用例零命中）」。

## 十四、31a 收口

达成：把「必须重启」变成历史（S2 上升沿清闩、S3 锁存期真探、S5 看门狗永不放弃）。
未达成、已挂 31b/31c 队列：拔卡瞬间跳书架（`s_view = SHELF` 未动）、`book_cover_jobs_quiesce(0)`、
摘抄净化（P0-4）、摘抄本 UI（31c）。

---

## 十五、台账按列（2026-10-31 立：行级「全绿」从词库删除）

### 15.1 26.9.31a 的台账行（逐字，回执照抄）

| 台账行 | 死锁 | 0x101 | 掉盘观感 | 摘抄 |
|---|---|---|---|---|
| **26.9.31a**（bin `aea69a2fa141`） | **PASS**：5/5 轮自动恢复（0.505 / 0.504 / 0.506 / 1.205 / 0.506 s）、零 panic、`probe start failed` 归零 | **OPEN**：34 条，归因未闭环，A/B 排期中（§十六） | **DEFERRED → 31b**：1 s 内 `books=0`（P0-3 未修，范围归属非缺陷） | **2/7** → 刷机轮目标 6/7（`26.9.31-刷机轮协议`） |

**26.9.29 行同步改写**（超集代验口径）：

> 由 31a 代验中，摘抄验收随 31a 刷机轮收口（`390189f` diff：`excerpt_store.*` /
> `check_excerpt.py` / 13 组摘抄用例 / `push_sink.*` 零命中）。

### 15.2 两条规则（随本行立档）

**规则 A：PASS 只允许出现在被证据覆盖的那一列。**
「本包全绿」不是可用表述。以 26.9.31a 为例：死锁是 PASS，0x101 是 OPEN，掉盘观感是
DEFERRED，摘抄是 2/7——四列四种状态，行级结论只能是「部分通过（按列见右）」。

**规则 B：DEFERRED 必须带去向版本。**
`DEFERRED` 后面不写版本号，就是 KNOWN_FAILURES 之前那种「无账期登记」——登记即遗忘。
判定式：`DEFERRED` + `→ <版本/批次>`，缺一即退回。

### 15.3 判读规范（第一次在真机判读里运转）

| 条款 | 内容 | 本轮的实例 |
|---|---|---|
| **证据边界 ≠ 修复无效** | 修复存在但现场走的是顺利路径，记「未覆盖」，不记「无效」，也不记「通过」 | 上升沿清闩（`:112`）、锁存期真探（`:721-730`）、看门狗 10 s/60 s 三路 0 次触发：5 轮 `release=ok`，闩在拔卡瞬间的 remount 里就清了（`:834`） |
| **零覆盖必须点名** | 未走到的路径逐条列，写清「为什么走不到」，不许略过 | M124 在本份日志下**仍会存活**——宿主层由 S2 守着，现场层没机会触发（防御纵深第二道防线未被测到的正常状态） |
| **拒绝全绿优先于好看** | 一份报告里出现「1 条新现象 + 3 条零覆盖」时，结论必须是「不能标全绿」 | 0x101 记 OPEN，不记 FAIL（它不是过/不过，是归因未闭环） |

**与前例的关系**：S26-3 的 B33（今天没咬到 ≠ 没验过）是同一条纪律的静态牙版；
本轮是它的真机版。两处共用一句判词：**没被证据覆盖的，不许写成通过。**

### 15.4 三条零覆盖的守卫归属（谁在哪一层守着）

| 路径 | 宿主层守卫 | 现场层守卫 | 缺的是 |
|---|---|---|---|
| 上升沿清闩 | S2 + **M124**（删清闩即 Aborted） | 日志留痕（`latch` 系列行存在，触发即可见） | 现场实证 |
| 锁存期真探 | S3（20 轮抖动） | `latch cleared by probe` 行 | 现场实证 |
| 看门狗 10 s / 60 s | S5（32 步 × 12 s 重试 ≥5 次） | `watchdog remount #N` 行 | 现场实证 |
| 卸载失败 → 插回 | S1(b) / S2 | 无（**无注入点**） | 场景本身：要等 31b 的 P0-2 造出真实卸载失败 |

前三行「缺现场实证」不是缺陷，是**没遇到**；第四行「缺注入点」是结构性事实——为一次测试
给生产 bin 加故障钩子，属超范围改动。所以缓到 31b：那时测的是真实故障，不是注入。

---

## 十六、0x101 归因（DMA 池饥饿，2026-10-31 记 OPEN）

### 16.1 三个候选解释

| 编号 | 假设 | 当前证据权重 |
|---|---|---|
| **H1** | 每次开机就有，26.9.29 只是没被观测到 | **偏弱**：`gen26.9.29.txt` 有完整开机段且 0 条 |
| **H2** | 会话累积：31a 是第一次健康跑满五轮重挂的会话，字体/字典重映射的碎片第一次有机会积累 | **偏强**：第 3 轮插回后 9 次集中爆发（166.20 s） |
| **H3** | 31a 引入真回归 | **无机制嫌疑**：五处改动不分配（符号差集 bss 0 新增） |

> 「由 31a 使之可见」≠「由 31a 引入」——H2 与 H3 的分界必须由 A/B 段 1 判，不许默认。

### 16.2 A/B 协议（两段，不是一段）

30 秒书架段只能判 H1 与「非 H1」；H2 必须靠循环段。协议全文见
`26.9.31-刷机轮协议-20261031.md`：一张卡两次刷机，段 0（26.9.29 开机 30 s）、
段 1（26.9.29 三轮拔插）、段 2（31a 摘抄 #4/#5/#6）、段 3（31a 一轮对照）。

### 16.3 观测补盲：两个 caps 不是一回事

driver 要 `MALLOC_CAP_DMA`（`sdmmc_cmd.c:26-45`，折半重试，折到 512 B 仍失败才报 0x101），
bootbb 一直只采 `MALLOC_CAP_INTERNAL`（`pico_bootbb.c:135`）。「总堆还剩 11 KB」说明不了
DMA 子池。补盲方案（进 26.9.30 主线，**不进已封版的 31a 分支**）：

1. 采样期维护 `MALLOC_CAP_DMA` 的最大空闲块最低点，spill 时打 `min_dma` 一行——覆盖启动段
   （31a 现场 25 条全在 18.05–20.51 s，正好在 bootbb 窗内）；
2. SD 事件点派生一条 DMA note（只在比上次记录低 ≥1 KB 时记）——覆盖 20 s 窗外的饥饿
   （166.20 s 那 9 次），健康路径零占用。

这是系统第五个「盲区驱动」的观测点，与黑匣子本体、黑匣子窗、bin 绑定回执同族。

**已落**（26.9.30 线 `67fe886`）：两处出口 + B44/B45 牙 + M127~M129 三刀全 killed；
bss 0x21430 → 0x21440（+16，符号和 +12 + 段尾对齐）、bin +848。**31a bin 未动**。

---

## 十七、DMA 子池观测上线（26.9.30 线，2026-10-31）

**动机**：26.9.31 真机 `allocate_dma_buf: not enough mem (0x101)` 34 次（启动书架段 25 次
18.05–20.51 s、第 3 轮插回后 9 次 166.20 s），而 bootbb 一直只采 `MALLOC_CAP_INTERNAL`。
driver 要的是 `MALLOC_CAP_DMA`（`sdmmc_cmd.c:26-45` 折半重试，折到 512 B 仍失败才报 0x101）——
「总堆还剩 11 KB」这句话对 DMA 子池什么都不说明。观测缺口是系统第五个「盲区驱动」的点。

**两处实现**（32 行，全部在 `pico_heapdiag`，零分配路径改动）

| 出口 | 覆盖 | 形态 |
|---|---|---|
| `bb_sample()` 内维护 DMA 最大空闲块最低点 → spill 打 `dma floor: largest=%u B at t=%u00 ms` | 启动段（20 s 采样窗内，正好是 25 次那一段） | 段账，`s_min_dma` / `s_min_dma_ms` |
| `bb_dma_note_from()` 在 `SD_STAGE`/`SD_DONE` 事件点派生 `PICO_BOOTBB_NOTE_SD_DMA` | 20 s 窗外（166.20 s 那 9 次） | 事件账，**只在创新低 ≥1 KB 时记** |

派生事件编码：`a` = `largest/256`（饱和 255，步进 256 B），`b` = `原事件码 << 8 | 原 a`。
打印形如 `sd-dma dma_largest=8192 B (sd-stage a=3)`——数值是池底，括号里是「谁把这件事捅出来的」。

**为什么阈值是 1 KB 而不是「每事件一条」**：健康会话里 SD 事件约 20 条/天，每事件一条会把
64 条环在一天内写满，等于把观测变成污染。1 KB 是「不是抖一下」的量级，与 `bb_sample` 的
512 B 变化判据同族但更宽（池底曲线是慢变量）。

**B44 / B45（`tools/check_bootbb_ready.py`，已上线即绿）**

| 编号 | 判据 | 咬什么 |
|---|---|---|
| B44 | `bb_sample()` 函数体内必须出现 `MALLOC_CAP_DMA`；`dma floor` 必须被打印 | 只采不打 = 26.9.18「采到了没出口」重演 |
| B45 | `bb_dma_note_from()` 必须含 1 KB 阈值；`PICO_BOOTBB_NOTE_SD_DMA` 在 `pico_bootbb.c` **之外零命中** | 无阈值会写满环；外部直写会让「派生」变「谁都能塞」 |

**三刀全 killed**

| 编号 | 变异 | 结果 |
|---|---|---|
| M127 | **复刻型**：DMA 采样退回 `MALLOC_CAP_INTERNAL`（26.9.29 的历史语义） | B44 红 |
| M128 | 阈值 `1024` → `0` | B45 红 |
| M129 | 外部直接写 `sd-dma`（`app_loop_run` 首行） | B45 红 |

> M129 第一次**没打中**：变异脚本按 `void app_loop_run(void) {` 替换，而真实签名是
> `void app_loop_run(const app_loop_config_t* config) {`——替换零命中，脚本静默通过，读起来
> 像「牙没咬住」。教训入制度：**变异脚本必须断言替换生效**（`assert new != old`），
> 否则「存活」与「没打中」在输出上长得一模一样。这条比 M129 本身值钱。

**体积账**（与 26.9.30 commit 1 `a06a261` 对账，单树实测）

| 项 | 前 | 后 | 差 |
|---|---|---|---|
| `.dram0.bss` | 0x21430 | 0x21440 | **+16** |
| `_heap_start` | 0x3fcc6600 | 0x3fcc6610 | +16 |
| `.flash.text` | 1,668,192 | 1,668,760 | +568 |
| `.flash.rodata` | 2,324,192 | 2,324,480 | +288（两条日志串） |
| bin | 4,128,448 | 4,129,296 | **+848** |

bss 的 +16 与符号和 +12 不等，账在符号表（`nm -S`）：`s_dma_floor` 4（`0x3fcbdeb4`）、
`s_min_dma_ms` 2（`0x3fcbdeb8`）、`s_min_dma` 4（`0x3fcbdebc`），其中 `s_min_dma` 因 4 B
对齐在 `s_min_dma_ms` 后吃掉 2 B 填充 → 有效 **+12**；段尾按 16 B 对齐再补 4 → 段值 +16。
这正是审计那句「段值可能骗人，符号表不会」的第二个实例（第一个是 31a 的 `uint8_t` 落 padding）。

---

## 十八、26.9.30 commit 2：提交段封送 + B41 上线（2026-10-31）

**一句话**：`COMMIT` 在 `exec_actions_body` 里只投递，四拍（rename / remove / truncate / fclose）
只在主循环的 `push_sink_run_commit()` 里跑。B41 与本修复**同提交**进仓，红点与牙一起消失。

### 18.1 封送的三段链

```
BLE 回调  exec_actions_body(COMMIT) → ui_post_commit_request(carry)   // 只写槽
主循环    app_loop:1786  if (push_sink_take_commit_request()) transfer_pump_commit()
app 层    transfer_pump_commit() → push_sink_run_commit() → do_commit()（四拍）
```

`OPEN_BOOK` / `WORD_CARD` 同拍携带时必须一起扣下（`commit_carry`），成功后才补发——
否则打开的是**上一本**（gen15 真机：「弹出的永远是首次写入的内容」）。

### 18.2 take 的两行语义（审计随码要求）

1. **读即清，失败不回写**：清与判在同一临界区；请求一次性，重试所有权在 app 层。
   回写会把「一次投递」变成「无限重投」，而 2 s 上界存在的意义就是禁止无界重投。
2. **2 s 的起点是投递时刻**（`s_ui.commit_req_ms`，写于 `push_sink.c:994`，判于 `:1328`）：
   语义是「协议层受理 → 主循环取走」的墙钟。从取出时刻算等于每帧重置，永远不会到期。
   超时丢请求 + `reply_err(ERR_BUSY=7)`——`5` 是「无卡」，`7` 是「忙」，现场必须能分开。

### 18.3 B41 判据（`tools/check_excerpt.py:474`）

| 方向 | 判据 |
|---|---|
| 负 | `exec_actions()` 与 `exec_actions_body()` **两个**函数体（剥注释 + 大括号配平）零命中 `rename` / `remove` / `truncate` / `fclose` / `do_commit` |
| 正 ① | `exec_actions_body` 必须含 `ui_post_commit_request(` |
| 正 ② | `push_sink_run_commit` 存在且调用 `do_commit(` |

**正判据不是装饰**：纯负判据奖励「把 COMMIT 整段删掉」——零命中、牙全绿、功能没了。

**先红后绿**：`a06a261`（commit 1 形态）与 `1156ef7`（本次改动前）各 **3 条红**；工作区 GREEN。

**三刀全 killed**：M130（复刻型，`(void)do_commit()` 塞回 body）/ M131（删投递调用，只有正判据能咬）/
M132（wrapper 里直接提交，证明「只判 body 会假绿」）。每刀带 `assert 替换生效`——M129 的教训已入制度。

### 18.4 账

| 项 | 前（`67fe886`） | 后 | 差 |
|---|---|---|---|
| `.dram0.bss` | `0x21440` | `0x21440` | **+0** |
| 符号 `s_ui` | 1,472 | 1,480 | **+8**（落进段尾填充） |
| `.flash.text` | `0x197698` | `0x19784c` | +436 |
| `.flash.rodata` | `0x237800` | `0x237880` | +128 |
| bin | 4,129,296 | 4,129,856 | +560 |

**第三个「段值骗人、符号表不骗」的实例**：`s_ui` 的 +8 被原有对齐吸收，段值一个字节没动。
审计预期 +0~0x10，实测段 0 / 符号 8。链：`0x213a0` → `0x21420` → `0x21430` → **`0x21440`**（67fe886）
→ **`0x21440`**（本次）。256 B 申报是 commit 2~4 合计，余量在 commit 4。

**符号存活**：`push_sink_run_commit`(T,716) / `push_sink_take_commit_request`(T,148) /
`transfer_pump_commit`(T,34) 三个都在；`exec_actions_body` 1,427 → 939（−488）。
`exec_actions` 在 ELF 里**不存在**（static 且被完全内联，改动前后一致）——B41 读源码不读 ELF，
符号表只证明「新出口被编进固件」。

### 18.5 边界

- **机制二未修**：本次只把四拍搬离 BLE 栈，读者常开句柄仍会被 rename 抽走。
  **commit 2 单独出包不改善机制二**，必须 commit 3 同批（`book_release_hold`）。
- 用例 20 留 commit 5（B41 防「搬回」，20 防「拆散」）。
- 未碰 commit 4：`s_part_len` 起点 / `part_rewind` / 四处日志 / 欠账重试。

---

## 十九、31a 对照判读 + 31b 三条新裁决（2026-10-31）

**一句话**：31a 书内拔卡 2/2 全自动恢复、零 panic；但 26.9.29 基线 3/3 也恢复——**这份对照只能排除回归，
不能证明修好**。判读同时挖出两条新缺陷：E-1（摘抄冲账无退避，把 UART 打到 89%）、E-2（5 s 让行锚错对象）。
两条都进 31b，并由此改一条判据口径（#6b 5 s → 10 s）。

### 19.1 两版现场（场景不对等，先钉三态）

| | 31a（1851 行 / 122 KB） | 26.9.29 基线（1061 行 / 74 KB） |
|---|---|---|
| 拔插轮数 | 2 | 3 |
| **界面** | 书内 page 105（2/2） | 首页 Home（3/3） |
| **句柄** | 开（`book: opened` 之后） | 无（91.040 已 close） |
| **队列** | 1 条 pending | 空 |
| 0x107 | 9 行（书句柄读已消失的卡） | 0 行（无句柄，产生不了） |

> 三态不齐 → 本对照**只作归因排除**，不作效果判定。这条已升格为协议编写规则（刷机轮协议 §七 第 5 条）。

### 19.2 逐轮时间账

| 轮 | 拔卡检测 | 插回检测 | `Mounted APPSD` | `mounted=1` 发布 | 插回→发布 |
|---|---|---|---|---|---|
| 31a C1 | 57.033 | 60.374 | 60.702（322 ms） | 60.880 | 506 ms |
| 31a C2 | 96.270 | 100.648 | 100.977（324 ms） | 101.863 | **1215 ms** |
| 基线 C1 | 92.136 | 95.669 | 96.037（367 ms） | 96.172 | 503 ms |
| 基线 C2 | 107.238 | 109.731 | 110.040（308 ms） | 110.234 | 503 ms |
| 基线 C3 | 119.083 | 121.629 | 121.977（347 ms） | 122.136 | 507 ms |

- **挂载耗时同档**（322/324 vs 308/347/367 ms）→ 31a 无挂载回归。
- 31a C2 的「挂载→发布」886 ms（C1 178 ms）是异类，时间簇与 E-1 风暴吻合（风暴持续到 mount 前 10 ms）。
- 唯一硬差异：`SDMMC host controller already created` **2/2 vs 0/3** → 幂等 `host_init` 现场生效。

### 19.3 E-1（P1，新）：摘抄冲账无退避

**现场**（31a C2，一次完整「存→拔→插→冲账」）：

```
95.642  boxsel: excerpt page=105 ... copy=256 truncated=0
95.644  excerpt enqueue -> 0 (pending=1)
96.259  mkdir(/sdcard/.readpico): errno=5, keeping 1 queued
96.270  sd: present=0 invalidated=1        → 96.276 关书 → 97.315 books=0
96.259 → 100.967  389 次重试（388×errno=2 + 1×errno=5），平均 12 ms 一次
100.977  Mounted APPSD ... at 324 ms
100.994  excerpt: flushed, pending=0       ← 挂载后 17 ms
```

**量化**：每次 2 行 / 127 B，389 次 = 49.4 KB / 4.708 s ≈ **10.3 KB/s = 115200 的 89%**。

**代码**（行号已核）：

| 位置 | 行为 |
|---|---|
| `main/apps/app_book.c:9259` `on_tick()` → `:9263` | 每个循环片无条件调 `excerpt_footer_tick` |
| `:1833` → `main/book/excerpt_store.c:189` | 失败只 `return EXCERPT_FLUSH_FAILED`，**不记下次时刻** |
| `excerpt_store.c:201-204` / `:206-210` | 失败即 `ESP_LOGW`，每片两行 |
| `:191` | 唯一时间判据是 `s_ready_at_ms`（挂载后 5 s），失败档不参与 |

**修法（审计批准，进 31b）**：

- 单一时间判据 `s_next_try_ms`（不许两个字段各判各的）：`notify_mounted` 写 `now+5000`（让行），
  失败写 `now + 退避档`，成功清 0。
- **退避固定三档 50 / 200 / 1000 ms，此后维持 1000 —— 无递增律。**
  （2026-10-31 审计附注 1 收口：原「`min(1000, 4×档)`」有两种读法——4× 作用于档位递进得 50/200/800，
  或视作固定三档封顶；两读并存不许进码。取固定三档，理由：值可静态断言、可入 B 牙，且与判读报告原口径一致。
  4.7 s 窗口内两读都产出个位数重试，收口不改变验收结果。此处写死一句，防第三种解读。）
- 日志：首次失败必打，每退避档各一次，成功补 `flushed after N retries (T ms)`。
  **「失败而不留痕」的钉子不动**，只降频不静音。
- **验收最小证据**（只咬两个数）：N 从 389 → 个位数、UART < 0.3 KB/s。
- **因果闭环条款**：31b 落码后复测「存→拔→插」，若「挂载→发布」回到 178 ms 档 → E-1 因果闭合，
  OPEN→CLOSED；仍 ≥800 ms → 另立新案，不许默认归因。

### 19.4 E-2（P2，新）：5 s 让行锚错对象，修码

**现场**：`Mounted` 100.977 → 队列 **100.994 就写卡**（17 ms）→ `mounted=1` 101.863 才开始计 5 s。
边沿挂在 `app_loop.c:628 if (gained) excerpt_store_notify_mounted(...)`，而 `gained` 要等状态发布。

**修码（审计批准，修注释否决）**：`read_pico_sd` 内部维护 `s_mount_epoch`，真实挂载成功处 +1，
随状态发布或独立 getter 暴露；`app_loop` 观测 epoch 变化 → 调 `notify_mounted`。

- **依赖方向钉死**：组件层不许反向调 app 层（`publish_info()` 里直接调 `excerpt_store_notify_mounted`
  是组件→app，与 push 单向依赖纪律同一族，禁止）。
- 顺带收益：epoch 变化时刻 = 挂载完成时间戳，E-1 复测不必靠日志墙钟手工对齐。

#### 19.4a 抢跑窗：epoch 边沿晚一拍会复原 E-2 现场（2026-10-31 审计附注 2）

**窗从哪来**：`s_mount_epoch` 在组件内挂载成功处 +1，若 `app_loop` 要到**下一个循环片**才消费边沿、
才 `notify_mounted` 写 now+5000，中间这一片 `excerpt_store_tick` 照常跑。而退避到期点有相位依赖：
拔卡期最后一次写退避的失败必发生在挂载成功**之前**，其 +1000 ms 到期点落在挂载后 0~1000 ms 之间。
边沿消费一旦晚于到期点，队列就在「卡已挂载、让行未写」的窗口里 mkdir 成功并冲账完成——
**这正是 100.977 挂载 / 100.994 落盘的复发形态**，会把「挂载后 5 s 内零写卡」这条正面判据打成假红。

**钉死（单片顺序，不许换位）**：`app_loop` 单片内固定

```
poll_sd（挂载发生） → epoch 观测 + notify_mounted → excerpt_store_tick
```

挂载到让行全链**同一片**，窗口归零。若挂载完成不在 poll 链上（异步探测任务自己 mount），
送审时必须注明边沿同步点落在哪一拍，不许留「下一片再说」。

**顺带一条**：tick 首行单一判据（`s_next_try_ms`）已天然消除「让行期内失败写覆盖让行」的竞争——
让行期内 tick 直接 return，失败写没有发生路径，因此让行写入用**覆盖式**即可，无需 max 合并。
这条定了就别在实现里再加 `if (now > s_next_try_ms)` 之类的二次保护，加了反而制造第三个时间源。

### 19.5 #6b 口径改判：5 s → 10 s（并加一条正面判据）

**为什么必须改**：若 E-2 修码生效，插回后 0–5 s 摘抄不许动卡 → 「5 s 内归零」**永远不成立**，必假红；
若靠让行失效让它过，判据就在**奖励缺陷**。两个方向都不许要。

| 项 | 旧 | 新 |
|---|---|---|
| #6b | 插回 5 s 内 pending 归零 | **插回 → ≤10 s 归零 → 读卡见 3 行**（5 s 让行 + 5 s 余量，与 P0-3 判据 3 对齐） |
| E-2 正面判据 | 无 | **`Mounted APPSD` 之后 5 s 内零条 excerpt 写卡日志** |

一条判据同时咬住「让行生效」与「冲账功能」：让行假 → 5 s 内出现写卡日志；冲账假 → 10 s 后不归零。

### 19.6 台账终版（按列，2026-10-31）

| 列 | 判据 | 结论 | 证据 / 去向 |
|---|---|---|---|
| 死锁 | 插回自动恢复 | **PASS** | S1–S4 killed + 31a 2/2（322/324 ms）+ 上轮 5/5；基线书内拔卡**不补测**（26.9.29 死锁已由立项现场证明，补测无增量） |
| 死锁 | 幂等 host_init | **PASS** | `already created` 2/2 vs 基线 0/3 |
| 观感 | 不崩 | **PASS** | 2/2 graceful、零 panic、堆账平（28427→28427） |
| 观感 | 书不消失 | **DEFERRED→31b** | `books=0` @+1.0 s，B′ 对象 |
| 0x101 | 归因 | **OPEN（H3 已排除）** | 27 vs 46 只作归因排除；A/B 只判 H1/H2；DMA 补盲进 26.9.30 |
| 摘抄 | #1 / #2 | **PASS** | 上轮已结 |
| 摘抄 | #4 断电持久 | **UNCOVERED** | 本轮无断电段，下轮补 |
| 摘抄 | #5a 不崩 | **PASS** | 2/2，本轮新增 |
| 摘抄 | #5b 无卡框选 ×3 | **DEFERRED→31b** | 结构性不可测（`app_book.c:8145`） |
| 摘抄 | #6a 冲账链路 | **NOT_REPRODUCIBLE→31b 重测** | 1 次边角命中；B′ 后动作序列确定 |
| 摘抄 | #6b 冲账归零 | **DEFERRED→31b（口径 ≤10 s）** | 原口径与让行互斥 |
| 摘抄 | #7 | **DEFERRED→31c** | 未动 |
| 摘抄 | E-1 | **OPEN→31b 修** | 389 次 / 4.7 s / 10.3 KB/s |
| 摘抄 | E-2 | **OPEN→31b 修码** | 挂载+17 ms 落盘，发布晚 886 ms |

**#6a 不是终态**：B′ 之后「无卡入队」不依赖「存完 615 ms 才触盘」的竞态，动作序列变成
「无卡 → 入队 3 条 → 插回 → 冲账」，完全确定。31b 重测后必须转 PASS 或保持可复现，**不许拿本轮 1 次边角命中充数**。

### 19.7 判读纪律新增：判别用例必须双侧同场景

本轮「对照不能证明修好」的根因不是日志质量，是协议编写时没钉**界面 / 句柄 / 队列**三态。
升格为协议编写规则（刷机轮协议 §七 第 5 条）：**三态不齐的对照只配做归因排除，不配做效果判定。**

同族前例：B33「今天没咬到 ≠ 没验过」；§15.3「证据边界 ≠ 修复无效」。三处共用一句：
**没被证据覆盖的，不许写成通过。**

### 19.8 31b 送审清单（缺一项打回）

1. 三拍协议 `quiesce(2000)`，不许传 0；
2. B′ 三条件 + **新增第 4 条**：当前页文本与位图留 RAM（`free_book()` 拆分：关句柄 ≠ 释放页缓存），
   送审带内存账——由 #5b 可测性反推的硬约束，没有它 B′ 修完 #5b 仍测不了；
3. E-1 退避，含 `flushed after N retries (T ms)` 验收行；
4. E-2 修码，`s_mount_epoch` 锚点，禁反向依赖；
5. 判据口径：#6b ≤10 s + 「挂载后 5 s 内零写卡」正面判据；
6. B42 静态牙照旧；
7. 范围纪律：31b 碰 `excerpt_store.c` 只许动 tick/退避路径，**不许顺手做 P0-4 净化**（31c 的批次）。

### 19.9 边界

- 本文不产生 bin：31a 仍是 `aea69a2fa141`，26.9.29 仍是 `6976110a595e`。
- 31a 的两条新缺陷（E-1/E-2）**不在 31a 分支回修**：31a 已封版，回修会破坏超集代验的哈希绑定。
- 0x101 的 H3 排除**只针对 31a**；26.9.30 线的新包仍要各自按列记，不许继承「已排除」。

---

## 二十、26.9.30 commit 3：读者句柄释放（机制二，2026-10-31）

**一句话**：提交四拍是 rename → rename → remove，读者脚下那条簇链在最后一拍回到 FAT。
修法只有一条——提交前把书**完整关掉**。「只关句柄、保留阅读态」是假修复，已否。
耗时两拍：prep 还在跑时本帧只发停机请求，下一帧再关；死线外明确回 ERR(7)。

### 20.1 机制二（为什么 commit 2 单独出包不改善它）

| 步 | 提交侧动作 | 读者侧 |
|---|---|---|
| 1 | `rename(push.txt → push.bak)` | `s_book.file` 的 `FILE*` 仍指着同一串簇 |
| 2 | `rename(.part → push.txt)` | 同上（句柄不随目录项改名而变） |
| 3 | `remove(push.bak)` | **簇链回到 FAT**，此后 `fread` 读已释放簇 → 乱码页 / 0x101 / 崩 |

`book_txt_open()`（`main/book/book_txt.c:172`）打开后把 `FILE*` 常留在 `s_book.file`，
每章 `book_txt_load()` 都在这句柄上 `fseek`+`fread`。所以「读者开着 push.txt」与
「手机推新内容」同时发生，就是机制二的全部条件——不需要任何巧合。

### 20.2 七项占用（`app_book_hold_busy()`，逐项带依据）

| 位 | 判据 | 代码 | 为什么是它 |
|---|---|---|---|
| 0 | prep 任务活着 | `app_book.c:774` | 行循环每行读 `s_text`；`free_book()` 只**请求**停机（`prep_task_request_stop`（`:4484`）超时不强删）→ 硬阻 |
| 1 | 绘制锁有持有者 | `:779` | 有渲染在飞；与 `lock_draw` 的非递归自检同源 → 硬阻 |
| 2 | 正文翻页/正文帧排期 | `:784` | `free_book()` 释放 text **之前**先清这两个标志，证明它们会置位 |
| 3 | 水墨翻页在飞 | `:787` | 波形切换占着屏缓冲，中途清场留半帧 |
| 4 | 页脚刷新排期 | `:790` | 页脚重绘要读当前页文案 |
| 5 | 框选进行中 | `:793` | 选区 `off_start/off_end` 直接索引 `s_text` |
| 6 | 阅读面板开着 | `:796` | 词典/详解覆盖层引用当前页与卡上词典 |

**硬阻只有 0/1**（别人正在用 `s_text`，清不掉只能等）；2–6 是软项，书都要换了，
就地清掉（丢一帧/一次翻页/一个面板都不算代价）。

### 20.3 两拍与死线（为什么不能同步等）

`prep_task_request_stop()` 最长同步等 1 s（`app_book.c:4491`）。在泵里同步等会把主循环
钉住——与 gen25 接线裁定 #1（页面不许「按下去 1 秒没反应」）同一条纪律。所以：

```
本帧：take 到请求 → release 开始；命中位 0 → app_book_request_prep_stop()（非阻塞）→ 返回 false
下帧：泵每帧都进（app_loop.c:1788 无条件调用）→ prep 已自删 s_prep_task=NULL → 关书 → run_commit
```

- 请求在泵内部 take（`app_transfer.c:1338` 起）：只有泵持有这份跨帧状态。
- 死线 = `PUSH_YIELD_WAIT_MS`（1500 ms，复用让路链同一个数，不新立第二个）。
- 越过死线 → `push_sink_commit_abort(PUSH_ERR_BUSY)`（`push_sink.c:1382`）：**不回写请求**
  （回写 = 无限重投，2 s 上界正是禁它），作废扣下的两个 UI 位，明确回 ERR(7)。
- 关书动作：`boxsel_boundary_reset` → 面板收 → 四个排期位清 → 试取绘制锁（`pdFALSE` 让出，
  `portMAX_DELAY` 禁止）→ `save_progress()` → `free_book()` → `s_view = SHELF`。
  视图必须离开 READING（`s_text` 已空），提交成功后由 `ui_post_open` 打开新书。

### 20.4 段账与符号（build_26930_b，与 commit 2 同树同路径口径）

| 段 | commit 2 | commit 3 | Δ |
|---|---|---|---|
| `.dram0.bss` | 136,256 (0x21440) | 136,272 (0x21450) | **+16** |
| `.dram0.data` | 35,532 | 35,532 | +0 |
| `.flash.text` | 1,669,196 | 1,670,116 | +920 |
| `.flash.rodata` | 2,324,608 | 2,324,976 | +368 |
| bin | 4,129,856 | 4,131,152 | +1,296 |

- **+16 B 的去向**：`s_commit_hold_wait`（1 B）+ `s_commit_hold_deadline`（int64，8 B）+ 对齐 = 16。
  `app_book.c` 零新增静态量——`holds_path` 复用 `s_path`、`hold_busy` 全用既有状态位。
- **符号存活（四个，全部 T）**：`4203f61c app_book_holds_path` / `4203f648 app_book_hold_busy` /
  `4203f6dc app_book_release_hold` / `4209b6d0 push_sink_commit_abort`。
- **一个非功能改动，如实记**：`app_book_holds_path` 首轮实测**不在符号表**（唯一调用者
  release_hold 把它内联了，二进制里根本没有这个函数）。加 `__attribute__((noinline))`
  （`app_book.c:762`），理由与 `render_context.h` 那条同族：判据若在二进制里消失，
  送审的符号核对看到的就是「链上少一环」，与真没落码分不开。
  代价实测 +8 B text（1,670,108 → 1,670,116），是整个 noinline 的全部成本。

### 20.5 B46 与变异轮

**B46（`tools/check_excerpt.py`）六条**：

1. 泵必须调 `app_book_release_hold(`，且出现在 `push_sink_run_commit(` **之前**（顺序即修复本体）；
2. 释放路径必须是 `PUSH_TEXT_PATH`（释放别的路径等于没释放）；
3. 泵必须有 `push_sink_commit_abort(`（死线外不许静默丢请求）；
4. `app_book_release_hold()` 必须调 `free_book(`；
5. 且**不得**自己调 `book_close(`（假修复识别）；
6. `app_book_hold_busy()` 必须报满七位（少一位就是「不报的占用不设防」）。

**先红后绿**：`5876263`（commit 2）工作树上 B46 报 4 条红；本批全绿。

**变异轮（`tools/run_hold_mutations.py`，5/5 killed）**：

| 变异 | 复刻的缺陷 | 打中的判据 |
|---|---|---|
| M133 | commit 2 单独出包：四拍搬离 BLE 栈，句柄照旧被抽走 | 条 1 |
| M134 | 顺序写反：先换文件、后关书 | 条 1（顺序） |
| M135 | 「只关句柄」假修复（v36 §三.2 那行） | 条 5 |
| M136 | 不等 prep 停机就释放（行循环读已释放 text） | 条 6 |
| M137 | 死线外静默丢请求 | 条 3 |

脚本按新制度 `assert` 替换生效：M134 首版锚点选错（把「删除」当「顺序反」），
输出 `wrong-tooth` 而不是假绿——这正是 26.9.31a 立「替换必须 assert」要防的那类静默。

### 20.6 边界

- **不夹带 commit 4**：`s_part_len` / `part_rewind` / 四处日志 / 欠账重试一行未动。
- **泵的两拍逻辑无运行时覆盖**（宿主壳不编 `app_transfer.c`）：靠 B46 静态牙 + 5 变异，
  真机观测点是 31b 的 #6b 与 BLE 侧 ERR(7)。如实记在此，不充作已覆盖。
- 本批**不出包**：真正的验收在 31b（读者的书要被就地重排而不是关闭）。

---

## 二十一、26.9.30 commit 4：四处静默闭合 + `.part` 账本 + 欠账重试（2026-10-31）

**一句话**：以前一次写失败等于整篇重传；现在先回到本包起点重写一次，再不行就把这 241 B
存进欠账槽、下次 DATA 之前补上，补不上才终止。前提是「本包起点」这个量存在——
`s_part_len` 就是它，而且必须在 ARM 成功那一刻就位。

### 21.1 四处静默（P0-2a）

| # | 位置 | 过去 | 现在 |
|---|---|---|---|
| ① | `part_put()`（`push_sink.c:546`） | `fwrite` 判了、`fflush` 没判——`f_write` 失败仍返回 true，后续包静默写到错位 | `fflush` 返回值必判，失败即「位置已脏」，交 `part_append` 的 rewind 链处理 |
| ② | `:1366` | append 失败只 `reply_err`，设备端零留痕 | `append seq=%u errno=%d, %u B lost at offset %u`（四要素：哪一包、什么错、丢多少、丢在哪） |
| ③ | `:1390` | 检查点 `(void)part_sync()` | `if (!part_sync()) ESP_LOGW("checkpoint sync failed, errno=%d")` |
| ④ | `:1318` | `part_open_fresh` 失败零日志 | `part open(%s) errno=%d` |

**①必须与②③同批**：单上①会把「以前推得完」变成「推到一半回 ERR」——观感倒退。
现在①的失败先被 rewind 救一次、再被欠账槽接住，真要上报时才算真失败。

### 21.2 `.part` 账本与欠账槽

**不变式（改写后，时点提前到 ARM 时刻）**：

> `.part` 的可见长度、`s_part_len`、以及「下一包应写到的位置」三者，从 **ARM 成功那一刻**起恒等；
> 任一时刻允许的偏差只有「文件比账本短」（此时不许 rewind，只能按 `s_part_len` 补齐或终止）。

原表述是「进入欠账态时三者相等」——那是这条的推论，漏掉了 **enter 之前** 的整段。

**起点两处（这是整个机制的地基）**：

| 位置 | 赋值 | 缺了它会怎样 |
|---|---|---|
| `try_adopt()`（`:2393`） | `s_part_len = nv.received` | 续传会话首包写失败 → `part_rewind()` 按 0 截断 → NVS 锚定的 10,000 B 整段抹掉，本会话内无人能救（VERIFY 只拦坏文件，救不回续传链） |
| `PUSH_ACT_READY` 分支（`:1328`） | `s_part_len = 0`（连同欠账槽清零） | 「wb」已把文件截到 0，账本留着旧长度 → 第一次 rewind 把文件延长成 0 填充 |

**rewind 三步**（`part_rewind()`，`:530`）：先放句柄（FS_LOCK=0 禁止同文件双开，`truncate()` 走 VFS 会自己再开一遍）
→ `truncate(s_part_len)` 判返回值 → 重开 `"ab"`（append 位置由目录项 size 决定，truncate 改的就是它）。

**`part_append()` 返回值语义**（`:558`）：`true` = 数据已保住（在盘上或在欠账槽）；`false` = 没接住。
调用方（`:1355`）不变——「一次写失败」不再自动等于「整篇重传」。

**`drain_owed()`（`:581`）两个调用点**：DATA 分支入口（`:1355`，先补欠账再收新包）、END 之前（`:2110`）。
两处返回 false 都走既有分支：`CANCEL + ERR(5)`，不新增错误码。

**为什么 drain 里不 rewind**：会话要结束了，截到「本包起点」没有意义——续传锚是 NVS 记账（每 64 包一次，更旧），
下次 ARM 的 `try_adopt` 会按它截断。但句柄必须关：`CANCEL` 走 `goto_idle` 只回 `ADV_OFF`、不 `part_discard`，
句柄会跨会话残留，而 `try_adopt` 的 truncate 要求文件没被打开。

**`part_discard()` 连带清账**（`:614`）：文件删了账本必须一起归零，否则下一个会话按旧长度 truncate，补出 0 填充。

### 21.3 审计附注 1：commit 3 的终态（`commit_live` 一次性推进器）

先回答审计的追问——`s_commit_hold_wait` 的双路径归宿**本轮复核后确认已满足**，不需要新增代码：

| 路径 | 行 | 动作 |
|---|---|---|
| abort | `app_transfer.c:1373` | **先**清零 `s_commit_hold_wait`，**再** `push_sink_commit_abort` ——下一帧泵在 `:1362` 直接 return，不可能重入 abort，也不可能继续走 `free_book → run_commit` |
| 成功 | `:1379` | 进 `run_commit` 之前清零 |

真正缺的是审计点名的第 2、3 条（`run_commit` 无凭据、abort 不幂等），本轮补齐——**一个字段同时解决两条**：

| 位置 | 行为 |
|---|---|
| `s_ui.commit_live`（`:281`） | 一次 take 只许一条终态出口 |
| `take_commit_request`（`:1481`） | 只有 `pending`（未过期）才置位；过期作废的不置位 |
| `run_commit`（`:1513-1518`） | lock 后首行自证：无凭据 → `unlock + LOGW + return false`（**幽灵提交 = 没有推送却 rename/remove**）；有凭据则**就地消费**，保证一次 take 不可能跑两遍四拍 |
| `commit_abort`（`:1563-1568`） | 无凭据 = 已有终态，`unlock + LOGW + return`，**不再 reply**——否则手机为一个已结束的提交再记一笔失败，现场也分不清「真忙」与「重复 abort」 |

### 21.4 审计附注 3：拍号日志（两拍可分辨）

| 行 | 内容 |
|---|---|
| `app_transfer.c:1360` | `commit beat 1/2: hold starts, 1500 ms deadline` |
| `:1375` | `push commit dropped after N frames: reader hold did not clear in 1500 ms` |
| `:1380` | `commit beat 2/2: reader hold cleared after N frame(s), running commit` |

判读规则写进执行计划 §八 第 8 条：只见 `beat 1/2` 后跟 `dropped` = **prep 停不下来**（拍 1 卡住）；
`beat 2/2` 之后才失败 = 四拍自己的问题。没有这两行，两种失败在现场长得一模一样。

### 21.5 段账与符号（`build_26930_b`）

| 段 | commit 3 | commit 4 | Δ |
|---|---|---|---|
| `.dram0.bss` | 136,272 | 136,528 | **+256**（与申报值 256 一分不差） |
| `.dram0.data` | 35,532 | 35,532 | +0 |
| `.flash.text` | 1,670,116 | 1,671,144 | +1,028 |
| `.flash.rodata` | 2,324,976 | 2,325,568 | +592 |
| bin | 4,131,152 | 4,132,768 | +1,616 |

**+256 的去向**：`s_part_len` 4 + `s_owed[241]` + `s_owed_len` 2 + `s_owed_valid` 1 + `commit_live` 1 = 249，
按 16 对齐 256。申报 256 → 实测 256，这格是本批唯一「申报与实测对得上一分不差」的账。

**符号**：`part_rewind` / `part_put` / `drain_owed` 三个 `t`（静态函数，未内联）；
`part_append` **不在符号表**——唯一调用点 `exec_actions_body` 把它内联了。
这不在强制核对名单上（名单是 `app_book_holds_path` / `hold_busy` / `release_hold` / `commit_abort` 那一族），
故不加 `noinline`：B 牙判据是源码级的（M121 咬「rewind 里有 truncate」，M121b 咬「truncate 的参数」），
不依赖符号存在。

### 21.6 缺口（如实记，不充作已覆盖）

- **用例 16e 与 M121b 未落**——按 §七，它们是 commit 5 的内容。**本轮没有机器证明「起点两行在起作用」**，
  只有代码与不变式。若送审要求先证后交，commit 5 必须先跑 M121b（红）再交本批。
- **欠账路径无运行时覆盖**：`s_owed` 的三态（未欠 / 欠着 / 补写失败）在宿主测试里造不出来——
  宿主 fs 没有「瞬时忙」这个错误。真机观测点是执行计划 §八 第 9 条（卡写满 → `errno=28` → 重试一次才上报 → 重推逐字节相同）。
- **`drain_owed` 在 END 分支的调用点在 handler 层**（`:2110`，不在 `exec_actions_body` 内）：
  它和 `exec_actions_body` 同处持锁调用链路上（`handle_data` → `exec_actions`），与 `part_append` 同一上下文，
  不存在并发面。这一句是给读代码的人的，不是给测试的。

### 21.7 惯例入档：强制核对符号默认 `noinline`

commit 3 抓到的那一类（代码在、符号消失，因为编译器合法内联）不是一次性的：只要「送审符号核对」
与「编译器优化」同时在场，它就会重复出现。故升格为通例：

> **凡出现在送审核对名单上的强制符号，落码时默认加 `noinline`，或者送审时带 `.map` 证据；
> 二者缺一，该符号一律视为「未核对」，不算通过。**

反例（按本通例判为未核对）：`part_append` 本轮不在符号表——但它**不在**核对名单上，故不适用。
正例：`app_book_holds_path`（commit 3 已加 `noinline`，代价 +8 B text）。

同族纪律三条并列，同一句话的不同侧面：

| 钉子 | 出处 | 一句话 |
|---|---|---|
| 段值骗人、符号表不骗 | §13.2 | 段大小不变 ≠ 零新增符号 |
| 变异脚本必须 assert 替换生效 | §19.7 前身（M129/M134） | 「没打中」与「存活」输出必须可分 |
| 强制符号默认 `noinline` | 本节 | 「代码在」与「能被核对到」是两件事 |

---

## 二十二、26.9.30 commit 5：先证后交 —— 16e/16f/16g + 七刀变异 + 三颗新牙（2026-10-31）

**一句话**：commit 4 自己记下的缺口（「账本起点」「欠账顺序」只有代码没有机器证明）
本批补齐。补齐的前提是把 `.part` 存储层从 `push_sink.c` 里搬出来——那份文件依赖
BLE/NVS/esp_timer，宿主编不进去，**不变式住在里面就等于住在注释里**。

### 22.1 为什么必须抽层（这是本批唯一的为可测性改动）

| 项 | 抽层前 | 抽层后 |
|---|---|---|
| 账本与欠账槽 | `push_sink.c` 静态量 | `push_part.c` 静态量 |
| 可测性 | 宿主编不进 `push_sink.c` → 零用例 | 宿主直编 `push_part.c`（POSIX） |
| 语义 | — | **一字未改**：`s_part_len` / `s_owed` 与 `s_sess` 无关 |
| adopt 分支 | `try_adopt` 里一串 `return` | `push_part_adopt()` 三态显式（OK / NO_CARD / CORRUPT） |
| 符号 | 全内联，`part_append` 查不到 | 13 个 `T`（`push_part_*`），两个内部 `t` |

**依赖方向钉死（审计 2026-10-31 补录）**：`push_part` 是存储组件，**`push_sink → push_part`
单向**，`push_part` 不许反向依赖 `push_sink` / app 层——与 `s_mount_epoch` 的组件→app
禁令同一条纪律。符号级实证见 §22.6（`push_part.o` 未定义引用零 push_sink/app 符号）。

代价：text **-640 B**（原来同一段被内联进多个调用点，抽层后只留一份）、
rodata +32、bin **-608 B**。**变小不是优化目标，是内联消失的副产物**——如实记。

### 22.2 三条用例（482 checks，比 commit 4 多 36）

| 用例 | 场景 | 关键断言 | 咬的是 |
|---|---|---|---|
| **16e** adopt 起点 | 文件 10000 B → `push_part_adopt(10000)` → 首包短写 3 B | `truncate` 参数 **== 10000**（不是 0）；`[0,10000)` 前缀逐字节完好；总长 10241 | `s_part_len = received`（`push_part.c:275`） |
| **16f** fresh 起点 | 同上造 10000 → `push_part_open_fresh()` → 短写 3 B | 账本 **0**；`truncate` 参数 **== 0**；总长 241（不是 10241） | `s_part_len = 0`（`:129`） |
| **16g** 欠账顺序 | C 正常 → A 连败两次进槽 → B 到达 → 再欠 D 并显式 drain | 文件 582 B，`[241,482)`==A、`[482,582)`==B；drain 后 823 B | `push_part_drain()`（`:211`） |

**「先证后交」的内部顺序照审计钉的走**：16e/16f/16g 先落、对未变异代码跑绿（482/0），
再跑变异（红必须带 `RED [16e]` 这类用例号），恢复后复跑绿。CHECK 宏为此加了用例号
（`s_case`）——没有它，「红在别处」与「红在指名用例」在输出上分不开，那就是 M101 靶点漂移。

### 22.3 七刀变异（7/7 killed，全部落在指名靶）

| 变异 | 改动 | 复刻的缺陷 | 红在 |
|---|---|---|---|
| M120 | 删 `push_part_append` 开头的 drain | 新包先于欠账落盘：顺序追加一旦乱序就是永久损坏 | **16g**（6 条） |
| M121b | `s_part_len = received` → `0` | 续传起点没就位：首包一失败回退到 0，把 NVS 锚定的已收字节整段抹掉 | **16e**（5 条） |
| M121c | fresh 里删 `s_part_len = 0` | 账本残留旧长度：第一次回退把文件延长成 0 填充 | **16f**（4 条） |
| M121 | rewind 不 truncate | 短写后从脏位置继续写，`.part` 多出半包残字节（形状对、位置错） | **16e**（2 条） |
| M118 | 拍 1 的 `rename(TEXT→BAK)` 改回 `remove(TEXT)` | gen16 为躲 EEXIST 的写法：改名一失败旧书就没了 | **B49**（2 条） |
| M118b | 删拍 2 的回滚 | 拍 2 失败后读者既没新书也没旧书 | **B49**（1 条） |
| M119 | 删 `recover_bak_if_needed()` | 先清后捡：上次被打断的提交留下的唯一那份书被当垃圾删掉 | **B50**（1 条） |

脚本改成**双判据**：`cases` 型红须落在 `RED [16e]`，`teeth` 型红须落在 `FAIL: B49`；
红在别处一律 `target drift`，不计 killed。这条是审计「红在别处不算 killed」的直接落地。

### 22.4 三颗新牙

| 牙 | 判据 | 先红验证 |
|---|---|---|
| **B40** 四处静默 | `part_put` 判 `fflush` 与短写；三条失败日志在（`append seq=…` / `checkpoint sync failed` / `part open(…)`）；`(void)fflush` 白名单**只许关闭前 1 处** | commit 4 工作树红（`push_part.c` 不存在） |
| **B47** 提交凭据 | `commit_live` 字段在；take 只在 `pending` 时置位；`run_commit` 的凭据判**早于** `do_commit(`；abort 的凭据判**早于** `reply_err(`；泵内 `s_commit_hold_wait = false` **早于** `commit_abort(` | commit 3 工作树红（无 `commit_live`） |
| **B49 / B50** 四拍与 BAK | 拍 1 早于拍 2、拍 2 必有回滚、禁 `remove(TEXT)`；recover 早于第一处清 bak、最后一处清 bak 晚于 install、`remove` 参数白名单只有 bak/part | 由 M118/M118b/M119 三刀反向证明 |

**B41 抽层补强（审计核对项 3，测试侧 `3566768`，不动产品代码）**：抽层后四个禁名
（`rename/remove/truncate/fclose`）在 `push_sink.c` 里已不可能出现——负判据对「经
`push_part` API 在回调栈做提交段工作」失明。补**许可清单**：BLE 回调栈
（`exec_actions` / `exec_actions_body`）只许调接收路径的 `push_part_*` 七个
（`discard/open_fresh/drain/append/sync/close/len`）；`push_part_rewind`（truncate+重开）、
`push_part_adopt`（账本对齐）及未来任何新入口出现在回调体即红。先红验证：临时塞
`push_part_rewind()` → `FAIL: B41`（指名函数与陌生入口），回滚后全绿。正向锚
（`run_commit→do_commit`、`ui_post_commit_request`）不受抽层影响，原样咬住。

### 22.5 bootbb note 8：v36 §四 的悬空项落纸

| 项 | 值 |
|---|---|
| 码 | `PICO_BOOTBB_NOTE_PUSH_WRITE_FAIL = 8` |
| `a` | errno 低 8 位 |
| `b` | 本开机累计首写失败次数（**含被重试/欠账救回的**） |
| 打点 | `push_part.c:218`，在 `PART_LOGW("append failed…")` 之前 |
| 名单 | 进 `note_is_critical`（环满时不许先丢）；`note_name` = `push-write-fail` |
| 牙 | B48 四条（打点在 / 带计数 / 码表在 / 名单与标签在） |

**与 `EXCERPT_FAIL` 的分工**（这是它存在的理由）：那条记「已经丢掉的数据」，
这条记「第一次没写进去」。后者多数救回来了，但它才是**卡在变坏的早期信号**——
救回 20 次的卡和 0 次的卡是两种卡，而串口只能证明「这一篇推完了」。

**归属与回退**：独立提交 `9592570`（跨组件，pico_heapdiag 码表）。单独 revert 即回到
「只有串口一行」，不影响 16e/16g 与 B40/B47。

### 22.6 段账（`build_26930_b`，相对 commit 4）

| 段 | commit 4 | commit 5 | Δ |
|---|---|---|---|
| `.dram0.bss` | 136,528 | 136,528 | **+0** |
| `.dram0.data` | 35,532 | 35,532 | +0 |
| `.flash.text` | 1,671,144 | 1,670,504 | **-640** |
| `.flash.rodata` | 2,325,568 | 2,325,600 | +32 |
| bin | 4,132,768 | 4,132,160 / `fc9dcff17ca1` | **-608** |

**口径改写（审计核对项 1，2026-10-31）**：本批总结曾把 250 B 写成「新增」——但欠账槽
241 B **在 commit 4 已入账**（commit 4 段账 +256 的申报明细里就有它），两个申报不能并存。
以符号表为准改写：commit 4 侧用 `e11a53b` 工作树重建（bin 字节数 4,132,768 与台账一致），
与 `build_26930_b`（commit 5）做 nm 差集：

- `push_sink.o` **消失**：`s_part(4)` / `s_part_len(4)` / `s_owed(241)` / `s_owed_len(2)` /
  `s_owed_valid(1)` = **252 B，全部是搬家，不是新增**；
- `push_part.o` **出现**：上列 5 个原样 + `s_write_fails(2)`；
- `push_sink.o` 侧**零新增**符号。

净差 = `s_write_fails(2 B)`（note 8 计数器，**本批唯一真新增**）落进段尾对齐空隙，
`.dram0.bss` 总量 136,528 分文不动——readelf 实测 `[11] .dram0.bss 0x21550`，与 commit 4
基线双向印证。**「段值 +0 ≠ 零新增符号」本批第四次；这次连「新增」这个定性都由符号表背书。**

**重建复现性（对账副产品，如实记）**：`e11a53b` 工作树重建的 commit 4 bin **字节数
4,132,768 与台账精确一致**，但哈希 `01161dfcc4aa` ≠ 台账 `dfaefe31a3f9`（盘上无内嵌路径、
无编译日期字符串、app_desc 版本串一致，根因未定位）。结论：**哈希绑定的是「交付产物」
这一个文件，不能当源码状态证明用**；源码状态由「字节数 + nm 符号表 + git commit」三角
绑定。31a 封版产物 `aea69a2fa141` 盘上实测原封未动，超集代验的哈希绑定不受影响。

**依赖方向（符号级实证，§22.1 纪律）**：`push_part.o` 未定义引用只有 libc
（`fopen/fclose/fflush/fsync/fileno/truncate/remove/stat/mkdir`）、`esp_log` 与
`pico_bootbb_note`——**零** push_sink/app 层符号；`push_sink.o` 单向引用 11 个
`push_part_*`。`push_sink → push_part` 单向成立，与 `s_mount_epoch` 的组件→app 禁令同一条纪律。

**符号**：`push_part_*` 13 个 `T`（`adopt`/`append`/`close`/`drain`/`discard`/`is_open`/`len`/
`open_fresh`/`probe`/`size`/`sync` 等），内部 `part_put` / `part_rewind` 两个 `t`。
`part_append_locked` 被 `push_part_append` 内联——不在强制核对名单，按 §21.7 记「不适用」。

### 22.7 边界与缺口

- **未碰 31a 分支**（`aea69a2fa141` 不动）；未碰 commit 1-4 已封的语义。
- **欠账三态的真机路径仍未验**（宿主只有短写，没有「瞬时忙」）。观测点：执行计划 §八 第 9-10 条。
- **M118/M118b/M119 的红来自静态牙（B49/B50），不是运行时用例**：四拍与 BAK 清理在
  `push_sink.c`（BLE/NVS 依赖），抽层只做了 `.part`。这一点如实记——它不是"已覆盖"，
  是"被静态牙与三刀变异咬住的形状"，行为侧要靠真机「边读边推」专项（§八 第 7 条）。
- **用例 14-15、17-20 未逐条补齐**：本批落的是审计点名的 16e/16f/16g 与四拍三刀；
  其余编号属计划里的扩展用例，不阻塞出包门（出包门第 1 条只认 16e/M120/M121b 翻绿）。
