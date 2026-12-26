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
#include "modules/music/axis-music-words.h"

#include <string.h>

#include "acquire/axis-acquire.h"
#include "library/axis-library-hand.h"
#include "library/axis-library-name.h"
#include "release/axis-release-music.h"

/* ── What resolve() gathers ─────────────────────────────────────── */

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
	GHashTable      *had;	/* recording ids (gint64*) */
	GArray          *counted_songs;	/* gint64: the counted release's recordings */
	AxisMusicFormat  formats[AXIS_MUSIC_MAX_FORMATS];
	guint            n_formats;
	AxisMusicSource  source;
	/* The album's folder as the library index has it (load_unknown()):
	 * how many audio files are in it that Axis did not file (no music_file
	 * row), and the folder in words ("Artist/Album", nullable).  (Stage
	 * 4.)  The first such folder of a person's, stored ("Rock/Bo
	 * Sample/Copperfen Nights", nullable), which "File these songs beside
	 * them" files into, and what its songs are (PersonFile), so that a
	 * song it has is not filed a second time. */
	guint            unknown_songs;
	gchar           *unknown_folder;
	gchar           *person_path;
	GPtrArray       *person_files;
	/* The artist's folder is named after the artist (not a genre's or a
	 * letter's): finished() records it for the artist. */
	gboolean         artist_dir_fits;
	/* Set by the decision that took files: the release matched, and the
	 * folders' names (bytes). */
	gint64           matched;
	gchar           *filed_artist;
	gchar           *filed_album;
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
} Filed;

/* (Stage 4.)  An audio file of a person's own folder of the album: what
 * recognition read of it, else what its name says. */
typedef struct
{
	gchar  *name;
	gchar  *title;
	gchar  *artist;
	gchar  *recording_id;
	gint64  length_ms;
	gint    number;
	gint    disc;
} PersonFile;

static void
person_file_free(PersonFile *file)
{
	g_free(file->name);
	g_free(file->title);
	g_free(file->artist);
	g_free(file->recording_id);
	g_free(file);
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
	g_free(album->unknown_folder);
	g_free(album->person_path);
	g_clear_pointer(&album->person_files, g_ptr_array_unref);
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
	if (album->releases->len == 0)
		return TRUE;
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
		if (!axis_db_conn_exec(conn, "SELECT folder FROM music_artist_folder WHERE artist_id = $1::bigint"
		        " AND root_id = $2::bigint", 2, params, &rows, error))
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

/*
 * (Stage 4.)  The person's folder at @path (stored) is the one "File these
 * songs beside them" files into: what its audio files that are no album's
 * are, as recognition read them (music_disk_file) or else as their names
 * say, so that the decision skips each song the folder has.
 */
static gboolean
load_person(
	AxisDbConn   *conn,
	Album        *album,
	const gchar  *path,
	GError      **error
){
	g_autoptr(AxisDbResult) files = NULL;
	g_autofree gchar *root = int_text(album->root_id);
	const gchar *params[2];
	guint i;

	if (album->person_path != NULL || path == NULL)
		return TRUE;
	album->person_path = g_strdup(path);
	album->person_files = g_ptr_array_new_with_free_func((GDestroyNotify)person_file_free);
	params[0] = root;
	params[1] = path;
	if (!axis_db_conn_exec(conn, "SELECT f.base_name, m.title, m.artist, m.recording_id, coalesce(m.duration_ms, -1),"
	        " coalesce(m.track, 0), coalesce(m.disc, 0) FROM library_dir d JOIN library_file f"
	        " ON f.root_id = d.root_id AND f.dir_hash = d.path_hash"
	        " LEFT JOIN music_disk_file m ON m.file_id = f.id AND m.ok AND m.size = f.size AND m.inode = f.inode"
	        " WHERE d.root_id = $1::bigint AND (d.path = $2 OR left(d.path, length($2) + 1) = $2 || '/')"
	        " AND f.state = 'present' AND NOT EXISTS (SELECT 1 FROM music_file mf WHERE mf.file_id = f.id)"
	        " ORDER BY f.rel_path LIMIT 1000", 2, params, &files, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(files); i++) {
		const gchar *base = axis_db_result_get_text(files, i, 0);
		g_autofree gchar *name = base != NULL ? axis_library_name_display(base) : NULL;
		PersonFile *file;
		gint number = 0;
		gint disc = 0;
		gchar *title = NULL;

		if (base == NULL || name == NULL || !axis_import_audio_extension(base, strlen(base)))
			continue;
		file = g_new0(PersonFile, 1);
		file->name = g_steal_pointer(&name);
		file->artist = g_strdup(axis_db_result_get_text(files, i, 2));
		axis_music_name_facts(file->name, file->artist, &number, &disc, &title);
		file->title = axis_db_result_is_null(files, i, 1) ? title : g_strdup(axis_db_result_get_text(files, i, 1));
		if (file->title != title)
			g_free(title);
		file->recording_id = g_strdup(axis_db_result_get_text(files, i, 3));
		file->length_ms = row_int(files, i, 4);
		file->number = row_int(files, i, 5) > 0 ? (gint)row_int(files, i, 5) : number;
		file->disc = row_int(files, i, 6) > 0 ? (gint)row_int(files, i, 6) : disc;
		g_ptr_array_add(album->person_files, file);
	}
	return TRUE;
}

/*
 * The album's folder as the library index has it, and the audio files in it
 * (and in the folders below it, a disc's) that Axis did not file: no
 * music_file row names them.  The folder is the one the decision files into
 * (its own, else the names Axis gives, in the artist's folder), found in
 * any letters and Unicode form.  Until Axis recognises a collection it is
 * brought (a later stage), such a folder is a person's own copy of the
 * album, and the import asks before it files anything beside it
 * (album_decide(), "music_folder_songs").  An empty folder, or one with
 * only other files, is filed into as before.
 */
static gboolean
load_unknown(
	AxisDbConn   *conn,
	Album        *album,
	GError      **error
){
	g_autoptr(AxisDbResult) artists = NULL;
	g_autoptr(AxisDbResult) albums = NULL;
	g_autoptr(GString) ids = g_string_new("{");
	g_autofree gchar *root = int_text(album->root_id);
	g_autofree gchar *artist_dir = album->artist_dir != NULL ? g_strdup(album->artist_dir) :
		axis_music_name_artist(album->artist, album->various);
	g_autofree gchar *album_dir = album->album_dir != NULL ? g_strdup(album->album_dir) :
		axis_music_name_album(album->naming, artist_dir, album->year, album->title);
	g_autofree gchar *artist_stored = NULL;
	const gchar *params[2];
	guint found = 0;
	guint i;

	if (album->root_id <= 0 || artist_dir == NULL || album_dir == NULL)
		return TRUE;
	artist_stored = bytes_path_stored(artist_dir);
	params[0] = root;
	params[1] = artist_stored;
	/* (library_dir.name is of the C collation, whose lower() is ASCII's only:
	 * a name with other letters is read and compared here.  An artist's
	 * folder below another, "Rock/Bo Sample", is the one at that path.) */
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
	if (found == 0)
		return TRUE;
	params[0] = ids->str;
	if (!axis_db_conn_exec(conn, "SELECT d.name, d.path FROM library_dir d WHERE d.parent_id = ANY ($1::bigint[])"
	        " ORDER BY d.id LIMIT 5000", 1, params, &albums, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(albums); i++) {
		g_autoptr(AxisDbResult) files = NULL;
		g_autofree gchar *name = stored_bytes(axis_db_result_get_text(albums, i, 0));
		const gchar *path = axis_db_result_get_text(albums, i, 1);
		guint unknown = 0;
		guint f;

		if (name == NULL || path == NULL || !same_folded(name, album_dir))
			continue;
		params[0] = root;
		params[1] = path;
		if (!axis_db_conn_exec(conn, "SELECT f.base_name FROM library_dir d JOIN library_file f"
		        " ON f.root_id = d.root_id AND f.dir_hash = d.path_hash"
		        " WHERE d.root_id = $1::bigint AND (d.path = $2 OR left(d.path, length($2) + 1) = $2 || '/')"
		        " AND f.state = 'present' AND NOT EXISTS (SELECT 1 FROM music_file m WHERE m.file_id = f.id)"
		        " LIMIT 5000", 2, params, &files, error))
			return FALSE;
		for (f = 0; f < axis_db_result_get_n_rows(files); f++) {
			const gchar *base = axis_db_result_get_text(files, f, 0);

			if (base != NULL && axis_import_audio_extension(base, strlen(base)))
				unknown++;
		}
		if (unknown > 0 && album->unknown_folder == NULL)
			album->unknown_folder = axis_library_name_display(path);
		if (unknown > 0 && !load_person(conn, album, path, error))
			return FALSE;
		album->unknown_songs += unknown;
	}
	return TRUE;
}

/*
 * (Stage 4.)  The folders of the album's Music folder that recognition
 * (axis-music-identify.c) found and did not link to the album, whose files
 * name it whatever the folders are named: one that waits for a person with
 * the album among its answers or as the album its tracks fit, one whose
 * tags name its release group, and one whose tags or names give both its
 * title and its artist (whole names: "Sample" is not "Bo Sample").  Their
 * audio files that are no album's are a person's own copy, as
 * load_unknown()'s are, and the import asks before it files anything
 * (album_decide(), "music_folder_songs").  A folder recognized for sure as
 * another album is not this album's, nor one a person said is none of the
 * albums Axis asked about, nor one the index lost.
 */
static gboolean
load_recognized(
	AxisDbConn   *conn,
	Album        *album,
	GError      **error
){
	g_autoptr(AxisDbResult) units = NULL;
	g_autofree gchar *root = int_text(album->root_id);
	g_autofree gchar *title = int_text(album->title_id);
	const gchar *params[3];
	guint i;

	if (album->root_id <= 0)
		return TRUE;
	params[0] = root;
	params[1] = title;
	params[2] = album->group_mbid;
	if (!axis_db_conn_exec(conn, "SELECT u.id, u.shown, u.read_album, u.read_artist,"
	        " $2::bigint = ANY (u.candidates) OR u.title_id = $2::bigint"
	        " OR u.answer_title_id = $2::bigint OR u.read_group_id = $3, u.name_album, u.name_artist, u.path"
	        " FROM music_disk_unit u WHERE u.root_id = $1::bigint AND u.kind = 'album' AND u.state <> 'sure'"
	        " AND u.code IS DISTINCT FROM 'none_of_these' AND u.gone_at IS NULL"
	        " ORDER BY u.id LIMIT 20000", 3, params, &units, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(units); i++) {
		g_autoptr(AxisDbResult) files = NULL;
		g_autofree gchar *unit = NULL;
		const gchar *read_album = axis_db_result_get_text(units, i, 2);
		const gchar *read_artist = axis_db_result_get_text(units, i, 3);
		const gchar *name_album = axis_db_result_get_text(units, i, 5);
		const gchar *name_artist = axis_db_result_get_text(units, i, 6);
		gboolean names = FALSE;
		gint64 unknown = 0;

		if (album->title != NULL && album->artist != NULL && read_album != NULL && read_artist != NULL &&
		    axis_music_titles_same(read_album, album->title) && axis_music_artists_same(read_artist, album->artist))
			names = TRUE;
		if (!names && album->title != NULL && album->artist != NULL && name_album != NULL && name_artist != NULL &&
		    axis_music_titles_same(name_album, album->title) && axis_music_artists_same(name_artist, album->artist))
			names = TRUE;
		if (!row_bool(units, i, 4) && !names)
			continue;
		unit = int_text(row_int(units, i, 0));
		params[0] = unit;
		if (!axis_db_conn_exec(conn, "SELECT count(*) FROM music_disk_unit u JOIN library_file f"
		        " ON f.id = ANY (u.file_ids) AND f.state = 'present' WHERE u.id = $1::bigint"
		        " AND NOT EXISTS (SELECT 1 FROM music_file m WHERE m.file_id = f.id)", 1, params, &files, error))
			return FALSE;
		unknown = row_int(files, 0, 0);
		if (unknown <= 0)
			continue;
		if (album->unknown_folder == NULL)
			album->unknown_folder = g_strdup(axis_db_result_get_text(units, i, 1));
		if (!load_person(conn, album, axis_db_result_get_text(units, i, 7), error))
			return FALSE;
		album->unknown_songs += (guint)MIN(unknown, (gint64)G_MAXUINT / 2);
	}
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

static gboolean
resolve(
	gpointer            data,
	AxisDbConn         *conn,
	gint64              download_id,
	gint64              owner_id,
	AxisImportTarget  **target_out,
	gchar             **problem,
	GError            **error
){
	AxisMusic *self = data;
	g_autoptr(AxisDbResult) grab = NULL;
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(AxisDbResult) had = NULL;
	g_autoptr(AxisImportTarget) target = NULL;
	g_autofree gchar *download = int_text(download_id);
	g_autofree gchar *album_text = NULL;
	const gchar *params[3];
	Album *album;
	gint64 album_id = owner_id;
	guint i;

	*target_out = NULL;
	*problem = NULL;
	target = axis_import_target_new();
	if (download_id > 0) {
		params[0] = download;
		if (!axis_db_conn_exec(conn, "SELECT g.id, g.album_id, g.release_name, g.set_aside IS NOT NULL, g.bound,"
		        " g.grabbed_by FROM music_grab g WHERE g.download_id = $1::bigint"
		        " ORDER BY g.closed_at IS NULL DESC, g.id DESC LIMIT 1", 1, params, &grab, error))
			return FALSE;
		if (axis_db_result_get_n_rows(grab) > 0 && (owner_id <= 0 || owner_id == row_int(grab, 0, 1))) {
			album_id = row_int(grab, 0, 1);
			target->grab_id = row_int(grab, 0, 0);
			target->grab_release = g_strdup(axis_db_result_get_text(grab, 0, 2));
			target->grab_set_aside = row_bool(grab, 0, 3);
			target->grab_bound = target->grab_set_aside && row_bool(grab, 0, 4);
			target->grab_by = g_strdup(axis_db_result_get_text(grab, 0, 5));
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
	album->source = AXIS_MUSIC_SOURCE_NONE;
	if (target->grab_release != NULL) {
		g_autoptr(AxisReleaseMusic) name = axis_release_music_parse(target->grab_release);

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
	if (!load_releases(conn, album, error) ||
	    !load_folders(conn, album, axis_db_result_get_text(row, 0, 6), error) ||
	    !load_unknown(conn, album, error) || !load_recognized(conn, album, error))
		return FALSE;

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
	*target_out = g_steal_pointer(&target);
	return TRUE;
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
	gint64 kbps = media->audio_bitrate_total > 0 ? media->audio_bitrate_total / 1000 : 0;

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
		return kbps >= 310 ? AXIS_MUSIC_FORMAT_MP3_320 : kbps >= 220 ? AXIS_MUSIC_FORMAT_MP3_V0 : AXIS_MUSIC_FORMAT_MP3;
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

/* A disc's number in a folder's name ("CD2", "Disc 2", "disk 02"), or 0. */
static gint
disc_of_dir(const gchar *dir)
{
	const gchar *last = dir != NULL ? strrchr(dir, '/') : NULL;
	g_autofree gchar *lower = NULL;
	const gchar *p;

	last = last != NULL ? last + 1 : dir;
	if (last == NULL || last[0] == '\0')
		return 0;
	lower = g_ascii_strdown(last, -1);
	p = lower;
	if (g_str_has_prefix(p, "cd"))
		p += 2;
	else if (g_str_has_prefix(p, "disc") || g_str_has_prefix(p, "disk"))
		p += 4;
	else
		return 0;
	while (*p == ' ' || *p == '-' || *p == '_' || *p == '.')
		p++;
	if (!g_ascii_isdigit(*p))
		return 0;
	{
		gint64 n = g_ascii_strtoll(p, NULL, 10);

		return n >= 1 && n <= 99 ? (gint)n : 0;
	}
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
	return g_hash_table_contains(album->had, &recording);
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
	facts->disc = tags != NULL && tags->disc > 0 ? tags->disc : disc > 0 ? disc : disc_of_dir(file->dir);
	facts->title = tags != NULL && tags->title != NULL ? tags->title : title;
	facts->artist = tags != NULL ? tags->artist : NULL;
	facts->recording_id = tags != NULL ? tags->recording_id : NULL;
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
	gdouble bits = 0;
	gdouble ms = 0;
	gint depth = 0;
	gint kbps = 0;
	gint lowest = 0;
	gboolean any = FALSE;
	guint i;

	*words = NULL;
	for (i = 0; i < audio->len; i++) {
		const AxisMediaInfo *media = files[g_array_index(audio, guint, i)].media;

		depth = MAX(depth, media->audio_bit_depth);
		if (media->audio_bitrate_total > 0 && media->duration_ms > 0) {
			bits += (gdouble)media->audio_bitrate_total * (gdouble)media->duration_ms;
			ms += (gdouble)media->duration_ms;
		}
	}
	kbps = ms > 0 ? (gint)(bits / ms / 1000.0 + 0.5) : 0;
	for (i = 0; i < album->n_formats; i++) {
		AxisMusicFormat format = album->formats[i];
		gint floor_kbps = 0;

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
		axis_music_format_rates(format, 0, &floor_kbps, NULL);
		if (kbps >= floor_kbps)
			return TRUE;
		lowest = lowest == 0 ? floor_kbps : MIN(lowest, floor_kbps);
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
 * (Stage 4.)  The tracks of @release that the person's folder has a file
 * of (Album.person_files): each file matched to a track as recognition
 * matches them, and taken when it is that song by its recording id, its
 * title, or its length with a near distance.  Their indexes (guint) into
 * @release's tracks in @skip, and their titles in @names.
 */
static void
person_skips(
	const Album    *album,
	const Release  *release,
	GHashTable     *skip,
	GPtrArray      *names
){
	g_autofree AxisMusicFileFacts *facts = NULL;
	g_autofree AxisMusicTrackFacts *tracks = NULL;
	AxisMusicFolderFacts folder;
	AxisMusicReleaseFacts rf;
	AxisMusicAssignment fit;
	guint n;
	guint i;

	if (album->person_files == NULL || album->person_files->len == 0 || release->tracks->len == 0 ||
	    release->tracks->len > AXIS_MUSIC_ASSIGN_MAX_TRACKS)
		return;
	n = MIN(album->person_files->len, AXIS_MUSIC_ASSIGN_MAX_FILES);
	facts = g_new0(AxisMusicFileFacts, n);
	for (i = 0; i < n; i++) {
		const PersonFile *file = g_ptr_array_index(album->person_files, i);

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
	if (!axis_music_assign(&folder, facts, n, &rf, axis_music_grace_ms(AXIS_MUSIC_SOURCE_NONE), &fit))
		return;
	for (i = 0; i < n; i++) {
		const AxisMusicPair *pair = &fit.pairs[i];
		const Track *t;
		gboolean same;

		if (pair->track < 0)
			continue;
		t = &g_array_index(release->tracks, Track, pair->track);
		same = (facts[i].recording_id != NULL && t->recording_mbid != NULL &&
			g_ascii_strcasecmp(facts[i].recording_id, t->recording_mbid) == 0) || pair->title_fits ||
			(pair->length_fits && facts[i].length_ms > 0 && t->length_ms > 0 &&
			 pair->distance < AXIS_MUSIC_TRACK_DISTANCE_MAX);
		if (!same || g_hash_table_contains(skip, GUINT_TO_POINTER((guint)pair->track + 1)))
			continue;
		g_hash_table_add(skip, GUINT_TO_POINTER((guint)pair->track + 1));
		g_ptr_array_add(names, t->title != NULL ? t->title : "a song");
	}
	axis_music_assignment_clear(&fit);
}

/* "Copperfen Nights, Lantern Weather and 3 more". */
static gchar *
names_said(GPtrArray *names)
{
	GString *out = g_string_new(NULL);
	guint i;

	for (i = 0; i < names->len && i < 5; i++) {
		if (i > 0)
			g_string_append(out, i + 1 == names->len ? " and " : ", ");
		g_string_append(out, g_ptr_array_index(names, i));
	}
	if (names->len > 5)
		g_string_append_printf(out, " and %u more", names->len - 5);
	return g_string_free(out, FALSE);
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

	(void)data;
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

		if (!profile_takes(album, files, audio, family, &words)) {
			refuse(verdict, "Its files are %s, which the format profile %s does not take.", words,
				album->profile != NULL ? album->profile : "of the album");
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
		hold(verdict, "music_no_release", g_strdup("The album's releases are not known yet, so its files cannot be "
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
		if (album->chosen == 0 && album->releases->len > AXIS_MUSIC_ASSIGN_MAX_CANDIDATES &&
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
			if (target->grab_set_aside) {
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
		    !overridden(overrides, "music_near") && !overridden(overrides, "music_far")) {
			const AxisImportAlbumFile *worst = best.worst_file >= 0 ?
				&files[g_array_index(audio, guint, best.worst_file)] : NULL;

			hold(verdict, "music_near", g_strdup_printf("%u of its tracks fit %s only in part (by length and not by "
				"title, or the other way)%s%s. File these songs if they are its, or refuse this download.", MAX(bad, 1),
				album->title, worst != NULL ? "; the farthest is " : "", worst != NULL ? worst->name : ""));
			axis_music_assignment_clear(&best);
			return;
		}
	}

	/* Taken: every file of a song the album lacks, at its names.  Beside a
	 * person's own songs (stage 4): into their folder, wherever it is, and
	 * never a song that folder has. */
	{
		g_autofree gchar *artist_dir = album->artist_dir != NULL ? g_strdup(album->artist_dir) :
			axis_music_name_artist(album->artist, album->various);
		g_autofree gchar *album_dir = album->album_dir != NULL ? g_strdup(album->album_dir) :
			axis_music_name_album(album->naming, artist_dir, album->year, album->title);
		g_autofree gchar *words = release_words(best_release);
		g_autoptr(GHashTable) taking = g_hash_table_new(g_int64_hash, g_int64_equal);
		g_autoptr(GHashTable) skip = g_hash_table_new(g_direct_hash, g_direct_equal);
		g_autoptr(GPtrArray) skipped = g_ptr_array_new();
		g_autofree gchar *beside = NULL;
		gint64 widest = 0;
		gboolean lengths = TRUE;

		if (album->unknown_songs > 0) {
			g_autofree gchar *path = stored_path_bytes(album->person_path);
			const gchar *slash = path != NULL ? strrchr(path, '/') : NULL;

			person_skips(album, best_release, skip, skipped);
			if (slash != NULL && slash != path && slash[1] != '\0') {
				g_free(artist_dir);
				g_free(album_dir);
				artist_dir = g_strndup(path, (gsize)(slash - path));
				album_dir = g_strdup(slash + 1);
				album->artist_dir_fits = album->artist != NULL &&
					axis_music_artists_same(last_name(artist_dir), album->artist);
				beside = g_strdup(path);
			}
		}

		for (i = 0; i < audio->len; i++) {
			const AxisImportAlbumFile *file = &files[g_array_index(audio, guint, i)];
			const AxisMusicPair *pair = &best.pairs[i];
			const Track *t;
			g_autofree gchar *ext = NULL;
			g_autofree gchar *path = NULL;
			g_autofree gchar *disc = NULL;
			AxisImportAlbumTrack *take;
			Filed *filed;
			gchar *slash;

			if (pair->track < 0)
				continue;
			t = &g_array_index(best_release->tracks, Track, pair->track);
			if (file->media->duration_ms > 0 && t->length_ms > 0)
				widest = MAX(widest, ABS(file->media->duration_ms - t->length_ms));
			else
				lengths = FALSE;
			if (song_had(album, t->recording) || g_hash_table_contains(taking, &t->recording) ||
			    g_hash_table_contains(skip, GUINT_TO_POINTER((guint)pair->track + 1))) {
				verdict->left++;
				continue;
			}
			g_hash_table_add(taking, (gpointer)&t->recording);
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
			filed = g_new0(Filed, 1);
			filed->track = t->id;
			filed->recording = t->recording;
			filed->release = best_release->id;
			filed->format = g_strdup(axis_music_format_name(format_of_file(file->media)));
			filed->codec = g_strdup(file->media->audio_codec);
			filed->lossless = file->media->audio_lossless;
			filed->bit_depth = file->media->audio_bit_depth;
			filed->sample_rate = file->media->audio_sample_rate;
			filed->bitrate = file->media->audio_bitrate_total;
			filed->length_ms = file->media->duration_ms;
			take->unit->owner_data = filed;
			take->unit->owner_free = (GDestroyNotify)filed_free;
			take->quality_text = g_strdup(axis_music_format_name(format_of_file(file->media)));
			g_ptr_array_add(verdict->tracks, take);
		}
		for (i = 0; i < audio->len; i++) {
			if (best.pairs[i].track < 0)
				verdict->left++;
		}
		if (verdict->tracks->len == 0 && (skipped->len == 0 || overridden(overrides, "music_folder_songs"))) {
			verdict->outcome = AXIS_IMPORT_ALBUM_BLOCK;
			verdict->code = "nothing_wanted";
			g_free(verdict->text);
			verdict->text = skipped->len > 0 ? g_strdup_printf("Your folder %s has every song of this download "
				"already: Axis files no second copy and replaces no file.", album->unknown_folder != NULL ?
				album->unknown_folder : "of the album") : g_strdup_printf("%s has every song of this download already: "
				"Axis replaces no file.", album->title);
			axis_music_assignment_clear(&best);
			return;
		}
		/* Held: the album's folder in the library holds songs Axis did not
		 * file, a person's own copy (load_unknown(), load_recognized()).
		 * Nothing is filed beside them unless a person says so, and then
		 * into that folder, skipping each song it has; a file of a name that
		 * is taken is never replaced either way.  What the hold says is
		 * what is done. */
		if (album->unknown_songs > 0 && !overridden(overrides, "music_folder_songs")) {
			g_autofree gchar *shown = beside != NULL ? g_utf8_make_valid(beside, -1) : NULL;
			g_autofree gchar *new_folder = g_strdup_printf("%s/%s", artist_dir, album_dir);
			g_autofree gchar *named = g_utf8_make_valid(new_folder, -1);
			g_autofree gchar *skips = skipped->len > 0 ? names_said(skipped) : NULL;
			g_autofree gchar *skip_words = skips != NULL ? g_strdup_printf(", and skips the %u it has already (%s)",
				skipped->len, skips) : g_strdup(", and skips none: none of its songs is a track of the download");
			guint filing = verdict->tracks->len;
			gchar *text;

			g_ptr_array_set_size(verdict->tracks, 0);
			verdict->left = 0;
			if (filing == 0)
				/* (Every song of the download is there already: held all the
				 * same, so that the album is not looked for again and again
				 * while the person's songs are not its songs yet.) */
				text = g_strdup_printf("Your library already has a folder for this album with songs Axis did not "
					"file: %s. Axis has not touched it. It has every song of this download already (%s): File these "
					"songs beside them files none. Say which album that folder is on Music on disk, and its songs are "
					"this album's.",
					album->unknown_folder != NULL ? album->unknown_folder : named, skips);
			else if (shown != NULL)
				text = g_strdup_printf("Your library already has a folder for this album with songs Axis did not file: "
					"%s. Axis has not touched it. File these songs beside them puts %u %s of the download into that "
					"folder%s.", shown, filing, filing == 1 ? "song" : "songs", skip_words);
			else
				text = g_strdup_printf("Your library already has a folder for this album with songs Axis did not file: "
					"%s, at the top of the Music folder. Axis has not touched it. File these songs beside them puts %u "
					"%s of the download into a new folder, %s%s.", album->unknown_folder != NULL ?
					album->unknown_folder : "its folder", filing, filing == 1 ? "song" : "songs", named, skip_words);
			hold(verdict, "music_folder_songs", text);
			axis_music_assignment_clear(&best);
			return;
		}
		{
			g_autofree gchar *within = !lengths ? g_strdup("not every track's length is known") : widest < 1000 ?
				g_strdup("every track within a second") : g_strdup_printf("every track within %" G_GINT64_FORMAT
				" seconds", (widest + 999) / 1000);

			verdict->record = g_strdup_printf("Matched to %s: %s; distance %.2f.", words, within, best.distance);
		}
		if (skipped->len > 0) {
			g_autofree gchar *skips = names_said(skipped);
			gchar *more = g_strdup_printf("%s Skipped, as your folder has them: %s.", verdict->record, skips);

			g_free(verdict->record);
			verdict->record = more;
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
	g_autoptr(AxisDbResult) held = NULL;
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
	const gchar *params[14];

	(void)data;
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
	if (!axis_db_conn_exec(conn, "INSERT INTO music_file (album_id, file_id, track_id, recording_id, format, codec,"
	        " lossless, bit_depth, sample_rate, bitrate, length_ms, grab_id, import_id, release_name)"
	        " VALUES ($1::bigint, $2::bigint, $3::bigint, $4::bigint, $5, $6, $7::boolean, $8::integer, $9::integer,"
	        " $10::bigint, $11::integer, $12::bigint, $13::bigint, $14)"
	        " ON CONFLICT (file_id) DO UPDATE SET album_id = EXCLUDED.album_id, track_id = EXCLUDED.track_id,"
	        " recording_id = EXCLUDED.recording_id, format = EXCLUDED.format, codec = EXCLUDED.codec,"
	        " lossless = EXCLUDED.lossless, bit_depth = EXCLUDED.bit_depth, sample_rate = EXCLUDED.sample_rate,"
	        " bitrate = EXCLUDED.bitrate, length_ms = EXCLUDED.length_ms, tags = 'pending', came = 'import',"
	        " grab_id = EXCLUDED.grab_id, import_id = EXCLUDED.import_id, release_name = EXCLUDED.release_name,"
	        " filed_at = now()", 14, params, NULL, error))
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
	/* (The artist's folder, when it is named after the artist: a folder of
	 * a genre or a letter the album is in is no artist's.) */
	if (artist != NULL && root != NULL && artist_stored != NULL && strlen(artist_stored) <= 1024 &&
	    album->artist_dir_fits) {
		params[0] = artist;
		params[1] = root;
		params[2] = artist_stored;
		if (!axis_db_conn_exec(conn, "INSERT INTO music_artist_folder (artist_id, root_id, folder)"
		        " VALUES ($1::bigint, $2::bigint, $3) ON CONFLICT (artist_id, root_id) DO NOTHING", 3, params, NULL, error))
			return FALSE;
	}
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
	album_decide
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
	"music_folder_songs", NULL };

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
	const gchar  *user,
	GError      **error
){
	g_autoptr(AxisAlbumFacts) facts = NULL;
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
	if (!imports_run(self, error))
		return FALSE;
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
