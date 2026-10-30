# 26.9.26 M5-A 门禁清单（冻结 baseline）

**冻结日期**：2026-10-31 ｜ **适用**：S26-2 ~ S26-4 回归基线
**冻结理由**：M101 的教训——清单不冻结，靶点照样漂。常量写在用例里会被改走，
清单没写下来就会被扩得很随意。以下条目改动**必须提交说明**，不得静默增删。

## 一、S26-1 摘抄落盘 · 宿主用例（tools/excerpt_store_host_test.c，9 组）

| # | 用例 | 覆盖纪律 |
|---|---|---|
| 1 | case_refuse_new | 队列满拒新、十条不少、不得假亮勾、被拒条目不落卡（11 连摘） |
| 2 | case_no_mem | PSRAM 申请失败 = 拒新 + 不得入队 |
| 3 | case_utf8_boundaries | 中文 3B / emoji 4B / 正好卡上限 / 混排，**整行 UTF-8 合法性** |
| 4 | case_missing_dir | 目录缺失 → 首次冲账靠 f_mkdir 自愈；目录再被删仍能自愈 |
| 5 | case_write_failures | f_write 失败、f_sync 失败各自保留队首，成功前不许亮勾 |
| 6 | case_mount_yield | 挂载后 5s 让行窗（边界 10,000 / 14,999 / 15,000 ms） |
| 7 | case_one_per_slot | 一个家务片至多落一条 |
| 8 | case_line_budget | 长书名 + 长正文：单行恒 ≤1,023B，实测 889B |
| 9 | case_seq_and_fields | `[书名] p=页 #序号 内容` 字段与开机序号递增 +1 |

**冻结常量**（用例内静态断言，改实现必须改紫色✓… = 必须显式改这两个地方）：
`EXCERPT_QUEUE_MAX=10 / TITLE_MAX=160 / TEXT_MAX=700 / LINE_MAX=1024`

**运行**：`bash tools/run_excerpt_host_tests.sh`（ASAN+UBSAN，`-Werror`）

## 二、S26-1 变异靶点（tools/run_excerpt_mutations.sh，14 条，必须全 killed）

| 靶 | 变异内容 |
|---|---|
| M101 | 队列上限漂移 10→11 |
| M102 | PSRAM 失败不拒新 |
| M103 | 冲账不再先 f_mkdir |
| M104 | 忽略 f_sync 结果 |
| M105 | 写失败仍弹出队（假成功） |
| M106 | 一个家务片抽干整队 |
| M107 | 取消挂载让行窗 |
| M108 | UTF-8 截断不回退（切半个汉字） |
| M109 | 不拒空文本 |
| M110 | 书名不按 160B 硬截 |
| M111 | 开机序号不递增 |
| M112 | 不打 `[截]` 标记 |
| M113 | f_open 不带 APPEND（覆盖历史） |
| M114 | 落盘成功不置 saved 闩 |

**串行纪律**：与其他变异脚本共用工作区，并发会互相覆盖备份（26.9.24 事故）。

## 三、结构牙

| 牙 | 文件 | 判据 | 验咬记录 |
|---|---|---|---|
| B31 | tools/check_boxsel.py | ① 出口函数体必须 `boxsel_reset()` + `APP_REDRAW_PAGE`；② 裸 `boxsel_reset()` 只许出现在 `boxsel_exit()` 内；③ `boxsel_action()` 每个 return 必须带 BOXSEL_EXIT_ 标签 | 上线即咬出 on_key/on_key_long 两处真无标签出口；三例假违规全咬、现场还原 |
| B32' | tools/check_excerpt.py | ① 文件 IO 只准出现在白名单（push_sink.c、excerpt_store.c）；② **点击路径函数体**（boxsel_action/boxsel_touch/on_key/on_key_long）禁 IO 与 tick；③ 反证：on_tick 必须驱动 excerpt_footer_tick | 两例假违规（点击路径 tick、家务片不驱动）全咬、现场还原 |
| B33 | tools/check_excerpt.py | sdkconfig 放开 bit2(=y) 时，协议登记簿必须登记联调日期 + APK 版本，缺一强制回 n | 牙先于码（S26-3 才写发送逻辑） |

白色清单以外的任何新增都得同时改清单与提交说明——**双留痕**。

## 四、S26-2 接线清单（宿主测不到，靠牙 + 符号 + 真机）

- 符号核对：产物 ELF 必须含 `excerpt_store_enqueue / pending / take_saved / tick`
  （`notify_mounted` 属 S26-4，当前未接线，预期缺席）
- 真机冒烟：存一条 → SD 上见文件（行为级兜底）
- 时序验证：存后立翻 vs 落盘后翻，回执都挂当前页页脚
- 「半接线」防线：以上两条同时成立才算接线完成
