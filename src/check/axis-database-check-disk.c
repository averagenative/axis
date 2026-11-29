/*
 * axis-database-check-disk.c - the look at one volume for axisd
 * --check-database: its marker, the files of its recycle folder, and the
 * temporary files in its library folders; read only
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Everything is reached through descriptors: the volume's top is opened
 * one component at a time without following a link
 * (axis_storage_fs_open_path()), a library folder beneath it the same way
 * (axis_storage_fs_open_beneath()), and each folder below with
 * O_NOFOLLOW, on the top's own filesystem only.  Nothing is opened for
 * writing; directories are opened without their access time written where
 * the kernel allows it.  A walk stops at its entry bound and at its
 * deadline, and says so.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "check/axis-database-check-private.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "library/axis-library-name.h"
#include "storage/axis-storage-fs.h"
#include "storage/axis-volume-write.h"

#define DIR_FLAGS (O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK)

/* The deadline is looked at once for this many entries. */
#define CLOCK_EVERY 256

void
axis_check_seen_free(AxisCheckSeen *seen)
{
	if (seen == NULL)
		return;
	g_free(seen->stored);
	g_free(seen);
}

AxisCheckLook *
axis_check_look_new(
	const gchar *path,
	const gchar *uuid
){
	AxisCheckLook *look = g_new0(AxisCheckLook, 1);

	look->path = g_strdup(path);
	look->uuid = g_strdup(uuid);
	look->roots = g_ptr_array_new();
	look->recycle = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, (GDestroyNotify)axis_check_seen_free);
	look->partials = g_ptr_array_new_with_free_func((GDestroyNotify)axis_check_seen_free);
	look->max_entries = AXIS_DATABASE_CHECK_MAX_ENTRIES;
	look->top = AXIS_CHECK_TOP_UNREADABLE;
	return look;
}

static void
root_free(AxisCheckRoot *root)
{
	g_free(root->rel_path);
	g_free(root->name);
	g_free(root);
}

void
axis_check_look_free(AxisCheckLook *look)
{
	guint i;

	if (look == NULL)
		return;
	g_free(look->path);
	g_free(look->uuid);
	for (i = 0; i < look->roots->len; i++)
		root_free(g_ptr_array_index(look->roots, i));
	g_ptr_array_unref(look->roots);
	if (look->again != NULL)
		g_ptr_array_unref(look->again);
	g_hash_table_unref(look->recycle);
	g_ptr_array_unref(look->partials);
	g_free(look->stopped);
	g_free(look);
}

/* ── The walk ───────────────────────────────────────────────────── */

typedef struct
{
	AxisCheckLook *look;
	dev_t          dev;	/* the top's filesystem: nothing else is entered */
	gboolean       stop;	/* a bound was reached */
	gboolean       recycle;	/* walking the recycle folder, else a library folder */
	gint64         root_id;
	gboolean       whole;	/* nothing was left out */
} Walk;

/* Counts one entry; FALSE when a bound is reached (said once). */
static gboolean
count(Walk *w)
{
	AxisCheckLook *look = w->look;

	if (w->stop)
		return FALSE;
	look->entries++;
	if (look->entries > look->max_entries) {
		w->stop = TRUE;
		if (look->stopped == NULL)
			look->stopped = g_strdup_printf("the look stopped after %" G_GUINT64_FORMAT " entries, its bound, so the "
				"rest of the disk was not looked at", look->max_entries);
		return FALSE;
	}
	if (look->entries % CLOCK_EVERY == 0 && look->deadline_us > 0 && g_get_monotonic_time() >= look->deadline_us) {
		w->stop = TRUE;
		if (look->stopped == NULL)
			look->stopped = g_strdup_printf("the look stopped at its deadline after %" G_GUINT64_FORMAT " entries, "
				"so the rest of the disk was not looked at", look->entries);
		return FALSE;
	}
	return TRUE;
}

/* @stored with @name's stored form appended as one more component. */
static void
append_name(
	GString     *stored,
	const gchar *name
){
	if (stored->len > 0)
		g_string_append_c(stored, '/');
	axis_library_name_encode(stored, name, strlen(name));
}

static void
note_file(
	Walk        *w,
	gint         dir,
	const gchar *name,
	const gchar *stored
){
	AxisCheckSeen *seen;
	struct stat st;
	gint64 number = 0;

	if (!w->recycle) {
		if (!axis_volume_write_temp_name_valid(name))
			return;
		number = g_ascii_strtoll(name + strlen(AXIS_VOLUME_TEMP_PREFIX), NULL, 10);
	}
	if (fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
		w->whole = FALSE;
		return;
	}
	if (S_ISDIR(st.st_mode))
		return;
	seen = g_new0(AxisCheckSeen, 1);
	seen->root_id = w->root_id;
	seen->stored = g_strdup(stored);
	seen->number = number;
	seen->inode = (guint64)st.st_ino;
	seen->size = (guint64)st.st_size;
	seen->present = TRUE;
	if (w->recycle)
		g_hash_table_replace(w->look->recycle, seen->stored, seen);
	else
		g_ptr_array_add(w->look->partials, seen);
}

/* The folder @dir (consumed), whose stored path is @stored. */
static void
walk_dir(
	Walk    *w,
	gint     dir,
	GString *stored,
	guint    depth
){
	struct dirent *entry;
	DIR *listing;

	listing = fdopendir(dir);
	if (listing == NULL) {
		close(dir);
		w->whole = FALSE;
		return;
	}
	for (;;) {
		gsize was = stored->len;
		const gchar *name;
		gboolean is_dir;

		errno = 0;
		entry = readdir(listing);
		if (entry == NULL) {
			if (errno != 0)
				w->whole = FALSE;
			break;
		}
		name = entry->d_name;
		if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
			continue;
		if (!count(w)) {
			w->whole = FALSE;
			break;
		}
		if (entry->d_type == DT_LNK)
			continue;
		if (entry->d_type == DT_UNKNOWN) {
			struct stat st;

			if (fstatat(dirfd(listing), name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
				w->whole = FALSE;
				continue;
			}
			if (S_ISLNK(st.st_mode))
				continue;
			is_dir = S_ISDIR(st.st_mode);
		} else {
			is_dir = entry->d_type == DT_DIR;
		}

		append_name(stored, name);
		if (!is_dir) {
			note_file(w, dirfd(listing), name, stored->str);
		} else if (!w->recycle && g_str_has_prefix(name, ".axis-")) {
			/* Axis's own folders (the recycle folder, the work area) are
			 * not the library's. */
		} else if (depth >= AXIS_DATABASE_CHECK_MAX_DEPTH) {
			w->whole = FALSE;
		} else {
			gint below = axis_storage_fs_openat_noatime(dirfd(listing), name, DIR_FLAGS);
			struct stat st;

			if (below < 0) {
				w->whole = FALSE;
			} else if (fstat(below, &st) != 0 || st.st_dev != w->dev) {
				/* Another filesystem mounted here is not this disk. */
				close(below);
			} else {
				walk_dir(w, below, stored, depth + 1);
			}
		}
		g_string_truncate(stored, was);
		if (w->stop) {
			w->whole = FALSE;
			break;
		}
	}
	closedir(listing);
}

static void
walk_recycle(
	AxisCheckLook *look,
	gint           top,
	dev_t          dev
){
	g_autoptr(GString) stored = g_string_new(AXIS_VOLUME_RECYCLE_DIR);
	Walk w;
	gint dir;

	memset(&w, 0, sizeof(w));
	w.look = look;
	w.dev = dev;
	w.recycle = TRUE;
	w.whole = TRUE;
	dir = axis_storage_fs_openat_noatime(top, AXIS_VOLUME_RECYCLE_DIR, DIR_FLAGS);
	if (dir < 0) {
		/* No recycle folder: nothing in it. */
		look->recycle_whole = errno == ENOENT;
		return;
	}
	{
		struct stat st;

		/* Another filesystem mounted there is not this disk's folder. */
		if (fstat(dir, &st) != 0 || st.st_dev != dev) {
			close(dir);
			look->recycle_whole = FALSE;
			return;
		}
	}
	walk_dir(&w, dir, stored, 1);
	look->recycle_whole = w.whole;
}

static gboolean
walk_roots(
	AxisCheckLook *look,
	gint           top,
	dev_t          dev
){
	gboolean whole = TRUE;
	guint i;

	for (i = 0; i < look->roots->len; i++) {
		const AxisCheckRoot *root = g_ptr_array_index(look->roots, i);
		g_autoptr(GString) stored = g_string_new(NULL);
		gint saved = 0;
		gint dir = axis_storage_fs_open_beneath(top, root->rel_path, &saved);
		Walk w;

		if (dir < 0) {
			whole = FALSE;
			continue;
		}
		memset(&w, 0, sizeof(w));
		w.look = look;
		w.dev = dev;
		w.root_id = root->id;
		w.whole = TRUE;
		walk_dir(&w, dir, stored, 1);
		whole = whole && w.whole;
		if (w.stop)
			return FALSE;
	}
	return whole;
}

/* ── Looking again ──────────────────────────────────────────────── */

/* Whether the file at @stored (beneath @dir, a stored path) is there, with
 * its inode: each folder on the way opened without following a link. */
static gboolean
stat_beneath(
	gint         dir,
	dev_t        dev,
	const gchar *stored,
	struct stat *st
){
	g_autoptr(GString) bytes = NULL;
	g_auto(GStrv) parts = NULL;
	gint at = dup(dir);
	gboolean there = FALSE;
	guint i;

	if (at < 0)
		return FALSE;
	if (!axis_library_name_decode(stored, &bytes) || memchr(bytes->str, '\0', bytes->len) != NULL) {
		close(at);
		return FALSE;
	}
	parts = g_strsplit(bytes->str, "/", -1);
	for (i = 0; parts[i] != NULL; i++) {
		if (parts[i + 1] == NULL) {
			there = fstatat(at, parts[i], st, AT_SYMLINK_NOFOLLOW) == 0 && !S_ISDIR(st->st_mode);
			break;
		} else {
			gint below = axis_storage_fs_openat_noatime(at, parts[i], DIR_FLAGS);
			struct stat d;

			close(at);
			at = below;
			if (at < 0 || fstat(at, &d) != 0 || d.st_dev != dev)
				break;
		}
	}
	if (at >= 0)
		close(at);
	return there;
}

static void
look_again(
	AxisCheckLook *look,
	gint           top,
	dev_t          dev
){
	guint i;

	for (i = 0; i < look->again->len; i++) {
		AxisCheckSeen *seen = g_ptr_array_index(look->again, i);
		struct stat st;
		gint from = top;
		gint root_dir = -1;

		seen->present = FALSE;
		if (seen->root_id != 0) {
			const gchar *rel = NULL;
			gint saved = 0;
			guint j;

			for (j = 0; j < look->roots->len; j++) {
				const AxisCheckRoot *root = g_ptr_array_index(look->roots, j);

				if (root->id == seen->root_id)
					rel = root->rel_path;
			}
			if (rel == NULL)
				continue;
			root_dir = axis_storage_fs_open_beneath(top, rel, &saved);
			if (root_dir < 0)
				continue;
			from = root_dir;
		}
		if (stat_beneath(from, dev, seen->stored, &st)) {
			seen->present = TRUE;
			seen->inode = (guint64)st.st_ino;
			seen->size = (guint64)st.st_size;
		}
		if (root_dir >= 0)
			close(root_dir);
	}
}

/* ── The look ───────────────────────────────────────────────────── */

void
axis_check_look_run(gpointer data)
{
	AxisCheckLook *look = data;
	AxisVolumeMarkerStatus status;
	struct stat st;
	gint saved = 0;
	gint top;

	top = axis_storage_fs_open_path(look->path, &saved);
	if (top < 0) {
		look->top_errno = saved;
		look->top = saved == ENOENT ? AXIS_CHECK_TOP_MISSING : saved == ELOOP || saved == ENOTDIR ?
			AXIS_CHECK_TOP_NOT_DIRECTORY : AXIS_CHECK_TOP_UNREADABLE;
		return;
	}
	if (fstat(top, &st) != 0) {
		look->top_errno = errno;
		look->top = AXIS_CHECK_TOP_UNREADABLE;
		close(top);
		return;
	}

	status = axis_volume_marker_read(top, &look->marker, &saved);
	switch (status) {
	case AXIS_VOLUME_MARKER_FOUND:
		look->top = strcmp(look->marker.uuid, look->uuid) == 0 ? AXIS_CHECK_TOP_OURS : AXIS_CHECK_TOP_OTHER_MARKER;
		break;
	case AXIS_VOLUME_MARKER_INVALID:
		look->top = AXIS_CHECK_TOP_BAD_MARKER;
		break;
	case AXIS_VOLUME_MARKER_UNREADABLE:
		look->top = AXIS_CHECK_TOP_UNREADABLE;
		look->top_errno = saved;
		break;
	case AXIS_VOLUME_MARKER_MISSING:
	default:
		{
			gboolean empty = FALSE;

			if (!axis_storage_fs_is_empty(top, &empty, &saved)) {
				look->top = AXIS_CHECK_TOP_UNREADABLE;
				look->top_errno = saved;
			} else {
				look->top = empty ? AXIS_CHECK_TOP_EMPTY : AXIS_CHECK_TOP_NO_MARKER;
			}
		}
		break;
	}

	/* Only a disk that proves itself the volume is read further. */
	if (look->top == AXIS_CHECK_TOP_OURS) {
		if (look->again != NULL) {
			look_again(look, top, st.st_dev);
		} else {
			walk_recycle(look, top, st.st_dev);
			look->partials_whole = walk_roots(look, top, st.st_dev);
		}
	}
	close(top);
}
