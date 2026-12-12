#!/usr/bin/env python3
"""Writes rt/patches/0004-tank-switcher.patch: MY TANKS (the tank switcher), THE LIBRARY and the VISITORS page in the
simulator's window. Run in a clean worktree of rt/UPSTREAM_COMMIT (build/patch-src), after 0001-pt-tiles.patch is
applied and staged there (it anchors on lines that patch adds): git apply, git add, then this, and git diff is
the patch (the index holds the tree with 0001).

The window's keeper page has the rail's TANKS and VISITORS, and upstream's simulator never answered them (the pages,
the shelf and the swap are common code the firmware's main.c drives). This is that driving, as firmware/main/main.c
does it for the big screens (TANK_P4): the page drawn once and copied, the taps, the card, REMOVE, RENAME, MOVE, THE
LIBRARY's rows (NEW TANK; the other tanks are NOT YET on this glass, as on the big screens), and SWAP IN, which saves,
moves the tanks and restarts the program. PT_SWITCHER=0 in the environment leaves the shelf asleep at boot.
With it comes --selftest-switcher <prefix>: the whole of it on a scratch save, and the pages as pictures."""
import os, subprocess, sys
here = os.path.dirname(os.path.abspath(__file__))   # the two pieces of C beside this script; the worktree is the working directory
p = 'sim/main.c'; s = open(p).read()
def rep(a, b, cnt=1):
    global s
    assert s.count(a) == cnt, (a[:80], s.count(a))
    s = s.replace(a, b)

BLOCK = open(os.path.join(here, 'switcher-block.inc'), encoding='utf-8').read()


TEST = open(os.path.join(here, 'switcher-selftest.inc'), encoding='utf-8').read()


rep(r'''#include "pt_tiles.h"''', r'''#include "lib_thumbs.h"              /* THE LIBRARY's pictures of the piranha tank and the minnows (baked) */
#include "pt_tiles.h"''')

# the page's words in Chinese where the port's dictionary cannot reach them (a line the page wraps word by word)
rep(r'''static int  selected_fish = -1;      /* click a fish for its stat card */
''', r'''static int  selected_fish = -1;      /* click a fish for its stat card */
/* the Surface RT's tank draws in Chinese (rt/pt_i18n.h): a line the page wraps word by word is passed whole, in both */
static const char *pt_line(const char *en, const char *zh) { const char *l = getenv("PT_LANG"); return l && !strcmp(l, "en") ? en : zh; }
#define PT_LINE(en, zh) pt_line(en, zh)
/* the shelf was read at boot (PT_SWITCHER=0: asleep, and MY TANKS answers nothing, as the window never did) */
static bool g_switcher;
''')

rep(r'''static void frame_paint(uint32_t now) {
''', BLOCK + r'''
static void frame_paint(uint32_t now) {
''')

rep(r'''    tank.hold_light = (setup_active() && !setup_is_about()) || confirm_view;   /* no lights-out mid-name (MORE's pages: no hold, as the keeper page) */
    tank.ui_cover = tank.hold_light || milestones_view || settings_view || shop_view || battery_view || updates_view || adv_up();   /* a fry's spawning waits */
''', r'''    tank.hold_light = (setup_active() && !setup_is_about()) || confirm_view;   /* no lights-out mid-name (MORE's pages: no hold, as the keeper page) */
    tank.ui_cover = tank.hold_light || milestones_view || settings_view || shop_view || battery_view || updates_view || adv_up()
                    || shelf_view || s_shelf_want || coll_view;   /* a fry's spawning waits */
''')

rep(r'''    else if (milestones_view) render_milestones(&tank, canvas_buf, TANK_W);
''', r'''    else if (s_shelf_want || shelf_view) {             /* MY TANKS: on the frame it opens, the bare tank is the NOW slot's picture */
        if (s_shelf_want) { render_tank(&tank, canvas_buf, TANK_W); sim_shelf_snapshot(canvas_buf); }
        sim_shelf_render(canvas_buf);
    }
    else if (coll_view) render_collection(&tank, canvas_buf, TANK_W);   /* the VISITORS page */
    else if (milestones_view) render_milestones(&tank, canvas_buf, TANK_W);
''')

rep(r'''        bool modal = confirm_view || setup_up || settings_view || shop_view || battery_view || updates_view || adv_up();
''', r'''        if (sim_shelf_poll(mpress, (float)mx, (float)my, press_ms)) press_spent = true;   /* MY TANKS: REMOVE done, a tank lifted (its lift is no tap) */
        bool modal = confirm_view || setup_up || settings_view || shop_view || battery_view || updates_view || adv_up() || shelf_view || s_shelf_want || coll_view;
''')

rep(r'''            else if (settings_view || updates_view || ms_back || adv_up()) ms_back = false;''',
    r'''            else if (shelf_view) {                         /* MY TANKS: the shelf, a card, THE LIBRARY (RENAME's keyboard and REMOVE's panel take the finger, not taps) */
                if (!s_sh_ren && !s_sh_rm && (mx - press_x) * (mx - press_x) + (my - press_y) * (my - press_y) < 24 * 24) sim_shelf_tap((float)press_x, (float)press_y, press_ms, now_ms);
            }
            else if (coll_view) {                           /* the VISITORS page */
                if ((mx - press_x) * (mx - press_x) + (my - press_y) * (my - press_y) < 24 * 24) sim_collection_tap((float)press_x, (float)press_y);
            }
            else if (settings_view || updates_view || ms_back || adv_up()) ms_back = false;''')

rep(r'''            else if (r == SET_TAP_TO_KEEPER || r == SET_TAP_TO_VISITORS || r == SET_TAP_TO_TANKS) { settings_view = false; milestones_view = true; ms_back = true; }''',
    r'''            else if (r == SET_TAP_TO_VISITORS) { settings_view = false; ms_back = true; sim_collection_open(); }
            else if (r == SET_TAP_TO_TANKS) { settings_view = false; ms_back = true; sim_shelf_open(false); }   /* (the wide page's rail: main.c opens it) */
            else if (r == SET_TAP_TO_KEEPER) { settings_view = false; milestones_view = true; ms_back = true; }''')

rep(r'''                else if (r == SHOP_TAP_TO_VISITORS || r == SHOP_TAP_TO_TANKS) { shop_view = false; render_shop_leave(); milestones_view = true; }   /* (not in this window: the keeper page) */''',
    r'''                else if (r == SHOP_TAP_TO_VISITORS) { shop_view = false; render_shop_leave(); sim_collection_open(); }
                else if (r == SHOP_TAP_TO_TANKS) { shop_view = false; render_shop_leave(); sim_shelf_open(false); }   /* (the wide page's rail: main.c opens it) */''')

rep(r'''                else if (r == MS_TAP_CLOSE || r == MS_TAP_SETTINGS || r == MS_TAP_SHOP) {
                    milestones_view = false; settings_view = r == MS_TAP_SETTINGS; shop_view = r == MS_TAP_SHOP;''',
    r'''                else if (r == MS_TAP_TANKS) {                    /* the foot's shelf: MY TANKS, from the keeper page (0.4; the device: BOOT twice) */
                    milestones_view = false; selected_fish = -1;
                    progression_ack_milestones(&tank); render_milestones_leave();
                    sim_shelf_open(true);
                }
                else if (r == MS_TAP_VISITORS) {               /* the foot's VISITORS */
                    milestones_view = false; selected_fish = -1;
                    progression_ack_milestones(&tank); render_milestones_leave();
                    sim_collection_open();
                }
                else if (r == MS_TAP_CLOSE || r == MS_TAP_SETTINGS || r == MS_TAP_SHOP) {
                    milestones_view = false; settings_view = r == MS_TAP_SETTINGS; shop_view = r == MS_TAP_SHOP;''')

rep(r'''    tank_entropy = sim_entropy;                       /* fish and tank IDs: the OS (the selftests keep the seeded mix) */
''', r'''    s_exec_argv = argv;                               /* MY TANKS: a SWAP IN restarts the program with the same words */
    tank_entropy = sim_entropy;                       /* fish and tank IDs: the OS (the selftests keep the seeded mix) */
''')

rep(r'''    progression_boot(&tank);               /* restore, or a new random pair */
    if (creator) {''', r'''    g_switcher = !(getenv("PT_SWITCHER") && !strcmp(getenv("PT_SWITCHER"), "0")) && !forms && !creator;
    if (g_switcher) {                                  /* the shelf before the tank (it finishes a swap cut short: firmware main.c's order) */
        collection_set_more(calloc(1, collection_more_size()));   /* the visitor book's pages, read back from the store */
        shelf_boot(clock_port_now_unix());
    }
    progression_boot(&tank);               /* restore, or a new random pair */
    if (creator) {''')

# the pages of this glass in the test (not the pocket ones the other suites were written for)
rep(r'''                                       && strcmp(argv[a], "--selftest-home-wifi")) render_big_pocket_pages(true);''',
    r'''                                       && strcmp(argv[a], "--selftest-home-wifi") && strcmp(argv[a], "--selftest-switcher")) render_big_pocket_pages(true);''')

rep(r'''static int fresh_shot(const char *prefix) {''', TEST + r'''
static int fresh_shot(const char *prefix) {''')
rep(r'''        if (strcmp(argv[a], "--fresh-shot") == 0 && a + 1 < argc) return fresh_shot(argv[a + 1]);''',
    r'''        if (strcmp(argv[a], "--selftest-switcher") == 0 && a + 1 < argc) return selftest_switcher(argv[a + 1]);
        if (strcmp(argv[a], "--selftest-switcher-boot") == 0) return selftest_switcher_boot();
        if (strcmp(argv[a], "--fresh-shot") == 0 && a + 1 < argc) return fresh_shot(argv[a + 1]);''')

open(p, 'w').write(s)
sys.stdout.write(subprocess.run(['git', 'diff'], capture_output=True, text=True, check=True).stdout)
