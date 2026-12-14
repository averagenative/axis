/*
 * test-log-files.c - Axis's own log files: rotation, the counts kept and
 * the folder's cap, many threads at once, a folder removed or unusable, a
 * symbolic link at a log's name, the access lines and what they never hold,
 * one line for each request and for an event stream, the page Log files and
 * its downloads, and the real daemon with a folder it can and cannot write
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Sizes are small (a file rotates at about a kilobyte) so that nothing
 * writes megabytes.  The web cases run the shell on an ephemeral loopback
 * port with an auth without a database (test sessions), but for the
 * login, which needs one and is skipped without it.  Names, addresses and
 * passwords in here are made up.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <errno.h>
#include <gio/gio.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <htmx-glib.h>
#include <json-glib/json-glib.h>
#include <libsoup/soup.h>
#include <signal.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "axis-test-db.h"
#include "axis-test-jobs.h"
#include "axis-test-offline.h"
#include "axis-test-storage.h"
#include "axis-test-web.h"
#include "api/axis-worker-proto.h"
#include "api/axis-worker-tokens.h"
#include "core/axis-log.h"
#include "core/axis-log-files.h"
#include "core/axis-module.h"
#include "db/axis-db-migrate.h"
#include "db/axis-db-pool.h"
#include "web/axis-access-log.h"
#include "web/axis-password.h"
#include "web/axis-secret.h"
#include "web/axis-user-store.h"
#include "web/axis-web.h"
#include "web/axis-web-auth.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-health.h"
#include "web/axis-web-hub.h"
#include "web/axis-web-limits.h"
#include "web/axis-web-preview.h"
#include "web/axis-web-settings-private.h"

#ifndef AXISD_PATH
#error "AXISD_PATH must be defined by the build"
#endif

/* ── Files ──────────────────────────────────────────────────────── */

static gchar *
read_log(
	const gchar *dir,
	const gchar *name
){
	g_autofree gchar *path = g_build_filename(dir, name, NULL);
	gchar *text = NULL;

	if (!g_file_get_contents(path, &text, NULL, NULL))
		return NULL;
	return text;
}

static guint
count_lines(const gchar *text)
{
	guint n = 0;

	for (; text != NULL && *text != '\0'; text++) {
		if (*text == '\n')
			n++;
	}
	return n;
}

static guint
count_of(
	const gchar *text,
	const gchar *needle
){
	guint n = 0;
	const gchar *p = text;

	while (p != NULL && (p = strstr(p, needle)) != NULL) {
		n++;
		p += strlen(needle);
	}
	return n;
}

static gboolean
exists(
	const gchar *dir,
	const gchar *name
){
	g_autofree gchar *path = g_build_filename(dir, name, NULL);
	struct stat st;

	return lstat(path, &st) == 0;
}

static guint64
size_of(
	const gchar *dir,
	const gchar *name
){
	g_autofree gchar *path = g_build_filename(dir, name, NULL);
	struct stat st;

	g_assert_cmpint(lstat(path, &st), ==, 0);
	return (guint64)st.st_size;
}

static void
write_file(
	const gchar *dir,
	const gchar *name,
	const gchar *text
){
	g_autofree gchar *path = g_build_filename(dir, name, NULL);
	g_autoptr(GError) error = NULL;

	g_assert_true(g_file_set_contents(path, text, -1, &error));
	g_assert_no_error(error);
}

static AxisLogFiles *
open_files(
	const gchar *dir,
	guint64      max_bytes,
	guint        keep,
	guint        keep_audit,
	guint64      max_total
){
	AxisLogFilesOptions options;
	g_autoptr(GError) error = NULL;
	AxisLogFiles *files;

	axis_log_files_options_init(&options);
	options.dir = dir;
	options.max_bytes = max_bytes;
	options.keep = keep;
	options.keep_audit = keep_audit;
	options.max_total = max_total;
	files = axis_log_files_open(&options, &error);
	g_assert_no_error(error);
	g_assert_nonnull(files);
	return files;
}

/* "line 0042 xxxx...": 50 bytes and the newline. */
static gchar *
numbered(guint n)
{
	return g_strdup_printf("line %04u %s", n, "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx");
}

/* The text of a log and its rotated files, oldest first. */
static gchar *
read_all_rotated(
	const gchar *dir,
	const gchar *name,
	guint        keep
){
	GString *all = g_string_new(NULL);
	guint i;

	for (i = keep; i >= 1; i--) {
		g_autofree gchar *rotated = g_strdup_printf("%s.%u", name, i);
		g_autofree gchar *text = read_log(dir, rotated);

		if (text != NULL)
			g_string_append(all, text);
	}
	{
		g_autofree gchar *text = read_log(dir, name);

		if (text != NULL)
			g_string_append(all, text);
	}
	return g_string_free(all, FALSE);
}

/* ── Names ──────────────────────────────────────────────────────── */

static void
test_names(void)
{
	AxisLogStream stream;
	guint index;

	g_assert_true(axis_log_files_name_is_log("axis.log", 10, &stream, &index));
	g_assert_cmpint(stream, ==, AXIS_LOG_STREAM_MAIN);
	g_assert_cmpuint(index, ==, 0);
	g_assert_true(axis_log_files_name_is_log("access.log.3", 10, &stream, &index));
	g_assert_cmpint(stream, ==, AXIS_LOG_STREAM_ACCESS);
	g_assert_cmpuint(index, ==, 3);
	g_assert_true(axis_log_files_name_is_log("audit.log.20", 20, &stream, &index));
	g_assert_cmpint(stream, ==, AXIS_LOG_STREAM_AUDIT);
	g_assert_true(axis_log_files_name_is_log("api.log", 0, NULL, NULL));

	g_assert_false(axis_log_files_name_is_log("axis.log.0", 10, NULL, NULL));
	g_assert_false(axis_log_files_name_is_log("axis.log.01", 10, NULL, NULL));
	g_assert_false(axis_log_files_name_is_log("axis.log.11", 10, NULL, NULL));
	g_assert_false(axis_log_files_name_is_log("axis.log.1", 0, NULL, NULL));
	g_assert_false(axis_log_files_name_is_log("axis.log.", 10, NULL, NULL));
	g_assert_false(axis_log_files_name_is_log("axis.logx", 10, NULL, NULL));
	g_assert_false(axis_log_files_name_is_log("axis.log.old", 10, NULL, NULL));
	g_assert_false(axis_log_files_name_is_log("../axis.log", 10, NULL, NULL));
	g_assert_false(axis_log_files_name_is_log("axis.log/../axis.conf", 10, NULL, NULL));
	g_assert_false(axis_log_files_name_is_log("..%2Faxis.log", 10, NULL, NULL));
	g_assert_false(axis_log_files_name_is_log("notes.txt", 10, NULL, NULL));
	g_assert_false(axis_log_files_name_is_log("", 10, NULL, NULL));
	g_assert_false(axis_log_files_name_is_log(NULL, 10, NULL, NULL));
	g_assert_false(axis_log_files_name_is_log("axis.log.99999999999999999999", G_MAXUINT, NULL, NULL));
}

/* ── Rotation ───────────────────────────────────────────────────── */

static void
test_rotate_at_size(void)
{
	gchar *scratch = axis_test_storage_dir_new();
	g_autofree gchar *dir = g_build_filename(scratch, "logs", NULL);
	AxisLogFiles *files = open_files(dir, 1000, 3, 3, G_GUINT64_CONSTANT(1) << 30);
	g_autofree gchar *all = NULL;
	g_auto(GStrv) lines = NULL;
	guint first;
	guint i;

	for (i = 0; i < 200; i++) {
		g_autofree gchar *line = numbered(i);

		axis_log_files_write(files, AXIS_LOG_STREAM_MAIN, line, -1);
	}
	axis_log_files_flush(files);

	/* Three rotated files, none beyond, each under the size and cut
	 * between two lines. */
	g_assert_true(exists(dir, "axis.log.1"));
	g_assert_true(exists(dir, "axis.log.2"));
	g_assert_true(exists(dir, "axis.log.3"));
	g_assert_false(exists(dir, "axis.log.4"));
	for (i = 1; i <= 3; i++) {
		g_autofree gchar *name = g_strdup_printf("axis.log.%u", i);
		g_autofree gchar *text = read_log(dir, name);

		g_assert_cmpuint(size_of(dir, name), <=, 1000);
		g_assert_cmpuint(size_of(dir, name), >=, 1000 - 51);
		g_assert_true(g_str_has_suffix(text, "\n"));
	}
	g_assert_cmpuint(size_of(dir, "axis.log"), <=, 1000);

	/* What is kept is the newest lines, in order, none lost between files. */
	all = read_all_rotated(dir, "axis.log", 3);
	lines = g_strsplit(all, "\n", -1);
	g_assert_cmpuint(g_strv_length(lines), >, 60);
	first = (guint)g_ascii_strtoull(lines[0] + 5, NULL, 10);
	for (i = 0; lines[i] != NULL && *lines[i] != '\0'; i++) {
		g_autofree gchar *expected = numbered(first + i);

		g_assert_cmpstr(lines[i], ==, expected);
	}
	g_assert_cmpuint(first + i, ==, 200);

	axis_log_files_close(files);
	axis_test_storage_dir_free(scratch);
}

static void
test_keep_zero(void)
{
	gchar *scratch = axis_test_storage_dir_new();
	g_autofree gchar *dir = g_build_filename(scratch, "logs", NULL);
	AxisLogFiles *files = open_files(dir, 1000, 0, 0, G_GUINT64_CONSTANT(1) << 30);
	guint i;

	for (i = 0; i < 100; i++) {
		g_autofree gchar *line = numbered(i);

		axis_log_files_write(files, AXIS_LOG_STREAM_MAIN, line, -1);
	}
	axis_log_files_flush(files);
	g_assert_false(exists(dir, "axis.log.1"));
	g_assert_cmpuint(size_of(dir, "axis.log"), <=, 1000);
	axis_log_files_close(files);
	axis_test_storage_dir_free(scratch);
}

/* audit.log keeps its own count; a file beyond a count, left from a larger
 * setting, goes at open. */
static void
test_keep_audit(void)
{
	gchar *scratch = axis_test_storage_dir_new();
	g_autofree gchar *dir = g_build_filename(scratch, "logs", NULL);
	AxisLogFiles *files;
	guint i;

	g_assert_cmpint(g_mkdir(dir, 0750), ==, 0);
	write_file(dir, "access.log.7", "left from a larger setting\n");
	files = open_files(dir, 1000, 2, 4, G_GUINT64_CONSTANT(1) << 30);
	axis_log_files_flush(files);
	g_assert_false(exists(dir, "access.log.7"));

	for (i = 0; i < 200; i++) {
		g_autofree gchar *line = numbered(i);

		axis_log_files_write(files, AXIS_LOG_STREAM_MAIN, line, -1);
		axis_log_files_write(files, AXIS_LOG_STREAM_AUDIT, line, -1);
	}
	axis_log_files_flush(files);
	g_assert_true(exists(dir, "axis.log.2"));
	g_assert_false(exists(dir, "axis.log.3"));
	g_assert_true(exists(dir, "audit.log.4"));
	g_assert_false(exists(dir, "audit.log.5"));
	axis_log_files_close(files);
	axis_test_storage_dir_free(scratch);
}

/* The folder's log files are held to the cap by removing the oldest
 * rotated files; another program's files are neither counted nor touched. */
static void
test_folder_cap(void)
{
	gchar *scratch = axis_test_storage_dir_new();
	g_autofree gchar *dir = g_build_filename(scratch, "logs", NULL);
	g_autofree gchar *big = g_strnfill(5000, 'n');
	AxisLogFiles *files;
	guint64 total = 0;
	guint i;

	g_assert_cmpint(g_mkdir(dir, 0750), ==, 0);
	write_file(dir, "notes.txt", big);
	write_file(dir, "axis.log.old", big);
	files = open_files(dir, 1000, 10, 10, 3000);
	for (i = 0; i < 400; i++) {
		g_autofree gchar *line = numbered(i);

		axis_log_files_write(files, (i % 2) ? AXIS_LOG_STREAM_ACCESS : AXIS_LOG_STREAM_MAIN, line, -1);
	}
	axis_log_files_flush(files);

	for (i = 0; i < AXIS_LOG_N_STREAMS; i++) {
		guint j;

		for (j = 0; j <= 10; j++) {
			g_autofree gchar *name = j == 0 ? g_strdup(axis_log_stream_file_name((AxisLogStream)i)) :
				g_strdup_printf("%s.%u", axis_log_stream_file_name((AxisLogStream)i), j);

			if (exists(dir, name))
				total += size_of(dir, name);
		}
	}
	g_assert_cmpuint(total, <=, 3000);
	g_assert_cmpuint(total, >, 0);
	/* The newest rotated file stays (of either log: they rotate at about
	 * the same time); the oldest went. */
	g_assert_true(exists(dir, "axis.log.1") || exists(dir, "access.log.1"));
	g_assert_false(exists(dir, "axis.log.3"));
	g_assert_false(exists(dir, "access.log.3"));
	g_assert_cmpuint(size_of(dir, "notes.txt"), ==, 5000);
	g_assert_cmpuint(size_of(dir, "axis.log.old"), ==, 5000);
	axis_log_files_close(files);
	axis_test_storage_dir_free(scratch);
}

/* ── Many threads ───────────────────────────────────────────────── */

#define THREADS 8
#define LINES_PER_THREAD 2000

typedef struct
{
	AxisLogFiles *files;
	guint         id;
} Writer;

static gpointer
writer_run(gpointer data)
{
	Writer *writer = data;
	guint n;

	for (n = 0; n < LINES_PER_THREAD; n++) {
		g_autofree gchar *pad = g_strnfill(10 + (n % 50), (gchar)('a' + writer->id));
		g_autofree gchar *line = g_strdup_printf("t=%u n=%05u %s end", writer->id, n, pad);

		axis_log_files_write(writer->files, AXIS_LOG_STREAM_ACCESS, line, -1);
	}
	return NULL;
}

static void
test_threads(void)
{
	gchar *scratch = axis_test_storage_dir_new();
	g_autofree gchar *dir = g_build_filename(scratch, "logs", NULL);
	AxisLogFiles *files = open_files(dir, 64 * 1024, 1000, 1000, G_GUINT64_CONSTANT(1) << 30);
	Writer writers[THREADS];
	GThread *threads[THREADS];
	guint next[THREADS];
	g_autofree gchar *all = NULL;
	g_auto(GStrv) lines = NULL;
	guint total = 0;
	guint i;

	for (i = 0; i < THREADS; i++) {
		writers[i].files = files;
		writers[i].id = i;
		next[i] = 0;
		threads[i] = g_thread_new("writer", writer_run, &writers[i]);
	}
	for (i = 0; i < THREADS; i++)
		g_thread_join(threads[i]);
	axis_log_files_flush(files);
	g_assert_true(exists(dir, "access.log.1"));

	/* Every line whole, each thread's in its order, none missing. */
	all = read_all_rotated(dir, "access.log", 1000);
	lines = g_strsplit(all, "\n", -1);
	for (i = 0; lines[i] != NULL && *lines[i] != '\0'; i++) {
		guint id = 0;
		guint n = 0;
		g_autofree gchar *pad = NULL;
		g_autofree gchar *expected = NULL;

		g_assert_cmpint(sscanf(lines[i], "t=%u n=%u", &id, &n), ==, 2);
		g_assert_cmpuint(id, <, THREADS);
		g_assert_cmpuint(n, ==, next[id]);
		pad = g_strnfill(10 + (n % 50), (gchar)('a' + id));
		expected = g_strdup_printf("t=%u n=%05u %s end", id, n, pad);
		g_assert_cmpstr(lines[i], ==, expected);
		next[id]++;
		total++;
	}
	g_assert_cmpuint(total, ==, THREADS * LINES_PER_THREAD);
	axis_log_files_close(files);
	axis_test_storage_dir_free(scratch);
}

/* A queue that is full takes no more, and axis.log says how many were
 * lost once the disk has caught up. */
static void
test_queue_full(void)
{
	gchar *scratch = axis_test_storage_dir_new();
	g_autofree gchar *dir = g_build_filename(scratch, "logs", NULL);
	g_autofree gchar *text = NULL;
	g_autofree gchar *line = g_strnfill(99, 'q');
	AxisLogFilesOptions options;
	AxisLogFiles *files;
	guint i;

	axis_log_files_options_init(&options);
	options.dir = dir;
	options.queue_bytes = 2000;
	files = axis_log_files_open(&options, NULL);
	g_assert_nonnull(files);
	axis_log_files_set_paused(files, TRUE);
	for (i = 0; i < 100; i++)
		axis_log_files_write(files, AXIS_LOG_STREAM_ACCESS, line, -1);
	axis_log_files_set_paused(files, FALSE);
	axis_log_files_flush(files);

	text = read_log(dir, "access.log");
	g_assert_cmpuint(count_lines(text), ==, 20);
	g_clear_pointer(&text, g_free);
	text = read_log(dir, "axis.log");
	g_assert_nonnull(strstr(text, "80 log lines were not written to the log files: they came faster than the disk "
		"took them"));
	axis_log_files_close(files);
	axis_test_storage_dir_free(scratch);
}

/* ── The folder ─────────────────────────────────────────────────── */

static guint
mode_of(const gchar *path)
{
	struct stat st;

	g_assert_cmpint(lstat(path, &st), ==, 0);
	return st.st_mode & 07777;
}

static void
test_recreated(void)
{
	gchar *scratch = axis_test_storage_dir_new();
	g_autofree gchar *dir = g_build_filename(scratch, "logs", NULL);
	g_autofree gchar *file = g_build_filename(dir, "axis.log", NULL);
	g_autofree gchar *text = NULL;
	AxisLogFiles *files = open_files(dir, 0, 10, 20, 0);

	g_assert_cmpuint(mode_of(dir), ==, 0750);
	axis_log_files_write(files, AXIS_LOG_STREAM_MAIN, "before the folder went", -1);
	axis_log_files_write(files, AXIS_LOG_STREAM_ACCESS, "an access line", -1);
	axis_log_files_flush(files);
	g_assert_cmpuint(mode_of(file), ==, 0640);

	/* Someone removes the folder while Axis runs. */
	{
		g_autofree gchar *access = g_build_filename(dir, "access.log", NULL);

		g_assert_cmpint(g_unlink(file), ==, 0);
		g_assert_cmpint(g_unlink(access), ==, 0);
		g_assert_cmpint(g_rmdir(dir), ==, 0);
	}
	axis_log_files_write(files, AXIS_LOG_STREAM_MAIN, "after the folder came back", -1);
	axis_log_files_flush(files);
	g_assert_cmpuint(mode_of(dir), ==, 0750);
	text = read_log(dir, "axis.log");
	g_assert_cmpstr(text, ==, "after the folder came back\n");
	g_clear_pointer(&text, g_free);

	/* And a file alone. */
	g_assert_cmpint(g_unlink(file), ==, 0);
	axis_log_files_write(files, AXIS_LOG_STREAM_MAIN, "after the file went", -1);
	axis_log_files_flush(files);
	text = read_log(dir, "axis.log");
	g_assert_cmpstr(text, ==, "after the file went\n");

	axis_log_files_close(files);
	axis_test_storage_dir_free(scratch);
}

/* A symbolic link planted at a log's name is not followed: its target is
 * untouched, the link stays, the problem is said, the other logs go on. */
static void
test_symlink_not_followed(void)
{
	gchar *scratch = axis_test_storage_dir_new();
	g_autofree gchar *dir = g_build_filename(scratch, "logs", NULL);
	g_autofree gchar *target = g_build_filename(scratch, "elsewhere.txt", NULL);
	g_autofree gchar *link = g_build_filename(dir, "access.log", NULL);
	g_autofree gchar *text = NULL;
	AxisLogFilesState state;
	struct stat st;

	g_assert_cmpint(g_mkdir(dir, 0750), ==, 0);
	write_file(scratch, "elsewhere.txt", "");
	g_assert_cmpint(symlink(target, link), ==, 0);

	axis_log_files_install(open_files(dir, 0, 10, 20, 0));
	axis_log_files_write_installed(AXIS_LOG_STREAM_ACCESS, "must not reach the target", -1);
	axis_log_files_write_installed(AXIS_LOG_STREAM_MAIN, "axis.log goes on", -1);
	axis_log_files_flush_installed();

	g_assert_cmpuint(size_of(scratch, "elsewhere.txt"), ==, 0);
	g_assert_cmpint(lstat(link, &st), ==, 0);
	g_assert_true(S_ISLNK(st.st_mode));
	text = read_log(dir, "axis.log");
	g_assert_cmpstr(text, ==, "axis.log goes on\n");
	axis_log_files_get_state(&state);
	g_assert_true(state.installed);
	g_assert_nonnull(state.problem);
	g_assert_nonnull(strstr(state.problem, "symbolic link"));
	g_assert_cmpuint(state.lost, ==, 1);
	axis_log_files_state_clear(&state);

	axis_log_files_shutdown();
	axis_test_storage_dir_free(scratch);
}

/* A folder that cannot be made or written is refused at open, with why;
 * so is one every user may write. */
static void
test_unwritable_refused(void)
{
	gchar *scratch = axis_test_storage_dir_new();
	g_autofree gchar *under_file = g_build_filename(scratch, "blocker", "logs", NULL);
	g_autofree gchar *open_to_all = g_build_filename(scratch, "open", NULL);
	AxisLogFilesOptions options;
	GError *error = NULL;

	write_file(scratch, "blocker", "a file where a folder should be\n");
	axis_log_files_options_init(&options);
	options.dir = under_file;
	g_assert_null(axis_log_files_open(&options, &error));
	g_assert_nonnull(error);
	g_assert_nonnull(strstr(error->message, under_file));
	g_clear_error(&error);

	g_assert_cmpint(g_mkdir(open_to_all, 0750), ==, 0);
	g_assert_cmpint(chmod(open_to_all, 0777), ==, 0);
	options.dir = open_to_all;
	g_assert_null(axis_log_files_open(&options, &error));
	g_assert_nonnull(strstr(error->message, "every user"));
	g_clear_error(&error);

	options.dir = "relative/logs";
	g_assert_null(axis_log_files_open(&options, &error));
	g_clear_error(&error);

	/* Permissions bind every user but root. */
	if (geteuid() != 0) {
		g_autofree gchar *read_only = g_build_filename(scratch, "read-only", NULL);

		g_assert_cmpint(g_mkdir(read_only, 0550), ==, 0);
		options.dir = read_only;
		g_assert_null(axis_log_files_open(&options, &error));
		g_assert_nonnull(strstr(error->message, "axis.log"));
		g_clear_error(&error);
		g_assert_cmpint(chmod(read_only, 0750), ==, 0);
	} else {
		g_test_message("running as root: the read-only folder is not tried");
	}
	axis_test_storage_dir_free(scratch);
}

/* ── Access lines ───────────────────────────────────────────────── */

static void
test_format_text(void)
{
	AxisAccessEntry entry;
	g_autofree gchar *line = NULL;
	g_autofree gchar *api = NULL;

	memset(&entry, 0, sizeof(entry));
	entry.time_us = G_GINT64_CONSTANT(1795000000123456);
	entry.user = "made-up-admin";
	entry.client = "192.0.2.10";
	entry.method = "GET";
	entry.path = "/movies/12";
	entry.status = 200;
	entry.bytes = 5120;
	entry.duration_us = 12999;
	line = axis_log_files_format_access(&entry, AXIS_LOG_FORMAT_TEXT, FALSE);
	g_assert_cmpstr(line, ==, "2026-11-18T11:06:40.123Z made-up-admin 192.0.2.10 GET /movies/12 200 5120 12");

	entry.user = NULL;
	entry.caller = "worker:garage";
	api = axis_log_files_format_access(&entry, AXIS_LOG_FORMAT_TEXT, TRUE);
	g_assert_cmpstr(api, ==, "2026-11-18T11:06:40.123Z worker:garage - 192.0.2.10 GET /movies/12 200 5120 12");
}

/* A control character, a line break, a space, a quote, a backslash or a
 * byte that is not UTF-8 never reaches a line as itself. */
static void
test_format_escapes(void)
{
	AxisAccessEntry entry;
	g_autofree gchar *line = NULL;
	g_autofree gchar *json = NULL;
	const gchar *p;

	memset(&entry, 0, sizeof(entry));
	entry.time_us = G_GINT64_CONSTANT(1795000000000000);
	entry.user = "made up\nuser";
	entry.client = "192.0.2.10";
	entry.method = "GET";
	entry.path = "/a b\r\n2026-11-19T00:00:00.000Z admin 1.2.3.4 GET /forged 200 0 0\x01\x1b[31m\"\\\x7f\xff";
	entry.status = 404;
	line = axis_log_files_format_access(&entry, AXIS_LOG_FORMAT_TEXT, FALSE);
	for (p = line; *p != '\0'; p++)
		g_assert_true((guchar)*p >= 0x20 && (guchar)*p != 0x7f && (guchar)*p < 0x80);
	g_assert_nonnull(strstr(line, " made\\x20up\\x0auser "));
	g_assert_nonnull(strstr(line, "/a\\x20b\\x0d\\x0a2026"));
	g_assert_nonnull(strstr(line, "\\x01\\x1b[31m\\x22\\x5c\\x7f\\xff 404 "));
	/* Eight fields, whatever the path held. */
	{
		g_auto(GStrv) fields = g_strsplit(line, " ", -1);

		g_assert_cmpuint(g_strv_length(fields), ==, 8);
	}

	/* JSON escapes its own way, and stays one line. */
	entry.path = "/a\nb\x01";
	json = axis_log_files_format_access(&entry, AXIS_LOG_FORMAT_JSON, FALSE);
	g_assert_null(strchr(json, '\n'));
	g_assert_nonnull(strstr(json, "\"path\":\"/a\\nb\\u0001\""));
}

static void
test_format_long(void)
{
	AxisAccessEntry entry;
	g_autofree gchar *path = NULL;
	g_autofree gchar *user = g_strnfill(500, 'u');
	g_autofree gchar *line = NULL;
	g_autofree gchar *cut = NULL;

	memset(&entry, 0, sizeof(entry));
	entry.time_us = G_GINT64_CONSTANT(1795000000000000);
	path = g_strconcat("/", user, user, user, user, user, user, NULL);
	entry.path = path;
	entry.user = user;
	entry.method = "GET";
	entry.status = 414;
	line = axis_log_files_format_access(&entry, AXIS_LOG_FORMAT_TEXT, FALSE);
	g_assert_cmpuint(strlen(line), <, AXIS_ACCESS_MAX_PATH + AXIS_ACCESS_MAX_NAME * 2 + 100);
	{
		g_autofree gchar *head = g_strndup(path, AXIS_ACCESS_MAX_PATH);

		cut = g_strconcat(" ", head, "... 414 ", NULL);
	}
	g_assert_nonnull(strstr(line, cut));
}

static void
test_format_json(void)
{
	AxisAccessEntry entry;
	g_autofree gchar *line = NULL;
	g_autoptr(JsonParser) parser = json_parser_new();
	g_autoptr(GError) error = NULL;
	JsonObject *object;

	memset(&entry, 0, sizeof(entry));
	entry.time_us = G_GINT64_CONSTANT(1795000000123456);
	entry.caller = "portal:3";
	entry.client = "192.0.2.10";
	entry.method = "POST";
	entry.path = "/api/v1/portal/search";
	entry.status = 200;
	entry.bytes = 77;
	entry.duration_us = 5000;
	line = axis_log_files_format_access(&entry, AXIS_LOG_FORMAT_JSON, TRUE);
	g_assert_true(json_parser_load_from_data(parser, line, -1, &error));
	g_assert_no_error(error);
	object = json_node_get_object(json_parser_get_root(parser));
	g_assert_cmpstr(json_object_get_string_member(object, "time"), ==, "2026-11-18T11:06:40.123Z");
	g_assert_cmpstr(json_object_get_string_member(object, "caller"), ==, "portal:3");
	g_assert_true(json_object_get_null_member(object, "user"));
	g_assert_cmpstr(json_object_get_string_member(object, "client"), ==, "192.0.2.10");
	g_assert_cmpstr(json_object_get_string_member(object, "method"), ==, "POST");
	g_assert_cmpstr(json_object_get_string_member(object, "path"), ==, "/api/v1/portal/search");
	g_assert_cmpint(json_object_get_int_member(object, "status"), ==, 200);
	g_assert_cmpint(json_object_get_int_member(object, "bytes"), ==, 77);
	g_assert_cmpint(json_object_get_int_member(object, "ms"), ==, 5);
}

static void
test_mask_path(void)
{
	static const gchar *const secret[] = { "/play/file/", "/play/trial/", NULL };
	g_autofree gchar *a = axis_log_files_mask_path("/play/file/Zm9vYmFyc2VjcmV0/film.mkv", secret);
	g_autofree gchar *b = axis_log_files_mask_path("/play/trial/c2VjcmV0", secret);
	g_autofree gchar *c = axis_log_files_mask_path("/play/file/", secret);
	g_autofree gchar *d = axis_log_files_mask_path("/movies/12", secret);

	g_assert_cmpstr(a, ==, "/play/file/[hidden]/film.mkv");
	g_assert_cmpstr(b, ==, "/play/trial/[hidden]");
	g_assert_cmpstr(c, ==, "/play/file/");
	g_assert_cmpstr(d, ==, "/movies/12");
}

/* ── The log writer's lines in the files ────────────────────────── */

static gchar *
tee_dir(pid_t parent)
{
	g_autofree gchar *name = g_strdup_printf("axis-test-log-files-%d", (gint)parent);

	return g_build_filename(g_get_tmp_dir(), name, "logs", NULL);
}

static void
child_tee(void)
{
	g_autofree gchar *dir = tee_dir(getppid());
	g_autofree gchar *long_message = g_strnfill(AXIS_LOG_FILES_MAX_MESSAGE + 1000, 'y');

	g_log_set_always_fatal(G_LOG_FATAL_MASK);
	axis_log_init(AXIS_LOG_LEVEL_INFO);
	axis_log_files_keep_early(TRUE);
	g_message("an early line, before the folder is known");
	axis_log_files_install(open_files(dir, 0, 10, 20, 0));
	g_message("a line of the running daemon");
	g_message("audit: made-up-admin changed a made-up setting");
	g_message("two\nlines");
	g_debug("a hidden debug line");
	g_message("%s", long_message);
	axis_log_files_shutdown();
}

static void
test_tee(void)
{
	g_autofree gchar *dir = NULL;
	g_autofree gchar *parent = NULL;
	g_autofree gchar *main_log = NULL;
	g_autofree gchar *audit = NULL;
	const gchar *early;
	const gchar *running;

	if (g_test_subprocess()) {
		child_tee();
		return;
	}
	dir = tee_dir(getpid());
	parent = g_path_get_dirname(dir);
	g_assert_cmpint(g_mkdir_with_parents(parent, 0700), ==, 0);
	g_test_trap_subprocess(NULL, 0, G_TEST_SUBPROCESS_DEFAULT);
	g_test_trap_assert_passed();
	g_test_trap_assert_stderr("*a line of the running daemon*");

	main_log = read_log(dir, "axis.log");
	audit = read_log(dir, "audit.log");
	g_assert_nonnull(main_log);
	g_assert_nonnull(audit);
	/* The start first, then the rest, as standard error had them. */
	early = strstr(main_log, "INFO axis: an early line, before the folder is known\n");
	running = strstr(main_log, "INFO axis: a line of the running daemon\n");
	g_assert_nonnull(early);
	g_assert_nonnull(running);
	g_assert_true(early < running);
	g_assert_nonnull(strstr(main_log, "INFO axis: audit: made-up-admin changed a made-up setting\n"));
	g_assert_nonnull(strstr(main_log, "INFO axis: two lines\n"));
	g_assert_null(strstr(main_log, "hidden debug"));
	g_assert_nonnull(strstr(main_log, "yyy ... [1000 more bytes are on standard error only]\n"));
	g_assert_cmpuint(count_lines(audit), ==, 1);
	g_assert_nonnull(strstr(audit, "INFO axis: audit: made-up-admin changed a made-up setting\n"));

	{
		g_autofree gchar *path = NULL;
		const gchar *names[] = { "axis.log", "audit.log", "access.log", "api.log", NULL };
		guint i;

		for (i = 0; names[i] != NULL; i++) {
			path = g_build_filename(dir, names[i], NULL);
			(void)g_unlink(path);
			g_clear_pointer(&path, g_free);
		}
		(void)g_rmdir(dir);
		(void)g_rmdir(parent);
	}
}

/* ── The web interface ──────────────────────────────────────────── */

typedef struct
{
	HtmxServer         *server;
	AxisModuleRegistry *registry;
	AxisWebAuth        *auth;
	AxisWeb            *web;
	AxisWebHub         *hub;
	AxisWebLimits      *limits;
	AxisWorkerTokens   *tokens;
	gchar              *worker_token;
	SoupSession        *session;
	guint16             port;
	gchar              *scratch;
	gchar              *dir;
} Fixture;

static HtmxResponse *
page_plain(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	g_autoptr(HtmxP) text = htmx_p_new();

	htmx_node_set_text_content(HTMX_NODE(text), "A made-up page.");
	return axis_web_page_respond(request, "Plain", HTMX_NODE(text));
}

static HtmxResponse *
page_livez(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return axis_web_health_probe_response(200, "alive");
}

/* A worker's request that was given nothing to do: routine when it is
 * answered 200 (?fail: answered 503, which is always written). */
static HtmxResponse *
worker_idle(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	axis_access_log_routine(htmx_request_get_message(request));
	return axis_web_health_probe_response(htmx_request_get_query_param(request, "fail") != NULL ? 503 : 200, "idle");
}

static HtmxResponse *
worker_echo(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return axis_web_health_probe_response(200, "echo");
}

static void
pages_routes(AxisWeb *web, gpointer user_data)
{
	axis_web_get(web, "/plain", page_plain, NULL);
	axis_web_post(web, "/poke", page_plain, NULL);
	axis_web_route_full(web, HTMX_METHOD_GET, "/livez", AXIS_WEB_ROUTE_PUBLIC, page_livez, NULL);
	axis_web_route_full(web, HTMX_METHOD_GET, AXIS_WEB_PREVIEW_LINK_PREFIX "file/:token", AXIS_WEB_ROUTE_PUBLIC,
		page_livez, NULL);
	axis_web_route_full(web, HTMX_METHOD_POST, AXIS_WORKER_API_PREFIX "echo", AXIS_WEB_ROUTE_WORKER, worker_echo,
		NULL);
		axis_web_route_full(web, HTMX_METHOD_POST, AXIS_WORKER_API_PREFIX "idle", AXIS_WEB_ROUTE_WORKER, worker_idle,
		NULL);
	/* The page Log files, as the settings module registers it. */
	axis_web_logs_register_page(NULL, web);
}

static void
start_server(
	Fixture    *fx,
	AxisDbPool *pool
){
	AxisWebLimitsOptions limits;
	AxisAccessLogOptions access;
	AxisModuleInfo info;
	GError *error = NULL;

	fx->registry = axis_module_registry_new();
	memset(&info, 0, sizeof(info));
	info.id = "pages";
	info.name = "Pages";
	info.register_routes = pages_routes;
	g_assert_true(axis_module_registry_register(fx->registry, &info, NULL, &error));
	g_assert_no_error(error);

	fx->server = htmx_server_new();
	memset(&limits, 0, sizeof(limits));
	limits.head_timeout_ms = 5000;
	limits.body_timeout_ms = 5000;
	limits.idle_timeout_ms = 5000;
	fx->limits = axis_web_limits_install(fx->server, &limits);
	memset(&access, 0, sizeof(access));
	access.stream = AXIS_LOG_STREAM_ACCESS;
	access.api_prefix = AXIS_WORKER_API_PREFIX;
	access.secret_prefixes = axis_web_auth_secret_path_prefixes();
	access.routine = axis_web_auth_is_routine_request;
	axis_access_log_install(fx->server, &access);
	g_assert_true(htmx_server_listen_on(fx->server, "127.0.0.1", 0, &error));
	g_assert_no_error(error);
	fx->auth = axis_web_auth_new(pool, "", AXIS_SECURE_COOKIES_AUTO, &error);
	g_assert_no_error(error);
	fx->tokens = axis_worker_tokens_new();
	fx->worker_token = axis_random_token();
	{
		g_autofree gchar *hash = axis_token_hash(fx->worker_token);

		axis_worker_tokens_put(fx->tokens, 1, "garage", hash, FALSE);
	}
	axis_web_auth_set_worker_tokens(fx->auth, fx->tokens);
	fx->web = axis_web_new(fx->server, fx->registry, fx->auth);
	fx->hub = axis_web_hub_new(NULL);
	axis_web_hub_install(fx->hub, fx->web, fx->auth);
	g_assert_true(htmx_server_start(fx->server, &error));
	g_assert_no_error(error);
	fx->port = axis_test_web_port(fx->server);
	fx->session = soup_session_new_with_options("timeout", 20, "idle-timeout", 20, NULL);
}

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	memset(fx, 0, sizeof(*fx));
	axis_test_log_init();
	axis_test_log_reset();
	fx->scratch = axis_test_storage_dir_new();
	fx->dir = g_build_filename(fx->scratch, "logs", NULL);
	axis_log_files_install(open_files(fx->dir, 0, 10, 20, 0));
	start_server(fx, NULL);
}

static void
stop_server(Fixture *fx)
{
	g_clear_object(&fx->session);
	if (fx->server != NULL)
		htmx_server_stop(fx->server);
	if (fx->auth != NULL)
		axis_web_auth_stop(fx->auth);
	g_clear_pointer(&fx->web, axis_web_free);
	g_clear_pointer(&fx->hub, axis_web_hub_free);
	g_clear_pointer(&fx->auth, axis_web_auth_free);
	g_clear_pointer(&fx->tokens, axis_worker_tokens_free);
	g_clear_pointer(&fx->worker_token, axis_secret_free);
	g_clear_object(&fx->server);
	g_clear_pointer(&fx->registry, axis_module_registry_free);
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	stop_server(fx);
	axis_log_files_shutdown();
	g_free(fx->dir);
	axis_test_storage_dir_free(fx->scratch);
	axis_test_log_reset();
}

/* The text of @name once it has at least @lines lines (the line of a
 * request is written when the connection has sent its answer, which the
 * client may see first). */
static gchar *
wait_lines(
	Fixture     *fx,
	const gchar *name,
	guint        lines
){
	gint64 until = g_get_monotonic_time() + AXIS_TEST_WAIT_MS * 1000;
	gchar *text = NULL;

	for (;;) {
		axis_log_files_flush_installed();
		g_free(text);
		text = read_log(fx->dir, name);
		if (count_lines(text) >= lines || g_get_monotonic_time() > until)
			return text;
		axis_test_pump_for(10);
	}
}

static AxisTestReply
request(
	Fixture     *fx,
	const gchar *method,
	const gchar *path,
	const gchar *cookie,
	const gchar *form
){
	return axis_test_web_request(fx->session, fx->port, method, path, cookie, NULL, form);
}

/* One line for each request, with its status, user, client and size; no
 * query string; a secret in a path masked; routine requests left out. */
static void
test_web_lines(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *admin = axis_web_auth_open_test_session(fx->auth, "made-up-admin", AXIS_USER_ROLE_ADMIN);
	g_autofree gchar *text = NULL;
	g_autofree gchar *expected = NULL;
	g_auto(GStrv) lines = NULL;
	g_auto(GStrv) fields = NULL;
	AxisTestReply reply;
	gsize page_bytes;

	reply = request(fx, "GET", "/plain?q=made-up-query&token=made-up-secret-value", admin, NULL);
	g_assert_cmpuint(reply.status, ==, 200);
	page_bytes = reply.length;
	axis_test_reply_clear(&reply);
	reply = request(fx, "GET", "/no-such-page", NULL, NULL);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	reply = request(fx, "GET", AXIS_WEB_PREVIEW_LINK_PREFIX "file/bWFkZS11cC10b2tlbg", NULL, NULL);
	axis_test_reply_clear(&reply);
	/* Routine: a probe's success and a static file are left out. */
	reply = request(fx, "GET", "/livez", NULL, NULL);
	g_assert_cmpuint(reply.status, ==, 200);
	axis_test_reply_clear(&reply);
	reply = request(fx, "GET", "/favicon.ico", NULL, NULL);
	axis_test_reply_clear(&reply);

	text = wait_lines(fx, "access.log", 3);
	axis_test_pump_for(100);
	g_free(text);
	text = wait_lines(fx, "access.log", 3);
	lines = g_strsplit(text, "\n", -1);
	g_assert_cmpuint(count_lines(text), ==, 3);
	g_assert_null(strstr(text, "made-up-query"));
	g_assert_null(strstr(text, "made-up-secret-value"));
	g_assert_null(strstr(text, "bWFkZS11cC10b2tlbg"));
	g_assert_null(strstr(text, "/livez"));
	g_assert_null(strstr(text, "/favicon.ico"));

	fields = g_strsplit(lines[0], " ", -1);
	g_assert_cmpuint(g_strv_length(fields), ==, 8);
	g_assert_true(g_str_has_suffix(fields[0], "Z"));
	g_assert_cmpstr(fields[1], ==, "made-up-admin");
	g_assert_cmpstr(fields[2], ==, "127.0.0.1");
	g_assert_cmpstr(fields[3], ==, "GET");
	g_assert_cmpstr(fields[4], ==, "/plain");
	g_assert_cmpstr(fields[5], ==, "200");
	expected = g_strdup_printf("%" G_GSIZE_FORMAT, page_bytes);
	g_assert_cmpstr(fields[6], ==, expected);
	g_assert_nonnull(strstr(lines[1], " - 127.0.0.1 GET /no-such-page 303 "));
	g_assert_nonnull(strstr(lines[2], " GET /play/file/[hidden] "));
	g_assert_null(read_log(fx->dir, "api.log"));
}

/* A worker's request goes to api.log, naming the worker, never its key. */
static void
test_web_worker_api(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *bearer = g_strdup_printf("Bearer %s", fx->worker_token);
	g_autofree gchar *url = g_strdup_printf("http://127.0.0.1:%u" AXIS_WORKER_API_PREFIX "echo", (guint)fx->port);
	g_autoptr(SoupMessage) message = soup_message_new("POST", url);
	g_autoptr(GBytes) body = g_bytes_new_static("{}", 2);
	g_autoptr(GBytes) answer = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *api = NULL;
	g_autofree gchar *access = NULL;

	soup_message_headers_append(soup_message_get_request_headers(message), "Authorization", bearer);
	soup_message_set_request_body_from_bytes(message, "application/json", body);
	answer = axis_test_web_send(fx->session, message, &error);
	g_assert_no_error(error);
	g_assert_cmpuint(soup_message_get_status(message), ==, 200);
	/* A request its handler calls routine is left out while it succeeds, as
	 * a worker's claim that was given nothing is; one that fails is written. */
	{
		const gchar *paths[] = { "idle", "idle?fail=1", NULL };
		guint i;

		for (i = 0; paths[i] != NULL; i++) {
			g_autofree gchar *idle_url = g_strdup_printf("http://127.0.0.1:%u" AXIS_WORKER_API_PREFIX "%s",
				(guint)fx->port, paths[i]);
			g_autoptr(SoupMessage) idle = soup_message_new("POST", idle_url);
			g_autoptr(GBytes) idle_body = g_bytes_new_static("{}", 2);
			g_autoptr(GBytes) idle_answer = NULL;

			soup_message_headers_append(soup_message_get_request_headers(idle), "Authorization", bearer);
			soup_message_set_request_body_from_bytes(idle, "application/json", idle_body);
			idle_answer = axis_test_web_send(fx->session, idle, &error);
			g_assert_no_error(error);
			g_assert_cmpuint(soup_message_get_status(idle), ==, i == 0 ? 200 : 503);
		}
	}
	api = wait_lines(fx, "api.log", 2);
	axis_test_pump_for(100);
	g_free(api);
	api = wait_lines(fx, "api.log", 2);
	g_assert_cmpuint(count_lines(api), ==, 2);
	g_assert_null(strstr(api, "idle 200 "));
	g_assert_nonnull(strstr(api, " worker:garage - 127.0.0.1 POST " AXIS_WORKER_API_PREFIX "idle 503 "));
	g_assert_nonnull(strstr(api, " worker:garage - 127.0.0.1 POST " AXIS_WORKER_API_PREFIX "echo 200 "));
	g_assert_null(strstr(api, fx->worker_token));
	access = read_log(fx->dir, "access.log");
	g_assert_true(access == NULL || strstr(access, "echo") == NULL);
}

/* A login: its password, the form's token and the session's cookie are in
 * no file.  Needs the database. */
static void
test_web_login(void)
{
	g_autoptr(AxisTestDb) db = axis_test_db_new();
	g_autoptr(GError) error = NULL;
	g_autoptr(SoupCookieJar) jar = NULL;
	g_autofree gchar *hash = NULL;
	g_autofree gchar *token = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *all = NULL;
	AxisDbPool *pool;
	Fixture fx;
	AxisTestReply reply;
	GSList *cookies;
	GSList *l;
	const gchar *start;

	if (db == NULL) {
		g_test_skip("no database");
		return;
	}
	memset(&fx, 0, sizeof(fx));
	axis_test_log_init();
	axis_test_log_reset();
	pool = axis_db_pool_new(axis_test_db_get_url(db), 4, &error);
	g_assert_no_error(error);
	g_assert_true(axis_db_migrate(pool, &error));
	g_assert_no_error(error);
	hash = axis_password_hash("made-up-password-4471", &error);
	g_assert_no_error(error);
	{
		g_autoptr(AxisUser) user = axis_user_store_create(pool, "made-up-viewer", hash, AXIS_USER_ROLE_USER, &error);

		g_assert_no_error(error);
	}
	fx.scratch = axis_test_storage_dir_new();
	fx.dir = g_build_filename(fx.scratch, "logs", NULL);
	axis_log_files_install(open_files(fx.dir, 0, 10, 20, 0));
	start_server(&fx, pool);
	jar = soup_cookie_jar_new();
	soup_session_add_feature(fx.session, SOUP_SESSION_FEATURE(jar));

	reply = request(&fx, "GET", "/login", NULL, NULL);
	g_assert_cmpuint(reply.status, ==, 200);
	start = strstr(reply.body, "name=\"_csrf\"");
	g_assert_nonnull(start);
	start = strstr(start, "value=\"");
	g_assert_nonnull(start);
	start += strlen("value=\"");
	token = g_strndup(start, strchr(start, '"') - start);
	axis_test_reply_clear(&reply);
	form = g_strdup_printf("_csrf=%s&username=made-up-viewer&password=made-up-password-4471", token);
	reply = request(&fx, "POST", "/login?next=%2Fplain", NULL, form);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	reply = request(&fx, "GET", "/plain", NULL, NULL);
	g_assert_cmpuint(reply.status, ==, 200);
	axis_test_reply_clear(&reply);

	g_free(wait_lines(&fx, "access.log", 3));
	all = g_strconcat("", NULL);
	{
		const gchar *names[] = { "axis.log", "access.log", "api.log", "audit.log", NULL };
		guint i;

		for (i = 0; names[i] != NULL; i++) {
			g_autofree gchar *text = read_log(fx.dir, names[i]);
			gchar *joined = g_strconcat(all, text != NULL ? text : "", NULL);

			g_free(all);
			all = joined;
		}
	}
	g_assert_nonnull(strstr(all, " - 127.0.0.1 POST /login 303 "));
	g_assert_nonnull(strstr(all, " made-up-viewer 127.0.0.1 GET /plain 200 "));
	g_assert_null(strstr(all, "made-up-password-4471"));
	g_assert_null(strstr(all, "password="));
	g_assert_null(strstr(all, token));
	g_assert_null(strstr(all, "next="));
	cookies = soup_cookie_jar_all_cookies(jar);
	g_assert_nonnull(cookies);
	for (l = cookies; l != NULL; l = l->next)
		g_assert_null(strstr(all, soup_cookie_get_value(l->data)));
	g_slist_free_full(cookies, (GDestroyNotify)soup_cookie_free);

	stop_server(&fx);
	axis_log_files_shutdown();
	axis_db_pool_free(pool);
	g_free(fx.dir);
	axis_test_storage_dir_free(fx.scratch);
	axis_test_log_reset();
}

/* An event stream is one line, when it ends, with how long it lasted. */
static void
test_web_stream_once(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *viewer = axis_web_auth_open_test_session(fx->auth, "made-up-viewer", AXIS_USER_ROLE_USER);
	AxisTestStream *stream = axis_test_stream_open(fx->port, "/events?topic=news", viewer, 0);
	g_autofree gchar *text = NULL;
	g_auto(GStrv) fields = NULL;
	gchar *line;

	g_assert_cmpuint(axis_test_stream_get_status(stream), ==, 200);
	g_assert_true(axis_test_stream_wait_for(stream, ": open", AXIS_TEST_WAIT_MS));
	axis_test_pump_for(400);
	axis_log_files_flush_installed();
	text = read_log(fx->dir, "access.log");
	g_assert_true(text == NULL || strstr(text, "/events") == NULL);
	g_clear_pointer(&text, g_free);

	axis_test_stream_free(stream);
	text = wait_lines(fx, "access.log", 1);
	axis_test_pump_for(300);
	g_free(text);
	text = wait_lines(fx, "access.log", 1);
	g_assert_cmpuint(count_of(text, "/events"), ==, 1);
	g_assert_null(strstr(text, "topic"));
	line = strstr(text, "made-up-viewer");
	g_assert_nonnull(line);
	*strchr(line, '\n') = '\0';
	fields = g_strsplit(line, " ", -1);
	g_assert_cmpuint(g_strv_length(fields), ==, 7);
	g_assert_cmpstr(fields[2], ==, "GET");
	g_assert_cmpstr(fields[3], ==, "/events");
	g_assert_cmpstr(fields[4], ==, "200");
	g_assert_cmpuint(g_ascii_strtoull(fields[6], NULL, 10), >=, 350);
}

/* A refusal the limits write on the connection themselves is logged too. */
static void
test_web_refused(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *admin = axis_web_auth_open_test_session(fx->auth, "made-up-admin", AXIS_USER_ROLE_ADMIN);
	g_autofree gchar *text = NULL;
	AxisTestReply reply;

	axis_web_limits_set_bodies(fx->limits, FALSE);
	reply = request(fx, "POST", "/poke", admin, "made-up-field=made-up-form-value");
	g_assert_cmpuint(reply.status, ==, 503);
	axis_test_reply_clear(&reply);
	text = wait_lines(fx, "access.log", 1);
	g_assert_nonnull(strstr(text, " - 127.0.0.1 POST /poke 503 "));
	g_assert_null(strstr(text, "made-up-form-value"));
	g_assert_cmpuint(count_lines(text), ==, 1);
}

/* The page and its downloads: administrators only, a log's name only. */
static void
test_web_page(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *admin = axis_web_auth_open_test_session(fx->auth, "made-up-admin", AXIS_USER_ROLE_ADMIN);
	g_autofree gchar *viewer = axis_web_auth_open_test_session(fx->auth, "made-up-viewer", AXIS_USER_ROLE_USER);
	g_autofree gchar *outside = g_build_filename(fx->scratch, "outside.txt", NULL);
	g_autofree gchar *link = g_build_filename(fx->dir, "axis.log.1", NULL);
	static const gchar *const refused[] = {
		"/admin/logs/file/..%2Foutside.txt", "/admin/logs/file/axis.log.0", "/admin/logs/file/notes.txt",
		"/admin/logs/file/axis.log.11", "/admin/logs/file/%2E%2E", "/admin/logs/file/axis.log%00", NULL
	};
	AxisTestReply reply;
	guint i;

	axis_log_files_write_installed(AXIS_LOG_STREAM_MAIN, "a made-up line to download", -1);
	write_file(fx->dir, "notes.txt", "another program's file\n");
	write_file(fx->scratch, "outside.txt", "outside the log folder\n");
	g_assert_cmpint(symlink(outside, link), ==, 0);
	axis_log_files_flush_installed();

	reply = request(fx, "GET", "/admin/logs", admin, NULL);
	g_assert_cmpuint(reply.status, ==, 200);
	g_assert_nonnull(strstr(reply.body, "Log files"));
	g_assert_nonnull(strstr(reply.body, "href=\"/admin/logs/file/axis.log\""));
	g_assert_nonnull(strstr(reply.body, fx->dir));
	g_assert_null(strstr(reply.body, "notes.txt"));
	g_assert_null(strstr(reply.body, "/admin/logs/file/axis.log.1"));
	/* The portal's files are in the portal's own folder. */
	g_assert_nonnull(strstr(reply.body, "The request portal (axis-portal) writes its own log files, axis.log and "
		"access.log, in a folder of its own when its log_dir (AXIS_PORTAL_LOG_DIR) is set. Axis cannot read that "
		"folder, so they are not listed here: read them where the portal writes them."));
	axis_test_web_assert_tables(reply.body);
	axis_test_reply_clear(&reply);

	reply = request(fx, "GET", "/admin/logs/file/axis.log", admin, NULL);
	g_assert_cmpuint(reply.status, ==, 200);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Content-Disposition"), ==, "attachment; filename=\"axis.log\"");
	g_assert_true(g_str_has_prefix(axis_test_reply_header(&reply, "Content-Type"), "text/plain"));
	g_assert_nonnull(strstr(reply.body, "a made-up line to download\n"));
	axis_test_reply_clear(&reply);

	/* A viewer gets neither. */
	reply = request(fx, "GET", "/admin/logs", viewer, NULL);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = request(fx, "GET", "/admin/logs/file/axis.log", viewer, NULL);
	g_assert_cmpuint(reply.status, ==, 403);
	g_assert_null(strstr(reply.body, "a made-up line to download"));
	axis_test_reply_clear(&reply);

	/* No other file: not a name outside the log files' names, not a link. */
	for (i = 0; refused[i] != NULL; i++) {
		reply = request(fx, "GET", refused[i], admin, NULL);
		/* The shell refuses an encoded "/" itself (400); the page any
		 * other name (404). */
		if (reply.status != 404 && reply.status != 400)
			g_error("%s: expected 404 or 400, got %u", refused[i], reply.status);
		g_assert_null(strstr(reply.body, "outside the log folder"));
		g_assert_null(strstr(reply.body, "another program's file"));
		axis_test_reply_clear(&reply);
	}
	reply = request(fx, "GET", "/admin/logs/file/axis.log.1", admin, NULL);
	g_assert_cmpuint(reply.status, ==, 404);
	g_assert_null(strstr(reply.body, "outside the log folder"));
	axis_test_reply_clear(&reply);
}

/* ── The real daemon ────────────────────────────────────────────── */

typedef struct
{
	GSubprocess *proc;
	gchar       *scratch;
	gchar       *data_dir;
	guint16      port;
} Daemon;

static void
child_setup(gpointer user_data)
{
	prctl(PR_SET_PDEATHSIG, SIGKILL);
}

static void
daemon_start(
	Daemon      *fx,
	const gchar *log_dir
){
	static const gchar *const clean[] = {
		"AXIS_LISTEN_HOST", "AXIS_LISTEN_PORT", "AXIS_DATABASE_URL", "AXIS_DATABASE_URL_FILE",
		"AXIS_DATABASE_POOL_SIZE", "AXIS_DATABASE_WAIT", "AXIS_LOG_LEVEL", "AXIS_LOG_FORMAT", "AXIS_LOG_FILES",
		"AXIS_LOG_DIR", "AXIS_LOG_MAX_SIZE", "AXIS_LOG_KEEP", "AXIS_LOG_KEEP_AUDIT", "AXIS_LOG_MAX_TOTAL",
		"AXIS_LOG_ACCESS_ROUTINE", "AXIS_TRUSTED_PROXIES", "AXIS_DATA_DIR", "AXIS_ADMIN_USERNAME",
		"AXIS_ADMIN_PASSWORD", "AXIS_ADMIN_PASSWORD_FILE", "AXIS_METRICS_TOKEN", "AXIS_METRICS_TOKEN_FILE", NULL
	};
	g_autoptr(GSubprocessLauncher) launcher = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *port = NULL;
	g_autofree gchar *url = NULL;
	const gchar *argv[] = { AXISD_PATH, NULL };
	guint i;

	fx->data_dir = g_build_filename(fx->scratch, "data", NULL);
	fx->port = axis_test_free_port();
	port = g_strdup_printf("%u", (guint)fx->port);
	/* Nothing listens there: the daemon waits for its database. */
	url = g_strdup_printf("postgresql://axis:made-up-pw@127.0.0.1:%u/axis", (guint)axis_test_free_port());
	launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDERR_SILENCE | G_SUBPROCESS_FLAGS_STDOUT_SILENCE);
	for (i = 0; clean[i] != NULL; i++)
		g_subprocess_launcher_unsetenv(launcher, clean[i]);
	g_subprocess_launcher_setenv(launcher, "AXIS_DATA_DIR", fx->data_dir, TRUE);
	g_subprocess_launcher_setenv(launcher, "AXIS_LISTEN_HOST", "127.0.0.1", TRUE);
	g_subprocess_launcher_setenv(launcher, "AXIS_LISTEN_PORT", port, TRUE);
	g_subprocess_launcher_setenv(launcher, "AXIS_DATABASE_URL", url, TRUE);
	if (log_dir != NULL)
		g_subprocess_launcher_setenv(launcher, "AXIS_LOG_DIR", log_dir, TRUE);
	axis_test_offline_launcher(launcher, NULL);
	g_subprocess_launcher_set_child_setup(launcher, child_setup, NULL, NULL);
	fx->proc = g_subprocess_launcher_spawnv(launcher, argv, &error);
	g_assert_no_error(error);
}

static void
daemon_stop(Daemon *fx)
{
	if (fx->proc != NULL) {
		g_subprocess_force_exit(fx->proc);
		g_subprocess_wait(fx->proc, NULL, NULL);
		g_clear_object(&fx->proc);
	}
	g_clear_pointer(&fx->data_dir, g_free);
}

/* The status of GET @path, waiting for the daemon to listen; 0 if it
 * never did. */
static guint
daemon_get(
	Daemon      *fx,
	const gchar *path
){
	g_autoptr(SoupSession) session = soup_session_new_with_options("timeout", 5, NULL);
	g_autofree gchar *url = g_strdup_printf("http://127.0.0.1:%u%s", (guint)fx->port, path);
	gint64 until = g_get_monotonic_time() + 20 * G_USEC_PER_SEC;

	while (g_get_monotonic_time() < until) {
		g_autoptr(SoupMessage) message = soup_message_new("GET", url);
		g_autoptr(GBytes) reply = soup_session_send_and_read(session, message, NULL, NULL);

		if (reply != NULL)
			return soup_message_get_status(message);
		g_usleep(50 * 1000);
	}
	return 0;
}

static gchar *
wait_in_file(
	const gchar *dir,
	const gchar *name,
	const gchar *needle
){
	gint64 until = g_get_monotonic_time() + 10 * G_USEC_PER_SEC;

	while (g_get_monotonic_time() < until) {
		gchar *text = read_log(dir, name);

		if (text != NULL && strstr(text, needle) != NULL)
			return text;
		g_free(text);
		g_usleep(50 * 1000);
	}
	return NULL;
}

/* The daemon writes its files in the data directory's folder logs, the
 * start-up first, and a line for a request it refused while it waits. */
static void
test_daemon_writes(void)
{
	Daemon fx;
	g_autofree gchar *dir = NULL;
	g_autofree gchar *main_log = NULL;
	g_autofree gchar *access = NULL;

	memset(&fx, 0, sizeof(fx));
	fx.scratch = axis_test_storage_dir_new();
	daemon_start(&fx, NULL);
	dir = g_build_filename(fx.data_dir, "logs", NULL);
	g_assert_cmpuint(daemon_get(&fx, "/livez"), ==, 200);
	g_assert_cmpuint(daemon_get(&fx, "/made-up-page?made-up-query=1"), ==, 503);

	access = wait_in_file(dir, "access.log", " GET /made-up-page 503 ");
	g_assert_nonnull(access);
	g_assert_null(strstr(access, "made-up-query"));
	g_assert_null(strstr(access, "/livez"));
	main_log = wait_in_file(dir, "axis.log", "log files: in ");
	g_assert_nonnull(main_log);
	g_assert_nonnull(strstr(main_log, "starting: "));
	g_assert_true(strstr(main_log, "starting: ") < strstr(main_log, "log files: in "));
	g_assert_null(strstr(main_log, "made-up-pw"));
	g_assert_cmpuint(mode_of(dir), ==, 0750);
	{
		g_autofree gchar *path = g_build_filename(dir, "axis.log", NULL);

		g_assert_cmpuint(mode_of(path), ==, 0640);
	}
	daemon_stop(&fx);
	axis_test_storage_dir_free(fx.scratch);
}

/* A log folder the daemon cannot make does not stop it: it answers. */
static void
test_daemon_unwritable(void)
{
	Daemon fx;
	g_autofree gchar *blocked = NULL;

	memset(&fx, 0, sizeof(fx));
	fx.scratch = axis_test_storage_dir_new();
	write_file(fx.scratch, "blocker", "a file where the log folder's parent should be\n");
	blocked = g_build_filename(fx.scratch, "blocker", "logs", NULL);
	daemon_start(&fx, blocked);
	g_assert_cmpuint(daemon_get(&fx, "/livez"), ==, 200);
	g_assert_cmpuint(daemon_get(&fx, "/made-up-page"), ==, 503);
	/* Still running. */
	g_assert_nonnull(g_subprocess_get_identifier(fx.proc));
	daemon_stop(&fx);
	axis_test_storage_dir_free(fx.scratch);
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);

	g_test_add_func("/log-files/names", test_names);
	g_test_add_func("/log-files/rotate/at-size", test_rotate_at_size);
	g_test_add_func("/log-files/rotate/keep-zero", test_keep_zero);
	g_test_add_func("/log-files/rotate/keep-audit", test_keep_audit);
	g_test_add_func("/log-files/rotate/folder-cap", test_folder_cap);
	g_test_add_func("/log-files/threads", test_threads);
	g_test_add_func("/log-files/queue-full", test_queue_full);
	g_test_add_func("/log-files/folder/recreated", test_recreated);
	g_test_add_func("/log-files/folder/symlink-not-followed", test_symlink_not_followed);
	g_test_add_func("/log-files/folder/unwritable-refused", test_unwritable_refused);
	g_test_add_func("/log-files/format/text", test_format_text);
	g_test_add_func("/log-files/format/escapes", test_format_escapes);
	g_test_add_func("/log-files/format/long", test_format_long);
	g_test_add_func("/log-files/format/json", test_format_json);
	g_test_add_func("/log-files/format/mask-path", test_mask_path);
	g_test_add_func("/log-files/tee", test_tee);
	g_test_add("/log-files/web/lines", Fixture, NULL, fixture_setup, test_web_lines, fixture_teardown);
	g_test_add("/log-files/web/worker-api", Fixture, NULL, fixture_setup, test_web_worker_api, fixture_teardown);
	g_test_add("/log-files/web/stream-once", Fixture, NULL, fixture_setup, test_web_stream_once, fixture_teardown);
	g_test_add("/log-files/web/refused", Fixture, NULL, fixture_setup, test_web_refused, fixture_teardown);
	g_test_add("/log-files/web/page", Fixture, NULL, fixture_setup, test_web_page, fixture_teardown);
	g_test_add_func("/log-files/web/login", test_web_login);
	g_test_add_func("/log-files/daemon/writes", test_daemon_writes);
	g_test_add_func("/log-files/daemon/unwritable", test_daemon_unwritable);

	return g_test_run();
}
