/* pt_win.c - the wl_shm window the compositor scales.
 *
 * The simulator's frame (RGB565, the glass's px) is drawn into one of three
 * wl_shm buffers and committed; the compositor draws it on the output, which
 * is the only GPU work in the tank (one textured quad, on sway's renderer).
 * The tank draws straight into the buffer (rt/pt_tiles.h: pt_win_acquire hands
 * it the one the compositor is done with), so nothing is copied; the frame
 * that is not of the glass's own px is still copied in, whole.
 * When the compositor takes a frame to the glass it is busy for most of a
 * refresh (sway reads the buffer into a texture: 13 ms of a Cortex-A9 for
 * one of these), and the tank needs 5 ms to draw one. One after the other
 * they just miss every other refresh. So a frame is drawn while the
 * compositor is busy with the one before and committed just after a refresh
 * (wp_presentation says when the last one was shown): the compositor has a
 * whole refresh for it, and one frame is on the glass at each refresh.
 * A compositor that does not say (a desktop's) gets the frame at once, and
 * the tank is kept a frame ahead of the glass by the frame callbacks.
 * Three buffers: two may be with the compositor while one is drawn in.
 *
 * The frame's two sizes: the output is the glass's own px by default and
 * wp_viewporter has the compositor stretch it to the window (the Surface RT's
 * 1366 x 768 is the Tab5's 1280 x 720 at 15/14, and that is the copy, nothing
 * resampled on the CPU). PT_RT_SCALE=integer makes the output the window's
 * px instead: the simulator lays the glass 1:1 in it with black bars.
 *
 * The buffer's format is the compositor's to say: sway's (wlroots, GLES2)
 * takes RGB565, and the frame is a plain copy; a compositor without it (niri,
 * a desktop's) gets XRGB8888, the frame expanded into it. PT_RT_FORMAT=565 or
 * xrgb8888 chooses by hand.
 *
 * The frames as dmabufs (where the compositor takes them: zwp_linux_dmabuf_v1;
 * PT_RT_DMA=0 keeps wl_shm): each is a kernel dumb buffer - linear RGB565, a
 * few ioctls, no library - handed over as a dmabuf, and the compositor's GPU
 * reads it where it lies. The read of a wl_shm frame into a texture is gone
 * (11 ms of a refresh on the Surface RT's sway: 2 ms for a dmabuf), and with
 * it the need to say what changed: the compositor is told the whole frame.
 * What it costs is on the tank's side: the buffer is not in the CPU's cache (a
 * frame written into it as quick as ever, read back some four times slower),
 * so a frame that is read over would want a copy of the glass's in memory first.
 */
#define _GNU_SOURCE

#include "pt_internal.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#define NBUF            3
#define PRESENT_WAIT_MS 100    /* a compositor that answers nothing (the glass off, the window hidden) must not hang the tank */

struct buffer { struct wl_buffer *wl; uint16_t *px; bool busy, cleared; unsigned seq; int fd; void *map; size_t map_len; uint32_t handle; };   /* fd, map, handle: a dmabuf's own */

static struct {
    struct wl_callback *cb;   /* the last frame's callback, out until that frame is on the glass */
    unsigned latches;         /* frame callbacks come back: frames on the glass */
    unsigned commits;         /* frames committed */
    int  cfg_w, cfg_h;        /* the last configure's size (0: the compositor left it to the buffer) */
    bool committed_empty;     /* the first commit (no buffer) went out */
    bool configured;          /* and the compositor answered it */
    bool has_565, has_8888;   /* what wl_shm offered */
    uint32_t shm_format; int bpp;
    int  pool_fd; void *pool_mem; size_t buf_bytes;
    bool dma;                 /* the buffers are dmabufs (kernel dumb buffers), not wl_shm's */
    int  drm_fd; char drm_path[32]; bool dma_off;   /* the DRM device they are made on; it was tried, and the compositor would not take them */
    struct buffer bufs[NBUF];
    unsigned seq;           /* each buffer's use, counted: the one out longest is taken first */
    int  direct;            /* the buffer the tank is drawing this frame in (-1: none) */
    /* the frame's damage, as the tank says it (rt/pt_tiles.h): the compositor reads those blocks alone */
    struct pt_dmg { int16_t x, y, w, h; } dmg[256];
    int  n_dmg; bool dmg_all;
    /* wp_presentation: when the last frame was shown, and how long a refresh is */
    uint64_t v_last, v_period, v_commit_us[64];
    unsigned v_n, v_held, v_discarded;
    uint16_t *scratch;        /* the frame in RGB565, for a compositor that takes XRGB8888 */
    /* the trace (PT_RT_TRACE=1): each frame's gate (when the loop's wait before it ended), its commit, its callback */
    bool trace; uint64_t trace_ns, gate_ns, commit_ns;
} g = { .pool_fd = -1, .direct = -1, .drm_fd = -1 };
static void said(const char *what, int b, uint64_t t0);
void pt_win_gate(uint64_t ns) { g.gate_ns = ns; said("gt", -1, 0); }   /* the loop's wait ended: a frame begins */

uint64_t pt_wait_ns, pt_copy_ns;   /* the present's two parts, for the frame line (pt_sdl.c) */
unsigned pt_v_shown, pt_v_dropped;  /* the compositor's word on the frames: shown, passed over (wp_presentation) */

static void frame_clear(uint16_t *d) {
    size_t n = (size_t)pt_win.out_w * pt_win.out_h;
    for (size_t i = 0; i < n; i++) d[i] = pt_win.clear_px;
}

/* the glass into a frame, nearest. The canvas whole and at 1:1 is its rows copied; anything else is sampled.
   Every px is written when the glass covers the frame, so no clear is under it. */
static void frame_draw(uint16_t *d, bool clear_armed, bool *cleared) {
    const struct pt_tex *t = pt_win.draw_tex;
    const SDL_FRect *r = &pt_win.draw_dst;
    int ow = pt_win.out_w, oh = pt_win.out_h, sp = t->pitch > 0 ? t->pitch / 2 : t->w;
    int x0 = r->x > 0 ? (int)ceilf(r->x) : 0, y0 = r->y > 0 ? (int)ceilf(r->y) : 0;
    int x1 = r->x + r->w < ow ? (int)floorf(r->x + r->w) : ow, y1 = r->y + r->h < oh ? (int)floorf(r->y + r->h) : oh;
    if (x0 >= x1 || y0 >= y1) { if (clear_armed || !*cleared) frame_clear(d); return; }
    bool whole = x0 == 0 && y0 == 0 && x1 == ow && y1 == oh;
    if (whole) *cleared = true;
    else if (clear_armed || !*cleared) frame_clear(d);
    if (whole && t->w == ow && t->h == oh) {
        if (sp == ow) memcpy(d, t->pixels, (size_t)ow * oh * 2);
        else for (int y = 0; y < oh; y++) memcpy(d + (size_t)y * ow, (const uint16_t *)t->pixels + (size_t)y * sp, (size_t)ow * 2);
        return;
    }
    for (int y = y0; y < y1; y++) {
        int sy = (int)((y - r->y) * t->h / r->h); if (sy < 0) sy = 0; if (sy >= t->h) sy = t->h - 1;
        const uint16_t *row = (const uint16_t *)t->pixels + (size_t)sy * sp;
        uint16_t *p = d + (size_t)y * ow;
        float sx = (x0 - r->x) * t->w / r->w, step = (float)t->w / r->w;
        for (int x = x0; x < x1; x++, sx += step) {
            int ix = (int)sx; if (ix < 0) ix = 0; if (ix >= t->w) ix = t->w - 1;
            p[x] = row[ix];
        }
    }
}

/* RGB565 to XRGB8888, each channel's top bits repeated into its bottom (so white stays white) */
static void expand(uint32_t *d, const uint16_t *s, size_t n) {
    for (size_t i = 0; i < n; i++) {
        unsigned p = s[i], r = p >> 11 & 31, gg = p >> 5 & 63, b = p & 31;
        d[i] = 0xFF000000u | (r * 33u >> 2) << 16 | (gg * 65u >> 4) << 8 | (b * 33u >> 2);
    }
}

bool pt_win_layout(void) {
    int tw = pt_win.tex_w, th = pt_win.tex_h;
    if (tw <= 0 || th <= 0 || !pt_win.vp) return false;
    /* the window is what the compositor made of it; before it says (a window of its own), the glass's size */
    if (g.cfg_w > 0 && g.cfg_h > 0) { pt_win.win_w = g.cfg_w; pt_win.win_h = g.cfg_h; }
    else { pt_win.win_w = tw; pt_win.win_h = th; }
    int ww = pt_win.win_w, wh = pt_win.win_h;
    const char *scale = getenv("PT_RT_SCALE");
    bool integer = scale && !strcmp(scale, "integer");
    long long wide = (long long)ww * th, high = (long long)wh * tw;   /* wide > high: the window is the wider of the two shapes */
    if (integer) { pt_win.out_w = ww; pt_win.out_h = wh; }                        /* the screen's px: the glass 1:1 in it, bars round it */
    else if (pt_win.logical || wide <= high + wide / 50) { pt_win.out_w = tw; pt_win.out_h = th; }   /* the glass's shape, within 2 %: its px, stretched */
    else { pt_win.out_w = (int)lround((double)th * ww / wh); pt_win.out_h = th; }  /* wider: its height, the simulator's bars at the sides */
    wp_viewport_set_destination(pt_win.vp, ww, wh);
    return true;
}

static void shm_format(void *data, struct wl_shm *shm, uint32_t format) {
    (void)data; (void)shm;
    if (format == WL_SHM_FORMAT_RGB565) g.has_565 = true;
    else if (format == WL_SHM_FORMAT_XRGB8888) g.has_8888 = true;
}
static const struct wl_shm_listener shm_listener = { .format = shm_format };
void pt_win_shm_listen(void) {
    /* with the bind, not later: the compositor tells what wl_shm takes at once, and a listener that comes
       after it has been told hears nothing (the Surface RT's first frames went the XRGB8888 way for that) */
    wl_shm_add_listener(pt_shm, &shm_listener, NULL);
}

static void buffer_release(void *data, struct wl_buffer *wl) { (void)wl; said("rl", (int)((struct buffer *)data - g.bufs), 0); ((struct buffer *)data)->busy = false; }
static const struct wl_buffer_listener buffer_listener = { .release = buffer_release };

/* ==== the frames as dmabufs ==== */
/* the kernel's words for a dumb buffer: linear, the CPU's to map, a dmabuf once exported */
struct drm_create_dumb { uint32_t height, width, bpp, flags, handle, pitch; uint64_t size; };
struct drm_map_dumb { uint32_t handle, pad; uint64_t offset; };
struct drm_destroy_dumb { uint32_t handle; };
struct drm_prime { uint32_t handle, flags; int32_t fd; };
#define DRM_CREATE_DUMB _IOWR('d', 0xb2, struct drm_create_dumb)
#define DRM_MAP_DUMB    _IOWR('d', 0xb3, struct drm_map_dumb)
#define DRM_DESTROY_DUMB _IOWR('d', 0xb4, struct drm_destroy_dumb)
#define DRM_PRIME_TO_FD _IOWR('d', 0x2d, struct drm_prime)
#define FOURCC_RGB565 0x36314752u   /* "RG16", as the compositor names the format */

struct made { struct wl_buffer *wl; bool failed; };
static void params_created(void *data, struct zwp_linux_buffer_params_v1 *p, struct wl_buffer *wl) { (void)p; ((struct made *)data)->wl = wl; }
static void params_failed(void *data, struct zwp_linux_buffer_params_v1 *p) { (void)p; ((struct made *)data)->failed = true; }
static const struct zwp_linux_buffer_params_v1_listener params_listener = { .created = params_created, .failed = params_failed };

/* a DRM device that makes a buffer: a render node's, else a card's (the Surface RT: renderD128, card1) */
static int drm_open(void) {
    static const char *const kinds[] = { "renderD", "card" };
    for (unsigned k = 0; k < sizeof kinds / sizeof kinds[0]; k++) {
        DIR *dir = opendir("/dev/dri");
        struct dirent *e;
        if (!dir) break;
        while ((e = readdir(dir))) {
            struct drm_create_dumb c = { .width = 16, .height = 16, .bpp = 16 };
            struct drm_destroy_dumb d;
            char path[64]; int fd;
            if (strncmp(e->d_name, kinds[k], strlen(kinds[k]))) continue;
            snprintf(path, sizeof path, "/dev/dri/%s", e->d_name);
            fd = open(path, O_RDWR | O_CLOEXEC);
            if (fd < 0) continue;
            if (ioctl(fd, DRM_CREATE_DUMB, &c) < 0) { close(fd); continue; }
            d.handle = c.handle;
            ioctl(fd, DRM_DESTROY_DUMB, &d);
            snprintf(g.drm_path, sizeof g.drm_path, "%s", e->d_name);
            return fd;
        }
        closedir(dir);
    }
    errno = ENODEV;
    return -1;
}

/* the buffers there now, let go. (A dmabuf's stays while the compositor holds its own end of it.) */
static void buffers_drop(void) {
    for (int i = 0; i < NBUF; i++) {
        struct buffer *b = &g.bufs[i];
        struct drm_destroy_dumb d = { .handle = b->handle };
        if (b->wl) wl_buffer_destroy(b->wl);
        b->wl = NULL; b->px = NULL;
        if (b->map) munmap(b->map, b->map_len);
        if (b->fd >= 0) close(b->fd);
        if (b->handle && g.drm_fd >= 0) ioctl(g.drm_fd, DRM_DESTROY_DUMB, &d);
        b->map = NULL; b->map_len = 0; b->fd = -1; b->handle = 0;
    }
}

/* NBUF frames of the glass's own px, each a dumb buffer (linear RGB565, drawn in by the CPU) the compositor
   is handed as a dmabuf. 0: it took them all. */
static int pool_dma(void) {
    if (g.drm_fd < 0 && (g.drm_fd = drm_open()) < 0) { fprintf(stderr, "pt: no DRM device that makes a buffer (%s)\n", strerror(errno)); return -1; }
    for (int i = 0; i < NBUF; i++) {
        struct buffer *b = &g.bufs[i];
        struct zwp_linux_buffer_params_v1 *pr;
        uint64_t t0;
        struct drm_create_dumb c = { .width = (uint32_t)pt_win.out_w, .height = (uint32_t)pt_win.out_h, .bpp = 16 };
        struct drm_map_dumb m = { .handle = 0 };
        struct drm_prime p = { .handle = 0, .flags = O_CLOEXEC, .fd = -1 };
        struct made made = { NULL, false };
        b->fd = -1;
        if (ioctl(g.drm_fd, DRM_CREATE_DUMB, &c) < 0 || c.pitch != (uint32_t)pt_win.out_w * 2) goto no;
        m.handle = p.handle = c.handle;
        if (ioctl(g.drm_fd, DRM_MAP_DUMB, &m) < 0) goto no;
        b->map = mmap(NULL, c.size, PROT_READ | PROT_WRITE, MAP_SHARED, g.drm_fd, m.offset);
        if (b->map == MAP_FAILED) { b->map = NULL; goto no; }
        b->map_len = c.size; b->handle = c.handle; b->px = b->map;
        if (ioctl(g.drm_fd, DRM_PRIME_TO_FD, &p) < 0 || p.fd < 0) goto no;
        b->fd = p.fd;
        /* and the compositor's word on it: RGB565, no modifier said (the driver's own, linear here) */
        pr = zwp_linux_dmabuf_v1_create_params(pt_dmabuf);
        zwp_linux_buffer_params_v1_add_listener(pr, &params_listener, &made);
        zwp_linux_buffer_params_v1_add(pr, b->fd, 0, 0, c.pitch, 0x00ffffff, 0xffffffff);
        zwp_linux_buffer_params_v1_create(pr, pt_win.out_w, pt_win.out_h, FOURCC_RGB565, 0);
        t0 = pt_now_ns();
        while (!made.wl && !made.failed && (pt_now_ns() - t0) / 1000000 < 500) pt_pump(10);
        zwp_linux_buffer_params_v1_destroy(pr);
        if (!made.wl) { errno = made.failed ? EPROTO : ETIMEDOUT; goto no; }
        b->wl = made.wl;
        wl_buffer_add_listener(b->wl, &buffer_listener, b);
        b->busy = false; b->cleared = false; b->seq = 0;
        continue;
no:
        fprintf(stderr, "pt: dmabuf frame %d: %s\n", i, strerror(errno));
        buffers_drop();
        return -1;
    }
    fprintf(stderr, "pt: the glass %dx%d in a %dx%d window: dmabuf RGB565 (%s), %d frames of %ld KB\n",
            pt_win.tex_w, pt_win.tex_h, pt_win.win_w, pt_win.win_h, g.drm_path, NBUF, (long)((size_t)pt_win.out_w * pt_win.out_h * 2 / 1024));
    return 0;
}

static void pool(void) {
    const char *want = getenv("PT_RT_FORMAT");
    bool direct = g.has_565 && !(want && !strcmp(want, "xrgb8888"));
    if (want && !strcmp(want, "565")) direct = true;
    g.shm_format = direct ? WL_SHM_FORMAT_RGB565 : WL_SHM_FORMAT_XRGB8888;
    g.bpp = direct ? 2 : 4;
    size_t bytes = (size_t)pt_win.out_w * pt_win.out_h * g.bpp;
    /* the frames as dmabufs: RGB565, the glass's own px, a compositor that takes them (and not PT_RT_DMA=0) */
    const char *dma = getenv("PT_RT_DMA");
    bool as_dma = pt_dmabuf && direct && !g.dma_off && pt_win.out_w == pt_win.tex_w && pt_win.out_h == pt_win.tex_h && !(dma && !strcmp(dma, "0"));
    if (bytes == g.buf_bytes && as_dma == g.dma) return;
    buffers_drop();
    if (g.pool_mem) { munmap(g.pool_mem, g.buf_bytes * NBUF); g.pool_mem = NULL; }
    if (g.pool_fd >= 0) { close(g.pool_fd); g.pool_fd = -1; }
    free(g.scratch); g.scratch = NULL;
    g.buf_bytes = 0; g.dma = false;
    if (as_dma) {
        if (pool_dma() == 0) { g.dma = true; g.buf_bytes = bytes; return; }
        g.dma_off = true;
    }
    if (!direct && !(g.scratch = malloc((size_t)pt_win.out_w * pt_win.out_h * 2))) { pt_fail("no room for the frame"); return; }
    int fd = memfd_create("pocket-tank", 0);
    if (fd < 0) { char path[] = "/tmp/pocket-tank.XXXXXX"; fd = mkstemp(path); if (fd >= 0) unlink(path); }
    if (fd < 0 || ftruncate(fd, (off_t)(bytes * NBUF)) < 0) { if (fd >= 0) close(fd); pt_fail("shm: no room for the frames"); return; }
    g.pool_fd = fd;
    g.pool_mem = mmap(NULL, bytes * NBUF, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (g.pool_mem == MAP_FAILED) { g.pool_mem = NULL; pt_fail("shm: mmap failed"); return; }
    struct wl_shm_pool *p = wl_shm_create_pool(pt_shm, fd, bytes * NBUF);
    for (int i = 0; i < NBUF; i++) {
        g.bufs[i].px = (uint16_t *)((char *)g.pool_mem + i * bytes);
        g.bufs[i].wl = wl_shm_pool_create_buffer(p, i * bytes, pt_win.out_w, pt_win.out_h, pt_win.out_w * g.bpp, g.shm_format);
        wl_buffer_add_listener(g.bufs[i].wl, &buffer_listener, &g.bufs[i]);
        g.bufs[i].busy = false; g.bufs[i].cleared = false; g.bufs[i].seq = 0;
    }
    wl_shm_pool_destroy(p);
    g.direct = -1;
    g.buf_bytes = bytes;
    fprintf(stderr, "pt: the glass %dx%d in a %dx%d window: wl_shm %s, %d frames of %ld KB\n",
            pt_win.tex_w, pt_win.tex_h, pt_win.win_w, pt_win.win_h, direct ? "RGB565" : "XRGB8888", NBUF, (long)(bytes / 1024));
}

static void toplevel_configure(void *data, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *states) {
    (void)data; (void)t; (void)states;
    g.cfg_w = w; g.cfg_h = h;
}
static void toplevel_close(void *data, struct xdg_toplevel *t) { (void)data; (void)t; pt_quit = true; }
static const struct xdg_toplevel_listener toplevel_listener = { .configure = toplevel_configure, .close = toplevel_close };

static void surface_configure(void *data, struct xdg_surface *xs, uint32_t serial) {
    (void)data;
    xdg_surface_ack_configure(xs, serial);
    pt_win_layout();
    g.configured = true;
}
static const struct xdg_surface_listener surface_listener = { .configure = surface_configure };

/* PT_RT_TRACE=1, one line an event (us since the first): ck = a frame committed (its number, how long since the loop's
   gate it was drawn, how long its buffer was waited for), cb = the compositor's frame callback for frame n (shown),
   rl = the compositor let buffer b go, ac = the tank took buffer b for a frame (after how long a wait),
   gt = the loop's wait ended and a frame began */
/* a frame was shown (wp_presentation): the refresh it was shown in, and how long a refresh is */
static void fb_sync_output(void *data, struct wp_presentation_feedback *f, struct wl_output *o) { (void)data; (void)f; (void)o; }
/* (the event's shape is its protocol file's: the device's wayland-protocols, 1.49, tells the seconds in two words and the flags last) */
static void fb_presented(void *data, struct wp_presentation_feedback *f, uint32_t sec_hi, uint32_t sec_lo, uint32_t nsec, uint32_t refresh,
                         uint32_t seq_hi, uint32_t seq_lo, uint32_t flags) {
    (void)flags; (void)seq_hi; (void)seq_lo;
    unsigned n = (unsigned)(uintptr_t)data >> 1;              /* the frame's number, on the feedback's back */
    bool held = (uintptr_t)data & 1;                         /* ... and whether its commit waited for a refresh */
    g.v_last = (((uint64_t)sec_hi << 32) | sec_lo) * 1000000000ull + nsec;
    if (refresh) g.v_period = refresh;
    g.v_n++;
    pt_v_shown++;                                  /* the frame line's: what came to the glass, what was passed over */
    if (held) g.v_held++;
    if (g.trace) fprintf(stderr, "pv %u %llu %llu %llu\n", n, (unsigned long long)((pt_now_ns() - g.trace_ns) / 1000),
                         (unsigned long long)((g.v_last - g.trace_ns) / 1000), (unsigned long long)g.v_commit_us[n & 63]);
    wp_presentation_feedback_destroy(f);
}
static void fb_discarded(void *data, struct wp_presentation_feedback *f) {
    (void)data;
    g.v_n++; g.v_discarded++; pt_v_dropped++;
    if (g.trace) fprintf(stderr, "ds %u %llu\n", (unsigned)((uintptr_t)data >> 1), (unsigned long long)((pt_now_ns() - g.trace_ns) / 1000));
    wp_presentation_feedback_destroy(f);
}
static const struct wp_presentation_feedback_listener fb_listener = { .sync_output = fb_sync_output, .presented = fb_presented, .discarded = fb_discarded };

static void frame_done(void *data, struct wl_callback *cb, uint32_t serial) {
    (void)serial;
    unsigned n = (unsigned)(uintptr_t)data;
    g.latches++;                              /* that frame is on the glass */
    wl_callback_destroy(cb);
    if (g.trace) fprintf(stderr, "cb %u %llu\n", n, (unsigned long long)((pt_now_ns() - g.trace_ns) / 1000));
    (void)cb;
}
static const struct wl_callback_listener frame_listener = { .done = frame_done };
static void said(const char *what, int b, uint64_t t0) { if (g.trace) fprintf(stderr, "%s %d %llu %llu\n", what, b, (unsigned long long)((pt_now_ns() - g.trace_ns) / 1000), t0 ? (unsigned long long)((pt_now_ns() - t0) / 1000) : 0); }

bool pt_win_create(const char *title, int w, int h, SDL_WindowFlags flags) {
    (void)flags;
    pt_win.tex_w = w; pt_win.tex_h = h;
    g.trace = getenv("PT_RT_TRACE") != NULL;
    g.trace_ns = g.trace ? pt_now_ns() : 0;
    wl_display_roundtrip(pt_dpy);                 /* what wl_shm offered, before a frame is made */
    pt_win.surface = wl_compositor_create_surface(pt_compositor);
    pt_win.xs = xdg_wm_base_get_xdg_surface(pt_wm_base, pt_win.surface);
    xdg_surface_add_listener(pt_win.xs, &surface_listener, NULL);
    pt_win.xt = xdg_surface_get_toplevel(pt_win.xs);
    xdg_toplevel_add_listener(pt_win.xt, &toplevel_listener, NULL);
    xdg_toplevel_set_title(pt_win.xt, title);
    const char *app_id = getenv("PT_RT_APP_ID");
    xdg_toplevel_set_app_id(pt_win.xt, app_id && *app_id ? app_id : "pocket-tank");
    pt_win.vp = wp_viewporter_get_viewport(pt_viewporter, pt_win.surface);
    return pt_win_layout();
}

bool pt_win_wait_configured(int timeout_ms) {
    if (!g.committed_empty) {
        g.committed_empty = true; g.configured = false;
        wl_surface_commit(pt_win.surface);          /* the first commit carries no buffer: the compositor answers with a configure */
    }
    uint64_t t0 = pt_now_ns();
    while (!g.configured && !pt_quit && (pt_now_ns() - t0) / 1000000 < (uint64_t)timeout_ms) pt_pump(20);
    return g.configured;
}

void pt_win_wait_frame(int timeout_ms) {
    /* The tank is a frame ahead of the glass at most: after a frame is committed, the loop's wait ends when the
       frame before it is on the glass (its callback), so while the compositor takes that one the next is drawn.
       Two out at once would be a third of a second of lag behind a finger for nothing. A compositor that takes
       longer than that to answer is not waited for: the frame is taken as shown. */
    uint64_t t0 = pt_now_ns();
    while (!pt_quit && g.commits - g.latches > 1) {
        if ((pt_now_ns() - t0) / 1000000 >= (uint64_t)timeout_ms) { g.latches = g.commits - 1; return; }
        pt_pump(5);
        if (pt_in_pending()) break;             /* a finger: the loop hears it now, and waits again after */
    }
}

/* The frame is ready. When the compositor says when its refreshes are (wp_presentation), the commit waits for the
   middle of a refresh's span. The compositor reads the tank's latest frame shortly after a refresh and shows it at the
   next one (sway, measured on the Surface RT: a frame is on the glass two refreshes after the one its commit followed,
   whatever the hour of the commit in between - and one committed just after a refresh is read one refresh later still,
   a window behind). A commit in the middle of a span is sure of its window, whatever the jitter on either side; the
   tank's own pace (16 ms) is a shade quicker than the glass (16.2), so without this the frames drift through the
   refreshes: a window with two (one dropped), a window with none (a frame shown twice).
   Says whether it waited. A compositor that never told, or that stopped showing (the glass off), is not waited for. */
static bool wait_slot(void) {
    if (!pt_pres || g.v_n < 2 || !g.v_period || pt_quit) return false;
    { const char *off = getenv("PT_RT_PACE"); if (off && !strcmp(off, "0")) return false; }   /* (a measurement: commits at once) */
    int64_t period = (int64_t)g.v_period;
    int64_t since = (int64_t)pt_now_ns() - (int64_t)g.v_last;
    if (since < 0 || since > 1000000000ll) return false;
    int64_t k = (since + 1000000ll) / period;                 /* the latest refresh (the word of it comes a little after it) */
    int64_t vblank = (int64_t)g.v_last + k * period;         /* ... and the next one is a period on */
    if (since - k * period > period - 2000000ll) { vblank += period; k++; }   /* ready within 2 ms of one: that one's wake, not its fall */
    static int64_t slot_ns = -1;                    /* PT_RT_SLOT=<ms>: where in the span to aim (a measurement; a half by default) */
    if (slot_ns < 0) { const char *s = getenv("PT_RT_SLOT"); slot_ns = s ? (int64_t)(atof(s) * 1000000.0) : period / 2; }
    int64_t target = vblank + (slot_ns < period ? slot_ns : period / 2);
    if (target - (int64_t)pt_now_ns() < 2500000ll) target = vblank + 2500000ll;   /* just after a refresh: 2 ms clear of it - a frame offered on the stroke is the one the compositor misses (one in six on the Surface RT) */
    if (target <= (int64_t)pt_now_ns()) return false;
    pt_wait_ns += (uint64_t)(target - (int64_t)pt_now_ns());  /* the frame line's: the wait for the glass's turn */
    while (!pt_quit && (int64_t)pt_now_ns() < target) {
        int64_t left = target - (int64_t)pt_now_ns();
        pt_pump(left > 2000000 ? (int)(left / 1000000) : 1);
    }
    return true;
}
bool pt_win_paced(void) { return pt_pres && g.v_n >= 2 && g.v_period; }

/* the buffer the compositor is done with that was used longest ago. None: a wait for one (the compositor has them
   all) - a compositor that answers nothing is not waited on for good: the oldest is taken and written under. -1: out */
static int pick(void) {
    uint64_t t0 = pt_now_ns();
    for (;;) {
        int best = -1;
        for (int b = 0; b < NBUF; b++)
            if (g.bufs[b].wl && !g.bufs[b].busy && (best < 0 || g.bufs[b].seq < g.bufs[best].seq)) best = b;
        if (best < 0 && (pt_now_ns() - t0) / 1000000 >= PRESENT_WAIT_MS * 10) {
            for (int b = 0; b < NBUF; b++) if (g.bufs[b].wl && (best < 0 || g.bufs[b].seq < g.bufs[best].seq)) best = b;
            pt_wait_ns += pt_now_ns() - t0;
            if (best >= 0) g.bufs[best].seq = ++g.seq;
            return best;
        }
        if (best >= 0) { g.bufs[best].seq = ++g.seq; pt_wait_ns += pt_now_ns() - t0; return best; }
        if (pt_quit) return -1;
        pt_pump(5);
    }
}

/* ==== a frame drawn into the buffer itself (rt/pt_tiles.h) ==== */
/* What the window tells the compositor to read of a wl_shm frame (PT_RT_DMG, a measurement: full, blocks, band<n>):
   one box round the tile blocks of each band of tile rows, a row's band by default (measured the best on the Surface
   RT: 20 rectangles, a quarter of the frame). The compositor's cost there is so many rectangles - each an upload of
   its own - and so much area. (A dmabuf frame is not read by the compositor: it is told the whole frame.) */
static int g_dmg_band = 1; static bool g_dmg_read;   /* a band's tile rows (one, measured the best on the Surface RT); -1: the whole frame, -2: the blocks as they come */
static int t_acquire(void *ud) {
    pt_win_wait_configured(500);
    pt_win_layout();
    pool();
    /* only a frame of the glass's own px, in RGB565, is the canvas: anything else the simulator draws in a canvas
       of its own and the present scales it in */
    if (!g.buf_bytes || g.bpp != 2 || pt_win.out_w != pt_win.tex_w || pt_win.out_h != pt_win.tex_h) return -1;
    uint64_t t0 = pt_now_ns();
    int b = pick();
    if (b < 0) return -1;
    said("ac", b, t0);
    g.bufs[b].busy = true;                     /* drawn in from now to its commit */
    g.direct = b;
    g.n_dmg = 0; g.dmg_all = false;            /* (the blocks it is told of until its commit) */
    if (!g_dmg_read) {
        g_dmg_read = true; const char *d = getenv("PT_RT_DMG");
        if (d) g_dmg_band = !strcmp(d, "full") ? -1 : !strcmp(d, "blocks") ? -2 : !strncmp(d, "band", 4) ? atoi(d + 4) : 1;
    }
    return b;
}
static uint16_t *t_px(void *ud, int i) { (void)ud; return i >= 0 && i < NBUF ? g.bufs[i].px : NULL; }
static void t_damage(void *ud, int x, int y, int w, int h) {
    (void)ud;
    if (w < 0 || g_dmg_band == -1 || g.n_dmg == (int)(sizeof g.dmg / sizeof g.dmg[0])) { g.dmg_all = true; g.n_dmg = 0; return; }
    g.dmg[g.n_dmg++] = (struct pt_dmg){ (int16_t)x, (int16_t)y, (int16_t)w, (int16_t)h };
}
/* What the window says of the blocks: for each band of tile rows that has any, one box round them. The band is as
   wide as costs least - the compositor's cost is so many rectangles (each an upload of its own: about 0.4 ms on the
   Surface RT) and so much area (a whole frame's is 11 ms) - so a few fish in open water are a few boxes and a bed
   of grass in flower is one. (PT_RT_DMG=band<n> holds the band at n tile rows; blocks: as they came; full: the whole
   frame.) */
#define DMG_TILE 32
static void t_dmg_group(const int16_t rx[720 / DMG_TILE + 1][2], int band, struct pt_dmg *r, int *n, long *area) {
    *n = 0; *area = 0;
    int rows = (720 + DMG_TILE - 1) / DMG_TILE;
    for (int b = 0; b * band < rows; b++) {
        int x0 = 1 << 30, x1 = -1, ty0 = -1, ty1 = -1;
        for (int ty = b * band; ty < (b + 1) * band && ty < rows; ty++) {
            if (rx[ty][0] < 0) continue;
            if (rx[ty][0] < x0) x0 = rx[ty][0];
            if (rx[ty][1] > x1) x1 = rx[ty][1];
            if (ty0 < 0) ty0 = ty;
            ty1 = ty;
        }
        if (ty0 < 0) continue;
        int h = ty1 * DMG_TILE + (ty1 * DMG_TILE + DMG_TILE <= 720 ? DMG_TILE : 720 - ty1 * DMG_TILE) - ty0 * DMG_TILE;
        r[(*n)++] = (struct pt_dmg){ (int16_t)x0, (int16_t)(ty0 * DMG_TILE), (int16_t)(x1 - x0), (int16_t)h };
        *area += (long)(x1 - x0) * h;
    }
}
static int t_dmg_out(const struct pt_dmg **out) {
    static struct pt_dmg r[64];
    if (g_dmg_band == -2 || g.dmg_all) { *out = g.dmg; return g.dmg_all ? -1 : g.n_dmg; }
    int16_t rx[720 / DMG_TILE + 1][2];
    for (int ty = 0; ty < (int)(sizeof rx / sizeof rx[0]); ty++) rx[ty][0] = -1;
    for (int i = 0; i < g.n_dmg; i++) {
        const struct pt_dmg *q = &g.dmg[i];
        for (int ty = q->y / DMG_TILE; ty <= (q->y + q->h - 1) / DMG_TILE; ty++) {
            if (rx[ty][0] < 0 || q->x < rx[ty][0]) rx[ty][0] = (int16_t)q->x;
            if (q->x + q->w > rx[ty][1]) rx[ty][1] = (int16_t)(q->x + q->w);
        }
    }
    int m; long a;
    t_dmg_group(rx, g_dmg_band, r, &m, &a);
    *out = r; return m;
}
const struct pt_t_bufs pt_win_t_bufs = { t_acquire, t_px, t_damage };
bool pt_win_direct(const void *pixels) { return g.direct >= 0 && g.bufs[g.direct].px == pixels; }

bool pt_win_present(void) {
    pt_win_wait_configured(500);
    if (g.direct < 0) pool();                  /* (the frame drawn in a buffer has its pool: made when the buffer was handed out) */
    if (!g.buf_bytes) return pt_fail("no frame buffer"), false;
    uint64_t t1 = pt_now_ns();
    struct buffer *bf;
    int b = -1;
    if (g.direct >= 0) {                       /* the frame was drawn into it: nothing to copy */
        bf = &g.bufs[g.direct];
        g.direct = -1;
        if (g.bpp == 2 && pt_win.draw_armed && pt_win.draw_tex->pixels == (const void *)bf->px) bf->cleared = true;
        else b = (int)(bf - g.bufs);           /* (not the frame: drawn in as any other) */
    } else { b = pick(); if (b < 0) return true; bf = &g.bufs[b]; }
    if (b >= 0) {
        if (g.bpp == 2) {                                     /* RGB565: the frame is written into the buffer itself */
            if (pt_win.draw_armed) frame_draw(bf->px, pt_win.clear_armed, &bf->cleared);
            else { frame_clear(bf->px); bf->cleared = true; }
        } else {                                              /* XRGB8888: the frame in RGB565, then whole, expanded */
            bool cleared = false;
            if (pt_win.draw_armed) frame_draw(g.scratch, pt_win.clear_armed, &cleared);
            else frame_clear(g.scratch);
            expand((uint32_t *)bf->px, g.scratch, (size_t)pt_win.out_w * pt_win.out_h);
            bf->cleared = true;
        }
    }
    pt_win.clear_armed = pt_win.draw_armed = false;
    wl_surface_attach(pt_win.surface, bf->wl, 0, 0);
    /* What of the buffer is new (buffer px: the viewport scales the buffer whole). A frame copied in is whole; a
       frame drawn into the buffer says its blocks - wlroots reads those alone into the surface's texture, and
       nothing else of the buffer: so a buffer is right outside its blocks or the glass keeps what was there. */
    const struct pt_dmg *d; int nd = t_dmg_out(&d);
    if (b >= 0 || nd < 0 || g.dma) {                /* (a dmabuf is read where it lies: nothing is told of its blocks) */ wl_surface_damage_buffer(pt_win.surface, 0, 0, INT32_MAX, INT32_MAX); if (g.trace) fprintf(stderr, "dm 0 1 100\n"); }
    else {
        int area = 0;
        for (int i = 0; i < nd; i++) { wl_surface_damage_buffer(pt_win.surface, d[i].x, d[i].y, d[i].w, d[i].h); area += d[i].w * d[i].h; }
        if (g.trace) fprintf(stderr, "dm %d 0 %d\n", nd, area / (1280 * 72));
    }
    g.cb = wl_surface_frame(pt_win.surface); /* asked with the commit: it comes back when this frame is on the glass */
    wl_callback_add_listener(g.cb, &frame_listener, (void *)(uintptr_t)(g.commits + 1));
    bool slot = wait_slot();
    if (pt_pres) {
        struct wp_presentation_feedback *f = wp_presentation_feedback(pt_pres, pt_win.surface);
        wp_presentation_feedback_add_listener(f, &fb_listener, (void *)(uintptr_t)(g.commits * 2 + (slot ? 1 : 0)));
        g.v_commit_us[g.commits & 63] = (pt_now_ns() - g.trace_ns) / 1000;
    }
    wl_surface_commit(pt_win.surface);
    g.commits++;
    g.commit_ns = pt_now_ns();
    bf->busy = true;
    said("ck", (int)(bf - g.bufs), g.gate_ns);      /* ... and how long since the frame began */
    pt_copy_ns += pt_now_ns() - t1;
    return true;                            /* and back at once: the wait for the glass is the loop's own (SDL_Delay) */
}
