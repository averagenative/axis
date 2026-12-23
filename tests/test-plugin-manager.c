/*
 * test-plugin-manager.c - loading, approving, settings, decisions, holds and
 * the delivery of events
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include <link.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <glib/gstdio.h>
#include <libpq-fe.h>

#include "axis-test-sandbox.h"
#include "axis-test-case.h"
#include "axis-test-plex.h"
#include "axis-test-plugin.h"
#include "plugin/axis-plugin-thread.h"
#include "plugin/axis-plugin-private.h"

AXIS_TEST_PLUGIN_MAIN;

typedef AxisTestPlugins Fixture;

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	if (!axis_test_plugins_setup(fx))
		return;
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "plugin *");
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	axis_test_plugins_teardown(fx);
}

AXIS_TEST_DB_CASES(Fixture, fx->db != NULL)

#define ID "test-plain"

static void
start_with(Fixture *fx, const gchar *name)
{
	axis_test_plugins_put(fx, name);
	axis_test_plugins_start(fx);
	g_assert_cmpint(axis_test_plugins_enable(fx, name), ==, AXIS_PLUGIN_ACTIVE);
}

static void
restart(Fixture *fx)
{
	axis_test_plugins_stop(fx);
	axis_test_plugins_start(fx);
}

static void
query_is(Fixture *fx, const gchar *sql, const gchar *want)
{
	g_autofree gchar *got = axis_test_db_query(fx->db, sql);

	g_assert_cmpstr(got, ==, want);
}

/* ── Loading ────────────────────────────────────────────────────── */

typedef struct
{
	const gchar     *name;
	AxisPluginState  state;
	const gchar     *text;
} Shape;

static const Shape shapes[] = {
	{ "test-plain", AXIS_PLUGIN_ACTIVE, "" },
	{ "test-utf8", AXIS_PLUGIN_ACTIVE, "" },
	{ "test-provides", AXIS_PLUGIN_ACTIVE, "" },
	{ "test-ctor-crash", AXIS_PLUGIN_BROKEN, "while it was loaded" },
	{ "test-ctor-exit", AXIS_PLUGIN_BROKEN, "ended the process that tried it" },
	{ "test-ctor-hang", AXIS_PLUGIN_BROKEN, "did not finish loading" },
	{ "test-handlers", AXIS_PLUGIN_FAULTED, "signal handlers" },
	{ "test-wild", AXIS_PLUGIN_BROKEN, "while it was loaded" },
	{ "test-abi", AXIS_PLUGIN_BROKEN, "version 2 of the plugin interface" },
	{ "test-size", AXIS_PLUGIN_BROKEN, "size" },
	{ "test-nulls", AXIS_PLUGIN_BROKEN, "no id, name, version or licence" },
	{ "test-no-symbol", AXIS_PLUGIN_BROKEN, "no symbol" },
	{ "test-twice", AXIS_PLUGIN_BROKEN, "twice" },
	{ "test-bad-event", AXIS_PLUGIN_BROKEN, "an event" },
	{ "test-bad-hook", AXIS_PLUGIN_BROKEN, "a hook" },
	{ "test-bad-default", AXIS_PLUGIN_BROKEN, "default" },
	{ "test-many", AXIS_PLUGIN_BROKEN, "more settings" },
	{ "test-undefined", AXIS_PLUGIN_BROKEN, "axis_no_such_function" },
	{ "test-depends", AXIS_PLUGIN_NOT_STARTED, "needs the plugin" },
	{ "test-cycle", AXIS_PLUGIN_NOT_STARTED, "needs the plugin" },
	{ "test-conflicts", AXIS_PLUGIN_ACTIVE, "" },
	{ "test-longer", AXIS_PLUGIN_ACTIVE, "" },
	{ "test-rpath", AXIS_PLUGIN_BROKEN, "RPATH" },
	{ "test-auxiliary", AXIS_PLUGIN_BROKEN, "in its place or beside it" },
	{ "test-filter", AXIS_PLUGIN_BROKEN, "in its place or beside it" }
};

static void
test_shape(Fixture *fx, gconstpointer data)
{
	const Shape *shape = data;
	g_autofree gchar *text = NULL;

	/* Blamed for the handlers only when no call of another plugin ran beside
	 * its own, a given-up one that still runs included, as earlier cases of
	 * this program leave for good: in a process of its own. */
	if (shape->state == AXIS_PLUGIN_FAULTED && !g_test_subprocess()) {
		g_test_trap_subprocess(NULL, 120 * G_USEC_PER_SEC, G_TEST_SUBPROCESS_INHERIT_STDERR);
		g_test_trap_assert_passed();
		return;
	}
	/* One that never finishes loading meets Axis's own limit, not the
	 * tests' longer one. */
	if (strcmp(shape->name, "test-ctor-hang") == 0)
		fx->load_ms = AXIS_PLUGIN_ACTIVATE_MS;
	axis_test_plugins_put(fx, shape->name);
	axis_test_plugins_start(fx);
	g_assert_cmpint(axis_test_plugins_state(fx, shape->name), ==, AXIS_PLUGIN_OFF);
	g_assert_cmpint(axis_test_plugins_enable(fx, shape->name), ==, shape->state);
	text = axis_test_plugins_text(fx, shape->name);
	if (strstr(text, shape->text) == NULL)
		g_error("expected \"%s\" in \"%s\"", shape->text, text);
	g_assert_true(g_utf8_validate(text, -1, NULL));
	/* At the next start it is the same, and one that faulted is not loaded
	 * again. */
	restart(fx);
	g_assert_cmpint(axis_test_plugins_state(fx, shape->name), ==, shape->state == AXIS_PLUGIN_FAULTED ?
		AXIS_PLUGIN_QUARANTINED : shape->state);
}

/* A stop that came before there was a manager to cancel is heard as soon as
 * there is one: a plugin that never finishes loading is not waited for. */
static void
test_stopped_before(Fixture *fx, gconstpointer data)
{
	gint64 began;

	fx->load_ms = 1000;
	axis_test_plugins_put(fx, "test-ctor-hang");
	axis_test_plugins_start(fx);
	g_assert_cmpint(axis_test_plugins_enable(fx, "test-ctor-hang"), ==, AXIS_PLUGIN_BROKEN);
	fx->load_ms = 60000;
	fx->stop = 1;
	began = g_get_monotonic_time();
	restart(fx);
	g_assert_cmpint(g_get_monotonic_time() - began, <, 30 * G_USEC_PER_SEC);
}

/* One that loads a library by its path: what is there is not what was
 * approved. */
static void
test_needed_path(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *from = g_strdup_printf("%s/test-plain.so", AXIS_TEST_PLUGINS);
	g_autofree gchar *to = g_build_filename(fx->dir, "test-plain.so", NULL);
	g_autofree gchar *bytes = NULL;
	g_autofree gchar *text = NULL;
	gsize length = 0;
	gchar *at;

	g_assert_true(g_file_get_contents(from, &bytes, &length, NULL));
	/* The same length: the table of names is not moved. */
	at = memmem(bytes, length, "libglib-2.0.so.0", 16);
	g_assert_nonnull(at);
	memcpy(at, "/tmp/glib.so.0\0\0", 16);
	g_assert_true(g_file_set_contents(to, bytes, (gssize)length, NULL));
	g_assert_cmpint(g_chmod(to, 0644), ==, 0);
	axis_test_plugins_start(fx);
	g_assert_cmpint(axis_test_plugins_enable(fx, "test-plain"), ==, AXIS_PLUGIN_BROKEN);
	text = axis_test_plugins_text(fx, "test-plain");
	g_assert_nonnull(strstr(text, "by its path"));
}

/* test-plain, changed by @change, put in place and enabled: broken, saying
 * @why. */
static void
changed_is_broken(
	Fixture     *fx,
	void       (*change)(guint8 *bytes, gsize length),
	const gchar *why
){
	g_autofree gchar *from = g_strdup_printf("%s/test-plain.so", AXIS_TEST_PLUGINS);
	g_autofree gchar *to = g_build_filename(fx->dir, "test-plain.so", NULL);
	g_autofree gchar *bytes = NULL;
	g_autofree gchar *text = NULL;
	gsize length = 0;

	g_assert_true(g_file_get_contents(from, &bytes, &length, NULL));
	change((guint8 *)bytes, length);
	g_assert_true(g_file_set_contents(to, bytes, (gssize)length, NULL));
	g_assert_cmpint(g_chmod(to, 0644), ==, 0);
	axis_test_plugins_start(fx);
	g_assert_cmpint(axis_test_plugins_enable(fx, "test-plain"), ==, AXIS_PLUGIN_BROKEN);
	text = axis_test_plugins_text(fx, "test-plain");
	if (strstr(text, why) == NULL)
		g_error("expected \"%s\" in \"%s\"", why, text);
}

/* The program header of type @type, in place. */
static ElfW(Phdr) *
header_of(guint8 *bytes, guint32 type, guint skip)
{
	ElfW(Ehdr) *header = (ElfW(Ehdr) *)bytes;
	guint i;

	for (i = 0; i < header->e_phnum; i++) {
		ElfW(Phdr) *part = (ElfW(Phdr) *)(bytes + header->e_phoff + i * sizeof(ElfW(Phdr)));

		if (part->p_type == type && skip-- == 0)
			return part;
	}
	g_assert_not_reached();
}

static void
second_dynamic(guint8 *bytes, gsize length)
{
	/* (Every object of the toolchain has a note of its build.) */
	header_of(bytes, PT_NOTE, 0)->p_type = PT_DYNAMIC;
}

static void
dynamic_away(guint8 *bytes, gsize length)
{
	header_of(bytes, PT_DYNAMIC, 0)->p_vaddr = 0x7fff0000;
}

/* The table's header points (p_offset) at an empty table, while the table the
 * loader reads (at p_vaddr) names a folder of its own. */
static void
offset_elsewhere(guint8 *bytes, gsize length)
{
	ElfW(Phdr) *dynamic = header_of(bytes, PT_DYNAMIC, 0);
	ElfW(Dyn) *entry = (ElfW(Dyn) *)(bytes + dynamic->p_offset);
	static const guint8 zeros[2 * sizeof(ElfW(Dyn))];
	gsize at;

	for (; entry->d_tag != DT_NULL; entry++) {
		if (entry->d_tag == DT_NEEDED) {
			entry->d_tag = DT_RUNPATH;
			break;
		}
	}
	g_assert_cmpint(entry->d_tag, ==, DT_RUNPATH);
	for (at = 64; at + sizeof(zeros) <= length; at += 8) {
		if (memcmp(bytes + at, zeros, sizeof(zeros)) == 0)
			break;
	}
	g_assert_cmpuint(at + sizeof(zeros), <=, length);
	dynamic->p_offset = at;
}

static void
strings_away(guint8 *bytes, gsize length)
{
	ElfW(Phdr) *dynamic = header_of(bytes, PT_DYNAMIC, 0);
	ElfW(Dyn) *entry = (ElfW(Dyn) *)(bytes + dynamic->p_offset);

	for (; entry->d_tag != DT_NULL; entry++) {
		if (entry->d_tag == DT_STRTAB)
			entry->d_un.d_ptr = 0x7fff0000;
	}
}

/* The table ends (DT_NULL) past the size its header gives, and what is past
 * it names a folder of its own: the loader reads up to the end. */
static void
tail_hidden(guint8 *bytes, gsize length)
{
	ElfW(Phdr) *dynamic = header_of(bytes, PT_DYNAMIC, 0);
	ElfW(Dyn) *table = (ElfW(Dyn) *)(bytes + dynamic->p_offset);
	gsize n = dynamic->p_filesz / sizeof(ElfW(Dyn));
	gsize k;

	for (k = 0; k < n && table[k].d_tag != DT_NULL; k++)
		;
	g_assert_cmpuint(k, <, n);
	/* (The toolchain leaves room at the end of the table.) */
	if (k + 1 < n && table[k + 1].d_tag == DT_NULL) {
		table[k].d_tag = DT_RUNPATH;
		table[k].d_un.d_val = 0;
	}
	dynamic->p_filesz = k * sizeof(ElfW(Dyn));
}

/* The table of what it loads is read where the loader reads it, and only one
 * such table is taken. */
static void
test_dynamic_two(Fixture *fx, gconstpointer data)
{
	changed_is_broken(fx, second_dynamic, "more than one table");
}

static void
test_dynamic_away(Fixture *fx, gconstpointer data)
{
	changed_is_broken(fx, dynamic_away, "cannot be read where the loader reads it");
}

static void
test_dynamic_where_loaded(Fixture *fx, gconstpointer data)
{
	changed_is_broken(fx, offset_elsewhere, "RPATH or RUNPATH");
}

static void
test_dynamic_tail(Fixture *fx, gconstpointer data)
{
	changed_is_broken(fx, tail_hidden, "does not end within the size");
}

static void
test_strings_away(Fixture *fx, gconstpointer data)
{
	changed_is_broken(fx, strings_away, "cannot be read where the loader reads them");
}

static void
test_text_cleaned(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisPluginView) view = NULL;

	start_with(fx, "test-utf8");
	view = axis_plugin_manager_get(fx->manager, "test-utf8");
	g_assert_true(g_utf8_validate(view->name, -1, NULL));
	g_assert_null(strchr(view->name, '\x01'));
	g_assert_cmpstr(view->version, ==, "1.0 ");
	g_assert_cmpstr(view->description, ==, "reversed");
}

static void
test_not_objects(Fixture *fx, gconstpointer data)
{
	static const gchar *const texts[] = { "", "not an object", "\x7f" "ELF", "\x7f" "ELF\x01\x01\x01" };
	g_autofree gchar *from = g_build_filename(AXIS_TEST_PLUGINS, ID ".so", NULL);
	g_autofree gchar *to = g_build_filename(fx->dir, "cut.so", NULL);
	g_autofree gchar *bytes = NULL;
	gsize length = 0;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(texts); i++) {
		g_autofree gchar *name = g_strdup_printf("bad%u.so", i);

		axis_test_plugins_write(fx, name, texts[i], 0644);
	}
	g_assert_true(g_file_get_contents(from, &bytes, &length, NULL));
	g_assert_true(g_file_set_contents(to, bytes, (gssize)length / 2, NULL));
	g_assert_cmpint(g_chmod(to, 0644), ==, 0);
	/* A name that is no id is not a plugin. */
	axis_test_plugins_write(fx, "Upper.so", "x", 0644);
	axis_test_plugins_write(fx, "9lives.so", "x", 0644);
	axis_test_plugins_start(fx);
	for (i = 0; i < G_N_ELEMENTS(texts); i++) {
		g_autofree gchar *id = g_strdup_printf("bad%u", i);

		g_assert_cmpint(axis_test_plugins_enable(fx, id), ==, AXIS_PLUGIN_BROKEN);
	}
	g_assert_cmpint(axis_test_plugins_enable(fx, "cut"), ==, AXIS_PLUGIN_BROKEN);
	g_assert_null(axis_plugin_manager_get(fx->manager, "Upper"));
	g_assert_null(axis_plugin_manager_get(fx->manager, "9lives"));
}

static void
test_none(Fixture *fx, gconstpointer data)
{
	g_autoptr(GPtrArray) list = NULL;

	axis_test_plugins_start(fx);
	list = axis_plugin_manager_list(fx->manager);
	g_assert_cmpuint(list->len, ==, 0);
	g_assert_cmpuint(axis_test_plugins_deliver(fx), ==, 0);
}

static void
test_no_folder(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *real = fx->dir;
	g_autoptr(GPtrArray) list = NULL;

	fx->dir = g_strdup("/no/such/folder");
	axis_test_plugins_start(fx);
	list = axis_plugin_manager_list(fx->manager);
	g_assert_cmpuint(list->len, ==, 0);
	g_free(fx->dir);
	fx->dir = g_steal_pointer(&real);
}

static void
test_not_trusted(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = g_build_filename(fx->dir, ID ".so", NULL);
	g_autoptr(GError) error = NULL;

	axis_test_plugins_put(fx, ID);
	g_assert_cmpint(g_chmod(path, 0666), ==, 0);
	axis_test_plugins_start(fx);
	g_assert_false(axis_plugin_manager_enable(fx->manager, ID, "", "root", &error));
	g_assert_cmpint(axis_test_plugins_state(fx, ID), ==, AXIS_PLUGIN_OFF);
}

static void
test_depends(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;

	axis_test_plugins_put(fx, "test-depends");
	axis_test_plugins_put(fx, ID);
	axis_test_plugins_start(fx);
	g_assert_cmpint(axis_test_plugins_enable(fx, "test-depends"), ==, AXIS_PLUGIN_NOT_STARTED);
	/* What it needs comes, and it starts by itself; also at a start, although
	 * its name sorts before. */
	g_assert_cmpint(axis_test_plugins_enable(fx, ID), ==, AXIS_PLUGIN_ACTIVE);
	g_assert_cmpint(axis_test_plugins_state(fx, "test-depends"), ==, AXIS_PLUGIN_ACTIVE);
	restart(fx);
	g_assert_cmpint(axis_test_plugins_state(fx, "test-depends"), ==, AXIS_PLUGIN_ACTIVE);
	g_assert_true(axis_plugin_manager_disable(fx->manager, ID, &error));
	g_assert_cmpint(axis_test_plugins_state(fx, "test-depends"), ==, AXIS_PLUGIN_NOT_STARTED);
}

static void
test_conflicts(Fixture *fx, gconstpointer data)
{
	axis_test_plugins_put(fx, "test-conflicts");
	start_with(fx, ID);
	g_assert_cmpint(axis_test_plugins_enable(fx, "test-conflicts"), ==, AXIS_PLUGIN_NOT_STARTED);
	g_assert_cmpint(axis_test_plugins_state(fx, ID), ==, AXIS_PLUGIN_ACTIVE);
}

/* ── Approval ───────────────────────────────────────────────────── */

static void
replace_file(Fixture *fx)
{
	g_autofree gchar *from = g_build_filename(AXIS_TEST_PLUGINS, "test-second.so", NULL);
	g_autofree gchar *to = g_build_filename(fx->dir, ID ".so", NULL);
	g_autofree gchar *bytes = NULL;
	gsize length = 0;

	g_assert_true(g_file_get_contents(from, &bytes, &length, NULL));
	g_assert_true(g_file_set_contents(to, bytes, (gssize)length, NULL));
	g_assert_cmpint(g_chmod(to, 0644), ==, 0);
}

static void
test_off_by_default(Fixture *fx, gconstpointer data)
{
	axis_test_plugins_put(fx, "test-ctor-crash");
	axis_test_plugins_put(fx, ID);
	axis_test_plugins_start(fx);
	/* Not even loaded: its constructor would have faulted. */
	g_assert_cmpint(axis_test_plugins_state(fx, "test-ctor-crash"), ==, AXIS_PLUGIN_OFF);
	g_assert_cmpint(axis_test_plugins_state(fx, ID), ==, AXIS_PLUGIN_OFF);
	g_assert_false(axis_plugin_has_hook("grab.before"));
	query_is(fx, "SELECT count(*) FROM plugin_subscription", "0");
}

static void
test_wrong_hash(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisPluginView) view = NULL;
	g_autoptr(GError) error = NULL;

	axis_test_plugins_put(fx, ID);
	axis_test_plugins_start(fx);
	view = axis_plugin_manager_get(fx->manager, ID);
	/* Swapped between the page and the button. */
	replace_file(fx);
	g_assert_false(axis_plugin_manager_enable(fx->manager, ID, view->sha256, "root", &error));
	g_assert_nonnull(strstr(error->message, "has changed"));
	g_assert_cmpint(axis_test_plugins_state(fx, ID), ==, AXIS_PLUGIN_OFF);
	g_clear_error(&error);
	g_assert_false(axis_plugin_manager_enable(fx->manager, "no-such", view->sha256, "root", &error));
}

static void
test_changed_running(Fixture *fx, gconstpointer data)
{
	start_with(fx, ID);
	replace_file(fx);
	axis_plugin_manager_rescan(fx->manager);
	g_assert_cmpint(axis_test_plugins_state(fx, ID), ==, AXIS_PLUGIN_CHANGED);
	g_assert_false(axis_plugin_has_hook("grab.before"));
	query_is(fx, "SELECT count(*) FROM plugin_subscription", "0");
}

static void
test_changed_restart(Fixture *fx, gconstpointer data)
{
	start_with(fx, ID);
	axis_test_plugins_stop(fx);
	replace_file(fx);
	axis_test_plugins_start(fx);
	g_assert_cmpint(axis_test_plugins_state(fx, ID), ==, AXIS_PLUGIN_CHANGED);
	/* Approved anew: but it is not the plugin its name says. */
	g_assert_cmpint(axis_test_plugins_enable(fx, ID), ==, AXIS_PLUGIN_BROKEN);
}

static void
test_file_gone(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = g_build_filename(fx->dir, ID ".so", NULL);

	start_with(fx, ID);
	axis_test_plugins_set(fx, ID, "lines", "kept");
	g_assert_cmpint(g_unlink(path), ==, 0);
	axis_plugin_manager_rescan(fx->manager);
	g_assert_cmpint(axis_test_plugins_state(fx, ID), ==, AXIS_PLUGIN_MISSING);
	restart(fx);
	g_assert_cmpint(axis_test_plugins_state(fx, ID), ==, AXIS_PLUGIN_MISSING);
	/* Back: as it was, its settings too. */
	axis_test_plugins_put(fx, ID);
	axis_plugin_manager_rescan(fx->manager);
	g_assert_cmpint(axis_test_plugins_state(fx, ID), ==, AXIS_PLUGIN_ACTIVE);
	query_is(fx, "SELECT settings->>'lines' FROM plugin", "kept");
}

static void
test_activate(Fixture *fx, gconstpointer data)
{
	const gchar *what = data;
	gboolean faults = strcmp(what, "refuse") != 0 && strcmp(what, "literal-reason") != 0;

	start_with(fx, ID);
	axis_test_plugins_set(fx, ID, "do-activate", what);
	g_assert_cmpint(axis_test_plugins_state(fx, ID), ==, faults ? AXIS_PLUGIN_FAULTED : AXIS_PLUGIN_NOT_STARTED);
	/* A reason in memory that is no allocation's is copied, and not freed. */
	if (strcmp(what, "literal-reason") == 0) {
		g_autofree gchar *text = axis_test_plugins_text(fx, ID);

		g_assert_nonnull(strstr(text, "A reason in the plugin's own memory."));
	}
	restart(fx);
	g_assert_cmpint(axis_test_plugins_state(fx, ID), ==, faults ? AXIS_PLUGIN_QUARANTINED : AXIS_PLUGIN_NOT_STARTED);
	/* Mended by its settings, and tried again by a person. */
	axis_test_plugins_set(fx, ID, "do-activate", "");
	if (faults) {
		g_assert_cmpint(axis_test_plugins_state(fx, ID), ==, AXIS_PLUGIN_QUARANTINED);
		g_assert_true(axis_plugin_manager_retry(fx->manager, ID, FALSE, NULL));
	}
	g_assert_cmpint(axis_test_plugins_state(fx, ID), ==, AXIS_PLUGIN_ACTIVE);
}

static void
test_deactivate_faults(Fixture *fx, gconstpointer data)
{
	start_with(fx, ID);
	axis_test_plugins_set(fx, ID, "do-deactivate", "segv");
	g_assert_true(axis_plugin_manager_disable(fx->manager, ID, NULL));
	g_assert_cmpint(axis_test_plugins_state(fx, ID), ==, AXIS_PLUGIN_OFF);
	query_is(fx, "SELECT quarantined FROM plugin", "t");
}

static void
test_safe(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *reason = NULL;

	start_with(fx, ID);
	axis_test_plugins_stop(fx);
	fx->safe = TRUE;
	axis_test_plugins_start(fx);
	g_assert_cmpint(axis_test_plugins_state(fx, ID), ==, AXIS_PLUGIN_NOT_STARTED);
	g_assert_false(axis_plugin_has_hook("purge.before"));
	query_is(fx, "SELECT count(*) FROM plugin_subscription", "0");
	/* What it guards stays guarded. */
	g_assert_cmpint(axis_plugin_guard("purge.before", "recycle:1", "a file", &reason, NULL), ==,
		AXIS_PLUGIN_GUARD_HELD);
	g_assert_false(axis_plugin_manager_retry(fx->manager, ID, FALSE, NULL));
}

/* A setting saved while it is not loaded, so that what it declares is not
 * known: what it guards stays guarded, then and at the next start. */
static void
test_safe_settings(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *reason = NULL;
	g_autofree gchar *again = NULL;

	start_with(fx, ID);
	axis_test_plugins_stop(fx);
	fx->safe = TRUE;
	axis_test_plugins_start(fx);
	axis_test_plugins_set(fx, ID, "lines", "one");
	g_assert_cmpint(axis_plugin_guard("purge.before", "recycle:1", "a file", &reason, NULL), ==,
		AXIS_PLUGIN_GUARD_HELD);
	query_is(fx, "SELECT 'purge.before' = ANY(hooks) FROM plugin", "t");
	restart(fx);
	g_assert_cmpint(axis_plugin_guard("purge.before", "recycle:1", "a file", &again, NULL), ==,
		AXIS_PLUGIN_GUARD_HELD);
}

static void
test_journal_count_resets(Fixture *fx, gconstpointer data)
{
	start_with(fx, ID);
	axis_test_db_exec(fx->db, "UPDATE plugin SET unclean = 2");
	restart(fx);
	query_is(fx, "SELECT unclean FROM plugin", "0");
}

/* ── Settings ───────────────────────────────────────────────────── */

static gboolean
try_set(Fixture *fx, const gchar *key, const gchar *value)
{
	const gchar *names[2] = { NULL, NULL };
	const gchar *values[2] = { NULL, NULL };
	g_autoptr(GError) error = NULL;
	gboolean ok;

	names[0] = key;
	values[0] = value;
	ok = axis_plugin_manager_set_settings(fx->manager, ID, names, values, &error);
	/* It names the setting, and never the value. */
	if (!ok && strlen(value) > 3)
		g_assert_null(strstr(error->message, value));
	return ok;
}

static void
test_settings(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *long_text = g_strnfill(65536, 'x');
	g_autofree gchar *too_long = g_strnfill(65537, 'x');

	axis_test_plugins_write(fx, "scripts/good.sh", "exit 0\n", 0644);
	start_with(fx, ID);
	g_assert_true(try_set(fx, "lines", "one\r\ntwo\tthree\n"));
	g_assert_false(try_set(fx, "lines", "bell\x07here"));
	g_assert_false(try_set(fx, "argument", "two\nlines"));
	g_assert_true(try_set(fx, "argument", long_text));
	g_assert_false(try_set(fx, "argument", too_long));
	g_assert_false(try_set(fx, "argument", "\xff\xfe\xfd\xfc"));
	g_assert_true(try_set(fx, "on", "false"));
	g_assert_false(try_set(fx, "on", "yes"));
	g_assert_true(try_set(fx, "timeout", "1"));
	g_assert_true(try_set(fx, "timeout", "60"));
	g_assert_false(try_set(fx, "timeout", "0"));
	g_assert_false(try_set(fx, "timeout", "61"));
	g_assert_false(try_set(fx, "timeout", ""));
	g_assert_false(try_set(fx, "timeout", " 5"));
	g_assert_false(try_set(fx, "timeout", "5x"));
	g_assert_false(try_set(fx, "timeout", "99999999999999999999"));
	g_assert_true(try_set(fx, "choice", "c"));
	g_assert_false(try_set(fx, "choice", "a|b"));
	g_assert_false(try_set(fx, "choice", ""));
	g_assert_true(try_set(fx, "events", "download.finished\n\n import.finished \n"));
	g_assert_false(try_set(fx, "events", "download.finished\nno.such-event"));
	g_assert_true(try_set(fx, "script", "good.sh"));
	g_assert_true(try_set(fx, "script", ""));
	g_assert_false(try_set(fx, "script", "bad.sh"));
	g_assert_false(try_set(fx, "script", "../scripts/good.sh"));
	g_assert_false(try_set(fx, "no-such-setting", "x"));
	/* Refused as a whole. */
	{
		const gchar *names[] = { "argument", "timeout", NULL };
		const gchar *values[] = { "changed", "0", NULL };

		g_assert_false(axis_plugin_manager_set_settings(fx->manager, ID, names, values, NULL));
		query_is(fx, "SELECT length(settings->>'argument') FROM plugin", "65536");
	}
	g_assert_cmpint(axis_test_plugins_state(fx, ID), ==, AXIS_PLUGIN_ACTIVE);
}

static void
test_secret(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisPluginView) view = NULL;
	g_autoptr(GError) error = NULL;
	guint i;

	start_with(fx, ID);
	axis_test_plugins_set(fx, ID, "secret", "hunter2");
	/* Empty keeps it. */
	axis_test_plugins_set(fx, ID, "secret", "");
	query_is(fx, "SELECT settings->>'secret' FROM plugin", "hunter2");
	view = axis_plugin_manager_get(fx->manager, ID);
	for (i = 0; i < view->n_settings; i++) {
		if (strcmp(view->settings[i].key, "secret") == 0) {
			g_assert_null(view->values[i]);
			g_assert_true(view->is_set[i]);
		}
		g_assert_true(view->values[i] == NULL || strstr(view->values[i], "hunter2") == NULL);
	}
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "*hunter2*"), ==, 0);
	g_assert_false(axis_plugin_manager_clear_secret(fx->manager, ID, "argument", &error));
	g_clear_error(&error);
	g_assert_true(axis_plugin_manager_clear_secret(fx->manager, ID, "secret", &error));
	query_is(fx, "SELECT settings ? 'secret' FROM plugin", "f");
}

static void
test_schema_changed(Fixture *fx, gconstpointer data)
{
	start_with(fx, ID);
	axis_test_plugins_stop(fx);
	/* As an older version left them: of other types, unknown, not text. */
	axis_test_db_exec(fx->db, "UPDATE plugin SET settings = '{\"timeout\": \"soon\", \"gone\": \"x\", \"on\": 7,"
		" \"choice\": \"z\"}'");
	axis_test_plugins_start(fx);
	g_assert_cmpint(axis_test_plugins_state(fx, ID), ==, AXIS_PLUGIN_ACTIVE);
	axis_test_plugins_set(fx, ID, "argument", "x");
	query_is(fx, "SELECT settings->>'gone' FROM plugin", "x");
}

typedef struct
{
	Fixture *fx;
	guint    n;
} Saver;

static gpointer
saver(gpointer data)
{
	Saver *self = data;
	guint i;

	for (i = 0; i < 10; i++) {
		g_autofree gchar *value = g_strdup_printf("%u-%u", self->n, i);

		axis_test_plugins_set(self->fx, ID, self->n % 2 == 0 ? "argument" : "lines", value);
	}
	return NULL;
}

static void
test_settings_at_once(Fixture *fx, gconstpointer data)
{
	Saver savers[4];
	GThread *threads[4];
	guint i;

	start_with(fx, ID);
	for (i = 0; i < G_N_ELEMENTS(savers); i++) {
		savers[i].fx = fx;
		savers[i].n = i;
		threads[i] = g_thread_new("saver", saver, &savers[i]);
	}
	for (i = 0; i < G_N_ELEMENTS(savers); i++)
		g_thread_join(threads[i]);
	g_assert_cmpint(axis_test_plugins_state(fx, ID), ==, AXIS_PLUGIN_ACTIVE);
	query_is(fx, "SELECT settings->>'argument' LIKE '%-9' AND settings->>'lines' LIKE '%-9' FROM plugin", "t");
}

/* ── Decisions ──────────────────────────────────────────────────── */

static void
test_hook_none(Fixture *fx, gconstpointer data)
{
	const AxisPluginHookInfo *hooks;
	guint n;
	guint i;

	/* No manager at all. */
	hooks = axis_plugin_catalogue_hooks(&n);
	for (i = 0; i < n; i++) {
		g_auto(AxisPluginDecision) decision = { 0 };

		g_assert_false(axis_plugin_has_hook(hooks[i].name));
		axis_plugin_ask(hooks[i].name, &decision, "title", "x", NULL);
		g_assert_cmpint(decision.verdict, ==, AXIS_PLUGIN_ALLOW);
	}
	g_assert_cmpint(axis_plugin_guard("purge.before", "x:1", "x", NULL, NULL), ==, AXIS_PLUGIN_GUARD_PASS);
}

static void
test_hook_each(Fixture *fx, gconstpointer data)
{
	const AxisPluginHookInfo *hooks;
	guint n;
	guint i;

	start_with(fx, ID);
	hooks = axis_plugin_catalogue_hooks(&n);
	for (i = 0; i < n; i++) {
		g_auto(AxisPluginDecision) decision = { 0 };

		g_assert_true(axis_plugin_has_hook(hooks[i].name));
		axis_test_plugins_set(fx, ID, "do", "deny");
		axis_plugin_ask(hooks[i].name, &decision, NULL);
		g_assert_cmpint(decision.verdict, ==, hooks[i].may_deny ? AXIS_PLUGIN_DENY : AXIS_PLUGIN_ALLOW);
		if (hooks[i].may_deny) {
			g_assert_cmpstr(decision.plugin, ==, ID);
			/* Cleaned: one line, no control characters. */
			g_assert_cmpstr(decision.reason, ==, "Because  it can.");
		}
		axis_plugin_decision_clear(&decision);
		axis_test_plugins_set(fx, ID, "do", "delay");
		axis_plugin_ask(hooks[i].name, &decision, NULL);
		g_assert_cmpint(decision.verdict, ==, hooks[i].may_delay ? AXIS_PLUGIN_DELAY : AXIS_PLUGIN_ALLOW);
		if (hooks[i].may_delay)
			g_assert_cmpuint(decision.delay_s, ==, 120);
		axis_plugin_decision_clear(&decision);
		axis_test_plugins_set(fx, ID, "do", "set");
		axis_plugin_ask(hooks[i].name, &decision, "query", "q", NULL);
		g_assert_cmpint(decision.verdict, ==, AXIS_PLUGIN_ALLOW);
		/* Only what the hook lets be set. */
		if (decision.set != NULL) {
			GHashTableIter iter;
			gpointer key;

			g_hash_table_iter_init(&iter, decision.set);
			while (g_hash_table_iter_next(&iter, &key, NULL))
				g_assert_true(axis_plugin_catalogue_has(hooks[i].settable, key));
		}
		axis_plugin_decision_clear(&decision);
		axis_test_plugins_set(fx, ID, "do", "nonsense");
		axis_plugin_ask(hooks[i].name, &decision, NULL);
		g_assert_cmpint(decision.verdict, ==, AXIS_PLUGIN_ALLOW);
	}
}

static void
test_hook_chain(Fixture *fx, gconstpointer data)
{
	g_auto(AxisPluginDecision) decision = { 0 };

	axis_test_plugins_put(fx, "test-second");
	start_with(fx, ID);
	g_assert_cmpint(axis_test_plugins_enable(fx, "test-second"), ==, AXIS_PLUGIN_ACTIVE);
	axis_test_plugins_set(fx, ID, "do", "set");
	axis_test_plugins_set(fx, "test-second", "do", "set");
	axis_plugin_ask("search.query", &decision, "query", "q", NULL);
	/* By id at the same priority, and each sees what the one before made. */
	g_assert_cmpstr(g_hash_table_lookup(decision.set, "query"), ==, "q+test-plain+test-second");
	axis_plugin_decision_clear(&decision);
	/* The first no is the answer. */
	axis_test_plugins_set(fx, ID, "do", "deny");
	axis_plugin_ask("grab.before", &decision, NULL);
	g_assert_cmpstr(decision.plugin, ==, ID);
	axis_plugin_decision_clear(&decision);
	/* One that faults is left out, and the other is still asked. */
	axis_test_plugins_set(fx, ID, "do", "segv");
	axis_test_plugins_set(fx, "test-second", "do", "deny");
	axis_plugin_ask("grab.before", &decision, NULL);
	g_assert_cmpstr(decision.plugin, ==, "test-second");
	g_assert_cmpint(axis_test_plugins_state(fx, ID), ==, AXIS_PLUGIN_FAULTED);
}

static void
test_hook_fault(Fixture *fx, gconstpointer data)
{
	g_auto(AxisPluginDecision) decision = { 0 };
	gint64 start;

	start_with(fx, ID);
	axis_test_plugins_set(fx, ID, "do", data);
	start = g_get_monotonic_time();
	axis_plugin_ask("search.query", &decision, "query", "q", NULL);
	g_assert_cmpint(decision.verdict, ==, AXIS_PLUGIN_ALLOW);
	/* What it set before it faulted does not count. */
	if (strncmp(data, "set-then-", 9) == 0)
		g_assert_null(decision.set);
	g_assert_cmpint(g_get_monotonic_time() - start, <, 30 * G_USEC_PER_SEC);
	g_assert_cmpint(axis_test_plugins_state(fx, ID), ==, AXIS_PLUGIN_FAULTED);
	g_assert_false(axis_plugin_has_hook("search.query"));
	query_is(fx, "SELECT count(*) FROM plugin_subscription", "0");
	query_is(fx, "SELECT quarantined AND fault_text IS NOT NULL AND fault_at IS NOT NULL FROM plugin", "t");
	restart(fx);
	g_assert_cmpint(axis_test_plugins_state(fx, ID), ==, AXIS_PLUGIN_QUARANTINED);
	axis_test_plugins_set(fx, ID, "do", "");
	g_assert_true(axis_plugin_manager_retry(fx->manager, ID, FALSE, NULL));
	g_assert_cmpint(axis_test_plugins_state(fx, ID), ==, AXIS_PLUGIN_ACTIVE);
}

static const gchar *const hold_hooks[] = { "convert.before", "import.decide", "purge.before", "replace.before" };

/* A plugin that faults, hangs or answers nonsense, one that is in quarantine,
 * changed, missing or refuses to start: each holds. */
static void
test_hold(Fixture *fx, gconstpointer data)
{
	const gchar *what = data;
	g_autofree gchar *path = g_build_filename(fx->dir, ID ".so", NULL);
	guint i;

	start_with(fx, ID);
	if (strcmp(what, "missing") == 0) {
		g_assert_cmpint(g_unlink(path), ==, 0);
		restart(fx);
	} else if (strcmp(what, "changed") == 0) {
		replace_file(fx);
		axis_plugin_manager_rescan(fx->manager);
	} else if (strcmp(what, "quarantined") == 0) {
		axis_test_plugins_stop(fx);
		axis_test_db_exec(fx->db, "UPDATE plugin SET quarantined = true");
		axis_test_plugins_start(fx);
	} else if (strcmp(what, "refuse") == 0) {
		axis_test_plugins_set(fx, ID, "do-activate", "refuse");
	} else {
		axis_test_plugins_set(fx, ID, "do", what);
	}
	for (i = 0; i < G_N_ELEMENTS(hold_hooks); i++) {
		g_autofree gchar *reason = NULL;
		g_autofree gchar *entity = g_strdup_printf("thing:%u", i);

		g_assert_cmpint(axis_plugin_guard(hold_hooks[i], entity, "The Lantern Keepers", &reason, NULL), ==,
			AXIS_PLUGIN_GUARD_HELD);
		g_assert_nonnull(strstr(reason, "waits for a person"));
		/* Again: held once. */
		g_assert_cmpint(axis_plugin_guard(hold_hooks[i], entity, "The Lantern Keepers", NULL, NULL), ==,
			AXIS_PLUGIN_GUARD_HELD);
	}
	query_is(fx, "SELECT count(*) FROM plugin_hold WHERE released_at IS NULL", "4");
	/* It outlives a restart. */
	restart(fx);
	g_assert_cmpint(axis_plugin_guard("purge.before", "thing:2", "x", NULL, NULL), ==, AXIS_PLUGIN_GUARD_HELD);
	/* Released by a person: that one, and no other. */
	axis_test_db_exec(fx->db, "UPDATE plugin_hold SET released_at = now(), released_by = 'root' WHERE hook = 'purge.before'");
	g_assert_cmpint(axis_plugin_guard("purge.before", "thing:2", "x", NULL, NULL), ==, AXIS_PLUGIN_GUARD_PASS);
	g_assert_cmpint(axis_plugin_guard("purge.before", "thing:9", "x", NULL, NULL), ==, AXIS_PLUGIN_GUARD_HELD);
	g_assert_cmpint(axis_plugin_guard("replace.before", "thing:2", "x", NULL, NULL), ==, AXIS_PLUGIN_GUARD_HELD);
	/* Switched off by a person, it has no say. */
	g_assert_true(axis_plugin_manager_disable(fx->manager, ID, NULL));
	g_assert_cmpint(axis_plugin_guard("replace.before", "thing:2", "x", NULL, NULL), ==, AXIS_PLUGIN_GUARD_PASS);
}

static void
test_hold_deny(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *reason = NULL;

	start_with(fx, ID);
	g_assert_cmpint(axis_plugin_guard("purge.before", "thing:1", "x", &reason, NULL), ==, AXIS_PLUGIN_GUARD_PASS);
	g_assert_null(reason);
	axis_test_plugins_set(fx, ID, "do", "deny");
	g_assert_cmpint(axis_plugin_guard("purge.before", "thing:1", "x", &reason, NULL), ==, AXIS_PLUGIN_GUARD_DENIED);
	g_assert_nonnull(strstr(reason, "Because  it can."));
	/* A no is an answer: nothing waits for a person, and a release of what
	 * was held once does not overrule it. */
	query_is(fx, "SELECT count(*) FROM plugin_hold", "0");
	axis_test_db_exec(fx->db, "INSERT INTO plugin_hold (hook, entity, plugin_id, label, reason, released_at) VALUES"
		" ('purge.before', 'thing:1', 'x', 'x', 'x', now())");
	g_assert_cmpint(axis_plugin_guard("purge.before", "thing:1", "x", NULL, NULL), ==, AXIS_PLUGIN_GUARD_DENIED);
}

/* It cannot be recorded, and is held all the same. */
static void
test_hold_unrecorded(Fixture *fx, gconstpointer data)
{
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "plugins: what is held could not be recorded*");
	start_with(fx, ID);
	axis_test_plugins_set(fx, ID, "do", "segv");
	axis_test_db_exec(fx->db, "ALTER TABLE plugin_hold RENAME TO plugin_hold_away");
	g_assert_cmpint(axis_plugin_guard("purge.before", "thing:1", "x", NULL, NULL), ==, AXIS_PLUGIN_GUARD_HELD);
	g_assert_cmpint(axis_plugin_guard("purge.before", "thing:1", "x", NULL, NULL), ==, AXIS_PLUGIN_GUARD_HELD);
	axis_test_db_exec(fx->db, "ALTER TABLE plugin_hold_away RENAME TO plugin_hold");
}

/* ── What the review found ──────────────────────────────────────── */

#define SECOND "test-second"

static AxisPluginGuard
purge(void)
{
	return axis_plugin_guard("purge.before", "recycle:1", "x", NULL, "file_path", "/x", NULL);
}

static gpointer
save_thread(gpointer data)
{
	axis_test_plugins_set(data, ID, "lines", "a\nb");
	return NULL;
}

/* A guard that is started anew while another is asked is not left out. */
static void
test_guard_restart(Fixture *fx, gconstpointer data)
{
	GThread *thread;
	AxisPluginGuard guard;

	start_with(fx, ID);
	axis_test_plugins_put(fx, SECOND);
	g_assert_cmpint(axis_test_plugins_enable(fx, SECOND), ==, AXIS_PLUGIN_ACTIVE);
	axis_test_plugins_set(fx, SECOND, "do", "slow-ok");
	axis_test_plugins_set(fx, ID, "do", "deny");
	axis_test_plugins_set(fx, ID, "do-activate", "slow");
	g_assert_cmpint(purge(), ==, AXIS_PLUGIN_GUARD_DENIED);
	thread = g_thread_new("save", save_thread, fx);
	g_usleep(300000);
	guard = purge();
	g_thread_join(thread);
	g_assert_cmpint(guard, !=, AXIS_PLUGIN_GUARD_PASS);
	g_assert_cmpint(purge(), ==, AXIS_PLUGIN_GUARD_DENIED);
}

static gint flip_over;
static gint flip_passed;
static gint flip_asked;

static gpointer
flip_thread(gpointer data)
{
	while (!g_atomic_int_get(&flip_over)) {
		if (purge() == AXIS_PLUGIN_GUARD_PASS)
			g_atomic_int_inc(&flip_passed);
		g_atomic_int_inc(&flip_asked);
	}
	return NULL;
}

/* Nor is there a moment in which it is neither on nor off. */
static void
test_guard_flip(Fixture *fx, gconstpointer data)
{
	GThread *threads[4];
	gint64 until;
	guint i;

	start_with(fx, ID);
	axis_test_plugins_set(fx, ID, "do", "deny");
	g_atomic_int_set(&flip_over, 0);
	flip_passed = flip_asked = 0;
	until = g_get_monotonic_time() + 8 * G_USEC_PER_SEC;
	for (i = 0; i < G_N_ELEMENTS(threads); i++)
		threads[i] = g_thread_new("flip", flip_thread, NULL);
	while (g_get_monotonic_time() < until)
		axis_test_plugins_set(fx, ID, "do", "deny");
	g_atomic_int_set(&flip_over, 1);
	for (i = 0; i < G_N_ELEMENTS(threads); i++)
		g_thread_join(threads[i]);
	g_assert_cmpint(flip_passed, ==, 0);
	g_assert_cmpint(flip_asked, >, 100);
}

/* A job that outlives Axis's stop is not told yes. */
static void
test_guard_after_stop(Fixture *fx, gconstpointer data)
{
	start_with(fx, ID);
	axis_plugin_manager_stop(fx->manager);
	fx->manager = NULL;
	g_assert_cmpint(purge(), ==, AXIS_PLUGIN_GUARD_HELD);
	axis_test_plugins_start(fx);
	g_assert_cmpint(purge(), ==, AXIS_PLUGIN_GUARD_PASS);
}

/* What a person lets go is one plugin's hold: not another's. */
static void
test_release_is_one(Fixture *fx, gconstpointer data)
{
	start_with(fx, ID);
	axis_test_plugins_set(fx, ID, "do", "segv");
	g_assert_cmpint(purge(), ==, AXIS_PLUGIN_GUARD_HELD);
	axis_test_db_exec(fx->db, "UPDATE plugin_hold SET released_at = now(), released_by = 'root'");
	g_assert_cmpint(purge(), ==, AXIS_PLUGIN_GUARD_PASS);
	axis_test_plugins_put(fx, SECOND);
	g_assert_cmpint(axis_test_plugins_enable(fx, SECOND), ==, AXIS_PLUGIN_ACTIVE);
	axis_test_plugins_set(fx, SECOND, "do", "segv");
	g_assert_cmpint(purge(), ==, AXIS_PLUGIN_GUARD_HELD);
	query_is(fx, "SELECT string_agg(plugin_id, ' ') FROM plugin_hold WHERE released_at IS NULL", SECOND);
}

/* A hold ends when it is answered, and when the plugin is switched off. */
static void
test_hold_ends(Fixture *fx, gconstpointer data)
{
	start_with(fx, ID);
	axis_test_plugins_set(fx, ID, "do", "segv");
	g_assert_cmpint(purge(), ==, AXIS_PLUGIN_GUARD_HELD);
	axis_test_plugins_set(fx, ID, "do", "");
	g_assert_true(axis_plugin_manager_retry(fx->manager, ID, FALSE, NULL));
	g_assert_cmpint(purge(), ==, AXIS_PLUGIN_GUARD_PASS);
	query_is(fx, "SELECT count(*) FROM plugin_hold", "0");
	axis_test_plugins_set(fx, ID, "do", "segv");
	g_assert_cmpint(purge(), ==, AXIS_PLUGIN_GUARD_HELD);
	g_assert_true(axis_plugin_manager_disable(fx->manager, ID, NULL));
	query_is(fx, "SELECT count(*) FROM plugin_hold", "0");
}

static void
refuse_writes(Fixture *fx, gboolean refuse)
{
	if (refuse) {
		axis_test_db_exec(fx->db, "CREATE OR REPLACE FUNCTION test_refuse() RETURNS trigger LANGUAGE plpgsql AS"
			" 'BEGIN RAISE EXCEPTION ''the disk is full''; END'");
		axis_test_db_exec(fx->db, "CREATE TRIGGER test_refuse BEFORE INSERT OR UPDATE ON plugin FOR EACH ROW EXECUTE FUNCTION"
			" test_refuse()");
	} else {
		axis_test_db_exec(fx->db, "DROP TRIGGER test_refuse ON plugin");
	}
}

/* An approval, or a switching off, that cannot be stored leaves what is
 * guarded guarded. */
static void
test_unstored_change(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisPluginView) view = NULL;
	g_autoptr(GError) error = NULL;

	start_with(fx, ID);
	axis_test_plugins_set(fx, ID, "do", "deny");
	view = axis_plugin_manager_get(fx->manager, ID);
	refuse_writes(fx, TRUE);
	g_assert_false(axis_plugin_manager_enable(fx->manager, ID, view->sha256, "root", &error));
	g_assert_nonnull(error);
	g_assert_cmpint(purge(), ==, AXIS_PLUGIN_GUARD_DENIED);
	g_clear_error(&error);
	g_assert_false(axis_plugin_manager_disable(fx->manager, ID, &error));
	g_assert_cmpint(purge(), ==, AXIS_PLUGIN_GUARD_HELD);
	refuse_writes(fx, FALSE);
	g_assert_true(axis_plugin_manager_retry(fx->manager, ID, FALSE, NULL));
	g_assert_cmpint(purge(), ==, AXIS_PLUGIN_GUARD_DENIED);
	/* Its file was changed, so it is not running: the approval that fails
	 * does not take what it guards out of guard. */
	replace_file(fx);
	axis_plugin_manager_rescan(fx->manager);
	g_assert_cmpint(purge(), ==, AXIS_PLUGIN_GUARD_HELD);
	axis_plugin_view_free(g_steal_pointer(&view));
	view = axis_plugin_manager_get(fx->manager, ID);
	refuse_writes(fx, TRUE);
	g_assert_false(axis_plugin_manager_enable(fx->manager, ID, view->sha256, "root", NULL));
	refuse_writes(fx, FALSE);
	g_assert_cmpint(purge(), ==, AXIS_PLUGIN_GUARD_HELD);
	g_assert_true(axis_plugin_manager_disable(fx->manager, ID, NULL));
	g_assert_cmpint(purge(), ==, AXIS_PLUGIN_GUARD_PASS);
}

/* A quarantine that the database did not take outlives the process. */
static void
test_unstored_quarantine(Fixture *fx, gconstpointer data)
{
	start_with(fx, ID);
	axis_test_plugins_set(fx, ID, "do", "segv");
	refuse_writes(fx, TRUE);
	g_assert_cmpint(purge(), ==, AXIS_PLUGIN_GUARD_HELD);
	axis_test_plugins_stop(fx);
	/* Not at the next start either. */
	axis_test_plugins_start(fx);
	g_assert_cmpint(axis_test_plugins_state(fx, ID), ==, AXIS_PLUGIN_QUARANTINED);
	axis_test_plugins_stop(fx);
	refuse_writes(fx, FALSE);
	axis_test_plugins_start(fx);
	g_assert_cmpint(axis_test_plugins_state(fx, ID), ==, AXIS_PLUGIN_QUARANTINED);
	query_is(fx, "SELECT quarantined FROM plugin", "t");
	/* Until a person says so, and then for good. */
	axis_test_plugins_set(fx, ID, "do", "");
	g_assert_true(axis_plugin_manager_retry(fx->manager, ID, FALSE, NULL));
	restart(fx);
	g_assert_cmpint(axis_test_plugins_state(fx, ID), ==, AXIS_PLUGIN_ACTIVE);
}

/* A fault in deactivate() while Axis stops is not forgotten. */
static void
test_stop_fault(Fixture *fx, gconstpointer data)
{
	start_with(fx, ID);
	/* Set while it is off: saving it would be a stop of its own. */
	g_assert_true(axis_plugin_manager_disable(fx->manager, ID, NULL));
	axis_test_plugins_set(fx, ID, "do-deactivate", "segv");
	g_assert_cmpint(axis_test_plugins_enable(fx, ID), ==, AXIS_PLUGIN_ACTIVE);
	restart(fx);
	g_assert_cmpint(axis_test_plugins_state(fx, ID), ==, AXIS_PLUGIN_QUARANTINED);
}

static gpointer
event_thread(gpointer data)
{
	g_autofree gchar *said = NULL;

	(void)axis_plugin_manager_test(((Fixture *)data)->manager, ID, "download.finished", &said, NULL);
	return NULL;
}

/* Taken out of service by a fault in one call, it is out of service in all:
 * the script another call of it runs is ended, as when a person switches it
 * off, and that call acts no more. */
static void
test_fault_ends_others(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *folder = g_dir_make_tmp("axis-fault-ends-XXXXXX", NULL);
	g_autofree gchar *begun = g_build_filename(folder, "begun", NULL);
	g_autofree gchar *went_on = g_build_filename(folder, "went-on", NULL);
	g_autofree gchar *text = g_strdup_printf(": >> '%s'; sleep 4; : >> '%s'\n", begun, went_on);
	GThread *thread;
	gint64 start;
	guint i;

	axis_test_plugins_write(fx, "scripts/long.sh", text, 0644);
	start_with(fx, ID);
	axis_test_plugins_set(fx, ID, "argument", folder);
	axis_test_plugins_set(fx, ID, "script", "long.sh");
	axis_test_plugins_set(fx, ID, "timeout", "60");
	axis_test_plugins_set(fx, ID, "do-event", "script");
	axis_test_plugins_set(fx, ID, "do", "grab.before=segv");
	thread = g_thread_new("event", event_thread, fx);
	for (i = 0; i < 500 && !g_file_test(begun, G_FILE_TEST_EXISTS); i++)
		g_usleep(10000);
	g_assert_true(g_file_test(begun, G_FILE_TEST_EXISTS));
	start = g_get_monotonic_time();
	{
		g_auto(AxisPluginDecision) decision = { 0 };

		axis_plugin_ask("grab.before", &decision, NULL);
	}
	g_assert_cmpint(axis_test_plugins_state(fx, ID), ==, AXIS_PLUGIN_FAULTED);
	g_thread_join(thread);
	g_assert_cmpint(g_get_monotonic_time() - start, <, 3 * G_USEC_PER_SEC);
	g_usleep(4500000);
	g_assert_false(g_file_test(went_on, G_FILE_TEST_EXISTS));
	(void)g_unlink(begun);
	(void)g_rmdir(folder);
}

/* Others' lost threads are not its fault. */
static void
test_no_threads(Fixture *fx, gconstpointer data)
{
	start_with(fx, ID);
	axis_plugin_thread_set_max_lost(0);
	axis_test_plugins_set(fx, ID, "lines", "x");
	axis_plugin_thread_set_max_lost(axis_plugin_thread_get_lost(NULL) + AXIS_PLUGIN_MAX_LOST);
	g_assert_cmpint(axis_test_plugins_state(fx, ID), ==, AXIS_PLUGIN_NOT_STARTED);
	query_is(fx, "SELECT quarantined FROM plugin", "f");
	g_assert_cmpint(purge(), ==, AXIS_PLUGIN_GUARD_HELD);
	g_assert_true(axis_plugin_manager_retry(fx->manager, ID, FALSE, NULL));
	g_assert_cmpint(axis_test_plugins_state(fx, ID), ==, AXIS_PLUGIN_ACTIVE);
}

static gpointer
purge_thread(gpointer data)
{
	return GINT_TO_POINTER(purge());
}

/* One that hangs, asked by many at once, does not use up what all have. */
static void
test_one_hangs(Fixture *fx, gconstpointer data)
{
	GThread *threads[40];
	guint lost = axis_plugin_thread_get_lost(NULL);
	guint i;

	start_with(fx, ID);
	axis_test_plugins_put(fx, SECOND);
	g_assert_cmpint(axis_test_plugins_enable(fx, SECOND), ==, AXIS_PLUGIN_ACTIVE);
	axis_test_plugins_set(fx, ID, "do", "hang");
	for (i = 0; i < G_N_ELEMENTS(threads); i++)
		threads[i] = g_thread_new("purge", purge_thread, NULL);
	for (i = 0; i < G_N_ELEMENTS(threads); i++)
		g_assert_cmpint(GPOINTER_TO_INT(g_thread_join(threads[i])), ==, AXIS_PLUGIN_GUARD_HELD);
	g_assert_cmpuint(axis_plugin_thread_get_lost(NULL) - lost, <=, 10);
	g_assert_true(axis_plugin_manager_disable(fx->manager, ID, NULL));
	axis_test_plugins_set(fx, SECOND, "do", "deny");
	g_assert_cmpint(purge(), ==, AXIS_PLUGIN_GUARD_DENIED);
}

/* What was replaced faults late: it is not what is there now. */
static void
test_old_version(Fixture *fx, gconstpointer data)
{
	GThread *thread;

	start_with(fx, ID);
	axis_test_plugins_set(fx, ID, "do", "late-segv");
	thread = g_thread_new("purge", purge_thread, NULL);
	g_usleep(300000);
	axis_test_plugins_set(fx, ID, "do", "");
	g_assert_cmpint(axis_test_plugins_state(fx, ID), ==, AXIS_PLUGIN_ACTIVE);
	(void)g_thread_join(thread);
	g_usleep(9000000);
	g_assert_cmpint(axis_test_plugins_state(fx, ID), ==, AXIS_PLUGIN_ACTIVE);
	query_is(fx, "SELECT quarantined FROM plugin", "f");
}

/* It was switched on anew between the look at who is asked and its turn: what
 * was asked is not what is there now, and nobody has answered for it.  The
 * first one asked is kept in its call by a row of its data that the test
 * holds on a connection of its own (it writes what it was asked first, and a
 * wait in the database is allowed for), and the second is started anew while
 * it waits: a plugin that slept a second left too little of it on a busy
 * machine. */
static void
test_other_epoch(Fixture *fx, gconstpointer data)
{
	PGconn *holder;
	PGresult *result;
	GThread *thread;
	guint i;

	start_with(fx, ID);
	axis_test_plugins_put(fx, SECOND);
	axis_plugin_manager_rescan(fx->manager);
	g_assert_cmpint(axis_test_plugins_enable(fx, SECOND), ==, AXIS_PLUGIN_ACTIVE);
	/* (Asked once, it has the row of what it was asked.) */
	g_assert_cmpint(purge(), ==, AXIS_PLUGIN_GUARD_PASS);
	holder = PQconnectdb(axis_test_db_get_url(fx->db));
	g_assert_cmpint(PQstatus(holder), ==, CONNECTION_OK);
	result = PQexec(holder, "BEGIN; SELECT 1 FROM plugin_data WHERE plugin_id = '" ID "' AND key = 'asked' FOR UPDATE");
	g_assert_cmpint(PQresultStatus(result), ==, PGRES_TUPLES_OK);
	g_assert_cmpint(PQntuples(result), ==, 1);
	PQclear(result);
	thread = g_thread_new("purge", purge_thread, NULL);
	for (i = 0; i < 6000; i++) {
		g_autofree gchar *waits = axis_test_db_query(fx->db, "SELECT count(*) > 0 FROM pg_stat_activity WHERE"
			" datname = current_database() AND wait_event_type = 'Lock'");

		if (g_strcmp0(waits, "t") == 0)
			break;
		g_usleep(10000);
	}
	g_assert_cmpuint(i, <, 6000);
	/* Takes it off and on again, as any change of its settings does. */
	axis_test_plugins_set(fx, SECOND, "do", "");
	g_assert_cmpint(axis_test_plugins_state(fx, SECOND), ==, AXIS_PLUGIN_ACTIVE);
	PQclear(PQexec(holder, "ROLLBACK"));
	PQfinish(holder);
	g_assert_cmpint(GPOINTER_TO_INT(g_thread_join(thread)), ==, AXIS_PLUGIN_GUARD_HELD);
	g_assert_cmpint(purge(), ==, AXIS_PLUGIN_GUARD_PASS);
}

/* The database stalls while a guard asks it something: held, and the plugin
 * has done nothing wrong. */
static void
test_database_stall(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisDbConn *conn;

	start_with(fx, ID);
	axis_test_plugins_set(fx, ID, "do", "data");
	g_assert_cmpint(purge(), ==, AXIS_PLUGIN_GUARD_PASS);
	conn = axis_db_pool_acquire(fx->pool, &error);
	g_assert_true(axis_db_conn_exec(conn, "BEGIN", 0, NULL, NULL, &error));
	g_assert_true(axis_db_conn_exec(conn, "LOCK TABLE plugin_data IN ACCESS EXCLUSIVE MODE", 0, NULL, NULL, &error));
	g_assert_no_error(error);
	{
		GThread *thread = g_thread_new("purge", purge_thread, NULL);

		/* Past the call's own two seconds, within what the database is
		 * given: the call is waited for, and answers. */
		g_usleep(4 * G_USEC_PER_SEC);
		g_assert_true(axis_db_conn_exec(conn, "ROLLBACK", 0, NULL, NULL, &error));
		g_assert_cmpint(GPOINTER_TO_INT(g_thread_join(thread)), ==, AXIS_PLUGIN_GUARD_PASS);
	}
	axis_db_pool_release(fx->pool, conn);
	g_assert_cmpint(axis_test_plugins_state(fx, ID), ==, AXIS_PLUGIN_ACTIVE);
	query_is(fx, "SELECT quarantined FROM plugin", "f");
	g_usleep(500000);
	g_assert_cmpint(purge(), ==, AXIS_PLUGIN_GUARD_PASS);
}

/* A database that does not answer for longer than the call's allowance: the
 * call is given up then, not waited for as long as the database stalls; and
 * the plugin, which only waited for the database, stays in service. */
static void
test_database_stall_long(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisDbConn *conn;
	gint64 start;
	guint before = 0;

	start_with(fx, ID);
	/* (Calls that earlier tests gave up may still be ending.) */
	(void)axis_plugin_thread_get_lost(&before);
	axis_test_plugins_set(fx, ID, "do", "data");
	conn = axis_db_pool_acquire(fx->pool, &error);
	g_assert_true(axis_db_conn_exec(conn, "BEGIN", 0, NULL, NULL, &error));
	g_assert_true(axis_db_conn_exec(conn, "LOCK TABLE plugin_data IN ACCESS EXCLUSIVE MODE", 0, NULL, NULL, &error));
	start = g_get_monotonic_time();
	{
		GThread *thread = g_thread_new("purge", purge_thread, NULL);

		g_assert_cmpint(GPOINTER_TO_INT(g_thread_join(thread)), ==, AXIS_PLUGIN_GUARD_HELD);
	}
	g_assert_cmpint(g_get_monotonic_time() - start, <, (AXIS_PLUGIN_DECIDE_MS + AXIS_PLUGIN_DATABASE_MS + 3000) * 1000);
	g_assert_true(axis_db_conn_exec(conn, "ROLLBACK", 0, NULL, NULL, &error));
	axis_db_pool_release(fx->pool, conn);
	g_assert_cmpint(axis_test_plugins_state(fx, ID), ==, AXIS_PLUGIN_ACTIVE);
	query_is(fx, "SELECT quarantined FROM plugin", "f");
	g_assert_cmpint(purge(), ==, AXIS_PLUGIN_GUARD_PASS);
	/* The call that was given up ends once the database answers. */
	{
		guint running = before + 1;
		guint i;

		for (i = 0; i < 500 && running > before; i++) {
			(void)axis_plugin_thread_get_lost(&running);
			g_usleep(10000);
		}
		g_assert_cmpuint(running, <=, before);
	}
}

/* One that keeps asking the database is not excused for ever: past its time
 * and the database's, it is taken out of service, and asks no more. */
static void
test_database_loop(Fixture *fx, gconstpointer data)
{
	gint64 start;
	guint said = axis_test_log_count(G_LOG_LEVEL_MASK, "*data_get was refused*");

	start_with(fx, ID);
	axis_test_plugins_set(fx, ID, "do", "db-loop");
	start = g_get_monotonic_time();
	g_assert_cmpint(purge(), ==, AXIS_PLUGIN_GUARD_HELD);
	g_assert_cmpint(g_get_monotonic_time() - start, >=, AXIS_PLUGIN_DECIDE_MS * 1000);
	g_assert_cmpint(g_get_monotonic_time() - start, <, (AXIS_PLUGIN_DECIDE_MS + AXIS_PLUGIN_DATABASE_MS + 3000) * 1000);
	g_assert_cmpint(axis_test_plugins_state(fx, ID), ==, AXIS_PLUGIN_FAULTED);
	query_is(fx, "SELECT quarantined FROM plugin", "t");
	g_usleep(300000);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "*data_get was refused*") - said, ==, 1);
}

/* What a plugin attaches to its thread's default context never runs on
 * Axis's main loop. */
static void
test_own_context(Fixture *fx, gconstpointer data)
{
	guint i;

	start_with(fx, ID);
	axis_test_plugins_set(fx, ID, "do", "async-source");
	g_assert_cmpint(purge(), ==, AXIS_PLUGIN_GUARD_PASS);
	for (i = 0; i < 50; i++) {
		(void)g_main_context_iteration(NULL, FALSE);
		g_usleep(2000);
	}
	g_assert_cmpint(axis_test_plugins_state(fx, ID), ==, AXIS_PLUGIN_ACTIVE);
}

/* A call that was given up acts no more: what it asks of Axis afterwards is
 * refused, and said once. */
static void
test_abandoned_acts_not(Fixture *fx, gconstpointer data)
{
	start_with(fx, ID);
	axis_test_plugins_set(fx, ID, "do", "late-write");
	g_assert_cmpint(purge(), ==, AXIS_PLUGIN_GUARD_HELD);
	g_assert_cmpint(axis_test_plugins_state(fx, ID), ==, AXIS_PLUGIN_FAULTED);
	g_usleep(3500000);
	query_is(fx, "SELECT count(*) FROM plugin_data WHERE key = 'late'", "0");
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "*data_set was refused: Axis stopped waiting*"), ==, 1);
}

/* A NULL where none may be is refused, and ends nothing. */
static void
test_nulls(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *text = NULL;

	start_with(fx, ID);
	axis_test_plugins_set(fx, ID, "do", "nulls");
	g_assert_cmpint(purge(), ==, AXIS_PLUGIN_GUARD_PASS);
	g_assert_true(axis_plugin_manager_test(fx->manager, ID, "download.finished", &text, NULL));
	g_assert_cmpint(axis_test_plugins_state(fx, ID), ==, AXIS_PLUGIN_ACTIVE);
}

/* An event of a call that was not made is neither failed nor lost. */
static void
test_refused_event(Fixture *fx, gconstpointer data)
{
	guint i;

	start_with(fx, ID);
	axis_test_db_exec(fx->db, "SELECT plugin_emit('download.finished', 'download:1', NULL, '{}')");
	axis_plugin_thread_set_max_lost(0);
	for (i = 0; i < 3; i++)
		(void)axis_plugin_manager_deliver(fx->manager);
	axis_plugin_thread_set_max_lost(axis_plugin_thread_get_lost(NULL) + AXIS_PLUGIN_MAX_LOST);
	query_is(fx, "SELECT state || attempts FROM plugin_delivery", "waiting0");
	(void)axis_test_plugins_deliver(fx);
	query_is(fx, "SELECT state || attempts FROM plugin_delivery", "done1");
}

/* What the database says of a row that it refuses names the row, which has
 * the secret in it. */
static void
test_secret_unstored(Fixture *fx, gconstpointer data)
{
	/* (The database shows the first characters of a column, and has the
	 * shorter names of it first.) */
	const gchar *names[3] = { "secret", "argument", NULL };
	const gchar *values[3] = { "hunter2-sk", "x", NULL };
	g_autoptr(GError) error = NULL;

	start_with(fx, ID);
	axis_test_db_exec(fx->db, "ALTER TABLE plugin ADD CONSTRAINT test_small CHECK (pg_column_size(settings) < 100)");
	values[1] = "a long line, so that the row is refused: a long line, so that the row is refused: a long line, so that it is";
	g_assert_false(axis_plugin_manager_set_settings(fx->manager, ID, names, values, &error));
	g_assert_null(strstr(error->message, "hunter2"));
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "*hunter2*"), ==, 0);
}

/* A built one before its source, whichever the alphabet has first. */
static void
test_built_first(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisPluginView) view = NULL;

	axis_test_plugins_put(fx, ID);
	axis_test_plugins_write(fx, ID ".c", "int x;\n", 0644);
	axis_test_plugins_start(fx);
	view = axis_plugin_manager_get(fx->manager, ID);
	g_assert_cmpstr(view->file, ==, ID ".so");
}

/* The object a source was compiled to is loaded only when it is the one that
 * was made: what somebody puts in its place is not. */
static void
test_cached_object(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *planted = g_build_filename(AXIS_TEST_PLUGINS, "test-ctor-crash.so", NULL);
	g_autofree gchar *bytes = NULL;
	g_autoptr(GDir) dir = NULL;
	const gchar *name;
	gsize length = 0;
	guint n = 0;

	if (!g_file_test("/usr/bin/gcc", G_FILE_TEST_IS_EXECUTABLE)) {
		g_test_skip("gcc is not installed");
		return;
	}
	axis_test_plugins_write(fx, "made.c", "#include <axis-plugin.h>\n"
		"AXIS_PLUGIN_DEFINE({ AXIS_PLUGIN_HEAD, \"made\", \"Made\", \"1\", \"AGPL-3.0-or-later\", \"\" });\n", 0644);
	axis_test_plugins_start(fx);
	g_assert_cmpint(axis_test_plugins_enable(fx, "made"), ==, AXIS_PLUGIN_ACTIVE);
	axis_test_plugins_stop(fx);
	g_assert_true(g_file_get_contents(planted, &bytes, &length, NULL));
	dir = g_dir_open(fx->data, 0, NULL);
	while ((name = g_dir_read_name(dir)) != NULL) {
		g_autofree gchar *path = g_build_filename(fx->data, name, NULL);

		if (!g_str_has_suffix(name, ".so"))
			continue;
		g_assert_true(g_file_set_contents(path, bytes, (gssize)length, NULL));
		n++;
	}
	g_assert_cmpuint(n, ==, 1);
	axis_test_plugins_start(fx);
	g_assert_cmpint(axis_test_plugins_state(fx, "made"), ==, AXIS_PLUGIN_ACTIVE);
	/* And without the folder at all. */
	axis_test_plugins_stop(fx);
	axis_test_db_exec(fx->db, "UPDATE plugin SET about = about - 'object_sha256'");
	axis_test_plugins_start(fx);
	g_assert_cmpint(axis_test_plugins_state(fx, "made"), ==, AXIS_PLUGIN_ACTIVE);
}

/* --no-plugins is the way out when nothing else starts. */
static void
test_safe_journal(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *journal = g_build_filename(fx->data, "journal", NULL);

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "plugins: *");
	g_assert_cmpint(g_mkdir(journal, 0700), ==, 0);
	fx->safe = TRUE;
	axis_test_plugins_start(fx);
	axis_test_plugins_stop(fx);
	fx->safe = FALSE;
	g_assert_cmpint(g_rmdir(journal), ==, 0);
}

/* What was delivered does not pile up, whatever makes events. */
static void
test_caps(Fixture *fx, gconstpointer data)
{
	guint i;

	start_with(fx, ID);
	axis_test_db_exec(fx->db, "INSERT INTO plugin_event (event, entity, fields) SELECT 'system.login-failed', 'x', '{}' FROM"
		" generate_series(1, 20200)");
	axis_test_db_exec(fx->db, "INSERT INTO plugin_delivery (event_id, plugin_id, entity, state, finished_at) SELECT id,"
		" 'test-plain', 'x', 'done', now() FROM plugin_event");
	axis_test_db_exec(fx->db, "INSERT INTO plugin_run (plugin_id, event_id, event, what, elapsed_ms, result, exit_status, output)"
		" SELECT 'test-plain', n::text, 'x', 'x', 1, 'x', 0, '' FROM generate_series(1, 5200) n");
	axis_plugin_manager_start(fx->manager);
	for (i = 0; i < 200; i++) {
		g_autofree gchar *n = axis_test_db_query(fx->db, "SELECT count(*) FROM plugin_run");

		if (strcmp(n, "5000") == 0)
			break;
		g_usleep(50000);
	}
	query_is(fx, "SELECT count(*) FROM plugin_run", "5000");
	query_is(fx, "SELECT count(*) <= 20010 FROM plugin_delivery", "t");
}

/* A plugin's request with a method that is not GET, POST or PUT is not sent;
 * one with PUT is, with its body and header. */
static void
test_http_put(Fixture *fx, gconstpointer data)
{
	AxisTestPlex *plex = axis_test_plex_new();
	g_autofree gchar *base = axis_test_plex_base(plex);
	g_autofree gchar *url = g_strconcat(base, "/send/1", NULL);
	g_autoptr(GBytes) answer = g_bytes_new_static("done", 4);
	g_autofree gchar *said = NULL;
	g_autofree gchar *header = NULL;
	g_autoptr(GPtrArray) requests = NULL;

	axis_test_plex_route_full(plex, "/send/1", 200, "text/plain", answer, NULL);
	start_with(fx, ID);
	axis_test_plugins_set(fx, ID, "do", "http-method:PUT");
	axis_test_plugins_set(fx, ID, "argument", url);
	g_assert_true(axis_plugin_manager_test(fx->manager, ID, "download.finished", &said, NULL));
	g_assert_cmpstr(said, ==, "200|done|-");
	requests = axis_test_plex_requests(plex);
	g_assert_cmpuint(requests->len, ==, 1);
	g_assert_true(g_str_has_prefix(g_ptr_array_index(requests, 0), "PUT /send/1\n"));
	g_assert_nonnull(strstr(g_ptr_array_index(requests, 0), "\n\na body\n"));
	header = axis_test_plex_last_header(plex, "/send/1", "X-Test-Key");
	g_assert_cmpstr(header, ==, "the-value");
	axis_test_plex_free(plex);
}

static void
test_http_other_method(Fixture *fx, gconstpointer data)
{
	static const gchar *const methods[] = { "DELETE", "PATCH", "HEAD", "put", "OPTIONS" };
	AxisTestPlex *plex = axis_test_plex_new();
	g_autofree gchar *base = axis_test_plex_base(plex);
	g_autofree gchar *url = g_strconcat(base, "/send/1", NULL);
	guint i;

	axis_test_plex_standard(plex);
	start_with(fx, ID);
	axis_test_plugins_set(fx, ID, "argument", url);
	for (i = 0; i < G_N_ELEMENTS(methods); i++) {
		g_autofree gchar *what = g_strconcat("http-method:", methods[i], NULL);
		g_autofree gchar *said = NULL;

		axis_test_plugins_set(fx, ID, "do", what);
		g_assert_true(axis_plugin_manager_test(fx->manager, ID, "download.finished", &said, NULL));
		g_assert_cmpstr(said, ==, "0|-|The method is not GET, POST or PUT.");
	}
	g_assert_cmpuint(axis_test_plex_n_requests(plex), ==, 0);
	axis_test_plex_free(plex);
}

/* A plugin that holds the most values it may can still change one it has,
 * and is refused only a new one. */
static void
test_data_at_the_cap(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *said = NULL;

	start_with(fx, ID);
	g_assert_true(axis_plugin_manager_test(fx->manager, ID, "download.finished", &said, NULL));
	axis_test_db_exec(fx->db, "INSERT INTO plugin_data (plugin_id, key, value) SELECT 'test-plain', 'filler-' || n, 'old'"
		" FROM generate_series(1, 10000 - (SELECT count(*) FROM plugin_data WHERE plugin_id = 'test-plain')) n");
	query_is(fx, "SELECT count(*) FROM plugin_data WHERE plugin_id = 'test-plain'", "10000");

	axis_test_plugins_set(fx, ID, "do-event", "data-set:filler-1=changed");
	g_clear_pointer(&said, g_free);
	g_assert_true(axis_plugin_manager_test(fx->manager, ID, "download.finished", &said, NULL));
	query_is(fx, "SELECT value FROM plugin_data WHERE key = 'filler-1'", "changed");

	axis_test_plugins_set(fx, ID, "do-event", "data-set:brand-new=x");
	g_clear_pointer(&said, g_free);
	g_assert_true(axis_plugin_manager_test(fx->manager, ID, "download.finished", &said, NULL));
	query_is(fx, "SELECT count(*) FROM plugin_data WHERE key = 'brand-new'", "0");
	query_is(fx, "SELECT count(*) FROM plugin_data WHERE plugin_id = 'test-plain'", "10000");
}

/* A value written under "tmp:" is stamped when it is written, and is removed
 * seven days after, by the prune.  The age is set in the database: no clock,
 * no wait. */
static void
test_data_tmp_expires(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *said = NULL;

	start_with(fx, ID);
	axis_test_plugins_set(fx, ID, "do-event", "data-set:tmp:settled:41=1,2");
	g_assert_true(axis_plugin_manager_test(fx->manager, ID, "download.finished", &said, NULL));
	query_is(fx, "SELECT value FROM plugin_data WHERE key = 'tmp:settled:41'", "1,2");
	/* Stamped by the write. */
	query_is(fx, "SELECT written_at > now() - interval '1 hour' FROM plugin_data WHERE key = 'tmp:settled:41'", "t");
	axis_test_db_exec(fx->db, "INSERT INTO plugin_data (plugin_id, key, value, written_at) VALUES"
		"('test-plain', 'tmp:old', 'x', now() - interval '7 days 1 hour'),"
		"('test-plain', 'tmp:recent', 'x', now() - interval '6 days 23 hours'),"
		"('test-plain', 'tmp', 'x', now() - interval '30 days'),"
		"('test-plain', 'xtmp:old', 'x', now() - interval '30 days')");
	axis_plugin_deliver_prune(fx->manager);
	query_is(fx, "SELECT string_agg(key, ',' ORDER BY key) FROM plugin_data WHERE plugin_id = 'test-plain'"
		" AND key LIKE '%tmp%'", "tmp,tmp:recent,tmp:settled:41,xtmp:old");
	/* Written again, a value that is old is new. */
	axis_test_db_exec(fx->db, "UPDATE plugin_data SET written_at = now() - interval '8 days' WHERE key = 'tmp:settled:41'");
	axis_test_plugins_set(fx, ID, "do-event", "data-set:tmp:settled:41=3");
	g_clear_pointer(&said, g_free);
	g_assert_true(axis_plugin_manager_test(fx->manager, ID, "download.finished", &said, NULL));
	axis_plugin_deliver_prune(fx->manager);
	query_is(fx, "SELECT value FROM plugin_data WHERE key = 'tmp:settled:41'", "3");
}

/* A value of its own, old as it is, is kept: only "tmp:" passes. */
static void
test_data_own_kept(Fixture *fx, gconstpointer data)
{
	start_with(fx, ID);
	axis_test_db_exec(fx->db, "INSERT INTO plugin_data (plugin_id, key, value, written_at) VALUES"
		"('test-plain', 'settled:41', 'x', now() - interval '400 days'),"
		"('test-plain', 'last-seen', 'y', now() - interval '40 days')");
	axis_plugin_deliver_prune(fx->manager);
	query_is(fx, "SELECT count(*) FROM plugin_data WHERE key IN ('settled:41', 'last-seen')", "2");
}

/* What was compiled for a version that is no longer approved goes. */
static void
test_old_objects(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *name = g_strconcat("0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef", ".so", NULL);
	g_autofree gchar *old = g_build_filename(fx->data, name, NULL);
	g_autofree gchar *other = g_build_filename(fx->data, "other.so", NULL);

	g_assert_true(g_file_set_contents(old, "x", 1, NULL));
	g_assert_true(g_file_set_contents(other, "x", 1, NULL));
	axis_test_plugins_start(fx);
	g_assert_false(g_file_test(old, G_FILE_TEST_EXISTS));
	g_assert_true(g_file_test(other, G_FILE_TEST_EXISTS));
}

static void
test_prefix(void)
{
	static const struct
	{
		const gchar *self;
		const gchar *path;
	} cases[] = {
		{ "/usr/bin/axisd", "/usr/lib/axis/plugins" }, { "/usr/local/bin/axisd", "/usr/local/lib/axis/plugins" },
		{ "/opt/axis/bin/axisd", "/opt/axis/lib/axis/plugins" }, { "/src/build/axisd", "/usr/lib/axis/plugins" },
		{ NULL, "/usr/lib/axis/plugins" }
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autofree gchar *path = axis_plugin_installed(cases[i].self, AXIS_PLUGIN_BUILT_IN_DIR);

		g_assert_cmpstr(path, ==, cases[i].path);
	}
}

/* A file that was copied only in part, wherever it ends, and one whose headers
 * lie: never mapped. */
static void
test_cut_short(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *from = g_build_filename(AXIS_TEST_PLUGINS, ID ".so", NULL);
	g_autofree gchar *bytes = NULL;
	gsize length = 0;
	guint i;

	g_assert_true(g_file_get_contents(from, &bytes, &length, NULL));
	axis_test_plugins_start(fx);
	for (i = 1; i <= 23; i++) {
		g_autofree gchar *name = g_strdup_printf("cut%u.so", i);
		g_autofree gchar *id = g_strdup_printf("cut%u", i);
		g_autofree gchar *path = g_build_filename(fx->dir, name, NULL);
		g_autofree gchar *maps = NULL;
		g_autofree gchar *mapped = g_strdup_printf("axis-plugin-%s ", id);
		g_autofree gchar *copy = g_memdup2(bytes, length);

		if (i > 20)
			((guint8 *)copy)[i == 21 ? 54 : i == 22 ? 33 : 57] ^= 0x7f;
		g_assert_true(g_file_set_contents(path, copy, (gssize)(i > 20 ? length : length * i / 21), NULL));
		g_assert_cmpint(g_chmod(path, 0644), ==, 0);
		g_assert_cmpint(axis_test_plugins_enable(fx, id), ==, AXIS_PLUGIN_BROKEN);
		g_assert_true(g_file_get_contents("/proc/self/maps", &maps, NULL, NULL));
		g_assert_null(strstr(maps, mapped));
		g_assert_true(axis_plugin_manager_disable(fx->manager, id, NULL));
	}
}

/* With plugins not allowed at all, what one guards is known to be guarded. */
static void
test_any_guards(Fixture *fx, gconstpointer data)
{
	gboolean guards = TRUE;

	g_assert_true(axis_plugin_any_guards(fx->pool, &guards, NULL));
	g_assert_false(guards);
	start_with(fx, ID);
	g_assert_true(axis_plugin_any_guards(fx->pool, &guards, NULL));
	g_assert_true(guards);
	g_assert_true(axis_plugin_manager_disable(fx->manager, ID, NULL));
	g_assert_true(axis_plugin_any_guards(fx->pool, &guards, NULL));
	g_assert_false(guards);
}

static void
test_blocks(Fixture *fx, gconstpointer data)
{
	g_autoptr(GPtrArray) blocks = NULL;
	guint i;

	start_with(fx, ID);
	axis_test_plugins_set(fx, ID, "do", "blocks");
	blocks = axis_plugin_blocks("dashboard", NULL, "root");
	g_assert_cmpuint(blocks->len, >, 2);
	g_assert_cmpuint(blocks->len, <=, 20);
	for (i = 0; i < blocks->len; i++) {
		const AxisPluginBlock *block = g_ptr_array_index(blocks, i);

		g_assert_cmpstr(block->kind, !=, "script");
		if (strcmp(block->kind, "link") == 0)
			g_assert_cmpstr(block->b, ==, "/movies");
	}
	axis_test_plugins_set(fx, ID, "do", "segv");
	g_ptr_array_unref(blocks);
	blocks = axis_plugin_blocks("dashboard", NULL, "root");
	g_assert_cmpuint(blocks->len, ==, 0);
	g_assert_cmpint(axis_test_plugins_state(fx, ID), ==, AXIS_PLUGIN_FAULTED);
}

static void
test_provide(Fixture *fx, gconstpointer data)
{
	g_autoptr(GPtrArray) rows = NULL;
	g_autoptr(GError) error = NULL;

	start_with(fx, ID);
	g_assert_true(axis_plugin_provide(ID, "search", NULL, 5000, &rows, &error));
	g_assert_cmpuint(rows->len, ==, 3);
	g_clear_pointer(&rows, g_ptr_array_unref);
	axis_test_plugins_set(fx, ID, "do", "many");
	g_assert_true(axis_plugin_provide(ID, "search", NULL, 20000, &rows, &error));
	g_assert_cmpuint(rows->len, <=, 2001);
	g_clear_pointer(&rows, g_ptr_array_unref);
	axis_test_plugins_set(fx, ID, "do", "refuse");
	g_assert_false(axis_plugin_provide(ID, "search", NULL, 5000, &rows, &error));
	g_assert_nonnull(strstr(error->message, "does not want to"));
	g_clear_error(&error);
	axis_test_plugins_set(fx, ID, "do", "hang");
	g_assert_false(axis_plugin_provide(ID, "search", NULL, 200, &rows, &error));
	g_clear_error(&error);
	g_assert_false(axis_plugin_provide(ID, "search", NULL, 200, &rows, &error));
	g_assert_nonnull(strstr(error->message, "is not on"));
	g_clear_error(&error);
	g_assert_false(axis_plugin_provide("no-such", "search", NULL, 200, &rows, &error));
}

/* ── Delivery ───────────────────────────────────────────────────── */

static void
emit(Fixture *fx, const gchar *event, const gchar *entity, const gchar *fields)
{
	g_autofree gchar *sql = g_strdup_printf("SELECT plugin_emit('%s', '%s', NULL, '%s'::jsonb)", event, entity, fields);

	axis_test_db_exec(fx->db, sql);
}

static void
seen_is(Fixture *fx, const gchar *pattern)
{
	g_autofree gchar *seen = axis_test_plugins_data(fx, ID, "seen");

	if (!g_pattern_match_simple(pattern, seen))
		g_error("expected \"%s\", seen \"%s\"", pattern, seen);
}

static void
test_deliver(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *last = NULL;

	start_with(fx, ID);
	emit(fx, "download.finished", "download:1", "{\"release\": \"A \\\"b\\\"\", \"download_id\": 5, \"manual\": true,"
		" \"title\": null, \"odd\": [1, 2]}");
	g_assert_cmpuint(axis_test_plugins_deliver(fx), ==, 1);
	seen_is(fx, "download.finished#*/1;");
	last = axis_test_plugins_data(fx, ID, "last");
	g_assert_nonnull(strstr(last, "\"release\":\"A \\\"b\\\"\""));
	g_assert_nonnull(strstr(last, "\"download_id\":\"5\""));
	g_assert_nonnull(strstr(last, "\"manual\":\"true\""));
	g_assert_null(strstr(last, "\"title\""));
	query_is(fx, "SELECT state FROM plugin_delivery", "done");
	g_assert_cmpuint(axis_test_plugins_deliver(fx), ==, 0);
}

/* A delivery whose event is gone (no foreign key keeps it) is dropped, and
 * does not stand before every later one of its plugin. */
static void
test_event_gone(Fixture *fx, gconstpointer data)
{
	start_with(fx, ID);
	emit(fx, "download.finished", "download:1", "{}");
	axis_test_db_exec(fx->db, "DELETE FROM plugin_event");
	emit(fx, "download.finished", "download:2", "{}");
	g_assert_cmpuint(axis_test_plugins_deliver(fx), ==, 1);
	seen_is(fx, "download.finished#*/1;");
	query_is(fx, "SELECT count(*) FROM plugin_delivery", "1");
	query_is(fx, "SELECT state || ' ' || entity FROM plugin_delivery", "done download:2");
}

/* A hundred such in a row, and more: each look drops what it may, and none
 * of them is delivered as an event with no name. */
static void
test_events_gone(Fixture *fx, gconstpointer data)
{
	guint delivered = 0;
	guint i;

	start_with(fx, ID);
	axis_test_db_exec(fx->db, "SELECT plugin_emit('download.finished', 'download:' || n, NULL, '{}')"
		" FROM generate_series(1, 150) n");
	axis_test_db_exec(fx->db, "DELETE FROM plugin_event");
	emit(fx, "download.finished", "download:200", "{}");
	for (i = 0; i < 4; i++)
		delivered += axis_test_plugins_deliver(fx);
	g_assert_cmpuint(delivered, ==, 1);
	seen_is(fx, "download.finished#*/1;");
	query_is(fx, "SELECT state || ' ' || entity FROM plugin_delivery", "done download:200");
}

static void
test_unwanted(Fixture *fx, gconstpointer data)
{
	start_with(fx, ID);
	emit(fx, "no.such-event", "x:1", "{}");
	query_is(fx, "SELECT count(*) FROM plugin_event", "0");
	g_assert_true(axis_plugin_manager_disable(fx->manager, ID, NULL));
	emit(fx, "download.finished", "download:1", "{}");
	query_is(fx, "SELECT count(*) FROM plugin_event", "0");
}

/* The event is there exactly when the change is. */
static void
test_atomic(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisDbConn *conn;

	start_with(fx, ID);
	conn = axis_db_pool_acquire(fx->pool, &error);
	g_assert_true(axis_db_conn_begin(conn, &error));
	g_assert_true(axis_db_conn_exec(conn, "SELECT plugin_emit('download.finished', 'download:1', NULL, '{}')", 0, NULL,
		NULL, &error));
	g_assert_cmpuint(axis_test_plugins_deliver(fx), ==, 0);
	g_assert_true(axis_db_conn_rollback(conn, &error));
	g_assert_cmpuint(axis_test_plugins_deliver(fx), ==, 0);
	g_assert_true(axis_db_conn_begin(conn, &error));
	g_assert_true(axis_db_conn_exec(conn, "SELECT plugin_emit('download.finished', 'download:1', NULL, '{}')", 0, NULL,
		NULL, &error));
	g_assert_true(axis_db_conn_commit(conn, &error));
	axis_db_pool_release(fx->pool, conn);
	g_assert_cmpuint(axis_test_plugins_deliver(fx), ==, 1);
}

static guint replays;

static gboolean
replayed(AxisDbConn *conn, gpointer data, GError **error)
{
	replays++;
	return axis_db_conn_exec(conn, "SELECT plugin_emit('download.finished', 'download:1', NULL, '{}')", 0, NULL, NULL,
		error) && axis_db_conn_exec(conn, "SELECT 'plugin replay'", 0, NULL, NULL, error);
}

static void
test_replayed(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*");
	start_with(fx, ID);
	replays = 0;
	axis_db_test_fault("plugin replay", 0, 2, AXIS_DB_TEST_FAULT_REFUSE, "40001");
	g_assert_true(axis_db_pool_transact(fx->pool, "the test", replayed, NULL, &error));
	g_assert_no_error(error);
	axis_db_test_fault(NULL, 0, 0, AXIS_DB_TEST_FAULT_REFUSE, NULL);
	g_assert_cmpuint(replays, ==, 3);
	query_is(fx, "SELECT count(*) FROM plugin_event", "1");
	g_assert_cmpuint(axis_test_plugins_deliver(fx), ==, 1);
}

static void
test_retry(Fixture *fx, gconstpointer data)
{
	guint i;

	start_with(fx, ID);
	axis_test_plugins_set(fx, ID, "do", "retry");
	emit(fx, "download.finished", "download:1", "{}");
	emit(fx, "download.removed", "download:1", "{}");
	emit(fx, "download.finished", "download:2", "{}");
	for (i = 1; i <= AXIS_PLUGIN_ATTEMPTS; i++) {
		(void)axis_test_plugins_deliver(fx);
		/* Not again until its time. */
		g_assert_cmpuint(axis_test_plugins_deliver(fx), ==, 0);
		query_is(fx, "SELECT max(attempts) FROM plugin_delivery", (gchar[]){ (gchar)('0' + i), '\0' });
		/* The second event of the first download waits for the first. */
		if (i < AXIS_PLUGIN_ATTEMPTS)
			query_is(fx, "SELECT attempts FROM plugin_delivery d JOIN plugin_event e ON e.id = event_id"
				" WHERE event = 'download.removed'", "0");
		axis_test_db_exec(fx->db, "UPDATE plugin_delivery SET run_at = now() WHERE state = 'waiting'");
	}
	query_is(fx, "SELECT count(*) FROM plugin_delivery WHERE state = 'parked'", "2");
	query_is(fx, "SELECT DISTINCT result_text FROM plugin_delivery WHERE state = 'parked'", "Not now.");
	/* Given up, it lets the next go. */
	query_is(fx, "SELECT attempts > 0 FROM plugin_delivery d JOIN plugin_event e ON e.id = event_id"
		" WHERE event = 'download.removed'", "t");
	/* The same id at each delivery. */
	query_is(fx, "SELECT count(DISTINCT split_part(split_part(x, '#', 2), '/', 1)) FROM"
		" unnest(string_to_array((SELECT value FROM plugin_data WHERE key = 'seen'), ';')) x WHERE x LIKE"
		" 'download.finished#%'", "2");
}

static void
test_backoff(Fixture *fx, gconstpointer data)
{
	start_with(fx, ID);
	axis_test_plugins_set(fx, ID, "do", "retry");
	emit(fx, "download.finished", "download:1", "{}");
	(void)axis_test_plugins_deliver(fx);
	query_is(fx, "SELECT run_at - now() BETWEEN interval '5 seconds' AND interval '11 seconds' FROM plugin_delivery", "t");
}

static void
test_event_fault(Fixture *fx, gconstpointer data)
{
	start_with(fx, ID);
	axis_test_plugins_set(fx, ID, "do", data);
	emit(fx, "download.finished", "download:1", "{}");
	emit(fx, "download.finished", "download:2", "{}");
	(void)axis_test_plugins_deliver(fx);
	g_assert_cmpint(axis_test_plugins_state(fx, ID), ==, AXIS_PLUGIN_FAULTED);
	/* Both wait for it; new ones are not recorded.  Its own fault was an
	 * attempt, and the other was not begun. */
	query_is(fx, "SELECT count(*) FROM plugin_delivery WHERE state = 'waiting'", "2");
	query_is(fx, "SELECT string_agg(entity || ' ' || attempts, ',' ORDER BY entity) FROM plugin_delivery",
		"download:1 1,download:2 0");
	emit(fx, "download.finished", "download:3", "{}");
	query_is(fx, "SELECT count(*) FROM plugin_event", "2");
	axis_test_plugins_set(fx, ID, "do", "");
	g_assert_true(axis_plugin_manager_retry(fx->manager, ID, FALSE, NULL));
	axis_test_db_exec(fx->db, "UPDATE plugin_delivery SET run_at = now()");
	g_assert_cmpuint(axis_test_plugins_deliver(fx), ==, 2);
}

/* An event that makes it fault each time is parked in the end, as one it
 * refuses is: it does not come first again at each retry for ever. */
static void
test_fault_parked(Fixture *fx, gconstpointer data)
{
	guint i;

	start_with(fx, ID);
	axis_test_plugins_set(fx, ID, "do", "segv");
	emit(fx, "download.finished", "download:1", "{}");
	for (i = 1; i <= AXIS_PLUGIN_ATTEMPTS; i++) {
		(void)axis_test_plugins_deliver(fx);
		g_assert_cmpint(axis_test_plugins_state(fx, ID), ==, AXIS_PLUGIN_FAULTED);
		query_is(fx, "SELECT attempts FROM plugin_delivery", (gchar[]){ (gchar)('0' + i), '\0' });
		g_assert_true(axis_plugin_manager_retry(fx->manager, ID, FALSE, NULL));
		axis_test_db_exec(fx->db, "UPDATE plugin_delivery SET run_at = now() WHERE state = 'waiting'");
	}
	query_is(fx, "SELECT state FROM plugin_delivery", "parked");
	g_assert_cmpuint(axis_test_plugins_deliver(fx), ==, 0);
}

static void
test_two(Fixture *fx, gconstpointer data)
{
	axis_test_plugins_put(fx, "test-second");
	start_with(fx, ID);
	g_assert_cmpint(axis_test_plugins_enable(fx, "test-second"), ==, AXIS_PLUGIN_ACTIVE);
	axis_test_plugins_set(fx, ID, "do", "segv");
	emit(fx, "download.finished", "download:1", "{}");
	(void)axis_test_plugins_deliver(fx);
	/* One event, two deliveries, and one plugin's fault is its own. */
	query_is(fx, "SELECT count(*) FROM plugin_event", "1");
	query_is(fx, "SELECT state FROM plugin_delivery WHERE plugin_id = 'test-second'", "done");
	query_is(fx, "SELECT state FROM plugin_delivery WHERE plugin_id = 'test-plain'", "waiting");
}

static void
test_disabled_with_events(Fixture *fx, gconstpointer data)
{
	AxisPluginManager *was;

	start_with(fx, ID);
	emit(fx, "download.finished", "download:1", "{}");
	g_assert_true(axis_plugin_manager_disable(fx->manager, ID, NULL));
	g_assert_cmpuint(axis_test_plugins_deliver(fx), ==, 0);
	/* On again before they were cleared away: they are delivered. */
	g_assert_cmpint(axis_test_plugins_enable(fx, ID), ==, AXIS_PLUGIN_ACTIVE);
	g_assert_cmpuint(axis_test_plugins_deliver(fx), ==, 1);
	/* Gone from the database, with all that was its. */
	emit(fx, "download.finished", "download:2", "{}");
	was = fx->manager;	/* stopped, never freed */
	axis_test_plugins_stop(fx);
	axis_test_db_exec(fx->db, "DELETE FROM plugin");
	query_is(fx, "SELECT (SELECT count(*) FROM plugin_data) + (SELECT count(*) FROM plugin_subscription)", "0");
	/* Its deliveries at the next prune. */
	axis_plugin_deliver_prune(was);
	query_is(fx, "SELECT count(*) FROM plugin_delivery", "0");
}

/* What happens while Axis is down is told when it is up again. */
static void
test_kept_over_restart(Fixture *fx, gconstpointer data)
{
	start_with(fx, ID);
	axis_test_plugins_stop(fx);
	emit(fx, "download.finished", "download:1", "{}");
	axis_test_plugins_start(fx);
	g_assert_cmpuint(axis_test_plugins_deliver(fx), ==, 1);
}

static void
test_paused(Fixture *fx, gconstpointer data)
{
	start_with(fx, ID);
	emit(fx, "download.finished", "download:1", "{}");
	axis_plugin_manager_set_paused(fx->manager, TRUE);
	g_assert_cmpuint(axis_test_plugins_deliver(fx), ==, 0);
	axis_plugin_manager_set_paused(fx->manager, FALSE);
	g_assert_cmpuint(axis_test_plugins_deliver(fx), ==, 1);
}

static void
test_thread(Fixture *fx, gconstpointer data)
{
	guint i;

	start_with(fx, ID);
	axis_plugin_manager_start(fx->manager);
	emit(fx, "download.finished", "download:1", "{}");
	for (i = 0; i < 200; i++) {
		g_autofree gchar *seen = axis_test_plugins_data(fx, ID, "seen");

		if (strstr(seen, "download.finished") != NULL)
			break;
		g_usleep(50000);
	}
	seen_is(fx, "system.started#*download.finished#*");
	axis_test_plugins_stop(fx);
	seen_is(fx, "*system.stopping#*");
}

static void
test_note(Fixture *fx, gconstpointer data)
{
	guint i;

	axis_plugin_note("system.login-failed", "user", "nobody is there", NULL);
	start_with(fx, ID);
	axis_plugin_note("system.login-failed", "user", "a'b\"c\n", "address", "192.0.2.1", NULL);
	g_assert_cmpuint(axis_test_plugins_deliver(fx), ==, 1);
	query_is(fx, "SELECT fields->>'user' FROM plugin_event", "a'b\"c ");
	/* Bounded, however fast passwords are tried. */
	for (i = 0; i < 5000; i++)
		axis_plugin_note("system.login-failed", "user", "x", NULL);
	(void)axis_plugin_manager_deliver(fx->manager);
	query_is(fx, "SELECT count(*) <= 1001 FROM plugin_event", "t");
}

/* A trigger's trouble is not the change's. */
static void
test_emit_never_fails(Fixture *fx, gconstpointer data)
{
	start_with(fx, ID);
	axis_test_db_exec(fx->db, "ALTER TABLE plugin_event RENAME TO plugin_event_away");
	axis_test_db_exec(fx->db, "INSERT INTO setting (key, value) VALUES ('example.key', '1')");
	query_is(fx, "SELECT count(*) FROM setting WHERE key = 'example.key'", "1");
	axis_test_db_exec(fx->db, "ALTER TABLE plugin_event_away RENAME TO plugin_event");
}

static void
test_database_away(Fixture *fx, gconstpointer data)
{
	start_with(fx, ID);
	emit(fx, "download.finished", "download:1", "{}");
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*");
	axis_test_db_exec(fx->db, "ALTER TABLE plugin_delivery RENAME TO plugin_delivery_away");
	g_assert_cmpuint(axis_test_plugins_deliver(fx), ==, 0);
	axis_test_db_exec(fx->db, "ALTER TABLE plugin_delivery_away RENAME TO plugin_delivery");
	g_assert_cmpint(axis_test_plugins_state(fx, ID), ==, AXIS_PLUGIN_ACTIVE);
	g_assert_cmpuint(axis_test_plugins_deliver(fx), ==, 1);
}

static void
test_backlog(Fixture *fx, gconstpointer data)
{
	gint64 start;

	start_with(fx, ID);
	axis_test_db_exec(fx->db, "SELECT plugin_emit('download.finished', 'download:' || (i % 500), NULL, '{}') FROM"
		" generate_series(1, 100000) i");
	start = g_get_monotonic_time();
	/* A round of it takes its batch in a bounded time. */
	g_assert_cmpuint(axis_plugin_manager_deliver(fx->manager), ==, 20);
	g_assert_cmpint(g_get_monotonic_time() - start, <, 30 * G_USEC_PER_SEC);
}

/* With no plugin on, a change costs no row and no statement more. */
static void
test_free_when_off(Fixture *fx, gconstpointer data)
{
	guint before;

	axis_test_plugins_put(fx, ID);
	axis_test_plugins_start(fx);
	before = axis_db_pool_get_statements_sent(fx->pool);
	g_assert_true(axis_db_pool_exec(fx->pool, "INSERT INTO setting (key, value) VALUES ('example.key', '1')", 0, NULL, NULL,
		NULL));
	g_assert_cmpuint(axis_db_pool_get_statements_sent(fx->pool) - before, ==, 1);
	g_assert_cmpint(axis_plugin_guard("purge.before", "x:1", "x", NULL, NULL), ==, AXIS_PLUGIN_GUARD_PASS);
	{
		g_auto(AxisPluginDecision) decision = { 0 };

		axis_plugin_ask("grab.before", &decision, NULL);
	}
	g_assert_cmpuint(axis_db_pool_get_statements_sent(fx->pool) - before, ==, 1);
	query_is(fx, "SELECT count(*) FROM plugin_event", "0");
}

static void
test_test_button(Fixture *fx, gconstpointer data)
{
	const AxisPluginEventInfo *events;
	g_autofree gchar *text = NULL;
	g_autoptr(GError) error = NULL;
	guint n;
	guint i;

	start_with(fx, ID);
	events = axis_plugin_catalogue_events(&n);
	for (i = 0; i < n; i++) {
		g_autofree gchar *said = NULL;

		g_assert_true(axis_plugin_manager_test(fx->manager, ID, events[i].name, &said, &error));
		g_assert_nonnull(said);
	}
	{
		g_autofree gchar *last = axis_test_plugins_data(fx, ID, "last");

		g_assert_nonnull(strstr(last, "\"test\":true"));
	}
	query_is(fx, "SELECT count(*) FROM plugin_event", "0");
	g_assert_false(axis_plugin_manager_test(fx->manager, ID, "no.such-event", &text, &error));
	g_clear_error(&error);
	axis_test_plugins_set(fx, ID, "do", "segv");
	g_assert_true(axis_plugin_manager_test(fx->manager, ID, "download.finished", &text, &error));
	g_assert_nonnull(strstr(text, "SIGSEGV"));
	g_clear_pointer(&text, g_free);
	g_assert_false(axis_plugin_manager_test(fx->manager, ID, "download.finished", &text, &error));
}

/* ── All at once ────────────────────────────────────────────────── */

static gint storm_over;

static gpointer
storm_asks(gpointer data)
{
	while (!g_atomic_int_get(&storm_over)) {
		g_auto(AxisPluginDecision) decision = { 0 };

		axis_plugin_ask("search.query", &decision, "query", "q", NULL);
		(void)axis_plugin_guard("purge.before", "thing:1", "x", NULL, NULL);
	}
	return NULL;
}

static void
test_storm(Fixture *fx, gconstpointer data)
{
	static const gchar *const todo[] = { "", "set", "deny", "segv", "", "trap", "blocks", "nulls" };
	GThread *threads[16];
	guint i;

	axis_test_plugins_put(fx, "test-second");
	start_with(fx, ID);
	g_assert_cmpint(axis_test_plugins_enable(fx, "test-second"), ==, AXIS_PLUGIN_ACTIVE);
	axis_plugin_manager_start(fx->manager);
	g_atomic_int_set(&storm_over, 0);
	for (i = 0; i < G_N_ELEMENTS(threads); i++)
		threads[i] = g_thread_new("storm", storm_asks, NULL);
	for (i = 0; i < 16; i++) {
		axis_test_plugins_set(fx, i % 2 == 0 ? ID : "test-second", "do", todo[i % G_N_ELEMENTS(todo)]);
		emit(fx, "download.finished", "download:1", "{}");
		g_usleep(20000);
		(void)axis_plugin_manager_disable(fx->manager, ID, NULL);
		(void)axis_test_plugins_enable(fx, ID);
		axis_plugin_manager_rescan(fx->manager);
		(void)axis_plugin_manager_retry(fx->manager, "test-second", FALSE, NULL);
	}
	g_atomic_int_set(&storm_over, 1);
	for (i = 0; i < G_N_ELEMENTS(threads); i++)
		g_thread_join(threads[i]);
}

/* ── Everything at once ─────────────────────────────────────────── */

#define STRESS_THREADS 16

typedef struct
{
	Fixture *fx;
	gint     stop;  /* atomic */
	gint     asked; /* atomic */
} Stress;

static gpointer
stress_thread(gpointer data)
{
	static const gchar *const hooks[] = { "release.judge", "grab.before", "search.sources" };
	Stress *stress = data;
	guint n = 0;

	while (!g_atomic_int_get(&stress->stop)) {
		g_auto(AxisPluginDecision) decision = { 0 };
		g_autofree gchar *reason = NULL;
		g_autoptr(GPtrArray) blocks = NULL;
		g_autoptr(AxisPluginView) view = NULL;

		axis_plugin_ask(hooks[n % G_N_ELEMENTS(hooks)], &decision, "release", "x", "size_bytes", "1", NULL);
		/* The one whose plugin does not crash is always answered. */
		g_assert_true(decision.verdict == AXIS_PLUGIN_ALLOW || decision.verdict == AXIS_PLUGIN_DENY);
		if (n % 5 == 0)
			(void)axis_plugin_guard("purge.before", "recycle:1", "x", &reason, "file_path", "/x", NULL);
		if (n % 7 == 0)
			blocks = axis_plugin_blocks("dashboard", NULL, NULL);
		if (n % 3 == 0)
			view = axis_plugin_manager_get(stress->fx->manager, n % 2 == 0 ? "test-plain" : "test-second");
		g_atomic_int_inc(&stress->asked);
		n++;
	}
	return NULL;
}

/* Sixteen threads that ask, events that are delivered, and a person who
 * switches plugins off and on, changes their settings, crashes them, tries
 * them again and has the folder read again. */
static void
test_stress(Fixture *fx, gconstpointer data)
{
	GThread *threads[STRESS_THREADS];
	Stress stress;
	guint i;

	axis_test_plugins_put(fx, "test-plain");
	axis_test_plugins_put(fx, "test-second");
	axis_test_plugins_start(fx);
	g_assert_cmpint(axis_test_plugins_enable(fx, "test-plain"), ==, AXIS_PLUGIN_ACTIVE);
	g_assert_cmpint(axis_test_plugins_enable(fx, "test-second"), ==, AXIS_PLUGIN_ACTIVE);
	axis_plugin_manager_start(fx->manager);
	stress.fx = fx;
	stress.stop = 0;
	stress.asked = 0;
	for (i = 0; i < STRESS_THREADS; i++)
		threads[i] = g_thread_new("stress", stress_thread, &stress);
	for (i = 0; i < 24; i++) {
		g_autofree gchar *fields = g_strdup_printf("{\"download_id\": %u}", i);
		g_autofree gchar *entity = g_strdup_printf("download:%u", i % 4);
		g_autofree gchar *text = NULL;

		emit(fx, "download.finished", entity, fields);
		switch (i % 6) {
		case 0:
			g_assert_true(axis_plugin_manager_disable(fx->manager, "test-plain", NULL));
			break;
		case 1:
			(void)axis_test_plugins_enable(fx, "test-plain");
			break;
		case 2:
			axis_test_plugins_set(fx, "test-plain", "do", "segv");
			break;
		case 3:
			axis_plugin_manager_rescan(fx->manager);
			break;
		case 4:
			axis_test_plugins_set(fx, "test-plain", "do", "");
			break;
		default:
			(void)axis_plugin_manager_retry(fx->manager, "test-plain", FALSE, NULL);
			break;
		}
		g_usleep(60 * 1000);
	}
	g_atomic_int_set(&stress.stop, 1);
	for (i = 0; i < STRESS_THREADS; i++)
		g_thread_join(threads[i]);
	g_assert_cmpint(stress.asked, >, 100);
	/* The other one was never touched by any of it, and what was crashed
	 * can be had again. */
	g_assert_cmpint(axis_test_plugins_state(fx, "test-second"), ==, AXIS_PLUGIN_ACTIVE);
	axis_test_plugins_do(fx, "");
	g_assert_cmpint(axis_test_plugins_state(fx, "test-plain"), ==, AXIS_PLUGIN_ACTIVE);
}

int
main(
	int    argc,
	char **argv
){
	static const gchar *const activations[] = { "refuse", "literal-reason", "segv", "trap", "hang", "handlers",
		"bad-reason" };
	static const gchar *const faults[] = { "segv", "trap", "hang", "handlers", "mask",
		"set-then-segv" };
	static const gchar *const holds[] = { "segv", "trap", "hang", "nonsense", "missing", "changed", "quarantined",
		"refuse" };
	static const gchar *const event_faults[] = { "segv", "trap", "hang", "handlers" };
	guint i;

	umask(022);
	/* Each fault loses a thread, and all these are one process. */
	axis_plugin_thread_set_max_lost(10000);
	g_test_init(&argc, &argv, NULL);
	/* Scripts, compiles and trial loads run as in a daemon with the sandbox
	 * enforced, where this machine has it. */
	axis_test_sandbox_enforce();
#define ADD(path, func) AXIS_TEST_ADD_DB_CASE("/plugin-manager/" path, Fixture, NULL, func)
#define ADD_FOR(path, what, test_func) \
	{ \
		/* (AXIS_TEST_ADD_DB_CASE() keeps one case for each place it is written.) */ \
		static AxisTestDbCase each[32]; \
		AxisTestDbCase *one = &each[i]; \
		one->func = test_func; \
		one->data = what; \
		g_test_add(path, Fixture, one, axis_test_db_case_setup, axis_test_db_case_run, axis_test_db_case_teardown); \
	}
#define ADD_EACH(path, list, func) \
	for (i = 0; i < G_N_ELEMENTS(list); i++) { \
		g_autofree gchar *name = g_strconcat("/plugin-manager/" path "/", list[i], NULL); \
		ADD_FOR(name, list[i], func) \
	}
	ADD("hook/none", test_hook_none);
	for (i = 0; i < G_N_ELEMENTS(shapes); i++) {
		g_autofree gchar *name = g_strconcat("/plugin-manager/load/", shapes[i].name, NULL);

		ADD_FOR(name, &shapes[i], test_shape)
	}
	ADD("load/text-cleaned", test_text_cleaned);
	ADD("load/needed-path", test_needed_path);
	ADD("load/dynamic-two", test_dynamic_two);
	ADD("load/dynamic-away", test_dynamic_away);
	ADD("load/strings-away", test_strings_away);
	ADD("load/dynamic-tail", test_dynamic_tail);
	ADD("load/dynamic-where-loaded", test_dynamic_where_loaded);
	ADD("load/not-objects", test_not_objects);
	ADD("load/none", test_none);
	ADD("load/no-folder", test_no_folder);
	ADD("load/not-trusted", test_not_trusted);
	ADD("load/depends", test_depends);
	ADD("load/conflicts", test_conflicts);
	ADD("approve/off-by-default", test_off_by_default);
	ADD("approve/wrong-hash", test_wrong_hash);
	ADD("approve/changed-running", test_changed_running);
	ADD("approve/changed-restart", test_changed_restart);
	ADD("approve/file-gone", test_file_gone);
	ADD_EACH("activate", activations, test_activate);
	ADD("deactivate-faults", test_deactivate_faults);
	ADD("safe", test_safe);
	ADD("safe/settings", test_safe_settings);
	ADD("journal/count-resets", test_journal_count_resets);
	ADD("settings/all", test_settings);
	ADD("settings/secret", test_secret);
	ADD("settings/schema-changed", test_schema_changed);
	ADD("settings/at-once", test_settings_at_once);
	ADD("hook/each", test_hook_each);
	ADD("hook/chain", test_hook_chain);
	ADD_EACH("hook/fault", faults, test_hook_fault);
	ADD_EACH("hold", holds, test_hold);
	ADD("hold/deny", test_hold_deny);
	ADD("hold/unrecorded", test_hold_unrecorded);
	ADD("blocks", test_blocks);
	ADD("stopped-before", test_stopped_before);
	ADD("provide", test_provide);
	ADD("deliver/one", test_deliver);
	ADD("deliver/unwanted", test_unwanted);
	ADD("deliver/event-gone", test_event_gone);
	ADD("deliver/events-gone", test_events_gone);
	ADD("deliver/atomic", test_atomic);
	ADD("deliver/replayed", test_replayed);
	ADD("deliver/retry", test_retry);
	ADD("deliver/backoff", test_backoff);
	ADD_EACH("deliver/fault", event_faults, test_event_fault);
	ADD("deliver/fault-parked", test_fault_parked);
	ADD("deliver/two", test_two);
	ADD("deliver/disabled", test_disabled_with_events);
	ADD("deliver/kept-over-restart", test_kept_over_restart);
	ADD("deliver/paused", test_paused);
	ADD("deliver/thread", test_thread);
	ADD("deliver/note", test_note);
	ADD("deliver/emit-never-fails", test_emit_never_fails);
	ADD("deliver/database-away", test_database_away);
	ADD("deliver/backlog", test_backlog);
	ADD("deliver/free-when-off", test_free_when_off);
	ADD("test-button", test_test_button);
	ADD("storm", test_storm);
	ADD("stress", test_stress);
	AXIS_TEST_ADD_DB_CASE("/plugin-manager/review/guard-restart", Fixture, NULL, test_guard_restart);
	AXIS_TEST_ADD_DB_CASE("/plugin-manager/review/guard-flip", Fixture, NULL, test_guard_flip);
	AXIS_TEST_ADD_DB_CASE("/plugin-manager/review/guard-after-stop", Fixture, NULL, test_guard_after_stop);
	AXIS_TEST_ADD_DB_CASE("/plugin-manager/review/release-is-one", Fixture, NULL, test_release_is_one);
	AXIS_TEST_ADD_DB_CASE("/plugin-manager/review/hold-ends", Fixture, NULL, test_hold_ends);
	AXIS_TEST_ADD_DB_CASE("/plugin-manager/review/unstored-change", Fixture, NULL, test_unstored_change);
	AXIS_TEST_ADD_DB_CASE("/plugin-manager/review/unstored-quarantine", Fixture, NULL, test_unstored_quarantine);
	AXIS_TEST_ADD_DB_CASE("/plugin-manager/review/stop-fault", Fixture, NULL, test_stop_fault);
	AXIS_TEST_ADD_DB_CASE("/plugin-manager/review/fault-ends-others", Fixture, NULL, test_fault_ends_others);
	AXIS_TEST_ADD_DB_CASE("/plugin-manager/review/no-threads", Fixture, NULL, test_no_threads);
	AXIS_TEST_ADD_DB_CASE("/plugin-manager/review/one-hangs", Fixture, NULL, test_one_hangs);
	AXIS_TEST_ADD_DB_CASE("/plugin-manager/review/old-version", Fixture, NULL, test_old_version);
	AXIS_TEST_ADD_DB_CASE("/plugin-manager/review/database-loop", Fixture, NULL, test_database_loop);
	AXIS_TEST_ADD_DB_CASE("/plugin-manager/review/database-stall-long", Fixture, NULL, test_database_stall_long);
	AXIS_TEST_ADD_DB_CASE("/plugin-manager/review/abandoned-acts-not", Fixture, NULL, test_abandoned_acts_not);
	AXIS_TEST_ADD_DB_CASE("/plugin-manager/review/own-context", Fixture, NULL, test_own_context);
	AXIS_TEST_ADD_DB_CASE("/plugin-manager/review/other-epoch", Fixture, NULL, test_other_epoch);
	AXIS_TEST_ADD_DB_CASE("/plugin-manager/review/database-stall", Fixture, NULL, test_database_stall);
	AXIS_TEST_ADD_DB_CASE("/plugin-manager/review/nulls", Fixture, NULL, test_nulls);
	AXIS_TEST_ADD_DB_CASE("/plugin-manager/review/refused-event", Fixture, NULL, test_refused_event);
	AXIS_TEST_ADD_DB_CASE("/plugin-manager/review/secret-unstored", Fixture, NULL, test_secret_unstored);
	AXIS_TEST_ADD_DB_CASE("/plugin-manager/review/built-first", Fixture, NULL, test_built_first);
	AXIS_TEST_ADD_DB_CASE("/plugin-manager/review/cached-object", Fixture, NULL, test_cached_object);
	AXIS_TEST_ADD_DB_CASE("/plugin-manager/review/safe-journal", Fixture, NULL, test_safe_journal);
	AXIS_TEST_ADD_DB_CASE("/plugin-manager/review/any-guards", Fixture, NULL, test_any_guards);
	AXIS_TEST_ADD_DB_CASE("/plugin-manager/review/caps", Fixture, NULL, test_caps);
	AXIS_TEST_ADD_DB_CASE("/plugin-manager/review/old-objects", Fixture, NULL, test_old_objects);
	AXIS_TEST_ADD_DB_CASE("/plugin-manager/http/put", Fixture, NULL, test_http_put);
	AXIS_TEST_ADD_DB_CASE("/plugin-manager/http/other-method", Fixture, NULL, test_http_other_method);
	AXIS_TEST_ADD_DB_CASE("/plugin-manager/data/at-the-cap", Fixture, NULL, test_data_at_the_cap);
	AXIS_TEST_ADD_DB_CASE("/plugin-manager/data/tmp-expires", Fixture, NULL, test_data_tmp_expires);
	AXIS_TEST_ADD_DB_CASE("/plugin-manager/data/own-kept", Fixture, NULL, test_data_own_kept);
	g_test_add_func("/plugin-manager/review/prefix", test_prefix);
	AXIS_TEST_ADD_DB_CASE("/plugin-manager/review/cut-short", Fixture, NULL, test_cut_short);
	return g_test_run();
}
