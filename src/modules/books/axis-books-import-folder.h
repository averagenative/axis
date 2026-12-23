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

#include "import/axis-book-file.h"
#include "import/axis-import-watch.h"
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
/* The page's two ways to import a file that waits, as its buttons and the
 * reasons name them. */
#define AXIS_BOOKS_IMPORT_TRY_LABEL          "Try the import again"
#define AXIS_BOOKS_IMPORT_FORCE_LABEL        "Force import"

/**
 * AxisBooksImportFolderReport:
 * @folders: import folders looked at
 * @seen: files seen in them
 * @filed: files filed
 * @waiting: files that wait for a person after this run
 * @worked: files checked, identified or moved (or taken up after a stop)
 * @failed: files and folders whose handling failed, each recorded on its
 *   row or on its folder's card, the run going on with the rest
 * @removed: files moved into the recycle folder by the clean-up (second
 *   copies, and the small files left beside a filed book), and removals a
 *   stop cut short that were finished
 * @folders_removed: folders removed because they held nothing
 */
typedef struct
{
	guint folders;
	guint seen;
	guint filed;
	guint waiting;
	guint worked;
	guint failed;
	guint removed;
	guint folders_removed;
} AxisBooksImportFolderReport;

/* One run of the job: every import folder looked at once, the files moved
 * that were left half moved, those that settled checked, identified and
 * filed until AXIS_BOOKS_IMPORT_RUN_BUDGET_S is spent (of several files of
 * one book, the format the folder's profile names first: a file waits while
 * another of its folder still settles, and while a better format of its
 * book is still to be filed), the folder cleaned up after filing when its
 * setting says so, and the rows of the files gone, done or dismissed long
 * ago removed.  A file or a folder whose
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
 * @cleanup: "Clean up after filing": second copies of a book that has a
 *   file (of its format or a worse one), the small files left in the folder
 *   of a filed book and the folders Axis empties go to the recycle folder of
 *   the disk (folders are removed)
 */
typedef struct
{
	gint64   dest_root_id;
	gint64   profile_id;
	gboolean add_books;
	gboolean cleanup;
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

/* Try its import again: checked again when it was never read or was refused,
 * else identified and moved again.  (What a second copy of a book that has a
 * file cannot be helped by: axis_books_import_item_force().) */
gboolean
axis_books_import_item_retry(
	AxisBooks    *self,
	gint64        item_id,
	const gchar  *user,
	GError      **error
);

/* At most this many files of a book are replaced by one Force import. */
#define AXIS_BOOKS_IMPORT_MAX_REPLACED 50
/* Why a second copy waits after a person's Force import that could not be
 * done: the reason of its row, whose text says what stopped it. */
#define AXIS_BOOKS_IMPORT_FORCE_FAILED "force_failed"
/* Why a file that Axis is moving stays in the middle of its Force import: the
 * reason of its row, whose text says what Axis waits for. */
#define AXIS_BOOKS_IMPORT_FORCE_WAITS "force_waits"

/**
 * AxisBooksImportOld: a file of a book, which a Force import replaces
 * @id: its book_import_replace row; 0 while a page asks
 * @file_id: its library_file row
 * @root_id: the library folder it is in, whose path on its disk is
 *   @root_path (%NULL once the folder was removed from Axis) and whose name
 *   is @root_name
 * @volume_id: its disk, whose top is at @volume_path
 * @recycle_id: the import_recycle row of its move to the recycle folder (or
 *   of its second name there) once that was written; 0 before
 * @rel_path: its path in the library folder (stored form)
 * @user: who asked for it; %NULL while a page asks
 * @ino: its inode, and @size, @mtime_ns and @ctime_ns: as it was shown
 * @copied: whether Axis keeps an EPUB copy that it made of it
 * @places: how many people have their place in it kept
 */
typedef struct
{
	gint64          id;
	gint64          file_id;
	gint64          root_id;
	gint64          volume_id;
	gint64          recycle_id;
	gchar          *root_path;
	gchar          *root_name;
	gchar          *rel_path;
	gchar          *volume_path;
	gchar          *user;
	AxisBookFormat  format;
	guint64         ino;
	guint64         size;
	gint64          mtime_ns;
	gint64          ctime_ns;
	gboolean        copied;
	guint           places;
} AxisBooksImportOld;

/**
 * AxisBooksImportOther: another file that waits for the same book, when one
 * is forced: Axis judges it again, against the file that the book has then
 * @path: its path in the import folder @folder_name (stored form)
 * @better: whether its import folder's format profile names it before the
 *   forced file, so that it waits on
 * @recycled: whether it goes to the recycle folder of its disk then, as a
 *   second copy ("Clean up after filing"); it stays where it is when not
 */
typedef struct
{
	gchar          *path;
	gchar          *folder_name;
	AxisBookFormat  format;
	guint64         size;
	gboolean        better;
	gboolean        recycled;
} AxisBooksImportOther;

/**
 * AxisBooksImportForce: what a Force import would do, for the page that asks
 * @item_id: the file of the import folder
 * @folder_name: the import folder's name
 * @path: the file's path in it (stored form)
 * @format: its format, and @values: its five values
 * @dest_root_id: the Books folder it is filed into, named @dest_name
 * @dest_path: the path it gets there (stored form)
 * @worse: (nullable): that the folder's format profile names the book's file
 *   before this one, in a sentence
 * @olds: (element-type AxisBooksImportOld): every file of the book that Axis
 *   lists as present, each of which goes to the recycle folder of its disk
 * @others: (element-type AxisBooksImportOther): the other files that wait for
 *   the book
 */
typedef struct
{
	gint64                 item_id;
	gchar                 *folder_name;
	gchar                 *path;
	AxisBookFormat         format;
	AxisImportWatchValues  values;
	gint64                 dest_root_id;
	gchar                 *dest_name;
	gchar                 *dest_path;
	gchar                 *worse;
	GPtrArray             *olds;
	GPtrArray             *others;
} AxisBooksImportForce;

void
axis_books_import_force_free(AxisBooksImportForce *force);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisBooksImportForce, axis_books_import_force_free)

/* What a Force import of the file would do now, looked at on the disks;
 * nothing changes.  For a second copy of a book that has a file in a Books
 * folder that Axis keeps (state `duplicate`, reason "better_format",
 * "has_file" or %AXIS_BOOKS_IMPORT_FORCE_FAILED).  Refused with
 * %AXIS_BOOKS_ERROR_NOT_FOUND for no such file waiting, and with
 * %AXIS_BOOKS_ERROR_INVALID, in a sentence, when it could not be done now (a
 * disk that cannot be written to, a file that is not on its disk as the
 * library records it, a book handed to an ingest folder). */
gboolean
axis_books_import_item_force_review(
	AxisBooks             *self,
	gint64                 item_id,
	AxisBooksImportForce **force,
	GError               **error
);

/* A file of the book as the page showed it: its library_file row, inode,
 * size and times. */
typedef struct
{
	gint64  file_id;
	guint64 ino;
	guint64 size;
	gint64  mtime_ns;
	gint64  ctime_ns;
} AxisBooksImportOldShown;

/* A person's Force import (@user): the file is filed into @dest_root_id in
 * place of the book's files at the job's next run, and those go to the
 * recycle folder of their disks, each only while it is the very file that
 * the page showed (@shown the five values of the file, @olds the book's
 * files), and only all of them.  Axis never replaces a book's file without
 * this word, which is for this one file: it ends when the file or one of the
 * book's files changes, when the file is dismissed, and with a failure that
 * leaves the file waiting.  Refused as
 * axis_books_import_item_force_review() says, and with
 * %AXIS_BOOKS_ERROR_INVALID when anything is not what the page showed any
 * more, or when a plugin is against replacing a file of the book (the hook
 * replace.before, asked here: hold no database connection); nothing is
 * moved then. */
gboolean
axis_books_import_item_force(
	AxisBooks                     *self,
	gint64                         item_id,
	const AxisImportWatchValues   *shown,
	gint64                         dest_root_id,
	const AxisBooksImportOldShown *olds,
	guint                          n_olds,
	const gchar                   *user,
	GError                       **error
);

/**
 * AxisBooksImportDeleted:
 * @removed: files moved into the recycle folder
 * @changed: files that were not the ones the page showed any more (another
 *   file at the name, one that changed, or a row that Axis changed since):
 *   left, and a file that changed read again
 * @gone: files no longer at their names
 * @not_waiting: files that no longer waited for a person (filed, dismissed,
 *   being moved): left as they are
 * @failed: files the disk refused to move: left
 * @problem: (nullable): why the first of those was refused
 */
typedef struct
{
	guint  removed;
	guint  changed;
	guint  gone;
	guint  not_waiting;
	guint  failed;
	gchar *problem;
} AxisBooksImportDeleted;

void
axis_books_import_deleted_clear(AxisBooksImportDeleted *deleted);

/* A person's Delete this file, for each of @item_ids (files of the import
 * folder @root_id that wait for a person), with @shown[i] the five values
 * of the file that the page showed for @item_ids[i]: moved into the recycle
 * folder of the folder's disk, as the clean-up moves a file (the file the
 * page showed, by its five values, never through a link), and deleted from
 * there after import.recycle_retention.  A file whose row or file is not
 * what the page showed any more stays (*@deleted says how many).  With
 * @reason, a file that waits for another reason now stays.  Refused with
 * %AXIS_BOOKS_ERROR_NOT_FOUND, and nothing moved, when any of them is not a
 * file of that folder; with %AXIS_BOOKS_ERROR_INVALID when the disk cannot
 * be written to. */
gboolean
axis_books_import_items_delete(
	AxisBooks                   *self,
	gint64                       root_id,
	const gint64                *item_ids,
	const AxisImportWatchValues *shown,
	guint                        n_items,
	const gchar             *reason,
	const gchar             *user,
	AxisBooksImportDeleted  *deleted,
	GError                 **error
);

/* How long the recycle folder keeps what the import folders move into it
 * (import.recycle_retention), in seconds. */
gint64
axis_books_import_folder_retention(AxisBooks *self);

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
 * claimed file of a copy is removed; of a Force import, "replace" when the
 * second name of a book's file that has the new file's name was written,
 * before it is made in the recycle folder, "linked" after that, "staged"
 * when the new file is beside it under a temporary name, "swapped" when the
 * two have changed names (then "placed", "recorded"), and, for a book's file
 * of another name, once the new file is recorded, "retire" before its move
 * to the recycle folder is written, "retiring" once it is, before the move
 * is made, and "retired" after it, before its record; of the clean-up,
 * "record" when a
 * file's move to the recycle folder is written, before it is committed,
 * "remove" once it is committed, before the move is made, and "removed"
 * after it, before its record is finished (the item, or 0 for a small file
 * left beside a book), and "surveyed" when a folder was looked through,
 * before it is listed again and its small files are moved (0).  %FALSE
 * stops the run there, as if the daemon died (what was not committed is
 * not). */
typedef gboolean (*AxisBooksImportFolderTestHook)(const gchar *stage, gint64 item_id, gpointer data);

void
axis_books_import_folder_test_hook(
	AxisBooksImportFolderTestHook hook,
	gpointer                      data
);

G_END_DECLS

#endif /* AXIS_BOOKS_IMPORT_FOLDER_H */
