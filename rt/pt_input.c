/* pt_input.c - the finger, the mouse, the keys.
 *
 * The simulator polls a mouse: a button, and its place in window px. On the
 * Surface RT the mouse is the touch panel's first contact (the others are
 * left alone until it lifts, when the next one down takes over). The samples
 * are queued and handed out one a poll, so a tap's press is always seen before
 * its release however quick the tap, and a double tap is two presses and two
 * releases and never one long drag; a drag's motion samples are folded into
 * the newest one, which is what a poll can use. A mouse is the same finger.
 *
 * The keyboard is by position: the simulator's keys are scancodes, so each
 * key's scancode is read off its first keysym when the compositor's keymap
 * comes (Q saves and leaves; F feeds, N the light, M the keeper page...).
 */
#define _GNU_SOURCE

#include "pt_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <xkbcommon/xkbcommon.h>

#define MAX_CONTACTS 10
#define SAMPLES      32
#define BTN_LEFT_    0x110

struct sample  { float x, y; bool down; };
struct contact { int32_t id; double x, y; };

static void kb_noop(void) {}   /* the events not read: answered all the same - libwayland dies on a listener that is NULL */
static struct {
    struct sample q[SAMPLES]; int n;
    struct sample last;        /* what the last poll was told: it stands until the next sample */
    struct contact c[MAX_CONTACTS]; int n_c;
    int32_t primary;           /* the contact that is the mouse, -1: none */
    bool in_surface;           /* the mouse is over the window */
    double mx, my; bool mdown; /* the mouse's last place and button */
    struct wl_touch *touch; struct wl_pointer *pointer; struct wl_keyboard *keyboard;
    struct wl_surface *cursor;
    bool listened;
    struct xkb_context *xkb;
    uint8_t sc_of[256];
} g = { .primary = -1 };
static bool g_keys[SDL_SCANCODE_COUNT];
static int g_trace = -1;
#define SAY(...) do { if (g_trace < 0) g_trace = getenv("PT_RT_TRACE") != NULL; if (g_trace) fprintf(stderr, __VA_ARGS__); } while (0)   /* the finger, one line an event: td/tm/tu = down, motion, up (window px); po = a poll's answer */

/* one sample of the finger, in window px. An edge - a press, a release -
   is always queued; a motion replaces the motion before it that the poll has not taken */
static void push(double sx, double sy, bool down, bool edge) {
    /* a touch lands in the window's own px (sway tells it so, measured on the Surface RT: 1366 wide), as the mouse's do */
    struct sample s = { (float)sx, (float)sy, down };
    if (pt_win.out_w <= 0 || pt_win.out_h <= 0) return;
    if (!edge && g.n > 0 && g.q[g.n - 1].down == down) { g.q[g.n - 1] = s; return; }
    if (g.n >= SAMPLES) { if (!edge) return; g.q[g.n - 1] = s; return; }
    g.q[g.n++] = s;
}
static int contact_find(int32_t id) { for (int i = 0; i < g.n_c; i++) if (g.c[i].id == id) return i; return -1; }

static void touch_down(void *data, struct wl_touch *touch, uint32_t serial, uint32_t time, struct wl_surface *surface,
                       int32_t id, wl_fixed_t fx, wl_fixed_t fy) {
    (void)data; (void)touch; (void)serial; (void)time; (void)surface;
    int slot = contact_find(id);
    if (slot < 0 && g.n_c < MAX_CONTACTS) slot = g.n_c++;
    if (slot < 0) return;
    g.c[slot].id = id; g.c[slot].x = wl_fixed_to_double(fx); g.c[slot].y = wl_fixed_to_double(fy);
    SAY("td %d %.1f %.1f (out %dx%d win %dx%d)\n", id, g.c[slot].x, g.c[slot].y, pt_win.out_w, pt_win.out_h, pt_win.win_w, pt_win.win_h);
    if (g.primary < 0) { g.primary = id; push(g.c[slot].x, g.c[slot].y, true, true); }   /* the first finger down is the mouse */
}
static void touch_up(void *data, struct wl_touch *touch, uint32_t serial, uint32_t time, int32_t id) {   /* no place of its own: the last one stands */
    (void)data; (void)touch; (void)serial; (void)time;
    int slot = contact_find(id);
    if (slot < 0) return;
    struct contact gone = g.c[slot];
    g.c[slot] = g.c[--g.n_c];
    SAY("tu %d\n", id);
    if (gone.id != g.primary) return;
    g.primary = -1;
    push(gone.x, gone.y, false, true);
    if (g.n_c > 0) { g.primary = g.c[0].id; push(g.c[0].x, g.c[0].y, true, true); }   /* a finger still down takes over */
}
static void touch_motion(void *data, struct wl_touch *touch, uint32_t time, int32_t id, wl_fixed_t fx, wl_fixed_t fy) {
    (void)data; (void)touch; (void)time;
    int slot = contact_find(id);
    if (slot < 0) return;
    g.c[slot].x = wl_fixed_to_double(fx); g.c[slot].y = wl_fixed_to_double(fy);
    if (id == g.primary) push(g.c[slot].x, g.c[slot].y, true, false);
}
static void touch_frame(void *data, struct wl_touch *touch) { (void)data; (void)touch; }
static void touch_cancel(void *data, struct wl_touch *touch) {
    (void)data; (void)touch;
    int slot = contact_find(g.primary);
    if (slot >= 0) push(g.c[slot].x, g.c[slot].y, false, true);
    g.n_c = 0; g.primary = -1;
}
static const struct wl_touch_listener touch_listener = { .down = touch_down, .up = touch_up, .motion = touch_motion, .frame = touch_frame, .cancel = touch_cancel };

/* the mouse: an arrow drawn in code, as the window brings no cursor of its own */
static const char *const arrow[] = {
    "X............", "XX...........", "XoX..........", "XooX.........", "XoooX........", "XooooX.......", "XoooooX......", "XooooooX.....",
    "XoooooooX....", "XooooooooX...", "XooooXXXXXX..", "XooXooX......", "XoX..XooX....", "XX...XooX....", "X.....XooX...", "......XooX...",
    ".......XX....",
};
static void cursor_make(struct wl_pointer *pointer, uint32_t serial) {
    if (!g.cursor) {
        int w = (int)strlen(arrow[0]), h = (int)(sizeof arrow / sizeof arrow[0]);
        int fd = memfd_create("pocket-tank-cursor", 0);
        if (fd < 0 || ftruncate(fd, w * h * 4) < 0) { if (fd >= 0) close(fd); return; }
        uint32_t *px = mmap(NULL, (size_t)w * h * 4, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (px == MAP_FAILED) { close(fd); return; }
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++)
            px[y * w + x] = arrow[y][x] == 'X' ? 0xFF000000u : arrow[y][x] == 'o' ? 0xFFFFFFFFu : 0;
        munmap(px, (size_t)w * h * 4);
        struct wl_shm_pool *pool = wl_shm_create_pool(pt_shm, fd, w * h * 4);
        close(fd);
        struct wl_buffer *buf = wl_shm_pool_create_buffer(pool, 0, w, h, w * 4, WL_SHM_FORMAT_ARGB8888);
        wl_shm_pool_destroy(pool);
        g.cursor = wl_compositor_create_surface(pt_compositor);
        wl_surface_attach(g.cursor, buf, 0, 0);
        wl_surface_damage(g.cursor, 0, 0, w, h);
        wl_buffer_destroy(buf);
    }
    wl_pointer_set_cursor(pointer, serial, g.cursor, 0, 0);
    wl_surface_commit(g.cursor);
}
static void pointer_enter(void *data, struct wl_pointer *pointer, uint32_t serial, struct wl_surface *surface, wl_fixed_t fx, wl_fixed_t fy) {
    (void)data; (void)surface;
    g.in_surface = true; g.mx = wl_fixed_to_double(fx); g.my = wl_fixed_to_double(fy);
    cursor_make(pointer, serial);
}
static void pointer_leave(void *data, struct wl_pointer *pointer, uint32_t serial, struct wl_surface *surface) {
    (void)data; (void)pointer; (void)serial; (void)surface;
    g.in_surface = false;
    if (g.mdown) { g.mdown = false; push(g.mx, g.my, false, true); }
}
static void pointer_motion(void *data, struct wl_pointer *pointer, uint32_t time, wl_fixed_t fx, wl_fixed_t fy) {
    (void)data; (void)pointer; (void)time;
    g.mx = wl_fixed_to_double(fx); g.my = wl_fixed_to_double(fy);
    if (g.in_surface) push(g.mx, g.my, g.mdown, false);
}
static void pointer_button(void *data, struct wl_pointer *pointer, uint32_t serial, uint32_t time, uint32_t button, uint32_t state) {
    (void)data; (void)pointer; (void)serial; (void)time;
    if (button != BTN_LEFT_ || !g.in_surface) return;
    g.mdown = state == WL_POINTER_BUTTON_STATE_PRESSED;
    push(g.mx, g.my, g.mdown, true);
}
static void pointer_frame(void *data, struct wl_pointer *pointer) { (void)data; (void)pointer; }
static void pointer_axis(void *data, struct wl_pointer *pointer, uint32_t time, uint32_t axis, wl_fixed_t value) {
    (void)data; (void)pointer; (void)time; (void)axis; (void)value;
}
static const struct wl_pointer_listener pointer_listener = {
    .enter = pointer_enter, .leave = pointer_leave, .motion = pointer_motion, .button = pointer_button, .axis = pointer_axis, .frame = pointer_frame,
    .axis_source = (void *)kb_noop, .axis_stop = (void *)kb_noop, .axis_discrete = (void *)kb_noop,
};

static uint8_t sc_for(xkb_keysym_t ks) {
    if (ks >= XKB_KEY_a && ks <= XKB_KEY_z) return SDL_SCANCODE_A + (ks - XKB_KEY_a);
    if (ks >= XKB_KEY_1 && ks <= XKB_KEY_9) return SDL_SCANCODE_1 + (ks - XKB_KEY_1);
    if (ks >= XKB_KEY_F1 && ks <= XKB_KEY_F12) return SDL_SCANCODE_F1 + (ks - XKB_KEY_F1);
    if (ks >= XKB_KEY_KP_1 && ks <= XKB_KEY_KP_9) return SDL_SCANCODE_KP_1 + (ks - XKB_KEY_KP_1);
    switch (ks) {
    case XKB_KEY_0: return SDL_SCANCODE_0;              case XKB_KEY_KP_0: return SDL_SCANCODE_KP_0;
    case XKB_KEY_Return: return SDL_SCANCODE_RETURN;   case XKB_KEY_KP_Enter: return SDL_SCANCODE_KP_ENTER;
    case XKB_KEY_Escape: return SDL_SCANCODE_ESCAPE;   case XKB_KEY_BackSpace: return SDL_SCANCODE_BACKSPACE;
    case XKB_KEY_Tab: return SDL_SCANCODE_TAB;         case XKB_KEY_space: return SDL_SCANCODE_SPACE;
    case XKB_KEY_minus: return SDL_SCANCODE_MINUS;     case XKB_KEY_equal: return SDL_SCANCODE_EQUALS;
    case XKB_KEY_bracketleft: return SDL_SCANCODE_LEFTBRACKET;   case XKB_KEY_bracketright: return SDL_SCANCODE_RIGHTBRACKET;
    case XKB_KEY_backslash: return SDL_SCANCODE_BACKSLASH;       case XKB_KEY_semicolon: return SDL_SCANCODE_SEMICOLON;
    case XKB_KEY_apostrophe: return SDL_SCANCODE_APOSTROPHE;     case XKB_KEY_grave: return SDL_SCANCODE_GRAVE;
    case XKB_KEY_comma: return SDL_SCANCODE_COMMA;     case XKB_KEY_period: return SDL_SCANCODE_PERIOD;
    case XKB_KEY_slash: return SDL_SCANCODE_SLASH;     case XKB_KEY_Caps_Lock: return SDL_SCANCODE_CAPSLOCK;
    case XKB_KEY_Print: return SDL_SCANCODE_PRINTSCREEN;   case XKB_KEY_Scroll_Lock: return SDL_SCANCODE_SCROLLLOCK;
    case XKB_KEY_Pause: return SDL_SCANCODE_PAUSE;         case XKB_KEY_Insert: return SDL_SCANCODE_INSERT;
    case XKB_KEY_Home: return SDL_SCANCODE_HOME;           case XKB_KEY_Prior: return SDL_SCANCODE_PAGEUP;
    case XKB_KEY_Delete: return SDL_SCANCODE_DELETE;       case XKB_KEY_End: return SDL_SCANCODE_END;
    case XKB_KEY_Next: return SDL_SCANCODE_PAGEDOWN;       case XKB_KEY_Right: return SDL_SCANCODE_RIGHT;
    case XKB_KEY_Left: return SDL_SCANCODE_LEFT;           case XKB_KEY_Down: return SDL_SCANCODE_DOWN;
    case XKB_KEY_Up: return SDL_SCANCODE_UP;               case XKB_KEY_Num_Lock: return SDL_SCANCODE_NUMLOCKCLEAR;
    case XKB_KEY_KP_Divide: return SDL_SCANCODE_KP_DIVIDE; case XKB_KEY_KP_Multiply: return SDL_SCANCODE_KP_MULTIPLY;
    case XKB_KEY_KP_Subtract: return SDL_SCANCODE_KP_MINUS; case XKB_KEY_KP_Add: return SDL_SCANCODE_KP_PLUS;
    case XKB_KEY_XF86AudioRaiseVolume: return SDL_SCANCODE_L;     /* the tablet's volume key: the brain, rules or LLM (the L key, where there is no keyboard) */
    case XKB_KEY_Control_L: return SDL_SCANCODE_LCTRL;    case XKB_KEY_Shift_L: return SDL_SCANCODE_LSHIFT;
    case XKB_KEY_Alt_L: return SDL_SCANCODE_LALT;          case XKB_KEY_Super_L: return SDL_SCANCODE_LGUI;
    case XKB_KEY_Control_R: return SDL_SCANCODE_RCTRL;    case XKB_KEY_Shift_R: return SDL_SCANCODE_RSHIFT;
    case XKB_KEY_Alt_R: return SDL_SCANCODE_RALT;          case XKB_KEY_Super_R: return SDL_SCANCODE_RGUI;
    default: return 0;
    }
}
static void keyboard_keymap(void *data, struct wl_keyboard *keyboard, uint32_t format, int32_t fd, uint32_t size) {
    (void)data; (void)keyboard;
    if (format != XKB_KEYMAP_FORMAT_TEXT_V1) { close(fd); return; }
    char *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (map == MAP_FAILED) return;
    struct xkb_keymap *km = xkb_keymap_new_from_string(g.xkb, map, XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
    munmap(map, size);
    if (!km) return;
    for (int code = 8; code < 256; code++) {
        const xkb_keysym_t *syms;
        g.sc_of[code] = xkb_keymap_key_get_syms_by_level(km, code, 0, 0, &syms) == 1 ? sc_for(syms[0]) : 0;
    }
    xkb_keymap_unref(km);
}
static void keyboard_key(void *data, struct wl_keyboard *keyboard, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
    (void)data; (void)keyboard; (void)serial; (void)time;
    int code = (int)key + 8;
    if (code < 256 && g.sc_of[code]) g_keys[g.sc_of[code]] = state == WL_KEYBOARD_KEY_STATE_PRESSED;
}
static void keyboard_repeat_info(void *data, struct wl_keyboard *keyboard, int32_t rate, int32_t delay) { (void)data; (void)keyboard; (void)rate; (void)delay; }
static const struct wl_keyboard_listener keyboard_listener = {
    .keymap = keyboard_keymap, .enter = (void *)kb_noop, .leave = (void *)kb_noop, .modifiers = (void *)kb_noop, .key = keyboard_key, .repeat_info = keyboard_repeat_info,
};

static void seat_caps(void *data, struct wl_seat *seat, uint32_t caps) {
    (void)data;
    if ((caps & WL_SEAT_CAPABILITY_TOUCH) && !g.touch) { g.touch = wl_seat_get_touch(seat); wl_touch_add_listener(g.touch, &touch_listener, NULL); }
    if ((caps & WL_SEAT_CAPABILITY_POINTER) && !g.pointer) { g.pointer = wl_seat_get_pointer(seat); wl_pointer_add_listener(g.pointer, &pointer_listener, NULL); }
    if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !g.keyboard) {
        g.keyboard = wl_seat_get_keyboard(seat);
        g.xkb = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
        wl_keyboard_add_listener(g.keyboard, &keyboard_listener, NULL);
    }
}
static void seat_name(void *data, struct wl_seat *seat, const char *name) { (void)data; (void)seat; (void)name; }
static const struct wl_seat_listener seat_listener = { .capabilities = seat_caps, .name = seat_name };

/* with the bind, not later: the compositor says what the seat has at once, and a listener that comes after it has
   been told hears nothing (the Surface RT's finger reached no tank for that) */
void pt_in_listen(void) { if (pt_seat && !g.listened) { g.listened = true; wl_seat_add_listener(pt_seat, &seat_listener, NULL); } }
void pt_in_start(void) {
    if (pt_seat && !g.listened) { g.listened = true; pt_in_listen(); }
}
const bool *pt_in_keys(void) { return g_keys; }
bool pt_in_pending(void) { return g.n > 0; }

Uint32 pt_in_mouse(float *x, float *y) {
    if (g.n > 0) {
        g.last = g.q[0]; g.n--;
        memmove(g.q, g.q + 1, (size_t)g.n * sizeof g.q[0]);
    }
    SAY("po %.1f %.1f %d\n", g.last.x, g.last.y, g.last.down);
    if (x) *x = g.last.x;
    if (y) *y = g.last.y;
    return g.last.down ? SDL_BUTTON_LMASK : 0;
}
