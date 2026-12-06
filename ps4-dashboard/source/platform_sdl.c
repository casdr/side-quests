/* The Mac test build: SDL2, the frame as a streaming texture in a
 * half-size window, the keyboard as the controller. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <SDL2/SDL.h>

#include "gfx.h"
#include "platform.h"

static SDL_Window *window;
static SDL_Renderer *renderer;
static SDL_Texture *texture;
static SDL_Joystick *pad;
static const char *screenshot;
static const char *script;
static int script_pos, frame_no;
static FILE *record; /* ffmpeg, writing --record's GIF */
static uint32_t next_frame;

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
	return SDL_GetTicks();
}

int plat_init(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	int hidden = argc > 1 && !strcmp(argv[1], "--icon");
	for (int i = 1; i + 1 < argc; i++) {
		if (!strcmp(argv[i], "--screenshot"))
			screenshot = argv[++i];
		else if (!strcmp(argv[i], "--script"))
			script = argv[++i];
		else if (!strcmp(argv[i], "--record")) {
			/* Every third frame (20 per second) through ffmpeg into a
			 * 640 wide GIF at 10 fps, with a palette made for it. */
			char cmd[512];
			snprintf(cmd, sizeof(cmd),
				 "ffmpeg -loglevel error -y -f rawvideo -pix_fmt bgra -s %dx%d -r 20 -i - "
				 "-vf 'fps=10,scale=640:-1:flags=lanczos,split[a][b];"
				 "[a]palettegen=stats_mode=diff[p];[b][p]paletteuse=dither=sierra2_4a' "
				 "'%s'", SCREEN_W, SCREEN_H, argv[++i]);
			record = popen(cmd, "w");
			if (!record) {
				plat_log("--record: cannot start ffmpeg");
				return -1;
			}
		}
	}
	if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_JOYSTICK) != 0) {
		plat_log("SDL_Init: %s", SDL_GetError());
		return -1;
	}
	SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");
	window = SDL_CreateWindow("HA dashboard (PS4)", SDL_WINDOWPOS_CENTERED,
				  SDL_WINDOWPOS_CENTERED, SCREEN_W / 2, SCREEN_H / 2,
				  screenshot || record || hidden ? SDL_WINDOW_HIDDEN : 0);
	if (!window) {
		plat_log("SDL_CreateWindow: %s", SDL_GetError());
		return -1;
	}
	renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_PRESENTVSYNC);
	if (!renderer)
		renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
	texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888,
				    SDL_TEXTUREACCESS_STREAMING, SCREEN_W, SCREEN_H);
	SDL_RenderSetLogicalSize(renderer, SCREEN_W, SCREEN_H);
	if (SDL_NumJoysticks() > 0)
		pad = SDL_JoystickOpen(0);
	next_frame = SDL_GetTicks();
	return 0;
}

/* ---- input ------------------------------------------------------------- */

/* The arrows repeat while held, as platform.h says. */
#define DIRS (BTN_UP | BTN_DOWN | BTN_LEFT | BTN_RIGHT)
static unsigned held;
static uint32_t held_since, last_repeat;

static unsigned key_button(SDL_Keycode k)
{
	switch (k) {
	case SDLK_LEFT:   return BTN_LEFT;
	case SDLK_RIGHT:  return BTN_RIGHT;
	case SDLK_UP:     return BTN_UP;
	case SDLK_DOWN:   return BTN_DOWN;
	case SDLK_RETURN:
	case SDLK_SPACE:
	case SDLK_x:      return BTN_CROSS;
	case SDLK_ESCAPE:
	case SDLK_BACKSPACE:
	case SDLK_o:      return BTN_CIRCLE;
	case SDLK_t:      return BTN_TRIANGLE;
	case SDLK_s:      return BTN_SQUARE;
	case SDLK_q:
	case SDLK_1:      return BTN_L1;
	case SDLK_e:
	case SDLK_2:      return BTN_R1;
	case SDLK_TAB:    return BTN_OPTIONS;
	case SDLK_z:
	case SDLK_3:      return BTN_L2;
	case SDLK_c:
	case SDLK_4:      return BTN_R2;
	}
	return 0;
}

static unsigned script_button(char c)
{
	switch (c) {
	case 'L': return BTN_LEFT;
	case 'R': return BTN_RIGHT;
	case 'U': return BTN_UP;
	case 'D': return BTN_DOWN;
	case 'X': return BTN_CROSS;
	case 'O': return BTN_CIRCLE;
	case 'T': return BTN_TRIANGLE;
	case 'P': return BTN_OPTIONS;
	case '1': return BTN_L1;
	case '2': return BTN_R1;
	case '3': return BTN_L2;
	case '4': return BTN_R2;
	}
	return 0;
}

unsigned plat_poll(void)
{
	unsigned down = 0, dirs_now = held;
	SDL_Event ev;
	while (SDL_PollEvent(&ev)) {
		switch (ev.type) {
		case SDL_QUIT:
			down |= BTN_QUIT;
			break;
		case SDL_KEYDOWN:
			if (!ev.key.repeat) {
				unsigned b = key_button(ev.key.keysym.sym);
				down |= b;
				dirs_now |= b & DIRS;
			}
			break;
		case SDL_KEYUP:
			dirs_now &= ~(key_button(ev.key.keysym.sym) & DIRS);
			break;
		}
	}

	uint32_t now = SDL_GetTicks();
	if ((dirs_now & DIRS) != held) {
		held = dirs_now & DIRS;
		held_since = last_repeat = now;
	} else if (held && now - held_since > REPEAT_FIRST &&
		   now - last_repeat > REPEAT_EVERY) {
		down |= held | BTN_REPEAT;
		last_repeat = now;
	}

	frame_no++;
	if (script && frame_no % 20 == 0 && script[script_pos])
		down |= script_button(script[script_pos++]);
	return down;
}

/* ---- output ------------------------------------------------------------ */

int plat_save_bmp(const char *path, const uint32_t *pixels, int w, int h, int stride)
{
	SDL_Surface *s = SDL_CreateRGBSurfaceWithFormatFrom((void *)pixels, w, h, 32, stride * 4,
							     SDL_PIXELFORMAT_ARGB8888);
	int r = s ? SDL_SaveBMP(s, path) : -1;
	SDL_FreeSurface(s);
	if (r == 0)
		plat_log("saved %s", path);
	return r;
}

uint32_t *plat_frame(void)
{
	return NULL;
}

void plat_present(void)
{
	SDL_UpdateTexture(texture, NULL, gfx_fb, SCREEN_W * 4);
	SDL_RenderClear(renderer);
	SDL_RenderCopy(renderer, texture, NULL, NULL);
	SDL_RenderPresent(renderer);
	if (record) {
		if (frame_no % 3 == 0)
			fwrite(gfx_fb, 4, SCREEN_W * SCREEN_H, record);
		/* Until the script has run and the screen settled. */
		if ((!script || !script[script_pos]) &&
		    frame_no > (script ? (int)strlen(script) * 20 + 60 : 300)) {
			pclose(record);
			plat_log("recorded");
			exit(0);
		}
	}
	/* With a script: the shot once it has run and the screen settled. */
	if (screenshot && (!script || !script[script_pos]) &&
	    frame_no > (script ? (int)strlen(script) * 20 + 60 : 120)) {
		plat_save_bmp(screenshot, gfx_fb, SCREEN_W, SCREEN_H, SCREEN_W);
		exit(0);
	}
	next_frame += 16;
	uint32_t now = SDL_GetTicks();
	if ((int32_t)(next_frame - now) > 0)
		SDL_Delay(next_frame - now);
	else if (now - next_frame > 100)
		next_frame = now; /* far behind: do not race to catch up */
}

const char *plat_asset(const char *name)
{
	static char path[256];
	snprintf(path, sizeof(path), "assets/%s", name);
	return path;
}

const char *plat_config_path(void)
{
	/* HA_CONFIG=dev/demo.ini runs against dev/mock-ha.py instead. */
	const char *env = getenv("HA_CONFIG");
	return env && *env ? env : "config.ini";
}
