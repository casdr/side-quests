/* A small websocket client for Home Assistant: text frames only, masked
 * on the way out as the protocol wants, ping every 30 seconds. */
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#include "net.h"
#include "platform.h"
#include "ws.h"

#define MSG_MAX (256 * 1024)

static int sock = -1;

static int send_all(const void *buf, int len)
{
	const char *p = buf;
	while (len > 0) {
		int n = send(sock, p, len, 0);
		if (n <= 0)
			return -1;
		p += n;
		len -= n;
	}
	return 0;
}

/* Reads exactly len bytes, waiting at most timeout_ms for the first. */
static int recv_all(void *buf, int len)
{
	char *p = buf;
	while (len > 0) {
		int n = recv(sock, p, len, 0);
		if (n <= 0)
			return -1;
		p += n;
		len -= n;
	}
	return 0;
}

static int send_frame(int opcode, const char *data, int len)
{
	unsigned char hdr[14];
	int h = 0;
	hdr[h++] = 0x80 | opcode;
	if (len < 126) {
		hdr[h++] = 0x80 | len;
	} else if (len < 65536) {
		hdr[h++] = 0x80 | 126;
		hdr[h++] = len >> 8;
		hdr[h++] = len & 255;
	} else {
		hdr[h++] = 0x80 | 127;
		for (int i = 7; i >= 0; i--)
			hdr[h++] = i < 4 ? (len >> (i * 8)) & 255 : 0;
	}
	unsigned char mask[4];
	for (int i = 0; i < 4; i++)
		mask[i] = rand() & 255;
	memcpy(hdr + h, mask, 4);
	h += 4;
	if (send_all(hdr, h) < 0)
		return -1;
	char chunk[1024];
	for (int off = 0; off < len; off += sizeof(chunk)) {
		int n = len - off < (int)sizeof(chunk) ? len - off : (int)sizeof(chunk);
		for (int i = 0; i < n; i++)
			chunk[i] = data[off + i] ^ mask[(off + i) & 3];
		if (send_all(chunk, n) < 0)
			return -1;
	}
	return 0;
}

static int send_text(const char *s)
{
	return send_frame(1, s, strlen(s));
}

/* One whole message into buf (NUL-ended). Returns its length, 0 when
 * nothing arrived within the wait, -1 on a closed or broken connection,
 * -2 for a message too big (skipped). */
static int read_message(char *buf, int max, int wait_ms)
{
	struct pollfd p = { sock, POLLIN, 0 };
	if (poll(&p, 1, wait_ms) <= 0)
		return 0;
	int total = 0, too_big = 0;
	for (;;) {
		unsigned char h[2];
		if (recv_all(h, 2) < 0)
			return -1;
		int fin = h[0] & 0x80, op = h[0] & 15;
		unsigned long long len = h[1] & 127;
		if (len == 126) {
			unsigned char e[2];
			if (recv_all(e, 2) < 0)
				return -1;
			len = e[0] << 8 | e[1];
		} else if (len == 127) {
			unsigned char e[8];
			if (recv_all(e, 8) < 0)
				return -1;
			len = 0;
			for (int i = 0; i < 8; i++)
				len = len << 8 | e[i];
		}
		unsigned char mask[4] = {0};
		if (h[1] & 0x80 && recv_all(mask, 4) < 0)
			return -1;

		if (op >= 8) { /* control frames: small, never fragmented */
			char ctl[128];
			if (len > sizeof(ctl) || recv_all(ctl, (int)len) < 0)
				return -1;
			if (op == 8)
				return -1;
			if (op == 9 && send_frame(10, ctl, (int)len) < 0)
				return -1;
			continue;
		}
		/* Text or a continuation of it. */
		while (len > 0) {
			char skip[4096];
			if (!too_big && total + len < (unsigned long long)max) {
				if (recv_all(buf + total, (int)len) < 0)
					return -1;
				for (unsigned long long i = 0; i < len; i++)
					buf[total + i] ^= mask[i & 3];
				total += (int)len;
				len = 0;
			} else {
				too_big = 1;
				int n = len > sizeof(skip) ? (int)sizeof(skip) : (int)len;
				if (recv_all(skip, n) < 0)
					return -1;
				len -= n;
			}
		}
		if (fin)
			break;
	}
	if (too_big)
		return -2;
	buf[total] = '\0';
	return total;
}

static int open_socket(const config_t *cfg)
{
	struct in_addr addr;
	if (!inet_aton(cfg->host, &addr)) {
		struct hostent *he = gethostbyname(cfg->host);
		if (!he || he->h_addrtype != AF_INET || !he->h_addr_list[0])
			return -2;
		memcpy(&addr, he->h_addr_list[0], sizeof(addr));
	}
	sock = socket(AF_INET, SOCK_STREAM, 0);
	if (sock < 0)
		return -3;
	struct sockaddr_in sa;
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = htons(cfg->port);
	sa.sin_addr = addr;
	if (net_connect(sock, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
		close(sock);
		sock = -1;
		return -4;
	}
	return 0;
}

/* The HTTP upgrade. The key need not be secret, only fresh enough. */
static int handshake(const config_t *cfg)
{
	char req[512];
	int n = snprintf(req, sizeof(req),
		"GET /api/websocket HTTP/1.1\r\n"
		"Host: %s:%d\r\n"
		"Upgrade: websocket\r\n"
		"Connection: Upgrade\r\n"
		"Sec-WebSocket-Key: cHM0LWhhLWRhc2hib2FyZA==\r\n"
		"Sec-WebSocket-Version: 13\r\n"
		"User-Agent: ps4-ha-dashboard\r\n"
		"\r\n", cfg->host, cfg->port);
	if (send_all(req, n) < 0)
		return -5;
	/* Byte by byte up to the blank line, so no frame data is eaten. */
	char resp[1024];
	int len = 0;
	while (len < (int)sizeof(resp) - 1) {
		if (recv_all(resp + len, 1) < 0)
			return -6;
		len++;
		if (len >= 4 && !memcmp(resp + len - 4, "\r\n\r\n", 4))
			break;
	}
	resp[len] = '\0';
	int status = 0;
	if (sscanf(resp, "HTTP/%*d.%*d %d", &status) != 1)
		return -6;
	return status == 101 ? 0 : status;
}

/* subscribe_entities works for any user (subscribe_trigger needs an admin
 * token). It sends each entity once in full ("a") and from then on only
 * what changed ("c": "+" for new values, "-" for attributes gone), so the
 * attributes are kept here as JSON text and merged. */
static int subscribe(char (*ids)[64], int n)
{
	static char msg[MAX_ENTITIES * 72 + 128];
	int len = snprintf(msg, sizeof(msg),
			   "{\"id\":1,\"type\":\"subscribe_entities\",\"entity_ids\":[");
	for (int i = 0; i < n; i++)
		len += snprintf(msg + len, sizeof(msg) - len, "%s\"%s\"", i ? "," : "", ids[i]);
	snprintf(msg + len, sizeof(msg) - len, "]}");
	return send_text(msg);
}

/* ---- just enough JSON: spans of the message text ------------------------- */

static const char *skip_ws(const char *p)
{
	while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')
		p++;
	return p;
}

/* The end of the value at p, NULL when it is malformed. */
static const char *skip_value(const char *p)
{
	p = skip_ws(p);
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
				p = skip_value(p);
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

typedef struct {
	const char *key;  /* inside the quotes, keylen long */
	int keylen;
	const char *val;  /* the raw value text */
	int vallen;
} member_t;

/* Steps through an object: call with *p on '{' first, then again until it
 * returns 0. */
static int next_member(const char **p, member_t *m)
{
	const char *s = skip_ws(*p);
	if (*s == '{' || *s == ',')
		s = skip_ws(s + 1);
	if (*s != '"')
		return 0;
	const char *k = s + 1, *ke = k;
	while (*ke && *ke != '"')
		ke += *ke == '\\' && ke[1] ? 2 : 1;
	if (!*ke)
		return 0;
	s = skip_ws(ke + 1);
	if (*s != ':')
		return 0;
	const char *v = skip_ws(s + 1), *ve = skip_value(v);
	if (!ve)
		return 0;
	m->key = k;
	m->keylen = ke - k;
	m->val = v;
	m->vallen = ve - v;
	*p = ve;
	return 1;
}

static int key_is(const member_t *m, const char *k)
{
	return (int)strlen(k) == m->keylen && !memcmp(m->key, k, m->keylen);
}

/* The member k of the object at obj, or 0. */
static int member(const char *obj, const char *k, member_t *out)
{
	const char *p = obj;
	if (*skip_ws(p) != '{')
		return 0;
	member_t m;
	while (next_member(&p, &m))
		if (key_is(&m, k)) {
			*out = m;
			return 1;
		}
	return 0;
}

/* ---- the entities' states -------------------------------------------------- */

typedef struct {
	char state[256];   /* the raw JSON value */
	char *attrs;       /* a JSON object, malloc'd */
} kept_t;

static kept_t kept[MAX_ENTITIES];

static void keep_reset(void)
{
	for (int i = 0; i < MAX_ENTITIES; i++) {
		free(kept[i].attrs);
		kept[i].attrs = NULL;
		kept[i].state[0] = '\0';
	}
}

/* Is key one of the update's members or in the removed list? */
static int replaced(const char *key, int keylen, const char *add, int addlen,
		    const char *gone, int gonelen)
{
	member_t m;
	if (add) {
		const char *p = add;
		while (p < add + addlen && next_member(&p, &m))
			if (m.keylen == keylen && !memcmp(m.key, key, keylen))
				return 1;
	}
	if (gone) { /* ["a","b"] */
		for (const char *p = gone; p < gone + gonelen; p++)
			if (*p == '"' && !strncmp(p + 1, key, keylen) && p[1 + keylen] == '"')
				return 1;
	}
	return 0;
}

/* The kept attributes with add's members put in and gone's taken out. */
static void merge_attrs(kept_t *k, const char *add, int addlen, const char *gone, int gonelen)
{
	const char *old = k->attrs ? k->attrs : "{}";
	size_t cap = strlen(old) + addlen + 4;
	char *out = malloc(cap), *o = out;
	if (!out)
		return;
	*o++ = '{';
	member_t m;
	const char *p = old;
	while (next_member(&p, &m)) {
		if (replaced(m.key, m.keylen, add, addlen, gone, gonelen))
			continue;
		if (o > out + 1)
			*o++ = ',';
		int n = (m.val + m.vallen) - (m.key - 1);
		memcpy(o, m.key - 1, n);
		o += n;
	}
	if (add) {
		p = add;
		while (p < add + addlen && next_member(&p, &m)) {
			if (o > out + 1)
				*o++ = ',';
			int n = (m.val + m.vallen) - (m.key - 1);
			memcpy(o, m.key - 1, n);
			o += n;
		}
	}
	*o++ = '}';
	*o = '\0';
	free(k->attrs);
	k->attrs = out;
}

static void emit(char (*ids)[64], int idx, ws_state_fn on_state)
{
	static char json[MSG_MAX];
	static entity_state_t st;
	kept_t *k = &kept[idx];
	snprintf(json, sizeof(json), "{\"entity_id\":\"%s\",\"state\":%s,\"attributes\":%s}",
		 ids[idx], k->state[0] ? k->state : "null", k->attrs ? k->attrs : "{}");
	char id[64];
	if (ha_parse_state(json, id, sizeof(id), &st))
		on_state(ids[idx], &st);
}

static int index_of(char (*ids)[64], int n, const member_t *m)
{
	for (int i = 0; i < n; i++)
		if ((int)strlen(ids[i]) == m->keylen && !memcmp(ids[i], m->key, m->keylen))
			return i;
	return -1;
}

static void set_state(kept_t *k, const member_t *s)
{
	int n = s->vallen < (int)sizeof(k->state) - 1 ? s->vallen : (int)sizeof(k->state) - 1;
	memcpy(k->state, s->val, n);
	k->state[n] = '\0';
}

/* {"id":1,"type":"event","event":{"a":{...}} or {"c":{...}}} */
static void handle_event(const char *msg, char (*ids)[64], int n, ws_state_fn on_state)
{
	member_t ev, part, ent, x;
	if (!member(msg, "event", &ev))
		return;
	if (member(ev.val, "a", &part)) {
		const char *p = part.val;
		while (next_member(&p, &ent)) {
			int idx = index_of(ids, n, &ent);
			if (idx < 0)
				continue;
			kept_t *k = &kept[idx];
			if (member(ent.val, "s", &x))
				set_state(k, &x);
			free(k->attrs);
			k->attrs = NULL;
			if (member(ent.val, "a", &x))
				merge_attrs(k, x.val, x.vallen, NULL, 0);
			emit(ids, idx, on_state);
		}
	}
	if (member(ev.val, "c", &part)) {
		const char *p = part.val;
		while (next_member(&p, &ent)) {
			int idx = index_of(ids, n, &ent);
			if (idx < 0)
				continue;
			kept_t *k = &kept[idx];
			member_t plus, minus, add = {0}, gone = {0};
			int has_plus = member(ent.val, "+", &plus);
			int has_minus = member(ent.val, "-", &minus);
			if (has_plus && member(plus.val, "s", &x))
				set_state(k, &x);
			int has_add = has_plus && member(plus.val, "a", &add);
			int has_gone = has_minus && member(minus.val, "a", &gone);
			if (has_add || has_gone)
				merge_attrs(k, has_add ? add.val : NULL, has_add ? add.vallen : 0,
					    has_gone ? gone.val : NULL, has_gone ? gone.vallen : 0);
			emit(ids, idx, on_state);
		}
	}
}

int ws_run(const config_t *cfg, char (*ids)[64], int n, volatile int *stop,
	   ws_state_fn on_state, ws_connected_fn on_connected)
{
	static char buf[MSG_MAX];
	keep_reset();
	int r = open_socket(cfg);
	if (r < 0)
		return r;
	/* Reads block for at most this long; poll() decides when to read. */
	struct timeval tv = { 10, 0 };
	setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

	r = handshake(cfg);
	int subscribed = 0, ping_id = 100;
	time_t last_rx = time(NULL), last_ping = time(NULL);
	while (r == 0 && !*stop) {
		int len = read_message(buf, sizeof(buf), 500);
		time_t now = time(NULL);
		if (len == -1) {
			r = -6;
			break;
		}
		if (len != 0)
			last_rx = now;
		if (len > 0) {
			if (strstr(buf, "\"auth_required\"")) {
				char auth[400];
				snprintf(auth, sizeof(auth),
					 "{\"type\":\"auth\",\"access_token\":\"%s\"}", cfg->token);
				if (send_text(auth) < 0)
					r = -5;
			} else if (strstr(buf, "\"auth_invalid\"")) {
				r = -401;
			} else if (strstr(buf, "\"auth_ok\"")) {
				if (subscribe(ids, n) < 0)
					r = -5;
			} else if (!subscribed && strstr(buf, "\"type\":\"result\"") &&
				   strstr(buf, "\"id\":1,")) {
				if (!strstr(buf, "\"success\":true")) {
					plat_log("websocket subscribe: %.300s", buf);
					r = -7;
				} else {
					subscribed = 1;
					if (on_connected)
						on_connected(1);
				}
			} else if (subscribed && strstr(buf, "\"type\":\"event\"")) {
				handle_event(buf, ids, n, on_state);
			}
		}
		if (subscribed && now - last_ping >= 30) {
			char ping[48];
			snprintf(ping, sizeof(ping), "{\"id\":%d,\"type\":\"ping\"}", ping_id++);
			if (send_text(ping) < 0)
				r = -5;
			last_ping = now;
		}
		if (now - last_rx > 75)
			r = -6; /* not even the pong came back */
	}
	if (subscribed && on_connected)
		on_connected(0);
	close(sock);
	sock = -1;
	return r;
}
