#include "gfx.h"
#include "util.h"

#include <string.h>
#include <math.h>

static fb_t *T;
static int cx0, cy0, cx1, cy1; /* clip [x0,x1) */

void gfx_begin(fb_t *fb)
{
    T = fb;
    gfx_noclip();
}

fb_t *gfx_target(void) { return T; }

void gfx_clip(int x, int y, int w, int h)
{
    cx0 = MAX(0, x); cy0 = MAX(0, y);
    cx1 = MIN(T->w, x + w); cy1 = MIN(T->h, y + h);
}

void gfx_noclip(void)
{
    cx0 = 0; cy0 = 0; cx1 = T->w; cy1 = T->h;
}

static inline uint32_t blend(uint32_t dst, uint32_t src, int a)
{
    if (a >= 255) return src;
    if (a <= 0) return dst;
    uint32_t rb = ((src & 0xFF00FF) * a + (dst & 0xFF00FF) * (255 - a)) >> 8;
    uint32_t g = ((src & 0x00FF00) * a + (dst & 0x00FF00) * (255 - a)) >> 8;
    return (rb & 0xFF00FF) | (g & 0x00FF00);
}

static inline void plot(int x, int y, uint32_t c, int a)
{
    if (x < cx0 || y < cy0 || x >= cx1 || y >= cy1 || a <= 0) return;
    uint32_t *p = &T->px[y * T->w + x];
    *p = blend(*p, c, a);
}

void gfx_clear(uint32_t c)
{
    int n = T->w * T->h;
    for (int i = 0; i < n; i++) T->px[i] = c;
}

void gfx_rect_a(int x, int y, int w, int h, uint32_t c, int a)
{
    int x0 = MAX(x, cx0), y0 = MAX(y, cy0), x1 = MIN(x + w, cx1), y1 = MIN(y + h, cy1);
    if (x0 >= x1 || y0 >= y1 || a <= 0) return;
    for (int yy = y0; yy < y1; yy++) {
        uint32_t *p = &T->px[yy * T->w + x0];
        if (a >= 255) for (int xx = x0; xx < x1; xx++) *p++ = c;
        else for (int xx = x0; xx < x1; xx++, p++) *p = blend(*p, c, a);
    }
}

void gfx_rect(int x, int y, int w, int h, uint32_t c) { gfx_rect_a(x, y, w, h, c, 255); }

void gfx_vgrad(int x, int y, int w, int h, uint32_t top, uint32_t bot)
{
    if (h <= 0) return;
    for (int i = 0; i < h; i++) {
        int t = h > 1 ? i * 255 / (h - 1) : 0;
        gfx_rect(x, y + i, w, 1, blend(top, bot, t));
    }
}

/* copertura AA di un angolo arrotondato */
static inline int corner_cov(float dx, float dy, float r)
{
    float d = sqrtf(dx * dx + dy * dy);
    float cov = r - d + 0.5f;
    if (cov <= 0) return 0;
    if (cov >= 1) return 255;
    return (int)(cov * 255);
}

void gfx_rrect(int x, int y, int w, int h, int r, uint32_t c, int a)
{
    if (w <= 0 || h <= 0) return;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    if (r <= 0) { gfx_rect_a(x, y, w, h, c, a); return; }
    gfx_rect_a(x, y + r, w, h - 2 * r, c, a);
    for (int i = 0; i < r; i++) {
        float dy = r - i - 0.5f;
        /* riga superiore e inferiore */
        for (int j = 0; j < r; j++) {
            float dx = r - j - 0.5f;
            int cov = corner_cov(dx, dy, (float)r);
            if (!cov) continue;
            int aa = cov * a / 255;
            plot(x + j, y + i, c, aa);
            plot(x + w - 1 - j, y + i, c, aa);
            plot(x + j, y + h - 1 - i, c, aa);
            plot(x + w - 1 - j, y + h - 1 - i, c, aa);
        }
        gfx_rect_a(x + r, y + i, w - 2 * r, 1, c, a);
        gfx_rect_a(x + r, y + h - 1 - i, w - 2 * r, 1, c, a);
    }
}

void gfx_rrect_outline(int x, int y, int w, int h, int r, int t, uint32_t c, int a)
{
    if (w <= 0 || h <= 0) return;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    /* lati dritti */
    gfx_rect_a(x + r, y, w - 2 * r, t, c, a);
    gfx_rect_a(x + r, y + h - t, w - 2 * r, t, c, a);
    gfx_rect_a(x, y + r, t, h - 2 * r, c, a);
    gfx_rect_a(x + w - t, y + r, t, h - 2 * r, c, a);
    if (r <= 0) return;
    float ro = (float)r, ri = (float)(r - t);
    for (int i = 0; i < r; i++) {
        for (int j = 0; j < r; j++) {
            float dx = r - j - 0.5f, dy = r - i - 0.5f;
            int co = corner_cov(dx, dy, ro);
            int ci = ri > 0 ? corner_cov(dx, dy, ri) : 0;
            int cov = co - ci;
            if (cov <= 0) continue;
            int aa = cov * a / 255;
            plot(x + j, y + i, c, aa);
            plot(x + w - 1 - j, y + i, c, aa);
            plot(x + j, y + h - 1 - i, c, aa);
            plot(x + w - 1 - j, y + h - 1 - i, c, aa);
        }
    }
}

void gfx_circle(float cx, float cy, float r, uint32_t c, int a)
{
    int x0 = (int)floorf(cx - r - 1), x1 = (int)ceilf(cx + r + 1);
    int y0 = (int)floorf(cy - r - 1), y1 = (int)ceilf(cy + r + 1);
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) {
            float dx = x + 0.5f - cx, dy = y + 0.5f - cy;
            int cov = corner_cov(dx, dy, r);
            if (cov) plot(x, y, c, cov * a / 255);
        }
}

void gfx_ring(float cx, float cy, float r, float t, uint32_t c, int a)
{
    int x0 = (int)floorf(cx - r - 1), x1 = (int)ceilf(cx + r + 1);
    int y0 = (int)floorf(cy - r - 1), y1 = (int)ceilf(cy + r + 1);
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) {
            float dx = x + 0.5f - cx, dy = y + 0.5f - cy;
            int cov = corner_cov(dx, dy, r) - corner_cov(dx, dy, r - t);
            if (cov > 0) plot(x, y, c, cov * a / 255);
        }
}

void gfx_line(float x0, float y0, float x1, float y1, float th, uint32_t c, int a)
{
    float minx = fminf(x0, x1) - th, maxx = fmaxf(x0, x1) + th;
    float miny = fminf(y0, y1) - th, maxy = fmaxf(y0, y1) + th;
    float vx = x1 - x0, vy = y1 - y0;
    float len2 = vx * vx + vy * vy;
    float hw = th * 0.5f;
    for (int y = (int)floorf(miny); y <= (int)ceilf(maxy); y++)
        for (int x = (int)floorf(minx); x <= (int)ceilf(maxx); x++) {
            float px = x + 0.5f - x0, py = y + 0.5f - y0;
            float t = len2 > 0 ? (px * vx + py * vy) / len2 : 0;
            if (t < 0) t = 0; else if (t > 1) t = 1;
            float dx = px - t * vx, dy = py - t * vy;
            float d = sqrtf(dx * dx + dy * dy);
            float cov = hw - d + 0.5f;
            if (cov <= 0) continue;
            if (cov > 1) cov = 1;
            plot(x, y, c, (int)(cov * a));
        }
}

void gfx_image(const image_t *img, int x, int y, int alpha)
{
    for (int j = 0; j < img->h; j++) {
        int yy = y + j;
        if (yy < cy0 || yy >= cy1) continue;
        for (int i = 0; i < img->w; i++) {
            int xx = x + i;
            if (xx < cx0 || xx >= cx1) continue;
            uint32_t s = img->argb[j * img->w + i];
            int a = (int)(s >> 24) * alpha / 255;
            if (a) plot(xx, yy, s & 0xFFFFFF, a);
        }
    }
}

static inline uint32_t img_px(const image_t *img, int sx, int sy)
{
    sx = CLAMP(sx, 0, img->w - 1);
    sy = CLAMP(sy, 0, img->h - 1);
    return img->argb[(size_t)sy * img->w + sx];
}

/* Ridimensiona l'immagine con un vero filtro: quando si riduce si fa la media
 * pesata dei pixel sorgente coperti (le copertine sono 260x300 mostrate più
 * piccole: con il pixel più vicino diventavano piene di scalini e sfocate),
 * quando si ingrandisce si interpola in modo bilineare. */
void gfx_image_scale(const image_t *img, int x, int y, int w, int h, int alpha)
{
    if (!img || !img->argb || img->w <= 0 || img->h <= 0 || w <= 0 || h <= 0 || alpha <= 0) return;
    if (w == img->w && h == img->h) { gfx_image(img, x, y, alpha); return; }
    float sxr = (float)img->w / (float)w, syr = (float)img->h / (float)h;
    int shrink = sxr > 1.0f || syr > 1.0f;
    for (int j = 0; j < h; j++) {
        int yy = y + j;
        if (yy < cy0 || yy >= cy1) continue;
        uint32_t *row = &T->px[yy * T->w];
        float fy0 = (float)j * syr, fy1 = fy0 + syr;
        for (int i = 0; i < w; i++) {
            int xx = x + i;
            if (xx < cx0 || xx >= cx1) continue;
            float fx0 = (float)i * sxr, fx1 = fx0 + sxr;
            int r8, g8, b8;
            if (shrink) {
                int ix0 = (int)fx0, ix1 = (int)ceilf(fx1);
                int iy0 = (int)fy0, iy1 = (int)ceilf(fy1);
                float ar = 0, ag = 0, ab = 0, ws = 0;
                for (int sy = iy0; sy < iy1; sy++) {
                    float wy = MIN((float)sy + 1.0f, fy1) - MAX((float)sy, fy0);
                    if (wy <= 0) continue;
                    for (int sx = ix0; sx < ix1; sx++) {
                        float wx = MIN((float)sx + 1.0f, fx1) - MAX((float)sx, fx0);
                        if (wx <= 0) continue;
                        float wgt = wx * wy;
                        uint32_t s = img_px(img, sx, sy);
                        ar += (float)((s >> 16) & 0xFF) * wgt;
                        ag += (float)((s >> 8) & 0xFF) * wgt;
                        ab += (float)(s & 0xFF) * wgt;
                        ws += wgt;
                    }
                }
                if (ws <= 0) continue;
                r8 = (int)(ar / ws + 0.5f);
                g8 = (int)(ag / ws + 0.5f);
                b8 = (int)(ab / ws + 0.5f);
            } else {
                float sx = (fx0 + fx1) * 0.5f - 0.5f, sy = (fy0 + fy1) * 0.5f - 0.5f;
                int x0 = (int)floorf(sx), y0 = (int)floorf(sy);
                float fx = sx - (float)x0, fy = sy - (float)y0;
                uint32_t p00 = img_px(img, x0, y0), p10 = img_px(img, x0 + 1, y0);
                uint32_t p01 = img_px(img, x0, y0 + 1), p11 = img_px(img, x0 + 1, y0 + 1);
                float w00 = (1.0f - fx) * (1.0f - fy), w10 = fx * (1.0f - fy);
                float w01 = (1.0f - fx) * fy, w11 = fx * fy;
                r8 = (int)(((p00 >> 16) & 0xFF) * w00 + ((p10 >> 16) & 0xFF) * w10 +
                           ((p01 >> 16) & 0xFF) * w01 + ((p11 >> 16) & 0xFF) * w11 + 0.5f);
                g8 = (int)(((p00 >> 8) & 0xFF) * w00 + ((p10 >> 8) & 0xFF) * w10 +
                           ((p01 >> 8) & 0xFF) * w01 + ((p11 >> 8) & 0xFF) * w11 + 0.5f);
                b8 = (int)((p00 & 0xFF) * w00 + (p10 & 0xFF) * w10 +
                           (p01 & 0xFF) * w01 + (p11 & 0xFF) * w11 + 0.5f);
            }
            uint32_t s = 0xFF000000u | ((uint32_t)r8 << 16) | ((uint32_t)g8 << 8) | (uint32_t)b8;
            row[xx] = blend(row[xx], s, alpha);
        }
    }
}

/* ---------- testo ---------- */

static const font_glyph_t *find_glyph(const font_t *f, int cp)
{
    int lo = 0, hi = f->count - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        int v = f->glyphs[mid].cp;
        if (v == cp) return &f->glyphs[mid];
        if (v < cp) lo = mid + 1; else hi = mid - 1;
    }
    return NULL;
}

static const font_glyph_t *glyph_or_fallback(const font_t *f, int cp)
{
    const font_glyph_t *g = find_glyph(f, cp);
    if (!g && cp >= 0x2000) g = find_glyph(f, '?');
    if (!g && cp >= 0x80) g = find_glyph(f, '?');
    return g;
}

int gfx_text_h(int font) { return g_fonts[font].ascent + g_fonts[font].descent; }

int gfx_text_w(int font, const char *s)
{
    const font_t *f = &g_fonts[font];
    int w = 0, cp;
    while ((cp = utf8_next(&s)) != 0) {
        const font_glyph_t *g = glyph_or_fallback(f, cp);
        if (g) w += g->adv;
    }
    return w;
}

static int draw_glyph(const font_t *f, const font_glyph_t *g, int x, int y, uint32_t c, int alpha)
{
    const unsigned char *bits = f->bits + g->off;
    int gx = x + g->xoff, gy = y + g->yoff;
    if (gx >= cx1 || gy >= cy1 || gx + g->w <= cx0 || gy + g->h <= cy0) return g->adv;
    for (int j = 0; j < g->h; j++) {
        int yy = gy + j;
        if (yy < cy0 || yy >= cy1) continue;
        uint32_t *row = &T->px[yy * T->w];
        for (int i = 0; i < g->w; i++) {
            int xx = gx + i;
            int a = bits[j * g->w + i];
            if (!a || xx < cx0 || xx >= cx1) continue;
            a = a * alpha / 255;
            row[xx] = blend(row[xx], c, a);
        }
    }
    return g->adv;
}

int gfx_text(int font, int x, int y, const char *s, uint32_t c, int alpha)
{
    const font_t *f = &g_fonts[font];
    int start = x, cp;
    if (!s) return 0;
    while ((cp = utf8_next(&s)) != 0) {
        const font_glyph_t *g = glyph_or_fallback(f, cp);
        if (g) x += draw_glyph(f, g, x, y, c, alpha);
    }
    return x - start;
}

int gfx_text_fit(int font, int x, int y, const char *s, int max_w, uint32_t c, int alpha)
{
    if (!s) return 0;
    if (gfx_text_w(font, s) <= max_w) return gfx_text(font, x, y, s, c, alpha);
    const font_t *f = &g_fonts[font];
    const font_glyph_t *ell = find_glyph(f, 0x2026);
    int ell_w = ell ? ell->adv : 0;
    int start = x, cp;
    while ((cp = utf8_next(&s)) != 0) {
        const font_glyph_t *g = glyph_or_fallback(f, cp);
        if (!g) continue;
        if (x - start + g->adv + ell_w > max_w) break;
        x += draw_glyph(f, g, x, y, c, alpha);
    }
    if (ell) x += draw_glyph(f, ell, x, y, c, alpha);
    return x - start;
}

void gfx_text_center(int font, int cx, int y, const char *s, uint32_t c, int alpha)
{
    gfx_text(font, cx - gfx_text_w(font, s) / 2, y, s, c, alpha);
}

void gfx_text_right(int font, int rx, int y, const char *s, uint32_t c, int alpha)
{
    gfx_text(font, rx - gfx_text_w(font, s), y, s, c, alpha);
}

int gfx_text_wrap(int font, int x, int y, const char *s, int max_w, int max_lines, uint32_t c, int alpha)
{
    char line[512];
    int lh = gfx_text_h(font) + 4, lines = 0;
    const char *p = s;
    while (*p && lines < max_lines) {
        /* prendi parole finché entrano */
        size_t best = 0, n = 0;
        while (p[n] && p[n] != '\n') {
            size_t m = n;
            while (p[m] == ' ') m++;
            while (p[m] && p[m] != ' ' && p[m] != '\n') m++;
            if (m >= sizeof(line)) break;
            memcpy(line, p, m); line[m] = 0;
            if (gfx_text_w(font, line) > max_w && best) break;
            best = m; n = m;
            if (gfx_text_w(font, line) > max_w) break;
        }
        if (!best) best = n ? n : strlen(p);
        if (best >= sizeof(line)) best = sizeof(line) - 1;
        memcpy(line, p, best); line[best] = 0;
        lines++;
        if (lines == max_lines && p[best] && p[best] != '\n') {
            gfx_text_fit(font, x, y, p, max_w, c, alpha);
        } else {
            gfx_text_fit(font, x, y, line, max_w, c, alpha);
        }
        y += lh;
        p += best;
        while (*p == ' ') p++;
        if (*p == '\n') p++;
    }
    return lines * lh;
}
