/*
 * axis-music-fix-private.h - what the files of Fix tags' comparison share
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef AXIS_MUSIC_FIX_PRIVATE_H
#define AXIS_MUSIC_FIX_PRIVATE_H

#include "modules/music/axis-music-private.h"

#include <sys/stat.h>

#include "jobs/axis-job-context.h"
#include "storage/axis-volume-guard.h"

G_BEGIN_DECLS

/* The most of an APEv2 tag's items that is read for their names. */
#define AXIS_MUSIC_FIX_APE_READ (64 * 1024)
/* The most names of its items that are kept. */
#define AXIS_MUSIC_FIX_APE_KEYS 100

/**
 * AxisMusicFixFile:
 *
 * A song of an album whose tags are compared: what the index and
 * recognition have of it, then what its file is now
 * (axis_music_fix_file_look()).
 */
typedef struct
{
	/* From the database. */
	gint64    song;
	gint64    track;	/* 0: matched to none */
	gint64    release;	/* its track's */
	gint64    library_file;
	gint64    root;
	gint64    volume;
	gchar    *root_path;
	gchar    *rel_path;	/* in the stored form */
	gchar    *codec;	/* as the probe read it, nullable */
	gboolean  present;
	gboolean  keep;		/* its library folder is of the mode Keep */
	gboolean  downloads;	/* it is in a download client's folder */
	gboolean  converting;
	gboolean  by_axis;	/* Axis's import filed it */
	gboolean  axis_tags;	/* and wrote its tags */
	gint64    length_ms;	/* of the file as it is indexed; -1: not known; so is the next */
	gint64    track_length_ms;
	guint32   let;		/* what of its own identity a person lets Axis write, though the lengths differ */
	gint64    unit;		/* the folder of recognition's that is sure of it, or 0 */
	/* (What recognition read of it, music_disk_file.) */
	gboolean  recorded;
	gboolean  recorded_ok;
	gint64    recorded_size;
	gint64    recorded_inode;
	gint64    recorded_sec;
	gint64    recorded_nsec;
	gchar    *recorded_release;	/* nullable */
	/* (The file that the last scan saw at its path, library_file.) */
	gint64    indexed_size;
	gint64    indexed_inode;
	gint64    indexed_sec;
	gint64    indexed_nsec;

	/* From the disk. */
	const gchar *reason;	/* why it is left as it is: a code, %NULL when it is not */
	gboolean     looked;	/* @st and what follows are filled */
	struct stat  st;
	gboolean     read;	/* Axis's reader read its tags */
	gchar       *region_sum;
	const gchar *audio;	/* "mp3" or "flac" */
	const gchar *id3_version;	/* "none", "2.2", "2.3", "2.4", or %NULL */
	gboolean     id3v1;
	gboolean     apev2;
	GPtrArray   *ape_keys;	/* the names of its items of fields Axis owns */
	gchar       *selinux;
	gboolean     selinux_differs;
	gboolean     audio_begins;	/* the writer's second reading agrees */
	GPtrArray   *release_ids;	/* as written in its tags; "" for one that cannot be read */
} AxisMusicFixFile;

void
axis_music_fix_file_free(AxisMusicFixFile *file);

/* Leaves @file as it is for @reason (a code, static), unless it is left
 * already for another. */
void
axis_music_fix_file_leave(
	AxisMusicFixFile *file,
	const gchar      *reason
);

/**
 * axis_music_fix_file_look:
 * @self: the module
 * @guard: a read guard of the file's disk
 * @file: the song
 * @tags: (out) (transfer full) (nullable): its tag region as Axis's reader
 *   reads it, %NULL when it refuses the file or the file is not there
 * @error: (nullable): return location for an error
 *
 * Opens the file read-only (axis_probe_file_open(): one name at a time, no
 * link followed, its access time not written where the system allows it),
 * reads its tag region, 64 KiB after it and its end, and finds whether Fix
 * tags could write it (design.md section 13, Which files Fix tags writes):
 * the first reason why not is its @reason.  Called again for the same @file,
 * it leaves it ("changing") when it is not as it was the first time.
 * Nothing is opened for writing.
 *
 * Returns: %FALSE for an error of the system (the disk is away, or does not
 *   read), which says nothing of the file: nothing is to be stored then
 */
gboolean
axis_music_fix_file_look(
	AxisMusic         *self,
	AxisVolumeGuard   *guard,
	AxisMusicFixFile  *file,
	AxisMusicTagFile **tags,
	GError           **error
);

/* The plans of @plans (a bigint[] as text) that are being compared and have
 * no album left to compare: ready, or superseded where they have none. */
gboolean
axis_music_fix_plan_settle(
	AxisDbConn  *conn,
	const gchar *plans,
	GError     **error
);

/* One run of the job music.tags_compare (axis-music-fix-walk.c). */
gboolean
axis_music_fix_walk(
	AxisMusic       *self,
	AxisJobContext  *context,
	GError         **error
);

G_END_DECLS

#endif /* AXIS_MUSIC_FIX_PRIVATE_H */
