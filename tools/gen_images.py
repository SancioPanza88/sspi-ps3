#!/usr/bin/env python3
"""Genera source/image_data.c con il logo SSPI (cartuccia) in formato ARGB 32 bit."""
import os, sys
from PIL import Image

SRC = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), 'logo.png')
OUT = os.path.join(os.path.dirname(__file__), '..', 'source', 'image_data.c')

def emit(name, im, out):
    im = im.convert('RGBA')
    w, h = im.size
    px = list(im.getdata())
    out.append('static const uint32_t %s_px[%d] = {' % (name, w * h))
    vals = ['0x%02X%02X%02X%02X' % (a, r, g, b) for (r, g, b, a) in px]
    for i in range(0, len(vals), 12):
        out.append(','.join(vals[i:i + 12]) + ',')
    out.append('};')
    out.append('const image_t g_%s = { %d, %d, %s_px };' % (name, w, h, name))

logo = Image.open(SRC).convert('RGBA')
logo = logo.crop(logo.getbbox())
out = ['/* File generato da tools/gen_images.py - non modificare a mano. */', '#include "gfx.h"', '']
for name, size in (('logo_small', 40), ('logo_big', 150)):
    im = logo.copy()
    im.thumbnail((size, size), Image.LANCZOS)
    canvas = Image.new('RGBA', (size, size), (0, 0, 0, 0))
    canvas.paste(im, ((size - im.size[0]) // 2, (size - im.size[1]) // 2), im)
    emit(name, canvas, out)
with open(OUT, 'w') as f:
    f.write('\n'.join(out) + '\n')
print('ok')
