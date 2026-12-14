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

/**
 * axis_web_title_files_review:
 * @plan: a review with files to take
 *
 * What goes (each file, at most %AXIS_WEB_TITLE_FILES_NAMED), by disk;
 * what stays and why; what else the folders hold, which stays; the
 * folders; and where the files go and for how long.
 *
 * Returns: (transfer full): the pieces, in a div
 */
HtmxNode *
axis_web_title_files_review(const AxisImportTitleFiles *plan);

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

G_END_DECLS

/* A link to what stands in the way of a deletion (@plan->busy): the import
 * that is open, or the job of the deletion under way; %NULL when it is
 * neither.  The caller adds it after the reason. */
HtmxNode *
axis_web_title_files_busy_link(const AxisImportTitleFiles *plan);

#endif /* AXIS_WEB_TITLE_FILES_H */
