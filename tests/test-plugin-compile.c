/*
 * test-plugin-compile.c - a source made into a plugin, and what is refused
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <glib/gstdio.h>

#include "axis-test-sandbox.h"
#include "axis-test-db.h"
#include "plugin/axis-plugin-compile.h"

#define GOOD "#include <axis-plugin.h>\n" \
	"AXIS_PLUGIN_DEFINE({ AXIS_PLUGIN_HEAD, \"x\", \"X\", \"1\", \"AGPL-3.0-or-later\", \"\" });\n"

#define APPROVED "not a part of what you approved"

/* Whether the sandbox is enforced in this run. */
static gboolean enforced;

static const gchar *object_dir;
static gint objects;

typedef struct
{
	gchar              *dir;
	AxisPluginCompiler *compiler;
} Fixture;

static gboolean
have_compiler(void)
{
	return g_file_test("/usr/bin/gcc", G_FILE_TEST_IS_EXECUTABLE) &&
		g_file_test("/usr/bin/pkg-config", G_FILE_TEST_IS_EXECUTABLE);
}

static void
setup(Fixture *fx, gconstpointer data)
{
	axis_test_log_init();
	fx->dir = g_dir_make_tmp("axis compile-XXXXXX", NULL); /* with a space */
	object_dir = fx->dir;
	if (have_compiler())
		fx->compiler = axis_plugin_compiler_new(NULL, AXIS_SOURCE_DIR "/src/plugin/include", fx->dir, NULL);
	else if (g_getenv("AXIS_REQUIRE_COMPILER") != NULL)
		g_error("make check needs /usr/bin/gcc and /usr/bin/pkg-config for these tests");
	else
		g_test_skip("/usr/bin/gcc or /usr/bin/pkg-config is not installed");
}

static void
teardown(Fixture *fx, gconstpointer data)
{
	gchar *argv[4] = { (gchar *)"rm", (gchar *)"-rf", NULL, NULL };

	argv[2] = fx->dir;
	axis_plugin_compiler_free(fx->compiler);
	(void)g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL, NULL, NULL);
	g_free(fx->dir);
}

static gchar *
build_with(AxisPluginCompiler *compiler, const gchar *text, gboolean force, GError **error)
{
	g_autoptr(GBytes) source = g_bytes_new(text, strlen(text));
	g_autoptr(GBytes) object = axis_plugin_compiler_build(compiler, "example", source, 0, NULL, error);
	g_autofree gchar *path = NULL;

	if (object == NULL)
		return NULL;
	path = g_strdup_printf("%s/object-%u.so", object_dir, (guint)g_atomic_int_add(&objects, 1));
	g_assert_true(g_file_set_contents(path, g_bytes_get_data(object, NULL), (gssize)g_bytes_get_size(object), NULL));
	return g_steal_pointer(&path);
}

static void
fails(Fixture *fx, const gchar *text, const gchar *why)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = build_with(fx->compiler, text, FALSE, &error);

	g_assert_null(path);
	g_assert_nonnull(error);
	/* Under the sandbox the compiler cannot read a file outside what it is
	 * given: it fails before Axis looks at what it read. */
	if (strstr(error->message, why) == NULL && !(enforced && strcmp(why, APPROVED) == 0 &&
	        strstr(error->message, "Permission denied") != NULL))
		g_error("expected \"%s\" in \"%s\"", why, error->message);
	g_assert_cmpuint(strlen(error->message), <, 6000);
	g_assert_true(g_utf8_validate(error->message, -1, NULL));
}

static gchar *
key_of(AxisPluginCompiler *compiler, const gchar *text)
{
	g_autoptr(GBytes) source = g_bytes_new(text, strlen(text));

	return axis_plugin_compiler_get_key(compiler, source, NULL, NULL);
}

static void
test_good(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *again = NULL;
	g_autofree gchar *other = NULL;
	g_autofree gchar *first = NULL;
	g_autofree gchar *second = NULL;

	if (fx->compiler == NULL)
		return;
	path = build_with(fx->compiler, GOOD, FALSE, &error);
	g_assert_no_error(error);
	g_assert_true(g_file_test(path, G_FILE_TEST_IS_REGULAR));
	/* Known by its source: the same is the same, another is another. */
	first = key_of(fx->compiler, GOOD);
	again = key_of(fx->compiler, GOOD);
	second = key_of(fx->compiler, GOOD "\n");
	g_assert_cmpstr(first, ==, again);
	g_assert_cmpstr(first, !=, second);
	other = build_with(fx->compiler, GOOD "\n", FALSE, &error);
	g_assert_no_error(error);
}

/* What is included is what was approved, or the system's. */
static void
test_includes(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *helper = NULL;
	g_autofree gchar *direct = NULL;
	g_autofree gchar *through = NULL;
	g_autofree gchar *link = NULL;
	g_autofree gchar *by_link = NULL;

	if (fx->compiler == NULL)
		return;
	helper = g_build_filename(fx->dir, "helper.h", NULL);
	link = g_build_filename(fx->dir, "link.h", NULL);
	g_assert_true(g_file_set_contents(helper, "static int helped;\n", -1, NULL));
	g_assert_cmpint(symlink(helper, link), ==, 0);
	direct = g_strdup_printf("#include \"%s\"\n" GOOD, helper);
	through = g_strdup_printf("#define H \"%s\"\n#include H\n" GOOD, helper);
	by_link = g_strdup_printf("#include \"%s\"\n" GOOD, link);
	fails(fx, direct, APPROVED);
	fails(fx, through, APPROVED);
	fails(fx, by_link, APPROVED);
	fails(fx, "#include \"/etc/passwd\"\n" GOOD, "error");
	fails(fx, "#include \"/usr/include/../../etc/hostname\"\n" GOOD, "");
}

static void
test_refused(Fixture *fx, gconstpointer data)
{
	if (fx->compiler == NULL)
		return;
	fails(fx, "this is not C\n", "error");
	fails(fx, "", "is empty");
	fails(fx, GOOD "#error on purpose\n", "on purpose");
	fails(fx, GOOD "#define CRISPY_PARAMS \"`touch /tmp/axis-was-run`\"\n", "CRISPY_PARAMS");
	fails(fx, GOOD "/* CRISPY_PARAMS */\n", "CRISPY_PARAMS");
	fails(fx, "/* AXIS_PLUGIN_PKGS: libpq */\n" GOOD, "cannot use");
	fails(fx, "/* AXIS_PLUGIN_PKGS: --variable=x */\n" GOOD, "cannot use");
	fails(fx, "/* AXIS_PLUGIN_PKGS: gio-2.0;id */\n" GOOD, "cannot use");
	fails(fx, "/* AXIS_PLUGIN_PKGS: -Wl,-rpath,/x */\n" GOOD, "cannot use");
	fails(fx, "extern void no_such(void); void f(void); void f(void) { no_such(); }\n" GOOD, "no_such");
	fails(fx, "#include <no-such-header.h>\n" GOOD, "no-such-header");
	fails(fx, "#error \xff\xfe bad bytes\n", "error");
	g_assert_false(g_file_test("/tmp/axis-was-run", G_FILE_TEST_EXISTS));
	/* A hundred thousand lines of complaint are cut. */
	{
		GString *many = g_string_new(GOOD);
		guint i;

		for (i = 0; i < 3000; i++)
			g_string_append_printf(many, "int x%u = y%u;\n", i, i);
		fails(fx, many->str, "did not succeed");
		g_string_free(many, TRUE);
	}
}

static void
test_packages(Fixture *fx, gconstpointer data)
{
	static const gchar text[] = "/* AXIS_PLUGIN_PKGS: json-glib-1.0\tgio-2.0 glib-2.0 */ libpq";
	g_auto(GStrv) names = axis_plugin_compile_packages(text, strlen(text), NULL);
	g_auto(GStrv) none = axis_plugin_compile_packages("", 0, NULL);
	g_auto(GStrv) cut = axis_plugin_compile_packages("AXIS_PLUGIN_PKGS:", 17, NULL);

	g_assert_cmpuint(g_strv_length(names), ==, 4);
	g_assert_cmpstr(names[2], ==, "json-glib-1.0");
	g_assert_cmpuint(g_strv_length(none), ==, 2);
	g_assert_cmpuint(g_strv_length(cut), ==, 2);
}

static gchar *
fake(Fixture *fx, const gchar *body)
{
	gchar *path = g_build_filename(fx->dir, "cc", NULL);
	g_autofree gchar *text = g_strdup_printf("#!/bin/sh\n[ \"$1\" = --version ] && { echo fake 1; exit 0; }\n%s\n", body);

	g_assert_true(g_file_set_contents(path, text, -1, NULL));
	g_assert_cmpint(g_chmod(path, 0755), ==, 0);
	return path;
}

static void
test_bad_compiler(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *body;
		const gchar *why;
	} cases[] = {
		{ "sleep 60", "did not succeed" },
		{ "kill -9 $$", "did not succeed" },
		{ "yes x | head -c 10000000 >&2; exit 1", "did not succeed" },
		{ "exit 3", "did not succeed" },
		/* It says that it did, and wrote nothing. */
		{ "exit 0", "" }
	};
	g_autoptr(GError) error = NULL;
	AxisPluginCompiler *none;
	guint i;

	none = axis_plugin_compiler_new("/no/such/compiler", AXIS_SOURCE_DIR "/src/plugin/include", fx->dir, &error);
	g_assert_null(none);
	g_assert_nonnull(strstr(error->message, "no compiler"));
	if (fx->compiler == NULL)
		return;
	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autofree gchar *cc = fake(fx, cases[i].body);
		g_autoptr(GError) local = NULL;
		g_autofree gchar *path = NULL;
		AxisPluginCompiler *compiler = axis_plugin_compiler_new(cc, AXIS_SOURCE_DIR "/src/plugin/include", fx->dir, NULL);
		gint64 start = g_get_monotonic_time();

		axis_plugin_compiler_set_timeout(compiler, 1000);
		path = build_with(compiler, GOOD, FALSE, &local);
		g_assert_null(path);
		if (strstr(local->message, cases[i].why) == NULL)
			g_error("%s: expected \"%s\" in \"%s\"", cases[i].body, cases[i].why, local->message);
		g_assert_cmpint(g_get_monotonic_time() - start, <, 40 * G_USEC_PER_SEC);
		axis_plugin_compiler_free(compiler);
	}
}

/* The compiler has none of the daemon's environment, and a folder with a
 * space in its name is one argument. */
static void
test_environment(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *cc = NULL;
	/* Said on its standard error, which the error shows: under the sandbox
	 * the compiler writes nowhere but its own folder. */
	const gchar *body = "{ env; for a in \"$@\"; do echo \"arg=$a\"; done; } >&2; exit 1";
	g_autoptr(GError) error = NULL;
	const gchar *seen;
	g_autofree gchar *path = NULL;
	g_autofree gchar *argument = NULL;
	AxisPluginCompiler *compiler;

	if (fx->compiler == NULL)
		return;
	cc = fake(fx, body);
	g_setenv("AXIS_DATABASE_URL", "postgresql://axis:hunter2@db.example.com/axis", TRUE);
	compiler = axis_plugin_compiler_new(cc, AXIS_SOURCE_DIR "/src/plugin/include", fx->dir, NULL);
	path = build_with(compiler, GOOD, FALSE, &error);
	g_unsetenv("AXIS_DATABASE_URL");
	axis_plugin_compiler_free(compiler);
	g_assert_nonnull(error);
	seen = error->message;
	g_assert_null(strstr(seen, "hunter2"));
	g_assert_null(strstr(seen, "AXIS_"));
	argument = g_strdup("arg=/tmp/axis-compile-");
	g_assert_nonnull(strstr(seen, argument));
}

typedef struct
{
	Fixture *fx;
	gchar   *path;
} Racer;

static gpointer
race(gpointer data)
{
	Racer *racer = data;

	racer->path = build_with(racer->fx->compiler, GOOD, FALSE, NULL);
	return NULL;
}

static void
test_at_once(Fixture *fx, gconstpointer data)
{
	Racer racers[8];
	GThread *threads[8];
	guint i;

	if (fx->compiler == NULL)
		return;
	for (i = 0; i < G_N_ELEMENTS(racers); i++) {
		racers[i].fx = fx;
		racers[i].path = NULL;
		threads[i] = g_thread_new("racer", race, &racers[i]);
	}
	for (i = 0; i < G_N_ELEMENTS(racers); i++) {
		g_thread_join(threads[i]);
		g_assert_nonnull(racers[i].path);
	}
	for (i = 0; i < G_N_ELEMENTS(racers); i++)
		g_free(racers[i].path);
}

/* A build given a shorter deadline lowers it for itself alone: a build that
 * begins while it runs, and those after, have the usual one. */
typedef struct
{
	Fixture *fx;
	guint    timeout_ms;
	gboolean slow;
	gboolean built;
} Hurried;

static gpointer
hurried(gpointer data)
{
	Hurried *h = data;
	g_autoptr(GString) text = g_string_new(GOOD);
	g_autoptr(GBytes) source = NULL;
	g_autoptr(GBytes) object = NULL;
	guint i;

	/* Each its own, so that none is in the cache; the slow one long enough
	 * for the other to begin while it runs. */
	g_string_append_printf(text, "\nint axis_hurried_%p;\n", (gpointer)h);
	for (i = 0; h->slow && i < 6000; i++)
		g_string_append_printf(text, "int axis_slow_%u(int x) { return x * %u + (x >> (%u %% 7)); }\n", i, i, i);
	source = g_bytes_new(text->str, text->len);
	object = axis_plugin_compiler_build(h->fx->compiler, "example", source, h->timeout_ms, NULL, NULL);
	h->built = object != NULL;
	return NULL;
}

static void
test_short_deadline(Fixture *fx, gconstpointer data)
{
	Hurried slow = { fx, 60000, TRUE, FALSE };
	Hurried usual_one = { fx, 0, FALSE, FALSE };
	GThread *first;
	GThread *second;
	gint64 began;
	gint64 took;
	guint usual;

	if (fx->compiler == NULL)
		return;
	usual = axis_plugin_compiler_get_timeout(fx->compiler);
	g_assert_cmpuint(usual, >, 60000);
	began = g_get_monotonic_time();
	first = g_thread_new("slow", hurried, &slow);
	g_usleep(150000);
	second = g_thread_new("usual", hurried, &usual_one);
	g_thread_join(first);
	took = g_get_monotonic_time() - began;
	g_thread_join(second);
	g_assert_true(slow.built);
	g_assert_true(usual_one.built);
	/* (The second must have begun while the first ran, or this proves
	 * nothing.) */
	if (took < 300000)
		g_test_skip("the slow build was not slow");
	g_assert_cmpuint(axis_plugin_compiler_get_timeout(fx->compiler), ==, usual);
}

/* What it is compiled against is part of the key. */
static void
test_interface_changed(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *include = g_build_filename(fx->dir, "include", NULL);
	g_autofree gchar *header = g_build_filename(include, "axis-plugin.h", NULL);
	g_autofree gchar *text = NULL;
	g_autofree gchar *more = NULL;
	g_autofree gchar *first = NULL;
	g_autofree gchar *second = NULL;
	AxisPluginCompiler *compiler;

	if (fx->compiler == NULL)
		return;
	g_assert_cmpint(g_mkdir(include, 0755), ==, 0);
	g_assert_true(g_file_get_contents(AXIS_SOURCE_DIR "/src/plugin/include/axis-plugin.h", &text, NULL, NULL));
	g_assert_true(g_file_set_contents(header, text, -1, NULL));
	compiler = axis_plugin_compiler_new(NULL, include, fx->dir, NULL);
	first = key_of(compiler, GOOD);
	more = g_strconcat(text, "/* changed */\n", NULL);
	g_assert_true(g_file_set_contents(header, more, -1, NULL));
	second = key_of(compiler, GOOD);
	g_assert_cmpstr(first, !=, second);
	axis_plugin_compiler_free(compiler);
}

int
main(
	int    argc,
	char **argv
){
	g_test_init(&argc, &argv, NULL);
	/* Scripts, compiles and trial loads run as in a daemon with the sandbox
	 * enforced, where this machine has it. */
	enforced = axis_test_sandbox_enforce();
	g_test_add("/plugin-compile/good", Fixture, NULL, setup, test_good, teardown);
	g_test_add("/plugin-compile/includes", Fixture, NULL, setup, test_includes, teardown);
	g_test_add("/plugin-compile/refused", Fixture, NULL, setup, test_refused, teardown);
	g_test_add("/plugin-compile/packages", Fixture, NULL, setup, test_packages, teardown);
	g_test_add("/plugin-compile/bad-compiler", Fixture, NULL, setup, test_bad_compiler, teardown);
	g_test_add("/plugin-compile/environment", Fixture, NULL, setup, test_environment, teardown);
	g_test_add("/plugin-compile/at-once", Fixture, NULL, setup, test_at_once, teardown);
	g_test_add("/plugin-compile/short-deadline", Fixture, NULL, setup, test_short_deadline, teardown);
	g_test_add("/plugin-compile/interface-changed", Fixture, NULL, setup, test_interface_changed, teardown);
	return g_test_run();
}
