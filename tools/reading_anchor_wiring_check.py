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

    ensure = fn(app, 'static size_t ensure_body_orientation(size_t page) {')
    i_anchor = ensure.find('first_visible_offset(reader_screen_anchor(page))')
    i_reflow = ensure.find('reader_relayout(body_rect())')
    i_landing = ensure.find('reader_anchor_page(anchor)')
    check('重排前取锚点（顺序）', 0 <= i_anchor < i_reflow,
          'anchor@%d reflow@%d' % (i_anchor, i_reflow))
    check('重排后按锚点落页', i_landing > i_reflow, 'landing@%d' % i_landing)
    check('落点写回 s_anchor_off', 's_anchor_off = anchor;' in ensure)
    check('落点仍折回视觉页起始页', 'reader_clamp_visual_page(anchor_page)' in ensure)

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
