#!/usr/bin/env python3
"""Writes rt/patches/0001-pt-tiles.patch: the hooks the Surface RT's tile path needs in upstream's simulator.
Run in a clean worktree of rt/UPSTREAM_COMMIT (build/patch-src); rt/build.sh applies the patch to its build trees."""
import re, subprocess, sys
p='sim/main.c'; s=open(p).read()
def rep(a, b, cnt=1):
    global s
    assert s.count(a) == cnt, (a[:70], s.count(a))
    s = s.replace(a, b)

rep("""    printf(llm_available
           ? "LLM advisor loaded (press L to toggle rule/LLM brain)\\n"
""", """#ifdef PT_TILES
    { const char *b = getenv("PT_LLM"); if (b && llm_available) llm_active = true; }   /* (the Surface RT's tank: start with the LLM brain, where a finger cannot reach the L key) */
#endif
    printf(llm_available
           ? "LLM advisor loaded (press L to toggle rule/LLM brain)\\n"
""")
rep('#include "lib_thumbs.h"   /* (the piranha and minnow pictures: --jelly3-shot) */\n', '''#include "lib_thumbs.h"   /* (the piranha and minnow pictures: --jelly3-shot) */
#ifdef PT_TILES
#include "pt_tiles.h"   /* the Surface RT's port: a frame drawn into the compositor's buffer, only what changed (rt/) */
#endif
''')
rep('static uint16_t canvas_buf[TANK_W * TANK_H];\n', '''#ifdef PT_TILES
static uint16_t canvas_store[TANK_W * TANK_H];   /* a window of another shape draws it; else a frame buffer is the canvas (pt_t_begin) */
static uint16_t *canvas_buf = canvas_store;
#else
static uint16_t canvas_buf[TANK_W * TANK_H];
#endif
''')

i0 = s.index('static void frame_cb(void) {'); i1 = s.index('/* --selftest-temper (2026-10-29')
fn = s[i0:i1]
c0 = fn.index('    if (adv_up()) adv_render(canvas_buf, TANK_W);')
c1m = '    if (confirm_view) render_reset_prompt(canvas_buf, TANK_W, 1.0f - (SDL_GetTicks() - confirm_ms) / (float)CONFIRM_MS);   /* (0.4.2: the page of it that is up) */\n'
chain = fn[c0:fn.index(c1m) + len(c1m)]
mid = fn[fn.index('    tank.hold_light = '):c0]
assert 'sim_present' not in mid
s = s[:i0] + '''#ifdef PT_TILES
static void write_ppm(const char *path, const uint16_t *fb);
#endif

/* the frame's drawing (frame_cb's lower half, as it was): once into the frame, and - PT_TILES_CHECK=1 - a second
   time, whole, for the frame to be held against (rt/pt_tiles.h) */
static void frame_paint(uint32_t now) {
''' + chain + '''}

static void frame_cb(void) {
#ifdef PT_TILES
    if (s_canvas_flipped) { canvas_buf = pt_t_last_px ? pt_t_last_px : canvas_store; sim_flip_canvas(); }   /* (the glass turned: the buffer the frame before was drawn in) */
#else
    if (s_canvas_flipped) sim_flip_canvas();
#endif
    uint32_t now = SDL_GetTicks();
    float dt = (now - last_ms) / 1000.0f;
    last_ms = now;
    if (dt > 0.1f) dt = 0.1f;                     /* window drag pause */
#ifdef PT_TILES
    render_frame_begin();                         /* (the device's, once a frame: as the tile test's) */
    canvas_buf = pt_t_begin();                    /* a frame buffer, the scene back under its last frame's tiles */
    if (!canvas_buf) canvas_buf = canvas_store;   /* (a window of another shape: the canvas of the simulator's own) */
#endif
    if (update_mode) {                            /* the tank is "rebooting": only the update pages run */
        update_clock += dt;
        net_sim_advance(dt); update_tick(dt);
        frame_paint(now);
        int o = update_outcome();
        if (o) {
            update_mode = false; net_port_off();
            printf("update mode: %s (radio %s)\\n", o == UPD_RESTART ? "installed - the device would restart into the new image now" : "back to the tank", net_sim_radio_on() ? "ON?!" : "off");
            if (o == UPD_RESTART) notice_updated();   /* what the first boot of the new release shows */
        }
#ifdef PT_TILES
        pt_t_changed(&tank, true);                /* the update pages cover the glass */
        pt_t_end();
#endif
        sim_present();
        return;
    }
''' + mid + '''    frame_paint(now);
#ifdef PT_TILES
    pt_t_changed(&tank, PT_T_WHOLE());            /* what this frame drew, before another render begins the marks again */
    if (getenv("PT_TILES_CHECK")) pt_t_check(frame_paint, write_ppm, now, &canvas_buf);
#endif
    round_mask();
    if (sim_view_turned()) sim_flip_canvas();
#ifdef PT_TILES
    pt_t_end();
#endif
    sim_present();
}

''' + s[i1:]

rep('''    render_set_card_cache(card_buf); render_set_modal_cache(give_buf, gift_buf);
    render_set_dirty_mask(dirty_buf);

    last_ms = SDL_GetTicks();
''', '''    render_set_card_cache(card_buf); render_set_modal_cache(give_buf, gift_buf);
    render_set_dirty_mask(dirty_buf);
#ifdef PT_TILES
    { static uint32_t on; render_set_touched_mask(&on); }   /* marking on: the big screens' changed tiles, as the Tab5's (render.c THE BIG SCREENS' TOUCHED TILES) */
    pt_t_reset(&pt_win_t_bufs, NULL);                          /* the frames are drawn into the window's buffers (rt/pt_win.c) */
#endif

    last_ms = SDL_GetTicks();
''')

rep('    uint16_t *fb = tl_fb[tl_cur], *next = tl_fb[tl_cur ^ 1];\n', '''#ifdef PT_TILES
    uint16_t *fb = pt_t_begin();                 /* the Surface RT's path: one of the test's three buffers, the scene back under its last frame's tiles */
#else
    uint16_t *fb = tl_fb[tl_cur], *next = tl_fb[tl_cur ^ 1];
#endif
''')
rep('    if (ref_first) { tl_draw(tl_ref, false); render_debug_boxes(false); if (!page && tl_fb_ep[tl_cur] != ~0u) render_fb_primed(fb, tl_fb_ep[tl_cur]); }\n',
    '''#ifndef PT_TILES
    if (ref_first) { tl_draw(tl_ref, false); render_debug_boxes(false); if (!page && tl_fb_ep[tl_cur] != ~0u) render_fb_primed(fb, tl_fb_ep[tl_cur]); }
#endif
''')
m = re.search(r'^        if \(evo && !tl_everything\) \{ */\* THE REVEAL KEPT AT 2X', s, re.M); assert m
s = s[:m.start()] + '''#ifdef PT_TILES
        pt_t_changed(&tank, page || over);        /* the Surface RT's bookkeeping (rt/pt_tiles.h), under the same verdicts and the same glass check */
        pt_t_end();
    }
#else
''' + s[m.start():]
a = '    p4_tiles_flush(tl_on_glass, false, &tl_ops);\n'
rep(a, a + '#endif\n')
rep('''    if (!page && scene) render_fb_primed(next, ep);       /* (the reference render spent the priming) */
    const uint16_t *glass = tl_dsi[tl_on_glass];
''', '''#ifndef PT_TILES
    if (!page && scene) render_fb_primed(next, ep);       /* (the reference render spent the priming) */
#endif
#ifdef PT_TILES
    const uint16_t *glass = fb;                  /* the frame buffer itself: the window commits it as it stands */
#else
    const uint16_t *glass = tl_dsi[tl_on_glass];
#endif
''')
spared = re.search(r'^    if \(!everything && s_spared < 20000\) \{.*\n', s, re.M); assert spared
line = spared.group(0)
s = s[:spared.start()] + '#ifndef PT_TILES                                 /* (the Surface RT\'s path turns nothing: every buffer is drawn in) */\n' + line + '#endif\n' + s[spared.end():]
a = '    for (int i = 0; i < 2; i++) { tl_fb[i] = calloc(TANK_W * TANK_H, 2); tl_dsi[i] = calloc(TANK_W * TANK_H, 2); }\n'
rep(a, a[:-1] + ' TL_T_RESET();\n', 3)
open(p, 'w').write(s)
for f in ['sim/bigheld_test.inc', 'sim/linkpage_test.inc']:
    t = open(f).read(); assert t.count(a) == 1, f
    open(f, 'w').write(t.replace(a, a[:-1] + ' TL_T_RESET();\n'))
out = subprocess.run(['git', 'diff'], capture_output=True, text=True, check=True).stdout
open(sys.argv[1], 'w').write(out)
print(len(out.splitlines()), 'lines written')
