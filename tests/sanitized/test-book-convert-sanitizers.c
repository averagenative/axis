/*
 * test-book-convert-sanitizers.c - both helpers of the MOBI converter under
 * AddressSanitizer and UndefinedBehaviorSanitizer, over every seed
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * add-books-module, design.md section 6e, "Fuzzed and run under
 * sanitizers"; test 13.29, /book-convert/seeds-under-sanitizers.  Run by
 * make check-book-convert-sanitizers (make check with no shard, and make
 * check-without-tests), never by make test.  The helpers are those of
 * $(OUTDIR)/helpers-sanitized (AXIS_BOOK_HELPERS_SANITIZED_DIR), run
 * through the run code of production (axis_book_helper_run_init() and
 * axis_probe_run()) under the sandbox, with the test's changes: no
 * address-space limit, a CPU limit of 120 seconds (hard 125), a wall clock
 * of 300 seconds, production's file size limit, the helpers' folder
 * readable (their libmobi.so.0, found through RUNPATH $ORIGIN), and the
 * sanitizers' options in their environment, so that a finding ends a
 * helper with SIGABRT.  Each helper's self-test runs first: when it does
 * not pass, the test fails as a helper that could not start under the
 * sandbox, never as a finding.  Then every seed of both fuzz targets: a
 * death by a signal, a kill at a limit, an exit code that is not the
 * helper's own and a start that fails each fail the test, naming the seed.
 * The plain helpers of this build carry no sanitizer's runtime.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <fcntl.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <string.h>
#include <unistd.h>

#include "axis-test-sandbox.h"
#include "axis-test-storage.h"
#include "import/axis-book-helpers.h"
#include "probe/axis-probe-run.h"

#define SANITIZED AXIS_BOOK_HELPERS_SANITIZED_DIR
#define PLAIN AXIS_BOOK_HELPERS_DIR
#define CORPUS AXIS_SOURCE_DIR "/tests/fuzz/corpus"

static const gchar *const sanitizer_options[] = {
	/* exitcode=1 for both: standalone LeakSanitizer's default, 23, is a
	 * book's outcome (not_whole), and no build's finding may read as one. */
	"ASAN_OPTIONS=abort_on_error=1:detect_leaks=0:exitcode=1",
	"LSAN_OPTIONS=exitcode=1",
	"UBSAN_OPTIONS=halt_on_error=1:abort_on_error=1:print_stacktrace=1",
	NULL
};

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

static const gchar *
helper_name(AxisBookHelper which)
{
	return which == AXIS_BOOK_HELPER_CONVERT ? AXIS_BOOK_CONVERT_PROGRAM : AXIS_BOOK_NORMALISE_PROGRAM;
}

/* Runs the sanitized @which with @word or on @input (a file's path), its
 * output in @fx's folder. */
static void
run_sanitized(
	Fixture            *fx,
	AxisBookHelper      which,
	const gchar        *word,
	const gchar        *input,
	AxisProbeRunResult *result
){
	g_autofree gchar *out_path = g_build_filename(fx->dir, "out", NULL);
	AxisBookHelperRun run;
	GStatBuf st;
	gint in = -1;
	gint out;
	gint words[2] = { -1, -1 };
	guint64 size = 0;

	if (input != NULL) {
		in = open(input, O_RDONLY | O_CLOEXEC);
		g_assert_cmpint(in, >=, 0);
		g_assert_cmpint(g_stat(input, &st), ==, 0);
		size = (guint64)st.st_size;
	}
	(void)g_unlink(out_path);
	out = open(out_path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	g_assert_cmpint(out, >=, 0);
	/* The normaliser's words: none (an empty descriptor 5). */
	if (which == AXIS_BOOK_HELPER_NORMALISE) {
		g_assert_cmpint(pipe(words), ==, 0);
		close(words[1]);
	}
	axis_book_helper_run_init(&run, which, SANITIZED, word, in, out, words[0], size);
	run.spec.memory_limit = 0;
	run.spec.cpu_seconds = 120;
	run.spec.cpu_grace = 5;
	run.spec.timeout_ms = 300 * 1000;
	run.spec.environment = sanitizer_options;
	axis_probe_run(&run.spec, result);
	axis_book_helper_run_clear(&run);
	if (in >= 0)
		close(in);
	close(out);
	if (words[0] >= 0)
		close(words[0]);
}

static gchar *
said(const AxisProbeRunResult *result)
{
	return g_strndup((const gchar *)result->errors->data, result->errors->len);
}

/* The self-test, which must pass before any seed means anything. */
static void
self_test(
	Fixture        *fx,
	AxisBookHelper  which
){
	AxisProbeRunResult result;

	run_sanitized(fx, which, "--self-test", NULL, &result);
	if (result.status != AXIS_PROBE_RUN_OK) {
		g_autofree gchar *text = said(&result);

		g_error("the sanitized helper could not start under the sandbox: %s: %s %d (%s): %s", helper_name(which),
		        axis_probe_run_status_describe(result.status), result.exit_status,
		        result.message != NULL ? result.message : "", text);
	}
	axis_probe_run_result_clear(&result);
}

/* Every seed of @corpus through @which. */
static guint
seeds(
	Fixture        *fx,
	AxisBookHelper  which,
	const gchar    *corpus
){
	g_autofree gchar *folder = g_build_filename(CORPUS, corpus, NULL);
	g_autoptr(GDir) dir = g_dir_open(folder, 0, NULL);
	g_autoptr(GPtrArray) names = g_ptr_array_new_with_free_func(g_free);
	const gchar *name;
	guint i;

	g_assert_nonnull(dir);
	while ((name = g_dir_read_name(dir)) != NULL)
		g_ptr_array_add(names, g_strdup(name));
	g_ptr_array_sort_values(names, (GCompareFunc)strcmp);
	for (i = 0; i < names->len; i++) {
		const gchar *seed = g_ptr_array_index(names, i);
		g_autofree gchar *path = g_build_filename(folder, seed, NULL);
		AxisProbeRunResult result;

		run_sanitized(fx, which, NULL, path, &result);
		if ((result.status != AXIS_PROBE_RUN_OK && result.status != AXIS_PROBE_RUN_EXITED) ||
		    !axis_book_helper_own_code(which, result.exit_status)) {
			g_autofree gchar *text = said(&result);

			g_error("%s on the seed %s/%s: %s %d (%s): %s", helper_name(which), corpus, seed,
			        axis_probe_run_status_describe(result.status), result.exit_status,
			        result.message != NULL ? result.message : "", text);
		}
		g_test_message("%s %s: exit %d", helper_name(which), seed, result.exit_status);
		axis_probe_run_result_clear(&result);
	}
	return names->len;
}

/* Whether @path carries a sanitizer's runtime: a dynamic dependency on one,
 * or its symbols linked in. */
static gboolean
carries_sanitizer(const gchar *path)
{
	g_autofree gchar *quoted = g_shell_quote(path);
	g_autofree gchar *command = g_strdup_printf("sh -c 'readelf -dW %s; nm -D %s 2>/dev/null'", quoted, quoted);
	g_autofree gchar *out = NULL;
	gint status = 0;

	g_assert_true(g_spawn_command_line_sync(command, &out, NULL, &status, NULL));
	return strstr(out, "libasan") != NULL || strstr(out, "libubsan") != NULL || strstr(out, "__asan_") != NULL ||
	       strstr(out, "__ubsan_") != NULL;
}

/* /book-convert/seeds-under-sanitizers (13.29). */
static void
test_seeds_under_sanitizers(Fixture *fx, gconstpointer data)
{
	static const gchar *const files[] = {
		AXIS_BOOK_CONVERT_PROGRAM, AXIS_BOOK_NORMALISE_PROGRAM, AXIS_BOOK_LIBMOBI_LIBRARY
	};
	guint i;
	guint n;

	for (i = 0; i < G_N_ELEMENTS(files); i++) {
		g_autofree gchar *sanitized = g_build_filename(SANITIZED, files[i], NULL);
		g_autofree gchar *plain = g_build_filename(PLAIN, files[i], NULL);

		g_assert_true(g_file_test(sanitized, G_FILE_TEST_IS_REGULAR));
		g_assert_true(g_file_test(plain, G_FILE_TEST_IS_REGULAR));
		g_assert_true(carries_sanitizer(sanitized));
		g_assert_false(carries_sanitizer(plain));
	}
	self_test(fx, AXIS_BOOK_HELPER_CONVERT);
	self_test(fx, AXIS_BOOK_HELPER_NORMALISE);
	n = seeds(fx, AXIS_BOOK_HELPER_CONVERT, "fuzz-book-convert");
	g_assert_cmpuint(n, >, 0);
	n = seeds(fx, AXIS_BOOK_HELPER_NORMALISE, "fuzz-book-normalise");
	g_assert_cmpuint(n, >, 0);
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	axis_test_sandbox_enforce();
	g_test_add("/book-convert/seeds-under-sanitizers", Fixture, NULL, fixture_setup, test_seeds_under_sanitizers,
	           fixture_teardown);
	return g_test_run();
}
