/* pt_t_bufs.h - the frame buffers pt_tiles.h draws a frame into.
 *
 * The live tank's are the wl_shm buffers themselves (rt/pt_win.c: the frame is
 * drawn straight into the one the compositor is done with, and committed from
 * there - no copy). The simulator's tests hand it plain memory (the tile test
 * holds what it drew against a whole render of the same frame). */
#ifndef PT_T_BUFS_H
#define PT_T_BUFS_H

#include <stdint.h>

struct pt_t_bufs {
    /* a buffer to draw this frame in: one the compositor is done with (the
       call waits for one). Its pixels are the glass's own, a row of TANK_W
       uint16. -1: none such (a window of another shape: the caller draws its
       own canvas and lets the window scale it, as before) */
    int (*acquire)(void *ud);
    uint16_t *(*px)(void *ud, int i);
    /* what the frame changed there: this block of buffer i (frame px), or
       everything (w < 0) - the compositor is told no more needs reading.
       NULL: it is told the whole frame, whatever was drawn */
    void (*damage)(void *ud, int x, int y, int w, int h);
};

#endif
