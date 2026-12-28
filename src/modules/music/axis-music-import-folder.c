/*
 * axis-music-import-folder.c - the music put into an import folder of Music
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 4's second part, task 6.7; design.md section
 * 11, "The import folder".)  A library folder for Music of the kind Import
 * is looked at every minute.  Each name at its top is one drop: an album's
 * folder (with its disc folders), or a file on its own.  A drop is taken
 * once two looks AXIS_MUSIC_IMPORT_SETTLE_S apart found it the same and its
 * last change is that old, and none of its audio files is open for writing
 * (a read lease, axis_import_watch_lease()).  Then, in order:
 *
 *  - its hostile cases, each with its own outcome: a link (never followed),
 *    something that is not a regular file, folders too deep or a path too
 *    long, a name with a control character, a name a program writes to
 *    first (still being written: it settles again), an archive (never
 *    unpacked), a song on its own at the top, no audio file at all, more
 *    than AXIS_MUSIC_IMPORT_SONGS_MAX audio files, and the songs of more
 *    than one album's folder: each waits with its reason, and nothing of
 *    it is moved;
 *  - its audio files read (each opened without following a link and
 *    without blocking) and recognized by the rules of Music on disk
 *    (axis_music_identify_drop()): sure is filed; asked and not recognized
 *    wait for a person;
 *  - an album recognized for sure that Axis does not have waits for "Add
 *    the album and file it", unless the folder's choices add it (with its
 *    switch off); an album whose every song Axis has is not filed, and says
 *    so;
 *  - the rest is filed by the import of a download (axis_import_manual_on(),
 *    an import of the kind "folder": the same checks of its files, the same
 *    naming, the same question before it files among a person's own songs,
 *    and its files moved, as a download's are).  Its question waits on the
 *    import folder's page, and is answered there.
 *
 * Once filed, and when its folder's choices say so, what is left in the
 * drop goes to the recycle folder of its disk (only when no audio file is
 * left in it), and the folders left empty are removed.  Nothing else is
 * ever deleted.
 */

#include "modules/music/axis-music-private.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <dirent.h>

#include "import/axis-import-watch.h"
#include "jobs/axis-job-builtin.h"
#include "jobs/axis-job-lifecycle.h"
#include "library/axis-library-kind.h"
#include "library/axis-library-name.h"
#include "probe/axis-probe.h"
#include "storage/axis-storage-open.h"
#include "storage/axis-volume-guard.h"
#include "storage/axis-volume-write.h"

/* After MusicBrainz could not be asked, a drop waits this long, twice as
 * long after each further try (at most a day). */
#define RETRY_S      600
#define RETRY_MAX_S  86400
/* After another import of its album, or with a file still being written,
 * a drop is tried again this soon, twice as long after each further try
 * (at most a quarter of an hour), and none of its files is read meanwhile.
 * Its tries are counted apart from MusicBrainz's (music_drop.busy_attempts),
 * from 0 again once it gets past them. */
#define BUSY_S       60
#define BUSY_MAX_S   900
/* The names shown of each import folder. */
#define DROPS_SHOWN  200
/* Names said in one sentence. */
#define NAMES_SAID   3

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

	if (result == NULL || axis_db_result_is_null(result, row, column))
		return 0;
	axis_db_result_get_int64(result, row, column, &value);
	return value;
}

static gboolean
row_bool(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	return g_strcmp0(axis_db_result_get_text(result, row, column), "t") == 0;
}

static gchar *
row_text(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	return g_strdup(axis_db_result_get_text(result, row, column));
}

/* The bytes of a stored name or path, or %NULL. */
static gchar *
decoded(const gchar *stored)
{
	GString *bytes = NULL;

	if (stored == NULL || !axis_library_name_decode(stored, &bytes))
		return NULL;
	return g_string_free(bytes, FALSE);
}

static gchar *
shown(const gchar *stored)
{
	return axis_library_name_display(stored != NULL ? stored : "");
}

void
axis_music_set_import_settle_ms(
	AxisMusic *self,
	gint       ms
){
	g_return_if_fail(self != NULL);

	self->import_settle_ms = ms;
}

void
axis_music_set_import_look_max(
	AxisMusic *self,
	guint      entries
){
	g_return_if_fail(self != NULL);

	self->import_look_max = entries;
}

static guint
look_max(AxisMusic *self)
{
	return self->import_look_max > 0 ? self->import_look_max : AXIS_IMPORT_WATCH_MAX_ENTRIES;
}

static gint64
settle_us(AxisMusic *self)
{
	return self->import_settle_ms >= 0 ? (gint64)self->import_settle_ms * 1000 :
		(gint64)AXIS_MUSIC_IMPORT_SETTLE_S * G_USEC_PER_SEC;
}

/* Queues the job now (one at a time). */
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
	spec.kind = AXIS_MUSIC_IMPORT_FOLDER_KIND;
	spec.queue = AXIS_JOB_MAINTENANCE_QUEUE;
	spec.dedupe_key = AXIS_MUSIC_IMPORT_FOLDER_KEY;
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

/* ── The answer to filing among a person's songs ───────────────── */

gboolean
axis_music_drop_agreed(
	AxisDbConn  *conn,
	gint64       album_id,
	gchar      **how,
	gchar      **question,
	gchar      **near,
	gchar      **folder,
	gboolean    *tags,
	GError     **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *album = int_text(album_id);
	const gchar *params[1];

	*how = NULL;
	*question = NULL;
	*near = NULL;
	*folder = NULL;
	*tags = FALSE;
	params[0] = album;
	/* (One open import of an album at a time: its drop is the one.  The
	 * folder's "Tag what this folder brings in" as it is now, off for a
	 * folder whose choices were never saved.) */
	if (!axis_db_conn_exec(conn, "SELECT d.agreed_how, d.agreed_question, r.name, d.near_question,"
	        " coalesce(f.tags, false) FROM music_drop d JOIN import i ON i.id = d.import_id"
	        " JOIN library_root r ON r.id = d.root_id LEFT JOIN music_import_folder f ON f.root_id = d.root_id"
	        " WHERE d.album_id = $1::bigint AND i.kind = 'folder' AND i.state IN ('waiting', 'running', 'blocked')"
	        " ORDER BY d.agreed_how IS NULL LIMIT 1", 1, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) > 0) {
		*how = row_text(row, 0, 0);
		*question = row_text(row, 0, 1);
		*folder = row_text(row, 0, 2);
		*near = row_text(row, 0, 3);
		*tags = row_bool(row, 0, 4);
	}
	return TRUE;
}

/* ── What a look found ──────────────────────────────────────────── */

/* An import folder of Music and its choices. */
typedef struct
{
	gint64    id;
	gint64    volume_id;
	gchar    *rel_path;
	gchar    *name;
	gint64    dest_root_id;
	gint64    profile_id;
	gboolean  add_albums;
	gboolean  cleanup;
	/* Where the looks are (music_import_folder): the stored name of the
	 * last whole drop of the last look ("" from the top), the pass, and
	 * whether each look of it read every folder. */
	gchar    *cursor;
	gint64    pass;
	gboolean  pass_clean;
} Folder;

static void
folder_free(Folder *folder)
{
	g_free(folder->rel_path);
	g_free(folder->name);
	g_free(folder->cursor);
	g_free(folder);
}

#define FOLDER_COLUMNS "r.id, r.volume_id, r.rel_path, r.name, coalesce(f.dest_root_id, 0), coalesce(f.profile_id, 0)," \
	" coalesce(f.add_albums, true), coalesce(f.cleanup, false), coalesce(f.look_cursor, ''), coalesce(f.look_pass, 0)," \
	" coalesce(f.pass_clean, true)"

static Folder *
folder_from(
	AxisDbResult *rows,
	guint         i
){
	Folder *folder = g_new0(Folder, 1);

	folder->id = row_int(rows, i, 0);
	folder->volume_id = row_int(rows, i, 1);
	folder->rel_path = row_text(rows, i, 2);
	folder->name = row_text(rows, i, 3);
	folder->dest_root_id = row_int(rows, i, 4);
	folder->profile_id = row_int(rows, i, 5);
	folder->add_albums = row_bool(rows, i, 6);
	folder->cleanup = row_bool(rows, i, 7);
	folder->cursor = row_text(rows, i, 8);
	if (folder->cursor == NULL)
		folder->cursor = g_strdup("");
	folder->pass = row_int(rows, i, 9);
	folder->pass_clean = row_bool(rows, i, 10);
	return folder;
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC(Folder, folder_free)

/* One name at the top, as the look found it. */
typedef struct
{
	gchar      *name;		/* stored */
	gboolean    is_folder;
	/* It alone filled the look's bound: what was seen of it is part of it. */
	gboolean    cut;
	GPtrArray  *entries;	/* AxisImportWatchEntry, borrowed */
	gchar      *signature;
	gint64      newest_ns;
	guint64     top_ino;
	guint       files;
	guint       songs;
	guint64     size;
} Seen;

static void
seen_free(Seen *seen)
{
	g_free(seen->name);
	g_ptr_array_unref(seen->entries);
	g_free(seen->signature);
	g_free(seen);
}

/* Every regular file is listed: a drop's companions are counted, and an
 * archive or a file that is no music is told apart. */
static gboolean
take_all(
	const gchar *name,
	gpointer     data
){
	(void)name;
	(void)data;
	return TRUE;
}

static gboolean
is_audio(const gchar *name)
{
	return name != NULL && axis_file_kind_from_name(name, strlen(name)) == AXIS_FILE_KIND_AUDIO;
}

static gboolean
is_archive(const gchar *name)
{
	static const gchar *const endings[] = { ".zip", ".rar", ".7z", ".tar", ".tgz", ".gz", ".bz2", ".xz", ".zst",
		".tbz2", ".txz", ".cab", ".iso", NULL };
	guint i;

	for (i = 0; name != NULL && endings[i] != NULL; i++) {
		if (g_str_has_suffix(name, endings[i]))
			return TRUE;
		{
			g_autofree gchar *lower = g_ascii_strdown(name, -1);

			if (g_str_has_suffix(lower, endings[i]))
				return TRUE;
		}
	}
	return FALSE;
}

/* The first part of a stored path (the drop's name). */
static gchar *
first_part(const gchar *path)
{
	const gchar *slash = strchr(path, '/');

	return slash != NULL ? g_strndup(path, (gsize)(slash - path)) : g_strdup(path);
}

static gchar *
dir_part(const gchar *path)
{
	const gchar *slash = strrchr(path, '/');

	return slash != NULL ? g_strndup(path, (gsize)(slash - path)) : g_strdup("");
}

static const gchar *
last_part(const gchar *path)
{
	const gchar *slash = strrchr(path, '/');

	return slash != NULL ? slash + 1 : path;
}

/* The signature of what was seen of a drop, and its newest change. */
static void
seen_sum(
	Seen        *seen,
	gint         top
){
	GChecksum *sum = g_checksum_new(G_CHECKSUM_SHA256);
	g_autofree gchar *bytes = decoded(seen->name);
	struct stat st;
	guint i;

	/* (What a cut look saw is never the signature of the whole.) */
	if (seen->cut)
		g_checksum_update(sum, (const guchar *)"cut\n", -1);
	if (bytes != NULL && fstatat(top, bytes, &st, AT_SYMLINK_NOFOLLOW) == 0) {
		AxisImportWatchValues values;
		g_autofree gchar *line = NULL;

		axis_import_watch_values_of(&st, &values);
		seen->top_ino = values.ino;
		seen->newest_ns = values.ctime_ns;
		line = g_strdup_printf("top:%" G_GUINT64_FORMAT ":%" G_GINT64_FORMAT "\n", values.ino, values.ctime_ns);
		g_checksum_update(sum, (const guchar *)line, -1);
	}
	for (i = 0; i < seen->entries->len; i++) {
		const AxisImportWatchEntry *e = g_ptr_array_index(seen->entries, i);
		g_autofree gchar *line = g_strdup_printf("%d:%s:%" G_GUINT64_FORMAT ":%" G_GUINT64_FORMAT ":%"
			G_GINT64_FORMAT ":%" G_GINT64_FORMAT "\n", (gint)e->kind, e->path, e->values.ino, e->values.size,
			e->values.mtime_ns, e->values.ctime_ns);

		g_checksum_update(sum, (const guchar *)line, -1);
		if (e->values.ctime_ns > seen->newest_ns)
			seen->newest_ns = e->values.ctime_ns;
		if (e->kind == AXIS_IMPORT_WATCH_FILE) {
			seen->files++;
			seen->size += e->values.size;
			if (is_audio(e->name))
				seen->songs++;
		}
	}
	seen->signature = g_strdup(g_checksum_get_string(sum));
	g_checksum_free(sum);
}

/* The drops of one look, in its order, and *@cursor: where the next look
 * goes on (the stored name of this look's last whole drop; "" when it
 * reached the end). */
static GPtrArray *
seen_of(
	const AxisImportWatchResult *result,
	gint                         top,
	gchar                      **cursor
){
	GPtrArray *seen = g_ptr_array_new_with_free_func((GDestroyNotify)seen_free);
	Seen *last = NULL;
	guint i;

	for (i = 0; i < result->entries->len; i++) {
		AxisImportWatchEntry *e = g_ptr_array_index(result->entries, i);
		g_autofree gchar *name = first_part(e->path);

		if (last == NULL || strcmp(last->name, name) != 0) {
			last = g_new0(Seen, 1);
			last->name = g_steal_pointer(&name);
			last->entries = g_ptr_array_new();
			g_ptr_array_add(seen, last);
		}
		if (strchr(e->path, '/') != NULL || e->kind == AXIS_IMPORT_WATCH_EMPTY)
			last->is_folder = TRUE;
		g_ptr_array_add(last->entries, e);
	}
	/* (A drop the look's bound cut is looked at whole by the next look,
	 * which goes on after the one before it; one that alone filled the
	 * bound is too big to be looked at whole, and the next look goes on
	 * after it.  The bound filled by names the look lists no entry for, a
	 * folder's folders or the partial names of a copy: a folder that alone
	 * filled it is too big as well, and after a top-level name the next look
	 * goes on after that name, so that every look gets further.) */
	if (result->reached_end) {
		*cursor = g_strdup("");
	} else {
		g_autofree gchar *at = first_part(result->cursor != NULL ? result->cursor : "");
		Seen *tail = seen->len > 0 ? g_ptr_array_index(seen, seen->len - 1) : NULL;
		gboolean inside = result->cursor != NULL && strchr(result->cursor, '/') != NULL;
		gboolean tail_cut = tail != NULL && strcmp(tail->name, at) == 0;

		if (tail_cut && seen->len > 1) {
			g_ptr_array_remove_index(seen, seen->len - 1);
			*cursor = g_strdup(((Seen *)g_ptr_array_index(seen, seen->len - 1))->name);
		} else if (tail_cut) {
			tail->cut = TRUE;
			*cursor = g_strdup(at);
		} else if (tail != NULL && inside) {
			/* (A folder begun after the whole drops: read from its start.) */
			*cursor = g_strdup(tail->name);
		} else {
			if (inside) {
				Seen *big = g_new0(Seen, 1);

				big->name = g_strdup(at);
				big->entries = g_ptr_array_new();
				big->is_folder = TRUE;
				big->cut = TRUE;
				g_ptr_array_add(seen, big);
			}
			*cursor = g_strdup(at);
		}
	}
	for (i = 0; i < seen->len; i++)
		seen_sum(g_ptr_array_index(seen, i), top);
	return seen;
}

/* ── The drops' rows ────────────────────────────────────────────── */

typedef struct
{
	gint64    id;
	gchar    *name;
	gchar    *state;
	gchar    *code;
	gchar    *signature;
	gint64    still_since_us;
	gint      looks_still;
	gint64    title_id;
	gint64    answer;
	gchar    *answered_by;
	gint64    import_id;
	gint64    album_id;
	gint      attempts;
	gint      busy_attempts;
	gboolean  due;		/* retry_after passed, or none */
	gboolean  cleaned;
	gboolean  import_open;
	gboolean  is_folder;
	gint64    seen_pass;
	gboolean  seen;
	gboolean  gone;		/* not in the folder now, and still followed */
} Drop;

static void
drop_free(Drop *drop)
{
	g_free(drop->name);
	g_free(drop->state);
	g_free(drop->code);
	g_free(drop->signature);
	g_free(drop->answered_by);
	g_free(drop);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC(Drop, drop_free)

#define DROP_COLUMNS "d.id, d.name, d.state, d.code, d.signature, (extract(epoch FROM d.still_since) * 1000000)::bigint," \
	" d.looks_still, coalesce(d.title_id, 0), coalesce(d.answer_title_id, 0), d.answered_by, coalesce(d.import_id, 0)," \
	" coalesce(d.album_id, 0), d.attempts, d.retry_after IS NULL OR d.retry_after <= now(), d.cleaned_at IS NOT NULL," \
	" EXISTS (SELECT 1 FROM import i WHERE i.id = d.import_id AND i.state IN ('waiting', 'running', 'blocked'))," \
	" d.is_folder, d.seen_pass, d.busy_attempts"
#define DROP_N_COLUMNS 19

static Drop *
drop_of(
	AxisDbResult *rows,
	guint         i
){
	Drop *drop = g_new0(Drop, 1);

	drop->id = row_int(rows, i, 0);
	drop->name = row_text(rows, i, 1);
	drop->state = row_text(rows, i, 2);
	drop->code = row_text(rows, i, 3);
	drop->signature = row_text(rows, i, 4);
	drop->still_since_us = row_int(rows, i, 5);
	drop->looks_still = (gint)row_int(rows, i, 6);
	drop->title_id = row_int(rows, i, 7);
	drop->answer = row_int(rows, i, 8);
	drop->answered_by = row_text(rows, i, 9);
	drop->import_id = row_int(rows, i, 10);
	drop->album_id = row_int(rows, i, 11);
	drop->attempts = (gint)row_int(rows, i, 12);
	drop->due = row_bool(rows, i, 13);
	drop->cleaned = row_bool(rows, i, 14);
	drop->import_open = row_bool(rows, i, 15);
	drop->is_folder = row_bool(rows, i, 16);
	drop->seen_pass = row_int(rows, i, 17);
	drop->busy_attempts = (gint)row_int(rows, i, 18);
	return drop;
}

/* What the drop's row forgets when what is in it changed: it is new, and
 * so are a person's answers (which album it is, and yes to a question). */
#define DROP_FORGETS "state = 'settling', code = NULL, still_since = now(), looks_still = 1, candidates = '{}'," \
	" import_id = NULL, title_id = NULL, album_id = NULL, answer_title_id = NULL, answered_by = NULL," \
	" agreed_how = NULL, agreed_question = NULL, agreed_by = NULL, near_question = NULL, attempts = 0," \
	" busy_attempts = 0, retry_after = NULL, waiting_since = NULL, filed_at = NULL, cleaned_at = NULL, updated_at = now()"

/* "10,000". */
static gchar *
thousands(guint n)
{
	g_autofree gchar *plain = g_strdup_printf("%u", n);
	GString *out = g_string_new(NULL);
	gsize len = strlen(plain);
	gsize i;

	for (i = 0; i < len; i++) {
		if (i > 0 && (len - i) % 3 == 0)
			g_string_append_c(out, ',');
		g_string_append_c(out, plain[i]);
	}
	return g_string_free(out, FALSE);
}

/* The drop waits for a person: @code and @reason, and the album it is when
 * known (and the candidates, for one asked about). */
static gboolean
set_waiting(
	AxisMusic    *self,
	gint64        drop_id,
	const gchar  *code,
	const gchar  *reason,
	gint64        title_id,
	GArray       *candidates,
	GError      **error
){
	g_autofree gchar *id = int_text(drop_id);
	g_autofree gchar *title = title_id > 0 ? int_text(title_id) : NULL;
	g_autoptr(GString) list = g_string_new("{");
	g_autofree gchar *cut = reason != NULL ? g_utf8_make_valid(reason, -1) : NULL;
	const gchar *params[5];
	guint i;

	for (i = 0; candidates != NULL && i < candidates->len && i < 5; i++)
		g_string_append_printf(list, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "", g_array_index(candidates, gint64, i));
	g_string_append_c(list, '}');
	if (cut != NULL && g_utf8_strlen(cut, -1) > 4000)
		*g_utf8_offset_to_pointer(cut, 4000) = '\0';
	params[0] = id;
	params[1] = code;
	params[2] = cut != NULL && cut[0] != '\0' ? cut : NULL;
	params[3] = title;
	params[4] = list->str;
	return axis_db_pool_exec(self->pool, "UPDATE music_drop SET state = 'waiting', code = $2, reason = $3,"
		" title_id = coalesce($4::bigint, title_id), candidates = $5::bigint[], retry_after = NULL, busy_attempts = 0,"
		" waiting_since = coalesce(waiting_since, now()), updated_at = now() WHERE id = $1::bigint", 5, params, NULL,
		error);
}

/* Which tries a settling counts. */
typedef enum
{
	COUNT_NONE,
	COUNT_LOOKUP,	/* MusicBrainz could not be asked (and the drop got past being busy) */
	COUNT_BUSY	/* a file still being written, or another import of its album open */
} Count;

/* The drop settles again (still being written, or another import of its
 * album open): @reason shown, tried again after @after_s. */
static gboolean
set_settling(
	AxisMusic    *self,
	gint64        drop_id,
	const gchar  *reason,
	gint          after_s,
	Count         count,
	GError      **error
){
	g_autofree gchar *id = int_text(drop_id);
	g_autofree gchar *after = g_strdup_printf("%d", after_s);
	const gchar *params[4];

	params[0] = id;
	params[1] = reason;
	params[2] = after;
	params[3] = count == COUNT_LOOKUP ? "lookup" : count == COUNT_BUSY ? "busy" : "none";
	return axis_db_pool_exec(self->pool, "UPDATE music_drop SET state = 'settling', code = NULL, reason = left($2,"
		" 4000), retry_after = CASE WHEN $3::integer > 0 THEN now() + $3::integer * interval '1 second' END,"
		" attempts = attempts + CASE WHEN $4 = 'lookup' THEN 1 ELSE 0 END, busy_attempts = CASE $4 WHEN 'busy'"
		" THEN busy_attempts + 1 WHEN 'lookup' THEN 0 ELSE busy_attempts END, waiting_since = NULL, updated_at = now()"
		" WHERE id = $1::bigint", 4, params, NULL, error);
}

/* The wait of the next busy try after @tries, and "within 2 minutes". */
static gint
busy_wait(
	gint     tries,
	gchar  **words
){
	gint wait = MIN(BUSY_MAX_S, BUSY_S << MIN(MAX(tries, 0), 4));

	*words = g_strdup_printf("%d minute%s", wait / 60, wait / 60 == 1 ? "" : "s");
	return wait;
}

/* "a, b and 2 more". */
static gchar *
names_said(GPtrArray *names)
{
	g_autoptr(GString) out = g_string_new(NULL);
	guint i;

	for (i = 0; i < names->len && i < NAMES_SAID; i++) {
		if (i > 0)
			g_string_append(out, i + 1 == names->len ? " and " : ", ");
		g_string_append(out, g_ptr_array_index(names, i));
	}
	if (names->len > NAMES_SAID)
		g_string_append_printf(out, " and %u more", names->len - NAMES_SAID);
	return g_string_free(g_steal_pointer(&out), FALSE);
}

/* ── Judging one drop ───────────────────────────────────────────── */

/* Whether a stored path holds a control character (as bytes). */
static gboolean
has_control(const gchar *stored)
{
	g_autofree gchar *bytes = decoded(stored);
	const guchar *p;

	if (bytes == NULL)
		return FALSE;
	for (p = (const guchar *)bytes; *p != '\0'; p++) {
		if (*p < 0x20 || *p == 0x7f)
			return TRUE;
	}
	return FALSE;
}

/* The first name in the folder @stored (below the import folder) that a
 * program writes to first ("a.flac.part"), as shown, or %NULL. */
static gchar *
partial_in(
	gint         top,
	const gchar *root_path,
	const gchar *stored
){
	AxisStorageOpenStatus status;
	gint fd = -1;
	gint saved = 0;
	DIR *dir;
	struct dirent *d;
	gchar *found = NULL;
	guint read = 0;

	(void)root_path;
	status = axis_storage_open_dir_beneath(top, "", stored, &fd, &saved);
	if (status != AXIS_STORAGE_OPEN_OK)
		return NULL;
	dir = fdopendir(fd);
	if (dir == NULL) {
		close(fd);
		return NULL;
	}
	while (found == NULL && read++ < AXIS_IMPORT_WATCH_MAX_NAMES && (d = readdir(dir)) != NULL) {
		if (d->d_name[0] == '.')
			continue;
		if (axis_import_watch_name_passed_by(d->d_name)) {
			g_autoptr(GString) name = g_string_new(NULL);

			axis_library_name_encode(name, d->d_name, strlen(d->d_name));
			found = shown(name->str);
		}
	}
	closedir(dir);
	return found;
}

/* The folder of the album a file at @path is of: its disc folder's
 * parent, when it is in a disc's or bonus tracks' folder. */
static gchar *
album_dir_of(const gchar *path)
{
	g_autofree gchar *dir = dir_part(path);
	g_autofree gchar *last = NULL;

	if (dir[0] == '\0' || strchr(dir, '/') == NULL)
		return g_steal_pointer(&dir);
	last = shown(last_part(dir));
	if (axis_music_part_of_album(last))
		return dir_part(dir);
	return g_steal_pointer(&dir);
}

static void
drop_file_free(AxisMusicDropFile *file)
{
	g_free(file->name);
	g_free(file->dir);
	g_clear_pointer(&file->info, axis_media_info_free);
	g_free(file);
}

typedef enum
{
	JUDGED_WAITS,		/* waits for a person (written) */
	JUDGED_SETTLES,		/* settles again (written) */
	JUDGED_READ		/* its files were read: recognition next */
} Judged;

/* The hostile cases, then its files read: *@files (AxisMusicDropFile) and
 * *@album_dir (stored) with JUDGED_READ. */
static gboolean
judge_files(
	AxisMusic     *self,
	const Folder  *folder,
	gint           top,
	const Drop    *drop,
	const Seen    *seen,
	Judged        *judged,
	GPtrArray    **files,
	gchar        **album_dir,
	GError       **error
){
	g_autoptr(GPtrArray) dirs = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GPtrArray) albums = g_ptr_array_new_with_free_func(g_free);
	g_autofree gchar *text = NULL;
	const gchar *code = NULL;
	guint unreadable = 0;
	guint i;

	*judged = JUDGED_WAITS;
	*files = NULL;
	*album_dir = NULL;
	(void)folder;
	/* 1. What is no file to take. */
	for (i = 0; code == NULL && i < seen->entries->len; i++) {
		const AxisImportWatchEntry *e = g_ptr_array_index(seen->entries, i);
		g_autofree gchar *path = shown(e->path);

		if (has_control(e->path)) {
			code = "name";
			text = g_strdup_printf("The name %s holds a control character, shown here as an escape. Axis does not "
				"file such a name from an import folder. Rename it, and Axis checks it again.", path);
		} else if (e->kind == AXIS_IMPORT_WATCH_LINK) {
			code = "link";
			text = strchr(e->path, '/') == NULL ? g_strdup("This is a symbolic link. Axis never follows a link out "
				"of the import folder, so put the album's folder itself here.") :
				g_strdup_printf("This folder holds a symbolic link, %s. Axis never follows a link out of the import "
				"folder, so it takes nothing from this folder. Put the files themselves here.", path);
		} else if (e->kind == AXIS_IMPORT_WATCH_NOT_FILE) {
			code = "not_file";
			text = strchr(e->path, '/') == NULL ? g_strdup("This is not a regular file: it is a device, a pipe, a "
				"socket, or a folder on another file system. Axis takes nothing of it. Take it out of the import "
				"folder.") : g_strdup_printf("This folder holds %s, which is not a regular file: it is a device, a "
				"pipe, a socket, or a folder on another file system. Axis takes nothing from this folder. Take that "
				"out, and Axis checks this folder again.", path);
		} else if (e->kind == AXIS_IMPORT_WATCH_TOO_DEEP) {
			code = "too_deep";
			text = g_strdup_printf("This folder has folders more than %d levels deep (%s). Axis files an album's "
				"folder with its disc folders, and takes nothing from this one. Put each album's folder at the top of "
				"the import folder.", AXIS_IMPORT_WATCH_MAX_DEPTH, path);
		} else if (e->kind == AXIS_IMPORT_WATCH_TOO_LONG) {
			code = "too_long";
			text = g_strdup_printf("A path in this folder is too long for Axis (%s). Shorten the names, and Axis "
				"checks this folder again.", path);
		}
	}
	if (code != NULL)
		return set_waiting(self, drop->id, code, text, 0, NULL, error);
	/* 2. A file still being written under a name of its own. */
	{
		g_autoptr(GHashTable) folders = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
		g_autofree gchar *partial = NULL;

		g_hash_table_add(folders, g_strdup(seen->is_folder ? seen->name : ""));
		for (i = 0; seen->is_folder && i < seen->entries->len; i++) {
			const AxisImportWatchEntry *e = g_ptr_array_index(seen->entries, i);

			g_hash_table_add(folders, dir_part(e->path));
		}
		{
			GHashTableIter iter;
			gpointer key;

			g_hash_table_iter_init(&iter, folders);
			while (partial == NULL && g_hash_table_iter_next(&iter, &key, NULL)) {
				if (((const gchar *)key)[0] != '\0')
					partial = partial_in(top, "", key);
			}
		}
		if (partial != NULL) {
			g_autofree gchar *why = g_strdup_printf("This folder holds %s, a file that is still being written. Axis "
				"waits until it is done.", partial);

			*judged = JUDGED_SETTLES;
			return set_settling(self, drop->id, why, 0, COUNT_NONE, error);
		}
	}
	/* 3. What Axis does not file. */
	for (i = 0; code == NULL && i < seen->entries->len; i++) {
		const AxisImportWatchEntry *e = g_ptr_array_index(seen->entries, i);

		if (e->kind == AXIS_IMPORT_WATCH_FILE && is_archive(e->name)) {
			g_autofree gchar *path = shown(e->path);

			code = "archive";
			text = seen->is_folder ? g_strdup_printf("This folder holds an archive, %s. Axis does not unpack "
				"archives in an import folder. Unpack it here yourself and take the archive out, and Axis then checks "
				"the album's folder.", path) : g_strdup("This is an archive. Axis does not unpack archives in an "
				"import folder. Unpack it here yourself and take the archive out, and Axis then checks the album's "
				"folder.");
		}
	}
	if (code == NULL && !seen->is_folder) {
		if (seen->songs > 0) {
			code = "loose";
			text = g_strdup("This loose song is not in an album folder. Axis files only albums from an import "
				"folder, so put the song into a folder of its album, named Artist - Album, and Axis checks that "
				"folder.");
		} else {
			code = "not_music";
			text = g_strdup("This file is not an audio file that Axis files, such as FLAC, MP3, Ogg, Opus or AAC.");
		}
	}
	if (code == NULL && seen->songs == 0) {
		code = "not_music";
		text = g_strdup("This folder holds no audio file that Axis files, such as FLAC, MP3, Ogg, Opus or AAC.");
	}
	if (code == NULL && seen->songs > AXIS_MUSIC_IMPORT_SONGS_MAX) {
		code = "too_many";
		text = g_strdup_printf("This folder holds %u audio files, which is too many for one album (at most %d). Put "
			"each album's folder at the top of the import folder on its own.", seen->songs,
			AXIS_MUSIC_IMPORT_SONGS_MAX);
	}
	/* 4. The songs of one album's folder (its disc folders joined). */
	if (code == NULL) {
		for (i = 0; i < seen->entries->len; i++) {
			const AxisImportWatchEntry *e = g_ptr_array_index(seen->entries, i);
			g_autofree gchar *dir = NULL;
			guint k;
			gboolean known = FALSE;

			if (e->kind != AXIS_IMPORT_WATCH_FILE || !is_audio(e->name))
				continue;
			dir = album_dir_of(e->path);
			for (k = 0; k < dirs->len && !known; k++)
				known = strcmp(g_ptr_array_index(dirs, k), dir) == 0;
			if (!known) {
				g_ptr_array_add(albums, shown(dir));
				g_ptr_array_add(dirs, g_steal_pointer(&dir));
			}
		}
		if (dirs->len > 1) {
			g_autofree gchar *list = names_said(albums);

			code = "several";
			text = g_strdup_printf("This folder holds the songs of more than one album folder (%s). Axis files one "
				"album from each folder at the top, so put each album's folder at the top of the import folder on its "
				"own.", list);
		}
	}
	if (code != NULL)
		return set_waiting(self, drop->id, code, text, 0, NULL, error);
	*album_dir = g_strdup(g_ptr_array_index(dirs, 0));

	/* 5. Each song open without following a link or blocking, not open for
	 * writing, and as the look found it, before any of them is read (a
	 * drop still being written is read once it is done, not each time it
	 * is tried). */
	for (i = 0; i < seen->entries->len; i++) {
		const AxisImportWatchEntry *e = g_ptr_array_index(seen->entries, i);
		g_autoptr(GError) local = NULL;
		g_autofree gchar *bytes_name = NULL;
		AxisImportWatchValues now;
		struct stat st;
		gint dir = -1;
		gint fd;

		if (e->kind != AXIS_IMPORT_WATCH_FILE || !is_audio(e->name))
			continue;
		fd = axis_import_watch_open(top, e->path, &dir, &bytes_name, &st, &local);
		if (dir >= 0)
			close(dir);
		if (fd < 0) {
			if (g_error_matches(local, G_IO_ERROR, G_IO_ERROR_NOT_FOUND)) {
				*judged = JUDGED_SETTLES;
				return set_settling(self, drop->id, NULL, 0, COUNT_NONE, error);
			}
			continue;
		}
		axis_import_watch_values_of(&st, &now);
		if (!axis_import_watch_values_equal(&now, &e->values) ||
		    axis_import_watch_lease(fd) == AXIS_IMPORT_WATCH_LEASE_WRITING) {
			g_autofree gchar *path = shown(e->path);
			g_autofree gchar *within = NULL;
			gint wait = busy_wait(drop->busy_attempts, &within);
			g_autofree gchar *why = g_strdup_printf("%s is still being written. Axis waits until it is done, and looks "
				"again within %s.", path, within);

			close(fd);
			*judged = JUDGED_SETTLES;
			return set_settling(self, drop->id, why, wait, COUNT_BUSY, error);
		}
		close(fd);
	}
	/* Then each song read. */
	*files = g_ptr_array_new_with_free_func((GDestroyNotify)drop_file_free);
	for (i = 0; i < seen->entries->len; i++) {
		const AxisImportWatchEntry *e = g_ptr_array_index(seen->entries, i);
		g_autoptr(GError) local = NULL;
		g_autofree gchar *bytes_name = NULL;
		g_autoptr(AxisMediaInfo) info = NULL;
		AxisImportWatchValues now;
		AxisMusicDropFile *file;
		struct stat st;
		gint dir = -1;
		gint fd;

		if (e->kind != AXIS_IMPORT_WATCH_FILE || !is_audio(e->name))
			continue;
		fd = axis_import_watch_open(top, e->path, &dir, &bytes_name, &st, &local);
		if (dir >= 0)
			close(dir);
		if (fd < 0) {
			if (g_error_matches(local, G_IO_ERROR, G_IO_ERROR_NOT_FOUND)) {
				*judged = JUDGED_SETTLES;
				g_clear_pointer(files, g_ptr_array_unref);
				return set_settling(self, drop->id, NULL, 0, COUNT_NONE, error);
			}
			unreadable++;
			continue;
		}
		axis_import_watch_values_of(&st, &now);
		if (!axis_import_watch_values_equal(&now, &e->values) ||
		    axis_import_watch_lease(fd) == AXIS_IMPORT_WATCH_LEASE_WRITING) {
			g_autofree gchar *path = shown(e->path);
			g_autofree gchar *why = g_strdup_printf("%s is still being written. Axis waits until it is done.", path);

			close(fd);
			*judged = JUDGED_SETTLES;
			g_clear_pointer(files, g_ptr_array_unref);
			return set_settling(self, drop->id, why, 0, COUNT_NONE, error);
		}
		if (self->probe == NULL || !axis_probe_inspect_fd(self->probe, fd, (gint64)st.st_size, &info, &local) ||
		    info == NULL || g_strcmp0(info->status, "ok") != 0 || info->audio_streams <= 0) {
			close(fd);
			unreadable++;
			continue;
		}
		close(fd);
		file = g_new0(AxisMusicDropFile, 1);
		{
			g_autofree gchar *dir_stored = dir_part(e->path);

			file->name = shown(last_part(e->path));
			file->dir = strcmp(dir_stored, *album_dir) != 0 ? shown(last_part(dir_stored)) : NULL;
		}
		file->info = g_steal_pointer(&info);
		g_ptr_array_add(*files, file);
	}
	if ((*files)->len == 0) {
		text = g_strdup_printf("Axis could not read any of the %u audio files in this folder as audio. They may be "
			"damaged, or not the kind of file their names say.", seen->songs);
		g_clear_pointer(files, g_ptr_array_unref);
		g_clear_pointer(album_dir, g_free);
		return set_waiting(self, drop->id, "unreadable", text, 0, NULL, error);
	}
	(void)unreadable;
	*judged = JUDGED_READ;
	return TRUE;
}


/* ── Filing ─────────────────────────────────────────────────────── */

/*
 * The drop @drop, recognized as @title_id, sent to its import: the album
 * added first when it is not in Axis and @add (or the folder adds albums),
 * else it waits; one whose every song Axis has is not filed.  In one
 * transaction with the drop's row locked.
 */
static gboolean
file_drop(
	AxisMusic     *self,
	const Folder  *folder,
	gint64         drop_id,
	gint64         title_id,
	gboolean       add,
	const gchar   *user,
	gboolean      *opened,
	GError       **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(AxisDbResult) album = NULL;
	g_autoptr(GError) local = NULL;
	g_autofree gchar *id = int_text(drop_id);
	g_autofree gchar *title = int_text(title_id);
	g_autofree gchar *label = NULL;
	g_autofree gchar *name = NULL;
	g_autofree gchar *album_text = NULL;
	g_autofree gchar *import_text = NULL;
	const gchar *params[4];
	AxisImportManualSpec spec;
	AxisDbConn *conn;
	gint64 album_id = 0;
	gint64 import_id = 0;
	gboolean ok = FALSE;

	*opened = FALSE;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	params[0] = id;
	if (!axis_db_conn_begin(conn, error) ||
	    !axis_db_conn_exec(conn, "SELECT name, state FROM music_drop WHERE id = $1::bigint FOR UPDATE", 1, params,
	        &row, error))
		goto out;
	if (axis_db_result_get_n_rows(row) == 0) {
		ok = TRUE;
		goto out;
	}
	name = row_text(row, 0, 0);
	label = axis_music_label_of(conn, title_id, error);
	if (label == NULL)
		goto out;
	params[0] = title;
	if (!axis_db_conn_exec(conn, "SELECT a.id, " AXIS_MUSIC_WHOLE_SQL ", a.root_id IS NULL FROM music_album a"
	        " WHERE a.title_id = $1::bigint", 1, params, &album, error))
		goto out;
	if (axis_db_result_get_n_rows(album) == 0) {
		AxisMusicAdd spec_add;

		if (!add && !folder->add_albums) {
			g_autofree gchar *text = g_strdup_printf("This is %s, which is not in Axis. Select Add the album and file "
				"it to add the album with Get this album off and file these songs, or turn on Add albums that are not "
				"in Axis yet for this import folder.", label);

			axis_db_conn_rollback(conn, NULL);
			axis_db_pool_release(self->pool, conn);
			return set_waiting(self, drop_id, "not_in_axis", text, title_id, NULL, error);
		}
		if (folder->dest_root_id <= 0) {
			axis_db_conn_rollback(conn, NULL);
			axis_db_pool_release(self->pool, conn);
			return set_waiting(self, drop_id, "no_folder", "Choose a Music folder for new albums on this page. Axis "
				"adds no album until you do.", title_id, NULL, error);
		}
		memset(&spec_add, 0, sizeof(spec_add));
		spec_add.title_id = title_id;
		spec_add.profile_id = folder->profile_id;
		spec_add.root_id = folder->dest_root_id;
		spec_add.how = "import_folder";
		if (!axis_music_add_on(self, conn, &spec_add, user, &album_id, &local)) {
			g_autofree gchar *text = g_strdup_printf("This is %s, but Axis could not add the album (%s).", label,
				local->message);

			axis_db_conn_rollback(conn, NULL);
			axis_db_pool_release(self->pool, conn);
			return set_waiting(self, drop_id, "refused", text, title_id, NULL, error);
		}
	} else {
		album_id = row_int(album, 0, 0);
		if (row_bool(album, 0, 1)) {
			g_autofree gchar *text = g_strdup_printf("Axis already has every song of %s, so it files nothing from "
				"this folder and replaces no file. Delete this folder yourself when you no longer want it, or select "
				"Leave it there.", label);

			axis_db_conn_rollback(conn, NULL);
			axis_db_pool_release(self->pool, conn);
			return set_waiting(self, drop_id, "has_album", text, title_id, NULL, error);
		}
		if (row_bool(album, 0, 2)) {
			g_autofree gchar *text = g_strdup_printf("This is %s, which has no Music folder in Axis. Choose one on "
				"the album's page, then select Look again.", label);

			axis_db_conn_rollback(conn, NULL);
			axis_db_pool_release(self->pool, conn);
			return set_waiting(self, drop_id, "no_folder", text, title_id, NULL, error);
		}
	}
	memset(&spec, 0, sizeof(spec));
	spec.module = AXIS_MUSIC_MODULE_ID;
	spec.owner_id = album_id;
	spec.root_id = folder->id;
	spec.path = name;
	spec.position = -1;
	spec.user = user != NULL ? user : "Axis";
	spec.folder = TRUE;
	/* (The person brought what they have: an album of which only some songs
	 * are here is filed as it is, with no question.) */
	spec.overrides = "{music_part}";
	if (!axis_import_manual_on(self->import, conn, &spec, &import_id, &local)) {
		axis_db_conn_rollback(conn, NULL);
		axis_db_pool_release(self->pool, conn);
		if (g_error_matches(local, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_BUSY)) {
			g_autoptr(AxisDbResult) tries = NULL;
			g_autofree gchar *within = NULL;
			g_autofree gchar *text = NULL;
			const gchar *one[1];
			gint wait;

			one[0] = id;
			if (!axis_db_pool_exec(self->pool, "SELECT busy_attempts FROM music_drop WHERE id = $1::bigint", 1, one,
			        &tries, error))
				return FALSE;
			wait = busy_wait(axis_db_result_get_n_rows(tries) > 0 ? (gint)row_int(tries, 0, 0) : 0, &within);
			text = g_strdup_printf("This is %s, and another import of the album is open, which the album's page shows. "
				"Axis looks again within %s, and files these songs once that import has ended.", label, within);
			return set_settling(self, drop_id, text, wait, COUNT_BUSY, error);
		}
		if (local->domain == AXIS_IMPORT_ERROR) {
			g_autofree gchar *text = g_strdup_printf("This is %s, but Axis could not start the import of these files "
				"(%s).", label, local->message);

			return set_waiting(self, drop_id, "refused", text, title_id, NULL, error);
		}
		g_propagate_error(error, g_steal_pointer(&local));
		return FALSE;
	}
	album_text = int_text(album_id);
	import_text = int_text(import_id);
	params[0] = id;
	params[1] = album_text;
	params[2] = import_text;
	params[3] = title;
	if (!axis_db_conn_exec(conn, "UPDATE music_drop SET state = 'importing', code = NULL, reason = NULL,"
	        " album_id = $2::bigint, import_id = $3::bigint, title_id = $4::bigint, candidates = '{}',"
	        " agreed_how = NULL, agreed_question = NULL, agreed_by = NULL, near_question = NULL, retry_after = NULL,"
	        " attempts = 0, busy_attempts = 0,"
	        " waiting_since = NULL, updated_at = now() WHERE id = $1::bigint", 4, params, NULL, error) ||
	    !axis_db_conn_commit(conn, error))
		goto out;
	*opened = TRUE;
	g_message("music: %s of the import folder %s is %s: import %" G_GINT64_FORMAT " opened", name, folder->name,
		label, import_id);
	ok = TRUE;

out:
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

/* Of the audio files of the drop as the look saw it (@seen, %NULL when it
 * is gone), how many the import @import never listed, or that changed
 * since (*@came), and how many it listed and did not file (*@stay). */
static gboolean
files_after(
	AxisMusic    *self,
	const Drop   *drop,
	const Seen   *seen,
	const gchar  *import,
	guint        *came,
	guint        *stay,
	GError      **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GHashTable) listed = g_hash_table_new(g_str_hash, g_str_equal);
	gsize skip = strlen(drop->name) + 1;
	const gchar *params[1];
	guint i;

	*came = 0;
	*stay = 0;
	if (seen == NULL || !seen->is_folder)
		return TRUE;
	params[0] = import;
	if (!axis_db_pool_exec(self->pool, "SELECT path, coalesce(inode, -1), coalesce(size, -1), step = 'published'"
	        " IS TRUE FROM import_file WHERE import_id = $1::bigint", 1, params, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++)
		g_hash_table_insert(listed, (gpointer)axis_db_result_get_text(rows, i, 0), GUINT_TO_POINTER(i + 1));
	for (i = 0; i < seen->entries->len; i++) {
		const AxisImportWatchEntry *e = g_ptr_array_index(seen->entries, i);
		guint at;

		if (e->kind != AXIS_IMPORT_WATCH_FILE || !is_audio(e->name) || strlen(e->path) <= skip)
			continue;
		at = GPOINTER_TO_UINT(g_hash_table_lookup(listed, e->path + skip));
		if (at == 0 || row_int(rows, at - 1, 1) != (gint64)e->values.ino ||
		    row_int(rows, at - 1, 2) != (gint64)e->values.size)
			(*came)++;
		else if (!row_bool(rows, at - 1, 3))
			(*stay)++;
	}
	return TRUE;
}

/* What the import of a drop came to, on the drop's row (@seen: the drop as
 * this look saw it, %NULL when it is not in the folder now). */
static gboolean
follow_import(
	AxisMusic                    *self,
	const Drop                   *drop,
	const Seen                   *seen,
	AxisMusicImportFolderReport  *report,
	GError                      **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(drop->id);
	g_autofree gchar *import = int_text(drop->import_id);
	const gchar *params[3];
	const gchar *state;

	params[0] = import;
	if (!axis_db_pool_exec(self->pool, "SELECT i.state, i.reason, i.reason_text, i.title_label,"
	        " (SELECT count(*) FROM music_file f WHERE f.import_id = i.id) FROM import i WHERE i.id = $1::bigint", 1,
	        params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0)
		return set_waiting(self, drop->id, "ended", "Axis no longer has a record of the import of these files. To "
			"file them, select Look again.", 0, NULL, error);
	state = axis_db_result_get_text(row, 0, 0);
	params[0] = id;
	if (g_strcmp0(state, "waiting") == 0 || g_strcmp0(state, "running") == 0) {
		if (g_strcmp0(drop->state, "importing") == 0)
			return TRUE;
		return axis_db_pool_exec(self->pool, "UPDATE music_drop SET state = 'importing', code = NULL, reason = NULL,"
			" waiting_since = NULL, updated_at = now() WHERE id = $1::bigint", 1, params, NULL, error);
	}
	if (g_strcmp0(state, "blocked") == 0) {
		const gchar *reason = axis_db_result_get_text(row, 0, 1);
		const gchar *code = axis_music_hold_answerable(reason) ? "held" : "refused";

		if (g_strcmp0(drop->state, "waiting") == 0 && g_strcmp0(drop->code, code) == 0)
			return TRUE;
		report->waiting++;
		return set_waiting(self, drop->id, code, axis_db_result_get_text(row, 0, 2), 0, NULL, error);
	}
	if (g_strcmp0(state, "imported") == 0 || g_strcmp0(state, "partial") == 0) {
		gint64 filed = row_int(row, 0, 4);
		g_autofree gchar *text = NULL;
		g_autofree gchar *stays = NULL;
		const gchar *one[1];
		guint came = 0;
		guint stay = 0;

		/* What is in the folder now that the import never listed came while
		 * it ran: the drop is taken again, for what is left. */
		if (!files_after(self, drop, seen, import, &came, &stay, error))
			return FALSE;
		if (stay > 0)
			stays = g_strdup_printf(" %u audio file%s of this folder %s not filed, such as songs the album already "
				"has or files that are not tracks of it, so %s in this folder.", stay, stay == 1 ? "" : "s", stay == 1 ?
				"was" : "were", stay == 1 ? "it stays" : "they stay");
		text = g_strdup_printf("Filed %" G_GINT64_FORMAT " song%s of %s.%s%s", filed, filed == 1 ? "" : "s",
			axis_db_result_get_text(row, 0, 3), g_strcmp0(state, "partial") == 0 ? " Some files could not be placed, "
			"and the import says which." : "", stays != NULL && came == 0 ? stays : "");
		one[0] = import;
		report->filed++;
		/* (The songs say they came from the import folder.) */
		if (!axis_db_pool_exec(self->pool, "UPDATE music_file SET came = 'import_folder' WHERE import_id ="
		        " $1::bigint AND came = 'import'", 1, one, NULL, error))
			return FALSE;
		if (came > 0) {
			g_autofree gchar *again = g_strdup_printf("%s %u more audio file%s came into this folder while Axis filed "
				"it, so Axis takes it again for %s once it stops changing.", text, came, came == 1 ? "" : "s",
				came == 1 ? "that file" : "those files");

			params[1] = again;
			return axis_db_pool_exec(self->pool, "UPDATE music_drop SET " DROP_FORGETS ", reason = left($2, 4000)"
				" WHERE id = $1::bigint", 2, params, NULL, error);
		}
		params[1] = text;
		return axis_db_pool_exec(self->pool, "UPDATE music_drop SET state = 'filed', code = NULL, reason = left($2,"
			" 4000), agreed_how = NULL, agreed_question = NULL, agreed_by = NULL, near_question = NULL,"
			" filed_at = now(), waiting_since = NULL, updated_at = now() WHERE id = $1::bigint", 2, params, NULL, error);
	}
	/* Files that bring none of the songs the album lacks (the import ends
	 * by itself, filing nothing): looking at them again changes nothing, so
	 * the drop waits as one whose album has every song does. */
	if (g_strcmp0(state, "dismissed") == 0 && g_strcmp0(axis_db_result_get_text(row, 0, 1), "nothing_wanted") == 0) {
		g_autofree gchar *text = g_strdup_printf("These files bring none of the songs %s lacks: the album has each "
			"song they hold already. Axis files nothing from this folder and replaces no file, and looking again would "
			"not change that. Delete this folder yourself when you no longer want it, or select Leave it there. If "
			"what is in it changes, Axis looks at it again.", axis_db_result_get_text(row, 0, 3) != NULL ?
			axis_db_result_get_text(row, 0, 3) : "the album");

		if (g_strcmp0(drop->state, "waiting") == 0 && g_strcmp0(drop->code, "nothing_new") == 0)
			return TRUE;
		report->waiting++;
		return set_waiting(self, drop->id, "nothing_new", text, 0, NULL, error);
	}
	/* Dismissed, or failed: nothing more is filed unless a person asks. */
	{
		const gchar *why = axis_db_result_get_text(row, 0, 2);
		g_autofree gchar *text = g_strdup_printf("The import ended without filing these files%s%s To try again, "
			"select Look again.", why != NULL ? ": " : ".", why != NULL ? why : "");

		if (g_strcmp0(drop->state, "waiting") == 0 && g_strcmp0(drop->code, "ended") == 0)
			return TRUE;
		report->waiting++;
		return set_waiting(self, drop->id, "ended", text, 0, NULL, error);
	}
}

/* ── Cleaning up after filing ───────────────────────────────────── */

static gint64
retention_s(AxisMusic *self)
{
	if (self->settings != NULL && axis_settings_lookup(self->settings, AXIS_IMPORT_SETTING_RETENTION, NULL) != NULL)
		return axis_settings_get_duration(self->settings, AXIS_IMPORT_SETTING_RETENTION);
	return 2 * 86400;
}

/* One file of the drop, @e, moved into the recycle folder of its disk
 * under its folder's path (a row first, which the cleanup settles after a
 * crash: axis_import_recover_duplicates()). */
static gboolean
recycle_one(
	AxisMusic                   *self,
	const Folder                *folder,
	AxisVolumeGuard             *guard,
	gint                         top,
	const AxisImportWatchEntry  *e,
	gboolean                    *moved,
	GError                     **error
){
	g_autoptr(AxisDbResult) made = NULL;
	g_autoptr(GError) local = NULL;
	g_autofree gchar *bytes_name = NULL;
	g_autofree gchar *original = g_strconcat(folder->rel_path, "/", e->path, NULL);
	g_autofree gchar *volume = int_text(folder->volume_id);
	g_autofree gchar *ino = g_strdup_printf("%" G_GUINT64_FORMAT, e->values.ino);
	g_autofree gchar *size = g_strdup_printf("%" G_GUINT64_FORMAT, e->values.size);
	g_autofree gchar *recycle_name = NULL;
	g_autofree gchar *row_id = NULL;
	g_autofree gchar *kept = NULL;
	g_auto(GStrv) parts = NULL;
	g_auto(GStrv) where = NULL;
	g_autofree gchar *dir_stored = NULL;
	AxisImportWatchValues now;
	const gchar *params[4];
	struct stat st;
	guint n;
	guint k;
	gint dir = -1;
	gint fd;

	*moved = FALSE;
	fd = axis_import_watch_open(top, e->path, &dir, &bytes_name, &st, &local);
	if (fd < 0) {
		if (dir >= 0)
			close(dir);
		return TRUE;
	}
	close(fd);
	axis_import_watch_values_of(&st, &now);
	if (!axis_import_watch_values_equal(&now, &e->values)) {
		close(dir);
		return TRUE;
	}
	/* Where in the recycle folder: the folder's path on its disk. */
	dir_stored = dir_part(original);
	parts = g_strsplit(dir_stored, "/", -1);
	n = g_strv_length(parts);
	where = g_new0(gchar *, n + 1);
	for (k = 0; k < n; k++) {
		where[k] = decoded(parts[k]);
		if (where[k] == NULL || where[k][0] == '\0') {
			close(dir);
			return TRUE;
		}
	}
	params[0] = volume;
	params[1] = original;
	params[2] = ino;
	params[3] = size;
	if (!axis_db_pool_exec(self->pool, "INSERT INTO import_recycle (volume_id, original_path, inode, size, how, state,"
	        " note) VALUES ($1::bigint, $2, $3::bigint, $4::bigint, 'moved', 'moving', 'Left in a folder of an import "
	        "folder of Music once its album was filed.') RETURNING id", 4, params, &made, error)) {
		close(dir);
		return FALSE;
	}
	row_id = int_text(row_int(made, 0, 0));
	if (!axis_volume_write_retire(guard, dir, bytes_name, e->values.ino, (const gchar *const *)where,
	        axis_import_watch_dir_mode(self->settings), AXIS_VOLUME_RETIRE_MOVE, &recycle_name, &local)) {
		close(dir);
		g_message("music: %s of the import folder %s was not moved to the recycle folder: %s", e->path, folder->name,
			local->message);
		params[0] = row_id;
		return axis_db_pool_exec(self->pool, "DELETE FROM import_recycle WHERE id = $1::bigint AND state = 'moving'",
			1, params, NULL, error);
	}
	close(dir);
	{
		g_autoptr(GString) stored = g_string_new(AXIS_VOLUME_RECYCLE_DIR "/");

		g_string_append(stored, dir_stored);
		g_string_append_c(stored, '/');
		axis_library_name_encode(stored, recycle_name, strlen(recycle_name));
		kept = int_text(retention_s(self));
		params[0] = row_id;
		params[1] = stored->str;
		params[2] = kept;
		if (!axis_db_pool_exec(self->pool, "UPDATE import_recycle SET recycle_path = $2, state = 'kept',"
		        " remove_after = now() + $3::bigint * interval '1 second' WHERE id = $1::bigint AND state = 'moving'", 3,
		        params, NULL, error))
			return FALSE;
	}
	*moved = TRUE;
	return TRUE;
}

/* The small files that go with an album (design.md section 11, "The import
 * folder", as for books): its cover and other images, a release's notes,
 * its rip log and cue sheet, its play lists, checksums and links, and the
 * files of its download, each 20 MiB at most (a text file 64 KiB); and what
 * a desktop leaves.  Anything else stays, and so does its folder. */
#define COMPANION_MAX_BYTES      (20 * 1024 * 1024)
#define COMPANION_TEXT_MAX_BYTES (64 * 1024)

static const gchar *const companion_endings[] = {
	".jpg", ".jpeg", ".png", ".gif", ".webp", ".bmp", ".nfo", ".log", ".cue", ".m3u", ".m3u8", ".sfv", ".md5", ".ffp",
	".accurip", ".url", ".nzb", ".torrent", NULL
};

/* (A Mac's .DS_Store and ._ files, which the look does not list, are seen to
 * by remove_empty_tree().) */
static const gchar *const companion_names[] = { "thumbs.db", "desktop.ini", NULL };

static gboolean
is_companion(
	const gchar *name,
	guint64      size
){
	g_autofree gchar *lower = g_ascii_strdown(name, -1);
	guint i;

	if (size > COMPANION_MAX_BYTES)
		return FALSE;
	for (i = 0; companion_names[i] != NULL; i++) {
		if (strcmp(lower, companion_names[i]) == 0)
			return TRUE;
	}
	if (g_str_has_suffix(lower, ".txt"))
		return strlen(lower) > strlen(".txt") && size <= COMPANION_TEXT_MAX_BYTES;
	for (i = 0; companion_endings[i] != NULL; i++) {
		if (strlen(lower) > strlen(companion_endings[i]) && g_str_has_suffix(lower, companion_endings[i]))
			return TRUE;
	}
	return FALSE;
}

/* The folder @stored (below the import folder), removed when it is empty. */
static void
remove_if_empty(
	AxisVolumeGuard *guard,
	gint             top,
	const gchar     *stored
){
	g_autofree gchar *parent = dir_part(stored);
	g_autofree gchar *name = decoded(last_part(stored));
	AxisVolumeFolderOutcome outcome;
	struct stat st;
	gint fd = -1;
	gint saved = 0;

	if (name == NULL || axis_storage_open_dir_beneath(top, "", parent, &fd, &saved) != AXIS_STORAGE_OPEN_OK)
		return;
	if (fstatat(fd, name, &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISDIR(st.st_mode))
		(void)axis_volume_write_remove_empty_folder(guard, fd, name, (guint64)st.st_ino, &outcome, NULL);
	close(fd);
}

/* What a Mac leaves in a folder, which the look never lists (its name
 * begins with a dot): .DS_Store, and an AppleDouble file such as
 * "._cover.jpg". */
static gboolean
is_mac_leftover(const gchar *name)
{
	return g_ascii_strcasecmp(name, ".ds_store") == 0 || (name[0] == '.' && name[1] == '_' && name[2] != '\0');
}

/* The folder @stored and each folder below it, deepest first: what a Mac
 * left in it to the recycle folder (*@moved counted), then the folder
 * removed when it is empty.  What holds anything else (a file Axis does not
 * list, such as another name that begins with a dot) stays. */
static gboolean
remove_empty_tree(
	AxisMusic        *self,
	const Folder     *folder,
	AxisVolumeGuard  *guard,
	gint              top,
	const gchar      *stored,
	guint             depth,
	guint            *moved,
	GError          **error
){
	g_autoptr(GPtrArray) below = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GPtrArray) leftovers = g_ptr_array_new_with_free_func((GDestroyNotify)axis_import_watch_entry_free);
	gint fd = -1;
	gint saved = 0;
	guint read = 0;
	guint i;

	if (depth <= AXIS_IMPORT_WATCH_MAX_DEPTH &&
	    axis_storage_open_dir_beneath(top, "", stored, &fd, &saved) == AXIS_STORAGE_OPEN_OK) {
		DIR *dir = fdopendir(fd);
		struct dirent *d;

		if (dir == NULL)
			close(fd);
		while (dir != NULL && read++ < AXIS_IMPORT_WATCH_MAX_ENTRIES && (d = readdir(dir)) != NULL) {
			struct stat st;
			GString *path;

			if (strcmp(d->d_name, ".") == 0 || strcmp(d->d_name, "..") == 0)
				continue;
			if (fstatat(dirfd(dir), d->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0)
				continue;
			if (!S_ISDIR(st.st_mode) && !(S_ISREG(st.st_mode) && is_mac_leftover(d->d_name) &&
			    (guint64)st.st_size <= COMPANION_MAX_BYTES))
				continue;
			path = g_string_new(stored);
			g_string_append_c(path, '/');
			axis_library_name_encode(path, d->d_name, strlen(d->d_name));
			if (S_ISDIR(st.st_mode)) {
				g_ptr_array_add(below, g_string_free(path, FALSE));
			} else {
				AxisImportWatchEntry *e = g_new0(AxisImportWatchEntry, 1);

				e->kind = AXIS_IMPORT_WATCH_FILE;
				e->path = g_string_free(path, FALSE);
				e->name = g_strdup(d->d_name);
				e->depth = depth + 1;
				axis_import_watch_values_of(&st, &e->values);
				g_ptr_array_add(leftovers, e);
			}
		}
		if (dir != NULL)
			closedir(dir);
	}
	for (i = 0; i < below->len; i++) {
		if (!remove_empty_tree(self, folder, guard, top, g_ptr_array_index(below, i), depth + 1, moved, error))
			return FALSE;
	}
	for (i = 0; i < leftovers->len; i++) {
		gboolean one = FALSE;

		if (!recycle_one(self, folder, guard, top, g_ptr_array_index(leftovers, i), &one, error))
			return FALSE;
		*moved += one ? 1 : 0;
	}
	remove_if_empty(guard, top, stored);
	return TRUE;
}

/* After filing: what is left of the drop to the recycle folder, when no
 * audio file is left in it and its import is done with its files. */
static gboolean
clean_up(
	AxisMusic                    *self,
	const Folder                 *folder,
	const Drop                   *drop,
	const Seen                   *seen,
	AxisMusicImportFolderReport  *report,
	GError                      **error
){
	g_autoptr(AxisDbResult) pending = NULL;
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autoptr(GError) local = NULL;
	g_autofree gchar *id = int_text(drop->id);
	g_autofree gchar *import = int_text(drop->import_id);
	g_autofree gchar *note = NULL;
	const gchar *params[2];
	guint moved = 0;
	guint kept = 0;
	guint i;
	gint top = -1;
	gint saved = 0;

	params[0] = import;
	if (!axis_db_pool_exec(self->pool, "SELECT count(*) FROM import_file WHERE import_id = $1::bigint"
	        " AND source_state = 'pending'", 1, params, &pending, error))
		return FALSE;
	if (row_int(pending, 0, 0) > 0)
		return TRUE;
	params[0] = id;
	if (seen != NULL && seen->songs > 0) {
		note = g_strdup_printf(" This folder still holds %u audio file%s, so Axis cleans up nothing in it.",
			seen->songs, seen->songs == 1 ? "" : "s");
		params[1] = note;
		return axis_db_pool_exec(self->pool, "UPDATE music_drop SET cleaned_at = now(), reason = left(coalesce(reason,"
			" '') || $2, 4000), updated_at = now() WHERE id = $1::bigint", 2, params, NULL, error);
	}
	/* (Not in the folder any more: what is left of it is empty folders, or
	 * nothing.) */
	if (seen != NULL || drop->is_folder) {
		guard = axis_volume_guard_acquire(self->storage, folder->volume_id, AXIS_VOLUME_INTENT_WRITE, &local);
		if (guard == NULL)
			return TRUE;
		if (axis_storage_open_dir_beneath(axis_volume_guard_get_fd(guard), folder->rel_path, "", &top, &saved) !=
		    AXIS_STORAGE_OPEN_OK)
			return TRUE;
		for (i = 0; seen != NULL && i < seen->entries->len; i++) {
			const AxisImportWatchEntry *e = g_ptr_array_index(seen->entries, i);
			gboolean one = FALSE;

			if (e->kind != AXIS_IMPORT_WATCH_FILE || !is_companion(e->name, e->values.size)) {
				kept++;
				continue;
			}
			if (!recycle_one(self, folder, guard, top, e, &one, error)) {
				close(top);
				return FALSE;
			}
			moved += one ? 1 : 0;
		}
		if (drop->is_folder && !remove_empty_tree(self, folder, guard, top, drop->name, 1, &moved, error)) {
			close(top);
			return FALSE;
		}
		close(top);
	}
	report->cleaned += moved;
	note = moved > 0 ? g_strdup_printf(" Axis cleaned up afterwards: %u file%s from this folder went to the recycle "
		"folder of the disk, and the folders left empty were removed.%s", moved, moved == 1 ? "" : "s", kept > 0 ?
		" Files that do not go with an album stay, and so do their folders." : "") : kept > 0 ?
		g_strdup(" This folder holds files that do not go with an album, so they stay, and so does the folder.") :
		g_strdup("");
	params[1] = note;
	return axis_db_pool_exec(self->pool, "UPDATE music_drop SET cleaned_at = now(), reason = left(coalesce(reason, '')"
		" || $2, 4000), updated_at = now() WHERE id = $1::bigint", 2, params, NULL, error);
}

/* ── One import folder ──────────────────────────────────────────── */

/* The drop @drop, settled: judged, read, recognized, and sent to its
 * import. */
static gboolean
take_drop(
	AxisMusic                    *self,
	const Folder                 *folder,
	gint                          top,
	const Drop                   *drop,
	const Seen                   *seen,
	GCancellable                 *cancellable,
	AxisMusicImportFolderReport  *report,
	gboolean                     *stop,
	GError                      **error
){
	g_autoptr(GPtrArray) files = NULL;
	g_autofree gchar *album_dir = NULL;
	AxisMusicDropVerdict verdict;
	Judged judged = JUDGED_WAITS;
	gboolean opened = FALSE;
	gboolean ok;

	*stop = FALSE;
	/* (An empty folder, which a copy into it may be about to fill: nothing
	 * to judge, and nothing to ask.) */
	if (seen->is_folder && seen->files == 0) {
		gboolean only_empty = TRUE;
		guint i;

		for (i = 0; i < seen->entries->len && only_empty; i++)
			only_empty = ((const AxisImportWatchEntry *)g_ptr_array_index(seen->entries, i))->kind ==
				AXIS_IMPORT_WATCH_EMPTY;
		if (only_empty)
			return TRUE;
	}
	if (!judge_files(self, folder, top, drop, seen, &judged, &files, &album_dir, error))
		return FALSE;
	if (judged == JUDGED_WAITS)
		report->waiting++;
	if (judged != JUDGED_READ)
		return TRUE;
	memset(&verdict, 0, sizeof(verdict));
	if (!axis_music_identify_drop(self, album_dir, files, drop->answer, cancellable, &verdict, error))
		return FALSE;
	if (g_strcmp0(verdict.state, "later") == 0) {
		gint wait = MIN(RETRY_MAX_S, RETRY_S << MIN(drop->attempts, 8));

		ok = set_settling(self, drop->id, verdict.reason, wait, COUNT_LOOKUP, error);
		/* (MusicBrainz is away: the other drops wait for the next run.) */
		*stop = TRUE;
	} else if (g_strcmp0(verdict.state, "sure") == 0) {
		ok = file_drop(self, folder, drop->id, verdict.title_id, FALSE, drop->answered_by, &opened, error);
		if (ok && opened)
			report->opened++;
	} else if (g_strcmp0(verdict.state, "asked") == 0) {
		g_autofree gchar *text = g_strdup_printf("Axis is not sure which album this is. %s",
			verdict.reason != NULL ? verdict.reason : "Choose the album it is.");

		report->waiting++;
		ok = set_waiting(self, drop->id, "asked", text, verdict.title_id, verdict.candidates, error);
	} else {
		g_autofree gchar *text = g_strdup_printf("Axis does not recognize this folder. %s To have it filed, tag the "
			"files with MusicBrainz Picard, or name this folder Artist - Album (Year), then select Look again.",
			verdict.reason != NULL ? verdict.reason : "Nothing says which album this is.");

		report->waiting++;
		ok = set_waiting(self, drop->id, "not_recognized", text, 0, NULL, error);
	}
	axis_music_drop_verdict_clear(&verdict);
	return ok;
}

/* The drop @drop changed while its import holds a question: that import
 * ends (its question was about other files), and the drop is new. */
static void
changed_while_held(
	AxisMusic  *self,
	Drop       *drop,
	gboolean   *reset
){
	g_autoptr(GError) local = NULL;

	*reset = FALSE;
	if (!axis_import_act(self->import, drop->import_id, AXIS_IMPORT_ACT_DISMISS, -1, 0, "Axis", NULL, &local)) {
		g_debug("music: the import %" G_GINT64_FORMAT " of %s is not dismissed: %s", drop->import_id, drop->name,
			local->message);
		return;
	}
	drop->import_open = FALSE;
	*reset = TRUE;
}

static gboolean
look_folder(
	AxisMusic                    *self,
	Folder                       *folder,
	GCancellable                 *cancellable,
	AxisMusicImportFolderReport  *report,
	gint64                        until,
	GError                      **error
){
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autoptr(GError) local = NULL;
	g_autoptr(GPtrArray) seen = NULL;
	g_autoptr(GHashTable) by_name = g_hash_table_new(g_str_hash, g_str_equal);
	g_autoptr(GPtrArray) drops = g_ptr_array_new_with_free_func((GDestroyNotify)drop_free);
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *root = int_text(folder->id);
	g_autofree gchar *cursor = NULL;
	g_autofree gchar *pass_text = NULL;
	AxisImportWatchResult result;
	AxisImportWatchLook look;
	const gchar *params[4];
	gboolean starts = folder->cursor[0] == '\0';
	gint64 pass = starts ? folder->pass + 1 : folder->pass;
	gboolean clean;
	gboolean pass_end;
	gboolean stop = FALSE;
	gint64 now = g_get_real_time();
	gint top = -1;
	gint saved = 0;
	guint i;
	gboolean ok = TRUE;

	report->folders++;
	guard = axis_volume_guard_acquire(self->storage, folder->volume_id, AXIS_VOLUME_INTENT_READ, &local);
	if (guard == NULL) {
		g_debug("music: the import folder %s is not looked at now: %s", folder->name, local->message);
		return TRUE;
	}
	if (axis_storage_open_dir_beneath(axis_volume_guard_get_fd(guard), folder->rel_path, "", &top, &saved) !=
	    AXIS_STORAGE_OPEN_OK) {
		g_debug("music: the import folder %s cannot be opened now", folder->name);
		return TRUE;
	}
	/* The look goes on after the last whole drop of the one before (a pass
	 * of the folder is the looks from its top to its end). */
	memset(&look, 0, sizeof(look));
	memset(&result, 0, sizeof(result));
	look.cursor = folder->cursor;
	look.max_entries = look_max(self);
	look.wanted = take_all;
	if (!axis_import_watch_look(top, &look, &result, &local)) {
		g_message("music: the import folder %s cannot be read: %s", folder->name, local->message);
		close(top);
		return TRUE;
	}
	seen = seen_of(&result, top, &cursor);
	clean = (starts || folder->pass_clean) && result.clean;
	pass_end = result.reached_end && clean;
	pass_text = int_text(pass);
	for (i = 0; i < seen->len; i++) {
		Seen *s = g_ptr_array_index(seen, i);

		g_hash_table_insert(by_name, s->name, s);
	}
	/* What the rows say, and what changed. */
	params[0] = root;
	if (!axis_db_pool_exec(self->pool, "SELECT " DROP_COLUMNS " FROM music_drop d WHERE d.root_id = $1::bigint"
	        " ORDER BY d.id", 1, params, &rows, error)) {
		ok = FALSE;
		goto out;
	}
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++)
		g_ptr_array_add(drops, drop_of(rows, i));
	for (i = 0; ok && i < drops->len; i++) {
		Drop *d = g_ptr_array_index(drops, i);
		Seen *s = g_hash_table_lookup(by_name, d->name);
		g_autofree gchar *id = int_text(d->id);
		gboolean reset = FALSE;
		gboolean same_filed = FALSE;

		params[0] = id;
		if (s == NULL) {
			/* Not in this look: followed while its import is (it moved every
			 * file of it out, or a person took it).  At the end of a pass that
			 * read every folder, one no look of the pass saw is gone: cleaned
			 * up after (its empty folders), else its row goes, a filed one a
			 * day after. */
			if (d->import_id > 0 && (d->import_open || g_strcmp0(d->state, "importing") == 0)) {
				d->gone = TRUE;
				continue;
			}
			if (!pass_end || d->seen_pass >= pass)
				continue;
			if (g_strcmp0(d->state, "filed") == 0 && folder->cleanup && !d->cleaned && d->is_folder) {
				d->gone = TRUE;
				continue;
			}
			ok = axis_db_pool_exec(self->pool, "DELETE FROM music_drop WHERE id = $1::bigint AND (state <> 'filed'"
				" OR filed_at IS NULL OR filed_at < now() - interval '1 day')", 1, params, NULL, error);
			continue;
		}
		d->seen = TRUE;
		d->seen_pass = pass;
		g_hash_table_remove(by_name, d->name);
		params[1] = s->signature;
		params[2] = pass_text;
		/* (Changed while its import holds a question for a person: that
		 * question was about what was there before.) */
		if (g_strcmp0(d->signature, s->signature) != 0 && d->import_open && g_strcmp0(d->state, "waiting") == 0) {
			changed_while_held(self, d, &reset);
			/* (Its import moved on meanwhile: the change is seen to by the
			 * next look.) */
			if (!reset) {
				ok = axis_db_pool_exec(self->pool, "UPDATE music_drop SET seen_at = now(), seen_pass = $2::bigint"
					" WHERE id = $1::bigint", 2, (const gchar *[]){ id, pass_text }, NULL, error);
				continue;
			}
		}
		/* (A filed one is the same drop while each audio file in it is one
		 * its import listed: its import deletes the copies it moved to
		 * another disk, or a song it did not file is taken out.) */
		if (g_strcmp0(d->signature, s->signature) != 0 && !reset && g_strcmp0(d->state, "filed") == 0 &&
		    d->import_id > 0) {
			g_autofree gchar *import = int_text(d->import_id);
			guint came = 0;
			guint stay = 0;

			if (!files_after(self, d, s, import, &came, &stay, error)) {
				ok = FALSE;
				continue;
			}
			same_filed = came == 0;
		}
		if (g_strcmp0(d->signature, s->signature) == 0) {
			d->looks_still++;
			ok = axis_db_pool_exec(self->pool, "UPDATE music_drop SET looks_still = looks_still + 1, seen_at = now(),"
				" seen_pass = $2::bigint WHERE id = $1::bigint", 2, (const gchar *[]){ id, pass_text }, NULL, error);
		} else if (!reset && (d->import_open || g_strcmp0(d->state, "importing") == 0 || same_filed)) {
			/* (Its import moves its files out, or what is left after it is
			 * filed changes: it is the same drop.  What came while it was
			 * filed is seen to once its import ends, follow_import().) */
			ok = axis_db_pool_exec(self->pool, "UPDATE music_drop SET signature = $2, seen_at = now(),"
				" seen_pass = $3::bigint WHERE id = $1::bigint", 3, params, NULL, error);
		} else {
			/* Changed: settles again, as new. */
			g_free(d->state);
			d->state = g_strdup("settling");
			d->looks_still = 1;
			d->still_since_us = now;
			d->due = TRUE;
			d->cleaned = FALSE;
			d->import_id = 0;
			d->answer = 0;
			d->title_id = 0;
			d->album_id = 0;
			d->attempts = 0;
			d->busy_attempts = 0;
			g_clear_pointer(&d->answered_by, g_free);
			ok = axis_db_pool_exec(self->pool, "UPDATE music_drop SET signature = $2, " DROP_FORGETS ", reason = NULL,"
				" seen_at = now(), seen_pass = $3::bigint WHERE id = $1::bigint", 3, params, NULL, error);
		}
		if (ok) {
			g_autofree gchar *files = g_strdup_printf("%u", s->files);
			g_autofree gchar *songs = g_strdup_printf("%u", s->songs);
			g_autofree gchar *size = g_strdup_printf("%" G_GUINT64_FORMAT, s->size);
			const gchar *counts[4];

			counts[0] = id;
			counts[1] = files;
			counts[2] = songs;
			counts[3] = size;
			ok = axis_db_pool_exec(self->pool, "UPDATE music_drop SET files = $2::integer, songs = $3::integer,"
				" size = $4::bigint WHERE id = $1::bigint AND state <> 'filed'", 4, counts, NULL, error);
		}
	}
	/* New names. */
	for (i = 0; ok && i < seen->len; i++) {
		Seen *s = g_ptr_array_index(seen, i);
		g_autoptr(AxisDbResult) made = NULL;
		g_autofree gchar *files = g_strdup_printf("%u", s->files);
		g_autofree gchar *songs = g_strdup_printf("%u", s->songs);
		g_autofree gchar *size = g_strdup_printf("%" G_GUINT64_FORMAT, s->size);
		const gchar *p[8];

		if (!g_hash_table_contains(by_name, s->name))
			continue;
		p[0] = root;
		p[1] = s->name;
		p[2] = s->is_folder ? "true" : "false";
		p[3] = s->signature;
		p[4] = files;
		p[5] = songs;
		p[6] = size;
		p[7] = pass_text;
		if (strlen(s->name) > 1024)
			continue;
		ok = axis_db_pool_exec(self->pool, "INSERT INTO music_drop (root_id, name, is_folder, signature, files, songs,"
			" size, seen_pass) VALUES ($1::bigint, $2, $3::boolean, $4, $5::integer, LEAST($6::integer, $5::integer),"
			" $7::bigint, $8::bigint) ON CONFLICT (root_id, name) DO NOTHING RETURNING id", 8, p, &made, error);
		/* (One that alone fills the look's bound is said at once.) */
		if (ok && s->cut && axis_db_result_get_n_rows(made) > 0) {
			Drop *d = g_new0(Drop, 1);

			d->id = row_int(made, 0, 0);
			d->name = g_strdup(s->name);
			d->state = g_strdup("settling");
			d->seen = TRUE;
			d->seen_pass = pass;
			g_ptr_array_add(drops, d);
		}
	}
	/* Where the next look goes on. */
	if (ok) {
		params[0] = root;
		params[1] = cursor;
		params[2] = pass_text;
		params[3] = clean ? "true" : "false";
		ok = axis_db_pool_exec(self->pool, "INSERT INTO music_import_folder (root_id, look_cursor, look_pass,"
			" pass_clean) VALUES ($1::bigint, $2, $3::bigint, $4::boolean) ON CONFLICT (root_id) DO UPDATE SET"
			" look_cursor = EXCLUDED.look_cursor, look_pass = EXCLUDED.look_pass, pass_clean = EXCLUDED.pass_clean", 4,
			params, NULL, error);
		if (ok) {
			g_free(folder->cursor);
			folder->cursor = g_strdup(cursor);
			folder->pass = pass;
			folder->pass_clean = clean;
		}
	}
	if (!ok)
		goto out;
	/* Each drop that is due. */
	for (i = 0; ok && !stop && i < drops->len; i++) {
		Drop *d = g_ptr_array_index(drops, i);
		Seen *s = NULL;
		guint k;

		if (!d->seen && !d->gone)
			continue;
		for (k = 0; d->seen && k < seen->len && s == NULL; k++) {
			Seen *c = g_ptr_array_index(seen, k);

			if (strcmp(c->name, d->name) == 0)
				s = c;
		}
		/* Followed: while its import is open, and once it was closed
		 * elsewhere (dismissed on the Imports page, say) while its question
		 * or refusal waited here. */
		if (d->import_id > 0 && (d->import_open || g_strcmp0(d->state, "importing") == 0 ||
		    (g_strcmp0(d->state, "waiting") == 0 && (g_strcmp0(d->code, "held") == 0 ||
		    g_strcmp0(d->code, "refused") == 0)))) {
			ok = follow_import(self, d, s, report, error);
			continue;
		}
		if (g_strcmp0(d->state, "filed") == 0) {
			if (folder->cleanup && !d->cleaned)
				ok = clean_up(self, folder, d, s, report, error);
			continue;
		}
		/* Too big to be looked at whole: it waits, and says why. */
		if (s != NULL && s->cut) {
			g_autofree gchar *bound = thousands(look_max(self));
			g_autofree gchar *text = NULL;

			if (g_strcmp0(d->state, "waiting") == 0 && g_strcmp0(d->code, "too_big") == 0)
				continue;
			if (g_strcmp0(d->state, "left") == 0)
				continue;
			text = g_strdup_printf("This folder holds more than %s files and folders, more than Axis reads of one "
				"folder of an import folder, so Axis takes nothing from it. Put each album's folder at the top of the "
				"import folder on its own, or copy the albums in a few at a time.", bound);
			report->waiting++;
			ok = set_waiting(self, d->id, "too_big", text, 0, NULL, error);
			continue;
		}
		if (g_strcmp0(d->state, "settling") != 0 || !d->due || s == NULL)
			continue;
		if (!axis_import_watch_settled(d->still_since_us, (guint)d->looks_still, s->newest_ns, now,
		        settle_us(self)))
			continue;
		if (g_cancellable_is_cancelled(cancellable) || (until > 0 && g_get_monotonic_time() >= until))
			break;
		ok = take_drop(self, folder, top, d, s, cancellable, report, &stop, error);
	}

out:
	if (top >= 0)
		close(top);
	axis_import_watch_result_clear(&result);
	return ok;
}

gboolean
axis_music_import_folder_run(
	AxisMusic                    *self,
	GCancellable                 *cancellable,
	AxisMusicImportFolderReport  *report,
	GError                      **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GPtrArray) folders = g_ptr_array_new_with_free_func((GDestroyNotify)folder_free);
	gint64 until = g_get_monotonic_time() + (gint64)(self->identify_run_ms > 0 ? self->identify_run_ms :
		AXIS_MUSIC_IDENTIFY_RUN_S * 1000) * 1000;
	guint i;

	g_return_val_if_fail(self != NULL && report != NULL, FALSE);

	memset(report, 0, sizeof(*report));
	if (self->import == NULL)
		return TRUE;
	if (!axis_db_pool_exec(self->pool, "SELECT " FOLDER_COLUMNS " FROM library_root r"
	        " LEFT JOIN music_import_folder f ON f.root_id = r.id WHERE r.media_type = 'music' AND r.mode = 'import'"
	        " ORDER BY r.id", 0, NULL, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++)
		g_ptr_array_add(folders, folder_from(rows, i));
	for (i = 0; i < folders->len; i++) {
		if (g_cancellable_is_cancelled(cancellable))
			break;
		if (!look_folder(self, g_ptr_array_index(folders, i), cancellable, report, until, error))
			return FALSE;
	}
	return TRUE;
}

/* ── The choices of an import folder ────────────────────────────── */

gboolean
axis_music_import_folder_save(
	AxisMusic                          *self,
	gint64                              root_id,
	const AxisMusicImportFolderChoices *choices,
	const gchar                        *user,
	GError                            **error
){
	g_autoptr(AxisDbResult) root = NULL;
	g_autofree gchar *id = int_text(root_id);
	g_autofree gchar *dest = int_text(choices->dest_root_id);
	g_autofree gchar *profile = int_text(choices->profile_id);
	const gchar *params[7];

	g_return_val_if_fail(self != NULL && choices != NULL, FALSE);

	params[0] = id;
	if (!axis_db_pool_exec(self->pool, "SELECT 1 FROM library_root WHERE id = $1::bigint AND media_type = 'music'"
	        " AND mode = 'import'", 1, params, &root, error))
		return FALSE;
	if (axis_db_result_get_n_rows(root) == 0) {
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND, "Music has no such import folder");
		return FALSE;
	}
	if (choices->dest_root_id > 0) {
		g_autoptr(AxisDbResult) dest_row = NULL;

		params[0] = dest;
		if (!axis_db_pool_exec(self->pool, "SELECT 1 FROM library_root WHERE id = $1::bigint AND media_type = 'music'"
		        " AND mode = 'keep'", 1, params, &dest_row, error))
			return FALSE;
		if (axis_db_result_get_n_rows(dest_row) == 0) {
			g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_INVALID, "choose a Music folder that Axis "
				"keeps itself");
			return FALSE;
		}
	}
	if (choices->profile_id > 0) {
		g_autoptr(AxisDbResult) profile_row = NULL;

		params[0] = profile;
		if (!axis_db_pool_exec(self->pool, "SELECT 1 FROM music_profile WHERE id = $1::bigint", 1, params, &profile_row,
		        error))
			return FALSE;
		if (axis_db_result_get_n_rows(profile_row) == 0) {
			g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_INVALID, "there is no such format profile");
			return FALSE;
		}
	}
	params[0] = id;
	params[1] = dest;
	params[2] = profile;
	params[3] = choices->add_albums ? "true" : "false";
	params[4] = choices->cleanup ? "true" : "false";
	params[5] = user;
	params[6] = choices->tags ? "true" : "false";
	if (!axis_db_pool_exec(self->pool, "INSERT INTO music_import_folder (root_id, dest_root_id, profile_id, add_albums,"
	        " cleanup, updated_by, tags) VALUES ($1::bigint, nullif($2::bigint, 0), nullif($3::bigint, 0), $4::boolean,"
	        " $5::boolean, $6, $7::boolean) ON CONFLICT (root_id) DO UPDATE SET dest_root_id = EXCLUDED.dest_root_id,"
	        " profile_id = EXCLUDED.profile_id, add_albums = EXCLUDED.add_albums, cleanup = EXCLUDED.cleanup,"
	        " tags = EXCLUDED.tags, updated_by = EXCLUDED.updated_by, updated_at = now()", 7, params, NULL, error))
		return FALSE;
	/* (A drop that waited for a folder is looked at again.) */
	return axis_db_pool_exec(self->pool, "UPDATE music_drop SET state = 'settling', code = NULL, reason = NULL,"
		" waiting_since = NULL, updated_at = now() WHERE root_id = $1::bigint AND state = 'waiting'"
		" AND code IN ('no_folder', 'not_in_axis')", 1, params, NULL, error) && queue_job(self, NULL, error);
}

/* ── A person's answers ─────────────────────────────────────────── */

static gboolean
refused(
	GError     **error,
	const gchar *text
){
	g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED, text);
	return FALSE;
}

static Folder *
folder_of(
	AxisMusic  *self,
	gint64      root_id,
	GError    **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(root_id);
	const gchar *params[1];

	params[0] = id;
	if (!axis_db_pool_exec(self->pool, "SELECT " FOLDER_COLUMNS " FROM library_root r"
	        " LEFT JOIN music_import_folder f ON f.root_id = r.id WHERE r.id = $1::bigint AND r.media_type = 'music'"
	        " AND r.mode = 'import'", 1, params, &row, error))
		return NULL;
	if (axis_db_result_get_n_rows(row) == 0) {
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND, "that folder is no longer an import "
			"folder of Music");
		return NULL;
	}
	return folder_from(row, 0);
}

gboolean
axis_music_drop_act(
	AxisMusic            *self,
	gint64                drop_id,
	AxisMusicDropAction   action,
	gint64                title_id,
	const gchar          *how,
	const gchar          *question,
	const gchar          *user,
	GError              **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(drop_id);
	g_autofree gchar *title = int_text(title_id);
	g_autoptr(Drop) drop = NULL;
	const gchar *params[5];
	gint64 root_id;
	gboolean candidate = FALSE;
	guint i;

	g_return_val_if_fail(self != NULL, FALSE);

	params[0] = id;
	if (!axis_db_pool_exec(self->pool, "SELECT " DROP_COLUMNS ", d.root_id, d.candidates::text FROM music_drop d"
	        " WHERE d.id = $1::bigint", 1, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0) {
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND, "this is no longer in the import "
			"folder");
		return FALSE;
	}
	drop = drop_of(row, 0);
	root_id = row_int(row, 0, DROP_N_COLUMNS);
	switch (action) {
	case AXIS_MUSIC_DROP_ANSWER:
		if (g_strcmp0(drop->state, "waiting") != 0 || g_strcmp0(drop->code, "asked") != 0)
			return refused(error, "Axis no longer asks which album this is");
		{
			g_auto(GStrv) ids = NULL;
			const gchar *text = axis_db_result_get_text(row, 0, DROP_N_COLUMNS + 1);
			g_autofree gchar *inner = text != NULL && strlen(text) >= 2 ? g_strndup(text + 1, strlen(text) - 2) :
				g_strdup("");

			ids = g_strsplit(inner, ",", 8);
			for (i = 0; ids[i] != NULL && !candidate; i++)
				candidate = g_ascii_strtoll(ids[i], NULL, 10) == title_id;
		}
		if (!candidate)
			return refused(error, "that album is not one of the albums Axis asked about for this folder");
		params[1] = title;
		params[2] = user;
		if (!axis_db_pool_exec(self->pool, "UPDATE music_drop SET state = 'settling', code = NULL, reason = NULL,"
		        " answer_title_id = $2::bigint, answered_by = $3, retry_after = NULL, waiting_since = NULL,"
		        " updated_at = now() WHERE id = $1::bigint", 3, params, NULL, error))
			return FALSE;
		break;
	case AXIS_MUSIC_DROP_ADD: {
		g_autoptr(Folder) folder = NULL;
		gboolean opened = FALSE;

		if (g_strcmp0(drop->state, "waiting") != 0 || g_strcmp0(drop->code, "not_in_axis") != 0 ||
		    drop->title_id <= 0)
			return refused(error, "Axis no longer offers to add this album");
		folder = folder_of(self, root_id, error);
		if (folder == NULL)
			return FALSE;
		if (folder->dest_root_id <= 0)
			return refused(error, "first choose a Music folder for new albums on this page");
		if (!file_drop(self, folder, drop->id, drop->title_id, TRUE, user, &opened, error))
			return FALSE;
		break;
	}
	case AXIS_MUSIC_DROP_FILE: {
		g_autoptr(AxisDbResult) import = NULL;
		g_autofree gchar *import_text = int_text(drop->import_id);
		g_autofree gchar *now = NULL;
		g_autofree gchar *token = NULL;
		const gchar *reason;
		const gchar *text;
		const gchar *first = NULL;
		const gchar *second = NULL;
		GError *local = NULL;

		if (g_strcmp0(drop->state, "waiting") != 0 || g_strcmp0(drop->code, "held") != 0 || drop->import_id <= 0)
			return refused(error, "Axis no longer asks anything about these files");
		params[0] = import_text;
		if (!axis_db_pool_exec(self->pool, "SELECT reason, reason_text FROM import WHERE id = $1::bigint"
		        " AND state = 'blocked'", 1, params, &import, error))
			return FALSE;
		if (axis_db_result_get_n_rows(import) == 0)
			return refused(error, "Axis no longer asks anything about these files");
		reason = axis_db_result_get_text(import, 0, 0);
		text = axis_db_result_get_text(import, 0, 1) != NULL ? axis_db_result_get_text(import, 0, 1) : "";
		if (!axis_music_hold_answerable(reason))
			return refused(error, "Axis cannot file these files as they are. Put right what the card says, then "
				"select Look again");
		now = axis_import_question_token(reason, text);
		if (question == NULL || strcmp(now, question) != 0) {
			g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXPIRED, "the question changed after the "
				"page was shown. Read it again");
			return FALSE;
		}
		axis_music_hold_hows(reason, &first, &second);
		if ((first != NULL || how != NULL) && (how == NULL || (g_strcmp0(how, first) != 0 &&
		    g_strcmp0(how, second) != 0)))
			return refused(error, "that is not one of the answers the question offers");
		if (how != NULL) {
			if (g_str_has_prefix(text, AXIS_MUSIC_ASKED_AGAIN))
				text += strlen(AXIS_MUSIC_ASKED_AGAIN);
			token = axis_import_question_token(reason, text);
			params[0] = id;
			params[1] = how;
			params[2] = token;
			params[3] = user;
			if (!axis_db_pool_exec(self->pool, "UPDATE music_drop SET agreed_how = $2, agreed_question = $3,"
			        " agreed_by = $4, updated_at = now() WHERE id = $1::bigint", 4, params, NULL, error))
				return FALSE;
		} else if (g_strcmp0(reason, "music_near") == 0) {
			/* (The yes holds for the files this question was about: the
			 * import asks again when they changed, axis-music-import.c.) */
			if (g_str_has_prefix(text, AXIS_MUSIC_NEAR_ASKED_AGAIN))
				text += strlen(AXIS_MUSIC_NEAR_ASKED_AGAIN);
			token = axis_import_question_token(reason, text);
			params[0] = id;
			params[1] = token;
			if (!axis_db_pool_exec(self->pool, "UPDATE music_drop SET near_question = $2, updated_at = now()"
			        " WHERE id = $1::bigint", 2, params, NULL, error))
				return FALSE;
		}
		if (!axis_import_act_on_question(self->import, drop->import_id, AXIS_IMPORT_ACT_ANYWAY, question, user,
		        &local)) {
			if (g_error_matches(local, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_CHANGED)) {
				g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXPIRED, "the question changed after "
					"the page was shown. Read it again");
				g_error_free(local);
				return FALSE;
			}
			g_propagate_error(error, local);
			return FALSE;
		}
		params[0] = id;
		if (!axis_db_pool_exec(self->pool, "UPDATE music_drop SET state = 'importing', code = NULL, reason = NULL,"
		        " waiting_since = NULL, updated_at = now() WHERE id = $1::bigint", 1, params, NULL, error))
			return FALSE;
		break;
	}
	case AXIS_MUSIC_DROP_AGAIN:
		if (g_strcmp0(drop->state, "waiting") != 0 && g_strcmp0(drop->state, "left") != 0)
			return refused(error, "Axis is already checking this");
		if (drop->import_open) {
			GError *local = NULL;

			if (!axis_import_act(self->import, drop->import_id, AXIS_IMPORT_ACT_RETRY, -1, 0, user, NULL, &local)) {
				g_propagate_error(error, local);
				return FALSE;
			}
			if (!axis_db_pool_exec(self->pool, "UPDATE music_drop SET state = 'importing', code = NULL, reason = NULL,"
			        " waiting_since = NULL, updated_at = now() WHERE id = $1::bigint", 1, params, NULL, error))
				return FALSE;
			break;
		}
		/* (Looked at again from the start: which album it is too.) */
		if (!axis_db_pool_exec(self->pool, "UPDATE music_drop SET " DROP_FORGETS ", reason = NULL WHERE id ="
		        " $1::bigint", 1, params, NULL, error))
			return FALSE;
		break;
	case AXIS_MUSIC_DROP_LEAVE:
		if (g_strcmp0(drop->state, "waiting") != 0)
			return refused(error, "this no longer waits for you");
		if (drop->import_open) {
			GError *local = NULL;

			if (!axis_import_act(self->import, drop->import_id, AXIS_IMPORT_ACT_DISMISS, -1, 0, user, NULL, &local)) {
				g_propagate_error(error, local);
				return FALSE;
			}
		}
		params[1] = user;
		if (!axis_db_pool_exec(self->pool, "UPDATE music_drop SET state = 'left', code = NULL, answered_by = $2,"
		        " waiting_since = NULL, updated_at = now() WHERE id = $1::bigint", 2, params, NULL, error))
			return FALSE;
		break;
	default:
		return refused(error, "that is not an answer Axis knows");
	}
	return queue_job(self, NULL, error);
}

/* ── For the page ───────────────────────────────────────────────── */

void
axis_music_drop_free(AxisMusicDrop *drop)
{
	if (drop == NULL)
		return;
	g_free(drop->shown);
	g_free(drop->state);
	g_free(drop->code);
	g_free(drop->reason);
	g_free(drop->title_label);
	if (drop->candidates != NULL)
		g_array_unref(drop->candidates);
	if (drop->candidate_labels != NULL)
		g_ptr_array_unref(drop->candidate_labels);
	g_free(drop->import_reason);
	g_free(drop->question);
	g_free(drop->import_state);
	g_free(drop);
}

void
axis_music_import_folder_free(AxisMusicImportFolder *folder)
{
	if (folder == NULL)
		return;
	g_free(folder->name);
	if (folder->drops != NULL)
		g_ptr_array_unref(folder->drops);
	g_free(folder);
}

gboolean
axis_music_import_folders(
	AxisMusic   *self,
	GPtrArray  **folders,
	GError     **error
){
	g_autoptr(AxisDbResult) roots = NULL;
	g_autoptr(GPtrArray) out = g_ptr_array_new_with_free_func((GDestroyNotify)axis_music_import_folder_free);
	guint i;

	g_return_val_if_fail(self != NULL && folders != NULL, FALSE);

	*folders = NULL;
	if (!axis_db_pool_exec(self->pool, "SELECT r.id, r.name, coalesce(f.dest_root_id, 0), coalesce(f.profile_id, 0),"
	        " coalesce(f.add_albums, true), coalesce(f.cleanup, false), f.updated_by IS NOT NULL,"
	        " (SELECT count(*) FROM music_drop c WHERE c.root_id = r.id), coalesce(f.tags, false) FROM library_root r"
	        " LEFT JOIN music_import_folder f ON f.root_id = r.id WHERE r.media_type = 'music' AND r.mode = 'import'"
	        " ORDER BY r.name, r.id", 0, NULL, &roots, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(roots); i++) {
		g_autoptr(AxisDbResult) rows = NULL;
		g_autofree gchar *root = int_text(row_int(roots, i, 0));
		AxisMusicImportFolder *folder = g_new0(AxisMusicImportFolder, 1);
		const gchar *params[1];
		guint k;

		folder->root_id = row_int(roots, i, 0);
		folder->name = row_text(roots, i, 1);
		folder->dest_root_id = row_int(roots, i, 2);
		folder->profile_id = row_int(roots, i, 3);
		folder->add_albums = row_bool(roots, i, 4);
		folder->cleanup = row_bool(roots, i, 5);
		folder->chosen = row_bool(roots, i, 6);
		folder->total = (guint)row_int(roots, i, 7);
		folder->tags = row_bool(roots, i, 8);
		folder->drops = g_ptr_array_new_with_free_func((GDestroyNotify)axis_music_drop_free);
		g_ptr_array_add(out, folder);
		params[0] = root;
		if (!axis_db_pool_exec(self->pool, "SELECT d.id, d.name, d.is_folder, d.state, d.code, d.reason, d.files,"
		        " d.songs, d.size, coalesce(d.title_id, 0), coalesce(d.album_id, 0), coalesce(d.import_id, 0),"
		        " d.candidates::text, CASE WHEN i.state = 'blocked' THEN i.reason END,"
		        " CASE WHEN i.state = 'blocked' THEN coalesce(i.reason_text, '') END,"
		        " (SELECT t.title || coalesce(' by ' || (SELECT string_agg(coalesce(c.credited, ar.name)"
		        "   || coalesce(c.join_phrase, ''), '' ORDER BY c.position) FROM meta_music_credit c"
		        "   JOIN meta_music_artist ar ON ar.id = c.artist_id WHERE c.title_id = t.id), '')"
		        "  FROM meta_title t WHERE t.id = d.title_id), i.state"
		        " FROM music_drop d LEFT JOIN import i ON i.id = d.import_id WHERE d.root_id = $1::bigint"
		        " ORDER BY d.state = 'waiting' DESC, d.state = 'left', d.waiting_since, d.name LIMIT "
		        G_STRINGIFY(DROPS_SHOWN), 1, params, &rows, error))
			return FALSE;
		for (k = 0; k < axis_db_result_get_n_rows(rows); k++) {
			AxisMusicDrop *drop = g_new0(AxisMusicDrop, 1);
			const gchar *list = axis_db_result_get_text(rows, k, 12);

			drop->id = row_int(rows, k, 0);
			drop->shown = shown(axis_db_result_get_text(rows, k, 1));
			drop->is_folder = row_bool(rows, k, 2);
			drop->state = row_text(rows, k, 3);
			drop->code = row_text(rows, k, 4);
			drop->reason = row_text(rows, k, 5);
			drop->files = (guint)row_int(rows, k, 6);
			drop->songs = (guint)row_int(rows, k, 7);
			drop->size = (guint64)row_int(rows, k, 8);
			drop->title_id = row_int(rows, k, 9);
			drop->album_id = row_int(rows, k, 10);
			drop->import_id = row_int(rows, k, 11);
			drop->candidates = g_array_new(FALSE, FALSE, sizeof(gint64));
			drop->candidate_labels = g_ptr_array_new_with_free_func(g_free);
			if (list != NULL && strlen(list) > 2) {
				g_autofree gchar *inner = g_strndup(list + 1, strlen(list) - 2);
				g_auto(GStrv) ids = g_strsplit(inner, ",", 8);
				guint n;

				for (n = 0; ids[n] != NULL; n++) {
					gint64 title = g_ascii_strtoll(ids[n], NULL, 10);
					AxisDbConn *conn;
					gchar *label = NULL;

					if (title <= 0)
						continue;
					conn = axis_db_pool_acquire(self->pool, NULL);
					if (conn != NULL) {
						label = axis_music_label_of(conn, title, NULL);
						axis_db_pool_release(self->pool, conn);
					}
					g_array_append_val(drop->candidates, title);
					g_ptr_array_add(drop->candidate_labels, label != NULL ? label : g_strdup("An album"));
				}
			}
			drop->import_reason = row_text(rows, k, 13);
			if (drop->import_reason != NULL)
				drop->question = axis_import_question_token(drop->import_reason, axis_db_result_get_text(rows, k,
					14));
			drop->title_label = row_text(rows, k, 15);
			drop->import_state = row_text(rows, k, 16);
			g_ptr_array_add(folder->drops, drop);
		}
	}
	*folders = g_steal_pointer(&out);
	return TRUE;
}
