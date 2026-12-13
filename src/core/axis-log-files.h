/*
 * axis-log-files.h - Axis's own log files, written and rotated by Axis
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (log-files.)  Beside standard error, which stays as it is, the daemon
 * writes four files into one folder (log.dir, by default the folder logs in
 * the data directory):
 *
 *   axis.log     every line standard error gets, in the same format
 *   access.log   one line for each request to the web interface
 *   api.log      one line for each request to the worker API and the
 *                portal API, naming the worker or the portal token
 *   audit.log    the lines that begin "audit: " (also in axis.log)
 *
 * Rotation is Axis's own, the same under Compose, Kubernetes or a bare
 * install.  A file that would grow past log.max_size is renamed to
 * <name>.1, the one before to <name>.2 and so on, and a new file is begun;
 * of each log the newest log.keep rotated files are kept (audit.log:
 * log.keep_audit), the rest removed.  Then the folder is held to
 * log.max_total: while the log files in it (these names and their rotated
 * files, nothing else) add up to more, the oldest rotated file is removed.
 *
 * Writing never waits for the disk.  A line is put on a queue in memory,
 * whichever thread logs it, and one thread of the files' own writes the
 * queue out, in batches, with one write() for each file in each batch and
 * no fsync: lines of different threads are never interleaved, and a line
 * is never cut by a rotation.  A queue that holds
 * %AXIS_LOG_FILES_QUEUE_BYTES (the disk is slower than the lines come) takes
 * no more lines: they are counted, and axis.log says how many when it has
 * caught up.
 *
 * Every file is opened in the folder by name, with O_NOFOLLOW (a symbolic
 * link planted at a log's name is refused, never followed) and O_NONBLOCK
 * until it is seen to be a regular file; files are created with mode 0640
 * and the folder with 0750.  The folder may itself be a link that an
 * administrator made; a folder every user may write is refused.  The folder is looked at before each batch: when
 * it was removed or replaced, it is created again (its last part only) and
 * the files begun again.  When it cannot be created or written, that is said
 * once on standard error, kept for the page Log files and the notice, and
 * the lines are dropped until it can be (tried again every
 * %AXIS_LOG_FILES_RETRY_S); nothing else stops.
 *
 * The crash report (core/axis-crash.h) goes to standard error only: its
 * handler writes nothing that could wait on a disk, so axis.log does not
 * have it.
 */

#ifndef AXIS_LOG_FILES_H
#define AXIS_LOG_FILES_H

#include <glib.h>

#include "core/axis-log.h"

G_BEGIN_DECLS

#define AXIS_LOG_FILES_DEFAULT_MAX_BYTES   (G_GUINT64_CONSTANT(10) * 1024 * 1024)
#define AXIS_LOG_FILES_DEFAULT_KEEP        10
#define AXIS_LOG_FILES_DEFAULT_KEEP_AUDIT  20
#define AXIS_LOG_FILES_DEFAULT_MAX_TOTAL   (G_GUINT64_CONSTANT(500) * 1024 * 1024)
#define AXIS_LOG_FILES_MAX_KEEP            1000

/* The folder's name in the data directory when log.dir is not set. */
#define AXIS_LOG_FILES_DEFAULT_DIR_NAME    "logs"

/* What the queue holds at most before lines are dropped. */
#define AXIS_LOG_FILES_QUEUE_BYTES         (4 * 1024 * 1024)

/* A message longer than this is cut, in the files only, and says so. */
#define AXIS_LOG_FILES_MAX_MESSAGE         8000

/* A folder or a file that could not be opened is tried again after this. */
#define AXIS_LOG_FILES_RETRY_S             5

/**
 * AxisLogStream:
 * @AXIS_LOG_STREAM_MAIN: axis.log
 * @AXIS_LOG_STREAM_ACCESS: access.log
 * @AXIS_LOG_STREAM_API: api.log
 * @AXIS_LOG_STREAM_AUDIT: audit.log
 */
typedef enum
{
	AXIS_LOG_STREAM_MAIN,
	AXIS_LOG_STREAM_ACCESS,
	AXIS_LOG_STREAM_API,
	AXIS_LOG_STREAM_AUDIT,
	AXIS_LOG_N_STREAMS
} AxisLogStream;

/* The file name of @stream ("access.log"). */
const gchar *
axis_log_stream_file_name(AxisLogStream stream);

/**
 * axis_log_files_name_is_log:
 * @name: a file name, as a page or an address gives it
 * @keep: the most rotated files of a log there are (0: the current files
 *   only); audit.log's own count is not looked at, so pass the larger
 * @stream: (out) (optional): which log
 * @index: (out) (optional): 0 for the current file, else its number
 *
 * Returns: %TRUE when @name is exactly one of the four names, or one of
 *   them, a dot and a number from 1 to @keep written without a leading zero
 */
gboolean
axis_log_files_name_is_log(
	const gchar   *name,
	guint          keep,
	AxisLogStream *stream,
	guint         *index
);

typedef struct
{
	const gchar   *dir;		/* absolute; its last part is created */
	guint64        max_bytes;	/* 0: the default */
	guint          keep;		/* rotated files of each log */
	guint          keep_audit;	/* of audit.log */
	guint64        max_total;	/* 0: the default */
	gsize          queue_bytes;	/* 0: %AXIS_LOG_FILES_QUEUE_BYTES */
} AxisLogFilesOptions;

/* @options with the defaults: no folder, 10 MiB, 10, 20 and 500 MiB. */
void
axis_log_files_options_init(AxisLogFilesOptions *options);

typedef struct _AxisLogFiles AxisLogFiles;

/**
 * axis_log_files_open:
 * @options: where and how; copied
 * @error: why the folder cannot be used
 *
 * Creates the folder when it is missing (its last part, mode 0750), opens
 * it, begins axis.log in it (so a folder that cannot be written is refused
 * here), removes the rotated files beyond the counts kept, holds the folder
 * to its cap, and starts the writing thread.  Blocks on the file system.
 *
 * Returns: (transfer full) (nullable): the files, or %NULL and @error when
 *   the folder cannot be created, is a symbolic link or not a folder, may be
 *   written by every user, or cannot be written
 */
AxisLogFiles *
axis_log_files_open(
	const AxisLogFilesOptions  *options,
	GError                    **error
);

/**
 * axis_log_files_write:
 * @line: one line, without its newline; a newline or a control character
 *   in it is the caller's to have escaped
 * @len: its length, or -1
 *
 * Queues @line for @stream; never blocks on the disk.  Thread-safe.
 */
void
axis_log_files_write(
	AxisLogFiles  *self,
	AxisLogStream  stream,
	const gchar   *line,
	gssize         len
);

/* Waits until every line queued before the call is written (or dropped). */
void
axis_log_files_flush(AxisLogFiles *self);

/* Flushes, stops the thread, closes the files and frees @self.  @self must
 * not be the installed files any more (axis_log_files_shutdown()). */
void
axis_log_files_close(AxisLogFiles *self);

/* Tests: the writing thread takes nothing from the queue while paused, so a
 * test can fill it. */
void
axis_log_files_set_paused(
	AxisLogFiles *self,
	gboolean      paused
);

/* ── The process's files ─────────────────────────────────────────── */

/**
 * axis_log_files_install:
 * @files: (transfer full): the files the process writes from now on
 *
 * The log writer (core/axis-log.h) and the access log
 * (web/axis-access-log.h) write to the installed files.  The lines kept
 * since axis_log_files_keep_early() are queued first.
 */
void
axis_log_files_install(AxisLogFiles *files);

/* Uninstalls and closes the installed files, if any; flushes first. */
void
axis_log_files_shutdown(void);

/* Writes @line (as axis_log_files_write()) to the installed files; nothing
 * when none are installed.  Thread-safe. */
void
axis_log_files_write_installed(
	AxisLogStream  stream,
	const gchar   *line,
	gssize         len
);

/* Flushes the installed files, if any. */
void
axis_log_files_flush_installed(void);

/**
 * axis_log_files_keep_early:
 * @keep: %TRUE to keep the lines of axis.log and audit.log written before
 *   any files are installed (at most 64 KiB, the first ones), %FALSE to
 *   drop what was kept and keep nothing more
 *
 * So that axis.log begins with the start-up that came before its folder was
 * known.  Off unless a program turns it on.
 */
void
axis_log_files_keep_early(gboolean keep);

/**
 * axis_log_files_set_off:
 * @dir: (nullable): the folder that was to be written, %NULL when the
 *   configuration turned the files off
 * @why: (nullable): why it is not written, %NULL when the configuration
 *   turned the files off
 *
 * Records why no files are installed, for the page and the notice.
 */
void
axis_log_files_set_off(
	const gchar *dir,
	const gchar *why
);

/* What the page Log files shows, read at once. */
typedef struct
{
	gboolean  installed;	/* files are installed */
	gboolean  configured_off;	/* log.files is false */
	gchar    *dir;		/* nullable */
	gchar    *problem;	/* why lines are not written now; %NULL while they are */
	gint64    problem_us;	/* since when (real time), 0 for none */
	guint64   max_bytes;
	guint     keep;
	guint     keep_audit;
	guint64   max_total;
	guint64   lost;		/* lines not written since the start */
} AxisLogFilesState;

void
axis_log_files_get_state(AxisLogFilesState *state);

void
axis_log_files_state_clear(AxisLogFilesState *state);

/* One file of the folder, as the writing thread last saw it. */
typedef struct
{
	gchar   *name;
	guint64  size;
	gint64   modified_us;	/* real time */
} AxisLogFileInfo;

void
axis_log_file_info_free(AxisLogFileInfo *info);

/**
 * axis_log_files_list_installed:
 *
 * The log files of the installed files' folder, each log's current file
 * then its rotated files from the newest, as the writing thread last saw
 * them (after each batch, and after each rotation): a page reads them
 * without touching the disk.
 *
 * Returns: (transfer full) (element-type AxisLogFileInfo) (nullable): the
 *   files, %NULL when none are installed
 */
GPtrArray *
axis_log_files_list_installed(void);

/* ── Access lines ────────────────────────────────────────────────── */

/* The longest a field of an access line may be, in bytes, before it is cut
 * and ends with "...". */
#define AXIS_ACCESS_MAX_PATH   1024
#define AXIS_ACCESS_MAX_NAME   128

/**
 * AxisAccessEntry:
 * @time_us: when the request ended (real time)
 * @caller: (nullable): api.log only: "worker:<name>" or "portal:<id>"
 * @user: (nullable): who was signed in
 * @client: (nullable): the client's address
 * @method: the request's method
 * @path: the request's path, without its query, any secret in it masked
 * @status: the status answered (0: none was)
 * @bytes: the bytes of the response's body that were written
 * @duration_us: from the request's first byte to its end
 */
typedef struct
{
	gint64       time_us;
	const gchar *caller;
	const gchar *user;
	const gchar *client;
	const gchar *method;
	const gchar *path;
	guint        status;
	guint64      bytes;
	gint64       duration_us;
} AxisAccessEntry;

/**
 * axis_log_files_format_access:
 * @with_caller: the api.log form, with the caller after the time
 *
 * The text form, fields separated by one space, "-" for an empty one:
 *
 *   TIME [CALLER] USER CLIENT METHOD PATH STATUS BYTES MS
 *
 * A byte of a field that is a control character, a space, '"', '\' or
 * DEL, or that is not part of valid UTF-8, is written as \xHH, so that a
 * field is always one word and a line one line.  The JSON form is one
 * object with the members time, caller (api.log only), user, client,
 * method, path, status, bytes and ms, null for a field that is empty.
 *
 * Returns: (transfer full): the line, without a newline
 */
gchar *
axis_log_files_format_access(
	const AxisAccessEntry *entry,
	AxisLogFormat          format,
	gboolean               with_caller
);

/**
 * axis_log_files_mask_path:
 * @path: a request's path
 * @secret_prefixes: (nullable) (array zero-terminated=1): prefixes such as
 *   "/play/file/" whose next part is a secret
 *
 * Returns: (transfer full): @path with the part after such a prefix, up to
 *   the next '/', replaced by "[hidden]"
 */
gchar *
axis_log_files_mask_path(
	const gchar        *path,
	const gchar *const *secret_prefixes
);

G_END_DECLS

#endif /* AXIS_LOG_FILES_H */
