/*
 * axis-access-log.h - one line in access.log or api.log for each request a
 * listener answers
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (log-files.)  Installed on a listener, it watches the server from outside,
 * through the signals libsoup gives, as the request limits do
 * (web/axis-web-limits.h): "request-started" (a request's first byte) begins
 * a record on the message, each "wrote-body-data" adds the bytes written,
 * and "request-finished" or "request-aborted" writes the line, once, through
 * the installed log files (core/axis-log-files.h).  So a request is logged
 * whatever answered it: a page, a refusal of the start-up gate or of the
 * limits, a 404, and an event stream once, when it ends, with how long it
 * lasted.  A refusal the limits write themselves, on a connection they take
 * from libsoup, is logged by axis_access_log_refused().
 *
 * What a line holds is in core/axis-log-files.h
 * (axis_log_files_format_access()): never a query string, a header, a
 * cookie or a body; the path only, with the part of it that is a secret
 * masked.  Who sent it is what the middleware noted
 * (axis_access_log_note()); a request answered before that is the client
 * the limits see, which follows the trusted proxies.
 *
 * Every function runs on the listener's main loop.  Nothing here is of the
 * daemon's: the request portal can use it as it is.
 */

#ifndef AXIS_ACCESS_LOG_H
#define AXIS_ACCESS_LOG_H

#include <glib.h>
#include <htmx-glib.h>
#include <libsoup/soup.h>

#include "core/axis-log-files.h"

G_BEGIN_DECLS

/* Whether a request at @path that was answered @status is routine (static
 * files, the icons, a probe's success) and left out. */
typedef gboolean (*AxisAccessLogRoutineFunc)(
	const gchar *path,
	guint        status
);

typedef struct
{
	AxisLogStream            stream;	/* where a request's line goes */
	const gchar             *api_prefix;	/* nullable: a path under it goes to api.log */
	const gchar *const      *secret_prefixes;	/* nullable: see axis_log_files_mask_path() */
	AxisAccessLogRoutineFunc routine;	/* nullable: nothing is left out */
} AxisAccessLogOptions;

/* Installs the access log on @server (once; the options are copied). */
void
axis_access_log_install(
	HtmxServer                 *server,
	const AxisAccessLogOptions *options
);

/**
 * axis_access_log_note:
 * @message: the request
 * @user: (nullable): who is signed in, %NULL to leave it as it is
 * @client: (nullable): the client's address, %NULL to leave it as it is
 * @caller: (nullable): for api.log, "worker:<name>" or "portal:<id>", %NULL
 *   to leave it as it is
 *
 * What the request's line says of who sent it.  Nothing when no access log
 * watches @message's listener.
 */
void
axis_access_log_note(
	SoupServerMessage *message,
	const gchar       *user,
	const gchar       *client,
	const gchar       *caller
);

/* Whether a listener's access log was installed with every request, the
 * routine ones too (log.access_routine), for the page Log files. */
gboolean
axis_access_log_logs_routine(void);

/* Says that the request of @message is routine, whatever its path: one a
 * client makes every few seconds and that changed nothing (a worker's claim
 * that was given nothing to do).  Its line is left out when it is answered
 * 2xx, as a static file's is, unless the listener logs routine requests too
 * (log.access_routine); one that fails is always written. */
void
axis_access_log_routine(SoupServerMessage *message);

/* A refusal about to be written straight to the connection, which libsoup
 * then no longer reports: its line, now, with @bytes the refusal's body. */
void
axis_access_log_refused(
	SoupServerMessage *message,
	guint              status,
	gsize              bytes
);

G_END_DECLS

#endif /* AXIS_ACCESS_LOG_H */
