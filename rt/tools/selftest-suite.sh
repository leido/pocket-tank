#!/bin/sh
# rt/tools/selftest-suite.sh <sim dir> <binary> <out dir>
#   e.g. rt/tools/selftest-suite.sh build/host-src/sim fishsim-tab5 build/suite
# upstream's `make TAB5=1 check` - the big world's list (160 tests on e8f15d0), the rest of its recipe and its controls -
# one test at a time and on past a failure (make's own stops at the first), on a HOME and a shelf directory of their
# own: nothing under the desktop's ~/.cache/pocket-tank is read or written (upstream's tests take both from there).
# <out dir>/<test>.out is what a test printed, <out dir>/summary.txt a line each: rc, FAIL lines, seconds.
# A FAIL that is not on the list in rt/README.md ("The tests") is new. (check-mix-control, which builds its own
# binary, is not run here.) About a quarter of an hour, one core.
set -u
SIM=$(cd "$1" && pwd); BIN=$2
mkdir -p "$3"; OUT=$(cd "$3" && pwd); cd "$SIM" || exit 2
mkdir -p "$OUT/home" "$OUT/shelf"; : > "$OUT/summary.txt"
export HOME="$OUT/home" PT_SHELF_DIR="$OUT/shelf"
LIST=$(nice -n 19 make -s -f Makefile TAB5=1 --eval='pt-print-list: ; @echo $(SELFTESTS)' pt-print-list)
[ -n "$LIST" ] || { echo "no list: not upstream's sim/ directory?" >&2; exit 2; }
one() {   # $1 = a name for the files, $2... = VAR=val, "--", the arguments
    name=$1; shift
    envs=""; while [ "$1" != "--" ]; do envs="$envs $1"; shift; done; shift
    s=$(date +%s)
    env $envs timeout 2400 nice -n 19 "./$BIN" "$@" > "$OUT/$name.out" 2>&1
    rc=$?; e=$(( $(date +%s) - s ))
    f=$(grep -a -c '^FAIL' "$OUT/$name.out")
    echo "$name [$envs] rc=$rc fail=$f ${e}s | $(grep -a -E 'PASS|FAIL' "$OUT/$name.out" | tail -1 | cut -c1-160)" >> "$OUT/summary.txt"
}
for t in $LIST; do one "${t#--}" -- "$t"; done
# the rest of the check recipe
one pw PW_ONLY=ABCDEFNTSWZRQ SBG_SITE="$SIM/../site/src/assets/tankbackup.js" -- --selftest-pw
one split-thread PT_SPLIT_TREE=1 -- --selftest-split-thread
one seam SEAM_DECLINE=1 SEAM_EVENTS=600 -- --selftest-seam
one sbg-stale -- --selftest-sbg-stale
one sbg2-show-0 SBG2_IDLE=2 -- --sbg2-show 0
one sbg2-show-1 SBG2_IDLE=2 -- --sbg2-show 1
# the controls (an older rule switched back by its variable): NAME=VALUE:the test; each must FAIL, rc=1
for c in PT_BOOT_LIGHT_OLD=1:--selftest-boot-light PT_BADGE_OLD=1:--selftest-badge-depth PT_DEN_OPEN=1:--selftest-den \
         PT_DEN_V=0:--selftest-den-shade PT_BB_NOCRC=1:--selftest-blackbox PT_LOOP_ONE_LIGHT=1:--selftest-tree \
         PT_STACK_SHADOW_OLD=1:--selftest-stack PT_I2C_OLDRULE=1:--selftest-i2cguard PT_CRAB_ARCH_OLD=1:--selftest-crab-walkin; do
    one "control-${c%%=*}" "${c%%:*}" -- "${c#*:}"
done
# the port's own: MY TANKS on a scratch save, the restart after a swap in the process and the real execv
one switcher -- --selftest-switcher "$OUT/sw"
one switcher-restart PT_SWITCHER_TEST_EXEC=1 -- --selftest-switcher "$OUT/sw"
echo DONE >> "$OUT/summary.txt"
