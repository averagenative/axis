/*
 * axis-books-convert.c - the EPUB copies of the books' files of the MOBI
 * family: the conversion's job, its states and its outcome, the check job,
 * the copy's uses, its notices and its card on Helper programs
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-books-module, stage 2c: design.md section 6e.)  The rules this file
 * keeps, as the design states them:
 *
 *  - The person's file is only read: opened read only through the volume
 *    guard, read once into the run's copy in the work area, and never
 *    written, moved or removed here.
 *  - Only a verdict a helper reached about the book, by its own exit, after
 *    a passing self-test of the same build as the daemon, is final (rule 1);
 *    every error of input or output, the helpers' and the daemon's, the
 *    database's included, is a wait (rule 2); a signal or a limit is a
 *    strike, counted only after a passing self-test run after it, final at
 *    the third (rule 3); a failed row is converted again only by rule 4.
 *  - A copy is used only while "A copy is used only when" holds, checked at
 *    each use (axis_books_convert_open_copy()).
 *  - Every state has its outcome at a restart, decided by names, leases and
 *    SHA-256 sums, never by an inode alone.
 *
 * One run at a time (run_lock), whatever the queue's concurrency: so a take
 * that finds its conversion running finds a run that ended with an earlier
 * start of the daemon, or one whose end this daemon could not record
 * (unrecorded).
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "modules/books/axis-books-convert.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <json-glib/json-glib.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include "axis-version.h"
#include "import/axis-book-epub.h"
#include "import/axis-book-helpers.h"
#include "import/axis-book-shown-whole.h"
#include "import/axis-import.h"
#include "jobs/axis-job-builtin.h"
#include "jobs/axis-job-lifecycle.h"
#include "library/axis-library-name.h"
#include "modules/books/axis-books-private.h"
#include "probe/axis-probe-run.h"
#include "storage/axis-storage.h"
#include "storage/axis-storage-error.h"
#include "storage/axis-storage-open.h"
#include "storage/axis-volume-guard.h"
#include "storage/axis-volume-write.h"
#include "web/axis-web-storage-private.h"
#include "web/axis-web-table.h"

#define MIB                 G_GUINT64_CONSTANT(1048576)
#define GIB                 (1024 * MIB)
#define SELF_TEST_FRESH_US  (G_GINT64_CONSTANT(600) * G_USEC_PER_SEC)
#define COPY_CHUNK          (256 * 1024)
#define SELF_TEST_EPUB_MAX  (64 * MIB)
#define CHECK_BATCH         1000

typedef struct
{
	gchar    *folder;	/* books.converter_dir it ran from */
	gint64    at_us;	/* monotonic; 0: never */
	gint64    wall_us;
	gboolean  passed;
	gchar    *problem;
} SelfTest;

typedef struct
{
	guint64 ino;
	guint64 size;
	gint64  first_us;
} Seen;

struct _AxisBooksConvert
{
	GMutex                    run_lock;	/* one run at a time */
	GMutex                    lock;	/* the rest */
	GHashTable               *unrecorded;	/* lease text -> NULL: runs whose end was not recorded */
	SelfTest                  test[2];
	gchar                    *line[2];	/* the last --version lines read */
	gchar                    *versions_problem;
	GHashTable               *seen;	/* "<volume>/<name>" -> Seen: copies of no row, for the grace time */
	AxisBooksConvertTestHook  hook;
	gpointer                  hook_data;
	GHashTable               *fail;	/* a test's: point -> its errno + 1, each once */
	GString                  *steps;
	gchar                    *notice;	/* libmobi's copyright lines, read once */
	gboolean                  notice_read;
	gint64                    grace_s;	/* of a copy of no row, before the tidy removes it */
};

AxisBooksConvert *
axis_books_convert_new(void)
{
	AxisBooksConvert *self = g_new0(AxisBooksConvert, 1);

	g_mutex_init(&self->run_lock);
	g_mutex_init(&self->lock);
	self->unrecorded = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	self->seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	self->steps = g_string_new(NULL);
	self->fail = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	self->grace_s = AXIS_BOOKS_CONVERT_GRACE_S;
	return self;
}

static void
self_test_clear(SelfTest *t)
{
	g_clear_pointer(&t->folder, g_free);
	g_clear_pointer(&t->problem, g_free);
	memset(t, 0, sizeof(*t));
}

void
axis_books_convert_free(AxisBooksConvert *self)
{
	if (self == NULL)
		return;
	self_test_clear(&self->test[0]);
	self_test_clear(&self->test[1]);
	g_free(self->line[0]);
	g_free(self->line[1]);
	g_free(self->versions_problem);
	g_hash_table_unref(self->unrecorded);
	g_hash_table_unref(self->seen);
	g_hash_table_unref(self->fail);
	g_string_free(self->steps, TRUE);
	g_free(self->notice);
	g_mutex_clear(&self->run_lock);
	g_mutex_clear(&self->lock);
	g_free(self);
}

gboolean
axis_books_convert_format(const gchar *format)
{
	return g_strcmp0(format, "mobi") == 0 || g_strcmp0(format, "azw") == 0 || g_strcmp0(format, "azw3") == 0;
}

/* ── Small things ───────────────────────────────────────────────── */

static gchar *
int_text(gint64 value)
{
	return g_strdup_printf("%" G_GINT64_FORMAT, value);
}

static gboolean
setting_on(
	AxisBooks   *self,
	const gchar *key,
	gboolean     otherwise
){
	if (self->settings == NULL || axis_settings_lookup(self->settings, key, NULL) == NULL)
		return otherwise;
	return axis_settings_get_boolean(self->settings, key);
}

static gint64
setting_int(
	AxisBooks   *self,
	const gchar *key,
	gint64       otherwise
){
	if (self->settings == NULL || axis_settings_lookup(self->settings, key, NULL) == NULL)
		return otherwise;
	return axis_settings_get_integer(self->settings, key);
}

static gchar *
converter_dir(AxisBooks *self)
{
	if (self->settings == NULL || axis_settings_lookup(self->settings, AXIS_BOOKS_SETTING_CONVERTER_DIR, NULL) == NULL)
		return g_strdup(AXIS_BOOKS_CONVERTER_DIR_DEFAULT);
	return axis_settings_get_string(self->settings, AXIS_BOOKS_SETTING_CONVERTER_DIR);
}

static guint64
free_floor(AxisBooks *self)
{
	if (self->settings == NULL || axis_settings_lookup(self->settings, AXIS_IMPORT_SETTING_FREE_FLOOR, NULL) == NULL)
		return 100 * MIB;
	return axis_settings_get_byte_size(self->settings, AXIS_IMPORT_SETTING_FREE_FLOOR);
}

/* The raw file's limit: the smaller of 1 GiB and four times the file plus
 * 16 MiB; the new EPUB's: the smaller of 1 GiB and twice the raw file plus
 * 16 MiB ("The run", steps 2 and 5). */
static guint64
raw_limit(guint64 size)
{
	return MIN(GIB, 4 * size + 16 * MIB);
}

static guint64
epub_limit(guint64 raw)
{
	return MIN(GIB, 2 * raw + 16 * MIB);
}

/* The 32 hexadecimal digits of a lease's text. */
static gchar *
token_of(const gchar *lease)
{
	GString *s = g_string_new(NULL);
	const gchar *p;

	for (p = lease; p != NULL && *p != '\0'; p++) {
		if (*p != '-')
			g_string_append_c(s, g_ascii_tolower(*p));
	}
	return g_string_free(s, FALSE);
}

/* An errno's name, for wait_detail ("EIO"); never a path. */
static const gchar *
errno_name(gint err)
{
	switch (err) {
	case EIO: return "EIO";
	case ENOSPC: return "ENOSPC";
	case EDQUOT: return "EDQUOT";
	case EROFS: return "EROFS";
	case EACCES: return "EACCES";
	case EPERM: return "EPERM";
	case EMFILE: return "EMFILE";
	case ENFILE: return "ENFILE";
	case ENOMEM: return "ENOMEM";
	case EFBIG: return "EFBIG";
	case ENOENT: return "ENOENT";
	case EEXIST: return "EEXIST";
	case ELOOP: return "ELOOP";
	case EISDIR: return "EISDIR";
	case EINVAL: return "EINVAL";
	case EAGAIN: return "EAGAIN";
	case EXDEV: return "EXDEV";
	case ENOTDIR: return "ENOTDIR";
	case 0: return "database";
	default: return "error";
	}
}

/* ── Tests' hooks ───────────────────────────────────────────────── */

void
axis_books_convert_test_restart(AxisBooks *self)
{
	AxisBooksConvert *c = self->convert;

	g_mutex_lock(&c->lock);
	g_hash_table_remove_all(c->unrecorded);
	self_test_clear(&c->test[0]);
	self_test_clear(&c->test[1]);
	g_hash_table_remove_all(c->seen);
	g_mutex_unlock(&c->lock);
}

void
axis_books_convert_test_grace(
	AxisBooks *self,
	gint64     seconds
){
	g_mutex_lock(&self->convert->lock);
	self->convert->grace_s = seconds;
	g_mutex_unlock(&self->convert->lock);
}

void
axis_books_convert_test_hook(
	AxisBooks                 *self,
	AxisBooksConvertTestHook   hook,
	gpointer                   data
){
	g_mutex_lock(&self->convert->lock);
	self->convert->hook = hook;
	self->convert->hook_data = data;
	g_mutex_unlock(&self->convert->lock);
}

void
axis_books_convert_test_fail(
	AxisBooks   *self,
	const gchar *point,
	gint         err
){
	g_mutex_lock(&self->convert->lock);
	if (point == NULL)
		g_hash_table_remove_all(self->convert->fail);
	else
		g_hash_table_replace(self->convert->fail, g_strdup(point), GINT_TO_POINTER(err + 1));
	g_mutex_unlock(&self->convert->lock);
}

gchar *
axis_books_convert_test_steps(AxisBooks *self)
{
	gchar *steps;

	g_mutex_lock(&self->convert->lock);
	steps = g_strdup(self->convert->steps->str);
	g_mutex_unlock(&self->convert->lock);
	return steps;
}

/* Whether a test made @point fail now (once), with its errno in *@err. */
static gboolean
fails_here(
	AxisBooksConvert *c,
	const gchar      *point,
	gint             *err
){
	gpointer value = NULL;
	gboolean yes;

	g_mutex_lock(&c->lock);
	yes = g_hash_table_lookup_extended(c->fail, point, NULL, &value);
	if (yes) {
		*err = GPOINTER_TO_INT(value) - 1;
		g_hash_table_remove(c->fail, point);
	}
	g_mutex_unlock(&c->lock);
	return yes;
}

static void
step(
	AxisBooksConvert *c,
	const gchar      *name
){
	g_mutex_lock(&c->lock);
	if (c->steps->len > 0)
		g_string_append_c(c->steps, ',');
	g_string_append(c->steps, name);
	g_mutex_unlock(&c->lock);
}

/* A point of the run: %FALSE when a test ends the run here as a death of the
 * daemon would. */
static gboolean
at_point(
	AxisBooksConvert *c,
	const gchar      *name
){
	AxisBooksConvertTestHook hook;
	gpointer data;

	g_mutex_lock(&c->lock);
	hook = c->hook;
	data = c->hook_data;
	g_mutex_unlock(&c->lock);
	return hook == NULL || hook(name, data);
}

/* ── The versions and the self-tests ────────────────────────────── */

typedef struct
{
	gchar *axis;	/* "<version> (<commit>)" */
	gint64 converter;
	gchar *libmobi;	/* "<version> (<commit>) patches <names>" */
	gint64 normaliser;
} Versions;

static void
versions_clear(Versions *v)
{
	g_free(v->axis);
	g_free(v->libmobi);
	memset(v, 0, sizeof(*v));
}

static const gchar *const program_names[] = { AXIS_BOOK_CONVERT_PROGRAM, AXIS_BOOK_NORMALISE_PROGRAM };

/* Runs @which with @word and no book. */
static void
run_word(
	const gchar        *folder,
	AxisBookHelper      which,
	const gchar        *word,
	gint                out_fd,
	AxisProbeRunResult *result
){
	AxisBookHelperRun run;

	axis_book_helper_run_init(&run, which, folder, word, -1, out_fd, -1, 0);
	axis_probe_run(&run.spec, result);
	axis_book_helper_run_clear(&run);
}

/* A number of 1 to 9 digits. */
static gboolean
small_number(
	const gchar *text,
	gint64      *value
){
	gsize i;

	if (text == NULL || text[0] == '\0' || strlen(text) > 9)
		return FALSE;
	for (i = 0; text[i] != '\0'; i++) {
		if (!g_ascii_isdigit(text[i]))
			return FALSE;
	}
	*value = g_ascii_strtoll(text, NULL, 10);
	return TRUE;
}

/*
 * The helpers' --version, each of the daemon's own build (its version and
 * commit), into @v; else *@detail says why (the wait not_started, never a
 * path), *@sandbox when it is the sandbox's refusal.
 */
static gboolean
read_versions(
	AxisBooks    *self,
	const gchar  *folder,
	Versions     *v,
	gchar       **detail,
	gboolean     *sandbox
){
	g_autofree gchar *own = g_strdup_printf("(%s)", AXIS_GIT_SHA);
	guint w;

	memset(v, 0, sizeof(*v));
	*detail = NULL;
	*sandbox = FALSE;
	for (w = 0; w < 2; w++) {
		AxisProbeRunResult result;
		g_autofree gchar *line = NULL;
		g_auto(GStrv) words = NULL;

		run_word(folder, (AxisBookHelper)w, "--version", -1, &result);
		if (result.status == AXIS_PROBE_RUN_SPAWN_FAILED) {
			*sandbox = result.sandbox_refused;
			*detail = result.sandbox_refused ? g_strdup_printf("sandbox: %s", result.message != NULL ?
				result.message : "refused") : g_strdup_printf("%s could not be started (missing, or not a program)",
				program_names[w]);
			axis_probe_run_result_clear(&result);
			versions_clear(v);
			return FALSE;
		}
		if (result.status != AXIS_PROBE_RUN_OK || result.output == NULL) {
			*detail = g_strdup_printf("%s --version failed (%s)", program_names[w],
				axis_probe_run_status_describe(result.status));
			axis_probe_run_result_clear(&result);
			versions_clear(v);
			return FALSE;
		}
		line = g_strndup((const gchar *)result.output->data, MIN(result.output->len, 400));
		axis_probe_run_result_clear(&result);
		g_strstrip(line);
		words = g_strsplit(line, " ", 0);
		g_mutex_lock(&self->convert->lock);
		g_free(self->convert->line[w]);
		self->convert->line[w] = g_strdup(line);
		g_mutex_unlock(&self->convert->lock);
		/* "axis-book-convert <version> (<commit>) converter <n> libmobi <version> (<commit>) patches <names>"
		 * "axis-book-normalise <version> (<commit>) normaliser <n>" */
		if (g_strv_length(words) < 5 || strcmp(words[0], program_names[w]) != 0 ||
		    strcmp(words[3], w == 0 ? "converter" : "normaliser") != 0 ||
		    (w == 0 && (g_strv_length(words) != 10 || strcmp(words[5], "libmobi") != 0 ||
		                strcmp(words[8], "patches") != 0)) ||
		    (w == 1 && g_strv_length(words) != 5)) {
			*detail = g_strdup_printf("%s --version said something Axis does not read", program_names[w]);
			versions_clear(v);
			return FALSE;
		}
		if (strcmp(words[1], AXIS_VERSION) != 0 || strcmp(words[2], own) != 0) {
			g_autofree gchar *theirs = g_strdup_printf("%s %s", words[1], words[2]);

			*detail = g_strdup_printf("%s is of another build of Axis: %.80s", program_names[w], theirs);
			versions_clear(v);
			return FALSE;
		}
		if (w == 0) {
			if (!small_number(words[4], &v->converter)) {
				*detail = g_strdup_printf("%s --version gave no converter's version", program_names[w]);
				versions_clear(v);
				return FALSE;
			}
			v->axis = g_strdup_printf("%s %s", words[1], words[2]);
			v->libmobi = g_strdup_printf("%.40s %.50s patches %.100s", words[6], words[7], words[9]);
		} else if (!small_number(words[4], &v->normaliser)) {
			*detail = g_strdup_printf("%s --version gave no normaliser's version", program_names[w]);
			versions_clear(v);
			return FALSE;
		}
	}
	return TRUE;
}

/* The normaliser's self-test EPUB, in @fd, passes the daemon's check. */
static gboolean
self_test_epub_whole(
	gint          fd,
	const gchar **problem
){
	struct stat st;
	AxisBookSource src;

	if (fstat(fd, &st) != 0 || st.st_size <= 0 || (guint64)st.st_size > SELF_TEST_EPUB_MAX) {
		*problem = "it wrote no EPUB";
		return FALSE;
	}
	axis_book_source_init_fd(&src, fd, (guint64)st.st_size);
	return axis_book_shown_whole(&src, problem);
}

/*
 * The self-test of @which: a passing one of the same folder in the last 10
 * minutes, unless @fresh; else run now.  Any exit but 0 fails it, and so
 * does a normaliser's EPUB that the daemon's check refuses.
 */
static gboolean
self_test(
	AxisBooks       *self,
	const gchar     *folder,
	AxisBookHelper   which,
	gboolean         fresh,
	gchar          **problem
){
	AxisBooksConvert *c = self->convert;
	SelfTest *t = &c->test[which];
	AxisProbeRunResult result;
	g_autofree gchar *why = NULL;
	gboolean passed;
	gint fd;

	g_mutex_lock(&c->lock);
	if (!fresh && t->passed && g_strcmp0(t->folder, folder) == 0 &&
	    g_get_monotonic_time() - t->at_us < SELF_TEST_FRESH_US) {
		g_mutex_unlock(&c->lock);
		return TRUE;
	}
	g_mutex_unlock(&c->lock);

	fd = memfd_create("axis-book-self-test", MFD_CLOEXEC);
	if (fd < 0) {
		why = g_strdup_printf("no file to write it to: %s", errno_name(errno));
		passed = FALSE;
	} else {
		run_word(folder, which, "--self-test", fd, &result);
		passed = result.status == AXIS_PROBE_RUN_OK;
		if (!passed) {
			if (result.status == AXIS_PROBE_RUN_EXITED)
				why = g_strdup_printf("%s --self-test exited %d", program_names[which], result.exit_status);
			else
				why = g_strdup_printf("%s --self-test: %s", program_names[which],
					axis_probe_run_status_describe(result.status));
		} else if (which == AXIS_BOOK_HELPER_NORMALISE) {
			const gchar *refused = NULL;

			if (!self_test_epub_whole(fd, &refused)) {
				passed = FALSE;
				why = g_strdup_printf("the daemon's check refuses the EPUB of %s --self-test: %s",
					program_names[which], refused != NULL ? refused : "?");
			}
		}
		axis_probe_run_result_clear(&result);
		close(fd);
	}
	g_mutex_lock(&c->lock);
	g_free(t->folder);
	t->folder = g_strdup(folder);
	t->at_us = g_get_monotonic_time();
	t->wall_us = g_get_real_time();
	t->passed = passed;
	g_free(t->problem);
	t->problem = g_strdup(why);
	g_mutex_unlock(&c->lock);
	if (!passed) {
		g_message("books: the self-test of %s failed: %s", program_names[which], why);
		if (problem != NULL)
			*problem = g_steal_pointer(&why);
	}
	return passed;
}

/* ── The row ────────────────────────────────────────────────────── */

typedef struct
{
	gboolean  exists;
	gint64    id;
	gint64    book_file_id;
	gint64    book_id;
	gint64    file_id;
	gint64    root_id;
	gint64    volume_id;	/* the book's file's */
	gchar    *state;
	gchar    *lease;
	gchar    *stage;
	gint64    strikes;
	gchar    *source_sha256;
	gchar    *file_sha256;	/* book_file.sha256 */
	gchar    *sha256;	/* the copy's */
	gchar    *file_name;
	gint64    size_bytes;
	gint64    copy_volume_id;
	gchar    *format;
	gchar    *rel_path;
	gchar    *file_state;
	gchar    *root_mode;
	gboolean  retry_due;
	gint64    file_size;
	gchar    *media_type;
} Row;

static void
row_clear(Row *row)
{
	g_free(row->state);
	g_free(row->lease);
	g_free(row->stage);
	g_free(row->source_sha256);
	g_free(row->file_sha256);
	g_free(row->sha256);
	g_free(row->file_name);
	g_free(row->format);
	g_free(row->rel_path);
	g_free(row->file_state);
	g_free(row->root_mode);
	g_free(row->media_type);
	memset(row, 0, sizeof(*row));
}

static gchar *
text_or_null(
	AxisDbResult *result,
	guint         column
){
	return axis_db_result_is_null(result, 0, column) ? NULL : g_strdup(axis_db_result_get_text(result, 0, column));
}

static gboolean
row_load(
	AxisBooks  *self,
	gint64      id,
	Row        *row,
	GError    **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *id_text = int_text(id);
	const gchar *params[1];

	memset(row, 0, sizeof(*row));
	params[0] = id_text;
	if (!axis_db_pool_exec(self->pool, "SELECT c.id, c.book_file_id, bf.book_id, bf.file_id, lf.root_id, r.volume_id,"
	        " c.state, c.lease::text, c.stage, c.strikes, c.source_sha256, bf.sha256, c.sha256, c.file_name,"
	        " coalesce(c.size_bytes, -1), coalesce(c.volume_id, 0), bf.format, lf.rel_path, lf.state, r.mode,"
	        " (c.retry_at IS NULL OR c.retry_at <= now()), lf.size, r.media_type"
	        " FROM book_conversion c JOIN book_file bf ON bf.id = c.book_file_id"
	        " JOIN library_file lf ON lf.id = bf.file_id JOIN library_root r ON r.id = lf.root_id"
	        " WHERE c.id = $1::bigint", 1, params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 0)
		return TRUE;
	row->exists = TRUE;
	axis_db_result_get_int64(result, 0, 0, &row->id);
	axis_db_result_get_int64(result, 0, 1, &row->book_file_id);
	axis_db_result_get_int64(result, 0, 2, &row->book_id);
	axis_db_result_get_int64(result, 0, 3, &row->file_id);
	axis_db_result_get_int64(result, 0, 4, &row->root_id);
	axis_db_result_get_int64(result, 0, 5, &row->volume_id);
	row->state = text_or_null(result, 6);
	row->lease = text_or_null(result, 7);
	row->stage = text_or_null(result, 8);
	axis_db_result_get_int64(result, 0, 9, &row->strikes);
	row->source_sha256 = text_or_null(result, 10);
	row->file_sha256 = text_or_null(result, 11);
	row->sha256 = text_or_null(result, 12);
	row->file_name = text_or_null(result, 13);
	axis_db_result_get_int64(result, 0, 14, &row->size_bytes);
	axis_db_result_get_int64(result, 0, 15, &row->copy_volume_id);
	row->format = text_or_null(result, 16);
	row->rel_path = text_or_null(result, 17);
	row->file_state = text_or_null(result, 18);
	row->root_mode = text_or_null(result, 19);
	axis_db_result_get_boolean(result, 0, 20, &row->retry_due);
	axis_db_result_get_int64(result, 0, 21, &row->file_size);
	row->media_type = text_or_null(result, 22);
	return TRUE;
}

/* ── Making conversions, and their jobs ─────────────────────────── */

/* Queues the job of conversion @id: the background's key, or the key of one
 * that someone waits on. */
static gboolean
enqueue(
	AxisDbConn  *conn,
	gint64       id,
	gboolean     now,
	gint         priority,
	GError     **error
){
	g_autofree gchar *key = g_strdup_printf("%s:%" G_GINT64_FORMAT, now ? "books.convert-now" : "books.convert", id);
	g_autoptr(JsonObject) payload = json_object_new();
	AxisJobSpec spec;
	gint64 job = 0;
	gboolean created = FALSE;

	json_object_set_int_member(payload, "conversion", id);
	json_object_set_boolean_member(payload, "now", now);
	memset(&spec, 0, sizeof(spec));
	spec.kind = AXIS_BOOKS_CONVERT_KIND;
	spec.queue = AXIS_BOOKS_CONVERT_QUEUE;
	spec.payload = payload;
	spec.priority = priority;
	spec.dedupe_key = key;
	spec.max_attempts = AXIS_BOOKS_CONVERT_MAX_ATTEMPTS;
	if (!axis_job_enqueue(conn, &spec, &job, &created, error))
		return FALSE;
	if (!now && job > 0) {
		g_autofree gchar *id_text = int_text(id);
		g_autofree gchar *job_text = int_text(job);
		const gchar *params[2];

		params[0] = id_text;
		params[1] = job_text;
		if (!axis_db_conn_exec(conn, "UPDATE book_conversion SET job_id = $2::bigint WHERE id = $1::bigint", 2, params,
		        NULL, error))
			return FALSE;
	}
	return TRUE;
}

/* What rule 4 says of the file's latest failed row (one made after the
 * conversion @after_id, 0: any), against @running (NULL: not known, which
 * stops a retry by a version): %TRUE when it does not stop a new
 * conversion. */
static gboolean
retry_allowed(
	AxisDbConn      *conn,
	gint64           book_file_id,
	gint64           after_id,
	const Versions  *running,
	gboolean        *allowed,
	GError         **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *file = int_text(book_file_id);
	g_autofree gchar *after = int_text(after_id);
	const gchar *params[2];
	const gchar *reason;
	const gchar *stage;
	const gchar *axis;
	const gchar *libmobi;
	gint64 converter = -1;
	gint64 normaliser = -1;
	gboolean source_differs = FALSE;
	gboolean record_changed = FALSE;
	gboolean differs;

	*allowed = TRUE;
	params[0] = file;
	params[1] = after;
	if (!axis_db_conn_exec(conn, "SELECT c.reason, c.stage, c.axis_version, c.converter_version, c.libmobi_version,"
	        " c.normaliser_version, (c.reason <> 'source_changed' AND c.source_sha256 IS NOT NULL"
	        "  AND bf.sha256 IS NOT NULL AND c.source_sha256 <> bf.sha256),"
	        " (c.reason = 'source_changed' AND c.record_sha256 IS DISTINCT FROM bf.sha256)"
	        " FROM book_conversion c JOIN book_file bf ON bf.id = c.book_file_id"
	        " WHERE c.book_file_id = $1::bigint AND c.state = 'failed' AND c.id > $2::bigint"
	        " ORDER BY c.id DESC LIMIT 1", 2, params, &result,
	        error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 0)
		return TRUE;
	reason = axis_db_result_get_text(result, 0, 0);
	stage = axis_db_result_get_text(result, 0, 1);
	axis = axis_db_result_get_text(result, 0, 2);
	if (!axis_db_result_is_null(result, 0, 3))
		axis_db_result_get_int64(result, 0, 3, &converter);
	libmobi = axis_db_result_get_text(result, 0, 4);
	if (!axis_db_result_is_null(result, 0, 5))
		axis_db_result_get_int64(result, 0, 5, &normaliser);
	axis_db_result_get_boolean(result, 0, 6, &source_differs);
	axis_db_result_get_boolean(result, 0, 7, &record_changed);
	/* source_changed is not a result of the book: a new conversion only when
	 * the file's record is no longer the one that the failed run saw. */
	if (g_strcmp0(reason, "source_changed") == 0) {
		*allowed = record_changed;
		return TRUE;
	}
	/* A file that changed since: a new one. */
	if (source_differs)
		return TRUE;
	*allowed = FALSE;
	if (g_strcmp0(reason, "locked") == 0 || g_strcmp0(reason, "not_convertible") == 0 || running == NULL)
		return TRUE;
	if (g_strcmp0(reason, "interrupted") == 0)
		differs = g_strcmp0(axis, running->axis) != 0 || converter != running->converter ||
			g_strcmp0(libmobi, running->libmobi) != 0 || normaliser != running->normaliser;
	else if (g_strcmp0(stage, "convert") == 0)
		differs = converter != running->converter || g_strcmp0(libmobi, running->libmobi) != 0;
	else if (g_strcmp0(stage, "normalise") == 0)
		differs = normaliser != running->normaliser;
	else if (g_strcmp0(stage, "check") == 0)
		differs = normaliser != running->normaliser || g_strcmp0(axis, running->axis) != 0;
	else
		differs = g_strcmp0(axis, running->axis) != 0 || converter != running->converter ||
			g_strcmp0(libmobi, running->libmobi) != 0 || normaliser != running->normaliser;
	*allowed = differs;
	return TRUE;
}

/* The versions read last in this daemon, NULL when none were. */
static gboolean
cached_versions(
	AxisBooks *self,
	Versions  *v
){
	gboolean have = FALSE;

	memset(v, 0, sizeof(*v));
	g_mutex_lock(&self->convert->lock);
	if (self->convert->line[0] != NULL && self->convert->line[1] != NULL) {
		g_auto(GStrv) a = g_strsplit(self->convert->line[0], " ", 0);
		g_auto(GStrv) b = g_strsplit(self->convert->line[1], " ", 0);

		if (g_strv_length(a) == 10 && g_strv_length(b) == 5 && small_number(a[4], &v->converter) &&
		    small_number(b[4], &v->normaliser)) {
			v->axis = g_strdup_printf("%s %s", a[1], a[2]);
			v->libmobi = g_strdup_printf("%.40s %.50s patches %.100s", a[6], a[7], a[9]);
			have = TRUE;
		}
	}
	g_mutex_unlock(&self->convert->lock);
	return have;
}

/* A new conversion of @book_file_id, with its job; *@id 0 when the file has
 * one open or ready already (the insert skips the conflict). */
static gboolean
make_conversion(
	AxisDbConn  *conn,
	gint64       book_file_id,
	gboolean     now,
	gint         priority,
	gint64      *id,
	GError     **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *file = int_text(book_file_id);
	const gchar *params[1];

	*id = 0;
	params[0] = file;
	if (!axis_db_conn_exec(conn, "INSERT INTO book_conversion (book_file_id) SELECT $1::bigint"
	        " WHERE NOT EXISTS (SELECT 1 FROM book_conversion WHERE book_file_id = $1::bigint AND state = 'ready')"
	        " ON CONFLICT (book_file_id) WHERE state IN ('queued', 'running', 'placing') DO NOTHING RETURNING id", 1, params,
	        &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 0)
		return TRUE;
	axis_db_result_get_int64(result, 0, 0, id);
	return enqueue(conn, *id, now, priority, error);
}

void
axis_books_convert_queue_in(
	AxisBooks   *self,
	AxisDbConn  *conn,
	gint64       book_file_id,
	gboolean     waited_on
){
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *file = int_text(book_file_id);
	const gchar *params[1];
	Versions v;
	gboolean have;
	gboolean allowed = TRUE;
	gint64 id = 0;

	if (self == NULL || (!waited_on && !setting_on(self, AXIS_BOOKS_SETTING_CONVERT, TRUE)))
		return;
	if (!axis_db_conn_exec(conn, "SAVEPOINT book_conversion_in", 0, NULL, NULL, &error)) {
		g_message("books: no conversion queued for book file %" G_GINT64_FORMAT " now (books.convert-check makes it): "
			"%s", book_file_id, error->message);
		return;
	}
	have = cached_versions(self, &v);
	params[0] = file;
	if (!axis_db_conn_exec(conn, "SELECT format FROM book_file WHERE id = $1::bigint", 1, params, &result, &error) ||
	    axis_db_result_get_n_rows(result) == 0 || !axis_books_convert_format(axis_db_result_get_text(result, 0, 0)) ||
	    !retry_allowed(conn, book_file_id, 0, have ? &v : NULL, &allowed, &error) || !allowed ||
	    !make_conversion(conn, book_file_id, waited_on, waited_on ? AXIS_BOOKS_CONVERT_PRIORITY_NOW :
	        AXIS_BOOKS_CONVERT_PRIORITY_FILED, &id, &error)) {
		g_autoptr(GError) back = NULL;

		if (error != NULL)
			g_message("books: no conversion queued for book file %" G_GINT64_FORMAT " now (books.convert-check makes "
				"it): %s", book_file_id, error->message);
		if (!axis_db_conn_exec(conn, "ROLLBACK TO SAVEPOINT book_conversion_in", 0, NULL, NULL, &back))
			g_warning("books: the savepoint of a conversion could not be gone back to: %s", back->message);
	} else {
		(void)axis_db_conn_exec(conn, "RELEASE SAVEPOINT book_conversion_in", 0, NULL, NULL, NULL);
	}
	versions_clear(&v);
}

gboolean
axis_books_convert_ask(
	AxisBooks  *self,
	gint64      book_file_id,
	gboolean    try_again,
	gint64     *conversion_id,
	GError    **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *file = int_text(book_file_id);
	const gchar *params[1];
	AxisDbConn *conn;
	Versions v;
	gboolean have;
	gboolean allowed = TRUE;
	gint64 id = 0;
	gboolean ok = FALSE;

	*conversion_id = 0;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	have = cached_versions(self, &v);
	params[0] = file;
	if (!axis_db_conn_begin(conn, error))
		goto out;
	if (!axis_db_conn_exec(conn, "SELECT bf.format, (SELECT c.id FROM book_conversion c WHERE c.book_file_id = bf.id"
	        "  AND c.state IN ('queued', 'running', 'placing'))"
	        " FROM book_file bf WHERE bf.id = $1::bigint FOR UPDATE", 1, params, &result, error))
		goto fail;
	if (axis_db_result_get_n_rows(result) == 0 || !axis_books_convert_format(axis_db_result_get_text(result, 0, 0))) {
		ok = axis_db_conn_rollback(conn, error);
		goto out;
	}
	if (!axis_db_result_is_null(result, 0, 1)) {
		/* Open: its job, as one that someone waits on. */
		axis_db_result_get_int64(result, 0, 1, &id);
		if (!enqueue(conn, id, TRUE, AXIS_BOOKS_CONVERT_PRIORITY_NOW, error))
			goto fail;
	} else {
		if (!try_again && !retry_allowed(conn, book_file_id, 0, have ? &v : NULL, &allowed, error))
			goto fail;
		if ((try_again || allowed) && !make_conversion(conn, book_file_id, TRUE, AXIS_BOOKS_CONVERT_PRIORITY_NOW, &id,
		        error))
			goto fail;
	}
	if (!axis_db_conn_commit(conn, error))
		goto fail;
	*conversion_id = id;
	ok = TRUE;
	goto out;
fail:
	axis_db_conn_rollback(conn, NULL);
out:
	axis_db_pool_release(self->pool, conn);
	versions_clear(&v);
	return ok;
}

/* ── The run ────────────────────────────────────────────────────── */

enum { SOURCE, RAW, EPUB };

typedef struct
{
	AxisBooks               *self;
	AxisBooksConvert        *c;
	Row                      row;
	gchar                   *lease;	/* this run's, as text */
	gchar                   *token;	/* its 32 hexadecimal digits */
	gchar                   *names[3];
	guint64                  inos[3];
	Versions                 v;
	gchar                   *folder;
	AxisVolumeGuard         *guard;
	gint                     work;
	GCancellable            *cancellable;
	gint64                   job_id;
	AxisBooksConvertReport  *report;
	gchar                   *stage;	/* the stage being run */
	gchar                   *final_name;
	gchar                   *sha256;	/* the new EPUB's */
	gchar                   *seen_sha256;	/* the SHA-256 that the run read from the book's file */
	guint64                  size;
	gint64                   mends;
	gint64                   parts;
	gint64                   images_dropped;
	gboolean                 stopped;	/* a test ended the run at a point */
	gboolean                 placed;	/* the EPUB has its name */
} Run;

static void
run_clear(Run *run)
{
	guint i;

	row_clear(&run->row);
	g_free(run->lease);
	g_free(run->token);
	for (i = 0; i < 3; i++)
		g_free(run->names[i]);
	versions_clear(&run->v);
	g_free(run->folder);
	if (run->work >= 0)
		close(run->work);
	g_clear_pointer(&run->guard, axis_volume_guard_release);
	g_free(run->stage);
	g_free(run->final_name);
	g_free(run->sha256);
	g_free(run->seen_sha256);
}

static void
say(
	Run         *run,
	const gchar *format,
	...
) G_GNUC_PRINTF(2, 3);

static void
say(
	Run         *run,
	const gchar *format,
	...
){
	va_list ap;

	if (run->report == NULL)
		return;
	g_free(run->report->outcome);
	va_start(ap, format);
	run->report->outcome = g_strdup_vprintf(format, ap);
	va_end(ap);
}

/* A point of the run: %FALSE when a test ends the run here, as the daemon's
 * death would. */
static gboolean
go_on(
	Run         *run,
	const gchar *name
){
	if (!at_point(run->c, name))
		run->stopped = TRUE;
	return !run->stopped;
}

static void
set_token(
	Run         *run,
	const gchar *lease
){
	static const gchar *const ends[] = { "source", "raw", "epub" };
	guint i;

	g_free(run->lease);
	g_free(run->token);
	run->lease = g_strdup(lease);
	run->token = token_of(lease);
	for (i = 0; i < 3; i++) {
		g_free(run->names[i]);
		run->names[i] = g_strdup_printf(".axis-convert-%" G_GINT64_FORMAT "-%s-%s", run->row.id, run->token, ends[i]);
		run->inos[i] = 0;
	}
}

/* Removes the run's own work files, by their names, which hold its token. */
static void
remove_work(
	Run      *run,
	gboolean  keep_epub
){
	guint i;

	if (run->guard == NULL || run->work < 0)
		return;
	for (i = 0; i < 3; i++) {
		g_autoptr(GError) local = NULL;

		if (run->names[i] == NULL || (i == EPUB && keep_epub))
			continue;
		if (!axis_volume_write_unlink_work(run->guard, run->work, run->names[i], run->inos[i], NULL, &local))
			g_message("books: a work file of conversion %" G_GINT64_FORMAT " stays for the tidy: %s", run->row.id,
				local->message);
		run->inos[i] = 0;
	}
}

static void
remember_unrecorded(Run *run)
{
	if (run->lease == NULL)
		return;
	g_mutex_lock(&run->c->lock);
	g_hash_table_add(run->c->unrecorded, g_strdup(run->lease));
	g_mutex_unlock(&run->c->lock);
}

/* The run's end was recorded: the token that it found at its start is no
 * longer one of an unrecorded end. */
static void
forget_unrecorded(Run *run)
{
	if (run->row.lease == NULL)
		return;
	g_mutex_lock(&run->c->lock);
	g_hash_table_remove(run->c->unrecorded, run->row.lease);
	g_mutex_unlock(&run->c->lock);
}

/* One statement on the conversion in its own transaction; *@hit whether it
 * changed a row.  A test's failure of the database at @point is an error. */
static gboolean
exec_on_row(
	Run          *run,
	const gchar  *point,
	const gchar  *sql,
	guint         n,
	const gchar **params,
	gboolean     *hit,
	GError      **error
){
	g_autoptr(AxisDbResult) result = NULL;
	gint err = 0;

	if (hit != NULL)
		*hit = FALSE;
	if (point != NULL && fails_here(run->c, point, &err)) {
		g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "the database refused %s (a test's)", point);
		return FALSE;
	}
	if (!axis_db_pool_exec(run->self->pool, sql, n, params, &result, error))
		return FALSE;
	if (hit != NULL)
		*hit = axis_db_result_get_affected_rows(result) > 0;
	return TRUE;
}

/*
 * A wait (rule 2): back to queued with its reason and the next try 10
 * minutes on, doubled at each wait in a row up to 24 hours; a placing row
 * stays placing.  %FALSE when the row cannot be written: the run's token is
 * kept as unrecorded and the job fails.
 */
static gboolean
record_wait(
	Run          *run,
	const gchar  *reason,
	const gchar  *detail,
	GError      **error
){
	g_autofree gchar *id = int_text(run->row.id);
	g_autofree gchar *valid = detail != NULL && detail[0] != '\0' ? g_utf8_make_valid(detail, -1) : NULL;
	g_autofree gchar *cut = valid != NULL ? g_utf8_substring(valid, 0, MIN(g_utf8_strlen(valid, -1), 200)) : NULL;
	const gchar *expected = run->row.state;
	const gchar *to = g_strcmp0(expected, "placing") == 0 ? "placing" : "queued";
	const gchar *params[6];
	gboolean hit = FALSE;
	gint err = 0;

	params[0] = id;
	params[1] = expected;
	params[2] = to;
	params[3] = reason;
	params[4] = cut;
	params[5] = run->lease != NULL ? run->lease : run->row.lease;
	if (fails_here(run->c, "db-wait", &err) ||
	    !exec_on_row(run, NULL, "UPDATE book_conversion SET state = $3,"
	        " lease = CASE WHEN $3 = 'queued' THEN NULL ELSE lease END, wait_reason = $4, wait_detail = $5,"
	        " retry_at = now() + least(86400, 600 * power(2, least(waits, 10)))::bigint * interval '1 second',"
	        " waits = waits + 1 WHERE id = $1::bigint AND state = $2 AND lease IS NOT DISTINCT FROM $6::uuid",
	        6, params, &hit, error)) {
		if (error != NULL && *error == NULL)
			g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "the database refused the wait (a test's)");
		remember_unrecorded(run);
		return FALSE;
	}
	forget_unrecorded(run);
	if (hit)
		say(run, "waits: %s%s%s", reason, cut != NULL ? " (" : "", cut != NULL ? cut : "");
	else
		say(run, "ended by the other job");
	if (hit && g_strcmp0(to, "queued") == 0)
		g_info("books: conversion %" G_GINT64_FORMAT " waits: %s%s%s", run->row.id, reason, cut != NULL ? ", " : "",
			cut != NULL ? cut : "");
	return TRUE;
}

/* The wait's reason for an errno of the daemon's own step (rule 2). */
static const gchar *
reason_of_errno(
	Run *run,
	gint err
){
	struct statvfs v;
	gboolean read_only = FALSE;

	if (run->guard != NULL && fstatvfs(axis_volume_guard_get_fd(run->guard), &v) == 0)
		read_only = (v.f_flag & ST_RDONLY) != 0;
	return axis_book_helper_wait_reason(err, read_only, FALSE);
}

/* A wait for an error of the daemon's own step @stage with @err; the work
 * files go (a placing row's EPUB stays, with @keep_epub). */
static gboolean
wait_errno(
	Run          *run,
	gint          err,
	gboolean      keep_epub,
	GError      **error
){
	g_autofree gchar *detail = g_strdup_printf("%s: %s", run->stage != NULL ? run->stage : "copy", errno_name(err));

	remove_work(run, keep_epub);
	return record_wait(run, reason_of_errno(run, err), detail, error);
}

/* The errno of a GError of the storage layer, as near as it tells. */
static gint
errno_of(const GError *e)
{
	if (e == NULL)
		return EIO;
	if (e->domain == AXIS_STORAGE_ERROR) {
		switch (e->code) {
		case AXIS_STORAGE_ERROR_READ_ONLY:
			return EROFS;
		case AXIS_STORAGE_ERROR_NOT_CONTAINED:
			return ELOOP;
		default:
			return EIO;
		}
	}
	if (e->domain == G_IO_ERROR) {
		switch (e->code) {
		case G_IO_ERROR_NO_SPACE: return ENOSPC;
		case G_IO_ERROR_READ_ONLY: return EROFS;
		case G_IO_ERROR_PERMISSION_DENIED: return EACCES;
		case G_IO_ERROR_TOO_MANY_OPEN_FILES: return EMFILE;
		case G_IO_ERROR_NOT_FOUND: return ENOENT;
		case G_IO_ERROR_EXISTS: return EEXIST;
		case G_IO_ERROR_TOO_MANY_LINKS: return ELOOP;
		default: return EIO;
		}
	}
	return EIO;
}

static gboolean
wait_error(
	Run           *run,
	const GError  *e,
	gboolean       keep_epub,
	GError       **error
){
	return wait_errno(run, errno_of(e), keep_epub, error);
}

/* A database error of a step: the work files go, and the wait io_error is
 * written once; when that fails too, the job fails. */
static gboolean
wait_database(
	Run          *run,
	GError       *db_error,
	gboolean      keep_epub,
	GError      **error
){
	g_autofree gchar *detail = g_strdup_printf("%s: database", run->stage != NULL ? run->stage : "copy");

	g_message("books: a step of conversion %" G_GINT64_FORMAT " could not be recorded: %s", run->row.id,
		db_error != NULL ? db_error->message : "?");
	remove_work(run, keep_epub);
	return record_wait(run, "io_error", detail, error);
}

/* The conversion's history: "converted" or "convert_failed". */
static gboolean
note_event(
	AxisDbConn   *conn,
	gint64        book_id,
	const gchar  *kind,
	const gchar  *text,
	GError      **error
){
	g_autofree gchar *book = int_text(book_id);
	const gchar *params[3];

	params[0] = book;
	params[1] = kind;
	params[2] = text;
	return axis_db_conn_exec(conn, "INSERT INTO book_event (book_id, title_id, title_label, kind, text)"
		" SELECT b.id, b.title_id, left(t.title, 600), $2::text, $3::text FROM book b JOIN meta_title t ON t.id = b.title_id"
		" WHERE b.id = $1::bigint", 3, params, NULL, error);
}

/* Whether both helpers pass their self-tests (a pass of the last 10 minutes
 * counts): only then does a book's result say that the converter works. */
static gboolean
helpers_pass(Run *run)
{
	g_autofree gchar *folder = converter_dir(run->self);

	return self_test(run->self, folder, AXIS_BOOK_HELPER_CONVERT, FALSE, NULL) &&
		self_test(run->self, folder, AXIS_BOOK_HELPER_NORMALISE, FALSE, NULL);
}

/* A run of the converter ended with a result that is not its fault and both
 * helpers pass their self-tests (@works): the other conversions that wait
 * for the converter are due now, and its notice ends ("Notices").  While one
 * helper fails its self-test, they keep waiting and the notice stays. */
static gboolean
converter_works(
	AxisDbConn  *conn,
	gboolean     works,
	GError     **error
){
	if (!works)
		return TRUE;
	return axis_db_conn_exec(conn, "UPDATE book_conversion SET wait_reason = NULL, wait_detail = NULL, retry_at = now()"
		" WHERE state = 'queued' AND (wait_reason = 'converter_fault'"
		"  OR (wait_reason = 'not_started' AND wait_detail NOT LIKE 'sandbox:%'))", 0, NULL, NULL, error);
}

static const gchar *
failed_text(
	const gchar *reason,
	const gchar *rule
){
	(void)rule;
	if (g_strcmp0(reason, "locked") == 0)
		return "No EPUB copy: this file is locked by DRM, and Axis does not convert it.";
	if (g_strcmp0(reason, "not_convertible") == 0)
		return "No EPUB copy: Axis does not convert this kind of MOBI file (such as a print replica).";
	if (g_strcmp0(reason, "unreadable") == 0)
		return "No EPUB copy: the converter could not read this file.";
	if (g_strcmp0(reason, "too_large") == 0)
		return "No EPUB copy: this book is past what the converter takes.";
	if (g_strcmp0(reason, "crashed") == 0)
		return "No EPUB copy: the converter stopped on this file three times.";
	if (g_strcmp0(reason, "too_slow") == 0)
		return "No EPUB copy: the converter took too long on this file three times.";
	if (g_strcmp0(reason, "killed") == 0)
		return "No EPUB copy: the system stopped the converter on this file three times, most likely for its memory.";
	if (g_strcmp0(reason, "interrupted") == 0)
		return "No EPUB copy: Axis stopped three times while it converted this file.";
	return "No EPUB copy: the converter's output was not a book Axis could use.";
}

/*
 * The conversion failed (the book's result, a third strike, or
 * source_changed), with its stage, from @expected under the run's lease;
 * the work files go.  @strike: 1 when a strike is counted with it.
 */
static gboolean
record_failed(
	Run          *run,
	const gchar  *reason,
	const gchar  *rule,
	gint          code,
	const gchar  *signal_name,
	gint          strike,
	GError      **error
){
	g_autofree gchar *id = int_text(run->row.id);
	g_autofree gchar *code_text = code >= 0 ? g_strdup_printf("%d", code) : NULL;
	g_autofree gchar *strike_text = g_strdup_printf("%d", strike);
	g_autoptr(GError) local = NULL;
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[9];
	AxisDbConn *conn;
	gboolean works;
	gboolean hit = FALSE;
	gint err = 0;

	remove_work(run, FALSE);
	/* Outside any transaction: a self-test runs a helper. */
	works = g_strcmp0(reason, "source_changed") != 0 && helpers_pass(run);
	params[0] = id;
	params[1] = run->row.state;
	params[2] = reason;
	params[3] = rule;
	params[4] = code_text;
	params[5] = signal_name;
	params[6] = strike_text;
	params[7] = run->stage != NULL ? run->stage : (run->row.stage != NULL ? run->row.stage : "copy");
	params[8] = run->lease != NULL ? run->lease : run->row.lease;
	conn = fails_here(run->c, "db-convert", &err) ? NULL : axis_db_pool_acquire(run->self->pool, &local);
	if (conn == NULL && local == NULL)
		g_set_error_literal(&local, G_IO_ERROR, G_IO_ERROR_FAILED, "the database refused the result (a test's)");
	if (conn != NULL) {
		g_autofree gchar *converter = run->v.axis != NULL ? int_text(run->v.converter) : NULL;
		g_autofree gchar *normaliser = run->v.axis != NULL ? int_text(run->v.normaliser) : NULL;
		const gchar *all[15];
		guint i;

		for (i = 0; i < 9; i++)
			all[i] = params[i];
		all[9] = run->v.axis;
		all[10] = converter;
		all[11] = run->v.libmobi;
		all[12] = normaliser;
		/* source_changed: the SHA-256 that the run read, and the record's
		 * that it was compared with. */
		all[13] = g_strcmp0(reason, "source_changed") == 0 ? run->seen_sha256 : NULL;
		all[14] = g_strcmp0(reason, "source_changed") == 0 ? run->row.file_sha256 : NULL;
		if (axis_db_conn_begin(conn, &local) &&
		    axis_db_conn_exec(conn, "UPDATE book_conversion SET state = 'failed', reason = $3, rule = $4,"
		        " exit_code = $5::smallint, signal_name = $6, strikes = least(3, strikes + $7::int), lease = NULL,"
		        " wait_reason = NULL, wait_detail = NULL, retry_at = NULL, waits = 0, ended_at = now(), stage = $8,"
		        " axis_version = coalesce(axis_version, $10), converter_version = coalesce(converter_version, $11::int),"
		        " libmobi_version = coalesce(libmobi_version, $12),"
		        " normaliser_version = coalesce(normaliser_version, $13::int),"
		        " source_sha256 = coalesce($14, source_sha256), record_sha256 = $15"
		        " WHERE id = $1::bigint AND state = $2 AND lease IS NOT DISTINCT FROM $9::uuid RETURNING 1", 15, all,
		        &result, &local)) {
			hit = axis_db_result_get_n_rows(result) > 0;
			if ((!hit || g_strcmp0(reason, "source_changed") == 0 ||
			     (note_event(conn, run->row.book_id, "convert_failed", failed_text(reason, rule), &local) &&
			      converter_works(conn, works, &local))) &&
			    axis_db_conn_commit(conn, &local)) {
				axis_db_pool_release(run->self->pool, conn);
				forget_unrecorded(run);
				if (hit) {
					say(run, "failed: %s%s%s", reason, rule != NULL ? " " : "", rule != NULL ? rule : "");
					g_message("books: conversion %" G_GINT64_FORMAT " of book %" G_GINT64_FORMAT " failed: %s%s%s",
						run->row.id, run->row.book_id, reason, rule != NULL ? ", " : "", rule != NULL ? rule : "");
				} else {
					say(run, "ended by the other job");
				}
				return TRUE;
			}
		}
		axis_db_conn_rollback(conn, NULL);
		axis_db_pool_release(run->self->pool, conn);
	}
	/* Not written: the wait io_error, once; else the job fails. */
	return wait_database(run, local, FALSE, error);
}

/* A strike's signal name, as the row keeps it. */
static const gchar *
signal_of(const AxisProbeRunResult *result)
{
	if (result->status == AXIS_PROBE_RUN_TIMEOUT)
		return "timeout";
	if (result->status == AXIS_PROBE_RUN_TOO_MUCH)
		return "output";
	if (result->status == AXIS_PROBE_RUN_SIGNALLED)
		return axis_probe_run_signal_name(result->exit_status);
	return NULL;
}

/*
 * A strike (rule 3), counted only when a self-test of @which run after it
 * passes; the first and the second queue it again 10 and 20 minutes on, the
 * third fails it with @reason.
 */
static gboolean
record_strike(
	Run                       *run,
	AxisBookHelper             which,
	const AxisBookOutcome     *outcome,
	const AxisProbeRunResult  *result,
	GError                   **error
){
	g_autofree gchar *problem = NULL;
	g_autofree gchar *id = NULL;
	const gchar *params[4];
	gboolean hit = FALSE;
	GError *local = NULL;

	remove_work(run, FALSE);
	if (!self_test(run->self, run->folder, which, TRUE, &problem))
		return record_wait(run, "converter_fault", problem, error);
	if (run->row.strikes + 1 >= 3)
		return record_failed(run, outcome->reason, NULL, -1, signal_of(result), 1, error);
	id = int_text(run->row.id);
	params[0] = id;
	params[1] = signal_of(result);
	params[2] = run->lease;
	params[3] = run->row.strikes == 0 ? "600" : "1200";
	if (!exec_on_row(run, NULL, "UPDATE book_conversion SET state = 'queued', lease = NULL, strikes = strikes + 1,"
	        " signal_name = $2, exit_code = NULL, waits = 0, wait_reason = NULL, wait_detail = NULL,"
	        " retry_at = now() + $4::bigint * interval '1 second'"
	        " WHERE id = $1::bigint AND state = 'running' AND lease = $3::uuid", 4, params, &hit, &local)) {
		gboolean ok = wait_database(run, local, FALSE, error);

		g_error_free(local);
		return ok;
	}
	say(run, hit ? "a strike: %s" : "ended by the other job", outcome->reason);
	return TRUE;
}

/* The book's result (rule 1), after a self-test of @which of the last 10
 * minutes; else the wait converter_fault, and nothing of the book. */
static gboolean
record_book(
	Run                    *run,
	AxisBookHelper          which,
	const gchar            *reason,
	const gchar            *rule,
	gint                    code,
	GError                **error
){
	g_autofree gchar *problem = NULL;

	remove_work(run, FALSE);
	if (!self_test(run->self, run->folder, which, FALSE, &problem))
		return record_wait(run, "converter_fault", problem, error);
	return record_failed(run, reason, rule, code, NULL, 0, error);
}

/* The daemon stops: back to queued, the work files gone, the job handed
 * back. */
static gboolean
hand_back(
	Run     *run,
	GError **error
){
	g_autofree gchar *id = int_text(run->row.id);
	const gchar *params[2];

	remove_work(run, FALSE);
	params[0] = id;
	params[1] = run->lease;
	if (!exec_on_row(run, NULL, "UPDATE book_conversion SET state = 'queued', lease = NULL"
	        " WHERE id = $1::bigint AND state = 'running' AND lease = $2::uuid", 2, params, NULL, NULL))
		remember_unrecorded(run);
	say(run, "handed back");
	g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_CANCELLED, "the conversion was stopped, and is queued again");
	return FALSE;
}

/* What the helpers' outcome says, recorded. */
static gboolean
record_outcome(
	Run                       *run,
	AxisBookHelper             which,
	const AxisBookOutcome     *outcome,
	const AxisProbeRunResult  *result,
	GError                   **error
){
	switch (outcome->kind) {
	case AXIS_BOOK_OUTCOME_BOOK:
		return record_book(run, which, outcome->reason, outcome->rule, outcome->code, error);
	case AXIS_BOOK_OUTCOME_STRIKE:
		return record_strike(run, which, outcome, result, error);
	case AXIS_BOOK_OUTCOME_HAND_BACK:
		return hand_back(run, error);
	case AXIS_BOOK_OUTCOME_WAIT:
	default:
		{
			g_autofree gchar *detail = NULL;
			const gchar *reason = outcome->reason;

			remove_work(run, FALSE);
			if (outcome->by_volume) {
				/* Exit 14: the daemon chooses by the volume. */
				struct statvfs v;
				gboolean read_only = FALSE;
				gboolean low = FALSE;

				if (run->guard != NULL && fstatvfs(axis_volume_guard_get_fd(run->guard), &v) == 0) {
					read_only = (v.f_flag & ST_RDONLY) != 0;
					low = (guint64)v.f_bavail * (guint64)v.f_frsize < free_floor(run->self) + 16 * MIB;
				}
				reason = axis_book_helper_wait_reason(0, read_only, low);
				detail = g_strdup_printf("%s: %s exited 14", run->stage, program_names[which]);
			} else if (g_strcmp0(reason, "not_started") == 0) {
				detail = result->sandbox_refused ? g_strdup_printf("sandbox: %s", result->message != NULL ?
					result->message : "refused") : g_strdup_printf("%s could not be started", program_names[which]);
			} else if (outcome->code >= 0 && result->status == AXIS_PROBE_RUN_EXITED) {
				detail = g_strdup_printf("%s exited %d", program_names[which], outcome->code);
			} else {
				detail = g_strdup_printf("%s: %s", program_names[which],
					axis_probe_run_status_describe(result->status));
			}
			return record_wait(run, reason, detail, error);
		}
	}
}

/* Room above import.free_space_floor for @need on the volume: else the wait
 * no_room (or read_only), in *@reason. */
static gboolean
room_for(
	Run          *run,
	guint64       need,
	const gchar **reason
){
	struct statvfs v;

	*reason = NULL;
	if (fstatvfs(run->work >= 0 ? run->work : axis_volume_guard_get_fd(run->guard), &v) != 0)
		return TRUE;
	if ((v.f_flag & ST_RDONLY) != 0) {
		*reason = "read_only";
		return FALSE;
	}
	if ((guint64)v.f_bavail * (guint64)v.f_frsize < free_floor(run->self) + need) {
		*reason = "no_room";
		return FALSE;
	}
	return TRUE;
}

static gboolean
wait_room(
	Run          *run,
	const gchar  *reason,
	guint64       need,
	GError      **error
){
	g_autofree gchar *needed = g_strdup_printf("%s: %" G_GUINT64_FORMAT " MiB needed", run->stage,
		(need + MIB - 1) / MIB);

	remove_work(run, FALSE);
	return record_wait(run, reason, needed, error);
}

/* One step's statement under the lease: the stage it begins.  *@hit FALSE:
 * the conversion was ended by the other job, or superseded. */
static gboolean
begin_stage(
	Run          *run,
	const gchar  *stage,
	gboolean     *hit,
	GError      **error
){
	g_autofree gchar *id = int_text(run->row.id);
	g_autofree gchar *point = g_strdup_printf("db-%s", stage);
	const gchar *params[3];

	g_free(run->stage);
	run->stage = g_strdup(stage);
	params[0] = id;
	params[1] = run->lease;
	params[2] = stage;
	return exec_on_row(run, point, "UPDATE book_conversion SET stage = $3"
		" WHERE id = $1::bigint AND state = 'running' AND lease = $2::uuid", 3, params, hit, error);
}

/* The work area of the volume, made when it is missing. */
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

/* A work file opened to read, the file the run made (its inode). */
static gint
open_work(
	Run   *run,
	guint  which
){
	struct stat st;
	gint flags;
	/* Not blocking: a FIFO planted at the name must not hold the run (and its
	 * lock); it is refused below, before any read. */
	gint fd = openat(run->work, run->names[which], O_RDONLY | O_NOFOLLOW | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);

	if (fd < 0)
		return -1;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_nlink != 1 || (run->inos[which] != 0 &&
	    (guint64)st.st_ino != run->inos[which])) {
		close(fd);
		errno = ELOOP;
		return -1;
	}
	flags = fcntl(fd, F_GETFL);
	if (flags >= 0)
		(void)fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);
	return fd;
}

static gint
create_work(
	Run      *run,
	guint     which,
	GError  **error
){
	struct stat st;
	gint fd = axis_volume_write_work_create(run->guard, run->work, run->names[which], error);

	if (fd < 0)
		return -1;
	if (fstat(fd, &st) == 0)
		run->inos[which] = (guint64)st.st_ino;
	return fd;
}

static gboolean
write_all(
	gint          fd,
	const guint8 *data,
	gsize         length
){
	gsize done = 0;

	while (done < length) {
		gssize w = write(fd, data + done, length - done);

		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0) {
			if (w == 0)
				errno = EIO;
			return FALSE;
		}
		done += (gsize)w;
	}
	return TRUE;
}

/* The SHA-256 of @fd's whole content from its start, its size in *@size;
 * %FALSE with errno. */
static gchar *
sha256_of_fd(
	AxisBooksConvert *c,
	gint              fd,
	const gchar      *point,
	guint64          *size
){
	g_autoptr(GChecksum) sum = g_checksum_new(G_CHECKSUM_SHA256);
	g_autofree guint8 *buffer = g_malloc(COPY_CHUNK);
	guint64 at = 0;
	gint err = 0;

	if (point != NULL && fails_here(c, point, &err)) {
		errno = err;
		return NULL;
	}
	for (;;) {
		gssize n = pread(fd, buffer, COPY_CHUNK, (off_t)at);

		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0)
			return NULL;
		if (n == 0)
			break;
		g_checksum_update(sum, buffer, (gsize)n);
		at += (guint64)n;
	}
	if (size != NULL)
		*size = at;
	return g_strdup(g_checksum_get_string(sum));
}

/* The words of the package document for descriptor 5, written into a pipe
 * that is closed before the run: its read end, or -1.  The write can never
 * wait for a reader that does not exist yet: the pipe is asked to hold all
 * the words, the words are cut at a line's end to what it does hold (the
 * kernel gives a one-page pipe when the user's pipe pages are used up), and
 * the write end does not block.  *@from_database tells which of the
 * database and the pipe it failed at. */
static gint
words_pipe(
	Run       *run,
	gboolean  *from_database,
	GError   **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *file = int_text(run->row.book_file_id);
	g_autoptr(GString) words = g_string_new(NULL);
	const gchar *params[1];
	gint fds[2];
	gint capacity;
	guint i;

	*from_database = TRUE;
	params[0] = file;
	if (!axis_db_pool_exec(run->self->pool, "SELECT coalesce(bf.said_title, t.title), bf.said_authors,"
	        " coalesce(bf.language, e.language), bf.said_isbn, bf.sha256,"
	        " to_char(bf.linked_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'),"
	        " (SELECT string_agg(a.name, E'\\n' ORDER BY c.position) FROM meta_book_credit c"
	        "   JOIN meta_book_author a ON a.id = c.author_id WHERE c.title_id = t.id AND c.role = 'author')"
	        " FROM book_file bf JOIN book b ON b.id = bf.book_id JOIN meta_title t ON t.id = b.title_id"
	        " LEFT JOIN meta_book_edition e ON e.id = bf.edition_id WHERE bf.id = $1::bigint", 1, params, &result, error))
		return -1;
	if (axis_db_result_get_n_rows(result) > 0) {
		static const gchar *const names[] = { "title", NULL, "language", "isbn", "sha256", "modified" };

		for (i = 0; i < G_N_ELEMENTS(names); i++) {
			const gchar *value = axis_db_result_get_text(result, 0, i);

			if (names[i] == NULL || value == NULL || axis_db_result_is_null(result, 0, i))
				continue;
			g_string_append_printf(words, "%s ", names[i]);
			for (; *value != '\0'; value++)
				g_string_append_c(words, (guchar)*value < 0x20 || *value == 0x7f ? ' ' : *value);
			g_string_append_c(words, '\n');
		}
		/* One line for each of the book's authors, else what the file said. */
		{
			const gchar *authors = axis_db_result_is_null(result, 0, 6) ? NULL : axis_db_result_get_text(result, 0, 6);
			g_auto(GStrv) each = NULL;

			if (authors == NULL && !axis_db_result_is_null(result, 0, 1))
				authors = axis_db_result_get_text(result, 0, 1);
			each = authors != NULL ? g_strsplit(authors, "\n", 0) : NULL;
			for (i = 0; each != NULL && each[i] != NULL; i++) {
				const gchar *p;

				if (each[i][0] == '\0')
					continue;
				g_string_append(words, "author ");
				for (p = each[i]; *p != '\0'; p++)
					g_string_append_c(words, (guchar)*p < 0x20 || *p == 0x7f ? ' ' : *p);
				g_string_append_c(words, '\n');
			}
		}
	}
	/* At most AXIS_BOOK_HELPER_WORDS_MAX, cut at a line's end. */
	if (words->len > AXIS_BOOK_HELPER_WORDS_MAX) {
		gchar *last;

		g_string_truncate(words, AXIS_BOOK_HELPER_WORDS_MAX);
		last = strrchr(words->str, '\n');
		g_string_truncate(words, last != NULL ? (gsize)(last - words->str) + 1 : 0);
	}
	*from_database = FALSE;
	if (pipe2(fds, O_CLOEXEC) != 0) {
		g_set_error(error, G_IO_ERROR, g_io_error_from_errno(errno), "no pipe for the words: %s", g_strerror(errno));
		return -1;
	}
	/* The write end alone does not block; the read end, the helper's, does. */
	(void)fcntl(fds[0], F_SETPIPE_SZ, (gint)AXIS_BOOK_HELPER_WORDS_MAX);
	capacity = fcntl(fds[0], F_GETPIPE_SZ);
	if (capacity > 0 && words->len > (gsize)capacity) {
		gchar *last;

		g_string_truncate(words, (gsize)capacity);
		last = strrchr(words->str, '\n');
		g_string_truncate(words, last != NULL ? (gsize)(last - words->str) + 1 : 0);
	}
	if (fcntl(fds[1], F_SETFL, fcntl(fds[1], F_GETFL) | O_NONBLOCK) != 0 ||
	    !write_all(fds[1], (const guint8 *)words->str, words->len)) {
		gint err = errno;

		close(fds[0]);
		close(fds[1]);
		g_set_error(error, G_IO_ERROR, g_io_error_from_errno(err), "the words could not be written: %s",
			g_strerror(err));
		return -1;
	}
	close(fds[1]);
	return fds[0];
}

/* The normaliser's last line on standard error when it ends well:
 * "mends <n> parts <n> images-dropped <n>". */
static void
read_counts(
	Run                       *run,
	const AxisProbeRunResult  *result
){
	g_autofree gchar *text = NULL;
	const gchar *p;

	run->mends = -1;
	run->parts = -1;
	run->images_dropped = -1;
	if (result->errors == NULL || result->errors->len == 0)
		return;
	text = g_strndup((const gchar *)result->errors->data, result->errors->len);
	p = strstr(text, "axis-book-normalise: mends ");
	if (p == NULL)
		return;
	{
		guint mends = 0;
		guint parts = 0;
		guint dropped = 0;

		if (sscanf(p, "axis-book-normalise: mends %u parts %u images-dropped %u", &mends, &parts, &dropped) == 3) {
			/* The helper's own count is not trusted: the columns are int. */
			run->mends = MIN(mends, (guint)INT_MAX);
			run->parts = MIN(parts, (guint)INT_MAX);
			run->images_dropped = MIN(dropped, (guint)INT_MAX);
		}
	}
}

/* A source for the daemon's check that records every failed read. */
typedef struct
{
	AxisBookSource    source;
	gint              fd;
	gint              err;	/* the first failed read's errno, 0: none */
	AxisBooksConvert *c;
} CheckSource;

static gssize
check_read_at(
	gpointer  data,
	guint64   offset,
	guint8   *buffer,
	gsize     length
){
	CheckSource *src = data;
	gint err = 0;
	gsize done = 0;

	if (fails_here(src->c, "check-read", &err)) {
		if (src->err == 0)
			src->err = err;
		return -1;
	}
	while (done < length) {
		gssize n = pread(src->fd, buffer + done, length - done, (off_t)(offset + done));

		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0) {
			if (src->err == 0)
				src->err = errno;
			return -1;
		}
		if (n == 0)
			break;
		done += (gsize)n;
	}
	return (gssize)done;
}

/*
 * The place (rule 5): .axis-converted made (and the disk's top flushed), the
 * entry at the final name dealt with (@clear: before the run's own rename),
 * the EPUB renamed into it without replacing a name, the folder flushed,
 * then in one transaction the file's other ready copy superseded (newer) and
 * this one ready.  An error leaves it placing with its wait.
 */
static gboolean
place(
	Run       *run,
	gboolean   clear,
	GError   **error
){
	g_autofree gchar *id = int_text(run->row.id);
	g_autofree gchar *file = int_text(run->row.book_file_id);
	g_autoptr(GError) local = NULL;
	gint conv;
	gint err = 0;
	gboolean ok;

	if (fails_here(run->c, "mkdir", &err))
		return wait_errno(run, err, TRUE, error);
	conv = axis_volume_write_converted_dir(run->guard, NULL, &local);
	if (conv < 0)
		return wait_error(run, local, TRUE, error);
	step(run->c, "folder");
	if (!go_on(run, "folder")) {
		close(conv);
		return TRUE;
	}
	if (clear && !axis_volume_write_converted_clear(run->guard, conv, run->final_name, NULL, &local)) {
		close(conv);
		if (g_error_matches(local, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED))
			return record_wait(run, "io_error", "place: the entry at the copy's name is neither a file nor a link",
				error);
		return wait_error(run, local, TRUE, error);
	}
	if (fails_here(run->c, "rename", &err)) {
		close(conv);
		return wait_errno(run, err, TRUE, error);
	}
	if (fails_here(run->c, "folder-flush", &err))
		axis_volume_write_test_fail_publish_sync(TRUE);
	ok = axis_volume_write_converted_place(run->guard, run->work, run->names[EPUB], run->inos[EPUB], conv,
		run->final_name, &local);
	axis_volume_write_test_fail_publish_sync(FALSE);
	if (!ok) {
		/* Renamed with its folder not flushed (the take-up finds the copy
		 * at its name and flushes it), or nothing moved: placing, waiting. */
		close(conv);
		if (g_error_matches(local, G_IO_ERROR, G_IO_ERROR_EXISTS))
			return record_wait(run, "io_error", "place: an entry came at the copy's name", error);
		return wait_error(run, local, TRUE, error);
	}
	close(conv);
	run->inos[EPUB] = 0;
	run->placed = TRUE;
	step(run->c, "rename");
	step(run->c, "folder-flush");
	(void)go_on(run, "renamed");
	return TRUE;
}

/* The ready transaction: the file's other ready copy superseded (newer),
 * this one ready. */
static gboolean
make_ready(
	Run     *run,
	GError **error
){
	g_autofree gchar *id = int_text(run->row.id);
	g_autofree gchar *file = int_text(run->row.book_file_id);
	g_autoptr(GError) local = NULL;
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[3];
	AxisDbConn *conn;
	gboolean works;
	gint err = 0;

	params[0] = id;
	params[1] = file;
	params[2] = run->lease;
	/* Outside any transaction: a self-test runs a helper. */
	works = helpers_pass(run);
	if (fails_here(run->c, "db-ready", &err)) {
		g_set_error_literal(&local, G_IO_ERROR, G_IO_ERROR_FAILED, "the database refused the ready (a test's)");
		return wait_database(run, local, TRUE, error);
	}
	conn = axis_db_pool_acquire(run->self->pool, &local);
	if (conn == NULL)
		return wait_database(run, local, TRUE, error);
	if (axis_db_conn_begin(conn, &local) &&
	    axis_db_conn_exec(conn, "UPDATE book_conversion SET state = 'superseded', reason = 'newer', ended_at = now()"
	        " WHERE book_file_id = $2::bigint AND state = 'ready' AND id <> $1::bigint AND EXISTS"
	        "  (SELECT 1 FROM book_conversion WHERE id = $1::bigint AND state = 'placing' AND lease = $3::uuid)", 3,
	        params, NULL, &local) &&
	    axis_db_conn_exec(conn, "UPDATE book_conversion SET state = 'ready', lease = NULL, wait_reason = NULL,"
	        " wait_detail = NULL, retry_at = NULL, waits = 0, ended_at = now()"
	        " WHERE id = $1::bigint AND book_file_id = $2::bigint AND state = 'placing' AND lease = $3::uuid RETURNING 1",
	        3, params, &result, &local) &&
	    (axis_db_result_get_n_rows(result) == 0 ||
	     (note_event(conn, run->row.book_id, "converted", "Axis made an EPUB copy of the book's file.", &local) &&
	      converter_works(conn, works, &local))) &&
	    axis_db_conn_commit(conn, &local)) {
		axis_db_pool_release(run->self->pool, conn);
		if (axis_db_result_get_n_rows(result) > 0) {
			step(run->c, "ready");
			say(run, "ready");
			g_info("books: conversion %" G_GINT64_FORMAT " of book %" G_GINT64_FORMAT " is ready", run->row.id,
				run->row.book_id);
		} else {
			say(run, "ended by the other job");
		}
		return TRUE;
	}
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(run->self->pool, conn);
	return wait_database(run, local, TRUE, error);
}

/* A file of @size whose SHA-256 is @sha256, at @name of @dir (a regular
 * file, not followed).  -1: it could not be read (errno). */
static gint
same_file_at(
	Run          *run,
	gint          dir,
	const gchar  *name,
	guint64      *ino,
	gboolean     *exists
){
	struct stat st;
	struct stat opened;
	g_autofree gchar *sum = NULL;
	guint64 size = 0;
	gint flags;
	gint fd;

	*exists = FALSE;
	if (fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW) != 0)
		return errno == ENOENT ? 0 : -1;
	*exists = TRUE;
	if (!S_ISREG(st.st_mode) || st.st_nlink != 1 || (gint64)st.st_size != run->row.size_bytes)
		return 0;
	/* Not blocking, and the descriptor looked at again: a FIFO put in the
	 * name's place since the stat must not hold the run. */
	fd = openat(dir, name, O_RDONLY | O_NOFOLLOW | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0)
		return errno == ELOOP || errno == ENXIO ? 0 : -1;
	if (fstat(fd, &opened) != 0 || !S_ISREG(opened.st_mode) || opened.st_nlink != 1 ||
	    (gint64)opened.st_size != run->row.size_bytes) {
		close(fd);
		return 0;
	}
	flags = fcntl(fd, F_GETFL);
	if (flags >= 0)
		(void)fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);
	sum = sha256_of_fd(run->c, fd, NULL, &size);
	close(fd);
	if (sum == NULL)
		return -1;
	if (ino != NULL)
		*ino = (guint64)opened.st_ino;
	return g_strcmp0(sum, run->row.sha256) == 0 && (gint64)size == run->row.size_bytes ? 1 : 0;
}

/*
 * A placing row taken up (rule 5): under its own lease, on its volume
 * proven online.  The copy at the final name; else the run's -epub work
 * file placed; else queued again, with no strike.  Nothing is told by an
 * inode alone.
 */
static gboolean
take_up(
	Run     *run,
	GError **error
){
	g_autoptr(GError) local = NULL;
	g_autofree gchar *id = int_text(run->row.id);
	const gchar *params[2];
	gboolean exists = FALSE;
	guint64 ino = 0;
	gint conv;
	gint same;

	set_token(run, run->row.lease);
	run->stage = g_strdup("place");
	run->final_name = g_strdup(run->row.file_name);
	run->guard = axis_volume_guard_acquire(run->self->storage, run->row.copy_volume_id, AXIS_VOLUME_INTENT_WRITE,
		&local);
	if (run->guard == NULL) {
		if (g_error_matches(local, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_READ_ONLY))
			return record_wait(run, "read_only", "place: the disk is read-only", error);
		return record_wait(run, "source_unavailable", "place: the disk is not there", error);
	}
	conv = axis_volume_write_converted_dir(run->guard, NULL, &local);
	if (conv < 0)
		return wait_error(run, local, TRUE, error);
	same = same_file_at(run, conv, run->final_name, NULL, &exists);
	if (same < 0) {
		gint err = errno;

		close(conv);
		return wait_errno(run, err, TRUE, error);
	}
	if (same == 1) {
		/* The copy, renamed before the stop: the folder flushed, and ready. */
		gboolean flushed = axis_volume_write_flush_dir(run->guard, conv);

		close(conv);
		if (!flushed)
			return wait_errno(run, EIO, TRUE, error);
		run->work = work_area(run->guard, FALSE, NULL);
		remove_work(run, FALSE);
		return make_ready(run, error);
	}
	if (exists && !axis_volume_write_converted_clear(run->guard, conv, run->final_name, NULL, &local)) {
		close(conv);
		if (g_error_matches(local, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED))
			return record_wait(run, "io_error", "place: the entry at the copy's name is neither a file nor a link",
				error);
		return wait_error(run, local, TRUE, error);
	}
	close(conv);
	run->work = work_area(run->guard, FALSE, NULL);
	if (run->work >= 0) {
		same = same_file_at(run, run->work, run->names[EPUB], &ino, &exists);
		if (same < 0)
			return wait_errno(run, errno, TRUE, error);
		if (same == 1) {
			run->inos[EPUB] = ino;
			if (!place(run, FALSE, error))
				return FALSE;
			if (run->stopped || !run->placed)
				return TRUE;
			return make_ready(run, error);
		}
	}
	/* No work file to place: queued again, no strike. */
	remove_work(run, FALSE);
	params[0] = id;
	params[1] = run->lease;
	if (!exec_on_row(run, NULL, "UPDATE book_conversion SET state = 'queued', lease = NULL, sha256 = NULL,"
	        " size_bytes = NULL, file_name = NULL, wait_reason = NULL, wait_detail = NULL, retry_at = NULL"
	        " WHERE id = $1::bigint AND state = 'placing' AND lease = $2::uuid", 2, params, NULL, &local))
		return wait_database(run, local, FALSE, error);
	say(run, "queued again: nothing to place");
	return TRUE;
}

/* The steps of a run after its take. */
static gboolean
run_steps(
	Run     *run,
	GError **error
){
	AxisBooks *self = run->self;
	g_autoptr(GError) local = NULL;
	g_autoptr(AxisRootInfo) root = NULL;
	g_autofree gchar *id = int_text(run->row.id);
	g_autofree gchar *sum = NULL;
	AxisProbeRunResult result;
	AxisBookOutcome outcome;
	const gchar *reason = NULL;
	struct stat st;
	guint64 copied = 0;
	guint64 raw_size = 0;
	gboolean hit = FALSE;
	gboolean from_database = FALSE;
	gint book_fd = -1;
	gint out = -1;
	gint in = -1;
	gint words = -1;
	gint saved = 0;
	gint err = 0;

	g_free(run->stage);
	run->stage = g_strdup("copy");
	/* The book's file, through its volume's guard, for writing beside it. */
	if (g_strcmp0(run->row.file_state, "present") != 0 || g_strcmp0(run->row.root_mode, "keep") != 0)
		return record_wait(run, "source_unavailable", "copy: the book's file is not present", error);
	run->guard = axis_volume_guard_acquire(self->storage, run->row.volume_id, AXIS_VOLUME_INTENT_WRITE, &local);
	if (run->guard == NULL) {
		if (g_error_matches(local, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_READ_ONLY))
			return record_wait(run, "read_only", "copy: the disk is read-only", error);
		if (g_error_matches(local, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_UNAVAILABLE) ||
		    g_error_matches(local, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_FOUND))
			return record_wait(run, "source_unavailable", "copy: the disk is not there", error);
		return wait_error(run, local, FALSE, error);
	}
	run->work = work_area(run->guard, TRUE, &local);
	if (run->work < 0)
		return wait_error(run, local, FALSE, error);
	/* Room: the file and the raw file's limit. */
	if (!room_for(run, (guint64)run->row.file_size + raw_limit((guint64)run->row.file_size), &reason))
		return wait_room(run, reason, (guint64)run->row.file_size + raw_limit((guint64)run->row.file_size), error);

	/* The book's file, read once, whole, into the run's copy. */
	if (!axis_storage_get_root(self->storage, run->row.root_id, &root, &local) || root == NULL ||
	    root->volume_id != run->row.volume_id)
		return record_wait(run, "source_unavailable", "copy: the book's library folder is not known", error);
	switch (axis_storage_open_file_beneath(axis_volume_guard_get_fd(run->guard), root->rel_path, run->row.rel_path,
		&book_fd, &st, &saved)) {
	case AXIS_STORAGE_OPEN_OK:
		break;
	case AXIS_STORAGE_OPEN_MISSING:
	case AXIS_STORAGE_OPEN_INVALID:
	case AXIS_STORAGE_OPEN_NOT_CONTAINED:
		return record_wait(run, "source_unavailable", "copy: the book's file cannot be opened", error);
	default:
		return wait_errno(run, saved != 0 ? saved : EIO, FALSE, error);
	}
	out = create_work(run, SOURCE, &local);
	if (out < 0) {
		close(book_fd);
		return wait_error(run, local, FALSE, error);
	}
	{
		g_autoptr(GChecksum) checksum = g_checksum_new(G_CHECKSUM_SHA256);
		g_autofree guint8 *buffer = g_malloc(COPY_CHUNK);

		for (;;) {
			gssize n;

			if (fails_here(run->c, "read", &err)) {
				n = -1;
			} else {
				n = read(book_fd, buffer, COPY_CHUNK);
				if (n < 0 && errno == EINTR)
					continue;
				if (n < 0)
					err = errno;
			}
			if (n > 0 && (fails_here(run->c, "write", &err) || !write_all(out, buffer, (gsize)n))) {
				if (err == 0)
					err = errno;
				n = -1;
			}
			if (n < 0) {
				close(book_fd);
				close(out);
				return wait_errno(run, err != 0 ? err : EIO, FALSE, error);
			}
			if (n == 0)
				break;
			g_checksum_update(checksum, buffer, (gsize)n);
			copied += (guint64)n;
		}
		if (fails_here(run->c, "flush", &err) || fsync(out) != 0) {
			if (err == 0)
				err = errno;
			close(book_fd);
			close(out);
			return wait_errno(run, err, FALSE, error);
		}
		sum = g_strdup(g_checksum_get_string(checksum));
	}
	close(out);
	out = -1;
	/* The file's identity, on the same descriptor. */
	if (fstat(book_fd, &st) != 0) {
		err = errno;
		close(book_fd);
		return wait_errno(run, err, FALSE, error);
	}
	close(book_fd);
	book_fd = -1;
	g_free(run->seen_sha256);
	run->seen_sha256 = g_strdup(sum);
	if (run->row.file_sha256 != NULL && strcmp(run->row.file_sha256, sum) != 0)
		return record_failed(run, "source_changed", NULL, -1, NULL, 0, error);
	{
		g_autofree gchar *file = int_text(run->row.book_file_id);
		g_autofree gchar *dev = int_text((gint64)st.st_dev);
		g_autofree gchar *ino = int_text((gint64)st.st_ino);
		g_autofree gchar *size = int_text((gint64)copied);
		g_autofree gchar *ctime = int_text((gint64)st.st_ctim.tv_sec * G_GINT64_CONSTANT(1000000000) +
			st.st_ctim.tv_nsec);
		g_autofree gchar *mtime = int_text((gint64)st.st_mtim.tv_sec * G_GINT64_CONSTANT(1000000000) +
			st.st_mtim.tv_nsec);
		g_autoptr(AxisDbResult) found = NULL;
		const gchar *params[9];
		const gchar *fill[2];
		AxisDbConn *conn;
		gboolean recorded = FALSE;

		fill[0] = sum;
		fill[1] = file;
		params[0] = id;
		params[1] = run->lease;
		params[2] = sum;
		params[3] = dev;
		params[4] = ino;
		params[5] = size;
		params[6] = ctime;
		params[7] = mtime;
		params[8] = file;
		if (fails_here(run->c, "db-copy", &err)) {
			g_set_error_literal(&local, G_IO_ERROR, G_IO_ERROR_FAILED, "the database refused the copy (a test's)");
			return wait_database(run, local, FALSE, error);
		}
		conn = axis_db_pool_acquire(self->pool, &local);
		if (conn == NULL)
			return wait_database(run, local, FALSE, error);
		/* A file with no SHA-256 recorded gets this one; the trigger leaves
		 * that write alone.  Then the file's must be the copy's. */
		if (axis_db_conn_begin(conn, &local) &&
		    axis_db_conn_exec(conn, "UPDATE book_file SET sha256 = $1 WHERE id = $2::bigint AND sha256 IS NULL", 2,
		        fill, NULL, &local) &&
		    axis_db_conn_exec(conn, "UPDATE book_conversion SET source_sha256 = $3, source_device = $4::bigint,"
		        " source_inode = $5::bigint, source_size = $6::bigint, source_ctime_ns = $7::bigint,"
		        " source_mtime_ns = $8::bigint, stage = 'convert'"
		        " WHERE id = $1::bigint AND state = 'running' AND lease = $2::uuid"
		        " AND (SELECT sha256 FROM book_file WHERE id = $9::bigint) = $3 RETURNING 1", 9, params, &found, &local) &&
		    axis_db_conn_commit(conn, &local)) {
			recorded = TRUE;
			hit = axis_db_result_get_n_rows(found) > 0;
		} else {
			axis_db_conn_rollback(conn, NULL);
		}
		axis_db_pool_release(self->pool, conn);
		if (!recorded)
			return wait_database(run, local, FALSE, error);
		if (!hit) {
			Row now;
			gboolean ours;

			/* Superseded under it, or the file's SHA-256 another. */
			if (!row_load(self, run->row.id, &now, &local))
				return wait_database(run, local, FALSE, error);
			ours = g_strcmp0(now.state, "running") == 0 && g_strcmp0(now.lease, run->lease) == 0;
			row_clear(&now);
			if (ours)
				return record_failed(run, "source_changed", NULL, -1, NULL, 0, error);
			remove_work(run, FALSE);
			say(run, "ended by the other job");
			return TRUE;
		}
	}
	g_free(run->stage);
	run->stage = g_strdup("convert");
	if (!go_on(run, "copied"))
		return TRUE;

	/* The converter, on the run's copy, into the raw file. */
	out = create_work(run, RAW, &local);
	if (out < 0)
		return wait_error(run, local, FALSE, error);
	in = open_work(run, SOURCE);
	if (in < 0) {
		err = errno;
		close(out);
		return wait_errno(run, err, FALSE, error);
	}
	{
		AxisBookHelperRun helper;

		axis_book_helper_run_init(&helper, AXIS_BOOK_HELPER_CONVERT, run->folder, NULL, in, out, -1, copied);
		helper.spec.cancellable = run->cancellable;
		axis_probe_run(&helper.spec, &result);
		axis_book_helper_run_clear(&helper);
	}
	close(in);
	close(out);
	/* The source copy goes when the converter ends, whatever it gave. */
	{
		g_autoptr(GError) gone = NULL;

		if (axis_volume_write_unlink_work(run->guard, run->work, run->names[SOURCE], run->inos[SOURCE], NULL, &gone))
			run->inos[SOURCE] = 0;
	}
	axis_book_helper_outcome(AXIS_BOOK_HELPER_CONVERT, &result, &outcome);
	if (outcome.kind != AXIS_BOOK_OUTCOME_GO_ON) {
		gboolean ok = record_outcome(run, AXIS_BOOK_HELPER_CONVERT, &outcome, &result, error);

		axis_probe_run_result_clear(&result);
		return ok;
	}
	axis_probe_run_result_clear(&result);
	if (fstatat(run->work, run->names[RAW], &st, AT_SYMLINK_NOFOLLOW) != 0 || !S_ISREG(st.st_mode))
		return wait_errno(run, errno != 0 ? errno : EIO, FALSE, error);
	raw_size = (guint64)st.st_size;
	if (!begin_stage(run, "normalise", &hit, &local))
		return wait_database(run, local, FALSE, error);
	if (!hit) {
		remove_work(run, FALSE);
		say(run, "ended by the other job");
		return TRUE;
	}
	if (!go_on(run, "converted"))
		return TRUE;

	/* Room again, then the normaliser, with the words on descriptor 5. */
	if (!room_for(run, epub_limit(raw_size), &reason))
		return wait_room(run, reason, epub_limit(raw_size), error);
	words = words_pipe(run, &from_database, &local);
	if (words < 0)
		return from_database ? wait_database(run, local, FALSE, error) : wait_error(run, local, FALSE, error);
	out = create_work(run, EPUB, &local);
	if (out < 0) {
		close(words);
		return wait_error(run, local, FALSE, error);
	}
	in = open_work(run, RAW);
	if (in < 0) {
		err = errno;
		close(words);
		close(out);
		return wait_errno(run, err, FALSE, error);
	}
	{
		AxisBookHelperRun helper;

		axis_book_helper_run_init(&helper, AXIS_BOOK_HELPER_NORMALISE, run->folder, NULL, in, out, words, raw_size);
		helper.spec.cancellable = run->cancellable;
		axis_probe_run(&helper.spec, &result);
		axis_book_helper_run_clear(&helper);
	}
	close(in);
	close(words);
	/* The raw file goes when the normaliser ends. */
	{
		g_autoptr(GError) gone = NULL;

		if (axis_volume_write_unlink_work(run->guard, run->work, run->names[RAW], run->inos[RAW], NULL, &gone))
			run->inos[RAW] = 0;
	}
	axis_book_helper_outcome(AXIS_BOOK_HELPER_NORMALISE, &result, &outcome);
	if (outcome.kind != AXIS_BOOK_OUTCOME_GO_ON) {
		gboolean ok;

		/* Descriptor 4's file is discarded on any exit but 0. */
		close(out);
		ok = record_outcome(run, AXIS_BOOK_HELPER_NORMALISE, &outcome, &result, error);
		axis_probe_run_result_clear(&result);
		return ok;
	}
	read_counts(run, &result);
	axis_probe_run_result_clear(&result);

	/* The daemon's check: the new EPUB flushed, then read by the unchanged
	 * reader through a source that records every failed read. */
	if (!begin_stage(run, "check", &hit, &local)) {
		close(out);
		return wait_database(run, local, FALSE, error);
	}
	if (!hit) {
		close(out);
		remove_work(run, FALSE);
		say(run, "ended by the other job");
		return TRUE;
	}
	if (fails_here(run->c, "epub-flush", &err) || fsync(out) != 0) {
		if (err == 0)
			err = errno;
		close(out);
		return wait_errno(run, err, FALSE, error);
	}
	step(run->c, "epub-flush");
	close(out);
	out = -1;
	in = open_work(run, EPUB);
	if (in < 0 || fstat(in, &st) != 0) {
		err = errno;
		if (in >= 0)
			close(in);
		return wait_errno(run, err, FALSE, error);
	}
	{
		CheckSource src;
		const gchar *problem = NULL;
		gboolean whole;

		memset(&src, 0, sizeof(src));
		src.source.size = (guint64)st.st_size;
		src.source.read_at = check_read_at;
		src.source.data = &src;
		src.fd = in;
		src.c = run->c;
		whole = axis_book_shown_whole(&src.source, &problem);
		if (src.err != 0) {
			/* A failed read is a wait, never the book's. */
			close(in);
			return wait_errno(run, src.err, FALSE, error);
		}
		if (!whole) {
			close(in);
			g_message("books: the daemon's check refuses the copy of conversion %" G_GINT64_FORMAT ": %s",
				run->row.id, problem != NULL ? problem : "?");
			return record_book(run, AXIS_BOOK_HELPER_NORMALISE, "cannot_normalise", "not_whole", -1, error);
		}
	}
	step(run->c, "check");
	run->sha256 = sha256_of_fd(run->c, in, "check-read", &run->size);
	if (run->sha256 == NULL) {
		err = errno;
		close(in);
		return wait_errno(run, err, FALSE, error);
	}
	close(in);
	if (!go_on(run, "checked"))
		return TRUE;

	/* The place: recorded under the lease, the file's SHA-256 still the
	 * source's. */
	g_free(run->stage);
	run->stage = g_strdup("place");
	run->final_name = g_strdup_printf("%" G_GINT64_FORMAT "-%" G_GINT64_FORMAT ".epub", run->row.book_file_id,
		run->row.id);
	{
		g_autofree gchar *size = int_text((gint64)run->size);
		g_autofree gchar *volume = int_text(axis_volume_guard_get_volume_id(run->guard));
		g_autofree gchar *mends = run->mends >= 0 ? int_text(run->mends) : NULL;
		g_autofree gchar *parts = run->parts >= 0 ? int_text(run->parts) : NULL;
		g_autofree gchar *dropped = run->images_dropped >= 0 ? int_text(run->images_dropped) : NULL;
		const gchar *params[9];

		params[0] = id;
		params[1] = run->lease;
		params[2] = run->sha256;
		params[3] = size;
		params[4] = run->final_name;
		params[5] = volume;
		params[6] = mends;
		params[7] = parts;
		params[8] = dropped;
		if (!exec_on_row(run, "db-place", "UPDATE book_conversion SET state = 'placing', stage = 'place', sha256 = $3,"
		        " size_bytes = $4::bigint, file_name = $5, volume_id = $6::bigint, mends = $7::int, parts = $8::int,"
		        " images_dropped = $9::int WHERE id = $1::bigint AND state = 'running' AND lease = $2::uuid"
		        " AND source_sha256 = (SELECT sha256 FROM book_file WHERE id = book_file_id)", 9, params, &hit, &local))
			return wait_database(run, local, FALSE, error);
	}
	if (!hit) {
		Row now;
		gboolean ours;

		if (!row_load(self, run->row.id, &now, &local))
			return wait_database(run, local, FALSE, error);
		ours = g_strcmp0(now.state, "running") == 0 && g_strcmp0(now.lease, run->lease) == 0;
		row_clear(&now);
		if (ours)
			return record_failed(run, "source_changed", NULL, -1, NULL, 0, error);
		remove_work(run, FALSE);
		say(run, "ended by the other job");
		return TRUE;
	}
	g_free(run->row.state);
	run->row.state = g_strdup("placing");
	if (!go_on(run, "placing"))
		return TRUE;
	if (!place(run, TRUE, error))
		return FALSE;
	if (run->stopped || !run->placed)
		return TRUE;	/* waits, placing */
	if (!go_on(run, "ready-before"))
		return TRUE;
	return make_ready(run, error);
}

gboolean
axis_books_convert_run(
	AxisBooks               *self,
	gint64                   conversion_id,
	gint64                   job_id,
	gboolean                 waited_on,
	GCancellable            *cancellable,
	AxisBooksConvertReport  *report,
	GError                 **error
){
	AxisBooksConvert *c = self->convert;
	g_autoptr(GError) local = NULL;
	g_autofree gchar *detail = NULL;
	g_autofree gchar *problem = NULL;
	Run run;
	gboolean earlier = FALSE;
	gboolean sandbox = FALSE;
	gboolean hit = FALSE;
	gboolean ok;
	gint strike = 0;

	memset(&run, 0, sizeof(run));
	run.self = self;
	run.c = c;
	run.work = -1;
	run.cancellable = cancellable;
	run.job_id = job_id;
	run.report = report;
	g_mutex_lock(&c->run_lock);
	if (!row_load(self, conversion_id, &run.row, error)) {
		g_mutex_unlock(&c->run_lock);
		return FALSE;
	}
	if (!run.row.exists || g_strcmp0(run.row.state, "ready") == 0 || g_strcmp0(run.row.state, "failed") == 0 ||
	    g_strcmp0(run.row.state, "superseded") == 0) {
		say(&run, "ended already");
		ok = TRUE;
		goto out;
	}
	if (g_strcmp0(run.row.state, "queued") == 0 && !run.row.retry_due && !waited_on) {
		say(&run, "waits until its time");
		ok = TRUE;
		goto out;
	}
	if (g_strcmp0(run.row.state, "placing") == 0) {
		ok = take_up(&run, error);
		goto out;
	}
	if (g_strcmp0(run.row.state, "running") == 0) {
		g_mutex_lock(&c->lock);
		/* Looked up only: the token goes when the take has committed, so a
		 * database error before it is never a strike later. */
		earlier = !g_hash_table_contains(c->unrecorded, run.row.lease);
		g_mutex_unlock(&c->lock);
	}
	run.folder = converter_dir(self);

	/* The helpers, of this build. */
	if (!read_versions(self, run.folder, &run.v, &detail, &sandbox)) {
		g_mutex_lock(&c->lock);
		g_free(c->versions_problem);
		c->versions_problem = g_strdup(detail);
		g_mutex_unlock(&c->lock);
		ok = record_wait(&run, "not_started", detail, error);
		goto out;
	}
	g_mutex_lock(&c->lock);
	g_clear_pointer(&c->versions_problem, g_free);
	g_mutex_unlock(&c->lock);

	/* A run that ended with an earlier start of the daemon: a strike,
	 * interrupted, once the self-tests at this start have passed. */
	if (earlier) {
		if (!self_test(self, run.folder, AXIS_BOOK_HELPER_CONVERT, FALSE, &problem) ||
		    !self_test(self, run.folder, AXIS_BOOK_HELPER_NORMALISE, FALSE, &problem)) {
			ok = record_wait(&run, "converter_fault", problem, error);
			goto out;
		}
		if (run.row.strikes + 1 >= 3) {
			g_free(run.stage);
			run.stage = g_strdup(run.row.stage);
			ok = record_failed(&run, "interrupted", NULL, -1, NULL, 1, error);
			goto out;
		}
		strike = 1;
	}

	/* The take: a new token, the stage copy, the versions. */
	{
		g_autofree gchar *lease = g_uuid_string_random();
		g_autofree gchar *id = int_text(conversion_id);
		g_autofree gchar *job = job_id > 0 ? int_text(job_id) : NULL;
		g_autofree gchar *converter = int_text(run.v.converter);
		g_autofree gchar *normaliser = int_text(run.v.normaliser);
		g_autofree gchar *strikes = g_strdup_printf("%d", strike);
		const gchar *params[11];

		params[0] = id;
		params[1] = run.row.state;
		params[2] = run.row.lease;
		params[3] = lease;
		params[4] = job;
		params[5] = run.v.axis;
		params[6] = converter;
		params[7] = run.v.libmobi;
		params[8] = normaliser;
		params[9] = strikes;
		params[10] = strike > 0 ? "interrupted" : NULL;
		if (!exec_on_row(&run, "db-take", "UPDATE book_conversion SET state = 'running', lease = $4::uuid,"
		        " takes = takes + 1, wait_reason = NULL, wait_detail = NULL, retry_at = NULL, stage = 'copy',"
		        " job_id = coalesce($5::bigint, job_id), axis_version = $6, converter_version = $7::int,"
		        " libmobi_version = $8, normaliser_version = $9::int, strikes = strikes + $10::int,"
		        " signal_name = coalesce($11, signal_name), started_at = now(), mends = NULL, parts = NULL,"
		        " images_dropped = NULL, exit_code = NULL"
		        " WHERE id = $1::bigint AND state = $2 AND lease IS NOT DISTINCT FROM $3::uuid", 11, params, &hit,
		        error)) {
			ok = FALSE;
			goto out;
		}
		if (!hit) {
			say(&run, "ended by the other job");
			ok = TRUE;
			goto out;
		}
		forget_unrecorded(&run);
		set_token(&run, lease);
		g_free(run.row.state);
		run.row.state = g_strdup("running");
		run.row.strikes += strike;
		g_free(run.row.lease);
		run.row.lease = g_strdup(lease);
	}
	if (!go_on(&run, "taken")) {
		ok = TRUE;
		goto out;
	}
	ok = run_steps(&run, error);
out:
	run_clear(&run);
	g_mutex_unlock(&c->run_lock);
	return ok;
}

void
axis_books_convert_report_clear(AxisBooksConvertReport *report)
{
	g_clear_pointer(&report->outcome, g_free);
}

/* ── books.convert-check ────────────────────────────────────────── */

/* The conversions of the rows of @sql (their id first) get a background
 * job. */
static gboolean
enqueue_each(
	AxisDbConn   *conn,
	const gchar  *sql,
	guint         n,
	const gchar **params,
	guint        *count,
	GError      **error
){
	g_autoptr(AxisDbResult) result = NULL;
	guint i;

	if (!axis_db_conn_exec(conn, sql, n, params, &result, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		gint64 id = 0;

		axis_db_result_get_int64(result, i, 0, &id);
		if (!enqueue(conn, id, FALSE, AXIS_BOOKS_CONVERT_PRIORITY_CHECK, error))
			return FALSE;
		(*count)++;
	}
	return TRUE;
}

#define NO_JOB_SQL \
	" NOT EXISTS (SELECT 1 FROM job j WHERE j.dedupe_key IN ('books.convert:' || c.id, 'books.convert-now:' || c.id)" \
	"  AND j.state IN ('queued', 'running'))"
#define FAMILY_SQL "bf.format IN ('mobi', 'azw', 'azw3')"
#define KEPT_SQL \
	" FROM book_file bf JOIN library_file lf ON lf.id = bf.file_id JOIN library_root r ON r.id = lf.root_id" \
	" WHERE " FAMILY_SQL " AND lf.state = 'present' AND r.mode = 'keep'"

/* The waits for read_only whose disk is no longer mounted read-only: their
 * time is now. */
static gboolean
read_only_over(
	AxisBooks   *self,
	AxisDbConn  *conn,
	GError     **error
){
	g_autoptr(AxisDbResult) result = NULL;
	guint i;

	if (!axis_db_conn_exec(conn, "SELECT DISTINCT coalesce(c.volume_id, r.volume_id) FROM book_conversion c"
	        " JOIN book_file bf ON bf.id = c.book_file_id JOIN library_file lf ON lf.id = bf.file_id"
	        " JOIN library_root r ON r.id = lf.root_id"
	        " WHERE c.state IN ('queued', 'placing') AND c.wait_reason = 'read_only' AND c.retry_at > now()", 0, NULL,
	        &result, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		g_autoptr(AxisVolumeGuard) guard = NULL;
		g_autofree gchar *volume = NULL;
		const gchar *params[1];
		gint64 id = 0;

		axis_db_result_get_int64(result, i, 0, &id);
		guard = axis_volume_guard_acquire(self->storage, id, AXIS_VOLUME_INTENT_WRITE, NULL);
		if (guard == NULL)
			continue;
		volume = int_text(id);
		params[0] = volume;
		if (!axis_db_conn_exec(conn, "UPDATE book_conversion c SET retry_at = now() FROM book_file bf, library_file lf,"
		        " library_root r WHERE bf.id = c.book_file_id AND lf.id = bf.file_id AND r.id = lf.root_id"
		        " AND c.state IN ('queued', 'placing') AND c.wait_reason = 'read_only'"
		        " AND coalesce(c.volume_id, r.volume_id) = $1::bigint", 1, params, NULL, error))
			return FALSE;
	}
	return TRUE;
}

/* Remakes and retries, at books.convert_remakes_per_hour. */
static gboolean
remakes(
	AxisBooks                    *self,
	AxisDbConn                   *conn,
	AxisBooksConvertCheckReport  *report,
	GError                      **error
){
	g_autoptr(AxisDbResult) done = NULL;
	g_autoptr(AxisDbResult) ready = NULL;
	g_autoptr(AxisDbResult) failed = NULL;
	g_autofree gchar *folder = converter_dir(self);
	g_autofree gchar *detail = NULL;
	g_autofree gchar *normaliser = NULL;
	const gchar *params[1];
	gboolean sandbox = FALSE;
	gint64 budget = setting_int(self, AXIS_BOOKS_SETTING_REMAKES, 20);
	gint64 made = 0;
	Versions v;
	guint i;

	if (!axis_db_conn_exec(conn, "SELECT count(*) FROM book_conversion c WHERE c.created_at > now() - interval '1 hour'"
	        " AND EXISTS (SELECT 1 FROM book_conversion o WHERE o.book_file_id = c.book_file_id AND o.id < c.id"
	        "  AND (o.state IN ('ready', 'failed') OR (o.state = 'superseded' AND o.reason IN ('newer', 'gone'))))", 0,
	        NULL, &done, error))
		return FALSE;
	axis_db_result_get_int64(done, 0, 0, &made);
	budget -= made;
	if (budget <= 0)
		return TRUE;
	/* The running versions; none known, no remake. */
	if (!read_versions(self, folder, &v, &detail, &sandbox))
		return TRUE;
	normaliser = int_text(v.normaliser);
	params[0] = normaliser;
	if (!axis_db_conn_exec(conn, "SELECT c.book_file_id, c.id FROM book_conversion c"
	        " JOIN book_file bf ON bf.id = c.book_file_id JOIN library_file lf ON lf.id = bf.file_id WHERE c.state = 'ready' AND lf.state = 'present'"
	        " AND c.normaliser_version <> $1::int AND NOT EXISTS (SELECT 1 FROM book_conversion o"
	        "  WHERE o.book_file_id = c.book_file_id AND o.state IN ('queued', 'running', 'placing'))"
	        " ORDER BY c.id LIMIT 500", 1, params, &ready, error)) {
		versions_clear(&v);
		return FALSE;
	}
	for (i = 0; i < axis_db_result_get_n_rows(ready) && budget > 0; i++) {
		g_autoptr(AxisDbResult) row = NULL;
		g_autofree gchar *file = NULL;
		const gchar *one[1];
		gint64 id = 0;

		gboolean allowed = FALSE;
		gint64 copy = 0;

		axis_db_result_get_int64(ready, i, 0, &id);
		axis_db_result_get_int64(ready, i, 1, &copy);
		/* Rule 4 for the file's latest failed row since this copy, as for the
		 * failed rows below. */
		if (!retry_allowed(conn, id, copy, &v, &allowed, error)) {
			versions_clear(&v);
			return FALSE;
		}
		if (!allowed)
			continue;
		file = int_text(id);
		one[0] = file;
		if (!axis_db_conn_exec(conn, "INSERT INTO book_conversion (book_file_id) VALUES ($1::bigint)"
		        " ON CONFLICT (book_file_id) WHERE state IN ('queued', 'running', 'placing') DO NOTHING RETURNING id", 1,
		        one, &row, error)) {
			versions_clear(&v);
			return FALSE;
		}
		if (axis_db_result_get_n_rows(row) == 0)
			continue;
		axis_db_result_get_int64(row, 0, 0, &id);
		if (!enqueue(conn, id, FALSE, AXIS_BOOKS_CONVERT_PRIORITY_CHECK, error)) {
			versions_clear(&v);
			return FALSE;
		}
		report->remakes++;
		budget--;
	}
	/* The files whose latest failed row does not stop a new conversion. */
	if (budget > 0 && !axis_db_conn_exec(conn, "SELECT bf.id" KEPT_SQL
	        " AND NOT EXISTS (SELECT 1 FROM book_conversion c WHERE c.book_file_id = bf.id"
	        "  AND c.state IN ('queued', 'running', 'placing', 'ready'))"
	        " AND EXISTS (SELECT 1 FROM book_conversion c WHERE c.book_file_id = bf.id AND c.state = 'failed')"
	        " ORDER BY bf.id LIMIT 500", 0, NULL, &failed, error)) {
		versions_clear(&v);
		return FALSE;
	}
	for (i = 0; failed != NULL && i < axis_db_result_get_n_rows(failed) && budget > 0; i++) {
		gboolean allowed = FALSE;
		gint64 file = 0;
		gint64 id = 0;

		axis_db_result_get_int64(failed, i, 0, &file);
		if (!retry_allowed(conn, file, 0, &v, &allowed, error) ||
		    (allowed && !make_conversion(conn, file, FALSE, AXIS_BOOKS_CONVERT_PRIORITY_CHECK, &id, error))) {
			versions_clear(&v);
			return FALSE;
		}
		if (id > 0) {
			report->remakes++;
			budget--;
		}
	}
	versions_clear(&v);
	return TRUE;
}

/* The rows of "The tidy": old failed rows but each file's latest, and old
 * superseded rows once their file is gone. */
static gboolean
old_rows(
	AxisBooks                    *self,
	AxisDbConn                   *conn,
	AxisBooksConvertCheckReport  *report,
	GError                      **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(AxisDbResult) old = NULL;
	guint i;

	if (!axis_db_conn_exec(conn, "DELETE FROM book_conversion c WHERE c.state = 'failed'"
	        " AND c.ended_at < now() - interval '" G_STRINGIFY(AXIS_BOOKS_CONVERT_KEEP_DAYS) " days'"
	        " AND EXISTS (SELECT 1 FROM book_conversion n WHERE n.book_file_id = c.book_file_id AND n.state = 'failed'"
	        "  AND n.id > c.id)", 0, NULL, &result, error))
		return FALSE;
	report->deleted += (guint)MAX(axis_db_result_get_affected_rows(result), 0);
	if (!axis_db_conn_exec(conn, "SELECT c.id, coalesce(c.volume_id, 0), c.file_name FROM book_conversion c"
	        " WHERE c.state = 'superseded'"
	        " AND c.ended_at < now() - interval '" G_STRINGIFY(AXIS_BOOKS_CONVERT_KEEP_DAYS) " days'"
	        " ORDER BY c.id LIMIT " G_STRINGIFY(CHECK_BATCH), 0, NULL, &old, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(old); i++) {
		const gchar *name = axis_db_result_is_null(old, i, 2) ? NULL : axis_db_result_get_text(old, i, 2);
		g_autofree gchar *id_text = NULL;
		const gchar *params[1];
		gint64 id = 0;
		gint64 volume = 0;
		gboolean gone = name == NULL;

		axis_db_result_get_int64(old, i, 0, &id);
		axis_db_result_get_int64(old, i, 1, &volume);
		if (!gone && volume > 0) {
			g_autoptr(AxisVolumeGuard) guard = axis_volume_guard_acquire(self->storage, volume,
				AXIS_VOLUME_INTENT_READ, NULL);
			struct stat st;

			/* Decided only on a volume proven online. */
			if (guard == NULL)
				continue;
			{
				gint dir = openat(axis_volume_guard_get_fd(guard), AXIS_VOLUME_CONVERTED_DIR, O_RDONLY | O_DIRECTORY |
					O_NOFOLLOW | O_CLOEXEC);

				if (dir < 0)
					gone = errno == ENOENT;
				else {
					gone = fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW) != 0 && errno == ENOENT;
					close(dir);
				}
			}
		} else if (!gone) {
			gone = TRUE;	/* its volume was removed from Axis */
		}
		if (!gone)
			continue;
		id_text = int_text(id);
		params[0] = id_text;
		if (!axis_db_conn_exec(conn, "DELETE FROM book_conversion WHERE id = $1::bigint AND state = 'superseded'", 1,
		        params, NULL, error))
			return FALSE;
		report->deleted++;
	}
	return TRUE;
}

/* The tidy of one volume's .axis-converted: a copy of no placing or ready
 * row goes after the grace time, while it is the file listed; a name of any
 * other form stays, and is listed. */
static gboolean
tidy_volume(
	AxisBooks                    *self,
	AxisDbConn                   *conn,
	AxisVolumeGuard              *guard,
	const gchar                  *started,
	AxisBooksConvertCheckReport  *report,
	GError                      **error
){
	AxisBooksConvert *c = self->convert;
	gint64 volume_id = axis_volume_guard_get_volume_id(guard);
	g_autofree gchar *volume = int_text(volume_id);
	g_autofree gchar *prefix = g_strdup_printf("%s/", volume);
	g_autoptr(GHashTable) listed = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	const gchar *params[4];
	GHashTableIter iter;
	gpointer key;
	struct dirent *entry;
	DIR *listing;
	gint dir;
	gint64 now_us = g_get_monotonic_time();
	gint64 grace_us;
	gboolean ok = TRUE;

	g_mutex_lock(&c->lock);
	grace_us = c->grace_s * G_USEC_PER_SEC;
	g_mutex_unlock(&c->lock);
	dir = openat(axis_volume_guard_get_fd(guard), AXIS_VOLUME_CONVERTED_DIR, O_RDONLY | O_DIRECTORY | O_NOFOLLOW |
		O_CLOEXEC);
	if (dir < 0 && errno != ENOENT)
		return TRUE;	/* nothing decided from what could not be read */
	if (dir >= 0) {
		gint copy = dup(dir);

		listing = copy >= 0 ? fdopendir(copy) : NULL;
		if (listing == NULL) {
			if (copy >= 0)
				close(copy);
			close(dir);
			return TRUE;
		}
		while (ok && (entry = readdir(listing)) != NULL) {
			struct stat st;

			if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
				continue;
			if (fstatat(dir, entry->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0)
				continue;
			if (S_ISREG(st.st_mode) && axis_volume_write_converted_name_valid(entry->d_name)) {
				g_autoptr(AxisDbResult) named = NULL;
				g_autofree gchar *seen_key = g_strdup_printf("%s%s", prefix, entry->d_name);
				Seen *seen;

				params[0] = volume;
				params[1] = entry->d_name;
				if (!axis_db_conn_exec(conn, "SELECT 1 FROM book_conversion WHERE volume_id = $1::bigint"
				        " AND file_name = $2 AND state IN ('placing', 'ready')", 2, params, &named, error)) {
					ok = FALSE;
					break;
				}
				if (axis_db_result_get_n_rows(named) > 0)
					continue;
				g_hash_table_add(listed, g_strdup(seen_key));
				g_mutex_lock(&c->lock);
				seen = g_hash_table_lookup(c->seen, seen_key);
				if (seen == NULL || seen->ino != (guint64)st.st_ino || seen->size != (guint64)st.st_size) {
					seen = g_new0(Seen, 1);
					seen->ino = (guint64)st.st_ino;
					seen->size = (guint64)st.st_size;
					seen->first_us = now_us;
					g_hash_table_replace(c->seen, g_strdup(seen_key), seen);
					seen = NULL;
				}
				g_mutex_unlock(&c->lock);
				if (seen != NULL && now_us - seen->first_us >= grace_us) {
					g_autoptr(GError) local = NULL;
					gboolean removed = FALSE;

					if (axis_volume_write_converted_remove(guard, dir, entry->d_name, (guint64)st.st_ino,
					        (guint64)st.st_size, &removed, &local)) {
						if (removed)
							report->removed++;
						g_mutex_lock(&c->lock);
						g_hash_table_remove(c->seen, seen_key);
						g_mutex_unlock(&c->lock);
					} else {
						g_message("books: a copy of no conversion stays in .axis-converted for now: %s",
							local->message);
					}
				}
			} else {
				g_autoptr(GString) stored = g_string_new(NULL);
				g_autofree gchar *size = int_text((gint64)st.st_size);

				axis_library_name_encode(stored, entry->d_name, strlen(entry->d_name));
				params[0] = volume;
				params[1] = stored->str;
				params[2] = size;
				if (stored->len > 0 && stored->len <= 1020 &&
				    !axis_db_conn_exec(conn, "INSERT INTO book_converted_leftover (volume_id, name, size)"
				        " VALUES ($1::bigint, $2, $3::bigint) ON CONFLICT (volume_id, name) DO UPDATE"
				        " SET size = EXCLUDED.size, last_seen_at = now()", 3, params, NULL, error))
					ok = FALSE;
			}
		}
		closedir(listing);
		close(dir);
	}
	/* What the listing no longer holds is forgotten. */
	g_mutex_lock(&c->lock);
	g_hash_table_iter_init(&iter, c->seen);
	while (g_hash_table_iter_next(&iter, &key, NULL)) {
		if (g_str_has_prefix(key, prefix) && !g_hash_table_contains(listed, key))
			g_hash_table_iter_remove(&iter);
	}
	g_mutex_unlock(&c->lock);
	if (!ok)
		return FALSE;
	params[0] = volume;
	params[1] = started;
	return axis_db_conn_exec(conn, "DELETE FROM book_converted_leftover WHERE volume_id = $1::bigint"
		" AND last_seen_at < $2::timestamptz", 2, params, NULL, error);
}

void
axis_books_convert_started(AxisBooks *self)
{
	g_autoptr(GError) error = NULL;
	AxisDbConn *conn;

	if (self == NULL || self->pool == NULL)
		return;
	conn = axis_db_pool_acquire(self->pool, &error);
	if (conn != NULL) {
		AxisJobSpec spec;
		gint64 job = 0;
		gboolean created = FALSE;

		memset(&spec, 0, sizeof(spec));
		spec.kind = AXIS_BOOKS_CONVERT_CHECK_KIND;
		spec.queue = AXIS_JOB_MAINTENANCE_QUEUE;
		spec.dedupe_key = "books.convert-check:start";
		spec.max_attempts = 1;
		(void)axis_job_enqueue(conn, &spec, &job, &created, &error);
		axis_db_pool_release(self->pool, conn);
	}
	if (error != NULL)
		g_message("books: the check of the EPUB copies was not queued at start (its schedule runs it later): %s",
			error->message);
}

gboolean
axis_books_convert_check(
	AxisBooks                    *self,
	AxisBooksConvertCheckReport  *report,
	GError                      **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(AxisDbResult) clock = NULL;
	g_autoptr(GPtrArray) volumes = NULL;
	AxisDbConn *conn;
	gboolean ok = FALSE;
	guint i;

	memset(report, 0, sizeof(*report));
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	if (!axis_db_conn_exec(conn, "SELECT clock_timestamp()::text", 0, NULL, &clock, error))
		goto out;
	/* A conversion for each file of the family that has none.  (Not of a
	 * file identification found on disk, stage 3: identification writes
	 * nothing on a disk, and a person asks for its copy on its book's page.) */
	if (setting_on(self, AXIS_BOOKS_SETTING_CONVERT, TRUE)) {
		if (!axis_db_conn_exec(conn, "SELECT bf.id" KEPT_SQL " AND bf.came <> 'identification'"
		        " AND NOT EXISTS (SELECT 1 FROM book_conversion c WHERE c.book_file_id = bf.id"
		        "  AND c.state IN ('queued', 'running', 'placing', 'ready', 'failed'))"
		        " ORDER BY bf.id LIMIT " G_STRINGIFY(CHECK_BATCH), 0, NULL, &result, error))
			goto out;
		for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
			gint64 file = 0;
			gint64 id = 0;

			axis_db_result_get_int64(result, i, 0, &file);
			if (!make_conversion(conn, file, FALSE, AXIS_BOOKS_CONVERT_PRIORITY_CHECK, &id, error))
				goto out;
			if (id > 0)
				report->made++;
		}
		if (!remakes(self, conn, report, error))
			goto out;
	}
	if (!read_only_over(self, conn, error))
		goto out;
	/* A job for each conversion that has none and whose time has come. */
	if (!enqueue_each(conn, "SELECT c.id FROM book_conversion c WHERE"
	        " ((c.state IN ('queued', 'placing') AND (c.retry_at IS NULL OR c.retry_at <= now())) OR c.state = 'running')"
	        " AND" NO_JOB_SQL " ORDER BY c.id LIMIT " G_STRINGIFY(CHECK_BATCH), 0, NULL, &report->queued, error))
		goto out;
	if (!old_rows(self, conn, report, error))
		goto out;
	/* .axis-converted, on each volume proven online. */
	volumes = axis_storage_list_volumes(self->storage);
	for (i = 0; volumes != NULL && i < volumes->len; i++) {
		AxisVolumeInfo *info = g_ptr_array_index(volumes, i);
		g_autoptr(AxisVolumeGuard) guard = axis_volume_guard_acquire(self->storage, info->id,
			AXIS_VOLUME_INTENT_WRITE, NULL);

		if (guard == NULL)
			continue;
		if (!tidy_volume(self, conn, guard, axis_db_result_get_text(clock, 0, 0), report, error))
			goto out;
	}
	ok = TRUE;
out:
	axis_db_pool_release(self->pool, conn);
	return ok;
}

/* ── The copy's uses ────────────────────────────────────────────── */

static gboolean
supersede(
	AxisBooks    *self,
	gint64        id,
	const gchar  *reason
){
	g_autoptr(GError) error = NULL;
	g_autofree gchar *id_text = int_text(id);
	const gchar *params[2];

	params[0] = id_text;
	params[1] = reason;
	if (!axis_db_pool_exec(self->pool, "UPDATE book_conversion SET state = 'superseded', reason = $2, ended_at = now()"
	        " WHERE id = $1::bigint AND state = 'ready'", 2, params, NULL, &error)) {
		g_message("books: conversion %" G_GINT64_FORMAT " could not be marked %s: %s", id, reason, error->message);
		return FALSE;
	}
	g_info("books: the copy of conversion %" G_GINT64_FORMAT " is not used again: %s", id, reason);
	return TRUE;
}

gint
axis_books_convert_open_copy(
	AxisBooks            *self,
	gint64                book_file_id,
	gint64               *conversion_id,
	struct stat          *st,
	AxisBooksCopyStatus  *status,
	gboolean             *unavailable,
	GError              **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autoptr(AxisVolumeGuard) copy_guard = NULL;
	g_autoptr(AxisRootInfo) root = NULL;
	g_autoptr(GError) local = NULL;
	g_autofree gchar *file = int_text(book_file_id);
	const gchar *params[1];
	const gchar *source_sha256;
	const gchar *file_sha256;
	const gchar *name;
	const gchar *rel_path;
	struct stat book_st;
	gint64 id = 0;
	gint64 size = 0;
	gint64 copy_volume = 0;
	gint64 recorded[5] = { -1, -1, -1, -1, -1 };
	gint64 root_id = 0;
	gint64 volume = 0;
	gint book_fd = -1;
	gint dir;
	gint fd;
	gint saved = 0;
	guint k;

	*conversion_id = 0;
	*status = AXIS_BOOKS_COPY_NONE;
	*unavailable = FALSE;
	params[0] = file;
	if (!axis_db_pool_exec(self->pool, "SELECT c.id, c.source_sha256, bf.sha256, c.file_name, c.size_bytes, c.volume_id,"
	        " c.source_device, c.source_inode, c.source_size, c.source_ctime_ns, c.source_mtime_ns, lf.state,"
	        " lf.rel_path, lf.root_id, r.volume_id"
	        " FROM book_conversion c JOIN book_file bf ON bf.id = c.book_file_id"
	        " JOIN library_file lf ON lf.id = bf.file_id JOIN library_root r ON r.id = lf.root_id"
	        " WHERE c.book_file_id = $1::bigint AND c.state = 'ready'", 1, params, &result, error))
		return -1;
	if (axis_db_result_get_n_rows(result) == 0)
		return -1;
	axis_db_result_get_int64(result, 0, 0, &id);
	*conversion_id = id;
	source_sha256 = axis_db_result_get_text(result, 0, 1);
	file_sha256 = axis_db_result_is_null(result, 0, 2) ? NULL : axis_db_result_get_text(result, 0, 2);
	name = axis_db_result_get_text(result, 0, 3);
	axis_db_result_get_int64(result, 0, 4, &size);
	axis_db_result_get_int64(result, 0, 5, &copy_volume);
	for (k = 0; k < 5; k++) {
		if (!axis_db_result_is_null(result, 0, 6 + k))
			axis_db_result_get_int64(result, 0, 6 + k, &recorded[k]);
	}
	rel_path = axis_db_result_get_text(result, 0, 12);
	axis_db_result_get_int64(result, 0, 13, &root_id);
	axis_db_result_get_int64(result, 0, 14, &volume);

	/* 1. ready, made from the file's recorded SHA-256. */
	if (file_sha256 == NULL || g_strcmp0(source_sha256, file_sha256) != 0) {
		supersede(self, id, "source_changed");
		*status = AXIS_BOOKS_COPY_CHANGED;
		return -1;
	}
	/* 2. The book's file present, and open through its volume's guard. */
	*status = AXIS_BOOKS_COPY_FILE_AWAY;
	if (g_strcmp0(axis_db_result_get_text(result, 0, 11), "present") != 0)
		return -1;
	guard = axis_volume_guard_acquire(self->storage, volume, AXIS_VOLUME_INTENT_READ, &local);
	if (guard == NULL) {
		*unavailable = TRUE;
		return -1;
	}
	if (!axis_storage_get_root(self->storage, root_id, &root, NULL) || root == NULL)
		return -1;
	switch (axis_storage_open_file_beneath(axis_volume_guard_get_fd(guard), root->rel_path, rel_path, &book_fd,
		&book_st, &saved)) {
	case AXIS_STORAGE_OPEN_OK:
		break;
	case AXIS_STORAGE_OPEN_MISSING:
	case AXIS_STORAGE_OPEN_INVALID:
	case AXIS_STORAGE_OPEN_NOT_CONTAINED:
		return -1;
	default:
		*unavailable = TRUE;
		return -1;
	}
	/* 3. Its identity, else its SHA-256 read again. */
	if ((gint64)book_st.st_dev != recorded[0] || (gint64)book_st.st_ino != recorded[1] ||
	    (gint64)book_st.st_size != recorded[2] ||
	    (gint64)book_st.st_ctim.tv_sec * G_GINT64_CONSTANT(1000000000) + book_st.st_ctim.tv_nsec != recorded[3] ||
	    (gint64)book_st.st_mtim.tv_sec * G_GINT64_CONSTANT(1000000000) + book_st.st_mtim.tv_nsec != recorded[4]) {
		g_autofree gchar *sum = NULL;

		/* A size that differs is another file: no read of it. */
		if ((gint64)book_st.st_size == recorded[2]) {
			sum = sha256_of_fd(self->convert, book_fd, NULL, NULL);
			if (sum == NULL) {
				close(book_fd);
				*unavailable = TRUE;
				return -1;
			}
		}
		if (sum == NULL || strcmp(sum, source_sha256) != 0) {
			close(book_fd);
			supersede(self, id, "source_changed");
			*status = AXIS_BOOKS_COPY_CHANGED;
			return -1;
		}
		{
			g_autofree gchar *id_text = int_text(id);
			g_autofree gchar *dev = int_text((gint64)book_st.st_dev);
			g_autofree gchar *ino = int_text((gint64)book_st.st_ino);
			g_autofree gchar *bytes = int_text((gint64)book_st.st_size);
			g_autofree gchar *ctime = int_text((gint64)book_st.st_ctim.tv_sec * G_GINT64_CONSTANT(1000000000) +
				book_st.st_ctim.tv_nsec);
			g_autofree gchar *mtime = int_text((gint64)book_st.st_mtim.tv_sec * G_GINT64_CONSTANT(1000000000) +
				book_st.st_mtim.tv_nsec);
			g_autoptr(GError) ignored = NULL;
			const gchar *identity[6];

			identity[0] = id_text;
			identity[1] = dev;
			identity[2] = ino;
			identity[3] = bytes;
			identity[4] = ctime;
			identity[5] = mtime;
			if (!axis_db_pool_exec(self->pool, "UPDATE book_conversion SET source_device = $2::bigint,"
			        " source_inode = $3::bigint, source_size = $4::bigint, source_ctime_ns = $5::bigint,"
			        " source_mtime_ns = $6::bigint WHERE id = $1::bigint AND state = 'ready'", 6, identity, NULL,
			        &ignored))
				g_message("books: the new identity of a book's file is not recorded: %s", ignored->message);
		}
	}
	close(book_fd);

	/* 4. The copy, beneath its volume's .axis-converted, by its name. */
	if (copy_volume != volume) {
		copy_guard = axis_volume_guard_acquire(self->storage, copy_volume, AXIS_VOLUME_INTENT_READ, NULL);
		if (copy_guard == NULL) {
			*unavailable = TRUE;
			return -1;
		}
	}
	dir = openat(axis_volume_guard_get_fd(copy_guard != NULL ? copy_guard : guard), AXIS_VOLUME_CONVERTED_DIR,
		O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	fd = -1;
	if (dir >= 0) {
		fd = openat(dir, name, O_RDONLY | O_NOFOLLOW | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
		saved = errno;
		close(dir);
	} else {
		saved = errno;
	}
	if (fd < 0 && saved != ENOENT && saved != ELOOP && saved != ENOTDIR && saved != EISDIR && saved != ENXIO) {
		/* Not known to be gone: the disk did not answer. */
		*status = AXIS_BOOKS_COPY_FILE_AWAY;
		*unavailable = TRUE;
		return -1;
	}
	/* A regular file of the recorded size that no other name holds: a link
	 * made to another file is not the copy. */
	if (fd >= 0 && (fstat(fd, st) != 0 || !S_ISREG(st->st_mode) || st->st_nlink != 1 ||
	    (gint64)st->st_size != size)) {
		close(fd);
		fd = -1;
	}
	if (fd < 0) {
		gint64 again = 0;

		supersede(self, id, "gone");
		if (!axis_books_convert_ask(self, book_file_id, TRUE, &again, &local))
			g_message("books: the copy of book file %" G_GINT64_FORMAT " is gone, and is not made again now: %s",
				book_file_id, local != NULL ? local->message : "?");
		*status = AXIS_BOOKS_COPY_GONE;
		return -1;
	}
	/* Back to blocking reads. */
	{
		gint flags = fcntl(fd, F_GETFL);

		if (flags >= 0)
			(void)fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);
	}
	*status = AXIS_BOOKS_COPY_OK;
	return fd;
}

/* ── What the page says ─────────────────────────────────────────── */

void
axis_books_copy_info_clear(AxisBooksCopyInfo *info)
{
	g_free(info->state);
	g_free(info->reason);
	g_free(info->rule);
	g_free(info->wait_reason);
	g_free(info->wait_detail);
	g_free(info->disk);
	g_free(info->format);
	memset(info, 0, sizeof(*info));
}

gboolean
axis_books_convert_info(
	AxisBooks          *self,
	gint64              book_file_id,
	AxisBooksCopyInfo  *info,
	GError            **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *file = int_text(book_file_id);
	const gchar *params[1];

	memset(info, 0, sizeof(*info));
	info->convert_on = setting_on(self, AXIS_BOOKS_SETTING_CONVERT, TRUE);
	params[0] = file;
	if (!axis_db_pool_exec(self->pool, "SELECT c.id, c.state, c.reason, c.rule, c.wait_reason, c.wait_detail,"
	        " c.strikes, c.mends, c.parts, (extract(epoch FROM coalesce(c.ended_at, c.created_at)) * 1000000)::bigint,"
	        " v.name, bf.format"
	        " FROM book_file bf JOIN library_file lf ON lf.id = bf.file_id JOIN library_root r ON r.id = lf.root_id"
	        " LEFT JOIN volume v ON v.id = r.volume_id"
	        " LEFT JOIN LATERAL (SELECT * FROM book_conversion x WHERE x.book_file_id = bf.id AND x.state <> 'superseded'"
	        "  ORDER BY CASE x.state WHEN 'ready' THEN 0 WHEN 'failed' THEN 2 ELSE 1 END, x.id DESC LIMIT 1) c ON true"
	        " WHERE bf.id = $1::bigint", 1, params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 0)
		return TRUE;
	info->disk = axis_db_result_is_null(result, 0, 10) ? NULL : g_strdup(axis_db_result_get_text(result, 0, 10));
	info->format = g_strdup(axis_db_result_get_text(result, 0, 11));
	if (axis_db_result_is_null(result, 0, 0))
		return TRUE;
	axis_db_result_get_int64(result, 0, 0, &info->id);
	info->state = g_strdup(axis_db_result_get_text(result, 0, 1));
	info->reason = axis_db_result_is_null(result, 0, 2) ? NULL : g_strdup(axis_db_result_get_text(result, 0, 2));
	info->rule = axis_db_result_is_null(result, 0, 3) ? NULL : g_strdup(axis_db_result_get_text(result, 0, 3));
	info->wait_reason = axis_db_result_is_null(result, 0, 4) ? NULL : g_strdup(axis_db_result_get_text(result, 0, 4));
	info->wait_detail = axis_db_result_is_null(result, 0, 5) ? NULL : g_strdup(axis_db_result_get_text(result, 0, 5));
	axis_db_result_get_int64(result, 0, 6, &info->strikes);
	info->mends = -1;
	info->parts = -1;
	if (!axis_db_result_is_null(result, 0, 7))
		axis_db_result_get_int64(result, 0, 7, &info->mends);
	if (!axis_db_result_is_null(result, 0, 8))
		axis_db_result_get_int64(result, 0, 8, &info->parts);
	axis_db_result_get_int64(result, 0, 9, &info->ended_us);
	info->failed_latest = g_strcmp0(info->state, "failed") == 0;
	return TRUE;
}

static const gchar *
rule_text(const gchar *rule)
{
	if (g_strcmp0(rule, "part_refused") == 0)
		return "a part of it could not be read";
	if (g_strcmp0(rule, "text_changed") == 0)
		return "its text would have changed";
	if (g_strcmp0(rule, "not_whole") == 0)
		return "a part of it could not be shown whole";
	if (g_strcmp0(rule, "past_bound") == 0)
		return "it is past what the converter takes";
	return "it was not an EPUB";
}

static gchar *
failed_sentence(const AxisBooksCopyInfo *info)
{
	const gchar *r = info->reason;

	if (g_strcmp0(r, "locked") == 0)
		return g_strdup("This file is locked by DRM, and Axis does not convert it.");
	if (g_strcmp0(r, "not_convertible") == 0)
		return g_strdup("Axis does not convert this kind of MOBI file (such as a print replica).");
	if (g_strcmp0(r, "unreadable") == 0)
		return g_strdup("The converter could not read this file.");
	if (g_strcmp0(r, "too_large") == 0)
		return g_strdup("This book is past what the converter takes.");
	if (g_strcmp0(r, "crashed") == 0)
		return g_strdup("The converter stopped on this file.");
	if (g_strcmp0(r, "too_slow") == 0)
		return g_strdup("The converter took too long on this file.");
	if (g_strcmp0(r, "killed") == 0)
		return g_strdup("The system stopped the converter on this file, most likely for its memory.");
	if (g_strcmp0(r, "interrupted") == 0)
		return g_strdup("Axis stopped three times while it converted this file.");
	if (g_strcmp0(r, "source_changed") == 0)
		return g_strdup("The book's file changed since Axis filed it.");
	return g_strdup_printf("The converter's output was not a book Axis could use: %s.",
		rule_text(g_strcmp0(r, "not_epub") == 0 ? NULL : info->rule));
}

gchar *
axis_books_copy_sentence(const AxisBooksCopyInfo *info)
{
	const gchar *disk = info->disk != NULL ? info->disk : "its disk";
	const gchar *w = info->wait_reason;

	if (info->id == 0)
		return g_strdup(info->convert_on ? "Axis makes an EPUB copy of this book in the background, for reading and "
			"sending. The book's own file stays as it is." : "Axis has made no EPUB copy of this book: copies are "
			"made only when someone asks for one (the setting books.convert is off).");
	if (g_strcmp0(info->state, "ready") == 0) {
		g_autofree gchar *when = axis_book_time_text(info->ended_us);
		g_autofree gchar *kind = g_ascii_strup(info->format != NULL ? info->format : "mobi", -1);
		GString *s = g_string_new(NULL);

		g_string_append_printf(s, "An EPUB copy that Axis made on %s from the %s file.", when, kind);
		if (info->mends >= 0 && info->parts >= 0)
			g_string_append_printf(s, " The converter mended %" G_GINT64_FORMAT " %s and made %" G_GINT64_FORMAT
				" %s.", info->mends, info->mends == 1 ? "tag" : "tags", info->parts, info->parts == 1 ? "part" :
				"parts");
		return g_string_free(s, FALSE);
	}
	if (g_strcmp0(info->state, "failed") == 0)
		return failed_sentence(info);
	if (g_strcmp0(w, "read_only") == 0)
		return g_strdup_printf("%s is read-only, so Axis cannot keep an EPUB copy there.", disk);
	if (g_strcmp0(w, "no_room") == 0)
		return g_strdup_printf("There is not enough room on %s to convert the book.", disk);
	if (g_strcmp0(w, "io_error") == 0)
		return g_strdup("Axis could not read or write what it needs to convert this book, and tries again; an "
			"administrator has a notice.");
	if (g_strcmp0(w, "converter_fault") == 0)
		return g_strdup("Axis's converter is not working; an administrator has a notice.");
	if (g_strcmp0(w, "not_started") == 0) {
		const gchar *why = info->wait_detail != NULL ? info->wait_detail : "it could not be run";

		if (g_str_has_prefix(why, "sandbox: "))
			why += strlen("sandbox: ");
		return g_strdup_printf("Axis could not start its converter: %s.", why);
	}
	if (g_strcmp0(w, "source_unavailable") == 0)
		return g_strdup_printf("The book's file cannot be found on %s right now.", disk);
	if (info->strikes > 0 && g_strcmp0(info->state, "queued") == 0)
		return g_strdup("The converter stopped on this file; Axis tries again.");
	return g_strdup("Axis is making an EPUB copy of this book, for reading and sending. The book's own file stays as "
		"it is.");
}

/* ── Notices ────────────────────────────────────────────────────── */

gboolean
axis_books_convert_attention(
	AxisBooks                   *self,
	const AxisAttentionReading  *reading,
	GPtrArray                   *items,
	GError                     **error
){
	g_autoptr(AxisDbResult) books = NULL;
	g_autoptr(AxisDbResult) faults = NULL;
	guint i;

	if (self->pool == NULL)
		return TRUE;
	/* The book's notice: a conversion failed at its third strike, the
	 * file's latest, with no later copy ready. */
	if (!axis_db_pool_query_bounded(self->pool,
	        "SELECT b.id, t.title, (SELECT a.name FROM meta_book_credit cr JOIN meta_book_author a ON a.id = cr.author_id"
	        "  WHERE cr.title_id = t.id AND cr.role = 'author' ORDER BY cr.position LIMIT 1), c.reason,"
	        " (extract(epoch FROM c.ended_at) * 1000000)::bigint"
	        " FROM book_conversion c JOIN book_file bf ON bf.id = c.book_file_id JOIN book b ON b.id = bf.book_id"
	        " JOIN meta_title t ON t.id = b.title_id"
	        " WHERE c.state = 'failed' AND c.strikes >= 3"
	        " AND NOT EXISTS (SELECT 1 FROM book_conversion n WHERE n.book_file_id = c.book_file_id AND n.id > c.id"
	        "  AND n.state IN ('ready', 'failed'))"
	        " ORDER BY c.id LIMIT 50", reading->deadline_ms, &books, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(books); i++) {
		const gchar *title = axis_db_result_get_text(books, i, 1);
		const gchar *author = axis_db_result_is_null(books, i, 2) ? NULL : axis_db_result_get_text(books, i, 2);
		AxisBooksCopyInfo info;
		g_autofree gchar *name = author != NULL ? g_strdup_printf("%s by %s", title, author) : g_strdup(title);
		g_autofree gchar *subject = NULL;
		g_autofree gchar *href = NULL;
		g_autofree gchar *why = NULL;
		g_autofree gchar *tail = NULL;
		AxisAttentionItem *item;
		gint64 book = 0;
		gint64 since = 0;

		axis_db_result_get_int64(books, i, 0, &book);
		axis_db_result_get_int64(books, i, 4, &since);
		memset(&info, 0, sizeof(info));
		info.reason = (gchar *)axis_db_result_get_text(books, i, 3);
		why = failed_sentence(&info);
		subject = int_text(book);
		href = g_strdup_printf("/books/%" G_GINT64_FORMAT, book);
		tail = g_strdup_printf(" has no EPUB copy: %s", why);
		item = axis_attention_item_new("books.convert", subject, AXIS_ATTENTION_LOOK, 1, since / G_USEC_PER_SEC);
		axis_attention_item_say(item, "The book ", name, tail);
		axis_attention_item_link(item, href, "Open the book");
		item->since_us = since;
		g_ptr_array_add(items, item);
	}
	/* The converter's notice: one, while any conversion waits for it. */
	if (!axis_db_pool_query_bounded(self->pool,
	        "SELECT count(*) OVER (), c.wait_reason, c.wait_detail, v.name,"
	        " (extract(epoch FROM c.created_at) * 1000000)::bigint"
	        " FROM book_conversion c JOIN book_file bf ON bf.id = c.book_file_id JOIN library_file lf ON lf.id = bf.file_id"
	        " JOIN library_root r ON r.id = lf.root_id LEFT JOIN volume v ON v.id = coalesce(c.volume_id, r.volume_id)"
	        " WHERE c.state IN ('queued', 'placing') AND (c.wait_reason IN ('converter_fault', 'io_error')"
	        "  OR (c.wait_reason = 'not_started' AND c.wait_detail NOT LIKE 'sandbox:%'))"
	        " ORDER BY c.id DESC LIMIT 1", reading->deadline_ms, &faults, error))
		return FALSE;
	if (axis_db_result_get_n_rows(faults) > 0) {
		const gchar *reason = axis_db_result_get_text(faults, 0, 1);
		const gchar *detail = axis_db_result_is_null(faults, 0, 2) ? "no detail" : axis_db_result_get_text(faults, 0, 2);
		const gchar *disk = axis_db_result_is_null(faults, 0, 3) ? "its disk" : axis_db_result_get_text(faults, 0, 3);
		g_autofree gchar *text = NULL;
		AxisAttentionItem *item;
		gint64 count = 0;
		gint64 since = 0;

		axis_db_result_get_int64(faults, 0, 0, &count);
		axis_db_result_get_int64(faults, 0, 4, &since);
		if (g_strcmp0(reason, "io_error") == 0)
			text = g_strdup_printf("Axis could not read or write what it needs to convert books on %s (%s), and tries "
				"again. %" G_GINT64_FORMAT " %s %s.", disk, detail, count, count == 1 ? "conversion" : "conversions",
				count == 1 ? "waits" : "wait");
		else
			text = g_strdup_printf("Axis's book converter is not working: %s. %" G_GINT64_FORMAT " %s %s.", detail,
				count, count == 1 ? "conversion" : "conversions", count == 1 ? "waits" : "wait");
		item = axis_attention_item_new("books.converter", "", AXIS_ATTENTION_LOOK, (guint64)count,
			since / G_USEC_PER_SEC);
		axis_attention_item_say(item, text, NULL, NULL);
		axis_attention_item_link(item, "/admin/helpers", "Open Helper programs");
		g_ptr_array_add(items, item);
	}
	return TRUE;
}

/* ── Helper programs ────────────────────────────────────────────── */

/* @child added to @parent, which keeps it. */
static void
give(
	HtmxNode *parent,
	HtmxNode *child
){
	htmx_node_add_child(parent, child);
	g_object_unref(child);
}

static HtmxNode *
paragraph(const gchar *text)
{
	HtmxNode *p = HTMX_NODE(htmx_p_new());

	htmx_node_set_text_content(p, text);
	return p;
}

/* libmobi's copyright lines, from its notice in the image, read once. */
static const gchar *
libmobi_notice(AxisBooksConvert *c)
{
	const gchar *notice;

	g_mutex_lock(&c->lock);
	if (!c->notice_read) {
		g_autofree gchar *path = g_build_filename(AXIS_BOOKS_LIBMOBI_DOC_DIR, "NOTICE", NULL);
		g_autofree gchar *text = NULL;
		gsize length = 0;

		c->notice_read = TRUE;
		if (g_file_get_contents(path, &text, &length, NULL) && length < 64 * 1024 &&
		    g_utf8_validate(text, (gssize)length, NULL)) {
			g_auto(GStrv) lines = g_strsplit(text, "\n", 0);
			GString *s = g_string_new(NULL);
			guint i;

			for (i = 0; lines[i] != NULL; i++) {
				g_strstrip(lines[i]);
				if (g_str_has_prefix(lines[i], "Copyright")) {
					if (s->len > 0)
						g_string_append(s, " ");
					g_string_append(s, lines[i]);
				}
			}
			c->notice = g_string_free(s, s->len == 0);
		}
	}
	notice = c->notice;
	g_mutex_unlock(&c->lock);
	return notice;
}

HtmxNode *
axis_books_convert_helpers_card(AxisBooks *self)
{
	static const AxisWebColumn columns[] = {
		{ "Helper", AXIS_WEB_COL_NAME },
		{ "Version", AXIS_WEB_COL_WIDE },
		{ "Last self-test", AXIS_WEB_COL_WIDE },
		{ NULL, 0 }
	};
	AxisBooksConvert *c = self->convert;
	HtmxNode *card = axis_web_storage_card("The book converter");
	HtmxNode *table = axis_web_table_new("book-helpers", columns);
	HtmxTbody *body = htmx_tbody_new();
	g_autofree gchar *folder = converter_dir(self);
	g_autofree gchar *where = NULL;
	g_autofree gchar *licence = NULL;
	const gchar *notice;
	guint w;

	for (w = 0; w < 2; w++) {
		HtmxTr *row = htmx_tr_new();
		g_autofree gchar *version = NULL;
		g_autofree gchar *test = NULL;

		g_mutex_lock(&c->lock);
		version = g_strdup(c->line[w] != NULL ? c->line[w] : (w == 0 && c->versions_problem != NULL ?
			c->versions_problem : "Not asked yet: Axis asks when it first converts a book."));
		if (c->test[w].at_us == 0) {
			test = g_strdup("Not run yet.");
		} else {
			g_autofree gchar *when = axis_web_format_time(c->test[w].wall_us, "?");

			test = c->test[w].passed ? g_strdup_printf("Passed, %s.", when) :
				g_strdup_printf("Failed, %s: %s.", when, c->test[w].problem != NULL ? c->test[w].problem : "?");
		}
		g_mutex_unlock(&c->lock);
		give(HTMX_NODE(row), HTMX_NODE(htmx_td_new_with_text(program_names[w])));
		give(HTMX_NODE(row), HTMX_NODE(htmx_td_new_with_text(version)));
		give(HTMX_NODE(row), HTMX_NODE(htmx_td_new_with_text(test)));
		give(HTMX_NODE(body), HTMX_NODE(row));
	}
	give(table, HTMX_NODE(body));
	give(card, paragraph("Axis makes an EPUB copy of each book of the MOBI family (MOBI, AZW and "
		"AZW3) with two helper programs: axis-book-convert, which reads the book's file with libmobi and refuses a "
		"file locked by DRM, and axis-book-normalise, which rebuilds what it wrote into a clean EPUB. Each runs in "
		"the sandbox of ffprobe: it reads the file it is given, open, and its own folder; it writes only the file "
		"it is given, open; and it has no network. Axis takes what a run says of a book only after the program's "
		"self-test has passed."));
	give(card, table);
	where = g_strdup_printf("Axis runs them from %s (the setting books.converter_dir).", folder);
	give(card, paragraph(where));
	notice = libmobi_notice(c);
	licence = g_strdup_printf("libmobi is free software, under the GNU Lesser General Public License, version 3 or "
		"any later version.%s%s Its notice, its licence texts and the source that Axis builds are in %s in the "
		"image.", notice != NULL ? " " : "", notice != NULL ? notice : "", AXIS_BOOKS_LIBMOBI_DOC_DIR);
	give(card, paragraph(licence));
	return card;
}

gboolean
axis_books_convert_ask_book(
	AxisBooks  *self,
	gint64      book_id,
	gint64     *conversion_id,
	GError    **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *book = int_text(book_id);
	const gchar *params[1];
	gint64 file = 0;

	*conversion_id = 0;
	params[0] = book;
	if (!axis_db_pool_exec(self->pool, "SELECT bf.id" KEPT_SQL " AND bf.book_id = $1::bigint ORDER BY bf.id LIMIT 1", 1,
	        params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 0) {
		g_set_error_literal(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND, "the book has no MOBI, AZW or AZW3 "
			"file in a folder Axis keeps, so there is nothing to convert");
		return FALSE;
	}
	axis_db_result_get_int64(result, 0, 0, &file);
	return axis_books_convert_ask(self, file, TRUE, conversion_id, error);
}
