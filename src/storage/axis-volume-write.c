/*
 * axis-volume-write.c - the only changes Axis makes to files on a volume
 * besides its marker, all through a write guard
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Every system call that changes something is in this file.  Every
 * operation starts by proving the volume again (axis_volume_guard_check():
 * the guard's directory still the one at the volume's path, the marker the
 * volume's, mounted read-write), so that no caller can write through a
 * guard whose disk was swapped or unmounted after it was taken; and each
 * call is preceded by axis_volume_guard_writable() (storage writable, the
 * guard not failed):
 *
 *   mkdirat      a directory of the library or of the recycle folder
 *   fchmod       only a directory mkdirat made a moment before
 *   unlinkat(AT_REMOVEDIR)  an empty directory this run made, or an empty
 *                directory of the recycle folder
 *   openat(O_CREAT | O_EXCL)  a temporary name, and write() and fsync() to
 *                that file only
 *   linkat       a temporary name for a download's file; a final name where
 *                the filesystem has no RENAME_NOREPLACE; a file's name in the
 *                recycle folder (an upgrade that keeps the name); a moved,
 *                renamed or restored file's new name where there is no
 *                RENAME_NOREPLACE
 *   renameat2(RENAME_NOREPLACE)  a temporary name to its final name; a
 *                library file into the recycle folder; a download's file to a
 *                temporary name in the library (a move on one volume,
 *                axis_volume_write_move_temp()), and back to its download
 *                name when the import cannot publish it
 *                (axis_volume_write_move_back()); a library file's new
 *                name in its own folder, to match its link made by hand
 *                (axis_volume_write_rename()); a recycled duplicate back to
 *                its place (axis_volume_write_restore()); and, for an album
 *                moved to the names of the naming choice (add-music-module,
 *                stage 8), a file or a folder of the library to another name
 *                in it (axis_volume_write_move_file(),
 *                axis_volume_write_move_folder()): these two never fall back
 *                to a link and a removal
 *   renameat2(RENAME_EXCHANGE)  the one swap of an upgrade that keeps the
 *                name, after the old file was linked into the recycle folder;
 *                and for Fix tags (add-music-module, stage 6; nothing calls
 *                them yet), that swap taken back
 *                (axis_volume_write_swap_back()), and a file of the recycle
 *                folder with the library's file that took its place
 *                (axis_volume_write_exchange_recycled())
 *   unlinkat     a temporary name (see axis_volume_write_unlink_temp()); a
 *                library name whose file the recycle folder already names,
 *                where the filesystem has no RENAME_NOREPLACE; a recorded
 *                file of the recycle folder; a file's name in the recycle
 *                folder while its name in the library leads to it
 *                (axis_volume_write_unlink_recycled_beside()); every name
 *                inside a finished
 *                Usenet download's own folder, and then that folder
 *                (axis_volume_write_remove_folder(), after a survey of the
 *                whole tree that changes nothing); of an album's, only the
 *                names a survey accounted for, each while it is still the same
 *                file, and each folder once the system says that it is empty
 *                (axis_volume_write_remove_surveyed()); the one file of a Usenet
 *                job put straight into its category's folder, by its inode
 *                (axis_volume_write_remove_file()); a download's file whose
 *                verified copy is in the library, by its inode, size and both
 *                times as they were when it was read for the copy, after a
 *                move across volumes (axis_volume_write_remove_moved()); a
 *                moved, renamed or restored file's old name where there is no
 *                RENAME_NOREPLACE
 *   fsync       files written here and the directories changed here (a
 *                new directory's parent too)
 *
 * And for the conversions, in the work area only (AXIS_VOLUME_WORK_DIR at
 * the volume's top, checked by inode on every call), on names of Axis's:
 *
 *   fchown, fchmod, futimens, fsync  a verified output, to give it its
 *                original's owner, mode and time (axis_volume_write_settle())
 *   renameat2(RENAME_NOREPLACE)  a verified output out of the work area into
 *                its original's folder under a temporary name
 *                (axis_volume_write_adopt(); a link and the removal of the
 *                work-area name where there is no RENAME_NOREPLACE); a
 *                trial's output to its kept name (axis_volume_write_rename_work())
 *   unlinkat     a file of the work area (axis_volume_write_unlink_work())
 *
 * And for a book handed to an ingest folder (add-books-module, stage 2):
 * its verified copy is written under a temporary name in the work area of
 * the folder's volume (axis_volume_write_copy_temp(), with the work area as
 * its directory, and removed again by axis_volume_write_unlink_temp()), and
 *
 *   fchmod, fsync  that copy, to make it readable by the program that takes
 *                it (axis_volume_write_hand_over())
 *   renameat2(RENAME_NOREPLACE)  that copy out of the work area into the
 *                ingest folder under its final name (a link and the removal
 *                of the work-area name where there is no RENAME_NOREPLACE);
 *                once the kernel has given that name nothing in the folder
 *                is looked at, moved or removed (hand_over_rename())
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "storage/axis-volume-write.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "storage/axis-storage-error.h"
#include "storage/axis-storage-fs.h"

#ifndef RENAME_NOREPLACE
#define RENAME_NOREPLACE (1 << 0)
#endif
#ifndef RENAME_EXCHANGE
#define RENAME_EXCHANGE  (1 << 1)
#endif

#define COPY_CHUNK          (1024 * 1024)
#define COPY_STEP_US        G_USEC_PER_SEC
#define COPY_CHECK_US       (5 * G_USEC_PER_SEC)
#define RECYCLE_TRIES       AXIS_VOLUME_RECYCLE_TRIES

/* ── Checks ─────────────────────────────────────────────────────── */

static gboolean
system_error(
	GError      **error,
	gint          err,
	const gchar  *what
){
	if (err == EROFS)
		g_set_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_READ_ONLY,
			"%s: the filesystem is read-only.", what);
	else if (err == EXDEV || err == ELOOP)
		g_set_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED,
			"%s: %s.", what, err == EXDEV ? "it would cross onto another filesystem" : "a symbolic link is in the way");
	else
		g_set_error(error, G_IO_ERROR, g_io_error_from_errno(err), "%s: %s.", what, g_strerror(err));
	return FALSE;
}

static gboolean
not_contained(
	GError      **error,
	const gchar  *text
){
	g_set_error_literal(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED, text);
	return FALSE;
}

static gboolean
invalid(
	GError      **error,
	const gchar  *text
){
	g_set_error_literal(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID, text);
	return FALSE;
}

/* One component: 1 to 255 bytes, no '/' or NUL, not "." or "..". */
static gboolean
component_valid(const gchar *name)
{
	gsize n;

	if (name == NULL)
		return FALSE;
	n = strlen(name);
	return n > 0 && n <= 255 && strchr(name, '/') == NULL && strcmp(name, ".") != 0 && strcmp(name, "..") != 0;
}

gboolean
axis_volume_write_temp_name_valid(const gchar *name)
{
	gsize prefix = strlen(AXIS_VOLUME_TEMP_PREFIX);
	gsize n;
	gsize i;

	if (name == NULL || !g_str_has_prefix(name, AXIS_VOLUME_TEMP_PREFIX))
		return FALSE;
	n = strlen(name);
	if (n <= prefix || n > prefix + 20)
		return FALSE;
	for (i = prefix; i < n; i++) {
		if (!g_ascii_isdigit(name[i]))
			return FALSE;
	}
	return TRUE;
}

/* @fd is on the guard's filesystem and mount. */
static gboolean
on_guard_fs(
	AxisVolumeGuard  *guard,
	gint              fd,
	GError          **error
){
	AxisStorageFsIdentity top;
	AxisStorageFsIdentity here;
	gint err = 0;

	if (fd < 0)
		return invalid(error, "There is no directory to work in.");
	if (!axis_storage_fs_identify(axis_volume_guard_get_fd(guard), &top, &err) ||
	    !axis_storage_fs_identify(fd, &here, &err))
		return system_error(error, err, "Cannot tell where a directory is");
	if (here.dev != top.dev || (here.has_mnt_id && top.has_mnt_id && here.mnt_id != top.mnt_id))
		return not_contained(error, "A directory is not on the volume's own filesystem.");
	return TRUE;
}

/*
 * The volume proven again, now: a write guard, storage writable, and
 * axis_volume_guard_check() (the volume's path still leads to the directory
 * the guard holds, its marker is the volume's, it is mounted read-write).
 * A guard's proof is from when it was taken; a disk swapped or lazily
 * unmounted since would leave its descriptors on the old one, and nothing
 * may be written there.  The check runs on a helper thread with a
 * deadline, so a hung disk makes it fail rather than block; a failure
 * marks the guard failed, so everything after it through the guard is
 * refused too.  It costs a helper thread, a path walk and a small read:
 * once per operation, which is a handful per file placed.
 */
static gboolean
proven(
	AxisVolumeGuard  *guard,
	GError          **error
){
	return axis_volume_guard_writable(guard, error) && axis_volume_guard_check(guard, error);
}

/* The checks every operation starts with. */
static gboolean
may_write(
	AxisVolumeGuard  *guard,
	gint              dir,
	GError          **error
){
	g_return_val_if_fail(guard != NULL, FALSE);

	return proven(guard, error) && on_guard_fs(guard, dir, error);
}

/* What @name in @dir is, without following it.  %FALSE with errno set. */
static gboolean
look(
	gint         dir,
	const gchar *name,
	struct stat *st
){
	return fstatat(dir, name, st, AT_SYMLINK_NOFOLLOW) == 0;
}

/* %FALSE when the directory could not be flushed to the disk.  A directory
 * whose fsync fails still holds what was renamed into it (the rename was
 * made), so most callers carry on; one that is to delete something because a
 * name is on the disk (a move across volumes deletes the download's file once
 * its copy has its name) must not (axis_volume_write_publish_synced()).  A
 * filesystem that cannot fsync a directory at all (EINVAL) is taken as
 * flushed: it has no other way to be. */
static gsize fail_sync_ino;	/* tests: the flush of the directory of this inode fails */

static gboolean
sync_dir(gint dir)
{
	const gsize fail = g_atomic_pointer_get(&fail_sync_ino);
	struct stat st;

	if (fail != 0 && fstat(dir, &st) == 0 && (gsize)st.st_ino == fail) {
		g_debug("storage: fsync of a directory failed: %s (a test's)", g_strerror(EIO));
		return FALSE;
	}
	if (fsync(dir) != 0 && errno != EINVAL) {
		g_debug("storage: fsync of a directory failed: %s", g_strerror(errno));
		return FALSE;
	}
	return TRUE;
}

/* Tests: the directory fsyncs after a publish or a swap fail; those of a
 * folder made, and of a folder flushed for what is in it, fail; the flush of
 * a file's data fails; settling a work-area file is refused its owner. */
static gint fail_publish_sync;
static gint fail_folder_sync;
static gint fail_file_sync;
static gint no_exchange;
static AxisVolumeWriteExchangeHook exchanged_hook;
static gpointer exchanged_hook_data;
static gint refuse_owner;

void
axis_volume_write_test_fail_publish_sync(gboolean fail)
{
	g_atomic_int_set(&fail_publish_sync, fail ? 1 : 0);
}

void
axis_volume_write_test_fail_folder_sync(gboolean fail)
{
	g_atomic_int_set(&fail_folder_sync, fail ? 1 : 0);
}

void
axis_volume_write_test_fail_sync_of(guint64 ino)
{
	g_atomic_pointer_set(&fail_sync_ino, (gsize)ino);
}

void
axis_volume_write_test_no_exchange(gboolean on)
{
	g_atomic_int_set(&no_exchange, on ? 1 : 0);
}

void
axis_volume_write_test_fail_file_sync(gboolean fail)
{
	g_atomic_int_set(&fail_file_sync, fail ? 1 : 0);
}

void
axis_volume_write_test_refuse_owner(gboolean refuse)
{
	g_atomic_int_set(&refuse_owner, refuse ? 1 : 0);
}

/* The directory fsync of a folder that holds a folder just made, or that is
 * flushed for what is in it. */
static gboolean
sync_folder(gint dir)
{
	if (g_atomic_int_get(&fail_folder_sync)) {
		g_debug("storage: fsync of a directory failed: %s (a test's)", g_strerror(EIO));
		return FALSE;
	}
	return sync_dir(dir);
}

/* The directory fsync after a final name was given. */
static gboolean
sync_published(gint dir)
{
	if (g_atomic_int_get(&fail_publish_sync)) {
		g_debug("storage: fsync of a directory failed: %s (a test's)", g_strerror(EIO));
		return FALSE;
	}
	return sync_dir(dir);
}

gboolean
axis_volume_write_flush_dir(
	AxisVolumeGuard *guard,
	gint             dir
){
	if (guard == NULL || !on_guard_fs(guard, dir, NULL))
		return FALSE;
	return sync_folder(dir);
}

gboolean
axis_volume_write_flush_file(
	AxisVolumeGuard *guard,
	gint             fd
){
	struct stat st;

	if (guard == NULL || !on_guard_fs(guard, fd, NULL) || fstat(fd, &st) != 0 || !S_ISREG(st.st_mode))
		return FALSE;
	if (g_atomic_int_get(&fail_file_sync)) {
		g_debug("storage: fsync of a file failed: %s (a test's)", g_strerror(EIO));
		return FALSE;
	}
	if (fsync(fd) != 0 && errno != EINVAL) {
		g_debug("storage: fsync of a file failed: %s", g_strerror(errno));
		return FALSE;
	}
	return TRUE;
}

/* ── Directories ────────────────────────────────────────────────── */

gint
axis_volume_write_mkdir(
	AxisVolumeGuard  *guard,
	gint              parent,
	const gchar      *name,
	guint             mode,
	gboolean         *created,
	guint64          *ino,
	GError          **error
){
	return axis_volume_write_mkdir_synced(guard, parent, name, mode, created, ino, NULL, error);
}

gint
axis_volume_write_mkdir_synced(
	AxisVolumeGuard  *guard,
	gint              parent,
	const gchar      *name,
	guint             mode,
	gboolean         *created,
	guint64          *ino,
	gboolean         *synced,
	GError          **error
){
	return axis_volume_write_mkdir_listed(guard, parent, name, mode, created, ino, synced, NULL, error);
}

/* Tests: a disk that ignores case, as far as making a folder goes. */
static gint fold_case;

void
axis_volume_write_test_fold_case(gboolean on)
{
	g_atomic_int_set(&fold_case, on ? 1 : 0);
}

/* What a disk that ignores case finds for @name in @parent, for a test: the
 * entry whose name differs from it only by the case of ASCII letters, or
 * %NULL for @name itself. */
static gchar *
folded_entry(
	gint         parent,
	const gchar *name
){
	gint fd = openat(parent, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	DIR *dir = fd >= 0 ? fdopendir(fd) : NULL;
	struct dirent *entry;
	gchar *found = NULL;

	if (dir == NULL) {
		if (fd >= 0)
			close(fd);
		return NULL;
	}
	while (found == NULL && (entry = readdir(dir)) != NULL) {
		if (strcmp(entry->d_name, name) == 0)
			break;
		if (g_ascii_strcasecmp(entry->d_name, name) == 0)
			found = g_strdup(entry->d_name);
	}
	closedir(dir);
	return found;
}

/* @text in a form that ignores case and Unicode form, or %NULL when it is
 * not UTF-8. */
static gchar *
fold_key(const gchar *text)
{
	g_autofree gchar *decomposed = NULL;

	if (!g_utf8_validate(text, -1, NULL))
		return NULL;
	decomposed = g_utf8_normalize(text, -1, G_NORMALIZE_NFD);
	return decomposed != NULL ? g_utf8_casefold(decomposed, -1) : NULL;
}

gchar *
axis_volume_write_folded_entry(
	gint         dir,
	const gchar *name
){
	g_autofree gchar *key = fold_key(name);
	struct dirent *entry;
	gchar *found = NULL;
	gint copy;
	DIR *listing;

	if (key == NULL)
		return NULL;
	copy = openat(dir, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	listing = copy >= 0 ? fdopendir(copy) : NULL;
	if (listing == NULL) {
		if (copy >= 0)
			close(copy);
		return NULL;
	}
	while (found == NULL && (entry = readdir(listing)) != NULL) {
		g_autofree gchar *other = NULL;

		if (strcmp(entry->d_name, name) == 0 || strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
			continue;
		other = fold_key(entry->d_name);
		if (other != NULL && strcmp(other, key) == 0)
			found = g_strdup(entry->d_name);
	}
	closedir(listing);
	return found;
}

gchar *
axis_volume_write_listed_name(
	gint         parent,
	const gchar *name,
	gint         fd
){
	g_autofree gchar *key = fold_key(name);
	struct stat want;
	struct stat st;
	struct dirent *entry;
	gchar *found = NULL;
	gboolean exact = FALSE;
	gint copy;
	DIR *dir;

	if (fstat(fd, &want) != 0)
		return g_strdup(name);
	copy = openat(parent, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	dir = copy >= 0 ? fdopendir(copy) : NULL;
	if (dir == NULL) {
		if (copy >= 0)
			close(copy);
		return g_strdup(name);
	}
	/* The entry that is the folder: by the inode that the listing gives, or
	 * by its name in other letters or another Unicode form (some file systems
	 * list another inode than stat gives); each looked at before it is taken.
	 * An entry of the very name asked for is the folder on any disk. */
	while ((entry = readdir(dir)) != NULL) {
		if (strcmp(entry->d_name, name) == 0) {
			exact = TRUE;
			break;
		}
		if (found != NULL || strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
			continue;
		if ((guint64)entry->d_ino != (guint64)want.st_ino) {
			g_autofree gchar *other = key != NULL ? fold_key(entry->d_name) : NULL;

			if (other == NULL || strcmp(other, key) != 0)
				continue;
		}
		if (fstatat(dirfd(dir), entry->d_name, &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISDIR(st.st_mode) &&
		    st.st_dev == want.st_dev && st.st_ino == want.st_ino)
			found = g_strdup(entry->d_name);
	}
	closedir(dir);
	if (exact || found == NULL) {
		g_free(found);
		return g_strdup(name);
	}
	g_debug("storage: a folder asked for by one name is listed by another; the listed one is kept");
	return found;
}

gint
axis_volume_write_mkdir_listed(
	AxisVolumeGuard  *guard,
	gint              parent,
	const gchar      *name,
	guint             mode,
	gboolean         *created,
	guint64          *ino,
	gboolean         *synced,
	gchar           **listed,
	GError          **error
){
	g_autofree gchar *folded = NULL;
	const gchar *asked = name;
	struct stat st;
	gboolean made = FALSE;
	gint fd;

	if (created != NULL)
		*created = FALSE;
	if (ino != NULL)
		*ino = 0;
	if (synced != NULL)
		*synced = TRUE;
	if (listed != NULL)
		*listed = NULL;
	if (!may_write(guard, parent, error))
		return -1;
	if (!component_valid(name)) {
		invalid(error, "A folder's name is not allowed.");
		return -1;
	}
	if (g_atomic_int_get(&fold_case) && (folded = folded_entry(parent, name)) != NULL)
		name = folded;
	if (mkdirat(parent, name, (mode_t)(mode & 07777)) == 0) {
		made = TRUE;
	} else if (errno != EEXIST) {
		system_error(error, errno, "Cannot make a folder");
		return -1;
	}
	fd = openat(parent, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_NOCTTY | O_CLOEXEC);
	if (fd < 0) {
		gint err = errno;

		if (err == ELOOP || err == ENOTDIR)
			not_contained(error, "Something that is not a folder is where a folder should be.");
		else
			system_error(error, err, "Cannot open a folder");
		return -1;
	}
	if (!on_guard_fs(guard, fd, error) || fstat(fd, &st) != 0) {
		if (error != NULL && *error == NULL)
			system_error(error, errno, "Cannot read a folder");
		close(fd);
		return -1;
	}
	/* Only a directory made now gets the mode; the umask aside. */
	if (made && fchmod(fd, (mode_t)(mode & 07777)) != 0) {
		gint err = errno;

		close(fd);
		system_error(error, err, "Cannot set a new folder's mode");
		if (unlinkat(parent, name, AT_REMOVEDIR) != 0)
			g_debug("storage: a folder just made could not be removed again: %s", g_strerror(errno));
		return -1;
	}
	/* The new entry is on the disk before anything is placed beneath it; when
	 * it cannot be flushed, the caller is told (a move across volumes then
	 * keeps the download's file). */
	if (made && !sync_folder(parent) && synced != NULL)
		*synced = FALSE;
	if (created != NULL)
		*created = made;
	if (ino != NULL)
		*ino = (guint64)st.st_ino;
	/* A folder that was there already may be listed by another name than the
	 * one asked for, on a disk that ignores case or Unicode form: what is
	 * recorded is what the disk lists. */
	if (listed != NULL)
		*listed = made ? g_strdup(asked) : axis_volume_write_listed_name(parent, asked, fd);
	return fd;
}

gboolean
axis_volume_write_rmdir_created(
	AxisVolumeGuard  *guard,
	gint              parent,
	const gchar      *name,
	guint64           ino,
	GError          **error
){
	struct stat st;

	if (!may_write(guard, parent, error))
		return FALSE;
	if (!component_valid(name) || !look(parent, name, &st))
		return TRUE;
	if (!S_ISDIR(st.st_mode) || (guint64)st.st_ino != ino)
		return TRUE;
	/* The system refuses a directory that is not empty. */
	if (unlinkat(parent, name, AT_REMOVEDIR) != 0 && errno != ENOTEMPTY && errno != EEXIST)
		g_debug("storage: a folder made by this run could not be removed: %s", g_strerror(errno));
	return TRUE;
}

/* ── Temporary names ────────────────────────────────────────────── */

gboolean
axis_volume_write_unlink_temp(
	AxisVolumeGuard  *guard,
	gint              dir,
	const gchar      *temp_name,
	guint64           expected_ino,
	gboolean          last_link_ok,
	gboolean         *removed,
	GError          **error
){
	struct stat st;

	if (removed != NULL)
		*removed = FALSE;
	if (!may_write(guard, dir, error))
		return FALSE;
	if (!axis_volume_write_temp_name_valid(temp_name))
		return invalid(error, "Only a temporary name of Axis's can be removed.");
	if (!look(dir, temp_name, &st)) {
		if (errno == ENOENT)
			return TRUE;
		return system_error(error, errno, "Cannot look at a temporary file");
	}
	if (!S_ISREG(st.st_mode))
		return not_contained(error, "A temporary name is not a regular file: it is left as it is.");
	if (expected_ino != 0 && (guint64)st.st_ino != expected_ino)
		return not_contained(error, "A temporary name leads to another file than Axis made: it is left as it is.");
	if (st.st_nlink < 2 && !last_link_ok)
		return not_contained(error, "A temporary name is the only name of its file: it is kept.");
	if (unlinkat(dir, temp_name, 0) != 0) {
		if (errno == ENOENT)
			return TRUE;
		return system_error(error, errno, "Cannot remove a temporary file");
	}
	if (removed != NULL)
		*removed = TRUE;
	return TRUE;
}

gboolean
axis_volume_write_unlink_temp_beside(
	AxisVolumeGuard  *guard,
	gint              dir,
	const gchar      *temp_name,
	guint64           expected_ino,
	gint              other_dir,
	const gchar      *other_name,
	gboolean         *removed,
	GError          **error
){
	struct stat st;
	struct stat other;

	if (removed != NULL)
		*removed = FALSE;
	if (!may_write(guard, dir, error) || !on_guard_fs(guard, other_dir, error))
		return FALSE;
	if (!axis_volume_write_temp_name_valid(temp_name))
		return invalid(error, "Only a temporary name of Axis's can be removed.");
	if (expected_ino == 0 || !component_valid(other_name) || axis_volume_write_temp_name_valid(other_name))
		return invalid(error, "A temporary name is removed only beside another name of its file that is known.");
	if (!look(dir, temp_name, &st)) {
		if (errno == ENOENT)
			return TRUE;
		return system_error(error, errno, "Cannot look at a temporary file");
	}
	if (!S_ISREG(st.st_mode))
		return not_contained(error, "A temporary name is not a regular file: it is left as it is.");
	if ((guint64)st.st_ino != expected_ino)
		return not_contained(error, "A temporary name leads to another file than Axis made: it is left as it is.");
	/* The other name, now: the very file, on the same filesystem.  Its link
	 * count says nothing (a name outside, of a cross-seed or a backup, would
	 * count too). */
	if (!look(other_dir, other_name, &other) || !S_ISREG(other.st_mode) || other.st_ino != st.st_ino ||
	    other.st_dev != st.st_dev)
		return not_contained(error, "A temporary name is kept: no other name of its file in the library or the "
			"download leads to it, so it may be the file's one name there.");
	if (!axis_volume_guard_writable(guard, error))
		return FALSE;
	if (unlinkat(dir, temp_name, 0) != 0) {
		if (errno == ENOENT)
			return TRUE;
		return system_error(error, errno, "Cannot remove a temporary file");
	}
	if (removed != NULL)
		*removed = TRUE;
	return TRUE;
}

gboolean
axis_volume_write_link_temp(
	AxisVolumeGuard  *guard,
	gint              src_dir,
	const gchar      *src_name,
	guint64           src_ino,
	gint              dst_dir,
	const gchar      *temp_name,
	GError          **error
){
	struct stat st;

	if (!may_write(guard, src_dir, error) || !on_guard_fs(guard, dst_dir, error))
		return FALSE;
	if (!component_valid(src_name) || !axis_volume_write_temp_name_valid(temp_name))
		return invalid(error, "A name to link is not allowed.");
	if (!look(src_dir, src_name, &st))
		return system_error(error, errno, "Cannot look at the download's file");
	if (!S_ISREG(st.st_mode) || (guint64)st.st_ino != src_ino)
		return not_contained(error, "The download's file is not the one that was checked.");
	if (!axis_volume_guard_writable(guard, error))
		return FALSE;
	/* Flags 0: a link at @src_name is linked as itself, never followed (and
	 * it was refused above anyway). */
	if (linkat(src_dir, src_name, dst_dir, temp_name, 0) != 0) {
		gint err = errno;

		if (err == EEXIST) {
			g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_EXISTS, "The temporary name is taken already.");
			return FALSE;
		}
		return system_error(error, err, "Cannot hardlink the download's file");
	}
	if (!look(dst_dir, temp_name, &st) || (guint64)st.st_ino != src_ino) {
		/* The source's name was replaced between the look and the link: the
		 * new name is a second name of something else, whose own name
		 * stays.  It goes again. */
		if (unlinkat(dst_dir, temp_name, 0) != 0)
			g_debug("storage: a wrong link could not be removed again: %s", g_strerror(errno));
		return not_contained(error, "The download's file changed while it was being linked.");
	}
	return TRUE;
}

/* ── Moving a download's file ───────────────────────────────────── */

/*
 * @from_name in @from_dir, which must be the regular file @ino, gets the name
 * @to_name in @to_dir instead: one rename that never replaces a name, or,
 * where the filesystem has no RENAME_NOREPLACE, a link (which never replaces
 * one either), checked, and then the removal of the old name.  The file has
 * one of its names, or both, at every moment.
 */
static gboolean
rename_checked(
	AxisVolumeGuard  *guard,
	gint              from_dir,
	const gchar      *from_name,
	guint64           ino,
	gint              to_dir,
	const gchar      *to_name,
	GError          **error
){
	struct stat st;

	if (!look(from_dir, from_name, &st))
		return system_error(error, errno, "Cannot look at the file to move");
	if (!S_ISREG(st.st_mode) || (guint64)st.st_ino != ino)
		return not_contained(error, "The file to move is not the one that was checked.");
	if (!axis_volume_guard_writable(guard, error))
		return FALSE;
	if (renameat2(from_dir, from_name, to_dir, to_name, RENAME_NOREPLACE) == 0) {
		if (!look(to_dir, to_name, &st) || (guint64)st.st_ino != ino) {
			/* The old name was replaced between the look and the rename, so
			 * something else was moved: it goes back, if nothing took its name
			 * (this filesystem has RENAME_NOREPLACE: the rename just made
			 * shows it). */
			if (renameat2(to_dir, to_name, from_dir, from_name, RENAME_NOREPLACE) != 0)
				g_warning("storage: a file moved by mistake keeps its new name: %s", g_strerror(errno));
			return not_contained(error, "The file changed while it was being moved.");
		}
	} else {
		gint err = errno;

		if (err == EEXIST) {
			g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_EXISTS, "A file of that name is there already.");
			return FALSE;
		}
		if (err != EINVAL && err != ENOSYS)
			return system_error(error, err, "Cannot move the file");
		/* No RENAME_NOREPLACE here: a link (which never replaces a name
		 * either), checked before the old name goes.  What is linked is never
		 * moved by mistake: a link of the wrong file is removed again, and the
		 * wrong file keeps its own name. */
		if (!axis_volume_guard_writable(guard, error))
			return FALSE;
		if (linkat(from_dir, from_name, to_dir, to_name, 0) != 0) {
			err = errno;
			if (err == EEXIST) {
				g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_EXISTS, "A file of that name is there already.");
				return FALSE;
			}
			return system_error(error, err, "Cannot move the file");
		}
		if (!look(to_dir, to_name, &st) || (guint64)st.st_ino != ino) {
			/* The old name was replaced between the look and the link: the
			 * new name is a second name of something else, and goes again. */
			if (unlinkat(to_dir, to_name, 0) != 0)
				g_debug("storage: a wrong link could not be removed again: %s", g_strerror(errno));
			return not_contained(error, "The file changed while it was being moved.");
		}
		if (unlinkat(from_dir, from_name, 0) != 0)
			return system_error(error, errno, "Cannot take the file's old name away (it has its new name as well)");
	}
	sync_dir(to_dir);
	sync_dir(from_dir);
	return TRUE;
}

gboolean
axis_volume_write_move_temp(
	AxisVolumeGuard  *guard,
	gint              src_dir,
	const gchar      *src_name,
	guint64           src_ino,
	gint              dst_dir,
	const gchar      *temp_name,
	GError          **error
){
	if (!may_write(guard, src_dir, error) || !on_guard_fs(guard, dst_dir, error))
		return FALSE;
	if (!component_valid(src_name) || axis_volume_write_temp_name_valid(src_name) ||
	    !axis_volume_write_temp_name_valid(temp_name))
		return invalid(error, "A name to move is not allowed.");
	return rename_checked(guard, src_dir, src_name, src_ino, dst_dir, temp_name, error);
}

gboolean
axis_volume_write_move_back(
	AxisVolumeGuard  *guard,
	gint              dir,
	const gchar      *temp_name,
	guint64           ino,
	gint              src_dir,
	const gchar      *src_name,
	GError          **error
){
	if (!may_write(guard, dir, error) || !on_guard_fs(guard, src_dir, error))
		return FALSE;
	if (!axis_volume_write_temp_name_valid(temp_name) || !component_valid(src_name) ||
	    axis_volume_write_temp_name_valid(src_name))
		return invalid(error, "A name to move back is not allowed.");
	return rename_checked(guard, dir, temp_name, ino, src_dir, src_name, error);
}

/* A name a person's library file may be given, or have: one component that
 * is none of Axis's own (a temporary name, the recycle folder, the work
 * area). */
static gboolean
library_name_valid(const gchar *name)
{
	/* (Nor any other name that begins with .axis-: .axis-converted, and any
	 * folder of Axis's to come; add-books-module, design.md section 6e.) */
	return component_valid(name) && !axis_volume_write_temp_name_valid(name) &&
		strcmp(name, AXIS_VOLUME_RECYCLE_DIR) != 0 && strcmp(name, AXIS_VOLUME_WORK_DIR) != 0 &&
		!g_str_has_prefix(name, ".axis-");
}

gboolean
axis_volume_write_rename(
	AxisVolumeGuard  *guard,
	gint              dir,
	const gchar      *from_name,
	guint64           ino,
	const gchar      *to_name,
	GError          **error
){
	if (!may_write(guard, dir, error))
		return FALSE;
	if (!library_name_valid(from_name) || !library_name_valid(to_name) || strcmp(from_name, to_name) == 0)
		return invalid(error, "A name to rename is not allowed.");
	return rename_checked(guard, dir, from_name, ino, dir, to_name, error);
}

/* ── An album's files and folders (add-music-module, stage 8) ───── */

/* Tests: a filesystem that has no RENAME_NOREPLACE; what happens between the
 * look at a thing and its move. */
static gint move_no_noreplace;
static AxisVolumeWriteExchangeHook moving_hook;
static gpointer moving_hook_data;

void
axis_volume_write_test_move_no_noreplace(gboolean on)
{
	g_atomic_int_set(&move_no_noreplace, on ? 1 : 0);
}

void
axis_volume_write_test_moving_hook(
	AxisVolumeWriteExchangeHook hook,
	gpointer                    data
){
	moving_hook = hook;
	moving_hook_data = data;
}

/* The one rename of the two moves below: RENAME_NOREPLACE or nothing. */
static gint
rename_only(
	gint         from_dir,
	const gchar *from_name,
	gint         to_dir,
	const gchar *to_name
){
	if (g_atomic_int_get(&move_no_noreplace)) {
		errno = EINVAL;
		return -1;
	}
	return renameat2(from_dir, from_name, to_dir, to_name, RENAME_NOREPLACE);
}

/* Whether @dir is the folder @ino or is inside it, by the way up to the top of
 * the guard's volume.  %TRUE with @error set when that cannot be told. */
static gboolean
inside_folder(
	AxisVolumeGuard  *guard,
	gint              dir,
	guint64           ino,
	GError          **error
){
	struct stat top;
	struct stat st;
	gint at = openat(dir, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	guint depth;

	if (at < 0 || fstat(axis_volume_guard_get_fd(guard), &top) != 0) {
		system_error(error, errno, "Cannot look at the folder to move to");
		if (at >= 0)
			close(at);
		return TRUE;
	}
	/* (4,096 bytes of path hold no more folders than this.) */
	for (depth = 0; depth < 2048; depth++) {
		gint up;

		if (fstat(at, &st) != 0)
			break;
		if ((guint64)st.st_ino == ino) {
			close(at);
			invalid(error, "A folder cannot be moved into itself.");
			return TRUE;
		}
		if (st.st_ino == top.st_ino && st.st_dev == top.st_dev) {
			close(at);
			return FALSE;
		}
		up = openat(at, "..", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
		if (up < 0)
			break;
		close(at);
		at = up;
	}
	close(at);
	not_contained(error, "Cannot tell where the folder to move to is on its volume.");
	return TRUE;
}

/*
 * @from_name in @from_dir, which must be the regular file or (@folder) the
 * directory @ino, gets the name @to_name in @to_dir by one
 * renameat2(RENAME_NOREPLACE).  Without that call here nothing is changed:
 * there is no link and removal in its place, as there is in rename_checked().
 */
static gboolean
move_checked(
	AxisVolumeGuard  *guard,
	gint              from_dir,
	const gchar      *from_name,
	guint64           ino,
	gint              to_dir,
	const gchar      *to_name,
	gboolean          folder,
	gboolean         *synced,
	GError          **error
){
	const gchar *const what = folder ? "Cannot move the folder" : "Cannot move the file";
	g_autofree gchar *alike = NULL;
	struct stat from;
	struct stat to;
	struct stat st;
	gboolean flushed;

	if (synced != NULL)
		*synced = FALSE;
	if (!may_write(guard, from_dir, error) || !on_guard_fs(guard, to_dir, error))
		return FALSE;
	if ((!library_name_valid(from_name) && !axis_volume_write_temp_name_valid(from_name)) ||
	    (!library_name_valid(to_name) && !axis_volume_write_temp_name_valid(to_name)))
		return invalid(error, "A name to move is not allowed.");
	if (ino == 0)
		return invalid(error, "Only what was looked at can be moved.");
	if (fstat(from_dir, &from) != 0 || fstat(to_dir, &to) != 0)
		return system_error(error, errno, what);
	if (from.st_ino == to.st_ino && strcmp(from_name, to_name) == 0)
		return invalid(error, "A name to move is not allowed.");
	if (!look(from_dir, from_name, &st))
		return system_error(error, errno, folder ? "Cannot look at the folder to move" : "Cannot look at the file to move");
	if ((folder ? !S_ISDIR(st.st_mode) : !S_ISREG(st.st_mode)) || (guint64)st.st_ino != ino ||
	    (guint64)st.st_dev != axis_volume_guard_get_dev(guard))
		return not_contained(error, folder ? "The folder to move is not the one that was checked." :
			"The file to move is not the one that was checked.");
	if (folder && inside_folder(guard, to_dir, ino, error))
		return FALSE;
	/* A name that differs from another only in its letters' case or its Unicode
	 * form is taken: a disk or a share that ignores them has one of the two.
	 * (The thing's own old name does not take its new one.) */
	alike = axis_volume_write_folded_entry(to_dir, to_name);
	if (alike != NULL && !(from.st_ino == to.st_ino && strcmp(alike, from_name) == 0)) {
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_EXISTS, "A name like that one is there already.");
		return FALSE;
	}
	if (moving_hook != NULL)
		moving_hook(moving_hook_data);
	if (!axis_volume_guard_writable(guard, error))
		return FALSE;
	if (rename_only(from_dir, from_name, to_dir, to_name) != 0) {
		const gint err = errno;

		if (err == EEXIST || err == ENOTEMPTY) {
			g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_EXISTS, folder ? "A folder of that name is there already." :
				"A file of that name is there already.");
			return FALSE;
		}
		if (err == EINVAL || err == ENOSYS) {
			g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, "This disk cannot rename without replacing.");
			return FALSE;
		}
		return system_error(error, err, what);
	}
	if (!look(to_dir, to_name, &st) || (guint64)st.st_ino != ino) {
		/* Another thing took the old name between the look and the rename, and
		 * was moved: it goes back, if nothing has its name. */
		if (rename_only(to_dir, to_name, from_dir, from_name) != 0)
			g_warning("storage: a thing moved by mistake keeps its new name: %s", g_strerror(errno));
		sync_dir(to_dir);
		sync_dir(from_dir);
		return not_contained(error, folder ? "The folder changed while it was being moved." :
			"The file changed while it was being moved.");
	}
	flushed = sync_dir(to_dir);
	if (from.st_ino != to.st_ino)
		flushed = sync_dir(from_dir) && flushed;
	if (synced != NULL)
		*synced = flushed;
	return TRUE;
}

gboolean
axis_volume_write_move_file(
	AxisVolumeGuard  *guard,
	gint              from_dir,
	const gchar      *from_name,
	guint64           ino,
	gint              to_dir,
	const gchar      *to_name,
	gboolean         *synced,
	GError          **error
){
	return move_checked(guard, from_dir, from_name, ino, to_dir, to_name, FALSE, synced, error);
}

gboolean
axis_volume_write_move_folder(
	AxisVolumeGuard  *guard,
	gint              from_parent,
	const gchar      *from_name,
	guint64           ino,
	gint              to_parent,
	const gchar      *to_name,
	gboolean         *synced,
	GError          **error
){
	return move_checked(guard, from_parent, from_name, ino, to_parent, to_name, TRUE, synced, error);
}

gboolean
axis_volume_write_restore(
	AxisVolumeGuard     *guard,
	const gchar *const  *parts,
	guint64              ino,
	guint64              size,
	gint                 dst_dir,
	const gchar         *dst_name,
	GError             **error
){
	gint dirs[66];
	guint depth = 0;
	guint n;
	guint i;
	struct stat st;
	gboolean ok = FALSE;

	g_return_val_if_fail(guard != NULL, FALSE);
	if (!may_write(guard, dst_dir, error))
		return FALSE;
	n = parts != NULL ? g_strv_length((gchar **)parts) : 0;
	if (n < 2 || n > 64 || strcmp(parts[0], AXIS_VOLUME_RECYCLE_DIR) != 0)
		return invalid(error, "Only a file inside the recycle folder can be put back from it.");
	for (i = 0; i < n; i++) {
		if (!component_valid(parts[i]))
			return invalid(error, "A recorded place in the recycle folder is not allowed.");
	}
	if (!library_name_valid(dst_name))
		return invalid(error, "The name to put the file back under is not allowed.");

	/* The directories, from the top, none a link or on another filesystem. */
	dirs[0] = axis_volume_guard_get_fd(guard);
	for (i = 0; i + 1 < n; i++) {
		gint next = openat(dirs[depth], parts[i], O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_NOCTTY | O_CLOEXEC);

		if (next < 0) {
			gint err = errno;

			if (err == ENOENT)
				g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "The file is not in the recycle folder "
					"any more.");
			else if (err == ELOOP || err == ENOTDIR)
				not_contained(error, "A folder of the recycle folder is not there as it was.");
			else
				system_error(error, err, "Cannot open a folder of the recycle folder");
			goto out;
		}
		dirs[++depth] = next;
		if (!on_guard_fs(guard, next, error))
			goto out;
	}
	if (!look(dirs[depth], parts[n - 1], &st)) {
		if (errno == ENOENT)
			g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "The file is not in the recycle folder any "
				"more.");
		else
			system_error(error, errno, "Cannot look at a file of the recycle folder");
		goto out;
	}
	if (!S_ISREG(st.st_mode) || (guint64)st.st_ino != ino || (guint64)st.st_size != size) {
		not_contained(error, "The file in the recycle folder is not the one Axis recorded.");
		goto out;
	}
	ok = rename_checked(guard, dirs[depth], parts[n - 1], ino, dst_dir, dst_name, error);

out:
	for (i = depth; i >= 1; i--)
		close(dirs[i]);
	return ok;
}

gboolean
axis_volume_write_remove_moved(
	AxisVolumeGuard            *guard,
	gint                        dir,
	const gchar                *name,
	guint64                     ino,
	guint64                     size,
	gint64                      mtime_ns,
	gint64                      ctime_ns,
	AxisVolumeRecycledOutcome  *outcome,
	GError                    **error
){
	struct stat st;
	struct stat named;
	gint fd;

	*outcome = AXIS_VOLUME_RECYCLED_CHANGED;
	if (!may_write(guard, dir, error))
		return FALSE;
	if (!component_valid(name) || axis_volume_write_temp_name_valid(name))
		return invalid(error, "The download's file name is not allowed.");
	if (ino == 0 || mtime_ns == 0 || ctime_ns == 0)
		return invalid(error, "The download's file is not known by its inode and its times.");
	/* Not opened unless it is a regular file (a device is never opened). */
	if (!look(dir, name, &named)) {
		if (errno == ENOENT) {
			*outcome = AXIS_VOLUME_RECYCLED_GONE;
			return TRUE;
		}
		return system_error(error, errno, "Cannot look at the download's file");
	}
	if (!S_ISREG(named.st_mode))
		return TRUE;
	fd = openat(dir, name, O_RDONLY | O_NOFOLLOW | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0) {
		if (errno == ENOENT) {
			*outcome = AXIS_VOLUME_RECYCLED_GONE;
			return TRUE;
		}
		if (errno == ELOOP)
			return TRUE;
		return system_error(error, errno, "Cannot open the download's file");
	}
	/* On the descriptor: the very file copied, untouched since (a file
	 * deleted and another made at its name can have its inode number and its
	 * size; not its times). */
	if (fstat(fd, &st) != 0) {
		gint err = errno;

		close(fd);
		return system_error(error, err, "Cannot look at the download's file");
	}
	if (!S_ISREG(st.st_mode) || (guint64)st.st_ino != ino || (guint64)st.st_size != size ||
	    (guint64)st.st_dev != axis_volume_guard_get_dev(guard) ||
	    (gint64)st.st_mtim.tv_sec * G_GINT64_CONSTANT(1000000000) + st.st_mtim.tv_nsec != mtime_ns ||
	    (gint64)st.st_ctim.tv_sec * G_GINT64_CONSTANT(1000000000) + st.st_ctim.tv_nsec != ctime_ns) {
		close(fd);
		return TRUE;
	}
	/* Its name still leads to it, just before it goes. */
	if (!look(dir, name, &named)) {
		gboolean gone = errno == ENOENT;

		close(fd);
		if (gone)
			*outcome = AXIS_VOLUME_RECYCLED_GONE;
		return TRUE;
	}
	if (named.st_ino != st.st_ino || named.st_dev != st.st_dev) {
		close(fd);
		return TRUE;
	}
	if (!axis_volume_guard_writable(guard, error)) {
		close(fd);
		return FALSE;
	}
	if (unlinkat(dir, name, 0) != 0) {
		gint err = errno;

		close(fd);
		if (err == ENOENT) {
			*outcome = AXIS_VOLUME_RECYCLED_GONE;
			return TRUE;
		}
		return system_error(error, err, "Cannot remove the download's file");
	}
	close(fd);
	sync_dir(dir);
	*outcome = AXIS_VOLUME_RECYCLED_REMOVED;
	return TRUE;
}

/* ── Copying ────────────────────────────────────────────────────── */

static gboolean
write_all(
	gint          fd,
	const guchar *data,
	gsize         length,
	gint         *err
){
	while (length > 0) {
		gssize n = write(fd, data, length);

		if (n < 0) {
			if (errno == EINTR)
				continue;
			*err = errno;
			return FALSE;
		}
		if (n == 0) {
			*err = EIO;
			return FALSE;
		}
		data += n;
		length -= (gsize)n;
	}
	return TRUE;
}

/* The temporary copy goes again (a copy: its source is still there). */
static void
drop_copy(
	gint         dir,
	const gchar *temp_name,
	guint64      ino
){
	struct stat st;

	if (look(dir, temp_name, &st) && S_ISREG(st.st_mode) && (guint64)st.st_ino == ino &&
	    unlinkat(dir, temp_name, 0) != 0)
		g_warning("storage: a temporary copy could not be removed: %s", g_strerror(errno));
}

/*
 * The same file, untouched, from @a (before its first byte was read) to @b
 * (after its last): a write changes its modification time (unless something
 * set it back) and its change time, and anything else done to it (a mode, an
 * owner, a link, times set by hand) the latter.
 *
 * One change of the change time is not a change of what was read: the file
 * deleted meanwhile (no name left, its data unwritten: the same size and
 * modification time), with nothing at its name in @dir now.  What was read
 * is all of it, and nothing can remove it afterwards, so the copy stands, as
 * the import promises.  A file renamed over its name also leaves the one
 * read without a name, unwritten; its name then leads to the other, newer
 * file, and the copy is of what was replaced: a change.  Without @name
 * (-1, %NULL) the two cannot be told apart, and neither stands.
 */
static gboolean
same_source(
	const struct stat *a,
	const struct stat *b,
	gint               dir,
	const gchar       *name
){
	struct stat st;

	if (a->st_size != b->st_size || a->st_ino != b->st_ino || a->st_dev != b->st_dev ||
	    a->st_mtim.tv_sec != b->st_mtim.tv_sec || a->st_mtim.tv_nsec != b->st_mtim.tv_nsec)
		return FALSE;
	if (a->st_ctim.tv_sec == b->st_ctim.tv_sec && a->st_ctim.tv_nsec == b->st_ctim.tv_nsec)
		return TRUE;
	if (a->st_nlink == 0 || b->st_nlink != 0 || dir < 0 || name == NULL)
		return FALSE;
	return fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW) != 0 && errno == ENOENT;
}

gboolean
axis_volume_write_copy_temp(
	AxisVolumeGuard     *guard,
	gint                 source,
	gint                 src_dir,
	const gchar         *src_name,
	guint64              size,
	gint                 dst_dir,
	const gchar         *temp_name,
	AxisVolumeCopyStep   step,
	gpointer             step_data,
	guint64             *ino_out,
	AxisVolumeSourceId  *copied,
	gchar              **checksum_out,
	GError             **error
){
	g_autoptr(GChecksum) written_sum = NULL;
	g_autoptr(GChecksum) read_sum = NULL;
	g_autofree guchar *buffer = NULL;
	g_autofree gchar *expected = NULL;
	struct stat before;
	struct stat after;
	struct stat st;
	guint64 offset = 0;
	guint64 ino;
	gint64 last_step;
	gint64 last_check;
	gint err = 0;
	gint fd;

	*ino_out = 0;
	*checksum_out = NULL;
	if (copied != NULL)
		memset(copied, 0, sizeof(*copied));
	if (!may_write(guard, dst_dir, error))
		return FALSE;
	if (!axis_volume_write_temp_name_valid(temp_name))
		return invalid(error, "A temporary name is not allowed.");
	/* What the file is, on the descriptor it is read through, before its
	 * first byte is: what is copied is this, or nothing. */
	if (fstat(source, &before) != 0)
		return system_error(error, errno, "Cannot read the download's file");
	if (!S_ISREG(before.st_mode) || (guint64)before.st_size != size)
		return not_contained(error, "The download's file is not the one that was checked.");

	fd = openat(dst_dir, temp_name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_NOCTTY | O_CLOEXEC, 0644);
	if (fd < 0) {
		if (errno == EEXIST) {
			g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_EXISTS, "The temporary name is taken already.");
			return FALSE;
		}
		return system_error(error, errno, "Cannot make the temporary file");
	}
	if (fstat(fd, &st) != 0) {
		err = errno;
		close(fd);
		if (unlinkat(dst_dir, temp_name, 0) != 0)
			g_warning("storage: a temporary file could not be removed: %s", g_strerror(errno));
		return system_error(error, err, "Cannot read the temporary file");
	}
	ino = (guint64)st.st_ino;
	*ino_out = ino;
	if (step != NULL && !step(step_data, ino, 0, error))
		goto fail;

	buffer = g_malloc(COPY_CHUNK);
	written_sum = g_checksum_new(G_CHECKSUM_SHA256);
	last_step = last_check = g_get_monotonic_time();
	while (offset < size) {
		gsize want = (gsize)MIN((guint64)COPY_CHUNK, size - offset);
		gssize n = pread(source, buffer, want, (off_t)offset);
		gint64 now;

		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0) {
			system_error(error, errno, "Cannot read the download's file");
			goto fail;
		}
		if (n == 0) {
			not_contained(error, "The download's file became shorter while it was copied.");
			goto fail;
		}
		if (!axis_volume_guard_writable(guard, error))
			goto fail;
		g_checksum_update(written_sum, buffer, n);
		if (!write_all(fd, buffer, (gsize)n, &err)) {
			system_error(error, err, "Cannot write the copy");
			goto fail;
		}
		offset += (guint64)n;
		now = g_get_monotonic_time();
		/* The whole size is said once, below: written, the source the same
		 * throughout, and flushed. */
		if (step != NULL && offset < size && now - last_step >= COPY_STEP_US) {
			last_step = now;
			if (!step(step_data, ino, offset, error))
				goto fail;
		}
		if (now - last_check >= COPY_CHECK_US) {
			last_check = now;
			if (!axis_volume_guard_check(guard, error))
				goto fail;
		}
	}
	/* Nothing more than what was checked, and the same file throughout, to
	 * the nanosecond of both its times.  Anything done to it after this is
	 * for its removal to find (axis_volume_write_remove_moved(), given
	 * *@copied). */
	{
		guchar extra;
		gssize n = pread(source, &extra, 1, (off_t)size);

		if (n != 0 || fstat(source, &after) != 0 || !same_source(&before, &after, src_dir, src_name)) {
			not_contained(error, "The download's file changed while it was copied.");
			goto fail;
		}
	}
	if (fsync(fd) != 0) {
		system_error(error, errno, "Cannot flush the copy to the disk");
		goto fail;
	}
	/* So that reading it back reads the disk, not the cache, where the
	 * system lets it. */
	(void)posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED);
	if (step != NULL && !step(step_data, ino, offset, error))
		goto fail;
	close(fd);
	fd = -1;

	/* Read back what was written, from the start. */
	fd = openat(dst_dir, temp_name, O_RDONLY | O_NOFOLLOW | O_NOCTTY | O_CLOEXEC);
	if (fd < 0 || fstat(fd, &st) != 0 || (guint64)st.st_ino != ino) {
		not_contained(error, "The copy could not be read back.");
		goto fail;
	}
	if ((guint64)st.st_size != size) {
		g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "The copy has %" G_GUINT64_FORMAT " bytes, not %"
			G_GUINT64_FORMAT ".", (guint64)st.st_size, size);
		goto fail;
	}
	(void)posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED);
	read_sum = g_checksum_new(G_CHECKSUM_SHA256);
	offset = 0;
	for (;;) {
		gssize n = read(fd, buffer, COPY_CHUNK);

		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0) {
			system_error(error, errno, "Cannot read the copy back");
			goto fail;
		}
		if (n == 0)
			break;
		g_checksum_update(read_sum, buffer, n);
		offset += (guint64)n;
	}
	close(fd);
	fd = -1;
	expected = g_strdup(g_checksum_get_string(written_sum));
	if (offset != size || strcmp(expected, g_checksum_get_string(read_sum)) != 0) {
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED,
			"The copy read back is not what was written: its checksum differs.");
		goto fail;
	}
	*checksum_out = g_steal_pointer(&expected);
	if (copied != NULL) {
		copied->ino = (guint64)before.st_ino;
		copied->size = (guint64)before.st_size;
		copied->mtime_ns = (gint64)before.st_mtim.tv_sec * G_GINT64_CONSTANT(1000000000) + before.st_mtim.tv_nsec;
		copied->ctime_ns = (gint64)before.st_ctim.tv_sec * G_GINT64_CONSTANT(1000000000) + before.st_ctim.tv_nsec;
	}
	return TRUE;

fail:
	if (fd >= 0)
		close(fd);
	drop_copy(dst_dir, temp_name, ino);
	return FALSE;
}

/* The written file as it was proven: the same inode, size and both
 * times (anything done to it after changes its change time). */
static gboolean
same_written(
	const struct stat *proven,
	const struct stat *now
){
	return proven->st_ino == now->st_ino && proven->st_dev == now->st_dev && proven->st_size == now->st_size &&
		proven->st_mtim.tv_sec == now->st_mtim.tv_sec && proven->st_mtim.tv_nsec == now->st_mtim.tv_nsec &&
		proven->st_ctim.tv_sec == now->st_ctim.tv_sec && proven->st_ctim.tv_nsec == now->st_ctim.tv_nsec;
}

const gchar *
axis_volume_written_refusal_name(AxisVolumeWrittenRefusal refusal)
{
	/* In the enum's order. */
	static const gchar *const names[] = { "none", "writer", "no_checksum", "readback_empty", "readback_changed",
		"readback_differs", "source_changed" };

	G_STATIC_ASSERT(G_N_ELEMENTS(names) == AXIS_VOLUME_WRITTEN_N);
	return (guint)refusal < G_N_ELEMENTS(names) ? names[refusal] : "none";
}

static void
source_id(
	const struct stat   *st,
	AxisVolumeSourceId  *id
){
	if (id == NULL)
		return;
	id->ino = (guint64)st->st_ino;
	id->size = (guint64)st->st_size;
	id->mtime_ns = (gint64)st->st_mtim.tv_sec * G_GINT64_CONSTANT(1000000000) + st->st_mtim.tv_nsec;
	id->ctime_ns = (gint64)st->st_ctim.tv_sec * G_GINT64_CONSTANT(1000000000) + st->st_ctim.tv_nsec;
}

gboolean
axis_volume_write_written_temp_full(
	AxisVolumeGuard      *guard,
	gint                  source,
	gint                  src_dir,
	const gchar          *src_name,
	guint64               size,
	gint                  dst_dir,
	const gchar          *temp_name,
	guint                 mode,
	AxisVolumeCopyStep    step,
	gpointer              step_data,
	AxisVolumeWriteFunc   write_func,
	gpointer              write_data,
	guint64              *ino_out,
	guint64              *written_out,
	AxisVolumeSourceId   *copied,
	AxisVolumeSourceId   *made,
	gchar               **checksum_out,
	AxisVolumeWrittenRefusal *refusal,
	gchar               **refused,
	GError              **error
){
	g_autoptr(GChecksum) read_sum = NULL;
	g_autofree guchar *buffer = NULL;
	g_autofree gchar *proven_sum = NULL;
	struct stat before;
	struct stat after;
	struct stat proven;
	struct stat st;
	guint64 offset = 0;
	guint64 ino;
	gint err = 0;
	gint fd;

	*ino_out = 0;
	*written_out = 0;
	*checksum_out = NULL;
	*refused = NULL;
	*refusal = AXIS_VOLUME_WRITTEN_OK;
	if (copied != NULL)
		memset(copied, 0, sizeof(*copied));
	if (made != NULL)
		memset(made, 0, sizeof(*made));
	if (!may_write(guard, dst_dir, error))
		return FALSE;
	if (!axis_volume_write_temp_name_valid(temp_name))
		return invalid(error, "A temporary name is not allowed.");
	if (fstat(source, &before) != 0)
		return system_error(error, errno, "Cannot read the download's file");
	if (!S_ISREG(before.st_mode) || (guint64)before.st_size != size) {
		*refusal = AXIS_VOLUME_WRITTEN_SOURCE_CHANGED;
		return not_contained(error, "The download's file is not the one that was checked.");
	}

	fd = openat(dst_dir, temp_name, O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_NOCTTY | O_CLOEXEC,
		(mode_t)(mode & 0777));
	if (fd < 0) {
		if (errno == EEXIST) {
			g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_EXISTS, "The temporary name is taken already.");
			return FALSE;
		}
		return system_error(error, errno, "Cannot make the temporary file");
	}
	if (fstat(fd, &st) != 0) {
		err = errno;
		close(fd);
		if (unlinkat(dst_dir, temp_name, 0) != 0)
			g_warning("storage: a temporary file could not be removed: %s", g_strerror(errno));
		return system_error(error, err, "Cannot read the temporary file");
	}
	ino = (guint64)st.st_ino;
	*ino_out = ino;
	if (step != NULL && !step(step_data, ino, 0, error))
		goto fail;
	if (!axis_volume_guard_writable(guard, error))
		goto fail;
	if (lseek(source, 0, SEEK_SET) != 0) {
		system_error(error, errno, "Cannot read the download's file");
		goto fail;
	}
	memset(&proven, 0, sizeof(proven));
	if (!write_func(write_data, source, fd, &proven, &proven_sum, refused)) {
		*refusal = AXIS_VOLUME_WRITTEN_WRITER;
		g_clear_pointer(&proven_sum, g_free);
		if (*refused == NULL)
			*refused = g_strdup("it could not be written");
		goto fail;
	}
	/* What it proved, by its checksum: without one there is nothing to
	 * compare the reading back with. */
	if (proven_sum == NULL || strlen(proven_sum) != 64) {
		*refusal = AXIS_VOLUME_WRITTEN_NO_CHECKSUM;
		*refused = g_strdup("the writer gave no checksum of what it proved");
		goto fail;
	}
	/* What was proven, and nothing else: a file, not empty, this one. */
	if (!S_ISREG(proven.st_mode) || proven.st_size <= 0 || (guint64)proven.st_ino != ino) {
		*refusal = proven.st_size <= 0 ? AXIS_VOLUME_WRITTEN_READBACK_EMPTY : AXIS_VOLUME_WRITTEN_READBACK_CHANGED;
		*refused = g_strdup(proven.st_size <= 0 ? "the written file is empty" :
			"the written file is not the one that was proven");
		goto fail;
	}
	/* The same file throughout, to the nanosecond of both its times. */
	if (fstat(source, &after) != 0 || !same_source(&before, &after, src_dir, src_name)) {
		*refusal = AXIS_VOLUME_WRITTEN_SOURCE_CHANGED;
		not_contained(error, "The download's file changed while it was written anew.");
		goto fail;
	}
	if (!axis_volume_guard_check(guard, error))
		goto fail;
	if (fsync(fd) != 0) {
		system_error(error, errno, "Cannot flush the written file to the disk");
		goto fail;
	}
	(void)posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED);
	if (fstat(fd, &st) != 0 || (guint64)st.st_ino != ino || !S_ISREG(st.st_mode)) {
		not_contained(error, "The written file could not be read back.");
		goto fail;
	}
	if (!same_written(&proven, &st)) {
		*refusal = AXIS_VOLUME_WRITTEN_READBACK_CHANGED;
		*refused = g_strdup("the written file changed after it was proven");
		goto fail;
	}
	if (step != NULL && !step(step_data, ino, (guint64)st.st_size, error))
		goto fail;
	close(fd);
	fd = -1;

	/* Read back what was written, from the start, on a descriptor of its
	 * own. */
	fd = openat(dst_dir, temp_name, O_RDONLY | O_NOFOLLOW | O_NOCTTY | O_CLOEXEC);
	if (fd < 0 || fstat(fd, &st) != 0 || (guint64)st.st_ino != ino) {
		/* (Another file at its name; not a file that cannot be opened.) */
		if (fd >= 0 && fstat(fd, &st) == 0 && (guint64)st.st_ino != ino)
			*refusal = AXIS_VOLUME_WRITTEN_READBACK_CHANGED;
		not_contained(error, "The written file could not be read back.");
		goto fail;
	}
	(void)posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED);
	buffer = g_malloc(COPY_CHUNK);
	read_sum = g_checksum_new(G_CHECKSUM_SHA256);
	for (;;) {
		gssize n = read(fd, buffer, COPY_CHUNK);

		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0) {
			system_error(error, errno, "Cannot read the written file back");
			goto fail;
		}
		if (n == 0)
			break;
		g_checksum_update(read_sum, buffer, n);
		offset += (guint64)n;
	}
	if (fstat(fd, &after) != 0 || !same_written(&proven, &st) || !same_written(&proven, &after)) {
		*refusal = AXIS_VOLUME_WRITTEN_READBACK_CHANGED;
		*refused = g_strdup("the written file changed after it was proven");
		goto fail;
	}
	close(fd);
	fd = -1;
	if (offset != (guint64)st.st_size) {
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "The written file read back is not of its size.");
		goto fail;
	}
	if (offset == 0 || offset != (guint64)proven.st_size) {
		*refusal = offset == 0 ? AXIS_VOLUME_WRITTEN_READBACK_EMPTY : AXIS_VOLUME_WRITTEN_READBACK_CHANGED;
		*refused = g_strdup_printf("the written file read back is of %" G_GUINT64_FORMAT " bytes, not the %"
			G_GUINT64_FORMAT " that were proven", offset, (guint64)proven.st_size);
		goto fail;
	}
	/* The bytes read back from the disk are the bytes proven: compared, as a
	 * copy's are (axis_volume_write_copy_temp()), and only then a verified
	 * copy's checksum. */
	if (g_ascii_strcasecmp(proven_sum, g_checksum_get_string(read_sum)) != 0) {
		*refusal = AXIS_VOLUME_WRITTEN_READBACK_DIFFERS;
		*refused = g_strdup("the written file read back from the disk is not the file that was proven: its checksum "
			"differs");
		goto fail;
	}
	*written_out = offset;
	*checksum_out = g_strdup(g_checksum_get_string(read_sum));
	source_id(&before, copied);
	/* (Its last look, once its last byte was read back.) */
	source_id(&after, made);
	return TRUE;

fail:
	if (fd >= 0)
		close(fd);
	drop_copy(dst_dir, temp_name, ino);
	return FALSE;
}

gboolean
axis_volume_write_written_temp(
	AxisVolumeGuard      *guard,
	gint                  source,
	gint                  src_dir,
	const gchar          *src_name,
	guint64               size,
	gint                  dst_dir,
	const gchar          *temp_name,
	AxisVolumeCopyStep    step,
	gpointer              step_data,
	AxisVolumeWriteFunc   write_func,
	gpointer              write_data,
	guint64              *ino_out,
	guint64              *written_out,
	AxisVolumeSourceId   *copied,
	gchar               **checksum_out,
	gchar               **refused,
	GError              **error
){
	AxisVolumeWrittenRefusal refusal;

	return axis_volume_write_written_temp_full(guard, source, src_dir, src_name, size, dst_dir, temp_name,
		AXIS_VOLUME_WRITTEN_MODE, step, step_data, write_func, write_data, ino_out, written_out, copied, NULL, checksum_out,
		&refusal, refused, error);
}

/* ── Final names ────────────────────────────────────────────────── */

gboolean
axis_volume_write_new_file(
	AxisVolumeGuard  *guard,
	gint              dir,
	const gchar      *temp_name,
	const gchar      *final_name,
	const guint8     *data,
	gsize             size,
	guint             mode,
	GError          **error
){
	struct stat st;
	gsize done = 0;
	gint fd;

	if (!may_write(guard, dir, error))
		return FALSE;
	if (!axis_volume_write_temp_name_valid(temp_name) || !component_valid(final_name) ||
	    axis_volume_write_temp_name_valid(final_name) || final_name[0] == '.')
		return invalid(error, "A final name is not allowed.");
	fd = openat(dir, temp_name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_NOCTTY | O_CLOEXEC, mode & 0777);
	if (fd < 0)
		return system_error(error, errno, "Cannot make the file");
	while (done < size) {
		ssize_t n = write(fd, data + done, size - done);

		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0) {
			gint err = n < 0 ? errno : EIO;

			close(fd);
			unlinkat(dir, temp_name, 0);
			return system_error(error, err, "Cannot write the file");
		}
		done += (gsize)n;
	}
	if (fsync(fd) != 0 || fstat(fd, &st) != 0) {
		gint err = errno;

		close(fd);
		unlinkat(dir, temp_name, 0);
		return system_error(error, err, "Cannot write the file to the disk");
	}
	close(fd);
	if (!axis_volume_write_publish(guard, dir, temp_name, (guint64)st.st_ino, final_name, error)) {
		struct stat now;

		/* (Only the very file made here.) */
		if (look(dir, temp_name, &now) && S_ISREG(now.st_mode) && now.st_ino == st.st_ino)
			unlinkat(dir, temp_name, 0);
		return FALSE;
	}
	return TRUE;
}

gboolean
axis_volume_write_publish(
	AxisVolumeGuard  *guard,
	gint              dir,
	const gchar      *temp_name,
	guint64           temp_ino,
	const gchar      *final_name,
	GError          **error
){
	return axis_volume_write_publish_synced(guard, dir, temp_name, temp_ino, final_name, NULL, error);
}

gboolean
axis_volume_write_publish_synced(
	AxisVolumeGuard  *guard,
	gint              dir,
	const gchar      *temp_name,
	guint64           temp_ino,
	const gchar      *final_name,
	gboolean         *synced,
	GError          **error
){
	struct stat st;

	if (synced != NULL)
		*synced = FALSE;
	if (!may_write(guard, dir, error))
		return FALSE;
	if (!axis_volume_write_temp_name_valid(temp_name) || !component_valid(final_name) ||
	    axis_volume_write_temp_name_valid(final_name) || final_name[0] == '.')
		return invalid(error, "A final name is not allowed.");
	if (!look(dir, temp_name, &st))
		return system_error(error, errno, "Cannot look at the temporary file");
	if (!S_ISREG(st.st_mode) || (guint64)st.st_ino != temp_ino)
		return not_contained(error, "The temporary name leads to another file than Axis made.");
	if (renameat2(dir, temp_name, dir, final_name, RENAME_NOREPLACE) != 0) {
		gint err = errno;

		if (err == EEXIST) {
			g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_EXISTS, "A file of that name is there already.");
			return FALSE;
		}
		if (err != EINVAL && err != ENOSYS)
			return system_error(error, err, "Cannot give the file its name");
		/* No RENAME_NOREPLACE here: a link never replaces a name either. */
		if (!axis_volume_guard_writable(guard, error))
			return FALSE;
		if (linkat(dir, temp_name, dir, final_name, 0) != 0) {
			err = errno;
			if (err == EEXIST) {
				g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_EXISTS, "A file of that name is there already.");
				return FALSE;
			}
			return system_error(error, err, "Cannot give the file its name");
		}
		if (!look(dir, final_name, &st) || (guint64)st.st_ino != temp_ino)
			return not_contained(error, "The final name does not lead to the file placed.");
		if (unlinkat(dir, temp_name, 0) != 0)
			g_warning("storage: a temporary name could not be removed after its link: %s", g_strerror(errno));
	}
	if (!look(dir, final_name, &st) || (guint64)st.st_ino != temp_ino)
		return not_contained(error, "The final name does not lead to the file placed.");
	if (sync_published(dir)) {
		if (synced != NULL)
			*synced = TRUE;
	} else {
		g_warning("storage: a file has its final name, but its folder could not be flushed to the disk");
	}
	return TRUE;
}

gboolean
axis_volume_write_swap(
	AxisVolumeGuard  *guard,
	gint              dir,
	const gchar      *temp_name,
	guint64           temp_ino,
	const gchar      *final_name,
	guint64           old_ino,
	GError          **error
){
	return axis_volume_write_swap_synced(guard, dir, temp_name, temp_ino, final_name, old_ino, NULL, error);
}

gboolean
axis_volume_write_swap_synced(
	AxisVolumeGuard  *guard,
	gint              dir,
	const gchar      *temp_name,
	guint64           temp_ino,
	const gchar      *final_name,
	guint64           old_ino,
	gboolean         *synced,
	GError          **error
){
	struct stat temp_st;
	struct stat final_st;

	if (synced != NULL)
		*synced = FALSE;
	if (!may_write(guard, dir, error))
		return FALSE;
	if (!axis_volume_write_temp_name_valid(temp_name) || !component_valid(final_name) ||
	    axis_volume_write_temp_name_valid(final_name) || final_name[0] == '.')
		return invalid(error, "A final name is not allowed.");
	if (!look(dir, temp_name, &temp_st) || !S_ISREG(temp_st.st_mode) || (guint64)temp_st.st_ino != temp_ino)
		return not_contained(error, "The temporary name leads to another file than Axis made.");
	if (!look(dir, final_name, &final_st) || !S_ISREG(final_st.st_mode) || (guint64)final_st.st_ino != old_ino)
		return not_contained(error, "The file to replace is not the one Axis knows.");
	if (final_st.st_nlink < 2)
		return not_contained(error, "The file to replace has no other name: its name in the recycle folder must be "
			"made first.");
	if (g_atomic_int_get(&no_exchange) || renameat2(dir, temp_name, dir, final_name, RENAME_EXCHANGE) != 0) {
		const gint err = g_atomic_int_get(&no_exchange) ? EINVAL : errno;

		if (err == EINVAL || err == ENOSYS) {
			g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
				"This filesystem cannot swap two names at once.");
			return FALSE;
		}
		return system_error(error, err, "Cannot swap the new file in");
	}
	if (exchanged_hook != NULL)
		exchanged_hook(exchanged_hook_data);
	/* Another file under the final name was put there after the exchange (a
	 * program that saves by a rename): it keeps that name. */
	if (!look(dir, final_name, &final_st) || (guint64)final_st.st_ino != temp_ino)
		return not_contained(error, "Another file took the name just after the new file was swapped in.");
	if (!look(dir, temp_name, &temp_st) || (guint64)temp_st.st_ino != old_ino) {
		/* Something else was there: put the names back as they were. */
		if (renameat2(dir, temp_name, dir, final_name, RENAME_EXCHANGE) != 0)
			g_warning("storage: a swap could not be undone: %s", g_strerror(errno));
		return not_contained(error, "The file to replace changed while it was being replaced.");
	}
	if (sync_published(dir)) {
		if (synced != NULL)
			*synced = TRUE;
	} else {
		g_warning("storage: a new file has its final name, but its folder could not be flushed to the disk");
	}
	return TRUE;
}

/* ── The recycle folder ─────────────────────────────────────────── */

/* The folder @name in @parent, made as needed.  With @synced (else nothing
 * more than axis_volume_write_mkdir() does), @parent is flushed also when the
 * folder was there already, since an earlier try may have made it and failed
 * to flush it; a flush that fails makes *@synced %FALSE, and nothing makes it
 * %TRUE again. */
static gint
open_recycle_folder(
	AxisVolumeGuard  *guard,
	gint              parent,
	const gchar      *name,
	guint             dir_mode,
	gboolean         *synced,
	GError          **error
){
	gboolean made_synced = TRUE;
	gint fd = axis_volume_write_mkdir_synced(guard, parent, name, dir_mode, NULL, NULL, &made_synced, error);

	if (fd >= 0 && synced != NULL && (!made_synced || !sync_dir(parent)))
		*synced = FALSE;
	return fd;
}

/* The place @where in the recycle folder, made as needed. */
static gint
open_recycle(
	AxisVolumeGuard     *guard,
	const gchar *const  *where,
	guint                dir_mode,
	gboolean            *synced,
	GError             **error
){
	gint dir;
	guint i;

	dir = open_recycle_folder(guard, axis_volume_guard_get_fd(guard), AXIS_VOLUME_RECYCLE_DIR, dir_mode, synced,
		error);
	for (i = 0; dir >= 0 && where != NULL && where[i] != NULL; i++) {
		gint next = open_recycle_folder(guard, dir, where[i], dir_mode, synced, error);

		close(dir);
		dir = next;
		if (i >= 64) {
			if (dir >= 0)
				close(dir);
			invalid(error, "The place in the recycle folder is too deep.");
			return -1;
		}
	}
	return dir;
}

/* @base, or @base and ".n", within 255 bytes. */
gchar *
axis_volume_write_recycle_candidate(
	const gchar *base,
	guint        n
){
	gchar suffix[16];
	gsize room;

	if (n == 0)
		return g_strdup(base);
	g_snprintf(suffix, sizeof(suffix), ".%u", n);
	room = 255 - strlen(suffix);
	return g_strdup_printf("%.*s%s", (gint)MIN(strlen(base), room), base, suffix);
}

gboolean
axis_volume_write_retire(
	AxisVolumeGuard      *guard,
	gint                  src_dir,
	const gchar          *src_name,
	guint64               src_ino,
	const gchar *const   *where,
	guint                 dir_mode,
	AxisVolumeRetireHow   how,
	gchar               **recycle_name,
	GError              **error
){
	return axis_volume_write_retire_synced(guard, src_dir, src_name, src_ino, where, dir_mode, how, recycle_name, NULL,
		error);
}

gboolean
axis_volume_write_retire_as(
	AxisVolumeGuard      *guard,
	gint                  src_dir,
	const gchar          *src_name,
	guint64               src_ino,
	const gchar          *as_name,
	const gchar *const   *where,
	guint                 dir_mode,
	AxisVolumeRetireHow   how,
	gchar               **recycle_name,
	gboolean             *synced,
	GError              **error
){
	g_autofree gchar *chosen = NULL;
	gboolean flushed = TRUE;
	struct stat st;
	gint dir;
	guint n;

	*recycle_name = NULL;
	if (synced != NULL)
		*synced = FALSE;
	if (!may_write(guard, src_dir, error))
		return FALSE;
	if (!component_valid(src_name) || !component_valid(as_name))
		return invalid(error, "The name to retire is not allowed.");
	if (!look(src_dir, src_name, &st))
		return system_error(error, errno, "Cannot look at the file to retire");
	if (!S_ISREG(st.st_mode) || (guint64)st.st_ino != src_ino)
		return not_contained(error, "The file to retire is not the one Axis knows.");
	dir = open_recycle(guard, where, dir_mode, synced != NULL ? &flushed : NULL, error);
	if (dir < 0)
		return FALSE;

	for (n = 0; n < RECYCLE_TRIES; n++) {
		gint rc;

		g_free(chosen);
		chosen = axis_volume_write_recycle_candidate(as_name, n);
		if (!axis_volume_guard_writable(guard, error)) {
			close(dir);
			return FALSE;
		}
		if (how == AXIS_VOLUME_RETIRE_LINK) {
			rc = linkat(src_dir, src_name, dir, chosen, 0);
		} else {
			rc = renameat2(src_dir, src_name, dir, chosen, RENAME_NOREPLACE);
			if (rc != 0 && (errno == EINVAL || errno == ENOSYS)) {
				/* No RENAME_NOREPLACE: a link, then the library's name goes
				 * once the recycle folder's name is certainly the file. */
				rc = linkat(src_dir, src_name, dir, chosen, 0);
				if (rc == 0) {
					struct stat a;
					struct stat b;

					if (!look(dir, chosen, &a) || (guint64)a.st_ino != src_ino || !look(src_dir, src_name, &b) ||
					    (guint64)b.st_ino != src_ino) {
						close(dir);
						return not_contained(error, "The file to retire changed while it was being retired.");
					}
					if (unlinkat(src_dir, src_name, 0) != 0) {
						gint err = errno;

						close(dir);
						return system_error(error, err, "Cannot take the old file's name away (it is in the "
							"recycle folder as well)");
					}
				}
			}
		}
		if (rc == 0)
			break;
		if (errno != EEXIST) {
			gint err = errno;

			close(dir);
			return system_error(error, err, "Cannot retire the old file");
		}
	}
	if (n == RECYCLE_TRIES) {
		close(dir);
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_EXISTS, "The recycle folder has too many files of that name.");
		return FALSE;
	}
	if (!look(dir, chosen, &st) || (guint64)st.st_ino != src_ino) {
		/* Something else was moved: put it back where it was, if nothing
		 * took that name meanwhile. */
		if (how == AXIS_VOLUME_RETIRE_MOVE && renameat2(dir, chosen, src_dir, src_name, RENAME_NOREPLACE) != 0)
			g_warning("storage: a file retired by mistake stays in the recycle folder: %s", g_strerror(errno));
		close(dir);
		return not_contained(error, "The file to retire changed while it was being retired.");
	}
	/* (Both are flushed, whatever the first says.) */
	if (!sync_dir(dir))
		flushed = FALSE;
	if (!sync_dir(src_dir))
		flushed = FALSE;
	close(dir);
	if (synced != NULL)
		*synced = flushed;
	*recycle_name = g_steal_pointer(&chosen);
	return TRUE;
}

gboolean
axis_volume_write_retire_synced(
	AxisVolumeGuard      *guard,
	gint                  src_dir,
	const gchar          *src_name,
	guint64               src_ino,
	const gchar *const   *where,
	guint                 dir_mode,
	AxisVolumeRetireHow   how,
	gchar               **recycle_name,
	gboolean             *synced,
	GError              **error
){
	return axis_volume_write_retire_as(guard, src_dir, src_name, src_ino, src_name, where, dir_mode, how, recycle_name,
		synced, error);
}

static AxisVolumeWriteExchangeHook removing_hook;
static gpointer removing_hook_data;

void
axis_volume_write_test_removing_hook(
	AxisVolumeWriteExchangeHook hook,
	gpointer                    data
){
	removing_hook = hook;
	removing_hook_data = data;
}

gboolean
axis_volume_write_remove_recycled(
	AxisVolumeGuard            *guard,
	const gchar *const         *parts,
	guint64                     ino,
	guint64                     size,
	AxisVolumeRecycledOutcome  *outcome,
	GError                    **error
){
	gint dirs[66];
	guint depth = 0;
	guint n;
	guint i;
	struct stat st;
	gboolean ok = TRUE;

	*outcome = AXIS_VOLUME_RECYCLED_CHANGED;
	g_return_val_if_fail(guard != NULL, FALSE);
	if (!proven(guard, error))
		return FALSE;
	n = parts != NULL ? g_strv_length((gchar **)parts) : 0;
	if (n < 2 || n > 64 || strcmp(parts[0], AXIS_VOLUME_RECYCLE_DIR) != 0)
		return invalid(error, "Only a file inside the recycle folder can be removed from it.");
	for (i = 0; i < n; i++) {
		if (!component_valid(parts[i]))
			return invalid(error, "A recorded place in the recycle folder is not allowed.");
	}

	/* The directories, from the top, none a link or on another filesystem. */
	dirs[0] = axis_volume_guard_get_fd(guard);
	for (i = 0; i + 1 < n; i++) {
		gint next = openat(dirs[depth], parts[i], O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_NOCTTY | O_CLOEXEC);

		if (next < 0) {
			gint err = errno;

			*outcome = err == ENOENT ? AXIS_VOLUME_RECYCLED_GONE : AXIS_VOLUME_RECYCLED_CHANGED;
			if (err != ENOENT && err != ELOOP && err != ENOTDIR)
				ok = system_error(error, err, "Cannot open a folder of the recycle folder");
			goto out;
		}
		dirs[++depth] = next;
		if (!on_guard_fs(guard, next, NULL)) {
			*outcome = AXIS_VOLUME_RECYCLED_CHANGED;
			goto out;
		}
	}
	if (!look(dirs[depth], parts[n - 1], &st)) {
		if (errno == ENOENT)
			*outcome = AXIS_VOLUME_RECYCLED_GONE;
		else
			ok = system_error(error, errno, "Cannot look at a file of the recycle folder");
		goto out;
	}
	if (!S_ISREG(st.st_mode) || (guint64)st.st_ino != ino || (guint64)st.st_size != size) {
		*outcome = AXIS_VOLUME_RECYCLED_CHANGED;
		goto out;
	}
	if (removing_hook != NULL)
		removing_hook(removing_hook_data);
	if (!axis_volume_guard_writable(guard, error)) {
		ok = FALSE;
		goto out;
	}
	if (unlinkat(dirs[depth], parts[n - 1], 0) != 0) {
		if (errno == ENOENT)
			*outcome = AXIS_VOLUME_RECYCLED_GONE;
		else
			ok = system_error(error, errno, "Cannot remove a file of the recycle folder");
		goto out;
	}
	*outcome = AXIS_VOLUME_RECYCLED_REMOVED;
	sync_dir(dirs[depth]);
	/* The folders above it, while they are empty; never the recycle folder
	 * itself (dirs[1] is it, parts[0] its name). */
	for (i = depth; i >= 2; i--) {
		if (unlinkat(dirs[i - 1], parts[i - 1], AT_REMOVEDIR) != 0)
			break;
	}

out:
	for (i = depth; i >= 1; i--)
		close(dirs[i]);
	return ok;
}

/* ── Names of the recycle folder, for Fix tags ──────────────────── */

/* As many as open_recycled() may open: the volume's top and 63 folders. */
#define RECYCLED_DIRS 64

static void
close_recycled(
	gint  *dirs,
	guint  depth
){
	/* (dirs[0] is the guard's.) */
	for (; depth >= 1; depth--)
		close(dirs[depth]);
}

/* The folders on the way to the recycled file @parts, from the volume's top,
 * none a link or on another filesystem: dirs[*@depth] holds the file's name,
 * which is the last of @parts, and dirs[1] is the recycle folder.  A folder
 * that is not there is %G_IO_ERROR_NOT_FOUND.  On success the caller closes
 * them with close_recycled(). */
static gboolean
open_recycled(
	AxisVolumeGuard     *guard,
	const gchar *const  *parts,
	gint                *dirs,
	guint               *depth,
	const gchar        **name,
	GError             **error
){
	const guint n = parts != NULL ? g_strv_length((gchar **)parts) : 0;
	guint i;

	*depth = 0;
	if (n < 2 || n > RECYCLED_DIRS || strcmp(parts[0], AXIS_VOLUME_RECYCLE_DIR) != 0)
		return invalid(error, "The place is not one inside the recycle folder.");
	for (i = 0; i < n; i++) {
		if (!component_valid(parts[i]))
			return invalid(error, "A recorded place in the recycle folder is not allowed.");
	}
	*name = parts[n - 1];
	dirs[0] = axis_volume_guard_get_fd(guard);
	for (i = 0; i + 1 < n; i++) {
		gint next = openat(dirs[*depth], parts[i], O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_NOCTTY | O_CLOEXEC);

		if (next < 0) {
			gint err = errno;

			if (err == ELOOP || err == ENOTDIR)
				not_contained(error, "A folder of the recycle folder is not there as it was.");
			else
				system_error(error, err, "Cannot open a folder of the recycle folder");
			goto fail;
		}
		dirs[++*depth] = next;
		if (!on_guard_fs(guard, next, error))
			goto fail;
	}
	return TRUE;

fail:
	close_recycled(dirs, *depth);
	*depth = 0;
	return FALSE;
}

/* As many folders as are looked at on the way up from a library's folder. */
#define MAX_UP 256

/* Whether @dir is known to be outside the recycle folder @recycle: every
 * folder from it up to the volume's top is looked at.  %FALSE also when that
 * cannot be told. */
static gboolean
outside_recycle(
	AxisVolumeGuard *guard,
	gint             recycle,
	gint             dir
){
	gboolean outside = FALSE;
	struct stat bin;
	struct stat top;
	struct stat st;
	gint at;
	guint i;

	if (fstat(recycle, &bin) != 0 || fstat(axis_volume_guard_get_fd(guard), &top) != 0)
		return FALSE;
	at = openat(dir, ".", O_PATH | O_DIRECTORY | O_CLOEXEC);
	for (i = 0; at >= 0 && i < MAX_UP; i++) {
		gint up;

		if (fstat(at, &st) != 0 || (st.st_ino == bin.st_ino && st.st_dev == bin.st_dev))
			break;
		if (st.st_ino == top.st_ino && st.st_dev == top.st_dev) {
			outside = TRUE;
			break;
		}
		up = openat(at, "..", O_PATH | O_DIRECTORY | O_CLOEXEC);
		close(at);
		at = up;
	}
	if (at >= 0)
		close(at);
	return outside;
}

gboolean
axis_volume_write_unlink_recycled_beside(
	AxisVolumeGuard     *guard,
	const gchar *const  *parts,
	guint64              expected_ino,
	gint                 other_dir,
	const gchar         *other_name,
	gboolean            *removed,
	GError             **error
){
	g_autoptr(GError) local = NULL;
	gint dirs[RECYCLED_DIRS];
	const gchar *name = NULL;
	struct stat other;
	struct stat st;
	gboolean ok = FALSE;
	guint depth;
	guint i;

	if (removed != NULL)
		*removed = FALSE;
	if (!may_write(guard, other_dir, error))
		return FALSE;
	if (expected_ino == 0 || !library_name_valid(other_name))
		return invalid(error, "A name in the recycle folder is removed only beside a name of its file in the library.");
	if (!open_recycled(guard, parts, dirs, &depth, &name, &local)) {
		if (g_error_matches(local, G_IO_ERROR, G_IO_ERROR_NOT_FOUND))
			return TRUE;
		g_propagate_error(error, g_steal_pointer(&local));
		return FALSE;
	}
	if (!look(dirs[depth], name, &st)) {
		ok = errno == ENOENT || system_error(error, errno, "Cannot look at a file of the recycle folder");
		goto out;
	}
	if (!S_ISREG(st.st_mode) || (guint64)st.st_ino != expected_ino) {
		not_contained(error, "The file in the recycle folder is not the one Axis recorded: it is left as it is.");
		goto out;
	}
	/* The other name is one of the library: neither this one again, by which
	 * the file would be its own proof, nor another that the cleanup of the
	 * recycle folder may remove. */
	if (!outside_recycle(guard, dirs[1], other_dir)) {
		not_contained(error, "A name in the recycle folder is kept: the other name given is in the recycle folder "
			"too, or its place cannot be told.");
		goto out;
	}
	/* The other name, now: the very file.  Its link count says nothing, as in
	 * axis_volume_write_unlink_temp_beside(). */
	if (!look(other_dir, other_name, &other) || !S_ISREG(other.st_mode) || other.st_ino != st.st_ino ||
	    other.st_dev != st.st_dev) {
		not_contained(error, "A name in the recycle folder is kept: its file's name in the library does not lead to "
			"it, so it may be the file's one name.");
		goto out;
	}
	if (!axis_volume_guard_writable(guard, error))
		goto out;
	if (unlinkat(dirs[depth], name, 0) != 0) {
		ok = errno == ENOENT || system_error(error, errno, "Cannot remove a name in the recycle folder");
		goto out;
	}
	ok = TRUE;
	if (removed != NULL)
		*removed = TRUE;
	sync_dir(dirs[depth]);
	/* The folders above it, while they are empty; never the recycle folder
	 * itself, as axis_volume_write_remove_recycled() does. */
	for (i = depth; i >= 2; i--) {
		if (unlinkat(dirs[i - 1], parts[i - 1], AT_REMOVEDIR) != 0)
			break;
	}

out:
	close_recycled(dirs, depth);
	return ok;
}

/* Tests: called just before two names are exchanged, after both were looked
 * at; and after the exchange, before the look at them and again before an
 * exchange back. */
static AxisVolumeWriteExchangeHook exchange_hook;
static gpointer exchange_hook_data;

void
axis_volume_write_test_exchange_hook(
	AxisVolumeWriteExchangeHook hook,
	gpointer                    data
){
	exchange_hook = hook;
	exchange_hook_data = data;
}

void
axis_volume_write_test_exchanged_hook(
	AxisVolumeWriteExchangeHook hook,
	gpointer                    data
){
	exchanged_hook = hook;
	exchanged_hook_data = data;
}

/* What an exchange left at each name, for a person. */
static const gchar *
exchange_words(
	guint64 ino,
	guint64 a_ino,
	guint64 b_ino
){
	if (ino == 0)
		return "no file that can be looked at";
	if (ino == a_ino)
		return "the file to put back";
	return ino == b_ino ? "the file that it was exchanged with" : "a file that Axis did not put there";
}

/* The regular file @ino at @name, held without being opened for reading or
 * writing (O_PATH: no lease is met, no access time is written), or -1.  While
 * it is held its inode number is given to no other file, also when its last
 * name goes. */
static gint
hold_file(
	gint         dir,
	const gchar *name,
	guint64      ino
){
	gint fd = openat(dir, name, O_PATH | O_NOFOLLOW | O_CLOEXEC);
	struct stat st;

	if (fd >= 0 && (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || (guint64)st.st_ino != ino)) {
		close(fd);
		fd = -1;
	}
	return fd;
}

/* The names @a (the hidden one) and @b (the library's) looked at now. */
static void
look_exchanged(
	gint                 a_dir,
	const gchar         *a,
	gint                 b_dir,
	const gchar         *b,
	AxisVolumeExchange  *found
){
	struct stat st;

	found->other_ino = look(a_dir, a, &st) ? (guint64)st.st_ino : 0;
	found->name_ino = look(b_dir, b, &st) ? (guint64)st.st_ino : 0;
}

/*
 * The names @a (one of Axis's own places, which must lead to the regular file
 * @a_ino) and @b (the library's name, to @b_ino) exchanged in one rename, and
 * looked at again: @a must lead to @b_ino and @b to @a_ino.
 *
 * When only @a does not, @b was replaced before the exchange, as a rule: the
 * names are exchanged back, which takes that program's file out of Axis's
 * place and gives it the library's name again.  When @b does not, a program
 * saved over the library's name after the exchange, as a rule: nothing is
 * exchanged back, since that would take its file off the name and put it in
 * Axis's place.  @found says what became of the two names in every case.
 *
 * The caller, exchange_checked(), holds both files meanwhile, so that no other
 * file can have the inode number of either.
 *
 * Then both folders are flushed, also after a failure that moved something;
 * *@synced says whether both flushes succeeded.
 */
static gboolean
exchange_held(
	AxisVolumeGuard     *guard,
	gint                 a_dir,
	const gchar         *a,
	guint64              a_ino,
	gint                 b_dir,
	const gchar         *b,
	guint64              b_ino,
	AxisVolumeExchange  *found,
	gboolean            *synced,
	GError             **error
){
	const gchar *what = NULL;
	gboolean flushed;

	if (!axis_volume_guard_writable(guard, error))
		return FALSE;
	if (exchange_hook != NULL)
		exchange_hook(exchange_hook_data);
	if (renameat2(a_dir, a, b_dir, b, RENAME_EXCHANGE) != 0) {
		gint err = errno;

		if (err == EINVAL || err == ENOSYS) {
			g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
				"This filesystem cannot swap two names at once.");
			return FALSE;
		}
		return system_error(error, err, "Cannot exchange the two files");
	}
	if (exchanged_hook != NULL)
		exchanged_hook(exchanged_hook_data);
	found->state = AXIS_VOLUME_EXCHANGE_DONE;
	look_exchanged(a_dir, a, b_dir, b, found);
	found->other_matched = found->other_ino == b_ino;
	found->name_matched = found->name_ino == a_ino;
	if (!found->name_matched) {
		what = "the exchange was left as it is";
	} else if (!found->other_matched) {
		if (exchanged_hook != NULL)
			exchanged_hook(exchanged_hook_data);
		if (renameat2(a_dir, a, b_dir, b, RENAME_EXCHANGE) == 0) {
			found->state = AXIS_VOLUME_EXCHANGE_TAKEN_BACK;
			what = "the names were exchanged back";
		} else {
			g_warning("storage: an exchange of two files could not be undone: %s", g_strerror(errno));
			what = "the exchange could not be undone";
		}
		look_exchanged(a_dir, a, b_dir, b, found);
	}
	/* (Both are flushed, whatever the first says; one folder once.) */
	flushed = sync_published(a_dir);
	if (b_dir != a_dir && !sync_published(b_dir))
		flushed = FALSE;
	if (!flushed)
		g_warning("storage: two files were exchanged, but a folder could not be flushed to the disk");
	if (synced != NULL)
		*synced = flushed;
	if (what == NULL)
		return TRUE;
	g_set_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED,
		"%s changed while two files were exchanged, and %s. The name in the library now leads to %s, and Axis's own "
		"name to %s.%s",
		found->name_matched ? "Axis's own name" : found->other_matched ? "The name in the library" : "Both names",
		what, exchange_words(found->name_ino, a_ino, b_ino), exchange_words(found->other_ino, a_ino, b_ino),
		found->name_ino != a_ino && found->other_ino != a_ino ? " The file to put back has neither name now." : "");
	return FALSE;
}

static gboolean
exchange_checked(
	AxisVolumeGuard     *guard,
	gint                 a_dir,
	const gchar         *a,
	guint64              a_ino,
	gint                 b_dir,
	const gchar         *b,
	guint64              b_ino,
	AxisVolumeExchange  *found,
	gboolean            *synced,
	GError             **error
){
	gboolean ok;
	gint a_fd;
	gint b_fd;

	if (a_ino == 0 || b_ino == 0 || a_ino == b_ino)
		return invalid(error, "Two files are exchanged only when both are known, and are not one file.");
	a_fd = hold_file(a_dir, a, a_ino);
	if (a_fd < 0)
		return not_contained(error, "The file to put back is not the one Axis recorded.");
	b_fd = hold_file(b_dir, b, b_ino);
	if (b_fd < 0) {
		close(a_fd);
		return not_contained(error, "The file in the library is not the one Axis recorded.");
	}
	ok = exchange_held(guard, a_dir, a, a_ino, b_dir, b, b_ino, found, synced, error);
	close(b_fd);
	close(a_fd);
	return ok;
}

gboolean
axis_volume_write_swap_back(
	AxisVolumeGuard     *guard,
	gint                 dir,
	const gchar         *temp_name,
	guint64              old_ino,
	const gchar         *final_name,
	guint64              new_ino,
	AxisVolumeExchange  *found,
	gboolean            *synced,
	GError             **error
){
	AxisVolumeExchange unasked;

	if (found == NULL)
		found = &unasked;
	memset(found, 0, sizeof(*found));
	if (synced != NULL)
		*synced = FALSE;
	if (!may_write(guard, dir, error))
		return FALSE;
	if (!axis_volume_write_temp_name_valid(temp_name) || !library_name_valid(final_name))
		return invalid(error, "A name to swap back is not allowed.");
	return exchange_checked(guard, dir, temp_name, old_ino, dir, final_name, new_ino, found, synced, error);
}

gboolean
axis_volume_write_exchange_recycled(
	AxisVolumeGuard     *guard,
	const gchar *const  *parts,
	guint64              recycled_ino,
	gint                 dir,
	const gchar         *name,
	guint64              ino,
	AxisVolumeExchange  *found,
	gboolean            *synced,
	GError             **error
){
	AxisVolumeExchange unasked;
	gint dirs[RECYCLED_DIRS];
	const gchar *recycled = NULL;
	gboolean ok;
	guint depth;

	if (found == NULL)
		found = &unasked;
	memset(found, 0, sizeof(*found));
	if (synced != NULL)
		*synced = FALSE;
	if (!may_write(guard, dir, error))
		return FALSE;
	if (!library_name_valid(name))
		return invalid(error, "The name to put the file back under is not allowed.");
	if (!open_recycled(guard, parts, dirs, &depth, &recycled, error))
		return FALSE;
	ok = exchange_checked(guard, dirs[depth], recycled, recycled_ino, dir, name, ino, found, synced, error);
	close_recycled(dirs, depth);
	return ok;
}

/* ── A download's leftover folder ───────────────────────────────── */

/* How often (in names removed) the volume is proven again. */
#define FOLDER_PROOF_EVERY 500

typedef struct
{
	AxisVolumeGuard          *guard;
	guint                     seen;	/* names looked at by the survey */
	guint                     removed;
	AxisVolumeFolderOutcome   refusal;	/* why the survey refused */
	gint64                    reviewed_ns;	/* when a person's review was made; 0 for none */
} FolderWalk;

/* %TRUE when @st changed at or after @reviewed_ns (0: never).  The change
 * time, not the modification time: nothing a program does to a file (touch,
 * cp -p, rsync -t) sets it back.  An equal time counts as changed. */
static gboolean
changed_since(
	const struct stat *st,
	gint64             reviewed_ns
){
	gint64 ctime_ns;

	if (reviewed_ns <= 0)
		return FALSE;
	ctime_ns = (gint64)st->st_ctim.tv_sec * G_GINT64_CONSTANT(1000000000) + st->st_ctim.tv_nsec;
	return ctime_ns >= reviewed_ns;
}

/* The names in @dir (bytes), other than "." and "..": a new reading of it,
 * not the descriptor's own position.  %NULL with errno set. */
static GPtrArray *
folder_names(gint dir)
{
	GPtrArray *names;
	struct dirent *entry;
	DIR *stream;
	gint copy;

	copy = openat(dir, ".", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	if (copy < 0)
		return NULL;
	stream = fdopendir(copy);
	if (stream == NULL) {
		gint err = errno;

		close(copy);
		errno = err;
		return NULL;
	}
	names = g_ptr_array_new_with_free_func(g_free);
	errno = 0;
	while ((entry = readdir(stream)) != NULL) {
		if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
			continue;
		g_ptr_array_add(names, g_strdup(entry->d_name));
		if (names->len > AXIS_VOLUME_FOLDER_ENTRIES)
			break;
		errno = 0;
	}
	if (errno != 0) {
		gint err = errno;

		closedir(stream);
		g_ptr_array_unref(names);
		errno = err;
		return NULL;
	}
	closedir(stream);
	return names;
}

/* Looks at the tree below @dir, changing nothing: %FALSE with walk->refusal
 * set when it is not one to remove, or with @error for the system's. */
static gboolean
folder_survey(
	FolderWalk  *walk,
	gint         dir,
	guint        depth,
	GError     **error
){
	g_autoptr(GPtrArray) names = folder_names(dir);
	guint i;

	if (names == NULL)
		return system_error(error, errno, "Cannot read a folder of the download");
	for (i = 0; i < names->len; i++) {
		const gchar *name = g_ptr_array_index(names, i);
		struct stat st;
		gint child;
		gboolean ok;

		if (++walk->seen > AXIS_VOLUME_FOLDER_ENTRIES) {
			walk->refusal = AXIS_VOLUME_FOLDER_TOO_BIG;
			return FALSE;
		}
		if (!look(dir, name, &st)) {
			if (errno == ENOENT)
				continue;
			return system_error(error, errno, "Cannot look at a name in the download's folder");
		}
		/* Anything in the tree changed since a review: the whole folder is
		 * left (nothing has been removed yet: this is the survey). */
		if (changed_since(&st, walk->reviewed_ns)) {
			walk->refusal = AXIS_VOLUME_FOLDER_CHANGED;
			return FALSE;
		}
		if (!S_ISDIR(st.st_mode))
			continue;
		if (depth + 1 > AXIS_VOLUME_FOLDER_DEPTH) {
			walk->refusal = AXIS_VOLUME_FOLDER_TOO_BIG;
			return FALSE;
		}
		child = openat(dir, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_NOCTTY | O_CLOEXEC);
		if (child < 0) {
			if (errno == ENOENT || errno == ELOOP || errno == ENOTDIR)
				continue;	/* Gone, or a name now: removed as a name. */
			return system_error(error, errno, "Cannot open a folder in the download's folder");
		}
		if (!on_guard_fs(walk->guard, child, NULL)) {
			close(child);
			walk->refusal = AXIS_VOLUME_FOLDER_OTHER_FS;
			return FALSE;
		}
		ok = folder_survey(walk, child, depth + 1, error);
		close(child);
		if (!ok)
			return FALSE;
	}
	return TRUE;
}

/* Removes every name below @dir, deepest first. */
static gboolean
folder_empty(
	FolderWalk  *walk,
	gint         dir,
	guint        depth,
	GError     **error
){
	g_autoptr(GPtrArray) names = folder_names(dir);
	guint i;

	if (names == NULL)
		return system_error(error, errno, "Cannot read a folder of the download");
	for (i = 0; i < names->len; i++) {
		const gchar *name = g_ptr_array_index(names, i);
		struct stat st;
		gint flags = 0;

		if (!look(dir, name, &st)) {
			if (errno == ENOENT)
				continue;
			return system_error(error, errno, "Cannot look at a name in the download's folder");
		}
		if (S_ISDIR(st.st_mode)) {
			gint child;
			gboolean ok;

			if (depth + 1 > AXIS_VOLUME_FOLDER_DEPTH) {
				walk->refusal = AXIS_VOLUME_FOLDER_TOO_BIG;
				return not_contained(error, "A folder inside the download's folder is deeper than Axis removes.");
			}
			child = openat(dir, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_NOCTTY | O_CLOEXEC);
			if (child < 0) {
				if (errno == ENOENT)
					continue;
				if (errno != ELOOP && errno != ENOTDIR)
					return system_error(error, errno, "Cannot open a folder in the download's folder");
				/* It became a link or a file meanwhile: removed as a name. */
			} else {
				if (!on_guard_fs(walk->guard, child, NULL)) {
					close(child);
					walk->refusal = AXIS_VOLUME_FOLDER_OTHER_FS;
					return not_contained(error, "A folder inside the download's folder is another filesystem now.");
				}
				ok = folder_empty(walk, child, depth + 1, error);
				close(child);
				if (!ok)
					return FALSE;
				flags = AT_REMOVEDIR;
			}
		}
		if (walk->removed > 0 && walk->removed % FOLDER_PROOF_EVERY == 0 && !proven(walk->guard, error))
			return FALSE;
		if (!axis_volume_guard_writable(walk->guard, error))
			return FALSE;
		if (unlinkat(dir, name, flags) != 0) {
			if (errno == ENOENT)
				continue;
			return system_error(error, errno, flags != 0 ? "Cannot remove a folder in the download's folder" :
				"Cannot remove a file of the download's folder");
		}
		walk->removed++;
	}
	return TRUE;
}

gboolean
axis_volume_write_remove_folder(
	AxisVolumeGuard           *guard,
	gint                       parent,
	const gchar               *name,
	guint64                    ino,
	AxisVolumeFolderOutcome   *outcome,
	guint                     *removed,
	GError                   **error
){
	return axis_volume_write_remove_folder_since(guard, parent, name, ino, 0, outcome, removed, error);
}

gboolean
axis_volume_write_remove_folder_since(
	AxisVolumeGuard           *guard,
	gint                       parent,
	const gchar               *name,
	guint64                    ino,
	gint64                     reviewed_ns,
	AxisVolumeFolderOutcome   *outcome,
	guint                     *removed,
	GError                   **error
){
	FolderWalk walk;
	struct stat st;
	GError *local = NULL;
	gboolean ok;
	gint dir;

	*outcome = AXIS_VOLUME_FOLDER_CHANGED;
	if (removed != NULL)
		*removed = 0;
	if (!may_write(guard, parent, error))
		return FALSE;
	if (!component_valid(name))
		return invalid(error, "The download's folder name is not allowed.");
	if (!look(parent, name, &st)) {
		if (errno == ENOENT) {
			*outcome = AXIS_VOLUME_FOLDER_GONE;
			return TRUE;
		}
		return system_error(error, errno, "Cannot look at the download's folder");
	}
	if (!S_ISDIR(st.st_mode)) {
		*outcome = AXIS_VOLUME_FOLDER_NOT_FOLDER;
		return TRUE;
	}
	if (ino != 0 && (guint64)st.st_ino != ino)
		return TRUE;
	dir = openat(parent, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_NOCTTY | O_CLOEXEC);
	if (dir < 0) {
		if (errno == ENOENT) {
			*outcome = AXIS_VOLUME_FOLDER_GONE;
			return TRUE;
		}
		if (errno == ELOOP || errno == ENOTDIR) {
			*outcome = AXIS_VOLUME_FOLDER_NOT_FOLDER;
			return TRUE;
		}
		return system_error(error, errno, "Cannot open the download's folder");
	}
	if (fstat(dir, &st) != 0) {
		gint err = errno;

		close(dir);
		return system_error(error, err, "Cannot read the download's folder");
	}
	if (ino != 0 && (guint64)st.st_ino != ino) {
		close(dir);
		return TRUE;
	}
	if (!on_guard_fs(guard, dir, NULL)) {
		close(dir);
		*outcome = AXIS_VOLUME_FOLDER_OTHER_FS;
		return TRUE;
	}
	/* The folder itself changed since a review: left. */
	if (changed_since(&st, reviewed_ns)) {
		close(dir);
		return TRUE;
	}

	/* The whole tree first, changing nothing. */
	memset(&walk, 0, sizeof(walk));
	walk.guard = guard;
	walk.reviewed_ns = reviewed_ns;
	walk.refusal = AXIS_VOLUME_FOLDER_REMOVED;
	if (!folder_survey(&walk, dir, 0, error)) {
		close(dir);
		if (walk.refusal == AXIS_VOLUME_FOLDER_REMOVED)
			return FALSE;
		*outcome = walk.refusal;
		return TRUE;
	}

	/* Then its names, and the folder once it is still the one opened. */
	walk.refusal = AXIS_VOLUME_FOLDER_REMOVED;
	ok = folder_empty(&walk, dir, 0, &local);
	if (removed != NULL)
		*removed = walk.removed;
	if (ok) {
		struct stat held;

		sync_dir(dir);
		if (fstat(dir, &held) != 0) {
			gint err = errno;

			close(dir);
			return system_error(error, err, "Cannot read the download's folder");
		}
		close(dir);
		if (!look(parent, name, &st)) {
			if (errno != ENOENT)
				return system_error(error, errno, "Cannot look at the download's folder");
			/* Emptied, and its name gone meanwhile. */
			*outcome = AXIS_VOLUME_FOLDER_REMOVED;
			return TRUE;
		}
		if (!S_ISDIR(st.st_mode) || st.st_ino != held.st_ino || st.st_dev != held.st_dev) {
			/* Emptied, and its name taken meanwhile: what is there is left. */
			*outcome = AXIS_VOLUME_FOLDER_CHANGED;
			return TRUE;
		}
		if (!axis_volume_guard_writable(guard, error))
			return FALSE;
		if (unlinkat(parent, name, AT_REMOVEDIR) != 0 && errno != ENOENT)
			return system_error(error, errno, "Cannot remove the download's folder");
		sync_dir(parent);
		*outcome = AXIS_VOLUME_FOLDER_REMOVED;
		return TRUE;
	}
	close(dir);
	if (walk.refusal != AXIS_VOLUME_FOLDER_REMOVED &&
	    g_error_matches(local, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED)) {
		/* Found on the way (it changed after the survey): stopped there. */
		g_error_free(local);
		*outcome = walk.refusal;
		return TRUE;
	}
	g_propagate_error(error, local);
	return FALSE;
}

/* ── A download's leftover folder, name by name ─────────────────── */

typedef struct
{
	gint    fd;	/* held since the survey */
	gint    above;	/* the directory it is in: its index, or -1 for the parent given */
	gchar  *name;
	gchar  *path;	/* relative to the folder surveyed; "" for itself */
	dev_t   dev;
	ino_t   ino;
} SurveyDir;

typedef struct
{
	guint   dir;	/* index of the directory it is in */
	gchar  *name;
	dev_t   dev;
	ino_t   ino;
	off_t   size;
} SurveyFile;

struct _AxisVolumeSurvey
{
	gint     parent;
	GArray  *dirs;	/* SurveyDir, each after the one it is in */
	GArray  *files;	/* SurveyFile */
	guint    seen;
};

static void
survey_dir_clear(gpointer data)
{
	SurveyDir *dir = data;

	if (dir->fd >= 0)
		close(dir->fd);
	g_free(dir->name);
	g_free(dir->path);
}

static void
survey_file_clear(gpointer data)
{
	g_free(((SurveyFile *)data)->name);
}

void
axis_volume_survey_free(AxisVolumeSurvey *survey)
{
	if (survey == NULL)
		return;
	if (survey->parent >= 0)
		close(survey->parent);
	g_array_unref(survey->dirs);
	g_array_unref(survey->files);
	g_free(survey);
}

static gint
by_name(
	gconstpointer a,
	gconstpointer b
){
	return strcmp(*(const gchar *const *)a, *(const gchar *const *)b);
}

static gchar *
beneath(
	const gchar *path,
	const gchar *name
){
	return path[0] != '\0' ? g_strconcat(path, "/", name, NULL) : g_strdup(name);
}

/* Opens the directory @name of @at, which must be the one @seen says, and
 * adds it to the survey: its index, or -1 with @error, or with *@outcome set
 * to what refuses. */
static gint
survey_open(
	AxisVolumeGuard          *guard,
	AxisVolumeSurvey         *survey,
	gint                      at,
	gint                      above,
	const gchar              *name,
	gchar                    *path,
	const struct stat        *seen,
	AxisVolumeSurveyOutcome  *outcome,
	GError                  **error
){
	SurveyDir dir;
	struct stat st;
	GError *local = NULL;

	dir.fd = openat(at, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_NOCTTY | O_CLOEXEC);
	if (dir.fd < 0) {
		system_error(error, errno, "Cannot open a folder of the download");
		g_free(path);
		return -1;
	}
	dir.above = above;
	dir.name = g_strdup(name);
	dir.path = path;
	if (fstat(dir.fd, &st) != 0) {
		system_error(error, errno, "Cannot look at a folder of the download");
	} else if (!on_guard_fs(guard, dir.fd, &local)) {
		if (g_error_matches(local, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED)) {
			*outcome = AXIS_VOLUME_SURVEY_OTHER_FS;
			g_error_free(local);
		} else {
			g_propagate_error(error, local);
		}
	} else if (st.st_ino != seen->st_ino || st.st_dev != seen->st_dev) {
		not_contained(error, "A folder of the download changed while Axis looked at it.");
	} else {
		dir.dev = st.st_dev;
		dir.ino = st.st_ino;
		g_array_append_val(survey->dirs, dir);
		return (gint)survey->dirs->len - 1;
	}
	survey_dir_clear(&dir);
	return -1;
}

/* Everything in the directory @index, by name.  %FALSE as survey_open()
 * says: nothing that cannot be read or looked at is passed over. */
static gboolean
survey_walk(
	AxisVolumeGuard          *guard,
	AxisVolumeSurvey         *survey,
	gint                      index,
	guint                     depth,
	AxisVolumeSurveyJudge     judge,
	gpointer                  data,
	AxisVolumeSurveyOutcome  *outcome,
	GError                  **error
){
	/* (The array moves as it grows: nothing of it is kept by address.) */
	const gint fd = g_array_index(survey->dirs, SurveyDir, index).fd;
	g_autofree gchar *here = g_strdup(g_array_index(survey->dirs, SurveyDir, index).path);
	g_autoptr(GPtrArray) names = folder_names(fd);
	guint i;

	if (names == NULL)
		return system_error(error, errno, "Cannot read a folder of the download");
	g_ptr_array_sort(names, by_name);
	for (i = 0; i < names->len; i++) {
		const gchar *name = g_ptr_array_index(names, i);
		g_autofree gchar *path = beneath(here, name);
		SurveyFile file;
		struct stat st;

		if (++survey->seen > AXIS_VOLUME_FOLDER_ENTRIES) {
			*outcome = AXIS_VOLUME_SURVEY_TOO_BIG;
			return FALSE;
		}
		if (!look(fd, name, &st))
			return system_error(error, errno, "Cannot look at a name in the download's folder");
		if (S_ISDIR(st.st_mode)) {
			gint child;

			if (depth + 1 > AXIS_VOLUME_FOLDER_DEPTH || survey->dirs->len >= AXIS_VOLUME_SURVEY_FOLDERS) {
				*outcome = AXIS_VOLUME_SURVEY_TOO_BIG;
				return FALSE;
			}
			child = survey_open(guard, survey, fd, index, name, g_strdup(path), &st, outcome, error);
			if (child < 0 || !survey_walk(guard, survey, child, depth + 1, judge, data, outcome, error))
				return FALSE;
			continue;
		}
		if (!judge(path, name, &st, data) || !S_ISREG(st.st_mode)) {
			*outcome = AXIS_VOLUME_SURVEY_REFUSED;
			return FALSE;
		}
		file.dir = (guint)index;
		file.name = g_strdup(name);
		file.dev = st.st_dev;
		file.ino = st.st_ino;
		file.size = st.st_size;
		g_array_append_val(survey->files, file);
	}
	return TRUE;
}

AxisVolumeSurvey *
axis_volume_write_survey_folder(
	AxisVolumeGuard          *guard,
	gint                      parent,
	const gchar              *name,
	guint64                   ino,
	AxisVolumeSurveyJudge     judge,
	gpointer                  data,
	AxisVolumeSurveyOutcome  *outcome,
	GError                  **error
){
	AxisVolumeSurvey *survey;
	struct stat st;
	gint top;

	*outcome = AXIS_VOLUME_SURVEY_WHOLE;
	if (!may_write(guard, parent, error))
		return NULL;
	if (!component_valid(name) || ino == 0) {
		invalid(error, "Only a download's folder that was looked at can be surveyed.");
		return NULL;
	}
	if (!look(parent, name, &st)) {
		system_error(error, errno, "Cannot look at the download's folder");
		return NULL;
	}
	if (!S_ISDIR(st.st_mode) || (guint64)st.st_ino != ino) {
		not_contained(error, "The download's folder changed while Axis looked at it.");
		return NULL;
	}
	survey = g_new0(AxisVolumeSurvey, 1);
	survey->dirs = g_array_new(FALSE, FALSE, sizeof(SurveyDir));
	g_array_set_clear_func(survey->dirs, survey_dir_clear);
	survey->files = g_array_new(FALSE, FALSE, sizeof(SurveyFile));
	g_array_set_clear_func(survey->files, survey_file_clear);
	survey->parent = fcntl(parent, F_DUPFD_CLOEXEC, 0);
	if (survey->parent < 0) {
		system_error(error, errno, "Cannot hold the download's folder");
		axis_volume_survey_free(survey);
		return NULL;
	}
	top = survey_open(guard, survey, survey->parent, -1, name, g_strdup(""), &st, outcome, error);
	if (top < 0 || !survey_walk(guard, survey, top, 0, judge, data, outcome, error)) {
		axis_volume_survey_free(survey);
		return NULL;
	}
	return survey;
}

/* Whether the directory @index still has its name in the one it is in, and so
 * each one above it up to the folder surveyed: *@moved is the first that does
 * not.  %FALSE with @error for a name that cannot be looked at. */
static gboolean
survey_in_place(
	const AxisVolumeSurvey  *survey,
	guint                    index,
	const SurveyDir        **moved,
	GError                 **error
){
	gint i;

	*moved = NULL;
	for (i = (gint)index; i >= 0; i = g_array_index(survey->dirs, SurveyDir, i).above) {
		const SurveyDir *dir = &g_array_index(survey->dirs, SurveyDir, i);
		const gint at = dir->above >= 0 ? g_array_index(survey->dirs, SurveyDir, dir->above).fd : survey->parent;
		struct stat st;

		if (!look(at, dir->name, &st)) {
			if (errno != ENOENT)
				return system_error(error, errno, "Cannot look at a folder of the download");
			*moved = dir;
			return TRUE;
		}
		if (!S_ISDIR(st.st_mode) || st.st_dev != dir->dev || st.st_ino != dir->ino) {
			*moved = dir;
			return TRUE;
		}
	}
	return TRUE;
}

gboolean
axis_volume_write_remove_surveyed(
	AxisVolumeGuard          *guard,
	AxisVolumeSurvey         *survey,
	AxisVolumeFolderOutcome  *outcome,
	guint                    *removed,
	gchar                   **where,
	GError                  **error
){
	struct stat st;
	guint i;

	*outcome = AXIS_VOLUME_FOLDER_CHANGED;
	*removed = 0;
	*where = NULL;
	if (!may_write(guard, survey->parent, error))
		return FALSE;
	/* The files, each while it is the very one the survey saw. */
	for (i = 0; i < survey->files->len; i++) {
		const SurveyFile *file = &g_array_index(survey->files, SurveyFile, i);
		const SurveyDir *dir = &g_array_index(survey->dirs, SurveyDir, file->dir);
		const SurveyDir *moved = NULL;

		if (i > 0 && i % FOLDER_PROOF_EVERY == 0 && !proven(guard, error))
			return FALSE;
		if (!axis_volume_guard_writable(guard, error))
			return FALSE;
		if (!look(dir->fd, file->name, &st)) {
			if (errno == ENOENT)
				continue;
			return system_error(error, errno, "Cannot look at a name in the download's folder");
		}
		if (!S_ISREG(st.st_mode) || st.st_dev != file->dev || st.st_ino != file->ino || st.st_size != file->size) {
			*where = beneath(dir->path, file->name);
			return TRUE;
		}
		/* (The descriptor leads to the folder wherever a person moved it.) */
		if (!survey_in_place(survey, file->dir, &moved, error))
			return FALSE;
		if (moved != NULL) {
			*where = g_strdup(moved->path);
			return TRUE;
		}
		if (unlinkat(dir->fd, file->name, 0) != 0) {
			if (errno == ENOENT)
				continue;
			return system_error(error, errno, "Cannot remove a file of the download's folder");
		}
		(*removed)++;
	}
	/* The folders, deepest first (each stands after the one it is in), the
	 * download's own last: the system refuses one that holds anything. */
	for (i = survey->dirs->len; i > 0; i--) {
		const SurveyDir *dir = &g_array_index(survey->dirs, SurveyDir, i - 1);
		const gint at = dir->above >= 0 ? g_array_index(survey->dirs, SurveyDir, dir->above).fd : survey->parent;

		if (!axis_volume_guard_writable(guard, error))
			return FALSE;
		if (!look(at, dir->name, &st)) {
			if (errno == ENOENT)
				continue;
			return system_error(error, errno, "Cannot look at a folder of the download");
		}
		if (!S_ISDIR(st.st_mode) || st.st_dev != dir->dev || st.st_ino != dir->ino) {
			*where = g_strdup(dir->path);
			return TRUE;
		}
		if (unlinkat(at, dir->name, AT_REMOVEDIR) != 0) {
			if (errno == ENOENT)
				continue;
			if (errno == ENOTEMPTY || errno == EEXIST) {
				g_autoptr(GPtrArray) names = folder_names(dir->fd);

				if (names != NULL && names->len > 0) {
					g_ptr_array_sort(names, by_name);
					*where = beneath(dir->path, g_ptr_array_index(names, 0));
				} else {
					*where = g_strdup(dir->path);
				}
				*outcome = AXIS_VOLUME_FOLDER_NOT_EMPTY;
				return TRUE;
			}
			return system_error(error, errno, "Cannot remove a folder of the download");
		}
		if (dir->above >= 0)
			(*removed)++;
	}
	sync_dir(survey->parent);
	*outcome = AXIS_VOLUME_FOLDER_REMOVED;
	return TRUE;
}

gboolean
axis_volume_write_remove_empty_folder(
	AxisVolumeGuard           *guard,
	gint                       parent,
	const gchar               *name,
	guint64                    ino,
	AxisVolumeFolderOutcome   *outcome,
	GError                   **error
){
	struct stat st;

	*outcome = AXIS_VOLUME_FOLDER_CHANGED;
	if (!may_write(guard, parent, error))
		return FALSE;
	if (!component_valid(name))
		return invalid(error, "The folder's name is not allowed.");
	if (ino == 0)
		return invalid(error, "Only a folder that was looked at can be removed.");
	if (!look(parent, name, &st)) {
		if (errno == ENOENT) {
			*outcome = AXIS_VOLUME_FOLDER_GONE;
			return TRUE;
		}
		return system_error(error, errno, "Cannot look at the folder");
	}
	if (!S_ISDIR(st.st_mode)) {
		*outcome = AXIS_VOLUME_FOLDER_NOT_FOLDER;
		return TRUE;
	}
	if ((guint64)st.st_ino != ino)
		return TRUE;
	/* A mount point: its own filesystem, never removed. */
	if ((guint64)st.st_dev != axis_volume_guard_get_dev(guard)) {
		*outcome = AXIS_VOLUME_FOLDER_OTHER_FS;
		return TRUE;
	}
	if (!axis_volume_guard_writable(guard, error))
		return FALSE;
	/* The folder alone: the system refuses one that holds anything. */
	if (unlinkat(parent, name, AT_REMOVEDIR) != 0) {
		if (errno == ENOENT) {
			*outcome = AXIS_VOLUME_FOLDER_GONE;
			return TRUE;
		}
		if (errno == ENOTEMPTY || errno == EEXIST) {
			*outcome = AXIS_VOLUME_FOLDER_NOT_EMPTY;
			return TRUE;
		}
		if (errno == ENOTDIR) {
			/* The name became a file or a link in the gap. */
			*outcome = AXIS_VOLUME_FOLDER_NOT_FOLDER;
			return TRUE;
		}
		if (errno == EBUSY) {
			*outcome = AXIS_VOLUME_FOLDER_OTHER_FS;
			return TRUE;
		}
		return system_error(error, errno, "Cannot remove the folder");
	}
	sync_dir(parent);
	*outcome = AXIS_VOLUME_FOLDER_REMOVED;
	return TRUE;
}

gboolean
axis_volume_write_remove_file(
	AxisVolumeGuard            *guard,
	gint                        dir,
	const gchar                *name,
	guint64                     ino,
	AxisVolumeRecycledOutcome  *outcome,
	GError                    **error
){
	return axis_volume_write_remove_file_since(guard, dir, name, ino, 0, outcome, error);
}

gboolean
axis_volume_write_remove_file_since(
	AxisVolumeGuard            *guard,
	gint                        dir,
	const gchar                *name,
	guint64                     ino,
	gint64                      reviewed_ns,
	AxisVolumeRecycledOutcome  *outcome,
	GError                    **error
){
	struct stat st;

	*outcome = AXIS_VOLUME_RECYCLED_CHANGED;
	if (!may_write(guard, dir, error))
		return FALSE;
	if (!component_valid(name))
		return invalid(error, "The download's file name is not allowed.");
	if (!look(dir, name, &st)) {
		if (errno == ENOENT) {
			*outcome = AXIS_VOLUME_RECYCLED_GONE;
			return TRUE;
		}
		return system_error(error, errno, "Cannot look at the download's file");
	}
	if (!S_ISREG(st.st_mode) || (guint64)st.st_ino != ino ||
	    (guint64)st.st_dev != axis_volume_guard_get_dev(guard))
		return TRUE;
	/* Written to or linked since a review: left. */
	if (changed_since(&st, reviewed_ns))
		return TRUE;
	if (!axis_volume_guard_writable(guard, error))
		return FALSE;
	if (unlinkat(dir, name, 0) != 0) {
		if (errno == ENOENT) {
			*outcome = AXIS_VOLUME_RECYCLED_GONE;
			return TRUE;
		}
		return system_error(error, errno, "Cannot remove the download's file");
	}
	sync_dir(dir);
	*outcome = AXIS_VOLUME_RECYCLED_REMOVED;
	return TRUE;
}

/* ── The work area (conversions) ────────────────────────────────── */

/* 1 to @max digits without a leading zero; *@end after them. */
static gboolean
number_of(
	const gchar  *p,
	guint         max,
	const gchar **end
){
	guint n = 0;

	if (*p == '0')
		return FALSE;
	while (g_ascii_isdigit(p[n]) && n <= max)
		n++;
	if (n == 0 || n > max)
		return FALSE;
	*end = p + n;
	return TRUE;
}

gboolean
axis_volume_write_converted_name_valid(const gchar *name)
{
	const gchar *p = NULL;

	if (name == NULL || !number_of(name, 19, &p) || *p != '-' || !number_of(p + 1, 19, &p))
		return FALSE;
	return strcmp(p, ".epub") == 0;
}

gboolean
axis_volume_write_book_convert_name_valid(const gchar *name)
{
	const gchar *p = NULL;
	guint i;

	if (name == NULL || !g_str_has_prefix(name, ".axis-convert-") ||
	    !number_of(name + strlen(".axis-convert-"), 19, &p) || *p != '-')
		return FALSE;
	p++;
	for (i = 0; i < 32; i++) {
		if (!g_ascii_isdigit(p[i]) && !(p[i] >= 'a' && p[i] <= 'f'))
			return FALSE;
	}
	p += 32;
	return strcmp(p, "-source") == 0 || strcmp(p, "-raw") == 0 || strcmp(p, "-epub") == 0;
}

gboolean
axis_volume_write_import_claim_name_valid(const gchar *name)
{
	const gchar *p = NULL;
	guint i;

	if (name == NULL || !g_str_has_prefix(name, ".axis-import-") ||
	    !number_of(name + strlen(".axis-import-"), 19, &p) || *p != '-')
		return FALSE;
	p++;
	for (i = 0; i < 32; i++) {
		if (!g_ascii_isdigit(p[i]) && !(p[i] >= 'a' && p[i] <= 'f'))
			return FALSE;
	}
	return p[32] == '\0';
}

gboolean
axis_volume_write_direct_name_valid(const gchar *name)
{
	const gchar *p = NULL;

	return name != NULL && g_str_has_prefix(name, AXIS_VOLUME_DIRECT_PREFIX) &&
		number_of(name + strlen(AXIS_VOLUME_DIRECT_PREFIX), 19, &p) && *p == '\0';
}

gboolean
axis_volume_write_work_name_valid(const gchar *name)
{
	const gchar *p = NULL;
	gboolean disc = FALSE;

	if (name == NULL)
		return FALSE;
	/* A run of a book's conversion (add-books-module, stage 2c). */
	if (axis_volume_write_book_convert_name_valid(name))
		return TRUE;
	/* A person's file claimed from an import folder (stage 3). */
	if (axis_volume_write_import_claim_name_valid(name))
		return TRUE;
	if (g_str_has_prefix(name, "trial-")) {
		if (!number_of(name + 6, 19, &p))
			return FALSE;
		return strcmp(p, ".mkv") == 0 || strcmp(p, ".mp4") == 0;
	}
	/* A DVD title being assembled (dvd-disc-folders): disc-<row>-<attempt>;
	 * checked, and imported from here because its download is the disc
	 * folder itself, under the same name with .mkv
	 * (disc-download-is-the-disc). */
	if (g_str_has_prefix(name, "disc-")) {
		disc = TRUE;
		name += 5;
	}
	if (!number_of(name, 19, &p) || *p != '-' || !number_of(p + 1, 3, &p))
		return FALSE;
	return strcmp(p, ".tmp") == 0 || (disc && strcmp(p, ".mkv") == 0);
}

/* @work is the directory AXIS_VOLUME_WORK_DIR at the top of the guard's
 * volume, not some other directory. */
static gboolean
is_work_area(
	AxisVolumeGuard  *guard,
	gint              work,
	GError          **error
){
	struct stat entry;
	struct stat here;

	if (!on_guard_fs(guard, work, error))
		return FALSE;
	if (!look(axis_volume_guard_get_fd(guard), AXIS_VOLUME_WORK_DIR, &entry) || !S_ISDIR(entry.st_mode) ||
	    fstat(work, &here) != 0 || entry.st_ino != here.st_ino || entry.st_dev != here.st_dev)
		return not_contained(error, "The directory is not the volume's work area.");
	return TRUE;
}

static gboolean
may_write_work(
	AxisVolumeGuard  *guard,
	gint              work,
	const gchar      *name,
	GError          **error
){
	if (!may_write(guard, work, error) || !is_work_area(guard, work, error))
		return FALSE;
	if (!axis_volume_write_work_name_valid(name))
		return invalid(error, "Only a name of Axis's in the work area can be used.");
	return TRUE;
}

/* ── The import folder (add-books-module, stage 3) ─────────────── */

gboolean
axis_volume_write_import_claim(
	AxisVolumeGuard  *guard,
	gint              src_dir,
	const gchar      *src_name,
	guint64           ino,
	gint              work,
	const gchar      *claim_name,
	GError          **error
){
	if (!may_write(guard, src_dir, error) || !is_work_area(guard, work, error))
		return FALSE;
	if (!library_name_valid(src_name) || !axis_volume_write_import_claim_name_valid(claim_name))
		return invalid(error, "A name to claim is not allowed.");
	return rename_checked(guard, src_dir, src_name, ino, work, claim_name, error);
}

gboolean
axis_volume_write_import_unclaim(
	AxisVolumeGuard  *guard,
	gint              work,
	const gchar      *claim_name,
	guint64           ino,
	gint              src_dir,
	const gchar      *src_name,
	GError          **error
){
	if (!may_write(guard, src_dir, error) || !is_work_area(guard, work, error))
		return FALSE;
	if (!library_name_valid(src_name) || !axis_volume_write_import_claim_name_valid(claim_name))
		return invalid(error, "A name to give back is not allowed.");
	return rename_checked(guard, work, claim_name, ino, src_dir, src_name, error);
}

gboolean
axis_volume_write_import_place(
	AxisVolumeGuard  *guard,
	gint              work,
	const gchar      *claim_name,
	guint64           ino,
	gint              dir,
	const gchar      *final_name,
	GError          **error
){
	if (!may_write(guard, dir, error) || !is_work_area(guard, work, error))
		return FALSE;
	if (!library_name_valid(final_name) || !axis_volume_write_import_claim_name_valid(claim_name))
		return invalid(error, "A name to place is not allowed.");
	return rename_checked(guard, work, claim_name, ino, dir, final_name, error);
}

gboolean
axis_volume_write_import_stage(
	AxisVolumeGuard  *guard,
	gint              work,
	const gchar      *claim_name,
	guint64           ino,
	gint              dir,
	const gchar      *temp_name,
	GError          **error
){
	if (!may_write(guard, dir, error) || !is_work_area(guard, work, error))
		return FALSE;
	if (!axis_volume_write_temp_name_valid(temp_name) || !axis_volume_write_import_claim_name_valid(claim_name))
		return invalid(error, "A name to replace a file with is not allowed.");
	return rename_checked(guard, work, claim_name, ino, dir, temp_name, error);
}

gboolean
axis_volume_write_import_unstage(
	AxisVolumeGuard  *guard,
	gint              dir,
	const gchar      *temp_name,
	guint64           ino,
	gint              work,
	const gchar      *claim_name,
	GError          **error
){
	if (!may_write(guard, dir, error) || !is_work_area(guard, work, error))
		return FALSE;
	if (!axis_volume_write_temp_name_valid(temp_name) || !axis_volume_write_import_claim_name_valid(claim_name))
		return invalid(error, "A name to take a file back by is not allowed.");
	return rename_checked(guard, dir, temp_name, ino, work, claim_name, error);
}

gint
axis_volume_write_direct_create(
	AxisVolumeGuard  *guard,
	gint              dir,
	const gchar      *temp_name,
	GError          **error
){
	gint fd;

	if (!may_write(guard, dir, error))
		return -1;
	if (!axis_volume_write_temp_name_valid(temp_name)) {
		invalid(error, "Only a temporary name of Axis's can be written.");
		return -1;
	}
	fd = openat(dir, temp_name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_NOCTTY | O_CLOEXEC, 0644);
	if (fd < 0) {
		system_error(error, errno, "Cannot make the file in the work area");
		return -1;
	}
	return fd;
}

gint
axis_volume_write_work_create(
	AxisVolumeGuard  *guard,
	gint              work,
	const gchar      *name,
	GError          **error
){
	gint fd;

	if (!may_write_work(guard, work, name, error))
		return -1;
	fd = openat(work, name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_NOCTTY | O_CLOEXEC, 0600);
	if (fd < 0) {
		system_error(error, errno, "Cannot make the output in the work area");
		return -1;
	}
	return fd;
}

gboolean
axis_volume_write_settle(
	AxisVolumeGuard  *guard,
	gint              work,
	const gchar      *name,
	guint64           ino,
	guint             mode,
	guint             uid,
	guint             gid,
	gint64            mtime_sec,
	gint              mtime_nsec,
	gboolean          owner_must_match,
	struct stat      *st,
	GError          **error
){
	struct timespec times[2];
	struct stat now;
	gboolean refused = g_atomic_int_get(&refuse_owner) != 0;
	gint fd;

	memset(st, 0, sizeof(*st));
	if (!may_write_work(guard, work, name, error))
		return FALSE;
	if (mtime_nsec < 0 || mtime_nsec > 999999999)
		return invalid(error, "A modification time is not valid.");
	fd = openat(work, name, O_RDONLY | O_NOFOLLOW | O_NOCTTY | O_CLOEXEC | O_NONBLOCK);
	if (fd < 0) {
		if (errno == ELOOP)
			return not_contained(error, "The output is a symbolic link.");
		return system_error(error, errno, "Cannot open the new file");
	}
	if (fstat(fd, &now) != 0) {
		gint err = errno;

		close(fd);
		return system_error(error, err, "Cannot look at the new file");
	}
	if (!S_ISREG(now.st_mode) || (guint64)now.st_ino != ino || now.st_nlink != 1) {
		close(fd);
		return not_contained(error, "The new file is not the one that was checked.");
	}
	if (now.st_uid != (uid_t)uid || now.st_gid != (gid_t)gid || refused) {
		if (!axis_volume_guard_writable(guard, error)) {
			close(fd);
			return FALSE;
		}
		if (refused || fchown(fd, (uid_t)uid, (gid_t)gid) != 0) {
			gint err = refused ? EPERM : errno;

			if (owner_must_match || (err != EPERM && err != EACCES)) {
				close(fd);
				if (err == EPERM || err == EACCES) {
					g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED,
						"The new file's owner and group cannot be made the original's.");
					return FALSE;
				}
				return system_error(error, err, "Cannot give the new file its owner");
			}
			g_debug("storage: a new file keeps its owner: %s", g_strerror(err));
		}
	}
	times[0].tv_sec = 0;
	times[0].tv_nsec = UTIME_OMIT;
	times[1].tv_sec = (time_t)mtime_sec;
	times[1].tv_nsec = mtime_nsec;
	if (!axis_volume_guard_writable(guard, error)) {
		close(fd);
		return FALSE;
	}
	if (fchmod(fd, (mode_t)(mode & 0777)) != 0 || futimens(fd, times) != 0 || fsync(fd) != 0 || fstat(fd, st) != 0) {
		gint err = errno;

		close(fd);
		memset(st, 0, sizeof(*st));
		return system_error(error, err, "Cannot settle the new file");
	}
	close(fd);
	if (!look(work, name, &now) || (guint64)now.st_ino != ino) {
		memset(st, 0, sizeof(*st));
		return not_contained(error, "The new file's name changed while it was settled.");
	}
	return TRUE;
}

gboolean
axis_volume_write_adopt(
	AxisVolumeGuard  *guard,
	gint              work,
	const gchar      *name,
	guint64           ino,
	gint              dir,
	const gchar      *temp_name,
	GError          **error
){
	struct stat st;

	if (!may_write_work(guard, work, name, error) || !on_guard_fs(guard, dir, error))
		return FALSE;
	if (!axis_volume_write_temp_name_valid(temp_name))
		return invalid(error, "A temporary name is not allowed.");
	if (!look(work, name, &st))
		return system_error(error, errno, "Cannot look at the new file");
	if (!S_ISREG(st.st_mode) || (guint64)st.st_ino != ino || st.st_nlink != 1)
		return not_contained(error, "The new file is not the one that was checked.");
	if (!axis_volume_guard_writable(guard, error))
		return FALSE;
	if (renameat2(work, name, dir, temp_name, RENAME_NOREPLACE) != 0) {
		gint err = errno;

		if (err == EEXIST) {
			g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_EXISTS, "The temporary name is taken already.");
			return FALSE;
		}
		if (err != EINVAL && err != ENOSYS)
			return system_error(error, err, "Cannot move the new file into its folder");
		/* No RENAME_NOREPLACE: a link never replaces a name either. */
		if (!axis_volume_guard_writable(guard, error))
			return FALSE;
		if (linkat(work, name, dir, temp_name, 0) != 0) {
			err = errno;
			if (err == EEXIST) {
				g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_EXISTS, "The temporary name is taken already.");
				return FALSE;
			}
			return system_error(error, err, "Cannot move the new file into its folder");
		}
		if (!look(dir, temp_name, &st) || (guint64)st.st_ino != ino) {
			/* The work area's name was replaced between the look and the
			 * link: the new name is a second name of something else. */
			if (unlinkat(dir, temp_name, 0) != 0)
				g_debug("storage: a wrong link could not be removed again: %s", g_strerror(errno));
			return not_contained(error, "The new file changed while it was being moved.");
		}
		if (unlinkat(work, name, 0) != 0)
			return system_error(error, errno, "Cannot take the new file's name in the work area away (it has its "
				"temporary name as well)");
	}
	if (!look(dir, temp_name, &st) || (guint64)st.st_ino != ino) {
		/* Something else was moved: put it back, if nothing took the name. */
		if (renameat2(dir, temp_name, work, name, RENAME_NOREPLACE) != 0)
			g_warning("storage: a file moved by mistake stays under a temporary name: %s", g_strerror(errno));
		return not_contained(error, "The new file changed while it was being moved.");
	}
	sync_dir(dir);
	sync_dir(work);
	return TRUE;
}

/* Tests: the hand-over's rename acts as on a filesystem with no
 * RENAME_NOREPLACE (a link, then the removal of the work-area name); and a
 * hook called the moment the kernel has given the copy its name in the
 * folder, before anything else is done, as the program that watches the
 * folder would act then. */
static gint hand_over_no_noreplace;
static AxisVolumeWriteHandedHook hand_over_hook;
static gpointer hand_over_hook_data;

void
axis_volume_write_test_hand_over_no_noreplace(gboolean on)
{
	g_atomic_int_set(&hand_over_no_noreplace, on ? 1 : 0);
}

void
axis_volume_write_test_hand_over_hook(
	AxisVolumeWriteHandedHook hook,
	gpointer                  data
){
	hand_over_hook = hook;
	hand_over_hook_data = data;
}

/*
 * The copy (@fd open on it, of inode @ino, named @temp_name in @work) gets
 * @final_name in @dir.  Unlike rename_checked(), nothing is looked at in
 * @dir after the kernel has given the name: from that moment the file is the
 * program's, which may take it at once, and another file may be at that name
 * a moment later; neither is moved or removed.  The descriptor held open
 * keeps the inode from being reused, so the work-area name leads to the copy
 * exactly when it leads to @ino.
 */
static gboolean
hand_over_rename(
	AxisVolumeGuard  *guard,
	gint              work,
	const gchar      *temp_name,
	gint              fd,
	guint64           ino,
	gint              dir,
	const gchar      *final_name,
	GError          **error
){
	struct stat st;
	gint err;

	if (!look(work, temp_name, &st))
		return system_error(error, errno, "Cannot look at the copy in the work area");
	if (!S_ISREG(st.st_mode) || (guint64)st.st_ino != ino || fstat(fd, &st) != 0 || (guint64)st.st_ino != ino)
		return not_contained(error, "The copy in the work area is not the one that was verified.");
	if (!axis_volume_guard_writable(guard, error))
		return FALSE;
	if (!g_atomic_int_get(&hand_over_no_noreplace) &&
	    renameat2(work, temp_name, dir, final_name, RENAME_NOREPLACE) == 0) {
		if (hand_over_hook != NULL)
			hand_over_hook(dir, final_name, hand_over_hook_data);
		sync_dir(dir);
		sync_dir(work);
		return TRUE;
	}
	err = g_atomic_int_get(&hand_over_no_noreplace) ? EINVAL : errno;
	if (err == EEXIST) {
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_EXISTS, "A file of that name is there already.");
		return FALSE;
	}
	if (err != EINVAL && err != ENOSYS)
		return system_error(error, err, "Cannot move the copy into the folder");
	/* No RENAME_NOREPLACE here: a link, which never replaces a name either.
	 * Once it is made the file is handed over; the work-area name goes when
	 * it still leads to the copy, and a name that cannot be removed now is
	 * removed by the import when it looks again (it leads to the file the
	 * folder names). */
	if (!axis_volume_guard_writable(guard, error))
		return FALSE;
	if (linkat(work, temp_name, dir, final_name, 0) != 0) {
		err = errno;
		if (err == EEXIST) {
			g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_EXISTS, "A file of that name is there already.");
			return FALSE;
		}
		return system_error(error, err, "Cannot move the copy into the folder");
	}
	if (hand_over_hook != NULL)
		hand_over_hook(dir, final_name, hand_over_hook_data);
	sync_dir(dir);
	if (look(work, temp_name, &st) && S_ISREG(st.st_mode) && (guint64)st.st_ino == ino) {
		if (unlinkat(work, temp_name, 0) != 0)
			g_warning("storage: a copy handed over keeps its name in the work area as well: %s", g_strerror(errno));
	}
	sync_dir(work);
	return TRUE;
}

gboolean
axis_volume_write_hand_over(
	AxisVolumeGuard  *guard,
	gint              work,
	const gchar      *temp_name,
	guint64           ino,
	guint64           size,
	gint              dir,
	const gchar      *final_name,
	guint             mode,
	GError          **error
){
	struct stat st;
	gboolean ok;
	gint fd;

	if (!may_write(guard, work, error) || !is_work_area(guard, work, error) || !on_guard_fs(guard, dir, error))
		return FALSE;
	if (!axis_volume_write_temp_name_valid(temp_name) || !library_name_valid(final_name) || final_name[0] == '.')
		return invalid(error, "A name to hand a file over under is not allowed.");
	/* The very copy, whole: one name, its inode and its size. */
	fd = openat(work, temp_name, O_RDONLY | O_NOFOLLOW | O_NOCTTY | O_CLOEXEC | O_NONBLOCK);
	if (fd < 0)
		return system_error(error, errno, "Cannot open the copy in the work area");
	if (fstat(fd, &st) != 0) {
		gint err = errno;

		close(fd);
		return system_error(error, err, "Cannot look at the copy in the work area");
	}
	if (!S_ISREG(st.st_mode) || (guint64)st.st_ino != ino || st.st_nlink != 1 || (guint64)st.st_size != size) {
		close(fd);
		return not_contained(error, "The copy in the work area is not the one that was verified.");
	}
	if (!axis_volume_guard_writable(guard, error)) {
		close(fd);
		return FALSE;
	}
	/* Readable by the program that takes it, whatever the umask, and on the
	 * disk before it has a name the program sees. */
	if (fchmod(fd, mode & 0777) != 0 || fsync(fd) != 0) {
		gint err = errno;

		close(fd);
		return system_error(error, err, "Cannot make the copy readable and flush it to the disk");
	}
	/* (The descriptor stays open through the rename: see
	 * hand_over_rename().) */
	ok = hand_over_rename(guard, work, temp_name, fd, ino, dir, final_name, error);
	close(fd);
	return ok;
}

gboolean
axis_volume_write_rename_work(
	AxisVolumeGuard  *guard,
	gint              work,
	const gchar      *from,
	guint64           ino,
	const gchar      *to,
	GError          **error
){
	struct stat st;

	if (!may_write_work(guard, work, from, error))
		return FALSE;
	if (!axis_volume_write_work_name_valid(to) || strcmp(from, to) == 0)
		return invalid(error, "Only a name of Axis's in the work area can be given.");
	if (!look(work, from, &st))
		return system_error(error, errno, "Cannot look at a file of the work area");
	if (!S_ISREG(st.st_mode) || (guint64)st.st_ino != ino)
		return not_contained(error, "A file of the work area is not the one recorded.");
	if (!axis_volume_guard_writable(guard, error))
		return FALSE;
	if (renameat2(work, from, work, to, RENAME_NOREPLACE) != 0) {
		gint err = errno;

		if (err == EEXIST) {
			g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_EXISTS, "A file of that name is in the work area already.");
			return FALSE;
		}
		if (err != EINVAL && err != ENOSYS)
			return system_error(error, err, "Cannot rename a file of the work area");
		if (!axis_volume_guard_writable(guard, error))
			return FALSE;
		if (linkat(work, from, work, to, 0) != 0) {
			err = errno;
			if (err == EEXIST) {
				g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_EXISTS,
					"A file of that name is in the work area already.");
				return FALSE;
			}
			return system_error(error, err, "Cannot rename a file of the work area");
		}
		if (!look(work, to, &st) || (guint64)st.st_ino != ino) {
			if (unlinkat(work, to, 0) != 0)
				g_debug("storage: a wrong link could not be removed again: %s", g_strerror(errno));
			return not_contained(error, "A file of the work area changed while it was renamed.");
		}
		if (unlinkat(work, from, 0) != 0)
			return system_error(error, errno, "Cannot take a file's old name in the work area away");
	}
	if (!look(work, to, &st) || (guint64)st.st_ino != ino) {
		if (renameat2(work, to, work, from, RENAME_NOREPLACE) != 0)
			g_warning("storage: a file of the work area renamed by mistake keeps its new name: %s", g_strerror(errno));
		return not_contained(error, "A file of the work area changed while it was renamed.");
	}
	sync_dir(work);
	return TRUE;
}

gboolean
axis_volume_write_unlink_work(
	AxisVolumeGuard  *guard,
	gint              work,
	const gchar      *name,
	guint64           ino,
	gboolean         *removed,
	GError          **error
){
	struct stat st;

	if (removed != NULL)
		*removed = FALSE;
	if (!may_write_work(guard, work, name, error))
		return FALSE;
	if (!look(work, name, &st)) {
		if (errno == ENOENT)
			return TRUE;
		return system_error(error, errno, "Cannot look at a file of the work area");
	}
	if (!S_ISREG(st.st_mode) || (ino != 0 && (guint64)st.st_ino != ino))
		return not_contained(error, "A file of the work area is not the one recorded: it is left as it is.");
	if (!axis_volume_guard_writable(guard, error))
		return FALSE;
	if (unlinkat(work, name, 0) != 0) {
		if (errno == ENOENT)
			return TRUE;
		return system_error(error, errno, "Cannot remove a file of the work area");
	}
	sync_dir(work);
	if (removed != NULL)
		*removed = TRUE;
	return TRUE;
}

/* ── The EPUB copies of books (add-books-module, stage 2c) ───────── */

/* @dir is the directory AXIS_VOLUME_CONVERTED_DIR at the top of the guard's
 * volume, not some other directory. */
static gboolean
is_converted_dir(
	AxisVolumeGuard  *guard,
	gint              dir,
	GError          **error
){
	struct stat entry;
	struct stat here;

	if (!on_guard_fs(guard, dir, error))
		return FALSE;
	if (!look(axis_volume_guard_get_fd(guard), AXIS_VOLUME_CONVERTED_DIR, &entry) || !S_ISDIR(entry.st_mode) ||
	    fstat(dir, &here) != 0 || entry.st_ino != here.st_ino || entry.st_dev != here.st_dev)
		return not_contained(error, "The directory is not the volume's folder of EPUB copies.");
	return TRUE;
}

gint
axis_volume_write_converted_dir(
	AxisVolumeGuard  *guard,
	gboolean         *created,
	GError          **error
){
	gboolean made = FALSE;
	gboolean synced = TRUE;
	gint fd;

	fd = axis_volume_write_mkdir_synced(guard, axis_volume_guard_get_fd(guard), AXIS_VOLUME_CONVERTED_DIR, 0755, &made,
		NULL, &synced, error);
	if (created != NULL)
		*created = made;
	if (fd < 0)
		return -1;
	if (!synced) {
		close(fd);
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "Cannot flush the top of the disk after making "
			AXIS_VOLUME_CONVERTED_DIR ": EIO.");
		return -1;
	}
	return fd;
}

gboolean
axis_volume_write_converted_clear(
	AxisVolumeGuard  *guard,
	gint              dir,
	const gchar      *name,
	gboolean         *removed,
	GError          **error
){
	struct stat st;

	if (removed != NULL)
		*removed = FALSE;
	if (!may_write(guard, dir, error) || !is_converted_dir(guard, dir, error))
		return FALSE;
	if (!axis_volume_write_converted_name_valid(name))
		return invalid(error, "Only a name of an EPUB copy can be used there.");
	if (!look(dir, name, &st)) {
		if (errno == ENOENT)
			return TRUE;
		return system_error(error, errno, "Cannot look at the entry at the copy's name");
	}
	/* A regular file or a link (never followed) is a leftover; anything else
	 * is left as it is. */
	if (!S_ISREG(st.st_mode) && !S_ISLNK(st.st_mode))
		return not_contained(error, "The entry at the copy's name is neither a file nor a link, and Axis leaves it as "
			"it is.");
	if (!axis_volume_guard_writable(guard, error))
		return FALSE;
	if (unlinkat(dir, name, 0) != 0) {
		if (errno == ENOENT)
			return TRUE;
		return system_error(error, errno, "Cannot remove the entry at the copy's name");
	}
	if (removed != NULL)
		*removed = TRUE;
	return TRUE;
}

gboolean
axis_volume_write_converted_remove(
	AxisVolumeGuard  *guard,
	gint              dir,
	const gchar      *name,
	guint64           ino,
	guint64           size,
	gboolean         *removed,
	GError          **error
){
	struct stat st;

	if (removed != NULL)
		*removed = FALSE;
	if (!may_write(guard, dir, error) || !is_converted_dir(guard, dir, error))
		return FALSE;
	if (!axis_volume_write_converted_name_valid(name))
		return invalid(error, "Only a name of an EPUB copy can be used there.");
	if (!look(dir, name, &st)) {
		if (errno == ENOENT)
			return TRUE;
		return system_error(error, errno, "Cannot look at the copy");
	}
	if (!S_ISREG(st.st_mode) || (guint64)st.st_ino != ino || (guint64)st.st_size != size)
		return not_contained(error, "The copy is not the file that was listed.");
	if (unlinkat(dir, name, 0) != 0) {
		if (errno == ENOENT)
			return TRUE;
		return system_error(error, errno, "Cannot remove the copy");
	}
	if (removed != NULL)
		*removed = TRUE;
	return TRUE;
}

gboolean
axis_volume_write_converted_place(
	AxisVolumeGuard  *guard,
	gint              work,
	const gchar      *work_name,
	guint64           ino,
	gint              dir,
	const gchar      *final_name,
	GError          **error
){
	if (!may_write_work(guard, work, work_name, error) || !is_converted_dir(guard, dir, error))
		return FALSE;
	if (!axis_volume_write_book_convert_name_valid(work_name) ||
	    !axis_volume_write_converted_name_valid(final_name))
		return invalid(error, "Only a run's EPUB can be placed, under a name of an EPUB copy.");
	{
		struct stat st;

		/* A copy has one name: an EPUB that another name holds too is not
		 * placed. */
		if (!look(work, work_name, &st))
			return system_error(error, errno, "Cannot look at the file to move");
		if (st.st_nlink != 1)
			return not_contained(error, "The file to move has another name.");
	}
	if (!rename_checked(guard, work, work_name, ino, dir, final_name, error))
		return FALSE;
	/* The folder flushed after the rename, and its failure said. */
	if (!sync_published(dir)) {
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "Cannot flush " AXIS_VOLUME_CONVERTED_DIR
			" after the copy was given its name: EIO.");
		return FALSE;
	}
	return TRUE;
}
