/*
 * axis-volume-lease.h - a read lease on a file of a volume, held while Axis
 * writes a file in its place
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 6; design.md section 13, Leases.  Nothing holds
 * one for long yet.)  A read lease is refused while any program has the file
 * open for writing.  Once held, every later open of the file for writing, by
 * any of its names, waits until the holder gives the lease back, or until the
 * system's lease-break time (/proc/sys/fs/lease-break-time, 45 seconds by
 * default) has passed; an open with O_NONBLOCK is refused at once.
 * Meanwhile axis_volume_lease_held() says no, and the holder decides.
 *
 * What a lease does not hold off: an open for reading with O_TRUNC, which
 * empties the file, and changes of its attributes and names.  Only its change
 * time shows those, so a holder looks at the file on its descriptor too.
 *
 * Rules for the holder:
 *  - It never opens the file for writing itself: that would wait for its own
 *    lease until the lease-break time has passed, and lose the lease.
 *  - A break is learnt by asking axis_volume_lease_held(), never by a signal:
 *    the kernel sends SIGURG, which does nothing by default, and no part of
 *    the daemon may handle it.
 *  - It holds the lease on the one descriptor that axis_volume_lease_open()
 *    returned, never on a copy of it, and closes it with
 *    axis_volume_lease_close().
 *
 * The filesystem must be one on which every open of the file, by any path,
 * meets the lease (axis_volume_lease_fs_type()).  axis_volume_lease_open()
 * refuses any other; axis_volume_lease_disk() is the same question, asked of
 * the volume beforehand.
 */

#ifndef AXIS_VOLUME_LEASE_H
#define AXIS_VOLUME_LEASE_H

#include <gio/gio.h>
#include <glib.h>
#include <sys/stat.h>

#include "storage/axis-volume-guard.h"

G_BEGIN_DECLS

/**
 * AxisVolumeLeaseRefusal:
 * @AXIS_VOLUME_LEASE_OK: the lease is held, or the failure is none of these
 *   (the file is not there, or is not a regular file; an error of the system
 *   or of the guard)
 * @AXIS_VOLUME_LEASE_BUSY: a program has the file open for writing
 * @AXIS_VOLUME_LEASE_NOT_OWNER: Axis is not the file's owner, and has no
 *   CAP_LEASE in the host's user namespace, which is where the kernel looks
 *   for it: that of a rootless container does not count
 * @AXIS_VOLUME_LEASE_NOT_SUPPORTED: the filesystem gives no leases, or is not
 *   one on which a lease holds off every writer (an overlay gives one, and a
 *   program can still write by the path in the folder under it)
 *
 * Why there is no lease.
 */
typedef enum
{
	AXIS_VOLUME_LEASE_OK = 0,
	AXIS_VOLUME_LEASE_BUSY,
	AXIS_VOLUME_LEASE_NOT_OWNER,
	AXIS_VOLUME_LEASE_NOT_SUPPORTED,
	AXIS_VOLUME_LEASE_N
} AxisVolumeLeaseRefusal;

/* The refusal's name, as it is stored ("busy", "not_owner",
 * "not_supported"); "none" for AXIS_VOLUME_LEASE_OK. */
const gchar *
axis_volume_lease_refusal_name(AxisVolumeLeaseRefusal refusal);

/**
 * axis_volume_lease_open:
 * @guard: a guard, for reading or for writing
 * @parts: the file's path from the top of the volume, as components (bytes;
 *   none "." or ".."), ended by %NULL; Axis's own names (a temporary name,
 *   the recycle folder) are allowed
 * @st: (out) (optional): the file as it is once the lease is held
 * @refusal: (out): why there is no lease
 * @error: return location for an error; always set when there is no lease
 *
 * Proves the volume again, opens the file for reading, one name at a time,
 * never through a symbolic link and never onto another filesystem or mount,
 * and takes a read lease on it, only where axis_volume_lease_fs_type() says
 * that this holds off every writer.  The descriptor is closed in a child when it
 * runs another program (O_CLOEXEC), so that no child keeps the lease alive,
 * and reading through it does not write the file's access time where the
 * system allows that (O_NOATIME).  The caller compares @st with the file it
 * expects.
 *
 * Returns: the file, with its lease held, to be closed with
 *   axis_volume_lease_close(); or -1
 */
gint
axis_volume_lease_open(
	AxisVolumeGuard         *guard,
	const gchar *const      *parts,
	struct stat             *st,
	AxisVolumeLeaseRefusal  *refusal,
	GError                 **error
);

/**
 * axis_volume_lease_take:
 * @fd: a regular file, open for reading only
 * @refusal: (out): why there is no lease
 *
 * The part of axis_volume_lease_open() that takes the lease, on a file that
 * is open already.  It does not look at the filesystem: the caller has.
 *
 * Returns: %TRUE when the lease is held
 */
gboolean
axis_volume_lease_take(
	gint                     fd,
	AxisVolumeLeaseRefusal  *refusal,
	GError                 **error
);

/* Whether the lease on @fd is still held whole: %FALSE once a program waits to
 * open the file for writing (or was refused with O_NONBLOCK), and once the
 * system has taken the lease away. */
gboolean
axis_volume_lease_held(gint fd);

/* Gives the lease on @fd back, whatever became of it, so that a program that
 * waits goes on, and closes @fd.  -1 is allowed. */
void
axis_volume_lease_close(gint fd);

/* Whether a read lease holds off every writer on the filesystem of the type
 * @fs_type (statfs f_type), so that Fix tags may write there: ext2 to ext4,
 * XFS, Btrfs and tmpfs. */
gboolean
axis_volume_lease_fs_type(guint64 fs_type);

/* axis_volume_lease_fs_type() for the guard's filesystem.  %FALSE when it
 * cannot be told. */
gboolean
axis_volume_lease_disk(AxisVolumeGuard *guard);

/* Tests: called with the open file just before its lease is asked for. */
typedef void (*AxisVolumeLeaseHook)(gint fd, gpointer data);

void
axis_volume_lease_test_hook(
	AxisVolumeLeaseHook hook,
	gpointer            data
);

/* Tests: while @refuse, an open with O_NOATIME is refused with EPERM, as that
 * of another owner's file is. */
void
axis_volume_lease_test_refuse_noatime(gboolean refuse);

/* Tests: every file's filesystem is taken for the type @fs_type, until this
 * is called with 0. */
void
axis_volume_lease_test_fs_type(guint32 fs_type);

G_END_DECLS

#endif /* AXIS_VOLUME_LEASE_H */
