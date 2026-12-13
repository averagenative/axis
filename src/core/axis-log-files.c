/*
 * axis-log-files.c - Axis's own log files, written and rotated by Axis
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Producers (any thread) put lines on the queue under the lock; the one
 * writing thread takes the whole queue at once and writes it out without
 * the lock, so a thread that logs waits for a list append, never for the
 * disk.  Everything about the folder and the open files (dirfd, files[]) is
 * the writing thread's alone once axis_log_files_open() has returned.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "core/axis-log-files.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <gio/gio.h>

/* A line longer than this is cut, as a last resort (callers keep theirs
 * shorter: a message is cut at %AXIS_LOG_FILES_MAX_MESSAGE). */
#define MAX_LINE (16 * 1024)

/* The lines kept before any files are installed. */
#define EARLY_BYTES (64 * 1024)

static const gchar *const stream_names[AXIS_LOG_N_STREAMS] = {
	"axis.log", "access.log", "api.log", "audit.log"
};

typedef struct
{
	AxisLogStream stream;
	gsize         len;
	gchar         text[1];	/* len bytes and a zero */
} Line;

typedef struct
{
	gint     fd;		/* -1: not open */
	guint64  size;		/* on disk, with what the batch has added so far */
	gboolean broken;	/* its last open or write failed */
	gint64   retry_us;	/* monotonic: not tried again before */
} File;

struct _AxisLogFiles
{
	gchar    *dir;
	guint64   max_bytes;
	guint     keep;
	guint     keep_audit;
	guint64   max_total;
	gsize     queue_limit;

	GMutex    lock;
	GCond     wake;		/* the thread waits on it */
	GCond     idle;		/* a flush waits on it */
	GQueue    queue;	/* (lock) of Line* */
	gsize     queued_bytes;	/* (lock) */
	guint64   queued;	/* (lock) lines ever queued */
	guint64   handled;	/* (lock) of them, written or dropped */
	guint64   overflow;	/* (lock) lines a full queue refused, not said yet */
	guint64   lost;		/* (lock) lines not written since the start */
	gboolean  sleeping;	/* (lock) the thread waits on @wake */
	gboolean  stopping;	/* (lock) */
	gboolean  paused;	/* (lock) */
	gchar    *problem;	/* (lock) why lines are not written now, or NULL */
	gint64    problem_us;	/* (lock) */
	GPtrArray *seen;	/* (lock) of AxisLogFileInfo*: the folder's log files */
	GThread  *thread;

	/* The writing thread's own. */
	gint      dirfd;
	dev_t     dir_dev;
	ino_t     dir_ino;
	gboolean  dir_broken;
	gint64    dir_retry_us;
	gboolean  need_tidy;
	File      files[AXIS_LOG_N_STREAMS];
};

/* ── Names ──────────────────────────────────────────────────────── */

const gchar *
axis_log_stream_file_name(AxisLogStream stream)
{
	if ((guint)stream >= AXIS_LOG_N_STREAMS)
		return "axis.log";
	return stream_names[stream];
}

gboolean
axis_log_files_name_is_log(
	const gchar   *name,
	guint          keep,
	AxisLogStream *stream,
	guint         *index
){
	guint i;

	if (name == NULL)
		return FALSE;
	for (i = 0; i < AXIS_LOG_N_STREAMS; i++) {
		gsize n = strlen(stream_names[i]);
		const gchar *p;
		guint64 value = 0;

		if (strncmp(name, stream_names[i], n) != 0)
			continue;
		p = name + n;
		if (*p == '\0') {
			if (stream != NULL)
				*stream = (AxisLogStream)i;
			if (index != NULL)
				*index = 0;
			return TRUE;
		}
		if (*p != '.' || p[1] < '1' || p[1] > '9')
			return FALSE;
		for (p++; *p != '\0'; p++) {
			if (*p < '0' || *p > '9')
				return FALSE;
			value = value * 10 + (guint64)(*p - '0');
			if (value > keep)
				return FALSE;
		}
		if (stream != NULL)
			*stream = (AxisLogStream)i;
		if (index != NULL)
			*index = (guint)value;
		return TRUE;
	}
	return FALSE;
}

/* "access.log" for 0, "access.log.3" for 3. */
static gchar *
file_name(
	AxisLogStream stream,
	guint         index
){
	if (index == 0)
		return g_strdup(stream_names[stream]);
	return g_strdup_printf("%s.%u", stream_names[stream], index);
}

static guint
keep_of(
	const AxisLogFiles *self,
	AxisLogStream       stream
){
	return stream == AXIS_LOG_STREAM_AUDIT ? self->keep_audit : self->keep;
}

/* ── Saying what goes wrong ─────────────────────────────────────── */

/* A line of Axis's log straight to standard error, from the writing thread:
 * not through GLib, whose writer would queue it for the files that fail. */
static void
tell(
	GLogLevelFlags  level,
	const gchar    *message
){
	g_autofree gchar *line = axis_log_get_format() == AXIS_LOG_FORMAT_JSON ?
		axis_log_format_json(level, "axis", message) : axis_log_format(level, "axis", message);
	g_autofree gchar *out = g_strconcat(line, "\n", NULL);
	gsize done = 0;
	gsize len = strlen(out);

	if (!axis_log_should_write(level, axis_log_get_level()))
		return;
	while (done < len) {
		gssize n = write(STDERR_FILENO, out + done, len - done);

		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return;
		done += (gsize)n;
	}
}

/* Something cannot be written: kept for the page and the notice, and said
 * on standard error when it begins. */
static void
fail(
	AxisLogFiles *self,
	const gchar  *text
){
	gboolean was;

	g_mutex_lock(&self->lock);
	was = self->problem != NULL;
	g_free(self->problem);
	self->problem = g_strdup(text);
	if (!was)
		self->problem_us = g_get_real_time();
	g_mutex_unlock(&self->lock);
	if (!was) {
		g_autofree gchar *message = g_strdup_printf("Axis cannot write its log files: %s. It goes on without "
			"them, and tries again every %d seconds; its log still goes to standard error", text,
			AXIS_LOG_FILES_RETRY_S);

		tell(G_LOG_LEVEL_WARNING, message);
	}
}

/* Everything that failed works again. */
static void
mended(AxisLogFiles *self)
{
	gboolean was;
	guint i;

	if (self->dir_broken)
		return;
	for (i = 0; i < AXIS_LOG_N_STREAMS; i++) {
		if (self->files[i].broken)
			return;
	}
	g_mutex_lock(&self->lock);
	was = self->problem != NULL;
	g_clear_pointer(&self->problem, g_free);
	self->problem_us = 0;
	g_mutex_unlock(&self->lock);
	if (was) {
		g_autofree gchar *message = g_strdup_printf("Axis writes its log files in %s again", self->dir);

		tell(G_LOG_LEVEL_MESSAGE, message);
	}
}

/* ── The folder and the files ───────────────────────────────────── */

static void
close_file(File *file)
{
	if (file->fd >= 0)
		close(file->fd);
	file->fd = -1;
	file->size = 0;
}

static void
close_all(AxisLogFiles *self)
{
	guint i;

	for (i = 0; i < AXIS_LOG_N_STREAMS; i++)
		close_file(&self->files[i]);
	if (self->dirfd >= 0)
		close(self->dirfd);
	self->dirfd = -1;
}

/* Says why the folder cannot be used, in @problem. */
static gboolean
open_folder(
	AxisLogFiles  *self,
	gchar        **problem
){
	struct stat st;
	gint fd;

	if (mkdir(self->dir, 0750) != 0 && errno != EEXIST) {
		*problem = g_strdup_printf("the log folder %s cannot be created: %s", self->dir, g_strerror(errno));
		return FALSE;
	}
	/* The folder itself may be a link an administrator made (to a larger
	 * disk); the files in it may not. */
	fd = open(self->dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (fd < 0) {
		gint saved = errno;

		*problem = saved == ENOTDIR ?
			g_strdup_printf("the log folder %s is not a folder", self->dir) :
			g_strdup_printf("the log folder %s cannot be opened: %s", self->dir, g_strerror(saved));
		return FALSE;
	}
	/* One every user may write is not Axis's own: anyone could put a file
	 * at a log's name before Axis does. */
	if (fstat(fd, &st) != 0 || (st.st_mode & S_IWOTH) != 0) {
		close(fd);
		*problem = g_strdup_printf("the log folder %s may be written by every user; Axis writes no log file there. "
			"Make it the folder of Axis's user alone (chmod 0750)", self->dir);
		return FALSE;
	}
	self->dirfd = fd;
	self->dir_dev = st.st_dev;
	self->dir_ino = st.st_ino;
	self->need_tidy = TRUE;
	return TRUE;
}

/* Says why the file cannot be used, in @problem. */
static gboolean
open_file(
	AxisLogFiles   *self,
	AxisLogStream   stream,
	gchar         **problem
){
	File *file = &self->files[stream];
	struct stat st;
	gint fd;
	gint flags;

	/* Non-blocking until it is seen to be a file: a FIFO planted at the name
	 * would otherwise hold the open until something read it. */
	fd = openat(self->dirfd, stream_names[stream], O_WRONLY | O_APPEND | O_CREAT | O_NOFOLLOW | O_CLOEXEC |
		O_NOCTTY | O_NONBLOCK, 0640);
	if (fd < 0) {
		gint saved = errno;

		*problem = saved == ELOOP ?
			g_strdup_printf("%s in %s is a symbolic link, and Axis does not write through one", stream_names[stream],
				self->dir) :
			g_strdup_printf("%s in %s cannot be opened: %s", stream_names[stream], self->dir, g_strerror(saved));
		return FALSE;
	}
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
		close(fd);
		*problem = g_strdup_printf("%s in %s is not a regular file, and Axis writes only to one", stream_names[stream],
			self->dir);
		return FALSE;
	}
	flags = fcntl(fd, F_GETFL);
	if (flags >= 0)
		(void)fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);
	file->fd = fd;
	file->size = (guint64)st.st_size;
	return TRUE;
}

/* Whether @stream's file is open, opening the folder and the file when they
 * are not and their wait is over. */
static gboolean
file_ready(
	AxisLogFiles  *self,
	AxisLogStream  stream,
	gint64         now
){
	File *file = &self->files[stream];
	g_autofree gchar *problem = NULL;

	if (file->fd >= 0)
		return TRUE;
	if (self->dirfd < 0) {
		if (now < self->dir_retry_us)
			return FALSE;
		if (!open_folder(self, &problem)) {
			self->dir_broken = TRUE;
			self->dir_retry_us = now + AXIS_LOG_FILES_RETRY_S * G_USEC_PER_SEC;
			fail(self, problem);
			return FALSE;
		}
		self->dir_broken = FALSE;
	}
	if (now < file->retry_us)
		return FALSE;
	if (!open_file(self, stream, &problem)) {
		file->broken = TRUE;
		file->retry_us = now + AXIS_LOG_FILES_RETRY_S * G_USEC_PER_SEC;
		fail(self, problem);
		return FALSE;
	}
	file->broken = FALSE;
	return TRUE;
}

/*
 * Before a batch: a folder that was removed or replaced (another folder at
 * its path, or none) is given up, and so is a file that was removed; both
 * are begun again when there is a line for them.
 */
static void
check_folder(AxisLogFiles *self)
{
	struct stat st;
	guint i;

	if (self->dirfd < 0)
		return;
	if (stat(self->dir, &st) != 0 || !S_ISDIR(st.st_mode) || st.st_dev != self->dir_dev ||
	    st.st_ino != self->dir_ino) {
		close_all(self);
		return;
	}
	for (i = 0; i < AXIS_LOG_N_STREAMS; i++) {
		File *file = &self->files[i];

		if (file->fd < 0)
			continue;
		if (fstat(file->fd, &st) != 0 || st.st_nlink == 0)
			close_file(file);
		else
			file->size = (guint64)st.st_size;
	}
}

/* @stream's file becomes <name>.1, each rotated one moves up, and the one
 * beyond the count kept goes. */
static void
rotate(
	AxisLogFiles  *self,
	AxisLogStream  stream
){
	guint keep = keep_of(self, stream);
	guint i;

	close_file(&self->files[stream]);
	if (keep == 0) {
		(void)unlinkat(self->dirfd, stream_names[stream], 0);
	} else {
		g_autofree gchar *last = file_name(stream, keep);

		(void)unlinkat(self->dirfd, last, 0);
		for (i = keep - 1; i >= 1; i--) {
			g_autofree gchar *from = file_name(stream, i);
			g_autofree gchar *to = file_name(stream, i + 1);

			(void)renameat(self->dirfd, from, self->dirfd, to);
		}
		{
			g_autofree gchar *first = file_name(stream, 1);

			if (renameat(self->dirfd, stream_names[stream], self->dirfd, first) != 0 && errno != ENOENT) {
				g_autofree gchar *problem = g_strdup_printf("%s in %s cannot be rotated: %s", stream_names[stream],
					self->dir, g_strerror(errno));

				/* It goes on growing rather than losing lines. */
				fail(self, problem);
			}
		}
	}
	self->need_tidy = TRUE;
}

void
axis_log_file_info_free(AxisLogFileInfo *info)
{
	if (info == NULL)
		return;
	g_free(info->name);
	g_free(info);
}

static AxisLogFileInfo *
info_new(
	const gchar       *name,
	const struct stat *st
){
	AxisLogFileInfo *info = g_new0(AxisLogFileInfo, 1);

	info->name = g_strdup(name);
	info->size = (guint64)st->st_size;
	info->modified_us = (gint64)st->st_mtim.tv_sec * G_USEC_PER_SEC + st->st_mtim.tv_nsec / 1000;
	return info;
}

/* Each log's current file, then its rotated ones from the newest. */
static gint
by_log(
	gconstpointer a,
	gconstpointer b
){
	const AxisLogFileInfo *x = *(AxisLogFileInfo *const *)a;
	const AxisLogFileInfo *y = *(AxisLogFileInfo *const *)b;
	AxisLogStream xs = AXIS_LOG_STREAM_MAIN;
	AxisLogStream ys = AXIS_LOG_STREAM_MAIN;
	guint xi = 0;
	guint yi = 0;

	(void)axis_log_files_name_is_log(x->name, G_MAXUINT, &xs, &xi);
	(void)axis_log_files_name_is_log(y->name, G_MAXUINT, &ys, &yi);
	if (xs != ys)
		return xs < ys ? -1 : 1;
	if (xi != yi)
		return xi < yi ? -1 : 1;
	return 0;
}

/* What the page lists, from the writing thread: @seen (transfer full) when
 * the folder was read, else the open files' sizes and times are brought up
 * to date.  A page copies the list under the lock. */
static void
publish(
	AxisLogFiles *self,
	GPtrArray    *seen
){
	struct stat st[AXIS_LOG_N_STREAMS];
	gboolean open[AXIS_LOG_N_STREAMS];
	guint i;
	guint j;

	if (seen != NULL) {
		g_ptr_array_sort(seen, by_log);
		g_mutex_lock(&self->lock);
		if (self->seen != NULL)
			g_ptr_array_unref(self->seen);
		self->seen = seen;
		g_mutex_unlock(&self->lock);
		return;
	}
	for (i = 0; i < AXIS_LOG_N_STREAMS; i++)
		open[i] = self->files[i].fd >= 0 && fstat(self->files[i].fd, &st[i]) == 0;
	g_mutex_lock(&self->lock);
	if (self->seen == NULL)
		self->seen = g_ptr_array_new_with_free_func((GDestroyNotify)axis_log_file_info_free);
	for (i = 0; i < AXIS_LOG_N_STREAMS; i++) {
		gboolean found = FALSE;

		if (!open[i])
			continue;
		for (j = 0; j < self->seen->len && !found; j++) {
			AxisLogFileInfo *info = g_ptr_array_index(self->seen, j);

			if (strcmp(info->name, stream_names[i]) == 0) {
				info->size = (guint64)st[i].st_size;
				info->modified_us = (gint64)st[i].st_mtim.tv_sec * G_USEC_PER_SEC + st[i].st_mtim.tv_nsec / 1000;
				found = TRUE;
			}
		}
		if (!found) {
			g_ptr_array_add(self->seen, info_new(stream_names[i], &st[i]));
			g_ptr_array_sort(self->seen, by_log);
		}
	}
	g_mutex_unlock(&self->lock);
}

typedef struct
{
	gchar   *name;
	gint64   mtime_ns;
	guint    index;
	guint64  size;
} Rotated;

static gint
oldest_first(
	gconstpointer a,
	gconstpointer b
){
	const Rotated *x = a;
	const Rotated *y = b;

	if (x->mtime_ns != y->mtime_ns)
		return x->mtime_ns < y->mtime_ns ? -1 : 1;
	/* At the same time, the higher number is the older. */
	if (x->index != y->index)
		return x->index > y->index ? -1 : 1;
	return strcmp(x->name, y->name);
}

/*
 * Rotated files beyond the count kept go; then, while the log files of the
 * folder (these four names and their rotated files, regular files only)
 * add up to more than the cap, the oldest rotated file goes.  A file of any
 * other name is neither counted nor touched.
 */
static void
tidy(AxisLogFiles *self)
{
	g_autoptr(GArray) rotated = g_array_new(FALSE, FALSE, sizeof(Rotated));
	GPtrArray *seen = g_ptr_array_new_with_free_func((GDestroyNotify)axis_log_file_info_free);
	guint64 total = 0;
	struct dirent *entry;
	DIR *dir;
	gint fd;
	guint i;

	self->need_tidy = FALSE;
	fd = fcntl(self->dirfd, F_DUPFD_CLOEXEC, 3);
	if (fd < 0) {
		g_ptr_array_unref(seen);
		return;
	}
	dir = fdopendir(fd);
	if (dir == NULL) {
		close(fd);
		g_ptr_array_unref(seen);
		return;
	}
	rewinddir(dir);
	while ((entry = readdir(dir)) != NULL) {
		AxisLogStream stream;
		guint index;
		struct stat st;

		if (!axis_log_files_name_is_log(entry->d_name, G_MAXUINT, &stream, &index))
			continue;
		if (fstatat(self->dirfd, entry->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0 || !S_ISREG(st.st_mode))
			continue;
		if (index > keep_of(self, stream)) {
			(void)unlinkat(self->dirfd, entry->d_name, 0);
			continue;
		}
		total += (guint64)st.st_size;
		if (index == 0)
			g_ptr_array_add(seen, info_new(entry->d_name, &st));
		if (index > 0) {
			Rotated r;

			r.name = g_strdup(entry->d_name);
			r.mtime_ns = (gint64)st.st_mtim.tv_sec * G_GINT64_CONSTANT(1000000000) + st.st_mtim.tv_nsec;
			r.index = index;
			r.size = (guint64)st.st_size;
			g_array_append_val(rotated, r);
		}
	}
	closedir(dir);

	g_array_sort(rotated, oldest_first);
	for (i = 0; i < rotated->len; i++) {
		Rotated *r = &g_array_index(rotated, Rotated, i);

		if (total > self->max_total && unlinkat(self->dirfd, r->name, 0) == 0) {
			total -= MIN(total, r->size);
		} else {
			AxisLogFileInfo *info = g_new0(AxisLogFileInfo, 1);

			info->name = g_strdup(r->name);
			info->size = r->size;
			info->modified_us = r->mtime_ns / 1000;
			g_ptr_array_add(seen, info);
		}
		g_free(r->name);
	}
	publish(self, seen);
}

/* Writes @buf to @stream's file; on a failure the lines are lost and the
 * file is begun again later. */
static gboolean
write_out(
	AxisLogFiles  *self,
	AxisLogStream  stream,
	GString       *buf,
	guint          lines,
	guint64       *lost
){
	File *file = &self->files[stream];
	gsize done = 0;

	while (done < buf->len) {
		gssize n = write(file->fd, buf->str + done, buf->len - done);

		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0) {
			g_autofree gchar *problem = g_strdup_printf("%s in %s cannot be written: %s", stream_names[stream],
				self->dir, n < 0 ? g_strerror(errno) : "nothing was written");

			close_file(file);
			file->broken = TRUE;
			file->retry_us = g_get_monotonic_time() + AXIS_LOG_FILES_RETRY_S * G_USEC_PER_SEC;
			fail(self, problem);
			*lost += lines;
			g_string_truncate(buf, 0);
			return FALSE;
		}
		done += (gsize)n;
	}
	g_string_truncate(buf, 0);
	return TRUE;
}

/* The lines of @batch for @stream, in their order, rotating between two
 * lines when the next would take the file past its size. */
static void
write_stream(
	AxisLogFiles  *self,
	AxisLogStream  stream,
	GQueue        *batch,
	gint64         now,
	guint64       *lost
){
	g_autoptr(GString) buf = NULL;
	guint pending = 0;
	GList *l;

	for (l = batch->head; l != NULL; l = l->next) {
		Line *line = l->data;
		File *file = &self->files[stream];

		if (line->stream != stream)
			continue;
		if (!file_ready(self, stream, now)) {
			(*lost)++;
			continue;
		}
		if (buf == NULL)
			buf = g_string_sized_new(4096);
		if (file->size > 0 && file->size + line->len + 1 > self->max_bytes) {
			if (buf->len > 0 && !write_out(self, stream, buf, pending, lost)) {
				pending = 0;
				(*lost)++;
				continue;
			}
			pending = 0;
			rotate(self, stream);
			if (!file_ready(self, stream, now)) {
				(*lost)++;
				continue;
			}
		}
		g_string_append_len(buf, line->text, (gssize)line->len);
		g_string_append_c(buf, '\n');
		file->size += line->len + 1;
		pending++;
	}
	if (buf != NULL && buf->len > 0 && self->files[stream].fd >= 0)
		(void)write_out(self, stream, buf, pending, lost);
}

static Line *
line_new(
	AxisLogStream  stream,
	const gchar   *text,
	gsize          len
){
	Line *line = g_malloc(sizeof(Line) + len);

	line->stream = stream;
	line->len = len;
	memcpy(line->text, text, len);
	line->text[len] = '\0';
	return line;
}

/* One batch, on the writing thread.  Returns how many of its lines were
 * not written. */
static guint64
write_batch(
	AxisLogFiles *self,
	GQueue       *batch,
	guint64       overflow
){
	gint64 now = g_get_monotonic_time();
	guint64 lost = 0;
	guint i;

	check_folder(self);
	if (overflow > 0) {
		g_autofree gchar *message = g_strdup_printf("%" G_GUINT64_FORMAT " log %s not written to the log files: they "
			"came faster than the disk took them", overflow, overflow == 1 ? "line was" : "lines were");
		g_autofree gchar *text = axis_log_get_format() == AXIS_LOG_FORMAT_JSON ?
			axis_log_format_json(G_LOG_LEVEL_WARNING, "axis", message) :
			axis_log_format(G_LOG_LEVEL_WARNING, "axis", message);

		g_queue_push_head(batch, line_new(AXIS_LOG_STREAM_MAIN, text, strlen(text)));
	}
	for (i = 0; i < AXIS_LOG_N_STREAMS; i++)
		write_stream(self, (AxisLogStream)i, batch, now, &lost);
	if (self->need_tidy && self->dirfd >= 0)
		tidy(self);
	else
		publish(self, NULL);
	mended(self);
	return lost;
}

static gpointer
writer_thread(gpointer data)
{
	AxisLogFiles *self = data;

	g_mutex_lock(&self->lock);
	for (;;) {
		GQueue batch = G_QUEUE_INIT;
		guint64 overflow;
		guint64 lost;
		guint n;

		while (!self->stopping && (self->paused || (g_queue_is_empty(&self->queue) && self->overflow == 0))) {
			self->sleeping = TRUE;
			g_cond_wait(&self->wake, &self->lock);
			self->sleeping = FALSE;
		}
		if (g_queue_is_empty(&self->queue) && self->overflow == 0)
			break;	/* stopping, and nothing is left */
		batch = self->queue;
		g_queue_init(&self->queue);
		self->queued_bytes = 0;
		overflow = self->overflow;
		self->overflow = 0;
		n = g_queue_get_length(&batch);
		g_mutex_unlock(&self->lock);

		lost = write_batch(self, &batch, overflow);
		g_queue_clear_full(&batch, g_free);

		g_mutex_lock(&self->lock);
		self->handled += n;
		self->lost += lost;
		g_cond_broadcast(&self->idle);
	}
	g_mutex_unlock(&self->lock);
	return NULL;
}

/* ── Lifetime ───────────────────────────────────────────────────── */

void
axis_log_files_options_init(AxisLogFilesOptions *options)
{
	g_return_if_fail(options != NULL);

	memset(options, 0, sizeof(*options));
	options->max_bytes = AXIS_LOG_FILES_DEFAULT_MAX_BYTES;
	options->keep = AXIS_LOG_FILES_DEFAULT_KEEP;
	options->keep_audit = AXIS_LOG_FILES_DEFAULT_KEEP_AUDIT;
	options->max_total = AXIS_LOG_FILES_DEFAULT_MAX_TOTAL;
}

AxisLogFiles *
axis_log_files_open(
	const AxisLogFilesOptions  *options,
	GError                    **error
){
	AxisLogFiles *self;
	g_autofree gchar *problem = NULL;
	guint i;

	g_return_val_if_fail(options != NULL, NULL);

	if (options->dir == NULL || !g_path_is_absolute(options->dir)) {
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "the log folder must be an absolute path");
		return NULL;
	}
	self = g_new0(AxisLogFiles, 1);
	self->dir = g_strdup(options->dir);
	self->max_bytes = options->max_bytes > 0 ? options->max_bytes : AXIS_LOG_FILES_DEFAULT_MAX_BYTES;
	self->keep = MIN(options->keep, AXIS_LOG_FILES_MAX_KEEP);
	self->keep_audit = MIN(options->keep_audit, AXIS_LOG_FILES_MAX_KEEP);
	self->max_total = options->max_total > 0 ? options->max_total : AXIS_LOG_FILES_DEFAULT_MAX_TOTAL;
	self->queue_limit = options->queue_bytes > 0 ? options->queue_bytes : AXIS_LOG_FILES_QUEUE_BYTES;
	self->dirfd = -1;
	for (i = 0; i < AXIS_LOG_N_STREAMS; i++)
		self->files[i].fd = -1;
	g_mutex_init(&self->lock);
	g_cond_init(&self->wake);
	g_cond_init(&self->idle);
	g_queue_init(&self->queue);

	/* The folder, and axis.log in it: one that cannot be written is said
	 * now, and no thread is started for it. */
	if (!open_folder(self, &problem) || !open_file(self, AXIS_LOG_STREAM_MAIN, &problem)) {
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, problem);
		close_all(self);
		g_mutex_clear(&self->lock);
		g_cond_clear(&self->wake);
		g_cond_clear(&self->idle);
		g_free(self->dir);
		g_free(self);
		return NULL;
	}
	tidy(self);
	self->thread = g_thread_new("axis-log-files", writer_thread, self);
	return self;
}

void
axis_log_files_write(
	AxisLogFiles  *self,
	AxisLogStream  stream,
	const gchar   *text,
	gssize         len
){
	gsize n;
	Line *line;

	g_return_if_fail(self != NULL && text != NULL && (guint)stream < AXIS_LOG_N_STREAMS);

	n = len < 0 ? strlen(text) : (gsize)len;
	if (n > MAX_LINE)
		n = MAX_LINE;
	/* Made outside the lock: the copy is the only work. */
	line = line_new(stream, text, n);

	g_mutex_lock(&self->lock);
	if (self->stopping || self->queued_bytes + n + 1 > self->queue_limit) {
		self->overflow++;
		self->lost++;
	} else {
		g_queue_push_tail(&self->queue, line);
		self->queued_bytes += n + 1;
		self->queued++;
		line = NULL;
	}
	if (self->sleeping && !self->paused && !self->stopping)
		g_cond_signal(&self->wake);
	g_mutex_unlock(&self->lock);
	g_free(line);
}

void
axis_log_files_flush(AxisLogFiles *self)
{
	guint64 target;

	g_return_if_fail(self != NULL);

	g_mutex_lock(&self->lock);
	target = self->queued;
	if (self->sleeping && !g_queue_is_empty(&self->queue))
		g_cond_signal(&self->wake);
	while (self->handled < target && !self->paused && self->thread != NULL)
		g_cond_wait(&self->idle, &self->lock);
	g_mutex_unlock(&self->lock);
}

void
axis_log_files_set_paused(
	AxisLogFiles *self,
	gboolean      paused
){
	g_return_if_fail(self != NULL);

	g_mutex_lock(&self->lock);
	self->paused = paused;
	g_cond_signal(&self->wake);
	g_mutex_unlock(&self->lock);
}

void
axis_log_files_close(AxisLogFiles *self)
{
	if (self == NULL)
		return;

	g_mutex_lock(&self->lock);
	self->stopping = TRUE;
	self->paused = FALSE;
	g_cond_signal(&self->wake);
	g_mutex_unlock(&self->lock);
	if (self->thread != NULL)
		g_thread_join(self->thread);
	self->thread = NULL;

	close_all(self);
	g_queue_clear_full(&self->queue, g_free);
	g_mutex_clear(&self->lock);
	g_cond_clear(&self->wake);
	g_cond_clear(&self->idle);
	g_free(self->problem);
	if (self->seen != NULL)
		g_ptr_array_unref(self->seen);
	g_free(self->dir);
	g_free(self);
}

/* ── The process's files ─────────────────────────────────────────── */

static GRWLock       installed_lock;
static AxisLogFiles *installed;		/* (installed_lock) */
static gchar        *off_dir;		/* (installed_lock) */
static gchar        *off_why;		/* (installed_lock) */
static gboolean      off_by_config;	/* (installed_lock) */

static GMutex        early_lock;
static GPtrArray    *early;		/* (early_lock) of Line* */
static gsize         early_bytes;	/* (early_lock) */
static gint          keeping_early;	/* atomic */

void
axis_log_files_keep_early(gboolean keep)
{
	g_mutex_lock(&early_lock);
	g_atomic_int_set(&keeping_early, keep ? 1 : 0);
	if (!keep) {
		g_clear_pointer(&early, g_ptr_array_unref);
		early_bytes = 0;
	}
	g_mutex_unlock(&early_lock);
}

static void
keep_early_line(
	AxisLogStream  stream,
	const gchar   *text,
	gsize          len
){
	g_mutex_lock(&early_lock);
	if (g_atomic_int_get(&keeping_early) && early_bytes + len + 1 <= EARLY_BYTES) {
		if (early == NULL)
			early = g_ptr_array_new_with_free_func(g_free);
		g_ptr_array_add(early, line_new(stream, text, len));
		early_bytes += len + 1;
	}
	g_mutex_unlock(&early_lock);
}

void
axis_log_files_install(AxisLogFiles *files)
{
	AxisLogFiles *old;
	guint i;

	g_rw_lock_writer_lock(&installed_lock);
	old = installed;
	installed = files;
	g_clear_pointer(&off_dir, g_free);
	g_clear_pointer(&off_why, g_free);
	off_by_config = FALSE;
	/* The start-up, first: no other line can come between, as every writer
	 * waits for this lock. */
	g_mutex_lock(&early_lock);
	for (i = 0; files != NULL && early != NULL && i < early->len; i++) {
		const Line *line = g_ptr_array_index(early, i);

		axis_log_files_write(files, line->stream, line->text, (gssize)line->len);
	}
	g_clear_pointer(&early, g_ptr_array_unref);
	early_bytes = 0;
	g_atomic_int_set(&keeping_early, 0);
	g_mutex_unlock(&early_lock);
	g_rw_lock_writer_unlock(&installed_lock);

	axis_log_files_close(old);
}

void
axis_log_files_shutdown(void)
{
	AxisLogFiles *files;

	g_rw_lock_writer_lock(&installed_lock);
	files = installed;
	installed = NULL;
	g_rw_lock_writer_unlock(&installed_lock);
	axis_log_files_close(files);
}

void
axis_log_files_write_installed(
	AxisLogStream  stream,
	const gchar   *line,
	gssize         len
){
	if (line == NULL)
		return;
	g_rw_lock_reader_lock(&installed_lock);
	if (installed != NULL)
		axis_log_files_write(installed, stream, line, len);
	else if (g_atomic_int_get(&keeping_early) &&
	         (stream == AXIS_LOG_STREAM_MAIN || stream == AXIS_LOG_STREAM_AUDIT))
		keep_early_line(stream, line, MIN(len < 0 ? strlen(line) : (gsize)len, (gsize)MAX_LINE));
	g_rw_lock_reader_unlock(&installed_lock);
}

void
axis_log_files_flush_installed(void)
{
	g_rw_lock_reader_lock(&installed_lock);
	if (installed != NULL)
		axis_log_files_flush(installed);
	g_rw_lock_reader_unlock(&installed_lock);
}

void
axis_log_files_set_off(
	const gchar *dir,
	const gchar *why
){
	g_rw_lock_writer_lock(&installed_lock);
	g_free(off_dir);
	g_free(off_why);
	off_dir = g_strdup(dir);
	off_why = g_strdup(why);
	off_by_config = dir == NULL && why == NULL;
	g_rw_lock_writer_unlock(&installed_lock);
}

void
axis_log_files_get_state(AxisLogFilesState *state)
{
	g_return_if_fail(state != NULL);

	memset(state, 0, sizeof(*state));
	g_rw_lock_reader_lock(&installed_lock);
	if (installed != NULL) {
		AxisLogFiles *self = installed;

		state->installed = TRUE;
		state->dir = g_strdup(self->dir);
		state->max_bytes = self->max_bytes;
		state->keep = self->keep;
		state->keep_audit = self->keep_audit;
		state->max_total = self->max_total;
		g_mutex_lock(&self->lock);
		state->problem = g_strdup(self->problem);
		state->problem_us = self->problem_us;
		state->lost = self->lost;
		g_mutex_unlock(&self->lock);
	} else {
		state->configured_off = off_by_config;
		state->dir = g_strdup(off_dir);
		state->problem = g_strdup(off_why);
	}
	g_rw_lock_reader_unlock(&installed_lock);
}

GPtrArray *
axis_log_files_list_installed(void)
{
	GPtrArray *list = NULL;
	guint i;

	g_rw_lock_reader_lock(&installed_lock);
	if (installed != NULL) {
		list = g_ptr_array_new_with_free_func((GDestroyNotify)axis_log_file_info_free);
		g_mutex_lock(&installed->lock);
		for (i = 0; installed->seen != NULL && i < installed->seen->len; i++) {
			const AxisLogFileInfo *seen = g_ptr_array_index(installed->seen, i);
			AxisLogFileInfo *info = g_new0(AxisLogFileInfo, 1);

			info->name = g_strdup(seen->name);
			info->size = seen->size;
			info->modified_us = seen->modified_us;
			g_ptr_array_add(list, info);
		}
		g_mutex_unlock(&installed->lock);
	}
	g_rw_lock_reader_unlock(&installed_lock);
	return list;
}

void
axis_log_files_state_clear(AxisLogFilesState *state)
{
	if (state == NULL)
		return;
	g_clear_pointer(&state->dir, g_free);
	g_clear_pointer(&state->problem, g_free);
}

/* ── Access lines ────────────────────────────────────────────────── */

/* @value, at most @max bytes of it (cut at a character, then "..."), as
 * one word: see axis_log_files_format_access(). */
static void
append_word(
	GString     *out,
	const gchar *value,
	gsize        max
){
	gsize len;
	gsize take;
	gboolean valid;
	gsize i;

	if (value == NULL || *value == '\0') {
		g_string_append_c(out, '-');
		return;
	}
	len = strlen(value);
	valid = g_utf8_validate(value, (gssize)len, NULL);
	take = MIN(len, max);
	if (valid) {
		/* Back to the start of a character. */
		while (take > 0 && take < len && ((guchar)value[take] & 0xc0) == 0x80)
			take--;
	}
	for (i = 0; i < take; i++) {
		guchar c = (guchar)value[i];

		if (c <= 0x20 || c == 0x7f || c == '"' || c == '\\' || (c >= 0x80 && !valid))
			g_string_append_printf(out, "\\x%02x", (guint)c);
		else
			g_string_append_c(out, (gchar)c);
	}
	if (take < len)
		g_string_append(out, "...");
}

/* @value, cut as append_word() cuts it, as a JSON string or null. */
static void
append_json_value(
	GString     *out,
	const gchar *value,
	gsize        max
){
	g_autofree gchar *cut = NULL;
	gsize len;

	if (value == NULL || *value == '\0') {
		g_string_append(out, "null");
		return;
	}
	len = strlen(value);
	if (len > max) {
		gsize take = max;

		while (take > 0 && ((guchar)value[take] & 0xc0) == 0x80)
			take--;
		cut = g_strdup_printf("%.*s...", (gint)take, value);
		value = cut;
	}
	axis_log_append_json_string(out, value);
}

gchar *
axis_log_files_format_access(
	const AxisAccessEntry *entry,
	AxisLogFormat          format,
	gboolean               with_caller
){
	g_autofree gchar *stamp = NULL;
	gint64 ms;
	GString *out;

	g_return_val_if_fail(entry != NULL, NULL);

	stamp = axis_log_stamp(entry->time_us);
	ms = MAX(entry->duration_us, 0) / 1000;
	out = g_string_sized_new(160);
	if (format == AXIS_LOG_FORMAT_JSON) {
		g_string_append(out, "{\"time\":");
		axis_log_append_json_string(out, stamp);
		if (with_caller) {
			g_string_append(out, ",\"caller\":");
			append_json_value(out, entry->caller, AXIS_ACCESS_MAX_NAME);
		}
		g_string_append(out, ",\"user\":");
		append_json_value(out, entry->user, AXIS_ACCESS_MAX_NAME);
		g_string_append(out, ",\"client\":");
		append_json_value(out, entry->client, AXIS_ACCESS_MAX_NAME);
		g_string_append(out, ",\"method\":");
		append_json_value(out, entry->method, 16);
		g_string_append(out, ",\"path\":");
		append_json_value(out, entry->path, AXIS_ACCESS_MAX_PATH);
		g_string_append_printf(out, ",\"status\":%u,\"bytes\":%" G_GUINT64_FORMAT ",\"ms\":%" G_GINT64_FORMAT "}",
			entry->status, entry->bytes, ms);
		return g_string_free(out, FALSE);
	}
	g_string_append(out, stamp);
	if (with_caller) {
		g_string_append_c(out, ' ');
		append_word(out, entry->caller, AXIS_ACCESS_MAX_NAME);
	}
	g_string_append_c(out, ' ');
	append_word(out, entry->user, AXIS_ACCESS_MAX_NAME);
	g_string_append_c(out, ' ');
	append_word(out, entry->client, AXIS_ACCESS_MAX_NAME);
	g_string_append_c(out, ' ');
	append_word(out, entry->method, 16);
	g_string_append_c(out, ' ');
	append_word(out, entry->path, AXIS_ACCESS_MAX_PATH);
	g_string_append_printf(out, " %u %" G_GUINT64_FORMAT " %" G_GINT64_FORMAT, entry->status, entry->bytes, ms);
	return g_string_free(out, FALSE);
}

gchar *
axis_log_files_mask_path(
	const gchar        *path,
	const gchar *const *secret_prefixes
){
	guint i;

	if (path == NULL)
		return NULL;
	for (i = 0; secret_prefixes != NULL && secret_prefixes[i] != NULL; i++) {
		gsize n = strlen(secret_prefixes[i]);
		const gchar *rest;
		const gchar *end;

		if (strncmp(path, secret_prefixes[i], n) != 0)
			continue;
		rest = path + n;
		if (*rest == '\0')
			break;
		end = strchr(rest, '/');
		return g_strdup_printf("%.*s[hidden]%s", (gint)n, path, end != NULL ? end : "");
	}
	return g_strdup(path);
}
