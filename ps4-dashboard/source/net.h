/* POSIX sockets, plus a connect() that gives up instead of hanging. */
#ifndef NET_H
#define NET_H

#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

/* connect() with a time-out, so an unreachable host does not hang a
 * worker for minutes. */
int net_connect(int sock, const struct sockaddr *addr, socklen_t len);

#endif
