/*
 * axis-music-import.c - the import of music: who a download of an album is
 * for, which of its files are filed and where, and what the album records
 * of them
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 1c.)  The Music module is the owner of the
 * imports of music (src/import/: an owner with album_decide(), the run of
 * an album of axis-import-album.c).  A completed grab's download is
 * imported as a whole:
 *
 *  - resolve(): the album of the grab, the releases of its group that the
 *    store has (the official ones of audio only, and the one a person chose
 *    whatever it is), the songs it has (by recording, files of this very
 *    download left out so that a run taken up again finds them wanted),
 *    its format profile, the naming choice, the folders it is filed in
 *    (its own folder once it has one, else an artist's folder that the
 *    Music folder has, else the names Axis gives), and the cover the
 *    album's page shows, for cover.jpg.
 *  - album_decide(): the checks and the match of design.md section 6
 *    (decide() below): take, hold for a person, or refuse.  Only the songs
 *    the album lacks are filed; a file of a song it has stays with the
 *    download.
 *  - link(): a music_file for each file placed, a second copy of a song
 *    refused as a last line.
 *  - finished(): the release that matched, the album's folder and its
 *    artist's recorded, and the grab closed.
 *
 * Paths are made only from the album's metadata through axis-music-names.c,
 * never from a tag or a name inside the download; the import's run places
 * them through the volume write layer, never over a file.
 */

#include "modules/music/axis-music-private.h"
#include "modules/music/axis-music-assign.h"
#include "modules/music/axis-music-format.h"
#include "modules/music/axis-music-names.h"
#include "modules/music/axis-music-soulseek-folder.h"
#include "modules/music/axis-music-tag.h"
#include "modules/music/axis-music-words.h"
#include "modules/music/axis-music-move.h"

#include <string.h>

#include "acquire/axis-acquire.h"
#include "library/axis-library-hand.h"
#include "library/axis-library-name.h"
#include "release/axis-release-music.h"

/* ── What resolve() gathers ─────────────────────────────────────── */

/* (Stage 4.)  The most folders of a person's one question names (what it
 * begins with when it is asked again: AXIS_MUSIC_ASKED_AGAIN). */
#define AXIS_MUSIC_PERSON_DIRS_ASKED 8

typedef struct
{
	gint64  id;		/* meta_music_track */
	gint64  recording;	/* meta_music_recording */
	gchar  *recording_mbid;
	gint    medium;
	gint    position;
	gint    medium_tracks;
	gint64  length_ms;	/* -1 not known */
	gchar  *title;
} Track;

typedef struct
{
	gint64   id;
	gchar   *mbid;
	gchar   *title;
	gint     year;
	gint     media;
	gchar   *format;	/* its first medium's ("CD", "12\" Vinyl"), nullable */
	GArray  *tracks;	/* Track */
} Release;

/* (Task 8.15.)  A file of the album that a download's may replace. */
typedef struct
{
	gint64              music_file;
	gint64              track;
	gint64              recording;
	gint64              nlink;
	gboolean            present;
	gboolean            keep;	/* its library folder is one Axis keeps */
	gboolean            pinned;
	gboolean            used;
	gchar              *format;
	gchar              *root_name;
	AxisImportExisting *file;
} OldSong;

/* (The same.)  One song as a person confirmed it: a row of
 * music_replace_file. */
typedef struct
{
	gint                position;
	gint64              music_file;
	gint64              track;
	gint64              recording;
	gint64              release;
	gchar              *artist_dir;	/* bytes, as the unit's names */
	gchar              *album_dir;
	gchar              *disc_dir;	/* nullable */
	gchar              *name;
	gchar              *label;
	AxisImportExisting *file;	/* (nullable) the old file, while the library has it */
	gboolean            done;	/* the song's row names its new file */
} AgreedSong;

/* (The same.)  Replacing the album's files with the download's: worked out for
 * the page (@agreed %FALSE), or as a person confirmed (their music_replace
 * row). */
typedef struct
{
	gboolean   agreed;
	/* An earlier run replaced a song: the rest follows the record alone, for
	 * the album is not any more what the page showed. */
	gboolean   begun;
	gchar     *digest;	/* what the person confirmed */
	gint64     kept_s;
	GPtrArray *old;	/* OldSong */
	GPtrArray *songs;	/* AgreedSong */
	gchar     *stated;	/* what the decision worked out now */
} Replace;

/* What a run of an album's import is decided against (the target's
 * owner_data), and what its decision chose, for finished(). */
typedef struct
{
	gint64           album_id;
	gint64           title_id;
	gint64           artist_id;
	gint64           root_id;
	gchar           *title;
	gchar           *artist;
	gboolean         various;
	gint             year;
	gchar           *group_mbid;
	gchar           *profile;
	AxisMusicNaming  naming;
	/* (bytes, nullable) The folders the album is filed in when they are
	 * known: its own (music_album.folder), else an artist's folder of the
	 * Music folder. */
	gchar           *artist_dir;
	gchar           *album_dir;
	gint64           chosen;
	gint64           counted;
	GPtrArray       *releases;	/* Release */
	gboolean         only_others;	/* none of those, but releases that are not official or not audio only */
	GHashTable      *had;	/* recording ids (gint64*) */
	GArray          *counted_songs;	/* gint64: the counted release's recordings */
	AxisMusicFormat  formats[AXIS_MUSIC_MAX_FORMATS];
	guint            n_formats;
	/* What the sizes of a folder of Soulseek's gave, which it was grabbed for;
	 * AXIS_MUSIC_FORMAT_NONE for every other download. */
	AxisMusicFormat  grabbed_as;
	/* (Out of the decision.)  What its files are, when they are refused for being
	 * less than that; the rate is 0 when it is not known. */
	AxisMusicFormat  found_as;
	gint             found_kbps;
	AxisMusicSource  source;
	/* (Stage 4.)  The album's folder as recorded (music_album.folder,
	 * stored, nullable), the folders of the person's that hold songs of the
	 * album or files Axis did not file (PersonDir: load_person_dirs()), the
	 * download, a person's answer to filing among them (music_beside: how,
	 * and the token of the question answered), and the folders a confirmed
	 * "Get the missing songs" named (stored, the album's own first). */
	gchar           *recorded;
	GPtrArray       *person_dirs;
	gint64           download_id;
	gchar           *agreed_how;
	gchar           *agreed_question;
	gchar          **missing_folders;
	/* (Stage 4.)  What was put into an import folder: that folder's name,
	 * for the questions (%NULL for a download), and the token of the
	 * question of tracks that fit only in part that a person said yes to
	 * (%NULL for none): the yes counts for that question only. */
	gchar           *drop_folder;
	gchar           *near_question;
	/* The artist's folder is named after the artist (not a genre's or a
	 * letter's): finished() records it for the artist. */
	gboolean         artist_dir_fits;
	/* Set by the decision that took files: the release matched, and the
	 * folders' names (bytes). */
	gint64           matched;
	gchar           *filed_artist;
	gchar           *filed_album;
	/* Whether its songs are written with tags: the setting "Write tags at
	 * import" as the import began, or for what was put into an import
	 * folder, that folder's "Tag what this folder brings in". */
	gboolean         tags;
	Replace         *replace;	/* nullable */
} Album;

/* A file to file: what link() records of it (a unit's owner_data). */
typedef struct
{
	gint64  track;
	gint64  recording;
	gint64  release;
	gchar  *format;
	gchar  *codec;
	gint    lossless;	/* tri */
	gint    bit_depth;
	gint    sample_rate;
	gint64  bitrate;
	gint64  length_ms;
	/* (Task 8.15.)  The song's row, which names this file from now on; 0: a
	 * new one. */
	gint64  music_file;
} Filed;

/* (Stage 4.)  An audio file of a person's own folder that no album has:
 * what recognition read of it, else what its name says.  @tagged: it was
 * read, and its tags give a title or a recording id (only then can Axis
 * tell that it is not one of the album's songs). */
typedef struct
{
	gchar    *name;
	gchar    *title;
	gchar    *artist;
	gchar    *album;
	gchar    *recording_id;
	gint64    length_ms;
	gint      number;
	gint      disc;
	gboolean  tagged;
} PersonFile;

static void
person_file_free(PersonFile *file)
{
	g_free(file->name);
	g_free(file->title);
	g_free(file->artist);
	g_free(file->album);
	g_free(file->recording_id);
	g_free(file);
}

/*
 * (Stage 4.)  A folder of the person's in the album's Music folder that
 * holds songs of the album recognition linked, or audio files no album has
 * (load_person_dirs()): its path (stored, and in words), whether it is the
 * folder Axis files the album into (@naming, found in any letters, or
 * @recorded, music_album.folder), whether its name is the album's or
 * another album's of the artist, how many of its files are the album's
 * songs that recognition linked or an import filed, and songs of other
 * albums, and its files of no album.  What album_decide() found of those
 * against the release it matched: the songs of the album among them
 * (skipped), those tagged as another album's, and the files it cannot tell.
 */
typedef struct
{
	gchar     *path;
	gchar     *shown;
	gboolean   naming;
	gboolean   recorded;
	gboolean   named;
	gboolean   another;
	guint      linked;
	guint      filed;
	guint      foreign;
	GPtrArray *files;	/* PersonFile */
	guint      same;
	guint      other;
	GPtrArray *skipped;	/* const gchar *: titles */
	GPtrArray *untold;	/* const gchar *: the files' names */
} PersonDir;

static void
person_dir_free(PersonDir *dir)
{
	g_free(dir->path);
	g_free(dir->shown);
	g_clear_pointer(&dir->files, g_ptr_array_unref);
	g_clear_pointer(&dir->skipped, g_ptr_array_unref);
	g_clear_pointer(&dir->untold, g_ptr_array_unref);
	g_free(dir);
}

static void
track_clear(Track *track)
{
	g_free(track->recording_mbid);
	g_free(track->title);
}

static void
release_free(Release *release)
{
	if (release == NULL)
		return;
	g_free(release->mbid);
	g_free(release->title);
	g_free(release->format);
	g_clear_pointer(&release->tracks, g_array_unref);
	g_free(release);
}

static void
old_song_free(gpointer data)
{
	OldSong *old = data;

	g_free(old->format);
	g_free(old->root_name);
	axis_import_existing_free(old->file);
	g_free(old);
}

static void
agreed_song_free(gpointer data)
{
	AgreedSong *song = data;

	g_free(song->artist_dir);
	g_free(song->album_dir);
	g_free(song->disc_dir);
	g_free(song->name);
	g_free(song->label);
	axis_import_existing_free(song->file);
	g_free(song);
}

static Replace *
replace_new(void)
{
	Replace *replace = g_new0(Replace, 1);

	replace->old = g_ptr_array_new_with_free_func(old_song_free);
	replace->songs = g_ptr_array_new_with_free_func(agreed_song_free);
	return replace;
}

static void
replace_free(Replace *replace)
{
	if (replace == NULL)
		return;
	g_free(replace->digest);
	g_free(replace->stated);
	g_ptr_array_unref(replace->old);
	g_ptr_array_unref(replace->songs);
	g_free(replace);
}

static void
album_free(Album *album)
{
	if (album == NULL)
		return;
	g_free(album->title);
	g_free(album->artist);
	g_free(album->group_mbid);
	g_free(album->profile);
	g_free(album->artist_dir);
	g_free(album->album_dir);
	g_clear_pointer(&album->releases, g_ptr_array_unref);
	g_clear_pointer(&album->had, g_hash_table_unref);
	g_clear_pointer(&album->counted_songs, g_array_unref);
	g_free(album->filed_artist);
	g_free(album->filed_album);
	g_free(album->recorded);
	g_clear_pointer(&album->person_dirs, g_ptr_array_unref);
	g_free(album->agreed_how);
	g_free(album->agreed_question);
	g_strfreev(album->missing_folders);
	g_free(album->drop_folder);
	g_free(album->near_question);
	replace_free(album->replace);
	g_free(album);
}

static void
filed_free(Filed *filed)
{
	if (filed == NULL)
		return;
	g_free(filed->format);
	g_free(filed->codec);
	g_free(filed);
}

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

	if (!axis_db_result_get_int64(result, row, column, &value))
		return 0;
	return value;
}

static gboolean
row_bool(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	gboolean value = FALSE;

	axis_db_result_get_boolean(result, row, column, &value);
	return value;
}

/* The bytes of a stored name, %NULL when it is none. */
static gchar *
stored_bytes(const gchar *stored)
{
	g_autoptr(GString) bytes = NULL;

	if (stored == NULL || stored[0] == '\0' || !axis_library_name_decode(stored, &bytes) || bytes->len == 0 ||
	    memchr(bytes->str, '/', bytes->len) != NULL)
		return NULL;
	return g_strndup(bytes->str, bytes->len);
}

static gchar *
bytes_stored(const gchar *bytes)
{
	GString *out = g_string_new(NULL);

	axis_library_name_encode(out, bytes, strlen(bytes));
	return g_string_free(out, FALSE);
}

/* (Stage 4.)  The bytes of a stored path of one name or more ("Rock/Bo
 * Sample"), each name as stored_bytes() takes it; %NULL when one is not. */
static gchar *
stored_path_bytes(const gchar *stored)
{
	g_auto(GStrv) parts = NULL;
	GString *out;
	guint i;

	if (stored == NULL || stored[0] == '\0')
		return NULL;
	parts = g_strsplit(stored, "/", -1);
	out = g_string_new(NULL);
	for (i = 0; parts[i] != NULL; i++) {
		g_autofree gchar *name = stored_bytes(parts[i]);

		if (name == NULL || strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
			g_string_free(out, TRUE);
			return NULL;
		}
		if (i > 0)
			g_string_append_c(out, '/');
		g_string_append(out, name);
	}
	return g_string_free(out, FALSE);
}

/* The stored form of a path of bytes of one name or more. */
static gchar *
bytes_path_stored(const gchar *bytes)
{
	g_auto(GStrv) parts = g_strsplit(bytes, "/", -1);
	GString *out = g_string_new(NULL);
	guint i;

	for (i = 0; parts[i] != NULL; i++) {
		if (i > 0)
			g_string_append_c(out, '/');
		axis_library_name_encode(out, parts[i], strlen(parts[i]));
	}
	return g_string_free(out, FALSE);
}

/* The last name of a path of bytes. */
static const gchar *
last_name(const gchar *bytes)
{
	const gchar *slash = strrchr(bytes, '/');

	return slash != NULL ? slash + 1 : bytes;
}

/* ── resolve() ──────────────────────────────────────────────────── */

static gboolean
load_releases(
	AxisDbConn  *conn,
	Album       *album,
	GError     **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(AxisDbResult) tracks = NULL;
	g_autoptr(GString) ids = g_string_new("{");
	g_autofree gchar *title = int_text(album->title_id);
	g_autofree gchar *chosen = int_text(album->chosen);
	const gchar *params[2];
	guint i;

	params[0] = title;
	params[1] = chosen;
	/* The group's official releases of audio only, and one a person chose
	 * whatever it is (design.md section 6, the candidates). */
	if (!axis_db_conn_exec(conn, "SELECT r.id, r.mbid, r.title, coalesce(extract(year FROM r.release_date)::integer, 0),"
	        " r.media_count, (SELECT m.format FROM meta_music_medium m WHERE m.release_id = r.id ORDER BY m.position"
	        " LIMIT 1) FROM meta_music_release r WHERE r.title_id = $1::bigint AND NOT r.gone"
	        " AND ((r.audio_only AND (r.status IS NULL OR r.status = 'official')) OR r.id = $2::bigint)"
	        " ORDER BY r.id LIMIT 200", 2, params, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		Release *release = g_new0(Release, 1);

		release->id = row_int(rows, i, 0);
		release->mbid = g_strdup(axis_db_result_get_text(rows, i, 1));
		release->title = g_strdup(axis_db_result_get_text(rows, i, 2));
		release->year = (gint)row_int(rows, i, 3);
		release->media = (gint)row_int(rows, i, 4);
		release->format = g_strdup(axis_db_result_get_text(rows, i, 5));
		release->tracks = g_array_new(FALSE, TRUE, sizeof(Track));
		g_array_set_clear_func(release->tracks, (GDestroyNotify)track_clear);
		g_ptr_array_add(album->releases, release);
		g_string_append_printf(ids, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "", release->id);
	}
	g_string_append_c(ids, '}');
	if (album->releases->len == 0) {
		g_autoptr(AxisDbResult) others = NULL;

		/* (None to compare with: none known, or only others.) */
		if (!axis_db_conn_exec(conn, "SELECT EXISTS (SELECT 1 FROM meta_music_release r WHERE r.title_id = $1::bigint"
		        " AND NOT r.gone)", 1, params, &others, error))
			return FALSE;
		album->only_others = row_bool(others, 0, 0);
		return TRUE;
	}
	params[0] = ids->str;
	if (!axis_db_conn_exec(conn, "SELECT t.release_id, t.id, t.recording_id, rec.mbid, t.medium, t.position,"
	        " m.track_count, coalesce(t.length_ms, -1), t.title FROM meta_music_track t"
	        " JOIN meta_music_recording rec ON rec.id = t.recording_id"
	        " JOIN meta_music_medium m ON m.release_id = t.release_id AND m.position = t.medium"
	        " WHERE t.release_id = ANY ($1::bigint[]) ORDER BY t.release_id, t.medium, t.position", 1, params, &tracks,
	        error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(tracks); i++) {
		gint64 release_id = row_int(tracks, i, 0);
		Release *release = NULL;
		Track track;
		guint r;

		for (r = 0; r < album->releases->len && release == NULL; r++) {
			Release *candidate = g_ptr_array_index(album->releases, r);

			if (candidate->id == release_id)
				release = candidate;
		}
		if (release == NULL || release->tracks->len >= AXIS_MUSIC_ASSIGN_MAX_TRACKS + 1)
			continue;
		memset(&track, 0, sizeof(track));
		track.id = row_int(tracks, i, 1);
		track.recording = row_int(tracks, i, 2);
		track.recording_mbid = g_strdup(axis_db_result_get_text(tracks, i, 3));
		track.medium = (gint)row_int(tracks, i, 4);
		track.position = (gint)row_int(tracks, i, 5);
		track.medium_tracks = (gint)row_int(tracks, i, 6);
		track.length_ms = row_int(tracks, i, 7);
		track.title = g_strdup(axis_db_result_get_text(tracks, i, 8));
		g_array_append_val(release->tracks, track);
	}
	return TRUE;
}

/* The folders the album is filed in, when they are known: its own, else
 * an artist's folder recorded for its artist or one the Music folder has of
 * that name, in any case (a folder a person made, named otherwise). */
static gboolean
load_folders(
	AxisDbConn   *conn,
	Album        *album,
	const gchar  *own,
	GError      **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *artist = int_text(album->artist_id);
	g_autofree gchar *root = int_text(album->root_id);
	g_autofree gchar *named = axis_music_name_artist(album->artist, album->various);
	g_autofree gchar *named_stored = bytes_stored(named);
	const gchar *params[2];

	/* (Its own folder at any depth, "Rock/Bo Sample/Copperfen Nights": the
	 * folder it is in, and its name.) */
	if (own != NULL && strchr(own, '/') != NULL) {
		g_autofree gchar *path = stored_path_bytes(own);
		const gchar *slash = path != NULL ? strrchr(path, '/') : NULL;

		if (slash != NULL && slash != path && slash[1] != '\0') {
			album->artist_dir = g_strndup(path, (gsize)(slash - path));
			album->album_dir = g_strdup(slash + 1);
			album->artist_dir_fits = album->artist != NULL &&
				axis_music_artists_same(last_name(album->artist_dir), album->artist);
			return TRUE;
		}
	}
	params[0] = artist;
	params[1] = root;
	if (album->artist_id > 0) {
		if (!axis_db_conn_exec(conn, "SELECT f.folder FROM music_artist_folder f JOIN music_artist m"
		        " ON m.id = f.artist_id WHERE m.artist_id = $1::bigint AND f.root_id = $2::bigint", 2, params, &rows,
		        error))
			return FALSE;
		if (axis_db_result_get_n_rows(rows) > 0)
			album->artist_dir = stored_path_bytes(axis_db_result_get_text(rows, 0, 0));
		g_clear_pointer(&rows, axis_db_result_free);
		if (album->artist_dir != NULL) {
			album->artist_dir_fits = TRUE;
			return TRUE;
		}
	}
	/* (The index's folders at the top of the Music folder: what its last
	 * complete scan saw there.) */
	params[0] = root;
	params[1] = named_stored;
	if (!axis_db_conn_exec(conn, "SELECT d.name FROM library_dir d JOIN library_dir top ON top.id = d.parent_id"
	        " AND top.root_id = d.root_id AND top.path = '' WHERE d.root_id = $1::bigint AND lower(d.name) = lower($2)"
	        " ORDER BY d.name = $2 DESC, d.name LIMIT 1", 2, params, &rows, error))
		return FALSE;
	if (axis_db_result_get_n_rows(rows) > 0)
		album->artist_dir = stored_bytes(axis_db_result_get_text(rows, 0, 0));
	album->artist_dir_fits = TRUE;
	return TRUE;
}

/* Whether @a and @b (bytes) are one name, in other letters or another
 * Unicode form as well (a disk that ignores case, a Mac's NFD). */
static gboolean
same_folded(
	const gchar *a,
	const gchar *b
){
	g_autofree gchar *da = NULL;
	g_autofree gchar *db = NULL;
	g_autofree gchar *fa = NULL;
	g_autofree gchar *fb = NULL;

	if (strcmp(a, b) == 0)
		return TRUE;
	if (!g_utf8_validate(a, -1, NULL) || !g_utf8_validate(b, -1, NULL))
		return FALSE;
	da = g_utf8_normalize(a, -1, G_NORMALIZE_NFD);
	db = g_utf8_normalize(b, -1, G_NORMALIZE_NFD);
	if (da == NULL || db == NULL)
		return FALSE;
	fa = g_utf8_casefold(da, -1);
	fb = g_utf8_casefold(db, -1);
	return strcmp(fa, fb) == 0;
}

/* (Stage 4.)  The person's folder at @path (stored), listed once. */
static PersonDir *
person_dir_at(
	Album       *album,
	const gchar *path
){
	PersonDir *dir;
	guint i;

	for (i = 0; i < album->person_dirs->len; i++) {
		dir = g_ptr_array_index(album->person_dirs, i);
		if (strcmp(dir->path, path) == 0)
			return dir;
	}
	dir = g_new0(PersonDir, 1);
	dir->path = g_strdup(path);
	dir->shown = axis_library_name_display(path);
	dir->files = g_ptr_array_new_with_free_func((GDestroyNotify)person_file_free);
	dir->skipped = g_ptr_array_new();
	dir->untold = g_ptr_array_new();
	g_ptr_array_add(album->person_dirs, dir);
	return dir;
}

/*
 * (Stage 4.)  The audio files of @dir (and of the folders below it, a
 * disc's) as the library index has them: the album's songs that
 * recognition linked or an import filed, songs of other albums, and files
 * of no album, as recognition read them (music_disk_file) or else as their
 * names say.  A file an import of the album placed and did not record yet
 * (a run that died after it published the file, and a scan since) is the
 * album's, never the person's.  The inodes of all of them in @inodes, for
 * the run's reading of the folders on disk.
 */
static gboolean
load_dir_files(
	AxisDbConn   *conn,
	Album        *album,
	PersonDir    *dir,
	GArray       *inodes,
	GError      **error
){
	g_autoptr(AxisDbResult) files = NULL;
	g_autofree gchar *root = int_text(album->root_id);
	g_autofree gchar *id = int_text(album->album_id);
	const gchar *params[3];
	guint i;

	params[0] = root;
	params[1] = dir->path;
	params[2] = id;
	if (!axis_db_conn_exec(conn, "SELECT f.base_name, f.inode, m.title, m.artist, m.recording_id,"
	        " coalesce(m.duration_ms, -1), coalesce(m.track, 0), coalesce(m.disc, 0), m.album,"
	        " (m.title IS NOT NULL OR m.recording_id IS NOT NULL), coalesce(mf.album_id, 0), mf.came,"
	        " EXISTS (SELECT 1 FROM import_file x JOIN import i ON i.id = x.import_id WHERE i.module = '"
	        AXIS_MUSIC_MODULE_ID "' AND i.owner_id = $3::bigint AND x.dest_inode = f.inode AND x.dest_dir IS NOT NULL"
	        " AND x.dest_name IS NOT NULL AND f.rel_path = x.dest_dir || '/' || x.dest_name)"
	        " FROM library_dir d JOIN library_file f ON f.root_id = d.root_id AND f.dir_hash = d.path_hash"
	        " LEFT JOIN music_disk_file m ON m.file_id = f.id AND m.ok AND m.size = f.size AND m.inode = f.inode"
	        " LEFT JOIN music_file mf ON mf.file_id = f.id"
	        " WHERE d.root_id = $1::bigint AND (d.path = $2 OR left(d.path, length($2) + 1) = $2 || '/')"
	        " AND f.state = 'present' ORDER BY f.rel_path LIMIT 2000", 3, params, &files, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(files); i++) {
		const gchar *base = axis_db_result_get_text(files, i, 0);
		g_autofree gchar *name = NULL;
		guint64 inode = (guint64)row_int(files, i, 1);
		gint64 owner = row_int(files, i, 10);
		PersonFile *file;
		gint number = 0;
		gint disc = 0;
		gchar *title = NULL;

		if (base == NULL || !axis_import_audio_extension(base, strlen(base)))
			continue;
		g_array_append_val(inodes, inode);
		if (row_bool(files, i, 12)) {
			/* (Placed by an import of the album: its own.) */
			dir->filed++;
			continue;
		}
		if (owner == album->album_id) {
			if (g_strcmp0(axis_db_result_get_text(files, i, 11), "identify") == 0)
				dir->linked++;
			else
				dir->filed++;
			continue;
		}
		if (owner > 0) {
			dir->foreign++;
			continue;
		}
		name = axis_library_name_display(base);
		file = g_new0(PersonFile, 1);
		file->name = g_steal_pointer(&name);
		file->artist = g_strdup(axis_db_result_get_text(files, i, 3));
		file->album = g_strdup(axis_db_result_get_text(files, i, 8));
		axis_music_name_facts(file->name, file->artist, &number, &disc, &title);
		file->title = axis_db_result_is_null(files, i, 2) ? title : g_strdup(axis_db_result_get_text(files, i, 2));
		if (file->title != title)
			g_free(title);
		file->recording_id = g_strdup(axis_db_result_get_text(files, i, 4));
		file->length_ms = row_int(files, i, 5);
		file->number = row_int(files, i, 6) > 0 ? (gint)row_int(files, i, 6) : number;
		file->disc = row_int(files, i, 7) > 0 ? (gint)row_int(files, i, 7) : disc;
		file->tagged = row_bool(files, i, 9);
		g_ptr_array_add(dir->files, file);
	}
	return TRUE;
}

/*
 * (Stage 4.)  Every folder of the album's Music folder that may hold the
 * person's own songs of it, read whole (load_dir_files()):
 *
 *  - the folders recognition linked to the album (sure);
 *  - the album's recorded folder, and the folder Axis would file it into
 *    (its own, else the names Axis gives, in the artist's folder), found in
 *    any letters and Unicode form;
 *  - the folders recognition found and did not link, whose files name the
 *    album whatever the folders are named: one that waits for a person with
 *    the album among its answers or as the album its tracks fit, one whose
 *    tags name its release group, and one whose tags or names give both its
 *    title and its artist (whole names: "Sample" is not "Bo Sample").  A
 *    folder recognized for sure as another album is not this album's, nor
 *    one a person said is none of the albums Axis asked about, nor one the
 *    index lost.
 *
 * A folder that holds only songs an import filed is the album's own and not
 * listed.  The others go to the run as well (the target's
 * album_person_dirs and album_person_inodes), which reads them on disk
 * before it files anything.
 */
static gboolean
load_person_dirs(
	AxisDbConn        *conn,
	Album             *album,
	AxisImportTarget  *target,
	GError           **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(AxisDbResult) others = NULL;
	g_autoptr(GArray) inodes = g_array_new(FALSE, FALSE, sizeof(guint64));
	g_autoptr(GString) ids = g_string_new("{");
	g_autofree gchar *root = int_text(album->root_id);
	g_autofree gchar *id = int_text(album->album_id);
	g_autofree gchar *title = int_text(album->title_id);
	g_autofree gchar *artist_dir = album->artist_dir != NULL ? g_strdup(album->artist_dir) :
		axis_music_name_artist(album->artist, album->various);
	g_autofree gchar *album_dir = album->album_dir != NULL ? g_strdup(album->album_dir) :
		axis_music_name_album(album->naming, artist_dir, album->year, album->title);
	g_autofree gchar *artist_stored = NULL;
	const gchar *params[3];
	guint found = 0;
	guint i;

	album->person_dirs = g_ptr_array_new_with_free_func((GDestroyNotify)person_dir_free);
	if (album->root_id <= 0)
		return TRUE;
	/* (The artist's other albums that the catalogue has, by title: a folder
	 * named for one is no folder of this album's own.) */
	params[0] = title;
	if (!axis_db_conn_exec(conn, "SELECT DISTINCT t.title FROM meta_title t JOIN meta_music_credit c ON c.title_id = t.id"
	        " WHERE t.kind = 'album' AND t.id <> $1::bigint AND c.artist_id IN (SELECT artist_id FROM meta_music_credit"
	        " WHERE title_id = $1::bigint) LIMIT 2000", 1, params, &others, error))
		return FALSE;

	/* The folders recognition linked to the album, and the album's own. */
	params[0] = id;
	params[1] = root;
	if (!axis_db_conn_exec(conn, "SELECT u.path, u.name_album FROM music_disk_unit u WHERE u.album_id = $1::bigint"
	        " AND u.root_id = $2::bigint AND u.state = 'sure' AND u.kind = 'album' AND u.gone_at IS NULL AND u.path <> ''"
	        " ORDER BY u.path LIMIT 50", 2, params, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		PersonDir *dir = person_dir_at(album, axis_db_result_get_text(rows, i, 0));
		const gchar *name = axis_db_result_get_text(rows, i, 1);

		dir->named = dir->named || (name != NULL && album->title != NULL && axis_music_titles_same(name, album->title));
	}
	g_clear_pointer(&rows, axis_db_result_free);
	if (album->recorded != NULL)
		person_dir_at(album, album->recorded)->recorded = TRUE;

	/* The folder Axis would file the album into, in any letters.
	 * (library_dir.name is of the C collation, whose lower() is ASCII's
	 * only: a name with other letters is read and compared here.  An
	 * artist's folder below another, "Rock/Bo Sample", is the one at that
	 * path.) */
	if (artist_dir != NULL && album_dir != NULL) {
		g_autoptr(AxisDbResult) artists = NULL;

		artist_stored = bytes_path_stored(artist_dir);
		params[0] = root;
		params[1] = artist_stored;
		if (strchr(artist_dir, '/') != NULL) {
			if (!axis_db_conn_exec(conn, "SELECT d.id, d.name FROM library_dir d WHERE d.root_id = $1::bigint"
			        " AND d.path = $2 LIMIT 1", 2, params, &artists, error))
				return FALSE;
		} else if (!axis_db_conn_exec(conn, "SELECT d.id, d.name FROM library_dir d JOIN library_dir top"
		        " ON top.id = d.parent_id AND top.root_id = d.root_id AND top.path = '' WHERE d.root_id = $1::bigint"
		        " AND (lower(d.name) = lower($2) OR d.name !~ '^[ -~]*$') ORDER BY d.id LIMIT 1000", 2, params, &artists,
		        error)) {
			return FALSE;
		}
		for (i = 0; i < axis_db_result_get_n_rows(artists); i++) {
			g_autofree gchar *name = stored_bytes(axis_db_result_get_text(artists, i, 1));

			if (name == NULL || !same_folded(name, last_name(artist_dir)))
				continue;
			g_string_append_printf(ids, "%s%" G_GINT64_FORMAT, found > 0 ? "," : "", row_int(artists, i, 0));
			found++;
		}
		g_string_append_c(ids, '}');
		if (found > 0) {
			params[0] = ids->str;
			if (!axis_db_conn_exec(conn, "SELECT d.name, d.path FROM library_dir d WHERE d.parent_id = ANY ($1::bigint[])"
			        " ORDER BY d.path LIMIT 5000", 1, params, &rows, error))
				return FALSE;
			for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
				g_autofree gchar *name = stored_bytes(axis_db_result_get_text(rows, i, 0));
				const gchar *path = axis_db_result_get_text(rows, i, 1);
				PersonDir *dir;

				if (name == NULL || path == NULL || !same_folded(name, album_dir))
					continue;
				dir = person_dir_at(album, path);
				dir->naming = TRUE;
				dir->named = TRUE;
			}
			g_clear_pointer(&rows, axis_db_result_free);
		}
	}

	/* The folders recognition found and did not link, whose files name the
	 * album. */
	params[0] = root;
	params[1] = title;
	params[2] = album->group_mbid;
	if (!axis_db_conn_exec(conn, "SELECT u.path, u.read_album, u.read_artist,"
	        " $2::bigint = ANY (u.candidates) OR u.title_id = $2::bigint"
	        " OR u.answer_title_id = $2::bigint OR u.read_group_id = $3, u.name_album, u.name_artist"
	        " FROM music_disk_unit u WHERE u.root_id = $1::bigint AND u.kind = 'album' AND u.state <> 'sure'"
	        " AND u.code IS DISTINCT FROM 'none_of_these' AND u.gone_at IS NULL AND u.path <> ''"
	        " ORDER BY u.path LIMIT 20000", 3, params, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		const gchar *read_album = axis_db_result_get_text(rows, i, 1);
		const gchar *read_artist = axis_db_result_get_text(rows, i, 2);
		const gchar *name_album = axis_db_result_get_text(rows, i, 4);
		const gchar *name_artist = axis_db_result_get_text(rows, i, 5);
		gboolean names = FALSE;
		PersonDir *dir;

		if (album->title != NULL && album->artist != NULL && read_album != NULL && read_artist != NULL &&
		    axis_music_titles_same(read_album, album->title) && axis_music_artists_same(read_artist, album->artist))
			names = TRUE;
		if (!names && album->title != NULL && album->artist != NULL && name_album != NULL && name_artist != NULL &&
		    axis_music_titles_same(name_album, album->title) && axis_music_artists_same(name_artist, album->artist))
			names = TRUE;
		if (!row_bool(rows, i, 3) && !names)
			continue;
		if (album->person_dirs->len >= 50)
			break;
		dir = person_dir_at(album, axis_db_result_get_text(rows, i, 0));
		dir->named = dir->named || (name_album != NULL && album->title != NULL &&
			axis_music_titles_same(name_album, album->title));
		/* (A name of another album of the artist's.) */
		if (!dir->named && name_album != NULL) {
			guint o;

			for (o = 0; o < axis_db_result_get_n_rows(others) && !dir->another; o++) {
				const gchar *other = axis_db_result_get_text(others, o, 0);

				dir->another = other != NULL && axis_music_titles_same(name_album, other);
			}
		}
	}

	/* Each read whole; one with nothing of the person's is not listed. */
	for (i = 0; i < album->person_dirs->len; ) {
		PersonDir *dir = g_ptr_array_index(album->person_dirs, i);

		if (!load_dir_files(conn, album, dir, inodes, error))
			return FALSE;
		if (dir->linked == 0 && dir->foreign == 0 && dir->files->len == 0) {
			g_ptr_array_remove_index(album->person_dirs, i);
			continue;
		}
		/* (Its last name, another album's of the artist.) */
		if (!dir->named && !dir->another) {
			g_autofree gchar *bytes = stored_path_bytes(dir->path);
			guint o;

			for (o = 0; bytes != NULL && o < axis_db_result_get_n_rows(others) && !dir->another; o++) {
				const gchar *other = axis_db_result_get_text(others, o, 0);

				dir->another = other != NULL && axis_music_titles_same(last_name(bytes), other);
			}
		}
		i++;
	}
	if (album->person_dirs->len == 0)
		return TRUE;
	target->album_person_dirs = g_ptr_array_new_with_free_func(g_free);
	for (i = 0; i < album->person_dirs->len; i++) {
		const PersonDir *dir = g_ptr_array_index(album->person_dirs, i);
		gchar *bytes = stored_path_bytes(dir->path);

		if (bytes != NULL)
			g_ptr_array_add(target->album_person_dirs, bytes);
	}
	target->album_person_inodes = g_steal_pointer(&inodes);
	return TRUE;
}

/* The words of a text[] as array_to_string(..., E'\x1f') gives them. */
static void
read_formats(
	Album       *album,
	const gchar *joined
){
	g_auto(GStrv) words = joined != NULL ? g_strsplit(joined, "\x1f", AXIS_MUSIC_MAX_FORMATS + 1) : NULL;
	guint i;

	album->n_formats = 0;
	for (i = 0; words != NULL && words[i] != NULL && album->n_formats < AXIS_MUSIC_MAX_FORMATS; i++) {
		AxisMusicFormat format;

		if (axis_music_format_from_name(words[i], FALSE, &format) && format != AXIS_MUSIC_FORMAT_NONE)
			album->formats[album->n_formats++] = format;
	}
}

/* The cover the album's page shows, when it is stored as a JPEG. */
static GBytes *
read_cover(
	AxisMusic   *self,
	const gchar *provider,
	const gchar *ref
){
	g_autofree gchar *hash = NULL;
	g_autofree gchar *type = NULL;
	g_autoptr(GError) local = NULL;
	GBytes *data = NULL;

	if (self->meta == NULL || provider == NULL || ref == NULL)
		return NULL;
	hash = axis_meta_artwork_find(self->meta, provider, ref, AXIS_META_ART_POSTER, TRUE);
	if (hash == NULL || !axis_meta_artwork_read(self->meta, hash, &data, &type, &local))
		return NULL;
	if (g_strcmp0(type, "image/jpeg") != 0) {
		g_bytes_unref(data);
		return NULL;
	}
	return data;
}

/* ── Replacing the album's files by hand (task 8.15) ────────────── */

static AxisImportExisting *
existing_at(
	AxisDbResult *rows,
	guint         row,
	guint         column
){
	AxisImportExisting *file;

	if (axis_db_result_is_null(rows, row, column))
		return NULL;
	file = g_new0(AxisImportExisting, 1);
	file->library_file_id = row_int(rows, row, column);
	file->root_id = row_int(rows, row, column + 1);
	file->volume_id = row_int(rows, row, column + 2);
	file->root_path = g_strdup(axis_db_result_get_text(rows, row, column + 3));
	file->rel_path = g_strdup(axis_db_result_get_text(rows, row, column + 4));
	file->inode = row_int(rows, row, column + 5);
	file->size = row_int(rows, row, column + 6);
	file->quality = AXIS_QUALITY_UNKNOWN;
	return file;
}

#define EXISTING_COLUMNS "lf.id, lf.root_id, r.volume_id, r.rel_path, lf.rel_path, coalesce(lf.inode, 0), lf.size"

/* The album's files as they are now, into its Replace.  (The name that an
 * earlier run of the download's import gave one in the recycle folder, and which
 * a scan counted since, is Axis's own and no other program's.  A crash may have
 * left it unrecorded, so that its row still says "moving": the run finds that out
 * before it looks at the disk, where it counts the names again before it replaces
 * the first song, replace_look().  So a name that is another program's, and is
 * taken for Axis's here, stops the run there.) */
static gboolean
load_old_songs(
	AxisDbConn  *conn,
	Album       *album,
	GError     **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *id = int_text(album->album_id);
	g_autofree gchar *download = int_text(album->download_id);
	const gchar *params[2] = { id, download };
	guint i;

	if (!axis_db_conn_exec(conn, "SELECT m.id, coalesce(m.track_id, 0), coalesce(m.recording_id, 0),"
	        " lf.nlink - (CASE WHEN lf.nlink > 1 AND EXISTS (SELECT 1 FROM import_recycle c JOIN import i ON i.id = c.import_id"
	        "  WHERE i.download_id = $2::bigint AND c.volume_id = lf.volume_id AND c.inode = lf.inode AND c.how = 'linked'"
	        "  AND c.state IN ('moving', 'kept')) THEN 1 ELSE 0 END),"
	        " lf.state = 'present', r.mode = 'keep', lf.pinned_downloads, m.format, r.name, " EXISTING_COLUMNS
	        " FROM music_file m JOIN library_file lf ON lf.id = m.file_id JOIN library_root r ON r.id = lf.root_id"
	        " WHERE m.album_id = $1::bigint ORDER BY m.id", 2, params, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		OldSong *old = g_new0(OldSong, 1);

		old->music_file = row_int(rows, i, 0);
		old->track = row_int(rows, i, 1);
		old->recording = row_int(rows, i, 2);
		old->nlink = row_int(rows, i, 3);
		old->present = row_bool(rows, i, 4);
		old->keep = row_bool(rows, i, 5);
		old->pinned = row_bool(rows, i, 6);
		old->format = g_strdup(axis_db_result_get_text(rows, i, 7));
		old->root_name = g_strdup(axis_db_result_get_text(rows, i, 8));
		old->file = existing_at(rows, i, 9);
		g_ptr_array_add(album->replace->old, old);
	}
	return TRUE;
}

/* Whether the new file of the song f of music_replace a has the old one's name,
 * as a scan saw it before the run that gave it that name could say so: the
 * index has the file of import_file at the old one's row, and the old one is in
 * the recycle folder by this import. */
#define TAKEN_SQL "EXISTS (SELECT 1 FROM import_file p JOIN library_file n ON n.id = f.file_id AND n.inode <> f.inode" \
	" JOIN import_recycle c ON c.import_id = p.import_id AND c.inode = f.inode AND c.state = 'kept'" \
	" WHERE p.import_id = a.import_id AND p.position = f.position AND p.step IN ('temp', 'swapped', 'published')" \
	" AND n.inode IN (p.temp_inode, p.dest_inode))"

/* What a person confirmed for the open import of the album's download, when it
 * was their own grab: nothing but their press on the confirmation page makes
 * the row, and a grab that Axis made by itself is never read as one. */
static gboolean
load_agreed(
	AxisDbConn        *conn,
	Album             *album,
	AxisImportTarget  *target,
	GError           **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *id = int_text(album->album_id);
	g_autofree gchar *download = int_text(album->download_id);
	g_autofree gchar *grab = int_text(target->grab_id);
	const gchar *params[3] = { id, download, grab };
	guint i;

	if (album->download_id <= 0 || target->grab_id <= 0)
		return TRUE;
	if (!axis_db_conn_exec(conn, "SELECT a.id, a.digest, a.retention_s, EXISTS (SELECT 1 FROM import_file f"
	        "  WHERE f.import_id = a.import_id AND (f.library_file_id IS NOT NULL OR f.step = 'published'))"
	        " OR EXISTS (SELECT 1 FROM music_replace_file f WHERE f.replace_id = a.id AND " TAKEN_SQL ")"
	        " FROM music_replace a JOIN import i ON i.id = a.import_id AND i.state IN ('waiting', 'running', 'blocked')"
	        " JOIN music_grab g ON g.id = $3::bigint AND g.manual AND g.grabbed_by IS NOT NULL"
	        "  AND g.album_id = a.album_id AND g.download_id = a.download_id"
	        " WHERE a.album_id = $1::bigint AND a.download_id = $2::bigint", 3, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0)
		return TRUE;
	album->replace = replace_new();
	album->replace->agreed = TRUE;
	album->replace->digest = g_strdup(axis_db_result_get_text(row, 0, 1));
	album->replace->kept_s = row_int(row, 0, 2);
	album->replace->begun = row_bool(row, 0, 3);
	target->album_replace = TRUE;
	target->album_replace_kept_s = album->replace->kept_s;
	params[0] = axis_db_result_get_text(row, 0, 0);
	if (!axis_db_conn_exec(conn, "SELECT f.position, f.music_file_id, f.track_id, f.recording_id, f.release_id,"
	        " f.artist_dir, f.album_dir, f.disc_dir, f.name, f.label, EXISTS (SELECT 1 FROM music_file m"
	        "  WHERE m.id = f.music_file_id AND m.import_id = a.import_id) OR " TAKEN_SQL ", "
	        EXISTING_COLUMNS " FROM music_replace_file f JOIN music_replace a ON a.id = f.replace_id"
	        " LEFT JOIN (library_file lf JOIN library_root r ON r.id = lf.root_id)"
	        "  ON lf.id = f.file_id AND lf.inode = f.inode WHERE f.replace_id = $1::bigint ORDER BY f.position", 1,
	        params, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		AgreedSong *song = g_new0(AgreedSong, 1);

		song->position = (gint)row_int(rows, i, 0);
		song->music_file = row_int(rows, i, 1);
		song->track = row_int(rows, i, 2);
		song->recording = row_int(rows, i, 3);
		song->release = row_int(rows, i, 4);
		song->artist_dir = stored_path_bytes(axis_db_result_get_text(rows, i, 5));
		song->album_dir = stored_bytes(axis_db_result_get_text(rows, i, 6));
		song->disc_dir = stored_bytes(axis_db_result_get_text(rows, i, 7));
		song->name = stored_bytes(axis_db_result_get_text(rows, i, 8));
		song->label = g_strdup(axis_db_result_get_text(rows, i, 9));
		song->done = row_bool(rows, i, 10);
		song->file = existing_at(rows, i, 11);
		g_ptr_array_add(album->replace->songs, song);
	}
	return load_old_songs(conn, album, error);
}

/* The row of what a person confirmed is done with: every song is replaced, or
 * the import ends with none.  With @kept, the files that went are kept as long
 * as the page said (an import that a person dismisses part-way). */
static gboolean
agreed_done(
	AxisDbConn              *conn,
	const AxisImportTarget  *target,
	gboolean                 kept,
	GError                 **error
){
	const Album *album = target->owner_data;
	g_autofree gchar *id = int_text(target->owner_id);
	g_autofree gchar *download = NULL;
	const gchar *params[2];

	if (album == NULL || album->download_id <= 0)
		return TRUE;
	download = int_text(album->download_id);
	params[0] = id;
	params[1] = download;
	if (!axis_music_fix_originals_replaced(conn, album->album_id, album->download_id, error))
		return FALSE;
	if (kept && !axis_db_conn_exec(conn, "UPDATE import_recycle c SET remove_after = now() + a.retention_s * interval"
	        " '1 second' FROM music_replace a WHERE a.album_id = $1::bigint AND a.download_id = $2::bigint"
	        " AND c.import_id = a.import_id AND c.state = 'kept' AND c.remove_after IS NULL", 2, params, NULL, error))
		return FALSE;
	return axis_db_conn_exec(conn, "DELETE FROM music_replace WHERE album_id = $1::bigint AND download_id = $2::bigint", 2,
		params, NULL, error);
}

/* @cover: with the album's cover, for a run that writes it.  (It is read by a
 * connection of its own, and may be fetched: a page does without.) */
static gboolean
resolve_album(
	AxisMusic          *self,
	AxisDbConn         *conn,
	gint64              download_id,
	gint64              owner_id,
	gboolean            cover,
	AxisImportTarget  **target_out,
	gchar             **problem,
	GError            **error
){
	g_autoptr(AxisDbResult) grab = NULL;
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(AxisDbResult) had = NULL;
	g_autoptr(AxisImportTarget) target = NULL;
	g_autofree gchar *download = int_text(download_id);
	g_autofree gchar *album_text = NULL;
	const gchar *params[3];
	Album *album;
	gint64 album_id = owner_id;
	gboolean soulseek = FALSE;
	guint i;

	*target_out = NULL;
	*problem = NULL;
	target = axis_import_target_new();
	if (download_id > 0) {
		params[0] = download;
		if (!axis_db_conn_exec(conn, "SELECT g.id, g.album_id, g.release_name, g.set_aside IS NOT NULL, g.bound,"
		        " g.grabbed_by, g.protocol = 'soulseek', (SELECT x.format FROM music_soulseek_fetch x WHERE x.grab_id = g.id)"
		        " FROM music_grab g WHERE g.download_id = $1::bigint"
		        " ORDER BY g.closed_at IS NULL DESC, g.id DESC LIMIT 1", 1, params, &grab, error))
			return FALSE;
		if (axis_db_result_get_n_rows(grab) > 0 && (owner_id <= 0 || owner_id == row_int(grab, 0, 1))) {
			album_id = row_int(grab, 0, 1);
			target->grab_id = row_int(grab, 0, 0);
			target->grab_release = g_strdup(axis_db_result_get_text(grab, 0, 2));
			target->grab_set_aside = row_bool(grab, 0, 3);
			target->grab_bound = target->grab_set_aside && row_bool(grab, 0, 4);
			target->grab_by = g_strdup(axis_db_result_get_text(grab, 0, 5));
			soulseek = row_bool(grab, 0, 6);
		}
	}
	if (album_id <= 0) {
		*problem = g_strdup("This download was not grabbed for an album Axis manages.");
		return TRUE;
	}
	album_text = int_text(album_id);
	params[0] = album_text;
	if (!axis_db_conn_exec(conn, "SELECT a.title_id, t.title, coalesce(t.year, 0), coalesce(a.root_id, 0), p.name,"
	        " array_to_string(p.formats, E'\\x1f'), a.folder, coalesce(a.chosen_release_id, 0),"
	        " coalesce(cr.title_id = a.title_id, false),"
	        " coalesce(CASE WHEN mr.title_id = a.title_id THEN mr.id END, 0),"
	        " coalesce(CASE WHEN rr.title_id = g.title_id THEN rr.id END, 0), t.provider_id,"
	        " coalesce(t.poster_provider, t.provider), t.poster_ref,"
	        " (SELECT string_agg(coalesce(c.credited, ar.name) || coalesce(c.join_phrase, ''), '' ORDER BY c.position)"
	        "  FROM meta_music_credit c JOIN meta_music_artist ar ON ar.id = c.artist_id WHERE c.title_id = t.id),"
	        " coalesce((SELECT c.artist_id FROM meta_music_credit c WHERE c.title_id = t.id ORDER BY c.position"
	        "  LIMIT 1), 0)"
	        " FROM music_album a JOIN meta_title t ON t.id = a.title_id JOIN music_profile p ON p.id = a.profile_id"
	        " LEFT JOIN meta_music_group g ON g.title_id = t.id"
	        " LEFT JOIN meta_music_release cr ON cr.id = a.chosen_release_id"
	        " LEFT JOIN meta_music_release mr ON mr.id = a.matched_release_id"
	        " LEFT JOIN meta_music_release rr ON rr.id = g.reference_release_id"
	        " WHERE a.id = $1::bigint", 1, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0) {
		*problem = g_strdup("The album this download was for is not managed any more.");
		return TRUE;
	}
	album = g_new0(Album, 1);
	target->owner_data = album;
	target->owner_free = (GDestroyNotify)album_free;
	album->album_id = album_id;
	album->title_id = row_int(row, 0, 0);
	album->title = g_strdup(axis_db_result_get_text(row, 0, 1));
	album->year = (gint)row_int(row, 0, 2);
	album->root_id = row_int(row, 0, 3);
	album->profile = g_strdup(axis_db_result_get_text(row, 0, 4));
	read_formats(album, axis_db_result_get_text(row, 0, 5));
	album->chosen = row_bool(row, 0, 8) ? row_int(row, 0, 7) : 0;
	album->counted = axis_meta_music_counted_release(album->chosen, row_int(row, 0, 9), row_int(row, 0, 10));
	album->group_mbid = g_strdup(axis_db_result_get_text(row, 0, 11));
	album->artist = g_strdup(axis_db_result_get_text(row, 0, 14));
	album->artist_id = row_int(row, 0, 15);
	album->various = axis_music_is_various(album->artist);
	album->naming = axis_music_naming_get(self);
	album->tags = axis_music_tags_at_import(self);
	album->source = AXIS_MUSIC_SOURCE_NONE;
	if (soulseek && axis_db_result_get_text(grab, 0, 7) != NULL)
		album->grabbed_as = axis_music_format_from_key(axis_db_result_get_text(grab, 0, 7));
	if (target->grab_release != NULL) {
		/* (Of a person's folder, its own name alone: what is above it, and whose
		 * it is, says nothing of the release.) */
		g_autoptr(AxisReleaseMusic) name = axis_release_music_parse(soulseek ?
			axis_music_soulseek_own_name(target->grab_release) : target->grab_release);

		if (name != NULL)
			album->source = name->source;
	}
	album->releases = g_ptr_array_new_with_free_func((GDestroyNotify)release_free);
	album->artist_dir_fits = TRUE;
	album->had = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, NULL);
	album->counted_songs = g_array_new(FALSE, FALSE, sizeof(gint64));

	target->owner_id = album_id;
	target->title_id = album->title_id;
	target->title = g_strdup(album->title);
	target->year = album->year;
	target->root_id = album->root_id;
	target->profile_ok = FALSE;
	target->label = axis_music_label_of(conn, album->title_id, error);
	if (target->label == NULL)
		return FALSE;
	album->recorded = g_strdup(axis_db_result_get_text(row, 0, 6));
	album->download_id = download_id;
	if (!load_releases(conn, album, error) || !load_folders(conn, album, album->recorded, error) ||
	    !load_person_dirs(conn, album, target, error))
		return FALSE;
	/* (Stage 4.)  A person's answer to filing among their songs, for this
	 * download, and the folders a confirmed "Get the missing songs" named. */
	{
		g_autoptr(AxisDbResult) agreed = NULL;
		g_autoptr(AxisDbResult) folders = NULL;
		gboolean folder_tags = FALSE;

		params[0] = album_text;
		params[1] = download;
		if (download_id > 0) {
			if (!axis_db_conn_exec(conn, "SELECT how, question FROM music_beside WHERE album_id = $1::bigint"
			        " AND download_id = $2::bigint", 2, params, &agreed, error))
				return FALSE;
			if (axis_db_result_get_n_rows(agreed) > 0) {
				album->agreed_how = g_strdup(axis_db_result_get_text(agreed, 0, 0));
				album->agreed_question = g_strdup(axis_db_result_get_text(agreed, 0, 1));
			}
		} else if (!axis_music_drop_agreed(conn, album_id, &album->agreed_how, &album->agreed_question,
		        &album->near_question, &album->drop_folder, &folder_tags, error)) {
			/* (What was put into an import folder: its answer is on its row.) */
			return FALSE;
		}
		/* What a person put into an import folder is filed as it is, byte
		 * for byte: putting it there is their leave to move it, not to tag
		 * it, unless that folder's own switch, "Tag what this folder brings
		 * in" (off by default, task 6.7), is on: then its songs are written
		 * as a download's are.  The folder's switch decides, whatever "Write
		 * tags at import" says (design.md section 8, "Which files Axis
		 * writes"). */
		if (album->drop_folder != NULL)
			album->tags = folder_tags;
		if (!axis_db_conn_exec(conn, "SELECT f FROM music_album a, unnest(a.missing_folders) WITH ORDINALITY AS x (f, n)"
		        " WHERE a.id = $1::bigint ORDER BY x.n", 1, params, &folders, error))
			return FALSE;
		if (axis_db_result_get_n_rows(folders) > 0) {
			album->missing_folders = g_new0(gchar *, axis_db_result_get_n_rows(folders) + 1);
			for (i = 0; i < axis_db_result_get_n_rows(folders); i++)
				album->missing_folders[i] = g_strdup(axis_db_result_get_text(folders, i, 0));
		}
	}

	/* Its songs: by recording, of its present files; those this download
	 * gave (a run taken up again) are wanted still. */
	params[0] = album_text;
	params[1] = download;
	if (!axis_db_conn_exec(conn, "SELECT DISTINCT f.recording_id FROM music_file f JOIN library_file lf"
	        " ON lf.id = f.file_id WHERE f.album_id = $1::bigint AND lf.state = 'present' AND f.recording_id IS NOT NULL"
	        " AND NOT EXISTS (SELECT 1 FROM import i WHERE i.id = f.import_id AND i.download_id = $2::bigint)", 2, params,
	        &had, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(had); i++) {
		gint64 *key = g_new(gint64, 1);

		*key = row_int(had, i, 0);
		g_hash_table_add(album->had, key);
	}
	if (album->counted > 0) {
		g_autoptr(AxisDbResult) songs = NULL;
		g_autofree gchar *counted = int_text(album->counted);

		params[0] = counted;
		if (!axis_db_conn_exec(conn, "SELECT DISTINCT recording_id FROM meta_music_track WHERE release_id = $1::bigint",
		        1, params, &songs, error))
			return FALSE;
		for (i = 0; i < axis_db_result_get_n_rows(songs); i++) {
			gint64 recording = row_int(songs, i, 0);

			g_array_append_val(album->counted_songs, recording);
		}
	}
	if (cover)
		target->album_cover = read_cover(self, axis_db_result_get_text(row, 0, 12), axis_db_result_get_text(row, 0, 13));
	/* The album's own songs, by inode: the run reads the album's folder on
	 * disk and holds the import for any other audio file in it. */
	{
		g_autoptr(AxisDbResult) own = NULL;

		params[0] = album_text;
		if (!axis_db_conn_exec(conn, "SELECT lf.inode FROM music_file m JOIN library_file lf ON lf.id = m.file_id"
		        " WHERE m.album_id = $1::bigint AND lf.inode IS NOT NULL", 1, params, &own, error))
			return FALSE;
		target->album_own_inodes = g_array_new(FALSE, FALSE, sizeof(guint64));
		for (i = 0; i < axis_db_result_get_n_rows(own); i++) {
			guint64 inode = (guint64)row_int(own, i, 0);

			g_array_append_val(target->album_own_inodes, inode);
		}
	}
	if (!load_agreed(conn, album, target, error))
		return FALSE;
	*target_out = g_steal_pointer(&target);
	return TRUE;
}

static gboolean
resolve(
	gpointer            data,
	AxisDbConn         *conn,
	gint64              download_id,
	gint64              owner_id,
	AxisImportTarget  **target,
	gchar             **problem,
	GError            **error
){
	return resolve_album(data, conn, download_id, owner_id, TRUE, target, problem, error);
}

/* ── The decision (design.md section 6) ─────────────────────────── */

/* The family of a codec as the probe names it, for "mixed formats" and the
 * profile's formats. */
typedef enum
{
	FAMILY_NONE,
	FAMILY_FLAC,
	FAMILY_ALAC,
	FAMILY_WAVPACK,
	FAMILY_APE,
	FAMILY_PCM,
	FAMILY_MP3,
	FAMILY_AAC,
	FAMILY_OPUS,
	FAMILY_VORBIS,
	FAMILY_OTHER
} Family;

static const gchar *const family_names[] = {
	"no audio", "FLAC", "ALAC", "WavPack", "Monkey's Audio", "WAV", "MP3", "AAC", "Opus", "Vorbis", "another codec"
};

static Family
family_of_codec(const gchar *codec)
{
	if (codec == NULL)
		return FAMILY_NONE;
	if (strcmp(codec, "flac") == 0)
		return FAMILY_FLAC;
	if (strcmp(codec, "alac") == 0)
		return FAMILY_ALAC;
	if (strcmp(codec, "wavpack") == 0)
		return FAMILY_WAVPACK;
	if (strcmp(codec, "ape") == 0)
		return FAMILY_APE;
	if (g_str_has_prefix(codec, "pcm_"))
		return FAMILY_PCM;
	if (strcmp(codec, "mp3") == 0 || strcmp(codec, "mp3float") == 0)
		return FAMILY_MP3;
	if (strcmp(codec, "aac") == 0)
		return FAMILY_AAC;
	if (strcmp(codec, "opus") == 0)
		return FAMILY_OPUS;
	if (strcmp(codec, "vorbis") == 0)
		return FAMILY_VORBIS;
	return FAMILY_OTHER;
}

static gboolean
family_lossless(Family family)
{
	return family >= FAMILY_FLAC && family <= FAMILY_PCM;
}

static Family
family_of_format(AxisMusicFormat format)
{
	switch (format) {
	case AXIS_MUSIC_FORMAT_FLAC:
	case AXIS_MUSIC_FORMAT_FLAC_24:
		return FAMILY_FLAC;
	case AXIS_MUSIC_FORMAT_ALAC:
	case AXIS_MUSIC_FORMAT_ALAC_24:
		return FAMILY_ALAC;
	case AXIS_MUSIC_FORMAT_WAVPACK:
		return FAMILY_WAVPACK;
	case AXIS_MUSIC_FORMAT_APE:
		return FAMILY_APE;
	case AXIS_MUSIC_FORMAT_WAV:
		return FAMILY_PCM;
	case AXIS_MUSIC_FORMAT_MP3_320:
	case AXIS_MUSIC_FORMAT_MP3_V0:
	case AXIS_MUSIC_FORMAT_MP3_V2:
	case AXIS_MUSIC_FORMAT_MP3_256:
	case AXIS_MUSIC_FORMAT_MP3_192:
	case AXIS_MUSIC_FORMAT_MP3:
		return FAMILY_MP3;
	case AXIS_MUSIC_FORMAT_AAC:
		return FAMILY_AAC;
	case AXIS_MUSIC_FORMAT_OPUS:
		return FAMILY_OPUS;
	case AXIS_MUSIC_FORMAT_VORBIS:
		return FAMILY_VORBIS;
	default:
		return FAMILY_OTHER;
	}
}

/* The format a probed file is filed as, a profile's word ("FLAC", "FLAC
 * 24-bit", "MP3 320", "MP3 V0"; "MP3" or "other" when its bitrate does not
 * settle it). */
static AxisMusicFormat
format_of_file(const AxisMediaInfo *media)
{
	Family family = family_of_codec(media->audio_codec);

	switch (family) {
	case FAMILY_FLAC:
		return media->audio_bit_depth > 16 ? AXIS_MUSIC_FORMAT_FLAC_24 : AXIS_MUSIC_FORMAT_FLAC;
	case FAMILY_ALAC:
		return media->audio_bit_depth > 16 ? AXIS_MUSIC_FORMAT_ALAC_24 : AXIS_MUSIC_FORMAT_ALAC;
	case FAMILY_WAVPACK:
		return AXIS_MUSIC_FORMAT_WAVPACK;
	case FAMILY_APE:
		return AXIS_MUSIC_FORMAT_APE;
	case FAMILY_PCM:
		return AXIS_MUSIC_FORMAT_WAV;
	case FAMILY_MP3:
		return axis_music_mp3_class(media->audio_bitrate_total);
	case FAMILY_AAC:
		return AXIS_MUSIC_FORMAT_AAC;
	case FAMILY_OPUS:
		return AXIS_MUSIC_FORMAT_OPUS;
	case FAMILY_VORBIS:
		return AXIS_MUSIC_FORMAT_VORBIS;
	default:
		return AXIS_MUSIC_FORMAT_OTHER;
	}
}

/* Whether the codec the probe read is one a file of @ext may hold: an
 * extension that claims what the stream is not (".flac" over MP3) says so,
 * in *@lossless_claim when the name claims lossless over a lossy stream. */
static gboolean
codec_fits(
	const gchar *ext,
	Family       family,
	gboolean    *lossless_claim
){
	*lossless_claim = FALSE;
	if (ext == NULL || strcmp(ext, "mka") == 0)
		return TRUE;
	if (strcmp(ext, "flac") == 0) {
		*lossless_claim = family != FAMILY_FLAC && !family_lossless(family);
		return family == FAMILY_FLAC;
	}
	if (strcmp(ext, "mp3") == 0)
		return family == FAMILY_MP3;
	if (strcmp(ext, "m4a") == 0 || strcmp(ext, "alac") == 0) {
		if (strcmp(ext, "alac") == 0)
			*lossless_claim = !family_lossless(family);
		return family == FAMILY_AAC || family == FAMILY_ALAC;
	}
	if (strcmp(ext, "aac") == 0)
		return family == FAMILY_AAC;
	if (strcmp(ext, "ogg") == 0 || strcmp(ext, "oga") == 0)
		return family == FAMILY_VORBIS || family == FAMILY_OPUS || family == FAMILY_FLAC;
	if (strcmp(ext, "opus") == 0)
		return family == FAMILY_OPUS;
	if (strcmp(ext, "wav") == 0 || strcmp(ext, "aif") == 0 || strcmp(ext, "aiff") == 0) {
		*lossless_claim = !family_lossless(family);
		return family == FAMILY_PCM;
	}
	if (strcmp(ext, "wv") == 0) {
		*lossless_claim = family != FAMILY_WAVPACK;
		return family == FAMILY_WAVPACK;
	}
	if (strcmp(ext, "ape") == 0) {
		*lossless_claim = family != FAMILY_APE;
		return family == FAMILY_APE;
	}
	return family == FAMILY_OTHER;
}

/* The extension of @name without its dot, lower-cased, or %NULL. */
static gchar *
extension_of(const gchar *name)
{
	g_autofree gchar *ext = axis_import_extension(name, strlen(name));

	return ext != NULL ? g_strdup(ext + 1) : NULL;
}

/* What most files say of one value, %NULL when none says it. */
static const gchar *
most_said(GPtrArray *values)
{
	g_autoptr(GHashTable) counts = g_hash_table_new(g_str_hash, g_str_equal);
	const gchar *best = NULL;
	guint best_n = 0;
	guint i;

	for (i = 0; i < values->len; i++) {
		const gchar *v = g_ptr_array_index(values, i);
		guint n;

		if (v == NULL)
			continue;
		n = GPOINTER_TO_UINT(g_hash_table_lookup(counts, v)) + 1;
		g_hash_table_insert(counts, (gpointer)v, GUINT_TO_POINTER(n));
		if (n > best_n) {
			best_n = n;
			best = v;
		}
	}
	return best;
}

static gboolean
overridden(
	gchar       **overrides,
	const gchar  *code
){
	return overrides != NULL && g_strv_contains((const gchar *const *)overrides, code);
}

static gboolean
song_had(
	const Album *album,
	gint64       recording
){
	/* (A download that replaces the album's files is decided as though the
	 * album had none.) */
	return album->replace == NULL && g_hash_table_contains(album->had, &recording);
}

/* The words of a release for a sentence: "the release of 2019 on CD (12
 * tracks)". */
static gchar *
release_words(const Release *release)
{
	g_autofree gchar *year = release->year > 0 ? g_strdup_printf(" of %d", release->year) : g_strdup("");
	g_autofree gchar *on = release->format != NULL ? g_strdup_printf(" on %s", release->format) : g_strdup("");

	return g_strdup_printf("the release%s%s (%u %s)", year, on, release->tracks->len, release->tracks->len == 1 ?
		"track" : "tracks");
}

/* At most @chars characters of @text (valid UTF-8, as the probe gives a
 * tag), cut at a character. */
static gchar *
cut_text(
	const gchar *text,
	glong        chars
){
	return g_utf8_strlen(text, -1) > chars ? g_utf8_substring(text, 0, chars) : g_strdup(text);
}

/* (Stage 4.)  When the title of @file is what differs from its track's in
 * @pair, its title tag and the track's title, so that a file's name that
 * looks like the track's title is not taken for what was compared: ",
 * which is titled "Lantern fall", and track 8 is "Lanternfall"", or ",
 * which has no title tag, and ..."; else "". */
static gchar *
title_apart_words(
	const AxisImportAlbumFile *file,
	const AxisMusicPair       *pair,
	const Release             *release
){
	const gchar *tag = file->media != NULL ? file->media->music.title : NULL;
	g_autofree gchar *tagged = NULL;
	g_autofree gchar *theirs = NULL;
	g_autofree gchar *where = NULL;
	const Track *t;

	if (pair->track < 0 || pair->title_fits || (guint)pair->track >= release->tracks->len)
		return g_strdup("");
	t = &g_array_index(release->tracks, Track, pair->track);
	where = release->media > 1 ? g_strdup_printf("disc %d, track %d", t->medium, t->position) :
		g_strdup_printf("track %d", t->position);
	theirs = t->title != NULL ? cut_text(t->title, 200) : NULL;
	if (tag == NULL || tag[0] == '\0')
		return g_strdup_printf(", which has no title tag, and %s is \"%s\"", where, theirs != NULL ? theirs : "");
	tagged = cut_text(tag, 200);
	return g_strdup_printf(", which is titled \"%s\", and %s is \"%s\"", tagged, where, theirs != NULL ? theirs : "");
}

static void
refuse(
	AxisImportAlbumVerdict *verdict,
	const gchar            *format,
	...
) G_GNUC_PRINTF(2, 3);

static void
refuse(
	AxisImportAlbumVerdict *verdict,
	const gchar            *format,
	...
){
	va_list args;

	va_start(args, format);
	g_free(verdict->text);
	verdict->text = g_strdup_vprintf(format, args);
	va_end(args);
	verdict->outcome = AXIS_IMPORT_ALBUM_REFUSE;
	verdict->code = "refused";
}

static void
hold(
	AxisImportAlbumVerdict *verdict,
	const gchar            *code,
	gchar                  *text
){
	g_free(verdict->text);
	verdict->text = text;
	verdict->outcome = AXIS_IMPORT_ALBUM_HOLD;
	verdict->code = code;
}

/* One audio file's facts for the assignment, with the strings they point
 * to kept in @keep. */
static void
file_facts(
	const AxisImportAlbumFile *file,
	AxisMusicFileFacts        *facts,
	GPtrArray                 *keep
){
	const AxisMediaMusicTags *tags = file->media != NULL ? &file->media->music : NULL;
	gint number = 0;
	gint disc = 0;
	gchar *title = NULL;

	memset(facts, 0, sizeof(*facts));
	facts->length_ms = file->media != NULL && file->media->duration_ms > 0 ? file->media->duration_ms : -1;
	axis_music_name_facts(file->name, tags != NULL ? tags->artist : NULL, &number, &disc, &title);
	if (title != NULL)
		g_ptr_array_add(keep, title);
	facts->number = tags != NULL && tags->track > 0 ? tags->track : number;
	facts->disc = tags != NULL && tags->disc > 0 ? tags->disc : disc > 0 ? disc : axis_music_disc_of_dir(file->dir);
	facts->title = tags != NULL && tags->title != NULL ? tags->title : title;
	facts->artist = tags != NULL ? tags->artist : NULL;
	facts->recording_id = tags != NULL ? tags->recording_id : NULL;
}

/* The mean of the files' audio rates, weighted by their lengths, 0 when none is
 * known. */
static gint
mean_kbps(
	const AxisImportAlbumFile *files,
	GArray                    *audio
){
	gdouble bits = 0;
	gdouble ms = 0;
	guint i;

	for (i = 0; i < audio->len; i++) {
		const AxisMediaInfo *media = files[g_array_index(audio, guint, i)].media;

		if (media->audio_bitrate_total > 0 && media->duration_ms > 0) {
			bits += (gdouble)media->audio_bitrate_total * (gdouble)media->duration_ms;
			ms += (gdouble)media->duration_ms;
		}
	}
	return ms > 0 ? (gint)(bits / ms / 1000.0 + 0.5) : 0;
}

/* What the files of @family are, by what the probe read of them: an MP3 album by
 * its mean, as profile_takes(), and FLAC and ALAC by the depth of the longer
 * part of it.  NONE when that is not known, or is no format that one could be
 * taken for in the place of another. */
static AxisMusicFormat
files_format(
	const AxisImportAlbumFile *files,
	GArray                    *audio,
	Family                     family,
	gint                       kbps
){
	gint64 deep = 0;
	gint64 plain = 0;
	guint i;

	if (family == FAMILY_MP3)
		return kbps > 0 ? axis_music_mp3_class((gint64)kbps * 1000) : AXIS_MUSIC_FORMAT_NONE;
	if (family == FAMILY_AAC)
		return AXIS_MUSIC_FORMAT_AAC;
	if (family != FAMILY_FLAC && family != FAMILY_ALAC)
		return AXIS_MUSIC_FORMAT_NONE;
	for (i = 0; i < audio->len; i++) {
		const AxisMediaInfo *media = files[g_array_index(audio, guint, i)].media;

		if (media->audio_bit_depth <= 0)
			return AXIS_MUSIC_FORMAT_NONE;
		*(media->audio_bit_depth > 16 ? &deep : &plain) += MAX(media->duration_ms, 1);
	}
	if (family == FAMILY_FLAC)
		return deep > plain ? AXIS_MUSIC_FORMAT_FLAC_24 : AXIS_MUSIC_FORMAT_FLAC;
	return deep > plain ? AXIS_MUSIC_FORMAT_ALAC_24 : AXIS_MUSIC_FORMAT_ALAC;
}

/* Whether a folder of Soulseek's is less than its sizes and its peer's claims
 * gave, and the profile ranks what its files are below what it was taken for, or
 * does not take it at all.  It is then not filed for this grab, whether a wait
 * runs or not: an album that is filed is never replaced, and only a search knows
 * what else is on offer.  *@is: what its files are, by which its folder is ranked
 * from then on; the search takes it again when the profile chooses it as that. */
static gboolean
below_grab(
	const Album                *album,
	const AxisImportAlbumFile  *files,
	GArray                     *audio,
	Family                      family,
	AxisMusicFormat            *is,
	gint                       *kbps
){
	AxisMusicRules rules;
	gint taken;
	gint place;

	if (album->grabbed_as == AXIS_MUSIC_FORMAT_NONE)
		return FALSE;
	*kbps = mean_kbps(files, audio);
	*is = files_format(files, audio, family, *kbps);
	if (*is == AXIS_MUSIC_FORMAT_NONE || !axis_music_format_less(*is, album->grabbed_as))
		return FALSE;
	/* (The places that the search gives them.) */
	memset(&rules, 0, sizeof(rules));
	rules.n_formats = album->n_formats;
	memcpy(rules.formats, album->formats, sizeof(rules.formats));
	taken = axis_music_rules_place(&rules, album->grabbed_as);
	place = axis_music_rules_place(&rules, *is);
	return place < 0 || (taken >= 0 && place > taken);
}

/*
 * Whether the album's format profile takes its files of @family, as exactly
 * as it takes a release at the search: a lossless format by its depth (FLAC
 * at 16 bits is "FLAC", at more "FLAC 24-bit"; a depth the probe does not
 * give is either), and a lossy one by the album's bitrate (each file's
 * weighted by its length) against the least of design.md section 4 of each
 * of the profile's formats of that codec (MP3 V2 from 140 kbit/s, MP3 320
 * from 280: axis_music_format_rates()); a bitrate the probe does not give
 * is taken, as a name that states none is at the search.  *@words: the
 * files in words, for the refusal.
 */
static gboolean
profile_takes(
	const Album                *album,
	const AxisImportAlbumFile  *files,
	GArray                     *audio,
	Family                      family,
	gchar                     **words
){
	gint depth = 0;
	gint kbps = 0;
	gint lowest = 0;
	gboolean any = FALSE;
	guint i;

	*words = NULL;
	for (i = 0; i < audio->len; i++)
		depth = MAX(depth, files[g_array_index(audio, guint, i)].media->audio_bit_depth);
	kbps = mean_kbps(files, audio);
	for (i = 0; i < album->n_formats; i++) {
		AxisMusicFormat format = album->formats[i];

		if (family_of_format(format) != family)
			continue;
		any = TRUE;
		if (family == FAMILY_FLAC || family == FAMILY_ALAC) {
			gboolean deep = format == AXIS_MUSIC_FORMAT_FLAC_24 || format == AXIS_MUSIC_FORMAT_ALAC_24;

			if (depth <= 0 || (depth > 16) == deep)
				return TRUE;
			continue;
		}
		if (family_lossless(family) || kbps <= 0)
			return TRUE;
		lowest = axis_music_formats_floor(album->formats, album->n_formats, format);
		if (kbps >= lowest)
			return TRUE;
	}
	if (!any)
		*words = g_strdup(family_names[family]);
	else if (lowest > 0)
		*words = g_strdup_printf("%s at %d kbit/s, less than the %d kbit/s it takes of %s", family_names[family], kbps,
			lowest, family_names[family]);
	else if ((family == FAMILY_FLAC || family == FAMILY_ALAC) && depth > 16)
		*words = g_strdup_printf("%s at %d bits", family_names[family], depth);
	else if (family == FAMILY_FLAC || family == FAMILY_ALAC)
		*words = g_strdup_printf("%s at 16 bits", family_names[family]);
	else
		*words = g_strdup(family_names[family]);
	return FALSE;
}

/*
 * (Stage 4.)  What the files of no album in @dir are against @release (the
 * release the download matched), each matched to a track as recognition
 * matches them:
 *
 *  - One of the album's songs: by its recording id, its title, or its
 *    length near enough; or, untagged, by the number its name gives ("03 -
 *    ...", "Track 03") with a length that fits or is not known, in a folder
 *    that holds songs of no other album.  Its track is skipped (@skip,
 *    indexes + 1, wherever the file is), and its title named.
 *  - Tagged as another song: not one of the album's (another album's when
 *    its album tag says so).
 *  - Else Axis cannot tell what it is (not read, unreadable, or untagged
 *    with no name that settles it): never taken for absent.  Its name is
 *    listed, and every track it could be is held back (@holdback): the one
 *    of its number, those within twice the grace of its length, and every
 *    track when neither is known.
 */
static void
person_dir_weigh(
	const Album    *album,
	const Release  *release,
	PersonDir      *dir,
	GHashTable     *skip,
	GHashTable     *holdback
){
	g_autofree AxisMusicFileFacts *facts = NULL;
	g_autofree AxisMusicTrackFacts *tracks = NULL;
	AxisMusicFolderFacts folder;
	AxisMusicReleaseFacts rf;
	AxisMusicAssignment fit;
	gboolean assigned = FALSE;
	gboolean mixed = dir->foreign > 0 || dir->another;
	gint64 grace = axis_music_grace_ms(AXIS_MUSIC_SOURCE_NONE);
	guint n;
	guint i;
	guint j;

	memset(&fit, 0, sizeof(fit));
	if (dir->files->len == 0 || release->tracks->len == 0 || release->tracks->len > AXIS_MUSIC_ASSIGN_MAX_TRACKS)
		return;
	n = MIN(dir->files->len, AXIS_MUSIC_ASSIGN_MAX_FILES);
	facts = g_new0(AxisMusicFileFacts, n);
	for (i = 0; i < n; i++) {
		const PersonFile *file = g_ptr_array_index(dir->files, i);

		facts[i].length_ms = file->length_ms > 0 ? file->length_ms : -1;
		facts[i].number = file->number;
		facts[i].disc = file->disc;
		facts[i].title = file->title;
		facts[i].artist = file->artist;
		facts[i].recording_id = file->recording_id;
	}
	tracks = g_new0(AxisMusicTrackFacts, release->tracks->len);
	for (i = 0; i < release->tracks->len; i++) {
		const Track *t = &g_array_index(release->tracks, Track, i);

		tracks[i].medium = t->medium;
		tracks[i].position = t->position;
		tracks[i].index = (gint)i + 1;
		tracks[i].length_ms = t->length_ms;
		tracks[i].title = t->title;
		tracks[i].recording_id = t->recording_mbid;
	}
	memset(&folder, 0, sizeof(folder));
	folder.present_only = TRUE;
	memset(&rf, 0, sizeof(rf));
	rf.release_id = release->mbid;
	rf.artist = album->artist;
	rf.various = album->various;
	rf.title = release->title;
	rf.group_title = album->title;
	rf.year = release->year > 0 ? release->year : -1;
	rf.first_year = album->year > 0 ? album->year : -1;
	rf.media = release->media;
	rf.tracks = tracks;
	rf.n_tracks = release->tracks->len;
	assigned = axis_music_assign(&folder, facts, n, &rf, grace, &fit);
	for (i = 0; i < dir->files->len; i++) {
		const PersonFile *file = g_ptr_array_index(dir->files, i);
		const AxisMusicPair *pair = assigned && i < n ? &fit.pairs[i] : NULL;
		const Track *t = pair != NULL && pair->track >= 0 ? &g_array_index(release->tracks, Track, pair->track) :
			NULL;
		gboolean known = file->length_ms > 0;
		gboolean same = FALSE;

		if (t != NULL) {
			same = (file->recording_id != NULL && t->recording_mbid != NULL &&
				g_ascii_strcasecmp(file->recording_id, t->recording_mbid) == 0) || pair->title_fits ||
				(pair->length_fits && known && t->length_ms > 0 && pair->distance < AXIS_MUSIC_TRACK_DISTANCE_MAX);
			/* (Untagged, by its number: only in a folder of this album's
			 * songs alone.) */
			if (!same && !file->tagged && file->title == NULL && file->number > 0 && !mixed &&
			    t->position == file->number && (file->disc <= 0 || file->disc == t->medium) &&
			    (!known || t->length_ms <= 0 || pair->length_fits))
				same = TRUE;
		}
		if (same) {
			dir->same++;
			if (!g_hash_table_contains(skip, GUINT_TO_POINTER((guint)pair->track + 1))) {
				g_hash_table_add(skip, GUINT_TO_POINTER((guint)pair->track + 1));
				g_ptr_array_add(dir->skipped, t->title != NULL ? t->title : "a song");
			}
			continue;
		}
		if (file->tagged) {
			if (file->album != NULL && album->title != NULL && !axis_music_titles_same(file->album, album->title))
				dir->other++;
			continue;
		}
		/* Cannot be told: every track it could be is held back. */
		g_ptr_array_add(dir->untold, file->name);
		for (j = 0; j < release->tracks->len; j++) {
			const Track *c = &g_array_index(release->tracks, Track, j);
			gboolean could = !known && file->number <= 0;

			if (file->number > 0 && c->position == file->number && (file->disc <= 0 || file->disc == c->medium))
				could = TRUE;
			if (known && (c->length_ms <= 0 || ABS(c->length_ms - file->length_ms) <= 2 * grace))
				could = TRUE;
			if (could)
				g_hash_table_add(holdback, GUINT_TO_POINTER(j + 1));
		}
	}
	if (assigned)
		axis_music_assignment_clear(&fit);
}

/* "Copperfen Nights, Lantern Weather and 3 more", at most @most named. */
static gchar *
names_capped(
	GPtrArray *names,
	guint      most
){
	GString *out = g_string_new(NULL);
	guint shown = names->len > most ? most : names->len;
	guint i;

	for (i = 0; i < shown; i++) {
		if (i > 0)
			g_string_append(out, i + 1 == names->len ? " and " : ", ");
		g_string_append(out, g_ptr_array_index(names, i));
	}
	if (names->len > shown)
		g_string_append_printf(out, " and %u more", names->len - shown);
	return g_string_free(out, FALSE);
}

/*
 * (Stage 4.)  Where an album's songs may go when the person has songs of it
 * (Album.person_dirs, weighed against the release matched), and whether the
 * import asks first:
 *
 *  - @t0: the folder Axis files the album into (its own, else the names
 *    Axis gives) when that is a folder of the person's.
 *  - @beside: the folder "File these songs beside them" files into, only
 *    when it is the album's beyond doubt: its recorded folder, else the
 *    folder Axis files it into, else the one folder named for it, else the
 *    one that holds most of its songs (two at least, more than half of
 *    them and of its own files); never a folder at the top of the Music
 *    folder, nor one that holds songs of other albums or is named for
 *    another album of the artist.
 *  - @own: "File the album in its own folder" is offered: the folder Axis
 *    files it into is no folder of the person's.
 *  - @ask: the import asks before it files anything: the folder Axis files
 *    the album into is the person's, the person has songs of it that no
 *    album has, there are files Axis cannot tell, or the album has no
 *    folder of its own while the person has songs of it.
 *  - @code: the question (music_folder_songs: beside only;
 *    music_folder_either: both; music_folder_own: its own folder only;
 *    music_folder_doubt: neither, which no answer lifts).
 */
typedef struct
{
	PersonDir   *t0;
	PersonDir   *beside;
	gboolean     own;
	gboolean     ask;
	gboolean     same;
	gboolean     untold;
	const gchar *code;
} Plan;

static guint
dir_songs(const PersonDir *dir)
{
	return dir->linked + dir->same;
}

static gboolean
dir_fits(const PersonDir *dir)
{
	g_autofree gchar *bytes = NULL;

	if (dir->foreign > 0 || dir->other > 0 || dir->another)
		return FALSE;
	bytes = stored_path_bytes(dir->path);
	return bytes != NULL && strrchr(bytes, '/') != NULL && strrchr(bytes, '/') != bytes && strrchr(bytes, '/')[1] != '\0';
}

static void
plan_of(
	const Album *album,
	Plan        *plan
){
	guint total = 0;
	guint named = 0;
	PersonDir *one = NULL;
	gboolean songs = FALSE;
	guint i;

	memset(plan, 0, sizeof(*plan));
	for (i = 0; i < album->person_dirs->len; i++) {
		PersonDir *dir = g_ptr_array_index(album->person_dirs, i);

		if (dir->naming && plan->t0 == NULL)
			plan->t0 = dir;
		total += dir_songs(dir);
		songs = songs || dir_songs(dir) > 0;
		plan->same = plan->same || dir->same > 0;
		plan->untold = plan->untold || dir->untold->len > 0;
		if (dir->named && dir_fits(dir)) {
			named++;
			one = dir;
		}
	}
	plan->ask = plan->t0 != NULL || plan->same || plan->untold || (album->recorded == NULL && songs);
	if (!plan->ask)
		return;
	for (i = 0; i < album->person_dirs->len && plan->beside == NULL; i++) {
		PersonDir *dir = g_ptr_array_index(album->person_dirs, i);

		if (dir->recorded && dir_fits(dir))
			plan->beside = dir;
	}
	if (plan->beside == NULL && plan->t0 != NULL && dir_fits(plan->t0))
		plan->beside = plan->t0;
	if (plan->beside == NULL && named == 1)
		plan->beside = one;
	for (i = 0; i < album->person_dirs->len && plan->beside == NULL && named == 0; i++) {
		PersonDir *dir = g_ptr_array_index(album->person_dirs, i);
		guint its = dir->linked + dir->filed + dir->foreign + dir->files->len;

		if (dir_fits(dir) && dir_songs(dir) >= 2 && dir_songs(dir) * 2 > total && dir_songs(dir) * 2 > its)
			plan->beside = dir;
	}
	plan->own = plan->t0 == NULL;
	/* (A question names every folder: one of more than this many is not
	 * asked.) */
	if (album->person_dirs->len > AXIS_MUSIC_PERSON_DIRS_ASKED) {
		plan->beside = NULL;
		plan->own = FALSE;
	}
	plan->code = plan->beside != NULL && plan->own ? "music_folder_either" : plan->beside != NULL ?
		"music_folder_songs" : plan->own ? "music_folder_own" : "music_folder_doubt";
}

static gboolean
plan_offers(
	const Plan  *plan,
	const gchar *how
){
	if (g_strcmp0(how, "beside") == 0)
		return plan->beside != NULL;
	if (g_strcmp0(how, "own") == 0)
		return plan->own;
	return FALSE;
}

/* Whether a confirmed "Get the missing songs" stands for the person's yes:
 * it named the album's recorded folder first and every folder of the
 * person's that holds its songs, the songs go beside the person's in that
 * folder, and every song of theirs is one recognition linked (none that no
 * album has, no file Axis cannot tell). */
static gboolean
plan_consented(
	const Album *album,
	const Plan  *plan
){
	guint i;

	if (album->missing_folders == NULL || album->missing_folders[0] == NULL || plan->beside == NULL ||
	    !plan->beside->recorded || plan->t0 != plan->beside || plan->same || plan->untold ||
	    strcmp(album->missing_folders[0], plan->beside->path) != 0)
		return FALSE;
	for (i = 0; i < album->person_dirs->len; i++) {
		const PersonDir *dir = g_ptr_array_index(album->person_dirs, i);

		if (!g_strv_contains((const gchar *const *)album->missing_folders, dir->path))
			return FALSE;
	}
	return TRUE;
}

/* What one folder of the person's holds, for the question. */
static gchar *
dir_words(const PersonDir *dir)
{
	g_autoptr(GPtrArray) parts = g_ptr_array_new_with_free_func(g_free);
	g_autofree gchar *list = NULL;
	guint songs = dir_songs(dir);

	if (songs > 0)
		g_ptr_array_add(parts, g_strdup_printf("%u of its songs", songs));
	if (dir->untold->len > 0)
		g_ptr_array_add(parts, g_strdup_printf("%u %s Axis cannot tell", dir->untold->len, dir->untold->len == 1 ?
			"file" : "files"));
	if (dir->foreign + dir->other > 0)
		g_ptr_array_add(parts, g_strdup("songs of other albums"));
	if (parts->len == 0)
		g_ptr_array_add(parts, g_strdup("files of no album"));
	list = names_capped(parts, 5);
	return g_strdup_printf("%s (%s)", dir->shown, list);
}

/*
 * (Stage 4.)  The question an import asks before it files among a person's
 * own songs (Plan): every folder of theirs, what each holds, the songs of
 * the download it skips as the person has them, those it holds back as
 * files it cannot tell could be them, those it files, and what each answer
 * does, where.  Built the same way each time the import is decided, so that
 * a person's answer holds while the question is the same, and kept below
 * the length a block's text is cut at.  @new_folder: the album's own folder
 * (bytes).
 */
static gchar *
folder_question(
	const Album *album,
	const Plan  *plan,
	const gchar *new_folder,
	GPtrArray   *filing,
	GPtrArray   *skipped,
	GPtrArray   *held_back
){
	static const guint caps[] = { 30, 10, 3 };
	g_autofree gchar *own_shown = g_utf8_make_valid(new_folder, -1);
	guint c;

	for (c = 0; c < G_N_ELEMENTS(caps); c++) {
		g_autoptr(GString) out = g_string_new(NULL);
		g_autoptr(GPtrArray) dirs = g_ptr_array_new_with_free_func(g_free);
		g_autoptr(GPtrArray) untold = g_ptr_array_new();
		g_autofree gchar *dir_list = NULL;
		guint cap = caps[c];
		guint i;
		guint j;

		for (i = 0; i < album->person_dirs->len; i++) {
			const PersonDir *dir = g_ptr_array_index(album->person_dirs, i);

			g_ptr_array_add(dirs, dir_words(dir));
			for (j = 0; j < dir->untold->len; j++)
				g_ptr_array_add(untold, g_ptr_array_index(dir->untold, j));
		}
		dir_list = names_capped(dirs, AXIS_MUSIC_PERSON_DIRS_ASKED);
		g_string_append_printf(out, "Your library already has songs of this album that Axis did not file, in %u %s: "
			"%s. Axis has not touched them.", album->person_dirs->len, album->person_dirs->len == 1 ? "folder" :
			"folders", dir_list);
		if (untold->len > 0) {
			g_autofree gchar *names = names_capped(untold, MIN(cap, 6));

			g_string_append_printf(out, " Axis cannot tell which %s, as it has not read %s or %s nothing of "
				"%s song: %s.", untold->len == 1 ? "song one file is" : "songs these files are", untold->len == 1 ? "it" :
				"them",
				untold->len == 1 ? "it says" : "they say", untold->len == 1 ? "its" : "their", names);
		}
		/* What of the download is skipped, held back and filed. */
		{
			g_autoptr(GPtrArray) said = g_ptr_array_new_with_free_func(g_free);
			g_autofree gchar *list = NULL;

			if (skipped->len > 0) {
				g_autofree gchar *names = names_capped(skipped, cap);

				g_ptr_array_add(said, g_strdup_printf("skips the %u %s you have already (%s)", skipped->len,
					skipped->len == 1 ? "song" : "songs", names));
			}
			if (held_back->len > 0) {
				g_autofree gchar *names = names_capped(held_back, cap);

				g_ptr_array_add(said, g_strdup_printf("files none of the %u %s that a file it cannot tell could be "
					"(%s)", held_back->len, held_back->len == 1 ? "song" : "songs", names));
			}
			if (filing->len > 0) {
				g_autofree gchar *names = names_capped(filing, cap);

				g_ptr_array_add(said, g_strdup_printf("files the %u %s the album lacks (%s)", filing->len,
					filing->len == 1 ? "song" : "songs", names));
			}
			list = names_capped(said, 3);
			g_string_append_printf(out, " Of %s%s, Axis %s%s.", album->drop_folder != NULL ?
				"these files from the import folder " : "this download", album->drop_folder != NULL ?
				album->drop_folder : "", list, filing->len == 0 ? ": it files nothing" : "");
		}
		/* What each answer does. */
		if (filing->len > 0 && plan->beside != NULL && strcmp(plan->code, "music_folder_doubt") != 0) {
			g_autofree gchar *shown = g_utf8_make_valid(plan->beside->shown, -1);

			g_string_append_printf(out, " File these songs beside them puts %s into your folder %s, at the names the "
				"naming setting gives them.", filing->len == 1 ? "that song" : "those songs", shown);
		}
		if (filing->len > 0 && plan->own)
			g_string_append_printf(out, " File the album in its own folder puts %s into the album's own folder, %s, "
				"which Axis makes when it is not there, and leaves your folders as they are.", filing->len == 1 ?
				"that song" : "those songs", own_shown);
		if (filing->len > 0 && strcmp(plan->code, "music_folder_doubt") == 0) {
			if (album->person_dirs->len > AXIS_MUSIC_PERSON_DIRS_ASKED)
				g_string_append_printf(out, " Songs of it are in more than %d folders of yours, so Axis files nothing "
					"among them.", AXIS_MUSIC_PERSON_DIRS_ASKED);
			else
				g_string_append_printf(out, " The album's folder, %s, is one of yours and holds songs of other albums "
					"too, so Axis files nothing into it.", plan->t0 != NULL ? plan->t0->shown : own_shown);
			g_string_append(out, " Move them, or say which album each folder is on Music on disk, then select Retry "
				"the import.");
		}
		if (plan->same)
			g_string_append(out, " To make your songs the album's, say which album their folder is on Music on disk.");
		if (plan->untold && (filing->len == 0 || held_back->len > 0))
			g_string_append(out, " Once the Music folder's next scan has read the files Axis cannot tell, select "
				"Retry the import.");
		if (out->len < 1900 || c + 1 == G_N_ELEMENTS(caps))
			return g_utf8_make_valid(out->str, -1);
	}
	return g_strdup("");
}

/* What link() records of a file of @media that is @track of @release. */
static Filed *
filed_of(
	const AxisMediaInfo *media,
	gint64               track,
	gint64               recording,
	gint64               release
){
	Filed *filed = g_new0(Filed, 1);

	filed->track = track;
	filed->recording = recording;
	filed->release = release;
	filed->format = g_strdup(axis_music_format_name(format_of_file(media)));
	filed->codec = g_strdup(media->audio_codec);
	filed->lossless = media->audio_lossless;
	filed->bit_depth = media->audio_bit_depth;
	filed->sample_rate = media->audio_sample_rate;
	filed->bitrate = media->audio_bitrate_total;
	filed->length_ms = media->duration_ms;
	return filed;
}

static void
decide_files(
	const AxisImportTarget     *target,
	const AxisImportAlbumFile  *files,
	guint                       n_files,
	gchar                     **overrides,
	AxisImportAlbumVerdict     *verdict
){
	Album *album = target->owner_data;
	g_autoptr(GArray) audio = g_array_new(FALSE, FALSE, sizeof(guint));
	g_autoptr(GPtrArray) keep = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GPtrArray) artists = g_ptr_array_new();
	g_autoptr(GPtrArray) albums = g_ptr_array_new();
	g_autoptr(GPtrArray) release_ids = g_ptr_array_new();
	g_autoptr(GPtrArray) group_ids = g_ptr_array_new();
	g_autoptr(GHashTable) dirs = g_hash_table_new(g_str_hash, g_str_equal);
	g_autofree AxisMusicFileFacts *facts = NULL;
	g_autofree AxisMusicTrackFacts *track_facts = NULL;
	AxisMusicFolderFacts folder;
	AxisMusicAssignment best;
	const Release *best_release = NULL;
	const gchar *archive = NULL;
	gboolean cue = FALSE;
	Family family = FAMILY_NONE;
	gint64 grace = axis_music_grace_ms(album->source);
	gint media = -1;
	gint year = -1;
	guint candidates = 0;
	guint i;
	guint j;

	memset(&best, 0, sizeof(best));
	for (i = 0; i < n_files; i++) {
		const AxisImportAlbumFile *file = &files[i];

		if (file->kind == AXIS_IMPORT_FILE_AUDIO)
			g_array_append_val(audio, i);
		else if (file->kind == AXIS_IMPORT_FILE_ARCHIVE && archive == NULL)
			archive = file->name;
		else if (g_str_has_suffix(file->name, ".cue") || g_str_has_suffix(file->name, ".CUE"))
			cue = TRUE;
	}
	if (audio->len == 0) {
		if (archive != NULL)
			refuse(verdict, "Its audio is inside an archive (%s), which Axis does not unpack.", archive);
		else
			refuse(verdict, "The download holds no audio file.");
		return;
	}
	if (audio->len > AXIS_MUSIC_ASSIGN_MAX_FILES) {
		hold(verdict, "music_too_many", g_strdup_printf("The download holds %u audio files: too many for Axis to match "
			"by itself.", audio->len));
		verdict->outcome = AXIS_IMPORT_ALBUM_BLOCK;
		return;
	}

	/* Every file decodes, is what its name says, and all are of one
	 * format. */
	for (i = 0; i < audio->len; i++) {
		const AxisImportAlbumFile *file = &files[g_array_index(audio, guint, i)];
		g_autofree gchar *ext = extension_of(file->name);
		gboolean claim = FALSE;
		Family its;

		if (!file->probed || !file->probe_ok || file->media == NULL || file->media->audio_streams == 0) {
			refuse(verdict, "%s does not decode: %s", file->name, file->probe_text != NULL ? file->probe_text :
				"the probe could not read it.");
			return;
		}
		its = family_of_codec(file->media->audio_codec);
		if (!codec_fits(ext, its, &claim)) {
			if (claim)
				refuse(verdict, "%s is named as lossless, and holds %s, which is lossy.", file->name,
					family_names[its]);
			else
				refuse(verdict, "%s is named .%s, and holds %s.", file->name, ext != NULL ? ext : "", family_names[its]);
			return;
		}
		if (family == FAMILY_NONE) {
			family = its;
		} else if (its != family) {
			refuse(verdict, "Its files are of mixed formats (%s and %s): Axis files an album in one format.",
				family_names[family], family_names[its]);
			return;
		}
		g_hash_table_add(dirs, (gpointer)file->dir);
	}
	if (cue && audio->len == 1) {
		refuse(verdict, "It is one long file with a cue sheet: Axis does not split an image into tracks.");
		return;
	}
	/* The format profile, unless a person set it aside at the grab (Grab it
	 * anyway, Grab this one): what was set aside then stays so. */
	if (album->n_formats > 0 && !target->grab_set_aside) {
		g_autofree gchar *words = NULL;
		AxisMusicFormat is = AXIS_MUSIC_FORMAT_NONE;
		gint kbps = 0;

		if (!profile_takes(album, files, audio, family, &words)) {
			refuse(verdict, "Its files are %s, which the format profile %s does not take.", words,
				album->profile != NULL ? album->profile : "of the album");
			return;
		}
		if (below_grab(album, files, audio, family, &is, &kbps)) {
			g_autofree gchar *what = family == FAMILY_MP3 ? g_strdup_printf("MP3 at %d kbit/s on average", kbps) :
				is == AXIS_MUSIC_FORMAT_FLAC || is == AXIS_MUSIC_FORMAT_ALAC ? g_strdup_printf("%s at 16 bits",
				family_names[family]) : g_strdup(family_names[family]);

			refuse(verdict, "Its files are %s; it was offered as %s, which it was taken for. Axis ranks that folder by what "
				"its files are from now on, and fetches it again only when it is the best that the format profile %s takes.",
				what, axis_music_format_label(album->grabbed_as), album->profile != NULL ? album->profile : "of the album");
			verdict->no_block = TRUE;
			album->found_as = is;
			album->found_kbps = family == FAMILY_MP3 || family == FAMILY_AAC ? kbps : 0;
			return;
		}
	}

	/* What the files say of their album. */
	facts = g_new0(AxisMusicFileFacts, audio->len);
	for (i = 0; i < audio->len; i++) {
		const AxisImportAlbumFile *file = &files[g_array_index(audio, guint, i)];
		const AxisMediaMusicTags *tags = &file->media->music;

		file_facts(file, &facts[i], keep);
		g_ptr_array_add(artists, tags->album_artist != NULL ? tags->album_artist : tags->artist);
		g_ptr_array_add(albums, tags->album);
		g_ptr_array_add(release_ids, tags->release_id);
		g_ptr_array_add(group_ids, tags->release_group_id);
		if (tags->disc_total > media)
			media = tags->disc_total;
		if (year < 0 && tags->date != NULL && g_ascii_isdigit(tags->date[0]))
			year = (gint)g_ascii_strtoll(tags->date, NULL, 10);
	}
	memset(&folder, 0, sizeof(folder));
	folder.artist = most_said(artists);
	folder.album = most_said(albums);
	folder.release_id = most_said(release_ids);
	folder.year = year > 0 ? year : -1;
	folder.media = media > 0 ? media : g_hash_table_size(dirs) > 1 ? (gint)g_hash_table_size(dirs) : -1;
	folder.various = folder.artist != NULL && axis_music_is_various(folder.artist);

	/* Another artist's: refused whatever the tracks are. */
	if (folder.artist != NULL && !album->various && album->artist != NULL && !folder.various &&
	    axis_music_artist_distance(folder.artist, album->artist) >= 0.5) {
		refuse(verdict, "Its files are of another artist: their tags say %s, and the album is %s's.", folder.artist,
			album->artist);
		return;
	}
	if (album->releases->len == 0) {
		hold(verdict, "music_no_release", g_strdup(album->only_others ? "MusicBrainz lists no official release of this "
			"album with sound alone, so Axis does not know which release these files are. Choose the release on the "
			"album's page, then retry the import." : "The album's releases are not known yet, so its files cannot be "
			"matched: look again once its page lists them."));
		verdict->outcome = AXIS_IMPORT_ALBUM_BLOCK;
		return;
	}

	/* The candidates: the chosen release alone, else every one, narrowed to
	 * those near the files' count when there are more than 50. */
	for (i = 0; i < album->releases->len; i++) {
		const Release *release = g_ptr_array_index(album->releases, i);
		AxisMusicReleaseFacts rf;
		AxisMusicAssignment assignment;
		gint64 near = (gint64)release->tracks->len - (gint64)audio->len;

		if (album->chosen > 0 && release->id != album->chosen)
			continue;
		/* (Its files are the counted release's songs, and so are those that
		 * take their place.) */
		if (album->replace != NULL && release->id != album->counted)
			continue;
		if (album->chosen == 0 && album->replace == NULL && album->releases->len > AXIS_MUSIC_ASSIGN_MAX_CANDIDATES &&
		    (ABS(near) > 2 || (folder.media > 0 && release->media != folder.media)))
			continue;
		if (candidates >= AXIS_MUSIC_ASSIGN_MAX_CANDIDATES || release->tracks->len == 0)
			continue;
		if (release->tracks->len > AXIS_MUSIC_ASSIGN_MAX_TRACKS) {
			if (album->chosen > 0) {
				hold(verdict, "music_too_many", g_strdup_printf("The chosen release has %u tracks: too many for Axis "
					"to match by itself.", release->tracks->len));
				verdict->outcome = AXIS_IMPORT_ALBUM_BLOCK;
				axis_music_assignment_clear(&best);
				return;
			}
			continue;
		}
		candidates++;
		g_free(track_facts);
		track_facts = g_new0(AxisMusicTrackFacts, release->tracks->len);
		for (j = 0; j < release->tracks->len; j++) {
			const Track *t = &g_array_index(release->tracks, Track, j);

			track_facts[j].medium = t->medium;
			track_facts[j].position = t->position;
			track_facts[j].index = (gint)j + 1;
			track_facts[j].length_ms = t->length_ms;
			track_facts[j].title = t->title;
			track_facts[j].recording_id = t->recording_mbid;
		}
		memset(&rf, 0, sizeof(rf));
		rf.release_id = release->mbid;
		rf.artist = album->artist;
		rf.various = album->various;
		rf.title = release->title;
		rf.group_title = album->title;
		rf.year = release->year > 0 ? release->year : -1;
		rf.first_year = album->year > 0 ? album->year : -1;
		rf.media = release->media;
		rf.tracks = track_facts;
		rf.n_tracks = release->tracks->len;
		if (!axis_music_assign(&folder, facts, audio->len, &rf, grace, &assignment))
			continue;
		if (best_release == NULL || assignment.distance < best.distance) {
			axis_music_assignment_clear(&best);
			best = assignment;
			best_release = release;
		} else {
			axis_music_assignment_clear(&assignment);
		}
	}
	if (best_release == NULL) {
		/* (A person's grab is never refused for what its files are matched
		 * to: they are asked.) */
		if (target->grab_set_aside) {
			hold(verdict, "music_no_match", g_strdup("No release of the album has tracks its files can be matched "
				"to. You grabbed this release yourself, so Axis does not refuse it by itself: refuse it, or retry the "
				"import once the album's releases list it."));
			verdict->outcome = AXIS_IMPORT_ALBUM_BLOCK;
			return;
		}
		refuse(verdict, "No release of the album has tracks its files can be matched to.");
		return;
	}

	/* Refused: files of no track, or far off; another album by its tags.  A
	 * person's grab (the profile set aside) is held instead, for them to
	 * say: what they chose is never deleted by a match Axis doubts. */
	{
		const gchar *group = most_said(group_ids);
		gboolean lengths_fit = TRUE;
		gboolean person = target->grab_set_aside;

		for (i = 0; i < audio->len; i++) {
			if (best.pairs[i].track >= 0 && !best.pairs[i].length_fits)
				lengths_fit = FALSE;
		}
		if (best.unmatched > 0 && !(person && overridden(overrides, "music_far"))) {
			g_autofree gchar *words = release_words(best_release);

			if (person)
				hold(verdict, "music_far", g_strdup_printf("%u of its %u audio files are no track of any release of the "
					"album (the nearest is %s). You grabbed this release yourself: File these songs files those that "
					"are tracks of it and leaves the others in the download; or refuse this download.", best.unmatched,
					audio->len, words));
			else
				refuse(verdict, "%u of its %u audio files are no track of any release of the album (the nearest is "
					"%s).", best.unmatched, audio->len, words);
			axis_music_assignment_clear(&best);
			return;
		}
		if (best.distance >= AXIS_MUSIC_TRACK_DISTANCE_MAX && !(person && overridden(overrides, "music_far"))) {
			g_autofree gchar *words = release_words(best_release);

			if (person)
				hold(verdict, "music_far", g_strdup_printf("Its files are far off the album: its nearest release is %s, "
					"at a distance of %.2f. You grabbed this release yourself: File these songs if they are the "
					"album's, or refuse this download.", words, best.distance));
			else
				refuse(verdict, "Its files are far off the album: its nearest release is %s, at a distance of %.2f.",
					words, best.distance);
			axis_music_assignment_clear(&best);
			return;
		}
		if (group != NULL && album->group_mbid != NULL && g_ascii_strcasecmp(group, album->group_mbid) != 0 &&
		    !overridden(overrides, "music_tags_say_other")) {
			if (!lengths_fit && !person) {
				refuse(verdict, "Its tags name another album of MusicBrainz's, and its tracks do not fit this one's.");
				axis_music_assignment_clear(&best);
				return;
			}
			hold(verdict, "music_tags_say_other", lengths_fit ? g_strdup_printf("Its tracks fit %s, but its tags name "
				"another album of MusicBrainz's. File these songs if they are this album's.", album->title) :
				g_strdup_printf("Its tags name another album of MusicBrainz's, and its tracks do not fit %s's. You "
				"grabbed this release yourself: File these songs if they are this album's, or refuse this download.",
				album->title));
			axis_music_assignment_clear(&best);
			return;
		}
	}

	/* Held: part of what the album lacks, or a track that fits only in
	 * part. */
	{
		g_autoptr(GHashTable) brought = g_hash_table_new(g_int64_hash, g_int64_equal);
		guint lacks = 0;
		guint lacking = 0;
		guint bad = 0;

		for (i = 0; i < audio->len; i++) {
			const AxisMusicPair *pair = &best.pairs[i];

			if (pair->track < 0)
				continue;
			g_hash_table_add(brought, &g_array_index(best_release->tracks, Track, pair->track).recording);
			if (!pair->title_fits || !pair->length_fits)
				bad++;
		}
		for (i = 0; i < album->counted_songs->len; i++) {
			gint64 *song = &g_array_index(album->counted_songs, gint64, i);

			if (song_had(album, *song))
				continue;
			lacks++;
			if (!g_hash_table_contains(brought, song))
				lacking++;
		}
		/* (One that brings none of them is of no use: refused, and the
		 * next looked for; a person's grab is left as it is, with nothing
		 * filed, not refused.) */
		if (lacks > 0 && lacking == lacks) {
			/* (What was put into an import folder is held as a person's
			 * grab is, so that its import ends filing nothing and is not
			 * refused, album_left() of axis-import-run.c: looking at it
			 * again changes nothing, and the drop waits as one whose album
			 * has every song does, axis-music-import-folder.c.) */
			if (target->grab_set_aside || album->drop_folder != NULL) {
				hold(verdict, "nothing_wanted", g_strdup_printf("It brings none of the %u songs %s lacks.", lacks,
					album->title));
				verdict->outcome = AXIS_IMPORT_ALBUM_BLOCK;
			} else {
				refuse(verdict, "It brings none of the %u songs %s lacks.", lacks, album->title);
			}
			axis_music_assignment_clear(&best);
			return;
		}
		if (lacking > 0 && !overridden(overrides, "music_part")) {
			hold(verdict, "music_part", g_strdup_printf("The download brings %u of the %u songs %s lacks. File these "
				"songs, and Axis keeps looking for the other %u; or refuse this download.", lacks - lacking, lacks,
				album->title, lacking));
			axis_music_assignment_clear(&best);
			return;
		}
		if ((bad > 0 || best.distance >= AXIS_MUSIC_ALBUM_DISTANCE_MAX || best.worst >= AXIS_MUSIC_TRACK_DISTANCE_MAX) &&
		    !overridden(overrides, "music_far")) {
			const AxisImportAlbumFile *worst = best.worst_file >= 0 ?
				&files[g_array_index(audio, guint, best.worst_file)] : NULL;
			/* (A title close to its track's, which recognition takes by rule
			 * 4, is held here as before: a download is filed only when each
			 * title fits exactly.) */
			g_autofree gchar *titled = worst != NULL ? title_apart_words(worst, &best.pairs[best.worst_file],
				best_release) : g_strdup("");
			g_autofree gchar *text = g_strdup_printf("%u of its tracks fit %s only in part (by length and not by "
				"title, or the other way)%s%s%s. File these songs if they are its, or %s%s%s.", MAX(bad, 1),
				album->title, worst != NULL ? "; the farthest is " : "", worst != NULL ? worst->name : "", titled,
				album->drop_folder != NULL ? "leave these files from the import folder " : "refuse this download",
				album->drop_folder != NULL ? album->drop_folder : "", album->drop_folder != NULL ? " where they are" :
				"");
			gboolean agreed = overridden(overrides, "music_near");

			/* (What was put into an import folder can change while it waits:
			 * a person's yes holds for the question they read, and the files
			 * as they are now are asked about again.) */
			if (agreed && album->drop_folder != NULL) {
				g_autofree gchar *token = axis_import_held_token("music_near", text);

				agreed = g_strcmp0(album->near_question, token) == 0;
			}
			if (!agreed) {
				hold(verdict, "music_near", album->drop_folder != NULL && album->near_question != NULL ?
					g_strconcat(AXIS_MUSIC_NEAR_ASKED_AGAIN, text, NULL) : g_steal_pointer(&text));
				axis_music_assignment_clear(&best);
				return;
			}
		}
	}

	/* Taken: every file of a song the album lacks, at its names; among a
	 * person's own songs (stage 4) only as the person said, and never a song
	 * they have anywhere. */
	{
		g_autofree gchar *artist_dir = album->artist_dir != NULL ? g_strdup(album->artist_dir) :
			axis_music_name_artist(album->artist, album->various);
		g_autofree gchar *album_dir = album->album_dir != NULL ? g_strdup(album->album_dir) :
			axis_music_name_album(album->naming, artist_dir, album->year, album->title);
		g_autofree gchar *words = release_words(best_release);
		g_autoptr(GHashTable) taking = g_hash_table_new(g_int64_hash, g_int64_equal);
		g_autoptr(GHashTable) skip = g_hash_table_new(g_direct_hash, g_direct_equal);
		g_autoptr(GHashTable) holdback = g_hash_table_new(g_direct_hash, g_direct_equal);
		g_autoptr(GPtrArray) filing = g_ptr_array_new();
		g_autoptr(GPtrArray) skipped = g_ptr_array_new();
		g_autoptr(GPtrArray) held_back = g_ptr_array_new();
		g_autofree gchar *how = NULL;
		Plan plan;
		guint person_skips = 0;
		gint64 widest = 0;
		gboolean lengths = TRUE;

		for (i = 0; album->replace == NULL && i < album->person_dirs->len; i++)
			person_dir_weigh(album, best_release, g_ptr_array_index(album->person_dirs, i), skip, holdback);
		plan_of(album, &plan);
		/* (Replacing the album's own files asks nothing about a person's.) */
		plan.ask = plan.ask && album->replace == NULL;

		for (i = 0; i < audio->len; i++) {
			const AxisImportAlbumFile *file = &files[g_array_index(audio, guint, i)];
			const AxisMusicPair *pair = &best.pairs[i];
			const Track *t;
			g_autofree gchar *ext = NULL;
			g_autofree gchar *path = NULL;
			g_autofree gchar *disc = NULL;
			AxisImportAlbumTrack *take;
			gchar *slash;

			if (pair->track < 0)
				continue;
			t = &g_array_index(best_release->tracks, Track, pair->track);
			if (file->media->duration_ms > 0 && t->length_ms > 0)
				widest = MAX(widest, ABS(file->media->duration_ms - t->length_ms));
			else
				lengths = FALSE;
			if (g_hash_table_contains(taking, &t->recording)) {
				verdict->left++;
				continue;
			}
			/* (A song the album has; named when the person has songs of it,
			 * as the songs the question says are skipped.) */
			if (song_had(album, t->recording)) {
				if (album->person_dirs->len > 0)
					g_ptr_array_add(skipped, t->title);
				g_hash_table_add(taking, (gpointer)&t->recording);
				verdict->left++;
				continue;
			}
			/* (A song the person has, wherever it is; one that a file Axis
			 * cannot tell could be.) */
			if (g_hash_table_contains(skip, GUINT_TO_POINTER((guint)pair->track + 1))) {
				g_ptr_array_add(skipped, t->title);
				person_skips++;
				g_hash_table_add(taking, (gpointer)&t->recording);
				verdict->left++;
				continue;
			}
			if (g_hash_table_contains(holdback, GUINT_TO_POINTER((guint)pair->track + 1))) {
				g_ptr_array_add(held_back, t->title);
				g_hash_table_add(taking, (gpointer)&t->recording);
				verdict->left++;
				continue;
			}
			g_hash_table_add(taking, (gpointer)&t->recording);
			g_ptr_array_add(filing, t->title);
			ext = extension_of(file->name);
			path = axis_music_name_track((guint)MAX(best_release->media, 1), t->medium, t->position, t->medium_tracks,
				t->title, ext);
			take = g_new0(AxisImportAlbumTrack, 1);
			take->position = file->position;
			take->unit = axis_import_unit_new();
			disc = best_release->media > 1 ? g_strdup_printf("%d-", t->medium) : g_strdup("");
			take->unit->label = g_strdup_printf("%s%02d %s", disc, t->position, t->title);
			take->unit->album_artist = g_strdup(artist_dir);
			take->unit->album_folder = g_strdup(album_dir);
			slash = strchr(path, '/');
			if (slash != NULL) {
				take->unit->album_disc = g_strndup(path, (gsize)(slash - path));
				take->unit->album_file = g_strdup(slash + 1);
			} else {
				take->unit->album_file = g_strdup(path);
			}
			take->unit->owner_data = filed_of(file->media, t->id, t->recording, best_release->id);
			take->unit->owner_free = (GDestroyNotify)filed_free;
			take->unit->album_tags = album->tags;
			take->quality_text = g_strdup(axis_music_format_name(format_of_file(file->media)));
			g_ptr_array_add(verdict->tracks, take);
		}
		for (i = 0; i < audio->len; i++) {
			if (best.pairs[i].track < 0)
				verdict->left++;
		}
		if (verdict->tracks->len == 0 && person_skips == 0 && held_back->len == 0) {
			verdict->outcome = AXIS_IMPORT_ALBUM_BLOCK;
			verdict->code = "nothing_wanted";
			g_free(verdict->text);
			verdict->text = g_strdup_printf("%s has every song of this download already: Axis replaces no file.",
				album->title);
			axis_music_assignment_clear(&best);
			return;
		}
		/* Among a person's own songs: nothing is filed without the person's
		 * yes to the question as it is now (the hold's answer for this
		 * download, or "Get the missing songs" confirmed on a page that named
		 * the folders), and what the question says is what is done. */
		if (plan.ask) {
			g_autofree gchar *new_folder = g_strdup_printf("%s/%s", artist_dir, album_dir);
			g_autofree gchar *text = folder_question(album, &plan, new_folder, filing, skipped, held_back);
			g_autofree gchar *token = NULL;

			if (verdict->tracks->len == 0) {
				/* (Nothing to file: held all the same, so that the album is
				 * not looked for again and again while the person's songs
				 * are not its songs yet.) */
				g_ptr_array_set_size(verdict->tracks, 0);
				verdict->left = 0;
				hold(verdict, "music_folder_has", g_steal_pointer(&text));
				axis_music_assignment_clear(&best);
				return;
			}
			token = axis_import_held_token(plan.code, text);
			if (album->agreed_how != NULL && g_strcmp0(album->agreed_question, token) == 0 &&
			    plan_offers(&plan, album->agreed_how))
				how = g_strdup(album->agreed_how);
			else if (plan_consented(album, &plan))
				how = g_strdup("missing");
			if (how == NULL) {
				g_ptr_array_set_size(verdict->tracks, 0);
				verdict->left = 0;
				hold(verdict, plan.code, album->agreed_how != NULL ? g_strconcat(AXIS_MUSIC_ASKED_AGAIN, text, NULL) :
					g_steal_pointer(&text));
				axis_music_assignment_clear(&best);
				return;
			}
			/* Beside the person's songs: into their folder as it is, which the
			 * run opens and never makes. */
			if (strcmp(how, "own") != 0) {
				g_autofree gchar *path = stored_path_bytes(plan.beside->path);
				const gchar *slash = strrchr(path, '/');

				g_free(artist_dir);
				g_free(album_dir);
				artist_dir = g_strndup(path, (gsize)(slash - path));
				album_dir = g_strdup(slash + 1);
				album->artist_dir_fits = album->artist != NULL &&
					axis_music_artists_same(last_name(artist_dir), album->artist);
				for (i = 0; i < verdict->tracks->len; i++) {
					AxisImportAlbumTrack *take = g_ptr_array_index(verdict->tracks, i);

					g_free(take->unit->album_artist);
					g_free(take->unit->album_folder);
					take->unit->album_artist = g_strdup(artist_dir);
					take->unit->album_folder = g_strdup(album_dir);
					take->unit->album_beside = TRUE;
				}
			}
		}
		{
			g_autofree gchar *within = !lengths ? g_strdup("not every track's length is known") : widest < 1000 ?
				g_strdup("every track within a second") : g_strdup_printf("every track within %" G_GINT64_FORMAT
				" seconds", (widest + 999) / 1000);
			g_autoptr(GString) record = g_string_new(NULL);

			g_string_append_printf(record, "Matched to %s: %s; distance %.2f.", words, within, best.distance);
			if (how != NULL && strcmp(how, "own") == 0) {
				g_string_append(record, " Filed in the album's own folder, as a person said.");
			} else if (how != NULL) {
				g_autofree gchar *shown = g_utf8_make_valid(plan.beside->shown, -1);

				g_string_append_printf(record, " Filed beside your songs in %s, as %s.", shown, strcmp(how, "missing") ==
					0 ? "Get the missing songs asked" : "a person said");
			}
			if (skipped->len > 0) {
				g_autofree gchar *skips = names_capped(skipped, 30);

				g_string_append_printf(record, " Skipped, as your folders have them: %s.", skips);
			}
			if (held_back->len > 0) {
				g_autofree gchar *held = names_capped(held_back, 30);

				g_string_append_printf(record, " Not filed, as files of yours that Axis cannot tell may be them: %s.",
					held);
			}
			verdict->record = g_string_free(g_steal_pointer(&record), FALSE);
		}
		verdict->outcome = AXIS_IMPORT_ALBUM_TAKE;
		/* (For finished(): the release, and the folders.) */
		album->matched = best_release->id;
		g_free(album->filed_artist);
		album->filed_artist = g_steal_pointer(&artist_dir);
		g_free(album->filed_album);
		album->filed_album = g_steal_pointer(&album_dir);
	}
	axis_music_assignment_clear(&best);
}

/* Nothing is replaced: @text (transfer full) says why. */
static void
not_replaced(
	AxisImportAlbumVerdict *verdict,
	gchar                  *text
){
	g_free(verdict->text);
	verdict->text = text;
	verdict->outcome = AXIS_IMPORT_ALBUM_BLOCK;
	verdict->code = "nothing_wanted";
	g_ptr_array_set_size(verdict->tracks, 0);
	verdict->left = 0;
}

static AxisImportExisting *
existing_copy(const AxisImportExisting *file)
{
	AxisImportExisting *copy = g_new0(AxisImportExisting, 1);

	copy->library_file_id = file->library_file_id;
	copy->root_id = file->root_id;
	copy->volume_id = file->volume_id;
	copy->root_path = g_strdup(file->root_path);
	copy->rel_path = g_strdup(file->rel_path);
	copy->inode = file->inode;
	copy->size = file->size;
	copy->quality = file->quality;
	return copy;
}

/* The folder that all of the album's files are in (bytes), when the album has
 * none recorded and it is one below an artist's: @disc names a folder of a
 * disc in it.  Their songs go there, not into a second folder. */
static void
folder_of_old(
	Album                  *album,
	AxisImportAlbumVerdict *verdict
){
	const GPtrArray *olds = album->replace->old;
	g_autofree gchar *shared = NULL;
	const gchar *slash;
	guint i;

	if (album->recorded != NULL)
		return;
	for (i = 0; i < olds->len; i++) {
		const OldSong *old = g_ptr_array_index(olds, i);
		g_autofree gchar *path = stored_path_bytes(old->file->rel_path);
		gchar *last = path != NULL ? strrchr(path, '/') : NULL;

		if (last == NULL || old->file->root_id != album->root_id)
			return;
		*last = '\0';
		if (shared != NULL && strcmp(shared, path) != 0)
			return;
		if (shared == NULL)
			shared = g_steal_pointer(&path);
	}
	slash = shared != NULL ? strrchr(shared, '/') : NULL;
	if (slash == NULL)
		return;
	for (i = 0; i < verdict->tracks->len; i++) {
		AxisImportUnit *unit = ((AxisImportAlbumTrack *)g_ptr_array_index(verdict->tracks, i))->unit;

		if (unit->album_disc != NULL)
			return;
	}
	for (i = 0; i < verdict->tracks->len; i++) {
		AxisImportUnit *unit = ((AxisImportAlbumTrack *)g_ptr_array_index(verdict->tracks, i))->unit;

		g_free(unit->album_artist);
		g_free(unit->album_folder);
		unit->album_artist = g_strndup(shared, (gsize)(slash - shared));
		unit->album_folder = g_strdup(slash + 1);
	}
	g_free(album->filed_artist);
	g_free(album->filed_album);
	album->filed_artist = g_strndup(shared, (gsize)(slash - shared));
	album->filed_album = g_strdup(slash + 1);
	album->artist_dir_fits = album->artist != NULL && axis_music_artists_same(last_name(album->filed_artist),
		album->artist);
}

/* The path (bytes, in the Music folder) that @unit's file gets. */
static gchar *
unit_path(const AxisImportUnit *unit)
{
	return unit->album_disc != NULL ? g_strjoin("/", unit->album_artist, unit->album_folder, unit->album_disc,
		unit->album_file, NULL) : g_strjoin("/", unit->album_artist, unit->album_folder, unit->album_file, NULL);
}

/* The files that the decision takes against those the album has: each song's
 * one file, which may go, and a name for the new one that no other song's file
 * has.  Else nothing is replaced, and it says why. */
static void
replace_pair(
	Album                      *album,
	const AxisImportAlbumFile  *files,
	guint                       n_files,
	AxisImportAlbumVerdict     *verdict
){
	Replace *replace = album->replace;
	g_autoptr(GChecksum) sum = g_checksum_new(G_CHECKSUM_SHA256);
	g_autoptr(GString) stated = g_string_new(NULL);
	const Release *release = NULL;
	guint i;
	guint k;

	for (i = 0; i < album->releases->len; i++) {
		const Release *one = g_ptr_array_index(album->releases, i);

		if (one->id == album->counted)
			release = one;
	}
	if (release == NULL || verdict->tracks->len != release->tracks->len || verdict->left > 0) {
		not_replaced(verdict, g_strdup_printf("The download does not have exactly one file for each of the %u songs of "
			"%s.", release != NULL ? release->tracks->len : 0, album->title));
		return;
	}
	folder_of_old(album, verdict);
	g_string_append_printf(stated, "album:%" G_GINT64_FORMAT ":%" G_GINT64_FORMAT ":%d:%" G_GINT64_FORMAT "\n",
		album->album_id, album->counted, album->tags, replace->kept_s);
	for (i = 0; i < verdict->tracks->len; i++) {
		AxisImportAlbumTrack *take = g_ptr_array_index(verdict->tracks, i);
		Filed *filed = take->unit->owner_data;
		const AxisImportAlbumFile *file = NULL;
		g_autofree gchar *path = NULL;
		g_autofree gchar *old_path = NULL;
		g_autofree gchar *shown = NULL;
		OldSong *old = NULL;

		/* Its own track's file first, then one of the same recording. */
		for (k = 0; k < replace->old->len && old == NULL; k++) {
			OldSong *one = g_ptr_array_index(replace->old, k);

			if (!one->used && one->track == filed->track)
				old = one;
		}
		for (k = 0; k < replace->old->len && old == NULL; k++) {
			OldSong *one = g_ptr_array_index(replace->old, k);

			if (!one->used && one->recording == filed->recording)
				old = one;
		}
		if (old == NULL || !old->present || old->file->inode <= 0) {
			not_replaced(verdict, g_strdup_printf("The library has no file of %s now.", take->unit->label));
			return;
		}
		old->used = TRUE;
		shown = axis_library_name_display(old->file->rel_path);
		if (!old->keep) {
			not_replaced(verdict, g_strdup_printf("%s is in a library folder that Axis does not keep.", shown));
			return;
		}
		if (old->nlink > 1 || old->pinned) {
			not_replaced(verdict, g_strdup_printf("%s has another name on its disk (a hard link, as a download that "
				"still seeds has), and Axis moves no such file.", shown));
			return;
		}
		/* The old file's own name in other letters or another Unicode form is
		 * the name the new one gets: never two beside each other. */
		path = unit_path(take->unit);
		old_path = stored_path_bytes(old->file->rel_path);
		if (old_path != NULL && old->file->root_id == album->root_id && strcmp(path, old_path) != 0 &&
		    strchr(old_path, '/') != NULL) {
			gsize folder = (gsize)(last_name(path) - path);

			if (folder == (gsize)(last_name(old_path) - old_path) && strncmp(path, old_path, folder) == 0 &&
			    same_folded(last_name(path), last_name(old_path))) {
				g_free(take->unit->album_file);
				take->unit->album_file = g_strdup(last_name(old_path));
				g_free(path);
				path = unit_path(take->unit);
			}
		}
		for (k = 0; k < replace->old->len; k++) {
			const OldSong *other = g_ptr_array_index(replace->old, k);
			g_autofree gchar *its = other != old ? stored_path_bytes(other->file->rel_path) : NULL;

			if (its != NULL && other->file->root_id == album->root_id && same_folded(path, its)) {
				g_autofree gchar *name = axis_library_name_display(other->file->rel_path);

				not_replaced(verdict, g_strdup_printf("The new file of %s would get the name of another song's file, "
					"%s. Rename this album's files first (Rename albums), then come back.", take->unit->label, name));
				return;
			}
		}
		filed->music_file = old->music_file;
		g_ptr_array_set_size(take->unit->existing, 0);
		g_ptr_array_add(take->unit->existing, existing_copy(old->file));
		for (k = 0; k < n_files && file == NULL; k++) {
			if (files[k].position == take->position)
				file = &files[k];
		}
		g_string_append_printf(stated, "new:%d:%s:%s:%" G_GUINT64_FORMAT ":%s:%" G_GINT64_FORMAT ":%s\n", take->position,
			file != NULL ? file->dir : "", file != NULL ? file->name : "", file != NULL ? file->size : 0,
			take->quality_text != NULL ? take->quality_text : "", filed->track, path);
		g_string_append_printf(stated, "old:%" G_GINT64_FORMAT ":%" G_GINT64_FORMAT ":%" G_GINT64_FORMAT ":%"
			G_GINT64_FORMAT ":%" G_GINT64_FORMAT ":%s\n", old->music_file, old->file->library_file_id, old->file->root_id,
			old->file->inode, old->file->size, old->file->rel_path);
	}
	for (k = 0; k < replace->old->len; k++) {
		const OldSong *old = g_ptr_array_index(replace->old, k);
		g_autofree gchar *shown = NULL;

		if (old->used)
			continue;
		shown = axis_library_name_display(old->file->rel_path);
		not_replaced(verdict, g_strdup_printf("The album also has %s, for which the download has no file.", shown));
		return;
	}
	g_checksum_update(sum, (const guchar *)stated->str, (gssize)stated->len);
	g_free(replace->stated);
	replace->stated = g_strdup(g_checksum_get_string(sum));
}

/* What a person confirmed, once an earlier run replaced a song of it: the rest
 * as the record says, whatever the decision would be now. */
static void
replace_go_on(
	Album                      *album,
	const AxisImportAlbumFile  *files,
	guint                       n_files,
	AxisImportAlbumVerdict     *verdict
){
	guint i;
	guint k;

	for (i = 0; i < album->replace->songs->len; i++) {
		const AgreedSong *song = g_ptr_array_index(album->replace->songs, i);
		const AxisImportAlbumFile *file = NULL;
		AxisImportAlbumTrack *take;
		Filed *filed;

		for (k = 0; k < n_files && file == NULL; k++) {
			if (files[k].position == song->position && files[k].kind == AXIS_IMPORT_FILE_AUDIO && files[k].media != NULL)
				file = &files[k];
		}
		if (file == NULL || song->artist_dir == NULL || song->album_dir == NULL || song->name == NULL) {
			not_replaced(verdict, g_strdup_printf("The download does not have the file of %s any more.", song->label));
			return;
		}
		/* (Written by Fix tags since, or put there by a person: it is not the
		 * file that they said may go, and the song keeps it.) */
		if (!song->done && song->file == NULL) {
			not_replaced(verdict, g_strdup_printf("The album's file of %s is not the one that was there when you "
				"confirmed.", song->label));
			return;
		}
		take = g_new0(AxisImportAlbumTrack, 1);
		take->position = song->position;
		take->quality_text = g_strdup(axis_music_format_name(format_of_file(file->media)));
		take->unit = axis_import_unit_new();
		take->unit->label = g_strdup(song->label);
		take->unit->album_artist = g_strdup(song->artist_dir);
		take->unit->album_folder = g_strdup(song->album_dir);
		take->unit->album_disc = g_strdup(song->disc_dir);
		take->unit->album_file = g_strdup(song->name);
		take->unit->album_tags = album->tags;
		if (song->file != NULL)
			g_ptr_array_add(take->unit->existing, existing_copy(song->file));
		filed = filed_of(file->media, song->track, song->recording, song->release);
		filed->music_file = song->music_file;
		take->unit->owner_data = filed;
		take->unit->owner_free = (GDestroyNotify)filed_free;
		g_ptr_array_add(verdict->tracks, take);
		album->matched = song->release;
		if (i == 0) {
			g_free(album->filed_artist);
			g_free(album->filed_album);
			album->filed_artist = g_strdup(song->artist_dir);
			album->filed_album = g_strdup(song->album_dir);
			album->artist_dir_fits = album->artist != NULL && axis_music_artists_same(last_name(song->artist_dir),
				album->artist);
		}
	}
	if (verdict->tracks->len == 0) {
		not_replaced(verdict, g_strdup("The album is not as it was when you confirmed."));
		return;
	}
	verdict->outcome = AXIS_IMPORT_ALBUM_TAKE;
}

/* What the files of the folder of Soulseek's that @grab_id fetched were found to
 * be, for the searches after this.  Before the refusal: without it, the refusal
 * would be one of the folder itself, for good. */
static void
note_found(
	AxisMusic               *self,
	gint64                   grab_id,
	const Album             *album,
	AxisImportAlbumVerdict  *verdict
){
	g_autoptr(GError) error = NULL;
	g_autofree gchar *grab = int_text(grab_id);
	g_autofree gchar *format = axis_music_format_key(album->found_as);
	g_autofree gchar *kbps = album->found_kbps > 0 ? int_text(album->found_kbps) : NULL;
	const gchar *params[3] = { grab, format, kbps };

	if (axis_db_pool_exec(self->pool, "UPDATE music_soulseek_fetch SET found_format = $2, found_kbps = $3::integer"
	        " WHERE grab_id = $1::bigint", 3, params, NULL, &error))
		return;
	g_warning("music: what the files of a folder from Soulseek are could not be recorded: %s", error->message);
	hold(verdict, "music_not_noted", g_strdup("What its files are could not be recorded. Retry the import."));
	verdict->outcome = AXIS_IMPORT_ALBUM_BLOCK;
}

static void
album_decide(
	gpointer                    data,
	const AxisImportTarget     *target,
	const AxisImportAlbumFile  *files,
	guint                       n_files,
	gchar                     **overrides,
	AxisImportAlbumVerdict     *verdict
){
	Album *album = target->owner_data;
	const gchar *code;

	album->found_as = AXIS_MUSIC_FORMAT_NONE;
	if (album->replace == NULL) {
		decide_files(target, files, n_files, overrides, verdict);
		if (album->found_as != AXIS_MUSIC_FORMAT_NONE)
			note_found(data, target->grab_id, album, verdict);
		return;
	}
	/* Replacing the album's files (task 8.15): only files that surely are the
	 * album's songs, each one, so nothing that a person overrode counts, and
	 * nothing is asked or refused: they stay with their download. */
	if (album->replace->agreed && album->replace->begun) {
		replace_go_on(album, files, n_files, verdict);
		return;
	}
	/* (Read for a page too, and nothing is refused here: what the files of a
	 * folder of Soulseek's are is not recorded.) */
	decide_files(target, files, n_files, NULL, verdict);
	code = verdict->code;
	if (verdict->outcome == AXIS_IMPORT_ALBUM_TAKE)
		replace_pair(album, files, n_files, verdict);
	else if (g_strcmp0(code, "music_part") == 0)
		not_replaced(verdict, g_strdup_printf("The download does not have every song of %s.", album->title));
	else if (g_strcmp0(code, "music_near") == 0 || g_strcmp0(code, "music_far") == 0 ||
	         g_strcmp0(code, "music_no_match") == 0)
		not_replaced(verdict, g_strdup_printf("The download's files do not all surely fit the songs of %s, by title and "
			"length.", album->title));
	else if (g_strcmp0(code, "music_tags_say_other") == 0)
		not_replaced(verdict, g_strdup("The tags of the download's files name another album of MusicBrainz's."));
	else
		not_replaced(verdict, verdict->text != NULL ? g_strdup(verdict->text) : g_strdup("The download's files cannot be "
			"matched to the album's songs."));
	if (album->replace->agreed && (verdict->outcome != AXIS_IMPORT_ALBUM_TAKE ||
	    g_strcmp0(album->replace->stated, album->replace->digest) != 0)) {
		g_autofree gchar *why = verdict->outcome != AXIS_IMPORT_ALBUM_TAKE ? g_strdup(verdict->text) :
			g_strdup("What replacing does is not what the page said when you confirmed.");

		not_replaced(verdict, g_strdup_printf("%s Something changed after you "
			"confirmed. To see what replacing would do now, open this import's page.", why));
	}
}

/* ── A song's tags (design.md section 8) ────────────────────────── */

/* A text of lines as a list, %NULL for none or an empty one. */
static gchar **
lines_list(const gchar *text)
{
	return text != NULL && text[0] != '\0' ? g_strsplit(text, "\n", -1) : NULL;
}

/* What Axis writes of a song, from the store: the track @track_id of the
 * release it was matched to, that release, its group and the credits; the
 * album's credit is @artist (nullable), Various Artists with @various. */
static gboolean
tag_fields(
	AxisMusic           *self,
	gint64               track_id,
	const gchar         *artist,
	gboolean             various,
	AxisMusicTagFields  *fields,
	gchar              **why,
	GError             **fault
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(GError) local = NULL;
	g_autofree gchar *track = int_text(track_id);
	const gchar *params[1];

	params[0] = track;
	if (!axis_db_pool_exec(self->pool, "SELECT t.title, rel.title, t.medium, t.position, m.track_count,"
	        " rel.media_count,"
	        /* The group's first release date, as precise as MusicBrainz gives
	         * it; its year where Axis has no more. */
	        " coalesce(CASE tt.date_precision WHEN 'day' THEN to_char(tt.release_date, 'YYYY-MM-DD')"
	        " WHEN 'month' THEN to_char(tt.release_date, 'YYYY-MM') WHEN 'year' THEN to_char(tt.release_date, 'YYYY')"
	        " END, CASE WHEN coalesce(tt.year, 0) > 0 THEN lpad(tt.year::text, 4, '0') END), rel.mbid, tt.provider_id,"
	        " rec.mbid, t.mbid, rel.status,"
	        /* The release's types as MusicBrainz Picard writes them, the
	         * primary first; none when MusicBrainz gave a secondary type
	         * Axis does not know, since the list would then lack it. */
	        " CASE WHEN NOT 'unknown' = ANY(g.secondary_types) THEN array_to_string(array_prepend(g.primary_type,"
	        " g.secondary_types), E'\\n') END, m.format, rel.barcode, rel.catalogue, rel.label,"
	        " coalesce(tc.credit, rc.credit, ac.credit),"
	        " CASE WHEN tc.n > 0 THEN tc.n WHEN rc.n > 0 THEN rc.n ELSE ac.n END,"
	        " CASE WHEN tc.n > 0 THEN tc.mbids WHEN rc.n > 0 THEN rc.mbids ELSE ac.mbids END, ac.n, ac.mbids"
	        " FROM meta_music_track t JOIN meta_music_release rel ON rel.id = t.release_id"
	        " JOIN meta_title tt ON tt.id = rel.title_id LEFT JOIN meta_music_group g ON g.title_id = tt.id"
	        " JOIN meta_music_medium m ON m.release_id = t.release_id AND m.position = t.medium"
	        " JOIN meta_music_recording rec ON rec.id = t.recording_id"
	        " LEFT JOIN LATERAL " AXIS_MUSIC_CREDIT_SQL("track_id = t.id") " tc ON true"
	        " LEFT JOIN LATERAL " AXIS_MUSIC_CREDIT_SQL("recording_id = rec.id") " rc ON true"
	        " LEFT JOIN LATERAL " AXIS_MUSIC_CREDIT_SQL("title_id = tt.id") " ac ON true"
	        " WHERE t.id = $1::bigint", 1, params, &row, &local)) {
		*why = g_strdup_printf("its tags could not be read from the store (%s)", local->message);
		g_propagate_error(fault, g_steal_pointer(&local));
		return FALSE;
	}
	if (axis_db_result_get_n_rows(row) != 1) {
		*why = g_strdup("its track is not in the store any more");
		return FALSE;
	}
	fields->title = g_strdup(axis_db_result_get_text(row, 0, 0));
	fields->album = g_strdup(axis_db_result_get_text(row, 0, 1));
	fields->disc = (gint)row_int(row, 0, 2);
	fields->track = (gint)row_int(row, 0, 3);
	fields->track_total = (gint)row_int(row, 0, 4);
	fields->disc_total = (gint)row_int(row, 0, 5);
	/* The date is the year that the album first came out (the owner,
	 * 2026-12-29); the edition's own date is written nowhere: the release's id
	 * names the edition. */
	fields->original_date = g_strdup(axis_db_result_get_text(row, 0, 6));
	fields->date = fields->original_date != NULL ? g_strndup(fields->original_date, 4) : NULL;
	fields->release_id = g_strdup(axis_db_result_get_text(row, 0, 7));
	fields->group_id = g_strdup(axis_db_result_get_text(row, 0, 8));
	fields->recording_id = g_strdup(axis_db_result_get_text(row, 0, 9));
	fields->release_track_id = g_strdup(axis_db_result_get_text(row, 0, 10));
	fields->release_status = g_strdup(axis_db_result_get_text(row, 0, 11));
	fields->release_types = lines_list(axis_db_result_get_text(row, 0, 12));
	fields->media = g_strdup(axis_db_result_get_text(row, 0, 13));
	fields->barcode = g_strdup(axis_db_result_get_text(row, 0, 14));
	fields->catalogue = g_strdup(axis_db_result_get_text(row, 0, 15));
	fields->label = g_strdup(axis_db_result_get_text(row, 0, 16));
	fields->artist = g_strdup(axis_db_result_get_text(row, 0, 17));
	/* Every artist of the credit, as MusicBrainz Picard writes them. */
	fields->artist_ids = lines_list(axis_db_result_get_text(row, 0, 19));
	/* The album artist as the album's folder is named by it. */
	fields->album_artist = g_strdup(various ? "Various Artists" : artist);
	fields->album_artist_ids = lines_list(axis_db_result_get_text(row, 0, 21));
	fields->compilation = various;
	return TRUE;
}

gboolean
axis_music_file_tag_fields(
	AxisMusic           *self,
	gint64               music_file_id,
	AxisMusicTagFields  *fields,
	gchar              **why,
	GError             **fault
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(GError) local = NULL;
	g_autofree gchar *file = int_text(music_file_id);
	const gchar *artist;
	const gchar *params[1];

	memset(fields, 0, sizeof(*fields));
	*why = NULL;
	params[0] = file;
	/* (The album's credit as resolve() reads it for an import.) */
	if (!axis_db_pool_exec(self->pool, "SELECT coalesce(f.track_id, 0),"
	        " (SELECT string_agg(coalesce(c.credited, ar.name) || coalesce(c.join_phrase, ''), '' ORDER BY c.position)"
	        "  FROM meta_music_credit c JOIN meta_music_artist ar ON ar.id = c.artist_id WHERE c.title_id = a.title_id)"
	        " FROM music_file f JOIN music_album a ON a.id = f.album_id WHERE f.id = $1::bigint", 1, params, &row,
	        &local)) {
		*why = g_strdup_printf("its tags could not be read from the store (%s)", local->message);
		g_propagate_error(fault, g_steal_pointer(&local));
		return FALSE;
	}
	if (axis_db_result_get_n_rows(row) != 1) {
		*why = g_strdup("it is no song of an album any more");
		return FALSE;
	}
	if (row_int(row, 0, 0) <= 0) {
		*why = g_strdup("it is not matched to a track");
		return FALSE;
	}
	artist = axis_db_result_get_text(row, 0, 1);
	return tag_fields(self, row_int(row, 0, 0), artist, axis_music_is_various(artist), fields, why, fault);
}

/* What the writer is to find in a song's file: an MP3 or a FLAC file by its
 * codec as the probe read it and by its name; AXIS_MUSIC_TAG_NONE for any
 * other (an Ogg Vorbis, Opus or M4A file, FLAC in Ogg or Matroska), which
 * is filed as it came. */
static AxisMusicTagKind
tag_kind(
	const Filed          *filed,
	const AxisImportUnit *unit
){
	const gchar *dot = unit->album_file != NULL ? strrchr(unit->album_file, '.') : NULL;

	if (filed->codec == NULL || dot == NULL)
		return AXIS_MUSIC_TAG_NONE;
	if (g_ascii_strcasecmp(dot, ".mp3") == 0 && (strcmp(filed->codec, "mp3") == 0 ||
	    strcmp(filed->codec, "mp3float") == 0))
		return AXIS_MUSIC_TAG_MP3;
	if (g_ascii_strcasecmp(dot, ".flac") == 0 && strcmp(filed->codec, "flac") == 0)
		return AXIS_MUSIC_TAG_FLAC;
	return AXIS_MUSIC_TAG_NONE;
}

static gboolean
album_tag(
	gpointer                data,
	const AxisImportTarget *target,
	const AxisImportUnit   *unit,
	gint                    source,
	gint                    out,
	GCancellable           *cancellable,
	struct stat            *proven,
	gchar                 **proven_sum,
	gchar                 **why
){
	AxisMusic *self = data;
	const Album *album = target->owner_data;
	const Filed *filed = unit->owner_data;
	AxisMusicTagFields fields;
	AxisMusicTagOptions options;
	gboolean ok;

	*why = NULL;
	*proven_sum = NULL;
	memset(proven, 0, sizeof(*proven));
	if (album == NULL || filed == NULL) {
		*why = g_strdup("it is no track of the album");
		return FALSE;
	}
	memset(&options, 0, sizeof(options));
	options.expected = tag_kind(filed, unit);
	if (options.expected == AXIS_MUSIC_TAG_NONE) {
		*why = g_strdup(AXIS_MUSIC_TAG_NOT_WRITTEN);
		return FALSE;
	}
	memset(&fields, 0, sizeof(fields));
	if (!tag_fields(self, filed->track, album->artist, album->various, &fields, why, NULL))
		return FALSE;
	/* Axis stopping stops the write within one piece of the audio. */
	options.cancellable = cancellable;
	options.tamper = self->tag_tamper;
	options.progress = self->tag_progress;
	options.progress_data = self->tag_progress_data;
	ok = axis_music_tag_write(&options, &fields, source, out, proven, proven_sum, why);
	axis_music_tag_fields_clear(&fields);
	return ok;
}

/* ── After the decision ─────────────────────────────────────────── */

static gboolean
note_event(
	gpointer                data,
	AxisDbConn             *conn,
	const AxisImportTarget *target,
	const gchar            *kind,
	const gchar            *text,
	const gchar            *user,
	GError                **error
){
	(void)data;
	return axis_music_store_event(conn, target->owner_id, target->title_id, target->label, kind, text, user, 0,
		target->grab_id, error);
}

/* A file placed: its song is the album's now.  A present file of the same
 * song refuses it, as the last line of "only what the album lacks". */
static gboolean
link_file(
	gpointer                data,
	AxisDbConn             *conn,
	const AxisImportTarget *target,
	const AxisImportLinked *linked,
	GError                **error
){
	const Filed *filed = linked->unit != NULL ? linked->unit->owner_data : NULL;
	const Album *planned = target->owner_data;
	g_autoptr(AxisDbResult) held = NULL;
	g_autoptr(AxisDbResult) counted = NULL;
	g_autoptr(AxisDbResult) other = NULL;
	g_autofree gchar *album = int_text(target->owner_id);
	g_autofree gchar *file = int_text(linked->library_file_id);
	g_autofree gchar *track = NULL;
	g_autofree gchar *recording = NULL;
	g_autofree gchar *bit_depth = NULL;
	g_autofree gchar *rate = NULL;
	g_autofree gchar *bitrate = NULL;
	g_autofree gchar *length = NULL;
	g_autofree gchar *grab = target->grab_id > 0 ? int_text(target->grab_id) : NULL;
	g_autofree gchar *import = linked->import_id > 0 ? int_text(linked->import_id) : NULL;
	g_autofree gchar *release = linked->release_name != NULL ? axis_acquire_text_cut(linked->release_name, 300) :
		NULL;
	const gchar *params[16];
	/* What became of its tags (design.md section 8): Axis's, or its own,
	 * with why when they were asked for (by "Write tags at import" for a
	 * download, by the folder's "Tag what this folder brings in" for a song
	 * put into an import folder: resolve()). */
	const gchar *tags = "own";
	g_autofree gchar *tags_note = NULL;

	(void)data;
	if (linked->unit != NULL && linked->unit->album_tags) {
		if (linked->tagged)
			tags = "axis";
		else
			tags_note = axis_acquire_text_cut(linked->untagged != NULL ? linked->untagged : "the tags were not written",
				1000);
	}
	if (filed == NULL) {
		g_set_error(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_REFUSED, "the file is no track of %s",
			target->label != NULL ? target->label : "the album");
		return FALSE;
	}
	track = int_text(filed->track);
	recording = int_text(filed->recording);
	bit_depth = filed->bit_depth > 0 && filed->bit_depth <= 64 ? int_text(filed->bit_depth) : NULL;
	rate = filed->sample_rate > 0 && filed->sample_rate <= 1536000 ? int_text(filed->sample_rate) : NULL;
	bitrate = filed->bitrate > 0 ? int_text(filed->bitrate) : NULL;
	length = filed->length_ms >= 0 && filed->length_ms < 86400000 ? int_text(filed->length_ms) : NULL;
	params[0] = album;
	params[1] = file;
	params[2] = track;
	params[3] = recording;
	if (!axis_db_conn_exec(conn, "SELECT 1 FROM music_album WHERE id = $1::bigint FOR NO KEY UPDATE", 1, params, &held,
	        error))
		return FALSE;
	if (axis_db_result_get_n_rows(held) == 0) {
		g_set_error(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_REFUSED, "%s is not an album Axis manages any more",
			target->label != NULL ? target->label : "The album");
		return FALSE;
	}
	params[4] = filed->format;
	params[5] = filed->codec != NULL && strlen(filed->codec) <= 40 ? filed->codec : NULL;
	params[6] = filed->lossless < 0 ? NULL : filed->lossless ? "true" : "false";
	params[7] = bit_depth;
	params[8] = rate;
	params[9] = bitrate;
	params[10] = length;
	params[11] = grab;
	params[12] = import;
	params[13] = release;
	params[14] = tags;
	params[15] = tags_note;
	/* (Tasks 8.15 and 8.18.)  The new file of a song whose file a person had
	 * replaced: the song's own row names it from now on, with all that hangs on
	 * the row, and the old file's row in the index goes without it.  The track
	 * stays the row's own when the counted release changed meanwhile: the new
	 * file is the same song's. */
	if (filed->music_file > 0) {
		g_autoptr(AxisDbResult) kept = NULL;
		g_autofree gchar *song = int_text(filed->music_file);
		const gchar *more[17];

		memcpy(more, params, sizeof(params));
		more[16] = song;
		/* (What a scan made of the new file, when it found it before a run
		 * that died could record it.) */
		if (!axis_db_conn_exec(conn, "DELETE FROM music_file WHERE file_id = $2::bigint AND id <> $1::bigint", 2,
		        (const gchar *[]){ song, file }, NULL, error) ||
		    !axis_db_conn_exec(conn, "UPDATE music_file f SET file_id = $2::bigint,"
		        " track_id = CASE WHEN n.counted THEN $3::bigint ELSE coalesce(f.track_id, $3::bigint) END,"
		        " recording_id = CASE WHEN n.counted THEN $4::bigint ELSE coalesce(f.recording_id, $4::bigint) END,"
		        " track_by = CASE WHEN n.counted THEN NULL ELSE f.track_by END, format = $5, codec = $6,"
		        " lossless = $7::boolean, bit_depth = $8::integer, sample_rate = $9::integer, bitrate = $10::bigint,"
		        " length_ms = $11::integer, length_off_ms = NULL, sha256 = NULL, tags = $15, tags_note = $16, came = 'import',"
		        " grab_id = $12::bigint, import_id = $13::bigint, release_name = $14, filed_at = now()"
		        " FROM (SELECT coalesce((SELECT t.release_id FROM meta_music_track t WHERE t.id = $3::bigint) = "
		        AXIS_MUSIC_COUNTED_SQL ", false) AS counted FROM music_album a WHERE a.id = $1::bigint) n"
		        " WHERE f.id = $17::bigint AND f.album_id = $1::bigint RETURNING f.id", 17, more, &kept, error))
			return FALSE;
		/* (Gone since, with its album's link: filed as any song.) */
		if (axis_db_result_get_n_rows(kept) > 0)
			return axis_library_hand_unlink_clear(conn, linked->library_file_id, error);
	}
	/* (R10.)  A person chose a release, or dropped it, since this import took
	 * the song's track: the album's songs are matched to another release's
	 * tracks now, by which this one may be a song that it has.  The choice
	 * locks the album too, so it is seen here, or it matches this song as
	 * well. */
	if (!axis_db_conn_exec(conn, "SELECT coalesce((SELECT c.id FROM meta_music_release c WHERE c.id = a.chosen_release_id"
	        " AND c.title_id = a.title_id), 0), coalesce((SELECT t.release_id FROM meta_music_track t WHERE t.id ="
	        " $3::bigint) = " AXIS_MUSIC_COUNTED_SQL ", false) FROM music_album a WHERE a.id = $1::bigint"
	        " AND $2::bigint IS NOT NULL", 3, params, &counted, error))
		return FALSE;
	if (planned != NULL && row_int(counted, 0, 0) != planned->chosen && !row_bool(counted, 0, 1)) {
		g_set_error(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_REFUSED, "the release that %s is counted against was "
			"changed while its songs were being filed, so this one's track is not known any more",
			target->label != NULL ? target->label : "the album");
		return FALSE;
	}
	/* (A row of a file that is not there any more gives way.) */
	if (!axis_db_conn_exec(conn, "DELETE FROM music_file f USING library_file lf WHERE lf.id = f.file_id"
	        " AND f.album_id = $1::bigint AND f.file_id <> $2::bigint AND lf.state <> 'present'"
	        " AND (f.track_id = $3::bigint OR f.recording_id = $4::bigint)", 4, params, NULL, error) ||
	    !axis_db_conn_exec(conn, "SELECT lf.rel_path FROM music_file f JOIN library_file lf ON lf.id = f.file_id"
	        " WHERE f.album_id = $1::bigint AND f.file_id <> $2::bigint AND lf.state = 'present'"
	        " AND (f.track_id = $3::bigint OR f.recording_id = $4::bigint) LIMIT 1", 4, params, &other, error))
		return FALSE;
	if (axis_db_result_get_n_rows(other) > 0) {
		g_autofree gchar *shown = axis_library_name_display(axis_db_result_get_text(other, 0, 0));

		g_set_error(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_REFUSED, "%s has this song already (%s), and Axis "
			"files no second copy", target->label != NULL ? target->label : "The album", shown);
		return FALSE;
	}
	if (!axis_db_conn_exec(conn, "INSERT INTO music_file (album_id, file_id, track_id, recording_id, format, codec,"
	        " lossless, bit_depth, sample_rate, bitrate, length_ms, grab_id, import_id, release_name, tags, tags_note)"
	        " VALUES ($1::bigint, $2::bigint, $3::bigint, $4::bigint, $5, $6, $7::boolean, $8::integer, $9::integer,"
	        " $10::bigint, $11::integer, $12::bigint, $13::bigint, $14, $15, $16)"
	        " ON CONFLICT (file_id) DO UPDATE SET album_id = EXCLUDED.album_id, track_id = EXCLUDED.track_id, track_by = NULL,"
	        " recording_id = EXCLUDED.recording_id, format = EXCLUDED.format, codec = EXCLUDED.codec,"
	        " lossless = EXCLUDED.lossless, bit_depth = EXCLUDED.bit_depth, sample_rate = EXCLUDED.sample_rate,"
	        " bitrate = EXCLUDED.bitrate, length_ms = EXCLUDED.length_ms, tags = EXCLUDED.tags,"
	        " tags_note = EXCLUDED.tags_note, came = 'import',"
	        " grab_id = EXCLUDED.grab_id, import_id = EXCLUDED.import_id, release_name = EXCLUDED.release_name,"
	        " filed_at = now()", 16, params, NULL, error))
		return FALSE;
	/* An import by Axis of a file at a path a person unlinked by hand is a
	 * new file: that decision does not hold for it. */
	return axis_library_hand_unlink_clear(conn, linked->library_file_id, error);
}

/* The import's end: the release matched, the album's folder and its
 * artist's, and the grab done with. */
static gboolean
finished(
	gpointer                data,
	AxisDbConn             *conn,
	const AxisImportTarget *target,
	gboolean                complete,
	GError                **error
){
	Album *album = target->owner_data;
	g_autofree gchar *id = int_text(target->owner_id);
	g_autofree gchar *matched = album != NULL && album->matched > 0 ? int_text(album->matched) : NULL;
	g_autofree gchar *artist_stored = album != NULL && album->filed_artist != NULL ?
		bytes_path_stored(album->filed_artist) : NULL;
	g_autofree gchar *album_stored = album != NULL && album->filed_album != NULL ? bytes_stored(album->filed_album) :
		NULL;
	g_autofree gchar *folder = artist_stored != NULL && album_stored != NULL ? g_strconcat(artist_stored, "/",
		album_stored, NULL) : NULL;
	g_autofree gchar *artist = album != NULL && album->artist_id > 0 ? int_text(album->artist_id) : NULL;
	g_autofree gchar *root = album != NULL && album->root_id > 0 ? int_text(album->root_id) : NULL;
	g_autofree gchar *grab = target->grab_id > 0 ? int_text(target->grab_id) : NULL;
	const gchar *params[4];

	(void)data;
	params[0] = id;
	params[1] = matched;
	params[2] = folder != NULL && strlen(folder) <= 1024 ? folder : NULL;
	if (!axis_db_conn_exec(conn, "UPDATE music_album SET matched_release_id = coalesce($2::bigint, matched_release_id),"
	        " folder = coalesce(folder, $3), updated_at = now() WHERE id = $1::bigint", 3, params, NULL, error))
		return FALSE;
	/* (A person's answer to filing among their songs was for this download
	 * only.) */
	if (album != NULL && album->download_id > 0) {
		g_autofree gchar *download = int_text(album->download_id);

		params[1] = download;
		if (!axis_db_conn_exec(conn, "DELETE FROM music_beside WHERE album_id = $1::bigint AND download_id = $2::bigint",
		        2, params, NULL, error))
			return FALSE;
	}
	/* (The artist's folder, when it is named after the artist: a folder of
	 * a genre or a letter the album is in is no artist's.) */
	if (artist != NULL && root != NULL && artist_stored != NULL && strlen(artist_stored) <= 1024 &&
	    album->artist_dir_fits) {
		params[0] = artist;
		params[1] = root;
		params[2] = artist_stored;
		/* (music_artist_folder names the artist's row in Music, as
		 * recognition records it, not the artist of the catalogue.) */
		if (!axis_db_conn_exec(conn, "INSERT INTO music_artist_folder (artist_id, root_id, folder)"
		        " SELECT m.id, $2::bigint, $3 FROM music_artist m WHERE m.artist_id = $1::bigint"
		        " ON CONFLICT (artist_id, root_id) DO NOTHING", 3, params, NULL, error))
			return FALSE;
	}
	if (complete && !agreed_done(conn, target, FALSE, error))
		return FALSE;
	if (grab == NULL)
		return TRUE;
	params[0] = grab;
	params[1] = complete ? "Imported into the library." : "Partly imported: some files could not be placed; the "
		"album's page says which songs it still lacks.";
	return axis_db_conn_exec(conn, "UPDATE music_grab SET closed_at = now(), close_reason = 'imported',"
		" close_text = $2, completed_at = coalesce(completed_at, now()) WHERE id = $1::bigint AND closed_at IS NULL",
		2, params, NULL, error);
}

static gboolean
dismissed(
	gpointer                data,
	AxisDbConn             *conn,
	const AxisImportTarget *target,
	const gchar            *user,
	GError                **error
){
	g_autofree gchar *grab = target->grab_id > 0 ? int_text(target->grab_id) : NULL;
	const gchar *params[1];

	(void)data;
	(void)user;
	if (!agreed_done(conn, target, TRUE, error))
		return FALSE;
	if (grab == NULL)
		return TRUE;
	params[0] = grab;
	return axis_db_conn_exec(conn, "UPDATE music_grab SET closed_at = now(), close_reason = 'dismissed',"
		" close_text = 'Its import was dismissed by a person; the download was left with its client.'"
		" WHERE id = $1::bigint AND closed_at IS NULL", 1, params, NULL, error);
}

/* "Refuse this download" and "Delete this download": the grab closed as
 * deleted, the album's history with who, the release on its blocklist when
 * asked, and the next best looked for then. */
static gboolean
download_deleted(
	gpointer                data,
	AxisDbConn             *conn,
	const AxisImportTarget *target,
	const gchar            *user,
	gboolean                block,
	GError                **error
){
	AxisMusic *self = data;

	if (self->acquire == NULL)
		return dismissed(data, conn, target, user, error);
	if (!agreed_done(conn, target, TRUE, error))
		return FALSE;
	return axis_acquire_grab_deleted(self->acquire, conn, target->owner_id, target->grab_id, target->grab_release, user,
		block, error);
}

/* Blocked with nothing to file (every song there already, or no file that
 * can be matched): the grab is closed, so that the album is not To import
 * for ever; the import stays for a person to dismiss. */
static gboolean
stuck(
	gpointer                data,
	AxisDbConn             *conn,
	const AxisImportTarget *target,
	const gchar            *code,
	const gchar            *text,
	GError                **error
){
	g_autofree gchar *grab = target->grab_id > 0 ? int_text(target->grab_id) : NULL;
	const gchar *params[2];

	(void)data;
	(void)code;
	if (!agreed_done(conn, target, TRUE, error))
		return FALSE;
	if (grab == NULL)
		return TRUE;
	params[0] = grab;
	params[1] = text;
	return axis_db_conn_exec(conn, "UPDATE music_grab SET closed_at = now(), close_reason = 'not_imported',"
		" close_text = left($2, 1000) WHERE id = $1::bigint AND closed_at IS NULL", 2, params, NULL, error);
}

static gboolean
block_state(
	gpointer                data,
	AxisDbConn             *conn,
	const AxisImportTarget *target,
	AxisImportBlockState   *state,
	GError                **error
){
	AxisMusic *self = data;
	AxisAcquireBlockState got;

	if (self->acquire == NULL)
		return TRUE;
	if (!axis_acquire_grab_block_state(self->acquire, conn, target->owner_id, target->grab_id, &got, error))
		return FALSE;
	state->blocked = got.blocked;
	state->reason = g_steal_pointer(&got.reason);
	state->by = g_steal_pointer(&got.by);
	state->since_us = got.since_us;
	axis_acquire_block_state_clear(&got);
	return TRUE;
}

/* ── Replace this album's files with these (task 8.15): the page ── */

void
axis_music_replace_free(AxisMusicReplace *plan)
{
	if (plan == NULL)
		return;
	g_free(plan->label);
	g_free(plan->title);
	g_free(plan->release_name);
	g_free(plan->why);
	g_free(plan->folder);
	g_free(plan->root_name);
	g_free(plan->digest);
	g_clear_pointer(&plan->songs, g_ptr_array_unref);
	g_clear_pointer(&plan->disks, g_ptr_array_unref);
	if (plan->verdict != NULL) {
		axis_import_album_verdict_clear(plan->verdict);
		g_free(plan->verdict);
	}
	axis_import_target_free(plan->target);
	g_free(plan);
}

static void import_error(GError *local, GError **error);

static void
replace_song_free(gpointer data)
{
	AxisMusicReplaceSong *song = data;

	g_free(song->label);
	g_free(song->old_name);
	g_free(song->old_format);
	g_free(song->new_name);
	g_free(song->new_format);
	g_free(song->named);
	g_free(song);
}

/* The files of import @import (its rows), as the run showed them to
 * album_decide(). */
static gboolean
import_files(
	AxisDbConn    *conn,
	const gchar   *import,
	const gchar   *source_path,
	GPtrArray     *keep,
	GPtrArray     *medias,
	GArray       **files,
	GError       **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GArray) out = g_array_new(FALSE, TRUE, sizeof(AxisImportAlbumFile));
	const gchar *params[1] = { import };
	guint i;

	if (!axis_db_conn_exec(conn, "SELECT position, path, coalesce(size, 0), audio::text FROM import_file"
	        " WHERE import_id = $1::bigint ORDER BY position", 1, params, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		const gchar *path = axis_db_result_get_text(rows, i, 1);
		g_autoptr(GString) bytes = NULL;
		AxisImportAlbumFile file;
		const gchar *whole;
		const gchar *slash;
		const gchar *name;

		if (path == NULL || !axis_library_name_decode(path, &bytes) || memchr(bytes->str, '\0', bytes->len) != NULL)
			continue;
		/* (The download was that one file.) */
		whole = bytes->len > 0 ? bytes->str : last_name(source_path);
		slash = strrchr(whole, '/');
		name = slash != NULL ? slash + 1 : whole;
		memset(&file, 0, sizeof(file));
		file.position = (gint)row_int(rows, i, 0);
		file.kind = axis_import_file_kind(name, strlen(name));
		if (file.kind == AXIS_IMPORT_FILE_IGNORED)
			continue;
		if (file.kind == AXIS_IMPORT_FILE_OTHER && axis_import_audio_extension(name, strlen(name)))
			file.kind = AXIS_IMPORT_FILE_AUDIO;
		{
			g_autofree gchar *dir = slash != NULL ? g_strndup(whole, (gsize)(slash - whole)) : g_strdup("");

			g_ptr_array_add(keep, g_utf8_make_valid(dir, -1));
			file.dir = g_ptr_array_index(keep, keep->len - 1);
			g_ptr_array_add(keep, g_utf8_make_valid(name, -1));
			file.name = g_ptr_array_index(keep, keep->len - 1);
		}
		file.size = (guint64)MAX(row_int(rows, i, 2), 0);
		if (file.kind == AXIS_IMPORT_FILE_AUDIO) {
			AxisMediaInfo *media = axis_import_album_media_read(axis_db_result_get_text(rows, i, 3));

			if (media != NULL)
				g_ptr_array_add(medias, media);
			file.probed = media != NULL;
			file.probe_ok = media != NULL;
			file.media = media;
		}
		g_array_append_val(out, file);
	}
	*files = g_steal_pointer(&out);
	return TRUE;
}

/* A file of the library, of no song of the album, that has the name a new file
 * would get (or the same in other letters): *@why. */
static gboolean
names_free(
	AxisDbConn        *conn,
	AxisMusicReplace  *plan,
	GError           **error
){
	const Album *album = plan->target->owner_data;
	g_autoptr(GHashTable) seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	g_autofree gchar *root = int_text(album->root_id);
	g_autofree gchar *id = int_text(album->album_id);
	guint i;
	guint k;

	for (i = 0; i < plan->verdict->tracks->len && plan->why == NULL; i++) {
		const AxisImportUnit *unit = ((const AxisImportAlbumTrack *)g_ptr_array_index(plan->verdict->tracks, i))->unit;
		g_autofree gchar *path = unit_path(unit);
		g_autofree gchar *folder = g_strndup(path, (gsize)(last_name(path) - path));
		g_autofree gchar *stored = NULL;
		g_autoptr(AxisDbResult) rows = NULL;
		const gchar *params[3];

		if (!g_hash_table_add(seen, g_strdup(folder)))
			continue;
		folder[strlen(folder) - 1] = '\0';
		stored = bytes_path_stored(folder);
		params[0] = root;
		params[1] = stored;
		params[2] = id;
		if (!axis_db_conn_exec(conn, "SELECT lf.rel_path FROM library_file lf WHERE lf.root_id = $1::bigint"
		        " AND left(lf.rel_path, char_length($2) + 1) = $2 || '/' AND lf.state = 'present'"
		        " AND position('/' in substr(lf.rel_path, char_length($2) + 2)) = 0"
		        " AND NOT EXISTS (SELECT 1 FROM music_file m WHERE m.file_id = lf.id AND m.album_id = $3::bigint)", 3,
		        params, &rows, error))
			return FALSE;
		for (k = 0; k < axis_db_result_get_n_rows(rows) && plan->why == NULL; k++) {
			g_autofree gchar *its = stored_path_bytes(axis_db_result_get_text(rows, k, 0));
			guint t;

			for (t = 0; its != NULL && t < plan->verdict->tracks->len && plan->why == NULL; t++) {
				const AxisImportUnit *other = ((const AxisImportAlbumTrack *)g_ptr_array_index(plan->verdict->tracks,
					t))->unit;
				g_autofree gchar *wanted = unit_path(other);
				g_autofree gchar *shown = NULL;

				if (!same_folded(wanted, its))
					continue;
				shown = axis_library_name_display(axis_db_result_get_text(rows, k, 0));
				plan->why = g_strdup_printf("The new file of %s would get the name of %s, which is no song of this album. "
					"Move that file away first.", other->label, shown);
			}
		}
	}
	return TRUE;
}

/* What the page lists of a decision that takes the files. */
static void
replace_list(
	AxisMusicReplace  *plan,
	const GArray      *files
){
	const Album *album = plan->target->owner_data;
	g_autoptr(GHashTable) disks = g_hash_table_new(g_int64_hash, g_int64_equal);
	guint i;
	guint k;

	for (i = 0; i < plan->verdict->tracks->len; i++) {
		const AxisImportAlbumTrack *take = g_ptr_array_index(plan->verdict->tracks, i);
		const AxisImportExisting *old = g_ptr_array_index(take->unit->existing, 0);
		const Filed *filed = take->unit->owner_data;
		AxisMusicReplaceSong *song = g_new0(AxisMusicReplaceSong, 1);
		g_autofree gchar *path = unit_path(take->unit);
		g_autofree gchar *stored = bytes_path_stored(path);

		song->label = g_strdup(take->unit->label);
		song->old_name = axis_library_name_display(old->rel_path);
		song->old_size = (guint64)MAX(old->size, 0);
		for (k = 0; k < album->replace->old->len; k++) {
			const OldSong *one = g_ptr_array_index(album->replace->old, k);

			if (one->music_file == filed->music_file)
				song->old_format = g_strdup(one->format);
		}
		for (k = 0; k < files->len; k++) {
			const AxisImportAlbumFile *file = &g_array_index(files, AxisImportAlbumFile, k);

			if (file->position != take->position)
				continue;
			song->new_name = file->dir[0] != '\0' ? g_strconcat(file->dir, "/", file->name, NULL) : g_strdup(file->name);
			song->new_size = file->size;
		}
		song->new_format = g_strdup(take->quality_text);
		song->named = axis_library_name_display(stored);
		plan->old_size += song->old_size;
		plan->new_size += song->new_size;
		g_ptr_array_add(plan->songs, song);
		if (!g_hash_table_contains(disks, &old->volume_id)) {
			g_hash_table_add(disks, (gpointer)&old->volume_id);
			g_ptr_array_add(plan->disks, g_memdup2(&old->volume_id, sizeof(gint64)));
		}
		if (plan->folder == NULL) {
			g_autofree gchar *folder = g_strconcat(take->unit->album_artist, "/", take->unit->album_folder, NULL);
			g_autofree gchar *folder_stored = bytes_path_stored(folder);

			plan->folder = axis_library_name_display(folder_stored);
		}
	}
}

/*
 * What replacing the files of import @import_id's album with its download's
 * does, or why it cannot be done, read on @conn.  *@plan stays %NULL when there
 * is nothing to say: the import is not one that ended because the album had
 * every song, or Axis grabbed its download by itself.
 */
static gboolean
replace_read(
	AxisMusic          *self,
	AxisDbConn         *conn,
	gint64              import_id,
	AxisMusicReplace  **plan_out,
	GError            **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(AxisDbResult) busy = NULL;
	g_autoptr(AxisDbResult) root = NULL;
	g_autoptr(AxisMusicReplace) plan = NULL;
	g_autoptr(GPtrArray) keep = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GPtrArray) medias = g_ptr_array_new_with_free_func((GDestroyNotify)axis_media_info_free);
	g_autoptr(GArray) files = NULL;
	g_autofree gchar *import = int_text(import_id);
	g_autofree gchar *problem = NULL;
	g_autofree gchar *album_text = NULL;
	const gchar *params[1] = { import };
	Album *album;
	gboolean renames = FALSE;
	guint i;

	*plan_out = NULL;
	if (!axis_db_conn_exec(conn, "SELECT i.download_id, i.owner_id, coalesce(i.source_volume_id, 0), i.source_path,"
	        " d.state = 'completed', g.id, g.release_name FROM import i JOIN download d ON d.id = i.download_id"
	        " JOIN LATERAL (SELECT * FROM music_grab o WHERE o.download_id = i.download_id"
	        "  ORDER BY o.closed_at IS NULL DESC, o.id DESC LIMIT 1) g ON g.album_id = i.owner_id"
	        " WHERE i.id = $1::bigint AND i.module = '" AXIS_MUSIC_MODULE_ID "' AND i.state = 'dismissed'"
	        " AND i.reason = 'nothing_wanted' AND g.manual AND g.grabbed_by IS NOT NULL"
	        " AND g.closed_at IS NOT NULL AND g.close_reason = 'not_imported'", 1, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0)
		return TRUE;
	plan = g_new0(AxisMusicReplace, 1);
	plan->import_id = import_id;
	plan->download_id = row_int(row, 0, 0);
	plan->album_id = row_int(row, 0, 1);
	plan->grab_id = row_int(row, 0, 5);
	plan->release_name = g_strdup(axis_db_result_get_text(row, 0, 6));
	plan->songs = g_ptr_array_new_with_free_func(replace_song_free);
	plan->disks = g_ptr_array_new_with_free_func(g_free);
	if (!resolve_album(self, conn, plan->download_id, plan->album_id, FALSE, &plan->target, &problem, error))
		return FALSE;
	if (plan->target == NULL)
		return TRUE;
	album = plan->target->owner_data;
	/* (Only an album that has every song: one that lacks some is filled by an
	 * import as ever, which replaces nothing.) */
	if (album->counted <= 0 || album->counted_songs->len == 0)
		return TRUE;
	for (i = 0; i < album->counted_songs->len; i++) {
		if (!g_hash_table_contains(album->had, &g_array_index(album->counted_songs, gint64, i)))
			return TRUE;
	}
	plan->label = g_strdup(plan->target->label);
	plan->title = g_strdup(album->title);
	plan->tags = album->tags;
	plan->kept_s = axis_music_recycle_retention(self);
	replace_free(album->replace);
	album->replace = replace_new();
	album->replace->kept_s = plan->kept_s;
	plan->target->album_replace = TRUE;
	if (!load_old_songs(conn, album, error))
		return FALSE;
	album_text = int_text(plan->album_id);
	params[0] = album_text;
	if (!axis_db_conn_exec(conn, "SELECT EXISTS (SELECT 1 FROM music_tag_album WHERE album_id = $1::bigint AND state IN"
	        " ('writing', 'putting_back')), EXISTS (SELECT 1 FROM import WHERE module = '" AXIS_MUSIC_MODULE_ID "'"
	        " AND owner_id = $1::bigint AND state IN ('waiting', 'running', 'blocked')), EXISTS (SELECT 1 FROM music_grab"
	        " WHERE album_id = $1::bigint AND closed_at IS NULL)", 1, params, &busy, error) ||
	    !axis_music_move_in_hand(conn, plan->album_id, &renames, error) ||
	    !axis_db_conn_exec(conn, "SELECT r.name, r.mode = 'keep' FROM music_album a JOIN library_root r ON r.id = a.root_id"
	        " WHERE a.id = $1::bigint", 1, params, &root, error))
		return FALSE;
	if (axis_db_result_get_n_rows(root) > 0)
		plan->root_name = g_strdup(axis_db_result_get_text(root, 0, 0));
	if (plan->kept_s <= 0) {
		plan->why = g_strdup("Keep files replaced by an upgrade for is 0 (Settings, Imports; import.recycle_retention), "
			"so the album's files would be deleted at once, and nobody could get them back. Set it to a time first.");
	} else if (self->storage != NULL && axis_storage_is_read_only_mode(self->storage)) {
		plan->why = g_strdup("Read-only storage is on (Settings, Storage; storage.read_only), and Axis writes nothing to "
			"any disk while it is.");
	} else if (row_bool(busy, 0, 0)) {
		plan->why = g_strdup("Fix tags is writing or putting back this album's files. Come back when that is done.");
	} else if (renames) {
		plan->why = g_strdup("Axis is renaming this album's files, or renamed them only in part. Come back when that is "
			"done.");
	} else if (row_bool(busy, 0, 1) || row_bool(busy, 0, 2)) {
		plan->why = g_strdup("Another download or import of this album is open. Come back when it is done.");
	} else if (plan->root_name == NULL || !row_bool(root, 0, 1)) {
		plan->why = g_strdup("The album has no Music folder that Axis files songs into. Choose one on the album's page.");
	} else if (!row_bool(row, 0, 4)) {
		plan->why = g_strdup("Its download client does not have the download any more.");
	} else {
		g_autoptr(AxisVolumeInfo) volume = self->storage != NULL ? axis_storage_get_volume(self->storage,
			row_int(row, 0, 2)) : NULL;
		g_autoptr(GString) source = NULL;

		(void)axis_library_name_decode(axis_db_result_get_text(row, 0, 3) != NULL ? axis_db_result_get_text(row, 0, 3) :
			"", &source);
		if (volume != NULL && volume->path != NULL && source != NULL) {
			g_autofree gchar *path = g_build_filename(volume->path, source->str, NULL);

			if (!g_file_test(path, G_FILE_TEST_EXISTS))
				plan->why = g_strdup("The download's files are not on the disk any more.");
		}
	}
	if (plan->why == NULL) {
		if (!import_files(conn, import, axis_db_result_get_text(row, 0, 3), keep, medias, &files, error))
			return FALSE;
		plan->verdict = g_new0(AxisImportAlbumVerdict, 1);
		axis_import_album_verdict_init(plan->verdict);
		album_decide(self, plan->target, (const AxisImportAlbumFile *)(gpointer)files->data, files->len, NULL,
			plan->verdict);
		if (plan->verdict->outcome != AXIS_IMPORT_ALBUM_TAKE)
			plan->why = g_strdup(plan->verdict->text);
		else if (!names_free(conn, plan, error))
			return FALSE;
	}
	if (plan->why == NULL) {
		AxisMusicFixOriginals originals;
		g_autofree gchar *of = g_strdup_printf("{%" G_GINT64_FORMAT "}", plan->album_id);

		if (!axis_music_fix_originals_of(conn, of, &originals, error))
			return FALSE;
		plan->originals = originals.files;
		replace_list(plan, files);
		plan->digest = g_strdup(album->replace->stated);
	}
	*plan_out = g_steal_pointer(&plan);
	return TRUE;
}

/* The files that go, each as the library has it on its disk now. */
static void
replace_look_disk(
	AxisMusic         *self,
	AxisMusicReplace  *plan
){
	guint i;

	for (i = 0; plan->why == NULL && i < plan->verdict->tracks->len; i++) {
		const AxisImportUnit *unit = ((const AxisImportAlbumTrack *)g_ptr_array_index(plan->verdict->tracks, i))->unit;
		const AxisImportExisting *old = g_ptr_array_index(unit->existing, 0);
		g_autoptr(GError) local = NULL;
		g_autofree gchar *shown = NULL;

		if (axis_import_look_duplicate(self->import, old, &local))
			continue;
		shown = axis_library_name_display(old->rel_path);
		plan->why = g_error_matches(local, G_IO_ERROR, G_IO_ERROR_NOT_FOUND) ? g_strdup_printf("%s is not where the "
			"library has it. Scan the library, then come back.", shown) : g_strdup_printf("%s cannot be replaced now: "
			"%s", shown, local->message);
		g_clear_pointer(&plan->digest, g_free);
	}
}

gboolean
axis_music_replace_read(
	AxisMusic          *self,
	gint64              import_id,
	AxisMusicReplace  **plan,
	GError            **error
){
	AxisDbConn *conn;
	gboolean ok;

	g_return_val_if_fail(self != NULL && plan != NULL, FALSE);

	*plan = NULL;
	if (self->import == NULL)
		return TRUE;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = replace_read(self, conn, import_id, plan, error);
	axis_db_pool_release(self->pool, conn);
	if (ok && *plan != NULL)
		replace_look_disk(self, *plan);
	return ok;
}

/* The rows of what @plan says, as a person confirmed it. */
static gboolean
replace_record(
	AxisDbConn              *conn,
	const AxisMusicReplace  *plan,
	const gchar             *user,
	GError                 **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *album = int_text(plan->album_id);
	g_autofree gchar *download = int_text(plan->download_id);
	g_autofree gchar *import = int_text(plan->import_id);
	g_autofree gchar *kept = int_text(plan->kept_s);
	g_autofree gchar *id = NULL;
	const gchar *params[14];
	guint i;

	params[0] = album;
	params[1] = download;
	params[2] = import;
	params[3] = plan->digest;
	params[4] = kept;
	params[5] = user;
	/* (One of an import that ended without it.) */
	if (!axis_db_conn_exec(conn, "DELETE FROM music_replace WHERE album_id = $1::bigint AND download_id = $2::bigint", 2,
	        params, NULL, error) ||
	    !axis_db_conn_exec(conn, "INSERT INTO music_replace (album_id, download_id, import_id, digest, retention_s,"
	        " agreed_by) VALUES ($1::bigint, $2::bigint, $3::bigint, $4, $5::bigint, $6) RETURNING id", 6, params, &row,
	        error))
		return FALSE;
	id = g_strdup(axis_db_result_get_text(row, 0, 0));
	for (i = 0; i < plan->verdict->tracks->len; i++) {
		const AxisImportAlbumTrack *take = g_ptr_array_index(plan->verdict->tracks, i);
		const AxisImportUnit *unit = take->unit;
		const AxisImportExisting *old = g_ptr_array_index(unit->existing, 0);
		const Filed *filed = unit->owner_data;
		g_autofree gchar *position = int_text(take->position);
		g_autofree gchar *song = int_text(filed->music_file);
		g_autofree gchar *file = int_text(old->library_file_id);
		g_autofree gchar *inode = int_text(old->inode);
		g_autofree gchar *size = int_text(old->size);
		g_autofree gchar *track = int_text(filed->track);
		g_autofree gchar *recording = int_text(filed->recording);
		g_autofree gchar *release = int_text(filed->release);
		g_autofree gchar *artist_dir = bytes_path_stored(unit->album_artist);
		g_autofree gchar *album_dir = bytes_stored(unit->album_folder);
		g_autofree gchar *disc_dir = unit->album_disc != NULL ? bytes_stored(unit->album_disc) : NULL;
		g_autofree gchar *name = bytes_stored(unit->album_file);

		params[0] = id;
		params[1] = position;
		params[2] = song;
		params[3] = file;
		params[4] = inode;
		params[5] = size;
		params[6] = track;
		params[7] = recording;
		params[8] = release;
		params[9] = artist_dir;
		params[10] = album_dir;
		params[11] = disc_dir;
		params[12] = name;
		params[13] = unit->label;
		if (!axis_db_conn_exec(conn, "INSERT INTO music_replace_file (replace_id, position, music_file_id, file_id, inode,"
		        " size, track_id, recording_id, release_id, artist_dir, album_dir, disc_dir, name, label) VALUES"
		        " ($1::bigint, $2::integer, $3::bigint, $4::bigint, $5::bigint, $6::bigint, $7::bigint, $8::bigint,"
		        " $9::bigint, $10, $11, $12, $13, $14)", 14, params, NULL, error))
			return FALSE;
	}
	return TRUE;
}

static gboolean
replace_refuse(
	GError         **error,
	AxisMusicError   code,
	const gchar     *text
){
	g_set_error_literal(error, AXIS_MUSIC_ERROR, code, text);
	return FALSE;
}

gboolean
axis_music_replacing(
	AxisDbConn          *conn,
	gint64               album_id,
	AxisMusicReplacing  *state,
	GError             **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(album_id);
	const gchar *params[1] = { id };

	*state = AXIS_MUSIC_REPLACING_NOT;
	if (!axis_db_conn_exec(conn, "SELECT count(*), count(*) FILTER (WHERE i.state IN ('waiting', 'running')) FROM music_replace a"
	        " JOIN import i ON i.id = a.import_id AND i.state IN ('waiting', 'running', 'blocked', 'partial')"
	        " WHERE a.album_id = $1::bigint", 1, params, &row, error))
		return FALSE;
	if (row_int(row, 0, 0) > 0)
		*state = row_int(row, 0, 1) > 0 ? AXIS_MUSIC_REPLACING_GOES_ON : AXIS_MUSIC_REPLACING_STANDS;
	return TRUE;
}

/* Whether a person confirmed @digest for the open import @import_id. */
static gboolean
confirmed_already(
	AxisMusic    *self,
	gint64        import_id,
	const gchar  *digest,
	gboolean     *already,
	GError      **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *import = int_text(import_id);
	const gchar *params[2] = { import, digest };

	if (!axis_db_pool_exec(self->pool, "SELECT EXISTS (SELECT 1 FROM music_replace a JOIN import i ON i.id = a.import_id"
	        " AND i.state IN ('waiting', 'running', 'blocked') WHERE a.import_id = $1::bigint AND a.digest = $2)", 2, params,
	        &row, error))
		return FALSE;
	*already = row_bool(row, 0, 0);
	return TRUE;
}

gboolean
axis_music_replace_confirm(
	AxisMusic    *self,
	gint64        import_id,
	const gchar  *digest,
	const gchar  *user,
	GError      **error
){
	g_autoptr(AxisMusicReplace) first = NULL;
	g_autoptr(AxisMusicReplace) plan = NULL;
	g_autoptr(AxisDbResult) grab = NULL;
	g_autoptr(GError) local = NULL;
	g_autofree gchar *grab_id = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *kept = NULL;
	const gchar *params[1];
	AxisDbConn *conn = NULL;
	gboolean writes = FALSE;
	gboolean reopened = FALSE;
	gboolean already = FALSE;
	gboolean ok = FALSE;

	g_return_val_if_fail(self != NULL && digest != NULL, FALSE);

	if (user == NULL || user[0] == '\0')
		return replace_refuse(error, AXIS_MUSIC_ERROR_INVALID, "only a person replaces an album's files");
	/* With the files looked at on their disk, and nothing held. */
	if (!axis_music_replace_read(self, import_id, &first, error))
		return FALSE;
	if (first == NULL && !confirmed_already(self, import_id, digest, &already, error))
		return FALSE;
	if (first == NULL && already)
		return replace_refuse(error, AXIS_MUSIC_ERROR_IN_FLIGHT, "this is confirmed already, and the import does it");
	if (first == NULL)
		return replace_refuse(error, AXIS_MUSIC_ERROR_REFUSED, "this import does not offer to replace an album's files "
			"(any more)");
	if (first->why != NULL)
		return replace_refuse(error, AXIS_MUSIC_ERROR_REFUSED, first->why);
	if (strcmp(first->digest, digest) != 0)
		return replace_refuse(error, AXIS_MUSIC_ERROR_EXPIRED, "what replacing does changed since the page was shown: "
			"read it again");
	/* Again under the album's lock, which a run of Fix tags, one of Rename
	 * albums and an import begin under too. */
	if (!axis_music_moving_begin(self, first->album_id, &conn, error))
		return FALSE;
	if (!axis_db_conn_begin(conn, error) || !axis_music_fix_album_written(conn, first->album_id, &writes, error))
		goto out;
	if (writes) {
		replace_refuse(error, AXIS_MUSIC_ERROR_REFUSED, "Fix tags or Rename albums works on this album's files. Come back "
			"when that is done");
		goto out;
	}
	if (!replace_read(self, conn, import_id, &plan, error))
		goto out;
	if (plan == NULL || plan->why != NULL || strcmp(plan->digest, digest) != 0) {
		replace_refuse(error, plan != NULL && plan->why != NULL ? AXIS_MUSIC_ERROR_REFUSED : AXIS_MUSIC_ERROR_EXPIRED,
			plan != NULL && plan->why != NULL ? plan->why : "what replacing does changed since the page was shown: read "
			"it again");
		goto out;
	}
	if (!replace_record(conn, plan, user, error))
		goto out;
	grab_id = int_text(plan->grab_id);
	params[0] = grab_id;
	if (!axis_db_conn_exec(conn, "UPDATE music_grab SET closed_at = NULL, close_reason = NULL, close_text = NULL"
	        " WHERE id = $1::bigint AND manual AND closed_at IS NOT NULL RETURNING id", 1, params, &grab, &local)) {
		if (g_error_matches(local, AXIS_DB_ERROR, AXIS_DB_ERROR_UNIQUE_VIOLATION))
			replace_refuse(error, AXIS_MUSIC_ERROR_REFUSED, "another download of this album is open. Come back when it is "
				"done");
		else
			g_propagate_error(error, g_steal_pointer(&local));
		goto out;
	}
	kept = axis_music_kept_for(plan->kept_s);
	text = g_strdup_printf("Confirmed: replace the %u files of %s with this download's. The files that go are kept in the "
		"recycle folder for %s.", plan->songs->len, plan->title, kept);
	if (!axis_import_reopen(self->import, conn, import_id, "retry", user, text, &reopened, &local)) {
		import_error(g_steal_pointer(&local), error);
		goto out;
	}
	if (axis_db_result_get_n_rows(grab) == 0 || !reopened) {
		replace_refuse(error, AXIS_MUSIC_ERROR_EXPIRED, "the import changed since the page was shown: read it again");
		goto out;
	}
	ok = axis_music_store_event(conn, plan->album_id, plan->target->title_id, plan->label, "import_action", text, user, 0,
		plan->grab_id, error) && axis_db_conn_commit(conn, error);
	if (ok)
		g_message("music: %s confirmed that import %" G_GINT64_FORMAT " replaces the files of album %" G_GINT64_FORMAT,
			user, import_id, plan->album_id);

out:
	axis_music_moving_end(self, first->album_id, conn);
	return ok;
}

/* What the import's page says of it (AxisImportOwnerInfo.replace_offer). */
static gboolean
replace_offer(
	gpointer                  data,
	gint64                    import_id,
	AxisImportReplaceOffer  **offer,
	GError                  **error
){
	g_autoptr(AxisMusicReplace) plan = NULL;

	*offer = NULL;
	if (!axis_music_replace_read(data, import_id, &plan, error))
		return FALSE;
	if (plan == NULL)
		return TRUE;
	*offer = g_new0(AxisImportReplaceOffer, 1);
	(*offer)->label = g_strdup("Replace this album's files with these");
	if (plan->why != NULL) {
		(*offer)->text = g_strdup_printf("You grabbed this download by hand, and the album has every song. Axis cannot "
			"replace the album's files with these now. %s", plan->why);
	} else {
		(*offer)->href = g_strdup_printf("/music/replace/%" G_GINT64_FORMAT, import_id);
		(*offer)->text = g_strdup_printf("You grabbed this download by hand, and the album has every song. If you prefer "
			"these files, Axis can replace the album's %u files with them. The next page says exactly what goes and "
			"what comes, and asks you first.", plan->songs->len);
	}
	return TRUE;
}

/* I1 of design.md section 13: an import of an album whose files a run of Fix
 * tags writes, or puts back, waits for its end. */
static gboolean
wait_first(
	gpointer                 data,
	AxisDbConn              *conn,
	const AxisImportTarget  *target,
	const gchar            **code,
	gchar                  **text,
	gint64                  *after_s,
	GError                 **error
){
	gboolean writes = FALSE;
	gboolean renames = FALSE;

	(void)data;
	if (!axis_music_fix_album_written(conn, target->owner_id, &writes, error) ||
	    !axis_music_move_in_hand(conn, target->owner_id, &renames, error))
		return FALSE;
	if (!writes)
		return TRUE;
	if (renames) {
		g_autoptr(GPtrArray) parts = NULL;
		g_autofree gchar *where = g_strdup_printf("a.album_id = %" G_GINT64_FORMAT " AND " AXIS_LIBRARY_RENAMES_LEFT,
			target->owner_id);

		if (!axis_library_renames_list(NULL, conn, 0, where, &parts, error))
			return FALSE;
		*code = "music_renaming";
		*after_s = AXIS_MUSIC_FIX_WAIT_S;
		/* (Nothing goes on, and nothing will until a person sees to it.) */
		if (parts->len > 0) {
			const AxisLibraryRename *part = g_ptr_array_index(parts, 0);
			g_autofree gchar *said = axis_library_renames_text(part, 3, FALSE);

			*text = g_strdup_printf("Axis renamed this album's files only in part: %s It imports the download once each file has "
				"one of its two names again. Run %" G_GINT64_FORMAT " under Music, Album names says what is in the way. Axis looks "
				"again in 10 minutes.", said, part->run);
			return TRUE;
		}
		*text = g_strdup("Axis is renaming this album's files. It imports the download after that, and looks again in 10 "
			"minutes.");
		*after_s = AXIS_MUSIC_FIX_WAIT_S;
		return TRUE;
	}
	*code = "music_fix_running";
	*text = g_strdup("Fix tags is writing the tags of this album's songs. Axis imports the download after that, and "
		"looks again in 10 minutes.");
	*after_s = AXIS_MUSIC_FIX_WAIT_S;
	return TRUE;
}

static const AxisImportOwnerInfo owner_info = {
	AXIS_MUSIC_MODULE_ID,
	"album",
	resolve,
	NULL,	/* name_matches: an album's files are matched by album_decide() */
	link_file,
	note_event,
	dismissed,
	NULL,	/* list: a music download is not imported by hand (yet) */
	NULL,	/* match: an album is decided as a whole */
	finished,
	stuck,
	NULL,	/* assign_read, assigned */
	NULL,
	NULL,	/* assign_lock, assign_claimed */
	NULL,
	NULL,	/* dup_list */
	NULL,	/* dup_guard */
	download_deleted,
	NULL,	/* file_link */
	NULL,	/* file_title */
	NULL,	/* search_now */
	NULL,	/* own_folder: the album's folder is the owner's (resolve()) */
	NULL,	/* book_judge */
	block_state,
	album_decide,
	album_tag,
	wait_first,
	replace_offer
};

void
axis_music_set_import(
	AxisMusic  *self,
	AxisImport *import
){
	g_return_if_fail(self != NULL);

	self->import = import;
	if (import != NULL)
		axis_import_add_owner(import, &owner_info, self);
}

/* ── A person's answer ──────────────────────────────────────────── */

/* The codes of a hold (album_decide()): a question "File these songs"
 * answers.  The other blocks of an album's import are not overridden: its
 * download can only be refused. */
static const gchar *const hold_codes[] = { "music_part", "music_near", "music_tags_say_other", "music_far",
	"music_folder_songs", "music_folder_either", "music_folder_own", NULL };

void
axis_music_hold_hows(
	const gchar  *code,
	const gchar **first,
	const gchar **second
){
	*first = NULL;
	*second = NULL;
	if (g_strcmp0(code, "music_folder_songs") == 0) {
		*first = "beside";
	} else if (g_strcmp0(code, "music_folder_either") == 0) {
		*first = "beside";
		*second = "own";
	} else if (g_strcmp0(code, "music_folder_own") == 0) {
		*first = "own";
	}
}

gboolean
axis_music_hold_answerable(const gchar *code)
{
	return code != NULL && g_strv_contains(hold_codes, code);
}

gboolean
axis_music_album_held(const AxisAlbumFacts *facts)
{
	return facts != NULL && facts->grab_id != 0 && facts->grab_completed && facts->import_id > 0 &&
		g_strcmp0(facts->import_state, "blocked") == 0;
}

/* The album's hold @import_id, or an error that says why it is not. */
static gboolean
held_import(
	AxisMusic        *self,
	gint64            album_id,
	gint64            import_id,
	AxisAlbumFacts  **facts,
	GError          **error
){
	*facts = NULL;
	if (!axis_music_get(self, album_id, facts, error))
		return FALSE;
	if (*facts == NULL) {
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND, "there is no such album in Music");
		return FALSE;
	}
	if (!axis_music_album_held(*facts) || (*facts)->import_id != import_id) {
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED, "that download of the album does not "
			"wait for you any more");
		return FALSE;
	}
	return TRUE;
}

/* Whether this Axis runs imports. */
static gboolean
imports_run(
	AxisMusic  *self,
	GError    **error
){
	if (self->import != NULL)
		return TRUE;
	g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_UNUSABLE, "imports do not run in this Axis");
	return FALSE;
}

/* An error of axis_import_act() as the Music module's. */
static void
import_error(
	GError  *local,
	GError **error
){
	if (local->domain != AXIS_IMPORT_ERROR) {
		g_propagate_error(error, local);
		return;
	}
	g_set_error(error, AXIS_MUSIC_ERROR, local->code == AXIS_IMPORT_ERROR_NOT_FOUND ? AXIS_MUSIC_ERROR_NOT_FOUND :
		local->code == AXIS_IMPORT_ERROR_IN_HAND ? AXIS_MUSIC_ERROR_IN_FLIGHT :
		local->code == AXIS_IMPORT_ERROR_CHANGED ? AXIS_MUSIC_ERROR_EXPIRED : AXIS_MUSIC_ERROR_REFUSED, "%s",
		local->code == AXIS_IMPORT_ERROR_CHANGED ? "the download's question changed since the page was shown: read "
		"it again" : local->message);
	g_error_free(local);
}

gboolean
axis_music_file_held(
	AxisMusic    *self,
	gint64        album_id,
	gint64        import_id,
	const gchar  *question,
	const gchar  *how,
	const gchar  *user,
	GError      **error
){
	g_autoptr(AxisAlbumFacts) facts = NULL;
	const gchar *first = NULL;
	const gchar *second = NULL;
	GError *local = NULL;

	if (!held_import(self, album_id, import_id, &facts, error))
		return FALSE;
	if (!axis_music_hold_answerable(facts->import_reason)) {
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED, "Axis cannot file this download as it "
			"is: retry its import once what it says is put right, or refuse it");
		return FALSE;
	}
	if (question == NULL || question[0] == '\0') {
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_INVALID, "the question answered is not named");
		return FALSE;
	}
	/* (Looked at here as the album reads now, and again by the import under
	 * the row's lock.) */
	{
		g_autofree gchar *now = axis_import_question_token(facts->import_reason, facts->import_text);

		if (strcmp(now, question) != 0) {
			g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXPIRED, "the download's question changed "
				"since the page was shown: read it again");
			return FALSE;
		}
	}
	axis_music_hold_hows(facts->import_reason, &first, &second);
	if ((first != NULL || how != NULL) && (how == NULL || (g_strcmp0(how, first) != 0 && g_strcmp0(how, second) != 0))) {
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED, "that is not one of the answers the "
			"download's question offers");
		return FALSE;
	}
	if (!imports_run(self, error))
		return FALSE;
	/* (Stage 4.)  The answer, with the question it answers as the import
	 * builds it (without the words that say it is asked again), for the
	 * import to file so while that is the question. */
	if (how != NULL) {
		g_autoptr(AxisDbResult) row = NULL;
		g_autofree gchar *album = g_strdup_printf("%" G_GINT64_FORMAT, album_id);
		g_autofree gchar *import = g_strdup_printf("%" G_GINT64_FORMAT, import_id);
		const gchar *text = facts->import_text != NULL ? facts->import_text : "";
		g_autofree gchar *token = NULL;
		const gchar *params[5];

		if (g_str_has_prefix(text, AXIS_MUSIC_ASKED_AGAIN))
			text += strlen(AXIS_MUSIC_ASKED_AGAIN);
		token = axis_import_question_token(facts->import_reason, text);
		params[0] = import;
		if (!axis_db_pool_exec(self->pool, "SELECT download_id FROM import WHERE id = $1::bigint AND download_id IS NOT"
		        " NULL", 1, params, &row, error))
			return FALSE;
		if (axis_db_result_get_n_rows(row) == 0) {
			g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED, "this import has no download to "
				"file beside your songs");
			return FALSE;
		}
		params[0] = album;
		params[1] = axis_db_result_get_text(row, 0, 0);
		params[2] = how;
		params[3] = token;
		params[4] = user;
		if (!axis_db_pool_exec(self->pool, "INSERT INTO music_beside (album_id, download_id, how, question, agreed_by)"
		        " VALUES ($1::bigint, $2::bigint, $3, $4, $5) ON CONFLICT (album_id, download_id) DO UPDATE"
		        " SET how = EXCLUDED.how, question = EXCLUDED.question, agreed_by = EXCLUDED.agreed_by, agreed_at = now()",
		        5, params, NULL, error))
			return FALSE;
	}
	if (axis_import_act_on_question(self->import, import_id, AXIS_IMPORT_ACT_ANYWAY, question, user, &local))
		return TRUE;
	import_error(local, error);
	return FALSE;
}

gboolean
axis_music_retry_held(
	AxisMusic    *self,
	gint64        album_id,
	gint64        import_id,
	const gchar  *user,
	GError      **error
){
	g_autoptr(AxisAlbumFacts) facts = NULL;
	GError *local = NULL;

	if (!held_import(self, album_id, import_id, &facts, error) || !imports_run(self, error))
		return FALSE;
	if (axis_import_act(self->import, import_id, AXIS_IMPORT_ACT_RETRY, -1, 0, user, NULL, &local))
		return TRUE;
	import_error(local, error);
	return FALSE;
}

/* ── The follow-up's part ───────────────────────────────────────── */

gboolean
axis_music_request_imports(
	AxisMusic                *self,
	AxisAcquireFollowReport  *report,
	GError                  **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(AxisDbResult) gone = NULL;
	AxisDbConn *conn;
	gboolean ok = TRUE;
	guint i;

	if (self->import == NULL)
		return TRUE;
	if (!axis_db_pool_exec(self->pool, "SELECT g.download_id FROM music_grab g JOIN download d ON d.id = g.download_id"
	        " WHERE g.closed_at IS NULL AND g.completed_at IS NOT NULL AND d.state = 'completed' ORDER BY g.id LIMIT 200",
	        0, NULL, &rows, error))
		return FALSE;
	/* (Task 3.15.)  A completed grab whose download its client no longer
	 * has, and that no import was opened for: nothing will import it.  An
	 * import opened for it ends as its files say (files_gone), which the
	 * acquisition layer's follow-up closes the grab for. */
	if (!axis_db_pool_exec(self->pool, "SELECT g.id, g.album_id, d.state FROM music_grab g"
	        " JOIN download d ON d.id = g.download_id WHERE g.closed_at IS NULL AND g.completed_at IS NOT NULL"
	        " AND d.state IN ('gone', 'removed')"
	        " AND NOT EXISTS (SELECT 1 FROM import i WHERE i.download_id = d.id) ORDER BY g.id LIMIT 200", 0, NULL, &gone,
	        error))
		return FALSE;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_import_requeue_due(self->import, conn, NULL, error);
	for (i = 0; ok && i < axis_db_result_get_n_rows(rows); i++) {
		gboolean created = FALSE;

		ok = axis_import_request(self->import, conn, AXIS_MUSIC_MODULE_ID, row_int(rows, i, 0), NULL, &created, error);
		if (ok && created && report != NULL)
			report->imports++;
	}
	for (i = 0; ok && i < axis_db_result_get_n_rows(gone); i++) {
		g_autoptr(AxisDbResult) closed = NULL;
		g_autofree gchar *grab = int_text(row_int(gone, i, 0));
		const gchar *state = axis_db_result_get_text(gone, i, 2);
		const gchar *text = g_strcmp0(state, "removed") == 0 ? "The download was removed at its client before it "
			"was imported; the album is wanted again." : "The download client no longer has the download, which was "
			"not imported; the album is wanted again.";
		const gchar *params[3];
		gint64 album_id = row_int(gone, i, 1);

		params[0] = grab;
		params[1] = g_strcmp0(state, "removed") == 0 ? "removed" : "gone";
		params[2] = text;
		ok = axis_db_conn_begin(conn, error);
		if (ok)
			ok = axis_db_conn_exec(conn, "UPDATE music_grab SET closed_at = now(), close_reason = $2,"
			        " close_text = $3 WHERE id = $1::bigint AND closed_at IS NULL RETURNING id", 3, params, &closed, error);
		if (ok && axis_db_result_get_n_rows(closed) > 0) {
			g_autoptr(AxisDbResult) album = NULL;
			g_autofree gchar *album_text = int_text(album_id);
			const gchar *one[1];

			one[0] = album_text;
			ok = axis_db_conn_exec(conn, "SELECT a.title_id, a.get_missing FROM music_album a WHERE a.id = $1::bigint",
				1, one, &album, error);
			if (ok && axis_db_result_get_n_rows(album) > 0) {
				gint64 title_id = row_int(album, 0, 0);
				g_autofree gchar *label = axis_music_label_of(conn, title_id, error);

				ok = label != NULL && axis_music_store_event(conn, album_id, title_id, label, "abandoned", text, NULL, 0,
					row_int(gone, i, 0), error);
				if (ok && row_bool(album, 0, 1))
					ok = axis_music_store_enqueue_search(conn, album_id, "retry", NULL, NULL, error);
			}
		}
		if (ok)
			ok = axis_db_conn_commit(conn, error);
		else
			axis_db_conn_rollback(conn, NULL);
	}
	/* A blocked import of an album's download whose every grab is closed
	 * (its download gone, given up, or left by a stage before this one):
	 * nothing waits for it, and while it is open no later import of the
	 * album can begin (one import of an album at a time: set_owner() of
	 * src/import/).  It ends dismissed, its files placed staying, as a
	 * person's Dismiss ends one, unless a run places it now or a file of it
	 * is half placed (a temporary name, a file moved and not yet in the
	 * index), which stays for a person on the Imports page. */
	if (ok) {
		ok = axis_db_conn_exec(conn, "UPDATE import i SET state = 'dismissed', finished_at = now(), updated_at = now(),"
			" reason = 'grab_closed', reason_text = left('Its grab was closed (' || coalesce((SELECT"
			"  rtrim(g.close_text, '.') FROM music_grab g WHERE g.download_id = i.download_id ORDER BY g.id DESC LIMIT 1),"
			"  'the download is done with')"
			"  || '), so nothing waits for this import any more; what it filed stays in the library, the download"
			" was left with its client, and its release is not put on the blocklist.', 2000), blockers = '[]',"
			" retry_after = NULL"
			" WHERE i.module = '" AXIS_MUSIC_MODULE_ID "' AND i.state = 'blocked' AND i.download_id IS NOT NULL"
			" AND EXISTS (SELECT 1 FROM music_grab g WHERE g.download_id = i.download_id)"
			" AND NOT EXISTS (SELECT 1 FROM music_grab g WHERE g.download_id = i.download_id AND g.closed_at IS NULL)"
			" AND NOT EXISTS (SELECT 1 FROM import_file f WHERE f.import_id = i.id AND f.library_file_id IS NULL"
			"  AND (f.step IS NOT NULL OR f.source_state IS NOT NULL))"
			" AND NOT EXISTS (SELECT 1 FROM job j WHERE j.dedupe_key = '" AXIS_IMPORT_KEY_PREFIX "' || i.id::text"
			"  AND j.state = 'running')", 0, NULL, NULL, error);
	}
	axis_db_pool_release(self->pool, conn);
	return ok;
}
