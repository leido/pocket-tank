#!/usr/bin/env python3
"""Writes rt/pt_i18n_dict.h (the zh-CN dictionary: the simulator's English line, and its Chinese) from the zh_*.tsv
files beside this script (whole lines) and the fmt_*.tsv ones (lines with places for numbers and names), and rt/pt_i18n_font.h for the hanzi in it (genfont.py). Run it after editing a tsv."""
import glob, os, subprocess, sys
here = os.path.dirname(os.path.abspath(__file__)); rt = os.path.dirname(here)
d = {}
def tsv(pattern):
    for f in sorted(glob.glob(os.path.join(here, pattern))):
        for line in open(f, encoding='utf-8'):
            if '\t' in line:
                en, zh = line.rstrip('\n').split('\t', 1)
                if en and zh: yield en, zh
d = dict(tsv('zh_*.tsv'))
# a line made at run time with a number or a name in it: its format (the simulator's snprintf), and the Chinese with
# the same places. Matched by the words around the places (rt/pt_i18n.h); only %d %u %s %%.1f are taken
fmt = list(dict.fromkeys(tsv('fmt_*.tsv')))
import re
for en, zh in fmt:
    places = lambda t: re.findall(r'%(?:\.1f)?[dus]', t)
    kept = iter(places(en))                       # the Chinese may drop a place (the plural's s), never add or reorder one
    assert all(p in kept for p in places(zh)), (en, zh)
def esc(s): return s.replace('\\', '\\\\').replace('"', '\\"')
with open(os.path.join(rt, 'pt_i18n_dict.h'), 'w', encoding='utf-8') as o:
    o.write('/* pt_i18n_dict.h - pocket-tank in Chinese: the English the simulator draws, and what the glass shows for it.\n'
            ' * Made by rt/i18n/gen.py from the zh_*.tsv files there; sorted by the C library\'s strcmp, for a binary search. */\n')
    o.write('#define PT_I18N_N %d\n' % len(d))
    o.write('static const struct { const char *en, *zh; } pt_i18n_dict[PT_I18N_N] = {\n')
    for en in sorted(d, key=lambda s: s.encode('utf-8')):
        o.write('    { "%s", "%s" },\n' % (esc(en), esc(d[en])))
    o.write('};\n')
    o.write('#define PT_I18N_FMT %d\n' % len(fmt))
    o.write('static const struct { const char *en, *zh; } pt_i18n_fmt[PT_I18N_FMT] = {\n')
    for en, zh in fmt: o.write('    { "%s", "%s" },\n' % (esc(en), esc(zh)))
    o.write('};\n')
subprocess.check_call([sys.executable, os.path.join(here, 'genfont.py'), os.path.join(rt, 'pt_i18n_dict.h'), os.path.join(rt, 'pt_i18n_font.h')])
print(len(d), 'entries')
