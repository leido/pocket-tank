/* pt_sdl.c - the SDL3 pocket-tank's simulator calls, on the Surface RT.
 *
 * About forty entry points and nothing more: the time, the event loop, and
 * the window's arithmetic. The parts under them are in pt_win.c (the wl_shm
 * window, its frames dmabufs where the compositor takes them), pt_input.c (the
 * finger, the keys) and pt_audio.c (the sound).
 *
 * Every wait the simulator makes - SDL_Delay, a frame's present - is a poll
 * on the compositor's socket, so a finger's motion wakes the loop at once.
 *
 * PT_RT_SCALE=fill (the default): the window reports the canvas's own size as
 * its output and the compositor stretches the frame to the screen, which is
 * the Tab5's 1280 x 720 glass at 15/14 on the Surface RT. PT_RT_SCALE=integer:
 * the output is the screen's px, the glass 1:1 with black bars round it.
 * PT_RT_STATS=<ms>: a frame line on stderr that often.
 */
#define _GNU_SOURCE

#include "pt_internal.h"

#include <errno.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

struct wl_display *pt_dpy;
struct wl_compositor *pt_compositor;
struct wl_shm *pt_shm;
struct wl_seat *pt_seat;
struct xdg_wm_base *pt_wm_base;
struct wp_viewporter *pt_viewporter;
struct wp_presentation *pt_pres;
struct zwp_linux_dmabuf_v1 *pt_dmabuf;
int pt_out_w, pt_out_h;
bool pt_quit;

struct pt_win pt_win;

static char g_err[256];
#ifdef PT_WRAP_MEM
static void copies_said(void);
#endif
static uint64_t wait_tot, copy_tot;    /* pt_win.c's sums at the last frame line */
static bool g_quit_said, g_connected;
static struct wl_output *g_output;

uint64_t pt_now_ns(void) {
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
}

void pt_fail(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); vsnprintf(g_err, sizeof g_err, fmt, ap); va_end(ap);
    fprintf(stderr, "pt: %s\n", g_err);
}

/* ================= the compositor ================= */
static bool g_globals;                   /* PT_RT_GLOBALS=1: what the compositor offers, a line each */
static const struct wl_output_listener output_listener;
static const struct zwp_linux_dmabuf_v1_listener dmabuf_listener;
static void registry_global(void *data, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
    (void)data;
    if (g_globals) fprintf(stderr, "pt: global %s v%u\n", iface, ver);
    if (!strcmp(iface, "wl_compositor")) pt_compositor = wl_registry_bind(r, name, &wl_compositor_interface, ver < 4 ? ver : 4);   /* 4: wl_surface.damage_buffer, the damage in the buffer's own px */
    else if (!strcmp(iface, "wl_shm")) { pt_shm = wl_registry_bind(r, name, &wl_shm_interface, 1); pt_win_shm_listen(); }
    else if (!strcmp(iface, "wl_seat")) { pt_seat = wl_registry_bind(r, name, &wl_seat_interface, ver < 5 ? ver : 5); pt_in_listen(); }   /* (as wl_output: the capabilities are told with the bind) */
    else if (!strcmp(iface, "xdg_wm_base")) pt_wm_base = wl_registry_bind(r, name, &xdg_wm_base_interface, 1);
    else if (!strcmp(iface, "wp_viewporter")) pt_viewporter = wl_registry_bind(r, name, &wp_viewporter_interface, 1);
    else if (!strcmp(iface, "wp_presentation") && !pt_pres) pt_pres = wl_registry_bind(r, name, &wp_presentation_interface, 1);
    else if (!strcmp(iface, "zwp_linux_dmabuf_v1") && !pt_dmabuf) {   /* 3: the buffer is asked for, and its failure comes back as an event, not a protocol error */
        pt_dmabuf = wl_registry_bind(r, name, &zwp_linux_dmabuf_v1_interface, ver < 3 ? ver : 3);
        zwp_linux_dmabuf_v1_add_listener(pt_dmabuf, &dmabuf_listener, NULL);
    }
    else if (!strcmp(iface, "wl_output") && !g_output) {   /* with the bind: the output's mode is told at once, and lost without a listener */
        g_output = wl_registry_bind(r, name, &wl_output_interface, 1);
        wl_output_add_listener(g_output, &output_listener, NULL);
    }
}
static void registry_remove(void *data, struct wl_registry *r, uint32_t name) { (void)data; (void)r; (void)name; }
static void dmabuf_noop(void) {}
/* the formats and modifiers the compositor offers are not read (a buffer is asked for by its own name, and whether it is
taken is the answer) - and every one of the two is answered all the same: libwayland dies on a listener that is NULL */
static const struct zwp_linux_dmabuf_v1_listener dmabuf_listener = { .format = (void *)dmabuf_noop, .modifier = (void *)dmabuf_noop };
static const struct wl_registry_listener registry_listener = { .global = registry_global, .global_remove = registry_remove };

static void output_geometry(void *d, struct wl_output *o, int32_t x, int32_t y, int32_t pw, int32_t ph, int32_t sub,
                            const char *make, const char *model, int32_t transform) {
    (void)d; (void)o; (void)x; (void)y; (void)pw; (void)ph; (void)sub; (void)make; (void)model; (void)transform;
}
static void output_mode(void *d, struct wl_output *o, uint32_t flags, int32_t w, int32_t h, int32_t refresh) {
    (void)o;
    if (flags & WL_OUTPUT_MODE_CURRENT) { pt_out_w = w; pt_out_h = h; }
    if (g_globals) fprintf(stderr, "pt: output mode %dx%d @ %d mHz%s%s\n", w, h, refresh, flags & WL_OUTPUT_MODE_CURRENT ? " current" : "", flags & WL_OUTPUT_MODE_PREFERRED ? " preferred" : "");
}
static void output_done(void *d, struct wl_output *o) { (void)d; (void)o; }
static void output_scale(void *d, struct wl_output *o, int32_t f) { (void)d; (void)o; (void)f; }
static const struct wl_output_listener output_listener = { .geometry = output_geometry, .mode = output_mode, .done = output_done, .scale = output_scale };

static void wm_base_ping(void *data, struct xdg_wm_base *wm, uint32_t serial) { (void)data; xdg_wm_base_pong(wm, serial); }
static const struct xdg_wm_base_listener wm_base_listener = { .ping = wm_base_ping };

/* the compositor's events: what the socket holds is dispatched; then it waits up to timeout_ms for more */
void pt_pump(int timeout_ms) {
    if (!pt_dpy) return;
    wl_display_flush(pt_dpy);
    while (wl_display_prepare_read(pt_dpy) != 0) {       /* the queue holds events: dispatch them before waiting for more */
        if (wl_display_dispatch_pending(pt_dpy) < 0) { pt_quit = true; return; }
    }
    struct pollfd p = { wl_display_get_fd(pt_dpy), POLLIN, 0 };
    if (poll(&p, 1, timeout_ms) > 0) {
        if (wl_display_read_events(pt_dpy) < 0 || wl_display_dispatch_pending(pt_dpy) < 0) { pt_quit = true; return; }
    } else wl_display_cancel_read(pt_dpy);
    wl_display_flush(pt_dpy);
}

static bool connect_display(void) {
    if (g_connected) return true;
    pt_dpy = wl_display_connect(NULL);
    if (!pt_dpy) {
        const char *n = getenv("WAYLAND_DISPLAY"), *r = getenv("XDG_RUNTIME_DIR");
        pt_fail("no Wayland compositor (WAYLAND_DISPLAY=%s, XDG_RUNTIME_DIR=%s): %s", n ? n : "", r ? r : "", strerror(errno));
        return false;
    }
    struct wl_registry *reg = wl_display_get_registry(pt_dpy);
    wl_registry_add_listener(reg, &registry_listener, NULL);
    wl_display_roundtrip(pt_dpy);
    wl_display_roundtrip(pt_dpy);
    wl_registry_destroy(reg);
    if (!pt_compositor || !pt_shm || !pt_wm_base || !pt_viewporter) { pt_fail("the compositor has no wl_shm, xdg_wm_base or wp_viewporter"); return false; }
    xdg_wm_base_add_listener(pt_wm_base, &wm_base_listener, NULL);
    if (g_globals) wl_display_roundtrip(pt_dpy);
    pt_in_start();
    wl_display_roundtrip(pt_dpy);
    g_connected = true;
    return true;
}

/* SIGTERM (sway's kill, systemctl stop): the loop's own way out, which saves the tank first.
   A second one is taken at once: the tank may be busy in a long bake. */
static void on_signal(int sig) {
    if (pt_quit) { signal(sig, SIG_DFL); raise(sig); }
    pt_quit = true;
}

/* ================= SDL: init, time, the event loop ================= */
bool SDL_Init(SDL_InitFlags flags) {
    (void)flags;
    static bool once;
    if (!once) {
        once = true; signal(SIGPIPE, SIG_IGN); signal(SIGINT, on_signal); signal(SIGTERM, on_signal);
        g_globals = getenv("PT_RT_GLOBALS") != NULL;
#ifdef PT_WRAP_MEM
        atexit(copies_said);
#endif
    }
    return connect_display();
}
bool SDL_InitSubSystem(SDL_InitFlags flags) { (void)flags; return true; }
const char *SDL_GetError(void) { return g_err; }

bool SDL_SetHint(const char *name, const char *value) {
    if (name && value && !strcmp(name, SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES)) pt_audio_period(atoi(value));
    return true;
}

bool SDL_PollEvent(SDL_Event *event) {
    pt_pump(0);
    if (pt_quit && !g_quit_said) { g_quit_said = true; if (event) event->type = SDL_EVENT_QUIT; return true; }
    return false;
}
Uint32 SDL_GetTicks(void) { return (Uint32)(pt_now_ns() / 1000000u); }
Uint64 SDL_GetPerformanceCounter(void) { return pt_now_ns(); }
Uint64 SDL_GetPerformanceFrequency(void) { return 1000000000u; }
static uint64_t g_slept_ns;          /* the time the loop spent waiting (SDL_Delay): what a frame's gap was not work */
static uint64_t g_gate_ns;           /* when the loop's last wait ended: the frame after it began there, and its gate is 16 ms on */
static bool g_framed;                /* a frame was presented since: this wait follows it */

/* The simulator's loop draws a frame when 16 ms have passed since the last one began, then waits out the rest of
   those 16 ms (its wait), or the whole 16 ms again when the frame ran long. On the Surface RT a frame is longer
   than that, so after a frame the wait is the rest of its own gate only - and then until the compositor's frame
   callback says that frame is on the glass (pt_win_wait_frame): the next frame begins at a refresh and has the
   next one to be drawn in. */
void SDL_Delay(Uint32 ms) {
    uint64_t now = pt_now_ns(), t0 = now;
    int wait_ms = (int)ms;
    if (g_framed) {
        int64_t left_us = (int64_t)(g_gate_ns + 16000000ull) - (int64_t)now + 300000;   /* the gate's rest, a little over: the loop's 16 ms test must be met */
        int left_ms = left_us > 0 ? (int)(left_us / 1000000) : 0;
        if (left_ms < wait_ms) wait_ms = left_ms;
    }
    g_framed = false;
    pt_pump(pt_in_pending() ? 0 : wait_ms);
    if (!pt_in_pending() && !pt_win_paced()) pt_win_wait_frame(60);   /* (paced by the glass's refreshes: those say when, not the callbacks) */
    g_slept_ns += pt_now_ns() - t0;
    g_gate_ns = pt_now_ns();
    pt_win_gate(g_gate_ns);
}
float SDL_floorf(float x) { return floorf(x); }

/* ================= the window, its renderer ================= */
bool SDL_CreateWindowAndRenderer(const char *title, int width, int height, SDL_WindowFlags flags,
                                 SDL_Window **window, SDL_Renderer **renderer) {
    if (!pt_win_create(title, width, height, flags)) return false;
    if (window) *window = (SDL_Window *)1;        /* the one window: its handle is its presence */
    if (renderer) *renderer = (SDL_Renderer *)1;
    return true;
}
bool SDL_SetWindowFullscreen(SDL_Window *window, bool fullscreen) {
    (void)window; (void)fullscreen;
    xdg_toplevel_set_fullscreen(pt_win.xt, NULL);   /* the output the compositor picks */
    return true;
}
bool SDL_SyncWindow(SDL_Window *window) {
    (void)window;
    pt_win_wait_configured(1000);
    if (pt_dpy) wl_display_roundtrip(pt_dpy);
    return true;
}
bool SDL_GetWindowSize(SDL_Window *window, int *w, int *h) {
    (void)window;
    if (w) *w = pt_win.win_w;
    if (h) *h = pt_win.win_h;
    return pt_win.win_w > 0 && pt_win.win_h > 0;
}
float SDL_GetWindowPixelDensity(SDL_Window *window) { (void)window; return 1.0f; }
SDL_DisplayID SDL_GetPrimaryDisplay(void) { return 1; }
bool SDL_GetDisplayUsableBounds(SDL_DisplayID displayID, SDL_Rect *rect) {
    (void)displayID;
    int w = pt_out_w > 0 ? pt_out_w : pt_win.win_w, h = pt_out_h > 0 ? pt_out_h : pt_win.win_h;
    if (w <= 0 || h <= 0) return false;
    rect->x = 0; rect->y = 0; rect->w = w; rect->h = h;
    return true;
}
bool SDL_GetCurrentRenderOutputSize(SDL_Renderer *renderer, int *w, int *h) {
    (void)renderer;
    if (w) *w = pt_win.out_w;
    if (h) *h = pt_win.out_h;
    return pt_win.out_w > 0 && pt_win.out_h > 0;
}
bool SDL_RenderCoordinatesFromWindow(SDL_Renderer *renderer, float x, float y, float *ox, float *oy) {
    (void)renderer;
    if (pt_win.win_w <= 0 || pt_win.win_h <= 0 || pt_win.out_w <= 0 || pt_win.out_h <= 0) return false;
    *ox = x * pt_win.out_w / pt_win.win_w;
    *oy = y * pt_win.out_h / pt_win.win_h;
    return true;
}
bool SDL_SetRenderLogicalPresentation(SDL_Renderer *renderer, int w, int h, int mode) {
    (void)renderer; (void)w; (void)h; (void)mode;
    pt_win.logical = true;
    return pt_win_layout();
}
SDL_Texture *SDL_CreateTexture(SDL_Renderer *renderer, Uint32 format, int access, int w, int h) {
    (void)renderer; (void)format; (void)access;
    int i = pt_win.n_tex < 4 ? pt_win.n_tex++ : 0;
    pt_win.tex[i].w = w; pt_win.tex[i].h = h; pt_win.tex[i].pitch = 0; pt_win.tex[i].pixels = NULL;
    return (SDL_Texture *)&pt_win.tex[i];
}
bool SDL_SetTextureScaleMode(SDL_Texture *texture, SDL_ScaleMode scale_mode) { (void)texture; (void)scale_mode; return true; }
bool SDL_SetRenderDrawColor(SDL_Renderer *renderer, Uint8 r, Uint8 g, Uint8 b, Uint8 a) {
    (void)renderer; (void)a;
    pt_win.clear_px = (uint16_t)((r >> 3) << 11 | (g >> 2) << 5 | (b >> 3));
    return true;
}
/* the canvas is not copied here: the simulator draws its frame in the same
   breath (SDL_RenderTexture, then SDL_RenderPresent), so the pixels are read
   from the canvas into the frame buffer at the present */
bool SDL_UpdateTexture(SDL_Texture *texture, const SDL_Rect *rect, const void *pixels, int pitch) {
    (void)rect;
    struct pt_tex *tex = (struct pt_tex *)texture;
    tex->pixels = pixels; tex->pitch = pitch;
    return true;
}
bool SDL_RenderClear(SDL_Renderer *renderer) { (void)renderer; pt_win.clear_armed = true; return true; }
bool SDL_RenderTexture(SDL_Renderer *renderer, SDL_Texture *texture, const SDL_FRect *srcrect, const SDL_FRect *dstrect) {
    (void)renderer; (void)srcrect;
    struct pt_tex *tex = (struct pt_tex *)texture;
    if (tex->w != pt_win.tex_w || tex->h != pt_win.tex_h) {   /* the glass this frame is drawn for */
        pt_win.tex_w = tex->w; pt_win.tex_h = tex->h;
        if (!pt_win_layout()) return false;
    }
    pt_win.draw_tex = tex;
    pt_win.draw_dst = dstrect ? *dstrect : (SDL_FRect){ 0, 0, (float)pt_win.out_w, (float)pt_win.out_h };
    pt_win.draw_armed = true;
    return true;
}
bool SDL_RenderPresent(SDL_Renderer *renderer) {
    (void)renderer;
    uint64_t t0 = pt_now_ns();
    g_framed = true;
    bool ok = pt_win_present();
    uint64_t t1 = pt_now_ns();
    /* the frames, measured: their gaps (the judder), the present (the wait for the glass, the copy),
       the rest less the time the loop spent waiting - that is the tank and its frame, the CPU's work */
    static long stat_ms; static bool stat_init;
    if (!stat_init) { stat_init = true; stat_ms = getenv("PT_RT_STATS") ? atol(getenv("PT_RT_STATS")) : 0; }
    if (stat_ms > 0) {
        static uint64_t t_prev, t_rep, slept_prev; static unsigned n;
        static double gap, gap_max, pres, pres_max, busy, busy_max, wait, copy;
        uint64_t slept = g_slept_ns, waited = pt_wait_ns, copied = pt_copy_ns;
        if (t_prev) {
            double g = (t1 - t_prev) / 1e6, p = (t1 - t0) / 1e6, w = g - p - (slept - slept_prev) / 1e6;
            gap += g; if (g > gap_max) gap_max = g; pres += p; if (p > pres_max) pres_max = p;
            busy += w; if (w > busy_max) busy_max = w; n++;
        }
        t_prev = t1; slept_prev = slept;
        wait += (waited - wait_tot) / 1e6; copy += (copied - copy_tot) / 1e6; wait_tot = waited; copy_tot = copied;
        if (!t_rep) t_rep = t1;
        if (n && t1 - t_rep >= (uint64_t)stat_ms * 1000000u) {
            static unsigned shown0, dropped0;
            fprintf(stderr, "pt: %u frames, %.1f fps | gap %.1f ms (max %.1f) | work %.1f (max %.1f) | present wait %.1f, copy %.1f | shown %u, dropped %u\n",
                    n, n * 1000.0 / ((t1 - t_rep) / 1e6), gap / n, gap_max, busy / n, busy_max, wait / n, copy / n, pt_v_shown - shown0, pt_v_dropped - dropped0);
            shown0 = pt_v_shown; dropped0 = pt_v_dropped;
            n = 0; gap = gap_max = pres = pres_max = busy = busy_max = wait = copy = 0; t_rep = t1;
        }
    }
    return ok;
}

/* ================= the copies, measured (PT_WRAP_MEM=1 at the build): who copies what =================
   The linker's --wrap=memcpy brings every copy here. The big ones - a frame is 1.8 MB - are counted by
   the function that asked, and said at exit (PT_MEMTRACE=1): on ARM the caller's address is sound only
   inside the callee, not in a sampler's link register. */
#ifdef PT_WRAP_MEM
void *__real_memcpy(void *, const void *, size_t);
static struct { const void *caller; unsigned long calls, bytes; } big_copy[96];
static unsigned long small_copy[2];
void *__wrap_memcpy(void *dst, const void *src, size_t n) {
    if (n >= 256) {
        if (n < 4096) small_copy[0]++;
        else {
            if (n < 65536) small_copy[1]++;
            const void *caller = __builtin_return_address(0);
            for (unsigned i = 0; i < 96; i++)
                if (big_copy[i].caller == caller || !big_copy[i].caller) { big_copy[i].caller = caller; big_copy[i].calls++; big_copy[i].bytes += n; break; }
        }
    }
    return __real_memcpy(dst, src, n);
}
static void copies_said(void) {
    if (!getenv("PT_MEMTRACE")) return;
    FILE *m = fopen("/proc/self/maps", "r");        /* where the executable was loaded: the callers are said from it */
    char line[1024];
    if (m && fgets(line, sizeof line, m)) fprintf(stderr, "mc-base %s\n", strtok(line, "-"));
    if (m) fclose(m);
    for (unsigned i = 0; i < 96; i++)
        if (big_copy[i].calls) fprintf(stderr, "mc %lx %lu %lu\n", (unsigned long)big_copy[i].caller, big_copy[i].calls, big_copy[i].bytes);
    fprintf(stderr, "mc-small %lu %lu\n", small_copy[0], small_copy[1]);
}
#endif

/* ================= the finger, the keys ================= */
const bool *SDL_GetKeyboardState(int *numkeys) { if (numkeys) *numkeys = SDL_SCANCODE_COUNT; return pt_in_keys(); }
Uint32 SDL_GetMouseState(float *x, float *y) { return pt_in_mouse(x, y); }

/* ================= the sound ================= */
SDL_AudioStream *SDL_OpenAudioDeviceStream(SDL_AudioDeviceID devid, const SDL_AudioSpec *spec,
                                           SDL_AudioStreamCallback callback, void *userdata) {
    (void)devid;
    return pt_audio_open(spec, callback, userdata);
}
bool SDL_ResumeAudioStreamDevice(SDL_AudioStream *stream) { pt_audio_resume(stream); return true; }
void SDL_LockAudioStream(SDL_AudioStream *stream) { pt_audio_lock(stream); }
void SDL_UnlockAudioStream(SDL_AudioStream *stream) { pt_audio_unlock(stream); }
bool SDL_PutAudioStreamData(SDL_AudioStream *stream, const void *buf, int len) { return pt_audio_put(stream, buf, len); }
