/* pt_tiles.h - ONLY WHAT CHANGED, the Surface RT's tank (after common/p4_tiles.c).
 *
 * The simulator draws a frame over a copy of the scene: render_tank puts the
 * whole scene into the canvas, then what moves. The window took the canvas
 * into the compositor's buffer whole as well - two copies of 1.8 MB a frame,
 * two thirds of the frame's time, for a picture where 150 tiles of 920 moved.
 *
 * The home tank's display path on the big screens (common/p4_tiles.c, the
 * Tab5's) keeps two render buffers, turns only the tiles a frame changed into
 * the glass's buffers, and before a render buffer is drawn into again the
 * scene is put back where its last frame drew. This is that bookkeeping with
 * the compositor's buffers for all of them: three, drawn into in turn. A frame:
 *   pt_t_begin    the buffer for this frame, the scene back under its last
 *                 frame's tiles and under the film's changes, and primed
 *                 (render_fb_primed): render_tank skips its own scene copy
 *   ... the frame, drawn as before ...
 *   pt_t_changed  what this frame drew: the renderer's rectangles, the drift's
 *                 tiles, the overlay tiles, the film's cells - or everything
 *   pt_t_end      the buffer's tiles are its to put back when it comes round
 * A buffer two frames old is right outside its own tiles by p4_tiles.c's
 * rules: what is blended gets its ground back every frame, and a frame that is
 * "everything" makes every buffer owe the whole scene.
 *
 * --selftest-tiles holds this path against a whole render of every frame, as
 * it holds the Tab5's (the simulator is built with PT_TILES for it).
 */
#ifndef PT_TILES_H
#define PT_TILES_H

#include "pt_t_bufs.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
/* render.h, tank.h: the includer's (the simulator's main.c) */

#define PT_T_N 4                                    /* frame buffers remembered: three turn, in the window and in the test */
typedef uint8_t pt_t_mask[RENDER_TILES_Y][RENDER_TILES_X];
#define PT_T_ALL ((unsigned)RENDER_TILES_X * RENDER_TILES_Y)
#define PT_T_TILE RENDER_TILE
#define PT_T_H(ty) RENDER_TILE_H(ty)
#define FILM_REACH 6                                /* a cell's blobs sit anywhere in the cell and reach past it (p4_tiles.c) */

extern const uint8_t *render_drift_tiles(void);   /* (render.c: once a frame, the tiles its specks changed in) */
extern void render_debug_boxes(bool save);        /* (PT_TILES_CHECK: SWIM DEPTH's last-frame boxes, saved and put back: the frame's and its reference's are one) */

static const struct pt_t_bufs *pt_t_b; static void *pt_t_ud;
static pt_t_mask pt_t_held[PT_T_N];      /* each buffer: the tiles its last frame drew */
static pt_t_mask pt_t_film[PT_T_N];      /* ... and the film cells that changed in since */
static pt_t_mask pt_t_now, pt_t_drift, pt_t_ov;   /* this frame's: drawn in, by the drift alone, by an overlay too */
static unsigned pt_t_ep[PT_T_N];         /* the scene each buffer was last primed with */
static bool pt_t_full[PT_T_N];           /* ... or it owes the whole scene */
static bool pt_t_now_full;
static int pt_t_cur = -1;                /* the buffer this frame is drawn in (-1: none, the caller's own canvas) */
static uint16_t *pt_t_last_px;           /* the last frame's buffer (its px stay the window's: a canvas turned over is turned back there) */
static unsigned pt_t_frames;
static uint8_t pt_t_film_was[ALGAE_CELLS];
/* said with the frame line (PT_RT_STATS): what a frame put back and drew */
static unsigned long pt_t_s_n, pt_t_s_restored, pt_t_s_drawn, pt_t_s_whole, pt_t_s_ns;

static void pt_t_reset(const struct pt_t_bufs *b, void *ud) {
    pt_t_b = b; pt_t_ud = ud;
    memset(pt_t_held, 0, sizeof pt_t_held); memset(pt_t_film, 0, sizeof pt_t_film);
    for (int k = 0; k < PT_T_N; k++) { pt_t_ep[k] = ~0u; pt_t_full[k] = true; }
    pt_t_cur = -1; pt_t_last_px = NULL;
    pt_t_frames = 0; pt_t_now_full = true;
    memset(pt_t_film_was, 0, sizeof pt_t_film_was);
    pt_t_s_n = pt_t_s_restored = pt_t_s_drawn = pt_t_s_whole = pt_t_s_ns = 0;
}

/* the tiles wanted, as blocks: a run of tiles in a tile row, with the rows under it that hold this very run - neither
   wider nor narrower - as ONE block, no bigger than a strip of the whole frame (p4_tiles.c THE BLOCKS: a copy of a
   block costs what its px do, and a block is one call). The rows taken are cleared in `need`. */
static void pt_t_blocks(pt_t_mask need, void (*fn)(void *, int, int, int, int), void *arg) {
    for (int ty = 0; ty < RENDER_TILES_Y; ty++)
        for (int tx = 0; tx < RENDER_TILES_X; ) {
            if (!need[ty][tx]) { tx++; continue; }
            int tx1 = tx; while (tx1 + 1 < RENDER_TILES_X && need[ty][tx1 + 1]) tx1++;
            int ty1 = ty;
            for (;;) {
                int r = ty1 + 1; if (r >= RENDER_TILES_Y || (tx1 - tx + 1) * (r - ty + 1) > 128) break;
                bool same = (tx == 0 || !need[r][tx - 1]) && (tx1 == RENDER_TILES_X - 1 || !need[r][tx1 + 1]);
                for (int x = tx; x <= tx1 && same; x++) same = need[r][x];
                if (!same) break;
                ty1 = r;
            }
            for (int r = ty + 1; r <= ty1; r++) for (int x = tx; x <= tx1; x++) need[r][x] = 0;
            fn(arg, tx * PT_T_TILE, ty * PT_T_TILE, (tx1 - tx + 1) * PT_T_TILE, ty1 * PT_T_TILE + PT_T_H(ty1) - ty * PT_T_TILE);
            tx = tx1 + 1;
        }
}

struct pt_t_put { uint16_t *fb; const uint16_t *scene; };
/* the tiles a frame drew, said to the window as blocks: what the compositor has to read of the buffer
   (wlroots keeps one texture of the surface and patches it with a commit's damage, read from the buffer committed) */
static void pt_t_say_block(void *arg, int x0, int y0, int w, int h) { (void)arg; pt_t_b->damage(pt_t_ud, x0, y0, w, h); }

static void pt_t_put(void *arg, int x0, int y0, int w, int h) {
    const struct pt_t_put *p = arg;
    for (int y = y0; y < y0 + h; y++) memcpy(p->fb + (size_t)y * TANK_W + x0, p->scene + (size_t)y * TANK_W + x0, (size_t)w * 2);
    render_p4_restored(p->fb, x0, y0, w, h);      /* (the renderer is told: THE FILM KEPT) */
}

/* The frame begins: its buffer, the scene back where the buffer's last frame drew and under the film's cells that
   changed since, and primed for render_tank. NULL: no buffer of the glass's own px (the caller's canvas, the frame
   whole, the window's copy as before). */
static uint16_t *pt_t_begin(void) {
    static int check = -1;                       /* PT_TILES_CHECK: this frame is held against a whole render of it (pt_t_check) */
    if (check < 0) check = getenv("PT_TILES_CHECK") != NULL;
    if (check) render_debug_boxes(true);         /* SWIM DEPTH draws a fish among the fronds from its LAST frame's boxes: saved here, put back before the reference */
    pt_t_cur = -1; pt_t_now_full = false;
    int k = pt_t_b->acquire(pt_t_ud);
    if (k < 0 || k >= PT_T_N) return pt_t_last_px = NULL;
    pt_t_cur = k;
    uint16_t *fb = pt_t_b->px(pt_t_ud, k);
    pt_t_last_px = fb;
    struct timespec a; clock_gettime(CLOCK_MONOTONIC, &a);
    unsigned ep; const uint16_t *scene = render_scene_buf(&ep);
    unsigned restored = 0;
    if (!scene || pt_t_full[k] || pt_t_ep[k] != ep) {   /* the whole scene: a page was drawn in it, the scene was baked again, or it never held one */
        if (scene) { memcpy(fb, scene, (size_t)TANK_W * TANK_H * 2); render_p4_restored(fb, 0, 0, -1, -1); restored = PT_T_ALL; }
        else render_fb_primed(NULL, 0);               /* no scene cache: render_tank draws the frame whole itself */
        memset(pt_t_held[k], 0, sizeof pt_t_held[k]); memset(pt_t_film[k], 0, sizeof pt_t_film[k]);
    } else {
        pt_t_mask need;
        for (int ty = 0; ty < RENDER_TILES_Y; ty++) for (int tx = 0; tx < RENDER_TILES_X; tx++) {
            bool on = pt_t_held[k][ty][tx] || pt_t_film[k][ty][tx];
            need[ty][tx] = on; restored += on;
        }
        struct pt_t_put p = { fb, scene };
        pt_t_blocks(need, pt_t_put, &p);
        memset(pt_t_held[k], 0, sizeof pt_t_held[k]); memset(pt_t_film[k], 0, sizeof pt_t_film[k]);
    }
    if (scene) { render_fb_primed(fb, ep); pt_t_ep[k] = ep; } else pt_t_ep[k] = ~0u;
    pt_t_full[k] = false;
    struct timespec b; clock_gettime(CLOCK_MONOTONIC, &b);
    pt_t_s_restored += restored; pt_t_s_ns += (unsigned long)((b.tv_sec - a.tv_sec) * 1000000000ull + (unsigned long)b.tv_nsec - (unsigned long)a.tv_nsec);
    return fb;
}

static void pt_t_mark(pt_t_mask m, int x0, int y0, int x1, int y1) {   /* frame px, inclusive -> tiles */
    x0 /= PT_T_TILE; y0 /= PT_T_TILE; x1 /= PT_T_TILE; y1 /= PT_T_TILE;
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0;
    if (x1 >= RENDER_TILES_X) x1 = RENDER_TILES_X - 1;
    if (y1 >= RENDER_TILES_Y) y1 = RENDER_TILES_Y - 1;
    for (int ty = y0; ty <= y1; ty++) for (int tx = x0; tx <= x1; tx++) m[ty][tx] = 1;
}

/* What the frame drew (firmware/main.c's TANK_P4 block, p4_tiles_changed after it): read right after the frame, before
   another render_tank begins the marks again. `whole`: the frame is everything - a page over the tank, a drawing the
   tile test does not hold (PT_T_WHOLE). */
static void pt_t_changed(const tank_t *t, bool whole) {
    memset(pt_t_now, 0, sizeof pt_t_now); memset(pt_t_drift, 0, sizeof pt_t_drift); memset(pt_t_ov, 0, sizeof pt_t_ov);
    pt_t_now_full = whole;
    const uint8_t *dt = render_drift_tiles();       /* once a frame: read whatever came, or its tiles stay on the list */
    if (pt_t_cur < 0) pt_t_now_full = true;         /* drawn in a canvas of the simulator's own: nothing of it is in a buffer */
    if (pt_t_now_full) return;
    const short *xy = NULL;
    int n = render_changed_rects(&xy);
    if (n < 0) { pt_t_now_full = true; return; }    /* no list: the frame is everything */
    for (int i = 0; i < n; i++) pt_t_mark(pt_t_now, xy[i * 4], xy[i * 4 + 1], xy[i * 4 + 2], xy[i * 4 + 3]);
    /* THE DRIFT'S TILES: a tile that is only the drift's is turned like any other, but the renderer puts the scene
       back under a speck itself: it is not the next frame's restore */
    if (dt) for (int ty = 0; ty < RENDER_TILES_Y; ty++) for (int tx = 0; tx < RENDER_TILES_X; tx++)
        if (dt[ty * RENDER_TILES_X + tx] && !pt_t_now[ty][tx]) { pt_t_now[ty][tx] = 1; pt_t_drift[ty][tx] = 1; }
    const render_overlay_t *o = render_overlay();   /* what was drawn over the live tank after render_tank */
    if (o) for (int ty = 0; ty < RENDER_TILES_Y; ty++) for (int tx = 0; tx < RENDER_TILES_X; tx++)
        if (o->drawn[ty][tx]) { pt_t_now[ty][tx] = 1; pt_t_ov[ty][tx] = 1; }
    /* THE FILM: a cell that grew or was wiped is a change, and reaches every buffer's restore (p4_tiles_algae) */
    for (int i = 0; i < ALGAE_CELLS; i++) {
        int x0 = (i % ALGAE_COLS) * ALGAE_CELL - FILM_REACH, y0 = (i / ALGAE_COLS) * ALGAE_CELL - FILM_REACH;
        if (pt_t_film_was[i] == t->algae[i]) continue;
        pt_t_film_was[i] = t->algae[i];
        pt_t_mark(pt_t_now, x0, y0, x0 + ALGAE_CELL - 1 + 2 * FILM_REACH, y0 + ALGAE_CELL - 1 + 2 * FILM_REACH);
        for (int k = 0; k < PT_T_N; k++) pt_t_mark(pt_t_film[k], x0, y0, x0 + ALGAE_CELL - 1 + 2 * FILM_REACH, y0 + ALGAE_CELL - 1 + 2 * FILM_REACH);
    }
}

/* the frame line's tile half, every 300 frames with PT_RT_STATS: a frame's put back (its time, its tiles), its tiles drawn */
static bool pt_t_said(void) {
    if (++pt_t_s_n < 300 || !getenv("PT_RT_STATS")) return false;
    fprintf(stderr, "pt-tiles: %lu frames | put back %.2f ms, %.1f tiles; drawn %.1f tiles | %lu whole\n",
            pt_t_s_n, pt_t_s_ns / 1e6 / pt_t_s_n, (double)pt_t_s_restored / pt_t_s_n, (double)pt_t_s_drawn / pt_t_s_n, pt_t_s_whole);
    pt_t_s_n = pt_t_s_restored = pt_t_s_drawn = pt_t_s_whole = pt_t_s_ns = 0;
    return true;
}

static void pt_t_end(void) {
    if (pt_t_cur >= 0 && !pt_t_now_full) {
        unsigned drawn = 0;
        for (int ty = 0; ty < RENDER_TILES_Y; ty++) for (int tx = 0; tx < RENDER_TILES_X; tx++) {
            drawn += pt_t_now[ty][tx];
            pt_t_held[pt_t_cur][ty][tx] = pt_t_now[ty][tx] && !(pt_t_drift[ty][tx] && !pt_t_ov[ty][tx]);
        }
        pt_t_s_drawn += drawn;
        if (pt_t_b->damage) pt_t_blocks(pt_t_now, pt_t_say_block, NULL);   /* the frame's tiles: all that is new in this buffer */
    } else if (pt_t_b->damage) pt_t_b->damage(pt_t_ud, 0, 0, -1, -1);
    if (pt_t_now_full) {                            /* every buffer owes the whole scene when the tank is back */
        for (int k = 0; k < PT_T_N; k++) { pt_t_full[k] = true; pt_t_ep[k] = ~0u; }
        pt_t_s_whole++;
    }
    pt_t_cur = -1; pt_t_frames++;
    pt_t_said();
}

/* The frames that are everything, by rule: the simulator's own pages in firmware's p4_whole (p4_other: the placement
   page's live piece, the battery page, the reset prompt, the GIVE modal and the gift card, SELECTIVE BREEDING's card).
   The battery pill, a card, a notice, the toast and the tool chip are overlay tiles, as on the Tab5. */
#define PT_T_WHOLE() (adv_up() || setup_lab_black() || setup_evo_black() || setup_is_about() || milestones_view || settings_view || \
                      updates_view || shop_view || setup_active() || confirm_view || battery_view || sim_view_turned() || \
                      shelf_view || s_shelf_want || coll_view ||   /* MY TANKS and VISITORS (rt/patches/0004): a page copied whole */ \
                      render_give_modal_step(&tank) != RENDER_GM_OFF || render_gift_up(&tank) || tank.tool == TOOL_BREED || \
                      render_overlay_tainted())

/* PT_TILES_CHECK=1 (a run by hand, on the device too): every frame is drawn a second time, whole, into a buffer of its
   own, and the frame buffer held against it as --selftest-tiles holds the Tab5's path. Called between pt_t_changed and
   pt_t_end: the frame's own lists are read by then, and the second draw spends the priming, which the next frame sets
   again. `paint` draws the frame into canvas px; `dump` writes one as a PPM. */
extern void render_debug_boxes(bool save);
extern void render_debug_p4_dep_tiles(bool on);
extern void render_debug_page_whole(bool on);
static uint16_t *pt_t_ref;
static unsigned long pt_t_bad_said;
static void pt_t_check(void (*paint)(uint32_t), void (*dump)(const char *, const uint16_t *), uint32_t now, uint16_t **canvas) {
    if (!pt_t_ref) pt_t_ref = malloc((size_t)TANK_W * TANK_H * 2);
    if (!pt_t_ref) return;
    uint16_t *glass = *canvas;                  /* the frame as drawn */
    render_debug_boxes(false); render_debug_p4_dep_tiles(false); render_debug_page_whole(true);
    *canvas = pt_t_ref; paint(now); *canvas = glass;
    render_debug_page_whole(false); render_debug_p4_dep_tiles(true);
    long bad = 0; int bx = -1, by = -1;
    for (int i = 0; i < TANK_W * TANK_H; i++) if (glass[i] != pt_t_ref[i]) { if (!bad) { bx = i % TANK_W; by = i / TANK_W; } bad++; }
    if (!bad) return;
    if (pt_t_bad_said++ < 40) fprintf(stderr, "pt-tiles: FAIL at frame %u: %ld px of the frame buffer are not the frame's, the first at (%d, %d), tile (%d, %d)%s\n",
                                       pt_t_frames, bad, bx, by, bx / RENDER_TILE, by / RENDER_TILE, pt_t_now_full ? " (a whole frame)" : "");
    if (pt_t_bad_said == 1 && dump) { dump("/tmp/pocket-tank-tiles-glass.ppm", glass); dump("/tmp/pocket-tank-tiles-frame.ppm", pt_t_ref); }
    if (pt_t_bad_said == 1) {                       /* where the first wrong px stands: the scene, each buffer, the masks */
        unsigned ep; const uint16_t *scene = render_scene_buf(&ep);
        for (int i = 0, said = 0; i < TANK_W * TANK_H && said < 6; i++) if (glass[i] != pt_t_ref[i]) {
            int x = i % TANK_W, y = i / TANK_W, tx = x / PT_T_TILE, ty = y / PT_T_TILE;
            fprintf(stderr, "pt-tiles:   (%d, %d) glass %04x ref %04x scene %04x", x, y, glass[i], pt_t_ref[i], scene ? scene[i] : 0);
            for (int k = 0; k < PT_T_N; k++) { const uint16_t *p = k == pt_t_cur ? glass : pt_t_b->px(pt_t_ud, k); fprintf(stderr, " | buf%d %04x held %d film %d%s", k, p ? p[i] : 0, pt_t_held[k][ty][tx], pt_t_film[k][ty][tx], k == pt_t_cur ? " (this)" : ""); }
            fprintf(stderr, " | now %d drift %d ov %d, in buffer %d, frame %u\n", pt_t_now[ty][tx], pt_t_drift[ty][tx], pt_t_ov[ty][tx], pt_t_cur, pt_t_frames);
            said++;
        }
    }
}
extern const struct pt_t_bufs pt_win_t_bufs;    /* the window's buffers (rt/pt_win.c) */

/* ---- the simulator's tests (tl_frame's buffers under PT_TILES): three, drawn into in turn, as the window's are ---- */
static uint16_t *tl_t_px[3];
static int tl_t_acquire(void *ud) { (void)ud; return (int)(pt_t_frames % 3); }
static uint16_t *tl_t_get(void *ud, int i) { (void)ud; return tl_t_px[i]; }
static const struct pt_t_bufs tl_t_bufs = { tl_t_acquire, tl_t_get, NULL };
#ifdef PT_TILES
#define TL_T_RESET() do { for (int i_ = 0; i_ < 3; i_++) tl_t_px[i_] = calloc(TANK_W * TANK_H, 2); pt_t_reset(&tl_t_bufs, NULL); } while (0)
#else
#define TL_T_RESET() do { } while (0)
#endif

#endif
