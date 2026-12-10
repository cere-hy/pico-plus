#!/usr/bin/env python3
"""48-R3 · 翻页手势源码结构牙（只读校验）。

48-R3 把 48 批「短距+慢速+末端驻留」三件套推倒重来：驻留=系统重启元凶（永久删），
速度锁死（单 stroke / 500ms / 无驻留），只放距离一个变量，做成三档 A/B/C。

本脚本**作废** 48 批「双 stroke 入 Builder / dwell 零位移 / dwell startTime」三条正面判据
（把自己的 bug 写成正面判据，不再来第二次）。新判据只咬：
  - 单 stroke、无零长度 segment、无多 stroke dwell；
  - 时长 ∈ [400,600] ms；
  - 三档跨度均 ∈ [0.35h, 0.65h]、默认 B=0.5h；
  - 面板源码不含「节点扫描」字面量、无节点扫描按钮/回调（清除判据）。

变异模式：--mutate=re-add-dwell / out-of-band-span / revive-node-scan 使对应断言转红（先红取证）。
"""
import re, sys
from pathlib import Path

ROOT = Path('/workspace/read-pico-github')
SVC = ROOT / 'tools/android/apk/src/dev/readpico/push/RemoteGestureService.java'
GEO = ROOT / 'tools/android/apk/src/com/cere/readpico/wallpaper/RemoteSwipeGeometry.java'
PANEL = ROOT / 'tools/android/apk/src/dev/readpico/push/RemoteControlPanel.java'

fail = 0
def check(name, ok, detail=''):
    global fail
    if not ok: fail += 1
    print(('PASS' if ok else 'FAIL'), name, ('| ' + detail) if detail else '')

mut = ''
for a in sys.argv[1:]:
    if a.startswith('--mutate='): mut = a.split('=', 1)[1]

svc = SVC.read_text(encoding='utf-8')
geo = GEO.read_text(encoding='utf-8')
panel = PANEL.read_text(encoding='utf-8')

if mut == 're-add-dwell':
    # 变异：把 dwell 第二段 stroke 加回（模拟驻留复活）
    svc = svc.replace('.addStroke(move).build()',
                      '.addStroke(move).addStroke(move).build()')
if mut == 'out-of-band-span':
    # 变异：把 C 档拉到 0.9h（越界）
    geo = geo.replace('{ 0.4f, 0.5f, 0.6f }', '{ 0.4f, 0.5f, 0.9f }')
if mut == 'revive-node-scan':
    # 变异：把节点扫描按钮复活（面板重新出现字面量）
    panel = panel.replace('final Button span = new Button(ctx);',
                          'final Button scan = new Button(ctx); scan.setText("节点扫描（3 秒后抓当前界面）");')

m = re.search(r'private boolean swipe\(long param\) \{(.*?)\n    \}', svc, re.S)
body = m.group(1) if m else ''
check('swipe() 存在', bool(body))

# 1) 单 stroke：Builder 上只有一次 addStroke
n_addstroke = body.count('.addStroke(')
check('单段 stroke（Builder 只 addStroke 一次）', n_addstroke == 1, 'addStroke 出现 %d 次' % n_addstroke)
check('无多 stroke dwell 残留', 'dwell' not in body.lower() and 'hold' not in body.lower())
check('无零长度 segment（无 moveTo==lineTo 同点）',
      not re.search(r'p\.moveTo\(([^)]*)\);\s*p\.lineTo\(\1\)', body))

# 2) 时长：主 stroke 用 SWIPE_DURATION_MS 常量，且常量 ∈ [400,600]
check('主 stroke 用 SWIPE_DURATION_MS 常量',
      'StrokeDescription' in body and 'RemoteSwipeGeometry.SWIPE_DURATION_MS' in body)
md = re.search(r'SWIPE_DURATION_MS\s*=\s*(\d+)L', geo)
dur = int(md.group(1)) if md else -1
check('时长为 500ms 且 ∈ [400,600]', 400 <= dur <= 600, 'duration=%d' % dur)

# 3) 三档跨度：数组三档、均 ∈ [0.35h,0.65h]、默认 B=0.5h
ms = re.search(r'SWIPE_SPANS\s*=\s*\{([^}]*)\}', geo)
spans = [float(x.strip().rstrip('f')) for x in ms.group(1).split(',') if x.strip()] if ms else []
check('三档跨度数组存在且为 3 档', len(spans) == 3, 'spans=%s' % spans)
lo = re.search(r'SWIPE_SPAN_MIN_BOUND\s*=\s*([0-9.]+)f', geo)
hi = re.search(r'SWIPE_SPAN_MAX_BOUND\s*=\s*([0-9.]+)f', geo)
lo = float(lo.group(1)) if lo else 0.35
hi = float(hi.group(1)) if hi else 0.65
inband = bool(spans) and all(lo <= s <= hi for s in spans)
check('三档跨度均在 [%.2fh,%.2fh]' % (lo, hi), inband, 'spans=%s' % spans)
mdef = re.search(r'SWIPE_SPAN_DEFAULT\s*=\s*(\d+)', geo)
dflt = int(mdef.group(1)) if mdef else -1
check('默认档 B(下标1)=0.5h', dflt == 1 and len(spans) == 3 and abs(spans[1] - 0.5) < 1e-6,
      'default=%d spans[1]=%s' % (dflt, spans[1] if len(spans) == 3 else '?'))

# 4) 节点扫描清除：面板源码不含字面量、无扫描按钮/回调
check('面板不含「节点扫描」字面量', '节点扫描' not in panel)
check('面板无 scan 按钮/startNodeScan 回调',
      'startNodeScan' not in panel and 'scanView' not in panel)

# 5) 三路共用仍在：ev2/ev7/ev10/ev11 归 GESTURE/PAGE
rd = (ROOT / 'tools/android/apk/src/com/cere/readpico/wallpaper/RemoteDispatcher.java').read_text(encoding='utf-8')
check('ev2(PAUSE)→PAGE/GESTURE', re.search(r'case RemoteEventProto\.EV_PAUSE:.*?Action\.PAGE, Channel\.GESTURE', rd, re.S) is not None)
check('ev7(PAGE)视频态→PAGE/GESTURE', re.search(r'if \(event == RemoteEventProto\.EV_PAGE\).*?Action\.PAGE, Channel\.GESTURE', rd, re.S) is not None)
check('ev10/11(体感)→PAGE/GESTURE（两态各一）', rd.count('Action.PAGE, Channel.GESTURE') >= 3)

print('48R3-STRUCT %s（%d FAIL）%s' % ('FAIL' if fail else 'PASS', fail,
      (' [mutate=' + mut + ']') if mut else ''))
sys.exit(1 if fail else 0)
