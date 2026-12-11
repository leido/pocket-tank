#!/usr/bin/env python3
"""Names the copies a PT_MEMTRACE=1 build of the tank counted (rt/build.sh cross, PT_WRAP_MEM):
  rt/tools/ptmc.py <mc lines> <that unstripped build>"""
import bisect, subprocess, sys
from collections import Counter
out = subprocess.run(['nm', '--defined-only', '-n', sys.argv[2]], capture_output=True, text=True).stdout
addrs, names = [], []
for line in out.splitlines():
    p = line.split(' ', 2)
    if len(p) == 3 and p[1] in 'tTwW':
        addrs.append(int(p[0], 16)); names.append(p[2])
base, by, cnt = None, Counter(), Counter()
for l in open(sys.argv[1]):
    w = l.split()
    if w[0] == 'mc-base': base = int(w[1], 16); continue
    if w[0] == 'mc-small': print("smaller copies: %s of 256 B..4 KB, %s of 4..64 KB" % (w[1], w[2])); continue
    caller = int(w[1], 16) - 4
    i = bisect.bisect_right(addrs, caller - base) - 1
    by[names[i] if i >= 0 else '?'] += int(w[3]); cnt[names[i] if i >= 0 else '?'] += int(w[2])
print("copies of 64 KB and more, by the function that called memcpy:")
for n, b in by.most_common(24):
    print(f"{b / 1e6:9.1f} MB  {cnt[n]:6d} calls  {b / cnt[n] / 1024:7.1f} KB avg  {n}")
