/* pt_internal.h - what the four parts of the Surface RT's platform share.
 *
 * pt_sdl.c    the SDL3 the simulator calls (include/SDL3/SDL.h): time, the
 *             event loop, and the window's arithmetic over
 * pt_win.c    the wl_shm window the compositor scales (its frames dmabufs where the compositor takes them)
 * pt_input.c  wl_touch as the finger, the mouse, the keyboard
 * pt_audio.c  the mixer's output to an ALSA device
 */
#ifndef PT_INTERNAL_H
#define PT_INTERNAL_H

#include <SDL3/SDL.h>

#include <stdbool.h>
#include <stdint.h>
#include <wayland-client.h>

#include "pt_t_bufs.h"
#include "linux-dmabuf-unstable-v1-client-protocol.h"
#include "presentation-time-client-protocol.h"
#include "viewporter-client-protocol.h"
#include "xdg-shell-client-protocol.h"

extern struct wl_display *pt_dpy;
extern struct wl_compositor *pt_compositor;
extern struct wl_shm *pt_shm;
extern struct wl_seat *pt_seat;
extern struct xdg_wm_base *pt_wm_base;
extern struct wp_viewporter *pt_viewporter;
extern struct wp_presentation *pt_pres;   /* when the compositor says when a frame was shown (NULL: it does not) */
extern struct zwp_linux_dmabuf_v1 *pt_dmabuf;   /* the compositor's dmabuf offer (NULL: none) */
extern int pt_out_w, pt_out_h;   /* the output's mode, when the compositor said it */
extern bool pt_quit;             /* the compositor's close, or SIGTERM: the loop saves and leaves */

struct pt_tex { int w, h, pitch; const void *pixels; };

/* the one window. The simulator's picture is three sizes: the glass (its canvas, tex_*),
   the window the compositor made (win_*, logical px) and the renderer's output (out_*), the
   px its rectangles are drawn in. A touch lands in the buffer's px, which are the output's. */
extern struct pt_win {
    struct wl_surface   *surface;
    struct xdg_surface  *xs;
    struct xdg_toplevel *xt;
    struct wp_viewport  *vp;
    int  tex_w, tex_h, win_w, out_w, win_h, out_h;
    bool logical;              /* SDL_SetRenderLogicalPresentation: the output is the glass, whatever the window */
    struct pt_tex tex[4]; int n_tex;
    /* what the next frame holds when it is presented: a clear, a draw, or both */
    bool clear_armed, draw_armed;
    uint16_t clear_px;
    const struct pt_tex *draw_tex; SDL_FRect draw_dst;
} pt_win;

uint64_t pt_now_ns(void);
void pt_pump(int timeout_ms);       /* the compositor's events, waiting up to timeout_ms for them */
void pt_fail(const char *fmt, ...); /* SDL_GetError's text, and a line on stderr */

bool pt_win_create(const char *title, int w, int h, SDL_WindowFlags flags);
bool pt_win_layout(void);           /* after a configure, or a new glass: the window's and the output's size */
bool pt_win_wait_configured(int timeout_ms);
bool pt_win_present(void);
extern uint64_t pt_wait_ns, pt_copy_ns;  /* the present's wait for a buffer and its copy, summed for the frame line */
extern unsigned pt_v_shown, pt_v_dropped; /* the frames the compositor says it showed, and passed over */
void pt_win_gate(uint64_t ns);               /* the loop's wait before a frame ended then (the trace) */
void pt_win_wait_frame(int timeout_ms);   /* until the last frame's callback: it is on the glass */
void pt_win_shm_listen(void);              /* with wl_shm's bind: the formats come at once */

/* a frame drawn straight into the compositor's buffer (rt/pt_tiles.h): the buffer the compositor is
   done with, its px, and whether the one presented is such a buffer (its pixels are the canvas) */
extern const struct pt_t_bufs pt_win_t_bufs;
int pt_win_acquire(void);
uint16_t *pt_win_px(int i);
bool pt_win_direct(const void *pixels);
bool pt_win_paced(void);               /* the commits are placed by wp_presentation: the frame callbacks are not waited for */

void pt_in_start(void);                 /* the seat's touch, pointer and keyboard */
void pt_in_listen(void);               /* with wl_seat's bind: its capabilities come at once */
const bool *pt_in_keys(void);
bool pt_in_pending(void);               /* finger samples the loop has not seen yet */
Uint32 pt_in_mouse(float *x, float *y); /* one sample of the finger, in window px */

void pt_audio_period(int frames);     /* SDL's sample-frames hint: the frames a mix is asked for */
SDL_AudioStream *pt_audio_open(const SDL_AudioSpec *spec, SDL_AudioStreamCallback cb, void *ud);
void pt_audio_resume(SDL_AudioStream *st);
void pt_audio_lock(SDL_AudioStream *st);
void pt_audio_unlock(SDL_AudioStream *st);
bool pt_audio_put(SDL_AudioStream *st, const void *buf, int len);

#endif
