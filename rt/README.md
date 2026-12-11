# Pocket Tank on the Surface RT (Tegra 3)

A port of the simulator to the original Surface RT, where upstream's SDL3 build
has no display server to run on: Alpine Linux / postmarketOS "rt-grate", sway
on Wayland, Mesa's `grate` driver for the GPU (OpenGL ES 2 only).

Nothing under upstream's tree is edited. The changes live here:

| | |
|---|---|
| `pt_sdl.c`, `pt_win.c`, `pt_input.c`, `pt_audio.c`, `include/SDL3/` | the platform layer: about forty of the simulator's SDL3 calls, answered with libwayland / xkbcommon / ALSA |
| `pt_tiles.h`, `patches/0001-pt-tiles.patch` | the frame drawn into the window's own buffers, only the tiles that changed (upstream's Tab5 firmware path, into the compositor's three rotating buffers); `PT_LLM=1` starts with the model's brain |
| `pt_win.c` | the buffers as DRM dumb buffers exported as dmabuf (`zwp_linux_dmabuf_v1`, RGB565): the compositor no longer copies each frame. `PT_RT_DMA=0` is the wl_shm path |
| `patches/0002-zh-CN.patch`, `pt_i18n.h`, `i18n/` | the glass in Chinese: every line through `text_w` / `draw_text`, looked up in `pt_i18n_dict.h` (whole lines, and the lines made at run time with a number or a name in them), hanzi from a 12 px bitmap font. `PT_LANG=en` is the English |
| `patches/0003-zh-name.patch` | fish named in Chinese: three characters at most, picked from a pool of common ones (a byte a character in the name), and a button that offers a made name |
| `tools/` | the dmabuf probe, the sampler, the preview hooks |
| `device/` | what the device itself runs: the user service, the desktop entry, and the Win key's script (the tank starts or stops on it) |
| `build.sh` | `host`, `cross`, `probe`, `stage`, `deploy`, `tools`, `check` |

## Build

    rt/build.sh host      # the simulator for this machine, in build/host-src/sim/fishsim-tab5
    rt/build.sh cross     # for the device, in a container (zig cc, the Alpine armv7 sysroot from rt/sysroot.sh)
    rt/build.sh stage     # build/stage/opt/pocket-tank, what the device has
    rt/build.sh deploy    # copies it to /opt/pocket-tank on the device (stop the service there first)

Each one first makes the tree: upstream at the commit in `UPSTREAM_COMMIT`, then `patches/*.patch` on it.

## Following upstream

    git fetch upstream && git merge upstream/main
    (if a patch no longer applies) regenerate it with its script in patches/, from a clean worktree of the new commit
    put the new commit in UPSTREAM_COMMIT, build, and try it on the device

## Measured on the device

About 61.5 frames a second, 6 ms of the main thread a frame, sway 2 ms a frame
a dmabuf frame against 11-13 for wl_shm; 24 MB of memory, and one core's worth
of CPU while the tank is on screen (it draws every frame).

The licence is upstream's (PolyForm Noncommercial 1.0.0), and it covers this too.
