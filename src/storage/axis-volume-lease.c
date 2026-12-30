/*
 * axis-volume-lease.c - a read lease on a file of a volume, held while Axis
 * writes a file in its place
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * See axis-volume-lease.h.  Nothing here changes a file.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "storage/axis-volume-lease.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <string.h>
#include <unistd.h>

#include "storage/axis-storage-error.h"
#include "storage/axis-storage-fs.h"

/* The types that statfs() gives. */
#define FS_EXT   0xef53		/* ext2, ext3 and ext4 */
#define FS_XFS   0x58465342
#define FS_BTRFS 0x9123683e
#define FS_TMPFS 0x01021994

/* As many names as a path may have (axis-volume-write.c's limit). */
#define MAX_PARTS 64

static AxisVolumeLeaseHook lease_hook;
static gpointer lease_hook_data;
static gint refuse_noatime;
static gsize test_fs_type;	/* tests: the type every file's filesystem is taken for */

void
axis_volume_lease_test_hook(
	AxisVolumeLeaseHook hook,
	gpointer            data
){
	lease_hook = hook;
	lease_hook_data = data;
}

void
axis_volume_lease_test_refuse_noatime(gboolean refuse)
{
	g_atomic_int_set(&refuse_noatime, refuse ? 1 : 0);
}

void
axis_volume_lease_test_fs_type(guint32 fs_type)
{
	g_atomic_pointer_set(&test_fs_type, (gsize)fs_type);
}

const gchar *
axis_volume_lease_refusal_name(AxisVolumeLeaseRefusal refusal)
{
	/* In the enum's order. */
	static const gchar *const names[] = { "none", "busy", "not_owner", "not_supported" };

	G_STATIC_ASSERT(G_N_ELEMENTS(names) == AXIS_VOLUME_LEASE_N);
	return (guint)refusal < G_N_ELEMENTS(names) ? names[refusal] : "none";
}

static void
system_error(
	GError      **error,
	gint          err,
	const gchar  *what
){
	if (err == ELOOP || err == ENOTDIR)
		g_set_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED,
			"%s: a symbolic link, or something that is not a folder, is in the way.", what);
	else
		g_set_error(error, G_IO_ERROR, g_io_error_from_errno(err), "%s: %s.", what, g_strerror(err));
}

static void
busy(
	AxisVolumeLeaseRefusal  *refusal,
	GError                 **error
){
	*refusal = AXIS_VOLUME_LEASE_BUSY;
	g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_BUSY, "Another program has the file open for writing.");
}

static gboolean
on_guard_fs(
	AxisVolumeGuard *guard,
	gint             fd
){
	AxisStorageFsIdentity top;
	AxisStorageFsIdentity here;
	gint err = 0;

	return axis_storage_fs_identify(axis_volume_guard_get_fd(guard), &top, &err) &&
		axis_storage_fs_identify(fd, &here, &err) && here.dev == top.dev &&
		(!here.has_mnt_id || !top.has_mnt_id || here.mnt_id == top.mnt_id);
}

/* Whether @fd is on a filesystem of the list.  %FALSE when it cannot be
 * told. */
static gboolean
on_lease_fs(gint fd)
{
	const gsize type = g_atomic_pointer_get(&test_fs_type);
	AxisStorageFsInfo info;
	gint err = 0;

	if (type != 0)
		return axis_volume_lease_fs_type(type);
	return axis_storage_fs_info(fd, &info, &err) && axis_volume_lease_fs_type(info.magic);
}

/* The file @name in @dir for reading.  O_NONBLOCK, so that nothing at the name
 * can make the open wait; the caller takes it off again. */
static gint
open_file(
	gint         dir,
	const gchar *name
){
	const gint flags = O_RDONLY | O_NOFOLLOW | O_NOCTTY | O_NONBLOCK | O_CLOEXEC;
	gint fd = -1;

	if (g_atomic_int_get(&refuse_noatime))
		errno = EPERM;
	else
		fd = openat(dir, name, flags | O_NOATIME);
	/* (Only the file's owner may ask for O_NOATIME.) */
	if (fd < 0 && errno == EPERM)
		fd = openat(dir, name, flags);
	return fd;
}

gboolean
axis_volume_lease_take(
	gint                     fd,
	AxisVolumeLeaseRefusal  *refusal,
	GError                 **error
){
	gint err;

	*refusal = AXIS_VOLUME_LEASE_OK;
	/* Before the lease: a break would otherwise send SIGIO, which ends the
	 * daemon. */
	if (fcntl(fd, F_SETSIG, SIGURG) != 0) {
		system_error(error, errno, "Cannot choose the signal of a lease");
		return FALSE;
	}
	if (lease_hook != NULL)
		lease_hook(fd, lease_hook_data);
	if (fcntl(fd, F_SETLEASE, F_RDLCK) == 0)
		return TRUE;
	err = errno;
	switch (err) {
	case EAGAIN:
	case EBUSY:
		busy(refusal, error);
		break;
	case EACCES:
	case EPERM:
		*refusal = AXIS_VOLUME_LEASE_NOT_OWNER;
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED,
			"The system gives Axis no lease on the file, which another user owns.");
		break;
	case EINVAL:
	case ENOSYS:
	case EOPNOTSUPP:
		*refusal = AXIS_VOLUME_LEASE_NOT_SUPPORTED;
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, "This filesystem gives no lease on a file.");
		break;
	default:
		system_error(error, err, "Cannot take a lease on the file");
	}
	return FALSE;
}

gint
axis_volume_lease_open(
	AxisVolumeGuard         *guard,
	const gchar *const      *parts,
	struct stat             *st,
	AxisVolumeLeaseRefusal  *refusal,
	GError                 **error
){
	const guint n = parts != NULL ? g_strv_length((gchar **)parts) : 0;
	struct stat now;
	gint dir = -1;
	gint fd = -1;
	guint i;

	*refusal = AXIS_VOLUME_LEASE_OK;
	g_return_val_if_fail(guard != NULL, -1);
	if (!axis_volume_guard_check(guard, error))
		return -1;
	for (i = 0; i < n; i++) {
		if (parts[i][0] == '\0' || strlen(parts[i]) > 255 || strchr(parts[i], '/') != NULL ||
		    strcmp(parts[i], ".") == 0 || strcmp(parts[i], "..") == 0)
			break;
	}
	if (n == 0 || n > MAX_PARTS || i < n) {
		g_set_error_literal(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID, "The file's path is not allowed.");
		return -1;
	}
	dir = openat(axis_volume_guard_get_fd(guard), ".", O_RDONLY | O_DIRECTORY | O_NOCTTY | O_CLOEXEC);
	if (dir < 0) {
		system_error(error, errno, "Cannot open the top of the volume");
		return -1;
	}
	for (i = 0; i + 1 < n; i++) {
		gint next = openat(dir, parts[i], O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_NOCTTY | O_CLOEXEC);

		if (next < 0) {
			system_error(error, errno, "Cannot open a folder of the file's path");
			goto fail;
		}
		close(dir);
		dir = next;
		if (!on_guard_fs(guard, dir)) {
			g_set_error_literal(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED,
				"A folder of the file's path is not on the volume's own filesystem.");
			goto fail;
		}
	}
	/* Not opened unless it is a regular file (a device is never opened). */
	if (fstatat(dir, parts[n - 1], &now, AT_SYMLINK_NOFOLLOW) != 0) {
		system_error(error, errno, "Cannot look at the file");
		goto fail;
	}
	if (!S_ISREG(now.st_mode))
		goto not_file;
	fd = open_file(dir, parts[n - 1]);
	if (fd < 0) {
		/* (Another program's lease for writing.) */
		if (errno == EWOULDBLOCK)
			busy(refusal, error);
		else
			system_error(error, errno, "Cannot open the file");
		goto fail;
	}
	if (fstat(fd, &now) != 0) {
		system_error(error, errno, "Cannot look at the file");
		goto fail;
	}
	if (!S_ISREG(now.st_mode) || !on_guard_fs(guard, fd))
		goto not_file;
	/* A lease may be given here, and hold nobody off: an overlay's file can be
	 * written through the folder under it. */
	if (!on_lease_fs(fd)) {
		*refusal = AXIS_VOLUME_LEASE_NOT_SUPPORTED;
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
			"On this filesystem a lease does not hold off every program that writes.");
		goto fail;
	}
	if (fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) & ~O_NONBLOCK) != 0) {
		system_error(error, errno, "Cannot open the file");
		goto fail;
	}
	if (!axis_volume_lease_take(fd, refusal, error))
		goto fail;
	/* What the caller goes by: the file from here on, not as it was before the
	 * lease, when a program could still write into it. */
	if (fstat(fd, &now) != 0) {
		system_error(error, errno, "Cannot look at the file");
		goto fail;
	}
	if (st != NULL)
		*st = now;
	close(dir);
	return fd;

not_file:
	g_set_error_literal(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED,
		"What is at the file's path is not a regular file of the volume.");
fail:
	axis_volume_lease_close(fd);
	close(dir);
	return -1;
}

gboolean
axis_volume_lease_held(gint fd)
{
	return fd >= 0 && fcntl(fd, F_GETLEASE) == F_RDLCK;
}

void
axis_volume_lease_close(gint fd)
{
	if (fd < 0)
		return;
	/* Given back by itself, not only by the close, which does so only once no
	 * child has a copy of the descriptor.  (EAGAIN: there is none.) */
	if (fcntl(fd, F_SETLEASE, F_UNLCK) != 0 && errno != EAGAIN)
		g_debug("storage: a lease could not be given back: %s", g_strerror(errno));
	close(fd);
}

gboolean
axis_volume_lease_fs_type(guint64 fs_type)
{
	return fs_type == FS_EXT || fs_type == FS_XFS || fs_type == FS_BTRFS || fs_type == FS_TMPFS;
}

gboolean
axis_volume_lease_disk(AxisVolumeGuard *guard)
{
	return on_lease_fs(axis_volume_guard_get_fd(guard));
}
