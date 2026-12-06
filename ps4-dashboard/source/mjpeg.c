/* An MJPEG stream over plain HTTP; see mjpeg.h. */
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mjpeg.h"
#include "net.h"

#define BUF_MAX (1024 * 1024) /* well over one 880x880 frame */

static void base64(const char *in, char *out, int max)
{
	static const char t[] =
		"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	int n = (int)strlen(in), o = 0;
	for (int i = 0; i < n && o + 5 < max; i += 3) {
		unsigned v = (unsigned char)in[i] << 16;
		if (i + 1 < n) v |= (unsigned char)in[i + 1] << 8;
		if (i + 2 < n) v |= (unsigned char)in[i + 2];
		out[o++] = t[v >> 18 & 63];
		out[o++] = t[v >> 12 & 63];
		out[o++] = i + 1 < n ? t[v >> 6 & 63] : '=';
		out[o++] = i + 2 < n ? t[v & 63] : '=';
	}
	out[o] = '\0';
}

/* http://host[:port]/path into its parts. */
static int parse_url(const char *url, char *host, int hostlen, int *port, char *path,
		     int pathlen)
{
	if (strncmp(url, "http://", 7))
		return -1;
	const char *h = url + 7, *slash = strchr(h, '/'), *colon = strchr(h, ':');
	if (!slash)
		slash = h + strlen(h);
	*port = 80;
	const char *hend = slash;
	if (colon && colon < slash) {
		*port = atoi(colon + 1);
		hend = colon;
	}
	if (hend - h <= 0 || hend - h >= hostlen)
		return -1;
	memcpy(host, h, hend - h);
	host[hend - h] = '\0';
	snprintf(path, pathlen, "%s", *slash ? slash : "/");
	return 0;
}

static int open_socket(const char *host, int port)
{
	struct in_addr addr;
	if (!inet_aton(host, &addr)) {
		struct hostent *he = gethostbyname(host);
		if (!he || he->h_addrtype != AF_INET || !he->h_addr_list[0])
			return -2;
		memcpy(&addr, he->h_addr_list[0], sizeof(addr));
	}
	int s = socket(AF_INET, SOCK_STREAM, 0);
	if (s < 0)
		return -3;
	struct sockaddr_in sa;
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = htons(port);
	sa.sin_addr = addr;
	if (net_connect(s, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
		close(s);
		return -4;
	}
	return s;
}

static int send_all(int s, const char *p, int len)
{
	while (len > 0) {
		int n = send(s, p, len, 0);
		if (n <= 0)
			return -1;
		p += n;
		len -= n;
	}
	return 0;
}

/* Where the next SOI (FF D8) or EOI (FF D9) marker is from i, or -1. */
static int find_marker(const unsigned char *b, int i, int n, unsigned char m)
{
	for (; i + 1 < n; i++)
		if (b[i] == 0xff && b[i + 1] == m)
			return i;
	return -1;
}

int mjpeg_run(const char *url, const char *user, const char *password,
	      mjpeg_wanted_fn wanted, mjpeg_frame_fn on_frame)
{
	char host[96], path[256];
	int port;
	if (parse_url(url, host, sizeof(host), &port, path, sizeof(path)) < 0)
		return -1;
	int s = open_socket(host, port);
	if (s < 0)
		return s;

	static char req[768], login[256], auth[400];
	auth[0] = '\0';
	if (user && *user) {
		snprintf(login, sizeof(login), "%s:%s", user, password ? password : "");
		char b64[360];
		base64(login, b64, sizeof(b64));
		snprintf(auth, sizeof(auth), "Authorization: Basic %s\r\n", b64);
		memset(login, 0, sizeof(login));
	}
	int rl = snprintf(req, sizeof(req),
			  "GET %s HTTP/1.1\r\nHost: %s:%d\r\n%sConnection: close\r\n\r\n", path,
			  host, port, auth);
	memset(auth, 0, sizeof(auth));
	int sent = send_all(s, req, rl);
	memset(req, 0, sizeof(req));
	if (sent < 0) {
		close(s);
		return -5;
	}

	unsigned char *buf = malloc(BUF_MAX);
	if (!buf) {
		close(s);
		return -6;
	}
	int n = 0, header_done = 0, result = 0;
	int soi = -1, scan = 0;
	while (wanted()) {
		struct pollfd p = { s, POLLIN, 0 };
		int r = poll(&p, 1, 200);
		if (r < 0) {
			result = -7;
			break;
		}
		if (r == 0)
			continue;
		if (n >= BUF_MAX) { /* no frame end in a whole buffer: start over */
			n = 0;
			soi = -1;
			scan = 0;
		}
		int got = recv(s, buf + n, BUF_MAX - n, 0);
		if (got <= 0) {
			result = -8;
			break;
		}
		n += got;

		if (!header_done) {
			unsigned char *end = NULL;
			for (int i = 0; i + 3 < n; i++)
				if (!memcmp(buf + i, "\r\n\r\n", 4)) {
					end = buf + i + 4;
					break;
				}
			if (!end)
				continue;
			int status = 0;
			sscanf((char *)buf, "HTTP/%*s %d", &status);
			if (status != 200) {
				result = status == 401 ? -401 : -status;
				break;
			}
			header_done = 1;
			n -= (int)(end - buf);
			memmove(buf, end, n);
		}

		/* Every whole JPEG in the buffer; only the newest is shown. */
		int last_start = -1, last_end = -1;
		for (;;) {
			if (soi < 0) {
				soi = find_marker(buf, scan, n, 0xd8);
				if (soi < 0) {
					scan = n > 0 ? n - 1 : 0;
					break;
				}
				scan = soi + 2;
			}
			int eoi = find_marker(buf, scan, n, 0xd9);
			if (eoi < 0) {
				scan = n > 0 ? n - 1 : 0;
				break;
			}
			last_start = soi;
			last_end = eoi + 2;
			soi = -1;
			scan = last_end;
		}
		if (last_start >= 0 && on_frame(buf + last_start, last_end - last_start))
			break;
		/* Keep only what may still become a frame. */
		int keep_from = soi >= 0 ? soi : scan;
		if (keep_from > 0) {
			n -= keep_from;
			memmove(buf, buf + keep_from, n);
			if (soi >= 0)
				soi = 0;
			scan -= keep_from;
			if (scan < 0)
				scan = 0;
		}
	}
	free(buf);
	close(s);
	return result;
}
