/*
 * test-sandbox.c - the helper programs' sandbox: what each profile lets a
 * helper do and refuses it, the limits, the modes, and that what the
 * sandbox says it applies is what it applies
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The helper is tests/helpers/axis-sandbox-try.c, run through
 * axis_probe_run() exactly as ffprobe is: it tries each thing and prints
 * whether it was let.  An attempt that a layer stops is expected refused
 * where this machine has the layer, and expected let where it has not (the
 * sandbox must not claim what it lacks); each such case says so.  The
 * attempts of the later rules (check_attempts()) are each run twice, once
 * with the sandbox off, where each must work (so that its refusal is the
 * sandbox's, not the machine's), then with it, with the error the sandbox
 * answers; those that only the filter refuses, besides Landlock, are run
 * with Landlock's layer taken away.  What a run cannot show (a call newer
 * than the filter, setpriority() for every process of the user), the
 * filter's program shows, run here on the call (test_filter_program()).  No
 * database.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sched.h>
#include <signal.h>
#include <stddef.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/personality.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <sys/xattr.h>
#include <unistd.h>

#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>

#include "axis-test-storage.h"
#include "import/axis-book-helpers.h"
#include "probe/axis-probe-run.h"
#include "probe/axis-sandbox.h"

#define TRY AXIS_SANDBOX_TRY_PATH

/* ── Helpers ────────────────────────────────────────────────────── */

typedef struct
{
	gchar *dir;	/* the test's own: nothing in it is given to the helper */
	gchar *outside;	/* a file in it */
	gchar *script;	/* a script in it, executable */
	gchar *work;	/* a folder in it, the run's working directory */
	gint   listeners[2];
	guint16 ports[2];
} Fixture;

static gint
listen_loopback(guint16 *port)
{
	struct sockaddr_in address;
	socklen_t length = sizeof(address);
	gint fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);

	g_assert_cmpint(fd, >=, 0);
	memset(&address, 0, sizeof(address));
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	g_assert_cmpint(bind(fd, (struct sockaddr *)&address, sizeof(address)), ==, 0);
	g_assert_cmpint(listen(fd, 8), ==, 0);
	g_assert_cmpint(getsockname(fd, (struct sockaddr *)&address, &length), ==, 0);
	*port = ntohs(address.sin_port);
	return fd;
}

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;

	fx->dir = axis_test_storage_dir_new();
	fx->outside = g_build_filename(fx->dir, "outside.txt", NULL);
	g_assert_true(g_file_set_contents(fx->outside, "not the helper's\n", -1, &error));
	fx->script = g_build_filename(fx->dir, "script.sh", NULL);
	g_assert_true(g_file_set_contents(fx->script, "#!/bin/sh\nexit 0\n", -1, &error));
	g_assert_cmpint(g_chmod(fx->script, 0755), ==, 0);
	fx->work = g_build_filename(fx->dir, "work", NULL);
	g_assert_cmpint(g_mkdir(fx->work, 0700), ==, 0);
	fx->listeners[0] = listen_loopback(&fx->ports[0]);
	fx->listeners[1] = listen_loopback(&fx->ports[1]);
	axis_sandbox_test_hide(0);
	axis_sandbox_set_mode(AXIS_SANDBOX_BEST_EFFORT);
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	axis_sandbox_test_hide(0);
	axis_sandbox_set_mode(AXIS_SANDBOX_BEST_EFFORT);
	close(fx->listeners[0]);
	close(fx->listeners[1]);
	g_free(fx->outside);
	g_free(fx->script);
	g_free(fx->work);
	axis_test_storage_dir_free(fx->dir);
}

static guint
layers(void)
{
	return axis_sandbox_get_active();
}

static gboolean
has(guint layer)
{
	return (layers() & layer) != 0;
}

/*
 * Runs the helper with @words (attempts separated by "--") under @spec
 * (NULL: the probe profile), in @work (NULL: "/"), with the limits given (0:
 * none), @fd as its descriptor 3 (-1: none) and @extra as 5 onwards;
 * returns its lines.  It must have run.
 */
static gchar **
run_try_given(
	const AxisSandboxSpec *spec,
	const gchar           *work,
	guint64                memory_limit,
	guint64                file_size_limit,
	gint                   fd,
	const gint            *extra,
	guint                  n_extra,
	const gchar *const    *words
){
	GPtrArray *argv = g_ptr_array_new();
	AxisProbeRunSpec run;
	AxisProbeRunResult result;
	gchar *text;
	gchar **lines;
	guint i;

	g_ptr_array_add(argv, (gpointer)TRY);
	for (i = 0; words[i] != NULL; i++)
		g_ptr_array_add(argv, (gpointer)words[i]);
	g_ptr_array_add(argv, NULL);
	memset(&run, 0, sizeof(run));
	run.argv = (const gchar *const *)argv->pdata;
	run.fd = fd;
	run.extra_fds = extra;
	run.n_extra_fds = n_extra;
	run.timeout_ms = 20000;
	run.output_cap = 64 * 1024;
	run.error_cap = 4096;
	run.memory_limit = memory_limit;
	run.file_size_limit = file_size_limit;
	run.working_directory = work;
	if (spec != NULL)
		run.sandbox = *spec;
	axis_probe_run(&run, &result);
	g_ptr_array_free(argv, TRUE);
	if (result.status != AXIS_PROBE_RUN_OK) {
		g_autofree gchar *said = g_strndup((const gchar *)result.output->data, result.output->len);

		g_error("the helper did not run: %s, status %d (%s); it printed: %s",
			axis_probe_run_status_describe(result.status), result.exit_status,
			result.message != NULL ? result.message : "", said);
	}
	text = g_strndup((const gchar *)result.output->data, result.output->len);
	lines = g_strsplit(text, "\n", -1);
	g_free(text);
	axis_probe_run_result_clear(&result);
	return lines;
}

static gchar **
run_try_words(
	const AxisSandboxSpec *spec,
	const gchar           *work,
	guint64                memory_limit,
	guint64                file_size_limit,
	const gchar *const    *words
){
	return run_try_given(spec, work, memory_limit, file_size_limit, -1, NULL, 0, words);
}

static gchar **
run_try(
	const AxisSandboxSpec *spec,
	const gchar           *work,
	const gchar           *first,
	...
){
	GPtrArray *words = g_ptr_array_new();
	const gchar *word;
	va_list more;
	gchar **lines;

	va_start(more, first);
	for (word = first; word != NULL; word = va_arg(more, const gchar *))
		g_ptr_array_add(words, (gpointer)word);
	va_end(more);
	g_ptr_array_add(words, NULL);
	/* A file size limit of a megabyte: with none (0), any write to a file
	 * ends the helper, whatever the sandbox would say. */
	lines = run_try_words(spec, work, 0, 1048576, (const gchar *const *)words->pdata);
	g_ptr_array_free(words, TRUE);
	return lines;
}

/* Line @i is "@name ok". */
static void
expect_ok(
	gchar       **lines,
	guint         i,
	const gchar  *name
){
	g_autofree gchar *want = g_strdup_printf("%s ok", name);

	g_assert_cmpuint(g_strv_length(lines), >, i);
	g_assert_cmpstr(lines[i], ==, want);
}

/* Line @i is "@name refused @error_number". */
static void
expect_refused(
	gchar       **lines,
	guint         i,
	const gchar  *name,
	gint          error_number
){
	g_autofree gchar *want = g_strdup_printf("%s refused %d", name, error_number);

	g_assert_cmpuint(g_strv_length(lines), >, i);
	g_assert_cmpstr(lines[i], ==, want);
}

/* Refused with @error_number where @layer is applied; let where it is not:
 * the sandbox must not claim a layer it lacks. */
static void
expect_by_layer(
	gchar       **lines,
	guint         i,
	const gchar  *name,
	guint         layer,
	gint          error_number
){
	if (has(layer)) {
		expect_refused(lines, i, name, error_number);
		return;
	}
	g_test_message("%s: %s is not available here, so it is let", name, axis_sandbox_layer_describe(layer));
	expect_ok(lines, i, name);
}

/* As expect_by_layer(), for what something else may refuse too (user
 * namespaces switched off, ptrace limited): only the layer's refusal is
 * asserted. */
static void
expect_by_layer_only(
	gchar       **lines,
	guint         i,
	const gchar  *name,
	guint         layer,
	gint          error_number
){
	if (has(layer)) {
		expect_refused(lines, i, name, error_number);
		return;
	}
	g_test_message("%s: %s is not available here; the line was \"%s\"", name, axis_sandbox_layer_describe(layer),
		lines[i]);
}

/*
 * An attempt of check_attempts(): @name and up to two arguments; @layer the
 * layer that refuses it, with @refused the error it answers (refused 0: the
 * sandbox lets it); @optional: it may fail without the sandbox too, on a
 * machine or a file system that lacks it, which proves nothing and is said.
 */
typedef struct
{
	const gchar *name;
	const gchar *arg[2];
	guint        layer;
	gint         refused;
	gboolean     optional;
} Attempt;

/* A function run before each run of the attempts (to put back what a run
 * without the sandbox changed). */
typedef void (*Prepare)(Fixture *fx);

static gchar **
run_attempts(
	const AxisSandboxSpec *spec,
	const gchar           *work,
	const Attempt         *attempts,
	guint                  n
){
	GPtrArray *words = g_ptr_array_new();
	gchar **lines;
	guint i;
	guint k;

	for (i = 0; i < n; i++) {
		if (i > 0)
			g_ptr_array_add(words, (gpointer)"--");
		g_ptr_array_add(words, (gpointer)attempts[i].name);
		for (k = 0; k < G_N_ELEMENTS(attempts[i].arg) && attempts[i].arg[k] != NULL; k++)
			g_ptr_array_add(words, (gpointer)attempts[i].arg[k]);
	}
	g_ptr_array_add(words, NULL);
	lines = run_try_words(spec, work, 0, 1048576, (const gchar *const *)words->pdata);
	g_ptr_array_free(words, TRUE);
	return lines;
}

/*
 * Runs @attempts with the sandbox off, where each must work, then under
 * @spec in the mode the fixture set (with the layers @hide taken away),
 * where each that worked is refused with its error, where this machine
 * has its layer, and let where it has not.  @prepare (nullable) runs before
 * each run.
 */
static void
check_attempts(
	Fixture               *fx,
	const AxisSandboxSpec *spec,
	const gchar           *work,
	guint                  hide,
	const Attempt         *attempts,
	guint                  n,
	Prepare                prepare
){
	AxisSandboxMode mode = axis_sandbox_get_mode();
	g_autoptr(GString) wrong = g_string_new(NULL);
	g_auto(GStrv) off = NULL;
	g_auto(GStrv) on = NULL;
	guint i;

	if (prepare != NULL)
		prepare(fx);
	axis_sandbox_set_mode(AXIS_SANDBOX_OFF);
	off = run_attempts(spec, work, attempts, n);
	axis_sandbox_set_mode(mode);
	if (prepare != NULL)
		prepare(fx);
	axis_sandbox_test_hide(hide);
	on = run_attempts(spec, work, attempts, n);
	g_assert_cmpuint(g_strv_length(off), >, n - 1);
	g_assert_cmpuint(g_strv_length(on), >, n - 1);
	for (i = 0; i < n; i++) {
		const Attempt *a = &attempts[i];
		g_autofree gchar *ok = g_strdup_printf("%s ok", a->name);
		g_autofree gchar *absent = g_strdup_printf("%s absent 0", a->name);
		g_autofree gchar *what = g_strdup_printf("%s%s%s%s%s", a->name, a->arg[0] != NULL ? " " : "",
			a->arg[0] != NULL ? a->arg[0] : "", a->arg[1] != NULL ? " " : "", a->arg[1] != NULL ? a->arg[1] : "");

		if (g_str_equal(off[i], absent)) {
			g_test_message("%s: this architecture has no such call", what);
			g_assert_cmpstr(on[i], ==, absent);
			continue;
		}
		if (!g_str_equal(off[i], ok)) {
			if (!a->optional)
				g_error("%s does not work without the sandbox (\"%s\"), so its refusal would prove nothing", what,
					off[i]);
			g_test_message("%s: not possible here without the sandbox either (\"%s\"), so it proves nothing", what,
				off[i]);
			g_assert_cmpstr(on[i], !=, ok);
			continue;
		}
		if (a->refused == 0 || (axis_sandbox_get_active() & a->layer) == 0) {
			if (a->refused != 0)
				g_test_message("%s: %s is not available here, so it is let", what,
					axis_sandbox_layer_describe(a->layer));
			if (!g_str_equal(on[i], ok))
				g_string_append_printf(wrong, "\n  %s: expected \"%s\" with the sandbox, got \"%s\"", what, ok, on[i]);
		} else {
			g_autofree gchar *refused = g_strdup_printf("%s refused %d", a->name, a->refused);

			if (!g_str_equal(on[i], refused))
				g_string_append_printf(wrong, "\n  %s: expected \"%s\" with the sandbox (and \"%s\" without), got "
					"\"%s\"", what, refused, ok, on[i]);
		}
	}
	axis_sandbox_test_hide(0);
	/* Every attempt that went wrong, not only the first. */
	if (wrong->len > 0)
		g_error("attempts that did not go as the sandbox says:%s", wrong->str);
}

/* A free UDP port of the loopback address, as it is now. */
static guint16
free_udp_port(void)
{
	struct sockaddr_in address;
	socklen_t length = sizeof(address);
	gint fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	guint16 port;

	g_assert_cmpint(fd, >=, 0);
	memset(&address, 0, sizeof(address));
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	g_assert_cmpint(bind(fd, (struct sockaddr *)&address, sizeof(address)), ==, 0);
	g_assert_cmpint(getsockname(fd, (struct sockaddr *)&address, &length), ==, 0);
	port = ntohs(address.sin_port);
	close(fd);
	return port;
}

/* ── What the machine offers ────────────────────────────────────── */

/* The detected Landlock ABI is the kernel's, the layers follow from it,
 * and the line for the log names each layer as applied or missing. */
static void
test_support(Fixture *fx, gconstpointer data)
{
	AxisSandboxSupport s;
	g_autofree gchar *line = NULL;
	long abi = syscall(444, NULL, 0, 1u);

	axis_sandbox_get_support(&s);
	line = axis_sandbox_describe();
	g_test_message("%s", line);
	if (abi < 0) {
		g_assert_cmpint(s.landlock_abi, ==, 0);
		g_assert_nonnull(s.landlock_problem);
		g_assert_false((s.layers & AXIS_SANDBOX_LAYER_FILES) != 0);
	} else if (s.landlock_abi > 0) {
		g_assert_cmpint(s.landlock_abi, ==, MIN(abi, 255));
		g_assert_true((s.layers & AXIS_SANDBOX_LAYER_FILES) != 0);
		g_assert_cmpint((s.layers & AXIS_SANDBOX_LAYER_TCP) != 0, ==, abi >= 4);
		g_assert_cmpint((s.layers & AXIS_SANDBOX_LAYER_UDP) != 0, ==, abi >= 10);
	} else {
		/* The kernel has it, and a filter around this process refuses it. */
		g_assert_nonnull(s.landlock_problem);
	}
	g_assert_cmpint(s.no_new_privs_inherited, ==, prctl(PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0) == 1);
	g_assert_nonnull(strstr(line, "helper programs' sandbox: best effort"));
	if (s.layers == AXIS_SANDBOX_LAYERS_ALL)
		g_assert_null(strstr(line, "not available here"));
	else
		g_assert_nonnull(strstr(line, "not available here"));
}

/* ── The probe profile ──────────────────────────────────────────── */

/* Spec (sandbox): The probe profile.  It reads the system's files and its
 * own /proc entry, and nothing else by name; it writes nothing; it makes no
 * socket; it cannot trace, leave its process group, make namespaces,
 * signal the process that started it, or push input into a terminal. */
static void
test_probe_profile(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *parent_environ = g_strdup_printf("/proc/%d/environ", (gint)getpid());
	g_autofree gchar *made = g_build_filename(fx->dir, "made.txt", NULL);
	g_auto(GStrv) lines = NULL;

	lines = run_try(NULL, fx->work,
		"read", "/usr/bin/sh", "--",
		"read", fx->outside, "--",
		"write", made, "--",
		"exec", "/usr/bin/true", "--",
		"exec", fx->script, "--",
		"read", "/proc/self/status", "--",
		"read", parent_environ, "--",
		"socket", "inet", "--",
		"socket", "unix", "--",
		"truncate", fx->outside, "--",
		"kill-parent", "--",
		"setsid", "--",
		"setpgid", "--",
		"tiocsti", "--",
		"ptrace", "--",
		"unshare", "--",
		"clone-ns", "--",
		"no-new-privs", "--",
		"seccomp", NULL);
	expect_ok(lines, 0, "read");
	expect_by_layer(lines, 1, "read", AXIS_SANDBOX_LAYER_FILES, EACCES);
	expect_by_layer(lines, 2, "write", AXIS_SANDBOX_LAYER_FILES, EACCES);
	g_assert_false(g_file_test(made, G_FILE_TEST_EXISTS) && has(AXIS_SANDBOX_LAYER_FILES));
	expect_ok(lines, 3, "exec");
	expect_by_layer(lines, 4, "exec", AXIS_SANDBOX_LAYER_FILES, EACCES);
	expect_ok(lines, 5, "read");
	/* Another process's /proc entries are behind Landlock's own rule for
	 * them, besides the file system rules. */
	expect_by_layer(lines, 6, "read", AXIS_SANDBOX_LAYER_FILES, EACCES);
	expect_by_layer(lines, 7, "socket", AXIS_SANDBOX_LAYER_SYSCALLS, EACCES);
	expect_by_layer(lines, 8, "socket", AXIS_SANDBOX_LAYER_SYSCALLS, EACCES);
	expect_by_layer_only(lines, 9, "truncate", AXIS_SANDBOX_LAYER_SYSCALLS, EPERM);
	expect_by_layer_only(lines, 10, "kill-parent", AXIS_SANDBOX_LAYER_SYSCALLS, EPERM);
	/* In a child of the helper, which is not a group leader: without the
	 * filter it would work (test_escapes() shows it does). */
	expect_by_layer(lines, 11, "setsid", AXIS_SANDBOX_LAYER_SYSCALLS, EPERM);
	expect_by_layer(lines, 12, "setpgid", AXIS_SANDBOX_LAYER_SYSCALLS, EPERM);
	expect_by_layer_only(lines, 13, "tiocsti", AXIS_SANDBOX_LAYER_SYSCALLS, EPERM);
	expect_by_layer_only(lines, 14, "ptrace", AXIS_SANDBOX_LAYER_SYSCALLS, EPERM);
	expect_by_layer_only(lines, 15, "unshare", AXIS_SANDBOX_LAYER_SYSCALLS, EPERM);
	expect_by_layer_only(lines, 16, "clone-ns", AXIS_SANDBOX_LAYER_SYSCALLS, EPERM);
	if (has(AXIS_SANDBOX_LAYER_NO_NEW_PRIVS))
		g_assert_cmpstr(lines[17], ==, "no-new-privs ok 1");
	if (has(AXIS_SANDBOX_LAYER_SYSCALLS))
		g_assert_cmpstr(lines[18], ==, "seccomp ok 2");
}

/* Spec (sandbox): The descriptors a helper is given beyond 3 and 4.  It
 * opens each again by /proc/self/fd/N to read, directly or through a link
 * (as ffmpeg's DVD reader opens a disc's parts through the links of its
 * private folder), not to write; Landlock judges such an opening by where
 * the file is, so descriptor 3, which is not one of them, cannot be opened
 * again, and the file beside the given one stays unreadable. */
static void
test_given_files(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *given = g_build_filename(fx->dir, "VTS_01_1.VOB", NULL);
	g_autofree gchar *beside = g_build_filename(fx->dir, "VTS_01_2.VOB", NULL);
	g_autofree gchar *folder = g_build_filename(fx->work, "dvd", NULL);
	g_autofree gchar *link = g_build_filename(folder, "VTS_01_1.VOB", NULL);
	g_autofree gchar *fifth = g_strdup_printf("/proc/self/fd/%d", AXIS_PROBE_RUN_FIRST_EXTRA_FD);
	const gchar *words[] = { "read", fifth, "--", "read", "dvd/VTS_01_1.VOB", "--", "write", fifth, "--",
		"read", "/proc/self/fd/3", "--", "read", beside, NULL };
	const gchar *read[] = { fx->work, NULL };
	g_auto(GStrv) lines = NULL;
	AxisSandboxSpec spec;
	gint extra[1];
	gint in;

	g_assert_true(g_file_set_contents(given, "a part\n", -1, NULL));
	g_assert_true(g_file_set_contents(beside, "another part\n", -1, NULL));
	g_assert_cmpint(g_mkdir(folder, 0700), ==, 0);
	g_assert_cmpint(symlink(fifth, link), ==, 0);
	extra[0] = open(given, O_RDONLY | O_CLOEXEC);
	in = open(fx->outside, O_RDONLY | O_CLOEXEC);
	g_assert_cmpint(extra[0], >=, 0);
	g_assert_cmpint(in, >=, 0);
	/* The probe profile with its working directory to read, as the disc's
	 * assembly runs. */
	memset(&spec, 0, sizeof(spec));
	spec.read = read;

	/* Without the sandbox, each works. */
	axis_sandbox_set_mode(AXIS_SANDBOX_OFF);
	lines = run_try_given(&spec, fx->work, 0, 1048576, in, extra, 1, words);
	expect_ok(lines, 0, "read");
	expect_ok(lines, 1, "read");
	expect_ok(lines, 2, "write");
	expect_ok(lines, 3, "read");
	expect_ok(lines, 4, "read");
	g_clear_pointer(&lines, g_strfreev);
	axis_sandbox_set_mode(AXIS_SANDBOX_BEST_EFFORT);

	lines = run_try_given(&spec, fx->work, 0, 1048576, in, extra, 1, words);
	expect_ok(lines, 0, "read");
	expect_ok(lines, 1, "read");
	expect_by_layer(lines, 2, "write", AXIS_SANDBOX_LAYER_FILES, EACCES);
	expect_by_layer(lines, 3, "read", AXIS_SANDBOX_LAYER_FILES, EACCES);
	expect_by_layer(lines, 4, "read", AXIS_SANDBOX_LAYER_FILES, EACCES);
	close(extra[0]);
	close(in);
}

/* Spec (sandbox): The resource limits.  Memory, descriptors and file size
 * stay as they were, inside the sandbox: a helper over a limit is refused. */
static void
test_limits(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *big = g_build_filename(fx->work, "big.bin", NULL);
	const gchar *words[] = { "memory", "536870912", "--", "files", "100", "--", "big", NULL, "2097152", NULL };
	AxisSandboxSpec spec;
	g_auto(GStrv) lines = NULL;

	words[7] = big;
	memset(&spec, 0, sizeof(spec));
	spec.profile = AXIS_SANDBOX_CONVERT;
	lines = run_try_words(&spec, fx->work, G_GUINT64_CONSTANT(268435456), 1048576, words);
	expect_refused(lines, 0, "memory", ENOMEM);
	expect_refused(lines, 1, "files", EMFILE);
	expect_refused(lines, 2, "big", EFBIG);
}

/* ── The convert profile ────────────────────────────────────────── */

/* Spec (sandbox): The convert profile.  It writes its working directory and
 * nothing else; without the GPU's devices it reads nothing of /sys but the
 * processors (test_gpu_profile() has the GPU's). */
static void
test_convert_profile(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *inside = g_build_filename(fx->work, "out.mkv", NULL);
	g_autofree gchar *made = g_build_filename(fx->dir, "made.txt", NULL);
	AxisSandboxSpec spec;
	g_auto(GStrv) plain = NULL;

	memset(&spec, 0, sizeof(spec));
	spec.profile = AXIS_SANDBOX_CONVERT;
	plain = run_try(&spec, fx->work,
		"write", inside, "--",
		"write", made, "--",
		"read", fx->outside, "--",
		"read", "/sys/kernel/mm/transparent_hugepage/enabled", "--",
		"read", "/sys/devices/system/cpu/online", "--",
		"socket", "inet", NULL);
	expect_ok(plain, 0, "write");
	g_assert_true(g_file_test(inside, G_FILE_TEST_IS_REGULAR));
	expect_by_layer(plain, 1, "write", AXIS_SANDBOX_LAYER_FILES, EACCES);
	expect_by_layer(plain, 2, "read", AXIS_SANDBOX_LAYER_FILES, EACCES);
	if (g_file_test("/sys/kernel/mm/transparent_hugepage/enabled", G_FILE_TEST_EXISTS))
		expect_by_layer(plain, 3, "read", AXIS_SANDBOX_LAYER_FILES, EACCES);
	if (g_file_test("/sys/devices/system/cpu/online", G_FILE_TEST_EXISTS))
		expect_ok(plain, 4, "read");
	expect_by_layer(plain, 5, "socket", AXIS_SANDBOX_LAYER_SYSCALLS, EACCES);
}

/* The kernel driver of a DRM node ("i915", "nvidia"), or NULL. */
static gchar *
drm_driver(const gchar *node)
{
	g_autofree gchar *link = g_strdup_printf("/sys/class/drm/%s/device/driver", node);
	g_autofree gchar *target = g_file_read_link(link, NULL);

	return target != NULL ? g_path_get_basename(target) : NULL;
}

/* A PCI device that is not a GPU (its class is not 0x03): its folder of
 * /sys, or NULL. */
static gchar *
other_pci_device(void)
{
	g_autoptr(GDir) dir = g_dir_open("/sys/bus/pci/devices", 0, NULL);
	const gchar *name;

	while (dir != NULL && (name = g_dir_read_name(dir)) != NULL) {
		g_autofree gchar *class_path = g_build_filename("/sys/bus/pci/devices", name, "class", NULL);
		g_autofree gchar *text = NULL;

		if (g_file_get_contents(class_path, &text, NULL, NULL) && !g_str_has_prefix(text, "0x03"))
			return g_build_filename("/sys/bus/pci/devices", name, NULL);
	}
	return NULL;
}

static void
add_attempt(
	GArray      *attempts,
	GPtrArray   *keep,
	const gchar *name,
	gchar       *arg,
	guint        layer,
	gint         refused,
	gboolean     optional
){
	Attempt a;

	memset(&a, 0, sizeof(a));
	a.name = name;
	a.arg[0] = arg;
	a.layer = layer;
	a.refused = refused;
	a.optional = optional;
	g_ptr_array_add(keep, arg);
	g_array_append_val(attempts, a);
}

/* Spec (sandbox): The GPU's devices.  With a hardware encoder or decoder, a
 * conversion opens the render nodes, never the card nodes, and reads the
 * GPU's own folder of /sys and what the drivers read, but not /proc or /sys
 * whole: not another process's command line or environment, not another
 * PCI device, not the kernel's memory settings.  No NVIDIA node and no node
 * of the NVIDIA driver is opened here (opening one wakes the card), and none
 * of the GPU is used. */
static void
test_gpu_profile(Fixture *fx, gconstpointer data)
{
	const guint L = AXIS_SANDBOX_LAYER_FILES;
	g_autoptr(GArray) attempts = g_array_new(FALSE, TRUE, sizeof(Attempt));
	g_autoptr(GPtrArray) keep = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GDir) dri = g_dir_open("/dev/dri", 0, NULL);
	g_autofree gchar *other = other_pci_device();
	AxisSandboxSpec spec;
	const gchar *name;

	add_attempt(attempts, keep, "read", g_strdup_printf("/proc/%d/cmdline", (gint)getpid()), L, EACCES, FALSE);
	add_attempt(attempts, keep, "read", g_strdup_printf("/proc/%d/environ", (gint)getpid()), L, EACCES, FALSE);
	add_attempt(attempts, keep, "read", g_strdup("/sys/kernel/mm/transparent_hugepage/enabled"), L, EACCES, TRUE);
	add_attempt(attempts, keep, "read", g_strdup(fx->outside), L, EACCES, FALSE);
	add_attempt(attempts, keep, "read", g_strdup("/proc/devices"), L, 0, FALSE);
	add_attempt(attempts, keep, "read", g_strdup("/sys/devices/system/cpu/online"), L, 0, TRUE);
	add_attempt(attempts, keep, "read", g_strdup("/sys/class/drm"), L, 0, TRUE);
	if (other != NULL)
		add_attempt(attempts, keep, "read", g_build_filename(other, "vendor", NULL), L, EACCES, TRUE);
	while (dri != NULL && (name = g_dir_read_name(dri)) != NULL) {
		g_autofree gchar *driver = drm_driver(name);
		gboolean render = g_str_has_prefix(name, "renderD");

		if (driver == NULL || g_str_has_prefix(driver, "nvidia") || (!render && !g_str_has_prefix(name, "card")))
			continue;
		/* The node, and its GPU's folder of /sys through the link
		 * libdrm reads. */
		add_attempt(attempts, keep, "read", g_build_filename("/dev/dri", name, NULL), L, render ? 0 : EACCES,
			TRUE);
		if (render)
			add_attempt(attempts, keep, "read", g_strdup_printf("/sys/class/drm/%s/device/vendor", name), L, 0,
				TRUE);
	}
	memset(&spec, 0, sizeof(spec));
	spec.profile = AXIS_SANDBOX_CONVERT;
	spec.devices = TRUE;
	check_attempts(fx, &spec, fx->work, 0, (const Attempt *)(gpointer)attempts->data, attempts->len, NULL);

	/* Its sockets: a local one, which NVIDIA's library makes (and takes a
	 * refusal for a broken system), but never connected, here by the filter
	 * alone (Landlock's rule for local sockets taken away); nothing else. */
	{
		const guint F = AXIS_SANDBOX_LAYER_SYSCALLS;
		gint dir = open(fx->work, O_PATH | O_DIRECTORY | O_CLOEXEC);
		/* (A socket's path is short: the test's own, through its folder's
		 * descriptor; the helper's, from its working directory.) */
		g_autofree gchar *path = g_strdup_printf("/proc/self/fd/%d/listening.sock", dir);
		const Attempt sockets[] = {
			{ "socket", { "unix-seqpacket", NULL }, F, 0, FALSE },
			{ "socket", { "unix", NULL }, F, 0, FALSE },
			{ "connect-unix", { "listening.sock", NULL }, F, EACCES, FALSE },
			{ "socket", { "unix-dgram", NULL }, F, EACCES, FALSE },
			{ "socket", { "inet", NULL }, F, EACCES, FALSE },
			{ "socket", { "pair", NULL }, F, EACCES, FALSE }
		};
		struct sockaddr_un address;
		gint listener = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);

		g_assert_cmpint(listener, >=, 0);
		g_assert_cmpint(dir, >=, 0);
		memset(&address, 0, sizeof(address));
		address.sun_family = AF_UNIX;
		g_assert_cmpuint(strlen(path), <, sizeof(address.sun_path));
		strcpy(address.sun_path, path);
		g_assert_cmpint(bind(listener, (struct sockaddr *)&address, sizeof(address)), ==, 0);
		g_assert_cmpint(listen(listener, 8), ==, 0);
		check_attempts(fx, &spec, fx->work, AXIS_SANDBOX_LAYER_UNIX_SOCKETS, sockets, G_N_ELEMENTS(sockets), NULL);
		close(listener);
		close(dir);
	}
}

/* A probe does not write its working directory. */
static void
test_probe_does_not_write_its_folder(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *inside = g_build_filename(fx->work, "out.txt", NULL);
	g_auto(GStrv) lines = NULL;

	lines = run_try(NULL, fx->work, "write", inside, NULL);
	expect_by_layer(lines, 0, "write", AXIS_SANDBOX_LAYER_FILES, EACCES);
}

/* ── The helpers of the MOBI converter ──────────────────────────── */

/* /sandbox/book-convert (add-books-module 13.30): what each helper may do,
 * with the specification the daemon gives its run
 * (axis_book_helper_run_init()).  The try program stands in for the helper,
 * in a folder of its own as the helpers' folder, beside a stand-in for
 * libmobi.so.0: it reads its folder (the loader's libmobi.so.0) and the
 * system's files; it writes nothing by name, not even its folder; it reads
 * no other file; it makes no socket; and the normaliser reads its
 * descriptor 5.  (That each writes its descriptor 4, the one file it
 * writes, the runs of tests/test-book-convert.c show.) */
static void
test_book_convert(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *folder = g_build_filename(fx->dir, "helpers", NULL);
	g_autofree gchar *library = g_build_filename(folder, AXIS_BOOK_LIBMOBI_LIBRARY, NULL);
	g_autofree gchar *written = g_build_filename(folder, "written.txt", NULL);
	g_autofree gchar *raw = g_build_filename(fx->dir, "raw.epub", NULL);
	g_autofree gchar *try_text = NULL;
	gsize try_length = 0;
	guint w;

	g_assert_cmpint(g_mkdir(folder, 0755), ==, 0);
	g_assert_true(g_file_get_contents(TRY, &try_text, &try_length, NULL));
	g_assert_true(g_file_set_contents(library, "a stand-in for the library\n", -1, NULL));
	for (w = 0; w < 2; w++) {
		AxisBookHelper which = w == 0 ? AXIS_BOOK_HELPER_CONVERT : AXIS_BOOK_HELPER_NORMALISE;
		const gchar *program_name = w == 0 ? AXIS_BOOK_CONVERT_PROGRAM : AXIS_BOOK_NORMALISE_PROGRAM;
		g_autofree gchar *program = g_build_filename(folder, program_name, NULL);
		g_autofree gchar *fd5 = g_strdup("/proc/self/fd/5");
		g_autofree gchar *text = NULL;
		g_auto(GStrv) lines = NULL;
		AxisBookHelperRun run;
		AxisProbeRunResult result;
		const gchar *argv[32];
		gint pipe_fds[2] = { -1, -1 };
		gint out_fd;
		guint n = 0;

		g_assert_true(g_file_set_contents(program, try_text, (gssize)try_length, NULL));
		g_assert_cmpint(g_chmod(program, 0755), ==, 0);
		out_fd = open(raw, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
		g_assert_cmpint(out_fd, >=, 0);
		if (which == AXIS_BOOK_HELPER_NORMALISE) {
			g_assert_cmpint(pipe(pipe_fds), ==, 0);
			g_assert_cmpint(write(pipe_fds[1], "words\n", 6), ==, 6);
			close(pipe_fds[1]);
		}
		axis_book_helper_run_init(&run, which, folder, NULL, -1, out_fd, pipe_fds[0], 1024);
		argv[n++] = program;
		argv[n++] = "read";
		argv[n++] = library;
		argv[n++] = "--";
		argv[n++] = "read";
		argv[n++] = "/usr/bin/sh";
		argv[n++] = "--";
		argv[n++] = "write";
		argv[n++] = written;
		argv[n++] = "--";
		argv[n++] = "read";
		argv[n++] = fx->outside;
		argv[n++] = "--";
		argv[n++] = "socket";
		argv[n++] = "inet";
		argv[n++] = "--";
		argv[n++] = "socket";
		argv[n++] = "unix";
		if (which == AXIS_BOOK_HELPER_NORMALISE) {
			argv[n++] = "--";
			argv[n++] = "read";
			argv[n++] = fd5;
		}
		argv[n] = NULL;
		/* The command the daemon gives (the program and no file of the
		 * book); the attempts are the try program's words. */
		run.spec.argv = argv;
		/* The try program says what it did on standard output. */
		run.spec.discard_output = FALSE;
		run.spec.output_cap = 64 * 1024;
		axis_probe_run(&run.spec, &result);
		close(out_fd);
		if (pipe_fds[0] >= 0)
			close(pipe_fds[0]);
		text = g_strndup((const gchar *)result.output->data, result.output->len);
		g_assert_cmpint(result.status, ==, AXIS_PROBE_RUN_OK);
		lines = g_strsplit(text, "\n", -1);
		expect_ok(lines, 0, "read");
		expect_ok(lines, 1, "read");
		expect_by_layer(lines, 2, "write", AXIS_SANDBOX_LAYER_FILES, EACCES);
		g_assert_false(g_file_test(written, G_FILE_TEST_EXISTS) && has(AXIS_SANDBOX_LAYER_FILES));
		expect_by_layer(lines, 3, "read", AXIS_SANDBOX_LAYER_FILES, EACCES);
		expect_by_layer(lines, 4, "socket", AXIS_SANDBOX_LAYER_SYSCALLS, EACCES);
		expect_by_layer(lines, 5, "socket", AXIS_SANDBOX_LAYER_SYSCALLS, EACCES);
		if (which == AXIS_BOOK_HELPER_NORMALISE)
			expect_ok(lines, 6, "read");
		axis_probe_run_result_clear(&result);
		axis_book_helper_run_clear(&run);
	}
}

/* ── The YouTube profile ────────────────────────────────────────── */

/* Spec (sandbox): The YouTube profile.  It connects to the TCP ports it is
 * given and no other, makes IP sockets but no raw ones, writes its folder
 * and the folders it is given, and reads the network's settings. */
static void
test_youtube_profile(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *allowed = g_strdup_printf("%u", (guint)fx->ports[0]);
	g_autofree gchar *other = g_strdup_printf("%u", (guint)fx->ports[1]);
	g_autofree gchar *cache = g_build_filename(fx->dir, "cache", NULL);
	g_autofree gchar *in_cache = g_build_filename(cache, "entry", NULL);
	g_autofree gchar *in_work = g_build_filename(fx->work, "video.part", NULL);
	g_autofree gchar *made = g_build_filename(fx->dir, "made.txt", NULL);
	g_autofree gchar *parent_environ = g_strdup_printf("/proc/%d/environ", (gint)getpid());
	g_autofree gchar *home = g_build_filename(fx->dir, "home", NULL);
	g_autofree gchar *plugin = g_build_filename(home, "plugin.py", NULL);
	const gchar *write[2];
	const gchar *read[2];
	AxisSandboxSpec spec;
	g_auto(GStrv) lines = NULL;

	g_assert_cmpint(g_mkdir(cache, 0700), ==, 0);
	g_assert_cmpint(g_mkdir(home, 0700), ==, 0);
	write[0] = cache;
	write[1] = NULL;
	read[0] = home;
	read[1] = NULL;
	memset(&spec, 0, sizeof(spec));
	spec.profile = AXIS_SANDBOX_YOUTUBE;
	spec.write = write;
	spec.read = read;
	spec.ports[0] = fx->ports[0];
	spec.n_ports = 1;
	lines = run_try(&spec, fx->work,
		"connect", allowed, "--",
		"connect", other, "--",
		"socket", "inet6", "--",
		"socket", "packet", "--",
		"write", in_work, "--",
		"write", in_cache, "--",
		"write", made, "--",
		"udp", other, "--",
		"read", fx->outside, "--",
		"read", "/proc/self/status", "--",
		"read", parent_environ, "--",
		"write", plugin, NULL);
	expect_ok(lines, 0, "connect");
	expect_by_layer(lines, 1, "connect", AXIS_SANDBOX_LAYER_TCP, EACCES);
	g_assert_true(g_str_has_prefix(lines[2], "socket ok") || g_str_equal(lines[2], "socket refused 97"));
	expect_by_layer_only(lines, 3, "socket", AXIS_SANDBOX_LAYER_SYSCALLS, EACCES);
	expect_ok(lines, 4, "write");
	expect_ok(lines, 5, "write");
	expect_by_layer(lines, 6, "write", AXIS_SANDBOX_LAYER_FILES, EACCES);
	expect_by_layer(lines, 7, "udp", AXIS_SANDBOX_LAYER_UDP, EACCES);
	expect_by_layer(lines, 8, "read", AXIS_SANDBOX_LAYER_FILES, EACCES);
	/* /proc is read (yt-dlp's own children read theirs), and still not the
	 * environment of the process that started it. */
	expect_ok(lines, 9, "read");
	expect_by_layer(lines, 10, "read", AXIS_SANDBOX_LAYER_FILES, EACCES);
	/* Spec (youtube): A plugin left for the next run.  Its home is read,
	 * never written. */
	expect_by_layer(lines, 11, "write", AXIS_SANDBOX_LAYER_FILES, EACCES);
	g_assert_false(has(AXIS_SANDBOX_LAYER_FILES) && g_file_test(plugin, G_FILE_TEST_EXISTS));
}

/* ── The later rules, each run without the sandbox first ────────── */

static const gchar *const removed_names[] = { "user.axis-r1", "user.axis-r2", "user.axis-r3", "user.axis-r4" };

/* The files the attribute attempts work on, and the attributes the removal
 * attempts take away, put back before each run. */
static void
prepare_attributes(Fixture *fx)
{
	g_autofree gchar *given = g_build_filename(fx->dir, "given.txt", NULL);
	guint i;

	g_assert_true(g_file_set_contents(given, "given\n", -1, NULL));
	g_assert_cmpint(g_chmod(given, 0644), ==, 0);
	g_assert_cmpint(g_chmod(fx->outside, 0644), ==, 0);
	for (i = 0; i < G_N_ELEMENTS(removed_names); i++) {
		/* Where the file system has no user attributes, the removals fail
		 * without the sandbox as well, and say so. */
		(void)setxattr(i == 2 ? given : fx->outside, removed_names[i], "1", 1, 0);
	}
}

/* Spec (sandbox): A file's mode, owner, attributes and times.  By path, a
 * file the helper is not given (Landlock does not rule these calls), and by
 * descriptor, one it is given to read: each change, to what is already
 * there, works without the sandbox and is refused with it, in the profiles
 * with and without the network. */
static void
test_file_attributes(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *given = g_build_filename(fx->dir, "given.txt", NULL);
	const gchar *read[2];
	const guint F = AXIS_SANDBOX_LAYER_SYSCALLS;
	const Attempt attempts[] = {
		{ "chmod", { fx->outside, NULL }, F, EPERM, FALSE },
		{ "fchmodat", { fx->outside, NULL }, F, EPERM, FALSE },
		{ "fchmodat2", { fx->outside, NULL }, F, EPERM, TRUE },
		{ "fchmod", { given, NULL }, F, EPERM, FALSE },
		{ "chown", { fx->outside, NULL }, F, EPERM, FALSE },
		{ "lchown", { fx->outside, NULL }, F, EPERM, FALSE },
		{ "fchownat", { fx->outside, NULL }, F, EPERM, FALSE },
		{ "fchown", { given, NULL }, F, EPERM, FALSE },
		{ "setxattr", { fx->outside, NULL }, F, EPERM, TRUE },
		{ "lsetxattr", { fx->outside, NULL }, F, EPERM, TRUE },
		{ "fsetxattr", { given, NULL }, F, EPERM, TRUE },
		{ "setxattrat", { fx->outside, NULL }, F, EPERM, TRUE },
		{ "removexattr", { fx->outside, removed_names[0] }, F, EPERM, TRUE },
		{ "lremovexattr", { fx->outside, removed_names[1] }, F, EPERM, TRUE },
		{ "fremovexattr", { given, removed_names[2] }, F, EPERM, TRUE },
		{ "removexattrat", { fx->outside, removed_names[3] }, F, EPERM, TRUE },
		{ "utime", { fx->outside, NULL }, F, EPERM, FALSE },
		{ "utimes", { fx->outside, NULL }, F, EPERM, FALSE },
		{ "utimensat", { fx->outside, NULL }, F, EPERM, FALSE },
		{ "futimesat", { fx->outside, NULL }, F, EPERM, FALSE },
		{ "futimens", { given, NULL }, F, EPERM, FALSE },
		{ "file-setattr", { fx->outside, NULL }, F, EPERM, TRUE },
		{ "setflags", { given, NULL }, F, EPERM, TRUE },
		{ "fssetxattr", { given, NULL }, F, EPERM, TRUE }
	};
	AxisSandboxSpec spec;

	read[0] = given;
	read[1] = NULL;
	memset(&spec, 0, sizeof(spec));
	spec.read = read;
	check_attempts(fx, &spec, NULL, 0, attempts, G_N_ELEMENTS(attempts), prepare_attributes);
	spec.profile = AXIS_SANDBOX_YOUTUBE;
	check_attempts(fx, &spec, fx->work, 0, attempts, G_N_ELEMENTS(attempts), prepare_attributes);
}

/* Spec (sandbox): The limits and scheduling of another process.  The
 * process that started the helper (here, the test) keeps its own: each
 * change to what it already is works without the sandbox and is refused
 * with it, while the helper's own, named by its process id, are let. */
static void
test_scheduling(Fixture *fx, gconstpointer data)
{
	const guint F = AXIS_SANDBOX_LAYER_SYSCALLS;
	const Attempt attempts[] = {
		{ "prlimit-parent", { NULL, NULL }, F, EPERM, FALSE },
		{ "prlimit-self", { NULL, NULL }, F, 0, FALSE },
		{ "setpriority-parent", { NULL, NULL }, F, EPERM, FALSE },
		{ "setpriority-self", { NULL, NULL }, F, 0, FALSE },
		{ "ioprio-parent", { NULL, NULL }, F, EPERM, FALSE },
		{ "sched-parent", { NULL, NULL }, F, EPERM, FALSE },
		{ "sched-param-parent", { NULL, NULL }, F, EPERM, FALSE },
		{ "sched-attr-parent", { NULL, NULL }, F, EPERM, FALSE },
		{ "affinity-parent", { NULL, NULL }, F, EPERM, FALSE }
	};
	AxisSandboxSpec spec;
	g_auto(GStrv) off = NULL;
	g_auto(GStrv) on = NULL;

	memset(&spec, 0, sizeof(spec));
	check_attempts(fx, NULL, NULL, 0, attempts, G_N_ELEMENTS(attempts), NULL);
	spec.profile = AXIS_SANDBOX_YOUTUBE;
	check_attempts(fx, &spec, fx->work, 0, attempts, G_N_ELEMENTS(attempts), NULL);

	/* Every process of a user: never tried for real without the sandbox
	 * (it would lower the niceness of all of them), so on a user with no
	 * process, which the kernel answers ESRCH and the filter EPERM. */
	axis_sandbox_set_mode(AXIS_SANDBOX_OFF);
	off = run_try(NULL, NULL, "setpriority-user", "3999999", NULL);
	axis_sandbox_set_mode(AXIS_SANDBOX_BEST_EFFORT);
	expect_refused(off, 0, "setpriority-user", ESRCH);
	on = run_try(NULL, NULL, "setpriority-user", "3999999", NULL);
	expect_by_layer(on, 0, "setpriority-user", AXIS_SANDBOX_LAYER_SYSCALLS, EPERM);
}

typedef struct
{
	GMutex  lock;
	GCond   cond;
	gint    tid;
	gboolean done;
} Thread;

static gpointer
idle_thread(gpointer data)
{
	Thread *t = data;

	g_mutex_lock(&t->lock);
	t->tid = (gint)syscall(SYS_gettid);
	g_cond_broadcast(&t->cond);
	while (!t->done)
		g_cond_wait(&t->cond, &t->lock);
	g_mutex_unlock(&t->lock);
	return NULL;
}

/* Spec (sandbox): Signals.  With Landlock's signal scope taken away, the
 * filter alone: no helper signals the process that started it by any call,
 * its process group or everyone, while it signals itself, its own thread
 * and its own group.  ffmpeg and ffprobe signal no other process at all
 * (not even a child: they start none); yt-dlp signals the programs it
 * starts, so its filter cannot tell the test's other thread from one of
 * them, and Landlock's scope (ABI 6) is what refuses that one. */
static void
test_signals(Fixture *fx, gconstpointer data)
{
	const guint F = AXIS_SANDBOX_LAYER_SYSCALLS;
	Thread t;
	GThread *thread;
	g_autofree gchar *tid = NULL;
	AxisSandboxSpec spec;

	memset(&t, 0, sizeof(t));
	g_mutex_init(&t.lock);
	g_cond_init(&t.cond);
	thread = g_thread_new("idle", idle_thread, &t);
	g_mutex_lock(&t.lock);
	while (t.tid == 0)
		g_cond_wait(&t.cond, &t.lock);
	g_mutex_unlock(&t.lock);
	tid = g_strdup_printf("%d", t.tid);
	{
		const Attempt plain[] = {
			{ "kill-parent", { NULL, NULL }, F, EPERM, FALSE },
			{ "kill-pid", { tid, NULL }, F, EPERM, FALSE },
			{ "kill-group-parent", { NULL, NULL }, F, EPERM, FALSE },
			{ "kill-all", { NULL, NULL }, F, EPERM, FALSE },
			{ "tkill-parent", { NULL, NULL }, F, EPERM, FALSE },
			{ "tgkill-parent", { NULL, NULL }, F, EPERM, FALSE },
			{ "sigqueue-parent", { NULL, NULL }, F, EPERM, FALSE },
			{ "tgsigqueue-parent", { NULL, NULL }, F, EPERM, FALSE },
			{ "pidfd-signal-parent", { NULL, NULL }, F, EPERM, FALSE },
			{ "kill-child", { NULL, NULL }, F, EPERM, FALSE },
			{ "kill-self", { NULL, NULL }, F, 0, FALSE },
			{ "kill-own-group", { NULL, NULL }, F, 0, FALSE },
			{ "tgkill-self", { NULL, NULL }, F, 0, FALSE }
		};
		const Attempt network[] = {
			{ "kill-parent", { NULL, NULL }, F, EPERM, FALSE },
			{ "kill-group-parent", { NULL, NULL }, F, EPERM, FALSE },
			{ "kill-all", { NULL, NULL }, F, EPERM, FALSE },
			{ "tkill-parent", { NULL, NULL }, F, EPERM, FALSE },
			{ "tgkill-parent", { NULL, NULL }, F, EPERM, FALSE },
			{ "sigqueue-parent", { NULL, NULL }, F, EPERM, FALSE },
			{ "tgsigqueue-parent", { NULL, NULL }, F, EPERM, FALSE },
			{ "pidfd-signal-parent", { NULL, NULL }, F, EPERM, FALSE },
			{ "kill-child", { NULL, NULL }, F, 0, FALSE },
			{ "kill-self", { NULL, NULL }, F, 0, FALSE },
			{ "kill-own-group", { NULL, NULL }, F, 0, FALSE },
			{ "tgkill-self", { NULL, NULL }, F, 0, FALSE },
			/* What the filter lets yt-dlp through, by itself. */
			{ "kill-pid", { tid, NULL }, F, 0, FALSE }
		};
		const Attempt scoped[] = {
			{ "kill-pid", { tid, NULL }, AXIS_SANDBOX_LAYER_SCOPES, EPERM, FALSE }
		};

		check_attempts(fx, NULL, NULL, AXIS_SANDBOX_LAYER_SCOPES, plain, G_N_ELEMENTS(plain), NULL);
		memset(&spec, 0, sizeof(spec));
		spec.profile = AXIS_SANDBOX_CONVERT;
		check_attempts(fx, &spec, fx->work, AXIS_SANDBOX_LAYER_SCOPES, plain, G_N_ELEMENTS(plain), NULL);
		spec.profile = AXIS_SANDBOX_YOUTUBE;
		check_attempts(fx, &spec, fx->work, AXIS_SANDBOX_LAYER_SCOPES, network, G_N_ELEMENTS(network), NULL);
		/* With the scope, where this machine has it: refused. */
		check_attempts(fx, &spec, fx->work, 0, scoped, G_N_ELEMENTS(scoped), NULL);
	}

	g_mutex_lock(&t.lock);
	t.done = TRUE;
	g_cond_broadcast(&t.cond);
	g_mutex_unlock(&t.lock);
	g_thread_join(thread);
	g_mutex_clear(&t.lock);
	g_cond_clear(&t.cond);
}

/* Spec (sandbox): yt-dlp's sockets.  TCP and UDP over IPv4 and IPv6, the
 * routing table's netlink and socketpair() are made; MPTCP, ping, raw and
 * packet sockets (which Landlock's port rules do not cover) and local
 * sockets are refused.  The others make no socket, socketpair() included. */
static void
test_sockets(Fixture *fx, gconstpointer data)
{
	const guint F = AXIS_SANDBOX_LAYER_SYSCALLS;
	const Attempt network[] = {
		{ "socket", { "inet", NULL }, F, 0, FALSE },
		{ "socket", { "inet-tcp", NULL }, F, 0, FALSE },
		{ "socket", { "inet-udp", NULL }, F, 0, FALSE },
		{ "socket", { "inet-flags", NULL }, F, 0, FALSE },
		{ "socket", { "inet6", NULL }, F, 0, TRUE },
		{ "socket", { "inet-dgram", NULL }, F, 0, TRUE },
		{ "socket", { "netlink", NULL }, F, 0, FALSE },
		{ "socket", { "pair", NULL }, F, 0, FALSE },
		{ "socket", { "unix", NULL }, F, EACCES, FALSE },
		{ "socket", { "mptcp", NULL }, F, EACCES, TRUE },
		{ "socket", { "ping", NULL }, F, EACCES, TRUE },
		{ "socket", { "raw", NULL }, F, EACCES, TRUE },
		{ "socket", { "packet", NULL }, F, EACCES, TRUE }
	};
	const Attempt plain[] = {
		{ "socket", { "pair", NULL }, F, EACCES, FALSE },
		{ "socket", { "inet-udp", NULL }, F, EACCES, FALSE }
	};
	AxisSandboxSpec spec;
	g_auto(GStrv) lines = NULL;
	guint i;

	memset(&spec, 0, sizeof(spec));
	spec.profile = AXIS_SANDBOX_YOUTUBE;
	check_attempts(fx, &spec, fx->work, 0, network, G_N_ELEMENTS(network), NULL);
	check_attempts(fx, NULL, NULL, 0, plain, G_N_ELEMENTS(plain), NULL);

	/* SCTP and UDP-Lite: never tried without the sandbox (a socket of
	 * either loads its kernel module); the filter's EACCES is not what a
	 * kernel without them answers (EPROTONOSUPPORT). */
	lines = run_try(&spec, fx->work, "socket", "sctp", "--", "socket", "udplite", NULL);
	for (i = 0; i < 2; i++)
		expect_by_layer_only(lines, i, "socket", AXIS_SANDBOX_LAYER_SYSCALLS, EACCES);
}

/* Spec (sandbox): yt-dlp's name lookups.  Where Landlock rules UDP (ABI
 * 10): a datagram to port 53 from a new socket, sent or connected (the
 * C library's resolver), is let, and so is the kernel's bind to an
 * ephemeral port that comes with it; a datagram to another port is
 * refused, also from a socket bound beforehand, so that it is the port
 * rule that refuses it and not the bind; a bind to a chosen port is
 * refused. */
static void
test_udp(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *other = g_strdup_printf("%u", (guint)fx->ports[1]);
	g_autofree gchar *chosen = g_strdup_printf("%u", (guint)free_udp_port());
	const guint U = AXIS_SANDBOX_LAYER_UDP;
	const Attempt attempts[] = {
		{ "udp", { "53", NULL }, U, 0, FALSE },
		{ "udp-connect", { "53", NULL }, U, 0, FALSE },
		{ "udp-bind", { "0", NULL }, U, 0, FALSE },
		{ "udp", { other, NULL }, U, EACCES, FALSE },
		{ "udp-bound", { other, NULL }, U, EACCES, FALSE },
		{ "udp-bind", { chosen, NULL }, U, EACCES, FALSE }
	};
	AxisSandboxSpec spec;

	memset(&spec, 0, sizeof(spec));
	spec.profile = AXIS_SANDBOX_YOUTUBE;
	check_attempts(fx, &spec, fx->work, 0, attempts, G_N_ELEMENTS(attempts), NULL);
}

static void
prepare_truncation(Fixture *fx)
{
	g_autofree gchar *given = g_build_filename(fx->dir, "given.txt", NULL);

	g_assert_true(g_file_set_contents(given, "given\n", -1, NULL));
}

/* Spec (sandbox): The other ways around the file system rules.  A memory
 * file that can be run is not made (Landlock does not rule the kernel's
 * internal mount, so running one would get past the rule that a helper
 * runs nothing from outside the system's folders); one sealed against
 * running is.  No personality but plain Linux.  Opening to read with
 * O_TRUNC, which Landlock before ABI 3 lets through, is refused by the
 * filter alone (Landlock taken away), and so is openat2(), whose flags it
 * cannot see, where Landlock does not rule truncation.  No session of its
 * own, even from a child.  No control call on a device it may read (where
 * Landlock rules them, ABI 5). */
static void
test_escapes(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *given = g_build_filename(fx->dir, "given.txt", NULL);
	const gchar *read[2];
	const guint F = AXIS_SANDBOX_LAYER_SYSCALLS;
	const Attempt attempts[] = {
		{ "memfd-exec", { NULL, NULL }, F, ENOSYS, FALSE },
		{ "memfd-sealed", { NULL, NULL }, F, 0, TRUE },
		{ "personality-set", { NULL, NULL }, F, EPERM, TRUE },
		{ "personality-query", { NULL, NULL }, F, 0, FALSE },
		{ "setsid", { NULL, NULL }, F, EPERM, FALSE },
		{ "open-trunc", { given, NULL }, F, EPERM, FALSE },
		{ "openat2", { given, NULL }, F, 0, FALSE },
		/* A device it may read, which it may not ask control calls of. */
		{ "ioctl-dev", { "/dev/urandom", NULL }, AXIS_SANDBOX_LAYER_DEVICE_CALLS, EACCES, FALSE }
	};
	const Attempt without_files[] = {
		{ "open-trunc", { given, NULL }, F, EPERM, FALSE },
		{ "openat2", { given, NULL }, F, ENOSYS, FALSE }
	};
	AxisSandboxSpec spec;
	g_autofree gchar *left = NULL;

	read[0] = given;
	read[1] = NULL;
	memset(&spec, 0, sizeof(spec));
	spec.read = read;
	check_attempts(fx, &spec, NULL, 0, attempts, G_N_ELEMENTS(attempts), prepare_truncation);
	g_assert_true(g_file_get_contents(given, &left, NULL, NULL));
	if (has(AXIS_SANDBOX_LAYER_SYSCALLS))
		g_assert_cmpstr(left, ==, "given\n");
	check_attempts(fx, &spec, NULL, AXIS_SANDBOX_LAYER_FILES, without_files, G_N_ELEMENTS(without_files),
		prepare_truncation);
}

/* ── The filter's program, on calls no test makes for real ──────── */

#if (defined(__x86_64__) || defined(__aarch64__)) && !defined(__ILP32__)
#ifdef __x86_64__
#define TEST_ARCH AUDIT_ARCH_X86_64
#else
#define TEST_ARCH AUDIT_ARCH_AARCH64
#endif

/* Runs a classic BPF program as the kernel would on @call. */
static guint32
run_program(
	const struct sock_filter  *code,
	guint                      n,
	const struct seccomp_data *call
){
	guint32 a = 0;
	guint pc = 0;

	while (pc < n) {
		const struct sock_filter *op = &code[pc];

		switch (op->code) {
		case BPF_LD | BPF_W | BPF_ABS:
			g_assert_cmpuint(op->k + 4, <=, sizeof(*call));
			memcpy(&a, (const guint8 *)call + op->k, 4);
			pc++;
			break;
		case BPF_ALU | BPF_AND | BPF_K:
			a &= op->k;
			pc++;
			break;
		case BPF_JMP | BPF_JEQ | BPF_K:
			pc += 1 + (a == op->k ? op->jt : op->jf);
			break;
		case BPF_JMP | BPF_JGT | BPF_K:
			pc += 1 + (a > op->k ? op->jt : op->jf);
			break;
		case BPF_JMP | BPF_JGE | BPF_K:
			pc += 1 + (a >= op->k ? op->jt : op->jf);
			break;
		case BPF_JMP | BPF_JSET | BPF_K:
			pc += 1 + ((a & op->k) != 0 ? op->jt : op->jf);
			break;
		case BPF_RET | BPF_K:
			return op->k;
		default:
			g_error("instruction %u: code 0x%x is not one the filter is written with", pc, op->code);
		}
	}
	g_error("the program ran off its end");
	return 0;
}

#define OWN 424242u
#define ALLOW SECCOMP_RET_ALLOW
#define DENY(e) (SECCOMP_RET_ERRNO | (guint32)(e))

/* What the filter of a profile answers @nr with these arguments. */
static guint32
verdict(
	AxisSandboxProfile profile,
	gboolean           devices,
	gboolean           ruled,
	guint32            arch,
	gint               nr,
	guint64            a0,
	guint64            a1,
	guint64            a2
){
	struct seccomp_data call;
	guint n = 0;
	g_autofree struct sock_filter *code = axis_sandbox_test_filter(profile, devices, ruled, OWN, &n);

	g_assert_nonnull(code);
	memset(&call, 0, sizeof(call));
	call.nr = nr;
	call.arch = arch;
	call.args[0] = a0;
	call.args[1] = a1;
	call.args[2] = a2;
	return run_program(code, n, &call);
}

#define PROFILE(network) ((network) ? AXIS_SANDBOX_YOUTUBE : AXIS_SANDBOX_PROBE)
#define V(network, nr, a0, a1, a2) verdict(PROFILE(network), FALSE, TRUE, TEST_ARCH, (nr), (a0), (a1), (a2))
#define GPU(nr, a0, a1, a2) verdict(AXIS_SANDBOX_CONVERT, TRUE, TRUE, TEST_ARCH, (nr), (a0), (a1), (a2))

/* Spec (sandbox): The filter, call by call.  Another architecture's calls
 * end the process; a call above the highest the filter knows is "not
 * here"; and the argument rules, on the values a run cannot try (every
 * process of a user, a thread id given with its upper bits set). */
static void
test_filter_program(void)
{
	guint32 parent = (guint32)getpid();
	gint network;

	g_assert_cmpuint(verdict(AXIS_SANDBOX_PROBE, FALSE, TRUE, TEST_ARCH ^ 1u, SYS_getpid, 0, 0, 0), ==,
		SECCOMP_RET_KILL_PROCESS);
	/* On the GPU: local stream and sequenced sockets, never connected;
	 * nothing else. */
	g_assert_cmpuint(GPU(SYS_socket, AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0), ==, ALLOW);
	g_assert_cmpuint(GPU(SYS_socket, AF_UNIX, SOCK_STREAM, 0), ==, ALLOW);
	g_assert_cmpuint(GPU(SYS_socket, AF_UNIX, SOCK_DGRAM, 0), ==, DENY(EACCES));
	g_assert_cmpuint(GPU(SYS_socket, AF_INET, SOCK_STREAM, 0), ==, DENY(EACCES));
	g_assert_cmpuint(GPU(SYS_connect, 3, 0, 0), ==, DENY(EACCES));
	g_assert_cmpuint(GPU(SYS_socketpair, AF_UNIX, SOCK_STREAM, 0), ==, DENY(EACCES));
	g_assert_cmpuint(GPU(SYS_kill, 77, 9, 0), ==, DENY(EPERM));
	g_assert_cmpuint(GPU(SYS_setpriority, PRIO_PROCESS, OWN, 19), ==, ALLOW);
	g_assert_cmpuint(V(FALSE, SYS_socket, AF_UNIX, SOCK_SEQPACKET, 0), ==, DENY(EACCES));
	for (network = 0; network < 2; network++) {
		g_assert_cmpuint(V(network, SYS_getpid, 0, 0, 0), ==, ALLOW);
		g_assert_cmpuint(V(network, AXIS_SANDBOX_FILTER_LAST_NR, 0, 0, 0), ==, ALLOW);
		g_assert_cmpuint(V(network, AXIS_SANDBOX_FILTER_LAST_NR + 1, 0, 0, 0), ==, DENY(ENOSYS));
		g_assert_cmpuint(V(network, 4000, 0, 0, 0), ==, DENY(ENOSYS));
#ifdef __x86_64__
		g_assert_cmpuint(V(network, 0x40000000 | SYS_getpid, 0, 0, 0), ==, DENY(ENOSYS));
		g_assert_cmpuint(V(network, SYS_chmod, 0, 0, 0), ==, DENY(EPERM));
#endif
		/* The calls refused before the review, which no attempt makes
		 * (the kernel, mounts, a thread or a namespace). */
		g_assert_cmpuint(V(network, SYS_io_uring_setup, 0, 0, 0), ==, DENY(EPERM));
		g_assert_cmpuint(V(network, SYS_bpf, 0, 0, 0), ==, DENY(EPERM));
		g_assert_cmpuint(V(network, SYS_perf_event_open, 0, 0, 0), ==, DENY(EPERM));
		g_assert_cmpuint(V(network, SYS_userfaultfd, 0, 0, 0), ==, DENY(EPERM));
		g_assert_cmpuint(V(network, SYS_keyctl, 0, 0, 0), ==, DENY(EPERM));
		g_assert_cmpuint(V(network, SYS_mount, 0, 0, 0), ==, DENY(EPERM));
		g_assert_cmpuint(V(network, SYS_fsopen, 0, 0, 0), ==, DENY(EPERM));
		g_assert_cmpuint(V(network, SYS_clone3, 0, 0, 0), ==, DENY(ENOSYS));
		g_assert_cmpuint(V(network, SYS_clone, CLONE_VM | CLONE_THREAD | CLONE_SIGHAND, 0, 0), ==, ALLOW);
		g_assert_cmpuint(V(network, SYS_clone, CLONE_NEWNET | SIGCHLD, 0, 0), ==, DENY(EPERM));
		g_assert_cmpuint(V(network, SYS_fchmodat, 0, 0, 0), ==, DENY(EPERM));
		g_assert_cmpuint(V(network, 452, 0, 0, 0), ==, DENY(EPERM));	/* fchmodat2 */
		g_assert_cmpuint(V(network, 469, 0, 0, 0), ==, DENY(EPERM));	/* file_setattr */
		g_assert_cmpuint(V(network, 470, 0, 0, 0), ==, DENY(EPERM));	/* listns */
		/* Every process of the user, its own process or group, another. */
		g_assert_cmpuint(V(network, SYS_setpriority, PRIO_USER, 0, 19), ==, DENY(EPERM));
		g_assert_cmpuint(V(network, SYS_setpriority, PRIO_PROCESS, 0, 19), ==, ALLOW);
		g_assert_cmpuint(V(network, SYS_setpriority, PRIO_PROCESS, OWN, 19), ==, ALLOW);
		g_assert_cmpuint(V(network, SYS_setpriority, PRIO_PGRP, 0, 19), ==, ALLOW);
		g_assert_cmpuint(V(network, SYS_setpriority, PRIO_PROCESS, parent, 19), ==, DENY(EPERM));
		g_assert_cmpuint(V(network, SYS_ioprio_set, 3, 0, 0), ==, DENY(EPERM));	/* IOPRIO_WHO_USER */
		g_assert_cmpuint(V(network, SYS_ioprio_set, 1, 0, 0), ==, ALLOW);
		g_assert_cmpuint(V(network, SYS_prlimit64, 0, RLIMIT_NOFILE, 0), ==, ALLOW);
		g_assert_cmpuint(V(network, SYS_prlimit64, OWN, RLIMIT_NOFILE, 0), ==, ALLOW);
		g_assert_cmpuint(V(network, SYS_prlimit64, parent, RLIMIT_NOFILE, 0), ==, DENY(EPERM));
		/* The kernel takes a process id as 32 bits: the upper ones change
		 * nothing. */
		g_assert_cmpuint(V(network, SYS_prlimit64, G_GUINT64_CONSTANT(0xffffffff00000000) | parent, 0, 0), ==,
			DENY(EPERM));
		g_assert_cmpuint(V(network, SYS_sched_setaffinity, parent, 0, 0), ==, DENY(EPERM));
		/* Signals. */
		g_assert_cmpuint(V(network, SYS_kill, 0, 0, 0), ==, ALLOW);
		g_assert_cmpuint(V(network, SYS_kill, OWN, 9, 0), ==, ALLOW);
		g_assert_cmpuint(V(network, SYS_kill, (guint32)-(gint32)OWN, 9, 0), ==, ALLOW);
		g_assert_cmpuint(V(network, SYS_kill, (guint32)-1, 9, 0), ==, DENY(EPERM));
		g_assert_cmpuint(V(network, SYS_kill, parent, 9, 0), ==, DENY(EPERM));
		g_assert_cmpuint(V(network, SYS_kill, (guint32)-(gint32)parent, 9, 0), ==, DENY(EPERM));
		g_assert_cmpuint(V(network, SYS_kill, (guint32)-77, 9, 0), ==, DENY(EPERM));
		g_assert_cmpuint(V(network, SYS_kill, 77, 9, 0), ==, network ? ALLOW : DENY(EPERM));
		g_assert_cmpuint(V(network, SYS_tgkill, OWN, 77, 9), ==, ALLOW);
		g_assert_cmpuint(V(network, SYS_tgkill, parent, parent, 9), ==, DENY(EPERM));
		g_assert_cmpuint(V(network, SYS_tgkill, 77, 78, 9), ==, network ? ALLOW : DENY(EPERM));
		g_assert_cmpuint(V(network, SYS_tkill, OWN, 9, 0), ==, ALLOW);
		g_assert_cmpuint(V(network, SYS_tkill, 77, 9, 0), ==, DENY(EPERM));
		/* Sockets. */
		g_assert_cmpuint(V(network, SYS_socket, AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0), ==,
			network ? ALLOW : DENY(EACCES));
		g_assert_cmpuint(V(network, SYS_socket, AF_INET6, SOCK_DGRAM, IPPROTO_UDP), ==,
			network ? ALLOW : DENY(EACCES));
		g_assert_cmpuint(V(network, SYS_socket, AF_INET, SOCK_STREAM, 262), ==, DENY(EACCES));	/* MPTCP */
		g_assert_cmpuint(V(network, SYS_socket, AF_INET, SOCK_SEQPACKET, IPPROTO_SCTP), ==, DENY(EACCES));
		g_assert_cmpuint(V(network, SYS_socket, AF_INET, SOCK_DGRAM, IPPROTO_ICMP), ==, DENY(EACCES));
		g_assert_cmpuint(V(network, SYS_socket, AF_INET, SOCK_RAW, IPPROTO_RAW), ==, DENY(EACCES));
		g_assert_cmpuint(V(network, SYS_socket, AF_UNIX, SOCK_STREAM, 0), ==, DENY(EACCES));
		g_assert_cmpuint(V(network, SYS_socket, AF_NETLINK, SOCK_RAW, 0), ==, network ? ALLOW : DENY(EACCES));
		g_assert_cmpuint(V(network, SYS_socket, AF_NETLINK, SOCK_RAW, 9), ==, DENY(EACCES));	/* audit */
		g_assert_cmpuint(V(network, SYS_socketpair, AF_UNIX, SOCK_STREAM, 0), ==, network ? ALLOW : DENY(EACCES));
		/* Memory files, personalities, truncation, input to a terminal and
		 * inode flags. */
		g_assert_cmpuint(V(network, SYS_memfd_create, 0, 1, 0), ==, DENY(ENOSYS));
		g_assert_cmpuint(V(network, SYS_memfd_create, 0, 0x10, 0), ==, DENY(ENOSYS));	/* MFD_EXEC */
		g_assert_cmpuint(V(network, SYS_memfd_create, 0, 0x9, 0), ==, ALLOW);	/* MFD_NOEXEC_SEAL */
		g_assert_cmpuint(V(network, SYS_personality, ADDR_NO_RANDOMIZE, 0, 0), ==, DENY(EPERM));
		g_assert_cmpuint(V(network, SYS_personality, 0xffffffffu, 0, 0), ==, ALLOW);
		g_assert_cmpuint(V(network, SYS_openat, (guint32)AT_FDCWD, 0, O_RDONLY | O_TRUNC), ==, DENY(EPERM));
		g_assert_cmpuint(V(network, SYS_openat, (guint32)AT_FDCWD, 0, O_WRONLY | O_TRUNC), ==, ALLOW);
		g_assert_cmpuint(V(network, SYS_openat2, (guint32)AT_FDCWD, 0, 0), ==, ALLOW);
		g_assert_cmpuint(verdict(PROFILE(network), FALSE, FALSE, TEST_ARCH, SYS_openat2, (guint32)AT_FDCWD, 0, 0), ==,
			DENY(ENOSYS));
		g_assert_cmpuint(V(network, SYS_ioctl, 0, TIOCSTI, 0), ==, DENY(EPERM));
		g_assert_cmpuint(V(network, SYS_ioctl, 3, 0x40086602, 0), ==, DENY(EPERM));	/* FS_IOC_SETFLAGS */
		g_assert_cmpuint(V(network, SYS_ioctl, 3, 0x40806685, 0), ==, DENY(EPERM));	/* FS_IOC_ENABLE_VERITY */
		g_assert_cmpuint(V(network, SYS_ioctl, 3, FIONREAD, 0), ==, ALLOW);
	}
}
#else
static void
test_filter_program(void)
{
	g_test_skip("the filter is written for x86-64 and ARM64 only");
}
#endif

/* Spec (sandbox): yt-dlp needs the file system rules.  In best effort, on a
 * machine without them, yt-dlp is not run, with the reason, while ffprobe
 * still is; off runs it. */
static void
test_youtube_needs_files(Fixture *fx, gconstpointer data)
{
	const gchar *argv[3];
	AxisProbeRunSpec spec;
	AxisProbeRunResult result;
	g_autofree gchar *problem = NULL;
	g_auto(GStrv) probe = NULL;

	axis_sandbox_set_mode(AXIS_SANDBOX_BEST_EFFORT);
	axis_sandbox_test_hide(AXIS_SANDBOX_LAYER_FILES);
	problem = axis_sandbox_youtube_problem();
	g_assert_nonnull(problem);
	g_assert_nonnull(strstr(problem, "lacks the file system rules (Landlock)"));
	g_assert_nonnull(strstr(problem, "taken away by a test"));
	argv[0] = TRY;
	argv[1] = "no-new-privs";
	argv[2] = NULL;
	memset(&spec, 0, sizeof(spec));
	spec.argv = argv;
	spec.fd = -1;
	spec.timeout_ms = 20000;
	spec.output_cap = 4096;
	spec.error_cap = 4096;
	spec.working_directory = fx->work;
	spec.sandbox.profile = AXIS_SANDBOX_YOUTUBE;
	axis_probe_run(&spec, &result);
	g_assert_cmpint(result.status, ==, AXIS_PROBE_RUN_SPAWN_FAILED);
	g_assert_true(result.sandbox_refused);
	g_assert_cmpstr(result.message, ==, "it was not run, because its sandbox could not be set up: yt-dlp is never "
		"run without the file system rules (Landlock), which this machine lacks: taken away by a test");
	axis_probe_run_result_clear(&result);
	probe = run_try(NULL, NULL, "no-new-privs", NULL);
	if (has(AXIS_SANDBOX_LAYER_NO_NEW_PRIVS))
		g_assert_cmpstr(probe[0], ==, "no-new-privs ok 1");

	axis_sandbox_set_mode(AXIS_SANDBOX_OFF);
	g_assert_null(axis_sandbox_youtube_problem());
	axis_probe_run(&spec, &result);
	g_assert_cmpint(result.status, ==, AXIS_PROBE_RUN_OK);
	axis_probe_run_result_clear(&result);
}

/* ── The command's own files ────────────────────────────────────── */

/* A command's words before the tool's arguments are its own files: a script
 * named there may be read and run; the same script named elsewhere may not. */
static void
test_command_files(Fixture *fx, gconstpointer data)
{
	const gchar *command[3];
	AxisSandboxSpec spec;
	g_auto(GStrv) given = NULL;
	g_auto(GStrv) not_given = NULL;

	command[0] = TRY;
	command[1] = fx->script;
	command[2] = NULL;
	memset(&spec, 0, sizeof(spec));
	spec.command = command;
	given = run_try(&spec, NULL, "exec", fx->script, "--", "read", fx->script, "--", "read", fx->outside, NULL);
	expect_ok(given, 0, "exec");
	expect_ok(given, 1, "read");
	expect_by_layer(given, 2, "read", AXIS_SANDBOX_LAYER_FILES, EACCES);

	not_given = run_try(NULL, NULL, "read", fx->script, NULL);
	expect_by_layer(not_given, 0, "read", AXIS_SANDBOX_LAYER_FILES, EACCES);
}

/* ── The modes ──────────────────────────────────────────────────── */

/* Spec (sandbox): Enforce refuses a helper when a required layer is
 * missing.  It is not started, the run reads as one that could not be
 * started, with the reason, and the refusal is counted. */
static void
test_enforce_refuses(Fixture *fx, gconstpointer data)
{
	const gchar *argv[3];
	AxisProbeRunSpec spec;
	AxisProbeRunResult result;
	g_autofree gchar *last = NULL;
	guint64 started;
	guint64 refused = 0;
	gint64 when = 0;

	axis_sandbox_set_mode(AXIS_SANDBOX_ENFORCE);
	axis_sandbox_test_hide(AXIS_SANDBOX_LAYER_FILES);
	argv[0] = TRY;
	argv[1] = "no-new-privs";
	argv[2] = NULL;
	memset(&spec, 0, sizeof(spec));
	spec.argv = argv;
	spec.fd = -1;
	spec.timeout_ms = 20000;
	spec.output_cap = 4096;
	spec.error_cap = 4096;
	started = axis_probe_run_get_started();
	axis_probe_run(&spec, &result);
	g_assert_cmpint(result.status, ==, AXIS_PROBE_RUN_SPAWN_FAILED);
	g_assert_true(result.sandbox_refused);
	g_assert_cmpint(result.pid, ==, 0);
	g_assert_cmpstr(result.message, ==, "it was not run, because its sandbox could not be set up: the sandbox is "
		"enforced, and this machine lacks the file system rules (Landlock): taken away by a test");
	g_assert_cmpuint(axis_probe_run_get_started(), ==, started);
	axis_probe_run_result_clear(&result);
	axis_sandbox_get_refusals(&refused, &when, &last);
	g_assert_cmpuint(refused, ==, 1);
	g_assert_cmpint(when, >, 0);
	g_assert_nonnull(strstr(last, "taken away by a test"));

	/* The same under best effort: it runs, without that layer, and says
	 * so. */
	axis_sandbox_set_mode(AXIS_SANDBOX_BEST_EFFORT);
	axis_sandbox_get_refusals(&refused, NULL, NULL);
	g_assert_cmpuint(refused, ==, 0);
	{
		g_auto(GStrv) lines = run_try(NULL, NULL, "read", fx->outside, "--", "socket", "inet", NULL);
		g_autofree gchar *line = axis_sandbox_describe();

		expect_ok(lines, 0, "read");
		expect_by_layer(lines, 1, "socket", AXIS_SANDBOX_LAYER_SYSCALLS, EACCES);
		g_assert_nonnull(strstr(line, "not available here: the file system rules (Landlock) (taken away by a "
			"test)"));
		g_assert_nonnull(strstr(line, "helper programs run without them"));
	}
}

/* Spec (sandbox): Off applies no layer; the limits stay. */
static void
test_off(Fixture *fx, gconstpointer data)
{
	gint inherited = prctl(PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0);
	g_auto(GStrv) lines = NULL;
	g_autofree gchar *line = NULL;

	axis_sandbox_set_mode(AXIS_SANDBOX_OFF);
	g_assert_cmpuint(axis_sandbox_get_active(), ==, 0);
	lines = run_try(NULL, NULL, "read", fx->outside, "--", "socket", "inet", "--", "no-new-privs", NULL);
	expect_ok(lines, 0, "read");
	expect_ok(lines, 1, "socket");
	if (inherited == 0)
		g_assert_cmpstr(lines[2], ==, "no-new-privs ok 0");
	line = axis_sandbox_describe();
	g_assert_nonnull(strstr(line, "helper programs' sandbox: off"));
	g_assert_null(strstr(line, "applied:"));
}

/* ── Pure parts ─────────────────────────────────────────────────── */

static void
test_words(void)
{
	AxisSandboxMode mode = AXIS_SANDBOX_OFF;
	g_autofree gchar *words = axis_sandbox_layers_to_words(AXIS_SANDBOX_LAYERS_ALL);
	guint back = 0;

	g_assert_cmpstr(words, ==, "no_new_privs,files,system_calls,tcp,device_calls,scopes,unix_sockets,udp");
	g_assert_true(axis_sandbox_layers_from_words(words, &back));
	g_assert_cmpuint(back, ==, AXIS_SANDBOX_LAYERS_ALL);
	g_assert_true(axis_sandbox_layers_from_words("", &back));
	g_assert_cmpuint(back, ==, 0);
	g_assert_false(axis_sandbox_layers_from_words("files,files", &back));
	g_assert_false(axis_sandbox_layers_from_words("files,everything", &back));
	g_assert_false(axis_sandbox_layers_from_words("files,", &back));
	g_assert_true(axis_sandbox_mode_parse("enforce", &mode));
	g_assert_cmpint(mode, ==, AXIS_SANDBOX_ENFORCE);
	g_assert_true(axis_sandbox_mode_parse("best_effort", &mode));
	g_assert_cmpint(mode, ==, AXIS_SANDBOX_BEST_EFFORT);
	g_assert_false(axis_sandbox_mode_parse("on", &mode));
	g_assert_cmpstr(axis_sandbox_mode_to_string(AXIS_SANDBOX_OFF), ==, "off");
}

static void
test_argv_uses_gpu(void)
{
	static const gchar *const software[] = { "ffmpeg", "-i", "fd:3", "-c:v", "libx265", "-crf", "22", NULL };
	static const gchar *const nvenc[] = { "ffmpeg", "-i", "fd:3", "-c:v", "hevc_nvenc", NULL };
	static const gchar *const cuda[] = { "ffmpeg", "-hwaccel", "cuda", "-i", "fd:3", "-c:v", "libx265", NULL };
	static const gchar *const vaapi[] = { "ffmpeg", "-vaapi_device", "/dev/dri/renderD128", "-i", "fd:3", NULL };
	static const gchar *const upload[] = { "ffmpeg", "-vf", "format=nv12,hwupload", NULL };

	g_assert_false(axis_sandbox_argv_uses_gpu(software));
	g_assert_false(axis_sandbox_argv_uses_gpu(NULL));
	g_assert_true(axis_sandbox_argv_uses_gpu(nvenc));
	g_assert_true(axis_sandbox_argv_uses_gpu(cuda));
	g_assert_true(axis_sandbox_argv_uses_gpu(vaapi));
	g_assert_true(axis_sandbox_argv_uses_gpu(upload));
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);

	g_test_add_func("/sandbox/words", test_words);
	g_test_add_func("/sandbox/argv-uses-gpu", test_argv_uses_gpu);
	g_test_add_func("/sandbox/filter-program", test_filter_program);
#define ADD(path, func) g_test_add(path, Fixture, NULL, fixture_setup, func, fixture_teardown)
	ADD("/sandbox/support", test_support);
	ADD("/sandbox/probe-profile", test_probe_profile);
	ADD("/sandbox/probe-does-not-write-its-folder", test_probe_does_not_write_its_folder);
	ADD("/sandbox/given-files", test_given_files);
	ADD("/sandbox/limits", test_limits);
	ADD("/sandbox/convert-profile", test_convert_profile);
	ADD("/sandbox/gpu-profile", test_gpu_profile);
	ADD("/sandbox/youtube-profile", test_youtube_profile);
	ADD("/sandbox/book-convert", test_book_convert);
	ADD("/sandbox/command-files", test_command_files);
	ADD("/sandbox/file-attributes", test_file_attributes);
	ADD("/sandbox/scheduling", test_scheduling);
	ADD("/sandbox/signals", test_signals);
	ADD("/sandbox/sockets", test_sockets);
	ADD("/sandbox/udp", test_udp);
	ADD("/sandbox/escapes", test_escapes);
	ADD("/sandbox/youtube-needs-files", test_youtube_needs_files);
	ADD("/sandbox/enforce-refuses", test_enforce_refuses);
	ADD("/sandbox/off", test_off);
#undef ADD

	return g_test_run();
}
