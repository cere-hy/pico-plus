/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：37 批 —— 体感遥控页（app_remote）。在 35 批纯按键页上并入体感总开关与
 * 视频/阅读模式，两个切换都留在墨水屏页面里（手机面板零新增设置项）。
 * 39 批：模式由两态扩三态（视频 / 阅读 / 网格），翻页键随帧带 param=模式——
 * 网格是「同一帧、不同目标」，因此事件号一个没加，APK 侧凭 param=2 无状态进入。
 * 40 批：扩到四态（+鼠标），物理方向键全权接管四向；param 低 2 位仍是模式，
 * 第 2..3 位带步长、bit4 是「长按 VOL 的媒体覆盖」——帧仍 24 B，事件号一个没加。
 * 41 批：形态收敛为二态（视频 0 / 鼠标 1），阅读并入鼠标、网格下线。鼠标态九键
 * 逐格映射：方向键移光标、PAGE 原位改「轻点」、腾出的 PAUSE 位写「翻页」、
 * PLAY 做播放/暂停 toggle；体感改做上下翻页、不再移光标。bit4 媒体覆盖废弃。
 * 键面跨态换字先抹底再画（修 30436 叠字），帧仍 24 B、事件号仍一个没加。
 * 42 批：UI 排版规范落码——状态区文案「测量先行」（rm_text_fit 量宽→截尾补省略号，
 * 修 30476 画到屏外）；步长从长句挪到按钮区，设备只显示档位名（大/中/小），像素由
 * APK 按屏宽换算；其余重绘点沿用「先抹后画」审计。
 * 42ui2（U7 单行回归）：42 批把「长按=步长：中」塞进模式按钮做副字，56 px 按钮
 * 塞两行压到边框，九宫格节奏也被单侧打破——这是「塞太多」型 UI 事故。现改回：
 * 按钮只放自身语义「模式：鼠标」单行；隐藏交互的发现性提示归提示行
 * 「长按模式键=调步长」；切档瞬间回执行临时显示「步长→中/小/大」1.6 s 后复原。
 * 规范因此补 U7：提示不进主控件，提示行与按钮字面零重复。
 *
 * 为什么开关与模式都放设备侧：传感器电源只能设备管（APK 碰不到）；模式放设备侧
 * 还有一个结构好处——每帧自带 param，APK 无状态路由，「两个状态源不同步」这个
 * 隐患从设计上就不存在。
 *
 * 五条纪律（都来自 34/35/36 批的真机教训）：
 *  ① 进页即补链路；链路态变化自己刷状态区，不要求退页重进。
 *  ② 体感开关**进页默认关**、退页与断连强制关：传感器不空转是电源纪律。
 *  ③ 模式持久化，开关不持久化——开关是「这一次用不用」，模式是「习惯」。
 *  ④ 开关开着但没链路时倾斜照发，走既有 not_ready 回执，不静默吞掉。
 *  ⑤ 倾斜回调在**任务上下文**，只做「发帧 + 置待回执」，画屏与 NVS 全回主循环。
 *     DELIVER 类日志只证明「交了桥」，验收一律以肉眼可见动作为准（36 批挂账）。
 *
 * English: the 37th-batch remote page. Tilt master switch and video/reading mode
 * both live on the e-ink page; the phone panel gains no setting. The 39th batch
 * adds a third state (grid) and makes the PAGE key carry param=mode - the same
 * frame, a different target, so no new event number is needed.
 */

#include <stdio.h>
#include <string.h>

#include "app.h"
#include "app_remote_tilt.h"
#include "esp_log.h"
#include "push_sink.h"
#include "remote_evt.h"
#include "settings.h"
#include "ui_kit.h"

#define TAG "app_remote"

#define RM_COLS 3
#define RM_ROWS 3
#define RM_GAP 22
#define RM_KEY_H 184
/// 状态区：链路态一行 + 回执行一行 + 两个切换 + 两行退出提示。压到 190 px 后
/// 九宫格仍有 778 px 竖向余量（596 px 内容），不必再减回执行。
/// 40 批预算：toggles 8+56、链路 72、提示 104、退出 134、返回 160，行高 28 →
/// 末行底 188 ≤ 190 ≤ 200。新增操作说明**替换**第 2 行，不加行。
#define RM_STATUS_H 190
_Static_assert(RM_STATUS_H <= 200, "status area budget is 200 px (40th batch)");
_Static_assert(160 + 28 <= RM_STATUS_H, "the last status line must fit");
#define RM_IDLE_MS 30000
/// 进页补链路的窗口。30 min 与组件默认窗口同量级：窗口太短会在长会话中途断开
/// 已连接的手机（push_session 在 CONNECTED 态也看窗口到期），太长则离开页面后
/// 靠 on_exit 收摊。到窗口仍未连上时 on_tick 会再补一次（10 s 节流）。
#define RM_ARM_WINDOW_MS 1800000u
#define RM_REARM_MS 10000
/// 状态区两个切换的高度与间距（宽度按可用宽等分）。
#define RM_TOGGLE_H 56
#define RM_TOGGLE_GAP 44

typedef struct {
    uint8_t ev;
    const char* cn;
    const char* en;
} rm_key_t;

/// 事件号与文案一一对应（1..9 基线冻结，见 remote_evt.h）。顺序即屏上顺序。
static const rm_key_t k_keys[RM_ROWS * RM_COLS] = {
    {REMOTE_EV_PREV, "上一", "PREV"},
    {REMOTE_EV_PLAY, "播放", "PLAY"},
    {REMOTE_EV_NEXT, "下一", "NEXT"},
    {REMOTE_EV_VOL_UP, "音量+", "VOL+"},
    {REMOTE_EV_HOME, "主页", "HOME"},
    {REMOTE_EV_VOL_DOWN, "音量-", "VOL-"},
    {REMOTE_EV_PAGE, "翻页", "PAGE"},
    {REMOTE_EV_BACK, "返回", "BACK"},
    {REMOTE_EV_PAUSE, "暂停", "PAUSE"},
};

/// 链路展示态。WAIT 与 BLE_OFF 分开：后者不是「手机没来」，是根本没法广播。
typedef enum {
    RM_LINK_WAIT = 0,
    RM_LINK_UP,
    RM_LINK_XFER,
    RM_LINK_BLE_OFF,
} rm_link_t;

/**
 * 长按状态。on_touch 只在按下沿被调用一次，抬手指令收不到；因此长按在 on_tick
 * 里按「按下时刻 + 触摸快照是否仍 touched」结算：到 600 ms 先结长按，抬手时若
 * 还没结过长按就补短按。这样短按延迟到抬手（导航态可接受），长按不必另开定时器。
 */
typedef enum {
    RM_HOLD_NONE = -1,
    RM_HOLD_MODE = 0,
} rm_hold_t;

static rm_hold_t s_hold = RM_HOLD_NONE;
static int64_t s_hold_since_ms;
static bool s_hold_fired;
static int64_t s_hold_last_ms;
/// 下次局部刷新是否要连九宫格一起推（模式跨导航态边界时键面换字）。
static bool s_area_keys;

/// 首页 desc 的同名符号（app_dashboard.c 定义）；本页只做「回首页」一处引用。
extern const app_desc_t app_dashboard;

/// 按键下方提示行（tap 结果 / 模式操作说明 / 体感回执）。40 批最长一行是
/// 「光标：方向键移动 翻页轻点 步长80」约 54 B，留一倍余量。
/// 42 批：加长到 192 B——测量截尾的缓冲与最长文案留同一档余量（128 B 只够
/// 42 个汉字，真机注入长文案会先被缓冲区截断、绕过量宽判据）。
/// 42ui2：这一行平时是提示行「长按模式键=调步长」，切档 1.6 s 内临时当回执行。
static char s_hint_buf[192] = "长按模式键=调步长";
static int64_t s_idle_ms;
static int64_t s_last_arm_ms;
static rm_link_t s_link = RM_LINK_WAIT;
/// 本次进页是否由本页拉起的广播。只有「自己开的」才由 on_exit 收摊，
/// 从推送页带着链路进来时不得把别人的会话掐掉。
static bool s_armed_by_page;
/// 本次进页补链路失败（电量不足 / 组件拒绝）。UI 不能继续写「已开始广播」。
static bool s_arm_failed;

/// 体感总开关（进页默认关，不持久化）与模式（41 批二态持久化：0 视频 / 1 鼠标）。
/// 阅读并入鼠标，网格下线；NVS 里的旧值 2/3 读出即归 0（见 settings.c）。
static bool s_tilt_on;
static uint8_t s_mode;
/// 鼠标步长档（0=大 / 1=中 / 2=小，像素由 APK 按屏宽换算）。模式键长按循环；
/// 只活在本页会话里（退出重进回默认档 0），因为它是「这一次瞄准用多细」，不是习惯。
static uint8_t s_step_idx;
/// 42ui2：切档回执行的到期时刻（0 = 不在闪显）。到点把提示行换回 U7 的常驻文案。
/// 只用主循环既有 now_ms，不新开时间源。
static int64_t s_step_flash_until;
/// 倾斜任务置的待回执：谁在什么时刻发了哪一帧、成没成。任务上下文只写这三个，
/// 主循环读走后清掉——跨任务的界面文案因此只有一处写者。
static volatile bool s_tilt_pending;
static volatile uint8_t s_tilt_pending_ev;
static volatile float s_tilt_pending_deg;
static volatile bool s_tilt_pending_ok;

/// 模式态数（41 批二态：0 视频 / 1 鼠标）。循环用它取模，别处不写 2。
#define RM_MODE_COUNT 2u
#define RM_MODE_MOUSE 1u

/// 长按判定。600 ms 与手机侧长按同量级；41 批只保留模式键长按（步长循环），
/// VOL 长按的媒体覆盖随 bit4 一并废弃。
#define RM_LONG_MS 600

/// 42ui2：切档回执行的停留时长。1.6 s 够看清「步长→中」，又不至于把提示行常占。
#define RM_STEP_FLASH_MS 1600

/// param 位域（40 批引入，41 批收敛）：低 2 位模式（仅 0/1）、第 2..3 位步长档。
/// 为什么仍挤在 param 里：push_sink / remote_evt 三件在冻结锚内，帧 flags 字节
/// 不能碰；param 是固件唯一能自由写的载荷，且老接收端只取低 2 位，天然兼容。
/// bit4 媒体覆盖在 41 批废弃，不再置位（保留位定义只为读旧帧时能识别）。
#define RM_PARAM_MODE_MASK 0x3u
#define RM_PARAM_STEP_SHIFT 2
#define RM_PARAM_MEDIA_OVERRIDE 0x10u

/// 模式的中文短名（状态区按钮用）。未知值按视频——与 APK 侧「非法位按视频处理」同口径。
static const char* rm_mode_cn(uint8_t m) {
    return m == RM_MODE_MOUSE ? "鼠标" : "视频";
}

/// 模式的日志短名（英文）。41 批二态只留 "video" / "mouse"；
/// 「mode -> mouse (1)」是令文点名的现场判读行。
static const char* rm_mode_tag(uint8_t m) {
    return m == RM_MODE_MOUSE ? "mouse" : "video";
}

/**
 * 步长档 → 档位名（42 批）。设备只说「大/中/小」，**不说像素**：像素是 APK 按
 * 屏宽算的（W/12、W/24、W/48，夹 20..320），设备若显示像素，就会重演 40 批
 * 「显示值 ≠ 真实值」。档位编号才是两端共用的唯一真相（param bit2..3）。
 */
static const char* rm_step_cn(void) {
    switch (s_step_idx) {
        case 1: return "中";
        case 2: return "小";
        default: return "大";
    }
}

/**
 * 键面字样（41 批二态）。鼠标态九键逐格换字：PAGE 原位改「轻点」，腾出的
 * PAUSE 位写「翻页」，PLAY 写「播放/暂停」；HOME/BACK 不变。视频态逐字复原。
 * **只改显示**，事件号一个不变——接收端靠 param 判语义。
 */
static const char* rm_key_cn(int idx) {
    if (s_mode == RM_MODE_MOUSE) {
        switch (k_keys[idx].ev) {
            case REMOTE_EV_PREV: return "上移";
            case REMOTE_EV_PLAY: return "播放/暂停";
            case REMOTE_EV_NEXT: return "下移";
            case REMOTE_EV_VOL_UP: return "左移";
            case REMOTE_EV_VOL_DOWN: return "右移";
            case REMOTE_EV_PAGE: return "轻点";
            case REMOTE_EV_PAUSE: return "翻页";
            default: break;
        }
    }
    return k_keys[idx].cn;
}

static const char* rm_key_en(int idx) {
    if (s_mode == RM_MODE_MOUSE) {
        switch (k_keys[idx].ev) {
            case REMOTE_EV_PREV: return "UP";
            case REMOTE_EV_PLAY: return "PLAY";
            case REMOTE_EV_NEXT: return "DOWN";
            case REMOTE_EV_VOL_UP: return "LEFT";
            case REMOTE_EV_VOL_DOWN: return "RIGHT";
            case REMOTE_EV_PAGE: return "TAP";
            case REMOTE_EV_PAUSE: return "PAGE";
            default: break;
        }
    }
    return k_keys[idx].en;
}

/// 鼠标态的模式载荷：低 2 位模式(1) + 步长档。视频态回 0（步长无意义）。
static uint32_t rm_mode_param(void) {
    uint32_t p = (uint32_t)(s_mode & RM_PARAM_MODE_MASK);
    if (s_mode == RM_MODE_MOUSE) {
        p |= ((uint32_t)s_step_idx & 0x3u) << RM_PARAM_STEP_SHIFT;
    }
    return p;
}

/**
 * 九键 param（41 批口径）：
 *   ev3..7  鼠标态带「模式 1 + 步长」，视频态恒 0；
 *   ev1/2   鼠标态带 1（toggle / 翻页），视频态恒 0；
 *   ev8/9   二态恒 0（BACK/HOME 语义不变）；
 *   ev10/11 恒带模式（发送点在 rm_on_tilt_event，见 rm_mode_param）。
 * ev1/2 不带步长：toggle 与翻页不用步长，位域保持最小。
 */
static uint32_t rm_key_param(uint8_t ev) {
    if (ev == REMOTE_EV_PLAY || ev == REMOTE_EV_PAUSE) {
        return s_mode == RM_MODE_MOUSE ? (uint32_t)RM_MODE_MOUSE : 0u;
    }
    if (ev >= REMOTE_EV_PREV && ev <= REMOTE_EV_PAGE) {
        return s_mode == RM_MODE_MOUSE ? rm_mode_param() : 0u;
    }
    return 0u;
}

/**
 * 提示行（U7，42ui2）：只写**按钮字面表达不了**的信息。键面已经印着「上移/下移/
 * 轻点/翻页/播放」，再写一遍是重复；唯一非显然的是「长按模式键可以调步长」。
 * 两态同一句，9 个字（22 px × 9 = 198 px ≪ 可用宽），量宽必过。
 */
static void rm_set_mode_hint(void) {
    snprintf(s_hint_buf, sizeof(s_hint_buf), "%s", "长按模式键=调步长");
}

/* ---- 版式 ---- */

static int rm_key_w(void) {
    return (ui_w() - 2 * UI_MARGIN - (RM_COLS - 1) * RM_GAP) / RM_COLS;
}

/// 九宫格顶边：在页眉之下与状态区之上居中，上下留白均衡。
static int rm_grid_top(void) {
    const int status_top = ui_h() - UI_MARGIN - RM_STATUS_H;
    const int area_top = UI_CONTENT_TOP + 16;
    const int grid_h = RM_ROWS * RM_KEY_H + (RM_ROWS - 1) * RM_GAP;
    const int top = area_top + (status_top - 16 - area_top - grid_h) / 2;
    return top < area_top ? area_top : top;
}

static EpdRect rm_key_rect(int idx) {
    return (EpdRect){
        .x = UI_MARGIN + (idx % RM_COLS) * (rm_key_w() + RM_GAP),
        .y = rm_grid_top() + (idx / RM_COLS) * (RM_KEY_H + RM_GAP),
        .width = rm_key_w(),
        .height = RM_KEY_H,
    };
}

/// 触控热区：比视觉框四边各外扩 4 px（合计 +8 px），补墨水屏边角容差。
/// 间距 22 > 8，相邻热区不重叠。
static EpdRect rm_hit_rect(int idx) {
    EpdRect r = rm_key_rect(idx);
    r.x -= 4;
    r.y -= 4;
    r.width += 8;
    r.height += 8;
    return r;
}

static int rm_status_top(void) {
    return ui_h() - UI_MARGIN - RM_STATUS_H;
}

static int rm_toggle_w(void) {
    return (ui_w() - 2 * UI_MARGIN - RM_TOGGLE_GAP) / 2;
}

static EpdRect rm_tilt_rect(void) {
    return (EpdRect){UI_MARGIN, rm_status_top() + 8, rm_toggle_w(), RM_TOGGLE_H};
}

static EpdRect rm_mode_rect(void) {
    return (EpdRect){UI_MARGIN + rm_toggle_w() + RM_TOGGLE_GAP, rm_status_top() + 8,
                     rm_toggle_w(), RM_TOGGLE_H};
}

static EpdRect rm_toggle_hit(EpdRect r) {
    r.x -= 4;
    r.y -= 4;
    r.width += 8;
    r.height += 8;
    return r;
}

/* ---- 链路 ---- */

static bool rm_ble_ready(void) {
    return app_settings_ble_turner() && !app_settings_flight_mode();
}

static rm_link_t rm_link_now(void) {
    if (!push_sink_link_up()) return rm_ble_ready() ? RM_LINK_WAIT : RM_LINK_BLE_OFF;
    if (push_sink_state() == PUSH_STATE_RECEIVING) return RM_LINK_XFER;
    return RM_LINK_UP;
}

static const char* rm_link_text(void) {
    switch (s_link) {
        case RM_LINK_BLE_OFF: return "蓝牙已关闭：设置 → 蓝牙 打开后可连";
        case RM_LINK_WAIT:
            // 42ui2：30 秒无连接退回首页是按钮字面表达不了的时限信息，随链路态走，
            // 不占提示行（提示行让给「长按模式键=调步长」）。
            return s_arm_failed ? "无法开启广播：检查电量/蓝牙后退出重进"
                                : "等待手机连接…（30 秒无连接退回首页）";
        case RM_LINK_XFER: return "正在接收…（壁纸/文件），遥控帧照发";
        default: return "已连接：可以直接按键";
    }
}

/**
 * 补链路：没有订阅链路时拉起推送广播。只做组件已有的 arm 动作，不新开时间源。
 * 返回 true 表示本页开启了一个窗口（on_exit 负责收摊）。
 */
static bool rm_arm(void) {
    if (!rm_ble_ready()) {
        ESP_LOGI(TAG, "adv skipped: bluetooth off / flight mode");
        return false;
    }
    const esp_err_t err = push_sink_arm(0, RM_ARM_WINDOW_MS);
    if (err == ESP_OK) {
        s_armed_by_page = true;
        s_arm_failed = false;
        ESP_LOGI(TAG, "adv on enter: arm ok window=%u ms", (unsigned)RM_ARM_WINDOW_MS);
        return true;
    }
    // INVALID_STATE = 已有会话在跑（从推送页带着链路进来），属正常，不刷警告。
    if (err != ESP_ERR_INVALID_STATE) {
        s_arm_failed = true;
        ESP_LOGW(TAG, "adv on enter: arm failed err=%d", (int)err);
    }
    return false;
}

/**
 * 输入抽象层（34 批续，37 批扩参，39/40 批扩模式语义）：按键回调、倾斜回调与发射
 * 之间的唯一接缝。
 *
 * param 口径（41 批二态规则，见 rm_key_param/rm_mode_param）：
 *   ev3..7  鼠标态带「模式 1 + 步长」，视频态恒 0；ev1/2 鼠标态带 1、视频态 0；
 *   ev8/9 恒 0；ev10/11 恒带模式。bit4 媒体覆盖随 VOL 长按一并废弃。
 * 「唯一允许直调 push_sink_remote_evt_send 的地方是本函数」继续成立，只是现在走的是
 * 带 param 的 send2；别处出现 send 直调即视为绕过抽象层。
 */
static bool remote_input_emit(uint8_t event, uint32_t param) {
    return push_sink_remote_evt_send2(event, param);
}

/* ---- 绘制 ---- */

static void draw_key(uint8_t* fb, int idx) {
    const EpdRect r = rm_key_rect(idx);
    ui_draw_choice_round_rect(fb, r, UI_BTN_RADIUS, false);
    // 内缩 12 px 的自适应文本框：中文大、英文小，各自按框宽缩到放得下。
    // 旧版单行居中绘制不量宽，长标签（音量+ Vol+）会直接顶到框边。
    ui_text_box(fb, (EpdRect){r.x + 12, r.y + 28, r.width - 24, 72}, 40,
                rm_key_cn(idx), EPD_DRAW_ALIGN_CENTER, false);
    ui_text_box(fb, (EpdRect){r.x + 12, r.y + 112, r.width - 24, 38}, 22,
                rm_key_en(idx), EPD_DRAW_ALIGN_CENTER, false);
}

/**
 * U2（42 批）· 先抹后画的全调用点审计。凡是返回 APP_REDRAW_AREA / PAGE 的路径，
 * 重绘前必须已经擦过：
 *   - rm_mode_cycle → rm_redraw_keys（整块 fill）+ rm_paint_status（fill 起手）
 *   - rm_step_cycle → 只动状态区，rm_paint_status fill 起手
 *   - 体感开关点击 → 只动状态区，rm_paint_status fill 起手
 *   - 体感回执刷新 → 只动状态区，同上
 *   - render（整页）→ ui_clear_page + draw_key 全量
 * 键面只允许经 rm_redraw_keys 重画；`draw_key(` 的直接调用点仅 render 与
 * rm_redraw_keys 两处（结构牙 40b 咬这一条）。
 */
/// 39b（30436 残影）：跨态整块键面换字时，先按背景色擦掉九宫格整块再逐键重画。
/// 只重画不擦，旧字会从新字的笔画缝里透出来（墨水屏局部刷新的典型叠字）。
/// 与 37 批状态区「先 fill 再画」同源；整块擦一次连键间 gap 一起清，不做逐键擦。
static void rm_redraw_keys(uint8_t* fb) {
    const int top = rm_key_rect(0).y - 4;
    const int bottom = rm_key_rect(RM_ROWS * RM_COLS - 1).y + RM_KEY_H + 4;
    ui_fill_round_rect(fb, (EpdRect){0, top, ui_w(), bottom - top}, 0, 0xFF);
    for (int i = 0; i < RM_ROWS * RM_COLS; ++i) draw_key(fb, i);
}

/**
 * U1（42 批）· 测量先行：状态区单行文案先按字模量宽，放得下才原样画；放不下
 * 按码点截断并补省略号，**绝不越过 x + max_w**。30476 的故障是提示行直接
 * ui_text 直绘、没有宽度约束，长句把末段画到屏外。
 *
 * 只用于状态区左对齐行；按钮内文案仍由 ui_text_box 自适应缩放（那是控件语义）。
 * 返回实际绘制宽度（0 = 空串或没有可用宽度）。
 */
static int rm_text_fit(uint8_t* fb, int x, int y_top, int max_w, int px, const char* text) {
    if (!text || !text[0] || max_w <= 0) return 0;
    const int full = ui_text_fixed_width_px(px, text);
    if (full <= max_w) {
        ui_text(fb, x, y_top, px, text, EPD_DRAW_ALIGN_LEFT, false);
        return full;
    }
    const char* ell = "…";
    const int ell_w = ui_text_fixed_width_px(px, ell);
    char buf[192];   /* 960 宽屏 22 px 字模约 42 字，192 B 足够 */
    size_t n = 0;
    int w = 0;
    const unsigned char* p = (const unsigned char*)text;
    while (*p) {
        const size_t step = *p < 0x80u ? 1u
                          : (*p & 0xE0u) == 0xC0u ? 2u
                          : (*p & 0xF0u) == 0xE0u ? 3u : 4u;
        if (n + step + 4 >= sizeof(buf)) break; /* 给省略号留字节 */
        memcpy(buf + n, p, step);
        n += step;
        buf[n] = 0;
        const int nw = ui_text_fixed_width_px(px, buf);
        if (nw + ell_w > max_w) { n -= step; buf[n] = 0; break; }
        w = nw;
        p += step;
    }
    if (n == 0) return 0;
    strncat(buf, ell, sizeof(buf) - strlen(buf) - 1);
    ui_text(fb, x, y_top, px, buf, EPD_DRAW_ALIGN_LEFT, false);
    return w + ell_w;
}

/// 只画状态区。render 与「状态区局部刷新」共用这一份：两块画法必须一模一样，
/// 否则局部刷新之后同一页会出现两种版式。
static void rm_paint_status(uint8_t* fb) {
    const int sy = rm_status_top();
    ui_fill_round_rect(fb, (EpdRect){0, sy, ui_w(), RM_STATUS_H}, 0, 0xFF);
    ui_hairline(fb, sy, UI_MARGIN, ui_w() - 2 * UI_MARGIN, 0x70);

    const EpdRect rt = rm_tilt_rect();
    ui_draw_choice_round_rect(fb, rt, UI_BTN_RADIUS, s_tilt_on);
    ui_text_box(fb, (EpdRect){rt.x + 8, rt.y + 12, rt.width - 16, 32}, 30,
                s_tilt_on ? "体感：开" : "体感：关", EPD_DRAW_ALIGN_CENTER, false);

    const EpdRect rm = rm_mode_rect();
    // 模式与开关的关系写在框里：开关关时模式框仍是灰框（可见但不暗示已生效）。
    ui_draw_choice_round_rect(fb, rm, UI_BTN_RADIUS, s_mode != 0);
    // 42ui2（U7）：按钮只放自己的语义字样——单行「模式：鼠标」，基线/字级与
    // 体感按钮完全对称。副字删除：56 px 高塞 26 px + 15 px 两行会压到边框，
    // 九宫格节奏也被单侧打破（42 批的反面教材，见 U7）。
    char mode_line[24];
    snprintf(mode_line, sizeof(mode_line), "模式：%s", rm_mode_cn(s_mode));
    ui_text_box(fb, (EpdRect){rm.x + 8, rm.y + 12, rm.width - 16, 32}, 30,
                mode_line, EPD_DRAW_ALIGN_CENTER, false);

    // U1：四行左对齐文案统一走测量→截尾，禁止直绘溢出（30476）。
    const int line_w = ui_w() - 2 * UI_MARGIN;
    rm_text_fit(fb, UI_MARGIN, sy + 72, line_w, UI_PX_CAPTION, rm_link_text());
    rm_text_fit(fb, UI_MARGIN, sy + 104, line_w, UI_PX_CAPTION, s_hint_buf);
    rm_text_fit(fb, UI_MARGIN, sy + 134, line_w, UI_PX_CAPTION,
                "退出：物理下键 → 功能菜单 → 首页");
    rm_text_fit(fb, UI_MARGIN, sy + 160, line_w, UI_PX_CAPTION,
                "返回遥控：右下角箭头");
}

static void render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    ui_draw_header(fb, "遥控 Remote", "纯按键 · 基线 1..9 · 体感");
    for (int i = 0; i < RM_ROWS * RM_COLS; ++i) draw_key(fb, i);
    rm_paint_status(fb);
}

/* ---- 体感 ---- */

/// 任务上下文：发帧 + 置待回执。不画屏、不写 NVS、不打 UI 文案。
static void rm_on_tilt_event(uint8_t ev, float deg) {
    // 倾斜恒带当前模式；鼠标态再带步长（但 41 批的倾斜只用于上下翻页，步长不参与）。
    const bool ok = remote_input_emit(ev, rm_mode_param());
    s_tilt_pending_ev = ev;
    s_tilt_pending_deg = deg;
    s_tilt_pending_ok = ok;
    s_tilt_pending = true;
}

static void rm_tilt_set(bool on, app_ctx_t* ctx) {
    if (on == s_tilt_on) return;
    if (on) {
        if (ctx->sensor_ready && app_remote_tilt_start(ctx->acc, rm_on_tilt_event)) {
            s_tilt_on = true;
            ESP_LOGI(TAG, "tilt switch on (mode=%u)", (unsigned)s_mode);
        } else {
            s_tilt_on = false;
            s_step_flash_until = 0;
            snprintf(s_hint_buf, sizeof(s_hint_buf), "%s",
                     ctx->sensor_ready ? "体感启动失败：传感器忙" : "体感不可用：无传感器");
            ESP_LOGW(TAG, "tilt switch on refused (sensor_ready=%d)", (int)ctx->sensor_ready);
        }
    } else {
        s_tilt_on = false;
        app_remote_tilt_stop();
        ESP_LOGI(TAG, "tilt switch off: task stopped, sensor powered down");
    }
}

/// 链路掉下来时强制关：手机都断了，传感器没有理由继续 25 Hz 采样。
static void rm_tilt_force_off(const char* why) {
    if (!s_tilt_on) return;
    s_tilt_on = false;
    app_remote_tilt_stop();
    ESP_LOGI(TAG, "tilt forced off: %s", why);
}

/* ---- 交互 ---- */

/// 发一个键（短按路径）。param 按 40 批统一规则取；日志与固件 REMOTE_EVT、APK
/// 入口锚三方对账用同一组值。
static app_redraw_t rm_send_key(app_ctx_t* ctx, int idx) {
    const uint8_t ev = k_keys[idx].ev;
    const uint32_t param = rm_key_param(ev);
    const bool sent = remote_input_emit(ev, param);
    s_step_flash_until = 0;   /* 新回执覆盖「步长→X」，旧的复原倒计时作废 */
    if (sent) {
        snprintf(s_hint_buf, sizeof(s_hint_buf), "%s → 已发送 (event=%u)",
                 rm_key_cn(idx), (unsigned)ev);
        ESP_LOGI(TAG, "tap event=%u param=%u sent=1", (unsigned)ev, (unsigned)param);
    } else {
        snprintf(s_hint_buf, sizeof(s_hint_buf), "%s → 未发送：not_ready (event=%u)",
                 rm_key_cn(idx), (unsigned)ev);
        ESP_LOGI(TAG, "tap event=%u param=%u sent=0 not_ready", (unsigned)ev,
                 (unsigned)param);
    }
    (void)ctx;
    return APP_REDRAW_PAGE;
}

/// 模式键短按：二态循环 视频(0) ⇄ 鼠标(1)。二态每次切都换字，统一走
/// 「先抹底再画」（rm_redraw_keys），39b 的机器牙咬的就是这一步不能省。
static app_redraw_t rm_mode_cycle(app_ctx_t* ctx) {
    s_mode = (uint8_t)((s_mode + 1u) % RM_MODE_COUNT);
    app_remote_tilt_set_mode(s_mode);
    ESP_LOGI(TAG, "mode -> %s (%u)", rm_mode_tag(s_mode), (unsigned)s_mode);
    s_step_flash_until = 0;
    rm_set_mode_hint();
    rm_redraw_keys(ctx->fb);
    s_area_keys = true;
    rm_paint_status(ctx->fb);
    return APP_REDRAW_AREA;
}

/// 模式键长按：步长大→中→小→大。只改状态区（键面不变），下一帧按键立刻生效。
/// 42ui2：切档瞬间把提示行临时换成回执行「步长→X」，RM_STEP_FLASH_MS 后复原——
/// 变化有即时确认，档位值平时不占屏。
static app_redraw_t rm_step_cycle(app_ctx_t* ctx) {
    s_step_idx = (uint8_t)((s_step_idx + 1u) % 3u);
    ESP_LOGI(TAG, "step -> %s (idx=%u mode=%u)", rm_step_cn(), (unsigned)s_step_idx,
             (unsigned)s_mode);
    snprintf(s_hint_buf, sizeof(s_hint_buf), "步长→%s", rm_step_cn());
    s_step_flash_until = ctx->now_ms + RM_STEP_FLASH_MS;
    rm_paint_status(ctx->fb);
    return APP_REDRAW_AREA;
}

static void rm_hold_cancel(void) {
    s_hold = RM_HOLD_NONE;
    s_hold_fired = false;
}

static void rm_hold_begin(rm_hold_t which, app_ctx_t* ctx) {
    s_hold = which;
    s_hold_since_ms = ctx->now_ms;
    s_hold_last_ms = ctx->now_ms;
    s_hold_fired = false;
}

/**
 * 长按结算（on_tick 每拍调用）。41 批只剩模式键一种长按：按下 600 ms 先结长按
 * （步长循环），若这拍已抬手且还没结过长按，补短按（切态）。
 * 为什么不用定时器：页面没有 release 回调，触摸快照 + 主循环节拍是唯一不新增
 * 时间源的可靠参照（与 35 批「不新开时间源」纪律一致）。
 */
static app_redraw_t rm_hold_poll(app_ctx_t* ctx) {
    if (s_hold == RM_HOLD_NONE) return APP_REDRAW_NONE;
    const bool down = ctx->touch != NULL && ctx->touch->touched;
    const int64_t held = ctx->now_ms - s_hold_since_ms;

    if (!s_hold_fired && held >= RM_LONG_MS) {
        s_hold_fired = true;
        s_hold_last_ms = ctx->now_ms;
        return rm_step_cycle(ctx);
    }
    if (!down) {
        app_redraw_t r = APP_REDRAW_NONE;
        if (!s_hold_fired) r = rm_mode_cycle(ctx);
        rm_hold_cancel();
        return r;
    }
    return APP_REDRAW_NONE;
}

static app_redraw_t rm_on_touch(app_ctx_t* ctx, const cst836u_touch_t* touch) {
    // 新的按下沿：上一条未结算的长按作废（手指已抬，或换了手指）。
    rm_hold_cancel();
    if (ui_rect_hit(rm_toggle_hit(rm_tilt_rect()), touch->x, touch->y)) {
        rm_tilt_set(!s_tilt_on, ctx);
        rm_paint_status(ctx->fb);
        return APP_REDRAW_AREA;
    }
    if (ui_rect_hit(rm_toggle_hit(rm_mode_rect()), touch->x, touch->y)) {
        // 短按切态 / 长按循环步长走同一套「按下—结算」语法，不新增键。
        rm_hold_begin(RM_HOLD_MODE, ctx);
        return APP_REDRAW_NONE;
    }
    for (int i = 0; i < RM_ROWS * RM_COLS; ++i) {
        if (!ui_rect_hit(rm_hit_rect(i), touch->x, touch->y)) continue;
        // 41 批：九键都按下即发。鼠标态 VOL± 就是光标左右移（param 带模式），
        // 视频态就是音量（param=0）；不再有「长按切媒体音量」第二义。
        return rm_send_key(ctx, i);
    }
    return APP_REDRAW_NONE;
}

static void rm_on_enter(app_ctx_t* ctx) {
    s_idle_ms = 0;
    s_last_arm_ms = ctx->now_ms;
    s_armed_by_page = false;
    s_arm_failed = false;
    s_link = rm_link_now();
    // 开关不持久化：每次进页都从「关」开始，避免上次忘了关而整页会话都在采样。
    s_tilt_on = false;
    app_remote_tilt_stop();
    s_mode = app_remote_tilt_mode();
    // 步长是「这一次瞄多细」，不是习惯：进页回默认档（大）。
    s_step_idx = 0;
    s_step_flash_until = 0;
    rm_hold_cancel();
    s_area_keys = false;
    s_tilt_pending = false;
    if (s_link == RM_LINK_WAIT) (void)rm_arm();
    if (s_link == RM_LINK_BLE_OFF) {
        ESP_LOGI(TAG, "enter without bluetooth: no advertising, taps will log not_ready");
    }
    // 进页那行提示按当前模式给：鼠标态要说清方向键/翻页/轻点的分工。
    rm_set_mode_hint();
}

static void rm_on_exit(app_ctx_t* ctx) {
    (void)ctx;
    rm_hold_cancel();
    s_step_flash_until = 0;
    // 退页先收摊传感器：这一步与链路收摊彼此独立，谁先谁后都不影响对方。
    rm_tilt_force_off("page exit");
    if (!s_armed_by_page) return;
    s_armed_by_page = false;
    const push_state_t st = push_sink_state();
    if (st == PUSH_STATE_RECEIVING || st == PUSH_STATE_PROCESSING) {
        // 传输中不掐：壁纸/文件要落完，窗口由 push_sink 自己到期。留一行如实记账。
        ESP_LOGI(TAG, "exit during transfer (state=%d): arm kept until window expiry", (int)st);
        return;
    }
    push_sink_cancel_why("remote page exit");
    ESP_LOGI(TAG, "exit: arm opened by this page, cancelled");
}

static app_redraw_t rm_on_tick(app_ctx_t* ctx) {
    // 长按结算优先：链路变化与倾斜回执都可以晚一拍，长按的 600 ms 窗口不能。
    const app_redraw_t hold = rm_hold_poll(ctx);
    if (hold != APP_REDRAW_NONE) return hold;

    // 42ui2：切档回执行到期，把提示行换回 U7 常驻文案（只动状态区，不推键面）。
    if (s_step_flash_until != 0 && ctx->now_ms >= s_step_flash_until) {
        s_step_flash_until = 0;
        rm_set_mode_hint();
        rm_paint_status(ctx->fb);
        return APP_REDRAW_AREA;
    }

    const rm_link_t now = rm_link_now();
    if (now != s_link) {
        ESP_LOGI(TAG, "link %d -> %d", (int)s_link, (int)now);
        s_link = now;
        if (now == RM_LINK_UP || now == RM_LINK_XFER) {
            s_idle_ms = 0;
        } else {
            // 断连：体感强制关（35 批已真机验证 link 1→0 事件存在）。
            rm_tilt_force_off("link down");
        }
        return APP_REDRAW_PAGE;
    }

    // 倾斜回执：任务只置标记，文案与刷屏在这里做，界面因此只有主循环一个写者。
    if (s_tilt_pending) {
        s_tilt_pending = false;
        const uint8_t ev = s_tilt_pending_ev;
        const char* side = ev == REMOTE_EV_TILT_L ? "左倾" : "右倾";
        s_step_flash_until = 0;
        if (s_tilt_pending_ok) {
            snprintf(s_hint_buf, sizeof(s_hint_buf), "体感 %s → 已发送 (event=%u, %s)",
                     side, (unsigned)ev, rm_mode_cn(s_mode));
            // ang= 是 37 批续二的现场判据：竖屏直立应≈0，左右各 25° 应异号。
            ESP_LOGI(TAG, "tilt event=%u sent=1 mode=%u ang=%+.0f", (unsigned)ev,
                     (unsigned)s_mode, (double)s_tilt_pending_deg);
        } else {
            snprintf(s_hint_buf, sizeof(s_hint_buf), "体感 %s → 未发送：not_ready (event=%u)",
                     side, (unsigned)ev);
            ESP_LOGI(TAG, "tilt event=%u sent=0 not_ready mode=%u ang=%+.0f", (unsigned)ev,
                     (unsigned)s_mode, (double)s_tilt_pending_deg);
        }
        rm_paint_status(ctx->fb);
        return APP_REDRAW_AREA;
    }

    if (s_link == RM_LINK_UP || s_link == RM_LINK_XFER) {
        s_idle_ms = 0;
        return APP_REDRAW_NONE;
    }
    // 窗口到期或被组件收摊后补一次（10 s 节流），避免长期停在「没有广播」。
    if (s_link == RM_LINK_WAIT && !push_sink_armed() && !push_sink_pending() &&
        ctx->now_ms - s_last_arm_ms >= RM_REARM_MS) {
        s_last_arm_ms = ctx->now_ms;
        (void)rm_arm();
    }
    if (s_idle_ms == 0) {
        s_idle_ms = ctx->now_ms;
        return APP_REDRAW_NONE;
    }
    if (ctx->now_ms - s_idle_ms < RM_IDLE_MS) return APP_REDRAW_NONE;
    s_idle_ms = 0;
    ESP_LOGI(TAG, "idle %d ms without subscribed link, back to home", RM_IDLE_MS);
    rm_tilt_force_off("idle back to home");
    ctx->request_app = &app_dashboard;
    return APP_REDRAW_FULL;
}

/// 状态区局部刷新区域（APP_REDRAW_AREA 只推这一块）。
/// 二态换字时键面必须整块重推（先抹底再画）：从第一行键顶到页底
/// （状态区在页底，天然覆盖）。其余局部刷新仍只推状态区，省墨水。
static EpdRect rm_area_hint(app_ctx_t* ctx) {
    (void)ctx;
    if (s_area_keys) {
        s_area_keys = false;
        const int top = rm_key_rect(0).y - 4;
        return (EpdRect){0, top, ui_w(), ui_h() - top};
    }
    return (EpdRect){0, rm_status_top(), ui_w(), RM_STATUS_H};
}

const app_desc_t app_remote = {
    .title = "遥控 Remote",
    .detail = "纯按键 + 体感遥控 Key & tilt remote",
    .enter_full = true,
    .render = render,
    .area_hint = rm_area_hint,
    .on_enter = rm_on_enter,
    .on_exit = rm_on_exit,
    .on_tick = rm_on_tick,
    .on_touch = rm_on_touch,
};
