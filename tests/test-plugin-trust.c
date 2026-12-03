/*
 * test-plugin-trust.c - which files are read, and which are not
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <fcntl.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <glib/gstdio.h>

#include "plugin/axis-plugin-trust.h"

typedef struct
{
	gchar *dir;
	gint   fd;
} Fixture;

static gchar *
in(Fixture *fx, const gchar *name)
{
	return g_build_filename(fx->dir, name, NULL);
}

static void
setup(Fixture *fx, gconstpointer data)
{
	fx->dir = g_dir_make_tmp("axis-trust-XXXXXX", NULL);
	fx->fd = open(fx->dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
}

static void
teardown(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *command = g_strdup_printf("rm -rf '%s'", fx->dir);

	close(fx->fd);
	g_assert_true(g_spawn_command_line_sync(command, NULL, NULL, NULL, NULL));
	g_free(fx->dir);
}

static void
put(Fixture *fx, const gchar *name, const gchar *text, gint mode)
{
	g_autofree gchar *path = in(fx, name);

	g_assert_true(g_file_set_contents(path, text, -1, NULL));
	g_assert_cmpint(g_chmod(path, mode), ==, 0);
}

static void
check(Fixture *fx, const gchar *name, const gchar *why)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *sha256 = NULL;
	g_autoptr(GBytes) bytes = axis_plugin_trust_read(fx->fd, name, &sha256, &error);

	if (why == NULL) {
		g_assert_no_error(error);
		g_assert_nonnull(bytes);
		g_assert_cmpuint(strlen(sha256), ==, 64);
		return;
	}
	g_assert_null(bytes);
	g_assert_null(sha256);
	g_assert_nonnull(error);
	if (strstr(error->message, why) == NULL)
		g_error("%s: expected \"%s\" in \"%s\"", name, why, error->message);
}

static void
test_files(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = NULL;
	g_autofree gchar *other = NULL;
	struct sockaddr_un address;
	gint fd;

	put(fx, "good.so", "bytes", 0644);
	check(fx, "good.so", NULL);
	put(fx, "private.so", "bytes", 0400);
	check(fx, "private.so", NULL);
	put(fx, "empty.so", "", 0644);
	check(fx, "empty.so", NULL);
	/* By a group of Axis's own user (Kubernetes' fsGroup): only it writes. */
	put(fx, "group.so", "bytes", 0664);
	check(fx, "group.so", NULL);
	if (geteuid() == 0) {
		g_autofree gchar *foreign = in(fx, "foreign.so");

		put(fx, "foreign.so", "bytes", 0664);
		g_assert_cmpint(chown(foreign, (uid_t)-1, 54321), ==, 0);
		check(fx, "foreign.so", "a group that Axis's user is not in");
	}
	/* A script is run as it is, not as an approved SHA-256: one its group
	 * can write is refused, whichever group, and so is a folder of scripts
	 * that its group can write. */
	{
		g_autoptr(GError) error = NULL;
		g_autoptr(GBytes) script = NULL;
		g_autofree gchar *scripts = in(fx, "scripts");
		gint dir;

		put(fx, "group.sh", "exit 0\n", 0664);
		script = axis_plugin_trust_read_script(fx->fd, "group.sh", &error);
		g_assert_null(script);
		g_assert_nonnull(strstr(error->message, "can be written by its group"));
		g_clear_error(&error);
		put(fx, "mine.sh", "exit 0\n", 0644);
		script = axis_plugin_trust_read_script(fx->fd, "mine.sh", &error);
		g_assert_no_error(error);
		g_assert_nonnull(script);
		g_assert_cmpint(g_mkdir(scripts, 0775), ==, 0);
		g_assert_cmpint(g_chmod(scripts, 0775), ==, 0);
		dir = axis_plugin_trust_open_scripts_dir(scripts, &error);
		g_assert_cmpint(dir, <, 0);
		g_assert_nonnull(strstr(error->message, "can be written by its group"));
		g_clear_error(&error);
		dir = axis_plugin_trust_open_dir(scripts, &error);
		g_assert_no_error(error);
		g_assert_cmpint(dir, >=, 0);
		close(dir);
		g_assert_cmpint(g_chmod(scripts, 0755), ==, 0);
		dir = axis_plugin_trust_open_scripts_dir(scripts, &error);
		g_assert_no_error(error);
		close(dir);
	}
	put(fx, "world.so", "bytes", 0646);
	check(fx, "world.so", "written by other users");
	check(fx, "absent.so", "is not there");
	/* A link to a file of the same folder, as a ConfigMap's are, is that
	 * file; one that leads out of the folder is refused. */
	path = in(fx, "link.so");
	g_assert_cmpint(symlink("good.so", path), ==, 0);
	check(fx, "link.so", NULL);
	g_free(path);
	path = in(fx, "dangling.so");
	g_assert_cmpint(symlink("absent.so", path), ==, 0);
	check(fx, "dangling.so", "is not there");
	g_free(path);
	path = in(fx, "out.so");
	g_assert_cmpint(symlink("../good.so", path), ==, 0);
	check(fx, "out.so", "leads out of the folder");
	g_free(path);
	path = in(fx, "absolute.so");
	g_assert_cmpint(symlink("/etc/hostname", path), ==, 0);
	check(fx, "absolute.so", "leads out of the folder");
	g_free(path);
	path = in(fx, "loop.so");
	g_assert_cmpint(symlink("loop.so", path), ==, 0);
	check(fx, "loop.so", "leads out of the folder");
	/* Kubernetes' ConfigMap: NAME -> ..data/NAME, ..data -> ..VERSION. */
	{
		g_autofree gchar *version = in(fx, "..2026_12_02_01_02_03.123");
		g_autofree gchar *data_link = in(fx, "..data");
		g_autofree gchar *inside = g_build_filename(version, "cm.so", NULL);
		g_autofree gchar *name = in(fx, "cm.so");

		g_assert_cmpint(g_mkdir(version, 0755), ==, 0);
		g_assert_true(g_file_set_contents(inside, "bytes", -1, NULL));
		g_assert_cmpint(chmod(inside, 0644), ==, 0);
		g_assert_cmpint(symlink("..2026_12_02_01_02_03.123", data_link), ==, 0);
		g_assert_cmpint(symlink("..data/cm.so", name), ==, 0);
		check(fx, "cm.so", NULL);
		/* A folder on the way that others can write is not trusted. */
		g_assert_cmpint(chmod(version, 0777), ==, 0);
		check(fx, "cm.so", "cannot be trusted");
		g_assert_cmpint(chmod(version, 0755), ==, 0);
	}
	/* A second name: whoever may write it under that one could change it. */
	put(fx, "twice.so", "bytes", 0644);
	g_free(path);
	path = in(fx, "twice.so");
	other = in(fx, "second.so");
	g_assert_cmpint(link(path, other), ==, 0);
	check(fx, "twice.so", "more than one name");
	check(fx, "second.so", "more than one name");
	g_free(path);
	path = in(fx, "folder.so");
	g_assert_cmpint(g_mkdir(path, 0755), ==, 0);
	check(fx, "folder.so", "is not a plain file");
	/* Not waited for. */
	g_free(path);
	path = in(fx, "fifo.so");
	g_assert_cmpint(mkfifo(path, 0644), ==, 0);
	check(fx, "fifo.so", "is not a plain file");
	g_free(path);
	path = in(fx, "socket.so");
	fd = socket(AF_UNIX, SOCK_STREAM, 0);
	memset(&address, 0, sizeof(address));
	address.sun_family = AF_UNIX;
	g_strlcpy(address.sun_path, path, sizeof(address.sun_path));
	g_assert_cmpint(bind(fd, (struct sockaddr *)&address, sizeof(address)), ==, 0);
	check(fx, "socket.so", "cannot be opened");
	close(fd);
	if (geteuid() != 0) {
		put(fx, "unreadable.so", "bytes", 0000);
		check(fx, "unreadable.so", "cannot be opened");
	}
	/* Too large, without reading it. */
	g_free(path);
	path = in(fx, "large.so");
	put(fx, "large.so", "", 0644);
	g_assert_cmpint(truncate(path, AXIS_PLUGIN_MAX_BYTES), ==, 0);
	check(fx, "large.so", NULL);
	g_assert_cmpint(truncate(path, AXIS_PLUGIN_MAX_BYTES + 1), ==, 0);
	check(fx, "large.so", "larger than");
}

static void
test_names(Fixture *fx, gconstpointer data)
{
	static const gchar *const bad[] = {
		"", ".", "..", "../x", "a/b", "/etc/passwd", ".hidden", "-rf", "a b", "a\nb", "a;b", "a$b", "a`b`", "a'b", "\xc3\xa9",
		"\xff", "a\\b", "a*", "_x"
	};
	g_autofree gchar *longest = g_strnfill(100, 'a');
	g_autofree gchar *longer = g_strnfill(101, 'a');
	guint i;

	for (i = 0; i < G_N_ELEMENTS(bad); i++) {
		g_assert_false(axis_plugin_trust_name_valid(bad[i]));
		check(fx, bad[i], "is not a file name");
	}
	g_assert_true(axis_plugin_trust_name_valid("My-script_2.sh"));
	g_assert_true(axis_plugin_trust_name_valid(longest));
	g_assert_false(axis_plugin_trust_name_valid(longer));
}

static void
test_list(Fixture *fx, gconstpointer data)
{
	static const gchar *const so[] = { ".so", NULL };
	g_auto(GStrv) names = NULL;
	g_auto(GStrv) again = NULL;
	guint i;

	names = axis_plugin_trust_list(fx->fd, so, NULL);
	g_assert_cmpuint(g_strv_length(names), ==, 0);
	put(fx, "b.so", "", 0644);
	put(fx, "a.so", "", 0644);
	put(fx, "c.txt", "", 0644);
	put(fx, "x y.so", "", 0644);
	put(fx, ".hidden.so", "", 0644);
	again = axis_plugin_trust_list(fx->fd, so, NULL);
	g_assert_cmpuint(g_strv_length(again), ==, 2);
	g_assert_cmpstr(again[0], ==, "a.so");
	g_strfreev(again);
	for (i = 0; i < 300; i++) {
		g_autofree gchar *name = g_strdup_printf("many%03u.so", i);

		put(fx, name, "", 0644);
	}
	again = axis_plugin_trust_list(fx->fd, so, NULL);
	g_assert_cmpuint(g_strv_length(again), ==, AXIS_PLUGIN_MAX_FILES);
}

static void
check_dir(const gchar *path, const gchar *why)
{
	g_autoptr(GError) error = NULL;
	gint fd = axis_plugin_trust_open_dir(path, &error);

	if (why == NULL) {
		g_assert_no_error(error);
		g_assert_cmpint(fd, >=, 0);
		close(fd);
		return;
	}
	g_assert_cmpint(fd, ==, -1);
	if (strstr(error->message, why) == NULL)
		g_error("%s: expected \"%s\" in \"%s\"", path, why, error->message);
}

static void
test_dirs(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *inner = in(fx, "one/two");
	g_autofree gchar *one = in(fx, "one");
	g_autofree gchar *link_path = in(fx, "link");
	g_autofree gchar *through = in(fx, "link/two");
	g_autofree gchar *up = in(fx, "one/../one");
	g_autofree gchar *file = in(fx, "file");
	g_autofree gchar *absent = in(fx, "absent");

	g_assert_cmpint(g_mkdir_with_parents(inner, 0755), ==, 0);
	check_dir(inner, NULL);
	check_dir("relative/path", "not an absolute path");
	check_dir(up, "\"..\"");
	check_dir(absent, "cannot be opened");
	put(fx, "file", "", 0644);
	check_dir(file, "not a folder");
	g_assert_cmpint(symlink("one", link_path), ==, 0);
	check_dir(link_path, "a link");
	check_dir(through, "a link");
	/* The folder itself, and one on the way to it. */
	g_assert_cmpint(chmod(inner, 0777), ==, 0);
	check_dir(inner, "written by other users");
	g_assert_cmpint(chmod(inner, 0775), ==, 0);
	check_dir(inner, NULL);
	/* Sticky helps on the way, and not for the folder. */
	g_assert_cmpint(chmod(inner, 01777), ==, 0);
	check_dir(inner, "written by other users");
	g_assert_cmpint(chmod(inner, 0755), ==, 0);
	g_assert_cmpint(chmod(one, 0777), ==, 0);
	check_dir(inner, "in a folder that can be written");
	g_assert_cmpint(chmod(one, 01777), ==, 0);
	check_dir(inner, NULL);
}

/* The hash is of the bytes that are returned, however the file is swapped. */
static gint stop_swapping;

static gpointer
swap(gpointer data)
{
	const gchar *path = data;
	guint i = 0;

	while (!g_atomic_int_get(&stop_swapping)) {
		g_autofree gchar *text = g_strnfill(200000, "ab"[i++ % 2]);

		(void)g_file_set_contents(path, text, -1, NULL);
	}
	return NULL;
}

static void
test_swap(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = in(fx, "swapped.so");
	GThread *thread;
	guint i;
	guint got = 0;

	put(fx, "swapped.so", "x", 0644);
	thread = g_thread_new("swap", swap, path);
	for (i = 0; i < 500; i++) {
		g_autofree gchar *sha256 = NULL;
		g_autoptr(GBytes) bytes = axis_plugin_trust_read(fx->fd, "swapped.so", &sha256, NULL);

		if (bytes != NULL) {
			g_autofree gchar *own = g_compute_checksum_for_bytes(G_CHECKSUM_SHA256, bytes);

			g_assert_cmpstr(own, ==, sha256);
			got++;
		}
	}
	g_atomic_int_set(&stop_swapping, 1);
	g_thread_join(thread);
	g_assert_cmpuint(got, >, 0);
}

int
main(
	int    argc,
	char **argv
){
	umask(022);
	g_test_init(&argc, &argv, NULL);
	g_test_add("/plugin-trust/files", Fixture, NULL, setup, test_files, teardown);
	g_test_add("/plugin-trust/names", Fixture, NULL, setup, test_names, teardown);
	g_test_add("/plugin-trust/list", Fixture, NULL, setup, test_list, teardown);
	g_test_add("/plugin-trust/dirs", Fixture, NULL, setup, test_dirs, teardown);
	g_test_add("/plugin-trust/swap", Fixture, NULL, setup, test_swap, teardown);
	return g_test_run();
}
