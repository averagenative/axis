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
 * sandbox must not claim what it lacks); each such case says so.  No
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
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "axis-test-storage.h"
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
 * none); returns its lines.  It must have run.
 */
static gchar **
run_try_words(
	const AxisSandboxSpec *spec,
	const gchar           *work,
	guint64                memory_limit,
	guint64                file_size_limit,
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
	run.fd = -1;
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
	expect_by_layer_only(lines, 11, "setsid", AXIS_SANDBOX_LAYER_SYSCALLS, EPERM);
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
 * processors, and with them it reads /sys and opens /dev/dri. */
static void
test_convert_profile(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *inside = g_build_filename(fx->work, "out.mkv", NULL);
	g_autofree gchar *made = g_build_filename(fx->dir, "made.txt", NULL);
	AxisSandboxSpec spec;
	g_auto(GStrv) plain = NULL;
	g_auto(GStrv) gpu = NULL;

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

	spec.devices = TRUE;
	gpu = run_try(&spec, fx->work,
		"read", "/sys/kernel/mm/transparent_hugepage/enabled", "--",
		"read", fx->outside, "--",
		"socket", "inet", NULL);
	if (g_file_test("/sys/kernel/mm/transparent_hugepage/enabled", G_FILE_TEST_EXISTS))
		expect_ok(gpu, 0, "read");
	expect_by_layer(gpu, 1, "read", AXIS_SANDBOX_LAYER_FILES, EACCES);
	expect_by_layer(gpu, 2, "socket", AXIS_SANDBOX_LAYER_SYSCALLS, EACCES);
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
#define ADD(path, func) g_test_add(path, Fixture, NULL, fixture_setup, func, fixture_teardown)
	ADD("/sandbox/support", test_support);
	ADD("/sandbox/probe-profile", test_probe_profile);
	ADD("/sandbox/probe-does-not-write-its-folder", test_probe_does_not_write_its_folder);
	ADD("/sandbox/limits", test_limits);
	ADD("/sandbox/convert-profile", test_convert_profile);
	ADD("/sandbox/youtube-profile", test_youtube_profile);
	ADD("/sandbox/command-files", test_command_files);
	ADD("/sandbox/enforce-refuses", test_enforce_refuses);
	ADD("/sandbox/off", test_off);
#undef ADD

	return g_test_run();
}
