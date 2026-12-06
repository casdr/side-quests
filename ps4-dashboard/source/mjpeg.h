#ifndef MJPEG_H
#define MJPEG_H

/* An MJPEG stream over HTTP (multipart/x-mixed-replace, as go2rtc's
 * /api/stream.mjpeg sends it).
 *
 * mjpeg_run connects to url (http://host[:port]/path), logs in with HTTP
 * Basic when user is not empty, and calls on_frame with the newest whole
 * JPEG each time more arrived. Frames that came in while on_frame was busy
 * are skipped, so it never falls behind. It stops when wanted() returns 0,
 * on_frame returns nonzero or the connection ends, and closes the socket,
 * which ends the stream at the other side too.
 *
 * Returns 0 after a stop, -401 when the login was refused, else another
 * negative value. */
typedef int (*mjpeg_frame_fn)(const unsigned char *jpeg, int len);
typedef int (*mjpeg_wanted_fn)(void);

int mjpeg_run(const char *url, const char *user, const char *password,
	      mjpeg_wanted_fn wanted, mjpeg_frame_fn on_frame);

#endif
