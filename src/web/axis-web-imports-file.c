/*
 * axis-web-imports-file.c - a library file's page: "Delete this file" and
 * "Delete and search for a replacement" for a file on its disk, and "Search
 * for a replacement" and "Remove this record now" for a file the scans no
 * longer find (file-delete-and-replace)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 *   GET  /library/file/:id/delete   the review: the path, the size, the
 *                                   disk, the title it is a file of, the
 *                                   recycle folder and how long it keeps the
 *                                   file; ?search=yes for Delete and search;
 *                                   writes nothing
 *   POST /library/file/:id/delete   confirm=yes (the box), digest=,
 *                                   search=yes
 *   POST /library/file/:id/search   a missing file: its title searched for
 *                                   now
 *   GET  /library/file/:id/forget   a missing file: what removing its record
 *                                   now does; writes nothing
 *   POST /library/file/:id/forget   remove it now
 *
 * Administrators only: the routes are AXIS_WEB_ROUTE_ADMIN, the forms post
 * with the session's CSRF field, and the card on the file's page is drawn
 * for nobody else.  The deletion is the import layer's, by the path a
 * removed duplicate takes (axis_import_file_delete()); the record's removal
 * is the library's, by the statement its scans use
 * (axis_library_forget_missing()).  Nothing here touches a disk.  A post
 * that is out of date, or that the rules refuse, changes nothing and shows
 * the review again with status 409.  File names are set as text.
 */

#include "web/axis-web-imports-private.h"

#include <string.h>

#include "core/axis-size.h"
#include "library/axis-library-name.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-private.h"
#include "web/axis-web-storage-private.h"
#include "web/axis-web-table.h"
#include "web/axis-web-text.h"
#include "web/axis-web-action-row.h"

#define ADD axis_web_storage_add

typedef enum
{
	ACT_REVIEW,
	ACT_DELETE,
	ACT_SEARCH,
	ACT_FORGET_REVIEW,
	ACT_FORGET
} Act;

typedef struct
{
	Act                    act;
	gint64                 file_id;
	gboolean               search;
	gchar                 *digest;
	gchar                 *user;
	AxisImportDupGroup    *group;
	AxisImportDupOutcome   outcome;
	gchar                 *refusal;
	gchar                 *said;
	gchar                 *root_name;
	gchar                 *path;	/* the removed record's */
	GError                *error;
} FileWork;

static void
file_work_free(gpointer data)
{
	FileWork *work = data;

	g_free(work->digest);
	g_free(work->user);
	axis_import_dup_group_free(work->group);
	g_free(work->refusal);
	g_free(work->said);
	g_free(work->root_name);
	g_free(work->path);
	g_clear_error(&work->error);
	g_free(work);
}

/* Whether a title's module is on (any thread): a title is searched for only
 * while it is. */
static gboolean
module_on(
	const gchar *module,
	gpointer     data
){
	AxisWebImports *self = data;

	return self->registry == NULL || axis_module_registry_is_enabled(self->registry, module);
}

static void
file_run(
	AxisWebImports *self,
	gpointer        data
){
	FileWork *work = data;

	switch (work->act) {
	case ACT_REVIEW:
		axis_import_file_delete_review(self->import, work->file_id, module_on, self, &work->group, &work->error);
		break;
	case ACT_DELETE:
		axis_import_file_delete(self->import, work->file_id, work->digest, work->search, work->user, module_on, self,
			&work->outcome, &work->refusal, &work->group, &work->error);
		break;
	case ACT_SEARCH:
		axis_import_file_search(self->import, work->file_id, work->user, module_on, self, &work->said, &work->refusal,
			&work->error);
		break;
	case ACT_FORGET_REVIEW:
		axis_import_file_title(self->import, work->file_id, module_on, self, &work->group, &work->error);
		break;
	case ACT_FORGET:
		/* What it was a file of, for the page afterwards; then the record. */
		if (axis_import_file_title(self->import, work->file_id, module_on, self, &work->group, &work->error) &&
		    work->group != NULL)
			axis_library_forget_missing(self->library, work->file_id, work->user, &work->path, &work->refusal,
				&work->error);
		break;
	}
	if (work->group != NULL) {
		const AxisImportDupFile *f = g_ptr_array_index(work->group->files, 0);
		g_autoptr(AxisRootInfo) root = NULL;

		if (axis_storage_get_root(axis_import_get_storage(self->import), f->file->root_id, &root, NULL) && root != NULL)
			work->root_name = g_strdup(root->name);
	}
}

/* ── Pieces ─────────────────────────────────────────────────────── */

static gchar *
kept_for(gint64 seconds)
{
	if (seconds % 86400 == 0)
		return g_strdup_printf("%" G_GINT64_FORMAT " %s", seconds / 86400, seconds == 86400 ? "day" : "days");
	if (seconds % 3600 == 0)
		return g_strdup_printf("%" G_GINT64_FORMAT " %s", seconds / 3600, seconds == 3600 ? "hour" : "hours");
	return g_strdup_printf("%" G_GINT64_FORMAT " seconds", seconds);
}

static gchar *
file_href(gint64 file_id)
{
	return g_strdup_printf("/library/file/%" G_GINT64_FORMAT, file_id);
}

/* The file's last name, for a sentence. */
static gchar *
name_of(const AxisImportDupGroup *group)
{
	const AxisImportDupFile *f = g_ptr_array_index(group->files, 0);
	g_autofree gchar *shown = axis_library_name_display(f->file->rel_path);
	const gchar *slash = shown != NULL ? strrchr(shown, '/') : NULL;

	return g_strdup(slash != NULL ? slash + 1 : shown != NULL ? shown : "the file");
}

/* Where it is, how big, on which disk, and what it is a file of. */
static HtmxNode *
facts_of(const FileWork *work)
{
	const AxisImportDupGroup *group = work->group;
	const AxisImportDupFile *f = g_ptr_array_index(group->files, 0);
	g_autofree gchar *size = axis_size_format((guint64)MAX(f->file->size, 0));
	HtmxNode *facts = axis_web_browser_facts_new();

	axis_web_browser_fact_node(facts, "Path", axis_web_browser_name_node(f->file->rel_path));
	if (work->root_name != NULL)
		axis_web_browser_fact(facts, "Library folder", work->root_name);
	axis_web_browser_fact(facts, "Disk", f->volume_name != NULL ? f->volume_name : "Not one Axis knows any more");
	axis_web_browser_fact(facts, "Size", size);
	if (group->module != NULL && group->href != NULL)
		axis_web_browser_fact_node(facts, "A file of", axis_web_browser_link(group->href, group->label));
	else
		axis_web_browser_fact(facts, "A file of", "Nothing: it is not linked to a movie, an episode or a book");
	return facts;
}

static HtmxResponse *
respond(
	HtmxRequest *request,
	const gchar *title,
	HtmxDiv     *content,
	guint        status
){
	HtmxResponse *response = axis_web_page_respond(request, title, HTMX_NODE(content));

	if (status != 200)
		htmx_response_set_status(response, status);
	return response;
}

/* A page with a heading, a notice and a way back. */
static HtmxResponse *
result_page(
	HtmxRequest *request,
	const gchar *title,
	gboolean     is_error,
	const gchar *text,
	gint64       file_id,
	guint        status
){
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autofree gchar *back = file_href(file_id);
	HtmxHeading *h1 = htmx_h1_new();

	htmx_node_set_text_content(HTMX_NODE(h1), title);
	ADD(content, h1);
	ADD(content, axis_web_auth_notice(is_error, text));
	ADD(content, axis_web_browser_link(back, "Back to the file"));
	return respond(request, title, content, status);
}

/* ── Delete this file ───────────────────────────────────────────── */

/* The review: what goes, where, for how long, and the form; @notice (an
 * error) above it when a post changed nothing. */
static HtmxResponse *
review_page(
	HtmxRequest *request,
	FileWork    *work,
	const gchar *notice,
	guint        status
){
	const AxisImportDupGroup *group = work->group;
	const gchar *title = work->search ? "Delete and search for a replacement" : "Delete this file";
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autofree gchar *back = file_href(work->file_id);
	g_autofree gchar *action = g_strdup_printf("/library/file/%" G_GINT64_FORMAT "/delete", work->file_id);
	g_autofree gchar *name = name_of(group);
	HtmxHeading *h1 = htmx_h1_new();
	HtmxNode *card = axis_web_storage_card("The file");
	HtmxNode *form;
	HtmxDiv *actions;

	htmx_node_set_text_content(HTMX_NODE(h1), title);
	ADD(content, h1);
	if (notice != NULL)
		ADD(content, axis_web_auth_notice(TRUE, notice));
	ADD(card, facts_of(work));
	ADD(content, card);
	card = axis_web_storage_card("What happens");
	ADD(content, card);
	if (group->busy != NULL) {
		if (notice == NULL || strcmp(notice, group->busy) != 0)
			ADD(card, axis_web_auth_notice(TRUE, group->busy));
		ADD(card, axis_web_storage_text("help", "Nothing can be deleted now."));
		ADD(content, axis_web_browser_link(back, "Back to the file"));
		return respond(request, title, content, status);
	}
	if (work->search && group->search_why != NULL) {
		g_autofree gchar *text = g_strdup_printf("Axis cannot search for a replacement now: %s", group->search_why);
		g_autofree gchar *plain = g_strdup_printf("/library/file/%" G_GINT64_FORMAT "/delete", work->file_id);

		if (notice == NULL || strstr(notice, group->search_why) == NULL)
			ADD(card, axis_web_auth_notice(TRUE, text));
		ADD(card, axis_web_browser_link(plain, "Delete it without a search"));
		ADD(content, axis_web_browser_link(back, "Back to the file"));
		return respond(request, title, content, status);
	}
	if (group->retention_s == 0) {
		ADD(card, axis_web_auth_notice(TRUE, "The recycle folder keeps nothing (import.recycle_retention is 0): the "
			"file is deleted for good at the next clean-up, within the hour. It cannot be brought back."));
	} else {
		g_autofree gchar *kept = kept_for(group->retention_s);
		const AxisImportDupFile *f = g_ptr_array_index(group->files, 0);
		g_autofree gchar *text = g_strdup_printf("The file is moved into the recycle folder of its own disk (.axis-recycle "
			"at the top of %s), under its library path. Axis deletes it from there after %s. Until then an "
			"administrator can put it back from Duplicates, Recycled duplicates.", f->volume_name != NULL ?
			f->volume_name : "the disk", kept);

		ADD(card, axis_web_storage_text(NULL, text));
	}
	if (group->hand != NULL) {
		g_autofree gchar *text = g_strdup_printf("Kept by hand or brought over: %s.", group->hand);

		ADD(card, axis_web_storage_text("help", text));
	}
	if (group->module != NULL) {
		g_autofree gchar *text = g_strdup_printf("Its record in the library and its link to %s go with it, so %s shows "
			"that file as gone. Subtitle files beside it are left where they are.", group->label, group->label);

		ADD(card, axis_web_storage_text(NULL, text));
	} else {
		ADD(card, axis_web_storage_text(NULL, "Its record in the library goes with it. Subtitle files beside it are left "
			"where they are."));
	}
	if (work->search) {
		g_autofree gchar *text = g_strdup_printf("Then Axis searches for %s at once, as Search now on its page does, and "
			"grabs a release that its quality profile accepts.", group->label);

		ADD(card, axis_web_storage_text(NULL, text));
	} else if (group->stays != NULL) {
		/* (Its owner says which copy stays, and that nothing is searched
		 * for: a book's second file.) */
		ADD(card, axis_web_storage_text(NULL, group->stays));
	} else {
		ADD(card, axis_web_storage_text("help", "A monitored title is searched for again at its next scheduled search, "
			"and Delete and search for a replacement does it now. A title that is not monitored is not searched for."));
	}
	form = axis_web_auth_post_form(request, action);
	htmx_element_add_class(HTMX_ELEMENT(form), "form");
	htmx_element_add_class(HTMX_ELEMENT(form), "file-delete-form");
	ADD(form, axis_web_auth_hidden("digest", group->digest));
	if (work->search)
		ADD(form, axis_web_auth_hidden("search", "yes"));
	{
		g_autofree gchar *confirm = g_strdup_printf(group->retention_s == 0 ? "Delete %s for good" : "Delete %s", name);

		ADD(form, axis_web_storage_checkbox("file-delete-confirm", confirm, "confirm", TRUE));
	}
	actions = htmx_div_new();
	htmx_element_add_class(HTMX_ELEMENT(actions), "actions");
	ADD(actions, axis_web_auth_button(work->search ? "Delete and search" : group->retention_s == 0 ? "Delete for good" :
		"Delete this file", "button-danger"));
	ADD(form, actions);
	ADD(card, form);
	ADD(content, axis_web_browser_link(back, "Back to the file"));
	return respond(request, title, content, status);
}

/* What a deletion did. */
static HtmxResponse *
deleted_page(
	HtmxRequest *request,
	FileWork    *work
){
	const AxisImportDupGroup *group = work->group;
	const AxisImportDupFile *f = g_ptr_array_index(group->files, 0);
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autofree gchar *name = name_of(group);
	g_autofree gchar *where = f->recycle_path != NULL ? axis_library_name_display(f->recycle_path) : NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *gone = group->module != NULL ? g_strdup_printf("Its record and its link to %s are gone.",
		group->label) : g_strdup("Its record is gone.");
	HtmxHeading *h1 = htmx_h1_new();

	htmx_node_set_text_content(HTMX_NODE(h1), "File deleted");
	ADD(content, h1);
	if (f->unrecorded) {
		text = g_strdup_printf("%s was moved into the recycle folder of its disk, but Axis could not record that: %s",
			name, f->failure != NULL ? f->failure : "the library still lists it for now.");
		ADD(content, axis_web_auth_notice(TRUE, text));
	} else if (group->retention_s == 0) {
		text = g_strdup_printf("%s was moved into the recycle folder of %s (%s) and is deleted for good at the next "
			"clean-up. %s", name, f->volume_name != NULL ? f->volume_name :
			"its disk", where != NULL ? where : ".axis-recycle", gone);
		ADD(content, axis_web_auth_notice(FALSE, text));
	} else {
		g_autofree gchar *kept = kept_for(group->retention_s);

		text = g_strdup_printf("%s was moved into the recycle folder of %s (%s). Axis deletes it from there after %s; "
			"until then it can be put back from Duplicates, Recycled duplicates. %s", name, f->volume_name != NULL ?
			f->volume_name : "its disk", where != NULL ? where : ".axis-recycle", kept, gone);
		ADD(content, axis_web_auth_notice(FALSE, text));
	}
	if (group->history_lost)
		ADD(content, axis_web_auth_notice(TRUE, "The title's history could not be written (the database could not be "
			"reached). The deletion is in Axis's log, and Recycled duplicates lists the file."));
	if (group->searched != NULL)
		ADD(content, axis_web_auth_notice(group->searched_bad, group->searched));
	if (group->module != NULL && group->href != NULL) {
		g_autofree gchar *back = g_strdup_printf("Open %s", group->label);
		HtmxP *line = htmx_p_new();

		ADD(line, axis_web_browser_link(group->href, back));
		ADD(content, line);
	}
	{
		HtmxP *line = htmx_p_new();

		ADD(line, axis_web_browser_link("/duplicates/recycled", "Recycled duplicates"));
		ADD(content, line);
	}
	return respond(request, "File deleted", content, 200);
}

static HtmxResponse *
file_done(
	AxisWebImports *self,
	HtmxRequest    *request,
	gpointer        data
){
	FileWork *work = data;

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	switch (work->act) {
	case ACT_REVIEW:
		if (work->group == NULL)
			return axis_web_error_respond(request, 404, "Not found", "There is no such file in the library.");
		return review_page(request, work, NULL, 200);
	case ACT_DELETE:
		if (work->group == NULL)
			return result_page(request, "Nothing deleted", TRUE, "This file is not in the library's index any more. "
				"Nothing was deleted.", work->file_id, 409);
		if (work->outcome == AXIS_IMPORT_DUP_DONE) {
			const AxisImportDupFile *f = g_ptr_array_index(work->group->files, 0);

			axis_web_storage_audit(request, "file %" G_GINT64_FORMAT " of %s deleted into the recycle folder%s%s%s",
				work->file_id, work->group->label, f->unrecorded ? " (its record unfinished)" : "",
				work->search ? "; search: " : "", work->search && work->group->searched != NULL ?
				work->group->searched : "");
			return deleted_page(request, work);
		}
		axis_web_storage_audit(request, "file %" G_GINT64_FORMAT ": nothing deleted: %s", work->file_id,
			work->refusal != NULL ? work->refusal : "the page was out of date");
		return review_page(request, work, work->outcome == AXIS_IMPORT_DUP_CHANGED ? "Nothing was deleted: the file, "
			"its link or its disk changed since this page was shown. This is how it stands now: look again, then "
			"confirm." : work->refusal != NULL ? work->refusal : "Nothing was deleted.", 409);
	case ACT_SEARCH:
		axis_web_storage_audit(request, "file %" G_GINT64_FORMAT ": search for a replacement: %s", work->file_id,
			work->said != NULL ? work->said : work->refusal != NULL ? work->refusal : "");
		return result_page(request, "Search for a replacement", work->said == NULL, work->said != NULL ? work->said :
			work->refusal != NULL ? work->refusal : "No search was asked for.", work->file_id,
			work->said != NULL ? 200 : 409);
	case ACT_FORGET_REVIEW:
	case ACT_FORGET:
		break;
	}
	if (work->group == NULL)
		return axis_web_error_respond(request, 404, "Not found", "There is no such file in the library's index.");
	if (work->act == ACT_FORGET && work->refusal == NULL) {
		g_autoptr(HtmxDiv) content = htmx_div_new();
		g_autofree gchar *shown = axis_library_name_display(work->path);
		g_autofree gchar *text = g_strdup_printf("The record of %s was removed from the library%s%s. Nothing on any disk "
			"was touched.", shown != NULL ? shown : "the file", work->group->module != NULL ? ", with its link to " : "",
			work->group->module != NULL ? work->group->label : "");
		HtmxHeading *h1 = htmx_h1_new();
		HtmxP *line = htmx_p_new();

		axis_web_storage_audit(request, "file %" G_GINT64_FORMAT ": the record of a missing file removed", work->file_id);
		htmx_node_set_text_content(HTMX_NODE(h1), "Record removed");
		ADD(content, h1);
		ADD(content, axis_web_auth_notice(FALSE, text));
		if (work->group->module != NULL && work->group->href != NULL) {
			g_autofree gchar *open = g_strdup_printf("Open %s", work->group->label);

			ADD(line, axis_web_browser_link(work->group->href, open));
		} else {
			ADD(line, axis_web_browser_link("/library", "Files"));
		}
		ADD(content, line);
		return respond(request, "Record removed", content, 200);
	}
	{
		g_autoptr(HtmxDiv) content = htmx_div_new();
		g_autofree gchar *back = file_href(work->file_id);
		g_autofree gchar *action = g_strdup_printf("/library/file/%" G_GINT64_FORMAT "/forget", work->file_id);
		HtmxHeading *h1 = htmx_h1_new();
		HtmxNode *card = axis_web_storage_card("The file");
		const gchar *why = work->refusal;
		guint status = work->act == ACT_FORGET ? 409 : 200;

		htmx_node_set_text_content(HTMX_NODE(h1), "Remove this record now");
		ADD(content, h1);
		if (why == NULL && g_strcmp0(work->group->state, "missing") != 0)
			why = g_strcmp0(work->group->state, "present") == 0 ? "The last complete scan found this file on its disk, "
				"so its record stays." : "The last complete scan did not find this file, but it is not marked missing "
				"yet: the next complete scan, an hour or more later, decides. Look again after it.";
		if (why != NULL)
			ADD(content, axis_web_auth_notice(TRUE, why));
		ADD(card, facts_of(work));
		ADD(content, card);
		if (g_strcmp0(work->group->state, "missing") == 0) {
			HtmxNode *form = axis_web_auth_post_form(request, action);
			HtmxDiv *actions = htmx_div_new();

			card = axis_web_storage_card("What happens");
			ADD(card, axis_web_storage_text(NULL, "Axis removes the record of a missing file by itself 30 days after it "
				"was marked missing. This does the same now: the file leaves the library's index, with its link to a "
				"movie or an episode and what Axis read of it. Nothing on any disk is looked at or touched. If the file "
				"turns up again, the next scan adds it as a new file."));
			htmx_element_add_class(HTMX_ELEMENT(form), "form");
			htmx_element_add_class(HTMX_ELEMENT(actions), "actions");
			ADD(actions, axis_web_auth_button("Remove this record now", "button-danger"));
			ADD(form, actions);
			ADD(card, form);
			ADD(content, card);
		}
		ADD(content, axis_web_browser_link(back, "Back to the file"));
		return respond(request, "Remove this record now", content, status);
	}
}

/* ── The card on the file's page ────────────────────────────────── */

gpointer
axis_web_imports_file_collect(
	gint64       file_id,
	const gchar *kind,
	gpointer     user_data
){
	AxisWebImports *self = user_data;
	g_autoptr(GError) error = NULL;
	AxisImportDupGroup *group = NULL;

	if (self->registry != NULL && !axis_module_registry_is_enabled(self->registry, AXIS_IMPORT_MODULE_ID))
		return NULL;
	if (!axis_import_file_title(self->import, file_id, module_on, self, &group, &error)) {
		g_debug("file page: what file %" G_GINT64_FORMAT " is a file of could not be read: %s", file_id,
			error != NULL ? error->message : "?");
		return NULL;
	}
	return group;
}

void
axis_web_imports_file_free(gpointer figures)
{
	axis_import_dup_group_free(figures);
}

HtmxNode *
axis_web_imports_file_render(
	HtmxRequest *request,
	gint64       file_id,
	gpointer     figures,
	gpointer     user_data
){
	AxisWebImports *self = user_data;
	const AxisImportDupGroup *group = figures;
	const AxisImportDupFile *f;
	AxisWeb *web = axis_web_from_request(request);
	HtmxNode *card;
	AxisWebActionRow *actions;

	if (group == NULL || !axis_web_request_is_admin(request))
		return NULL;
	if (web != NULL && !axis_module_registry_is_enabled(axis_web_get_registry(web), AXIS_IMPORT_MODULE_ID))
		return NULL;
	f = g_ptr_array_index(group->files, 0);
	if (g_strcmp0(group->state, "present") == 0) {
		g_autofree gchar *kept = kept_for(group->retention_s);
		g_autofree gchar *text = group->retention_s == 0 ? g_strdup("Deleting moves the file into the recycle folder of "
			"its disk, which keeps nothing now: it is deleted for good at the next clean-up. A page shows what goes "
			"before anything is done.") : g_strdup_printf("Deleting moves the file into the recycle folder of its disk, "
			"where it stays for %s before Axis deletes it; until then it can be put back. A page shows what goes before "
			"anything is done.", kept);

		card = axis_web_storage_card("Delete or replace this file");
		htmx_element_set_id(HTMX_ELEMENT(card), "file-delete");
		if (group->busy != NULL) {
			ADD(card, axis_web_storage_text("help", group->busy));
			return card;
		}
		if (f->fixed != NULL) {
			g_autofree gchar *why = g_strdup_printf("Axis cannot delete it now: %s.", f->fixed);

			ADD(card, axis_web_storage_text("help", why));
			return card;
		}
		ADD(card, axis_web_storage_text("help", text));
		/* Both delete, each behind its page that confirms. */
		actions = axis_web_action_row_new(NULL);
		{
			g_autofree gchar *href = g_strdup_printf("/library/file/%" G_GINT64_FORMAT "/delete", file_id);

			axis_web_action_row_link(actions, AXIS_WEB_ACTION_DANGER, href, "Delete this file");
		}
		if (group->search_why == NULL) {
			g_autofree gchar *href = g_strdup_printf("/library/file/%" G_GINT64_FORMAT "/delete?search=yes", file_id);

			axis_web_action_row_link(actions, AXIS_WEB_ACTION_DANGER, href, "Delete and search for a replacement");
		}
		ADD(card, axis_web_action_row_end(actions));
		if (group->search_why != NULL) {
			g_autofree gchar *why = g_strdup_printf("Delete and search for a replacement is not offered: %s",
				group->search_why);

			ADD(card, axis_web_storage_text("help", why));
		}
		return card;
	}
	if (g_strcmp0(group->state, "missing") != 0) {
		card = axis_web_storage_card("Delete or replace this file");
		htmx_element_set_id(HTMX_ELEMENT(card), "file-delete");
		ADD(card, axis_web_storage_text("help", "The last complete scan did not find this file. If the next complete "
			"scan, an hour or more later, does not find it either, it is marked missing, and this page then offers to "
			"search for a replacement and to remove its record."));
		return card;
	}
	card = axis_web_storage_card("Replace this missing file");
	htmx_element_set_id(HTMX_ELEMENT(card), "file-delete");
	ADD(card, axis_web_storage_text("help", "Complete scans no longer find this file on its disk. Axis removes its "
		"record by itself 30 days after it was marked missing."));
	if (group->search_why == NULL) {
		g_autofree gchar *action = g_strdup_printf("/library/file/%" G_GINT64_FORMAT "/search", file_id);
		g_autofree gchar *text = g_strdup_printf("Searches for %s now, as Search now on its page does.", group->label);
		HtmxNode *form = axis_web_auth_post_form(request, action);

		htmx_element_add_class(HTMX_ELEMENT(form), "inline-form");
		axis_web_auth_add(form, axis_web_auth_button("Search for a replacement", "button-primary"));
		ADD(card, form);
		ADD(card, axis_web_storage_text("help", text));
	} else {
		g_autofree gchar *why = g_strdup_printf("Search for a replacement is not offered: %s", group->search_why);

		ADD(card, axis_web_storage_text("help", why));
	}
	if (self->library != NULL) {
		g_autofree gchar *href = g_strdup_printf("/library/file/%" G_GINT64_FORMAT "/forget", file_id);
		HtmxP *line = htmx_p_new();

		ADD(line, axis_web_browser_link(href, "Remove this record now"));
		ADD(card, line);
	}
	return card;
}

/* ── Handlers ───────────────────────────────────────────────────── */

static gboolean
digest_valid(const gchar *digest)
{
	guint i;

	if (digest == NULL || strlen(digest) != 32)
		return FALSE;
	for (i = 0; i < 32; i++) {
		if (!g_ascii_isxdigit(digest[i]) || g_ascii_isupper(digest[i]))
			return FALSE;
	}
	return TRUE;
}

static HtmxResponse *
start(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data,
	Act          act
){
	AxisWebImports *self = user_data;
	gint64 id = axis_web_storage_param_id(params);
	FileWork *work;

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is no such file in the library.");
	if ((act == ACT_FORGET_REVIEW || act == ACT_FORGET) && self->library == NULL)
		return axis_web_error_respond(request, 404, "Not found", "Removing a record is not offered here.");
	work = g_new0(FileWork, 1);
	work->act = act;
	work->file_id = id;
	work->user = g_strdup(axis_web_request_get_username(request));
	if (act == ACT_REVIEW)
		work->search = g_strcmp0(htmx_request_get_query_param(request, "search"), "yes") == 0;
	if (act == ACT_DELETE) {
		const gchar *digest = htmx_request_get_form_value(request, "digest");

		if (!axis_web_storage_form_yes(request, "confirm")) {
			file_work_free(work);
			return axis_web_error_respond(request, 400, "Not confirmed", "Tick the box to delete it. Nothing was "
				"deleted.");
		}
		if (!digest_valid(digest)) {
			file_work_free(work);
			return axis_web_error_respond(request, 400, "Nothing deleted", "Review the file first.");
		}
		work->digest = g_strdup(digest);
		work->search = axis_web_storage_form_yes(request, "search");
	}
	return axis_web_imports_dispatch(self, request, file_run, file_done, work, file_work_free);
}

static HtmxResponse *
handle_review(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	return start(request, params, user_data, ACT_REVIEW);
}

static HtmxResponse *
handle_delete(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	return start(request, params, user_data, ACT_DELETE);
}

static HtmxResponse *
handle_search(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	return start(request, params, user_data, ACT_SEARCH);
}

static HtmxResponse *
handle_forget_review(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	return start(request, params, user_data, ACT_FORGET_REVIEW);
}

static HtmxResponse *
handle_forget(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	return start(request, params, user_data, ACT_FORGET);
}

void
axis_web_imports_register_file(
	AxisWebImports *self,
	AxisWeb        *web
){
	axis_web_route_full(web, HTMX_METHOD_GET, "/library/file/:id/delete", AXIS_WEB_ROUTE_ADMIN, handle_review, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/library/file/:id/delete", AXIS_WEB_ROUTE_ADMIN, handle_delete, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/library/file/:id/search", AXIS_WEB_ROUTE_ADMIN, handle_search, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/library/file/:id/forget", AXIS_WEB_ROUTE_ADMIN, handle_forget_review,
		self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/library/file/:id/forget", AXIS_WEB_ROUTE_ADMIN, handle_forget, self);
}
