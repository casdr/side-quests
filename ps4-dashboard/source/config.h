#ifndef CONFIG_H
#define CONFIG_H

#define MAX_TILES 96
#define MAX_TILE_ENTITIES 4
#define MAX_ENTITIES 128

typedef struct {
	/* Indexes into config_t.entities. The first one decides the tile type;
	 * the others with the same domain are switched along with it, and a
	 * sensor after a climate entity is shown as its humidity. */
	int entity[MAX_TILE_ENTITIES];
	int entity_count;
	char label[32];
	int span;   /* grid columns taken */
	int agenda; /* the calendar strip instead of an entity */
} tile_cfg_t;

#define MAX_FAVORITES 8

/* Something the music menu can start with media_player.play_media. */
typedef struct {
	char name[32];
	char content_id[160];
	char content_type[16];
} favorite_cfg_t;

#define MAX_CALENDARS 6

typedef struct {
	char entity_id[64];
	unsigned color; /* 0xRRGGBB */
} calendar_cfg_t;

typedef struct {
	char host[64];
	int port;
	char token[256];
	char title[32];
	char timezone[48]; /* POSIX TZ rule; empty: HA's own time zone */
	char dashboard[128]; /* path of the YAML on HA, e.g. /local/ps4-dashboard.yaml */
	/* HTTP Basic login for the doorbell's camera stream; kept out
	 * of the dashboard YAML, which anyone on the LAN can read. */
	char stream_user[64];
	char stream_password[128];
	int refresh;
	int columns;

	/* Every entity the screen shows, each once. */
	char entities[MAX_ENTITIES][64];
	int entity_count;

	int weather, weather_max, weather_rain; /* -1 when not set */

	tile_cfg_t tiles[MAX_TILES];
	int tile_count;

	calendar_cfg_t calendars[MAX_CALENDARS];
	int calendar_count;
	int agenda_days;
	int agenda_demo; /* made-up events instead of the real calendars */

	favorite_cfg_t favorites[MAX_FAVORITES];
	int favorite_count;
} config_t;

/* Reads the config.ini at path, or the one built in when there is none.
 * Returns 0 on success and writes a reason into err otherwise. */
int config_load(config_t *cfg, const char *path, char *err, int errlen);

/* Replaces the screen's contents (tiles, agenda, weather, favourites) with
 * those of the dashboard YAML in text, which is cut up in the process.
 * Returns 0, or -1 with a reason in err. */
int config_apply_yaml(config_t *cfg, char *text, char *err, int errlen);

#endif
