/*
 * axis-import-disc.h - DVD disc folders in a download: the jobs that
 * assemble a title, and what a person may do about a disc
 * (dvd-disc-folders)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The import recognises a disc folder, lists its titles and decides which
 * one is the film (axis-import-private.h, axis-import-disc.c).  This is what
 * the rest of the daemon reaches: the job that assembles a title on this
 * server, the worker API's hooks for one assembled on a worker, and the
 * actions on an import's page.
 */

#ifndef AXIS_IMPORT_DISC_H
#define AXIS_IMPORT_DISC_H

#include <glib.h>

#include "api/axis-worker-api.h"
#include "db/axis-db-conn.h"
#include "import/axis-import.h"
#include "jobs/axis-job-context.h"

G_BEGIN_DECLS

/**
 * axis_import_disc_run_here:
 * @row_id: the title's import_disc_title row (an import.disc job's
 *   "disc_title")
 *
 * Assembles a DVD title on this server, as a worker would: the parts opened
 * as the plan recorded them, the output made in the work area of the
 * download's disk, measured, and kept with the title for the import to
 * judge; the import's job is queued.  A failure is the title's (recorded,
 * the import told), not the job's.  FALSE only for a database failure.
 */
gboolean
axis_import_disc_run_here(
	AxisImport      *self,
	gint64           row_id,
	AxisJobContext  *context,
	GError         **error
);

/**
 * axis_import_disc_check:
 * @row_id: the title's import_disc_title row (an import.disc.check job's
 *   "disc_title")
 *
 * This server's check of a title a worker assembled: the file in the work
 * area, by the name this server gave the job (a plain file of one name, the
 * size the worker reported), bound to the worker's digests (its samples,
 * and every byte unless convert.confirm_whole_file is off); then measured
 * here: ffprobe's reading always (length, streams and languages, chapters,
 * size), the whole decode here when convert.checks_where keeps checks on
 * this server (else the worker's, bound by the digests).  The title is then
 * assembled with this server's evidence, or failed (its output removed); the
 * import is queued.  FALSE for a database failure, or when the file cannot
 * be read now (the job is tried again).
 */
gboolean
axis_import_disc_check(
	AxisImport      *self,
	gint64           row_id,
	AxisJobContext  *context,
	GError         **error
);

/**
 * axis_import_disc_stop:
 * @conn: in the transaction that ends the import (dismissed, assigned to
 *   another title, its download deleted)
 * @why: the titles' reason
 *
 * Stops the import's titles: their jobs cancelled (a worker learns at its
 * next heartbeat and removes its output; a job of this server is cancelled
 * as any job is), and every title not placed failed with @why, so that
 * nothing of them is taken later and their outputs are no longer accounted
 * for.  Call axis_import_disc_drop_outputs() after the commit.
 */
gboolean
axis_import_disc_stop(
	AxisDbConn   *conn,
	gint64        import_id,
	const gchar  *why,
	GError      **error
);

/* Removes the work-area outputs of the import's failed titles that no job
 * still writes (what cannot be removed now is the tidy job's). */
void
axis_import_disc_drop_outputs(
	AxisImport *self,
	gint64      import_id
);

/* The worker API's hooks for disc.assemble (axis_worker_api_set_disc()). */
const AxisWorkerDiscHooks *
axis_import_disc_worker_hooks(void);

/**
 * axis_import_disc_choose:
 * @folder: the disc folder (its stored place in the download, as the page
 *   lists it)
 * @titles: (array length=n_titles): the titles to assemble: one, the
 *   film's, for a movie; those to assign to episodes for a series
 * @user: who (recorded)
 *
 * Refused (AXIS_IMPORT_ERROR_REFUSED) for an import that is not blocked or
 * waiting, a folder that is not one of its DVD folders, a title it does not
 * have or cannot assemble, and while a title of it is being assembled.  For a
 * movie the choice replaces the earlier one.  The import's job is queued.
 */
gboolean
axis_import_disc_choose(
	AxisImport   *self,
	gint64        import_id,
	const gchar  *folder,
	const guint  *titles,
	guint         n_titles,
	const gchar  *user,
	GError      **error
);

/**
 * axis_import_disc_here:
 *
 * A person asks for the import's titles that wait to be assembled on this
 * server.  Refused (AXIS_IMPORT_ERROR_REFUSED) when convert.checks_where is
 * worker_only, or when nothing waits.  The import's job is queued.
 */
gboolean
axis_import_disc_here(
	AxisImport   *self,
	gint64        import_id,
	const gchar  *user,
	GError      **error
);

/* Whether a person may ask for an assembly on this server
 * (convert.checks_where is not worker_only). */
gboolean
axis_import_disc_here_allowed(AxisImport *self);

G_END_DECLS

#endif /* AXIS_IMPORT_DISC_H */
