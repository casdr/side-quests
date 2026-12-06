#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef PS4
/* OpenOrbis' FreeType headers leave out the functions; this declares them
 * for the system's libSceFreeType. */
#include <proto-include.h>
#else
#include <ft2build.h>
#include FT_FREETYPE_H
#endif

#include "gfx.h"
#include "platform.h"

#define W SCREEN_W
#define H SCREEN_H
#define BANDS 6

uint32_t gfx_fb[W * H];

/* ---- recorded commands ----------------------------------------------------- */

typedef struct glyph glyph_t;

enum { C_CLEAR, C_RECT, C_RRECT, C_DISC, C_LINE, C_RIBBON, C_GLYPH, C_IMAGE };

typedef struct {
	uint8_t type;
	int alpha, alpha2;
	uint32_t rgb, rgb2;
	float f[6];
	const void *p, *q;
	int y0, y1; /* rows touched, for skipping it in other bands */
} cmd_t;

#define MAX_CMDS 20000
static cmd_t cmds[MAX_CMDS];
static int ncmds;

static cmd_t *add(int type, int y0, int y1)
{
	if (ncmds >= MAX_CMDS || y1 <= 0 || y0 >= H || y1 <= y0)
		return NULL;
	cmd_t *c = &cmds[ncmds++];
	c->type = type;
	c->y0 = y0 < 0 ? 0 : y0;
	c->y1 = y1 > H ? H : y1;
	return c;
}

/* ---- pixels ---------------------------------------------------------------- */

static inline void blend(uint32_t *p, uint32_t rgb, int a)
{
	if (a <= 0)
		return;
	if (a >= 255) {
		*p = 0xff000000 | rgb;
		return;
	}
	uint32_t d = *p;
	uint32_t rb = (((rgb & 0xff00ff) * a + (d & 0xff00ff) * (256 - a)) >> 8) & 0xff00ff;
	uint32_t g = (((rgb & 0x00ff00) * a + (d & 0x00ff00) * (256 - a)) >> 8) & 0x00ff00;
	*p = 0xff000000 | rb | g;
}

/* x0..x1 of one row at a single alpha. */
static void span(uint32_t *row, int x0, int x1, uint32_t rgb, int a)
{
	if (x0 < 0) x0 = 0;
	if (x1 > W) x1 = W;
	if (a <= 0 || x0 >= x1)
		return;
	if (a >= 255) {
		uint32_t c = 0xff000000 | rgb;
		for (int x = x0; x < x1; x++)
			row[x] = c;
		return;
	}
	uint32_t srb = (rgb & 0xff00ff) * a, sg = (rgb & 0x00ff00) * a;
	int ia = 256 - a;
	for (int x = x0; x < x1; x++) {
		uint32_t d = row[x];
		row[x] = 0xff000000 | (((srb + (d & 0xff00ff) * ia) >> 8) & 0xff00ff) |
			 (((sg + (d & 0x00ff00) * ia) >> 8) & 0x00ff00);
	}
}

static inline float clampf(float v, float lo, float hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

static inline float cov1(float d)
{
	return clampf(d + 0.5f, 0, 1);
}

/* Coverage at distance d inside an edge: a fill (t <= 0) or a ring t wide. */
static inline float edge(float d, float t)
{
	return t > 0 ? cov1(d) - cov1(d - t) : cov1(d);
}

uint32_t gfx_mix(uint32_t a, uint32_t b, float t)
{
	t = clampf(t, 0, 1);
	uint32_t out = 0;
	for (int s = 0; s <= 16; s += 8) {
		float ca = (a >> s) & 0xff, cb = (b >> s) & 0xff;
		out |= (uint32_t)(ca + (cb - ca) * t + 0.5f) << s;
	}
	return out;
}

uint32_t gfx_scale(uint32_t rgb, float f)
{
	uint32_t out = 0;
	for (int s = 0; s <= 16; s += 8) {
		float c = ((rgb >> s) & 0xff) * f;
		out |= (uint32_t)clampf(c + 0.5f, 0, 255) << s;
	}
	return out;
}

/* ---- the primitives, drawn within rows by0..by1 ----------------------------- */

static void do_clear(const cmd_t *c, int by0, int by1)
{
	for (int y = by0; y < by1; y++)
		span(&gfx_fb[y * W], 0, W, gfx_mix(c->rgb, c->rgb2, (float)y / (H - 1)), 255);
}

static void do_rect(const cmd_t *c, int by0, int by1)
{
	int x = (int)c->f[0], w = (int)c->f[2];
	int y0 = c->y0 > by0 ? c->y0 : by0, y1 = c->y1 < by1 ? c->y1 : by1;
	for (int y = y0; y < y1; y++)
		span(&gfx_fb[y * W], x, x + w, c->rgb, c->alpha);
}

/* A rounded rectangle, or with t > 0 its outline. Only the corners are
 * worked out per pixel; the rest is spans. */
static void do_rrect(const cmd_t *c, int by0, int by1)
{
	float x = c->f[0], y = c->f[1], w = c->f[2], h = c->f[3], r = c->f[4], t = c->f[5];
	if (r > w / 2) r = w / 2;
	if (r > h / 2) r = h / 2;
	int a = c->alpha;
	int py0 = c->y0 > by0 ? c->y0 : by0, py1 = c->y1 < by1 ? c->y1 : by1;
	int px0 = (int)floorf(x), px1 = (int)ceilf(x + w);
	int cl = (int)ceilf(x + r), cr = (int)floorf(x + w - r); /* corner columns */

	for (int py = py0; py < py1; py++) {
		uint32_t *row = &gfx_fb[py * W];
		float fy = py + 0.5f;
		float dv = fminf(fy - y, y + h - fy); /* to the top or bottom edge */
		int corner = fy < y + r || fy > y + h - r;
		if (corner) {
			float ccy = fy < y + r ? y + r : y + h - r;
			float dy = fy - ccy;
			for (int px = px0; px < cl && px < px1; px++) {
				float dx = px + 0.5f - (x + r);
				float d = r - sqrtf(dx * dx + dy * dy);
				if ((unsigned)px < W)
					blend(&row[px], c->rgb, (int)(a * edge(d, t) + 0.5f));
			}
			for (int px = cr > cl ? cr : cl; px < px1; px++) {
				float dx = px + 0.5f - (x + w - r);
				float d = r - sqrtf(dx * dx + dy * dy);
				if ((unsigned)px < W)
					blend(&row[px], c->rgb, (int)(a * edge(d, t) + 0.5f));
			}
			span(row, cl, cr, c->rgb, (int)(a * edge(dv, t) + 0.5f));
			continue;
		}
		/* Straight sides: the edge pixels by coverage, the middle as a span. */
		float rowcov = cov1(dv);
		int edge_w = (int)(t > 0 ? t : 0) + 2;
		for (int px = px0; px < px0 + edge_w && px < px1; px++) {
			float d = fminf(px + 0.5f - x, x + w - px - 0.5f);
			if ((unsigned)px < W)
				blend(&row[px], c->rgb, (int)(a * fminf(edge(d, t), rowcov) + 0.5f));
		}
		for (int px = px1 - edge_w > px0 + edge_w ? px1 - edge_w : px0 + edge_w; px < px1; px++) {
			float d = fminf(px + 0.5f - x, x + w - px - 0.5f);
			if ((unsigned)px < W)
				blend(&row[px], c->rgb, (int)(a * fminf(edge(d, t), rowcov) + 0.5f));
		}
		/* The middle: all of it for a fill; for a ring only when this row
		 * is within t of the top or bottom. */
		int ma = t > 0 ? (int)(a * edge(dv, t) + 0.5f) : (int)(a * rowcov + 0.5f);
		span(row, px0 + edge_w, px1 - edge_w, c->rgb, ma);
	}
}

static void do_disc(const cmd_t *c, int by0, int by1)
{
	float cx = c->f[0], cy = c->f[1], r = c->f[2], t = c->f[3];
	int x0 = (int)floorf(cx - r - 1), x1 = (int)ceilf(cx + r + 1);
	int y0 = c->y0 > by0 ? c->y0 : by0, y1 = c->y1 < by1 ? c->y1 : by1;
	for (int y = y0; y < y1; y++) {
		uint32_t *row = &gfx_fb[y * W];
		float dy = y + 0.5f - cy;
		for (int x = x0; x < x1; x++) {
			float dx = x + 0.5f - cx;
			float d = r - sqrtf(dx * dx + dy * dy);
			if ((unsigned)x < W)
				blend(&row[x], c->rgb, (int)(c->alpha * edge(d, t) + 0.5f));
		}
	}
}

static void do_line(const cmd_t *c, int by0, int by1)
{
	float x0 = c->f[0], y0 = c->f[1], x1 = c->f[2], y1 = c->f[3], half = c->f[4] / 2;
	int bx0 = (int)floorf(fminf(x0, x1) - half - 1), bx1 = (int)ceilf(fmaxf(x0, x1) + half + 1);
	int ry0 = c->y0 > by0 ? c->y0 : by0, ry1 = c->y1 < by1 ? c->y1 : by1;
	float dx = x1 - x0, dy = y1 - y0, len2 = dx * dx + dy * dy;
	for (int y = ry0; y < ry1; y++)
		for (int x = bx0; x < bx1; x++) {
			float px = x + 0.5f - x0, py = y + 0.5f - y0;
			float u = len2 > 0 ? clampf((px * dx + py * dy) / len2, 0, 1) : 0;
			float ex = px - u * dx, ey = py - u * dy;
			float cov = cov1(half - sqrtf(ex * ex + ey * ey));
			if (cov > 0 && (unsigned)x < W)
				blend(&gfx_fb[y * W + x], c->rgb, (int)(c->alpha * cov + 0.5f));
		}
}

static void vspan(int x, float y0, float y1, int by0, int by1, uint32_t rgb, int alpha)
{
	if (y1 <= y0)
		return;
	int a = (int)floorf(y0), b = (int)ceilf(y1);
	if (a < by0) a = by0;
	if (b > by1) b = by1;
	for (int y = a; y < b; y++) {
		float cov = fminf(y + 1, y1) - fmaxf(y, y0);
		if (cov >= 1)
			blend(&gfx_fb[y * W + x], rgb, alpha);
		else if (cov > 0)
			blend(&gfx_fb[y * W + x], rgb, (int)(alpha * cov));
	}
}

static void do_ribbon(const cmd_t *c, int by0, int by1)
{
	const float *top = c->p, *bottom = c->q;
	float e = c->f[0];
	for (int x = 0; x < W; x++) {
		if (bottom[x] < by0 || top[x] - e > by1)
			continue;
		vspan(x, top[x], bottom[x], by0, by1, c->rgb, c->alpha);
		vspan(x, top[x] - e, top[x], by0, by1, c->rgb, c->alpha2);
	}
}

/* ---- text ------------------------------------------------------------------ */

struct glyph {
	uint32_t key_cp;
	int key_font, key_size;
	int used;
	int w, h, left, top, adv;
	uint8_t *bmp;
};

static void do_glyph(const cmd_t *c, int by0, int by1)
{
	const glyph_t *g = c->p;
	int x = (int)c->f[0], base = (int)c->f[1];
	for (int y = 0; y < g->h; y++) {
		int py = base - g->top + y;
		if (py < by0 || py >= by1)
			continue;
		const uint8_t *src = g->bmp + y * g->w;
		uint32_t *row = &gfx_fb[py * W];
		for (int xx = 0; xx < g->w; xx++) {
			int px = x + g->left + xx;
			if ((unsigned)px < W && src[xx])
				blend(&row[px], c->rgb, src[xx] * c->alpha / 255);
		}
	}
}

/* Bilinear, in 16.16 fixed point: pixel centres map onto pixel centres. */
static void do_image(const cmd_t *c, int by0, int by1)
{
	const gfx_image_t *img = c->p;
	float x = c->f[0], y = c->f[1], w = c->f[2], h = c->f[3];
	int x0 = (int)x, x1 = (int)(x + w), y0 = c->y0 > by0 ? c->y0 : by0;
	int y1 = c->y1 < by1 ? c->y1 : by1;
	if (x0 < 0) x0 = 0;
	if (x1 > W) x1 = W;
	if (x1 <= x0 || w < 1 || h < 1)
		return;
	int sx = (int)(img->w / w * 65536), sy = (int)(img->h / h * 65536);
	int maxx = (img->w - 1) << 16, maxy = (img->h - 1) << 16;
	for (int py = y0; py < y1; py++) {
		int fy = (int)((py + 0.5f - y) * sy) - 32768;
		if (fy < 0) fy = 0;
		if (fy > maxy) fy = maxy;
		int iy = fy >> 16, wy = (fy >> 8) & 255;
		const uint32_t *r0 = img->px + iy * img->w;
		const uint32_t *r1 = iy + 1 < img->h ? r0 + img->w : r0;
		uint32_t *row = &gfx_fb[py * W];
		int fx = (int)((x0 + 0.5f - x) * sx) - 32768;
		for (int px = x0; px < x1; px++, fx += sx) {
			int cx = fx < 0 ? 0 : fx > maxx ? maxx : fx;
			int ix = cx >> 16, wx = (cx >> 8) & 255;
			int ix1 = ix + 1 < img->w ? ix + 1 : ix;
			uint32_t a = r0[ix], b = r0[ix1], cc = r1[ix], d = r1[ix1];
			uint32_t out = 0;
			for (int sh = 0; sh < 24; sh += 8) {
				int top = ((a >> sh) & 255) * (256 - wx) + ((b >> sh) & 255) * wx;
				int bot = ((cc >> sh) & 255) * (256 - wx) + ((d >> sh) & 255) * wx;
				out |= (uint32_t)(((top * (256 - wy) + bot * wy) >> 16) & 255) << sh;
			}
			blend(&row[px], out, c->alpha);
		}
	}
}

/* ---- drawing a band ----------------------------------------------------------- */

static uint32_t *flush_out;

static void draw_band(int band)
{
	int by0 = H * band / BANDS, by1 = H * (band + 1) / BANDS;
	for (int i = 0; i < ncmds; i++) {
		const cmd_t *c = &cmds[i];
		if (c->y1 <= by0 || c->y0 >= by1)
			continue;
		switch (c->type) {
		case C_CLEAR:  do_clear(c, by0, by1); break;
		case C_RECT:   do_rect(c, by0, by1); break;
		case C_RRECT:  do_rrect(c, by0, by1); break;
		case C_DISC:   do_disc(c, by0, by1); break;
		case C_LINE:   do_line(c, by0, by1); break;
		case C_RIBBON: do_ribbon(c, by0, by1); break;
		case C_GLYPH:  do_glyph(c, by0, by1); break;
		case C_IMAGE:  do_image(c, by0, by1); break;
		}
	}
	if (flush_out)
		memcpy(flush_out + by0 * W, gfx_fb + by0 * W, (size_t)(by1 - by0) * W * 4);
}

/* Band 0 is the caller's; the others each have a thread. */
static pthread_mutex_t band_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t band_go = PTHREAD_COND_INITIALIZER, band_done = PTHREAD_COND_INITIALIZER;
static unsigned band_gen;
static int bands_left;

static void *band_thread(void *arg)
{
	int band = (int)(intptr_t)arg;
	unsigned seen = 0;
	for (;;) {
		pthread_mutex_lock(&band_lock);
		while (band_gen == seen)
			pthread_cond_wait(&band_go, &band_lock);
		seen = band_gen;
		pthread_mutex_unlock(&band_lock);

		draw_band(band);

		pthread_mutex_lock(&band_lock);
		if (--bands_left == 0)
			pthread_cond_signal(&band_done);
		pthread_mutex_unlock(&band_lock);
	}
	return NULL;
}

static void cache_trim(void);

void gfx_flush(uint32_t *out)
{
	flush_out = out;
	pthread_mutex_lock(&band_lock);
	bands_left = BANDS - 1;
	band_gen++;
	pthread_cond_broadcast(&band_go);
	pthread_mutex_unlock(&band_lock);

	draw_band(0);

	pthread_mutex_lock(&band_lock);
	while (bands_left > 0)
		pthread_cond_wait(&band_done, &band_lock);
	pthread_mutex_unlock(&band_lock);
	ncmds = 0;
	cache_trim();
}

/* ---- recording ------------------------------------------------------------------ */

void gfx_clear(uint32_t top, uint32_t bottom)
{
	ncmds = 0; /* nothing under it shows */
	cmd_t *c = add(C_CLEAR, 0, H);
	if (c) {
		c->rgb = top;
		c->rgb2 = bottom;
	}
}

void gfx_rect(int x, int y, int w, int h, uint32_t rgb, int alpha)
{
	cmd_t *c = add(C_RECT, y, y + h);
	if (!c)
		return;
	c->f[0] = x;
	c->f[2] = w;
	c->rgb = rgb;
	c->alpha = alpha;
}

static void rrect(float x, float y, float w, float h, float r, float t, uint32_t rgb, int alpha)
{
	cmd_t *c = add(C_RRECT, (int)floorf(y), (int)ceilf(y + h));
	if (!c)
		return;
	c->f[0] = x; c->f[1] = y; c->f[2] = w; c->f[3] = h; c->f[4] = r; c->f[5] = t;
	c->rgb = rgb;
	c->alpha = alpha;
}

void gfx_rrect(float x, float y, float w, float h, float r, uint32_t rgb, int alpha)
{
	rrect(x, y, w, h, r, 0, rgb, alpha);
}

void gfx_rrect_ring(float x, float y, float w, float h, float r, float t, uint32_t rgb, int alpha)
{
	rrect(x, y, w, h, r, t, rgb, alpha);
}

static void disc(float cx, float cy, float r, float t, uint32_t rgb, int alpha)
{
	cmd_t *c = add(C_DISC, (int)floorf(cy - r - 1), (int)ceilf(cy + r + 1));
	if (!c)
		return;
	c->f[0] = cx; c->f[1] = cy; c->f[2] = r; c->f[3] = t;
	c->rgb = rgb;
	c->alpha = alpha;
}

void gfx_circle(float cx, float cy, float r, uint32_t rgb, int alpha)
{
	disc(cx, cy, r, 0, rgb, alpha);
}

void gfx_ring(float cx, float cy, float r, float t, uint32_t rgb, int alpha)
{
	disc(cx, cy, r, t, rgb, alpha);
}

void gfx_line(float x0, float y0, float x1, float y1, float t, uint32_t rgb, int alpha)
{
	cmd_t *c = add(C_LINE, (int)floorf(fminf(y0, y1) - t), (int)ceilf(fmaxf(y0, y1) + t));
	if (!c)
		return;
	c->f[0] = x0; c->f[1] = y0; c->f[2] = x1; c->f[3] = y1; c->f[4] = t;
	c->rgb = rgb;
	c->alpha = alpha;
}

void gfx_ribbon(const float *top, const float *bottom, float edge_px, uint32_t rgb, int alpha,
		int edge_alpha)
{
	float lo = H, hi = 0;
	for (int x = 0; x < W; x++) {
		if (top[x] - edge_px < lo) lo = top[x] - edge_px;
		if (bottom[x] > hi) hi = bottom[x];
	}
	cmd_t *c = add(C_RIBBON, (int)floorf(lo), (int)ceilf(hi) + 1);
	if (!c)
		return;
	c->p = top;
	c->q = bottom;
	c->f[0] = edge_px;
	c->rgb = rgb;
	c->alpha = alpha;
	c->alpha2 = edge_alpha;
}

/* ---- fonts and the glyph cache --------------------------------------------------- */

static FT_Library ft;
static FT_Face faces[F_COUNT];
static int face_size[F_COUNT];

static const char *font_files[F_COUNT] = {
	"fonts/Inter-Light.ttf",
	"fonts/Inter-Regular.ttf",
	"fonts/Inter-SemiBold.ttf",
	"fonts/materialdesignicons.ttf",
};

#define CACHE 4096
static glyph_t cache[CACHE];
static int cache_used;

int gfx_init(void)
{
	if (FT_Init_FreeType(&ft)) {
		plat_log("FT_Init_FreeType failed");
		return -1;
	}
	for (int i = 0; i < F_COUNT; i++) {
		const char *path = plat_asset(font_files[i]);
		if (FT_New_Face(ft, path, 0, &faces[i])) {
			plat_log("cannot load %s", path);
			return -1;
		}
	}
	for (int b = 1; b < BANDS; b++) {
		pthread_t t;
		pthread_create(&t, NULL, band_thread, (void *)(intptr_t)b);
	}
	return 0;
}

/* Between frames, when the cache is filling up: start over. Never during a
 * frame, as recorded glyphs point into it. */
static void cache_trim(void)
{
	if (cache_used < CACHE * 3 / 4)
		return;
	for (int i = 0; i < CACHE; i++) {
		free(cache[i].bmp);
		cache[i].bmp = NULL;
		cache[i].used = 0;
	}
	cache_used = 0;
}

static const glyph_t *glyph(int font, int size, uint32_t cp)
{
	unsigned h = (cp * 2654435761u) ^ (unsigned)(font * 97 + size * 131);
	for (int probe = 0; probe < 64; probe++) {
		glyph_t *g = &cache[(h + probe) % CACHE];
		if (g->used && g->key_cp == cp && g->key_font == font && g->key_size == size)
			return g;
		if (g->used)
			continue;

		FT_Face f = faces[font];
		if (face_size[font] != size) {
			FT_Set_Pixel_Sizes(f, 0, size);
			face_size[font] = size;
		}
		if (FT_Load_Char(f, cp, FT_LOAD_RENDER))
			return NULL;
		FT_Bitmap *b = &f->glyph->bitmap;
		g->used = 1;
		cache_used++;
		g->key_cp = cp;
		g->key_font = font;
		g->key_size = size;
		g->w = b->width;
		g->h = b->rows;
		g->left = f->glyph->bitmap_left;
		g->top = f->glyph->bitmap_top;
		g->adv = (int)((f->glyph->advance.x + 32) >> 6);
		g->bmp = malloc(g->w * g->h + 1);
		for (int y = 0; y < g->h; y++)
			memcpy(g->bmp + y * g->w, b->buffer + y * b->pitch, g->w);
		return g;
	}
	return NULL;
}

static uint32_t next_cp(const char **s)
{
	const unsigned char *p = (const unsigned char *)*s;
	uint32_t c = *p++;
	int extra = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
	if (extra)
		c &= 0x3f >> extra;
	while (extra-- && (*p & 0xc0) == 0x80)
		c = (c << 6) | (*p++ & 0x3f);
	*s = (const char *)p;
	return c;
}

static void put_glyph(const glyph_t *g, int x, int base, uint32_t rgb, int alpha)
{
	if (!g->w || !g->h || alpha <= 0)
		return;
	cmd_t *c = add(C_GLYPH, base - g->top, base - g->top + g->h);
	if (!c)
		return;
	c->p = g;
	c->f[0] = x;
	c->f[1] = base;
	c->rgb = rgb;
	c->alpha = alpha;
}

int gfx_text_width(int font, int size, const char *s)
{
	int w = 0;
	while (*s) {
		const glyph_t *g = glyph(font, size, next_cp(&s));
		if (g)
			w += g->adv;
	}
	return w;
}

int gfx_text(int font, int size, int x, int y, const char *s, uint32_t rgb, int alpha, int maxw)
{
	int base = y + (int)(size * 1.06f); /* Inter's ascender in a 1.2 em line */
	int ell = maxw ? gfx_text_width(font, size, "\xe2\x80\xa6") : 0;
	int full = maxw ? gfx_text_width(font, size, s) : 0;
	int pen = x;
	while (*s) {
		const glyph_t *g = glyph(font, size, next_cp(&s));
		if (!g)
			continue;
		if (maxw && full > maxw && pen - x + g->adv > maxw - ell) {
			const glyph_t *e = glyph(font, size, 0x2026);
			if (e)
				put_glyph(e, pen, base, rgb, alpha);
			return pen - x + ell;
		}
		put_glyph(g, pen, base, rgb, alpha);
		pen += g->adv;
	}
	return pen - x;
}

void gfx_icon(uint32_t cp, int size, float cx, float cy, uint32_t rgb, int alpha)
{
	const glyph_t *g = glyph(F_ICON, size, cp);
	/* MDI glyphs fill the em square, sitting on the baseline. */
	if (g)
		put_glyph(g, (int)(cx - size / 2.0f), (int)(cy + size / 2.0f), rgb, alpha);
}

void gfx_image(const gfx_image_t *img, float x, float y, float w, float h, int alpha)
{
	if (!img || !img->px || alpha <= 0)
		return;
	cmd_t *c = add(C_IMAGE, (int)floorf(y), (int)ceilf(y + h));
	if (!c)
		return;
	c->p = img;
	c->f[0] = x; c->f[1] = y; c->f[2] = w; c->f[3] = h;
	c->alpha = alpha > 255 ? 255 : alpha;
}
