#ifndef PLATFORM_H
#define PLATFORM_H

#include <stdint.h>

/* The screen: always 1920x1080, ARGB. The Mac test build shows it at half
 * size. */
#define SCREEN_W 1920
#define SCREEN_H 1080

/* Buttons, by their DualShock 4 names. The Mac maps keys onto them. */
enum {
	BTN_CROSS    = 1 << 0,
	BTN_CIRCLE   = 1 << 1,
	BTN_SQUARE   = 1 << 2,
	BTN_TRIANGLE = 1 << 3,
	BTN_L1       = 1 << 4,
	BTN_R1       = 1 << 5,
	BTN_UP       = 1 << 6,
	BTN_DOWN     = 1 << 7,
	BTN_LEFT     = 1 << 8,
	BTN_RIGHT    = 1 << 9,
	BTN_OPTIONS  = 1 << 10,
	BTN_QUIT     = 1 << 11, /* the Mac window closed */
	BTN_L2       = 1 << 12,
	BTN_R2       = 1 << 13,
	BTN_REPEAT   = 1 << 14, /* set with the directions a held button repeats */
};

/* Opens the screen and the controller. argc/argv: the Mac build takes
 * --screenshot FILE (saves after the script ran, then quits) and
 * --script KEYS (presses, one per 20 frames: L R U D X O T P 1 2 3 4 =
 * left, right, up, down, cross, circle, triangle, options, L1, R1, L2, R2;
 * W waits 20 frames more). */
int plat_init(int argc, char **argv);

/* The buttons pressed since the last call; the d-pad and the left stick
 * repeat while held: first after REPEAT_FIRST ms, then every REPEAT_EVERY. */
#define REPEAT_FIRST 600
#define REPEAT_EVERY 250
unsigned plat_poll(void);

/* Where gfx_flush should copy the next frame (the PS4's free video buffer;
 * it may wait for one), or NULL when plat_present takes it from gfx_fb. */
uint32_t *plat_frame(void);

/* Shows the frame at the next vertical blank. */
void plat_present(void);

/* Where a file from assets/ is, e.g. "fonts/Inter-Light.ttf". */
const char *plat_asset(const char *name);

/* Where a config.ini that overrides the built-in one goes. */
const char *plat_config_path(void);

/* Milliseconds since start. */
uint32_t plat_ticks(void);

void plat_log(const char *fmt, ...);

/* Mac only: writes w x h pixels (rows stride apart) as a BMP. */
int plat_save_bmp(const char *path, const uint32_t *pixels, int w, int h, int stride);

#endif
