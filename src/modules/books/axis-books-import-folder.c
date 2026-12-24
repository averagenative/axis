/*
 * axis-books-import-folder.c - the import folder of Books: the books a
 * person puts into a folder, checked, identified and filed
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-books-module, stage 3, design.md section 7, "The import folder".)
 * The owner asked for "an 'import' directory that we can dump folders/files
 * into that will just process them and bring them into axis".  A Books
 * library folder of the kind "import" (library_root.mode) is looked at by
 * the job books.import-folder every minute, and sooner when the kernel says
 * something changed at its top (inotify, a hint only).  Each file goes
 * through the states of book_import_item:
 *
 *   settling -> checking -> identifying -> placing -> done
 *
 * and stops in waiting, duplicate or refused for a person, who may choose
 * its book, try its import again, force it, delete the file or dismiss it
 * (the page, axis-books-import-folder-page.c).  The watch of the folder (which files have stopped changing, the
 * read lease, the comparison of a file with its record) is the shared
 * import layer's (import/axis-import-watch.c); the checks, the
 * identification, the name and the record are Books'.
 *
 * What is never done: a file is never filed, replaced or moved into the
 * library unless it is checked, identified, its book has no file (or a
 * person asked for this one to be filed in place of the files it has,
 * "Force import" below), and its
 * SHA-256 read through an open descriptor is the one recorded; nothing is
 * unlinked in the folder (what the clean-up after filing takes goes to the
 * recycle folder of the disk); nothing found in a file is run; a symbolic
 * link is never followed.  The questions E1 to E5 of section 7 are built
 * with their defaults: no archive is unpacked; two looks
 * books.import_settle (2 minutes) apart and that long after the change
 * time; the profile "Ebook, any format"; a book that Books does not have is
 * added, monitored; a destination on another disk gets a verified copy, and
 * then the claimed file is removed.  E6 the owner changed on 2026-12-20:
 * "Cleaning up after filing" below.
 */

#include "modules/books/axis-books-import-folder.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <json-glib/json-glib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>
#include <glib-unix.h>

#include "import/axis-book-file.h"
#include "import/axis-import.h"
#include "import/axis-import-name.h"
#include "import/axis-import-watch.h"
#include "jobs/axis-job-builtin.h"
#include "jobs/axis-job-lifecycle.h"
#include "jobs/axis-job-schedule.h"
#include "library/axis-library-hand.h"
#include "library/axis-library-name.h"
#include "meta/axis-meta-book.h"
#include "modules/books/axis-books-calibre.h"
#include "modules/books/axis-books-convert.h"
#include "modules/books/axis-books-private.h"
#include "plugin/axis-plugin-manager.h"
#include "release/axis-release-book.h"
#include "storage/axis-storage.h"
#include "storage/axis-storage-error.h"
#include "storage/axis-storage-fs.h"
#include "storage/axis-storage-open.h"
#include "storage/axis-volume-guard.h"
#include "storage/axis-volume-write.h"

/* The built-in profile of the books an import folder adds (question E3). */
#define DEFAULT_PROFILE "Ebook, any format"

/* The names of archives (question E1: listed and left). */
static const gchar *const archive_endings[] = {
	".zip", ".rar", ".7z", ".tar", ".tar.gz", ".tgz", ".tar.bz2", ".tar.xz", ".gz", ".bz2", ".xz", ".cbz", ".cbr",
	NULL
};

/* ── The test's clock and hook ──────────────────────────────────── */

G_LOCK_DEFINE_STATIC(test);
static gint64 test_offset_us;
static AxisBooksImportFolderTestHook test_hook;
static gpointer test_hook_data;
static gint64 test_budget_us = -1;
static gint test_claim_errno;

void
axis_books_import_folder_test_budget(gint64 budget_us)
{
	G_LOCK(test);
	test_budget_us = budget_us;
	G_UNLOCK(test);
}

void
axis_books_import_folder_test_claim_errno(gint err)
{
	G_LOCK(test);
	test_claim_errno = err;
	G_UNLOCK(test);
}

/* What a run works for at most, in microseconds. */
static gint64
budget_us(void)
{
	gint64 budget;

	G_LOCK(test);
	budget = test_budget_us;
	G_UNLOCK(test);
	return budget >= 0 ? budget : AXIS_BOOKS_IMPORT_RUN_BUDGET_S * G_USEC_PER_SEC;
}

/* The errno a claim fails with in a test, or 0. */
static gint
claim_errno(void)
{
	gint err;

	G_LOCK(test);
	err = test_claim_errno;
	G_UNLOCK(test);
	return err;
}

void
axis_books_import_folder_test_clock(gint64 offset_us)
{
	G_LOCK(test);
	test_offset_us = offset_us;
	G_UNLOCK(test);
}

void
axis_books_import_folder_test_hook(
	AxisBooksImportFolderTestHook hook,
	gpointer                      data
){
	G_LOCK(test);
	test_hook = hook;
	test_hook_data = data;
	G_UNLOCK(test);
}

static gint64
now_us(void)
{
	gint64 offset;

	G_LOCK(test);
	offset = test_offset_us;
	G_UNLOCK(test);
	return g_get_real_time() + offset;
}

/* %FALSE: the test stops the run here, as if the daemon died. */
static gboolean
hook(
	const gchar *stage,
	gint64       item_id
){
	AxisBooksImportFolderTestHook fn;
	gpointer data;

	G_LOCK(test);
	fn = test_hook;
	data = test_hook_data;
	G_UNLOCK(test);
	return fn == NULL || fn(stage, item_id, data);
}

/* ── Small helpers ──────────────────────────────────────────────── */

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

	(void)axis_db_result_get_int64(result, row, column, &value);
	return value;
}

static gboolean
row_bool(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	gboolean value = FALSE;

	(void)axis_db_result_get_boolean(result, row, column, &value);
	return value;
}

static gchar *
row_dup(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	return g_strdup(axis_db_result_get_text(result, row, column));
}

static gboolean
invalid(
	GError      **error,
	const gchar  *text
){
	g_set_error_literal(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID, text);
	return FALSE;
}

/* The bytes of a stored name, or %NULL for one that is not canonical. */
static gchar *
decoded(const gchar *stored)
{
	GString *bytes = NULL;

	if (!axis_library_name_decode(stored, &bytes))
		return NULL;
	return g_string_free(bytes, FALSE);
}

/* "12.5 KiB", "3.1 MiB". */
static gchar *
size_text(guint64 size)
{
	return g_format_size_full(size, G_FORMAT_SIZE_IEC_UNITS);
}

/* A stored path as a person reads it, one line of printable text. */
static gchar *
shown_path(const gchar *stored)
{
	gchar *shown = axis_library_name_display(stored);
	gchar *p;

	for (p = shown; *p != '\0'; p++) {
		if ((guchar)*p < 0x20 || *p == 0x7f)
			*p = '?';
	}
	return shown;
}

/* "2 minutes", "1 hour". */
static gchar *
span_text(gint64 seconds)
{
	if (seconds % 3600 == 0 && seconds >= 3600)
		return g_strdup_printf("%" G_GINT64_FORMAT " hour%s", seconds / 3600, seconds == 3600 ? "" : "s");
	if (seconds % 60 == 0 && seconds >= 60)
		return g_strdup_printf("%" G_GINT64_FORMAT " minute%s", seconds / 60, seconds == 60 ? "" : "s");
	return g_strdup_printf("%" G_GINT64_FORMAT " second%s", seconds, seconds == 1 ? "" : "s");
}

static gboolean
is_archive(const gchar *name)
{
	g_autofree gchar *lower = g_ascii_strdown(name, -1);
	guint i;

	for (i = 0; archive_endings[i] != NULL; i++) {
		if (g_str_has_suffix(lower, archive_endings[i]))
			return TRUE;
	}
	return FALSE;
}

/* The format that a file's name states.  A .prc file goes for a MOBI book by
 * its name: check() reads what it is, and passes by one that is none. */
static AxisBookFormat
named_format(const gchar *name)
{
	gsize length = strlen(name);

	return axis_book_file_name_is_prc(name, length) ? AXIS_BOOK_FORMAT_MOBI : axis_book_file_format_of_name(name, length);
}

/* The watch lists a file of a book format, or an archive; the rest are the
 * other files left there. */
static gboolean
wanted(
	const gchar *name,
	gpointer     data
){
	(void)data;
	return named_format(name) != AXIS_BOOK_FORMAT_NONE || is_archive(name);
}

/* ── The folders ────────────────────────────────────────────────── */

/* An import folder and its settings, as a run reads them. */
typedef struct _Folder
{
	gint64    root_id;
	gint64    volume_id;
	gchar    *rel_path;
	gchar    *name;
	gint64    dest_root_id;	/* 0: none, or not a Books folder Axis keeps */
	gint64    dest_volume_id;
	gchar    *dest_rel_path;
	gchar    *dest_name;
	gint64    profile_id;
	gchar    *profile_name;
	gchar   **formats;
	gint64    max_bytes;
	gboolean  add_books;
	gchar    *cursor;
	gint64    pass;
	gboolean  pass_clean;
	guint     others;
	gchar    *volume_path;	/* where its disk is, for a person */
	gboolean  cleanup;	/* "Clean up after filing" */
} Folder;

static void
folder_free(Folder *f)
{
	g_free(f->rel_path);
	g_free(f->name);
	g_free(f->dest_rel_path);
	g_free(f->dest_name);
	g_free(f->profile_name);
	g_strfreev(f->formats);
	g_free(f->cursor);
	g_free(f->volume_path);
	g_free(f);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC(Folder, folder_free)

/* "{epub,azw3}" as a vector. */
static gchar **
array_words(const gchar *array)
{
	g_autofree gchar *inner = NULL;
	gsize n;

	if (array == NULL || array[0] != '{')
		return g_new0(gchar *, 1);
	n = strlen(array);
	if (n <= 2 || array[n - 1] != '}')
		return g_new0(gchar *, 1);
	inner = g_strndup(array + 1, n - 2);
	return g_strsplit(inner, ",", -1);
}

/* The settings row of each import folder, made with its defaults when it
 * has none: the destination is the one Books folder Axis keeps when there
 * is exactly one, the profile the built-in "Ebook, any format", and books
 * are added. */
static gboolean
ensure_settings(
	AxisDbConn  *conn,
	GError     **error
){
	return axis_db_conn_exec(conn, "INSERT INTO book_import_folder (root_id, dest_root_id, profile_id)"
		" SELECT r.id, CASE WHEN (SELECT count(*) FROM library_root k WHERE k.media_type = 'books'"
		"  AND k.mode = 'keep') = 1 THEN (SELECT k.id FROM library_root k WHERE k.media_type = 'books'"
		"  AND k.mode = 'keep') END,"
		" (SELECT p.id FROM book_profile p WHERE p.name = '" DEFAULT_PROFILE "' AND p.built_in)"
		" FROM library_root r WHERE r.media_type = 'books' AND r.mode = 'import'"
		" AND NOT EXISTS (SELECT 1 FROM book_import_folder f WHERE f.root_id = r.id)"
		" ON CONFLICT (root_id) DO NOTHING", 0, NULL, NULL, error);
}

#define FOLDER_COLUMNS \
	"SELECT r.id, r.volume_id, r.rel_path, r.name, coalesce(d.id, 0), coalesce(d.volume_id, 0), d.rel_path, d.name," \
	" p.id, p.name, p.formats::text, p.max_bytes, f.add_books, f.look_cursor, f.look_pass, f.pass_clean, f.others," \
	" v.path, f.cleanup FROM library_root r JOIN book_import_folder f ON f.root_id = r.id" \
	" JOIN volume v ON v.id = r.volume_id" \
	" LEFT JOIN library_root d ON d.id = f.dest_root_id AND d.media_type = 'books' AND d.mode = 'keep'" \
	" JOIN book_profile p ON p.id = coalesce(f.profile_id, (SELECT b.id FROM book_profile b" \
	"  WHERE b.name = '" DEFAULT_PROFILE "' AND b.built_in), (SELECT min(b.id) FROM book_profile b))" \
	" WHERE r.media_type = 'books' AND r.mode = 'import'"

static Folder *
folder_of(
	AxisDbResult *result,
	guint         row
){
	Folder *f = g_new0(Folder, 1);

	f->root_id = row_int(result, row, 0);
	f->volume_id = row_int(result, row, 1);
	f->rel_path = row_dup(result, row, 2);
	f->name = row_dup(result, row, 3);
	f->dest_root_id = row_int(result, row, 4);
	f->dest_volume_id = row_int(result, row, 5);
	f->dest_rel_path = row_dup(result, row, 6);
	f->dest_name = row_dup(result, row, 7);
	f->profile_id = row_int(result, row, 8);
	f->profile_name = row_dup(result, row, 9);
	f->formats = array_words(axis_db_result_get_text(result, row, 10));
	f->max_bytes = row_int(result, row, 11);
	f->add_books = row_bool(result, row, 12);
	f->cursor = row_dup(result, row, 13);
	f->pass = row_int(result, row, 14);
	f->pass_clean = row_bool(result, row, 15);
	f->others = (guint)row_int(result, row, 16);
	f->volume_path = row_dup(result, row, 17);
	f->cleanup = row_bool(result, row, 18);
	if (f->cursor == NULL)
		f->cursor = g_strdup("");
	return f;
}

static gboolean
profile_takes(
	const Folder   *folder,
	AxisBookFormat  format
){
	const gchar *name = axis_book_format_name(format);
	guint i;

	for (i = 0; folder->formats[i] != NULL; i++) {
		if (strcmp(folder->formats[i], name) == 0)
			return TRUE;
	}
	return FALSE;
}

/* "EPUB, AZW3, MOBI and PDF". */
static gchar *
formats_text(const Folder *folder)
{
	GString *out = g_string_new(NULL);
	guint n = g_strv_length(folder->formats);
	guint i;

	for (i = 0; i < n; i++) {
		AxisBookFormat format = AXIS_BOOK_FORMAT_NONE;

		(void)axis_book_format_from_name(folder->formats[i], &format);
		g_string_append_printf(out, "%s%s", i == 0 ? "" : i + 1 == n ? " and " : ", ",
			format != AXIS_BOOK_FORMAT_NONE ? axis_book_format_label(format) : folder->formats[i]);
	}
	return g_string_free(out, FALSE);
}

/* ── A run ──────────────────────────────────────────────────────── */

typedef struct
{
	AxisBooks                    *self;
	AxisDbConn                   *conn;
	GCancellable                 *cancellable;
	AxisBooksImportFolderReport  *report;
	gint64                        now;
	gint64                        settle_us;
	guint                         dir_mode;
	gboolean                      lease_unknown;
	gboolean                      lease_asked;
	gint64                        deadline;	/* monotonic: the folder's files wait past it */
	gint64                        retention_s;	/* import.recycle_retention */
	gboolean                      cleanup;	/* the folder's "Clean up after filing" */
	gboolean                      stopped;	/* a test stopped the clean-up, as if the daemon died */
} Run;

/* An item of book_import_item, as a run reads it. */
typedef struct
{
	gint64                 id;
	gchar                 *path;
	gchar                 *state;
	gchar                 *kind;
	AxisBookFormat         format;
	AxisImportWatchValues  values;
	gint64                 still_since;	/* us */
	guint                  looks_still;
	gchar                 *sha256;
	gint64                 cut_at;		/* us, 0 for none */
	gchar                 *said_title;
	gchar                 *said_authors;
	gchar                 *said_language;
	gchar                 *said_isbn;
	gint64                 book_id;
	gboolean               added_book;
	gchar                 *claim_name;
	gchar                 *dest_dir;
	gchar                 *dest_name;
	gchar                 *dest_temp;
	gint                   tries;
	gint64                 next_try_at;	/* us, 0 for none */
	gint64                 dest_root_id;	/* where the move was recorded to go, 0 for none */
	gboolean               looked_inside;	/* its length and contents were looked for */
	guint                  pages;	/* about how many pages it has (AxisBookFileInside), 0: not told */
	GPtrArray             *olds;	/* AxisBooksImportOld: what a person's Force import replaces, still to be
					 * dealt with (olds_load()); %NULL for none */
	gboolean               displaced;	/* a file of @olds is not at its place: taken away, or changed names
						 * with this one, so that nothing says that the book keeps it */
} Item;

static void
item_free(Item *item)
{
	g_free(item->path);
	g_free(item->state);
	g_free(item->kind);
	g_free(item->sha256);
	g_free(item->said_title);
	g_free(item->said_authors);
	g_free(item->said_language);
	g_free(item->said_isbn);
	g_free(item->claim_name);
	g_free(item->dest_dir);
	g_free(item->dest_name);
	g_free(item->dest_temp);
	g_clear_pointer(&item->olds, g_ptr_array_unref);
	g_free(item);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC(Item, item_free)

#define ITEM_COLUMNS \
	"SELECT id, path, state, kind, format, dev, inode, size_bytes, mtime_ns, ctime_ns," \
	" (extract(epoch FROM still_since) * 1000000)::bigint, looks_still, sha256," \
	" coalesce((extract(epoch FROM cut_at) * 1000000)::bigint, 0), said_title, said_authors, said_language," \
	" said_isbn, coalesce(book_id, 0), added_book, claim_name, dest_dir, dest_name, dest_temp, tries," \
	" coalesce((extract(epoch FROM next_try_at) * 1000000)::bigint, 0), coalesce(dest_root_id, 0)," \
	" contents IS NOT NULL, coalesce(pages, 0)" \
	" FROM book_import_item"

static Item *
item_of(
	AxisDbResult *result,
	guint         row
){
	Item *item = g_new0(Item, 1);
	const gchar *format = axis_db_result_get_text(result, row, 4);

	item->id = row_int(result, row, 0);
	item->path = row_dup(result, row, 1);
	item->state = row_dup(result, row, 2);
	item->kind = row_dup(result, row, 3);
	if (format == NULL || !axis_book_format_from_name(format, &item->format))
		item->format = AXIS_BOOK_FORMAT_NONE;
	item->values.dev = (guint64)row_int(result, row, 5);
	item->values.ino = (guint64)row_int(result, row, 6);
	item->values.size = (guint64)row_int(result, row, 7);
	item->values.mtime_ns = row_int(result, row, 8);
	item->values.ctime_ns = row_int(result, row, 9);
	item->still_since = row_int(result, row, 10);
	item->looks_still = (guint)row_int(result, row, 11);
	item->sha256 = row_dup(result, row, 12);
	item->cut_at = row_int(result, row, 13);
	item->said_title = row_dup(result, row, 14);
	item->said_authors = row_dup(result, row, 15);
	item->said_language = row_dup(result, row, 16);
	item->said_isbn = row_dup(result, row, 17);
	item->book_id = row_int(result, row, 18);
	item->added_book = row_bool(result, row, 19);
	item->claim_name = row_dup(result, row, 20);
	item->dest_dir = row_dup(result, row, 21);
	item->dest_name = row_dup(result, row, 22);
	item->dest_temp = row_dup(result, row, 23);
	item->tries = (gint)row_int(result, row, 24);
	item->next_try_at = row_int(result, row, 25);
	item->dest_root_id = row_int(result, row, 26);
	item->looked_inside = row_bool(result, row, 27);
	item->pages = (guint)MAX(row_int(result, row, 28), 0);
	return item;
}

static gboolean
item_load(
	Run     *run,
	gint64   id,
	Item   **item,
	GError **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *text = int_text(id);
	const gchar *params[1];

	*item = NULL;
	params[0] = text;
	if (!axis_db_conn_exec(run->conn, ITEM_COLUMNS " WHERE id = $1::bigint", 1, params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 1)
		*item = item_of(result, 0);
	return TRUE;
}

static gchar *
us_text(gint64 us)
{
	return g_strdup_printf("%.6f", (gdouble)us / 1000000.0);
}

static void force_undo(Run *run, const Item *item);

/* The item stops in @state ("waiting", "duplicate", "refused") for a
 * person, with @reason and its sentence.  One that a person's Force import
 * was moving waits as the second copy it is, with why it was not done: the
 * word ends here (the table's trigger takes it), and so does what was made
 * for it in the recycle folder. */
static gboolean
item_stop_with(
	Run          *run,
	const Item   *item,
	const gchar  *state,
	const gchar  *reason,
	const gchar  *text,
	gboolean      unchosen,
	GError      **error
){
	g_autofree gchar *id = int_text(item->id);
	g_autofree gchar *forced = item->olds != NULL ? g_strdup_printf("%s %s", item->displaced ? "Axis did not finish the "
		"Force import of this file." : "Axis did not force the import of this file, and the book keeps its file.",
		text) : NULL;
	g_autofree gchar *cut = g_utf8_substring(forced != NULL ? forced : text, 0,
		MIN(g_utf8_strlen(forced != NULL ? forced : text, -1), 2000));
	const gchar *params[5];

	if (forced != NULL) {
		force_undo(run, item);
		state = "duplicate";
		reason = AXIS_BOOKS_IMPORT_FORCE_FAILED;
	}
	params[0] = id;
	params[1] = state;
	params[2] = reason;
	params[3] = cut;
	/* A second copy judged while the clean-up is on: by the rules it moves
	 * a file by (one judged otherwise is identified again first). */
	params[4] = run->cleanup ? "true" : "false";
	/* (Never a row a person settled meanwhile; and never one that names a
	 * claimed file, which the table refuses: a claim is given back, cleared
	 * once its file is gone, or held, before.) */
	return axis_db_conn_exec(run->conn, unchosen ? "UPDATE book_import_item SET state = $2, reason = $3,"
		" reason_text = $4, token = CASE WHEN claim_name IS NULL THEN NULL ELSE token END, step = NULL,"
		" dest_temp = NULL, waiting_since = coalesce(waiting_since, now()),"
		" copy_judged = ($2 = 'duplicate' AND $5::boolean), match_rules = " G_STRINGIFY(AXIS_BOOKS_MATCH_RULES) ","
		" updated_at = now()"
		" WHERE id = $1::bigint AND state NOT IN ('done', 'dismissed', 'gone', 'held') AND book_id IS NULL" :
		"UPDATE book_import_item SET state = $2, reason = $3, reason_text = $4,"
		" token = CASE WHEN claim_name IS NULL THEN NULL ELSE token END, step = NULL, dest_temp = NULL,"
		" waiting_since = coalesce(waiting_since, now()), copy_judged = ($2 = 'duplicate' AND $5::boolean),"
		" updated_at = now() WHERE id = $1::bigint AND state NOT IN ('done', 'dismissed', 'gone', 'held')", 5,
		params, NULL, error);
}

static gboolean
item_stop(
	Run          *run,
	const Item   *item,
	const gchar  *state,
	const gchar  *reason,
	const gchar  *text,
	GError      **error
){
	return item_stop_with(run, item, state, reason, text, FALSE, error);
}

/* An item of a Force import that a stop left in the middle, and that Axis
 * cannot go on with now: it stays `placing`, with the names of its two files
 * on its row, and each run looks again; its card and its notice say what it
 * waits for (@text).  Said once: a run that finds the same writes nothing. */
static gboolean
item_waits(
	Run          *run,
	const Item   *item,
	const gchar  *text,
	GError      **error
){
	g_autofree gchar *id = int_text(item->id);
	g_autofree gchar *valid = g_utf8_make_valid(text, -1);
	g_autofree gchar *cut = g_utf8_substring(valid, 0, MIN(g_utf8_strlen(valid, -1), 2000));
	const gchar *params[2];

	params[0] = id;
	params[1] = cut;
	return axis_db_conn_exec(run->conn, "UPDATE book_import_item SET reason = '" AXIS_BOOKS_IMPORT_FORCE_WAITS "',"
		" reason_text = $2, waiting_since = coalesce(waiting_since, now()), updated_at = now() WHERE id = $1::bigint"
		" AND state = 'placing' AND (reason, reason_text) IS DISTINCT FROM ('" AXIS_BOOKS_IMPORT_FORCE_WAITS "', $2)", 2,
		params, NULL, error);
}

/* As item_stop(), for what an identification found, and only while no
 * person has chosen the file's book meanwhile (a choice is never undone by
 * what a run found out of date). */
static gboolean
item_stop_unchosen(
	Run          *run,
	const Item   *item,
	const gchar  *state,
	const gchar  *reason,
	const gchar  *text,
	GError      **error
){
	return item_stop_with(run, item, state, reason, text, TRUE, error);
}

/* The item's claimed file stays in the work area, recorded, and waits for
 * a person (its first name was taken, or its folder is gone, or it changed
 * while claimed): the row is no longer its path's, so a new file there is a
 * new item, and it stays until the file leaves the work area. */
static gboolean
item_hold(
	Run          *run,
	const Item   *item,
	const gchar  *reason,
	const gchar  *text,
	GError      **error
){
	g_autofree gchar *id = int_text(item->id);
	g_autofree gchar *cut = g_utf8_substring(text, 0, MIN(g_utf8_strlen(text, -1), 2000));
	const gchar *params[3];

	force_undo(run, item);
	params[0] = id;
	params[1] = reason;
	params[2] = cut;
	g_message("books: the file %s of an import folder stays in the work area as %s: %s", item->path,
		item->claim_name, reason);
	return axis_db_conn_exec(run->conn, "UPDATE book_import_item SET state = 'held', reason = $2, reason_text = $3,"
		" step = NULL, dest_temp = NULL, next_try_at = NULL, waiting_since = coalesce(waiting_since, now()),"
		" updated_at = now() WHERE id = $1::bigint AND claim_name IS NOT NULL", 3, params, NULL, error);
}

/* The item names no claimed file any more: called only once the file is
 * named back, removed, or known not to be in the work area. */
static gboolean
claim_clear(
	Run          *run,
	Item         *item,
	GError      **error
){
	g_autofree gchar *id = int_text(item->id);
	const gchar *params[1];

	params[0] = id;
	if (!axis_db_conn_exec(run->conn, "UPDATE book_import_item SET claim_name = NULL, token = CASE WHEN"
	        " state = 'placing' THEN token END WHERE id = $1::bigint", 1, params, NULL, error))
		return FALSE;
	g_clear_pointer(&item->claim_name, g_free);
	return TRUE;
}

/* Whether the claimed name @name is in the work area @work: 1 (something
 * is there), 0 (nothing), -1 (it cannot be told: errno says why). */
static gint
claim_present(
	gint         work,
	const gchar *name
){
	struct stat st;

	if (name == NULL)
		return 0;
	if (fstatat(work, name, &st, AT_SYMLINK_NOFOLLOW) == 0)
		return 1;
	return errno == ENOENT ? 0 : -1;
}

/* The item settles again from now, with @values (nullable: as recorded):
 * nothing of a read is kept.  @placing: only a row being moved (a claim
 * that was not made, a move taken up after a stop); otherwise never one, so
 * that a person's Delete, or the clean-up, never undoes a move under way. */
static gboolean
item_resettle_from(
	Run                         *run,
	const Item                  *item,
	const AxisImportWatchValues *values,
	gboolean                     placing,
	GError                     **error
){
	g_autofree gchar *id = int_text(item->id);
	const AxisImportWatchValues *v = values != NULL ? values : &item->values;
	g_autofree gchar *dev = int_text((gint64)v->dev);
	g_autofree gchar *ino = int_text((gint64)v->ino);
	g_autofree gchar *size = int_text((gint64)v->size);
	g_autofree gchar *mtime = int_text(v->mtime_ns);
	g_autofree gchar *ctime = int_text(v->ctime_ns);
	g_autofree gchar *now = us_text(run->now);
	const gchar *params[8];

	params[0] = id;
	params[1] = dev;
	params[2] = ino;
	params[3] = size;
	params[4] = mtime;
	params[5] = ctime;
	force_undo(run, item);
	params[6] = now;
	params[7] = placing ? "true" : "false";
	/* (A claim is never cleared here: a row that still names a claimed file
	 * is refused by the table, so its file is never forgotten.) */
	return axis_db_conn_exec(run->conn, "UPDATE book_import_item SET state = 'settling', dev = $2::bigint,"
		" inode = $3::bigint, size_bytes = $4::bigint, mtime_ns = $5::bigint, ctime_ns = $6::bigint,"
		" still_since = to_timestamp($7::double precision), looks_still = 1, sha256 = NULL, cut_at = NULL,"
		" said_title = NULL, said_authors = NULL, said_language = NULL, said_isbn = NULL, pages = NULL,"
		" contents = NULL, reason = NULL,"
		" reason_text = NULL, candidates = NULL, book_id = NULL, token = NULL, dest_dir = NULL,"
		" dest_name = NULL, dest_temp = NULL, step = NULL, tries = 0, next_try_at = NULL, waiting_since = NULL,"
		" copy_judged = false, updated_at = now() WHERE id = $1::bigint"
		" AND state NOT IN ('done', 'dismissed', 'gone', 'held') AND (state = 'placing') = $8::boolean", 8, params,
		NULL, error);
}

/* The item settles again (item_resettle_from()): never one being moved. */
static gboolean
item_resettle(
	Run                         *run,
	const Item                  *item,
	const AxisImportWatchValues *values,
	GError                     **error
){
	return item_resettle_from(run, item, values, FALSE, error);
}

/* ── Opening the folders ────────────────────────────────────────── */

/* The folder @rel_path of a root on the volume of @guard, open. */
static gint
open_root(
	AxisVolumeGuard  *guard,
	const gchar      *rel_path,
	GError          **error
){
	gint fd = -1;
	gint saved = 0;
	AxisStorageOpenStatus status = axis_storage_open_dir_beneath(axis_volume_guard_get_fd(guard), rel_path, "", &fd,
		&saved);

	if (status != AXIS_STORAGE_OPEN_OK) {
		g_set_error(error, G_IO_ERROR, status == AXIS_STORAGE_OPEN_MISSING ? G_IO_ERROR_NOT_FOUND : G_IO_ERROR_FAILED,
			"The folder %s cannot be opened: %s.", rel_path, status == AXIS_STORAGE_OPEN_FAILED ?
			g_strerror(saved) : axis_storage_open_status_describe(status));
		return -1;
	}
	return fd;
}

/* The work area of the guard's volume, made when it is missing. */
static gint
work_area(
	AxisVolumeGuard  *guard,
	gboolean          create,
	GError          **error
){
	gint fd;

	if (create)
		return axis_volume_write_mkdir(guard, axis_volume_guard_get_fd(guard), AXIS_VOLUME_WORK_DIR, 0700, NULL, NULL,
			error);
	fd = openat(axis_volume_guard_get_fd(guard), AXIS_VOLUME_WORK_DIR, O_RDONLY | O_DIRECTORY | O_NOFOLLOW |
		O_CLOEXEC);
	if (fd < 0)
		g_set_error(error, G_IO_ERROR, g_io_error_from_errno(errno), "no work area: %s", g_strerror(errno));
	return fd;
}

/* A regular file at @name in @dir, open to read without following a link or
 * blocking, or -1. */
static gint
open_regular(
	gint         dir,
	const gchar *name,
	struct stat *st
){
	gint fd = openat(dir, name, O_RDONLY | O_NOFOLLOW | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
	gint flags;

	if (fd < 0)
		return -1;
	if (fstat(fd, st) != 0 || !S_ISREG(st->st_mode)) {
		close(fd);
		errno = EINVAL;
		return -1;
	}
	flags = fcntl(fd, F_GETFL);
	if (flags >= 0)
		(void)fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);
	return fd;
}

static void
close_fd(gint *fd)
{
	if (*fd >= 0)
		close(*fd);
	*fd = -1;
}

/* The bytes of each part of the stored path @stored, or %NULL. */
static gchar **
raw_parts(const gchar *stored)
{
	g_auto(GStrv) parts = g_strsplit(stored, "/", -1);
	guint n = g_strv_length(parts);
	gchar **raw = g_new0(gchar *, n + 1);
	guint i;

	for (i = 0; i < n; i++) {
		raw[i] = decoded(parts[i]);
		if (raw[i] == NULL || raw[i][0] == '\0') {
			g_strfreev(raw);
			return NULL;
		}
	}
	return raw;
}

/* The folder @parts[0] to @parts[@n - 1] (bytes) below @from, open: one at
 * a time, never through a link or onto another file system than @dev.  -1
 * with errno. */
static gint
open_raw_below(
	gint          from,
	gchar *const *parts,
	guint         n,
	guint64       dev
){
	gint dir = openat(from, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	guint i;

	for (i = 0; dir >= 0 && i < n; i++) {
		struct stat st;
		gint next = openat(dir, parts[i], O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_NOCTTY | O_CLOEXEC);
		gint err = errno;

		close(dir);
		dir = next;
		if (dir < 0) {
			errno = err;
			return -1;
		}
		if (fstat(dir, &st) != 0 || (guint64)st.st_dev != dev) {
			close(dir);
			errno = EXDEV;
			return -1;
		}
	}
	return dir;
}

/* Where the file @inode of @size bytes, moved out of its place @original
 * (stored, from the disk's top) or given a second name, is in the recycle
 * folder of the guard's disk: under its name or one with a number, as the
 * write layer names it (*@found, stored from the disk's top; %NULL when the
 * folder and every such name were looked at and none is it).  %FALSE when the
 * recycle folder cannot be looked at now: nothing is known. */
static gboolean
recycled_find(
	AxisVolumeGuard  *guard,
	const gchar      *original,
	gint64            inode,
	gint64            size,
	gchar           **found
){
	g_auto(GStrv) parts = raw_parts(original);
	g_auto(GStrv) where = NULL;
	const gchar *slash = strrchr(original, '/');
	gboolean looked;
	guint n;
	guint k;
	gint dir;

	*found = NULL;
	if (parts == NULL || (n = g_strv_length(parts)) == 0 || inode <= 0)
		return FALSE;
	where = g_new0(gchar *, n + 1);
	where[0] = g_strdup(AXIS_VOLUME_RECYCLE_DIR);
	for (k = 0; k + 1 < n; k++)
		where[k + 1] = g_strdup(parts[k]);
	dir = open_raw_below(axis_volume_guard_get_fd(guard), where, n, axis_volume_guard_get_dev(guard));
	looked = dir >= 0 || errno == ENOENT;
	for (k = 0; dir >= 0 && k < AXIS_VOLUME_RECYCLE_TRIES && *found == NULL; k++) {
		g_autofree gchar *candidate = axis_volume_write_recycle_candidate(parts[n - 1], k);
		struct stat st;

		if (fstatat(dir, candidate, &st, AT_SYMLINK_NOFOLLOW) == 0) {
			if (S_ISREG(st.st_mode) && (gint64)st.st_ino == inode && (gint64)st.st_size == size) {
				g_autoptr(GString) stored = g_string_new(AXIS_VOLUME_RECYCLE_DIR "/");

				if (slash != NULL)
					g_string_append_len(stored, original, slash - original + 1);
				axis_library_name_encode(stored, candidate, strlen(candidate));
				*found = g_string_free(g_steal_pointer(&stored), FALSE);
			}
		} else if (errno != ENOENT) {
			looked = FALSE;
		}
	}
	if (dir >= 0)
		close(dir);
	return looked || *found != NULL;
}

/* ── The inotify hint ───────────────────────────────────────────── */

G_LOCK_DEFINE_STATIC(notify);
static gint notify_fd = -1;
static guint notify_source;
static gint64 notify_woken_us;

static void
wake_thread(
	GTask        *task,
	gpointer      source,
	gpointer      data,
	GCancellable *cancellable
){
	(void)task;
	(void)source;
	(void)cancellable;
	axis_books_import_folder_wake(data);
}

/* (Counted as the pages' work is, so that axis_books_stop() waits for it.) */
static void
wake_finished(
	GObject      *source,
	GAsyncResult *result,
	gpointer      data
){
	AxisBooks *self = data;

	(void)source;
	(void)result;
	self->pending--;
	axis_books_unref(self);
}

static gboolean
on_notify(
	gint         fd,
	GIOCondition condition,
	gpointer     user_data
){
	AxisBooks *self = user_data;
	guint8 buffer[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
	gint64 now = g_get_monotonic_time();
	gboolean any = FALSE;

	(void)condition;
	while (read(fd, buffer, sizeof(buffer)) > 0)
		any = TRUE;
	/* A hint only, and at most one wake in ten seconds. */
	if (any && !self->stopping && now - notify_woken_us >= 10 * G_USEC_PER_SEC) {
		GTask *task = g_task_new(NULL, NULL, wake_finished, axis_books_ref(self));

		notify_woken_us = now;
		self->pending++;
		g_task_set_task_data(task, self, NULL);
		g_task_run_in_thread(task, wake_thread);
		g_object_unref(task);
	}
	return G_SOURCE_CONTINUE;
}

void
axis_books_import_folder_started(AxisBooks *self)
{
	gint fd;

	G_LOCK(notify);
	if (notify_fd < 0) {
		fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
		if (fd >= 0) {
			notify_fd = fd;
			notify_source = g_unix_fd_add(fd, G_IO_IN, on_notify, self);
		}
	}
	G_UNLOCK(notify);
	g_atomic_int_set(&self->import_folders, -1);
}

void
axis_books_import_folder_stopped(AxisBooks *self)
{
	(void)self;
	G_LOCK(notify);
	if (notify_source != 0)
		g_source_remove(notify_source);
	notify_source = 0;
	if (notify_fd >= 0)
		close(notify_fd);
	notify_fd = -1;
	G_UNLOCK(notify);
}

/* The top of an import folder is watched (a hint: the minute's look is what
 * decides). */
static void
notify_watch(gint top)
{
	g_autofree gchar *path = g_strdup_printf("/proc/self/fd/%d", top);

	G_LOCK(notify);
	if (notify_fd >= 0)
		(void)inotify_add_watch(notify_fd, path, IN_CLOSE_WRITE | IN_MOVED_TO | IN_CREATE | IN_ATTRIB | IN_ONLYDIR);
	G_UNLOCK(notify);
}

void
axis_books_import_folder_wake(AxisBooks *self)
{
	g_autoptr(GError) error = NULL;
	AxisJobSpec spec;
	AxisDbConn *conn = axis_db_pool_acquire(self->pool, &error);

	if (conn == NULL) {
		g_debug("books: the import folders' job was not woken: %s", error->message);
		return;
	}
	memset(&spec, 0, sizeof(spec));
	spec.kind = AXIS_BOOKS_IMPORT_FOLDER_KIND;
	spec.queue = AXIS_JOB_MAINTENANCE_QUEUE;
	/* The schedule's own key: one run queued or running at a time. */
	spec.dedupe_key = AXIS_JOB_SCHEDULE_DEDUPE_PREFIX AXIS_BOOKS_IMPORT_FOLDER_SCHEDULE;
	spec.max_attempts = 1;
	if (!axis_job_enqueue(conn, &spec, NULL, NULL, &error))
		g_debug("books: the import folders' job was not woken: %s", error->message);
	axis_db_pool_release(self->pool, conn);
}

/* ── The count, for the navigation ──────────────────────────────── */

gboolean
axis_books_import_folder_count(
	AxisBooks  *self,
	guint      *count,
	GError    **error
){
	g_autoptr(AxisDbResult) result = NULL;

	*count = 0;
	if (!axis_db_pool_exec(self->pool, "SELECT count(*) FROM library_root WHERE media_type = 'books'"
	        " AND mode = 'import'", 0, NULL, &result, error))
		return FALSE;
	*count = (guint)row_int(result, 0, 0);
	g_atomic_int_set(&self->import_folders, (gint)MIN(*count, (guint)G_MAXINT));
	return TRUE;
}

gboolean
axis_books_import_folder_listed(AxisBooks *self)
{
	/* Not known yet: listed, so that the page is never out of reach. */
	return g_atomic_int_get(&self->import_folders) != 0;
}

/* ── The look ───────────────────────────────────────────────────── */

static const gchar *
kind_of(const AxisImportWatchEntry *entry)
{
	switch (entry->kind) {
	case AXIS_IMPORT_WATCH_FILE:
		return named_format(entry->name) != AXIS_BOOK_FORMAT_NONE ? "book" : "archive";
	case AXIS_IMPORT_WATCH_LINK:
		return "link";
	case AXIS_IMPORT_WATCH_NOT_FILE:
		return "not_file";
	case AXIS_IMPORT_WATCH_TOO_LONG:
		return "too_long";
	case AXIS_IMPORT_WATCH_TOO_DEEP:
	default:
		return "too_deep";
	}
}

/* What the page says of a file passed by. */
static const gchar *
passed_text(const gchar *kind)
{
	if (strcmp(kind, "archive") == 0)
		return "An archive: Axis does not unpack archives. Unpack it here, and Axis takes the books in it.";
	if (strcmp(kind, "not_book") == 0)
		return "A .prc file that is not a Mobipocket book, but something else of a Palm handheld, such as a program: "
			"passed by.";
	if (strcmp(kind, "link") == 0)
		return "A symbolic link: Axis never follows a link, so the file it leads to is not read or moved.";
	if (strcmp(kind, "not_file") == 0)
		return "Neither a file nor a folder (a device, a socket or a pipe), or a folder on another file system: "
			"passed by.";
	if (strcmp(kind, "too_long") == 0)
		return "A folder that holds a name whose path within the import folder is too long for Axis to record "
			"(more than 4,096 bytes as Axis stores it; a name that is not UTF-8 takes four bytes for each of its "
			"own): Axis does not look at what has that name. Give it a shorter name, or move it up a level.";
	return "A folder more than four levels below the import folder: Axis does not look inside it. Move its files "
		"up a level or more.";
}

/* Latest rows of the paths of a look, by path. */
typedef struct
{
	gint64                 id;
	gchar                 *state;
	gchar                 *kind;
	AxisImportWatchValues  values;
} Latest;

static void
latest_free(Latest *latest)
{
	g_free(latest->state);
	g_free(latest->kind);
	g_free(latest);
}

static gboolean
is_final(const gchar *state)
{
	return strcmp(state, "done") == 0 || strcmp(state, "dismissed") == 0 || strcmp(state, "gone") == 0;
}

static gboolean
load_latest(
	Run          *run,
	const Folder *folder,
	GPtrArray    *entries,
	GHashTable   *latest,
	GError      **error
){
	g_autoptr(JsonArray) paths = json_array_new();
	g_autoptr(JsonNode) node = json_node_new(JSON_NODE_ARRAY);
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *root = int_text(folder->root_id);
	g_autofree gchar *json = NULL;
	const gchar *params[2];
	guint i;

	for (i = 0; i < entries->len; i++)
		json_array_add_string_element(paths, ((AxisImportWatchEntry *)g_ptr_array_index(entries, i))->path);
	json_node_set_array(node, paths);
	json = json_to_string(node, FALSE);
	params[0] = root;
	params[1] = json;
	if (!axis_db_conn_exec(run->conn, "SELECT DISTINCT ON (i.path) i.path, i.id, i.state, i.kind, i.dev, i.inode,"
	        " i.size_bytes, i.mtime_ns, i.ctime_ns FROM book_import_item i"
	        " JOIN jsonb_array_elements_text($2::jsonb) p(path) ON p.path = i.path"
	        " WHERE i.root_id = $1::bigint ORDER BY i.path, i.id DESC", 2, params, &result, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		Latest *l = g_new0(Latest, 1);

		l->id = row_int(result, i, 1);
		l->state = row_dup(result, i, 2);
		l->kind = row_dup(result, i, 3);
		l->values.dev = (guint64)row_int(result, i, 4);
		l->values.ino = (guint64)row_int(result, i, 5);
		l->values.size = (guint64)row_int(result, i, 6);
		l->values.mtime_ns = row_int(result, i, 7);
		l->values.ctime_ns = row_int(result, i, 8);
		g_hash_table_insert(latest, row_dup(result, i, 0), l);
	}
	return TRUE;
}

/* How many files wait for a person in the folder now (those listed past
 * the bound, not read, are not counted: they are what waits for room). */
static gboolean
count_waiting(
	Run          *run,
	const Folder *folder,
	gint64       *count,
	GError      **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *root = int_text(folder->root_id);
	const gchar *params[1];

	params[0] = root;
	if (!axis_db_conn_exec(run->conn, "SELECT count(*) FROM book_import_item WHERE root_id = $1::bigint"
	        " AND kind = 'book' AND state IN ('waiting', 'duplicate', 'refused')"
	        " AND reason IS DISTINCT FROM 'too_many'", 1, params, &result, error))
		return FALSE;
	*count = row_int(result, 0, 0);
	return TRUE;
}

/* One entry of a look: a new item, the same one seen again, or one whose
 * values changed. */
static gboolean
note_entry(
	Run                        *run,
	const Folder               *folder,
	const AxisImportWatchEntry *entry,
	Latest                     *latest,
	gint64                      pass,
	gint64                     *waiting,
	GArray                     *fresh,
	GError                    **error
){
	g_autofree gchar *root = int_text(folder->root_id);
	g_autofree gchar *volume = int_text(folder->volume_id);
	g_autofree gchar *dev = int_text((gint64)entry->values.dev);
	g_autofree gchar *ino = int_text((gint64)entry->values.ino);
	g_autofree gchar *size = int_text((gint64)entry->values.size);
	g_autofree gchar *mtime = int_text(entry->values.mtime_ns);
	g_autofree gchar *ctime = int_text(entry->values.ctime_ns);
	g_autofree gchar *pass_text = int_text(pass);
	g_autofree gchar *now = us_text(run->now);
	g_autofree gchar *id = NULL;
	const gchar *kind = kind_of(entry);
	AxisBookFormat format = named_format(entry->name);
	gboolean book = strcmp(kind, "book") == 0;
	/* (A .prc file that its first bytes showed to be no book.) */
	gboolean same_kind = latest != NULL && (strcmp(latest->kind, kind) == 0 || (book &&
		strcmp(latest->kind, "not_book") == 0));
	const gchar *state = book ? "settling" : "refused";
	const gchar *reason = book ? NULL : kind;
	const gchar *reason_text = book ? NULL : passed_text(kind);
	const gchar *params[14];
	g_autoptr(AxisDbResult) made = NULL;

	run->report->seen += entry->kind == AXIS_IMPORT_WATCH_FILE ? 1 : 0;
	/* A row held for its claimed file is no longer its path's: what is at
	 * the path now is a new item. */
	if (latest != NULL && strcmp(latest->state, "held") == 0)
		latest = NULL;
	if (latest != NULL && !is_final(latest->state)) {
		id = int_text(latest->id);
		params[0] = id;
		params[1] = pass_text;
		/* Being moved: the move decides. */
		if (strcmp(latest->state, "placing") == 0 || (same_kind &&
		    axis_import_watch_values_equal(&latest->values, &entry->values)))
			return axis_db_conn_exec(run->conn, "UPDATE book_import_item SET seen_pass = $2::bigint,"
				" looks_still = CASE WHEN state = 'settling' THEN least(looks_still + 1, 1000000) ELSE looks_still"
				" END WHERE id = $1::bigint", 2, params, NULL, error);
		/* It changed: it settles again (question: refused -> settling,
		 * waiting -> settling), or it is another kind of thing now. */
		params[2] = kind;
		params[3] = book ? axis_book_format_name(format) : NULL;
		params[4] = dev;
		params[5] = ino;
		params[6] = size;
		params[7] = mtime;
		params[8] = ctime;
		params[9] = now;
		params[10] = state;
		params[11] = reason;
		params[12] = reason_text;
		/* (Not a row a person settled meanwhile, nor one being moved: the
		 * next look sees to it.) */
		return axis_db_conn_exec(run->conn, "UPDATE book_import_item SET seen_pass = $2::bigint, kind = $3,"
			" format = $4, dev = $5::bigint, inode = $6::bigint, size_bytes = $7::bigint, mtime_ns = $8::bigint,"
			" ctime_ns = $9::bigint, still_since = to_timestamp($10::double precision), looks_still = 1,"
			" state = $11, reason = $12, reason_text = $13, sha256 = NULL, cut_at = NULL, said_title = NULL,"
			" said_authors = NULL, said_language = NULL, said_isbn = NULL, pages = NULL, contents = NULL,"
			" candidates = NULL, book_id = NULL,"
			" token = NULL, dest_dir = NULL, dest_name = NULL, dest_temp = NULL, step = NULL, tries = 0,"
			" next_try_at = NULL, waiting_since = NULL, copy_judged = false, updated_at = now() WHERE id = $1::bigint"
			" AND state NOT IN ('done', 'dismissed', 'gone', 'held', 'placing') AND claim_name IS NULL", 13, params,
			NULL, error);
	}
	/* Dismissed, and as it was: not looked at again. */
	if (latest != NULL && strcmp(latest->state, "dismissed") == 0 && same_kind &&
	    axis_import_watch_values_equal(&latest->values, &entry->values))
		return TRUE;
	/* Past the bound of the files that wait for a person: listed as waiting,
	 * not read. */
	if (book && *waiting >= AXIS_BOOKS_IMPORT_MAX_WAITING) {
		state = "waiting";
		reason = "too_many";
		reason_text = "1,000 files of the import folder wait for you already, so Axis listed this one without "
			"reading it. Dismiss or file some of them, and Axis reads it.";
	}
	if (!book || strcmp(state, "waiting") == 0)
		(*waiting) += book ? 1 : 0;
	params[0] = root;
	params[1] = volume;
	params[2] = entry->path;
	params[3] = kind;
	params[4] = book ? axis_book_format_name(format) : NULL;
	params[5] = dev;
	params[6] = ino;
	params[7] = size;
	params[8] = mtime;
	params[9] = ctime;
	params[10] = now;
	params[11] = pass_text;
	params[12] = state;
	params[13] = reason;
	if (!axis_db_conn_exec(run->conn, "INSERT INTO book_import_item (root_id, volume_id, path, kind, format, dev,"
	        " inode, size_bytes, mtime_ns, ctime_ns, still_since, seen_pass, state, reason, waiting_since)"
	        " VALUES ($1::bigint, $2::bigint, $3, $4, $5, $6::bigint, $7::bigint, $8::bigint, $9::bigint, $10::bigint,"
	        " to_timestamp($11::double precision), $12::bigint, $13, $14, CASE WHEN $13 = 'settling' THEN NULL"
	        " ELSE now() END) RETURNING id", 14, params, &made, error))
		return FALSE;
	if (book && axis_db_result_get_n_rows(made) == 1) {
		gint64 made_id = row_int(made, 0, 0);

		g_array_append_val(fresh, made_id);
	}
	if (reason_text == NULL)
		return TRUE;
	params[0] = root;
	params[1] = entry->path;
	params[2] = reason_text;
	return axis_db_conn_exec(run->conn, "UPDATE book_import_item SET reason_text = $3 WHERE root_id = $1::bigint"
		" AND path = $2 AND state NOT IN ('done', 'dismissed', 'gone', 'held')", 3, params, NULL, error);
}

/* One look at the folder, from where the last one stopped.  *@empty: the
 * folders below the top that it found holding nothing (the watch's
 * entries). */
static gboolean
look(
	Run         *run,
	Folder      *folder,
	gint         top,
	GPtrArray  **empty,
	GError     **error
){
	g_autoptr(GHashTable) latest = g_hash_table_new_full(g_str_hash, g_str_equal, g_free,
		(GDestroyNotify)latest_free);
	g_autofree gchar *root = int_text(folder->root_id);
	g_autofree gchar *pass_text = NULL;
	g_autofree gchar *others = NULL;
	g_autofree gchar *problem = NULL;
	g_autoptr(GArray) fresh = g_array_new(FALSE, FALSE, sizeof(gint64));
	AxisImportWatchResult result;
	AxisImportWatchLook how;
	gboolean starts = folder->cursor[0] == '\0';
	gint64 pass = starts ? folder->pass + 1 : folder->pass;
	gboolean clean;
	gint64 waiting = 0;
	guint failed = 0;
	const gchar *params[6];
	guint i;

	memset(&how, 0, sizeof(how));
	how.cursor = folder->cursor;
	how.wanted = wanted;
	if (!axis_import_watch_look(top, &how, &result, error))
		return FALSE;
	clean = (starts || folder->pass_clean) && result.clean;
	if (!count_waiting(run, folder, &waiting, error) ||
	    !load_latest(run, folder, result.entries, latest, error)) {
		axis_import_watch_result_clear(&result);
		return FALSE;
	}
	/* One entry that cannot be recorded is passed by, said on the folder's
	 * card and in the log, and the look goes on with the rest; the pass
	 * then concludes nothing of what it did not see. */
	for (i = 0; i < result.entries->len; i++) {
		const AxisImportWatchEntry *entry = g_ptr_array_index(result.entries, i);
		g_autoptr(GError) local = NULL;

		if (!note_entry(run, folder, entry, g_hash_table_lookup(latest, entry->path), pass, &waiting, fresh,
		        &local)) {
			g_autofree gchar *shown = shown_path(entry->path);

			g_warning("books: the entry %s of the import folder %s was not recorded: %s", shown, folder->name,
				local->message);
			if (failed++ == 0)
				problem = g_strdup_printf("Axis could not record %s in this folder (%s), and passed it by.", shown,
					local->message);
			clean = FALSE;
		}
	}
	if (failed > 1) {
		g_autofree gchar *more = g_strdup_printf("%s It could not record %u other entries either; the log names "
			"them.", problem, failed - 1);

		g_free(problem);
		problem = g_steal_pointer(&more);
	}
	run->report->failed += failed;
	/* The new files of a look that found more than three: one notice for
	 * those of them that wait for a person, by the first one's id. */
	if (fresh->len > AXIS_BOOKS_IMPORT_NOTICES_ALONE) {
		g_autoptr(GString) ids = g_string_new("{");
		g_autofree gchar *group = int_text(g_array_index(fresh, gint64, 0));
		const gchar *group_params[2];

		for (i = 0; i < fresh->len; i++)
			g_string_append_printf(ids, "%s%" G_GINT64_FORMAT, i == 0 ? "" : ",", g_array_index(fresh, gint64, i));
		g_string_append_c(ids, '}');
		group_params[0] = group;
		group_params[1] = ids->str;
		if (!axis_db_conn_exec(run->conn, "UPDATE book_import_item SET notice_group = $1::bigint"
		        " WHERE id = ANY ($2::bigint[])", 2, group_params, NULL, error)) {
			axis_import_watch_result_clear(&result);
			return FALSE;
		}
	}
	pass_text = int_text(pass);
	others = int_text((starts ? 0 : (gint64)folder->others) + result.others);
	if (problem == NULL)
		problem = g_strdup(result.problem);
	else if (result.problem != NULL) {
		g_autofree gchar *both = g_strdup_printf("%s %s", result.problem, problem);

		g_free(problem);
		problem = g_steal_pointer(&both);
	}
	params[0] = root;
	params[1] = result.reached_end ? "" : result.cursor;
	params[2] = pass_text;
	params[3] = clean ? "true" : "false";
	params[4] = others;
	params[5] = problem;
	/* A pass that read every folder: what it did not see is gone.  (A folder
	 * that cannot be read concludes nothing.)  A file being moved, whose
	 * claimed name is in the work area, or whose copy is held in a Books folder
	 * is the move's.  A file that waited for a person and that a person took
	 * away: its folder is seen to as a filed file's is, with Clean up after
	 * filing on. */
	if (result.reached_end && clean &&
	    !axis_db_conn_exec(run->conn, "UPDATE book_import_item SET state = 'gone', finished_at = now(),"
	        " tidy = ($3::boolean AND state IN ('waiting', 'duplicate', 'refused') AND kind IN ('book', 'archive')),"
	        " updated_at = now() WHERE root_id = $1::bigint AND state NOT IN ('done', 'dismissed', 'gone', 'placing')"
	        " AND claim_name IS NULL AND NOT (state = 'held' AND dest_temp IS NOT NULL) AND seen_pass < $2::bigint", 3,
	        (const gchar *[]){ root, pass_text, folder->cleanup ? "true" : "false" }, NULL, error)) {
		axis_import_watch_result_clear(&result);
		return FALSE;
	}
	if (!axis_db_conn_exec(run->conn, "UPDATE book_import_folder SET look_cursor = $2, look_pass = $3::bigint,"
	        " pass_clean = $4::boolean, others = $5::integer, look_problem = left($6, 1000), looked_at = now(),"
	        " updated_at = now() WHERE root_id = $1::bigint", 6, params, NULL, error)) {
		axis_import_watch_result_clear(&result);
		return FALSE;
	}
	g_free(folder->cursor);
	folder->cursor = g_strdup(params[1]);
	folder->pass = pass;
	folder->pass_clean = clean;
	*empty = g_steal_pointer(&result.empty);
	axis_import_watch_result_clear(&result);
	return TRUE;
}

/* ── The checks ─────────────────────────────────────────────────── */

/* Why a file is refused that has blank parts, with what is wrong with it. */
#define BLANK_PARTS "Parts of this file are blank, as in a download that did not finish: get it again. Axis does not file " \
	"it: %s."

/* What helps a person to tell which book the file open at @fd is, as the row
 * keeps it: its length (%NULL when it is not known) and the first entries of
 * its contents, a JSON array, empty when it has none that Axis reads. */
static void
inside_of(
	AxisBookFormat   format,
	gint             fd,
	guint64          size,
	gchar          **pages,
	gchar          **contents
){
	g_autoptr(AxisBookFileInside) inside = axis_book_file_inside_fd(format, fd, size);
	g_autoptr(JsonArray) list = json_array_new();
	g_autoptr(JsonNode) node = json_node_new(JSON_NODE_ARRAY);
	guint i;

	for (i = 0; i < inside->contents->len; i++)
		json_array_add_string_element(list, g_ptr_array_index(inside->contents, i));
	json_node_set_array(node, list);
	*pages = inside->pages > 0 ? int_text(inside->pages) : NULL;
	*contents = json_to_string(node, FALSE);
}

/* The same for a file that was read by a version of Axis that did not look
 * for them, before its book is looked for again: only while it is the file
 * that was read.  One that cannot be looked at now goes without. */
static gboolean
look_inside(
	Run         *run,
	gint         top,
	const Item  *item,
	GError     **error
){
	g_autofree gchar *id = int_text(item->id);
	g_autofree gchar *name = NULL;
	g_autofree gchar *pages = NULL;
	g_autofree gchar *contents = NULL;
	AxisImportWatchValues values;
	struct stat st;
	const gchar *params[3];
	gint dir = -1;
	gint fd = axis_import_watch_open(top, item->path, &dir, &name, &st, NULL);
	gboolean same = FALSE;

	if (fd >= 0) {
		inside_of(item->format, fd, (guint64)st.st_size, &pages, &contents);
		/* (Its values after the look: it is the file that was read, and was
		 * so all the while.) */
		if (fstat(fd, &st) == 0) {
			axis_import_watch_values_of(&st, &values);
			same = axis_import_watch_values_equal(&values, &item->values);
		}
		close(fd);
	}
	close_fd(&dir);
	if (!same)
		return TRUE;
	params[0] = id;
	params[1] = pages;
	params[2] = contents;
	return axis_db_conn_exec(run->conn, "UPDATE book_import_item SET pages = $2::integer, contents = $3::jsonb,"
		" updated_at = now() WHERE id = $1::bigint AND state = 'identifying' AND contents IS NULL", 3, params, NULL,
		error);
}

/* A .prc file that is no book is passed by, as an archive is, until it
 * changes. */
static gboolean
item_not_book(
	Run         *run,
	const Item  *item,
	GError     **error
){
	g_autofree gchar *id = int_text(item->id);
	const gchar *params[2];

	params[0] = id;
	params[1] = passed_text("not_book");
	return axis_db_conn_exec(run->conn, "UPDATE book_import_item SET kind = 'not_book', format = NULL,"
		" state = 'refused', reason = 'not_book', reason_text = $2, waiting_since = coalesce(waiting_since, now()),"
		" updated_at = now() WHERE id = $1::bigint AND state IN ('settling', 'checking') AND claim_name IS NULL", 2,
		params, NULL, error);
}

/* Checks a settled file (rules 2 to 5 and the checks of a download) and
 * records what it says, or refuses it. */
static gboolean
check(
	Run          *run,
	const Folder *folder,
	gint          top,
	Item         *item,
	GError      **error
){
	g_autoptr(GError) local = NULL;
	g_autoptr(AxisBookFile) book = NULL;
	g_autofree gchar *name = NULL;
	g_autofree gchar *sha = NULL;
	g_autofree gchar *id = int_text(item->id);
	g_autofree gchar *pages = NULL;
	g_autofree gchar *contents = NULL;
	g_autoptr(AxisDbResult) marked = NULL;
	AxisImportWatchValues values;
	AxisImportWatchValues after;
	AxisBookFileStored said;
	AxisBookFormat format;
	struct stat st;
	gint dir = -1;
	gint fd;
	const gchar *params[9];
	gboolean blank = FALSE;
	gboolean ok;

	fd = axis_import_watch_open(top, item->path, &dir, &name, &st, &local);
	if (fd < 0) {
		close_fd(&dir);
		/* Not a regular file at its name now: passed by.  Not there: the
		 * pass decides that it is gone. */
		if (g_error_matches(local, G_IO_ERROR, G_IO_ERROR_NOT_REGULAR_FILE))
			return item_stop(run, item, "refused", "not_file", passed_text("not_file"), error);
		return TRUE;
	}
	axis_import_watch_values_of(&st, &values);
	if (!axis_import_watch_values_equal(&values, &item->values)) {
		close(fd);
		close_fd(&dir);
		return item_resettle(run, item, &values, error);
	}
	/* Rule 2: not being written, where the kernel can say. */
	run->lease_asked = TRUE;
	switch (axis_import_watch_lease(fd)) {
	case AXIS_IMPORT_WATCH_LEASE_WRITING:
		close(fd);
		close_fd(&dir);
		return item_resettle(run, item, &values, error);
	case AXIS_IMPORT_WATCH_LEASE_UNKNOWN:
		run->lease_unknown = TRUE;
		break;
	case AXIS_IMPORT_WATCH_LEASE_FREE:
	default:
		break;
	}
	format = named_format(name);
	/* (Before its size and its format are judged: what is no book is not
	 * refused as one.) */
	if (axis_book_file_name_is_prc(name, strlen(name))) {
		gint mobi = axis_book_file_prc_is_mobi_fd(fd);

		if (mobi <= 0) {
			close(fd);
			close_fd(&dir);
			return mobi == 0 ? item_not_book(run, item, error) : item_resettle(run, item, NULL, error);
		}
	}
	if (values.size < AXIS_BOOKS_IMPORT_MIN_BYTES) {
		close(fd);
		close_fd(&dir);
		return item_stop(run, item, "refused", "too_small", "The file is smaller than 10 KiB, too small to be a book: "
			"Axis does not file it.", error);
	}
	if (folder->max_bytes > 0 && values.size > (guint64)folder->max_bytes) {
		g_autofree gchar *limit = size_text((guint64)folder->max_bytes);
		g_autofree gchar *text = g_strdup_printf("The file is larger than the format profile %s takes (%s): Axis "
			"does not file it.", folder->profile_name, limit);

		close(fd);
		close_fd(&dir);
		return item_stop(run, item, "refused", "too_large", text, error);
	}
	if (!profile_takes(folder, format)) {
		g_autofree gchar *taken = formats_text(folder);
		g_autofree gchar *text = g_strdup_printf("The format profile %s does not take %s files; it takes %s. Axis "
			"does not file it.", folder->profile_name, axis_book_format_label(format), taken);

		close(fd);
		close_fd(&dir);
		return item_stop(run, item, "refused", "format_not_taken", text, error);
	}
	/* Rule 4: read through one descriptor, its values taken again after. */
	book = axis_book_file_read_fd(format, fd, values.size);
	sha = axis_import_watch_checksum(fd, values.size);
	if (book->state == AXIS_BOOK_FILE_OK)
		inside_of(format, fd, values.size, &pages, &contents);
	/* (Where it is refused: a file found cut short is looked at once more
	 * before it is.) */
	else if (book->state == AXIS_BOOK_FILE_NOT_FORMAT || (book->state == AXIS_BOOK_FILE_UNREADABLE && item->cut_at != 0))
		blank = axis_book_file_blank_fd(fd, values.size);
	(void)hook("read", item->id);
	ok = fstat(fd, &st) == 0;
	close(fd);
	close_fd(&dir);
	if (ok)
		axis_import_watch_values_of(&st, &after);
	if (!ok || sha == NULL || !axis_import_watch_values_equal(&after, &values))
		return item_resettle(run, item, ok ? &after : NULL, error);
	switch (book->state) {
	case AXIS_BOOK_FILE_LOCKED: {
		g_autofree gchar *text = g_strdup_printf("The file is locked by DRM (%s). Axis does not remove DRM, and does "
			"not file a locked book.", book->problem);

		return item_stop(run, item, "refused", "locked", text, error);
	}
	case AXIS_BOOK_FILE_NOT_FORMAT: {
		g_autofree gchar *text = blank ? g_strdup_printf(BLANK_PARTS, book->problem) : g_strdup_printf("The file is not "
			"what its name says (%s): %s. Axis does not file it.", axis_book_format_label(format), book->problem);

		return item_stop(run, item, "refused", "not_format", text, error);
	}
	case AXIS_BOOK_FILE_UNREADABLE: {
		g_autofree gchar *now = us_text(run->now);
		g_autofree gchar *span = NULL;
		g_autofree gchar *text = NULL;

		/* Rule 5: cut short, perhaps still being written: looked at again
		 * after the settle time; the same then, it is broken. */
		if (item->cut_at == 0) {
			params[0] = id;
			params[1] = now;
			return axis_db_conn_exec(run->conn, "UPDATE book_import_item SET state = 'settling',"
				" cut_at = to_timestamp($2::double precision), updated_at = now() WHERE id = $1::bigint", 2, params,
				NULL, error);
		}
		span = span_text(run->settle_us / G_USEC_PER_SEC);
		text = blank ? g_strdup_printf(BLANK_PARTS, book->problem) : g_strdup_printf("Axis cannot read the file within "
			"its bounds (%s), and it stayed as it is for %s after that: it is broken, or was cut short. Axis does not "
			"file it.", book->problem, span);
		return item_stop(run, item, "refused", "broken", text, error);
	}
	case AXIS_BOOK_FILE_OK:
	default:
		break;
	}
	axis_book_file_stored(book, &said);
	params[0] = id;
	params[1] = sha;
	params[2] = said.title;
	params[3] = said.authors;
	params[4] = said.language;
	params[5] = said.isbn;
	params[6] = axis_book_format_name(format);
	params[7] = pages;
	params[8] = contents;
	/* (Not a row a person settled meanwhile.) */
	ok = axis_db_conn_exec(run->conn, "UPDATE book_import_item SET state = 'identifying', sha256 = $2,"
		" said_title = $3, said_authors = $4, said_language = $5, said_isbn = $6, format = $7, pages = $8::integer,"
		" contents = $9::jsonb, cut_at = NULL,"
		" reason = NULL, reason_text = NULL, tries = 0, next_try_at = NULL, updated_at = now() WHERE id = $1::bigint"
		" AND state IN ('settling', 'checking') RETURNING id", 9, params, &marked, error);
	if (ok && axis_db_result_get_n_rows(marked) == 1) {
		g_free(item->sha256);
		item->sha256 = g_strdup(sha);
		g_free(item->said_title);
		item->said_title = g_strdup(said.title);
		g_free(item->said_authors);
		item->said_authors = g_strdup(said.authors);
		g_free(item->said_language);
		item->said_language = g_strdup(said.language);
		g_free(item->said_isbn);
		item->said_isbn = g_strdup(said.isbn);
		item->format = format;
		g_free(item->state);
		item->state = g_strdup("identifying");
	}
	axis_book_file_stored_clear(&said);
	return ok;
}

/* ── Identification ─────────────────────────────────────────────── */

/* "The Saltmere Ledger by Ann Example", for a candidate. */
static gchar *
label_of(
	Run     *run,
	gint64   title_id
){
	g_autoptr(GError) local = NULL;
	gchar *label = axis_books_label_of(run->conn, title_id, &local);

	return label != NULL ? label : g_strdup("a work");
}

/* "\"Lantern Hours\" by Ann Example": what the file says it is. */
static gchar *
said_label(const Item *item)
{
	return axis_books_said_label(item->said_title, item->said_authors);
}

/* Finds the work of the file (the shared matcher, axis-books-match.c). */
static gboolean
identify_work(
	Run                        *run,
	const AxisMetaProviderInfo *provider,
	const Item                 *item,
	gint64                     *title_id,
	GArray                     *fit,
	AxisBooksFound             *found,
	gchar                     **problem,
	GError                    **error
){
	AxisBooksMatchHow how = AXIS_BOOKS_BY_NONE;
	AxisBooksSaid said;

	memset(&said, 0, sizeof(said));
	said.title = item->said_title;
	said.authors = item->said_authors;
	said.isbn = item->said_isbn;
	said.path = item->path;
	said.use_folders = TRUE;
	return axis_books_match_full(run->self, run->conn, provider, &said, title_id, fit, found, &how, problem, error);
}

/* The provider did not answer, or its answer could not be read, or was
 * read with books left out of which none fits: tried again on a back-off
 * (5 minutes, 15, an hour, then every 6 hours), never matched by a guess. */
static gboolean
back_off(
	Run          *run,
	const Item   *item,
	const gchar  *why,
	GError      **error
){
	static const gint64 delays[] = { 300, 900, 3600, 21600 };
	g_autofree gchar *id = int_text(item->id);
	g_autofree gchar *next = us_text(run->now + delays[MIN((guint)item->tries, G_N_ELEMENTS(delays) - 1)] *
		G_USEC_PER_SEC);
	g_autofree gchar *now = us_text(run->now);
	const gchar *params[4];

	params[0] = id;
	params[1] = next;
	params[2] = why;
	params[3] = now;
	return axis_db_conn_exec(run->conn, "UPDATE book_import_item SET tries = least(tries + 1, 1000000),"
		" next_try_at = to_timestamp($2::double precision), reason = 'provider', reason_text = $3,"
		" waiting_since = coalesce(waiting_since, to_timestamp($4::double precision)), updated_at = now()"
		" WHERE id = $1::bigint AND state = 'identifying' AND book_id IS NULL", 4, params, NULL, error);
}

/* The book of @title_id: Books' own, or added into the folder's
 * destination with its profile, monitored, in one transaction with the
 * item (a restart never adds it twice), and only while the item is in
 * @state (a person's Dismiss meanwhile: no book, and item->book_id 0).
 * @own: the transaction is this function's; else the caller's, which holds
 * the item locked (and fetched the title's record before it began). */
static gboolean
book_of_work(
	Run          *run,
	const Folder *folder,
	Item         *item,
	gint64        title_id,
	gboolean      add,
	const gchar  *user,
	const gchar  *state,
	gboolean      own,
	gboolean     *not_added,
	GError      **error
){
	g_autofree gchar *title = int_text(title_id);
	g_autofree gchar *id = int_text(item->id);
	g_autofree gchar *profile = int_text(folder->profile_id);
	g_autofree gchar *dest = int_text(folder->dest_root_id);
	g_autofree gchar *label = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *shown = NULL;
	g_autofree gchar *book = NULL;
	g_autoptr(AxisDbResult) kind = NULL;
	g_autoptr(AxisDbResult) existing = NULL;
	g_autoptr(AxisDbResult) made = NULL;
	g_autoptr(AxisDbResult) marked = NULL;
	g_autoptr(GError) local = NULL;
	AxisMetaTitleAnswer answer;
	const gchar *params[5];
	gboolean added = FALSE;
	gboolean ok;

	*not_added = FALSE;
	params[0] = title;
	/* A film or a series is no book, whichever way its id comes (a person's
	 * Choose too): as the add form refuses it. */
	if (!axis_db_conn_exec(run->conn, "SELECT 1 FROM meta_title WHERE id = $1::bigint AND kind = 'book'", 1, params, &kind,
	        error))
		return FALSE;
	if (axis_db_result_get_n_rows(kind) == 0)
		return invalid(error, "that title is not a book");
	if (!axis_db_conn_exec(run->conn, "SELECT id FROM book WHERE title_id = $1::bigint", 1, params, &existing, error))
		return FALSE;
	if (axis_db_result_get_n_rows(existing) == 0) {
		/* Added once for an item: a book it added that a person removed
		 * since is not added again. */
		if (!add || item->added_book || folder->dest_root_id <= 0) {
			*not_added = TRUE;
			return TRUE;
		}
		/* Its whole record (its people and editions), when the provider
		 * answers in time; what is stored is enough when it does not. */
		if (own) {
			memset(&answer, 0, sizeof(answer));
			if (axis_meta_get_title(run->self->meta, title_id, AXIS_BOOKS_META_WAIT_MS, &answer, &local))
				axis_meta_title_answer_clear(&answer);
			else if (g_error_matches(local, AXIS_META_ERROR, AXIS_META_ERROR_NOT_FOUND))
				return invalid(error, "there is no such title");
		}
	}
	if (own && !axis_db_conn_begin(run->conn, error))
		return FALSE;
	ok = TRUE;
	if (axis_db_result_get_n_rows(existing) == 0) {
		params[0] = title;
		params[1] = profile;
		params[2] = dest;
		params[3] = user;
		ok = axis_db_conn_exec(run->conn, "INSERT INTO book (title_id, profile_id, root_id, monitored, added_how,"
			" added_by) VALUES ($1::bigint, $2::bigint, $3::bigint, true, 'import_folder', $4)"
			" ON CONFLICT (title_id) DO NOTHING RETURNING id", 4, params, &made, error);
		/* Added meanwhile, another way: that book. */
		if (ok && axis_db_result_get_n_rows(made) == 0) {
			g_clear_pointer(&existing, axis_db_result_free);
			params[0] = title;
			ok = axis_db_conn_exec(run->conn, "SELECT id FROM book WHERE title_id = $1::bigint", 1, params, &existing,
				error);
			if (ok && axis_db_result_get_n_rows(existing) == 0)
				ok = invalid(error, "Axis could not add that book.");
		} else if (ok) {
			added = TRUE;
		}
	}
	if (ok) {
		item->book_id = added ? row_int(made, 0, 0) : row_int(existing, 0, 0);
		book = int_text(item->book_id);
	}
	if (ok && added) {
		label = axis_books_label_of(run->conn, title_id, error);
		ok = label != NULL;
		if (ok) {
			shown = shown_path(item->path);
			text = g_strdup_printf("Added by the import folder %s, for the file %s; monitored.", folder->name, shown);
			ok = axis_books_store_event(run->conn, item->book_id, title_id, label, "added", text, user, 0, 0, error);
		}
		/* Its files identification found on disk are its too (stage 3). */
		if (ok) {
			guint linked = 0;

			ok = axis_books_link_identified(run->conn, item->book_id, title_id, &linked, error);
		}
		/* A book folder of a Calibre library that Axis could not match may
		 * be this one: matched again by the next read's run. */
		if (ok) {
			g_autoptr(GArray) ids = g_array_new(FALSE, FALSE, sizeof(gint64));

			g_array_append_val(ids, title_id);
			ok = axis_books_calibre_recheck(run->conn, ids, error);
		}
	}
	if (ok) {
		params[0] = id;
		params[1] = book;
		params[2] = added ? "true" : "false";
		params[3] = state;
		/* A run's own find never replaces a book a person chose while it
		 * looked (the row's book is set); a person's choice replaces any. */
		params[4] = own ? "false" : "true";
		ok = axis_db_conn_exec(run->conn, "UPDATE book_import_item SET book_id = $2::bigint,"
			" added_book = added_book OR $3::boolean, candidates = NULL, updated_at = now() WHERE id = $1::bigint"
			" AND state = $4 AND ($5::boolean OR book_id IS NULL) RETURNING id", 5, params, &marked, error);
	}
	if (ok && axis_db_result_get_n_rows(marked) == 0) {
		/* A person settled the item meanwhile: nothing of this stays. */
		if (own) {
			axis_db_conn_rollback(run->conn, NULL);
			item->book_id = 0;
			return TRUE;
		}
		ok = invalid(error, "That file no longer waits in an import folder.");
	}
	if (ok && own)
		ok = axis_db_conn_commit(run->conn, error);
	if (!ok) {
		if (own)
			axis_db_conn_rollback(run->conn, NULL);
		item->book_id = 0;
		return FALSE;
	}
	item->added_book = item->added_book || added;
	return TRUE;
}

/* The works a person chooses among, recorded on the item (at most ten). */
static gboolean
set_candidates(
	Run           *run,
	const Item    *item,
	const GArray  *fit,
	GError       **error
){
	g_autoptr(JsonArray) list = json_array_new();
	g_autoptr(JsonNode) node = json_node_new(JSON_NODE_ARRAY);
	g_autofree gchar *json = NULL;
	g_autofree gchar *id = int_text(item->id);
	const gchar *params[2];
	guint i;

	for (i = 0; i < fit->len && i < 10; i++) {
		JsonObject *o = json_object_new();
		g_autofree gchar *label = label_of(run, g_array_index(fit, gint64, i));

		json_object_set_int_member(o, "t", g_array_index(fit, gint64, i));
		json_object_set_string_member(o, "l", label);
		json_array_add_object_element(list, o);
	}
	json_node_set_array(node, list);
	json = json_to_string(node, FALSE);
	params[0] = id;
	params[1] = fit->len > 0 ? json : NULL;
	return axis_db_conn_exec(run->conn, "UPDATE book_import_item SET candidates = $2::jsonb WHERE id = $1::bigint"
		" AND book_id IS NULL", 2, params, NULL, error);
}

static gboolean
identify(
	Run          *run,
	const Folder *folder,
	Item         *item,
	GError      **error
){
	const AxisMetaProviderInfo *provider = axis_books_provider(run->self);
	g_autoptr(GArray) fit = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autofree gchar *said = NULL;
	g_autofree gchar *problem = NULL;
	gint64 title_id = 0;
	gboolean not_added = FALSE;
	AxisBooksFound found;

	if (item->said_isbn == NULL && item->said_title == NULL && !axis_books_path_names_book(item->path, item->said_authors))
		return item_stop_unchosen(run, item, "waiting", "no_book", "The file gives no ISBN and no title, and its name "
			"and its folders do not name its book: choose its book.", error);
	if (!hook("identify", item->id))
		return TRUE;
	if (provider == NULL)
		return back_off(run, item, "No books provider can be asked now; Axis tries again later.", error);
	if (!identify_work(run, provider, item, &title_id, fit, &found, &problem, error))
		return FALSE;
	switch (found) {
	case AXIS_BOOKS_FOUND_NO_ANSWER: {
		/* An answer that could not be read, or that left books out, is told
		 * from none, on the same back-off. */
		g_autofree gchar *short_why = problem != NULL ? axis_library_text_clean(problem, 400) : NULL;
		g_autofree gchar *why = short_why != NULL ? g_strdup_printf("%s; Axis tries again later.", short_why) :
			g_strdup_printf("%s did not answer; Axis tries again later.", provider->label);

		return back_off(run, item, why, error);
	}
	case AXIS_BOOKS_FOUND_NONE:
		return item_stop_unchosen(run, item, "waiting", "no_book", "Axis found no book that this file's ISBN, title and "
			"authors fit, or its folders' names: choose its book.", error);
	case AXIS_BOOKS_FOUND_SEVERAL:
		return set_candidates(run, item, fit, error) &&
			item_stop_unchosen(run, item, "waiting", "several", fit->len == 1 ? "The one book that fits this file is "
				"another form of it (a comic, a play or a guide): choose the book it is." :
				"More than one book fits this file: choose the one it is.", error);
	case AXIS_BOOKS_FOUND_NEAR:
		return set_candidates(run, item, fit, error) &&
			item_stop_unchosen(run, item, "waiting", "several", fit->len == 1 ? "No book is exactly what this file "
				"says it is, but the one offered comes close. Choose it if it is the book." : "No book is exactly what "
				"this file says it is, and those offered come close: choose the one it is.", error);
	case AXIS_BOOKS_FOUND_ISBN_DIFFERS:
		/* (Which book it is the ISBN of, and what the others are offered for,
		 * the page says beside each.) */
		return set_candidates(run, item, fit, error) && item_stop_unchosen(run, item, "waiting", "isbn_differs",
			"The file's ISBN is that of another book than the file says it is, so Axis does not trust the ISBN: choose "
			"the book it is.", error);
	case AXIS_BOOKS_FOUND_FOLDER_DIFFERS: {
		g_autofree gchar *dir_author = NULL;
		g_autofree gchar *dir_title = NULL;
		g_autofree gchar *says = said_label(item);
		g_autofree gchar *text = NULL;

		axis_books_folder_names(item->path, &dir_author, &dir_title);
		if (item->said_title == NULL && item->said_isbn == NULL)
			text = g_strdup_printf("The file gives no title of its own, and its name says that it is something else "
				"than \"%s\" by %s, which its folders name (a map, errata or a guide, say): Axis does not file it by "
				"its folders' names. Choose its book if it is that one, or delete or dismiss it.", dir_title,
				dir_author);
		else
			text = g_strdup_printf("The file says it is %s, which Axis did not find, and its folders name \"%s\" by "
				"%s: Axis does not file it by its folders' names. Choose its book.", says, dir_title, dir_author);
		return set_candidates(run, item, fit, error) && item_stop_unchosen(run, item, "waiting", "folder_differs", text,
			error);
	}
	case AXIS_BOOKS_FOUND_ONE:
	default:
		break;
	}
	if (!book_of_work(run, folder, item, title_id, folder->add_books, NULL, "identifying", TRUE, &not_added, error))
		return FALSE;
	if (!not_added && item->book_id <= 0)
		return TRUE;	/* a person settled it meanwhile */
	if (not_added) {
		g_autofree gchar *label = label_of(run, title_id);
		g_autofree gchar *text = NULL;
		g_autoptr(JsonArray) list = json_array_new();
		g_autoptr(JsonNode) node = json_node_new(JSON_NODE_ARRAY);
		g_autofree gchar *json = NULL;
		g_autofree gchar *id = int_text(item->id);
		JsonObject *o = json_object_new();
		const gchar *params[2];

		json_object_set_int_member(o, "t", title_id);
		json_object_set_string_member(o, "l", label);
		json_array_add_object_element(list, o);
		json_node_set_array(node, list);
		json = json_to_string(node, FALSE);
		if (item->added_book)
			text = g_strdup_printf("The file is %s, which this folder added to Books once and which was removed "
				"since: Axis does not add it again by itself. Choose the book to add it again, or dismiss the file.",
				label);
		else if (folder->dest_root_id <= 0)
			text = g_strdup_printf("The file is %s, which Books does not have, and this import folder has no "
				"folder to file books into yet: choose one above.", label);
		else
			text = g_strdup_printf("The file is %s, which Books does not have, and this import folder does not "
				"add books: choose the book to add it and file the file.", label);
		params[0] = id;
		params[1] = json;
		return axis_db_conn_exec(run->conn, "UPDATE book_import_item SET candidates = $2::jsonb WHERE id = $1::bigint"
			" AND book_id IS NULL", 2, params, NULL, error) && item_stop_unchosen(run, item, "waiting", "not_added", text, error);
	}
	(void)said;
	return TRUE;
}

/* ── Force import: the files that are replaced ──────────────────── */

/*
 * (The owner, 2026-12-22, of a better format than the book's file: "it
 * should say try import or force import if it's a force".)  Axis never
 * replaces a book's file by itself.  A person can have it done for one second
 * copy, in place of the files of its book that the page showed
 * (axis_books_import_item_force()).  Their word is the rows of
 * book_import_replace, one for each of those files; the table's trigger ends
 * it with whatever stops the item (book_import_item_word), and it is judged
 * again right before anything of the book is touched: the book's files are
 * the ones shown, in the library's index and on their disks.
 *
 * What holds at every moment, a stop of the daemon or of the machine
 * included: the old file is at its place, or the new one is.  No old file is
 * ever unlinked; each goes to the recycle folder of its own disk, and the
 * row that says so is committed before it goes there.
 *
 * A. An old file of another name than the new one gets (an EPUB in place of
 *    a MOBI, or a file in another folder or on another disk):
 *
 *     1. The new file is moved to its place and recorded as any other
 *        (place()), in one transaction that holds the book.  Until that is
 *        committed the old file is not touched; from then on the book has
 *        both.
 *     2. The old file is renamed into the recycle folder, and the library
 *        forgets it (old_retire()), the book held from the look at its files
 *        to the commit, so that nothing takes the new file away meanwhile.
 *
 *    A stop within 1 is a stop of a move, which the next run takes up
 *    (resume()).  A stop within 2 leaves the item done with a row `asked`,
 *    which the next run takes up (replaced_run()): an old file found in the
 *    recycle folder by its inode is recorded, one at its place is moved.
 *
 * B. An old file that has the very name the new one gets (an EPUB in place
 *    of an EPUB, the twin below), by an exchange of two names (swap_in()):
 *
 *     1. The old file gets a second name, in the recycle folder (a hard
 *        link).  It is at its place.
 *     2. The new file gets a temporary name of Axis's beside it: a rename out
 *        of the work area, or, from another disk, the verified copy made
 *        before 1.  The old file is at its place.
 *     3. The two change names at once (RENAME_EXCHANGE): the book's name
 *        leads to the old file, whole, and then to the new one, whole, and
 *        never to nothing.
 *     4. The temporary name, the old file's now, goes, once the exchange and
 *        the old file's name in the recycle folder are flushed to the disk.
 *     5. The record: the library's row of that name, which was there all
 *        along, is the new file's, and the recycle folder's row is kept.
 *        Never while the temporary name still leads to the old file: nothing
 *        would say what it is.
 *
 *    After a stop before 3, the book is as it was: the next run gives the new
 *    file its claimed name back and goes on from there, or, when the word no
 *    longer holds, gives it back to the import folder and takes the old
 *    file's second name away (force_undo()).  After a stop from 3 on, the new
 *    file is at the book's name (the very inode, or the copy by its SHA-256):
 *    the next run does 4 and 5 (resume_filed()).  A scan between them finds
 *    a file at the name and keeps its row, so the book is never seen without
 *    a file.  A next run that cannot tell which of the two it is (the book's
 *    folder is not there, or cannot be opened or read) decides nothing: it
 *    waits, and says for what (swap_left(), item_waits()).  A disk that can
 *    make no hard link, or not exchange two names, refuses at 1 or 3, and
 *    nothing is replaced.
 */

/* How an old file gets into the recycle folder (import_recycle.how): moved,
 * or by a second name while it keeps its place. */
#define HOW_MOVED  "moved"
#define HOW_LINKED "linked"

static void
old_free(AxisBooksImportOld *old)
{
	g_free(old->root_path);
	g_free(old->root_name);
	g_free(old->rel_path);
	g_free(old->volume_path);
	g_free(old->user);
	g_free(old);
}

/* The rows of a query with the columns below, or %NULL for none. */
static GPtrArray *
olds_of(AxisDbResult *result)
{
	GPtrArray *olds;
	guint n = axis_db_result_get_n_rows(result);
	guint i;

	if (n == 0)
		return NULL;
	olds = g_ptr_array_new_with_free_func((GDestroyNotify)old_free);
	for (i = 0; i < n; i++) {
		AxisBooksImportOld *old = g_new0(AxisBooksImportOld, 1);
		const gchar *format = axis_db_result_get_text(result, i, 10);

		old->id = row_int(result, i, 0);
		old->file_id = row_int(result, i, 1);
		old->root_id = row_int(result, i, 2);
		old->volume_id = row_int(result, i, 3);
		old->recycle_id = row_int(result, i, 4);
		old->root_path = row_dup(result, i, 5);
		old->root_name = row_dup(result, i, 6);
		old->rel_path = row_dup(result, i, 7);
		old->volume_path = row_dup(result, i, 8);
		old->user = row_dup(result, i, 9);
		if (format == NULL || !axis_book_format_from_name(format, &old->format))
			old->format = AXIS_BOOK_FORMAT_NONE;
		old->ino = (guint64)row_int(result, i, 11);
		old->size = (guint64)row_int(result, i, 12);
		old->mtime_ns = row_int(result, i, 13);
		old->ctime_ns = row_int(result, i, 14);
		old->copied = row_bool(result, i, 15);
		old->places = (guint)row_int(result, i, 16);
		g_ptr_array_add(olds, old);
	}
	return olds;
}

/* The files of the book that Axis lists as present now (their times are not
 * read: 0), or %NULL for none. */
static gboolean
present_files(
	AxisDbConn  *conn,
	gint64       book_id,
	GPtrArray  **files,
	GError     **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *book = int_text(book_id);
	const gchar *params[1];

	*files = NULL;
	params[0] = book;
	if (!axis_db_conn_exec(conn, "SELECT 0::bigint, lf.id, lf.root_id, lf.volume_id, 0::bigint, r.rel_path, r.name,"
	        " lf.rel_path, v.path, NULL::text, f.format, lf.inode, lf.size, 0::bigint, 0::bigint,"
	        " EXISTS (SELECT 1 FROM book_conversion c WHERE c.book_file_id = f.id AND c.state = 'ready'),"
	        " (SELECT count(*) FROM book_place p WHERE p.book_file_id = f.id)"
	        " FROM book_file f JOIN library_file lf ON lf.id = f.file_id JOIN library_root r ON r.id = lf.root_id"
	        " JOIN volume v ON v.id = lf.volume_id WHERE f.book_id = $1::bigint AND lf.state = 'present'"
	        " ORDER BY lf.id LIMIT " G_STRINGIFY(AXIS_BOOKS_IMPORT_MAX_REPLACED) " + 1", 1, params, &result, error))
		return FALSE;
	*files = olds_of(result);
	return TRUE;
}

/* The files that a person's Force import of the item replaces and that Axis
 * has not dealt with yet (item->olds; %NULL for none, which is every item
 * without such a word). */
static gboolean
olds_load(
	Run     *run,
	Item    *item,
	GError **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *id = int_text(item->id);
	const gchar *params[1];

	g_clear_pointer(&item->olds, g_ptr_array_unref);
	params[0] = id;
	if (!axis_db_conn_exec(run->conn, "SELECT p.id, p.file_id, p.root_id, p.volume_id, coalesce(p.recycle_id, 0),"
	        " r.rel_path, r.name, p.rel_path, v.path, p.by_user, p.format, p.inode, p.size_bytes, p.mtime_ns,"
	        " p.ctime_ns, false, 0::bigint FROM book_import_replace p LEFT JOIN library_root r ON r.id = p.root_id"
	        " LEFT JOIN volume v ON v.id = p.volume_id WHERE p.item_id = $1::bigint AND p.state = 'asked'"
	        " ORDER BY p.id", 1, params, &result, error))
		return FALSE;
	item->olds = olds_of(result);
	return TRUE;
}

/* The path of the old file from the top of its disk, stored. */
static gchar *
old_original(const AxisBooksImportOld *old)
{
	return old->root_path == NULL || old->root_path[0] == '\0' ? g_strdup(old->rel_path) :
		g_strdup_printf("%s/%s", old->root_path, old->rel_path);
}

/* "Ann Example/.../saltmere.mobi (MOBI, 12.0 KiB)". */
static gchar *
old_words(const AxisBooksImportOld *old)
{
	g_autofree gchar *shown = shown_path(old->rel_path);
	g_autofree gchar *size = size_text(old->size);

	return g_strdup_printf("%s (%s, %s)", shown, old->format != AXIS_BOOK_FORMAT_NONE ?
		axis_book_format_label(old->format) : "a book file", size);
}

/* An error's words within a sentence of Axis's: without a full stop. */
static gchar *
why_of(const GError *error)
{
	gsize n = strlen(error->message);

	return g_strndup(error->message, n > 0 && error->message[n - 1] == '.' ? n - 1 : n);
}

/* The files of the word, for the history: the first three, and how many
 * more. */
static gchar *
olds_words(const GPtrArray *olds)
{
	GString *out = g_string_new(NULL);
	guint shown = MIN(olds->len, 3);
	guint i;

	for (i = 0; i < shown; i++) {
		g_autofree gchar *words = old_words(g_ptr_array_index(olds, i));

		g_string_append_printf(out, "%s%s", i == 0 ? "" : i + 1 == olds->len ? " and " : ", ", words);
	}
	if (olds->len > shown)
		g_string_append_printf(out, " and %u more", olds->len - shown);
	return g_string_free(out, FALSE);
}

/* The path the item gets in its Books folder, stored. */
static gchar *
dest_rel(const Item *item)
{
	GString *rel = g_string_new(item->dest_dir);

	g_string_append_c(rel, '/');
	axis_library_name_encode(rel, item->dest_name, strlen(item->dest_name));
	return g_string_free(rel, FALSE);
}

/* The old file that has the very name the item gets in the Books folder
 * @root_id (B. above), or %NULL. */
static AxisBooksImportOld *
twin_of(
	const Item *item,
	gint64      root_id
){
	g_autofree gchar *rel = NULL;
	guint i;

	if (item->olds == NULL || item->dest_dir == NULL || item->dest_name == NULL)
		return NULL;
	rel = dest_rel(item);
	for (i = 0; i < item->olds->len; i++) {
		AxisBooksImportOld *old = g_ptr_array_index(item->olds, i);

		if (old->root_id == root_id && strcmp(old->rel_path, rel) == 0)
			return old;
	}
	return NULL;
}

/* Whether @ino is an old file's of the item: a temporary name that leads to
 * it is no partial copy of Axis's. */
static gboolean
is_old_inode(
	const Item *item,
	guint64     ino
){
	guint i;

	for (i = 0; item->olds != NULL && i < item->olds->len; i++) {
		if (((const AxisBooksImportOld *)g_ptr_array_index(item->olds, i))->ino == ino)
			return TRUE;
	}
	return FALSE;
}

/* What an old file is compared by. */
typedef enum
{
	OLD_BY_INODE,	/* its inode and size (what the library's index knows) */
	OLD_BY_TIME,	/* and its modification time (after its second name was made, which is a change) */
	OLD_BY_CHANGE	/* and its change time: the very file, untouched */
} OldBy;

typedef enum
{
	OLD_THERE,	/* at its place, the file it was */
	OLD_CHANGED,	/* another file, or what is no file, is at its place */
	OLD_GONE,	/* nothing is at its place */
	OLD_UNSEEN	/* its place cannot be looked at now (@error) */
} OldLook;

/* Looks at the old file on the disk of @guard, never through a link.  @dir
 * (optional) and @name: its folder, open, and its name there, when it is
 * there; @now (optional): its values now. */
static OldLook
old_look(
	AxisVolumeGuard          *guard,
	const AxisBooksImportOld *old,
	OldBy                     by,
	gint                     *dir,
	gchar                   **name,
	AxisImportWatchValues    *now,
	GError                  **error
){
	const gchar *slash = strrchr(old->rel_path, '/');
	g_autofree gchar *parent = slash != NULL ? g_strndup(old->rel_path, (gsize)(slash - old->rel_path)) :
		g_strdup("");
	g_autofree gchar *last = decoded(slash != NULL ? slash + 1 : old->rel_path);
	AxisImportWatchValues values;
	AxisStorageOpenStatus status;
	OldLook found;
	struct stat st;
	gint saved = 0;
	gint fd = -1;

	if (old->root_path == NULL || last == NULL || last[0] == '\0') {
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "its library folder is not one of Axis's any more");
		return OLD_UNSEEN;
	}
	status = axis_storage_open_dir_beneath(axis_volume_guard_get_fd(guard), old->root_path, parent, &fd, &saved);
	if (status == AXIS_STORAGE_OPEN_MISSING)
		return OLD_GONE;
	if (status != AXIS_STORAGE_OPEN_OK) {
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, status == AXIS_STORAGE_OPEN_FAILED ?
			g_strerror(saved) : axis_storage_open_status_describe(status));
		return OLD_UNSEEN;
	}
	if (fstatat(fd, last, &st, AT_SYMLINK_NOFOLLOW) != 0) {
		gint err = errno;

		close(fd);
		if (err == ENOENT)
			return OLD_GONE;
		g_set_error_literal(error, G_IO_ERROR, g_io_error_from_errno(err), g_strerror(err));
		return OLD_UNSEEN;
	}
	axis_import_watch_values_of(&st, &values);
	found = S_ISREG(st.st_mode) && values.ino == old->ino && values.size == old->size &&
		(by == OLD_BY_INODE || values.mtime_ns == old->mtime_ns) &&
		(by != OLD_BY_CHANGE || values.ctime_ns == old->ctime_ns) ? OLD_THERE : OLD_CHANGED;
	if (now != NULL)
		*now = values;
	if (found == OLD_THERE && dir != NULL) {
		*dir = fd;
		*name = g_steal_pointer(&last);
	} else {
		close(fd);
	}
	return found;
}

/* A row of the recycle folder for the old file, written and committed
 * before the file is touched, on a connection of its own (the run's may hold
 * the book in a transaction): `moving`, and without the label that lists a
 * file under Recycled duplicates, which it gets with its record
 * (old_record()).  The rows that import.cleanup finishes by itself have a
 * label: this one is the import folder's to finish. */
static gboolean
old_recycle_row(
	Run                 *run,
	AxisBooksImportOld  *old,
	const gchar         *how,
	GError             **error
){
	g_autoptr(AxisDbResult) made = NULL;
	g_autofree gchar *id = int_text(old->id);
	g_autofree gchar *volume = int_text(old->volume_id);
	g_autofree gchar *original = old_original(old);
	g_autofree gchar *ino = int_text((gint64)old->ino);
	g_autofree gchar *size = int_text((gint64)old->size);
	const gchar *params[6];

	params[0] = id;
	params[1] = volume;
	params[2] = original;
	params[3] = ino;
	params[4] = size;
	params[5] = how;
	if (!axis_db_pool_exec(run->self->pool, "WITH r AS (INSERT INTO import_recycle (volume_id, original_path, inode,"
	        " size, how, state) SELECT $2::bigint, $3, $4::bigint, $5::bigint, $6, 'moving' FROM book_import_replace p"
	        "  WHERE p.id = $1::bigint AND p.state = 'asked' RETURNING id)"
	        " UPDATE book_import_replace p SET recycle_id = r.id FROM r WHERE p.id = $1::bigint AND p.state = 'asked'"
	        " RETURNING p.recycle_id", 6, params, &made, error))
		return FALSE;
	if (axis_db_result_get_n_rows(made) != 1)
		return invalid(error, "The person's word on the file was taken back meanwhile.");
	old->recycle_id = row_int(made, 0, 0);
	return TRUE;
}

/* That row forgotten: nothing was moved, or what was made is undone. */
static gboolean
old_recycle_forget(
	Run                 *run,
	AxisBooksImportOld  *old,
	GError             **error
){
	g_autofree gchar *id = int_text(old->recycle_id);
	const gchar *params[1];

	params[0] = id;
	if (!axis_db_pool_exec(run->self->pool, "DELETE FROM import_recycle WHERE id = $1::bigint AND state = 'moving'", 1,
	        params, NULL, error))
		return FALSE;
	old->recycle_id = 0;
	return TRUE;
}

/* Where the old file goes in the recycle folder, as
 * axis_volume_write_retire() takes it, and the path of @name there, stored
 * (@name %NULL: neither). */
static gchar **
old_where(const AxisBooksImportOld *old)
{
	g_autofree gchar *original = old_original(old);
	gchar **parts = raw_parts(original);
	guint n;

	if (parts == NULL || (n = g_strv_length(parts)) == 0)
		return NULL;
	g_clear_pointer(&parts[n - 1], g_free);
	return parts;
}

static gchar *
old_recycled_path(
	const AxisBooksImportOld *old,
	const gchar              *name
){
	g_autofree gchar *original = old_original(old);
	const gchar *slash = strrchr(original, '/');
	GString *stored = g_string_new(AXIS_VOLUME_RECYCLE_DIR "/");

	if (slash != NULL)
		g_string_append_len(stored, original, slash - original + 1);
	axis_library_name_encode(stored, name, strlen(name));
	return g_string_free(stored, FALSE);
}

/* The old file's name @path in the recycle folder (stored) taken away, the
 * file being at its place. */
static gboolean
second_name_drop(
	AxisVolumeGuard           *guard,
	const AxisBooksImportOld  *old,
	const gchar               *path,
	GError                   **error
){
	AxisVolumeRecycledOutcome outcome = AXIS_VOLUME_RECYCLED_CHANGED;
	g_auto(GStrv) parts = raw_parts(path);

	return parts != NULL && axis_volume_write_remove_recycled(guard, (const gchar *const *)parts, old->ino, old->size,
		&outcome, error) && outcome != AXIS_VOLUME_RECYCLED_CHANGED;
}

/* A person's Force import that ends with nothing replaced: each second name
 * that an old file got in the recycle folder (B. above) goes again, only
 * while the file is at its place, and its row with it.  When it cannot go
 * now (or the file is no longer at its place, and that name may be its only
 * one), it is recorded as in the recycle folder, and is deleted from there
 * as any other, a second name of a file that keeps its first.  (A disk that
 * is read-only now is looked at all the same: import.cleanup, which takes up
 * a row that does not say where, looks at the file's place only, and would
 * forget the second name.) */
static void
force_undo(
	Run        *run,
	const Item *item
){
	guint i;

	for (i = 0; item->olds != NULL && i < item->olds->len; i++) {
		AxisBooksImportOld *old = g_ptr_array_index(item->olds, i);
		g_autoptr(AxisVolumeGuard) guard = NULL;
		g_autoptr(GError) local = NULL;
		g_autofree gchar *original = old_original(old);
		g_autofree gchar *path = NULL;
		g_autofree gchar *id = NULL;
		g_autofree gchar *retention = NULL;
		gboolean looked = FALSE;
		const gchar *params[5];

		if (old->recycle_id <= 0)
			continue;
		guard = axis_volume_guard_acquire(run->self->storage, old->volume_id, AXIS_VOLUME_INTENT_WRITE, NULL);
		if (guard == NULL)
			guard = axis_volume_guard_acquire(run->self->storage, old->volume_id, AXIS_VOLUME_INTENT_READ, NULL);
		if (guard != NULL)
			looked = recycled_find(guard, original, (gint64)old->ino, (gint64)old->size, &path);
		if (path != NULL && old_look(guard, old, OLD_BY_INODE, NULL, NULL, NULL, NULL) == OLD_THERE &&
		    second_name_drop(guard, old, path, NULL))
			g_clear_pointer(&path, g_free);
		if (looked && path == NULL) {
			if (!old_recycle_forget(run, old, &local))
				g_warning("books: the row of a file that was not moved to the recycle folder stays: %s", local->message);
			continue;
		}
		id = int_text(old->recycle_id);
		retention = int_text(MAX(run->retention_s, 0));
		params[0] = id;
		params[1] = path;
		params[2] = retention;
		params[3] = original;
		params[4] = old->user;
		if (!axis_db_pool_exec(run->self->pool, "UPDATE import_recycle SET state = CASE WHEN $2::text IS NULL THEN state"
		        " ELSE 'kept' END, recycle_path = $2, remove_after = now() + $3::bigint * interval '1 second',"
		        " label = left($4, 500), by_user = left($5, 200) WHERE id = $1::bigint AND state = 'moving'", 5, params,
		        NULL, &local))
			g_warning("books: a file's second name in the recycle folder was not recorded: %s", local != NULL ?
				local->message : "?");
		old->recycle_id = 0;
	}
}

/* Why the book's files cannot be replaced now, in a sentence, or *@why
 * %NULL when they can: each is the file that the page showed, at its place,
 * on a disk that Axis can write to.  Nothing moves.  (Plugins were asked
 * when the person said so: axis_books_import_item_force().) */
static void
olds_check(
	Run    *run,
	Item   *item,
	gchar **why
){
	guint i;

	*why = NULL;
	for (i = 0; item->olds != NULL && i < item->olds->len && *why == NULL; i++) {
		const AxisBooksImportOld *old = g_ptr_array_index(item->olds, i);
		g_autoptr(AxisVolumeGuard) guard = NULL;
		g_autoptr(GError) local = NULL;
		g_autofree gchar *shown = shown_path(old->rel_path);

		guard = axis_volume_guard_acquire(run->self->storage, old->volume_id, AXIS_VOLUME_INTENT_WRITE, &local);
		if (guard == NULL) {
			g_autofree gchar *said = why_of(local);

			*why = g_strdup_printf("Axis cannot write to the disk that holds the book's file %s now: %s.", shown, said);
			break;
		}
		/* (Its second name in the recycle folder, made before a stop, was a
		 * change of its own.) */
		switch (old_look(guard, old, old->recycle_id > 0 ? OLD_BY_TIME : OLD_BY_CHANGE, NULL, NULL, NULL, &local)) {
		case OLD_CHANGED:
			*why = g_strdup_printf("The book's file %s is not the one the page showed any more: it changed, or another "
				"file has its name now.", shown);
			break;
		case OLD_GONE:
			item->displaced = TRUE;
			*why = g_strdup_printf("The book's file %s is no longer at its place.", shown);
			break;
		case OLD_UNSEEN: {
			g_autofree gchar *said = why_of(local);

			*why = g_strdup_printf("Axis cannot look at the book's file %s now: %s.", shown, said);
			break;
		}
		case OLD_THERE:
		default:
			break;
		}
	}
}

/* The record, in the open transaction, that the old file is in the recycle
 * folder of its disk at @path (stored, from the disk's top): kept there until
 * the clean-up's time, listed under Recycled duplicates, and the book's
 * history.  The library forgets the file, and with it goes what hangs on it
 * (the book's file, its EPUB copy, its place in an identification; a
 * reader's place in it is one in no file).  @twin: the new file has its name
 * and its row now, so what was the old file's goes from there. */
static gboolean
old_record(
	Run                       *run,
	const Item                *item,
	const AxisBooksImportOld  *old,
	const gchar               *path,
	gboolean                   twin,
	GError                   **error
){
	g_autoptr(AxisDbResult) title = NULL;
	g_autofree gchar *book = int_text(item->book_id);
	g_autofree gchar *id = int_text(old->id);
	g_autofree gchar *recycle = int_text(old->recycle_id);
	g_autofree gchar *file = int_text(old->file_id);
	g_autofree gchar *ino = int_text((gint64)old->ino);
	g_autofree gchar *retention = int_text(MAX(run->retention_s, 0));
	g_autofree gchar *when = axis_import_retention_words(run->retention_s);
	g_autofree gchar *words = old_words(old);
	g_autofree gchar *where = shown_path(path);
	g_autofree gchar *by = NULL;
	g_autofree gchar *by_shown = NULL;
	g_autofree gchar *label = NULL;
	g_autofree gchar *text = NULL;
	const gchar *params[5];
	gint64 title_id;

	params[0] = book;
	if (!axis_db_conn_exec(run->conn, "SELECT title_id FROM book WHERE id = $1::bigint", 1, params, &title, error))
		return FALSE;
	title_id = row_int(title, 0, 0);
	label = axis_books_label_of(run->conn, title_id, error);
	if (label == NULL)
		return FALSE;
	params[0] = recycle;
	params[1] = path;
	params[2] = retention;
	params[3] = label;
	params[4] = old->user;
	if (!axis_db_conn_exec(run->conn, "UPDATE import_recycle SET state = 'kept', recycle_path = $2,"
	        " remove_after = now() + $3::bigint * interval '1 second', label = left($4, 500), by_user = left($5, 200)"
	        " WHERE id = $1::bigint AND state = 'moving'", 5, params, NULL, error))
		return FALSE;
	params[0] = file;
	params[1] = ino;
	if (twin) {
		if (!axis_db_conn_exec(run->conn, "UPDATE book_place SET book_file_id = NULL WHERE book_file_id ="
		        " (SELECT id FROM book_file WHERE file_id = $1::bigint)", 1, params, NULL, error) ||
		    !axis_db_conn_exec(run->conn, "DELETE FROM book_disk_file WHERE file_id = $1::bigint", 1, params, NULL,
		        error))
			return FALSE;
	} else if (!axis_db_conn_exec(run->conn, "DELETE FROM library_file WHERE id = $1::bigint AND inode = $2::bigint", 2,
	        params, NULL, error)) {
		return FALSE;
	}
	params[0] = id;
	if (!axis_db_conn_exec(run->conn, "UPDATE book_import_replace SET state = 'recycled', note = NULL"
	        " WHERE id = $1::bigint", 1, params, NULL, error))
		return FALSE;
	by = dest_rel(item);
	by_shown = shown_path(by);
	text = g_strdup_printf("%s, in %s, was replaced by %s, as %s chose with Force import on the Import folder page: "
		"Axis moved it to the recycle folder of its disk (%s), and deletes it from there %s.", words,
		old->root_name != NULL ? old->root_name : "its library folder", by_shown, old->user != NULL ? old->user :
		"a person", where, when);
	g_message("books: a book's file was replaced from an import folder; the old one is in the recycle folder as %s",
		path);
	return axis_books_store_event(run->conn, item->book_id, title_id, label, "copy_removed", text, old->user, 0, 0,
		error);
}

/* The old file stays where it is, though the new one is filed: @note says
 * why, on the page and in the book's history, and it is not looked at
 * again. */
static gboolean
old_left(
	Run                       *run,
	const Item                *item,
	const AxisBooksImportOld  *old,
	const gchar               *note,
	GError                   **error
){
	g_autoptr(AxisDbResult) title = NULL;
	g_autofree gchar *id = int_text(old->id);
	g_autofree gchar *book = int_text(item->book_id);
	g_autofree gchar *words = old_words(old);
	g_autofree gchar *label = NULL;
	g_autofree gchar *text = NULL;
	const gchar *params[2];
	gint64 title_id;
	gboolean ok;

	if (!axis_db_conn_begin(run->conn, error))
		return FALSE;
	params[0] = id;
	params[1] = note;
	ok = axis_db_conn_exec(run->conn, "UPDATE book_import_replace SET state = 'left', note = left($2, 1000)"
		" WHERE id = $1::bigint AND state = 'asked'", 2, params, NULL, error);
	params[0] = book;
	ok = ok && axis_db_conn_exec(run->conn, "SELECT title_id FROM book WHERE id = $1::bigint", 1, params, &title, error);
	if (ok && axis_db_result_get_n_rows(title) == 1) {
		title_id = row_int(title, 0, 0);
		label = axis_books_label_of(run->conn, title_id, error);
		text = g_strdup_printf("Axis did not move %s to the recycle folder after a Force import: %s", words, note);
		ok = label != NULL && axis_books_store_event(run->conn, item->book_id, title_id, label, "import_action", text,
			NULL, 0, 0, error);
	}
	ok = ok && axis_db_conn_commit(run->conn, error);
	if (!ok)
		axis_db_conn_rollback(run->conn, NULL);
	return ok;
}

/* The old file cannot be moved now: why, for the page; it is tried again
 * on the next run, or (@hour) an hour on. */
static gboolean
old_later(
	Run                       *run,
	const Item                *item,
	const AxisBooksImportOld  *old,
	const gchar               *note,
	gboolean                   hour,
	GError                   **error
){
	g_autofree gchar *id = int_text(old->id);
	g_autofree gchar *item_text = int_text(item->id);
	g_autofree gchar *next = us_text(run->now + (gint64)AXIS_BOOKS_IMPORT_FAILED_RETRY_S * G_USEC_PER_SEC);
	g_autofree gchar *valid = g_utf8_make_valid(note, -1);
	const gchar *params[2];

	g_debug("books: a replaced file of a book stays for now: %s", note);
	params[0] = id;
	params[1] = valid;
	if (!axis_db_conn_exec(run->conn, "UPDATE book_import_replace SET note = left($2, 1000) WHERE id = $1::bigint"
	        " AND state = 'asked' AND note IS DISTINCT FROM left($2, 1000)", 2, params, NULL, error))
		return FALSE;
	if (!hour)
		return TRUE;
	params[0] = item_text;
	params[1] = next;
	return axis_db_conn_exec(run->conn, "UPDATE book_import_item SET next_try_at = to_timestamp($2::double precision)"
		" WHERE id = $1::bigint AND state = 'done'", 2, params, NULL, error);
}

/* The file that the item was filed as, among @files (the book's present
 * ones), or %NULL when it is not the book's any more. */
static gboolean
filed_file(
	Run                        *run,
	const Item                 *item,
	const GPtrArray            *files,
	const AxisBooksImportOld  **filed,
	GError                    **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *id = int_text(item->id);
	const gchar *params[1];
	gint64 file_id;
	guint i;

	*filed = NULL;
	params[0] = id;
	if (!axis_db_conn_exec(run->conn, "SELECT f.file_id FROM book_import_item i JOIN book_file f"
	        " ON f.id = i.book_file_id AND f.book_id = i.book_id WHERE i.id = $1::bigint", 1, params, &result, error))
		return FALSE;
	file_id = axis_db_result_get_n_rows(result) == 1 ? row_int(result, 0, 0) : 0;
	for (i = 0; files != NULL && file_id > 0 && i < files->len; i++) {
		const AxisBooksImportOld *file = g_ptr_array_index(files, i);

		if (file->file_id == file_id)
			*filed = file;
	}
	return TRUE;
}

/* The folders that hold the file @rel_path of the folder @root_path of the
 * guard's disk (both stored, "" for the disk's top), from that folder down,
 * flushed to the disk, and with @data the file itself, which another program
 * may have written: %FALSE when one could not be. */
static gboolean
path_flush(
	AxisVolumeGuard *guard,
	const gchar     *root_path,
	const gchar     *rel_path,
	gboolean         data
){
	const gchar *p = rel_path;
	gboolean ok = TRUE;

	while (ok) {
		const gchar *slash = strchr(p, '/');
		g_autofree gchar *above = p == rel_path ? g_strdup("") : g_strndup(rel_path, (gsize)(p - rel_path - 1));
		gint saved = 0;
		gint fd = -1;

		if (axis_storage_open_dir_beneath(axis_volume_guard_get_fd(guard), root_path, above, &fd, &saved) !=
		    AXIS_STORAGE_OPEN_OK)
			return FALSE;
		ok = axis_volume_write_flush_dir(guard, fd);
		if (ok && data && slash == NULL) {
			g_autofree gchar *name = decoded(p);
			struct stat st;
			gint file = name != NULL ? open_regular(fd, name, &st) : -1;

			ok = file >= 0 && axis_volume_write_flush_file(guard, file);
			close_fd(&file);
		}
		close(fd);
		if (slash == NULL)
			break;
		p = slash + 1;
	}
	return ok;
}

/* An old file of another name than the new one's (A. above, step 2), once
 * the new one is filed and recorded: moved to the recycle folder of its disk
 * by one rename, and recorded.  The book is held from the look at its files
 * to the commit, and the old file goes only while the new one is the book's
 * and on its disk.  A move that a stop cut short is finished by where the
 * file's inode is. */
static gboolean
old_retire(
	Run                 *run,
	const Item          *item,
	AxisBooksImportOld  *old,
	GError             **error
){
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autoptr(AxisDbResult) held = NULL;
	g_autoptr(GPtrArray) files = NULL;
	g_autoptr(GError) local = NULL;
	g_auto(GStrv) where = old_where(old);
	g_autofree gchar *original = old_original(old);
	g_autofree gchar *id = int_text(item->id);
	g_autofree gchar *book = int_text(item->book_id);
	g_autofree gchar *name = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *left = NULL;
	g_autofree gchar *later = NULL;
	const AxisBooksImportOld *filed = NULL;
	const gchar *params[1];
	OldBy by = OLD_BY_CHANGE;
	gboolean hour = FALSE;
	gint dir = -1;

	if (old->root_path == NULL || where == NULL)
		return old_left(run, item, old, "Its library folder was removed from Axis meanwhile. The file stays where it "
			"is.", error);
	guard = axis_volume_guard_acquire(run->self->storage, old->volume_id, AXIS_VOLUME_INTENT_WRITE, &local);
	if (guard == NULL)
		return old_later(run, item, old, local->message, FALSE, error);
	if (!axis_db_conn_begin(run->conn, error))
		return FALSE;
	/* (The import folder's row, too, as a move holds it: its rows are the one
	 * record of what is under way, and it is not removed meanwhile.) */
	params[0] = id;
	if (!axis_db_conn_exec(run->conn, "SELECT 1 FROM library_root r JOIN book_import_item i ON i.root_id = r.id"
	        " WHERE i.id = $1::bigint FOR SHARE OF r", 1, params, NULL, error))
		goto fail;
	params[0] = book;
	if (!axis_db_conn_exec(run->conn, "SELECT 1 FROM book WHERE id = $1::bigint FOR NO KEY UPDATE", 1, params, &held,
	        error) || !present_files(run->conn, item->book_id, &files, error) ||
	    !filed_file(run, item, files, &filed, error))
		goto fail;
	/* A move that a stop cut short, first: in the recycle folder already,
	 * where it is recorded whatever became of the new file since, or not
	 * made. */
	if (old->recycle_id > 0) {
		if (!recycled_find(guard, original, (gint64)old->ino, (gint64)old->size, &path))
			later = g_strdup("Axis cannot look at the recycle folder of its disk now.");
		/* (At its place as well: that name is a second one, which an earlier
		 * Force import could not take away (force_undo()), or the first half
		 * of a move on a disk that cannot rename without replacing.  It goes,
		 * with its row, and the move is made anew.) */
		if (path != NULL && old_look(guard, old, OLD_BY_INODE, NULL, NULL, NULL, NULL) == OLD_THERE) {
			g_autofree gchar *volume = int_text(old->volume_id);
			g_autofree gchar *ino = int_text((gint64)old->ino);
			const gchar *second[3];

			second[0] = volume;
			second[1] = path;
			second[2] = ino;
			if (!second_name_drop(guard, old, path, NULL))
				later = g_strdup("It has a second name in the recycle folder of its disk, which Axis could not take away.");
			else if (!axis_db_conn_exec(run->conn, "UPDATE import_recycle SET state = 'gone', removed_at = now(),"
			         " note = 'It was a second name of a file that is replaced now.' WHERE volume_id = $1::bigint"
			         " AND recycle_path = $2 AND inode = $3::bigint AND state = 'kept'", 3, second, NULL, error))
				goto fail;
			g_clear_pointer(&path, g_free);
			by = OLD_BY_TIME;	/* (that was a change of its own) */
		}
		if (later == NULL && path == NULL && !old_recycle_forget(run, old, error))
			goto fail;
	}
	/* The new file: the old one never goes without it. */
	if (path != NULL || later != NULL) {
		;
	} else if (filed == NULL) {
		left = g_strdup("The file that was filed in its place is not the book's file any more, so this one stays.");
	} else {
		g_autoptr(AxisVolumeGuard) other = axis_volume_guard_acquire(run->self->storage, filed->volume_id,
			AXIS_VOLUME_INTENT_READ, &local);
		OldLook look = other != NULL ? old_look(other, filed, OLD_BY_INODE, NULL, NULL, NULL, &local) : OLD_UNSEEN;

		if (look == OLD_UNSEEN) {
			g_autofree gchar *said = why_of(local);

			later = g_strdup_printf("Axis cannot look at the file that was filed in its place now: %s.", said);
		} else if (look != OLD_THERE) {
			left = g_strdup("The file that was filed in its place is not on its disk any more, so this one stays.");
		} else if (!path_flush(other, filed->root_path, filed->rel_path, TRUE)) {
			later = g_strdup("The file that was filed in its place, or its folder, could not be flushed to the disk, so "
				"this one stays until it can.");
		}
	}
	if (left == NULL && later == NULL && path == NULL) {
		g_clear_error(&local);
		switch (old_look(guard, old, by, &dir, &name, NULL, &local)) {
		case OLD_CHANGED:
			left = g_strdup("It is not the file that the page showed any more (it changed, or another file has its "
				"name now), so it stays, and the book has both files.");
			break;
		case OLD_GONE:
			left = g_strdup("It is no longer at its place.");
			break;
		case OLD_UNSEEN:
			later = g_strdup_printf("Axis cannot look at it now: %s.", local->message);
			break;
		case OLD_THERE:
		default:
			break;
		}
	}
	if (dir >= 0) {
		g_autofree gchar *recycle_name = NULL;

		if (!hook("retire", item->id))
			goto stop;
		if (!old_recycle_row(run, old, HOW_MOVED, error))
			goto fail;
		if (!hook("retiring", item->id))
			goto stop;
		g_clear_error(&local);
		if (axis_volume_write_retire(guard, dir, name, old->ino, (const gchar *const *)where, run->dir_mode,
		        AXIS_VOLUME_RETIRE_MOVE, &recycle_name, &local)) {
			path = old_recycled_path(old, recycle_name);
			if (!hook("retired", item->id))
				goto stop;
		} else {
			g_autofree gchar *said = why_of(local);

			later = g_strdup_printf("Axis could not move it to the recycle folder of its disk (%s), and tries again in "
				"an hour. The book has both files until then.", said);
			hour = TRUE;
			g_warning("books: a replaced file of a book was not moved to the recycle folder: %s", local->message);
			/* (A failure that left it there after all is found by the next
			 * try, by its inode.) */
			g_clear_error(&local);
			if (recycled_find(guard, original, (gint64)old->ino, (gint64)old->size, &path) && path == NULL &&
			    !old_recycle_forget(run, old, &local))
				g_warning("books: the row of a file that was not moved stays: %s", local->message);
			g_clear_pointer(&path, g_free);
		}
		close_fd(&dir);
	}
	if (path != NULL) {
		if (!old_record(run, item, old, path, FALSE, error) || !axis_db_conn_commit(run->conn, error))
			goto fail;
		return TRUE;
	}
	axis_db_conn_rollback(run->conn, NULL);
	return left != NULL ? old_left(run, item, old, left, error) :
		later != NULL ? old_later(run, item, old, later, hour, error) : TRUE;

stop:
	close_fd(&dir);
	axis_db_conn_rollback(run->conn, NULL);
	return TRUE;

fail:
	close_fd(&dir);
	axis_db_conn_rollback(run->conn, NULL);
	return FALSE;
}

/* The old files of an item filed and recorded that are still to go. */
static gboolean
olds_retire(
	Run     *run,
	Item    *item,
	GError **error
){
	guint i;

	if (!olds_load(run, item, error))
		return FALSE;
	for (i = 0; item->olds != NULL && i < item->olds->len; i++) {
		if (!old_retire(run, item, g_ptr_array_index(item->olds, i), error))
			return FALSE;
	}
	return TRUE;
}

/* The old files that a stop, or a disk that could not be written to, left in
 * the library after the new file of their book was filed: taken up again.
 * One item that fails is tried again an hour on, and the others go on. */
static gboolean
replaced_run(
	Run           *run,
	const Folder  *folder,
	GError       **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *root = int_text(folder->root_id);
	g_autofree gchar *now = us_text(run->now);
	const gchar *params[2];
	guint i;

	params[0] = root;
	params[1] = now;
	if (!axis_db_conn_exec(run->conn, "SELECT i.id FROM book_import_item i WHERE i.root_id = $1::bigint"
	        " AND i.state = 'done' AND EXISTS (SELECT 1 FROM book_import_replace p WHERE p.item_id = i.id"
	        "  AND p.state = 'asked') AND (i.next_try_at IS NULL OR i.next_try_at <= to_timestamp($2::double precision))"
	        " ORDER BY i.id LIMIT 200", 2, params, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		g_autoptr(Item) item = NULL;
		g_autoptr(GError) failed = NULL;
		g_autofree gchar *next = us_text(run->now + (gint64)AXIS_BOOKS_IMPORT_FAILED_RETRY_S * G_USEC_PER_SEC);

		if (!item_load(run, row_int(rows, i, 0), &item, error))
			return FALSE;
		if (item == NULL || olds_retire(run, item, &failed))
			continue;
		g_warning("books: the replaced files of a book could not be dealt with: %s", failed->message);
		run->report->failed++;
		params[0] = axis_db_result_get_text(rows, i, 0);
		params[1] = next;
		if (!axis_db_conn_exec(run->conn, "UPDATE book_import_item SET next_try_at = to_timestamp($2::double precision)"
		        " WHERE id = $1::bigint AND state = 'done'", 2, params, NULL, error))
			return FALSE;
	}
	return TRUE;
}

/* ── The move ───────────────────────────────────────────────────── */

static guint format_rank(const Folder *folder, AxisBookFormat format);

/* The state a file stops in for a refusal of book_refusal(): a second copy
 * is a duplicate, the rest wait. */
static const gchar *
refusal_state(const gchar *reason)
{
	return g_strcmp0(reason, "has_file") == 0 || g_strcmp0(reason, "better_format") == 0 ? "duplicate" : "waiting";
}

/* Why the book cannot take a file now: a file of its own ("has_file", or
 * "better_format" for a file of a format that the folder's profile names
 * before every file the book has: Axis never replaces a book's file by
 * itself, and such a copy is never removed by itself), or a file handed over
 * that waits; %NULL when it can.  For a person's Force import, the files of
 * its own refuse nothing while they are exactly the ones that the person
 * saw.  Inside a transaction, the book is held until it ends. */
static gboolean
book_refusal(
	Run          *run,
	const Folder *folder,
	const Item   *item,
	gboolean      hold,
	gchar       **reason,
	gchar       **text,
	GError      **error
){
	g_autofree gchar *book = int_text(item->book_id);
	g_autoptr(AxisDbResult) held = NULL;
	g_autoptr(AxisDbResult) other = NULL;
	g_autoptr(AxisDbResult) handed = NULL;
	const gchar *params[1];

	*reason = NULL;
	*text = NULL;
	params[0] = book;
	if (!axis_db_conn_exec(run->conn, hold ? "SELECT 1 FROM book WHERE id = $1::bigint FOR NO KEY UPDATE" :
	        "SELECT 1 FROM book WHERE id = $1::bigint", 1, params, &held, error))
		return FALSE;
	if (axis_db_result_get_n_rows(held) == 0) {
		*reason = g_strdup("no_book");
		*text = g_strdup("The book this file was filed for was removed from Books: choose its book again.");
		return TRUE;
	}
	if (item->olds != NULL) {
		g_autoptr(GPtrArray) files = NULL;
		gboolean same;
		guint i;

		if (!present_files(run->conn, item->book_id, &files, error))
			return FALSE;
		/* (Both in the order of the library's ids, in which the word's rows
		 * were written: axis_books_import_item_force().) */
		same = files != NULL && files->len == item->olds->len;
		for (i = 0; same && i < files->len; i++) {
			const AxisBooksImportOld *now = g_ptr_array_index(files, i);
			const AxisBooksImportOld *old = g_ptr_array_index(item->olds, i);

			same = now->file_id == old->file_id && now->ino == old->ino && now->size == old->size;
		}
		if (!same) {
			*reason = g_strdup(AXIS_BOOKS_IMPORT_FORCE_FAILED);
			*text = g_strdup("The files that Axis lists for the book are not the ones the page showed any more. Look at "
				"the book, and select Force import again if you still want to replace its file.");
			return TRUE;
		}
	}
	if (item->olds == NULL &&
	    !axis_db_conn_exec(run->conn, "SELECT r.name, lf.rel_path, f.format FROM book_file f JOIN library_file lf"
	        " ON lf.id = f.file_id JOIN library_root r ON r.id = lf.root_id WHERE f.book_id = $1::bigint"
	        " AND lf.state = 'present' ORDER BY lf.id LIMIT 50", 1, params, &other, error))
		return FALSE;
	if (other != NULL && axis_db_result_get_n_rows(other) > 0) {
		g_autofree gchar *shown = axis_library_name_display(axis_db_result_get_text(other, 0, 1));
		guint own = format_rank(folder, item->format);
		guint best = G_MAXUINT;
		guint best_row = 0;
		guint i;

		/* The format of each file the book has, against this one's. */
		for (i = 0; i < axis_db_result_get_n_rows(other); i++) {
			AxisBookFormat format = AXIS_BOOK_FORMAT_NONE;
			const gchar *name = axis_db_result_get_text(other, i, 2);
			guint rank = name != NULL && axis_book_format_from_name(name, &format) ? format_rank(folder, format) :
				G_MAXUINT;

			if (rank < best) {
				best = rank;
				best_row = i;
			}
		}
		if (own < best) {
			AxisBookFormat theirs = AXIS_BOOK_FORMAT_NONE;
			const gchar *name = axis_db_result_get_text(other, best_row, 2);
			g_autofree gchar *their_shown = axis_library_name_display(axis_db_result_get_text(other, best_row, 1));

			if (name != NULL)
				(void)axis_book_format_from_name(name, &theirs);
			*reason = g_strdup("better_format");
			*text = g_strdup_printf("A better format than the file Axis has: Axis never replaces a book's file by "
				"itself. This book already has a file (%s: %s, %s), and this file is %s, which the format profile of this "
				"folder (%s) puts before it. The file stays here: select Force import to file it in place of the "
				"book's file, delete it if you do not want it, or dismiss it.",
				axis_db_result_get_text(other, best_row, 0), their_shown, theirs != AXIS_BOOK_FORMAT_NONE ?
				axis_book_format_label(theirs) : "a book file", axis_book_format_label(item->format),
				folder->profile_name != NULL ? folder->profile_name : "");
			return TRUE;
		}
		*reason = g_strdup("has_file");
		*text = run->cleanup ?
			g_strdup_printf("This book already has a file (%s: %s), and Axis gives a book one file and never "
				"replaces it by itself. This file is a second copy, so Axis moves it to the recycle folder of its "
				"disk once it has seen the book's file on its disk and knows this one to be a copy of it.",
				axis_db_result_get_text(other, 0, 0), shown) :
			g_strdup_printf("This book already has a file (%s: %s), and Axis gives a book one file and never "
				"replaces it by itself. The file stays here, since Clean up after filing is off for this folder: "
				"delete it, dismiss it, or select Force import to file it in place of the book's file.",
				axis_db_result_get_text(other, 0, 0), shown);
		return TRUE;
	}
	if (!axis_db_conn_exec(run->conn, "SELECT folder_name FROM book_handover WHERE book_id = $1::bigint"
	        " AND state IN ('handed', 'not_taken') LIMIT 1", 1, params, &handed, error))
		return FALSE;
	if (axis_db_result_get_n_rows(handed) > 0) {
		*reason = g_strdup("has_file");
		*text = g_strdup_printf("This book's file was handed to the ingest folder %s and waits to be taken, and "
			"Axis gives a book one file. The file stays here: dismiss it, or, once that is settled, select " AXIS_BOOKS_IMPORT_TRY_LABEL
			".",
			axis_db_result_get_text(handed, 0, 0));
	}
	return TRUE;
}

/* The extension a file is filed with. */
static const gchar *
extension_of(const Item *item)
{
	g_autofree gchar *lower = g_ascii_strdown(item->path, -1);

	if (item->format == AXIS_BOOK_FORMAT_KEPUB && g_str_has_suffix(lower, ".kepub.epub"))
		return "kepub.epub";
	return axis_book_format_name(item->format);
}

/* The other files that wait as second copies of the book $2, when the file $1
 * is filed in place of the book's: judged again then, against that one. */
#define JUDGED_AGAIN \
	"book_id = $2::bigint AND id <> $1::bigint AND state = 'duplicate' AND reason IN ('has_file', 'better_format')" \
	" AND claim_name IS NULL AND sha256 IS NOT NULL"

/* The record of a file filed, in the open transaction: the library's
 * index, the import's record, the book's file, its EPUB copy for the MOBI
 * family, the history, and the item done.  For a Force import, also that the
 * other second copies of the book are judged again: the file they were
 * judged against goes. */
static gboolean
record(
	Run          *run,
	const Folder *folder,
	Item         *item,
	gint          dir,
	gboolean      copied,
	const gchar  *kept,
	GError      **error
){
	g_autoptr(GString) rel = g_string_new(item->dest_dir);
	g_autoptr(AxisDbResult) title = NULL;
	g_autoptr(AxisDbResult) import = NULL;
	g_autoptr(AxisDbResult) linked = NULL;
	g_autofree gchar *book = int_text(item->book_id);
	g_autofree gchar *id = int_text(item->id);
	g_autofree gchar *file = NULL;
	g_autofree gchar *import_id = NULL;
	g_autofree gchar *source = NULL;
	g_autofree gchar *source_full = NULL;
	g_autofree gchar *shown = shown_path(item->path);
	g_autofree gchar *label = NULL;
	g_autofree gchar *dest_shown = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *root = int_text(folder->dest_root_id);
	g_autofree gchar *dest_volume = int_text(folder->dest_volume_id);
	g_autofree gchar *src_volume = int_text(folder->volume_id);
	g_autofree gchar *size = int_text((gint64)item->values.size);
	g_autofree gchar *language = axis_books_language_of(item->said_language);
	gint64 file_id = 0;
	gint64 title_id = 0;
	gint64 book_file_id = 0;
	const gchar *params[16];

	g_string_append_c(rel, '/');
	axis_library_name_encode(rel, item->dest_name, strlen(item->dest_name));
	if (!axis_import_watch_index_file(run->conn, folder->dest_root_id, folder->dest_volume_id, dir, item->dest_name,
	        rel->str, &file_id, error))
		return FALSE;
	file = int_text(file_id);
	params[0] = book;
	if (!axis_db_conn_exec(run->conn, "SELECT title_id FROM book WHERE id = $1::bigint", 1, params, &title, error))
		return FALSE;
	title_id = row_int(title, 0, 0);
	label = axis_books_label_of(run->conn, title_id, error);
	if (label == NULL)
		return FALSE;
	source_full = g_strdup_printf("%s/%s", folder->rel_path, shown);
	source = g_utf8_substring(source_full, 0, MIN(g_utf8_strlen(source_full, -1), 1000));
	{
		g_autofree gchar *title_text = int_text(title_id);
		g_autofree gchar *cut_label = g_utf8_substring(label, 0, MIN(g_utf8_strlen(label, -1), 600));

		params[0] = title_text;
		params[1] = book;
		params[2] = cut_label;
		params[3] = source;
		params[4] = root;
		params[5] = dest_volume;
		params[6] = item->dest_dir;
		params[7] = src_volume;
		params[8] = copied ? "move_copy" : "move";
		if (!axis_db_conn_exec(run->conn, "INSERT INTO import (module, kind, state, title_id, owner_id, title_label,"
		        " source_path, root_id, dest_volume_id, dest_dir, source_volume_id, mode, finished_at)"
		        " VALUES ('" AXIS_BOOKS_MODULE_ID "', 'manual', 'imported', $1::bigint, $2::bigint, $3, $4, $5::bigint,"
		        " $6::bigint, $7, $8::bigint, $9, now()) RETURNING id", 9, params, &import, error))
			return FALSE;
	}
	import_id = int_text(row_int(import, 0, 0));
	params[0] = import_id;
	params[1] = shown;
	params[2] = item->dest_dir;
	params[3] = item->dest_name;
	params[4] = item->sha256;
	params[5] = file;
	params[6] = size;
	params[7] = copied ? "move_copy" : "move";
	if (!axis_db_conn_exec(run->conn, "INSERT INTO import_file (import_id, position, path, kind, role, accepted,"
	        " dest_dir, dest_name, checksum, library_file_id, step, size, mode, source_state)"
	        " VALUES ($1::bigint, 0, $2, 'book', 'book', true, $3, $4, $5, $6::bigint, 'published', $7::bigint, $8,"
	        " 'moved')", 8, params, NULL, error))
		return FALSE;
	params[0] = book;
	params[1] = file;
	params[2] = axis_book_format_name(item->format);
	params[3] = language;
	params[4] = item->sha256;
	params[5] = item->said_title;
	params[6] = item->said_authors;
	params[7] = item->said_language;
	params[8] = item->said_isbn;
	params[9] = import_id;
	if (!axis_db_conn_exec(run->conn, "INSERT INTO book_file (book_id, file_id, edition_id, format, language,"
	        " size_bytes, sha256, said_title, said_authors, said_language, said_isbn, came, import_id)"
	        " SELECT $1::bigint, $2::bigint, (SELECT e.id FROM meta_book_edition e JOIN book b ON b.title_id = e.title_id"
	        "  WHERE b.id = $1::bigint AND e.isbn13 = $9 LIMIT 1), $3, $4, lf.size, $5, $6, $7, $8, $9,"
	        " 'import_folder', $10::bigint FROM library_file lf WHERE lf.id = $2::bigint"
	        " ON CONFLICT (file_id) DO UPDATE SET book_id = EXCLUDED.book_id, edition_id = EXCLUDED.edition_id,"
	        " format = EXCLUDED.format, language = EXCLUDED.language, size_bytes = EXCLUDED.size_bytes,"
	        " sha256 = EXCLUDED.sha256, said_title = EXCLUDED.said_title, said_authors = EXCLUDED.said_authors,"
	        " said_language = EXCLUDED.said_language, said_isbn = EXCLUDED.said_isbn, came = 'import_folder',"
	        " identity_id = NULL, import_id = EXCLUDED.import_id, release_name = NULL, linked_at = now() RETURNING id",
	        10, params, &linked,
	        error) ||
	    !axis_library_hand_unlink_clear(run->conn, file_id, error))
		return FALSE;
	book_file_id = row_int(linked, 0, 0);
	/* Its EPUB copy, for a file of the MOBI family (stage 2c), which never
	 * holds the record up. */
	if (axis_books_convert_format(axis_book_format_name(item->format)) && book_file_id > 0)
		axis_books_convert_queue_in(run->self, run->conn, book_file_id, FALSE);
	dest_shown = shown_path(rel->str);
	if (item->olds != NULL) {
		g_autofree gchar *olds = olds_words(item->olds);
		const gchar *user = ((const AxisBooksImportOld *)g_ptr_array_index(item->olds, 0))->user;

		text = g_strdup_printf("Filed from the import folder %s (%s) into %s as %s, in place of %s: %s chose Force "
			"import on the Import folder page.", folder->name, shown, folder->dest_name != NULL ? folder->dest_name :
			"its library folder", dest_shown, olds, user != NULL ? user : "a person");
		if (!axis_books_store_event(run->conn, item->book_id, title_id, label, "upgraded", text, user, 0, 0, error))
			return FALSE;
		params[0] = id;
		params[1] = book;
		if (!axis_db_conn_exec(run->conn, "UPDATE book_import_item SET state = 'identifying', reason = NULL,"
		        " reason_text = NULL, tries = 0, next_try_at = NULL, waiting_since = NULL, copy_judged = false,"
		        " updated_at = now() WHERE " JUDGED_AGAIN, 2, params, NULL, error))
			return FALSE;
	} else {
		text = g_strdup_printf("Filed from the import folder %s (%s) into %s as %s.", folder->name, shown,
			folder->dest_name != NULL ? folder->dest_name : "its library folder", dest_shown);
		if (!axis_books_store_event(run->conn, item->book_id, title_id, label, "imported", text, NULL, 0, 0, error))
			return FALSE;
	}
	{
		g_autofree gchar *bf = int_text(book_file_id);

		params[0] = id;
		params[1] = bf;
		params[2] = import_id;
		params[3] = copied ? "true" : "false";
		/* The fact that the claimed file may be the only copy is saved with
		 * the record, in the one transaction: a stop after it never lets the
		 * next run remove that file as the copy's twin. */
		params[4] = copied && item->claim_name != NULL ? kept : NULL;
		/* (Its folders are seen to after, for what is left of the book.) */
		params[5] = folder->cleanup ? "true" : "false";
		if (!axis_db_conn_exec(run->conn, "UPDATE book_import_item SET state = 'done', finished_at = now(),"
		        " step = 'published', book_file_id = nullif($2::bigint, 0), import_id = $3::bigint,"
		        " reason = CASE WHEN $5::text IS NOT NULL THEN 'claim_kept' END, reason_text = $5::text,"
		        " waiting_since = CASE WHEN $5::text IS NOT NULL THEN coalesce(waiting_since, now()) ELSE waiting_since"
		        " END, claim_name = CASE WHEN $4::boolean THEN claim_name END, dest_temp = NULL,"
		        " tidy = $6::boolean, updated_at = now() WHERE id = $1::bigint", 6, params, NULL, error))
			return FALSE;
	}
	run->report->filed++;
	return TRUE;
}

/* Where the claimed file of @item is, for a person: the work area at the top
 * of the import folder's disk. */
static gchar *
claim_where(
	const Folder *folder,
	const Item   *item
){
	return g_strdup_printf("%s/%s/%s", folder->volume_path != NULL ? folder->volume_path : "(the folder's disk)",
		AXIS_VOLUME_WORK_DIR, item->claim_name);
}

/* The claimed file of a done item stays where it is, said once on its row
 * (which the page lists with the files that wait for a person): it is not
 * read again, only looked for each run, and the claim is cleared once it is
 * gone. */
static gboolean
keep_claim(
	Run          *run,
	const Item   *item,
	const gchar  *text,
	GError      **error
){
	g_autofree gchar *id = int_text(item->id);
	g_autofree gchar *cut = g_utf8_substring(text, 0, MIN(g_utf8_strlen(text, -1), 2000));
	const gchar *params[2];

	params[0] = id;
	params[1] = cut;
	g_message("books: the claimed file %s of an import folder is kept in the work area", item->claim_name);
	return axis_db_conn_exec(run->conn, "UPDATE book_import_item SET reason = 'claim_kept', reason_text = $2,"
		" waiting_since = coalesce(waiting_since, now()), updated_at = now() WHERE id = $1::bigint"
		" AND state = 'done' AND claim_name IS NOT NULL", 2, params, NULL, error);
}

/* The claimed file of a cross-disk copy removed, once it is the record's by
 * its values and SHA-256; kept otherwise, with the reason on the row (said
 * once: a kept file is not read again). */
static gboolean
drop_claim(
	Run              *run,
	const Folder     *folder,
	Item             *item,
	AxisVolumeGuard  *guard,
	gint              work,
	GError          **error
){
	g_autoptr(GError) local = NULL;
	g_autofree gchar *where = claim_where(folder, item);
	g_autofree gchar *text = NULL;
	struct stat st;
	gboolean same = FALSE;
	gboolean ok;
	gint fd = open_regular(work, item->claim_name, &st);
	gint err = errno;

	if (fd < 0 && err == ENOENT)
		return claim_clear(run, item, error);
	if (fd < 0) {
		text = g_strdup_printf("The book's file is filed, but Axis cannot look at the file it copied it from, "
			"which it left at %s (%s). Remove that file yourself once you are sure of the filed copy.", where,
			g_strerror(err));
		return keep_claim(run, item, text, error);
	}
	ok = axis_import_watch_same(fd, &item->values, item->sha256, &same, &local);
	close(fd);
	if (!ok || !same) {
		g_warning("books: the file claimed as %s is not the one Axis copied; it is left in the work area",
			item->claim_name);
		text = g_strdup_printf("The book's file is filed, but the file Axis copied it from, which it left at %s, "
			"is not the same as what it copied any more, so Axis keeps it: look at it, and remove it yourself.",
			where);
		return keep_claim(run, item, text, error);
	}
	if (!axis_volume_write_unlink_work(guard, work, item->claim_name, (guint64)st.st_ino, NULL, &local)) {
		g_warning("books: the claimed file %s was not removed: %s", item->claim_name, local->message);
		text = g_strdup_printf("The book's file is filed, but Axis could not remove the file it copied it from, "
			"which is at %s (%s): remove it yourself.", where, local->message);
		return keep_claim(run, item, text, error);
	}
	return claim_clear(run, item, error);
}

/* Why a claimed file was not filed, in a few words, for one that is held. */
static const gchar *
not_filed_why(const gchar *reason)
{
	if (g_strcmp0(reason, "changed") == 0 || g_strcmp0(reason, "copy_differs") == 0)
		return "it changed while Axis moved it";
	if (g_strcmp0(reason, "lost") == 0)
		return "its record no longer said where to";
	if (g_strcmp0(reason, "dest_unwritable") == 0)
		return "Axis could not make the book's folder in the Books folder";
	if (g_strcmp0(reason, "name_taken") == 0)
		return "a file has its name in the Books folder";
	if (g_strcmp0(reason, "copy_failed") == 0)
		return "Axis could not copy it to the Books folder's disk";
	if (g_strcmp0(reason, "has_file") == 0 || g_strcmp0(reason, "better_format") == 0)
		return "its book has a file already";
	if (g_strcmp0(reason, AXIS_BOOKS_IMPORT_FORCE_FAILED) == 0)
		return "Axis could not replace its book's file";
	return "its book cannot take it now";
}

/* Whether a file given back for @reason waits as it is, for a person or for
 * what its sentence names (a name taken, a folder that cannot be written, a
 * record that says nowhere, a book that cannot take it): every reason but a
 * change of the file itself, which its next look sees and settles again. */
static gboolean
waits_as_it_is(const gchar *reason)
{
	return g_strcmp0(reason, "changed") != 0 && g_strcmp0(reason, "copy_differs") != 0;
}

/* A file that was named back and waits as it is (waits_as_it_is()): its
 * renames changed its change time and nothing else, so the row takes that,
 * and the next look finds the file as it is recorded.  (Else it would settle
 * and be claimed, refused and named back again every few minutes for ever,
 * and why it waits would be gone before the person could read it, as it was
 * for a person's Force import first.  A file that changed does settle
 * again, which tries it again.) */
static gboolean
keep_values(
	Run          *run,
	Item         *item,
	gint          dir,
	const gchar  *name,
	const gchar  *reason,
	GError      **error
){
	g_autofree gchar *id = int_text(item->id);
	g_autofree gchar *ctime = NULL;
	AxisImportWatchValues now;
	struct stat st;
	const gchar *params[2];

	if ((item->olds == NULL && !waits_as_it_is(reason)) || dir < 0 || name == NULL ||
	    fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW) != 0 || !S_ISREG(st.st_mode))
		return TRUE;
	axis_import_watch_values_of(&st, &now);
	if (now.dev != item->values.dev || now.ino != item->values.ino || now.size != item->values.size ||
	    now.mtime_ns != item->values.mtime_ns)
		return TRUE;
	item->values.ctime_ns = now.ctime_ns;
	ctime = int_text(now.ctime_ns);
	params[0] = id;
	params[1] = ctime;
	return axis_db_conn_exec(run->conn, "UPDATE book_import_item SET ctime_ns = $2::bigint WHERE id = $1::bigint", 2,
		params, NULL, error);
}

/* The claimed file named back to @name in @dir, and the item stopped as
 * @state for @reason.  When it cannot be (its first name was taken
 * meanwhile, its folder is gone, or the disk refused), it stays in the work
 * area and the item is held there, saying where: a claimed file is never
 * forgotten. */
static gboolean
give_back(
	Run              *run,
	const Folder     *folder,
	Item             *item,
	AxisVolumeGuard  *guard,
	gint              work,
	gint              dir,
	const gchar      *name,
	guint64           ino,
	const gchar      *state,
	const gchar      *reason,
	const gchar      *text,
	GError          **error
){
	g_autoptr(GError) local = NULL;
	g_autofree gchar *where = claim_where(folder, item);
	g_autofree gchar *shown = shown_path(item->path);
	g_autofree gchar *held = NULL;
	struct stat st;
	gint present;

	if (ino == 0 && fstatat(work, item->claim_name, &st, AT_SYMLINK_NOFOLLOW) == 0)
		ino = (guint64)st.st_ino;
	if (dir >= 0 && name != NULL &&
	    axis_volume_write_import_unclaim(guard, work, item->claim_name, ino, dir, name, &local))
		return claim_clear(run, item, error) && keep_values(run, item, dir, name, reason, error) &&
			item_stop(run, item, state, reason, text, error);
	present = claim_present(work, item->claim_name);
	if (present == 0) {
		/* Named back after all (the disk refused only what came after). */
		g_debug("books: the claimed file %s is no longer in the work area", item->claim_name);
		return claim_clear(run, item, error) && keep_values(run, item, dir, name, reason, error) &&
			item_stop(run, item, state, reason, text, error);
	}
	if (local != NULL)
		g_warning("books: the claimed file %s was not named back: %s", item->claim_name, local->message);
	held = g_strdup_printf("Axis was moving this file and did not file it: %s. Axis could not put it back as %s in "
		"the import folder %s (%s), so it is at %s: move it where you want it. A new file at its old name is a new "
		"file to Axis.", not_filed_why(reason), shown, folder->name, dir < 0 || name == NULL ?
		"the folder it was in is gone" : local != NULL && g_error_matches(local, G_IO_ERROR, G_IO_ERROR_EXISTS) ?
		"another file has that name now" : local != NULL ? local->message : "the disk refused", where);
	return item_hold(run, item, reason, held, error);
}

/* The destination's folders for the book, made when missing: the title's
 * folder, open.  *@flushed: the folders that hold the file (its title's,
 * its author's, the Books folder's top) are on the disk; a copy to another
 * disk keeps its claimed file when not.  *@dest_dir: their path as the disk
 * lists it, stored: a folder that was there already may have other letters
 * on a disk that ignores case. */
static gint
dest_folder(
	Run              *run,
	const Folder     *folder,
	AxisVolumeGuard  *guard,
	const gchar      *author,
	const gchar      *title,
	gboolean         *flushed,
	gchar           **dest_dir,
	GError          **error
){
	g_autofree gchar *author_listed = NULL;
	g_autofree gchar *title_listed = NULL;
	gint top = open_root(guard, folder->dest_rel_path, error);
	gboolean synced = TRUE;
	gint a;
	gint t;

	*flushed = FALSE;
	*dest_dir = NULL;
	if (top < 0)
		return -1;
	a = axis_volume_write_mkdir_listed(guard, top, author, run->dir_mode, NULL, NULL, &synced, &author_listed, error);
	*flushed = synced && axis_volume_write_flush_dir(guard, top);
	close(top);
	if (a < 0)
		return -1;
	t = axis_volume_write_mkdir_listed(guard, a, title, run->dir_mode, NULL, NULL, &synced, &title_listed, error);
	*flushed = *flushed && synced && axis_volume_write_flush_dir(guard, a);
	close(a);
	if (t >= 0) {
		GString *stored = g_string_new(NULL);

		axis_library_name_encode(stored, author_listed, strlen(author_listed));
		g_string_append_c(stored, '/');
		axis_library_name_encode(stored, title_listed, strlen(title_listed));
		*dest_dir = g_string_free(stored, FALSE);
	}
	return t;
}

/* The path of the item's book folder as the disk lists it (dest_folder()),
 * on its row and in @item, when it is not the one recorded: what is filed
 * is indexed by the names that the disk holds, a move taken up after a stop
 * too. */
static gboolean
dest_listed(
	Run          *run,
	Item         *item,
	const gchar  *dest_dir,
	GError      **error
){
	g_autofree gchar *id = int_text(item->id);
	const gchar *params[2];

	if (dest_dir == NULL || g_strcmp0(dest_dir, item->dest_dir) == 0)
		return TRUE;
	params[0] = id;
	params[1] = dest_dir;
	g_message("books: the folder of %s is listed by other letters on its disk; its path is kept as the disk lists it",
		item->dest_name);
	if (!axis_db_conn_exec(run->conn, "UPDATE book_import_item SET dest_dir = $2 WHERE id = $1::bigint", 2, params,
	        NULL, error))
		return FALSE;
	g_free(item->dest_dir);
	item->dest_dir = g_strdup(dest_dir);
	return TRUE;
}

/* The destination's title folder of an item being moved, open, or -1:
 * *@why (optional) says why it cannot be opened, and stays %NULL when it is
 * not there. */
static gint
dest_folder_open(
	const Folder     *folder,
	AxisVolumeGuard  *guard,
	const Item       *item,
	gchar           **why
){
	gint fd = -1;
	gint saved = 0;
	AxisStorageOpenStatus status = axis_storage_open_dir_beneath(axis_volume_guard_get_fd(guard),
		folder->dest_rel_path, item->dest_dir, &fd, &saved);

	if (status == AXIS_STORAGE_OPEN_OK)
		return fd;
	if (why != NULL && status != AXIS_STORAGE_OPEN_MISSING)
		*why = g_strdup(status == AXIS_STORAGE_OPEN_FAILED ? g_strerror(saved) :
			axis_storage_open_status_describe(status));
	return -1;
}

/* Where the item's move was recorded to go: the volume and path of its
 * Books folder and the folder's name, which is not the folder's destination
 * now when a person changed that while the move was stopped.  %FALSE when
 * the move records none, or the Books folder is gone. */
static gboolean
item_dest(
	Run         *run,
	const Item  *item,
	gint64      *volume_id,
	gchar      **rel_path,
	gchar      **name
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *id = int_text(item->dest_root_id);
	const gchar *params[1];

	*volume_id = 0;
	*rel_path = NULL;
	*name = NULL;
	if (item->dest_root_id <= 0)
		return FALSE;
	params[0] = id;
	if (!axis_db_conn_exec(run->conn, "SELECT volume_id, rel_path, name FROM library_root WHERE id = $1::bigint", 1,
	        params, &result, NULL) || axis_db_result_get_n_rows(result) != 1)
		return FALSE;
	*volume_id = row_int(result, 0, 0);
	*rel_path = row_dup(result, 0, 1);
	*name = row_dup(result, 0, 2);
	return TRUE;
}

/* Axis's own copy of the item in its destination, at its temporary name,
 * removed when it is not known whole: never a copy that was verified whole
 * (it is the file, when the claimed file is gone), and never anything but a
 * name of Axis's own.  The Books folder is the one the move was recorded
 * to, which is not the folder's destination now when that was changed
 * meanwhile.  @original_present: the file it was copied from is still there
 * (in the work area or at its first name), so no copy is the only one.
 * Returns %TRUE when a copy verified whole was found and left. */
static gboolean
drop_partial(
	Run              *run,
	const Folder     *folder,
	AxisVolumeGuard  *guard,
	AxisVolumeGuard  *dguard,
	const Item       *item,
	gboolean          original_present
){
	g_autoptr(GError) local = NULL;
	g_autoptr(AxisVolumeGuard) own = NULL;
	g_autofree gchar *rel = NULL;
	g_autofree gchar *name = NULL;
	AxisVolumeGuard *use = NULL;
	gboolean whole = FALSE;
	struct stat st;
	gint64 volume = 0;
	gint tdir = -1;
	gint saved = 0;
	gint fd;

	if (item->dest_temp == NULL || item->dest_dir == NULL || !axis_volume_write_temp_name_valid(item->dest_temp))
		return FALSE;
	if (!item_dest(run, item, &volume, &rel, &name)) {
		if (folder->dest_root_id <= 0)
			return FALSE;
		volume = folder->dest_volume_id;
		rel = g_strdup(folder->dest_rel_path);
	}
	if (volume == folder->volume_id)
		use = guard;
	else if (volume == folder->dest_volume_id && dguard != NULL)
		use = dguard;
	else
		use = own = axis_volume_guard_acquire(run->self->storage, volume, AXIS_VOLUME_INTENT_WRITE, NULL);
	if (use == NULL || rel == NULL)
		return FALSE;
	if (axis_storage_open_dir_beneath(axis_volume_guard_get_fd(use), rel, item->dest_dir, &tdir, &saved) !=
	    AXIS_STORAGE_OPEN_OK)
		return FALSE;
	fd = open_regular(tdir, item->dest_temp, &st);
	if (fd < 0) {
		close(tdir);
		return FALSE;
	}
	if (!original_present && item->sha256 != NULL && (guint64)st.st_size == item->values.size) {
		g_autofree gchar *sum = axis_import_watch_checksum(fd, (guint64)st.st_size);

		whole = sum != NULL && strcmp(sum, item->sha256) == 0;
	}
	close(fd);
	/* (A name that leads to the book's old file, after a Force import changed
	 * the two names, is no copy of Axis's: it goes only while that file has
	 * its other one.  swap_left() deals with such a name first; this stays,
	 * for it may be the one name of a person's file.) */
	if (!whole && !axis_volume_write_unlink_temp(use, tdir, item->dest_temp, (guint64)st.st_ino,
	        !is_old_inode(item, (guint64)st.st_ino), NULL, &local))
		g_warning("books: the partial copy %s was not removed: %s", item->dest_temp, local->message);
	close(tdir);
	return whole;
}

/* A copy verified whole at its temporary name, whose claimed file is gone
 * and whose name in the Books folder is taken: it is the file, so it stays
 * where it is, recorded and shown, held for a person. */
static gboolean
hold_copy(
	Run          *run,
	const Folder *folder,
	const Item   *item,
	GError      **error
){
	g_autofree gchar *id = int_text(item->id);
	g_autofree gchar *rel_shown = NULL;
	g_autofree gchar *rel = NULL;
	g_autofree gchar *name = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *cut = NULL;
	gint64 volume = 0;
	const gchar *params[3];

	if (!item_dest(run, item, &volume, &rel, &name))
		name = g_strdup(folder->dest_name != NULL ? folder->dest_name : "the Books folder");
	rel_shown = shown_path(item->dest_dir);
	text = g_strdup_printf("Axis was moving this file to the Books folder %s when it stopped. The copy it made there "
		"is whole and checked, the file it copied from is gone, and Axis could not give the copy its name %s (another "
		"file has it, or the book has a file now), so the copy is the file. Axis keeps it, as %s in the folder %s "
		"of %s, and does not remove it: rename it, or move it where you want it. Axis lets this row go once it is "
		"gone.", name, item->dest_name != NULL ? item->dest_name : "(none)", item->dest_temp, rel_shown, name);
	cut = g_utf8_substring(text, 0, MIN(g_utf8_strlen(text, -1), 2000));
	force_undo(run, item);
	params[0] = id;
	params[1] = "copy_kept";
	params[2] = cut;
	g_message("books: the verified copy %s of an import folder stays in the Books folder: it cannot be named",
		item->dest_temp);
	return axis_db_conn_exec(run->conn, "UPDATE book_import_item SET state = 'held', reason = $2, reason_text = $3,"
		" step = NULL, next_try_at = NULL, waiting_since = coalesce(waiting_since, now()), updated_at = now()"
		" WHERE id = $1::bigint AND dest_temp IS NOT NULL AND state NOT IN ('done', 'dismissed', 'gone', 'held')", 3,
		params, NULL, error);
}

/* The folders that hold a copy to another disk (the Books folder's top, the
 * author's folder and the title's) flushed to the disk, all of them: a
 * file is on the disk only when the whole chain of new folders is. */
static gboolean
flush_chain(
	const Folder     *folder,
	AxisVolumeGuard  *dguard,
	const Item       *item
){
	g_auto(GStrv) parts = item->dest_dir != NULL ? g_strsplit(item->dest_dir, "/", 2) : NULL;
	gboolean ok = FALSE;
	gint fd = -1;
	gint saved = 0;

	if (dguard == NULL || parts == NULL || g_strv_length(parts) != 2 || folder->dest_rel_path == NULL)
		return FALSE;
	if (axis_storage_open_dir_beneath(axis_volume_guard_get_fd(dguard), folder->dest_rel_path, "", &fd, &saved) !=
	    AXIS_STORAGE_OPEN_OK)
		return FALSE;
	ok = axis_volume_write_flush_dir(dguard, fd);
	close(fd);
	fd = -1;
	if (axis_storage_open_dir_beneath(axis_volume_guard_get_fd(dguard), folder->dest_rel_path, parts[0], &fd,
	        &saved) != AXIS_STORAGE_OPEN_OK)
		return FALSE;
	ok = axis_volume_write_flush_dir(dguard, fd) && ok;
	close(fd);
	fd = -1;
	if (axis_storage_open_dir_beneath(axis_volume_guard_get_fd(dguard), folder->dest_rel_path, item->dest_dir, &fd,
	        &saved) != AXIS_STORAGE_OPEN_OK)
		return FALSE;
	ok = axis_volume_write_flush_dir(dguard, fd) && ok;
	close(fd);
	return ok;
}

/* The folder in the import folder that holds the item's file, open, and
 * the file's name in it: for a give-back after a restart.  -1 when the
 * folder is gone. */
static gint
first_folder(
	const Folder     *folder,
	AxisVolumeGuard  *guard,
	gint              top,
	const Item       *item,
	gchar           **name
){
	g_auto(GStrv) parts = g_strsplit(item->path, "/", -1);
	guint n = g_strv_length(parts);
	g_autoptr(GString) above = g_string_new(NULL);
	gint dir = -1;
	gint saved = 0;
	guint i;

	*name = n > 0 ? decoded(parts[n - 1]) : NULL;
	for (i = 0; i + 1 < n; i++) {
		if (i > 0)
			g_string_append_c(above, '/');
		g_string_append(above, parts[i]);
	}
	if (above->len == 0)
		return top >= 0 ? dup(top) : -1;
	if (axis_storage_open_dir_beneath(axis_volume_guard_get_fd(guard), folder->rel_path, above->str, &dir,
	        &saved) != AXIS_STORAGE_OPEN_OK)
		return -1;
	return dir;
}

/* What a Force import waits for when the recycle folder cannot be looked
 * at. */
#define RECYCLE_UNSEEN "Axis was putting this file in the place of the book's file when it stopped, and waits, since it " \
	"cannot look at the recycle folder of the disk now, where the book's old file has its name. Let the user Axis runs " \
	"as read the folder " AXIS_VOLUME_RECYCLE_DIR " at the top of the disk, and Axis goes on within a minute."

/* Whether @dir is on the mount of the guard's volume: a folder mounted
 * apart from it (a bind mount of its own) cannot give its files to the
 * volume's work area. */
static gboolean
on_own_mount(
	AxisVolumeGuard  *guard,
	gint              dir
){
	AxisStorageFsIdentity here;
	AxisStorageFsIdentity volume;
	gint saved = 0;

	if (claim_errno() == EXDEV)
		return FALSE;
	if (!axis_storage_fs_identify(dir, &here, &saved) ||
	    !axis_storage_fs_identify(axis_volume_guard_get_fd(guard), &volume, &saved))
		return TRUE;	/* the move itself says */
	if (here.dev != volume.dev)
		return FALSE;
	return !(here.has_mnt_id && volume.has_mnt_id && here.mnt_id != volume.mnt_id);
}

/* The button that a person selects once what stopped the item is mended. */
static const gchar *
again_of(const Item *item)
{
	return item->olds != NULL ? AXIS_BOOKS_IMPORT_FORCE_LABEL : AXIS_BOOKS_IMPORT_TRY_LABEL;
}

/* What a person reads of a file whose name is taken at the book's place. */
static gchar *
name_taken_text(
	const Folder *folder,
	const Item   *item,
	const gchar  *author,
	const gchar  *title
){
	return g_strdup_printf("A file named %s is in the folder %s/%s of %s already, and Axis never replaces a file %s. "
		"Move or rename that file, then select %s.", item->dest_name, author, title, folder->dest_name,
		item->olds != NULL ? "that is not one of the book's that the page showed" : "by itself", again_of(item));
}

/* Why Axis cannot move files out of the folder, for a claim that failed
 * while the file stayed as it was; @again the button to select then. */
static gchar *
cannot_move_text(
	const GError *local,
	const gchar  *again
){
	if (local == NULL)
		return g_strdup_printf("Axis cannot move files out of this folder: the folder is on another mount than the "
			"rest of its disk (a bind mount of its own), and Axis moves a file into the work area at the top of the "
			"disk first. Mount the disk's top instead, or the folder as a disk of its own, then select %s.", again);
	if (g_error_matches(local, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED))
		return g_strdup_printf("Axis cannot move files out of this folder: permission denied (%s). Let the user "
			"Axis runs as write to the folder that holds the file, then select %s.", local->message, again);
	if (g_error_matches(local, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_READ_ONLY))
		return g_strdup_printf("Axis cannot move files out of this folder: the disk is read-only (%s). Mount it "
			"writable, then select %s.", local->message, again);
	if (g_error_matches(local, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED))
		return g_strdup_printf("Axis cannot move files out of this folder: the folder is on another mount than "
			"the rest of its disk (%s). Mount the disk's top instead, or the folder as a disk of its own, then "
			"select %s.", local->message, again);
	return g_strdup_printf("Axis cannot move files out of this folder: %s. Once that is mended, select %s.",
		local->message, again);
}

/* A claim that was not made.  Something at the claimed name after all is
 * held, never touched (a second name of the file itself, which a disk with
 * no RENAME_NOREPLACE can leave, is taken away again); the file as it was at
 * its name waits, saying why the folder refuses; a file that changed is read
 * again. */
static gboolean
claim_failed(
	Run              *run,
	const Folder     *folder,
	Item             *item,
	AxisVolumeGuard  *guard,
	gint              work,
	gint              dir,
	const gchar      *name,
	const GError     *local,
	GError          **error
){
	struct stat at_claim;
	struct stat at_name;
	gboolean there = fstatat(dir, name, &at_name, AT_SYMLINK_NOFOLLOW) == 0 && S_ISREG(at_name.st_mode) &&
		(guint64)at_name.st_ino == item->values.ino;
	gint present = claim_present(work, item->claim_name);

	g_warning("books: %s was not claimed: %s", item->path, local->message);
	if (present == 1 && there && fstatat(work, item->claim_name, &at_claim, AT_SYMLINK_NOFOLLOW) == 0 &&
	    at_claim.st_ino == at_name.st_ino && at_claim.st_dev == at_name.st_dev &&
	    axis_volume_write_unlink_work(guard, work, item->claim_name, (guint64)at_claim.st_ino, NULL, NULL))
		present = 0;
	if (present != 0) {
		g_autofree gchar *where = claim_where(folder, item);
		g_autofree gchar *shown = shown_path(item->path);
		g_autofree gchar *text = g_strdup_printf("Axis was moving this file into the work area of its disk when the "
			"move went wrong (%s), and something has the name it was moving it to: %s. Axis does not touch it: look "
			"at it, and move it back as %s in the import folder %s if it is the file.", local->message, where, shown,
			folder->name);

		return item_hold(run, item, "claim_failed", text, error);
	}
	if (!claim_clear(run, item, error))
		return FALSE;
	if (there) {
		g_autofree gchar *text = cannot_move_text(local, again_of(item));

		return item_stop(run, item, "waiting", "cannot_move", text, error);
	}
	return item_resettle_from(run, item, NULL, TRUE, error);
}

#define CLAIM_NOT_FLUSHED "The book's file is filed, but a folder that holds the verified copy in the Books folder " \
	"could not be flushed to the disk, so the copy is not known to be on the disk, and the file it was copied from " \
	"may be the one copy that is. Axis kept that file at %s: remove it yourself once you are sure of the filed copy."

/* The temporary name of Axis's that the item's file has in its Books
 * folder, for a copy from another disk, or beside the book's file that it
 * replaces. */
static gchar *
temp_name_of(const Item *item)
{
	return g_strdup_printf("%s9%018" G_GINT64_FORMAT, AXIS_VOLUME_TEMP_PREFIX, item->id);
}

/* The temporary name @temp in @tdir recorded for the item, before anything
 * has it. */
static gboolean
temp_record(
	Run          *run,
	Item         *item,
	const gchar  *temp,
	GError      **error
){
	g_autofree gchar *id = int_text(item->id);
	const gchar *params[2];

	params[0] = id;
	params[1] = temp;
	if (!axis_db_conn_exec(run->conn, "UPDATE book_import_item SET dest_temp = $2 WHERE id = $1::bigint", 2, params,
	        NULL, error))
		return FALSE;
	g_free(item->dest_temp);
	item->dest_temp = g_strdup(temp);
	return TRUE;
}

/* The claimed file (open as @fd, @ino) copied to @temp in @tdir on the disk
 * of @dguard, verified.  *@why: why it was not, with *@reason, and nothing
 * of the copy is left. */
static gboolean
copy_claimed(
	Run              *run,
	Item             *item,
	AxisVolumeGuard  *dguard,
	gint              fd,
	gint              work,
	gint              tdir,
	const gchar      *temp,
	guint64          *tino,
	const gchar     **reason,
	gchar           **why,
	GError          **error
){
	g_autoptr(GError) local = NULL;
	g_autofree gchar *checksum = NULL;
	g_autofree gchar *id = int_text(item->id);
	const gchar *params[1];

	*why = NULL;
	if (!axis_volume_write_copy_temp(dguard, fd, work, item->claim_name, item->values.size, tdir, temp, NULL, NULL,
	        tino, NULL, &checksum, &local)) {
		g_warning("books: %s was not copied: %s", item->dest_name, local->message);
		(void)axis_volume_write_unlink_temp(dguard, tdir, temp, 0, TRUE, NULL, NULL);
		*reason = "copy_failed";
		*why = g_strdup_printf("Axis could not copy the file to the destination's disk, so the file stays here. Once "
			"that is mended, select %s.", again_of(item));
		return TRUE;
	}
	if (checksum == NULL || strcmp(checksum, item->sha256) != 0) {
		(void)axis_volume_write_unlink_temp(dguard, tdir, temp, *tino, TRUE, NULL, NULL);
		*reason = "copy_differs";
		*why = g_strdup_printf("The copy Axis made on the destination's disk was not the same as the file, so Axis "
			"removed the copy and did not file it. Once the file has stopped changing, select %s.", again_of(item));
		return TRUE;
	}
	params[0] = id;
	return axis_db_conn_exec(run->conn, "UPDATE book_import_item SET step = 'copied' WHERE id = $1::bigint", 1, params,
		NULL, error);
}

/* The old file that has the new one's name (@tdir its folder) gets a second
 * name in the recycle folder of its disk ("Force import" above, B. 1); one
 * that an earlier try made is taken.  *@path: that name, stored from the
 * disk's top; *@why: why it could not be made, and nothing is.  *@stopped:
 * a test stopped the run. */
static gboolean
twin_link(
	Run                 *run,
	const Item          *item,
	AxisBooksImportOld  *twin,
	AxisVolumeGuard     *dguard,
	gint                 tdir,
	gchar              **path,
	gchar              **why,
	gboolean            *stopped,
	GError             **error
){
	g_autoptr(GError) local = NULL;
	g_auto(GStrv) where = old_where(twin);
	g_autofree gchar *original = old_original(twin);
	g_autofree gchar *recycle_name = NULL;

	*path = NULL;
	*why = NULL;
	*stopped = FALSE;
	if (twin->recycle_id > 0) {
		if (!recycled_find(dguard, original, (gint64)twin->ino, (gint64)twin->size, path)) {
			*why = g_strdup("Axis cannot look at the recycle folder of the disk now.");
			return TRUE;
		}
		if (*path != NULL)
			return TRUE;
		if (!old_recycle_forget(run, twin, error))
			return FALSE;
	}
	if (where == NULL)
		return invalid(error, "A recorded path of the book's file is not valid.");
	if (!old_recycle_row(run, twin, HOW_LINKED, error))
		return FALSE;
	if (!hook("replace", item->id)) {
		*stopped = TRUE;
		return TRUE;
	}
	if (!axis_volume_write_retire(dguard, tdir, item->dest_name, twin->ino, (const gchar *const *)where, run->dir_mode,
	        AXIS_VOLUME_RETIRE_LINK, &recycle_name, &local)) {
		g_autofree gchar *said = why_of(local);

		g_warning("books: the file %s, which a file of an import folder replaces, got no second name: %s",
			item->dest_name, local->message);
		*why = g_strdup_printf("The new file gets the name of the book's file, and Axis could not keep the book's file "
			"in the recycle folder of its disk first (%s).", said);
		return TRUE;	/* (force_undo() sees to the row) */
	}
	*path = old_recycled_path(twin, recycle_name);
	if (!hook("linked", item->id))
		*stopped = TRUE;
	return TRUE;
}

/* The book's folder that the item is filed into, for a person: its whole
 * path (@twin is in it). */
static gchar *
book_folder_words(const AxisBooksImportOld *twin)
{
	g_autofree gchar *original = old_original(twin);
	gchar *slash = strrchr(original, '/');
	g_autofree gchar *shown = NULL;

	if (slash != NULL)
		*slash = '\0';
	shown = shown_path(slash != NULL ? original : "");
	return g_strdup_printf("%s/%s", twin->volume_path != NULL ? twin->volume_path : "(its disk)", shown);
}

/* The new file has the book's name, and @item->dest_temp in @tdir leads to
 * the old one ("Force import" above, B. 4): that name goes, the old file
 * having its name in the recycle folder, on the disk.  A person may have
 * emptied the recycle folder since: the old file is moved there then, and
 * stays there until its time.  *@path: where it is there, or %NULL when it is
 * nowhere.  Returns why the temporary name still leads to it, for the file's
 * card, or %NULL when it does not. */
static gchar *
twin_second_name(
	Run                       *run,
	const Item                *item,
	const AxisBooksImportOld  *twin,
	AxisVolumeGuard           *dguard,
	gint                       tdir,
	gchar                    **path
){
	g_autoptr(GError) local = NULL;
	g_auto(GStrv) where = old_where(twin);
	g_autofree gchar *name = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *folder = NULL;
	struct stat st;

	if (item->dest_temp == NULL)
		return NULL;
	if (fstatat(tdir, item->dest_temp, &st, AT_SYMLINK_NOFOLLOW) != 0) {
		if (errno == ENOENT)
			return NULL;
		said = g_strdup(g_strerror(errno));
	} else if ((guint64)st.st_ino != twin->ino) {
		return NULL;
	} else if (*path != NULL && !path_flush(dguard, "", *path, FALSE)) {
		said = g_strdup("its folder in the recycle folder could not be flushed to the disk");
	} else {
		/* (Refused while it is the file's only name.) */
		if (*path != NULL &&
		    axis_volume_write_unlink_temp(dguard, tdir, item->dest_temp, twin->ino, FALSE, NULL, &local))
			return NULL;
		g_clear_error(&local);
		if (where != NULL && axis_volume_write_retire(dguard, tdir, item->dest_temp, twin->ino,
		        (const gchar *const *)where, run->dir_mode, AXIS_VOLUME_RETIRE_MOVE, &name, &local)) {
			g_free(*path);
			*path = old_recycled_path(twin, name);
			return NULL;
		}
		said = local != NULL ? why_of(local) : g_strdup("its place in the recycle folder is not known");
	}
	g_warning("books: the temporary name %s of a replaced file of a book stays: %s", item->dest_temp, said);
	folder = book_folder_words(twin);
	return g_strdup_printf("the book's old file still has the temporary name %s in the folder %s, which Axis could not "
		"take away (%s)", item->dest_temp, folder, said);
}

/* The end of an exchange of names ("Force import" above, B. 4 and 5), the
 * new file being at the book's name: the old file's temporary name goes, and
 * the record is made and committed.  Not while the exchange, or the old
 * file's name in the recycle folder, is not known to be on the disk (of a
 * copy, the claimed file is kept instead: @kept), nor while the temporary
 * name still leads to the old file: the item waits then, and the next run
 * ends it.  @begun: the run's connection holds the book in a transaction
 * already.  *@stopped: it waits, or a test stopped the run. */
static gboolean
twin_end(
	Run                       *run,
	const Folder              *folder,
	Item                      *item,
	const AxisBooksImportOld  *twin,
	AxisVolumeGuard           *dguard,
	gint                       tdir,
	gboolean                   copied,
	const gchar               *kept,
	gboolean                   begun,
	gchar                    **path,
	gboolean                  *stopped,
	GError                   **error
){
	g_autofree gchar *recycle = int_text(twin->recycle_id);
	g_autofree gchar *stays = NULL;
	const gchar *params[1];

	*stopped = FALSE;
	stays = !copied && !flush_chain(folder, dguard, item) ?
		g_strdup("a folder that holds the file could not be flushed to the disk") :
		twin_second_name(run, item, twin, dguard, tdir, path);
	if (stays != NULL) {
		g_autofree gchar *text = g_strdup_printf("This file is the book's file now. Axis waits before it records that: "
			"%s. It tries again within a minute, and the old file stays where it is until then.", stays);

		if (begun)
			axis_db_conn_rollback(run->conn, NULL);
		*stopped = TRUE;
		return item_waits(run, item, text, error);
	}
	if (!hook("placed", item->id)) {
		if (begun)
			axis_db_conn_rollback(run->conn, NULL);
		*stopped = TRUE;
		return TRUE;
	}
	if ((!begun && !axis_db_conn_begin(run->conn, error)) || !record(run, folder, item, tdir, copied, kept, error) ||
	    (*path != NULL && !old_record(run, item, twin, *path, TRUE, error)))
		goto fail;
	if (*path == NULL) {
		/* Neither at its place, which is the new file's, nor in the recycle
		 * folder: a person took it away since. */
		params[0] = recycle;
		if (!axis_db_conn_exec(run->conn, "UPDATE import_recycle SET state = 'gone', removed_at = now(),"
		        " note = 'It was no longer in the recycle folder when the file that replaced it was recorded.'"
		        " WHERE id = $1::bigint AND state = 'moving'", 1, params, NULL, error))
			goto fail;
	}
	if (!axis_db_conn_commit(run->conn, error))
		goto fail;
	return *path != NULL || old_left(run, item, twin, "It is no longer in the recycle folder of its disk, where Axis "
		"kept it when the new file got its name.", error);

fail:
	axis_db_conn_rollback(run->conn, NULL);
	return FALSE;
}

/* The claimed file (open as @fd, the inode @ino) filed in the place of the
 * book's file that has the very name it gets (@twin, in @tdir): "Force
 * import" above, B.  @guard and @dguard: the import folder's disk and the
 * Books folder's, one guard when they are one disk.  @dir and @name: where
 * it goes back to when it cannot be. */
static gboolean
swap_in(
	Run                 *run,
	const Folder        *folder,
	Item                *item,
	AxisBooksImportOld  *twin,
	AxisVolumeGuard     *guard,
	AxisVolumeGuard     *dguard,
	gint                 work,
	gint                 dir,
	const gchar         *name,
	guint64              ino,
	gint                 fd,
	gint                 tdir,
	gboolean             flushed,
	GError             **error
){
	g_autoptr(GError) local = NULL;
	g_autofree gchar *temp = temp_name_of(item);
	g_autofree gchar *path = NULL;
	g_autofree gchar *why = NULL;
	g_autofree gchar *reason = NULL;
	g_autofree gchar *kept = NULL;
	const gchar *copy_reason = NULL;
	gboolean same_disk = guard == dguard;
	gboolean stopped = FALSE;
	gboolean synced = TRUE;
	guint64 tino = ino;
	struct stat st;

	/* Something at the temporary name: a copy of an earlier try goes, and
	 * nothing else does. */
	if (fstatat(tdir, temp, &st, AT_SYMLINK_NOFOLLOW) == 0 &&
	    !axis_volume_write_unlink_temp(dguard, tdir, temp, 0, !same_disk && !is_old_inode(item, (guint64)st.st_ino), NULL,
	        &local)) {
		g_autofree gchar *said = why_of(local);

		why = g_strdup_printf("Something has the name that Axis gives the file beside the book's file (%s): %s.", temp,
			said);
		return give_back(run, folder, item, guard, work, dir, name, ino, "waiting", AXIS_BOOKS_IMPORT_FORCE_FAILED, why,
			error);
	}
	if (!temp_record(run, item, temp, error))
		return FALSE;
	/* The file's data, which another program wrote, is on the disk before the
	 * book's name leads to it (a copy's is: it is flushed as it is made). */
	if (same_disk && !axis_volume_write_flush_file(guard, fd))
		return give_back(run, folder, item, guard, work, dir, name, ino, "waiting", AXIS_BOOKS_IMPORT_FORCE_FAILED,
			"Axis could not flush this file to the disk, so it did not put it in the place of the book's file.", error);
	/* From another disk: the copy, verified, before the book's file is
	 * touched. */
	if (!same_disk) {
		if (!hook("copy", item->id))
			return TRUE;
		if (!copy_claimed(run, item, dguard, fd, work, tdir, temp, &tino, &copy_reason, &why, error))
			return FALSE;
		if (why != NULL)
			return give_back(run, folder, item, guard, work, dir, name, ino, "waiting", copy_reason, why, error);
	}
	/* The book held from here to the record, and the word judged again, by
	 * the library's index and on the disks (a copy may have taken long). */
	if (!axis_db_conn_begin(run->conn, error))
		return FALSE;
	if (!book_refusal(run, folder, item, TRUE, &reason, &why, error))
		goto fail;
	if (reason == NULL)
		olds_check(run, item, &why);
	if (why == NULL && !twin_link(run, item, twin, dguard, tdir, &path, &why, &stopped, error))
		goto fail;
	if (stopped)
		goto stop;
	if (why == NULL && same_disk) {
		if (!axis_volume_write_import_stage(guard, work, item->claim_name, ino, tdir, temp, &local)) {
			g_autofree gchar *said = why_of(local);

			why = g_strdup_printf("Axis could not put the file beside the book's file: %s.", said);
		} else if (!hook("staged", item->id)) {
			goto stop;
		}
	}
	if (why == NULL && !axis_volume_write_swap_synced(dguard, tdir, temp, tino, item->dest_name, twin->ino, &synced,
	        &local)) {
		g_autofree gchar *said = why_of(local);

		why = g_error_matches(local, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED) ?
			g_strdup("The new file gets the name of the book's file, and the file system of the disk cannot exchange "
				"the names of two files at once, so Axis does not replace one there. Move the book's file away "
				"yourself, scan the library, and then select " AXIS_BOOKS_IMPORT_TRY_LABEL ".") :
			g_strdup_printf("Axis could not put the file in the place of the book's file: %s.", said);
		/* (Its claimed name back.  When it cannot have it now, the next run
		 * finds it by the temporary name, and goes on from there.) */
		if (same_disk) {
			g_clear_error(&local);
			if (!axis_volume_write_import_unstage(guard, tdir, temp, ino, work, item->claim_name, &local)) {
				g_warning("books: %s stays under its temporary name for now: %s", item->dest_name, local->message);
				goto stop;
			}
		}
	}
	if (why != NULL) {
		axis_db_conn_rollback(run->conn, NULL);
		if (!same_disk)
			(void)axis_volume_write_unlink_temp(dguard, tdir, temp, tino, TRUE, NULL, NULL);
		return give_back(run, folder, item, guard, work, dir, name, ino, "waiting", reason != NULL ? reason :
			AXIS_BOOKS_IMPORT_FORCE_FAILED, why, error);
	}
	if (!hook("swapped", item->id))
		goto stop;
	if (!same_disk && (!synced || !flushed)) {
		g_autofree gchar *where = claim_where(folder, item);

		kept = g_strdup_printf(CLAIM_NOT_FLUSHED, where);
	}
	if (!twin_end(run, folder, item, twin, dguard, tdir, !same_disk, kept, TRUE, &path, &stopped, error))
		return FALSE;
	if (stopped || !hook("recorded", item->id))
		return TRUE;
	if (same_disk)
		g_clear_pointer(&item->claim_name, g_free);
	else if (kept == NULL && !drop_claim(run, folder, item, guard, work, error))
		return FALSE;
	return olds_retire(run, item, error);

stop:
	axis_db_conn_rollback(run->conn, NULL);
	return TRUE;

fail:
	axis_db_conn_rollback(run->conn, NULL);
	return FALSE;
}

/* Moves a checked, identified file into its book's place: the claim, the
 * check of the same file, the place (a rename, or a verified copy to
 * another disk), and the record.  With a person's Force import, the book's
 * files that they saw are judged before the claim and after it, and go to
 * the recycle folder once the new file is recorded; one that has its very
 * name changes names with it (swap_in()).  @claimed: taken up after a stop,
 * its claimed file the same. */
static gboolean
place(
	Run          *run,
	const Folder *folder,
	Item         *item,
	gboolean      claimed,
	GError      **error
){
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autoptr(AxisVolumeGuard) dguard = NULL;
	g_autoptr(GError) local = NULL;
	g_autoptr(AxisDbResult) placing = NULL;
	g_autofree gchar *id = int_text(item->id);
	g_autofree gchar *name = NULL;
	g_autofree gchar *author = NULL;
	g_autofree gchar *title = NULL;
	g_autofree gchar *reason = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *against = NULL;
	g_autofree gchar *listed = NULL;
	AxisBooksImportOld *twin = NULL;
	gboolean same_disk = folder->dest_volume_id == folder->volume_id;
	gboolean same = FALSE;
	gboolean flushed = TRUE;
	struct stat st;
	guint64 ino = 0;
	gint top = -1;
	gint dir = -1;
	gint work = -1;
	gint fd = -1;
	gint tdir = -1;
	const gchar *params[7];
	gboolean ok = TRUE;

	if (!olds_load(run, item, error))
		return FALSE;
	if (item->olds != NULL && !claimed && folder->dest_root_id != item->dest_root_id)
		return item_stop(run, item, "waiting", AXIS_BOOKS_IMPORT_FORCE_FAILED, "The folder that this import folder's "
			"books are filed into is not the one the page showed any more.", error);
	if (folder->dest_root_id <= 0 && !claimed)
		return item_stop(run, item, "waiting", "no_destination", "This import folder has no folder to file books into: "
			"choose one above, and Axis files this one.", error);
	guard = axis_volume_guard_acquire(run->self->storage, folder->volume_id, AXIS_VOLUME_INTENT_WRITE, &local);
	if (guard != NULL && !same_disk)
		dguard = axis_volume_guard_acquire(run->self->storage, folder->dest_volume_id, AXIS_VOLUME_INTENT_WRITE,
			&local);
	if (guard != NULL && (same_disk || dguard != NULL))
		top = open_root(guard, folder->rel_path, &local);
	work = top >= 0 ? work_area(guard, TRUE, &local) : -1;
	if (work < 0) {
		close_fd(&top);
		/* Read-only or away: it waits as it is.  A person's Force import does
		 * not outlive that, unless it is being made already. */
		if (item->olds != NULL && !claimed && strcmp(item->state, "placing") != 0) {
			text = g_strdup_printf("Axis cannot write to the disks now: %s Once it can, select "
				AXIS_BOOKS_IMPORT_FORCE_LABEL " again.", local->message);
			return item_stop(run, item, "waiting", AXIS_BOOKS_IMPORT_FORCE_FAILED, text, error);
		}
		g_debug("books: the import folder %s cannot be written to now: %s", folder->name, local->message);
		return TRUE;
	}

	if (!claimed) {
		/* Its names, and a book that can take it, before anything moves. */
		if (!book_refusal(run, folder, item, FALSE, &reason, &text, error))
			goto fail;
		if (reason != NULL) {
			ok = item_stop(run, item, refusal_state(reason), reason, text, error);
			goto out;
		}
		if (!axis_books_file_place(run->conn, item->book_id, &author, &title, error))
			goto fail;
		g_free(item->dest_dir);
		{
			g_autoptr(GString) stored = g_string_new(NULL);

			axis_library_name_encode(stored, author, strlen(author));
			g_string_append_c(stored, '/');
			axis_library_name_encode(stored, title, strlen(title));
			item->dest_dir = g_string_free(g_steal_pointer(&stored), FALSE);
		}
		g_free(item->dest_name);
		item->dest_name = g_strdup_printf("%s - %s.%s", title, author, extension_of(item));
		/* The files that a person's word replaces, before anything moves. */
		olds_check(run, item, &against);
		if (against != NULL) {
			ok = item_stop(run, item, "waiting", AXIS_BOOKS_IMPORT_FORCE_FAILED, against, error);
			goto out;
		}
		/* The file, as it was checked. */
		fd = axis_import_watch_open(top, item->path, &dir, &name, &st, &local);
		if (fd < 0) {
			ok = g_error_matches(local, G_IO_ERROR, G_IO_ERROR_NOT_FOUND) ? TRUE :
				item_resettle(run, item, NULL, error);
			goto out;
		}
		{
			AxisImportWatchValues now;

			axis_import_watch_values_of(&st, &now);
			if (!axis_import_watch_values_equal(&now, &item->values)) {
				ok = item_resettle(run, item, &now, error);
				goto out;
			}
		}
		if (!axis_import_watch_same(fd, &item->values, item->sha256, &same, error))
			goto fail;
		close_fd(&fd);
		if (!same) {
			ok = item_resettle(run, item, NULL, error);
			goto out;
		}
		/* A folder mounted apart from its disk: no file of it can be moved
		 * into the disk's work area, so none is claimed. */
		if (!on_own_mount(guard, dir)) {
			text = cannot_move_text(NULL, again_of(item));
			ok = item_stop(run, item, "waiting", "cannot_move", text, error);
			goto out;
		}
		/* A file at the book's place already (one put there by hand since
		 * the last scan, or one whose name differs only by case on a disk
		 * that ignores case): nothing is claimed, so the file waits as it
		 * is until a person moves that file and tries again.  (The move
		 * looks again below: this is only so that nothing moves.) */
		if (twin_of(item, folder->dest_root_id) == NULL) {
			gint at = dest_folder_open(folder, same_disk ? guard : dguard, item, NULL);
			struct stat taken;

			if (at >= 0 && fstatat(at, item->dest_name, &taken, AT_SYMLINK_NOFOLLOW) == 0) {
				close_fd(&at);
				text = name_taken_text(folder, item, author, title);
				ok = item_stop(run, item, "waiting", "name_taken", text, error);
				goto out;
			}
			close_fd(&at);
		}
		if (!hook("identified", item->id))
			goto out;
		/* 1. Record the move, then claim it: only while the item is as this
		 * run read it (a person's Dismiss or choice meanwhile stops it here),
		 * and while its folder is an import folder (a change of the folder's
		 * kind, or its removal, waits for this and then refuses). */
		{
			g_autoptr(AxisDbResult) locked = NULL;
			g_autoptr(AxisDbResult) into = NULL;
			g_autofree gchar *dest = int_text(folder->dest_root_id);
			g_autofree gchar *root = int_text(folder->root_id);
			g_autofree gchar *book = int_text(item->book_id);

			if (!axis_db_conn_begin(run->conn, error))
				goto fail;
			params[0] = root;
			if (!axis_db_conn_exec(run->conn, "SELECT 1 FROM library_root WHERE id = $1::bigint AND mode = 'import'"
			        " FOR SHARE", 1, params, &locked, error)) {
				axis_db_conn_rollback(run->conn, NULL);
				goto fail;
			}
			/* (And the folder it goes into, whose removal waits for this,
			 * and then finds what is on its way.) */
			params[0] = dest;
			if (axis_db_result_get_n_rows(locked) == 1 &&
			    !axis_db_conn_exec(run->conn, "SELECT 1 FROM library_root WHERE id = $1::bigint AND mode = 'keep'"
			        " FOR KEY SHARE", 1, params, &into, error)) {
				axis_db_conn_rollback(run->conn, NULL);
				goto fail;
			}
			if (axis_db_result_get_n_rows(locked) != 1 || axis_db_result_get_n_rows(into) != 1) {
				axis_db_conn_rollback(run->conn, NULL);
				goto out;
			}
			params[0] = id;
			params[1] = item->dest_dir;
			params[2] = item->dest_name;
			params[3] = dest;
			params[4] = item->state;
			params[5] = book;
			params[6] = item->sha256;
			if (!axis_db_conn_exec(run->conn, "WITH t AS (SELECT gen_random_uuid() AS u) UPDATE book_import_item i"
			        " SET state = 'placing', token = t.u, claim_name = '.axis-import-' || i.id::text || '-'"
			        " || replace(t.u::text, '-', ''), dest_root_id = $4::bigint, dest_dir = $2, dest_name = $3,"
			        " dest_temp = NULL, step = NULL, reason = NULL, reason_text = NULL, next_try_at = NULL,"
			        " updated_at = now() FROM t WHERE i.id = $1::bigint AND i.state = $5 AND i.book_id = $6::bigint"
			        " AND i.sha256 = $7 AND i.claim_name IS NULL RETURNING i.claim_name", 7, params, &placing, error)) {
				axis_db_conn_rollback(run->conn, NULL);
				goto fail;
			}
			if (axis_db_result_get_n_rows(placing) != 1) {
				axis_db_conn_rollback(run->conn, NULL);
				g_debug("books: %s changed while it was being filed; it is left as it is now", item->path);
				goto out;
			}
			if (!axis_db_conn_commit(run->conn, error)) {
				axis_db_conn_rollback(run->conn, NULL);
				goto fail;
			}
		}
		g_free(item->claim_name);
		item->claim_name = row_dup(placing, 0, 0);
		g_free(item->state);
		item->state = g_strdup("placing");
		if (!hook("claim", item->id))
			goto out;
		{
			gint err = claim_errno();
			gboolean made;

			if (err != 0) {
				g_set_error(&local, G_IO_ERROR, g_io_error_from_errno(err), "Cannot move the file: %s",
					g_strerror(err));
				made = FALSE;
			} else {
				made = axis_volume_write_import_claim(guard, dir, name, item->values.ino, work, item->claim_name,
					&local);
			}
			if (!made) {
				ok = claim_failed(run, folder, item, guard, work, dir, name, local, error);
				goto out;
			}
		}
		params[0] = id;
		if (!axis_db_conn_exec(run->conn, "UPDATE book_import_item SET step = 'claimed' WHERE id = $1::bigint", 1,
		        params, NULL, error))
			goto fail;
		if (!hook("claimed", item->id))
			goto out;
	} else {
		/* Taken up after a stop: its first name, for a give-back (none when
		 * its folder is gone: the move goes on, and a give-back holds it). */
		dir = first_folder(folder, guard, top, item, &name);
	}

	/* 2. The same file, by the claimed name. */
	fd = open_regular(work, item->claim_name, &st);
	if (fd < 0) {
		gint err = errno;

		if (err == ENOENT) {
			ok = claim_clear(run, item, error) && item_stop(run, item, "waiting", "lost", "Axis cannot find the file "
				"it was moving.", error);
		} else {
			g_autofree gchar *where = claim_where(folder, item);

			text = g_strdup_printf("Axis cannot read the file it was moving, at %s (%s). Axis does not touch it: look "
				"at it, and move it where you want it.", where, g_strerror(err));
			ok = item_hold(run, item, "lost", text, error);
		}
		goto out;
	}
	ino = (guint64)st.st_ino;
	if (!axis_import_watch_same(fd, &item->values, item->sha256, &same, error))
		goto fail;
	if (!same) {
		text = g_strdup_printf("The file changed while Axis moved it, so Axis did not file it. Once it has stopped "
			"changing, select %s.", again_of(item));
		ok = give_back(run, folder, item, guard, work, dir, name, ino, "waiting", "changed", text, error);
		goto out;
	}
	if (!hook("place", item->id))
		goto out;
	/* The files that a person's word replaces, again: one may have changed
	 * since (during a stop, too). */
	olds_check(run, item, &against);
	if (against != NULL) {
		ok = give_back(run, folder, item, guard, work, dir, name, ino, "waiting", AXIS_BOOKS_IMPORT_FORCE_FAILED,
			against, error);
		goto out;
	}
	twin = twin_of(item, folder->dest_root_id);

	/* 3. Its place. */
	if (author == NULL) {
		g_auto(GStrv) parts = g_strsplit(item->dest_dir, "/", 2);

		if (g_strv_length(parts) == 2) {
			author = decoded(parts[0]);
			title = decoded(parts[1]);
		}
		if (author == NULL || title == NULL || folder->dest_root_id <= 0) {
			text = g_strdup_printf("Axis was moving this file when it stopped, and its record no longer says where to: "
				"select %s.", again_of(item));
			ok = give_back(run, folder, item, guard, work, dir, name, ino, "waiting", "lost", text, error);
			goto out;
		}
	}
	tdir = dest_folder(run, folder, same_disk ? guard : dguard, author, title, &flushed, &listed, &local);
	if (tdir >= 0 && !dest_listed(run, item, listed, error))
		goto fail;
	if (tdir < 0) {
		g_warning("books: no folder for %s: %s", item->dest_name, local->message);
		text = g_strdup_printf("Axis could not make the book's folder %s/%s in %s (%s), so the file stays here. Once "
			"Axis can write there, select %s.", author, title, folder->dest_name, local->message, again_of(item));
		ok = give_back(run, folder, item, guard, work, dir, name, ino, "waiting", "dest_unwritable", text, error);
		goto out;
	}
	{
		struct stat taken;

		/* (With a twin, its file has the name: olds_check() looked, and the
		 * exchange looks again.) */
		if (twin == NULL && fstatat(tdir, item->dest_name, &taken, AT_SYMLINK_NOFOLLOW) == 0) {
			g_autofree gchar *shown = name_taken_text(folder, item, author, title);

			ok = give_back(run, folder, item, guard, work, dir, name, ino, "waiting", "name_taken", shown, error);
			goto out;
		}
	}
	if (twin != NULL) {
		ok = swap_in(run, folder, item, twin, guard, same_disk ? guard : dguard, work, dir, name, ino, fd, tdir, flushed,
			error);
		goto out;
	}
	if (same_disk) {
		if (!axis_db_conn_begin(run->conn, error))
			goto fail;
		if (!book_refusal(run, folder, item, TRUE, &reason, &text, error)) {
			axis_db_conn_rollback(run->conn, NULL);
			goto fail;
		}
		if (reason != NULL) {
			axis_db_conn_rollback(run->conn, NULL);
			ok = give_back(run, folder, item, guard, work, dir, name, ino, refusal_state(reason),
				reason, text, error);
			goto out;
		}
		if (!axis_volume_write_import_place(guard, work, item->claim_name, ino, tdir, item->dest_name, &local)) {
			axis_db_conn_rollback(run->conn, NULL);
			g_warning("books: %s was not placed: %s", item->dest_name, local->message);
			text = g_strdup_printf("Axis could not give the file its name in the destination (a file has it, or the "
				"disk refused), so the file stays here. Once that is mended, select %s.", again_of(item));
			ok = give_back(run, folder, item, guard, work, dir, name, ino, "waiting", "name_taken", text, error);
			goto out;
		}
		if (!hook("placed", item->id)) {
			axis_db_conn_rollback(run->conn, NULL);
			goto out;
		}
		if (!record(run, folder, item, tdir, FALSE, NULL, error) || !axis_db_conn_commit(run->conn, error)) {
			axis_db_conn_rollback(run->conn, NULL);
			goto fail;
		}
		g_clear_pointer(&item->claim_name, g_free);
		/* The files it replaces, now that it is the book's. */
		if (item->olds != NULL && hook("recorded", item->id))
			ok = olds_retire(run, item, error);
		goto out;
	} else {
		/* Another disk: a copy, verified, published and flushed, recorded;
		 * then the claimed name removed after a last comparison, or kept
		 * when the copy is not known to be on the disk. */
		g_autofree gchar *temp = temp_name_of(item);
		g_autofree gchar *kept = NULL;
		const gchar *copy_reason = NULL;
		gboolean synced = TRUE;
		guint64 tino = 0;

		(void)axis_volume_write_unlink_temp(dguard, tdir, temp, 0, TRUE, NULL, NULL);
		if (!temp_record(run, item, temp, error))
			goto fail;
		if (!hook("copy", item->id))
			goto out;
		if (!copy_claimed(run, item, dguard, fd, work, tdir, temp, &tino, &copy_reason, &text, error))
			goto fail;
		if (text != NULL) {
			ok = give_back(run, folder, item, guard, work, dir, name, ino, "waiting", copy_reason, text, error);
			goto out;
		}
		if (!axis_db_conn_begin(run->conn, error))
			goto fail;
		if (!book_refusal(run, folder, item, TRUE, &reason, &text, error)) {
			axis_db_conn_rollback(run->conn, NULL);
			goto fail;
		}
		if (reason != NULL) {
			axis_db_conn_rollback(run->conn, NULL);
			(void)axis_volume_write_unlink_temp(dguard, tdir, temp, tino, TRUE, NULL, NULL);
			ok = give_back(run, folder, item, guard, work, dir, name, ino, refusal_state(reason),
				reason, text, error);
			goto out;
		}
		if (!axis_volume_write_publish_synced(dguard, tdir, temp, tino, item->dest_name, &synced, &local)) {
			axis_db_conn_rollback(run->conn, NULL);
			(void)axis_volume_write_unlink_temp(dguard, tdir, temp, tino, TRUE, NULL, NULL);
			g_warning("books: %s was not published: %s", item->dest_name, local->message);
			text = g_strdup_printf("Axis could not give the copy its name in the destination (a file has it, or the "
				"disk refused), so the file stays here. Once that is mended, select %s.", again_of(item));
			ok = give_back(run, folder, item, guard, work, dir, name, ino, "waiting", "name_taken", text, error);
			goto out;
		}
		if (!hook("placed", item->id)) {
			axis_db_conn_rollback(run->conn, NULL);
			goto out;
		}
		if (!synced || !flushed) {
			g_autofree gchar *where = claim_where(folder, item);

			kept = g_strdup_printf(CLAIM_NOT_FLUSHED, where);
		}
		if (!record(run, folder, item, tdir, TRUE, kept, error) || !axis_db_conn_commit(run->conn, error)) {
			axis_db_conn_rollback(run->conn, NULL);
			goto fail;
		}
		if (!hook("recorded", item->id))
			goto out;
		/* (Not flushed: the record says so already, and keeps the file.) */
		if (kept == NULL)
			ok = drop_claim(run, folder, item, guard, work, error);
		/* The files it replaces, now that it is the book's. */
		if (ok && item->olds != NULL)
			ok = olds_retire(run, item, error);
		goto out;
	}

fail:
	ok = FALSE;
out:
	close_fd(&fd);
	close_fd(&dir);
	close_fd(&tdir);
	close_fd(&work);
	close_fd(&top);
	return ok;
}

/* A cross-disk copy left whole by a stop, whose claimed file is gone (a
 * person took it out of the work area): the copy is the one there is, so it
 * gets its name and is recorded.  *@done: it was. */
static gboolean
publish_partial(
	Run              *run,
	const Folder     *folder,
	Item             *item,
	AxisVolumeGuard  *dguard,
	gboolean         *done,
	GError          **error
){
	g_autoptr(GError) local = NULL;
	g_autofree gchar *reason = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *sum = NULL;
	gboolean synced = TRUE;
	struct stat st;
	gboolean ok = TRUE;
	gint tdir;
	gint fd;

	*done = FALSE;
	if (dguard == NULL || item->dest_temp == NULL)
		return TRUE;
	tdir = dest_folder_open(folder, dguard, item, NULL);
	if (tdir < 0)
		return TRUE;
	fd = open_regular(tdir, item->dest_temp, &st);
	if (fd < 0) {
		close(tdir);
		return TRUE;
	}
	sum = axis_import_watch_checksum(fd, (guint64)st.st_size);
	close(fd);
	if ((guint64)st.st_size != item->values.size || sum == NULL || strcmp(sum, item->sha256) != 0) {
		close(tdir);
		return TRUE;
	}
	if (!axis_db_conn_begin(run->conn, error) || !book_refusal(run, folder, item, TRUE, &reason, &text, error)) {
		axis_db_conn_rollback(run->conn, NULL);
		close(tdir);
		return FALSE;
	}
	if (reason != NULL ||
	    !axis_volume_write_publish_synced(dguard, tdir, item->dest_temp, (guint64)st.st_ino, item->dest_name, &synced,
	        &local)) {
		/* It keeps its temporary name, which the item's text names. */
		axis_db_conn_rollback(run->conn, NULL);
		close(tdir);
		return TRUE;
	}
	ok = record(run, folder, item, tdir, FALSE, NULL, error) && axis_db_conn_commit(run->conn, error);
	if (!ok)
		axis_db_conn_rollback(run->conn, NULL);
	close(tdir);
	*done = ok;
	return ok;
}

/* A file that a stopped Force import left at its place in the Books folder
 * (@tdir its folder), unrecorded: recorded now, whatever became of the
 * person's word since, for the file is there; then the files it replaces go,
 * each only while it is still the one the page showed.  Of one that changed
 * names with it (@twin), what a stop left is finished ("Force import" above,
 * B. 4 and 5). */
static gboolean
resume_filed(
	Run                 *run,
	const Folder        *folder,
	Item                *item,
	AxisBooksImportOld  *twin,
	AxisVolumeGuard     *guard,
	AxisVolumeGuard     *dguard,
	gint                 work,
	gint                 tdir,
	GError             **error
){
	g_autoptr(AxisDbResult) held = NULL;
	g_autofree gchar *kept = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *book = int_text(item->book_id);
	gboolean same_disk = guard == dguard;
	gboolean stopped = FALSE;
	const gchar *params[1];

	if (!same_disk && item->claim_name != NULL && !flush_chain(folder, dguard, item)) {
		g_autofree gchar *where = claim_where(folder, item);

		kept = g_strdup_printf(CLAIM_NOT_FLUSHED, where);
	}
	if (twin != NULL && twin->recycle_id > 0) {
		g_autofree gchar *original = old_original(twin);

		if (!recycled_find(dguard, original, (gint64)twin->ino, (gint64)twin->size, &path))
			return item_waits(run, item, RECYCLE_UNSEEN, error);
	}
	if (twin != NULL && twin->recycle_id > 0) {
		if (!twin_end(run, folder, item, twin, dguard, tdir, !same_disk, kept, FALSE, &path, &stopped, error))
			return FALSE;
		if (stopped)
			return TRUE;
	} else {
		params[0] = book;
		if (!axis_db_conn_begin(run->conn, error))
			return FALSE;
		if (!axis_db_conn_exec(run->conn, "SELECT 1 FROM book WHERE id = $1::bigint FOR NO KEY UPDATE", 1, params, &held,
		        error) || !record(run, folder, item, tdir, !same_disk, kept, error) ||
		    !axis_db_conn_commit(run->conn, error)) {
			axis_db_conn_rollback(run->conn, NULL);
			return FALSE;
		}
	}
	if (same_disk)
		g_clear_pointer(&item->claim_name, g_free);
	else if (item->claim_name != NULL && kept == NULL && !drop_claim(run, folder, item, guard, work, error))
		return FALSE;
	return olds_retire(run, item, error);
}

/* Whether @name in @dir is there: 1 (*@st says what), 0 (nothing), -1 (it
 * cannot be told: errno says why). */
static gint
name_look(
	gint         dir,
	const gchar *name,
	struct stat *st
){
	if (fstatat(dir, name, st, AT_SYMLINK_NOFOLLOW) == 0)
		return 1;
	return errno == ENOENT ? 0 : -1;
}

/* Whether the item's very file has its first name in the import folder (a
 * give-back that a stop cut short), by its inode: its names changed its
 * change time. */
static gboolean
at_first_name(
	const Folder     *folder,
	AxisVolumeGuard  *guard,
	const Item       *item
){
	g_autofree gchar *name = NULL;
	struct stat st;
	gint top = open_root(guard, folder->rel_path, NULL);
	gint dir = top >= 0 ? first_folder(folder, guard, top, item, &name) : -1;
	gboolean there = dir >= 0 && name != NULL && name_look(dir, name, &st) == 1 && S_ISREG(st.st_mode) &&
		(guint64)st.st_ino == item->values.ino && (guint64)st.st_dev == item->values.dev;

	close_fd(&dir);
	close_fd(&top);
	return there;
}

/* What a stop left of an exchange of names that had begun ("Force import"
 * above, B.: the old file has its row of the recycle folder), when the new
 * file was not found whole at the book's name. */
typedef enum
{
	SWAP_BEFORE,	/* not made: the move goes on from there, or is undone */
	SWAP_NEITHER,	/* the book's name leads to neither of the two files as they were */
	SWAP_UNSEEN	/* it cannot be told now: *@why, for the file's card */
} SwapLeft;

/* That, by the names in the book's folder @tdir (-1: not open; @closed says
 * why, or is %NULL when it is not there).  @unread: the file at the book's
 * name could not be read.  Says, too, when the book's own file is not at its
 * name (@item->displaced). */
static SwapLeft
swap_left(
	Item                      *item,
	const AxisBooksImportOld  *twin,
	gint                       tdir,
	const gchar               *closed,
	gboolean                   same_disk,
	gboolean                   unread,
	gchar                    **why
){
	g_autofree gchar *folder = book_folder_words(twin);
	g_autofree gchar *cannot = NULL;
	struct stat named;
	struct stat temp;
	gint at_name = 0;
	gint at_temp = 0;

	if (tdir < 0 && closed == NULL) {
		*why = g_strdup_printf("Axis waits for the folder %s, which is not there now. Axis was putting this file in the "
			"place of the book's file in that folder when it stopped, and has to see which of the two has the book's "
			"name before it goes on. In that folder, %s has the name %s or %s. If you renamed or moved the folder, put it "
			"back under its old name, and Axis goes on within a minute. If you deleted it, make an empty folder of that "
			"name: Axis then ends this import, and says where the book's old file is.", folder, same_disk ? "this file" :
			"Axis's copy of this file", item->dest_name, item->dest_temp);
		return SWAP_UNSEEN;
	}
	if (tdir >= 0) {
		at_name = name_look(tdir, item->dest_name, &named);
		if (at_name < 0)
			cannot = g_strdup(g_strerror(errno));
		at_temp = name_look(tdir, item->dest_temp, &temp);
		if (at_temp < 0 && cannot == NULL)
			cannot = g_strdup(g_strerror(errno));
	}
	if (tdir < 0 || cannot != NULL) {
		*why = g_strdup_printf("Axis waits, since it cannot look into the folder %s now (%s). Axis was putting this file "
			"in the place of the book's file in that folder when it stopped, and has to see which of the two has the "
			"book's name before it goes on. Let the user Axis runs as read and write that folder, or mend its disk, and "
			"Axis goes on within a minute.", folder, tdir < 0 ? closed : cannot);
		return SWAP_UNSEEN;
	}
	if (at_name > 0 && (guint64)named.st_ino == twin->ino)
		return SWAP_BEFORE;
	item->displaced = TRUE;
	/* (Beside the name, not exchanged: a person took the old file away.) */
	if (at_temp > 0 && (guint64)temp.st_ino != twin->ino && (!same_disk || (guint64)temp.st_ino == item->values.ino))
		return SWAP_BEFORE;
	if (at_name > 0 && unread) {
		*why = g_strdup_printf("Axis waits, since it cannot read the file %s in the folder %s now. Axis was putting this "
			"file in the place of the book's file there when it stopped, and has to see that the file with that name is "
			"this one, whole, before it goes on. Let the user Axis runs as read it, or mend its disk, and Axis goes on "
			"within a minute.", item->dest_name, folder);
		return SWAP_UNSEEN;
	}
	return SWAP_NEITHER;
}

/* The end of a Force import whose two files have both lost the book's name
 * (%SWAP_NEITHER): the old one is recorded in the recycle folder, where a
 * person finds it under Recycled duplicates (force_undo()); this one goes
 * back to the import folder when Axis has it in the work area (@present), as
 * it does when it was copied. */
static gboolean
swap_ended(
	Run                       *run,
	const Folder              *folder,
	Item                      *item,
	const AxisBooksImportOld  *twin,
	AxisVolumeGuard           *guard,
	AxisVolumeGuard           *dguard,
	gint                       work,
	gint                       tdir,
	gboolean                   present,
	GError                   **error
){
	g_autofree gchar *original = old_original(twin);
	g_autofree gchar *shown = shown_path(twin->rel_path);
	g_autofree gchar *when = axis_import_retention_words(run->retention_s);
	g_autofree gchar *path = NULL;
	g_autofree gchar *stays = NULL;
	g_autofree gchar *old = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *name = NULL;
	gboolean ok;
	gint top;
	gint dir;

	if (!recycled_find(dguard, original, (gint64)twin->ino, (gint64)twin->size, &path))
		return item_waits(run, item, RECYCLE_UNSEEN, error);
	stays = twin_second_name(run, item, twin, dguard, tdir, &path);
	if (stays != NULL) {
		text = g_strdup_printf("Axis waits before it ends this import: %s. It tries again within a minute.", stays);
		return item_waits(run, item, text, error);
	}
	if (path != NULL) {
		g_autofree gchar *where = shown_path(path);

		old = g_strdup_printf("The book's old file is in the recycle folder of its disk (%s), and Axis deletes it from "
			"there %s. To keep it, open Duplicates, then Recycled duplicates, and put it back.", where, when);
	} else {
		old = g_strdup("The book's old file is no longer in the recycle folder of its disk either.");
	}
	text = g_strdup_printf("Axis was putting this file in the place of the book's file %s when it stopped, and that name "
		"leads to neither of the two now: the file there changed, or somebody moved, replaced or removed it. %s%s%s%s",
		shown, old, present ? "" : " If the book's folder is somewhere else now, this file is in it, under that name or "
		"as ", present ? "" : item->dest_temp, present ? "" : ".");
	if (!present)
		return claim_clear(run, item, error) &&
			item_stop(run, item, "waiting", AXIS_BOOKS_IMPORT_FORCE_FAILED, text, error);
	top = open_root(guard, folder->rel_path, NULL);
	dir = first_folder(folder, guard, top, item, &name);
	ok = give_back(run, folder, item, guard, work, dir, name, 0, "waiting", AXIS_BOOKS_IMPORT_FORCE_FAILED, text, error);
	close_fd(&dir);
	close_fd(&top);
	return ok;
}

/* A file left in `placing` by a run that ended (a restart), decided by
 * names and the SHA-256: at its destination with no record, recorded; its
 * claimed name the same, the move goes on; its claimed name changed, named
 * back (or held); at its first name, the move starts again; none of these,
 * it waits as lost.  A partial copy of Axis's is never left in the Books
 * folder.  A person's Force import goes on to where the page said, wherever
 * the folder files its books now, and its file, stopped beside the book's
 * file under a temporary name, gets its claimed name back first; while the
 * book's folder cannot tell which of the two files has the book's name, it
 * waits (swap_left()). */
static gboolean
resume(
	Run          *run,
	const Folder *folder,
	Item         *item,
	GError      **error
){
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autoptr(AxisVolumeGuard) dguard = NULL;
	g_autoptr(GError) local = NULL;
	g_autofree gchar *shown_rel = NULL;
	g_autofree gchar *shown_name = NULL;
	AxisBooksImportOld *twin = NULL;
	Folder as_shown;
	gint64 shown_volume = 0;
	gboolean same_disk;
	gboolean known;
	struct stat st;
	gint tdir = -1;
	gint work = -1;
	gint top = -1;
	g_autofree gchar *was_claim = NULL;
	g_autofree gchar *closed = NULL;
	gint present;
	gint present_errno;
	gint fd = -1;
	gboolean unread = FALSE;
	gboolean ok = TRUE;

	if (!olds_load(run, item, error))
		return FALSE;
	if (item->olds != NULL && item->dest_root_id != folder->dest_root_id &&
	    item_dest(run, item, &shown_volume, &shown_rel, &shown_name)) {
		as_shown = *folder;
		as_shown.dest_root_id = item->dest_root_id;
		as_shown.dest_volume_id = shown_volume;
		as_shown.dest_rel_path = shown_rel;
		as_shown.dest_name = shown_name;
		folder = &as_shown;
	}
	same_disk = folder->dest_volume_id == folder->volume_id;
	known = folder->dest_root_id > 0 && item->book_id > 0 && item->dest_dir != NULL && item->dest_name != NULL;
	twin = known ? twin_of(item, folder->dest_root_id) : NULL;
	guard = axis_volume_guard_acquire(run->self->storage, folder->volume_id, AXIS_VOLUME_INTENT_WRITE, &local);
	if (guard == NULL)
		return TRUE;
	if (!same_disk && folder->dest_volume_id > 0) {
		dguard = axis_volume_guard_acquire(run->self->storage, folder->dest_volume_id, AXIS_VOLUME_INTENT_WRITE,
			&local);
		if (dguard == NULL)
			return TRUE;
	}
	work = work_area(guard, TRUE, &local);
	if (work < 0)
		return TRUE;
	/* At its destination, with no record. */
	tdir = known ? dest_folder_open(folder, same_disk ? guard : dguard, item, &closed) : -1;
	if (tdir >= 0) {
		fd = open_regular(tdir, item->dest_name, &st);
		unread = fd < 0 && errno != ENOENT && errno != EINVAL && errno != ELOOP;
	}
	if (fd >= 0) {
		g_autofree gchar *sum = axis_import_watch_checksum(fd, (guint64)st.st_size);

		close(fd);
		unread = sum == NULL;
		/* On the same disk it is the moved file only when it is the very file
		 * (its inode and device are the item's): a file of the same bytes
		 * that is another one is another file's, and the claimed file is not
		 * forgotten for it.  Nor is the book's own file at that name, which a
		 * Force import has not replaced yet, whatever its bytes. */
		if ((guint64)st.st_size == item->values.size && sum != NULL && strcmp(sum, item->sha256) == 0 &&
		    (twin == NULL || (guint64)st.st_ino != twin->ino) &&
		    (!same_disk || ((guint64)st.st_ino == item->values.ino && (guint64)st.st_dev == item->values.dev))) {
			g_autofree gchar *reason = NULL;
			g_autofree gchar *text = NULL;
			g_autofree gchar *kept = NULL;
			gboolean synced;

			if (item->olds != NULL) {
				ok = resume_filed(run, folder, item, twin, guard, same_disk ? guard : dguard, work, tdir, error);
				close_fd(&tdir);
				close_fd(&work);
				return ok;
			}
			synced = same_disk || flush_chain(folder, dguard, item);
			if (!synced && item->claim_name != NULL) {
				g_autofree gchar *where = claim_where(folder, item);

				kept = g_strdup_printf(CLAIM_NOT_FLUSHED, where);
			}
			ok = axis_db_conn_begin(run->conn, error) && book_refusal(run, folder, item, TRUE, &reason, &text, error);
			if (ok && reason == NULL) {
				ok = record(run, folder, item, tdir, !same_disk, kept, error) && axis_db_conn_commit(run->conn, error);
				if (!ok)
					axis_db_conn_rollback(run->conn, NULL);
				if (ok && !same_disk && item->claim_name != NULL && synced)
					ok = drop_claim(run, folder, item, guard, work, error);
				close_fd(&tdir);
				close_fd(&work);
				return ok;
			}
			axis_db_conn_rollback(run->conn, NULL);
			if (!ok) {
				close_fd(&tdir);
				close_fd(&work);
				return FALSE;
			}
			/* A file of the book filed meanwhile, another way: this one is at
			 * the destination, and listed there; the claimed file of a copy
			 * goes back below. */
			close_fd(&tdir);
			if (same_disk || item->claim_name == NULL) {
				ok = (item->claim_name == NULL || claim_clear(run, item, error)) &&
					item_stop(run, item, "duplicate", reason, text, error);
				close_fd(&work);
				return ok;
			}
			top = open_root(guard, folder->rel_path, NULL);
			{
				g_autofree gchar *name = NULL;
				gint dir = first_folder(folder, guard, top, item, &name);

				ok = give_back(run, folder, item, guard, work, dir, name, 0, "duplicate", reason, text, error);
				close_fd(&dir);
			}
			close_fd(&top);
			close_fd(&work);
			return ok;
		}
	}
	present = claim_present(work, item->claim_name);
	present_errno = errno;
	/* The exchange of names of a Force import had begun, and the new file is
	 * neither known to be the book's nor back at a name of its own (a copy's
	 * claimed file says nothing of what became of the copy). */
	if (twin != NULL && twin->recycle_id > 0 && item->dest_temp != NULL &&
	    (present > 0 ? !same_disk : present < 0 || !at_first_name(folder, guard, item))) {
		g_autofree gchar *why = NULL;
		SwapLeft left = swap_left(item, twin, tdir, closed, same_disk, unread, &why);

		if (left != SWAP_BEFORE) {
			ok = left == SWAP_UNSEEN ? item_waits(run, item, why, error) :
				swap_ended(run, folder, item, twin, guard, same_disk ? guard : dguard, work, tdir, present > 0, error);
			close_fd(&tdir);
			close_fd(&work);
			return ok;
		}
	}
	/* One that replaces a file of another name, and has neither its claimed
	 * name nor its first one: it has its place, which tells nothing now. */
	if (item->olds != NULL && twin == NULL && known && same_disk && present == 0 && item->claim_name != NULL &&
	    (tdir < 0 || unread) && !at_first_name(folder, guard, item)) {
		g_autofree gchar *shown = shown_path(item->dest_dir);
		const gchar *books = folder->dest_name != NULL ? folder->dest_name : "";
		const gchar *cannot = unread ? "the file in it cannot be read" : closed;
		g_autofree gchar *text = cannot == NULL ? g_strdup_printf("Axis waits for the folder %s of the Books folder %s, "
			"which is not there now. Axis had put this file there, as %s, or was about to, when it stopped. If you renamed "
			"or moved the folder, put it back under its old name, and Axis goes on within a minute. If you deleted it, make "
			"an empty folder of that name, and Axis ends this import.", shown, books, item->dest_name) :
			g_strdup_printf("Axis waits, since it cannot look into the folder %s of the Books folder %s now (%s). Axis had "
			"put this file there, as %s, or was about to, when it stopped. Let the user Axis runs as read and write that "
			"folder, or mend its disk, and Axis goes on within a minute.", shown, books, cannot, item->dest_name);

		close_fd(&tdir);
		close_fd(&work);
		return item_waits(run, item, text, error);
	}
	/* Beside the book's file that it replaces, under its temporary name: its
	 * claimed name back, and on from there. */
	if (twin != NULL && same_disk && tdir >= 0 && item->dest_temp != NULL && item->claim_name != NULL && present <= 0 &&
	    fstatat(tdir, item->dest_temp, &st, AT_SYMLINK_NOFOLLOW) == 0 &&
	    (guint64)st.st_ino == item->values.ino && (guint64)st.st_dev == item->values.dev) {
		if (present < 0 || !axis_volume_write_import_unstage(guard, tdir, item->dest_temp, item->values.ino, work,
		        item->claim_name, &local)) {
			g_autofree gchar *said = local != NULL ? why_of(local) : g_strdup(g_strerror(present_errno));
			g_autofree gchar *where = book_folder_words(twin);
			g_autofree gchar *text = g_strdup_printf("Axis waits: it had put this file beside the book's file, as %s in "
				"the folder %s, to exchange the two, and cannot take it back out of there now (%s). Let the user Axis runs "
				"as write to that folder and to the work area of the disk (" AXIS_VOLUME_WORK_DIR "), or mend the disk, and "
				"Axis goes on within a minute.", item->dest_temp, where, said);

			g_warning("books: %s stays under its temporary name for now: %s", item->dest_name, said);
			close_fd(&tdir);
			close_fd(&work);
			return item_waits(run, item, text, error);
		}
		present = 1;
	}
	close_fd(&tdir);
	/* Its claimed name: the move goes on when it is the same; else it is
	 * named back, or held. */
	if (present > 0) {
		gboolean same = FALSE;

		fd = open_regular(work, item->claim_name, &st);
		if (fd >= 0) {
			ok = axis_import_watch_same(fd, &item->values, item->sha256, &same, error);
			close(fd);
			if (!ok) {
				close_fd(&work);
				return FALSE;
			}
		}
		(void)drop_partial(run, folder, guard, dguard, item, TRUE);
		if (same && known) {
			close_fd(&work);
			return place(run, folder, item, TRUE, error);
		}
		top = open_root(guard, folder->rel_path, NULL);
		{
			g_autofree gchar *name = NULL;
			gint dir = first_folder(folder, guard, top, item, &name);

			ok = give_back(run, folder, item, guard, work, dir, name, 0, "waiting", same ? "lost" : "changed",
				same ? "Axis was moving this file when it stopped, and its record no longer says where to: select "
				AXIS_BOOKS_IMPORT_TRY_LABEL "." : "Axis was moving this file when it stopped, and the file it claimed "
				"is not the same any more, so Axis did not file it.", error);
			close_fd(&dir);
		}
		close_fd(&top);
		close_fd(&work);
		return ok;
	}
	close_fd(&work);
	if (present < 0) {
		g_autofree gchar *where = claim_where(folder, item);
		g_autofree gchar *text = g_strdup_printf("Axis was moving this file when it stopped, and cannot look at the "
			"work area of its disk, where the file is as %s (%s). Axis does not touch it: look at it, and move it "
			"where you want it.", where, g_strerror(present_errno));

		return item_hold(run, item, "lost", text, error);
	}
	/* No claimed file: nothing of the item is in the work area. */
	was_claim = g_strdup(item->claim_name);
	if (item->claim_name != NULL && !claim_clear(run, item, error))
		return FALSE;
	/* A whole copy whose claimed file a person took away: the one there is. */
	if (known && !same_disk) {
		gboolean done = FALSE;

		if (!publish_partial(run, folder, item, dguard, &done, error))
			return FALSE;
		if (done)
			return TRUE;
	}
	/* At its first name: the claim was not made. */
	top = open_root(guard, folder->rel_path, &local);
	if (top >= 0) {
		g_autofree gchar *name = NULL;
		gint dir = -1;

		fd = axis_import_watch_open(top, item->path, &dir, &name, &st, NULL);
		close_fd(&dir);
		if (fd >= 0) {
			gboolean same = FALSE;

			ok = axis_import_watch_same(fd, &item->values, item->sha256, &same, error);
			close(fd);
			close(top);
			if (!ok)
				return FALSE;
			(void)drop_partial(run, folder, guard, dguard, item, TRUE);
			if (!same || !known)
				return item_resettle_from(run, item, NULL, TRUE, error);
			return place(run, folder, item, FALSE, error);
		}
		close(top);
	}
	{
		g_autofree gchar *shown = shown_path(item->path);
		g_autofree gchar *text = g_strdup_printf("Axis cannot find the file it was moving. It looked for %s in the "
			"import folder, for %s/%s in the work area of its disk, and for %s/%s in %s.", shown, AXIS_VOLUME_WORK_DIR,
			was_claim != NULL ? was_claim : "(none)", item->dest_dir != NULL ? item->dest_dir : "(none)",
			item->dest_name != NULL ? item->dest_name : "(none)",
			folder->dest_name != NULL ? folder->dest_name : "the destination");

		if (item->olds != NULL && twin == NULL) {
			g_autofree gchar *why = NULL;

			olds_check(run, item, &why);	/* (whether the book keeps its file) */
		}
		/* Nowhere: a copy that is not known whole is removed; one verified
		 * whole is the file, kept as it is. */
		if (drop_partial(run, folder, guard, dguard, item, FALSE))
			return hold_copy(run, folder, item, error);
		/* Once a look no longer sees it at its path, it is gone. */
		return item_stop(run, item, "waiting", "lost", text, error);
	}
}

/* ── Cleaning up after filing ───────────────────────────────────── */

/*
 * (The owner, 2026-12-20: "Clean up the files when we import them" and "I
 * don't want to just leave hanging files in the import".)  With the
 * folder's setting "Clean up after filing" on, which it is unless a person
 * turns it off: a second copy of a book that has a file (of its format or a
 * worse one in the folder's profile: a better one waits for a person), and
 * the small files left in the folder of a filed or removed book and in the
 * folders below it (companions), go into the recycle folder of the disk,
 * each recorded in import_recycle and book_import_removal, and the hourly
 * import.cleanup deletes them from there after import.recycle_retention, as
 * it does every recycled file.  A folder that Axis emptied so is removed by
 * one rmdir, then each folder above it that holds nothing then, never the
 * import folder itself; a folder above is never looked through.  A folder
 * that held files the look listed, all gone, and that held nothing for a
 * day, goes the same way; one that never held a file the look listed (an
 * empty mount point) stays.  Nothing is unlinked here.  Each file is the one
 * judged (its five values, and a second copy's SHA-256), reached through
 * descriptors that follow no link, at its name within the import folder;
 * one that changed is left, and looked at again.  A folder that holds a
 * book file, an archive, a name being written, or anything that changed
 * within the settle time is left as it is for now.  A person's Delete this
 * file goes the same way, setting or not.
 */

/* The most bytes of a small file that goes with a book: a larger one is not
 * one, and stays; a text file is a release's note only up to the smaller
 * bound (a longer one may be a book of its own). */
#define COMPANION_MAX_BYTES      (20 * 1024 * 1024)
#define COMPANION_TEXT_MAX_BYTES (64 * 1024)
/* The most names a folder's survey reads, all through: more, and the folder
 * is left as it is. */
#define TIDY_MAX_NAMES           1000
/* A filed file's folder is seen to for a day at most. */
#define TIDY_GIVE_UP_S           86400
/* A folder that held files the look listed, all gone, and that no move of
 * Axis's emptied, is removed once it held nothing for this long (its change
 * time). */
#define EMPTY_FOLDER_DAY_S       86400
/* A removal left 'moving' this long is not one under way (a removal moves
 * the file and records it at once): its record was cut short. */
#define REMOVAL_RECOVER_AFTER_S  300

/* The small files that go with a book, by the end of their names: images,
 * the book's metadata, a release's notes, links and checksums, and the
 * files of its download; and by their whole names, what a desktop leaves. */
static const gchar *const companion_endings[] = {
	".jpg", ".jpeg", ".png", ".gif", ".webp", ".opf", ".nfo", ".txt", ".url", ".sfv", ".md5", ".nzb", ".torrent",
	NULL
};

static const gchar *const companion_names[] = { "thumbs.db", ".ds_store", "desktop.ini", NULL };

/* A Mac's AppleDouble file ("._book.epub", "._cover.jpg"): what a Mac keeps
 * of another file's metadata, never a book. */
static gboolean
is_apple_double(const gchar *name)
{
	return name[0] == '.' && name[1] == '_' && name[2] != '\0';
}

/* A small file that goes with a book, of @size bytes. */
static gboolean
is_companion(
	const gchar *name,
	gint64       size
){
	g_autofree gchar *lower = g_ascii_strdown(name, -1);
	guint i;

	if (size < 0 || size > COMPANION_MAX_BYTES)
		return FALSE;
	if (is_apple_double(name))
		return TRUE;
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

/* rsync's temporary name of a file it copies: ".name.XXXXXX", the end six
 * letters or digits. */
static gboolean
is_rsync_temporary(const gchar *name)
{
	const gchar *dot = strrchr(name, '.');
	guint i;

	if (name[0] != '.' || dot == NULL || dot - name < 2 || strlen(dot + 1) != 6)
		return FALSE;
	for (i = 1; i <= 6; i++) {
		if (!g_ascii_isalnum(dot[i]))
			return FALSE;
	}
	return TRUE;
}

/* A name a program writes to first: ".part", "~" and the rest the look
 * passes by, a hidden one too, qBittorrent's ".!qB" and rsync's temporary
 * name. */
static gboolean
being_written(const gchar *name)
{
	gsize n = strlen(name);

	if (n >= 4 && g_ascii_strcasecmp(name + n - 4, ".!qb") == 0)
		return TRUE;
	if (is_rsync_temporary(name))
		return TRUE;
	return axis_import_watch_name_passed_by(name[0] == '.' && name[1] != '\0' ? name + 1 : name);
}

/* Where a file at @path (stored) of the import folder goes in the recycle
 * folder: the import folder's path on its disk and the file's folders, as
 * bytes (axis_volume_write_retire()'s @where), and the same stored, from
 * the disk's top. */
static gboolean
recycle_place(
	const Folder  *folder,
	const gchar   *path,
	gchar       ***where,
	gchar        **stored_dir
){
	g_autofree gchar *full = g_strdup_printf("%s/%s", folder->rel_path, path);
	g_auto(GStrv) parts = raw_parts(full);
	const gchar *slash = strrchr(full, '/');
	guint n;
	guint k;

	*where = NULL;
	*stored_dir = NULL;
	if (parts == NULL || (n = g_strv_length(parts)) < 2 || slash == NULL)
		return FALSE;
	*where = g_new0(gchar *, n);
	for (k = 0; k + 1 < n; k++)
		(*where)[k] = g_strdup(parts[k]);
	*stored_dir = g_strdup_printf(AXIS_VOLUME_RECYCLE_DIR "/%.*s", (gint)(slash - full), full);
	return TRUE;
}

/* The record of a removal finished, its file being in the recycle folder at
 * @recycle_path (stored, from the disk's top): kept there until the
 * cleanup's time, whatever became of the removal's own row (the file is in
 * the recycle folder, and import.cleanup deletes it from there), and, while
 * that row is there, its item gone with why and a second copy's book's
 * history.  A removal finished meanwhile is left as it is. */
static gboolean
finish_removal(
	Run          *run,
	const Folder *folder,
	gint64        recycle_id,
	const gchar  *recycle_path,
	GError      **error
){
	g_autoptr(AxisDbResult) what = NULL;
	g_autoptr(AxisDbResult) kept = NULL;
	g_autofree gchar *id = int_text(recycle_id);
	g_autofree gchar *retention = int_text(MAX(run->retention_s, 0));
	g_autofree gchar *when = axis_import_retention_words(run->retention_s);
	g_autofree gchar *shown = shown_path(recycle_path);
	g_autofree gchar *item_text = NULL;
	const gchar *params[4];
	const gchar *kind;
	gint64 item_id;
	gint64 book_id;
	gboolean ok;

	if (!axis_db_conn_begin(run->conn, error))
		return FALSE;
	params[0] = id;
	params[1] = recycle_path;
	params[2] = retention;
	ok = axis_db_conn_exec(run->conn, "UPDATE import_recycle SET state = 'kept', recycle_path = $2,"
		" remove_after = now() + $3::bigint * interval '1 second' WHERE id = $1::bigint AND state = 'moving'"
		" RETURNING id", 3, params, &kept, error);
	if (ok && axis_db_result_get_n_rows(kept) == 0) {
		axis_db_conn_rollback(run->conn, NULL);
		return TRUE;
	}
	ok = ok && axis_db_conn_exec(run->conn, "SELECT m.kind, coalesce(m.item_id, 0), m.path, m.by_user,"
		" coalesce(i.book_id, 0), i.format FROM book_import_removal m"
		" LEFT JOIN book_import_item i ON i.id = m.item_id WHERE m.recycle_id = $1::bigint", 1, params, &what,
		error);
	if (!ok) {
		axis_db_conn_rollback(run->conn, NULL);
		return FALSE;
	}
	if (axis_db_result_get_n_rows(what) != 1) {
		/* (Its import folder was removed meanwhile: the file is recorded in
		 * the recycle folder all the same.) */
		if (!axis_db_conn_commit(run->conn, error)) {
			axis_db_conn_rollback(run->conn, NULL);
			return FALSE;
		}
		run->report->removed++;
		return TRUE;
	}
	kind = axis_db_result_get_text(what, 0, 0);
	item_id = row_int(what, 0, 1);
	book_id = row_int(what, 0, 4);
	if (ok && item_id > 0) {
		g_autofree gchar *item = int_text(item_id);
		gboolean person = strcmp(kind, "person") == 0;
		const gchar *user = axis_db_result_get_text(what, 0, 3);

		item_text = person ? g_strdup_printf("Deleted by %s: Axis moved the file to the recycle folder of its disk "
			"(%s), and deletes it from there %s.", user != NULL ? user : "a person", shown, when) :
			g_strdup_printf("A second copy of a book that has a file: Axis moved it to the recycle folder of its "
			"disk (%s), and deletes it from there %s.", shown, when);
		params[0] = item;
		params[1] = person ? "deleted" : "second_copy";
		params[2] = item_text;
		params[3] = folder->cleanup ? "true" : "false";
		/* (Its folders are seen to after, as a filed file's are.) */
		ok = axis_db_conn_exec(run->conn, "UPDATE book_import_item SET state = 'gone',"
			" finished_at = coalesce(finished_at, now()), reason = $2, reason_text = left($3, 2000),"
			" tidy = $4::boolean, next_try_at = NULL, step = NULL, token = NULL, updated_at = now()"
			" WHERE id = $1::bigint AND claim_name IS NULL AND state NOT IN ('done', 'held', 'placing')", 4, params,
			NULL, error);
	}
	if (ok && strcmp(kind, "second_copy") == 0 && book_id > 0) {
		g_autoptr(AxisDbResult) title = NULL;
		g_autofree gchar *book = int_text(book_id);
		g_autofree gchar *from = shown_path(axis_db_result_get_text(what, 0, 2));
		const gchar *format_name = axis_db_result_get_text(what, 0, 5);
		AxisBookFormat format = AXIS_BOOK_FORMAT_NONE;

		if (format_name != NULL)
			(void)axis_book_format_from_name(format_name, &format);
		params[0] = book;
		ok = axis_db_conn_exec(run->conn, "SELECT title_id FROM book WHERE id = $1::bigint", 1, params, &title, error);
		if (ok && axis_db_result_get_n_rows(title) == 1) {
			gint64 title_id = row_int(title, 0, 0);
			g_autofree gchar *label = axis_books_label_of(run->conn, title_id, error);
			g_autofree gchar *text = NULL;

			ok = label != NULL;
			if (ok) {
				text = g_strdup_printf("A second copy, %s, was removed from the import folder %s (%s): Axis moved it "
					"to the recycle folder of its disk, and deletes it from there %s.", format != AXIS_BOOK_FORMAT_NONE ?
					axis_book_format_label(format) : "a book file", folder->name, from, when);
				ok = axis_books_store_event(run->conn, book_id, title_id, label, "copy_removed", text, NULL, 0, 0,
					error);
			}
		}
	}
	if (ok)
		ok = axis_db_conn_commit(run->conn, error);
	if (!ok) {
		axis_db_conn_rollback(run->conn, NULL);
		return FALSE;
	}
	run->report->removed++;
	return TRUE;
}

typedef enum
{
	SETTLED_UNKNOWN,	/* neither place could be looked at: next time */
	SETTLED_KEPT,		/* in the recycle folder: recorded */
	SETTLED_FORGOTTEN,	/* at its place: nothing moved, the row forgotten */
	SETTLED_GONE		/* in neither place */
} Settled;

/* A removal left 'moving' (a stop, or a move that failed), settled by where
 * its file's inode is now: in the recycle folder (its inode and size, with
 * other names elsewhere or not: a file a download client links to keeps
 * its other name), its record is finished; at its place, nothing moved and
 * the row is forgotten; in neither (both looked at), the row says it is
 * gone, unless @refused (the move was refused just now, so it was not made,
 * and the row is forgotten).  Nothing moves. */
static gboolean
settle_removal(
	Run              *run,
	const Folder     *folder,
	AxisVolumeGuard  *guard,
	gint64            recycle_id,
	const gchar      *original,
	gint64            inode,
	gint64            size,
	gboolean          refused,
	Settled          *settled,
	GError          **error
){
	g_auto(GStrv) parts = raw_parts(original);
	g_autofree gchar *found = NULL;
	g_autofree gchar *id = int_text(recycle_id);
	guint64 dev = axis_volume_guard_get_dev(guard);
	gint top = axis_volume_guard_get_fd(guard);
	gboolean looked_recycle;
	gboolean looked_place;
	gboolean in_place = FALSE;
	struct stat st;
	const gchar *params[1];
	guint n;
	gint dir;

	*settled = SETTLED_UNKNOWN;
	if (parts == NULL || (n = g_strv_length(parts)) == 0 || inode <= 0)
		return TRUE;
	looked_recycle = recycled_find(guard, original, inode, size, &found);
	if (found != NULL) {
		if (!finish_removal(run, folder, recycle_id, found, error))
			return FALSE;
		*settled = SETTLED_KEPT;
		return TRUE;
	}
	dir = open_raw_below(top, parts, n - 1, dev);
	looked_place = dir >= 0 || errno == ENOENT;
	if (dir >= 0) {
		if (fstatat(dir, parts[n - 1], &st, AT_SYMLINK_NOFOLLOW) == 0)
			in_place = S_ISREG(st.st_mode) && (gint64)st.st_ino == inode;
		else if (errno != ENOENT)
			looked_place = FALSE;
		close(dir);
	}
	params[0] = id;
	if (in_place || (refused && looked_recycle)) {
		*settled = SETTLED_FORGOTTEN;
		return axis_db_conn_exec(run->conn, "DELETE FROM import_recycle WHERE id = $1::bigint AND state = 'moving'", 1,
			params, NULL, error);
	}
	if (!looked_recycle || !looked_place || !axis_volume_guard_check(guard, NULL))
		return TRUE;
	*settled = SETTLED_GONE;
	g_warning("books: a file moved out of the import folder %s is neither in the recycle folder nor at its place",
		folder->name);
	return axis_db_conn_exec(run->conn, "UPDATE import_recycle SET state = 'gone', removed_at = now(),"
		" note = 'Neither in the recycle folder nor at its place in the import folder after its move was cut short.'"
		" WHERE id = $1::bigint AND state = 'moving'", 1, params, NULL, error);
}

typedef enum
{
	REMOVAL_DONE,		/* in the recycle folder, recorded */
	REMOVAL_FILE_CHANGED,	/* the file at the name is not the one judged: left, to be read again */
	REMOVAL_ROW_CHANGED,	/* its row changed, or a removal of it is under way: left as it is */
	REMOVAL_VERDICT,	/* a second copy that its book's file no longer makes one: *why and *verdict say why */
	REMOVAL_GONE,		/* not at its name */
	REMOVAL_FAILED,		/* the disk refused: left, *why says why */
	REMOVAL_WAITS,		/* a second copy that Axis does not know to be one now: left, *why says why */
	REMOVAL_STOPPED		/* a test stopped the run */
} RemovalOutcome;

/* A file to move out of the import folder. */
typedef struct
{
	const gchar           *kind;	/* "second_copy", "companion" or "person" */
	gint64                 item_id;	/* 0 for a companion */
	const Item            *item;	/* a second copy's, judged again before its move */
	const gchar           *path;	/* stored, below the import folder's top */
	AxisImportWatchValues  values;	/* as judged */
	const gchar           *sha256;	/* (nullable) as read, compared too */
	const gchar           *user;	/* a person's */
} Removal;

/* Why a second copy waits, said of the rule that did not hold
 * (axis_books_copy_of()), in the words of the import folder's page. */
static const gchar *
copy_why(AxisBooksCopy copy)
{
	switch (copy) {
	case AXIS_BOOKS_COPY_SAYS_NOTHING:
		return "it does not give a title and an author of its own, inside it, and its name and its folders are not "
			"enough to tell";
	case AXIS_BOOKS_COPY_AUTHOR:
		return "none of the authors that it gives is one of the book's";
	case AXIS_BOOKS_COPY_OWN_SILENT:
		return "the file that Axis has gives no title of its own to compare it with";
	case AXIS_BOOKS_COPY_TITLE:
		return "its title is not the one of the file that Axis has: it may be another part, volume, edition or book";
	case AXIS_BOOKS_COPY_LANGUAGE:
		return "it is in another language than the file that Axis has";
	case AXIS_BOOKS_COPY_YES:
	default:
		return "it is clearly longer than the file that Axis has, which may be a sample or cut short";
	}
}

/* The length of the book's file @old, open as @name in @dir, as
 * axis_book_file_inside() tells it (0: not told): only while it is the file
 * that was seen. */
static guint
own_pages(
	const AxisBooksImportOld *old,
	gint                      dir,
	const gchar              *name
){
	g_autoptr(AxisBookFileInside) inside = NULL;
	struct stat st;
	gint fd = openat(dir, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);

	if (fd < 0)
		return 0;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || (guint64)st.st_ino != old->ino ||
	    (guint64)st.st_size != old->size) {
		close(fd);
		return 0;
	}
	inside = axis_book_file_inside_fd(old->format, fd, (guint64)st.st_size);
	close(fd);
	return inside->pages;
}

/*
 * (Attack on Books, part A, findings 1 and 2; design.md section 7, "Which
 * second copy goes by itself".)  Whether the second copy @item may go to the
 * recycle folder by itself: only when Axis knows that it is a copy of a file
 * of its book that it sees on its disk now.  Each of @files (present_files():
 * what the library's index lists) is looked at on its disk, under the disk's
 * read guard, never through a link, as Force import looks at them
 * (old_look()); and the copy is that file when its SHA-256 is the one
 * recorded of it, or when what the two say of themselves make it a copy
 * (axis_books_copy_of(), axis_books_copy_longer()).  The match that filed the
 * book is not enough: it may take a sequel, a part or a translation for the
 * book.
 *
 * *@why: %NULL when the copy may go; else why it waits, a sentence for its
 * card.  In the transaction of the removal, the book held.
 */
static gboolean
copy_verdict(
	Run          *run,
	const Item   *item,
	GPtrArray    *files,
	gchar       **why,
	GError      **error
){
	g_autoptr(AxisDbResult) book = NULL;
	g_autoptr(AxisDbResult) credits = NULL;
	g_autoptr(AxisDbResult) own = NULL;
	g_autoptr(GPtrArray) families = g_ptr_array_new_with_free_func(g_free);
	g_autofree gchar *unseen = NULL;
	g_autofree gchar *unseen_why = NULL;
	g_autofree gchar *unseen_root = NULL;
	g_autofree gchar *id = int_text(item->book_id);
	g_autofree gchar *first = NULL;
	const AxisBooksImportOld *shown = NULL;
	AxisBooksCopy best = AXIS_BOOKS_COPY_SAYS_NOTHING;
	AxisBooksCopySaid copy;
	const gchar *params[1];
	guint seen = 0;
	guint i;
	guint j;

	*why = NULL;
	params[0] = id;
	if (!axis_db_conn_exec(run->conn, "SELECT t.title, t.subtitle FROM book b JOIN meta_title t ON t.id = b.title_id"
	        " WHERE b.id = $1::bigint", 1, params, &book, error) ||
	    !axis_db_conn_exec(run->conn, "SELECT a.name FROM book b JOIN meta_book_credit c ON c.title_id = b.title_id"
	        " JOIN meta_book_author a ON a.id = c.author_id WHERE b.id = $1::bigint AND c.role = 'author'"
	        " ORDER BY c.position LIMIT 20", 1, params, &credits, error) ||
	    !axis_db_conn_exec(run->conn, "SELECT file_id, sha256, said_title, said_authors, said_language"
	        " FROM book_file WHERE book_id = $1::bigint ORDER BY file_id LIMIT 200", 1, params, &own, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(credits); i++)
		axis_books_add_family(families, axis_db_result_get_text(credits, i, 0));
	copy.title = item->said_title;
	copy.authors = item->said_authors;
	copy.language = item->said_language;
	for (i = 0; i < files->len; i++) {
		const AxisBooksImportOld *old = g_ptr_array_index(files, i);
		g_autoptr(AxisVolumeGuard) guard = NULL;
		g_autoptr(GError) local = NULL;
		g_autofree gchar *name = NULL;
		AxisBooksCopySaid said;
		AxisBooksCopy verdict;
		OldLook look = OLD_UNSEEN;
		gint dir = -1;

		guard = axis_volume_guard_acquire(run->self->storage, old->volume_id, AXIS_VOLUME_INTENT_READ, &local);
		if (guard != NULL)
			look = old_look(guard, old, OLD_BY_INODE, &dir, &name, NULL, &local);
		if (look != OLD_THERE) {
			if (unseen == NULL) {
				g_autofree gchar *words = old_words(old);
				g_autofree gchar *problem = local != NULL ? why_of(local) : NULL;

				unseen = g_strdup_printf("%s: %s", old->root_name != NULL ? old->root_name : "a library folder", words);
				unseen_why = g_strdup(look == OLD_GONE ? "it is not there" : look == OLD_CHANGED ? "another file is at "
					"its place" : problem != NULL ? problem : "its disk cannot be read");
				unseen_root = g_strdup(old->root_name != NULL ? old->root_name : "");
			}
			continue;
		}
		seen++;
		for (j = 0; j < axis_db_result_get_n_rows(own) && row_int(own, j, 0) != old->file_id; j++)
			;
		if (j == axis_db_result_get_n_rows(own)) {
			close(dir);
			continue;
		}
		/* The very bytes of the book's file. */
		if (item->sha256 != NULL && g_strcmp0(axis_db_result_get_text(own, j, 1), item->sha256) == 0) {
			close(dir);
			return TRUE;
		}
		said.title = axis_db_result_get_text(own, j, 2);
		said.authors = axis_db_result_get_text(own, j, 3);
		said.language = axis_db_result_get_text(own, j, 4);
		verdict = axis_books_copy_of(&copy, &said, axis_db_result_get_text(book, 0, 0), axis_db_result_get_text(book,
			0, 1), families);
		if (verdict == AXIS_BOOKS_COPY_YES &&
		    !axis_books_copy_longer(item->format, item->pages, old->format, own_pages(old, dir, name))) {
			close(dir);
			return TRUE;
		}
		close(dir);
		/* (A copy that is clearly longer is AXIS_BOOKS_COPY_YES here.) */
		if (shown == NULL || verdict > best) {
			best = verdict;
			shown = old;
		}
	}
	if (seen == 0) {
		*why = g_strdup_printf("This book has a file in the library's index, %s, but Axis cannot see it on its disk "
			"now: %s. So this file may be the only copy of the book there is, and Axis does not move it to the "
			"recycle folder. Scan the library folder %s, then try again: Axis looks at this file again by itself once "
			"the library's files change, and in an hour. Until then this file stays here.", unseen != NULL ? unseen :
			"a file", unseen_why !=
			NULL ? unseen_why : "its disk cannot be read", unseen_root != NULL ? unseen_root : "");
		return TRUE;
	}
	first = shown != NULL ? old_words(shown) : g_strdup("a file");
	*why = g_strdup_printf("This book already has a file (%s: %s), and Axis gives a book one file and never replaces "
		"it by itself. Axis does not move this file to the recycle folder by itself, since it does not know that it "
		"is a copy of that one: %s. Select Force import to file it in place of the book's file, delete it if you do "
		"not want it, or dismiss it.", shown != NULL && shown->root_name != NULL ? shown->root_name : "Books", first,
		copy_why(best));
	return TRUE;
}

/* Moves one file into the recycle folder of its disk: the very file judged,
 * at its name (a link or anything but a regular file is never touched), its
 * move recorded before it is made and finished after.  An item's, only
 * while its row is as judged (its lock taken first, then looked at, so that
 * a person's Delete and the clean-up's removal of one file are one), its
 * import folder still one, and a second copy only while its book's file
 * still makes it one (*@verdict and *@why: the reason and text it stops
 * with when not). */
static gboolean
remove_file(
	Run              *run,
	const Folder     *folder,
	AxisVolumeGuard  *guard,
	gint              top,
	const Removal    *r,
	RemovalOutcome   *outcome,
	gchar           **why,
	gchar           **verdict,
	GError          **error
){
	g_autoptr(GError) local = NULL;
	g_autoptr(AxisDbResult) made = NULL;
	g_autofree gchar *name = NULL;
	g_autofree gchar *original = g_strdup_printf("%s/%s", folder->rel_path, r->path);
	g_autofree gchar *stored_dir = NULL;
	g_autofree gchar *recycle_name = NULL;
	g_autofree gchar *recycle_id_text = NULL;
	g_autofree gchar *root = int_text(folder->root_id);
	g_autofree gchar *volume = int_text(folder->volume_id);
	g_autofree gchar *item = int_text(r->item_id);
	g_autofree gchar *dev = int_text((gint64)r->values.dev);
	g_autofree gchar *ino = int_text((gint64)r->values.ino);
	g_autofree gchar *size = int_text((gint64)r->values.size);
	g_autofree gchar *mtime = int_text(r->values.mtime_ns);
	g_autofree gchar *ctime = int_text(r->values.ctime_ns);
	g_auto(GStrv) where = NULL;
	AxisImportWatchValues now;
	struct stat st;
	const gchar *params[8];
	gint dir = -1;
	gint fd;

	*outcome = REMOVAL_FAILED;
	*why = NULL;
	if (verdict != NULL)
		*verdict = NULL;
	if (!recycle_place(folder, r->path, &where, &stored_dir)) {
		*outcome = REMOVAL_ROW_CHANGED;
		return TRUE;
	}
	/* 1. The file judged, at its name. */
	fd = axis_import_watch_open(top, r->path, &dir, &name, &st, &local);
	if (fd < 0) {
		close_fd(&dir);
		if (g_error_matches(local, G_IO_ERROR, G_IO_ERROR_NOT_FOUND))
			*outcome = REMOVAL_GONE;
		else if (g_error_matches(local, G_IO_ERROR, G_IO_ERROR_NOT_REGULAR_FILE))
			*outcome = REMOVAL_FILE_CHANGED;
		else
			*why = g_strdup(local->message);
		return TRUE;
	}
	axis_import_watch_values_of(&st, &now);
	if (!axis_import_watch_values_equal(&now, &r->values)) {
		close(fd);
		close_fd(&dir);
		*outcome = REMOVAL_FILE_CHANGED;
		return TRUE;
	}
	if (r->sha256 != NULL) {
		gboolean same = FALSE;

		if (!axis_import_watch_same(fd, &r->values, r->sha256, &same, &local)) {
			close(fd);
			close_fd(&dir);
			*why = g_strdup(local->message);
			return TRUE;
		}
		if (!same) {
			close(fd);
			close_fd(&dir);
			*outcome = REMOVAL_FILE_CHANGED;
			return TRUE;
		}
	}
	close(fd);

	/* 2. The move recorded before it is made: while the folder is an import
	 * folder (its row shared, as a move holds it: it is neither removed nor
	 * given another kind meanwhile), and an item's only while its row is as
	 * judged and no other removal of it is under way.  The item's lock is
	 * taken first, and its row looked at after, in a statement of its own
	 * (which sees what a removal that held the lock committed). */
	if (!axis_db_conn_begin(run->conn, error)) {
		close_fd(&dir);
		return FALSE;
	}
	{
		g_autoptr(AxisDbResult) import = NULL;

		params[0] = root;
		if (!axis_db_conn_exec(run->conn, "SELECT 1 FROM library_root WHERE id = $1::bigint AND mode = 'import'"
		        " FOR SHARE", 1, params, &import, error)) {
			axis_db_conn_rollback(run->conn, NULL);
			close_fd(&dir);
			return FALSE;
		}
		if (axis_db_result_get_n_rows(import) != 1) {
			axis_db_conn_rollback(run->conn, NULL);
			close_fd(&dir);
			*outcome = REMOVAL_ROW_CHANGED;
			return TRUE;
		}
	}
	if (r->item_id > 0) {
		g_autoptr(AxisDbResult) locked = NULL;
		g_autoptr(AxisDbResult) held = NULL;
		gboolean copy = strcmp(r->kind, "second_copy") == 0;

		params[0] = item;
		params[1] = root;
		if (!axis_db_conn_exec(run->conn, "SELECT 1 FROM book_import_item WHERE id = $1::bigint"
		        " AND root_id = $2::bigint FOR UPDATE", 2, params, &locked, error)) {
			axis_db_conn_rollback(run->conn, NULL);
			close_fd(&dir);
			return FALSE;
		}
		params[2] = dev;
		params[3] = ino;
		params[4] = size;
		params[5] = mtime;
		params[6] = ctime;
		params[7] = strcmp(r->kind, "person") == 0 ? "{waiting,duplicate,refused}" : "{duplicate}";
		if (axis_db_result_get_n_rows(locked) == 1 &&
		    !axis_db_conn_exec(run->conn, copy ? "SELECT 1 FROM book_import_item i WHERE i.id = $1::bigint"
		        " AND i.root_id = $2::bigint AND i.claim_name IS NULL AND i.state = ANY ($8::text[])"
		        " AND i.reason = 'has_file' AND i.copy_judged"
		        " AND i.dev = $3::bigint AND i.inode = $4::bigint AND i.size_bytes = $5::bigint"
		        " AND i.mtime_ns = $6::bigint AND i.ctime_ns = $7::bigint AND NOT EXISTS (SELECT 1"
		        "  FROM book_import_removal m JOIN import_recycle c ON c.id = m.recycle_id WHERE m.item_id = i.id"
		        "  AND c.state = 'moving')" :
		        "SELECT 1 FROM book_import_item i WHERE i.id = $1::bigint"
		        " AND i.root_id = $2::bigint AND i.claim_name IS NULL AND i.state = ANY ($8::text[])"
		        " AND i.dev = $3::bigint AND i.inode = $4::bigint AND i.size_bytes = $5::bigint"
		        " AND i.mtime_ns = $6::bigint AND i.ctime_ns = $7::bigint AND NOT EXISTS (SELECT 1"
		        "  FROM book_import_removal m JOIN import_recycle c ON c.id = m.recycle_id WHERE m.item_id = i.id"
		        "  AND c.state = 'moving')", 8, params, &held, error)) {
			axis_db_conn_rollback(run->conn, NULL);
			close_fd(&dir);
			return FALSE;
		}
		if (axis_db_result_get_n_rows(locked) != 1 || axis_db_result_get_n_rows(held) != 1) {
			axis_db_conn_rollback(run->conn, NULL);
			close_fd(&dir);
			*outcome = REMOVAL_ROW_CHANGED;
			return TRUE;
		}
		/* A second copy: judged again, its book held, by the book's files
		 * now (a better format than the book's file is never removed); and
		 * only while one of them is seen on its disk now, and Axis knows the
		 * copy to be a copy of it (copy_verdict()). */
		if (copy && r->item != NULL) {
			g_autoptr(GPtrArray) files = NULL;
			g_autofree gchar *reason = NULL;
			g_autofree gchar *text = NULL;
			g_autofree gchar *waits = NULL;

			if (!book_refusal(run, folder, r->item, TRUE, &reason, &text, error) ||
			    (g_strcmp0(reason, "has_file") == 0 && !present_files(run->conn, r->item->book_id, &files, error))) {
				axis_db_conn_rollback(run->conn, NULL);
				close_fd(&dir);
				return FALSE;
			}
			if (g_strcmp0(reason, "has_file") != 0 || files == NULL) {
				axis_db_conn_rollback(run->conn, NULL);
				close_fd(&dir);
				*outcome = REMOVAL_VERDICT;
				*why = g_steal_pointer(&text);
				if (verdict != NULL)
					*verdict = g_steal_pointer(&reason);
				return TRUE;
			}
			if (!copy_verdict(run, r->item, files, &waits, error)) {
				axis_db_conn_rollback(run->conn, NULL);
				close_fd(&dir);
				return FALSE;
			}
			if (waits != NULL) {
				axis_db_conn_rollback(run->conn, NULL);
				close_fd(&dir);
				*outcome = REMOVAL_WAITS;
				*why = g_steal_pointer(&waits);
				return TRUE;
			}
		}
	}
	params[0] = volume;
	params[1] = original;
	params[2] = ino;
	params[3] = size;
	if (!axis_db_conn_exec(run->conn, "INSERT INTO import_recycle (volume_id, original_path, inode, size, how, state)"
	        " VALUES ($1::bigint, $2, $3::bigint, $4::bigint, 'moved', 'moving') RETURNING id", 4, params, &made,
	        error)) {
		axis_db_conn_rollback(run->conn, NULL);
		close_fd(&dir);
		return FALSE;
	}
	recycle_id_text = int_text(row_int(made, 0, 0));
	params[0] = root;
	params[1] = item;
	params[2] = recycle_id_text;
	params[3] = r->kind;
	params[4] = r->path;
	params[5] = r->user;
	if (!axis_db_conn_exec(run->conn, "INSERT INTO book_import_removal (root_id, item_id, recycle_id, kind, path,"
	        " by_user) VALUES ($1::bigint, nullif($2::bigint, 0), $3::bigint, $4, $5, $6)", 6, params, NULL, error)) {
		axis_db_conn_rollback(run->conn, NULL);
		close_fd(&dir);
		return FALSE;
	}
	if (!hook("record", r->item_id)) {
		axis_db_conn_rollback(run->conn, NULL);
		close_fd(&dir);
		*outcome = REMOVAL_STOPPED;
		return TRUE;
	}
	if (!axis_db_conn_commit(run->conn, error)) {
		axis_db_conn_rollback(run->conn, NULL);
		close_fd(&dir);
		return FALSE;
	}
	if (!hook("remove", r->item_id)) {
		close_fd(&dir);
		*outcome = REMOVAL_STOPPED;
		return TRUE;
	}

	/* 3. The move: a rename into the recycle folder that never replaces a
	 * name, of the inode judged. */
	if (!axis_volume_write_retire(guard, dir, name, r->values.ino, (const gchar *const *)where, run->dir_mode,
	        AXIS_VOLUME_RETIRE_MOVE, &recycle_name, &local)) {
		Settled settled = SETTLED_UNKNOWN;

		close_fd(&dir);
		if (g_error_matches(local, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED))
			g_message("books: %s of the import folder %s changed since Axis judged it, so it stays: %s", r->path,
				folder->name, local->message);
		else
			g_warning("books: %s of the import folder %s was not moved to the recycle folder: %s", r->path,
				folder->name, local->message);
		if (!settle_removal(run, folder, guard, row_int(made, 0, 0), original, (gint64)r->values.ino,
		        (gint64)r->values.size, TRUE, &settled, error))
			return FALSE;
		if (settled == SETTLED_KEPT)
			*outcome = REMOVAL_DONE;
		else if (g_error_matches(local, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED))
			*outcome = REMOVAL_FILE_CHANGED;
		else
			*why = g_strdup(local->message);
		return TRUE;
	}
	close_fd(&dir);
	if (!hook("removed", r->item_id)) {
		*outcome = REMOVAL_STOPPED;
		return TRUE;
	}

	/* 4. Its record finished. */
	{
		g_autoptr(GString) stored = g_string_new(stored_dir);

		g_string_append_c(stored, '/');
		axis_library_name_encode(stored, recycle_name, strlen(recycle_name));
		if (!finish_removal(run, folder, row_int(made, 0, 0), stored->str, error))
			return FALSE;
		g_message("books: %s of the import folder %s was moved to the recycle folder as %s (%s)", r->path,
			folder->name, stored->str, r->kind);
	}
	*outcome = REMOVAL_DONE;
	return TRUE;
}

/* The removals of the folder left 'moving' by a run that stopped, settled
 * (settle_removal()): a stop never moves a file twice, and never leaves one
 * in the recycle folder that no row records. */
static gboolean
removals_recover(
	Run              *run,
	const Folder     *folder,
	AxisVolumeGuard  *guard,
	GError          **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *root = int_text(folder->root_id);
	g_autofree gchar *volume = int_text(folder->volume_id);
	g_autofree gchar *before = us_text(run->now - (gint64)REMOVAL_RECOVER_AFTER_S * G_USEC_PER_SEC);
	const gchar *params[3];
	guint i;

	params[0] = root;
	params[1] = volume;
	params[2] = before;
	if (!axis_db_conn_exec(run->conn, "SELECT c.id, c.original_path, c.inode, c.size FROM book_import_removal m"
	        " JOIN import_recycle c ON c.id = m.recycle_id WHERE m.root_id = $1::bigint AND c.volume_id = $2::bigint"
	        " AND c.state = 'moving' AND c.retired_at <= to_timestamp($3::double precision) ORDER BY c.id LIMIT 200",
	        3, params, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		Settled settled = SETTLED_UNKNOWN;

		if (!settle_removal(run, folder, guard, row_int(rows, i, 0), axis_db_result_get_text(rows, i, 1),
		        row_int(rows, i, 2), row_int(rows, i, 3), FALSE, &settled, error))
			return FALSE;
		if (settled == SETTLED_KEPT)
			g_message("books: a file moved out of the import folder %s was in the recycle folder with its record "
				"unfinished; the record is finished now", folder->name);
	}
	return TRUE;
}

/* A second copy whose move the disk refused: said on its row, and tried
 * again an hour on. */
static gboolean
copy_kept(
	Run          *run,
	const Item   *item,
	const gchar  *why,
	GError      **error
){
	g_autofree gchar *id = int_text(item->id);
	g_autofree gchar *next = us_text(run->now + (gint64)AXIS_BOOKS_IMPORT_FAILED_RETRY_S * G_USEC_PER_SEC);
	g_autofree gchar *full = g_strdup_printf("This book already has a file, and this file is a second copy, but Axis "
		"could not move it to the recycle folder of its disk (%s). It tries again in an hour; meanwhile, you can "
		"delete it, dismiss it, or select Force import to file it in place of the book's file.", why);
	g_autofree gchar *text = g_utf8_make_valid(full, -1);
	const gchar *params[3];

	params[0] = id;
	params[1] = text;
	params[2] = next;
	return axis_db_conn_exec(run->conn, "UPDATE book_import_item SET reason_text = left($2, 2000),"
		" next_try_at = to_timestamp($3::double precision), updated_at = now() WHERE id = $1::bigint"
		" AND state = 'duplicate'", 3, params, NULL, error);
}

/* A second copy that Axis does not know to be one now (copy_verdict()):
 * said on its row, and judged again once a file of its book changes in the
 * library's index (second_copies_run()), or an hour on. */
static gboolean
copy_waits(
	Run          *run,
	const Item   *item,
	const gchar  *why,
	GError      **error
){
	g_autofree gchar *id = int_text(item->id);
	g_autofree gchar *next = us_text(run->now + (gint64)AXIS_BOOKS_IMPORT_FAILED_RETRY_S * G_USEC_PER_SEC);
	g_autofree gchar *text = g_utf8_make_valid(why, -1);
	const gchar *params[3];

	params[0] = id;
	params[1] = text;
	params[2] = next;
	return axis_db_conn_exec(run->conn, "UPDATE book_import_item SET reason_text = left($2, 2000),"
		" next_try_at = to_timestamp($3::double precision), waiting_since = coalesce(waiting_since, now()),"
		" updated_at = now() WHERE id = $1::bigint AND state = 'duplicate' AND reason = 'has_file'", 3, params, NULL,
		error);
}

/* The second copies of the folder's books (the clean-up's rule 2): each a
 * file checked, matched with the certainty a move needs (one book found, or
 * a person's choice), and refused only because its book has a file of its
 * own now, of the copy's format or a better one in the folder's profile
 * (judged again, the book held, right before the move: a better format
 * than the book's file waits for a person); never a file whose book waits
 * for a file handed over.  It goes only while a file of its book is seen on
 * its disk and Axis knows the copy to be a copy of it (copy_verdict()); one
 * that waits so is judged again an hour on, or once a file of its book
 * changes in the library's index (a scan found it gone, say: then it is
 * filed as the book's file).  A second copy judged otherwise (before this
 * clean-up was built, or while it was off) is identified again first. */
static gboolean
second_copies_run(
	Run              *run,
	const Folder     *folder,
	AxisVolumeGuard  *guard,
	gint              top,
	GError          **error
){
	g_autoptr(AxisDbResult) copies = NULL;
	g_autofree gchar *root = int_text(folder->root_id);
	g_autofree gchar *now = us_text(run->now);
	const gchar *params[2];
	guint done = 0;
	guint i;

	params[0] = root;
	params[1] = now;
	/* (The check's record is kept: only the book is found again.) */
	if (!axis_db_conn_exec(run->conn, "UPDATE book_import_item SET state = 'identifying', book_id = NULL,"
	        " reason = NULL, reason_text = NULL, candidates = NULL, tries = 0, next_try_at = NULL,"
	        " waiting_since = NULL, updated_at = now() WHERE root_id = $1::bigint AND kind = 'book'"
	        " AND state = 'duplicate' AND reason = 'has_file' AND NOT copy_judged AND claim_name IS NULL"
	        " AND sha256 IS NOT NULL", 1, params, NULL, error))
		return FALSE;
	if (!axis_db_conn_exec(run->conn, ITEM_COLUMNS " WHERE root_id = $1::bigint AND kind = 'book'"
	        " AND state = 'duplicate' AND reason = 'has_file' AND copy_judged AND claim_name IS NULL"
	        " AND sha256 IS NOT NULL AND book_id IS NOT NULL"
	        " AND (((next_try_at IS NULL OR next_try_at <= to_timestamp($2::double precision))"
	        "  AND EXISTS (SELECT 1 FROM book_file f JOIN library_file lf ON lf.id = f.file_id"
	        "  WHERE f.book_id = book_import_item.book_id AND lf.state = 'present'))"
	        " OR EXISTS (SELECT 1 FROM book_file f JOIN library_file lf ON lf.id = f.file_id"
	        "  WHERE f.book_id = book_import_item.book_id AND greatest(f.linked_at, lf.content_changed_at, lf.moved_at,"
	        "  lf.suspected_at, lf.missing_at) > book_import_item.updated_at))"
	        " ORDER BY path, id LIMIT 200", 2, params, &copies, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(copies) && !run->stopped; i++) {
		g_autoptr(Item) item = item_of(copies, i);
		g_autofree gchar *why = NULL;
		g_autofree gchar *verdict = NULL;
		g_autofree gchar *id = int_text(item->id);
		RemovalOutcome outcome;
		Removal r;

		if (done > 0 && g_get_monotonic_time() >= run->deadline)
			break;
		memset(&r, 0, sizeof(r));
		r.kind = "second_copy";
		r.item_id = item->id;
		r.item = item;
		r.path = item->path;
		r.values = item->values;
		r.sha256 = item->sha256;
		if (!remove_file(run, folder, guard, top, &r, &outcome, &why, &verdict, error))
			return FALSE;
		done++;
		switch (outcome) {
		case REMOVAL_FILE_CHANGED:
			/* Read again: it is not the file that was judged. */
			if (!item_resettle(run, item, NULL, error))
				return FALSE;
			break;
		case REMOVAL_VERDICT:
			params[0] = id;
			if (verdict == NULL) {
				/* Its book has no file now: it is moved as a file of its own. */
				if (!axis_db_conn_exec(run->conn, "UPDATE book_import_item SET state = 'identifying', reason = NULL,"
				        " reason_text = NULL, waiting_since = NULL, next_try_at = NULL, copy_judged = false,"
				        " updated_at = now() WHERE id = $1::bigint AND state = 'duplicate' AND claim_name IS NULL", 1, params,
				        NULL, error))
					return FALSE;
			} else if (!item_stop(run, item, refusal_state(verdict), verdict, why, error)) {
				return FALSE;
			}
			break;
		case REMOVAL_FAILED:
			if (!copy_kept(run, item, why != NULL ? why : "the disk refused", error))
				return FALSE;
			break;
		case REMOVAL_WAITS:
			if (!copy_waits(run, item, why, error))
				return FALSE;
			break;
		case REMOVAL_STOPPED:
			run->stopped = TRUE;
			break;
		case REMOVAL_ROW_CHANGED:
			/* (Its row is a person's, or changed meanwhile: as it is, and
			 * the next run looks again.) */
		case REMOVAL_DONE:
		case REMOVAL_GONE:
		default:
			break;
		}
	}
	return TRUE;
}

/* The change time of @st, in microseconds. */
static gint64
changed_us(const struct stat *st)
{
	return (gint64)st->st_ctim.tv_sec * G_USEC_PER_SEC + st->st_ctim.tv_nsec / 1000;
}

/* The folder @path (stored, below the top) removed when it holds nothing,
 * by one rmdir that the system refuses for a folder holding anything: only
 * the folder @ino when that is not 0, and, when @min_age_us is not 0, only
 * once nothing in it came or went for that long (a folder a person may have
 * just made; 0: a folder Axis emptied, removed at once).  *@removed: it
 * was. */
static gboolean
remove_empty(
	Run              *run,
	const Folder     *folder,
	AxisVolumeGuard  *guard,
	const gchar      *path,
	guint64           ino,
	gint64            min_age_us,
	gboolean         *removed
){
	g_autoptr(GError) local = NULL;
	const gchar *slash = strrchr(path, '/');
	g_autofree gchar *parent = slash != NULL ? g_strndup(path, (gsize)(slash - path)) : g_strdup("");
	g_autofree gchar *name = decoded(slash != NULL ? slash + 1 : path);
	AxisVolumeFolderOutcome outcome = AXIS_VOLUME_FOLDER_GONE;
	struct stat st;
	gint saved = 0;
	gint dir = -1;

	*removed = FALSE;
	if (name == NULL || name[0] == '\0' ||
	    axis_storage_open_dir_beneath(axis_volume_guard_get_fd(guard), folder->rel_path, parent, &dir, &saved) !=
	    AXIS_STORAGE_OPEN_OK)
		return TRUE;
	if (fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW) != 0 || !S_ISDIR(st.st_mode) ||
	    (ino != 0 && (guint64)st.st_ino != ino) || (min_age_us > 0 && now_us() - changed_us(&st) < min_age_us)) {
		close(dir);
		return TRUE;
	}
	if (!axis_volume_write_remove_empty_folder(guard, dir, name, (guint64)st.st_ino, &outcome, &local))
		g_warning("books: the folder %s of the import folder %s was not removed: %s", path, folder->name,
			local->message);
	close(dir);
	*removed = outcome == AXIS_VOLUME_FOLDER_REMOVED && local == NULL;
	if (*removed) {
		g_autofree gchar *shown = shown_path(path);

		run->report->folders_removed++;
		g_message("books: the empty folder %s of the import folder %s was removed", shown, folder->name);
	}
	return TRUE;
}

/* @path removed when it holds nothing (remove_empty()), then each folder
 * above it that holds nothing then (Axis emptied it: at once), up to the
 * import folder's top, which stays.  A folder above is only ever removed so,
 * never looked through. */
static void
remove_empty_up(
	Run              *run,
	const Folder     *folder,
	AxisVolumeGuard  *guard,
	const gchar      *path,
	guint64           ino,
	gint64            min_age_us
){
	g_autofree gchar *at = g_strdup(path);
	gboolean removed = TRUE;

	while (removed && at[0] != '\0') {
		gchar *slash;

		(void)remove_empty(run, folder, guard, at, ino, min_age_us, &removed);
		/* (A folder above one Axis removed: Axis emptied it.) */
		ino = 0;
		min_age_us = 0;
		slash = strrchr(at, '/');
		if (slash == NULL)
			break;
		*slash = '\0';
	}
}

/* A small file to move, found by a folder's survey. */
typedef struct
{
	gchar                 *path;
	AxisImportWatchValues  values;
} Leftover;

static void
leftover_free(Leftover *leftover)
{
	g_free(leftover->path);
	g_free(leftover);
}

/* What a folder holds, all through. */
typedef struct
{
	Run       *run;
	guint64    dev;
	gint64     at;	/* us: when the survey began */
	GPtrArray *leftovers;	/* Leftover: the settled small files that go with a book */
	GPtrArray *folders;	/* gchar *: the folders in it, each after those inside it */
	guint      names;
	gboolean   blocked;	/* a book file, an archive, a folder not read: as it is */
	gboolean   later;	/* a name being written, or anything changed within the settle time: next time */
} Survey;

/* Whether the file @name of the folder @dir is a book's by its name; a .prc
 * file by its first bytes too, and one that cannot be read may be one. */
static gboolean
is_book_there(
	gint         dir,
	const gchar *name
){
	gint fd;
	gint mobi;

	if (!axis_book_file_name_is_prc(name, strlen(name)))
		return named_format(name) != AXIS_BOOK_FORMAT_NONE;
	fd = openat(dir, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);
	if (fd < 0)
		return TRUE;
	mobi = axis_book_file_prc_is_mobi_fd(fd);
	close(fd);
	return mobi != 0;
}

static void
survey(
	Survey      *s,
	gint         dir,
	const gchar *path,
	guint        depth
){
	DIR *stream;
	gint copy = dup(dir);

	if (copy < 0 || (stream = fdopendir(copy)) == NULL) {
		if (copy >= 0)
			close(copy);
		s->blocked = TRUE;
		return;
	}
	rewinddir(stream);
	while (!s->blocked) {
		g_autoptr(GString) child = NULL;
		struct dirent *d;
		struct stat st;

		errno = 0;
		d = readdir(stream);
		if (d == NULL) {
			if (errno != 0)
				s->blocked = TRUE;
			break;
		}
		if (strcmp(d->d_name, ".") == 0 || strcmp(d->d_name, "..") == 0)
			continue;
		if (++s->names > TIDY_MAX_NAMES) {
			s->blocked = TRUE;
			break;
		}
		child = g_string_new(path);
		g_string_append_c(child, '/');
		axis_library_name_encode(child, d->d_name, strlen(d->d_name));
		if (fstatat(dir, d->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
			if (errno != ENOENT)
				s->blocked = TRUE;
			continue;
		}
		/* Anything that came, went or changed within the settle time (a
		 * file being copied in, a folder being filled): next time. */
		if (s->at - changed_us(&st) < s->run->settle_us)
			s->later = TRUE;
		if (S_ISDIR(st.st_mode)) {
			struct stat here;
			gint sub;

			/* Another file system (a mount): it stays, and is not looked in. */
			if ((guint64)st.st_dev != s->dev)
				continue;
			if (depth + 1 > AXIS_IMPORT_WATCH_MAX_DEPTH || child->len > AXIS_IMPORT_WATCH_MAX_PATH) {
				s->blocked = TRUE;
				continue;
			}
			sub = openat(dir, d->d_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_NOCTTY | O_CLOEXEC);
			if (sub < 0 || fstat(sub, &here) != 0 || here.st_ino != st.st_ino || (guint64)here.st_dev != s->dev) {
				if (sub >= 0)
					close(sub);
				s->blocked = TRUE;
				continue;
			}
			survey(s, sub, child->str, depth + 1);
			close(sub);
			g_ptr_array_add(s->folders, g_strdup(child->str));
			continue;
		}
		/* A name a program writes to (a download, a copy under way): next
		 * time, whatever it is. */
		if (being_written(d->d_name) && !is_apple_double(d->d_name) &&
		    g_ascii_strcasecmp(d->d_name, ".ds_store") != 0) {
			s->later = TRUE;
			continue;
		}
		if (!S_ISREG(st.st_mode))
			continue;	/* a link, a device: it stays */
		if (is_companion(d->d_name, (gint64)st.st_size) && child->len <= AXIS_IMPORT_WATCH_MAX_PATH) {
			Leftover *leftover;
			AxisImportWatchValues values;

			axis_import_watch_values_of(&st, &values);
			/* Changed within the settle time, perhaps still being written:
			 * next time. */
			if (s->at - changed_us(&st) < s->run->settle_us || s->at - values.mtime_ns / 1000 < s->run->settle_us) {
				s->later = TRUE;
				continue;
			}
			leftover = g_new0(Leftover, 1);
			leftover->path = g_strdup(child->str);
			leftover->values = values;
			g_ptr_array_add(s->leftovers, leftover);
			continue;
		}
		if (is_archive(d->d_name) || is_book_there(dir, d->d_name)) {
			s->blocked = TRUE;
			continue;
		}
		/* Any other file stays, and keeps its folder. */
	}
	closedir(stream);
}

/* The number of parts of a stored path. */
static guint
parts_of(const gchar *path)
{
	guint n = 1;
	const gchar *p;

	for (p = path; *p != '\0'; p++)
		n += *p == '/' ? 1 : 0;
	return n;
}

/* The folder @path (stored, below the top) surveyed all through: %FALSE
 * when it cannot be (*@later: it is to be seen to again). */
static gboolean
survey_folder(
	Run              *run,
	const Folder     *folder,
	AxisVolumeGuard  *guard,
	const gchar      *path,
	Survey           *s,
	gboolean         *later
){
	gint saved = 0;
	gint dir = -1;

	switch (axis_storage_open_dir_beneath(axis_volume_guard_get_fd(guard), folder->rel_path, path, &dir, &saved)) {
	case AXIS_STORAGE_OPEN_OK:
		break;
	case AXIS_STORAGE_OPEN_MISSING:
		return FALSE;
	default:
		*later = TRUE;
		return FALSE;
	}
	s->run = run;
	s->dev = axis_volume_guard_get_dev(guard);
	s->at = now_us();
	survey(s, dir, path, parts_of(path));
	close(dir);
	return TRUE;
}

/* Whether a row of the folder's records a file the look listed below the
 * folder @path (stored): a folder that held one. */
static gboolean
held_listed(
	Run           *run,
	const Folder  *folder,
	const gchar   *path,
	gboolean      *held,
	GError       **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *root = int_text(folder->root_id);
	const gchar *params[2];

	params[0] = root;
	params[1] = path;
	if (!axis_db_conn_exec(run->conn, "SELECT 1 FROM book_import_item WHERE root_id = $1::bigint"
	        " AND kind IN ('book', 'archive') AND starts_with(path, $2 || '/') LIMIT 1", 2, params, &rows, error))
		return FALSE;
	*held = axis_db_result_get_n_rows(rows) > 0;
	return TRUE;
}

/* What is left of a filed or removed book in its folder @path (stored,
 * below the top), when no book file is left in it (the clean-up's rules 3
 * and 4): the small files that go with a book, in it and in the folders
 * below it, moved to the recycle folder; then the folders below it that
 * Axis emptied so, or that held files the look listed (unless a person may
 * have just made one); then the folder itself, and those above it that hold
 * nothing then.  Nothing at all while a file of it waits, settles, is moved
 * or held, while it holds a book file or an archive, or while anything in
 * it is being written or changed within the settle time; and the folder is
 * listed again right before the moves, which stop when anything came or
 * changed meanwhile.  @by_axis: Axis moved the book out of it (filed or
 * removed it), so that it is removed at once once empty; else (a file that
 * waited, which a person took away) only once nothing in it came or went
 * for the settle time.  *@later: something is to be seen to again. */
static gboolean
tidy_folder(
	Run              *run,
	const Folder     *folder,
	AxisVolumeGuard  *guard,
	gint              top,
	const gchar      *path,
	gboolean          by_axis,
	gboolean         *later,
	GError          **error
){
	g_autoptr(AxisDbResult) open_rows = NULL;
	g_autoptr(GPtrArray) leftovers = g_ptr_array_new_with_free_func((GDestroyNotify)leftover_free);
	g_autoptr(GPtrArray) folders = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GPtrArray) again_leftovers = g_ptr_array_new_with_free_func((GDestroyNotify)leftover_free);
	g_autoptr(GPtrArray) again_folders = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GHashTable) emptied = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	g_autofree gchar *root = int_text(folder->root_id);
	const gchar *params[2];
	Survey s;
	Survey again;
	guint i;

	*later = FALSE;
	params[0] = root;
	params[1] = path;
	/* (A link, or what is not a file or no book, stays as it is, and keeps
	 * the folder; the small files beside it go.) */
	if (!axis_db_conn_exec(run->conn, "SELECT 1 FROM book_import_item WHERE root_id = $1::bigint"
	        " AND state NOT IN ('done', 'dismissed', 'gone') AND kind NOT IN ('link', 'not_file', 'not_book')"
	        " AND starts_with(path, $2 || '/') LIMIT 1", 2, params, &open_rows, error))
		return FALSE;
	if (axis_db_result_get_n_rows(open_rows) > 0)
		return TRUE;
	memset(&s, 0, sizeof(s));
	s.leftovers = leftovers;
	s.folders = folders;
	if (!survey_folder(run, folder, guard, path, &s, later))
		return TRUE;
	if (s.blocked)
		return TRUE;
	if (s.later) {
		*later = TRUE;
		return TRUE;
	}
	/* Listed again right before the moves: a book file copied in, or
	 * anything that came or changed since, and nothing moves now. */
	if (!hook("surveyed", 0)) {
		run->stopped = TRUE;
		return TRUE;
	}
	memset(&again, 0, sizeof(again));
	again.leftovers = again_leftovers;
	again.folders = again_folders;
	if (!survey_folder(run, folder, guard, path, &again, later))
		return TRUE;
	if (again.blocked)
		return TRUE;
	if (again.later || again.names != s.names || again_leftovers->len != leftovers->len) {
		*later = TRUE;
		return TRUE;
	}
	for (i = 0; i < again_leftovers->len && !run->stopped; i++) {
		const Leftover *leftover = g_ptr_array_index(again_leftovers, i);
		g_autofree gchar *why = NULL;
		RemovalOutcome outcome;
		Removal r;

		memset(&r, 0, sizeof(r));
		r.kind = "companion";
		r.path = leftover->path;
		r.values = leftover->values;
		if (!remove_file(run, folder, guard, top, &r, &outcome, &why, NULL, error))
			return FALSE;
		switch (outcome) {
		case REMOVAL_DONE:
			{
				const gchar *slash = strrchr(leftover->path, '/');

				if (slash != NULL)
					g_hash_table_add(emptied, g_strndup(leftover->path, (gsize)(slash - leftover->path)));
			}
			break;
		case REMOVAL_FAILED:
			/* (Tried again while the file's folder is seen to, a day at
			 * most.) */
			g_warning("books: %s of the import folder %s was not moved to the recycle folder: %s", leftover->path,
				folder->name, why != NULL ? why : "the disk refused");
			*later = TRUE;
			break;
		case REMOVAL_STOPPED:
			run->stopped = TRUE;
			return TRUE;
		case REMOVAL_GONE:
			break;
		case REMOVAL_FILE_CHANGED:
		case REMOVAL_ROW_CHANGED:
		case REMOVAL_VERDICT:
		default:
			*later = TRUE;
			break;
		}
	}
	/* The folders in it, each after those inside it: one that Axis emptied
	 * (of a small file, or of a folder it removed) at once; one that held
	 * files the look listed once nothing in it came or went for the settle
	 * time; one that never held anything Axis saw (a mount point with its
	 * disk away, say) stays. */
	for (i = 0; i < again_folders->len && !run->stopped; i++) {
		const gchar *sub = g_ptr_array_index(again_folders, i);
		gboolean removed = FALSE;
		gboolean listed = FALSE;

		if (g_hash_table_contains(emptied, sub)) {
			(void)remove_empty(run, folder, guard, sub, 0, 0, &removed);
		} else {
			if (!held_listed(run, folder, sub, &listed, error))
				return FALSE;
			if (listed)
				(void)remove_empty(run, folder, guard, sub, 0, run->settle_us, &removed);
		}
		if (removed) {
			const gchar *slash = strrchr(sub, '/');

			if (slash != NULL)
				g_hash_table_add(emptied, g_strndup(sub, (gsize)(slash - sub)));
		}
	}
	/* The folder itself, which Axis emptied of the book (or of its small
	 * files), and those above it that hold nothing then. */
	if (!run->stopped)
		remove_empty_up(run, folder, guard, path, 0, by_axis || g_hash_table_contains(emptied, path) ? 0 :
			run->settle_us);
	return TRUE;
}

/* Sorts folders deepest first. */
static gint
deepest_first(
	gconstpointer a,
	gconstpointer b
){
	const gchar *x = *(const gchar *const *)a;
	const gchar *y = *(const gchar *const *)b;
	guint nx = parts_of(x);
	guint ny = parts_of(y);

	if (nx != ny)
		return nx > ny ? -1 : 1;
	return -strcmp(x, y);
}

/* The folders of the files filed or removed lately (their rows' tidy): the
 * folder that held each, below the top (the top itself is never looked
 * through), seen to by tidy_folder() deepest first.  A file's row lets go
 * once its folder is seen to, or after a day. */
static gboolean
tidy_run(
	Run              *run,
	const Folder     *folder,
	AxisVolumeGuard  *guard,
	gint              top,
	GError          **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GHashTable) later = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	g_autoptr(GHashTable) seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	g_autoptr(GHashTable) by_axis = g_hash_table_new(g_str_hash, g_str_equal);
	g_autoptr(GPtrArray) order = g_ptr_array_new();
	g_autoptr(GString) done = g_string_new("{");
	g_autofree gchar *root = int_text(folder->root_id);
	g_autofree gchar *old = us_text(run->now - (gint64)TIDY_GIVE_UP_S * G_USEC_PER_SEC);
	const gchar *params[2];
	guint i;

	params[0] = root;
	params[1] = old;
	if (!axis_db_conn_exec(run->conn, "SELECT id, path, finished_at < to_timestamp($2::double precision),"
	        " state = 'done' OR coalesce(reason IN ('second_copy', 'deleted'), false)"
	        " FROM book_import_item WHERE root_id = $1::bigint AND tidy ORDER BY id LIMIT 500", 2, params, &rows, error))
		return FALSE;
	if (axis_db_result_get_n_rows(rows) == 0)
		return TRUE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		const gchar *path = axis_db_result_get_text(rows, i, 1);
		const gchar *slash = strrchr(path, '/');
		gchar *key;

		if (slash == NULL)
			continue;
		key = g_strndup(path, (gsize)(slash - path));
		if (!g_hash_table_contains(seen, key)) {
			g_hash_table_add(seen, key);
			g_ptr_array_add(order, key);
		} else {
			gchar *had = g_hash_table_lookup(seen, key);

			g_free(key);
			key = had;
		}
		if (row_bool(rows, i, 3))
			g_hash_table_add(by_axis, key);
	}
	g_ptr_array_sort(order, deepest_first);
	for (i = 0; i < order->len; i++) {
		const gchar *path = g_ptr_array_index(order, i);
		gboolean again = FALSE;

		if (run->stopped || (i > 0 && g_get_monotonic_time() >= run->deadline)) {
			g_hash_table_add(later, g_strdup(path));
			continue;
		}
		if (!tidy_folder(run, folder, guard, top, path, g_hash_table_contains(by_axis, path), &again, error))
			return FALSE;
		if (again || run->stopped)
			g_hash_table_add(later, g_strdup(path));
	}
	/* The rows whose folder is seen to, or that waited a day. */
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		const gchar *path = axis_db_result_get_text(rows, i, 1);
		const gchar *slash = strrchr(path, '/');
		g_autofree gchar *at = slash != NULL ? g_strndup(path, (gsize)(slash - path)) : NULL;

		if (at == NULL || !g_hash_table_contains(later, at) || row_bool(rows, i, 2))
			g_string_append_printf(done, "%s%s", done->len > 1 ? "," : "", axis_db_result_get_text(rows, i, 0));
	}
	g_string_append_c(done, '}');
	params[1] = done->str;
	return done->len <= 2 || axis_db_conn_exec(run->conn, "UPDATE book_import_item SET tidy = false"
		" WHERE root_id = $1::bigint AND id = ANY ($2::bigint[])", 2, params, NULL, error);
}

/* The folders found holding nothing by the look that held files it listed,
 * all gone, and held nothing for a day (a person emptied it): removed, and
 * those above them that hold nothing then.  A folder that never held a file
 * the look listed (one a person made and left empty, a mount point whose
 * disk is away) stays. */
static gboolean
empty_folders_run(
	Run              *run,
	const Folder     *folder,
	AxisVolumeGuard  *guard,
	GPtrArray        *empty,
	GError          **error
){
	gint64 day = (gint64)EMPTY_FOLDER_DAY_S * G_USEC_PER_SEC;
	guint i;

	for (i = 0; empty != NULL && i < empty->len; i++) {
		const AxisImportWatchEntry *entry = g_ptr_array_index(empty, i);
		gboolean listed = FALSE;

		if (entry->kind != AXIS_IMPORT_WATCH_EMPTY || run->now - entry->values.ctime_ns / 1000 < day)
			continue;
		if (!held_listed(run, folder, entry->path, &listed, error))
			return FALSE;
		if (listed)
			remove_empty_up(run, folder, guard, entry->path, entry->values.ino, day);
	}
	return TRUE;
}

/* The folder's clean-up, after its files were taken as far as they go: the
 * removals a stop cut short settled (always, for a person's too), then, with
 * "Clean up after filing" on, the second copies, what is left of the books
 * filed or removed, and the folders a person emptied a day ago of files the
 * look listed. */
static gboolean
cleanup_run(
	Run        *run,
	Folder     *folder,
	GPtrArray  *empty,
	GError    **error
){
	g_autoptr(AxisVolumeGuard) guard = NULL;
	gboolean ok;
	gint top;

	guard = axis_volume_guard_acquire(run->self->storage, folder->volume_id, AXIS_VOLUME_INTENT_WRITE, NULL);
	if (guard == NULL)
		return TRUE;	/* read-only or away: next time */
	top = open_root(guard, folder->rel_path, NULL);
	if (top < 0)
		return TRUE;
	run->stopped = FALSE;
	ok = removals_recover(run, folder, guard, error);
	if (ok && folder->cleanup)
		ok = second_copies_run(run, folder, guard, top, error) &&
			(run->stopped || tidy_run(run, folder, guard, top, error));
	if (ok && folder->cleanup && !run->stopped)
		ok = empty_folders_run(run, folder, guard, empty, error);
	close(top);
	return ok;
}

/* ── One folder ─────────────────────────────────────────────────── */

/* The handling of one file failed (its record could not be written, or
 * something no file should do): said on its row, and the run goes on with
 * the rest.  The file keeps its state (settling, checked, identified or
 * moved), and is taken up again an hour on.  One that a person's Force
 * import had not begun to move waits for them again. */
static gboolean
item_failed(
	Run           *run,
	gint64         item_id,
	const GError  *why,
	GError       **error
){
	g_autofree gchar *id = int_text(item_id);
	g_autofree gchar *next = us_text(run->now + (gint64)AXIS_BOOKS_IMPORT_FAILED_RETRY_S * G_USEC_PER_SEC);
	g_autofree gchar *full = g_strdup_printf("Axis could not handle this file: %s. It tries again in an hour.",
		why->message);
	g_autofree gchar *text = g_utf8_make_valid(full, -1);
	g_autofree gchar *cut = g_utf8_substring(text, 0, MIN(g_utf8_strlen(text, -1), 2000));
	g_autofree gchar *not_forced = g_strdup_printf("Axis did not force the import of this file, and the book keeps its "
		"file: %s.", why->message);
	g_autofree gchar *not_forced_text = g_utf8_make_valid(not_forced, -1);
	g_autoptr(AxisDbResult) ended = NULL;
	const gchar *params[3];

	g_warning("books: a file of an import folder failed: %s", why->message);
	run->report->failed++;
	axis_db_conn_rollback(run->conn, NULL);
	params[0] = id;
	params[1] = not_forced_text;
	if (!axis_db_conn_exec(run->conn, "UPDATE book_import_item SET state = 'duplicate', reason = '"
	        AXIS_BOOKS_IMPORT_FORCE_FAILED "', reason_text = left($2, 2000), next_try_at = NULL,"
	        " waiting_since = coalesce(waiting_since, now()), updated_at = now() WHERE id = $1::bigint"
	        " AND state = 'identifying' AND claim_name IS NULL AND EXISTS (SELECT 1 FROM book_import_replace p"
	        "  WHERE p.item_id = book_import_item.id AND p.state = 'asked') RETURNING id", 2, params, &ended, error))
		return FALSE;
	if (axis_db_result_get_n_rows(ended) > 0)
		return TRUE;
	params[1] = cut;
	params[2] = next;
	return axis_db_conn_exec(run->conn, "UPDATE book_import_item SET reason = 'failed', reason_text = $2,"
		" next_try_at = to_timestamp($3::double precision), waiting_since = coalesce(waiting_since, now()),"
		" state = CASE WHEN state IN ('settling', 'checking', 'identifying', 'placing') THEN state ELSE 'waiting' END,"
		" updated_at = now() WHERE id = $1::bigint AND state NOT IN ('done', 'dismissed', 'gone', 'held')"
		" AND (claim_name IS NULL OR state = 'placing')", 3, params, NULL, error);
}

/* One file of the folder taken as far as it goes now, up to its move: a
 * file whose book is known is added to @ready, and moved after the others
 * of the run are identified (folder_run(), which moves the best format of a
 * book first).  *@worked: a check, an identification or a move was done (or
 * taken up). */
static gboolean
item_run(
	Run      *run,
	Folder   *folder,
	gint      top,
	Item     *item,
	GArray   *ready,
	gboolean *worked,
	GError  **error
){
	g_autoptr(Item) fresh = NULL;
	g_autoptr(Item) again = NULL;

	*worked = FALSE;
	if (strcmp(item->state, "placing") == 0) {
		*worked = TRUE;
		return resume(run, folder, item, error);
	}
	if (strcmp(item->state, "settling") == 0 || strcmp(item->state, "checking") == 0) {
		if (!axis_import_watch_settled(item->still_since, item->looks_still, item->values.ctime_ns, run->now,
		        run->settle_us))
			return TRUE;
		/* A file found cut short: looked at again after the settle time. */
		if (item->cut_at > 0 && run->now - item->cut_at < run->settle_us)
			return TRUE;
		*worked = TRUE;
		if (!check(run, folder, top, item, error))
			return FALSE;
		if (strcmp(item->state, "identifying") != 0)
			return TRUE;
	}
	/* Reloaded: what the check recorded, or a person's choice. */
	if (!item_load(run, item->id, &fresh, error))
		return FALSE;
	if (fresh == NULL || strcmp(fresh->state, "identifying") != 0)
		return TRUE;
	*worked = TRUE;
	if (fresh->book_id > 0) {
		g_array_append_val(ready, fresh->id);
		return TRUE;
	}
	if (fresh->next_try_at > run->now)
		return TRUE;
	if (!fresh->looked_inside && !look_inside(run, top, fresh, error))
		return FALSE;
	if (!identify(run, folder, fresh, error))
		return FALSE;
	if (fresh->book_id <= 0)
		return TRUE;
	if (!item_load(run, item->id, &again, error))
		return FALSE;
	if (again == NULL || strcmp(again->state, "identifying") != 0 || again->book_id <= 0)
		return TRUE;
	g_array_append_val(ready, again->id);
	return TRUE;
}

/* Where a format comes in the folder's profile: the first is the one it
 * would rather have. */
static guint
format_rank(
	const Folder   *folder,
	AxisBookFormat  format
){
	const gchar *name = axis_book_format_name(format);
	guint i;

	for (i = 0; name != NULL && folder->formats[i] != NULL; i++) {
		if (strcmp(folder->formats[i], name) == 0)
			return i;
	}
	return G_MAXUINT;
}

typedef struct
{
	const Folder *folder;
} RankBy;

static gint
by_book_and_format(
	gconstpointer a,
	gconstpointer b,
	gpointer      data
){
	const Item *x = *(Item *const *)a;
	const Item *y = *(Item *const *)b;
	const RankBy *by = data;
	guint rx;
	guint ry;
	gint order;

	if (x->book_id != y->book_id)
		return x->book_id < y->book_id ? -1 : 1;
	rx = format_rank(by->folder, x->format);
	ry = format_rank(by->folder, y->format);
	if (rx != ry)
		return rx < ry ? -1 : 1;
	order = axis_import_watch_path_compare(x->path, y->path);
	if (order != 0)
		return order;
	return x->id < y->id ? -1 : x->id > y->id ? 1 : 0;
}

/* The folder of the stored @path ("" at the top), and its name without the
 * format's ending, in lower case: what tells two formats of one download
 * apart from other books at the top of the import folder. */
static void
place_parts(
	const gchar  *path,
	gchar       **dir,
	gchar       **stem
){
	const gchar *slash = strrchr(path, '/');
	g_autofree gchar *lower = g_ascii_strdown(slash != NULL ? slash + 1 : path, -1);
	gchar *dot;

	*dir = slash != NULL ? g_strndup(path, (gsize)(slash - path)) : g_strdup("");
	if (g_str_has_suffix(lower, ".kepub.epub"))
		lower[strlen(lower) - strlen(".kepub.epub")] = '\0';
	else if ((dot = strrchr(lower, '.')) != NULL && dot != lower)
		*dot = '\0';
	*stem = g_steal_pointer(&lower);
}

/* The key of a file that settles in the folder, by which the files ready to
 * be moved beside it wait: its folder, or at the top its name without its
 * ending. */
static gchar *
settle_key(const gchar *path)
{
	g_autofree gchar *dir = NULL;
	g_autofree gchar *stem = NULL;

	place_parts(path, &dir, &stem);
	return dir[0] != '\0' ? g_strdup_printf("d:%s", dir) : g_strdup_printf("t:%s", stem);
}

/* What keeps the files of the run whose book is known from being moved now,
 * so that the best format of a book is the one filed: a file of the same
 * folder (at the top, of the same name but its ending) that still settles
 * or is still to be identified (*@settling, by settle_key()), and, for each
 * book, the best rank in the folder's profile of a file of it that is not
 * filed yet and is not of the run (*@pending, by the book's id, the rank +
 * 1). */
static gboolean
place_holds(
	Run          *run,
	const Folder *folder,
	const gchar  *ids,
	GHashTable   *settling,
	GHashTable   *pending,
	GError      **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *root = int_text(folder->root_id);
	g_autofree gchar *now = us_text(run->now);
	const gchar *params[3];
	guint i;

	params[0] = root;
	params[1] = ids;
	params[2] = now;
	if (!axis_db_conn_exec(run->conn, "SELECT path, state, format, coalesce(book_id, 0) FROM book_import_item"
	        " WHERE root_id = $1::bigint AND kind = 'book' AND NOT id = ANY ($2::bigint[])"
	        " AND (state IN ('settling', 'checking') OR (state = 'identifying' AND book_id IS NULL"
	        "  AND (next_try_at IS NULL OR next_try_at <= to_timestamp($3::double precision)))"
	        "  OR (book_id IN (SELECT book_id FROM book_import_item WHERE id = ANY ($2::bigint[]))"
	        "  AND state IN ('identifying', 'placing', 'waiting')))"
	        " ORDER BY path, id LIMIT 2000", 3, params, &result, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		const gchar *path = axis_db_result_get_text(result, i, 0);
		const gchar *state = axis_db_result_get_text(result, i, 1);
		const gchar *format_name = axis_db_result_get_text(result, i, 2);
		gint64 book_id = row_int(result, i, 3);

		if (book_id <= 0 && (strcmp(state, "identifying") == 0 || strcmp(state, "settling") == 0 ||
		    strcmp(state, "checking") == 0)) {
			g_hash_table_add(settling, settle_key(path));
		} else if (book_id > 0) {
			AxisBookFormat format = AXIS_BOOK_FORMAT_NONE;
			guint rank;
			gpointer had;

			if (format_name != NULL)
				(void)axis_book_format_from_name(format_name, &format);
			rank = format_rank(folder, format);
			if (rank == G_MAXUINT)
				continue;
			had = g_hash_table_lookup(pending, &book_id);
			if (had == NULL || GPOINTER_TO_UINT(had) > rank + 1) {
				gint64 *key = g_new(gint64, 1);

				*key = book_id;
				g_hash_table_replace(pending, key, GUINT_TO_POINTER(rank + 1));
			}
		}
	}
	return TRUE;
}

/* (Attack on Books, part A, finding 1c.)  The files of the run that say
 * nothing of themselves (no title and no ISBN inside them, as a PDF never
 * does), whose book Axis found by the names of their folder or by their own:
 * when two or more of one folder are of one book, Axis cannot tell which of
 * them is the book (a map beside it, a book in two parts), and files none of
 * them.  Each waits for a person ("folder_alike"), with the book offered,
 * and is taken out of @items.  Not a file of a person's Force import, nor
 * one at the top of the import folder, which no folder names. */
static gboolean
alike_wait(
	Run        *run,
	GPtrArray  *items,
	GError    **error
){
	g_autoptr(GHashTable) groups = g_hash_table_new_full(g_str_hash, g_str_equal, g_free,
		(GDestroyNotify)g_ptr_array_unref);
	guint i;

	/* The files that say nothing, by book and folder: their paths. */
	for (i = 0; i < items->len; i++) {
		Item *item = g_ptr_array_index(items, i);
		const gchar *slash = strrchr(item->path, '/');
		g_autofree gchar *key = NULL;
		GPtrArray *paths;

		if (item->said_title != NULL || item->said_isbn != NULL || slash == NULL)
			continue;
		if (!olds_load(run, item, error))
			return FALSE;
		if (item->olds != NULL)
			continue;
		key = g_strdup_printf("%" G_GINT64_FORMAT "/%.*s", item->book_id, (gint)(slash - item->path), item->path);
		paths = g_hash_table_lookup(groups, key);
		if (paths == NULL) {
			paths = g_ptr_array_new_with_free_func(g_free);
			g_hash_table_insert(groups, g_steal_pointer(&key), paths);
		}
		g_ptr_array_add(paths, g_strdup(item->path));
	}
	for (i = items->len; i > 0; i--) {
		Item *item = g_ptr_array_index(items, i - 1);
		const gchar *slash = strrchr(item->path, '/');
		g_autofree gchar *key = NULL;
		g_autofree gchar *id = NULL;
		g_autofree gchar *book_text = NULL;
		g_autofree gchar *label = NULL;
		g_autofree gchar *other = NULL;
		g_autofree gchar *text = NULL;
		g_autofree gchar *json = NULL;
		g_autoptr(AxisDbResult) book = NULL;
		g_autoptr(JsonArray) list = NULL;
		g_autoptr(JsonNode) node = NULL;
		const gchar *other_path = NULL;
		const gchar *params[3];
		GPtrArray *paths;
		gint64 title_id;
		guint j;

		if (item->said_title != NULL || item->said_isbn != NULL || slash == NULL || item->olds != NULL)
			continue;
		key = g_strdup_printf("%" G_GINT64_FORMAT "/%.*s", item->book_id, (gint)(slash - item->path), item->path);
		paths = g_hash_table_lookup(groups, key);
		if (paths == NULL || paths->len < 2)
			continue;
		for (j = 0; j < paths->len && other_path == NULL; j++) {
			if (strcmp(g_ptr_array_index(paths, j), item->path) != 0)
				other_path = g_ptr_array_index(paths, j);
		}
		if (other_path == NULL)
			continue;
		book_text = int_text(item->book_id);
		params[0] = book_text;
		if (!axis_db_conn_exec(run->conn, "SELECT title_id FROM book WHERE id = $1::bigint", 1, params, &book, error))
			return FALSE;
		title_id = axis_db_result_get_n_rows(book) > 0 ? row_int(book, 0, 0) : 0;
		label = title_id > 0 ? label_of(run, title_id) : g_strdup("one book");
		other = shown_path(strrchr(other_path, '/') != NULL ? strrchr(other_path, '/') + 1 : other_path);
		text = g_strdup_printf("This file and %s%s, in the same folder, give no title of their own, and the folder's "
			"names fit them all to %s: Axis cannot tell which of them is the book (a map or a guide beside it, or a "
			"book in parts, say), so it files none of them. Choose the book for the file that is it, and delete or "
			"dismiss the other%s.", other, paths->len > 2 ? paths->len == 3 ? " and one more file" : " and more files" :
			"", label, paths->len > 2 ? "s" : "");
		list = json_array_new();
		node = json_node_new(JSON_NODE_ARRAY);
		if (title_id > 0) {
			JsonObject *o = json_object_new();

			json_object_set_int_member(o, "t", title_id);
			json_object_set_string_member(o, "l", label);
			json_array_add_object_element(list, o);
		}
		json_node_set_array(node, list);
		json = json_to_string(node, FALSE);
		id = int_text(item->id);
		params[0] = id;
		params[1] = text;
		params[2] = json;
		if (!axis_db_conn_exec(run->conn, "UPDATE book_import_item SET state = 'waiting', reason = 'folder_alike',"
		        " reason_text = left($2, 2000), book_id = NULL, candidates = $3::jsonb, copy_judged = false,"
		        " match_rules = " G_STRINGIFY(AXIS_BOOKS_MATCH_RULES) ", waiting_since = coalesce(waiting_since, now()),"
		        " updated_at = now() WHERE id = $1::bigint AND state = 'identifying' AND claim_name IS NULL", 3, params,
		        NULL, error))
			return FALSE;
		g_ptr_array_remove_index(items, i - 1);
	}
	return TRUE;
}

/* The files of the run whose book is known, moved: of several files of one
 * book, the one whose format comes first in the folder's format profile
 * first (EPUB before AZW3, MOBI and PDF in the built-in profiles), so that
 * it is the one filed and the others are second copies.  A file waits (and
 * is ready again on the next run) while another file of its folder still
 * settles or is still to be identified, while a file of its book of a
 * better format waits or is still to be moved, and, in the run, once the
 * best one of its book was not filed.  A file a run did not reach waits for
 * the next. */
static gboolean
place_ready(
	Run     *run,
	Folder  *folder,
	GArray  *ready,
	GError **error
){
	g_autoptr(GPtrArray) items = g_ptr_array_new_with_free_func((GDestroyNotify)item_free);
	g_autoptr(GString) ids = g_string_new("{");
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(GHashTable) settling = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	g_autoptr(GHashTable) pending = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, NULL);
	g_autofree gchar *root = int_text(folder->root_id);
	const gchar *params[2];
	RankBy by;
	gint64 held_book = 0;
	guint held_rank = 0;
	guint moved = 0;
	guint i;

	if (ready->len == 0)
		return TRUE;
	for (i = 0; i < ready->len; i++)
		g_string_append_printf(ids, "%s%" G_GINT64_FORMAT, i == 0 ? "" : ",", g_array_index(ready, gint64, i));
	g_string_append_c(ids, '}');
	params[0] = root;
	params[1] = ids->str;
	if (!axis_db_conn_exec(run->conn, ITEM_COLUMNS " WHERE root_id = $1::bigint AND id = ANY ($2::bigint[])"
	        " AND state = 'identifying' AND book_id IS NOT NULL", 2, params, &result, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(result); i++)
		g_ptr_array_add(items, item_of(result, i));
	if (!place_holds(run, folder, ids->str, settling, pending, error))
		return FALSE;
	if (!alike_wait(run, items, error))
		return FALSE;
	by.folder = folder;
	g_ptr_array_sort_with_data(items, by_book_and_format, &by);
	for (i = 0; i < items->len; i++) {
		Item *item = g_ptr_array_index(items, i);
		g_autoptr(GError) failed = NULL;
		g_autoptr(Item) after = NULL;
		g_autofree gchar *key = settle_key(item->path);
		guint rank = format_rank(folder, item->format);
		gpointer better = g_hash_table_lookup(pending, &item->book_id);

		if (run->cancellable != NULL && g_cancellable_is_cancelled(run->cancellable))
			break;
		if (moved > 0 && g_get_monotonic_time() >= run->deadline)
			break;
		if (!olds_load(run, item, error))
			return FALSE;
		/* It waits while a file beside it still settles (the best format may
		 * be that one), while a better format of its book is not filed, which
		 * goes first, and once, in the run, the best format of its book was
		 * not filed.  (A person's Force import is of this very file: it waits
		 * for no other.) */
		if (item->olds == NULL && (g_hash_table_contains(settling, key) ||
		    (better != NULL && rank > GPOINTER_TO_UINT(better) - 1) ||
		    (held_book == item->book_id && rank > held_rank)))
			continue;
		if (!place(run, folder, item, FALSE, &failed) && !item_failed(run, item->id, failed, error))
			return FALSE;
		moved++;
		if (held_book == item->book_id)
			continue;
		if (!item_load(run, item->id, &after, error))
			return FALSE;
		if (after == NULL || (strcmp(after->state, "done") != 0 && strcmp(after->state, "duplicate") != 0)) {
			held_book = item->book_id;
			held_rank = rank;
		}
	}
	return TRUE;
}

/* The claimed files Axis keeps for the folder's items: a done item's not
 * yet decided is removed when it is the record's (drop_claim(), which says
 * why when not, once); the others (held, or kept) are only looked for, and
 * their claim is cleared once a person has moved the file away. */
static gboolean
claims_run(
	Run     *run,
	Folder  *folder,
	GError **error
){
	g_autoptr(AxisVolumeGuard) write = NULL;
	g_autoptr(AxisDbResult) undecided = NULL;
	g_autoptr(AxisDbResult) kept = NULL;
	g_autofree gchar *root = int_text(folder->root_id);
	const gchar *params[1];
	gboolean ok = TRUE;
	gint work;
	guint i;

	params[0] = root;
	if (!axis_db_conn_exec(run->conn, ITEM_COLUMNS " WHERE root_id = $1::bigint AND state = 'done'"
	        " AND claim_name IS NOT NULL AND reason IS NULL ORDER BY id LIMIT 100", 1, params, &undecided, error) ||
	    !axis_db_conn_exec(run->conn, "SELECT id, claim_name FROM book_import_item WHERE root_id = $1::bigint"
	        " AND claim_name IS NOT NULL AND (state = 'held' OR (state = 'done' AND reason IS NOT NULL))"
	        " ORDER BY id LIMIT 1000", 1, params, &kept, error))
		return FALSE;
	if (axis_db_result_get_n_rows(undecided) == 0 && axis_db_result_get_n_rows(kept) == 0)
		return TRUE;
	write = axis_volume_guard_acquire(run->self->storage, folder->volume_id, AXIS_VOLUME_INTENT_WRITE, NULL);
	work = write != NULL ? work_area(write, FALSE, NULL) : -1;
	if (work < 0)
		return TRUE;
	for (i = 0; ok && i < axis_db_result_get_n_rows(undecided); i++) {
		g_autoptr(Item) item = item_of(undecided, i);

		ok = drop_claim(run, folder, item, write, work, error);
	}
	for (i = 0; ok && i < axis_db_result_get_n_rows(kept); i++) {
		const gchar *id = axis_db_result_get_text(kept, i, 0);

		if (claim_present(work, axis_db_result_get_text(kept, i, 1)) != 0)
			continue;
		params[0] = id;
		ok = axis_db_conn_exec(run->conn, "UPDATE book_import_item SET claim_name = NULL, token = NULL,"
			" state = CASE WHEN state = 'held' THEN 'gone' ELSE state END, finished_at = CASE WHEN state = 'held'"
			" THEN now() ELSE finished_at END, reason = CASE WHEN state = 'done' THEN NULL ELSE reason END,"
			" reason_text = CASE WHEN state = 'done' THEN NULL ELSE reason_text END, updated_at = now()"
			" WHERE id = $1::bigint AND claim_name IS NOT NULL AND state IN ('held', 'done')", 1, params, NULL, error);
	}
	close(work);
	return ok;
}

/* The copies Axis holds in a Books folder (a verified copy whose claimed
 * file is gone and that could not be named): only looked for, and the row
 * lets go once a person has moved or renamed the copy away. */
static gboolean
copies_run(
	Run     *run,
	Folder  *folder,
	GError **error
){
	g_autoptr(AxisDbResult) held = NULL;
	g_autofree gchar *root = int_text(folder->root_id);
	const gchar *params[1];
	gboolean ok = TRUE;
	guint i;

	params[0] = root;
	if (!axis_db_conn_exec(run->conn, ITEM_COLUMNS " WHERE root_id = $1::bigint AND state = 'held'"
	        " AND claim_name IS NULL AND dest_temp IS NOT NULL ORDER BY id LIMIT 1000", 1, params, &held, error))
		return FALSE;
	for (i = 0; ok && i < axis_db_result_get_n_rows(held); i++) {
		g_autoptr(Item) item = item_of(held, i);
		g_autoptr(AxisVolumeGuard) guard = NULL;
		g_autofree gchar *rel = NULL;
		g_autofree gchar *name = NULL;
		g_autofree gchar *id = int_text(item->id);
		struct stat st;
		gint64 volume = 0;
		gint tdir = -1;
		gint saved = 0;
		gboolean gone = FALSE;

		if (item->dest_dir == NULL || !item_dest(run, item, &volume, &rel, &name))
			continue;
		guard = axis_volume_guard_acquire(run->self->storage, volume, AXIS_VOLUME_INTENT_READ, NULL);
		if (guard == NULL)
			continue;
		switch (axis_storage_open_dir_beneath(axis_volume_guard_get_fd(guard), rel, item->dest_dir, &tdir, &saved)) {
		case AXIS_STORAGE_OPEN_OK:
			gone = fstatat(tdir, item->dest_temp, &st, AT_SYMLINK_NOFOLLOW) != 0 && errno == ENOENT;
			close(tdir);
			break;
		case AXIS_STORAGE_OPEN_MISSING:
			gone = TRUE;
			break;
		default:
			break;
		}
		if (!gone)
			continue;
		params[0] = id;
		ok = axis_db_conn_exec(run->conn, "UPDATE book_import_item SET state = 'gone', finished_at = now(),"
			" dest_temp = NULL, token = NULL, updated_at = now() WHERE id = $1::bigint AND state = 'held'"
			" AND claim_name IS NULL", 1, params, NULL, error);
	}
	return ok;
}

static gboolean
folder_run(
	Run     *run,
	Folder  *folder,
	GError **error
){
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autoptr(GError) local = NULL;
	g_autoptr(AxisDbResult) due = NULL;
	g_autoptr(GPtrArray) empty = NULL;
	g_autoptr(GArray) ready = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autofree gchar *root = int_text(folder->root_id);
	g_autofree gchar *now = us_text(run->now);
	const gchar *params[3];
	gint64 waiting = 0;
	gint top;
	guint worked = 0;
	guint i;

	run->cleanup = folder->cleanup;
	params[0] = root;
	/* What a Force import left to do in the library, whatever the import
	 * folder's own disk does. */
	if (!replaced_run(run, folder, error))
		return FALSE;
	guard = axis_volume_guard_acquire(run->self->storage, folder->volume_id, AXIS_VOLUME_INTENT_READ, &local);
	top = guard != NULL ? open_root(guard, folder->rel_path, &local) : -1;
	if (top < 0) {
		g_autofree gchar *problem = g_strdup_printf("Axis cannot look at the folder now: %s", local->message);

		params[1] = problem;
		return axis_db_conn_exec(run->conn, "UPDATE book_import_folder SET look_problem = left($2, 1000),"
			" looked_at = now(), updated_at = now() WHERE root_id = $1::bigint", 2, params, NULL, error);
	}
	notify_watch(top);
	if (!look(run, folder, top, &empty, error)) {
		close(top);
		return FALSE;
	}
	/* Moves need the disk writable: when it is not (Read-only storage, or
	 * the disk away), the folder's card says why nothing moves. */
	{
		g_autoptr(AxisVolumeGuard) write = NULL;
		g_autoptr(GError) why = NULL;

		write = axis_volume_guard_acquire(run->self->storage, folder->volume_id, AXIS_VOLUME_INTENT_WRITE, &why);
		if (write == NULL) {
			g_autofree gchar *problem = g_strdup_printf("Axis checks and identifies the files here, but moves none "
				"of them now: %s", why != NULL ? why->message : "the disk cannot be written to.");

			params[1] = problem;
			if (!axis_db_conn_exec(run->conn, "UPDATE book_import_folder SET look_problem = left(coalesce(look_problem"
			        " || ' ', '') || $2, 1000) WHERE root_id = $1::bigint", 2, params, NULL, error)) {
				close(top);
				return FALSE;
			}
		}
	}
	/* Files that wait for a person because no one book fitted them, by older
	 * rules of matching than Axis has now: matched once more. */
	if (!axis_db_conn_exec(run->conn, "UPDATE book_import_item SET state = 'identifying', reason = NULL,"
	        " reason_text = NULL, tries = 0, next_try_at = NULL, candidates = NULL, updated_at = now()"
	        " WHERE root_id = $1::bigint AND kind = 'book' AND state = 'waiting' AND claim_name IS NULL"
	        " AND book_id IS NULL AND reason IN ('no_book', 'several', 'isbn_differs', 'folder_differs', 'folder_alike')"
	        " AND match_rules < " G_STRINGIFY(AXIS_BOOKS_MATCH_RULES), 1, params, NULL, error)) {
		close(top);
		return FALSE;
	}
	/* Files past the bound of those that wait, read as room is made. */
	if (!count_waiting(run, folder, &waiting, error)) {
		close(top);
		return FALSE;
	}
	if (waiting < AXIS_BOOKS_IMPORT_MAX_WAITING) {
		g_autofree gchar *room = int_text(AXIS_BOOKS_IMPORT_MAX_WAITING - waiting);

		params[1] = room;
		params[2] = now;
		if (!axis_db_conn_exec(run->conn, "UPDATE book_import_item SET state = 'settling', reason = NULL,"
		        " reason_text = NULL, waiting_since = NULL, still_since = to_timestamp($3::double precision),"
		        " looks_still = 1 WHERE id IN (SELECT id FROM book_import_item WHERE root_id = $1::bigint"
		        " AND state = 'waiting' AND reason = 'too_many' ORDER BY path LIMIT $2::bigint)", 3, params, NULL,
		        error)) {
			close(top);
			return FALSE;
		}
	}
	/* In the order of their paths, one at a time, each as far as it goes,
	 * until the run's time for the folder is spent (at least one file each
	 * run), and then those whose book is known moved: of two files of one
	 * book the one of the format the profile would rather have is filed, the
	 * other a second copy.  A file whose handling fails is said so on its
	 * row, and the others go on. */
	params[1] = now;
	if (!axis_db_conn_exec(run->conn, ITEM_COLUMNS " WHERE root_id = $1::bigint AND kind = 'book'"
	        " AND state IN ('settling', 'checking', 'identifying', 'placing')"
	        " AND (next_try_at IS NULL OR next_try_at <= to_timestamp($2::double precision))"
	        " ORDER BY path, id LIMIT 1000", 2, params, &due, error)) {
		close(top);
		return FALSE;
	}
	for (i = 0; i < axis_db_result_get_n_rows(due); i++) {
		g_autoptr(Item) item = item_of(due, i);
		g_autoptr(GError) failed = NULL;
		gboolean did = FALSE;

		if (run->cancellable != NULL && g_cancellable_is_cancelled(run->cancellable))
			break;
		if (worked > 0 && g_get_monotonic_time() >= run->deadline)
			break;
		if (!item_run(run, folder, top, item, ready, &did, &failed) && !item_failed(run, item->id, failed, error)) {
			close(top);
			return FALSE;
		}
		if (did) {
			worked++;
			run->report->worked++;
		}
	}
	close(top);
	if (!place_ready(run, folder, ready, error) || !claims_run(run, folder, error) || !copies_run(run, folder, error) ||
	    !cleanup_run(run, folder, empty, error))
		return FALSE;
	/* What the page says of the folder: the files settling, and whether a
	 * lease could be asked for. */
	params[1] = run->lease_asked ? (run->lease_unknown ? "false" : "true") : NULL;
	return axis_db_conn_exec(run->conn, "UPDATE book_import_folder SET settling = (SELECT count(*)"
		" FROM book_import_item WHERE root_id = $1::bigint AND state IN ('settling', 'checking')),"
		" lease_ok = coalesce($2::boolean, lease_ok), updated_at = now() WHERE root_id = $1::bigint", 2, params, NULL,
		error);
}

gint64
axis_books_import_folder_retention(AxisBooks *self)
{
	if (self->settings != NULL && axis_settings_lookup(self->settings, AXIS_IMPORT_SETTING_RETENTION, NULL) != NULL)
		return axis_settings_get_duration(self->settings, AXIS_IMPORT_SETTING_RETENTION);
	return 2 * 86400;
}

gboolean
axis_books_import_folder_run(
	AxisBooks                    *self,
	GCancellable                 *cancellable,
	AxisBooksImportFolderReport  *report,
	GError                      **error
){
	g_autoptr(AxisDbResult) folders = NULL;
	gint64 retention_s = axis_books_import_folder_retention(self);
	gint64 settle_s = AXIS_BOOKS_IMPORT_SETTLE_DEFAULT_S;
	gint64 started = g_get_monotonic_time();
	gint64 budget = budget_us();
	Run run;
	guint count = 0;
	gboolean ok;
	guint n = 0;
	guint i;

	g_return_val_if_fail(self != NULL && report != NULL, FALSE);

	memset(report, 0, sizeof(*report));
	if (self->settings != NULL) {
		if (axis_settings_lookup(self->settings, AXIS_BOOKS_SETTING_IMPORT_SETTLE, NULL) != NULL)
			settle_s = axis_settings_get_duration(self->settings, AXIS_BOOKS_SETTING_IMPORT_SETTLE);
	}
	memset(&run, 0, sizeof(run));
	run.self = self;
	run.cancellable = cancellable;
	run.report = report;
	run.now = now_us();
	run.settle_us = MAX(settle_s, 1) * G_USEC_PER_SEC;
	run.dir_mode = axis_import_watch_dir_mode(self->settings);
	run.retention_s = retention_s;
	run.conn = axis_db_pool_acquire(self->pool, error);
	if (run.conn == NULL)
		return FALSE;
	ok = ensure_settings(run.conn, error) &&
		axis_db_conn_exec(run.conn, FOLDER_COLUMNS " ORDER BY r.id", 0, NULL, &folders, error);
	if (ok)
		n = axis_db_result_get_n_rows(folders);
	/* Each folder is looked at; the run's time is shared among them, so that
	 * the files of one do not hold up the others, nor the run the rest of
	 * the queue.  One whose run fails is said so on its card, and the others
	 * go on. */
	for (i = 0; ok && i < n; i++) {
		g_autoptr(Folder) folder = folder_of(folders, i);
		g_autoptr(GError) failed = NULL;
		gint64 left = started + budget - g_get_monotonic_time();

		if (cancellable != NULL && g_cancellable_is_cancelled(cancellable))
			break;
		run.lease_asked = FALSE;
		run.lease_unknown = FALSE;
		run.deadline = g_get_monotonic_time() + MAX(left, 0) / (gint64)(n - i);
		report->folders++;
		if (!folder_run(&run, folder, &failed)) {
			g_autofree gchar *root = int_text(folder->root_id);
			g_autofree gchar *problem = g_strdup_printf("Axis could not finish with this folder on its last run: %s. "
				"It tries again on the next.", failed->message);
			g_autofree gchar *valid = g_utf8_make_valid(problem, -1);
			const gchar *params[2];

			g_warning("books: the import folder %s failed: %s", folder->name, failed->message);
			report->failed++;
			axis_db_conn_rollback(run.conn, NULL);
			params[0] = root;
			params[1] = valid;
			ok = axis_db_conn_exec(run.conn, "UPDATE book_import_folder SET look_problem = left($2, 1000),"
				" updated_at = now() WHERE root_id = $1::bigint", 2, params, NULL, error);
		}
	}
	/* The rows of the files done, gone or dismissed long ago; a dismissed
	 * file's row stays while it is the latest of its path, so that the file
	 * is not looked at again while it is as it was. */
	if (ok) {
		g_autofree gchar *retention = int_text(retention_s);
		const gchar *params[1];

		params[0] = retention;
		ok = axis_db_conn_exec(run.conn, "DELETE FROM book_import_item i WHERE i.finished_at < now()"
			" - make_interval(secs => $1::bigint) AND i.claim_name IS NULL AND NOT EXISTS (SELECT 1"
			"  FROM book_import_replace p WHERE p.item_id = i.id AND p.state = 'asked') AND NOT (i.state = 'dismissed'"
			" AND NOT EXISTS (SELECT 1 FROM book_import_item j WHERE j.root_id = i.root_id AND j.path = i.path"
			" AND j.id > i.id))", 1, params, NULL, error);
	}
	if (ok) {
		g_autoptr(AxisDbResult) waiting = NULL;

		ok = axis_db_conn_exec(run.conn, "SELECT count(*) FROM book_import_item WHERE kind = 'book'"
			" AND (state IN ('waiting', 'duplicate', 'refused', 'held') OR (state = 'done' AND claim_name IS NOT NULL"
			" AND reason IS NOT NULL))", 0, NULL, &waiting, error);
		if (ok)
			report->waiting = (guint)row_int(waiting, 0, 0);
	}
	axis_db_pool_release(self->pool, run.conn);
	if (ok)
		ok = axis_books_import_folder_count(self, &count, error);
	return ok;
}

/* ── A person's word ────────────────────────────────────────────── */

static gboolean
settings_check(
	AxisDbConn  *conn,
	gint64       root_id,
	const AxisBooksImportFolderSettings *settings,
	GError     **error
){
	g_autofree gchar *root = int_text(root_id);
	g_autofree gchar *dest = int_text(settings->dest_root_id);
	g_autofree gchar *profile = int_text(settings->profile_id);
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[3];

	params[0] = root;
	params[1] = dest;
	params[2] = profile;
	if (!axis_db_conn_exec(conn, "SELECT EXISTS (SELECT 1 FROM library_root WHERE id = $1::bigint"
	        " AND media_type = 'books' AND mode = 'import'), $2::bigint = 0 OR EXISTS (SELECT 1 FROM library_root"
	        " WHERE id = $2::bigint AND media_type = 'books' AND mode = 'keep'), $3::bigint = 0 OR EXISTS (SELECT 1"
	        " FROM book_profile WHERE id = $3::bigint)", 3, params, &result, error))
		return FALSE;
	if (!row_bool(result, 0, 0)) {
		g_set_error_literal(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND, "That folder is not an import "
			"folder of Books.");
		return FALSE;
	}
	if (!row_bool(result, 0, 1))
		return invalid(error, "Books are filed only into a Books folder that Axis keeps itself.");
	if (!row_bool(result, 0, 2))
		return invalid(error, "There is no such format profile.");
	return TRUE;
}

gboolean
axis_books_import_folder_set(
	AxisBooks                           *self,
	gint64                               root_id,
	const AxisBooksImportFolderSettings *settings,
	const gchar                         *user,
	GError                             **error
){
	g_autofree gchar *root = int_text(root_id);
	g_autofree gchar *dest = int_text(settings->dest_root_id);
	g_autofree gchar *profile = int_text(settings->profile_id);
	const gchar *params[5];
	AxisDbConn *conn;
	gboolean ok;

	(void)user;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	params[0] = root;
	params[1] = dest;
	params[2] = profile;
	params[3] = settings->add_books ? "true" : "false";
	params[4] = settings->cleanup ? "true" : "false";
	ok = ensure_settings(conn, error) && settings_check(conn, root_id, settings, error) &&
		axis_db_conn_exec(conn, "UPDATE book_import_folder SET dest_root_id = nullif($2::bigint, 0),"
			" profile_id = nullif($3::bigint, 0), add_books = $4::boolean, cleanup = $5::boolean, updated_at = now()"
			" WHERE root_id = $1::bigint", 5, params, NULL, error) &&
		/* What waited for these settings is looked at again. */
		axis_db_conn_exec(conn, "UPDATE book_import_item SET state = 'identifying', reason = NULL,"
			" reason_text = NULL, candidates = NULL, next_try_at = NULL, waiting_since = NULL, updated_at = now()"
			" WHERE root_id = $1::bigint AND state = 'waiting' AND reason IN ('no_destination', 'not_added')"
			" AND sha256 IS NOT NULL", 1, params, NULL, error) &&
		axis_db_conn_exec(conn, "UPDATE book_import_item SET state = 'settling', reason = NULL, reason_text = NULL,"
			" cut_at = NULL, updated_at = now() WHERE root_id = $1::bigint AND state = 'refused'"
			" AND reason IN ('too_large', 'format_not_taken')", 1, params, NULL, error);
	axis_db_pool_release(self->pool, conn);
	if (ok)
		axis_books_import_folder_wake(self);
	return ok;
}

/* An item a person acts on: its folder, state and book. */
static gboolean
person_item(
	AxisDbConn  *conn,
	gint64       item_id,
	gchar      **state,
	gint64      *root_id,
	gboolean    *read,
	GError     **error
){
	g_autofree gchar *id = int_text(item_id);
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[1];

	params[0] = id;
	if (!axis_db_conn_exec(conn, "SELECT state, root_id, sha256 IS NOT NULL FROM book_import_item"
	        " WHERE id = $1::bigint FOR UPDATE", 1, params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 0 || is_final(axis_db_result_get_text(result, 0, 0))) {
		g_set_error_literal(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND, "That file no longer waits in an "
			"import folder.");
		return FALSE;
	}
	*state = row_dup(result, 0, 0);
	*root_id = row_int(result, 0, 1);
	*read = row_bool(result, 0, 2);
	if (strcmp(*state, "placing") == 0) {
		g_clear_pointer(state, g_free);
		return invalid(error, "Axis is moving that file now.");
	}
	if (strcmp(*state, "held") == 0) {
		g_clear_pointer(state, g_free);
		return invalid(error, "Axis keeps that file where its row says, and does not move it: move it where you want "
			"it, or remove it, yourself, and Axis lets the row go.");
	}
	return TRUE;
}

gboolean
axis_books_import_item_dismiss(
	AxisBooks    *self,
	gint64        item_id,
	const gchar  *user,
	GError      **error
){
	g_autofree gchar *id = int_text(item_id);
	g_autofree gchar *state = NULL;
	const gchar *params[1];
	gint64 root_id = 0;
	gboolean read = FALSE;
	AxisDbConn *conn;
	gboolean ok;

	(void)user;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	params[0] = id;
	ok = axis_db_conn_begin(conn, error) && person_item(conn, item_id, &state, &root_id, &read, error) &&
		axis_db_conn_exec(conn, "UPDATE book_import_item SET state = 'dismissed', finished_at = now(),"
			" next_try_at = NULL, updated_at = now() WHERE id = $1::bigint AND claim_name IS NULL"
			" AND state NOT IN ('done', 'dismissed', 'gone', 'placing', 'held')", 1, params, NULL, error) &&
		axis_db_conn_commit(conn, error);
	if (!ok)
		axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

gboolean
axis_books_import_item_retry(
	AxisBooks    *self,
	gint64        item_id,
	const gchar  *user,
	GError      **error
){
	g_autofree gchar *id = int_text(item_id);
	g_autofree gchar *state = NULL;
	const gchar *params[1];
	gint64 root_id = 0;
	gboolean read = FALSE;
	AxisDbConn *conn;
	gboolean ok;

	(void)user;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	params[0] = id;
	ok = axis_db_conn_begin(conn, error) && person_item(conn, item_id, &state, &root_id, &read, error);
	/* Never read, or refused by a check: checked again; else identified and
	 * moved again. */
	if (ok)
		ok = axis_db_conn_exec(conn, !read || strcmp(state, "refused") == 0 ?
			"UPDATE book_import_item SET state = 'settling', reason = NULL, reason_text = NULL, cut_at = NULL,"
			" sha256 = NULL, next_try_at = NULL, waiting_since = NULL, updated_at = now() WHERE id = $1::bigint"
			" AND claim_name IS NULL" :
			"UPDATE book_import_item SET state = 'identifying', reason = NULL, reason_text = NULL, tries = 0,"
			" next_try_at = NULL, waiting_since = NULL, candidates = CASE WHEN reason = 'several' THEN candidates END,"
			" book_id = CASE WHEN reason IN ('no_book', 'several', 'not_added', 'isbn_differs', 'folder_differs')"
			" THEN NULL ELSE book_id END, updated_at = now() WHERE id = $1::bigint AND claim_name IS NULL", 1, params,
			NULL, error) &&
			axis_db_conn_commit(conn, error);
	if (!ok)
		axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	if (ok)
		axis_books_import_folder_wake(self);
	return ok;
}

/* ── A person's Force import ────────────────────────────────────── */

static void
other_free(AxisBooksImportOther *other)
{
	g_free(other->path);
	g_free(other->folder_name);
	g_free(other);
}

void
axis_books_import_force_free(AxisBooksImportForce *force)
{
	if (force == NULL)
		return;
	g_free(force->folder_name);
	g_free(force->path);
	g_free(force->dest_name);
	g_free(force->dest_path);
	g_free(force->worse);
	g_clear_pointer(&force->olds, g_ptr_array_unref);
	g_clear_pointer(&force->others, g_ptr_array_unref);
	g_free(force);
}

/* The reasons of a second copy that a Force import may be asked for. */
#define FORCE_REASONS "'has_file', 'better_format', '" AXIS_BOOKS_IMPORT_FORCE_FAILED "'"

/* That the folder's format profile names a file of the book before the
 * item, in a sentence, or %NULL. */
static gchar *
worse_text(
	const Folder    *folder,
	const Item      *item,
	const GPtrArray *olds
){
	const AxisBooksImportOld *best = NULL;
	guint own = format_rank(folder, item->format);
	guint i;

	for (i = 0; i < olds->len; i++) {
		const AxisBooksImportOld *old = g_ptr_array_index(olds, i);

		if (best == NULL || format_rank(folder, old->format) < format_rank(folder, best->format))
			best = old;
	}
	if (best == NULL || best->format == AXIS_BOOK_FORMAT_NONE || format_rank(folder, best->format) >= own)
		return NULL;
	return g_strdup_printf("The format profile of this folder (%s) names %s before %s, so the book would get a format "
		"that the profile likes less than the one it has.", folder->profile_name != NULL ? folder->profile_name : "none",
		axis_book_format_label(best->format), axis_book_format_label(item->format));
}

/* The other files that wait for the book, and what becomes of each once
 * @item is its file: record() has them judged again, and then
 * book_refusal(), by the profile of each one's own import folder, takes for a
 * second copy what is not of a better format than the book's file, which
 * second_copies_run() moves when that folder cleans up. */
static gboolean
force_others(
	Run         *run,
	const Item  *item,
	GPtrArray  **others,
	GError     **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(Folder) folder = NULL;
	g_autofree gchar *id = int_text(item->id);
	g_autofree gchar *book = int_text(item->book_id);
	const gchar *params[2];
	guint i;

	*others = g_ptr_array_new_with_free_func((GDestroyNotify)other_free);
	params[0] = id;
	params[1] = book;
	if (!axis_db_conn_exec(run->conn, "SELECT path, format, size_bytes, root_id FROM book_import_item WHERE "
	        JUDGED_AGAIN " ORDER BY root_id, path, id LIMIT 1000", 2, params, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		const gchar *format = axis_db_result_get_text(rows, i, 1);
		AxisBooksImportOther *other;

		if (folder == NULL || folder->root_id != row_int(rows, i, 3)) {
			g_autoptr(AxisDbResult) found = NULL;

			g_clear_pointer(&folder, folder_free);
			params[0] = axis_db_result_get_text(rows, i, 3);
			if (!axis_db_conn_exec(run->conn, FOLDER_COLUMNS " AND r.id = $1::bigint", 1, params, &found, error))
				return FALSE;
			if (axis_db_result_get_n_rows(found) == 0)
				continue;
			folder = folder_of(found, 0);
		}
		other = g_new0(AxisBooksImportOther, 1);
		other->path = row_dup(rows, i, 0);
		other->folder_name = g_strdup(folder->name);
		other->size = (guint64)row_int(rows, i, 2);
		if (format == NULL || !axis_book_format_from_name(format, &other->format))
			other->format = AXIS_BOOK_FORMAT_NONE;
		other->better = format_rank(folder, other->format) < format_rank(folder, item->format);
		other->recycled = !other->better && folder->cleanup && folder->dest_root_id > 0;
		g_ptr_array_add(*others, other);
	}
	return TRUE;
}

/* What a Force import of the item would do now (@run's connection), looked
 * at on the disks, each of which must be one that Axis can write to; an error
 * in a sentence when it could not be done.  Nothing changes. */
static gboolean
force_read(
	Run                    *run,
	gint64                  item_id,
	AxisBooksImportForce  **out,
	GError                **error
){
	g_autoptr(AxisBooksImportForce) force = g_new0(AxisBooksImportForce, 1);
	g_autoptr(AxisDbResult) folders = NULL;
	g_autoptr(AxisDbResult) waits = NULL;
	g_autoptr(AxisDbResult) handed = NULL;
	g_autoptr(Folder) folder = NULL;
	g_autoptr(Item) item = NULL;
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autoptr(AxisVolumeGuard) dguard = NULL;
	g_autoptr(GError) local = NULL;
	g_autofree gchar *id = int_text(item_id);
	g_autofree gchar *root = NULL;
	g_autofree gchar *book = NULL;
	g_autofree gchar *name = NULL;
	g_autofree gchar *author = NULL;
	g_autofree gchar *title = NULL;
	AxisImportWatchValues now;
	const AxisBooksImportOld *twin = NULL;
	const gchar *params[1];
	struct stat st;
	gint top;
	gint dir = -1;
	gint fd;
	gint saved = 0;
	guint i;

	*out = NULL;
	params[0] = id;
	if (!item_load(run, item_id, &item, error) ||
	    !axis_db_conn_exec(run->conn, "SELECT root_id, state NOT IN ('done', 'dismissed', 'gone'), kind = 'book'"
	        " AND state = 'duplicate' AND reason IN (" FORCE_REASONS ") AND claim_name IS NULL AND sha256 IS NOT NULL"
	        " AND book_id IS NOT NULL FROM book_import_item WHERE id = $1::bigint", 1, params, &waits, error))
		return FALSE;
	if (item == NULL || axis_db_result_get_n_rows(waits) != 1 || !row_bool(waits, 0, 1)) {
		g_set_error_literal(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND, "That file no longer waits in an "
			"import folder.");
		return FALSE;
	}
	if (!row_bool(waits, 0, 2))
		return invalid(error, "That file does not wait as a second copy of a book any more: look at it on the Import "
			"folder page.");
	root = int_text(row_int(waits, 0, 0));
	params[0] = root;
	if (!axis_db_conn_exec(run->conn, FOLDER_COLUMNS " AND r.id = $1::bigint", 1, params, &folders, error))
		return FALSE;
	if (axis_db_result_get_n_rows(folders) == 0) {
		g_set_error_literal(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND, "That import folder is gone.");
		return FALSE;
	}
	folder = folder_of(folders, 0);
	if (folder->dest_root_id <= 0)
		return invalid(error, "Choose where this import folder's books are filed first.");
	book = int_text(item->book_id);
	params[0] = book;
	if (!axis_db_conn_exec(run->conn, "SELECT folder_name FROM book_handover WHERE book_id = $1::bigint"
	        " AND state IN ('handed', 'not_taken') LIMIT 1", 1, params, &handed, error))
		return FALSE;
	if (axis_db_result_get_n_rows(handed) > 0) {
		g_set_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID, "The book was handed to the ingest folder %s, "
			"and that file waits to be taken, so Axis files no other one for it.", axis_db_result_get_text(handed, 0, 0));
		return FALSE;
	}
	if (!present_files(run->conn, item->book_id, &force->olds, error))
		return FALSE;
	if (force->olds == NULL)
		return invalid(error, "The book has no file in a Books folder now, so there is nothing to replace: select "
			AXIS_BOOKS_IMPORT_TRY_LABEL " on the Import folder page.");
	if (force->olds->len > AXIS_BOOKS_IMPORT_MAX_REPLACED)
		return invalid(error, "The book has more than " G_STRINGIFY(AXIS_BOOKS_IMPORT_MAX_REPLACED) " files, too many "
			"to replace at once: look at them on the Duplicates page first.");
	if (!axis_books_file_place(run->conn, item->book_id, &author, &title, error))
		return FALSE;

	/* The file, on a disk that it can be moved out of. */
	guard = axis_volume_guard_acquire(run->self->storage, folder->volume_id, AXIS_VOLUME_INTENT_WRITE, &local);
	top = guard != NULL ? open_root(guard, folder->rel_path, &local) : -1;
	if (top < 0) {
		g_set_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID, "Axis cannot write to the import folder %s now, "
			"so nothing is replaced: %s", folder->name, local->message);
		return FALSE;
	}
	fd = axis_import_watch_open(top, item->path, &dir, &name, &st, &local);
	close(top);
	close_fd(&dir);
	if (fd >= 0) {
		axis_import_watch_values_of(&st, &now);
		close(fd);
	}
	if (fd < 0 || !axis_import_watch_values_equal(&now, &item->values))
		return invalid(error, "The file is not the one that Axis read any more: it changed, or another file has its "
			"name now, or it is gone. Axis looks at it again by itself.");

	/* Where it goes. */
	{
		g_autoptr(GString) stored = g_string_new(NULL);

		axis_library_name_encode(stored, author, strlen(author));
		g_string_append_c(stored, '/');
		axis_library_name_encode(stored, title, strlen(title));
		g_free(item->dest_dir);
		item->dest_dir = g_string_free(g_steal_pointer(&stored), FALSE);
		g_free(item->dest_name);
		item->dest_name = g_strdup_printf("%s - %s.%s", title, author, extension_of(item));
	}
	g_clear_error(&local);
	dguard = axis_volume_guard_acquire(run->self->storage, folder->dest_volume_id, AXIS_VOLUME_INTENT_WRITE, &local);
	if (dguard == NULL) {
		g_set_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID, "Axis cannot write to the disk of the Books "
			"folder %s now, so nothing is replaced: %s", folder->dest_name, local->message);
		return FALSE;
	}

	/* The book's files, each at its place on a disk that Axis can write
	 * to. */
	for (i = 0; i < force->olds->len; i++) {
		AxisBooksImportOld *old = g_ptr_array_index(force->olds, i);
		g_autoptr(AxisVolumeGuard) own = NULL;
		g_autofree gchar *shown = shown_path(old->rel_path);
		OldLook look;

		g_clear_error(&local);
		own = axis_volume_guard_acquire(run->self->storage, old->volume_id, AXIS_VOLUME_INTENT_WRITE, &local);
		look = own != NULL ? old_look(own, old, OLD_BY_INODE, NULL, NULL, &now, &local) : OLD_UNSEEN;
		if (look == OLD_UNSEEN) {
			g_set_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID, "Axis cannot %s the book's file %s now, so "
				"nothing is replaced: %s", own != NULL ? "look at" : "write to the disk of", shown, local->message);
			return FALSE;
		}
		if (look != OLD_THERE) {
			g_set_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID, "The book's file %s is not on its disk as "
				"the library records it (it changed, or it is gone), so nothing is replaced: scan the library, then "
				"look again.", shown);
			return FALSE;
		}
		/* (Its move would change the other name's file, too.) */
		if (now.dev == item->values.dev && now.ino == item->values.ino) {
			g_set_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID, "This file is the book's own file %s under "
				"another name (a hard link), so there is nothing to replace. If you do not want it in the import folder, "
				"delete it there: the book keeps its file.", shown);
			return FALSE;
		}
		old->mtime_ns = now.mtime_ns;
		old->ctime_ns = now.ctime_ns;
	}
	item->olds = g_ptr_array_ref(force->olds);
	twin = twin_of(item, folder->dest_root_id);
	/* A file that is none of the book's at the very name. */
	dir = -1;
	if (axis_storage_open_dir_beneath(axis_volume_guard_get_fd(dguard), folder->dest_rel_path, item->dest_dir, &dir,
	        &saved) == AXIS_STORAGE_OPEN_OK) {
		gboolean taken = fstatat(dir, item->dest_name, &st, AT_SYMLINK_NOFOLLOW) == 0 &&
			(twin == NULL || (guint64)st.st_ino != twin->ino);

		close(dir);
		if (taken) {
			g_set_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID, "A file named %s is in the book's folder in "
				"%s already, and it is not one that Axis lists for the book, so Axis does not replace it. Move or "
				"rename that file, or scan the library, then look again.", item->dest_name, folder->dest_name);
			return FALSE;
		}
	}
	force->item_id = item->id;
	force->folder_name = g_strdup(folder->name);
	force->path = g_strdup(item->path);
	force->format = item->format;
	force->values = item->values;
	force->dest_root_id = folder->dest_root_id;
	force->dest_name = g_strdup(folder->dest_name);
	force->dest_path = dest_rel(item);
	force->worse = worse_text(folder, item, force->olds);
	if (!force_others(run, item, &force->others, error))
		return FALSE;
	*out = g_steal_pointer(&force);
	return TRUE;
}

gboolean
axis_books_import_item_force_review(
	AxisBooks             *self,
	gint64                 item_id,
	AxisBooksImportForce **force,
	GError               **error
){
	Run run;
	gboolean ok;

	g_return_val_if_fail(self != NULL && force != NULL, FALSE);

	*force = NULL;
	memset(&run, 0, sizeof(run));
	run.self = self;
	run.conn = axis_db_pool_acquire(self->pool, error);
	if (run.conn == NULL)
		return FALSE;
	ok = ensure_settings(run.conn, error) && force_read(&run, item_id, force, error);
	axis_db_pool_release(self->pool, run.conn);
	return ok;
}

/* Whether what is to be replaced now (@force) is what the page showed. */
static gboolean
force_as_shown(
	const AxisBooksImportForce    *force,
	const AxisImportWatchValues   *shown,
	gint64                         dest_root_id,
	const AxisBooksImportOldShown *olds,
	guint                          n_olds,
	GError                       **error
){
	gboolean same = axis_import_watch_values_equal(shown, &force->values) && dest_root_id == force->dest_root_id &&
		n_olds == force->olds->len;
	guint i;

	for (i = 0; same && i < n_olds; i++) {
		const AxisBooksImportOld *old = g_ptr_array_index(force->olds, i);

		same = olds[i].file_id == old->file_id && olds[i].ino == old->ino && olds[i].size == old->size &&
			olds[i].mtime_ns == old->mtime_ns && olds[i].ctime_ns == old->ctime_ns;
	}
	return same || invalid(error, "The page is out of date: the file, a file of its book or the folder it is filed into "
		"is not what the page showed any more. Axis moved nothing. Open " AXIS_BOOKS_IMPORT_FORCE_LABEL " again to see "
		"what it would replace now.");
}

/* What plugins say of each file being replaced, as an import asks before it
 * puts a file in the place of another: refused, with the plugin's words, when
 * one is against it, or has a say and cannot answer.  Asked when the person
 * says so, with no connection to the database held (a plugin may take its
 * time), and so that they read the answer at once. */
static gboolean
force_ask(
	AxisBooks                   *self,
	const AxisBooksImportForce  *force,
	GError                     **error
){
	guint i;

	for (i = 0; i < force->olds->len; i++) {
		const AxisBooksImportOld *old = g_ptr_array_index(force->olds, i);
		g_autoptr(GString) rel = NULL;
		g_autofree gchar *original = old_original(old);
		g_autofree gchar *file = int_text(old->file_id);
		g_autofree gchar *size = int_text((gint64)old->size);
		g_autofree gchar *title = axis_plugin_title_of_file(self->pool, old->file_id);
		g_autofree gchar *path = NULL;
		g_autofree gchar *reason = NULL;
		/* Of this very file of the import folder and this very file of the
		 * book: what a person releases is nothing else. */
		g_autofree gchar *entity = g_strdup_printf("import-folder:%" G_GINT64_FORMAT ":%" G_GUINT64_FORMAT ":file:%"
			G_GINT64_FORMAT ":%" G_GUINT64_FORMAT, force->item_id, force->values.ino, old->file_id, old->ino);

		path = axis_library_name_decode(original, &rel) ? g_build_filename(old->volume_path != NULL ? old->volume_path :
			"/", rel->str, NULL) : g_strdup(original);
		if (axis_plugin_guard("replace.before", entity, path, &reason, "file_id", file, "file_path", path, "library",
		        old->root_name, "title", title, "size_bytes", size, "by", "import", NULL) == AXIS_PLUGIN_GUARD_PASS)
			continue;
		return invalid(error, reason != NULL ? reason : "A plugin is against replacing the book's file.");
	}
	return TRUE;
}

gboolean
axis_books_import_item_force(
	AxisBooks                     *self,
	gint64                         item_id,
	const AxisImportWatchValues   *shown,
	gint64                         dest_root_id,
	const AxisBooksImportOldShown *olds,
	guint                          n_olds,
	const gchar                   *user,
	GError                       **error
){
	g_autoptr(AxisBooksImportForce) force = NULL;
	g_autoptr(AxisDbResult) marked = NULL;
	g_autofree gchar *state = NULL;
	g_autofree gchar *id = int_text(item_id);
	g_autofree gchar *dest = int_text(dest_root_id);
	g_autofree gchar *valid = user != NULL ? g_utf8_make_valid(user, -1) : NULL;
	g_autofree gchar *who = valid != NULL && valid[0] != '\0' ?
		g_utf8_substring(valid, 0, MIN(g_utf8_strlen(valid, -1), 200)) : g_strdup("a person");
	const gchar *params[11];
	gint64 root_id = 0;
	gboolean read = FALSE;
	gboolean ok;
	Run run;
	guint i;

	g_return_val_if_fail(self != NULL && shown != NULL && (olds != NULL || n_olds == 0), FALSE);

	if (axis_plugin_guards("replace.before")) {
		g_autoptr(AxisBooksImportForce) asked = NULL;

		if (!axis_books_import_item_force_review(self, item_id, &asked, error) ||
		    !force_as_shown(asked, shown, dest_root_id, olds, n_olds, error) || !force_ask(self, asked, error))
			return FALSE;
	}
	memset(&run, 0, sizeof(run));
	run.self = self;
	run.conn = axis_db_pool_acquire(self->pool, error);
	if (run.conn == NULL)
		return FALSE;
	/* One transaction, the file's row held from the first look to the
	 * last. */
	ok = ensure_settings(run.conn, error) && axis_db_conn_begin(run.conn, error) &&
		person_item(run.conn, item_id, &state, &root_id, &read, error) && force_read(&run, item_id, &force, error);
	ok = ok && force_as_shown(force, shown, dest_root_id, olds, n_olds, error);
	/* Not while the clean-up is moving the file to the recycle folder. */
	params[0] = id;
	params[1] = dest;
	ok = ok && axis_db_conn_exec(run.conn, "UPDATE book_import_item i SET state = 'identifying', reason = NULL,"
		" reason_text = NULL, dest_root_id = $2::bigint, candidates = NULL, tries = 0, next_try_at = NULL,"
		" waiting_since = NULL, copy_judged = false, updated_at = now() WHERE i.id = $1::bigint"
		" AND i.state = 'duplicate' AND i.claim_name IS NULL AND NOT EXISTS (SELECT 1 FROM book_import_removal m"
		"  JOIN import_recycle c ON c.id = m.recycle_id WHERE m.item_id = i.id AND c.state = 'moving') RETURNING i.id",
		2, params, &marked, error);
	if (ok && axis_db_result_get_n_rows(marked) != 1)
		ok = invalid(error, "Axis is moving that file to the recycle folder of its disk now.");
	ok = ok && axis_db_conn_exec(run.conn, "DELETE FROM book_import_replace WHERE item_id = $1::bigint", 1, params, NULL,
		error);
	for (i = 0; ok && i < force->olds->len; i++) {
		const AxisBooksImportOld *old = g_ptr_array_index(force->olds, i);
		g_autofree gchar *file = int_text(old->file_id);
		g_autofree gchar *root = int_text(old->root_id);
		g_autofree gchar *volume = int_text(old->volume_id);
		g_autofree gchar *ino = int_text((gint64)old->ino);
		g_autofree gchar *size = int_text((gint64)old->size);
		g_autofree gchar *mtime = int_text(old->mtime_ns);
		g_autofree gchar *ctime = int_text(old->ctime_ns);

		params[1] = file;
		params[2] = root;
		params[3] = volume;
		params[4] = old->rel_path;
		params[5] = axis_book_format_name(old->format);
		params[6] = ino;
		params[7] = size;
		params[8] = mtime;
		params[9] = ctime;
		params[10] = who;
		ok = axis_db_conn_exec(run.conn, "INSERT INTO book_import_replace (item_id, file_id, root_id, volume_id, rel_path,"
			" format, inode, size_bytes, mtime_ns, ctime_ns, by_user) VALUES ($1::bigint, $2::bigint, $3::bigint,"
			" $4::bigint, $5, $6, $7::bigint, $8::bigint, $9::bigint, $10::bigint, $11)", 11, params, NULL, error);
	}
	ok = ok && axis_db_conn_commit(run.conn, error);
	if (!ok)
		axis_db_conn_rollback(run.conn, NULL);
	axis_db_pool_release(self->pool, run.conn);
	if (ok)
		axis_books_import_folder_wake(self);
	return ok;
}

gboolean
axis_books_import_items_delete(
	AxisBooks                   *self,
	gint64                       root_id,
	const gint64                *item_ids,
	const AxisImportWatchValues *shown,
	guint                        n_items,
	const gchar                 *reason,
	const gchar                 *user,
	AxisBooksImportDeleted      *deleted,
	GError                     **error
){
	g_autoptr(GHashTable) shown_of = g_hash_table_new(g_int64_hash, g_int64_equal);
	g_autoptr(AxisDbResult) folders = NULL;
	g_autoptr(AxisDbResult) owners = NULL;
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(Folder) folder = NULL;
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autoptr(GError) local = NULL;
	g_autoptr(GString) ids = g_string_new("{");
	g_autofree gchar *root = int_text(root_id);
	AxisBooksImportFolderReport report;
	const gchar *params[3];
	Run run;
	gboolean ok = TRUE;
	gint top = -1;
	guint i;

	g_return_val_if_fail(self != NULL && deleted != NULL, FALSE);

	memset(deleted, 0, sizeof(*deleted));
	if (item_ids == NULL || shown == NULL || n_items == 0 || n_items > AXIS_BOOKS_IMPORT_MAX_WAITING)
		return invalid(error, "Choose the files to delete.");
	for (i = 0; i < n_items; i++) {
		g_string_append_printf(ids, "%s%" G_GINT64_FORMAT, i == 0 ? "" : ",", item_ids[i]);
		g_hash_table_insert(shown_of, (gpointer)&item_ids[i], (gpointer)&shown[i]);
	}
	g_string_append_c(ids, '}');
	memset(&run, 0, sizeof(run));
	memset(&report, 0, sizeof(report));
	run.self = self;
	run.report = &report;
	run.now = now_us();
	run.settle_us = AXIS_BOOKS_IMPORT_SETTLE_DEFAULT_S * G_USEC_PER_SEC;
	run.dir_mode = axis_import_watch_dir_mode(self->settings);
	run.retention_s = axis_books_import_folder_retention(self);
	run.deadline = G_MAXINT64;
	run.conn = axis_db_pool_acquire(self->pool, error);
	if (run.conn == NULL)
		return FALSE;
	params[0] = root;
	params[1] = ids->str;
	ok = ensure_settings(run.conn, error) &&
		axis_db_conn_exec(run.conn, FOLDER_COLUMNS " AND r.id = $1::bigint", 1, params, &folders, error) &&
		axis_db_conn_exec(run.conn, "SELECT count(*), count(*) FILTER (WHERE root_id <> $1::bigint)"
			" FROM book_import_item WHERE id = ANY ($2::bigint[])", 2, params, &owners, error);
	if (ok && axis_db_result_get_n_rows(folders) == 0) {
		g_set_error_literal(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND, "That import folder is gone.");
		ok = FALSE;
	}
	/* A file of another import folder than the one asked for: nothing is
	 * deleted. */
	if (ok && row_int(owners, 0, 1) > 0) {
		g_set_error_literal(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND, "That file is not in that import "
			"folder, so Axis deleted nothing.");
		ok = FALSE;
	}
	if (ok && row_int(owners, 0, 0) == 0) {
		g_set_error_literal(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND, "That file no longer waits in an "
			"import folder.");
		ok = FALSE;
	}
	/* (A file whose reason is another than the one asked for now stays.) */
	params[2] = reason;
	if (ok)
		ok = axis_db_conn_exec(run.conn, ITEM_COLUMNS " WHERE root_id = $1::bigint AND id = ANY ($2::bigint[])"
			" AND ($3::text IS NULL OR reason = $3) ORDER BY path, id", 3, params, &rows, error);
	if (ok) {
		deleted->not_waiting = (guint)(row_int(owners, 0, 0) - axis_db_result_get_n_rows(rows));
		folder = folder_of(folders, 0);
		run.cleanup = folder->cleanup;
		guard = axis_volume_guard_acquire(self->storage, folder->volume_id, AXIS_VOLUME_INTENT_WRITE, &local);
		top = guard != NULL ? open_root(guard, folder->rel_path, &local) : -1;
		if (top < 0) {
			g_set_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID, "Axis cannot write to the import folder %s "
				"now (%s), so it deleted nothing.", folder->name, local != NULL ? local->message : "its disk is away");
			ok = FALSE;
		}
	}
	for (i = 0; ok && i < axis_db_result_get_n_rows(rows) && !run.stopped; i++) {
		g_autoptr(Item) item = item_of(rows, i);
		g_autofree gchar *why = NULL;
		const AxisImportWatchValues *was = g_hash_table_lookup(shown_of, &item->id);
		RemovalOutcome outcome;
		Removal r;

		/* Only a file that waits for a person, and that Axis is not moving or
		 * keeping in its work area. */
		if (strcmp(item->kind, "book") != 0 || (strcmp(item->state, "waiting") != 0 &&
		    strcmp(item->state, "duplicate") != 0 && strcmp(item->state, "refused") != 0) ||
		    item->claim_name != NULL) {
			deleted->not_waiting++;
			continue;
		}
		/* Only the file the page showed: a row that the look found another
		 * file at, or a file that changed, since, stays. */
		if (was == NULL || !axis_import_watch_values_equal(was, &item->values)) {
			deleted->changed++;
			continue;
		}
		memset(&r, 0, sizeof(r));
		r.kind = "person";
		r.item_id = item->id;
		r.path = item->path;
		r.values = *was;
		r.user = user;
		ok = remove_file(&run, folder, guard, top, &r, &outcome, &why, NULL, error);
		if (!ok)
			break;
		switch (outcome) {
		case REMOVAL_DONE:
			deleted->removed++;
			break;
		case REMOVAL_FILE_CHANGED:
			/* Not the file the page showed: read again. */
			deleted->changed++;
			ok = item_resettle(&run, item, NULL, error);
			break;
		case REMOVAL_ROW_CHANGED:
		case REMOVAL_VERDICT:
			/* Axis changed its row meanwhile (or removes it now): left. */
			deleted->changed++;
			break;
		case REMOVAL_GONE:
			deleted->gone++;
			break;
		case REMOVAL_STOPPED:
			run.stopped = TRUE;
			break;
		case REMOVAL_FAILED:
		default:
			deleted->failed++;
			if (deleted->problem == NULL)
				deleted->problem = g_strdup(why != NULL ? why : "the disk refused");
			break;
		}
	}
	if (ok && n_items == 1 && deleted->not_waiting == 1) {
		g_set_error_literal(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND, "That file no longer waits in an "
			"import folder.");
		ok = FALSE;
	}
	if (ok && n_items == 1 && deleted->changed == 1) {
		g_set_error_literal(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID, "The file at that name is not the one "
			"the page showed any more (it changed, or another file has its name now). Axis left it, and reads it "
			"again: look at it on the Import folder page, and delete it from there if you still want to.");
		ok = FALSE;
	}
	if (top >= 0)
		close(top);
	axis_db_pool_release(self->pool, run.conn);
	if (ok && deleted->removed > 0 && folder->cleanup)
		axis_books_import_folder_wake(self);
	return ok;
}

void
axis_books_import_deleted_clear(AxisBooksImportDeleted *deleted)
{
	g_clear_pointer(&deleted->problem, g_free);
}

gboolean
axis_books_import_item_choose(
	AxisBooks    *self,
	gint64        item_id,
	gint64        title_id,
	const gchar  *user,
	GError      **error
){
	g_autoptr(AxisDbResult) folders = NULL;
	g_autoptr(AxisDbResult) marked = NULL;
	g_autoptr(Item) item = NULL;
	g_autoptr(Folder) folder = NULL;
	g_autoptr(GError) local = NULL;
	g_autofree gchar *state = NULL;
	g_autofree gchar *root = NULL;
	g_autofree gchar *id = int_text(item_id);
	gint64 root_id = 0;
	gboolean read = FALSE;
	gboolean not_added = FALSE;
	const gchar *params[2];
	AxisMetaTitleAnswer answer;
	Run run;
	AxisBooksImportFolderReport report;
	gboolean ok;

	/* The title's whole record first, when the provider answers in time
	 * (what is stored is enough when it does not): never while the file's
	 * row is held. */
	memset(&answer, 0, sizeof(answer));
	if (axis_meta_get_title(self->meta, title_id, AXIS_BOOKS_META_WAIT_MS, &answer, &local))
		axis_meta_title_answer_clear(&answer);
	else if (g_error_matches(local, AXIS_META_ERROR, AXIS_META_ERROR_NOT_FOUND))
		return invalid(error, "there is no such title");
	memset(&run, 0, sizeof(run));
	memset(&report, 0, sizeof(report));
	run.self = self;
	run.report = &report;
	run.now = now_us();
	run.conn = axis_db_pool_acquire(self->pool, error);
	if (run.conn == NULL)
		return FALSE;
	/* One transaction, the file's row held from the first look to the
	 * last: the book is added only when the file is set to be filed. */
	ok = ensure_settings(run.conn, error) && axis_db_conn_begin(run.conn, error) &&
		person_item(run.conn, item_id, &state, &root_id, &read, error);
	if (ok && !read)
		ok = invalid(error, "Axis has not read that file yet: it is checked first.");
	if (ok && strcmp(state, "refused") == 0)
		ok = invalid(error, "That file was refused by its checks, and Axis does not file it.");
	if (ok) {
		root = int_text(root_id);
		params[0] = root;
		ok = axis_db_conn_exec(run.conn, FOLDER_COLUMNS " AND r.id = $1::bigint", 1, params, &folders, error) &&
			item_load(&run, item_id, &item, error);
	}
	if (ok && (axis_db_result_get_n_rows(folders) == 0 || item == NULL)) {
		g_set_error_literal(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND, "That file no longer waits in an "
			"import folder.");
		ok = FALSE;
	}
	if (ok) {
		folder = folder_of(folders, 0);
		if (folder->dest_root_id <= 0)
			ok = invalid(error, "Choose where this import folder's books are filed first.");
	}
	/* The person's choice adds the book when Books does not have it, even
	 * when the folder adds none by itself, and even when this file added it
	 * once. */
	if (ok) {
		item->added_book = FALSE;
		ok = book_of_work(&run, folder, item, title_id, TRUE, user, state, FALSE, &not_added, error);
	}
	if (ok && (not_added || item->book_id <= 0))
		ok = invalid(error, "Axis could not add that book.");
	if (ok) {
		params[0] = id;
		params[1] = state;
		ok = axis_db_conn_exec(run.conn, "UPDATE book_import_item SET state = 'identifying', reason = NULL,"
			" reason_text = NULL, candidates = NULL, tries = 0, next_try_at = NULL, waiting_since = NULL,"
			" updated_at = now() WHERE id = $1::bigint AND state = $2 AND claim_name IS NULL RETURNING id", 2, params,
			&marked, error);
		if (ok && axis_db_result_get_n_rows(marked) != 1) {
			g_set_error_literal(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND, "That file no longer waits in "
				"an import folder.");
			ok = FALSE;
		}
	}
	if (ok)
		ok = axis_db_conn_commit(run.conn, error);
	if (!ok)
		axis_db_conn_rollback(run.conn, NULL);
	axis_db_pool_release(self->pool, run.conn);
	if (ok)
		axis_books_import_folder_wake(self);
	return ok;
}

/* ── Notices ────────────────────────────────────────────────────── */

/* The rows that wait for a person: as the page lists them. */
#define NEEDS_PERSON \
	"(i.state IN ('waiting', 'duplicate', 'refused', 'held')" \
	" OR (i.state = 'done' AND i.claim_name IS NOT NULL AND i.reason IS NOT NULL)" \
	" OR (i.reason = 'failed' AND i.state IN ('settling', 'checking', 'identifying', 'placing'))" \
	" OR (i.reason = '" AXIS_BOOKS_IMPORT_FORCE_WAITS "' AND i.state = 'placing')" \
	" OR (i.state = 'identifying' AND i.reason = 'provider'" \
	"  AND i.waiting_since <= to_timestamp(%" G_GINT64_FORMAT ")))"

/* Why one file waits, in a notice. */
static const gchar *
notice_why(
	const gchar *state,
	const gchar *reason,
	gboolean     cleanup
){
	if (strcmp(state, "held") == 0)
		return "Axis could not finish or undo a move that did not end, and keeps the file where the page says: "
			"move it where you want it, or remove it";
	if (strcmp(state, "done") == 0)
		return "it is filed, but Axis kept the file it copied it from in the work area of its disk: remove that file "
			"yourself";
	if (g_strcmp0(reason, "failed") == 0)
		return "Axis could not handle it, and tries again in an hour";
	if (strcmp(state, "placing") == 0)
		return "Axis stopped while it put this file in the place of its book's file, and waits before it goes on: the "
			"page says for what";
	if (strcmp(state, "duplicate") == 0 && g_strcmp0(reason, "better_format") == 0)
		return "it is a better format than its book's file, and Axis never replaces a book's file by itself, so it "
			"stays there: select Force import to file it in place of the book's file, delete it if you do not want "
			"it, or dismiss it";
	if (strcmp(state, "duplicate") == 0 && g_strcmp0(reason, AXIS_BOOKS_IMPORT_FORCE_FAILED) == 0)
		return "Axis could not file it in place of its book's file, as you asked, and the page says why";
	if (strcmp(state, "duplicate") == 0 && cleanup)
		return "it is a second copy of a book that has a file: Axis moves it to the recycle folder of its disk once "
			"it knows it to be a copy of the book's file, and the page says why if it does not";
	if (strcmp(state, "duplicate") == 0)
		return "its book already has a file, and Clean up after filing is off for this folder, so it stays there";
	if (strcmp(state, "refused") == 0)
		return "Axis refused it (locked, broken, too large or small, or a format the profile does not take), so "
			"it stays there";
	if (strcmp(state, "identifying") == 0)
		return "the books provider has not answered for a day, so Axis cannot find its book";
	if (g_strcmp0(reason, "several") == 0)
		return "more than one book fits it: choose the one it is";
	if (g_strcmp0(reason, "isbn_differs") == 0)
		return "its ISBN is that of another book than it says it is: choose the book it is";
	if (g_strcmp0(reason, "folder_differs") == 0)
		return "its folders name another book than it says it is: choose its book";
	if (g_strcmp0(reason, "folder_alike") == 0)
		return "it and another file of its folder give no title of their own, and Axis cannot tell which of them is "
			"the book: choose the book for the one that is it";
	if (g_strcmp0(reason, "not_added") == 0)
		return "its book is not in Books, and the folder does not add it: choose the book";
	if (g_strcmp0(reason, "no_destination") == 0)
		return "the import folder has no folder to file books into yet";
	if (g_strcmp0(reason, "too_many") == 0)
		return "1,000 files wait already, so Axis has not read it yet";
	if (g_strcmp0(reason, "cannot_move") == 0)
		return "Axis cannot move files out of the folder it is in, and the page says why";
	if (g_strcmp0(reason, "changed") == 0 || g_strcmp0(reason, "copy_differs") == 0)
		return "it changed while Axis moved it, so it stays there";
	if (g_strcmp0(reason, "copy_failed") == 0 || g_strcmp0(reason, "dest_unwritable") == 0)
		return "Axis could not write it to the Books folder, so it stays there";
	if (g_strcmp0(reason, "lost") == 0)
		return "Axis cannot find the file it was moving";
	if (g_strcmp0(reason, "name_taken") == 0)
		return "a file has its name in the library already, so it stays there";
	return "Axis found no book that it fits: choose its book";
}

gboolean
axis_books_import_folder_attention(
	AxisBooks                   *self,
	const AxisAttentionReading  *reading,
	GPtrArray                   *items,
	GError                     **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(AxisDbResult) groups = NULL;
	gint64 day_ago = reading->now_us / G_USEC_PER_SEC - AXIS_BOOKS_IMPORT_PROVIDER_NOTICE_S;
	/* (A number of the reading's own, never anything of a file.) */
	g_autofree gchar *sql = g_strdup_printf(
		"SELECT i.id, i.path, r.name, i.state, i.reason, (extract(epoch FROM i.updated_at) * 1000000)::bigint,"
		" (extract(epoch FROM coalesce(i.waiting_since, i.updated_at)) * 1000000)::bigint, coalesce(f.cleanup, true)"
		" FROM book_import_item i JOIN library_root r ON r.id = i.root_id"
		" LEFT JOIN book_import_folder f ON f.root_id = i.root_id"
		" WHERE i.kind = 'book' AND i.notice_group IS NULL AND " NEEDS_PERSON
		" ORDER BY i.id LIMIT 1000", day_ago);
	/* The files a look found more than three of: one notice for those of
	 * them that wait, naming the first three by their paths. */
	g_autofree gchar *group_sql = g_strdup_printf(
		"SELECT i.notice_group, r.name, count(*), max((extract(epoch FROM i.updated_at) * 1000000)::bigint),"
		" min((extract(epoch FROM coalesce(i.waiting_since, i.updated_at)) * 1000000)::bigint),"
		" (array_agg(i.path ORDER BY i.path))[1], (array_agg(i.path ORDER BY i.path))[2],"
		" (array_agg(i.path ORDER BY i.path))[3]"
		" FROM book_import_item i JOIN library_root r ON r.id = i.root_id"
		" WHERE i.kind = 'book' AND i.notice_group IS NOT NULL AND " NEEDS_PERSON
		" GROUP BY i.notice_group, r.name ORDER BY i.notice_group LIMIT 1000", day_ago);
	guint i;

	if (!axis_db_pool_query_bounded(self->pool, sql, reading->deadline_ms, &result, error) ||
	    !axis_db_pool_query_bounded(self->pool, group_sql, reading->deadline_ms, &groups, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		g_autofree gchar *subject = int_text(row_int(result, i, 0));
		g_autofree gchar *href = g_strdup_printf(AXIS_BOOKS_IMPORT_FOLDER_PATH "#item-%s", subject);
		g_autofree gchar *shown = shown_path(axis_db_result_get_text(result, i, 1));
		g_autofree gchar *tail = NULL;
		AxisAttentionItem *item;

		tail = g_strdup_printf(" in the import folder %s waits for you: %s.", axis_db_result_get_text(result, i, 2),
			notice_why(axis_db_result_get_text(result, i, 3), axis_db_result_get_text(result, i, 4),
			row_bool(result, i, 7)));
		item = axis_attention_item_new("books.import_folder", subject, AXIS_ATTENTION_WAITING, 1,
			row_int(result, i, 5));
		axis_attention_item_say(item, "The file ", shown, tail);
		axis_attention_item_link(item, href, "Open the Import folder page");
		item->since_us = row_int(result, i, 6);
		g_ptr_array_add(items, item);
	}
	for (i = 0; i < axis_db_result_get_n_rows(groups); i++) {
		g_autofree gchar *subject = int_text(row_int(groups, i, 0));
		g_autoptr(GString) names = g_string_new(NULL);
		g_autofree gchar *text = NULL;
		g_autofree gchar *tail = NULL;
		gint64 n = row_int(groups, i, 2);
		AxisAttentionItem *item;
		guint k;

		for (k = 0; k < 3 && (gint64)k < n; k++) {
			g_autofree gchar *shown = shown_path(axis_db_result_get_text(groups, i, 5 + k));

			if (k > 0)
				g_string_append(names, k + 1 == MIN(n, 3) && n <= 3 ? " and " : ", ");
			g_string_append(names, shown);
		}
		if (n == 1) {
			text = g_strdup_printf("One file that Axis found among others in the import folder %s waits for you: ",
				axis_db_result_get_text(groups, i, 1));
			tail = g_strdup(". See why on the page.");
		} else {
			text = g_strdup_printf("%" G_GINT64_FORMAT " files that Axis found together in the import folder %s "
				"wait for you%s: ", n, axis_db_result_get_text(groups, i, 1), n > 3 ? ", the first of them" : "");
			tail = g_strdup(n > 3 ? ", and more. See why on the page." : ". See why on the page.");
		}
		item = axis_attention_item_new("books.import_folder_group", subject, AXIS_ATTENTION_WAITING, (guint64)n,
			row_int(groups, i, 3));
		axis_attention_item_say(item, text, names->str, tail);
		axis_attention_item_link(item, AXIS_BOOKS_IMPORT_FOLDER_PATH "#waiting", "Open the Import folder page");
		item->since_us = row_int(groups, i, 4);
		g_ptr_array_add(items, item);
	}
	return TRUE;
}
