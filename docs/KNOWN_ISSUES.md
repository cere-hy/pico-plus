# KNOWN_ISSUES · 技术债台账

> 本文件记录**已由审计端裁定挂账、明确不阻塞发版**的已知缺陷/债务。
> 每条都有编号、复现证据、根因判定与清理触发条件。
> 新增条目必须先经审计裁定，不得由代码端自行挂账。

---

## KI-001 · `settings_entry_clock_host_test.py` 编译失败（宿主桩陈旧）

| 项 | 内容 |
|---|---|
| 状态 | **挂账（OPEN）** — 不阻塞 26.9.11 及后续补丁版出包 |
| 首次发现 | 2026-10-29，26.9.11 可复现构建后的全量门禁回归 |
| 定责 | 历史测试债，与 M5-A 框选、生词本收口**无关** |
| 裁定 | 2026-10-29 审计端裁定：挂账，另开工单，随宿主测试桩统一重构一并清理 |

### 现象

实测输出（2026-10-29 复跑，节选；`-Werror` 下全部升级为错误）：

```
test.c:117:5:  error: implicit declaration of function 'ui_fill_rect_fast'
test.c:167:51: error: 's_next_generation' undeclared (first use in this function)
test.c:167:72: error: implicit declaration of function 'book_layout_generation'
test.c:168:20: error: implicit declaration of function 'reader_prefetch_resume'
test.c:171:9:  error: implicit declaration of function 'draw_reader_outer';
                      did you mean 'draw_reader'?
test.c:105:13: error: 'epd_fill_rect' defined but not used
cc1: all warnings being treated as errors
```

宿主测试桩在编译 `main/apps/app_book.c` 时缺少 `.c` 里新增的一组声明
（`ui_fill_rect_fast`、`s_next_generation`、`book_layout_generation()`、
`reader_prefetch_resume()`、`draw_reader_outer()`），外加一处桩自身
「定义但未使用」的函数（`epd_fill_rect`）。**共 6 条，全部是编译期缺桩，
不含任何运行期断言失败** —— 也就是说这个测试目前根本没跑到断言那一步，
它的"绿"是不可信的，这也是为什么必须整桩重构而不是逐条打补丁。

### 关键证据：与本轮改动无关

在**改动前的提交 `5650e21`**（26.9.11 第一版，早于可复现构建提交 `944886e`）
用独立 worktree 复现：

```
$ git worktree add --detach /tmp/head_tree 5650e21
$ cd /tmp/head_tree && python3 tools/settings_entry_clock_host_test.py
→ 同一个编译错误
```

即：该红在可复现构建改造之前就已存在，属存量债。

### 根因

`tools/settings_entry_clock_host_test.py` 用「把被测 `.c` 一起编译 + 手写桩 stub 掉
其外部依赖」的方式做宿主测试。桩文件是**逐次手写**的，`app_book.c` 每长出一个新的
跨文件符号，桩不会自动跟上——一旦漏掉，就是编译期硬失败，而非运行期软失败。

同批测试里 `tools/input_editors_host_test.py`（同样编译 `app_device_settings.c`）
**通过**，说明骨架本身可用，缺的只是 `app_book.c` 这一路的桩补齐。

### 为什么当时没有顺手修

1. 该测试的测试对象是「设置页时钟入口」，与 `app_book.c` 的阅读区绘制完全不在一条路径上；
2. 为让它编译通过，需要给 `book_layout` / 阅读区绘制补一批桩，属于**重构宿主测试桩**的
   范畴，不是一处小补丁；
3. 代码端不得在未审的情况下顺手改测试结构（会污染本轮的「门禁全绿」结论）。

### 清理方案（待后续统一重构时执行）

- 触发条件：下一次宿主测试桩统一重构 / `app_book.c` 再有跨文件符号增长时。
- 方向 A（推荐）：抽出共享桩头文件 `tools/stubs/app_book_stubs.h`，由所有编译
  `app_book.c` 的宿主测试共用，新增符号只补一处。
- 方向 B：把 `settings_entry_clock_host_test.py` 的被测面收窄为
  「时间编辑器的纯逻辑函数」，不再整份编译 `app_book.c`。
- 验收：该测试编译通过并全绿，本条目改为 CLOSED，同时在 `RELEASE_NOTES` 里记一笔。

---

## KI-002 · P0-a「6 KB prep 栈切碎内部堆」假设证伪（CLOSED）

| 项 | 内容 |
|---|---|
| 状态 | **已结案（CLOSED）** — 2026-10-29，26.9.13 真机日志判读后 |
| 首次提出 | 26.9.12 真机诊断：开书瞬间内部最大块 21,504 → 14,336，差值 7,168 ≈ 6,144 栈 + 1,024 TCB |
| 原方案 | 把 prep 栈搬进 PSRAM（`CONFIG_BOOK_PREP_STACK_PSRAM`），26.9.13 已预置开关、默认关 |
| 裁定 | 审计端 2026-10-29：**坚决结案，永不启用**。代码保留、开关仍 `default n` |

### 证伪证据（`gen26.9.13.txt`）

```
I (75153) book: close before internal free=59871 largest=13312
I (75163) book: prep stack HWM: 3412 B free (peak used 2732 B) of 6144 B stack
I (75163) book: prep task stopped (close): 6K stack returned
I (75359) book: close after  internal free=66763 largest=18432   ← +6,892，栈确实归还
I (101772) 首次 ble-start：internal free=67239 largest=18432     ← 起 BLE 时它早已不在场
```

自删路径正常工作，栈在关书时回到内部堆并参与合并（largest 13,312 → 18,432）。
起 BLE 发生在 101,772（关书之后 26 s），free 已是 67,239 —— **搬走那 6 KB，largest 也不会涨**。

### 真正的病灶（改由 26.9.14 A 档处理）

开机一次注定失败的离线对时（`esp_wifi_init` 16,301 ms → 超时 teardown 31,405 ms，正好 15,104 ms）
把 32,767 B 的池切成 5 段：30,935 B 空闲 / 最大块 18,432 / 11 个约 96 B 残块 / `min_free=0`。
详见 `26.9.13-真机战报与P0-e方案-20261029.md`。

### 遗留价值

`prep stack HWM` 那行白捡了一个事实：**6,144 B 的栈峰值只用 2,732 B（44% 水位）**。
将来若真要省这 6 KB，**缩栈**比搬 PSRAM 便宜（无 cache 关闭窗口风险）。本条只记录，不触发动作。

---

## KI-003 · TF 卡热插拔永远认不出（CLOSED）

| 项 | 内容 |
|---|---|
| 状态 | **已结案（CLOSED）** — 2026-10-29，26.9.17 落码，当晚真机三轮连击全部恢复（`gen26.9.17.txt`：83 条读失败 → 每轮 2 条、词典可重开、`books=7 roots=2` 三次） |
| 首次提出 | 26.9.16 真机反馈：开机插着卡能读，拔出来再插回去永远认不出，必须重启 |
| 影响 | 功能阻断。用户换卡/取卡后整个书库、词典、字体都不可用，只能重启 |
| 定责 | 两层历史缺陷叠加，**非 26.9.16 引入**；26.9.16 只是把第二层的门焊死了 |

### 病灶（两层，互为表里）

**第一层：拔卡没有卸载。** `esp_vfs_fat_sdcard_unmount()` 只在 `close_card()` 里被调，
`close_card()` 只被 `read_pico_sd_remount()` / `read_pico_sd_sync()` 调；主循环的 lost 分支
两个都不调。FAT 卷、pdrv、VFS 挂载点、SDMMC host 全部保留。

**第二层：插回被自己的门锁住。** `app_loop.c` 的兜底探测条件 `… && !*invalidated`
构不成出路：`*invalidated` 只由 `ready` 清，`ready` 要 `mounted`，`mounted` 要探测，
探测要 `!*invalidated`。

### 铁证（`gen26.9.16.txt`）

```
53.47 s  sd: err=ESP_ERR_NOT_FOUND present=0 mounted=0 invalidated=0   ← 拔卡，检测正常
54.40 s  sd: … invalidated=1                                            ← lost 已通知，未卸载
64.81 s  sd: err=ESP_ERR_INVALID_STATE present=1 mounted=0 invalidated=1 ← 插回已捕获，探测被挡
131.95 s 串口关闭
```

- 全程 `sd: probe start` **0 条**、`sd: remount` **0 条**
- `dict: opendir /sdcard/dict errno=5 (EIO)`（26.9.15 同位置是 `errno=2`，ENOENT）
- 拔卡后 **83 条** `sdmmc_read_blocks failed (0x107)` @sector 16386

### 修法

26.9.17 T1（lost 分支调 `read_pico_sd_remount()`，拔卡状态下只 unmount 不探测）+
T2（去掉 `!*invalidated`）+ T3（`mount_card` 拒绝对非空 `card` 假成功）。
门禁 `tools/check_hotplug.py` K1–K5，变异 M52–M57 全擒。

### 遗留风险（已知未修）

BLE 推送（`push_sink`）正在写卡时拔卡，理论上有悬空句柄风险。审计裁定本版直接上、
崩了再补。若真机出现卸载后崩溃，26.9.18 补 `push_sink` 的 lost 回调。

---

## KI-004 · 两个宿主套件的桩陈旧（OPEN，非本版引入）

| 项 | 内容 |
|---|---|
| 状态 | **挂账（OPEN）** — 与 KI-001 同类，不阻塞 26.9.17 出包 |
| 首次发现 | 2026-10-29，26.9.17 全量门禁回归 |
| 定责 | 历史测试债。已用 `fecfbd0`（26.9.16 基线）复现同样的红，**与本版改动无关** |

### 现象

| 套件 | 红在哪 | 性质 |
|---|---|---|
| `run_book_management_tests.sh` | `boxsel_boundary_reset` / `scene_req_disarm` / `s_scene_req` 未声明 | 编译期缺桩（`book_ui_host_test.py`），断言一步都没跑到 |
| `run_dict_hit_host_tests.sh` | `book_layout_draw_page: does not call justify_target_px()` | `book_layout_twin_host_test` 的结构检查，桩与源码不同步 |

两条在 26.9.16 基线上逐字复现（`git stash` + 重跑，rc 同为 1），因此**不是 26.9.17 的回归**。
但必须记一笔：这两套件目前的"绿"不可信，和 KI-001 一样等整桩重构。

---

## KI-005 · 池 A 稳态最大块已跌破 26.9.13 定的蓝牙闸门（6,144 那一笔 CLOSED，余额转 KI-007）

| 项 | 内容 |
|---|---|
| 状态 | **6,144 这笔 CLOSED（26.9.19 S8 生效）；剩余 1,024/次 转 KI-007** |
| 首次量到 | 26.9.17 真机（`gen26.9.17.txt`），但当时没人意识到那是个问题 |
| 影响 | 若 19,456 打不开蓝牙，则用户"开词典 + 开过书 + 拔插过卡"之后就无法传书 |
| 定责 | 不是回归，是**账本第一次被完整量到**；两笔各 1,024 B，都是老账 |

### 账本

```
21,504   开机（池 A 无碎片天花板，boot-pre / boot-post 两次完全相同）
−1,024   词典块缓冲（`dict: opened … block_log2=10`，首次打开后常驻不退）
=20,480  ← 26.9.13 结案时写的"闸门值，余量为 0"
−1,024   开书清场（`open start` 之后 1 ms 内掉，关书后退不回来）
=19,456  ← 26.9.17 实测稳态，三轮拔插前后一动不动
```

**三轮热插拔本身不泄漏**（20,480 → 20,480 → 20,480 → 19,456，最后一次下降发生在开书，
不在拔插）。所以 26.9.17 的 T1 是干净的，这条与它无关。

### 为什么当时算错了

26.9.14 那笔账是从 `boot-pre`（18.6 s）的 21,504 起算的，**而词典 56 s 才打开**。
于是"−1,024 开书"被算成了闸门 20,480，实际那是"开词典之后"的天花板；再开一次书才是 19,456。

### 闸门为什么不能直接下修

26.9.13 的依据是"largest 18,432 时蓝牙开不了"。19,456 落在 18,432 和 20,480 之间，
**没有任何实测数据**。现在下修等于把闸门改到一条没验证过的位置上。

### 处置

26.9.18 已把黑匣子重开（50 ms 采样、逐段 delta），并安排真机按
「开词典 → 开书 → 关书 → 拔插三轮 → 开蓝牙」走一遍：

- **能开** → 闸门下修到 19,456，本条目 CLOSED；
- **开不了** → 26.9.19 回收两块 1 KB（词典块缓冲改按需分配、开书清场改栈），本条目转为修复项。

### 26.9.18 真机结果：**账本整个重写**

`gen26.9.18.txt` 的 `boot-post` 块表（47.3 s，开书之后）把真身钉死了：

```
Block 0x3fccfb64  size: 6144 bytes, Free: No     ← book_prep 任务栈
Block 0x3fcd1368  size:  100 bytes, Free: No     ← 夹在中间的 100 B，合并杀手
Block 0x3fcd13d0  size: 13632 bytes, Free: Yes   ← 全堆唯一的大空闲块 → largest 13,312
```

**"两块 1 KB"作废。** 真实账本是

```
21,504  开机
−1,024  → 20,480（t=26.1 s；26.9.17 归给词典，但词典 27.3 s 才开，归因存疑）
−1,024  → 19,456（t=32.25 s，开书前 1.2 s，未归因）
−6,144  → 13,312（book_prep 栈：峰值只用 2,788 B / 45%）
         ↑ 此后 100 s 一动不动，开书/关书/拔插/蓝牙都不改
```

**关书为什么不恢复**：6,144 归还后，它的两个邻居里只有一个是空闲块（13,632 在 100 B 块之后，
不相邻），FreeRTOS 不合并，只多出一个 6,144 的洞。`MEM_HEALTH_RED_BELOW = 15,360`，
于是面板长期显示"内存不足，请重启设备"——而重启再开一次书就回到 13,312。

**蓝牙那条判据同时作废**：26.9.18 真机上蓝牙是走 `heapdiag: site=push-bypass largest=13312`
开起来的——闸门 20,480 必然拒绝，它绕过去了。"19,456 能不能开蓝牙"这个问法本身有问题。

### 26.9.19 处置（审计裁定）

- **S8**：`CONFIG_BOOK_PREP_STACK_PSRAM=y`，6,144 B 栈搬进 PSRAM，池 A 从构造上不再付这笔钱。
  审计同时**推翻 26.9.13 的"永不启用"**（当年理由"有风险且没到绝境"已不成立）。
  回滚条件：cache 关闭窗口（NVS 提交 / OTA 写 flash）崩溃 → 改走缩栈 (b) 6,144 → 3,584。
- **验收判据**：`book: open start … largest=` 从 13,312 回到 **19,456 左右**（多出这 6,144）、
  内存面板不再报红、拔插三轮不退化、蓝牙在阅读态能重新打开。
  **19,456 仍低于闸门 20,480，所以 `push-bypass` 出现属预期**——闸门放行要等那两笔各
  1,024 B 也归因之后（26.9.20）。
- 状态仍是 **OPEN**，等 26.9.19 真机。

### 26.9.19 真机结果：**6,144 的悬崖没了，但只回到 19,456**

`gen26.9.19.txt`（478 s）逐点核对：

| 时点 | 26.9.18 | 26.9.19 |
|---|---|---|
| 首次 `open start` | 20,480 | 20,480 |
| 第二次 `open start` | **13,312** | **19,456** |
| 全程出现 13,312 | 是，永久 | **一次都没有** |

差的那 6,144 B 就是 S8。**但面板只到「黄」，到不了「绿」**：绿线 20,480 来自 BLE 闸门，
而按账本本版最好就是 19,456，还差 1,024。所以 26.9.19 README 里写的「从红变绿」是错的，
实测只能是「从红变黄（内存偏紧，建议退出阅读）」。红灯确实消失。

**蓝牙那条判据本身也是失效的**：`push gate skipped: stack already up`——NIMBLE 栈从开机
就起着，闸门压根不会被查询，与 largest 是 13,312 还是 19,456 无关。要测闸门必须冷启动、
全程不碰翻页器。已单列为 26.9.20 的独立测试项。

**状态**：6,144 这一笔 CLOSED；剩下的 1,024/次 由 KI-007 接管，闸门值仍按住不动
（S6 面板语义纠偏，审计 26.9.20 裁定「等 KI-008 的 8,192 B 归因完再说」）。

---

## KI-006 · 连续开书后 PSRAM 少回收约 628 KB（OPEN，挂账不查）

| 项 | 内容 |
|---|---|
| 状态 | **挂账（OPEN）** — 2026-10-30 审计裁定：本版不查，先把内部 RAM 的命保住 |
| 首次量到 | 26.9.18 真机（`gen26.9.18.txt`），`boot-post` 的 PSRAM 行 |
| 影响 | PSRAM 侧持续变少；内部 RAM 不受影响，暂无用户可见后果 |
| 定责 | 连续开书/关书的累积效应，未定到具体分配点 |

### 处置

26.9.19 不动。理由：本版同时上 S8（栈进 PSRAM），一次只动一侧的内存布局，
否则真机出问题分不清是谁。等池 A 的账收口（KI-005 结案）后再单独查。


---

## KI-007 · 每开一次书，池 A 最大块永久少 1,024 B（OPEN，26.9.20 已埋点归因）

| 项 | 内容 |
|---|---|
| 状态 | **OPEN — 归因中**（26.9.20 只加打点，不动手） |
| 首次量到 | 26.9.19 真机（`gen26.9.19.txt`），把 26.9.18 账本里两笔「未归因的 1,024」钉成了同一件事 |
| 影响 | 第 7 次开书跌破面板红线 15,360；再往后 BLE 闸门彻底无望 |
| 判据 | 五次开书后 `book: open start … largest=` 应稳定在 19,456；若继续下降说明还在漏 |

### 账本

```
20,480 →(开书1) 19,456 →(开书2) 18,432 →(开书3) 17,408 → …
```

位置已缩到 `open start` 与 `close before` 之间那 **1 毫秒**。三个候选：
`pending_reserve()`（内部还有 `book_progress_watch_create`）、`save_progress()`、
`free_book()` 里的 `book_layout_free()` 路径。

### 26.9.20 处置：五个路标

`pico_heap_mark()` 沿开书路径摆五处（`reserve1` / `save` / `free` / `font` / `reserve2`），
每行给 `free / largest / blocks=free/alloc / delta=`。相邻两行的 `delta=` 直接点名。
**本版不加修复**——审计 26.9.18 的「先归因后动刀」仍然适用。

---

## KI-008 · `boot-post` 块表里的 8,192 B 常驻块（OPEN，26.9.20 已埋点归因）

| 项 | 内容 |
|---|---|
| 状态 | **OPEN — 归因中**（26.9.20 只加打点，不重构） |
| 首次量到 | 26.9.18 / 26.9.19 真机的 `boot-post` 逐块表 |
| 影响 | **它是「合并杀手」**：后面紧跟一个 100 B 常驻块，把 21,564 B 的空闲块一切两半。只要它在，largest 就上不了 20,480，面板永远转不了绿，蓝牙闸门也永远过不去 |
| 形态 | `Block 0x3fccd454 size: 8192 bytes, Free: No` → `Block 0x3fccf458 size: 100 bytes` → `Block 0x3fccf4e4 size: 21564 bytes, Free: Yes` |

**猜的是任务栈**：FreeRTOS 的任务栈是「栈 + 紧邻 TCB」两笔分配，8,192 + 100 正是这个形状
（26.9.18 里 6,144 + 100 的 prep 栈就是这个模样）。`CONFIG_BT_NIMBLE_HOST_TASK_STACK_SIZE`
在这套配置里正好是 **8192**，所以第一嫌疑是 `nimble_host` 任务。但**猜不是证据**。

### 26.9.20 处置：任务栈反查

打开 `CONFIG_FREERTOS_USE_TRACE_FACILITY=y`（只读，不改调度），`pico_heap_attr()` 用
`uxTaskGetSystemState()` 列出所有任务，再用 `heap_caps_get_allocated_size(pxStackBase)`
反查每个任务栈的**真实块大小**——和块表里的 `size: 8192 bytes, Free: No` 对上就等于点名。
静态栈（空闲任务是 `.bss` 里的数组）不在任何堆区，先过一道
`heap_caps_check_integrity_addr()`，否则 `heap_caps_get_allocated_size()` 会 `assert(heap)`
直接把固件打死。

代价：约 2,000 B 体积（trace facility）。**修复（挪走 / 缩掉）留到下一版**——如果它真是
`nimble_host`，能动的方向只有「使用时才起栈」和「缩栈」两条，都得先有真机数据。


---

## 附：已裁定「接受现状、不修」的事项

以下不是缺陷，是经审计端明确裁定保持现状的设计选择，记录以防日后被重复提出。

| 编号 | 事项 | 裁定 |
|---|---|---|
| AC-001 | 首页「构建 UTC 时间」恒显示 `Oct 29 2026 00:00:00`（固定戳 `1793232000`）；时间编辑器默认起点同 | 保持现状。嵌入式场景下工程确定性优先于「真实的编译日历时间」。若产品侧纠结语义，后续大版本改名为「系统版本基线日」。 |
| AC-002 | 镜像内两处 `Apr 13 2026` 字符串 | 来自 IDF 预编译 Wi-Fi/BT blob 内嵌 `__DATE__`，Espressif 发布时死常量，**永不变化**，不影响 SHA 稳定性。消除只能开 `CONFIG_APP_NO_BLOBS`（废掉 Wi-Fi/蓝牙），不做。 |
| AC-003 | `pico26.10.0` 时短码需从 `minor*10+patch` 改为 `minor*100+patch` | 已知边界：`minor≥10` 会与现有 `[100]`（26.9.10）撞码。届时报错即改，不提前动。 |
