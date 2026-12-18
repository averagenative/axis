/*
 * axis-books-import-folder.h - the import folder of Books: the books a
 * person puts into a folder, checked, identified and filed
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-books-module, stage 3, design.md section 7, "The import folder".)
 */

#ifndef AXIS_BOOKS_IMPORT_FOLDER_H
#define AXIS_BOOKS_IMPORT_FOLDER_H

#include <gio/gio.h>

#include "modules/books/axis-books.h"
#include "web/axis-web-attention.h"

G_BEGIN_DECLS

/* The job, every minute on the maintenance queue. */
#define AXIS_BOOKS_IMPORT_FOLDER_KIND        "books.import-folder"
#define AXIS_BOOKS_IMPORT_FOLDER_SCHEDULE    "books.import-folder"
#define AXIS_BOOKS_IMPORT_FOLDER_INTERVAL_S  60
/* How long a file must stay unchanged (question E2: two minutes). */
#define AXIS_BOOKS_SETTING_IMPORT_SETTLE     "books.import_settle"
#define AXIS_BOOKS_IMPORT_SETTLE_DEFAULT_S   120
/* The bounds of design.md section 7. */
#define AXIS_BOOKS_IMPORT_MIN_BYTES          (10 * 1024)
#define AXIS_BOOKS_IMPORT_MAX_WAITING        1000
/* A file that waits on the provider makes a notice after this. */
#define AXIS_BOOKS_IMPORT_PROVIDER_NOTICE_S  86400
/* The work of one run of the job, past which it ends and the next run goes
 * on (the maintenance queue's one worker runs the disk check, the follows
 * and the rest between): each folder's look always, then its files, at
 * least one of each folder. */
#define AXIS_BOOKS_IMPORT_RUN_BUDGET_S       60
/* A look that finds more new book files than this makes one notice of those
 * of them that wait for a person, not one each. */
#define AXIS_BOOKS_IMPORT_NOTICES_ALONE      3
/* A file whose handling failed is tried again after this, when Axis tries
 * it again by itself. */
#define AXIS_BOOKS_IMPORT_FAILED_RETRY_S     3600
/* The page's address. */
#define AXIS_BOOKS_IMPORT_FOLDER_PATH        "/books/import-folder"

/**
 * AxisBooksImportFolderReport:
 * @folders: import folders looked at
 * @seen: files seen in them
 * @filed: files filed
 * @waiting: files that wait for a person after this run
 * @worked: files checked, identified or moved (or taken up after a stop)
 * @failed: files and folders whose handling failed, each recorded on its
 *   row or on its folder's card, the run going on with the rest
 */
typedef struct
{
	guint folders;
	guint seen;
	guint filed;
	guint waiting;
	guint worked;
	guint failed;
} AxisBooksImportFolderReport;

/* One run of the job: every import folder looked at once, the files moved
 * that were left half moved, those that settled checked, identified and
 * filed until AXIS_BOOKS_IMPORT_RUN_BUDGET_S is spent, and the rows of the
 * files gone, done or dismissed long ago removed.  A file or a folder whose
 * handling fails is recorded so, and the run goes on with the rest: it
 * fails only when the database cannot be used at all. */
gboolean
axis_books_import_folder_run(
	AxisBooks                    *self,
	GCancellable                 *cancellable,
	AxisBooksImportFolderReport  *report,
	GError                      **error
);

/* How many import folders there are now; also kept for the navigation. */
gboolean
axis_books_import_folder_count(
	AxisBooks  *self,
	guint      *count,
	GError    **error
);

/* Whether the navigation lists the Import folder page now (no I/O). */
gboolean
axis_books_import_folder_listed(AxisBooks *self);

/**
 * AxisBooksImportFolderSettings:
 * @dest_root_id: where its books are filed (a Books folder Axis keeps); 0
 *   for none yet
 * @profile_id: the format profile of the books it adds; 0 for the built-in
 *   "Ebook, any format"
 * @add_books: whether it adds the books Books does not have yet
 */
typedef struct
{
	gint64   dest_root_id;
	gint64   profile_id;
	gboolean add_books;
} AxisBooksImportFolderSettings;

/* An import folder's settings.  Refused with %AXIS_BOOKS_ERROR_INVALID, in
 * a sentence, for a destination that is not a Books folder Axis keeps, a
 * profile that does not exist, or a folder that is not an import folder. */
gboolean
axis_books_import_folder_set(
	AxisBooks                           *self,
	gint64                               root_id,
	const AxisBooksImportFolderSettings *settings,
	const gchar                         *user,
	GError                             **error
);

/* A person's word on a file of an import folder.  Refused with
 * %AXIS_BOOKS_ERROR_NOT_FOUND for no such file waiting, and with
 * %AXIS_BOOKS_ERROR_INVALID, in a sentence, for one that cannot be acted
 * on so now. */

/* Choose the work @title_id for it (a book of Books, or one to add, monitored,
 * into the destination); it is then moved at the job's next run. */
gboolean
axis_books_import_item_choose(
	AxisBooks    *self,
	gint64        item_id,
	gint64        title_id,
	const gchar  *user,
	GError      **error
);

/* Leave it where it is, and do not look at it again while it stays as it
 * is. */
gboolean
axis_books_import_item_dismiss(
	AxisBooks    *self,
	gint64        item_id,
	const gchar  *user,
	GError      **error
);

/* Look at it again: checked again when it was never read, else identified
 * and moved again. */
gboolean
axis_books_import_item_retry(
	AxisBooks    *self,
	gint64        item_id,
	const gchar  *user,
	GError      **error
);

/* At the module's start and stop: the inotify hint (main thread). */
void
axis_books_import_folder_started(AxisBooks *self);

void
axis_books_import_folder_stopped(AxisBooks *self);

/* Asks the job to run now (after a person's word; a worker thread). */
void
axis_books_import_folder_wake(AxisBooks *self);

/* The notices of the files that wait for a person, for "Needs attention". */
gboolean
axis_books_import_folder_attention(
	AxisBooks                   *self,
	const AxisAttentionReading  *reading,
	GPtrArray                   *items,
	GError                     **error
);

/* The page (axis-books-import-folder-page.c). */
void
axis_books_import_folder_register(
	AxisBooks *self,
	AxisWeb   *web
);

/* Tests: what the module takes as now, ahead of the real time by
 * @offset_us. */
void
axis_books_import_folder_test_clock(gint64 offset_us);

/* Tests: what one run works for at most, instead of
 * AXIS_BOOKS_IMPORT_RUN_BUDGET_S (a negative value: that). */
void
axis_books_import_folder_test_budget(gint64 budget_us);

/* Tests: while @err is not 0, each claim of a file fails as if its rename
 * had failed with the errno @err. */
void
axis_books_import_folder_test_claim_errno(gint err);

/* Tests: called with @stage and the item: "read" after a file's read,
 * before its values are taken again; "identified" when its book is known
 * and its move is about to be recorded; "claim" before the claim, "claimed"
 * after it, "place" after the claimed file was found the same, "copy"
 * before a copy to another disk, "placed" when the file has its name in
 * the destination, before the record, and "recorded" after it, before the
 * claimed file of a copy is removed.  %FALSE stops the run there, as if
 * the daemon died (what was not committed is not). */
typedef gboolean (*AxisBooksImportFolderTestHook)(const gchar *stage, gint64 item_id, gpointer data);

void
axis_books_import_folder_test_hook(
	AxisBooksImportFolderTestHook hook,
	gpointer                      data
);

G_END_DECLS

#endif /* AXIS_BOOKS_IMPORT_FOLDER_H */
