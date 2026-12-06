#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include <time.h>

#include "ha.h"
#include "net.h"

const char *ha_strerror(int status)
{
	switch (status) {
	case -2: return "cannot resolve host";
	case -3: return "no socket";
	case -4: return "cannot connect";
	case -5: return "send failed";
	case -6: return "no HTTP response";
	case -7: return "unreadable calendar response";
	case -8: return "time zone unknown, set timezone=";
	case 401: return "token rejected (401)";
	case 400: return "bad request (400)";
	}
	static char buf[32];
	snprintf(buf, sizeof(buf), status < 0 ? "error %d" : "HTTP %d", status);
	return buf;
}

static int resolve(const char *host, struct in_addr *out)
{
	if (inet_aton(host, out))
		return 0;
	struct hostent *he = gethostbyname(host);
	if (!he || he->h_addrtype != AF_INET || !he->h_addr_list[0])
		return -1;
	memcpy(out, he->h_addr_list[0], sizeof(*out));
	return 0;
}

static int send_all(int sock, const char *buf, int len)
{
	while (len > 0) {
		ssize_t n = send(sock, buf, len, 0);
		if (n <= 0)
			return -1;
		buf += n;
		len -= n;
	}
	return 0;
}

/* ---- time ---------------------------------------------------------------
 * The clock follows Home Assistant: every answer's Date header gives UTC,
 * /api/config the time zone. The console's own clock only counts the
 * seconds in between. */

static volatile long long clock_delta; /* HA's UTC minus our time() */
static volatile int have_clock;

time_t ha_now(void)
{
	return time(NULL) + (have_clock ? clock_delta : 0);
}

int ha_clock_synced(void)
{
	return have_clock;
}

/* POSIX rules for the zones HA names, as newlib only reads TZ strings. */
static const struct { const char *zone, *rule; } zones[] = {
	{ "Europe/Amsterdam",  "CET-1CEST,M3.5.0,M10.5.0/3" },
	{ "Europe/Brussels",   "CET-1CEST,M3.5.0,M10.5.0/3" },
	{ "Europe/Luxembourg", "CET-1CEST,M3.5.0,M10.5.0/3" },
	{ "Europe/Berlin",     "CET-1CEST,M3.5.0,M10.5.0/3" },
	{ "Europe/Paris",      "CET-1CEST,M3.5.0,M10.5.0/3" },
	{ "Europe/Madrid",     "CET-1CEST,M3.5.0,M10.5.0/3" },
	{ "Europe/Rome",       "CET-1CEST,M3.5.0,M10.5.0/3" },
	{ "Europe/Vienna",     "CET-1CEST,M3.5.0,M10.5.0/3" },
	{ "Europe/Zurich",     "CET-1CEST,M3.5.0,M10.5.0/3" },
	{ "Europe/Copenhagen", "CET-1CEST,M3.5.0,M10.5.0/3" },
	{ "Europe/Oslo",       "CET-1CEST,M3.5.0,M10.5.0/3" },
	{ "Europe/Stockholm",  "CET-1CEST,M3.5.0,M10.5.0/3" },
	{ "Europe/Prague",     "CET-1CEST,M3.5.0,M10.5.0/3" },
	{ "Europe/Warsaw",     "CET-1CEST,M3.5.0,M10.5.0/3" },
	{ "Europe/London",     "GMT0BST,M3.5.0/1,M10.5.0" },
	{ "Europe/Dublin",     "GMT0IST,M3.5.0/1,M10.5.0" },
	{ "Europe/Lisbon",     "WET0WEST,M3.5.0/1,M10.5.0" },
	{ "Europe/Helsinki",   "EET-2EEST,M3.5.0/3,M10.5.0/4" },
	{ "Europe/Athens",     "EET-2EEST,M3.5.0/3,M10.5.0/4" },
	{ "UTC",               "UTC0" },
	{ "Etc/UTC",           "UTC0" },
};

static void set_tz(const char *rule)
{
	setenv("TZ", rule, 1);
	tzset();
}

/* Seconds since 1970 for a UTC civil date (Howard Hinnant's algorithm). */
static long long epoch(int y, int m, int d, int hh, int mm, int ss)
{
	y -= m <= 2;
	long era = (y >= 0 ? y : y - 399) / 400;
	long yoe = y - era * 400;
	long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
	long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	long long days = (long long)era * 146097 + doe - 719468;
	return days * 86400 + hh * 3600 + mm * 60 + ss;
}

/* "Sat, 05 Dec 2026 23:01:47 GMT" */
static void note_server_date(const char *s)
{
	static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
	char mon[4];
	int d, y, hh, mm, ss;
	if (sscanf(s, "%*3s, %d %3s %d %d:%d:%d", &d, mon, &y, &hh, &mm, &ss) != 6)
		return;
	const char *m = strstr(months, mon);
	if (!m)
		return;
	long long utc = epoch(y, (m - months) / 3 + 1, d, hh, mm, ss);
	clock_delta = utc - (long long)time(NULL);
	have_clock = 1;
}

/* "2026-12-06T14:05:00+00:00" to local "15:05". */
static int local_hhmm(const char *iso, char *out, int len)
{
	int y, mo, d, hh, mm, ss = 0, oh = 0, om = 0;
	char sign = '+';
	if (sscanf(iso, "%d-%d-%dT%d:%d:%d", &y, &mo, &d, &hh, &mm, &ss) < 5)
		return 0;
	const char *tz = iso + 19;
	while (*tz == '.' || (*tz >= '0' && *tz <= '9'))
		tz++;
	if ((*tz == '+' || *tz == '-') && sscanf(tz + 1, "%d:%d", &oh, &om) == 2)
		sign = *tz;
	time_t t = epoch(y, mo, d, hh, mm, ss) + (sign == '+' ? -1 : 1) * (oh * 3600 + om * 60);
	struct tm tm;
	localtime_r(&t, &tm);
	snprintf(out, len, "%02d:%02d", tm.tm_hour, tm.tm_min);
	return 1;
}

/* Plain HTTP/1.0 so the server closes the connection and never chunks.
 * Only the worker thread calls this, so the static buffers are safe. */
static int http_raw(const config_t *cfg, const char *method, const char *path,
		    const char *json, char *body, int bodylen, int *rawlen)
{
	struct in_addr addr;
	if (resolve(cfg->host, &addr) < 0)
		return -2;

	int sock = socket(AF_INET, SOCK_STREAM, IPPROTO_IP);
	if (sock < 0)
		return -3;

	struct sockaddr_in sa;
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = htons(cfg->port);
	sa.sin_addr = addr;
	if (net_connect(sock, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
		close(sock);
		return -4;
	}

	static char req[1024];
	int jsonlen = json ? strlen(json) : 0;
	int n = snprintf(req, sizeof(req),
		"%s %s HTTP/1.0\r\n"
		"Host: %s:%d\r\n"
		"Authorization: Bearer %s\r\n"
		"Content-Type: application/json\r\n"
		"Content-Length: %d\r\n"
		"User-Agent: ps4-ha-dashboard\r\n"
		"\r\n",
		method, path, cfg->host, cfg->port, cfg->token, jsonlen);
	if (n >= (int)sizeof(req) || send_all(sock, req, n) < 0 ||
	    (jsonlen && send_all(sock, json, jsonlen) < 0)) {
		close(sock);
		return -5;
	}

	static char resp[RESP_MAX];
	int total = 0;
	for (;;) {
		ssize_t r = recv(sock, resp + total, RESP_MAX - 1 - total, 0);
		if (r <= 0)
			break;
		total += r;
		if (total >= RESP_MAX - 1)
			break;
	}
	close(sock);
	resp[total] = '\0';

	int status = 0;
	if (sscanf(resp, "HTTP/%*d.%*d %d", &status) != 1)
		return -6;

	/* The server's clock gives the console's offset from UTC, whatever its
	 * own clock is set to. */
	char *date = strstr(resp, "\r\nDate: ");
	char *hdr_end = strstr(resp, "\r\n\r\n");
	if (date && (!hdr_end || date < hdr_end))
		note_server_date(date + 8);

	if (rawlen) {
		/* Bytes, not text: an image may hold zeroes. */
		int start = hdr_end ? (int)(hdr_end + 4 - resp) : total;
		int n = total - start;
		if (n > bodylen)
			n = bodylen;
		memcpy(body, resp + start, n);
		*rawlen = n;
	} else if (body && bodylen > 0) {
		snprintf(body, bodylen, "%s", hdr_end ? hdr_end + 4 : "");
	}
	return status;
}

static int http(const config_t *cfg, const char *method, const char *path,
		const char *json, char *body, int bodylen)
{
	return http_raw(cfg, method, path, json, body, bodylen, NULL);
}

int ha_fetch_text(const config_t *cfg, const char *path, char *out, int len)
{
	return http(cfg, "GET", path, NULL, out, len);
}

int ha_fetch_bytes(const config_t *cfg, const char *path, char *out, int max, int *len)
{
	*len = 0;
	return http_raw(cfg, "GET", path, NULL, out, max, len);
}

int ha_call(const config_t *cfg, const char *service, const char *json)
{
	char path[96];
	snprintf(path, sizeof(path), "/api/services/%s", service);
	return http(cfg, "POST", path, json, NULL, 0);
}

/* ---- calendar ---------------------------------------------------------
 * Just enough JSON to walk calendar.get_events' service response:
 * {"service_response": {"calendar.x": {"events": [{"start": ..., ...}]}}} */

static const char *ws(const char *p)
{
	while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')
		p++;
	return p;
}

static void put_utf8(char **o, char *end, unsigned cp)
{
	char buf[3];
	int n;
	if (cp < 0x80) {
		buf[0] = cp;
		n = 1;
	} else if (cp < 0x800) {
		buf[0] = 0xc0 | (cp >> 6);
		buf[1] = 0x80 | (cp & 0x3f);
		n = 2;
	} else {
		buf[0] = 0xe0 | (cp >> 12);
		buf[1] = 0x80 | ((cp >> 6) & 0x3f);
		buf[2] = 0x80 | (cp & 0x3f);
		n = 3;
	}
	if (*o + n < end) {
		memcpy(*o, buf, n);
		*o += n;
	}
}

/* Parses the string at p (on its opening quote) into out, newlines turned
 * into spaces. Returns the position after it, NULL on malformed input. */
static const char *json_string(const char *p, char *out, int len)
{
	char *o = out, *end = out + len - 1;
	if (*p++ != '"')
		return NULL;
	while (*p && *p != '"') {
		unsigned cp = (unsigned char)*p++;
		if (cp == '\\') {
			char e = *p++;
			switch (e) {
			case 'n': case 'r': case 't': cp = ' '; break;
			case 'b': case 'f': cp = ' '; break;
			case 'u':
				if (!p[0] || !p[1] || !p[2] || !p[3])
					return NULL;
				cp = strtoul((char[5]){p[0], p[1], p[2], p[3], 0}, NULL, 16);
				p += 4;
				break;
			case '\0': return NULL;
			default: cp = e;
			}
			put_utf8(&o, end, cp);
		} else if (o < end) {
			*o++ = cp;
		}
	}
	*o = '\0';
	return *p == '"' ? p + 1 : NULL;
}

static const char *json_skip(const char *p)
{
	p = ws(p);
	if (*p == '"') {
		for (p++; *p && *p != '"'; p++)
			if (*p == '\\' && p[1])
				p++;
		return *p ? p + 1 : NULL;
	}
	if (*p == '{' || *p == '[') {
		int depth = 0;
		for (; *p; p++) {
			if (*p == '"') {
				p = json_skip(p);
				if (!p)
					return NULL;
				p--;
			} else if (*p == '{' || *p == '[') {
				depth++;
			} else if ((*p == '}' || *p == ']') && --depth == 0) {
				return p + 1;
			}
		}
		return NULL;
	}
	while (*p && *p != ',' && *p != '}' && *p != ']')
		p++;
	return p;
}

/* Calls fn for each member of the object at p. Returns the end of it. */
typedef const char *(*member_fn)(const char *key, const char *value, void *ctx);

static const char *json_object(const char *p, member_fn fn, void *ctx)
{
	p = ws(p);
	if (*p++ != '{')
		return NULL;
	for (;;) {
		p = ws(p);
		if (*p == '}')
			return p + 1;
		char key[64];
		p = json_string(p, key, sizeof(key));
		if (!p)
			return NULL;
		p = ws(p);
		if (*p++ != ':')
			return NULL;
		p = ws(p);
		const char *next = fn ? fn(key, p, ctx) : NULL;
		p = next ? next : json_skip(p);
		if (!p)
			return NULL;
		p = ws(p);
		if (*p == ',')
			p++;
	}
}

typedef struct {
	const config_t *cfg;
	int calendar;
	calendar_event_t *events;
	int count, max;
	calendar_event_t cur;
} agenda_ctx_t;

static const char *event_member(const char *key, const char *v, void *c)
{
	agenda_ctx_t *ctx = c;
	if (*v != '"')
		return NULL;
	if (!strcmp(key, "summary"))
		return json_string(v, ctx->cur.summary, sizeof(ctx->cur.summary));
	if (!strcmp(key, "start"))
		return json_string(v, ctx->cur.start, sizeof(ctx->cur.start));
	if (!strcmp(key, "end"))
		return json_string(v, ctx->cur.end, sizeof(ctx->cur.end));
	return NULL;
}

static const char *calendar_member(const char *key, const char *v, void *c)
{
	agenda_ctx_t *ctx = c;
	if (strcmp(key, "events") || *v != '[')
		return NULL;
	const char *p = v + 1;
	for (;;) {
		p = ws(p);
		if (*p == ']')
			return p + 1;
		memset(&ctx->cur, 0, sizeof(ctx->cur));
		ctx->cur.calendar = ctx->calendar;
		p = json_object(p, event_member, ctx);
		if (!p)
			return NULL;
		if (ctx->count < ctx->max && ctx->cur.start[0])
			ctx->events[ctx->count++] = ctx->cur;
		p = ws(p);
		if (*p == ',')
			p++;
	}
}

static const char *response_member(const char *key, const char *v, void *c)
{
	agenda_ctx_t *ctx = c;
	ctx->calendar = -1;
	for (int i = 0; i < ctx->cfg->calendar_count; i++)
		if (!strcmp(key, ctx->cfg->calendars[i].entity_id))
			ctx->calendar = i;
	if (ctx->calendar < 0)
		return NULL;
	return json_object(v, calendar_member, ctx);
}

static const char *top_member(const char *key, const char *v, void *c)
{
	if (strcmp(key, "service_response"))
		return NULL;
	return json_object(v, response_member, c);
}

int ha_fetch_agenda(const config_t *cfg, const char *start_date,
		    calendar_event_t *events, int max, int *count)
{
	*count = 0;
	if (!cfg->calendar_count)
		return 200;

	char json[1024];
	int n = snprintf(json, sizeof(json), "{\"entity_id\":[");
	for (int i = 0; i < cfg->calendar_count; i++)
		n += snprintf(json + n, sizeof(json) - n, "%s\"%s\"", i ? "," : "",
			      cfg->calendars[i].entity_id);
	n += snprintf(json + n, sizeof(json) - n,
		      "],\"start_date_time\":\"%s 00:00:00\",\"duration\":{\"days\":%d}}",
		      start_date, cfg->agenda_days);
	if (n >= (int)sizeof(json))
		return -1;

	static char body[RESP_MAX];
	int status = http(cfg, "POST", "/api/services/calendar/get_events?return_response",
			  json, body, sizeof(body));
	if (status != 200)
		return status;

	agenda_ctx_t ctx = { .cfg = cfg, .events = events, .max = max };
	if (!json_object(body, top_member, &ctx))
		return -7;
	*count = ctx.count;
	return status;
}

/* ---- entity states ------------------------------------------------------
 * GET /api/states/<id> per entity: unlike /api/template it works with a
 * token of a non-admin user. */

/* Any scalar as text: strings decoded, numbers, true, false and null as
 * written. Objects and arrays come out empty. */
static const char *json_text(const char *p, char *out, int len)
{
	out[0] = '\0';
	if (*p == '"')
		return json_string(p, out, len);
	const char *end = json_skip(p);
	if (!end || *p == '{' || *p == '[')
		return end;
	int n = end - p;
	while (n > 0 && (p[n - 1] == ' ' || p[n - 1] == '\n' || p[n - 1] == '\r'))
		n--;
	if (n >= len)
		n = len - 1;
	memcpy(out, p, n);
	out[n] = '\0';
	return end;
}

typedef struct {
	entity_state_t *s;
	char current[16], target[16], action[24];
	char title[64], artist[48], temperature[16], position[8], device_class[24];
	char volume[16], channel[32];
	char step[12], min_temp[12], max_temp[12], humidity[12];
	char shuffle[8], duration[16], position_s[16], position_at[40];
	char entity_id[64];
} state_ctx_t;

/* A JSON array of strings into rows of width bytes, at most max of them. */
static const char *string_array(const char *p, char *rows, size_t width, int max, int *count)
{
	if (*p != '[')
		return json_skip(p); /* null */
	p++;
	for (;;) {
		p = ws(p);
		if (*p == ']')
			return p + 1;
		char name[64];
		p = json_text(p, name, sizeof(name));
		if (!p)
			return NULL;
		if (*count < max && name[0]) {
			snprintf(rows + *count * width, width, "%s", name);
			(*count)++;
		}
		p = ws(p);
		if (*p == ',')
			p++;
	}
}

static const char *attr_member(const char *key, const char *v, void *c)
{
	state_ctx_t *ctx = c;
	static const struct { const char *key; size_t off, len; } fields[] = {
#define F(k, m) { k, offsetof(state_ctx_t, m), sizeof(((state_ctx_t *)0)->m) }
		F("current_temperature", current),
		F("temperature", target),
		F("hvac_action", action),
		F("media_title", title),
		F("media_artist", artist),
		F("current_position", position),
		F("device_class", device_class),
		F("volume_level", volume),
		F("media_channel", channel),
		F("target_temp_step", step),
		F("min_temp", min_temp),
		F("max_temp", max_temp),
		F("current_humidity", humidity),
		F("shuffle", shuffle),
		F("media_duration", duration),
		F("media_position", position_s),
		F("media_position_updated_at", position_at),
#undef F
	};
	entity_state_t *s = ctx->s;
	if (!strcmp(key, "source_list"))
		return string_array(v, s->sources[0], sizeof(s->sources[0]), MAX_SOURCES,
				    &s->source_count);
	if (!strcmp(key, "hvac_modes"))
		return string_array(v, s->modes[0], sizeof(s->modes[0]), MAX_MODES, &s->mode_count);
	if (!strcmp(key, "preset_modes"))
		return string_array(v, s->presets[0], sizeof(s->presets[0]), MAX_MODES,
				    &s->preset_count);
	if (!strcmp(key, "preset_mode"))
		return json_text(v, s->preset, sizeof(s->preset));
	if (!strcmp(key, "source"))
		return json_text(v, ctx->s->source, sizeof(ctx->s->source));
	if (!strcmp(key, "group_members"))
		return string_array(v, s->group[0], sizeof(s->group[0]), MAX_GROUP, &s->group_count);
	if (!strcmp(key, "repeat"))
		return json_text(v, s->repeat, sizeof(s->repeat));
	if (!strcmp(key, "entity_picture"))
		return json_text(v, s->picture, sizeof(s->picture));
	if (!strcmp(key, "media_album_name"))
		return json_text(v, s->album, sizeof(s->album));
	if (!strcmp(key, "friendly_name"))
		return json_text(v, ctx->s->name, sizeof(ctx->s->name));
	if (!strcmp(key, "unit_of_measurement"))
		return json_text(v, ctx->s->unit, sizeof(ctx->s->unit));
	for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++)
		if (!strcmp(key, fields[i].key))
			return json_text(v, (char *)ctx + fields[i].off, fields[i].len);
	return NULL;
}

static const char *state_member(const char *key, const char *v, void *c)
{
	state_ctx_t *ctx = c;
	if (!strcmp(key, "state"))
		return json_text(v, ctx->s->state, sizeof(ctx->s->state));
	if (!strcmp(key, "attributes"))
		return json_object(v, attr_member, ctx);
	if (!strcmp(key, "entity_id"))
		return json_text(v, ctx->entity_id, sizeof(ctx->entity_id));
	return NULL;
}

/* "2026-12-06T14:05:00.123+00:00" to seconds since 1970, -1 if it is not
 * such a time. */
static long long iso_epoch(const char *iso)
{
	int y, mo, d, hh, mm, ss = 0, oh = 0, om = 0;
	if (sscanf(iso, "%d-%d-%dT%d:%d:%d", &y, &mo, &d, &hh, &mm, &ss) < 5)
		return -1;
	const char *tz = iso + 19;
	while (*tz == '.' || (*tz >= '0' && *tz <= '9'))
		tz++;
	char sign = '+';
	if ((*tz == '+' || *tz == '-') && sscanf(tz + 1, "%d:%d", &oh, &om) == 2)
		sign = *tz;
	return epoch(y, mo, d, hh, mm, ss) + (sign == '+' ? -1 : 1) * (oh * 3600 + om * 60);
}

static int has_domain(const char *id, const char *domain)
{
	size_t n = strlen(domain);
	return !strncmp(id, domain, n) && id[n] == '.';
}

/* One state object into s; the id from the object itself when it has one.
 * Returns 0 when it does not parse. */
static const char *parse_state_at(const char *given_id, const char *json, entity_state_t *s,
				  char *id_out, int idlen)
{
	state_ctx_t ctx = { .s = s };
	memset(s, 0, sizeof(*s));
	s->shuffle = s->duration = s->position = -1;
	const char *end = json_object(json, state_member, &ctx);
	if (!end)
		return NULL;
	s->known = 1;
	const char *id = ctx.entity_id[0] ? ctx.entity_id : given_id ? given_id : "";
	if (id_out)
		snprintf(id_out, idlen, "%s", id);
	if (!strcmp(s->repeat, "null"))
		s->repeat[0] = '\0';
	if (!strcmp(s->picture, "null"))
		s->picture[0] = '\0';
	if (!strcmp(ctx.shuffle, "true") || !strcmp(ctx.shuffle, "false"))
		s->shuffle = !strcmp(ctx.shuffle, "true");
	if (ctx.duration[0] && strcmp(ctx.duration, "null"))
		s->duration = atoi(ctx.duration);
	if (ctx.position_s[0] && strcmp(ctx.position_s, "null")) {
		s->position = atoi(ctx.position_s);
		long long at = iso_epoch(ctx.position_at);
		s->position_at = at > 0 ? (time_t)at : ha_now();
	}

	/* The domain-specific bits, in the form main.c reads them. */
	if (has_domain(id, "climate")) {
		snprintf(s->extra, sizeof(s->extra), "%s/%s/%s", ctx.current, ctx.target,
			 ctx.action[0] ? ctx.action : "None");
		s->step = atof(ctx.step) > 0 ? atof(ctx.step) : 0.5f;
		s->min_temp = ctx.min_temp[0] ? atof(ctx.min_temp) : 5;
		s->max_temp = ctx.max_temp[0] ? atof(ctx.max_temp) : 30;
		s->humidity = ctx.humidity[0] && strcmp(ctx.humidity, "null")
			    ? (int)(atof(ctx.humidity) + 0.5f) : -1;
		if (!strcmp(s->preset, "null"))
			s->preset[0] = '\0';
	}
	else if (has_domain(id, "media_player")) {
		snprintf(s->extra, sizeof(s->extra), "%s / %s", ctx.title, ctx.artist);
		s->volume = ctx.volume[0] ? (int)(atof(ctx.volume) * 100 + 0.5) : -1;
		/* Radio from the favourites shows as a channel, not a source. */
		if ((!s->source[0] || !strcmp(s->source, "null")) && ctx.channel[0])
			snprintf(s->source, sizeof(s->source), "%s", ctx.channel);
		if (!strcmp(s->source, "null"))
			s->source[0] = '\0';
	} else if (has_domain(id, "weather"))
		snprintf(s->extra, sizeof(s->extra), "%s", ctx.target);
	else if (has_domain(id, "cover"))
		snprintf(s->extra, sizeof(s->extra), "%s", ctx.position);
	else if (!strcmp(ctx.device_class, "timestamp"))
		local_hhmm(s->state, s->extra, sizeof(s->extra));
	return end;
}

static int parse_state(const char *id, const char *json, entity_state_t *s)
{
	return parse_state_at(id, json, s, NULL, 0) != NULL;
}

int ha_parse_state(const char *json, char *id, int idlen, entity_state_t *s)
{
	return parse_state_at(NULL, ws(json), s, id, idlen) != NULL;
}

/* ---- weather forecast ------------------------------------------------------
 * {"service_response": {"weather.x": {"forecast": [{"datetime": ..., ...}]}}} */

typedef struct {
	const char *entity;
	forecast_t *out, cur;
	int max, count;
	char datetime[40], condition[20], temp[16], templow[16], rain[16], chance[16];
} forecast_ctx_t;

static const char *forecast_item_member(const char *key, const char *v, void *c)
{
	forecast_ctx_t *ctx = c;
	static const struct { const char *key; size_t off, len; } fields[] = {
#define G(k, m) { k, offsetof(forecast_ctx_t, m), sizeof(((forecast_ctx_t *)0)->m) }
		G("datetime", datetime), G("condition", condition), G("temperature", temp),
		G("templow", templow), G("precipitation", rain),
		G("precipitation_probability", chance),
#undef G
	};
	for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++)
		if (!strcmp(key, fields[i].key))
			return json_text(v, (char *)ctx + fields[i].off, fields[i].len);
	return NULL;
}

static const char *forecast_entity_member(const char *key, const char *v, void *c)
{
	forecast_ctx_t *ctx = c;
	if (strcmp(key, "forecast") || *v != '[')
		return NULL;
	const char *p = v + 1;
	for (;;) {
		p = ws(p);
		if (*p == ']')
			return p + 1;
		ctx->datetime[0] = ctx->condition[0] = ctx->temp[0] = '\0';
		ctx->templow[0] = ctx->rain[0] = ctx->chance[0] = '\0';
		p = json_object(p, forecast_item_member, ctx);
		if (!p)
			return NULL;
		long long when = iso_epoch(ctx->datetime);
		if (ctx->count < ctx->max && when > 0) {
			forecast_t *f = &ctx->out[ctx->count++];
			memset(f, 0, sizeof(*f));
			f->when = (time_t)when;
			snprintf(f->condition, sizeof(f->condition), "%s", ctx->condition);
			f->temp = atof(ctx->temp);
			f->templow = ctx->templow[0] && strcmp(ctx->templow, "null")
				   ? atof(ctx->templow) : NAN;
			f->rain = atof(ctx->rain);
			f->rain_chance = ctx->chance[0] && strcmp(ctx->chance, "null")
				       ? atoi(ctx->chance) : -1;
		}
		p = ws(p);
		if (*p == ',')
			p++;
	}
}

static const char *forecast_response_member(const char *key, const char *v, void *c)
{
	forecast_ctx_t *ctx = c;
	if (strcmp(key, ctx->entity))
		return NULL;
	return json_object(v, forecast_entity_member, ctx);
}

static const char *forecast_top_member(const char *key, const char *v, void *c)
{
	if (strcmp(key, "service_response"))
		return NULL;
	return json_object(v, forecast_response_member, c);
}

int ha_fetch_forecast(const config_t *cfg, const char *entity_id, const char *type,
		      forecast_t *out, int max, int *count)
{
	*count = 0;
	char json[192];
	snprintf(json, sizeof(json), "{\"entity_id\":\"%s\",\"type\":\"%s\"}", entity_id, type);
	static char body[RESP_MAX];
	int status = http(cfg, "POST", "/api/services/weather/get_forecasts?return_response",
			  json, body, sizeof(body));
	if (status != 200)
		return status;
	forecast_ctx_t ctx = { .entity = entity_id, .out = out, .max = max };
	if (!json_object(body, forecast_top_member, &ctx))
		return -7;
	*count = ctx.count;
	return status;
}

static const char *config_member(const char *key, const char *v, void *c)
{
	if (strcmp(key, "time_zone"))
		return NULL;
	return json_text(v, c, 64);
}

int ha_fetch_timezone(const config_t *cfg)
{
	static char body[RESP_MAX];
	int status = http(cfg, "GET", "/api/config", NULL, body, sizeof(body));
	if (status != 200)
		return status;
	if (cfg->timezone[0]) { /* a POSIX rule from config.ini wins */
		set_tz(cfg->timezone);
		return status;
	}
	char zone[64] = "";
	json_object(body, config_member, zone);
	for (size_t i = 0; i < sizeof(zones) / sizeof(zones[0]); i++)
		if (!strcmp(zone, zones[i].zone)) {
			set_tz(zones[i].rule);
			return status;
		}
	/* A zone not in the table: take today's offset from the console's own
	 * clock, assuming it runs on local time. No DST changes then. */
	long off = -clock_delta;
	int hours = (off + (off >= 0 ? 1800 : -1800)) / 3600;
	char rule[16];
	snprintf(rule, sizeof(rule), "LOC%d", -hours);
	set_tz(rule);
	return -8;
}

int ha_fetch(const config_t *cfg, entity_state_t *out)
{
	static char body[RESP_MAX];
	for (int i = 0; i < cfg->entity_count; i++) {
		const char *id = cfg->entities[i];
		char path[96];
		snprintf(path, sizeof(path), "/api/states/%s", id);
		int status = http(cfg, "GET", path, NULL, body, sizeof(body));
		if (status == 404)
			continue; /* shown as missing */
		if (status != 200)
			return status;
		parse_state(id, body, &out[i]);
	}
	return 200;
}
