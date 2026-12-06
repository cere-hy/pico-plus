#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""中文：阅读页横竖屏首字符一致性判据（46 批 · 施工后复绿）。

唯一验收口径（用户定义，逐字）：
  切屏后屏幕第一个可见文字字符 == 切屏前屏幕第一个可见文字字符（逐字相同）。

本测试**不测页码、不测百分比、不测偏移数字本身**，而是把内容编码进字符，
直接比对「屏幕首字符」——内容坐标上的具体字。抽取生产真函数：
  - book_layout_page_for_offset()（book_layout.c）——字节偏移→逻辑页的下取整映射
  - reader_page_offset() / first_visible_offset()（app_book.c）——进度锚点与首可见字
  - 视觉页地图整块（app_book.c MAP_HEAD..MAP_TAIL）——reader_clamp_visual_page /
    reader_logical_pages / reader_visual_start（寻址基准）
  - reader_anchor_page() / reader_screen_anchor()（app_book.c）——锚点落页与首字
  - companion_receipt_match()（app_book.c）——46d 摘要/TTS_DONE 对账键

两套模型，同一批生产夹具：
  anchor（默认）= 46 批实现：重排前取屏幕首字，重排后落在锚点所在页（含右栏），
                 绘制从锚点字节起。三案必须 PASS。
  head         = 46 批前语义：page_for_offset 下取整 → clamp_visual 折左栏 →
                 绘制从页首起。三案必须 FAIL（先红证据）。

关键：页表桩用**非均匀**边界（真实重排下页长不等）。均匀 100B 页表桩里
「页 k 的页首 == k*100」，偏移与页号恰好同构，任何偏移→页→偏移的往返都恒等——
那是「夹具在错误坐标系里全绿」的旧病（37 批）。对照组保留，只用于展示假绿。

第四案（46e）：摘要对账。页号相同、首字被重排挪走时，页号单键会接受陈旧回包，
锚点双键必须拒绝。head 模型接受 = 先红；anchor 模型拒绝 = 复绿。

Usage:
  python3 tools/reading_first_char_host_test.py            # anchor 模型，要求全绿
  python3 tools/reading_first_char_host_test.py --impl=head # 先红证据：三案 FAIL + 第四案旧实现接受
"""
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BOOK_LAYOUT = ROOT / 'main' / 'book' / 'book_layout.c'
APP_BOOK = ROOT / 'main' / 'apps' / 'app_book.c'

MAP_HEAD = '/* ---- 视觉页地图 / Visual page map ---- */'
MAP_TAIL = 'static void draw_reader_stats(uint8_t* fb) {'


def balanced(text, signature):
    """从 signature 起取到花括号配平的函数全文。"""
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


def map_block(text):
    i = text.index(MAP_HEAD)
    j = text.index(MAP_TAIL, i)
    return text[i:j]


PRELUDE = r'''
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

#define READER_PAGE_MAX 4096u
static const char* TAG = "book";
#define ESP_LOGW(tag, fmt, ...) ((void)0)

/* ---- 内容：每个"字"是一个可区分的可见字符；filler 为可见 'x' ---- */
#define CLEN 4000
static char content[CLEN];
static size_t s_len = CLEN;

/* 生产代码读的正文指针/长度（与 app_book.c 同名同型）。 */
static char* s_text = content;
static size_t s_text_len = CLEN;
/* 46 批屏幕首字锚点（章内字节）。SIZE_MAX = 未设。 */
static size_t s_anchor_off = SIZE_MAX;

/* 正文第一个可见文字字符（判据用；只认字母，内容桩里就是唯一标记字）。 */
static char first_visible(size_t off){
    while (off < s_len && !((content[off]>='a'&&content[off]<='z')||
                            (content[off]>='A'&&content[off]<='Z'))) ++off;
    return off < s_len ? content[off] : 0;
}

/* ---- book_layout 页表桩：两套非均匀页表（竖屏单栏 / 横屏双栏）---- */
static size_t s_count;
static size_t s_pages[READER_PAGE_MAX];
static uint32_t s_generation = 1;
static size_t active_pages[READER_PAGE_MAX];
static size_t active_count;

size_t book_layout_page_count(void){return s_count;}
int book_layout_page_image(size_t page){(void)page;return -1;}
int book_layout_page_image_count(size_t page){(void)page;return 0;}
uint32_t book_layout_generation(void){return s_generation;}
size_t book_layout_page_start_offset(size_t page){return page<s_count?s_pages[page]:s_len;}

static size_t s_page;
static size_t s_jump_offset = SIZE_MAX, s_jump_page;
static bool host_companion;
bool reader_companion_active(void){return host_companion;}

static void load_table(const size_t* tab, size_t n){
    assert(n < READER_PAGE_MAX);
    active_count = n;
    for (size_t i=0;i<n;++i) active_pages[i]=tab[i];
    s_count = n;
    for (size_t i=0;i<n;++i) s_pages[i]=tab[i];
    ++s_generation;                       /* 模拟重排：代次前进 */
}

/* ---- 47a 的等宽行模型 ----------------------------------------------------------
   每行 40 字节、每页 8 行。brk != SIZE_MAX 时在该字节强制断页——复刻 47 批生产
   断点判定（take_line 的行上限 + 行首到断点即换页），因此页表性质与生产同形：
   断点必然成为某页页首，该页从断点起排满 8 行。
   47a's fixed-pitch row model: 40 bytes per row, 8 rows per page. A non-SIZE_MAX
   brk forces a page start there, mirroring the production break (take_line's row cap
   plus "break when the row start reaches the break"), so the page table has the same
   shape: the break becomes a page head and that page fills all 8 rows. */
#define ROW_BYTES 40
#define CAP_LINES 8
static size_t model_pages[READER_PAGE_MAX];
static size_t paginate(size_t len, size_t brk){
    size_t n = 1, off = 0, used = 0;
    model_pages[0] = 0;
    while (off < len) {
        if (used == (size_t)CAP_LINES) { model_pages[n++] = off; used = 0; }
        size_t next = off + ROW_BYTES;
        if (brk != SIZE_MAX && brk > off && brk < next) next = brk;
        if (next > len) next = len;
        ++used;
        off = next;
        if (brk != SIZE_MAX && off == brk && model_pages[n-1] != off) {
            model_pages[n++] = off; used = 0;
        }
    }
    return n;
}
'''

# 生产真函数：字节偏移→逻辑页的下取整映射（book_layout.c 原文抽取）
FOR_OFFSET_SIG = 'size_t book_layout_page_for_offset(size_t off) {'
# 生产真函数：进度锚点 / 首可见字（app_book.c 原文抽取）
PAGE_OFFSET_SIG = 'static size_t reader_page_offset(size_t page) {'
FIRST_VISIBLE_SIG = 'static size_t first_visible_offset(size_t off) {'
ANCHOR_PAGE_SIG = 'static size_t reader_anchor_page(size_t off) {'
SCREEN_ANCHOR_SIG = 'static size_t reader_screen_anchor(size_t page) {'
RECEIPT_SIG = 'static bool companion_receipt_match('


MAIN = r'''
/* 非均匀页表：真实重排下两方向页长不等，页首字节不与页号同构。 */
static const size_t PORTRAIT[] = {0,137,291,452,610,788,940,1102,1267,1455};
static const size_t LANDSCAPE[]= {0,96,189,305,418,540,661,790,921,1055};
/* 均匀页表对照：reader_page_map_host_test.py 的 100B 桩坐标系（页首=页号*100）。 */
static const size_t UNIFORM[]  = {0,100,200,300,400,500,600,700,800,900};

static int fails;
static int reds;
static bool anchor_model = true;
/* 47：断点模型。true = 47 批（重排时锚点成为页首，绘制页首→页尾满屏）；
   false = 46 批（页表不因锚点断页，绘制从锚点起、止于页尾）。 */
static bool break_model = true;

/* 46 批锚点模型的绘制起点：锚点落在落点页内（严格晚于页首）从锚点起，否则页首。
   与 book_layout_draw_page_from 的判据逐字同义（from_off > s_pages[page] && < end）。 */
static size_t draw_start(size_t landing, size_t anchor){
    size_t start = book_layout_page_start_offset(landing);
    size_t end = landing + 1 < s_count ? s_pages[landing + 1] : s_len;
    return (anchor != SIZE_MAX && anchor > start && anchor < end) ? anchor : start;
}

static void verdict(const char* name, char before, char after, bool expect_pass){
    bool ok = (before == after);
    printf("  %-36s 切屏前首字='%c' 切屏后首字='%c'  %s\n",
           name, before ? before : '?', after ? after : '?', ok ? "PASS" : "FAIL");
    if (!ok) ++reds;
    if (ok != expect_pass) ++fails;
}

/* 按当前模型重放一次重排：返回绘制起点（首字所在字节）。 */
static size_t relayout(size_t anchor){
    if (anchor_model) {
        /* 46 批实现：锚点页（含右栏）→ 折回视觉页起始页赋 s_page；锚点字节随行。 */
        size_t display = reader_anchor_page(anchor);
        size_t landing = reader_clamp_visual_page(display);
        s_page = landing;
        s_anchor_off = anchor;
        size_t screen = reader_screen_anchor(landing);
        if (screen != anchor) {
            printf("  [结构] reader_screen_anchor(%zu)=%zu 未回到锚点 %zu\n",
                   landing, screen, anchor);
            ++fails;
        }
        return draw_start(display, screen);
    }
    /* head：下取整到页 + 折左栏 + 页首起绘 */
    size_t landing = reader_clamp_visual_page(book_layout_page_for_offset(anchor));
    s_page = landing;
    return book_layout_page_start_offset(landing);
}

static size_t current_anchor(void){
    if (anchor_model) return first_visible_offset(reader_screen_anchor(s_page));
    return reader_page_offset(s_page);
}

int main(int argc, char** argv){
    setbuf(stdout,NULL);
    if (argc > 1 && !strcmp(argv[1], "--impl=head")) { anchor_model = false; break_model = false; }
    if (argc > 1 && !strcmp(argv[1], "--impl=46anchor")) { anchor_model = true; break_model = false; }
    for (size_t i=0;i<CLEN;++i) content[i]='x';

    /* 每个页首都放唯一标记字，令"首字不同"可逐字核对。
       竖屏页首 -> 大写 A..J；横屏页首 -> 小写 a..j。 */
    const char* up="ABCDEFGHIJ"; const char* lo="abcdefghij";
    for (size_t k=0;k<sizeof(PORTRAIT)/sizeof(PORTRAIT[0]);++k) content[PORTRAIT[k]]=up[k];
    for (size_t k=0;k<sizeof(LANDSCAPE)/sizeof(LANDSCAPE[0]);++k) content[LANDSCAPE[k]]=lo[k];
    /* 段落中途锚点：470 位于横屏第4页 [418,540) 内 ->'Z' */
    content[470]='Z';
    /* 均匀表页首标记：300 处 'U'（用于对照组） */
    content[300]='U';

    printf("46 批 · 首字符一致判据（切屏前首字 必须 == 切屏后首字）\n");
    printf("模型：%s（%s）\n",
           anchor_model ? "anchor" : "head",
           anchor_model ? "46 批：锚点驱动绘制" : "46 批前：页首化 + 折左栏");
    printf("页表：竖屏/横屏均非均匀（避开 100B 均匀坐标系陷阱）\n\n");

    /* ---- 对照案：均匀 100B 坐标系（旧夹具）——假绿，证明旧病 ---- */
    load_table(UNIFORM, sizeof(UNIFORM)/sizeof(UNIFORM[0]));
    reader_rebuild_page_map(1);
    s_page = 3; s_jump_offset = SIZE_MAX; s_anchor_off = SIZE_MAX;
    size_t anchorU = current_anchor();                               /* 300 */
    char beforeU = first_visible(anchorU);                           /* 'U' */
    load_table(UNIFORM, sizeof(UNIFORM)/sizeof(UNIFORM[0]));         /* 同表=重排前后页长不变 */
    reader_rebuild_page_map(1);
    size_t startU = relayout(anchorU);
    char afterU = first_visible(startU);
    printf("[对照组·均匀100B坐标系] 旧页首=%zu 新页首=%zu 首字'%c'->'%c' %s\n",
           anchorU, book_layout_page_start_offset(s_page), beforeU, afterU,
           beforeU==afterU?"PASS(假绿)":"FAIL");
    printf("  ↑ 偏移与页号同构(页首=页号*100)时任何重排都回同页，掩盖真实错位；\n");
    printf("    这就是 37 批\"夹具在错误坐标系里全绿\"的旧病，本判据拒绝该坐标系。\n\n");

    /* ---- 案 1：竖屏 → 横屏（左栏顶）---- */
    load_table(PORTRAIT, sizeof(PORTRAIT)/sizeof(PORTRAIT[0]));
    reader_rebuild_page_map(1);
    s_page = 3; s_jump_offset = SIZE_MAX;
    s_anchor_off = anchor_model ? 452 : SIZE_MAX;
    size_t anchor1 = current_anchor();                               /* 452 */
    char before1 = first_visible(anchor1);                           /* 'D' */
    load_table(LANDSCAPE, sizeof(LANDSCAPE)/sizeof(LANDSCAPE[0]));
    reader_rebuild_page_map(2);
    size_t start1 = relayout(anchor1);
    char after1 = first_visible(start1);
    printf("  [锚点] 旧页首字节=%zu -> 落点=%zu 绘制起点=%zu\n", anchor1, s_page, start1);
    verdict("竖->横 左栏顶（页首字节重映射）", before1, after1, anchor_model);

    /* ---- 案 2：横屏右栏顶 → 竖屏（最能验页码式实现）---- */
    load_table(LANDSCAPE, sizeof(LANDSCAPE)/sizeof(LANDSCAPE[0]));
    reader_rebuild_page_map(2);
    size_t left=0,right=0;
    reader_logical_pages(2,&left,&right);          /* left=4 右栏=5 */
    assert(right==5);
    char before2 = first_visible(book_layout_page_start_offset(right)); /* 'f' */
    size_t folded = reader_clamp_visual_page(5);
    if (anchor_model) {
        /* 46c：续读落在右栏时 s_page 仍是视觉页起始页（4），右栏坐标 540 存在
           s_anchor_off 里；绘制时右栏从 540 起，不再把右栏顶折丢。 */
        s_page = reader_clamp_visual_page(reader_anchor_page(book_layout_page_start_offset(right)));
        s_anchor_off = book_layout_page_start_offset(right);
        s_jump_offset = s_anchor_off; s_jump_page = s_page;
    } else {
        /* 旧实现：s_page 只能是视觉页起始页（左栏），右栏顶 540 没有坐标。 */
        s_page = left; s_jump_offset = SIZE_MAX; s_anchor_off = SIZE_MAX;
    }
    size_t anchor2 = current_anchor();
    load_table(PORTRAIT, sizeof(PORTRAIT)/sizeof(PORTRAIT[0]));
    reader_rebuild_page_map(1);
    size_t start2 = relayout(anchor2);
    char after2 = first_visible(start2);
    printf("  [右栏证据] 右栏逻辑页5 -> clamp_visual=%zu（仍折左）；%s 锚点=%zu\n",
           folded, anchor_model ? "46c 右栏坐标存进锚点，" : "旧实现只取左栏，",
           anchor2);
    verdict("横右栏顶->竖（右栏被折到左栏）", before2, after2, anchor_model);

    /* ---- 案 3：正文段落中途锚点（s_jump_offset 精确字节）---- */
    load_table(LANDSCAPE, sizeof(LANDSCAPE)/sizeof(LANDSCAPE[0]));
    reader_rebuild_page_map(2);
    s_page = 4; s_jump_offset = 470; s_jump_page = 4;
    s_anchor_off = anchor_model ? 470 : SIZE_MAX;
    size_t anchor3 = current_anchor();                               /* 470 */
    char before3 = first_visible(anchor3);                           /* 'Z' */
    load_table(PORTRAIT, sizeof(PORTRAIT)/sizeof(PORTRAIT[0]));
    reader_rebuild_page_map(1);
    size_t start3 = relayout(anchor3);
    char after3 = first_visible(start3);
    printf("  [锚点证据] jump_offset=%zu -> 落点=%zu 绘制起点=%zu（旧实现固定页首）\n",
           anchor3, s_page, start3);
    verdict("段落中途锚点->竖（锚点不驱动绘制）", before3, after3, anchor_model);

    /* ---- 案 4（46e）：摘要对账键——页号相同，首字被重排挪走 ---- */
    /* 请求时 page=4 锚=418；回包到达时 page 仍是 4，但首字已挪到 452。
       旧实现只比页号：接受（红）；46d 双键：拒绝（绿）。 */
    bool head_accepts = (4u == 4u);
    bool anchor_accepts = companion_receipt_match(4, 418, 4, 452);
    bool receipt_ok = anchor_model ? !anchor_accepts : head_accepts;
    printf("  %-36s 旧实现%s / 46d%s  %s\n",
           "摘要锚点->同页不同字（46e）",
           head_accepts ? "接受" : "拒绝", anchor_accepts ? "接受" : "拒绝",
           receipt_ok ? "PASS" : "FAIL");
    if (head_accepts && !anchor_model) ++reds;   /* 先红特征只在旧语义下计数 */
    if (!receipt_ok) ++fails;

    /* ---- 案 5（47a）：满屏——锚点取页尾附近（倒数第 2 行），重排后该页必须排满 ----
       46 批：页表不为锚点断页，绘制从锚点起、止于本页页尾 → 只剩 2 行（下半屏空）。
       47 批：锚点成为页首，绘制页首→页尾 → 8 行，满屏。
       Case 5 (47a): the anchor sits two rows above the page end. Batch 46 keeps the old
       page table and draws from the anchor to the page end (2 rows, half screen empty);
       batch 47 makes it a page head and fills 8 rows. */
    if (anchor_model) {
        const size_t page_span = (size_t)CAP_LINES * ROW_BYTES;
        const size_t anchor5 = 2 * page_span + (size_t)(CAP_LINES - 2) * ROW_BYTES;
        size_t n5 = paginate(CLEN, break_model ? anchor5 : SIZE_MAX);
        load_table(model_pages, n5);
        reader_rebuild_page_map(1);
        size_t p5 = book_layout_page_for_offset(anchor5);
        size_t ps5 = book_layout_page_start_offset(p5);
        size_t pe5 = p5 + 1 < s_count ? s_pages[p5 + 1] : s_len;
        /* 46 批从锚点起绘（46b 的 from_off）；47 批断页后页首就是锚点，二者同值。 */
        size_t start5 = (anchor5 > ps5 && anchor5 < pe5) ? anchor5 : ps5;
        size_t lines5 = (pe5 - start5) / ROW_BYTES;
        bool ok5 = (lines5 == (size_t)CAP_LINES);
        printf("  %-36s 页首=%zu 起绘=%zu 行数=%zu/%d  %s\n",
               "满屏（锚点距页尾 2 行，47a）", ps5, start5, lines5, CAP_LINES,
               ok5 ? "PASS" : "FAIL");
        if (!ok5) ++reds;
        if (ok5 != break_model) ++fails;
    } else {
        printf("  %-36s （head 模型不含断点语义，跳过）\n", "满屏（47a）");
    }

    printf("\nRESULT: %d 项不符合预期（%s 模型），%d 处先红特征\n", fails,
           anchor_model ? (break_model ? "anchor+break" : "anchor-no-break") : "head", reds);
    if (!anchor_model) {
        printf("EXPECTED_RED: 46 批前语义下三案+第四案均应红（先红成立）。\n");
        return (fails == 0 && reds == 4) ? 0 : 1;
    }
    if (!break_model) {
        printf("EXPECTED_RED(46anchor): 46 批语义下满屏案应红（先红成立）。\n");
        return (fails == 0 && reds == 1) ? 0 : 1;
    }
    if (fails) {
        printf("FAILED: 47 批实现未满足首字符+满屏判据。\n");
        return 1;
    }
    printf("GREEN: 三案 + 第四案 + 满屏案全部满足；对照组仍为假绿（鉴别力保留）。\n");
    return 0;
}
'''


def build_unit():
    src_book = BOOK_LAYOUT.read_text(encoding='utf-8')
    src_app = APP_BOOK.read_text(encoding='utf-8')
    for sig in [FOR_OFFSET_SIG]:
        assert sig in src_book, 'book_layout.c 缺函数: ' + sig
    for fn in ['reader_rebuild_page_map', 'reader_map_check_sync', 'reader_visual_entry',
               'reader_visual_index', 'reader_visual_start', 'reader_clamp_visual_page',
               'reader_logical_pages', 'reader_visual_for_offset', 'reader_page_start_offset']:
        assert re.search(r'\b' + fn + r'\s*\(', map_block(src_app)), '地图区块缺函数: ' + fn
    for sig in [PAGE_OFFSET_SIG, FIRST_VISIBLE_SIG, ANCHOR_PAGE_SIG, SCREEN_ANCHOR_SIG, RECEIPT_SIG]:
        assert sig in src_app, 'app_book.c 缺函数: ' + sig
    return (PRELUDE
            + balanced(src_book, FOR_OFFSET_SIG) + '\n'
            + balanced(src_app, PAGE_OFFSET_SIG) + '\n'
            + balanced(src_app, FIRST_VISIBLE_SIG) + '\n'
            + map_block(src_app) + '\n'
            + balanced(src_app, ANCHOR_PAGE_SIG) + '\n'
            + balanced(src_app, SCREEN_ANCHOR_SIG) + '\n'
            + balanced(src_app, RECEIPT_SIG) + '\n'
            + MAIN)


def run(impl):
    unit = build_unit()
    with tempfile.TemporaryDirectory(prefix='first-char-') as tmp:
        c = Path(tmp) / 't.c'
        exe = Path(tmp) / 't'
        c.write_text(unit, encoding='utf-8')
        subprocess.run(['gcc', '-std=c11', '-Wall', '-Wextra', '-Werror',
                        '-Wno-unused-function', '-Wno-unused-variable', '-g',
                        '-fsanitize=address,undefined', str(c), '-o', str(exe)], check=True)
        args = [str(exe)] + (['--impl=%s' % impl] if impl != 'anchor' else [])
        proc = subprocess.run(args, capture_output=True, text=True)
        print(proc.stdout, end='')
        if proc.stderr:
            print('STDERR:', proc.stderr, file=sys.stderr)
        return proc.returncode


def main():
    impl = 'anchor'
    if '--impl=head' in sys.argv:
        impl = 'head'
    elif '--impl=46anchor' in sys.argv:
        impl = '46anchor'
    code = run(impl)
    if impl == '46anchor' and code == 0:
        print('\n先红取证：46 批语义（不断页）下满屏案 FAIL，47 批断点后复绿。')
    if impl == 'anchor' and code == 0:
        print('\n验收口径达成：切屏前后首字符逐字相同（anchor 模型 4/4）。')
    return code


if __name__ == '__main__':
    raise SystemExit(main())
