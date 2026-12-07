#!/usr/bin/env python3
"""48 批 · 翻页跨度源码结构牙：三路共用 swipe() 的「短距+慢速+末端驻留」结构只读校验。
变异模式 --mutate=drop-dwell / widen-span 使对应断言转红（先红取证）。
"""
import re, sys
from pathlib import Path

ROOT = Path('/workspace/read-pico-github')
SVC = ROOT / 'tools/android/apk/src/dev/readpico/push/RemoteGestureService.java'
GEO = ROOT / 'tools/android/apk/src/com/cere/readpico/wallpaper/RemoteSwipeGeometry.java'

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
if mut == 'drop-dwell':
    # 变异：删掉 dwell stroke（把 .addStroke(dwell) 去掉）
    svc = svc.replace('.addStroke(move).addStroke(dwell).build()', '.addStroke(move).build()')
if mut == 'widen-span':
    # 变异：把跨度拉回旧 0.5h
    geo = geo.replace('SWIPE_SPAN_RATIO = 0.12f', 'SWIPE_SPAN_RATIO = 0.50f')

# 1) swipe() 内两段 stroke：move + dwell 都 addStroke
m = re.search(r'private boolean swipe\(long param\) \{(.*?)\n    \}', svc, re.S)
body = m.group(1) if m else ''
check('swipe() 存在', bool(body))
check('两段 stroke 均入 Builder', '.addStroke(move)' in body and '.addStroke(dwell)' in body,
      'move+dwell 双 stroke')
check('主 stroke 用 SWIPE_DURATION_MS 常量',
      'StrokeDescription' in body and 'RemoteSwipeGeometry.SWIPE_DURATION_MS' in body)
check('dwell stroke 用 SWIPE_DWELL_MS 常量',
      'RemoteSwipeGeometry.SWIPE_DWELL_MS' in body)
check('dwell 起点=终点（零位移）',
      'hold.moveTo(seg[2], seg[3])' in body and 'hold.lineTo(seg[2], seg[3])' in body)
check('dwell startTime=滑动时长（紧随主 stroke）',
      re.search(r'StrokeDescription\(\s*hold,\s*.*SWIPE_DURATION_MS', body) is not None)

# 2) 三路共用：RemoteDispatcher 里 ev2/ev7/ev10/ev11 均归 GESTURE/PAGE
rd = (ROOT / 'tools/android/apk/src/com/cere/readpico/wallpaper/RemoteDispatcher.java').read_text(encoding='utf-8')
check('ev2(PAUSE)→PAGE/GESTURE', re.search(r'case RemoteEventProto\.EV_PAUSE:.*?Action\.PAGE, Channel\.GESTURE', rd, re.S) is not None)
check('ev7(PAGE)视频态→PAGE/GESTURE', re.search(r'if \(event == RemoteEventProto\.EV_PAGE\).*?Action\.PAGE, Channel\.GESTURE', rd, re.S) is not None)
check('ev10/11(体感)→PAGE/GESTURE（两态各一）', rd.count('Action.PAGE, Channel.GESTURE') >= 3)

# 3) 参数集中：几何类定义全部常量，服务侧不出现裸魔数 200L
check('常量集中在 RemoteSwipeGeometry', all(k in geo for k in
      ('SWIPE_SPAN_RATIO', 'SWIPE_DURATION_MS', 'SWIPE_DWELL_MS', 'SWIPE_MAX_SPAN_RATIO')))
check('服务侧无旧裸值 200L', '200L' not in body)
# 4) 跨度实参：短距常量 <= 阈值（widen-span 变异目标是这里）
ms = re.search(r'SWIPE_SPAN_RATIO\s*=\s*([0-9.]+)f', geo)
span = float(ms.group(1)) if ms else 9.0
mm = re.search(r'SWIPE_MAX_SPAN_RATIO\s*=\s*([0-9.]+)f', geo)
maxspan = float(mm.group(1)) if mm else 0.25
check('跨度实参 <= 阈值（短距）', span <= maxspan, 'span=%s max=%s' % (span, maxspan))

print('48-STRUCT %s（%d FAIL）%s' % ('FAIL' if fail else 'PASS', fail,
      (' [mutate=' + mut + ']') if mut else ''))
sys.exit(1 if fail else 0)
