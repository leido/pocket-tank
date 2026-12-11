#!/usr/bin/env python3
"""Names what rt/tools/ptprof.c measured on the device.

  rt/tools/ptsym.py <dump> <unstripped build> [--top=N]

The dump is the executable's load address, the main thread's program counters
(one a line of CPU time), the copies of 4 KB and more by the function that
called memcpy, and the count of the smaller ones. A program counter is taken
off the load address and given the function that holds it in the build's
symbol table (static functions are there too; what a compiler inlined is its
caller's, and what is in libc or another library is under its return address
into the build).
"""
import bisect
import subprocess
import sys
from collections import Counter


def symbols(path):
    out = subprocess.run(['nm', '--defined-only', '-n', path], capture_output=True, text=True).stdout
    addrs, names = [], []
    for line in out.splitlines():
        parts = line.split(' ', 2)
        if len(parts) != 3 or parts[1] not in 'tTwW' or parts[2].startswith('$'):
            continue
        try:
            addrs.append(int(parts[0], 16))
        except ValueError:
            continue
        names.append(parts[2])
    return addrs, names


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    opts = dict(a[2:].split('=', 1) for a in sys.argv[1:] if a.startswith('--'))
    if len(args) != 2:
        sys.exit(__doc__)
    dump, build = args
    top = int(opts.get('top', 45))
    addrs, names = symbols(build)
    pcs, copies, small = [], {}, [0, 0]
    with open(dump) as f:
        head = f.readline().split()                      # base <hex> main <n> other <n>
        base, other = int(head[1], 16), int(head[3])
        for line in f:
            w = line.split()
            if len(w) == 1:
                pcs.append(int(w[0], 16))
            elif w[0] == 'copy':                         # copy <caller> <calls> <bytes>
                calls, nbytes = int(w[2]), int(w[3])
                copies[int(w[1], 16)] = (calls, nbytes)
            elif w[0] == 'copies':
                small = [int(w[1]), int(w[2])]

    def name(pc):
        i = bisect.bisect_right(addrs, pc - base) - 1
        return names[i] if i >= 0 else '?'

    self_time = Counter(name(pc) for pc in pcs)
    total = len(pcs)
    print(f"{total} samples of the main thread, {other} of the other threads "
          f"({100.0 * other / max(1, total + other):.0f}% of the CPU burned was theirs)")
    for fn, n in self_time.most_common(top):
        print(f"{100.0 * n / total:6.2f}%  {fn}")
    if copies:
        print("copies of 4 KB and more, by the function that called memcpy:")
        by_fn = Counter()
        for caller, (calls, nbytes) in copies.items():
            by_fn[name(caller - 4)] += nbytes              # the return address is past the call
        for fn, nbytes in by_fn.most_common(top):
            print(f"{nbytes / 1e6:8.1f} MB  {fn}")
        print(f"the main thread's smaller copies: {small[0]} of 256 B..4 KB, {small[1]} of 4..64 KB")


if __name__ == '__main__':
    main()
