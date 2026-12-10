#!/usr/bin/env python3
"""48-R4 · 翻页手势源码结构牙（只读校验）。

48-R4 在 R3（删驻留/删节点扫描/三档可切）基础上定档：
  - 默认 A=0.4h（安全边界：翻不够能补按，翻过头永久漏内容）；
  - 三档运行时可切 + SharedPreferences 持久化，冷启动恢复；
  - canRetrieveWindowContent 不再申请（权限收敛）；
  - 面板有场景分档提示。
速度仍锁死：单 stroke / 500ms / 无驻留。

作废 48 批「双 stroke / dwell 零位移 / dwell startTime」三条把 bug 写成正面判据的断言。
本脚本只咬源码结构，不凑数。

变异模式（先红取证）：
  --mutate=re-add-dwell / out-of-band-span / revive-node-scan /
            default-b / drop-persist / revive-a11y / drop-hint
"""
import re, sys
from pathlib import Path

ROOT = Path('/workspace/read-pico-github')
SVC = ROOT / 'tools/android/apk/src/dev/readpico/push/RemoteGestureService.java'
GEO = ROOT / 'tools/android/apk/src/com/cere/readpico/wallpaper/RemoteSwipeGeometry.java'
PANEL = ROOT / 'tools/android/apk/src/dev/readpico/push/RemoteControlPanel.java'
CFG = ROOT / 'tools/android/apk/res/xml/remote_a11y_config.xml'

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
cfg = CFG.read_text(encoding='utf-8')

if mut == 're-add-dwell':
    svc = svc.replace('.addStroke(move).build()', '.addStroke(move).addStroke(move).build()')
if mut == 'out-of-band-span':
    geo = geo.replace('{ 0.4f, 0.5f, 0.6f }', '{ 0.4f, 0.5f, 0.9f }')
if mut == 'revive-node-scan':
    panel = panel.replace('final Button span = new Button(ctx);',
                          'final Button scan = new Button(ctx); scan.setText("节点扫描（3 秒后抓当前界面）");')
if mut == 'default-b':
    geo = geo.replace('SWIPE_SPAN_DEFAULT = 0', 'SWIPE_SPAN_DEFAULT = 1')
if mut == 'drop-persist':
    panel = panel.replace('.putInt(com.cere.readpico.wallpaper.RemoteSwipeGeometry.PREF_SPAN_KEY, next)',
                          '/* dropped */')
if mut == 'revive-a11y':
    cfg = cfg.replace('android:canPerformGestures="true"',
                      'android:canRetrieveWindowContent="true"\n    android:canPerformGestures="true"')
if mut == 'drop-hint':
    panel = panel.replace('翻页跨度 A/B/C=0.4/0.5/0.6 屏高', '翻页跨度可切换')

m = re.search(r'private boolean swipe\(long param\) \{(.*?)\n    \}', svc, re.S)
body = m.group(1) if m else ''
check('swipe() 存在', bool(body))

# 1) 单 stroke
n_addstroke = body.count('.addStroke(')
check('单段 stroke（Builder 只 addStroke 一次）', n_addstroke == 1, 'addStroke 出现 %d 次' % n_addstroke)
check('无多 stroke dwell 残留', 'dwell' not in body.lower() and 'hold' not in body.lower())
check('无零长度 segment（无 moveTo==lineTo 同点）',
      not re.search(r'p\.moveTo\(([^)]*)\);\s*p\.lineTo\(\1\)', body))

# 2) 时长
check('主 stroke 用 SWIPE_DURATION_MS 常量',
      'StrokeDescription' in body and 'RemoteSwipeGeometry.SWIPE_DURATION_MS' in body)
md = re.search(r'SWIPE_DURATION_MS\s*=\s*(\d+)L', geo)
dur = int(md.group(1)) if md else -1
check('时长为 500ms 且 ∈ [400,600]', 400 <= dur <= 600, 'duration=%d' % dur)

# 3) 三档跨度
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
check('默认档 A(下标0)=0.4h（安全边界）',
      dflt == 0 and len(spans) == 3 and abs(spans[0] - 0.4) < 1e-6,
      'default=%d spans[0]=%s' % (dflt, spans[0] if len(spans) == 3 else '?'))

# 4) 48-R4 持久化
check('几何类声明持久化键 PREF_NAME/PREF_SPAN_KEY',
      'PREF_SPAN_KEY' in geo and 'PREF_NAME' in geo)
check('面板切档写入 SharedPreferences（putInt）',
      '.putInt(com.cere.readpico.wallpaper.RemoteSwipeGeometry.PREF_SPAN_KEY' in panel)
check('面板构造冷启动恢复档位（getInt+setSpanIndex）',
      'getInt(com.cere.readpico.wallpaper.RemoteSwipeGeometry.PREF_SPAN_KEY' in panel
      and 'RemoteSwipeGeometry.setSpanIndex' in panel)
check('服务连接冷启动恢复档位（getInt+setSpanIndex）',
      'getInt(com.cere.readpico.wallpaper.RemoteSwipeGeometry.PREF_SPAN_KEY' in svc
      and 'RemoteSwipeGeometry.setSpanIndex' in svc)

# 5) 48-R4 能力位收敛
check('无障碍配置不再申请 canRetrieveWindowContent',
      'android:canRetrieveWindowContent="true"' not in cfg)

# 6) 48-R4 场景分档提示
check('面板有场景分档提示（A/B/C 数值 + 卡片场景）',
      '翻页跨度 A/B/C=0.4/0.5/0.6' in panel and '卡片' in panel)

# 7) 节点扫描清除
check('面板不含「节点扫描」字面量', '节点扫描' not in panel)
check('面板无 scan 按钮/startNodeScan 回调',
      'startNodeScan' not in panel and 'scanView' not in panel)

# 8) 三路共用
rd = (ROOT / 'tools/android/apk/src/com/cere/readpico/wallpaper/RemoteDispatcher.java').read_text(encoding='utf-8')
check('ev2(PAUSE)→PAGE/GESTURE', re.search(r'case RemoteEventProto\.EV_PAUSE:.*?Action\.PAGE, Channel\.GESTURE', rd, re.S) is not None)
check('ev7(PAGE)视频态→PAGE/GESTURE', re.search(r'if \(event == RemoteEventProto\.EV_PAGE\).*?Action\.PAGE, Channel\.GESTURE', rd, re.S) is not None)
check('ev10/11(体感)→PAGE/GESTURE（两态各一）', rd.count('Action.PAGE, Channel.GESTURE') >= 3)

print('48R4-STRUCT %s（%d FAIL）%s' % ('FAIL' if fail else 'PASS', fail,
      (' [mutate=' + mut + ']') if mut else ''))
sys.exit(1 if fail else 0)
