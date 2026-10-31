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
