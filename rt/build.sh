#!/bin/sh
# pocket-tank on the Surface RT: the build.
#
#   rt/build.sh host                 for this desktop (a Wayland one): the port itself, run here for a check
#   rt/build.sh cross                for the device: in the srt-ptank-build container (zig cc, Alpine armv7, NEON)
#   rt/build.sh stage [check]        what the device gets, under build/stage/ (after cross)
#   rt/build.sh deploy [user@]host   stage, then /opt/pocket-tank on the device over ssh
#   rt/build.sh tools                ptprof.so, the main thread's sampler (rt/tools/ptprof.c), for the device
#   rt/build.sh probe               dmabuf-probe (rt/tools/dmabuf-probe.c): whether the GPU can take the tank's frames as dmabufs
#   rt/build.sh check                the simulator's own headless tests, on the host's build
#
# The simulator's tree is upstream's, at rt/UPSTREAM_COMMIT with rt/patches/ applied,
# in a git worktree of its own per build (build/<arch>-src), so the checkout stays as
# it was cloned. Upstream's own Makefile builds it, with rt/pt.mk appended.
#
# The container is kept (docker start it if it is stopped): the host is a desk too,
# so every build there is limited as the desk can bear (CPUS, NICE, -j).
set -eu
cd "$(dirname "$0")/.."                 # pocket-tank/
PT=$PWD
ARCH=${1:-cross}; [ $# -gt 0 ] && shift
CPUS=12                                 # of 16: the rest are the desk's
COMMIT=$(cat rt/UPSTREAM_COMMIT)
CROSS_FLAGS='-D_POSIX_C_SOURCE=200809L -Wno-date-time -Wno-error=date-time'   # clock_gettime and its kin under -std=c11; zig cc calls __DATE__ an error

# ---- the tree: upstream at COMMIT, the patches on it ----
# The repository that holds upstream's history: the upstream/ clone beside rt/ (the working copy), or this repository
# itself (a fork's: rt/ sits in its tree, on its own branch)
REPO=$PT/upstream
[ -e "$REPO/.git" ] || REPO=$PT
tree() {   # $1 = host | armv7
    src=build/$1-src
    if [ "$(git -C "$src" rev-parse HEAD 2>/dev/null)" != "$COMMIT" ]; then
        rm -rf "$src"
        git -C "$REPO" worktree prune
        git -C "$REPO" worktree add --detach "$PT/$src" "$COMMIT" >/dev/null
    fi
    git -C "$src" checkout -q -- . 2>/dev/null || true
    git -C "$src" clean -qfd -e 'build*' -e 'fishsim*' -e .zig-cache || true
    for p in rt/patches/*.patch; do [ -f "$p" ] && git -C "$src" apply "../../$p"; done
    echo "tree: $src at $(git -C "$src" describe --always --dirty), $(ls rt/patches/*.patch 2>/dev/null | wc -l | tr -d ' ') patch(es)"
}

xml_dir() { if [ -d /usr/share/wayland-protocols/stable ]; then echo /usr/share/wayland-protocols; else echo /home/lei/rt-grate/sysroot/usr/share/wayland-protocols; fi; }

case "$ARCH" in
host)
    tree host
    cd build/host-src/sim
    nice -n 19 make -j$CPUS -f Makefile -f "$PT/rt/pt.mk" TAB5=1 RT_ARCH=host RT_DIR="$PT/rt" \
         XML_DIR="$(xml_dir)" EXTRA_CFLAGS="$CROSS_FLAGS" fishsim-tab5
    echo "built: $PT/build/host-src/sim/fishsim-tab5 (run it from sim/: ../model and ../assets are beside it)"
    ;;
cross)
    W=/work/pocket-tank               # the same tree, as the container sees it
    tree armv7
    docker start srt-ptank-build >/dev/null 2>&1 || true
    docker exec srt-ptank-build test -x $W/rt/toolchain/pt-cc || {
        docker cp rt/toolchain/pt-cc srt-ptank-build:$W/rt/toolchain/pt-cc
        docker exec srt-ptank-build chmod +x $W/rt/toolchain/pt-cc; }
    docker exec srt-ptank-build sh -c "[ -f $W/sysroot/usr/include/alsa/asoundlib.h ] || sh $W/rt/sysroot.sh" \
        || { docker cp rt/sysroot.sh srt-ptank-build:$W/rt/sysroot.sh && docker exec srt-ptank-build sh $W/rt/sysroot.sh; }
    # as the host's own user, zig's cache beside the tree: what the build writes is the host's, and the next build is incremental
    mkdir -p build/zig-cache
    # the shim's objects anew every time (four small files): make does not see a flag change, and objects built
    # with a probe in them, linked without its -Wl,--wrap, put a tank on the device that dies at start
    rm -rf rt/build/armv7
    docker exec -u 1000:1000 -e HOME=/tmp -e ZIG_GLOBAL_CACHE_DIR=$W/build/zig-cache -e ZIG_LOCAL_CACHE_DIR=$W/build/zig-cache \
        srt-ptank-build sh -c "cd $W/build/armv7-src/sim && nice -n 19 make -j$CPUS -f Makefile -f $W/rt/pt.mk TAB5=1 RT_ARCH=armv7 RT_DIR=$W/rt \
         PTCC=$W/rt/toolchain/pt-cc XML_DIR=$W/sysroot/usr/share/wayland-protocols EXTRA_CFLAGS='$CROSS_FLAGS' fishsim-tab5"
    readelf -A build/armv7-src/sim/fishsim-tab5 | grep -E "Tag_CPU_name|Tag_FP_arch|Tag_Advanced_SIMD"
    echo "built: $PT/build/armv7-src/sim/fishsim-tab5 ($(stat -c %s build/armv7-src/sim/fishsim-tab5) bytes)"
    ;;
stage)
    stage=build/stage/opt/pocket-tank
    bin=build/armv7-src/sim/fishsim-tab5
    [ -x "$bin" ] || { echo "no cross build: rt/build.sh cross first" >&2; exit 1; }
    rm -rf build/stage; mkdir -p $stage/sim $stage/model/out $stage/assets/sounds $stage/bin
    ${PT_STRIP:-llvm-strip} -o $stage/sim/fishsim "$bin"
    cp build/armv7-src/model/out/model_q4.bin build/armv7-src/model/out/tokenizer.bin $stage/model/out/
    cp build/armv7-src/assets/sounds/sounds.bin $stage/assets/sounds/
    cp build/armv7-src/LICENSE build/armv7-src/NOTICE $stage/
    cp rt/pocket-tank.sh $stage/bin/pocket-tank
    mkdir -p $stage/tools && cp rt/tools/ptsym.py $stage/tools/     # the sampler and what names its samples
    [ -f rt/build/ptprof.so ] && cp rt/build/ptprof.so $stage/tools/
    [ -f rt/build/dmabuf-probe ] && cp rt/build/dmabuf-probe $stage/tools/
    [ "${1:-}" = check ] && { file $stage/sim/fishsim; readelf -d $stage/sim/fishsim | grep NEEDED; }
    du -sh build/stage; ls -la $stage/sim
    ;;
deploy)
    host=${1:-lei@192.168.31.153}
    "$0" stage >/dev/null                       # always from the cross build there now: a stale stage ran the tank old, twice
    tar -C build/stage -czf build/stage.tgz opt
    scp -q build/stage.tgz "$host:/tmp/pocket-tank-stage.tgz"
    # /opt/pocket-tank is the user's own there (made once: sudo mkdir -p /opt/pocket-tank && sudo chown lei /opt/pocket-tank);
    # its contents are swapped whole - the tank's save is not in it (~/.cache/pocket-tank), so nothing of the keeper's is touched
    ssh "$host" 'set -e
        d=/opt/pocket-tank
        [ -d $d ] || { echo "no $d on the device: make it first, the user'"'"'s own" >&2; exit 1; }
        rm -rf /tmp/pocket-tank.new && mkdir /tmp/pocket-tank.new
        tar -xzf /tmp/pocket-tank-stage.tgz -C /tmp/pocket-tank.new && rm -f /tmp/pocket-tank-stage.tgz
        find $d -mindepth 1 -delete && cp -a /tmp/pocket-tank.new/opt/pocket-tank/. $d/ && rm -rf /tmp/pocket-tank.new
        ls -la $d $d/sim | head -20'
    ;;
tools)
    # ptprof, the sampler of the main thread (rt/tools/ptprof.c): for the device, cross-built like the tank
    docker exec -u 1000:1000 -e HOME=/tmp -e ZIG_GLOBAL_CACHE_DIR=/work/pocket-tank/build/zig-cache -e ZIG_LOCAL_CACHE_DIR=/work/pocket-tank/build/zig-cache \
        srt-ptank-build sh -c "nice -n 19 /work/pocket-tank/rt/toolchain/pt-cc -O2 -shared -fPIC -o /work/pocket-tank/rt/build/ptprof.so /work/pocket-tank/rt/tools/ptprof.c"
    readelf -h rt/build/ptprof.so | grep -E "Machine"
    ;;
probe)
    # dmabuf-probe (rt/tools/dmabuf-probe.c): what the device's compositor, GBM and EGL take as a dmabuf, cross-built like the tank
    docker exec -u 1000:1000 -e HOME=/tmp -e ZIG_GLOBAL_CACHE_DIR=/work/pocket-tank/build/zig-cache -e ZIG_LOCAL_CACHE_DIR=/work/pocket-tank/build/zig-cache \
        srt-ptank-build sh -c 'W=/work/pocket-tank; S=$W/sysroot; X=$S/usr/share/wayland-protocols; O=$W/rt/build/probe
        mkdir -p $O && cd $O || exit 1
        for p in unstable/linux-dmabuf/linux-dmabuf-unstable-v1 stable/viewporter/viewporter stable/xdg-shell/xdg-shell stable/presentation-time/presentation-time; do
            n=$(basename $p)
            wayland-scanner client-header $X/$p.xml $n-client-protocol.h && wayland-scanner private-code $X/$p.xml $n-protocol.c || exit 1
        done
        nice -n 19 $W/rt/toolchain/pt-cc -O2 -Wall -I$O -I$S/usr/include/libdrm -o $W/rt/build/dmabuf-probe $W/rt/tools/dmabuf-probe.c *-protocol.c -lwayland-client -lgbm -lEGL -lGLESv2'
    ;;
check)
    # upstream's own short list has --selftest-shop and --selftest-touch-port, which this port fails by what it is (rt/README.md,
    # "The tests"); these pass and touch what the patches touch. On a HOME of its own: upstream's tests read and write
    # ~/.cache/pocket-tank. (The whole of upstream's list: rt/tools/selftest-suite.sh.)
    cd build/host-src/sim
    d=$(mktemp -d); export HOME=$d PT_SHELF_DIR=$d/shelf
    for t in --selftest --selftest-hunger --selftest-vicons --selftest-bigshelf --selftest-bigshop --selftest-bigset --selftest-keeper-panes --selftest-shelf --selftest-tiles; do
        printf '%s: ' "$t"; PT_GFX=low nice -n 19 ./fishsim-tab5 "$t" 2>&1 | grep -c -E "^FAIL" | sed 's/^0$/ok/; s/^[1-9].*/FAILURES/'
    done
    printf -- '--selftest-switcher: '; nice -n 19 ./fishsim-tab5 --selftest-switcher $d/sw 2>&1 | tail -1 | cut -c1-80           # rt/patches/0004: the swap's restart in the process
    printf -- '--selftest-switcher, the real restart: '; PT_SWITCHER_TEST_EXEC=1 nice -n 19 ./fishsim-tab5 --selftest-switcher $d/sw 2>&1 | tail -1 | cut -c1-80
    rm -rf $d
    ;;
*) echo "usage: rt/build.sh host|cross|tools|probe|stage|deploy|check" >&2; exit 2 ;;
esac
