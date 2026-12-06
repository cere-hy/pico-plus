#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""中文：46 批阅读锚点的结构牙（46f）。

首字符判据验行为，本脚本验接线——防止「测试通过、生产代码却没接上」：
  1. book_layout_draw_page 只是 book_layout_draw_page_from(..., SIZE_MAX) 的薄包装；
  2. _from 的锚点判据是「严格晚于页首且在页内」，命中后 off=from_off；
  3. draw_reader 的三处绘制都走 _from 且传入同一 anchor；
  4. ensure_body_orientation 的取值顺序：先取锚点，再重排，再按锚点落页；
  5. save_progress 存的是 reader_screen_anchor，而不是 reader_page_offset；
  6. 两个伴读消费点都用 companion_receipt_match（页号 + 锚点），没有裸页号比较；
  7. PAGE_BEGIN 调用前落下 s_companion_page_anchor。

源码漂移即报错。只读源码，不编译、不跑设备。
Usage: python3 tools/reading_anchor_wiring_check.py
"""
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BOOK_LAYOUT = ROOT / 'main' / 'book' / 'book_layout.c'
APP_BOOK = ROOT / 'main' / 'apps' / 'app_book.c'


def fn(text, signature):
    i = text.index(signature)
    j = text.index('{', i)
    depth = 0
    for k in range(j, len(text)):
        if text[k] == '{':
            depth += 1
        elif text[k] == '}':
            depth -= 1
            if depth == 0:
                return text[i:k + 1]
    raise ValueError('unbalanced: ' + signature)


CHECKS = []


def check(name, cond, detail=''):
    CHECKS.append((name, bool(cond), detail))


def main():
    book = BOOK_LAYOUT.read_text(encoding='utf-8')
    app = APP_BOOK.read_text(encoding='utf-8')

    wrapper = fn(book, 'void book_layout_draw_page(uint8_t* fb, size_t page, EpdRect rect, int px) {')
    check('draw_page 是 _from(SIZE_MAX) 薄包装',
          'book_layout_draw_page_from(fb, page, rect, px, SIZE_MAX);' in wrapper,
          wrapper.splitlines()[0])

    draw_from = fn(book, 'void book_layout_draw_page_from(uint8_t* fb, size_t page, EpdRect rect, int px, size_t from_off) {')
    cond = 'from_off != SIZE_MAX && from_off > s_pages[page] && from_off < end'
    check('_from 锚点判据（严格晚于页首、页内）', cond in draw_from)
    check('_from 命中后 off=from_off', 'off = from_off;' in draw_from)
    check('竖排也传 from_off', 'draw_vertical_page(fb, page, rect, from_off);' in draw_from)

    drawer = fn(app, 'static void draw_reader(uint8_t *fb,size_t page) {')
    check('draw_reader 取 reader_screen_anchor',
          'const size_t anchor = reader_screen_anchor(page);' in drawer)
    calls = drawer.count('book_layout_draw_page_from(')
    check('draw_reader 三处绘制全走 _from', calls == 3, 'calls=%d' % calls)
    check('draw_reader 每处都传 anchor',
          drawer.count(', anchor);') >= 3, 'anchor 参数=%d' % drawer.count(', anchor);'))

    # 47：锚点落页的实体从 ensure_body_orientation 迁进唯一出口 reader_reanchor_at。
    # 判据口径不变（取锚点→重排→按锚点落页→写 s_anchor_off→折回视觉页起始），
    # 只是咬住新实体，并额外断言 ensure 委托给它——否则牙咬空壳函数。
    # 47: the landing body moved from ensure_body_orientation into the single exit
    # reader_reanchor_at. The criteria are unchanged; they now bite the new entity and
    # additionally require ensure to delegate, so the teeth cannot bite an empty shell.
    reanchor = fn(app, 'static bool reader_reanchor_at(EpdRect body, int px, int cols, size_t anchor) {')
    i_break = reanchor.find('book_layout_set_break_offset(anchor)')
    i_reflow = reanchor.find('reader_relayout_cols(')
    i_landing = reanchor.find('reader_anchor_page(anchor)')
    check('断点先于重排（锚点成为页首）', 0 <= i_break < i_reflow,
          'break@%d reflow@%d' % (i_break, i_reflow))
    check('重排后按锚点落页', i_landing > i_reflow >= 0, 'landing@%d' % i_landing)
    check('落点写回 s_anchor_off', 's_anchor_off = anchor;' in reanchor)
    check('落点仍折回视觉页起始页', 'reader_clamp_visual_page(anchor_page)' in reanchor)

    ensure = fn(app, 'static size_t ensure_body_orientation(size_t page) {')
    i_anchor = ensure.find('first_visible_offset(reader_screen_anchor(page))')
    i_delegate = ensure.find('reader_reanchor_at(body_rect()')
    check('重排前取锚点（顺序）', 0 <= i_anchor < i_delegate,
          'anchor@%d delegate@%d' % (i_anchor, i_delegate))

    save = fn(app, 'static void save_progress(void) {')
    check('save_progress 存屏幕首字',
          '.byte_off = (uint32_t)reader_screen_anchor(s_page),' in save)
    check('save_progress 不再存页首',
          'reader_page_offset(s_page)' not in save)

    for name, sig in [('TTS_DONE', 'static app_redraw_t companion_tts_done_poll(app_ctx_t* ctx) {'),
                      ('SUMMARY', 'static app_redraw_t companion_summary_poll(app_ctx_t* ctx) {')]:
        body = fn(app, sig)
        check('%s 走锚点对账' % name,
              'companion_receipt_match(page_no, s_companion_page_anchor' in body)
        check('%s 无裸页号比较' % name, 'page_no != (uint16_t)s_page' not in body)

    begin_i = app.find('push_sink_companion_page_begin((uint16_t)s_page, mode);')
    prev = app.rfind('s_companion_page_anchor = first_visible_offset(reader_screen_anchor(s_page));',
                     0, begin_i)
    check('PAGE_BEGIN 前落锚点基准', begin_i > 0 and prev > 0,
          'anchor@%d begin@%d' % (prev, begin_i))

    # ---- 47b：唯一重锚定出口 · s_page 赋值点清单 -------------------------------
    # 只有六个合法直赋点：唯一出口落页、换章落页、跳图两处、翻页两处。
    # 其余一切重排入口必须走 reader_reanchor*，不允许自己写 s_page。
    # 47b: the single re-anchor exit. Only six legal direct assignments remain: the
    # exit's landing, the chapter-load landing, two hidden-image skips, two turns.
    # Every other reflow entry must go through reader_reanchor*.
    import re as _re
    assigns = [(m.start(), app[:m.start()].count('\n') + 1)
               for m in _re.finditer(r'\bs_page\s*=\s*[^=]', app)]
    check('s_page 直赋点收敛为 6 处', len(assigns) == 6, 'n=%d lines=%s' %
          (len(assigns), ','.join(str(l) for _, l in assigns)))

    reanchor = fn(app, 'static bool reader_reanchor_at(EpdRect body, int px, int cols, size_t anchor) {')
    check('出口：断点在重排之前', reanchor.find('book_layout_set_break_offset(anchor)') >= 0 and
          reanchor.find('book_layout_set_break_offset(anchor)') < reanchor.find('reader_relayout_cols('))
    check('出口：重排失败也清断点',
          reanchor.count('book_layout_set_break_offset(SIZE_MAX);') >= 1)
    check('出口：落页写 s_anchor_off', 's_anchor_off = anchor;' in reanchor)
    check('出口：标记锚点已消费', 's_anchor_consumed = true;' in reanchor)

    # 每个重排入口都必须调出口（或换章专用的断点路径）。
    entries = [
        ('ensure_body_orientation', 'static size_t ensure_body_orientation(size_t page) {'),
        ('resize_text', 'static app_redraw_t resize_text(app_ctx_t* ctx, int dir) {'),
        ('apply_reader_layout', 'static app_redraw_t apply_reader_layout(app_ctx_t* ctx, int next_px, int next_margin,'),
        ('apply_reader_typography', 'static app_redraw_t apply_reader_typography(app_ctx_t* ctx, int tracking_index) {'),
        ('apply_reader_indent', 'static app_redraw_t apply_reader_indent(app_ctx_t* ctx, int em, int adjustment) {'),
        ('apply_reader_option', 'static app_redraw_t apply_reader_option(app_ctx_t* ctx, int kind) {'),
        ('toggle_reader_fullscreen', 'static app_redraw_t toggle_reader_fullscreen(app_ctx_t* ctx) {'),
        ('select_reading_font_item', 'static app_redraw_t select_reading_font_item(app_ctx_t* ctx, const ttf_font_item_t* item) {'),
        ('adjust_spacing', 'static app_redraw_t adjust_spacing(app_ctx_t* ctx, int control) {'),
        ('select_reading_font', 'static app_redraw_t select_reading_font(app_ctx_t* ctx, int style) {'),
        ('companion_enter', 'static void companion_enter(void) {'),
        ('companion_exit', 'static void companion_exit(void) {'),
    ]
    missing = []
    for name, sig in entries:
        body = fn(app, sig)
        if 'reader_reanchor_at(' not in body and 'reader_reanchor(' not in body:
            missing.append(name)
        if _re.search(r'\bs_page\s*=\s*[^=]', body):
            missing.append(name + ':direct-assign')
    check('全部重排入口走唯一出口', not missing, ','.join(missing))

    # 换章变体：load_chapter_at 在重排前设断点（文本与锚点同源）。
    loader = fn(app, 'static bool load_chapter_at(')
    i_set = loader.find('book_layout_set_break_offset(')
    i_build = loader.find('reader_relayout_cols(loaded.')
    check('换章：断点先于建版', 0 <= i_set < i_build, 'set@%d build@%d' % (i_set, i_build))
    check('换章：落页后标记已消费', 's_anchor_consumed = true;' in loader)

    # ---- 47c：守卫语义（尺寸相同不再放行未消费锚点）----------------------------
    # 变异：删掉 ` && s_anchor_consumed`，同一判据函数必须判红。
    # 47c: the guard must carry anchor-consumed semantics; deleting the term turns it red.
    def guard_ok(cond):
        return ('s_anchor_consumed' in cond and 'built.width == want.width' in cond
                and 'built.height == want.height' in cond)
    guard_line = next((l.strip() for l in ensure.splitlines()
                       if 'built.width == want.width' in l), '')
    check('守卫含 anchor-consumed 语义', guard_ok(guard_line), guard_line)
    check('变异「删掉 consumed」必须红',
          not guard_ok(guard_line.replace(' && s_anchor_consumed', '')),
          'mutation accepted')

    # ---- 47d：伴读重发（reanchor 后复位 0x19 哨兵）-----------------------------
    # 初版 46 的 ensure 里没有这一步：同页不同锚点时页号没变，tts_follow_poll 不会重发。
    # 47d: batch 46 never reset the 0x19 sentinel, so a same-page/different-anchor
    # reflow went unaired.
    import subprocess as _sp
    try:
        old = _sp.run(['git', '-C', str(ROOT), 'show', '7c49d0c:main/apps/app_book.c'],
                      capture_output=True, text=True, check=True).stdout
        old_ensure = fn(old, 'static size_t ensure_body_orientation(size_t page) {')
        old_red = 's_tts_last_page = SIZE_MAX' not in old_ensure
    except Exception:
        old_red = False
    check('46 批无重发哨兵（先红证据）', old_red)
    check('47 出口在伴读态复位哨兵',
          's_tts_last_chapter = s_tts_last_page = SIZE_MAX;' in reanchor)

    width = max(len(n) for n, _, _ in CHECKS)
    failed = 0
    for name, ok, detail in CHECKS:
        print('  %-*s  %s%s' % (width, name, 'PASS' if ok else 'FAIL',
                                ('  [' + detail + ']') if detail and not ok else ''))
        if not ok:
            failed += 1
    print('\n46f 结构牙：%d/%d 通过' % (len(CHECKS) - failed, len(CHECKS)))
    return 0 if failed == 0 else 1


if __name__ == '__main__':
    raise SystemExit(main())
