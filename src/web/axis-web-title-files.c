/*
 * axis-web-title-files.c - what the pages say of a deletion of a title's
 * files (delete-with-files)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * See axis-web-title-files.h.  Nothing here reads or writes anything.
 */

#include "web/axis-web-title-files.h"

#include <string.h>

#include "core/axis-size.h"
#include "library/axis-library-name.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-storage-private.h"
#include "web/axis-web-text.h"

#define ADD axis_web_storage_add

gboolean
axis_web_title_files_digest_valid(const gchar *digest)
{
	gsize i;

	if (digest == NULL || strlen(digest) != 32)
		return FALSE;
	for (i = 0; i < 32; i++) {
		if (!g_ascii_isxdigit(digest[i]) || g_ascii_isupper(digest[i]))
			return FALSE;
	}
	return TRUE;
}

gchar *
axis_web_title_files_what(const AxisImportTitleFiles *plan)
{
	g_autofree gchar *size = axis_size_format(plan->bytes);
	g_autofree gchar *count = axis_web_count(plan->take->len, "file", "files");

	if (plan->n_folders == 1 && plan->folders->len == 1)
		return g_strdup_printf("%s (%s) in %s", count, size, (const gchar *)g_ptr_array_index(plan->folders, 0));
	return g_strdup_printf("%s (%s) in %u folders", count, size, plan->n_folders);
}

static HtmxNode *
name_item(const gchar *text)
{
	HtmxLi *item = htmx_li_new();
	HtmxBdi *bdi = htmx_bdi_new();

	ADD(bdi, axis_web_breakable(text));
	ADD(item, bdi);
	return HTMX_NODE(item);
}

/* A file and why it stays. */
static HtmxNode *
left_item(const AxisImportTitleFile *f)
{
	HtmxLi *item = htmx_li_new();
	HtmxBdi *bdi = htmx_bdi_new();
	HtmxSpan *why = htmx_span_new();
	g_autofree gchar *shown = axis_library_name_display(f->rel_path);
	g_autofree gchar *text = g_strdup_printf(": %s", f->left != NULL ? f->left : "it stays");

	ADD(bdi, axis_web_breakable(shown));
	ADD(item, bdi);
	htmx_node_set_text_content(HTMX_NODE(why), text);
	ADD(item, why);
	return HTMX_NODE(item);
}

HtmxNode *
axis_web_title_files_review(const AxisImportTitleFiles *plan)
{
	HtmxDiv *box = htmx_div_new();
	HtmxUl *list;
	g_autofree gchar *when = axis_import_retention_words(plan->retention_s);
	guint i;

	htmx_element_add_class(HTMX_ELEMENT(box), "title-files-review");
	/* Where they go, and for how long: said first. */
	{
		g_autoptr(GString) disks = g_string_new(NULL);
		g_autofree gchar *text = NULL;

		for (i = 0; i < plan->disks->len; i++) {
			const AxisImportTitleDisk *d = g_ptr_array_index(plan->disks, i);

			g_string_append_printf(disks, "%s%s", i == 0 ? "" : i + 1 == plan->disks->len ? " and " : ", ", d->name);
		}
		if (plan->retention_s > 0)
			text = g_strdup_printf("They are moved into the recycle folder of their own disk (.axis-recycle at the top "
				"of %s), under their library paths, and Axis deletes them from there %s. Until then an administrator "
				"can put each back from Duplicates, Recycled duplicates%s. A folder they leave goes only if it is "
				"empty then; nothing else in it is touched.", disks->str, when, plan->season < 0 ? ", as a file of no "
				"title, since the title is removed" : "");
		else
			text = g_strdup_printf("They are moved into the recycle folder of their own disk (.axis-recycle at the top "
				"of %s), which keeps nothing here (import.recycle_retention is 0): they are deleted for good at the "
				"next clean-up, within the hour, and cannot be brought back. A folder they leave goes only if it is "
				"empty then; nothing else in it is touched.", disks->str);
		ADD(box, axis_web_storage_text(plan->retention_s > 0 ? NULL : "notice notice-warning", text));
	}
	/* By disk, when more than one. */
	if (plan->disks->len > 1) {
		list = htmx_ul_new();
		for (i = 0; i < plan->disks->len; i++) {
			const AxisImportTitleDisk *d = g_ptr_array_index(plan->disks, i);
			g_autofree gchar *size = axis_size_format(d->bytes);
			g_autofree gchar *count = axis_web_count(d->files, "file", "files");
			g_autofree gchar *line = g_strdup_printf("%s (%s) on %s", count, size, d->name);

			ADD(list, htmx_li_new_with_text(line));
		}
		ADD(box, axis_web_storage_text("help", "By disk:"));
		ADD(box, list);
	}
	/* What goes. */
	{
		g_autofree gchar *count = axis_web_count(plan->take->len, "file goes", "files go");
		g_autofree gchar *videos = axis_web_count(plan->n_videos, "video", "videos");
		g_autofree gchar *head = g_strdup_printf("%s: %s and %u %s beside %s.", count, videos,
			plan->take->len - plan->n_videos, plan->take->len - plan->n_videos == 1 ? "subtitle" : "subtitles",
			plan->n_videos == 1 ? "it" : "them");

		ADD(box, axis_web_storage_text(NULL, head));
	}
	list = htmx_ul_new();
	htmx_element_add_class(HTMX_ELEMENT(list), "title-files-take");
	for (i = 0; i < plan->take->len && i < AXIS_WEB_TITLE_FILES_NAMED; i++) {
		const AxisImportTitleFile *f = g_ptr_array_index(plan->take, i);
		g_autofree gchar *shown = axis_library_name_display(f->rel_path);

		ADD(list, name_item(shown));
	}
	if (plan->take->len > AXIS_WEB_TITLE_FILES_NAMED) {
		g_autofree gchar *more = g_strdup_printf("and %u more", plan->take->len - AXIS_WEB_TITLE_FILES_NAMED);

		ADD(list, htmx_li_new_with_text(more));
	}
	ADD(box, list);
	/* The folders. */
	if (plan->n_folders > 1) {
		g_autofree gchar *text = g_strdup_printf("They are in %u folders:", plan->n_folders);

		ADD(box, axis_web_storage_text("help", text));
		list = htmx_ul_new();
		for (i = 0; i < plan->folders->len; i++)
			ADD(list, name_item(g_ptr_array_index(plan->folders, i)));
		if (plan->n_folders > plan->folders->len) {
			g_autofree gchar *more = g_strdup_printf("and %u more", plan->n_folders - plan->folders->len);

			ADD(list, htmx_li_new_with_text(more));
		}
		ADD(box, list);
	}
	/* What stays, and why. */
	if (plan->left->len > 0) {
		g_autofree gchar *count = axis_web_count(plan->left->len, "file of it stays", "files of it stay");
		g_autofree gchar *text = g_strdup_printf("%s, and %s named here:", count,
			plan->left->len == 1 ? "is" : "are");

		ADD(box, axis_web_storage_text(NULL, text));
		list = htmx_ul_new();
		htmx_element_add_class(HTMX_ELEMENT(list), "title-files-left");
		for (i = 0; i < plan->left->len && i < AXIS_WEB_TITLE_FILES_NAMED; i++)
			ADD(list, left_item(g_ptr_array_index(plan->left, i)));
		if (plan->left->len > AXIS_WEB_TITLE_FILES_NAMED) {
			g_autofree gchar *more = g_strdup_printf("and %u more", plan->left->len - AXIS_WEB_TITLE_FILES_NAMED);

			ADD(list, htmx_li_new_with_text(more));
		}
		ADD(box, list);
	}
	/* What else is in those folders, which stays. */
	if (plan->n_others > 0) {
		g_autofree gchar *count = axis_web_count(plan->n_others, "other file", "other files");
		g_autofree gchar *text = g_strdup_printf("The folders also hold %s that %s not this title's and %s where %s "
			"%s (so %s folder stays):", count, plan->n_others == 1 ? "is" : "are",
			plan->n_others == 1 ? "stays" : "stay", plan->n_others == 1 ? "it" : "they",
			plan->n_others == 1 ? "is" : "are", plan->n_others == 1 ? "its" : "their");

		ADD(box, axis_web_storage_text(NULL, text));
		list = htmx_ul_new();
		htmx_element_add_class(HTMX_ELEMENT(list), "title-files-others");
		for (i = 0; i < plan->others->len; i++)
			ADD(list, name_item(g_ptr_array_index(plan->others, i)));
		if (plan->n_others > plan->others->len) {
			g_autofree gchar *more = g_strdup_printf("and %u more", plan->n_others - plan->others->len);

			ADD(list, htmx_li_new_with_text(more));
		}
		ADD(box, list);
	}
	return HTMX_NODE(box);
}

HtmxNode *
axis_web_title_files_job_notice(const AxisImportTitleFilesJob *job)
{
	HtmxDiv *box = htmx_div_new();
	g_autofree gchar *href = g_strdup_printf("/jobs/%" G_GINT64_FORMAT, job->id);
	g_autofree gchar *link = g_strdup_printf("Job %" G_GINT64_FORMAT, job->id);
	g_autofree gchar *text = NULL;
	const gchar *what = job->label != NULL && job->label[0] != '\0' ? job->label : "this title";
	gboolean warn = FALSE;
	HtmxP *line = htmx_p_new();

	htmx_element_add_class(HTMX_ELEMENT(box), "notice");
	htmx_element_add_class(HTMX_ELEMENT(box), "title-files-job");
	if (g_strcmp0(job->state, "queued") == 0)
		text = g_strdup_printf("The files of %s are about to be deleted: they go into the recycle folder of their "
			"disk.", what);
	else if (g_strcmp0(job->state, "running") == 0)
		text = g_strdup_printf("The files of %s are being deleted%s%s: they go into the recycle folder of their disk.",
			what, job->message != NULL && job->message[0] != '\0' ? ", " : "", job->message != NULL ? job->message :
			"");
	else if (g_strcmp0(job->state, "succeeded") == 0)
		text = g_strdup_printf("The files of %s were deleted. The history says which went, where they are until "
			"they are deleted for good, and which stayed.", what);
	else if (g_strcmp0(job->state, "cancelled") == 0) {
		warn = TRUE;
		text = g_strdup_printf("The deletion of the files of %s was cancelled. What went is in the history below; "
			"the rest stays where it was.", what);
	} else {
		warn = TRUE;
		text = g_strdup_printf("%s The job's page can retry it.", job->last_error != NULL ? job->last_error :
			"The deletion of these files stopped.");
	}
	if (warn)
		htmx_element_add_class(HTMX_ELEMENT(box), "notice-warning");
	htmx_node_set_text_content(HTMX_NODE(line), text);
	ADD(box, line);
	{
		HtmxP *more = htmx_p_new();

		ADD(more, axis_web_browser_link(href, link));
		ADD(box, more);
	}
	return HTMX_NODE(box);
}

HtmxNode *
axis_web_title_files_busy_link(const AxisImportTitleFiles *plan)
{
	g_autofree gchar *href = NULL;

	if (plan == NULL || plan->busy == NULL)
		return NULL;
	if (plan->import_id > 0) {
		href = g_strdup_printf("/imports/%" G_GINT64_FORMAT, plan->import_id);
		return axis_web_browser_link(href, "Open the import");
	}
	if (plan->job_id > 0) {
		href = g_strdup_printf("/jobs/%" G_GINT64_FORMAT, plan->job_id);
		return axis_web_browser_link(href, "Open the job");
	}
	return NULL;
}
