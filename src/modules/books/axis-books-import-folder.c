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
 * its book, try again or dismiss it (the page, axis-books-import-folder-
 * page.c).  The watch of the folder (which files have stopped changing, the
 * read lease, the comparison of a file with its record) is the shared
 * import layer's (import/axis-import-watch.c); the checks, the
 * identification, the name and the record are Books'.
 *
 * What is never done: a file is never deleted, replaced or moved unless it
 * is checked, identified, its book has no file, and its SHA-256 read through
 * an open descriptor is the one recorded; a folder is never removed; nothing
 * found in a file is run; a symbolic link is never followed.  The questions
 * E1 to E6 of section 7 are built with their defaults: no archive is
 * unpacked; two looks books.import_settle (2 minutes) apart and that long
 * after the change time; the profile "Ebook, any format"; a book that Books
 * does not have is added, monitored; a destination on another disk gets a
 * verified copy, and then the claimed file is removed; folders stay.
 */

#include "modules/books/axis-books-import-folder.h"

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
#include "modules/books/axis-books-convert.h"
#include "modules/books/axis-books-private.h"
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

/* The watch lists a file of a book format, or an archive; the rest are the
 * other files left there. */
static gboolean
wanted(
	const gchar *name,
	gpointer     data
){
	(void)data;
	return axis_book_file_format_of_name(name, strlen(name)) != AXIS_BOOK_FORMAT_NONE || is_archive(name);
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
	" v.path FROM library_root r JOIN book_import_folder f ON f.root_id = r.id JOIN volume v ON v.id = r.volume_id" \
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
	g_free(item);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC(Item, item_free)

#define ITEM_COLUMNS \
	"SELECT id, path, state, kind, format, dev, inode, size_bytes, mtime_ns, ctime_ns," \
	" (extract(epoch FROM still_since) * 1000000)::bigint, looks_still, sha256," \
	" coalesce((extract(epoch FROM cut_at) * 1000000)::bigint, 0), said_title, said_authors, said_language," \
	" said_isbn, coalesce(book_id, 0), added_book, claim_name, dest_dir, dest_name, dest_temp, tries," \
	" coalesce((extract(epoch FROM next_try_at) * 1000000)::bigint, 0), coalesce(dest_root_id, 0)" \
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

/* The item stops in @state ("waiting", "duplicate", "refused") for a
 * person, with @reason and its sentence. */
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
	g_autofree gchar *cut = g_utf8_substring(text, 0, MIN(g_utf8_strlen(text, -1), 2000));
	const gchar *params[4];

	params[0] = id;
	params[1] = state;
	params[2] = reason;
	params[3] = cut;
	/* (Never a row a person settled meanwhile; and never one that names a
	 * claimed file, which the table refuses: a claim is given back, cleared
	 * once its file is gone, or held, before.) */
	return axis_db_conn_exec(run->conn, unchosen ? "UPDATE book_import_item SET state = $2, reason = $3,"
		" reason_text = $4, token = CASE WHEN claim_name IS NULL THEN NULL ELSE token END, step = NULL,"
		" dest_temp = NULL, waiting_since = coalesce(waiting_since, now()), updated_at = now()"
		" WHERE id = $1::bigint AND state NOT IN ('done', 'dismissed', 'gone', 'held') AND book_id IS NULL" :
		"UPDATE book_import_item SET state = $2, reason = $3, reason_text = $4,"
		" token = CASE WHEN claim_name IS NULL THEN NULL ELSE token END, step = NULL, dest_temp = NULL,"
		" waiting_since = coalesce(waiting_since, now()), updated_at = now() WHERE id = $1::bigint"
		" AND state NOT IN ('done', 'dismissed', 'gone', 'held')", 4, params, NULL, error);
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
 * nothing of a read is kept. */
static gboolean
item_resettle(
	Run                         *run,
	const Item                  *item,
	const AxisImportWatchValues *values,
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
	const gchar *params[7];

	params[0] = id;
	params[1] = dev;
	params[2] = ino;
	params[3] = size;
	params[4] = mtime;
	params[5] = ctime;
	params[6] = now;
	/* (A claim is never cleared here: a row that still names a claimed file
	 * is refused by the table, so its file is never forgotten.) */
	return axis_db_conn_exec(run->conn, "UPDATE book_import_item SET state = 'settling', dev = $2::bigint,"
		" inode = $3::bigint, size_bytes = $4::bigint, mtime_ns = $5::bigint, ctime_ns = $6::bigint,"
		" still_since = to_timestamp($7::double precision), looks_still = 1, sha256 = NULL, cut_at = NULL,"
		" said_title = NULL, said_authors = NULL, said_language = NULL, said_isbn = NULL, reason = NULL,"
		" reason_text = NULL, candidates = NULL, book_id = NULL, token = NULL, dest_dir = NULL,"
		" dest_name = NULL, dest_temp = NULL, step = NULL, tries = 0, next_try_at = NULL, waiting_since = NULL,"
		" updated_at = now() WHERE id = $1::bigint AND state NOT IN ('done', 'dismissed', 'gone', 'held')", 7, params,
		NULL, error);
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
		return axis_book_file_format_of_name(entry->name, strlen(entry->name)) != AXIS_BOOK_FORMAT_NONE ? "book" :
			"archive";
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
	AxisBookFormat format = axis_book_file_format_of_name(entry->name, strlen(entry->name));
	gboolean book = strcmp(kind, "book") == 0;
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
		if (strcmp(latest->state, "placing") == 0 || (strcmp(latest->kind, kind) == 0 &&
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
			" said_authors = NULL, said_language = NULL, said_isbn = NULL, candidates = NULL, book_id = NULL,"
			" token = NULL, dest_dir = NULL, dest_name = NULL, dest_temp = NULL, step = NULL, tries = 0,"
			" next_try_at = NULL, waiting_since = NULL, updated_at = now() WHERE id = $1::bigint"
			" AND state NOT IN ('done', 'dismissed', 'gone', 'held', 'placing') AND claim_name IS NULL", 13, params,
			NULL, error);
	}
	/* Dismissed, and as it was: not looked at again. */
	if (latest != NULL && strcmp(latest->state, "dismissed") == 0 && strcmp(latest->kind, kind) == 0 &&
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

/* One look at the folder, from where the last one stopped. */
static gboolean
look(
	Run     *run,
	Folder  *folder,
	gint     top,
	GError **error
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
	 * is the move's. */
	if (result.reached_end && clean &&
	    !axis_db_conn_exec(run->conn, "UPDATE book_import_item SET state = 'gone', finished_at = now(),"
	        " updated_at = now() WHERE root_id = $1::bigint AND state NOT IN ('done', 'dismissed', 'gone', 'placing')"
	        " AND claim_name IS NULL AND NOT (state = 'held' AND dest_temp IS NOT NULL) AND seen_pass < $2::bigint", 2, (const gchar *[]){ root, pass_text }, NULL,
	        error)) {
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
	axis_import_watch_result_clear(&result);
	return TRUE;
}

/* ── The checks ─────────────────────────────────────────────────── */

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
	g_autoptr(AxisDbResult) marked = NULL;
	AxisImportWatchValues values;
	AxisImportWatchValues after;
	AxisBookFileStored said;
	AxisBookFormat format;
	struct stat st;
	gint dir = -1;
	gint fd;
	const gchar *params[7];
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
	format = axis_book_file_format_of_name(name, strlen(name));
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
		g_autofree gchar *text = g_strdup_printf("The file is not what its name says (%s): %s. Axis does not file "
			"it.", axis_book_format_label(format), book->problem);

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
		text = g_strdup_printf("Axis cannot read the file within its bounds (%s), and it stayed as it is for %s "
			"after that: it is broken, or was cut short. Axis does not file it.", book->problem, span);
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
	/* (Not a row a person settled meanwhile.) */
	ok = axis_db_conn_exec(run->conn, "UPDATE book_import_item SET state = 'identifying', sha256 = $2,"
		" said_title = $3, said_authors = $4, said_language = $5, said_isbn = $6, format = $7, cut_at = NULL,"
		" reason = NULL, reason_text = NULL, tries = 0, next_try_at = NULL, updated_at = now() WHERE id = $1::bigint"
		" AND state IN ('settling', 'checking') RETURNING id", 7, params, &marked, error);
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

typedef enum
{
	FOUND_NONE,
	FOUND_ONE,
	FOUND_SEVERAL,
	FOUND_NO_ANSWER,
	FOUND_ISBN_DIFFERS,
	FOUND_FOLDER_DIFFERS
} Found;

/* The family names of the authors of the work @title_id that the store
 * keeps, and those of @extra's credits (nullable: an answer's work). */
static gboolean
work_families(
	Run                  *run,
	gint64                title_id,
	const AxisMetaTitle  *extra,
	GPtrArray            *families,
	GError              **error
){
	g_autoptr(AxisDbResult) credits = NULL;
	g_autofree gchar *title_text = int_text(title_id);
	const gchar *params[1];
	guint k;

	params[0] = title_text;
	if (!axis_db_conn_exec(run->conn, "SELECT a.name FROM meta_book_credit c JOIN meta_book_author a"
	        " ON a.id = c.author_id WHERE c.title_id = $1::bigint AND c.role = 'author' ORDER BY c.position"
	        " LIMIT 20", 1, params, &credits, error))
		return FALSE;
	for (k = 0; k < axis_db_result_get_n_rows(credits); k++)
		axis_books_add_family(families, axis_db_result_get_text(credits, k, 0));
	if (extra != NULL && extra->book != NULL && extra->book->credits != NULL) {
		for (k = 0; k < extra->book->credits->len; k++)
			axis_books_add_family(families, ((const AxisMetaBookCredit *)g_ptr_array_index(extra->book->credits,
				k))->name);
	}
	return TRUE;
}

/* Whether a title key of @other is one of @title's. */
static gboolean
title_fits(
	const gchar *title,
	const gchar *other
){
	g_autoptr(GPtrArray) keys = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GPtrArray) others = g_ptr_array_new_with_free_func(g_free);
	guint k;

	axis_books_add_title_keys(keys, title);
	axis_books_add_title_keys(others, other);
	for (k = 0; k < others->len; k++) {
		if (axis_books_has_key(keys, g_ptr_array_index(others, k)))
			return TRUE;
	}
	return FALSE;
}

/* Whether the family name of @author is a word of @authors. */
static gboolean
author_fits(
	const gchar *authors,
	const gchar *author
){
	g_autoptr(GPtrArray) families = g_ptr_array_new_with_free_func(g_free);

	axis_books_add_family(families, author);
	return families->len > 0 && axis_books_names_family(families, authors);
}

/* The works the answer holds that fit @title and @author: a title key of
 * the work is one of @title's, and a family name of its authors is a word
 * of @author ("Hold and ask": a clean candidate only, never a guess). */
static gboolean
fitting(
	Run                        *run,
	const AxisMetaSearchAnswer *answer,
	const gchar                *title,
	const gchar                *author,
	GArray                     *fit,
	GError                    **error
){
	guint i;

	for (i = 0; answer->titles != NULL && i < answer->titles->len; i++) {
		const AxisMetaTitle *t = g_ptr_array_index(answer->titles, i);
		g_autoptr(GPtrArray) families = g_ptr_array_new_with_free_func(g_free);
		guint k;

		if (t->kind != AXIS_META_KIND_BOOK || t->title == NULL || !title_fits(title, t->title))
			continue;
		if (!work_families(run, t->id, t, families, error))
			return FALSE;
		if (families->len == 0 || !axis_books_names_family(families, author))
			continue;
		for (k = 0; k < fit->len; k++) {
			if (g_array_index(fit, gint64, k) == t->id)
				break;
		}
		if (k == fit->len)
			g_array_append_val(fit, t->id);
	}
	return TRUE;
}

/* A search of @title and @author at @provider: the works that fit. */
static gboolean
search(
	Run                        *run,
	const AxisMetaProviderInfo *provider,
	const gchar                *title,
	const gchar                *author,
	GArray                     *fit,
	gboolean                   *answered,
	GError                    **error
){
	g_autofree gchar *text = g_strdup_printf("%s %s", title, author);
	g_autoptr(GError) local = NULL;
	AxisMetaSearchAnswer answer;
	gboolean ok;

	memset(&answer, 0, sizeof(answer));
	if (!axis_meta_search(run->self->meta, provider->name, AXIS_META_KIND_BOOK, text, 0, AXIS_BOOKS_META_WAIT_MS,
	        &answer, &local)) {
		/* Nothing to look for (a title of punctuation): no work. */
		if (g_error_matches(local, AXIS_META_ERROR, AXIS_META_ERROR_INVALID)) {
			*answered = TRUE;
			return TRUE;
		}
		g_propagate_error(error, g_steal_pointer(&local));
		return FALSE;
	}
	*answered = !(answer.saved && answer.fetched_us == 0);
	ok = !*answered || fitting(run, &answer, title, author, fit, error);
	axis_meta_search_answer_clear(&answer);
	return ok;
}

/* Whether the work @title_id (with @extra, nullable: the answer's work) is
 * the one the file says it is: its title fits the file's own title, and,
 * when both name authors, a family name of the work's is a word of the
 * file's.  A file that gives no title of its own has nothing to say
 * against it. */
static gboolean
work_fits_file(
	Run                  *run,
	gint64                title_id,
	const AxisMetaTitle  *extra,
	const Item           *item,
	gboolean             *fits,
	GError              **error
){
	g_autoptr(GPtrArray) families = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(AxisDbResult) stored = NULL;
	g_autofree gchar *title_text = int_text(title_id);
	const gchar *title = extra != NULL ? extra->title : NULL;
	const gchar *params[1];

	*fits = TRUE;
	if (item->said_title == NULL)
		return TRUE;
	if (title == NULL) {
		params[0] = title_text;
		if (!axis_db_conn_exec(run->conn, "SELECT title FROM meta_title WHERE id = $1::bigint", 1, params, &stored,
		        error))
			return FALSE;
		title = axis_db_result_get_n_rows(stored) == 1 ? axis_db_result_get_text(stored, 0, 0) : NULL;
	}
	if (title == NULL || !title_fits(item->said_title, title)) {
		*fits = FALSE;
		return TRUE;
	}
	if (item->said_authors == NULL)
		return TRUE;
	if (!work_families(run, title_id, extra, families, error))
		return FALSE;
	*fits = families->len == 0 || axis_books_names_family(families, item->said_authors);
	return TRUE;
}

/* The work of the file's ISBN: the store's, else the provider's, and
 * whether it is the one the file says it is (work_fits_file()). */
static gboolean
by_isbn(
	Run                        *run,
	const AxisMetaProviderInfo *provider,
	const Item                 *item,
	gint64                     *title_id,
	gboolean                   *fits,
	gboolean                   *answered,
	GError                    **error
){
	g_autoptr(GError) local = NULL;
	const AxisMetaTitle *found = NULL;
	AxisMetaSearchAnswer answer;
	gboolean ok;
	guint i;
	guint n = 0;

	*title_id = 0;
	*fits = FALSE;
	*answered = TRUE;
	if (!axis_meta_find_book_by_isbn(run->self->meta, item->said_isbn, title_id, error))
		return FALSE;
	if (*title_id > 0)
		return work_fits_file(run, *title_id, NULL, item, fits, error);
	memset(&answer, 0, sizeof(answer));
	if (!axis_meta_find(run->self->meta, provider->name, AXIS_META_KIND_BOOK, AXIS_META_ISBN_SCHEME, item->said_isbn,
	        AXIS_BOOKS_META_WAIT_MS, &answer, &local)) {
		if (g_error_matches(local, AXIS_META_ERROR, AXIS_META_ERROR_INVALID))
			return TRUE;
		g_propagate_error(error, g_steal_pointer(&local));
		return FALSE;
	}
	*answered = !(answer.saved && answer.fetched_us == 0);
	for (i = 0; answer.titles != NULL && i < answer.titles->len; i++) {
		const AxisMetaTitle *t = g_ptr_array_index(answer.titles, i);

		if (t->kind == AXIS_META_KIND_BOOK) {
			found = t;
			n++;
		}
	}
	/* An edition of one work settles it, when it is the file's. */
	ok = TRUE;
	if (n == 1) {
		*title_id = found->id;
		ok = work_fits_file(run, *title_id, found, item, fits, error);
	}
	axis_meta_search_answer_clear(&answer);
	return ok;
}

/* The names of the folders a file is in: "Author/Title/file" or
 * "Author - Title/file". */
static void
folder_names(
	const gchar  *path,
	gchar       **author,
	gchar       **title
){
	g_auto(GStrv) parts = g_strsplit(path, "/", -1);
	guint n = g_strv_length(parts);

	*author = NULL;
	*title = NULL;
	if (n >= 2) {
		g_autofree gchar *parent = axis_library_name_display(parts[n - 2]);
		const gchar *dash = strstr(parent, " - ");

		if (dash != NULL && dash != parent && dash[3] != '\0') {
			*author = g_strstrip(g_strndup(parent, (gsize)(dash - parent)));
			*title = g_strstrip(g_strdup(dash + 3));
		} else if (n >= 3) {
			*author = axis_library_name_display(parts[n - 3]);
			*title = g_strdup(parent);
		}
	}
	if (*author != NULL && (*author)[0] == '\0')
		g_clear_pointer(author, g_free);
	if (*title != NULL && (*title)[0] == '\0')
		g_clear_pointer(title, g_free);
}

/* The first author of "Ann Example, Bo Sample". */
static gchar *
first_of(const gchar *authors)
{
	const gchar *comma;

	if (authors == NULL)
		return NULL;
	comma = strchr(authors, ',');
	return comma != NULL ? g_strstrip(g_strndup(authors, (gsize)(comma - authors))) : g_strdup(authors);
}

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
	if (item->said_title != NULL && item->said_authors != NULL)
		return g_strdup_printf("\"%s\" by %s", item->said_title, item->said_authors);
	if (item->said_title != NULL)
		return g_strdup_printf("\"%s\"", item->said_title);
	return g_strdup("a book it does not name");
}

/* Whether the folders' names are the file's: it gives no title of its own,
 * or they fit its title and, when it names authors, its authors.  A
 * folder's names never override what a file says of itself. */
static gboolean
folders_fit(
	const Item  *item,
	const gchar *dir_author,
	const gchar *dir_title
){
	if (dir_author == NULL || dir_title == NULL)
		return FALSE;
	if (item->said_title == NULL)
		return TRUE;
	return title_fits(item->said_title, dir_title) &&
		(item->said_authors == NULL || author_fits(item->said_authors, dir_author));
}

/* Finds the work of the file.  FOUND_ISBN_DIFFERS: the work of its ISBN
 * is not the one it says it is (the ISBN's work first in @fit, then those
 * its title fits); FOUND_FOLDER_DIFFERS: nothing fits what it says, and its
 * folders name another book (in @fit, when the provider knows it). */
static gboolean
identify_work(
	Run                        *run,
	const AxisMetaProviderInfo *provider,
	const Item                 *item,
	gint64                     *title_id,
	GArray                     *fit,
	Found                      *found,
	GError                    **error
){
	g_autofree gchar *author = first_of(item->said_authors);
	g_autofree gchar *dir_author = NULL;
	g_autofree gchar *dir_title = NULL;
	gboolean answered = TRUE;
	gboolean by_folders;
	gboolean fits = FALSE;
	gint64 isbn_work = 0;
	guint k;

	*title_id = 0;
	*found = FOUND_NONE;
	folder_names(item->path, &dir_author, &dir_title);
	by_folders = folders_fit(item, dir_author, dir_title);
	/* 1. An ISBN the file gives, when its work is the one the file says. */
	if (item->said_isbn != NULL) {
		if (!by_isbn(run, provider, item, &isbn_work, &fits, &answered, error))
			return FALSE;
		if (isbn_work > 0 && fits) {
			*title_id = isbn_work;
			*found = FOUND_ONE;
			return TRUE;
		}
		if (isbn_work <= 0 && !answered) {
			*found = FOUND_NO_ANSWER;
			return TRUE;
		}
	}
	/* 2. Its title and authors (the folder's author when it names none: the
	 * title that has to fit is still the file's own). */
	if (item->said_title != NULL && (author != NULL || dir_author != NULL)) {
		if (!search(run, provider, item->said_title, author != NULL ? author : dir_author, fit, &answered, error))
			return FALSE;
		if (!answered) {
			*found = FOUND_NO_ANSWER;
			return TRUE;
		}
	}
	/* 3. The folder's names, after the file's own words, when they are its. */
	if (fit->len == 0 && by_folders) {
		if (!search(run, provider, dir_title, dir_author, fit, &answered, error))
			return FALSE;
		if (!answered) {
			*found = FOUND_NO_ANSWER;
			return TRUE;
		}
	}
	/* An ISBN of another book than the file says: a person chooses, the
	 * ISBN's work first among what fits. */
	if (isbn_work > 0) {
		for (k = 0; k < fit->len && g_array_index(fit, gint64, k) != isbn_work; k++)
			;
		if (k < fit->len)
			g_array_remove_index(fit, k);
		g_array_prepend_val(fit, isbn_work);
		*found = FOUND_ISBN_DIFFERS;
		return TRUE;
	}
	if (fit->len == 1) {
		*title_id = g_array_index(fit, gint64, 0);
		*found = FOUND_ONE;
	} else if (fit->len > 1) {
		*found = FOUND_SEVERAL;
	} else if (dir_author != NULL && dir_title != NULL && !by_folders) {
		/* Its folders name another book than it says it is: offered, never
		 * taken (a provider that does not answer now only offers nothing). */
		if (!search(run, provider, dir_title, dir_author, fit, &answered, error))
			return FALSE;
		if (!answered)
			g_array_set_size(fit, 0);
		*found = FOUND_FOLDER_DIFFERS;
	}
	return TRUE;
}

/* The provider did not answer: tried again on a back-off (5 minutes, 15,
 * an hour, then every 6 hours), never matched by a guess. */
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
	gint64 title_id = 0;
	gboolean not_added = FALSE;
	Found found;

	if (item->said_isbn == NULL && item->said_title == NULL) {
		g_autofree gchar *dir_author = NULL;
		g_autofree gchar *dir_title = NULL;

		folder_names(item->path, &dir_author, &dir_title);
		if (dir_author == NULL || dir_title == NULL)
			return item_stop_unchosen(run, item, "waiting", "no_book", "The file gives no ISBN and no title, and its folders "
				"do not name one: choose its book.", error);
	}
	if (!hook("identify", item->id))
		return TRUE;
	if (provider == NULL)
		return back_off(run, item, "No books provider can be asked now; Axis tries again later.", error);
	if (!identify_work(run, provider, item, &title_id, fit, &found, error))
		return FALSE;
	switch (found) {
	case FOUND_NO_ANSWER: {
		g_autofree gchar *why = g_strdup_printf("%s did not answer; Axis tries again later.", provider->label);

		return back_off(run, item, why, error);
	}
	case FOUND_NONE:
		return item_stop_unchosen(run, item, "waiting", "no_book", "Axis found no book that this file's ISBN, title and "
			"authors fit, or its folders' names: choose its book.", error);
	case FOUND_SEVERAL:
		return set_candidates(run, item, fit, error) &&
			item_stop_unchosen(run, item, "waiting", "several", "More than one book fits this file: choose the one it is.",
				error);
	case FOUND_ISBN_DIFFERS: {
		g_autofree gchar *isbn_label = label_of(run, g_array_index(fit, gint64, 0));
		g_autofree gchar *says = said_label(item);
		g_autofree gchar *text = g_strdup_printf("The file's ISBN %s is that of %s, but the file says it is %s: "
			"Axis does not trust the ISBN. Choose the book it is.", item->said_isbn, isbn_label, says);

		return set_candidates(run, item, fit, error) && item_stop_unchosen(run, item, "waiting", "isbn_differs", text,
			error);
	}
	case FOUND_FOLDER_DIFFERS: {
		g_autofree gchar *dir_author = NULL;
		g_autofree gchar *dir_title = NULL;
		g_autofree gchar *says = said_label(item);
		g_autofree gchar *text = NULL;

		folder_names(item->path, &dir_author, &dir_title);
		text = g_strdup_printf("The file says it is %s, which Axis did not find, and its folders name \"%s\" by "
			"%s: Axis does not file it by its folders' names. Choose its book.", says, dir_title, dir_author);
		return set_candidates(run, item, fit, error) && item_stop_unchosen(run, item, "waiting", "folder_differs", text,
			error);
	}
	case FOUND_ONE:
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

/* ── The move ───────────────────────────────────────────────────── */

/* Why the book cannot take a file now: a file of its own, or a file handed
 * over that waits; %NULL when it can.  Inside a transaction, the book is
 * held until it ends. */
static gboolean
book_refusal(
	Run          *run,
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
	if (!axis_db_conn_exec(run->conn, "SELECT r.name, lf.rel_path FROM book_file f JOIN library_file lf"
	        " ON lf.id = f.file_id JOIN library_root r ON r.id = lf.root_id WHERE f.book_id = $1::bigint"
	        " AND lf.state = 'present' ORDER BY lf.id LIMIT 1", 1, params, &other, error))
		return FALSE;
	if (axis_db_result_get_n_rows(other) > 0) {
		g_autofree gchar *shown = axis_library_name_display(axis_db_result_get_text(other, 0, 1));

		*reason = g_strdup("has_file");
		*text = g_strdup_printf("This book already has a file (%s: %s), and Axis gives a book one file and never "
			"replaces it. The file stays here: remove it yourself, or dismiss it.", axis_db_result_get_text(other, 0,
			0), shown);
		return TRUE;
	}
	if (!axis_db_conn_exec(run->conn, "SELECT folder_name FROM book_handover WHERE book_id = $1::bigint"
	        " AND state IN ('handed', 'not_taken') LIMIT 1", 1, params, &handed, error))
		return FALSE;
	if (axis_db_result_get_n_rows(handed) > 0) {
		*reason = g_strdup("has_file");
		*text = g_strdup_printf("This book's file was handed to the ingest folder %s and waits to be taken, and "
			"Axis gives a book one file. The file stays here: dismiss it, or try again once that is settled.",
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

/* The record of a file filed, in the open transaction: the library's
 * index, the import's record, the book's file, its EPUB copy for the MOBI
 * family, the history, and the item done. */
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
	        " import_id = EXCLUDED.import_id, release_name = NULL, linked_at = now() RETURNING id", 10, params, &linked,
	        error) ||
	    !axis_library_hand_unlink_clear(run->conn, file_id, error))
		return FALSE;
	book_file_id = row_int(linked, 0, 0);
	/* Its EPUB copy, for a file of the MOBI family (stage 2c), which never
	 * holds the record up. */
	if (axis_books_convert_format(axis_book_format_name(item->format)) && book_file_id > 0)
		axis_books_convert_queue_in(run->self, run->conn, book_file_id, FALSE);
	dest_shown = shown_path(rel->str);
	text = g_strdup_printf("Filed from the import folder %s (%s) into %s as %s.", folder->name, shown,
		folder->dest_name != NULL ? folder->dest_name : "its library folder", dest_shown);
	if (!axis_books_store_event(run->conn, item->book_id, title_id, label, "imported", text, NULL, 0, 0, error))
		return FALSE;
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
		if (!axis_db_conn_exec(run->conn, "UPDATE book_import_item SET state = 'done', finished_at = now(),"
		        " step = 'published', book_file_id = nullif($2::bigint, 0), import_id = $3::bigint,"
		        " reason = CASE WHEN $5::text IS NOT NULL THEN 'claim_kept' END, reason_text = $5::text,"
		        " waiting_since = CASE WHEN $5::text IS NOT NULL THEN coalesce(waiting_since, now()) ELSE waiting_since"
		        " END, claim_name = CASE WHEN $4::boolean THEN claim_name END, dest_temp = NULL,"
		        " updated_at = now() WHERE id = $1::bigint", 5, params, NULL, error))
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
	if (g_strcmp0(reason, "has_file") == 0)
		return "its book has a file already";
	return "its book cannot take it now";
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
		return claim_clear(run, item, error) && item_stop(run, item, state, reason, text, error);
	present = claim_present(work, item->claim_name);
	if (present == 0) {
		/* Named back after all (the disk refused only what came after). */
		g_debug("books: the claimed file %s is no longer in the work area", item->claim_name);
		return claim_clear(run, item, error) && item_stop(run, item, state, reason, text, error);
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
 * disk keeps its claimed file when not. */
static gint
dest_folder(
	Run              *run,
	const Folder     *folder,
	AxisVolumeGuard  *guard,
	const gchar      *author,
	const gchar      *title,
	gboolean         *flushed,
	GError          **error
){
	gint top = open_root(guard, folder->dest_rel_path, error);
	gboolean synced = TRUE;
	gint a;
	gint t;

	*flushed = FALSE;
	if (top < 0)
		return -1;
	a = axis_volume_write_mkdir_synced(guard, top, author, run->dir_mode, NULL, NULL, &synced, error);
	*flushed = synced && axis_volume_write_flush_dir(guard, top);
	close(top);
	if (a < 0)
		return -1;
	t = axis_volume_write_mkdir_synced(guard, a, title, run->dir_mode, NULL, NULL, &synced, error);
	*flushed = *flushed && synced && axis_volume_write_flush_dir(guard, a);
	close(a);
	return t;
}

/* The destination's title folder of an item being moved, open, or -1 when
 * it is not there. */
static gint
dest_folder_open(
	const Folder     *folder,
	AxisVolumeGuard  *guard,
	const Item       *item
){
	gint fd = -1;
	gint saved = 0;

	if (axis_storage_open_dir_beneath(axis_volume_guard_get_fd(guard), folder->dest_rel_path, item->dest_dir, &fd,
	        &saved) != AXIS_STORAGE_OPEN_OK)
		return -1;
	return fd;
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
	if (!whole && !axis_volume_write_unlink_temp(use, tdir, item->dest_temp, (guint64)st.st_ino, TRUE, NULL, &local))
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

/* Why Axis cannot move files out of the folder, for a claim that failed
 * while the file stayed as it was. */
static gchar *
cannot_move_text(const GError *local)
{
	if (local == NULL)
		return g_strdup("Axis cannot move files out of this folder: the folder is on another mount than the rest "
			"of its disk (a bind mount of its own), and Axis moves a file into the work area at the top of the disk "
			"first. Mount the disk's top instead, or the folder as a disk of its own, then try again.");
	if (g_error_matches(local, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED))
		return g_strdup_printf("Axis cannot move files out of this folder: permission denied (%s). Let the user "
			"Axis runs as write to the folder that holds the file, then try again.", local->message);
	if (g_error_matches(local, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_READ_ONLY))
		return g_strdup_printf("Axis cannot move files out of this folder: the disk is read-only (%s). Mount it "
			"writable, then try again.", local->message);
	if (g_error_matches(local, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED))
		return g_strdup_printf("Axis cannot move files out of this folder: the folder is on another mount than "
			"the rest of its disk (%s). Mount the disk's top instead, or the folder as a disk of its own, then try "
			"again.", local->message);
	return g_strdup_printf("Axis cannot move files out of this folder: %s. Try again once that is mended.",
		local->message);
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
		g_autofree gchar *text = cannot_move_text(local);

		return item_stop(run, item, "waiting", "cannot_move", text, error);
	}
	return item_resettle(run, item, NULL, error);
}

#define CLAIM_NOT_FLUSHED "The book's file is filed, but a folder that holds the verified copy in the Books folder " \
	"could not be flushed to the disk, so the copy is not known to be on the disk, and the file it was copied from " \
	"may be the one copy that is. Axis kept that file at %s: remove it yourself once you are sure of the filed copy."

/* Moves a checked, identified file into its book's place: the claim, the
 * check of the same file, the place (a rename, or a verified copy to
 * another disk), and the record.  @claimed: taken up after a stop, its
 * claimed file the same. */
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

	if (folder->dest_root_id <= 0 && !claimed)
		return item_stop(run, item, "waiting", "no_destination", "This import folder has no folder to file books into: "
			"choose one above, and Axis files this one.", error);
	guard = axis_volume_guard_acquire(run->self->storage, folder->volume_id, AXIS_VOLUME_INTENT_WRITE, &local);
	if (guard == NULL)
		return TRUE;	/* read-only or away: it waits as it is */
	if (!same_disk) {
		dguard = axis_volume_guard_acquire(run->self->storage, folder->dest_volume_id, AXIS_VOLUME_INTENT_WRITE,
			&local);
		if (dguard == NULL)
			return TRUE;
	}
	top = open_root(guard, folder->rel_path, &local);
	work = top >= 0 ? work_area(guard, TRUE, &local) : -1;
	if (work < 0) {
		close_fd(&top);
		g_debug("books: the import folder %s cannot be written to now: %s", folder->name, local->message);
		return TRUE;
	}

	if (!claimed) {
		/* Its names, and a book that can take it, before anything moves. */
		if (!book_refusal(run, item, FALSE, &reason, &text, error))
			goto fail;
		if (reason != NULL) {
			ok = item_stop(run, item, strcmp(reason, "has_file") == 0 ? "duplicate" : "waiting", reason, text, error);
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
			text = cannot_move_text(NULL);
			ok = item_stop(run, item, "waiting", "cannot_move", text, error);
			goto out;
		}
		if (!hook("identified", item->id))
			goto out;
		/* 1. Record the move, then claim it: only while the item is as this
		 * run read it (a person's Dismiss or choice meanwhile stops it here),
		 * and while its folder is an import folder (a change of the folder's
		 * kind, or its removal, waits for this and then refuses). */
		{
			g_autoptr(AxisDbResult) locked = NULL;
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
			if (axis_db_result_get_n_rows(locked) != 1) {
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
		ok = give_back(run, folder, item, guard, work, dir, name, ino, "waiting", "changed", "The file changed while "
			"Axis moved it, so Axis did not file it. Try again once it has stopped changing.", error);
		goto out;
	}
	if (!hook("place", item->id))
		goto out;

	/* 3. Its place. */
	if (author == NULL) {
		g_auto(GStrv) parts = g_strsplit(item->dest_dir, "/", 2);

		if (g_strv_length(parts) == 2) {
			author = decoded(parts[0]);
			title = decoded(parts[1]);
		}
		if (author == NULL || title == NULL || folder->dest_root_id <= 0) {
			ok = give_back(run, folder, item, guard, work, dir, name, ino, "waiting", "lost", "Axis was moving this "
				"file when it stopped, and its record no longer says where to: try again.", error);
			goto out;
		}
	}
	tdir = dest_folder(run, folder, same_disk ? guard : dguard, author, title, &flushed, &local);
	if (tdir < 0) {
		g_warning("books: no folder for %s: %s", item->dest_name, local->message);
		ok = give_back(run, folder, item, guard, work, dir, name, ino, "waiting", "dest_unwritable", "Axis could not "
			"make the book's folder in the destination, so the file stays here.", error);
		goto out;
	}
	{
		struct stat taken;

		if (fstatat(tdir, item->dest_name, &taken, AT_SYMLINK_NOFOLLOW) == 0) {
			g_autofree gchar *shown = g_strdup_printf("A file named %s is in the folder %s/%s of %s already, and Axis "
				"never replaces a file. Move or rename that file, then try again.", item->dest_name, author, title,
				folder->dest_name);

			ok = give_back(run, folder, item, guard, work, dir, name, ino, "waiting", "name_taken", shown, error);
			goto out;
		}
	}
	if (same_disk) {
		if (!axis_db_conn_begin(run->conn, error))
			goto fail;
		if (!book_refusal(run, item, TRUE, &reason, &text, error)) {
			axis_db_conn_rollback(run->conn, NULL);
			goto fail;
		}
		if (reason != NULL) {
			axis_db_conn_rollback(run->conn, NULL);
			ok = give_back(run, folder, item, guard, work, dir, name, ino, strcmp(reason, "has_file") == 0 ?
				"duplicate" : "waiting", reason, text, error);
			goto out;
		}
		if (!axis_volume_write_import_place(guard, work, item->claim_name, ino, tdir, item->dest_name, &local)) {
			axis_db_conn_rollback(run->conn, NULL);
			g_warning("books: %s was not placed: %s", item->dest_name, local->message);
			ok = give_back(run, folder, item, guard, work, dir, name, ino, "waiting", "name_taken", "Axis could not "
				"give the file its name in the destination (a file has it, or the disk refused), so the file stays "
				"here. Try again.", error);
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
		goto out;
	} else {
		/* Another disk: a copy, verified, published and flushed, recorded;
		 * then the claimed name removed after a last comparison, or kept
		 * when the copy is not known to be on the disk. */
		g_autofree gchar *temp = g_strdup_printf("%s9%018" G_GINT64_FORMAT, AXIS_VOLUME_TEMP_PREFIX, item->id);
		g_autofree gchar *checksum = NULL;
		g_autofree gchar *kept = NULL;
		gboolean synced = TRUE;
		guint64 tino = 0;

		(void)axis_volume_write_unlink_temp(dguard, tdir, temp, 0, TRUE, NULL, NULL);
		params[0] = id;
		params[1] = temp;
		if (!axis_db_conn_exec(run->conn, "UPDATE book_import_item SET dest_temp = $2 WHERE id = $1::bigint", 2,
		        params, NULL, error))
			goto fail;
		g_free(item->dest_temp);
		item->dest_temp = g_strdup(temp);
		if (!hook("copy", item->id))
			goto out;
		if (!axis_volume_write_copy_temp(dguard, fd, work, item->claim_name, item->values.size, tdir, temp, NULL,
		        NULL, &tino, NULL, &checksum, &local)) {
			g_warning("books: %s was not copied: %s", item->dest_name, local->message);
			(void)axis_volume_write_unlink_temp(dguard, tdir, temp, 0, TRUE, NULL, NULL);
			ok = give_back(run, folder, item, guard, work, dir, name, ino, "waiting", "copy_failed", "Axis could not "
				"copy the file to the destination's disk, so the file stays here. Try again.", error);
			goto out;
		}
		if (checksum == NULL || strcmp(checksum, item->sha256) != 0) {
			(void)axis_volume_write_unlink_temp(dguard, tdir, temp, tino, TRUE, NULL, NULL);
			ok = give_back(run, folder, item, guard, work, dir, name, ino, "waiting", "copy_differs", "The copy Axis "
				"made on the destination's disk was not the same as the file, so Axis removed the copy and did not "
				"file it. Try again once it has stopped changing.", error);
			goto out;
		}
		params[0] = id;
		if (!axis_db_conn_exec(run->conn, "UPDATE book_import_item SET step = 'copied' WHERE id = $1::bigint", 1,
		        params, NULL, error))
			goto fail;
		if (!axis_db_conn_begin(run->conn, error))
			goto fail;
		if (!book_refusal(run, item, TRUE, &reason, &text, error)) {
			axis_db_conn_rollback(run->conn, NULL);
			goto fail;
		}
		if (reason != NULL) {
			axis_db_conn_rollback(run->conn, NULL);
			(void)axis_volume_write_unlink_temp(dguard, tdir, temp, tino, TRUE, NULL, NULL);
			ok = give_back(run, folder, item, guard, work, dir, name, ino, strcmp(reason, "has_file") == 0 ?
				"duplicate" : "waiting", reason, text, error);
			goto out;
		}
		if (!axis_volume_write_publish_synced(dguard, tdir, temp, tino, item->dest_name, &synced, &local)) {
			axis_db_conn_rollback(run->conn, NULL);
			(void)axis_volume_write_unlink_temp(dguard, tdir, temp, tino, TRUE, NULL, NULL);
			g_warning("books: %s was not published: %s", item->dest_name, local->message);
			ok = give_back(run, folder, item, guard, work, dir, name, ino, "waiting", "name_taken", "Axis could not "
				"give the copy its name in the destination (a file has it, or the disk refused), so the file stays "
				"here. Try again.", error);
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
		if (kept != NULL)
			goto out;
		ok = drop_claim(run, folder, item, guard, work, error);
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
	tdir = dest_folder_open(folder, dguard, item);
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
	if (!axis_db_conn_begin(run->conn, error) || !book_refusal(run, item, TRUE, &reason, &text, error)) {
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

/* A file left in `placing` by a run that ended (a restart), decided by
 * names and the SHA-256: at its destination with no record, recorded; its
 * claimed name the same, the move goes on; its claimed name changed, named
 * back (or held); at its first name, the move starts again; none of these,
 * it waits as lost.  A partial copy of Axis's is never left in the Books
 * folder. */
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
	gboolean same_disk = folder->dest_volume_id == folder->volume_id;
	gboolean known = folder->dest_root_id > 0 && item->book_id > 0 && item->dest_dir != NULL &&
		item->dest_name != NULL;
	struct stat st;
	gint tdir = -1;
	gint work = -1;
	gint top = -1;
	g_autofree gchar *was_claim = NULL;
	gint present;
	gint present_errno;
	gint fd;
	gboolean ok = TRUE;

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
	tdir = known ? dest_folder_open(folder, same_disk ? guard : dguard, item) : -1;
	if (tdir >= 0 && (fd = open_regular(tdir, item->dest_name, &st)) >= 0) {
		g_autofree gchar *sum = axis_import_watch_checksum(fd, (guint64)st.st_size);

		close(fd);
		/* On the same disk it is the moved file only when it is the very file
		 * (its inode and device are the item's): a file of the same bytes
		 * that is another one is another file's, and the claimed file is not
		 * forgotten for it. */
		if ((guint64)st.st_size == item->values.size && sum != NULL && strcmp(sum, item->sha256) == 0 &&
		    (!same_disk || ((guint64)st.st_ino == item->values.ino && (guint64)st.st_dev == item->values.dev))) {
			g_autofree gchar *reason = NULL;
			g_autofree gchar *text = NULL;
			g_autofree gchar *kept = NULL;
			gboolean synced = same_disk || flush_chain(folder, dguard, item);

			if (!synced && item->claim_name != NULL) {
				g_autofree gchar *where = claim_where(folder, item);

				kept = g_strdup_printf(CLAIM_NOT_FLUSHED, where);
			}
			ok = axis_db_conn_begin(run->conn, error) && book_refusal(run, item, TRUE, &reason, &text, error);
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
	close_fd(&tdir);
	/* Its claimed name: the move goes on when it is the same; else it is
	 * named back, or held. */
	present = claim_present(work, item->claim_name);
	present_errno = errno;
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
				same ? "Axis was moving this file when it stopped, and its record no longer says where to: try "
				"again." : "Axis was moving this file when it stopped, and the file it claimed is not the same any "
				"more, so Axis did not file it.", error);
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
				return item_resettle(run, item, NULL, error);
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

		/* Nowhere: a copy that is not known whole is removed; one verified
		 * whole is the file, kept as it is. */
		if (drop_partial(run, folder, guard, dguard, item, FALSE))
			return hold_copy(run, folder, item, error);
		/* Once a look no longer sees it at its path, it is gone. */
		return item_stop(run, item, "waiting", "lost", text, error);
	}
}

/* ── One folder ─────────────────────────────────────────────────── */

/* The handling of one file failed (its record could not be written, or
 * something no file should do): said on its row, and the run goes on with
 * the rest.  The file keeps its state (settling, checked, identified or
 * moved), and is taken up again an hour on. */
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
	const gchar *params[3];

	g_warning("books: a file of an import folder failed: %s", why->message);
	run->report->failed++;
	axis_db_conn_rollback(run->conn, NULL);
	params[0] = id;
	params[1] = cut;
	params[2] = next;
	return axis_db_conn_exec(run->conn, "UPDATE book_import_item SET reason = 'failed', reason_text = $2,"
		" next_try_at = to_timestamp($3::double precision), waiting_since = coalesce(waiting_since, now()),"
		" state = CASE WHEN state IN ('settling', 'checking', 'identifying', 'placing') THEN state ELSE 'waiting' END,"
		" updated_at = now() WHERE id = $1::bigint AND state NOT IN ('done', 'dismissed', 'gone', 'held')"
		" AND (claim_name IS NULL OR state = 'placing')", 3, params, NULL, error);
}

/* One file of the folder taken as far as it goes now.  *@worked: a check,
 * an identification or a move was done (or taken up). */
static gboolean
item_run(
	Run      *run,
	Folder   *folder,
	gint      top,
	Item     *item,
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
	if (fresh->book_id > 0)
		return place(run, folder, fresh, FALSE, error);
	if (fresh->next_try_at > run->now)
		return TRUE;
	if (!identify(run, folder, fresh, error))
		return FALSE;
	if (fresh->book_id <= 0)
		return TRUE;
	if (!item_load(run, item->id, &again, error))
		return FALSE;
	if (again == NULL || strcmp(again->state, "identifying") != 0 || again->book_id <= 0)
		return TRUE;
	return place(run, folder, again, FALSE, error);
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
	g_autofree gchar *root = int_text(folder->root_id);
	g_autofree gchar *now = us_text(run->now);
	const gchar *params[3];
	gint64 waiting = 0;
	gint top;
	guint worked = 0;
	guint i;

	params[0] = root;
	guard = axis_volume_guard_acquire(run->self->storage, folder->volume_id, AXIS_VOLUME_INTENT_READ, &local);
	top = guard != NULL ? open_root(guard, folder->rel_path, &local) : -1;
	if (top < 0) {
		g_autofree gchar *problem = g_strdup_printf("Axis cannot look at the folder now: %s", local->message);

		params[1] = problem;
		return axis_db_conn_exec(run->conn, "UPDATE book_import_folder SET look_problem = left($2, 1000),"
			" looked_at = now(), updated_at = now() WHERE root_id = $1::bigint", 2, params, NULL, error);
	}
	notify_watch(top);
	if (!look(run, folder, top, error)) {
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
	 * run): of two files of one book the first is filed, the second a
	 * duplicate.  A file whose handling fails is said so on its row, and the
	 * others go on. */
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
		if (!item_run(run, folder, top, item, &did, &failed) && !item_failed(run, item->id, failed, error)) {
			close(top);
			return FALSE;
		}
		if (did) {
			worked++;
			run->report->worked++;
		}
	}
	close(top);
	if (!claims_run(run, folder, error) || !copies_run(run, folder, error))
		return FALSE;
	/* What the page says of the folder: the files settling, and whether a
	 * lease could be asked for. */
	params[1] = run->lease_asked ? (run->lease_unknown ? "false" : "true") : NULL;
	return axis_db_conn_exec(run->conn, "UPDATE book_import_folder SET settling = (SELECT count(*)"
		" FROM book_import_item WHERE root_id = $1::bigint AND state IN ('settling', 'checking')),"
		" lease_ok = coalesce($2::boolean, lease_ok), updated_at = now() WHERE root_id = $1::bigint", 2, params, NULL,
		error);
}

gboolean
axis_books_import_folder_run(
	AxisBooks                    *self,
	GCancellable                 *cancellable,
	AxisBooksImportFolderReport  *report,
	GError                      **error
){
	g_autoptr(AxisDbResult) folders = NULL;
	gint64 retention_s = 2 * 86400;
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
		if (axis_settings_lookup(self->settings, AXIS_IMPORT_SETTING_RETENTION, NULL) != NULL)
			retention_s = axis_settings_get_duration(self->settings, AXIS_IMPORT_SETTING_RETENTION);
	}
	memset(&run, 0, sizeof(run));
	run.self = self;
	run.cancellable = cancellable;
	run.report = report;
	run.now = now_us();
	run.settle_us = MAX(settle_s, 1) * G_USEC_PER_SEC;
	run.dir_mode = axis_import_watch_dir_mode(self->settings);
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
			" - make_interval(secs => $1::bigint) AND i.claim_name IS NULL AND NOT (i.state = 'dismissed'"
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
	const gchar *params[4];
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
	ok = ensure_settings(conn, error) && settings_check(conn, root_id, settings, error) &&
		axis_db_conn_exec(conn, "UPDATE book_import_folder SET dest_root_id = nullif($2::bigint, 0),"
			" profile_id = nullif($3::bigint, 0), add_books = $4::boolean, updated_at = now()"
			" WHERE root_id = $1::bigint", 4, params, NULL, error) &&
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
	" OR (i.state = 'identifying' AND i.reason = 'provider'" \
	"  AND i.waiting_since <= to_timestamp(%" G_GINT64_FORMAT ")))"

/* Why one file waits, in a notice. */
static const gchar *
notice_why(
	const gchar *state,
	const gchar *reason
){
	if (strcmp(state, "held") == 0)
		return "Axis could not finish or undo a move that did not end, and keeps the file where the page says: "
			"move it where you want it, or remove it";
	if (strcmp(state, "done") == 0)
		return "it is filed, but Axis kept the file it copied it from in the work area of its disk: remove that file "
			"yourself";
	if (g_strcmp0(reason, "failed") == 0)
		return "Axis could not handle it, and tries again in an hour";
	if (strcmp(state, "duplicate") == 0)
		return "its book already has a file, so it stays there";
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
		" (extract(epoch FROM coalesce(i.waiting_since, i.updated_at)) * 1000000)::bigint"
		" FROM book_import_item i JOIN library_root r ON r.id = i.root_id"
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
			notice_why(axis_db_result_get_text(result, i, 3), axis_db_result_get_text(result, i, 4)));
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
