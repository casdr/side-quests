#ifndef GFX_H
#define GFX_H

#include <stdint.h>

/* Software drawing into a 1920x1080 ARGB frame. Colours are 0xRRGGBB with a
 * separate alpha 0..255; edges are anti-aliased.
 *
 * The drawing calls only record what to draw. gfx_flush() then draws the
 * frame in horizontal bands, one thread per band, and copies each band to
 * the screen buffer: the PS4's cores are slow one by one, but there are six. */

extern uint32_t gfx_fb[];

enum { F_LIGHT, F_REGULAR, F_SEMIBOLD, F_ICON, F_COUNT };

/* Loads the fonts and starts the band threads. Returns 0, or -1 with the
 * reason logged. */
int gfx_init(void);

/* Draws everything recorded since the last flush into gfx_fb and, when out
 * is set, copies the frame there as well (the PS4's video memory). */
void gfx_flush(uint32_t *out);

/* The whole frame: a vertical gradient. */
void gfx_clear(uint32_t top, uint32_t bottom);

void gfx_rect(int x, int y, int w, int h, uint32_t rgb, int alpha);
void gfx_rrect(float x, float y, float w, float h, float r, uint32_t rgb, int alpha);
/* An outline of thickness t just inside the rounded rectangle. */
void gfx_rrect_ring(float x, float y, float w, float h, float r, float t,
		    uint32_t rgb, int alpha);
void gfx_circle(float cx, float cy, float r, uint32_t rgb, int alpha);
void gfx_ring(float cx, float cy, float r, float t, uint32_t rgb, int alpha);
void gfx_line(float x0, float y0, float x1, float y1, float t, uint32_t rgb, int alpha);

/* A ribbon across the screen: for every column x, the span top[x]..bottom[x],
 * plus a brighter edge of edge pixels above it. The arrays must stay valid
 * until the flush. */
void gfx_ribbon(const float *top, const float *bottom, float edge, uint32_t rgb,
		int alpha, int edge_alpha);

/* UTF-8 text with y the top of the line box (size * 1.2 tall). Text wider
 * than maxw (0: no limit) ends in an ellipsis. Returns the width drawn. */
int gfx_text(int font, int size, int x, int y, const char *utf8, uint32_t rgb, int alpha,
	     int maxw);
int gfx_text_width(int font, int size, const char *utf8);
/* A Material Design icon by code point, centred on cx, cy. */
void gfx_icon(uint32_t cp, int size, float cx, float cy, uint32_t rgb, int alpha);

/* A picture, 0xRRGGBB pixels row by row. */
typedef struct {
	int w, h;
	uint32_t *px;
} gfx_image_t;

/* img stretched (bilinear) over x, y, w, h. The pixels must stay valid
 * until the flush. */
void gfx_image(const gfx_image_t *img, float x, float y, float w, float h, int alpha);

/* Decodes a JPEG or PNG and scales it to fit w x h (cropped to fill when
 * cover is set). Returns 0, or -1 when it does not decode. Free with
 * gfx_image_free. Safe to call from any thread. */
int gfx_image_decode(const void *data, int len, int w, int h, int cover, gfx_image_t *out);
void gfx_image_free(gfx_image_t *img);

uint32_t gfx_mix(uint32_t a, uint32_t b, float t);
uint32_t gfx_scale(uint32_t rgb, float f);

#endif
