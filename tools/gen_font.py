#!/usr/bin/env python3
"""Genera source/font_data.c: atlante bitmap (alpha 8 bit) del font Inter a varie dimensioni.

Il PS3 disegna l'interfaccia via software, quindi i glifi vengono pre-renderizzati qui
e incorporati nell'eseguibile: niente FreeType a runtime, niente file esterni.
Uso: python3 tools/gen_font.py [cartella_font_inter]
"""
import sys, os
from PIL import Image, ImageDraw, ImageFont

FONT_DIR = sys.argv[1] if len(sys.argv) > 1 else '/usr/share/fonts/opentype/inter'
OUT = os.path.join(os.path.dirname(__file__), '..', 'source', 'font_data.c')

# (nome, file, pixel size)
FONTS = [
    ('FONT_SMALL', 'Inter-Regular.otf', 15),
    ('FONT_BODY', 'Inter-Regular.otf', 18),
    ('FONT_MEDIUM', 'Inter-Medium.otf', 22),
    ('FONT_LARGE', 'Inter-Medium.otf', 30),
    ('FONT_HUGE', 'Inter-SemiBold.otf', 44),
]

CODEPOINTS = list(range(32, 127)) + list(range(160, 256)) + list(range(0x0400, 0x0500)) + [
    0x2013, 0x2014, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2026, 0x20AC, 0x2122,
    0x2190, 0x2191, 0x2192, 0x2193, 0x2713, 0x00D7, 0x221E, 0x2026, 0x2039, 0x203A, 0x25B6, 0x25CF,
    0x2116,
]
CODEPOINTS = sorted(set(CODEPOINTS))


def render_font(path, size):
    font = ImageFont.truetype(path, size)
    ascent, descent = font.getmetrics()
    glyphs = []
    for cp in CODEPOINTS:
        ch = chr(cp)
        # salta i glifi mancanti (renderizzati come .notdef)
        try:
            mask = font.getmask(ch)
        except Exception:
            continue
        bbox = font.getbbox(ch)
        adv = font.getlength(ch)
        if cp != 32 and (bbox[2] - bbox[0] == 0 or bbox[3] - bbox[1] == 0):
            if cp not in (0xA0,):
                continue
        x0, y0, x1, y1 = bbox
        w, h = max(0, x1 - x0), max(0, y1 - y0)
        data = b''
        if w > 0 and h > 0:
            im = Image.new('L', (w, h), 0)
            ImageDraw.Draw(im).text((-x0, -y0), ch, font=font, fill=255)
            data = im.tobytes()
        glyphs.append((cp, w, h, x0, y0, int(round(adv)), data))
    return ascent, descent, glyphs


def main():
    out = ['/* File generato da tools/gen_font.py - non modificare a mano.',
           ' * Font: Inter (SIL Open Font License 1.1) di Rasmus Andersson. */',
           '#include "font.h"', '']
    table = []
    for name, file, size in FONTS:
        ascent, descent, glyphs = render_font(os.path.join(FONT_DIR, file), size)
        blob = bytearray()
        rows = []
        for cp, w, h, x0, y0, adv, data in glyphs:
            rows.append('{0x%04X,%d,%d,%d,%d,%d,%d}' % (cp, w, h, x0, y0, adv, len(blob)))
            blob += data
        ident = name.lower()
        out.append('static const unsigned char %s_bits[%d] = {' % (ident, max(1, len(blob))))
        for i in range(0, len(blob), 32):
            out.append(','.join(str(b) for b in blob[i:i + 32]) + ',')
        if not blob:
            out.append('0')
        out.append('};')
        out.append('static const font_glyph_t %s_glyphs[%d] = {' % (ident, len(rows)))
        for i in range(0, len(rows), 6):
            out.append(','.join(rows[i:i + 6]) + ',')
        out.append('};')
        table.append('{%d,%d,%d,%d,%s_glyphs,%s_bits}' % (size, ascent, descent, len(rows), ident, ident))
        print('%s: %d glifi, %d byte' % (name, len(rows), len(blob)))
    out.append('')
    out.append('const font_t g_fonts[FONT_COUNT] = {')
    out.append(',\n'.join(table))
    out.append('};')
    with open(OUT, 'w') as f:
        f.write('\n'.join(out) + '\n')


if __name__ == '__main__':
    main()
