/* See net.h. */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/time.h>

#include "net.h"

/* connect() that gives up after 4 seconds, and answers that may take 15. */
int net_connect(int sock, const struct sockaddr *addr, socklen_t len)
{
	struct timeval tv = { 15, 0 };
	setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

	int flags = fcntl(sock, F_GETFL, 0);
	if (flags < 0 || fcntl(sock, F_SETFL, flags | O_NONBLOCK) < 0)
		return connect(sock, addr, len);
	int r = connect(sock, addr, len);
	if (r < 0 && errno == EINPROGRESS) {
		struct pollfd p = { sock, POLLOUT, 0 };
		r = -1;
		if (poll(&p, 1, 4000) == 1) {
			int err = 0;
			socklen_t el = sizeof(err);
			if (getsockopt(sock, SOL_SOCKET, SO_ERROR, &err, &el) == 0 && err == 0)
				r = 0;
		}
	}
	fcntl(sock, F_SETFL, flags);
	return r;
}
