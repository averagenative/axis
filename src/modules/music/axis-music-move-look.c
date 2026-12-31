/*
 * axis-music-move-look.c - what an album's files and folders would be named:
 * the look at one album
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 8, task 8.12; design.md section 13, Names and
 * folders.)  Reads the index and the album's folder, and changes nothing.  The
 * plan is made by it, and a run makes it again just before an album's first
 * move: an album that is not as the plan said is left as it is.
 *
 * What it leaves alone, it says.  Every entry of the album's folder is in the
 * look's things: the songs, the lyrics files named as songs, the folders, and
 * the files beside them, which go where their folder goes.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "modules/music/axis-music-move.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "import/axis-import.h"
#include "library/axis-library-name.h"
#include "modules/music/axis-music-names.h"
#include "modules/music/axis-music-words.h"
#include "storage/axis-storage-error.h"
#include "storage/axis-volume-lease.h"
#include "storage/axis-volume-write.h"

/* A path in a library folder that Axis makes is at most this long. */
#define PATH_BYTES 4000
/* And an album's folder, as music_album.folder has room for. */
#define FOLDER_BYTES 1024
/* Folders inside an album's are read this deep. */
#define DEPTH 16

/* A song of the album. */
typedef struct
{
	gint64   id;
	gint64   file;		/* library_file */
	gint64   root;
	gint64   volume;
	gint64   track;
	gint64   release;
	gint     medium;
	gint     position;
	gint     medium_tracks;
	guint    media;
	guint64  inode;
	gint64   size;
	gint64   mtime_sec;
	gint64   mtime_nsec;
	gchar   *path;		/* stored; so are the next */
	gchar   *title;
	gchar   *dir;		/* "" or the folder in the album's that it is in */
	gchar   *name;
	gchar   *to_dir;
	gchar   *to_name;
} Song;

/* An entry of the album's folder. */
typedef struct
{
	gchar       *path;	/* stored, below the album's folder */
	struct stat  st;
} Entry;

typedef struct
{
	AxisMusic         *self;
	AxisDbConn        *conn;
	AxisVolumeGuard   *guard;
	AxisVolumeGuard   *own;		/* taken here */
	gint64             album;
	AxisMusicMoveLook *look;
	GPtrArray         *songs;
	GPtrArray         *entries;
	gchar             *title;
	gchar             *credit;
	gint               year;
	gint64             artist;
	gchar             *parent_from;	/* stored, "" for the library folder */
	gchar             *parent_to;
	gchar             *name_from;
	gchar             *name_to;
} Work;

/* ── Small pieces ───────────────────────────────────────────────── */

static gchar *
int_text(gint64 value)
{
	return g_strdup_printf("%" G_GINT64_FORMAT, value);
}

static gint64
row_int(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	gint64 value = 0;

	return axis_db_result_get_int64(result, row, column, &value) ? value : 0;
}

static gboolean
row_bool(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	gboolean value = FALSE;

	return axis_db_result_get_boolean(result, row, column, &value) && value;
}

static void
song_free(gpointer data)
{
	Song *song = data;

	g_free(song->path);
	g_free(song->title);
	g_free(song->dir);
	g_free(song->name);
	g_free(song->to_dir);
	g_free(song->to_name);
	g_free(song);
}

static void
entry_free(gpointer data)
{
	Entry *entry = data;

	g_free(entry->path);
	g_free(entry);
}

static void
work_clear(Work *w)
{
	g_clear_pointer(&w->songs, g_ptr_array_unref);
	g_clear_pointer(&w->entries, g_ptr_array_unref);
	g_clear_pointer(&w->own, axis_volume_guard_release);
	g_clear_pointer(&w->look, axis_music_move_look_free);
	g_free(w->title);
	g_free(w->credit);
	g_free(w->parent_from);
	g_free(w->parent_to);
	g_free(w->name_from);
	g_free(w->name_to);
	memset(w, 0, sizeof(*w));
}

G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC(Work, work_clear)

/* The album is left as it is.  The first reason stands. */
static gboolean
leave(
	Work        *w,
	const gchar *reason,
	const gchar *said
){
	if (w->look->reason == NULL) {
		w->look->reason = g_strdup(reason);
		w->look->said = said != NULL ? axis_library_text_clean(said, 1000) : NULL;
	}
	return TRUE;
}

/* @a and @b, stored paths, as "x and y" for a sentence. */
static gchar *
both(
	const gchar *a,
	const gchar *b
){
	g_autofree gchar *first = axis_library_name_display(a);
	g_autofree gchar *second = axis_library_name_display(b);

	return g_strdup_printf("%s and %s", first, second);
}

static gchar *
stored_of(const gchar *bytes)
{
	GString *out = g_string_new(NULL);

	axis_library_name_encode(out, bytes, strlen(bytes));
	return g_string_free(out, FALSE);
}

/* The bytes of a stored path, or %NULL for one that is not canonical. */
static gchar *
bytes_of(const gchar *stored)
{
	g_autoptr(GString) bytes = NULL;

	if (stored == NULL || !axis_library_name_decode(stored, &bytes) || strlen(bytes->str) != bytes->len)
		return NULL;
	return g_strdup(bytes->str);
}

static gchar *
joined(
	const gchar *dir,
	const gchar *name
){
	if (dir == NULL || dir[0] == '\0')
		return g_strdup(name);
	return name[0] == '\0' ? g_strdup(dir) : g_strconcat(dir, "/", name, NULL);
}

static gchar *
dir_of(const gchar *path)
{
	const gchar *slash = strrchr(path, '/');

	return slash != NULL ? g_strndup(path, (gsize)(slash - path)) : g_strdup("");
}

static const gchar *
last_of(const gchar *path)
{
	const gchar *slash = strrchr(path, '/');

	return slash != NULL ? slash + 1 : path;
}

/* @name with letters' case and Unicode's form set aside: two names of one key
 * are one name on some disks and shares. */
static gchar *
key_of(const gchar *name)
{
	g_autofree gchar *plain = g_utf8_validate(name, -1, NULL) ? g_utf8_normalize(name, -1, G_NORMALIZE_NFD) : NULL;

	return plain != NULL ? g_utf8_casefold(plain, -1) : g_strdup(name);
}

/* @name without its extension. */
static gchar *
stem_of(const gchar *name)
{
	const gchar *dot = strrchr(name, '.');

	return dot != NULL && dot != name ? g_strndup(name, (gsize)(dot - name)) : g_strdup(name);
}

/* The folder at the stored @path below the library folder, open; -1 with
 * @error. */
static gint
open_folder(
	Work         *w,
	const gchar  *path,
	GError      **error
){
	g_autofree gchar *bytes = bytes_of(path);
	g_autofree gchar *whole = NULL;

	if (bytes == NULL) {
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_FILENAME, "A folder's name cannot be read.");
		return -1;
	}
	whole = joined(w->look->root_path, bytes);
	return axis_volume_guard_open_dir(w->guard, whole, error);
}

/* Whether the last folder of @path that can be reached from the library folder
 * has the next one as a symbolic link: the one reason, beside another disk, why
 * the path is not contained. */
static gboolean
is_link(
	Work        *w,
	const gchar *path
){
	g_autofree gchar *bytes = bytes_of(path);
	g_auto(GStrv) parts = bytes != NULL ? g_strsplit(bytes, "/", -1) : NULL;
	g_autoptr(GString) above = g_string_new(w->look->root_path);
	gboolean link = FALSE;
	guint i;

	for (i = 0; parts != NULL && parts[i] != NULL && !link; i++) {
		struct stat st;
		gint fd = axis_volume_guard_open_dir(w->guard, above->str, NULL);

		if (fd < 0)
			return FALSE;
		link = fstatat(fd, parts[i], &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISLNK(st.st_mode);
		close(fd);
		if (above->len > 0)
			g_string_append_c(above, '/');
		g_string_append(above, parts[i]);
	}
	return link;
}

/* ── The index ──────────────────────────────────────────────────── */

static gboolean
load_album(
	Work    *w,
	GError **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(AxisDbResult) songs = NULL;
	g_autofree gchar *id = int_text(w->album);
	const gchar *params[1] = { id };
	AxisMusicReplacing replacing = AXIS_MUSIC_REPLACING_NOT;
	gint64 release = 0;
	gint64 chosen;
	guint i;

	if (!axis_db_conn_exec(w->conn, "SELECT t.title, coalesce(t.year, 0),"
	        " (SELECT string_agg(coalesce(c.credited, ar.name) || coalesce(c.join_phrase, ''), '' ORDER BY c.position)"
	        "  FROM meta_music_credit c JOIN meta_music_artist ar ON ar.id = c.artist_id WHERE c.title_id = t.id),"
	        " coalesce((SELECT c.artist_id FROM meta_music_credit c WHERE c.title_id = t.id ORDER BY c.position LIMIT 1),"
	        "  0), coalesce(a.chosen_release_id, 0), EXISTS (SELECT 1 FROM import i WHERE i.module = '"
	        AXIS_MUSIC_MODULE_ID "' AND i.owner_id = a.id AND i.state = 'running')"
	        " FROM music_album a JOIN meta_title t ON t.id = a.title_id WHERE a.id = $1::bigint", 1, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0)
		return leave(w, "no_songs", NULL);
	w->title = g_strdup(axis_db_result_get_text(row, 0, 0));
	w->year = (gint)row_int(row, 0, 1);
	w->credit = g_strdup(axis_db_result_get_text(row, 0, 2));
	w->artist = row_int(row, 0, 3);
	chosen = row_int(row, 0, 4);
	if (row_bool(row, 0, 5))
		return leave(w, "import_running", NULL);
	if (!axis_music_replacing(w->conn, w->album, &replacing, error))
		return FALSE;
	if (replacing != AXIS_MUSIC_REPLACING_NOT)
		return leave(w, AXIS_MUSIC_REPLACING_CODE, NULL);

	/* (Which songs and which albums: those of Fix tags,
	 * axis-music-fix-compare.c.) */
	if (!axis_db_conn_exec(w->conn, "SELECT f.id, lf.id, lf.root_id, lf.volume_id, r.rel_path, lf.rel_path,"
	        " lf.state = 'present', r.mode = 'keep', lf.pinned_downloads, EXISTS (SELECT 1 FROM conversion c"
	        "  WHERE c.file_id = lf.id AND c.state IN ('queued', 'encoding', 'verifying', 'placing')),"
	        " f.came <> 'identify' OR EXISTS (SELECT 1 FROM music_disk_unit u WHERE u.album_id = f.album_id"
	        "  AND u.title_id = a.title_id AND u.root_id = lf.root_id AND lf.id = ANY (u.file_ids) AND u.state = 'sure'"
	        "  AND u.kind = 'album' AND u.gone_at IS NULL), coalesce(t.id, 0), coalesce(t.release_id, 0),"
	        " coalesce(t.medium, 0), coalesce(t.position, 0), t.title, coalesce(m.track_count, 0),"
	        " coalesce(rel.media_count, 1), lf.inode, lf.size, lf.mtime_sec, lf.mtime_nsec, lf.nlink"
	        " FROM music_file f JOIN music_album a ON a.id = f.album_id JOIN library_file lf ON lf.id = f.file_id"
	        " JOIN library_root r ON r.id = lf.root_id LEFT JOIN meta_music_track t ON t.id = f.track_id"
	        " LEFT JOIN meta_music_release rel ON rel.id = t.release_id"
	        " LEFT JOIN meta_music_medium m ON m.release_id = t.release_id AND m.position = t.medium"
	        " WHERE f.album_id = $1::bigint ORDER BY t.medium, t.position, lf.rel_path", 1, params, &songs, error))
		return FALSE;
	if (axis_db_result_get_n_rows(songs) == 0)
		return leave(w, "no_songs", NULL);
	for (i = 0; i < axis_db_result_get_n_rows(songs); i++) {
		Song *song = g_new0(Song, 1);
		g_autofree gchar *shown = NULL;

		g_ptr_array_add(w->songs, song);
		song->id = row_int(songs, i, 0);
		song->file = row_int(songs, i, 1);
		song->root = row_int(songs, i, 2);
		song->volume = row_int(songs, i, 3);
		song->path = g_strdup(axis_db_result_get_text(songs, i, 5));
		song->track = row_int(songs, i, 11);
		song->release = row_int(songs, i, 12);
		song->medium = (gint)row_int(songs, i, 13);
		song->position = (gint)row_int(songs, i, 14);
		song->title = g_strdup(axis_db_result_get_text(songs, i, 15));
		song->medium_tracks = (gint)row_int(songs, i, 16);
		song->media = (guint)MAX(1, row_int(songs, i, 17));
		song->inode = (guint64)row_int(songs, i, 18);
		song->size = row_int(songs, i, 19);
		song->mtime_sec = row_int(songs, i, 20);
		song->mtime_nsec = row_int(songs, i, 21);
		shown = axis_library_name_display(song->path);
		if (i == 0) {
			w->look->root = song->root;
			w->look->volume = song->volume;
			w->look->root_path = g_strdup(axis_db_result_get_text(songs, i, 4));
		} else if (song->root != w->look->root) {
			leave(w, "several_folders", NULL);
		}
		if (!row_bool(songs, i, 10))
			leave(w, "folder_not_sure", NULL);
		else if (!row_bool(songs, i, 6))
			leave(w, "not_there", shown);
		else if (!row_bool(songs, i, 7))
			leave(w, "library_mode", NULL);
		else if (row_bool(songs, i, 8))
			leave(w, "downloads", shown);
		else if (row_bool(songs, i, 9))
			leave(w, "converting", shown);
		else if (song->track == 0)
			leave(w, "no_track", shown);
		else if (release > 0 && song->release != release)
			leave(w, "several_releases", NULL);
		else if (row_int(songs, i, 22) > 1)
			leave(w, "hard_link", shown);
		release = song->release;
	}
	if (chosen > 0 && release > 0 && chosen != release)
		leave(w, "chosen_not_matched", NULL);
	return TRUE;
}

/* The album's folder, and where each song is in it. */
static gboolean
find_folder(Work *w)
{
	guint i;

	for (i = 0; i < w->songs->len; i++) {
		Song *song = g_ptr_array_index(w->songs, i);
		g_autofree gchar *folder = axis_music_disk_folder_of(song->path);
		g_autofree gchar *dir = dir_of(song->path);

		if (folder[0] == '\0')
			return leave(w, "no_folder", NULL);
		if (w->look->folder_from == NULL)
			w->look->folder_from = g_strdup(folder);
		else if (strcmp(w->look->folder_from, folder) != 0)
			return leave(w, "several_folders", NULL);
		song->dir = strcmp(dir, folder) == 0 ? g_strdup("") : g_strdup(last_of(dir));
		song->name = g_strdup(last_of(song->path));
	}
	w->parent_from = dir_of(w->look->folder_from);
	w->name_from = g_strdup(last_of(w->look->folder_from));
	return TRUE;
}

/* Whether the index has anything of another album's in the folder, or a folder
 * of recognition's of its own below it: then it is not moved. */
static gboolean
others_in_folder(
	Work     *w,
	GError  **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(w->album);
	g_autofree gchar *root = int_text(w->look->root);
	const gchar *params[3] = { id, root, w->look->folder_from };

	/* (rel_path is of the C collation: '0' is the character after '/'.) */
	if (!axis_db_conn_exec(w->conn, "SELECT EXISTS (SELECT 1 FROM library_file lf WHERE lf.root_id = $2::bigint"
	        " AND lf.rel_path > $3 || '/' AND lf.rel_path < $3 || '0' AND lf.state = 'present' AND lf.kind = 'audio'"
	        " AND NOT EXISTS (SELECT 1 FROM music_file f WHERE f.file_id = lf.id AND f.album_id = $1::bigint)),"
	        " EXISTS (SELECT 1 FROM music_disk_unit u WHERE u.root_id = $2::bigint AND u.gone_at IS NULL"
	        "  AND u.path > $3 || '/' AND u.path < $3 || '0')"
	        " OR EXISTS (SELECT 1 FROM music_album o WHERE o.id <> $1::bigint AND o.root_id = $2::bigint"
	        "  AND (o.folder = $3 OR (o.folder COLLATE \"C\" > $3 || '/' AND o.folder COLLATE \"C\" < $3 || '0')))", 3,
	        params, &row, error))
		return FALSE;
	if (row_bool(row, 0, 0))
		w->look->folder_stays = "other_songs";
	else if (row_bool(row, 0, 1))
		w->look->folder_stays = "other_album";
	return TRUE;
}

/* ── The names ──────────────────────────────────────────────────── */

/* The names in the folder @dir, in the stored form. */
static GPtrArray *
names_in(gint dir)
{
	GPtrArray *names = g_ptr_array_new_with_free_func(g_free);
	const gint copy = openat(dir, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	DIR *listing = copy >= 0 ? fdopendir(copy) : NULL;
	const struct dirent *entry;

	if (listing == NULL) {
		const gint err = errno;

		if (copy >= 0)
			close(copy);
		g_ptr_array_unref(names);
		errno = err;
		return NULL;
	}
	while ((entry = readdir(listing)) != NULL) {
		if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0)
			g_ptr_array_add(names, stored_of(entry->d_name));
	}
	closedir(listing);
	return names;
}

/* The one of @names that is @name, or else is like it, or %NULL. */
static const gchar *
name_like(
	GPtrArray   *names,
	const gchar *name
){
	g_autofree gchar *key = key_of(name);
	const gchar *like = NULL;
	guint i;

	for (i = 0; i < names->len; i++) {
		const gchar *other = g_ptr_array_index(names, i);
		g_autofree gchar *other_key = NULL;

		if (strcmp(other, name) == 0)
			return other;
		other_key = key_of(other);
		if (like == NULL && strcmp(other_key, key) == 0)
			like = other;
	}
	return like;
}

/* The folder that the album goes into: the one it is in while that is its
 * artist's; else the artist's that is known, the one at the top of the library
 * folder of the artist's name in any letters, or a new one. */
static gboolean
find_parent(
	Work     *w,
	GError  **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(GPtrArray) top = NULL;
	g_autofree gchar *shown = axis_library_name_display(last_of(w->parent_from));
	g_autofree gchar *artist = int_text(w->artist);
	g_autofree gchar *root = int_text(w->look->root);
	g_autofree gchar *named = axis_music_name_artist(w->credit, axis_music_is_various(w->credit));
	g_autofree gchar *stored = stored_of(named);
	const gchar *params[2] = { artist, root };
	const gchar *there;
	gint fd;

	if (w->parent_from[0] != '\0' && w->credit != NULL && axis_music_artists_same(shown, w->credit)) {
		w->parent_to = g_strdup(w->parent_from);
		return TRUE;
	}
	if (w->artist > 0) {
		if (!axis_db_conn_exec(w->conn, "SELECT f.folder FROM music_artist_folder f JOIN music_artist m"
		        " ON m.id = f.artist_id WHERE m.artist_id = $1::bigint AND f.root_id = $2::bigint", 2, params, &row, error))
			return FALSE;
		if (axis_db_result_get_n_rows(row) > 0) {
			w->parent_to = g_strdup(axis_db_result_get_text(row, 0, 0));
			return TRUE;
		}
	}
	fd = open_folder(w, "", error);
	if (fd < 0)
		return FALSE;
	top = names_in(fd);
	close(fd);
	if (top == NULL) {
		g_set_error(error, G_IO_ERROR, g_io_error_from_errno(errno), "Cannot read the library folder: %s.",
			g_strerror(errno));
		return FALSE;
	}
	there = name_like(top, stored);
	w->parent_to = g_strdup(there != NULL ? there : stored);
	return TRUE;
}

static gchar *
album_name(
	Work            *w,
	const gchar     *parent,
	AxisMusicNaming  naming
){
	g_autofree gchar *bytes = bytes_of(last_of(parent));
	g_autofree gchar *name = axis_music_name_album(naming, bytes != NULL ? bytes : w->credit, w->year, w->title);

	return stored_of(name);
}

/* Which choice the folder's name follows now, the setting's first. */
static gint
follows(
	Work            *w,
	AxisMusicNaming  naming
){
	g_autofree gchar *now = key_of(w->name_from);
	guint i;

	for (i = 0; i < AXIS_MUSIC_N_NAMINGS; i++) {
		const AxisMusicNaming at = (AxisMusicNaming)((naming + i) % AXIS_MUSIC_N_NAMINGS);
		g_autofree gchar *mine = album_name(w, w->parent_from[0] != '\0' ? w->parent_from : w->parent_to, at);
		g_autofree gchar *theirs = album_name(w, w->parent_to, at);
		g_autofree gchar *mine_key = key_of(mine);
		g_autofree gchar *theirs_key = key_of(theirs);

		if (strcmp(now, mine_key) == 0 || strcmp(now, theirs_key) == 0)
			return (gint)at;
	}
	return -1;
}

/* Every song's name after. */
static void
name_songs(Work *w)
{
	guint i;

	for (i = 0; i < w->songs->len; i++) {
		Song *song = g_ptr_array_index(w->songs, i);
		g_autofree gchar *bytes = bytes_of(song->name);
		const gchar *dot = bytes != NULL ? strrchr(bytes, '.') : NULL;
		/* (In a folder that it shares, a song stays in the folder it is in.) */
		g_autofree gchar *path = axis_music_name_track(w->look->folder_stays != NULL ? 1 : song->media, song->medium,
			song->position, song->medium_tracks, song->title, dot != NULL ? dot + 1 : NULL);
		const gchar *slash = strchr(path, '/');

		song->to_name = stored_of(slash != NULL ? slash + 1 : path);
		if (w->look->folder_stays != NULL)
			song->to_dir = g_strdup(song->dir);
		else
			song->to_dir = slash != NULL ? g_strndup(path, (gsize)(slash - path)) : g_strdup("");
	}
}

/* ── The folder on the disk ─────────────────────────────────────── */

/* The entries of the folder @dir, whose path below the album's is @path. */
static gboolean
read_entries(
	Work        *w,
	gint         dir,
	const gchar *path,
	guint        depth
){
	g_autoptr(GPtrArray) names = names_in(dir);
	guint i;

	if (names == NULL || depth > DEPTH) {
		g_autofree gchar *whole = joined(w->look->folder_from, path);
		g_autofree gchar *shown = axis_library_name_display(whole);

		leave(w, "folder_unreadable", shown);
		return FALSE;
	}
	for (i = 0; i < names->len; i++) {
		const gchar *name = g_ptr_array_index(names, i);
		g_autofree gchar *bytes = bytes_of(name);
		g_autofree gchar *whole = NULL;
		g_autofree gchar *shown = NULL;
		Entry *entry = g_new0(Entry, 1);

		entry->path = joined(path, name);
		g_ptr_array_add(w->entries, entry);
		whole = joined(w->look->folder_from, entry->path);
		shown = axis_library_name_display(whole);
		if (w->entries->len > AXIS_MUSIC_MOVE_ENTRIES) {
			leave(w, "too_many_files", NULL);
			return FALSE;
		}
		if (bytes == NULL || fstatat(dir, bytes, &entry->st, AT_SYMLINK_NOFOLLOW) != 0) {
			leave(w, "folder_unreadable", shown);
			return FALSE;
		}
		if (g_str_has_prefix(bytes, ".axis-")) {
			leave(w, "axis_name", shown);
			return FALSE;
		}
		if ((guint64)entry->st.st_dev != axis_volume_guard_get_dev(w->guard)) {
			leave(w, "mount_below", shown);
			return FALSE;
		}
		if (S_ISDIR(entry->st.st_mode)) {
			const gint fd = openat(dir, bytes, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
			gboolean ok;

			if (fd < 0) {
				leave(w, "folder_unreadable", shown);
				return FALSE;
			}
			/* (A mount of the same filesystem has its device's number too.) */
			ok = read_entries(w, fd, entry->path, depth + 1);
			close(fd);
			if (!ok)
				return FALSE;
		}
	}
	return TRUE;
}

static gint
entry_cmp(
	gconstpointer a,
	gconstpointer b
){
	const Entry *x = *(const Entry *const *)a;
	const Entry *y = *(const Entry *const *)b;

	return strcmp(x->path, y->path);
}

static const Entry *
entry_at(
	Work        *w,
	const gchar *path
){
	guint i;

	for (i = 0; i < w->entries->len; i++) {
		const Entry *entry = g_ptr_array_index(w->entries, i);

		if (strcmp(entry->path, path) == 0)
			return entry;
	}
	return NULL;
}

static const Song *
song_at(
	Work        *w,
	const gchar *path
){
	guint i;

	for (i = 0; i < w->songs->len; i++) {
		const Song *song = g_ptr_array_index(w->songs, i);
		g_autofree gchar *own = joined(song->dir, song->name);

		if (strcmp(own, path) == 0)
			return song;
	}
	return NULL;
}

/* The album's folder read, each song's file looked at, and an audio file that
 * is not the album's found, which the index may not have yet. */
static gboolean
read_folder(
	Work     *w,
	gint     *dir,
	GError  **error
){
	g_autoptr(GError) local = NULL;
	guint i;

	*dir = open_folder(w, w->look->folder_from, &local);
	if (*dir < 0) {
		if (local->domain == AXIS_STORAGE_ERROR && local->code != AXIS_STORAGE_ERROR_NOT_CONTAINED) {
			g_propagate_error(error, g_steal_pointer(&local));
			return FALSE;
		}
		return leave(w, "folder_unreadable", local->message);
	}
	if (!read_entries(w, *dir, "", 0))
		return TRUE;
	g_ptr_array_sort(w->entries, entry_cmp);
	for (i = 0; i < w->songs->len; i++) {
		const Song *song = g_ptr_array_index(w->songs, i);
		g_autofree gchar *path = joined(song->dir, song->name);
		g_autofree gchar *shown = axis_library_name_display(song->path);
		const Entry *entry = entry_at(w, path);

		if (entry == NULL)
			return leave(w, "not_there", shown);
		if (!S_ISREG(entry->st.st_mode) || (guint64)entry->st.st_ino != song->inode ||
		    (gint64)entry->st.st_size != song->size || (gint64)entry->st.st_mtim.tv_sec != song->mtime_sec ||
		    (gint64)entry->st.st_mtim.tv_nsec != song->mtime_nsec)
			return leave(w, "changed_since_scan", shown);
		if (entry->st.st_nlink > 1)
			return leave(w, "hard_link", shown);
	}
	for (i = 0; i < w->entries->len; i++) {
		const Entry *entry = g_ptr_array_index(w->entries, i);
		const gchar *name = last_of(entry->path);

		if (S_ISREG(entry->st.st_mode) && axis_import_audio_extension(name, strlen(name)) &&
		    song_at(w, entry->path) == NULL && w->look->folder_stays == NULL)
			w->look->folder_stays = "other_songs";
	}
	return TRUE;
}

/* ── The things ─────────────────────────────────────────────────── */

static AxisMusicMoveThing *
add_thing(
	Work              *w,
	AxisMusicMoveKind  kind,
	gint               in_from,
	gint               in_to,
	const gchar       *name_from,
	const gchar       *name_to,
	guint64            inode
){
	AxisMusicMoveThing *thing = g_new0(AxisMusicMoveThing, 1);

	thing->kind = kind;
	thing->in_from = in_from;
	thing->in_to = in_to;
	thing->name_from = g_strdup(name_from);
	thing->name_to = g_strdup(name_to);
	thing->inode = inode;
	thing->size = thing->mtime_ns = -1;
	thing->at = AXIS_MUSIC_MOVE_AT_FROM;
	thing->going = -1;
	g_ptr_array_add(w->look->things, thing);
	return thing;
}

static gint
last_thing(Work *w)
{
	return (gint)w->look->things->len - 1;
}

/* The folder that an album is in, before or after: its place among the things,
 * or -1 for the library folder.  One that is not there is made by the run. */
static gboolean
add_parent(
	Work         *w,
	const gchar  *path,
	gint         *place,
	GError      **error
){
	g_autoptr(GError) local = NULL;
	AxisMusicMoveThing *thing;
	struct stat st;
	gint fd;

	*place = -1;
	if (path[0] == '\0')
		return TRUE;
	fd = open_folder(w, path, &local);
	if (fd >= 0) {
		const gboolean ok = fstat(fd, &st) == 0;

		close(fd);
		if (!ok)
			return leave(w, "folder_unreadable", path);
		add_thing(w, AXIS_MUSIC_MOVE_ARTIST, -1, -1, path, path, (guint64)st.st_ino);
	} else if (g_error_matches(local, G_IO_ERROR, G_IO_ERROR_NOT_FOUND) && strchr(path, '/') == NULL) {
		g_autoptr(GPtrArray) top = NULL;
		const gchar *like;

		fd = open_folder(w, "", error);
		if (fd < 0)
			return FALSE;
		top = names_in(fd);
		close(fd);
		like = top != NULL ? name_like(top, path) : NULL;
		if (like != NULL) {
			g_autofree gchar *said = both(w->look->folder_from, like);

			return leave(w, "folder_taken", said);
		}
		thing = add_thing(w, AXIS_MUSIC_MOVE_ARTIST, -1, -1, path, path, 0);
		thing->made = TRUE;
		thing->at = AXIS_MUSIC_MOVE_AT_NONE;
	} else if (local->domain == AXIS_STORAGE_ERROR && local->code == AXIS_STORAGE_ERROR_NOT_CONTAINED) {
		g_autofree gchar *shown = axis_library_name_display(path);

		return leave(w, is_link(w, path) ? "folder_is_link" : "other_disk", shown);
	} else if (local->domain == AXIS_STORAGE_ERROR) {
		g_propagate_error(error, g_steal_pointer(&local));
		return FALSE;
	} else {
		return leave(w, "folder_unreadable", local->message);
	}
	*place = last_thing(w);
	return TRUE;
}

/* The one folder in the album's to which every song of its folder @dir goes, or
 * %NULL: the folder is not one that gets a new name as a whole. */
static const gchar *
goes_whole(
	Work        *w,
	const gchar *dir
){
	const gchar *to = NULL;
	guint i;

	for (i = 0; i < w->songs->len; i++) {
		const Song *song = g_ptr_array_index(w->songs, i);

		if (strcmp(song->dir, dir) != 0)
			continue;
		if (song->to_dir[0] == '\0' || (to != NULL && strcmp(to, song->to_dir) != 0))
			return NULL;
		to = song->to_dir;
	}
	for (i = 0; to != NULL && i < w->songs->len; i++) {
		const Song *song = g_ptr_array_index(w->songs, i);

		if (strcmp(song->dir, dir) != 0 && strcmp(song->to_dir, to) == 0)
			return NULL;
	}
	return to;
}

/* A folder in the album's: @from "" for one that the run makes, @to "" for one
 * that keeps its name while songs of it go elsewhere. */
typedef struct
{
	const gchar *from;
	const gchar *to;
	gint         place;
} Disc;

static gint
disc_place(
	GArray      *discs,
	const gchar *name,
	gboolean     after,
	gint         album
){
	guint i;

	if (name[0] == '\0')
		return album;
	for (i = 0; i < discs->len; i++) {
		const Disc *disc = &g_array_index(discs, Disc, i);

		if (strcmp(after ? disc->to : disc->from, name) == 0)
			return disc->place;
	}
	return album;
}

static void
add_disc(
	Work        *w,
	GArray      *discs,
	const gchar *from,
	const gchar *to,
	gint         album
){
	const Entry *entry = from[0] != '\0' ? entry_at(w, from) : NULL;
	AxisMusicMoveThing *thing = add_thing(w, AXIS_MUSIC_MOVE_DISC, album, album, entry != NULL ? from : to, to,
		entry != NULL ? (guint64)entry->st.st_ino : 0);
	Disc disc = { from, to, last_thing(w) };

	thing->made = entry == NULL;
	thing->at = thing->made ? AXIS_MUSIC_MOVE_AT_NONE : AXIS_MUSIC_MOVE_AT_FROM;
	thing->by_temp = strcmp(thing->name_from, thing->name_to) != 0;
	g_array_append_val(discs, disc);
}

static gboolean
is_disc(
	GArray      *discs,
	const gchar *name
){
	guint i;

	for (i = 0; i < discs->len; i++) {
		if (strcmp(g_array_index(discs, Disc, i).from, name) == 0)
			return TRUE;
	}
	return FALSE;
}

static gboolean
names_songs(const gchar *name)
{
	const gchar *dot = strrchr(name, '.');

	return dot != NULL && (g_ascii_strcasecmp(dot, ".cue") == 0 || g_ascii_strcasecmp(dot, ".m3u") == 0 ||
		g_ascii_strcasecmp(dot, ".m3u8") == 0 || g_ascii_strcasecmp(dot, ".pls") == 0);
}

/* The song whose name the lyrics file at @path has, or %NULL. */
static const Song *
song_of_lyrics(
	Work        *w,
	const gchar *path
){
	const gchar *dot = strrchr(path, '.');
	g_autofree gchar *dir = dir_of(path);
	g_autofree gchar *stem = stem_of(last_of(path));
	guint i;

	if (dot == NULL || g_ascii_strcasecmp(dot, ".lrc") != 0)
		return NULL;
	for (i = 0; i < w->songs->len; i++) {
		const Song *song = g_ptr_array_index(w->songs, i);
		g_autofree gchar *own = stem_of(song->name);

		if (strcmp(song->dir, dir) == 0 && strcmp(own, stem) == 0)
			return song;
	}
	return NULL;
}

static gboolean
make_things(
	Work     *w,
	GError  **error
){
	g_autoptr(GArray) discs = g_array_new(FALSE, FALSE, sizeof(Disc));
	AxisMusicMoveThing *thing;
	gboolean renames = FALSE;
	struct stat st;
	gint from = -1;
	gint to = -1;
	gint album;
	guint i;
	gint fd;

	if (!add_parent(w, w->parent_from, &from, error))
		return FALSE;
	if (w->look->reason != NULL)
		return TRUE;
	if (strcmp(w->parent_to, w->parent_from) == 0)
		to = from;
	else if (!add_parent(w, w->parent_to, &to, error))
		return FALSE;
	if (w->look->reason != NULL)
		return TRUE;
	fd = open_folder(w, w->look->folder_from, error);
	if (fd < 0)
		return FALSE;
	if (fstat(fd, &st) != 0) {
		close(fd);
		return leave(w, "folder_unreadable", NULL);
	}
	close(fd);
	thing = add_thing(w, AXIS_MUSIC_MOVE_ALBUM, from, to, w->name_from, w->name_to, (guint64)st.st_ino);
	album = last_thing(w);
	{
		g_autofree gchar *a = key_of(w->name_from);
		g_autofree gchar *b = key_of(w->name_to);

		/* (The same name in other letters: a disk that sets those aside has no
		 * other way to it.) */
		thing->by_temp = from == to && strcmp(w->name_from, w->name_to) != 0 && strcmp(a, b) == 0;
	}

	/* The folders in it that songs are in, or go to. */
	for (i = 0; i < w->songs->len; i++) {
		const Song *song = g_ptr_array_index(w->songs, i);
		const gchar *whole;

		if (song->dir[0] == '\0' || is_disc(discs, song->dir))
			continue;
		whole = goes_whole(w, song->dir);
		add_disc(w, discs, song->dir, whole != NULL ? whole : song->dir, album);
	}
	for (i = 0; i < w->songs->len; i++) {
		const Song *song = g_ptr_array_index(w->songs, i);

		if (song->to_dir[0] == '\0' || disc_place(discs, song->to_dir, TRUE, album) != album)
			continue;
		/* (Another folder has that name now, and gets another.) */
		if (is_disc(discs, song->to_dir)) {
			g_autofree gchar *other = joined(w->look->folder_from, song->to_dir);
			g_autofree gchar *said = both(song->path, other);

			return leave(w, "taken", said);
		}
		add_disc(w, discs, entry_at(w, song->to_dir) != NULL ? song->to_dir : "", song->to_dir, album);
	}

	for (i = 0; i < w->songs->len; i++) {
		const Song *song = g_ptr_array_index(w->songs, i);
		g_autofree gchar *path = joined(song->dir, song->name);
		const Entry *entry = entry_at(w, path);

		thing = add_thing(w, AXIS_MUSIC_MOVE_SONG, disc_place(discs, song->dir, FALSE, album),
			disc_place(discs, song->to_dir, TRUE, album), song->name, song->to_name, song->inode);
		thing->song = song->id;
		thing->library_file = song->file;
		thing->size = song->size;
		thing->mtime_ns = (gint64)entry->st.st_mtim.tv_sec * G_GINT64_CONSTANT(1000000000) + entry->st.st_mtim.tv_nsec;
		thing->by_temp = axis_music_move_thing_moves(thing);
		renames = renames || thing->by_temp;
	}
	for (i = 0; i < w->entries->len; i++) {
		const Entry *entry = g_ptr_array_index(w->entries, i);
		g_autofree gchar *top = NULL;
		const gchar *slash = strchr(entry->path, '/');
		const gchar *name = entry->path;
		const Song *song;
		gint in = album;

		if (is_disc(discs, entry->path) || song_at(w, entry->path) != NULL)
			continue;
		top = slash != NULL ? g_strndup(entry->path, (gsize)(slash - entry->path)) : NULL;
		if (top != NULL && is_disc(discs, top)) {
			in = disc_place(discs, top, FALSE, album);
			name = slash + 1;
		}
		song = S_ISREG(entry->st.st_mode) ? song_of_lyrics(w, entry->path) : NULL;
		if (song != NULL) {
			g_autofree gchar *stem = stem_of(song->to_name);
			g_autofree gchar *renamed = g_strconcat(stem, strrchr(name, '.'), NULL);

			thing = add_thing(w, AXIS_MUSIC_MOVE_LYRICS, in, disc_place(discs, song->to_dir, TRUE, album), name, renamed,
				(guint64)entry->st.st_ino);
			thing->by_temp = axis_music_move_thing_moves(thing);
		} else {
			thing = add_thing(w, AXIS_MUSIC_MOVE_BESIDE, in, in, name, name, (guint64)entry->st.st_ino);
			if (renames && names_songs(name))
				thing->note = g_strdup("names_songs");
		}
		if (S_ISREG(entry->st.st_mode)) {
			thing->size = (gint64)entry->st.st_size;
			thing->mtime_ns = (gint64)entry->st.st_mtim.tv_sec * G_GINT64_CONSTANT(1000000000) +
				entry->st.st_mtim.tv_nsec;
		}
	}

	/* The folders that the moves leave empty. */
	for (i = 0; i < w->look->things->len; i++) {
		gboolean had = FALSE;
		guint j;

		thing = g_ptr_array_index(w->look->things, i);
		if (thing->kind != AXIS_MUSIC_MOVE_DISC || thing->made)
			continue;
		thing->empties = TRUE;
		for (j = 0; j < w->look->things->len; j++) {
			const AxisMusicMoveThing *other = g_ptr_array_index(w->look->things, j);

			if (other->in_from != (gint)i && other->in_to != (gint)i)
				continue;
			had = had || other->in_from == (gint)i;
			if (other->in_to == (gint)i)
				thing->empties = FALSE;
		}
		thing->empties = thing->empties && had;
	}
	/* (Whether anything is left in the folder that the album leaves is known
	 * when it has left: another album of the plan may leave it too.) */
	if (from >= 0 && from != to)
		((AxisMusicMoveThing *)g_ptr_array_index(w->look->things, from))->empties = TRUE;
	return TRUE;
}

/* ── What is in the way ─────────────────────────────────────────── */

/* Whether something has, or gets, the new name of a thing: a file of the disk
 * that stays, or another thing of the album. */
static gboolean
taken(
	Work     *w,
	GError  **error
){
	g_autoptr(GHashTable) names = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	GPtrArray *things = w->look->things;
	guint i;

	/* Two things of one new name in one folder. */
	for (i = 0; i < things->len; i++) {
		const AxisMusicMoveThing *thing = g_ptr_array_index(things, i);
		g_autofree gchar *before = axis_music_move_path(things, (gint)i, FALSE);
		g_autofree gchar *after = axis_music_move_path(things, (gint)i, TRUE);
		g_autofree gchar *key = key_of(after);
		const gchar *other;

		if (thing->kind == AXIS_MUSIC_MOVE_ARTIST || thing->empties)
			continue;
		other = g_hash_table_lookup(names, key);
		if (other != NULL) {
			g_autofree gchar *said = both(other, before);

			return leave(w, thing->kind == AXIS_MUSIC_MOVE_SONG ? "same_name" : "taken", said);
		}
		if (strlen(after) > PATH_BYTES || (thing->kind == AXIS_MUSIC_MOVE_ALBUM && strlen(after) > FOLDER_BYTES) || strlen(last_of(after)) > AXIS_LIBRARY_NAME_MAX) {
			g_autofree gchar *said = axis_library_name_display(before);

			return leave(w, "name_too_long", said);
		}
		g_hash_table_insert(names, g_steal_pointer(&key), g_steal_pointer(&before));
	}
	/* A folder that keeps its name while the songs leave it, and a song that
	 * gets that name. */
	for (i = 0; i < things->len; i++) {
		const AxisMusicMoveThing *thing = g_ptr_array_index(things, i);
		g_autofree gchar *after = axis_music_move_path(things, (gint)i, TRUE);
		g_autofree gchar *key = key_of(after);
		const gchar *other = thing->empties && thing->kind == AXIS_MUSIC_MOVE_DISC ? g_hash_table_lookup(names, key) :
			NULL;

		if (other != NULL) {
			g_autofree gchar *said = both(other, after);

			return leave(w, "taken", said);
		}
	}
	/* The album's folder, among those of the folder it goes to. */
	{
		const AxisMusicMoveThing *album = NULL;
		g_autoptr(GPtrArray) there = NULL;
		const gchar *like;
		gint fd;

		for (i = 0; i < things->len && album == NULL; i++) {
			const AxisMusicMoveThing *thing = g_ptr_array_index(things, i);

			if (thing->kind == AXIS_MUSIC_MOVE_ALBUM)
				album = thing;
		}
		if (!axis_music_move_thing_moves(album))
			return TRUE;
		if (album->in_to >= 0 && ((const AxisMusicMoveThing *)g_ptr_array_index(things, album->in_to))->made)
			return TRUE;
		fd = open_folder(w, w->parent_to, error);
		if (fd < 0)
			return FALSE;
		there = names_in(fd);
		close(fd);
		if (there == NULL)
			return leave(w, "folder_unreadable", w->parent_to);
		if (album->in_from == album->in_to) {
			for (i = 0; i < there->len; i++) {
				if (strcmp(g_ptr_array_index(there, i), w->name_from) == 0) {
					g_ptr_array_remove_index(there, i);
					break;
				}
			}
		}
		like = name_like(there, w->name_to);
		if (like != NULL) {
			g_autofree gchar *other = joined(w->parent_to, like);
			g_autofree gchar *said = both(w->look->folder_from, other);

			return leave(w, "folder_taken", said);
		}
	}
	return TRUE;
}

/* The paths of the songs and lyrics files, as a JSON list. */
static gchar *
paths_text(
	GPtrArray *things,
	gboolean   after
){
	g_autoptr(JsonBuilder) builder = json_builder_new();
	g_autoptr(JsonNode) node = NULL;
	guint i;

	json_builder_begin_array(builder);
	for (i = 0; i < things->len; i++) {
		const AxisMusicMoveThing *thing = g_ptr_array_index(things, i);
		g_autofree gchar *path = NULL;

		if (thing->kind != AXIS_MUSIC_MOVE_SONG && thing->kind != AXIS_MUSIC_MOVE_LYRICS)
			continue;
		path = axis_music_move_path(things, (gint)i, after);
		json_builder_add_string_value(builder, path);
	}
	json_builder_end_array(builder);
	node = json_builder_get_root(builder);
	return json_to_string(node, FALSE);
}

/* Whether the index has something at a new path that is not on the disk: a file
 * that it has not found since, or a folder that is gone. */
static gboolean
index_has(
	Work     *w,
	GError  **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *root = int_text(w->look->root);
	g_autofree gchar *before = paths_text(w->look->things, FALSE);
	g_autofree gchar *after = paths_text(w->look->things, TRUE);
	const gchar *params[5] = { root, after, before, w->look->folder_to,
		strcmp(w->look->folder_from, w->look->folder_to) != 0 ? "true" : "false" };

	/* (A new path that another song of the album leaves is free.) */
	if (!axis_db_conn_exec(w->conn, "SELECT x.path FROM (SELECT lf.rel_path AS path FROM library_file lf"
	        " WHERE lf.root_id = $1::bigint AND lf.rel_path = ANY (ARRAY(SELECT jsonb_array_elements_text($2::jsonb)))"
	        " AND lf.rel_path <> ALL (ARRAY(SELECT jsonb_array_elements_text($3::jsonb)))"
	        " UNION ALL SELECT lf.rel_path FROM library_file lf WHERE $5::boolean AND lf.root_id = $1::bigint"
	        "  AND lf.rel_path > $4 || '/' AND lf.rel_path < $4 || '0'"
	        " UNION ALL SELECT u.path FROM music_disk_unit u WHERE $5::boolean AND u.root_id = $1::bigint"
	        "  AND u.gone_at IS NULL AND (u.path = $4 OR (u.path > $4 || '/' AND u.path < $4 || '0'))) x"
	        " ORDER BY x.path LIMIT 1", 5, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) > 0) {
		g_autofree gchar *shown = axis_library_name_display(axis_db_result_get_text(row, 0, 0));

		return leave(w, "index_has_name", shown);
	}
	return TRUE;
}

/* Whether Axis may rename in the folders. */
static gboolean
writable(
	Work     *w,
	GError  **error
){
	GPtrArray *things = w->look->things;
	guint i;

	for (i = 0; i < things->len; i++) {
		const AxisMusicMoveThing *thing = g_ptr_array_index(things, i);
		g_autofree gchar *path = NULL;
		gboolean ok;
		gint fd;

		if (thing->made || !axis_music_move_kind_is_folder(thing->kind))
			continue;
		path = axis_music_move_path(things, (gint)i, FALSE);
		fd = open_folder(w, path, error);
		if (fd < 0)
			return FALSE;
		ok = faccessat(fd, ".", W_OK | X_OK, AT_EACCESS) == 0;
		close(fd);
		if (!ok) {
			g_autofree gchar *shown = axis_library_name_display(path);

			return leave(w, "folder_not_writable", shown);
		}
	}
	return TRUE;
}

static gboolean
rename_disk(Work *w)
{
	const AxisMusicFixHooks *hooks = w->self->fix_hooks;

	if (hooks != NULL && hooks->fs_type != 0)
		return axis_volume_lease_fs_type(hooks->fs_type);
	return axis_volume_lease_disk(w->guard);
}

/* ── One album ──────────────────────────────────────────────────── */

static gboolean
look_at(
	Work             *w,
	AxisMusicNaming   naming,
	GError          **error
){
	gboolean moves = FALSE;
	gint dir = -1;
	guint i;

	if (!load_album(w, error))
		return FALSE;
	if (w->look->reason != NULL || !find_folder(w) || w->look->reason != NULL)
		return TRUE;
	if (w->guard == NULL) {
		g_autoptr(GError) local = NULL;

		w->own = axis_volume_guard_acquire(w->self->storage, w->look->volume, AXIS_VOLUME_INTENT_READ, &local);
		if (w->own == NULL)
			return leave(w, "disk_away", local->message);
		w->guard = w->own;
	}
	if (!rename_disk(w))
		return leave(w, "filesystem", NULL);
	if (!others_in_folder(w, error) || !find_parent(w, error))
		return FALSE;
	if (!read_folder(w, &dir, error))
		return FALSE;
	if (dir >= 0)
		close(dir);
	if (w->look->reason != NULL)
		return TRUE;
	w->look->follows = follows(w, naming);
	w->name_to = album_name(w, w->parent_to, naming);
	w->look->folder_to = joined(w->parent_to, w->name_to);
	{
		g_autofree gchar *inside = g_strconcat(w->look->folder_from, "/", NULL);

		/* (Its songs are in the artist's folder itself.) */
		if (w->look->folder_stays == NULL && g_str_has_prefix(w->look->folder_to, inside))
			w->look->folder_stays = "is_artist_folder";
	}
	if (strcmp(w->look->folder_from, w->look->folder_to) == 0) {
		/* (It is where it goes, whatever else is in it: but its songs may not
		 * be put into folders among another album's.) */
		if (g_strcmp0(w->look->folder_stays, "other_songs") != 0 && g_strcmp0(w->look->folder_stays, "other_album") != 0)
			w->look->folder_stays = NULL;
	} else if (w->look->folder_stays != NULL) {
		g_free(w->look->folder_to);
		w->look->folder_to = g_strdup(w->look->folder_from);
		g_free(w->parent_to);
		w->parent_to = g_strdup(w->parent_from);
		g_free(w->name_to);
		w->name_to = g_strdup(w->name_from);
	}
	name_songs(w);
	if (!make_things(w, error))
		return FALSE;
	if (w->look->reason != NULL)
		return TRUE;
	for (i = 0; i < w->look->things->len; i++)
		moves = moves || axis_music_move_thing_moves(g_ptr_array_index(w->look->things, i));
	if (!moves) {
		if (w->look->folder_stays != NULL && strcmp(w->look->folder_stays, "is_artist_folder") != 0 &&
		    w->look->follows != (gint)naming)
			return leave(w, w->look->folder_stays, NULL);
		w->look->same = TRUE;
		return TRUE;
	}
	if (!taken(w, error))
		return FALSE;
	return w->look->reason != NULL || (index_has(w, error) && (w->look->reason != NULL || writable(w, error)));
}

AxisMusicMoveLook *
axis_music_move_look(
	AxisMusic        *self,
	AxisDbConn       *conn,
	AxisVolumeGuard  *guard,
	gint64            album,
	AxisMusicNaming   naming,
	GError          **error
){
	g_auto(Work) w = { 0 };
	g_autoptr(GError) local = NULL;

	g_return_val_if_fail(self != NULL && conn != NULL, NULL);

	w.self = self;
	w.conn = conn;
	w.guard = guard;
	w.album = album;
	w.look = g_new0(AxisMusicMoveLook, 1);
	w.look->follows = -1;
	w.look->things = g_ptr_array_new_with_free_func((GDestroyNotify)axis_music_move_thing_free);
	w.songs = g_ptr_array_new_with_free_func(song_free);
	w.entries = g_ptr_array_new_with_free_func(entry_free);
	if (!look_at(&w, naming, &local)) {
		/* (A fault of the album's disk is this album's: the plan goes on with
		 * the next.) */
		if (local->domain != AXIS_STORAGE_ERROR && (local->domain != G_IO_ERROR ||
		    local->code == G_IO_ERROR_CANCELLED)) {
			g_propagate_error(error, g_steal_pointer(&local));
			return NULL;
		}
		leave(&w, "disk_away", local->message);
	}
	return g_steal_pointer(&w.look);
}
