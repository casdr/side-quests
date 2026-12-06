/* JPEG and PNG decoding (album covers, camera snapshots) with stb_image. */
#include <stdlib.h>
#include <string.h>

#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STB_IMAGE_IMPLEMENTATION
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wsign-compare"
#pragma clang diagnostic ignored "-Wunused-parameter"
#include "third_party/stb_image.h"
#pragma clang diagnostic pop

#include "gfx.h"

/* Box-filtered downscale (or nearest upscale) of the source window
 * sx0..sx1, sy0..sy1 into w x h. */
static void resample(const unsigned char *src, int sw, float sx0, float sy0, float sx1,
		     float sy1, uint32_t *out, int w, int h)
{
	float fx = (sx1 - sx0) / w, fy = (sy1 - sy0) / h;
	for (int y = 0; y < h; y++) {
		int ya = (int)(sy0 + y * fy), yb = (int)(sy0 + (y + 1) * fy);
		if (yb <= ya) yb = ya + 1;
		for (int x = 0; x < w; x++) {
			int xa = (int)(sx0 + x * fx), xb = (int)(sx0 + (x + 1) * fx);
			if (xb <= xa) xb = xa + 1;
			unsigned r = 0, g = 0, b = 0, n = 0;
			for (int yy = ya; yy < yb; yy++)
				for (int xx = xa; xx < xb; xx++) {
					const unsigned char *p = src + (yy * sw + xx) * 3;
					r += p[0]; g += p[1]; b += p[2]; n++;
				}
			out[y * w + x] = (r / n) << 16 | (g / n) << 8 | (b / n);
		}
	}
}

int gfx_image_decode(const void *data, int len, int w, int h, int cover, gfx_image_t *out)
{
	memset(out, 0, sizeof(*out));
	int sw, sh, comp;
	unsigned char *src = stbi_load_from_memory(data, len, &sw, &sh, &comp, 3);
	if (!src)
		return -1;
	/* fit: keep the aspect, the result is smaller in one direction;
	 * cover: crop the source to w x h's aspect. */
	float sx0 = 0, sy0 = 0, sx1 = sw, sy1 = sh;
	float want = (float)w / h, have = (float)sw / sh;
	if (cover) {
		if (have > want) {
			float cw = sh * want;
			sx0 = (sw - cw) / 2;
			sx1 = sx0 + cw;
		} else {
			float ch = sw / want;
			sy0 = (sh - ch) / 2;
			sy1 = sy0 + ch;
		}
	} else if (have > want) {
		h = (int)(w / have + 0.5f);
	} else {
		w = (int)(h * have + 0.5f);
	}
	if (w < 1) w = 1;
	if (h < 1) h = 1;
	out->px = malloc((size_t)w * h * 4);
	if (!out->px) {
		stbi_image_free(src);
		return -1;
	}
	out->w = w;
	out->h = h;
	resample(src, sw, sx0, sy0, sx1, sy1, out->px, w, h);
	stbi_image_free(src);
	return 0;
}

void gfx_image_free(gfx_image_t *img)
{
	free(img->px);
	memset(img, 0, sizeof(*img));
}
