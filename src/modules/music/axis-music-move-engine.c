/*
 * axis-music-move-engine.c - the moves of one album, and what a crash left of
 * them
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 6, task 8.12; design.md section 13, Names and
 * folders.)  Each folder and file of an album has a row (music_move_file) that
 * says at which of its names it is: the old one (from), the temporary one
 * (temp), the new one (to).  Which move comes next is read from those alone, so
 * that what goes on after a crash is what would have come next:
 *
 *   forward: the folders that the run makes; each file from its name to a
 *   temporary one; each folder in the album's likewise, and then to its new
 *   name; each file to its new name; the album's folder last.
 *   back: the same in reverse.
 *
 * A thing is in another thing, a folder, wherever that is now.  Before each
 * move the row says where it goes, and after it that it is there; after a crash
 * the disk says which (axis_music_move_locate()).
 *
 * Every move is axis_volume_write_move_file() or _folder(): one rename that
 * never replaces a name.  Nothing here copies, and nothing here removes but a
 * folder that is empty.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "modules/music/axis-music-move.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "import/axis-import-watch.h"
#include "library/axis-library-name.h"
#include "storage/axis-storage-error.h"
#include "storage/axis-volume-write.h"

typedef AxisMusicMoveHand  Hand;
typedef AxisMusicMoveThing Thing;
typedef AxisMusicMoveEnd   End;

#define DONE    AXIS_MUSIC_MOVE_END_DONE
#define REFUSED AXIS_MUSIC_MOVE_END_REFUSED
#define DISK    AXIS_MUSIC_MOVE_END_DISK
#define FAILED  AXIS_MUSIC_MOVE_END_FAILED

#define FROM AXIS_MUSIC_MOVE_AT_FROM
#define TEMP AXIS_MUSIC_MOVE_AT_TEMP
#define TO   AXIS_MUSIC_MOVE_AT_TO

static Thing *
thing_at(
	const Hand *h,
	gint        index
){
	return g_ptr_array_index(h->things, index);
}

static gchar *
bytes_of(const gchar *stored)
{
	g_autoptr(GString) bytes = NULL;

	if (!axis_library_name_decode(stored, &bytes) || strlen(bytes->str) != bytes->len)
		return NULL;
	return g_strdup(bytes->str);
}

/* The folder that the thing is in while it is at @at, and its name then. */
static gint
in_at(
	const Thing     *t,
	AxisMusicMoveAt  at
){
	return at == TO ? t->in_to : t->in_from;
}

static const gchar *
name_at(
	const Thing     *t,
	AxisMusicMoveAt  at
){
	return at == TO ? t->name_to : at == TEMP ? t->temp : t->name_from;
}

/* Its path while it is at @at, in the folder where that is now. */
static gchar *
path_at(
	const Hand      *h,
	gint             index,
	AxisMusicMoveAt  at
){
	const Thing *t = thing_at(h, index);
	const gint in = in_at(t, at);
	g_autofree gchar *parent = in >= 0 ? axis_music_move_path_now(h, in) : NULL;

	return parent != NULL ? g_strconcat(parent, "/", name_at(t, at), NULL) : g_strdup(name_at(t, at));
}

gchar *
axis_music_move_path_now(
	const AxisMusicMoveHand *h,
	gint                     index
){
	const Thing *t = thing_at(h, index);

	return path_at(h, index, t->at == TEMP || t->at == TO ? t->at : FROM);
}

static End
refused(
	Hand        *h,
	const gchar *reason,
	const gchar *said
){
	gchar *copy = said != NULL ? axis_library_text_clean(said, 1000) : NULL;
	gchar *why = g_strdup(reason);

	g_free(h->reason);
	h->reason = why;
	g_free(h->said);
	h->said = copy;
	return REFUSED;
}

/* What an error of the storage layer means for the album. */
static End
end_of(
	Hand         *h,
	const gchar  *path,
	const GError *why
){
	g_autofree gchar *shown = axis_library_name_display(path);
	g_autofree gchar *said = NULL;

	if (why->domain == AXIS_STORAGE_ERROR &&
	    (why->code == AXIS_STORAGE_ERROR_UNAVAILABLE || why->code == AXIS_STORAGE_ERROR_READ_ONLY)) {
		g_free(h->said);
		h->said = g_strdup(why->message);
		return DISK;
	}
	said = g_strdup_printf("%s: %s", shown, why->message);
	return refused(h, g_error_matches(why, G_IO_ERROR, G_IO_ERROR_EXISTS) ? "name_taken" :
		g_error_matches(why, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED) ? "no_noreplace" : "rename_failed", said);
}

/* The folder @index of the album, or the library folder for -1, open, and only
 * when it is the one known. */
static gint
open_in(
	const Hand   *h,
	gint          index,
	GError      **error
){
	g_autofree gchar *stored = index >= 0 ? axis_music_move_path_now(h, index) : NULL;
	g_autofree gchar *bytes = stored != NULL ? bytes_of(stored) : NULL;
	g_autofree gchar *whole = NULL;
	struct stat st;
	gint fd;

	if (stored != NULL && bytes == NULL) {
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_FILENAME, "A folder's name cannot be read.");
		return -1;
	}
	whole = bytes == NULL ? g_strdup(h->root_path) : h->root_path[0] != '\0' ? g_strconcat(h->root_path, "/", bytes, NULL) :
		g_strdup(bytes);
	fd = axis_volume_guard_open_dir(h->w.guard, whole, error);
	if (fd < 0 || index < 0)
		return fd;
	if (fstat(fd, &st) != 0 || (guint64)st.st_ino != thing_at(h, index)->inode) {
		close(fd);
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "The folder is another one now.");
		return -1;
	}
	return fd;
}

gboolean
axis_music_move_stat(
	const AxisMusicMoveHand *h,
	gint                     index,
	struct stat             *st
){
	const Thing *t = thing_at(h, index);
	const AxisMusicMoveAt at = t->at == TEMP || t->at == TO ? t->at : FROM;
	g_autofree gchar *name = bytes_of(name_at(t, at));
	const gint dir = name != NULL && t->at != AXIS_MUSIC_MOVE_AT_LOST ? open_in(h, in_at(t, at), NULL) : -1;
	gboolean ok;

	if (dir < 0)
		return FALSE;
	ok = fstatat(dir, name, st, AT_SYMLINK_NOFOLLOW) == 0 && (guint64)st->st_ino == t->inode;
	close(dir);
	return ok;
}

/* ── The rows ───────────────────────────────────────────────────── */

static gboolean
store_at(
	Hand             *h,
	Thing            *t,
	AxisMusicMoveAt   at,
	GError          **error
){
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, t->id);
	g_autofree gchar *inode = t->inode != 0 ? g_strdup_printf("%" G_GINT64_FORMAT, (gint64)t->inode) : NULL;
	const gchar *params[4] = { id, axis_music_move_at_name(at), inode, t->made ? "true" : "false" };

	if (!axis_db_conn_exec(h->w.conn, "UPDATE music_move_file SET at_name = $2, going = NULL, inode = $3::bigint,"
	        " made = $4::boolean WHERE id = $1::bigint", 4, params, NULL, error))
		return FALSE;
	t->at = at;
	t->going = -1;
	return TRUE;
}

static gboolean
store_going(
	Hand             *h,
	Thing            *t,
	AxisMusicMoveAt   to,
	GError          **error
){
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, t->id);
	const gchar *params[2] = { id, axis_music_move_at_name(to) };

	if (!axis_db_conn_exec(h->w.conn, "UPDATE music_move_file SET going = $2 WHERE id = $1::bigint", 2, params, NULL, error))
		return FALSE;
	t->going = (gint)to;
	return TRUE;
}

/* ── One move ───────────────────────────────────────────────────── */

static End
move(
	Hand             *h,
	gint              index,
	AxisMusicMoveAt   to,
	GError          **error
){
	Thing *t = thing_at(h, index);
	g_autoptr(GError) local = NULL;
	g_autofree gchar *path = axis_music_move_path_now(h, index);
	g_autofree gchar *from_name = bytes_of(name_at(t, t->at));
	g_autofree gchar *to_name = bytes_of(name_at(t, to));
	gint from_dir = -1;
	gint to_dir = -1;
	gboolean ok = FALSE;

	if (g_cancellable_set_error_if_cancelled(h->w.cancellable, error) || !store_going(h, t, to, error) ||
	    !axis_music_fix_point(h->w.self, "going", error))
		return FAILED;
	if (from_name == NULL || to_name == NULL)
		return refused(h, "rename_failed", path);
	from_dir = open_in(h, in_at(t, t->at), &local);
	if (from_dir >= 0)
		to_dir = open_in(h, in_at(t, to), &local);
	/* (Neither replaces a name, nor goes beside one that differs only in its
	 * letters' case or its Unicode form.) */
	if (to_dir >= 0)
		ok = axis_music_move_kind_is_folder(t->kind) ?
			axis_volume_write_move_folder(h->w.guard, from_dir, from_name, t->inode, to_dir, to_name, NULL, &local) :
			axis_volume_write_move_file(h->w.guard, from_dir, from_name, t->inode, to_dir, to_name, NULL, &local);
	if (from_dir >= 0)
		close(from_dir);
	if (to_dir >= 0)
		close(to_dir);
	if (!ok)
		return end_of(h, path, local);
	if (!axis_music_fix_point(h->w.self, "moved", error) || !store_at(h, t, to, error) ||
	    !axis_music_fix_point(h->w.self, "noted", error))
		return FAILED;
	return DONE;
}

/* A folder that the run makes.  An artist's folder may be there by now, made
 * for an album before; then it is not this album's to remove. */
static End
make(
	Hand    *h,
	gint     index,
	GError **error
){
	Thing *t = thing_at(h, index);
	g_autoptr(GError) local = NULL;
	g_autofree gchar *path = path_at(h, index, TO);
	g_autofree gchar *name = bytes_of(t->name_to);
	g_autofree gchar *like = NULL;
	gboolean created = FALSE;
	guint64 inode = 0;
	struct stat st;
	gint parent;
	gint fd;

	if (g_cancellable_set_error_if_cancelled(h->w.cancellable, error) || !store_going(h, t, TO, error) ||
	    !axis_music_fix_point(h->w.self, "going", error))
		return FAILED;
	parent = name != NULL ? open_in(h, t->in_to, &local) : -1;
	if (parent < 0)
		return local != NULL ? end_of(h, path, local) : refused(h, "rename_failed", path);
	like = axis_volume_write_folded_entry(parent, name);
	if (like != NULL || (t->kind != AXIS_MUSIC_MOVE_ARTIST && fstatat(parent, name, &st, AT_SYMLINK_NOFOLLOW) == 0)) {
		g_autofree gchar *shown = axis_library_name_display(path);

		close(parent);
		return refused(h, "name_taken", shown);
	}
	fd = axis_volume_write_mkdir(h->w.guard, parent, name, axis_import_watch_dir_mode(h->w.self->settings), &created, &inode,
		&local);
	close(parent);
	if (fd < 0)
		return end_of(h, path, local);
	close(fd);
	if (!axis_music_fix_point(h->w.self, "made", error))
		return FAILED;
	t->inode = inode;
	t->made = created;
	return store_at(h, t, TO, error) ? DONE : FAILED;
}

/* ── Where everything is ────────────────────────────────────────── */

/* Whether the thing is at its name of @at.  At a name of a person's it is known
 * by its size and time too, since a disk gives a deleted file's inode to a new
 * one; nothing but it is ever at its temporary name. */
static gboolean
is_at(
	const Hand      *h,
	gint             index,
	AxisMusicMoveAt  at,
	gboolean        *away
){
	const Thing *t = thing_at(h, index);
	const gboolean folder = axis_music_move_kind_is_folder(t->kind);
	g_autoptr(GError) local = NULL;
	g_autofree gchar *name = bytes_of(name_at(t, at));
	const gint in = in_at(t, at);
	struct stat st;
	gboolean found;
	gint dir;

	if (in >= 0 && (thing_at(h, in)->at == AXIS_MUSIC_MOVE_AT_NONE || thing_at(h, in)->at == AXIS_MUSIC_MOVE_AT_LOST))
		return FALSE;
	dir = name != NULL ? open_in(h, in, &local) : -1;
	if (dir < 0) {
		*away = *away || (local != NULL && local->domain == AXIS_STORAGE_ERROR &&
			local->code != AXIS_STORAGE_ERROR_NOT_CONTAINED);
		return FALSE;
	}
	found = fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW) == 0 && (guint64)st.st_ino == t->inode &&
		(folder ? S_ISDIR(st.st_mode) : S_ISREG(st.st_mode) || t->kind == AXIS_MUSIC_MOVE_BESIDE) &&
		(folder || at == TEMP || t->size < 0 || ((gint64)st.st_size == t->size &&
		 (gint64)st.st_mtim.tv_sec * G_GINT64_CONSTANT(1000000000) + st.st_mtim.tv_nsec == t->mtime_ns));
	if (found && at != TEMP && axis_music_move_thing_moves(t)) {
		/* (On a disk that sets the letters' case aside, a file is found by both
		 * its names: the folder's list has the one.) */
		g_autofree gchar *path = g_strdup_printf("/proc/self/fd/%d", dir);
		g_autoptr(GDir) list = g_dir_open(path, 0, NULL);
		const gchar *entry;

		found = FALSE;
		while (list != NULL && !found && (entry = g_dir_read_name(list)) != NULL)
			found = strcmp(entry, name) == 0;
	}
	close(dir);
	return found;
}

static gboolean
is_empty(
	gint         dir,
	const gchar *name
){
	g_autofree gchar *path = g_strdup_printf("/proc/self/fd/%d/%s", dir, name);
	g_autoptr(GDir) list = g_dir_open(path, 0, NULL);

	return list != NULL && g_dir_read_name(list) == NULL;
}

AxisMusicMoveEnd
axis_music_move_locate(
	AxisMusicMoveHand  *h,
	guint              *lost,
	gboolean           *folder_lost,
	GError            **error
){
	guint i;

	*lost = 0;
	*folder_lost = FALSE;
	/* (Each folder before what is in it.) */
	for (i = 0; i < h->things->len; i++) {
		static const AxisMusicMoveAt names[] = { FROM, TEMP, TO };
		Thing *t = thing_at(h, (gint)i);
		const gboolean moves = axis_music_move_thing_moves(t);
		AxisMusicMoveAt at = AXIS_MUSIC_MOVE_AT_LOST;
		gboolean away = FALSE;
		guint k;

		if (t->at == AXIS_MUSIC_MOVE_AT_GONE || t->kind == AXIS_MUSIC_MOVE_BESIDE)
			continue;
		if (t->at == AXIS_MUSIC_MOVE_AT_NONE) {
			struct stat st;
			g_autofree gchar *name = bytes_of(t->name_to);
			gint dir;

			/* Not begun, or cut short.  A folder that is there now and has
			 * something in it is another's, and is used, and not this run's to
			 * remove; an empty one is the one that was just made. */
			if (t->going < 0)
				continue;
			dir = name != NULL ? open_in(h, t->in_to, NULL) : -1;
			if (dir >= 0 && fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISDIR(st.st_mode)) {
				t->inode = (guint64)st.st_ino;
				t->made = is_empty(dir, name);
				at = TO;
			} else {
				at = AXIS_MUSIC_MOVE_AT_NONE;
			}
			if (dir >= 0)
				close(dir);
			if (!store_at(h, t, at, error))
				return FAILED;
			continue;
		}
		/* (A folder that the run made has one name.) */
		if (!moves) {
			if (is_at(h, (gint)i, t->at == AXIS_MUSIC_MOVE_AT_LOST ? FROM : t->at, &away))
				at = t->at == AXIS_MUSIC_MOVE_AT_LOST ? FROM : t->at;
		} else {
			for (k = 0; k < G_N_ELEMENTS(names) && at == AXIS_MUSIC_MOVE_AT_LOST; k++) {
				if (is_at(h, (gint)i, names[k], &away))
					at = names[k];
			}
		}
		if (at == AXIS_MUSIC_MOVE_AT_LOST && (away || !axis_volume_guard_check(h->w.guard, NULL))) {
			g_free(h->said);
			h->said = g_strdup("Its disk is not there.");
			return DISK;
		}
		/* (A folder that only held others and is gone was removed, by this run
		 * just before the crash or by a person.  What it held is looked for by
		 * itself.) */
		if (at == AXIS_MUSIC_MOVE_AT_LOST && t->at != at && (t->made || t->empties))
			at = t->made ? AXIS_MUSIC_MOVE_AT_NONE : AXIS_MUSIC_MOVE_AT_GONE;
		if (at == AXIS_MUSIC_MOVE_AT_LOST && t->at != at) {
			g_autofree gchar *path = axis_music_move_path_now(h, (gint)i);
			const gboolean top = t->kind == AXIS_MUSIC_MOVE_ALBUM || (t->kind == AXIS_MUSIC_MOVE_ARTIST && !t->empties);

			g_autofree gchar *shown = axis_library_name_display(path);

			if (*lost == 0 || (top && !*folder_lost))
				(void)refused(h, top ? "folder_lost" : "file_lost", shown);
			++*lost;
			*folder_lost = *folder_lost || top;
		}
		/* (One that was given up stays so: a move of it was never asked for
		 * again.) */
		if (t->at == AXIS_MUSIC_MOVE_AT_LOST)
			continue;
		if ((t->at != at || t->going >= 0) && !store_at(h, t, at, error))
			return FAILED;
	}
	return axis_music_fix_point(h->w.self, "located", error) ? DONE : FAILED;
}

/* ── In order, and back ─────────────────────────────────────────── */

static gboolean
is_file(const Thing *t)
{
	return t->kind == AXIS_MUSIC_MOVE_SONG || t->kind == AXIS_MUSIC_MOVE_LYRICS;
}

/* The first thing of the kind that moves and is at @at, or -1. */
static gint
first_at(
	const Hand      *h,
	gboolean         files,
	gint             kind,
	AxisMusicMoveAt  at
){
	guint i;

	for (i = 0; i < h->things->len; i++) {
		const Thing *t = thing_at(h, (gint)i);

		if ((files ? is_file(t) : (gint)t->kind == kind) && t->at == at && axis_music_move_thing_moves(t))
			return (gint)i;
	}
	return -1;
}

typedef struct
{
	gboolean        files;
	gint            kind;
	AxisMusicMoveAt at;
	AxisMusicMoveAt to;
} Pass;

static End
pass_all(
	Hand        *h,
	const Pass  *passes,
	guint        n,
	GError     **error
){
	guint i;

	for (i = 0; i < n; i++) {
		gint index;

		while ((index = first_at(h, passes[i].files, passes[i].kind, passes[i].at)) >= 0) {
			const End end = move(h, index, passes[i].to, error);

			if (end != DONE)
				return end;
		}
	}
	return DONE;
}

static const Thing *
album_of(const Hand *h)
{
	guint i;

	for (i = 0; i < h->things->len; i++) {
		if (thing_at(h, (gint)i)->kind == AXIS_MUSIC_MOVE_ALBUM)
			return thing_at(h, (gint)i);
	}
	return NULL;
}

AxisMusicMoveEnd
axis_music_move_forward(
	AxisMusicMoveHand  *h,
	GError            **error
){
	static const Pass passes[] = {
		{ TRUE, -1, FROM, TEMP },
		{ FALSE, AXIS_MUSIC_MOVE_DISC, FROM, TEMP },
		{ FALSE, AXIS_MUSIC_MOVE_DISC, TEMP, TO },
		{ TRUE, -1, TEMP, TO }
	};
	static const Pass by_temp[] = {
		{ FALSE, AXIS_MUSIC_MOVE_ALBUM, FROM, TEMP },
		{ FALSE, AXIS_MUSIC_MOVE_ALBUM, TEMP, TO }
	};
	static const Pass straight[] = { { FALSE, AXIS_MUSIC_MOVE_ALBUM, FROM, TO } };
	const Thing *album = album_of(h);
	End end;
	guint i;

	for (i = 0; i < h->things->len; i++) {
		const Thing *t = thing_at(h, (gint)i);

		if (t->made && t->at == AXIS_MUSIC_MOVE_AT_NONE) {
			end = make(h, (gint)i, error);
			if (end != DONE)
				return end;
		}
	}
	end = pass_all(h, passes, G_N_ELEMENTS(passes), error);
	if (end != DONE || album == NULL)
		return end;
	return album->by_temp || album->at == TEMP ? pass_all(h, by_temp, G_N_ELEMENTS(by_temp), error) :
		pass_all(h, straight, G_N_ELEMENTS(straight), error);
}

/* An empty folder is removed, and one with anything in it stays. */
static End
remove_empty(
	Hand             *h,
	gint              index,
	AxisMusicMoveAt   after,
	GError          **error
){
	Thing *t = thing_at(h, index);
	g_autoptr(GError) local = NULL;
	const AxisMusicMoveAt at = t->at == TO ? TO : FROM;
	g_autofree gchar *name = bytes_of(name_at(t, at));
	AxisVolumeFolderOutcome outcome = AXIS_VOLUME_FOLDER_NOT_EMPTY;
	gint parent = -1;
	gboolean ok;

	if (name != NULL && strrchr(name, '/') != NULL) {
		/* (The folder that an album was in may be further down.) */
		g_autofree gchar *whole = g_strconcat(h->root_path, h->root_path[0] != '\0' ? "/" : "", name, NULL);
		gchar *last = g_strdup(strrchr(name, '/') + 1);

		*strrchr(whole, '/') = '\0';
		g_free(name);
		name = last;
		parent = axis_volume_guard_open_dir(h->w.guard, whole, &local);
	} else if (name != NULL) {
		parent = open_in(h, in_at(t, at), &local);
	}
	if (parent < 0)
		return local != NULL && local->domain == AXIS_STORAGE_ERROR && local->code != AXIS_STORAGE_ERROR_NOT_CONTAINED ?
			end_of(h, name, local) : DONE;
	ok = axis_volume_write_remove_empty_folder(h->w.guard, parent, name, t->inode, &outcome, &local);
	close(parent);
	if (!ok && local->domain == AXIS_STORAGE_ERROR &&
	    (local->code == AXIS_STORAGE_ERROR_UNAVAILABLE || local->code == AXIS_STORAGE_ERROR_READ_ONLY))
		return end_of(h, name, local);
	/* (One that the disk does not let go of is no more than an empty folder.) */
	if (!ok || (outcome != AXIS_VOLUME_FOLDER_REMOVED && outcome != AXIS_VOLUME_FOLDER_GONE))
		return DONE;
	return axis_music_fix_point(h->w.self, "removed", error) && store_at(h, t, after, error) ? DONE : FAILED;
}

static End
remove_made(
	Hand    *h,
	GError **error
){
	guint i;

	for (i = h->things->len; i > 0; i--) {
		const Thing *t = thing_at(h, (gint)i - 1);

		if (t->made && t->at == TO) {
			const End end = remove_empty(h, (gint)i - 1, AXIS_MUSIC_MOVE_AT_NONE, error);

			if (end != DONE)
				return end;
		}
	}
	return DONE;
}

AxisMusicMoveEnd
axis_music_move_back(
	AxisMusicMoveHand  *h,
	GError            **error
){
	static const Pass by_temp[] = {
		{ FALSE, AXIS_MUSIC_MOVE_ALBUM, TO, TEMP },
		{ FALSE, AXIS_MUSIC_MOVE_ALBUM, TEMP, FROM }
	};
	static const Pass straight[] = { { FALSE, AXIS_MUSIC_MOVE_ALBUM, TO, FROM } };
	static const Pass passes[] = {
		{ TRUE, -1, TO, TEMP },
		{ FALSE, AXIS_MUSIC_MOVE_DISC, TO, TEMP },
		{ FALSE, AXIS_MUSIC_MOVE_DISC, TEMP, FROM },
		{ TRUE, -1, TEMP, FROM }
	};
	const Thing *album = album_of(h);
	End end = DONE;

	if (album != NULL)
		end = album->by_temp || album->at == TEMP ? pass_all(h, by_temp, G_N_ELEMENTS(by_temp), error) :
			pass_all(h, straight, G_N_ELEMENTS(straight), error);
	if (end == DONE)
		end = pass_all(h, passes, G_N_ELEMENTS(passes), error);
	return end == DONE ? remove_made(h, error) : end;
}

AxisMusicMoveEnd
axis_music_move_from_temp(
	AxisMusicMoveHand  *h,
	guint              *left,
	GError            **error
){
	g_autofree gchar *reason = g_strdup(h->reason);
	g_autofree gchar *said = g_strdup(h->said);
	guint i;

	*left = 0;
	/* (Folders first, so that what is in them is at a path again.) */
	for (i = 0; i < h->things->len; i++) {
		Thing *t = thing_at(h, (gint)i);
		End end;

		if (t->at != TEMP)
			continue;
		end = move(h, (gint)i, FROM, error);
		if (end == REFUSED && (t->in_to < 0 || thing_at(h, t->in_to)->at != AXIS_MUSIC_MOVE_AT_NONE))
			end = move(h, (gint)i, TO, error);
		if (end == FAILED || end == DISK)
			return end;
		*left += end == REFUSED ? 1 : 0;
	}
	/* (What went wrong first is what the album says.) */
	if (reason != NULL)
		(void)refused(h, reason, said);
	return remove_made(h, error);
}

AxisMusicMoveEnd
axis_music_move_tidy(
	AxisMusicMoveHand  *h,
	GError            **error
){
	guint i;

	for (i = h->things->len; i > 0; i--) {
		const Thing *t = thing_at(h, (gint)i - 1);

		if (t->empties && t->at != AXIS_MUSIC_MOVE_AT_GONE && t->at != AXIS_MUSIC_MOVE_AT_LOST) {
			const End end = remove_empty(h, (gint)i - 1, AXIS_MUSIC_MOVE_AT_GONE, error);

			if (end != DONE)
				return end;
		}
	}
	return DONE;
}

guint
axis_music_move_renamed(const AxisMusicMoveHand *h)
{
	guint n = 0;
	guint i;

	for (i = 0; i < h->things->len; i++) {
		const Thing *t = thing_at(h, (gint)i);

		n += is_file(t) && axis_music_move_thing_moves(t) && t->at == TO ? 1 : 0;
	}
	return n;
}
