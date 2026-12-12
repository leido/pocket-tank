/* pt_i18n.h - the simulator's text in Chinese (the Surface RT's tank).
 *
 * Every line the renderer draws goes through two of its own functions, text_w and draw_text (common/render.c): the
 * line is looked up in the dictionary here first, and what comes back is drawn - hanzi from a 12 x 12 px bitmap
 * font as squares of the line's own height, a 2 px cell (8 px at 1x) each; anything else from the 5 x 7 font, as
 * before. A line that is not in the dictionary is drawn as it was. PT_LANG=en draws the English. */
#ifndef PT_I18N_H
#define PT_I18N_H

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "pt_i18n_dict.h"
#include "pt_i18n_font.h"

#ifdef PT_ZH_NAME
extern const char *setup_zh_name(const char *nm);   /* rt/patches/0003: a fish's name as UTF-8 */
#endif

static bool pt_i18n_on(void) { static int on = -1; if (on < 0) { const char *l = getenv("PT_LANG"); on = !(l && !strcmp(l, "en")); } return on; }

/* the same, whole lines only (a name put into a line is looked up here, not matched again as a format) */
static const char *pt_i18n_line(const char *s) {
    if (!s || !*s || !pt_i18n_on()) return s;
#ifdef PT_ZH_NAME
    if ((unsigned char)s[0] >= 0x80 && (unsigned char)s[0] < 0xC0) return setup_zh_name(s);   /* a fish's Chinese name, a byte a character */
#endif
    int lo = 0, hi = PT_I18N_N;
    while (lo < hi) { int m = (lo + hi) / 2, c = strcmp(s, pt_i18n_dict[m].en); if (!c) return pt_i18n_dict[m].zh; if (c < 0) hi = m; else lo = m + 1; }
    return s;
}
static const char *pt_i18n_tr(const char *s);
/* a line made at run time - a number or a name in it - against the formats: the words around the places must sit in
 * the line in order; a number's place takes digits only, a name's takes what is there up to the next words (or the
 * end). Of the formats that fit, the one with the most words of its own wins. The Chinese is built with what was
 * taken, its places in the same order (a plural's s may be left out); a name is translated on its own; a space
 * between two hanzi goes. */
static char pt_i18n_buf[3][160];
static unsigned pt_i18n_bi;
static const char *pt_i18n_fmt_tr(const char *s) {
    static const char *args[8]; static char taken[8][48];
    const char *best_zh = NULL; static char best_taken[8][48]; int best_n = 0, best_score = 0;
    for (int e = 0; e < PT_I18N_FMT; e++) {
        const char *en = pt_i18n_fmt[e].en, *p = s, *q = en;
        int n = 0; bool ok = true; int score = 0;
        while (*q) {
            if (*q != '%') {                               /* words: right here */
                size_t l = strcspn(q, "%"); score += (int)l;
                if (strncmp(p, q, l)) { ok = false; break; }
                p += l; q += l; continue;
            }
            q++;                                           /* a place, then the words that end it */
            bool num = *q == 'd' || *q == 'u' || *q == '.';
            while (*q && !strchr("dus", *q)) q++;          /* past the place's own letters */
            if (*q) q++;
            size_t l = strcspn(q, "%");                    /* 0: the place runs to the line's end */
            score += (int)l;
            const char *a = p;                             /* the shortest take that leaves those words */
            while (*p && !(l && !strncmp(p, q, l)) && (!num || (*p >= '0' && *p <= '9'))) p++;
            if (p == a || (l ? strncmp(p, q, l) : *p)) { ok = false; break; }
            if (num) for (const char *d = a; d < p; d++) if (!(*d >= '0' && *d <= '9')) { ok = false; break; }
            if (!ok || n == 8 || (size_t)(p - a) >= sizeof taken[0]) { ok = false; break; }
            memcpy(taken[n], a, (size_t)(p - a)); taken[n][p - a] = 0; args[n] = taken[n]; n++;
        }
        if (!ok || *p || !score) continue;
        if (best_zh && score <= best_score) continue;
        best_zh = pt_i18n_fmt[e].zh; best_n = n; best_score = score;
        for (int i = 0; i < n; i++) memcpy(best_taken[i], args[i], sizeof best_taken[i]);
    }
    if (!best_zh) return s;
    char *out = pt_i18n_buf[pt_i18n_bi++ % 3]; size_t o = 0; int k = 0;
    for (const char *z = best_zh; *z && o + 1 < sizeof pt_i18n_buf[0]; ) {
        if (*z != '%') {
            if (*z == ' ' && o && (unsigned char)out[o - 1] >= 0x80 && (unsigned char)z[1] >= 0x80) { z++; continue; }   /* two hanzi: no space between */
            out[o++] = *z++; continue; }
        z++;
        if (*z == '%') { out[o++] = *z++; continue; }
        while (*z && *z != 'd' && *z != 'u' && *z != 's') z++;
        const char *a = k < best_n ? best_taken[k++] : "";
        if (*z == 's') a = pt_i18n_tr(a);                  /* a name: its Chinese when it has one */
        z++;
        if (*a && (unsigned char)*a >= 0x80 && o >= 2 && out[o - 1] == ' ' && (unsigned char)out[o - 2] >= 0x80) o--;   /* a hanzi after a hanzi: the space between goes */
        while (*a && o + 1 < sizeof pt_i18n_buf[0]) out[o++] = *a++;
    }
    out[o] = 0; return out;
}
/* the line as the glass shows it: its Chinese, or itself */
static const char *pt_i18n_tr(const char *s) {
    if (!s || !*s || !pt_i18n_on()) return s;
    const char *t = pt_i18n_line(s);
    return t != s ? t : pt_i18n_fmt_tr(s);
}
/* one UTF-8 character: its code point, and how many bytes it is (a malformed byte: one) */
static int pt_i18n_next(const char *s, unsigned *cp) {
    const unsigned char *u = (const unsigned char *)s; unsigned v = u[0]; int n;
    if (v < 0x80) { *cp = v; return 1; }
    if ((v & 0xe0) == 0xc0) { v &= 0x1f; n = 2; } else if ((v & 0xf0) == 0xe0) { v &= 0x0f; n = 3; } else { *cp = 0xfffd; return 1; }
    for (int i = 1; i < n; i++) { if ((u[i] & 0xc0) != 0x80) { *cp = 0xfffd; return 1; } v = v << 6 | (u[i] & 0x3f); }
    *cp = v; return n;
}
/* a hanzi's 12 rows, bit 11 its leftmost px (NULL: the font has no such one) */
static const uint16_t *pt_i18n_han(unsigned cp) {
    int lo = 0, hi = PT_I18N_GLYPHS;
    while (lo < hi) { int m = (lo + hi) / 2; if (pt_i18n_font[m].cp == cp) return pt_i18n_font[m].rows; if (pt_i18n_font[m].cp < cp) lo = m + 1; else hi = m; }
    return NULL;
}
/* the line's width in px: a hanzi's 8, any other glyph's 6, a scale each; nothing between the last and the edge */
static int pt_i18n_w(const char *s, int scale) {
    if (!s) return 0;
    s = pt_i18n_tr(s);
    int w = 0;
    while (*s) { unsigned cp; int n = pt_i18n_next(s, &cp); s += n; w += (n > 1 && pt_i18n_han(cp) ? 8 : 6) * scale; }
    return w ? w - scale : 0;
}
#endif
