#ifndef HA_H
#define HA_H

#include <time.h>

#include "config.h"

/* The largest HTTP answer: room for album covers and camera snapshots. */
#define RESP_MAX (1024 * 1024)

#define MAX_SOURCES 24
#define MAX_MODES 8
#define MAX_GROUP 8

typedef struct {
	int known;        /* filled by the last fetch */
	char state[32];
	char name[48];
	char unit[12];
	/* Per domain: climate "current/target/hvac_action", media_player
	 * "title / artist", weather temperature, cover position, timestamp
	 * sensors local HH:MM. */
	char extra[96];

	/* Media players only. */
	int volume;             /* percent, -1 when unknown */
	char source[32];        /* source or radio channel playing */
	char sources[MAX_SOURCES][32];
	int source_count;
	int shuffle;            /* -1 when unknown */
	char repeat[8];         /* off, all or one; empty when unknown */
	char group[MAX_GROUP][64]; /* group_members, the leader first */
	int group_count;
	char picture[200];      /* entity_picture: a path on HA */
	char album[48];
	int duration, position; /* seconds, -1 when unknown */
	time_t position_at;     /* when position was right, UTC */

	/* Climate only. */
	char modes[MAX_MODES][16];   /* hvac_modes; the state is the current one */
	int mode_count;
	char presets[MAX_MODES][16]; /* preset_modes */
	int preset_count;
	char preset[16];
	float step, min_temp, max_temp;
	int humidity;                /* current_humidity, -1 when unknown */
} entity_state_t;

/* Fetches every entity in cfg->entities with one /api/template call into
 * out[], same order. Returns the HTTP status (200 on success) or a negative
 * value on a network error. */
int ha_fetch(const config_t *cfg, entity_state_t *out);

/* GET path (e.g. /local/ps4-dashboard.yaml) into out. Returns the HTTP
 * status. Not thread-safe: call it while the worker is not running. */
int ha_fetch_text(const config_t *cfg, const char *path, char *out, int len);

/* GET path into out as raw bytes (an image); *len is the size. Returns the
 * HTTP status. */
int ha_fetch_bytes(const config_t *cfg, const char *path, char *out, int max, int *len);

/* POST /api/services/<service> with a JSON body. Returns the HTTP status. */
int ha_call(const config_t *cfg, const char *service, const char *json);

/* One state object, as /api/states/<id> or a websocket event gives it,
 * into s. The entity's id goes into id when it has one. Returns 1 on
 * success. */
int ha_parse_state(const char *json, char *id, int idlen, entity_state_t *s);

#define MAX_FORECAST 24

typedef struct {
	time_t when;          /* UTC */
	char condition[20];
	float temp, templow;  /* templow NAN when not given */
	float rain;           /* precipitation, mm */
	int rain_chance;      /* percent, -1 when not given */
} forecast_t;

/* weather.get_forecasts for entity_id, type "daily" or "hourly". */
int ha_fetch_forecast(const config_t *cfg, const char *entity_id, const char *type,
		      forecast_t *out, int max, int *count);

typedef struct {
	int calendar;      /* index into cfg->calendars */
	char start[32];    /* "2026-12-07" all day, else "2026-12-07T09:00:00+01:00" */
	char end[32];
	char summary[64];
} calendar_event_t;

/* calendar.get_events for every configured calendar, from start_date
 * ("YYYY-MM-DD", local midnight) for cfg->agenda_days days. */
int ha_fetch_agenda(const config_t *cfg, const char *start_date,
		    calendar_event_t *events, int max, int *count);

/* Reads HA's time zone from /api/config and applies it to localtime(). */
int ha_fetch_timezone(const config_t *cfg);

/* The time by Home Assistant's clock once any answer came in, the
 * console's own before that. */
time_t ha_now(void);
int ha_clock_synced(void);

/* Describes a network error code from the functions above. */
const char *ha_strerror(int status);

#endif
