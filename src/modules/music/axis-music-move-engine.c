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
 * A row says "lost" only of what is not in a folder that was read.  What is in a
 * folder that is itself lost keeps its row as it is, so that it is found where
 * it was once the folder is back; and of a file that was at its temporary name,
 * a lost row says that too (going).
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

gboolean
axis_music_move_in_lost(
	const AxisMusicMoveHand *h,
	gint                     index
){
	gint in = in_at(thing_at(h, index), thing_at(h, index)->at);

	while (in >= 0) {
		const Thing *t = thing_at(h, in);

		if (t->at == AXIS_MUSIC_MOVE_AT_LOST)
			return TRUE;
		in = in_at(t, t->at);
	}
	return FALSE;
}

gboolean
axis_music_move_stays(const AxisMusicMoveThing *t)
{
	return t->at == AXIS_MUSIC_MOVE_AT_LOST && g_strcmp0(t->note, AXIS_MUSIC_MOVE_STAYS) == 0;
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

/* The folder that has the thing's name of @at in it, open, and that name.  (The
 * name of the folder that an album is in may be a path.) */
static gint
open_above(
	const Hand       *h,
	gint              index,
	AxisMusicMoveAt   at,
	gchar           **name,
	GError          **error
){
	const Thing *t = thing_at(h, index);
	g_autofree gchar *bytes = bytes_of(name_at(t, at));
	g_autofree gchar *whole = NULL;
	gchar *slash;

	*name = NULL;
	if (bytes == NULL) {
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_FILENAME, "A name cannot be read.");
		return -1;
	}
	slash = strrchr(bytes, '/');
	if (slash == NULL) {
		*name = g_steal_pointer(&bytes);
		return open_in(h, in_at(t, at), error);
	}
	*name = g_strdup(slash + 1);
	*slash = '\0';
	whole = g_strconcat(h->root_path, h->root_path[0] != '\0' ? "/" : "", bytes, NULL);
	return axis_volume_guard_open_dir(h->w.guard, whole, error);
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
store_at_going(
	Hand             *h,
	Thing            *t,
	AxisMusicMoveAt   at,
	gint              going,
	GError          **error
){
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, t->id);
	g_autofree gchar *inode = t->inode != 0 ? g_strdup_printf("%" G_GINT64_FORMAT, (gint64)t->inode) : NULL;
	const gchar *params[5] = { id, axis_music_move_at_name(at), inode, t->made ? "true" : "false",
		going >= 0 ? axis_music_move_at_name((AxisMusicMoveAt)going) : NULL };

	if (!axis_db_conn_exec(h->w.conn, "UPDATE music_move_file SET at_name = $2, going = $5, inode = $3::bigint,"
	        " made = $4::boolean WHERE id = $1::bigint", 5, params, NULL, error))
		return FALSE;
	t->at = at;
	t->going = going;
	return TRUE;
}

static gboolean
store_at(
	Hand             *h,
	Thing            *t,
	AxisMusicMoveAt   at,
	GError          **error
){
	return store_at_going(h, t, at, -1, error);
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
	g_auto(GStrv) parts = name != NULL ? g_strsplit(name, "/", -1) : NULL;
	gboolean created = FALSE;
	guint64 inode = 0;
	End end = DONE;
	gint fd;
	guint i;

	if (g_cancellable_set_error_if_cancelled(h->w.cancellable, error) || !store_going(h, t, TO, error) ||
	    !axis_music_fix_point(h->w.self, "going", error))
		return FAILED;
	fd = parts != NULL ? open_in(h, t->in_to, &local) : -1;
	if (fd < 0)
		end = local != NULL ? end_of(h, path, local) : refused(h, "rename_failed", path);
	/* (An undo makes the folder that the album was in again, and those above it
	 * that are gone too.) */
	for (i = 0; end == DONE && parts[i] != NULL; i++) {
		g_autofree gchar *like = axis_volume_write_folded_entry(fd, parts[i]);
		const gint parent = fd;
		struct stat st;

		if (like != NULL || (t->kind != AXIS_MUSIC_MOVE_ARTIST && fstatat(parent, parts[i], &st, AT_SYMLINK_NOFOLLOW) == 0)) {
			g_autofree gchar *shown = axis_library_name_display(path);

			end = refused(h, "name_taken", shown);
			fd = -1;
		} else {
			fd = axis_volume_write_mkdir(h->w.guard, parent, parts[i], axis_import_watch_dir_mode(h->w.self->settings), &created,
				&inode, &local);
			if (fd < 0)
				end = end_of(h, path, local);
		}
		close(parent);
	}
	if (end != DONE)
		/* (Not made: a folder at that name is another's, also an empty one.) */
		return end == REFUSED && !store_at(h, t, AXIS_MUSIC_MOVE_AT_NONE, error) ? FAILED : end;
	close(fd);
	if (!axis_music_fix_point(h->w.self, "made", error))
		return FAILED;
	t->inode = inode;
	t->made = created;
	return store_at(h, t, TO, error) ? DONE : FAILED;
}

/* ── Where everything is ────────────────────────────────────────── */

typedef enum
{
	NOT_THERE = 0,
	THERE,
	WRITTEN,	/* the file is there, and something wrote into it */
	NOT_SEEN	/* a folder that it may be in is lost, or cannot be read (@away) */
} Seen;

/* Whether an error says that a name is not there: any other says nothing of
 * what is there, and is waited for as a disk that is away is. */
static gboolean
says_absent(const GError *why)
{
	return why->domain == AXIS_STORAGE_ERROR ? why->code == AXIS_STORAGE_ERROR_NOT_CONTAINED :
		g_error_matches(why, G_IO_ERROR, G_IO_ERROR_NOT_FOUND) || g_error_matches(why, G_IO_ERROR, G_IO_ERROR_NOT_DIRECTORY) ||
		g_error_matches(why, G_IO_ERROR, G_IO_ERROR_INVALID_FILENAME);
}

static void
cannot_look(
	Hand            *h,
	gint             index,
	AxisMusicMoveAt  at,
	gint             error_number
){
	g_autofree gchar *path = path_at(h, index, at);
	g_autofree gchar *shown = axis_library_name_display(path);

	g_free(h->said);
	h->said = g_strdup_printf("Axis cannot look at %s: %s.", shown, g_strerror(error_number));
}

/* What of the album is in a folder. */
typedef struct
{
	gboolean strict;	/* ask for the size and the time too, of each file */
	guint    same;
	guint    changed;	/* @strict: the file's inode, and another size or time */
	gint     error_number;	/* something kept Axis from looking */
	dev_t    dev;
} Proof;

/* Looks in @dir for what is in the folder @index at any of its names, and in the
 * folders in it.  A temporary name has the row's own number in it, and every
 * name counts only with the file's inode. */
static void
look_in(
	const Hand *h,
	gint        index,
	gint        dir,
	Proof      *proof
){
	static const AxisMusicMoveAt names[] = { FROM, TEMP, TO };
	guint i;
	guint k;

	for (i = 0; i < h->things->len; i++) {
		const Thing *t = thing_at(h, (gint)i);

		for (k = 0; k < G_N_ELEMENTS(names) && (proof->strict || proof->same == 0); k++) {
			g_autofree gchar *name = NULL;
			struct stat st;

			if (in_at(t, names[k]) != index || name_at(t, names[k]) == NULL)
				continue;
			name = bytes_of(name_at(t, names[k]));
			if (name == NULL || strchr(name, '/') != NULL)
				continue;
			if (fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
				if (errno != ENOENT && errno != ENOTDIR)
					proof->error_number = errno;
				continue;
			}
			if (st.st_dev != proof->dev)
				continue;
			if (axis_music_move_kind_is_folder(t->kind)) {
				const gint in = S_ISDIR(st.st_mode) ? openat(dir, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC) : -1;

				if (in >= 0) {
					look_in(h, (gint)i, in, proof);
					close(in);
				} else if (S_ISDIR(st.st_mode) && errno != ENOENT) {
					proof->error_number = errno;
				}
				continue;
			}
			if ((guint64)st.st_ino != t->inode || (proof->strict && !(S_ISREG(st.st_mode) && t->kind != AXIS_MUSIC_MOVE_BESIDE)))
				continue;
			if (!proof->strict || ((gint64)st.st_size == t->size &&
			    (gint64)st.st_mtim.tv_sec * G_GINT64_CONSTANT(1000000000) + st.st_mtim.tv_nsec == t->mtime_ns))
				proof->same++;
			else
				proof->changed++;
		}
	}
}

/* Whether the folder @name in @dir has files of the thing @index, a folder, in
 * it.  With @strict each of the songs and lyrics files that it has by inode is
 * unchanged too.  *@inode: the folder's. */
static Seen
has_files(
	Hand            *h,
	gint             index,
	AxisMusicMoveAt  at,
	gint             dir,
	const gchar     *name,
	gboolean         strict,
	guint64         *inode,
	gboolean        *away
){
	Proof proof = { strict, 0, 0, 0, 0 };
	struct stat above;
	struct stat st;
	const gint fd = openat(dir, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);

	if (fd < 0) {
		if (errno == ENOENT || errno == ENOTDIR || errno == ELOOP)
			return NOT_THERE;
		proof.error_number = errno;
	} else {
		/* (A folder that is another disk's has inodes of its own.) */
		if (fstat(dir, &above) != 0 || fstat(fd, &st) != 0) {
			proof.error_number = errno;
		} else if (above.st_dev == st.st_dev) {
			*inode = (guint64)st.st_ino;
			proof.dev = st.st_dev;
			look_in(h, index, fd, &proof);
		}
		close(fd);
	}
	if (proof.changed > 0)
		return NOT_THERE;
	if (proof.same > 0 && (!strict || proof.error_number == 0))
		return THERE;
	if (proof.error_number == 0)
		return NOT_THERE;
	*away = TRUE;
	cannot_look(h, index, at, proof.error_number);
	return NOT_SEEN;
}

/* Whether the thing is at its name of @at: the inode says so.  A disk gives a
 * deleted file's inode to a new one, so that at a name where the row does not
 * have the file its size and time have to be the ones known too.  At the name
 * where Axis put it, or was about to, the inode is enough: a player that writes
 * a rating into a song leaves it the same file.  At its old name, which Axis did
 * not give it, such a file is WRITTEN.  The album's folder, which Axis renames,
 * has to have a file of the album in it as well, but where it never left. */
static Seen
look_at(
	Hand            *h,
	gint             index,
	AxisMusicMoveAt  at,
	gboolean        *away
){
	const Thing *t = thing_at(h, index);
	const gboolean folder = axis_music_move_kind_is_folder(t->kind);
	const gboolean moves = axis_music_move_thing_moves(t);
	const gboolean row_has = t->at == at || t->going == (gint)at;
	g_autoptr(GError) local = NULL;
	g_autofree gchar *name = NULL;
	const gint in = in_at(t, at);
	struct stat st;
	Seen seen = NOT_THERE;
	gint dir;

	if (in >= 0 && thing_at(h, in)->at == AXIS_MUSIC_MOVE_AT_NONE)
		return NOT_THERE;
	if (in >= 0 && (thing_at(h, in)->at == AXIS_MUSIC_MOVE_AT_LOST || axis_music_move_in_lost(h, in)))
		return NOT_SEEN;
	dir = open_above(h, index, at, &name, &local);
	if (dir < 0) {
		if (says_absent(local))
			return NOT_THERE;
		*away = TRUE;
		g_free(h->said);
		h->said = g_strdup(local->message);
		return NOT_SEEN;
	}
	if (fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
		if (errno != ENOENT && errno != ENOTDIR) {
			*away = TRUE;
			cannot_look(h, index, at, errno);
			seen = NOT_SEEN;
		}
	} else if ((guint64)st.st_ino == t->inode &&
	           (folder ? S_ISDIR(st.st_mode) : S_ISREG(st.st_mode) || t->kind == AXIS_MUSIC_MOVE_BESIDE)) {
		if (folder || at == TEMP || t->size < 0 || ((gint64)st.st_size == t->size &&
		    (gint64)st.st_mtim.tv_sec * G_GINT64_CONSTANT(1000000000) + st.st_mtim.tv_nsec == t->mtime_ns))
			seen = THERE;
		else if (row_has)
			seen = at != FROM || h->undo || !moves ? THERE : WRITTEN;
		if (seen == THERE && t->kind == AXIS_MUSIC_MOVE_ALBUM && !(at == FROM && t->at == FROM)) {
			guint64 inode = 0;

			seen = has_files(h, index, at, dir, name, FALSE, &inode, away);
		}
	}
	if ((seen == THERE || seen == WRITTEN) && at != TEMP && moves) {
		/* (On a disk that sets the letters' case aside, a file is found by both
		 * its names: the folder's list has the one.) */
		g_autofree gchar *path = g_strdup_printf("/proc/self/fd/%d", dir);
		g_autoptr(GDir) list = g_dir_open(path, 0, NULL);
		const gchar *entry;
		gboolean listed = FALSE;

		while (list != NULL && !listed && (entry = g_dir_read_name(list)) != NULL)
			listed = strcmp(entry, name) == 0;
		if (list == NULL) {
			*away = TRUE;
			cannot_look(h, index, at, EACCES);
			seen = NOT_SEEN;
		} else if (!listed) {
			seen = NOT_THERE;
		}
	}
	close(dir);
	return seen;
}

/* Whether nothing of the album was in the folder before the moves, and something
 * goes into it: when it is not there it is made. */
static gboolean
only_gets(
	const Hand *h,
	gint        index
){
	gboolean gets = FALSE;
	guint i;

	for (i = 0; i < h->things->len; i++) {
		if (thing_at(h, (gint)i)->in_from == index)
			return FALSE;
		gets = gets || thing_at(h, (gint)i)->in_to == index;
	}
	return gets;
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

/* Whether the folder that the run was about to make is there (*@at): the run
 * made it when it is empty.  %FALSE when the disk does not say. */
static gboolean
was_made(
	Hand            *h,
	gint             index,
	AxisMusicMoveAt *at
){
	Thing *t = thing_at(h, index);
	g_autoptr(GError) local = NULL;
	g_autofree gchar *name = NULL;
	const gint dir = open_above(h, index, TO, &name, &local);
	struct stat st;
	gboolean known = TRUE;
	gboolean found;

	*at = AXIS_MUSIC_MOVE_AT_NONE;
	if (dir < 0) {
		if (says_absent(local))
			return TRUE;
		g_free(h->said);
		h->said = g_strdup(local->message);
		return FALSE;
	}
	found = fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW) == 0;
	if (found && S_ISDIR(st.st_mode)) {
		/* (One that has something in it is another's, and is used, and not this
		 * run's to remove.) */
		t->inode = (guint64)st.st_ino;
		t->made = is_empty(dir, name);
		*at = TO;
	} else if (!found && errno != ENOENT && errno != ENOTDIR) {
		cannot_look(h, index, TO, errno);
		known = FALSE;
	}
	close(dir);
	return known;
}

/* The folder is not there, but another one is at a name of it that has its files
 * in it, the very same and unchanged: a person made it again and put them back.
 * Then that is the folder from now on.  *@at: which name. */
static Seen
take_new_folder(
	Hand            *h,
	gint             index,
	AxisMusicMoveAt *at,
	gboolean        *away
){
	static const AxisMusicMoveAt names[] = { FROM, TEMP, TO };
	Thing *t = thing_at(h, index);
	const gboolean moves = axis_music_move_thing_moves(t);
	guint k;

	for (k = 0; k < G_N_ELEMENTS(names); k++) {
		const guint64 was = t->inode;
		g_autofree gchar *name = NULL;
		guint64 inode = 0;
		Seen seen;
		gint dir;

		if (!moves && names[k] != (t->made ? TO : FROM))
			continue;
		dir = open_above(h, index, names[k], &name, NULL);
		if (dir < 0)
			continue;
		seen = has_files(h, index, names[k], dir, name, TRUE, &inode, away);
		close(dir);
		if (seen == THERE) {
			/* (Asked again as every folder is: on a disk that sets the letters'
			 * case aside, one folder is found by two names.) */
			t->inode = inode;
			seen = look_at(h, index, names[k], away);
			if (seen == THERE) {
				*at = names[k];
				return THERE;
			}
			t->inode = was;
		}
		if (seen == NOT_SEEN)
			return NOT_SEEN;
	}
	return NOT_THERE;
}

/* The file is at none of its names.  Whether it was at its temporary one is kept,
 * since it is looked for there again. */
static gboolean
store_lost(
	Hand    *h,
	Thing   *t,
	GError **error
){
	const gboolean temp = !axis_music_move_kind_is_folder(t->kind) && (t->at == TEMP || t->going == (gint)TEMP);

	return store_at_going(h, t, AXIS_MUSIC_MOVE_AT_LOST, temp ? (gint)TEMP : -1, error);
}

AxisMusicMoveEnd
axis_music_move_locate(
	AxisMusicMoveHand  *h,
	guint              *lost,
	gboolean           *folder_lost,
	GError            **error
){
	/* (Only of an album whose folder an earlier look did not find.) */
	const gboolean again = g_strcmp0(h->state, "part_moved") == 0;
	guint i;

	*lost = 0;
	*folder_lost = FALSE;
	if (!axis_music_fix_point(h->w.self, "locating", error))
		return FAILED;
	/* (Each folder before what is in it.) */
	for (i = 0; i < h->things->len; i++) {
		static const AxisMusicMoveAt names[] = { FROM, TEMP, TO };
		Thing *t = thing_at(h, (gint)i);
		const gboolean moves = axis_music_move_thing_moves(t);
		const gboolean top = t->kind == AXIS_MUSIC_MOVE_ALBUM || (t->kind == AXIS_MUSIC_MOVE_ARTIST && !t->empties);
		AxisMusicMoveAt at = AXIS_MUSIC_MOVE_AT_LOST;
		gboolean away = FALSE;
		gboolean blind = FALSE;
		gboolean written = FALSE;
		guint k;

		if (t->at == AXIS_MUSIC_MOVE_AT_GONE && again && t->inode != 0) {
			const guint64 was = t->inode;

			/* (One that the run emptied is made again for what goes back.) */
			if (take_new_folder(h, (gint)i, &at, &away) == NOT_SEEN)
				return DISK;
			if (at != AXIS_MUSIC_MOVE_AT_LOST && t->inode != was && !store_at(h, t, at, error))
				return FAILED;
			continue;
		}
		if (t->at == AXIS_MUSIC_MOVE_AT_GONE || t->kind == AXIS_MUSIC_MOVE_BESIDE || axis_music_move_stays(t))
			continue;
		if (t->at == AXIS_MUSIC_MOVE_AT_NONE) {
			/* Not begun, or cut short. */
			if (t->going < 0)
				continue;
			if (!was_made(h, (gint)i, &at))
				return DISK;
			if (!store_at(h, t, at, error))
				return FAILED;
			continue;
		}
		/* (A folder that the run made has one name.) */
		for (k = 0; k < G_N_ELEMENTS(names) && at == AXIS_MUSIC_MOVE_AT_LOST; k++) {
			Seen seen;

			if (!moves && names[k] != (t->at == AXIS_MUSIC_MOVE_AT_LOST ? FROM : t->at))
				continue;
			seen = look_at(h, (gint)i, names[k], &away);
			blind = blind || seen == NOT_SEEN;
			written = seen == WRITTEN;
			if (seen == THERE || seen == WRITTEN)
				at = names[k];
		}
		if (at == AXIS_MUSIC_MOVE_AT_LOST && !away && !blind && again && axis_music_move_kind_is_folder(t->kind))
			(void)take_new_folder(h, (gint)i, &at, &away);
		if (at == AXIS_MUSIC_MOVE_AT_LOST && !away && !axis_volume_guard_check(h->w.guard, NULL)) {
			g_free(h->said);
			h->said = g_strdup("Its disk is not there.");
			away = TRUE;
		}
		if (at == AXIS_MUSIC_MOVE_AT_LOST && away)
			return DISK;
		/* (It is where its folder is, wherever that is.) */
		if (at == AXIS_MUSIC_MOVE_AT_LOST && blind)
			continue;
		/* (A folder that only held others and is gone was removed, by this run
		 * just before the crash or by a person.  What it held is looked for by
		 * itself.  One that only gets something is made again.) */
		if (at == AXIS_MUSIC_MOVE_AT_LOST && axis_music_move_kind_is_folder(t->kind)) {
			if (t->kind != AXIS_MUSIC_MOVE_ALBUM && !t->made && !t->empties && only_gets(h, (gint)i))
				t->made = TRUE;
			if (t->made || t->empties)
				at = t->made ? AXIS_MUSIC_MOVE_AT_NONE : AXIS_MUSIC_MOVE_AT_GONE;
		}
		if (at == AXIS_MUSIC_MOVE_AT_LOST || written) {
			/* (One that was lost before counts too: Axis may have ended before it
			 * acted on that.) */
			g_autofree gchar *path = axis_music_move_path(h->things, (gint)i, FALSE);
			g_autofree gchar *shown = axis_library_name_display(path);

			if (*lost == 0 || (top && !*folder_lost))
				(void)refused(h, written ? "file_changed" : top ? "folder_lost" : "file_lost", shown);
			++*lost;
			*folder_lost = *folder_lost || (top && !written);
		}
		if (at == AXIS_MUSIC_MOVE_AT_LOST) {
			if (t->at != at && !store_lost(h, t, error))
				return FAILED;
			continue;
		}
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

/* The first thing of the kind that moves and is at @at, or -1.  (One in a folder
 * that is lost is out of reach.) */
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

		if ((files ? is_file(t) : (gint)t->kind == kind) && t->at == at && axis_music_move_thing_moves(t) &&
		    !axis_music_move_in_lost(h, (gint)i))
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
	g_autofree gchar *name = NULL;
	AxisVolumeFolderOutcome outcome = AXIS_VOLUME_FOLDER_NOT_EMPTY;
	const gint parent = open_above(h, index, at, &name, &local);
	gboolean ok;

	if (parent < 0)
		return local->domain == AXIS_STORAGE_ERROR && local->code != AXIS_STORAGE_ERROR_NOT_CONTAINED ?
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
		if (axis_music_move_in_lost(h, (gint)i)) {
			++*left;
			continue;
		}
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

gboolean
axis_music_move_can_name(const AxisMusicMoveHand *h)
{
	static const AxisMusicMoveAt names[] = { FROM, TO };
	guint i;
	guint k;

	for (i = 0; i < h->things->len; i++) {
		const Thing *t = thing_at(h, (gint)i);

		if (t->at != TEMP || axis_music_move_in_lost(h, (gint)i))
			continue;
		for (k = 0; k < G_N_ELEMENTS(names); k++) {
			g_autofree gchar *name = NULL;
			g_autofree gchar *like = NULL;
			const gint dir = open_above(h, (gint)i, names[k], &name, NULL);
			struct stat st;
			gboolean open;

			if (dir < 0)
				continue;
			open = fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW) != 0 && errno == ENOENT;
			like = open ? axis_volume_write_folded_entry(dir, name) : NULL;
			close(dir);
			if (open && like == NULL)
				return TRUE;
		}
	}
	return FALSE;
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
