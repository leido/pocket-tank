
/* ---- MY TANKS, THE LIBRARY and the VISITORS page, in the window (the Surface RT's port, rt/README.md) ----
 * The pages, the shelf and the swap are common code; what the window lacked is what firmware/main/main.c does around
 * them. As there on the big screens (TANK_P4): the page is drawn once and copied each frame (the wood's grain is per
 * pixel), the card is the right pane, SWAP IN saves, moves the tanks and restarts the program. The touch lock is the
 * boards' own (a padlock with no touch to lock here: nothing). PT_SWITCHER=0 at boot leaves the shelf asleep. */
#include <errno.h>
#include <unistd.h>
static bool shelf_view;                        /* MY TANKS is up (pt_tiles.h's PT_T_WHOLE reads it) */
static bool s_shelf_want;                      /* it opens on the next frame: the tank's snapshot first */
static bool coll_view;                         /* the VISITORS page is up */
static int  s_sh_page, s_sh_card = -1;         /* the page shown; the tank whose card is up (-1 none, SH_CARD_GLASS the tank on the glass) */
#define SH_CARD_GLASS (-10)
static bool s_sh_lib;                          /* THE LIBRARY instead of the shelves */
static int  s_lib_pg;                          /* its page (0: the fish tank and the jelly tank, 1: the piranhas and the minnows) */
static bool s_sh_note; static const char *s_note_name;   /* a locked row's note, and whose */
static bool s_sh_ren; static shelf_rename_t s_shr; static const uint16_t *s_shr_thumb;
static bool s_sh_rm; static int s_rm_refund, s_rm_n[3]; static float s_rm_hold;
static uint32_t s_rm_t0; static bool s_rm_down; static int s_rm_press;
static open_wait_t s_lib_wait, s_card_wait, s_rm_wait;
static int s_swap_i = -1; static uint32_t s_swap_t0; static bool s_swap_go;
static bool s_sh_moving; static int s_mv_pos;
static uint32_t s_hold_t0; static float s_hold_x, s_hold_y; static bool s_hold_down;
static bool s_shelf_from_ms;                   /* opened from the keeper page: closing it goes back there */
static uint16_t *s_shelf_page; static bool s_shelf_baked;
static uint16_t *s_sh_thumbs, *s_shelf_thumb;
static uint32_t sim_entropy(void);
static char **s_exec_argv;
static void sim_collection_close(void);

static int sh_pages(void) {
    int top = shelf_now()->pos;
    for (int i = 0; i < shelf_count(); i++) if (shelf_get(i)->pos > top) top = shelf_get(i)->pos;
    int p = (top + 2 + 7) / 8;
    return p > SHELF_POS_MAX / 8 ? SHELF_POS_MAX / 8 : p;
}
static int sh_price(void) { return shelf_count_type(0) > 0 ? SHELF_NEW_PRICE : 0; }   /* the first of a kind free, another 300 */
static const shelf_tank_t *sh_card_tank(void) { return s_sh_card == SH_CARD_GLASS ? shelf_now() : shelf_get(s_sh_card); }
static int sh_card_index(void) { return s_sh_card == SH_CARD_GLASS ? -1 : s_sh_card; }   /* (shelf_rename's: -1 = the tank on the glass) */
static void sh_mem_free(void) {
    free(s_shelf_page); s_shelf_page = NULL; free(s_sh_thumbs); s_sh_thumbs = NULL; free(s_shelf_thumb); s_shelf_thumb = NULL;
    render_shelf_free(); s_shelf_baked = false;
}
static void sim_shelf_close(void) {
    sh_mem_free();
    s_sh_card = -1; s_sh_lib = false; s_sh_ren = false; s_sh_rm = false; s_sh_moving = false; s_sh_note = false; s_note_name = NULL;
    s_swap_i = -1; s_swap_go = false; shelf_view = false; s_shelf_want = false;
    if (s_shelf_from_ms) { s_shelf_from_ms = false; milestones_view = true; }   /* back to the keeper page it came from */
}
static void sim_shelf_open(bool from_keeper) {
    if (!g_switcher || shelf_view || s_shelf_want) return;
    if (setup_active() || confirm_view) return;       /* not over a naming / placement page or the reset prompt */
    if (shop_view) { shop_view = false; render_shop_leave(); }
    if (settings_view) { settings_view = false; render_settings_home(); }
    milestones_view = false; selected_fish = -1; battery_view = false; sim_collection_close();
    s_shelf_want = true; s_sh_page = shelf_now()->pos / 8; s_sh_card = SH_CARD_GLASS; s_sh_lib = false; s_shelf_from_ms = from_keeper;
    s_sh_ren = s_sh_rm = s_sh_moving = s_sh_note = false; s_lib_pg = 0; s_swap_i = -1; s_swap_go = false; s_shelf_baked = false;
    printf("MY TANKS: opened (%d on the shelf)\n", shelf_count());
}
static void sim_collection_open(void) {
    if (shelf_view || s_shelf_want) return;
    if (shop_view) { shop_view = false; render_shop_leave(); }
    if (settings_view) { settings_view = false; render_settings_home(); }
    milestones_view = false; selected_fish = -1; battery_view = false;
    render_collection_leave(); coll_view = true;
    printf("VISITORS: opened (%d collected)\n", collection_count());
}
static void sim_collection_close(void) { if (coll_view) { coll_view = false; render_collection_leave(); } }
/* the tank on the glass, as the NOW slot shows it: the bare tank frame it opened on, made small */
static void sim_shelf_snapshot(const uint16_t *frame) {
    int tw, th; render_shelf_thumb_size(&tw, &th);
    if (!s_shelf_thumb) s_shelf_thumb = malloc((size_t)tw * th * 2);
    if (s_shelf_thumb) render_shelf_thumb(frame, s_shelf_thumb);
    s_shelf_want = false; shelf_view = true; s_shelf_baked = false;
}
static void sim_shelf_render(uint16_t *fb) {
    int tw, th; render_shelf_thumb_size(&tw, &th);
    float swap_t = s_swap_i >= 0 ? (SDL_GetTicks() - s_swap_t0) / 1000.0f : -1;
    if (swap_t >= 0) { s_shelf_baked = false; render_shelf_card_swapping(swap_t); }   /* (the card again: its button pulses) */
    if (!s_shelf_page) s_shelf_page = malloc((size_t)TANK_W * TANK_H * 2);
    if (!s_sh_thumbs) s_sh_thumbs = malloc((size_t)tw * th * 2 * 8);
    if (!s_shelf_page || !s_sh_thumbs) return;
    if (!s_shelf_baked) {
        if (s_sh_lib) {
            render_library_set_page(s_lib_pg + 1, 2);
            if (s_lib_pg == 1) {                         /* THE PIRANHA TANK and THE MINNOWS: not on this glass (0.4.4, the big screens) */
                uint16_t *pt = s_sh_thumbs, *mt = s_sh_thumbs + (size_t)tw * th;
                const bool pic_p = lib_thumb(LIB_THUMB_PIRANHA, pt, tw, th), pic_m = lib_thumb(LIB_THUMB_MINNOWS, mt, tw, th);
                library_row_t r[2] = {
                    { "PIRANHAS", PT_LINE("A HUNGRY SHOAL IN DARK WATER. TAP TO DROP MEAT.", "暗水里饥饿的鱼群，点一下投肉。"), pic_p ? pt : NULL, true, false, 0, false, true },
                    { "MINNOWS", PT_LINE("HUNDREDS OF TINY FISH MOVING AS ONE. TAP, DRAG OR FEED.", "上百条小鱼同游，点、拖或喂食。"), pic_m ? mt : NULL, true, false, 0, false, true } };
                render_library(s_shelf_page, TANK_W, r, 2, (int)tank.sd_balance, "MORE KINDS OF TANK ARE COMING");
            } else {
                library_row_t r[2] = {                   /* the fish tank (NEW TANK), and THE JELLY TANK: shown, not open here */
                    { "FISH TANK", PT_LINE("FISH THAT THINK FOR THEMSELVES. FEED THEM, TEND THE TANK, WATCH THEM GROW.", "每条鱼都有自己的想法。喂它们，看它们长大。"),
                      s_shelf_thumb, false, true, sh_price(), false, false },
                    { "JELLY TANK", PT_LINE("GLOWING JELLIES DRIFTING IN THE DARK. NOTHING TO DO BUT WATCH.", "黑暗中飘着发光的水母，静静看着就好。"),
                      NULL, true, false, 0, false, true } };
                render_library(s_shelf_page, TANK_W, r, 2, (int)tank.sd_balance, "MORE KINDS OF TANK ARE COMING");
            }
            if (s_sh_note) { render_library_note_name(s_note_name); render_library_note(s_shelf_page, TANK_W); render_library_note_name(NULL); }
        } else {
            shelf_slot_t sl[8]; const uint16_t *card_thumb = NULL;
            for (int j = 0; j < 8; j++) {
                int pos = s_sh_page * 8 + j, at = shelf_at_pos(pos);
                if (at == -1) sl[j] = (shelf_slot_t){ SHELF_NOW, shelf_now()->name, SHELF_TYPE_EXPERIMENTAL(shelf_now()->type), s_shelf_thumb };
                else if (at < 0) sl[j] = (shelf_slot_t){ SHELF_EMPTY, "", false, NULL };
                else {
                    const shelf_tank_t *t = shelf_get(at);
                    uint16_t *buf = s_sh_thumbs + (size_t)j * tw * th;
                    sl[j] = (shelf_slot_t){ t->time_mode == SHELF_TIME_PAUSED ? SHELF_PAUSED : SHELF_DORMANT, t->name, SHELF_TYPE_EXPERIMENTAL(t->type),
                                            shelf_thumb(at, buf, (size_t)tw * th) ? buf : NULL };
                    if (at == s_sh_card) card_thumb = sl[j].thumb;
                }
            }
            render_shelf_set_touch_lock(false);
            if (s_sh_moving) {                           /* MOVE: the tank in hand lifted, if it is on this page */
                int at = shelf_at_pos(s_mv_pos); const shelf_tank_t *mt = at == -1 ? shelf_now() : shelf_get(at);
                render_shelf_set_move(true, s_mv_pos / 8 == s_sh_page ? s_mv_pos % 8 : -1, mt ? mt->name : "");
            } else render_shelf_set_move(false, -1, NULL);
            {   int sel = -1;                            /* the place whose card is open wears a frame */
                for (int j = 0; j < 8; j++) { int at = shelf_at_pos(s_sh_page * 8 + j); if ((at == -1 && s_sh_card == SH_CARD_GLASS) || (at >= 0 && at == s_sh_card)) sel = j; }
                render_big_shelf_state(sel, shelf_now()->type == SHELF_TYPE_FISH); }
            render_shelf(s_shelf_page, TANK_W, sl, s_sh_page + 1, sh_pages());
            const shelf_tank_t *t = sh_card_tank();
            render_shelf_set_jelly(NULL); render_shelf_set_xt(NULL);
            if (s_sh_card == SH_CARD_GLASS) card_thumb = s_shelf_thumb;
            if (t && s_sh_ren) { s_shr_thumb = card_thumb; render_shelf_rename(s_shelf_page, TANK_W, NULL, &s_shr, 1, 0); }   /* (the backdrop; the keyboard each frame) */
            else if (t && s_sh_rm) { s_shr_thumb = card_thumb; render_shelf_remove(s_shelf_page, TANK_W, NULL, 0, NULL, 0, 1); }   /* (REMOVE: the backdrop) */
            else if (t && s_sh_card == SH_CARD_GLASS) {  /* the tank on the glass: its name, RENAME */
                shelf_slot_t cs = { SHELF_NOW, t->name, false, card_thumb };
                render_shelf_card(s_shelf_page, TANK_W, &cs, "FISH TANK", 0, -1);
            } else if (t) {
                shelf_slot_t cs = { t->time_mode == SHELF_TIME_PAUSED ? SHELF_PAUSED : SHELF_DORMANT, t->name, false, card_thumb };
                int64_t now = clock_port_now_unix(), d = now > t->shelved_unix ? (now - t->shelved_unix) / 86400 : 0;
                render_shelf_card(s_shelf_page, TANK_W, &cs, t->save_len ? "FISH TANK" : "FISH TANK - NEW", (int)d, -1);
            }
        }
        s_shelf_baked = true;
    }
    render_shelf_card_swapping(-1);
    memcpy(fb, s_shelf_page, (size_t)TANK_W * TANK_H * 2);
    if (swap_t > SWAP_PULSE_S + SWAP_FADE_S) { memset(fb, 0, (size_t)TANK_W * TANK_H * 2); s_swap_go = true; }   /* dark: the swap after this frame is out */
    else if (swap_t > SWAP_PULSE_S) render_fade(fb, TANK_W, (int)(256 * (1 - (swap_t - SWAP_PULSE_S) / SWAP_FADE_S)));
    if (s_sh_rm && !s_sh_lib && sh_card_tank()) {    /* REMOVE: the panel, every frame (the hold fills) */
        shelf_slot_t cs = { SHELF_DORMANT, sh_card_tank()->name, false, s_shr_thumb };
        render_shelf_remove(fb, TANK_W, &cs, s_rm_refund, s_rm_n, s_rm_hold, 2);
    }
    if (s_sh_ren && !s_sh_lib) {                      /* a tank's RENAME: the keyboard over the backdrop, every frame */
        shelf_slot_t cs = { SHELF_DORMANT, "", false, s_shr_thumb };
        render_shelf_rename(fb, TANK_W, &cs, &s_shr, 2, tank.clock);
    }
}
/* SWAP IN: everything saved, the tanks moved (shelf_swap journals it), a restart into the other one */
static void sim_swap_in(int i) {
    const shelf_tank_t *t = shelf_get(i);
    if (!t) { s_swap_i = -1; s_shelf_baked = false; return; }
    int tw, th; render_shelf_thumb_size(&tw, &th);
    printf("MY TANKS: SWAP IN %s (tank %u) - saving, moving the tanks, restarting\n", t->name, (unsigned)t->id);
    collection_flush();                               /* the tank's own records go with it into its slot */
    if (!progression_save(&tank)) { printf("MY TANKS: the tank on the glass would not save - no swap, nothing moved\n"); s_swap_i = -1; s_shelf_baked = false; return; }
    progression_carry_t c; progression_carry_take(&tank, &c);
    if (!shelf_swap(i, s_shelf_thumb, s_shelf_thumb ? tw : 0, s_shelf_thumb ? th : 0, &c, sizeof c, clock_port_now_unix())) {
        printf("MY TANKS: the swap could not start (no free slot, or the store refused) - nothing moved\n"); s_swap_i = -1; s_shelf_baked = false; return; }
    if (s_exec_argv && !getenv("PT_SWITCHER_NORESTART")) {
        fflush(stdout); execv("/proc/self/exe", s_exec_argv);   /* as the board's restart: the boot finishes the swap and loads the other tank */
        printf("MY TANKS: the restart failed (%s) - the tank is loaded again here\n", strerror(errno));
    }
    sim_shelf_close();                                /* (a test's, or a restart that would not: the boot's order, in this process) */
    tank_entropy = sim_entropy;
    tank_init(&tank, SDL_GetTicks() + 7);
    shelf_boot(clock_port_now_unix());
    progression_boot(&tank); progression_shelf_settle(&tank); progression_swap_carry(&tank);
    notice_sync(&tank); print_roster(&tank);
    if (progression_setup_pending()) setup_begin(&tank);
    selected_fish = -1;
}
static void sim_shelf_tap(float x, float y, uint32_t press_ms, uint32_t now_ms) {
    if (s_swap_i >= 0) return;                        /* (SWAP IN under way) */
    s_shelf_baked = false;                            /* whatever happens, the page is drawn afresh */
    const int64_t press = (int64_t)press_ms * 1000, now = (int64_t)now_ms * 1000;
    if (s_sh_moving) {                                /* MOVE: a place takes it (a tank there trades), CANCEL puts it back */
        int r = render_shelf_tap(x, y);
        if (r == SHELF_TAP_LIBRARY) { s_sh_moving = false; printf("MY TANKS: MOVE cancelled\n"); }
        else if (r == SHELF_TAP_PREV && s_sh_page > 0) s_sh_page--;
        else if (r == SHELF_TAP_NEXT && s_sh_page < sh_pages() - 1) s_sh_page++;
        else if (r >= SHELF_TAP_SLOT0) {
            int to = s_sh_page * 8 + r - SHELF_TAP_SLOT0, i = shelf_at_pos(s_mv_pos);
            bool ok = to == s_mv_pos || shelf_move(i, to);
            s_sh_moving = false;
            if (ok && to != s_mv_pos) tank_emit(TEV_CONFIRM, -1);
            printf("MY TANKS: MOVE place %d -> %d%s\n", s_mv_pos, to, ok ? "" : " - refused (the store)");
        }
        return;
    }
    if (s_sh_lib) {
        if (open_wait_spent_at(&s_lib_wait, press, now)) return;   /* the opening tap's double */
        if (s_sh_note) {                              /* a locked row's note: OK, or a tap outside it, closes it */
            int r = render_library_note_tap(x, y);
            if (r == LNOTE_TAP_OK || r == LNOTE_TAP_OUTSIDE) { s_sh_note = false; s_note_name = NULL; open_wait_start(&s_lib_wait, now); }
            return;
        }
        int r = render_library_tap(x, y, 2);
        if (r == LIB_TAP_PREV || r == LIB_TAP_NEXT) { s_lib_pg = r == LIB_TAP_NEXT; tank_emit(TEV_WHEEL_TICK, -1); return; }
        if (r == LIB_TAP_ROW0 || r == LIB_TAP_ROW0 + 1) {
            if (s_lib_pg != 0 || r == LIB_TAP_ROW0 + 1) {  /* the jelly tank, the piranhas, the minnows: NOT AVAILABLE ON HOME TANK YET */
                s_sh_note = true; s_note_name = s_lib_pg != 0 ? (r == LIB_TAP_ROW0 ? "PIRANHAS" : "MINNOWS") : NULL;
                open_wait_start(&s_lib_wait, now); return;
            }
            int price = sh_price();
            if ((int)tank.sd_balance < price) { printf("MY TANKS: NEW TANK costs %d, the wallet has %d\n", price, (int)tank.sd_balance); return; }
            if (shelf_free_places() < 1) { printf("MY TANKS: the shelves are full\n"); return; }
            int i = price > 0 ? progression_buy_tank(&tank, price, clock_port_now_unix())   /* (journaled: a cut at any write is a tank bought and paid, or neither) */
                              : shelf_new(SHELF_TYPE_FISH, clock_port_now_unix());
            if (i < 0) { printf("MY TANKS: NEW TANK failed (the store refused) - nothing bought, nothing paid\n"); return; }
            s_sh_lib = false; s_sh_page = shelf_get(i)->pos / 8;
            printf("MY TANKS: NEW TANK %s at place %d for %d SD (wallet %d)\n", shelf_get(i)->name, shelf_get(i)->pos, price, (int)tank.sd_balance);
        }
        return;
    }
    {   /* the rail: the other pages (a tank with no such page answers NONE: render_big.c) */
        int rr = render_shelf_tap(x, y);
        if (rr == SHELF_TAP_TO_KEEPER || rr == SHELF_TAP_TO_SHOP || rr == SHELF_TAP_TO_VISITORS) {
            s_shelf_from_ms = false; sim_shelf_close();
            if (rr == SHELF_TAP_TO_KEEPER) milestones_view = true;
            else if (rr == SHELF_TAP_TO_SHOP) shop_view = true;
            else sim_collection_open();
            return;
        }
    }
    if ((s_sh_card >= 0 || s_sh_card == SH_CARD_GLASS) && render_shelf_card_tap(x, y) != SHC_TAP_OUTSIDE) {   /* (a tap off the card: the shelves', below - the card stays) */
        if (open_wait_spent_at(&s_card_wait, press, now)) return;
        int r = render_shelf_card_tap(x, y), i = s_sh_card;
        if (r == SHC_TAP_OUTSIDE) { s_sh_card = -1; }
        else if (r == SHC_TAP_RENAME) { s_sh_ren = true; render_shelf_rename_begin(&s_shr, sh_card_tank()->name); printf("MY TANKS: RENAME %s\n", sh_card_tank()->name); }
        else if (i == SH_CARD_GLASS) { }               /* (its card has RENAME alone) */
        else if (r == SHC_TAP_DORMANT || r == SHC_TAP_PAUSED) {
            int mode = r == SHC_TAP_PAUSED ? SHELF_TIME_PAUSED : SHELF_TIME_DORMANT;
            if (shelf_set_time(i, mode, clock_port_now_unix())) printf("MY TANKS: %s %s\n", shelf_get(i)->name, mode ? "PAUSED" : "DORMANT");
        } else if (r == SHC_TAP_SWAP) {                /* the button answers at once; the swap runs once the glass is dark */
            s_swap_i = i; s_swap_t0 = SDL_GetTicks();
            printf("MY TANKS: SWAP IN %s tapped - the pulse, the fade, then the swap\n", shelf_get(i)->name);
        } else if (r == SHC_TAP_MORE) {                /* MORE: REMOVE */
            s_sh_rm = true; s_rm_refund = shelf_refund_value(i, s_rm_n); s_rm_hold = 0; s_rm_t0 = 0; s_rm_down = true; s_rm_press = SHM_TAP_NONE;   /* (the lift of this tap is not a press) */
            open_wait_start(&s_rm_wait, now);
        }
        return;
    }
    int r = render_shelf_tap(x, y);
    if (r == SHELF_TAP_CLOSE) s_shelf_from_ms = false; /* (the rail's CLOSE is the way to the tank, as on every wide page) */
    if (r == SHELF_TAP_CLOSE) { sim_shelf_close(); printf("MY TANKS: CLOSE\n"); }
    else if (r == SHELF_TAP_TOUCH_LOCK) printf("MY TANKS: the touch lock is the boards' - nothing to lock here\n");
    else if (r == SHELF_TAP_SETTINGS) { s_shelf_from_ms = false; sim_shelf_close(); settings_view = true; }
    else if (r == SHELF_TAP_LIBRARY) { s_sh_lib = true; s_lib_pg = 0; open_wait_start(&s_lib_wait, now); }
    else if (r == SHELF_TAP_PREV && s_sh_page > 0) s_sh_page--;
    else if (r == SHELF_TAP_NEXT && s_sh_page < sh_pages() - 1) s_sh_page++;
    else if (r >= SHELF_TAP_SLOT0) {
        int at = shelf_at_pos(s_sh_page * 8 + r - SHELF_TAP_SLOT0);
        if (at == -2) { s_sh_lib = true; s_lib_pg = 0; open_wait_start(&s_lib_wait, now); }   /* an empty place: the library (its NEW TANK row over the place) */
        else if (at == -1) s_sh_card = SH_CARD_GLASS;  /* the tank on the glass: its own card */
        else if (at >= 0) s_sh_card = at;
        if (at != -2) open_wait_start(&s_card_wait, now);
    }
}
/* the visitors page's taps: its rail (the other pages), a cell (its passport), the pager */
static void sim_collection_tap(float x, float y) {
    int r = render_collection_tap(&tank, x, y);
    if (r == COLL_TAP_CLOSE) { sim_collection_close(); milestones_view = true; }
    else if (r == COLL_TAP_TO_TANK) sim_collection_close();
    else if (r == COLL_TAP_TO_SHOP) { sim_collection_close(); shop_view = true; }
    else if (r == COLL_TAP_TO_SETTINGS) { sim_collection_close(); settings_view = true; render_settings_home(); }
    else if (r == COLL_TAP_TO_TANKS) { sim_collection_close(); sim_shelf_open(false); }
}
/* every frame while MY TANKS is up, with the finger as it is: SWAP IN's dark frame, REMOVE's hold, RENAME's keyboard
 * (it follows the finger), and MOVE's way in (a finger held still 0.7 s on a tank on the shelves). true: the lift of
 * the press still down is no tap (REMOVE done, a tank lifted) */
static bool sim_shelf_poll(bool down, float x, float y, uint32_t now_ms) {
    if (!shelf_view && !coll_view) { s_hold_down = down; return false; }
    if (setup_active() || confirm_view) { sim_shelf_close(); sim_collection_close(); return false; }   /* (closed by a page or the prompt, not by CLOSE) */
    if (!shelf_view) return false;
    const int64_t now = (int64_t)now_ms * 1000;
    if (s_swap_go) { s_swap_go = false; sim_swap_in(s_swap_i); return true; }
    bool spend = false;
    if (s_sh_rm && !s_sh_lib) {                        /* REMOVE's touch, every frame while it is up */
        int h = render_shelf_remove_hit(x, y);
        if (down && !s_rm_down) {                      /* a press: the hold counts from it - unless REMOVE has only just opened */
            s_rm_press = h; s_rm_t0 = h == SHM_TAP_HOLD && !open_wait_spent(&s_rm_wait, now) ? now_ms : 0;
        }
        if (down && s_rm_t0) {
            if (h != SHM_TAP_HOLD) { s_rm_t0 = 0; s_rm_hold = 0; }   /* (slid off it: start again) */
            else s_rm_hold = (float)(now_ms - s_rm_t0) / (SHM_HOLD_S * 1000.0f);
        }
        if (s_rm_hold >= 1.0f) {
            int i = s_sh_card; char nm[16];
            snprintf(nm, sizeof nm, "%s", i >= 0 && shelf_get(i) ? shelf_get(i)->name : "?");
            int got = i >= 0 ? progression_remove_tank(&tank, i) : -1;
            if (got >= 0) tank_emit(TEV_CONFIRM, -1);
            printf("MY TANKS: %s %s%s (+%d SD, wallet %d)\n", got >= 0 ? "removed" : "could not remove", nm,
                   got >= 0 ? "" : " - the store refused", got >= 0 ? got : 0, (int)tank.sd_balance);
            s_sh_rm = false; s_sh_card = -1; s_rm_t0 = 0; s_rm_hold = 0; s_shelf_baked = false; spend = true;
            if (s_sh_page > sh_pages() - 1) s_sh_page = sh_pages() - 1;
        } else if (!down && s_rm_down) {
            if (s_rm_t0) { s_rm_t0 = 0; s_rm_hold = 0; }   /* lifted early: nothing */
            else if ((h == SHM_TAP_BACK && s_rm_press == SHM_TAP_BACK) || (h == SHM_TAP_OUTSIDE && s_rm_press == SHM_TAP_OUTSIDE)) {
                s_sh_rm = false; s_shelf_baked = false; open_wait_start(&s_card_wait, now);   /* back to the card */
            }
        }
    }
    s_rm_down = down;
    if (s_sh_ren && !s_sh_lib) {                       /* the RENAME keyboard's touch: it follows the finger, not taps */
        int r = render_shelf_rename_touch(&s_shr, x, y, down);
        if (r == SHR_TICK) tank_emit(TEV_WHEEL_TICK, -1);
        else if (r == SHR_CANCEL) { s_sh_ren = false; s_shelf_baked = false; open_wait_start(&s_card_wait, now); }
        else if (r == SHR_DONE) {
            char nm[24]; render_shelf_rename_name(&s_shr, nm, sizeof nm);
            bool ok = shelf_rename(sh_card_index(), nm);
            s_sh_ren = false; s_shelf_baked = false; tank_emit(TEV_CONFIRM, -1); open_wait_start(&s_card_wait, now);
            printf("MY TANKS: renamed %s%s\n", ok && sh_card_tank() ? sh_card_tank()->name : "?", ok ? "" : " (the store refused: the old name stays)");
        }
    }
    if (!s_sh_lib && !s_sh_ren && !s_sh_rm && !s_sh_moving) {   /* MOVE's way in (the wide page: a card is open beside the shelves, and is no page over them) */
        if (down && !s_hold_down) { s_hold_t0 = now_ms; s_hold_x = x; s_hold_y = y; }
        if (down && s_hold_t0 && (fabsf(x - s_hold_x) > 24 || fabsf(y - s_hold_y) > 24)) s_hold_t0 = 0;   /* (a finger that wanders is no hold) */
        if (down && s_hold_t0 && now_ms - s_hold_t0 > 700) {
            s_hold_t0 = 0;
            int r = render_shelf_tap(x, y);
            if (r >= SHELF_TAP_SLOT0) {
                int pos = s_sh_page * 8 + r - SHELF_TAP_SLOT0, at = shelf_at_pos(pos);
                if (at != -2) { s_sh_moving = true; s_mv_pos = pos; s_shelf_baked = false; tank_emit(TEV_WHEEL_TICK, -1); spend = true;
                                printf("MY TANKS: MOVE - place %d in hand\n", pos); }
            }
        }
    } else s_hold_t0 = 0;
    s_hold_down = down;
    return spend;
}
