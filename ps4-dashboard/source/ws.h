#ifndef WS_H
#define WS_H

#include "config.h"
#include "ha.h"

/* Home Assistant's websocket API: one subscribe_entities on the entities in
 * ids, so every change to them (state or attribute) arrives as it happens.
 *
 * ws_run connects, logs in and calls on_state for each change until *stop
 * is set or the connection drops. on_connected(1) once subscribed,
 * on_connected(0) when it ends. Returns 0 after a stop, else a negative
 * error (-401: token refused). */
typedef void (*ws_state_fn)(const char *id, const entity_state_t *s);
typedef void (*ws_connected_fn)(int connected);

int ws_run(const config_t *cfg, char (*ids)[64], int n, volatile int *stop,
	   ws_state_fn on_state, ws_connected_fn on_connected);

#endif
