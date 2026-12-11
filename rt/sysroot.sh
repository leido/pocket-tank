#!/bin/sh
# The Surface RT's libc and libraries for the cross build: Alpine edge armv7's,
# the device's own. Done once, inside the srt-ptank-build container (rt/build.sh
# does it): /work/pocket-tank/sysroot is this directory's sysroot/. Its own,
# apart from the mesa and luciole builds' /work/sysroot, so neither moves the other.
set -e
ROOT=/work/pocket-tank/sysroot
REPOS="--repository https://dl-cdn.alpinelinux.org/alpine/edge/main
       --repository https://dl-cdn.alpinelinux.org/alpine/edge/community"
[ -f $ROOT/usr/lib/libasound.so ] && [ -f $ROOT/usr/include/alsa/asoundlib.h ] && { echo "sysroot: already there ($ROOT)"; exit 0; }

add() {   # the CDN drops its index now and then: a few tries
    n=0
    until apk add --root $ROOT --arch armv7 --no-cache --allow-untrusted $REPOS "$@"; do
        n=$((n + 1)); [ $n -ge 6 ] && return 1
        echo "sysroot: apk add failed, again ($n)"; sleep 10
    done
}
mkdir -p $ROOT/etc/apk
cp -r /etc/apk/keys $ROOT/etc/apk/
apk add --root $ROOT --initdb --arch armv7 --no-cache --allow-untrusted $REPOS alpine-keys   # (the image's keys are behind edge's)
add musl-dev wayland-dev wayland-protocols libxkbcommon-dev alsa-lib-dev mesa-dev libdrm-dev   # mesa-dev, libdrm-dev: rt/tools/dmabuf-probe.c (GBM, EGL, dmabuf)
echo "sysroot: $(ls $ROOT/usr/lib | wc -l) libraries in $ROOT/usr/lib"
