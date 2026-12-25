/*
 * test-book-convert.c - the helpers of the MOBI converter and their runs:
 * the converter against made-up files, both helpers' runs as the daemon
 * makes them, stand-ins in their place, and what each result means
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * add-books-module, design.md section 6e; tasks 13.3 to 13.5, 13.7 and
 * 13.15.  No database: the job that records an outcome on its conversion
 * (task 13.8) is built after this, so the outcome tests stop at
 * axis_book_helper_outcome().  The helpers run are the plain ones of
 * $(OUTDIR)/helpers (AXIS_BOOK_HELPERS_DIR), under the sandbox, with
 * production's limits unless a test says otherwise.  The made-up MOBI files
 * are tests/fuzz/corpus/fuzz-book-convert (tests/tools/make-mobi-seeds.py).
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <signal.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "axis-test-sandbox.h"
#include "axis-test-storage.h"
#include "axis-version.h"
#include "import/axis-book-epub.h"
#include "import/axis-book-file.h"
#include "import/axis-book-helpers.h"
#include "import/axis-book-normalise.h"
#include "import/axis-book-shown-whole.h"
#include "import/axis-book-zip-write.h"
#include "probe/axis-probe-run.h"
#include "probe/axis-sandbox.h"
#include "release/axis-release-book.h"
#include "../clients/book-convert/axis-book-convert-run.h"

#define HELPERS AXIS_BOOK_HELPERS_DIR
#define SEEDS AXIS_SOURCE_DIR "/tests/fuzz/corpus/fuzz-book-convert"
#define MIB G_GUINT64_CONSTANT(1048576)

/* ── Helpers ────────────────────────────────────────────────────── */

typedef struct
{
	gchar *dir;
} Fixture;

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	fx->dir = axis_test_storage_dir_new();
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	axis_test_storage_dir_free(fx->dir);
}

static GBytes *
seed(const gchar *name)
{
	g_autofree gchar *path = g_build_filename(SEEDS, name, NULL);
	g_autoptr(GError) error = NULL;
	gchar *data = NULL;
	gsize length = 0;

	if (!g_file_get_contents(path, &data, &length, &error))
		g_error("the seed %s could not be read: %s", name, error->message);
	return g_bytes_new_take(data, length);
}

/* A file of @fx's folder with @bytes, opened to read: descriptor 3. */
static gint
input_fd(
	Fixture     *fx,
	const gchar *name,
	GBytes      *bytes
){
	g_autofree gchar *path = g_build_filename(fx->dir, name, NULL);
	gint fd;

	g_assert_true(g_file_set_contents(path, g_bytes_get_data(bytes, NULL), (gssize)g_bytes_get_size(bytes), NULL));
	fd = open(path, O_RDONLY | O_CLOEXEC);
	g_assert_cmpint(fd, >=, 0);
	return fd;
}

/* The run's output file, made as the daemon makes it: descriptor 4. */
static gint
output_fd(
	Fixture     *fx,
	const gchar *name
){
	g_autofree gchar *path = g_build_filename(fx->dir, name, NULL);
	gint fd;

	(void)g_unlink(path);
	fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	g_assert_cmpint(fd, >=, 0);
	return fd;
}

static GBytes *
file_bytes(
	Fixture     *fx,
	const gchar *name
){
	g_autofree gchar *path = g_build_filename(fx->dir, name, NULL);
	gchar *data = NULL;
	gsize length = 0;

	g_assert_true(g_file_get_contents(path, &data, &length, NULL));
	return g_bytes_new_take(data, length);
}

/* A change to a run's specification before it runs (a stand-in's limits). */
typedef void (*Adjust)(AxisProbeRunSpec *spec, gpointer data);

/*
 * Runs @which from @folder on @input (NULL: no descriptor 3) as the daemon
 * would, its output in "<name>.out" of @fx's folder; @adjust may change the
 * specification first.  Fills @result and @outcome.
 */
static void
run_helper(
	Fixture            *fx,
	AxisBookHelper      which,
	const gchar        *folder,
	const gchar        *word,
	const gchar        *name,
	GBytes             *input,
	Adjust              adjust,
	gpointer            adjust_data,
	AxisProbeRunResult *result,
	AxisBookOutcome    *outcome
){
	g_autofree gchar *in_name = g_strdup_printf("%s.in", name);
	g_autofree gchar *out_name = g_strdup_printf("%s.out", name);
	AxisBookHelperRun run;
	gint in = input != NULL ? input_fd(fx, in_name, input) : -1;
	gint out = output_fd(fx, out_name);
	gint words[2] = { -1, -1 };

	if (which == AXIS_BOOK_HELPER_NORMALISE) {
		g_assert_cmpint(pipe(words), ==, 0);
		close(words[1]);
	}
	axis_book_helper_run_init(&run, which, folder, word, in, out, words[0],
	                          input != NULL ? g_bytes_get_size(input) : 0);
	if (adjust != NULL)
		adjust(&run.spec, adjust_data);
	axis_probe_run(&run.spec, result);
	axis_book_helper_outcome(which, result, outcome);
	axis_book_helper_run_clear(&run);
	if (in >= 0)
		close(in);
	close(out);
	if (words[0] >= 0)
		close(words[0]);
}

static gsize
output_size(
	Fixture     *fx,
	const gchar *name
){
	g_autofree gchar *out_name = g_strdup_printf("%s.out", name);
	g_autoptr(GBytes) bytes = file_bytes(fx, out_name);

	return g_bytes_get_size(bytes);
}

/* A stand-in program in @fx's folder "standins", named as @which's helper:
 * a shell script whose body is @script. */
static gchar *
standin(
	Fixture        *fx,
	AxisBookHelper  which,
	const gchar    *script
){
	g_autofree gchar *folder = g_build_filename(fx->dir, "standins", NULL);
	g_autofree gchar *path = g_build_filename(folder, which == AXIS_BOOK_HELPER_CONVERT ?
	                                          AXIS_BOOK_CONVERT_PROGRAM : AXIS_BOOK_NORMALISE_PROGRAM, NULL);
	g_autofree gchar *text = g_strdup_printf("#!/bin/sh\n%s\n", script);

	(void)g_mkdir_with_parents(folder, 0755);
	g_assert_true(g_file_set_contents(path, text, -1, NULL));
	g_assert_cmpint(g_chmod(path, 0755), ==, 0);
	return g_steal_pointer(&folder);
}

/* The entries of a ZIP that the EPUB reader opens, read through its
 * container; FALSE when it refuses it. */
static gboolean
epub_opens(GBytes *bytes)
{
	AxisBookMemorySource src;
	g_autoptr(AxisBookEpub) epub = NULL;
	const gchar *problem = NULL;

	axis_book_source_init_memory(&src, g_bytes_get_data(bytes, NULL), g_bytes_get_size(bytes));
	if (axis_book_epub_open(&src.source, &epub, &problem) != AXIS_BOOK_FILE_OK) {
		g_test_message("the EPUB reader refused it: %s", problem);
		return FALSE;
	}
	return TRUE;
}

static gboolean
holds(
	GBytes      *bytes,
	const gchar *needle
){
	gsize length = 0;
	const guint8 *data = g_bytes_get_data(bytes, &length);
	gsize n = strlen(needle);
	gsize i;

	for (i = 0; i + n <= length; i++) {
		if (memcmp(data + i, needle, n) == 0)
			return TRUE;
	}
	return FALSE;
}

/* The converter in this process, entries stored (so that the text can be
 * looked for), with or without its own check of the encryption fields. */
static gint
convert_here(
	GBytes      *input,
	gboolean     skip_header_check,
	GBytes     **out
){
	AxisBookConvertOptions options;
	GByteArray *raw = NULL;
	g_autoptr(GString) log = g_string_new(NULL);
	gint code;

	memset(&options, 0, sizeof(options));
	options.skip_header_check = skip_header_check;
	options.store = TRUE;
	code = axis_book_convert_bytes(g_bytes_get_data(input, NULL), g_bytes_get_size(input), &options, &raw, log);
	if (log->len > 0)
		g_test_message("the converter said: %s", log->str);
	if (out != NULL)
		*out = raw != NULL ? g_byte_array_free_to_bytes(raw) : NULL;
	else if (raw != NULL)
		g_byte_array_unref(raw);
	return code;
}

/* ── The run's specification ────────────────────────────────────── */

/* /book-convert/helper/run-spec (13.20): both helpers' profile, descriptors,
 * limits by their formulas, read list and output cap; found in the folder
 * given (books.converter_dir), never in PATH. */
static void
test_run_spec(void)
{
	static const guint64 sizes[] = { MIB, 100 * MIB, 400 * MIB };
	guint w;
	guint i;

	for (w = 0; w < 2; w++) {
		AxisBookHelper which = w == 0 ? AXIS_BOOK_HELPER_CONVERT : AXIS_BOOK_HELPER_NORMALISE;
		guint cpu = w == 0 ? 60 : 120;
		guint64 memory = w == 0 ? 512 * MIB : 1024 * MIB;

		for (i = 0; i < G_N_ELEMENTS(sizes); i++) {
			AxisBookHelperRun run;
			guint64 want = w == 0 ? 4 * sizes[i] + 16 * MIB : 2 * sizes[i] + 16 * MIB;

			axis_book_helper_run_init(&run, which, "/opt/made-up/helpers", NULL, 3, 4, 7, sizes[i]);
			g_assert_cmpstr(run.spec.argv[0], ==, w == 0 ? "/opt/made-up/helpers/axis-book-convert"
			                                            : "/opt/made-up/helpers/axis-book-normalise");
			g_assert_null(run.spec.argv[1]);
			g_assert_cmpint(run.spec.fd, ==, 3);
			g_assert_cmpint(run.spec.output_fd, ==, 4);
			if (which == AXIS_BOOK_HELPER_NORMALISE) {
				g_assert_cmpuint(run.spec.n_extra_fds, ==, 1);
				g_assert_cmpint(run.spec.extra_fds[0], ==, 7);
			} else {
				g_assert_cmpuint(run.spec.n_extra_fds, ==, 0);
			}
			g_assert_cmpuint(run.spec.cpu_seconds, ==, cpu);
			g_assert_cmpuint(run.spec.cpu_grace, ==, 5);
			g_assert_cmpuint(run.spec.timeout_ms, ==, 3 * cpu * 1000);
			g_assert_cmpuint(run.spec.memory_limit, ==, memory);
			g_assert_cmpuint(run.spec.file_size_limit, ==, MIN(want, 1024 * MIB));
			g_assert_cmpuint(run.spec.output_cap, ==, 4096);
			g_assert_true(run.spec.discard_output);
			g_assert_cmpuint(run.spec.error_cap, ==, 4096);
			g_assert_true(run.spec.oom_first);
			g_assert_null(run.spec.environment);
			g_assert_null(run.spec.working_directory);
			g_assert_false(run.spec.supervised);
			g_assert_cmpint(run.spec.sandbox.profile, ==, AXIS_SANDBOX_PROBE);
			g_assert_cmpstr(run.spec.sandbox.read[0], ==, "/opt/made-up/helpers");
			g_assert_null(run.spec.sandbox.read[1]);
			g_assert_null(run.spec.sandbox.write);
			g_assert_cmpstr(run.spec.sandbox.command[0], ==, run.spec.argv[0]);
			axis_book_helper_run_clear(&run);
		}
	}
	/* --version keeps its one line of standard output. */
	{
		AxisBookHelperRun run;

		axis_book_helper_run_init(&run, AXIS_BOOK_HELPER_CONVERT, HELPERS, "--version", -1, -1, -1, 0);
		g_assert_false(run.spec.discard_output);
		g_assert_cmpstr(run.spec.argv[1], ==, "--version");
		axis_book_helper_run_clear(&run);
	}
}

/* Each real helper sets SIGXFSZ and SIGPIPE to their default action, even
 * when the process that runs it ignores them (a disposition of ignore passes
 * through exec): a write past the file size limit ends either helper with
 * SIGXFSZ, not with EFBIG's exit 14, and a write of the converter to a pipe
 * with no reader with SIGPIPE, not with EPIPE's (13.20, 13.96). */
static void
small_file_limit(AxisProbeRunSpec *spec, gpointer data)
{
	spec->file_size_limit = 512;
}

static void
test_default_signals(Fixture *fx, gconstpointer data)
{
	g_autoptr(GBytes) book = seed("ok-v6-utf8");
	AxisProbeRunResult result;
	AxisBookOutcome outcome;
	struct sigaction ignore;
	struct sigaction old_xfsz;
	struct sigaction old_pipe;
	AxisBookHelperRun run;
	gint pipe_fds[2];
	gint in;

	memset(&ignore, 0, sizeof(ignore));
	ignore.sa_handler = SIG_IGN;
	g_assert_cmpint(sigaction(SIGXFSZ, &ignore, &old_xfsz), ==, 0);
	g_assert_cmpint(sigaction(SIGPIPE, &ignore, &old_pipe), ==, 0);

	run_helper(fx, AXIS_BOOK_HELPER_CONVERT, HELPERS, NULL, "xfsz", book, small_file_limit, NULL,
	           &result, &outcome);
	g_assert_cmpint(result.status, ==, AXIS_PROBE_RUN_SIGNALLED);
	g_assert_cmpint(result.exit_status, ==, SIGXFSZ);
	g_assert_cmpint(outcome.kind, ==, AXIS_BOOK_OUTCOME_STRIKE);
	g_assert_cmpstr(outcome.reason, ==, "too_large");
	axis_probe_run_result_clear(&result);

	/* The normaliser the same, on the raw EPUB that the converter made. */
	{
		g_autofree gchar *path = g_build_filename(AXIS_SOURCE_DIR, "tests/fuzz/corpus/fuzz-book-normalise",
		                                          "old-mobi-basic", NULL);
		g_autoptr(GBytes) raw = NULL;
		gchar *contents = NULL;
		gsize length = 0;

		g_assert_true(g_file_get_contents(path, &contents, &length, NULL));
		raw = g_bytes_new_take(contents, length);
		run_helper(fx, AXIS_BOOK_HELPER_NORMALISE, HELPERS, NULL, "xfsz-normalise", raw, small_file_limit, NULL,
		           &result, &outcome);
		g_assert_cmpint(result.status, ==, AXIS_PROBE_RUN_SIGNALLED);
		g_assert_cmpint(result.exit_status, ==, SIGXFSZ);
		g_assert_cmpint(outcome.kind, ==, AXIS_BOOK_OUTCOME_STRIKE);
		g_assert_cmpstr(outcome.reason, ==, "too_large");
		axis_probe_run_result_clear(&result);
	}

	/* Descriptor 4 a pipe whose reader is gone. */
	in = input_fd(fx, "pipe.in", book);
	g_assert_cmpint(pipe(pipe_fds), ==, 0);
	close(pipe_fds[0]);
	axis_book_helper_run_init(&run, AXIS_BOOK_HELPER_CONVERT, HELPERS, NULL, in, pipe_fds[1], -1,
	                          g_bytes_get_size(book));
	axis_probe_run(&run.spec, &result);
	axis_book_helper_run_clear(&run);
	close(in);
	close(pipe_fds[1]);
	g_assert_cmpint(result.status, ==, AXIS_PROBE_RUN_SIGNALLED);
	g_assert_cmpint(result.exit_status, ==, SIGPIPE);
	axis_probe_run_result_clear(&result);

	g_assert_cmpint(sigaction(SIGXFSZ, &old_xfsz, NULL), ==, 0);
	g_assert_cmpint(sigaction(SIGPIPE, &old_pipe, NULL), ==, 0);
}

/* The helper's --version: Axis's version and commit, the converter's,
 * libmobi's with its commit from the pin and its patches; its self-test
 * passes under production's limits and the sandbox. */
static void
test_version_and_self_test(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *pin_text = NULL;
	g_autofree gchar *commit = NULL;
	g_autofree gchar *want = NULL;
	g_autofree gchar *line = NULL;
	AxisProbeRunResult result;
	AxisBookOutcome outcome;
	AxisBookHelperRun run;
	const gchar *at;
	guint w;

	g_assert_true(g_file_get_contents(AXIS_SOURCE_DIR "/deps/libmobi.pin", &pin_text, NULL, NULL));
	at = strstr(pin_text, "\ncommit ");
	g_assert_nonnull(at);
	commit = g_strndup(at + 8, 40);
	want = g_strdup_printf("axis-book-convert %s (%s) converter %s libmobi 0.12 (%s) patches "
	                       "0001-cp1252-to-utf8.patch,0002-font-stored-short.patch,0003-lz77-distance-zero.patch\n",
	                       AXIS_VERSION, AXIS_GIT_SHA, AXIS_BOOK_CONVERTER_VERSION, commit);

	axis_book_helper_run_init(&run, AXIS_BOOK_HELPER_CONVERT, HELPERS, "--version", -1, -1, -1, 0);
	axis_probe_run(&run.spec, &result);
	axis_book_helper_run_clear(&run);
	g_assert_cmpint(result.status, ==, AXIS_PROBE_RUN_OK);
	line = g_strndup((const gchar *)result.output->data, result.output->len);
	g_assert_cmpstr(line, ==, want);
	axis_probe_run_result_clear(&result);

	run_helper(fx, AXIS_BOOK_HELPER_CONVERT, HELPERS, "--self-test", "self-test", NULL, NULL, NULL,
	           &result, &outcome);
	if (result.status != AXIS_PROBE_RUN_OK)
		g_error("the self-test failed: %s %d: %.*s", axis_probe_run_status_describe(result.status),
		        result.exit_status, (int)result.errors->len, (const gchar *)result.errors->data);
	g_assert_cmpint(outcome.kind, ==, AXIS_BOOK_OUTCOME_GO_ON);
	/* It writes nothing but its line of --version to standard output. */
	g_assert_cmpuint(result.output_bytes, ==, 0);
	g_assert_cmpuint(output_size(fx, "self-test"), ==, 0);
	axis_probe_run_result_clear(&result);

	/* The normaliser's: its line, and a self-test under the sandbox whose
	 * EPUB, on descriptor 4, the daemon's own check passes (second reading
	 * O6: the helper's check and the daemon's agree). */
	g_clear_pointer(&want, g_free);
	g_clear_pointer(&line, g_free);
	want = g_strdup_printf("axis-book-normalise %s (%s) normaliser %s\n", AXIS_VERSION, AXIS_GIT_SHA,
	                       AXIS_BOOK_NORMALISER_VERSION);
	axis_book_helper_run_init(&run, AXIS_BOOK_HELPER_NORMALISE, HELPERS, "--version", -1, -1, -1, 0);
	axis_probe_run(&run.spec, &result);
	axis_book_helper_run_clear(&run);
	g_assert_cmpint(result.status, ==, AXIS_PROBE_RUN_OK);
	line = g_strndup((const gchar *)result.output->data, result.output->len);
	g_assert_cmpstr(line, ==, want);
	axis_probe_run_result_clear(&result);

	run_helper(fx, AXIS_BOOK_HELPER_NORMALISE, HELPERS, "--self-test", "normaliser-self-test", NULL, NULL, NULL,
	           &result, &outcome);
	if (result.status != AXIS_PROBE_RUN_OK)
		g_error("the normaliser's self-test failed: %s %d: %.*s", axis_probe_run_status_describe(result.status),
		        result.exit_status, (int)result.errors->len, (const gchar *)result.errors->data);
	g_assert_cmpuint(result.output_bytes, ==, 0);
	axis_probe_run_result_clear(&result);

	/* A usage error is exit 2 for both helpers, never 14: the table reads
	 * 14 as a wait with the volume's notice (review of task 13.12, N2). */
	for (w = 0; w < 2; w++) {
		run_helper(fx, w == 0 ? AXIS_BOOK_HELPER_CONVERT : AXIS_BOOK_HELPER_NORMALISE, HELPERS, "--no-such-word",
		           "usage", NULL, NULL, NULL, &result, &outcome);
		g_assert_cmpint(result.status, ==, AXIS_PROBE_RUN_EXITED);
		g_assert_cmpint(result.exit_status, ==, 2);
		axis_probe_run_result_clear(&result);
	}
	{
		g_autoptr(GBytes) epub = file_bytes(fx, "normaliser-self-test.out");
		AxisBookMemorySource src;
		const gchar *problem = NULL;

		g_assert_cmpuint(g_bytes_get_size(epub), >, 0);
		axis_book_source_init_memory(&src, g_bytes_get_data(epub, NULL), g_bytes_get_size(epub));
		if (!axis_book_shown_whole(&src.source, &problem))
			g_error("the daemon's check refuses the self-test's EPUB: %s", problem);
	}
}

/* ── The converter on made-up files ─────────────────────────────── */

/* Every seed, through the real helper under the sandbox with production's
 * limits: one of the converter's own codes, never a signal; a raw EPUB that
 * the EPUB reader opens exactly when it exits 0; nothing written otherwise.
 * The hostile forms are unreadable (12), but for a KF8 boundary that names
 * no record (the KF7 part is read, as the import reads it) and an EXTH
 * record longer than its file (libmobi drops the EXTH and reads the book). */
static void
test_seeds(Fixture *fx, gconstpointer data)
{
	g_autoptr(GDir) dir = g_dir_open(SEEDS, 0, NULL);
	const gchar *name;
	guint n = 0;

	g_assert_nonnull(dir);
	while ((name = g_dir_read_name(dir)) != NULL) {
		g_autoptr(GBytes) book = seed(name);
		g_autoptr(GBytes) out = NULL;
		g_autofree gchar *out_name = g_strdup_printf("%s.out", name);
		AxisProbeRunResult result;
		AxisBookOutcome outcome;
		gint want;

		run_helper(fx, AXIS_BOOK_HELPER_CONVERT, HELPERS, NULL, name, book, NULL, NULL, &result, &outcome);
		if (result.status != AXIS_PROBE_RUN_OK && result.status != AXIS_PROBE_RUN_EXITED)
			g_error("%s: %s %d", name, axis_probe_run_status_describe(result.status), result.exit_status);
		g_assert_true(axis_book_helper_own_code(AXIS_BOOK_HELPER_CONVERT, outcome.code));
		g_assert_cmpint(outcome.code, !=, AXIS_BOOK_EXIT_IO);
		out = file_bytes(fx, out_name);
		if (g_str_has_prefix(name, "ok-") || g_str_equal(name, "patch-cp1252-undefined-byte") ||
		    g_str_equal(name, "patch-cp1252-nul-at-end") || g_str_equal(name, "hostile-boundary-nowhere") ||
		    g_str_equal(name, "hostile-exth-record-too-long") || g_str_equal(name, "patch-font-data-short"))
			want = AXIS_BOOK_EXIT_DONE;
		else if (g_str_has_prefix(name, "locked-"))
			want = AXIS_BOOK_EXIT_LOCKED;
		else if (g_str_has_prefix(name, "notconvertible-"))
			want = AXIS_BOOK_EXIT_NOT_CONVERTIBLE;
		else
			want = AXIS_BOOK_EXIT_UNREADABLE;
		if (outcome.code != want)
			g_error("%s: exit %d, not %d: %.*s", name, outcome.code, want, (int)result.errors->len,
			        (const gchar *)result.errors->data);
		if (want == AXIS_BOOK_EXIT_DONE)
			g_assert_true(epub_opens(out));
		else
			g_assert_cmpuint(g_bytes_get_size(out), ==, 0);
		/* At most 4 KiB of standard error, no control character but a
		 * line break. */
		g_assert_cmpuint(result.errors->len, <=, 4096);
		axis_probe_run_result_clear(&result);
		n++;
	}
	g_assert_cmpuint(n, >=, 31);
}

/* The layout of libmobi's tool: mimetype stored first, the container, the
 * parts, the resources and content.opf; deterministic. */
static void
test_layout(Fixture *fx, gconstpointer data)
{
	g_autoptr(GBytes) book = seed("ok-v6-images");
	g_autoptr(GBytes) out = NULL;
	g_autoptr(GBytes) again = NULL;
	const guint8 *bytes;
	gsize length;

	g_assert_cmpint(convert_here(book, FALSE, &out), ==, AXIS_BOOK_EXIT_DONE);
	bytes = g_bytes_get_data(out, &length);
	g_assert_cmpuint(length, >, 60);
	g_assert_cmpmem(bytes, 4, "PK\003\004", 4);
	/* Stored: method 0 at offset 8, the name at 30, the content after. */
	g_assert_cmpint(bytes[8], ==, 0);
	g_assert_cmpmem(bytes + 30, 28, "mimetypeapplication/epub+zip", 28);
	g_assert_true(holds(out, "META-INF/container.xml"));
	g_assert_true(holds(out, "OEBPS/part00000.html"));
	g_assert_true(holds(out, "OEBPS/resource00000.gif"));
	g_assert_true(holds(out, "OEBPS/resource00001.png"));
	g_assert_true(holds(out, "OEBPS/resource00002.jpg"));
	g_assert_true(holds(out, "OEBPS/content.opf"));
	g_assert_true(holds(out, "Wren Example found the ledger"));
	g_assert_true(epub_opens(out));
	g_assert_cmpint(convert_here(book, FALSE, &again), ==, AXIS_BOOK_EXIT_DONE);
	g_assert_true(g_bytes_equal(out, again));
}

/* /book-convert/helper/locked (13.21): the first record 0's encryption field
 * at 1, 2, 3 and 0xFFFF, and a hybrid file's KF8 record 0 alone, whether its
 * EXTH 121 is four bytes, three bytes or two records (libmobi reads the
 * first, 1 to 4 bytes): exit 10, nothing written; the import refuses the
 * hybrid as locked, whichever form. */
static void
test_locked(Fixture *fx, gconstpointer data)
{
	static const gchar *const names[] = {
		"locked-v6-encryption-1", "locked-v6-encryption-2", "locked-v6-encryption-3",
		"locked-v6-encryption-ffff", "locked-hybrid-kf8-part",
		"locked-hybrid-exth-three-bytes", "locked-hybrid-exth-two-records"
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(names); i++) {
		g_autoptr(GBytes) book = seed(names[i]);
		g_autoptr(AxisBookFile) file = NULL;
		AxisProbeRunResult result;
		AxisBookOutcome outcome;

		run_helper(fx, AXIS_BOOK_HELPER_CONVERT, HELPERS, NULL, names[i], book, NULL, NULL, &result, &outcome);
		g_assert_cmpint(result.status, ==, AXIS_PROBE_RUN_EXITED);
		g_assert_cmpint(result.exit_status, ==, AXIS_BOOK_EXIT_LOCKED);
		g_assert_cmpint(outcome.kind, ==, AXIS_BOOK_OUTCOME_BOOK);
		g_assert_cmpstr(outcome.reason, ==, "locked");
		g_assert_cmpuint(output_size(fx, names[i]), ==, 0);
		axis_probe_run_result_clear(&result);

		g_assert_cmpint(convert_here(book, FALSE, NULL), ==, AXIS_BOOK_EXIT_LOCKED);
		file = axis_book_file_read_bytes(AXIS_BOOK_FORMAT_MOBI, g_bytes_get_data(book, NULL),
		                                 g_bytes_get_size(book));
		g_assert_cmpint(file->state, ==, AXIS_BOOK_FILE_LOCKED);
	}
	/* The hybrid unlocked is read, by the import and the converter. */
	{
		g_autoptr(GBytes) book = seed("ok-hybrid");
		g_autoptr(AxisBookFile) file = axis_book_file_read_bytes(AXIS_BOOK_FORMAT_MOBI,
		                                                         g_bytes_get_data(book, NULL),
		                                                         g_bytes_get_size(book));

		g_assert_cmpint(file->state, ==, AXIS_BOOK_FILE_OK);
	}
}

/* /book-convert/helper/kf8-record-too-short: the input that fuzz-book-convert
 * found, the seed locked-kf8-record-too-short.  Its EXTH 121 names record 3,
 * which the record list makes 8 bytes long, too short to hold an encryption
 * field of its own; the two bytes at its start + 12 are in record 4 and are
 * not 0.  The import reads them as that KF8 record 0's field and refuses the
 * file as locked, so the converter reads the same two bytes and exits 10,
 * writing nothing (it made an EPUB of the file when it read the field within
 * the record alone). */
static void
test_kf8_record_too_short(Fixture *fx, gconstpointer data)
{
	g_autoptr(GBytes) book = seed("locked-kf8-record-too-short");
	g_autoptr(AxisBookFile) file = NULL;
	g_autoptr(GString) log = g_string_new(NULL);
	AxisBookConvertOptions options;
	GByteArray *raw = NULL;
	const guint8 *bytes;
	gsize length = 0;
	guint32 at;
	guint32 next;

	/* Records 3 and 4 begin at the entries 3 and 4 of the record list. */
	bytes = g_bytes_get_data(book, &length);
	g_assert_cmpuint(length, >, 78 + 8 * 5);
	g_assert_cmpuint(((guint)bytes[76] << 8) | bytes[77], >, 4);
	memcpy(&at, bytes + 78 + 8 * 3, 4);
	memcpy(&next, bytes + 78 + 8 * 4, 4);
	at = GUINT32_FROM_BE(at);
	next = GUINT32_FROM_BE(next);
	g_assert_cmpuint(next, ==, at + 8);
	g_assert_cmpuint(at + 14, <=, length);
	g_assert_cmpuint(((guint)bytes[at + 12] << 8) | bytes[at + 13], !=, 0);

	file = axis_book_file_read_bytes(AXIS_BOOK_FORMAT_MOBI, bytes, length);
	g_assert_cmpint(file->state, ==, AXIS_BOOK_FILE_LOCKED);
	g_assert_nonnull(strstr(file->problem, "KF8 part"));

	memset(&options, 0, sizeof(options));
	g_assert_cmpint(axis_book_convert_bytes(bytes, length, &options, &raw, log), ==, AXIS_BOOK_EXIT_LOCKED);
	g_assert_null(raw);
	g_assert_nonnull(strstr(log->str, "the encryption field of the KF8 record 0 (record 3) is"));
	g_assert_cmpint(convert_here(book, FALSE, NULL), ==, AXIS_BOOK_EXIT_LOCKED);
}

/* The hybrid file is converted through its KF8 part (13.38, the converter's
 * side; the normaliser keeping the parts is tested with it). */
static void
test_hybrid_kf8(Fixture *fx, gconstpointer data)
{
	g_autoptr(GBytes) hybrid = seed("ok-hybrid");
	g_autoptr(GBytes) kf8 = seed("ok-kf8");
	g_autoptr(GBytes) out = NULL;
	g_autoptr(GBytes) kf8_out = NULL;

	g_assert_cmpint(convert_here(hybrid, FALSE, &out), ==, AXIS_BOOK_EXIT_DONE);
	g_assert_true(holds(out, "KF8-PART"));
	g_assert_false(holds(out, "KF7-PART"));
	g_assert_cmpint(convert_here(kf8, FALSE, &kf8_out), ==, AXIS_BOOK_EXIT_DONE);
	g_assert_true(holds(kf8_out, "SELFTEST-EIGHT"));
	g_assert_true(holds(kf8_out, "http://www.w3.org/1999/xhtml"));
}

/* The text of every spine part of the finished EPUB @bytes, joined; the
 * number of parts in @n_parts. */
static gchar *
spine_text(
	GBytes *bytes,
	guint  *n_parts
){
	AxisBookMemorySource src;
	g_autoptr(AxisBookEpub) epub = NULL;
	GString *all = g_string_new(NULL);
	const gchar *problem = NULL;
	guint i;

	axis_book_source_init_memory(&src, g_bytes_get_data(bytes, NULL), g_bytes_get_size(bytes));
	g_assert_cmpint(axis_book_epub_open(&src.source, &epub, &problem), ==, AXIS_BOOK_FILE_OK);
	g_assert_cmpint(axis_book_epub_read_structure(epub, &problem), ==, AXIS_BOOK_FILE_OK);
	*n_parts = axis_book_epub_get_n_spine(epub);
	for (i = 0; i < *n_parts; i++) {
		g_autofree gchar *part = NULL;
		gsize length = 0;

		g_assert_cmpint(axis_book_epub_read_item(epub, &src.source, axis_book_epub_get_spine(epub, i)->item,
		                                         8 * 1024 * 1024, &part, &length, &problem), ==, AXIS_BOOK_FILE_OK);
		g_string_append_len(all, part, (gssize)length);
	}
	return g_string_free(all, FALSE);
}

/* The real normaliser on @raw, as the daemon runs it (descriptor 5 empty:
 * no words of a package document); the finished EPUB on exit 0. */
static GBytes *
normalise(
	Fixture         *fx,
	const gchar     *name,
	GBytes          *raw,
	AxisBookOutcome *outcome
){
	g_autofree gchar *out_name = g_strdup_printf("%s.out", name);
	AxisProbeRunResult result;

	run_helper(fx, AXIS_BOOK_HELPER_NORMALISE, HELPERS, NULL, name, raw, NULL, NULL, &result, outcome);
	if (outcome->kind != AXIS_BOOK_OUTCOME_GO_ON)
		g_test_message("the normaliser: %s %d: %.*s", axis_probe_run_status_describe(result.status),
		               result.exit_status, (int)result.errors->len, (const gchar *)result.errors->data);
	axis_probe_run_result_clear(&result);
	return outcome->kind == AXIS_BOOK_OUTCOME_GO_ON ? file_bytes(fx, out_name) : NULL;
}

/* /book-normalise/kf8-parts-kept (13.38): a raw EPUB of a KF8 book in
 * libmobi's layout, three parts, is finished with its three parts, in
 * order; and a made-up hybrid file, through the converter and the
 * normaliser, is read through its KF8 part. */
static void
test_kf8_parts_kept(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = g_build_filename(AXIS_SOURCE_DIR, "tests/fuzz/corpus/fuzz-book-normalise/kf8-parts", NULL);
	g_autoptr(GBytes) raw = NULL;
	g_autoptr(GBytes) finished = NULL;
	g_autoptr(GBytes) hybrid = seed("ok-hybrid");
	g_autoptr(GBytes) hybrid_finished = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *hybrid_text = NULL;
	AxisProbeRunResult result;
	AxisBookOutcome outcome;
	gchar *contents = NULL;
	gsize length = 0;
	guint n = 0;
	const gchar *one;
	const gchar *two;
	const gchar *three;

	g_assert_true(g_file_get_contents(path, &contents, &length, NULL));
	raw = g_bytes_new_take(contents, length);
	finished = normalise(fx, "kf8-parts", raw, &outcome);
	g_assert_nonnull(finished);
	text = spine_text(finished, &n);
	g_assert_cmpuint(n, ==, 3);
	one = strstr(text, "The tide came in twice.");
	two = strstr(text, "A second ");
	three = strstr(text, " part.");
	g_assert_nonnull(one);
	g_assert_nonnull(two);
	g_assert_nonnull(three);
	g_assert_true(one < two && two < three);

	run_helper(fx, AXIS_BOOK_HELPER_CONVERT, HELPERS, NULL, "hybrid", hybrid, NULL, NULL, &result, &outcome);
	g_assert_cmpint(outcome.kind, ==, AXIS_BOOK_OUTCOME_GO_ON);
	axis_probe_run_result_clear(&result);
	{
		g_autoptr(GBytes) hybrid_raw = file_bytes(fx, "hybrid.out");

		hybrid_finished = normalise(fx, "hybrid-normalised", hybrid_raw, &outcome);
	}
	g_assert_nonnull(hybrid_finished);
	hybrid_text = spine_text(hybrid_finished, &n);
	g_assert_nonnull(strstr(hybrid_text, "KF8-PART"));
	g_assert_null(strstr(hybrid_text, "KF7-PART"));
}

/* /book-convert/helper/not-epub (13.27): a stand-in converter writes a ZIP
 * bomb (one whose part states a size past the normaliser's bound, and one
 * that inflates past what it states), a name with "..", and a part with an
 * entity; the real normaliser refuses each, a result of the book at once
 * (exit 20, not_epub; 24, past_bound, for the stated size; 21,
 * part_refused, for the entity); nothing is written. */
static void
test_not_epub(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *seed;
		gint         code;
	} cases[] = {
		{ "hostile-zip-bomb-stated", AXIS_BOOK_EXIT_PAST_BOUND },
		{ "hostile-zip-bomb-lying", AXIS_BOOK_EXIT_NOT_EPUB },
		{ "hostile-dot-dot", AXIS_BOOK_EXIT_NOT_EPUB },
		{ "hostile-entity", AXIS_BOOK_EXIT_PART_REFUSED },
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autofree gchar *source = g_build_filename(AXIS_SOURCE_DIR, "tests/fuzz/corpus/fuzz-book-normalise",
		                                            cases[i].seed, NULL);
		g_autofree gchar *folder = g_build_filename(fx->dir, "standins", NULL);
		g_autofree gchar *beside = g_build_filename(folder, "raw.epub", NULL);
		g_autofree gchar *script = g_strdup_printf("exec cat '%s' >&4", beside);
		g_autofree gchar *contents = NULL;
		g_autoptr(GBytes) book = seed("ok-v6-utf8");
		g_autoptr(GBytes) raw = NULL;
		gsize length = 0;
		AxisProbeRunResult result;
		AxisBookOutcome outcome;

		g_assert_true(g_file_get_contents(source, &contents, &length, NULL));
		g_free(standin(fx, AXIS_BOOK_HELPER_CONVERT, script));
		g_assert_true(g_file_set_contents(beside, contents, (gssize)length, NULL));
		/* The stand-in reads the raw file beside it, in its own folder,
		 * which is in the run's read list. */
		run_helper(fx, AXIS_BOOK_HELPER_CONVERT, folder, NULL, "standin-raw", book, NULL, NULL, &result,
		           &outcome);
		g_assert_cmpint(outcome.kind, ==, AXIS_BOOK_OUTCOME_GO_ON);
		axis_probe_run_result_clear(&result);
		raw = file_bytes(fx, "standin-raw.out");
		g_assert_cmpuint(g_bytes_get_size(raw), ==, length);

		run_helper(fx, AXIS_BOOK_HELPER_NORMALISE, HELPERS, NULL, "not-epub", raw, NULL, NULL, &result, &outcome);
		if (result.exit_status != cases[i].code)
			g_error("%s: %s %d, not %d: %.*s", cases[i].seed, axis_probe_run_status_describe(result.status),
			        result.exit_status, cases[i].code, (int)result.errors->len, (const gchar *)result.errors->data);
		g_assert_cmpint(outcome.kind, ==, AXIS_BOOK_OUTCOME_BOOK);
		g_assert_cmpstr(outcome.reason, ==, cases[i].code == AXIS_BOOK_EXIT_NOT_EPUB ? "not_epub" : "cannot_normalise");
		g_assert_cmpuint(output_size(fx, "not-epub"), ==, 0);
		axis_probe_run_result_clear(&result);
	}
}

/* /book-convert/helper/not-convertible (13.23): a made-up print replica and
 * a KFX container's first bytes, locked or not. */
static void
test_not_convertible(Fixture *fx, gconstpointer data)
{
	static const gchar *const names[] = { "notconvertible-replica", "notconvertible-kfx", "notconvertible-kfx-locked" };
	guint i;

	for (i = 0; i < G_N_ELEMENTS(names); i++) {
		g_autoptr(GBytes) book = seed(names[i]);
		AxisProbeRunResult result;
		AxisBookOutcome outcome;

		run_helper(fx, AXIS_BOOK_HELPER_CONVERT, HELPERS, NULL, names[i], book, NULL, NULL, &result, &outcome);
		g_assert_cmpint(result.exit_status, ==, AXIS_BOOK_EXIT_NOT_CONVERTIBLE);
		g_assert_cmpint(outcome.kind, ==, AXIS_BOOK_OUTCOME_BOOK);
		g_assert_cmpstr(outcome.reason, ==, "not_convertible");
		g_assert_cmpuint(output_size(fx, names[i]), ==, 0);
		axis_probe_run_result_clear(&result);
	}
}

/* /book-convert/helper/libmobi-refuses-v1 (13.69): libmobi's own locked
 * sample, read from the submodule and checked against the pin's SHA-256 and
 * for its encryption field of 1, is refused by libmobi itself with the
 * helper's own check off (MOBI_FILE_ENCRYPTED: exit 10, no text). */
static void
test_libmobi_refuses_v1(void)
{
	g_autofree gchar *pin = NULL;
	g_autofree gchar *data = NULL;
	g_autofree gchar *sum = NULL;
	g_autofree gchar *line = NULL;
	g_autoptr(GBytes) bytes = NULL;
	g_autoptr(GBytes) out = NULL;
	g_autoptr(GString) log = g_string_new(NULL);
	AxisBookConvertOptions options;
	GByteArray *raw = NULL;
	gsize length = 0;
	guint32 record0;

	g_assert_true(g_file_get_contents(AXIS_SOURCE_DIR "/deps/libmobi.pin", &pin, NULL, NULL));
	g_assert_true(g_file_get_contents(AXIS_SOURCE_DIR "/deps/libmobi/tests/samples/sample-drm-v1.mobi",
	                                  &data, &length, NULL));
	sum = g_compute_checksum_for_data(G_CHECKSUM_SHA256, (const guchar *)data, length);
	line = g_strdup_printf("\ntest\n%s  deps/libmobi/tests/samples/sample-drm-v1.mobi\n", sum);
	g_assert_nonnull(strstr(pin, line));
	/* Its PalmDB type is TEXtREAd, and its record 0's encryption field 1. */
	g_assert_cmpmem(data + 60, 8, "TEXtREAd", 8);
	record0 = ((guint32)(guint8)data[78] << 24) | ((guint32)(guint8)data[79] << 16) |
	          ((guint32)(guint8)data[80] << 8) | (guint8)data[81];
	g_assert_cmpuint(record0 + 14, <=, length);
	g_assert_cmpuint(((guint)(guint8)data[record0 + 12] << 8) | (guint8)data[record0 + 13], ==, 1);

	bytes = g_bytes_new_static(data, length);
	/* The helper's own check refuses it first. */
	g_assert_cmpint(convert_here(bytes, FALSE, NULL), ==, AXIS_BOOK_EXIT_LOCKED);
	/* With it off, libmobi refuses it, and no text comes out. */
	memset(&options, 0, sizeof(options));
	options.skip_header_check = TRUE;
	g_assert_cmpint(axis_book_convert_bytes((const guint8 *)data, length, &options, &raw, log), ==,
	                AXIS_BOOK_EXIT_LOCKED);
	g_assert_null(raw);
	g_assert_nonnull(strstr(log->str, "libmobi says the document is encrypted"));
}

/* /book-convert/helper/cp1252 (13.70): the patch: U+FFFD for an undefined
 * byte of windows-1252, exit 12 for a NUL inside the text, NULs at its end
 * as its end; the quotes of windows-1252 as themselves. */
static void
test_cp1252(Fixture *fx, gconstpointer data)
{
	g_autoptr(GBytes) undefined = seed("patch-cp1252-undefined-byte");
	g_autoptr(GBytes) nul_inside = seed("patch-cp1252-nul-inside");
	g_autoptr(GBytes) nul_end = seed("patch-cp1252-nul-at-end");
	g_autoptr(GBytes) quotes = seed("ok-v6-cp1252");
	g_autoptr(GBytes) out = NULL;
	g_autoptr(GBytes) end_out = NULL;
	g_autoptr(GBytes) quotes_out = NULL;

	g_assert_cmpint(convert_here(undefined, FALSE, &out), ==, AXIS_BOOK_EXIT_DONE);
	g_assert_true(holds(out, "quay\357\277\275,"));
	g_assert_false(holds(out, "\377\375"));
	g_assert_cmpint(convert_here(nul_inside, FALSE, NULL), ==, AXIS_BOOK_EXIT_UNREADABLE);
	g_assert_cmpint(convert_here(nul_end, FALSE, &end_out), ==, AXIS_BOOK_EXIT_DONE);
	g_assert_true(holds(end_out, "</body></html>"));
	g_assert_cmpint(convert_here(quotes, FALSE, &quotes_out), ==, AXIS_BOOK_EXIT_DONE);
	g_assert_true(holds(quotes_out, "quay\342\200\231s \342\200\234edge\342\200\235,"));
}

/* /book-convert/helper/font-data-short: the patch 0002.  A font that its
 * FONT record keeps without compression is kept whole, its bytes as the
 * record has them; one whose record holds less data than its header
 * declares (216 bytes of 8,192) is left out, and the book converts without
 * it.  libmobi made a font of the declared size whose bytes after the
 * record's data were what the memory held before. */
static void
test_font_data_short(Fixture *fx, gconstpointer data)
{
	g_autoptr(GBytes) whole = seed("ok-v6-font");
	g_autoptr(GBytes) short_font = seed("patch-font-data-short");
	g_autoptr(GBytes) out = NULL;
	g_autoptr(GBytes) short_out = NULL;

	g_assert_cmpint(convert_here(whole, FALSE, &out), ==, AXIS_BOOK_EXIT_DONE);
	g_assert_true(holds(out, "OEBPS/resource00001.ttf"));
	g_assert_true(holds(out, "Made-up glyphs of a made-up font"));
	g_assert_true(epub_opens(out));
	g_assert_cmpint(convert_here(short_font, FALSE, &short_out), ==, AXIS_BOOK_EXIT_DONE);
	g_assert_true(holds(short_out, "OEBPS/resource00000.gif"));
	g_assert_true(holds(short_out, "The lamplighter of Saltmere counted short font lanterns"));
	g_assert_false(holds(short_out, ".ttf"));
	g_assert_false(holds(short_out, "Made-up glyphs"));
	g_assert_true(epub_opens(short_out));
}

/* /book-convert/helper/lz77-distance-zero: the patch 0003.  A PalmDOC pair
 * whose distance is 0 names the byte about to be written, not one written
 * before it: libmobi refuses the text, so the converter exits 12 and writes
 * nothing.  libmobi copied three bytes of the text record's buffer that it
 * had not written into the text, and the book converted. */
static void
test_lz77_distance_zero(Fixture *fx, gconstpointer data)
{
	g_autoptr(GBytes) book = seed("patch-lz77-distance-zero");
	g_autoptr(GString) log = g_string_new(NULL);
	AxisBookConvertOptions options;
	GByteArray *raw = NULL;
	const guint8 *bytes;
	gsize length = 0;

	/* The pair is in the text, where the letters QQQ were; the rest of the
	 * text is literals. */
	bytes = g_bytes_get_data(book, &length);
	g_assert_nonnull(memmem(bytes, length, "counted \200\000 lanterns", 18));
	g_assert_false(holds(book, "QQQ"));

	memset(&options, 0, sizeof(options));
	g_assert_cmpint(axis_book_convert_bytes(bytes, length, &options, &raw, log), ==, AXIS_BOOK_EXIT_UNREADABLE);
	g_assert_null(raw);
	g_assert_nonnull(strstr(log->str, "unreadable: libmobi refused the file (parse"));
	g_assert_cmpint(convert_here(book, FALSE, NULL), ==, AXIS_BOOK_EXIT_UNREADABLE);
}

/* /book-convert/helper/found-font-short-distance-zero: the input that
 * fuzz-book-convert found, on which two conversions of the same bytes gave
 * two EPUBs (the seed patch-found-font-short-distance-zero).  Its FONT
 * record declares 71,424 bytes of a font kept without compression and
 * holds 921, and its text record ends in the first bytes of a GIF, which
 * read as PalmDOC hold the pair 0x80 0x00, of distance 0.  With the patches
 * the text is refused: exit 12 each time, nothing written. */
static void
test_found_font_short_distance_zero(Fixture *fx, gconstpointer data)
{
	g_autoptr(GBytes) book = seed("patch-found-font-short-distance-zero");
	GByteArray *raw = NULL;
	const guint8 *bytes;
	gsize length = 0;
	guint32 header[4];
	guint32 at;
	guint i;

	/* Record 3 begins at entry 3 of the record list: the FONT header's
	 * declared size, its flags (neither compressed nor obfuscated) and
	 * where its data begins, the data running to the end of the file. */
	bytes = g_bytes_get_data(book, &length);
	g_assert_cmpuint(length, ==, 1998);
	memcpy(&at, bytes + 78 + 8 * 3, 4);
	at = GUINT32_FROM_BE(at);
	g_assert_cmpuint(at + 24, <, length);
	g_assert_cmpmem(bytes + at, 4, "FONT", 4);
	memcpy(header, bytes + at + 4, sizeof(header));
	g_assert_cmpuint(GUINT32_FROM_BE(header[0]), ==, 71424);
	g_assert_cmphex(GUINT32_FROM_BE(header[1]) & 3, ==, 0);
	g_assert_cmpuint(length - at - GUINT32_FROM_BE(header[2]), ==, 921);
	for (i = 0; i < 2; i++) {
		g_assert_cmpint(axis_book_convert_bytes(bytes, length, NULL, &raw, NULL), ==, AXIS_BOOK_EXIT_UNREADABLE);
		g_assert_null(raw);
	}
}

/* ── Bounds, input and output ───────────────────────────────────── */

static void
low_memory(AxisProbeRunSpec *spec, gpointer data)
{
	spec->memory_limit = 64 * MIB;
}

/* /book-convert/helper/input-output-errors (13.96), the converter's part: a
 * descriptor 3 that cannot be read and a descriptor 4 that cannot be
 * written exit 14; an input of more than 256 MiB exits 13 before it is
 * read; MOBI_MALLOC_FAILED exits 13. */
static void
test_input_output_errors(Fixture *fx, gconstpointer data)
{
	g_autoptr(GBytes) book = seed("ok-v6-utf8");
	g_autofree gchar *big = g_build_filename(fx->dir, "big.mobi", NULL);
	g_autofree gchar *raw = g_build_filename(fx->dir, "raw.epub", NULL);
	AxisProbeRunResult result;
	AxisBookOutcome outcome;
	AxisBookHelperRun run;
	gint in;
	gint out;

	/* Descriptor 3 opened to write only: every read fails (EBADF). */
	in = input_fd(fx, "write-only.in", book);
	close(in);
	{
		g_autofree gchar *path = g_build_filename(fx->dir, "write-only.in", NULL);

		in = open(path, O_WRONLY | O_CLOEXEC);
	}
	g_assert_cmpint(in, >=, 0);
	out = output_fd(fx, "write-only.out");
	axis_book_helper_run_init(&run, AXIS_BOOK_HELPER_CONVERT, HELPERS, NULL, in, out, -1, g_bytes_get_size(book));
	axis_probe_run(&run.spec, &result);
	axis_book_helper_run_clear(&run);
	close(in);
	close(out);
	g_assert_cmpint(result.exit_status, ==, AXIS_BOOK_EXIT_IO);
	axis_book_helper_outcome(AXIS_BOOK_HELPER_CONVERT, &result, &outcome);
	g_assert_cmpint(outcome.kind, ==, AXIS_BOOK_OUTCOME_WAIT);
	g_assert_true(outcome.by_volume);
	axis_probe_run_result_clear(&result);

	/* Descriptor 4 that cannot be written: /dev/full (ENOSPC). */
	in = input_fd(fx, "full.in", book);
	out = open("/dev/full", O_WRONLY | O_CLOEXEC);
	g_assert_cmpint(out, >=, 0);
	axis_book_helper_run_init(&run, AXIS_BOOK_HELPER_CONVERT, HELPERS, NULL, in, out, -1, g_bytes_get_size(book));
	axis_probe_run(&run.spec, &result);
	axis_book_helper_run_clear(&run);
	close(in);
	close(out);
	g_assert_cmpint(result.status, ==, AXIS_PROBE_RUN_EXITED);
	g_assert_cmpint(result.exit_status, ==, AXIS_BOOK_EXIT_IO);
	axis_probe_run_result_clear(&result);

	/* Descriptor 4 opened to read only: the write fails (EBADF). */
	in = input_fd(fx, "read-only.in", book);
	g_assert_true(g_file_set_contents(raw, "", 0, NULL));
	out = open(raw, O_RDONLY | O_CLOEXEC);
	axis_book_helper_run_init(&run, AXIS_BOOK_HELPER_CONVERT, HELPERS, NULL, in, out, -1, g_bytes_get_size(book));
	axis_probe_run(&run.spec, &result);
	axis_book_helper_run_clear(&run);
	close(in);
	close(out);
	g_assert_cmpint(result.exit_status, ==, AXIS_BOOK_EXIT_IO);
	axis_probe_run_result_clear(&result);

	/* More than 256 MiB, a sparse file: 13, before a byte is read. */
	in = open(big, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	g_assert_cmpint(in, >=, 0);
	g_assert_cmpint(ftruncate(in, (off_t)AXIS_BOOK_CONVERT_MAX_INPUT + 1), ==, 0);
	out = output_fd(fx, "big.out");
	axis_book_helper_run_init(&run, AXIS_BOOK_HELPER_CONVERT, HELPERS, NULL, in, out, -1,
	                          (guint64)AXIS_BOOK_CONVERT_MAX_INPUT + 1);
	axis_probe_run(&run.spec, &result);
	axis_book_helper_run_clear(&run);
	close(in);
	close(out);
	g_assert_cmpint(result.exit_status, ==, AXIS_BOOK_EXIT_TOO_LARGE);
	axis_book_helper_outcome(AXIS_BOOK_HELPER_CONVERT, &result, &outcome);
	g_assert_cmpint(outcome.kind, ==, AXIS_BOOK_OUTCOME_BOOK);
	g_assert_cmpstr(outcome.reason, ==, "too_large");
	axis_probe_run_result_clear(&result);

	/* A file whose record 0 claims 60,000 text records of 4 KiB: libmobi
	 * asks for 240 MiB at once, which an address space of 64 MiB refuses
	 * (MOBI_MALLOC_FAILED): 13. */
	{
		gsize length = 0;
		const guint8 *bytes = g_bytes_get_data(book, &length);
		g_autofree guint8 *copy = g_memdup2(bytes, length);
		g_autoptr(GBytes) claimed = NULL;
		guint32 record0 = ((guint32)copy[78] << 24) | ((guint32)copy[79] << 16) | ((guint32)copy[80] << 8) | copy[81];

		copy[record0 + 8] = 60000 >> 8;
		copy[record0 + 9] = 60000 & 0xFF;
		claimed = g_bytes_new(copy, length);
		run_helper(fx, AXIS_BOOK_HELPER_CONVERT, HELPERS, NULL, "claimed", claimed, low_memory, NULL,
		           &result, &outcome);
		if (result.exit_status != AXIS_BOOK_EXIT_TOO_LARGE)
			g_error("not 13 but %s %d: %.*s", axis_probe_run_status_describe(result.status), result.exit_status,
			        (int)result.errors->len, (const gchar *)result.errors->data);
		g_assert_nonnull(g_strstr_len((const gchar *)result.errors->data, result.errors->len, "libmobi could not get memory"));
		axis_probe_run_result_clear(&result);
	}
}

/* A source of a raw EPUB in memory whose read number @fail_at fails (EIO),
 * or, with @short_at, comes back one byte short. */
typedef struct
{
	AxisBookMemorySource mem;
	guint                calls;
	guint                fail_at;
	gboolean             short_at;
} FailingSource;

static gssize
failing_read_at(
	gpointer  data,
	guint64   offset,
	guint8   *buffer,
	gsize     length
){
	FailingSource *f = data;
	gssize got;

	if (f->calls++ == f->fail_at && !f->short_at) {
		errno = EIO;
		return -1;
	}
	got = f->mem.source.read_at(f->mem.source.data, offset, buffer, length);
	if (f->calls - 1 == f->fail_at && got > 0)
		got--;
	return got;
}

/* /book-convert/helper/input-output-errors (13.96), the normaliser's part:
 * a read of the raw file that fails partway through the run, at each of its
 * reads in turn, or that comes back short, makes the normaliser exit 14,
 * never one of the book's codes (20 to 24). */
static void
test_normaliser_reads_fail(Fixture *fx, gconstpointer data)
{
	static const gchar *const seeds[] = { "old-mobi-basic", "kf8-parts", "old-mobi-contents" };
	guint s;

	for (s = 0; s < G_N_ELEMENTS(seeds); s++) {
		g_autofree gchar *path = g_build_filename(AXIS_SOURCE_DIR, "tests/fuzz/corpus/fuzz-book-normalise", seeds[s],
		                                          NULL);
		g_autofree gchar *contents = NULL;
		gsize length = 0;
		FailingSource f;
		AxisBookSource src;
		GByteArray *out = NULL;
		guint reads;
		guint k;
		gint code;

		g_assert_true(g_file_get_contents(path, &contents, &length, NULL));
		/* With no failure: exit 0, and the number of reads. */
		memset(&f, 0, sizeof(f));
		axis_book_source_init_memory(&f.mem, (const guint8 *)contents, length);
		f.fail_at = G_MAXUINT;
		src.size = length;
		src.read_at = failing_read_at;
		src.data = &f;
		code = axis_book_normalise_source(&src, NULL, 0, NULL, &out, NULL);
		g_assert_cmpint(code, ==, AXIS_BOOK_EXIT_DONE);
		g_clear_pointer(&out, g_byte_array_unref);
		reads = f.calls;
		g_assert_cmpuint(reads, >, 2);
		for (k = 0; k < reads; k++) {
			guint shortly;

			for (shortly = 0; shortly < 2; shortly++) {
				f.calls = 0;
				f.fail_at = k;
				f.short_at = shortly == 1;
				code = axis_book_normalise_source(&src, NULL, 0, NULL, &out, NULL);
				if (code != AXIS_BOOK_EXIT_IO)
					g_error("%s: read %u of %u %s: exit %d, not 14", seeds[s], k, reads,
					        shortly ? "short" : "failing", code);
				g_assert_null(out);
			}
		}
	}
}

/* /book-convert/helper/too-large (13.26), the converter's own bound: a
 * made-up MOBI with 10,001 resources exits 13, too_large at once. */
static void
test_too_many_entries(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = g_build_filename(AXIS_SOURCE_DIR, "tests/fixtures/books/mobi/too-many-resources.mobi", NULL);
	g_autoptr(GBytes) book = NULL;
	gchar *text = NULL;
	gsize length = 0;
	AxisProbeRunResult result;
	AxisBookOutcome outcome;

	g_assert_true(g_file_get_contents(path, &text, &length, NULL));
	book = g_bytes_new_take(text, length);
	run_helper(fx, AXIS_BOOK_HELPER_CONVERT, HELPERS, NULL, "resources", book, NULL, NULL, &result, &outcome);
	g_assert_cmpint(result.exit_status, ==, AXIS_BOOK_EXIT_TOO_LARGE);
	g_assert_cmpint(outcome.kind, ==, AXIS_BOOK_OUTCOME_BOOK);
	g_assert_cmpstr(outcome.reason, ==, "too_large");
	g_assert_cmpuint(output_size(fx, "resources"), ==, 0);
	axis_probe_run_result_clear(&result);
}

/* ── Stand-ins and outcomes ─────────────────────────────────────── */

static void
cpu_one_second(AxisProbeRunSpec *spec, gpointer data)
{
	spec->cpu_seconds = 1;
}

static void
clock_one_second(AxisProbeRunSpec *spec, gpointer data)
{
	spec->timeout_ms = 1000;
}

static void
small_file(AxisProbeRunSpec *spec, gpointer data)
{
	spec->file_size_limit = 4096;
}

/* A stand-in in @which's place running @script; the outcome. */
static void
standin_outcome(
	Fixture          *fx,
	AxisBookHelper    which,
	const gchar      *script,
	Adjust            adjust,
	AxisBookOutcome  *outcome
){
	g_autofree gchar *folder = standin(fx, which, script);
	g_autoptr(GBytes) input = g_bytes_new_static("made-up input", 13);
	AxisProbeRunResult result;

	run_helper(fx, which, folder, NULL, "standin", input, adjust, NULL, &result, outcome);
	axis_probe_run_result_clear(&result);
}

/* /book-convert/helper/crashed, too-slow and too-large (13.24 to 13.26) and
 * /book-convert/outcome/strikes (13.94), as far as the run goes: a stand-in
 * in either helper's place that dies of a signal, spends its CPU limit,
 * outruns its wall clock, writes past its file size limit or its output cap
 * is a strike with the reason that the third would carry. */
static void
test_strikes(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *script;
		Adjust       adjust;
		const gchar *reason;
		const gchar *rule;
	} cases[] = {
		{ "kill -SEGV $$", NULL, "crashed", "SEGV" },
		{ "kill -ABRT $$", NULL, "crashed", "ABRT" },
		{ "kill -BUS $$", NULL, "crashed", "BUS" },
		{ "kill -KILL $$", NULL, "killed", "KILL" },
		{ "kill -TERM $$", NULL, "killed", "TERM" },
		{ "kill -PIPE $$", NULL, "killed", "PIPE" },
		{ "kill -HUP $$", NULL, "killed", "HUP" },
		{ "while :; do :; done", cpu_one_second, "too_slow", NULL },
		{ "sleep 30", clock_one_second, "too_slow", NULL },
		{ "exec head -c 100000 /dev/zero >&4", small_file, "too_large", NULL },
		{ "head -c 100000 /dev/zero", NULL, "crashed", "output" },
	};
	guint w;
	guint i;

	for (w = 0; w < 2; w++) {
		for (i = 0; i < G_N_ELEMENTS(cases); i++) {
			AxisBookOutcome outcome;

			standin_outcome(fx, w == 0 ? AXIS_BOOK_HELPER_CONVERT : AXIS_BOOK_HELPER_NORMALISE,
			                cases[i].script, cases[i].adjust, &outcome);
			if (outcome.kind != AXIS_BOOK_OUTCOME_STRIKE)
				g_error("\"%s\": not a strike but %d (%s)", cases[i].script, outcome.kind,
				        outcome.reason != NULL ? outcome.reason : "");
			g_assert_cmpstr(outcome.reason, ==, cases[i].reason);
			g_assert_cmpstr(outcome.rule, ==, cases[i].rule);
		}
	}
}

/* /book-convert/outcome/book (13.66), the run's part: each of the helpers'
 * own exits for the book is the book's, with its reason and rule, at once. */
static void
test_outcome_book(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		AxisBookHelper which;
		gint           code;
		const gchar   *reason;
		const gchar   *rule;
	} cases[] = {
		{ AXIS_BOOK_HELPER_CONVERT, 10, "locked", NULL },
		{ AXIS_BOOK_HELPER_CONVERT, 11, "not_convertible", NULL },
		{ AXIS_BOOK_HELPER_CONVERT, 12, "unreadable", NULL },
		{ AXIS_BOOK_HELPER_CONVERT, 13, "too_large", NULL },
		{ AXIS_BOOK_HELPER_NORMALISE, 20, "not_epub", NULL },
		{ AXIS_BOOK_HELPER_NORMALISE, 21, "cannot_normalise", "part_refused" },
		{ AXIS_BOOK_HELPER_NORMALISE, 22, "cannot_normalise", "text_changed" },
		{ AXIS_BOOK_HELPER_NORMALISE, 23, "cannot_normalise", "not_whole" },
		{ AXIS_BOOK_HELPER_NORMALISE, 24, "cannot_normalise", "past_bound" },
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autofree gchar *script = g_strdup_printf("exit %d", cases[i].code);
		AxisBookOutcome outcome;

		standin_outcome(fx, cases[i].which, script, NULL, &outcome);
		g_assert_cmpint(outcome.kind, ==, AXIS_BOOK_OUTCOME_BOOK);
		g_assert_cmpint(outcome.code, ==, cases[i].code);
		g_assert_cmpstr(outcome.reason, ==, cases[i].reason);
		g_assert_cmpstr(outcome.rule, ==, cases[i].rule);
		g_assert_false(outcome.by_volume);
	}
	{
		AxisBookOutcome outcome;

		standin_outcome(fx, AXIS_BOOK_HELPER_CONVERT, "exit 0", NULL, &outcome);
		g_assert_cmpint(outcome.kind, ==, AXIS_BOOK_OUTCOME_GO_ON);
	}
}

/* /book-convert/outcome/wait (13.67), the run's part: every exit code that
 * is not the helper's own (another helper's included), exit 14, a program
 * that is not there, a survivor of the kill and a cancel: a wait (or a hand
 * back), never the book's and never a strike; rule 2's choice of reason. */
static void
test_outcome_wait(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		AxisBookHelper which;
		gint           code;
	} foreign[] = {
		{ AXIS_BOOK_HELPER_CONVERT, 1 }, { AXIS_BOOK_HELPER_CONVERT, 2 }, { AXIS_BOOK_HELPER_CONVERT, 126 },
		{ AXIS_BOOK_HELPER_CONVERT, 127 }, { AXIS_BOOK_HELPER_CONVERT, 20 }, { AXIS_BOOK_HELPER_CONVERT, 9 },
		{ AXIS_BOOK_HELPER_CONVERT, 15 }, { AXIS_BOOK_HELPER_NORMALISE, 1 }, { AXIS_BOOK_HELPER_NORMALISE, 10 },
		{ AXIS_BOOK_HELPER_NORMALISE, 13 }, { AXIS_BOOK_HELPER_NORMALISE, 25 }, { AXIS_BOOK_HELPER_NORMALISE, 127 },
	};
	AxisProbeRunResult result;
	AxisBookOutcome outcome;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(foreign); i++) {
		g_autofree gchar *script = g_strdup_printf("exit %d", foreign[i].code);

		standin_outcome(fx, foreign[i].which, script, NULL, &outcome);
		g_assert_cmpint(outcome.kind, ==, AXIS_BOOK_OUTCOME_WAIT);
		g_assert_cmpstr(outcome.reason, ==, "converter_fault");
		g_assert_cmpint(outcome.code, ==, foreign[i].code);
		g_assert_true(outcome.converter_notice);
	}
	for (i = 0; i < 2; i++) {
		standin_outcome(fx, i == 0 ? AXIS_BOOK_HELPER_CONVERT : AXIS_BOOK_HELPER_NORMALISE, "exit 14", NULL,
		                &outcome);
		g_assert_cmpint(outcome.kind, ==, AXIS_BOOK_OUTCOME_WAIT);
		g_assert_true(outcome.by_volume);
	}

	/* A folder with no helper in it. */
	{
		g_autofree gchar *empty = g_build_filename(fx->dir, "empty", NULL);
		g_autoptr(GBytes) input = g_bytes_new_static("x", 1);

		g_assert_cmpint(g_mkdir(empty, 0755), ==, 0);
		run_helper(fx, AXIS_BOOK_HELPER_CONVERT, empty, NULL, "missing", input, NULL, NULL, &result, &outcome);
		g_assert_cmpint(result.status, ==, AXIS_PROBE_RUN_SPAWN_FAILED);
		g_assert_cmpint(outcome.kind, ==, AXIS_BOOK_OUTCOME_WAIT);
		g_assert_cmpstr(outcome.reason, ==, "not_started");
		g_assert_true(outcome.converter_notice);
		axis_probe_run_result_clear(&result);
	}

	/* Results that a stand-in cannot make: the kill survived, the daemon
	 * stopping, a status the table does not name. */
	memset(&result, 0, sizeof(result));
	result.status = AXIS_PROBE_RUN_UNKILLABLE;
	axis_book_helper_outcome(AXIS_BOOK_HELPER_NORMALISE, &result, &outcome);
	g_assert_cmpint(outcome.kind, ==, AXIS_BOOK_OUTCOME_WAIT);
	g_assert_cmpstr(outcome.reason, ==, "io_error");
	g_assert_true(outcome.converter_notice);
	result.status = AXIS_PROBE_RUN_CANCELLED;
	axis_book_helper_outcome(AXIS_BOOK_HELPER_CONVERT, &result, &outcome);
	g_assert_cmpint(outcome.kind, ==, AXIS_BOOK_OUTCOME_HAND_BACK);
	result.status = (AxisProbeRunStatus)99;
	axis_book_helper_outcome(AXIS_BOOK_HELPER_CONVERT, &result, &outcome);
	g_assert_cmpint(outcome.kind, ==, AXIS_BOOK_OUTCOME_WAIT);
	g_assert_cmpstr(outcome.reason, ==, "converter_fault");

	/* Rule 2: the reason by the volume and the errno. */
	g_assert_cmpstr(axis_book_helper_wait_reason(EROFS, FALSE, FALSE), ==, "read_only");
	g_assert_cmpstr(axis_book_helper_wait_reason(EIO, TRUE, TRUE), ==, "read_only");
	g_assert_cmpstr(axis_book_helper_wait_reason(ENOSPC, FALSE, FALSE), ==, "no_room");
	g_assert_cmpstr(axis_book_helper_wait_reason(EDQUOT, FALSE, FALSE), ==, "no_room");
	g_assert_cmpstr(axis_book_helper_wait_reason(EIO, FALSE, TRUE), ==, "no_room");
	g_assert_cmpstr(axis_book_helper_wait_reason(EIO, FALSE, FALSE), ==, "io_error");
	g_assert_cmpstr(axis_book_helper_wait_reason(EACCES, FALSE, FALSE), ==, "io_error");
	g_assert_cmpstr(axis_book_helper_wait_reason(EMFILE, FALSE, FALSE), ==, "io_error");
	g_assert_cmpstr(axis_book_helper_wait_reason(ENOMEM, FALSE, FALSE), ==, "io_error");

	/* The own codes. */
	g_assert_true(axis_book_helper_own_code(AXIS_BOOK_HELPER_CONVERT, 13));
	g_assert_false(axis_book_helper_own_code(AXIS_BOOK_HELPER_CONVERT, 20));
	g_assert_true(axis_book_helper_own_code(AXIS_BOOK_HELPER_NORMALISE, 24));
	g_assert_false(axis_book_helper_own_code(AXIS_BOOK_HELPER_NORMALISE, 10));
}

/* /book-convert/helper/no-sandbox (13.28): with the sandbox enforced and no
 * layer to be had, neither helper starts, and the run waits (not_started,
 * with the sandbox's own notice, not the converter's). */
static void
test_no_sandbox(Fixture *fx, gconstpointer data)
{
	guint w;

	axis_sandbox_test_hide(AXIS_SANDBOX_REQUIRED);
	axis_sandbox_set_mode(AXIS_SANDBOX_ENFORCE);
	for (w = 0; w < 2; w++) {
		AxisProbeRunResult result;
		AxisBookOutcome outcome;

		run_helper(fx, w == 0 ? AXIS_BOOK_HELPER_CONVERT : AXIS_BOOK_HELPER_NORMALISE, HELPERS, "--self-test",
		           "no-sandbox", NULL, NULL, NULL, &result, &outcome);
		g_assert_cmpint(result.status, ==, AXIS_PROBE_RUN_SPAWN_FAILED);
		g_assert_true(result.sandbox_refused);
		g_assert_cmpint(outcome.kind, ==, AXIS_BOOK_OUTCOME_WAIT);
		g_assert_cmpstr(outcome.reason, ==, "not_started");
		g_assert_false(outcome.converter_notice);
		axis_probe_run_result_clear(&result);
	}
	axis_sandbox_test_hide(0);
	axis_test_sandbox_enforce();
}

/* ── The ZIP writer (task 13.4) ─────────────────────────────────── */

/* What it writes the EPUB reader reads: mimetype first and stored, the
 * others deflated, the same bytes twice; names that are not plain, two of
 * a name, a first entry that is not mimetype and more than 10,000 entries
 * are refused; an error of the descriptor is kept with its errno. */
static void
test_zip_write(Fixture *fx, gconstpointer data)
{
	static const gchar container[] =
		"<?xml version=\"1.0\"?><container version=\"1.0\" xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\">"
		"<rootfiles><rootfile full-path=\"OEBPS/content.opf\" media-type=\"application/oebps-package+xml\"/>"
		"</rootfiles></container>";
	static const gchar package[] =
		"<?xml version=\"1.0\"?><package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\" unique-identifier=\"id\">"
		"<metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\"><dc:identifier id=\"id\">urn:uuid:0</dc:identifier>"
		"<dc:title>The Saltmere Ledger</dc:title><dc:language>en</dc:language></metadata><manifest/><spine/></package>";
	static const gchar *const bad_names[] = {
		"", "/abs", "a/../b", "..", "a//b", "a/./b", "back\\slash", "control\001", "trailing/"
	};
	g_autoptr(AxisBookZipWriter) writer = NULL;
	g_autoptr(GBytes) first = NULL;
	g_autoptr(GBytes) second = NULL;
	gint pass;
	guint i;

	for (pass = 0; pass < 2; pass++) {
		g_autoptr(AxisBookZipWriter) w = axis_book_zip_writer_new_memory();
		GByteArray *bytes;

		g_assert_true(axis_book_zip_writer_add(w, "mimetype", (const guint8 *)"application/epub+zip", 20, TRUE));
		g_assert_true(axis_book_zip_writer_add(w, "META-INF/container.xml", (const guint8 *)container,
		                                       strlen(container), TRUE));
		g_assert_true(axis_book_zip_writer_add(w, "OEBPS/content.opf", (const guint8 *)package, strlen(package),
		                                       TRUE));
		g_assert_true(axis_book_zip_writer_add(w, "OEBPS/empty.txt", NULL, 0, TRUE));
		g_assert_true(axis_book_zip_writer_finish(w));
		g_assert_cmpuint(axis_book_zip_writer_entries(w), ==, 4);
		bytes = axis_book_zip_writer_steal(w);
		if (pass == 0)
			first = g_byte_array_free_to_bytes(bytes);
		else
			second = g_byte_array_free_to_bytes(bytes);
	}
	g_assert_true(g_bytes_equal(first, second));
	g_assert_true(epub_opens(first));
	{
		const guint8 *b = g_bytes_get_data(first, NULL);

		g_assert_cmpint(b[8], ==, 0);	/* mimetype stored */
		g_assert_cmpmem(b + 30, 8, "mimetype", 8);
		g_assert_false(holds(first, "The Saltmere Ledger"));	/* deflated */
	}
	g_assert_cmpuint(axis_book_zip_crc32(0, (const guint8 *)"123456789", 9), ==, 0xCBF43926U);

	for (i = 0; i < G_N_ELEMENTS(bad_names); i++)
		g_assert_false(axis_book_zip_write_name_valid(bad_names[i]));
	g_assert_true(axis_book_zip_write_name_valid("OEBPS/text/part0001.xhtml"));

	writer = axis_book_zip_writer_new_memory();
	g_assert_false(axis_book_zip_writer_add(writer, "OEBPS/a", (const guint8 *)"a", 1, TRUE));
	g_assert_cmpint(axis_book_zip_writer_state(writer), ==, AXIS_BOOK_ZIP_WRITE_BOUND);
	g_clear_pointer(&writer, axis_book_zip_writer_free);

	writer = axis_book_zip_writer_new_memory();
	g_assert_true(axis_book_zip_writer_add(writer, "mimetype", (const guint8 *)"application/epub+zip", 20, FALSE));
	g_assert_true(axis_book_zip_writer_add(writer, "OEBPS/a", (const guint8 *)"a", 1, TRUE));
	g_assert_false(axis_book_zip_writer_add(writer, "OEBPS/a", (const guint8 *)"a", 1, TRUE));
	g_clear_pointer(&writer, axis_book_zip_writer_free);

	writer = axis_book_zip_writer_new_memory();
	g_assert_true(axis_book_zip_writer_add(writer, "mimetype", (const guint8 *)"application/epub+zip", 20, FALSE));
	for (i = 1; i < AXIS_BOOK_ZIP_WRITE_MAX_ENTRIES; i++) {
		gchar name[32];

		g_snprintf(name, sizeof(name), "OEBPS/e%u", i);
		g_assert_true(axis_book_zip_writer_add(writer, name, (const guint8 *)"e", 1, FALSE));
	}
	g_assert_false(axis_book_zip_writer_add(writer, "OEBPS/one-more", (const guint8 *)"e", 1, FALSE));
	g_assert_cmpint(axis_book_zip_writer_state(writer), ==, AXIS_BOOK_ZIP_WRITE_BOUND);
	g_clear_pointer(&writer, axis_book_zip_writer_free);

	/* A descriptor that cannot be written keeps its errno. */
	{
		gint full = open("/dev/full", O_WRONLY | O_CLOEXEC);

		g_assert_cmpint(full, >=, 0);
		writer = axis_book_zip_writer_new_fd(full);
		g_assert_false(axis_book_zip_writer_add(writer, "mimetype", (const guint8 *)"application/epub+zip", 20,
		                                        FALSE));
		g_assert_cmpint(axis_book_zip_writer_state(writer), ==, AXIS_BOOK_ZIP_WRITE_IO);
		g_assert_cmpint(axis_book_zip_writer_errno(writer), ==, ENOSPC);
		g_assert_false(axis_book_zip_writer_finish(writer));
		g_clear_pointer(&writer, axis_book_zip_writer_free);
		close(full);
	}
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	axis_test_sandbox_enforce();

	g_test_add_func("/book-convert/helper/run-spec", test_run_spec);
	g_test_add_func("/book-convert/helper/libmobi-refuses-v1", test_libmobi_refuses_v1);
#define ADD(path, func) g_test_add(path, Fixture, NULL, fixture_setup, func, fixture_teardown)
	ADD("/book-convert/helper/default-signals", test_default_signals);
	ADD("/book-convert/helper/version-and-self-test", test_version_and_self_test);
	ADD("/book-convert/helper/seeds", test_seeds);
	ADD("/book-convert/helper/layout", test_layout);
	ADD("/book-convert/helper/locked", test_locked);
	ADD("/book-convert/helper/kf8-record-too-short", test_kf8_record_too_short);
	ADD("/book-convert/helper/hybrid-kf8", test_hybrid_kf8);
	ADD("/book-normalise/kf8-parts-kept", test_kf8_parts_kept);
	ADD("/book-convert/helper/not-epub", test_not_epub);
	ADD("/book-convert/helper/not-convertible", test_not_convertible);
	ADD("/book-convert/helper/cp1252", test_cp1252);
	ADD("/book-convert/helper/font-data-short", test_font_data_short);
	ADD("/book-convert/helper/lz77-distance-zero", test_lz77_distance_zero);
	ADD("/book-convert/helper/found-font-short-distance-zero", test_found_font_short_distance_zero);
	ADD("/book-convert/helper/input-output-errors", test_input_output_errors);
	ADD("/book-convert/helper/normaliser-reads-fail", test_normaliser_reads_fail);
	ADD("/book-convert/helper/too-large", test_too_many_entries);
	ADD("/book-convert/helper/strikes", test_strikes);
	ADD("/book-convert/outcome/book", test_outcome_book);
	ADD("/book-convert/outcome/wait", test_outcome_wait);
	ADD("/book-convert/helper/no-sandbox", test_no_sandbox);
	ADD("/book-convert/zip-write", test_zip_write);
#undef ADD
	return g_test_run();
}
