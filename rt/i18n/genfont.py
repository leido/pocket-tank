#!/usr/bin/env python3
"""Writes pt_i18n_font.h: 12 x 12 px glyphs (WenQuanYi Zen Hei Sharp, its embedded 12 px strike, through FreeType) for
the hanzi the dictionary uses.   genfont.py <dictionary.c> <out.h>   |   genfont.py --preview <chars> <out.png>"""
import sys
from PIL import ImageFont, Image, ImageDraw

FONT = '/usr/share/fonts/wenquanyi/wqy-zenhei/wqy-zenhei.ttc'
def glyphs(chars):
    f = ImageFont.truetype(FONT, 12, index=2)
    out = {}
    for ch in chars:
        cp = ord(ch)
        if cp < 0x80 or cp in out: continue
        im = Image.new('1', (14, 14), 0)
        ImageDraw.Draw(im).text((1, 0), ch, font=f, fill=1)
        rows = [0] * 12
        px = im.load()
        for y in range(12):
            for x in range(12):
                if px[x + 1, y + 1]: rows[y] |= 0x800 >> x
        out[cp] = rows
    return out

if __name__ == '__main__':
    if sys.argv[1] == '--preview':
        chars, png, S = sys.argv[2], sys.argv[3], 8
        g = glyphs(chars); W = 14 * len(chars) + 2
        im = Image.new('RGB', (W * S, 16 * S), (48, 96, 112)); d = ImageDraw.Draw(im)
        for i, ch in enumerate(chars):
            for y in range(12):
                for x in range(12):
                    if g[ord(ch)][y] >> (11 - x) & 1: d.rectangle([(i * 14 + 1 + x) * S, (2 + y) * S, (i * 14 + 1 + x) * S + S - 1, (2 + y) * S + S - 1], fill=(255, 255, 255))
        im.save(png)
    else:
        import re
        text = open(sys.argv[1], encoding='utf-8').read()
        chars = set(''.join(re.findall(r'"([^"\\]*(?:\\.[^"\\]*)*)"', text))) - set(' \t\n"\\')
        g = glyphs(chars)
        with open(sys.argv[2], 'w', encoding='utf-8') as o:
            o.write("/* pt_i18n_font.h - the dictionary's hanzi as 12 x 12 px, a row a 12-bit word, bit 11 the leftmost (WenQuanYi\n"
                    " * Zen Hei Sharp's 12 px strike, through FreeType: made by rt/i18n/genfont.py from the dictionary). */\n")
            o.write('#define PT_I18N_GLYPHS %d\n' % len(g))
            o.write('static const struct { uint16_t cp; uint16_t rows[12]; } pt_i18n_font[PT_I18N_GLYPHS] = {\n')
            for cp in sorted(g): o.write('    { 0x%04x, { %s } },\n' % (cp, ', '.join('0x%03x' % r for r in g[cp])))
            o.write('};\n')
        print(len(g), 'glyphs ->', sys.argv[2])
