/*
 * axis-import-watch.c - the watch of an import folder: which files in it
 * have stopped changing, and the same file before anything is moved
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * See axis-import-watch.h.  (add-books-module, stage 3.)
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "import/axis-import-watch.h"

#include "import/axis-import-private.h"
#include "library/axis-library-name.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <string.h>
#include <unistd.h>

void
axis_import_watch_values_of(
	const struct stat     *st,
	AxisImportWatchValues *values
){
	values->dev = (guint64)st->st_dev;
	values->ino = (guint64)st->st_ino;
	values->size = st->st_size > 0 ? (guint64)st->st_size : 0;
	values->mtime_ns = (gint64)st->st_mtim.tv_sec * G_GINT64_CONSTANT(1000000000) + st->st_mtim.tv_nsec;
	values->ctime_ns = (gint64)st->st_ctim.tv_sec * G_GINT64_CONSTANT(1000000000) + st->st_ctim.tv_nsec;
}

gboolean
axis_import_watch_values_equal(
	const AxisImportWatchValues *a,
	const AxisImportWatchValues *b
){
	return a->dev == b->dev && a->ino == b->ino && a->size == b->size && a->mtime_ns == b->mtime_ns &&
		a->ctime_ns == b->ctime_ns;
}

gboolean
axis_import_watch_name_passed_by(const gchar *name)
{
	static const gchar *const endings[] = {
		"~", ".part", ".partial", ".crdownload", ".download", ".tmp", ".temp"
	};
	gsize n;
	guint i;

	if (name == NULL || name[0] == '\0' || name[0] == '.')
		return TRUE;
	n = strlen(name);
	for (i = 0; i < G_N_ELEMENTS(endings); i++) {
		gsize m = strlen(endings[i]);

		if (n >= m && g_ascii_strcasecmp(name + n - m, endings[i]) == 0)
			return TRUE;
	}
	return FALSE;
}

gboolean
axis_import_watch_settled(
	gint64 still_since_us,
	guint  looks_still,
	gint64 ctime_ns,
	gint64 now_us,
	gint64 settle_us
){
	if (settle_us < 0)
		settle_us = 0;
	return looks_still >= 2 && now_us - still_since_us >= settle_us && now_us - ctime_ns / 1000 >= settle_us;
}

AxisImportWatchLease
axis_import_watch_lease(gint fd)
{
	gint err;

	/* The break of a lease is signalled to its holder, SIGIO by default,
	 * which would end the daemon: SIGURG instead, ignored by default.  The
	 * lease is given back at once, so a writer waits no longer than that. */
	if (fcntl(fd, F_SETSIG, SIGURG) != 0)
		return AXIS_IMPORT_WATCH_LEASE_UNKNOWN;
	if (fcntl(fd, F_SETLEASE, F_RDLCK) == 0) {
		if (fcntl(fd, F_SETLEASE, F_UNLCK) != 0)
			g_debug("import watch: a read lease could not be given back: %s", g_strerror(errno));
		return AXIS_IMPORT_WATCH_LEASE_FREE;
	}
	err = errno;
	return err == EAGAIN || err == EBUSY ? AXIS_IMPORT_WATCH_LEASE_WRITING : AXIS_IMPORT_WATCH_LEASE_UNKNOWN;
}

void
axis_import_watch_entry_free(AxisImportWatchEntry *entry)
{
	if (entry == NULL)
		return;
	g_free(entry->path);
	g_free(entry->name);
	g_free(entry);
}

void
axis_import_watch_result_clear(AxisImportWatchResult *result)
{
	g_clear_pointer(&result->entries, g_ptr_array_unref);
	g_clear_pointer(&result->empty, g_ptr_array_unref);
	g_clear_pointer(&result->cursor, g_free);
	g_clear_pointer(&result->problem, g_free);
}

gint
axis_import_watch_path_compare(
	const gchar *a,
	const gchar *b
){
	while (TRUE) {
		const gchar *x = strchr(a, '/');
		const gchar *y = strchr(b, '/');
		gsize n = x != NULL ? (gsize)(x - a) : strlen(a);
		gsize m = y != NULL ? (gsize)(y - b) : strlen(b);
		gint c = memcmp(a, b, MIN(n, m));

		if (c != 0)
			return c < 0 ? -1 : 1;
		if (n != m)
			return n < m ? -1 : 1;
		if (x == NULL || y == NULL)
			return x == NULL && y == NULL ? 0 : x == NULL ? -1 : 1;
		a = x + 1;
		b = y + 1;
	}
}

/* Whether the stored path @folder is a folder on the way to @path. */
static gboolean
on_the_way(
	const gchar *folder,
	const gchar *path
){
	gsize n = strlen(folder);

	return strncmp(folder, path, n) == 0 && path[n] == '/';
}

typedef struct
{
	const AxisImportWatchLook *look;
	AxisImportWatchResult     *result;
	guint                      max;
	guint                      seen;
	gboolean                   stopped;
	guint64                    dev;
} Walk;

static void
trouble(
	Walk        *walk,
	const gchar *path,
	gint         err
){
	walk->result->clean = FALSE;
	if (walk->result->problem == NULL) {
		g_autofree gchar *shown = axis_library_name_display(path);

		walk->result->problem = g_strdup_printf("The folder %s cannot be read (%s).", path[0] != '\0' ? shown :
			"itself", g_strerror(err));
	}
}

/* A name of a folder, as read and in its stored form. */
typedef struct
{
	gchar *raw;
	gchar *stored;
} Name;

static void
name_free(gpointer data)
{
	Name *name = data;

	g_free(name->raw);
	g_free(name->stored);
	g_free(name);
}

/* By the bytes of the stored form, the order of the paths that the cursor
 * is compared in: a name that is not UTF-8 sorts where its stored form
 * ("\\xff...") does, never where its raw bytes would, or a look that goes
 * on from the cursor would pass it by for good. */
static gint
by_stored(
	gconstpointer a,
	gconstpointer b
){
	return strcmp((*(Name *const *)a)->stored, (*(Name *const *)b)->stored);
}

static void
add_entry(
	Walk                 *walk,
	AxisImportWatchKind   kind,
	const gchar          *path,
	const gchar          *name,
	guint                 depth,
	const struct stat    *st
){
	AxisImportWatchEntry *entry = g_new0(AxisImportWatchEntry, 1);

	entry->kind = kind;
	entry->path = g_strdup(path);
	entry->name = g_strdup(name);
	entry->depth = depth;
	if (kind == AXIS_IMPORT_WATCH_FILE) {
		axis_import_watch_values_of(st, &entry->values);
	} else {
		entry->values.dev = (guint64)st->st_dev;
		entry->values.ino = (guint64)st->st_ino;
	}
	g_ptr_array_add(walk->result->entries, entry);
}

static void
walk_folder(
	Walk        *walk,
	gint         dir,
	const gchar *prefix,
	guint        depth
){
	const gchar *cursor = walk->look->cursor;
	g_autoptr(GPtrArray) names = g_ptr_array_new_with_free_func(name_free);
	gboolean long_listed = FALSE;
	gboolean whole = TRUE;
	DIR *stream;
	gint copy;
	guint i;

	copy = dup(dir);
	if (copy < 0) {
		trouble(walk, prefix, errno);
		return;
	}
	stream = fdopendir(copy);
	if (stream == NULL) {
		trouble(walk, prefix, errno);
		close(copy);
		return;
	}
	/* (From the first name: the copy shares where an earlier look of the
	 * same descriptor stopped reading.) */
	rewinddir(stream);
	while (TRUE) {
		struct dirent *d;

		errno = 0;
		d = readdir(stream);
		if (d == NULL) {
			if (errno != 0) {
				trouble(walk, prefix, errno);
				whole = FALSE;
			}
			break;
		}
		if (strcmp(d->d_name, ".") == 0 || strcmp(d->d_name, "..") == 0)
			continue;
		if (names->len >= AXIS_IMPORT_WATCH_MAX_NAMES) {
			trouble(walk, prefix, E2BIG);
			whole = FALSE;
			break;
		}
		{
			Name *one = g_new0(Name, 1);
			GString *stored = g_string_new(NULL);

			one->raw = g_strdup(d->d_name);
			axis_library_name_encode(stored, one->raw, strlen(one->raw));
			one->stored = g_string_free(stored, FALSE);
			g_ptr_array_add(names, one);
		}
	}
	closedir(stream);
	g_ptr_array_sort(names, by_stored);
	/* A folder below the top that holds no name at all, read whole: listed
	 * apart, with its own five values (a module may remove it). */
	if (whole && names->len == 0 && prefix[0] != '\0') {
		struct stat here;

		if (fstat(dir, &here) == 0 && S_ISDIR(here.st_mode)) {
			AxisImportWatchEntry *entry = g_new0(AxisImportWatchEntry, 1);
			const gchar *slash = strrchr(prefix, '/');

			entry->kind = AXIS_IMPORT_WATCH_EMPTY;
			entry->path = g_strdup(prefix);
			entry->name = g_strdup(slash != NULL ? slash + 1 : prefix);
			entry->depth = depth > 0 ? depth - 1 : 0;
			axis_import_watch_values_of(&here, &entry->values);
			g_ptr_array_add(walk->result->empty, entry);
		}
	}

	for (i = 0; i < names->len && !walk->stopped; i++) {
		const Name *one = g_ptr_array_index(names, i);
		const gchar *name = one->raw;
		g_autoptr(GString) path = g_string_new(prefix);
		gboolean ahead;
		struct stat st;

		if (path->len > 0)
			g_string_append_c(path, '/');
		g_string_append(path, one->stored);
		/* Where an earlier look stopped: what came before it is passed now,
		 * and a folder on the way to it is gone into. */
		ahead = cursor != NULL && cursor[0] != '\0' && on_the_way(path->str, cursor);
		if (cursor != NULL && cursor[0] != '\0' && !ahead && axis_import_watch_path_compare(path->str, cursor) <= 0)
			continue;
		/* (A dot: a hidden file or folder, the start of a name a program
		 * writes to, a folder such as .Trash; never listed.) */
		if (name[0] == '.')
			continue;
		/* A path longer than a record holds: its folder is listed once, and
		 * what is at the name is not examined (nor is the cursor put there,
		 * so that the cursor always fits too). */
		if (path->len > AXIS_IMPORT_WATCH_MAX_PATH) {
			struct stat here;

			walk->seen++;
			if (walk->seen > walk->max) {
				walk->stopped = TRUE;
				break;
			}
			if (!long_listed && prefix[0] != '\0' && fstat(dir, &here) == 0) {
				const gchar *slash = strrchr(prefix, '/');

				add_entry(walk, AXIS_IMPORT_WATCH_TOO_LONG, prefix, slash != NULL ? slash + 1 : prefix, depth, &here);
				long_listed = TRUE;
			}
			continue;
		}
		if (fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
			if (errno != ENOENT)
				trouble(walk, path->str, errno);
			continue;
		}
		if (S_ISDIR(st.st_mode) && (guint64)st.st_dev == walk->dev) {
			gint sub;

			if (!ahead) {
				walk->seen++;
				if (walk->seen > walk->max) {
					walk->stopped = TRUE;
					break;
				}
			}
			if (depth + 1 > AXIS_IMPORT_WATCH_MAX_DEPTH) {
				if (!ahead)
					add_entry(walk, AXIS_IMPORT_WATCH_TOO_DEEP, path->str, name, depth, &st);
				g_free(walk->result->cursor);
				walk->result->cursor = g_strdup(path->str);
				continue;
			}
			sub = openat(dir, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_NOCTTY | O_CLOEXEC);
			if (sub < 0) {
				trouble(walk, path->str, errno);
			} else {
				struct stat here;

				if (fstat(sub, &here) != 0 || here.st_ino != st.st_ino || (guint64)here.st_dev != walk->dev)
					trouble(walk, path->str, EXDEV);
				else
					walk_folder(walk, sub, path->str, depth + 1);
				close(sub);
			}
			if (!walk->stopped) {
				g_free(walk->result->cursor);
				walk->result->cursor = g_strdup(path->str);
			}
			continue;
		}
		walk->seen++;
		if (walk->seen > walk->max) {
			walk->stopped = TRUE;
			break;
		}
		g_free(walk->result->cursor);
		walk->result->cursor = g_strdup(path->str);
		if (S_ISLNK(st.st_mode)) {
			add_entry(walk, AXIS_IMPORT_WATCH_LINK, path->str, name, depth, &st);
		} else if (S_ISREG(st.st_mode)) {
			if (axis_import_watch_name_passed_by(name))
				continue;
			if (walk->look->wanted != NULL && walk->look->wanted(name, walk->look->data))
				add_entry(walk, AXIS_IMPORT_WATCH_FILE, path->str, name, depth, &st);
			else
				walk->result->others++;
		} else {
			add_entry(walk, AXIS_IMPORT_WATCH_NOT_FILE, path->str, name, depth, &st);
		}
	}
}

gboolean
axis_import_watch_look(
	gint                        top,
	const AxisImportWatchLook  *look,
	AxisImportWatchResult      *result,
	GError                    **error
){
	Walk walk;
	struct stat st;

	g_return_val_if_fail(look != NULL && result != NULL, FALSE);

	memset(result, 0, sizeof(*result));
	result->entries = g_ptr_array_new_with_free_func((GDestroyNotify)axis_import_watch_entry_free);
	result->empty = g_ptr_array_new_with_free_func((GDestroyNotify)axis_import_watch_entry_free);
	result->clean = TRUE;
	result->cursor = g_strdup(look->cursor != NULL ? look->cursor : "");
	if (fstat(top, &st) != 0 || !S_ISDIR(st.st_mode)) {
		gint err = errno != 0 ? errno : ENOTDIR;

		g_set_error(error, G_IO_ERROR, g_io_error_from_errno(err), "The import folder cannot be read (%s).",
			g_strerror(err));
		axis_import_watch_result_clear(result);
		return FALSE;
	}
	memset(&walk, 0, sizeof(walk));
	walk.look = look;
	walk.result = result;
	walk.max = look->max_entries > 0 ? look->max_entries : AXIS_IMPORT_WATCH_MAX_ENTRIES;
	walk.dev = (guint64)st.st_dev;
	walk_folder(&walk, top, "", 0);
	result->reached_end = !walk.stopped;
	if (result->reached_end) {
		g_free(result->cursor);
		result->cursor = g_strdup("");
	}
	return TRUE;
}

gint
axis_import_watch_open(
	gint          top,
	const gchar  *path,
	gint         *dir,
	gchar       **name,
	struct stat  *st,
	GError      **error
){
	g_auto(GStrv) parts = axis_import_stored_parts(path);
	struct stat here;
	guint n;
	gint fd;

	*dir = -1;
	*name = NULL;
	memset(st, 0, sizeof(*st));
	n = parts != NULL ? g_strv_length(parts) : 0;
	if (n == 0 || n > AXIS_IMPORT_WATCH_MAX_DEPTH + 1) {
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "The file's path is not one Axis takes.");
		return -1;
	}
	if (fstat(top, &here) != 0) {
		g_set_error(error, G_IO_ERROR, g_io_error_from_errno(errno), "The import folder cannot be read (%s).",
			g_strerror(errno));
		return -1;
	}
	*dir = axis_import_open_below(top, parts, n - 1, (guint64)here.st_dev, error);
	if (*dir < 0)
		return -1;
	fd = openat(*dir, parts[n - 1], O_RDONLY | O_NOFOLLOW | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0) {
		gint err = errno;

		if (err == ELOOP)
			g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_REGULAR_FILE, "It is a symbolic link now.");
		else
			g_set_error(error, G_IO_ERROR, g_io_error_from_errno(err), "It cannot be opened (%s).", g_strerror(err));
		close(*dir);
		*dir = -1;
		return -1;
	}
	if (fstat(fd, st) != 0 || !S_ISREG(st->st_mode) || (guint64)st->st_dev != (guint64)here.st_dev) {
		close(fd);
		close(*dir);
		*dir = -1;
		memset(st, 0, sizeof(*st));
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_REGULAR_FILE, "It is not a regular file now.");
		return -1;
	}
	/* Reads block from here on, as any read of a regular file does. */
	(void)fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) & ~O_NONBLOCK);
	*name = g_strdup(parts[n - 1]);
	return fd;
}

gboolean
axis_import_watch_same(
	gint                         fd,
	const AxisImportWatchValues *values,
	const gchar                 *sha256,
	gboolean                    *same,
	GError                     **error
){
	g_autofree gchar *now = NULL;
	struct stat st;

	*same = FALSE;
	if (fstat(fd, &st) != 0) {
		g_set_error(error, G_IO_ERROR, g_io_error_from_errno(errno), "The file cannot be looked at (%s).",
			g_strerror(errno));
		return FALSE;
	}
	if (!S_ISREG(st.st_mode) || (guint64)st.st_dev != values->dev || (guint64)st.st_ino != values->ino ||
	    (st.st_size > 0 ? (guint64)st.st_size : 0) != values->size)
		return TRUE;
	now = axis_import_book_checksum(fd, values->size);
	if (now == NULL) {
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "The file cannot be read again.");
		return FALSE;
	}
	*same = sha256 != NULL && strcmp(now, sha256) == 0;
	return TRUE;
}

gchar *
axis_import_watch_checksum(
	gint    fd,
	guint64 size
){
	return axis_import_book_checksum(fd, size);
}

gboolean
axis_import_watch_index_file(
	AxisDbConn   *conn,
	gint64        root_id,
	gint64        volume_id,
	gint          dir,
	const gchar  *name,
	const gchar  *rel_stored,
	gint64       *file_id,
	GError      **error
){
	return axis_import_index_file(conn, root_id, volume_id, dir, name, rel_stored, file_id, error);
}

guint
axis_import_watch_dir_mode(AxisSettings *settings)
{
	g_autofree gchar *text = NULL;
	guint mode = 0755;

	if (settings == NULL || axis_settings_lookup(settings, AXIS_IMPORT_SETTING_DIR_MODE, NULL) == NULL)
		return mode;
	text = axis_settings_get_string(settings, AXIS_IMPORT_SETTING_DIR_MODE);
	if (!axis_import_parse_mode(text, &mode))
		mode = 0755;
	return mode;
}
