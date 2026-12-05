# 39 批 · 网格遥控导航设计（实装件对应的规则书）

**状态**：已实装（批号 39，APK 1.9.23 / 56，固件 `0.3.9-pico26.12.5-39grid`）。
本文只记**规则**与**为什么**；实现细节看 `RemoteNodeScan` / `RemoteGridNavigator` /
`RemoteGridConfirm` / `RemoteGridSession` 四个类头注。

---

## 一、判据：为什么从 `isClickable` 换成「动作表含 ACTION_CLICK」

38 批真机读数（三台 App 同一次扫描）给出三条定性结论，第一条就是病根：

| App | 38 批读数 | 真因 |
|---|---|---|
| 小红书 | 中间卡片区 **0 框**，10 框全在顶/底导航 | 卡片是 delegate-only：`isClickable()=false`，可点性只在 `getActionList()` 的 `ACTION_CLICK` 里 |
| B 站 | 一张卡被切成两三个框 | 卡片与卡内文字块分别「可点」，旧判据把它们当兄弟 |
| 系统界面 | 正常 | 原生控件自己实现 onClick |

结论：**候选 = `isClickable() || 动作表含 ACTION_CLICK`**，且仍需 `enabled` 与有效 bounds。
只认 `isClickable` 等于「只认自己实现 onClick 的控件」，把 App 的主内容区整片漏掉。

反例约束（防止判据放宽成「凡节点皆候选」）：既不可点、动作表里也没有 ACTION_CLICK 的
容器**不得**入候选——`RemoteNodeScanTest` 37a 的对照组咬这一条。

## 二、聚合：三条定稿规则（顺序不能换）

1. **视口上限**：`bounds` 面积 > 视口 80% 的容器**不作候选**。
   它的子节点照收——只丢容器本身，不牵连子树。这条防的是「整屏可点的根把全部卡片
   吞成一格」；38 批真机里 B 站首页根节点确实带 ACTION_CLICK。
2. **同 bounds 去重**：完全相同的框只留一个。同一张卡被内外两层同时标可点很常见。
3. **父子包含归并**：外层包含内层且面积 ≥ 内层 1.5 倍 → 丢内层。
   卡片（delegate-only，现在能抓到了）因此把标题/封面/作者三块吞成一个框，B 站的
   碎框问题在这条上收口。

**为什么不做「同级兄弟归并到非可点父容器」**：父容器不可点时，它多半是列表/行容器，
把两个并排的卡片并成一格，比碎框更糟（按下去开哪个？）。令只给了 80% 这一条上限，
本批不加未经验证的额外启发式；真机六项里带 39 vs 38 的对照截图，若出现「中途尺寸列表
容器吞格」，40 批按真实样本再收紧。

**已知残留风险**：面积在 40%~80% 视口之间、自身 delegate-clickable 的列表容器仍会
吞掉其内卡片。38 批样本里未出现；真机读数会告诉我们它存不存在。

## 三、焦点与导航

- **缓存内容**：只缓存**视口内**候选的 `bounds + className`（无文本）。滚出屏幕的卡
  留着也点不到，留着只会让焦点跑到看不见的地方。
- **阅读顺序**：先按 `top` 分带（容差 24 px），带内按 `left`。`next` / `prev` 就是这条
  顺序的前后一格；行尾的 next 落到下一行首格，不绕回。
- **四向移动**：方向锥 ±45°（横向偏移 ≤ 前向距离），锥内取 `前向距离 + 2×横向偏移`
  最小者。单步一格，锥内无候选则**不动**（不崩、不绕回）。
- **设备接线**：ev10 = `next`、ev11 = `prev`（37 批体感左右倾的既有语义），ev7 = 确认。
  上/下两向已实装并有宿主用例（37e），但**本批不绑事件**——不新增事件号是红线；
  真要上下，得先在协议层定案。
- **过期与重扫**：缓存 5 s 过期；`TYPE_WINDOW_STATE_CHANGED` 只作废缓存（`invalidate`），
  下一次动作触发重扫。重扫限频 500 ms。
- **重扫保焦点**：重扫出同一 bounds 的框时焦点不动，否则每次重扫都弹回第一格，
  用户会以为「按了没反应」。

## 四、确认（CONFIRM）

- `performAction(ACTION_CLICK)` 的 **boolean 返回值入日志**：`GRID click rc=true/false`。
  `DELIVER` 不作证据（36 批纪律：dispatchGesture 交出去就算「成功」，系统拒收也无声）。
  返回值只证明「系统收到了这次点击」，**不等于界面起反应**，验收仍以肉眼为准。
- **失效重试恰好一次**：焦点框找不到节点（`rc=none`）→ 重扫 → 再点一次 → 仍失败提示。
  `rc=false`（系统拒绝）不重试——重试一次也是 false，只会让用户以为按了两下。
- 日志三种形态：`rc=true`、`rc=false`、`rc=none retry=1`。真机判读时前两种要分开查
  （前者多为遮挡/不可点，后者多为树已换）。

## 五、降级（38 批设计稿落地）

判定顺序（`RemoteNodeScan.decide`）：

```
root == null                      → NULL_ROOT
根 className 含 WebView           → WEBVIEW
根包名 ∈ {自身, systemui, *inputmethod*} → EXCLUDED
视口内候选 < 2                     → SPARSE
否则                               → NONE（网格态）
```

- 降级时本帧改走**盲滑**：`GRID_PREV` → 下滑（param=1），`GRID_NEXT` / `GRID_CONFIRM`
  → 上滑（param=0）。复用 37 批体感翻页同一条 `dispatchGesture` 路径，不新开通道。
  降级界面没有焦点可确认，上滑是「往下看一条」唯一不会造成误操作的动作。
- 提示只出一次/每种原因一次（`degradeNotified`），2 s Toast，不阻断阅读。
- **固件零感**：设备照发原帧，它不知道手机降级了；改判定永远不需要动固件。
- **自愈**：窗口一变就作废缓存，重扫出网格即自动回到 GRID_OK，不需要重进页面。

## 六、进出与线程

- 进：收到 `param=2` 帧即进入（无状态，不缓存模式）。
- 出：收到任何 `param=0/1` 帧即退出并撤 overlay；服务解绑/销毁同样撤。
- 退出判定放在**投递壳**（`RemoteAndroidSink`），路由层保持纯函数——「网格还开着吗」
  是手机运行态，不是帧的属性。
- 抓根必须在主线程；遍历在 worker（200 节点 = 200+ 次 binder IPC，主线程会卡 1~3 s）。
  确认时 worker 需要新根 → 阻塞等主线程抓一次（1.5 s 超时），不跨线程持有节点对象。

## 七、日志纪律

- 只打数量 / bounds / className / packageName；**不读** `getText` / `contentDescription`。
- 路由日志：`mode=grid ev=PAGE`（不写成 `tilt=PAGE`——它不是倾斜帧）。
- 确认日志：`GRID click rc=…`；降级日志：`GRID degrade=<REASON> … -> blind swipe param=<0|1>`。

## 八、判据映射（组 37 → 实现位置）

| 判据 | 咬什么 | 在哪 |
|---|---|---|
| 37a | delegate-only 被抓到（先红：换回 isClickable） | RemoteNodeScanTest |
| 37b | 卡片聚合 + >80% 容器不作候选（先红：删上限） | RemoteNodeScanTest |
| 37c | 自身/系统窗口不入候选；诊断路径 pkg 保留 | RemoteNodeScanTest + check_39 |
| 37d | rc 入日志 + 失效重扫重试一次（先红：删 rc） | RemoteGridTest |
| 37e | 四向最近邻 / 单步 / 边界 / 重扫保焦点 | RemoteGridTest |
| 37f | 降级四触发 + 自愈 + 固件零感 | RemoteGridTest + check_39 |
| 37g | 日志零文本（0 处 getText 调用） | check_39 |
| 37h | ev7 param=mode；param=2 三键全走网格；0/1 零变化 | RemoteControlTest + app_remote_host_test + check_39 |
| 37i | 面板告知文案在位（38 批债） | check_39 |
