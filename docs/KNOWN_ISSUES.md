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

## 附：已裁定「接受现状、不修」的事项

以下不是缺陷，是经审计端明确裁定保持现状的设计选择，记录以防日后被重复提出。

| 编号 | 事项 | 裁定 |
|---|---|---|
| AC-001 | 首页「构建 UTC 时间」恒显示 `Oct 29 2026 00:00:00`（固定戳 `1793232000`）；时间编辑器默认起点同 | 保持现状。嵌入式场景下工程确定性优先于「真实的编译日历时间」。若产品侧纠结语义，后续大版本改名为「系统版本基线日」。 |
| AC-002 | 镜像内两处 `Apr 13 2026` 字符串 | 来自 IDF 预编译 Wi-Fi/BT blob 内嵌 `__DATE__`，Espressif 发布时死常量，**永不变化**，不影响 SHA 稳定性。消除只能开 `CONFIG_APP_NO_BLOBS`（废掉 Wi-Fi/蓝牙），不做。 |
| AC-003 | `pico26.10.0` 时短码需从 `minor*10+patch` 改为 `minor*100+patch` | 已知边界：`minor≥10` 会与现有 `[100]`（26.9.10）撞码。届时报错即改，不提前动。 |
