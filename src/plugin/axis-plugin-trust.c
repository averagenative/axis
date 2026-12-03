/*
 * axis-plugin-trust.c - which files are read as plugins or scripts
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "plugin/axis-plugin-trust.h"
#include "core/axis-error.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static gboolean
refuse(
	GError      **error,
	const gchar  *what,
	const gchar  *why
){
	g_autofree gchar *shown = g_strescape(what, NULL);

	g_set_error(error, AXIS_ERROR, AXIS_ERROR_CONFIG, "\"%s\" %s", shown, why);
	return FALSE;
}

/* Why others can change what @st tells of, or NULL.  A sticky folder (/tmp)
 * lets others add names and not change ours, which is enough on the way to
 * the folder but not for the folder itself. */
/* Whether @gid is one of this process's groups: what its group can write,
 * only processes of that group can (Kubernetes' fsGroup makes the files of a
 * volume writable by the pod's group). */
static gboolean
is_own_group(gid_t gid)
{
	gid_t groups[256];
	gint n;
	gint i;

	if (gid == getegid())
		return TRUE;
	n = getgroups(G_N_ELEMENTS(groups), groups);
	for (i = 0; i < n; i++) {
		if (groups[i] == gid)
			return TRUE;
	}
	return FALSE;
}

/* @own_group: whether Axis's own groups may write it.  Taken for plugins,
 * which run only as the SHA-256 that a person approved; never for scripts,
 * which are run as they are, so that a member of a group Axis's user shares
 * (a "media" group) could change what Axis runs. */
static const gchar *
others_can_change(
	const struct stat *st,
	gboolean           on_the_way,
	gboolean           own_group
){
	if (st->st_uid != 0 && st->st_uid != geteuid())
		return "belongs to another user";
	if ((st->st_mode & S_IWOTH) != 0 && !(on_the_way && (st->st_mode & S_ISVTX) != 0))
		return "can be written by other users";
	if ((st->st_mode & S_IWGRP) != 0 && !(own_group && is_own_group(st->st_gid)) &&
	    !(on_the_way && (st->st_mode & S_ISVTX) != 0))
		return own_group ? "can be written by a group that Axis's user is not in" : "can be written by its group";
	return NULL;
}

/* A name of a link's target, inside the folder: no "..", no ".", nothing
 * absolute.  (Kubernetes' ConfigMap names its folders "..data" and
 * "..2026_12_02_..."; those are names, not "..".) */
static gboolean
link_part_valid(const gchar *part)
{
	return *part != '\0' && strcmp(part, ".") != 0 && strcmp(part, "..") != 0 && strlen(part) < 256;
}

/*
 * @name in @dir_fd, following links that stay inside that folder, as a
 * ConfigMap's files are links to "..data/NAME" and "..data" to the folder of
 * this version: a descriptor of the folder that holds the file itself, and its
 * name there.  Each folder on the way is checked as the folder itself is.
 */
static gint
resolve_inside(
	gint      dir_fd,
	gchar    *name,
	guint     depth,
	gchar   **last,
	gboolean  own_group,
	GError  **error
){
	gchar target[1024];
	gssize length;
	g_auto(GStrv) parts = NULL;
	struct stat st;
	const gchar *why;
	gint fd;
	guint i;

	length = readlinkat(dir_fd, name, target, sizeof(target) - 1);
	if (length < 0) {
		*last = g_strdup(name);
		return dup(dir_fd);
	}
	target[length] = '\0';
	if (depth > 8 || target[0] == '/') {
		refuse(error, name, "is a link that leads out of the folder");
		return -1;
	}
	parts = g_strsplit(target, "/", -1);
	fd = dup(dir_fd);
	for (i = 0; fd >= 0 && parts[i] != NULL; i++) {
		gint next;
		g_autofree gchar *at = NULL;

		if (!link_part_valid(parts[i])) {
			close(fd);
			refuse(error, name, "is a link that leads out of the folder");
			return -1;
		}
		if (parts[i + 1] == NULL) {
			/* The last part may be a link again. */
			next = resolve_inside(fd, parts[i], depth + 1, last, own_group, error);
			close(fd);
			return next;
		}
		next = resolve_inside(fd, parts[i], depth + 1, &at, own_group, error);
		close(fd);
		if (next < 0)
			return -1;
		fd = openat(next, at, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
		close(next);
		if (fd < 0 || fstat(fd, &st) != 0 || (why = others_can_change(&st, FALSE, own_group)) != NULL) {
			if (fd >= 0)
				close(fd);
			refuse(error, name, "leads through a folder that cannot be trusted");
			return -1;
		}
	}
	return fd;
}

static gint
open_dir(
	const gchar  *path,
	gboolean      own_group,
	GError      **error
){
	g_auto(GStrv) parts = NULL;
	struct stat st;
	const gchar *why;
	gint fd;
	guint i;

	if (!g_path_is_absolute(path)) {
		refuse(error, path, "is not an absolute path");
		return -1;
	}
	parts = g_strsplit(path, "/", -1);
	fd = open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	for (i = 0; fd >= 0 && parts[i] != NULL; i++) {
		gint next;

		if (*parts[i] == '\0' || strcmp(parts[i], ".") == 0)
			continue;
		if (strcmp(parts[i], "..") == 0) {
			close(fd);
			refuse(error, path, "has a \"..\" in it");
			return -1;
		}
		if (fstat(fd, &st) == 0 && (why = others_can_change(&st, TRUE, own_group)) != NULL) {
			g_autofree gchar *text = g_strdup_printf("is in a folder that %s", why);

			close(fd);
			refuse(error, path, text);
			return -1;
		}
		next = openat(fd, parts[i], O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
		if (next < 0) {
			g_autofree gchar *text = g_strdup_printf("cannot be opened (%s)",
				errno == ELOOP || errno == ENOTDIR ? "a part of it is a link or not a folder" : g_strerror(errno));

			close(fd);
			refuse(error, path, text);
			return -1;
		}
		close(fd);
		fd = next;
	}
	if (fd < 0 || fstat(fd, &st) != 0) {
		refuse(error, path, "cannot be read");
	} else if ((why = others_can_change(&st, FALSE, own_group)) != NULL) {
		refuse(error, path, why);
	} else {
		return fd;
	}
	if (fd >= 0)
		close(fd);
	return -1;
}

gint
axis_plugin_trust_open_dir(
	const gchar  *path,
	GError      **error
){
	return open_dir(path, TRUE, error);
}

gint
axis_plugin_trust_open_scripts_dir(
	const gchar  *path,
	GError      **error
){
	return open_dir(path, FALSE, error);
}

static gint
compare_names(
	gconstpointer a,
	gconstpointer b
){
	return strcmp(*(const gchar *const *)a, *(const gchar *const *)b);
}

gchar **
axis_plugin_trust_list(
	gint                dir_fd,
	const gchar *const *suffixes,
	GError            **error
){
	g_autoptr(GPtrArray) names = g_ptr_array_new_with_free_func(g_free);
	gint fd = openat(dir_fd, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	DIR *dir = fd >= 0 ? fdopendir(fd) : NULL;
	struct dirent *entry;
	guint i;

	if (dir == NULL) {
		refuse(error, "the folder", "cannot be read");
		if (fd >= 0)
			close(fd);
		return NULL;
	}
	while ((entry = readdir(dir)) != NULL) {
		gboolean fits = suffixes == NULL;

		for (i = 0; suffixes != NULL && suffixes[i] != NULL; i++)
			fits = fits || g_str_has_suffix(entry->d_name, suffixes[i]);
		if (fits && axis_plugin_trust_name_valid(entry->d_name))
			g_ptr_array_add(names, g_strdup(entry->d_name));
	}
	closedir(dir);
	g_ptr_array_sort(names, compare_names);
	if (names->len > AXIS_PLUGIN_MAX_FILES) {
		g_message("plugins: a folder has %u files; the first %d by name are read", names->len, AXIS_PLUGIN_MAX_FILES);
		g_ptr_array_set_size(names, AXIS_PLUGIN_MAX_FILES);
	}
	g_ptr_array_add(names, NULL);
	return (gchar **)g_ptr_array_steal(names, NULL);
}

static gint
open_file(
	gint          dir_fd,
	const gchar  *name,
	gboolean      own_group,
	GError      **error
){
	struct stat st;
	const gchar *why = NULL;
	gint fd;

	if (!axis_plugin_trust_name_valid(name)) {
		refuse(error, name, "is not a file name Axis takes");
		return -1;
	}
	/* O_NONBLOCK: a FIFO is told apart below, and not waited for here. */
	fd = openat(dir_fd, name, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
	if (fd < 0 && errno == ELOOP) {
		g_autofree gchar *copy = g_strdup(name);
		g_autofree gchar *last = NULL;
		gint holder = resolve_inside(dir_fd, copy, 0, &last, own_group, error);

		if (holder < 0)
			return -1;
		fd = openat(holder, last, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
		close(holder);
	}
	if (fd < 0) {
		refuse(error, name, errno == ELOOP ? "is a link" : errno == ENOENT ? "is not there" : "cannot be opened");
		return -1;
	}
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode))
		why = "is not a plain file";
	else if (st.st_nlink != 1)
		why = "has more than one name (a hard link)";
	else if (st.st_size > AXIS_PLUGIN_MAX_BYTES)
		why = "is larger than 16 MiB";
	else
		why = others_can_change(&st, FALSE, own_group);
	if (why == NULL)
		return fd;
	close(fd);
	refuse(error, name, why);
	return -1;
}

gint
axis_plugin_trust_open(
	gint          dir_fd,
	const gchar  *name,
	GError      **error
){
	return open_file(dir_fd, name, TRUE, error);
}

static GBytes *
read_file(
	gint          dir_fd,
	const gchar  *name,
	gboolean      own_group,
	gchar       **sha256,
	GError      **error
){
	gint fd = open_file(dir_fd, name, own_group, error);
	GByteArray *bytes;
	guint8 chunk[65536];
	gssize got;

	if (fd < 0)
		return NULL;
	bytes = g_byte_array_new();
	while ((got = read(fd, chunk, sizeof(chunk))) > 0 || (got < 0 && errno == EINTR)) {
		if (got > 0)
			g_byte_array_append(bytes, chunk, (guint)got);
		if (bytes->len > AXIS_PLUGIN_MAX_BYTES)
			break;
	}
	close(fd);
	if (got != 0) {
		g_byte_array_unref(bytes);
		refuse(error, name, "could not be read whole");
		return NULL;
	}
	if (sha256 != NULL)
		*sha256 = g_compute_checksum_for_data(G_CHECKSUM_SHA256, bytes->data, bytes->len);
	return g_byte_array_free_to_bytes(bytes);
}

GBytes *
axis_plugin_trust_read(
	gint          dir_fd,
	const gchar  *name,
	gchar       **sha256,
	GError      **error
){
	return read_file(dir_fd, name, TRUE, sha256, error);
}

GBytes *
axis_plugin_trust_read_script(
	gint          dir_fd,
	const gchar  *name,
	GError      **error
){
	return read_file(dir_fd, name, FALSE, NULL, error);
}
