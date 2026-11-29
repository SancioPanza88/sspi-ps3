#ifndef SSPI_FONT_H
#define SSPI_FONT_H

typedef struct {
    unsigned short cp;
    signed char w, h, xoff, yoff, adv;
    unsigned int off;
} font_glyph_t;

typedef struct {
    int size, ascent, descent, count;
    const font_glyph_t *glyphs;
    const unsigned char *bits;
} font_t;

enum { FONT_SMALL, FONT_BODY, FONT_MEDIUM, FONT_LARGE, FONT_HUGE, FONT_COUNT };

extern const font_t g_fonts[FONT_COUNT];

#endif
