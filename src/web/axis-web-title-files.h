/*
 * axis-web-title-files.h - what the pages say of a deletion of a title's
 * files (delete-with-files): the review's pieces, the job's notice
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The TV and Movies pages that remove a title with its files, or delete a
 * season's, draw the review with these, so that every one says the same
 * things the same way: how many files, how big, on which disks, in which
 * folders, which stay and why, what else is in those folders and stays, and
 * where the files go and for how long.  Every name is set as text.
 */

#ifndef AXIS_WEB_TITLE_FILES_H
#define AXIS_WEB_TITLE_FILES_H

#include <glib.h>
#include <htmx-glib.h>

#include "import/axis-import.h"

G_BEGIN_DECLS

/* At most this many files that go are named on a review. */
#define AXIS_WEB_TITLE_FILES_NAMED 20

/* Whether @digest is a review's (32 lower-case hexadecimal digits). */
gboolean
axis_web_title_files_digest_valid(const gchar *digest);

/* "3 files (1.2 GiB) in Harbour Lights (2024) {tvdb-360002}/Season 02 in
 * TV", "40 files (31 GiB) in 3 folders". */
gchar *
axis_web_title_files_what(const AxisImportTitleFiles *plan);

/*
 * A confirmation page in cards (fixes-1.0.1): first what is deleted, then the
 * confirmation in a card of its own titled for what it does, then what stays;
 * nothing that stays is between the list of what goes and the button.
 */

/**
 * axis_web_title_files_deleted_card:
 * @plan: a review with files to take
 * @note: (nullable): a sentence first, for a page where they go only with
 *   one of its buttons
 *
 * "What is deleted: N files (size) in <folder>": the folder they are all in
 * is named in the heading and each file listed by its path below it (at most
 * %AXIS_WEB_TITLE_FILES_NAMED); then where they go and for how long, by
 * disk, and the folders.
 *
 * Returns: (transfer full): a card
 */
HtmxNode *
axis_web_title_files_deleted_card(
	const AxisImportTitleFiles *plan,
	const gchar                *note
);

/**
 * axis_web_title_files_stays_card:
 * @plan: a review
 * @extra: (nullable) (transfer full): more that stays, said by the page
 *
 * "What stays": the files of the title that stay and why, and the other
 * files of the folders, which stay; @extra after them; when there is none of
 * these, that nothing of it stays.
 *
 * Returns: (transfer full): a card
 */
HtmxNode *
axis_web_title_files_stays_card(
	const AxisImportTitleFiles *plan,
	HtmxNode                   *extra
);

/**
 * axis_web_title_files_job_notice:
 * @job: the deletion of a title's files that is under way or ended lately
 *
 * A notice for the title's page: how far it is, or how it ended, with a link
 * to the job's page.
 *
 * Returns: (transfer full): the notice
 */
HtmxNode *
axis_web_title_files_job_notice(const AxisImportTitleFilesJob *job);

/* A link to what stands in the way of a deletion (@plan->busy): the import
 * that is open, or the job of the deletion under way; %NULL when it is
 * neither.  The caller adds it after the reason. */
HtmxNode *
axis_web_title_files_busy_link(const AxisImportTitleFiles *plan);

/*
 * The removal of a movie or a series (fixes-1.0.1): the form has no choice of
 * its own for the files, only two buttons, each saying what it does:
 * "Remove, and keep its files" (keep_files=yes), and second, drawn as a
 * dangerous one, "Remove, and delete its N files" (delete_files=yes).  A
 * browser sends the one pressed, and for Enter the first, which keeps.
 */
#define AXIS_WEB_TITLE_FILES_KEEP    "keep_files"
#define AXIS_WEB_TITLE_FILES_DELETE  "delete_files"

/**
 * axis_web_title_files_remove_choice:
 * @delete: (out): the files are to be deleted too
 * @why: (out) (transfer none): when %FALSE, why the post is refused, for a
 *   400 that removes nothing
 *
 * What a removal's post asks for: exactly one of the two buttons, each with
 * "yes".  Both, neither, another value, or a field of the earlier form
 * (files=, files_confirm=, which a page drawn by 1.0.0 posts) make no sense
 * together and are refused, never read as either.
 */
gboolean
axis_web_title_files_remove_choice(
	HtmxRequest  *request,
	gboolean     *delete,
	const gchar **why
);

/**
 * axis_web_title_files_remove_buttons:
 * @plan: (nullable): the review; the delete button only when it can delete
 * @noun: "series", "movie"
 * @back: where "Keep it" goes
 *
 * The removal's confirmation, in @form: the required tick "Yes, remove this
 * <noun>", what each button does, the two buttons (the delete one second and
 * drawn as dangerous) and "Keep it".
 */
void
axis_web_title_files_remove_buttons(
	HtmxNode                   *form,
	const AxisImportTitleFiles *plan,
	const gchar                *id_prefix,
	const gchar                *noun,
	const gchar                *keep_words,
	const gchar                *back
);

/* "for 2 days", "for 1 hour"; "" for 0. */
gchar *
axis_web_title_files_wait_words(gint64 seconds);

/**
 * axis_web_title_files_removed_notice:
 * @job: (nullable): the deletion's job, as read back for the page that
 *   follows a removal with files
 * @job_id: the job named in the address, for the link when @job is %NULL
 * @noun: "series", "movie"
 *
 * The notice of the list a removal with files comes back to: the title was
 * removed, and its N files are being deleted (they wait in the recycle folder
 * for 2 days), or were, or the deletion stopped; with a link to the job.
 */
HtmxNode *
axis_web_title_files_removed_notice(
	const AxisImportTitleFilesJob *job,
	gint64                         job_id,
	const gchar                   *noun
);

/*
 * The job's page of a deletion of a title's files, in words
 * (web/axis-web-jobs.h, axis_web_jobs_add_describe(); @user_data the
 * AxisImport): what was asked, by whom, and what was done (moved, where,
 * until when; left and why; gone; the folders removed and kept and what
 * they still hold), with the files named up to
 * %AXIS_IMPORT_TITLE_FILES_SHOWN, and links to the title's page and to
 * Recycled duplicates.  For administrators only, as the payload is.
 */
gpointer
axis_web_title_files_job_collect(
	gint64    job_id,
	gboolean  admin,
	gpointer  user_data
);

HtmxNode *
axis_web_title_files_job_render(
	HtmxRequest *request,
	gint64       job_id,
	gpointer     figures,
	gpointer     user_data
);

void
axis_web_title_files_job_free(gpointer figures);

G_END_DECLS

#endif /* AXIS_WEB_TITLE_FILES_H */
