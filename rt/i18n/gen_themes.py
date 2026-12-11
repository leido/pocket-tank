#!/usr/bin/env python3
"""Writes zh_8_waters.tsv beside this script: the two word lists a visitor's home waters are named from
(common/passport.c, passport_home_waters: "CALM MEADOW"), each word on its own. Run after a list changes upstream."""
import re, os, subprocess
here = os.path.dirname(os.path.abspath(__file__))
src = open(os.path.join(here, '..', '..', 'build', 'host-src', 'common', 'passport.c'), encoding='utf-8').read()
m = re.search(r'static const char \*const A\[64\] = \{(.*?)\};.*?static const char \*const P\[64\] = \{(.*?)\};', src, re.S)
words = re.findall(r'"([A-Z]+)"', m.group(1) + m.group(2)) + ['FAR WATERS']
have = set()
for f in os.listdir(here):
    if re.match(r'zh_.*\.tsv$', f) and f != 'zh_8_waters.tsv':
        for line in open(os.path.join(here, f), encoding='utf-8'):
            if '\t' in line: have.add(line.split('\t')[0])
missing = [w for w in words if w not in have]
print('missing:', ' '.join(missing))
