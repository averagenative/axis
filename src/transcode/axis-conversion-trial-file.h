/*
 * axis-conversion-trial-file.h - a kept trial's converted file, read to be
 * played (web/axis-web-preview.h): what it is, and opening it for reading
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Where the file is comes from the conversion's record only: its volume,
 * the work area at that volume's top (AXIS_VOLUME_WORK_DIR) and the name
 * the daemon gave it ("trial-<id>.mkv" or ".mp4").  Nothing here takes a
 * path from anywhere else, writes anything, or changes a record.
 */

#ifndef AXIS_CONVERSION_TRIAL_FILE_H
#define AXIS_CONVERSION_TRIAL_FILE_H

#include <glib.h>
#include <sys/stat.h>

#include "transcode/axis-conversion.h"

G_BEGIN_DECLS

/**
 * AxisConversionTrialFile:
 * @conversion_id: the conversion
 * @file_id: the original's file row, 0 when it is gone
 * @volume_id: the volume whose work area holds the file
 * @trial_name: its name in the work area (checked: a name of Axis's)
 * @inode: its inode as recorded when it was kept
 * @size: its size as recorded
 * @container: "mkv" or "mp4"
 * @kind: the profile's kind, "video" or "audio"
 * @codec: the profile's codec ("hevc", "h264", "opus", ...)
 * @bit_depth: the profile's bits of picture, 0 for audio
 * @audio: a video profile's sound ("copy", "copy_add_stereo",
 *   "stereo_first"), %NULL for audio
 */
typedef struct
{
	gint64  conversion_id;
	gint64  file_id;
	gint64  volume_id;
	gchar  *trial_name;
	gint64  inode;
	gint64  size;
	gchar  *container;
	gchar  *kind;
	gchar  *codec;
	gint    bit_depth;
	gchar  *audio;
} AxisConversionTrialFile;

void
axis_conversion_trial_file_free(AxisConversionTrialFile *trial);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisConversionTrialFile, axis_conversion_trial_file_free)

/**
 * axis_conversions_trial_file:
 * @trial: (out) (transfer full): the kept file, or %NULL when conversion
 *   @conversion_id has none: no such conversion, not a trial, not done, or
 *   its file removed, gone or changed
 *
 * Reads the record (blocking: the database).
 *
 * Returns: %FALSE only on a database error
 */
gboolean
axis_conversions_trial_file(
	AxisConversions          *self,
	gint64                    conversion_id,
	AxisConversionTrialFile **trial,
	GError                  **error
);

/**
 * axis_conversions_open_trial_file:
 * @st: (out): what the open file is
 *
 * Opens @trial's file for reading: through a read guard on its volume, the
 * work area as axis_conversion_work_area() proves it (the daemon's own
 * folder on that filesystem, written by nobody else), and the recorded name
 * without following a link; only a regular file with the recorded inode is
 * accepted.  Blocking.  Fails with %AXIS_STORAGE_ERROR_UNAVAILABLE when the
 * volume is away (try later), %AXIS_STORAGE_ERROR_NOT_CONTAINED for a link,
 * something that is not a regular file or a work area that is not the
 * daemon's, and %G_IO_ERROR_NOT_FOUND when the file is not there or another
 * file has its name.
 *
 * Returns: the descriptor (close-on-exec, blocking), or -1
 */
gint
axis_conversions_open_trial_file(
	AxisConversions               *self,
	const AxisConversionTrialFile *trial,
	struct stat                   *st,
	GError                       **error
);

G_END_DECLS

#endif /* AXIS_CONVERSION_TRIAL_FILE_H */
