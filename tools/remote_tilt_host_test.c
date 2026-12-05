/* SPDX-License-Identifier: Apache-2.0
 * 中文：37 批 —— 倾斜判定状态机宿主用例（组 35b / 35c 的算法半）。
 *
 * 只编 rm_tilt_logic.h（纯逻辑，零 ESP-IDF）。时间由用例给，所以「保持 200 ms」
 * 「冷却 1.5 s」「回中 15° 才重新武装」这些**只能靠时间轴证明**的规则，在这里是
 * 逐拍可复现的，不靠真机手感。
 *
 * 35b：越阈值且同侧保持 ≥200 ms → 恰一帧 event=10/11
 * 35c：冷却期内不重复；仍歪着不重复；回中后重新武装
 * 35i：轴系映射——竖屏直立 0°、左右各 25° 异号（37 批续二修正；旧轴对即红）
 * 另附：轻晃（交替 ±40°）不触发、长时间歪住只发一帧。
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "rm_tilt_logic.h"

static int s_checks;
static int s_red;

static void check(bool cond, const char* msg) {
    s_checks++;
    if (!cond) {
        s_red++;
        printf("[FAIL] %s\n", msg);
    } else {
        printf("[PASS] %s\n", msg);
    }
}

/* 用角度造三轴——**竖屏姿态**：重力在屏幕平面内，从长轴 x 转向短轴 y。
 * 37 批续二之前这里造的是「重力在 x-z 平面」，那正是横屏姿态（旧 0° 所在）；
 * 轴系修正后若还用它，等于继续拿横屏的向量喂竖屏的公式，用例会全体失真。 */
static void feed_deg(rm_tilt_t* s, float deg, uint32_t now_ms, uint8_t* ev_out) {
    const float rad = deg * 3.14159265f / 180.0f;
    *ev_out = rm_tilt_step(s, cosf(rad) * 1000.0f, sinf(rad) * 1000.0f, 0.0f, now_ms);
}

int main(void) {
    /* ---- 35b：左倾 30°，保持 200 ms 才发，且只发一帧 ---- */
    {
        rm_tilt_t s;
        rm_tilt_init(&s, RM_TILT_DEG_DEFAULT);
        uint32_t hits = 0;
        uint8_t last = 0;
        uint32_t t = 0;
        for (int i = 0; i <= 5; ++i, t += 40) { // 0..200 ms
            uint8_t ev = 0;
            feed_deg(&s, -30.0f, t, &ev);
            if (ev) { hits++; last = ev; }
        }
        check(hits == 1 && last == REMOTE_EV_TILT_L,
              "35b：左倾 30° 保持 200 ms → 恰一帧 event=10");
    }
    {
        rm_tilt_t s;
        rm_tilt_init(&s, RM_TILT_DEG_DEFAULT);
        uint32_t hits = 0;
        for (uint32_t t = 0; t <= 160; t += 40) { // 只到 160 ms
            uint8_t ev = 0;
            feed_deg(&s, 30.0f, t, &ev);
            if (ev) hits++;
        }
        check(hits == 0, "35b：右倾 30° 只保持 160 ms → 不触发");
    }
    {
        rm_tilt_t s;
        rm_tilt_init(&s, RM_TILT_DEG_DEFAULT);
        uint32_t hits = 0;
        for (uint32_t t = 0; t <= 600; t += 40) { // 越阈值但只 20°
            uint8_t ev = 0;
            feed_deg(&s, 20.0f, t, &ev);
            if (ev) hits++;
        }
        check(hits == 0, "35b：20° < 阈值 25° → 不触发");
    }

    /* ---- 35c：冷却 1.5 s + 回中 15° 才重新武装 ---- */
    {
        rm_tilt_t s;
        rm_tilt_init(&s, RM_TILT_DEG_DEFAULT);
        uint8_t ev = 0;
        for (uint32_t t = 0; t <= 200; t += 40) { // 触发第一帧
            feed_deg(&s, -30.0f, t, &ev);
        }
        check(ev == REMOTE_EV_TILT_L, "35c：首次触发成立（左倾）");

        // 继续歪着：1.4 s 内任何时刻都不许再发
        uint32_t hits = 0;
        for (uint32_t t = 240; t <= 1400; t += 40) {
            feed_deg(&s, -30.0f, t, &ev);
            if (ev) hits++;
        }
        check(hits == 0, "35c：冷却 1.5 s 内仍歪着 → 不重复触发");

        // 1.5 s 之后仍歪着：还不许发（必须回中）
        for (uint32_t t = 1440; t <= 2000; t += 40) {
            feed_deg(&s, -30.0f, t, &ev);
            if (ev) hits++;
        }
        check(hits == 0, "35c：冷却到期但未回中（<15°）→ 仍不触发（歪住不连发）");

        // 回中：EMA 需要约 3 拍才真的落到 15° 以下（30°→19.5→12.7），
        // 这三拍本身就是「人手真的回来了」的代价，不是判定缺陷——一并断言。
        uint32_t mid_hits = 0;
        for (uint32_t t = 2040; t <= 2120; t += 40) {
            feed_deg(&s, 0.0f, t, &ev);
            if (ev) mid_hits++;
        }
        check(mid_hits == 0, "35c：回中过程本身不产生事件");
        // 再歪回去，保持 200 ms → 重新武装后应再发一帧
        uint32_t again = 0;
        uint8_t lastfire = 0;
        for (uint32_t t = 2160; t <= 2600; t += 40) {
            feed_deg(&s, -30.0f, t, &ev);
            if (ev) { again++; lastfire = ev; }
        }
        check(again == 1 && lastfire == REMOTE_EV_TILT_L, "35c：回中后重新武装 → 再发一帧");
    }

    /* ---- 轻晃：交替 ±40°，1 s 内不触发 ---- */
    {
        rm_tilt_t s;
        rm_tilt_init(&s, RM_TILT_DEG_DEFAULT);
        uint32_t hits = 0;
        uint8_t ev = 0;
        for (uint32_t t = 0; t <= 1000; t += 40) {
            feed_deg(&s, (t / 40) % 2 ? 40.0f : -40.0f, t, &ev);
            if (ev) hits++;
        }
        check(hits == 0, "35c：交替 ±40° 轻晃 1 s → 不触发（EMA + 同侧保持）");
    }

    /* ---- 长歪 5 s：只发一帧（回中前不重复） ---- */
    {
        rm_tilt_t s;
        rm_tilt_init(&s, RM_TILT_DEG_DEFAULT);
        uint32_t hits = 0;
        uint8_t ev = 0;
        for (uint32_t t = 0; t <= 5000; t += 40) {
            feed_deg(&s, 35.0f, t, &ev);
            if (ev) hits++;
        }
        check(hits == 1, "35c：连续右倾 5 s → 只发一帧（1.5 s 冷却 + 回中门槛）");
    }

    /* ---- 档位可调：30° 档下 26° 不触发 ---- */
    {
        rm_tilt_t s;
        rm_tilt_init(&s, RM_TILT_DEG_MAX);
        uint32_t hits = 0;
        uint8_t ev = 0;
        for (uint32_t t = 0; t <= 600; t += 40) {
            feed_deg(&s, 26.0f, t, &ev);
            if (ev) hits++;
        }
        check(hits == 0, "35b：30° 档下 26° 不触发（阈值来自档位常量）");
    }

    /* ---- 35i：轴系映射（本批成败判据：竖屏文字方向 = 0°） ---- */
    {
        const float g = 1000.0f;
        const float rad25 = 25.0f * 3.14159265f / 180.0f;

        // 竖屏直立：重力整个压在长轴 x 上。+x 朝上还是朝下代码里不可知，
        // 两种接法都必须是 0°（分母取 |ax|，这正是它稳的地方）。
        const float up_p = rm_tilt_roll_deg(g, 0.0f, 0.0f);
        const float up_n = rm_tilt_roll_deg(-g, 0.0f, 0.0f);
        check(fabsf(up_p) < 0.5f && fabsf(up_n) < 0.5f,
              "35i：竖屏直立（±x 两种接法）→ 0°，不再钉在 ±90° 端点");

        // 左右各 25°：异号、幅值 25°。
        const float tilt_l = rm_tilt_roll_deg(cosf(rad25) * g, -sinf(rad25) * g, 0.0f);
        const float tilt_r = rm_tilt_roll_deg(cosf(rad25) * g, sinf(rad25) * g, 0.0f);
        check(fabsf(tilt_l + 25.0f) < 0.5f && fabsf(tilt_r - 25.0f) < 0.5f,
              "35i：竖屏左右各 25° → ∓25°（异号、幅值对齐；旧式两向同号）");

        // 平放桌面（实测 119/5/1005）：不该被当成歪着。
        const float flat = rm_tilt_roll_deg(119.0f, 5.0f, 1005.0f);
        check(fabsf(flat) < 2.0f, "35i：平放桌面（119,5,1005）→ 近 0°，不误触发");

        // 竖屏但向后仰 40°（重力进 z）：俯仰不该被读成左右歪。
        const float rad40 = 40.0f * 3.14159265f / 180.0f;
        const float pitch = rm_tilt_roll_deg(cosf(rad40) * g, 0.0f, sinf(rad40) * g);
        check(fabsf(pitch) < 0.5f, "35i：竖屏后仰 40°（俯仰）→ 仍 0°，只认左右歪");

        // 横屏（旧 0° 所在）：现在是端点 ±90°，证明参考轴确实挪了 90°。
        const float land = rm_tilt_roll_deg(0.0f, g, 0.0f);
        check(fabsf(fabsf(land) - 90.0f) < 0.5f,
              "35i：横屏（重力沿短轴）→ ±90°，旧零点已让位给竖屏");
    }

    printf("remote_tilt_host_test: %d checks, %d red\n", s_checks, s_red);
    return s_red == 0 ? 0 : 1;
}
