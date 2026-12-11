/* dmabuf-probe.c - can the tank hand the compositor its frames as dmabufs?
 *
 * The tank draws its frame on the CPU. Over wl_shm the compositor reads the
 * buffer back and uploads it as a texture on its own CPU - on the Surface RT
 * most of a refresh (sway: 11-13 ms a frame), which is what keeps the glass
 * from a new frame at every refresh. A dmabuf the GPU samples itself needs no
 * upload: the question is whether this driver lets the CPU write one, quickly,
 * with the GPU reading the pixels as written.
 *
 *   dmabuf-probe caps          what the compositor takes, GBM allocates and EGL imports
 *   dmabuf-probe write         the CPU's writes into each allocation, held against what the GPU reads back
 *   dmabuf-probe show [secs]   a fullscreen window of CPU-written buffers, shown and counted
 *
 * Environment: FMT (RGB565, the default, or XR24/AR24/XB24/AB24), MOD (a modifier
 * for write and show: LINEAR, INVALID, or a number - write takes all of them by
 * default), PROBE=shm|udma for show (dmabuf from GBM is the default), PACE=cb|mid:<us>|free.
 */
#define _GNU_SOURCE

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <drm_fourcc.h>
#include <gbm.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <wayland-client.h>
#include "linux-dmabuf-unstable-v1-client-protocol.h"
#include "presentation-time-client-protocol.h"
#include "viewporter-client-protocol.h"
#include "xdg-shell-client-protocol.h"

#define DEF_W 1280
#define DEF_H 720
#define TILES 170                 /* tiles a frame, about what the tank's dirty tiles come to */

/* what the kernel's dma-buf and udmabuf take, so no kernel header is wanted */
struct dmabuf_sync { uint64_t flags; };
#define DS_RW        3
#define DS_START     (0 << 2)
#define DS_END       (1 << 2)
#define DS_IOCTL     _IOW('b', 0, struct dmabuf_sync)
struct udma_create { uint32_t memfd; uint32_t flags; uint64_t offset; uint64_t size; };
#define UDMA_IOCTL   _IOW('u', 0x42, struct udma_create)

static int g_w = DEF_W, g_h = DEF_H;
static uint32_t g_fmt = DRM_FORMAT_RGB565;

#define bpp_of(f) ((f) == DRM_FORMAT_RGB565 ? 2 : 4)

static uint64_t now_ns(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return (uint64_t)ts.tv_sec * 1000000000ull + (uint32_t)ts.tv_nsec; }
static double ms_between(uint64_t a, uint64_t b) { return (double)(b - a) / 1000000.0; }

static void fourcc_of(uint32_t f, char out[5]) { memcpy(out, &f, 4); out[4] = 0; for (int i = 0; i < 4; i++) if (out[i] < 32 || out[i] > 126) out[i] = '?'; }
static uint32_t fourcc_of_str(const char *s) { return s[0] | (uint32_t)s[1] << 8 | (uint32_t)s[2] << 16 | (uint32_t)s[3] << 24; }
static const char *mod_name(uint64_t m, char *buf, size_t n) {
    if (m == DRM_FORMAT_MOD_LINEAR) snprintf(buf, n, "LINEAR");
    else if (m == DRM_FORMAT_MOD_INVALID) snprintf(buf, n, "INVALID");
    else snprintf(buf, n, "%02llx:%llx", (unsigned long long)(m >> 56), (unsigned long long)(m & 0x00ffffffffffffffull));
    return buf;
}

/* ================= the frame the tests write ================= */
static uint32_t hash32(uint32_t x) { x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16; return x; }

/* where a pixel is and which frame wrote it are both in its colour */
static void rgb_of(int x, int y, uint32_t f, int *r, int *g, int *b) {
    *r = x & 255; *g = y & 255; *b = (uint32_t)(x >> 6) * 37 + (uint32_t)(y >> 5) * 11 + f * 29 & 255;
}
static uint32_t px_of(int x, int y, uint32_t f) {
    int r, g, b; rgb_of(x, y, f, &r, &g, &b);
    if (g_fmt == DRM_FORMAT_RGB565) return (uint32_t)(r >> 3) << 11 | (uint32_t)(g >> 2) << 5 | (uint32_t)(b >> 3);
    return 0xff000000u | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b;
}
static void rect_px(uint8_t *p, uint32_t stride, int x0, int y0, int w, int h, uint32_t f) {
    for (int y = y0; y < y0 + h; y++) {
        if (g_fmt == DRM_FORMAT_RGB565) { uint16_t *row = (uint16_t *)(p + (size_t)y * stride); for (int x = x0; x < x0 + w; x++) row[x] = (uint16_t)px_of(x, y, f); }
        else { uint32_t *row = (uint32_t *)(p + (size_t)y * stride); for (int x = x0; x < x0 + w; x++) row[x] = px_of(x, y, f); }
    }
}
static void fill_frame(uint8_t *p, uint32_t stride, uint32_t f) { rect_px(p, stride, 0, 0, g_w, g_h, f); }
static void fill_tiles(uint8_t *p, uint32_t stride, uint32_t f) {
    for (int i = 0; i < TILES; i++) {
        uint32_t h = hash32(f * 1021u + (uint32_t)i);
        int tx = h % (uint32_t)(g_w / 32), ty = (h >> 11) % (uint32_t)(g_h / 32);
        rect_px(p, stride, tx * 32, ty * 32, 32, 32, f);
    }
}
static volatile uint32_t g_sink;
static uint32_t read_pass(const uint8_t *p, uint32_t stride) {
    uint32_t sum = 0;
    for (int y = 0; y < g_h; y++) {
        if (g_fmt == DRM_FORMAT_RGB565) { const uint16_t *row = (const uint16_t *)(p + (size_t)y * stride); for (int x = 0; x < g_w; x++) sum += row[x]; }
        else { const uint32_t *row = (const uint32_t *)(p + (size_t)y * stride); for (int x = 0; x < g_w; x++) sum += row[x]; }
    }
    g_sink = sum;
    return sum;
}

/* the GPU's RGBA against a frame of the same calls in plain memory: how many pixels differ (the first ones if asked) */
static int diff_count(const uint8_t *rgba, const uint8_t *ref, uint32_t ref_stride, int report) {
    int n = 0, shown = 0, tol = g_fmt == DRM_FORMAT_RGB565 ? 10 : 2;
    for (int y = 0; y < g_h; y++) for (int x = 0; x < g_w; x++) {
        int r, g, b;
        if (g_fmt == DRM_FORMAT_RGB565) {
            uint32_t v = ref[(size_t)y * ref_stride + x * 2] | (uint32_t)ref[(size_t)y * ref_stride + x * 2 + 1] << 8;
            r = (v >> 11 & 31) << 3; g = (v >> 5 & 63) << 2; b = (v & 31) << 3;
        } else { const uint8_t *q = ref + (size_t)y * ref_stride + x * 4; b = q[0]; g = q[1]; r = q[2]; }
        const uint8_t *q = rgba + ((size_t)y * g_w + x) * 4;
        if (abs(q[0] - r) > tol || abs(q[1] - g) > tol || abs(q[2] - b) > tol) {
            n++;
            if (report && shown++ < 4) printf("      at %4d,%4d: gpu %3d,%3d,%3d  cpu %3d,%3d,%3d\n", x, y, q[0], q[1], q[2], r, g, b);
        }
    }
    return n;
}

/* ================= the display, and the compositor's offer ================= */
struct conn {
    struct wl_display *dpy; struct wl_registry *reg;
    struct wl_compositor *comp; struct wl_shm *shm; struct wl_output *out;
    struct xdg_wm_base *wm; struct wp_viewporter *vp; struct wp_presentation *pres;
    struct zwp_linux_dmabuf_v1 *dmabuf; uint32_t dmabuf_ver;
    int out_w, out_h;
};
static void out_geometry(void *d, struct wl_output *o, int32_t x, int32_t y, int32_t pw, int32_t ph, int32_t sub, const char *make, const char *model, int32_t transform) { (void)d; (void)o; (void)x; (void)y; (void)pw; (void)ph; (void)sub; (void)make; (void)model; (void)transform; }
static void out_mode(void *d, struct wl_output *o, uint32_t flags, int32_t width, int32_t height, int32_t refresh) {
    struct conn *c = d; (void)o; (void)refresh;
    if (flags & WL_OUTPUT_MODE_CURRENT) { c->out_w = width; c->out_h = height; }
}
static void out_done(void *d, struct wl_output *o) { (void)d; (void)o; }
static void out_scale(void *d, struct wl_output *o, int32_t factor) { (void)d; (void)o; (void)factor; }
static const struct wl_output_listener out_listener = { .geometry = out_geometry, .mode = out_mode, .done = out_done, .scale = out_scale };

static void reg_global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
    struct conn *c = d;
    if (!strcmp(iface, "wl_compositor")) c->comp = wl_registry_bind(r, name, &wl_compositor_interface, ver < 4 ? ver : 4);
    else if (!strcmp(iface, "wl_shm")) c->shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
    else if (!strcmp(iface, "wl_output")) { c->out = wl_registry_bind(r, name, &wl_output_interface, 1); wl_output_add_listener(c->out, &out_listener, c); }
    else if (!strcmp(iface, "xdg_wm_base")) c->wm = wl_registry_bind(r, name, &xdg_wm_base_interface, 1);
    else if (!strcmp(iface, "wp_viewporter")) c->vp = wl_registry_bind(r, name, &wp_viewporter_interface, 1);
    else if (!strcmp(iface, "wp_presentation")) c->pres = wl_registry_bind(r, name, &wp_presentation_interface, 1);
    else if (!strcmp(iface, "zwp_linux_dmabuf_v1")) {
        c->dmabuf_ver = ver < 5 ? ver : 5;
        c->dmabuf = wl_registry_bind(r, name, &zwp_linux_dmabuf_v1_interface, c->dmabuf_ver);
    }
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t name) { (void)d; (void)r; (void)name; }
static const struct wl_registry_listener reg_listener = { .global = reg_global, .global_remove = reg_remove };

static int conn_open(struct conn *c) {
    memset(c, 0, sizeof *c);
    c->dpy = wl_display_connect(NULL);
    if (!c->dpy) { fprintf(stderr, "no wayland display (%s)\n", strerror(errno)); return -1; }
    c->reg = wl_display_get_registry(c->dpy);
    wl_registry_add_listener(c->reg, &reg_listener, c);
    wl_display_roundtrip(c->dpy); wl_display_roundtrip(c->dpy);
    if (!c->comp) { fprintf(stderr, "no wl_compositor\n"); return -1; }
    return 0;
}

struct fmt_mod { uint32_t format; uint64_t mod; int tranche; };
struct offer {
    struct zwp_linux_dmabuf_feedback_v1 *fb;
    struct fmt_mod list[1024]; int n;
    uint64_t main_dev; int has_dev;
};
static void offer_table(struct offer *o, int fd, uint32_t size) {
    if (fd < 0) return;
    const uint8_t *t = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (t == MAP_FAILED) return;
    for (uint32_t off = 0; off + 16 <= size && o->n < (int)(sizeof o->list / sizeof o->list[0]); off += 16) {
        struct fmt_mod *e = &o->list[o->n++];
        memcpy(&e->format, t + off, 4); memcpy(&e->mod, t + off + 8, 8); e->tranche = 0;
    }
    munmap((void *)t, size);
}
static void fb_done(void *d, struct zwp_linux_dmabuf_feedback_v1 *f) { (void)d; (void)f; }
static void fb_table(void *d, struct zwp_linux_dmabuf_feedback_v1 *f, int32_t fd, uint32_t size) { (void)f; offer_table(d, fd, size); }
static void fb_main(void *d, struct zwp_linux_dmabuf_feedback_v1 *f, struct wl_array *device) {
    struct offer *o = d; (void)f;
    const uint32_t *v = device->data;
    if (device->size >= 8) { o->main_dev = (uint64_t)v[0] << 32 | v[1]; o->has_dev = 1; }
}
/* v5: the tranche's formats, as indexes into the table (before v5 the tranche brought a table of its own: not read) */
static void fb_tranche_formats(void *d, struct zwp_linux_dmabuf_feedback_v1 *f, struct wl_array *indices) {
    struct offer *o = d; (void)f;
    const uint16_t *ix = indices->data;
    for (size_t i = 0; i * 2 < indices->size && i < o->n; i++) if (ix[i] < o->n) o->list[ix[i]].tranche = 1;
}
static void fb_noop(void) {}
static const struct zwp_linux_dmabuf_feedback_v1_listener fb_listener = {   /* every one of them: libwayland dies on a NULL */
    .done = fb_done, .format_table = fb_table, .main_device = fb_main, .tranche_done = (void *)fb_noop,
    .tranche_target_device = (void *)fb_noop, .tranche_formats = fb_tranche_formats, .tranche_flags = (void *)fb_noop,
};

/* the compositor's offer, read once */
static int offer_read(struct conn *c, struct offer *o) {
    memset(o, 0, sizeof *o);
    if (!c->dmabuf || c->dmabuf_ver < 5) return -1;          /* the tranche's formats as indexes: v5's shape */
    o->fb = zwp_linux_dmabuf_v1_get_default_feedback(c->dmabuf);
    zwp_linux_dmabuf_feedback_v1_add_listener(o->fb, &fb_listener, o);
    wl_display_roundtrip(c->dpy);
    return o->n ? 0 : -1;
}
static void offer_print(const struct offer *o) {
    char f[5], m[32];
    for (int i = 0; i < o->n; i++) {
        int first = 1;
        for (int k = 0; k < i; k++) if (o->list[k].format == o->list[i].format) first = 0;
        if (!first) continue;
        fourcc_of(o->list[i].format, f);
        printf("  %.4s:", f);
        for (int k = i; k < o->n; k++) if (o->list[k].format == o->list[i].format) printf(" %s%s", mod_name(o->list[k].mod, m, sizeof m), o->list[k].tranche ? "*" : "");
        printf("\n");
    }
}
/* the modifiers the compositor takes for a format, in its own order */
static int offer_mods(const struct offer *o, uint32_t fmt, uint64_t *mods, int max) {
    int n = 0;
    for (int i = 0; i < o->n; i++) {
        if (o->list[i].format != fmt) continue;
        int seen = 0;
        for (int k = 0; k < n; k++) if (mods[k] == o->list[i].mod) seen = 1;
        if (!seen && n < max) mods[n++] = o->list[i].mod;
    }
    return n;
}

/* the DRM node the compositor named (any one that opens, if it is not to be found) */
static int node_open(uint64_t devid, int have, char *path, size_t pathn) {
    static const char *const nodes[] = { "/dev/dri/renderD128", "/dev/dri/renderD129", "/dev/dri/card0", "/dev/dri/card1" };
    for (int pass = 0; pass < (have ? 2 : 1); pass++)
        for (size_t i = 0; i < sizeof nodes / sizeof nodes[0]; i++) {
            struct stat st;
            if (stat(nodes[i], &st) < 0) continue;
            /* the dev_t as it came: either half may be the low one */
            if (pass == 0 && st.st_rdev != (dev_t)devid && st.st_rdev != (dev_t)(devid >> 32) && st.st_rdev != (dev_t)(devid << 32)) continue;
            int fd = open(nodes[i], O_RDWR | O_CLOEXEC);
            if (fd < 0) continue;
            snprintf(path, pathn, "%s", nodes[i]);
            return fd;
        }
    return -1;
}

/* ================= buffers ================= */
/* the kernel's own words for a dumb buffer: linear, the CPU's to map, exportable as a dmabuf */
struct drm_create_dumb { uint32_t height, width, bpp, flags, handle, pitch; uint64_t size; };
struct drm_map_dumb { uint32_t handle, pad; uint64_t offset; };
struct drm_destroy_dumb { uint32_t handle; };
struct drm_prime { uint32_t handle, flags; int32_t fd; };
#define DUMB_CREATE  _IOWR('d', 0xb2, struct drm_create_dumb)
#define DUMB_MAP     _IOWR('d', 0xb3, struct drm_map_dumb)
#define DUMB_DESTROY _IOWR('d', 0xb4, struct drm_destroy_dumb)
#define PRIME_TO_FD  _IOWR('d', 0x2d, struct drm_prime)

struct buf { int fd, drm, handle; uint32_t w, h, fmt, stride, offset; uint64_t mod, map_offset, size; struct gbm_bo *bo; };

/* a dumb buffer on the DRM device, as a dmabuf: no GBM, no Mesa, a few ioctls */
static int buf_alloc_dumb(struct buf *b, int drm, uint32_t fmt, char *why, size_t whyn) {
    struct drm_create_dumb c; struct drm_prime p; struct drm_map_dumb m;
    memset(b, 0, sizeof *b); memset(&c, 0, sizeof c); memset(&p, 0, sizeof p); memset(&m, 0, sizeof m);
    b->w = g_w; b->h = g_h; b->fmt = fmt; b->fd = -1; b->mod = DRM_FORMAT_MOD_INVALID;
    c.width = g_w; c.height = g_h; c.bpp = bpp_of(fmt) * 8;
    if (ioctl(drm, DUMB_CREATE, &c) < 0) { snprintf(why, whyn, "CREATE_DUMB: %s", strerror(errno)); return -1; }
    b->stride = c.pitch; b->handle = c.handle; b->drm = drm; b->size = c.size;
    m.handle = c.handle;                       /* its own mapping: a dmabuf's mmap is not allowed on these */
    if (ioctl(drm, DUMB_MAP, &m) < 0) { snprintf(why, whyn, "MODE_MAP_DUMB: %s", strerror(errno)); ioctl(drm, DUMB_DESTROY, &c.handle); return -1; }
    b->map_offset = m.offset;
    p.handle = c.handle; p.flags = O_CLOEXEC;                      /* the kernel takes O_CLOEXEC itself */
    if (ioctl(drm, PRIME_TO_FD, &p) < 0 || p.fd < 0) { snprintf(why, whyn, "PRIME_HANDLE_TO_FD: %s", strerror(errno)); ioctl(drm, DUMB_DESTROY, &c.handle); return -1; }
    b->fd = p.fd;
    return 0;
}

/* GBM's, with the modifier asked for (INVALID: none asked, the driver's own choice) */
static int buf_alloc_gbm(struct buf *b, struct gbm_device *g, uint64_t mod, char *why, size_t whyn) {
    memset(b, 0, sizeof *b);
    b->w = g_w; b->h = g_h; b->fmt = g_fmt; b->fd = -1;
    if (mod == DRM_FORMAT_MOD_INVALID) b->bo = gbm_bo_create(g, g_w, g_h, g_fmt, GBM_BO_USE_LINEAR | GBM_BO_USE_RENDERING);
    else b->bo = gbm_bo_create_with_modifiers2(g, g_w, g_h, g_fmt, &mod, 1, GBM_BO_USE_RENDERING);
    if (!b->bo) { snprintf(why, whyn, "gbm: %s", strerror(errno)); return -1; }
    b->mod = gbm_bo_get_modifier(b->bo);
    b->fd = gbm_bo_get_fd_for_plane(b->bo, 0);
    if (b->fd < 0) { snprintf(why, whyn, "gbm_bo_get_fd: %s", strerror(errno)); gbm_bo_destroy(b->bo); b->bo = NULL; return -1; }
    b->stride = gbm_bo_get_stride_for_plane(b->bo, 0); b->offset = gbm_bo_get_offset(b->bo, 0);
    return 0;
}

/* plain memory (a memfd's) as a dmabuf, through udmabuf: the CPU keeps its cache on it */
static int buf_alloc_udma(struct buf *b, uint8_t **mem, char *why, size_t whyn) {
    struct udma_create c;
    memset(b, 0, sizeof *b); memset(&c, 0, sizeof c);
    b->w = g_w; b->h = g_h; b->fmt = g_fmt; b->fd = -1; b->mod = DRM_FORMAT_MOD_LINEAR;
    b->stride = g_w * bpp_of(g_fmt);
    size_t size = (size_t)b->stride * g_h;
    int mfd = memfd_create("dmabuf-probe", 1);
    if (mfd < 0 || ftruncate(mfd, (off_t)size) < 0) { snprintf(why, whyn, "memfd: %s", strerror(errno)); return -1; }
    *mem = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, mfd, 0);
    if (*mem == MAP_FAILED) { snprintf(why, whyn, "memfd mmap: %s", strerror(errno)); close(mfd); return -1; }
    memset(*mem, 0, size);
    int ufd = open("/dev/udmabuf", O_RDWR | O_CLOEXEC);
    if (ufd < 0) { snprintf(why, whyn, "/dev/udmabuf: %s", strerror(errno)); close(mfd); return -1; }
    c.memfd = mfd; c.flags = 1; c.size = size;
    b->fd = ioctl(ufd, UDMA_IOCTL, &c);
    close(ufd); close(mfd);
    if (b->fd < 0) { snprintf(why, whyn, "UDMABUF_CREATE: %s", strerror(errno)); return -1; }
    return 0;
}
static void buf_free(struct buf *b) {
    if (b->bo) gbm_bo_destroy(b->bo);
    if (b->handle) ioctl(b->drm, DUMB_DESTROY, &b->handle);
    if (b->fd >= 0) close(b->fd);
    memset(b, 0, sizeof *b); b->fd = -1;
}

/* by kind: 0 GBM's, 1 plain memory through udmabuf, 2 a dumb buffer - each as a dmabuf */
static int buf_alloc_any(struct buf *b, struct gbm_device *g, uint64_t mod, int kind, uint8_t **mem, char *why, size_t whyn) {
    static const char *const nodes[] = { "/dev/dri/renderD128", "/dev/dri/card1", "/dev/dri/card0" };
    if (kind != 2) return kind == 1 ? buf_alloc_udma(b, mem, why, whyn) : buf_alloc_gbm(b, g, mod, why, whyn);
    for (size_t i = 0; i < sizeof nodes / sizeof nodes[0]; i++) {      /* a render node may not make them: the card's does */
        int fd = open(nodes[i], O_RDWR | O_CLOEXEC);
        if (fd < 0) continue;
        if (buf_alloc_dumb(b, fd, g_fmt, why, whyn) == 0) return 0;
        close(fd);
    }
    return -1;
}

/* ================= how the CPU gets at a buffer's pixels ================= */
enum { MAP_GBM, MAP_TOLD, MAP_UNTOLD };   /* GBM's map, a frame at a time; mapped and the exporter told; mapped, not told */
struct map { struct buf *b; int how, own; uint8_t *p; uint32_t stride; void *data; size_t len; };

static int map_open(struct map *m, struct buf *b, uint8_t *mem, int how, char *why, size_t whyn) {
    memset(m, 0, sizeof *m);
    m->b = b; m->how = how; m->stride = b ? b->stride : g_w * bpp_of(g_fmt);
    if (mem) { m->p = mem; return 0; }
    if (!b || how == MAP_GBM) return 0;
    m->len = ((size_t)b->offset + (size_t)b->stride * b->h + 4095) & ~(size_t)4095;
    m->p = mmap(NULL, m->len, PROT_READ | PROT_WRITE, MAP_SHARED, b->size ? b->drm : b->fd, b->size ? b->map_offset : 0);
    if (m->p == MAP_FAILED) { m->p = NULL; snprintf(why, whyn, "mmap dmabuf: %s", strerror(errno)); return -1; }
    m->own = 1;
    return 0;
}
static void map_close(struct map *m) {
    if (m->own && m->p) munmap(m->p, m->len);
    memset(m, 0, sizeof *m);
}
/* around the CPU's work on the buffer: the exporter told of it (and GBM's map taken and dropped) */
static int map_begin(struct map *m) {
    struct dmabuf_sync s;
    s.flags = DS_RW | DS_START;
    if (m->how == MAP_GBM) { if (!m->b || !m->b->bo) return -1; m->p = gbm_bo_map(m->b->bo, 0, 0, g_w, g_h, GBM_BO_TRANSFER_READ_WRITE, &m->stride, &m->data); }
    else if (m->how == MAP_TOLD && m->b->fd >= 0) return ioctl(m->b->fd, DS_IOCTL, &s);
    return m->p ? 0 : -1;
}
static int map_end(struct map *m) {
    struct dmabuf_sync s;
    s.flags = DS_RW | DS_END;
    if (m->how == MAP_GBM) { gbm_bo_unmap(m->b->bo, m->data); return 0; }
    if (m->how == MAP_TOLD && m->b->fd >= 0) return ioctl(m->b->fd, DS_IOCTL, &s);
    return 0;
}

/* ================= the GPU's eyes on it ================= */
struct egl {
    EGLDisplay dpy; EGLContext ctx;
    PFNEGLCREATEIMAGEKHRPROC create_image; PFNEGLDESTROYIMAGEKHRPROC destroy_image;
    PFNGLEGLIMAGETARGETTEXTURE2DOESPROC target;
    GLuint prog, quad, fbo, fbo_tex; GLint a_pos;
};

static GLuint shader(GLenum type, const char *src) {
    GLuint s = glCreateShader(type);
    GLint ok = 0; char log[512]; GLsizei n = 0;
    glShaderSource(s, 1, &src, NULL); glCompileShader(s);
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) { glGetShaderInfoLog(s, sizeof log, &n, log); fprintf(stderr, "shader: %.*s\n", n, log); return 0; }
    return s;
}

static int egl_open(struct egl *e, struct gbm_device *gbm) {
    PFNEGLGETPLATFORMDISPLAYEXTPROC get_dpy = (void *)eglGetProcAddress("eglGetPlatformDisplayEXT");
    EGLint maj = 0, min = 0;
    const EGLint ctx_a[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
    const EGLint cfg_a[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE };
    const EGLint pb_a[] = { EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE };
    static const GLfloat quad[] = { -1, -1, 1, -1, -1, 1, 1, 1 };
    memset(e, 0, sizeof *e);
    e->dpy = get_dpy ? get_dpy(EGL_PLATFORM_GBM_KHR, gbm, NULL) : eglGetDisplay((EGLNativeDisplayType)gbm);
    if (e->dpy == EGL_NO_DISPLAY || !eglInitialize(e->dpy, &maj, &min)) { fprintf(stderr, "egl: no display (%s)\n", strerror(errno)); return -1; }
    eglBindAPI(EGL_OPENGL_ES_API);
    e->ctx = eglCreateContext(e->dpy, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, ctx_a);
    if (e->ctx == EGL_NO_CONTEXT || !eglMakeCurrent(e->dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, e->ctx)) {
        /* no surfaceless context here: a pbuffer to stand on */
        EGLConfig cfg = NULL; EGLint n = 0; EGLSurface pb;
        if (!eglChooseConfig(e->dpy, cfg_a, &cfg, 1, &n) || !n) return -1;
        pb = eglCreatePbufferSurface(e->dpy, cfg, pb_a);
        if (!pb || !eglMakeCurrent(e->dpy, pb, pb, e->ctx)) return -1;
    }
    printf("EGL %d.%d %s | %s\n", maj, min, eglQueryString(e->dpy, EGL_VENDOR), glGetString(GL_RENDERER));
    printf("  %s\n", glGetString(GL_VERSION));
    e->create_image = (void *)eglGetProcAddress("eglCreateImageKHR");
    e->destroy_image = (void *)eglGetProcAddress("eglDestroyImageKHR");
    e->target = (void *)eglGetProcAddress("glEGLImageTargetTexture2DOES");
    if (!e->create_image || !e->target) { fprintf(stderr, "egl: no EGL_KHR_image here\n"); return -1; }
    {
        GLuint vs = shader(GL_VERTEX_SHADER, "attribute vec2 a_pos; varying vec2 v_uv;\nvoid main() { v_uv = a_pos * 0.5 + 0.5; gl_Position = vec4(a_pos, 0.0, 1.0); }");
        GLuint fs = shader(GL_FRAGMENT_SHADER, "#ifdef GL_FRAGMENT_PRECISION_HIGH\nprecision highp float;\n#else\nprecision mediump float;\n#endif\nvarying vec2 v_uv; uniform sampler2D u_tex;\nvoid main() { gl_FragColor = texture2D(u_tex, v_uv); }");
        GLint ok = 0;
        if (!vs || !fs) return -1;
        e->prog = glCreateProgram(); glAttachShader(e->prog, vs); glAttachShader(e->prog, fs); glLinkProgram(e->prog);
        glGetProgramiv(e->prog, GL_LINK_STATUS, &ok);
        if (!ok) return -1;
    }
    e->a_pos = glGetAttribLocation(e->prog, "a_pos");
    glGenBuffers(1, &e->quad); glBindBuffer(GL_ARRAY_BUFFER, e->quad);
    glBufferData(GL_ARRAY_BUFFER, sizeof quad, quad, GL_STATIC_DRAW);
    glEnableVertexAttribArray(e->a_pos); glVertexAttribPointer(e->a_pos, 2, GL_FLOAT, GL_FALSE, 0, 0);
    /* what is read back into: an RGBA frame of GL's own */
    glGenTextures(1, &e->fbo_tex); glBindTexture(GL_TEXTURE_2D, e->fbo_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, g_w, g_h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenFramebuffers(1, &e->fbo); glBindFramebuffer(GL_FRAMEBUFFER, e->fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, e->fbo_tex, 0);
    return glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE ? 0 : -1;
}

static EGLImageKHR image_of(struct egl *e, struct buf *b) {
    EGLint a[] = {
        EGL_WIDTH, (EGLint)b->w, EGL_HEIGHT, (EGLint)b->h, EGL_LINUX_DRM_FOURCC_EXT, (EGLint)b->fmt,
        EGL_DMA_BUF_PLANE0_FD_EXT, b->fd, EGL_DMA_BUF_PLANE0_OFFSET_EXT, (EGLint)b->offset, EGL_DMA_BUF_PLANE0_PITCH_EXT, (EGLint)b->stride,
        EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT, (EGLint)(b->mod & 0xffffffff), EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT, (EGLint)(b->mod >> 32), EGL_NONE,
    };
    return e->create_image(e->dpy, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, NULL, a);
}

/* what GL has of the image: read straight off the texture (how 0), or sampled into a frame as the compositor samples it (how 1) */
static int gl_grab(struct egl *e, EGLImageKHR img, int how, uint8_t *rgba) {
    GLuint tex = 0; int ok;
    glGenTextures(1, &tex); glBindTexture(GL_TEXTURE_2D, tex);
    e->target(GL_TEXTURE_2D, img);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindFramebuffer(GL_FRAMEBUFFER, e->fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, how ? e->fbo_tex : tex, 0);
    ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    if (ok && how) { glUseProgram(e->prog); glViewport(0, 0, g_w, g_h); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); }
    if (ok) { glReadPixels(0, 0, g_w, g_h, GL_RGBA, GL_UNSIGNED_BYTE, rgba); ok = glGetError() == GL_NO_ERROR; }
    glFinish();
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, e->fbo_tex, 0);
    glDeleteTextures(1, &tex);
    return ok;
}

/* ================= caps: one allocation, end to end ================= */
enum { C_MADE = 1, C_IMPORTED = 2, C_MAPPED = 4, C_OFF = 8, C_SAMPLED = 16, C_TAKEN = 32 };
#define C_ALL (C_MADE | C_IMPORTED | C_MAPPED | C_OFF | C_SAMPLED | C_TAKEN)

/* a GBM buffer: made, imported into GL, a frame written by the CPU, read back by the GPU.
   the bits of what held */
static int candidate(struct gbm_device *g, struct egl *e, uint64_t mod, const uint64_t *mods, int nmods, uint8_t *rgba, uint8_t *ref) {
    struct buf b; struct map m; char why[128] = "", mn[32], mo[32];
    EGLImageKHR img;
    uint32_t rs = g_w * bpp_of(g_fmt), stride;
    uint64_t bmod;
    int r = 0, k, how = MAP_TOLD, smp = -1;
    printf("    %-8s", mod == DRM_FORMAT_MOD_INVALID ? "implicit" : mod_name(mod, mn, sizeof mn));
    if (buf_alloc_gbm(&b, g, mod, why, sizeof why)) { printf(": no (%s)\n", why); return 0; }
    r |= C_MADE;
    stride = b.stride; bmod = b.mod;
    for (k = 0; k < nmods; k++) if (mods[k] == bmod) break;
    if (k < nmods) r |= C_TAKEN;
    img = image_of(e, &b);
    if (img != EGL_NO_IMAGE_KHR) r |= C_IMPORTED;
    /* one frame, the CPU's way with it */
    fill_frame(ref, rs, 1);
    if (map_open(&m, &b, NULL, MAP_TOLD, why, sizeof why)) { how = MAP_GBM; map_open(&m, &b, NULL, MAP_GBM, why, sizeof why); }
    if (map_begin(&m) == 0) {
        fill_frame(m.p, m.stride, 1);
        if (map_end(&m) == 0) r |= C_MAPPED;
    }
    if (img != EGL_NO_IMAGE_KHR) {
        if (gl_grab(e, img, 0, rgba) && !diff_count(rgba, ref, rs, 0)) r |= C_OFF;
        if (gl_grab(e, img, 1, rgba) && !(smp = diff_count(rgba, ref, rs, 0))) r |= C_SAMPLED;
        else if (gl_grab(e, img, 1, rgba)) smp = diff_count(rgba, ref, rs, 0);
        if (smp > 0 && smp < (g_w * g_h)) diff_count(rgba, ref, rs, 1);
        e->destroy_image(e->dpy, img);
    }
    map_close(&m); buf_free(&b);
    printf(": made (stride %u, %s, %s); EGL import %s; CPU %s; GPU reads %s\n",
           stride, mod_name(bmod, mo, sizeof mo), (r & C_TAKEN) ? "offered by the compositor" : "NOT offered by the compositor",
           (r & C_IMPORTED) ? "ok" : "NO", (r & C_MAPPED) ? (how == MAP_TOLD ? "mmap+sync" : "gbm_bo_map") : "NO",
           (r & C_SAMPLED) ? "it exact" : smp < 0 ? "nothing" : "it WRONG");
    return r;
}

/* the same for a buffer of plain memory, through udmabuf: the CPU's cache on it, with and without telling the exporter */
static int candidate_udma(struct egl *e, uint8_t *rgba, uint8_t *ref) {
    struct buf b; struct map m; char why[128] = ""; EGLImageKHR img; uint8_t *mem = NULL;
    uint32_t rs = g_w * bpp_of(g_fmt);
    static const int ways[] = { MAP_TOLD, MAP_UNTOLD };
    static const char *const names[] = { "mmap+sync", "mmap, not told" };
    if (buf_alloc_udma(&b, &mem, why, sizeof why)) { printf("    udmabuf : no (%s)\n", why); return 0; }
    img = image_of(e, &b);
    if (img == EGL_NO_IMAGE_KHR) { printf("    udmabuf : made, EGL import NO (0x%04x)\n", eglGetError()); buf_free(&b); return C_MADE; }
    printf("    udmabuf : made (stride %u, LINEAR); EGL import ok\n", b.stride);
    for (int w = 0; w < 2; w++) {
        map_open(&m, &b, mem, ways[w], why, sizeof why);
        map_begin(&m); fill_frame(m.p, m.stride, 2 + w); map_end(&m);
        fill_frame(ref, rs, 2 + w);
        int off = gl_grab(e, img, 0, rgba) ? diff_count(rgba, ref, rs, 0) : -1;
        int smp = gl_grab(e, img, 1, rgba) ? diff_count(rgba, ref, rs, 0) : -1;
        printf("      CPU %-13s GPU reads %d, %d pixels off (off the texture, sampled)\n", names[w], off, smp);
        map_close(&m);
    }
    e->destroy_image(e->dpy, img); buf_free(&b);
    return C_ALL;
}

static void ext_of(const char *all, const char *want) { printf("  %s: %s\n", want, all && strstr(all, want) ? "yes" : "no"); }

static int do_caps(void) {
    struct conn c; struct offer o; struct gbm_device *g = NULL; struct egl egl;
    char path[64] = "", f[5];
    static const uint32_t fmts[] = { DRM_FORMAT_RGB565, DRM_FORMAT_XRGB8888, DRM_FORMAT_ARGB8888, DRM_FORMAT_XBGR8888, DRM_FORMAT_ABGR8888 };
    uint8_t *rgba, *ref;
    int fd, imp = -1;
    if (conn_open(&c)) return 1;
    printf("compositor: zwp_linux_dmabuf_v1 %s, wp_presentation %s, wp_viewporter %s, wl_shm %s\n",
           c.dmabuf ? "" : "none", c.pres ? "yes" : "no", c.vp ? "yes" : "no", c.shm ? "yes" : "no");
    if (c.dmabuf) printf("  v%u\n", c.dmabuf_ver);
    if (offer_read(&c, &o)) { printf("no dmabuf feedback from the compositor\n"); return 1; }
    printf("the compositor's offer (zwp_linux_dmabuf_v1 v%u):\n", c.dmabuf_ver);
    offer_print(&o);
    fd = node_open(o.main_dev, o.has_dev, path, sizeof path);
    if (fd < 0) { printf("no DRM node to open (%s)\n", strerror(errno)); return 1; }
    g = gbm_create_device(fd);
    if (!g) { printf("no GBM device on %s\n", path); return 1; }
    printf("GBM on %s, backend %s\n", path, gbm_device_get_backend_name(g));
    if (egl_open(&egl, g)) { printf("no EGL on it\n"); return 1; }
    { const char *x = eglQueryString(egl.dpy, EGL_EXTENSIONS);
      ext_of(x, "EGL_EXT_image_dma_buf_import"); ext_of(x, "EGL_EXT_image_dma_buf_import_modifiers"); ext_of(x, "EGL_MESA_image_dma_buf_export"); }
    rgba = malloc((size_t)g_w * g_h * 4); ref = malloc((size_t)g_w * g_h * 4);
    for (int i = 0; i < (int)(sizeof fmts / sizeof fmts[0]); i++) {
        uint64_t mods[64]; int n, good = 0, implicit = 0;
        g_fmt = fmts[i]; fourcc_of(g_fmt, f);
        n = offer_mods(&o, g_fmt, mods, 64);
        if (!n) continue;
        printf("%.4s:\n", f);
        for (int k = 0; k < n; k++) {
            if (mods[k] == DRM_FORMAT_MOD_INVALID) implicit = 1;
            if (candidate(g, &egl, mods[k], mods, n, rgba, ref) == C_ALL) good++;
        }
        if (!implicit) candidate(g, &egl, DRM_FORMAT_MOD_INVALID, mods, n, rgba, ref);   /* no modifier asked: what the driver chooses */
        imp = good ? i : imp;
        printf("  %d of %d offered allocations hold all the way\n", good, n);
    }
    if (imp >= 0) {
        g_fmt = fmts[imp];
        fourcc_of(g_fmt, f);
        printf("%.4s out of plain memory:\n", f);
        candidate_udma(&egl, rgba, ref);
    }
    return 0;
}

/* ================= write: what the CPU's work on a buffer costs, and whether the GPU sees it ================= */
/* one pass on the buffer, the mapping's own costs (the syncs, GBM's map) within: 0 a whole frame, 1 the tiles, 2 a read */
static double pass(struct map *m, int what, uint32_t f) {
    uint64_t t0 = now_ns();
    uint32_t sum = 0;
    if (map_begin(m) != 0) return -1;
    if (what == 0) fill_frame(m->p, m->stride, f);
    else if (what == 1) fill_tiles(m->p, m->stride, f);
    else sum = read_pass(m->p, m->stride);
    (void)sum;
    map_end(m);
    return ms_between(t0, now_ns());
}

struct seen { int whole, tiles; };   /* pixels the GPU got wrong, the fewest of three frames */
static void see_frames(struct egl *e, EGLImageKHR img, struct map *m, uint8_t *rgba, uint8_t *ref, struct seen s[2]) {
    uint32_t rs = g_w * bpp_of(g_fmt);
    for (int k = 0; k < 2; k++) s[k].whole = s[k].tiles = g_w * g_h;
    for (int f = 1; f <= 6; f++) {
        map_begin(m);
        if (f <= 3) { fill_frame(m->p, m->stride, f); fill_frame(ref, rs, f); }
        else { fill_tiles(m->p, m->stride, f); fill_tiles(ref, rs, f); }
        map_end(m);
        for (int k = 0; k < 2; k++) {
            if (!gl_grab(e, img, k, rgba)) continue;
            int d = diff_count(rgba, ref, rs, 0);
            if (f == 6 && d) diff_count(rgba, ref, rs, 1);
            if (f <= 3) { if (d < s[k].whole) s[k].whole = d; } else if (d < s[k].tiles) s[k].tiles = d;
        }
    }
}

static void time_ways(struct egl *e, EGLImageKHR img, struct buf *b, uint8_t *mem, const int *ways, const char *const *names, int nw, uint8_t *rgba, uint8_t *ref) {
    struct map m; char why[128]; struct seen s[2];
    for (int w = 0; w < nw; w++) {
        if (map_open(&m, b, mem, ways[w], why, sizeof why)) { printf("    %-13s no (%s)\n", names[w], why); continue; }
        double full = 1e9, tiles = 1e9, read = 1e9;
        for (int i = 0; i < 7; i++) {
            double a = pass(&m, 0, 7), t = pass(&m, 1, 8), r = pass(&m, 2, 0);
            if (a < 0 || t < 0 || r < 0) { full = -1; break; }
            if (a < full) full = a;
            if (t < tiles) tiles = t;
            if (r < read) read = r;
        }
        if (full < 0) { printf("    %-13s no map\n", names[w]); map_close(&m); continue; }
        if (img != EGL_NO_IMAGE_KHR) see_frames(e, img, &m, rgba, ref, s);
        printf("    %-13s whole frame %6.2f ms   %d tiles %5.2f ms   read %7.2f ms", names[w], full, TILES, tiles, read);
        if (img != EGL_NO_IMAGE_KHR) printf("   GPU got wrong: whole %d, tiles %d (sampled); %d, %d (off the texture)", s[1].whole, s[1].tiles, s[0].whole, s[0].tiles);
        printf("\n");
        map_close(&m);
    }
}

static uint64_t mod_of(const char *s) {
    char *end;
    if (!strcasecmp(s, "linear")) return DRM_FORMAT_MOD_LINEAR;
    if (!strcasecmp(s, "invalid")) return DRM_FORMAT_MOD_INVALID;
    return strtoull(s, &end, 0);
}

static int do_write(void) {
    struct conn c; struct offer o; struct gbm_device *g = NULL; struct egl egl;
    char path[64] = "", why[128], f[5], mn[32];
    uint64_t mods[64];
    uint8_t *rgba, *ref;
    int fd, n;
    const char *want = getenv("MOD");
    static const int gbm_ways[] = { MAP_GBM, MAP_TOLD, MAP_UNTOLD }, mem_ways[] = { MAP_TOLD, MAP_UNTOLD };
    static const char *const gbm_names[] = { "gbm_bo_map", "mmap+sync", "mmap, untold" };
    static const char *const mem_names[] = { "mmap+sync", "mmap, untold" };
    if (conn_open(&c)) return 1;
    if (offer_read(&c, &o)) { printf("no dmabuf feedback from the compositor\n"); return 1; }
    fd = node_open(o.main_dev, o.has_dev, path, sizeof path);
    g = fd >= 0 ? gbm_create_device(fd) : NULL;
    if (!g) { printf("no GBM device (%s)\n", strerror(errno)); return 1; }
    if (egl_open(&egl, g)) return 1;
    rgba = malloc((size_t)g_w * g_h * 4); ref = malloc((size_t)g_w * g_h * 4);
    n = offer_mods(&o, g_fmt, mods, 64);
    if (want) { mods[0] = mod_of(want); n = 1; }
    else if (n < 64) mods[n++] = DRM_FORMAT_MOD_INVALID;     /* and no modifier asked */
    for (int k = 0; k < n; k++) for (int j = k + 1; j < n; j++) if (mods[j] == mods[k]) { mods[j--] = mods[--n]; }
    {
        struct buf b; struct map m; uint8_t *mem = malloc((size_t)g_w * g_h * bpp_of(g_fmt));   /* plain memory, to hold the others against */
        memset(&b, 0, sizeof b); b.fd = -1; b.stride = g_w * bpp_of(g_fmt); b.mod = DRM_FORMAT_MOD_LINEAR;
        printf("  plain memory (stride %u):\n", b.stride);
        map_open(&m, &b, mem, MAP_UNTOLD, why, sizeof why); map_close(&m);
        time_ways(&egl, EGL_NO_IMAGE_KHR, &b, mem, mem_ways + 1, mem_names + 1, 1, rgba, ref);
        free(mem);
    }
    fourcc_of(g_fmt, f);
    for (int i = 0; i < 30; i++) { fill_frame(ref, g_w * bpp_of(g_fmt), i); fill_tiles(ref, g_w * bpp_of(g_fmt), i); read_pass(ref, g_w * bpp_of(g_fmt)); }   /* warm: the cores at their clock, the code in cache */
    printf("%dx%d %.4s: the CPU's work on a frame, the best of 7 (the GPU's read-back is not in it)\n", g_w, g_h, f);
    for (int k = 0; k < n; k++) {
        struct buf b; EGLImageKHR img;
        if (buf_alloc_gbm(&b, g, mods[k], why, sizeof why)) { printf("  %s: no (%s)\n", mod_name(mods[k], mn, sizeof mn), why); continue; }
        img = image_of(&egl, &b);
        if (img == EGL_NO_IMAGE_KHR) { printf("  %s: made, EGL import NO\n", mod_name(b.mod, mn, sizeof mn)); buf_free(&b); continue; }
        printf("  %.4s %s (stride %u):\n", f, mod_name(b.mod, mn, sizeof mn), b.stride);
        time_ways(&egl, img, &b, NULL, gbm_ways, gbm_names, 3, rgba, ref);
        egl.destroy_image(egl.dpy, img); buf_free(&b);
    }
    {
        struct buf b; uint8_t *mem = NULL; EGLImageKHR img;
        if (buf_alloc_udma(&b, &mem, why, sizeof why)) printf("  udmabuf: no (%s)\n", why);
        else if ((img = image_of(&egl, &b)) == EGL_NO_IMAGE_KHR) printf("  udmabuf: made, EGL import NO\n");
        else {
            printf("  %.4s udmabuf (stride %u):\n", f, b.stride);
            time_ways(&egl, img, &b, mem, mem_ways, mem_names, 2, rgba, ref);
            egl.destroy_image(egl.dpy, img);
        }
        buf_free(&b);
    }
    {
        struct buf b; EGLImageKHR img;
        if (buf_alloc_any(&b, NULL, 0, 2, NULL, why, sizeof why)) printf("  dumb buffer: no (%s)\n", why);
        else if ((img = image_of(&egl, &b)) == EGL_NO_IMAGE_KHR) printf("  %.4s dumb buffer: made (stride %u), EGL import NO (0x%04x)\n", f, b.stride, eglGetError());
        else {
            printf("  %.4s dumb buffer (stride %u):\n", f, b.stride);
            time_ways(&egl, img, &b, NULL, gbm_ways, gbm_names, 3, rgba, ref);
            egl.destroy_image(egl.dpy, img);
        }
        buf_free(&b);
    }
    return 0;
}

/* ================= show: a fullscreen window of such buffers, as the compositor shows them ================= */
static void solid_px(uint8_t *p, uint32_t stride, int x0, int y0, int w, int h, int r, int g, int b) {
    for (int y = y0; y < y0 + h; y++) {
        if (g_fmt == DRM_FORMAT_RGB565) { uint16_t *row = (uint16_t *)(p + (size_t)y * stride), v = (uint16_t)(r >> 3 << 11 | g >> 2 << 5 | b >> 3); for (int x = x0; x < x0 + w; x++) row[x] = v; }
        else { uint32_t *row = (uint32_t *)(p + (size_t)y * stride), v = 0xff000000u | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b; for (int x = x0; x < x0 + w; x++) row[x] = v; }
    }
}

/* what the window shows: the tiles frames `from`..`to` changed (a buffer three frames old is brought up to date),
   a block on the move, and the frame's number in cells at the top - the glass can be held against it */
static void draw_show(struct map *m, uint32_t from, uint32_t to) {
    for (uint32_t f = from; f <= to; f++) fill_tiles(m->p, m->stride, f);
    rect_px(m->p, m->stride, 40, 300, 400, 128, to);
    solid_px(m->p, m->stride, 40 + (int)(to * 9 % 272), 300, 128, 128, (int)(to * 7 & 255), (int)(to * 13 & 255), 255 - (int)(to * 7 & 255));
    for (int i = 0; i < 10; i++) {
        int on = to >> i & 1;
        solid_px(m->p, m->stride, 16 + i * 24, 8, 20, 20, on * 255, on * 255, on * 255);
    }
}

struct sbuf { struct wl_buffer *wl; struct buf b; struct map m; int busy; uint32_t last; };
struct shown { uint32_t commits, cb, shown, discarded, pending, one, two, more, refresh; uint64_t last; };
struct win { struct wl_surface *surf; struct wp_viewport *vp; struct xdg_surface *xs; struct xdg_toplevel *xt; uint32_t conf; int configured, closed; };

static void sbuf_release(void *d, struct wl_buffer *wl) { (void)wl; ((struct sbuf *)d)->busy = 0; }
static const struct wl_buffer_listener sbuf_listener = { .release = sbuf_release };
static void cb_done(void *d, struct wl_callback *cb, uint32_t serial) { (void)serial; wl_callback_destroy(cb); (*(uint32_t *)d)++; }
static const struct wl_callback_listener cb_listener = { .done = cb_done };
static void fb_presented(void *d, struct wp_presentation_feedback *fb, uint32_t hi, uint32_t lo, uint32_t nsec, uint32_t refresh, uint32_t seq_hi, uint32_t seq_lo, uint32_t flags) {
    struct shown *s = d; (void)seq_hi; (void)seq_lo; (void)flags;
    uint64_t t = ((uint64_t)hi << 32 | lo) * 1000000000ull + nsec;
    s->shown++; if (s->pending) s->pending--;
    if (refresh) s->refresh = refresh;
    if (s->last) {
        uint32_t r = s->refresh ? s->refresh : 16683333u;
        uint64_t k = (t - s->last + r / 2) / r;
        if (k <= 1) s->one++; else if (k == 2) s->two++; else s->more++;
    }
    s->last = t;
    wp_presentation_feedback_destroy(fb);
}
static void fb_discarded(void *d, struct wp_presentation_feedback *fb) {
    struct shown *s = d;
    s->discarded++; if (s->pending) s->pending--;
    wp_presentation_feedback_destroy(fb);
}
static void pres_sync_output(void) {}
static const struct wp_presentation_feedback_listener pres_listener = { .sync_output = (void *)pres_sync_output, .presented = fb_presented, .discarded = fb_discarded };

struct made { struct wl_buffer *wl; int failed; };
static void pm_created(void *d, struct zwp_linux_buffer_params_v1 *p, struct wl_buffer *wl) { (void)p; ((struct made *)d)->wl = wl; }
static void pm_failed(void *d, struct zwp_linux_buffer_params_v1 *p) { (void)p; ((struct made *)d)->failed = 1; }
static const struct zwp_linux_buffer_params_v1_listener pm_listener = { .created = pm_created, .failed = pm_failed };

static void wm_ping(void *d, struct xdg_wm_base *wm, uint32_t serial) { (void)d; xdg_wm_base_pong(wm, serial); }
static const struct xdg_wm_base_listener wm_listener = { .ping = wm_ping };
static void xs_configure(void *d, struct xdg_surface *xs, uint32_t serial) { (void)xs; ((struct win *)d)->conf = serial; ((struct win *)d)->configured = 1; }
static const struct xdg_surface_listener xs_listener = { .configure = xs_configure };
static void xt_configure(void *d, struct xdg_toplevel *xt, int32_t w, int32_t h, struct wl_array *states) { (void)d; (void)xt; (void)w; (void)h; (void)states; }
static void xt_close(void *d, struct xdg_toplevel *xt) { (void)xt; ((struct win *)d)->closed = 1; }
static const struct xdg_toplevel_listener xt_listener = { .configure = xt_configure, .close = xt_close };

/* the compositor's own cpu time, in ticks (0 if it is not to be read) */
static long sway_ticks(void) {
    long total = 0; DIR *dir = opendir("/proc"); struct dirent *e;
    if (!dir) return 0;
    while ((e = readdir(dir))) {
        char p[64], comm[32] = "", buf[1024]; FILE *f; long ut = 0, st = 0; int got = 0;
        if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
        snprintf(p, sizeof p, "/proc/%s/comm", e->d_name);
        if (!(f = fopen(p, "r"))) continue;
        if (!fgets(comm, sizeof comm, f)) { fclose(f); continue; }
        fclose(f);
        if (strcmp(comm, "sway\n")) continue;
        snprintf(p, sizeof p, "/proc/%s/stat", e->d_name);
        if (!(f = fopen(p, "r"))) continue;
        if (fgets(buf, sizeof buf, f)) { char *q = strrchr(buf, ')'); if (q) got = sscanf(q + 1, "%*s %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %ld %ld", &ut, &st); }
        fclose(f);
        if (got == 2) total += ut + st;
    }
    closedir(dir);
    return total;
}

static uint32_t shm_format(uint32_t fmt) {
    return fmt == DRM_FORMAT_RGB565 ? WL_SHM_FORMAT_RGB565 : fmt == DRM_FORMAT_XRGB8888 ? WL_SHM_FORMAT_XRGB8888 : fmt == DRM_FORMAT_ARGB8888 ? WL_SHM_FORMAT_ARGB8888 : 0xffffffffu;
}

static int do_show(double secs) {
    struct conn c; struct offer o; struct gbm_device *g = NULL; struct win win; struct shown st;
    struct sbuf bufs[3]; uint8_t *mems[3];
    char path[64] = "", why[128] = "", f[5], mn[32];
    const char *kind = getenv("PROBE"), *pace = getenv("PACE"), *ms;
    int told = !(ms = getenv("SYNC")) || atoi(ms);
    int shm_mode = kind && !strcmp(kind, "shm"), udma = kind && !strcmp(kind, "udma"), dumb = kind && !strcmp(kind, "dumb");
    int nb = 3, cur = 0, mid = 0, mid_off = 0, dead = 0;
    uint32_t frame = 0, mid_n = 0; uint64_t mid_base = 0;
    double draw_ms = 0, draw_max = 0, run;
    long ticks0, ticks1;
    memset(&win, 0, sizeof win); memset(&st, 0, sizeof st); memset(bufs, 0, sizeof bufs); memset(mems, 0, sizeof mems);
    if (conn_open(&c)) return 1;
    if (!c.wm || !c.pres || (!shm_mode && !c.dmabuf) || (shm_mode && !c.shm)) { fprintf(stderr, "no xdg_wm_base, wp_presentation, wl_shm or zwp_linux_dmabuf_v1 here\n"); return 1; }
    xdg_wm_base_add_listener(c.wm, &wm_listener, &win);
    fourcc_of(g_fmt, f);

    /* the buffers: three, each with a frame of its own to draw in */
    if (shm_mode) {
        size_t stride = g_w * bpp_of(g_fmt), size = stride * g_h;
        uint8_t *pool; int pfd; struct wl_shm_pool *wp;
        pfd = memfd_create("dmabuf-probe", 1);
        if (pfd < 0 || ftruncate(pfd, (off_t)(size * nb)) < 0) return 1;
        pool = mmap(NULL, size * nb, PROT_READ | PROT_WRITE, MAP_SHARED, pfd, 0);
        if (pool == MAP_FAILED) return 1;
        wp = wl_shm_create_pool(c.shm, pfd, (int32_t)(size * nb));
        for (int i = 0; i < nb; i++) {
            bufs[i].wl = wl_shm_pool_create_buffer(wp, (int32_t)(size * i), g_w, g_h, (int32_t)stride, shm_format(g_fmt));
            map_open(&bufs[i].m, NULL, pool + size * i, MAP_UNTOLD, why, sizeof why);
        }
    } else {
        uint64_t mods[64], mod;
        int fd, n;
        if (offer_read(&c, &o)) { fprintf(stderr, "no dmabuf feedback from the compositor\n"); return 1; }
        n = offer_mods(&o, g_fmt, mods, 64);
        if (!n) { fprintf(stderr, "%.4s is not offered by the compositor\n", f); return 1; }
        mod = (ms = getenv("MOD")) ? mod_of(ms) : DRM_FORMAT_MOD_INVALID;   /* no modifier asked: what the driver chooses, linear here */
        if (getenv("MOD") || getenv("SYNC")) { }
        for (int k = 0; !ms && k < n; k++) if (mods[k] == DRM_FORMAT_MOD_INVALID) break;
        if (!udma && !dumb) {
            fd = node_open(o.main_dev, o.has_dev, path, sizeof path);
            g = fd >= 0 ? gbm_create_device(fd) : NULL;
            if (!g) { fprintf(stderr, "no GBM device (%s)\n", strerror(errno)); return 1; }
        }
        for (int i = 0; i < nb; i++) {
            struct made made = { NULL, 0 };
            struct zwp_linux_buffer_params_v1 *p;
            int r = buf_alloc_any(&bufs[i].b, g, mod, dumb ? 2 : udma ? 1 : 0, &mems[i], why, sizeof why);
            if (r) { fprintf(stderr, "buffer %d: %s\n", i, why); return 1; }
            p = zwp_linux_dmabuf_v1_create_params(c.dmabuf);
            zwp_linux_buffer_params_v1_add_listener(p, &pm_listener, &made);
            zwp_linux_buffer_params_v1_add(p, bufs[i].b.fd, 0, bufs[i].b.offset, bufs[i].b.stride, bufs[i].b.mod >> 32, bufs[i].b.mod & 0xffffffff);
            zwp_linux_buffer_params_v1_create(p, g_w, g_h, g_fmt, 0);
            while (!made.wl && !made.failed && wl_display_dispatch(c.dpy) >= 0) ;
            zwp_linux_buffer_params_v1_destroy(p);
            if (!made.wl) { fprintf(stderr, "the compositor would not take buffer %d (%.4s %s)\n", i, f, mod_name(bufs[i].b.mod, mn, sizeof mn)); return 1; }
            bufs[i].wl = made.wl;
            map_open(&bufs[i].m, &bufs[i].b, mems[i], told ? MAP_TOLD : MAP_UNTOLD, why, sizeof why);
            if (!bufs[i].m.p) { fprintf(stderr, "buffer %d: %s\n", i, why); return 1; }
        }
        printf("buffers: %.4s %s, stride %u; the CPU on them by %s%s\n", f, mod_name(bufs[0].b.mod, mn, sizeof mn), bufs[0].b.stride,
               udma ? "their own memory" : "mmap", told ? ", the exporter told each frame" : ", the exporter not told");
    }
    for (int i = 0; i < nb; i++) {
        map_begin(&bufs[i].m); fill_frame(bufs[i].m.p, bufs[i].m.stride, 0); map_end(&bufs[i].m);
        wl_buffer_add_listener(bufs[i].wl, &sbuf_listener, &bufs[i]);
    }

    /* the window, fullscreen */
    win.surf = wl_compositor_create_surface(c.comp);
    if (c.vp) {
        win.vp = wp_viewporter_get_viewport(c.vp, win.surf);
        if (c.out_w > 0) wp_viewport_set_destination(win.vp, c.out_w, c.out_h);
    }
    win.xs = xdg_wm_base_get_xdg_surface(c.wm, win.surf);
    xdg_surface_add_listener(win.xs, &xs_listener, &win);
    win.xt = xdg_surface_get_toplevel(win.xs);
    xdg_toplevel_add_listener(win.xt, &xt_listener, &win);
    xdg_toplevel_set_title(win.xt, "dmabuf-probe");
    xdg_toplevel_set_app_id(win.xt, "dmabuf-probe");
    xdg_toplevel_set_fullscreen(win.xt, c.out);
    wl_surface_commit(win.surf);
    while (!win.configured && !win.closed) { if (wl_display_dispatch(c.dpy) < 0) dead = 1; }
    xdg_surface_ack_configure(win.xs, win.conf);
    if (pace && !strncmp(pace, "mid:", 4)) { mid = 1; mid_off = atoi(pace + 4); }

    /* a frame on show is three old at most: the tiles of the frames the buffer missed, and the new ones */
    ticks0 = sway_ticks();
    uint64_t t_start = now_ns(), t_end = t_start + (uint64_t)(secs * 1e9);
    printf("show: %s %dx%d %.4s, %d buffers, %.1f s, pacing %s, fullscreen\n",
           shm_mode ? "wl_shm" : dumb ? "dumb dmabuf" : udma ? "udmabuf" : "gbm dmabuf", g_w, g_h, f, nb, secs, pace ? pace : "cb");
    while (!win.closed && !dead && now_ns() < t_end) {
        struct sbuf *sb = NULL;
        uint64_t t0; double d;
        struct wp_presentation_feedback *fb;
        if ((!pace || !strcmp(pace, "cb")) && st.commits) {     /* the first frame has no callback to wait for */
            while (!st.cb && !win.closed && !dead) { if (wl_display_dispatch(c.dpy) < 0) dead = 1; }
            st.cb = 0;
        } else if (mid && st.shown) {
            /* mid refresh: <mid_off> us past the vblank instants the compositor has shown at */
            uint32_t r = st.refresh ? st.refresh : 16683333u;
            uint64_t now = now_ns();
            if (!mid_base || now > mid_base + (uint64_t)mid_n * r + r / 2) {
                mid_base = st.last + (uint64_t)mid_off * 1000;
                mid_n = now > mid_base ? (uint32_t)((now - mid_base) / r + 1) : 0;
            }
            uint64_t next = mid_base + (uint64_t)mid_n * r;
            mid_n++;
            while (!win.closed && now_ns() < next) {
                uint64_t left = next - now_ns();
                struct timespec ts = { 0, left > 3000000ull ? 3000000 : (long)left };
                nanosleep(&ts, NULL);
                if (wl_display_dispatch_pending(c.dpy) < 0) dead = 1;
            }
        } else { if (wl_display_dispatch_pending(c.dpy) < 0) dead = 1; usleep(1000); }
        for (int i = 0; i < nb; i++) {
            struct sbuf *t = &bufs[(cur + i) % nb];
            if (t->busy) continue;
            sb = t; cur = (cur + i) % nb; break;
        }
        if (!sb) { if (wl_display_dispatch(c.dpy) < 0) dead = 1; continue; }
        t0 = now_ns();
        map_begin(&sb->m); draw_show(&sb->m, sb->last + 1, frame); map_end(&sb->m);
        d = ms_between(t0, now_ns());
        draw_ms += d; if (d > draw_max) draw_max = d;
        sb->last = frame; sb->busy = 1; frame++; st.commits++;
        wl_surface_attach(win.surf, sb->wl, 0, 0);
        wl_surface_damage(win.surf, 0, 0, g_w, g_h);
        fb = wp_presentation_feedback(c.pres, win.surf);
        wp_presentation_feedback_add_listener(fb, &pres_listener, &st);
        st.pending++;
        wl_callback_add_listener(wl_surface_frame(win.surf), &cb_listener, &st.cb);
        wl_surface_commit(win.surf);
        if (wl_display_flush(c.dpy) < 0 && errno != EAGAIN) dead = 1;
    }
    /* the compositor's last words */
    for (int i = 0; i < 100 && st.pending && !win.closed && !dead; i++) { wl_display_dispatch_pending(c.dpy); usleep(5000); }
    run = ms_between(t_start, now_ns());
    ticks1 = sway_ticks();
    printf("  commits %u in %.2f s (%.1f a second); shown %u (%.1f%%), discarded %u, no word on %u\n",
           st.commits, run / 1000.0, st.commits * 1000.0 / run, st.shown, st.commits ? 100.0 * st.shown / st.commits : 0, st.discarded, st.pending);
    printf("  between shown frames: %u one refresh, %u two, %u longer\n", st.one, st.two, st.more);
    printf("  client: drawing %.2f ms a frame, at most %.2f ms\n", frame ? draw_ms / frame : 0, draw_max);
    if (ticks0 && ticks1 && st.commits) printf("  sway: %.2f ms cpu a commit\n", (double)(ticks1 - ticks0) * 1000 / sysconf(_SC_CLK_TCK) / st.commits);
    wl_surface_attach(win.surf, NULL, 0, 0); wl_surface_commit(win.surf); wl_display_flush(c.dpy);
    for (int i = 0; i < nb; i++) { map_close(&bufs[i].m); buf_free(&bufs[i].b); }
    if (g) gbm_device_destroy(g);
    return 0;
}

int main(int argc, char **argv) {
    const char *cmd = argc > 1 ? argv[1] : "caps", *s;
    if ((s = getenv("FMT")) && strlen(s) == 4) g_fmt = fourcc_of_str(s);
    if ((s = getenv("W"))) g_w = atoi(s);
    if ((s = getenv("H"))) g_h = atoi(s);
    setvbuf(stdout, NULL, _IOLBF, 0);     /* a line at a time: over ssh it is read as it comes */
    if (!strcmp(cmd, "caps")) return do_caps();
    if (!strcmp(cmd, "write")) return do_write();
    if (!strcmp(cmd, "show")) return do_show(argc > 2 ? atof(argv[2]) : 10.0);
    fprintf(stderr, "usage: dmabuf-probe caps|write|show [secs]\n");
    return 2;
}