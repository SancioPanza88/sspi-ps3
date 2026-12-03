/* Renderer software 2D: tutto viene disegnato in RAM e poi copiato nel framebuffer RSX. */
#ifndef SSPI_GFX_H
#define SSPI_GFX_H

#include <stdint.h>
#include "platform.h"
#include "font.h"

/* Tema "Charcoal" ispirato a SSPI PS4 */
#define COL_BG_TOP      0x1C1C1D
#define COL_BG_BOTTOM   0x0F0F10
#define COL_BAR         0x161617
#define COL_LINE        0x2C2C2E
#define COL_CARD        0x1F1F21
#define COL_CARD_SEL    0x2B2B2E
#define COL_BORDER_SEL  0xD9D9DE
#define COL_TEXT        0xF2F2F4
#define COL_TEXT2       0xA4A4AA
#define COL_TEXT3       0x6C6C72
#define COL_ACCENT      0x5B9DFF
#define COL_OK          0x4CC38A
#define COL_WARN        0xE8B04A
#define COL_ERR         0xE5534B
#define COL_TRACK       0x38383C
#define COL_BTN_CROSS   0x8FA9FF
#define COL_BTN_CIRCLE  0xFF6B6B
#define COL_BTN_SQUARE  0xF08BD8
#define COL_BTN_TRI     0x4FD6A4

typedef struct {
    int w, h;
    const uint32_t *argb; /* 0xAARRGGBB */
} image_t;

extern const image_t g_logo_small; /* 40x40 */
extern const image_t g_logo_big;   /* 150x150 */

void gfx_begin(fb_t *fb);
fb_t *gfx_target(void);
void gfx_clip(int x, int y, int w, int h);
void gfx_noclip(void);

void gfx_clear(uint32_t c);
void gfx_rect(int x, int y, int w, int h, uint32_t c);
void gfx_rect_a(int x, int y, int w, int h, uint32_t c, int alpha);
void gfx_vgrad(int x, int y, int w, int h, uint32_t top, uint32_t bottom);
void gfx_rrect(int x, int y, int w, int h, int r, uint32_t c, int alpha);
void gfx_rrect_outline(int x, int y, int w, int h, int r, int t, uint32_t c, int alpha);
void gfx_circle(float cx, float cy, float r, uint32_t c, int alpha);
void gfx_ring(float cx, float cy, float r, float t, uint32_t c, int alpha);
void gfx_line(float x0, float y0, float x1, float y1, float thick, uint32_t c, int alpha);
void gfx_image(const image_t *img, int x, int y, int alpha);
/* Immagine ridimensionata (nearest neighbour) nell'area w x h. */
void gfx_image_scale(const image_t *img, int x, int y, int w, int h, int alpha);

int gfx_text(int font, int x, int y, const char *s, uint32_t c, int alpha);
int gfx_text_w(int font, const char *s);
int gfx_text_h(int font);
/* Testo troncato con "…" se più largo di max_w */
int gfx_text_fit(int font, int x, int y, const char *s, int max_w, uint32_t c, int alpha);
void gfx_text_center(int font, int cx, int y, const char *s, uint32_t c, int alpha);
void gfx_text_right(int font, int rx, int y, const char *s, uint32_t c, int alpha);
/* Testo a capo automatico, restituisce l'altezza usata */
int gfx_text_wrap(int font, int x, int y, const char *s, int max_w, int max_lines, uint32_t c, int alpha);

#endif
