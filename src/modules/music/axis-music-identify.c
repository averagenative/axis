/*
 * axis-music-identify.c - the music already in a Music folder, recognized
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 4; design.md section 11.)  The job
 * (AXIS_MUSIC_IDENTIFY_KIND) does three things, each recorded as it is done
 * so that a run stopped anywhere goes on where it was, and a fourth when a
 * run finds none of them to do:
 *
 *  1. Grouping.  The audio files the index has of each Music library folder
 *     of the mode Keep, after its last complete scan, are put in folders: a
 *     folder with audio files is an album, with the disc folders inside it
 *     ("CD1", "Disc 2") and its Bonus folder joined to it; a folder below
 *     it of another name is a folder of its own, and the album stays an
 *     album.  The files of a folder whose own folders hold more files than
 *     it does, or one named after it, and those at the top, are songs on
 *     their own (music_disk_unit, kind "songs"), which are not recognized
 *     and make no notice.  A folder of more than AXIS_MUSIC_ASSIGN_MAX_FILES
 *     audio files is not recognized either.  Each folder has the stamp of
 *     its files' names, sizes, inodes and modification times: a folder
 *     whose stamp changed is looked at again (a person's "It is none of
 *     these" stays).  A folder the index lost that a person answered is
 *     kept, out of the lists, GONE_KEPT_DAYS, and is itself again when it
 *     is back.
 *  2. Reading.  Each file of an album folder is opened through a read guard
 *     of its disk (axis_probe_file_open(): one name at a time, O_NOFOLLOW,
 *     read-only) and read by the probe under its sandbox
 *     (axis_probe_inspect_fd()), which records nothing; what it said is
 *     kept in music_disk_file with the size, inode and modification time
 *     it was read at, so a file is read once for each.  A file that cannot
 *     be opened is recorded with why; its folder waits, longer each time,
 *     and is matched with the other files after AXIS_MUSIC_IDENTIFY_ATTEMPTS
 *     tries.  A disk that is away leaves the folder waiting, uncounted.
 *  3. Matching, in the order of design.md section 11: the release id the
 *     tags name (one look-up), else the release group id, else the album
 *     artist and album through a search of release groups that keeps only a
 *     group credited to an artist of the same name whose title is the
 *     album's, else the folders' names, and when that finds nothing a few
 *     searches by other spellings (rule 6, tries_of()); then the files are matched to the
 *     group's releases as an import's are (axis-music-assign.h), by the
 *     files present: a track without a file is no fault.  When all of that
 *     ends not recognized, the titles of the albums of the artist that the
 *     folders beside it were recognized as are compared (artist_try()), and
 *     what the files fit there is only ever asked about.  Of a group's
 *     releases the one that every file fits is taken, then the one the
 *     files' "3 of 12" fits, then the nearest, then the reference release,
 *     the earliest and the one of the fewest tracks.  Sure: the files fit
 *     one group cleanly (each a track by title and length, a title close
 *     to its track's taken when its number and length name the track,
 *     below the import's two distances), and something beyond the tracks
 *     names it: an id of its, tags that agree and name its title and
 *     artist, or the folders' names.  Of two groups that are sure, the one
 *     whose track count, then track numbers, then ids the files fit; else
 *     a person is asked.  A release id whose release the files do not fit is not
 *     trusted: its group's other releases and the tags' search are weighed;
 *     another release of that same album that the files fit cleanly is
 *     taken, its folder sure with the code edition_other and a sentence
 *     that names the edition the tags name (rule 5, the owner's decision
 *     of 2026-12-27), though never a larger edition over a tagged one that
 *     is complete with an outlier, and anything else that fits is asked
 *     about.  Asked
 *     too: the tags name another group than
 *     the one the tracks fit, or a few tracks fit only in part.  Anything
 *     else is not recognized.  MusicBrainz is asked in its background lane
 *     only, unless a person answered or searched for that folder; a folder
 *     it does not answer for waits, longer each time, after the others,
 *     and is given up on after AXIS_MUSIC_IDENTIFY_ATTEMPTS tries when it
 *     answered for others in the same run.  A run stops at its time, after
 *     FAILED_IN_A_ROW folders it did not answer for, and after the folder
 *     it is at when another job waits on the metadata queue.
 *  4. How each recognized folder's release was chosen (R9 of design.md
 *     section 13, how_chosen()): by the files' release id, as the only one
 *     they fit, or as the best of several, with every release of the album
 *     that they fit strictly.  It changes nothing else of the folder, and
 *     asks MusicBrainz only for the releases of an album that were never
 *     fetched.
 *
 * What is written: rows of the database only.  An album recognized for
 * sure is added with its switch off, "on_disk", its library folder, its
 * folder (where its files are, at any depth), the default format profile
 * and the release its files match (the release its songs are counted
 * against); the artist's folder is recorded when the folder its album is in
 * is named after the artist (never a genre's or a letter's).  Its files
 * that are tracks of it become its songs (music_file, tags "own", came
 * "identify"), never a second file of a song it has; a person's "It is ..."
 * links only those, and names the others.  An album that Axis manages
 * already keeps its switch and profile.  No search, grab or job of the
 * album is queued.
 */

#include "modules/music/axis-music-private.h"
#include "modules/music/axis-music-move.h"

#include <string.h>

#include "jobs/axis-job-lifecycle.h"
#include "library/axis-library-name.h"
#include "meta/axis-meta-musicbrainz.h"
#include "modules/music/axis-music-assign.h"
#include "modules/music/axis-music-format.h"
#include "modules/music/axis-music-names.h"
#include "modules/music/axis-music-words.h"
#include "probe/axis-probe-file.h"
#include "storage/axis-volume-guard.h"

/* The most files of the index one grouping reads (a library folder of
 * more is grouped no further than that, and says so in the log). */
#define INDEX_MAX          1000000
/* Reading files takes at most this much of a run, so that matching gets
 * the rest. */
#define READ_S             20
/* The most groups whose releases are weighed for one folder, of each of
 * those searches (rule 6) again as many, so that none keeps the next from
 * being made. */
#define GROUPS_WEIGHED     3
/* (Rule 6's last try.)  How alike the title of an album of the artist's must
 * be to the folder's to be weighed (axis_music_titles_likeness()). */
#define ARTIST_LIKENESS    0.5
/* The albums of one artist that try reads from the store at most. */
#define ARTIST_ALBUMS_MAX  2000
/* How old an artist's stored list of albums may be to be taken as whole.
 * Past it one search among the artist's albums is made as well.  MusicBrainz
 * gets an artist's older albums over years, so a list of some months lacks
 * few; a shorter time would cost a search for each folder of every artist
 * whose page was opened once. */
#define ARTIST_LIST_DAYS   90
/* A folder's text in a sentence. */
#define SHOWN_CHARS        1000
/* A folder whose files could not be opened, or that MusicBrainz could not
 * answer for, waits AXIS_MUSIC_IDENTIFY_RETRY_S, then twice as long each
 * time, at most this long. */
#define RETRY_MAX_S        86400
/* A run stops after this many folders in a row that MusicBrainz could not
 * answer for: it is away, most likely. */
#define FAILED_IN_A_ROW    2
/* So many answers to one folder in a run that it did not finish in. */
#define LONG_ANSWERS       5
/* How a folder's release was chosen (record_how()), emptied with every change
 * of its recognition or of its files. */
#define HOW_EMPTY_SQL "release_how = NULL, release_fits = '{}', release_fits_whole = false, release_apart = NULL"
/* A folder a person answered is kept this long after the index lost it, so
 * that a scan that missed it loses no answer. */
#define GONE_KEPT_DAYS     30
/* The names of the files of a folder a sentence names at most. */
#define NAMES_SAID         3
/* The songs whose length a recognized folder's reason names at most. */
#define OUTLIERS_SAID      10
/* The files whose title a recognized folder's reason quotes at most (rule
 * 4); more are counted. */
#define CLOSE_TITLES_SAID  3
/* The characters of a title that a sentence quotes at most. */
#define TITLE_SAID_CHARS   200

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

static gchar *
row_text(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	const gchar *text = axis_db_result_get_text(result, row, column);

	return text != NULL && text[0] != '\0' ? g_strdup(text) : NULL;
}

/*
 * @text made safe to store and show: valid UTF-8 (what is not is replaced),
 * every control character a space, runs of spaces one, trimmed, and at most
 * @chars characters cut at a character.  %NULL for nothing left.
 */
static gchar *
clean_text(
	const gchar *text,
	gssize       length,
	guint        chars
){
	g_autofree gchar *valid = NULL;
	GString *out;
	const gchar *p;
	guint n = 0;
	gboolean space = FALSE;

	if (text == NULL)
		return NULL;
	valid = g_utf8_make_valid(text, length);
	out = g_string_new(NULL);
	for (p = valid; *p != '\0' && n < chars; p = g_utf8_next_char(p)) {
		gunichar c = g_utf8_get_char(p);

		if (c < 0x20 || c == 0x7f || (c >= 0x80 && c <= 0x9f) || g_unichar_isspace(c)) {
			space = out->len > 0;
			continue;
		}
		if (space) {
			g_string_append_c(out, ' ');
			n++;
			space = FALSE;
			if (n >= chars)
				break;
		}
		g_string_append_unichar(out, c);
		n++;
	}
	if (out->len == 0) {
		g_string_free(out, TRUE);
		return NULL;
	}
	return g_string_free(out, FALSE);
}

/* A MusicBrainz id as the database keeps one, else %NULL. */
static const gchar *
mbid_or_null(const gchar *id)
{
	return id != NULL && axis_meta_mbid_valid(id) ? id : NULL;
}

/* A disc's number in a folder's name ("CD2", "Disc 2", "disk 02"), or 0:
 * the import's rule (axis-music-import.c). */
static gint
disc_of_name(const gchar *name)
{
	g_autofree gchar *lower = NULL;
	const gchar *p;
	gint64 n;

	if (name == NULL || name[0] == '\0')
		return 0;
	lower = g_ascii_strdown(name, -1);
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
	n = g_ascii_strtoll(p, NULL, 10);
	return n >= 1 && n <= 99 ? (gint)n : 0;
}

/* The folder of a stored path ("" at the top), and its last name. */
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

/* A name of a stored path in words, valid text. */
static gchar *
shown_of(const gchar *stored)
{
	g_autofree gchar *shown = axis_library_name_display(stored);

	return clean_text(shown != NULL ? shown : stored, -1, SHOWN_CHARS);
}

/* The format a file is counted as, a profile's word: as the import's
 * format_of_file() names it. */
static const gchar *
format_word(
	const gchar *codec,
	gint         bit_depth,
	gint64       bitrate
){
	gint64 kbps = bitrate > 0 ? bitrate / 1000 : 0;

	if (codec == NULL)
		return "other";
	if (strcmp(codec, "flac") == 0)
		return axis_music_format_name(bit_depth > 16 ? AXIS_MUSIC_FORMAT_FLAC_24 : AXIS_MUSIC_FORMAT_FLAC);
	if (strcmp(codec, "alac") == 0)
		return axis_music_format_name(bit_depth > 16 ? AXIS_MUSIC_FORMAT_ALAC_24 : AXIS_MUSIC_FORMAT_ALAC);
	if (strcmp(codec, "wavpack") == 0)
		return axis_music_format_name(AXIS_MUSIC_FORMAT_WAVPACK);
	if (strcmp(codec, "ape") == 0)
		return axis_music_format_name(AXIS_MUSIC_FORMAT_APE);
	if (g_str_has_prefix(codec, "pcm_"))
		return axis_music_format_name(AXIS_MUSIC_FORMAT_WAV);
	if (strcmp(codec, "mp3") == 0 || strcmp(codec, "mp3float") == 0)
		return axis_music_format_name(kbps >= 310 ? AXIS_MUSIC_FORMAT_MP3_320 : kbps >= 220 ? AXIS_MUSIC_FORMAT_MP3_V0 :
			AXIS_MUSIC_FORMAT_MP3);
	if (strcmp(codec, "aac") == 0)
		return axis_music_format_name(AXIS_MUSIC_FORMAT_AAC);
	if (strcmp(codec, "opus") == 0)
		return axis_music_format_name(AXIS_MUSIC_FORMAT_OPUS);
	if (strcmp(codec, "vorbis") == 0)
		return axis_music_format_name(AXIS_MUSIC_FORMAT_VORBIS);
	return axis_music_format_name(AXIS_MUSIC_FORMAT_OTHER);
}

/* Queues the job now (one at a time), on @conn or the pool. */
static gboolean
queue_job(
	AxisMusic   *self,
	AxisDbConn  *conn,
	GError     **error
){
	AxisJobSpec spec;
	AxisDbConn *own = NULL;
	gboolean ok;

	memset(&spec, 0, sizeof(spec));
	spec.kind = AXIS_MUSIC_IDENTIFY_KIND;
	spec.queue = AXIS_META_QUEUE;
	spec.dedupe_key = AXIS_MUSIC_IDENTIFY_KEY;
	spec.max_attempts = 1;
	if (conn == NULL) {
		own = axis_db_pool_acquire(self->pool, error);
		if (own == NULL)
			return FALSE;
		conn = own;
	}
	ok = axis_job_enqueue(conn, &spec, NULL, NULL, error);
	if (own != NULL)
		axis_db_pool_release(self->pool, own);
	return ok;
}

gboolean
axis_music_identify_queue(
	AxisMusic   *self,
	AxisDbConn  *conn,
	GError     **error
){
	g_return_val_if_fail(self != NULL, FALSE);

	return queue_job(self, conn, error);
}

void
axis_music_set_probe(
	AxisMusic *self,
	AxisProbe *probe
){
	g_return_if_fail(self != NULL);

	self->probe = probe;
}

void
axis_music_set_identify_run_ms(
	AxisMusic *self,
	guint      ms
){
	g_return_if_fail(self != NULL);

	self->identify_run_ms = ms;
}

void
axis_music_set_identify_slow_ms(
	AxisMusic *self,
	guint      ms
){
	g_return_if_fail(self != NULL);

	self->identify_slow_ms = ms;
}

/* ── What a folder's names say ──────────────────────────────────── */

/* What the names of the folder at @path (stored form) say. */
static void
names_of(
	const gchar  *path,
	gchar       **artist,
	gchar       **album,
	gint         *year
){
	g_auto(GStrv) parts = g_strsplit(path, "/", -1);
	guint n = g_strv_length(parts);
	g_autofree gchar *last = NULL;
	g_autofree gchar *above = NULL;

	*artist = NULL;
	*album = NULL;
	*year = 0;
	if (n == 0 || parts[0][0] == '\0')
		return;
	last = shown_of(parts[n - 1]);
	if (n >= 2)
		above = shown_of(parts[n - 2]);
	if (last == NULL)
		return;
	{
		g_autofree gchar *title = axis_music_name_read_album(last, above, year);

		*album = clean_text(title, -1, 500);
	}
	*artist = above != NULL ? clean_text(above, -1, 500) : NULL;
	/* "Artist - Album" at the top, with no artist's folder above. */
	if (*artist == NULL && *album != NULL) {
		const gchar *dash = strstr(*album, " - ");

		if (dash != NULL && dash != *album && dash[3] != '\0') {
			gchar *a = clean_text(*album, (gssize)(dash - *album), 500);
			gchar *b = clean_text(dash + 3, -1, 500);

			g_free(*album);
			*artist = a;
			*album = b;
		}
	}
}

gboolean
axis_music_disk_moved(
	AxisDbConn   *conn,
	gint64        root,
	const gchar  *path,
	const gchar  *to,
	GError      **error
){
	g_autofree gchar *root_text = int_text(root);
	g_autofree gchar *shown = shown_of(to);
	g_autofree gchar *artist = NULL;
	g_autofree gchar *album = NULL;
	g_autofree gchar *year_text = NULL;
	gint year = 0;
	const gchar *params[7] = { root_text, path, to, shown };

	if (strcmp(path, to) == 0)
		return TRUE;
	names_of(to, &artist, &album, &year);
	year_text = year >= 1000 && year <= 9999 ? int_text(year) : NULL;
	params[4] = artist;
	params[5] = album;
	params[6] = year_text;
	/* (A row at the new path that is kept for a person's answer, of a folder
	 * that is gone, gives way.  The stamp is of the files alone, so the folder
	 * is not looked at again.) */
	return axis_db_conn_exec(conn, "DELETE FROM music_disk_unit WHERE root_id = $1::bigint AND path = $2"
			" AND gone_at IS NOT NULL AND EXISTS (SELECT 1 FROM music_disk_unit WHERE root_id = $1::bigint AND path = $3)", 3,
			(const gchar *[]){ root_text, to, path }, NULL, error) &&
		axis_db_conn_exec(conn, "UPDATE music_disk_unit SET path = $3, shown = $4, name_artist = $5, name_album = $6,"
			" name_year = $7::integer, gone_at = NULL WHERE root_id = $1::bigint AND path = $2", 7, params, NULL, error);
}

/* ── 1. Grouping ────────────────────────────────────────────────── */

typedef struct
{
	gchar   *path;
	gboolean songs;
	GArray  *files;		/* AxisMusicDiskFile, by id */
} Group;

static void
group_free(Group *group)
{
	g_free(group->path);
	g_array_unref(group->files);
	g_free(group);
}

static gint
index_file_cmp(
	gconstpointer a,
	gconstpointer b
){
	const AxisMusicDiskFile *x = a;
	const AxisMusicDiskFile *y = b;

	return x->id < y->id ? -1 : x->id > y->id;
}

gchar *
axis_music_disk_stamp(
	const AxisMusicDiskFile *files,
	guint                    n_files,
	const gchar             *kind
){
	GChecksum *sum = g_checksum_new(G_CHECKSUM_SHA256);
	gchar *out;
	guint i;

	g_checksum_update(sum, (const guchar *)kind, -1);
	for (i = 0; i < n_files; i++) {
		const AxisMusicDiskFile *f = &files[i];
		g_autofree gchar *line = g_strdup_printf(":%" G_GINT64_FORMAT ":%" G_GINT64_FORMAT ":%" G_GINT64_FORMAT
			":%" G_GINT64_FORMAT ".%" G_GINT64_FORMAT, f->id, f->size, f->inode, f->mtime_sec, f->mtime_nsec);

		g_checksum_update(sum, (const guchar *)line, -1);
	}
	out = g_strdup(g_checksum_get_string(sum));
	g_checksum_free(sum);
	return out;
}

/* Whether a folder of the stored name @name is a part of the album of the
 * folder it is in: a disc's ("CD2", "Disc 2") or its bonus tracks'
 * ("Bonus", "Bonus Tracks", "Extras"). */
static gboolean
part_of_album(const gchar *name)
{
	static const gchar *const bonus[] = { "bonus", "bonus tracks", "bonus track", "bonus disc", "bonus cd",
		"bonus material", "extras", "extra tracks", NULL };
	g_autofree gchar *lower = NULL;
	gchar *start;
	gchar *end;

	if (disc_of_name(name) > 0)
		return TRUE;
	lower = g_ascii_strdown(name, -1);
	start = lower;
	while (*start == ' ' || *start == '_' || *start == '-' || *start == '(' || *start == '[')
		start++;
	end = start + strlen(start);
	while (end > start && (end[-1] == ' ' || end[-1] == '_' || end[-1] == '-' || end[-1] == ')' || end[-1] == ']'))
		end--;
	*end = '\0';
	return g_strv_contains(bonus, start);
}

gboolean
axis_music_part_of_album(const gchar *name)
{
	return name != NULL && part_of_album(name);
}

/* Whether the folder at @path, below the folder at @parent, is named after
 * that one, as an artist's albums are in its folder ("Bo Sample/Bo Sample
 * -2019- Copperfen Nights"). */
static gboolean
named_after(
	const gchar *path,
	const gchar *parent
){
	const gchar *name = last_of(parent);
	gsize n = strlen(name);
	const gchar *below = path + strlen(parent) + 1;

	return n > 0 && g_ascii_strncasecmp(below, name, n) == 0 && (below[n] == ' ' || below[n] == '-' ||
		below[n] == '_' || below[n] == '.');
}

/* The folder of recognition's that holds the file at @path: its own, or for
 * a disc's folder, or its bonus tracks', its album's. */
static gchar *
folder_of(const gchar *path)
{
	g_autofree gchar *dir = dir_of(path);

	if (dir[0] != '\0' && strchr(dir, '/') != NULL && part_of_album(last_of(dir)))
		return dir_of(dir);
	return g_steal_pointer(&dir);
}

gchar *
axis_music_disk_folder_of(const gchar *path)
{
	return folder_of(path);
}

/* The folders of the index of @root_id's files, by their paths. */
static gboolean
read_groups(
	AxisMusic   *self,
	gint64       root_id,
	GHashTable **groups,
	GError     **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(GHashTable) parents = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	g_autofree gchar *root = int_text(root_id);
	GHashTableIter iter;
	gpointer value;
	const gchar *params[1];
	guint n;
	guint i;

	*groups = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, (GDestroyNotify)group_free);
	params[0] = root;
	if (!axis_db_pool_exec(self->pool, "SELECT rel_path, id, size, inode, coalesce(mtime_sec, 0),"
	        " coalesce(mtime_nsec, 0) FROM library_file WHERE root_id = $1::bigint"
	        " AND state = 'present' ORDER BY id LIMIT " G_STRINGIFY(INDEX_MAX), 1, params, &result, error))
		return FALSE;
	n = axis_db_result_get_n_rows(result);
	if (n >= INDEX_MAX)
		g_message("music: library folder %" G_GINT64_FORMAT " has more than %d files; recognition groups the first "
			"%d", root_id, INDEX_MAX, INDEX_MAX);
	for (i = 0; i < n; i++) {
		const gchar *path = axis_db_result_get_text(result, i, 0);
		const gchar *base;
		g_autofree gchar *folder = NULL;
		AxisMusicDiskFile file;
		Group *group;

		if (path == NULL)
			continue;
		base = last_of(path);
		if (!axis_import_audio_extension(base, strlen(base)))
			continue;
		folder = folder_of(path);
		group = g_hash_table_lookup(*groups, folder);
		if (group == NULL) {
			group = g_new0(Group, 1);
			group->path = g_strdup(folder);
			group->files = g_array_new(FALSE, FALSE, sizeof(AxisMusicDiskFile));
			g_hash_table_insert(*groups, group->path, group);
		}
		file.id = row_int(result, i, 1);
		file.size = row_int(result, i, 2);
		file.inode = row_int(result, i, 3);
		file.mtime_sec = row_int(result, i, 4);
		file.mtime_nsec = row_int(result, i, 5);
		g_array_append_val(group->files, file);
	}
	/* The files at the top, and those of a folder that is an artist's
	 * rather than an album's, are songs on their own.  A folder is an
	 * artist's when a folder in it is named after it ("Bo Sample/Bo Sample
	 * -2019- Copperfen Nights") or a folder below it holds more audio files
	 * than it does.  A smaller folder in an album's folder (a few live
	 * songs) is a folder of its own, and the album stays one. */
	g_hash_table_iter_init(&iter, *groups);
	while (g_hash_table_iter_next(&iter, NULL, &value)) {
		Group *group = value;
		g_autofree gchar *up = g_strdup(group->path);
		gchar *slash;

		while ((slash = strrchr(up, '/')) != NULL) {
			const Group *parent;

			*slash = '\0';
			parent = g_hash_table_lookup(*groups, up);
			if (parent != NULL && (group->files->len > parent->files->len || named_after(group->path, up)))
				g_hash_table_add(parents, g_strdup(up));
		}
	}
	g_hash_table_iter_init(&iter, *groups);
	while (g_hash_table_iter_next(&iter, NULL, &value)) {
		Group *group = value;

		group->songs = group->path[0] == '\0' || g_hash_table_contains(parents, group->path);
		g_array_sort(group->files, index_file_cmp);
	}
	return TRUE;
}

/* The ids of a folder's files as a text[] of PostgreSQL. */
static gchar *
ids_array(GArray *files)
{
	GString *out = g_string_new("{");
	guint i;

	for (i = 0; i < files->len; i++)
		g_string_append_printf(out, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "", g_array_index(files, AxisMusicDiskFile, i).id);
	g_string_append_c(out, '}');
	return g_string_free(out, FALSE);
}

/* One folder written as the index has it now, in the open transaction. */
static gboolean
store_group(
	AxisDbConn   *conn,
	gint64        root_id,
	const Group  *group,
	GError      **error
){
	g_autofree gchar *root = int_text(root_id);
	const gchar *kind = group->songs ? "songs" : "album";
	g_autofree gchar *stamp = axis_music_disk_stamp((const AxisMusicDiskFile *)(gpointer)group->files->data,
		group->files->len, kind);
	g_autofree gchar *files = g_strdup_printf("%u", group->files->len);
	gboolean too_many = !group->songs && group->files->len > AXIS_MUSIC_ASSIGN_MAX_FILES;
	g_autofree gchar *ids = too_many || group->songs ? g_strdup("{}") : ids_array(group->files);
	g_autofree gchar *shown = group->path[0] == '\0' ? g_strdup("The top of the library folder") :
		shown_of(group->path);
	g_autofree gchar *name_artist = NULL;
	g_autofree gchar *name_album = NULL;
	g_autofree gchar *year_text = NULL;
	g_autofree gchar *reason = NULL;
	const gchar *state = "pending";
	const gchar *code = NULL;
	const gchar *params[13];
	gint year = 0;

	if (!group->songs)
		names_of(group->path, &name_artist, &name_album, &year);
	year_text = year >= 1000 && year <= 9999 ? g_strdup_printf("%d", year) : NULL;
	if (group->songs) {
		state = "not_recognized";
		code = "songs";
		reason = group->files->len == 1 ? g_strdup("This loose song is not in an album folder. Axis leaves it alone.") :
			g_strdup_printf("These %u loose songs are not in an album folder. Axis leaves them alone.",
			group->files->len);
	} else if (too_many) {
		state = "not_recognized";
		code = "too_many";
		reason = g_strdup_printf("This folder holds %u audio files, which is too many to match to one album. Put each "
			"album in its own folder.", group->files->len);
	}
	params[0] = root;
	params[1] = group->path;
	params[2] = kind;
	params[3] = shown != NULL ? shown : "A folder";
	params[4] = name_artist;
	params[5] = name_album;
	params[6] = year_text;
	params[7] = files;
	params[8] = ids;
	params[9] = stamp;
	params[10] = state;
	params[11] = code;
	params[12] = reason;
	/* (In the index again: a folder kept after it was missed.) */
	if (!axis_db_conn_exec(conn, "UPDATE music_disk_unit SET gone_at = NULL WHERE root_id = $1::bigint AND path = $2"
	        " AND gone_at IS NOT NULL", 2, params, NULL, error))
		return FALSE;
	/* A folder whose stamp is the same stays as it is.  One that changed is
	 * looked at again, but a person's "It is none of these" stays, and so
	 * does an album it was recognized as (looked at again for it alone). */
	return axis_db_conn_exec(conn, "INSERT INTO music_disk_unit AS u (root_id, path, kind, shown, name_artist,"
	        " name_album, name_year, files, file_ids, stamp, state, code, reason) VALUES ($1::bigint, $2, $3, $4, $5,"
	        " $6, $7::integer, $8::integer, $9::bigint[], $10, $11, $12, $13)"
	        " ON CONFLICT (root_id, path) DO UPDATE SET kind = EXCLUDED.kind, shown = EXCLUDED.shown,"
	        " name_artist = EXCLUDED.name_artist, name_album = EXCLUDED.name_album, name_year = EXCLUDED.name_year,"
	        " files = EXCLUDED.files, file_ids = EXCLUDED.file_ids, stamp = EXCLUDED.stamp, files_read = false,"
	        " has_release_id = false, retry_after = NULL, attempts = 0, problem = NULL,"
	        " state = CASE WHEN EXCLUDED.state <> 'pending' THEN EXCLUDED.state"
	        "   WHEN u.code = 'none_of_these' THEN u.state ELSE 'pending' END,"
	        " code = CASE WHEN EXCLUDED.state <> 'pending' THEN EXCLUDED.code"
	        "   WHEN u.code = 'none_of_these' THEN u.code ELSE NULL END,"
	        " reason = CASE WHEN EXCLUDED.state <> 'pending' THEN EXCLUDED.reason"
	        "   WHEN u.code = 'none_of_these' THEN u.reason ELSE NULL END,"
	        " candidates = CASE WHEN u.code = 'none_of_these' THEN u.candidates ELSE '{}' END,"
	        " answer_title_id = NULL, search_artist = NULL, search_album = NULL, asked_at = NULL,"
	        " title_id = CASE WHEN u.state = 'sure' THEN u.title_id END, " HOW_EMPTY_SQL
	        " WHERE u.stamp <> EXCLUDED.stamp OR u.kind <> EXCLUDED.kind", 13, params, NULL, error);
}

/* The folders of one library folder written again from its index. */
static gboolean
group_root(
	AxisMusic  *self,
	gint64      root_id,
	gint64      scan_id,
	GError    **error
){
	g_autoptr(GHashTable) groups = NULL;
	g_autoptr(GString) paths = g_string_new("{");
	g_autofree gchar *root = int_text(root_id);
	g_autofree gchar *scan = int_text(scan_id);
	GHashTableIter iter;
	gpointer value;
	const gchar *params[2];
	AxisDbConn *conn;
	gboolean ok;
	guint n = 0;

	if (!read_groups(self, root_id, &groups, error))
		return FALSE;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, error);
	g_hash_table_iter_init(&iter, groups);
	while (ok && g_hash_table_iter_next(&iter, NULL, &value)) {
		Group *group = value;
		const gchar *p;

		ok = store_group(conn, root_id, group, error);
		/* (The paths as an array literal, each quoted.) */
		g_string_append(paths, n++ > 0 ? ",\"" : "\"");
		for (p = group->path; *p != '\0'; p++) {
			if (*p == '"' || *p == '\\')
				g_string_append_c(paths, '\\');
			g_string_append_c(paths, *p);
		}
		g_string_append_c(paths, '"');
	}
	g_string_append_c(paths, '}');
	params[0] = root;
	params[1] = paths->str;
	/* A folder the index no longer has goes (an album it was recognized
	 * as stays; its songs' files went with the index's rows), but one a
	 * person answered is kept a while: a scan that missed it, or a folder
	 * renamed and renamed back, loses no answer. */
	ok = ok && axis_db_conn_exec(conn, "DELETE FROM music_disk_unit WHERE root_id = $1::bigint"
	        " AND NOT (path = ANY ($2::text[])) AND decided_by IS NULL AND code IS DISTINCT FROM 'none_of_these'", 2,
	        params, NULL, error);
	ok = ok && axis_db_conn_exec(conn, "UPDATE music_disk_unit SET gone_at = coalesce(gone_at, now())"
	        " WHERE root_id = $1::bigint AND NOT (path = ANY ($2::text[]))", 2, params, NULL, error);
	ok = ok && axis_db_conn_exec(conn, "DELETE FROM music_disk_unit WHERE root_id = $1::bigint"
	        " AND gone_at < now() - interval '" G_STRINGIFY(GONE_KEPT_DAYS) " days'", 1, params, NULL, error);
	params[1] = scan;
	ok = ok && axis_db_conn_exec(conn, "INSERT INTO music_disk_root (root_id, grouped_scan_id) VALUES ($1::bigint,"
	        " $2::bigint) ON CONFLICT (root_id) DO UPDATE SET grouped_scan_id = EXCLUDED.grouped_scan_id,"
	        " grouped_at = now()", 2, params, NULL, error);
	ok = ok && axis_db_conn_commit(conn, error);
	if (!ok)
		axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

/* Every Music folder of the mode Keep whose last complete scan is newer
 * than its grouping. */
static gboolean
group_roots(
	AxisMusic                *self,
	AxisMusicIdentifyReport  *report,
	GError                  **error
){
	g_autoptr(AxisDbResult) result = NULL;
	guint i;

	/* (Folders of a library folder that no longer holds Music to keep go.) */
	if (!axis_db_pool_exec(self->pool, "DELETE FROM music_disk_unit u USING library_root r WHERE r.id = u.root_id"
	        " AND NOT (r.media_type = 'music' AND r.mode = 'keep')", 0, NULL, NULL, error))
		return FALSE;
	if (!axis_db_pool_exec(self->pool, "SELECT r.id, s.last_complete_scan_id FROM library_root r"
	        " JOIN library_root_state s ON s.root_id = r.id LEFT JOIN music_disk_root d ON d.root_id = r.id"
	        " WHERE r.media_type = 'music' AND r.mode = 'keep' AND s.last_complete_scan_id IS NOT NULL"
	        " AND d.grouped_scan_id IS DISTINCT FROM s.last_complete_scan_id ORDER BY r.id", 0, NULL, &result, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		if (!group_root(self, row_int(result, i, 0), row_int(result, i, 1), error))
			return FALSE;
		report->grouped++;
	}
	return TRUE;
}

/* ── 2. Reading ─────────────────────────────────────────────────── */

/* What one file said, stored on @conn; or, with @problem, why it could not
 * be opened (then nothing else is known of it). */
static gboolean
store_read(
	AxisDbConn          *conn,
	const AxisMusicDiskFile        *at,
	const AxisMediaInfo *info,
	const gchar         *problem,
	GError             **error
){
	const AxisMediaMusicTags *tags = info != NULL ? &info->music : NULL;
	gboolean ok = info != NULL && g_strcmp0(info->status, "ok") == 0 && info->audio_streams > 0;
	g_autofree gchar *id = int_text(at->id);
	g_autofree gchar *size_text = int_text(at->size);
	g_autofree gchar *inode_text = int_text(at->inode);
	g_autofree gchar *mtime_sec = int_text(at->mtime_sec);
	g_autofree gchar *mtime_nsec = at->mtime_nsec >= 0 && at->mtime_nsec <= 999999999 ? int_text(at->mtime_nsec) :
		NULL;
	g_autofree gchar *why = problem != NULL ? clean_text(problem, -1, 500) : NULL;
	g_autofree gchar *duration = NULL;
	g_autofree gchar *depth = NULL;
	g_autofree gchar *rate = NULL;
	g_autofree gchar *bitrate = NULL;
	gchar *numbers[4] = { NULL, NULL, NULL, NULL };
	gchar *texts[5] = { NULL, NULL, NULL, NULL, NULL };
	const gchar *params[25];
	gint values[4];
	gboolean done;
	guint i;

	if (ok) {
		if (info->duration_ms > 0 && info->duration_ms <= 86399999)
			duration = int_text(info->duration_ms);
		if (info->audio_bit_depth >= 1 && info->audio_bit_depth <= 64)
			depth = g_strdup_printf("%d", info->audio_bit_depth);
		if (info->audio_sample_rate >= 1 && info->audio_sample_rate <= 1536000)
			rate = g_strdup_printf("%d", info->audio_sample_rate);
		if (info->audio_bitrate_total > 0)
			bitrate = int_text(info->audio_bitrate_total);
		values[0] = tags->track;
		values[1] = tags->track_total;
		values[2] = tags->disc;
		values[3] = tags->disc_total;
		for (i = 0; i < 4; i++)
			numbers[i] = values[i] >= 1 && values[i] <= 999 ? g_strdup_printf("%d", values[i]) : NULL;
		/* (The probe keeps them valid and bounded; made so again here, for
		 * the database's checks.) */
		texts[0] = clean_text(tags->title, -1, 1000);
		texts[1] = clean_text(tags->artist, -1, 1000);
		texts[2] = clean_text(tags->album_artist, -1, 1000);
		texts[3] = clean_text(tags->album, -1, 1000);
		texts[4] = clean_text(tags->date, -1, 64);
		for (i = 0; i < 5; i++) {
			if (texts[i] != NULL && strlen(texts[i]) > 1000)
				g_clear_pointer(&texts[i], g_free);
		}
	}
	params[0] = id;
	params[1] = size_text;
	params[2] = inode_text;
	params[3] = ok ? "true" : "false";
	params[4] = duration;
	params[5] = ok && info->audio_codec != NULL && strlen(info->audio_codec) <= 40 ? info->audio_codec : NULL;
	params[6] = ok && info->audio_lossless >= 0 ? (info->audio_lossless > 0 ? "true" : "false") : NULL;
	params[7] = depth;
	params[8] = rate;
	params[9] = bitrate;
	params[10] = numbers[0];
	params[11] = numbers[1];
	params[12] = numbers[2];
	params[13] = numbers[3];
	params[14] = texts[0];
	params[15] = texts[1];
	params[16] = texts[2];
	params[17] = texts[3];
	params[18] = texts[4];
	params[19] = ok ? mbid_or_null(tags->release_id) : NULL;
	params[20] = ok ? mbid_or_null(tags->release_group_id) : NULL;
	params[21] = ok ? mbid_or_null(tags->recording_id) : NULL;
	params[22] = mtime_sec;
	params[23] = mtime_nsec;
	params[24] = why;
	done = axis_db_conn_exec(conn, "INSERT INTO music_disk_file (file_id, size, inode, ok, duration_ms, codec,"
	        " lossless, bit_depth, sample_rate, bitrate, track, track_total, disc, disc_total, title, artist,"
	        " album_artist, album, date, release_id, release_group_id, recording_id, mtime_sec, mtime_nsec, problem)"
	        " VALUES ($1::bigint, $2::bigint, $3::bigint, $4::boolean, $5::integer, $6, $7::boolean, $8::integer,"
	        " $9::integer, $10::bigint, $11::integer, $12::integer, $13::integer, $14::integer, $15, $16, $17, $18,"
	        " $19, $20, $21, $22, $23::bigint, $24::integer, $25)"
	        " ON CONFLICT (file_id) DO UPDATE SET size = EXCLUDED.size, inode = EXCLUDED.inode, ok = EXCLUDED.ok,"
	        " duration_ms = EXCLUDED.duration_ms, codec = EXCLUDED.codec, lossless = EXCLUDED.lossless,"
	        " bit_depth = EXCLUDED.bit_depth, sample_rate = EXCLUDED.sample_rate, bitrate = EXCLUDED.bitrate,"
	        " track = EXCLUDED.track, track_total = EXCLUDED.track_total, disc = EXCLUDED.disc,"
	        " disc_total = EXCLUDED.disc_total, title = EXCLUDED.title, artist = EXCLUDED.artist,"
	        " album_artist = EXCLUDED.album_artist, album = EXCLUDED.album, date = EXCLUDED.date,"
	        " release_id = EXCLUDED.release_id, release_group_id = EXCLUDED.release_group_id,"
	        " recording_id = EXCLUDED.recording_id, mtime_sec = EXCLUDED.mtime_sec, mtime_nsec = EXCLUDED.mtime_nsec,"
	        " problem = EXCLUDED.problem, read_at = now()", 25, params, NULL, error);
	for (i = 0; i < G_N_ELEMENTS(numbers); i++)
		g_free(numbers[i]);
	for (i = 0; i < G_N_ELEMENTS(texts); i++)
		g_free(texts[i]);
	return done;
}

gboolean
axis_music_disk_written(
	AxisDbConn               *conn,
	const AxisMusicDiskFile  *was,
	const AxisMediaInfo      *info,
	gboolean                 *kept,
	GError                  **error
){
	g_autoptr(AxisDbResult) place = NULL;
	g_autoptr(AxisDbResult) unit = NULL;
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GArray) before = g_array_new(FALSE, TRUE, sizeof(AxisMusicDiskFile));
	g_autoptr(GArray) after = g_array_new(FALSE, TRUE, sizeof(AxisMusicDiskFile));
	g_autofree gchar *id = int_text(was->id);
	g_autofree gchar *folder = NULL;
	g_autofree gchar *old_stamp = NULL;
	g_autofree gchar *new_stamp = NULL;
	const AxisMusicDiskFile *now = NULL;
	const gchar *params[3];
	guint i;

	*kept = FALSE;
	params[0] = id;
	if (!axis_db_conn_exec(conn, "SELECT rel_path, root_id FROM library_file WHERE id = $1::bigint AND state = 'present'",
	        1, params, &place, error))
		return FALSE;
	if (axis_db_result_get_n_rows(place) == 0 || axis_db_result_get_text(place, 0, 0) == NULL)
		return TRUE;
	folder = folder_of(axis_db_result_get_text(place, 0, 0));
	params[1] = axis_db_result_get_text(place, 0, 1);
	params[2] = folder;
	/* (Songs on their own, and a folder of too many, have no ids: recognition
	 * reads none of their files.) */
	if (!axis_db_conn_exec(conn, "SELECT id, stamp, files_read AND state <> 'pending' FROM music_disk_unit"
	        " WHERE root_id = $2::bigint AND path = $3 AND kind = 'album' AND $1::bigint = ANY (file_ids) FOR UPDATE", 3,
	        params, &unit, error))
		return FALSE;
	if (axis_db_result_get_n_rows(unit) == 0)
		return TRUE;
	params[0] = axis_db_result_get_text(unit, 0, 0);
	/* (In the order of the stamp's files, by id.) */
	if (!axis_db_conn_exec(conn, "SELECT f.id, f.size, f.inode, coalesce(f.mtime_sec, 0), coalesce(f.mtime_nsec, 0)"
	        " FROM music_disk_unit u JOIN library_file f ON f.id = ANY (u.file_ids) AND f.state = 'present'"
	        " WHERE u.id = $1::bigint ORDER BY f.id", 1, params, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		AxisMusicDiskFile file = { row_int(rows, i, 0), row_int(rows, i, 1), row_int(rows, i, 2), row_int(rows, i, 3),
			row_int(rows, i, 4) };

		g_array_append_val(after, file);
		g_array_append_val(before, file);
		if (file.id == was->id)
			g_array_index(before, AxisMusicDiskFile, i) = *was;
	}
	for (i = 0; i < after->len; i++) {
		if (g_array_index(after, AxisMusicDiskFile, i).id == was->id)
			now = &g_array_index(after, AxisMusicDiskFile, i);
	}
	if (now == NULL)
		return TRUE;
	if (!store_read(conn, now, info, NULL, error))
		return FALSE;
	/* Recognition has the folder still to read, or is reading it: what it read
	 * of this file before may be stored over the row above, and only its next
	 * look, for which the stamp stays, puts that right. */
	if (!row_bool(unit, 0, 2))
		return TRUE;
	/* Only over the stamp of the folder as it was but for this file: with any
	 * other, another of its files changed too, or one went, and recognition
	 * has that to look at. */
	old_stamp = axis_music_disk_stamp((const AxisMusicDiskFile *)(gpointer)before->data, before->len, "album");
	if (g_strcmp0(old_stamp, axis_db_result_get_text(unit, 0, 1)) != 0)
		return TRUE;
	new_stamp = axis_music_disk_stamp((const AxisMusicDiskFile *)(gpointer)after->data, after->len, "album");
	params[1] = new_stamp;
	if (!axis_db_conn_exec(conn, "UPDATE music_disk_unit u SET stamp = $2, has_release_id = u.files_read AND EXISTS"
	        " (SELECT 1 FROM music_disk_file m WHERE m.file_id = ANY (u.file_ids) AND m.release_id IS NOT NULL)"
	        " WHERE u.id = $1::bigint", 2, params, NULL, error))
		return FALSE;
	*kept = TRUE;
	return TRUE;
}

/*
 * The folder @unit_id waits: tried again after a while, with @problem shown
 * on Music on disk.  @count: the try is counted (a file that could not be
 * opened, a look-up MusicBrainz could not answer), and the wait grows; a
 * disk that is away is not the folder's, and is not counted.  (MusicBrainz
 * asking Axis to slow down, or not asked at all, leaves the folder as it
 * was: lookup_failed().)  *@attempts: the tries so far.
 */
static gboolean
store_wait(
	AxisMusic    *self,
	gint64        unit_id,
	gboolean      count,
	const gchar  *problem,
	gint         *attempts,
	GError      **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *id = int_text(unit_id);
	g_autofree gchar *why = clean_text(problem, -1, 2000);
	g_autofree gchar *retry = g_strdup_printf("%d", AXIS_MUSIC_IDENTIFY_RETRY_S);
	g_autofree gchar *most = g_strdup_printf("%d", RETRY_MAX_S);
	const gchar *params[5];

	params[0] = id;
	params[1] = count ? "true" : "false";
	params[2] = why;
	params[3] = retry;
	params[4] = most;
	/* (The wait: AXIS_MUSIC_IDENTIFY_RETRY_S, doubled for each try counted
	 * before this one, at most RETRY_MAX_S.) */
	if (!axis_db_pool_exec(self->pool, "UPDATE music_disk_unit SET attempts = least(attempts + CASE WHEN $2::boolean"
	        " THEN 1 ELSE 0 END, 1000), problem = $3, retry_after = now() + least($4::bigint * power(2, greatest(least("
	        " attempts + CASE WHEN $2::boolean THEN 1 ELSE 0 END, 30) - 1, 0))::bigint, $5::bigint)"
	        " * interval '1 second' WHERE id = $1::bigint RETURNING attempts", 5, params, &result, error))
		return FALSE;
	if (attempts != NULL)
		*attempts = axis_db_result_get_n_rows(result) > 0 ? (gint)row_int(result, 0, 0) : 0;
	return TRUE;
}

/* "01 - Copperfen Nights.flac, 02 - Lantern Weather.flac and 3 more". */
static gchar *
names_said(GPtrArray *names)
{
	GString *out = g_string_new(NULL);
	guint i;

	for (i = 0; i < names->len && i < NAMES_SAID; i++) {
		if (i > 0)
			g_string_append(out, i + 1 == names->len ? " and " : ", ");
		g_string_append(out, g_ptr_array_index(names, i));
	}
	if (names->len > NAMES_SAID)
		g_string_append_printf(out, " and %u more", names->len - NAMES_SAID);
	return g_string_free(out, FALSE);
}

/* @count of @total files and the verb that follows them, @one for one file
 * and @more for more: "3 of the folder's 12 files differ", "1 of the
 * folder's 12 files differs", and "the folder's one file differs" when the
 * folder has one; @whose ("the folder's", "its", "this folder's") as it
 * reads inside a sentence, its first letter upper case for @start. */
static gchar *
files_counted(
	guint        count,
	guint        total,
	const gchar *whose,
	const gchar *one,
	const gchar *more,
	gboolean     start
){
	gchar *out;

	if (count == 1 && total == 1)
		out = g_strdup_printf("%s one file %s", whose, one);
	else
		out = g_strdup_printf("%u of %s %u files %s", count, whose, total, count == 1 ? one : more);
	if (start)
		out[0] = g_ascii_toupper(out[0]);
	return out;
}

/*
 * Reads the files of folder @unit_id that were not read at their size,
 * inode and modification time, then marks it read.  What cannot be done
 * now leaves the folder waiting and the run going on with the others: a
 * disk that is away (tried again later), a file that cannot be opened (its
 * problem recorded, and the folder tried again with a growing wait; after
 * AXIS_MUSIC_IDENTIFY_ATTEMPTS tries it is matched with the files that
 * could be read).  *@stop: the job was cancelled.
 */
static gboolean
read_unit(
	AxisMusic     *self,
	gint64         unit_id,
	GCancellable  *cancellable,
	gboolean      *stop,
	GError       **error
){
	g_autoptr(AxisDbResult) files = NULL;
	g_autoptr(GPtrArray) unopened = g_ptr_array_new_with_free_func(g_free);
	g_autofree gchar *unit = int_text(unit_id);
	g_autofree gchar *first_problem = NULL;
	g_autofree gchar *away = NULL;
	AxisVolumeGuard *guard = NULL;
	const gchar *params[1];
	AxisDbConn *conn;
	gboolean ok = TRUE;
	gint attempts = 0;
	guint i;

	*stop = FALSE;
	params[0] = unit;
	if (!axis_db_pool_exec(self->pool, "SELECT f.id, f.rel_path, f.size, f.inode, r.volume_id, r.rel_path,"
	        " m.file_id IS NOT NULL AND m.size = f.size AND m.inode = f.inode AND m.problem IS NULL"
	        " AND m.mtime_sec IS NOT DISTINCT FROM coalesce(f.mtime_sec, 0)"
	        " AND m.mtime_nsec IS NOT DISTINCT FROM coalesce(f.mtime_nsec, 0),"
	        " coalesce(f.mtime_sec, 0), coalesce(f.mtime_nsec, 0), u.attempts"
	        " FROM music_disk_unit u JOIN library_file f ON f.id = ANY (u.file_ids) AND f.state = 'present'"
	        " JOIN library_root r ON r.id = f.root_id LEFT JOIN music_disk_file m ON m.file_id = f.id"
	        " WHERE u.id = $1::bigint ORDER BY f.id", 1, params, &files, error))
		return FALSE;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	for (i = 0; ok && i < axis_db_result_get_n_rows(files); i++) {
		g_autoptr(AxisMediaInfo) info = NULL;
		g_autoptr(GError) local = NULL;
		const gchar *rel_path = axis_db_result_get_text(files, i, 1);
		const gchar *root_path = axis_db_result_get_text(files, i, 5);
		AxisProbeFile pf;
		AxisMusicDiskFile at;

		attempts = (gint)row_int(files, i, 9);
		if (row_bool(files, i, 6))
			continue;
		at.id = row_int(files, i, 0);
		at.size = row_int(files, i, 2);
		at.inode = row_int(files, i, 3);
		at.mtime_sec = row_int(files, i, 7);
		at.mtime_nsec = row_int(files, i, 8);
		if (g_cancellable_is_cancelled(cancellable)) {
			*stop = TRUE;
			break;
		}
		if (guard == NULL) {
			guard = axis_volume_guard_acquire(self->storage, row_int(files, i, 4), AXIS_VOLUME_INTENT_READ, &local);
			if (guard == NULL) {
				away = g_strdup_printf("Axis could not read the disk this folder is on (%s). It tries again later.",
					local->message);
				break;
			}
		}
		memset(&pf, 0, sizeof(pf));
		pf.fd = -1;
		pf.dir_fd = -1;
		if (!axis_probe_file_open(guard, root_path != NULL ? root_path : "", rel_path, &pf, &local)) {
			/* (Gone, or not a regular file: what is there is read once the
			 * next scan has it.  One that cannot be opened is that file's
			 * problem, and the others are read; the disk going away is the
			 * folder's, tried again later.) */
			if (g_error_matches(local, G_IO_ERROR, G_IO_ERROR_NOT_FOUND)) {
				ok = store_read(conn, &at, NULL, NULL, error);
			} else if (local->domain == G_IO_ERROR) {
				g_message("music: a file of folder %" G_GINT64_FORMAT " cannot be opened: %s", unit_id, local->message);
				g_ptr_array_add(unopened, shown_of(rel_path != NULL ? last_of(rel_path) : ""));
				if (first_problem == NULL)
					first_problem = g_strdup(local->message);
				ok = store_read(conn, &at, NULL, local->message, error);
			} else {
				away = g_strdup_printf("Axis could not read the disk this folder is on (%s). It tries again later.",
					local->message);
				break;
			}
			continue;
		}
		if ((gint64)pf.st.st_size != at.size || (gint64)pf.st.st_ino != at.inode) {
			axis_probe_file_close(&pf);
			ok = store_read(conn, &at, NULL, NULL, error);
			continue;
		}
		ok = axis_probe_inspect_fd(self->probe, pf.fd, at.size, &info, error);
		axis_probe_file_close(&pf);
		if (ok)
			ok = store_read(conn, &at, info, NULL, error);
	}
	if (guard != NULL)
		axis_volume_guard_release(guard);
	axis_db_pool_release(self->pool, conn);
	if (!ok || *stop)
		return ok;
	if (away != NULL) {
		g_message("music: the files of folder %" G_GINT64_FORMAT " are not read now: %s", unit_id, away);
		return store_wait(self, unit_id, FALSE, away, NULL, error);
	}
	/* Files that could not be opened: tried again, with a growing wait,
	 * then the folder is matched with the others. */
	if (unopened->len > 0 && attempts + 1 < AXIS_MUSIC_IDENTIFY_ATTEMPTS) {
		g_autofree gchar *names = names_said(unopened);
		g_autofree gchar *problem = g_strdup_printf("Axis could not open %u of the files (%s): %s. It tries again "
			"later.", unopened->len, names, first_problem);

		return store_wait(self, unit_id, TRUE, problem, NULL, error);
	}
	/* (Its tries begin again for MusicBrainz.) */
	return axis_db_pool_exec(self->pool, "UPDATE music_disk_unit u SET files_read = true, has_release_id = EXISTS"
	        " (SELECT 1 FROM music_disk_file m WHERE m.file_id = ANY (u.file_ids) AND m.release_id IS NOT NULL),"
	        " attempts = 0, retry_after = NULL WHERE u.id = $1::bigint", 1, params, NULL, error);
}

/* ── 3. Matching ────────────────────────────────────────────────── */

typedef struct
{
	gint64  file_id;
	gchar  *name;		/* its own name, as shown */
	gchar  *dir;		/* its folder's name, as shown, for a disc */
	gboolean ok;
	gint64  duration_ms;
	gchar  *codec;
	gint    lossless;	/* tri */
	gint    bit_depth;
	gint    sample_rate;
	gint64  bitrate;
	gint    track;
	gint    track_total;
	gint    disc;
	gint    disc_total;
	gchar  *title;
	gchar  *artist;
	gchar  *album_artist;
	gchar  *album;		/* without a disc's mark (without_disc()) */
	gchar  *date;
	gchar  *release_id;
	gchar  *group_id;
	gchar  *recording_id;
} DiskFile;

static void
disk_file_clear(DiskFile *file)
{
	g_free(file->name);
	g_free(file->dir);
	g_free(file->codec);
	g_free(file->title);
	g_free(file->artist);
	g_free(file->album_artist);
	g_free(file->album);
	g_free(file->date);
	g_free(file->release_id);
	g_free(file->group_id);
	g_free(file->recording_id);
}

typedef struct
{
	gint64  id;		/* meta_music_track */
	gint64  recording;
	gchar  *recording_mbid;
	gint    medium;
	gint    position;
	gint64  length_ms;
	gchar  *title;
} Track;

typedef struct
{
	gint64   id;
	gchar   *mbid;
	gchar   *title;
	gint     year;
	gchar   *date;		/* "2019-04-12", nullable */
	gboolean reference;	/* the group's reference release */
	gboolean plain;		/* official and of audio only: what the import files */
	gint     media;
	gchar   *format;
	GArray  *tracks;	/* Track */
} Release;

static void
track_clear(Track *track)
{
	g_free(track->recording_mbid);
	g_free(track->title);
}

static void
release_free(Release *release)
{
	g_free(release->mbid);
	g_free(release->title);
	g_free(release->date);
	g_free(release->format);
	g_array_unref(release->tracks);
	g_free(release);
}

/* A group weighed: its best release and how its files fit it. */
typedef struct
{
	gint64              title_id;
	gchar              *mbid;
	gchar              *title;
	gchar              *artist;
	gint                year;
	GPtrArray          *releases;	/* Release */
	const Release      *best;
	AxisMusicAssignment fit;
	gboolean            fitted;
	guint               bad;	/* matched tracks that fit by length or title only */
	guint               outliers;	/* of those, by title and number but not by length (outliers_of()) */
	guint               numbers_off;	/* matched files whose number is not their track's */
	gboolean            by_id;	/* a file's release, group or recording id is this group's */
	gboolean            named;	/* by_id, or the tags or the folders' names give its title and artist */
	gint                tried;	/* the second try that found it, from 1 (rule 6), or 0 */
	gboolean            loose;	/* that try was the search for the words in any order */
} Group2;

static void
group2_free(Group2 *g)
{
	g_free(g->mbid);
	g_free(g->title);
	g_free(g->artist);
	if (g->releases != NULL)
		g_ptr_array_unref(g->releases);
	axis_music_assignment_clear(&g->fit);
	g_free(g);
}

/* A folder being matched. */
typedef struct
{
	gint64     id;
	gint64     root_id;
	gchar     *root_name;
	gchar     *path;
	gchar     *shown;
	gchar     *stamp;
	gchar     *name_artist;
	gchar     *name_album;
	gint       name_year;
	gint64     answer;		/* a person's "It is ..." */
	gchar     *search_artist;
	gchar     *search_album;
	gchar     *decided_by;
	gint64     known;		/* the album it was recognized as before */
	gint64     matched;		/* the release it is matched to (load_unit() of a sure folder) */
	GArray    *files;		/* DiskFile, the ones read */
	guint      unread;
	guint      unheard;	/* its files that could not be opened, or read as audio */
	GPtrArray *unopened;	/* the names of its files that could not be opened */
	gint       attempts;
	gchar     *problem;
	/* What the files say of their album, as most say it. */
	gchar     *artist;
	gchar     *album;
	gchar     *release_mbid;
	gboolean   release_wrong;	/* its files do not fit that release (examine()) */
	gchar     *group_mbid;
	gint       year;
	gint       media;
	gint       track_total;	/* "3 of 12": the 12, as most say it, or 0 */
	gboolean   tags_agree;	/* every file that names its album and artist names one, and most do */
	gboolean   two_albums;	/* its files name two albums, or two releases */
	gchar     *second;	/* the words that found its album when the first search found none (rule 6), said */
	/* (Stage 4's import folder.)  What was put into an import folder, which
	 * has no row: what came of it is written here instead (not owned). */
	AxisMusicDropVerdict *drop;
} Unit;

static void
unit_free(Unit *unit)
{
	g_free(unit->root_name);
	g_free(unit->path);
	g_free(unit->shown);
	g_free(unit->stamp);
	g_free(unit->name_artist);
	g_free(unit->name_album);
	g_free(unit->search_artist);
	g_free(unit->search_album);
	g_free(unit->decided_by);
	if (unit->files != NULL)
		g_array_unref(unit->files);
	if (unit->unopened != NULL)
		g_ptr_array_unref(unit->unopened);
	g_free(unit->problem);
	g_free(unit->artist);
	g_free(unit->album);
	g_free(unit->release_mbid);
	g_free(unit->group_mbid);
	g_free(unit->second);
	g_free(unit);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC(Unit, unit_free)

/* The most said of a value among @values (const strings), %NULL for none;
 * *@n: how many said it. */
static const gchar *
most_said(
	GPtrArray *values,
	guint     *n,
	guint     *kinds
){
	g_autoptr(GHashTable) counts = g_hash_table_new(g_str_hash, g_str_equal);
	const gchar *best = NULL;
	guint best_n = 0;
	guint i;

	for (i = 0; i < values->len; i++) {
		const gchar *v = g_ptr_array_index(values, i);
		guint c;

		if (v == NULL)
			continue;
		c = GPOINTER_TO_UINT(g_hash_table_lookup(counts, v)) + 1;
		g_hash_table_insert(counts, (gpointer)v, GUINT_TO_POINTER(c));
		if (c > best_n) {
			best_n = c;
			best = v;
		}
	}
	if (n != NULL)
		*n = best_n;
	if (kinds != NULL)
		*kinds = g_hash_table_size(counts);
	return best;
}

/* How many of @values (folded keys) are the second most said one. */
static guint
second_said(GPtrArray *values)
{
	g_autoptr(GHashTable) counts = g_hash_table_new(g_str_hash, g_str_equal);
	GHashTableIter iter;
	gpointer value;
	guint first = 0;
	guint second = 0;
	guint i;

	for (i = 0; i < values->len; i++) {
		const gchar *v = g_ptr_array_index(values, i);

		if (v != NULL)
			g_hash_table_insert(counts, (gpointer)v, GUINT_TO_POINTER(GPOINTER_TO_UINT(g_hash_table_lookup(counts,
				v)) + 1));
	}
	g_hash_table_iter_init(&iter, counts);
	while (g_hash_table_iter_next(&iter, NULL, &value)) {
		guint c = GPOINTER_TO_UINT(value);

		if (c > first) {
			second = first;
			first = c;
		} else if (c > second) {
			second = c;
		}
	}
	return second;
}

static gchar *
db_text(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	return row_text(result, row, column);
}

/* An album's tag without a disc's mark at its end ("Copperfen Nights (Disc
 * 1)", "Copperfen Nights [CD2]", "Copperfen Nights - Disc 2" are "Copperfen
 * Nights"), and the disc's number in *@disc (0 for none). */
static gchar *
without_disc(
	const gchar *album,
	gint        *disc
){
	static gsize once = 0;
	static GRegex *mark = NULL;
	g_autoptr(GMatchInfo) match = NULL;
	gchar *out = NULL;

	*disc = 0;
	if (album == NULL)
		return NULL;
	if (g_once_init_enter(&once)) {
		mark = g_regex_new("^(.*?\\S)\\s*(?:[-:,]\\s*)?[\\(\\[]?\\s*\\b(?:cd|disc|disk)\\s*([0-9]{1,2})"
			"(?:\\s*(?:of|/)\\s*[0-9]{1,2})?\\s*[\\)\\]]?\\s*$", G_REGEX_CASELESS | G_REGEX_OPTIMIZE, 0, NULL);
		g_once_init_leave(&once, 1);
	}
	if (mark != NULL && g_regex_match(mark, album, 0, &match)) {
		g_autofree gchar *number = g_match_info_fetch(match, 2);

		out = g_match_info_fetch(match, 1);
		*disc = number != NULL ? (gint)g_ascii_strtoll(number, NULL, 10) : 0;
	}
	if (out == NULL || out[0] == '\0') {
		g_free(out);
		*disc = 0;
		return g_strdup(album);
	}
	return out;
}

/* How many of @values (const strings, %NULL for none) are not %NULL. */
static guint
said_by(GPtrArray *values)
{
	guint n = 0;
	guint i;

	for (i = 0; i < values->len; i++)
		n += g_ptr_array_index(values, i) != NULL ? 1 : 0;
	return n;
}

static void unit_sum(Unit *unit);

/* The folder @unit_id and what its files said; %NULL when it is not
 * in @state: "pending", one to match; "sure", one whose release's choice is to
 * be recorded; or "asked", one whose proposed album a page weighs.  Of the last
 * two nothing is written here. */
static Unit *
load_unit(
	AxisMusic    *self,
	gint64        unit_id,
	const gchar  *state,
	GError      **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(AxisDbResult) files = NULL;
	g_autofree gchar *id = int_text(unit_id);
	const gchar *params[2];
	Unit *unit;
	guint i;

	params[0] = id;
	params[1] = state;
	if (!axis_db_pool_exec(self->pool, "SELECT u.root_id, r.name, u.path, u.shown, u.stamp, u.name_artist,"
	        " u.name_album, coalesce(u.name_year, 0), coalesce(u.answer_title_id, 0), u.search_artist, u.search_album,"
	        " u.decided_by, coalesce(u.title_id, 0), u.attempts, u.problem, coalesce(u.release_id, 0)"
	        " FROM music_disk_unit u JOIN library_root r ON r.id = u.root_id WHERE u.id = $1::bigint AND u.state = $2"
	        " AND u.files_read AND u.kind = 'album' AND u.gone_at IS NULL", 2, params, &row, error))
		return NULL;
	if (axis_db_result_get_n_rows(row) == 0)
		return NULL;
	unit = g_new0(Unit, 1);
	unit->id = unit_id;
	unit->root_id = row_int(row, 0, 0);
	unit->root_name = db_text(row, 0, 1);
	unit->path = g_strdup(axis_db_result_get_text(row, 0, 2));
	unit->shown = db_text(row, 0, 3);
	unit->stamp = db_text(row, 0, 4);
	unit->path = unit->path != NULL ? unit->path : g_strdup("");
	/* (Its names read again from its path, and kept: they were read when
	 * the folder was grouped, maybe by an Axis that read less of them.) */
	names_of(unit->path, &unit->name_artist, &unit->name_album, &unit->name_year);
	if (strcmp(state, "pending") == 0) {
		g_autofree gchar *artist = db_text(row, 0, 5);
		g_autofree gchar *album = db_text(row, 0, 6);

		if (g_strcmp0(artist, unit->name_artist) != 0 || g_strcmp0(album, unit->name_album) != 0 ||
		    unit->name_year != (gint)row_int(row, 0, 7)) {
			g_autofree gchar *year = unit->name_year >= 1000 && unit->name_year <= 9999 ?
				g_strdup_printf("%d", unit->name_year) : NULL;
			const gchar *names[4];

			names[0] = id;
			names[1] = unit->name_artist;
			names[2] = unit->name_album;
			names[3] = year;
			if (!axis_db_pool_exec(self->pool, "UPDATE music_disk_unit SET name_artist = $2, name_album = $3,"
			        " name_year = $4::integer WHERE id = $1::bigint", 4, names, NULL, error)) {
				unit_free(unit);
				return NULL;
			}
		}
	}
	unit->answer = row_int(row, 0, 8);
	unit->search_artist = db_text(row, 0, 9);
	unit->search_album = db_text(row, 0, 10);
	unit->decided_by = db_text(row, 0, 11);
	unit->known = row_int(row, 0, 12);
	unit->attempts = (gint)row_int(row, 0, 13);
	unit->problem = db_text(row, 0, 14);
	unit->matched = row_int(row, 0, 15);
	unit->files = g_array_new(FALSE, TRUE, sizeof(DiskFile));
	g_array_set_clear_func(unit->files, (GDestroyNotify)disk_file_clear);
	unit->unopened = g_ptr_array_new_with_free_func(g_free);
	if (!axis_db_pool_exec(self->pool, "SELECT f.id, f.rel_path, m.ok, coalesce(m.duration_ms, 0), m.codec,"
	        " CASE WHEN m.lossless IS NULL THEN -1 WHEN m.lossless THEN 1 ELSE 0 END, coalesce(m.bit_depth, 0),"
	        " coalesce(m.sample_rate, 0), coalesce(m.bitrate, 0), coalesce(m.track, 0), coalesce(m.disc, 0),"
	        " coalesce(m.disc_total, 0), m.title, m.artist, m.album_artist, m.album, m.date, m.release_id,"
	        " m.release_group_id, m.recording_id, coalesce(m.track_total, 0), m.problem IS NOT NULL"
	        " FROM music_disk_unit u JOIN library_file f ON f.id = ANY (u.file_ids) AND f.state = 'present'"
	        " LEFT JOIN music_disk_file m ON m.file_id = f.id AND m.size = f.size AND m.inode = f.inode"
	        " AND m.mtime_sec IS NOT DISTINCT FROM coalesce(f.mtime_sec, 0)"
	        " AND m.mtime_nsec IS NOT DISTINCT FROM coalesce(f.mtime_nsec, 0)"
	        " WHERE u.id = $1::bigint ORDER BY f.rel_path", 1, params, &files, error)) {
		unit_free(unit);
		return NULL;
	}
	for (i = 0; i < axis_db_result_get_n_rows(files); i++) {
		const gchar *rel = axis_db_result_get_text(files, i, 1);
		g_autofree gchar *dir = rel != NULL ? dir_of(rel) : g_strdup("");
		DiskFile file;
		gint disc = 0;

		if (axis_db_result_is_null(files, i, 2)) {
			unit->unread++;
			continue;
		}
		if (row_bool(files, i, 21))
			g_ptr_array_add(unit->unopened, shown_of(rel != NULL ? last_of(rel) : ""));
		if (!row_bool(files, i, 2)) {
			unit->unheard++;
			continue;
		}
		memset(&file, 0, sizeof(file));
		file.file_id = row_int(files, i, 0);
		file.name = shown_of(rel != NULL ? last_of(rel) : "");
		file.dir = strcmp(dir, unit->path) == 0 ? NULL : shown_of(last_of(dir));
		file.ok = TRUE;
		file.duration_ms = row_int(files, i, 3);
		file.codec = db_text(files, i, 4);
		file.lossless = (gint)row_int(files, i, 5);
		file.bit_depth = (gint)row_int(files, i, 6);
		file.sample_rate = (gint)row_int(files, i, 7);
		file.bitrate = row_int(files, i, 8);
		file.track = (gint)row_int(files, i, 9);
		file.disc = (gint)row_int(files, i, 10);
		file.disc_total = (gint)row_int(files, i, 11);
		file.title = db_text(files, i, 12);
		file.artist = db_text(files, i, 13);
		file.album_artist = db_text(files, i, 14);
		/* (An album's tag of one disc of it, "Copperfen Nights (Disc 2)", is
		 * the album's, and says the disc.) */
		file.album = without_disc(axis_db_result_get_text(files, i, 15), &disc);
		if (file.disc <= 0 && disc > 0)
			file.disc = disc;
		file.date = db_text(files, i, 16);
		file.release_id = db_text(files, i, 17);
		file.group_id = db_text(files, i, 18);
		file.recording_id = db_text(files, i, 19);
		file.track_total = (gint)row_int(files, i, 20);
		g_array_append_val(unit->files, file);
	}
	unit_sum(unit);
	return unit;
}

/* What most of the files of @unit say of their album. */
static void
unit_sum(Unit *unit)
{
	g_autoptr(GPtrArray) artists = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GPtrArray) albums = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GPtrArray) shown_albums = g_ptr_array_new();
	g_autoptr(GPtrArray) releases = g_ptr_array_new();
	g_autoptr(GPtrArray) groups = g_ptr_array_new();
	g_autoptr(GPtrArray) totals = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GHashTable) dirs = g_hash_table_new(g_str_hash, g_str_equal);
	const gchar *said;
	guint i;

	/* What most files say of their album. */
	for (i = 0; i < unit->files->len; i++) {
		DiskFile *f = &g_array_index(unit->files, DiskFile, i);
		const gchar *artist = f->album_artist != NULL ? f->album_artist : f->artist;

		g_ptr_array_add(artists, artist != NULL ? axis_music_artist_key(artist) : NULL);
		g_ptr_array_add(albums, f->album != NULL ? axis_music_fold(f->album) : NULL);
		g_ptr_array_add(shown_albums, f->album);
		g_ptr_array_add(releases, f->release_id);
		g_ptr_array_add(groups, f->group_id);
		g_ptr_array_add(totals, f->track_total > 0 ? g_strdup_printf("%d", f->track_total) : NULL);
		if (f->disc_total > unit->media)
			unit->media = f->disc_total;
		if (unit->year <= 0 && f->date != NULL && g_ascii_isdigit(f->date[0]))
			unit->year = (gint)g_ascii_strtoll(f->date, NULL, 10);
		if (f->dir != NULL)
			g_hash_table_add(dirs, f->dir);
	}
	if (unit->media <= 0 && g_hash_table_size(dirs) > 1)
		unit->media = (gint)g_hash_table_size(dirs);
	said = most_said(artists, NULL, NULL);
	for (i = 0; said != NULL && i < unit->files->len; i++) {
		DiskFile *f = &g_array_index(unit->files, DiskFile, i);
		const gchar *key = g_ptr_array_index(artists, i);

		if (key != NULL && strcmp(key, said) == 0) {
			unit->artist = g_strdup(f->album_artist != NULL ? f->album_artist : f->artist);
			break;
		}
	}
	said = most_said(albums, NULL, NULL);
	for (i = 0; said != NULL && i < unit->files->len; i++) {
		const gchar *key = g_ptr_array_index(albums, i);

		if (key != NULL && strcmp(key, said) == 0) {
			unit->album = g_strdup(g_ptr_array_index(shown_albums, i));
			break;
		}
	}
	unit->release_mbid = g_strdup(most_said(releases, NULL, NULL));
	unit->group_mbid = g_strdup(most_said(groups, NULL, NULL));
	/* "3 of 12", when the files that say a number of tracks say one (the
	 * discs of an album may say each its own). */
	{
		guint n = 0;
		guint kinds = 0;
		const gchar *total = most_said(totals, &n, &kinds);

		unit->track_total = total != NULL && kinds == 1 ? (gint)g_ascii_strtoll(total, NULL, 10) : 0;
	}
	/* Whether the tags agree: every file that names an album and an artist
	 * names one, and most files do. */
	{
		guint album_n = 0;
		guint album_kinds = 0;
		guint artist_n = 0;
		guint artist_kinds = 0;

		(void)most_said(albums, &album_n, &album_kinds);
		(void)most_said(artists, &artist_n, &artist_kinds);
		unit->tags_agree = unit->files->len > 0 && album_kinds == 1 && artist_kinds == 1 &&
			2 * said_by(albums) >= unit->files->len && 2 * said_by(artists) >= unit->files->len;
	}
	/* (Kept for the check of two albums in one folder.) */
	{
		guint n_files = unit->files->len;
		guint second_album = second_said(albums);
		guint second_release = second_said(releases);
		guint quarter = MAX(2, (n_files + 3) / 4);

		unit->two_albums = second_album >= quarter || second_release >= quarter;
	}
}

/* Which releases of an album load_releases() takes. */
typedef enum
{
	RELEASES_PLAIN,		/* the official ones of audio only */
	RELEASES_WIDE,		/* of an album that has none such: the official ones with video, else those that
				 * are not official (a bootleg, a promotion) */
	RELEASES_EVERY,		/* every one, whatever it is (how_chosen()) */
	RELEASES_KEPT		/* as RELEASES_EVERY, also one that MusicBrainz no longer lists */
} Releases;

/* The most releases of one album that are read. */
#define RELEASES_READ 200

/* The releases @which of group @title_id the files are matched to (or the
 * release @only alone, when the tags name it), each with its tracks, as the
 * import takes them. */
static gboolean
load_releases(
	AxisDbConn   *conn,
	gint64        title_id,
	const gchar  *only,
	Releases      which,
	GPtrArray   **out,
	GError      **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(AxisDbResult) tracks = NULL;
	g_autoptr(GString) ids = g_string_new("{");
	g_autofree gchar *title = int_text(title_id);
	const gchar *params[4];
	guint i;

	*out = g_ptr_array_new_with_free_func((GDestroyNotify)release_free);
	params[0] = title;
	params[1] = only;
	params[2] = which != RELEASES_PLAIN ? "true" : "false";
	params[3] = which == RELEASES_KEPT ? "true" : "false";
	/* (The tiers: 0 official and audio only, 1 official, 2 any other; the
	 * lowest alone is taken.) */
	if (!axis_db_conn_exec(conn, "SELECT r.id, r.mbid, r.title, coalesce(extract(year FROM r.release_date)::integer, 0),"
	        " r.media_count, (SELECT m.format FROM meta_music_medium m WHERE m.release_id = r.id ORDER BY m.position"
	        " LIMIT 1), to_char(r.release_date, 'YYYY-MM-DD'), coalesce(g.reference_release_id = r.id, false),"
	        " CASE WHEN r.status IS NOT NULL AND r.status <> 'official' THEN 2 WHEN r.audio_only THEN 0 ELSE 1 END AS tier"
	        " FROM meta_music_release r LEFT JOIN meta_music_group g ON g.title_id = r.title_id"
	        " WHERE r.title_id = $1::bigint AND (NOT r.gone OR $4::boolean)"
	        " AND (CASE WHEN $2::text IS NOT NULL THEN r.mbid = $2 ELSE $3::boolean OR (r.audio_only"
	        " AND (r.status IS NULL OR r.status = 'official')) END) ORDER BY tier, r.id"
	        " LIMIT " G_STRINGIFY(RELEASES_READ), 4, params, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		Release *release;

		if (which != RELEASES_EVERY && which != RELEASES_KEPT && row_int(rows, i, 8) != row_int(rows, 0, 8))
			break;
		release = g_new0(Release, 1);
		release->plain = row_int(rows, i, 8) == 0;
		release->id = row_int(rows, i, 0);
		release->mbid = db_text(rows, i, 1);
		release->title = db_text(rows, i, 2);
		release->year = (gint)row_int(rows, i, 3);
		release->media = (gint)row_int(rows, i, 4);
		release->format = db_text(rows, i, 5);
		release->date = db_text(rows, i, 6);
		release->reference = row_bool(rows, i, 7);
		release->tracks = g_array_new(FALSE, TRUE, sizeof(Track));
		g_array_set_clear_func(release->tracks, (GDestroyNotify)track_clear);
		g_ptr_array_add(*out, release);
		g_string_append_printf(ids, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "", release->id);
	}
	g_string_append_c(ids, '}');
	if ((*out)->len == 0)
		return TRUE;
	params[0] = ids->str;
	if (!axis_db_conn_exec(conn, "SELECT t.release_id, t.id, t.recording_id, rec.mbid, t.medium, t.position,"
	        " coalesce(t.length_ms, -1), t.title FROM meta_music_track t"
	        " JOIN meta_music_recording rec ON rec.id = t.recording_id"
	        " WHERE t.release_id = ANY ($1::bigint[]) ORDER BY t.release_id, t.medium, t.position", 1, params, &tracks,
	        error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(tracks); i++) {
		gint64 release_id = row_int(tracks, i, 0);
		Release *release = NULL;
		Track track;
		guint r;

		for (r = 0; r < (*out)->len && release == NULL; r++) {
			Release *candidate = g_ptr_array_index(*out, r);

			if (candidate->id == release_id)
				release = candidate;
		}
		if (release == NULL || release->tracks->len > AXIS_MUSIC_ASSIGN_MAX_TRACKS)
			continue;
		memset(&track, 0, sizeof(track));
		track.id = row_int(tracks, i, 1);
		track.recording = row_int(tracks, i, 2);
		track.recording_mbid = db_text(tracks, i, 3);
		track.medium = (gint)row_int(tracks, i, 4);
		track.position = (gint)row_int(tracks, i, 5);
		track.length_ms = row_int(tracks, i, 6);
		track.title = db_text(tracks, i, 7);
		g_array_append_val(release->tracks, track);
	}
	return TRUE;
}

/* A stored group's title, year, credit and MusicBrainz id. */
static Group2 *
load_group(
	AxisDbConn  *conn,
	gint64       title_id,
	GError     **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *title = int_text(title_id);
	const gchar *params[1];
	Group2 *group;

	params[0] = title;
	if (!axis_db_conn_exec(conn, "SELECT t.title, coalesce(t.year, 0), t.provider_id, (SELECT string_agg("
	        "coalesce(c.credited, ar.name) || coalesce(c.join_phrase, ''), '' ORDER BY c.position)"
	        " FROM meta_music_credit c JOIN meta_music_artist ar ON ar.id = c.artist_id WHERE c.title_id = t.id)"
	        " FROM meta_title t WHERE t.id = $1::bigint AND t.kind = 'album'", 1, params, &row, error))
		return NULL;
	group = g_new0(Group2, 1);
	group->title_id = title_id;
	if (axis_db_result_get_n_rows(row) == 1) {
		group->title = db_text(row, 0, 0);
		group->year = (gint)row_int(row, 0, 1);
		group->mbid = db_text(row, 0, 2);
		group->artist = db_text(row, 0, 3);
	}
	return group;
}

/* The files' facts for the assignment. */
static AxisMusicFileFacts *
file_facts(
	const Unit *unit,
	GPtrArray  *keep
){
	AxisMusicFileFacts *facts = g_new0(AxisMusicFileFacts, MAX(unit->files->len, 1));
	guint i;

	for (i = 0; i < unit->files->len; i++) {
		const DiskFile *f = &g_array_index(unit->files, DiskFile, i);
		gint number = 0;
		gint disc = 0;
		gchar *title = NULL;

		axis_music_name_facts(f->name != NULL ? f->name : "", f->artist, &number, &disc, &title);
		if (title != NULL)
			g_ptr_array_add(keep, title);
		facts[i].length_ms = f->duration_ms > 0 ? f->duration_ms : -1;
		facts[i].number = f->track > 0 ? f->track : number;
		facts[i].disc = f->disc > 0 ? f->disc : disc > 0 ? disc : f->dir != NULL ? disc_of_name(f->dir) : 0;
		facts[i].title = f->title != NULL ? f->title : title;
		facts[i].artist = f->artist;
		facts[i].recording_id = f->recording_id;
	}
	return facts;
}

/* How many of @fit's matched files fit their track only in part (by
 * length and not by title, or the other way).  A length counts as fitting
 * up to the long grace when the file's title and number are the track's
 * (AxisMusicPair.length_fits_anchored, rule 1), and a title close to the
 * track's when the number and the length within the plain grace are
 * (AxisMusicPair.title_fits_anchored, rule 4; design.md section 11). */
static guint
bad_of(const AxisMusicAssignment *fit)
{
	guint bad = 0;
	guint j;

	for (j = 0; j < fit->n_files; j++) {
		const AxisMusicPair *pair = &fit->pairs[j];

		if (pair->track >= 0 && (!pair->title_fits_anchored || !pair->length_fits_anchored))
			bad++;
	}
	return bad;
}

/* How many of @fit's matched files are outliers: their title and number
 * are their track's, and only their length is farther from it than the
 * long grace (a length MusicBrainz has wrong, or a hidden song after the
 * track's end).  Each is also counted by bad_of(). */
static guint
outliers_of(const AxisMusicAssignment *fit)
{
	guint n = 0;
	guint j;

	for (j = 0; j < fit->n_files; j++) {
		const AxisMusicPair *pair = &fit->pairs[j];

		if (pair->track >= 0 && pair->title_fits && pair->number_fits && pair->length_known &&
		    !pair->length_fits_anchored)
			n++;
	}
	return n;
}

/* Whether every file of @fit is a track of its release by its title (its
 * own, or one close to it that rule 4 takes) and by its disc and number. */
static gboolean
all_anchored(const AxisMusicAssignment *fit)
{
	guint j;

	if (fit->n_files == 0 || fit->unmatched > 0)
		return FALSE;
	for (j = 0; j < fit->n_files; j++) {
		if (fit->pairs[j].track < 0 || !fit->pairs[j].title_fits_anchored || !fit->pairs[j].number_fits)
			return FALSE;
	}
	return TRUE;
}

/* Whether release @release is the one the files' tags name. */
static gboolean
is_tagged(
	const Release *release,
	const gchar   *tagged
){
	return tagged != NULL && release != NULL && release->mbid != NULL && g_ascii_strcasecmp(release->mbid, tagged) == 0;
}

/* Whether every track of @fit's release has a file, and every file a
 * track: a release of as many tracks as the folder has files. */
static gboolean
fit_whole(const AxisMusicAssignment *fit)
{
	return fit->n_files > 0 && fit->unmatched == 0 && fit->missing == 0;
}

/*
 * Whether fit @a of release @ra is better than fit @b of release @rb for one
 * folder, by the evidence in this order (design.md section 11): fewer files
 * that are no track (13 files fit the deluxe edition of 15 tracks, not the
 * album of 12); fewer files that fit only in part, an outlier's length
 * counted (an edition whose track really is longer is found); the files'
 * "3 of 12" kept; a release of as many tracks as the folder has files; the
 * release the tags name (@tagged, %NULL for none); a nearer distance;
 * between two as near, the group's reference release, then the earlier,
 * then the shorter.  A length within the long grace of a track that the
 * file's title and number name fits (bad_of()), so 12 files that say "12 of
 * 12", one of them 4 seconds longer than the release of 12 has it, are that
 * release, and not the edition of 30 tracks that has the song at their
 * length.
 */
static gboolean
fit_better(
	const AxisMusicAssignment *a,
	guint                      a_bad,
	const Release             *ra,
	const AxisMusicAssignment *b,
	guint                      b_bad,
	const Release             *rb,
	const gchar               *tagged
){
	if (a->unmatched != b->unmatched)
		return a->unmatched < b->unmatched;
	if (a_bad != b_bad)
		return a_bad < b_bad;
	if (a->total_fits != b->total_fits)
		return a->total_fits > b->total_fits;
	if (fit_whole(a) != fit_whole(b))
		return fit_whole(a);
	if (is_tagged(ra, tagged) != is_tagged(rb, tagged))
		return is_tagged(ra, tagged);
	if (a->distance < b->distance - 0.005 || a->distance > b->distance + 0.005)
		return a->distance < b->distance;
	if (ra->reference != rb->reference)
		return ra->reference;
	if (ra->date != NULL && rb->date != NULL && strcmp(ra->date, rb->date) != 0)
		return strcmp(ra->date, rb->date) < 0;
	if ((ra->date == NULL) != (rb->date == NULL))
		return ra->date != NULL;
	if (ra->tracks->len != rb->tracks->len)
		return ra->tracks->len < rb->tracks->len;
	return a->distance < b->distance;
}

/* Whether a file of @facts and the track of @release @pair matched it to
 * are one song: the same recording id; or the title (or one close to it
 * that its number and length vouch for, rule 4); or, the title being
 * another, the length within the grace with a near distance.  A person's
 * "It is ..." links only those, and the import skips them. */
static gboolean
pair_fits(
	const AxisMusicPair      *pair,
	const AxisMusicFileFacts *facts,
	const Release            *release
){
	const Track *t;

	if (pair->track < 0 || release == NULL || (guint)pair->track >= release->tracks->len)
		return FALSE;
	t = &g_array_index(release->tracks, Track, pair->track);
	if (facts->recording_id != NULL && t->recording_mbid != NULL &&
	    g_ascii_strcasecmp(facts->recording_id, t->recording_mbid) == 0)
		return TRUE;
	if (pair->title_fits_anchored)
		return TRUE;
	return pair->length_fits && facts->length_ms > 0 && t->length_ms > 0 &&
		pair->distance < AXIS_MUSIC_TRACK_DISTANCE_MAX;
}

/* How many of the files a person's "It is ..." links: the songs of @group's
 * best release (pair_fits()). */
static guint
songs_fitting(
	const Group2             *group,
	const AxisMusicFileFacts *facts
){
	guint fits = 0;
	guint i;

	for (i = 0; group->fitted && i < group->fit.n_files; i++)
		fits += pair_fits(&group->fit.pairs[i], &facts[i], group->best) ? 1 : 0;
	return fits;
}

/* Whether the artist @said (a tag, a folder's name) names the album's
 * artist @credit: the same artist, or both Various Artists ("VA" for a
 * compilation). */
static gboolean
artist_names(
	const gchar *said,
	const gchar *credit
){
	return axis_music_artists_same(said, credit) || (axis_music_is_various(said) && axis_music_is_various(credit));
}

/* What the files of @unit say of their album, for the assignment: without
 * the release id they name when their files do not fit that release. */
static void
folder_facts(
	const Unit           *unit,
	AxisMusicFolderFacts *folder
){
	memset(folder, 0, sizeof(*folder));
	folder->artist = unit->artist;
	/* ("s/t" says the album is named as its artist.) */
	folder->album = axis_music_is_self_titled(unit->album) && unit->artist != NULL ? unit->artist : unit->album;
	folder->release_id = unit->release_wrong ? NULL : unit->release_mbid;
	folder->year = unit->year > 0 ? unit->year : -1;
	folder->media = unit->media > 0 ? unit->media : -1;
	folder->various = unit->artist != NULL && axis_music_is_various(unit->artist);
	folder->track_total = unit->track_total;
	folder->present_only = TRUE;
}

/* Release @release of @group for the assignment, into *@rf; its tracks,
 * which *@rf points at (transfer full). */
static AxisMusicTrackFacts *
release_facts(
	const Group2          *group,
	const Release         *release,
	AxisMusicReleaseFacts *rf
){
	AxisMusicTrackFacts *tracks = g_new0(AxisMusicTrackFacts, MAX(release->tracks->len, 1));
	guint j;

	for (j = 0; j < release->tracks->len; j++) {
		const Track *t = &g_array_index(release->tracks, Track, j);

		tracks[j].medium = t->medium;
		tracks[j].position = t->position;
		tracks[j].index = (gint)j + 1;
		tracks[j].length_ms = t->length_ms;
		tracks[j].title = t->title;
		tracks[j].recording_id = t->recording_mbid;
	}
	memset(rf, 0, sizeof(*rf));
	rf->release_id = release->mbid;
	rf->artist = group->artist;
	rf->various = group->artist != NULL && axis_music_is_various(group->artist);
	rf->title = release->title;
	rf->group_title = group->title;
	rf->year = release->year > 0 ? release->year : -1;
	rf->first_year = group->year > 0 ? group->year : -1;
	rf->media = release->media;
	rf->tracks = tracks;
	rf->n_tracks = release->tracks->len;
	return tracks;
}

/*
 * Matches the files to each release of @group, keeping the best
 * (fit_better()).  The tracks a folder has no file of cost nothing: the
 * files a person keeps of an album are judged by how well they fit.  Then
 * what says the folder is this group, beyond its tracks: a release id, a
 * release group id or a recording id of the files that is the group's
 * (@by_id), or tags that agree and give its title and its artist, or the
 * folders' names that give them (@named).
 */
static void
weigh_group(
	const Unit               *unit,
	const AxisMusicFileFacts *facts,
	Group2                   *group
){
	AxisMusicFolderFacts folder;
	guint r;
	guint j;

	folder_facts(unit, &folder);
	if (group->fitted)
		axis_music_assignment_clear(&group->fit);
	group->fitted = FALSE;
	group->best = NULL;
	group->bad = 0;
	group->outliers = 0;
	for (r = 0; r < group->releases->len && r < AXIS_MUSIC_ASSIGN_MAX_CANDIDATES; r++) {
		const Release *release = g_ptr_array_index(group->releases, r);
		g_autofree AxisMusicTrackFacts *tracks = NULL;
		AxisMusicReleaseFacts rf;
		AxisMusicAssignment fit;
		guint bad;

		if (release->tracks->len == 0 || release->tracks->len > AXIS_MUSIC_ASSIGN_MAX_TRACKS)
			continue;
		tracks = release_facts(group, release, &rf);
		if (!axis_music_assign(&folder, facts, unit->files->len, &rf, axis_music_grace_ms(AXIS_MUSIC_SOURCE_NONE),
		        &fit))
			continue;
		bad = bad_of(&fit);
		if (!group->fitted || fit_better(&fit, bad, release, &group->fit, group->bad, group->best,
		        unit->release_mbid)) {
			if (group->fitted)
				axis_music_assignment_clear(&group->fit);
			group->fit = fit;
			group->best = release;
			group->bad = bad;
			group->fitted = TRUE;
		} else {
			axis_music_assignment_clear(&fit);
		}
	}
	group->outliers = group->fitted ? outliers_of(&group->fit) : 0;
	group->numbers_off = 0;
	group->by_id = FALSE;
	for (j = 0; group->fitted && j < group->fit.n_files; j++) {
		const AxisMusicPair *pair = &group->fit.pairs[j];
		const Track *t;

		if (pair->track < 0)
			continue;
		t = &g_array_index(group->best->tracks, Track, pair->track);
		if (facts[j].number > 0 && facts[j].number != t->position && facts[j].number != pair->track + 1)
			group->numbers_off++;
		if (facts[j].recording_id != NULL && t->recording_mbid != NULL &&
		    g_ascii_strcasecmp(facts[j].recording_id, t->recording_mbid) == 0)
			group->by_id = TRUE;
	}
	if (unit->group_mbid != NULL && group->mbid != NULL && g_ascii_strcasecmp(unit->group_mbid, group->mbid) == 0)
		group->by_id = TRUE;
	for (r = 0; unit->release_mbid != NULL && !unit->release_wrong && r < group->releases->len; r++) {
		const Release *release = g_ptr_array_index(group->releases, r);

		if (release->mbid != NULL && g_ascii_strcasecmp(release->mbid, unit->release_mbid) == 0)
			group->by_id = TRUE;
	}
	group->named = group->by_id ||
		(unit->tags_agree && unit->album != NULL && unit->artist != NULL && group->title != NULL &&
		 group->artist != NULL && axis_music_titles_same(unit->album, group->title) &&
		 artist_names(unit->artist, group->artist)) ||
		(unit->name_album != NULL && unit->name_artist != NULL && group->title != NULL && group->artist != NULL &&
		 axis_music_titles_same(unit->name_album, group->title) && artist_names(unit->name_artist, group->artist));
}

/* Whether the files that fit @group's best release only in part are its
 * outliers alone, and few enough to be taken: every file is a track of it by
 * its title and by its disc and number, and at most
 * axis_music_outliers_allowed() of them are farther off by their length
 * than the long grace (design.md section 11). */
static gboolean
outliers_taken(const Group2 *group)
{
	return group->fitted && group->outliers > 0 && group->bad == group->outliers && all_anchored(&group->fit) &&
		group->outliers <= axis_music_outliers_allowed(group->fit.n_files);
}

/* Whether @group fits the folder's files cleanly: every file a track of
 * its best release, each fitting by title and length (a length up to the
 * long grace when the title and number name the track, and the few
 * outliers of outliers_taken()), below the import's two distances. */
static gboolean
group_clean(const Group2 *group)
{
	return group->fitted && group->fit.unmatched == 0 && (group->bad == 0 || outliers_taken(group)) &&
		group->fit.distance < AXIS_MUSIC_ALBUM_DISTANCE_MAX && group->fit.worst < AXIS_MUSIC_TRACK_DISTANCE_MAX;
}

/* (Rule 5.)  Whether @all, an album weighed by every release of its, is
 * better taken for another edition than for @tagged, the release @mbid that
 * the files' tags name, which they fit only with outliers: a complete album
 * is never taken as a part of a larger edition for one length. */
static gboolean
edition_better(
	const Group2 *all,
	const Group2 *tagged,
	const gchar  *mbid
){
	return all->fitted && !is_tagged(all->best, mbid) && (fit_whole(&all->fit) || !fit_whole(&tagged->fit));
}

/* Sure: it fits cleanly, and something beyond its tracks names it. */
static gboolean
group_sure(const Group2 *group)
{
	return group_clean(group) && group->named;
}

/* Whether @group is near enough to be asked about, though it does not fit
 * cleanly: one or two tracks that fit only in part, or one or two files that
 * are no track, or outliers alone above their bound, when most of the files
 * fit well. */
static gboolean
group_near(const Group2 *group)
{
	const AxisMusicAssignment *fit = &group->fit;

	return group->fitted && fit->distance < AXIS_MUSIC_TRACK_DISTANCE_MAX &&
		((fit->unmatched == 0 && group->bad >= 1 && group->bad <= 2) ||
		 (fit->unmatched >= 1 && fit->unmatched <= 2 && group->bad == 0) ||
		 (fit->unmatched == 0 && group->bad > 0 && group->bad == group->outliers && all_anchored(fit))) &&
		fit->matched >= 2 * (group->bad + fit->unmatched) + 1;
}

/*
 * Of two or more groups that are sure, the one the evidence settles, or
 * %NULL when nothing does (a person is asked): the one whose track count
 * the files' "3 of 12" is (an album, not the single of its title track),
 * else the one their track numbers fit, else the one their ids name.
 */
static Group2 *
settle(GPtrArray *sure)
{
	guint pass;
	guint i;

	for (pass = 0; pass < 3; pass++) {
		Group2 *only = NULL;
		guint n = 0;

		for (i = 0; i < sure->len; i++) {
			Group2 *g = g_ptr_array_index(sure, i);
			gboolean yes = pass == 0 ? g->fit.total_fits == 1 : pass == 1 ? g->numbers_off == 0 : g->by_id;

			if (yes) {
				only = g;
				n++;
			}
		}
		if (n == 1)
			return only;
		/* (None, or all: the next evidence decides.  Some but not all:
		 * those it leaves out are not the folder's album.) */
		if (n > 1 && n < sure->len) {
			for (i = sure->len; i > 0; i--) {
				Group2 *g = g_ptr_array_index(sure, i - 1);
				gboolean yes = pass == 0 ? g->fit.total_fits == 1 : pass == 1 ? g->numbers_off == 0 : g->by_id;

				if (!yes)
					g_ptr_array_remove_index(sure, i - 1);
			}
		}
	}
	return NULL;
}

/* "the 2019 CD release (12 tracks)". */
static gchar *
release_words(const Release *release)
{
	g_autofree gchar *year = release->year > 0 ? g_strdup_printf(" %d", release->year) : g_strdup("");
	g_autofree gchar *on = release->format != NULL ? g_strdup_printf(" %s", release->format) : g_strdup("");

	return g_strdup_printf("the%s%s release (%u %s)", year, on, release->tracks->len, release->tracks->len == 1 ?
		"track" : "tracks");
}

/* "Copperfen Nights (2019) by Bo Sample". */
static gchar *
group_words(const Group2 *group)
{
	g_autofree gchar *year = group->year > 0 ? g_strdup_printf(" (%d)", group->year) : g_strdup("");
	g_autofree gchar *by = group->artist != NULL ? g_strdup_printf(" by %s", group->artist) : g_strdup("");

	return g_strdup_printf("%s%s%s", group->title != NULL ? group->title : "an album", year, by);
}

/* Whether an error of the metadata layer means MusicBrainz could not be
 * asked now (the run stops, and the folder waits). */
static gboolean
away(const GError *error)
{
	return error != NULL && error->domain == AXIS_META_ERROR && (error->code == AXIS_META_ERROR_UNAVAILABLE ||
		error->code == AXIS_META_ERROR_RATE_LIMITED || error->code == AXIS_META_ERROR_UNREADABLE ||
		error->code == AXIS_META_ERROR_FAILED || error->code == AXIS_META_ERROR_NO_KEY ||
		error->code == AXIS_META_ERROR_SHARE);
}

/* What came of a folder, written on its row. */
typedef struct
{
	const gchar *state;
	const gchar *code;
	gchar       *reason;
	GArray      *candidates;	/* gint64 */
	gint64       title_id;
	gdouble      distance;
	gdouble      worst;
} Outcome;

static gboolean
store_outcome(
	AxisMusic     *self,
	const Unit    *unit,
	Outcome       *outcome,
	GError       **error
){
	g_autofree gchar *id = int_text(unit->id);
	g_autoptr(GString) candidates = g_string_new("{");
	g_autofree gchar *title = outcome->title_id > 0 ? int_text(outcome->title_id) : NULL;
	g_autofree gchar *distance = outcome->distance >= 0 ? g_strdup_printf("%.4f", outcome->distance) : NULL;
	g_autofree gchar *worst = outcome->worst >= 0 ? g_strdup_printf("%.4f", outcome->worst) : NULL;
	g_autofree gchar *artist = clean_text(unit->artist, -1, 1000);
	g_autofree gchar *album = clean_text(unit->album, -1, 1000);
	g_autofree gchar *year = unit->year >= 1000 && unit->year <= 9999 ? g_strdup_printf("%d", unit->year) : NULL;
	g_autofree gchar *reason = clean_text(outcome->reason, -1, 2000);
	const gchar *params[13];
	guint i;

	/* (What was put into an import folder: the verdict is handed back.) */
	if (unit->drop != NULL) {
		AxisMusicDropVerdict *drop = unit->drop;

		g_free(drop->state);
		g_free(drop->code);
		g_free(drop->reason);
		drop->state = g_strdup(outcome->state);
		drop->code = g_strdup(outcome->code);
		drop->reason = g_strdup(outcome->reason);
		drop->title_id = outcome->title_id;
		if (drop->candidates != NULL)
			g_array_unref(drop->candidates);
		drop->candidates = g_array_new(FALSE, FALSE, sizeof(gint64));
		for (i = 0; outcome->candidates != NULL && i < outcome->candidates->len &&
		     i < AXIS_MUSIC_IDENTIFY_CANDIDATES; i++)
			g_array_append_val(drop->candidates, g_array_index(outcome->candidates, gint64, i));
		return TRUE;
	}
	for (i = 0; outcome->candidates != NULL && i < outcome->candidates->len && i < AXIS_MUSIC_IDENTIFY_CANDIDATES;
	     i++)
		g_string_append_printf(candidates, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "",
			g_array_index(outcome->candidates, gint64, i));
	g_string_append_c(candidates, '}');
	params[0] = id;
	params[1] = unit->stamp;
	params[2] = outcome->state;
	params[3] = outcome->code;
	params[4] = reason;
	params[5] = candidates->str;
	params[6] = title;
	params[7] = distance;
	params[8] = worst;
	params[9] = artist;
	params[10] = album;
	params[11] = year;
	params[12] = mbid_or_null(unit->release_mbid);
	/* (Only while the folder is as it was read: one written again by a new
	 * scan meanwhile is looked at again.) */
	return axis_db_pool_exec(self->pool, "UPDATE music_disk_unit SET state = $3, code = $4, reason = $5,"
	        " candidates = $6::bigint[], title_id = $7::bigint, distance = $8::real, worst = $9::real,"
	        " read_artist = $10, read_album = $11, read_year = $12::integer, read_release_id = $13,"
	        " read_group_id = (SELECT m.release_group_id FROM music_disk_file m WHERE m.file_id = ANY (file_ids)"
	        "   AND m.release_group_id IS NOT NULL GROUP BY 1 ORDER BY count(*) DESC, 1 LIMIT 1),"
	        " answer_title_id = NULL, search_artist = NULL, search_album = NULL, asked_at = NULL,"
	        " looked_at = now(), retry_after = NULL, attempts = 0, problem = NULL,"
	        " " HOW_EMPTY_SQL
	        " WHERE id = $1::bigint AND stamp = $2 AND state = 'pending'", 13, params, NULL, error);
}

/* Whether @path (stored form) may be a folder of an album or an artist as
 * the database keeps them: one name or more, none of them empty, "." or
 * "..", none with a control character, each at most 255 octets and all at
 * most 1024. */
static gboolean
path_ok(const gchar *path)
{
	g_auto(GStrv) parts = NULL;
	guint i;

	if (path == NULL || path[0] == '\0' || strlen(path) > 1024)
		return FALSE;
	parts = g_strsplit(path, "/", -1);
	for (i = 0; parts[i] != NULL; i++) {
		const guchar *p;

		if (parts[i][0] == '\0' || strcmp(parts[i], ".") == 0 || strcmp(parts[i], "..") == 0 ||
		    strlen(parts[i]) > 255)
			return FALSE;
		for (p = (const guchar *)parts[i]; *p != '\0'; p++) {
			if (*p < 0x20)
				return FALSE;
		}
	}
	return TRUE;
}

/* A folder that can be an album's: a good path, below a folder of the
 * Music folder (an import files an album in an artist's folder, so one at
 * the top is no album's folder). */
static gboolean
folder_fits(const gchar *path)
{
	return path_ok(path) && strchr(path, '/') != NULL;
}

/*
 * (Rule B of the second review of pull request 207.)  The album's folder,
 * chosen again over the folders recognized as the album (sure, in the
 * album's library folder), in the open transaction: recorded only when it
 * is beyond doubt, since an import that a person agrees to files the songs
 * the album lacks into it.
 *
 *  - A folder an import filed a song of the album into stays the album's.
 *  - Else the one folder named for the album ("Copperfen Nights", "2019 -
 *    Copperfen Nights", "Bo Sample - Copperfen Nights"); two so named are a
 *    doubt.
 *  - Else the folder holding most of the album's songs present (two at
 *    least, more than half of them, and more than half of its own files).
 *  - Never a folder that holds songs of several albums: one with a file
 *    tagged as another album's song (music_disk_unit.others: a "Greatest
 *    Hits", a playlist's folder), or one named for another album of the
 *    artist that the catalogue has ("Tidewater Almanac"); nor a folder at
 *    the top of the Music folder (folder_fits()).
 *
 * Otherwise the album has no folder (NULL), and its import asks where to
 * file.  A song of the album in another folder is linked to it all the
 * same, as a file the person has.
 */
static gboolean
choose_album_folder(
	AxisDbConn   *conn,
	gint64        album_id,
	gint64        title_id,
	const gchar  *title,
	GError      **error
){
	g_autoptr(AxisDbResult) album = NULL;
	g_autoptr(AxisDbResult) units = NULL;
	g_autoptr(AxisDbResult) others = NULL;
	g_autofree gchar *id = int_text(album_id);
	g_autofree gchar *title_text = int_text(title_id);
	const gchar *chosen = NULL;
	const gchar *params[2];
	gint64 total = 0;
	guint named = 0;
	guint i;

	params[0] = id;
	if (!axis_db_conn_exec(conn, "SELECT a.folder, a.folder IS NOT NULL AND EXISTS (SELECT 1 FROM music_file m"
	        " JOIN library_file lf ON lf.id = m.file_id WHERE m.album_id = a.id AND m.came <> 'identify'"
	        " AND lf.root_id = a.root_id AND lf.state = 'present' AND left(lf.rel_path, length(a.folder) + 1) ="
	        " a.folder || '/'), (SELECT count(*) FROM music_file m JOIN library_file lf ON lf.id = m.file_id"
	        " WHERE m.album_id = a.id AND lf.state = 'present') FROM music_album a WHERE a.id = $1::bigint", 1, params,
	        &album, error))
		return FALSE;
	if (axis_db_result_get_n_rows(album) == 0)
		return TRUE;
	{
		gboolean filed = FALSE;

		axis_db_result_get_boolean(album, 0, 1, &filed);
		if (filed)
			return TRUE;
	}
	total = row_int(album, 0, 2);
	if (!axis_db_conn_exec(conn, "SELECT u.path, u.name_album, u.others, u.files, (SELECT count(*) FROM music_file m"
	        " JOIN library_file lf ON lf.id = m.file_id WHERE m.album_id = $1::bigint AND lf.state = 'present'"
	        " AND lf.id = ANY (u.file_ids)) FROM music_disk_unit u JOIN music_album a ON a.id = u.album_id"
	        " WHERE u.album_id = $1::bigint AND u.state = 'sure' AND u.kind = 'album' AND u.gone_at IS NULL"
	        " AND u.root_id = a.root_id ORDER BY u.path LIMIT 200", 1, params, &units, error))
		return FALSE;
	/* (The artist's other albums that the catalogue has, by title.) */
	params[0] = title_text;
	if (!axis_db_conn_exec(conn, "SELECT DISTINCT t.title FROM meta_title t JOIN meta_music_credit c ON c.title_id = t.id"
	        " WHERE t.kind = 'album' AND t.id <> $1::bigint AND c.artist_id IN (SELECT artist_id FROM meta_music_credit"
	        " WHERE title_id = $1::bigint) LIMIT 2000", 1, params, &others, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(units); i++) {
		const gchar *name = axis_db_result_get_text(units, i, 1);

		if (row_int(units, i, 2) > 0 || !folder_fits(axis_db_result_get_text(units, i, 0)))
			continue;
		if (name != NULL && title != NULL && axis_music_titles_same(name, title)) {
			named++;
			chosen = axis_db_result_get_text(units, i, 0);
		}
	}
	if (named > 1) {
		chosen = NULL;
	} else if (named == 0) {
		for (i = 0; i < axis_db_result_get_n_rows(units); i++) {
			const gchar *name = axis_db_result_get_text(units, i, 1);
			gint64 songs = row_int(units, i, 4);
			gint64 files = row_int(units, i, 3);
			gboolean another = FALSE;
			guint o;

			if (row_int(units, i, 2) > 0 || !folder_fits(axis_db_result_get_text(units, i, 0)) || songs < 2 ||
			    songs * 2 <= total || songs * 2 <= files)
				continue;
			for (o = 0; name != NULL && o < axis_db_result_get_n_rows(others) && !another; o++) {
				const gchar *other = axis_db_result_get_text(others, o, 0);

				another = other != NULL && axis_music_titles_same(name, other);
			}
			if (!another)
				chosen = axis_db_result_get_text(units, i, 0);
		}
	}
	if (g_strcmp0(chosen, axis_db_result_get_text(album, 0, 0)) == 0)
		return TRUE;
	params[0] = id;
	params[1] = chosen;
	return axis_db_conn_exec(conn, "UPDATE music_album SET folder = $2, updated_at = now() WHERE id = $1::bigint", 2,
		params, NULL, error);
}

/* How far apart two lengths are, by @ms rounded to whole seconds: "4
 * seconds", "1 second", and from a minute on in minutes and seconds,
 * "1:45". */
static gchar *
apart_words(gint64 ms)
{
	gint64 s = (ABS(ms) + 500) / 1000;

	if (s >= 60)
		return g_strdup_printf("%" G_GINT64_FORMAT ":%02d", s / 60, (gint)(s % 60));
	return g_strdup_printf("%" G_GINT64_FORMAT " %s", s, s == 1 ? "second" : "seconds");
}

/* "track 12", and on a release of more than one disc "disc 2, track 7". */
static gchar *
track_words(
	const Release *release,
	const Track   *t
){
	if (release->media > 1)
		return g_strdup_printf("disc %d, track %d", t->medium, t->position);
	return g_strdup_printf("track %d", t->position);
}

/*
 * What a recognized folder's reason says of the files whose titles rule 4
 * took (@where: each one's track, track_words(); @quoted: each one's title as
 * the file gives it), or %NULL for none: "Track 8's title tag differs
 * slightly ("Lantern fall").", "The title tags of track 3 ("Saltmere 214") and
 * track 8 ("Lantern fall") differ slightly.", and of more than
 * CLOSE_TITLES_SAID files "The title tags of 5 files differ slightly from
 * their tracks' titles."  @named: a title was read from a file's name, that
 * file having no title tag.
 */
static gchar *
close_words(
	GPtrArray *where,
	GPtrArray *quoted,
	gboolean   named
){
	const gchar *what = named ? "file titles" : "title tags";
	GString *out;
	guint i;

	if (where->len == 0)
		return NULL;
	if (where->len > CLOSE_TITLES_SAID)
		return g_strdup_printf("The %s of %u files differ slightly from their tracks' titles.", what, where->len);
	if (where->len == 1) {
		const gchar *track = g_ptr_array_index(where, 0);
		const gchar *title = g_ptr_array_index(quoted, 0);

		if (named)
			return g_strdup_printf("The title in the file name of %s differs slightly (\"%s\").", track, title);
		return g_strdup_printf("%c%s's title tag differs slightly (\"%s\").", g_ascii_toupper(track[0]), track + 1,
			title);
	}
	out = g_string_new(NULL);
	g_string_append_printf(out, "The %s of ", what);
	for (i = 0; i < where->len; i++) {
		if (i > 0)
			g_string_append(out, i + 1 == where->len ? " and " : ", ");
		g_string_append_printf(out, "%s (\"%s\")", (const gchar *)g_ptr_array_index(where, i),
			(const gchar *)g_ptr_array_index(quoted, i));
	}
	g_string_append(out, " differ slightly.");
	return g_string_free(out, FALSE);
}

/*
 * The question of a folder whose tags name a release its files do not fit,
 * when they fit another of the album (@words, @edition): what they do not
 * fit of the one the tags name (@misfit, misfit_words()) said when known.
 */
static gchar *
release_other_words(
	const gchar *words,
	const gchar *edition,
	const gchar *misfit
){
	if (misfit != NULL)
		return g_strdup_printf("The files match the tracks of %s, %s, and not the release their tags name: %s.",
			words, edition, misfit);
	return g_strdup_printf("The files match the tracks of %s, %s, and not the release their tags name.", words,
		edition);
}

/*
 * (Rule 5.)  What the reason and the history of a folder say when its files
 * fit another edition of the album than the one their tags name: "The
 * files' tags name another edition, which they do not fit: track 8, Example
 * Tide, is 16 seconds longer than on that edition." (@misfit, misfit_words()
 * of the edition the tags name), or without @misfit "... which they fit less
 * closely."
 */
static gchar *
edition_words(const gchar *misfit)
{
	if (misfit != NULL)
		return g_strdup_printf("The files' tags name another edition, which they do not fit: %s.", misfit);
	return g_strdup("The files' tags name another edition, which they fit less closely.");
}

/* ── A release a person chose (R10) ─────────────────────────────── */

/* The songs of the album $1, present or not, with what their files say as
 * recognition last read them; of a file changed since, or that recognition
 * never read, its name and the length of the library's probe, or the one it
 * had when it became the album's.  Then the track each is on, the release of
 * that ($2 is the one its songs are matched to), and the recording that Axis
 * has it as: not that of a track of $2 which no other release of the album
 * has, as nothing but the match itself says that one.  Last the length that
 * it is off its track, and its library folder. */
#define SONGS_SAID_SQL \
	"SELECT f.file_id, lf.rel_path, coalesce(m.duration_ms, p.duration_ms, f.length_ms, 0), coalesce(m.track, 0)," \
	" coalesce(m.disc, 0), m.title, m.artist, m.album, m.recording_id, coalesce(f.track_id, 0)," \
	" coalesce(f.recording_id, 0), lf.state = 'present'," \
	" CASE WHEN t.release_id IS DISTINCT FROM $2::bigint OR EXISTS (SELECT 1 FROM meta_music_track o" \
	"  JOIN meta_music_release r ON r.id = o.release_id AND r.title_id = a.title_id" \
	"  WHERE o.recording_id = t.recording_id AND o.release_id <> t.release_id) THEN c.mbid END," \
	" coalesce(f.length_off_ms, 0), lf.root_id, (SELECT r.name FROM library_root r WHERE r.id = lf.root_id)" \
	" FROM music_file f JOIN music_album a ON a.id = f.album_id JOIN library_file lf ON lf.id = f.file_id" \
	" LEFT JOIN meta_music_track t ON t.id = f.track_id" \
	" LEFT JOIN meta_music_recording c ON c.id = coalesce(t.recording_id, f.recording_id)" \
	" LEFT JOIN music_disk_file m ON m.file_id = lf.id AND m.ok AND m.size = lf.size AND m.inode = lf.inode" \
	"  AND m.mtime_sec IS NOT DISTINCT FROM coalesce(lf.mtime_sec, 0)" \
	"  AND m.mtime_nsec IS NOT DISTINCT FROM coalesce(lf.mtime_nsec, 0)" \
	" LEFT JOIN media_info p ON p.file_id = lf.id AND p.status = 'ok' AND p.file_size = lf.size" \
	"  AND p.inode = lf.inode AND p.mtime_sec = lf.mtime_sec AND p.mtime_nsec = lf.mtime_nsec" \
	"  AND p.duration_ms BETWEEN 0 AND 86399999" \
	" WHERE f.album_id = $1::bigint ORDER BY lf.rel_path"

/* The files of @rows (SONGS_SAID_SQL), as those of one folder. */
static Unit *
songs_said(AxisDbResult *rows)
{
	Unit *songs = g_new0(Unit, 1);
	guint i;

	songs->files = g_array_new(FALSE, TRUE, sizeof(DiskFile));
	g_array_set_clear_func(songs->files, (GDestroyNotify)disk_file_clear);
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		const gchar *rel = axis_db_result_get_text(rows, i, 1);
		g_autofree gchar *dir = dir_of(rel != NULL ? rel : "");
		DiskFile file;
		gint disc = 0;

		memset(&file, 0, sizeof(file));
		file.file_id = row_int(rows, i, 0);
		file.name = shown_of(rel != NULL ? last_of(rel) : "");
		file.dir = dir[0] != '\0' ? shown_of(last_of(dir)) : NULL;
		file.duration_ms = row_int(rows, i, 2);
		file.track = (gint)row_int(rows, i, 3);
		file.disc = (gint)row_int(rows, i, 4);
		file.title = db_text(rows, i, 5);
		file.artist = db_text(rows, i, 6);
		file.album = without_disc(axis_db_result_get_text(rows, i, 7), &disc);
		if (file.disc <= 0 && disc > 0)
			file.disc = disc;
		file.recording_id = db_text(rows, i, 8);
		g_array_append_val(songs->files, file);
	}
	return songs;
}

static void
id_add(
	GString *list,
	gint64   id
){
	g_string_append_printf(list, "%s%" G_GINT64_FORMAT, list->len > 1 ? "," : "", id);
}

/* The index of track @id in @release, or -1. */
static gint
track_at(
	const Release *release,
	gint64         id
){
	guint j;

	for (j = 0; id > 0 && j < release->tracks->len; j++) {
		if (g_array_index(release->tracks, Track, j).id == id)
			return (gint)j;
	}
	return -1;
}

/* Song @i of @rows (SONGS_SAID_SQL) with its folders, and the library folder's
 * name where the songs are in several. */
static gchar *
song_path(
	AxisDbResult *rows,
	guint         i
){
	g_autofree gchar *path = axis_library_name_display(axis_db_result_get_text(rows, i, 1));
	const gchar *root = axis_db_result_get_text(rows, i, 15);
	guint k;

	for (k = 0; root != NULL && k < axis_db_result_get_n_rows(rows); k++) {
		if (row_int(rows, k, 14) != row_int(rows, i, 14))
			return g_strdup_printf("%s: %s", root, path);
	}
	return g_steal_pointer(&path);
}

/* Its file's name, and its folders where another song's file has that name. */
static gchar *
song_name(
	AxisDbResult *rows,
	guint         i
){
	const gchar *name = last_of(axis_db_result_get_text(rows, i, 1));
	guint k;

	for (k = 0; k < axis_db_result_get_n_rows(rows); k++) {
		if (k != i && strcmp(last_of(axis_db_result_get_text(rows, k, 1)), name) == 0)
			return song_path(rows, i);
	}
	return axis_library_name_display(name);
}

/* Its file's name (song_name()); and, where its title says another song than
 * track @against, which @whose words name, both titles. */
static gchar *
song_said(
	AxisDbResult   *rows,
	guint           i,
	const DiskFile *file,
	const Track    *against,
	const gchar    *whose
){
	g_autofree gchar *name = song_name(rows, i);
	g_autofree gchar *own = NULL;
	g_autofree gchar *theirs = NULL;

	if (against == NULL || file->title == NULL)
		return g_steal_pointer(&name);
	own = clean_text(file->title, -1, TITLE_SAID_CHARS);
	theirs = clean_text(against->title, -1, TITLE_SAID_CHARS);
	return g_strdup_printf("%s (its title is \"%s\", and %s is \"%s\")", name, own != NULL ? own : "", whose,
		theirs != NULL ? theirs : "");
}

/* Whether the number of @file is that of track @j of @release, as placing reads
 * it: on its disc, or without one also counted over all discs. */
static gboolean
number_of(
	const AxisMusicFileFacts *file,
	const Release            *release,
	gint                      j
){
	const Track *t = &g_array_index(release->tracks, Track, j);

	return file->number > 0 && ((file->number == t->position && (file->disc <= 0 || file->disc == t->medium)) ||
		(file->disc <= 0 && file->number == j + 1));
}

/* As song_said(), of @song, for which @place has no track: where its title names
 * one track and its number, its disc or its earlier match another, both. */
static gchar *
song_off_said(
	AxisDbResult             *rows,
	guint                     i,
	const DiskFile           *file,
	const AxisMusicPlaceSong *song,
	const Release            *release,
	const AxisMusicPlace     *place
){
	const Track *against = place != NULL && place->against >= 0 ? &g_array_index(release->tracks, Track, place->against) :
		NULL;
	const Track *titled = against != NULL && place->titled >= 0 ? &g_array_index(release->tracks, Track, place->titled) :
		NULL;
	g_autofree gchar *name = NULL;
	g_autofree gchar *where = NULL;
	g_autofree gchar *title = NULL;
	g_autofree gchar *where_other = NULL;
	g_autofree gchar *title_other = NULL;

	if (titled == NULL)
		return song_said(rows, i, file, against, "its earlier match");
	name = song_name(rows, i);
	where = track_words(release, titled);
	title = clean_text(titled->title, -1, TITLE_SAID_CHARS);
	where_other = track_words(release, against);
	title_other = clean_text(against->title, -1, TITLE_SAID_CHARS);
	return g_strdup_printf("%s (its %s is that of %s, \"%s\", and its %s that of %s, \"%s\")", name, file->title != NULL ?
		"title" : "name", where, title != NULL ? title : "", number_of(&song->file, release, place->against) &&
		!number_of(&song->file, release, place->titled) ? "number" : song->file.number <= 0 && song->file.disc ==
		against->medium && song->file.disc != titled->medium ? "disc" : "earlier match", where_other, title_other != NULL ?
		title_other : "");
}

/* The artists of @release's tracks into @tracks (release_facts()): a track's
 * own credit, or the release's where it has none, with a comma between two,
 * whatever joins them there, so that a guest is looked for in one name at a time
 * (axis_music_title_form_track()); %NULL where neither is stored.  For a release that a person chose alone: recognition weighs a track
 * without them. */
static gboolean
credit_tracks(
	AxisDbConn           *conn,
	const Release        *release,
	AxisMusicTrackFacts  *tracks,
	GPtrArray            *keep,
	GError              **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *id = int_text(release->id);
	const gchar *params[1] = { id };
	guint i;

#define CREDIT_OF(owner) \
	"(SELECT string_agg(coalesce(c.credited, ar.name), ', ' ORDER BY c.position)" \
	" FROM meta_music_credit c JOIN meta_music_artist ar ON ar.id = c.artist_id WHERE c." owner ")"
	if (!axis_db_conn_exec(conn, "SELECT t.id, coalesce(" CREDIT_OF("track_id = t.id") ", " CREDIT_OF("release_id ="
	        " t.release_id") ") FROM meta_music_track t WHERE t.release_id = $1::bigint", 1, params, &rows, error))
		return FALSE;
#undef CREDIT_OF
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		const gint at = track_at(release, row_int(rows, i, 0));
		gchar *artist = at >= 0 ? db_text(rows, i, 1) : NULL;

		if (artist == NULL)
			continue;
		g_ptr_array_add(keep, artist);
		tracks[at].artist = artist;
	}
	return TRUE;
}

/* What the tags of @file say of its song, for axis_music_files_one_song(). */
static AxisMusicFileFacts
tagged_facts(const DiskFile *file)
{
	AxisMusicFileFacts facts = { file->duration_ms > 0 ? file->duration_ms : -1, -1, -1, file->title, file->artist,
		file->recording_id };

	return facts;
}

/* A song that a choice puts on another recording, or on none. */
typedef struct
{
	guint    song;		/* its row, and its file in the songs' Unit */
	gint64   from;		/* the recording it was of; less than 0, of none: its file */
	gint64   to;		/* the one it is of now, or its file */
	gint     track;		/* its track of the release now, or -1 */
} Moved;

/* The files of the album's second copies that are copies of something else now
 * that its songs are matched to @release, of which the @moved ones are on another
 * recording than before (@said has their files): each with what it is a copy of
 * now, into the arrays of *@files, *@was and *@now (each "{" and its numbers).
 * A copy goes along with a song to a track of @release only where its own file
 * is that track's by the same rule (axis_music_place_each()), and with one that
 * is on no track now only where the two files are one song by themselves
 * (axis_music_files_one_song()).  Any other whose own file is a track of
 * @release by that rule, also when its song did not move, is a copy of that
 * track's recording: where the album lacks it, recognition takes the file up
 * again as the album's song.  The rest are left copies of what they were: of a
 * recording that the album has no more, so that recognition takes it up as a
 * song of its own (AXIS_MUSIC_COPY_STALE_SQL); or of a song on no track by its
 * file, so that Duplicates takes the two for two songs. */
static gboolean
copies_follow(
	AxisDbConn                   *conn,
	const gchar                  *album,
	const GArray                 *moved,
	const Unit                   *said,
	const Release                *release,
	const AxisMusicReleaseFacts  *rf,
	GString                      *files,
	GString                      *was,
	GString                      *now,
	GError                      **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GPtrArray) keep = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(Unit) copies = NULL;
	g_autofree AxisMusicFileFacts *facts = NULL;
	g_autofree AxisMusicPlaceSong *songs = NULL;
	g_autofree AxisMusicPlace *places = NULL;
	const gchar *params[1] = { album };
	guint i;
	guint k;

	/* (The first nine as SONGS_SAID_SQL has them.) */
	if (!axis_db_conn_exec(conn, "SELECT s.file, coalesce(lf.rel_path, ''), coalesce(m.duration_ms, 0), coalesce(m.track, 0),"
	        " coalesce(m.disc, 0), m.title, m.artist, m.album, m.recording_id, s.recording,"
	        " (SELECT c.mbid FROM meta_music_recording c WHERE c.id = s.recording)"
	        " FROM music_disk_unit u, unnest(u.second_files, u.second_recordings)"
	        " AS s (file, recording) LEFT JOIN library_file lf ON lf.id = s.file"
	        " LEFT JOIN music_disk_file m ON m.file_id = lf.id AND m.ok AND m.size = lf.size AND m.inode = lf.inode"
	        "  AND m.mtime_sec IS NOT DISTINCT FROM coalesce(lf.mtime_sec, 0)"
	        "  AND m.mtime_nsec IS NOT DISTINCT FROM coalesce(lf.mtime_nsec, 0)"
	        " WHERE u.album_id = $1::bigint AND u.state = 'sure'", 1, params, &rows, error))
		return FALSE;
	copies = songs_said(rows);
	facts = file_facts(copies, keep);
	songs = g_new0(AxisMusicPlaceSong, MAX(copies->files->len, 1));
	places = g_new0(AxisMusicPlace, MAX(copies->files->len, 1));
	for (i = 0; i < copies->files->len; i++) {
		songs[i].file = facts[i];
		songs[i].known = axis_db_result_get_text(rows, i, 10);
		songs[i].on = -1;
		songs[i].untagged = g_array_index(copies->files, DiskFile, i).title == NULL;
		places[i].track = -1;
	}
	for (i = 0; i < copies->files->len; i += AXIS_MUSIC_ASSIGN_MAX_FILES)
		(void)axis_music_place_each(songs + i, MIN(copies->files->len - i, (guint)AXIS_MUSIC_ASSIGN_MAX_FILES), rf,
			places + i);
	for (i = 0; i < copies->files->len; i++) {
		const AxisMusicFileFacts copy = tagged_facts(&g_array_index(copies->files, DiskFile, i));

		for (k = 0; k < moved->len; k++) {
			const Moved *move = &g_array_index(moved, Moved, k);
			const AxisMusicFileFacts song = tagged_facts(&g_array_index(said->files, DiskFile, move->song));

			if (move->from != row_int(rows, i, 9) || (move->track >= 0 ? places[i].track != move->track :
			    !axis_music_files_one_song(&song, &copy)))
				continue;
			id_add(files, row_int(rows, i, 0));
			id_add(was, move->from);
			id_add(now, move->to);
			break;
		}
		if (k == moved->len && places[i].track >= 0) {
			const gint64 own = g_array_index(release->tracks, Track, places[i].track).recording;

			if (own != row_int(rows, i, 9)) {
				id_add(files, row_int(rows, i, 0));
				id_add(was, row_int(rows, i, 9));
				id_add(now, own);
			}
		}
	}
	return TRUE;
}

void
axis_music_matched_clear(AxisMusicMatched *matched)
{
	g_clear_pointer(&matched->left, g_ptr_array_unref);
	g_clear_pointer(&matched->copies, g_ptr_array_unref);
	g_clear_pointer(&matched->earlier, g_ptr_array_unref);
	g_clear_pointer(&matched->by_id, g_ptr_array_unref);
	g_clear_pointer(&matched->off, g_ptr_array_unref);
	g_clear_pointer(&matched->away, g_ptr_array_unref);
	memset(matched, 0, sizeof(*matched));
}

/* music_file.track_by, of a song that was put on its track. */
static const gchar *
placed_by_name(AxisMusicPlacedBy by)
{
	switch (by) {
	case AXIS_MUSIC_PLACED_RECORDING:
		return "recording_id";
	case AXIS_MUSIC_PLACED_TITLE:
		return "title_length";
	case AXIS_MUSIC_PLACED_EARLIER:
		return "earlier";
	case AXIS_MUSIC_PLACED_STAYS:
		return "stays";
	case AXIS_MUSIC_PLACED_NOT:
	default:
		return "NULL";
	}
}

/* (Declared in axis-music-private.h.) */
gboolean
axis_music_identify_match_songs(
	AxisDbConn        *conn,
	gint64             album_id,
	gint64             title_id,
	gint64             release_id,
	gboolean           change,
	AxisMusicMatched  *matched,
	GError           **error
){
	g_autoptr(AxisDbResult) named = NULL;
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GPtrArray) releases = NULL;
	g_autoptr(GPtrArray) keep = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(Unit) said = NULL;
	g_autofree AxisMusicFileFacts *facts = NULL;
	g_autofree AxisMusicTrackFacts *tracks = NULL;
	g_autofree AxisMusicPlaceSong *songs = NULL;
	g_autofree AxisMusicPlace *places = NULL;
	g_autofree guint *row_of = NULL;
	g_autofree gboolean *used = NULL;
	g_autofree gchar *album = int_text(album_id);
	g_autofree gchar *wanted = int_text(release_id);
	g_autoptr(GString) files = g_string_new("{");
	g_autoptr(GString) onto = g_string_new("{");
	g_autoptr(GString) recordings = g_string_new("{");
	g_autoptr(GString) lengths = g_string_new("{");
	g_autoptr(GString) before = g_string_new("{");
	g_autoptr(GString) by = g_string_new("{");
	g_autoptr(GArray) moved = g_array_new(FALSE, FALSE, sizeof(Moved));
	g_autoptr(GString) copies = g_string_new("{");
	g_autoptr(GString) was = g_string_new("{");
	g_autoptr(GString) now = g_string_new("{");
	const Release *release = NULL;
	AxisMusicReleaseFacts rf;
	Group2 group;
	const gchar *params[7];
	gboolean placed = FALSE;
	guint n = 0;
	guint i;

	memset(matched, 0, sizeof(*matched));
	matched->left = g_ptr_array_new_with_free_func(g_free);
	matched->copies = g_ptr_array_new_with_free_func(g_free);
	matched->earlier = g_ptr_array_new_with_free_func(g_free);
	matched->by_id = g_ptr_array_new_with_free_func(g_free);
	matched->off = g_ptr_array_new_with_free_func(g_free);
	matched->away = g_ptr_array_new_with_free_func(g_free);
	params[0] = wanted;
	if (!axis_db_conn_exec(conn, "SELECT mbid FROM meta_music_release WHERE id = $1::bigint", 1, params, &named, error))
		return FALSE;
	params[0] = album;
	params[1] = wanted;
	if (!axis_db_conn_exec(conn, SONGS_SAID_SQL, 2, params, &rows, error))
		return FALSE;
	/* (Also one that MusicBrainz no longer lists: the songs of a dropped
	 * choice may be counted against that.) */
	if (axis_db_result_get_n_rows(named) > 0 && !load_releases(conn, title_id, axis_db_result_get_text(named, 0, 0),
	        RELEASES_KEPT, &releases, error))
		return FALSE;
	if (releases != NULL && releases->len > 0)
		release = g_ptr_array_index(releases, 0);

	said = songs_said(rows);
	facts = file_facts(said, keep);
	songs = g_new0(AxisMusicPlaceSong, MAX(said->files->len, 1));
	places = g_new0(AxisMusicPlace, MAX(said->files->len, 1));
	row_of = g_new0(guint, MAX(said->files->len, 1));
	/* (The songs whose file is there; the others wait for it.) */
	for (i = 0; i < said->files->len; i++) {
		if (!row_bool(rows, i, 11)) {
			g_ptr_array_add(matched->away, song_name(rows, i));
			continue;
		}
		songs[n].file = facts[i];
		songs[n].known = axis_db_result_get_text(rows, i, 12);
		songs[n].on = release != NULL ? track_at(release, row_int(rows, i, 9)) : -1;
		songs[n].untagged = g_array_index(said->files, DiskFile, i).title == NULL;
		row_of[n++] = i;
	}
	matched->songs = n;
	matched->too_many = n > AXIS_MUSIC_ASSIGN_MAX_FILES || (release != NULL &&
		release->tracks->len > AXIS_MUSIC_ASSIGN_MAX_TRACKS);
	if (release != NULL) {
		memset(&group, 0, sizeof(group));
		tracks = release_facts(&group, release, &rf);
		if (!credit_tracks(conn, release, tracks, keep, error))
			return FALSE;
		placed = axis_music_place_songs(songs, n, &rf, places);
		used = g_new0(gboolean, MAX(release->tracks->len, 1));
	}
	for (i = 0; i < n; i++) {
		const DiskFile *file = &g_array_index(said->files, DiskFile, row_of[i]);
		const AxisMusicPlace *place = &places[i];
		const gint64 track = row_int(rows, row_of[i], 9);
		const gint64 recording = row_int(rows, row_of[i], 10);
		const Track *t;

		if (songs[i].on < 0)
			g_ptr_array_add(matched->off, song_off_said(rows, row_of[i], file, &songs[i], release, placed ? place : NULL));
		/* (Too many to match, or no track to match to: they stay.) */
		if (!placed ? songs[i].on >= 0 : place->track >= 0)
			matched->on++;
		else if (!placed || place->rival < 0)
			g_ptr_array_add(matched->left, song_off_said(rows, row_of[i], file, &songs[i], release, placed ? place : NULL));
		else if (change || songs[i].on < 0) {
			g_autofree gchar *path = song_path(rows, row_of[i]);
			g_autofree gchar *rival = song_path(rows, row_of[place->rival]);

			g_ptr_array_add(matched->copies, g_strdup_printf("%s (%s is on the track)", path, rival));
		}
		/* (It has no title in its tags, and its name is not the track's, so its
		 * file does not say that it is.) */
		if (placed && place->track >= 0 && (change || songs[i].on == place->track) && !place->pair.title_fits &&
		    (place->by == AXIS_MUSIC_PLACED_EARLIER || place->by == AXIS_MUSIC_PLACED_STAYS))
			g_ptr_array_add(matched->earlier, song_name(rows, row_of[i]));
		/* (Its file names the recording, and has the title of another song.) */
		if (placed && place->track >= 0 && (change || songs[i].on == place->track) && !place->pair.title_fits &&
		    place->by == AXIS_MUSIC_PLACED_RECORDING && file->title != NULL)
			g_ptr_array_add(matched->by_id, song_said(rows, row_of[i], file, &g_array_index(release->tracks, Track,
				place->track), "the track's"));
		if (!placed || !change)
			continue;
		if (place->track < 0) {
			/* On a track of the release that nothing says it is: off it, and
			 * without the recording of it. */
			if (songs[i].on >= 0) {
				id_add(files, file->file_id);
				g_string_append(onto, onto->len > 1 ? ",NULL" : "NULL");
				g_string_append(recordings, recordings->len > 1 ? ",NULL" : "NULL");
				g_string_append(lengths, lengths->len > 1 ? ",NULL" : "NULL");
				g_string_append(before, before->len > 1 ? ",NULL" : "NULL");
				g_string_append(by, by->len > 1 ? ",NULL" : "NULL");
				if (recording > 0) {
					const Moved move = { row_of[i], recording, -file->file_id, -1 };

					g_array_append_val(moved, move);
				}
			}
			continue;
		}
		t = &g_array_index(release->tracks, Track, place->track);
		used[place->track] = TRUE;
		{
			/* (As link_unit() records it.) */
			const AxisMusicPair *pair = &place->pair;
			const gint64 off = pair->title_fits && pair->number_fits && pair->length_known &&
				!pair->length_fits_anchored ? pair->longer_ms : 0;

			if (track == t->id && recording == t->recording && off == row_int(rows, row_of[i], 13))
				continue;
			id_add(files, file->file_id);
			id_add(onto, t->id);
			id_add(before, track);
			g_string_append_printf(by, "%s%s", by->len > 1 ? "," : "", placed_by_name(place->by));
			id_add(recordings, t->recording);
			if (off != 0)
				id_add(lengths, off);
			else
				g_string_append(lengths, lengths->len > 1 ? ",NULL" : "NULL");
		}
		if (recording != t->recording) {
			const Moved move = { row_of[i], recording > 0 ? recording : -file->file_id, t->recording, place->track };

			g_array_append_val(moved, move);
		}
	}
	if (!change || !placed)
		return TRUE;
	/* (A track has one song: one whose file is not there gives its own up to
	 * a song that is there, and the recording with it.) */
	for (i = 0; i < said->files->len; i++) {
		const gint on = row_bool(rows, i, 11) ? -1 : track_at(release, row_int(rows, i, 9));

		if (on >= 0 && used[on]) {
			id_add(files, g_array_index(said->files, DiskFile, i).file_id);
			g_string_append(onto, onto->len > 1 ? ",NULL" : "NULL");
			g_string_append(recordings, recordings->len > 1 ? ",NULL" : "NULL");
			g_string_append(lengths, lengths->len > 1 ? ",NULL" : "NULL");
			g_string_append(before, before->len > 1 ? ",NULL" : "NULL");
			g_string_append(by, by->len > 1 ? ",NULL" : "NULL");
		}
	}
	g_string_append_c(files, '}');
	g_string_append_c(onto, '}');
	g_string_append_c(recordings, '}');
	g_string_append_c(lengths, '}');
	g_string_append_c(before, '}');
	g_string_append_c(by, '}');

	/* A second copy's files are copies of these songs still, by the
	 * recordings that they are now: else the copy would be taken for songs
	 * that the album lacks, and recognized again (AXIS_MUSIC_COPY_STALE_SQL).
	 * The copy of a song that is on no track now, and so of no recording, is a
	 * copy of that song by its file. */
	if (!copies_follow(conn, album, moved, said, release, &rf, copies, was, now, error))
		return FALSE;
	g_string_append_c(copies, '}');
	g_string_append_c(was, '}');
	g_string_append_c(now, '}');
	/* (One song a track, checked row by row: each track is let go first.) */
	params[1] = files->str;
	if (!axis_db_conn_exec(conn, "UPDATE music_file SET track_id = NULL WHERE album_id = $1::bigint"
	        " AND file_id = ANY ($2::bigint[])", 2, params, NULL, error))
		return FALSE;
	params[2] = onto->str;
	params[3] = recordings->str;
	params[4] = lengths->str;
	params[5] = before->str;
	params[6] = by->str;
	/* (track_by: what a file says whose tags Axis wrote is what Axis wrote.
	 * It is no evidence for another track, and what the file said before
	 * holds only for the track that it is on.) */
	if (!axis_db_conn_exec(conn, "UPDATE music_file f SET track_id = x.track, recording_id = x.recording,"
	        " length_off_ms = x.off, track_by = CASE WHEN f.tags <> 'axis' THEN x.by WHEN x.before = x.track"
	        " THEN f.track_by END FROM unnest($2::bigint[], $3::bigint[], $4::bigint[], $5::integer[], $6::bigint[],"
	        " $7::text[]) AS x (file, track, recording, off, before, by)"
	        " WHERE f.album_id = $1::bigint AND f.file_id = x.file", 7, params, NULL,
	        error))
		return FALSE;
	/* (Another song of the album may be of the recording that one gave up.) */
	params[1] = copies->str;
	params[2] = was->str;
	params[3] = now->str;
	return copies->len == 2 || axis_db_conn_exec(conn, "UPDATE music_disk_unit u SET second_recordings = ARRAY(SELECT"
		" coalesce((SELECT x.now FROM unnest($2::bigint[], $3::bigint[], $4::bigint[]) AS x (file, was, now)"
		"  WHERE x.file = s.file AND x.was = s.recording AND (x.now > 0 OR NOT EXISTS (SELECT 1 FROM music_file h"
		"   WHERE h.album_id = u.album_id AND h.recording_id = s.recording)) LIMIT 1), s.recording)"
		" FROM unnest(u.second_files, u.second_recordings) WITH ORDINALITY AS s (file, recording, place) ORDER BY s.place)"
		" WHERE u.album_id = $1::bigint AND u.state = 'sure' AND u.second_files && $2::bigint[]", 4, params, NULL, error);
}

/* A folder's files on the release that a person chose for its album. */
typedef struct
{
	GPtrArray      *releases;
	const Release  *release;	/* the chosen one */
	AxisMusicPlace *files;		/* each file's track of it, by what it says and by the recording it was matched to */
	AxisMusicPlace *tracks;		/* that of the track it was matched to, by what MusicBrainz says of the two */
	GPtrArray      *keep;		/* the text that the facts of its tracks point at */
	gint64         *copy_of;	/* the song of the album on no track of that release that each file is a copy
					 * of: its recording, or, of a song of none, its file (library_file) less than 0;
					 * 0 for no such song */
} OnChosen;

static void
on_chosen_free(OnChosen *self)
{
	if (self == NULL)
		return;
	g_clear_pointer(&self->releases, g_ptr_array_unref);
	g_free(self->files);
	g_free(self->tracks);
	g_clear_pointer(&self->keep, g_ptr_array_unref);
	g_free(self->copy_of);
	g_free(self);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC(OnChosen, on_chosen_free)

/* Which song of the album (@rows, SONGS_SAID_SQL) that is on no track of the
 * chosen release each file of @unit is a copy of, since a copy may be deleted
 * for it: by what the tags of both say, never by a file's name
 * (axis_music_pair_copies(), which bounds the work). */
static void
songs_off(
	OnChosen     *self,
	AxisDbResult *rows,
	const Unit   *unit
){
	g_autoptr(Unit) album = songs_said(rows);
	const guint n = unit->files->len;
	g_autofree AxisMusicFileFacts *songs = g_new0(AxisMusicFileFacts, MAX(album->files->len, 1));
	g_autofree AxisMusicFileFacts *files = g_new0(AxisMusicFileFacts, MAX(n, 1));
	g_autofree guint *row_of = g_new0(guint, MAX(album->files->len, 1));
	g_autofree gint *song_of = g_new0(gint, MAX(n, 1));
	guint n_songs = 0;
	guint i;

	for (i = 0; i < album->files->len; i++) {
		if (track_at(self->release, row_int(rows, i, 9)) >= 0 || !row_bool(rows, i, 11))
			continue;
		songs[n_songs] = tagged_facts(&g_array_index(album->files, DiskFile, i));
		row_of[n_songs++] = i;
	}
	for (i = 0; i < n; i++)
		files[i] = tagged_facts(&g_array_index(unit->files, DiskFile, i));
	axis_music_pair_copies(songs, n_songs, files, n, song_of);
	self->copy_of = g_new0(gint64, MAX(n, 1));
	for (i = 0; i < n; i++) {
		const guint row = song_of[i] >= 0 ? row_of[song_of[i]] : 0;

		if (song_of[i] >= 0)
			self->copy_of[i] = row_int(rows, row, 10) > 0 ? row_int(rows, row, 10) : -row_int(rows, row, 0);
	}
}

/* Which tracks of the release that a person chose for the album (locked) the
 * files of a folder are, which @group's best release fits, into *@out: %NULL
 * when none was chosen, or when it cannot be told. */
static gboolean
on_chosen(
	AxisDbConn                *conn,
	gint64                     album_id,
	const Group2              *group,
	const Unit                *unit,
	const AxisMusicFileFacts  *facts,
	OnChosen                 **out,
	GError                   **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(OnChosen) self = g_new0(OnChosen, 1);
	g_autofree AxisMusicTrackFacts *tracks = NULL;
	g_autofree AxisMusicPlaceSong *songs = NULL;
	g_autofree gchar *album = int_text(album_id);
	const guint n = group->fit.n_files;
	AxisMusicReleaseFacts rf;
	Group2 none;
	const gchar *params[2];
	guint i;

	params[0] = album;
	if (!axis_db_conn_exec(conn, "SELECT r.id, r.mbid FROM music_album a JOIN meta_music_release r"
	        " ON r.id = a.chosen_release_id AND r.title_id = a.title_id WHERE a.id = $1::bigint", 1, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0)
		return TRUE;
	if (!load_releases(conn, group->title_id, axis_db_result_get_text(row, 0, 1), RELEASES_KEPT, &self->releases, error))
		return FALSE;
	if (self->releases->len == 0)
		return TRUE;
	self->release = g_ptr_array_index(self->releases, 0);
	memset(&none, 0, sizeof(none));
	tracks = release_facts(&none, self->release, &rf);
	self->keep = g_ptr_array_new_with_free_func(g_free);
	if (!credit_tracks(conn, self->release, tracks, self->keep, error))
		return FALSE;
	songs = g_new0(AxisMusicPlaceSong, MAX(n, 1));
	self->files = g_new0(AxisMusicPlace, MAX(n, 1));
	self->tracks = g_new0(AxisMusicPlace, MAX(n, 1));
	for (i = 0; i < n; i++) {
		songs[i].file = facts[i];
		songs[i].on = -1;
		songs[i].untagged = g_array_index(unit->files, DiskFile, i).title == NULL;
		if (pair_fits(&group->fit.pairs[i], &facts[i], group->best))
			songs[i].known = g_array_index(group->best->tracks, Track, group->fit.pairs[i].track).recording_mbid;
	}
	if (!axis_music_place_songs(songs, n, &rf, self->files))
		return TRUE;
	for (i = 0; i < n; i++) {
		const gint at = group->fit.pairs[i].track;
		const Track *t = at >= 0 ? &g_array_index(group->best->tracks, Track, at) : NULL;

		memset(&songs[i], 0, sizeof(songs[i]));
		songs[i].on = -1;
		songs[i].file.length_ms = t != NULL ? t->length_ms : -1;
		songs[i].file.number = t != NULL ? t->position : -1;
		songs[i].file.disc = t != NULL ? t->medium : -1;
		songs[i].file.title = t != NULL ? t->title : NULL;
		songs[i].file.recording_id = t != NULL ? t->recording_mbid : NULL;
	}
	if (!axis_music_place_songs(songs, n, &rf, self->tracks))
		return TRUE;
	params[1] = axis_db_result_get_text(row, 0, 0);
	if (!axis_db_conn_exec(conn, SONGS_SAID_SQL, 2, params, &rows, error))
		return FALSE;
	songs_off(self, rows, unit);
	*out = g_steal_pointer(&self);
	return TRUE;
}

/*
 * Whether the album has file @i of a folder, matched to track @t, as a song
 * already.  Where the file is a track of the chosen release by the rule of a
 * choice, by that track's recording alone, whatever other song recognition took
 * it for.  Where it is none, by the recording of @t, or by that of the chosen
 * release's track that @t is.  Or, in either case, as a song that is on no track
 * of that release (songs_off()).  *@held is the recording it is had by, or that
 * song's file, less than 0, as music_disk_unit.second_recordings has it.
 */
static gboolean
chosen_has(
	AxisDbConn                *conn,
	const gchar               *album,
	const OnChosen            *chosen,
	guint                      i,
	const Track               *t,
	gboolean                  *had,
	gint64                    *held,
	GError                   **error
){
	const gint own = chosen->files[i].track;
	const gint at = own >= 0 ? own : chosen->tracks[i].track;
	g_autoptr(AxisDbResult) there = NULL;
	g_autoptr(GString) may = g_string_new("{");
	const gchar *params[2];

	*had = FALSE;
	*held = 0;
	if (own < 0)
		id_add(may, t->recording);
	if (at >= 0)
		id_add(may, g_array_index(chosen->release->tracks, Track, at).recording);
	g_string_append_c(may, '}');
	params[0] = album;
	params[1] = may->str;
	if (!axis_db_conn_exec(conn, "SELECT m.recording_id FROM music_file m JOIN library_file lf ON lf.id = m.file_id"
	        " WHERE m.album_id = $1::bigint AND m.recording_id = ANY ($2::bigint[]) AND lf.state = 'present'"
	        " ORDER BY array_position($2::bigint[], m.recording_id) LIMIT 1", 2, params, &there, error))
		return FALSE;
	if (axis_db_result_get_n_rows(there) > 0) {
		*had = TRUE;
		*held = row_int(there, 0, 0);
		return TRUE;
	}
	*had = chosen->copy_of[i] != 0;
	*held = chosen->copy_of[i];
	return TRUE;
}

/*
 * The album @group added or found, the folder's files that are its tracks
 * as its songs, and the folder sure, in one transaction.  The album's
 * folder is chosen again over the folders recognized as it
 * (choose_album_folder()), and the artist's is the one the folder is in when
 * that is named after the artist.  Only a file that is one of the album's
 * songs by its title, its length or its recording id is linked
 * (pair_fits()); the others are named in the folder's sentence, and those
 * tagged as another album's are counted.  @edition (rule 5, %NULL for
 * none): the files fit another edition of the album than the one their tags
 * name, said in the folder's reason and its history (edition_words()), and
 * the folder's code is edition_other, unless it is a second copy.
 * Unit.second (rule 6) is said there too.  (R10.)  Of an album whose release
 * a person chose, a file is that release's track where on_chosen() says which,
 * and one of a song that the album has on it is a second copy's.
 */
static gboolean
link_unit(
	AxisMusic                *self,
	const Unit               *unit,
	const AxisMusicFileFacts *facts,
	const Group2             *group,
	gboolean                  person,
	const gchar              *edition,
	guint                    *linked,
	GError                  **error
){
	g_autoptr(AxisDbResult) locked = NULL;
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(GPtrArray) unfit = g_ptr_array_new();
	g_autofree gchar *id = int_text(unit->id);
	g_autofree gchar *title = int_text(group->title_id);
	g_autofree gchar *profile = NULL;
	g_autofree gchar *root = int_text(unit->root_id);
	g_autofree gchar *release = int_text(group->best->id);
	g_autofree gchar *artist_folder = NULL;
	g_autofree gchar *album_text = NULL;
	g_autofree gchar *others_text = NULL;
	g_autofree gchar *label = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *words = release_words(group->best);
	g_autofree gchar *distance = g_strdup_printf("%.4f", group->fit.distance);
	g_autofree gchar *worst = g_strdup_printf("%.4f", group->fit.worst);
	g_autofree gchar *reason = NULL;
	g_autofree gchar *left = NULL;
	g_autofree gchar *apart = NULL;
	g_autofree gchar *ed = NULL;
	const gchar *found = unit->second != NULL ? unit->second : "";
	g_autofree gchar *album_words = group_words(group);
	g_autoptr(GString) lengths = g_string_new(NULL);
	g_autoptr(GPtrArray) close_titles = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GPtrArray) close_quoted = g_ptr_array_new_with_free_func(g_free);
	gboolean close_named = FALSE;
	g_autoptr(GString) second_files = g_string_new("{");
	g_autoptr(GString) second_recordings = g_string_new("{");
	guint n_second = 0;
	g_autofree gchar *artist = clean_text(unit->artist, -1, 1000);
	g_autofree gchar *album_tag = clean_text(unit->album, -1, 1000);
	const gchar *params[14];
	const gchar *user = person ? unit->decided_by : NULL;
	guint others = 0;
	const gchar *code;
	gint64 profile_id;

	/* (What was put into an import folder: recognized for sure as the
	 * album; its import does the rest.) */
	if (unit->drop != NULL) {
		g_free(unit->drop->state);
		g_free(unit->drop->code);
		g_free(unit->drop->reason);
		unit->drop->state = g_strdup("sure");
		unit->drop->code = NULL;
		unit->drop->reason = NULL;
		unit->drop->title_id = group->title_id;
		*linked = 0;
		(void)facts;
		return TRUE;
	}
	gint64 album_id = 0;
	g_autoptr(GHashTable) own = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, NULL);
	g_autoptr(OnChosen) chosen = NULL;
	gboolean created = FALSE;
	guint matched = 0;
	guint already = 0;
	guint second;
	guint outliers_said = 0;
	AxisDbConn *conn;
	guint i;

	*linked = 0;
	profile_id = axis_music_default_profile(self, error);
	if (profile_id <= 0) {
		if (error != NULL && *error == NULL)
			g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_FAILED, "there is no format profile");
		return FALSE;
	}
	profile = int_text(profile_id);
	/* The artist's folder, the one it is in, when that one is named after
	 * the album's artist (a folder of a genre or a letter is no artist's).
	 * The album's is chosen once its files are linked. */
	if (path_ok(unit->path)) {
		g_autofree gchar *up = dir_of(unit->path);
		g_autofree gchar *up_name = up[0] != '\0' ? shown_of(last_of(up)) : NULL;

		if (up_name != NULL && path_ok(up) && group->artist != NULL &&
		    (axis_music_artists_same(up_name, group->artist) || (axis_music_is_various(group->artist) &&
		     axis_music_is_various(up_name))))
			artist_folder = g_steal_pointer(&up);
	}
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	if (!axis_db_conn_begin(conn, error))
		goto failed;
	params[0] = id;
	params[1] = unit->stamp;
	if (!axis_db_conn_exec(conn, "SELECT 1 FROM music_disk_unit WHERE id = $1::bigint AND stamp = $2"
	        " AND state = 'pending' FOR UPDATE", 2, params, &locked, error))
		goto failed;
	if (axis_db_result_get_n_rows(locked) == 0) {
		/* (Written again by a scan meanwhile: looked at again later.) */
		axis_db_conn_rollback(conn, NULL);
		axis_db_pool_release(self->pool, conn);
		return TRUE;
	}
	params[0] = title;
	params[1] = profile;
	params[2] = root;
	params[3] = release;
	params[4] = user;
	if (!axis_db_conn_exec(conn, "INSERT INTO music_album (title_id, profile_id, root_id, get_missing,"
	        " matched_release_id, added_how, added_by) VALUES ($1::bigint, $2::bigint, $3::bigint, false,"
	        " $4::bigint, 'on_disk', $5) ON CONFLICT (title_id) DO NOTHING RETURNING id", 5, params, &result, error))
		goto failed;
	if (axis_db_result_get_n_rows(result) == 1) {
		album_id = row_int(result, 0, 0);
		created = TRUE;
	} else {
		g_clear_pointer(&result, axis_db_result_free);
		/* Managed already: its switch and profile stay; its songs are
		 * counted against this release only when a person chose none and it
		 * has none yet. */
		if (!axis_db_conn_exec(conn, "SELECT id FROM music_album WHERE title_id = $1::bigint FOR UPDATE", 1, params,
		        &result, error))
			goto failed;
		if (axis_db_result_get_n_rows(result) != 1) {
			g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_FAILED, "the album could not be added");
			goto failed;
		}
		album_id = row_int(result, 0, 0);
		g_clear_pointer(&result, axis_db_result_free);
		album_text = int_text(album_id);
		params[0] = album_text;
		params[1] = release;
		if (!axis_db_conn_exec(conn, "UPDATE music_album a SET"
		        " matched_release_id = CASE WHEN a.chosen_release_id IS NULL AND NOT EXISTS (SELECT 1 FROM music_file f"
		        " JOIN library_file lf ON lf.id = f.file_id WHERE f.album_id = a.id AND lf.state = 'present')"
		        " THEN $2::bigint ELSE a.matched_release_id END, updated_at = now() WHERE a.id = $1::bigint", 2, params,
		        NULL, error))
			goto failed;
	}
	if (album_text == NULL)
		album_text = int_text(album_id);
	/* Its artist has albums in Axis now, and the folder it is in. */
	params[0] = title;
	params[1] = profile;
	params[2] = root;
	params[3] = user;
	if (!axis_db_conn_exec(conn, "INSERT INTO music_artist (artist_id, profile_id, root_id, added_by)"
	        " SELECT c.artist_id, $2::bigint, $3::bigint, $4::text FROM meta_music_credit c"
	        " JOIN meta_music_artist ar ON ar.id = c.artist_id"
	        " WHERE c.title_id = $1::bigint AND ar.mbid <> '" AXIS_META_MUSIC_VARIOUS_ARTISTS "'"
	        " ORDER BY c.position LIMIT 1 ON CONFLICT (artist_id) DO NOTHING", 4, params, NULL, error))
		goto failed;
	if (artist_folder != NULL) {
		params[1] = root;
		params[2] = artist_folder;
		if (!axis_db_conn_exec(conn, "INSERT INTO music_artist_folder (artist_id, root_id, folder)"
		        " SELECT m.id, $2::bigint, $3::text FROM meta_music_credit c JOIN music_artist m"
		        " ON m.artist_id = c.artist_id JOIN meta_music_artist ar ON ar.id = c.artist_id"
		        " WHERE c.title_id = $1::bigint AND ar.mbid <> '" AXIS_META_MUSIC_VARIOUS_ARTISTS "'"
		        " ORDER BY c.position LIMIT 1 ON CONFLICT (artist_id, root_id) DO NOTHING", 3, params, NULL, error))
			goto failed;
	}
	/* Its files, as its songs: never a second file of a song it has, nor a
	 * file that is another album's.  (A file that is this album's already,
	 * one an import filed into this folder, stays as it is.) */
	{
		g_autoptr(AxisDbResult) mine = NULL;

		params[0] = album_text;
		if (!axis_db_conn_exec(conn, "SELECT file_id FROM music_file WHERE album_id = $1::bigint", 1, params, &mine,
		        error))
			goto failed;
		for (i = 0; i < axis_db_result_get_n_rows(mine); i++) {
			gint64 *file = g_new(gint64, 1);

			*file = row_int(mine, i, 0);
			g_hash_table_add(own, file);
		}
	}
	if (!created && !on_chosen(conn, album_id, group, unit, facts, &chosen, error))
		goto failed;
	for (i = 0; i < group->fit.n_files; i++) {
		const AxisMusicPair *pair = &group->fit.pairs[i];
		const DiskFile *f = &g_array_index(unit->files, DiskFile, i);
		const Track *t;
		gboolean had = FALSE;
		g_autoptr(AxisDbResult) inserted = NULL;
		g_autofree gchar *file = NULL;
		g_autofree gchar *track = NULL;
		g_autofree gchar *recording = NULL;
		g_autofree gchar *depth = NULL;
		g_autofree gchar *rate = NULL;
		g_autofree gchar *bitrate = NULL;
		g_autofree gchar *length = NULL;
		g_autofree gchar *off = NULL;
		const gchar *fp[13];

		if (!pair_fits(pair, &facts[i], group->best)) {
			g_ptr_array_add(unfit, f->name != NULL ? f->name : "a file");
			/* (Tagged as a song of another album: the folder holds songs of
			 * more than one.) */
			if (f->album != NULL && group->title != NULL && !axis_music_titles_same(f->album, group->title))
				others++;
			continue;
		}
		matched++;
		/* A title close to its track's, taken by rule 4: said, as a length
		 * that rule 2 takes is. */
		if (pair->title_fits_anchored && !pair->title_fits) {
			const Track *near = &g_array_index(group->best->tracks, Track, pair->track);
			gchar *quoted = clean_text(facts[i].title, -1, TITLE_SAID_CHARS);

			g_ptr_array_add(close_titles, track_words(group->best, near));
			g_ptr_array_add(close_quoted, quoted != NULL ? quoted : g_strdup(""));
			close_named = close_named || f->title == NULL;
		}
		if (g_hash_table_contains(own, &f->file_id)) {
			already++;
			continue;
		}
		t = &g_array_index(group->best->tracks, Track, pair->track);
		/* An outlier, its title and number its track's and its length far
		 * from it, is that track: the difference is recorded on its link
		 * and said. */
		if (pair->title_fits && pair->number_fits && pair->length_known && !pair->length_fits_anchored) {
			g_autofree gchar *where = track_words(group->best, t);
			g_autofree gchar *by = apart_words(pair->longer_ms);

			off = int_text(pair->longer_ms);
			if (outliers_said < OUTLIERS_SAID)
				g_string_append_printf(lengths, " %c%s, %s, is %s %s than MusicBrainz lists it.",
					g_ascii_toupper(where[0]), where + 1, t->title != NULL ? t->title : "a song", by,
					pair->longer_ms > 0 ? "longer" : "shorter");
			outliers_said++;
		}
		file = int_text(f->file_id);
		if (chosen != NULL) {
			gint64 held = 0;

			if (!chosen_has(conn, album_text, chosen, i, t, &had, &held, error))
				goto failed;
			if (!had && chosen->files[i].track >= 0) {
				const AxisMusicPair *there = &chosen->files[i].pair;

				t = &g_array_index(chosen->release->tracks, Track, chosen->files[i].track);
				g_clear_pointer(&off, g_free);
				if (there->title_fits && there->number_fits && there->length_known && !there->length_fits_anchored)
					off = int_text(there->longer_ms);
			}
			recording = int_text(had ? held : t->recording);
		}
		track = int_text(t->id);
		if (recording == NULL)
			recording = int_text(t->recording);
		depth = f->bit_depth > 0 ? g_strdup_printf("%d", f->bit_depth) : NULL;
		rate = f->sample_rate > 0 ? g_strdup_printf("%d", f->sample_rate) : NULL;
		bitrate = f->bitrate > 0 ? int_text(f->bitrate) : NULL;
		length = f->duration_ms > 0 ? int_text(f->duration_ms) : NULL;
		fp[0] = album_text;
		fp[1] = track;
		fp[2] = recording;
		fp[3] = file;
		fp[4] = format_word(f->codec, f->bit_depth, f->bitrate);
		fp[5] = f->codec;
		fp[6] = f->lossless < 0 ? NULL : f->lossless > 0 ? "true" : "false";
		fp[7] = depth;
		fp[8] = rate;
		fp[9] = bitrate;
		fp[10] = length;
		fp[11] = off;
		fp[12] = NULL;
		if (!had && !axis_db_conn_exec(conn, "INSERT INTO music_file (album_id, track_id, recording_id, file_id, format,"
		        " codec, lossless, bit_depth, sample_rate, bitrate, length_ms, length_off_ms, tags, came) SELECT $1::bigint,"
		        " $2::bigint, $3::bigint, $4::bigint, $5, $6, $7::boolean, $8::integer, $9::integer, $10::bigint,"
		        " $11::integer, $12::integer, 'own', 'identify' WHERE NOT EXISTS (SELECT 1 FROM music_file m JOIN"
		        " library_file lf ON lf.id = m.file_id WHERE m.album_id = $1::bigint AND m.recording_id = $3::bigint"
		        " AND lf.state = 'present') ON CONFLICT DO NOTHING RETURNING id", 12, fp, &inserted, error))
			goto failed;
		if (!had)
			*linked += axis_db_result_get_n_rows(inserted);
		/* (A song the album has in another file: this file is a second
		 * copy's, recorded with the recording it fits, for Duplicates, and
		 * recognized again once the album has no file of that song at all,
		 * AXIS_MUSIC_COPY_STALE_SQL.  Not one that could not be linked for
		 * another reason, which no deletion of the other copy changes, such
		 * as a file linked to another album.) */
		if ((had || axis_db_result_get_n_rows(inserted) == 0) && n_second < 200) {
			g_autoptr(AxisDbResult) there = NULL;

			if (!axis_db_conn_exec(conn, "SELECT 1 FROM music_file m WHERE m.album_id = $1::bigint"
			        " AND (m.recording_id = $2::bigint OR m.file_id = -$2::bigint) AND m.file_id <> $3::bigint"
			        " AND NOT EXISTS (SELECT 1 FROM music_file x WHERE x.file_id = $3::bigint AND x.album_id <> $1::bigint) LIMIT 1", 3,
			        (const gchar *[]){ album_text, recording, file }, &there, error))
				goto failed;
			if (axis_db_result_get_n_rows(there) > 0) {
				g_string_append_printf(second_files, "%s%s", second_files->len > 1 ? "," : "", file);
				g_string_append_printf(second_recordings, "%s%s", second_recordings->len > 1 ? "," : "", recording);
				n_second++;
			}
		}
	}
	g_string_append_c(second_files, '}');
	g_string_append_c(second_recordings, '}');
	second = matched - *linked - already;
	label = axis_music_label_of(conn, group->title_id, error);
	if (label == NULL)
		goto failed;
	if (unfit->len > 0) {
		g_autofree gchar *names = names_said(unfit);

		left = g_strdup_printf(" %u of the files %s, so Axis leaves %s alone: %s.", unfit->len, unfit->len == 1 ?
			"is not a track of it" : "are not tracks of it", unfit->len == 1 ? "it" : "them", names);
	} else {
		left = g_strdup("");
	}
	if (outliers_said > OUTLIERS_SAID)
		g_string_append_printf(lengths, " %u more %s longer or shorter than MusicBrainz lists %s.", outliers_said -
			OUTLIERS_SAID, outliers_said - OUTLIERS_SAID == 1 ? "song is" : "songs are", outliers_said - OUTLIERS_SAID
			== 1 ? "it" : "them");
	/* (Rule 4.)  "Track 8's title tag differs slightly ("Lantern fall")."; a
	 * title read from a file's name, the file having no title tag, is said
	 * so. */
	{
		g_autofree gchar *close = close_words(close_titles, close_quoted, close_named);

		if (close != NULL)
			g_string_append_printf(lengths, " %s", close);
	}
	apart = g_strdup(lengths->str);
	/* (Rule 5: the edition the tags name, which the files do not fit, said
	 * right after the release they were matched to, in the history and the
	 * reason alike.) */
	ed = edition != NULL ? g_strdup_printf(" %s", edition) : g_strdup("");
	if (second == 0) {
		g_autofree gchar *are = files_counted(*linked + already, unit->files->len, "its", "is a song of this album",
			"are this album's songs", TRUE);

		text = g_strdup_printf("%s the folder %s in %s. %s, matched to %s.%s%s%s%s%s", person ? "Linked by hand:" :
			"Recognized", unit->shown, unit->root_name != NULL ? unit->root_name : "the library folder", are, words,
			ed, found, apart, left, created ? " Get this album is off, so Axis does not look for the songs the album lacks "
			"until you turn it on." : "");
	} else {
		g_autofree gchar *match = files_counted(matched, unit->files->len, "its", "matches", "match", TRUE);
		g_autofree gchar *has = second == 1 ? g_strdup(matched == 1 ? "a file for it, so it stays where it is" :
			"a file for 1 of them, so that one stays where it is") : g_strdup_printf("files for %u of them, so these "
			"stay where they are", second);

		text = g_strdup_printf("%s the folder %s in %s. %s %s, and the album already has %s as a second copy.%s%s%s%s",
			person ? "Linked by hand:" : "Recognized", unit->shown, unit->root_name != NULL ? unit->root_name :
			"the library folder", match, words, has, ed, found, left, created ? " Get this album is off, so Axis does not "
			"look for the songs the album lacks until you turn it on." : "");
	}
	/* (Looked at again after an import filed songs into it: no new entry.) */
	if ((*linked > 0 || created || second > 0) &&
	    !axis_music_store_event(conn, album_id, group->title_id, label, "identified", text, user, 0, 0, error))
		goto failed;
	/* A second copy (none of its songs linked: the album has them in
	 * another folder) says so, and its notice ends with its own reason; it
	 * stays a second copy when its files fit another edition than the one
	 * their tags name (Duplicates and AXIS_MUSIC_COPY_STALE_SQL read
	 * second_copy), and the reason says that too. */
	code = *linked == 0 && already == 0 && second > 0 ? "second_copy" : person ? "person" : edition != NULL ?
		"edition_other" : NULL;
	if (second == 0) {
		g_autofree gchar *match = files_counted(matched, unit->files->len, "this folder's", "matches a track of",
			"match tracks of", TRUE);

		reason = g_strdup_printf("%s %s, %s.%s%s%s%s", match, album_words, words, ed, found, apart, left);
	} else {
		g_autofree gchar *songs = second == 1 && unit->files->len == 1 ? g_strdup("a file for this folder's one song") :
			second == 1 ? g_strdup_printf("a file for 1 of this folder's %u songs", unit->files->len) :
			g_strdup_printf("files for %u of this folder's %u songs", second, unit->files->len);

		reason = g_strdup_printf("A second copy: the album already has %s, in another folder.%s%s%s", songs, ed, found, left);
	}
	{
		gchar *cut = clean_text(reason, -1, 2000);

		g_free(reason);
		reason = cut;
	}
	params[0] = id;
	params[1] = title;
	params[2] = release;
	params[3] = album_text;
	params[4] = distance;
	params[5] = worst;
	params[6] = reason;
	params[7] = artist;
	params[8] = album_tag;
	params[9] = mbid_or_null(unit->release_mbid);
	params[10] = code;
	others_text = g_strdup_printf("%u", others);
	params[11] = others_text;
	params[12] = second_files->str;
	params[13] = second_recordings->str;
	if (!axis_db_conn_exec(conn, "UPDATE music_disk_unit SET state = 'sure', code = $11, reason = $7,"
	        " title_id = $2::bigint, release_id = $3::bigint, album_id = $4::bigint, distance = $5::real,"
	        " worst = $6::real, candidates = '{}', read_artist = $8, read_album = $9, read_release_id = $10,"
	        " answer_title_id = NULL, search_artist = NULL, search_album = NULL, asked_at = NULL, looked_at = now(),"
	        " retry_after = NULL, attempts = 0, problem = NULL, others = $12::integer, second_files = $13::bigint[],"
	        " second_recordings = $14::bigint[], " HOW_EMPTY_SQL
	        " WHERE id = $1::bigint", 14, params, NULL, error))
		goto failed;
	if (!choose_album_folder(conn, album_id, group->title_id, group->title, error))
		goto failed;
	if (!axis_db_conn_commit(conn, error))
		goto failed;
	axis_db_pool_release(self->pool, conn);
	return TRUE;

failed:
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	return FALSE;
}

/* What a look-up sent: how many requests, and whether it failed because
 * MusicBrainz was busy until its time was up. */
typedef struct
{
	guint    sent;
	gboolean busy;
	gboolean unconnected;	/* it failed for want of a connection */
	gboolean late;		/* the run's time came before it was done */
} Asked;

/* A look-up about to be made: MusicBrainz busy, it is asked again until
 * @until, the time after which the run starts no look-up. */
static void
ask_until(
	AxisMetaMusicRead *read,
	gint64             until
){
	memset(read, 0, sizeof(*read));
	read->busy_until_us = until;
	read->end_us = until;
}

/* The look-up over, whatever came of it: into *@asked and the run's count. */
static void
asked_done(
	AxisMetaMusicRead        *read,
	Asked                    *asked,
	AxisMusicIdentifyReport  *report
){
	asked->sent = read->requests;
	asked->busy = read->busy;
	asked->late = read->late;
	asked->unconnected = read->unconnected;
	if (read->unconnected)
		report->unconnected++;
	report->sent += read->requests;
	report->answered += read->answered;
	report->turned_away += read->turned_away;
	axis_meta_music_read_clear(read);
}

/* The stored album of MusicBrainz id @mbid, 0 for none. */
static gint64
stored_group(
	AxisMusic    *self,
	const gchar  *mbid,
	GError      **error
){
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[1];

	params[0] = mbid;
	if (!axis_db_pool_exec(self->pool, "SELECT id FROM meta_title WHERE kind = 'album'"
	        " AND provider = '" AXIS_META_MUSICBRAINZ_NAME "' AND provider_id = $1 LIMIT 1", 1, params, &result, error))
		return -1;
	return axis_db_result_get_n_rows(result) > 0 ? row_int(result, 0, 0) : 0;
}

/* The albums a search found that may be the folder's: credited to an
 * artist of the name it gives (when it gives one), of its title.  With
 * @plain (@album is written without its edition, rule 6) a title is compared
 * without its own too ("Saltmere EP" is "Saltmere").  A
 * person's search keeps what it found when none is.  *@asked: what the
 * search sent, whether it worked or not; a busy MusicBrainz is asked again
 * until @until. */
static gboolean
search_groups(
	AxisMusic     *self,
	const gchar   *artist,
	const gchar   *album,
	gboolean       plain,
	gboolean       person,
	gint64         until,
	GCancellable  *cancellable,
	GArray       **kept,
	Asked         *asked,
	AxisMusicIdentifyReport *report,
	GError       **error
){
	g_autoptr(GArray) found = NULL;
	AxisMetaMusicRead read;
	AxisDbConn *conn;
	gboolean ok;
	guint i;

	*kept = g_array_new(FALSE, FALSE, sizeof(gint64));
	ask_until(&read, until);
	ok = axis_meta_music_find_albums(self->meta, artist, album, person, cancellable, &found, &read, error);
	asked_done(&read, asked, report);
	if (!ok)
		return FALSE;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	for (i = 0; i < found->len; i++) {
		gint64 id = g_array_index(found, gint64, i);
		Group2 *group = load_group(conn, id, error);
		g_autofree gchar *less = NULL;
		gboolean fits;
		guint k;
		gboolean seen = FALSE;

		if (group == NULL) {
			axis_db_pool_release(self->pool, conn);
			return FALSE;
		}
		less = plain ? axis_music_less_edition(group->title) : NULL;
		fits = group->title != NULL && (axis_music_titles_same(group->title, album) ||
			(less != NULL && axis_music_titles_same(less, album))) &&
			(artist == NULL || (group->artist != NULL && axis_music_artists_same(group->artist, artist)));
		group2_free(group);
		for (k = 0; k < (*kept)->len; k++)
			seen = seen || g_array_index(*kept, gint64, k) == id;
		if (fits && !seen)
			g_array_append_val(*kept, id);
	}
	axis_db_pool_release(self->pool, conn);
	if ((*kept)->len == 0 && person) {
		for (i = 0; i < found->len && (*kept)->len < AXIS_MUSIC_IDENTIFY_CANDIDATES; i++)
			g_array_append_val(*kept, g_array_index(found, gint64, i));
	}
	return TRUE;
}

/* What a look-up of a folder's came to. */
typedef enum
{
	LOOKED_UP,		/* answered */
	LOOKED_LATER,		/* the run's time is up, or it was cancelled: the folder stays as it is */
	LOOKED_BUSY,		/* MusicBrainz was busy until the run's time was up, each time it was asked: the
				 * folder stays as it is, and the next run starts with it */
	LOOKED_SLOW,		/* MusicBrainz asked this address to slow down: the folder stays as it is, and
				 * the run asks again for it after a pause, or the next run does */
	LOOKED_HELD,		/* nothing reached MusicBrainz (held back after its failures, a pause it asked
				 * for past the request's time, no room in its budget): the folder stays as it
				 * is, and the run stops */
	LOOKED_FAILED		/* it did not answer this folder: counted, the folder waits longer each time */
} Looked;

/*
 * What an error of the metadata layer means for the folder, after a look-up
 * that sent what @asked says.  A refusal before anything was sent is never the
 * folder's, nor MusicBrainz's answer: the back-off after failures, a pause
 * past the request's time, the module off (LOOKED_HELD).  MusicBrainz busy
 * with everyone's requests, asked again at the pace until the run's time was
 * up, is LOOKED_BUSY; a 429, or a 503 with a wait that is this address's,
 * met again by the provider's one repeat, is MusicBrainz asking Axis to slow
 * down (LOOKED_SLOW); neither is a failure.  A
 * failure is what reached MusicBrainz and came back without an answer: a
 * connection that broke after the request was sent, a 5xx without a wait, its own time limit, an answer
 * that cannot be read (LOOKED_FAILED).
 */
static Looked
looked_of(
	const GError  *error,
	GCancellable  *cancellable,
	const Asked   *asked
){
	if (error == NULL)
		return LOOKED_UP;
	if (g_cancellable_is_cancelled(cancellable) || g_error_matches(error, AXIS_META_ERROR, AXIS_META_ERROR_CANCELLED))
		return LOOKED_LATER;
	if (!away(error))
		return LOOKED_UP;
	if (asked->late)
		return LOOKED_LATER;
	/* (No connection to MusicBrainz, so not this folder's: the run ends,
	 * and nothing is counted against it.) */
	if (asked->unconnected)
		return LOOKED_HELD;
	if (asked->sent == 0 || error->code == AXIS_META_ERROR_NO_KEY || error->code == AXIS_META_ERROR_SHARE)
		return LOOKED_HELD;
	if (error->code == AXIS_META_ERROR_RATE_LIMITED)
		return asked->busy ? LOOKED_BUSY : LOOKED_SLOW;
	return LOOKED_FAILED;
}

/*
 * A look-up that did not answer.  Only LOOKED_FAILED is the folder's: it
 * waits for a later run, longer each time, and one MusicBrainz did not
 * answer AXIS_MUSIC_IDENTIFY_ATTEMPTS times in a row is not recognized, with
 * the problem, and a person may search for its album.  Any other leaves the
 * folder as it was: no try counted, no problem, no wait.  *@came: what it
 * came to, for the run (FAILED_IN_A_ROW failures stop it).
 */
static gboolean
lookup_failed(
	AxisMusic                *self,
	const Unit               *unit,
	Looked                    looked,
	const GError             *local,
	gboolean                  others,
	AxisMusicIdentifyReport  *report,
	Looked                   *came,
	GError                  **error
){
	g_autofree gchar *problem = NULL;
	const gchar *said = local != NULL ? local->message : "no answer";
	gint attempts = 0;

	*came = looked;
	if (looked == LOOKED_LATER)
		return TRUE;
	if (looked == LOOKED_BUSY)
		problem = g_strdup("MusicBrainz is busy with everyone's requests, so Axis asks again by itself.");
	else if (looked == LOOKED_SLOW)
		problem = g_strdup_printf("MusicBrainz asked Axis to slow down (%s). Axis asks again later.", said);
	else if (looked == LOOKED_HELD)
		problem = g_strdup_printf("MusicBrainz was not asked (%s). Axis asks again later.", said);
	else
		problem = g_strdup_printf("MusicBrainz did not answer for this folder (%s). Axis asks again later.", said);
	/* (What was put into an import folder waits, and is asked about again
	 * by the import folder's job.) */
	if (unit->drop != NULL) {
		g_free(unit->drop->state);
		g_free(unit->drop->reason);
		unit->drop->state = g_strdup("later");
		unit->drop->reason = g_steal_pointer(&problem);
		report->away = looked != LOOKED_SLOW && looked != LOOKED_BUSY;
		return TRUE;
	}
	if (looked == LOOKED_SLOW) {
		g_debug("music: folder %" G_GINT64_FORMAT ": MusicBrainz asked Axis to slow down: %s", unit->id, said);
		return TRUE;
	}
	if (looked == LOOKED_BUSY) {
		g_debug("music: folder %" G_GINT64_FORMAT " stays as it was: %s", unit->id, said);
		return TRUE;
	}
	report->away = TRUE;
	if (looked == LOOKED_HELD) {
		g_message("music: folder %" G_GINT64_FORMAT " stays as it was: MusicBrainz was not asked: %s", unit->id, said);
		return TRUE;
	}
	g_message("music: folder %" G_GINT64_FORMAT " waits: MusicBrainz did not answer: %s", unit->id, said);
	if (!store_wait(self, unit->id, TRUE, problem, &attempts, error))
		return FALSE;
	/* (Given up on only when MusicBrainz answered for another folder in
	 * this run: when it answers none, it is away, and the folder only
	 * waits longer.) */
	if (attempts >= AXIS_MUSIC_IDENTIFY_ATTEMPTS && others) {
		Outcome outcome;
		gboolean ok;

		memset(&outcome, 0, sizeof(outcome));
		outcome.state = "not_recognized";
		outcome.code = "lookup_failed";
		outcome.distance = -1;
		outcome.worst = -1;
		outcome.reason = g_strdup_printf("MusicBrainz did not answer for this folder %d times in a row (%s). To try "
			"again, search for the album.", attempts, said);
		report->not_recognized++;
		ok = store_outcome(self, unit, &outcome, error);
		g_free(outcome.reason);
		return ok;
	}
	return TRUE;
}

/* Whether the run's time is up: no new look-up is started then. */
static gboolean
time_up(gint64 until)
{
	return until > 0 && g_get_monotonic_time() >= until;
}

/* The ids of @found added to @ids, each once. */
static void
add_ids(
	GArray *ids,
	GArray *found
){
	guint i;
	guint k;

	for (i = 0; found != NULL && i < found->len; i++) {
		gint64 id = g_array_index(found, gint64, i);
		gboolean seen = FALSE;

		for (k = 0; k < ids->len && !seen; k++)
			seen = g_array_index(ids, gint64, k) == id;
		if (!seen)
			g_array_append_val(ids, id);
	}
}

/* The group @title's releases, fetched when they never were, loaded (only
 * @only, when given) and weighed; *@group %NULL with a %LOOKED_ other than
 * %LOOKED_UP in *@looked when MusicBrainz did not answer. */
static gboolean
weigh_title(
	AxisMusic                 *self,
	const Unit                *unit,
	const AxisMusicFileFacts  *facts,
	gint64                     title,
	const gchar               *only,
	gboolean                   person,
	gint64                     until,
	GCancellable              *cancellable,
	AxisMusicIdentifyReport   *report,
	Group2                   **out,
	Looked                    *looked,
	GError                   **local,
	GError                   **error
){
	g_autoptr(AxisDbResult) fetched = NULL;
	g_autofree gchar *title_text = int_text(title);
	const gchar *params[1];
	AxisDbConn *conn;
	Group2 *group;

	*out = NULL;
	*looked = LOOKED_UP;
	params[0] = title_text;
	if (only == NULL) {
		if (!axis_db_pool_exec(self->pool, "SELECT 1 FROM meta_music_group WHERE title_id = $1::bigint"
		        " AND releases_fetched_at IS NOT NULL", 1, params, &fetched, error))
			return FALSE;
		if (axis_db_result_get_n_rows(fetched) == 0) {
			AxisMetaMusicRead read;
			Asked asked;
			gboolean ok;

			if (time_up(until)) {
				*looked = LOOKED_LATER;
				return TRUE;
			}
			ask_until(&read, until);
			ok = axis_meta_music_fetch_releases(self->meta, title, person, cancellable, &read, local);
			asked_done(&read, &asked, report);
			if (!ok) {
				*looked = looked_of(*local, cancellable, &asked);
				if (*looked == LOOKED_UP)
					*looked = LOOKED_FAILED;
				return TRUE;
			}
		}
	}
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	group = load_group(conn, title, error);
	if (group == NULL || !load_releases(conn, title, only, RELEASES_PLAIN, &group->releases, error)) {
		if (group != NULL)
			group2_free(group);
		axis_db_pool_release(self->pool, conn);
		return FALSE;
	}
	axis_db_pool_release(self->pool, conn);
	weigh_group(unit, facts, group);
	*out = group;
	return TRUE;
}

/* The first search of a folder's words: its files' tags, or without an album
 * in them the folders' names; what it finds added to @ids; %FALSE with
 * *@local when MusicBrainz did not answer, *@asked what the search sent.
 * (What follows when it finds nothing, the folders' names first:
 * second_tries().) */
static gboolean
search_by_words(
	AxisMusic     *self,
	const Unit    *unit,
	gint64         until,
	GCancellable  *cancellable,
	GArray        *ids,
	gboolean      *searched,
	Asked         *asked,
	AxisMusicIdentifyReport *report,
	GError       **local
){
	const gchar *album = unit->album;
	const gchar *artist = unit->artist;
	g_autoptr(GArray) found = NULL;

	memset(asked, 0, sizeof(*asked));
	if (album == NULL && ids->len == 0) {
		album = unit->name_album;
		artist = unit->name_artist != NULL ? unit->name_artist : unit->artist;
	}
	if (album == NULL)
		return TRUE;
	*searched = TRUE;
	if (!search_groups(self, artist, album, FALSE, FALSE, until, cancellable, &found, asked, report, local))
		return FALSE;
	add_ids(ids, found);
	return TRUE;
}

/* ── The second tries (rule 6; design.md section 11) ────────────── */

/* One further search of a folder whose first found nothing. */
typedef struct
{
	gchar     *artist;	/* nullable */
	gchar     *album;	/* %NULL for the search of the words in any order */
	gboolean   names;	/* the tags alone, or the folders' names alone, give both: they name what is found */
	gboolean   as_is;	/* the folders' names as they are: what it finds ends the tries, whatever fits */
	GPtrArray *artists;	/* of that search: the words of the artists it may be by, and of its titles */
	GPtrArray *albums;
} Try;

static void
try_free(Try *t)
{
	g_free(t->artist);
	g_free(t->album);
	if (t->artists != NULL)
		g_ptr_array_unref(t->artists);
	if (t->albums != NULL)
		g_ptr_array_unref(t->albums);
	g_free(t);
}

/* "Copperfen Nights by Bo Sample". */
static gchar *
album_by(
	const gchar *album,
	const gchar *artist
){
	return artist != NULL ? g_strdup_printf("%s by %s", album, artist) : g_strdup(album);
}

/* What two searches of the same words have in common. */
static gchar *
search_key(
	const gchar *album,
	const gchar *artist
){
	g_autofree gchar *what = axis_music_fold(album);
	g_autofree gchar *by = axis_music_artist_key(artist);

	return g_strdup_printf("%s\n%s", what != NULL && what[0] != '\0' ? what : album, by != NULL ? by : "");
}

/* The album title that @said (of @artist) means without its edition, or the
 * artist's name for "s/t"; %NULL when it says nothing. */
static gchar *
plain_album(
	const gchar *said,
	const gchar *artist
){
	g_autofree gchar *whole = NULL;
	g_autofree gchar *title = NULL;
	gint disc = 0;

	whole = without_disc(said, &disc);
	title = axis_music_less_edition(whole);
	if (title != NULL && axis_music_is_self_titled(title))
		return artist != NULL && !axis_music_is_various(artist) ? g_strdup(artist) : NULL;
	return title != NULL && title[0] != '\0' ? g_steal_pointer(&title) : NULL;
}

/* The words of @text added to @to, unless they are there. */
static void
add_words(
	GPtrArray *to,
	gchar     *words
){
	guint i;

	for (i = 0; words != NULL && i < to->len; i++) {
		if (strcmp(g_ptr_array_index(to, i), words) == 0) {
			g_free(words);
			return;
		}
	}
	if (words != NULL)
		g_ptr_array_add(to, words);
}

/* A title's words for the search in any order: no edition, no kind of release
 * ("EP"), no part in brackets, and no word that an old tag may have cut
 * off. */
static gchar *
title_search_words(
	const gchar *said,
	const gchar *artist
){
	g_autofree gchar *uncut = axis_music_less_cut_word(said);
	g_autofree gchar *plain = plain_album(uncut, artist);
	g_autofree gchar *core = axis_music_core_title(plain);
	g_autofree gchar *title = axis_music_less_kind(core != NULL && core[0] != '\0' ? core : plain);

	return axis_music_search_words(title);
}

/* A try of an exact title added to @tries, unless its words are an earlier
 * search's (@seen) or it has no title. */
static void
add_try(
	GPtrArray   *tries,
	GHashTable  *seen,
	const gchar *artist,
	gchar       *album,
	gboolean     names,
	gboolean     as_is
){
	const gchar *by = artist != NULL && axis_music_is_various(artist) ? AXIS_MUSIC_VARIOUS_ARTISTS : artist;
	Try *t;

	if (album == NULL)
		return;
	if (!g_hash_table_add(seen, search_key(album, by))) {
		g_free(album);
		return;
	}
	t = g_new0(Try, 1);
	t->artist = g_strdup(by);
	t->album = album;
	t->names = names && by != NULL;
	t->as_is = as_is;
	g_ptr_array_add(tries, t);
}

/*
 * The searches made, in this order, when the first found nothing, none of
 * the words of an earlier one:
 *
 *     The folders' names as they are, when the tags name another title.
 *     What it finds is the folder's candidates, and no other search is made.
 *
 * and, when that finds nothing too, at most these three:
 *
 *  1. What was searched for, without its edition ("(Deluxe Version)", "CD"),
 *     and the artist's name for "s/t".
 *  2. The folders' names in place of the tags', without their edition: the
 *     album's artist where the tags name a song's.
 *  3. The words of either title by either artist, in any order and not as a
 *     phrase, without those that are written in more than one way.  It
 *     needs an artist.
 */
static GPtrArray *
tries_of(const Unit *unit)
{
	GPtrArray *tries = g_ptr_array_new_with_free_func((GDestroyNotify)try_free);
	g_autoptr(GHashTable) seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	const gboolean tagged = unit->album != NULL;
	const gchar *album = tagged ? unit->album : unit->name_album;
	const gchar *artist = tagged ? unit->artist : unit->name_artist != NULL ? unit->name_artist : unit->artist;
	Try *loose;

	if (album == NULL)
		return tries;
	g_hash_table_add(seen, search_key(album, artist));
	if (tagged && unit->name_album != NULL && !axis_music_titles_same(unit->album, unit->name_album))
		add_try(tries, seen, unit->name_artist != NULL ? unit->name_artist : unit->artist, g_strdup(unit->name_album),
			FALSE, TRUE);
	add_try(tries, seen, artist, plain_album(album, artist), tagged ? unit->tags_agree : unit->name_artist != NULL,
		FALSE);
	{
		const gchar *by = unit->name_artist != NULL ? unit->name_artist : unit->artist;

		add_try(tries, seen, by, plain_album(unit->name_album != NULL ? unit->name_album : album, by),
			unit->name_album != NULL && unit->name_artist != NULL, FALSE);
	}
	loose = g_new0(Try, 1);
	loose->artists = g_ptr_array_new_with_free_func(g_free);
	loose->albums = g_ptr_array_new_with_free_func(g_free);
	add_words(loose->albums, title_search_words(album, artist));
	if (unit->name_album != NULL)
		add_words(loose->albums, title_search_words(unit->name_album, unit->name_artist));
	add_words(loose->artists, axis_music_search_words(unit->artist));
	add_words(loose->artists, axis_music_search_words(unit->name_artist));
	/* (One word by one word, too: the first search keeps only an album of
	 * exactly that title, and this one a title with other words beside it;
	 * and the word may not be the first search's, "harbour" of
	 * "L.A.Harbour".) */
	if (loose->albums->len > 0 && loose->artists->len > 0) {
		g_ptr_array_add(loose->albums, NULL);
		g_ptr_array_add(loose->artists, NULL);
		g_ptr_array_add(tries, loose);
	} else {
		try_free(loose);
	}
	return tries;
}

/* An album the search of the words found, and how many more words its title
 * has than were searched for. */
typedef struct
{
	gint64 id;
	guint  more;
} Loose;

static gint
loose_cmp(
	gconstpointer a,
	gconstpointer b
){
	const Loose *x = a;
	const Loose *y = b;

	return x->more < y->more ? -1 : x->more > y->more;
}

/* As search_groups(), of a try of words in any order: the albums whose title
 * has every word of one of its titles, by a credit that has every word of
 * one of its artists, those with the fewest other words first. */
static gboolean
search_loosely(
	AxisMusic                *self,
	const Try                *t,
	gint64                    until,
	GCancellable             *cancellable,
	GArray                  **kept,
	Asked                    *asked,
	AxisMusicIdentifyReport  *report,
	GError                  **error
){
	g_autoptr(GArray) found = NULL;
	g_autoptr(GArray) fits = g_array_new(FALSE, FALSE, sizeof(Loose));
	AxisMetaMusicRead read;
	AxisDbConn *conn;
	gboolean ok;
	guint i;

	*kept = g_array_new(FALSE, FALSE, sizeof(gint64));
	ask_until(&read, until);
	ok = axis_meta_music_find_albums_of_words(self->meta, (const gchar *const *)t->artists->pdata,
		(const gchar *const *)t->albums->pdata, cancellable, &found, &read, error);
	asked_done(&read, asked, report);
	if (!ok)
		return FALSE;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	for (i = 0; i < found->len; i++) {
		Loose one = { g_array_index(found, gint64, i), G_MAXUINT };
		Group2 *group = load_group(conn, one.id, error);
		gboolean by = FALSE;
		guint k;

		if (group == NULL) {
			axis_db_pool_release(self->pool, conn);
			return FALSE;
		}
		for (k = 0; g_ptr_array_index(t->artists, k) != NULL; k++)
			by = by || axis_music_holds_words(group->artist, g_ptr_array_index(t->artists, k), NULL);
		for (k = 0; by && g_ptr_array_index(t->albums, k) != NULL; k++) {
			guint more = 0;

			if (axis_music_holds_words(group->title, g_ptr_array_index(t->albums, k), &more))
				one.more = MIN(one.more, more);
		}
		group2_free(group);
		if (one.more != G_MAXUINT)
			g_array_append_val(fits, one);
	}
	axis_db_pool_release(self->pool, conn);
	/* (g_array_sort() keeps the answer's order of those alike.) */
	g_array_sort(fits, loose_cmp);
	for (i = 0; i < fits->len; i++)
		g_array_append_val(*kept, g_array_index(fits, Loose, i).id);
	return TRUE;
}

/* Whether the folder's tags or its name say a kind of release that @group's
 * title does not ("Harbour Lights EP", "(Live)"): MusicBrainz keeps those as
 * albums of their own, so @group may be another one. */
static gboolean
other_kind(
	const Unit   *unit,
	const Group2 *group
){
	return axis_music_kind_lost(unit->album, group->title) || axis_music_kind_lost(unit->name_album, group->title);
}

/*
 * (Rule 6.)  The second tries of a folder whose first search found nothing,
 * one after another until one brings an album that the files fit cleanly,
 * the folders' names as they are bring any, or none is left.  Of each, at
 * most GROUPS_WEIGHED albums not weighed before are weighed as any is
 * (weigh_title()) and added to @groups; a try only brings them.  An album is
 * named (Group2.named) by a try whose title and artist the tags, or the
 * folders' names, give together; the search of the words in any order names
 * nothing, so what it alone finds is asked about at most, and so is what any
 * other spelling finds when the folder says another kind of release
 * (other_kind()) and no id names it.  *@looked, when it is not LOOKED_UP:
 * what the look-up that did not answer came to (@local), and the folder stays
 * as it is.
 */
static gboolean
second_tries(
	AxisMusic                 *self,
	Unit                      *unit,
	const AxisMusicFileFacts  *facts,
	const GPtrArray           *tries,
	gint64                     until,
	GCancellable              *cancellable,
	AxisMusicIdentifyReport   *report,
	GPtrArray                 *groups,
	Looked                    *looked,
	GError                   **local,
	GError                   **error
){
	guint k;

	for (k = 0; k < tries->len; k++) {
		const Try *t = g_ptr_array_index(tries, k);
		g_autoptr(GArray) found = NULL;
		Asked asked = { 0, FALSE, FALSE, FALSE };
		gboolean clean = FALSE;
		gboolean ok;
		guint weighed = 0;
		guint i;

		if (time_up(until)) {
			*looked = LOOKED_LATER;
			return TRUE;
		}
		ok = t->album != NULL ? search_groups(self, t->artist, t->album, !t->as_is, FALSE, until, cancellable, &found, &asked,
			report, local) : search_loosely(self, t, until, cancellable, &found, &asked, report, local);
		if (!ok) {
			*looked = looked_of(*local, cancellable, &asked);
			if (*looked != LOOKED_UP)
				return TRUE;
			if (*local != NULL && (*local)->domain != AXIS_META_ERROR) {
				g_propagate_error(error, g_steal_pointer(local));
				return FALSE;
			}
			/* (A question MusicBrainz cannot answer.) */
			g_clear_error(local);
			continue;
		}
		for (i = 0; i < found->len && weighed < GROUPS_WEIGHED; i++) {
			gint64 id = g_array_index(found, gint64, i);
			Group2 *group = NULL;
			gboolean seen = FALSE;
			guint g;

			for (g = 0; g < groups->len; g++)
				seen = seen || ((const Group2 *)g_ptr_array_index(groups, g))->title_id == id;
			if (seen)
				continue;
			if (!weigh_title(self, unit, facts, id, NULL, FALSE, until, cancellable, report, &group, looked, local,
			        error))
				return FALSE;
			if (*looked != LOOKED_UP)
				return TRUE;
			group->tried = (gint)k + 1;
			group->loose = t->album == NULL;
			group->named = group->named || t->names;
			if (!t->as_is && !group->by_id && other_kind(unit, group))
				group->named = FALSE;
			weighed++;
			g_ptr_array_add(groups, group);
			clean = clean || group_clean(group);
		}
		if (clean || (t->as_is && found->len > 0))
			break;
	}
	return TRUE;
}

/* ── The last try: among the artist's albums ─────────────────────── */

/* The artist whose folder a folder is in, known by the albums recognized
 * beside it. */
typedef struct
{
	gint64    id;
	gchar    *mbid;
	gchar    *name;
	gboolean  listed;	/* its whole list of albums is stored, and not old */
} KnownArtist;

static void
known_artist_clear(KnownArtist *artist)
{
	g_clear_pointer(&artist->mbid, g_free);
	g_clear_pointer(&artist->name, g_free);
	artist->id = 0;
}

G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC(KnownArtist, known_artist_clear)

/* What the last try came to: the albums it weighed, the likest title first. */
typedef struct
{
	gchar     *artist;	/* whose albums were compared; %NULL: the try was not made */
	GPtrArray *groups;	/* Group2 */
	GPtrArray *fit;		/* those of them that the files fit, or nearly do (not owned) */
} Among;

static void
among_clear(Among *among)
{
	g_clear_pointer(&among->artist, g_free);
	g_clear_pointer(&among->fit, g_ptr_array_unref);
	g_clear_pointer(&among->groups, g_ptr_array_unref);
}

G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC(Among, among_clear)

/* Whether the artist's name @said is @name but for its spaces, signs, case
 * and a leading "The" ("7 Wrens" and "7Wrens"). */
static gboolean
artist_written(
	const gchar *said,
	const gchar *name
){
	g_autofree gchar *a = axis_music_artist_key(said);
	g_autofree gchar *b = axis_music_artist_key(name);
	g_auto(GStrv) wa = a != NULL ? g_strsplit(a, " ", -1) : NULL;
	g_auto(GStrv) wb = b != NULL ? g_strsplit(b, " ", -1) : NULL;
	g_autofree gchar *sa = wa != NULL ? g_strjoinv(NULL, wa) : NULL;
	g_autofree gchar *sb = wb != NULL ? g_strjoinv(NULL, wb) : NULL;

	return sa != NULL && sb != NULL && sa[0] != '\0' && strcmp(sa, sb) == 0;
}

/* Whether @said (a tag, a folder's name) is an artist whose names are the
 * first column of @names, or a joint credit with it. */
static gboolean
artist_among(
	const gchar  *said,
	AxisDbResult *names
){
	guint i;

	for (i = 0; i < axis_db_result_get_n_rows(names); i++) {
		const gchar *name = axis_db_result_get_text(names, i, 0);

		if (name != NULL && (artist_written(said, name) || axis_music_artists_same(said, name)))
			return TRUE;
	}
	return FALSE;
}

/*
 * The MusicBrainz artist of the folder @unit, by the albums that recognition
 * is sure of straight in the same parent folder (of a folder at the top, and
 * of what was put into an import folder: in the folders of its artist's
 * name).  music_artist_folder does not say it: it has a row only where the
 * folder's name is the artist's as MusicBrainz writes it, which is what fails
 * here, and one folder for each artist.  Known, when both hold:
 *
 *  - at least three in four of those albums (each once, compilations of
 *    Various Artists aside) credit that artist, and no other as much; and
 *  - nothing of the folder's own says another: the artist's folder (or the
 *    artist in the folder's own name), and the album artist, or else the
 *    artist, of every file that has one, are that artist: by its name or a
 *    name an album credits it by, but for spaces and signs
 *    (artist_written()), or in a joint credit (axis_music_artists_same()).
 *
 * So a folder of a genre, a label or "Soundtracks" gives no artist, whatever
 * is recognized in it.  @artist's id is 0 when it is not known.
 */
static gboolean
known_artist(
	AxisMusic    *self,
	const Unit   *unit,
	KnownArtist  *artist,
	GError      **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(AxisDbResult) names = NULL;
	g_autofree gchar *root = int_text(unit->root_id);
	g_autofree gchar *up = dir_of(unit->path);
	g_autofree gchar *id = NULL;
	const gboolean beside = unit->drop == NULL && up[0] != '\0';
	const gchar *params[4];
	guint i;

	memset(artist, 0, sizeof(*artist));
	if (unit->name_artist == NULL && unit->artist == NULL)
		return TRUE;
	params[0] = root;
	params[1] = beside ? up : NULL;
	params[2] = unit->name_artist;
	params[3] = unit->artist;
	if (!axis_db_pool_exec(self->pool, "WITH sure AS (SELECT DISTINCT u.title_id FROM music_disk_unit u"
	        " WHERE u.kind = 'album' AND u.state = 'sure' AND u.gone_at IS NULL AND u.title_id IS NOT NULL"
	        " AND CASE WHEN $2::text IS NOT NULL THEN u.root_id = $1::bigint AND left(u.path, length($2) + 1) = $2 || '/'"
	        "  AND strpos(substr(u.path, length($2) + 2), '/') = 0"
	        "  ELSE lower(u.name_artist) IN (lower($3::text), lower($4::text)) END"
	        " AND NOT EXISTS (SELECT 1 FROM meta_music_credit v JOIN meta_music_artist va ON va.id = v.artist_id"
	        "  WHERE v.title_id = u.title_id AND va.mbid = '" AXIS_META_MUSIC_VARIOUS_ARTISTS "')),"
	        " by_artist AS (SELECT c.artist_id, count(DISTINCT c.title_id) AS n,"
	        "  count(*) FILTER (WHERE c.position = 0) AS first FROM meta_music_credit c JOIN sure USING (title_id)"
	        "  GROUP BY c.artist_id)"
	        " SELECT ar.id, ar.mbid, ar.name, ar.groups_whole AND coalesce(ar.groups_fetched_at > now() - interval '"
	        G_STRINGIFY(ARTIST_LIST_DAYS) " days', false), b.n, b.first"
	        " FROM by_artist b JOIN meta_music_artist ar ON ar.id = b.artist_id"
	        " WHERE 4 * b.n >= 3 * (SELECT count(*) FROM sure) ORDER BY b.n DESC, b.first DESC, ar.id LIMIT 2", 4, params,
	        &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 0)
		return TRUE;
	if (axis_db_result_get_n_rows(result) > 1 && row_int(result, 1, 4) == row_int(result, 0, 4) &&
	    row_int(result, 1, 5) == row_int(result, 0, 5))
		return TRUE;
	id = int_text(row_int(result, 0, 0));
	params[0] = id;
	if (!axis_db_pool_exec(self->pool, "SELECT name FROM meta_music_artist WHERE id = $1::bigint UNION"
	        " SELECT credited FROM meta_music_credit WHERE artist_id = $1::bigint AND title_id IS NOT NULL"
	        " AND credited IS NOT NULL", 1, params, &names, error))
		return FALSE;
	if (unit->name_artist != NULL && !artist_among(unit->name_artist, names))
		return TRUE;
	for (i = 0; i < unit->files->len; i++) {
		const DiskFile *f = &g_array_index(unit->files, DiskFile, i);
		const gchar *said = f->album_artist != NULL ? f->album_artist : f->artist;

		if (said != NULL && !artist_among(said, names))
			return TRUE;
	}
	artist->id = row_int(result, 0, 0);
	artist->mbid = row_text(result, 0, 1);
	artist->name = row_text(result, 0, 2);
	artist->listed = row_bool(result, 0, 3);
	return TRUE;
}

/* The words of @more that @words does not have yet, added to it. */
static void
join_words(
	GString *words,
	gchar   *more
){
	g_auto(GStrv) add = more != NULL ? g_strsplit(more, " ", -1) : NULL;
	guint i;

	for (i = 0; add != NULL && add[i] != NULL; i++) {
		g_auto(GStrv) there = g_strsplit(words->str, " ", -1);

		if (add[i][0] != '\0' && !g_strv_contains((const gchar *const *)there, add[i]))
			g_string_append_printf(words, "%s%s", words->len > 0 ? " " : "", add[i]);
	}
	g_free(more);
}

/* An album of the artist's, and how alike its title is to the folder's. */
typedef struct
{
	gint64  id;
	guint   place;		/* in the store's order, the first out first */
	gdouble like;
} Alike;

static gint
alike_cmp(
	gconstpointer a,
	gconstpointer b
){
	const Alike *x = a;
	const Alike *y = b;

	if (x->like != y->like)
		return x->like > y->like ? -1 : 1;
	return x->place < y->place ? -1 : x->place > y->place;
}

/* @group weighed by the releases it has, whatever they are (load_releases()
 * with RELEASES_WIDE), as one that has no official release of audio only. */
static gboolean
weigh_bare(
	AxisDbConn                *conn,
	const Unit                *unit,
	const AxisMusicFileFacts  *facts,
	Group2                    *group,
	GError                   **error
){
	g_clear_pointer(&group->releases, g_ptr_array_unref);
	if (!load_releases(conn, group->title_id, NULL, RELEASES_WIDE, &group->releases, error))
		return FALSE;
	weigh_group(unit, facts, group);
	return TRUE;
}

/*
 * (Rule 6.)  The last try, of a folder that everything else leaves not
 * recognized: among the albums of the artist whose folder it is in, known by
 * its MusicBrainz id (known_artist()), those whose titles are most alike the
 * folder's, at most GROUPS_WEIGHED that are not in @before.  They come from
 * the artist's stored list, which costs no request; when that is not whole,
 * or old, one search for any of the title's words among the artist's albums
 * adds what it finds to the store first.
 *
 * What the files fit, or nearly do, is @among's @fit: candidates for a
 * question and nothing else (ask_among()).  Nothing found here is ever taken
 * without a person's yes, so neither the likeness of two titles nor the order
 * of MusicBrainz's answer can make a folder an album it is not.  *@looked as
 * for second_tries().
 */
static gboolean
artist_try(
	AxisMusic                 *self,
	const Unit                *unit,
	const AxisMusicFileFacts  *facts,
	const GPtrArray           *before,
	gint64                     until,
	GCancellable              *cancellable,
	AxisMusicIdentifyReport   *report,
	Among                     *among,
	Looked                    *looked,
	GError                   **local,
	GError                   **error
){
	g_auto(KnownArtist) artist = { 0, NULL, NULL, FALSE };
	g_autoptr(AxisDbResult) albums = NULL;
	g_autoptr(GArray) alike = g_array_new(FALSE, FALSE, sizeof(Alike));
	g_autoptr(GString) words = g_string_new(NULL);
	g_autofree gchar *uncut = axis_music_less_cut_word(unit->album);
	g_autofree gchar *by_tags = plain_album(uncut, unit->artist);
	g_autofree gchar *by_name = plain_album(unit->name_album, unit->name_artist);
	g_autofree gchar *id = NULL;
	const gchar *params[1];
	guint i;

	if (by_tags == NULL && by_name == NULL)
		return TRUE;
	if (!known_artist(self, unit, &artist, error))
		return FALSE;
	if (artist.id == 0)
		return TRUE;
	if (!artist.listed) {
		join_words(words, title_search_words(unit->album, unit->artist));
		join_words(words, title_search_words(unit->name_album, unit->name_artist));
	}
	if (words->len > 0) {
		g_autoptr(GArray) found = NULL;
		AxisMetaMusicRead read;
		Asked asked = { 0, FALSE, FALSE, FALSE };
		gboolean ok;

		if (time_up(until)) {
			*looked = LOOKED_LATER;
			return TRUE;
		}
		ask_until(&read, until);
		ok = axis_meta_music_find_artist_albums_of_words(self->meta, artist.mbid, words->str, cancellable, &found, &read,
			local);
		asked_done(&read, &asked, report);
		if (!ok) {
			*looked = looked_of(*local, cancellable, &asked);
			if (*looked != LOOKED_UP)
				return TRUE;
			if (*local != NULL && (*local)->domain != AXIS_META_ERROR) {
				g_propagate_error(error, g_steal_pointer(local));
				return FALSE;
			}
			/* (A question MusicBrainz cannot answer.) */
			g_clear_error(local);
		}
	}
	id = int_text(artist.id);
	params[0] = id;
	if (!axis_db_pool_exec(self->pool, "SELECT t.id, t.title FROM meta_title t WHERE t.kind = 'album' AND t.id IN"
	        " (SELECT c.title_id FROM meta_music_credit c WHERE c.artist_id = $1::bigint) ORDER BY t.release_date NULLS LAST,"
	        " t.title, t.id LIMIT " G_STRINGIFY(ARTIST_ALBUMS_MAX), 1, params, &albums, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(albums); i++) {
		const gchar *title = axis_db_result_get_text(albums, i, 1);
		Alike one = { row_int(albums, i, 0), i, 0.0 };
		gboolean seen = FALSE;
		guint g;

		for (g = 0; g < before->len; g++)
			seen = seen || ((const Group2 *)g_ptr_array_index(before, g))->title_id == one.id;
		if (seen || title == NULL)
			continue;
		one.like = MAX(by_tags != NULL ? axis_music_titles_likeness(by_tags, title) : 0.0,
			by_name != NULL ? axis_music_titles_likeness(by_name, title) : 0.0);
		if (one.like >= ARTIST_LIKENESS)
			g_array_append_val(alike, one);
	}
	/* (No list, and no word to search for: nothing to say.) */
	if (!artist.listed && words->len == 0 && alike->len == 0)
		return TRUE;
	among->artist = g_strdup(artist.name);
	among->groups = g_ptr_array_new_with_free_func((GDestroyNotify)group2_free);
	among->fit = g_ptr_array_new();
	g_array_sort(alike, alike_cmp);
	for (i = 0; i < alike->len && i < GROUPS_WEIGHED; i++) {
		Group2 *group = NULL;

		if (!weigh_title(self, unit, facts, g_array_index(alike, Alike, i).id, NULL, FALSE, until, cancellable, report,
		        &group, looked, local, error))
			return FALSE;
		if (*looked != LOOKED_UP)
			return TRUE;
		g_ptr_array_add(among->groups, group);
		if (group->releases->len == 0) {
			AxisDbConn *conn = axis_db_pool_acquire(self->pool, error);
			gboolean ok = conn != NULL && weigh_bare(conn, unit, facts, group, error);

			if (conn != NULL)
				axis_db_pool_release(self->pool, conn);
			if (!ok)
				return FALSE;
		}
		if (group_clean(group) || group_near(group))
			g_ptr_array_add(among->fit, group);
	}
	return TRUE;
}

/*
 * (Rule 6.)  The albums of @groups that have no official release of audio
 * only, and so nothing to be weighed by, weighed by the releases they have
 * (load_releases() with RELEASES_WIDE): only when no album of @groups fits the
 * files, or nearly does, so that a bootleg never competes with an official release.
 */
static gboolean
weigh_widely(
	AxisMusic                 *self,
	const Unit                *unit,
	const AxisMusicFileFacts  *facts,
	const GPtrArray           *groups,
	GError                   **error
){
	AxisDbConn *conn;
	gboolean bare = FALSE;
	gboolean ok = TRUE;
	guint i;

	for (i = 0; i < groups->len; i++) {
		const Group2 *group = g_ptr_array_index(groups, i);

		if (group_clean(group) || group_near(group))
			return TRUE;
		bare = bare || group->releases->len == 0;
	}
	if (!bare)
		return TRUE;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	for (i = 0; ok && i < groups->len; i++) {
		Group2 *group = g_ptr_array_index(groups, i);
		const gboolean named = group->named;

		if (group->releases->len > 0)
			continue;
		ok = weigh_bare(conn, unit, facts, group, error);
		if (!ok)
			break;
		/* (What a second try said of its name holds.) */
		if (group->tried > 0 && !group->by_id)
			group->named = named;
	}
	axis_db_pool_release(self->pool, conn);
	return ok;
}

/* What was searched for first, in words. */
static gchar *
first_words(const Unit *unit)
{
	return album_by(unit->album != NULL ? unit->album : unit->name_album, unit->artist != NULL ? unit->artist :
		unit->name_artist);
}

/* (Rule 6.)  What the reason of a folder says when a second try found its
 * album, with a space before it: " MusicBrainz has no album named Copperfen
 * Nights CD by Bo Sample, so Axis searched for Copperfen Nights by Bo Sample
 * and found this one." */
static gchar *
second_words(
	const Unit      *unit,
	const GPtrArray *tries,
	const Group2    *group
){
	const Try *t = g_ptr_array_index(tries, (guint)group->tried - 1);
	g_autofree gchar *first = first_words(unit);
	g_autofree gchar *then = t->album != NULL ? album_by(t->album, t->artist) : NULL;

	if (then == NULL)
		return g_strdup_printf(" MusicBrainz has no album named %s, so Axis searched for the words in any order and "
			"found this one.", first);
	return g_strdup_printf(" MusicBrainz has no album named %s, so Axis searched for %s and found this one.", first,
		then);
}

/* The reason of a folder that no search found an album for, with the words
 * that were tried: "MusicBrainz has no album named Copperfen Nights CD by Bo
 * Sample or Copperfen Nights by Bo Sample, and a search for the words in any
 * order found none." (@others: it found some, which the files do not
 * fit); then what the look among the artist's albums came to (@among). */
static gchar *
no_match_words(
	const Unit      *unit,
	const GPtrArray *tries,
	gboolean         others,
	const Among     *among
){
	g_autofree gchar *first = first_words(unit);
	GString *out = g_string_new("MusicBrainz has no album named ");
	gboolean loose = FALSE;
	guint exact = 0;
	guint k;

	g_string_append(out, first);
	for (k = 0; k < tries->len; k++) {
		if (((const Try *)g_ptr_array_index(tries, k))->album != NULL)
			exact++;
		else
			loose = TRUE;
	}
	for (k = 0; k < exact; k++) {
		const Try *t = g_ptr_array_index(tries, k);
		g_autofree gchar *words = album_by(t->album, t->artist);

		g_string_append_printf(out, "%s%s", k + 1 == exact ? " or " : ", ", words);
	}
	if (loose)
		g_string_append(out, others ? ", and the files do not match the albums that a search for the words in any order "
			"found" : ", and a search for the words in any order found none");
	if (among->artist != NULL && among->groups->len == 0)
		g_string_append_printf(out, ", and Axis found no album of %s with a similar title", among->artist);
	else if (among->artist != NULL && among->groups->len == 1)
		g_string_append_printf(out, ", and the files do not match the album of %s with the most similar title",
			among->artist);
	else if (among->artist != NULL)
		g_string_append_printf(out, ", and the files do not match the %u albums of %s with the most similar titles",
			among->groups->len, among->artist);
	g_string_append_c(out, '.');
	return g_string_free(out, FALSE);
}

/* The files of @unit that @group's best release has no track of, or that
 * fit their track only in part, in words; %NULL for none. */
static gchar *
unfit_words(
	const Unit               *unit,
	const AxisMusicFileFacts *facts,
	const Group2             *group
){
	g_autoptr(GPtrArray) names = g_ptr_array_new();
	guint i;

	for (i = 0; group->fitted && i < group->fit.n_files; i++) {
		if (!pair_fits(&group->fit.pairs[i], &facts[i], group->best))
			g_ptr_array_add(names, g_array_index(unit->files, DiskFile, i).name);
	}
	return names->len > 0 ? names_said(names) : NULL;
}

/* @parts joined: "a", "a, and b", "a; b; and c"; with @semicolons (a part
 * says ", and" itself), "a; and b" too. */
static gchar *
parts_joined(
	GPtrArray *parts,
	gboolean   semicolons
){
	GString *out = g_string_new(NULL);
	guint i;

	for (i = 0; i < parts->len; i++) {
		if (i > 0)
			g_string_append(out, parts->len == 2 && !semicolons ? ", and " : i + 1 == parts->len ? "; and " : "; ");
		g_string_append(out, g_ptr_array_index(parts, i));
	}
	return g_string_free(out, FALSE);
}

/* A file whose title is not its track's, in words, by its title tag and the
 * track's title, so that two names that look alike are not taken for the
 * same: "08 - Lanternfall.mp3 is titled "Lantern fall", and track 8 is
 * "Lanternfall"", or "... has no title tag, and track 8 is ...". */
static gchar *
title_misfit_words(
	const DiskFile *f,
	const gchar    *name,
	const gchar    *track,
	const gchar    *title
){
	g_autofree gchar *tag = clean_text(f->title, -1, TITLE_SAID_CHARS);
	g_autofree gchar *theirs = clean_text(title, -1, TITLE_SAID_CHARS);
	g_autofree gchar *is = theirs != NULL ? g_strdup_printf("%s is \"%s\"", track, theirs) :
		g_strdup_printf("MusicBrainz gives %s no title", track);

	if (tag == NULL)
		return g_strdup_printf("%s has no title tag, and %s", name, is);
	return g_strdup_printf("%s is titled \"%s\", and %s", name, tag, is);
}

/*
 * What is wrong with the files of @unit against @group's best release, by
 * name and number: the files that are not tracks of it ("01 - Example.flac
 * and 02 - Other.flac are not tracks of it"), then each track that a file
 * fits only in part ("track 12, Last Ferry, is 25 seconds longer than on the
 * release the files' tags name", "05 - Odd.flac is titled "Odd", and track 5
 * is "Harbour Clerk"", title_misfit_words()), at most NAMES_SAID of those
 * and how many more; %NULL when nothing is.  A title close to its track's
 * that rule 4 takes is not wrong.  @there: what the first length is weighed
 * against, in words (" than on that release"), or %NULL for " than on" the
 * release by its words or as the one the tags name.  *@wrong: how many
 * files are wrong.
 */
static gchar *
misfit_words(
	const Unit               *unit,
	const AxisMusicFileFacts *facts,
	const Group2             *group,
	const gchar              *there,
	guint                    *wrong
){
	g_autoptr(GPtrArray) unfit = g_ptr_array_new();
	g_autoptr(GPtrArray) parts = g_ptr_array_new_with_free_func(g_free);
	g_autofree gchar *where = NULL;
	gboolean than = FALSE;
	gboolean titled = FALSE;
	guint said = 0;
	guint more = 0;
	guint i;

	*wrong = 0;
	if (!group->fitted || group->best == NULL)
		return NULL;
	if (there != NULL) {
		where = g_strdup(there);
	} else {
		g_autofree gchar *release = is_tagged(group->best, unit->release_mbid) ?
			g_strdup("the release the files' tags name") : release_words(group->best);

		where = g_strdup_printf(" than on %s", release);
	}
	for (i = 0; i < group->fit.n_files; i++) {
		const AxisMusicPair *pair = &group->fit.pairs[i];
		const DiskFile *f = &g_array_index(unit->files, DiskFile, i);
		const gchar *name = f->name != NULL ? f->name : "a file";
		g_autofree gchar *track = NULL;
		const Track *t;

		if (!pair_fits(pair, &facts[i], group->best)) {
			g_ptr_array_add(unfit, (gpointer)name);
			continue;
		}
		if (pair->title_fits_anchored && pair->length_fits_anchored)
			continue;
		if (said >= NAMES_SAID) {
			more++;
			continue;
		}
		said++;
		t = &g_array_index(group->best->tracks, Track, pair->track);
		track = track_words(group->best, t);
		if (!pair->title_fits_anchored) {
			g_ptr_array_add(parts, title_misfit_words(f, name, track, t->title));
			titled = TRUE;
		} else {
			g_autofree gchar *seconds = apart_words(pair->longer_ms);

			g_ptr_array_add(parts, g_strdup_printf("%s, %s, is %s %s%s", track, t->title, seconds,
				pair->longer_ms > 0 ? "longer" : "shorter", than ? "" : where));
			than = TRUE;
		}
	}
	if (more > 0)
		g_ptr_array_add(parts, g_strdup_printf("%u more %s", more, more == 1 ? "file fits its track only in part" :
			"files fit their tracks only in part"));
	if (unfit->len > 0) {
		g_autofree gchar *names = names_said(unfit);

		g_ptr_array_insert(parts, 0, g_strdup_printf("%s %s", names, unfit->len == 1 ? "is not a track of it" :
			"are not tracks of it"));
	}
	*wrong = unfit->len + said + more;
	return parts->len > 0 ? parts_joined(parts, titled) : NULL;
}

/* What the folder's tags say against @group when every file fits a track:
 * "their tags name the artist Ann Example"; never %NULL. */
static gchar *
album_misfit_words(
	const Unit   *unit,
	const Group2 *group
){
	g_autoptr(GPtrArray) parts = g_ptr_array_new_with_free_func(g_free);

	if (unit->artist != NULL && group->artist != NULL && !artist_names(unit->artist, group->artist))
		g_ptr_array_add(parts, g_strdup_printf("their tags name the artist %s, and the album is by %s", unit->artist,
			group->artist));
	if (unit->album != NULL && group->title != NULL && !axis_music_titles_same(unit->album, group->title))
		g_ptr_array_add(parts, g_strdup_printf("their tags name the album %s", unit->album));
	if (group->fit.total_fits == 0 && group->best != NULL)
		g_ptr_array_add(parts, g_strdup_printf("their tags say the album has %d tracks, and the release has %u",
			unit->track_total, group->best->tracks->len));
	if (group->numbers_off > 0)
		g_ptr_array_add(parts, g_strdup_printf("%u of them %s another number than %s track", group->numbers_off,
			group->numbers_off == 1 ? "has" : "have", group->numbers_off == 1 ? "its" : "their"));
	if (parts->len == 0)
		g_ptr_array_add(parts, g_strdup("their titles and lengths are too far from its tracks"));
	return parts_joined(parts, FALSE);
}

/* The question of a folder whose files nearly fit @nearest (group_near()):
 * all of @outcome but its candidates. */
static void
ask_near(
	const Unit               *unit,
	const AxisMusicFileFacts *facts,
	const Group2             *nearest,
	Outcome                  *outcome
){
	g_autofree gchar *words = group_words(nearest);
	g_autofree gchar *names = unfit_words(unit, facts, nearest);
	guint wrong = 0;
	g_autofree gchar *what = misfit_words(unit, facts, nearest, NULL, &wrong);

	outcome->state = "asked";
	outcome->title_id = nearest->title_id;
	outcome->distance = nearest->fit.distance;
	outcome->worst = nearest->fit.worst;
	if (nearest->fit.unmatched > 0) {
		outcome->code = "extra";
		outcome->reason = g_strdup_printf("This may be %s, but %u of the folder's %u files %s%s%s.", words,
			nearest->fit.unmatched, unit->files->len, nearest->fit.unmatched == 1 ? "is not a track of it" :
			"are not tracks of it", names != NULL ? ": " : "", names != NULL ? names : "");
	} else {
		outcome->code = "near";
		outcome->reason = g_strdup_printf("This may be %s, but %s.%s%s%s", words, what != NULL ? what :
			"not every file matches its track", names != NULL ? " If you say yes, Axis leaves " : "",
			names != NULL ? names : "", names != NULL ? " alone." : "");
	}
}

/* What the comparison of the files with @group left open, a sentence each
 * with a space before it, so that a question about an album of a merely
 * similar title says no more than is known.  *@apart: a length is not known,
 * or is off. */
static gchar *
open_words(
	const Unit   *unit,
	const Group2 *group,
	gboolean     *apart
){
	const AxisMusicAssignment *fit = &group->fit;
	const gchar *title = group->title != NULL ? group->title : "the album";
	const gboolean clean = group_clean(group);
	const gint64 grace = axis_music_grace_ms(AXIS_MUSIC_SOURCE_NONE);
	GString *out = g_string_new(NULL);
	guint unknown = 0;
	guint off = 0;
	guint spelled = 0;
	guint i;

	for (i = 0; i < fit->n_files; i++) {
		const AxisMusicPair *pair = &fit->pairs[i];

		if (pair->track < 0)
			continue;
		unknown += pair->length_known ? 0 : 1;
		/* (Of files that nearly fit, those farther off are named.) */
		off += pair->length_known && !pair->length_fits && (clean || pair->length_fits_anchored) ? 1 : 0;
		spelled += pair->title_fits_anchored && !pair->title_fits ? 1 : 0;
	}
	*apart = unknown > 0 || off > 0;
	if (unknown > 0)
		g_string_append_printf(out, " For %u of the files Axis has no length of the track on %s to compare with.", unknown,
			title);
	if (off > 0)
		g_string_append_printf(out, " %u of the files %s more than %" G_GINT64_FORMAT " seconds longer or shorter than on "
			"%s.", off, off == 1 ? "is" : "are", grace / 1000, title);
	if (spelled > 0)
		g_string_append_printf(out, " The %s of %u of the files %s slightly from %s on %s.", spelled == 1 ? "title" :
			"titles", spelled, spelled == 1 ? "differs" : "differ", spelled == 1 ? "that" : "those", title);
	if (fit->total_fits == 0)
		g_string_append_printf(out, " The files' tags say that their album has %d tracks, and this release of %s has %u.",
			unit->track_total, title, fit->n_tracks);
	else if (fit->missing > 0)
		g_string_append_printf(out, " The folder has no file for %u of the %u tracks of %s.", fit->missing, fit->n_tracks,
			title);
	if (group->best != NULL && !group->best->plain)
		g_string_append_printf(out, " MusicBrainz lists no official release of %s with sound alone.", title);
	return g_string_free(out, FALSE);
}

/*
 * (Rule 6.)  The question about what the last try found, in @outcome: the
 * one album that the files fit or nearly fit, or each of them, the likest
 * title first.  Always a question: this is the only way out of artist_try().
 */
static void
ask_among(
	const Unit               *unit,
	const AxisMusicFileFacts *facts,
	const Among              *among,
	Outcome                  *outcome
){
	const Group2 *first = g_ptr_array_index(among->fit, 0);
	g_autofree gchar *said = first_words(unit);
	g_autoptr(GString) reason = g_string_new(NULL);
	g_autoptr(GString) open = g_string_new(NULL);
	gboolean apart = FALSE;
	gboolean clean = TRUE;
	guint i;

	outcome->candidates = g_array_new(FALSE, FALSE, sizeof(gint64));
	for (i = 0; i < among->fit->len; i++) {
		const Group2 *group = g_ptr_array_index(among->fit, i);
		g_autofree gchar *words = open_words(unit, group, &apart);

		g_array_append_val(outcome->candidates, group->title_id);
		g_string_append(open, words);
		clean = clean && group_clean(group);
	}
	if (unit->unread > 0)
		g_string_append_printf(open, " Axis has not read %u of the folder's files.", unit->unread);
	if (among->fit->len == 1) {
		const gboolean same = axis_music_titles_same(unit->album != NULL ? unit->album : unit->name_album, first->title);

		if (clean) {
			g_autofree gchar *words = group_words(first);

			outcome->state = "asked";
			outcome->code = "near";
			outcome->title_id = first->title_id;
			g_string_append_printf(reason, "This may be %s: the files match its tracks by %s.", words, apart ? "title" :
				"title and length");
		} else {
			ask_near(unit, facts, first, outcome);
			g_string_append(reason, outcome->reason);
			g_clear_pointer(&outcome->reason, g_free);
		}
		g_string_append(reason, open->str);
		g_string_append_printf(reason, " MusicBrainz has no album named %s, so Axis looked among the albums of %s and found "
			"this one%s%s.", said, among->artist, same ? "" : ", under a similar title: ", same ? "" : first->title);
	} else {
		outcome->state = "asked";
		outcome->code = "two_groups";
		g_string_append_printf(reason, "MusicBrainz has no album named %s, so Axis looked among the albums of %s. The files "
			"match %s%u with a similar title. Choose the one it is.%s", said, among->artist, clean ? "" : "or nearly match ",
			among->fit->len, open->str);
	}
	outcome->reason = g_strdup(reason->str);
	outcome->distance = first->fit.distance;
	outcome->worst = first->fit.worst;
}

/*
 * Matches one folder (see the top of the file), and writes what came of it.
 * No look-up is started at or after @until.  A look-up MusicBrainz did not
 * answer leaves the folder waiting longer each time (*@came LOOKED_FAILED);
 * after AXIS_MUSIC_IDENTIFY_ATTEMPTS in a row it is given up on (not
 * recognized, "lookup_failed") when MusicBrainz answered for another folder
 * in this run (@others).  Any other look-up that did not answer leaves the
 * folder as it was, and *@came says why (lookup_failed()): LOOKED_LATER (its
 * time is up at @until, or it was cancelled), LOOKED_BUSY, LOOKED_SLOW,
 * LOOKED_HELD.
 * LOOKED_UP: it was decided.
 */
static gboolean judge(AxisMusic *self, Unit *unit, gint64 until, gboolean others, GCancellable *cancellable,
	AxisMusicIdentifyReport *report, Looked *came, GError **error);

static gboolean
examine(
	AxisMusic                *self,
	gint64                    unit_id,
	gint64                    until,
	gboolean                  others,
	GCancellable             *cancellable,
	AxisMusicIdentifyReport  *report,
	Looked                   *came,
	GError                  **error
){
	g_autoptr(Unit) unit = NULL;

	*came = LOOKED_UP;
	unit = load_unit(self, unit_id, "pending", error);
	if (unit == NULL)
		return error == NULL || *error == NULL;
	return judge(self, unit, until, others, cancellable, report, came, error);
}

/* What the files of @unit are, by the evidence: written on its row (or
 * handed back, for what was put into an import folder). */
static gboolean
judge(
	AxisMusic                *self,
	Unit                     *unit,
	gint64                    until,
	gboolean                  others,
	GCancellable             *cancellable,
	AxisMusicIdentifyReport  *report,
	Looked                   *came,
	GError                  **error
){
	g_autoptr(GPtrArray) groups = g_ptr_array_new_with_free_func((GDestroyNotify)group2_free);
	g_autoptr(GPtrArray) sure = g_ptr_array_new();
	g_autoptr(GArray) ids = NULL;
	g_autoptr(GPtrArray) keep = g_ptr_array_new_with_free_func(g_free);
	g_autofree AxisMusicFileFacts *facts = NULL;
	g_autofree gchar *unopened = NULL;
	g_autofree gchar *tagged_misfit = NULL;
	g_autofree gchar *edition_misfit = NULL;
	g_autoptr(GPtrArray) tries = NULL;
	g_auto(Among) among = { NULL, NULL, NULL };
	g_autoptr(GError) local = NULL;
	const gchar *only = NULL;
	gboolean person = FALSE;
	gboolean searched = FALSE;
	gboolean fallback = FALSE;
	gboolean other_edition = FALSE;
	gint64 tagged_title = 0;
	Looked looked = LOOKED_UP;
	Outcome outcome;
	Asked asked = { 0, FALSE, FALSE, FALSE };
	guint i;
	gboolean ok = TRUE;

	*came = LOOKED_UP;
	memset(&outcome, 0, sizeof(outcome));
	outcome.distance = -1;
	outcome.worst = -1;
	person = unit->answer > 0 || unit->search_album != NULL;
	if (unit->unopened->len > 0) {
		g_autofree gchar *names = names_said(unit->unopened);

		unopened = g_strdup_printf(" Axis could not open %u of the files (%s), so it went by the others.",
			unit->unopened->len, names);
	}
	report->looked++;

	/* What nothing need be asked for. */
	if (unit->files->len == 0) {
		g_autofree gchar *names = unit->unopened->len > 0 ? names_said(unit->unopened) : NULL;

		outcome.state = "not_recognized";
		outcome.code = "unreadable";
		outcome.reason = names != NULL ? g_strdup_printf("Axis could not open any of the files (%s), so it cannot "
			"match this folder.", names) : g_strdup(unit->unread > 0 ? "Axis has not read the files yet." :
			"Axis could not read any of the files as audio.");
		/* (Its names say it: the problem's own words were for the tries.) */
		g_clear_pointer(&unopened, g_free);
		goto done;
	}
	if (unit->two_albums && unit->answer <= 0 && unit->search_album == NULL) {
		outcome.state = "not_recognized";
		outcome.code = "two_albums";
		outcome.reason = g_strdup("This folder's files name more than one album or release. Axis recognizes one album "
			"per folder, so put each album in its own folder.");
		goto done;
	}

	/* The candidates, in the order of the evidence.  No look-up is started
	 * once the run's time is up: the folder waits for the next run. */
	ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	if (unit->answer > 0) {
		g_array_append_val(ids, unit->answer);
	} else if (unit->search_album != NULL) {
		g_autoptr(GArray) found = NULL;

		searched = TRUE;
		if (time_up(until)) {
			*came = LOOKED_LATER;
			return TRUE;
		}
		ok = search_groups(self, unit->search_artist, unit->search_album, FALSE, TRUE, until, cancellable, &found,
			&asked, report, &local);
		if (ok)
			add_ids(ids, found);
	} else if (unit->known > 0) {
		g_array_append_val(ids, unit->known);
	} else {
		AxisMetaMusicRead read;
		gint64 title = 0;

		if (time_up(until)) {
			*came = LOOKED_LATER;
			return TRUE;
		}
		if (unit->release_mbid != NULL) {
			ask_until(&read, until);
			ok = axis_meta_music_fetch_release(self->meta, unit->release_mbid, FALSE, cancellable, &title, &read,
				&local);
			asked_done(&read, &asked, report);
			if (ok && title > 0) {
				g_array_append_val(ids, title);
				only = unit->release_mbid;
			} else if (!ok && g_error_matches(local, AXIS_META_ERROR, AXIS_META_ERROR_NOT_FOUND)) {
				g_clear_error(&local);
				ok = TRUE;
			}
		}
		if (ok && ids->len == 0 && unit->group_mbid != NULL) {
			title = stored_group(self, unit->group_mbid, error);
			if (title < 0)
				return FALSE;
			if (title == 0) {
				ask_until(&read, until);
				ok = axis_meta_music_fetch_album(self->meta, unit->group_mbid, FALSE, cancellable, &title, &read,
					&local);
				asked_done(&read, &asked, report);
				if (!ok && g_error_matches(local, AXIS_META_ERROR, AXIS_META_ERROR_NOT_FOUND)) {
					g_clear_error(&local);
					ok = TRUE;
				}
			}
			if (ok && title > 0)
				g_array_append_val(ids, title);
		}
		if (ok && ids->len == 0)
			ok = search_by_words(self, unit, until, cancellable, ids, &searched, &asked, report, &local);
	}
	if (!ok) {
		looked = looked_of(local, cancellable, &asked);
		if (looked != LOOKED_UP)
			return lookup_failed(self, unit, looked, local, others, report, came, error);
		if (local != NULL && local->domain == AXIS_META_ERROR) {
			/* (A question MusicBrainz cannot answer: no album to go on.) */
			g_clear_error(&local);
			ids->len = 0;
		} else {
			g_propagate_error(error, g_steal_pointer(&local));
			return FALSE;
		}
	}
	facts = file_facts(unit, keep);
	/* (Rule 6.)  The first search of its words found nothing: a few others,
	 * by other spellings of them. */
	if (ids->len == 0 && searched && unit->search_album == NULL) {
		tries = tries_of(unit);
		if (!second_tries(self, unit, facts, tries, until, cancellable, report, groups, &looked, &local, error))
			return FALSE;
		if (looked != LOOKED_UP) {
			report->in_tries = TRUE;
			return lookup_failed(self, unit, looked, local, others, report, came, error);
		}
	}
	if (ids->len == 0 && groups->len == 0 && tries == NULL) {
		outcome.state = "not_recognized";
		outcome.code = "no_match";
		if (unit->search_album != NULL)
			outcome.reason = g_strdup_printf("MusicBrainz has no album named %s%s%s.", unit->search_album,
				unit->search_artist != NULL ? " by " : "", unit->search_artist != NULL ? unit->search_artist : "");
		else
			outcome.reason = g_strdup("Neither the files' tags nor the folder names say which album this is.");
		goto done;
	}

	/* Each group's releases, fetched when they never were, and weighed. */
	for (i = 0; i < ids->len && groups->len < GROUPS_WEIGHED + (person ? 2 : 0); i++) {
		Group2 *group = NULL;

		if (!weigh_title(self, unit, facts, g_array_index(ids, gint64, i), only, person, until, cancellable, report,
		        &group,
		        &looked, &local, error))
			return FALSE;
		if (looked != LOOKED_UP)
			return lookup_failed(self, unit, looked, local, others, report, came, error);
		g_ptr_array_add(groups, group);
	}
	/* A release id its files fit only with outliers (a length far off on a
	 * track its title and number name): its album's other releases are
	 * weighed too, the id still counted.  One that every file fits with
	 * fewer off is another edition, whose track really is that long, and
	 * the fallback below takes it (rule 5); else the tagged one is taken.
	 * Only one of as many tracks as the folder has files (fit_whole()) is
	 * taken over a tagged one that is: a complete album is never taken as
	 * a part of a larger edition for one length. */
	if (only != NULL && groups->len > 0 && group_clean(g_ptr_array_index(groups, 0)) &&
	    ((Group2 *)g_ptr_array_index(groups, 0))->outliers > 0) {
		Group2 *all = NULL;
		const Group2 *tagged = g_ptr_array_index(groups, 0);

		if (!weigh_title(self, unit, facts, tagged->title_id, NULL, person, until, cancellable, report, &all, &looked,
		        &local, error))
			return FALSE;
		if (looked != LOOKED_UP)
			return lookup_failed(self, unit, looked, local, others, report, came, error);
		other_edition = edition_better(all, tagged, unit->release_mbid);
		group2_free(all);
	}
	/* A release id its files do not fit cleanly: its group's other releases
	 * are weighed, and the albums the tags and the names find; another
	 * edition of that album that fits cleanly is taken (rule 5, below), and
	 * anything else that fits is asked about, never taken on that id's
	 * word. */
	if (only != NULL && groups->len > 0 && (other_edition || !group_clean(g_ptr_array_index(groups, 0)))) {
		Group2 *group = NULL;
		gint64 title = ((Group2 *)g_ptr_array_index(groups, 0))->title_id;
		g_autoptr(GArray) more = g_array_new(FALSE, FALSE, sizeof(gint64));
		guint wrong = 0;

		/* (What the files do not fit of that release, for the question, and
		 * for the reason of a folder taken as another edition.) */
		tagged_misfit = misfit_words(unit, facts, g_ptr_array_index(groups, 0), " than on that release", &wrong);
		edition_misfit = misfit_words(unit, facts, g_ptr_array_index(groups, 0), " than on that edition", &wrong);
		tagged_title = title;
		fallback = TRUE;
		only = NULL;
		/* (The id its tags carry no longer weighs in the distance: every
		 * release is weighed as one with no id, and the one the tags name
		 * is preferred only between fits that are otherwise alike.) */
		unit->release_wrong = TRUE;
		g_ptr_array_set_size(groups, 0);
		if (!weigh_title(self, unit, facts, title, NULL, person, until, cancellable, report, &group, &looked, &local,
		        error))
			return FALSE;
		if (looked != LOOKED_UP)
			return lookup_failed(self, unit, looked, local, others, report, came, error);
		g_ptr_array_add(groups, group);
		g_array_append_val(more, title);
		if (time_up(until)) {
			*came = LOOKED_LATER;
			return TRUE;
		}
		if (!search_by_words(self, unit, until, cancellable, more, &searched, &asked, report, &local)) {
			looked = looked_of(local, cancellable, &asked);
			if (looked != LOOKED_UP)
				return lookup_failed(self, unit, looked, local, others, report, came, error);
			g_clear_error(&local);
		}
		for (i = 1; i < more->len && groups->len < GROUPS_WEIGHED; i++) {
			if (!weigh_title(self, unit, facts, g_array_index(more, gint64, i), NULL, person, until, cancellable,
			        report, &group, &looked, &local, error))
				return FALSE;
			if (looked != LOOKED_UP)
				return lookup_failed(self, unit, looked, local, others, report, came, error);
			g_ptr_array_add(groups, group);
		}
	}
	if (!weigh_widely(self, unit, facts, groups, error))
		return FALSE;
	/* What a person's search or answer, or an album the folder was
	 * recognized as before, says of a group. */
	for (i = 0; i < groups->len; i++) {
		Group2 *group = g_ptr_array_index(groups, i);

		if (unit->known > 0 && group->title_id == unit->known)
			group->named = TRUE;
		if (searched && person && unit->search_album != NULL && group->title != NULL &&
		    axis_music_titles_same(unit->search_album, group->title) && (unit->search_artist == NULL ||
		    (group->artist != NULL && axis_music_artists_same(unit->search_artist, group->artist))))
			group->named = TRUE;
		/* (Rule 5.)  The album of the release the tags name is named by that
		 * id, though its files do not fit that release: an id of its in the
		 * tags. */
		if (fallback && tagged_title > 0 && group->title_id == tagged_title)
			group->named = TRUE;
	}

	/* A person's "It is ...": the files that are its songs linked, the
	 * others named and left as they are. */
	if (unit->answer > 0) {
		Group2 *group = g_ptr_array_index(groups, 0);
		guint linked = 0;

		if (songs_fitting(group, facts) > 0) {
			if (!link_unit(self, unit, facts, group, TRUE, NULL, &linked, error))
				return FALSE;
			report->sure++;
			return TRUE;
		}
		outcome.state = "not_recognized";
		outcome.code = "no_match";
		outcome.reason = g_strdup_printf("You said this is %s, but none of the files match a track of any of its "
			"releases.", group->title != NULL ? group->title : "an album");
		goto done;
	}
	for (i = 0; i < groups->len; i++) {
		Group2 *group = g_ptr_array_index(groups, i);

		if (group_sure(group))
			g_ptr_array_add(sure, group);
	}
	{
		Group2 *best = sure->len == 1 ? g_ptr_array_index(sure, 0) : sure->len > 1 ? settle(sure) : NULL;

		/* Two that fit, and nothing settles which: the spec's "one group
		 * fits" is not met, however near the two are. */
		if (best == NULL && sure->len >= 2) {
			outcome.state = "asked";
			outcome.code = "two_groups";
			outcome.candidates = g_array_new(FALSE, FALSE, sizeof(gint64));
			for (i = 0; i < sure->len; i++)
				g_array_append_val(outcome.candidates, ((Group2 *)g_ptr_array_index(sure, i))->title_id);
			outcome.reason = g_strdup_printf("The files fit %u albums of that title. Choose the one it is.", sure->len);
			if (((const Group2 *)g_ptr_array_index(sure, 0))->tried > 0)
				unit->second = second_words(unit, tries, g_ptr_array_index(sure, 0));
			outcome.distance = ((Group2 *)g_ptr_array_index(sure, 0))->fit.distance;
			outcome.worst = ((Group2 *)g_ptr_array_index(sure, 0))->fit.worst;
			report->asked++;
			goto done;
		}
		if (best != NULL) {
			g_autofree gchar *words = group_words(best);
			g_autofree gchar *edition = best->best != NULL ? release_words(best->best) : g_strdup("another release");
			guint linked = 0;

			if (best->tried > 0)
				unit->second = second_words(unit, tries, best);
			/* (What is in an import folder is filed by the import, which
			 * compares with official releases of audio only, or with the
			 * one a person chose: an album that has none is asked about.) */
			if (unit->drop != NULL && best->best != NULL && !best->best->plain) {
				Group2 *all = NULL;
				gboolean none;

				if (!weigh_title(self, unit, facts, best->title_id, NULL, person, until, cancellable, report, &all,
				        &looked, &local, error))
					return FALSE;
				if (looked != LOOKED_UP)
					return lookup_failed(self, unit, looked, local, others, report, came, error);
				none = all->releases->len == 0;
				group2_free(all);
				if (none) {
					outcome.state = "asked";
					outcome.code = "near";
					outcome.candidates = g_array_new(FALSE, FALSE, sizeof(gint64));
					g_array_append_val(outcome.candidates, best->title_id);
					outcome.title_id = best->title_id;
					outcome.reason = g_strdup_printf("The files match the tracks of %s, but MusicBrainz lists no official "
						"release of that album with sound alone. If you say it is this album, choose its release on the "
						"album's page, so that Axis can file the files.", words);
					outcome.distance = best->fit.distance;
					outcome.worst = best->fit.worst;
					report->asked++;
					goto done;
				}
			}
			/* (Rule 5, the owner's decision of 2026-12-27.)  The release its
			 * tags name does not fit cleanly, and another release of that
			 * same album does (it is sure: group_clean(), by the order of
			 * fit_better()), and no group id in the tags names another
			 * album: the album is not in doubt, and the edition that fits is
			 * taken and said. */
			if (fallback && best->title_id == tagged_title && !is_tagged(best->best, unit->release_mbid) &&
			    (unit->group_mbid == NULL || (best->mbid != NULL && strcmp(unit->group_mbid, best->mbid) == 0))) {
				g_autofree gchar *note = edition_words(edition_misfit);

				if (!link_unit(self, unit, facts, best, FALSE, note, &linked, error))
					return FALSE;
				report->sure++;
				return TRUE;
			}
			/* The release its tags name does not fit, and what fits is
			 * another album, or one whose group the tags do not name: asked,
			 * not taken on the id's word. */
			if (fallback) {
				outcome.state = "asked";
				outcome.code = "release_other";
				outcome.candidates = g_array_new(FALSE, FALSE, sizeof(gint64));
				g_array_append_val(outcome.candidates, best->title_id);
				outcome.title_id = best->title_id;
				outcome.reason = release_other_words(words, edition, tagged_misfit);
				outcome.distance = best->fit.distance;
				outcome.worst = best->fit.worst;
				report->asked++;
				goto done;
			}
			/* The tags name another album than the one the tracks fit. */
			if (unit->group_mbid != NULL && best->mbid != NULL && strcmp(unit->group_mbid, best->mbid) != 0) {
				outcome.state = "asked";
				outcome.code = "tags_other";
				outcome.candidates = g_array_new(FALSE, FALSE, sizeof(gint64));
				g_array_append_val(outcome.candidates, best->title_id);
				outcome.title_id = best->title_id;
				outcome.reason = g_strdup_printf("The files match the tracks of %s, but their tags name a different "
					"album.", words);
				outcome.distance = best->fit.distance;
				outcome.worst = best->fit.worst;
				report->asked++;
				goto done;
			}
			/* (Rule 5, of a folder recognized before as this album, which is
			 * weighed again for it alone, its release id not looked up: when
			 * the release its tags name is another than the one its files
			 * fit best, that release is weighed alone, from what Axis holds,
			 * and a fit that is not clean, or clean only with outliers, is
			 * said as above, so that the folder keeps its code; but a
			 * tagged release that fits cleanly, with its outliers, and has
			 * as many tracks as the folder has files is kept over a best
			 * that has not, as the first pass keeps it.) */
			if (unit->known > 0 && best->title_id == unit->known && unit->release_mbid != NULL &&
			    !unit->release_wrong && best->best != NULL && !is_tagged(best->best, unit->release_mbid)) {
				Group2 *tagged = NULL;
				g_autofree gchar *note = NULL;
				gboolean linked_ok;

				if (!weigh_title(self, unit, facts, best->title_id, unit->release_mbid, person, until, cancellable,
				        report, &tagged, &looked, &local, error))
					return FALSE;
				if (tagged != NULL && (!tagged->fitted || !is_tagged(tagged->best, unit->release_mbid))) {
					group2_free(tagged);
					tagged = NULL;
				}
				if (tagged != NULL && group_clean(tagged) && fit_whole(&tagged->fit) && !fit_whole(&best->fit)) {
					linked_ok = link_unit(self, unit, facts, tagged, searched && person, NULL, &linked, error);
				} else {
					if (tagged != NULL && (!group_clean(tagged) || tagged->outliers > 0)) {
						guint wrong = 0;
						g_autofree gchar *misfit = misfit_words(unit, facts, tagged, " than on that edition", &wrong);

						note = edition_words(misfit);
					}
					linked_ok = link_unit(self, unit, facts, best, searched && person, note, &linked, error);
				}
				if (tagged != NULL)
					group2_free(tagged);
				if (!linked_ok)
					return FALSE;
				report->sure++;
				return TRUE;
			}
			if (!link_unit(self, unit, facts, best, searched && person, NULL, &linked, error))
				return FALSE;
			report->sure++;
			return TRUE;
		}
	}
	/* Nothing sure: the nearest, when only a few of its tracks are off, or
	 * when it fits and only the evidence of its name is not there. */
	{
		Group2 *nearest = NULL;

		for (i = 0; i < groups->len; i++) {
			Group2 *group = g_ptr_array_index(groups, i);

			if (group->fitted && (nearest == NULL || fit_better(&group->fit, group->bad, group->best, &nearest->fit,
			        nearest->bad, nearest->best, unit->release_mbid)))
				nearest = group;
		}
		if (nearest != NULL && nearest->tried > 0)
			unit->second = second_words(unit, tries, nearest);
		if (nearest != NULL && group_clean(nearest)) {
			g_autofree gchar *words = group_words(nearest);
			g_autofree gchar *edition = nearest->best != NULL ? release_words(nearest->best) : g_strdup("another release");

			outcome.state = "asked";
			outcome.code = fallback ? "release_other" : "near";
			outcome.candidates = g_array_new(FALSE, FALSE, sizeof(gint64));
			g_array_append_val(outcome.candidates, nearest->title_id);
			outcome.title_id = nearest->title_id;
			outcome.distance = nearest->fit.distance;
			outcome.worst = nearest->fit.worst;
			outcome.reason = fallback ? release_other_words(words, edition, tagged_misfit) :
				g_strdup_printf("This may be %s: the files match its tracks, but not all of their tags name it.",
				words);
			report->asked++;
			goto done;
		}
		/* One or two tracks that fit only in part, or one or two files that
		 * are no track, or outliers alone above their bound (every file a
		 * track by its title and its disc and number), when most of its
		 * files fit well (a folder of two songs one of which is off is not
		 * asked about). */
		if (nearest != NULL && group_near(nearest)) {
			outcome.candidates = g_array_new(FALSE, FALSE, sizeof(gint64));
			g_array_append_val(outcome.candidates, nearest->title_id);
			ask_near(unit, facts, nearest, &outcome);
			report->asked++;
			goto done;
		}
		/* A person's search that found albums: they choose. */
		if (searched && person) {
			outcome.state = "asked";
			outcome.code = "searched";
			outcome.candidates = g_array_new(FALSE, FALSE, sizeof(gint64));
			for (i = 0; i < groups->len; i++)
				g_array_append_val(outcome.candidates, ((Group2 *)g_ptr_array_index(groups, i))->title_id);
			if (groups->len == 1) {
				g_autofree gchar *words = group_words(g_ptr_array_index(groups, 0));

				outcome.reason = g_strdup_printf("Your search found %s, but the files do not match its tracks closely "
					"enough. Say whether it is this album, or search again.", words);
			} else {
				outcome.reason = g_strdup_printf("Your search found %u albums, but the files do not match any of them "
					"closely enough. Choose the album, or search again.", groups->len);
			}
			report->asked++;
			goto done;
		}
		/* (Rule 6.)  An album that only the search of the words in any order
		 * found, and that the files do not fit, is no album of that name:
		 * the nearest of the others is said, or that there is none. */
		g_clear_pointer(&unit->second, g_free);
		for (i = 0, nearest = NULL; i < groups->len; i++) {
			Group2 *group = g_ptr_array_index(groups, i);

			if (!group->loose && group->fitted && (nearest == NULL || fit_better(&group->fit, group->bad, group->best,
			        &nearest->fit, nearest->bad, nearest->best, unit->release_mbid)))
				nearest = group;
		}
		/* (Rule 6.)  Everything else leaves it not recognized: the last try,
		 * which can only turn that into a question. */
		if (tries != NULL) {
			if (!artist_try(self, unit, facts, groups, until, cancellable, report, &among, &looked, &local, error))
				return FALSE;
			if (looked != LOOKED_UP) {
				report->in_tries = TRUE;
				return lookup_failed(self, unit, looked, local, others, report, came, error);
			}
			if (among.fit != NULL && among.fit->len > 0) {
				ask_among(unit, facts, &among, &outcome);
				report->asked++;
				goto done;
			}
		}
		outcome.state = "not_recognized";
		outcome.code = "far";
		if (nearest == NULL && (groups->len == 0 || ((const Group2 *)g_ptr_array_index(groups, 0))->loose)) {
			outcome.code = "no_match";
			outcome.reason = no_match_words(unit, tries, groups->len > 0, &among);
		} else if (nearest != NULL) {
			g_autofree gchar *words = group_words(nearest);
			guint wrong = 0;
			g_autofree gchar *what = misfit_words(unit, facts, nearest, NULL, &wrong);

			/* (What is wrong, by name and number: the distance stays in its
			 * column.) */
			if (what != NULL && unit->files->len == 1) {
				outcome.reason = g_strdup_printf("The folder's one file does not match the tracks of %s closely "
					"enough: %s.", words, what);
			} else if (what != NULL) {
				g_autofree gchar *differ = files_counted(wrong, unit->files->len, "the folder's", "differs", "differ",
					TRUE);

				outcome.reason = g_strdup_printf("The files do not match the tracks of %s closely enough. %s: %s.", words,
					differ, what);
			} else {
				g_autofree gchar *album = album_misfit_words(unit, nearest);

				outcome.reason = g_strdup_printf("The files do not match %s closely enough: %s.", words, album);
			}
			outcome.distance = nearest->fit.distance;
			outcome.worst = nearest->fit.worst;
		} else {
			outcome.reason = g_strdup("MusicBrainz lists no tracks for the albums of that name, so Axis cannot compare "
				"the files with them.");
		}
	}

done:
	/* (The question of an album that a second try found says so.) */
	if (unit->second != NULL && g_strcmp0(outcome.state, "asked") == 0) {
		gchar *more = g_strconcat(outcome.reason != NULL ? outcome.reason : "", unit->second, NULL);

		g_free(outcome.reason);
		outcome.reason = more;
	}
	if (unopened != NULL) {
		gchar *more = g_strconcat(outcome.reason != NULL ? outcome.reason : "", unopened, NULL);

		g_free(outcome.reason);
		outcome.reason = more;
	}
	if (g_strcmp0(outcome.state, "not_recognized") == 0)
		report->not_recognized++;
	ok = store_outcome(self, unit, &outcome, error);
	g_free(outcome.reason);
	if (outcome.candidates != NULL)
		g_array_unref(outcome.candidates);
	return ok;
}

/* ── How the release was chosen (R9; design.md section 13) ───────── */

/* The year a file's date gives, 0 for none. */
static gint
year_of(const DiskFile *file)
{
	return file->date != NULL && g_ascii_isdigit(file->date[0]) ? (gint)g_ascii_strtoll(file->date, NULL, 10) : 0;
}

/* The number that the files of @unit state (their year, or with @discs their
 * disc total), when every one that states it states the same; else 0. */
static gint
agreed(
	const Unit *unit,
	gboolean    discs
){
	gint said = 0;
	guint i;

	for (i = 0; i < unit->files->len; i++) {
		const DiskFile *f = &g_array_index(unit->files, DiskFile, i);
		gint value = discs ? f->disc_total : year_of(f);

		if (value <= 0)
			continue;
		if (said > 0 && value != said)
			return 0;
		said = value;
	}
	return said;
}

/* What tells a release apart from the files, the weakest first: a tag with the
 * year, a length past the plain grace by less than the long one's, what the
 * tags say besides (the totals, the numbers, the ids, the album's title), the
 * tracks themselves.  The words of music_disk_unit.release_apart. */
typedef enum
{
	APART_NOT,
	APART_YEAR,
	APART_LENGTH,
	APART_TAGS,
	APART_TRACKS,
	APART_ALONE		/* the album has no other release */
} Apart;

static const gchar *const release_apart_words[] = { NULL, "year", "length", "tags", "tracks", "alone" };

/* What the strict test says of a release. */
typedef enum
{
	STRICT_NO,		/* something contradicts it */
	STRICT_MAY,		/* nothing does, and MusicBrainz lacks what would say so */
	STRICT_YES
} Strict;

/* Whether the files of @unit are known well enough for the strict test: each
 * was read, and has a length and a title. */
static gboolean
files_known(
	const Unit               *unit,
	const AxisMusicFileFacts *facts
){
	gboolean known = unit->unread == 0 && unit->unheard == 0 && unit->files->len > 0 &&
		unit->files->len <= AXIS_MUSIC_ASSIGN_MAX_FILES;
	guint i;

	for (i = 0; known && i < unit->files->len; i++)
		known = facts[i].length_ms > 0 && facts[i].title != NULL;
	return known;
}

/* Whether MusicBrainz has the tracks of every medium of @release, and no
 * more of them than are weighed. */
static gboolean
tracks_known(const Release *release)
{
	gint media = 0;
	gint last = 0;
	guint i;

	/* (In the order of their media.) */
	for (i = 0; i < release->tracks->len; i++) {
		gint medium = g_array_index(release->tracks, Track, i).medium;

		media += i == 0 || medium != last ? 1 : 0;
		last = medium;
	}
	return media > 0 && media >= release->media && release->tracks->len <= AXIS_MUSIC_ASSIGN_MAX_TRACKS;
}

/*
 * Whether the files of @unit (files_known()) fit @release of @group strictly:
 * a test of its own, whatever the rules of recognition take for a fit.  Every
 * file of the folder is a track of the release, its title the track's
 * (axis_music_titles_same(), never a close one), both lengths known and
 * within the plain grace (never the long one that a title and a number that
 * agree allow, never an outlier), below the import's two distances, and what
 * the files agree on of their track total, disc total and year is the
 * release's.  The release id they name is left out: it is evidence of its
 * own (how_chosen()).
 *
 * Only what contradicts the files is STRICT_NO, *@apart the strongest of it.
 * A release without a date, a length or tracks on MusicBrainz that nothing
 * else contradicts may be the files' as well (STRICT_MAY): what is not known
 * never makes another release the only one.
 */
static Strict
fits_strictly(
	const Unit               *unit,
	const AxisMusicFileFacts *facts,
	const Group2             *group,
	const Release            *release,
	Apart                    *apart
){
	const gint64 grace = axis_music_grace_ms(AXIS_MUSIC_SOURCE_NONE);
	const gint discs = agreed(unit, TRUE);
	const gint year = agreed(unit, FALSE);
	const gboolean whole = tracks_known(release);
	g_autofree AxisMusicTrackFacts *tracks = NULL;
	AxisMusicFolderFacts folder;
	AxisMusicReleaseFacts rf;
	AxisMusicAssignment fit;
	Apart by_tracks = APART_NOT;
	gboolean lacks = FALSE;
	guint i;

	*apart = APART_NOT;
	if (year > 0 && release->year <= 0)
		lacks = TRUE;
	else if (year > 0 && year != release->year)
		*apart = APART_YEAR;
	if (discs > 0 && release->media <= 0)
		lacks = TRUE;
	else if (discs > 0 && discs != release->media)
		*apart = APART_TAGS;
	folder_facts(unit, &folder);
	folder.release_id = NULL;
	tracks = release_facts(group, release, &rf);
	if (axis_music_assign(&folder, facts, unit->files->len, &rf, grace, &fit)) {
		if (fit.unmatched > 0)
			by_tracks = APART_TRACKS;
		else if (fit.total_fits == 0)
			by_tracks = APART_TAGS;
		for (i = 0; i < fit.n_files; i++) {
			const AxisMusicPair *pair = &fit.pairs[i];
			const gint64 off = ABS(pair->longer_ms);

			if (pair->track < 0)
				continue;
			if (!pair->title_fits || (pair->length_known && off > AXIS_MUSIC_GRACE_LONG_MS))
				by_tracks = APART_TRACKS;
			else if (!pair->length_known)
				lacks = TRUE;
			else if (off > grace)
				by_tracks = MAX(by_tracks, APART_LENGTH);
		}
		/* (The distances weigh what is known only, so that what is lacking
		 * would make the rest weigh more.) */
		if (by_tracks == APART_NOT && *apart == APART_NOT && !lacks &&
		    (fit.distance >= AXIS_MUSIC_ALBUM_DISTANCE_MAX || fit.worst >= AXIS_MUSIC_TRACK_DISTANCE_MAX))
			by_tracks = APART_TAGS;
		axis_music_assignment_clear(&fit);
	} else {
		lacks = TRUE;
	}
	/* (A track that is not there may be on the medium without any.) */
	if (whole)
		*apart = MAX(*apart, by_tracks);
	else if (by_tracks != APART_NOT)
		lacks = TRUE;
	return *apart != APART_NOT ? STRICT_NO : lacks ? STRICT_MAY : STRICT_YES;
}

/* Whether a file of @unit names a release, and whether one names another
 * than @mbid. */
static void
releases_named(
	const Unit  *unit,
	const gchar *mbid,
	gboolean    *any,
	gboolean    *other
){
	guint i;

	*any = FALSE;
	*other = FALSE;
	for (i = 0; i < unit->files->len; i++) {
		const DiskFile *f = &g_array_index(unit->files, DiskFile, i);

		if (f->release_id == NULL)
			continue;
		*any = TRUE;
		*other = *other || mbid == NULL || g_ascii_strcasecmp(f->release_id, mbid) != 0;
	}
}

/* How a folder's release was chosen, as its row keeps it. */
typedef struct
{
	const gchar *how;
	gchar       *fits;	/* a bigint[] of PostgreSQL */
	gboolean     fits_whole;
	Apart        apart;	/* for only_fit */
} How;

/*
 * How the release @unit is matched to was chosen, from what is stored, with
 * @group its album weighed as recognition weighs one with no id to go by:
 *
 *  - release_id: every file that names a release names that one, and it fits
 *    them as recognition's own rules judge, whatever those are;
 *  - only_fit: no file names another, they fit it strictly (fits_strictly())
 *    and something contradicts every other release of the album, of a list of
 *    releases that Axis has whole (@whole), and it is the one recognition
 *    would take today; @out's @apart the weakest of what tells one of the
 *    others apart;
 *  - best_fit: anything else.
 *
 * @out's @fits: the ids of the album's releases that the files name, then of
 * those that nothing contradicts, at most AXIS_MUSIC_ASSIGN_MAX_CANDIDATES;
 * its @fits_whole: they are all that the files may be, since the list is
 * whole, none was left out for the bound, and every file is known.
 */
static gboolean
how_chosen(
	AxisDbConn                *conn,
	const Unit                *unit,
	const AxisMusicFileFacts  *facts,
	const Group2              *group,
	gboolean                   whole,
	How                       *out,
	GError                   **error
){
	const gboolean known = files_known(unit, facts);
	g_autoptr(GPtrArray) every = NULL;
	g_autoptr(GString) ids = g_string_new("{");
	const Release *matched = NULL;
	Apart weakest = APART_ALONE;
	gboolean any = FALSE;
	gboolean other = FALSE;
	gboolean strict = FALSE;
	gboolean cut = FALSE;
	guint may = 0;
	guint listed = 0;
	guint pass;
	guint i;

	memset(out, 0, sizeof(*out));
	out->how = "best_fit";
	if (!load_releases(conn, group->title_id, NULL, RELEASES_EVERY, &every, error))
		return FALSE;
	whole = whole && every->len < RELEASES_READ;
	/* (The releases the files name first, so that none is left out for the
	 * bound.) */
	for (pass = 0; pass < 2; pass++) {
		for (i = 0; i < every->len; i++) {
			const Release *release = g_ptr_array_index(every, i);
			gboolean named = FALSE;
			guint k;

			for (k = 0; k < unit->files->len && !named; k++)
				named = is_tagged(release, g_array_index(unit->files, DiskFile, k).release_id);
			if (pass == 0 && release->id == unit->matched)
				matched = release;
			if (pass == 1) {
				Apart apart = APART_NOT;
				Strict fits = known ? fits_strictly(unit, facts, group, release, &apart) : STRICT_NO;

				if (fits == STRICT_NO) {
					weakest = MIN(weakest, apart);
					continue;
				}
				may++;
				strict = strict || (fits == STRICT_YES && release->id == unit->matched);
			}
			if (named != (pass == 0))
				continue;
			if (listed >= AXIS_MUSIC_ASSIGN_MAX_CANDIDATES) {
				cut = TRUE;
				continue;
			}
			g_string_append_printf(ids, "%s%" G_GINT64_FORMAT, listed > 0 ? "," : "", release->id);
			listed++;
		}
	}
	g_string_append_c(ids, '}');
	out->fits = g_strdup(ids->str);
	out->fits_whole = whole && known && !cut;
	/* (Its release gone from MusicBrainz's list since.) */
	if (matched == NULL)
		return TRUE;
	releases_named(unit, matched->mbid, &any, &other);
	if (any && !other) {
		Group2 *tagged = load_group(conn, group->title_id, error);
		gboolean taken;

		if (tagged == NULL)
			return FALSE;
		if (!load_releases(conn, group->title_id, matched->mbid, RELEASES_PLAIN, &tagged->releases, error)) {
			group2_free(tagged);
			return FALSE;
		}
		weigh_group(unit, facts, tagged);
		taken = group_clean(tagged) && (tagged->outliers == 0 || !edition_better(group, tagged, matched->mbid));
		group2_free(tagged);
		if (taken) {
			out->how = "release_id";
			return TRUE;
		}
	}
	if (!other && whole && strict && may == 1 && group->fitted && group->best->id == unit->matched) {
		out->how = "only_fit";
		out->apart = weakest;
	}
	return TRUE;
}

/*
 * Records how the release of the recognized folder @unit_id was chosen, on
 * its row and nowhere else: its album, its release and its songs stay, and
 * nothing is written when the folder changed meanwhile.  Its album's
 * releases are fetched when they never were; *@looked says what came of that
 * (as for weigh_title()), and nothing is recorded unless it is LOOKED_UP.  An
 * album whose releases MusicBrainz does not have any more is judged by those
 * stored, never only_fit; that alone (404) settles it so, and any other error,
 * the database's among them, leaves it to be tried again.
 */
static gboolean
record_how(
	AxisMusic                *self,
	gint64                    unit_id,
	gint64                    until,
	GCancellable             *cancellable,
	AxisMusicIdentifyReport  *report,
	Looked                   *looked,
	GError                  **error
){
	g_autoptr(Unit) unit = NULL;
	g_autoptr(GPtrArray) keep = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GError) local = NULL;
	g_autoptr(AxisDbResult) list = NULL;
	g_autoptr(AxisDbResult) done = NULL;
	g_autofree AxisMusicFileFacts *facts = NULL;
	g_autofree gchar *id = int_text(unit_id);
	g_autofree gchar *title = NULL;
	g_autofree gchar *release = NULL;
	How how = { NULL, NULL, FALSE, APART_NOT };
	const gchar *params[7];
	Group2 *group = NULL;
	AxisDbConn *conn;
	gboolean ok = FALSE;

	*looked = LOOKED_UP;
	unit = load_unit(self, unit_id, "sure", error);
	if (unit == NULL)
		return error == NULL || *error == NULL;
	facts = file_facts(unit, keep);
	if (!weigh_title(self, unit, facts, unit->known, NULL, FALSE, until, cancellable, report, &group, looked, &local,
	        error))
		return FALSE;
	if (*looked == LOOKED_FAILED && g_error_matches(local, AXIS_META_ERROR, AXIS_META_ERROR_NOT_FOUND))
		*looked = LOOKED_UP;
	if (*looked != LOOKED_UP) {
		g_debug("music: how folder %" G_GINT64_FORMAT "'s release was chosen waits: %s", unit_id, local != NULL ?
			local->message : "no time left");
		return TRUE;
	}
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL) {
		if (group != NULL)
			group2_free(group);
		return FALSE;
	}
	title = int_text(unit->known);
	params[0] = title;
	if (group == NULL) {
		group = load_group(conn, unit->known, error);
		if (group == NULL || !load_releases(conn, unit->known, NULL, RELEASES_PLAIN, &group->releases, error))
			goto out;
		weigh_group(unit, facts, group);
	}
	if (group->releases->len == 0 && !weigh_bare(conn, unit, facts, group, error))
		goto out;
	if (!axis_db_conn_exec(conn, "SELECT 1 FROM meta_music_group WHERE title_id = $1::bigint"
	        " AND releases_fetched_at IS NOT NULL AND releases_whole", 1, params, &list, error))
		goto out;
	if (!how_chosen(conn, unit, facts, group, axis_db_result_get_n_rows(list) > 0, &how, error))
		goto out;
	release = int_text(unit->matched);
	params[0] = id;
	params[1] = unit->stamp;
	params[2] = release;
	params[3] = how.how;
	params[4] = how.fits;
	params[5] = how.fits_whole ? "true" : "false";
	params[6] = release_apart_words[how.apart];
	if (!axis_db_conn_exec(conn, "UPDATE music_disk_unit SET release_how = $4, release_fits = $5::bigint[],"
	        " release_fits_whole = $6::boolean, release_apart = $7"
	        " WHERE id = $1::bigint AND stamp = $2 AND state = 'sure' AND release_id = $3::bigint RETURNING id", 7,
	        params, &done, error))
		goto out;
	ok = TRUE;
	report->recorded += axis_db_result_get_n_rows(done);

out:
	if (group != NULL)
		group2_free(group);
	axis_db_pool_release(self->pool, conn);
	g_free(how.fits);
	return ok;
}

/* (Declared in axis-music-private.h.)  As record_how() judges a folder whose
 * album's releases are stored, and nothing recorded. */
gboolean
axis_music_identify_only_fit_now(
	AxisMusic  *self,
	gint64      unit_id,
	gboolean   *only_fit,
	GError    **error
){
	g_autoptr(Unit) unit = NULL;
	g_autoptr(GPtrArray) keep = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GError) local = NULL;
	g_autoptr(AxisDbResult) list = NULL;
	g_autofree AxisMusicFileFacts *facts = NULL;
	g_autofree gchar *title = NULL;
	How how = { NULL, NULL, FALSE, APART_NOT };
	const gchar *params[1];
	Group2 *group;
	AxisDbConn *conn;
	gboolean ok = FALSE;

	*only_fit = FALSE;
	unit = load_unit(self, unit_id, "sure", &local);
	if (unit == NULL) {
		if (local == NULL)
			return TRUE;
		g_propagate_error(error, g_steal_pointer(&local));
		return FALSE;
	}
	facts = file_facts(unit, keep);
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	title = int_text(unit->known);
	params[0] = title;
	group = load_group(conn, unit->known, error);
	if (group == NULL || !load_releases(conn, unit->known, NULL, RELEASES_PLAIN, &group->releases, error))
		goto out;
	weigh_group(unit, facts, group);
	if (group->releases->len == 0 && !weigh_bare(conn, unit, facts, group, error))
		goto out;
	if (!axis_db_conn_exec(conn, "SELECT 1 FROM meta_music_group WHERE title_id = $1::bigint"
	        " AND releases_fetched_at IS NOT NULL AND releases_whole", 1, params, &list, error))
		goto out;
	if (!how_chosen(conn, unit, facts, group, axis_db_result_get_n_rows(list) > 0, &how, error))
		goto out;
	*only_fit = strcmp(how.how, "only_fit") == 0 && how.apart != APART_YEAR && how.apart != APART_LENGTH;
	ok = TRUE;

out:
	if (group != NULL)
		group2_free(group);
	axis_db_pool_release(self->pool, conn);
	g_free(how.fits);
	return ok;
}

/* ── The run ────────────────────────────────────────────────────── */

/* The next folder to read, or to match (0 for none); one that waits is
 * not, nor one the index lost. */
static gint64
next_unit(
	AxisMusic  *self,
	gboolean    to_read,
	GError    **error
){
	g_autoptr(AxisDbResult) result = NULL;
	gboolean ok;

	if (to_read)
		ok = axis_db_pool_exec(self->pool, "SELECT id FROM music_disk_unit WHERE state = 'pending' AND NOT files_read"
		        " AND kind = 'album' AND gone_at IS NULL AND (retry_after IS NULL OR retry_after <= now())"
		        " ORDER BY (asked_at IS NULL), root_id, path LIMIT 1", 0, NULL, &result, error);
	else
		/* What a person asked for, then the folders whose files name a
		 * release, and the others only once every folder that can be read
		 * now was read; one MusicBrainz did not answer for comes after every
		 * folder never tried, and of those the one due longest first, so
		 * that a folder that fails again goes to the back and never holds
		 * the front (the first real collection, 2026-12-27).  A folder a run
		 * left as it was (its time ran out, MusicBrainz was busy, asked
		 * Axis to slow down or was not asked) keeps its place: the next run starts with
		 * it. */
		ok = axis_db_pool_exec(self->pool, "SELECT id FROM music_disk_unit u WHERE state = 'pending' AND files_read"
		        " AND kind = 'album' AND gone_at IS NULL AND (retry_after IS NULL OR retry_after <= now())"
		        " AND (asked_at IS NOT NULL OR has_release_id OR NOT EXISTS (SELECT 1 FROM music_disk_unit r"
		        " WHERE r.state = 'pending' AND NOT r.files_read AND r.kind = 'album' AND r.gone_at IS NULL"
		        " AND (r.retry_after IS NULL OR r.retry_after <= now())))"
		        " ORDER BY (asked_at IS NULL), attempts > 0, has_release_id DESC,"
		        " CASE WHEN attempts > 0 THEN retry_after END NULLS FIRST, root_id, path LIMIT 1", 0, NULL,
		        &result, error);
	if (!ok)
		return -1;
	return axis_db_result_get_n_rows(result) > 0 ? row_int(result, 0, 0) : 0;
}

/* (Stage 4's second part.)  A second copy holding songs of which the album
 * has no file any more (its own copy deleted on Duplicates, by a run that
 * stopped before it recorded so, or its files gone from the disk and from
 * the index): it is recognized again before the other folders, with a
 * person's answer kept, and its songs become the album's.  Until then the
 * album's search waits (axis-music-search.c). */
static gboolean
copies_again(
	AxisMusic  *self,
	GError    **error
){
	return axis_db_pool_exec(self->pool, "UPDATE music_disk_unit u SET state = 'pending', code = NULL, reason = NULL,"
		" looked_at = NULL, asked_at = coalesce(u.asked_at, now()), " AXIS_MUSIC_COPY_ANSWER_SQL
		" WHERE u.state = 'sure' AND u.code = 'second_copy' AND u.gone_at IS NULL AND " AXIS_MUSIC_COPY_STALE_SQL("u"),
		0, NULL, NULL, error);
}

/* Whether a job of another kind waits on the metadata queue (a person's
 * album's releases, a refresh): the run gives the queue up to it after the
 * folder it is at, and goes on in its next run. */
static gboolean
queue_wanted(
	AxisMusic  *self,
	gboolean   *wanted,
	GError    **error
){
	g_autoptr(AxisDbResult) result = NULL;

	*wanted = FALSE;
	if (!axis_db_pool_exec(self->pool, "SELECT EXISTS (SELECT 1 FROM job WHERE queue = '" AXIS_META_QUEUE "'"
	        " AND state = 'queued' AND kind <> '" AXIS_MUSIC_IDENTIFY_KIND "' AND run_at <= now())", 0, NULL, &result,
	        error))
		return FALSE;
	*wanted = row_bool(result, 0, 0);
	return TRUE;
}

/* Whether MusicBrainz is held back past the monotonic time @start_by: a
 * pause it asked for (*@paused; *@busy, one as short as a busy MusicBrainz
 * asks everyone for), or the back-off after its failures (the metadata
 * layer's limiter).  The run then asks nothing and marks no folder:
 * neither is the folders' doing. */
static gboolean
held_past(
	AxisMusic  *self,
	gint64      start_by,
	gboolean   *paused,
	gboolean   *busy
){
	const AxisMetaProviderInfo *info = axis_music_provider(self);
	gint64 start_by_real = g_get_real_time() + (start_by - g_get_monotonic_time());
	gboolean held = FALSE;
	guint i;

	*paused = FALSE;
	*busy = FALSE;
	for (i = 0; info != NULL && i < axis_meta_n_providers(self->meta); i++) {
		AxisMetaProviderStatus status;

		if (axis_meta_provider_at(self->meta, i) != info)
			continue;
		axis_meta_provider_status(self->meta, i, &status);
		held = MAX(status.limit.paused_until_us, status.limit.backoff_until_us) > start_by_real;
		*paused = held && status.limit.paused_until_us >= status.limit.backoff_until_us;
		*busy = *paused && status.limit.paused_until_us - g_get_real_time() <=
			(gint64)AXIS_META_MUSICBRAINZ_BUSY_WAIT_S * G_USEC_PER_SEC;
		axis_meta_provider_status_clear(&status);
		break;
	}
	return held;
}

/* The run's own pause after the @n-th time in a row (from 1) that
 * MusicBrainz asked this address to slow down for a folder (never when it
 * was busy: the provider asks again then, at its pace), on top of the wait it
 * asked for, which the limiter keeps: AXIS_MUSIC_IDENTIFY_SLOW_S, twice as
 * long each further time, at most AXIS_MUSIC_IDENTIFY_SLOW_MAX_S (2, 4, 8,
 * 16, 16 seconds); for tests, that many milliseconds of identify_slow_ms. */
static gint64
slow_pause_us(
	AxisMusic *self,
	guint      n
){
	gint64 pause = self->identify_slow_ms > 0 ? (gint64)self->identify_slow_ms * 1000 :
		(gint64)AXIS_MUSIC_IDENTIFY_SLOW_S * G_USEC_PER_SEC;
	gint64 most = pause * (AXIS_MUSIC_IDENTIFY_SLOW_MAX_S / AXIS_MUSIC_IDENTIFY_SLOW_S);
	guint k;

	for (k = 1; k < n && pause < most; k++)
		pause *= 2;
	return MIN(pause, most);
}

/* Waits @us, or until @cancellable: %FALSE when it was cancelled. */
static gboolean
pause_for(
	gint64        us,
	GCancellable *cancellable
){
	gint64 end = g_get_monotonic_time() + us;

	while (!g_cancellable_is_cancelled(cancellable)) {
		gint64 left = end - g_get_monotonic_time();

		if (left <= 0)
			return TRUE;
		g_usleep((gulong)MIN(left, 100000));
	}
	return FALSE;
}

/*
 * How the releases of the folders recognized before were chosen, recorded
 * for those that lack it (R9 of design.md section 13): the folders
 * recognized before Axis recorded it, and those that this job recognized
 * since, by a run that had nothing to read or to match.  Those whose album's
 * releases Axis has come first, and ask nothing.  A look-up that did not
 * answer is no problem of the folder's, and nothing is written of it.
 *
 * MusicBrainz busy to the run's end, or the run's time up, is no failure, as
 * in matching: the run ends, and the next one goes on with that folder.  After
 * a failure, a pause that MusicBrainz asked this address for, or an album that
 * had a run of its own and answers and was not done, MusicBrainz is not asked
 * for this again for AXIS_MUSIC_IDENTIFY_RETRY_S, twice as long after each
 * further time in a row, and the next time another folder is taken first.
 */
static gboolean
record_hows(
	AxisMusic                *self,
	gint64                    start_by,
	GCancellable             *cancellable,
	AxisMusicIdentifyReport  *report,
	GError                  **error
){
	guint folders = 0;

	while (g_get_monotonic_time() < start_by && folders < AXIS_MUSIC_IDENTIFY_RUN_FOLDERS &&
	       !g_cancellable_is_cancelled(cancellable)) {
		g_autoptr(AxisDbResult) next = NULL;
		g_autofree gchar *after = int_text(self->how_after);
		const gchar *params[2];
		const guint sent = report->sent;
		const guint answers = report->answered;
		Looked looked = LOOKED_UP;
		gboolean wanted = FALSE;
		gboolean paused = FALSE;
		gboolean busy = FALSE;
		gint64 unit;

		if (folders > 0 && !queue_wanted(self, &wanted, error))
			return FALSE;
		if (wanted) {
			report->yielded = TRUE;
			break;
		}
		params[0] = g_get_monotonic_time() >= self->how_wait_until && !held_past(self, start_by, &paused, &busy) ?
			"true" : "false";
		params[1] = after;
		if (!axis_db_pool_exec(self->pool, "SELECT u.id FROM music_disk_unit u LEFT JOIN meta_music_group g"
		        " ON g.title_id = u.title_id WHERE u.state = 'sure' AND u.kind = 'album' AND u.release_how IS NULL"
		        " AND u.gone_at IS NULL AND u.files_read AND u.title_id IS NOT NULL AND u.release_id IS NOT NULL"
		        " AND ($1::boolean OR g.releases_fetched_at IS NOT NULL)"
		        " ORDER BY (g.releases_fetched_at IS NULL), (u.id <= $2::bigint), u.id LIMIT 1", 2, params, &next,
		        error))
			return FALSE;
		if (axis_db_result_get_n_rows(next) == 0)
			break;
		unit = row_int(next, 0, 0);
		if (!record_how(self, unit, start_by, cancellable, report, &looked, error))
			return FALSE;
		folders++;
		if (looked == LOOKED_UP) {
			if (report->sent > sent)
				self->how_failed = 0;
			continue;
		}
		if (g_cancellable_is_cancelled(cancellable))
			break;
		if ((looked == LOOKED_BUSY || looked == LOOKED_LATER) && (folders > 1 || report->answered == answers)) {
			report->busy = looked == LOOKED_BUSY;
			break;
		}
		self->how_after = unit;
		self->how_wait_until = g_get_monotonic_time() + MIN((gint64)AXIS_MUSIC_IDENTIFY_RETRY_S <<
			MIN(self->how_failed, 10), (gint64)RETRY_MAX_S) * G_USEC_PER_SEC;
		self->how_failed++;
	}
	return TRUE;
}

gchar *
axis_music_identify_said(const AxisMusicIdentifyReport *report)
{
	GString *said = g_string_new(NULL);

	g_string_append_printf(said, "%u folders read, %u looked at: %u recognized, %u wait for you, %u not recognized",
		report->read, report->looked, report->sure, report->asked, report->not_recognized);
	if (report->recorded > 0)
		g_string_append_printf(said, "; how the release was chosen was recorded for %u folders", report->recorded);
	if (report->sent > 0)
		g_string_append_printf(said, "; MusicBrainz's requests: %u answered, %u turned away as busy", report->answered,
			report->turned_away);
	if (report->sent > report->answered + report->turned_away + report->unconnected)
		g_string_append_printf(said, ", %u failed", report->sent - report->answered - report->turned_away -
			report->unconnected);
	if (report->unconnected > 0)
		g_string_append_printf(said, ", %u failed because no connection to MusicBrainz could be opened",
			report->unconnected);
	if (report->away)
		g_string_append(said, "; MusicBrainz could not be asked, so the rest waits");
	if (report->busy)
		g_string_append(said, "; MusicBrainz is busy, so Axis asks again by itself: the next run starts with the folder "
			"it was at");
	if (report->slowed)
		g_string_append(said, "; MusicBrainz asked Axis to slow down, so the next run starts with the folder it was at");
	return g_string_free(said, FALSE);
}

gboolean
axis_music_identify_run(
	AxisMusic                *self,
	GCancellable             *cancellable,
	AxisMusicIdentifyReport  *report,
	GError                  **error
){
	gint64 started = g_get_monotonic_time();
	gint64 read_until = started + (gint64)READ_S * G_USEC_PER_SEC;
	gint64 run_us = (gint64)(self->identify_run_ms > 0 ? self->identify_run_ms : AXIS_MUSIC_IDENTIFY_RUN_S * 1000) *
		1000;
	gint64 until = started + run_us;
	/* No look-up starts in the run's last part (AXIS_MUSIC_IDENTIFY_ROOM_S
	 * of its AXIS_MUSIC_IDENTIFY_RUN_S), so that the last one finishes
	 * about when the run ends.  The run's end never cuts a request: a
	 * request has its own limits only. */
	gint64 start_by = until - run_us * AXIS_MUSIC_IDENTIFY_ROOM_S / AXIS_MUSIC_IDENTIFY_RUN_S;
	guint folders = 0;
	guint failed_in_a_row = 0;
	guint slowed = 0;
	gint64 again = 0;
	gboolean answered = FALSE;
	gboolean idle = FALSE;

	g_return_val_if_fail(self != NULL && report != NULL, FALSE);

	memset(report, 0, sizeof(*report));
	/* (The module off: nothing is grouped, read or asked.) */
	if (axis_music_provider(self) == NULL)
		return TRUE;
	if (!group_roots(self, report, error) || !copies_again(self, error))
		return FALSE;
	if (self->probe == NULL)
		return TRUE;
	/* Reading: a folder that cannot be read now waits, and the others are
	 * read. */
	while (g_get_monotonic_time() < MIN(read_until, until) && !g_cancellable_is_cancelled(cancellable)) {
		gint64 unit = next_unit(self, TRUE, error);
		gboolean stop = FALSE;

		if (unit < 0)
			return FALSE;
		if (unit == 0)
			break;
		if (!read_unit(self, unit, cancellable, &stop, error))
			return FALSE;
		if (stop)
			break;
		report->read++;
	}
	/* Matching, within the run's time: a person's job on the metadata queue
	 * goes first, a folder MusicBrainz does not answer for waits while the
	 * others go on, one it is busy for is asked about again at the pace
	 * until the run's time is up (the provider's get()), and one it asks
	 * Axis to slow down for after a pause; or by the next run, as it was. */
	while (g_get_monotonic_time() < start_by && folders < AXIS_MUSIC_IDENTIFY_RUN_FOLDERS &&
	       !g_cancellable_is_cancelled(cancellable)) {
		gint64 unit;
		Looked came = LOOKED_UP;
		gboolean wanted = FALSE;
		gboolean paused = FALSE;
		gboolean busy = FALSE;
		guint answers = report->answered;

		report->in_tries = FALSE;
		/* (After one folder at least, so that a queue that is never empty
		 * does not keep recognition from going on.) */
		if ((folders > 0 || again > 0) && !queue_wanted(self, &wanted, error))
			return FALSE;
		if (wanted) {
			report->yielded = TRUE;
			break;
		}
		unit = again > 0 ? again : next_unit(self, FALSE, error);
		again = 0;
		if (unit < 0)
			return FALSE;
		if (unit == 0) {
			idle = folders == 0 && report->read == 0;
			break;
		}
		/* MusicBrainz held back past the run's time (a long wait it asked
		 * for, the back-off after its failures): nothing is asked, and the
		 * folder stays as it was, the next run's first. */
		if (held_past(self, start_by, &paused, &busy)) {
			if (busy)
				report->busy = TRUE;
			else if (paused)
				report->slowed = TRUE;
			else
				report->away = TRUE;
			break;
		}
		if (!examine(self, unit, start_by, answered, cancellable, report, &came, error))
			return FALSE;
		/* A folder that had a run of its own, and many answers, and was not
		 * done (an album of very many releases), or one answer and ran out of
		 * time in its second tries, which start again from the first search:
		 * it goes behind the others, or every run would start with it and
		 * end in it. */
		if ((came == LOOKED_BUSY || came == LOOKED_LATER) && folders == 0 &&
		    report->answered - answers >= (report->in_tries ? 1 : LONG_ANSWERS) && !g_cancellable_is_cancelled(cancellable) &&
		    !store_wait(self, unit, TRUE, "Looking this folder up took longer than one run may. Axis asks again later.",
		        NULL, error))
			return FALSE;
		/* (Busy to the run's end: the folder as it was.) */
		if (came == LOOKED_BUSY) {
			report->looked--;
			report->busy = TRUE;
			break;
		}
		/* (The same folder after the pause, counted once; its time over
		 * before it was asked again, it stays as it was.) */
		if (came == LOOKED_SLOW || (came == LOOKED_LATER && slowed > 0)) {
			gint64 pause;

			report->looked--;
			if (came == LOOKED_LATER) {
				report->slowed = TRUE;
				break;
			}
			pause = slow_pause_us(self, ++slowed);
			if (g_get_monotonic_time() + pause >= start_by || !pause_for(pause, cancellable)) {
				report->slowed = TRUE;
				break;
			}
			again = unit;
			continue;
		}
		slowed = 0;
		folders++;
		failed_in_a_row = came == LOOKED_FAILED ? failed_in_a_row + 1 : 0;
		answered = answered || came == LOOKED_UP;
		if ((came != LOOKED_UP && came != LOOKED_FAILED) || failed_in_a_row >= FAILED_IN_A_ROW)
			break;
	}
	/* (A folder still to be asked about again after a slow-down, the run's
	 * time over or the queue given up first: as it was, the next run's
	 * first.) */
	if (again > 0)
		report->slowed = TRUE;
	/* (Nothing to read or match: how the releases of the folders recognized
	 * before were chosen is recorded.) */
	return !idle || record_hows(self, start_by, cancellable, report, error);
}

/* ── For the pages ──────────────────────────────────────────────── */

gboolean
axis_music_disk_progress(
	AxisMusic              *self,
	AxisMusicDiskProgress  *progress,
	GError                **error
){
	g_autoptr(AxisDbResult) result = NULL;

	memset(progress, 0, sizeof(*progress));
	if (!axis_db_pool_exec(self->pool, "SELECT count(*) FILTER (WHERE kind = 'album'),"
	        " count(*) FILTER (WHERE kind = 'album' AND state <> 'pending'),"
	        " count(*) FILTER (WHERE kind = 'album' AND state = 'sure'),"
	        " count(*) FILTER (WHERE kind = 'album' AND state = 'asked'),"
	        " count(*) FILTER (WHERE kind = 'album' AND state = 'not_recognized'),"
	        " count(*) FILTER (WHERE kind = 'songs'), coalesce(sum(files) FILTER (WHERE kind = 'songs'), 0),"
	        " (SELECT count(*) FROM library_root r WHERE r.media_type = 'music' AND r.mode = 'keep'),"
	        " (SELECT count(*) FROM library_root r JOIN library_root_state s ON s.root_id = r.id"
	        "  WHERE r.media_type = 'music' AND r.mode = 'keep' AND s.last_complete_scan_id IS NULL),"
	        " count(*) FILTER (WHERE kind = 'album' AND state = 'asked' AND cardinality(candidates) = 1)"
	        " FROM music_disk_unit WHERE gone_at IS NULL", 0, NULL, &result, error))
		return FALSE;
	progress->albums = row_int(result, 0, 0);
	progress->looked = row_int(result, 0, 1);
	progress->sure = row_int(result, 0, 2);
	progress->asked = row_int(result, 0, 3);
	progress->not_recognized = row_int(result, 0, 4);
	progress->songs = row_int(result, 0, 5);
	progress->song_files = row_int(result, 0, 6);
	progress->roots = row_int(result, 0, 7);
	progress->unscanned = row_int(result, 0, 8);
	progress->proposed = row_int(result, 0, 9);
	return TRUE;
}

static void
candidate_free(AxisMusicDiskCandidate *candidate)
{
	g_free(candidate->label);
	g_free(candidate->note);
	g_free(candidate);
}

void
axis_music_disk_unit_free(AxisMusicDiskUnit *unit)
{
	if (unit == NULL)
		return;
	g_free(unit->root_name);
	g_free(unit->kind);
	g_free(unit->shown);
	g_free(unit->state);
	g_free(unit->code);
	g_free(unit->reason);
	g_free(unit->read_artist);
	g_free(unit->read_album);
	g_free(unit->name_artist);
	g_free(unit->name_album);
	g_free(unit->album_label);
	g_free(unit->answer_label);
	if (unit->candidates != NULL)
		g_ptr_array_unref(unit->candidates);
	g_free(unit->decided_by);
	g_free(unit->problem);
	g_free(unit);
}

#define LABEL_SQL(t) \
	t ".title || coalesce(' (' || " t ".year || ')', '') || coalesce(' by ' || (SELECT string_agg(" \
	"coalesce(c.credited, ar.name) || coalesce(c.join_phrase, ''), '' ORDER BY c.position) FROM meta_music_credit c" \
	" JOIN meta_music_artist ar ON ar.id = c.artist_id WHERE c.title_id = " t ".id), '')"

gboolean
axis_music_disk_list(
	AxisMusic    *self,
	const gchar  *state,
	gint64        unit_id,
	gint64        also,
	guint         offset,
	guint         limit,
	GPtrArray   **units,
	gint64       *total,
	GError      **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(GPtrArray) out = g_ptr_array_new_with_free_func((GDestroyNotify)axis_music_disk_unit_free);
	g_autofree gchar *id = int_text(unit_id);
	g_autofree gchar *kept = int_text(also);
	g_autofree gchar *from = g_strdup_printf("%u", offset);
	g_autofree gchar *most = g_strdup_printf("%u", MAX(limit, 1));
	const gchar *params[5];
	guint i;

	*units = NULL;
	*total = 0;
	params[0] = state != NULL ? state : "asked";
	params[1] = id;
	params[2] = from;
	params[3] = most;
	params[4] = kept;
	if (!axis_db_pool_exec(self->pool, "SELECT u.id, u.root_id, r.name, u.kind, u.shown, u.files, u.state, u.code,"
	        " u.reason, u.read_artist, u.read_album, u.name_artist, u.name_album, coalesce(u.album_id, 0),"
	        " (SELECT " LABEL_SQL("t") " FROM music_album a JOIN meta_title t ON t.id = a.title_id"
	        "  WHERE a.id = u.album_id), u.candidates::text, u.answer_title_id IS NOT NULL OR u.search_album IS NOT NULL,"
	        " u.decided_by, count(*) OVER (), u.problem, u.retry_after > now(),"
	        " (SELECT " LABEL_SQL("t") " FROM meta_title t WHERE t.id = u.answer_title_id)"
	        " FROM music_disk_unit u JOIN library_root r ON r.id = u.root_id"
	        " WHERE CASE WHEN $2::bigint > 0 THEN u.id = $2::bigint WHEN $1 = 'songs' THEN u.kind = 'songs'"
	        " ELSE (u.state = $1 OR u.id = $5::bigint) AND u.kind = 'album' END AND (u.gone_at IS NULL OR $2::bigint > 0)"
	        " ORDER BY u.kind, r.name, u.path LIMIT $4::integer OFFSET $3::integer", 5, params, &result, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		AxisMusicDiskUnit *unit = g_new0(AxisMusicDiskUnit, 1);
		const gchar *candidates = axis_db_result_get_text(result, i, 15);

		unit->id = row_int(result, i, 0);
		unit->root_id = row_int(result, i, 1);
		unit->root_name = db_text(result, i, 2);
		unit->kind = db_text(result, i, 3);
		unit->shown = db_text(result, i, 4);
		unit->files = (gint)row_int(result, i, 5);
		unit->state = db_text(result, i, 6);
		unit->code = db_text(result, i, 7);
		unit->reason = db_text(result, i, 8);
		unit->read_artist = db_text(result, i, 9);
		unit->read_album = db_text(result, i, 10);
		unit->name_artist = db_text(result, i, 11);
		unit->name_album = db_text(result, i, 12);
		unit->album_id = row_int(result, i, 13);
		unit->album_label = db_text(result, i, 14);
		unit->person = row_bool(result, i, 16);
		unit->decided_by = db_text(result, i, 17);
		unit->candidates = g_ptr_array_new_with_free_func((GDestroyNotify)candidate_free);
		*total = row_int(result, i, 18);
		unit->problem = db_text(result, i, 19);
		unit->waits = row_bool(result, i, 20);
		unit->answer_label = db_text(result, i, 21);
		if (candidates != NULL && strcmp(candidates, "{}") != 0) {
			g_autoptr(AxisDbResult) labels = NULL;
			const gchar *cp[1];
			guint k;

			cp[0] = candidates;
			if (!axis_db_pool_exec(self->pool, "SELECT t.id, " LABEL_SQL("t") ", nullif(concat_ws('; ',"
			        " initcap(g.primary_type), (SELECT string_agg(ar.disambiguation, '; ') FROM meta_music_credit c"
			        " JOIN meta_music_artist ar ON ar.id = c.artist_id WHERE c.title_id = t.id"
			        " AND ar.disambiguation <> '')), '') FROM unnest($1::bigint[]) WITH ORDINALITY AS x (id, n)"
			        " JOIN meta_title t ON t.id = x.id LEFT JOIN meta_music_group g ON g.title_id = t.id ORDER BY x.n",
			        1, cp, &labels, error)) {
				axis_music_disk_unit_free(unit);
				return FALSE;
			}
			for (k = 0; k < axis_db_result_get_n_rows(labels); k++) {
				AxisMusicDiskCandidate *candidate = g_new0(AxisMusicDiskCandidate, 1);

				candidate->title_id = row_int(labels, k, 0);
				candidate->label = db_text(labels, k, 1);
				candidate->note = db_text(labels, k, 2);
				g_ptr_array_add(unit->candidates, candidate);
			}
		}
		g_ptr_array_add(out, unit);
	}
	if (axis_db_result_get_n_rows(result) == 0 && offset > 0) {
		g_autoptr(AxisDbResult) count = NULL;
		const gchar *of[2] = { params[0], kept };

		if (!axis_db_pool_exec(self->pool, "SELECT count(*) FROM music_disk_unit WHERE CASE WHEN $1 = 'songs'"
		        " THEN kind = 'songs' ELSE (state = $1 OR id = $2::bigint) AND kind = 'album' END AND gone_at IS NULL",
		        2, of, &count, error))
			return FALSE;
		*total = row_int(count, 0, 0);
	}
	*units = g_steal_pointer(&out);
	return TRUE;
}

/* A person's change of a folder, in a transaction, with the job queued. */
static gboolean
person_change(
	AxisMusic     *self,
	const gchar   *sql,
	guint          n_params,
	const gchar  **params,
	const gchar   *refused,
	GError       **error
){
	g_autoptr(AxisDbResult) result = NULL;
	AxisDbConn *conn = axis_db_pool_acquire(self->pool, error);
	gboolean ok;

	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, error) && axis_db_conn_exec(conn, sql, n_params, params, &result, error);
	if (ok && axis_db_result_get_n_rows(result) == 0) {
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXPIRED, refused);
		ok = FALSE;
	}
	ok = ok && queue_job(self, conn, error) && axis_db_conn_commit(conn, error);
	if (!ok)
		axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

gboolean
axis_music_disk_answer(
	AxisMusic    *self,
	gint64        unit_id,
	gint64        title_id,
	const gchar  *user,
	GError      **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(unit_id);
	g_autofree gchar *title = int_text(title_id);
	const gchar *params[3];

	g_return_val_if_fail(self != NULL, FALSE);

	params[0] = id;
	params[1] = title;
	params[2] = user != NULL && g_utf8_validate(user, -1, NULL) && strlen(user) <= 200 && user[0] != '\0' ? user :
		NULL;
	if (!axis_db_pool_exec(self->pool, "SELECT state, $2::bigint = ANY (candidates) FROM music_disk_unit"
	        " WHERE id = $1::bigint", 2, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0) {
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND, "there is no such folder");
		return FALSE;
	}
	if (g_strcmp0(axis_db_result_get_text(row, 0, 0), "asked") != 0) {
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXPIRED, "this folder no longer waits for an "
			"answer. Its card on Music on disk says what became of it");
		return FALSE;
	}
	if (title_id > 0 && !row_bool(row, 0, 1)) {
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_INVALID, "that album is not one of the albums "
			"Axis asked about for this folder");
		return FALSE;
	}
	if (title_id <= 0)
		return person_change(self, "UPDATE music_disk_unit SET state = 'not_recognized',"
		        " code = 'none_of_these', reason = 'You said this is none of the albums Axis asked about.',"
		        " decided_by = $3, looked_at = now() WHERE id = $1::bigint"
		        " AND state = 'asked' AND $2::bigint = 0 RETURNING id", 3, params, "this folder no longer waits for an "
		        "answer", error);
	return person_change(self, "UPDATE music_disk_unit SET state = 'pending', answer_title_id = $2::bigint,"
	        " code = NULL, reason = NULL, asked_at = now(), decided_by = $3, retry_after = NULL WHERE id = $1::bigint"
	        " AND state = 'asked'"
	        " AND $2::bigint = ANY (candidates) RETURNING id", 3, params, "this folder no longer waits for an answer",
	        error);
}

gboolean
axis_music_disk_search(
	AxisMusic    *self,
	gint64        unit_id,
	const gchar  *artist,
	const gchar  *album,
	const gchar  *user,
	GError      **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(unit_id);
	g_autofree gchar *by = clean_text(artist, -1, 500);
	g_autofree gchar *what = clean_text(album, -1, 500);
	const gchar *params[4];

	g_return_val_if_fail(self != NULL, FALSE);

	if (what == NULL || (album != NULL && strlen(album) > 2000) || (artist != NULL && strlen(artist) > 2000)) {
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_INVALID, "enter the title of the album to search "
			"for");
		return FALSE;
	}
	params[0] = id;
	if (!axis_db_pool_exec(self->pool, "SELECT kind, state, code FROM music_disk_unit WHERE id = $1::bigint", 1,
	        params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0) {
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND, "there is no such folder");
		return FALSE;
	}
	if (g_strcmp0(axis_db_result_get_text(row, 0, 0), "album") != 0 ||
	    g_strcmp0(axis_db_result_get_text(row, 0, 2), "too_many") == 0) {
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED, "Axis does not match this folder to an "
			"album: it holds loose songs, or too many files for one album");
		return FALSE;
	}
	params[1] = by;
	params[2] = what;
	params[3] = user != NULL && g_utf8_validate(user, -1, NULL) && strlen(user) <= 200 && user[0] != '\0' ? user :
		NULL;
	return person_change(self, "UPDATE music_disk_unit SET state = 'pending', search_artist = $2,"
	        " search_album = $3, answer_title_id = NULL, title_id = NULL, asked_at = now(), decided_by = $4, code = NULL,"
	        " reason = NULL, retry_after = NULL WHERE id = $1::bigint AND kind = 'album' AND state IN ('not_recognized', 'asked')"
	        " RETURNING id", 4, params, "Axis is already checking this folder", error);
}

/* ── Many answers at once ──────────────────────────────────────── */

void
axis_music_disk_proposal_free(AxisMusicDiskProposal *proposal)
{
	if (proposal == NULL)
		return;
	g_free(proposal->shown);
	g_free(proposal->label);
	g_free(proposal->reason);
	g_free(proposal);
}

/* What a yes to @proposal would link, by what is stored alone: weighed as
 * judge() weighs a person's answer, with nothing fetched and nothing
 * written.  Weak where the code itself doubts the album: the files do not fit
 * it cleanly (group_clean()), or its question is that their tags name
 * another edition or another album. */
static gboolean
weigh_proposal(
	AxisMusic              *self,
	const gchar            *code,
	AxisMusicDiskProposal  *proposal,
	GError                **error
){
	g_autoptr(Unit) unit = load_unit(self, proposal->unit_id, "asked", error);
	g_autoptr(GPtrArray) groups = g_ptr_array_new_with_free_func((GDestroyNotify)group2_free);
	g_autoptr(GPtrArray) keep = g_ptr_array_new_with_free_func(g_free);
	g_autofree AxisMusicFileFacts *facts = NULL;
	g_autoptr(GError) local = NULL;
	Group2 *group = NULL;
	Looked looked = LOOKED_UP;

	proposal->weak = TRUE;
	if (unit == NULL)
		return error == NULL || *error == NULL;
	facts = file_facts(unit, keep);
	/* (A time that is up: releases that were never fetched stay so.) */
	if (!weigh_title(self, unit, facts, proposal->title_id, NULL, TRUE, 1, NULL, NULL, &group, &looked, &local, error))
		return FALSE;
	if (group == NULL)
		return TRUE;
	g_ptr_array_add(groups, group);
	if (!weigh_widely(self, unit, facts, groups, error))
		return FALSE;
	proposal->weighed = TRUE;
	proposal->songs = songs_fitting(group, facts);
	proposal->weak = !group_clean(group) || proposal->songs < (guint)MAX(proposal->files, 0) ||
		g_strcmp0(code, "release_other") == 0 || g_strcmp0(code, "tags_other") == 0;
	return TRUE;
}

/* An array of ids for the database, "{1,2}". */
static gchar *
ids_text(const GArray *ids)
{
	GString *text = g_string_new("{");
	guint i;

	for (i = 0; ids != NULL && i < ids->len; i++)
		g_string_append_printf(text, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "", g_array_index(ids, gint64, i));
	g_string_append_c(text, '}');
	return g_string_free(text, FALSE);
}

gboolean
axis_music_disk_proposals(
	AxisMusic     *self,
	const GArray  *ids,
	const GArray  *except,
	guint          limit,
	gboolean       weigh,
	GPtrArray    **proposals,
	gint64        *total,
	GError       **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GPtrArray) out = g_ptr_array_new_with_free_func((GDestroyNotify)axis_music_disk_proposal_free);
	g_autofree gchar *wanted = ids != NULL ? ids_text(ids) : NULL;
	g_autofree gchar *left = ids_text(except);
	g_autofree gchar *most = g_strdup_printf("%u", limit);
	const gchar *params[3] = { wanted, left, most };
	guint i;

	*proposals = NULL;
	*total = 0;
	if (!axis_db_pool_exec(self->pool, "SELECT u.id, u.candidates[1], u.shown, u.files, u.reason, u.code,"
	        " " LABEL_SQL("t") ", count(*) OVER () FROM music_disk_unit u JOIN library_root r ON r.id = u.root_id"
	        " JOIN meta_title t ON t.id = u.candidates[1] WHERE u.kind = 'album' AND u.state = 'asked'"
	        " AND u.gone_at IS NULL AND cardinality(u.candidates) = 1"
	        " AND ($1::bigint[] IS NULL OR u.id = ANY ($1::bigint[])) AND u.id <> ALL ($2::bigint[])"
	        " ORDER BY r.name, u.path LIMIT $3::integer", 3, params, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		AxisMusicDiskProposal *proposal = g_new0(AxisMusicDiskProposal, 1);

		g_ptr_array_add(out, proposal);
		proposal->unit_id = row_int(rows, i, 0);
		proposal->title_id = row_int(rows, i, 1);
		proposal->shown = db_text(rows, i, 2);
		proposal->files = (gint)row_int(rows, i, 3);
		proposal->reason = db_text(rows, i, 4);
		proposal->label = db_text(rows, i, 6);
		*total = row_int(rows, i, 7);
		if (weigh && !weigh_proposal(self, axis_db_result_get_text(rows, i, 5), proposal, error))
			return FALSE;
	}
	*proposals = g_steal_pointer(&out);
	return TRUE;
}

gboolean
axis_music_disk_names(
	AxisMusic     *self,
	const GArray  *ids,
	GHashTable   **names,
	GError       **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *wanted = ids_text(ids);
	const gchar *params[1] = { wanted };
	guint i;

	*names = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, g_free);
	if (!axis_db_pool_exec(self->pool, "SELECT id, shown FROM music_disk_unit WHERE id = ANY ($1::bigint[])", 1, params,
	        &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		gint64 *id = g_new(gint64, 1);

		*id = row_int(rows, i, 0);
		g_hash_table_insert(*names, id, db_text(rows, i, 1));
	}
	return TRUE;
}

gboolean
axis_music_disk_offer(
	AxisMusic    *self,
	gint64        unit_id,
	gint64        title_id,
	GError      **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *id = int_text(unit_id);
	g_autofree gchar *title = int_text(title_id);
	const gchar *params[2] = { id, title };

	g_return_val_if_fail(self != NULL, FALSE);

	/* (At most five candidates, as the column's rule says.) */
	if (!axis_db_pool_exec(self->pool, "UPDATE music_disk_unit u SET"
	        " candidates = (ARRAY[$2::bigint] || array_remove(u.candidates, $2::bigint))[1:5],"
	        " code = CASE WHEN u.state = 'asked' THEN u.code ELSE 'searched' END,"
	        " reason = CASE WHEN u.state = 'asked' THEN u.reason ELSE 'Your search found an album. Say whether it is this"
	        " one, or search again.' END, state = 'asked'"
	        " WHERE u.id = $1::bigint AND u.kind = 'album' AND u.state IN ('asked', 'not_recognized')"
	        " AND u.code IS DISTINCT FROM 'too_many' AND u.gone_at IS NULL"
	        " AND EXISTS (SELECT 1 FROM meta_music_group g WHERE g.title_id = $2::bigint) RETURNING u.id", 2, params, &rows,
	        error))
		return FALSE;
	if (axis_db_result_get_n_rows(rows) == 0) {
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXPIRED, "this folder no longer waits for an album, "
			"or Axis no longer has that album. Look at the folder's card, and search again");
		return FALSE;
	}
	return TRUE;
}

/* ── Missing songs ──────────────────────────────────────────────── */

void
axis_music_missing_free(AxisMusicMissing *missing)
{
	if (missing == NULL)
		return;
	g_free(missing->label);
	g_free(missing->folder);
	g_clear_pointer(&missing->others, g_ptr_array_unref);
	g_clear_pointer(&missing->lacking, g_ptr_array_unref);
	g_clear_pointer(&missing->having, g_ptr_array_unref);
	g_free(missing->token);
	g_free(missing);
}

/*
 * (Stage 4.)  Where the missing songs of album @album_id go, for the
 * confirmation of "Get the missing songs": its recorded folder, the folders
 * recognition linked to it (sure, in its library folder), whether the
 * recorded one is among them, the titles of its counted release it lacks
 * and has, and the token of the folders (stored, the recorded first) in
 * @folders.
 */
static gboolean
missing_place(
	AxisDbConn        *conn,
	AxisMusicMissing  *missing,
	GPtrArray         *folders,
	GError           **error
){
	g_autoptr(AxisDbResult) album = NULL;
	g_autoptr(AxisDbResult) units = NULL;
	g_autoptr(AxisDbResult) songs = NULL;
	g_autoptr(GChecksum) sum = g_checksum_new(G_CHECKSUM_SHA256);
	g_autofree gchar *id = int_text(missing->album_id);
	const gchar *recorded;
	const gchar *params[1];
	guint i;

	params[0] = id;
	if (!axis_db_conn_exec(conn, "SELECT a.folder FROM music_album a WHERE a.id = $1::bigint", 1, params, &album,
	        error) ||
	    !axis_db_conn_exec(conn, "SELECT u.path FROM music_disk_unit u JOIN music_album a ON a.id = u.album_id"
	        " WHERE u.album_id = $1::bigint AND u.root_id = a.root_id AND u.state = 'sure' AND u.kind = 'album'"
	        " AND u.gone_at IS NULL AND u.path <> '' ORDER BY u.path LIMIT 50", 1, params, &units, error) ||
	    !axis_db_conn_exec(conn, "SELECT t.title, EXISTS (SELECT 1 FROM music_file f JOIN library_file lf"
	        " ON lf.id = f.file_id WHERE f.album_id = a.id AND f.recording_id = t.recording_id AND lf.state = 'present')"
	        " FROM music_album a JOIN meta_music_track t ON t.release_id = " AXIS_MUSIC_COUNTED_SQL
	        " WHERE a.id = $1::bigint ORDER BY t.medium, t.position LIMIT 1000", 1, params, &songs, error))
		return FALSE;
	recorded = axis_db_result_get_n_rows(album) > 0 ? axis_db_result_get_text(album, 0, 0) : NULL;
	missing->others = g_ptr_array_new_with_free_func(g_free);
	missing->lacking = g_ptr_array_new_with_free_func(g_free);
	missing->having = g_ptr_array_new_with_free_func(g_free);
	if (recorded != NULL) {
		missing->folder = axis_library_name_display(recorded);
		g_ptr_array_add(folders, g_strdup(recorded));
	}
	for (i = 0; i < axis_db_result_get_n_rows(units); i++) {
		const gchar *path = axis_db_result_get_text(units, i, 0);

		if (g_strcmp0(path, recorded) == 0) {
			missing->folder_person = TRUE;
			continue;
		}
		g_ptr_array_add(missing->others, axis_library_name_display(path));
		g_ptr_array_add(folders, g_strdup(path));
	}
	for (i = 0; i < axis_db_result_get_n_rows(songs); i++)
		g_ptr_array_add(row_bool(songs, i, 1) ? missing->having : missing->lacking, db_text(songs, i, 0));
	g_checksum_update(sum, (const guchar *)(missing->folder_person ? "beside\n" : "\n"), -1);
	for (i = 0; i < folders->len; i++) {
		g_checksum_update(sum, (const guchar *)g_ptr_array_index(folders, i), -1);
		g_checksum_update(sum, (const guchar *)"\n", 1);
	}
	missing->token = g_strndup(g_checksum_get_string(sum), 32);
	return TRUE;
}

gboolean
axis_music_missing_consent(
	AxisMusic    *self,
	gint64        album_id,
	const gchar  *token,
	const gchar  *user,
	GError      **error
){
	g_autoptr(GPtrArray) folders = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GString) array = g_string_new("{");
	g_autofree gchar *id = int_text(album_id);
	AxisMusicMissing missing;
	const gchar *params[3];
	AxisDbConn *conn;
	gboolean ok = FALSE;
	guint i;

	memset(&missing, 0, sizeof(missing));
	missing.album_id = album_id;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	if (!axis_db_conn_begin(conn, error))
		goto out;
	params[0] = id;
	if (!axis_db_conn_exec(conn, "SELECT 1 FROM music_album WHERE id = $1::bigint FOR UPDATE", 1, params, NULL, error) ||
	    !missing_place(conn, &missing, folders, error))
		goto out;
	if (token == NULL || g_strcmp0(token, missing.token) != 0) {
		g_set_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXPIRED, "the folders of %s changed since the page was "
			"shown: read it again", missing.folder != NULL ? missing.folder : "an album");
		goto out;
	}
	for (i = 0; i < folders->len; i++) {
		const gchar *path = g_ptr_array_index(folders, i);
		const gchar *p;

		g_string_append(array, i > 0 ? ",\"" : "\"");
		for (p = path; *p != '\0'; p++) {
			if (*p == '"' || *p == '\\')
				g_string_append_c(array, '\\');
			g_string_append_c(array, *p);
		}
		g_string_append_c(array, '"');
	}
	g_string_append_c(array, '}');
	params[1] = missing.folder_person ? array->str : NULL;
	params[2] = missing.folder_person ? user : NULL;
	if (!axis_db_conn_exec(conn, "UPDATE music_album SET missing_folders = $2::text[], missing_by = $3,"
	        " missing_at = CASE WHEN $2::text[] IS NULL THEN NULL ELSE now() END, updated_at = now()"
	        " WHERE id = $1::bigint", 3, params, NULL, error) ||
	    !axis_db_conn_commit(conn, error))
		goto out;
	ok = TRUE;
out:
	if (!ok)
		axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	g_free(missing.folder);
	g_clear_pointer(&missing.others, g_ptr_array_unref);
	g_clear_pointer(&missing.lacking, g_ptr_array_unref);
	g_clear_pointer(&missing.having, g_ptr_array_unref);
	g_free(missing.token);
	return ok;
}

gboolean
axis_music_missing_list(
	AxisMusic    *self,
	gint          most,
	const GArray *ids,
	guint         offset,
	guint         limit,
	GPtrArray   **albums,
	gint64       *total,
	GError      **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(GPtrArray) out = g_ptr_array_new_with_free_func((GDestroyNotify)axis_music_missing_free);
	g_autoptr(GString) list = g_string_new("{");
	g_autofree gchar *most_text = g_strdup_printf("%d", MAX(most, 0));
	g_autofree gchar *from = g_strdup_printf("%u", offset);
	g_autofree gchar *count = g_strdup_printf("%u", MAX(limit, 1));
	const gchar *params[4];
	guint i;

	*albums = NULL;
	*total = 0;
	for (i = 0; ids != NULL && i < ids->len; i++)
		g_string_append_printf(list, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "", g_array_index(ids, gint64, i));
	g_string_append_c(list, '}');
	params[0] = most_text;
	params[1] = ids != NULL ? list->str : NULL;
	params[2] = from;
	params[3] = count;
	if (!axis_db_pool_exec(self->pool, "SELECT x.id, " LABEL_SQL("t") ", x.songs, x.tracks, x.get_missing,"
	        " count(*) OVER (), x.title_id FROM (SELECT a.id, a.title_id, a.get_missing, " AXIS_MUSIC_SONGS_SQL " AS songs, "
	        AXIS_MUSIC_TRACKS_SQL " AS tracks FROM music_album a WHERE $2::bigint[] IS NULL OR a.id = ANY ($2::bigint[]))"
	        " x JOIN meta_title t ON t.id = x.title_id WHERE x.songs > 0 AND x.tracks > x.songs"
	        " AND ($2::bigint[] IS NOT NULL OR $1::integer = 0 OR x.tracks - x.songs <= $1::integer)"
	        " ORDER BY x.tracks - x.songs, t.title, x.id LIMIT $4::integer OFFSET $3::integer", 4, params, &result,
	        error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		AxisMusicMissing *missing = g_new0(AxisMusicMissing, 1);

		missing->album_id = row_int(result, i, 0);
		missing->label = db_text(result, i, 1);
		missing->songs = (gint)row_int(result, i, 2);
		missing->tracks = (gint)row_int(result, i, 3);
		missing->get_missing = row_bool(result, i, 4);
		*total = row_int(result, i, 5);
		missing->title_id = row_int(result, i, 6);
		g_ptr_array_add(out, missing);
	}
	/* (The confirmation's: where their songs go.) */
	if (ids != NULL && out->len > 0) {
		AxisDbConn *conn = axis_db_pool_acquire(self->pool, error);

		if (conn == NULL)
			return FALSE;
		for (i = 0; i < out->len; i++) {
			g_autoptr(GPtrArray) folders = g_ptr_array_new_with_free_func(g_free);

			if (!missing_place(conn, g_ptr_array_index(out, i), folders, error)) {
				axis_db_pool_release(self->pool, conn);
				return FALSE;
			}
		}
		axis_db_pool_release(self->pool, conn);
	}
	*albums = g_steal_pointer(&out);
	return TRUE;
}

/* ── What was put into an import folder (stage 4's second part) ─── */

void
axis_music_drop_verdict_clear(AxisMusicDropVerdict *verdict)
{
	if (verdict == NULL)
		return;
	g_clear_pointer(&verdict->state, g_free);
	g_clear_pointer(&verdict->code, g_free);
	g_clear_pointer(&verdict->reason, g_free);
	g_clear_pointer(&verdict->candidates, g_array_unref);
	verdict->title_id = 0;
}

/* What the probe said of one file, as a file of a folder on disk is read
 * back from music_disk_file (store_read()'s bounds, the same). */
static gboolean
drop_file(
	const AxisMusicDropFile *in,
	DiskFile                *file
){
	const AxisMediaInfo *info = in->info;
	const AxisMediaMusicTags *tags;
	gint disc = 0;

	memset(file, 0, sizeof(*file));
	if (info == NULL || g_strcmp0(info->status, "ok") != 0 || info->audio_streams <= 0)
		return FALSE;
	tags = &info->music;
	file->name = g_strdup(in->name != NULL ? in->name : "");
	file->dir = g_strdup(in->dir);
	file->ok = TRUE;
	file->duration_ms = info->duration_ms > 0 && info->duration_ms <= 86399999 ? info->duration_ms : 0;
	file->codec = info->audio_codec != NULL && strlen(info->audio_codec) <= 40 ? g_strdup(info->audio_codec) : NULL;
	file->lossless = info->audio_lossless < 0 ? -1 : info->audio_lossless > 0 ? 1 : 0;
	file->bit_depth = info->audio_bit_depth >= 1 && info->audio_bit_depth <= 64 ? info->audio_bit_depth : 0;
	file->sample_rate = info->audio_sample_rate >= 1 && info->audio_sample_rate <= 1536000 ?
		info->audio_sample_rate : 0;
	file->bitrate = info->audio_bitrate_total > 0 ? info->audio_bitrate_total : 0;
	file->track = tags->track >= 1 && tags->track <= 999 ? tags->track : 0;
	file->track_total = tags->track_total >= 1 && tags->track_total <= 999 ? tags->track_total : 0;
	file->disc = tags->disc >= 1 && tags->disc <= 999 ? tags->disc : 0;
	file->disc_total = tags->disc_total >= 1 && tags->disc_total <= 999 ? tags->disc_total : 0;
	file->title = clean_text(tags->title, -1, 1000);
	file->artist = clean_text(tags->artist, -1, 1000);
	file->album_artist = clean_text(tags->album_artist, -1, 1000);
	{
		g_autofree gchar *album = clean_text(tags->album, -1, 1000);

		file->album = without_disc(album, &disc);
	}
	if (file->disc <= 0 && disc > 0)
		file->disc = disc;
	file->date = clean_text(tags->date, -1, 64);
	file->release_id = g_strdup(mbid_or_null(tags->release_id));
	file->group_id = g_strdup(mbid_or_null(tags->release_group_id));
	file->recording_id = g_strdup(mbid_or_null(tags->recording_id));
	return TRUE;
}

gboolean
axis_music_identify_drop(
	AxisMusic             *self,
	const gchar           *path,
	GPtrArray             *files,
	gint64                 answer,
	GCancellable          *cancellable,
	AxisMusicDropVerdict  *verdict,
	GError               **error
){
	g_autoptr(Unit) unit = g_new0(Unit, 1);
	AxisMusicIdentifyReport report;
	gint64 until = g_get_monotonic_time() + (gint64)(self->identify_run_ms > 0 ? self->identify_run_ms :
		AXIS_MUSIC_IDENTIFY_RUN_S * 1000) * 1000;
	Looked came = LOOKED_UP;
	guint i;

	g_return_val_if_fail(self != NULL && path != NULL && files != NULL && verdict != NULL, FALSE);

	memset(verdict, 0, sizeof(*verdict));
	memset(&report, 0, sizeof(report));
	unit->path = g_strdup(path);
	unit->shown = shown_of(path);
	unit->stamp = g_strdup("");
	unit->answer = answer;
	unit->files = g_array_new(FALSE, TRUE, sizeof(DiskFile));
	g_array_set_clear_func(unit->files, (GDestroyNotify)disk_file_clear);
	unit->unopened = g_ptr_array_new_with_free_func(g_free);
	unit->drop = verdict;
	names_of(path, &unit->name_artist, &unit->name_album, &unit->name_year);
	for (i = 0; i < files->len; i++) {
		const AxisMusicDropFile *in = g_ptr_array_index(files, i);
		DiskFile file;

		if (drop_file(in, &file))
			g_array_append_val(unit->files, file);
		else if (in->info == NULL)
			g_ptr_array_add(unit->unopened, g_strdup(in->name != NULL ? in->name : ""));
	}
	unit_sum(unit);
	if (!judge(self, unit, until, TRUE, cancellable, &report, &came, error)) {
		axis_music_drop_verdict_clear(verdict);
		return FALSE;
	}
	/* (A run that stopped before it decided: asked again later.) */
	if (verdict->state == NULL) {
		verdict->state = g_strdup("later");
		verdict->reason = g_strdup("Axis did not finish looking this folder up. It looks again in a minute.");
	}
	return TRUE;
}
