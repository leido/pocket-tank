#!/usr/bin/env python3
"""Writes rt/patches/0003-zh-name.patch: fish names in Chinese (PT_ZH_NAME, rt/pt.mk). Run in a clean worktree of
rt/UPSTREAM_COMMIT (build/patch-src). Three slots of a pool of common name characters, a byte each in the name (0x80 +
its place in the pool), and a button that offers a made name; the letter wheel's own gestures."""
import subprocess, sys
p='common/setup.c'; s=open(p).read()

# the made names: places in ZH_POOL, the first two in the run of their slot, the third an ending
POOL = "小大阿花金红蓝绿黑白黄银亮闪圆胖毛豆米糖果瓜贝宝灯泡团球星月云雪雨风虎龙猫皮呆憨妞娃酷飞萌布丁年子仔儿王侠客神哥酱君心头夫卷酥奶"
assert len(POOL) == 64 and len(set(POOL)) == 64
_import = __import__
_zh = _import("pathlib").Path(__file__).with_name("make-zh-name.names.txt").read_text().split()
_rows = []
for w in dict.fromkeys(_zh):

    if len(w) > 3 or any(c not in POOL for c in w) or any(POOL.index(c) >= 48 for c in w[:-1]) or POOL.index(w[-1]) < 48:
        continue
    _rows.append(", ".join(str(POOL.index(c)) for c in w) + ", -1")
assert len(_rows) >= 40, len(_rows)
NAMES_C = ("static const signed char ZH_NAMES[][4] = {   /* places in ZH_POOL, -1 = the name's end */\n    " +
              ",\n    ".join("{ %s }" % r for r in _rows) + "\n};")
def rep(a, b, cnt=1):
    global s
    assert s.count(a) == cnt, (a[:70], s.count(a))
    s = s.replace(a, b)

rep('''static int slot_val(const char *nm, int i) {            /* 0 = blank, 1..26 = A..Z */
''', '''#ifdef PT_ZH_NAME
/* ---- NAMES IN CHINESE (the Surface RT's tank) ----
 * A name is three characters at most, each one of the pools below and one byte in the name: 0x80 + its place in
 * ZH_POOL. The first two slots take the name words (ZH_RUN[0] and [1]), the third the endings; a slot's value is its
 * place in its own pool (0 = blank). A name that is still the preset's letters shows as blanks and stays whole
 * until the first change. The button under the wheel offers one of ZH_NAMES, made by hand. */
#define ZH_SLOTS 3
#define ZH_X ((PAGE_W - ((ZH_SLOTS - 1) * SETUP_SLOT_PX + SETUP_SLOT_W)) / 2)
#define ZH_ROLL_W 150
#define ZH_ROLL_X ((PAGE_W - ZH_ROLL_W) / 2)
static const char *const ZH_POOL[] = {
    "小", "大", "阿", "花", "金", "红", "蓝", "绿", "黑", "白", "黄", "银", "亮", "闪", "圆", "胖",
    "毛", "豆", "米", "糖", "果", "瓜", "贝", "宝", "灯", "泡", "团", "球", "星", "月", "云", "雪",
    "雨", "风", "虎", "龙", "猫", "皮", "呆", "憨", "妞", "娃", "酷", "飞", "萌", "布", "丁", "年",
    "子", "仔", "儿", "王", "侠", "客", "神", "哥", "酱", "君", "心", "头", "夫", "卷", "酥", "奶",
};
#define ZH_N (int)(sizeof ZH_POOL / sizeof ZH_POOL[0])
static const struct { unsigned char o, n; } ZH_RUN[ZH_SLOTS] = { { 0, 48 }, { 0, 48 }, { 48, 16 } };
@NAMES@
/* the name as UTF-8, for the renderer (rt/pt_i18n.h asks for any line made of the pool's bytes); stops at a byte
 * that is not one */
const char *setup_zh_name(const char *nm) {
    static char out[ZH_SLOTS * 3 + 1]; int n = 0;
    for (; *nm && n < (int)sizeof out - 3; nm++) {
        int at = (unsigned char)*nm - 0x80;
        if (at < 0 || at >= ZH_N) break;
        for (const char *c = ZH_POOL[at]; *c; c++) out[n++] = *c;
    }
    out[n] = 0; return out;
}
static unsigned zh_seed = 2463534242u;
static unsigned zh_rand(void) { zh_seed = zh_seed * 1664525u + 1013904223u; return zh_seed >> 8; }
/* the name is the preset's letters yet: the first change starts from nothing */
static void zh_fresh(char *nm) { if (nm[0] >= 'a' && nm[0] <= 'z') nm[0] = 0; }
static int zh_slot_val(const char *nm, int i) {
    unsigned char ch = (unsigned char)nm[i];
    if (ch < 0x80 || (int)(ch - 0x80) >= ZH_N) return 0;
    int at = ch - 0x80 - ZH_RUN[i].o;
    return at >= 0 && at < ZH_RUN[i].n ? at + 1 : 1;
}
static void zh_slot_set(char *nm, int i, int v) {
    zh_fresh(nm);
    int n = (int)strlen(nm);
    if (!v) { if (i < n) nm[i] = ' '; while (n > 0 && nm[n - 1] == ' ') nm[--n] = 0; return; }
    if (i >= n) { nm[i + 1] = 0; }
    nm[i] = (char)(0x80 + ZH_RUN[i].o + v - 1);
    while (nm[(int)strlen(nm) - 1] == ' ') nm[(int)strlen(nm) - 1] = 0;
}
static void zh_roll(char *nm) {                      /* a made name, one of ZH_NAMES */
    zh_fresh(nm);
    const signed char *w = ZH_NAMES[zh_rand() % (unsigned)(sizeof ZH_NAMES / sizeof ZH_NAMES[0])];
    int n = 0;
    for (; w[n] >= 0; n++) nm[n] = (char)(0x80 + w[n]);
    nm[n] = 0;
}
#endif
static int slot_val(const char *nm, int i) {            /* 0 = blank, 1..26 = A..Z */
#ifdef PT_ZH_NAME
    if (i >= (int)strlen(nm)) return 0;
    return zh_slot_val(nm, i);
#endif
''')
rep('''static void slot_set(char *nm, int i, int v) {
''', '''static void slot_set(char *nm, int i, int v) {
#ifdef PT_ZH_NAME
    zh_slot_set(nm, i, v); return;
#endif
''')
rep('''    if (i > FISH_NAME_MAX - 1) i = FISH_NAME_MAX - 1;
    if (i < 0) i = 0;
    s_slot = i;''', '''#ifdef PT_ZH_NAME
    if (i > ZH_SLOTS - 1) i = ZH_SLOTS - 1;
#else
    if (i > FISH_NAME_MAX - 1) i = FISH_NAME_MAX - 1;
#endif
    if (i < 0) i = 0;
    s_slot = i;''')
rep('''    slot_set(nm, s_slot, (slot_val(nm, s_slot) + 27 + dir) % 27);
''', '''#ifdef PT_ZH_NAME
    slot_set(nm, s_slot, (slot_val(nm, s_slot) + ZH_RUN[s_slot].n + 1 + dir) % (ZH_RUN[s_slot].n + 1));
#else
    slot_set(nm, s_slot, (slot_val(nm, s_slot) + 27 + dir) % 27);
#endif
''')
rep('''static const wheel_t NAME_WHEEL = { FISH_NAME_MAX, SETUP_SLOT_X, name_spin, name_pick };''',
    '''#ifdef PT_ZH_NAME
static const wheel_t NAME_WHEEL = { ZH_SLOTS, ZH_X, name_spin, name_pick };
#else
static const wheel_t NAME_WHEEL = { FISH_NAME_MAX, SETUP_SLOT_X, name_spin, name_pick };
#endif''')
rep('''    if (page_is_name() && s_kbd) return kbd_hit(x, y);
    if (page_is_name()) return wheel_hit(&NAME_WHEEL, x, y);''', '''    if (page_is_name() && s_kbd) return kbd_hit(x, y);
    if (page_is_name()) {
#ifdef PT_ZH_NAME
        if (in_box(x, y, ZH_ROLL_X, LAB_BENCH_Y, ZH_ROLL_W, LAB_BENCH_H, 6)) return SETUP_HIT_ROLL;
#endif
        return wheel_hit(&NAME_WHEEL, x, y);
    }''')
rep('''    if (page_is_name()) {
        if (id >= SETUP_HIT_SLOT0 && id < SETUP_HIT_SLOT0 + FISH_NAME_MAX) pick_slot(page_name(t), id - SETUP_HIT_SLOT0);''',
    '''    if (page_is_name()) {
#ifdef PT_ZH_NAME
        if (id == SETUP_HIT_ROLL) { zh_roll(page_name(t)); tank_emit(TEV_WHEEL_TICK, -1); return; }
#endif
        if (id >= SETUP_HIT_SLOT0 && id < SETUP_HIT_SLOT0 + FISH_NAME_MAX) pick_slot(page_name(t), id - SETUP_HIT_SLOT0);''')
rep('''        int n = name_len(nm);
        if (s_slot > n) s_slot = n;
        for (int i = 0; i < FISH_NAME_MAX; i++) {
            int x = SETUP_SLOT_X + i * SETUP_SLOT_PX;
            bool on = i == s_slot, reach = i <= n;
            uint32_t col = on ? nrgb : reach ? dim(nrgb, 55) : C_DIM;
            int v = slot_val(nm, i);
            if (v) { char ch[2] = { (char)('A' + v - 1), 0 }; render_text(fb, stride, x, SETUP_SLOT_Y, SETUP_SLOT_SCALE, col, ch); }''',
    '''#ifdef PT_ZH_NAME
        for (int i = 0; i < ZH_SLOTS; i++) {
            int x = ZH_X + i * SETUP_SLOT_PX;
            bool on = i == s_slot;
            uint32_t col = on ? nrgb : dim(nrgb, 55);
            int v = slot_val(nm, i);
            if (v) render_text(fb, stride, x - 3 * SETUP_SLOT_SCALE / 2, SETUP_SLOT_Y, SETUP_SLOT_SCALE, col, ZH_POOL[ZH_RUN[i].o + v - 1]);
            render_rect(fb, stride, x, SETUP_SLOT_Y + SETUP_SLOT_H + 8, SETUP_SLOT_W, 4, on ? C_TEXT : col);
            if (on) {
                chevron(fb, stride, x + SETUP_SLOT_W / 2, SETUP_SLOT_Y - SETUP_ARROW_GAP, true, C_EDGE);
                chevron(fb, stride, x + SETUP_SLOT_W / 2, SETUP_SLOT_Y + SETUP_SLOT_H + SETUP_ARROW_GAP + 4, false, C_EDGE);
            }
        }
        render_text(fb, stride, ZH_X + ZH_SLOTS * SETUP_SLOT_PX + 6, SETUP_SLOT_Y - 30, 2, C_CAPT, "上下滑动换字");   /* beside the slots, clear of their chevrons */
        render_button(fb, stride, ZH_ROLL_X, LAB_BENCH_Y, ZH_ROLL_W, LAB_BENCH_H, C_KEY, C_DIM, "换一个", 2);
        dots(fb, stride, PAGE_H - 14);
    } else if (0) {
#else
        int n = name_len(nm);
        if (s_slot > n) s_slot = n;
        for (int i = 0; i < FISH_NAME_MAX; i++) {
            int x = SETUP_SLOT_X + i * SETUP_SLOT_PX;
            bool on = i == s_slot, reach = i <= n;
            uint32_t col = on ? nrgb : reach ? dim(nrgb, 55) : C_DIM;
            int v = slot_val(nm, i);
            if (v) { char ch[2] = { (char)('A' + v - 1), 0 }; render_text(fb, stride, x, SETUP_SLOT_Y, SETUP_SLOT_SCALE, col, ch); }
''')
# the rest of upstream's letter wheel sits on the #else side too
rep('''            render_rect(fb, stride, x, SETUP_SLOT_Y + SETUP_SLOT_H + 8, SETUP_SLOT_W, 4,
                        on && !v && ((int)(clock * 2) & 1) ? C_TEXT : col);''',
    '''            render_rect(fb, stride, x, SETUP_SLOT_Y + SETUP_SLOT_H + 8, SETUP_SLOT_W, 4,
                        on && !v && ((int)(clock * 2) & 1) ? C_TEXT : col);''')
rep('''        dots(fb, stride, PAGE_H - 14);
    } else if (s_lab && s_page == SETUP_PG_LAB_TUBE) {''',
    '''        dots(fb, stride, PAGE_H - 14);
#endif
    } else if (s_lab && s_page == SETUP_PG_LAB_TUBE) {''')
s = s.replace('@NAMES@', NAMES_C)
open(p,'w').write(s)
# a visitor's passport keeps a Chinese name's bytes (the Surface RT's tank reads them; another firmware shows '?',
# as it would any byte of its own it cannot draw)
q = 'common/passport.c'; t = open(q).read()
OLD = "        dst[k] = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ? c : '?';"
assert t.count(OLD) == 1
open(q, 'w').write(t.replace(OLD, "        dst[k] = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || ((unsigned char)c >= 0x80 && (unsigned char)c < 0xC0) ? c : '?';"))
sys.stdout.write(subprocess.run(['git', 'diff'], capture_output=True, text=True, check=True).stdout)
