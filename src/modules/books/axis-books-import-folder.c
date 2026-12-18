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
#include "storage/axis-storage-open.h"
#include "storage/axis-volume-guard.h"
#include "storage/axis-volume-write.h"

/* Files checked, identified and moved in one run of one folder; the rest
 * on the next. */
#define ITEMS_A_RUN 100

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
typedef struct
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
	" p.id, p.name, p.formats::text, p.max_bytes, f.add_books, f.look_cursor, f.look_pass, f.pass_clean, f.others" \
	" FROM library_root r JOIN book_import_folder f ON f.root_id = r.id" \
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
	" coalesce((extract(epoch FROM next_try_at) * 1000000)::bigint, 0) FROM book_import_item"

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
item_stop(
	Run          *run,
	const Item   *item,
	const gchar  *state,
	const gchar  *reason,
	const gchar  *text,
	GError      **error
){
	g_autofree gchar *id = int_text(item->id);
	g_autofree gchar *cut = g_utf8_substring(text, 0, MIN(g_utf8_strlen(text, -1), 2000));
	const gchar *params[4];

	params[0] = id;
	params[1] = state;
	params[2] = reason;
	params[3] = cut;
	return axis_db_conn_exec(run->conn, "UPDATE book_import_item SET state = $2, reason = $3, reason_text = $4,"
		" token = CASE WHEN claim_name IS NULL THEN NULL ELSE token END, step = NULL, dest_temp = NULL,"
		" waiting_since = coalesce(waiting_since, now()), updated_at = now() WHERE id = $1::bigint",
		4, params, NULL, error);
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
	return axis_db_conn_exec(run->conn, "UPDATE book_import_item SET state = 'settling', dev = $2::bigint,"
		" inode = $3::bigint, size_bytes = $4::bigint, mtime_ns = $5::bigint, ctime_ns = $6::bigint,"
		" still_since = to_timestamp($7::double precision), looks_still = 1, sha256 = NULL, cut_at = NULL,"
		" said_title = NULL, said_authors = NULL, said_language = NULL, said_isbn = NULL, reason = NULL,"
		" reason_text = NULL, candidates = NULL, book_id = NULL, token = NULL, claim_name = NULL, dest_dir = NULL,"
		" dest_name = NULL, dest_temp = NULL, step = NULL, tries = 0, next_try_at = NULL, waiting_since = NULL,"
		" updated_at = now() WHERE id = $1::bigint", 7, params, NULL, error);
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

	run->report->seen += entry->kind == AXIS_IMPORT_WATCH_FILE ? 1 : 0;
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
		return axis_db_conn_exec(run->conn, "UPDATE book_import_item SET seen_pass = $2::bigint, kind = $3,"
			" format = $4, dev = $5::bigint, inode = $6::bigint, size_bytes = $7::bigint, mtime_ns = $8::bigint,"
			" ctime_ns = $9::bigint, still_since = to_timestamp($10::double precision), looks_still = 1,"
			" state = $11, reason = $12, reason_text = $13, sha256 = NULL, cut_at = NULL, said_title = NULL,"
			" said_authors = NULL, said_language = NULL, said_isbn = NULL, candidates = NULL, book_id = NULL,"
			" token = CASE WHEN claim_name IS NULL THEN NULL ELSE token END, dest_dir = NULL, dest_name = NULL,"
			" dest_temp = NULL, step = NULL, tries = 0, next_try_at = NULL, waiting_since = NULL, updated_at = now()"
			" WHERE id = $1::bigint", 13, params, NULL, error);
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
	        " ELSE now() END)", 14, params, NULL, error))
		return FALSE;
	if (reason_text == NULL)
		return TRUE;
	params[0] = root;
	params[1] = entry->path;
	params[2] = reason_text;
	return axis_db_conn_exec(run->conn, "UPDATE book_import_item SET reason_text = $3 WHERE root_id = $1::bigint"
		" AND path = $2 AND state NOT IN ('done', 'dismissed', 'gone')", 3, params, NULL, error);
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
	AxisImportWatchResult result;
	AxisImportWatchLook how;
	gboolean starts = folder->cursor[0] == '\0';
	gint64 pass = starts ? folder->pass + 1 : folder->pass;
	gboolean clean;
	gint64 waiting = 0;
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
	for (i = 0; i < result.entries->len; i++) {
		const AxisImportWatchEntry *entry = g_ptr_array_index(result.entries, i);

		if (!note_entry(run, folder, entry, g_hash_table_lookup(latest, entry->path), pass, &waiting, error)) {
			axis_import_watch_result_clear(&result);
			return FALSE;
		}
	}
	pass_text = int_text(pass);
	others = int_text((starts ? 0 : (gint64)folder->others) + result.others);
	params[0] = root;
	params[1] = result.reached_end ? "" : result.cursor;
	params[2] = pass_text;
	params[3] = clean ? "true" : "false";
	params[4] = others;
	params[5] = result.problem;
	/* A pass that read every folder: what it did not see is gone.  (A folder
	 * that cannot be read concludes nothing.)  A file being moved, or whose
	 * claimed name is in the work area, is the move's. */
	if (result.reached_end && clean &&
	    !axis_db_conn_exec(run->conn, "UPDATE book_import_item SET state = 'gone', finished_at = now(),"
	        " updated_at = now() WHERE root_id = $1::bigint AND state NOT IN ('done', 'dismissed', 'gone', 'placing')"
	        " AND claim_name IS NULL AND seen_pass < $2::bigint", 2, (const gchar *[]){ root, pass_text }, NULL,
	        error)) {
		axis_import_watch_result_clear(&result);
		return FALSE;
	}
	if (!axis_db_conn_exec(run->conn, "UPDATE book_import_folder SET look_cursor = $2, look_pass = $3::bigint,"
	        " pass_clean = $4::boolean, others = $5::integer, look_problem = $6, looked_at = now(), updated_at = now()"
	        " WHERE root_id = $1::bigint", 6, params, NULL, error)) {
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
	ok = axis_db_conn_exec(run->conn, "UPDATE book_import_item SET state = 'identifying', sha256 = $2,"
		" said_title = $3, said_authors = $4, said_language = $5, said_isbn = $6, format = $7, cut_at = NULL,"
		" reason = NULL, reason_text = NULL, tries = 0, next_try_at = NULL, updated_at = now() WHERE id = $1::bigint",
		7, params, NULL, error);
	if (ok) {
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
	FOUND_NO_ANSWER
} Found;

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
	g_autoptr(GPtrArray) wanted_keys = g_ptr_array_new_with_free_func(g_free);
	guint i;

	axis_books_add_title_keys(wanted_keys, title);
	for (i = 0; answer->titles != NULL && i < answer->titles->len; i++) {
		const AxisMetaTitle *t = g_ptr_array_index(answer->titles, i);
		g_autoptr(GPtrArray) keys = g_ptr_array_new_with_free_func(g_free);
		g_autoptr(GPtrArray) families = g_ptr_array_new_with_free_func(g_free);
		g_autoptr(AxisDbResult) credits = NULL;
		g_autofree gchar *title_id = int_text(t->id);
		const gchar *params[1];
		gboolean key = FALSE;
		guint k;

		if (t->kind != AXIS_META_KIND_BOOK || t->title == NULL)
			continue;
		axis_books_add_title_keys(keys, t->title);
		for (k = 0; !key && k < wanted_keys->len; k++)
			key = axis_books_has_key(keys, g_ptr_array_index(wanted_keys, k));
		if (!key)
			continue;
		params[0] = title_id;
		if (!axis_db_conn_exec(run->conn, "SELECT a.name FROM meta_book_credit c JOIN meta_book_author a"
		        " ON a.id = c.author_id WHERE c.title_id = $1::bigint AND c.role = 'author' ORDER BY c.position"
		        " LIMIT 20", 1, params, &credits, error))
			return FALSE;
		for (k = 0; k < axis_db_result_get_n_rows(credits); k++)
			axis_books_add_family(families, axis_db_result_get_text(credits, k, 0));
		if (t->book != NULL && t->book->credits != NULL) {
			for (k = 0; k < t->book->credits->len; k++)
				axis_books_add_family(families,
					((const AxisMetaBookCredit *)g_ptr_array_index(t->book->credits, k))->name);
		}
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

/* The work of @isbn: the store's, else the provider's. */
static gboolean
by_isbn(
	Run                        *run,
	const AxisMetaProviderInfo *provider,
	const gchar                *isbn,
	gint64                     *title_id,
	gboolean                   *answered,
	GError                    **error
){
	g_autoptr(GError) local = NULL;
	AxisMetaSearchAnswer answer;
	guint i;
	guint n = 0;

	*title_id = 0;
	*answered = TRUE;
	if (!axis_meta_find_book_by_isbn(run->self->meta, isbn, title_id, error))
		return FALSE;
	if (*title_id > 0)
		return TRUE;
	memset(&answer, 0, sizeof(answer));
	if (!axis_meta_find(run->self->meta, provider->name, AXIS_META_KIND_BOOK, AXIS_META_ISBN_SCHEME, isbn,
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
			*title_id = t->id;
			n++;
		}
	}
	/* An edition of one work settles it. */
	if (n != 1)
		*title_id = 0;
	axis_meta_search_answer_clear(&answer);
	return TRUE;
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

/* Finds the work of the file. */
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

	*title_id = 0;
	*found = FOUND_NONE;
	folder_names(item->path, &dir_author, &dir_title);
	/* 1. An ISBN the file gives. */
	if (item->said_isbn != NULL) {
		if (!by_isbn(run, provider, item->said_isbn, title_id, &answered, error))
			return FALSE;
		if (*title_id > 0) {
			*found = FOUND_ONE;
			return TRUE;
		}
		if (!answered) {
			*found = FOUND_NO_ANSWER;
			return TRUE;
		}
	}
	/* 2. Its title and authors (the folder's author when it names none). */
	if (item->said_title != NULL && (author != NULL || dir_author != NULL)) {
		if (!search(run, provider, item->said_title, author != NULL ? author : dir_author, fit, &answered, error))
			return FALSE;
		if (!answered) {
			*found = FOUND_NO_ANSWER;
			return TRUE;
		}
	}
	/* 3. The folder's names, after the file's own words. */
	if (fit->len == 0 && dir_title != NULL && dir_author != NULL) {
		if (!search(run, provider, dir_title, dir_author, fit, &answered, error))
			return FALSE;
		if (!answered) {
			*found = FOUND_NO_ANSWER;
			return TRUE;
		}
	}
	if (fit->len == 1) {
		*title_id = g_array_index(fit, gint64, 0);
		*found = FOUND_ONE;
	} else if (fit->len > 1) {
		*found = FOUND_SEVERAL;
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
		" WHERE id = $1::bigint", 4, params, NULL, error);
}

/* The book of @title_id: Books' own, or added into the folder's
 * destination with its profile, monitored, in one transaction with the
 * item (a restart never adds it twice). */
static gboolean
book_of_work(
	Run          *run,
	const Folder *folder,
	Item         *item,
	gint64        title_id,
	gboolean      add,
	const gchar  *user,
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
	g_autoptr(AxisDbResult) existing = NULL;
	g_autoptr(AxisDbResult) made = NULL;
	g_autoptr(GError) local = NULL;
	AxisMetaTitleAnswer answer;
	const gchar *params[5];
	gboolean ok;

	*not_added = FALSE;
	params[0] = title;
	if (!axis_db_conn_exec(run->conn, "SELECT id FROM book WHERE title_id = $1::bigint", 1, params, &existing, error))
		return FALSE;
	if (axis_db_result_get_n_rows(existing) > 0) {
		g_autofree gchar *book = NULL;

		item->book_id = row_int(existing, 0, 0);
		book = int_text(item->book_id);
		params[0] = id;
		params[1] = book;
		return axis_db_conn_exec(run->conn, "UPDATE book_import_item SET book_id = $2::bigint, candidates = NULL,"
			" updated_at = now() WHERE id = $1::bigint", 2, params, NULL, error);
	}
	/* Added once for an item: a book it added that a person removed since is
	 * not added again. */
	if (!add || item->added_book || folder->dest_root_id <= 0) {
		*not_added = TRUE;
		return TRUE;
	}
	/* Its whole record (its people and editions), when the provider answers
	 * in time; what is stored is enough when it does not. */
	memset(&answer, 0, sizeof(answer));
	if (axis_meta_get_title(run->self->meta, title_id, AXIS_BOOKS_META_WAIT_MS, &answer, &local))
		axis_meta_title_answer_clear(&answer);
	else if (g_error_matches(local, AXIS_META_ERROR, AXIS_META_ERROR_NOT_FOUND))
		return invalid(error, "there is no such title");
	if (!axis_db_conn_begin(run->conn, error))
		return FALSE;
	params[0] = title;
	params[1] = profile;
	params[2] = dest;
	params[3] = user;
	ok = axis_db_conn_exec(run->conn, "INSERT INTO book (title_id, profile_id, root_id, monitored, added_how, added_by)"
		" VALUES ($1::bigint, $2::bigint, $3::bigint, true, 'import_folder', $4) ON CONFLICT (title_id) DO NOTHING"
		" RETURNING id", 4, params, &made, error);
	if (ok && axis_db_result_get_n_rows(made) == 0) {
		/* Added meanwhile, another way: that book. */
		axis_db_conn_rollback(run->conn, NULL);
		return book_of_work(run, folder, item, title_id, FALSE, user, not_added, error);
	}
	if (ok) {
		item->book_id = row_int(made, 0, 0);
		label = axis_books_label_of(run->conn, title_id, error);
		ok = label != NULL;
	}
	if (ok) {
		shown = shown_path(item->path);
		text = g_strdup_printf("Added by the import folder %s, for the file %s; monitored.", folder->name, shown);
		ok = axis_books_store_event(run->conn, item->book_id, title_id, label, "added", text, user, 0, 0, error);
	}
	if (ok) {
		g_autofree gchar *book = int_text(item->book_id);

		params[0] = id;
		params[1] = book;
		ok = axis_db_conn_exec(run->conn, "UPDATE book_import_item SET book_id = $2::bigint, added_book = true,"
			" candidates = NULL, updated_at = now() WHERE id = $1::bigint", 2, params, NULL, error) &&
			axis_db_conn_commit(run->conn, error);
	}
	if (!ok) {
		axis_db_conn_rollback(run->conn, NULL);
		item->book_id = 0;
		return FALSE;
	}
	item->added_book = TRUE;
	return TRUE;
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
			return item_stop(run, item, "waiting", "no_book", "The file gives no ISBN and no title, and its folders "
				"do not name one: choose its book.", error);
	}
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
		return item_stop(run, item, "waiting", "no_book", "Axis found no book that this file's ISBN, title and "
			"authors fit, or its folders' names: choose its book.", error);
	case FOUND_SEVERAL: {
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
		params[1] = json;
		return axis_db_conn_exec(run->conn, "UPDATE book_import_item SET candidates = $2::jsonb WHERE id = $1::bigint",
			2, params, NULL, error) &&
			item_stop(run, item, "waiting", "several", "More than one book fits this file: choose the one it is.",
				error);
	}
	case FOUND_ONE:
	default:
		break;
	}
	if (!book_of_work(run, folder, item, title_id, folder->add_books, NULL, &not_added, error))
		return FALSE;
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
		return axis_db_conn_exec(run->conn, "UPDATE book_import_item SET candidates = $2::jsonb WHERE id = $1::bigint",
			2, params, NULL, error) && item_stop(run, item, "waiting", "not_added", text, error);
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
		if (!axis_db_conn_exec(run->conn, "UPDATE book_import_item SET state = 'done', finished_at = now(),"
		        " step = 'published', book_file_id = nullif($2::bigint, 0), import_id = $3::bigint, reason = NULL,"
		        " reason_text = NULL, claim_name = CASE WHEN $4::boolean THEN claim_name END, dest_temp = NULL,"
		        " updated_at = now() WHERE id = $1::bigint", 4, params, NULL, error))
			return FALSE;
	}
	run->report->filed++;
	return TRUE;
}

/* The claimed file of a cross-disk copy removed, once it is the record's by
 * its values and SHA-256; kept (and listed with the work area's leftovers)
 * otherwise. */
static gboolean
drop_claim(
	Run              *run,
	const Item       *item,
	AxisVolumeGuard  *guard,
	gint              work,
	GError          **error
){
	g_autofree gchar *id = int_text(item->id);
	g_autoptr(GError) local = NULL;
	struct stat st;
	gboolean same = FALSE;
	const gchar *params[1];
	gint fd = open_regular(work, item->claim_name, &st);

	if (fd < 0 && errno != ENOENT)
		return TRUE;
	if (fd >= 0) {
		gboolean ok = axis_import_watch_same(fd, &item->values, item->sha256, &same, &local);

		close(fd);
		if (!ok || !same) {
			g_warning("books: the file claimed as %s is not the one Axis copied; it is left in the work area",
				item->claim_name);
			return TRUE;
		}
		if (!axis_volume_write_unlink_work(guard, work, item->claim_name, (guint64)st.st_ino, NULL, &local)) {
			g_warning("books: the claimed file %s was not removed: %s", item->claim_name, local->message);
			return TRUE;
		}
	}
	params[0] = id;
	return axis_db_conn_exec(run->conn, "UPDATE book_import_item SET claim_name = NULL, token = CASE WHEN"
		" state = 'placing' THEN token END WHERE id = $1::bigint", 1, params, NULL, error);
}

/* The claimed file named back, after the file changed or the book could not
 * take it; when its first name was taken meanwhile it stays in the work
 * area, and the item says where. */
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
	g_autofree gchar *id = int_text(item->id);
	const gchar *params[1];

	if (!axis_volume_write_import_unclaim(guard, work, item->claim_name, ino, dir, name, &local)) {
		g_autofree gchar *where = g_strdup_printf("%s Its first name was taken meanwhile, so it is in the work "
			"area of the disk of %s as %s/%s; move it back yourself.", text, folder->name, AXIS_VOLUME_WORK_DIR,
			item->claim_name);

		g_warning("books: the claimed file %s was not named back: %s", item->claim_name, local->message);
		return item_stop(run, item, "waiting", "lost", where, error);
	}
	params[0] = id;
	return axis_db_conn_exec(run->conn, "UPDATE book_import_item SET claim_name = NULL WHERE id = $1::bigint", 1,
		params, NULL, error) && item_stop(run, item, state, reason, text, error);
}

/* The destination's folders for the book, made when missing: the title's
 * folder, open. */
static gint
dest_folder(
	Run              *run,
	const Folder     *folder,
	AxisVolumeGuard  *guard,
	const gchar      *author,
	const gchar      *title,
	GError          **error
){
	gint top = open_root(guard, folder->dest_rel_path, error);
	gint a;
	gint t;

	if (top < 0)
		return -1;
	a = axis_volume_write_mkdir(guard, top, author, run->dir_mode, NULL, NULL, error);
	close(top);
	if (a < 0)
		return -1;
	t = axis_volume_write_mkdir(guard, a, title, run->dir_mode, NULL, NULL, error);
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

/* Moves a checked, identified file into its book's place: the claim, the
 * check of the same file, the place (a rename, or a verified copy to
 * another disk), and the record. */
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
	struct stat st;
	guint64 ino = 0;
	gint top = -1;
	gint dir = -1;
	gint work = -1;
	gint fd = -1;
	gint tdir = -1;
	const gchar *params[6];
	gboolean ok = TRUE;

	if (folder->dest_root_id <= 0)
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
		/* 1. Record the move, then claim it. */
		{
			g_autofree gchar *dest = int_text(folder->dest_root_id);

			params[0] = id;
			params[1] = item->dest_dir;
			params[2] = item->dest_name;
			params[3] = dest;
			if (!axis_db_conn_exec(run->conn, "UPDATE book_import_item SET state = 'placing',"
			        " token = gen_random_uuid(), dest_root_id = $4::bigint, dest_dir = $2, dest_name = $3,"
			        " dest_temp = NULL, step = NULL, reason = NULL, reason_text = NULL, updated_at = now()"
			        " WHERE id = $1::bigint RETURNING '.axis-import-' || id::text || '-' || replace(token::text, '-', '')",
			        4, params, &placing, error))
				goto fail;
		}
		g_free(item->claim_name);
		item->claim_name = row_dup(placing, 0, 0);
		params[0] = id;
		params[1] = item->claim_name;
		if (!axis_db_conn_exec(run->conn, "UPDATE book_import_item SET claim_name = $2 WHERE id = $1::bigint", 2,
		        params, NULL, error))
			goto fail;
		if (!hook("claim", item->id))
			goto out;
		if (!axis_volume_write_import_claim(guard, dir, name, item->values.ino, work, item->claim_name, &local)) {
			g_warning("books: %s was not claimed: %s", item->path, local->message);
			params[0] = id;
			ok = axis_db_conn_exec(run->conn, "UPDATE book_import_item SET claim_name = NULL WHERE id = $1::bigint",
				1, params, NULL, error) && item_resettle(run, item, NULL, error);
			goto out;
		}
		params[0] = id;
		if (!axis_db_conn_exec(run->conn, "UPDATE book_import_item SET step = 'claimed' WHERE id = $1::bigint", 1,
		        params, NULL, error))
			goto fail;
		if (!hook("claimed", item->id))
			goto out;
	} else {
		/* Taken up after a restart: its first name, for a give-back. */
		g_auto(GStrv) parts = g_strsplit(item->path, "/", -1);
		guint n = g_strv_length(parts);
		g_autoptr(GString) above = g_string_new(NULL);
		guint i;

		for (i = 0; i + 1 < n; i++) {
			if (i > 0)
				g_string_append_c(above, '/');
			g_string_append(above, parts[i]);
		}
		name = decoded(parts[n - 1]);
		if (above->len == 0) {
			dir = dup(top);
		} else {
			gint saved = 0;

			if (axis_storage_open_dir_beneath(axis_volume_guard_get_fd(guard), folder->rel_path, above->str, &dir,
			        &saved) != AXIS_STORAGE_OPEN_OK)
				dir = -1;
		}
		if (name == NULL || dir < 0) {
			ok = item_stop(run, item, "waiting", "lost", "Axis cannot name the file back: the folder it was in is "
				"gone.", error);
			goto out;
		}
	}

	/* 2. The same file, by the claimed name. */
	fd = open_regular(work, item->claim_name, &st);
	if (fd < 0) {
		ok = item_stop(run, item, "waiting", "lost", "Axis cannot find the file it was moving.", error);
		goto out;
	}
	ino = (guint64)st.st_ino;
	if (!axis_import_watch_same(fd, &item->values, item->sha256, &same, error))
		goto fail;
	if (!same) {
		ok = give_back(run, folder, item, guard, work, dir, name, ino, "waiting", "changed", "The file changed while "
			"Axis moved it, so Axis put it back under its name and did not file it. Try again once it has stopped "
			"changing.", error);
		goto out;
	}
	if (!hook("place", item->id))
		goto out;

	/* 3. Its place. */
	if (author == NULL) {
		g_auto(GStrv) parts = g_strsplit(item->dest_dir, "/", 2);

		if (g_strv_length(parts) != 2) {
			ok = item_stop(run, item, "waiting", "lost", "The place recorded for the file is not one Axis makes.",
				error);
			goto out;
		}
		author = decoded(parts[0]);
		title = decoded(parts[1]);
		if (author == NULL || title == NULL) {
			ok = item_stop(run, item, "waiting", "lost", "The place recorded for the file is not one Axis makes.",
				error);
			goto out;
		}
	}
	tdir = dest_folder(run, folder, same_disk ? guard : dguard, author, title, &local);
	if (tdir < 0) {
		ok = give_back(run, folder, item, guard, work, dir, name, ino, "waiting", "dest_unwritable", "Axis could not "
			"make the book's folder in the destination, so the file stays here.", error);
		g_warning("books: no folder for %s: %s", item->dest_name, local->message);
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
		if (!record(run, folder, item, tdir, FALSE, error) || !axis_db_conn_commit(run->conn, error)) {
			axis_db_conn_rollback(run->conn, NULL);
			goto fail;
		}
		goto out;
	} else {
		/* Another disk: a copy, verified, published, recorded; then the
		 * claimed name removed after a last comparison. */
		g_autofree gchar *temp = g_strdup_printf("%s9%018" G_GINT64_FORMAT, AXIS_VOLUME_TEMP_PREFIX, item->id);
		g_autofree gchar *checksum = NULL;
		guint64 tino = 0;

		(void)axis_volume_write_unlink_temp(dguard, tdir, temp, 0, TRUE, NULL, NULL);
		params[0] = id;
		params[1] = temp;
		if (!axis_db_conn_exec(run->conn, "UPDATE book_import_item SET dest_temp = $2 WHERE id = $1::bigint", 2,
		        params, NULL, error))
			goto fail;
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
				"made on the destination's disk was not the same as the file, so Axis removed the copy and put the "
				"file back under its name. Try again once it has stopped changing.", error);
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
		if (!axis_volume_write_publish(dguard, tdir, temp, tino, item->dest_name, &local)) {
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
		if (!record(run, folder, item, tdir, TRUE, error) || !axis_db_conn_commit(run->conn, error)) {
			axis_db_conn_rollback(run->conn, NULL);
			goto fail;
		}
		if (!hook("recorded", item->id))
			goto out;
		ok = drop_claim(run, item, guard, work, error);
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

/* A file left in `placing` by a run that ended (a restart), decided by
 * names and the SHA-256: at its destination with no record, recorded; its
 * claimed name, the move goes on; at its first name, the move starts again;
 * none of these, it waits as lost. */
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
	struct stat st;
	gint tdir = -1;
	gint work = -1;
	gint top = -1;
	gint fd;
	gboolean ok = TRUE;

	if (folder->dest_root_id <= 0 || item->book_id <= 0 || item->dest_dir == NULL || item->dest_name == NULL)
		return item_stop(run, item, "waiting", "lost", "Axis was moving this file when it stopped, and its record "
			"no longer says where to: try again.", error);
	guard = axis_volume_guard_acquire(run->self->storage, folder->volume_id, AXIS_VOLUME_INTENT_WRITE, &local);
	if (guard == NULL)
		return TRUE;
	if (!same_disk) {
		dguard = axis_volume_guard_acquire(run->self->storage, folder->dest_volume_id, AXIS_VOLUME_INTENT_WRITE,
			&local);
		if (dguard == NULL)
			return TRUE;
	}
	work = work_area(guard, TRUE, &local);
	if (work < 0)
		return TRUE;
	/* At its destination, with no record. */
	tdir = dest_folder_open(folder, same_disk ? guard : dguard, item);
	if (tdir >= 0 && (fd = open_regular(tdir, item->dest_name, &st)) >= 0) {
		g_autofree gchar *sum = axis_import_watch_checksum(fd, (guint64)st.st_size);

		close(fd);
		if ((guint64)st.st_size == item->values.size && sum != NULL && strcmp(sum, item->sha256) == 0) {
			g_autofree gchar *reason = NULL;
			g_autofree gchar *text = NULL;

			ok = axis_db_conn_begin(run->conn, error) && book_refusal(run, item, TRUE, &reason, &text, error);
			/* (A file of the book filed meanwhile, another way, is not this
			 * one: the file is at the destination, and listed there.) */
			ok = ok && (reason != NULL ? (axis_db_conn_rollback(run->conn, NULL), item_stop(run, item, "duplicate",
				reason, text, error)) : (record(run, folder, item, tdir, !same_disk, error) &&
				axis_db_conn_commit(run->conn, error)));
			if (!ok)
				axis_db_conn_rollback(run->conn, NULL);
			if (ok && reason == NULL && !same_disk && item->claim_name != NULL)
				ok = drop_claim(run, item, guard, work, error);
			close_fd(&tdir);
			close_fd(&work);
			return ok;
		}
	}
	close_fd(&tdir);
	/* Its claimed name: the move goes on. */
	if (item->claim_name != NULL && (fd = open_regular(work, item->claim_name, &st)) >= 0) {
		gboolean same = FALSE;

		ok = axis_import_watch_same(fd, &item->values, item->sha256, &same, error);
		close(fd);
		close_fd(&work);
		if (!ok)
			return FALSE;
		if (same)
			return place(run, folder, item, TRUE, error);
		{
			g_autofree gchar *text = g_strdup_printf("Axis was moving this file when it stopped, and the file it "
				"claimed is not the same any more. It is in the work area of the disk of %s as %s/%s; Axis does not "
				"touch it.", folder->name, AXIS_VOLUME_WORK_DIR, item->claim_name);

			return item_stop(run, item, "waiting", "lost", text, error);
		}
	}
	close_fd(&work);
	/* At its first name: the claim was not made. */
	top = open_root(guard, folder->rel_path, &local);
	if (top >= 0) {
		g_autofree gchar *name = NULL;
		gint dir = -1;

		fd = axis_import_watch_open(top, item->path, &dir, &name, &st, NULL);
		close_fd(&dir);
		if (fd >= 0) {
			gboolean same = FALSE;
			g_autofree gchar *id = int_text(item->id);
			const gchar *params[1];

			ok = axis_import_watch_same(fd, &item->values, item->sha256, &same, error);
			close(fd);
			close(top);
			if (!ok)
				return FALSE;
			if (!same)
				return item_resettle(run, item, NULL, error);
			params[0] = id;
			return axis_db_conn_exec(run->conn, "UPDATE book_import_item SET claim_name = NULL, step = NULL"
				" WHERE id = $1::bigint", 1, params, NULL, error) && place(run, folder, item, FALSE, error);
		}
		close(top);
	}
	{
		g_autofree gchar *shown = shown_path(item->path);
		g_autofree gchar *id = int_text(item->id);
		g_autofree gchar *text = g_strdup_printf("Axis cannot find the file it was moving. It looked for %s in the "
			"import folder, for %s/%s in the work area of its disk, and for %s/%s in %s.", shown, AXIS_VOLUME_WORK_DIR,
			item->claim_name != NULL ? item->claim_name : "(none)", item->dest_dir, item->dest_name,
			folder->dest_name != NULL ? folder->dest_name : "the destination");
		const gchar *params[1];

		/* Nowhere: no claimed name to keep, and once a look no longer sees
		 * it at its path, it is gone. */
		params[0] = id;
		return axis_db_conn_exec(run->conn, "UPDATE book_import_item SET claim_name = NULL WHERE id = $1::bigint", 1,
			params, NULL, error) && item_stop(run, item, "waiting", "lost", text, error);
	}
}

/* ── One folder ─────────────────────────────────────────────────── */

static gboolean
folder_run(
	Run     *run,
	Folder  *folder,
	GError **error
){
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autoptr(GError) local = NULL;
	g_autoptr(AxisDbResult) due = NULL;
	g_autoptr(AxisDbResult) left = NULL;
	g_autofree gchar *root = int_text(folder->root_id);
	g_autofree gchar *now = us_text(run->now);
	const gchar *params[3];
	gint64 waiting = 0;
	gint top;
	guint done = 0;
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
	/* In the order of their paths, one at a time, each as far as it goes:
	 * of two files of one book the first is filed, the second a duplicate. */
	params[1] = now;
	if (!axis_db_conn_exec(run->conn, ITEM_COLUMNS " WHERE root_id = $1::bigint AND kind = 'book'"
	        " AND (state IN ('settling', 'checking', 'placing') OR (state = 'identifying'"
	        "  AND (book_id IS NOT NULL OR next_try_at IS NULL OR next_try_at <= to_timestamp($2::double precision))))"
	        " ORDER BY path, id LIMIT 1000", 2, params, &due, error)) {
		close(top);
		return FALSE;
	}
	for (i = 0; i < axis_db_result_get_n_rows(due) && done < ITEMS_A_RUN; i++) {
		g_autoptr(Item) item = item_of(due, i);
		gboolean ok = TRUE;

		if (run->cancellable != NULL && g_cancellable_is_cancelled(run->cancellable))
			break;
		if (strcmp(item->state, "placing") == 0) {
			done++;
			if (!resume(run, folder, item, error)) {
				close(top);
				return FALSE;
			}
			continue;
		}
		if (strcmp(item->state, "settling") == 0 || strcmp(item->state, "checking") == 0) {
			if (!axis_import_watch_settled(item->still_since, item->looks_still, item->values.ctime_ns, run->now,
			        run->settle_us))
				continue;
			/* A file found cut short: looked at again after the settle time. */
			if (item->cut_at > 0 && run->now - item->cut_at < run->settle_us)
				continue;
			done++;
			ok = check(run, folder, top, item, error);
			if (ok && strcmp(item->state, "identifying") != 0)
				continue;
		}
		if (!ok) {
			close(top);
			return FALSE;
		}
		/* Reloaded: what the check recorded, or a person's choice. */
		{
			g_autoptr(Item) fresh = NULL;

			if (!item_load(run, item->id, &fresh, error)) {
				close(top);
				return FALSE;
			}
			if (fresh == NULL || strcmp(fresh->state, "identifying") != 0)
				continue;
			done++;
			if (fresh->book_id <= 0) {
				if (fresh->next_try_at > run->now)
					continue;
				if (!identify(run, folder, fresh, error)) {
					close(top);
					return FALSE;
				}
				if (fresh->book_id <= 0)
					continue;
				{
					g_autoptr(Item) again = NULL;

					if (!item_load(run, item->id, &again, error)) {
						close(top);
						return FALSE;
					}
					if (again == NULL || strcmp(again->state, "identifying") != 0 || again->book_id <= 0)
						continue;
					ok = place(run, folder, again, FALSE, error);
				}
			} else {
				ok = place(run, folder, fresh, FALSE, error);
			}
			if (!ok) {
				close(top);
				return FALSE;
			}
		}
	}
	close(top);
	/* Done items whose claimed file a stopped run left in the work area. */
	if (!axis_db_conn_exec(run->conn, ITEM_COLUMNS " WHERE root_id = $1::bigint AND state = 'done'"
	        " AND claim_name IS NOT NULL ORDER BY id LIMIT 100", 1, params, &left, error))
		return FALSE;
	if (axis_db_result_get_n_rows(left) > 0) {
		g_autoptr(AxisVolumeGuard) write = axis_volume_guard_acquire(run->self->storage, folder->volume_id,
			AXIS_VOLUME_INTENT_WRITE, NULL);
		gint work = write != NULL ? work_area(write, FALSE, NULL) : -1;

		for (i = 0; work >= 0 && i < axis_db_result_get_n_rows(left); i++) {
			g_autoptr(Item) item = item_of(left, i);

			if (!drop_claim(run, item, write, work, error)) {
				close(work);
				return FALSE;
			}
		}
		if (work >= 0)
			close(work);
	}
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
	Run run;
	guint count = 0;
	gboolean ok;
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
	for (i = 0; ok && i < axis_db_result_get_n_rows(folders); i++) {
		g_autoptr(Folder) folder = folder_of(folders, i);

		if (cancellable != NULL && g_cancellable_is_cancelled(cancellable))
			break;
		run.lease_asked = FALSE;
		run.lease_unknown = FALSE;
		report->folders++;
		ok = folder_run(&run, folder, error);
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
			" AND state IN ('waiting', 'duplicate', 'refused')", 0, NULL, &waiting, error);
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
			" updated_at = now() WHERE id = $1::bigint", 1, params, NULL, error) &&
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
			" sha256 = NULL, waiting_since = NULL, updated_at = now() WHERE id = $1::bigint" :
			"UPDATE book_import_item SET state = 'identifying', reason = NULL, reason_text = NULL, tries = 0,"
			" next_try_at = NULL, waiting_since = NULL, candidates = CASE WHEN reason = 'several' THEN candidates END,"
			" book_id = CASE WHEN reason IN ('no_book', 'several', 'not_added') THEN NULL ELSE book_id END,"
			" updated_at = now() WHERE id = $1::bigint", 1, params, NULL, error) &&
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
	g_autoptr(Item) item = NULL;
	g_autoptr(Folder) folder = NULL;
	g_autofree gchar *state = NULL;
	g_autofree gchar *root = NULL;
	g_autofree gchar *id = int_text(item_id);
	gint64 root_id = 0;
	gboolean read = FALSE;
	gboolean not_added = FALSE;
	const gchar *params[1];
	Run run;
	AxisBooksImportFolderReport report;
	gboolean ok;

	memset(&run, 0, sizeof(run));
	memset(&report, 0, sizeof(report));
	run.self = self;
	run.report = &report;
	run.now = now_us();
	run.conn = axis_db_pool_acquire(self->pool, error);
	if (run.conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(run.conn, error) && person_item(run.conn, item_id, &state, &root_id, &read, error);
	axis_db_conn_rollback(run.conn, NULL);
	if (ok && !read)
		ok = invalid(error, "Axis has not read that file yet: it is checked first.");
	if (ok && strcmp(state, "refused") == 0)
		ok = invalid(error, "That file was refused by its checks, and Axis does not file it.");
	if (ok) {
		root = int_text(root_id);
		params[0] = root;
		ok = ensure_settings(run.conn, error) && axis_db_conn_exec(run.conn, FOLDER_COLUMNS " AND r.id = $1::bigint",
			1, params, &folders, error) && item_load(&run, item_id, &item, error);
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
		ok = book_of_work(&run, folder, item, title_id, TRUE, user, &not_added, error);
	}
	if (ok && (not_added || item->book_id <= 0))
		ok = invalid(error, "Axis could not add that book.");
	if (ok) {
		params[0] = id;
		ok = axis_db_conn_exec(run.conn, "UPDATE book_import_item SET state = 'identifying', reason = NULL,"
			" reason_text = NULL, candidates = NULL, tries = 0, next_try_at = NULL, waiting_since = NULL,"
			" updated_at = now() WHERE id = $1::bigint AND state NOT IN ('done', 'dismissed', 'gone', 'placing')", 1,
			params, NULL, error);
	}
	axis_db_pool_release(self->pool, run.conn);
	if (ok)
		axis_books_import_folder_wake(self);
	return ok;
}

/* ── Notices ────────────────────────────────────────────────────── */

gboolean
axis_books_import_folder_attention(
	AxisBooks                   *self,
	const AxisAttentionReading  *reading,
	GPtrArray                   *items,
	GError                     **error
){
	g_autoptr(AxisDbResult) result = NULL;
	/* (A number of the reading's own, never anything of a file.) */
	g_autofree gchar *sql = g_strdup_printf(
		"SELECT i.id, i.path, r.name, i.state, i.reason, (extract(epoch FROM i.updated_at) * 1000000)::bigint,"
		" (extract(epoch FROM coalesce(i.waiting_since, i.updated_at)) * 1000000)::bigint"
		" FROM book_import_item i JOIN library_root r ON r.id = i.root_id"
		" WHERE i.kind = 'book' AND (i.state IN ('waiting', 'duplicate', 'refused')"
		"  OR (i.state = 'identifying' AND i.reason = 'provider'"
		"   AND i.waiting_since <= to_timestamp(%" G_GINT64_FORMAT ")))"
		" ORDER BY i.id LIMIT 1000", reading->now_us / G_USEC_PER_SEC - AXIS_BOOKS_IMPORT_PROVIDER_NOTICE_S);
	guint i;

	if (!axis_db_pool_query_bounded(self->pool, sql, reading->deadline_ms, &result, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		g_autofree gchar *subject = int_text(row_int(result, i, 0));
		g_autofree gchar *href = g_strdup_printf(AXIS_BOOKS_IMPORT_FOLDER_PATH "#item-%s", subject);
		g_autofree gchar *shown = shown_path(axis_db_result_get_text(result, i, 1));
		g_autofree gchar *tail = NULL;
		const gchar *state = axis_db_result_get_text(result, i, 3);
		const gchar *reason = axis_db_result_get_text(result, i, 4);
		const gchar *why;
		AxisAttentionItem *item;

		if (strcmp(state, "duplicate") == 0)
			why = "its book already has a file, so it stays there";
		else if (strcmp(state, "refused") == 0)
			why = "Axis refused it (locked, broken, too large or small, or a format the profile does not take), so "
				"it stays there";
		else if (strcmp(state, "identifying") == 0)
			why = "the books provider has not answered for a day, so Axis cannot find its book";
		else if (g_strcmp0(reason, "several") == 0)
			why = "more than one book fits it: choose the one it is";
		else if (g_strcmp0(reason, "not_added") == 0)
			why = "its book is not in Books, and the folder does not add it: choose the book";
		else if (g_strcmp0(reason, "no_destination") == 0)
			why = "the import folder has no folder to file books into yet";
		else if (g_strcmp0(reason, "too_many") == 0)
			why = "1,000 files wait already, so Axis has not read it yet";
		else if (g_strcmp0(reason, "changed") == 0 || g_strcmp0(reason, "copy_differs") == 0)
			why = "it changed while Axis moved it, so it stays there";
		else if (g_strcmp0(reason, "lost") == 0)
			why = "Axis cannot find the file it was moving";
		else if (g_strcmp0(reason, "name_taken") == 0)
			why = "a file has its name in the library already, so it stays there";
		else
			why = "Axis found no book that it fits: choose its book";
		tail = g_strdup_printf(" in the import folder %s waits for you: %s.", axis_db_result_get_text(result, i, 2),
			why);
		item = axis_attention_item_new("books.import_folder", subject, AXIS_ATTENTION_WAITING, 1,
			row_int(result, i, 5));
		axis_attention_item_say(item, "The file ", shown, tail);
		axis_attention_item_link(item, href, "Open the Import folder page");
		item->since_us = row_int(result, i, 6);
		g_ptr_array_add(items, item);
	}
	return TRUE;
}
