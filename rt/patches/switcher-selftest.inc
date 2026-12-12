
/* --selftest-switcher-boot: the other half of --selftest-switcher run with PT_SWITCHER_TEST_EXEC in the environment: the
 * program the SWAP IN restarted, on the scratch board the test left - the boot's own order, and what it must find */
static int selftest_switcher_boot(void) {
    #define BFAIL(...) do { printf("FAIL: switcher-boot: "); printf(__VA_ARGS__); printf("\n"); return 1; } while (0)
    g_switcher = true;
    collection_set_more(calloc(1, collection_more_size()));
    shelf_boot(clock_port_now_unix());
    tank_init(&tank, 5); progression_boot(&tank); progression_shelf_settle(&tank); progression_swap_carry(&tank);
    if (shelf_count() != 1 || shelf_now()->id == 1 || shelf_get(0)->id != 1 || shelf_get(0)->save_len == 0)
        BFAIL("tank %u on the glass, the shelf holds %d (tank %u)", (unsigned)shelf_now()->id, shelf_count(), shelf_count() ? (unsigned)shelf_get(0)->id : 0u);
    if (!progression_setup_pending()) BFAIL("the tank that came in is not a fresh one on its first-run setup");
    if (tank.sd_balance != 600) BFAIL("the wallet did not follow the glass (%d)", (int)tank.sd_balance);
    printf("selftest-switcher: PASS - the restart finished the swap: tank %u on the glass (fresh), tank 1 on the shelf with its save, wallet %d\n", (unsigned)shelf_now()->id, (int)tank.sd_balance);
    return 0;
}

/* --selftest-switcher <prefix>: MY TANKS in the window, on a scratch save - opened, a new tank bought, swapped in
 * (a fresh tank: the first-run setup), the first swapped back (its fish by name), PAUSED / DORMANT, a rename, REMOVE's
 * BACK and its hold - through the same taps and polls the window's loop makes; the pages as <prefix>_<name>.ppm.
 * PT_SWITCHER_NORESTART: the restart after a swap is the boot's order in this process */
static int selftest_switcher(const char *prefix) {
    static uint16_t fb[TANK_W * TANK_H], scene[TANK_W * TANK_H];
    char path[600], cmd[700];
    #define WFAIL(...) do { printf("FAIL: switcher: "); printf(__VA_ARGS__); printf("\n"); return 1; } while (0)
    const char *dir = sim_shelf_dir();
    snprintf(cmd, sizeof cmd, "rm -rf '%s' && mkdir -p '%s'", dir, dir); if (system(cmd)) WFAIL("no scratch directory");
    sim_shelf_board();
    static char *exec_argv[] = { "fishsim", "--selftest-switcher-boot", NULL };
    if (getenv("PT_SWITCHER_TEST_EXEC")) s_exec_argv = exec_argv;   /* the window's own restart: the program again, the boot finishing the swap */
    else { setenv("PT_SWITCHER_NORESTART", "1", 1); s_exec_argv = NULL; }
    render_set_scene_cache(scene); render_set_vignette_cache(vig_buf); render_set_card_cache(card_buf); render_set_modal_cache(give_buf, gift_buf); render_set_dirty_mask(dirty_buf);
    /* a board from before the shelf (the window never read one): its save is the tank on the glass - tank 1, MY TANK - and nothing else */
    g_switcher = false;
    tank_init(&tank, 4242); tank_new_population(&tank); progression_setup_done(&tank);
    snprintf(tank.fish[0].name, sizeof tank.fish[0].name, "ALPHA"); tank_set_name(&tank, 1, "BETA");
    tank.sd_balance = 900;
    if (!progression_save(&tank)) WFAIL("the first save");
    const uint32_t uid_a = tank.fish[0].uid, uid_b = tank.fish[1].uid;
    g_switcher = true;
    collection_set_more(calloc(1, collection_more_size()));
    shelf_boot(clock_port_now_unix());
    if (shelf_now()->id != 1 || shelf_count() != 0 || strcmp(shelf_now()->name, "MY TANK") || shelf_now()->pos != 0) WFAIL("a first boot with shelves: tank %u \"%s\" at place %d on the glass, %d on the shelf", (unsigned)shelf_now()->id, shelf_now()->name, shelf_now()->pos, shelf_count());
    tank_init(&tank, 77); progression_boot(&tank);
    if (tank.n_fish != 2 || tank.fish[0].uid != uid_a || tank.fish[1].uid != uid_b || strcasecmp(tank.fish[0].name, "ALPHA") || strcasecmp(tank.fish[1].name, "BETA") || tank.sd_balance != 900)
        WFAIL("the first boot with shelves changed the tank: %d fish, %s (%u) and %s (%u), wallet %d", tank.n_fish, tank.fish[0].name, (unsigned)tank.fish[0].uid, tank.fish[1].name, (unsigned)tank.fish[1].uid, (int)tank.sd_balance);
    printf("switcher: a save from before the shelf is tank 1 on the glass, its fish as they were\n");
    const uint32_t id0 = shelf_now()->id;
    /* a frame as the window draws it while the page is up, then the finger's state (the window: once a frame) */
    #define FRAME(name) do { for (int f = 0; f < 3; f++) tank.clock += 1.0f / 60.0f; \
        if (s_shelf_want) { render_tank(&tank, fb, TANK_W); sim_shelf_snapshot(fb); } \
        if (shelf_view) sim_shelf_render(fb); \
        if (name) { snprintf(path, sizeof path, "%s_%s.ppm", prefix, name); write_ppm(path, fb); } } while (0)
    #define TAP(at_x, at_y) do { uint32_t t_ms = FT(); \
        (void)sim_shelf_poll(true, (float)(at_x), (float)(at_y), t_ms); sim_shelf_poll(false, (float)(at_x), (float)(at_y), t_ms + 80); \
        sim_shelf_tap((float)(at_x), (float)(at_y), t_ms, t_ms + 80); } while (0)
    #define AT(what_, cx, cy) do { int ax, ay; render_big_shelf_where(what_, &ax, &ay); cx = ax; cy = ay; } while (0)
    #define SWAP_WAIT() do { for (int f = 0; f < 80 && shelf_view; f++) { usleep(25000); FRAME(NULL); sim_shelf_poll(false, 0, 0, SDL_GetTicks()); }   /* (SDL_Delay needs SDL started; this runs before) */ } while (0)   /* the pulse, the fade, the dark frame, the swap */

    int x, y; static uint32_t sw_off;   /* the window's clock, made to jump: every tap 0.6 s after the one before it, past every opening tap's double */
    #define FT() (SDL_GetTicks() + (sw_off += 600))
    sim_shelf_open(true);
    if (!s_shelf_want || s_sh_card != SH_CARD_GLASS) WFAIL("MY TANKS did not open on the tank on the glass");
    FRAME("glass_card");
    if (!shelf_view) WFAIL("the page did not come up");
    AT(BIGSH_LIB, x, y); TAP(x, y); FRAME("library");
    if (!s_sh_lib) WFAIL("THE LIBRARY did not open");
    {   int rx, ry; render_big_library_where(BIGLIB_ROW0 + 1, &rx, &ry); TAP(rx, ry); FRAME("library_note"); }   /* the jelly tank's row: its note */
    if (!s_sh_note) WFAIL("the jelly tank's row gave no note");
    {   int nx, ny; render_big_library_note_where(BIGLN_OK, &nx, &ny); TAP(nx, ny); }
    if (s_sh_note) WFAIL("the note's OK did not close it");
    {   int rx, ry; render_big_library_where(BIGLIB_ROW0, &rx, &ry); TAP(rx, ry); }   /* NEW TANK: the first is free */
    if (shelf_count() != 1) WFAIL("NEW TANK: %d on the shelf", shelf_count());
    if (tank.sd_balance != 600) WFAIL("NEW TANK left the wallet at %d (900 - 300: a second fish tank costs SHELF_NEW_PRICE)", (int)tank.sd_balance);
    if (s_sh_lib) WFAIL("NEW TANK left THE LIBRARY up");
    FRAME("two_tanks");
    if (shelf_get(0)->save_len != 0) WFAIL("the new tank is not fresh");
    /* its card, SWAP IN: the pulse, the fade, the swap, the restart into a fresh tank */
    {   int i = shelf_count() - 1; AT(BIGSH_SLOT0 + shelf_get(i)->pos % 8, x, y); TAP(x, y); }
    if (s_sh_card != shelf_count() - 1) WFAIL("the new tank's card did not open (card %d)", s_sh_card);
    FRAME("card_new");
    {   int cx, cy; AT(BIGSH_SWAP, cx, cy); TAP(cx, cy); }
    if (s_swap_i < 0) WFAIL("SWAP IN did not start");
    SWAP_WAIT();
    if (shelf_view) WFAIL("SWAP IN's dark frame never came");
    if (shelf_view) WFAIL("MY TANKS is still up after the swap");
    if (shelf_now()->id == id0 || shelf_count() != 1 || shelf_get(0)->id != id0) WFAIL("after SWAP IN: tank %u on the glass, the shelf holds tank %u", (unsigned)shelf_now()->id, (unsigned)shelf_get(0)->id);
    if (!progression_setup_pending()) WFAIL("the fresh tank did not open on the first-run setup");
    if (tank.sd_balance != 600) WFAIL("the wallet did not follow the glass (%d)", (int)tank.sd_balance);
    setup_cancel(&tank); progression_setup_done(&tank);
    if (!progression_save(&tank)) WFAIL("the fresh tank's save");
    if (shelf_get(0)->save_len == 0) WFAIL("the tank that left has no save in its slot");
    printf("switcher: swapped into the new tank - tank %u on the glass, tank %u on the shelf with its save\n", (unsigned)shelf_now()->id, (unsigned)shelf_get(0)->id);
    /* and back: ALPHA and BETA by name */
    sim_shelf_open(false); FRAME("fresh_tank_page");
    {   int i = shelf_index_of(id0); AT(BIGSH_SLOT0 + shelf_get(i)->pos % 8, x, y); TAP(x, y); }
    if (s_sh_card != shelf_index_of(id0)) WFAIL("the first tank's card did not open (card %d)", s_sh_card);
    FRAME("card_first");
    {   int cx, cy; AT(BIGSH_PAUSED, cx, cy); TAP(cx, cy); }
    if (shelf_get(s_sh_card)->time_mode != SHELF_TIME_PAUSED) WFAIL("PAUSED was not taken");
    {   int cx, cy; AT(BIGSH_DORMANT, cx, cy); TAP(cx, cy); }
    if (shelf_get(s_sh_card)->time_mode != SHELF_TIME_DORMANT) WFAIL("DORMANT was not taken");
    {   int cx, cy; AT(BIGSH_RENAME, cx, cy); TAP(cx, cy); }
    if (!s_sh_ren) WFAIL("RENAME did not open");
    FRAME("rename");
    {   float kx, ky;                                 /* a key acts when the finger lifts on the key it landed on */
        static const int KEYS[] = { SHK_CLEAR, SHK_CHAR0, SHK_CHAR0 + 1, SHK_DONE };   /* the old name cleared, the page's first two letters, DONE */
        for (int k = 0; k < 4; k++) { render_shelf_rename_key_xy(KEYS[k], &kx, &ky); sim_shelf_poll(true, kx, ky, FT()); sim_shelf_poll(false, kx, ky, FT()); } }
    if (s_sh_ren) WFAIL("RENAME did not close on DONE");
    {   const char *want = render_shelf_rename_keys(0); const char *got = shelf_get(shelf_index_of(id0))->name;
        if (got[0] != want[0] || got[1] != want[1] || got[2]) WFAIL("RENAME: the name is \"%s\", not the page's \"%c%c\"", got, want[0], want[1]); }
    printf("switcher: renamed to \"%s\"\n", shelf_get(shelf_index_of(id0))->name);
    {   int cx, cy; AT(BIGSH_MORE, cx, cy); TAP(cx, cy); }
    if (!s_sh_rm) WFAIL("REMOVE did not open");
    FRAME("remove"); sim_shelf_poll(false, 0, 0, FT());   /* the frame after the tap that opened it: the finger is up */
    {   int hx = -1, hy = -1;                         /* where REMOVE's buttons are: asked of the page itself */
        for (int yy = BIG_WC_Y + 150; yy < BIG_WC_Y + BIG_WC_H && hx < 0; yy += 4)
            for (int xx = BIG_WD_X; xx < BIG_WD_X + BIG_WD_W; xx += 4) if (render_shelf_remove_hit((float)xx, (float)yy) == SHM_TAP_BACK) { hx = xx; hy = yy; break; }
        if (hx < 0) WFAIL("REMOVE's BACK is nowhere");
        uint32_t t_ms = FT();
        sim_shelf_poll(true, (float)hx, (float)hy, t_ms); sim_shelf_poll(false, (float)hx, (float)hy, t_ms + 60); }
    if (s_sh_rm || s_sh_card != shelf_index_of(id0)) WFAIL("REMOVE's BACK did not go back to the card (panel %s, card %d)", s_sh_rm ? "up" : "closed", s_sh_card);
    /* MOVE: a finger held still 0.7 s on the shelved tank lifts it, the empty place next to it takes it */
    {   int i = shelf_index_of(id0), from = shelf_get(i)->pos; AT(BIGSH_SLOT0 + from % 8, x, y);
        uint32_t t_ms = FT();
        sim_shelf_poll(true, (float)x, (float)y, t_ms); sim_shelf_poll(true, (float)x, (float)y, t_ms + 400); FRAME("before_move");
        if (s_sh_moving) WFAIL("MOVE came in 0.4 s after the press");
        sim_shelf_poll(true, (float)x, (float)y, t_ms + 800); FRAME("move");
        if (!s_sh_moving) WFAIL("a finger held 0.8 s on a shelved tank lifted nothing");
        sim_shelf_poll(false, (float)x, (float)y, t_ms + 850); }
    {   int to = 2; for (; to < 8 && shelf_at_pos(to) != -2; to++) {}
      int tx, ty; render_big_shelf_where(BIGSH_SLOT0 + to, &tx, &ty); TAP(tx, ty); }
    if (s_sh_moving) WFAIL("MOVE did not end on a place");
    if (shelf_get(shelf_index_of(id0))->pos < 1 || shelf_at_pos(shelf_get(shelf_index_of(id0))->pos) != shelf_index_of(id0)) WFAIL("MOVE: the tank is at place %d", shelf_get(shelf_index_of(id0))->pos);
    printf("switcher: moved to place %d\n", shelf_get(shelf_index_of(id0))->pos);
    /* home for the first tank */
    {   int i = shelf_index_of(id0); AT(BIGSH_SLOT0 + shelf_get(i)->pos % 8, x, y); TAP(x, y); }
    if (s_sh_card != shelf_index_of(id0)) WFAIL("the first tank's card did not open again (card %d)", s_sh_card);
    {   int cx, cy; AT(BIGSH_SWAP, cx, cy); TAP(cx, cy); }
    SWAP_WAIT();
    if (shelf_view) WFAIL("the second SWAP IN never ran");
    if (shelf_now()->id != id0) WFAIL("back on tank %u, not the first (%u)", (unsigned)shelf_now()->id, (unsigned)id0);
    if (tank.n_fish < 2 || strcasecmp(tank.fish[0].name, "ALPHA") || strcasecmp(tank.fish[1].name, "BETA")) WFAIL("the first tank came back as %d fish, %s and %s", tank.n_fish, tank.fish[0].name, tank.fish[1].name);
    printf("switcher: back on the first tank - %s and %s by name\n", tank.fish[0].name, tank.fish[1].name);
    /* REMOVE the other one: HOLD TO SELL held */
    sim_shelf_open(false); FRAME(NULL);
    if (shelf_count() != 1) WFAIL("after the swaps: %d on the shelf", shelf_count());
    {   int i = 0; AT(BIGSH_SLOT0 + shelf_get(i)->pos % 8, x, y); TAP(x, y); }
    if (s_sh_card != 0) WFAIL("the shelved tank's card did not open (card %d)", s_sh_card);
    FRAME(NULL);                                        /* (the card's places are those of the card last drawn: a frame between taps, as in the window) */
    {   int cx, cy; AT(BIGSH_MORE, cx, cy); TAP(cx, cy); }
    if (!s_sh_rm) WFAIL("REMOVE did not open (2)");
    sim_shelf_poll(false, 0, 0, FT());                    /* the frame after the tap that opened it: the finger is up */
    {   int hx = -1, hy = -1;
        for (int yy = BIG_WC_Y + 150; yy < BIG_WC_Y + BIG_WC_H && hx < 0; yy += 4)
            for (int xx = BIG_WD_X; xx < BIG_WD_X + BIG_WD_W; xx += 4) if (render_shelf_remove_hit((float)xx, (float)yy) == SHM_TAP_HOLD) { hx = xx; hy = yy; break; }
        if (hx < 0) WFAIL("HOLD TO SELL is nowhere");
        uint32_t t_ms = FT();
        sim_shelf_poll(true, (float)hx, (float)hy, t_ms);
        for (int k = 1; k <= 6 && s_sh_rm; k++) { sim_shelf_poll(true, (float)hx, (float)hy, t_ms + (uint32_t)k * 450); FRAME(k == 2 ? "remove_hold" : NULL); } }
    if (s_sh_rm || shelf_count() != 0) WFAIL("REMOVE: %d on the shelf, the panel %s", shelf_count(), s_sh_rm ? "still up" : "closed");
    printf("switcher: the other tank removed - %d on the shelf, wallet %d\n", shelf_count(), (int)tank.sd_balance);
    {   int cx, cy; AT(BIGSH_RAIL0 + 5, cx, cy); TAP(cx, cy); }   /* the rail's CLOSE */
    if (shelf_view) WFAIL("CLOSE left the page up");
    printf("selftest-switcher: PASS - %s_*.ppm\n", prefix);
    return 0;
}
