#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# 中文：双指识别器（v2：抬手定轴）的变异验证：逐个植入变异，确认宿主测试/静态门禁
# 擒得住（exit 1 = 擒住）。任何存活变异都说明断言有洞。
# M12 的靶子在 app_loop.c，用 wiring 的 P10 静态门禁来擒。
# English: Mutation check for the two-finger recognizer (v2: verdict on lift).
# M12 targets app_loop.c and is caught by the wiring P10 static gate.
#
# 靶点漂移保护：每次替换都 assert 目标串存在；找不到直接判失败（TARGET MISSING），
# 绝不静默跳过——否则重构后会出现「变异根本没植入、测试照过 → 假 SURVIVED」。
# 这一条是 v2 重构时踩出来的（M1/M2/M8/M9/M10 的旧靶点在重构后全部消失）。
# Target-drift guard: every replacement asserts its anchor exists; a miss fails the
# sweep instead of silently skipping (which would fake a survivor after a refactor).
# Learned the hard way in v2: five old anchors vanished in the rewrite.
set -uo pipefail
cd "$(dirname "$0")/.."

TARGET=main/ui/ui_dualgesture.c
# 26.9.6：有效性判据住在头文件（唯一真相源），M19/M20 的靶子在里面。
# 26.9.6: the validity predicate lives in the header (single source of truth), which is
# where M19/M20 aim.
HEADER_TARGET=main/ui/ui_dualgesture.h
LOOP_TARGET=main/app/app_loop.c
BACKUP=$(mktemp)
HEADER_BACKUP=$(mktemp)
LOOP_BACKUP=$(mktemp)
cp "$TARGET" "$BACKUP"
cp "$HEADER_TARGET" "$HEADER_BACKUP"
cp "$LOOP_TARGET" "$LOOP_BACKUP"
trap 'cp "$BACKUP" "$TARGET"; cp "$HEADER_BACKUP" "$HEADER_TARGET"; cp "$LOOP_BACKUP" "$LOOP_TARGET"; rm -f "$BACKUP" "$HEADER_BACKUP" "$LOOP_BACKUP"' EXIT

FAILED=0

build_run() {
    cc -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
       -Itools/ui_dualgesture_stubs -Imain/ui \
       -o build/book-tests/ui_dualgesture_mut \
       tools/ui_dualgesture_host_test.c "$TARGET" 2>/dev/null || return 1
    ./build/book-tests/ui_dualgesture_mut >/dev/null 2>&1
}

# 植入：找不到靶点 = 失败（不静默跳过）。
# Plant: a missing anchor is a failure (never skip silently).
mutate() {
    local name="$1" file="$2" old="$3" new="$4"
    if ! OLD="$old" NEW="$new" FILE="$file" python3 - <<'EOF'
import os, pathlib
p = pathlib.Path(os.environ['FILE'])
s = p.read_text()
old, new = os.environ['OLD'], os.environ['NEW']
if old not in s:
    raise SystemExit(3)
p.write_text(s.replace(old, new, 1))
EOF
    then
        echo "TARGET MISSING: $name"
        FAILED=1
        return
    fi
}

run_mutation() {
    local name="$1"
    if build_run; then
        echo "MUTATION SURVIVED: $name"
        FAILED=1
    else
        echo "caught: $name"
    fi
    cp "$BACKUP" "$TARGET"
}

restore_loop() { cp "$LOOP_BACKUP" "$LOOP_TARGET"; }

# ---- M1：横滑被静默改写（横滑必须仍是切屏）----
mutate "M1" "$TARGET" \
  'out->type = UI_DUAL_EVT_ORIENT;' \
  'out->type = UI_DUAL_EVT_FONT_STEP; out->steps = 1; /* MUTATION M1 */'
run_mutation "M1 horizontal swipe silently re-mapped (must stay ORIENT)"

# ---- M2：竖滑对偶反转（下滑减档）----
mutate "M2" "$TARGET" \
  'dual->peak_steps = clamp_steps(dy / UI_G_SWIPE_STEP_PX);' \
  'dual->peak_steps = clamp_steps(-dy / UI_G_SWIPE_STEP_PX); /* MUTATION M2 */'
run_mutation "M2 vertical pair inverted (down must grow, not shrink)"

# ---- M3：钳位失效 ----
mutate "M3" "$TARGET" \
  'if (n > UI_G_DUAL_SWIPE_MAX_DZ) return UI_G_DUAL_SWIPE_MAX_DZ;' \
  'if (n > UI_G_DUAL_SWIPE_MAX_DZ * 100) return UI_G_DUAL_SWIPE_MAX_DZ; /* MUTATION M3 */'
run_mutation "M3 step clamp disabled"

# ---- M4：静默撤销缺失 ----
mutate "M4" "$TARGET" \
  'out->type = UI_DUAL_EVT_RETRACT;' \
  'out->type = UI_DUAL_EVT_NONE; /* MUTATION M4 */'
run_mutation "M4 silent retract missing"

# ---- M5：单指恢复抑制缺失 ----
mutate "M5" "$TARGET" \
  'dual->suppress = true;' \
  'dual->suppress = false; /* MUTATION M5 */'
run_mutation "M5 single-finger swallow missing"

# ---- M6：刷新期丢弃缺失 ----
mutate "M6" "$TARGET" \
  'now - dual->last_ms > (int64_t)UI_G_COOLDOWN_MS) {' \
  'now - dual->last_ms > (int64_t)UI_G_COOLDOWN_MS * 1000) { /* MUTATION M6 */'
run_mutation "M6 refresh-gap discard missing"

# ---- M7：融合窗消歧失效（窗内抬手也进 TRACK）----
mutate "M7" "$TARGET" \
  '                dual->state = UI_DUAL_ABORT;
                dual->last_ms = now;
                return false;
            }
            if (now - dual->t0_ms >=' \
  '                dual->state = UI_DUAL_TRACK; /* MUTATION M7 */
                dual->last_ms = now;
            }
            if (now - dual->t0_ms >='
run_mutation "M7 fusion-window disambiguation gone"

# ---- M8：迟滞退回 ≈1.0（本次真机串扰的事故形态）----
mutate "M8" "$TARGET" \
  '} else if ((long)ay * UI_G_DUAL_AXIS_RATIO_DEN >=
                           (long)ax * UI_G_DUAL_AXIS_RATIO_NUM) {' \
  '} else if ((long)ay * 100 >= (long)ax * 101) { /* MUTATION M8 */'
run_mutation "M8 axis hysteresis back to ~1.0 (the cross-talk accident)"

# ---- M9：总位移死区被放大到 48（应 40，方向与本次修正相反）----
mutate "M9" "$TARGET" \
  'if (dist2 < (long)UI_G_DUAL_SWIPE_TRIGGER_PX * UI_G_DUAL_SWIPE_TRIGGER_PX) {' \
  'if (dist2 < (long)48 * 48) { /* MUTATION M9 */'
run_mutation "M9 total-travel dead zone widened to 48 (should be 40)"

# ---- M10：互斥失效（横轴也累积字号档位）----
mutate "M10" "$TARGET" \
  '                    dual->axis = 1;
                    dual->state = UI_DUAL_FIRE;' \
  '                    dual->axis = 1;
                    dual->peak_steps = clamp_steps(dy / UI_G_SWIPE_STEP_PX); /* MUTATION M10 */
                    dual->state = UI_DUAL_FIRE;'
run_mutation "M10 axis exclusion lost (horizontal also steps the font)"

# ---- M11：中途定轴回归（v2 之前的形态 = 本次串扰根因）----
mutate "M11" "$TARGET" \
  '            // While sliding: heartbeat only - no verdict, no event.
            dual->last_ms = now;
            return false;' \
  '            { /* MUTATION M11: verdict while sliding */
                const int mdx = dual->x_last - dual->x0;
                const int mdy = dual->y_last - dual->y0;
                const long m2 = (long)mdx * mdx + (long)mdy * mdy;
                if (m2 >= (long)UI_G_DUAL_SWIPE_TRIGGER_PX * UI_G_DUAL_SWIPE_TRIGGER_PX) {
                    const int a1 = abs_i(mdx), a2 = abs_i(mdy);
                    if ((long)a1 * UI_G_DUAL_AXIS_RATIO_DEN >= (long)a2 * UI_G_DUAL_AXIS_RATIO_NUM) {
                        dual->axis = 1; dual->state = UI_DUAL_FIRE;
                        out->type = UI_DUAL_EVT_ORIENT; out->dx = mdx; out->dy = mdy;
                        out->judged = true; dual->fire_ms = now; dual->last_ms = now;
                        return true;
                    }
                }
            }
            dual->last_ms = now;
            return false;'
run_mutation "M11 mid-gesture axis lock (the v2 root cause)"

# ---- M12：吞事件守卫缺失（app_loop 静态门禁 P10 的靶子）----
mutate "M12" "$LOOP_TARGET" \
  ' && touch.count == 1 && !ui_dual_engaged(&dual)) {' \
  ' ) { /* MUTATION M12 */'
if python3 tools/ai_detail_wiring_host_test.py >/dev/null 2>&1; then
    echo "MUTATION SURVIVED: M12 single-finger swallow guard missing"
    FAILED=1
else
    echo "caught: M12 single-finger swallow guard missing"
fi
restore_loop

# ---- M13：C-guard 横侧退化成 C-full（1.0–1.15 也开火 → 45° 误开横屏）----
mutate "M13" "$TARGET" \
  '} else if ((long)ax * UI_G_DUAL_FALLBACK_RATIO_DEN >=
                           (long)ay * UI_G_DUAL_FALLBACK_RATIO_NUM) {' \
  '} else if ((long)ax * 1 >= (long)ay * 1) { /* MUTATION M13 */'
run_mutation "M13 C-guard horizontal degraded to C-full (45-degree misfires)"

# ---- M14：C-guard 纵侧退化成 C-full（对称另一侧，必须独立钉，不能只钉一边）----
mutate "M14" "$TARGET" \
  '} else if ((long)ay * UI_G_DUAL_FALLBACK_RATIO_DEN >=
                           (long)ax * UI_G_DUAL_FALLBACK_RATIO_NUM) {' \
  '} else if ((long)ay * 1 >= (long)ax * 1) { /* MUTATION M14 */'
run_mutation "M14 C-guard vertical degraded to C-full (mirror side)"

# ---- M15：落定间距恒 0（M5-0 打点失效，框选/手势分界无数据）----
# 靶点是 two_point_gap 的返回值：乘 0 让函数仍被调用、dx/dy 仍被使用（避免
# -Werror 的 unused 把变异变成「编译失败」而不是「断言红」），结果恒 0。
# The anchor is two_point_gap's return: multiply by 0 so the function is still
# called and dx/dy still used (keeps -Werror from turning this into a build failure
# rather than a real assertion red), yielding 0.
mutate "M15" "$TARGET" \
  'return isqrt_i(dx * dx + dy * dy);' \
  'return isqrt_i(dx * dx + dy * dy) * 0; /* MUTATION M15 */'
run_mutation "M15 gap0 never recorded"

# ---- M16：速度门失效（按住抖动重新被判成滑动 → 误翻屏复现）----
# 靶点：速度判据整体 & 0（恒假），变量仍被引用（避免 -Werror 的 unused 把变异变成
# 「编译失败」而非「断言红」——M15 同法）。按住样本 26200 必须因此变红。
# The anchor ANDs the whole predicate with 0 (always false) while keeping the variables
# referenced, so this stays a real assertion red instead of a build failure (M15's trick).
mutate "M16" "$TARGET" \
  '                           (long)dist_px * UI_G_DUAL_MIN_SPEED_DEN < (long)UI_G_DUAL_MIN_SPEED_NUM * hold_ms) {' \
  '                           ((long)dist_px * UI_G_DUAL_MIN_SPEED_DEN < (long)UI_G_DUAL_MIN_SPEED_NUM * hold_ms) & 0) { /* MUTATION M16 */'
run_mutation "M16 speed gate disabled (hold jitter judged as a swipe)"

# ---- M17：two 退回只看 count（26.9.4 归零事故的形态）----
# 「判据双定义」复活：count 是芯片上报字段，抬手那一拍坐标已清零、两点已 inactive，
# 只有 count 仍是 2。退回只看 count 后这一拍不再算抬手 → 判定被推迟到（也许永远
# 不会到来的）count==0 帧。归零那两条用例会当场变红。
# Rolling `two` back to count alone revives the duplicate predicate: count is a
# chip-reported field, so on the lift tick the coordinates are already zeroed and both
# contacts inactive while count stays 2. This tick stops counting as a lift and the
# verdict is deferred to a count==0 frame that may never arrive.
mutate "M17" "$TARGET" \
  '    const bool two = ui_dual_two_valid(t);' \
  '    const bool two = t->count >= 2; /* MUTATION M17 */'
run_mutation "M17 two drops its active check (zero frame read as two fingers)"

# ---- M18：x_last 无条件写回（无视 midpoint 的返回值）----
# 第二层保护被拆：midpoint() 已经明说「算不出中点」，却照写 (0,0)，
# 于是 26.9.4 的伪位移（净位移 = −落点坐标、轴比 = |x0|/|y0|）原样回来。
# 判据层（M17/M19/M20）收紧之后，这一层是纵深——两层必须各有自己的牙。
# The second guard is torn out: midpoint() says it could not compute one and (0,0) is
# written anyway, bringing back the 26.9.4 fake travel (net travel = minus the landing
# point, ratio = |x0|/|y0|). With the predicate layer tightened (M17/M19/M20) this is
# depth of defence - each layer needs its own tooth.
mutate "M18" "$TARGET" \
'    int mx = 0, my = 0;
    if (midpoint(t, &mx, &my)) {
        dual->x_last = mx;
        dual->y_last = my;
    }' \
'    int mx = 0, my = 0; /* MUTATION M18: write x_last whatever midpoint() says */
    midpoint(t, &mx, &my);
    dual->x_last = mx;
    dual->y_last = my;'
run_mutation "M18 x_last written even with no valid midpoint"

# ---- M19：有效性判据去掉坐标子句（退回只信 active = 26.9.5 的形态）----
# round-3 实测：`pt->active = event != 1`，抬手过渡帧报的仍是 contact，坐标已清零而
# active 仍为真 → 26.9.5 的判据照样放行 → 归零伪位移 32.7% 原样保留。去掉
# `(x|y)!=0` 就等于把这一版退回去；宿主用例①②⑤（真机形态 + 单点归零）必红。
# Round 3 measured `pt->active = event != 1`: the lift transition frame still reports a
# contact, coordinates cleared but active true, so the 26.9.5 predicate lets it through
# and the 32.7% zero drift survives. Dropping `(x|y)!=0` reverts this version; host cases
# 1/2/5 (hardware shape + single-point zeroing) must go red.
mutate "M19" "$HEADER_TARGET" \
  'return p != NULL && p->active && (p->x != 0 || p->y != 0);' \
  'return p != NULL && p->active; /* MUTATION M19 */'
run_mutation "M19 validity predicate drops the coordinate clause (back to active-only)"
cp "$HEADER_BACKUP" "$HEADER_TARGET"

# ---- M20：逐点判据退化成成对 OR（26.9.5 的公式形态，审计裁定①点名的漏网）----
# `(p0.x|p0.y|p1.x|p1.y)!=0` 只要有一点带坐标就整体判有效：p0=(0,0)、p1 有效照样
# 算「两指有效」，中点被写成 p1/2、凭空生出半个间距的假位移。宿主用例⑤专钉这一条
# （手没动却算出 dx=150 dy=120、轴比 1.25 → 误翻屏）。
# The pairwise-OR form passes as soon as ANY point carries a coordinate: p0=(0,0) with a
# valid p1 still counts as "two contacts", the midpoint becomes p1/2 and half a gap of
# fake travel appears. Host case 5 pins exactly that (a still hand computing dx=150
# dy=120, ratio 1.25 -> a spurious flip).
mutate "M20" "$HEADER_TARGET" \
  '           ui_dual_point_valid(&t->points[0]) && ui_dual_point_valid(&t->points[1]);' \
  '           (t->points[0].x | t->points[0].y | t->points[1].x | t->points[1].y) != 0; /* MUTATION M20 */'
run_mutation "M20 per-point validity degraded to the pairwise OR (half-gap fake midpoint)"
cp "$HEADER_BACKUP" "$HEADER_TARGET"

# ---- M21：lift0 打回判定位（26.9.5 的形态，round-3 lift0 恒零的直接成因）----
# 判定位版本问的是「驱动这一拍还报 count>=2 吗」，而现象帧与判定帧常常不同拍——
# 现象帧 count=2 → 判定帧 count 已降为 0/1，于是帧级快照永远采不到，round-3 的
# 11 分钟日志里 lift0 一次都没亮。宿主用例③（active 滞后帧，count 仍是 2 但不是
# 病灶帧）当场变红。
# The verdict-site version asks "does the driver still report count>=2 this tick", but the
# symptom frame and the verdict tick are often different ticks - symptom has count==2,
# the verdict tick has already dropped to 0/1 - so a frame-level snapshot can never catch
# it and round 3's 11-minute log never lit lift0 once. Host case 3 (a lagging-active frame
# with count still 2 that is NOT a sick frame) goes red immediately.
mutate "M21" "$TARGET" \
  'out->lift0 = dual->saw_zero;' \
  'out->lift0 = t->count >= 2; /* MUTATION M21 */'
run_mutation "M21 lift0 marked at the verdict site again (round-3 permanently zero)"

# ---- S1：判据唯一性（结构牙，不是变异）----
# 「两指有效」的全部成分必须封装在 ui_dual_two_valid() 里：本文件一旦重新出现裸的
# .active 测试，说明有人在喊函数之外又手写了一份判据，双定义就回来了。道理很硬：
# 常量有两份只是算错数，判据有两份是行为分叉。（先剥注释再查，免得被解说文字误伤。）
# Every ingredient of "two valid contacts" must live inside ui_dual_two_valid(): a raw
# .active test reappearing here means somebody hand-wrote the predicate again, and the
# fork is back. Duplicate constants merely miscompute; duplicate predicates fork
# behaviour. Comments are stripped first so the prose cannot trip it.
if python3 - <<'EOF'
import re, pathlib, sys
s = pathlib.Path('main/ui/ui_dualgesture.c').read_text()
code = re.sub(r'/\*.*?\*/', '', s, flags=re.S)
code = '\n'.join(re.sub(r'//.*$', '', l) for l in code.split('\n'))
sys.exit(1 if re.search(r'\.active', code) else 0)
EOF
then
    echo "ok: the two-contact predicate lives only in ui_dual_two_valid()"
else
    echo "SURVIVOR: a raw .active test sits in ui_dualgesture.c (the predicate is split)"
    FAILED=1
fi

# ---- S2：判据必须**逐点**（审计裁定①的补强做成结构）----
# ui_dual_two_valid() 的体内必须对每个点各喊一次 ui_dual_point_valid()：只有两次调用
# 才是「两点各自有效」，一次（或零次）说明有人把判据写回了成对 OR / 只看 count。
# 原理做成结构，第二处定义才不可能存在——与 S1 同构，只是从「不许手写」升级到
# 「必须逐点」。
# The body of ui_dual_two_valid() must call ui_dual_point_valid() once per point: two
# calls mean "each point valid on its own"; one call (or none) means somebody rewrote it
# as a pairwise OR or a bare count test. Making the principle structural is what keeps a
# second definition impossible - same shape as S1, upgraded from "no hand-written copy"
# to "must be per-point".
if python3 - <<'EOF'
import re, pathlib, sys
s = pathlib.Path('main/ui/ui_dualgesture.h').read_text()
m = re.search(r'static inline bool ui_dual_two_valid\b.*?\n\}', s, re.S)
sys.exit(0 if m and m.group(0).count('ui_dual_point_valid(') == 2 else 1)
EOF
then
    echo "ok: ui_dual_two_valid() validates each point on its own (per-point, not pairwise)"
else
    echo "SURVIVOR: ui_dual_two_valid() is no longer per-point (pairwise OR / bare count)"
    FAILED=1
fi

echo "dualgesture mutations: $([[ $FAILED -eq 0 ]] && echo 'all killed' || echo 'SURVIVORS PRESENT')"
exit $FAILED
