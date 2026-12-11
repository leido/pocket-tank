#!/usr/bin/env python3
"""Puts a --zh-name-shot <prefix> mode into build/host-src/sim/main.c (the tree is upstream's, reset by rt/build.sh).
Renders the fish RENAME page five times: the preset name, a Chinese one, after 换一个, after two slot picks."""
import sys
m = sys.argv[1] if len(sys.argv) > 1 else '/home/lei/rt-grate/pocket-tank/build/host-src/sim/main.c'
s = open(m).read()
hook = r'''static int zh_name_shot(const char *prefix) {
    #define ZX 165
    tank_init(&tank, 2026); tank_new_population(&tank);
    for (int i = 0; i < 600; i++) tank_tick(&tank, 1.0f / 60.0f, advisor_rules);
    memset(tank.algae, 0, sizeof tank.algae); tank.night = false;
    setup_cancel(&tank); progression_setup_done(&tank);
    static uint16_t fb[TANK_W * TANK_H], scene[TANK_W * TANK_H];
    render_set_scene_cache(scene); render_set_vignette_cache(vig_buf); render_set_card_cache(card_buf);
    render_set_modal_cache(give_buf, gift_buf); render_set_dirty_mask(dirty_buf);
    char path[512];
    for (int k = 0; k < 5; k++) {
        int id = -9;
        if (k == 0) setup_begin_rename(&tank, 0);
        if (k == 1) { setup_cancel(&tank); tank_set_name(&tank, 0, "\x80\x91\xb0"); setup_begin_rename(&tank, 0); }
        if (k == 2) { id = setup_hit(PG_X(149), PG_Y(321)); setup_activate(&tank, id); }
        if (k == 3) { id = setup_hit(PG_X(ZX + 15), PG_Y(175)); setup_activate(&tank, id); setup_touch(&tank, PG_X(ZX + 15), PG_Y(190), true); setup_touch(&tank, PG_X(ZX + 15), PG_Y(150), true); setup_touch(&tank, PG_X(ZX + 15), PG_Y(150), false); }
        if (k == 4) { id = setup_hit(PG_X(ZX + 44 + 15), PG_Y(175)); setup_activate(&tank, id); setup_touch(&tank, PG_X(ZX + 59), PG_Y(150), true); setup_touch(&tank, PG_X(ZX + 59), PG_Y(195), true); setup_touch(&tank, PG_X(ZX + 59), PG_Y(195), false); }
        render_tank(&tank, fb, TANK_W); render_setup(&tank, fb, TANK_W, k * 0.3);
        snprintf(path, sizeof path, "%s_zhname%d.ppm", prefix, k); write_ppm(path, fb);
        printf("zhname %d: id %d, name bytes", k, id); for (int c = 0; c < 8; c++) printf(" %02x", (unsigned char)tank.fish[0].name[c]); printf("\n");
    }
    return 0;
}
'''
hook2 = r'''static int zh_keeper_shot(const char *prefix) {
    static uint16_t fb[TANK_W * TANK_H], scene[TANK_W * TANK_H];
    char path[512];
    tank_init(&tank, 2026); tank_new_population(&tank);
    tank_set_name(&tank, 0, "\x80\x91\xb0"); tank_set_name(&tank, 1, "\x81\xb1\xb0");
    for (int i = 0; i < 2 * 60; i++) tank_tick(&tank, 1.0f / 60.0f, advisor_rules);
    render_set_scene_cache(scene); render_set_vignette_cache(vig_buf); render_set_card_cache(card_buf); render_set_modal_cache(give_buf, gift_buf); render_set_dirty_mask(dirty_buf);
    render_tank(&tank, fb, TANK_W); render_milestones(&tank, fb, TANK_W);
    snprintf(path, sizeof path, "%s_zhkeeper.ppm", prefix); write_ppm(path, fb);
    printf("zh-keeper: %s_zhkeeper.ppm\n", prefix);
    return 0;
}
'''
a = s.index('static int fresh_shot(const char *prefix) {'); s = s[:a] + hook + s[a:]
a = s.index('static int fresh_shot(const char *prefix) {'); s = s[:a] + hook2 + s[a:]
d = 'if (strcmp(argv[a], "--fresh-shot") == 0 && a + 1 < argc) return fresh_shot(argv[a + 1]);'
s = s.replace(d, d + '\n        if (strcmp(argv[a], "--zh-keeper-shot") == 0 && a + 1 < argc) return zh_keeper_shot(argv[a + 1]);')
d = 'if (strcmp(argv[a], "--fresh-shot") == 0 && a + 1 < argc) return fresh_shot(argv[a + 1]);'
assert d in s; s = s.replace(d, d + '\n        if (strcmp(argv[a], "--zh-name-shot") == 0 && a + 1 < argc) return zh_name_shot(argv[a + 1]);')
open(m, 'w').write(s)
