/* The PS4 without SDL: the frame goes straight into one of three video
 * buffers that flip at the vertical blank, and the controller is read with
 * scePad. */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <orbis/libkernel.h>
#include <orbis/Pad.h>
#include <orbis/Sysmodule.h>
#include <orbis/SystemService.h>
#include <orbis/UserService.h>
#include <orbis/VideoOut.h>

#include "platform.h"

#define BUFFERS 3
#define FRAME_BYTES (SCREEN_W * SCREEN_H * 4)

static int video = -1, pad = -1;
static OrbisKernelEqueue flip_queue;
static uint32_t *buffers[BUFFERS];
static int64_t frame_no;      /* the next frame to be shown */
static struct timespec start;

void plat_log(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	printf("\n");
}

uint32_t plat_ticks(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)((ts.tv_sec - start.tv_sec) * 1000 + (ts.tv_nsec - start.tv_nsec) / 1000000);
}

static int video_init(void)
{
	video = sceVideoOutOpen(ORBIS_VIDEO_USER_MAIN, ORBIS_VIDEO_OUT_BUS_MAIN, 0, NULL);
	if (video < 0) {
		plat_log("sceVideoOutOpen: %x", video);
		return -1;
	}
	if (sceKernelCreateEqueue(&flip_queue, "ha flip") < 0)
		return -1;
	sceVideoOutAddFlipEvent(flip_queue, video, NULL);

	/* Write-combined direct memory: fast to write in order, slow to read,
	 * which is why the drawing happens in gfx_fb and is only copied here. */
	const size_t align = 0x200000;
	size_t size = ((size_t)FRAME_BYTES * BUFFERS + align - 1) / align * align;
	off_t off;
	void *mem = NULL;
	if (sceKernelAllocateDirectMemory(0, sceKernelGetDirectMemorySize(), size, align, 3, &off) < 0 ||
	    sceKernelMapDirectMemory(&mem, size, 0x33, 0, off, align) < 0) {
		plat_log("cannot get video memory");
		return -1;
	}
	for (int i = 0; i < BUFFERS; i++) {
		buffers[i] = (uint32_t *)((char *)mem + (size_t)i * FRAME_BYTES);
		memset(buffers[i], 0, FRAME_BYTES);
	}

	OrbisVideoOutBufferAttribute attr;
	/* A8R8G8B8 sRGB, linear (not tiled), pitch in pixels. */
	sceVideoOutSetBufferAttribute(&attr, 0x80000000, 1, 0, SCREEN_W, SCREEN_H, SCREEN_W);
	if (sceVideoOutRegisterBuffers(video, 0, (void **)buffers, BUFFERS, &attr) != 0) {
		plat_log("sceVideoOutRegisterBuffers failed");
		return -1;
	}
	sceVideoOutSetFlipRate(video, 0); /* 60 Hz */
	return 0;
}

int plat_init(int argc, char **argv)
{
	(void)argc;
	(void)argv;
	setvbuf(stdout, NULL, _IONBF, 0);
	clock_gettime(CLOCK_MONOTONIC, &start);

	/* FreeType is a system module; without it the FT_ calls are unresolved. */
	sceSysmoduleLoadModule(ORBIS_SYSMODULE_FREETYPE_OL);

	OrbisUserServiceInitializeParams param = { ORBIS_KERNEL_PRIO_FIFO_LOWEST };
	sceUserServiceInitialize(&param);
	int32_t user = -1;
	sceUserServiceGetInitialUser(&user);
	if (scePadInit() == 0)
		pad = scePadOpen(user, 0, 0, NULL);
	if (pad < 0)
		plat_log("no controller (%x)", pad);

	if (video_init() < 0)
		return -1;
	sceSystemServiceHideSplashScreen();
	return 0;
}

/* ---- input ------------------------------------------------------------- */

#define DIRS (BTN_UP | BTN_DOWN | BTN_LEFT | BTN_RIGHT)

static unsigned map_buttons(uint32_t b)
{
	unsigned out = 0;
	if (b & ORBIS_PAD_BUTTON_CROSS)    out |= BTN_CROSS;
	if (b & ORBIS_PAD_BUTTON_CIRCLE)   out |= BTN_CIRCLE;
	if (b & ORBIS_PAD_BUTTON_SQUARE)   out |= BTN_SQUARE;
	if (b & ORBIS_PAD_BUTTON_TRIANGLE) out |= BTN_TRIANGLE;
	if (b & ORBIS_PAD_BUTTON_L1)       out |= BTN_L1;
	if (b & ORBIS_PAD_BUTTON_R1)       out |= BTN_R1;
	if (b & ORBIS_PAD_BUTTON_L2)       out |= BTN_L2;
	if (b & ORBIS_PAD_BUTTON_R2)       out |= BTN_R2;
	if (b & ORBIS_PAD_BUTTON_UP)       out |= BTN_UP;
	if (b & ORBIS_PAD_BUTTON_DOWN)     out |= BTN_DOWN;
	if (b & ORBIS_PAD_BUTTON_LEFT)     out |= BTN_LEFT;
	if (b & ORBIS_PAD_BUTTON_RIGHT)    out |= BTN_RIGHT;
	if (b & ORBIS_PAD_BUTTON_OPTIONS)  out |= BTN_OPTIONS;
	return out;
}

/* Held directions (d-pad or left stick) repeat, as platform.h says.
 *
 * A button only counts as pressed again after it was let go for DEBOUNCE
 * ms: a d-pad contact that drops out for one frame, or a stick wobbling at
 * its threshold, otherwise moves two steps for one press. The stick also
 * presses further out than it lets go. */
#define DEBOUNCE 50
#define STICK_PRESS 80   /* of 128 */
#define STICK_RELEASE 50

static unsigned stick_dirs(const OrbisPadData *d, unsigned was)
{
	unsigned out = 0;
	int x = d->leftStick.x - 128, y = d->leftStick.y - 128;
	int lim;
	lim = was & BTN_LEFT ? STICK_RELEASE : STICK_PRESS;
	if (x < -lim) out |= BTN_LEFT;
	lim = was & BTN_RIGHT ? STICK_RELEASE : STICK_PRESS;
	if (x > lim) out |= BTN_RIGHT;
	lim = was & BTN_UP ? STICK_RELEASE : STICK_PRESS;
	if (y < -lim) out |= BTN_UP;
	lim = was & BTN_DOWN ? STICK_RELEASE : STICK_PRESS;
	if (y > lim) out |= BTN_DOWN;
	return out;
}

unsigned plat_poll(void)
{
	static unsigned held, stick, held_dirs;
	static uint32_t held_since, last_repeat, released_at[32];
	if (pad < 0)
		return 0;

	OrbisPadData data;
	memset(&data, 0, sizeof(data));
	if (scePadReadState(pad, &data) != 0 || !data.connected)
		return 0;
	uint32_t t = plat_ticks();
	stick = stick_dirs(&data, stick);
	unsigned raw = map_buttons(data.buttons) | stick;

	/* held follows raw, but a release only sticks after DEBOUNCE ms. */
	unsigned down = 0;
	for (int b = 0; b < 32; b++) {
		unsigned m = 1u << b;
		if (raw & m) {
			if (!(held & m))
				down |= m;
			held |= m;
			released_at[b] = 0;
		} else if (held & m) {
			if (!released_at[b])
				released_at[b] = t ? t : 1;
			else if (t - released_at[b] >= DEBOUNCE)
				held &= ~m;
		}
	}
	unsigned now = held;

	if ((now & DIRS) != held_dirs) {
		held_dirs = now & DIRS;
		held_since = last_repeat = t;
	} else if (held_dirs && t - held_since > REPEAT_FIRST &&
		   t - last_repeat > REPEAT_EVERY) {
		down |= held_dirs | BTN_REPEAT;
		last_repeat = t;
	}
	return down;
}

/* ---- output ------------------------------------------------------------ */

/* Waits until frame id has been flipped onto the screen. */
static void wait_flip(int64_t id)
{
	for (int tries = 0; tries < 10; tries++) {
		OrbisVideoOutFlipStatus st;
		sceVideoOutGetFlipStatus(video, &st);
		if (st.flipArg >= id)
			return;
		OrbisKernelEvent ev;
		int count;
		OrbisKernelUseconds timeout = 50000;
		sceKernelWaitEqueue(flip_queue, &ev, 1, &count, &timeout);
	}
}

uint32_t *plat_frame(void)
{
	/* This buffer was last shown as frame_no - 3; it is free once frame
	 * frame_no - 2 has replaced it on the screen. */
	if (frame_no >= 2)
		wait_flip(frame_no - 2);
	return buffers[frame_no % BUFFERS];
}

void plat_present(void)
{
	sceVideoOutSubmitFlip(video, (int32_t)(frame_no % BUFFERS), ORBIS_VIDEO_OUT_FLIP_VSYNC,
			      frame_no);
	frame_no++;
}

int plat_save_bmp(const char *path, const uint32_t *pixels, int w, int h, int stride)
{
	(void)path; (void)pixels; (void)w; (void)h; (void)stride;
	return -1;
}

const char *plat_asset(const char *name)
{
	static char path[256];
	snprintf(path, sizeof(path), "/app0/assets/%s", name);
	return path;
}

const char *plat_config_path(void)
{
	/* Put config.ini in /data/ha-dashboard/ (FTP) to override the built-in one. */
	return "/data/ha-dashboard/config.ini";
}
