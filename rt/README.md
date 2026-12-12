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
| `patches/0004-tank-switcher.patch` | MY TANKS and the VISITORS page in the window, answered as the Tab5 firmware answers them (below) |
| `patches/0005-battery.patch` | the Surface RT's own battery on the pill and the battery page: the kernel's gauge (`/sys/class/power_supply/surface-rt-battery`), read once a second. Upstream's simulator has a pretend cell that starts at 72%; `PT_BATTERY=0`, or a machine with no such battery, keeps it |
| `tools/` | the dmabuf probe, the sampler, the preview hooks, `selftest-suite.sh` |
| `device/` | what the device itself runs: the user service, the desktop entry, and the Win key's script (the tank starts or stops on it) |
| `build.sh` | `host`, `cross`, `probe`, `stage`, `deploy`, `tools`, `check` |

## Build

    rt/build.sh host      # the simulator for this machine, in build/host-src/sim/fishsim-tab5
    rt/build.sh cross     # for the device, in a container (zig cc, the Alpine armv7 sysroot from rt/sysroot.sh)
    rt/build.sh stage     # build/stage/opt/pocket-tank, what the device has
    rt/build.sh deploy    # copies it to /opt/pocket-tank on the device (stop the service there first)

Each one first makes the tree: upstream at the commit in `UPSTREAM_COMMIT`, then `patches/*.patch` on it.

## MY TANKS and the VISITORS page

Upstream's simulator never answered the keeper page's MY TANKS and VISITORS: the shelf,
the swap and the visitors' book are common code, and only the firmware's main.c drives
them. `patches/0004-tank-switcher.patch` drives them in the window, as the firmware does
on its big screens:

- the keeper page's 我的鱼缸 and 访客, and the same two in the rail of the settings and the shop
- MY TANKS: the tank on the glass (现在) and the shelf; a card (改名; for a shelved tank
  已暂停 / 休眠中 / 换入 / 更多, which is 移除); MOVE, by a finger held 0.7 s on a shelved tank;
  THE LIBRARY (图鉴): 新鱼缸 (the first fish tank is free; with one on the glass another is 300
  sand dollars, and a tap that cannot pay does nothing, as on the boards), and the jelly,
  piranha and minnow tanks as a note only, as on upstream's big screens
- 换入 (SWAP IN): everything saved, the tanks moved (journaled: a power cut leaves the
  tank that left safe in its slot, and the next boot finishes the swap), then the program
  restarts into the other tank. On the device that is about 7 s, the desktop in between
- VISITORS: the page. The simulator has no live link, so no fish ever visits: it stays at 0 / 120
- the padlock does nothing, as in upstream's own simulator (the touch lock is the boards')

`PT_SWITCHER=0` in the environment leaves the shelf asleep at boot. The shelf's store is
`~/.cache/pocket-tank/storage.bin` (2.9 MB, made at the first boot) and its records
`frame/now` and `frame/next`; a save from before it is tank 1, MY TANK, and loads as it did.

`--selftest-switcher <prefix>` is all of it on a scratch save (`PT_SHELF_DIR`): NEW TANK,
SWAP IN, back by name, PAUSED / DORMANT, RENAME, REMOVE, MOVE, and a save from before the
shelf. With `PT_SWITCHER_TEST_EXEC=1` the restart after a swap is the real `execv`; without
it, the boot's order in the same process (`PT_SWITCHER_NORESTART`). The patch is made by
`patches/make-switcher-patch.py` from `switcher-block.inc` and `switcher-selftest.inc`.

## The tests

`rt/build.sh check` is the short one: half a minute, nine of the simulator's tests
and the switcher's two, on a HOME of their own. `rt/tools/selftest-suite.sh build/host-src/sim fishsim-tab5 build/suite`
is upstream's own list for the Tab5 (`make TAB5=1 check`: 160 tests, the rest of its recipe
and its controls; a quarter of an hour), one at a time and on past a failure, and writes
`build/suite/summary.txt`. On e8f15d0 with the five patches 153 of the 160 pass. The seven
that do not fail the same way without the switcher: they are what the port is.

- `--selftest-touch-port` (25 lines) and `--selftest-crit-names` type English names on the letter wheel that 0003 replaces
- `--selftest-card-golden` and `--selftest-switch-off` hash and measure the English card and the English note
- `--selftest-passport` wants every byte of a name printable ASCII (0x80-0xBF is a character of a Chinese name here)
- `--selftest-bigheld` counts upstream's tile ops, which 0001 replaces
- `--selftest-llm` paces the model with `SDL_Delay`, which the platform layer only waits in
  once the window is up: the same sources built on SDL3 pass it

(`PT_LOOP_ONE_LIGHT=1 --selftest-tree`, one of the recipe's controls, passes on upstream's
own tree at this commit too.) After a merge from upstream, a FAIL that is not on this list is new.

## Following upstream

    git fetch upstream && git merge upstream/main
    (if a patch no longer applies) regenerate it with its script in patches/, from a clean worktree of the new commit
    put the new commit in UPSTREAM_COMMIT, build, and try it on the device

## Measured on the device

About 61.5 frames a second, 6 ms of the main thread a frame, sway 2 ms a frame
a dmabuf frame against 11-13 for wl_shm; 24 MB of memory, and one core's worth
of CPU while the tank is on screen (it draws every frame).

The licence is upstream's (PolyForm Noncommercial 1.0.0), and it covers this too.
