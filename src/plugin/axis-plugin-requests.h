/*
 * axis-plugin-requests.h - what a plugin may ask Axis to do (host->request())
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef AXIS_PLUGIN_REQUESTS_H
#define AXIS_PLUGIN_REQUESTS_H

#include <glib.h>

#include "db/axis-db-pool.h"
#include "library/axis-library.h"
#include "modules/movies/axis-movies.h"
#include "modules/tv/axis-tv.h"

G_BEGIN_DECLS

/**
 * AxisPluginRequests:
 * @lock: held while a request is under way and while the fields change
 *   (zero: ready)
 * @pool: the database
 * @library: (nullable): for "scan"
 * @movies: (nullable): for "search" of "movie:ID"
 * @tv: (nullable): for "search" of "series:ID"
 *
 * What a plugin's requests reach.  Owned by the daemon, which sets the
 * fields as it makes them (under @lock once plugins may call) and takes
 * them away with axis_plugin_requests_end().
 */
typedef struct
{
	GMutex       lock;
	AxisDbPool  *pool;
	AxisLibrary *library;
	AxisMovies  *movies;
	AxisTv      *tv;
} AxisPluginRequests;

/**
 * axis_plugin_requests_ask:
 * @what: "scan" or "search"
 * @subject: a library folder's name (scan), "movie:ID" or "series:ID"
 *   (search)
 * @data: the #AxisPluginRequests
 *
 * The manager's request callback, on a plugin thread.  A search is one of
 * Axis's own, scheduled searches and not a person's Search now: it ends no
 * hold, it is paced as those are, and a title that is not due (not
 * monitored, or its next search is later) is not searched.
 *
 * Returns: whether it was asked for
 */
gboolean
axis_plugin_requests_ask(
	const gchar *what,
	const gchar *subject,
	gpointer     data
);

/**
 * axis_plugin_requests_end:
 *
 * Takes away what a request could reach, waiting for one under way.  The
 * pool stays: an abandoned call may still use it.
 */
void
axis_plugin_requests_end(AxisPluginRequests *to);

G_END_DECLS

#endif /* AXIS_PLUGIN_REQUESTS_H */
