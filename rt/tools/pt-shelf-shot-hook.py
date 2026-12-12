#!/usr/bin/env python3
"""Puts a --pt-shelf-shot <prefix> mode into build/host-src/sim/main.c: the tank switcher's and the visitors' pages, staged
with made-up tanks (a card, THE LIBRARY and its note, REMOVE, RENAME): pictures, of states the window's own tank need not
be in. The pages as the window itself draws them are --selftest-switcher's (rt/patches/0004).
Run it on a host tree (rt/build.sh host resets the tree), then build and run from sim/."""
import sys
m = sys.argv[1] if len(sys.argv) > 1 else '/home/lei/rt-grate/pocket-tank/build/host-src/sim/main.c'
s = open(m).read()
hook = r'''static int pt_shelf_shot(const char *prefix) {
    static uint16_t fb[TANK_W * TANK_H], scene[TANK_W * TANK_H], fish[200 * 200], cast[200 * 200];
    char path[512];
    render_big_pocket_pages(true);
    tank_init(&tank, 2024); tank_new_population(&tank); progression_boot(&tank); progression_setup_done(&tank);
    for (int i = 0; i < 300; i++) tank_tick(&tank, 1.0f / 60.0f, advisor_rules);
    memset(tank.algae, 0, sizeof tank.algae); tank.night = false;
    render_set_scene_cache(scene); render_set_vignette_cache(vig_buf); render_set_card_cache(card_buf); render_set_modal_cache(give_buf, gift_buf); render_set_dirty_mask(dirty_buf);
    for (int f = 0; f < 4; f++) render_tank(&tank, fb, TANK_W);
    render_shelf_thumb(fb, fish);
    tank_init(&tank, 77); tank_new_population(&tank); progression_boot(&tank); progression_setup_done(&tank); tank.sd_balance = 900;
    render_tank(&tank, fb, TANK_W); render_tank(&tank, fb, TANK_W); render_shelf_thumb(fb, cast);
    int tw, th; render_shelf_thumb_size(&tw, &th); printf("thumb %dx%d\n", tw, th);
    #define OUT(n) do { snprintf(path, sizeof path, "%s_%s.ppm", prefix, n); write_ppm(path, fb); } while (0)
    shelf_slot_t s[8] = {
        { SHELF_NOW, "MY TANK", false, fish }, { SHELF_DORMANT, "CASTLE", false, cast }, { SHELF_PAUSED, "FRY", false, NULL },
        { SHELF_EMPTY, "", false, NULL }, { SHELF_EMPTY, "", false, NULL }, { SHELF_EMPTY, "", false, NULL }, { SHELF_EMPTY, "", false, NULL }, { SHELF_EMPTY, "", false, NULL } };
    render_shelf(fb, TANK_W, s, 1, 2); OUT("shelf");
    render_shelf_card(fb, TANK_W, &s[1], "FISH TANK", 3, -1); OUT("card");
    render_shelf(fb, TANK_W, s, 1, 2); render_shelf_card(fb, TANK_W, &s[0], "FISH TANK", 0, -1); OUT("card_now");
    library_row_t lib[2] = {
        { "FISH TANK", "FISH THAT THINK FOR THEMSELVES. FEED THEM, TEND THE TANK, WATCH THEM GROW.", fish, false, true, 300, false, false },
        { "JELLY TANK", "GLOWING JELLIES DRIFTING IN THE DARK. NOTHING TO DO BUT WATCH.", NULL, true, false, 0, false, true },
    };
    render_library_set_page(1, 2); render_library(fb, TANK_W, lib, 2, (int)tank.sd_balance, NULL); OUT("library");
    render_library_note_name("JELLY TANK"); render_library_note(fb, TANK_W); OUT("library_note");
    render_library_set_page(2, 2);
    library_row_t lib2[2] = {
        { "PIRANHAS", "A HUNGRY SHOAL IN DARK WATER. TAP TO DROP MEAT.", NULL, true, false, 500, false, true },
        { "MINNOWS", "HUNDREDS OF TINY FISH MOVING AS ONE. TAP, DRAG OR FEED.", NULL, true, false, 500, false, true },
    };
    render_library(fb, TANK_W, lib2, 2, (int)tank.sd_balance, "MORE KINDS OF TANK ARE COMING"); OUT("library2");
    render_shelf(fb, TANK_W, s, 1, 2); render_shelf_remove(fb, TANK_W, &s[1], 120, NULL, 0.5f, 3); OUT("remove");
    render_shelf(fb, TANK_W, s, 1, 2); { shelf_rename_t r; render_shelf_rename_begin(&r, "CASTLE"); render_shelf_rename(fb, TANK_W, &s[1], &r, 2, 0.5); } OUT("rename");
    render_collection_leave();
    printf("pt-shelf-shot: %s_*.ppm\n", prefix);
    return 0;
}
'''
a = 'static int fresh_shot(const char *prefix) {'
assert '--pt-shelf-shot' not in s
s = s[:s.index(a)] + hook + s[s.index(a):]
d = 'if (strcmp(argv[a], "--fresh-shot") == 0 && a + 1 < argc) return fresh_shot(argv[a + 1]);'
assert d in s
s = s.replace(d, d + '\n        if (strcmp(argv[a], "--pt-shelf-shot") == 0 && a + 1 < argc) return pt_shelf_shot(argv[a + 1]);')
open(m, 'w').write(s)
