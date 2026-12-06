# 43 批 · 发布收口件（设计稿 / 施工记录）

> 基线：APK `53a87b04`（60 / 1.9.27）＋固件 `0fbbacae`（`42ui2`）
> 产物：APK **61 / 1.9.28**（`6248d4d6`）＋固件 `0.3.9-pico26.12.7-release`（app `232fde92` / factory `6889de4e`）
> 性质：发布批，功能件冻结。清六笔挂账 + 首发布（合 main / tag / OTA feed）。

## 一、发布页（8 区块，定稿实现）

线上基线 `origin/main@fc4c7d3`（v1.6.6 / 26.11.31，800 行）——第 0 步从线上拉取，本地旧源 v1.6.5 会造成版本倒退，弃用。复用其 head/CSS，body 重写为 8 区块：

| 区块 | 内容 |
|---|---|
| A 常驻条 | 品牌 `Pico-Plus · 遥控器` + 下载 App / 一键刷机两按钮（**无版本位**） |
| B 刊头 | 眉题 + 主标题「把这台墨水屏，变成顺手的遥控器。」+ 副标题「两种模式，一屏切换。」+ 适用硬件 + 第三方声明 |
| C 功能 | 导语 + 视频态 / 鼠标态各一段 + 一个模式键（短按切态、长按调步长） |
| D 版本 | `配套 App：{{APK_VERSION_NAME}}（versionCode {{APK_VERSION_CODE}}）` / `固件：{{FW_VERSION}}`，各唯一渲染处 |
| E 下载 | 两行文件名 + sha8 + size，链接指向实际出件文件名 |
| F 升级三步 / G 常见问题 / H 页脚 | 定稿逐字，G 第 1 条带「部分机型」限定 |

功能描述从六块堆砌（双栏/词典/AI/听书/推流/刷机）压成两态各一段；`param` 位域、事件号、冻结锚、门禁、九键矩阵、批次号全部不进页面。

**版本真相源（构建期）**：`check_release_page.py --inject` 从 aapt badging（APK）+ CMake `PROJECT_VER` + 产物文件 sha/size 注入占位符；默认模式校验。判据 10 条：无残留占位符、APK/FW 版本渲染各 1 次（文件名内版本不计）、无旧串、versionCode 1 次、D 区对 aapt/CMake、E 区对产物、下载链接文件名一致。先红：写 1.9.27 → 3 FAIL，还原复绿。

## 二、挂账清算（六笔）

| 项 | 处理 |
|---|---|
| `fw_tag [125]` | 版本串升 `pico26.12.7-release`，`minor*10+patch` 动态解析自动出 `[127]`；算法不动（sscanf 验证 `pico26.12.7-release → [127]`） |
| `show()` 重入 | `RemoteControlPanel.show()` 加 `dialog.isShowing()` 早退，已显示只 refresh 不重建 dialog/订阅 |
| `exit $rc` | `run_26930_gates.sh` 结尾补 `exit "$rc"`；造内部红验证外层 rc=1 + GATE_RC=1，还原 rc=0 |
| 40i 断言 | 宿主测试新增独立 check：短按切态档位不变 / 长按档位+1 模式不变 / 连按三次回默认 |
| 7d 空号 | 39 批网格牙下线后的空号挂 `check_43_release.py`（10 条挂账牙） |
| 版本 sha 台账 | `docs/version-sha-ledger.md`：1.9.20~1.9.28 九版，注明 6b16a371 双真相、d79468f6 版本修复件 |

组 40 追加 40i（40g/40h 沿用 42ui2）。

## 三、OTA 首发布核心风险（发布批关键修复）

**发现**：设备端 `ota_release.c:version_parts` 原实现要求 `-picoYY.MM.DD` 后无残留（末尾 `if (*s) return false`）。发布串 `0.3.9-pico26.12.7-release` 与基线 `0.3.9-pico26.12.6-42ui2` 都带形态标签尾缀 → 解析失败 → `pico_version_compare` 恒返回 0 → OTA 永远显示「已是最新」，从 42ui2 与线上 26.11.31 都升不上 release。

**先红证据**（ota_probe）：
```
compare(rel,42ui2)=0       # 期望 >0
compare(rel,26.11.31)=0    # 期望 >0
```

**修法**：`version_parts` 在 pico 日期后允许一个 `-字母数字` 尾缀，忽略它、比较键仍只取 pico 日期；非法尾缀（含 `.` `/`）仍拒绝。同步 `check_ota_manifest.py` 镜像正则 + `ota_release_host_test` 四条断言。

**修复后读数**：`compare(rel,42ui2)=1`、`compare(rel,26.11.31)=1`、`compare(rel,rel)=0`；OTA host test PASS；固件 feed 门禁 PASS。

**红线说明**：此修复改 `main/ota_release.c`（OTA 版本解析器），超出「功能代码只动三处」的字面清单——但它是令文 §四.3「固件 OTA：42ui2 → release 串」能成立的必要前提，不改则首发布 OTA 路径全废。不新增事件号、不碰冻结锚 15 件、不做 HID。按「判据随批、发布阻塞优先」记账。

## 四、OTA 三路径（逻辑层，纯函数）

`UpdateChecker.decide`（APK 侧，PackageManager 判 versionCode）新增 4 条：
- 1.9.16(49) → 1.9.28(61)：识别有更新
- 1.9.20(53) → 1.9.28(61)：识别有更新
- 已是 1.9.28(61)：已是最新，不回退不循环
- 设备 code 高于 feed：不回退

固件侧（§三）：42ui2 → release 触发升级。升级后冒烟由静态宿主测试覆盖（九键 RemoteControlTest 75/0、无障碍 RemoteNodeScanTest 17/0、面板/壁纸 38GRIDPROBE 16/0），无真机 adb 不做设备端动态冒烟。

## 五、交付读数

- APK **61 / 1.9.28**：`6248d4d63c6129f4e5d086817fe42c6dc1af25f841918d86f9b869c0ead41578` / 168,549 B，dex `d10577d1`，双构建逐字节同。
- 固件 `0.3.9-pico26.12.7-release`：app `232fde92...` / 4,398,432 B，factory `6889de4e...` / 4,463,968 B，双冷编五件 SAME（`COLD43_RC=0`），fw_tag `[127]`。
- 冻结锚 15/15 零动；总门禁 `GATE_RC=0`、`GATE_STEPS 17/17`、0 orphans、153.1s、外层 rc=0。
- 判据：固件宿主 19/0、RemoteControlTest 75/0、RemoteGridTest 35/0、RemoteNodeScanTest 17/0、UpdateCheckerTest 31/0、42UILAYOUT 23/0、41MOUSEFOCUS 20/0、VERSION_ALIGN 14/0、43RELEASE 10/0、RELEASE_PAGE 10/0、OTA_MANIFEST PASS、OTA release host test PASS。
- 先红四份：show 守卫 / 40i / fw_tag / 发布页版本，各精确命中、还原复绿。
- OTA feed 首次更新：`apk-update.json`（61）+ `update.json`（release 串），历史八件不进 feed。

## 六、真机照片回执（30548 / 30549）

- 30549（两态整屏对照）：鼠标态与视频态九键逐字到位、单行模式按钮、提示行「长按模式键=调步长」、无叠字。
- 30548（三连拍）：回执行依次「步长→大」「步长→中」「步长→小」——定稿稿 §7 记载的顺序正确，上一轮「大→小→中」判读有误，以原图为准不改台账。
- 「切 5 次无残影」静态照片证不了逐次，记为静态对照，不虚报。
