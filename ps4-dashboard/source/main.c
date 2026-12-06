/*
 * Home Assistant dashboard for the PS4, laid out like a console home screen:
 * categories in a bar at the top, the rooms of the chosen one as a row of
 * tiles with the selected one large, and that room's state and buttons
 * underneath. Changes come in live over Home Assistant's websocket (ws.c);
 * actions, the agenda and the forecast go over HTTP (ha.c).
 */
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "config.h"
#include "dash.h"
#include "gfx.h"
#include "ha.h"
#include "mjpeg.h"
#include "platform.h"
#include "ws.h"

#define DEG "\xc2\xb0"
#define DOT " \xc2\xb7 "
#define DASH " \xe2\x80\x94 "

/* Material Design Icons code points. */
enum {
	I_LIGHT_ON = 0xF0335, I_LIGHT_OFF = 0xF0336, I_FAN = 0xF0210, I_FAN_OFF = 0xF081D,
	I_CURTAINS = 0xF1846, I_CURTAINS_CLOSED = 0xF1847, I_BLINDS = 0xF00AC,
	I_BLINDS_OPEN = 0xF1011, I_THERMOSTAT = 0xF0393, I_SPEAKER = 0xF04C3,
	I_SPEAKER_OFF = 0xF04C4, I_CALENDAR = 0xF0E17, I_ALERT = 0xF002A, I_POWER = 0xF0425,
	I_TOGGLE = 0xF0A1A, I_GAUGE = 0xF029A, I_PLAY = 0xF040A, I_PAUSE = 0xF03E4,
	I_VOL_UP = 0xF075D, I_VOL_DOWN = 0xF075E, I_MINUS = 0xF0374, I_PLUS = 0xF0415,
	I_STOP = 0xF04DB, I_UP = 0xF0737, I_DOWN = 0xF072E, I_LOCK = 0xF033E,
	I_MUSIC = 0xF075A, I_SYNC = 0xF04E6, I_TAP = 0xF12A8, I_NEXT = 0xF04AD,
	I_PREV = 0xF04AE, I_RADIO = 0xF0439, I_STAR = 0xF04D2, I_SHUFFLE = 0xF049D,
	I_SHUFFLE_OFF = 0xF049E, I_REPEAT = 0xF0456, I_REPEAT_OFF = 0xF0457,
	I_REPEAT_ONE = 0xF0458, I_ADD = 0xF0417, I_CHECK = 0xF05E0, I_UNGROUP = 0xF0159,
	I_LIGHTS = 0xF1253, I_BELL = 0xF009E, I_SHUTTER = 0xF111C, I_SPEAKERS = 0xF0D38,
	I_HOME_ASSISTANT = 0xF07D0,
};

/* Where things go on the 1920x1080 screen. */
#define MARGIN      140
#define RIGHT       (SCREEN_W - MARGIN)
#define ROW_BOTTOM  560
#define TILE_S      176
#define TILE_L      288
#define TILE_GAP    18
#define DETAIL_Y    626
#define CARD_X      1360
#define CARD_H      340

#define MAX_EVENTS 160
#define AGENDA_REFRESH 300
#define FORECAST_REFRESH 900
#define MAX_ART 10
#define ART_SIZE 288

enum kind { K_TOGGLE, K_LIGHT, K_COVER, K_CLIMATE, K_MEDIA, K_ACTION, K_SENSOR, K_AGENDA };

typedef struct {
	char service[48];
	char json[384];
} action_t;

static config_t cfg;
static dash_t dash;

/* Shared with the worker threads, under lock. */
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static entity_state_t shared[MAX_ENTITIES];
static action_t queue[12];
static int queue_len;
static unsigned action_gen;
static char net_status[64] = "Connecting...";
static int net_ok, ws_live;
static calendar_event_t agenda[MAX_EVENTS];
static int agenda_count;
static char agenda_start[11];
static forecast_t hourly[MAX_FORECAST], daily[MAX_FORECAST];
static int hourly_count, daily_count, want_forecast;
static time_t forecast_at;

/* Album covers, one slot per speaker; camera snapshots for the doorbell.
 * The worker decodes into the pending images, the frame takes them over. */
typedef struct {
	int entity;             /* the speaker */
	char want[200];         /* the picture the frame wants (shared) */
	char key[200];          /* what pending/shown are of */
	gfx_image_t pending, pending_blur;
	int pending_ready;
	gfx_image_t img, blur;  /* the frame's own */
	char shown_key[200];
} art_t;
static art_t arts[MAX_ART];
static int art_count;

static char camera_want[64];      /* camera entity to fetch, empty: none */
static char stream_want[192];     /* MJPEG stream to show, empty: none */
static int stream_frames;         /* frames from it since the bell rang */
static int camera_clear;          /* the frame drops its old picture */
static int camera_live;           /* the frame's copy: camera_img is a stream frame */
static gfx_image_t camera_pending, camera_img;
static int camera_ready;

/* A stream's frames are square (the Ring's fisheye); stills fit inside. */
#define CAM_SQ 560

/* The doorbell: which trigger rang, when, and what was done since. */
static int bell_ringing = -1;
static time_t bell_at;
static int bell_done[MAX_BELL_ACTIONS];

static volatile int quit, reload;

/* The frame's copy of the shared state. */
static entity_state_t view[MAX_ENTITIES];
static calendar_event_t view_agenda[MAX_EVENTS];
static int view_agenda_count;
static char view_agenda_start[11];

/* ---- demo agenda --------------------------------------------------------- */

static int demo_agenda(time_t now, calendar_event_t *out, int max, int *count)
{
	static const struct { int day; const char *time, *summary; int calendar; } demo[] = {
		{ 0, NULL,    "Market day",          0 },
		{ 0, "10:00", "Yoga in the park",    0 },
		{ 0, "13:00", "Lunch with Sam",      0 },
		{ 0, "19:30", "Pizza night",         0 },
		{ 1, NULL,    "Paper bin out",       0 },
		{ 1, "09:00", "Standup",             1 },
		{ 1, "11:30", "Design review",       1 },
		{ 1, "15:00", "Dentist",             0 },
		{ 2, "08:45", "Coffee with Mark",    1 },
		{ 2, "17:30", "Gym",                 0 },
		{ 2, "21:00", "Movie night",         0 },
		{ 4, "12:00", "Birthday lunch",      0 },
	};
	int n = 0;
	for (size_t i = 0; i < sizeof(demo) / sizeof(demo[0]) && n < max; i++) {
		time_t t = now + demo[i].day * 86400;
		char day[11];
		strftime(day, sizeof(day), "%Y-%m-%d", localtime(&t));
		calendar_event_t *e = &out[n++];
		memset(e, 0, sizeof(*e));
		e->calendar = demo[i].calendar < cfg.calendar_count ? demo[i].calendar : 0;
		if (demo[i].time)
			snprintf(e->start, sizeof(e->start), "%sT%s:00", day, demo[i].time);
		else
			snprintf(e->start, sizeof(e->start), "%s", day);
		snprintf(e->summary, sizeof(e->summary), "%s", demo[i].summary);
	}
	*count = n;
	return 200;
}

/* ---- state changes ---------------------------------------------------------- */

static int unavailable(const entity_state_t *s)
{
	return !s->known || !strcmp(s->state, "unavailable") || !strcmp(s->state, "unknown");
}

static int entity_index(const char *id)
{
	for (int i = 0; i < cfg.entity_count; i++)
		if (!strcmp(cfg.entities[i], id))
			return i;
	return -1;
}

/* Shows bell b; its camera and stream start loading. Called with lock held. */
static void bell_ring(int b)
{
	bell_ringing = b;
	bell_at = time(NULL);
	memset(bell_done, 0, sizeof(bell_done));
	snprintf(camera_want, sizeof(camera_want), "%s", dash.bells[b].camera);
	snprintf(stream_want, sizeof(stream_want), "%s", dash.bells[b].stream);
	stream_frames = 0;
	camera_clear = 1;
	gfx_image_free(&camera_pending);
	camera_ready = 0;
}

/* Closes the bell; the stream's socket closes with it, which stops the
 * camera's live view. Called with lock held. */
static void bell_close(void)
{
	bell_ringing = -1;
	camera_want[0] = '\0';
	stream_want[0] = '\0';
}

/* A doorbell trigger fires when its entity's state changes to another
 * real value: an event entity's state is the time it last fired. Called
 * with lock held, before shared[idx] takes the new state. */
static void check_bell(int idx, const entity_state_t *now)
{
	const entity_state_t *was = &shared[idx];
	if (!was->known || unavailable(was) || unavailable(now) || !strcmp(was->state, now->state))
		return;
	for (int b = 0; b < dash.bell_count; b++) {
		if (dash.bells[b].entity != idx)
			continue;
		bell_ring(b);
	}
}

/* ---- the workers -------------------------------------------------------------- */

static void set_status(int ok, const char *msg)
{
	pthread_mutex_lock(&lock);
	net_ok = ok;
	snprintf(net_status, sizeof(net_status), "%s", msg);
	pthread_mutex_unlock(&lock);
}

static void on_ws_state(const char *id, const entity_state_t *s)
{
	pthread_mutex_lock(&lock);
	int idx = entity_index(id);
	if (idx >= 0) {
		check_bell(idx, s);
		shared[idx] = *s;
		action_gen++; /* a full fetch running now is older than this */
	}
	pthread_mutex_unlock(&lock);
}

static void on_ws_connected(int connected)
{
	pthread_mutex_lock(&lock);
	ws_live = connected;
	pthread_mutex_unlock(&lock);
}

/* Keeps the websocket open; reconnects after a pause when it drops. */
static void *ws_worker(void *arg)
{
	(void)arg;
	int wait = 1;
	while (!quit && !reload) {
		int r = ws_run(&cfg, cfg.entities, cfg.entity_count, (volatile int *)&reload,
			       on_ws_state, on_ws_connected);
		if (quit || reload)
			break;
		plat_log("websocket: %s", r == -401 ? "token refused" : ha_strerror(r));
		if (r == -401)
			wait = 60;
		for (int i = 0; i < wait * 10 && !quit && !reload; i++)
			usleep(100 * 1000);
		wait = wait < 30 ? wait * 2 : 30;
	}
	return NULL;
}

/* A picture from HA (cover or camera), decoded to w x h. */
static int fetch_image(const char *path, int w, int h, int cover, gfx_image_t *img,
		       gfx_image_t *blur)
{
	static char bytes[RESP_MAX];
	int len = 0;
	int st = ha_fetch_bytes(&cfg, path, bytes, sizeof(bytes), &len);
	if (st != 200 || len <= 0)
		return -1;
	if (gfx_image_decode(bytes, len, w, h, cover, img) < 0)
		return -1;
	/* The background: tiny, darkened; stretched it is a soft blur. */
	if (blur && gfx_image_decode(bytes, len, 24, 14, 1, blur) == 0)
		for (int i = 0; i < blur->w * blur->h; i++)
			blur->px[i] = gfx_scale(blur->px[i], 0.55f);
	return 0;
}

static void fetch_art(void)
{
	for (int i = 0; i < art_count; i++) {
		char want[200];
		pthread_mutex_lock(&lock);
		snprintf(want, sizeof(want), "%s", arts[i].want);
		int same = !strcmp(want, arts[i].key);
		pthread_mutex_unlock(&lock);
		if (same)
			continue;
		gfx_image_t img = {0}, blur = {0};
		if (want[0])
			fetch_image(want, ART_SIZE, ART_SIZE, 1, &img, &blur);
		pthread_mutex_lock(&lock);
		gfx_image_free(&arts[i].pending);
		gfx_image_free(&arts[i].pending_blur);
		arts[i].pending = img;
		arts[i].pending_blur = blur;
		arts[i].pending_ready = 1;
		snprintf(arts[i].key, sizeof(arts[i].key), "%s", want);
		pthread_mutex_unlock(&lock);
	}
}

static void fetch_camera(void)
{
	static time_t last;
	char cam[64];
	pthread_mutex_lock(&lock);
	snprintf(cam, sizeof(cam), "%s", camera_want);
	int square = stream_want[0] != 0, live = stream_frames > 0;
	pthread_mutex_unlock(&lock);
	time_t now = time(NULL);
	if (!cam[0] || live || now - last < 2)
		return;
	last = now;
	char path[128];
	snprintf(path, sizeof(path), "/api/camera_proxy/%s", cam);
	gfx_image_t img;
	if (fetch_image(path, square ? CAM_SQ : 880, square ? CAM_SQ : 495, 0, &img, NULL) < 0)
		return;
	pthread_mutex_lock(&lock);
	if (stream_frames == 0) { /* else the stream beat it */
		gfx_image_free(&camera_pending);
		camera_pending = img;
		camera_ready = 1;
	} else {
		gfx_image_free(&img);
	}
	pthread_mutex_unlock(&lock);
}

/* ---- the doorbell's live stream ---------------------------------------------- */

static char stream_running[192]; /* the URL stream_worker has open */

static int stream_wanted(void)
{
	pthread_mutex_lock(&lock);
	int same = !strcmp(stream_want, stream_running);
	pthread_mutex_unlock(&lock);
	return same && !quit && !reload;
}

static int stream_frame(const unsigned char *jpeg, int len)
{
	gfx_image_t img;
	if (gfx_image_decode((const char *)jpeg, len, CAM_SQ, CAM_SQ, 1, &img) < 0)
		return 0;
	pthread_mutex_lock(&lock);
	if (!strcmp(stream_want, stream_running)) {
		gfx_image_free(&camera_pending);
		camera_pending = img;
		camera_ready = 1;
		stream_frames++;
	} else {
		gfx_image_free(&img);
	}
	pthread_mutex_unlock(&lock);
	return 0;
}

/* Opens the ringing bell's stream while it rings, again after a drop. */
static void *stream_worker(void *arg)
{
	(void)arg;
	while (!quit && !reload) {
		pthread_mutex_lock(&lock);
		snprintf(stream_running, sizeof(stream_running), "%s", stream_want);
		pthread_mutex_unlock(&lock);
		if (!stream_running[0]) {
			usleep(100 * 1000);
			continue;
		}
		int r = mjpeg_run(stream_running, cfg.stream_user, cfg.stream_password,
				  stream_wanted, stream_frame);
		if (r < 0) {
			plat_log("stream: %s", r == -401 ? "login refused" : "closed");
			for (int i = 0; i < 20 && stream_wanted(); i++)
				usleep(100 * 1000);
		}
	}
	return NULL;
}

static void fetch_forecast(void)
{
	pthread_mutex_lock(&lock);
	int want = want_forecast && cfg.weather >= 0 && time(NULL) - forecast_at >= FORECAST_REFRESH;
	pthread_mutex_unlock(&lock);
	if (!want)
		return;
	static forecast_t h[MAX_FORECAST], d[MAX_FORECAST];
	int hn = 0, dn = 0;
	const char *id = cfg.entities[cfg.weather];
	int st = ha_fetch_forecast(&cfg, id, "hourly", h, MAX_FORECAST, &hn);
	if (st == 200)
		st = ha_fetch_forecast(&cfg, id, "daily", d, MAX_FORECAST, &dn);
	pthread_mutex_lock(&lock);
	forecast_at = time(NULL);
	if (st == 200) {
		memcpy(hourly, h, sizeof(h[0]) * hn);
		hourly_count = hn;
		memcpy(daily, d, sizeof(d[0]) * dn);
		daily_count = dn;
	}
	pthread_mutex_unlock(&lock);
	if (st != 200)
		set_status(0, ha_strerror(st));
}

static void *worker(void *arg)
{
	(void)arg;
	static entity_state_t fresh[MAX_ENTITIES];
	time_t last_fetch = 0, last_agenda = 0, last_tz = 0;
	char agenda_day[11] = "";
	int fetch_soon = 1, tz_done = 0;

	while (!quit && !reload) {
		if (!tz_done && time(NULL) - last_tz >= 30) {
			int st = ha_fetch_timezone(&cfg);
			last_tz = time(NULL);
			tz_done = st == 200 || st == -8;
			if (st != 200)
				set_status(0, ha_strerror(st));
			if (!tz_done) {
				usleep(100 * 1000);
				continue;
			}
		}

		/* Buttons first: they are what someone is waiting for. */
		action_t todo;
		int have = 0;
		pthread_mutex_lock(&lock);
		if (queue_len) {
			todo = queue[0];
			memmove(queue, queue + 1, sizeof(queue[0]) * --queue_len);
			have = 1;
		}
		int live = ws_live;
		pthread_mutex_unlock(&lock);
		if (have) {
			int st = ha_call(&cfg, todo.service, todo.json);
			if (st != 200)
				set_status(0, ha_strerror(st));
			/* Without the websocket, look again once HA has done it. */
			if (!live) {
				fetch_soon = 1;
				usleep(300 * 1000);
			}
			continue;
		}

		char today[11];
		time_t now = ha_now();
		strftime(today, sizeof(today), "%Y-%m-%d", localtime(&now));
		if ((cfg.calendar_count || cfg.agenda_demo) &&
		    (strcmp(today, agenda_day) || now - last_agenda >= AGENDA_REFRESH)) {
			static calendar_event_t events[MAX_EVENTS];
			int count = 0;
			int st = cfg.agenda_demo ? demo_agenda(now, events, MAX_EVENTS, &count)
						 : ha_fetch_agenda(&cfg, today, events, MAX_EVENTS, &count);
			last_agenda = now;
			if (st == 200) {
				strcpy(agenda_day, today);
				pthread_mutex_lock(&lock);
				memcpy(agenda, events, sizeof(events[0]) * count);
				agenda_count = count;
				strcpy(agenda_start, today);
				pthread_mutex_unlock(&lock);
			} else {
				set_status(0, ha_strerror(st));
			}
		}

		/* The websocket brings every change; the full fetch is the start
		 * and a safety net. Without it, it is all there is. */
		int every = live ? cfg.refresh : 5;
		if (fetch_soon || time(NULL) - last_fetch >= every) {
			pthread_mutex_lock(&lock);
			unsigned gen = action_gen;
			pthread_mutex_unlock(&lock);

			memset(fresh, 0, sizeof(fresh));
			int st = ha_fetch(&cfg, fresh);
			last_fetch = time(NULL);
			fetch_soon = 0;

			pthread_mutex_lock(&lock);
			if (st == 200) {
				if (gen == action_gen) { /* else a change came in meanwhile */
					for (int i = 0; i < cfg.entity_count; i++)
						if (fresh[i].known)
							check_bell(i, &fresh[i]);
					memcpy(shared, fresh, sizeof(shared));
				}
				net_ok = 1;
				snprintf(net_status, sizeof(net_status), "Connected to %s", cfg.host);
			} else {
				net_ok = 0;
				snprintf(net_status, sizeof(net_status), "%s", ha_strerror(st));
			}
			pthread_mutex_unlock(&lock);
		}

		fetch_art();
		fetch_camera();
		fetch_forecast();
		usleep(50 * 1000);
	}
	return NULL;
}

/* Called with lock held. */
static void enqueue(const char *service, const char *json)
{
	action_gen++;
	if (queue_len >= (int)(sizeof(queue) / sizeof(queue[0])))
		return;
	snprintf(queue[queue_len].service, sizeof(queue[0].service), "%s", service);
	snprintf(queue[queue_len].json, sizeof(queue[0].json), "%s", json);
	queue_len++;
}

/* ---- devices -------------------------------------------------------------- */

static const char *domain_of(int idx, char *buf, int len)
{
	const char *id = cfg.entities[idx];
	const char *dot = strchr(id, '.');
	int n = dot && dot - id < len - 1 ? dot - id : len - 1;
	memcpy(buf, id, n);
	buf[n] = '\0';
	return buf;
}

static enum kind tile_kind(const tile_cfg_t *t)
{
	char d[32];
	if (t->agenda)
		return K_AGENDA;
	domain_of(t->entity[0], d, sizeof(d));
	if (!strcmp(d, "light"))
		return K_LIGHT;
	if (!strcmp(d, "switch") || !strcmp(d, "fan") || !strcmp(d, "input_boolean") ||
	    !strcmp(d, "automation") || !strcmp(d, "lock") || !strcmp(d, "siren"))
		return K_TOGGLE;
	if (!strcmp(d, "cover"))
		return K_COVER;
	if (!strcmp(d, "climate"))
		return K_CLIMATE;
	if (!strcmp(d, "media_player"))
		return K_MEDIA;
	if (!strcmp(d, "scene") || !strcmp(d, "script") || !strcmp(d, "button") ||
	    !strcmp(d, "input_button"))
		return K_ACTION;
	return K_SENSOR;
}

/* The tile's entities of its first entity's domain, as a JSON list. */
static int entity_list(const tile_cfg_t *t, char *out, int len, int first)
{
	char d0[32], d[32];
	domain_of(t->entity[0], d0, sizeof(d0));
	int n = 0;
	for (int i = 0; i < t->entity_count; i++) {
		if (strcmp(domain_of(t->entity[i], d, sizeof(d)), d0))
			continue;
		n += snprintf(out + n, len - n, "%s\"%s\"", first ? "" : ",",
			      cfg.entities[t->entity[i]]);
		first = 0;
		if (n >= len)
			return len;
	}
	return n;
}

static void entity_json(const tile_cfg_t *t, char *out, int len)
{
	int n = snprintf(out, len, "[");
	n += entity_list(t, out + n, len - n, 1);
	if (n < len)
		snprintf(out + n, len - n, "]");
}

static int count_state(const tile_cfg_t *t, const entity_state_t *st, const char *a,
		       const char *b, int *total)
{
	char d0[32], d[32];
	int n = 0, all = 0;
	domain_of(t->entity[0], d0, sizeof(d0));
	for (int i = 0; i < t->entity_count; i++) {
		if (strcmp(domain_of(t->entity[i], d, sizeof(d)), d0))
			continue;
		all++;
		const char *s = st[t->entity[i]].state;
		if (!strcmp(s, a) || (b && !strcmp(s, b)))
			n++;
	}
	if (total)
		*total = all;
	return n;
}

static int any_state(const tile_cfg_t *t, const entity_state_t *st, const char *a, const char *b)
{
	return count_state(t, st, a, b, NULL) > 0;
}

static void field(const char *src, int n, char *out, int len)
{
	while (n-- > 0 && src) {
		src = strchr(src, '/');
		if (src)
			src++;
	}
	if (!src) {
		out[0] = '\0';
		return;
	}
	const char *end = strchr(src, '/');
	int l = end ? end - src : (int)strlen(src);
	if (l >= len)
		l = len - 1;
	memcpy(out, src, l);
	out[l] = '\0';
}

/* "20.5" with unit "°C" to "20.5°". */
static void format_number(const char *val, const char *unit, char *out, int len)
{
	char *end;
	double v = strtod(val, &end);
	if (end == val || *end) {
		snprintf(out, len, "%s%s%s", val, *unit ? " " : "", unit);
		return;
	}
	int deg = !strncmp(unit, DEG, strlen(DEG));
	const char *sep = (deg || !strcmp(unit, "%")) ? "" : " ";
	const char *u = deg ? DEG : unit;
	if (v == (int)v)
		snprintf(out, len, "%d%s%s", (int)v, *u ? sep : "", u);
	else
		snprintf(out, len, "%.1f%s%s", v, *u ? sep : "", u);
}

static const char *capitalised(const char *s)
{
	static char buf[48];
	snprintf(buf, sizeof(buf), "%s", s);
	for (char *p = buf; *p; p++)
		if (*p == '_')
			*p = ' ';
	if (buf[0] >= 'a' && buf[0] <= 'z')
		buf[0] -= 32;
	return buf;
}

/* Home Assistant's state words as people say them. */
static const char *state_name(const char *s)
{
	static const struct { const char *key, *name; } words[] = {
		{"on", "On"}, {"off", "Off"}, {"open", "Open"}, {"closed", "Closed"},
		{"opening", "Opening"}, {"closing", "Closing"}, {"playing", "Playing"},
		{"paused", "Paused"}, {"idle", "Idle"}, {"standby", "Standby"},
		{"buffering", "Loading"}, {"heat", "Heat"}, {"cool", "Cool"},
		{"auto", "Auto"}, {"heat_cool", "Heat/cool"}, {"dry", "Dry"},
		{"fan_only", "Fan"}, {"heating", "heating"}, {"cooling", "cooling"},
		{"idle_climate", "idle"}, {"locked", "Locked"}, {"unlocked", "Unlocked"},
		{"none", "None"}, {"unavailable", "Offline"}, {"unknown", "Unknown"},
	};
	for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); i++)
		if (!strcmp(s, words[i].key))
			return words[i].name;
	return capitalised(s);
}

static const char *weather_name(const char *c)
{
	static const struct { const char *key, *name; } names[] = {
		{"clear-night", "Clear"}, {"cloudy", "Cloudy"}, {"exceptional", "Warning"},
		{"fog", "Fog"}, {"hail", "Hail"}, {"lightning", "Thunder"},
		{"lightning-rainy", "Thunderstorms"}, {"partlycloudy", "Partly cloudy"},
		{"pouring", "Pouring"}, {"rainy", "Rain"}, {"snowy", "Snow"},
		{"snowy-rainy", "Sleet"}, {"sunny", "Sunny"}, {"windy", "Windy"},
		{"windy-variant", "Windy"},
	};
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
		if (!strcmp(c, names[i].key))
			return names[i].name;
	return capitalised(c);
}

static uint32_t weather_icon(const char *c)
{
	static const struct { const char *key; uint32_t cp; } icons[] = {
		{"clear-night", 0xF0594}, {"cloudy", 0xF0590}, {"exceptional", 0xF002A},
		{"fog", 0xF0591}, {"hail", 0xF0592}, {"lightning", 0xF0593},
		{"lightning-rainy", 0xF067E}, {"partlycloudy", 0xF0595}, {"pouring", 0xF0596},
		{"rainy", 0xF0597}, {"snowy", 0xF0598}, {"snowy-rainy", 0xF067F},
		{"sunny", 0xF0599}, {"windy", 0xF059D}, {"windy-variant", 0xF059D},
	};
	for (size_t i = 0; i < sizeof(icons) / sizeof(icons[0]); i++)
		if (!strcmp(c, icons[i].key))
			return icons[i].cp;
	return 0xF0590;
}

/* ---- what a device looks like ------------------------------------------------ */

typedef struct {
	uint32_t bg;     /* the screen's colour while it is selected */
	uint32_t face;   /* the tile's own colour when on; 0: off, translucent */
	uint32_t icon;
	char title[64];  /* the state, large */
	char sub[96];    /* details under it */
} look_t;

static int is_curtain(int tile)
{
	return strstr(cfg.tiles[tile].label, "urtain") ||
	       strstr(cfg.entities[cfg.tiles[tile].entity[0]], "curtain");
}

static void tile_look(int i, const entity_state_t *st, look_t *l)
{
	const tile_cfg_t *t = &cfg.tiles[i];
	memset(l, 0, sizeof(*l));
	l->bg = 0x163d7a;
	const entity_state_t *s = &st[t->entity[0]];
	enum kind k = tile_kind(t);
	char d[32];
	domain_of(t->entity[0], d, sizeof(d));

	switch (k) {
	case K_LIGHT: case K_TOGGLE: l->bg = 0x25344a; l->icon = I_TOGGLE; break;
	case K_COVER:   l->bg = 0x253f58; l->icon = I_BLINDS; break;
	case K_CLIMATE: l->bg = 0x4c2a2a; l->icon = I_THERMOSTAT; break;
	case K_MEDIA:   l->bg = 0x1d3b34; l->icon = I_SPEAKER_OFF; break;
	case K_ACTION:  l->bg = 0x30285a; l->icon = I_TAP; l->face = 0x6a58d6; break;
	default:        l->bg = 0x263445; l->icon = I_GAUGE; break;
	}
	if (k == K_LIGHT)
		l->icon = I_LIGHT_OFF;
	else if (!strcmp(d, "fan"))
		l->icon = I_FAN_OFF;
	else if (!strcmp(d, "lock"))
		l->icon = I_LOCK;
	else if (!strcmp(d, "switch") || !strcmp(d, "input_boolean"))
		l->icon = I_POWER;
	if (k == K_COVER && is_curtain(i))
		l->icon = I_CURTAINS_CLOSED;

	if (unavailable(s)) {
		if (s->known)
			l->icon = I_ALERT;
		snprintf(l->title, sizeof(l->title), "%s", s->known ? "Offline" : "Loading...");
		return;
	}

	switch (k) {
	case K_LIGHT:
	case K_TOGGLE: {
		int total, on = count_state(t, st, "on", "unlocked", &total);
		snprintf(l->title, sizeof(l->title), "%s", on ? "On" : "Off");
		if (total > 1)
			snprintf(l->sub, sizeof(l->sub), "%d of %d on", on, total);
		if (on) {
			l->bg = 0x5a3f14;
			l->face = 0xe8a93a;
			if (k == K_LIGHT)
				l->icon = I_LIGHT_ON;
			else if (!strcmp(d, "fan"))
				l->icon = I_FAN;
		}
		break;
	}
	case K_COVER: {
		int open = any_state(t, st, "open", "opening");
		int moving = any_state(t, st, "opening", "closing");
		snprintf(l->title, sizeof(l->title), "%s", state_name(s->state));
		int pos = atoi(s->extra);
		if (!moving && pos > 0 && pos < 100)
			snprintf(l->sub, sizeof(l->sub), "%d%% open", pos);
		if (open) {
			l->bg = 0x1f4f72;
			l->face = 0x4fa3e0;
		}
		l->icon = is_curtain(i) ? (open ? I_CURTAINS : I_CURTAINS_CLOSED)
					: (open ? I_BLINDS_OPEN : I_BLINDS);
		break;
	}
	case K_CLIMATE: {
		char cur[16], target[16], action[24], hum[16] = "", tgt[16];
		field(s->extra, 0, cur, sizeof(cur));
		field(s->extra, 1, target, sizeof(target));
		field(s->extra, 2, action, sizeof(action));
		format_number(cur, DEG, l->title, sizeof(l->title));
		for (int e = 1; e < t->entity_count; e++)
			if (!strncmp(cfg.entities[t->entity[e]], "sensor.", 7) &&
			    !unavailable(&st[t->entity[e]]))
				format_number(st[t->entity[e]].state, st[t->entity[e]].unit, hum,
					      sizeof(hum));
		if (!*hum && s->humidity >= 0)
			snprintf(hum, sizeof(hum), "%d%%", s->humidity);
		format_number(target, DEG, tgt, sizeof(tgt));
		const char *what = strcmp(action, "None") && *action ? action : s->state;
		char w[32];
		snprintf(w, sizeof(w), "%s", state_name(what));
		w[0] = w[0] >= 'A' && w[0] <= 'Z' ? w[0] + 32 : w[0];
		snprintf(l->sub, sizeof(l->sub), "Set to %s" DOT "%s%s%s%s", tgt, w,
			 *hum ? DOT : "", hum, *hum ? " humidity" : "");
		if (!strcmp(action, "heating")) {
			l->bg = 0x6a2a18;
			l->face = 0xec7444;
		} else if (strcmp(s->state, "off")) {
			l->face = 0xb0564a;
		}
		break;
	}
	case K_MEDIA: {
		snprintf(l->title, sizeof(l->title), "%s", state_name(s->state));
		const char *slash = strstr(s->extra, " / ");
		if (slash && slash[3] && slash != s->extra)
			snprintf(l->sub, sizeof(l->sub), "%.*s" DASH "%s",
				 (int)(slash - s->extra), s->extra, slash + 3);
		else if (slash && slash != s->extra)
			snprintf(l->sub, sizeof(l->sub), "%.*s", (int)(slash - s->extra), s->extra);
		else if (slash)
			snprintf(l->sub, sizeof(l->sub), "%s", slash + 3);
		if (!l->sub[0] && s->source[0])
			snprintf(l->sub, sizeof(l->sub), "%s", s->source);
		if (!strcmp(s->state, "playing")) {
			l->bg = 0x144a35;
			l->face = 0x3dbb7f;
			l->icon = I_SPEAKER;
		}
		break;
	}
	case K_ACTION:
		snprintf(l->title, sizeof(l->title), "Run");
		break;
	case K_SENSOR:
		format_number(s->state, s->unit, l->title, sizeof(l->title));
		snprintf(l->sub, sizeof(l->sub), "%s", s->name);
		break;
	case K_AGENDA:
		break;
	}
}

static const char *tile_name(int i, const entity_state_t *st)
{
	const tile_cfg_t *t = &cfg.tiles[i];
	if (t->label[0])
		return t->label;
	return st[t->entity[0]].name[0] ? st[t->entity[0]].name : cfg.entities[t->entity[0]];
}

/* ---- rooms ------------------------------------------------------------------- */

static int cur_cat;                 /* the category the row shows */
static int room_sel[MAX_CATEGORIES]; /* the selected room in each */
static int dev_sel;                 /* the device chosen in the selected room */

static const room_t *room_at(int cat, int r)
{
	if (cat < 0 || cat >= dash.cat_count || r < 0 || r >= dash.cats[cat].room_count)
		return NULL;
	return &dash.rooms[dash.cats[cat].first_room + r];
}

static const room_t *cur_room(void)
{
	return room_at(cur_cat, room_sel[cur_cat]);
}

/* The room's device that matters most: the chosen one, else for music
 * the first one playing. */
static int room_device(const room_t *room, const entity_state_t *st, int chosen)
{
	if (chosen >= 0 && chosen < room->tile_count)
		return room->first_tile + chosen;
	for (int i = 0; i < room->tile_count; i++) {
		int t = room->first_tile + i;
		if (tile_kind(&cfg.tiles[t]) == K_MEDIA && !strcmp(st[cfg.tiles[t].entity[0]].state, "playing"))
			return t;
	}
	return room->first_tile;
}

static uint32_t cat_icon(int type, int on)
{
	switch (type) {
	case CAT_LIGHTS:  return on ? I_LIGHT_ON : I_LIGHT_OFF;
	case CAT_MUSIC:   return on ? I_SPEAKER : I_SPEAKER_OFF;
	case CAT_CLIMATE: return I_THERMOSTAT;
	case CAT_COVERS:  return on ? I_BLINDS_OPEN : I_BLINDS;
	}
	return I_TOGGLE;
}

/* A room as one tile: the first device's look when it has one, else a
 * count of what is on, open or playing. */
static void room_look(const room_t *room, const entity_state_t *st, look_t *l)
{
	int type = dash.cats[room->category].type;
	int main = room_device(room, st, -1);
	tile_look(main, st, l);
	if (room->tile_count == 1)
		return;
	int on = 0, known = 0;
	look_t first_on = {0};
	for (int i = 0; i < room->tile_count; i++) {
		look_t d;
		tile_look(room->first_tile + i, st, &d);
		if (st[cfg.tiles[room->first_tile + i].entity[0]].known)
			known++;
		if (d.face) {
			if (!on++)
				first_on = d;
		}
	}
	if (!known)
		return;
	if (on) {
		l->bg = first_on.bg;
		l->face = first_on.face;
	}
	l->icon = cat_icon(type, on > 0);
	switch (type) {
	case CAT_LIGHTS:
		if (!on)
			snprintf(l->title, sizeof(l->title), "All off");
		else if (on == room->tile_count)
			snprintf(l->title, sizeof(l->title), "All on");
		else
			snprintf(l->title, sizeof(l->title), "%d of %d on", on, room->tile_count);
		break;
	case CAT_COVERS:
		if (!on)
			snprintf(l->title, sizeof(l->title), "All closed");
		else if (on == room->tile_count)
			snprintf(l->title, sizeof(l->title), "All open");
		else
			snprintf(l->title, sizeof(l->title), "%d of %d open", on, room->tile_count);
		break;
	case CAT_MUSIC:
		if (on > 1)
			snprintf(l->title, sizeof(l->title), "%d speakers playing", on);
		break;
	default:
		break;
	}
}

/* ---- doing things ---------------------------------------------------------- */

#define VOLUME_STEP 5
static int volume_tile = -1, volume_wanted = -1, volume_hold;

static void json_escape(char *out, int len, const char *s)
{
	int n = 0;
	for (; *s && n < len - 2; s++) {
		if (*s == '"' || *s == '\\')
			out[n++] = '\\';
		if ((unsigned char)*s >= 0x20)
			out[n++] = *s;
	}
	out[n] = '\0';
}

static const char *tile_id(int tile)
{
	return cfg.entities[cfg.tiles[tile].entity[0]];
}

/* Called with lock held. */
static void set_volume(int tile, int v)
{
	entity_state_t *s = &shared[cfg.tiles[tile].entity[0]];
	if (v < 0) v = 0;
	if (v > 100) v = 100;
	char json[160];
	snprintf(json, sizeof(json), "{\"entity_id\":\"%s\",\"volume_level\":%.2f}",
		 tile_id(tile), v / 100.0);
	enqueue("media_player/volume_set", json);
	s->volume = v;
	volume_tile = tile;
	volume_wanted = v;
	volume_hold = 150;
}

static int shown_volume(int tile, const entity_state_t *s)
{
	if (volume_hold > 0 && volume_wanted >= 0 && volume_tile == tile)
		return volume_wanted;
	return s->volume < 0 ? 0 : s->volume;
}

/* Called with lock held. */
static void step_target(int tile, int dir)
{
	entity_state_t *s = &shared[cfg.tiles[tile].entity[0]];
	char cur[16], target[16], action[24], json[160];
	field(s->extra, 0, cur, sizeof(cur));
	field(s->extra, 1, target, sizeof(target));
	field(s->extra, 2, action, sizeof(action));
	char *end;
	float v = strtof(target, &end);
	if (end == target)
		return;
	float step = s->step > 0 ? s->step : 0.5f;
	v = roundf(v / step + dir) * step;
	if (s->max_temp > s->min_temp) {
		if (v < s->min_temp) v = s->min_temp;
		if (v > s->max_temp) v = s->max_temp;
	}
	snprintf(json, sizeof(json), "{\"entity_id\":\"%s\",\"temperature\":%.1f}", tile_id(tile), v);
	enqueue("climate/set_temperature", json);
	snprintf(s->extra, sizeof(s->extra), "%s/%.1f/%s", cur, v, action);
}

/* Switches a light, a switch or a cover the obvious way. Called with lock
 * held. Returns 1 when the device has its own buttons to go to instead. */
static int activate(int i)
{
	const tile_cfg_t *t = &cfg.tiles[i];
	char ids[320], json[384];
	entity_json(t, ids, sizeof(ids));
	snprintf(json, sizeof(json), "{\"entity_id\":%s}", ids);

	switch (tile_kind(t)) {
	case K_LIGHT:
	case K_TOGGLE: {
		int on = any_state(t, shared, "on", NULL);
		enqueue(on ? "homeassistant/turn_off" : "homeassistant/turn_on", json);
		for (int e = 0; e < t->entity_count; e++)
			if (!strcmp(shared[t->entity[e]].state, on ? "on" : "off"))
				strcpy(shared[t->entity[e]].state, on ? "off" : "on");
		return 0;
	}
	case K_COVER:
		if (any_state(t, shared, "opening", "closing"))
			enqueue("cover/stop_cover", json);
		else if (any_state(t, shared, "open", NULL))
			enqueue("cover/close_cover", json);
		else
			enqueue("cover/open_cover", json);
		return 0;
	case K_MEDIA:
	case K_CLIMATE:
		return 1;
	case K_ACTION: {
		char d[32], service[48];
		snprintf(service, sizeof(service), "%s/%s", domain_of(t->entity[0], d, sizeof(d)),
			 strstr(d, "button") ? "press" : "turn_on");
		enqueue(service, json);
		return 0;
	}
	default:
		return 0;
	}
}

/* The whole room at once: all lights off when any is on, else all on;
 * covers the same with open and closed. Called with lock held. Returns 1
 * when the room has buttons to go to instead. */
static int activate_room(const room_t *room)
{
	if (room->tile_count == 1)
		return activate(room->first_tile);
	int type = dash.cats[room->category].type;
	if (type != CAT_LIGHTS && type != CAT_COVERS)
		return 1;
	char ids[1200], json[1300];
	int n = 0, any_on = 0;
	for (int i = 0; i < room->tile_count; i++) {
		const tile_cfg_t *t = &cfg.tiles[room->first_tile + i];
		enum kind k = tile_kind(t);
		if (type == CAT_LIGHTS && k != K_LIGHT && k != K_TOGGLE)
			continue;
		if (type == CAT_COVERS && k != K_COVER)
			continue;
		any_on |= type == CAT_LIGHTS ? any_state(t, shared, "on", NULL)
					      : any_state(t, shared, "open", "opening");
		n += entity_list(t, ids + n, sizeof(ids) - n, n == 0);
		if (n >= (int)sizeof(ids))
			return 1;
	}
	if (!n)
		return 1;
	snprintf(json, sizeof(json), "{\"entity_id\":[%s]}", ids);
	if (type == CAT_LIGHTS) {
		enqueue(any_on ? "homeassistant/turn_off" : "homeassistant/turn_on", json);
		for (int i = 0; i < room->tile_count; i++) {
			const tile_cfg_t *t = &cfg.tiles[room->first_tile + i];
			for (int e = 0; e < t->entity_count; e++)
				if (!strcmp(shared[t->entity[e]].state, any_on ? "on" : "off"))
					strcpy(shared[t->entity[e]].state, any_on ? "off" : "on");
		}
	} else {
		enqueue(any_on ? "cover/close_cover" : "cover/open_cover", json);
	}
	return 0;
}

/* L1 / R1 on a device, called with lock held. */
static void adjust(int i, int dir)
{
	const tile_cfg_t *t = &cfg.tiles[i];
	entity_state_t *s = &shared[t->entity[0]];
	char json[384];

	switch (tile_kind(t)) {
	case K_LIGHT: {
		char ids[320];
		entity_json(t, ids, sizeof(ids));
		snprintf(json, sizeof(json), "{\"entity_id\":%s,\"brightness_step_pct\":%d}",
			 ids, dir * 10);
		enqueue("light/turn_on", json);
		break;
	}
	case K_CLIMATE:
		step_target(i, dir);
		break;
	case K_MEDIA:
		set_volume(i, shown_volume(i, s) + dir * VOLUME_STEP);
		break;
	default:
		break;
	}
}

/* ---- the buttons under a room ---------------------------------------------- */

enum { A_DEVICE, A_TOGGLE, A_DIM_DOWN, A_DIM_UP, A_OPEN, A_STOP, A_CLOSE, A_RUN,
       A_TEMP_DOWN, A_TEMP_UP, A_MODE, A_PRESET, A_PLAY, A_PREV, A_NEXT, A_VOL_DOWN,
       A_VOL_UP, A_SHUFFLE, A_REPEAT, A_GROUP, A_UNGROUP, A_FAV, A_SOURCE };

#define MAX_ACTS 64
#define ACT_ROWS 3
#define ACT_H 60
#define ACT_Y (DETAIL_Y + 140)
#define ACT_ROW_H (ACT_H + 16)

typedef struct {
	int kind, index, row;
	int active;     /* the current mode, preset or source; a device that is on */
	uint32_t icon;
	char label[48];
	int x, y, w;
} act_t;

static act_t acts[MAX_ACTS];
static int act_count, act_rows, act_tile = -1;

static int in_group(const entity_state_t *s, const char *id)
{
	for (int g = 0; g < s->group_count; g++)
		if (!strcmp(s->group[g], id))
			return 1;
	return 0;
}

/* The pills for room's device chips (when it has more than one) and then
 * for the chosen device. Rows wrap; act_rows says how many there are. */
static void build_acts(const room_t *room, const entity_state_t *st)
{
	act_count = 0;
	act_tile = -1;
	if (!room)
		return;
	static act_t list[MAX_ACTS];
	static int rows[MAX_ACTS];
	int n = 0, row = 0, brk = 0;
#define ADD(k, i, ic, lb, ac) do { if (n < MAX_ACTS) { \
		if (brk && n) row++; brk = 0; \
		list[n] = (act_t){ .kind = (k), .index = (i), .icon = (ic), .active = (ac) }; \
		snprintf(list[n].label, sizeof(list[n].label), "%s", (lb)); rows[n++] = row; } \
	} while (0)
#define BREAK() (brk = 1)

	if (room->tile_count > 1) {
		for (int d = 0; d < room->tile_count; d++) {
			look_t l;
			tile_look(room->first_tile + d, st, &l);
			ADD(A_DEVICE, d, l.icon, tile_name(room->first_tile + d, st), l.face != 0);
		}
		BREAK();
	}
	int tile = room->first_tile + (dev_sel < room->tile_count ? dev_sel : 0);
	act_tile = tile;
	const tile_cfg_t *t = &cfg.tiles[tile];
	const entity_state_t *s = &st[t->entity[0]];

	switch (tile_kind(t)) {
	case K_LIGHT:
		ADD(A_TOGGLE, 0, I_POWER, any_state(t, st, "on", NULL) ? "Turn off" : "Turn on", 0);
		ADD(A_DIM_DOWN, 0, I_MINUS, "Dimmer", 0);
		ADD(A_DIM_UP, 0, I_PLUS, "Brighter", 0);
		break;
	case K_TOGGLE:
		ADD(A_TOGGLE, 0, I_POWER,
		    any_state(t, st, "on", "unlocked") ? "Turn off" : "Turn on", 0);
		break;
	case K_COVER:
		ADD(A_OPEN, 0, I_UP, "Open", 0);
		ADD(A_STOP, 0, I_STOP, "Stop", 0);
		ADD(A_CLOSE, 0, I_DOWN, "Close", 0);
		break;
	case K_ACTION:
		ADD(A_RUN, 0, I_TAP, "Run", 0);
		break;
	case K_CLIMATE:
		ADD(A_TEMP_DOWN, 0, I_MINUS, "Cooler", 0);
		ADD(A_TEMP_UP, 0, I_PLUS, "Warmer", 0);
		BREAK();
		for (int m = 0; m < s->mode_count; m++)
			ADD(A_MODE, m, 0, state_name(s->modes[m]), !strcmp(s->state, s->modes[m]));
		BREAK();
		for (int p = 0; p < s->preset_count; p++)
			ADD(A_PRESET, p, 0, state_name(s->presets[p]), !strcmp(s->preset, s->presets[p]));
		break;
	case K_MEDIA: {
		int playing = !strcmp(s->state, "playing");
		ADD(A_PLAY, 0, playing ? I_PAUSE : I_PLAY, playing ? "Pause" : "Play", 0);
		ADD(A_PREV, 0, I_PREV, "", 0);
		ADD(A_NEXT, 0, I_NEXT, "", 0);
		ADD(A_VOL_DOWN, 0, I_VOL_DOWN, "", 0);
		ADD(A_VOL_UP, 0, I_VOL_UP, "", 0);
		if (s->shuffle >= 0)
			ADD(A_SHUFFLE, 0, s->shuffle ? I_SHUFFLE : I_SHUFFLE_OFF, "Shuffle", s->shuffle);
		if (s->repeat[0]) {
			int one = !strcmp(s->repeat, "one"), all = !strcmp(s->repeat, "all");
			ADD(A_REPEAT, 0, one ? I_REPEAT_ONE : all ? I_REPEAT : I_REPEAT_OFF,
			    one ? "Repeat one" : all ? "Repeat all" : "Repeat", one || all);
		}
		/* Every other speaker of the dashboard, to group with this one. */
		BREAK();
		const char *me = cfg.entities[t->entity[0]];
		int grouped = s->group_count > 1;
		for (int o = 0; o < cfg.tile_count; o++) {
			if (o == tile || tile_kind(&cfg.tiles[o]) != K_MEDIA)
				continue;
			const char *id = tile_id(o);
			if (!s->group_count && !st[cfg.tiles[o].entity[0]].group_count)
				continue; /* not a speaker that groups */
			int with = in_group(s, id);
			ADD(A_GROUP, o, with ? I_CHECK : I_ADD, tile_name(o, st), with);
		}
		if (grouped)
			ADD(A_UNGROUP, 0, I_UNGROUP, "Leave group", 0);
		(void)me;
		BREAK();
		for (int f = 0; f < cfg.favorite_count; f++)
			ADD(A_FAV, f, I_STAR, cfg.favorites[f].name, 0);
		BREAK();
		for (int r = 0; r < s->source_count; r++)
			ADD(A_SOURCE, r, I_RADIO, s->sources[r], !strcmp(s->source, s->sources[r]));
		break;
	}
	default:
		break;
	}
#undef ADD
#undef BREAK

	/* Left to right, wrapping onto a new row where a row is full. */
	int x = MARGIN, cur = -1, vrow = -1;
	const int maxx = CARD_X - 40;
	for (int i = 0; i < n; i++) {
		act_t a = list[i];
		int tw = a.label[0] ? gfx_text_width(F_REGULAR, 26, a.label) : 0;
		a.w = a.label[0] ? tw + (a.icon ? 34 + 14 : 0) + 56 : 34 + 52;
		if (a.w > 380)
			a.w = 380;
		if (rows[i] != cur || x + a.w > maxx) {
			cur = rows[i];
			vrow++;
			x = MARGIN;
		}
		a.x = x;
		a.row = vrow;
		a.y = ACT_Y + vrow * ACT_ROW_H;
		acts[act_count++] = a;
		x += a.w + 14;
	}
	act_rows = vrow + 1;
}

/* Called with lock held. */
static void run_act(const act_t *a)
{
	const room_t *room = cur_room();
	if (!room)
		return;
	if (a->kind == A_DEVICE) {
		dev_sel = a->index;
		return;
	}
	int tile = act_tile;
	if (tile < 0)
		return;
	entity_state_t *s = &shared[cfg.tiles[tile].entity[0]];
	const char *id = tile_id(tile);
	char json[384], name[96], ids[320];
	entity_json(&cfg.tiles[tile], ids, sizeof(ids));

	switch (a->kind) {
	case A_TOGGLE:
	case A_RUN:
		activate(tile);
		break;
	case A_DIM_DOWN: adjust(tile, -1); break;
	case A_DIM_UP:   adjust(tile, 1); break;
	case A_OPEN:
	case A_STOP:
	case A_CLOSE:
		snprintf(json, sizeof(json), "{\"entity_id\":%s}", ids);
		enqueue(a->kind == A_OPEN ? "cover/open_cover" :
			a->kind == A_STOP ? "cover/stop_cover" : "cover/close_cover", json);
		break;
	case A_TEMP_DOWN: step_target(tile, -1); break;
	case A_TEMP_UP:   step_target(tile, 1); break;
	case A_MODE:
		if (a->index >= s->mode_count)
			break;
		json_escape(name, sizeof(name), s->modes[a->index]);
		snprintf(json, sizeof(json), "{\"entity_id\":\"%s\",\"hvac_mode\":\"%s\"}", id, name);
		enqueue("climate/set_hvac_mode", json);
		strcpy(s->state, s->modes[a->index]);
		break;
	case A_PRESET:
		if (a->index >= s->preset_count)
			break;
		json_escape(name, sizeof(name), s->presets[a->index]);
		snprintf(json, sizeof(json), "{\"entity_id\":\"%s\",\"preset_mode\":\"%s\"}", id, name);
		enqueue("climate/set_preset_mode", json);
		strcpy(s->preset, s->presets[a->index]);
		break;
	case A_PLAY:
		snprintf(json, sizeof(json), "{\"entity_id\":\"%s\"}", id);
		enqueue("media_player/media_play_pause", json);
		strcpy(s->state, strcmp(s->state, "playing") ? "playing" : "paused");
		break;
	case A_PREV:
	case A_NEXT:
		snprintf(json, sizeof(json), "{\"entity_id\":\"%s\"}", id);
		enqueue(a->kind == A_NEXT ? "media_player/media_next_track"
					  : "media_player/media_previous_track", json);
		break;
	case A_VOL_DOWN:
	case A_VOL_UP:
		set_volume(tile, shown_volume(tile, s) + (a->kind == A_VOL_UP ? 1 : -1) * VOLUME_STEP);
		break;
	case A_SHUFFLE:
		snprintf(json, sizeof(json), "{\"entity_id\":\"%s\",\"shuffle\":%s}", id,
			 s->shuffle ? "false" : "true");
		enqueue("media_player/shuffle_set", json);
		s->shuffle = !s->shuffle;
		break;
	case A_REPEAT: {
		const char *next = !strcmp(s->repeat, "off") ? "all" :
				   !strcmp(s->repeat, "all") ? "one" : "off";
		snprintf(json, sizeof(json), "{\"entity_id\":\"%s\",\"repeat\":\"%s\"}", id, next);
		enqueue("media_player/repeat_set", json);
		snprintf(s->repeat, sizeof(s->repeat), "%s", next);
		break;
	}
	case A_GROUP: {
		const char *other = tile_id(a->index);
		if (in_group(s, other)) {
			snprintf(json, sizeof(json), "{\"entity_id\":\"%s\"}", other);
			enqueue("media_player/unjoin", json);
			for (int g = 0; g < s->group_count; g++)
				if (!strcmp(s->group[g], other)) {
					memmove(s->group[g], s->group[g + 1],
						sizeof(s->group[0]) * (s->group_count - g - 1));
					s->group_count--;
					break;
				}
		} else {
			snprintf(json, sizeof(json),
				 "{\"entity_id\":\"%s\",\"group_members\":[\"%s\"]}", id, other);
			enqueue("media_player/join", json);
			if (!s->group_count) {
				snprintf(s->group[0], sizeof(s->group[0]), "%s", id);
				s->group_count = 1;
			}
			if (s->group_count < MAX_GROUP)
				snprintf(s->group[s->group_count++], sizeof(s->group[0]), "%s", other);
		}
		break;
	}
	case A_UNGROUP:
		snprintf(json, sizeof(json), "{\"entity_id\":\"%s\"}", id);
		enqueue("media_player/unjoin", json);
		snprintf(s->group[0], sizeof(s->group[0]), "%s", id);
		s->group_count = 1;
		break;
	case A_FAV: {
		const favorite_cfg_t *f = &cfg.favorites[a->index];
		snprintf(json, sizeof(json),
			 "{\"entity_id\":\"%s\",\"media_content_id\":\"%s\","
			 "\"media_content_type\":\"%s\",\"enqueue\":\"replace\"}",
			 id, f->content_id, f->content_type);
		enqueue("media_player/play_media", json);
		strcpy(s->state, "playing");
		snprintf(s->extra, sizeof(s->extra), "%s / ", f->name);
		s->source[0] = '\0';
		break;
	}
	case A_SOURCE:
		if (a->index >= s->source_count)
			break;
		json_escape(name, sizeof(name), s->sources[a->index]);
		snprintf(json, sizeof(json), "{\"entity_id\":\"%s\",\"source\":\"%s\"}", id, name);
		enqueue("media_player/select_source", json);
		strcpy(s->state, "playing");
		strcpy(s->source, s->sources[a->index]);
		break;
	}
}

/* ---- the bar at the top ---------------------------------------------------- */

enum { B_WEATHER, B_CATEGORY, B_AGENDA, B_RELOAD };
typedef struct { int what, cat; uint32_t icon; const char *label; } bar_item_t;
static bar_item_t bar[MAX_CATEGORIES + 3];
static int bar_count;

static uint32_t cat_bar_icon(int type)
{
	switch (type) {
	case CAT_LIGHTS:  return I_LIGHTS;
	case CAT_MUSIC:   return I_MUSIC;
	case CAT_CLIMATE: return I_THERMOSTAT;
	case CAT_COVERS:  return I_SHUTTER;
	}
	return I_TOGGLE;
}

static void build_bar(void)
{
	bar_count = 0;
	if (cfg.weather >= 0)
		bar[bar_count++] = (bar_item_t){ B_WEATHER, -1, 0, "Weather" };
	for (int c = 0; c < dash.cat_count; c++)
		bar[bar_count++] = (bar_item_t){ B_CATEGORY, c, cat_bar_icon(dash.cats[c].type),
						 dash.cats[c].name };
	if (cfg.calendar_count || cfg.agenda_demo)
		bar[bar_count++] = (bar_item_t){ B_AGENDA, -1, I_CALENDAR, "Agenda" };
	bar[bar_count++] = (bar_item_t){ B_RELOAD, -1, I_SYNC, "Reload" };
}

static int bar_index_of_cat(int cat)
{
	for (int i = 0; i < bar_count; i++)
		if (bar[i].what == B_CATEGORY && bar[i].cat == cat)
			return i;
	return 0;
}

/* ---- drawing ----------------------------------------------------------------- */

#define WHITE 0xffffff

static const char *days_en[] = { "Sunday", "Monday", "Tuesday", "Wednesday",
				 "Thursday", "Friday", "Saturday" };
static const char *months_en[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun",
				   "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };

static uint32_t bg_now = 0x163d7a;

/* The art slot for a speaker tile, or NULL. */
static art_t *art_of(int tile)
{
	if (tile < 0)
		return NULL;
	for (int i = 0; i < art_count; i++)
		if (arts[i].entity == cfg.tiles[tile].entity[0])
			return &arts[i];
	return NULL;
}

/* The cover to show for a speaker, once it has loaded. */
static const gfx_image_t *cover_of(int tile)
{
	art_t *a = art_of(tile);
	return a && a->img.px ? &a->img : NULL;
}

/* The gradient, maybe a blurred cover over it, and three slow ribbons. */
static void draw_background(uint32_t base, float t, const gfx_image_t *blur, int blur_alpha,
			    float dim)
{
	gfx_clear(gfx_scale(base, 1.35f * dim), gfx_scale(base, 0.42f * dim));
	if (blur && blur_alpha > 0)
		gfx_image(blur, -60, -60, SCREEN_W + 120, SCREEN_H + 120, blur_alpha);
	static const struct { float y, amp, k, speed, thick, alpha; } waves[] = {
		{ 600, 70, 0.0021f, 0.23f, 120, 16 },
		{ 640, 95, 0.0016f, -0.17f, 70, 12 },
		{ 560, 50, 0.0030f, 0.31f, 34, 14 },
	};
	/* Kept until the frame is drawn, which is before the next call. */
	static float top[3][SCREEN_W], bottom[3][SCREEN_W];
	for (int w = 0; w < 3; w++) {
		for (int x = 0; x < SCREEN_W; x++) {
			float yc = waves[w].y +
				   waves[w].amp * sinf(x * waves[w].k + t * waves[w].speed + w * 1.7f) +
				   24 * sinf(x * 0.0047f - t * 0.11f + w);
			float th = waves[w].thick * (0.7f + 0.3f * sinf(x * 0.0012f + t * 0.2f + w * 2));
			top[w][x] = yc - th / 2;
			bottom[w][x] = yc + th / 2;
		}
		gfx_ribbon(top[w], bottom[w], 1.2f, WHITE, (int)(waves[w].alpha * dim),
			   (int)(waves[w].alpha * 3 * dim));
	}
}

/* Draws what was recorded and shows it. */
static double flush_ms;
static void show_frame(void)
{
	struct timespec a, b;
	clock_gettime(CLOCK_MONOTONIC, &a);
	uint32_t *out = plat_frame();
	gfx_flush(out);
	clock_gettime(CLOCK_MONOTONIC, &b);
	flush_ms = (b.tv_sec - a.tv_sec) * 1000.0 + (b.tv_nsec - a.tv_nsec) / 1e6;
	plat_present();
}

static void weather_line(char *detail, int len)
{
	int n = 0;
	detail[0] = '\0';
	if (cfg.weather_max >= 0 && !unavailable(&view[cfg.weather_max]))
		n += snprintf(detail + n, len - n, "high %.0f" DEG, atof(view[cfg.weather_max].state));
	if (cfg.weather_rain >= 0 && !unavailable(&view[cfg.weather_rain]) &&
	    view[cfg.weather_rain].extra[0])
		snprintf(detail + n, len - n, "%srain at %s", n ? DOT : "",
			 view[cfg.weather_rain].extra);
}

static void draw_top(int bar_sel, int in_bar)
{
	char buf[96];

	/* Left: the weather, itself a bar item. */
	if (cfg.weather >= 0 && !unavailable(&view[cfg.weather])) {
		const entity_state_t *w = &view[cfg.weather];
		int sel = in_bar && bar[bar_sel].what == B_WEATHER;
		if (sel)
			gfx_rrect_ring(MARGIN - 22, 36, 440, 108, 12, 3, WHITE, 255);
		gfx_icon(weather_icon(w->state), 56, MARGIN + 28, 90, WHITE, 255);
		snprintf(buf, sizeof(buf), "%.0f" DEG, atof(w->extra));
		int tw = gfx_text(F_LIGHT, 52, MARGIN + 72, 56, buf, WHITE, 255, 0);
		int tx = MARGIN + 72 + tw + 22;
		gfx_text(F_REGULAR, 26, tx, 60, weather_name(w->state), WHITE, 235, 300);
		char detail[64];
		weather_line(detail, sizeof(detail));
		gfx_text(F_REGULAR, 22, tx, 94, detail, WHITE, 170, 300);
	}

	/* Middle: the categories, agenda and reload. */
	int items = 0;
	for (int i = 0; i < bar_count; i++)
		items += bar[i].what != B_WEATHER;
	int bx = SCREEN_W / 2 - (items - 1) * 112 / 2;
	for (int i = 0; i < bar_count; i++) {
		if (bar[i].what == B_WEATHER)
			continue;
		int sel = in_bar && i == bar_sel;
		int current = bar[i].what == B_CATEGORY && bar[i].cat == cur_cat;
		if (sel) {
			gfx_rrect(bx - 44, 46, 88, 88, 10, WHITE, 255);
			gfx_icon(bar[i].icon, 48, bx, 90, gfx_scale(bg_now, 0.9f), 255);
		} else {
			gfx_icon(bar[i].icon, 44, bx, 90, WHITE, current ? 255 : in_bar ? 200 : 130);
		}
		if (sel || (current && !in_bar)) {
			int lw = gfx_text_width(F_REGULAR, 22, bar[i].label);
			gfx_text(F_REGULAR, 22, bx - lw / 2, 146, bar[i].label, WHITE, sel ? 255 : 200, 0);
		}
		bx += 112;
	}

	/* Right: the clock, the date and the connection. */
	time_t now = ha_now();
	struct tm *tm = localtime(&now);
	snprintf(buf, sizeof(buf), "%d:%02d", tm->tm_hour, tm->tm_min);
	int cw = gfx_text_width(F_LIGHT, 52, buf);
	gfx_text(F_LIGHT, 52, RIGHT - cw, 56, buf, WHITE, 255, 0);
	snprintf(buf, sizeof(buf), "%s %d %s", days_en[tm->tm_wday], tm->tm_mday,
		 months_en[tm->tm_mon]);
	int dw = gfx_text_width(F_REGULAR, 22, buf);
	gfx_text(F_REGULAR, 22, RIGHT - dw, 122, buf, WHITE, 180, 0);

	char status[64];
	int ok, live;
	pthread_mutex_lock(&lock);
	snprintf(status, sizeof(status), "%s", net_status);
	ok = net_ok;
	live = ws_live;
	pthread_mutex_unlock(&lock);
	/* Green: live; amber: polling without the websocket; red: no HA. */
	gfx_circle(RIGHT - cw - 24, 90, 7, !ok ? 0xff6b5e : live ? 0x5be08f : 0xf2b84b, 255);
	if (!ok) {
		int sw = gfx_text_width(F_REGULAR, 22, status);
		if (sw > 520)
			sw = 520;
		gfx_text(F_REGULAR, 22, RIGHT - sw, 154, status, 0xffb4ab, 255, 520);
	}
}

static float fsel[MAX_ROOMS];  /* 0..1: how far each room tile has grown */
static float scroll;

static void draw_tile(float x, float s, const look_t *l, const gfx_image_t *cover,
		      int focused, int alpha)
{
	float y = ROW_BOTTOM - s;
	if (cover) {
		gfx_image(cover, x, y, s, s, alpha);
	} else {
		if (l->face)
			gfx_rrect(x, y, s, s, 6, l->face, alpha);
		else
			gfx_rrect(x, y, s, s, 6, WHITE, 40 * alpha / 255);
		gfx_icon(l->icon, (int)(s * 0.46f), x + s / 2, y + s / 2, WHITE,
			 (l->face ? 255 : 210) * alpha / 255);
	}
	if (focused)
		gfx_rrect_ring(x - 9, y - 9, s + 18, s + 18, 12, 4, WHITE, alpha);
}

/* A category switch: the new row slides in from the side it came from,
 * one tile after the other. cat_anim runs from 0 up past 1. */
#define CAT_SLIDE 240
#define CAT_STAGGER 0.08f
static float cat_anim = 4;
static int cat_dir = 1;

/* How far tile n (counted from the first one on screen) is in, 0..1. */
static float cat_in(int n)
{
	float p = cat_anim - n * CAT_STAGGER;
	if (p <= 0)
		return 0;
	if (p >= 1)
		return 1;
	float q = 1 - p;
	return 1 - q * q * q;
}

/* A playing speaker's cover for a music room, else NULL. */
static const gfx_image_t *room_cover(const room_t *room, int chosen)
{
	if (dash.cats[room->category].type != CAT_MUSIC)
		return NULL;
	int t = room_device(room, view, chosen);
	if (tile_kind(&cfg.tiles[t]) != K_MEDIA)
		return NULL;
	const entity_state_t *s = &view[cfg.tiles[t].entity[0]];
	if (strcmp(s->state, "playing") && strcmp(s->state, "paused"))
		return NULL;
	return cover_of(t);
}

static void draw_row(int row_focus)
{
	if (cur_cat >= dash.cat_count) {
		gfx_text(F_LIGHT, 46, MARGIN, ROW_BOTTOM - 140, "No rooms yet", WHITE, 200, 0);
		gfx_text(F_REGULAR, 26, MARGIN, ROW_BOTTOM - 70,
			 "Add categories to ps4-dashboard.yaml on Home Assistant.", WHITE, 160, 0);
		return;
	}
	const category_t *c = &dash.cats[cur_cat];
	int sel = room_sel[cur_cat];
	/* Lay out at the animated sizes; then scroll so sel sits at MARGIN. */
	float xs[MAX_ROOMS], ss[MAX_ROOMS], x = 0;
	for (int i = 0; i < c->room_count; i++) {
		float target = i == sel ? 1 : 0;
		fsel[i] += (target - fsel[i]) * 0.22f;
		float e = fsel[i] * fsel[i] * (3 - 2 * fsel[i]);
		ss[i] = TILE_S + (TILE_L - TILE_S) * e;
		xs[i] = x;
		int lw = gfx_text_width(F_LIGHT, 46, room_at(cur_cat, i)->name);
		if (lw > 520)
			lw = 520;
		x += ss[i] + TILE_GAP + e * (lw + 70);
	}
	float want = MARGIN - xs[sel];
	scroll += (want - scroll) * 0.2f;
	if (fabsf(want - scroll) < 0.5f)
		scroll = want;

	for (int i = 0; i < c->room_count; i++) {
		float tx = xs[i] + scroll;
		if (tx > SCREEN_W || tx + ss[i] < -40)
			continue;
		const room_t *room = room_at(cur_cat, i);
		look_t l;
		room_look(room, view, &l);
		float in = cat_in(i - sel > 0 ? i - sel : 0);
		if (in <= 0)
			continue;
		tx += cat_dir * (1 - in) * CAT_SLIDE;
		int ta = (int)(255 * in);
		draw_tile(tx, ss[i], &l, room_cover(room, -1), i == sel && row_focus, ta);
		float e = fsel[i];
		if (e > 0.02f) {
			int a = (int)(255 * e * in);
			int lx = (int)(tx + ss[i] + 34);
			gfx_text(F_LIGHT, 46, lx, ROW_BOTTOM - 136, room->name, WHITE, a, 520);
			gfx_text(F_REGULAR, 26, lx, ROW_BOTTOM - 70, l.title, WHITE, a * 3 / 4, 520);
		}
	}
}

static void draw_pill(const act_t *a, int y, int sel, int alpha)
{
	uint32_t fg = sel ? gfx_scale(bg_now, 0.8f) : WHITE;
	if (sel)
		gfx_rrect(a->x, y, a->w, ACT_H, 8, WHITE, alpha);
	else
		gfx_rrect(a->x, y, a->w, ACT_H, 8, WHITE, alpha * 46 / 255);
	if (a->active)
		gfx_rrect_ring(a->x, y, a->w, ACT_H, 8, 3, sel ? gfx_scale(bg_now, 1.6f) : WHITE,
			       alpha);
	if (!a->label[0]) {
		gfx_icon(a->icon, 34, a->x + a->w / 2, y + ACT_H / 2, fg, alpha);
		return;
	}
	int x = a->x + 28;
	if (a->icon) {
		gfx_icon(a->icon, 34, x + 17, y + ACT_H / 2, fg, alpha);
		x += 34 + 14;
	}
	gfx_text(F_REGULAR, 26, x, y + (ACT_H - 31) / 2, a->label, fg, alpha, a->x + a->w - 28 - x);
}

/* ---- the agenda -------------------------------------------------------------- */

static int event_on_day(const calendar_event_t *e, const char *day)
{
	char start[11], end[11];
	snprintf(start, sizeof(start), "%.10s", e->start);
	snprintf(end, sizeof(end), "%.10s", e->end[0] ? e->end : e->start);
	if (strlen(e->start) == 10) /* all day: end date is exclusive */
		return strcmp(start, day) <= 0 && (strcmp(day, end) < 0 || !strcmp(start, end));
	return strcmp(start, day) <= 0 && strcmp(day, end) <= 0;
}

static int event_before(const calendar_event_t *a, const calendar_event_t *b)
{
	int a_all = strlen(a->start) == 10, b_all = strlen(b->start) == 10;
	if (a_all != b_all)
		return a_all;
	return strcmp(a->start, b->start) < 0;
}

/* The events on day, all-day first, without the duplicates two shared
 * calendars give. With after set, only timed events from that "HH:MM". */
static int day_events(const char *day, const char *after, int *idx, int max)
{
	int n = 0;
	for (int i = 0; i < view_agenda_count && n < max; i++) {
		const calendar_event_t *e = &view_agenda[i];
		if (!event_on_day(e, day))
			continue;
		int timed = strlen(e->start) > 10 && !strncmp(e->start, day, 10);
		if (after && timed && strncmp(e->start + 11, after, 5) < 0)
			continue;
		int dup = 0;
		for (int j = 0; j < n; j++)
			if (!strcmp(view_agenda[idx[j]].summary, e->summary) &&
			    !strcmp(view_agenda[idx[j]].start, e->start))
				dup = 1;
		if (dup)
			continue;
		int k = n++;
		while (k > 0 && event_before(e, &view_agenda[idx[k - 1]])) {
			idx[k] = idx[k - 1];
			k--;
		}
		idx[k] = i;
	}
	return n;
}

/* One event: a calendar-coloured bar, the time and the summary. */
static int draw_event(const calendar_event_t *e, const char *day, int x, int y, int w, int alpha,
		      int with_end)
{
	uint32_t color = cfg.calendar_count ? cfg.calendars[e->calendar].color : 0x5aa9ff;
	gfx_rrect(x, y + 4, 6, 34, 3, color, alpha);
	char tbuf[24];
	int timed = strlen(e->start) > 10 && !strncmp(e->start, day, 10);
	if (timed && with_end && strlen(e->end) > 10 && !strncmp(e->end, day, 10))
		snprintf(tbuf, sizeof(tbuf), "%.5s\xe2\x80\x93%.5s", e->start + 11, e->end + 11);
	else if (timed)
		snprintf(tbuf, sizeof(tbuf), "%.5s", e->start + 11);
	else
		snprintf(tbuf, sizeof(tbuf), "All day");
	int tw = gfx_text(F_SEMIBOLD, 24, x + 20, y + 5, tbuf, WHITE, alpha, 0);
	int col = with_end ? 140 : 84;
	int sx = x + 20 + (tw > col ? tw + 12 : col);
	gfx_text(F_REGULAR, 24, sx, y + 5, e->summary, WHITE, alpha * 9 / 10, x + w - sx);
	return 46;
}

static void day_of(int offset, char *day, char *label, int len)
{
	struct tm base = {0};
	sscanf(view_agenda_start, "%d-%d-%d", &base.tm_year, &base.tm_mon, &base.tm_mday);
	base.tm_year -= 1900;
	base.tm_mon -= 1;
	base.tm_hour = 12;
	base.tm_mday += offset;
	mktime(&base);
	strftime(day, 11, "%Y-%m-%d", &base);
	if (offset == 0)
		snprintf(label, len, "Today");
	else if (offset == 1)
		snprintf(label, len, "Tomorrow");
	else
		snprintf(label, len, "%s %d %s", days_en[base.tm_wday], base.tm_mday,
			 months_en[base.tm_mon]);
}

/* Columns of days from first, n of them, height tall. */
static void draw_days(int first, int n, int y, int height, int alpha)
{
	int gap = 24, cw = (RIGHT - MARGIN - gap * (n - 1)) / n;
	int per = (height - 96) / 46;
	for (int d = 0; d < n; d++) {
		int x = MARGIN + d * (cw + gap);
		gfx_rrect(x, y, cw, height, 10, 0x000000, alpha * 60 / 255);
		char day[11], label[48];
		day_of(first + d, day, label, sizeof(label));
		gfx_text(F_LIGHT, 36, x + 28, y + 22, label, WHITE, alpha, cw - 56);
		int idx[MAX_EVENTS];
		int count = day_events(day, NULL, idx, MAX_EVENTS);
		int ey = y + 86, shown = count > per ? per - 1 : count;
		if (!count)
			gfx_text(F_REGULAR, 24, x + 28, ey + 5, "Nothing planned", WHITE, alpha * 6 / 10, 0);
		for (int j = 0; j < shown; j++)
			ey += draw_event(&view_agenda[idx[j]], day, x + 28, ey, cw - 56, alpha, n > 3 ? 0 : 1);
		if (shown < count) {
			char more[32];
			snprintf(more, sizeof(more), "+%d more", count - shown);
			gfx_text(F_REGULAR, 22, x + 48, ey + 6, more, WHITE, alpha * 6 / 10, 0);
		}
	}
}

/* The card on the right: what is left of today. */
static void draw_today_card(int alpha)
{
	if (!cfg.calendar_count && !cfg.agenda_demo)
		return;
	int x = CARD_X, y = DETAIL_Y, w = RIGHT - CARD_X;
	gfx_rrect(x, y, w, CARD_H, 10, 0x000000, alpha * 60 / 255);
	gfx_text(F_SEMIBOLD, 24, x + 28, y + 24, "Today", WHITE, alpha * 8 / 10, 0);
	if (!view_agenda_start[0])
		return;
	time_t now = ha_now();
	char hhmm[6], day[11];
	strftime(hhmm, sizeof(hhmm), "%H:%M", localtime(&now));
	snprintf(day, sizeof(day), "%s", view_agenda_start);
	int idx[MAX_EVENTS];
	int n = day_events(day, hhmm, idx, MAX_EVENTS);
	int ey = y + 72;
	if (!n)
		gfx_text(F_REGULAR, 24, x + 28, ey + 5, "Nothing else today", WHITE, alpha * 6 / 10, 0);
	for (int j = 0; j < n && j < 5; j++)
		ey += draw_event(&view_agenda[idx[j]], day, x + 28, ey, w - 56, alpha, 0);
}

static void mmss(int s, char *out, int len)
{
	if (s < 0) s = 0;
	if (s >= 3600)
		snprintf(out, len, "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
	else
		snprintf(out, len, "%d:%02d", s / 60, s % 60);
}

static int media_position(const entity_state_t *s)
{
	if (s->position < 0)
		return -1;
	int p = s->position;
	if (!strcmp(s->state, "playing"))
		p += (int)(ha_now() - s->position_at);
	if (s->duration > 0 && p > s->duration)
		p = s->duration;
	return p;
}

/* The card on the right for a speaker: cover, song, progress, volume. */
static void draw_music_card(int tile, int alpha)
{
	const entity_state_t *s = &view[cfg.tiles[tile].entity[0]];
	int x = CARD_X, y = DETAIL_Y, w = RIGHT - CARD_X;
	gfx_rrect(x, y, w, CARD_H, 10, 0x000000, alpha * 60 / 255);
	const gfx_image_t *cover = cover_of(tile);
	int side = 196;
	if (cover)
		gfx_image(cover, x + 24, y + 24, side, side, alpha);
	else {
		gfx_rrect(x + 24, y + 24, side, side, 6, WHITE, alpha * 30 / 255);
		gfx_icon(I_MUSIC, 80, x + 24 + side / 2, y + 24 + side / 2, WHITE, alpha * 6 / 10);
	}
	/* Beside the cover: the volume. */
	int vx = x + 24 + side + 22, vw = x + w - 24 - vx;
	char buf[96];
	int v = shown_volume(tile, s);
	gfx_text(F_REGULAR, 20, vx, y + 30, "Volume", WHITE, alpha * 6 / 10, 0);
	snprintf(buf, sizeof(buf), "%d%%", v);
	gfx_text(F_LIGHT, 52, vx, y + 54, buf, WHITE, alpha, 0);
	gfx_rrect(vx, y + 132, vw, 6, 3, WHITE, alpha * 50 / 255);
	gfx_rrect(vx, y + 132, vw * v / 100.0f, 6, 3, WHITE, alpha);
	if (s->group_count > 1) {
		snprintf(buf, sizeof(buf), "%d speakers", s->group_count);
		gfx_icon(I_SPEAKERS, 24, vx + 12, y + 178, WHITE, alpha * 7 / 10);
		gfx_text(F_REGULAR, 20, vx + 32, y + 166, buf, WHITE, alpha * 7 / 10, vw - 32);
	}

	char title[64] = "", artist[64] = "";
	const char *slash = strstr(s->extra, " / ");
	if (slash) {
		snprintf(title, sizeof(title), "%.*s", (int)(slash - s->extra), s->extra);
		snprintf(artist, sizeof(artist), "%s", slash + 3);
	}
	if (!title[0])
		snprintf(title, sizeof(title), "%s", s->source[0] ? s->source : state_name(s->state));
	int pos = media_position(s), bar = pos >= 0 && s->duration > 0;
	int ty = bar ? y + 228 : y + 240;
	gfx_text(F_SEMIBOLD, 26, x + 24, ty, title, WHITE, alpha, w - 48);
	gfx_text(F_REGULAR, 22, x + 24, ty + 34, artist[0] ? artist : s->album, WHITE,
		 alpha * 7 / 10, w - 48);
	if (bar) {
		/* The times either side of the bar. */
		char a[16], b[16];
		mmss(pos, a, sizeof(a));
		mmss(s->duration, b, sizeof(b));
		int aw = gfx_text_width(F_REGULAR, 18, a), bwid = gfx_text_width(F_REGULAR, 18, b);
		int by = y + CARD_H - 26, bx = x + 24 + aw + 14, bw = w - 48 - aw - bwid - 28;
		gfx_text(F_REGULAR, 18, x + 24, by - 12, a, WHITE, alpha * 6 / 10, 0);
		gfx_text(F_REGULAR, 18, x + w - 24 - bwid, by - 12, b, WHITE, alpha * 6 / 10, 0);
		gfx_rrect(bx, by, bw, 5, 2.5f, WHITE, alpha * 50 / 255);
		gfx_rrect(bx, by, bw * pos / (float)s->duration, 5, 2.5f, WHITE, alpha);
	}
}

static int act_scroll; /* the first act row shown */

static void draw_detail(int act_sel, int in_acts, int alpha)
{
	const room_t *room = cur_room();
	if (!room) {
		draw_today_card(alpha);
		return;
	}
	look_t l;
	room_look(room, view, &l);
	char sub[160];
	snprintf(sub, sizeof(sub), "%s", l.sub);
	/* With more devices, the chosen one's state under the room's. */
	if (room->tile_count > 1 && act_tile >= 0) {
		look_t d;
		tile_look(act_tile, view, &d);
		snprintf(sub, sizeof(sub), "%s: %s%s%s", tile_name(act_tile, view), d.title,
			 d.sub[0] ? DOT : "", d.sub);
	}
	gfx_text(F_LIGHT, 64, MARGIN, DETAIL_Y - 8, l.title, WHITE, alpha, CARD_X - MARGIN - 40);
	if (sub[0])
		gfx_text(F_REGULAR, 28, MARGIN, DETAIL_Y + 78, sub, WHITE, alpha * 8 / 10,
			 CARD_X - MARGIN - 40);

	/* The rows of pills, scrolled so the selected one shows. */
	if (in_acts && act_sel < act_count) {
		int r = acts[act_sel].row;
		if (r < act_scroll)
			act_scroll = r;
		if (r >= act_scroll + ACT_ROWS)
			act_scroll = r - ACT_ROWS + 1;
	} else {
		act_scroll = 0;
	}
	for (int i = 0; i < act_count; i++) {
		int r = acts[i].row - act_scroll;
		if (r < 0 || r >= ACT_ROWS)
			continue;
		draw_pill(&acts[i], ACT_Y + r * ACT_ROW_H, in_acts && i == act_sel, alpha);
	}
	if (act_scroll + ACT_ROWS < act_rows)
		gfx_icon(I_DOWN, 30, MARGIN - 50, ACT_Y + (ACT_ROWS - 1) * ACT_ROW_H + ACT_H / 2,
			 WHITE, alpha * 6 / 10);
	if (act_scroll > 0)
		gfx_icon(I_UP, 30, MARGIN - 50, ACT_Y + ACT_H / 2, WHITE, alpha * 6 / 10);

	int music = room_device(room, view, room->tile_count > 1 ? dev_sel : -1);
	if (tile_kind(&cfg.tiles[music]) == K_MEDIA)
		draw_music_card(music, alpha);
	else
		draw_today_card(alpha);
}

/* The DualShock's face buttons, drawn. */
static void glyph(int kind, float cx, float cy)
{
	const float r = 17;
	gfx_ring(cx, cy, r, 2, WHITE, 200);
	switch (kind) {
	case 0: /* cross */
		gfx_line(cx - 6, cy - 6, cx + 6, cy + 6, 2.4f, WHITE, 230);
		gfx_line(cx - 6, cy + 6, cx + 6, cy - 6, 2.4f, WHITE, 230);
		break;
	case 1: /* circle */
		gfx_ring(cx, cy, 7.5f, 2.4f, WHITE, 230);
		break;
	case 2: /* triangle */
		gfx_line(cx, cy - 7, cx - 7.5f, cy + 5.5f, 2.4f, WHITE, 230);
		gfx_line(cx - 7.5f, cy + 5.5f, cx + 7.5f, cy + 5.5f, 2.4f, WHITE, 230);
		gfx_line(cx + 7.5f, cy + 5.5f, cx, cy - 7, 2.4f, WHITE, 230);
		break;
	}
}

/* kind: 0 cross, 1 circle, 2 triangle, else shoulder buttons named by
 * keys ("L1 R1"). */
static int hint(int x, int kind, const char *keys, const char *text)
{
	const int y = SCREEN_H - 66;
	if (kind >= 0) {
		glyph(kind, x + 17, y + 17);
		x += 46;
	} else {
		int kw = gfx_text_width(F_SEMIBOLD, 18, keys) + 24;
		gfx_rrect_ring(x, y + 2, kw, 32, 8, 2, WHITE, 200);
		gfx_text(F_SEMIBOLD, 18, x + 12, y + 7, keys, WHITE, 230, 0);
		x += kw + 12;
	}
	return x + gfx_text(F_REGULAR, 22, x, y + 4, text, WHITE, 200, 0) + 44;
}

enum { Z_BAR, Z_ROW, Z_ACTS };

static void draw_hints(int zone, int bar_sel)
{
	int x = MARGIN;
	const room_t *room = cur_room();
	int type = room ? dash.cats[room->category].type : CAT_OTHER;
	if (zone == Z_BAR) {
		int what = bar[bar_sel].what;
		x = hint(x, 0, NULL, what == B_RELOAD ? "Reload" : what == B_CATEGORY ? "Rooms" : "Open");
		x = hint(x, 1, NULL, "Back");
	} else if (zone == Z_ROW && room) {
		int multi = room->tile_count > 1;
		x = hint(x, 0, NULL, (type == CAT_LIGHTS || type == CAT_COVERS || !multi) &&
			 tile_kind(&cfg.tiles[room->first_tile]) != K_MEDIA &&
			 tile_kind(&cfg.tiles[room->first_tile]) != K_CLIMATE
			 ? (multi ? "Whole room" : "Switch") : "Controls");
		x = hint(x, -1, "L2 R2", "Category");
		x = hint(x, 1, NULL, "Sleep");
	} else if (zone == Z_ACTS) {
		x = hint(x, 0, NULL, "Select");
		x = hint(x, 1, NULL, "Back");
	}
	x = hint(x, 2, NULL, "Reload");
	if (zone != Z_BAR && room) {
		int t = act_tile >= 0 ? act_tile : room->first_tile;
		enum kind k = tile_kind(&cfg.tiles[t]);
		if (k == K_LIGHT)
			hint(x, -1, "L1 R1", "Dim");
		else if (k == K_MEDIA)
			hint(x, -1, "L1 R1", "Volume");
		else if (k == K_CLIMATE)
			hint(x, -1, "L1 R1", "Temperature");
	}
}

/* ---- screens ----------------------------------------------------------------- */

static void message_screen(const char *msg, uint32_t colour, const char *sub)
{
	draw_background(bg_now, plat_ticks() / 1000.0f, NULL, 0, 1);
	gfx_text(F_LIGHT, 64, MARGIN, 380, "Home Assistant", WHITE, 255, 0);
	gfx_text(F_REGULAR, 30, MARGIN, 470, msg, colour, 255, RIGHT - MARGIN);
	if (sub)
		gfx_text(F_REGULAR, 24, MARGIN, 530, sub, WHITE, 170, RIGHT - MARGIN);
	show_frame();
}

/* Shows msg until cross is pressed. Returns 0 when the window closed. */
static int error_screen(const char *msg, const char *sub)
{
	for (;;) {
		unsigned down = plat_poll();
		if (down & BTN_QUIT)
			return 0;
		if (down & BTN_CROSS)
			return 1;
		message_screen(msg, 0xffb4ab, sub);
	}
}

static void screen_title(const char *title, const char *sub)
{
	gfx_text(F_LIGHT, 60, MARGIN, 60, title, WHITE, 255, 0);
	if (sub)
		gfx_text(F_REGULAR, 26, MARGIN, 140, sub, WHITE, 180, 0);
}

/* The agenda, four days at a time from first. */
static void draw_agenda_screen(int first)
{
	char sub[96], a[11], b[11], la[48], lb[48];
	day_of(first, a, la, sizeof(la));
	day_of(first + 3, b, lb, sizeof(lb));
	snprintf(sub, sizeof(sub), "%s to %s", la, lb);
	screen_title("Agenda", view_agenda_start[0] ? sub : "Loading...");
	if (view_agenda_start[0])
		draw_days(first, 4, 210, 760, 255);
	int x = hint(MARGIN, -1, "\xe2\x97\x80 \xe2\x96\xb6", "Day");
	x = hint(x, -1, "L1 R1", "Week");
	hint(x, 1, NULL, "Back");
}

static void draw_weather_screen(void)
{
	const entity_state_t *w = cfg.weather >= 0 ? &view[cfg.weather] : NULL;
	if (!w || unavailable(w)) {
		screen_title("Weather", "Loading...");
		hint(MARGIN, 1, NULL, "Back");
		return;
	}
	char buf[96], detail[96];
	gfx_icon(weather_icon(w->state), 150, MARGIN + 75, 150, WHITE, 255);
	snprintf(buf, sizeof(buf), "%.0f" DEG, atof(w->extra));
	int tw = gfx_text(F_LIGHT, 120, MARGIN + 180, 60, buf, WHITE, 255, 0);
	gfx_text(F_LIGHT, 48, MARGIN + 180 + tw + 40, 80, weather_name(w->state), WHITE, 255, 0);
	weather_line(detail, sizeof(detail));
	gfx_text(F_REGULAR, 28, MARGIN + 180 + tw + 40, 150, detail, WHITE, 180, 0);

	forecast_t h[MAX_FORECAST], d[MAX_FORECAST];
	int hn, dn;
	pthread_mutex_lock(&lock);
	memcpy(h, hourly, sizeof(h));
	memcpy(d, daily, sizeof(d));
	hn = hourly_count;
	dn = daily_count;
	pthread_mutex_unlock(&lock);

	/* The coming hours, as a strip. */
	gfx_text(F_SEMIBOLD, 26, MARGIN, 300, "Next hours", WHITE, 200, 0);
	time_t now = ha_now();
	int shown = 0, cw = (RIGHT - MARGIN) / 12;
	float maxrain = 1;
	for (int i = 0; i < hn; i++)
		if (h[i].rain > maxrain)
			maxrain = h[i].rain;
	for (int i = 0; i < hn && shown < 12; i++) {
		if (h[i].when + 3600 <= now)
			continue;
		int x = MARGIN + shown * cw, cx = x + cw / 2;
		struct tm *tm = localtime(&h[i].when);
		snprintf(buf, sizeof(buf), shown ? "%d:00" : "Now", tm->tm_hour);
		int bw = gfx_text_width(F_REGULAR, 22, buf);
		gfx_text(F_REGULAR, 22, cx - bw / 2, 350, buf, WHITE, 190, 0);
		gfx_icon(weather_icon(h[i].condition), 52, cx, 430, WHITE, 255);
		snprintf(buf, sizeof(buf), "%.0f" DEG, h[i].temp);
		bw = gfx_text_width(F_LIGHT, 36, buf);
		gfx_text(F_LIGHT, 36, cx - bw / 2, 470, buf, WHITE, 255, 0);
		int bh = (int)(60 * h[i].rain / maxrain);
		if (h[i].rain > 0.05f) {
			gfx_rrect(cx - 18, 590 - bh, 36, bh, 4, 0x5aa9ff, 220);
			snprintf(buf, sizeof(buf), "%.1f", h[i].rain);
			bw = gfx_text_width(F_REGULAR, 18, buf);
			gfx_text(F_REGULAR, 18, cx - bw / 2, 596, buf, 0x9ccaff, 230, 0);
		}
		shown++;
	}
	if (!hn)
		gfx_text(F_REGULAR, 24, MARGIN, 350, "Loading forecast...", WHITE, 160, 0);

	/* The coming days. */
	gfx_text(F_SEMIBOLD, 26, MARGIN, 660, "Next days", WHITE, 200, 0);
	int days = dn < 7 ? dn : 7, dw = (RIGHT - MARGIN - 6 * 20) / 7;
	for (int i = 0; i < days; i++) {
		int x = MARGIN + i * (dw + 20), cx = x + dw / 2;
		gfx_rrect(x, 710, dw, 280, 10, 0x000000, 60);
		struct tm *tm = localtime(&d[i].when);
		const char *name = i == 0 ? "Today" : days_en[tm->tm_wday];
		int bw = gfx_text_width(F_REGULAR, 24, name);
		gfx_text(F_REGULAR, 24, cx - bw / 2, 730, name, WHITE, 220, 0);
		gfx_icon(weather_icon(d[i].condition), 64, cx, 830, WHITE, 255);
		if (isnan(d[i].templow))
			snprintf(buf, sizeof(buf), "%.0f" DEG, d[i].temp);
		else
			snprintf(buf, sizeof(buf), "%.0f" DEG " / %.0f" DEG, d[i].temp, d[i].templow);
		bw = gfx_text_width(F_LIGHT, 32, buf);
		gfx_text(F_LIGHT, 32, cx - bw / 2, 884, buf, WHITE, 255, 0);
		if (d[i].rain_chance >= 0)
			snprintf(buf, sizeof(buf), "%d%% rain", d[i].rain_chance);
		else
			snprintf(buf, sizeof(buf), "%.1f mm", d[i].rain);
		bw = gfx_text_width(F_REGULAR, 20, buf);
		gfx_text(F_REGULAR, 20, cx - bw / 2, 940, buf, 0x9ccaff, 230, 0);
	}
	hint(MARGIN, 1, NULL, "Back");
}

/* The first speaker playing, for the screensaver; -1 if none. */
static int playing_tile(void)
{
	for (int i = 0; i < cfg.tile_count; i++)
		if (tile_kind(&cfg.tiles[i]) == K_MEDIA &&
		    !strcmp(view[cfg.tiles[i].entity[0]].state, "playing"))
			return i;
	return -1;
}

/* A dark, quiet clock. It drifts a little so nothing burns in. */
static void draw_screensaver(float fade)
{
	const int dx = 0, dy = 0; /* stays put */
	int a = (int)(255 * fade);
	char buf[96];
	time_t now = ha_now();
	struct tm *tm = localtime(&now);
	snprintf(buf, sizeof(buf), "%d:%02d", tm->tm_hour, tm->tm_min);
	int cw = gfx_text_width(F_LIGHT, 200, buf);
	gfx_text(F_LIGHT, 200, SCREEN_W / 2 - cw / 2 + dx, 250 + dy, buf, WHITE, a, 0);
	snprintf(buf, sizeof(buf), "%s %d %s", days_en[tm->tm_wday], tm->tm_mday,
		 months_en[tm->tm_mon]);
	int dw = gfx_text_width(F_REGULAR, 34, buf);
	gfx_text(F_REGULAR, 34, SCREEN_W / 2 - dw / 2 + dx, 510 + dy, buf, WHITE, a * 7 / 10, 0);

	if (cfg.weather >= 0 && !unavailable(&view[cfg.weather])) {
		const entity_state_t *w = &view[cfg.weather];
		char detail[64];
		weather_line(detail, sizeof(detail));
		snprintf(buf, sizeof(buf), "%.0f" DEG "  %s%s%s", atof(w->extra), weather_name(w->state),
			 detail[0] ? DOT : "", detail);
		int ww = gfx_text_width(F_REGULAR, 28, buf) + 50;
		int x = SCREEN_W / 2 - ww / 2 + dx;
		gfx_icon(weather_icon(w->state), 36, x + 18, 590 + dy, WHITE, a * 7 / 10);
		gfx_text(F_REGULAR, 28, x + 50, 572 + dy, buf, WHITE, a * 7 / 10, 0);
	}

	int p = playing_tile();
	if (p >= 0) {
		const entity_state_t *s = &view[cfg.tiles[p].entity[0]];
		const gfx_image_t *cover = cover_of(p);
		char title[64] = "", artist[64] = "";
		const char *slash = strstr(s->extra, " / ");
		if (slash) {
			snprintf(title, sizeof(title), "%.*s", (int)(slash - s->extra), s->extra);
			snprintf(artist, sizeof(artist), "%s", slash + 3);
		}
		int tw = gfx_text_width(F_SEMIBOLD, 28, title), aw = gfx_text_width(F_REGULAR, 24, artist);
		int textw = tw > aw ? tw : aw;
		if (textw > 700) textw = 700;
		int total = (cover ? 120 + 28 : 0) + textw;
		int x = SCREEN_W / 2 - total / 2 - dx, y = 820 - dy;
		if (cover) {
			gfx_image(cover, x, y, 120, 120, a * 8 / 10);
			x += 148;
		}
		gfx_text(F_SEMIBOLD, 28, x, y + 22, title, WHITE, a * 8 / 10, 700);
		gfx_text(F_REGULAR, 24, x, y + 62, artist, WHITE, a * 6 / 10, 700);
	}
}

/* The doorbell over everything: who rang, the camera, what to do. */
static int bell_sel;

static void draw_bell(void)
{
	const bell_t *b = &dash.bells[bell_ringing];
	gfx_rect(0, 0, SCREEN_W, SCREEN_H, 0x000000, 170);
	int has_cam = b->camera[0] || b->stream[0];
	int square = b->stream[0] != 0;
	int cw = square ? CAM_SQ : 880, ch = square ? CAM_SQ : 495;
	int w = has_cam ? 48 + cw + 48 + (square ? 520 : 496) + 48 : 1000;
	int x = (SCREEN_W - w) / 2, y = 150, h = has_cam ? ch + 230 : 520;
	gfx_rrect(x, y, w, h, 18, 0x14263f, 245);
	gfx_rrect_ring(x, y, w, h, 18, 2, WHITE, 40);
	float pulse = 0.5f + 0.5f * sinf(plat_ticks() / 220.0f);
	gfx_circle(x + 76, y + 82, 38, 0xf2b84b, (int)(120 + 100 * pulse));
	gfx_icon(I_BELL, 44, x + 76, y + 82, 0x14263f, 255);
	gfx_text(F_LIGHT, 46, x + 134, y + 48, b->title, WHITE, 255, w - 180);

	int ax = x + 48, ay = y + 170, aw = w - 96;
	if (has_cam) {
		int cx = x + 48, cy = y + 160;
		gfx_rrect(cx, cy, cw, ch, 8, 0x000000, 200);
		if (camera_img.px) {
			float iw = camera_img.w, ih = camera_img.h;
			gfx_image(&camera_img, cx + (cw - iw) / 2, cy + (ch - ih) / 2, iw, ih, 255);
			if (camera_live) {
				gfx_rrect(cx + 16, cy + 16, 84, 34, 6, 0xd93b3b, 230);
				gfx_text(F_SEMIBOLD, 20, cx + 30, cy + 21, "LIVE", WHITE, 255, 0);
			}
		} else {
			gfx_text(F_REGULAR, 26, cx + 40, cy + ch / 2 - 16, "Waiting for the camera...",
				 WHITE, 170, 0);
		}
		if (b->camera_label[0])
			gfx_text(F_REGULAR, 22, cx, cy + ch + 18, b->camera_label, WHITE, 170, 0);
		ax = cx + cw + 48;
		ay = cy;
		aw = x + w - 48 - ax;
	}
	/* The actions, then Dismiss. */
	for (int i = 0; i <= b->action_count; i++) {
		int sel = i == bell_sel, done = i < b->action_count && bell_done[i];
		const char *label = i == b->action_count ? "Dismiss"
				  : done ? b->actions[i].done_label : b->actions[i].label;
		int py = ay + i * 96;
		uint32_t fill = done ? 0x3dbb7f : WHITE;
		gfx_rrect(ax, py, aw, 76, 10, fill, sel ? 255 : done ? 200 : 46);
		uint32_t fg = sel && !done ? 0x14263f : WHITE;
		gfx_icon(i == b->action_count ? I_UNGROUP : done ? I_CHECK : I_LOCK, 34, ax + 46,
			 py + 38, fg, 255);
		gfx_text(F_REGULAR, 28, ax + 84, py + 20, label, fg, 255, aw - 110);
	}
	int left = dash.bell_timeout - (int)(time(NULL) - bell_at);
	char buf[48];
	snprintf(buf, sizeof(buf), "Closes in %d s", left > 0 ? left : 0);
	gfx_text(F_REGULAR, 22, ax, ay + (b->action_count + 1) * 96 + 8, buf, WHITE, 140, 0);
}

static int load_dashboard(void)
{
	static char text[64 * 1024];
	extern const char dashboard_yaml[], dashboard_yaml_end[];
	char msg[192];
	for (;;) {
		int st = 0;
		if (cfg.dashboard[0]) {
			snprintf(msg, sizeof(msg), "Loading %s...", cfg.dashboard);
			message_screen(msg, WHITE, cfg.host);
			st = ha_fetch_text(&cfg, cfg.dashboard, text, sizeof(text));
		}
		const char *from = cfg.dashboard;
		if (st != 200) {
			/* Not on HA (yet): the copy built in. */
			int len = dashboard_yaml_end - dashboard_yaml;
			if (len >= (int)sizeof(text))
				len = sizeof(text) - 1;
			memcpy(text, dashboard_yaml, len);
			text[len] = '\0';
			from = "the built-in dashboard";
			if (st != 404 && st != 0)
				plat_log("cannot load %s: %s", cfg.dashboard, ha_strerror(st));
		}
		if (dash_apply_yaml(&cfg, &dash, text, msg, sizeof(msg)) == 0)
			return 0;
		char line[256];
		snprintf(line, sizeof(line), "%s: %s", from, msg);
		if (!error_screen(line, "Fix the file on Home Assistant and press cross."))
			return -1;
	}
}

static void reset_state(void)
{
	for (int i = 0; i < art_count; i++) {
		gfx_image_free(&arts[i].img);
		gfx_image_free(&arts[i].blur);
		gfx_image_free(&arts[i].pending);
		gfx_image_free(&arts[i].pending_blur);
	}
	memset(arts, 0, sizeof(arts));
	art_count = 0;
	for (int t = 0; t < cfg.tile_count && art_count < MAX_ART; t++)
		if (tile_kind(&cfg.tiles[t]) == K_MEDIA)
			arts[art_count++].entity = cfg.tiles[t].entity[0];
	gfx_image_free(&camera_img);
	gfx_image_free(&camera_pending);
	camera_ready = 0;
	camera_clear = 0;
	stream_frames = 0;
	bell_close();

	memset(shared, 0, sizeof(shared));
	agenda_count = 0;
	agenda_start[0] = '\0';
	hourly_count = daily_count = 0;
	forecast_at = 0;
	want_forecast = 0;
	queue_len = 0;
	volume_hold = 0;
	net_ok = ws_live = 0;
	strcpy(net_status, "Connecting...");
	memset(room_sel, 0, sizeof(room_sel));
	cur_cat = 0;
	dev_sel = 0;
}

/* The frame takes over what the worker decoded. Called with lock held. */
static void take_images(void)
{
	for (int i = 0; i < art_count; i++) {
		art_t *a = &arts[i];
		snprintf(a->want, sizeof(a->want), "%s", shared[a->entity].picture);
		if (!a->pending_ready)
			continue;
		gfx_image_free(&a->img);
		gfx_image_free(&a->blur);
		a->img = a->pending;
		a->blur = a->pending_blur;
		memset(&a->pending, 0, sizeof(a->pending));
		memset(&a->pending_blur, 0, sizeof(a->pending_blur));
		a->pending_ready = 0;
	}
	camera_live = stream_frames > 0;
	if (camera_clear) { /* a new ring: not the last one's picture */
		gfx_image_free(&camera_img);
		camera_clear = 0;
	}
	if (camera_ready) {
		gfx_image_free(&camera_img);
		camera_img = camera_pending;
		memset(&camera_pending, 0, sizeof(camera_pending));
		camera_ready = 0;
	}
}

/* ---- main ---------------------------------------------------------------------- */

static int act_nearest_in_row(int row, int x)
{
	int best = -1, bd = 1 << 30;
	for (int i = 0; i < act_count; i++) {
		if (acts[i].row != row)
			continue;
		int d = abs(acts[i].x + acts[i].w / 2 - x);
		if (d < bd) {
			bd = d;
			best = i;
		}
	}
	return best;
}

/* ---- frame timing: Options shows it, HA_PROFILE=1 logs it ----------------- */

static int show_stats;
static double stat_avg[4]; /* recording, drawing (and waiting for a buffer), present, frame */

static double now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

static void frame_stats(double record, double draw, double present)
{
	static double last;
	static int n;
	double now = now_ms(), v[4] = { record, draw, present, last ? now - last : 0 };
	last = now;
	for (int i = 0; i < 4; i++)
		stat_avg[i] += (v[i] - stat_avg[i]) * 0.05;
	if (++n % 120 == 0 && getenv("HA_PROFILE"))
		plat_log("record %.1f  draw %.1f  present %.1f  frame %.1f ms",
			 stat_avg[0], stat_avg[1], stat_avg[2], stat_avg[3]);
}

static void draw_stats(void)
{
	char buf[160];
	snprintf(buf, sizeof(buf), "%.0f fps   build %.1f  draw %.1f  present %.1f ms   %s",
		 stat_avg[3] > 0 ? 1000 / stat_avg[3] : 0, stat_avg[0], stat_avg[1], stat_avg[2],
		 ws_live ? "websocket live" : "polling");
	gfx_rect(0, 0, SCREEN_W, 40, 0x000000, 180);
	gfx_text(F_REGULAR, 24, 20, 4, buf, 0xffff66, 255, 0);
}

/* sce_sys/icon0.png: 512x512, drawn in the top-left corner of the frame. */
static int draw_icon(const char *path)
{
	const int s = 512;
	gfx_clear(0x000000, 0x000000);
	for (int y = 0; y < s; y++)
		gfx_rect(0, y, s, 1, gfx_mix(0x3a86e8, 0x123a78, y / (float)s), 255);
	static float top[SCREEN_W], bottom[SCREEN_W];
	for (int x = 0; x < SCREEN_W; x++) {
		float yc = x < s ? 380 + 40 * sinf(x * 0.012f) + 14 * sinf(x * 0.031f + 1) : -100;
		top[x] = yc - 30;
		bottom[x] = yc + 30;
	}
	gfx_ribbon(top, bottom, 2, WHITE, 22, 70);
	gfx_icon(I_HOME_ASSISTANT, 250, s / 2, 210, WHITE, 255);
	int tw = gfx_text_width(F_LIGHT, 50, "Home Assistant");
	gfx_text(F_LIGHT, 50, (s - tw) / 2, 380, "Home Assistant", WHITE, 255, 0);
	gfx_flush(NULL);
	return plat_save_bmp(path, gfx_fb, s, s, SCREEN_W) == 0 ? 0 : 1;
}

enum { S_HOME, S_AGENDA, S_WEATHER };

int main(int argc, char **argv)
{
	if (plat_init(argc, argv) < 0 || gfx_init() < 0) {
		for (;;)
			sleep(1);
	}
	if (argc == 3 && !strcmp(argv[1], "--icon"))
		return draw_icon(argv[2]);

	char err[160];
	if (config_load(&cfg, plat_config_path(), err, sizeof(err)) < 0) {
		error_screen(err, "Put config.ini in /data/ha-dashboard/ (see config.example.ini).");
		return 0;
	}

again:
	if (load_dashboard() < 0)
		return 0;
	reset_state();
	build_bar();
	reload = 0;
	pthread_t thread, ws_thread;
	pthread_create(&thread, NULL, worker, NULL);
	pthread_create(&ws_thread, NULL, ws_worker, NULL);
	pthread_t stream_thread;
	pthread_create(&stream_thread, NULL, stream_worker, NULL);

	int zone = Z_ROW, bar_sel = bar_index_of_cat(0), act_sel = 0, screen = S_HOME;
	int agenda_first = 0, last_room = -1, last_cat = -1;
	float detail_a = 0, saver = 0, art_a = 0;
	uint32_t last_input = plat_ticks();
	const gfx_image_t *last_blur = NULL;
	memset(fsel, 0, sizeof(fsel));
	fsel[0] = 1;
	scroll = MARGIN;
	/* For trying things out on the Mac. */
	if (getenv("HA_SCREENSAVER"))
		dash.screensaver = atoi(getenv("HA_SCREENSAVER"));
	if (getenv("HA_FAKE_BELL") && dash.bell_count) {
		pthread_mutex_lock(&lock);
		bell_ring(0);
		pthread_mutex_unlock(&lock);
	}

	while (!quit) {
		unsigned down = plat_poll();
		if (down & BTN_QUIT) {
			quit = 1;
			break;
		}
		uint32_t ticks = plat_ticks();
		static int sleep_now; /* ○ on the home row */
		if (down) {
			last_input = ticks;
			sleep_now = 0;
		}

		pthread_mutex_lock(&lock);
		int ringing = bell_ringing;
		if (ringing >= 0 && time(NULL) - bell_at >= dash.bell_timeout) {
			bell_close();
			ringing = -1;
		}
		pthread_mutex_unlock(&lock);
		static int was_ringing = -1;
		if (ringing >= 0 && was_ringing < 0) {
			bell_sel = 0;
			last_input = ticks; /* wakes the screen */
			saver = 0;
		}
		was_ringing = ringing;

		/* The screensaver eats the button that wakes it. */
		if (ringing >= 0)
			sleep_now = 0;
		int sleeping = ringing < 0 &&
			       (sleep_now || (dash.screensaver > 0 &&
					      ticks - last_input > (uint32_t)dash.screensaver * 1000));
		if (saver > 0.01f && down) {
			down = 0;
			saver = 0;
		}
		if (down & BTN_TRIANGLE && ringing < 0) {
			reload = 1;
			break;
		}
		if (down & BTN_OPTIONS)
			show_stats = !show_stats;

		pthread_mutex_lock(&lock);
		if (ringing >= 0) {
			const bell_t *b = &dash.bells[ringing];
			if (down & BTN_UP && bell_sel > 0) bell_sel--;
			if (down & BTN_DOWN && bell_sel < b->action_count) bell_sel++;
			if (down & BTN_CIRCLE || (down & BTN_CROSS && bell_sel == b->action_count)) {
				bell_close();
			} else if (down & BTN_CROSS && !bell_done[bell_sel]) {
				char json[128];
				snprintf(json, sizeof(json), "{\"entity_id\":\"%s\"}",
					 b->actions[bell_sel].entity_id);
				enqueue(b->actions[bell_sel].service, json);
				bell_done[bell_sel] = 1;
				bell_at = time(NULL) - dash.bell_timeout + 8; /* close soon after */
			}
		} else if (screen == S_AGENDA) {
			int max_first = cfg.agenda_days - 4 > 0 ? cfg.agenda_days - 4 : 0;
			if (down & BTN_LEFT) agenda_first--;
			if (down & BTN_RIGHT) agenda_first++;
			if (down & BTN_L1) agenda_first -= 4;
			if (down & BTN_R1) agenda_first += 4;
			if (agenda_first < 0) agenda_first = 0;
			if (agenda_first > max_first) agenda_first = max_first;
			if (down & (BTN_CIRCLE | BTN_CROSS))
				screen = S_HOME;
		} else if (screen == S_WEATHER) {
			if (down & (BTN_CIRCLE | BTN_CROSS))
				screen = S_HOME;
		} else {
			const room_t *room = cur_room();
			int cat_step = (down & BTN_R2 ? 1 : 0) - (down & BTN_L2 ? 1 : 0);
			if (cat_step && dash.cat_count) {
				cur_cat = (cur_cat + cat_step + dash.cat_count) % dash.cat_count;
				bar_sel = bar_index_of_cat(cur_cat);
				if (zone == Z_ACTS)
					zone = Z_ROW;
				room = cur_room();
			}
			switch (zone) {
			case Z_BAR: {
				if (down & BTN_LEFT && bar_sel > 0) bar_sel--;
				if (down & BTN_RIGHT && bar_sel < bar_count - 1) bar_sel++;
				if (bar[bar_sel].what == B_CATEGORY)
					cur_cat = bar[bar_sel].cat;
				if (down & (BTN_DOWN | BTN_CIRCLE))
					zone = Z_ROW;
				if (down & BTN_CROSS) {
					switch (bar[bar_sel].what) {
					case B_RELOAD:  reload = 1; break;
					case B_CATEGORY: zone = Z_ROW; break;
					case B_AGENDA:  screen = S_AGENDA; agenda_first = 0; break;
					case B_WEATHER: screen = S_WEATHER; want_forecast = 1; break;
					}
				}
				break;
			}
			case Z_ROW:
				if (room) {
					int *sel = &room_sel[cur_cat];
					if (down & BTN_LEFT && *sel > 0) (*sel)--;
					if (down & BTN_RIGHT && *sel < dash.cats[cur_cat].room_count - 1) (*sel)++;
				}
				if (down & BTN_UP) {
					zone = Z_BAR;
					bar_sel = bar_index_of_cat(cur_cat);
				}
				if (room && down & BTN_DOWN && act_count) {
					zone = Z_ACTS;
					act_sel = 0;
				}
				if (room && down & BTN_CROSS && activate_room(room) && act_count) {
					zone = Z_ACTS;
					act_sel = room->tile_count > 1 ? dev_sel : 0;
				}
				if (room && down & (BTN_L1 | BTN_R1)) {
					int t = room_device(room, shared, room->tile_count > 1 ? dev_sel : -1);
					adjust(t, down & BTN_R1 ? 1 : -1);
				}
				if (down & BTN_CIRCLE)
					sleep_now = 1;
				break;
			case Z_ACTS: {
				if (act_sel >= act_count)
					act_sel = act_count - 1;
				if (act_sel < 0) {
					zone = Z_ROW;
					break;
				}
				const act_t *a = &acts[act_sel];
				if (down & BTN_LEFT && act_sel > 0 && acts[act_sel - 1].row == a->row)
					act_sel--;
				if (down & BTN_RIGHT && act_sel < act_count - 1 && acts[act_sel + 1].row == a->row)
					act_sel++;
				/* On a device chip, moving picks the device. */
				if (acts[act_sel].kind == A_DEVICE)
					dev_sel = acts[act_sel].index;
				if (down & BTN_UP) {
					if (a->row == 0)
						zone = Z_ROW;
					else
						act_sel = act_nearest_in_row(a->row - 1, a->x + a->w / 2);
				}
				if (down & BTN_DOWN) {
					int n = act_nearest_in_row(a->row + 1, a->x + a->w / 2);
					if (n >= 0)
						act_sel = n;
				}
				if (down & BTN_CIRCLE)
					zone = Z_ROW;
				if (down & BTN_CROSS) {
					if (a->kind == A_DEVICE) {
						activate(room->first_tile + a->index);
					} else {
						act_t copy = *a;
						run_act(&copy);
					}
				}
				if (down & (BTN_L1 | BTN_R1) && act_tile >= 0)
					adjust(act_tile, down & BTN_R1 ? 1 : -1);
				break;
			}
			}
		}
		if (volume_hold > 0)
			volume_hold--;
		memcpy(view, shared, sizeof(view));
		memcpy(view_agenda, agenda, sizeof(agenda[0]) * agenda_count);
		view_agenda_count = agenda_count;
		strcpy(view_agenda_start, agenda_start);
		if (screen == S_WEATHER)
			want_forecast = 1;
		take_images();
		pthread_mutex_unlock(&lock);
		if (reload)
			break;

		/* A new room starts on its first device, the detail fading in. */
		int room_id = cur_room() ? (int)(cur_room() - dash.rooms) : -1;
		if (room_id != last_room || cur_cat != last_cat) {
			detail_a = 0;
			dev_sel = 0;
			last_room = room_id;
			if (cur_cat != last_cat) {
				memset(fsel, 0, sizeof(fsel));
				fsel[room_sel[cur_cat]] = 1;
				scroll = MARGIN;
				if (last_cat >= 0) {
					/* L2 / R2 wrap around: the first after the
					 * last comes from the right. */
					int diff = cur_cat - last_cat;
					int n = dash.cat_count;
					if (n > 2 && (diff == n - 1 || diff == -(n - 1)))
						diff = -diff;
					cat_dir = diff > 0 ? 1 : -1;
					cat_anim = 0;
				}
			}
			last_cat = cur_cat;
			if (zone == Z_ACTS)
				zone = Z_ROW;
		}
		detail_a += (1 - detail_a) * 0.18f;
		if (cat_anim < 4)
			cat_anim += 1.0f / 20; /* one tile in a third of a second */
		build_acts(cur_room(), view);

		/* The colour follows the room; a playing cover tints it all. */
		const room_t *room = cur_room();
		look_t l = {0};
		l.bg = 0x163d7a;
		if (room)
			room_look(room, view, &l);
		if (screen == S_AGENDA)
			l.bg = 0x15407e;
		else if (screen == S_WEATHER)
			l.bg = 0x1d4a78;
		bg_now = gfx_mix(bg_now, l.bg, 0.07f);
		const gfx_image_t *blur = NULL;
		if (room && screen == S_HOME && room_cover(room, room->tile_count > 1 ? dev_sel : -1)) {
			art_t *art = art_of(room_device(room, view, room->tile_count > 1 ? dev_sel : -1));
			if (art && art->blur.px)
				blur = &art->blur;
		}
		if (blur)
			last_blur = blur;
		art_a += ((blur ? 1.0f : 0.0f) - art_a) * 0.06f;
		/* last_blur may have been freed by take_images: only use it
		 * while it is still one of the current ones. */
		int blur_ok = 0;
		for (int i = 0; i < art_count; i++)
			if (last_blur == &arts[i].blur && arts[i].blur.px)
				blur_ok = 1;

		saver += ((sleeping ? 1.0f : 0.0f) - saver) * 0.04f;
		if (saver < 0.002f)
			saver = 0;

		double t0 = now_ms();
		float dim = 1 - 0.8f * saver;
		draw_background(bg_now, ticks / 1000.0f, blur_ok ? last_blur : NULL,
				(int)(150 * art_a * dim), dim);
		if (saver > 0.98f) {
			draw_screensaver(1);
		} else {
			int ui = (int)(255 * (1 - saver));
			(void)ui;
			if (screen == S_AGENDA) {
				draw_agenda_screen(agenda_first);
			} else if (screen == S_WEATHER) {
				draw_weather_screen();
			} else {
				draw_top(bar_sel, zone == Z_BAR);
				draw_row(zone == Z_ROW);
				draw_detail(act_sel, zone == Z_ACTS, (int)(255 * detail_a));
				draw_hints(zone, bar_sel);
			}
			if (saver > 0)
				gfx_rect(0, 0, SCREEN_W, SCREEN_H, 0x000000, (int)(255 * saver));
			if (saver > 0.5f)
				draw_screensaver((saver - 0.5f) * 2);
		}
		if (ringing >= 0)
			draw_bell();
		double t3 = now_ms();
		if (show_stats)
			draw_stats();
		show_frame();
		frame_stats(t3 - t0, flush_ms, now_ms() - t3 - flush_ms);
	}

	reload = 1; /* stops the websocket too */
	pthread_join(thread, NULL);
	pthread_join(ws_thread, NULL);
	pthread_join(stream_thread, NULL);
	if (!quit) {
		message_screen("Reloading...", WHITE, NULL);
		goto again;
	}
	return 0;
}
