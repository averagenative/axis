/*
 * axis-music-fix-file.c - Fix tags: one song's file, looked at and never
 * written
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 6, task 8.4; design.md section 13, Which files Fix
 * tags writes, and The comparison and the plan.)  What a comparison of tags
 * reads of a file: its identity, its tag region, the old tags after its
 * audio, its SELinux label, and each thing that would keep a run from
 * writing it.  The file is only ever opened for reading.  A lease on a file of
 * another owner is taken and given back at once, which changes nothing of
 * it.
 *
 * A fault of the system is never a file's reason: a disk that is away or
 * does not read gives an error, and the comparison stores nothing.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "modules/music/axis-music-fix-private.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/capability.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/xattr.h>
#include <unistd.h>

#include "import/axis-import-watch.h"
#include "probe/axis-probe-file.h"
#include "storage/axis-storage-fs.h"
#include "storage/axis-volume-lease.h"

void
axis_music_fix_file_free(AxisMusicFixFile *file)
{
	if (file == NULL)
		return;
	g_free(file->root_path);
	g_free(file->rel_path);
	g_free(file->codec);
	g_free(file->recorded_release);
	g_free(file->region_sum);
	g_free(file->audio_sum);
	g_free(file->selinux);
	g_clear_pointer(&file->ape_keys, g_ptr_array_unref);
	g_clear_pointer(&file->release_ids, g_ptr_array_unref);
	axis_music_fix_old_free(file->old);
	g_free(file);
}

void
axis_music_fix_file_leave(
	AxisMusicFixFile *file,
	const gchar      *reason
){
	if (file->reason == NULL)
		file->reason = reason;
}

/* ── Reading ────────────────────────────────────────────────────── */

typedef struct
{
	gint     fd;
	gint     failed;	/* the errno of a read that failed, 0 for none */
	gboolean cut;		/* the file ended before its size */
} Reader;

/* AxisMusicTagReadAt. */
static gboolean
read_at(
	gpointer  data,
	guint64   offset,
	guint8   *buffer,
	gsize     length
){
	Reader *reader = data;

	while (length > 0) {
		gssize n = pread(reader->fd, buffer, length, (off_t)offset);

		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0) {
			reader->failed = errno;
			return FALSE;
		}
		if (n == 0) {
			reader->cut = TRUE;
			return FALSE;
		}
		buffer += n;
		offset += (guint64)n;
		length -= (gsize)n;
	}
	return TRUE;
}

static guint32
le32(const guint8 *p)
{
	return (guint32)p[0] | (guint32)p[1] << 8 | (guint32)p[2] << 16 | (guint32)p[3] << 24;
}

/* Whether an APEv2 item named @key is of a field that Axis owns, by the names
 * that taggers give them there. */
static gboolean
ape_key_owned(const gchar *key)
{
	static const gchar *const names[] = { "title", "artist", "album artist", "albumartist", "album", "track", "disc",
		"year", "originaldate", "originalyear", "label", "barcode", "catalognumber", "media", "compilation",
		"releasetype", "releasestatus", "releasecountry", "asin", "script" };
	guint i;

	if (g_ascii_strncasecmp(key, "musicbrainz_", 12) == 0)
		return TRUE;
	for (i = 0; i < G_N_ELEMENTS(names); i++) {
		if (g_ascii_strcasecmp(key, names[i]) == 0)
			return TRUE;
	}
	return FALSE;
}

/* The names of the items in the @length bytes of @items: each has its value's
 * length, its flags, its name ended by a NUL, and its value. */
static void
ape_keys(
	const guint8 *items,
	gsize         length,
	GPtrArray    *keys
){
	gsize at = 0;

	while (length - at > 8 && keys->len < AXIS_MUSIC_FIX_APE_KEYS) {
		const gsize value = le32(items + at);
		const gchar *key = (const gchar *)items + at + 8;
		const gchar *end = memchr(key, 0, length - at - 8);
		gsize n;
		gsize i;

		if (end == NULL)
			return;
		n = (gsize)(end - key);
		if (n < 2 || n > 255)
			return;
		for (i = 0; i < n; i++) {
			if (key[i] < 0x20 || key[i] > 0x7e)
				return;
		}
		if (ape_key_owned(key))
			g_ptr_array_add(keys, g_strdup(key));
		at += 8 + n + 1;
		if (value > length - at)
			return;
		at += value;
	}
}

/* The old tags after the audio of @file, by their fixed bytes: an ID3v1 tag
 * (128 bytes from the end) and an APEv2 tag (its last 32 bytes at the end, or
 * before an ID3v1 tag).  @from: where the audio begins. */
static gboolean
old_tags(
	Reader           *reader,
	AxisMusicFixFile *file,
	guint64           from
){
	guint64 end = (guint64)file->st.st_size;
	guint8 tail[128];
	guint8 foot[32];
	g_autofree guint8 *items = NULL;
	guint64 size;
	gsize length;

	if (end < from + sizeof(tail) || end < sizeof(tail))
		return TRUE;
	if (!read_at(reader, end - sizeof(tail), tail, sizeof(tail)))
		return FALSE;
	if (memcmp(tail, "TAG", 3) == 0) {
		file->id3v1 = TRUE;
		end -= sizeof(tail);
	}
	if (end < from + sizeof(foot))
		return TRUE;
	if (!read_at(reader, end - sizeof(foot), foot, sizeof(foot)))
		return FALSE;
	if (memcmp(foot, "APETAGEX", 8) != 0)
		return TRUE;
	file->apev2 = TRUE;
	size = le32(foot + 12);	/* (its items and these 32 bytes) */
	if (size <= sizeof(foot) || size > end - from)
		return TRUE;
	length = (gsize)MIN(size - sizeof(foot), AXIS_MUSIC_FIX_APE_READ);
	items = g_malloc(length);
	if (!read_at(reader, end - size, items, length))
		return FALSE;
	ape_keys(items, length, file->ape_keys);
	return TRUE;
}

/* The ID3v2 version of an MP3 by its first bytes, for a tag that the reader
 * may refuse. */
static gboolean
id3_version(
	Reader           *reader,
	AxisMusicFixFile *file
){
	guint8 head[10];

	file->id3_version = "none";
	if (file->st.st_size < (off_t)sizeof(head))
		return TRUE;
	if (!read_at(reader, 0, head, sizeof(head)))
		return FALSE;
	if (memcmp(head, "ID3", 3) == 0)
		file->id3_version = head[3] == 2 ? "2.2" : head[3] == 3 ? "2.3" : head[3] == 4 ? "2.4" : NULL;
	return TRUE;
}

/* ── What would keep a run from writing it ──────────────────────── */

/* The extended attribute @name of @fd: its bytes in *@value (nullable) and
 * TRUE when it has one.  *@failed: the system could not say. */
static gboolean
attribute(
	AxisMusic    *self,
	gint          fd,
	const gchar  *name,
	gchar       **value,
	gint         *failed
){
	gchar bytes[1024];
	gssize n;

	if (self->fix_hooks != NULL && self->fix_hooks->attribute != NULL)
		n = self->fix_hooks->attribute(name, bytes, sizeof(bytes));
	else
		n = fgetxattr(fd, name, bytes, sizeof(bytes));
	if (n < 0 && errno != ERANGE) {
		if (errno != ENODATA && errno != ENOTSUP)
			*failed = errno;
		return FALSE;
	}
	if (value != NULL && n > 0)
		*value = g_utf8_make_valid(bytes, (gssize)strnlen(bytes, (gsize)n));
	return TRUE;
}

/* Whether this process has the capability @which. */
static gboolean
capable(
	AxisMusic *self,
	gint       which
){
	struct __user_cap_header_struct head = { _LINUX_CAPABILITY_VERSION_3, 0 };
	struct __user_cap_data_struct data[_LINUX_CAPABILITY_U32S_3];

	if (self->fix_hooks != NULL && self->fix_hooks->other_owner)
		return self->fix_hooks->may_chown;
	memset(data, 0, sizeof(data));
	if (syscall(SYS_capget, &head, data) != 0)
		return FALSE;
	return (data[CAP_TO_INDEX(which)].effective & CAP_TO_MASK(which)) != 0;
}

static gboolean
in_group(gid_t gid)
{
	g_autofree gid_t *groups = NULL;
	gint n;
	gint i;

	if (gid == getegid())
		return TRUE;
	n = getgroups(0, NULL);
	if (n <= 0)
		return FALSE;
	groups = g_new0(gid_t, n);
	n = getgroups(n, groups);
	for (i = 0; i < n; i++) {
		if (groups[i] == gid)
			return TRUE;
	}
	return FALSE;
}

/* The disk, the folder, the owner and the attributes of the open file.
 * %FALSE for an error of the system. */
static gboolean
rights(
	AxisMusic            *self,
	const AxisProbeFile  *open,
	AxisMusicFixFile     *file,
	GError              **error
){
	const gboolean own = file->st.st_uid == geteuid() && !(self->fix_hooks != NULL && self->fix_hooks->other_owner);
	g_autofree gchar *folder = NULL;
	AxisStorageFsInfo info;
	gint failed = 0;
	guint64 magic;

	if (!axis_storage_fs_info(open->dir_fd, &info, &failed))
		goto system;
	magic = self->fix_hooks != NULL && self->fix_hooks->fs_type != 0 ? self->fix_hooks->fs_type : info.magic;
	if (file->st.st_nlink > 1)
		axis_music_fix_file_leave(file, "hard_link");
	if (info.read_only)
		axis_music_fix_file_leave(file, "disk_read_only");
	if (!axis_volume_lease_fs_type(magic))
		axis_music_fix_file_leave(file, "filesystem");
	if (faccessat(open->dir_fd, ".", W_OK | X_OK, AT_EACCESS) != 0) {
		if (errno != EACCES && errno != EROFS && errno != EPERM) {
			failed = errno;
			goto system;
		}
		axis_music_fix_file_leave(file, "folder_not_writable");
	}
	if ((file->st.st_mode & S_IWUSR) == 0)
		axis_music_fix_file_leave(file, "read_only");
	if ((!own || !in_group(file->st.st_gid)) && !capable(self, CAP_CHOWN))
		axis_music_fix_file_leave(file, "owner");
	/* (A program that writes into it now is the run's to meet.) */
	if (!own && file->reason == NULL) {
		const AxisImportWatchLease lease = self->fix_hooks != NULL && self->fix_hooks->no_lease ?
			AXIS_IMPORT_WATCH_LEASE_UNKNOWN : axis_import_watch_lease(open->fd);

		if (lease == AXIS_IMPORT_WATCH_LEASE_UNKNOWN)
			axis_music_fix_file_leave(file, "no_lease");
	}
	if (attribute(self, open->fd, "security.ima", NULL, &failed) ||
	    attribute(self, open->fd, "security.evm", NULL, &failed))
		axis_music_fix_file_leave(file, "integrity");
	g_clear_pointer(&file->selinux, g_free);
	(void)attribute(self, open->fd, "security.selinux", &file->selinux, &failed);
	(void)attribute(self, open->dir_fd, "security.selinux", &folder, &failed);
	file->selinux_differs = file->selinux != NULL && folder != NULL && strcmp(file->selinux, folder) != 0;
	if (failed != 0)
		goto system;
	return TRUE;

system:
	g_set_error(error, G_IO_ERROR, g_io_error_from_errno(failed), "Cannot look at a song's file: %s", g_strerror(failed));
	return FALSE;
}

/* ── The look ───────────────────────────────────────────────────── */

static gboolean
same_file(
	const struct stat *a,
	const struct stat *b
){
	return a->st_ino == b->st_ino && a->st_dev == b->st_dev && a->st_size == b->st_size &&
		a->st_mtim.tv_sec == b->st_mtim.tv_sec && a->st_mtim.tv_nsec == b->st_mtim.tv_nsec &&
		a->st_ctim.tv_sec == b->st_ctim.tv_sec && a->st_ctim.tv_nsec == b->st_ctim.tv_nsec;
}

gboolean
axis_music_fix_file_look(
	AxisMusic         *self,
	AxisVolumeGuard   *guard,
	AxisMusicFixFile  *file,
	AxisMusicTagFile **tags,
	GCancellable      *cancellable,
	GError           **error
){
	const gboolean again = file->looked;
	const struct stat first = file->st;
	g_autoptr(AxisMusicTagFile) got = NULL;
	g_autoptr(GError) local = NULL;
	g_autofree gchar *why = NULL;
	g_autofree gchar *sum = NULL;
	AxisMusicTagRefusal refusal = AXIS_MUSIC_TAG_REFUSAL_NONE;
	AxisMusicTagKind kind;
	AxisProbeFile open;
	Reader reader = { -1, 0, FALSE };
	struct stat after;
	gboolean ok = FALSE;

	*tags = NULL;
	if (!axis_probe_file_open(guard, file->root_path, file->rel_path, &open, &local)) {
		/* (The disk was there when the guard was taken, or the error is the
		 * storage's.) */
		if (g_error_matches(local, G_IO_ERROR, G_IO_ERROR_NOT_FOUND) ||
		    g_error_matches(local, G_IO_ERROR, G_IO_ERROR_INVALID_DATA)) {
			axis_music_fix_file_leave(file, again ? "changing" : "not_there");
			return TRUE;
		}
		if (g_error_matches(local, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED)) {
			axis_music_fix_file_leave(file, "unreadable");
			return TRUE;
		}
		g_propagate_error(error, g_steal_pointer(&local));
		return FALSE;
	}
	reader.fd = open.fd;
	file->st = open.st;
	if (again && !same_file(&first, &open.st)) {
		axis_music_fix_file_leave(file, "changing");
		ok = TRUE;
		goto out;
	}
	file->looked = TRUE;
	if (!again) {
		file->ape_keys = g_ptr_array_new_with_free_func(g_free);
		if (!rights(self, &open, file, error))
			goto out;
	}
	/* What the probe says it is; the bytes must say the same. */
	kind = file->codec == NULL ? AXIS_MUSIC_TAG_NONE : g_str_has_prefix(file->codec, "mp3") ? AXIS_MUSIC_TAG_MP3 :
		strcmp(file->codec, "flac") == 0 ? AXIS_MUSIC_TAG_FLAC : AXIS_MUSIC_TAG_NONE;
	if (kind == AXIS_MUSIC_TAG_NONE) {
		axis_music_fix_file_leave(file, "format");
		ok = TRUE;
		goto out;
	}
	file->audio = kind == AXIS_MUSIC_TAG_MP3 ? "mp3" : "flac";
	if (!again && kind == AXIS_MUSIC_TAG_MP3 && !id3_version(&reader, file))
		goto unread;
	got = axis_music_tag_file_read_full(read_at, &reader, (guint64)open.st.st_size, &refusal, &why);
	if (got == NULL) {
		if (reader.failed != 0 || reader.cut || refusal == AXIS_MUSIC_TAG_REFUSAL_READ_FAILED)
			goto unread;
		axis_music_fix_file_leave(file, axis_music_tag_refusal_name(refusal));
	} else if (got->kind != kind) {
		axis_music_fix_file_leave(file, axis_music_tag_refusal_name(AXIS_MUSIC_TAG_REFUSAL_NOT_MP3_OR_FLAC));
		g_clear_pointer(&got, axis_music_tag_file_free);
	}
	if (got != NULL) {
		sum = g_compute_checksum_for_data(G_CHECKSUM_SHA256, got->region != NULL ? got->region : (const guint8 *)"",
			(gsize)got->audio);
		if (again) {
			if (g_strcmp0(sum, file->region_sum) != 0)
				axis_music_fix_file_leave(file, "changing");
			/* (Its whole audio, in pieces; not of a file that is another one
			 * by less.) */
			if (file->reason == NULL && file->old != NULL && file->old->audio_sum != NULL && !axis_music_fix_old_apart(file)) {
				g_free(file->audio_sum);
				file->audio_sum = axis_music_tag_audio_sum(read_at, &reader, got->audio, (guint64)open.st.st_size, cancellable);
				if (file->audio_sum == NULL && !reader.cut && reader.failed == 0 &&
				    g_cancellable_set_error_if_cancelled(cancellable, error))
					goto out;
				if (file->audio_sum == NULL)
					goto unread;
				file->audio_read = (guint64)open.st.st_size - got->audio;
			}
		} else {
			file->region_sum = g_steal_pointer(&sum);
			file->read = TRUE;
			file->release_ids = axis_music_tag_file_release_ids(got);
			/* (The first frames are read again, by the writer's other way.) */
			file->audio_begins = axis_music_tag_audio_begins(read_at, &reader, (guint64)open.st.st_size, got);
			if (reader.failed != 0 || reader.cut)
				goto unread;
		}
	}
	if (!again && !old_tags(&reader, file, got != NULL ? got->audio : 0))
		goto unread;
	if (fstat(open.fd, &after) != 0) {
		reader.failed = errno;
		goto unread;
	}
	if (!same_file(&open.st, &after))
		axis_music_fix_file_leave(file, "changing");
	else
		*tags = g_steal_pointer(&got);
	ok = TRUE;
	goto out;

unread:
	if (reader.cut) {
		axis_music_fix_file_leave(file, "changing");
		ok = TRUE;
	} else {
		if (reader.failed == 0)
			reader.failed = EIO;
		g_set_error(error, G_IO_ERROR, g_io_error_from_errno(reader.failed), "Cannot read a song's file: %s",
			g_strerror(reader.failed));
	}

out:
	axis_probe_file_close(&open);
	return ok;
}
