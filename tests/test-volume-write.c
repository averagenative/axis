/*
 * test-volume-write.c - the volume write layer proves the volume again at
 * the start of every operation: with the disk moved away after a guard was
 * taken and another directory put at its path (carrying another volume's
 * marker, or a copy of this volume's own), every operation that changes a
 * file is refused through that guard, and neither the old tree nor the new
 * one changes
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Disks are directories under the test's scratch directory, as in the
 * import and storage tests, and, in a user and mount namespace of the
 * test's own (as test-import-mounts.c), small tmpfs filesystems unmounted
 * lazily or mounted over; nothing is mounted on the host and nothing
 * outside the scratch directory is touched.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <sched.h>
#include <signal.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/xattr.h>
#include <time.h>
#include <unistd.h>

#include "axis-test-db.h"
#include "axis-test-library.h"
#include "axis-test-storage.h"
#include "axis-test-tags.h"
#include "modules/music/axis-music-tag.h"
#include "storage/axis-storage-error.h"
#include "storage/axis-storage-fs.h"
#include "storage/axis-volume-guard.h"
#include "storage/axis-volume-lease.h"
#include "storage/axis-volume-marker.h"
#include "storage/axis-volume-write.h"

#define OTHER_UUID  "5d4c3b2a-1f0e-4d9c-8b7a-6f5e4d3c2b1a"
#define FOLDER      "Movies/Movie (2001)"
#define MOVIE       "Movie (2001).mkv"
#define SECOND_NAME AXIS_VOLUME_TEMP_PREFIX "5"
#define OTHER_FILE  AXIS_VOLUME_TEMP_PREFIX "6"
#define WORK_FILE   "1-1.tmp"
/* The recycled file's other name, in "Movies". */
#define BESIDE      "Beside.mkv"

typedef enum
{
	OP_MKDIR,
	OP_RMDIR,
	OP_UNLINK_TEMP,
	OP_LINK_TEMP,
	OP_COPY_TEMP,
	OP_PUBLISH,
	OP_SWAP,
	OP_RETIRE_LINK,
	OP_RETIRE_MOVE,
	OP_REMOVE_RECYCLED,
	OP_SETTLE,
	OP_ADOPT,
	OP_RENAME_WORK,
	OP_UNLINK_WORK,
	OP_REMOVE_FOLDER,
	OP_REMOVE_FILE,
	OP_MOVE_TEMP,
	OP_MOVE_BACK,
	OP_REMOVE_MOVED,
	OP_UNLINK_BESIDE,
	OP_UNLINK_RECYCLED_BESIDE,
	OP_SWAP_BACK,
	OP_EXCHANGE_RECYCLED,
	N_OPS
} Op;

static const gchar *const op_names[] = {
	"mkdir", "rmdir_created", "unlink_temp", "link_temp", "copy_temp", "publish", "swap", "retire (link)",
	"retire (move)", "remove_recycled", "settle", "adopt", "rename_work", "unlink_work", "remove_folder",
	"remove_file", "move_temp", "move_back", "remove_moved", "unlink_temp_beside", "unlink_recycled_beside", "swap_back",
	"exchange_recycled"
};

/* A finished download's leftover folder, for remove_folder, and a job's file
 * straight in the downloads folder, for remove_file. */
#define JOB_FOLDER  "Downloads/Some.Job.2001"
#define LOOSE_FILE  "Loose.Job.2002.mkv"
/* A download's file to move into the library (move_temp); a file moved into
 * the movie's folder under a temporary name, to move back (move_back); a
 * download's file whose verified copy is in the library (remove_moved). */
#define MOVE_FILE   "Move.Job.2003.mkv"
#define MOVED_TEMP  AXIS_VOLUME_TEMP_PREFIX "11"
#define MOVED_BACK  "Moved.Back.2004.mkv"
#define COPIED_FILE "Copied.Job.2005.mkv"
#define COPIED_TEXT "a download copied across volumes"

/* How the disk is replaced under the guard. */
typedef enum
{
	REPLACE_RENAME,	/* a directory: moved away, another put at its path */
	REPLACE_DETACH,	/* a tmpfs: unmounted lazily (still reachable through a bind elsewhere) */
	REPLACE_OVER	/* a tmpfs: another tmpfs mounted over it */
} Replace;

typedef struct
{
	AxisTestLibrary *t;
	gboolean         mounts;	/* the disk is a filesystem of its own (in a namespace) */
	gchar           *disk;
	gchar           *moved;
	gchar           *stash;
	gchar           *source;	/* a file off the volume, for copy_temp */
	gint64           volume;
	guint64          empty_ino;
	guint64          recycled_ino;
	guint64          recycled_size;
	gchar           *recycled_name;
} Fixture;

static void
mount_tmpfs(const gchar *where)
{
	if (mount("axis-test", where, "tmpfs", 0, "size=16m,mode=0755") != 0)
		g_error("mount tmpfs on %s: %s", where, g_strerror(errno));
}

/* An overlay whose layers are all in the folder @layers. */
static gint
mount_overlay(
	const gchar *where,
	const gchar *layers
){
	static const gchar *const names[] = { "lower", "upper", "work" };
	g_autofree gchar *options = NULL;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(names); i++) {
		g_autofree gchar *path = g_build_filename(layers, names[i], NULL);

		axis_test_storage_mkdir(path);
	}
	options = g_strdup_printf("lowerdir=%s/lower,upperdir=%s/upper,workdir=%s/work,userxattr", layers, layers, layers);
	return mount("axis-test", where, "overlay", 0, options);
}

static guint64
inode_of(const gchar *path)
{
	struct stat st;

	g_assert_cmpint(lstat(path, &st), ==, 0);
	return (guint64)st.st_ino;
}

/* A file's times, in nanoseconds since the epoch. */
static gint64
mtime_of(const struct stat *st)
{
	return (gint64)st->st_mtim.tv_sec * G_GINT64_CONSTANT(1000000000) + st->st_mtim.tv_nsec;
}

static gint64
ctime_of(const struct stat *st)
{
	return (gint64)st->st_ctim.tv_sec * G_GINT64_CONSTANT(1000000000) + st->st_ctim.tv_nsec;
}

/* 0 when nothing is there (an earlier operation of the in-place test moved
 * it). */
static guint64
maybe_inode(const gchar *path)
{
	struct stat st;

	return lstat(path, &st) == 0 ? (guint64)st.st_ino : 0;
}

static gint
open_dir(
	AxisVolumeGuard *guard,
	const gchar     *relative
){
	g_autoptr(GError) error = NULL;
	gint fd = axis_volume_guard_open_dir(guard, relative, &error);

	g_assert_no_error(error);
	g_assert_cmpint(fd, >=, 0);
	return fd;
}

static AxisVolumeGuard *
guard_of(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	AxisVolumeGuard *guard = axis_volume_guard_acquire(fx->t->storage, fx->volume, AXIS_VOLUME_INTENT_WRITE, &error);

	g_assert_no_error(error);
	g_assert_nonnull(guard);
	return guard;
}

/* What the fixture's disk is: a folder, or in a namespace a mount. */
typedef enum
{
	DISK_FOLDER = 0,
	DISK_TMPFS,
	DISK_OVERLAY
} DiskKind;

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autofree gchar *movie = NULL;
	g_autofree gchar *old = NULL;
	gint folder;
	gint movies;
	gint top;
	gint dir;

	memset(fx, 0, sizeof(*fx));
	axis_test_log_init();
	axis_test_log_reset();
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*is offline at*");
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*does not match what is at*");
	fx->mounts = GPOINTER_TO_INT(data) != DISK_FOLDER;
	fx->t = axis_test_library_new(4);
	if (fx->t == NULL)
		return;
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	if (fx->mounts) {
		g_autofree gchar *where = g_build_filename(fx->t->media, "disk1", NULL);

		axis_test_storage_mkdir(where);
		if (GPOINTER_TO_INT(data) == DISK_OVERLAY) {
			g_autofree gchar *layers = g_build_filename(fx->t->dir, "layers", NULL);

			axis_test_storage_mkdir(layers);
			mount_tmpfs(layers);
			if (mount_overlay(where, layers) != 0)
				g_error("mount an overlay on %s: %s", where, g_strerror(errno));
		} else {
			mount_tmpfs(where);
		}
	}
	fx->disk = axis_test_library_disk(fx->t, "disk1");
	fx->moved = g_strconcat(fx->disk, ".moved", NULL);
	fx->stash = g_build_filename(fx->t->dir, "stash-mount", NULL);
	fx->volume = axis_test_library_add_volume(fx->t, fx->disk, "Disk");
	axis_test_library_add_root(fx->t, fx->volume, fx->disk, "Movies", AXIS_MEDIA_MOVIES);

	/* A movie, a second name of it, another file beside it, a folder made by
	 * the write layer, a file in the recycle folder, a file in the work
	 * area. */
	movie = g_build_filename(fx->disk, FOLDER, MOVIE, NULL);
	old = g_build_filename(fx->disk, "Movies", "Old.mkv", NULL);
	{
		g_autofree gchar *folder_path = g_build_filename(fx->disk, FOLDER, NULL);
		g_autofree gchar *other = g_build_filename(fx->disk, FOLDER, OTHER_FILE, NULL);

		axis_test_storage_mkdir(folder_path);
		axis_test_storage_write(movie, "the movie");
		axis_test_storage_write(other, "another file");
	}
	axis_test_storage_write(old, "an old movie");
	fx->source = g_build_filename(fx->t->dir, "source.mkv", NULL);
	axis_test_storage_write(fx->source, "a download, off the volume");
	{
		g_autofree gchar *job = g_build_filename(fx->disk, JOB_FOLDER, NULL);
		g_autofree gchar *inner = g_build_filename(job, "Sample", NULL);
		g_autofree gchar *nfo = g_build_filename(job, "Some.Job.2001.nfo", NULL);
		g_autofree gchar *sample = g_build_filename(inner, "sample.mkv", NULL);

		g_autofree gchar *loose = g_build_filename(fx->disk, "Downloads", LOOSE_FILE, NULL);
		g_autofree gchar *move = g_build_filename(fx->disk, "Downloads", MOVE_FILE, NULL);
		g_autofree gchar *moved = g_build_filename(fx->disk, FOLDER, MOVED_TEMP, NULL);
		g_autofree gchar *copied = g_build_filename(fx->disk, "Downloads", COPIED_FILE, NULL);

		axis_test_storage_mkdir(inner);
		axis_test_storage_write(nfo, "an nfo");
		axis_test_storage_write(sample, "a sample");
		axis_test_storage_write(loose, "a job's one file");
		axis_test_storage_write(move, "a download to move");
		axis_test_storage_write(moved, "a download moved in");
		axis_test_storage_write(copied, COPIED_TEXT);
	}

	guard = guard_of(fx);
	folder = open_dir(guard, FOLDER);
	movies = open_dir(guard, "Movies");
	g_assert_true(axis_volume_write_link_temp(guard, folder, MOVIE, inode_of(movie), folder, SECOND_NAME, &error));
	g_assert_no_error(error);
	dir = axis_volume_write_mkdir(guard, movies, "Empty", 0755, NULL, &fx->empty_ino, &error);
	g_assert_no_error(error);
	close(dir);
	{
		const gchar *const where[] = { "Movies", NULL };
		gchar *name = NULL;

		fx->recycled_size = 12;
		fx->recycled_ino = inode_of(old);
		g_assert_true(axis_volume_write_retire(guard, movies, "Old.mkv", fx->recycled_ino, where, 0700,
			AXIS_VOLUME_RETIRE_MOVE, &name, &error));
		g_assert_no_error(error);
		fx->recycled_name = name;
		{
			g_autofree gchar *recycled = g_build_filename(fx->disk, AXIS_VOLUME_RECYCLE_DIR, "Movies", name, NULL);
			g_autofree gchar *beside = g_build_filename(fx->disk, "Movies", BESIDE, NULL);

			g_assert_cmpint(link(recycled, beside), ==, 0);
		}
	}
	top = axis_volume_guard_get_fd(guard);
	dir = axis_volume_write_mkdir(guard, top, AXIS_VOLUME_WORK_DIR, 0700, NULL, NULL, &error);
	g_assert_no_error(error);
	close(dir);
	{
		g_autofree gchar *work_file = g_build_filename(fx->disk, AXIS_VOLUME_WORK_DIR, WORK_FILE, NULL);

		axis_test_storage_write(work_file, "a converted file");
	}
	close(folder);
	close(movies);
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	if (fx->t != NULL) {
		if (fx->mounts) {
			g_autofree gchar *layers = g_build_filename(fx->t->dir, "layers", NULL);

			(void)umount2(fx->disk, MNT_DETACH);
			(void)umount2(layers, MNT_DETACH);
		}
		axis_test_library_free(fx->t);
	}
	g_free(fx->disk);
	g_free(fx->moved);
	g_free(fx->stash);
	g_free(fx->source);
	g_free(fx->recycled_name);
	axis_test_log_reset();
}

/* Another volume's marker at @dir, or (@same) a copy of this volume's own,
 * read from @from. */
static void
put_marker(
	const gchar *dir,
	const gchar *from_dir,
	gboolean     same
){
	if (same) {
		g_autofree gchar *from = g_build_filename(from_dir, AXIS_VOLUME_MARKER_NAME, NULL);
		g_autofree gchar *to = g_build_filename(dir, AXIS_VOLUME_MARKER_NAME, NULL);
		g_autofree gchar *content = NULL;
		gsize length = 0;

		g_assert_true(g_file_get_contents(from, &content, &length, NULL));
		g_assert_true(g_file_set_contents(to, content, (gssize)length, NULL));
	} else {
		axis_test_storage_write_marker(dir, OTHER_UUID);
	}
}

/* The disk goes from its path and another takes the path, as @how says,
 * with another volume's marker or (@same) a copy of this one's. */
static void
replace_disk(
	Fixture  *fx,
	Replace   how,
	gboolean  same
){
	switch (how) {
	case REPLACE_RENAME:
		g_assert_cmpint(g_rename(fx->disk, fx->moved), ==, 0);
		axis_test_storage_mkdir(fx->disk);
		put_marker(fx->disk, fx->moved, same);
		break;
	case REPLACE_DETACH:
		/* Unmounted lazily: what the guard holds stays reachable (here
		 * through a bind mount, for the test to look at), the path shows
		 * the directory it was mounted on, with a marker put there. */
		axis_test_storage_mkdir(fx->stash);
		g_assert_cmpint(mount(fx->disk, fx->stash, NULL, MS_BIND, NULL), ==, 0);
		g_assert_cmpint(umount2(fx->disk, MNT_DETACH), ==, 0);
		put_marker(fx->disk, fx->stash, same);
		break;
	case REPLACE_OVER:
		{
			g_autofree gchar *marker = g_build_filename(fx->disk, AXIS_VOLUME_MARKER_NAME, NULL);
			g_autofree gchar *content = NULL;
			gsize length = 0;

			g_assert_true(g_file_get_contents(marker, &content, &length, NULL));
			mount_tmpfs(fx->disk);
			if (same)
				g_assert_true(g_file_set_contents(marker, content, (gssize)length, NULL));
			else
				axis_test_storage_write_marker(fx->disk, OTHER_UUID);
		}
		break;
	default:
		g_assert_not_reached();
	}
}

/* The old disk's tree, as it is while it is away (%NULL: only once it is
 * back). */
static gchar *
old_tree(
	Fixture *fx,
	Replace  how
){
	switch (how) {
	case REPLACE_RENAME:
		return axis_test_storage_digest(fx->moved);
	case REPLACE_DETACH:
		return axis_test_storage_digest(fx->stash);
	default:
		return NULL;
	}
}

static void
restore_disk(
	Fixture *fx,
	Replace  how
){
	g_autofree gchar *marker = g_build_filename(fx->disk, AXIS_VOLUME_MARKER_NAME, NULL);

	switch (how) {
	case REPLACE_RENAME:
		g_assert_cmpint(g_unlink(marker), ==, 0);
		g_assert_cmpint(g_rmdir(fx->disk), ==, 0);
		g_assert_cmpint(g_rename(fx->moved, fx->disk), ==, 0);
		break;
	case REPLACE_DETACH:
		g_assert_cmpint(g_unlink(marker), ==, 0);
		g_assert_cmpint(mount(fx->stash, fx->disk, NULL, MS_BIND, NULL), ==, 0);
		g_assert_cmpint(umount2(fx->stash, MNT_DETACH), ==, 0);
		g_assert_cmpint(g_rmdir(fx->stash), ==, 0);
		break;
	case REPLACE_OVER:
		g_assert_cmpint(umount2(fx->disk, MNT_DETACH), ==, 0);
		break;
	default:
		g_assert_not_reached();
	}
}

/* @op through @guard, with the descriptors opened before the disk went. */
static gboolean
run_op(
	Fixture         *fx,
	Op               op,
	AxisVolumeGuard *guard,
	gint             movies,
	gint             folder,
	gint             work,
	gint             downloads,
	guint64          movie_ino,
	guint64          second_ino,
	guint64          other_ino,
	guint64          work_ino,
	GError         **error
){
	const gchar *const where[] = { "Movies", "Movie (2001)", NULL };
	gboolean ok = FALSE;

	switch (op) {
	case OP_MKDIR:
		{
			gint fd = axis_volume_write_mkdir(guard, movies, "New", 0755, NULL, NULL, error);

			ok = fd >= 0;
			if (fd >= 0)
				close(fd);
		}
		break;
	case OP_RMDIR:
		ok = axis_volume_write_rmdir_created(guard, movies, "Empty", fx->empty_ino, error);
		break;
	case OP_UNLINK_TEMP:
		ok = axis_volume_write_unlink_temp(guard, folder, SECOND_NAME, second_ino, FALSE, NULL, error);
		break;
	case OP_LINK_TEMP:
		ok = axis_volume_write_link_temp(guard, folder, MOVIE, movie_ino, folder, AXIS_VOLUME_TEMP_PREFIX "7", error);
		break;
	case OP_COPY_TEMP:
		{
			gint source = open(fx->source, O_RDONLY | O_CLOEXEC);
			g_autofree gchar *checksum = NULL;
			guint64 ino = 0;

			g_assert_cmpint(source, >=, 0);
			ok = axis_volume_write_copy_temp(guard, source, -1, NULL, 26, folder, AXIS_VOLUME_TEMP_PREFIX "8", NULL,
				NULL, &ino, NULL, &checksum, error);
			close(source);
		}
		break;
	case OP_PUBLISH:
		ok = axis_volume_write_publish(guard, folder, SECOND_NAME, second_ino, "Movie (2001) copy.mkv", error);
		break;
	case OP_SWAP:
		ok = axis_volume_write_swap(guard, folder, OTHER_FILE, other_ino, MOVIE, movie_ino, error);
		break;
	case OP_RETIRE_LINK:
	case OP_RETIRE_MOVE:
		{
			gchar *name = NULL;

			ok = axis_volume_write_retire(guard, folder, MOVIE, movie_ino, where, 0700, op == OP_RETIRE_LINK ?
				AXIS_VOLUME_RETIRE_LINK : AXIS_VOLUME_RETIRE_MOVE, &name, error);
			g_free(name);
		}
		break;
	case OP_REMOVE_RECYCLED:
		{
			const gchar *parts[4];
			AxisVolumeRecycledOutcome outcome;

			parts[0] = AXIS_VOLUME_RECYCLE_DIR;
			parts[1] = "Movies";
			parts[2] = fx->recycled_name;
			parts[3] = NULL;
			ok = axis_volume_write_remove_recycled(guard, parts, fx->recycled_ino, fx->recycled_size, &outcome, error);
		}
		break;
	case OP_SETTLE:
		{
			struct stat st;

			ok = axis_volume_write_settle(guard, work, WORK_FILE, work_ino, 0644, getuid(), getgid(), 1600000000, 0,
				TRUE, &st, error);
		}
		break;
	case OP_ADOPT:
		ok = axis_volume_write_adopt(guard, work, WORK_FILE, work_ino, folder, AXIS_VOLUME_TEMP_PREFIX "9", error);
		break;
	case OP_RENAME_WORK:
		ok = axis_volume_write_rename_work(guard, work, WORK_FILE, work_ino, "trial-1.mkv", error);
		break;
	case OP_UNLINK_WORK:
		ok = axis_volume_write_unlink_work(guard, work, WORK_FILE, work_ino, NULL, error);
		break;
	case OP_REMOVE_FOLDER:
		{
			AxisVolumeFolderOutcome outcome;

			ok = axis_volume_write_remove_folder(guard, downloads, "Some.Job.2001", 0, &outcome, NULL, error);
			/* With the volume in place it is removed (a refusal below is the
			 * guard's, never an outcome). */
			if (ok)
				g_assert_cmpint(outcome, ==, AXIS_VOLUME_FOLDER_REMOVED);
		}
		break;
	case OP_REMOVE_FILE:
		{
			AxisVolumeRecycledOutcome outcome;
			struct stat st;

			g_assert_cmpint(fstatat(downloads, LOOSE_FILE, &st, AT_SYMLINK_NOFOLLOW), ==, 0);
			ok = axis_volume_write_remove_file(guard, downloads, LOOSE_FILE, (guint64)st.st_ino, &outcome, error);
			if (ok)
				g_assert_cmpint(outcome, ==, AXIS_VOLUME_RECYCLED_REMOVED);
		}
		break;
	case OP_MOVE_TEMP:
		{
			struct stat st;

			g_assert_cmpint(fstatat(downloads, MOVE_FILE, &st, AT_SYMLINK_NOFOLLOW), ==, 0);
			ok = axis_volume_write_move_temp(guard, downloads, MOVE_FILE, (guint64)st.st_ino, folder,
				AXIS_VOLUME_TEMP_PREFIX "10", error);
		}
		break;
	case OP_MOVE_BACK:
		{
			struct stat st;

			g_assert_cmpint(fstatat(folder, MOVED_TEMP, &st, AT_SYMLINK_NOFOLLOW), ==, 0);
			ok = axis_volume_write_move_back(guard, folder, MOVED_TEMP, (guint64)st.st_ino, downloads, MOVED_BACK,
				error);
		}
		break;
	case OP_REMOVE_MOVED:
		{
			AxisVolumeRecycledOutcome outcome;
			struct stat st;

			g_assert_cmpint(fstatat(downloads, COPIED_FILE, &st, AT_SYMLINK_NOFOLLOW), ==, 0);
			ok = axis_volume_write_remove_moved(guard, downloads, COPIED_FILE, (guint64)st.st_ino, (guint64)st.st_size,
				mtime_of(&st), ctime_of(&st), &outcome, error);
			if (ok)
				g_assert_cmpint(outcome, ==, AXIS_VOLUME_RECYCLED_REMOVED);
		}
		break;
	case OP_UNLINK_BESIDE:
		ok = axis_volume_write_unlink_temp_beside(guard, folder, SECOND_NAME, second_ino, folder, MOVIE, NULL, error);
		break;
	case OP_UNLINK_RECYCLED_BESIDE:
	case OP_EXCHANGE_RECYCLED:
		{
			const gchar *parts[4];

			parts[0] = AXIS_VOLUME_RECYCLE_DIR;
			parts[1] = "Movies";
			parts[2] = fx->recycled_name;
			parts[3] = NULL;
			ok = op == OP_EXCHANGE_RECYCLED ?
				axis_volume_write_exchange_recycled(guard, parts, fx->recycled_ino, folder, MOVIE, movie_ino, NULL, NULL,
					error) :
				axis_volume_write_unlink_recycled_beside(guard, parts, fx->recycled_ino, movies, BESIDE, NULL, error);
		}
		break;
	case OP_SWAP_BACK:
		ok = axis_volume_write_swap_back(guard, folder, OTHER_FILE, other_ino, MOVIE, movie_ino, NULL, NULL, error);
		break;
	default:
		g_assert_not_reached();
	}
	return ok;
}

/* One operation: a guard and its descriptors taken; with @replace the disk
 * is replaced before the operation, which must be refused with both trees
 * as they were; without, it must succeed (the setup is one where it
 * would). */
static void
one_op(
	Fixture  *fx,
	Op        op,
	gboolean  replace,
	Replace   how,
	gboolean  same
){
	static const gchar *const ways[] = {
		"the disk moved away and another directory put at its path",
		"the disk unmounted lazily, its mount point left at its path",
		"another disk mounted over it"
	};
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisVolumeGuard) guard = guard_of(fx);
	g_autofree gchar *movie = g_build_filename(fx->disk, FOLDER, MOVIE, NULL);
	g_autofree gchar *second = g_build_filename(fx->disk, FOLDER, SECOND_NAME, NULL);
	g_autofree gchar *other = g_build_filename(fx->disk, FOLDER, OTHER_FILE, NULL);
	g_autofree gchar *work_file = g_build_filename(fx->disk, AXIS_VOLUME_WORK_DIR, WORK_FILE, NULL);
	g_autofree gchar *old_before = NULL;
	g_autofree gchar *old_after = NULL;
	g_autofree gchar *new_before = NULL;
	g_autofree gchar *new_after = NULL;
	guint64 movie_ino = maybe_inode(movie);
	guint64 second_ino = maybe_inode(second);
	guint64 other_ino = maybe_inode(other);
	guint64 work_ino = maybe_inode(work_file);
	gint movies = open_dir(guard, "Movies");
	gint folder = open_dir(guard, FOLDER);
	gint downloads = open_dir(guard, "Downloads");
	gint work = openat(axis_volume_guard_get_fd(guard), AXIS_VOLUME_WORK_DIR, O_RDONLY | O_DIRECTORY | O_NOFOLLOW |
		O_CLOEXEC);
	gboolean ok;

	g_assert_cmpint(work, >=, 0);
	g_test_message("%s, %s%s", op_names[op], !replace ? "the volume in place" : ways[how], !replace ? "" : same ?
		", with a copy of its marker" : ", with another volume's marker");
	if (replace) {
		old_before = axis_test_storage_digest(fx->disk);
		replace_disk(fx, how, same);
		new_before = axis_test_storage_digest(fx->disk);
	}
	ok = run_op(fx, op, guard, movies, folder, work, downloads, movie_ino, second_ino, other_ino, work_ino, &error);
	close(movies);
	close(folder);
	close(downloads);
	close(work);
	if (!replace) {
		if (!ok)
			g_error("%s failed with the volume in place: %s", op_names[op], error->message);
		return;
	}
	if (ok)
		g_error("%s wrote through a guard whose disk was replaced", op_names[op]);
	g_assert_nonnull(error);
	old_after = old_tree(fx, how);
	new_after = axis_test_storage_digest(fx->disk);
	g_assert_cmpstr(new_before, ==, new_after);
	/* Everything after it through the same guard is refused too. */
	g_clear_error(&error);
	g_assert_false(axis_volume_guard_writable(guard, &error));
	g_assert_nonnull(error);
	restore_disk(fx, how);
	if (old_after == NULL)
		old_after = axis_test_storage_digest(fx->disk);
	g_assert_cmpstr(old_before, ==, old_after);
}

/* Spec (storage-volumes): every write operation refuses through a guard
 * whose disk was replaced after it was taken, whoever calls it (the import
 * pipeline, the TV series' per-file path, the conversions), and changes
 * neither tree. */
static void
test_replaced_under_guard(Fixture *fx, gconstpointer data)
{
	guint op;

	if (fx->t == NULL)
		return;
	for (op = 0; op < N_OPS; op++) {
		one_op(fx, (Op)op, TRUE, REPLACE_RENAME, FALSE);
		one_op(fx, (Op)op, TRUE, REPLACE_RENAME, TRUE);
	}
}

/* ── On real filesystems ────────────────────────────────────────── */

static gboolean
namespaces_available(void)
{
	pid_t pid = fork();
	gint status = 0;

	if (pid == 0)
		_exit(unshare(CLONE_NEWUSER | CLONE_NEWNS) == 0 ? 0 : 1);
	if (pid < 0 || waitpid(pid, &status, 0) != pid)
		return FALSE;
	return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

static void
write_proc(
	const gchar *path,
	const gchar *text
){
	gint fd = open(path, O_WRONLY | O_CLOEXEC);

	if (fd < 0)
		g_error("open %s: %s", path, g_strerror(errno));
	if (write(fd, text, strlen(text)) != (gssize)strlen(text))
		g_error("write %s: %s", path, g_strerror(errno));
	close(fd);
}

/* As test-import-mounts.c: a user and mount namespace of the test's own, in
 * which the disk is a small tmpfs; nothing is mounted on the host. */
static void
enter_namespace(void)
{
	g_autofree gchar *uid_map = g_strdup_printf("0 %u 1\n", (guint)getuid());
	g_autofree gchar *gid_map = g_strdup_printf("0 %u 1\n", (guint)getgid());

	if (prctl(PR_SET_DUMPABLE, 1, 0, 0, 0) != 0)
		g_error("prctl: %s", g_strerror(errno));
	if (unshare(CLONE_NEWUSER | CLONE_NEWNS) != 0)
		g_error("unshare: %s", g_strerror(errno));
	write_proc("/proc/self/setgroups", "deny");
	write_proc("/proc/self/uid_map", uid_map);
	write_proc("/proc/self/gid_map", gid_map);
	g_assert_cmpint(mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL), ==, 0);
}

static void
mounted_body(void)
{
	Fixture fx;
	guint op;

	fixture_setup(&fx, GINT_TO_POINTER(DISK_TMPFS));
	g_assert_nonnull(fx.t);
	for (op = 0; op < N_OPS; op++) {
		one_op(&fx, (Op)op, TRUE, REPLACE_DETACH, FALSE);
		one_op(&fx, (Op)op, TRUE, REPLACE_DETACH, TRUE);
		one_op(&fx, (Op)op, TRUE, REPLACE_OVER, FALSE);
		one_op(&fx, (Op)op, TRUE, REPLACE_OVER, TRUE);
	}
	g_print("refused: %u operations, four ways each\n", (guint)N_OPS);

	/* A filesystem mounted inside a download's folder: nothing is removed. */
	{
		g_autofree gchar *job = g_build_filename(fx.disk, JOB_FOLDER, NULL);
		g_autofree gchar *inner = g_build_filename(job, "Sample", NULL);
		g_autofree gchar *mounted_file = g_build_filename(inner, "on-another-fs.mkv", NULL);
		g_autofree gchar *before = NULL;
		g_autofree gchar *after = NULL;
		g_autoptr(AxisVolumeGuard) guard = guard_of(&fx);
		g_autoptr(GError) error = NULL;
		AxisVolumeFolderOutcome outcome;
		guint removed = 99;
		gint downloads;

		mount_tmpfs(inner);
		axis_test_storage_write(mounted_file, "a file of another filesystem");
		before = axis_test_storage_digest(job);
		downloads = open_dir(guard, "Downloads");
		g_assert_true(axis_volume_write_remove_folder(guard, downloads, "Some.Job.2001", 0, &outcome, &removed,
			&error));
		g_assert_no_error(error);
		g_assert_cmpint(outcome, ==, AXIS_VOLUME_FOLDER_OTHER_FS);
		g_assert_cmpuint(removed, ==, 0);
		close(downloads);
		after = axis_test_storage_digest(job);
		g_assert_cmpstr(after, ==, before);
		g_print("a filesystem inside a download's folder: nothing removed\n");

		/* A move onto that other filesystem: refused, the download's file
		 * where it was. */
		{
			g_autofree gchar *source = g_build_filename(fx.disk, "Downloads", MOVE_FILE, NULL);
			gint other;

			downloads = open_dir(guard, "Downloads");
			other = open(inner, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
			g_assert_cmpint(other, >=, 0);
			g_assert_false(axis_volume_write_move_temp(guard, downloads, MOVE_FILE, inode_of(source), other,
				AXIS_VOLUME_TEMP_PREFIX "12", &error));
			g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED);
			g_clear_error(&error);
			g_assert_true(g_file_test(source, G_FILE_TEST_IS_REGULAR));
			close(other);
			close(downloads);
			g_print("a move onto another filesystem: refused\n");
		}
		/* Nor a lease on a file there, nor a name of the recycle folder there
		 * (add-music-module 8.6). */
		{
			const gchar *const there[] = { "Downloads", "Some.Job.2001", "Sample", "on-another-fs.mkv", NULL };
			const gchar *const recycled[] = { AXIS_VOLUME_RECYCLE_DIR, "Mounted", BESIDE, NULL };
			g_autofree gchar *place = g_build_filename(fx.disk, AXIS_VOLUME_RECYCLE_DIR, "Mounted", NULL);
			g_autofree gchar *file = g_build_filename(place, BESIDE, NULL);
			g_autofree gchar *beside = g_build_filename(fx.disk, "Movies", BESIDE, NULL);
			AxisVolumeLeaseRefusal refusal;
			gint movies = open_dir(guard, "Movies");

			g_assert_cmpint(axis_volume_lease_open(guard, there, NULL, &refusal, &error), <, 0);
			g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED);
			g_clear_error(&error);
			/* Nor on one file of another filesystem, mounted at a name in a
			 * folder of the volume's own. */
			{
				const gchar *const one[] = { "Movies", BESIDE, NULL };

				g_assert_cmpint(mount(fx.source, beside, NULL, MS_BIND, NULL), ==, 0);
				g_assert_cmpint(axis_volume_lease_open(guard, one, NULL, &refusal, &error), <, 0);
				g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED);
				g_clear_error(&error);
				g_assert_cmpint(umount2(beside, MNT_DETACH), ==, 0);
			}
			axis_test_storage_mkdir(place);
			mount_tmpfs(place);
			axis_test_storage_write(file, "a recycled file of another filesystem");
			g_assert_false(axis_volume_write_unlink_recycled_beside(guard, recycled, inode_of(file), movies, BESIDE, NULL,
				&error));
			g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED);
			g_assert_nonnull(strstr(error->message, "own filesystem"));
			g_clear_error(&error);
			g_assert_false(axis_volume_write_exchange_recycled(guard, recycled, inode_of(file), movies, BESIDE,
				inode_of(beside), NULL, NULL, &error));
			g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED);
			g_assert_nonnull(strstr(error->message, "own filesystem"));
			g_clear_error(&error);
			g_assert_cmpint(umount2(place, MNT_DETACH), ==, 0);
			close(movies);
			g_print("a lease and a recycled file on another filesystem: refused\n");
		}
		g_assert_cmpint(umount2(inner, MNT_DETACH), ==, 0);
	}
	fixture_teardown(&fx, NULL);
}

/* Spec (storage-volumes): the same with the disk a filesystem of its own,
 * unmounted lazily under the guard (its mount point, with a marker, left at
 * the path) or with another filesystem mounted over it. */
static void
test_replaced_mounts(void)
{
	if (g_test_subprocess()) {
		enter_namespace();
		mounted_body();
		return;
	}
	if (!namespaces_available()) {
		g_test_skip("unprivileged user and mount namespaces are not available here");
		return;
	}
	if (g_getenv("AXIS_TEST_DATABASE_URL") == NULL && g_strcmp0(g_getenv("AXIS_SKIP_DB_TESTS"), "1") == 0) {
		g_test_skip("AXIS_SKIP_DB_TESTS=1");
		return;
	}
	g_test_trap_subprocess(NULL, 300 * G_USEC_PER_SEC, G_TEST_SUBPROCESS_INHERIT_STDERR);
	g_test_trap_assert_passed();
	/* Every case ran in the child. */
	g_test_trap_assert_stdout("*refused: 23 operations, four ways each*");
	g_test_trap_assert_stdout("*a move onto another filesystem: refused*");
	g_test_trap_assert_stdout("*a lease and a recycled file on another filesystem: refused*");
	g_test_trap_assert_stdout("*a filesystem inside a download's folder: nothing removed*");
}

/* The same operations succeed with the volume in place (so the refusals
 * above are the volume's, not the setup's). */
static void
test_in_place(Fixture *fx, gconstpointer data)
{
	static const Op ops[] = {
		OP_MKDIR, OP_RMDIR, OP_LINK_TEMP, OP_COPY_TEMP, OP_PUBLISH, OP_SWAP, OP_SWAP_BACK,
		OP_EXCHANGE_RECYCLED, OP_REMOVE_RECYCLED, OP_SETTLE, OP_ADOPT,
		OP_REMOVE_FOLDER, OP_REMOVE_FILE, OP_MOVE_TEMP, OP_MOVE_BACK, OP_REMOVE_MOVED
	};
	guint i;

	if (fx->t == NULL)
		return;
	for (i = 0; i < G_N_ELEMENTS(ops); i++)
		one_op(fx, ops[i], FALSE, REPLACE_RENAME, FALSE);
}

/* ── A download's leftover folder ───────────────────────────────── */

static AxisVolumeFolderOutcome
remove_folder(
	Fixture     *fx,
	const gchar *name,
	guint64      ino,
	guint       *removed
){
	g_autoptr(AxisVolumeGuard) guard = guard_of(fx);
	g_autoptr(GError) error = NULL;
	AxisVolumeFolderOutcome outcome = AXIS_VOLUME_FOLDER_CHANGED;
	gint downloads = open_dir(guard, "Downloads");

	g_assert_true(axis_volume_write_remove_folder(guard, downloads, name, ino, &outcome, removed, &error));
	g_assert_no_error(error);
	close(downloads);
	return outcome;
}

static void
set_read_only(
	Fixture  *fx,
	gboolean  on
){
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, on ? "true" : "false", &error));
	g_assert_no_error(error);
	while (g_main_context_iteration(NULL, FALSE))
		;
}

/* Spec (storage-volumes): a finished download's leftover folder is removed
 * whole, by its own names only: a file with another name keeps it and its
 * data, a symbolic link is removed as a name and never followed; something
 * that is not that folder, or a tree beyond the bounds, is left whole; and
 * nothing is removed while storage is read-only. */
static void
test_remove_folder(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *job = NULL;
	g_autofree gchar *film = NULL;
	g_autofree gchar *library_name = NULL;
	g_autofree gchar *outside = NULL;
	g_autofree gchar *outside_dir = NULL;
	g_autofree gchar *outside_kept = NULL;
	g_autofree gchar *file_link = NULL;
	g_autofree gchar *folder_link = NULL;
	g_autofree gchar *downloads = NULL;
	g_autofree gchar *deep = NULL;
	g_autofree gchar *deep_digest = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	struct stat st;
	guint removed = 0;
	guint i;

	if (fx->t == NULL)
		return;
	job = g_build_filename(fx->disk, JOB_FOLDER, NULL);
	downloads = g_build_filename(fx->disk, "Downloads", NULL);
	film = g_build_filename(job, "Some.Job.2001.mkv", NULL);
	library_name = g_build_filename(fx->disk, FOLDER, "Some Job (2001).mkv", NULL);
	outside = g_build_filename(fx->t->dir, "not-the-volume.txt", NULL);
	outside_dir = g_build_filename(fx->t->dir, "not-the-volume", NULL);
	outside_kept = g_build_filename(outside_dir, "kept.txt", NULL);
	file_link = g_build_filename(job, "a-link-out", NULL);
	folder_link = g_build_filename(job, "Sample", "a-folder-link-out", NULL);

	/* The film, with a second name in the library; a link out of the volume
	 * to a file, and one to a folder. */
	axis_test_storage_write(film, "the film");
	g_assert_cmpint(link(film, library_name), ==, 0);
	axis_test_storage_write(outside, "not the volume's");
	axis_test_storage_mkdir(outside_dir);
	axis_test_storage_write(outside_kept, "not the volume's either");
	g_assert_cmpint(symlink(outside, file_link), ==, 0);
	g_assert_cmpint(symlink(outside_dir, folder_link), ==, 0);

	/* Not the folder looked at (another inode): left whole. */
	before = axis_test_storage_digest(job);
	g_assert_cmpint(remove_folder(fx, "Some.Job.2001", inode_of(film), &removed), ==, AXIS_VOLUME_FOLDER_CHANGED);
	g_assert_cmpuint(removed, ==, 0);
	after = axis_test_storage_digest(job);
	g_assert_cmpstr(after, ==, before);
	g_clear_pointer(&after, g_free);

	/* Read-only: refused, nothing removed. */
	set_read_only(fx, TRUE);
	{
		g_autoptr(AxisVolumeGuard) guard = NULL;
		g_autoptr(GError) error = NULL;

		guard = axis_volume_guard_acquire(fx->t->storage, fx->volume, AXIS_VOLUME_INTENT_WRITE, &error);
		g_assert_null(guard);
		g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_READ_ONLY);
	}
	set_read_only(fx, FALSE);
	{
		/* A guard taken before storage was made read-only refuses too. */
		g_autoptr(AxisVolumeGuard) guard = guard_of(fx);
		g_autoptr(GError) error = NULL;
		AxisVolumeFolderOutcome outcome;
		gint dir = open_dir(guard, "Downloads");

		set_read_only(fx, TRUE);
		g_assert_false(axis_volume_write_remove_folder(guard, dir, "Some.Job.2001", 0, &outcome, NULL, &error));
		g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_READ_ONLY);
		close(dir);
		set_read_only(fx, FALSE);
	}
	after = axis_test_storage_digest(job);
	g_assert_cmpstr(after, ==, before);

	/* Too deep for a download's folder: nothing removed. */
	deep = g_build_filename(downloads, "Deep.Job", NULL);
	{
		g_autoptr(GString) path = g_string_new(deep);

		for (i = 0; i <= AXIS_VOLUME_FOLDER_DEPTH; i++)
			g_string_append_printf(path, "/d%u", i);
		axis_test_storage_mkdir(path->str);
		g_string_append(path, "/bottom.txt");
		axis_test_storage_write(path->str, "deep");
	}
	deep_digest = axis_test_storage_digest(deep);
	g_assert_cmpint(remove_folder(fx, "Deep.Job", 0, &removed), ==, AXIS_VOLUME_FOLDER_TOO_BIG);
	g_assert_cmpuint(removed, ==, 0);
	{
		g_autofree gchar *again = axis_test_storage_digest(deep);

		g_assert_cmpstr(again, ==, deep_digest);
	}

	/* The folder, whole: its names and nothing else. */
	g_assert_cmpint(remove_folder(fx, "Some.Job.2001", inode_of(job), &removed), ==, AXIS_VOLUME_FOLDER_REMOVED);
	/* The .nfo, the film's name, the link, the sample, the folder link and
	 * the Sample folder. */
	g_assert_cmpuint(removed, ==, 6);
	g_assert_cmpint(lstat(job, &st), ==, -1);
	g_assert_true(g_file_test(downloads, G_FILE_TEST_IS_DIR));
	g_assert_cmpint(lstat(library_name, &st), ==, 0);
	g_assert_cmpuint((guint)st.st_nlink, ==, 1);
	{
		g_autofree gchar *content = axis_test_storage_read(library_name);

		g_assert_cmpstr(content, ==, "the film");
	}
	g_assert_true(g_file_test(outside, G_FILE_TEST_IS_REGULAR));
	g_assert_true(g_file_test(outside_kept, G_FILE_TEST_IS_REGULAR));

	/* Again: nothing is there. */
	g_assert_cmpint(remove_folder(fx, "Some.Job.2001", 0, &removed), ==, AXIS_VOLUME_FOLDER_GONE);

	/* A link to a folder at its name, then a file: not a folder, left. */
	g_assert_cmpint(symlink(outside_dir, job), ==, 0);
	g_assert_cmpint(remove_folder(fx, "Some.Job.2001", 0, &removed), ==, AXIS_VOLUME_FOLDER_NOT_FOLDER);
	g_assert_cmpint(lstat(job, &st), ==, 0);
	g_assert_true(S_ISLNK(st.st_mode));
	g_assert_true(g_file_test(outside_kept, G_FILE_TEST_IS_REGULAR));
	g_assert_cmpint(unlink(job), ==, 0);
	axis_test_storage_write(job, "a file, not a folder");
	g_assert_cmpint(remove_folder(fx, "Some.Job.2001", 0, &removed), ==, AXIS_VOLUME_FOLDER_NOT_FOLDER);
	g_assert_true(g_file_test(job, G_FILE_TEST_IS_REGULAR));

	/* A name that is not one folder's name is refused. */
	{
		g_autoptr(AxisVolumeGuard) guard = guard_of(fx);
		g_autoptr(GError) error = NULL;
		AxisVolumeFolderOutcome outcome;
		gint dir = open_dir(guard, "Downloads");

		g_assert_false(axis_volume_write_remove_folder(guard, dir, "..", 0, &outcome, NULL, &error));
		g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID);
		g_clear_error(&error);
		g_assert_false(axis_volume_write_remove_folder(guard, dir, "Deep.Job/d0", 0, &outcome, NULL, &error));
		g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID);
		close(dir);
	}
	g_assert_true(g_file_test(deep, G_FILE_TEST_IS_DIR));
}

/* The judge of the survey below: everything goes but "Kept.song". */
static gboolean
survey_judge(
	const gchar       *path,
	const gchar       *name,
	const struct stat *st,
	gpointer           data
){
	(void)st;
	g_string_append_printf(data, "%s;", path);
	return strcmp(name, "Kept.song") != 0;
}

/* Spec (storage-volumes): the removal of a folder name by name.  Only what the
 * survey saw goes, each name while it is the same file; what came after, and
 * the folder it is in, stays; what the judge refuses, a link, or more folders
 * than are held open refuse the whole folder; and nothing is removed once
 * storage is read-only. */
static void
test_remove_surveyed(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autoptr(AxisVolumeSurvey) survey = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(GString) asked = g_string_new(NULL);
	g_autofree gchar *job = NULL;
	g_autofree gchar *below = NULL;
	g_autofree gchar *first = NULL;
	g_autofree gchar *second = NULL;
	g_autofree gchar *kept = NULL;
	g_autofree gchar *late = NULL;
	g_autofree gchar *where = NULL;
	AxisVolumeSurveyOutcome found;
	AxisVolumeFolderOutcome outcome;
	guint removed = 0;
	guint64 ino;
	guint i;
	gint dir;

	(void)data;
	if (fx->t == NULL)
		return;
	job = g_build_filename(fx->disk, "Downloads", "Some.Album", NULL);
	below = g_build_filename(job, "Scans", NULL);
	first = g_build_filename(job, "a.jpg", NULL);
	second = g_build_filename(below, "b.jpg", NULL);
	kept = g_build_filename(below, "Kept.song", NULL);
	late = g_build_filename(below, "late.jpg", NULL);
	axis_test_storage_mkdir(below);
	axis_test_storage_write(first, "one");
	axis_test_storage_write(second, "two");
	ino = inode_of(job);
	guard = guard_of(fx);
	dir = open_dir(guard, "Downloads");

	/* A file the judge refuses; a link, whatever it says. */
	axis_test_storage_write(kept, "a song");
	survey = axis_volume_write_survey_folder(guard, dir, "Some.Album", ino, survey_judge, asked, &found, &error);
	g_assert_no_error(error);
	g_assert_null(survey);
	g_assert_cmpint(found, ==, AXIS_VOLUME_SURVEY_REFUSED);
	g_assert_cmpstr(asked->str, ==, "Scans/Kept.song;");
	g_assert_cmpint(unlink(kept), ==, 0);
	g_assert_cmpint(symlink("a.jpg", late), ==, 0);
	survey = axis_volume_write_survey_folder(guard, dir, "Some.Album", ino, survey_judge, asked, &found, &error);
	g_assert_no_error(error);
	g_assert_null(survey);
	g_assert_cmpint(found, ==, AXIS_VOLUME_SURVEY_REFUSED);
	g_assert_cmpint(unlink(late), ==, 0);

	/* Another folder than the one looked at. */
	g_assert_null(axis_volume_write_survey_folder(guard, dir, "Some.Album", ino + 1, survey_judge, asked, &found, &error));
	g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED);
	g_clear_error(&error);

	/* Storage made read-only between the halves: nothing goes. */
	survey = axis_volume_write_survey_folder(guard, dir, "Some.Album", ino, survey_judge, asked, &found, &error);
	g_assert_no_error(error);
	g_assert_nonnull(survey);
	set_read_only(fx, TRUE);
	g_assert_false(axis_volume_write_remove_surveyed(guard, survey, &outcome, &removed, &where, &error));
	g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_READ_ONLY);
	g_clear_error(&error);
	g_assert_cmpuint(removed, ==, 0);
	g_assert_true(g_file_test(first, G_FILE_TEST_IS_REGULAR));
	set_read_only(fx, FALSE);
	close(dir);
	g_clear_pointer(&survey, axis_volume_survey_free);
	g_clear_pointer(&guard, axis_volume_guard_release);
	guard = guard_of(fx);
	dir = open_dir(guard, "Downloads");

	/* A file that came after the survey stays, and so do its folders. */
	survey = axis_volume_write_survey_folder(guard, dir, "Some.Album", ino, survey_judge, asked, &found, &error);
	g_assert_no_error(error);
	axis_test_storage_write(late, "late");
	g_assert_true(axis_volume_write_remove_surveyed(guard, survey, &outcome, &removed, &where, &error));
	g_assert_no_error(error);
	g_assert_cmpint(outcome, ==, AXIS_VOLUME_FOLDER_NOT_EMPTY);
	g_assert_cmpuint(removed, ==, 2);
	g_assert_cmpstr(where, ==, "Scans/late.jpg");
	g_assert_true(g_file_test(late, G_FILE_TEST_IS_REGULAR));
	g_clear_pointer(&where, g_free);
	g_clear_pointer(&survey, axis_volume_survey_free);

	/* The same name and file, written to since: left. */
	survey = axis_volume_write_survey_folder(guard, dir, "Some.Album", ino, survey_judge, asked, &found, &error);
	g_assert_no_error(error);
	g_assert_cmpint(truncate(late, 100), ==, 0);
	g_assert_true(axis_volume_write_remove_surveyed(guard, survey, &outcome, &removed, &where, &error));
	g_assert_no_error(error);
	g_assert_cmpint(outcome, ==, AXIS_VOLUME_FOLDER_CHANGED);
	g_assert_cmpstr(where, ==, "Scans/late.jpg");
	g_assert_true(g_file_test(late, G_FILE_TEST_IS_REGULAR));
	g_clear_pointer(&where, g_free);
	g_clear_pointer(&survey, axis_volume_survey_free);

	/* A folder in it swapped for another, empty one: left, and so is what is
	 * in the one that was moved away. */
	survey = axis_volume_write_survey_folder(guard, dir, "Some.Album", ino, survey_judge, asked, &found, &error);
	g_assert_no_error(error);
	{
		g_autofree gchar *aside = g_build_filename(fx->disk, "Downloads", "aside", NULL);

		g_assert_cmpint(g_rename(below, aside), ==, 0);
		axis_test_storage_mkdir(below);
		g_assert_true(axis_volume_write_remove_surveyed(guard, survey, &outcome, &removed, &where, &error));
		g_assert_no_error(error);
		g_assert_cmpint(outcome, ==, AXIS_VOLUME_FOLDER_CHANGED);
		g_assert_cmpstr(where, ==, "Scans");
		g_assert_true(g_file_test(below, G_FILE_TEST_IS_DIR));
		g_assert_cmpuint(removed, ==, 0);
		g_free(late);
		late = g_build_filename(aside, "late.jpg", NULL);
		g_assert_true(g_file_test(late, G_FILE_TEST_IS_REGULAR));
	}
	g_clear_pointer(&where, g_free);
	g_clear_pointer(&survey, axis_volume_survey_free);

	/* The folder itself moved away: the same. */
	axis_test_storage_write(second, "two");
	survey = axis_volume_write_survey_folder(guard, dir, "Some.Album", ino, survey_judge, asked, &found, &error);
	g_assert_no_error(error);
	{
		g_autofree gchar *rescued = g_build_filename(fx->disk, "Downloads", "rescued", NULL);

		g_assert_cmpint(g_rename(job, rescued), ==, 0);
		g_assert_true(axis_volume_write_remove_surveyed(guard, survey, &outcome, &removed, &where, &error));
		g_assert_no_error(error);
		g_assert_cmpint(outcome, ==, AXIS_VOLUME_FOLDER_CHANGED);
		g_assert_cmpuint(removed, ==, 0);
		g_assert_cmpstr(where, ==, "");
		g_assert_cmpint(g_rename(rescued, job), ==, 0);
		g_assert_true(g_file_test(second, G_FILE_TEST_IS_REGULAR));
	}
	g_clear_pointer(&where, g_free);
	g_clear_pointer(&survey, axis_volume_survey_free);

	/* All of it. */
	axis_test_storage_write(second, "two");
	survey = axis_volume_write_survey_folder(guard, dir, "Some.Album", ino, survey_judge, asked, &found, &error);
	g_assert_no_error(error);
	g_assert_true(axis_volume_write_remove_surveyed(guard, survey, &outcome, &removed, &where, &error));
	g_assert_no_error(error);
	g_assert_cmpint(outcome, ==, AXIS_VOLUME_FOLDER_REMOVED);
	g_assert_cmpuint(removed, ==, 2);
	g_assert_null(where);
	g_assert_false(g_file_test(job, G_FILE_TEST_EXISTS));
	g_clear_pointer(&survey, axis_volume_survey_free);

	/* More folders than a survey holds open. */
	for (i = 0; i < AXIS_VOLUME_SURVEY_FOLDERS; i++) {
		g_autofree gchar *one = g_strdup_printf("%s/%03u", job, i);

		axis_test_storage_mkdir(one);
	}
	survey = axis_volume_write_survey_folder(guard, dir, "Some.Album", inode_of(job), survey_judge, asked, &found, &error);
	g_assert_no_error(error);
	g_assert_null(survey);
	g_assert_cmpint(found, ==, AXIS_VOLUME_SURVEY_TOO_BIG);
	close(dir);
}

static AxisVolumeFolderOutcome
remove_empty_folder(
	Fixture     *fx,
	const gchar *name,
	guint64      ino
){
	g_autoptr(AxisVolumeGuard) guard = guard_of(fx);
	g_autoptr(GError) error = NULL;
	AxisVolumeFolderOutcome outcome = AXIS_VOLUME_FOLDER_REMOVED;
	gint downloads = open_dir(guard, "Downloads");

	g_assert_true(axis_volume_write_remove_empty_folder(guard, downloads, name, ino, &outcome, &error));
	g_assert_no_error(error);
	close(downloads);
	return outcome;
}

/* Spec (storage-volumes): an empty folder is removed by one rmdir of its own
 * name: a folder that holds anything, even only an empty folder, is left
 * whole; something that is not the folder looked at, a link at its name, or a
 * file, is left; and nothing is removed while storage is read-only. */
static void
test_remove_empty_folder(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *downloads = NULL;
	g_autofree gchar *empty = NULL;
	g_autofree gchar *holder = NULL;
	g_autofree gchar *inner = NULL;
	g_autofree gchar *with_file = NULL;
	g_autofree gchar *kept = NULL;
	g_autofree gchar *outside_dir = NULL;
	struct stat st;

	if (fx->t == NULL)
		return;
	downloads = g_build_filename(fx->disk, "Downloads", NULL);
	empty = g_build_filename(downloads, "Empty.Job.2006", NULL);
	holder = g_build_filename(downloads, "Holder.Job.2007", NULL);
	inner = g_build_filename(holder, "Sample", NULL);
	with_file = g_build_filename(downloads, "File.Job.2008", NULL);
	kept = g_build_filename(with_file, "kept.nfo", NULL);
	outside_dir = g_build_filename(fx->t->dir, "not-the-volume-empty", NULL);
	axis_test_storage_mkdir(empty);
	axis_test_storage_mkdir(inner);
	axis_test_storage_mkdir(with_file);
	axis_test_storage_write(kept, "kept");
	axis_test_storage_mkdir(outside_dir);

	/* Not the folder looked at (another inode): left. */
	g_assert_cmpint(remove_empty_folder(fx, "Empty.Job.2006", inode_of(holder)), ==, AXIS_VOLUME_FOLDER_CHANGED);
	g_assert_true(g_file_test(empty, G_FILE_TEST_IS_DIR));

	/* Read-only, with a guard taken before: refused, nothing removed. */
	{
		g_autoptr(AxisVolumeGuard) guard = guard_of(fx);
		g_autoptr(GError) error = NULL;
		AxisVolumeFolderOutcome outcome;
		gint dir = open_dir(guard, "Downloads");

		set_read_only(fx, TRUE);
		g_assert_false(axis_volume_write_remove_empty_folder(guard, dir, "Empty.Job.2006", inode_of(empty), &outcome,
			&error));
		g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_READ_ONLY);
		close(dir);
		set_read_only(fx, FALSE);
	}
	g_assert_true(g_file_test(empty, G_FILE_TEST_IS_DIR));

	/* Holding a file, or only an empty folder: not empty, left whole. */
	g_assert_cmpint(remove_empty_folder(fx, "File.Job.2008", inode_of(with_file)), ==, AXIS_VOLUME_FOLDER_NOT_EMPTY);
	g_assert_true(g_file_test(kept, G_FILE_TEST_IS_REGULAR));
	g_assert_cmpint(remove_empty_folder(fx, "Holder.Job.2007", inode_of(holder)), ==, AXIS_VOLUME_FOLDER_NOT_EMPTY);
	g_assert_true(g_file_test(inner, G_FILE_TEST_IS_DIR));

	/* The empty folder: removed; then gone. */
	g_assert_cmpint(remove_empty_folder(fx, "Empty.Job.2006", inode_of(empty)), ==, AXIS_VOLUME_FOLDER_REMOVED);
	g_assert_cmpint(lstat(empty, &st), ==, -1);
	g_assert_true(g_file_test(downloads, G_FILE_TEST_IS_DIR));
	g_assert_cmpint(remove_empty_folder(fx, "Empty.Job.2006", inode_of(holder)), ==, AXIS_VOLUME_FOLDER_GONE);

	/* A link to an empty folder at its name, then a file: not a folder, left. */
	g_assert_cmpint(symlink(outside_dir, empty), ==, 0);
	g_assert_cmpint(remove_empty_folder(fx, "Empty.Job.2006", inode_of(outside_dir)), ==,
		AXIS_VOLUME_FOLDER_NOT_FOLDER);
	g_assert_cmpint(lstat(empty, &st), ==, 0);
	g_assert_true(S_ISLNK(st.st_mode));
	g_assert_true(g_file_test(outside_dir, G_FILE_TEST_IS_DIR));
	g_assert_cmpint(unlink(empty), ==, 0);
	axis_test_storage_write(empty, "a file, not a folder");
	g_assert_cmpint(remove_empty_folder(fx, "Empty.Job.2006", inode_of(empty)), ==, AXIS_VOLUME_FOLDER_NOT_FOLDER);
	g_assert_true(g_file_test(empty, G_FILE_TEST_IS_REGULAR));

	/* A name that is not one folder's name, or a folder not looked at, is
	 * refused. */
	{
		g_autoptr(AxisVolumeGuard) guard = guard_of(fx);
		g_autoptr(GError) error = NULL;
		AxisVolumeFolderOutcome outcome;
		gint dir = open_dir(guard, "Downloads");

		g_assert_false(axis_volume_write_remove_empty_folder(guard, dir, "Holder.Job.2007", 0, &outcome, &error));
		g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID);
		g_clear_error(&error);
		g_assert_false(axis_volume_write_remove_empty_folder(guard, dir, "..", 0, &outcome, &error));
		g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID);
		g_clear_error(&error);
		g_assert_false(axis_volume_write_remove_empty_folder(guard, dir, "Holder.Job.2007/Sample", 0, &outcome,
			&error));
		g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID);
		close(dir);
	}
	g_assert_true(g_file_test(inner, G_FILE_TEST_IS_DIR));
}

static AxisVolumeRecycledOutcome
remove_file(
	Fixture     *fx,
	const gchar *name,
	guint64      ino
){
	g_autoptr(AxisVolumeGuard) guard = guard_of(fx);
	g_autoptr(GError) error = NULL;
	AxisVolumeRecycledOutcome outcome = AXIS_VOLUME_RECYCLED_REMOVED;
	gint downloads = open_dir(guard, "Downloads");

	g_assert_true(axis_volume_write_remove_file(guard, downloads, name, ino, &outcome, &error));
	g_assert_no_error(error);
	close(downloads);
	return outcome;
}

/* Spec (storage-volumes): a job's one file put straight into the downloads
 * folder is removed by its name and inode only: another inode, a link at the
 * name, are left; a hardlinked file keeps its other name; nothing while
 * storage is read-only. */
static void
test_remove_file(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *loose = NULL;
	g_autofree gchar *library_name = NULL;
	g_autofree gchar *outside = NULL;
	struct stat st;
	guint64 ino;

	if (fx->t == NULL)
		return;
	loose = g_build_filename(fx->disk, "Downloads", LOOSE_FILE, NULL);
	library_name = g_build_filename(fx->disk, FOLDER, "Loose Job (2002).mkv", NULL);
	outside = g_build_filename(fx->t->dir, "not-the-volume.mkv", NULL);
	g_assert_cmpint(link(loose, library_name), ==, 0);
	ino = inode_of(loose);

	/* Another inode than the one recorded: left. */
	g_assert_cmpint(remove_file(fx, LOOSE_FILE, inode_of(library_name) + 1), ==, AXIS_VOLUME_RECYCLED_CHANGED);
	g_assert_true(g_file_test(loose, G_FILE_TEST_IS_REGULAR));

	/* Read-only: refused. */
	{
		g_autoptr(AxisVolumeGuard) guard = guard_of(fx);
		g_autoptr(GError) error = NULL;
		AxisVolumeRecycledOutcome outcome;
		gint dir = open_dir(guard, "Downloads");

		set_read_only(fx, TRUE);
		g_assert_false(axis_volume_write_remove_file(guard, dir, LOOSE_FILE, ino, &outcome, &error));
		g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_READ_ONLY);
		close(dir);
		set_read_only(fx, FALSE);
	}
	g_assert_true(g_file_test(loose, G_FILE_TEST_IS_REGULAR));

	/* Its name goes; the library's name keeps the file. */
	g_assert_cmpint(remove_file(fx, LOOSE_FILE, ino), ==, AXIS_VOLUME_RECYCLED_REMOVED);
	g_assert_cmpint(lstat(loose, &st), ==, -1);
	g_assert_cmpint(lstat(library_name, &st), ==, 0);
	g_assert_cmpuint((guint)st.st_nlink, ==, 1);
	g_assert_cmpint(remove_file(fx, LOOSE_FILE, ino), ==, AXIS_VOLUME_RECYCLED_GONE);

	/* A link at its name is left, and what it points to too. */
	axis_test_storage_write(outside, "not the volume's");
	g_assert_cmpint(symlink(outside, loose), ==, 0);
	g_assert_cmpint(remove_file(fx, LOOSE_FILE, inode_of(loose)), ==, AXIS_VOLUME_RECYCLED_CHANGED);
	g_assert_cmpint(lstat(loose, &st), ==, 0);
	g_assert_true(S_ISLNK(st.st_mode));
	g_assert_true(g_file_test(outside, G_FILE_TEST_IS_REGULAR));

	/* A name that is not one component. */
	{
		g_autoptr(AxisVolumeGuard) guard = guard_of(fx);
		g_autoptr(GError) error = NULL;
		AxisVolumeRecycledOutcome outcome;
		gint dir = open_dir(guard, "Downloads");

		g_assert_false(axis_volume_write_remove_file(guard, dir, "../" LOOSE_FILE, ino, &outcome, &error));
		g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID);
		close(dir);
	}
}

/* ── Moving a download's file ───────────────────────────────────── */

static gboolean
move_temp(
	Fixture      *fx,
	const gchar  *name,
	guint64       ino,
	const gchar  *temp,
	GError      **error
){
	g_autoptr(AxisVolumeGuard) guard = guard_of(fx);
	gint downloads = open_dir(guard, "Downloads");
	gint folder = open_dir(guard, FOLDER);
	gboolean ok = axis_volume_write_move_temp(guard, downloads, name, ino, folder, temp, error);

	close(downloads);
	close(folder);
	return ok;
}

static gboolean
move_back(
	Fixture      *fx,
	const gchar  *temp,
	guint64       ino,
	const gchar  *name,
	GError      **error
){
	g_autoptr(AxisVolumeGuard) guard = guard_of(fx);
	gint downloads = open_dir(guard, "Downloads");
	gint folder = open_dir(guard, FOLDER);
	gboolean ok = axis_volume_write_move_back(guard, folder, temp, ino, downloads, name, error);

	close(downloads);
	close(folder);
	return ok;
}

/* Spec (storage-volumes): a download's file is moved into the library by one
 * rename that never replaces a name, keeping its inode, data, mode and time,
 * and back again; another inode, a link, a taken name, a name that is not
 * allowed and read-only storage are refused with nothing moved. */
static void
test_move_temp(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *source = NULL;
	g_autofree gchar *temp = NULL;
	g_autofree gchar *outside = NULL;
	struct stat before;
	struct stat after;
	guint64 ino;

	if (fx->t == NULL)
		return;
	source = g_build_filename(fx->disk, "Downloads", MOVE_FILE, NULL);
	temp = g_build_filename(fx->disk, FOLDER, AXIS_VOLUME_TEMP_PREFIX "20", NULL);
	outside = g_build_filename(fx->t->dir, "not-the-volume.mkv", NULL);
	g_assert_cmpint(lstat(source, &before), ==, 0);
	ino = (guint64)before.st_ino;

	/* Another inode than the one checked: refused, nothing moved. */
	g_assert_false(move_temp(fx, MOVE_FILE, ino + 1, AXIS_VOLUME_TEMP_PREFIX "20", &error));
	g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED);
	g_clear_error(&error);
	g_assert_true(g_file_test(source, G_FILE_TEST_IS_REGULAR));
	g_assert_false(g_file_test(temp, G_FILE_TEST_EXISTS));

	/* A temporary name that is taken: never replaced. */
	g_assert_false(move_temp(fx, MOVE_FILE, ino, OTHER_FILE, &error));
	g_assert_error(error, G_IO_ERROR, G_IO_ERROR_EXISTS);
	g_clear_error(&error);
	g_assert_true(g_file_test(source, G_FILE_TEST_IS_REGULAR));
	{
		g_autofree gchar *other = g_build_filename(fx->disk, FOLDER, OTHER_FILE, NULL);
		g_autofree gchar *content = axis_test_storage_read(other);

		g_assert_cmpstr(content, ==, "another file");
	}

	/* Names that are not allowed: a final name as the destination, a
	 * temporary name as the download's, a path. */
	g_assert_false(move_temp(fx, MOVE_FILE, ino, "Movie (2001) moved.mkv", &error));
	g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID);
	g_clear_error(&error);
	g_assert_false(move_temp(fx, "../" MOVE_FILE, ino, AXIS_VOLUME_TEMP_PREFIX "20", &error));
	g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID);
	g_clear_error(&error);

	/* Read-only storage: refused. */
	{
		g_autoptr(AxisVolumeGuard) guard = guard_of(fx);
		gint downloads = open_dir(guard, "Downloads");
		gint folder = open_dir(guard, FOLDER);

		set_read_only(fx, TRUE);
		g_assert_false(axis_volume_write_move_temp(guard, downloads, MOVE_FILE, ino, folder,
			AXIS_VOLUME_TEMP_PREFIX "20", &error));
		g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_READ_ONLY);
		g_clear_error(&error);
		set_read_only(fx, FALSE);
		close(downloads);
		close(folder);
	}
	g_assert_true(g_file_test(source, G_FILE_TEST_IS_REGULAR));

	/* Moved: the same inode under the temporary name, one name only, its
	 * contents, mode and time as they were. */
	g_assert_true(move_temp(fx, MOVE_FILE, ino, AXIS_VOLUME_TEMP_PREFIX "20", &error));
	g_assert_no_error(error);
	g_assert_false(g_file_test(source, G_FILE_TEST_EXISTS));
	g_assert_cmpint(lstat(temp, &after), ==, 0);
	g_assert_cmpuint((guint64)after.st_ino, ==, ino);
	g_assert_cmpuint((guint)after.st_nlink, ==, 1);
	g_assert_cmpuint(after.st_mode, ==, before.st_mode);
	g_assert_cmpint((gint64)after.st_mtime, ==, (gint64)before.st_mtime);
	{
		g_autofree gchar *content = axis_test_storage_read(temp);

		g_assert_cmpstr(content, ==, "a download to move");
	}

	/* Back to its download name; not over a name that was taken meanwhile. */
	axis_test_storage_write(source, "a new download of that name");
	g_assert_false(move_back(fx, AXIS_VOLUME_TEMP_PREFIX "20", ino, MOVE_FILE, &error));
	g_assert_error(error, G_IO_ERROR, G_IO_ERROR_EXISTS);
	g_clear_error(&error);
	g_assert_cmpuint(inode_of(temp), ==, ino);
	{
		g_autofree gchar *content = axis_test_storage_read(source);

		g_assert_cmpstr(content, ==, "a new download of that name");
	}
	g_assert_cmpint(unlink(source), ==, 0);
	/* Only a temporary name is moved back. */
	g_assert_false(move_back(fx, MOVIE, inode_of(temp), MOVE_FILE, &error));
	g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID);
	g_clear_error(&error);
	g_assert_true(move_back(fx, AXIS_VOLUME_TEMP_PREFIX "20", ino, MOVE_FILE, &error));
	g_assert_no_error(error);
	g_assert_false(g_file_test(temp, G_FILE_TEST_EXISTS));
	g_assert_cmpuint(inode_of(source), ==, ino);

	/* A link at the download's name is never moved (nor followed). */
	g_assert_cmpint(unlink(source), ==, 0);
	axis_test_storage_write(outside, "not the volume's");
	g_assert_cmpint(symlink(outside, source), ==, 0);
	g_assert_false(move_temp(fx, MOVE_FILE, inode_of(source), AXIS_VOLUME_TEMP_PREFIX "20", &error));
	g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED);
	g_clear_error(&error);
	g_assert_false(g_file_test(temp, G_FILE_TEST_EXISTS));
	g_assert_cmpint(lstat(source, &after), ==, 0);
	g_assert_true(S_ISLNK(after.st_mode));
	g_assert_true(g_file_test(outside, G_FILE_TEST_IS_REGULAR));
}

static AxisVolumeRecycledOutcome
remove_moved(
	Fixture     *fx,
	const gchar *name,
	guint64      ino,
	guint64      size,
	gint64       mtime_ns,
	gint64       ctime_ns
){
	g_autoptr(AxisVolumeGuard) guard = guard_of(fx);
	g_autoptr(GError) error = NULL;
	AxisVolumeRecycledOutcome outcome = AXIS_VOLUME_RECYCLED_REMOVED;
	gint downloads = open_dir(guard, "Downloads");

	g_assert_true(axis_volume_write_remove_moved(guard, downloads, name, ino, size, mtime_ns, ctime_ns, &outcome,
		&error));
	g_assert_no_error(error);
	close(downloads);
	return outcome;
}

/* Spec (storage-volumes): after a move across volumes the download's file
 * goes only while it is the very file copied (inode, size and times, on the
 * opened file); another one, one touched since (a write, a chmod), a link at
 * its name, read-only storage: left. */
static void
test_remove_moved(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *copied = NULL;
	struct stat st;
	guint64 ino;
	guint64 size = strlen(COPIED_TEXT);
	gint64 mtime;
	gint64 ctime;

	if (fx->t == NULL)
		return;
	copied = g_build_filename(fx->disk, "Downloads", COPIED_FILE, NULL);
	g_assert_cmpint(lstat(copied, &st), ==, 0);
	ino = (guint64)st.st_ino;
	mtime = mtime_of(&st);
	ctime = ctime_of(&st);

	/* Another size, inode, or time: left. */
	g_assert_cmpint(remove_moved(fx, COPIED_FILE, ino, size + 1, mtime, ctime), ==, AXIS_VOLUME_RECYCLED_CHANGED);
	g_assert_cmpint(remove_moved(fx, COPIED_FILE, ino + 1, size, mtime, ctime), ==, AXIS_VOLUME_RECYCLED_CHANGED);
	g_assert_cmpint(remove_moved(fx, COPIED_FILE, ino, size, mtime + 1, ctime), ==, AXIS_VOLUME_RECYCLED_CHANGED);
	g_assert_cmpint(remove_moved(fx, COPIED_FILE, ino, size, mtime, ctime + 1), ==, AXIS_VOLUME_RECYCLED_CHANGED);
	g_assert_true(g_file_test(copied, G_FILE_TEST_IS_REGULAR));
	/* No inode or time known, a temporary name: refused. */
	{
		g_autoptr(AxisVolumeGuard) guard = guard_of(fx);
		AxisVolumeRecycledOutcome outcome;
		gint downloads = open_dir(guard, "Downloads");

		g_assert_false(axis_volume_write_remove_moved(guard, downloads, COPIED_FILE, 0, size, mtime, ctime, &outcome,
			&error));
		g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID);
		g_clear_error(&error);
		g_assert_false(axis_volume_write_remove_moved(guard, downloads, COPIED_FILE, ino, size, 0, 0, &outcome,
			&error));
		g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID);
		g_clear_error(&error);
		g_assert_false(axis_volume_write_remove_moved(guard, downloads, AXIS_VOLUME_TEMP_PREFIX "3", ino, size, mtime,
			ctime, &outcome, &error));
		g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID);
		g_clear_error(&error);
		set_read_only(fx, TRUE);
		g_assert_false(axis_volume_write_remove_moved(guard, downloads, COPIED_FILE, ino, size, mtime, ctime, &outcome,
			&error));
		g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_READ_ONLY);
		g_clear_error(&error);
		set_read_only(fx, FALSE);
		close(downloads);
	}
	g_assert_true(g_file_test(copied, G_FILE_TEST_IS_REGULAR));

	/* The same inode and size, but touched since: a chmod changes its change
	 * time, so it is not the file copied as it was. */
	g_assert_cmpint(chmod(copied, 0600), ==, 0);
	g_assert_cmpint(remove_moved(fx, COPIED_FILE, ino, size, mtime, ctime), ==, AXIS_VOLUME_RECYCLED_CHANGED);
	g_assert_true(g_file_test(copied, G_FILE_TEST_IS_REGULAR));
	g_assert_cmpint(lstat(copied, &st), ==, 0);
	ctime = ctime_of(&st);

	/* The very file, untouched: removed; then gone. */
	g_assert_cmpint(remove_moved(fx, COPIED_FILE, ino, size, mtime, ctime), ==, AXIS_VOLUME_RECYCLED_REMOVED);
	g_assert_cmpint(lstat(copied, &st), ==, -1);
	g_assert_cmpint(remove_moved(fx, COPIED_FILE, ino, size, mtime, ctime), ==, AXIS_VOLUME_RECYCLED_GONE);

	/* A link at its name: left, and what it points to. */
	g_assert_cmpint(symlink(fx->source, copied), ==, 0);
	g_assert_cmpint(remove_moved(fx, COPIED_FILE, inode_of(copied), size, mtime, ctime), ==,
		AXIS_VOLUME_RECYCLED_CHANGED);
	g_assert_cmpint(lstat(copied, &st), ==, 0);
	g_assert_true(S_ISLNK(st.st_mode));
	g_assert_true(g_file_test(fx->source, G_FILE_TEST_IS_REGULAR));
}

/* The copy's first step, before its first byte is read: the download's
 * file's mode changes (its change time, nothing else). */
static gboolean
chmod_before_read(
	gpointer   data,
	guint64    ino,
	guint64    written,
	GError   **error
){
	const gchar *path = data;

	(void)ino;
	(void)error;
	if (written == 0) {
		/* A tick later than the file's last change, on any kernel. */
		g_usleep(20000);
		g_assert_cmpint(chmod(path, 0600), ==, 0);
	}
	return TRUE;
}

/* The same, and the download's file deleted (by something else). */
static gboolean
unlink_before_read(
	gpointer   data,
	guint64    ino,
	guint64    written,
	GError   **error
){
	const gchar *path = data;

	(void)ino;
	(void)error;
	if (written == 0) {
		g_usleep(20000);
		g_assert_cmpint(g_unlink(path), ==, 0);
	}
	return TRUE;
}

/* The same, and another file renamed over the download's file's name (a
 * tool that writes a new file and renames it into place). */
static gboolean
rename_over_before_read(
	gpointer   data,
	guint64    ino,
	guint64    written,
	GError   **error
){
	const gchar *path = data;
	g_autofree gchar *next = NULL;

	(void)ino;
	(void)error;
	if (written == 0) {
		next = g_strconcat(path, ".new", NULL);
		g_usleep(20000);
		axis_test_storage_write(next, "a download, rewritten");
		g_assert_cmpint(g_rename(next, path), ==, 0);
	}
	return TRUE;
}

/* Storage hunt, H1: the file copied is the same file throughout its read by
 * its inode, size, modification time and change time: a change of its mode
 * while it is read (its change time alone) refuses the copy, and nothing is
 * left under the temporary name.  The file deleted while it is read (its
 * change time moves with its last name), nothing at its name afterwards, is
 * still copied whole, as the import promises; one renamed over (the file
 * read unlinked, another at its name: review of the fixes, item 2) is a
 * change, and so is a deletion where the caller gives no name to look at. */
static void
test_copy_source_changed(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *checksum = NULL;
	g_autofree gchar *temp = NULL;
	g_autofree gchar *deleted = NULL;
	g_autofree gchar *replaced = NULL;
	g_autofree gchar *content = NULL;
	AxisVolumeSourceId copied;
	struct stat before;
	guint64 ino = 0;
	gint folder;
	gint source;
	gint scratch;

	if (fx->t == NULL)
		return;
	temp = g_build_filename(fx->disk, FOLDER, AXIS_VOLUME_TEMP_PREFIX "12", NULL);
	guard = guard_of(fx);
	folder = open_dir(guard, FOLDER);
	scratch = open(fx->t->dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	g_assert_cmpint(scratch, >=, 0);
	source = open(fx->source, O_RDONLY | O_CLOEXEC);
	g_assert_cmpint(source, >=, 0);
	g_assert_false(axis_volume_write_copy_temp(guard, source, -1, NULL, 26, folder, AXIS_VOLUME_TEMP_PREFIX "12",
		chmod_before_read, fx->source, &ino, NULL, &checksum, &error));
	g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED);
	g_assert_nonnull(strstr(error->message, "changed while it was copied"));
	g_assert_null(checksum);
	g_assert_false(g_file_test(temp, G_FILE_TEST_EXISTS));
	close(source);
	g_clear_error(&error);

	/* Renamed over while it is read: refused, the newer file kept. */
	replaced = g_build_filename(fx->t->dir, "replaced.mkv", NULL);
	axis_test_storage_write(replaced, "a download, off the volume");
	source = open(replaced, O_RDONLY | O_CLOEXEC);
	g_assert_cmpint(source, >=, 0);
	g_assert_false(axis_volume_write_copy_temp(guard, source, scratch, "replaced.mkv", 26, folder,
		AXIS_VOLUME_TEMP_PREFIX "12", rename_over_before_read, replaced, &ino, &copied, &checksum, &error));
	g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED);
	g_assert_nonnull(strstr(error->message, "changed while it was copied"));
	g_clear_error(&error);
	g_assert_false(g_file_test(temp, G_FILE_TEST_EXISTS));
	content = axis_test_storage_read(replaced);
	g_assert_cmpstr(content, ==, "a download, rewritten");
	close(source);

	/* Deleted while it is read, with no name to look at: refused too. */
	deleted = g_build_filename(fx->t->dir, "deleted.mkv", NULL);
	axis_test_storage_write(deleted, "a download, off the volume");
	source = open(deleted, O_RDONLY | O_CLOEXEC);
	g_assert_cmpint(source, >=, 0);
	g_assert_false(axis_volume_write_copy_temp(guard, source, -1, NULL, 26, folder, AXIS_VOLUME_TEMP_PREFIX "12",
		unlink_before_read, deleted, &ino, &copied, &checksum, &error));
	g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED);
	g_clear_error(&error);
	close(source);

	/* Deleted while it is read, nothing at its name since: copied whole. */
	axis_test_storage_write(deleted, "a download, off the volume");
	source = open(deleted, O_RDONLY | O_CLOEXEC);
	g_assert_cmpint(source, >=, 0);
	g_assert_cmpint(fstat(source, &before), ==, 0);
	g_assert_true(axis_volume_write_copy_temp(guard, source, scratch, "deleted.mkv", 26, folder,
		AXIS_VOLUME_TEMP_PREFIX "12", unlink_before_read, deleted, &ino, &copied, &checksum, &error));
	g_assert_no_error(error);
	g_assert_false(g_file_test(deleted, G_FILE_TEST_EXISTS));
	g_assert_cmpint(copied.ctime_ns, ==, ctime_of(&before));
	g_assert_cmpuint(inode_of(temp), ==, ino);
	close(source);
	close(scratch);
	close(folder);
}

/* A writer of the music's tags, a stand-in: "TAGGED " and the source's
 * bytes, and the checksum of them; with @data "no", it refuses; with "half",
 * it writes half and refuses; with "chmod", it changes the source's mode
 * first; with "flip", a byte of the written file changes after its checksum
 * was taken, before its fstat(), as a fault of the memory or the disk would
 * (no time, no size changed that it could see); with "nosum", it gives no
 * checksum. */
static gboolean
tag_writer(
	gpointer      data,
	gint          source,
	gint          out,
	struct stat  *proven,
	gchar       **proven_sum,
	gchar       **why
){
	const gchar *how = data;
	gchar buffer[64];
	g_autoptr(GChecksum) sum = g_checksum_new(G_CHECKSUM_SHA256);
	gssize n;

	*proven_sum = NULL;
	if (g_strcmp0(how, "no") == 0) {
		*why = g_strdup("the audio is not the download's");
		return FALSE;
	}
	/* A writer that says yes to an empty file. */
	if (g_strcmp0(how, "empty") == 0) {
		g_assert_cmpint(fstat(out, proven), ==, 0);
		*proven_sum = g_strdup(g_checksum_get_string(sum));
		return TRUE;
	}
	if (g_strcmp0(how, "chmod") == 0)
		g_assert_cmpint(fchmod(source, 0600), ==, 0);
	n = read(source, buffer, sizeof(buffer));
	g_assert_cmpint(n, >, 0);
	if (g_strcmp0(how, "half") == 0) {
		g_assert_cmpint(write(out, buffer, (gsize)n / 2), ==, n / 2);
		*why = g_strdup("it was stopped");
		return FALSE;
	}
	g_assert_cmpint(write(out, "TAGGED ", 7), ==, 7);
	g_assert_cmpint(write(out, buffer, (gsize)n), ==, n);
	g_checksum_update(sum, (const guchar *)"TAGGED ", 7);
	g_checksum_update(sum, (const guchar *)buffer, n);
	if (g_strcmp0(how, "flip") == 0)
		g_assert_cmpint(pwrite(out, "t", 1, 0), ==, 1);
	g_assert_cmpint(fstat(out, proven), ==, 0);
	if (g_strcmp0(how, "nosum") != 0)
		*proven_sum = g_strdup(g_checksum_get_string(sum));
	/* One whose file is cut after it was proven (as a proof's program
	 * given a writable descriptor could). */
	if (g_strcmp0(how, "after") == 0) {
		g_usleep(20 * 1000);
		g_assert_cmpint(ftruncate(out, 3), ==, 0);
	}
	return TRUE;
}

/* A step that, once the written file is flushed, before it is read back,
 * adds to it by its name. */
static gboolean
grow_before_read_back(
	gpointer   data,
	guint64    ino,
	guint64    written,
	GError   **error
){
	(void)ino;
	(void)error;
	if (written > 0) {
		FILE *f = fopen(data, "a");

		g_assert_nonnull(f);
		g_assert_cmpint(fputs(" MORE", f), >=, 0);
		g_assert_cmpint(fclose(f), ==, 0);
	}
	return TRUE;
}

/* A step that then puts another file of the same bytes at its name. */
static gboolean
replace_before_read_back(
	gpointer   data,
	guint64    ino,
	guint64    written,
	GError   **error
){
	(void)ino;
	(void)error;
	if (written > 0) {
		g_autofree gchar *other = g_strconcat(data, ".other", NULL);
		g_autofree gchar *text = axis_test_storage_read(data);

		axis_test_storage_write(other, text);
		g_assert_cmpint(g_rename(other, data), ==, 0);
	}
	return TRUE;
}

/*
 * The music's tags (add-music-module 3.4): a file written anew from the
 * download's under a temporary name, read back and its checksum taken, the
 * download's file untouched; a writer that refuses, or writes part and
 * refuses, leaves no temporary file and says why without an error; a
 * download's file changed meanwhile is refused as a copy's is.
 */
static void
test_written_temp(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *checksum = NULL;
	g_autofree gchar *refused = NULL;
	g_autofree gchar *temp = NULL;
	g_autofree gchar *content = NULL;
	g_autofree gchar *source_text = NULL;
	g_autofree gchar *expected = NULL;
	g_autofree gchar *sum = NULL;
	AxisVolumeSourceId copied;
	guint64 ino = 0;
	guint64 written = 0;
	gint folder;
	gint source;

	(void)data;
	if (fx->t == NULL)
		return;
	temp = g_build_filename(fx->disk, FOLDER, AXIS_VOLUME_TEMP_PREFIX "14", NULL);
	guard = guard_of(fx);
	folder = open_dir(guard, FOLDER);
	source_text = axis_test_storage_read(fx->source);
	source = open(fx->source, O_RDONLY | O_CLOEXEC);
	g_assert_cmpint(source, >=, 0);

	g_assert_false(axis_volume_write_written_temp(guard, source, -1, NULL, 26, folder, AXIS_VOLUME_TEMP_PREFIX "14",
		NULL, NULL, tag_writer, (gpointer)"no", &ino, &written, &copied, &checksum, &refused, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(refused, ==, "the audio is not the download's");
	g_assert_null(checksum);
	g_assert_false(g_file_test(temp, G_FILE_TEST_EXISTS));
	g_clear_pointer(&refused, g_free);

	g_assert_false(axis_volume_write_written_temp(guard, source, -1, NULL, 26, folder, AXIS_VOLUME_TEMP_PREFIX "14",
		NULL, NULL, tag_writer, (gpointer)"half", &ino, &written, &copied, &checksum, &refused, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(refused, ==, "it was stopped");
	g_assert_false(g_file_test(temp, G_FILE_TEST_EXISTS));
	g_clear_pointer(&refused, g_free);

	g_assert_true(axis_volume_write_written_temp(guard, source, -1, NULL, 26, folder, AXIS_VOLUME_TEMP_PREFIX "14",
		NULL, NULL, tag_writer, NULL, &ino, &written, &copied, &checksum, &refused, &error));
	g_assert_no_error(error);
	g_assert_null(refused);
	expected = g_strconcat("TAGGED ", source_text, NULL);
	content = axis_test_storage_read(temp);
	g_assert_cmpstr(content, ==, expected);
	g_assert_cmpuint(written, ==, strlen(expected));
	sum = g_compute_checksum_for_string(G_CHECKSUM_SHA256, expected, -1);
	g_assert_cmpstr(checksum, ==, sum);
	g_assert_cmpuint(inode_of(temp), ==, ino);
	g_clear_pointer(&content, g_free);
	content = axis_test_storage_read(fx->source);
	g_assert_cmpstr(content, ==, source_text);
	g_assert_cmpint(g_unlink(temp), ==, 0);
	g_clear_pointer(&checksum, g_free);

	/* What is read back must be what was proven: not empty, not changed
	 * after the proof, not changed between the flush and the reading
	 * back; each is refused (the song filed as it came), nothing left. */
	g_assert_false(axis_volume_write_written_temp(guard, source, -1, NULL, 26, folder, AXIS_VOLUME_TEMP_PREFIX "14",
		NULL, NULL, tag_writer, (gpointer)"empty", &ino, &written, &copied, &checksum, &refused, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(refused, ==, "the written file is empty");
	g_assert_null(checksum);
	g_assert_false(g_file_test(temp, G_FILE_TEST_EXISTS));
	g_clear_pointer(&refused, g_free);
	g_assert_false(axis_volume_write_written_temp(guard, source, -1, NULL, 26, folder, AXIS_VOLUME_TEMP_PREFIX "14",
		NULL, NULL, tag_writer, (gpointer)"after", &ino, &written, &copied, &checksum, &refused, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(refused, ==, "the written file changed after it was proven");
	g_assert_null(checksum);
	g_assert_false(g_file_test(temp, G_FILE_TEST_EXISTS));
	g_clear_pointer(&refused, g_free);
	g_assert_false(axis_volume_write_written_temp(guard, source, -1, NULL, 26, folder, AXIS_VOLUME_TEMP_PREFIX "14",
		grow_before_read_back, temp, tag_writer, NULL, &ino, &written, &copied, &checksum, &refused, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(refused, ==, "the written file changed after it was proven");
	g_assert_null(checksum);
	g_assert_false(g_file_test(temp, G_FILE_TEST_EXISTS));
	g_clear_pointer(&refused, g_free);
	/* The bytes read back are not the bytes proven, though the inode, the
	 * size and the times are: refused by the checksum; and a writer that
	 * gives no checksum, refused. */
	g_assert_false(axis_volume_write_written_temp(guard, source, -1, NULL, 26, folder, AXIS_VOLUME_TEMP_PREFIX "14",
		NULL, NULL, tag_writer, (gpointer)"flip", &ino, &written, &copied, &checksum, &refused, &error));
	g_assert_no_error(error);
	g_assert_nonnull(strstr(refused, "its checksum differs"));
	g_assert_null(checksum);
	g_assert_false(g_file_test(temp, G_FILE_TEST_EXISTS));
	g_clear_pointer(&refused, g_free);
	g_assert_false(axis_volume_write_written_temp(guard, source, -1, NULL, 26, folder, AXIS_VOLUME_TEMP_PREFIX "14",
		NULL, NULL, tag_writer, (gpointer)"nosum", &ino, &written, &copied, &checksum, &refused, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(refused, ==, "the writer gave no checksum of what it proved");
	g_assert_null(checksum);
	g_assert_false(g_file_test(temp, G_FILE_TEST_EXISTS));
	g_clear_pointer(&refused, g_free);

	g_assert_false(axis_volume_write_written_temp(guard, source, -1, NULL, 26, folder, AXIS_VOLUME_TEMP_PREFIX "14",
		NULL, NULL, tag_writer, (gpointer)"chmod", &ino, &written, &copied, &checksum, &refused, &error));
	g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED);
	g_assert_null(refused);
	g_assert_false(g_file_test(temp, G_FILE_TEST_EXISTS));
	close(source);
	close(folder);
}

/*
 * (add-music-module 8.2, R1.)  Each reason the volume layer has for not
 * making a written file has its code, whether it is said as a refusal or as
 * an error; what the writer itself says no to is told apart from them, and a
 * file made gives none.
 */
static void
test_written_temp_codes(Fixture *fx, gconstpointer data)
{
	static const struct {
		const gchar              *writer;	/* tag_writer()'s way */
		guint64                   size;
		gboolean                  grow;		/* grow_before_read_back() */
		gboolean                  replaced;	/* replace_before_read_back() */
		AxisVolumeWrittenRefusal  code;
		const gchar              *name;
	} cases[] = {
		{ "no", 26, FALSE, FALSE, AXIS_VOLUME_WRITTEN_WRITER, "writer" },
		{ "nosum", 26, FALSE, FALSE, AXIS_VOLUME_WRITTEN_NO_CHECKSUM, "no_checksum" },
		{ "empty", 26, FALSE, FALSE, AXIS_VOLUME_WRITTEN_READBACK_EMPTY, "readback_empty" },
		{ "after", 26, FALSE, FALSE, AXIS_VOLUME_WRITTEN_READBACK_CHANGED, "readback_changed" },
		{ NULL, 26, TRUE, FALSE, AXIS_VOLUME_WRITTEN_READBACK_CHANGED, "readback_changed" },
		{ NULL, 26, FALSE, TRUE, AXIS_VOLUME_WRITTEN_READBACK_CHANGED, "readback_changed" },
		{ "flip", 26, FALSE, FALSE, AXIS_VOLUME_WRITTEN_READBACK_DIFFERS, "readback_differs" },
		{ "chmod", 26, FALSE, FALSE, AXIS_VOLUME_WRITTEN_SOURCE_CHANGED, "source_changed" },
		{ NULL, 25, FALSE, FALSE, AXIS_VOLUME_WRITTEN_SOURCE_CHANGED, "source_changed" },
		{ NULL, 26, FALSE, FALSE, AXIS_VOLUME_WRITTEN_OK, "none" },
	};
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autofree gchar *temp = NULL;
	gint folder;
	gint source;
	guint i;

	(void)data;
	if (fx->t == NULL)
		return;
	temp = g_build_filename(fx->disk, FOLDER, AXIS_VOLUME_TEMP_PREFIX "16", NULL);
	guard = guard_of(fx);
	folder = open_dir(guard, FOLDER);
	source = open(fx->source, O_RDONLY | O_CLOEXEC);
	g_assert_cmpint(source, >=, 0);
	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autoptr(GError) error = NULL;
		g_autofree gchar *checksum = NULL;
		g_autofree gchar *refused = NULL;
		AxisVolumeWrittenRefusal code = AXIS_VOLUME_WRITTEN_N;
		AxisVolumeCopyStep step = cases[i].grow ? grow_before_read_back :
			cases[i].replaced ? replace_before_read_back : NULL;
		AxisVolumeSourceId copied;
		guint64 ino = 0;
		guint64 written = 0;
		gboolean ok;

		g_assert_cmpint(lseek(source, 0, SEEK_SET), ==, 0);
		ok = axis_volume_write_written_temp_full(guard, source, -1, NULL, cases[i].size, folder,
			AXIS_VOLUME_TEMP_PREFIX "16", AXIS_VOLUME_WRITTEN_MODE, step, temp, tag_writer,
			(gpointer)cases[i].writer, &ino, &written, &copied, NULL, &checksum, &code, &refused, &error);
		if (code != cases[i].code)
			g_error("case %u is %s, not %s", i, axis_volume_written_refusal_name(code), cases[i].name);
		g_assert_cmpstr(axis_volume_written_refusal_name(code), ==, cases[i].name);
		g_assert_true(ok == (code == AXIS_VOLUME_WRITTEN_OK));
		g_assert_true(ok == (refused == NULL && error == NULL));
		g_assert_true(ok == (checksum != NULL));
		/* (Another program's file at the name is not Axis's to remove.) */
		g_assert_true(g_file_test(temp, G_FILE_TEST_EXISTS) == (ok || cases[i].replaced));
		if (cases[i].replaced)
			g_assert_cmpint(g_unlink(temp), ==, 0);
	}
	close(source);
	close(folder);
}

/* The writer of the music's tags itself (src/modules/music): the title "A
 * Quiet Orchard" written into the MP3 it reads; with @data "after", the
 * written file then changed (one byte of its audio, its size the same), as
 * something else that holds it might once the writer has proven it; with
 * "flip", one byte changed by the writer's hook for tests after its proof
 * and before its fstat(), which the times then do not show. */
static gboolean
music_writer(
	gpointer      data,
	gint          source,
	gint          out,
	struct stat  *proven,
	gchar       **proven_sum,
	gchar       **why
){
	AxisMusicTagFields fields;
	AxisMusicTagOptions options;
	gboolean ok;

	memset(&fields, 0, sizeof(fields));
	memset(&options, 0, sizeof(options));
	fields.title = g_strdup("A Quiet Orchard");
	if (g_strcmp0(data, "flip") == 0)
		options.tamper = AXIS_MUSIC_TAG_TAMPER_AFTER_PROOF;
	ok = axis_music_tag_write(&options, &fields, source, out, proven, proven_sum, why);
	axis_music_tag_fields_clear(&fields);
	if (ok && g_strcmp0(data, "after") == 0) {
		g_usleep(20 * 1000);
		g_assert_cmpint(pwrite(out, "X", 1, proven->st_size - 100), ==, 1);
	}
	return ok;
}

/* An MP3 of an ID3v2.3 tag (its title "Old Title") and four MPEG frames of
 * made-up bytes. */
static GByteArray *
small_mp3(void)
{
	GByteArray *b = g_byte_array_new();
	static const guint8 head[] = { 'I', 'D', '3', 3, 0, 0, 0, 0, 0, 51,
		'T', 'I', 'T', '2', 0, 0, 0, 10, 0, 0, 0, 'O', 'l', 'd', ' ', 'T', 'i', 't', 'l', 'e' };
	guint i;
	guint k;

	g_byte_array_append(b, head, sizeof(head));
	g_byte_array_set_size(b, 10 + 51);
	memset(b->data + sizeof(head), 0, 10 + 51 - sizeof(head));
	for (i = 0; i < 4; i++) {
		static const guint8 h[] = { 0xff, 0xfb, 0x90, 0x64 };

		g_byte_array_append(b, h, 4);
		for (k = 0; k < 413; k++) {
			guint8 c = (guint8)(i * 31 + k * 7);

			g_byte_array_append(b, &c, 1);
		}
	}
	return b;
}

/*
 * The music's tags with Axis's own writer (add-music-module 3.79, 3.80):
 * the written file under its temporary name is the download's with the
 * title written (read by the tests' reader, every other byte the
 * download's), its checksum the written file's; a written file changed after
 * the writer proved it, one changed between the flush and the reading back,
 * and one changed by a byte between the proof and the fstat() that the times
 * cannot show, are refused, saying so, and nothing is left.
 */
static void
test_written_temp_music(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(GByteArray) mp3 = small_mp3();
	g_autoptr(AxisTestTags) tags = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *checksum = NULL;
	g_autofree gchar *refused = NULL;
	g_autofree gchar *temp = NULL;
	g_autofree gchar *content = NULL;
	g_autofree gchar *sum = NULL;
	AxisVolumeSourceId copied;
	gsize length = 0;
	guint64 ino = 0;
	guint64 written = 0;
	gint folder;
	gint source;

	(void)data;
	if (fx->t == NULL)
		return;
	temp = g_build_filename(fx->disk, FOLDER, AXIS_VOLUME_TEMP_PREFIX "15", NULL);
	path = g_build_filename(fx->t->dir, "song.mp3", NULL);
	g_assert_true(g_file_set_contents(path, (const gchar *)mp3->data, mp3->len, &error));
	g_assert_no_error(error);
	guard = guard_of(fx);
	folder = open_dir(guard, FOLDER);
	source = open(path, O_RDONLY | O_CLOEXEC);
	g_assert_cmpint(source, >=, 0);

	g_assert_true(axis_volume_write_written_temp(guard, source, -1, NULL, mp3->len, folder,
		AXIS_VOLUME_TEMP_PREFIX "15", NULL, NULL, music_writer, NULL, &ino, &written, &copied, &checksum, &refused,
		&error));
	g_assert_no_error(error);
	g_assert_null(refused);
	g_assert_true(g_file_get_contents(temp, &content, &length, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(written, ==, length);
	axis_test_tags_assert_kept(mp3->data, mp3->len, (const guint8 *)content, length, FALSE);
	tags = axis_test_tags_read((const guint8 *)content, length);
	g_assert_cmpstr(axis_test_tags_value(tags, "TIT2", NULL), ==, "A Quiet Orchard");
	sum = g_compute_checksum_for_data(G_CHECKSUM_SHA256, (const guchar *)content, length);
	g_assert_cmpstr(checksum, ==, sum);
	g_assert_cmpuint(inode_of(temp), ==, ino);
	g_assert_cmpint(g_unlink(temp), ==, 0);
	g_clear_pointer(&checksum, g_free);

	g_assert_false(axis_volume_write_written_temp(guard, source, -1, NULL, mp3->len, folder,
		AXIS_VOLUME_TEMP_PREFIX "15", NULL, NULL, music_writer, (gpointer)"after", &ino, &written, &copied, &checksum,
		&refused, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(refused, ==, "the written file changed after it was proven");
	g_assert_null(checksum);
	g_assert_false(g_file_test(temp, G_FILE_TEST_EXISTS));
	g_clear_pointer(&refused, g_free);
	g_assert_false(axis_volume_write_written_temp(guard, source, -1, NULL, mp3->len, folder,
		AXIS_VOLUME_TEMP_PREFIX "15", grow_before_read_back, temp, music_writer, NULL, &ino, &written, &copied,
		&checksum, &refused, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(refused, ==, "the written file changed after it was proven");
	g_assert_null(checksum);
	g_assert_false(g_file_test(temp, G_FILE_TEST_EXISTS));
	g_clear_pointer(&refused, g_free);
	/* A byte changed after the proof, the times the same as the proof's:
	 * refused by the checksum of what was proven. */
	g_assert_false(axis_volume_write_written_temp(guard, source, -1, NULL, mp3->len, folder,
		AXIS_VOLUME_TEMP_PREFIX "15", NULL, NULL, music_writer, (gpointer)"flip", &ino, &written, &copied, &checksum,
		&refused, &error));
	g_assert_no_error(error);
	g_assert_nonnull(strstr(refused, "its checksum differs"));
	g_assert_null(checksum);
	g_assert_false(g_file_test(temp, G_FILE_TEST_EXISTS));
	close(source);
	close(folder);
	g_assert_cmpint(g_unlink(path), ==, 0);
}

#define CHANGED_FILE "Changed.Job.2006.mkv"
#define CHANGED_SIZE (64 * 1024)

typedef struct
{
	const gchar *path;	/* the download's file */
	gboolean     changed;
	guint        whole;	/* calls with the whole size */
} ChangeStep;

/* The copy's step with the whole size comes once the download's file was
 * read and found unchanged, before the copy is read back (for a large file
 * on a slow disk, minutes): here something writes the download's file over
 * in place, as a client repairing a piece or a tag editor would. */
static gboolean
change_before_read_back(
	gpointer   data,
	guint64    ino,
	guint64    written,
	GError   **error
){
	ChangeStep *cs = data;
	g_autofree guchar *newer = NULL;
	gint fd;

	(void)ino;
	(void)error;
	if (written != CHANGED_SIZE)
		return TRUE;
	cs->whole++;
	if (cs->changed)
		return TRUE;
	g_usleep(20000);
	newer = g_malloc(CHANGED_SIZE);
	memset(newer, 'B', CHANGED_SIZE);
	fd = open(cs->path, O_WRONLY | O_CLOEXEC);
	g_assert_cmpint(fd, >=, 0);
	g_assert_cmpint(pwrite(fd, newer, CHANGED_SIZE, 0), ==, CHANGED_SIZE);
	close(fd);
	cs->changed = TRUE;
	return TRUE;
}

/*
 * Storage hunt, H1 (its demonstration, now the rule): the download's file is
 * removed only while it is the file copied as it was read.  The copy gives
 * what the file was before its first byte was read; a change made while the
 * copy is flushed and read back is after that, and the removal, given what
 * the copy gave, keeps the changed file (the import records those times,
 * never a look taken once the copy returned).
 */
static void
test_copy_changed_during_read_back(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *source = NULL;
	g_autofree gchar *placed = NULL;
	g_autofree gchar *checksum = NULL;
	g_autofree gchar *older = NULL;
	g_autofree gchar *content = NULL;
	ChangeStep cs;
	AxisVolumeSourceId copied;
	struct stat before;
	struct stat now;
	AxisVolumeRecycledOutcome outcome = AXIS_VOLUME_RECYCLED_REMOVED;
	guint64 ino = 0;
	gsize length = 0;
	gint downloads;
	gint movies;
	gint src;

	if (fx->t == NULL)
		return;
	source = g_build_filename(fx->disk, "Downloads", CHANGED_FILE, NULL);
	placed = g_build_filename(fx->disk, "Movies", "Changed (2006).mkv", NULL);
	older = g_malloc(CHANGED_SIZE + 1);
	memset(older, 'A', CHANGED_SIZE);
	older[CHANGED_SIZE] = '\0';
	axis_test_storage_write(source, older);

	guard = guard_of(fx);
	downloads = open_dir(guard, "Downloads");
	movies = open_dir(guard, "Movies");
	src = openat(downloads, CHANGED_FILE, O_RDONLY | O_CLOEXEC);
	g_assert_cmpint(src, >=, 0);
	g_assert_cmpint(fstat(src, &before), ==, 0);

	/* The copy, verified: what was read is what is in the copy, and what
	 * the file was then. */
	cs.path = source;
	cs.changed = FALSE;
	cs.whole = 0;
	g_assert_true(axis_volume_write_copy_temp(guard, src, downloads, CHANGED_FILE, CHANGED_SIZE, movies,
		AXIS_VOLUME_TEMP_PREFIX "7",
		change_before_read_back, &cs, &ino, &copied, &checksum, &error));
	g_assert_no_error(error);
	g_assert_true(cs.changed);
	g_assert_cmpuint(cs.whole, ==, 1);
	g_assert_cmpuint(copied.ino, ==, (guint64)before.st_ino);
	g_assert_cmpuint(copied.size, ==, CHANGED_SIZE);
	g_assert_cmpint(copied.mtime_ns, ==, mtime_of(&before));
	g_assert_cmpint(copied.ctime_ns, ==, ctime_of(&before));
	/* A look now sees the change. */
	g_assert_cmpint(fstat(src, &now), ==, 0);
	g_assert_cmpint(ctime_of(&now), !=, copied.ctime_ns);
	close(src);

	g_assert_true(axis_volume_write_publish(guard, movies, AXIS_VOLUME_TEMP_PREFIX "7", ino, "Changed (2006).mkv",
		&error));
	g_assert_no_error(error);
	g_assert_true(axis_volume_write_remove_moved(guard, downloads, CHANGED_FILE, copied.ino, copied.size,
		copied.mtime_ns, copied.ctime_ns, &outcome, &error));
	g_assert_no_error(error);
	close(downloads);
	close(movies);

	/* The library holds what was read; the changed file stays. */
	g_assert_cmpint(outcome, ==, AXIS_VOLUME_RECYCLED_CHANGED);
	g_assert_true(g_file_get_contents(placed, &content, &length, NULL));
	g_assert_cmpuint(length, ==, CHANGED_SIZE);
	g_assert_cmpint(content[0], ==, 'A');
	g_clear_pointer(&content, g_free);
	g_assert_true(g_file_get_contents(source, &content, &length, NULL));
	g_assert_cmpint(content[0], ==, 'B');
}

/* Spec (storage-volumes): a moved file's temporary name goes only beside
 * another name of the file that leads to it, looked at then: a second link
 * elsewhere (a cross-seed, a backup) is not taken for one. */
static void
test_unlink_beside(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *temp = NULL;
	g_autofree gchar *outside = NULL;
	g_autofree gchar *final = NULL;
	gboolean removed = TRUE;
	guint64 ino;

	if (fx->t == NULL)
		return;
	temp = g_build_filename(fx->disk, FOLDER, MOVED_TEMP, NULL);
	outside = g_build_filename(fx->disk, "Downloads", "backup-of-a-moved-file.mkv", NULL);
	final = g_build_filename(fx->disk, FOLDER, "Moved (2004).mkv", NULL);
	ino = inode_of(temp);
	/* A name outside, of the same file: two links, but no other name known. */
	g_assert_cmpint(link(temp, outside), ==, 0);
	{
		g_autoptr(AxisVolumeGuard) guard = guard_of(fx);
		gint folder = open_dir(guard, FOLDER);
		gint downloads = open_dir(guard, "Downloads");

		g_assert_false(axis_volume_write_unlink_temp_beside(guard, folder, MOVED_TEMP, ino, folder, "Moved (2004).mkv",
			&removed, &error));
		g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED);
		g_clear_error(&error);
		g_assert_false(removed);
		g_assert_cmpuint(inode_of(temp), ==, ino);
		/* Another file at the name that would be the other: left too. */
		axis_test_storage_write(final, "another file of that name");
		g_assert_false(axis_volume_write_unlink_temp_beside(guard, folder, MOVED_TEMP, ino, folder, "Moved (2004).mkv",
			&removed, &error));
		g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED);
		g_clear_error(&error);
		g_assert_cmpint(unlink(final), ==, 0);
		/* A temporary name as the other, no inode: refused. */
		g_assert_false(axis_volume_write_unlink_temp_beside(guard, folder, MOVED_TEMP, ino, folder, OTHER_FILE,
			&removed, &error));
		g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID);
		g_clear_error(&error);
		g_assert_false(axis_volume_write_unlink_temp_beside(guard, folder, MOVED_TEMP, 0, downloads,
			"backup-of-a-moved-file.mkv", &removed, &error));
		g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID);
		g_clear_error(&error);
		g_assert_cmpuint(inode_of(temp), ==, ino);
		/* Beside its name in the library: removed, that name stays. */
		g_assert_cmpint(link(temp, final), ==, 0);
		g_assert_true(axis_volume_write_unlink_temp_beside(guard, folder, MOVED_TEMP, ino, folder, "Moved (2004).mkv",
			&removed, &error));
		g_assert_no_error(error);
		g_assert_true(removed);
		g_assert_false(g_file_test(temp, G_FILE_TEST_EXISTS));
		g_assert_cmpuint(inode_of(final), ==, ino);
		g_assert_cmpuint(inode_of(outside), ==, ino);
		close(folder);
		close(downloads);
	}
}

/* Spec (storage-volumes, by-hand): a library file's new name in its folder,
 * and a recycled file put back at its place, each by one rename that never
 * replaces a name: a name that is taken is refused and both files keep
 * theirs; another inode, a name of Axis's own and read-only storage are
 * refused, changing nothing. */
static void
test_rename_and_restore(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *movie = NULL;
	g_autofree gchar *renamed = NULL;
	g_autofree gchar *taken = NULL;
	g_autofree gchar *recycled = NULL;
	g_autofree gchar *back = NULL;
	struct stat st;
	guint64 ino;
	guint64 recycled_ino;

	if (fx->t == NULL)
		return;
	movie = g_build_filename(fx->disk, FOLDER, MOVIE, NULL);
	renamed = g_build_filename(fx->disk, FOLDER, "Movie (2001) {tmdb-1}.mkv", NULL);
	taken = g_build_filename(fx->disk, FOLDER, "Taken.mkv", NULL);
	ino = inode_of(movie);
	axis_test_storage_write(taken, "another file of that name");
	{
		g_autoptr(AxisVolumeGuard) guard = guard_of(fx);
		gint folder = open_dir(guard, FOLDER);

		/* A name that is taken: never replaced, both keep their names. */
		g_assert_false(axis_volume_write_rename(guard, folder, MOVIE, ino, "Taken.mkv", &error));
		g_assert_error(error, G_IO_ERROR, G_IO_ERROR_EXISTS);
		g_clear_error(&error);
		g_assert_cmpuint(inode_of(movie), ==, ino);
		{
			g_autofree gchar *content = axis_test_storage_read(taken);

			g_assert_cmpstr(content, ==, "another file of that name");
		}
		/* Another inode, a temporary name, the recycle folder's name: refused. */
		g_assert_false(axis_volume_write_rename(guard, folder, MOVIE, ino + 1, "Movie (2001) {tmdb-1}.mkv", &error));
		g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED);
		g_clear_error(&error);
		g_assert_false(axis_volume_write_rename(guard, folder, MOVIE, ino, AXIS_VOLUME_TEMP_PREFIX "30", &error));
		g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID);
		g_clear_error(&error);
		g_assert_false(axis_volume_write_rename(guard, folder, MOVIE, ino, AXIS_VOLUME_RECYCLE_DIR, &error));
		g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID);
		g_clear_error(&error);
		g_assert_false(axis_volume_write_rename(guard, folder, MOVIE, ino, "../Elsewhere.mkv", &error));
		g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID);
		g_clear_error(&error);
		/* /storage/write/library-name-axis (add-books-module 13.80): no
		 * library file is given a name of Axis's own folders, or any name that
		 * begins with .axis-. */
		{
			static const gchar *const axis_names[] = { AXIS_VOLUME_CONVERTED_DIR, AXIS_VOLUME_WORK_DIR, ".axis-",
				".axis-other.mkv", NULL };
			guint i;

			for (i = 0; axis_names[i] != NULL; i++) {
				g_assert_false(axis_volume_write_rename(guard, folder, MOVIE, ino, axis_names[i], &error));
				g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID);
				g_clear_error(&error);
			}
		}
		/* Read-only storage: refused. */
		set_read_only(fx, TRUE);
		g_assert_false(axis_volume_write_rename(guard, folder, MOVIE, ino, "Movie (2001) {tmdb-1}.mkv", &error));
		g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_READ_ONLY);
		g_clear_error(&error);
		set_read_only(fx, FALSE);
		g_assert_cmpuint(inode_of(movie), ==, ino);
		g_assert_false(g_file_test(renamed, G_FILE_TEST_EXISTS));
		close(folder);
	}
	{
		g_autoptr(AxisVolumeGuard) guard = guard_of(fx);
		gint folder = open_dir(guard, FOLDER);

		/* Renamed: the same file, its data and times untouched. */
		g_assert_cmpint(lstat(movie, &st), ==, 0);
		g_assert_true(axis_volume_write_rename(guard, folder, MOVIE, ino, "Movie (2001) {tmdb-1}.mkv", &error));
		g_assert_no_error(error);
		g_assert_false(g_file_test(movie, G_FILE_TEST_EXISTS));
		g_assert_cmpuint(inode_of(renamed), ==, ino);
		{
			struct stat now;
			g_autofree gchar *content = axis_test_storage_read(renamed);

			g_assert_cmpint(lstat(renamed, &now), ==, 0);
			g_assert_cmpint(mtime_of(&now), ==, mtime_of(&st));
			g_assert_cmpstr(content, ==, "the movie");
		}
		close(folder);
	}

	/* Put back from the recycle folder: refused while its place is taken,
	 * then renamed there. */
	recycled = g_build_filename(fx->disk, AXIS_VOLUME_RECYCLE_DIR, "Movies", "Back.mkv", NULL);
	back = g_build_filename(fx->disk, FOLDER, "Back.mkv", NULL);
	{
		g_autofree gchar *dir = g_path_get_dirname(recycled);

		axis_test_storage_mkdir(dir);
	}
	axis_test_storage_write(recycled, "a recycled duplicate");
	recycled_ino = inode_of(recycled);
	axis_test_storage_write(back, "a file at its place again");
	{
		const gchar *const parts[] = { AXIS_VOLUME_RECYCLE_DIR, "Movies", "Back.mkv", NULL };
		const gchar *const outside[] = { "Movies", "Old.mkv", NULL };
		g_autoptr(AxisVolumeGuard) guard = guard_of(fx);
		gint folder = open_dir(guard, FOLDER);

		g_assert_false(axis_volume_write_restore(guard, parts, recycled_ino, 20, folder, "Back.mkv", &error));
		g_assert_error(error, G_IO_ERROR, G_IO_ERROR_EXISTS);
		g_clear_error(&error);
		g_assert_cmpuint(inode_of(recycled), ==, recycled_ino);
		{
			g_autofree gchar *content = axis_test_storage_read(back);

			g_assert_cmpstr(content, ==, "a file at its place again");
		}
		g_assert_cmpint(unlink(back), ==, 0);
		/* Not the size recorded, another inode, or not in the recycle folder:
		 * refused, nothing moved. */
		g_assert_false(axis_volume_write_restore(guard, parts, recycled_ino, 21, folder, "Back.mkv", &error));
		g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED);
		g_clear_error(&error);
		g_assert_false(axis_volume_write_restore(guard, parts, recycled_ino + 1, 20, folder, "Back.mkv", &error));
		g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED);
		g_clear_error(&error);
		g_assert_false(axis_volume_write_restore(guard, outside, ino, 9, folder, "Back.mkv", &error));
		g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID);
		g_clear_error(&error);
		g_assert_false(g_file_test(back, G_FILE_TEST_EXISTS));
		g_assert_true(axis_volume_write_restore(guard, parts, recycled_ino, 20, folder, "Back.mkv", &error));
		g_assert_no_error(error);
		g_assert_cmpuint(inode_of(back), ==, recycled_ino);
		g_assert_false(g_file_test(recycled, G_FILE_TEST_EXISTS));
		/* Gone from the recycle folder: said so. */
		g_assert_false(axis_volume_write_restore(guard, parts, recycled_ino, 20, folder, "Back again.mkv", &error));
		g_assert_error(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
		g_clear_error(&error);
		close(folder);
	}
}

/* The time a review would be made at, as the system stamps it. */
static gint64
review_time_ns(void)
{
	struct timespec now;

	g_assert_cmpint(clock_gettime(CLOCK_REALTIME_COARSE, &now), ==, 0);
	return (gint64)now.tv_sec * G_GINT64_CONSTANT(1000000000) + now.tv_nsec;
}

/* Written to in place, its modification time put back as it was: only its
 * change time shows it. */
static void
write_in_place(const gchar *path)
{
	struct timespec before[2];
	struct stat st;
	FILE *file;

	g_assert_cmpint(stat(path, &st), ==, 0);
	before[0] = st.st_atim;
	before[1] = st.st_mtim;
	file = fopen(path, "ab");
	g_assert_nonnull(file);
	fputs("more", file);
	g_assert_cmpint(fclose(file), ==, 0);
	g_assert_cmpint(utimensat(AT_FDCWD, path, before, 0), ==, 0);
	g_assert_cmpint(stat(path, &st), ==, 0);
	g_assert_cmpint(st.st_mtim.tv_nsec, ==, before[1].tv_nsec);
}

/* Spec (storage-volumes): a folder removed since a review is left whole,
 * nothing removed, when the folder or anything deep inside it has a change
 * time at or after the review's: a name added in a subfolder, a file
 * written to in place with its modification time put back; a file the same;
 * what did not change goes, and a removal with no review time is as it was. */
static void
test_remove_since(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *calm = NULL;
	g_autofree gchar *calm_sub = NULL;
	g_autofree gchar *calm_file = NULL;
	g_autofree gchar *added = NULL;
	g_autofree gchar *added_deeper = NULL;
	g_autofree gchar *added_old = NULL;
	g_autofree gchar *added_new = NULL;
	g_autofree gchar *rewritten = NULL;
	g_autofree gchar *rewritten_sub = NULL;
	g_autofree gchar *rewritten_file = NULL;
	g_autofree gchar *touched = NULL;
	g_autofree gchar *untouched = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	AxisVolumeFolderOutcome outcome = AXIS_VOLUME_FOLDER_REMOVED;
	AxisVolumeRecycledOutcome file_outcome = AXIS_VOLUME_RECYCLED_REMOVED;
	guint removed = 99;
	gint64 reviewed;
	gint dir;

	if (fx->t == NULL)
		return;
	calm = g_build_filename(fx->disk, "Downloads", "Calm.Job.2003", NULL);
	calm_sub = g_build_filename(calm, "Sub", NULL);
	calm_file = g_build_filename(calm_sub, "a.mkv", NULL);
	added = g_build_filename(fx->disk, "Downloads", "Added.Job.2004", NULL);
	added_deeper = g_build_filename(added, "Sub", "Deeper", NULL);
	added_old = g_build_filename(added_deeper, "old.nfo", NULL);
	added_new = g_build_filename(added_deeper, "new.nfo", NULL);
	rewritten = g_build_filename(fx->disk, "Downloads", "Rewritten.Job.2005", NULL);
	rewritten_sub = g_build_filename(rewritten, "Sub", NULL);
	rewritten_file = g_build_filename(rewritten_sub, "a.mkv", NULL);
	touched = g_build_filename(fx->disk, "Downloads", "touched.mkv", NULL);
	untouched = g_build_filename(fx->disk, "Downloads", "untouched.mkv", NULL);
	axis_test_storage_mkdir(calm_sub);
	axis_test_storage_write(calm_file, "calm");
	axis_test_storage_mkdir(added_deeper);
	axis_test_storage_write(added_old, "old");
	axis_test_storage_mkdir(rewritten_sub);
	axis_test_storage_write(rewritten_file, "film");
	axis_test_storage_write(touched, "a file");
	axis_test_storage_write(untouched, "another file");
	g_usleep(30000);
	reviewed = review_time_ns();
	g_usleep(30000);

	/* After the review: a name added two folders deep; a file written to in
	 * place (its folder's and its own modification time as they were). */
	axis_test_storage_write(added_new, "arrived");
	write_in_place(rewritten_file);
	write_in_place(touched);

	guard = guard_of(fx);
	dir = open_dir(guard, "Downloads");

	before = axis_test_storage_digest(added);
	g_assert_true(axis_volume_write_remove_folder_since(guard, dir, "Added.Job.2004", 0, reviewed, &outcome, &removed,
		&error));
	g_assert_no_error(error);
	g_assert_cmpint(outcome, ==, AXIS_VOLUME_FOLDER_CHANGED);
	g_assert_cmpuint(removed, ==, 0);
	after = axis_test_storage_digest(added);
	g_assert_cmpstr(after, ==, before);
	g_clear_pointer(&before, g_free);
	g_clear_pointer(&after, g_free);

	before = axis_test_storage_digest(rewritten);
	g_assert_true(axis_volume_write_remove_folder_since(guard, dir, "Rewritten.Job.2005", 0, reviewed, &outcome,
		&removed, &error));
	g_assert_cmpint(outcome, ==, AXIS_VOLUME_FOLDER_CHANGED);
	g_assert_cmpuint(removed, ==, 0);
	after = axis_test_storage_digest(rewritten);
	g_assert_cmpstr(after, ==, before);

	/* A file written to since is left; one that was not goes. */
	g_assert_true(axis_volume_write_remove_file_since(guard, dir, "touched.mkv", inode_of(touched), reviewed,
		&file_outcome, &error));
	g_assert_cmpint(file_outcome, ==, AXIS_VOLUME_RECYCLED_CHANGED);
	g_assert_true(g_file_test(touched, G_FILE_TEST_IS_REGULAR));
	g_assert_true(axis_volume_write_remove_file_since(guard, dir, "untouched.mkv", inode_of(untouched), reviewed,
		&file_outcome, &error));
	g_assert_cmpint(file_outcome, ==, AXIS_VOLUME_RECYCLED_REMOVED);
	g_assert_false(g_file_test(untouched, G_FILE_TEST_EXISTS));

	/* What did not change goes, whole. */
	g_assert_true(axis_volume_write_remove_folder_since(guard, dir, "Calm.Job.2003", 0, reviewed, &outcome, &removed,
		&error));
	g_assert_cmpint(outcome, ==, AXIS_VOLUME_FOLDER_REMOVED);
	g_assert_cmpuint(removed, ==, 2);
	g_assert_false(g_file_test(calm, G_FILE_TEST_EXISTS));

	/* With no review time, as before: the changed ones go too. */
	g_assert_true(axis_volume_write_remove_folder(guard, dir, "Added.Job.2004", 0, &outcome, &removed, &error));
	g_assert_cmpint(outcome, ==, AXIS_VOLUME_FOLDER_REMOVED);
	g_assert_false(g_file_test(added, G_FILE_TEST_EXISTS));
	g_assert_true(axis_volume_write_remove_file(guard, dir, "touched.mkv", inode_of(touched), &file_outcome, &error));
	g_assert_cmpint(file_outcome, ==, AXIS_VOLUME_RECYCLED_REMOVED);
	g_assert_no_error(error);
	close(dir);
}

/* (add-books-module, Force import.)  A file claimed from an import folder
 * gets a temporary name beside the book's file that it is exchanged with, and
 * its claimed name back: one rename each, which never replaces a name; only
 * from and to the work area, only by names of those two kinds, only the inode
 * that was checked, and not on read-only storage.  Its data is flushed first:
 * a file's, on the guard's disk, and nothing else's. */
static void
test_import_stage(Fixture *fx, gconstpointer data)
{
	static const gchar claim[] = ".axis-import-7-0123456789abcdef0123456789abcdef";
	static const gchar temp[] = AXIS_VOLUME_TEMP_PREFIX "30";
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autofree gchar *claimed = NULL;
	g_autofree gchar *staged = NULL;
	guint64 ino;
	gint folder;
	gint work;

	if (fx->t == NULL)
		return;
	claimed = g_build_filename(fx->disk, AXIS_VOLUME_WORK_DIR, claim, NULL);
	staged = g_build_filename(fx->disk, FOLDER, temp, NULL);
	axis_test_storage_write(claimed, "a book");
	ino = inode_of(claimed);
	guard = guard_of(fx);
	folder = open_dir(guard, FOLDER);
	work = open_dir(guard, AXIS_VOLUME_WORK_DIR);

	/* Another inode, a name that is taken, a final name, another folder than
	 * the work area: refused, nothing moved. */
	g_assert_false(axis_volume_write_import_stage(guard, work, claim, ino + 1, folder, temp, &error));
	g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED);
	g_clear_error(&error);
	g_assert_false(axis_volume_write_import_stage(guard, work, claim, ino, folder, OTHER_FILE, &error));
	g_assert_error(error, G_IO_ERROR, G_IO_ERROR_EXISTS);
	g_clear_error(&error);
	g_assert_false(axis_volume_write_import_stage(guard, work, claim, ino, folder, "Book.epub", &error));
	g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID);
	g_clear_error(&error);
	g_assert_false(axis_volume_write_import_stage(guard, work, WORK_FILE, ino, folder, temp, &error));
	g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID);
	g_clear_error(&error);
	g_assert_false(axis_volume_write_import_stage(guard, folder, claim, ino, folder, temp, &error));
	g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED);
	g_clear_error(&error);
	set_read_only(fx, TRUE);
	g_assert_false(axis_volume_write_import_stage(guard, work, claim, ino, folder, temp, &error));
	g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_READ_ONLY);
	g_clear_error(&error);
	set_read_only(fx, FALSE);
	g_assert_cmpuint(inode_of(claimed), ==, ino);

	/* There, and back, never over a name. */
	g_assert_true(axis_volume_write_import_stage(guard, work, claim, ino, folder, temp, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(maybe_inode(claimed), ==, 0);
	g_assert_cmpuint(inode_of(staged), ==, ino);
	axis_test_storage_write(claimed, "another");
	g_assert_false(axis_volume_write_import_unstage(guard, folder, temp, ino, work, claim, &error));
	g_assert_error(error, G_IO_ERROR, G_IO_ERROR_EXISTS);
	g_clear_error(&error);
	g_assert_cmpuint(inode_of(staged), ==, ino);
	g_assert_cmpint(g_unlink(claimed), ==, 0);
	g_assert_true(axis_volume_write_import_unstage(guard, folder, temp, ino, work, claim, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(inode_of(claimed), ==, ino);
	g_assert_cmpuint(maybe_inode(staged), ==, 0);
	{
		gint fd = openat(work, claim, O_RDONLY | O_CLOEXEC);

		g_assert_cmpint(fd, >=, 0);
		g_assert_true(axis_volume_write_flush_file(guard, fd));
		axis_volume_write_test_fail_file_sync(TRUE);
		g_assert_false(axis_volume_write_flush_file(guard, fd));
		axis_volume_write_test_fail_file_sync(FALSE);
		close(fd);
		g_assert_false(axis_volume_write_flush_file(guard, folder));
		g_assert_false(axis_volume_write_flush_file(guard, -1));
	}
	close(work);
	close(folder);
}

/* The adversarial check of Books, part C, finding 2: a folder opened by one
 * name and listed by another, as on a disk that ignores case or Unicode
 * form, is known by the name its parent lists; the name asked for when the
 * parent lists that very name (two folders that differ by case, on a disk
 * that keeps case), and when it lists nothing that is the folder.  With the
 * write layer's stand-in for such a disk, making "Ann Example" where "ann
 * example" is opens that one and says its name. */
static void
test_listed_name(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *listed = NULL;
	g_autofree gchar *name = NULL;
	gboolean created = TRUE;
	guint64 ino = 0;
	struct stat st;
	gint movies;
	gint fd;

	if (fx->t == NULL)
		return;
	guard = guard_of(fx);
	movies = open_dir(guard, "Movies");
	g_assert_cmpint(mkdirat(movies, "ann example", 0755), ==, 0);
	g_assert_cmpint(mkdirat(movies, "Cafe\xcc\x81 Owner", 0755), ==, 0);
	/* Listed by other letters, and in another Unicode form. */
	fd = openat(movies, "ann example", O_RDONLY | O_DIRECTORY);
	g_assert_cmpint(fd, >=, 0);
	name = axis_volume_write_listed_name(movies, "Ann Example", fd);
	g_assert_cmpstr(name, ==, "ann example");
	g_clear_pointer(&name, g_free);
	name = axis_volume_write_listed_name(movies, "ann example", fd);
	g_assert_cmpstr(name, ==, "ann example");
	g_clear_pointer(&name, g_free);
	/* (Not the folder: the name asked for.) */
	name = axis_volume_write_listed_name(movies, "Movie (2001)", fd);
	g_assert_cmpstr(name, ==, "Movie (2001)");
	g_clear_pointer(&name, g_free);
	close(fd);
	fd = openat(movies, "Cafe\xcc\x81 Owner", O_RDONLY | O_DIRECTORY);
	g_assert_cmpint(fd, >=, 0);
	name = axis_volume_write_listed_name(movies, "CAF\xc3\x89 OWNER", fd);
	g_assert_cmpstr(name, ==, "Cafe\xcc\x81 Owner");
	g_clear_pointer(&name, g_free);
	close(fd);
	/* Two folders that differ by case on this disk: each its own. */
	g_assert_cmpint(mkdirat(movies, "Ann Example", 0755), ==, 0);
	fd = openat(movies, "Ann Example", O_RDONLY | O_DIRECTORY);
	g_assert_cmpint(fd, >=, 0);
	name = axis_volume_write_listed_name(movies, "Ann Example", fd);
	g_assert_cmpstr(name, ==, "Ann Example");
	g_clear_pointer(&name, g_free);
	close(fd);
	g_assert_cmpint(unlinkat(movies, "Ann Example", AT_REMOVEDIR), ==, 0);
	/* Made through the stand-in for a disk that ignores case. */
	axis_volume_write_test_fold_case(TRUE);
	fd = axis_volume_write_mkdir_listed(guard, movies, "Ann Example", 0755, &created, &ino, NULL, &listed, &error);
	axis_volume_write_test_fold_case(FALSE);
	g_assert_no_error(error);
	g_assert_cmpint(fd, >=, 0);
	g_assert_false(created);
	g_assert_cmpstr(listed, ==, "ann example");
	g_assert_cmpint(fstatat(movies, "ann example", &st, AT_SYMLINK_NOFOLLOW), ==, 0);
	g_assert_cmpuint((guint64)st.st_ino, ==, ino);
	g_assert_cmpint(fstatat(movies, "Ann Example", &st, AT_SYMLINK_NOFOLLOW), ==, -1);
	close(fd);
	g_clear_pointer(&listed, g_free);
	/* A folder made now: the name asked for. */
	fd = axis_volume_write_mkdir_listed(guard, movies, "Bo Sample", 0755, &created, NULL, NULL, &listed, &error);
	g_assert_no_error(error);
	g_assert_true(created);
	g_assert_cmpstr(listed, ==, "Bo Sample");
	close(fd);
	close(movies);
}

/* ── What Fix tags needs of the volume layer ──────────────────────
 * (add-music-module 8.6: R12 and V1 to V5; design.md section 13) */

#define SONG       "Quiet Orchard.mp3"
#define SONG_TEMP  AXIS_VOLUME_TEMP_PREFIX "2000000000000000001"

static gchar *
in_folder(
	Fixture     *fx,
	const gchar *name
){
	return g_build_filename(fx->disk, FOLDER, name, NULL);
}

static void
assert_holds(
	Fixture     *fx,
	const gchar *name,
	const gchar *text
){
	g_autofree gchar *path = in_folder(fx, name);
	g_autofree gchar *now = axis_test_storage_read(path);

	g_assert_cmpstr(now, ==, text);
}

static void
assert_refused(
	gboolean   ok,
	GError   **error,
	gint       code
){
	g_assert_false(ok);
	g_assert_error(*error, AXIS_STORAGE_ERROR, code);
	g_clear_error(error);
}

typedef struct
{
	const gchar *path;
	guint        want;
	guint        calls;
} ModeLook;

/* AxisVolumeCopyStep: the temporary file has its mode from the start. */
static gboolean
mode_at_step(
	gpointer   data,
	guint64    ino,
	guint64    written,
	GError   **error
){
	ModeLook *look = data;
	struct stat st;

	(void)written;
	(void)error;
	g_assert_cmpint(lstat(look->path, &st), ==, 0);
	g_assert_cmpuint((guint64)st.st_ino, ==, ino);
	g_assert_cmpuint(st.st_mode & 07777, ==, look->want);
	look->calls++;
	return TRUE;
}

/* R12: a written file is made with the mode the caller gives, before a byte
 * is in it; without one, with 0644, as the import's always were. */
static void
test_temp_mode(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autofree gchar *temp = NULL;
	gint folder;
	gint source;
	guint i;

	(void)data;
	if (fx->t == NULL)
		return;
	temp = in_folder(fx, SONG_TEMP);
	guard = guard_of(fx);
	folder = open_dir(guard, FOLDER);
	source = open(fx->source, O_RDONLY | O_CLOEXEC);
	g_assert_cmpint(source, >=, 0);
	for (i = 0; i < 2; i++) {
		g_autoptr(GError) error = NULL;
		g_autofree gchar *checksum = NULL;
		g_autofree gchar *refused = NULL;
		AxisVolumeWrittenRefusal code;
		ModeLook look;
		guint64 written = 0;
		guint64 ino = 0;
		const mode_t mask = umask(0);
		AxisVolumeSourceId made = { 0, 0, 0, 0 };
		gboolean ok;

		look.path = temp;
		look.want = i == 0 ? 0600 : 0644;
		look.calls = 0;
		if (i == 0)
			ok = axis_volume_write_written_temp_full(guard, source, -1, NULL, 26, folder, SONG_TEMP, 0600,
				mode_at_step, &look, tag_writer, NULL, &ino, &written, NULL, &made, &checksum, &code, &refused, &error);
		else
			ok = axis_volume_write_written_temp(guard, source, -1, NULL, 26, folder, SONG_TEMP, mode_at_step, &look,
				tag_writer, NULL, &ino, &written, NULL, &checksum, &refused, &error);
		umask(mask);
		g_assert_no_error(error);
		g_assert_true(ok);
		g_assert_cmpuint(look.calls, ==, 2);
		/* What the new file was at its read-back is what it is. */
		if (i == 0) {
			struct stat st;

			g_assert_cmpint(g_stat(temp, &st), ==, 0);
			g_assert_cmpuint(made.ino, ==, st.st_ino);
			g_assert_cmpuint(made.size, ==, st.st_size);
			g_assert_cmpint(made.mtime_ns, ==, (gint64)st.st_mtim.tv_sec * 1000000000 + st.st_mtim.tv_nsec);
			g_assert_cmpint(made.ctime_ns, ==, (gint64)st.st_ctim.tv_sec * 1000000000 + st.st_ctim.tv_nsec);
		}
		g_assert_cmpint(g_unlink(temp), ==, 0);
	}
	close(source);
	close(folder);
}

/* V1: a file's second name in the recycle folder, and whether it is on the
 * disk: each folder on the way to it, new or there already, and the file's
 * own folder. */
static void
test_retire_flush_result(Fixture *fx, gconstpointer data)
{
	const gchar *const where[] = { "Movies", "Movie (2001)", NULL };
	const gchar *const fresh[] = { "Movies", "Another (2002)", NULL };
	/* From the volume's top. */
	static const gchar *const flushed[] = { "", AXIS_VOLUME_RECYCLE_DIR, AXIS_VOLUME_RECYCLE_DIR "/Movies",
		AXIS_VOLUME_RECYCLE_DIR "/Movies/Movie (2001)", FOLDER };
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *movie = NULL;
	g_autofree gchar *name = NULL;
	gboolean synced = FALSE;
	guint64 ino;
	gint folder;
	guint i;

	(void)data;
	if (fx->t == NULL)
		return;
	movie = in_folder(fx, MOVIE);
	ino = inode_of(movie);
	guard = guard_of(fx);
	folder = open_dir(guard, FOLDER);
	g_assert_true(axis_volume_write_retire_synced(guard, folder, MOVIE, ino, where, 0700, AXIS_VOLUME_RETIRE_LINK,
		&name, &synced, &error));
	g_assert_no_error(error);
	g_assert_true(synced);
	g_assert_cmpstr(name, ==, MOVIE);
	g_clear_pointer(&name, g_free);

	/* One flush that fails, whichever: said, and the file has its name. */
	for (i = 0; i < G_N_ELEMENTS(flushed); i++) {
		g_autofree gchar *path = g_build_filename(fx->disk, flushed[i], NULL);
		g_autofree gchar *placed = NULL;

		axis_volume_write_test_fail_sync_of(inode_of(path));
		synced = TRUE;
		g_assert_true(axis_volume_write_retire_synced(guard, folder, MOVIE, ino, where, 0700,
			AXIS_VOLUME_RETIRE_LINK, &name, &synced, &error));
		g_assert_no_error(error);
		if (synced)
			g_error("the failed flush of \"%s\" was not said", flushed[i]);
		placed = g_build_filename(fx->disk, AXIS_VOLUME_RECYCLE_DIR, FOLDER, name, NULL);
		g_assert_cmpuint(inode_of(placed), ==, ino);
		g_clear_pointer(&name, g_free);
		/* The callers that do not ask carry on as before. */
		g_assert_true(axis_volume_write_retire(guard, folder, MOVIE, ino, where, 0700, AXIS_VOLUME_RETIRE_LINK, &name,
			&error));
		g_assert_no_error(error);
		g_clear_pointer(&name, g_free);
		axis_volume_write_test_fail_sync_of(0);
	}
	/* The flush after a folder made now. */
	axis_volume_write_test_fail_folder_sync(TRUE);
	synced = TRUE;
	g_assert_true(axis_volume_write_retire_synced(guard, folder, MOVIE, ino, fresh, 0700, AXIS_VOLUME_RETIRE_LINK,
		&name, &synced, &error));
	axis_volume_write_test_fail_folder_sync(FALSE);
	g_assert_no_error(error);
	g_assert_false(synced);
	g_clear_pointer(&name, g_free);
	/* A retire refused says so of its flushes too. */
	synced = TRUE;
	assert_refused(axis_volume_write_retire_synced(guard, folder, MOVIE, ino + 1, where, 0700,
		AXIS_VOLUME_RETIRE_LINK, &name, &synced, &error), &error, AXIS_STORAGE_ERROR_NOT_CONTAINED);
	g_assert_false(synced);
	g_assert_cmpuint(inode_of(movie), ==, ino);
	close(folder);
}

/* V2: a name in the recycle folder goes only while the song's name, looked
 * at then, leads to the same file. */
static void
test_unlink_recycled_beside(Fixture *fx, gconstpointer data)
{
	const gchar *const where[] = { "Movies", "Movie (2001)", NULL };
	const gchar *parts[] = { AXIS_VOLUME_RECYCLE_DIR, "Movies", "Movie (2001)", SONG, NULL };
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *song = NULL;
	g_autofree gchar *away = NULL;
	g_autofree gchar *recycled = NULL;
	g_autofree gchar *place = NULL;
	g_autofree gchar *name = NULL;
	gboolean removed = TRUE;
	guint64 ino;
	gint folder;
	gint recycle;

	(void)data;
	if (fx->t == NULL)
		return;
	song = in_folder(fx, SONG);
	away = g_build_filename(fx->disk, "Downloads", "backup.mp3", NULL);
	place = g_build_filename(fx->disk, AXIS_VOLUME_RECYCLE_DIR, FOLDER, NULL);
	recycled = g_build_filename(place, SONG, NULL);
	axis_test_storage_write(song, "a song");
	ino = inode_of(song);
	guard = guard_of(fx);
	folder = open_dir(guard, FOLDER);
	g_assert_true(axis_volume_write_retire(guard, folder, SONG, ino, where, 0700, AXIS_VOLUME_RETIRE_LINK, &name,
		&error));
	g_assert_no_error(error);
	recycle = open(place, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	g_assert_cmpint(recycle, >=, 0);

	/* Not known, or not names it takes. */
	assert_refused(axis_volume_write_unlink_recycled_beside(guard, parts, 0, folder, SONG, &removed, &error), &error,
		AXIS_STORAGE_ERROR_INVALID);
	g_assert_false(removed);
	assert_refused(axis_volume_write_unlink_recycled_beside(guard, parts, ino, folder, SECOND_NAME, NULL, &error),
		&error, AXIS_STORAGE_ERROR_INVALID);
	parts[0] = "Movies";
	assert_refused(axis_volume_write_unlink_recycled_beside(guard, parts, ino, folder, SONG, NULL, &error), &error,
		AXIS_STORAGE_ERROR_INVALID);
	parts[0] = AXIS_VOLUME_RECYCLE_DIR;
	parts[1] = "..";
	assert_refused(axis_volume_write_unlink_recycled_beside(guard, parts, ino, folder, SONG, NULL, &error), &error,
		AXIS_STORAGE_ERROR_INVALID);
	parts[1] = "Movies";
	/* Another file than the one recorded is there. */
	assert_refused(axis_volume_write_unlink_recycled_beside(guard, parts, inode_of(fx->source), folder, SONG, NULL,
		&error), &error, AXIS_STORAGE_ERROR_NOT_CONTAINED);
	/* The very name again is no other name. */
	assert_refused(axis_volume_write_unlink_recycled_beside(guard, parts, ino, recycle, SONG, NULL, &error), &error,
		AXIS_STORAGE_ERROR_NOT_CONTAINED);
	/* Nor is a name in another folder of the recycle folder, at any depth, or
	 * in the recycle folder itself: the cleanup may remove that one too. */
	{
		static const gchar *const inside[] = { "", "Beside", "Beside/Deeper" };
		guint i;

		for (i = 0; i < G_N_ELEMENTS(inside); i++) {
			g_autofree gchar *dir = g_build_filename(fx->disk, AXIS_VOLUME_RECYCLE_DIR, inside[i], NULL);
			g_autofree gchar *second = g_build_filename(dir, "second.mp3", NULL);
			gint fd;

			axis_test_storage_mkdir(dir);
			g_assert_cmpint(link(recycled, second), ==, 0);
			fd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
			g_assert_cmpint(fd, >=, 0);
			removed = TRUE;
			assert_refused(axis_volume_write_unlink_recycled_beside(guard, parts, ino, fd, "second.mp3", &removed,
				&error), &error, AXIS_STORAGE_ERROR_NOT_CONTAINED);
			g_assert_false(removed);
			g_assert_cmpuint(inode_of(recycled), ==, ino);
			close(fd);
			g_assert_cmpint(g_unlink(second), ==, 0);
		}
	}
	/* The song's name gone, or another file's; the file has two names all the
	 * same, one of them outside. */
	g_assert_cmpint(g_rename(song, away), ==, 0);
	assert_refused(axis_volume_write_unlink_recycled_beside(guard, parts, ino, folder, SONG, &removed, &error), &error,
		AXIS_STORAGE_ERROR_NOT_CONTAINED);
	axis_test_storage_write(song, "another program's");
	assert_refused(axis_volume_write_unlink_recycled_beside(guard, parts, ino, folder, SONG, &removed, &error), &error,
		AXIS_STORAGE_ERROR_NOT_CONTAINED);
	g_assert_false(removed);
	g_assert_cmpuint(inode_of(recycled), ==, ino);

	/* The song's name leads to it. */
	g_assert_cmpint(g_unlink(song), ==, 0);
	g_assert_cmpint(g_rename(away, song), ==, 0);
	/* Never through a link. */
	{
		g_autofree gchar *movies = g_build_filename(fx->disk, AXIS_VOLUME_RECYCLE_DIR, "Linked", NULL);

		g_assert_cmpint(symlink("Movies", movies), ==, 0);
		parts[1] = "Linked";
		assert_refused(axis_volume_write_unlink_recycled_beside(guard, parts, ino, folder, SONG, NULL, &error), &error,
			AXIS_STORAGE_ERROR_NOT_CONTAINED);
		parts[1] = "Movies";
	}
	g_assert_cmpuint(inode_of(recycled), ==, ino);
	g_assert_true(axis_volume_write_unlink_recycled_beside(guard, parts, ino, folder, SONG, &removed, &error));
	g_assert_no_error(error);
	g_assert_true(removed);
	g_assert_cmpuint(maybe_inode(recycled), ==, 0);
	g_assert_cmpuint(inode_of(song), ==, ino);
	/* Its folder, empty now, goes too; one with a file in it stays. */
	g_assert_cmpuint(maybe_inode(place), ==, 0);
	{
		g_autofree gchar *movies = g_build_filename(fx->disk, AXIS_VOLUME_RECYCLE_DIR, "Movies", NULL);

		g_assert_cmpuint(maybe_inode(movies), !=, 0);
	}
	/* The recycle folder itself stays, with nothing left in it. */
	{
		g_autofree gchar *top = g_build_filename(fx->disk, AXIS_VOLUME_RECYCLE_DIR, NULL);
		g_autofree gchar *aside = g_build_filename(fx->disk, "Downloads", "recycled before", NULL);
		g_autofree gchar *alone = g_build_filename(top, SONG, NULL);
		const gchar *const last[] = { AXIS_VOLUME_RECYCLE_DIR, SONG, NULL };

		g_assert_cmpint(g_rename(top, aside), ==, 0);
		g_assert_cmpint(g_mkdir(top, 0700), ==, 0);
		g_assert_cmpint(link(song, alone), ==, 0);
		g_assert_true(axis_volume_write_unlink_recycled_beside(guard, last, ino, folder, SONG, &removed, &error));
		g_assert_no_error(error);
		g_assert_true(removed);
		g_assert_cmpuint(maybe_inode(top), !=, 0);
		g_assert_cmpint(g_rmdir(top), ==, 0);
		g_assert_cmpint(g_rename(aside, top), ==, 0);
	}
	/* Gone already, its folder too: done. */
	g_assert_true(axis_volume_write_unlink_recycled_beside(guard, parts, ino, folder, SONG, &removed, &error));
	g_assert_no_error(error);
	g_assert_false(removed);
	close(recycle);
	close(folder);
}

/* Another program, between Axis's look at the two files and their exchange:
 * its own file renamed over @path. */
static void
replace_before_exchange(gpointer data)
{
	const gchar *path = data;
	g_autofree gchar *theirs = g_strconcat(path, ".theirs", NULL);

	axis_test_storage_write(theirs, "another program's");
	g_assert_cmpint(g_rename(theirs, path), ==, 0);
}

/* No exchange is begun: the look before it refuses. */
static void
no_exchange(gpointer data)
{
	(void)data;
	g_error("two names were exchanged though one did not lead to its file");
}

/* What another program does to one name around an exchange. */
typedef enum
{
	ACT_BEFORE,	/* its file renamed over the name just before the exchange */
	ACT_AFTER,	/* just after it, before Axis looks */
	ACT_GONE,	/* the name removed just after it */
	ACT_BOTH_SIDES,	/* the first and the second */
	ACT_AT_BACK	/* before it, and once more just before the exchange back */
} Act;

typedef struct
{
	const gchar *path;
	Act          act;
	guint        calls;	/* of program_after() */
	guint64      theirs;	/* its last file */
	guint64      first;	/* the one it put there before the exchange */
	guint64      back;	/* Axis's two files */
	guint64      old;
} Program;

/* Whether this process has the file @ino open. */
static gboolean
is_open(guint64 ino)
{
	g_autoptr(GDir) dir = g_dir_open("/proc/self/fd", 0, NULL);
	const gchar *name;

	g_assert_nonnull(dir);
	while ((name = g_dir_read_name(dir)) != NULL) {
		struct stat st;

		if (fstat(atoi(name), &st) == 0 && S_ISREG(st.st_mode) && (guint64)st.st_ino == ino)
			return TRUE;
	}
	return FALSE;
}

static void
program_before(gpointer data)
{
	Program *program = data;

	if (program->act == ACT_AFTER || program->act == ACT_GONE)
		return;
	replace_before_exchange((gpointer)program->path);
	program->first = program->theirs = inode_of(program->path);
}

static void
program_after(gpointer data)
{
	Program *program = data;

	/* Both files are held, so that none that the program makes can have the
	 * inode number of one whose last name it takes (ext4 gives a free number
	 * out again at once), and be taken for it. */
	g_assert_true(is_open(program->back));
	g_assert_true(is_open(program->old));
	program->calls++;
	if (program->act == ACT_GONE && program->calls == 1) {
		g_assert_cmpint(g_unlink(program->path), ==, 0);
	} else if (program->act == ACT_AT_BACK ? program->calls == 2 :
		   (program->act == ACT_AFTER || program->act == ACT_BOTH_SIDES)) {
		replace_before_exchange((gpointer)program->path);
		program->theirs = inode_of(program->path);
	}
}

/* Which file a name is to lead to afterwards. */
typedef enum
{
	HOLDS_NOTHING,
	HOLDS_BACK,	/* the file to put back */
	HOLDS_OLD,	/* the one that the library's name had */
	HOLDS_THEIRS,
	HOLDS_FIRST
} Holds;

static const struct ExchangeCase
{
	const gchar             *name;
	gboolean                 at_song;	/* the program acts at the song's name, else at Axis's */
	Act                      act;
	AxisVolumeExchangeState  state;
	gboolean                 song_matched;
	gboolean                 other_matched;
	Holds                    song;
	Holds                    other;
	const gchar             *says;
} exchange_cases[] = {
	/* The song saved over just before: the program's file has its name again. */
	{ "song before", TRUE, ACT_BEFORE, AXIS_VOLUME_EXCHANGE_TAKEN_BACK, TRUE, FALSE, HOLDS_THEIRS, HOLDS_BACK,
		"Axis's own name changed while two files were exchanged, and the names were exchanged back. The name in the "
		"library now leads to a file that Axis did not put there, and Axis's own name to the file to put back."
	},
	/* Just after: it keeps the name, and is not put in Axis's place. */
	{ "song after", TRUE, ACT_AFTER, AXIS_VOLUME_EXCHANGE_DONE, FALSE, TRUE, HOLDS_THEIRS, HOLDS_OLD,
		"The name in the library changed while two files were exchanged, and the exchange was left as it is. The name "
		"in the library now leads to a file that Axis did not put there, and Axis's own name to the file that it was "
		"exchanged with. The file to put back has neither name now." },
	{ "song gone", TRUE, ACT_GONE, AXIS_VOLUME_EXCHANGE_DONE, FALSE, TRUE, HOLDS_NOTHING, HOLDS_OLD,
		"leads to no file that can be looked at, and Axis's own name to the file that it was exchanged with. The file to "
		"put back has neither name now." },
	/* Twice: the last file saved keeps the name. */
	{ "song before and after", TRUE, ACT_BOTH_SIDES, AXIS_VOLUME_EXCHANGE_DONE, FALSE, FALSE, HOLDS_THEIRS, HOLDS_FIRST,
		"Both names changed while two files were exchanged, and the exchange was left as it is." },
	/* The limit that is left: two saves, the second between Axis's look and
	 * its exchange back.  It is not undone, and it is said. */
	{ "song before, and at the exchange back", TRUE, ACT_AT_BACK, AXIS_VOLUME_EXCHANGE_TAKEN_BACK, TRUE, FALSE,
		HOLDS_FIRST, HOLDS_THEIRS,
		"The name in the library now leads to a file that Axis did not put there, and Axis's own name to a file that Axis "
		"did not put there. The file to put back has neither name now." },
	/* Axis's own name replaced: before the exchange it cannot be told from the
	 * song saved after it, and nothing more is moved. */
	{ "other before", FALSE, ACT_BEFORE, AXIS_VOLUME_EXCHANGE_DONE, FALSE, TRUE, HOLDS_THEIRS, HOLDS_OLD,
		"the exchange was left as it is" },
	{ "other gone", FALSE, ACT_GONE, AXIS_VOLUME_EXCHANGE_DONE, TRUE, FALSE, HOLDS_BACK, HOLDS_NOTHING,
		"the exchange could not be undone. The name in the library now leads to the file to put back, and Axis's own name "
		"to no file that can be looked at." }
};

static guint64
held_inode(
	Holds          holds,
	const Program *program,
	guint64        back,
	guint64        old
){
	switch (holds) {
	case HOLDS_BACK:
		return back;
	case HOLDS_OLD:
		return old;
	case HOLDS_THEIRS:
		return program->theirs;
	case HOLDS_FIRST:
		return program->first;
	default:
		return 0;
	}
}

/* Every case of the table, by the exchange across folders (@parts: the
 * recycled file) or, without it, by the one that takes a swap back. */
static void
exchange_cases_run(
	Fixture             *fx,
	AxisVolumeGuard     *guard,
	const gchar *const  *parts,
	const gchar         *song,
	const gchar         *other
){
	g_autofree gchar *folder_path = g_path_get_dirname(song);
	g_autofree gchar *other_folder = g_path_get_dirname(other);
	gint folder = open_dir(guard, FOLDER);
	guint i;
	guint flush;

	(void)fx;
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*could not be undone*");
	for (i = 0; i < G_N_ELEMENTS(exchange_cases); i++) {
		const struct ExchangeCase *c = &exchange_cases[i];

		/* Every flush succeeds; that of the song's folder fails; that of the
		 * other's. */
		for (flush = 0; flush < 3; flush++) {
			g_autoptr(GError) error = NULL;
			AxisVolumeExchange found;
			Program program = { .path = c->at_song ? song : other, .act = c->act };
			gboolean synced = flush != 0;
			gboolean ok;
			guint64 back;
			guint64 old;

			g_test_message("%s, %s, flush %u", parts != NULL ? "recycled" : "swap back", c->name, flush);
			(void)g_unlink(song);
			(void)g_unlink(other);
			axis_test_storage_write(song, "the new file");
			axis_test_storage_write(other, "the original");
			back = inode_of(other);
			old = inode_of(song);
			program.back = back;
			program.old = old;
			axis_volume_write_test_exchange_hook(program_before, &program);
			axis_volume_write_test_exchanged_hook(program_after, &program);
			if (flush != 0)
				axis_volume_write_test_fail_sync_of(inode_of(flush == 1 ? folder_path : other_folder));
			ok = parts != NULL ?
				axis_volume_write_exchange_recycled(guard, parts, back, folder, SONG, old, &found, &synced, &error) :
				axis_volume_write_swap_back(guard, folder, SONG_TEMP, back, SONG, old, &found, &synced, &error);
			axis_volume_write_test_fail_sync_of(0);
			axis_volume_write_test_exchange_hook(NULL, NULL);
			axis_volume_write_test_exchanged_hook(NULL, NULL);
			g_assert_false(is_open(back));
			g_assert_false(is_open(old));
			g_assert_false(ok);
			g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED);
			if (strstr(error->message, c->says) == NULL)
				g_error("%s: it says: %s", c->name, error->message);
			/* What it says of the two names is what is there. */
			g_assert_cmpuint(maybe_inode(song), ==, held_inode(c->song, &program, back, old));
			g_assert_cmpuint(maybe_inode(other), ==, held_inode(c->other, &program, back, old));
			g_assert_cmpuint(found.name_ino, ==, maybe_inode(song));
			g_assert_cmpuint(found.other_ino, ==, maybe_inode(other));
			g_assert_cmpint(found.state, ==, c->state);
			g_assert_cmpint(found.name_matched, ==, c->song_matched);
			g_assert_cmpint(found.other_matched, ==, c->other_matched);
			g_assert_cmpint(synced, ==, flush == 0);
		}
	}
	close(folder);
}

/* V3: the exchange of a written file with its original, taken back. */
static void
test_swap_back(Fixture *fx, gconstpointer data)
{
	const gchar *const where[] = { "Movies", "Movie (2001)", NULL };
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *song = NULL;
	g_autofree gchar *temp = NULL;
	g_autofree gchar *name = NULL;
	AxisVolumeExchange found;
	gboolean synced = FALSE;
	guint64 original;
	guint64 written;
	gint folder;

	(void)data;
	if (fx->t == NULL)
		return;
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*could not be flushed*");
	song = in_folder(fx, SONG);
	temp = in_folder(fx, SONG_TEMP);
	axis_test_storage_write(song, "the original");
	axis_test_storage_write(temp, "the new file");
	original = inode_of(song);
	written = inode_of(temp);
	guard = guard_of(fx);
	folder = open_dir(guard, FOLDER);
	g_assert_true(axis_volume_write_retire(guard, folder, SONG, original, where, 0700, AXIS_VOLUME_RETIRE_LINK, &name,
		&error));
	g_assert_true(axis_volume_write_swap_synced(guard, folder, SONG_TEMP, written, SONG, original, &synced, &error));
	g_assert_no_error(error);
	assert_holds(fx, SONG, "the new file");

	/* The swap itself refuses it: the new file has one name. */
	assert_refused(axis_volume_write_swap_synced(guard, folder, SONG_TEMP, original, SONG, written, &synced, &error),
		&error, AXIS_STORAGE_ERROR_NOT_CONTAINED);
	/* Names it does not take, and files that are not the ones recorded. */
	assert_refused(axis_volume_write_swap_back(guard, folder, SONG, original, SONG, written, NULL, NULL, &error), &error,
		AXIS_STORAGE_ERROR_INVALID);
	assert_refused(axis_volume_write_swap_back(guard, folder, SONG_TEMP, original, OTHER_FILE, written, NULL, NULL,
		&error), &error, AXIS_STORAGE_ERROR_INVALID);
	assert_refused(axis_volume_write_swap_back(guard, folder, SONG_TEMP, original, SONG, 0, NULL, NULL, &error), &error,
		AXIS_STORAGE_ERROR_INVALID);
	assert_refused(axis_volume_write_swap_back(guard, folder, SONG_TEMP, original, SONG, original, NULL, NULL, &error),
		&error, AXIS_STORAGE_ERROR_INVALID);
	axis_volume_write_test_exchange_hook(no_exchange, NULL);
	assert_refused(axis_volume_write_swap_back(guard, folder, SONG_TEMP, inode_of(fx->source), SONG, written, NULL, NULL,
		&error), &error, AXIS_STORAGE_ERROR_NOT_CONTAINED);
	synced = TRUE;
	memset(&found, 0xff, sizeof(found));
	assert_refused(axis_volume_write_swap_back(guard, folder, SONG_TEMP, original, SONG, inode_of(fx->source), &found,
		&synced, &error), &error, AXIS_STORAGE_ERROR_NOT_CONTAINED);
	g_assert_cmpint(found.state, ==, AXIS_VOLUME_EXCHANGE_NONE);
	axis_volume_write_test_exchange_hook(NULL, NULL);
	g_assert_false(synced);
	assert_holds(fx, SONG, "the new file");
	assert_holds(fx, SONG_TEMP, "the original");

	/* Back, and once more with a flush that fails: said. */
	g_assert_true(axis_volume_write_swap_back(guard, folder, SONG_TEMP, original, SONG, written, &found, &synced,
		&error));
	g_assert_no_error(error);
	g_assert_true(synced);
	g_assert_cmpint(found.state, ==, AXIS_VOLUME_EXCHANGE_DONE);
	g_assert_true(found.name_matched && found.other_matched);
	g_assert_cmpuint(found.name_ino, ==, original);
	g_assert_cmpuint(found.other_ino, ==, written);
	g_assert_cmpuint(inode_of(song), ==, original);
	g_assert_cmpuint(inode_of(temp), ==, written);
	axis_volume_write_test_fail_publish_sync(TRUE);
	g_assert_true(axis_volume_write_swap_back(guard, folder, SONG_TEMP, written, SONG, original, NULL, &synced, &error));
	axis_volume_write_test_fail_publish_sync(FALSE);
	g_assert_no_error(error);
	g_assert_false(synced);
	assert_holds(fx, SONG, "the new file");

	/* Another program's file takes the song's name just before: exchanged
	 * back, so that it keeps that name. */
	synced = FALSE;
	axis_volume_write_test_exchange_hook(replace_before_exchange, song);
	assert_refused(axis_volume_write_swap_back(guard, folder, SONG_TEMP, original, SONG, written, NULL, &synced, &error),
		&error, AXIS_STORAGE_ERROR_NOT_CONTAINED);
	g_assert_true(synced);
	assert_holds(fx, SONG, "another program's");
	assert_holds(fx, SONG_TEMP, "the original");
	/* The same at the temporary name. */
	axis_volume_write_test_exchange_hook(replace_before_exchange, temp);
	assert_refused(axis_volume_write_swap_back(guard, folder, SONG_TEMP, original, SONG, inode_of(song), NULL, NULL,
		&error), &error, AXIS_STORAGE_ERROR_NOT_CONTAINED);
	axis_volume_write_test_exchange_hook(NULL, NULL);
	assert_holds(fx, SONG, "another program's");
	assert_holds(fx, SONG_TEMP, "another program's");
	close(folder);
	exchange_cases_run(fx, guard, NULL, song, temp);
}

/* V4: a recycled file and the library's file that took its place, exchanged
 * across folders. */
static void
test_exchange_recycled(Fixture *fx, gconstpointer data)
{
	const gchar *parts[] = { AXIS_VOLUME_RECYCLE_DIR, "Movies", "Movie (2001)", SONG, NULL };
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *song = NULL;
	g_autofree gchar *place = NULL;
	g_autofree gchar *recycled = NULL;
	g_autofree gchar *folder_path = NULL;
	gboolean synced = FALSE;
	guint64 original;
	guint64 written;
	gint folder;
	guint i;

	(void)data;
	if (fx->t == NULL)
		return;
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*could not be flushed*");
	song = in_folder(fx, SONG);
	folder_path = g_build_filename(fx->disk, FOLDER, NULL);
	place = g_build_filename(fx->disk, AXIS_VOLUME_RECYCLE_DIR, FOLDER, NULL);
	recycled = g_build_filename(place, SONG, NULL);
	axis_test_storage_mkdir(place);
	axis_test_storage_write(song, "the new file");
	axis_test_storage_write(recycled, "the original");
	original = inode_of(recycled);
	written = inode_of(song);
	guard = guard_of(fx);
	folder = open_dir(guard, FOLDER);

	/* Either inode not the one recorded, before anything moves. */
	axis_volume_write_test_exchange_hook(no_exchange, NULL);
	assert_refused(axis_volume_write_exchange_recycled(guard, parts, inode_of(fx->source), folder, SONG, written, NULL,
		NULL, &error), &error, AXIS_STORAGE_ERROR_NOT_CONTAINED);
	synced = TRUE;
	assert_refused(axis_volume_write_exchange_recycled(guard, parts, original, folder, SONG, inode_of(fx->source),
		NULL, &synced, &error), &error, AXIS_STORAGE_ERROR_NOT_CONTAINED);
	g_assert_false(synced);
	assert_refused(axis_volume_write_exchange_recycled(guard, parts, original, folder, SONG_TEMP, written, NULL, NULL,
		&error), &error, AXIS_STORAGE_ERROR_INVALID);
	assert_refused(axis_volume_write_exchange_recycled(guard, parts, 0, folder, SONG, written, NULL, NULL,
		&error), &error, AXIS_STORAGE_ERROR_INVALID);
	/* Not a place in the recycle folder; nothing there. */
	parts[0] = "Movies";
	assert_refused(axis_volume_write_exchange_recycled(guard, parts, original, folder, SONG, written, NULL, NULL,
		&error), &error, AXIS_STORAGE_ERROR_INVALID);
	parts[0] = AXIS_VOLUME_RECYCLE_DIR;
	parts[2] = "Nothing (2003)";
	g_assert_false(axis_volume_write_exchange_recycled(guard, parts, original, folder, SONG, written, NULL, NULL,
		&error));
	g_assert_error(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
	g_clear_error(&error);
	parts[2] = "Movie (2001)";
	axis_volume_write_test_exchange_hook(NULL, NULL);
	g_assert_cmpuint(inode_of(song), ==, written);
	g_assert_cmpuint(inode_of(recycled), ==, original);

	/* Exchanged; and there and back with each folder's flush failing. */
	g_assert_true(axis_volume_write_exchange_recycled(guard, parts, original, folder, SONG, written, NULL, &synced,
		&error));
	g_assert_no_error(error);
	g_assert_true(synced);
	assert_holds(fx, SONG, "the original");
	g_assert_cmpuint(inode_of(recycled), ==, written);
	for (i = 0; i < 2; i++) {
		axis_volume_write_test_fail_sync_of(inode_of(i == 0 ? folder_path : place));
		synced = TRUE;
		g_assert_true(axis_volume_write_exchange_recycled(guard, parts, i == 0 ? written : original, folder, SONG,
			i == 0 ? original : written, NULL, &synced, &error));
		axis_volume_write_test_fail_sync_of(0);
		g_assert_no_error(error);
		g_assert_false(synced);
	}
	g_assert_cmpuint(inode_of(song), ==, original);

	/* Another program's file at either name just before: exchanged back. */
	axis_volume_write_test_exchange_hook(replace_before_exchange, song);
	assert_refused(axis_volume_write_exchange_recycled(guard, parts, written, folder, SONG, original, NULL, NULL,
		&error), &error, AXIS_STORAGE_ERROR_NOT_CONTAINED);
	assert_holds(fx, SONG, "another program's");
	g_assert_cmpuint(inode_of(recycled), ==, written);
	axis_volume_write_test_exchange_hook(replace_before_exchange, recycled);
	assert_refused(axis_volume_write_exchange_recycled(guard, parts, written, folder, SONG, inode_of(song), NULL, NULL,
		&error), &error, AXIS_STORAGE_ERROR_NOT_CONTAINED);
	axis_volume_write_test_exchange_hook(NULL, NULL);
	assert_holds(fx, SONG, "another program's");
	g_assert_cmpuint(inode_of(recycled), !=, written);
	close(folder);
	exchange_cases_run(fx, guard, parts, song, recycled);
}

/* ── Leases ─────────────────────────────────────────────────────── */

/* %FALSE (and the test skipped) where the test's own disk is on a filesystem
 * whose leases Fix tags would not rely on. */
static gboolean
lease_disk(AxisVolumeGuard *guard)
{
	if (axis_volume_lease_disk(guard))
		return TRUE;
	g_test_skip("the tests' folder is on a filesystem on which Fix tags takes no lease");
	return FALSE;
}

static gint
lease_song(
	AxisVolumeGuard *guard,
	const gchar     *name
){
	const gchar *parts[] = { "Movies", "Movie (2001)", NULL, NULL };
	g_autoptr(GError) error = NULL;
	AxisVolumeLeaseRefusal refusal;
	gint fd;

	parts[2] = name;
	fd = axis_volume_lease_open(guard, parts, NULL, &refusal, &error);
	g_assert_no_error(error);
	g_assert_cmpint(fd, >=, 0);
	g_assert_cmpint(refusal, ==, AXIS_VOLUME_LEASE_OK);
	g_assert_true(axis_volume_lease_held(fd));
	return fd;
}

typedef struct
{
	const gchar *path;
	gint         fd;
	gint         err;
	gint         done;
} Writer;

/* Another program that opens the song for writing. */
static gpointer
writer_thread(gpointer data)
{
	Writer *writer = data;

	writer->fd = open(writer->path, O_WRONLY | O_CLOEXEC);
	writer->err = errno;
	g_atomic_int_set(&writer->done, 1);
	return NULL;
}

/* Another program that writes into the song just before the lease. */
static void
write_before_lease(
	gint     fd,
	gpointer data
){
	gint writing = open(data, O_WRONLY | O_APPEND | O_CLOEXEC);

	(void)fd;
	g_assert_cmpint(writing, >=, 0);
	g_assert_cmpint(write(writing, " more", 5), ==, 5);
	close(writing);
}

/* What is opened, and what never is. */
static void
test_lease_open(Fixture *fx, gconstpointer data)
{
	const gchar *parts[] = { "Movies", "Movie (2001)", SONG, NULL };
	const gchar *const none[] = { NULL };
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *song = NULL;
	g_autofree gchar *linked = NULL;
	g_autofree gchar *linked_folder = NULL;
	g_autofree gchar *fifo = NULL;
	AxisVolumeLeaseRefusal refusal;
	struct stat st;
	gint flags;
	gint fd;
	guint i;

	(void)data;
	if (fx->t == NULL)
		return;
	guard = guard_of(fx);
	if (!lease_disk(guard))
		return;
	song = in_folder(fx, SONG);
	linked = in_folder(fx, "linked.mp3");
	linked_folder = g_build_filename(fx->disk, "Movies", "Linked", NULL);
	fifo = in_folder(fx, "fifo.mp3");
	axis_test_storage_write(song, "a song");
	g_assert_cmpint(symlink(SONG, linked), ==, 0);
	g_assert_cmpint(symlink("Movie (2001)", linked_folder), ==, 0);
	g_assert_cmpint(mkfifo(fifo, 0600), ==, 0);

	/* Read only, blocking, its access time left; and without O_NOATIME where
	 * the system refuses it. */
	for (i = 0; i < 2; i++) {
		axis_volume_lease_test_refuse_noatime(i == 1);
		fd = axis_volume_lease_open(guard, parts, &st, &refusal, &error);
		axis_volume_lease_test_refuse_noatime(FALSE);
		g_assert_no_error(error);
		g_assert_cmpint(fd, >=, 0);
		g_assert_cmpuint((guint64)st.st_ino, ==, inode_of(song));
		flags = fcntl(fd, F_GETFL);
		g_assert_cmpint(flags & O_ACCMODE, ==, O_RDONLY);
		g_assert_cmpint(flags & O_NONBLOCK, ==, 0);
		g_assert_true(((flags & O_NOATIME) != 0) == (i == 0));
		axis_volume_lease_close(fd);
	}
	g_assert_false(axis_volume_lease_held(-1));

	parts[2] = "linked.mp3";
	fd = axis_volume_lease_open(guard, parts, NULL, &refusal, &error);
	assert_refused(fd >= 0, &error, AXIS_STORAGE_ERROR_NOT_CONTAINED);
	parts[2] = "fifo.mp3";
	fd = axis_volume_lease_open(guard, parts, NULL, &refusal, &error);
	assert_refused(fd >= 0, &error, AXIS_STORAGE_ERROR_NOT_CONTAINED);
	parts[2] = SONG;
	parts[1] = "Linked";
	fd = axis_volume_lease_open(guard, parts, NULL, &refusal, &error);
	assert_refused(fd >= 0, &error, AXIS_STORAGE_ERROR_NOT_CONTAINED);
	parts[1] = "..";
	fd = axis_volume_lease_open(guard, parts, NULL, &refusal, &error);
	assert_refused(fd >= 0, &error, AXIS_STORAGE_ERROR_INVALID);
	parts[1] = "Movie (2001)";
	fd = axis_volume_lease_open(guard, none, NULL, &refusal, &error);
	assert_refused(fd >= 0, &error, AXIS_STORAGE_ERROR_INVALID);
	parts[2] = "nothing.mp3";
	fd = axis_volume_lease_open(guard, parts, NULL, &refusal, &error);
	g_assert_cmpint(fd, <, 0);
	g_assert_error(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
	g_clear_error(&error);
	g_assert_cmpint(refusal, ==, AXIS_VOLUME_LEASE_OK);

	/* A program has it open for writing: busy, until it closes it. */
	{
		gint writing = open(song, O_WRONLY | O_CLOEXEC);

		g_assert_cmpint(writing, >=, 0);
		parts[2] = SONG;
		fd = axis_volume_lease_open(guard, parts, NULL, &refusal, &error);
		g_assert_cmpint(fd, <, 0);
		g_assert_error(error, G_IO_ERROR, G_IO_ERROR_BUSY);
		g_clear_error(&error);
		g_assert_cmpint(refusal, ==, AXIS_VOLUME_LEASE_BUSY);
		g_assert_cmpstr(axis_volume_lease_refusal_name(refusal), ==, "busy");
		close(writing);
		axis_volume_lease_close(lease_song(guard, SONG));
	}
	/* So is one that another program has a lease for writing on: refused at
	 * once, and not waited for. */
	{
		gint theirs = open(song, O_RDWR | O_CLOEXEC);

		g_assert_cmpint(theirs, >=, 0);
		/* (Its break would send this process SIGIO.) */
		g_assert_cmpint(fcntl(theirs, F_SETSIG, SIGURG), ==, 0);
		g_assert_cmpint(fcntl(theirs, F_SETLEASE, F_WRLCK), ==, 0);
		fd = axis_volume_lease_open(guard, parts, NULL, &refusal, &error);
		g_assert_cmpint(fd, <, 0);
		g_assert_error(error, G_IO_ERROR, G_IO_ERROR_BUSY);
		g_clear_error(&error);
		g_assert_cmpint(refusal, ==, AXIS_VOLUME_LEASE_BUSY);
		g_assert_cmpint(fcntl(theirs, F_SETLEASE, F_UNLCK), ==, 0);
		close(theirs);
	}
	/* The file as it is under the lease, not as it was before it: a program
	 * wrote into it just before. */
	{
		gint64 size;

		g_assert_cmpint(stat(song, &st), ==, 0);
		size = st.st_size;
		axis_volume_lease_test_hook(write_before_lease, song);
		fd = axis_volume_lease_open(guard, parts, &st, &refusal, &error);
		axis_volume_lease_test_hook(NULL, NULL);
		g_assert_no_error(error);
		g_assert_cmpint(fd, >=, 0);
		g_assert_cmpint(st.st_size, ==, size + 5);
		axis_volume_lease_close(fd);
	}
	/* One name is one name: a path inside one is not taken apart, by which a
	 * link in its middle would be followed. */
	{
		const gchar *const inside[] = { "Movies/Linked", SONG, NULL };
		const gchar *const empty[] = { "Movies", "", SONG, NULL };

		fd = axis_volume_lease_open(guard, inside, NULL, &refusal, &error);
		assert_refused(fd >= 0, &error, AXIS_STORAGE_ERROR_INVALID);
		fd = axis_volume_lease_open(guard, empty, NULL, &refusal, &error);
		assert_refused(fd >= 0, &error, AXIS_STORAGE_ERROR_INVALID);
	}
	/* A filesystem that is not on the list (an overlay, FUSE), whatever lease
	 * it would give: none is taken (the real overlay is /storage/lease/overlay). */
	{
		static const guint32 others[] = { 0x794c7630, 0x65735546 };

		for (i = 0; i < G_N_ELEMENTS(others); i++) {
			axis_volume_lease_test_fs_type(others[i]);
			fd = axis_volume_lease_open(guard, parts, NULL, &refusal, &error);
			g_assert_false(axis_volume_lease_disk(guard));
			axis_volume_lease_test_fs_type(0);
			g_assert_cmpint(fd, <, 0);
			g_assert_error(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
			g_clear_error(&error);
			g_assert_cmpint(refusal, ==, AXIS_VOLUME_LEASE_NOT_SUPPORTED);
		}
		axis_volume_lease_close(lease_song(guard, SONG));
	}
	/* The volume proven again: not through a guard whose disk went. */
	replace_disk(fx, REPLACE_RENAME, TRUE);
	fd = axis_volume_lease_open(guard, parts, NULL, &refusal, &error);
	g_assert_cmpint(fd, <, 0);
	g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_UNAVAILABLE);
	restore_disk(fx, REPLACE_RENAME);
}

/* The leases are kept through everything Axis itself does to the two files,
 * and a program that then opens the song by another name waits until the
 * lease is given back. */
static void
test_lease_writer_waits(Fixture *fx, gconstpointer data)
{
	const gchar *const where[] = { "Movies", "Movie (2001)", NULL };
	const gchar *parts[] = { AXIS_VOLUME_RECYCLE_DIR, "Movies", "Movie (2001)", SONG, NULL };
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *song = NULL;
	g_autofree gchar *temp = NULL;
	g_autofree gchar *other = NULL;
	g_autofree gchar *name = NULL;
	GThread *thread;
	Writer writer;
	guint64 original;
	guint64 written;
	gint folder;
	gint o;
	gint w;
	guint i;

	(void)data;
	if (fx->t == NULL)
		return;
	guard = guard_of(fx);
	if (!lease_disk(guard))
		return;
	song = in_folder(fx, SONG);
	temp = in_folder(fx, SONG_TEMP);
	other = g_build_filename(fx->disk, "Movies", "The same song.mp3", NULL);
	axis_test_storage_write(song, "the original");
	axis_test_storage_write(temp, "the new file");
	original = inode_of(song);
	written = inode_of(temp);
	folder = open_dir(guard, FOLDER);
	o = lease_song(guard, SONG);
	w = lease_song(guard, SONG_TEMP);

#define BOTH_HELD(did) \
	G_STMT_START { \
		g_assert_no_error(error); \
		if (!axis_volume_lease_held(o) || !axis_volume_lease_held(w)) \
			g_error("a lease was lost by %s", did); \
	} G_STMT_END

	g_assert_cmpint(fchmod(w, 0640), ==, 0);
	BOTH_HELD("fchmod()");
	if (fsetxattr(w, "user.axis-test", "1", 1, 0) != 0) {
		g_assert_cmpint(errno, ==, ENOTSUP);
		g_test_message("not shown here: this filesystem has no attributes of the namespace user");
	}
	BOTH_HELD("fsetxattr()");
	g_assert_cmpint(fchown(w, getuid(), getgid()), ==, 0);
	BOTH_HELD("fchown()");
	g_assert_cmpint(fsync(w), ==, 0);
	BOTH_HELD("fsync()");
	g_assert_true(axis_volume_write_retire_synced(guard, folder, SONG, original, where, 0700, AXIS_VOLUME_RETIRE_LINK,
		&name, NULL, &error));
	BOTH_HELD("the link into the recycle folder");
	g_assert_true(axis_volume_write_swap_synced(guard, folder, SONG_TEMP, written, SONG, original, NULL, &error));
	BOTH_HELD("the exchange");
	g_assert_true(axis_volume_write_swap_back(guard, folder, SONG_TEMP, original, SONG, written, NULL, NULL, &error));
	BOTH_HELD("the exchange back");
	g_assert_true(axis_volume_write_swap_synced(guard, folder, SONG_TEMP, written, SONG, original, NULL, &error));
	g_assert_true(axis_volume_write_unlink_temp(guard, folder, SONG_TEMP, original, FALSE, NULL, &error));
	BOTH_HELD("the removal of the original's temporary name");
	g_assert_true(axis_volume_write_exchange_recycled(guard, parts, original, folder, SONG, written, NULL, NULL,
		&error));
	BOTH_HELD("the exchange with the recycled file");
	g_assert_cmpint(link(song, other), ==, 0);
	g_assert_cmpint(g_rename(song, temp), ==, 0);
	g_assert_cmpint(g_rename(other, song), ==, 0);
	g_assert_true(axis_volume_write_unlink_temp_beside(guard, folder, SONG_TEMP, original, folder, SONG, NULL, &error));
	BOTH_HELD("the removal of a temporary name");
	/* The new file's last name. */
	{
		g_autofree gchar *recycled = g_build_filename(fx->disk, AXIS_VOLUME_RECYCLE_DIR, FOLDER, SONG, NULL);

		g_assert_cmpint(g_unlink(recycled), ==, 0);
		BOTH_HELD("the removal of a last name");
	}
#undef BOTH_HELD
	axis_volume_lease_close(w);

	/* A writer, by another name. */
	g_assert_cmpint(link(song, other), ==, 0);
	g_assert_true(axis_volume_lease_held(o));
	memset(&writer, 0, sizeof(writer));
	writer.path = other;
	thread = g_thread_new("writer", writer_thread, &writer);
	for (i = 0; i < 1000 && axis_volume_lease_held(o); i++)
		g_usleep(10 * 1000);
	g_assert_false(axis_volume_lease_held(o));
	g_usleep(200 * 1000);
	g_assert_cmpint(g_atomic_int_get(&writer.done), ==, 0);
	axis_volume_lease_close(o);
	g_thread_join(thread);
	if (writer.fd < 0)
		g_error("the writer was refused: %s", g_strerror(writer.err));
	g_assert_cmpint(write(writer.fd, "THE", 3), ==, 3);
	close(writer.fd);
	assert_holds(fx, SONG, "THE original");
	close(folder);
}

/* An open with O_NONBLOCK does not wait: it is refused, and the holder is
 * told; an open for reading is not held off. */
static void
test_lease_nonblock(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autofree gchar *song = NULL;
	gint lease;
	gint fd;

	(void)data;
	if (fx->t == NULL)
		return;
	guard = guard_of(fx);
	if (!lease_disk(guard))
		return;
	song = in_folder(fx, SONG);
	axis_test_storage_write(song, "a song");
	lease = lease_song(guard, SONG);
	fd = open(song, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	g_assert_cmpint(fd, >=, 0);
	close(fd);
	g_assert_true(axis_volume_lease_held(lease));
	fd = open(song, O_WRONLY | O_NONBLOCK | O_CLOEXEC);
	g_assert_cmpint(fd, <, 0);
	g_assert_cmpint(errno, ==, EWOULDBLOCK);
	g_assert_false(axis_volume_lease_held(lease));
	axis_volume_lease_close(lease);
	fd = open(song, O_WRONLY | O_NONBLOCK | O_CLOEXEC);
	g_assert_cmpint(fd, >=, 0);
	close(fd);
}

/* A program that Axis starts while it holds a lease does not keep the lease
 * once Axis is gone; and Axis gives a lease back though a copy of its
 * descriptor is open (a child between its fork and its exec). */
static void
test_lease_cloexec(Fixture *fx, gconstpointer data)
{
	gchar *argv[] = { (gchar *)"sleep", (gchar *)"60", NULL };
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *song = NULL;
	gint status = 0;
	gint lease;
	gint copy;
	gint err;
	gint fd;
	GPid pid;

	(void)data;
	if (fx->t == NULL)
		return;
	guard = guard_of(fx);
	if (!lease_disk(guard))
		return;
	song = in_folder(fx, SONG);
	axis_test_storage_write(song, "a song");
	lease = lease_song(guard, SONG);
	g_assert_true(g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_LEAVE_DESCRIPTORS_OPEN |
		G_SPAWN_DO_NOT_REAP_CHILD, NULL, NULL, &pid, &error));
	g_assert_no_error(error);
	/* As a crash does: closed, and not given back. */
	close(lease);
	fd = open(song, O_WRONLY | O_NONBLOCK | O_CLOEXEC);
	err = errno;
	g_assert_cmpint(kill(pid, SIGKILL), ==, 0);
	g_assert_cmpint(waitpid(pid, &status, 0), ==, pid);
	g_spawn_close_pid(pid);
	if (fd < 0)
		g_error("the child kept the lease: %s", g_strerror(err));
	close(fd);

	lease = lease_song(guard, SONG);
	copy = dup(lease);
	g_assert_cmpint(copy, >=, 0);
	axis_volume_lease_close(lease);
	fd = open(song, O_WRONLY | O_NONBLOCK | O_CLOEXEC);
	g_assert_cmpint(fd, >=, 0);
	close(fd);
	close(copy);
}

static volatile sig_atomic_t got_io;
static volatile sig_atomic_t got_urg;

static void
count_signal(int number)
{
	if (number == SIGIO)
		got_io++;
	else
		got_urg++;
}

static void
signal_before_lease(
	gint     fd,
	gpointer data
){
	*(gint *)data = fcntl(fd, F_GETSIG);
	g_assert_cmpint(fcntl(fd, F_GETLEASE), ==, F_UNLCK);
}

/* A break sends SIGURG, which does nothing by default, and never SIGIO,
 * which would end the daemon; it is chosen before the lease is taken. */
static void
test_lease_break_signal(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autofree gchar *song = NULL;
	struct sigaction count;
	struct sigaction io;
	struct sigaction urg;
	gint before = -1;
	gint lease;
	guint i;

	(void)data;
	if (fx->t == NULL)
		return;
	guard = guard_of(fx);
	if (!lease_disk(guard))
		return;
	song = in_folder(fx, SONG);
	axis_test_storage_write(song, "a song");
	memset(&count, 0, sizeof(count));
	count.sa_handler = count_signal;
	count.sa_flags = SA_RESTART;
	got_io = 0;
	got_urg = 0;
	g_assert_cmpint(sigaction(SIGIO, &count, &io), ==, 0);
	g_assert_cmpint(sigaction(SIGURG, &count, &urg), ==, 0);
	/* (Nothing in this process has a handler of it.) */
	g_assert_true(urg.sa_handler == SIG_DFL);
	axis_volume_lease_test_hook(signal_before_lease, &before);
	lease = lease_song(guard, SONG);
	axis_volume_lease_test_hook(NULL, NULL);
	g_assert_cmpint(open(song, O_WRONLY | O_NONBLOCK | O_CLOEXEC), <, 0);
	for (i = 0; i < 1000 && got_io + got_urg == 0; i++)
		g_usleep(10 * 1000);
	g_assert_cmpint(sigaction(SIGIO, &io, NULL), ==, 0);
	g_assert_cmpint(sigaction(SIGURG, &urg, NULL), ==, 0);
	axis_volume_lease_close(lease);
	g_assert_cmpint(got_io, ==, 0);
	g_assert_cmpint(got_urg, ==, 1);
	g_assert_cmpint(before, ==, SIGURG);
}

/* The filesystems of Fix tags' scope, and no other. */
static void
test_lease_disk(Fixture *fx, gconstpointer data)
{
	static const struct {
		const gchar *name;
		guint64      type;
		gboolean     held;
	} types[] = {
		{ "ext2, ext3 and ext4", 0xef53, TRUE },
		{ "XFS", 0x58465342, TRUE },
		{ "Btrfs", 0x9123683e, TRUE },
		{ "tmpfs", 0x01021994, TRUE },
		{ "FUSE (mergerfs, ntfs-3g, fuse2fs)", 0x65735546, FALSE },
		{ "NFS", 0x6969, FALSE },
		{ "CIFS", 0xff534d42, FALSE },
		{ "SMB 2", 0xfe534d42, FALSE },
		{ "ZFS", 0x2fc12fc1, FALSE },
		{ "exFAT", 0x2011bab0, FALSE },
		{ "FAT", 0x4d44, FALSE },
		{ "NTFS", 0x5346544e, FALSE },
		{ "ntfs3", 0x7366746e, FALSE },
		{ "F2FS", 0xf2f52010, FALSE },
		{ "overlay", 0x794c7630, FALSE },
		{ "nothing", 0, FALSE }
	};
	g_autoptr(AxisVolumeGuard) guard = NULL;
	AxisStorageFsInfo info;
	gint err = 0;
	guint i;

	(void)data;
	for (i = 0; i < G_N_ELEMENTS(types); i++) {
		if (axis_volume_lease_fs_type(types[i].type) != types[i].held)
			g_error("%s is taken for the other kind", types[i].name);
	}
	if (fx->t == NULL)
		return;
	guard = guard_of(fx);
	g_assert_true(axis_storage_fs_info(axis_volume_guard_get_fd(guard), &info, &err));
	g_assert_true(axis_volume_lease_disk(guard) == axis_volume_lease_fs_type(info.magic));
}

#define NO_OVERLAY "no overlay can be mounted here"

/* An overlay gives a lease, and a program that opens the file by its path in
 * the upper folder is not held off by it: no lease is taken there. */
static void
overlay_body(void)
{
	const gchar *const parts[] = { "Movies", "Movie (2001)", MOVIE, NULL };
	g_autoptr(GError) error = NULL;
	AxisVolumeLeaseRefusal refusal = AXIS_VOLUME_LEASE_OK;
	Fixture fx;
	gint fd;

	{
		g_autofree gchar *layers = g_dir_make_tmp("axis-overlay-XXXXXX", NULL);
		g_autofree gchar *where = NULL;
		gint rc;

		g_assert_nonnull(layers);
		mount_tmpfs(layers);
		where = g_build_filename(layers, "merged", NULL);
		axis_test_storage_mkdir(where);
		rc = mount_overlay(where, layers);
		if (rc == 0)
			g_assert_cmpint(umount2(where, MNT_DETACH), ==, 0);
		g_assert_cmpint(umount2(layers, MNT_DETACH), ==, 0);
		g_assert_cmpint(g_rmdir(layers), ==, 0);
		if (rc != 0) {
			g_print(NO_OVERLAY "\n");
			return;
		}
	}
	fixture_setup(&fx, GINT_TO_POINTER(DISK_OVERLAY));
	g_assert_nonnull(fx.t);
	{
		g_autoptr(AxisVolumeGuard) guard = guard_of(&fx);

		g_assert_false(axis_volume_lease_disk(guard));
		fd = axis_volume_lease_open(guard, parts, NULL, &refusal, &error);
		g_assert_cmpint(fd, <, 0);
		g_assert_error(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
		g_assert_cmpint(refusal, ==, AXIS_VOLUME_LEASE_NOT_SUPPORTED);
	}
	fixture_teardown(&fx, NULL);
	g_print("a lease on an overlay: refused\n");
}

static void
test_lease_overlay(void)
{
	if (g_test_subprocess()) {
		enter_namespace();
		overlay_body();
		return;
	}
	if (!namespaces_available()) {
		g_test_skip("unprivileged user and mount namespaces are not available here");
		return;
	}
	if (g_getenv("AXIS_TEST_DATABASE_URL") == NULL && g_strcmp0(g_getenv("AXIS_SKIP_DB_TESTS"), "1") == 0) {
		g_test_skip("AXIS_SKIP_DB_TESTS=1");
		return;
	}
	/* (Its line says whether an overlay could be mounted.) */
	g_test_trap_subprocess(NULL, 60 * G_USEC_PER_SEC,
		G_TEST_SUBPROCESS_INHERIT_STDERR | G_TEST_SUBPROCESS_INHERIT_STDOUT);
	g_test_trap_assert_passed();
}

/* A file that every system has, and that another user than the tests' owns. */
#define FOREIGN_FILE "/etc/passwd"

static void
assert_not_owner(void)
{
	g_autoptr(GError) error = NULL;
	AxisVolumeLeaseRefusal refusal = AXIS_VOLUME_LEASE_OK;
	gint fd = open(FOREIGN_FILE, O_RDONLY | O_CLOEXEC);

	g_assert_cmpint(fd, >=, 0);
	g_assert_false(axis_volume_lease_take(fd, &refusal, &error));
	g_assert_error(error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED);
	g_assert_cmpstr(axis_volume_lease_refusal_name(refusal), ==, "not_owner");
	g_assert_false(axis_volume_lease_held(fd));
	close(fd);
}

/* Another owner's file: refused, also for root in a user namespace, with
 * every capability there, since the kernel looks for CAP_LEASE in the
 * host's. */
static void
test_lease_not_owner(void)
{
	AxisStorageFsInfo info;
	struct stat st;
	gint err = 0;
	gint fd;

	if (g_test_subprocess()) {
		enter_namespace();
		g_assert_cmpuint(geteuid(), ==, 0);
		assert_not_owner();
		g_print("root of a namespace: refused\n");
		return;
	}
	fd = open(FOREIGN_FILE, O_RDONLY | O_CLOEXEC);
	if (fd < 0 || fstat(fd, &st) != 0 || !axis_storage_fs_info(fd, &info, &err)) {
		g_test_skip("there is no " FOREIGN_FILE " here");
		if (fd >= 0)
			close(fd);
		return;
	}
	close(fd);
	if (geteuid() == 0 || st.st_uid == geteuid()) {
		g_test_skip("the tests run as root, or as the owner of " FOREIGN_FILE);
		return;
	}
	if (!axis_volume_lease_fs_type(info.magic)) {
		g_test_skip(FOREIGN_FILE " is on a filesystem on which Fix tags takes no lease");
		return;
	}
	assert_not_owner();
	if (!namespaces_available()) {
		g_test_message("not shown here: unprivileged user namespaces are not available");
		return;
	}
	g_test_trap_subprocess(NULL, 60 * G_USEC_PER_SEC, G_TEST_SUBPROCESS_INHERIT_STDERR);
	g_test_trap_assert_passed();
	g_test_trap_assert_stdout("*root of a namespace: refused*");
}

/* ── An album's files and folders moved (add-music-module, stage 8) ── */

#define SHELF       "Movies"
#define ALBUM_OLD   "Copperfen Nights"
#define ALBUM_NEW   "Copperfen Nights (2019)"

/* Its folder replaced by another just before the move. */
typedef struct
{
	gchar *path;
	gchar *away;
} Moving;

static void
replace_folder(gpointer data)
{
	const Moving *moving = data;

	axis_volume_write_test_moving_hook(NULL, NULL);
	g_assert_cmpint(rename(moving->path, moving->away), ==, 0);
	g_assert_cmpint(g_mkdir(moving->path, 0755), ==, 0);
}

static void
not_moved(gpointer data)
{
	(void)data;
	g_error("a folder that is not the one looked at was about to be moved");
}

/* Spec (music, "Renames are written down before they are made"): a folder moved
 * with all that is in it, by a rename that never replaces a name: not onto a
 * folder, even an empty one, nor onto a name like its own in other letters, nor
 * into itself; not another folder than the one looked at; and not at all while
 * storage is read-only. */
static void
test_move_folder(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *shelf = NULL;
	g_autofree gchar *from = NULL;
	g_autofree gchar *to = NULL;
	g_autofree gchar *song = NULL;
	g_autofree gchar *moved_song = NULL;
	g_autofree gchar *deep = NULL;
	g_autofree gchar *alike = NULL;
	g_autofree gchar *away = NULL;
	g_autofree gchar *other = NULL;
	struct stat before;
	struct stat after;
	guint64 ino;
	guint64 song_ino;
	gboolean synced = FALSE;
	gint parent;
	gint inside;

	if (fx->t == NULL)
		return;
	shelf = g_build_filename(fx->disk, SHELF, NULL);
	from = g_build_filename(shelf, ALBUM_OLD, NULL);
	to = g_build_filename(shelf, ALBUM_NEW, NULL);
	song = g_build_filename(from, "CD 1", "01.flac", NULL);
	moved_song = g_build_filename(to, "CD 1", "01.flac", NULL);
	deep = g_build_filename(from, "CD 1", NULL);
	alike = g_build_filename(shelf, "copperfen nights (2019)", NULL);
	away = g_build_filename(shelf, "Moved away", NULL);
	other = g_build_filename(shelf, "Another shelf", NULL);
	g_assert_cmpint(g_mkdir_with_parents(deep, 0755), ==, 0);
	g_assert_cmpint(g_mkdir(other, 0755), ==, 0);
	axis_test_storage_write(song, "the song");
	ino = inode_of(from);
	song_ino = inode_of(song);
	{
		g_autoptr(AxisVolumeGuard) guard = guard_of(fx);

		parent = open_dir(guard, SHELF);
		inside = open_dir(guard, SHELF "/" ALBUM_OLD "/CD 1");
		/* An empty folder has the name: a plain rename() would replace it. */
		g_assert_cmpint(g_mkdir(to, 0755), ==, 0);
		g_assert_false(axis_volume_write_move_folder(guard, parent, ALBUM_OLD, ino, parent, ALBUM_NEW, &synced, &error));
		g_assert_error(error, G_IO_ERROR, G_IO_ERROR_EXISTS);
		g_clear_error(&error);
		g_assert_false(synced);
		g_assert_cmpint(g_rmdir(to), ==, 0);
		/* A name like it. */
		g_assert_cmpint(g_mkdir(alike, 0755), ==, 0);
		g_assert_false(axis_volume_write_move_folder(guard, parent, ALBUM_OLD, ino, parent, ALBUM_NEW, NULL, &error));
		g_assert_error(error, G_IO_ERROR, G_IO_ERROR_EXISTS);
		g_clear_error(&error);
		g_assert_cmpint(g_rmdir(alike), ==, 0);
		/* Into itself, at any depth. */
		g_assert_false(axis_volume_write_move_folder(guard, parent, ALBUM_OLD, ino, inside, ALBUM_NEW, NULL, &error));
		g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID);
		g_clear_error(&error);
		/* Another folder than the one looked at; a file; names of Axis's. */
		axis_volume_write_test_moving_hook(not_moved, NULL);
		g_assert_false(axis_volume_write_move_folder(guard, parent, ALBUM_OLD, ino + 1, parent, ALBUM_NEW, NULL, &error));
		axis_volume_write_test_moving_hook(NULL, NULL);
		g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED);
		g_clear_error(&error);
		g_assert_false(axis_volume_write_move_folder(guard, inside, "01.flac", song_ino, parent, ALBUM_NEW, NULL, &error));
		g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED);
		g_clear_error(&error);
		g_assert_false(axis_volume_write_move_file(guard, parent, ALBUM_OLD, ino, parent, ALBUM_NEW, NULL, &error));
		g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED);
		g_clear_error(&error);
		g_assert_false(axis_volume_write_move_folder(guard, parent, ALBUM_OLD, ino, parent, AXIS_VOLUME_RECYCLE_DIR, NULL,
			&error));
		g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID);
		g_clear_error(&error);
		g_assert_false(axis_volume_write_move_folder(guard, parent, ALBUM_OLD, ino, parent, "../" ALBUM_NEW, NULL, &error));
		g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID);
		g_clear_error(&error);
		set_read_only(fx, TRUE);
		g_assert_false(axis_volume_write_move_folder(guard, parent, ALBUM_OLD, ino, parent, ALBUM_NEW, NULL, &error));
		g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_READ_ONLY);
		g_clear_error(&error);
		set_read_only(fx, FALSE);
		g_assert_cmpuint(inode_of(from), ==, ino);
		g_assert_false(g_file_test(to, G_FILE_TEST_EXISTS));
		close(parent);
		close(inside);
	}
	{
		g_autoptr(AxisVolumeGuard) guard = guard_of(fx);
		Moving moving = { from, away };

		/* Another folder took the name between the look and the rename: it has
		 * its name back, and neither is lost. */
		parent = open_dir(guard, SHELF);
		axis_volume_write_test_moving_hook(replace_folder, &moving);
		g_assert_false(axis_volume_write_move_folder(guard, parent, ALBUM_OLD, ino, parent, ALBUM_NEW, NULL, &error));
		axis_volume_write_test_moving_hook(NULL, NULL);
		g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED);
		g_clear_error(&error);
		g_assert_false(g_file_test(to, G_FILE_TEST_EXISTS));
		g_assert_true(g_file_test(from, G_FILE_TEST_IS_DIR));
		g_assert_cmpuint(inode_of(away), ==, ino);
		g_assert_cmpint(g_rmdir(from), ==, 0);
		g_assert_cmpint(rename(away, from), ==, 0);
		close(parent);
	}
	{
		g_autoptr(AxisVolumeGuard) guard = guard_of(fx);
		g_autofree gchar *content = NULL;
		gint elsewhere = open_dir(guard, SHELF "/Another shelf");

		parent = open_dir(guard, SHELF);
		g_assert_cmpint(lstat(song, &before), ==, 0);
		g_assert_true(axis_volume_write_move_folder(guard, parent, ALBUM_OLD, ino, parent, ALBUM_NEW, &synced, &error));
		g_assert_no_error(error);
		g_assert_true(synced);
		g_assert_false(g_file_test(from, G_FILE_TEST_EXISTS));
		g_assert_cmpuint(inode_of(to), ==, ino);
		g_assert_cmpint(lstat(moved_song, &after), ==, 0);
		g_assert_cmpuint(after.st_ino, ==, before.st_ino);
		g_assert_cmpint(mtime_of(&after), ==, mtime_of(&before));
		content = axis_test_storage_read(moved_song);
		g_assert_cmpstr(content, ==, "the song");
		/* Another parent, and a flush of the old one that fails is said. */
		axis_volume_write_test_fail_sync_of(inode_of(shelf));
		g_assert_true(axis_volume_write_move_folder(guard, parent, ALBUM_NEW, ino, elsewhere, ALBUM_OLD, &synced, &error));
		axis_volume_write_test_fail_sync_of(0);
		g_assert_no_error(error);
		g_assert_false(synced);
		/* Only the letters' case differs: its own old name is not in its way. */
		g_assert_true(axis_volume_write_move_folder(guard, elsewhere, ALBUM_OLD, ino, elsewhere, "copperfen nights", &synced,
			&error));
		g_assert_no_error(error);
		g_assert_true(synced);
		close(parent);
		close(elsewhere);
	}
}

/* Spec (the same requirement, "A disk without the rename"): where the
 * filesystem cannot rename without replacing, neither move does anything: no
 * link, no removal, no plain rename.  And a file is never moved onto another. */
static void
test_rename_noreplace_only(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *movie = NULL;
	g_autofree gchar *taken = NULL;
	g_autofree gchar *temp = NULL;
	g_autofree gchar *folder = NULL;
	g_autofree gchar *content = NULL;
	struct stat st;
	guint64 ino;
	guint64 folder_ino;
	nlink_t links;
	gboolean synced = FALSE;

	if (fx->t == NULL)
		return;
	movie = g_build_filename(fx->disk, FOLDER, MOVIE, NULL);
	taken = g_build_filename(fx->disk, FOLDER, "Taken.mkv", NULL);
	temp = g_build_filename(fx->disk, FOLDER, AXIS_VOLUME_TEMP_PREFIX "3000000000000000001", NULL);
	folder = g_build_filename(fx->disk, FOLDER, NULL);
	ino = inode_of(movie);
	folder_ino = inode_of(folder);
	g_assert_cmpint(lstat(movie, &st), ==, 0);
	links = st.st_nlink;
	axis_test_storage_write(taken, "another file of that name");
	{
		g_autoptr(AxisVolumeGuard) guard = guard_of(fx);
		g_autofree gchar *parent_path = g_path_get_dirname(FOLDER);
		g_autofree gchar *name = g_path_get_basename(FOLDER);
		gint dir = open_dir(guard, FOLDER);
		gint parent = open_dir(guard, parent_path);

		axis_volume_write_test_move_no_noreplace(TRUE);
		g_assert_false(axis_volume_write_move_file(guard, dir, MOVIE, ino, dir, "01 - Lantern Song.mkv", NULL, &error));
		g_assert_error(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
		g_assert_cmpstr(error->message, ==, "This disk cannot rename without replacing.");
		g_clear_error(&error);
		g_assert_false(axis_volume_write_move_folder(guard, parent, name, folder_ino, parent, "Renamed", NULL, &error));
		g_assert_error(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
		g_clear_error(&error);
		axis_volume_write_test_move_no_noreplace(FALSE);
		g_assert_cmpint(lstat(movie, &st), ==, 0);
		g_assert_cmpuint(st.st_nlink, ==, links);
		g_assert_cmpuint(inode_of(folder), ==, folder_ino);

		g_assert_false(axis_volume_write_move_file(guard, dir, MOVIE, ino, dir, "Taken.mkv", NULL, &error));
		g_assert_error(error, G_IO_ERROR, G_IO_ERROR_EXISTS);
		g_clear_error(&error);
		g_assert_false(axis_volume_write_move_file(guard, dir, MOVIE, ino, dir, "TAKEN.mkv", NULL, &error));
		g_assert_error(error, G_IO_ERROR, G_IO_ERROR_EXISTS);
		g_clear_error(&error);
		content = axis_test_storage_read(taken);
		g_assert_cmpstr(content, ==, "another file of that name");
		g_assert_cmpuint(inode_of(movie), ==, ino);
		/* To a temporary name, and on to its new one. */
		g_assert_true(axis_volume_write_move_file(guard, dir, MOVIE, ino, dir, AXIS_VOLUME_TEMP_PREFIX "3000000000000000001",
			&synced, &error));
		g_assert_no_error(error);
		g_assert_true(synced);
		g_assert_cmpuint(inode_of(temp), ==, ino);
		g_assert_true(axis_volume_write_move_file(guard, dir, AXIS_VOLUME_TEMP_PREFIX "3000000000000000001", ino, dir,
			"01 - Lantern Song.mkv", &synced, &error));
		g_assert_no_error(error);
		g_assert_false(g_file_test(movie, G_FILE_TEST_EXISTS));
		close(dir);
		close(parent);
	}
}

#define ADD(name, func) g_test_add("/storage/write/" name, Fixture, NULL, fixture_setup, func, fixture_teardown)
#define ADD_LEASE(name, func) g_test_add("/storage/lease/" name, Fixture, NULL, fixture_setup, func, fixture_teardown)

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	ADD("replaced-under-guard", test_replaced_under_guard);
	ADD("in-place", test_in_place);
	ADD("remove-folder", test_remove_folder);
	ADD("remove-surveyed", test_remove_surveyed);
	ADD("remove-empty-folder", test_remove_empty_folder);
	ADD("remove-file", test_remove_file);
	ADD("remove-since", test_remove_since);
	ADD("move-temp", test_move_temp);
	ADD("remove-moved", test_remove_moved);
	ADD("copy-source-changed", test_copy_source_changed);
	ADD("written-temp", test_written_temp);
	ADD("written-temp-codes", test_written_temp_codes);
	ADD("written-temp-music", test_written_temp_music);
	ADD("copy-changed-during-read-back", test_copy_changed_during_read_back);
	ADD("unlink-beside", test_unlink_beside);
	ADD("rename-and-restore", test_rename_and_restore);
	ADD("move-folder", test_move_folder);
	ADD("rename-noreplace-only", test_rename_noreplace_only);
	ADD("import-stage", test_import_stage);
	ADD("listed-name", test_listed_name);
	ADD("temp-mode", test_temp_mode);
	ADD("retire-flush-result", test_retire_flush_result);
	ADD("unlink-recycled-beside", test_unlink_recycled_beside);
	ADD("swap-back", test_swap_back);
	ADD("exchange-recycled", test_exchange_recycled);
	ADD_LEASE("open", test_lease_open);
	ADD_LEASE("writer-waits", test_lease_writer_waits);
	ADD_LEASE("nonblock", test_lease_nonblock);
	ADD_LEASE("cloexec", test_lease_cloexec);
	ADD_LEASE("break-signal", test_lease_break_signal);
	ADD_LEASE("disk", test_lease_disk);
	g_test_add_func("/storage/lease/not-owner", test_lease_not_owner);
	g_test_add_func("/storage/lease/overlay", test_lease_overlay);
	g_test_add_func("/storage/write/replaced-mounts", test_replaced_mounts);
	return g_test_run();
}
