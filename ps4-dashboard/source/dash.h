#ifndef DASH_H
#define DASH_H

#include "config.h"

/* What the PS4 shows: categories along the top, rooms in each, devices in
 * each room. Devices are cfg->tiles, as config.c reads them. */

enum { CAT_LIGHTS, CAT_MUSIC, CAT_CLIMATE, CAT_COVERS, CAT_OTHER };

#define MAX_CATEGORIES 8
#define MAX_ROOMS 64
#define MAX_BELLS 6
#define MAX_BELL_ACTIONS 3

typedef struct {
	char name[32];
	int type;               /* CAT_ */
	int first_room, room_count;
} category_t;

typedef struct {
	char name[32];
	int category;
	int first_tile, tile_count;
} room_t;

typedef struct {
	char label[40], done_label[40];
	char service[48];       /* "lock/unlock" */
	char entity_id[64];
} bell_action_t;

typedef struct {
	int entity;             /* into cfg->entities */
	char title[64];
	char camera[64];        /* camera entity id, may be empty */
	char camera_label[48];
	/* A live MJPEG stream (go2rtc's /api/stream.mjpeg), http://host:port/path;
	 * the login comes from config.ini. The camera's stills show until its
	 * first frame. */
	char stream[192];
	bell_action_t actions[MAX_BELL_ACTIONS];
	int action_count;
} bell_t;

typedef struct {
	category_t cats[MAX_CATEGORIES];
	int cat_count;
	room_t rooms[MAX_ROOMS];
	int room_count;
	bell_t bells[MAX_BELLS];
	int bell_count;
	int bell_timeout;       /* seconds */
	int screensaver;        /* seconds idle, 0: never */
} dash_t;

/* Reads the PS4 dashboard YAML in text (cut up in the process) into cfg
 * (entities, tiles, weather, agenda, favourites) and d. Returns 0, or -1
 * with a reason in err. */
int dash_apply_yaml(config_t *cfg, dash_t *d, char *text, char *err, int errlen);

#endif
