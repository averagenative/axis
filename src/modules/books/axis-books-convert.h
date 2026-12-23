/*
 * axis-books-convert.h - the EPUB copies that Axis makes of the books'
 * files of the MOBI family
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-books-module, stage 2c: design.md section 6e.)  A book's file of the
 * MOBI family (MOBI, AZW, AZW3) in a folder Axis keeps may have one EPUB
 * copy that Axis made from it, kept in .axis-converted at the top of the
 * file's volume.  The copy is not a file of the book: it is a row of
 * book_conversion, and it can be removed and made again.  The book's own
 * file is only read.
 *
 * The conversion runs as the job books.convert, on its own queue, one at a
 * time: the take under a lease token, the book's file read once into the
 * run's copy in the work area, the two helpers (axis-book-convert and
 * axis-book-normalise, import/axis-book-helpers.h) under the probe profile,
 * the daemon's own check of the finished EPUB, and the place.  Every result
 * is recorded on the row by the five rules of "The outcome of a run"; the
 * job succeeds whenever the row says what happened.
 */

#ifndef AXIS_BOOKS_CONVERT_H
#define AXIS_BOOKS_CONVERT_H

#include <gio/gio.h>
#include <glib.h>
#include <sys/stat.h>

#include "db/axis-db-conn.h"
#include "modules/books/axis-books.h"
#include "web/axis-web-attention.h"

G_BEGIN_DECLS

#define AXIS_BOOKS_CONVERT_KIND             "books.convert"
#define AXIS_BOOKS_CONVERT_QUEUE            "books.convert"
#define AXIS_BOOKS_CONVERT_CHECK_KIND       "books.convert-check"
#define AXIS_BOOKS_CONVERT_CHECK_SCHEDULE   "books.convert-check"
#define AXIS_BOOKS_CONVERT_CHECK_INTERVAL_S 600
#define AXIS_BOOKS_CONVERT_MAX_ATTEMPTS     10

/* The job's priorities: the check's background, a file just recorded, and
 * a conversion that someone waits on. */
#define AXIS_BOOKS_CONVERT_PRIORITY_CHECK   0
#define AXIS_BOOKS_CONVERT_PRIORITY_FILED   5
#define AXIS_BOOKS_CONVERT_PRIORITY_NOW     10

#define AXIS_BOOKS_SETTING_CONVERT          "books.convert"
#define AXIS_BOOKS_SETTING_CONVERTER_DIR    "books.converter_dir"
#define AXIS_BOOKS_SETTING_REMAKES          "books.convert_remakes_per_hour"
#define AXIS_BOOKS_CONVERTER_DIR_DEFAULT    "/usr/lib/axis/helpers"
/* Where the image keeps libmobi's notice, licence texts and source. */
#define AXIS_BOOKS_LIBMOBI_DOC_DIR          "/usr/share/doc/axis/third-party/libmobi"

/* The copy's grace time for the tidy, and how long ended rows are kept. */
#define AXIS_BOOKS_CONVERT_GRACE_S          3600
#define AXIS_BOOKS_CONVERT_KEEP_DAYS        30

typedef struct _AxisBooksConvert AxisBooksConvert;

AxisBooksConvert *
axis_books_convert_new(void);

void
axis_books_convert_free(AxisBooksConvert *self);

/* Whether @format ("mobi", "azw", "azw3") is of the MOBI family. */
gboolean
axis_books_convert_format(const gchar *format);

/* ── Making conversions ────────────────────────────────────────── */

/*
 * In the transaction of a writer that records the book_file @book_file_id
 * (an import's link): after a savepoint, a conversion and its job, only when
 * the file is of the MOBI family, books.convert is on (or @waited_on), and
 * it has no conversion open or ready, and none failed that rule 4 holds back.
 * A failure goes back to the savepoint and is said in the log: the writer's
 * record is never failed by it, and books.convert-check makes it later.
 */
void
axis_books_convert_queue_in(
	AxisBooks   *self,
	AxisDbConn  *conn,
	gint64       book_file_id,
	gboolean     waited_on
);

/*
 * A conversion that someone waits on (a person's Read, an administrator's
 * Make an EPUB copy or Try the EPUB copy again, a copy found gone), in its own
 * transaction: the file's open one gets its job books.convert-now:<id>; with
 * none, a new one is made when the retry rule allows it, or always with
 * @try_again.  *@conversion_id: the conversion, 0 when none was made.
 */
gboolean
axis_books_convert_ask(
	AxisBooks  *self,
	gint64      book_file_id,
	gboolean    try_again,
	gint64     *conversion_id,
	GError    **error
);

/* ── The job ───────────────────────────────────────────────────── */

/* An administrator's Try again or Make an EPUB copy on the book's page: a
 * new conversion of the book's file of the MOBI family, as one that someone
 * waits on (an open one: its job is put first).  AXIS_BOOKS_ERROR_NOT_FOUND
 * when the book has no such file. */
gboolean
axis_books_convert_ask_book(
	AxisBooks  *self,
	gint64      book_id,
	gint64     *conversion_id,
	GError    **error
);

typedef struct
{
	gchar *outcome;	/* what the run recorded, in a few words */
} AxisBooksConvertReport;

void
axis_books_convert_report_clear(AxisBooksConvertReport *report);

/*
 * The run of conversion @conversion_id (the job books.convert; @waited_on
 * for the key books.convert-now, which takes a conversion that waits before
 * its retry_at).  %TRUE whenever the row records what happened, including a
 * failure, a wait, a strike and a conversion ended by the other job; %FALSE
 * with @error when the row cannot be written (the job fails, with attempts
 * left), and with %G_IO_ERROR_CANCELLED when @cancellable stops the run (the
 * conversion is queued again and its work files removed).
 */
gboolean
axis_books_convert_run(
	AxisBooks               *self,
	gint64                   conversion_id,
	gint64                   job_id,
	gboolean                 waited_on,
	GCancellable            *cancellable,
	AxisBooksConvertReport  *report,
	GError                 **error
);

typedef struct
{
	guint made;	/* conversions made for files with none */
	guint queued;	/* jobs queued for conversions that had none */
	guint remakes;	/* conversions made again by a version (rule 4, the normaliser) */
	guint deleted;	/* old rows deleted */
	guint removed;	/* copies of no row removed after their grace time */
} AxisBooksConvertCheckReport;

/* The job books.convert-check (design.md section 6e, "When, and in what
 * order", and "The tidy"). */
/* Queues books.convert-check once, at the module's start (the daemon's, or
 * the module switched on), besides its schedule of every 10 minutes: the
 * conversions that a restart left, the backlog and the remakes are looked
 * at then.  A failure is logged: the schedule runs it later. */
void
axis_books_convert_started(AxisBooks *self);

gboolean
axis_books_convert_check(
	AxisBooks                    *self,
	AxisBooksConvertCheckReport  *report,
	GError                      **error
);

/* ── The copy's uses ──────────────────────────────────────────── */

typedef enum
{
	AXIS_BOOKS_COPY_OK,	/* the copy, opened */
	AXIS_BOOKS_COPY_NONE,	/* no ready copy */
	AXIS_BOOKS_COPY_FILE_AWAY,	/* the book's file is not there, or its disk is not (rule 2) */
	AXIS_BOOKS_COPY_CHANGED,	/* the book's file changed: superseded (rules 1 and 3) */
	AXIS_BOOKS_COPY_GONE	/* the copy is gone: superseded, and made again (rule 4) */
} AxisBooksCopyStatus;

/*
 * The ready copy of @book_file_id, opened read only beneath its volume's
 * .axis-converted, only while every rule of "A copy is used only when"
 * holds (checked now, at each use); its fd (the caller closes it) with
 * *@status AXIS_BOOKS_COPY_OK, or -1 with the status that says why.  With
 * AXIS_BOOKS_COPY_FILE_AWAY, *@unavailable says whether the disk did not
 * answer (503) rather than the file being missing.  May read the book's
 * file's SHA-256 (a changed identity): any thread but the main one.
 */
gint
axis_books_convert_open_copy(
	AxisBooks            *self,
	gint64                book_file_id,
	gint64               *conversion_id,
	struct stat          *st,
	AxisBooksCopyStatus  *status,
	gboolean             *unavailable,
	GError              **error
);

/* What the book's page says of a file's copy. */
typedef struct
{
	gint64    id;	/* 0: no conversion */
	gchar    *state;
	gchar    *reason;
	gchar    *rule;
	gchar    *wait_reason;
	gchar    *wait_detail;
	gint64    strikes;
	gint64    mends;
	gint64    parts;
	gint64    ended_us;	/* when it became ready or failed */
	gchar    *disk;	/* the volume's name */
	gboolean  convert_on;	/* books.convert */
	gboolean  failed_latest;	/* the latest row failed, and no open or ready one */
	gchar    *format;	/* the book's file's */
} AxisBooksCopyInfo;

void
axis_books_copy_info_clear(AxisBooksCopyInfo *info);

/* The file's open conversion, else its ready one, else its latest failed. */
gboolean
axis_books_convert_info(
	AxisBooks          *self,
	gint64              book_file_id,
	AxisBooksCopyInfo  *info,
	GError            **error
);

/* The page's one sentence for @info (state table and outcome tables). */
gchar *
axis_books_copy_sentence(const AxisBooksCopyInfo *info);

/* ── Notices and Helper programs ─────────────────────────────────── */

/* books.convert (a book at its third strike) and books.converter (the
 * converter's faults), for "Needs attention". */
gboolean
axis_books_convert_attention(
	AxisBooks                   *self,
	const AxisAttentionReading  *reading,
	GPtrArray                   *items,
	GError                     **error
);

/* The card of Helper programs (no I/O but one small file once). */
HtmxNode *
axis_books_convert_helpers_card(AxisBooks *self);

/* ── For tests ─────────────────────────────────────────────────── */

/* A restart of the daemon: the tokens of runs that ended unrecorded and the
 * self-tests are forgotten. */
void
axis_books_convert_test_restart(AxisBooks *self);

/* Called at the run's points ("taken", "copied", "converted", "checked",
 * "placing", "folder", "renamed", "ready-before"); %FALSE ends the run there
 * as a death of the daemon would, recording nothing more. */
typedef gboolean (*AxisBooksConvertTestHook)(const gchar *point, gpointer data);

void
axis_books_convert_test_hook(
	AxisBooks                 *self,
	AxisBooksConvertTestHook   hook,
	gpointer                   data
);

/* An error of the daemon's own steps at @point ("read", "write", "flush",
 * "epub-flush", "check-read", "mkdir", "rename", "folder-flush", "db-take",
 * "db-copy", "db-normalise", "db-check", "db-convert" (a result), "db-place",
 * "db-ready", "db-wait"), with @err (an errno; 0 for the database's): once,
 * at the next time the run comes there; several points may be set.  NULL:
 * none any more. */
void
axis_books_convert_test_fail(
	AxisBooks   *self,
	const gchar *point,
	gint         err
);

/* The grace time of a copy of no conversion in .axis-converted. */
void
axis_books_convert_test_grace(
	AxisBooks *self,
	gint64     seconds
);

/* The order of the place's steps, as they were made, comma-separated. */
gchar *
axis_books_convert_test_steps(AxisBooks *self);

G_END_DECLS

#endif /* AXIS_BOOKS_CONVERT_H */
