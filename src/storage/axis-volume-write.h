/*
 * axis-volume-write.h - the only changes Axis makes to files on a volume
 * besides its marker, all through a write guard
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * This is the whole write surface of the daemon on a volume (the import
 * pipeline's, and the conversions' at the end of this file), in one place
 * so that it can be read in one place.  Every operation:
 *
 *  - takes a guard acquired with %AXIS_VOLUME_INTENT_WRITE, proves the
 *    volume again when it starts (axis_volume_guard_check(): the volume's
 *    path still leads to the directory the guard holds, the marker is the
 *    volume's, it is mounted read-write; a failure marks the guard failed)
 *    and asks axis_volume_guard_writable() before each change: nothing is
 *    written through a read guard, a guard whose check failed, a guard
 *    whose disk was swapped or unmounted after it was taken, or while
 *    "storage.read_only" is on (the default), and a filesystem that became
 *    read-only refuses by itself (EROFS);
 *  - works on directory descriptors that the guard handed out or that were
 *    opened beneath them here (each one checked to be on the guard's
 *    filesystem and mount), by name, with O_NOFOLLOW / AT_SYMLINK_NOFOLLOW:
 *    no path string is given to the system, no symbolic link is followed and
 *    no other filesystem is reached;
 *  - names only what it may: a temporary name is AXIS_VOLUME_TEMP_PREFIX and
 *    digits, created with O_EXCL (never an existing file); a final name is
 *    given by a rename that does not replace (RENAME_NOREPLACE, or a link
 *    and the removal of the temporary name where the filesystem has no
 *    such rename), except the swap below, that swap taken back and the
 *    exchange with a recycled file, which each exchange two names atomically
 *    after both were checked;
 *  - checks, before and after, that each name leads to the file (inode) the
 *    caller expects, and undoes what it did when it does not.
 *
 * What can be removed: a temporary name (when it still names the file
 * expected and another name of that file exists, unless the caller says the
 * file is a copy whose source is still there); an empty directory this run
 * created; a file in the volume's recycle folder whose inode and size are
 * the ones recorded, or a name there while the file's name in the library
 * leads to it (axis_volume_write_unlink_recycled_beside()); a file of the
 * work area by its name of Axis's and its
 * inode; and the leftover folder of a finished Usenet download after its
 * import, with what is in it (axis_volume_write_remove_folder(): the caller
 * decides that it is one, by the rules of import/axis-import-folder.c; an
 * album's only name by name, as a survey accounted for them,
 * axis_volume_write_remove_surveyed()), or
 * its one file when the client put it straight into the category's folder
 * (axis_volume_write_remove_file()); and, after a move across volumes, the
 * download's file whose verified copy is in the library
 * (axis_volume_write_remove_moved()).  A download's file is moved into the
 * library by a rename that never replaces a name
 * (axis_volume_write_move_temp(), and back with
 * axis_volume_write_move_back()).  A
 * file of the library is never removed: it can only be renamed (or, for an
 * upgrade or a conversion that keeps its name, hardlinked) into the recycle
 * folder of its own volume, given a new name in its own folder
 * (axis_volume_write_rename()), moved to another name on its volume, alone or
 * with its folder, where nothing has that name
 * (axis_volume_write_move_file(), axis_volume_write_move_folder()), or put back from the recycle folder at its
 * place (axis_volume_write_restore()), never over a name that is taken; or
 * exchanged with the recycled file whose place it took
 * (axis_volume_write_exchange_recycled()), so that both keep a name.
 *
 * Everything here blocks on the filesystem: call it from a job's thread.
 * Errors: %AXIS_STORAGE_ERROR_READ_ONLY and _UNAVAILABLE from the guard,
 * %AXIS_STORAGE_ERROR_NOT_CONTAINED for a link, another filesystem or
 * something that is not what was expected, %AXIS_STORAGE_ERROR_INVALID for a
 * name that is not allowed, %G_IO_ERROR_EXISTS for a final name that is
 * taken, %G_IO_ERROR_NOT_SUPPORTED for a swap the filesystem cannot make,
 * and other #GIOError codes from the system.
 */

#ifndef AXIS_VOLUME_WRITE_H
#define AXIS_VOLUME_WRITE_H

#include <gio/gio.h>
#include <glib.h>
#include <sys/stat.h>

#include "storage/axis-volume-guard.h"

G_BEGIN_DECLS

#define AXIS_VOLUME_TEMP_PREFIX  ".axis-partial-"
#define AXIS_VOLUME_RECYCLE_DIR  ".axis-recycle"
/* The conversions' work area, at the top of a volume (made with
 * axis_volume_write_mkdir()). */
#define AXIS_VOLUME_WORK_DIR     ".axis-work"

/* The EPUB copies of books' files of the MOBI family, at the top of a
 * volume (add-books-module, stage 2c). */
#define AXIS_VOLUME_CONVERTED_DIR ".axis-converted"

/* Whether @name is an EPUB copy's name: "<book_file id>-<conversion
 * id>.epub", each number 1 to 19 digits without a leading zero. */
gboolean
axis_volume_write_converted_name_valid(const gchar *name);

/* Whether @name is a work file of a run of a book's conversion:
 * ".axis-convert-<conversion id>-<token>-source", "-raw" or "-epub", the id
 * 1 to 19 digits without a leading zero, the token 32 lower-case
 * hexadecimal digits.  axis_volume_write_work_name_valid() takes them, and
 * axis_volume_write_temp_name_valid() does not. */
gboolean
axis_volume_write_book_convert_name_valid(const gchar *name);

/* Whether @name is a person's file claimed from an import folder while
 * Axis moves it (add-books-module, stage 3): ".axis-import-<item id>-<token>",
 * the id 1 to 19 digits without a leading zero, the token 32 lower-case
 * hexadecimal digits.  axis_volume_write_work_name_valid() takes them, and
 * the work area's tidy never removes one: the file is a person's. */
gboolean
axis_volume_write_import_claim_name_valid(const gchar *name);

/* Whether @name is a folder that a direct source's file is fetched into, in
 * the work area (add-books-module, stage 6): "direct-<fetch id>", the id 1
 * to 19 digits without a leading zero. */
gboolean
axis_volume_write_direct_name_valid(const gchar *name);

/* How such a folder's name begins. */
#define AXIS_VOLUME_DIRECT_PREFIX "direct-"

/* Whether @name is AXIS_VOLUME_TEMP_PREFIX followed by 1 to 20 digits. */
gboolean
axis_volume_write_temp_name_valid(const gchar *name);

/* Whether @name is a name of Axis's in a work area: an attempt's output
 * ("<1-19 digits>-<1-3 digits>.tmp"), a DVD title being assembled
 * ("disc-<1-19 digits>-<1-3 digits>.tmp"), one checked and imported from
 * the work area because its download is the disc folder itself (the same
 * with ".mkv") or a kept trial ("trial-<1-19 digits>.mkv" or ".mp4"),
 * numbers without a leading zero. */
gboolean
axis_volume_write_work_name_valid(const gchar *name);

/**
 * axis_volume_write_mkdir:
 * @guard: a write guard
 * @parent: a directory on the guard's filesystem (not consumed)
 * @name: one component (bytes; not "." or "..", no '/')
 * @mode: the mode a directory made here gets (set exactly, umask aside)
 * @created: (out) (optional): whether it was made now (else it existed)
 * @ino: (out) (optional): its inode
 *
 * Makes the directory @name in @parent unless it exists, and opens it.  An
 * existing entry that is not a directory, or a link, is refused.  Only a
 * directory made now gets @mode; an existing one is not touched.
 *
 * Returns: the directory (a descriptor the caller closes), or -1
 */
gint
axis_volume_write_mkdir(
	AxisVolumeGuard  *guard,
	gint              parent,
	const gchar      *name,
	guint             mode,
	gboolean         *created,
	guint64          *ino,
	GError          **error
);

/* axis_volume_write_mkdir(), saying in *@synced (optional) whether @parent
 * was flushed to the disk after a folder was made in it (%TRUE when none was
 * made): a caller that would delete something once a file is on the disk
 * below the new folder (a move across volumes) keeps it when not. */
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
);

/* axis_volume_write_mkdir_synced(), saying in *@listed (optional, transfer
 * full) the name that @parent lists for the folder: @name when it was made
 * now or is listed so, else the name that a disk that ignores case or
 * Unicode form found it by (axis_volume_write_listed_name()).  A caller
 * that records the folder's path records that name. */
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
);

/**
 * axis_volume_write_listed_name:
 * @parent: a directory
 * @name: the name a folder in @parent was opened by
 * @fd: that folder, open
 *
 * The name that @parent lists for the folder @fd.  That is @name on a disk
 * that keeps case; on one that ignores case or Unicode form (SMB, exFAT,
 * vfat, a folder with casefolding, a Mac's bind mount), opening "Ann
 * Example" finds a folder "ann example", and the index must hold the name
 * that the disk holds.  @name when the listing has it, or has no entry for
 * the folder.  Reads only.
 *
 * Returns: (transfer full): the name
 */
gchar *
axis_volume_write_listed_name(
	gint         parent,
	const gchar *name,
	gint         fd
);

/**
 * axis_volume_write_folded_entry:
 * @dir: a directory
 * @name: a name of one component
 *
 * (add-music-module, stage 1c.)  An entry of @dir that is @name in other
 * letters or another Unicode form ("01 - title.flac" beside "01 - Title.flac",
 * a name in NFD beside the same in NFC), and is not @name itself: on a disk
 * that keeps case the two would be two files, which a player or a share that
 * ignores case takes for one.  Reads only.
 *
 * Returns: (transfer full) (nullable): the entry's name, or %NULL for none
 */
gchar *
axis_volume_write_folded_entry(
	gint         dir,
	const gchar *name
);

/* Tests: while @on, making a folder acts as on a disk that ignores case: a
 * folder whose name differs from the one asked for only by the case of
 * ASCII letters is the one found and opened. */
void
axis_volume_write_test_fold_case(gboolean on);

/**
 * axis_volume_write_rmdir_created:
 * @ino: the inode axis_volume_write_mkdir() gave when it made it
 *
 * Removes a directory this run made, when it is still that directory and
 * empty (the system refuses to remove one that is not).  A directory that
 * is not empty, or not that one, is left, and that is not an error.
 *
 * Returns: %FALSE only when the guard refuses
 */
gboolean
axis_volume_write_rmdir_created(
	AxisVolumeGuard  *guard,
	gint              parent,
	const gchar      *name,
	guint64           ino,
	GError          **error
);

/**
 * axis_volume_write_link_temp:
 * @src_dir: the source's directory, on the guard's filesystem
 * @src_name: the source's name in it
 * @src_ino: the inode the caller checked the source has
 * @dst_dir: the destination directory, on the guard's filesystem
 * @temp_name: a temporary name (axis_volume_write_temp_name_valid())
 *
 * Gives the source a second name, @temp_name in @dst_dir (linkat, which
 * never follows a link and never replaces a name).  The source's data,
 * name, mode and owner are not touched.  When the new name turns out not to
 * lead to @src_ino (the source's name was replaced meanwhile) it is removed
 * again and this fails with %AXIS_STORAGE_ERROR_NOT_CONTAINED.
 *
 * Returns: %TRUE on success
 */
gboolean
axis_volume_write_link_temp(
	AxisVolumeGuard  *guard,
	gint              src_dir,
	const gchar      *src_name,
	guint64           src_ino,
	gint              dst_dir,
	const gchar      *temp_name,
	GError          **error
);

/**
 * axis_volume_write_move_temp:
 * @src_dir: the download file's directory, on the guard's filesystem
 * @src_name: its name in it (not a temporary name)
 * @src_ino: the inode the caller checked it has
 * @dst_dir: the destination directory, on the guard's filesystem
 * @temp_name: a temporary name (axis_volume_write_temp_name_valid())
 *
 * Moves a download's file into the library under @temp_name: one rename
 * that never replaces a name (RENAME_NOREPLACE; where the filesystem has
 * none, a link, checked, and then the removal of the download's name), so
 * that the file has one name or the other (for that moment, both) at every
 * moment.  Its data, mode, owner and times are not touched.  A name that is
 * taken fails with %G_IO_ERROR_EXISTS, another filesystem with
 * %AXIS_STORAGE_ERROR_NOT_CONTAINED; when @temp_name turns out not to lead
 * to @src_ino, the name is put back and this fails with
 * %AXIS_STORAGE_ERROR_NOT_CONTAINED.  Both directories are fsynced after.
 *
 * Returns: %TRUE on success
 */
gboolean
axis_volume_write_move_temp(
	AxisVolumeGuard  *guard,
	gint              src_dir,
	const gchar      *src_name,
	guint64           src_ino,
	gint              dst_dir,
	const gchar      *temp_name,
	GError          **error
);

/**
 * axis_volume_write_move_back:
 * @dir: the directory the temporary name is in
 * @temp_name: the temporary name a move gave the file
 * @ino: the inode it must lead to
 * @src_dir: the download's directory the file came from
 * @src_name: its name there
 *
 * The undo of axis_volume_write_move_temp(), the same way: the file gets
 * its download name back, never replacing one (%G_IO_ERROR_EXISTS when that
 * name is taken now: the temporary name is left as it is).
 *
 * Returns: %TRUE on success
 */
gboolean
axis_volume_write_move_back(
	AxisVolumeGuard  *guard,
	gint              dir,
	const gchar      *temp_name,
	guint64           ino,
	gint              src_dir,
	const gchar      *src_name,
	GError          **error
);

/**
 * axis_volume_write_rename:
 * @dir: the folder the file is in, on the guard's filesystem
 * @from_name: its name (one component, none of Axis's own: not a temporary
 *   name, the recycle folder or the work area)
 * @ino: the inode the caller checked it has
 * @to_name: the name it gets in the same folder (the same rules)
 *
 * A library file's new name in its own folder (by-hand: a file renamed to
 * match a link made by hand): one rename that never replaces a name, as
 * axis_volume_write_move_temp() moves, so that the file has one of its names
 * at every moment.  Its data, mode, owner and times are not touched.  A name
 * that is taken fails with %G_IO_ERROR_EXISTS, changing nothing; a name that
 * does not lead to @ino with %AXIS_STORAGE_ERROR_NOT_CONTAINED.  The folder is
 * fsynced after.
 *
 * Returns: %TRUE on success
 */
gboolean
axis_volume_write_rename(
	AxisVolumeGuard  *guard,
	gint              dir,
	const gchar      *from_name,
	guint64           ino,
	const gchar      *to_name,
	GError          **error
);

/**
 * axis_volume_write_move_folder:
 * @from_parent: the directory the folder is in, on the guard's filesystem
 * @from_name: its name there (one component: a name of the library, or a
 *   temporary one)
 * @ino: the inode the caller checked it has (not 0)
 * @to_parent: the directory it goes to, on the same filesystem; may be
 *   @from_parent
 * @to_name: the name it gets there (the same rules)
 * @synced: (out) (optional): whether each directory was flushed to the disk
 *   after the move
 *
 * (add-music-module, stage 8.)  Moves a folder of the library with all that is
 * in it by one renameat2(RENAME_NOREPLACE), and in no other way: where the
 * filesystem has no such rename it fails with %G_IO_ERROR_NOT_SUPPORTED, and
 * another filesystem with %AXIS_STORAGE_ERROR_NOT_CONTAINED, changing nothing.
 * Nothing in the folder is opened, read or changed.  A name that is taken, and
 * one that something there has in other letters or another Unicode form
 * (axis_volume_write_folded_entry()), fails with %G_IO_ERROR_EXISTS: a folder
 * whose new name differs from its old one only so goes by way of a temporary
 * name on a disk that ignores case.  A folder is not moved into itself.  When
 * the name turns out to have led to another thing, that thing is put back and
 * this fails with %AXIS_STORAGE_ERROR_NOT_CONTAINED.
 *
 * Returns: %TRUE when the folder has its new name (whatever @synced says)
 */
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
);

/* The same for one regular file: a song, or a file beside it. */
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
);

/* Tests: while @on, these two act as on a filesystem that has no
 * RENAME_NOREPLACE. */
void
axis_volume_write_test_move_no_noreplace(gboolean on);

/**
 * axis_volume_write_restore:
 * @parts: the file's place in the recycle folder from the top of the volume,
 *   as components (bytes), ended by %NULL; the first must be
 *   AXIS_VOLUME_RECYCLE_DIR
 * @ino: the inode recorded for it
 * @size: the size recorded for it
 * @dst_dir: the folder it goes back to, on the guard's filesystem
 * @dst_name: its name there (one component, none of Axis's own)
 *
 * Puts a file retired into the recycle folder back at its place (by-hand: a
 * recycled duplicate restored): the regular file recorded (inode and size),
 * reached without a link or another filesystem, renamed into @dst_dir under
 * @dst_name by one rename that never replaces a name.  A name that is taken
 * fails with %G_IO_ERROR_EXISTS, a file that is no longer in the recycle
 * folder with %G_IO_ERROR_NOT_FOUND, another file there with
 * %AXIS_STORAGE_ERROR_NOT_CONTAINED; each changes nothing.  Both folders are
 * fsynced after.
 *
 * Returns: %TRUE on success
 */
gboolean
axis_volume_write_restore(
	AxisVolumeGuard     *guard,
	const gchar *const  *parts,
	guint64              ino,
	guint64              size,
	gint                 dst_dir,
	const gchar         *dst_name,
	GError             **error
);

/**
 * AxisVolumeCopyStep:
 * @data: (closure)
 * @written: bytes written so far
 * @error: set it to stop the copy
 *
 * Called after the temporary file is made (with @written 0 and @ino its
 * inode, before any data: the caller records it), then about every second
 * while data is written (with @written short of the whole size), and once
 * with the whole size, when the copy is written, the source found unchanged
 * and the copy flushed, before it is read back.
 *
 * Returns: %FALSE (with @error) to stop: the temporary file is removed
 */
typedef gboolean (*AxisVolumeCopyStep)(
	gpointer   data,
	guint64    ino,
	guint64    written,
	GError   **error
);

/**
 * AxisVolumeSourceId:
 * @ino: the file's inode
 * @size: its size
 * @mtime_ns: its modification time, in nanoseconds since the epoch
 * @ctime_ns: its change time, the same way
 *
 * What a file copied was: taken on the descriptor it was read through
 * before its first byte was read, and found the same (its device too) once
 * its last byte was.  It is what the removal of a download's file after a
 * move across volumes requires (axis_volume_write_remove_moved()), never a
 * look at the file taken later: a change made while the copy is flushed and
 * read back would be taken for the state copied.
 */
typedef struct
{
	guint64 ino;
	guint64 size;
	gint64  mtime_ns;
	gint64  ctime_ns;
} AxisVolumeSourceId;

/**
 * axis_volume_write_copy_temp:
 * @source: the file to copy, open for reading (any volume; not consumed)
 * @src_dir: the directory @source was opened in, or -1
 * @src_name: (nullable): its name there, which is looked at when @source has
 *   no name left after it was read
 * @size: its size, as the caller checked it
 * @dst_dir: the destination directory, on the guard's filesystem
 * @temp_name: a temporary name
 * @step: (nullable): called as AxisVolumeCopyStep says
 * @step_data: (closure step)
 * @ino: (out): the temporary file's inode
 * @copied: (out) (optional): what @source was when it was read, on success
 * @checksum: (out) (transfer full): its SHA-256, in hexadecimal
 *
 * Writes a copy of @source to @temp_name (created with O_EXCL), computing
 * its SHA-256 as it goes; fsyncs it, drops its pages from the cache and
 * reads it back from the start: the size and the SHA-256 of what was read
 * back must be those of what was read from @source.  @source is looked at
 * on its descriptor before its first byte is read and again after its last:
 * the same device, inode, size, modification time and change time, to the
 * nanosecond, nothing beyond @size, or the copy is refused.  A file deleted
 * meanwhile, its data unwritten, is the one change of its change time that
 * stands, and only when nothing is at @src_name in @src_dir afterwards
 * (nothing can remove it then): a file renamed over its name (another file
 * there now, the one read unlinked) is a change, and without @src_name it
 * cannot be told from one.  The guard is
 * checked again about every five seconds.  On any failure the temporary
 * file is removed and nothing else exists.
 *
 * Returns: %TRUE when the copy is complete and verified
 */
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
	guint64             *ino,
	AxisVolumeSourceId  *copied,
	gchar              **checksum,
	GError             **error
);

/**
 * AxisVolumeWriteFunc:
 * @data: the caller's
 * @source: the file read, at its start
 * @out: the new, empty file to write, open for reading and writing, at its
 *   start
 * @proven: (out): on %TRUE, fstat() of @out as it was proven: the file
 *   must be the same, of that size and those times, until it is read back
 * @proven_sum: (out) (transfer full): on %TRUE, the SHA-256 (in lower-case
 *   hexadecimal) of the bytes it proved, in the file's order: what is read
 *   back from the disk must have it
 * @why: (out) (transfer full): when it wrote nothing usable, why, in a
 *   sentence
 *
 * Writes @out from @source (the caller's code, given both as descriptors:
 * for an import's song, Axis's own tag writer, which reads @source and
 * writes @out and proves what it wrote).  Returns: %TRUE when @out holds the
 * file, proven as the caller proves it; %FALSE with *@why otherwise
 */
typedef gboolean (*AxisVolumeWriteFunc)(
	gpointer      data,
	gint          source,
	gint          out,
	struct stat  *proven,
	gchar       **proven_sum,
	gchar       **why
);

/**
 * AxisVolumeWrittenRefusal:
 * @AXIS_VOLUME_WRITTEN_OK: the file is written and read back, or the failure
 *   is none of these (an error of the system, of the guard or of the step)
 * @AXIS_VOLUME_WRITTEN_WRITER: @write said no, for a reason of its own
 * @AXIS_VOLUME_WRITTEN_NO_CHECKSUM: @write gave no checksum of what it proved
 * @AXIS_VOLUME_WRITTEN_READBACK_EMPTY: what was proven or read back is empty
 * @AXIS_VOLUME_WRITTEN_READBACK_CHANGED: another inode, size or time than
 *   proven
 * @AXIS_VOLUME_WRITTEN_READBACK_DIFFERS: another SHA-256 than proven
 * @AXIS_VOLUME_WRITTEN_SOURCE_CHANGED: the file read is not the one that was
 *   checked, or changed during the write
 *
 * Why axis_volume_write_written_temp_full() made no file, as a code beside
 * the words.
 */
typedef enum
{
	AXIS_VOLUME_WRITTEN_OK = 0,
	AXIS_VOLUME_WRITTEN_WRITER,
	AXIS_VOLUME_WRITTEN_NO_CHECKSUM,
	AXIS_VOLUME_WRITTEN_READBACK_EMPTY,
	AXIS_VOLUME_WRITTEN_READBACK_CHANGED,
	AXIS_VOLUME_WRITTEN_READBACK_DIFFERS,
	AXIS_VOLUME_WRITTEN_SOURCE_CHANGED,
	AXIS_VOLUME_WRITTEN_N
} AxisVolumeWrittenRefusal;

/* The code's name, as it is stored and counted by ("readback_differs",
 * "source_changed"); "none" for AXIS_VOLUME_WRITTEN_OK. */
const gchar *
axis_volume_written_refusal_name(AxisVolumeWrittenRefusal refusal);

/**
 * axis_volume_write_written_temp:
 * @source, @src_dir, @src_name, @size, @dst_dir, @temp_name, @step,
 *   @step_data, @copied: as axis_volume_write_copy_temp()'s; @step is called
 *   once the file exists (with 0) and once it is written and flushed (with
 *   its size), before it is read back
 * @write: makes the file's content (an import's song written with its tags,
 *   add-music-module stage 1c)
 * @ino: (out): the temporary file's inode
 * @written: (out): its size
 * @checksum: (out) (transfer full): its SHA-256, in hexadecimal
 * @refused: (out) (transfer full): when @write said no, its reason (the
 *   function then returns %FALSE without @error)
 *
 * As axis_volume_write_copy_temp(), with the copy made by @write rather than
 * byte for byte: @temp_name is made with O_EXCL, @source is looked at on its
 * descriptor before @write and again after (the same file throughout, or
 * the file is refused), the file is flushed, dropped from the cache and read
 * back from the start, its SHA-256 computed from what was read.  What is
 * read back must be what @write proved: not empty, the same inode, size
 * and times as @write's @proven before the flush and after it, as many
 * bytes read as that size, and the SHA-256 of what was read @write's
 * @proven_sum (a fault between the proof and the disk changes no inode, no
 * size and no time); otherwise @write's file is refused (*@refused) as
 * though @write had said no.  *@checksum is set only then: it is the
 * compared checksum.  On any failure, and when @write says no, the
 * temporary file is removed and nothing else exists.
 *
 * Returns: %TRUE when the file is written and read back
 */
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
	AxisVolumeWriteFunc   write,
	gpointer              write_data,
	guint64              *ino,
	guint64              *written,
	AxisVolumeSourceId   *copied,
	gchar               **checksum,
	gchar               **refused,
	GError              **error
);

/* The mode axis_volume_write_written_temp() makes its file with. */
#define AXIS_VOLUME_WRITTEN_MODE 0644

/* axis_volume_write_written_temp(), with the reason's code in *@refusal,
 * whether the reason itself is in *@refused or in @error, and the temporary
 * file made with @mode (its permission bits, less the umask's) from the
 * start: 0600 for a file that nobody else may read before it is given the
 * mode of the one it replaces.  *@made (nullable) is what the new file was
 * once its last byte was read back: a caller that holds it later compares
 * with that, since what comes after the read-back is not proven. */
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
	AxisVolumeWriteFunc   write,
	gpointer              write_data,
	guint64              *ino,
	guint64              *written,
	AxisVolumeSourceId   *copied,
	AxisVolumeSourceId   *made,
	gchar               **checksum,
	AxisVolumeWrittenRefusal *refusal,
	gchar               **refused,
	GError              **error
);

/**
 * axis_volume_write_direct_create:
 * @dir: a direct source's folder in the work area
 *   (axis_volume_write_direct_name_valid()), on the guard's filesystem
 * @temp_name: a temporary name
 *   (axis_volume_write_temp_name_valid())
 *
 * (add-books-module, stage 6.)  Makes a new, empty file for a direct
 * source's file to be fetched into, never over an existing name; it gets
 * its final name in the same folder with axis_volume_write_publish(), once
 * its checks have passed.
 *
 * Returns: the file, open for writing, or -1 with @error
 */
gint
axis_volume_write_direct_create(
	AxisVolumeGuard  *guard,
	gint              dir,
	const gchar      *temp_name,
	GError          **error
);

/**
 * axis_volume_write_new_file:
 * @dir: the directory the file is made in, on the guard's filesystem
 * @temp_name: a temporary name (axis_volume_write_temp_name_valid())
 * @final_name: the name the file gets (one component, not a temporary one)
 * @data: (array length=size): what it holds
 * @mode: its mode (umask aside)
 *
 * (add-music-module, stage 1c: an album's cover.jpg.)  Makes a new file of
 * @data under @temp_name (never over an existing name), flushes it to the
 * disk, and gives it @final_name with axis_volume_write_publish(), never
 * over a file: %G_IO_ERROR_EXISTS when @final_name is taken.  On any
 * failure the temporary name is removed, and nothing else exists; a crash
 * leaves at most the temporary name.
 *
 * Returns: %TRUE when the file has its name
 */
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
);

/**
 * axis_volume_write_publish:
 * @dir: the directory both names are in
 * @temp_name: the temporary name
 * @temp_ino: the inode it must lead to
 * @final_name: the name the file gets (one component, not a temporary one)
 *
 * Gives the file its final name without ever replacing one: fails with
 * %G_IO_ERROR_EXISTS when @final_name is taken (the temporary name is left
 * for the caller to remove).  The directory is fsynced after.
 *
 * Returns: %TRUE on success
 */
gboolean
axis_volume_write_publish(
	AxisVolumeGuard  *guard,
	gint              dir,
	const gchar      *temp_name,
	guint64           temp_ino,
	const gchar      *final_name,
	GError          **error
);

/**
 * axis_volume_write_publish_synced:
 * @synced: (out) (optional): whether the directory was flushed to the disk
 *   after the file got its name
 *
 * axis_volume_write_publish(), saying whether the directory's fsync after it
 * succeeded.  It succeeds whether or not it did (the file has its name); a
 * caller that would delete something because the name is on the disk (the
 * download's file of a move across volumes) keeps it when *@synced is
 * %FALSE.
 *
 * Returns: %TRUE on success
 */
gboolean
axis_volume_write_publish_synced(
	AxisVolumeGuard  *guard,
	gint              dir,
	const gchar      *temp_name,
	guint64           temp_ino,
	const gchar      *final_name,
	gboolean         *synced,
	GError          **error
);

/* Tests: while @fail, the directory fsync after every publish and swap fails
 * (as with EIO). */
void
axis_volume_write_test_fail_publish_sync(gboolean fail);

/* Tests: while @fail, the fsync of the folder that holds a folder just made
 * fails (as with EIO), and so does axis_volume_write_flush_dir(). */
void
axis_volume_write_test_fail_folder_sync(gboolean fail);

/* Tests: every flush of the directory whose inode is @ino fails (as with EIO),
 * until this is called with 0. */
void
axis_volume_write_test_fail_sync_of(guint64 ino);

/* Tests: while @on, axis_volume_write_swap_synced() acts as on a filesystem
 * that has no RENAME_EXCHANGE. */
void
axis_volume_write_test_no_exchange(gboolean on);

/* Tests: while @fail, axis_volume_write_flush_file() fails (as with EIO). */
void
axis_volume_write_test_fail_file_sync(gboolean fail);

/* Tests: while @refuse, axis_volume_write_settle() is refused the change of
 * owner and group (as with EPERM), even of a file that has them already. */
void
axis_volume_write_test_refuse_owner(gboolean refuse);

/* Tests: while @on, axis_volume_write_hand_over() acts as on a filesystem
 * that has no RENAME_NOREPLACE. */
void
axis_volume_write_test_hand_over_no_noreplace(gboolean on);

/* Tests: called by axis_volume_write_hand_over() the moment the kernel has
 * given the copy @name in the folder @dir, before anything else is done. */
typedef void (*AxisVolumeWriteHandedHook)(gint dir, const gchar *name, gpointer data);

void
axis_volume_write_test_hand_over_hook(
	AxisVolumeWriteHandedHook hook,
	gpointer                  data
);

/* Flushes the directory @dir (on the guard's filesystem) to the disk, as a
 * publish does after it: for a run taken up again that finds a file given its
 * name by an earlier one.  Changes nothing.  %FALSE when it could not be
 * flushed. */
gboolean
axis_volume_write_flush_dir(
	AxisVolumeGuard *guard,
	gint             dir
);

/* Flushes the data of the regular file @fd (on the guard's filesystem; open
 * for reading is enough) to the disk: for a file that another program wrote,
 * and that Axis moves by a rename, before the file that it replaces loses a
 * name.  Changes nothing.  %FALSE when it could not be flushed. */
gboolean
axis_volume_write_flush_file(
	AxisVolumeGuard *guard,
	gint             fd
);

/**
 * axis_volume_write_swap:
 * @temp_ino: the new file, at @temp_name
 * @final_name: the name to give it, which the old file has
 * @old_ino: the old file, which must be at @final_name and must have another
 *   name besides (its name in the recycle folder: the caller made it first)
 *
 * For an upgrade whose new file has the old one's name: exchanges the two
 * names atomically (RENAME_EXCHANGE), so that @final_name always names a
 * whole file.  Afterwards @temp_name names the old file; the caller removes
 * that name with axis_volume_write_unlink_temp().  When what came back is
 * not @old_ino, the names are exchanged back and it fails with
 * %AXIS_STORAGE_ERROR_NOT_CONTAINED.  When @final_name does not lead to the
 * new file right after the exchange, a program saved its own file there: it
 * keeps the name, and the call fails the same way.  A filesystem that cannot exchange
 * fails with %G_IO_ERROR_NOT_SUPPORTED, changing nothing.
 *
 * Returns: %TRUE on success
 */
gboolean
axis_volume_write_swap(
	AxisVolumeGuard  *guard,
	gint              dir,
	const gchar      *temp_name,
	guint64           temp_ino,
	const gchar      *final_name,
	guint64           old_ino,
	GError          **error
);

/* axis_volume_write_swap(), saying in *@synced (optional) whether the
 * directory's fsync after it succeeded, as axis_volume_write_publish_synced()
 * does. */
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
);

/**
 * axis_volume_write_unlink_temp:
 * @expected_ino: the inode it must lead to, 0 when not known (a name made
 *   with O_EXCL whose inode the caller could not record)
 * @last_link_ok: the file may have no other name: a copy whose source is
 *   still there, so nothing is lost
 * @removed: (out) (optional): whether a name was removed (%FALSE: it was
 *   not there)
 *
 * Removes a temporary name.  Refuses (changing nothing, with
 * %AXIS_STORAGE_ERROR_NOT_CONTAINED) a name that is not a temporary one,
 * that is not a regular file, that leads to another inode than expected, or
 * whose file has no other name unless @last_link_ok.
 *
 * Returns: %TRUE when the name is gone (or was not there)
 */
gboolean
axis_volume_write_unlink_temp(
	AxisVolumeGuard  *guard,
	gint              dir,
	const gchar      *temp_name,
	guint64           expected_ino,
	gboolean          last_link_ok,
	gboolean         *removed,
	GError          **error
);

/**
 * axis_volume_write_unlink_temp_beside:
 * @expected_ino: the inode it must lead to (not 0)
 * @other_dir: the directory of the file's other name, on the guard's
 *   filesystem
 * @other_name: that name (one component, not a temporary name): the file's
 *   final name in the library, or its name in the download
 * @removed: (out) (optional): whether a name was removed
 *
 * Removes the temporary name of a file that was moved out of a download
 * only when @other_name, looked at just before, leads to the very file: its
 * link count is not taken for another name (a hardlink outside, of a
 * cross-seed or a backup, would count too, and the temporary name would be
 * its one name in the library and the download).  Refuses (changing
 * nothing, with %AXIS_STORAGE_ERROR_NOT_CONTAINED) otherwise.
 *
 * Returns: %TRUE when the name is gone (or was not there)
 */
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
);

typedef enum
{
	AXIS_VOLUME_RETIRE_MOVE,
	AXIS_VOLUME_RETIRE_LINK
} AxisVolumeRetireHow;

/* How many names axis_volume_write_retire() tries in the recycle folder. */
#define AXIS_VOLUME_RECYCLE_TRIES 1000

/* The name axis_volume_write_retire() gives a file at its @n-th try (0 to
 * AXIS_VOLUME_RECYCLE_TRIES - 1): @base itself, then @base and ".1",
 * ".2"..., @base cut so that the name stays within 255 bytes.  What looks for
 * a retired file whose record was lost builds its names with this, so that
 * the limits agree. */
gchar *
axis_volume_write_recycle_candidate(
	const gchar *base,
	guint        n
);

/**
 * axis_volume_write_retire:
 * @src_dir: the file's directory, on the guard's filesystem
 * @src_name: its name
 * @src_ino: the inode it must lead to
 * @where: the place in the recycle folder: components (bytes, each one as
 *   axis_volume_write_mkdir() takes), ended by %NULL; made as needed under
 *   AXIS_VOLUME_RECYCLE_DIR at the top of the guard's volume
 * @dir_mode: the mode directories made here get
 * @how: rename it there, or give it a second name there (an upgrade that
 *   keeps the name)
 * @recycle_name: (out) (transfer full): the name it has there: @src_name,
 *   or @src_name and ".1", ".2" ... when that is taken
 *
 * Retires a file of the library into the recycle folder of its own volume:
 * a rename (or a link) that never replaces a name and never crosses a
 * filesystem.  Both directories are fsynced after.
 *
 * Returns: %TRUE on success
 */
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
);

/**
 * axis_volume_write_retire_synced:
 * @synced: (out) (optional): whether the file's new name is on the disk as
 *   far as the disk says: every folder on the way to it in the recycle
 *   folder, the folder it is in and @src_dir were each flushed
 *
 * axis_volume_write_retire(), saying whether its flushes succeeded, as
 * axis_volume_write_publish_synced() does.  With @synced, the folders on the
 * way are flushed also when they were there already: an earlier try may have
 * made them and failed to flush them.  It succeeds whether or not the flushes
 * did (the file has its name); a caller that would take the file's other name
 * away because this one is on the disk keeps it when *@synced is %FALSE.
 *
 * Returns: %TRUE on success
 */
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
);

/* axis_volume_write_retire_synced(), with the name that the file gets in the
 * recycle folder made from @as_name, one component, in place of @src_name: for
 * an original that has a temporary name alone (add-music-module, stage 6). */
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
);

/**
 * axis_volume_write_unlink_recycled_beside:
 * @parts: the name's path from the top of the volume, as components (bytes),
 *   ended by %NULL; the first must be AXIS_VOLUME_RECYCLE_DIR
 * @expected_ino: the inode it must lead to (not 0)
 * @other_dir: the directory of the file's name in the library, on the
 *   guard's filesystem
 * @other_name: that name (one component, none of Axis's own)
 * @removed: (out) (optional): whether a name was removed
 *
 * (add-music-module, stage 6.)  The rule of
 * axis_volume_write_unlink_temp_beside() for a name in the recycle folder:
 * removes it only when @other_name, looked at just before, leads to the very
 * file, whatever the file's link count says.  Refuses (changing nothing, with
 * %AXIS_STORAGE_ERROR_NOT_CONTAINED) otherwise, and when @other_dir is the
 * recycle folder or anywhere inside it: such a name is no name in the
 * library, and the cleanup may remove it.  Then the folders above it, up to the recycle folder itself
 * (not included), are removed while they are empty.
 *
 * Returns: %TRUE when the name is gone (or was not there)
 */
gboolean
axis_volume_write_unlink_recycled_beside(
	AxisVolumeGuard     *guard,
	const gchar *const  *parts,
	guint64              expected_ino,
	gint                 other_dir,
	const gchar         *other_name,
	gboolean            *removed,
	GError             **error
);

/**
 * AxisVolumeExchangeState:
 * @AXIS_VOLUME_EXCHANGE_NONE: nothing was exchanged: Axis changed nothing
 * @AXIS_VOLUME_EXCHANGE_DONE: the names were exchanged, and not back
 * @AXIS_VOLUME_EXCHANGE_TAKEN_BACK: the names were exchanged, and exchanged
 *   back
 */
typedef enum
{
	AXIS_VOLUME_EXCHANGE_NONE = 0,
	AXIS_VOLUME_EXCHANGE_DONE,
	AXIS_VOLUME_EXCHANGE_TAKEN_BACK
} AxisVolumeExchangeState;

/**
 * AxisVolumeExchange:
 * @state: what was done
 * @name_matched: after the exchange, the library's name led to the file it
 *   was to have
 * @other_matched: after the exchange, the other name (the temporary or the
 *   recycled one) led to the file it was to have
 * @name_ino: what the library's name led to at the last look; 0 for nothing,
 *   or when it could not be looked at
 * @other_ino: the same for the other name
 *
 * What an exchange of two names did.  With @AXIS_VOLUME_EXCHANGE_NONE the
 * rest is not filled in.  A caller that failed goes by the two inodes, not by
 * what it expects to be at a name, and removes neither name by its place.
 */
typedef struct
{
	AxisVolumeExchangeState state;
	gboolean                name_matched;
	gboolean                other_matched;
	guint64                 name_ino;
	guint64                 other_ino;
} AxisVolumeExchange;

/**
 * axis_volume_write_swap_back:
 * @dir: the directory both names are in
 * @temp_name: the temporary name, which leads to the old file since
 *   axis_volume_write_swap_synced()
 * @old_ino: the old file
 * @final_name: the name that the new file has (one component, none of Axis's
 *   own)
 * @new_ino: the new file
 * @found: (out) (optional): what was done, and where each file is
 * @synced: (out) (optional): whether the directory was flushed after the last
 *   exchange, also when this fails
 *
 * (add-music-module, stage 6.)  Takes axis_volume_write_swap_synced() back:
 * in one RENAME_EXCHANGE, the old file has its name again and the new file
 * the temporary one.  Unlike that swap, it does not ask that the file which
 * loses @final_name has another name: the new file is Axis's, and keeps the
 * temporary name.  Each name must lead to the file given, before and after;
 * else it fails with %AXIS_STORAGE_ERROR_NOT_CONTAINED.  After the exchange:
 *  - when @final_name leads to the old file and @temp_name not to the new one
 *    (a program replaced the library's file just before the exchange), the
 *    names are exchanged back, so that this program's file has its name;
 *  - when @final_name does not lead to the old file (a program saved its own
 *    file there just after the exchange), nothing is exchanged back, and that
 *    file keeps the name.  A name that the exchange gave the old file is then
 *    gone, by that program's act: the old file is left only if it has another.
 * @found and the error's text say which it was.  The kernel exchanges on no
 * condition, so a program that acts between a look and the exchange back can
 * still have its file put at the temporary name: @found is looked up after it,
 * and says so.  A filesystem that cannot exchange fails with
 * %G_IO_ERROR_NOT_SUPPORTED, changing nothing.
 *
 * Returns: %TRUE on success
 */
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
);

/**
 * axis_volume_write_exchange_recycled:
 * @parts: the recycled file's path from the top of the volume, as components
 *   (bytes), ended by %NULL; the first must be AXIS_VOLUME_RECYCLE_DIR
 * @recycled_ino: the file it must lead to
 * @dir: the directory of the library's file, on the guard's filesystem
 * @name: that file's name (one component, none of Axis's own)
 * @ino: the file it must lead to
 * @found: (out) (optional): what was done, and where each file is
 * @synced: (out) (optional): whether both directories were flushed after the
 *   last exchange, also when this fails
 *
 * (add-music-module, stage 6.)  Undo's exchange: in one RENAME_EXCHANGE, the
 * recycled file has the library's name, and the library's file the recycled
 * one's.  Both are checked before and after as axis_volume_write_swap_back()
 * checks them, and it fails as that does, with the recycled name in the place
 * of the temporary one: a file that a program saved over the library's name
 * after the exchange is not moved into the recycle folder.  A recycled file or a folder on its
 * way that is not there is %G_IO_ERROR_NOT_FOUND or
 * %AXIS_STORAGE_ERROR_NOT_CONTAINED, changing nothing.
 *
 * Returns: %TRUE on success
 */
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
);

/* Tests: called by axis_volume_write_swap_back() and
 * axis_volume_write_exchange_recycled() once both files were looked at, just
 * before the exchange. */
typedef void (*AxisVolumeWriteExchangeHook)(gpointer data);

void
axis_volume_write_test_exchange_hook(
	AxisVolumeWriteExchangeHook hook,
	gpointer                    data
);

/* Tests: the same for axis_volume_write_move_file() and
 * axis_volume_write_move_folder(), once the thing was looked at, just before
 * its rename. */
void
axis_volume_write_test_moving_hook(
	AxisVolumeWriteExchangeHook hook,
	gpointer                    data
);

/* Tests: the same just after the exchange (that of
 * axis_volume_write_swap_synced() too), before the two names are looked at
 * again; and once more just before an exchange back. */
void
axis_volume_write_test_exchanged_hook(
	AxisVolumeWriteExchangeHook hook,
	gpointer                    data
);

/* Tests: called by axis_volume_write_remove_recycled() once the file was looked
 * at, just before it is removed. */
void
axis_volume_write_test_removing_hook(
	AxisVolumeWriteExchangeHook hook,
	gpointer                    data
);

/**
 * AxisVolumeRecycledOutcome:
 * @AXIS_VOLUME_RECYCLED_REMOVED: removed
 * @AXIS_VOLUME_RECYCLED_GONE: nothing was at the place
 * @AXIS_VOLUME_RECYCLED_CHANGED: something else is there (another inode or
 *   size, not a regular file, a link on the way): left alone
 */
typedef enum
{
	AXIS_VOLUME_RECYCLED_REMOVED,
	AXIS_VOLUME_RECYCLED_GONE,
	AXIS_VOLUME_RECYCLED_CHANGED
} AxisVolumeRecycledOutcome;

/**
 * axis_volume_write_remove_recycled:
 * @parts: the file's path from the top of the volume, as components (bytes),
 *   ended by %NULL; the first must be AXIS_VOLUME_RECYCLE_DIR
 * @ino: the inode recorded for it
 * @size: the size recorded for it
 * @outcome: (out): what happened
 *
 * The recycle cleanup's one removal: the file at @parts, when it is the
 * regular file recorded (inode and size), reached without a link or another
 * filesystem.  Then the directories above it, up to the recycle folder
 * itself (not included), are removed while they are empty.
 *
 * Returns: %FALSE only for a refusal of the guard or an error of the system
 */
gboolean
axis_volume_write_remove_recycled(
	AxisVolumeGuard            *guard,
	const gchar *const         *parts,
	guint64                     ino,
	guint64                     size,
	AxisVolumeRecycledOutcome  *outcome,
	GError                    **error
);

/* A download's folder is removed only within these bounds: folders inside
 * it at most this deep, and at most this many names in all. */
#define AXIS_VOLUME_FOLDER_DEPTH    16
#define AXIS_VOLUME_FOLDER_ENTRIES  10000

/**
 * AxisVolumeFolderOutcome:
 * @AXIS_VOLUME_FOLDER_REMOVED: the folder and everything in it are gone
 * @AXIS_VOLUME_FOLDER_GONE: nothing was at its name
 * @AXIS_VOLUME_FOLDER_NOT_FOLDER: something that is not a folder (a
 *   symbolic link, a file) is at its name: left as it is
 * @AXIS_VOLUME_FOLDER_CHANGED: the folder at its name is not the one the
 *   caller looked at (another inode): left as it is
 * @AXIS_VOLUME_FOLDER_OTHER_FS: the folder, or a folder inside it, is
 *   another filesystem or mount: nothing was removed
 * @AXIS_VOLUME_FOLDER_TOO_BIG: it is deeper than
 *   %AXIS_VOLUME_FOLDER_DEPTH or holds more than
 *   %AXIS_VOLUME_FOLDER_ENTRIES names: nothing was removed
 * @AXIS_VOLUME_FOLDER_NOT_EMPTY: (axis_volume_write_remove_empty_folder()
 *   only) something is in it: the system refused to remove it, and nothing
 *   was removed
 */
typedef enum
{
	AXIS_VOLUME_FOLDER_REMOVED,
	AXIS_VOLUME_FOLDER_GONE,
	AXIS_VOLUME_FOLDER_NOT_FOLDER,
	AXIS_VOLUME_FOLDER_CHANGED,
	AXIS_VOLUME_FOLDER_OTHER_FS,
	AXIS_VOLUME_FOLDER_TOO_BIG,
	AXIS_VOLUME_FOLDER_NOT_EMPTY
} AxisVolumeFolderOutcome;

/**
 * axis_volume_write_remove_folder:
 * @parent: the directory the folder is in, on the guard's filesystem
 * @name: the folder's name in it (one component)
 * @ino: the inode the folder must have (the caller looked at it); 0 for
 *   any
 * @outcome: (out): what happened
 * @removed: (out) (optional): how many names inside the folder were removed
 *
 * The one removal of a whole folder: a finished Usenet download's own job
 * folder, after its import, with whatever its client left in it (the caller
 * has decided that it is that, by its rules).  First the whole tree is
 * looked at, changing nothing: every folder in it must be on the guard's
 * filesystem and mount, and the tree within the bounds above; otherwise
 * nothing is removed.  Then every name in it is removed, deepest first: a
 * symbolic link as a name (never followed), a folder once it is empty, each
 * folder opened again without following a link and checked to be on the
 * guard's filesystem before anything in it is removed.  Only these names go:
 * a file that has another name elsewhere (the library's hardlink of it)
 * keeps that name and its data.  The folder itself goes last, when its name
 * still leads to it.  The guard is asked before every change and the volume
 * proven again now and then.
 *
 * Returns: %FALSE only for a refusal of the guard or an error of the system
 *   (what was removed before it stays removed, and the rest is left for the
 *   next time)
 */
gboolean
axis_volume_write_remove_folder(
	AxisVolumeGuard           *guard,
	gint                       parent,
	const gchar               *name,
	guint64                    ino,
	AxisVolumeFolderOutcome   *outcome,
	guint                     *removed,
	GError                   **error
);

/**
 * axis_volume_write_remove_folder_since:
 * @reviewed_ns: when a person's review of the folder was made, in
 *   nanoseconds since the epoch on the system's clock (CLOCK_REALTIME_COARSE,
 *   the one the filesystem stamps with); 0 for no review
 *
 * As axis_volume_write_remove_folder(), and when @reviewed_ns is not 0 the
 * survey, which finishes before the first name is removed, refuses the whole
 * folder (%AXIS_VOLUME_FOLDER_CHANGED, nothing removed) when the folder or
 * any entry in it has a change time (st_ctime) at or after @reviewed_ns: a
 * name added or removed anywhere inside, a file written to, renamed or
 * linked.  The change time cannot be set back (touch, cp -p, rsync -t); an
 * equal time counts as changed.
 */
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
);

/* A survey holds each folder open: one of more folders than this is refused. */
#define AXIS_VOLUME_SURVEY_FOLDERS 100

/* What a survey found in a download's folder, each folder held open, for
 * axis_volume_write_remove_surveyed(). */
typedef struct _AxisVolumeSurvey AxisVolumeSurvey;

/**
 * AxisVolumeSurveyOutcome:
 * @AXIS_VOLUME_SURVEY_WHOLE: every name in the folder was accounted for
 * @AXIS_VOLUME_SURVEY_REFUSED: the judge refused a name, or it is not a
 *   regular file
 * @AXIS_VOLUME_SURVEY_OTHER_FS: another filesystem or mount is in it
 * @AXIS_VOLUME_SURVEY_TOO_BIG: it is deeper than %AXIS_VOLUME_FOLDER_DEPTH, or
 *   holds more than %AXIS_VOLUME_FOLDER_ENTRIES names or
 *   %AXIS_VOLUME_SURVEY_FOLDERS folders
 */
typedef enum
{
	AXIS_VOLUME_SURVEY_WHOLE,
	AXIS_VOLUME_SURVEY_REFUSED,
	AXIS_VOLUME_SURVEY_OTHER_FS,
	AXIS_VOLUME_SURVEY_TOO_BIG
} AxisVolumeSurveyOutcome;

/* Whether the file at @path (bytes, relative to the folder surveyed; @name is
 * its last part) may be removed: asked of everything that is no folder, in the
 * order of the names.  A file that is not a regular one is refused whatever
 * this says; it is asked all the same, to say which it was. */
typedef gboolean (*AxisVolumeSurveyJudge)(
	const gchar       *path,
	const gchar       *name,
	const struct stat *st,
	gpointer           data
);

/**
 * axis_volume_write_survey_folder:
 * @parent: the directory the folder is in, on the guard's filesystem
 * @name: the folder's name in it (one component)
 * @ino: the inode the folder must have (the caller looked at it; not 0)
 * @judge: says of each file whether it may go
 * @outcome: (out): what refused, when nothing is returned without an error
 *
 * The first half of the other removal of a whole folder, for one that goes
 * only when everything in it is accounted for (an album's download, by the
 * rules of import/axis-import-folder.c): looks at the whole tree, changing
 * nothing, and remembers every file and folder in it.  Nothing is passed over:
 * a folder that cannot be opened or read, or a name that cannot be looked at
 * (one that went meanwhile too), is an error, and the caller tries again later.
 *
 * Returns: (nullable): the survey, when the judge let every file go; %NULL
 *   with @error for what could not be looked at or a refusal of the guard, and
 *   without one for what *@outcome says
 */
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
);

void
axis_volume_survey_free(AxisVolumeSurvey *survey);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisVolumeSurvey, axis_volume_survey_free)

/**
 * axis_volume_write_remove_surveyed:
 * @outcome: (out): removed; changed (a name leads to another file or folder
 *   than the survey saw, or its file has another size: it is left, and the
 *   removal stops there); not empty (something is in a folder that the survey
 *   did not see: the same)
 * @removed: (out): how many names inside the folder were removed
 * @where: (out) (nullable) (transfer full): what stopped it (bytes, relative to
 *   the folder; "" for the folder itself)
 *
 * The second half: removes the files of @survey and nothing else, each by its
 * name in the directory the survey holds open, and only while that name leads
 * to the very file the survey saw (device, inode, size), and the names of the
 * folders above it, up to @survey's own, to the very folders it holds (one that
 * was moved away since keeps what is in it; only a move between that look and
 * the one removal after it is not seen); then the folders,
 * deepest first, each by one rmdir, which the system refuses for a folder that
 * holds anything.  So what came into the folder after the survey stays, and
 * the folder with it.  A name that went meanwhile is passed over.
 *
 * Returns: %FALSE only for a refusal of the guard or an error of the system
 */
gboolean
axis_volume_write_remove_surveyed(
	AxisVolumeGuard          *guard,
	AxisVolumeSurvey         *survey,
	AxisVolumeFolderOutcome  *outcome,
	guint                    *removed,
	gchar                   **where,
	GError                  **error
);

/**
 * axis_volume_write_remove_empty_folder:
 * @parent: the directory the folder is in, on the guard's filesystem
 * @name: the folder's name in it (one component)
 * @ino: the inode the folder must have (the caller looked at it; not 0)
 * @outcome: (out): removed; gone (nothing at its name); not a folder (a
 *   symbolic link, a file: left as it is); changed (another inode: left as
 *   it is); another filesystem (a mount point: left as it is); not empty
 *   (something is in it: left as it is)
 *
 * The removal of a folder that is empty, and of nothing else: the folder
 * itself goes by one rmdir, which the system refuses for a folder that holds
 * anything, so a folder that was given a file or a folder after the caller
 * looked at it, even a moment before, keeps it and stays.  Nothing inside a
 * folder is ever removed here, and no symbolic link is followed.
 *
 * Returns: %FALSE only for a refusal of the guard or an error of the system
 */
gboolean
axis_volume_write_remove_empty_folder(
	AxisVolumeGuard           *guard,
	gint                       parent,
	const gchar               *name,
	guint64                    ino,
	AxisVolumeFolderOutcome   *outcome,
	GError                   **error
);

/**
 * axis_volume_write_remove_file:
 * @dir: the directory the file is in, on the guard's filesystem
 * @name: its name (one component)
 * @ino: the inode it must have
 * @outcome: (out): removed; gone (nothing at the name); changed (not a
 *   regular file, or another inode: left as it is)
 *
 * The other removal of a download's leftovers: the one file of a finished
 * Usenet job that its client put straight into the folder of Axis's
 * category, with no job folder of its own (the caller has decided that it
 * is that).  Only that name goes: a file with another name (the library's)
 * keeps it and its data.
 *
 * Returns: %FALSE only for a refusal of the guard or an error of the system
 */
gboolean
axis_volume_write_remove_file(
	AxisVolumeGuard            *guard,
	gint                        dir,
	const gchar                *name,
	guint64                     ino,
	AxisVolumeRecycledOutcome  *outcome,
	GError                    **error
);

/**
 * axis_volume_write_remove_file_since:
 * @reviewed_ns: as for axis_volume_write_remove_folder_since()
 *
 * As axis_volume_write_remove_file(); a file whose change time is at or after
 * @reviewed_ns (not 0) is left, as %AXIS_VOLUME_RECYCLED_CHANGED.
 */
gboolean
axis_volume_write_remove_file_since(
	AxisVolumeGuard            *guard,
	gint                        dir,
	const gchar                *name,
	guint64                     ino,
	gint64                      reviewed_ns,
	AxisVolumeRecycledOutcome  *outcome,
	GError                    **error
);

/**
 * axis_volume_write_remove_moved:
 * @dir: the download's directory, on the guard's filesystem
 * @name: the download's file in it (one component, not a temporary name)
 * @ino: the inode it had when it was copied (not 0)
 * @size: the size it had then
 * @mtime_ns: its modification time then, in nanoseconds since the epoch
 *   (not 0)
 * @ctime_ns: its change time then, the same way (not 0)
 *
 * The four are the AxisVolumeSourceId axis_volume_write_copy_temp() gave:
 * the file as it was read, not as it was found afterwards.
 * @outcome: (out): removed; gone (nothing at the name); changed (not a
 *   regular file, or another inode, size or time: left as it is)
 *
 * The end of a move across volumes: the download's file, of which a verified
 * copy is in the library (the caller has made sure of that), when it is still
 * the regular file copied, untouched since.  It is opened (without following
 * a link, and only once it is seen to be a regular file) and checked on the
 * descriptor: the inode and size can be another file's (one deleted by
 * something else and made again at its name), its times not.  Its name is
 * looked at again just before it goes, and only that name goes.
 *
 * Returns: %FALSE only for a refusal of the guard or an error of the system
 */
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
);

/*
 * The work area (conversions, add-conversion-execution).  Each of these
 * takes @work, a descriptor of the volume's work area: it must be the
 * directory AXIS_VOLUME_WORK_DIR at the top of the guard's volume (checked
 * by inode, each time), and every name in it must be one of
 * axis_volume_write_work_name_valid()'s.  A worker writes its output there;
 * the daemon settles it, renames a trial there, moves a verified output out
 * of it into the library under a temporary name, and removes its own files
 * from it.
 */

/**
 * axis_volume_write_import_claim:
 * @src_dir: the folder of the import folder the file is in, on the guard's
 *   filesystem
 * @src_name: the file's name there (one component, none of Axis's own)
 * @ino: the inode the caller checked it has
 * @work: the work area
 * @claim_name: its name in the work area
 *   (axis_volume_write_import_claim_name_valid())
 *
 * (add-books-module, stage 3.)  Takes a person's file out of an import
 * folder into the work area under a name that holds the item and the run, so
 * that no other program takes it half moved: one rename that never replaces
 * a name (or, where the filesystem has no RENAME_NOREPLACE, a link, checked,
 * and then the removal of its first name).  Its data, mode, owner and times
 * are not touched (its change time is the system's).  %G_IO_ERROR_EXISTS
 * when @claim_name is taken; %AXIS_STORAGE_ERROR_NOT_CONTAINED when
 * @src_name is not the regular file @ino.  Both folders are flushed after.
 *
 * Returns: %TRUE on success
 */
gboolean
axis_volume_write_import_claim(
	AxisVolumeGuard  *guard,
	gint              src_dir,
	const gchar      *src_name,
	guint64           ino,
	gint              work,
	const gchar      *claim_name,
	GError          **error
);

/* The undo of axis_volume_write_import_claim(), the same way: the file gets
 * @src_name in @src_dir back, never replacing a name (%G_IO_ERROR_EXISTS
 * when it is taken now: the claimed name is left as it is). */
gboolean
axis_volume_write_import_unclaim(
	AxisVolumeGuard  *guard,
	gint              work,
	const gchar      *claim_name,
	guint64           ino,
	gint              src_dir,
	const gchar      *src_name,
	GError          **error
);

/* A claimed file (@claim_name in the work area, the regular file @ino) gets
 * its place in a library folder on the same filesystem: @final_name in
 * @dir, never replacing a name (%G_IO_ERROR_EXISTS when it is taken: the
 * claimed name is left as it is). */
gboolean
axis_volume_write_import_place(
	AxisVolumeGuard  *guard,
	gint              work,
	const gchar      *claim_name,
	guint64           ino,
	gint              dir,
	const gchar      *final_name,
	GError          **error
);

/* A claimed file (@claim_name in the work area, the regular file @ino) gets
 * the temporary name @temp_name (axis_volume_write_temp_name_valid()) in @dir,
 * a library folder on the same filesystem, never replacing a name: to be
 * exchanged with the book's file there that a person asked Axis to replace
 * (axis_volume_write_swap()).  It has one of the two names at every moment. */
gboolean
axis_volume_write_import_stage(
	AxisVolumeGuard  *guard,
	gint              work,
	const gchar      *claim_name,
	guint64           ino,
	gint              dir,
	const gchar      *temp_name,
	GError          **error
);

/* The undo of axis_volume_write_import_stage(), the same way: the file gets
 * its claimed name back (%G_IO_ERROR_EXISTS when something has it: the
 * temporary name is left as it is). */
gboolean
axis_volume_write_import_unstage(
	AxisVolumeGuard  *guard,
	gint              dir,
	const gchar      *temp_name,
	guint64           ino,
	gint              work,
	const gchar      *claim_name,
	GError          **error
);

/**
 * axis_volume_write_work_create:
 * @work: the work area
 * @name: a name of Axis's (axis_volume_write_work_name_valid())
 *
 * Makes a new, empty file in the work area for the daemon to write (a DVD
 * title it assembles itself), never over an existing name.
 *
 * Returns: the file, open for writing, or -1 with @error
 */
gint
axis_volume_write_work_create(
	AxisVolumeGuard  *guard,
	gint              work,
	const gchar      *name,
	GError          **error
);

/**
 * axis_volume_write_settle:
 * @work: the work area
 * @name: the output's name in it
 * @ino: the inode it must lead to (a regular file with one link)
 * @mode: the permission bits to give it (masked with 0777)
 * @uid: the owner to give it
 * @gid: the group to give it
 * @mtime_sec, @mtime_nsec: the modification time to give it
 * @owner_must_match: a change of owner or group the system refuses is an
 *   error (%G_IO_ERROR_PERMISSION_DENIED); otherwise it is left as it is
 * @st: (out caller-allocates): what it is afterwards
 *
 * Gives a verified output its original's owner, group, permission bits and
 * modification time, and flushes it to the disk.  Its data is not touched.
 *
 * Returns: %TRUE on success
 */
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
);

/**
 * axis_volume_write_adopt:
 * @work: the work area
 * @name: the output's name in it
 * @ino: the inode it must lead to (a regular file with one link)
 * @dir: a directory of the library, on the guard's filesystem
 * @temp_name: a temporary name (axis_volume_write_temp_name_valid())
 *
 * Moves a verified output out of the work area into @dir under
 * @temp_name: a rename that never replaces a name (or a link and the
 * removal of the work-area name where the filesystem has no
 * RENAME_NOREPLACE).  When @temp_name does not lead to @ino afterwards the
 * name is put back and this fails with %AXIS_STORAGE_ERROR_NOT_CONTAINED.
 * Both directories are fsynced after.
 *
 * Returns: %TRUE on success
 */
gboolean
axis_volume_write_adopt(
	AxisVolumeGuard  *guard,
	gint              work,
	const gchar      *name,
	guint64           ino,
	gint              dir,
	const gchar      *temp_name,
	GError          **error
);

/**
 * axis_volume_write_hand_over:
 * @work: the work area
 * @temp_name: a temporary name (axis_volume_write_temp_name_valid()) in
 *   it: a verified copy that axis_volume_write_copy_temp() wrote there
 * @ino: the inode it must lead to (a regular file with one link)
 * @size: the size it must have
 * @dir: an ingest folder (add-books-module, stage 2), on the guard's
 *   filesystem
 * @final_name: the name it gets there: one component, none of Axis's own,
 *   not beginning with a dot
 * @mode: the permission bits to give it (masked with 0777)
 *
 * Hands a verified copy to the program that watches @dir: the file gets
 * @mode and is flushed to the disk, then leaves the work area for @dir under
 * @final_name by one rename that never replaces a name (or, where the
 * filesystem has no RENAME_NOREPLACE, a link and the removal of the
 * work-area name).  The folder never holds the file under another name,
 * nor a part of it: the program sees one whole file appear.  A name that is
 * taken fails with %G_IO_ERROR_EXISTS, changing nothing; a temporary name
 * that does not lead to @ino, or is not of @size, with
 * %AXIS_STORAGE_ERROR_NOT_CONTAINED.  Once the kernel has given the file its
 * name in @dir this succeeds: nothing at @final_name is looked at, moved or
 * removed after (the program may have taken the file at once, and another
 * file may be there).  Where the work-area name could not be removed after
 * a link it stays, a second name of the file handed over (said in the log).
 * Both directories are fsynced after.
 *
 * Returns: %TRUE when the file was handed over
 */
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
);

/**
 * axis_volume_write_rename_work:
 * @from: a name in the work area, leading to @ino
 * @to: the name it gets there, never replacing one (%G_IO_ERROR_EXISTS)
 *
 * A trial's output gets its kept name.
 *
 * Returns: %TRUE on success
 */
gboolean
axis_volume_write_rename_work(
	AxisVolumeGuard  *guard,
	gint              work,
	const gchar      *from,
	guint64           ino,
	const gchar      *to,
	GError          **error
);

/**
 * axis_volume_write_unlink_work:
 * @name: a name of Axis's in the work area
 * @ino: the inode it must lead to; 0 when not known (a leftover is
 *   listed with its inode, so the tidy job always knows it)
 * @removed: (out) (optional): whether a name was removed (%FALSE: it was
 *   not there)
 *
 * Removes a file of the work area: an output that failed, was rejected or
 * was left behind, or a trial whose time has come.  Refuses (changing
 * nothing, with %AXIS_STORAGE_ERROR_NOT_CONTAINED) something that is not a
 * regular file or not the inode expected.
 *
 * Returns: %TRUE when the name is gone (or was not there)
 */
gboolean
axis_volume_write_unlink_work(
	AxisVolumeGuard  *guard,
	gint              work,
	const gchar      *name,
	guint64           ino,
	gboolean         *removed,
	GError          **error
);

/* ── The EPUB copies of books (add-books-module, stage 2c) ───────── */

/* AXIS_VOLUME_CONVERTED_DIR at the top of the guard's volume, made when it
 * is missing (*@created), the top flushed after it was made (a failed flush
 * fails).  Returns the folder (the caller closes it), or -1. */
gint
axis_volume_write_converted_dir(
	AxisVolumeGuard  *guard,
	gboolean         *created,
	GError          **error
);

/* What is at @name, an EPUB copy's name, in the folder @dir of EPUB copies
 * before a run's rename: a regular file or a symbolic link is removed (a
 * link is never followed); anything else is refused, left as it is, with
 * %AXIS_STORAGE_ERROR_NOT_CONTAINED.  Nothing there: %TRUE. */
gboolean
axis_volume_write_converted_clear(
	AxisVolumeGuard  *guard,
	gint              dir,
	const gchar      *name,
	gboolean         *removed,
	GError          **error
);

/* The tidy: removes the copy @name of @dir only while it is the regular
 * file @ino of @size that was listed. */
gboolean
axis_volume_write_converted_remove(
	AxisVolumeGuard  *guard,
	gint              dir,
	const gchar      *name,
	guint64           ino,
	guint64           size,
	gboolean         *removed,
	GError          **error
);

/* A run's flushed EPUB, @work_name (leading to @ino) in the work area @work,
 * gets the name @final_name in the folder @dir of EPUB copies, by a rename
 * that never replaces a name (%G_IO_ERROR_EXISTS: nothing changed), or a
 * link and the removal of the work name where there is no
 * RENAME_NOREPLACE; then @dir is flushed, and a failure of that flush fails
 * (the copy has its name, which a later take-up finds). */
gboolean
axis_volume_write_converted_place(
	AxisVolumeGuard  *guard,
	gint              work,
	const gchar      *work_name,
	guint64           ino,
	gint              dir,
	const gchar      *final_name,
	GError          **error
);

G_END_DECLS

#endif /* AXIS_VOLUME_WRITE_H */
