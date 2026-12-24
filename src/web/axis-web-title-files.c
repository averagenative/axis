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
#include "web/axis-web-table.h"
#include "web/axis-web-text.h"
#include "web/axis-web-action-row.h"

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

/* The folder every file of @plan is in, the deepest one (stored form), when
 * they are all in one library folder and under one folder of it; else
 * %NULL. */
static gchar *
common_folder(const AxisImportTitleFiles *plan)
{
	gchar *common = NULL;
	gint64 root = 0;
	guint i;

	for (i = 0; i < plan->take->len; i++) {
		const AxisImportTitleFile *f = g_ptr_array_index(plan->take, i);
		const gchar *slash = f->rel_path != NULL ? strrchr(f->rel_path, '/') : NULL;

		if (slash == NULL || (i > 0 && f->root_id != root)) {
			g_free(common);
			return NULL;
		}
		if (i == 0) {
			root = f->root_id;
			common = g_strndup(f->rel_path, (gsize)(slash - f->rel_path));
			continue;
		}
		/* Shortened a whole folder at a time, until the file is below it. */
		for (;;) {
			gsize len = strlen(common);
			gchar *up;

			if (strncmp(f->rel_path, common, len) == 0 && f->rel_path[len] == '/')
				break;
			up = strrchr(common, '/');
			if (up == NULL) {
				g_free(common);
				return NULL;
			}
			*up = '\0';
		}
	}
	return common;
}

/* A file that goes, as listed: its path below @common, when there is one. */
static HtmxNode *
take_item(
	const AxisImportTitleFile *f,
	const gchar               *common
){
	gsize len = common != NULL ? strlen(common) : 0;
	const gchar *below = common != NULL && strncmp(f->rel_path, common, len) == 0 && f->rel_path[len] == '/' ?
		f->rel_path + len + 1 : f->rel_path;
	g_autofree gchar *shown = axis_library_name_display(below);

	return name_item(shown);
}

/* The files of @plan's take that are on no episode (@no_item), or the
 * others: at most AXIS_WEB_TITLE_FILES_NAMED named, the rest counted. */
static HtmxNode *take_list(const AxisImportTitleFiles *plan, const gchar *common, gboolean no_item,
	const gchar *css_class);

/* "N more" closing a list cut at @shown of @total. */
static void
list_more(
	HtmxUl *list,
	guint   total,
	guint   shown
){
	g_autofree gchar *more = NULL;

	if (total <= shown)
		return;
	more = g_strdup_printf("and %u more", total - shown);
	ADD(list, htmx_li_new_with_text(more));
}

static HtmxNode *
take_list(
	const AxisImportTitleFiles *plan,
	const gchar                *common,
	gboolean                    no_item,
	const gchar                *css_class
){
	HtmxUl *list = htmx_ul_new();
	guint shown = 0;
	guint total = 0;
	guint i;

	htmx_element_add_class(HTMX_ELEMENT(list), css_class);
	for (i = 0; i < plan->take->len; i++) {
		const AxisImportTitleFile *f = g_ptr_array_index(plan->take, i);

		if (f->no_item != no_item)
			continue;
		total++;
		if (shown < AXIS_WEB_TITLE_FILES_NAMED) {
			ADD(list, take_item(f, common));
			shown++;
		}
	}
	list_more(list, total, shown);
	return HTMX_NODE(list);
}

HtmxNode *
axis_web_title_files_deleted_card(
	const AxisImportTitleFiles *plan,
	const gchar                *note
){
	g_autofree gchar *common = common_folder(plan);
	g_autofree gchar *size = axis_size_format(plan->bytes);
	g_autofree gchar *count = axis_web_count(plan->take->len, "file", "files");
	g_autofree gchar *heading = NULL;
	g_autofree gchar *when = axis_import_retention_words(plan->retention_s);
	HtmxNode *card;
	HtmxUl *list;
	guint n_no_item = 0;
	guint i;

	if (common != NULL) {
		g_autofree gchar *shown = axis_library_name_display(common);

		heading = g_strdup_printf("What is deleted: %s (%s) in %s", count, size, shown);
	} else
		heading = g_strdup_printf("What is deleted: %s (%s)", count, size);
	card = axis_web_storage_card(heading);
	htmx_element_add_class(HTMX_ELEMENT(card), "title-files-deleted");
	if (note != NULL)
		ADD(card, axis_web_storage_text(NULL, note));
	/* What goes, short: each path below the folder the heading names. */
	{
		g_autofree gchar *what = axis_web_count(plan->take->len, "file goes", "files go");
		g_autofree gchar *videos = axis_web_count(plan->n_videos, "video", "videos");
		g_autofree gchar *head = plan->take->len == plan->n_videos ? g_strdup_printf("%s: %s.", what, videos) :
			g_strdup_printf("%s: %s and %u %s beside %s.", what, videos, plan->take->len - plan->n_videos,
			plan->take->len - plan->n_videos == 1 ? "subtitle" : "subtitles", plan->n_videos == 1 ? "it" : "them");

		ADD(card, axis_web_storage_text(NULL, head));
	}
	if (common != NULL) {
		const AxisImportTitleFile *first = g_ptr_array_index(plan->take, 0);
		g_autofree gchar *shown = axis_library_name_display(common);
		g_autofree gchar *text = first->root_name != NULL ? g_strdup_printf("Below %s, in the library folder %s:",
			shown, first->root_name) : g_strdup_printf("Below %s:", shown);

		ADD(card, axis_web_storage_text("help", text));
	}
	for (i = 0; i < plan->take->len; i++)
		n_no_item += ((const AxisImportTitleFile *)g_ptr_array_index(plan->take, i))->no_item ? 1 : 0;
	if (n_no_item < plan->take->len)
		ADD(card, take_list(plan, common, FALSE, "title-files-take"));
	/* A series' files on no episode, apart (the series' page lists them as
	 * "Files on disk on no episode"). */
	{
		guint n = n_no_item;

		if (n > 0) {
			HtmxHeading *h3 = htmx_h3_new();
			g_autofree gchar *files = axis_web_count(n, "file", "files");
			g_autofree gchar *text = g_strdup_printf("%s of the series that %s on no episode", files,
				n == 1 ? "is" : "are");

			htmx_node_set_text_content(HTMX_NODE(h3), text);
			ADD(card, h3);
			ADD(card, axis_web_storage_text("help", n == 1 ? "Identify ties it to the series, but it holds no episode "
				"of it that Axis knows of: the series' page lists it under Files on disk on no episode." : "Identify ties "
				"them to the series, but none of them holds an episode of it that Axis knows of: the series' page lists "
				"them under Files on disk on no episode."));
			ADD(card, take_list(plan, common, TRUE, "title-files-unplaced"));
		}
	}
	/* Where they go, and for how long. */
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
				"empty then; nothing else in it is touched.", disks->str, when, plan->season >= 0 ? "" :
				plan->owner_id <= 0 ? ", as a file of no title, since Axis does not manage it" : ", as a file of no "
				"title, since the title is removed");
		else
			text = g_strdup_printf("They are moved into the recycle folder of their own disk (.axis-recycle at the top "
				"of %s), which keeps nothing here (import.recycle_retention is 0): they are deleted for good at the "
				"next clean-up, within the hour, and cannot be brought back. A folder they leave goes only if it is "
				"empty then; nothing else in it is touched.", disks->str);
		ADD(card, axis_web_storage_text(plan->retention_s > 0 ? NULL : "notice notice-warning", text));
	}
	/* By disk, when more than one. */
	if (plan->disks->len > 1) {
		list = htmx_ul_new();
		for (i = 0; i < plan->disks->len; i++) {
			const AxisImportTitleDisk *d = g_ptr_array_index(plan->disks, i);
			g_autofree gchar *bytes = axis_size_format(d->bytes);
			g_autofree gchar *files = axis_web_count(d->files, "file", "files");
			g_autofree gchar *line = g_strdup_printf("%s (%s) on %s", files, bytes, d->name);

			ADD(list, htmx_li_new_with_text(line));
		}
		ADD(card, axis_web_storage_text("help", "By disk:"));
		ADD(card, list);
	}
	/* The folders. */
	if (plan->n_folders > 1) {
		g_autofree gchar *text = g_strdup_printf("They are in %u folders:", plan->n_folders);

		ADD(card, axis_web_storage_text("help", text));
		list = htmx_ul_new();
		for (i = 0; i < plan->folders->len; i++)
			ADD(list, name_item(g_ptr_array_index(plan->folders, i)));
		list_more(list, plan->n_folders, plan->folders->len);
		ADD(card, list);
	}
	return card;
}

HtmxNode *
axis_web_title_files_stays_card(
	const AxisImportTitleFiles *plan,
	HtmxNode                   *extra
){
	HtmxNode *card = axis_web_storage_card("What stays");
	HtmxUl *list;
	guint i;

	htmx_element_add_class(HTMX_ELEMENT(card), "title-files-stays");
	/* Its files that stay, and why. */
	if (plan->left->len > 0) {
		g_autofree gchar *count = axis_web_count(plan->left->len, "file of it stays", "files of it stay");
		g_autofree gchar *text = g_strdup_printf("%s, and %s named here:", count,
			plan->left->len == 1 ? "is" : "are");

		ADD(card, axis_web_storage_text(NULL, text));
		list = htmx_ul_new();
		htmx_element_add_class(HTMX_ELEMENT(list), "title-files-left");
		for (i = 0; i < plan->left->len && i < AXIS_WEB_TITLE_FILES_NAMED; i++)
			ADD(list, left_item(g_ptr_array_index(plan->left, i)));
		list_more(list, plan->left->len, AXIS_WEB_TITLE_FILES_NAMED);
		ADD(card, list);
	}
	/* What else is in those folders, which stays. */
	if (plan->n_others > 0) {
		g_autofree gchar *count = axis_web_count(plan->n_others, "other file", "other files");
		g_autofree gchar *text = g_strdup_printf("The folders also hold %s that %s not this title's and %s where %s "
			"%s (so %s folder stays):", count, plan->n_others == 1 ? "is" : "are",
			plan->n_others == 1 ? "stays" : "stay", plan->n_others == 1 ? "it" : "they",
			plan->n_others == 1 ? "is" : "are", plan->n_others == 1 ? "its" : "their");

		ADD(card, axis_web_storage_text(NULL, text));
		list = htmx_ul_new();
		htmx_element_add_class(HTMX_ELEMENT(list), "title-files-others");
		for (i = 0; i < plan->others->len; i++)
			ADD(list, name_item(g_ptr_array_index(plan->others, i)));
		list_more(list, plan->n_others, plan->others->len);
		ADD(card, list);
	}
	if (extra != NULL)
		ADD(card, extra);
	if (plan->left->len == 0 && plan->n_others == 0 && extra == NULL)
		ADD(card, axis_web_storage_text("help", "Nothing of it stays: every file Axis links to it is listed above, "
			"and its folders hold no other file Axis knows of."));
	return card;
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

gboolean
axis_web_title_files_remove_choice(
	HtmxRequest  *request,
	gboolean     *delete,
	const gchar **why
){
	const gchar *keep = htmx_request_get_form_value(request, AXIS_WEB_TITLE_FILES_KEEP);
	const gchar *drop = htmx_request_get_form_value(request, AXIS_WEB_TITLE_FILES_DELETE);

	*delete = FALSE;
	*why = NULL;
	/* The fields of the form before this one: its radio and its second tick
	 * could disagree, and a post that has them is not read at all. */
	if (htmx_request_get_form_value(request, "files") != NULL ||
	    htmx_request_get_form_value(request, "files_confirm") != NULL) {
		*why = "This form is from an earlier version of the page. Nothing was removed and no file was touched: open "
			"the page again, and press the button that says what you want.";
		return FALSE;
	}
	if ((keep != NULL && strcmp(keep, "yes") != 0) || (drop != NULL && strcmp(drop, "yes") != 0) ||
	    (keep != NULL) == (drop != NULL)) {
		*why = "The form must say one thing about the files: keep them, or delete them. Nothing was removed and no "
			"file was touched: open the page again, and press one of its two buttons.";
		return FALSE;
	}
	*delete = drop != NULL;
	return TRUE;
}

void
axis_web_title_files_remove_buttons(
	HtmxNode                   *form,
	const AxisImportTitleFiles *plan,
	const gchar                *id_prefix,
	const gchar                *noun,
	const gchar                *keep_words,
	const gchar                *back
){
	gboolean can_delete = plan != NULL && plan->busy == NULL && plan->take->len > 0;
	g_autofree gchar *tick_id = g_strdup_printf("%s-remove-confirm", id_prefix);
	g_autofree gchar *tick = g_strdup_printf("Yes, remove this %s", noun);
	g_autofree gchar *count = can_delete ? axis_web_count(plan->take->len, "file", "files") : NULL;
	g_autofree gchar *delete_label = can_delete ? g_strdup_printf("Remove, and delete its %s", count) : NULL;
	g_autofree gchar *keep_text = g_strdup_printf("\"Remove, and keep its files\" touches no file.%s%s",
		keep_words != NULL && keep_words[0] != '\0' ? " " : "", keep_words != NULL ? keep_words : "");
	HtmxDiv *actions = htmx_div_new();
	HtmxButton *keep = htmx_button_new_submit();

	ADD(form, axis_web_storage_checkbox(tick_id, tick, "confirm", TRUE));
	ADD(form, axis_web_storage_text("help title-remove-keep", keep_text));
	if (can_delete) {
		g_autofree gchar *wait = axis_web_title_files_wait_words(plan->retention_s);
		g_autofree gchar *size = axis_size_format(plan->bytes);
		g_autofree gchar *text = plan->retention_s > 0 ?
			g_strdup_printf("\"%s\" deletes the %s (%s) listed on this page: they go into the recycle folder of their "
				"disk and wait there %s, then Axis deletes them for good.", delete_label, count, size, wait) :
			g_strdup_printf("\"%s\" deletes the %s (%s) listed on this page: they go into the recycle folder of their "
				"disk and are deleted for good at the next clean-up, within the hour.", delete_label, count, size);

		ADD(form, axis_web_storage_text("help title-remove-delete", text));
		ADD(form, axis_web_auth_hidden("digest", plan->digest));
	}
	htmx_element_add_class(HTMX_ELEMENT(actions), "actions");
	htmx_element_add_class(HTMX_ELEMENT(actions), "title-remove-actions");
	/* The way back first; the two removals, which cannot be undone, after it
	 * and apart, drawn as such (web-shell, "A row of actions has one look and
	 * one order").  Of the two the one that keeps its files comes first:
	 * Enter in the form presses it (the way back is a link). */
	ADD(actions, axis_web_action_link_new(AXIS_WEB_ACTION_PLAIN, back, "Keep it"));
	htmx_node_set_text_content(HTMX_NODE(keep), "Remove, and keep its files");
	htmx_element_add_class(HTMX_ELEMENT(keep), "button-danger");
	htmx_element_add_class(HTMX_ELEMENT(keep), "actions-apart");
	htmx_element_set_attribute(HTMX_ELEMENT(keep), "name", AXIS_WEB_TITLE_FILES_KEEP);
	htmx_element_set_attribute(HTMX_ELEMENT(keep), "value", "yes");
	ADD(actions, keep);
	if (can_delete) {
		HtmxButton *drop = htmx_button_new_submit();

		htmx_node_set_text_content(HTMX_NODE(drop), delete_label);
		htmx_element_add_class(HTMX_ELEMENT(drop), "button-danger");
		htmx_element_set_attribute(HTMX_ELEMENT(drop), "name", AXIS_WEB_TITLE_FILES_DELETE);
		htmx_element_set_attribute(HTMX_ELEMENT(drop), "value", "yes");
		ADD(actions, drop);
	}
	ADD(form, actions);
}

gchar *
axis_web_title_files_wait_words(gint64 seconds)
{
	if (seconds <= 0)
		return g_strdup("");
	if (seconds % 86400 == 0)
		return g_strdup_printf("for %" G_GINT64_FORMAT " %s", seconds / 86400, seconds == 86400 ? "day" : "days");
	if (seconds % 3600 == 0)
		return g_strdup_printf("for %" G_GINT64_FORMAT " %s", seconds / 3600, seconds == 3600 ? "hour" : "hours");
	if (seconds % 60 == 0)
		return g_strdup_printf("for %" G_GINT64_FORMAT " %s", seconds / 60, seconds == 60 ? "minute" : "minutes");
	return g_strdup_printf("for %" G_GINT64_FORMAT " seconds", seconds);
}

HtmxNode *
axis_web_title_files_removed_notice(
	const AxisImportTitleFilesJob *job,
	gint64                         job_id,
	const gchar                   *noun
){
	HtmxDiv *box = htmx_div_new();
	HtmxP *line = htmx_p_new();
	g_autofree gchar *text = NULL;
	g_autofree gchar *href = NULL;
	gboolean warn = FALSE;

	htmx_element_add_class(HTMX_ELEMENT(box), "notice");
	htmx_element_add_class(HTMX_ELEMENT(box), "title-files-removed");
	htmx_element_set_attribute(HTMX_ELEMENT(box), "role", "status");
	if (job == NULL) {
		text = g_strdup_printf("The %s was removed. Its files are being deleted: they go into the recycle folder of "
			"their disk, and its job says which went.", noun);
	} else {
		const gchar *what = job->label != NULL && job->label[0] != '\0' ? job->label : "The title";
		g_autofree gchar *count = axis_web_count(job->n_files, "file", "files");
		g_autofree gchar *wait = axis_web_title_files_wait_words(job->retention_s);
		g_autofree gchar *where = job->retention_s > 0 ? g_strdup_printf("they wait in the recycle folder %s", wait) :
			g_strdup("they are deleted for good at the next clean-up, within the hour");

		if (g_strcmp0(job->state, "queued") == 0 || g_strcmp0(job->state, "running") == 0)
			text = g_strdup_printf("%s was removed. Its %s %s being deleted (%s).", what, count,
				job->n_files == 1 ? "is" : "are", where);
		else if (g_strcmp0(job->state, "succeeded") == 0)
			text = g_strdup_printf("%s was removed. The deletion of its %s is done (%s); its job says which went and "
				"which stayed.", what, count, where);
		else {
			warn = TRUE;
			text = g_strdup_printf("%s was removed, but the deletion of its files stopped: its job says which went "
				"and which stay, and can retry it.", what);
		}
	}
	if (warn)
		htmx_element_add_class(HTMX_ELEMENT(box), "notice-warning");
	else
		htmx_element_add_class(HTMX_ELEMENT(box), "notice-ok");
	htmx_node_set_text_content(HTMX_NODE(line), text);
	ADD(box, line);
	if (job_id > 0) {
		HtmxP *more = htmx_p_new();

		href = g_strdup_printf("/jobs/%" G_GINT64_FORMAT, job_id);
		ADD(more, axis_web_browser_link(href, "See what was deleted"));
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

/* ── The job's page ─────────────────────────────────────────────── */

gpointer
axis_web_title_files_job_collect(
	gint64    job_id,
	gboolean  admin,
	gpointer  user_data
){
	AxisImport *import = user_data;
	AxisImportTitleFilesDescription *d = NULL;
	g_autoptr(GError) error = NULL;

	if (!admin || import == NULL)
		return NULL;
	if (!axis_import_title_files_describe(import, job_id, &d, &error)) {
		g_warning("job %" G_GINT64_FORMAT ": what it did could not be read for its page: %s", job_id, error->message);
		return NULL;
	}
	return d;
}

void
axis_web_title_files_job_free(gpointer figures)
{
	axis_import_title_files_description_free(figures);
}

/* A list of @texts, and "and N more" when @total is more. */
static HtmxNode *
named_list(
	const GPtrArray *texts,
	guint            total,
	const gchar     *css_class
){
	HtmxUl *list = htmx_ul_new();
	guint i;

	if (css_class != NULL)
		htmx_element_add_class(HTMX_ELEMENT(list), css_class);
	for (i = 0; i < texts->len; i++) {
		HtmxLi *item = htmx_li_new();

		ADD(item, axis_web_browser_name_node(g_ptr_array_index(texts, i)));
		ADD(list, item);
	}
	list_more(list, MAX(total, texts->len), texts->len);
	return HTMX_NODE(list);
}

/* The title's page, as the job left it: the season's series, the series on
 * disk, or the removed title's page; %NULL for none. */
static gchar *
title_href(const AxisImportTitleFilesDescription *d)
{
	if (g_strcmp0(d->module, "tv") == 0 && !d->removed && d->owner_id > 0)
		return g_strdup_printf("/series/%" G_GINT64_FORMAT, d->owner_id);
	if (g_strcmp0(d->module, "tv") == 0 && d->owner_id <= 0 && d->title_id > 0)
		return g_strdup_printf("/series/on-disk/%" G_GINT64_FORMAT, d->title_id);
	if (d->title_id > 0)
		return g_strdup_printf("/title/%" G_GINT64_FORMAT, d->title_id);
	return NULL;
}

/* "Harbour Lights (2024), a series removed with it", ... */
static gchar *
asked_words(const AxisImportTitleFilesDescription *d)
{
	g_autofree gchar *count = axis_web_count(d->n_files, "file", "files");
	g_autofree gchar *size = axis_size_format(d->bytes);
	g_autofree gchar *videos = axis_web_count(d->n_videos, "video", "videos");
	const gchar *label = d->label != NULL && d->label[0] != '\0' ? d->label : d->title_label != NULL ?
		d->title_label : "a title";
	const gchar *noun = g_strcmp0(d->module, "movies") == 0 ? "movie" : "series";
	g_autofree gchar *why = NULL;
	g_autofree gchar *parts = NULL;
	g_autofree gchar *who = NULL;

	if (d->removed && d->owner_id > 0)
		why = g_strdup_printf(", when the %s was removed", noun);
	else if (d->owner_id <= 0)
		why = g_strdup(", a series on disk that Axis does not manage");
	else
		why = g_strdup("");
	parts = d->n_files == d->n_videos ? g_strdup_printf("%s", videos) : g_strdup_printf("%s and %u %s beside %s",
		videos, d->n_files - d->n_videos, d->n_files - d->n_videos == 1 ? "subtitle" : "subtitles",
		d->n_videos == 1 ? "it" : "them");
	who = d->user != NULL ? g_strdup_printf("%s asked", d->user) : g_strdup("Axis was asked");
	return g_strdup_printf("%s to delete the files of %s%s: %s (%s), %s.", who, label, why, count, size, parts);
}

static HtmxNode *
asked_card(const AxisImportTitleFilesDescription *d)
{
	HtmxNode *card = axis_web_storage_card("What was asked");
	g_autofree gchar *words = asked_words(d);
	gboolean ended = d->finished_us > 0 || (g_strcmp0(d->state, "queued") != 0 && g_strcmp0(d->state, "running") != 0);

	htmx_element_set_id(HTMX_ELEMENT(card), "job-asked");
	htmx_element_add_class(HTMX_ELEMENT(card), "title-files-job");
	ADD(card, axis_web_storage_text(NULL, words));
	if (d->n_no_item > 0) {
		g_autofree gchar *files = axis_web_count(d->n_no_item, "of them is a file", "of them are files");
		g_autofree gchar *text = g_strdup_printf("%s of the series on no episode.", files);

		ADD(card, axis_web_storage_text("help", text));
	}
	/* The files it was to move, until it says what it moved. */
	if ((!ended || !d->has_outcome) && d->asked->len > 0) {
		/* A job that ended before Axis recorded what such a job did. */
		if (ended)
			ADD(card, axis_web_storage_text("help", d->n_files == 1 ? "The job has ended. It ran before Axis recorded "
				"what such a job did, so this page cannot say what became of the file. The file it was asked to move "
				"into the recycle folder:" : "The job has ended. It ran before Axis recorded what such a job did, so "
				"this page cannot say what became of each file. The files it was asked to move into the recycle "
				"folder:"));
		else
			ADD(card, axis_web_storage_text("help", d->n_files == 1 ? "The file it is to move into the recycle folder:" :
				"The files it is to move into the recycle folder:"));
		ADD(card, named_list(d->asked, d->n_files, "title-files-job-asked"));
	}
	if (d->n_review_left > 0) {
		g_autofree gchar *files = axis_web_count(d->n_review_left, "file", "files");
		g_autofree gchar *text = g_strdup_printf("The page that asked left %s on disk, which the job does not touch:",
			files);

		ADD(card, axis_web_storage_text("help", text));
		ADD(card, named_list(d->review_left, d->n_review_left, "title-files-job-review-left"));
	}
	return card;
}

/* The words for when the files moved are deleted for good. */
static gchar *
until_words(const AxisImportTitleFilesDescription *d)
{
	g_autofree gchar *after = NULL;
	g_autofree gchar *when = NULL;
	gint64 ended = d->ended_us > 0 ? d->ended_us : d->finished_us;

	if (d->retention_s <= 0)
		return g_strdup("The recycle folder keeps nothing here (import.recycle_retention is 0), so Axis deletes them "
			"for good at the next clean-up, and they cannot be put back.");
	after = axis_import_retention_words(d->retention_s);
	if (ended <= 0)
		return g_strdup_printf("Axis deletes them for good %s. Until then an administrator can put each back from "
			"Recycled duplicates.", after);
	when = axis_web_format_time(ended + d->retention_s * G_USEC_PER_SEC, "");
	return g_strdup_printf("Axis deletes them for good %s, at about %s. Until then an administrator can put each back "
		"from Recycled duplicates.", after, when);
}

static HtmxNode *
done_card(const AxisImportTitleFilesDescription *d)
{
	HtmxNode *card = axis_web_storage_card("What was done");

	htmx_element_set_id(HTMX_ELEMENT(card), "job-done");
	htmx_element_add_class(HTMX_ELEMENT(card), "title-files-job");
	if (g_strcmp0(d->state, "queued") == 0) {
		ADD(card, axis_web_storage_text(NULL, "Nothing yet: the job waits for its turn. Open this page again once it "
			"has ended to see what it did."));
		return card;
	}
	if (g_strcmp0(d->state, "running") == 0) {
		ADD(card, axis_web_storage_text(NULL, "The job is running: the progress above says how far it is. Open this "
			"page again once it has ended to see what it did."));
		return card;
	}
	if (!d->has_outcome) {
		ADD(card, axis_web_storage_text(NULL, g_strcmp0(d->state, "succeeded") == 0 ? "This job does not say here what "
			"it did: it ran before Axis kept that for this page. The title's history says which files went." :
			"The job ended before it moved any file: its error is above. Retry it, or delete again from the title's "
			"page."));
		return card;
	}
	if (d->moved > 0) {
		g_autofree gchar *count = axis_web_count(d->moved, "file", "files");
		g_autofree gchar *size = axis_size_format(d->moved_bytes);
		g_autoptr(GString) disks = g_string_new(NULL);
		g_autofree gchar *text = NULL;
		g_autofree gchar *until = until_words(d);
		guint i;

		for (i = 0; i < d->disks->len; i++)
			g_string_append_printf(disks, "%s%s", i == 0 ? "" : i + 1 == d->disks->len ? " and " : ", ",
				(const gchar *)g_ptr_array_index(d->disks, i));
		text = g_strdup_printf("Moved %s (%s) into the recycle folder of %s (.axis-recycle at the top of the disk).",
			count, size, disks->len > 0 ? disks->str : "their disk");
		ADD(card, axis_web_storage_text("title-files-job-moved", text));
		ADD(card, axis_web_storage_text(NULL, until));
	} else {
		ADD(card, axis_web_storage_text("title-files-job-moved", "No file was moved."));
	}
	if (d->gone > 0) {
		g_autofree gchar *text = g_strdup_printf("%u %s gone already: an earlier run of this job, or something else, "
			"took %s.", d->gone, d->gone == 1 ? "file was" : "files were", d->gone == 1 ? "it" : "them");

		ADD(card, axis_web_storage_text(NULL, text));
	}
	if (d->stopped) {
		g_autofree gchar *text = NULL;

		if (d->cancelled)
			text = g_strdup_printf("The job was cancelled. %u %s not looked at, and %s where %s %s: retry the job, or "
				"delete again from the title's page, to take %s.", d->remaining, d->remaining == 1 ? "file was" :
				"files were", d->remaining == 1 ? "stays" : "stay", d->remaining == 1 ? "it" : "they",
				d->remaining == 1 ? "was" : "were", d->remaining == 1 ? "it" : "them");
		else
			text = g_strdup_printf("The job stopped: %s. %u %s not looked at, and %s where %s %s; no folder was "
				"removed. Retry the job, or delete again from the title's page, to take %s.", d->stop != NULL ?
				d->stop : "it could not go on", d->remaining, d->remaining == 1 ? "file was" : "files were",
				d->remaining == 1 ? "stays" : "stay", d->remaining == 1 ? "it" : "they", d->remaining == 1 ? "was" :
				"were", d->remaining == 1 ? "it" : "them");
		ADD(card, axis_web_storage_text("title-files-job-stopped", text));
	}
	if (d->left > 0) {
		g_autofree gchar *text = g_strdup_printf("%u %s on disk, each with why:", d->left, d->left == 1 ? "file stayed" :
			"files stayed");

		ADD(card, axis_web_storage_text(NULL, text));
		ADD(card, named_list(d->left_files, d->left, "title-files-job-left"));
	}
	if (d->folders_removed > 0) {
		g_autofree gchar *text = g_strdup_printf("%u empty %s removed.", d->folders_removed, d->folders_removed == 1 ?
			"folder was" : "folders were");

		ADD(card, axis_web_storage_text(NULL, text));
	}
	if (d->kept->len > 0) {
		ADD(card, axis_web_storage_text(NULL, d->kept->len == 1 ? "This folder stays, with what it still holds:" :
			"These folders stay, with what they still hold:"));
		ADD(card, named_list(d->kept, d->kept->len, "title-files-job-kept"));
	}
	if (d->moved_files->len > 0) {
		ADD(card, axis_web_storage_text("help", d->moved == 1 ? "The file moved:" : "The files moved:"));
		ADD(card, named_list(d->moved_files, d->moved, "title-files-job-files"));
	}
	return card;
}

HtmxNode *
axis_web_title_files_job_render(
	HtmxRequest *request,
	gint64       job_id,
	gpointer     figures,
	gpointer     user_data
){
	const AxisImportTitleFilesDescription *d = figures;
	HtmxDiv *box = htmx_div_new();
	HtmxDiv *links = htmx_div_new();
	g_autofree gchar *href = title_href(d);

	(void)request;
	(void)job_id;
	(void)user_data;
	htmx_element_add_class(HTMX_ELEMENT(box), "title-files-job-words");
	ADD(box, asked_card(d));
	ADD(box, done_card(d));
	htmx_element_add_class(HTMX_ELEMENT(links), "actions");
	if (href != NULL) {
		g_autofree gchar *text = g_strdup_printf("Open %s", d->title_label != NULL && d->title_label[0] != '\0' ?
			d->title_label : "the title");

		ADD(links, axis_web_browser_link(href, text));
	}
	ADD(links, axis_web_browser_link("/duplicates/recycled", "Recycled duplicates"));
	ADD(box, links);
	return HTMX_NODE(box);
}
