/*
 * axis-conversion-trial-file.c - a kept trial's converted file, read to be
 * played
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "transcode/axis-conversion-trial-file.h"
#include "transcode/axis-conversion-private.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#include "db/axis-db-pool.h"
#include "storage/axis-storage-error.h"
#include "storage/axis-volume-write.h"

void
axis_conversion_trial_file_free(AxisConversionTrialFile *trial)
{
	if (trial == NULL)
		return;
	g_free(trial->trial_name);
	g_free(trial->container);
	g_free(trial->kind);
	g_free(trial->codec);
	g_free(trial->audio);
	g_free(trial);
}

static gint64
int_at(
	AxisDbResult *result,
	guint         column
){
	gint64 value = 0;

	if (!axis_db_result_is_null(result, 0, column))
		axis_db_result_get_int64(result, 0, column, &value);
	return value;
}

static gchar *
text_at(
	AxisDbResult *result,
	guint         column
){
	return axis_db_result_is_null(result, 0, column) ? NULL : g_strdup(axis_db_result_get_text(result, 0, column));
}

gboolean
axis_conversions_trial_file(
	AxisConversions          *self,
	gint64                    conversion_id,
	AxisConversionTrialFile **trial,
	GError                  **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *id = axis_conversion_int_text(conversion_id);
	const gchar *params[1];
	AxisConversionTrialFile *found;

	g_return_val_if_fail(self != NULL, FALSE);
	g_return_val_if_fail(trial != NULL, FALSE);

	*trial = NULL;
	params[0] = id;
	/* The profile's definition is stored in its canonical form, validated
	 * when it was written. */
	if (!axis_db_pool_exec(self->pool,
	        "SELECT c.id, coalesce(c.file_id, 0), c.volume_id, c.trial_name, coalesce(c.output_inode, 0),"
	        " coalesce(c.output_size, 0), c.container, d.def ->> 'kind', d.def ->> 'codec',"
	        " coalesce((d.def ->> 'bit_depth')::integer, 0), d.def ->> 'audio'"
	        " FROM conversion c JOIN conversion_profile_revision r ON r.id = c.revision_id"
	        " CROSS JOIN LATERAL (SELECT r.definition::jsonb AS def) d"
	        " WHERE c.id = $1::bigint AND c.outcome = 'trial' AND c.state = 'done' AND c.trial_state = 'kept'"
	        " AND c.trial_name IS NOT NULL AND c.volume_id IS NOT NULL",
	        1, params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 0)
		return TRUE;

	found = g_new0(AxisConversionTrialFile, 1);
	found->conversion_id = int_at(result, 0);
	found->file_id = int_at(result, 1);
	found->volume_id = int_at(result, 2);
	found->trial_name = text_at(result, 3);
	found->inode = int_at(result, 4);
	found->size = int_at(result, 5);
	found->container = text_at(result, 6);
	found->kind = text_at(result, 7);
	found->codec = text_at(result, 8);
	found->bit_depth = (gint)int_at(result, 9);
	found->audio = text_at(result, 10);
	*trial = found;
	return TRUE;
}

/* After a file was not found: "not there" only while the volume is still
 * the one the guard proved; else the volume went away. */
static void
not_there(
	AxisVolumeGuard  *guard,
	const gchar      *message,
	GError          **error
){
	g_autoptr(GError) check = NULL;

	if (!axis_volume_guard_check(guard, &check)) {
		g_propagate_error(error, g_steal_pointer(&check));
		return;
	}
	g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, message);
}

gint
axis_conversions_open_trial_file(
	AxisConversions               *self,
	const AxisConversionTrialFile *trial,
	struct stat                   *st,
	GError                       **error
){
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autoptr(GError) local = NULL;
	gint work;
	gint fd;
	gint err;
	gint flags;

	g_return_val_if_fail(self != NULL, -1);
	g_return_val_if_fail(trial != NULL, -1);
	g_return_val_if_fail(st != NULL, -1);

	/* Only a name of the daemon's own: one part, nothing to follow. */
	if (trial->trial_name == NULL || !g_str_has_prefix(trial->trial_name, "trial-") ||
	    !axis_volume_write_work_name_valid(trial->trial_name)) {
		g_set_error_literal(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID,
			"The trial's recorded name is not one Axis gives.");
		return -1;
	}

	guard = axis_volume_guard_acquire(self->storage, trial->volume_id, AXIS_VOLUME_INTENT_READ, error);
	if (guard == NULL)
		return -1;
	work = axis_conversion_work_area(guard, FALSE, &local);
	if (work < 0) {
		if (g_error_matches(local, G_IO_ERROR, G_IO_ERROR_NOT_FOUND))
			not_there(guard, "The disk has no work area any more, so the trial's file is gone.", error);
		else
			g_propagate_error(error, g_steal_pointer(&local));
		return -1;
	}

	/* No link followed, no blocking on a FIFO put in its place, no access
	 * time written where the kernel allows it. */
	fd = openat(work, trial->trial_name, O_RDONLY | O_NOFOLLOW | O_NOCTTY | O_NONBLOCK | O_CLOEXEC | O_NOATIME);
	if (fd < 0 && errno == EPERM)
		fd = openat(work, trial->trial_name, O_RDONLY | O_NOFOLLOW | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
	err = errno;
	close(work);
	if (fd < 0) {
		if (err == ENOENT)
			not_there(guard, "The trial's file is not in the work area any more.", error);
		else if (err == ELOOP || err == ENXIO || err == ENOTDIR || err == EISDIR)
			g_set_error_literal(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED,
				"Something that is not the trial's file (a symbolic link, a folder) has its name.");
		else
			g_set_error(error, G_IO_ERROR, g_io_error_from_errno(err), "The trial's file cannot be opened: %s",
				g_strerror(err));
		return -1;
	}
	if (fstat(fd, st) != 0) {
		err = errno;
		close(fd);
		g_set_error(error, G_IO_ERROR, g_io_error_from_errno(err), "The trial's file cannot be read: %s",
			g_strerror(err));
		return -1;
	}
	if (!S_ISREG(st->st_mode) || (guint64)st->st_dev != axis_volume_guard_get_dev(guard)) {
		close(fd);
		g_set_error_literal(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED,
			"Something that is not the trial's file (not a regular file on its disk) has its name.");
		return -1;
	}
	/* The file the conversion kept, and not another one put there since. */
	if ((gint64)st->st_ino != trial->inode) {
		close(fd);
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
			"Another file has the trial's name now, so the trial's own file is gone.");
		return -1;
	}
	flags = fcntl(fd, F_GETFL);
	if (flags >= 0)
		(void)fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);
	return fd;
}
