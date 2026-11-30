/*
 * axis-web-imports-byhand.c - two things done by hand (by-hand): a file
 * linked by hand renamed to match its link, and a removed duplicate put back
 * from the recycle folder
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 *   GET  /imports/rename?module=&owner=&file=
 *                                 what renaming the file would do: its name
 *                                 now and the one it gets, and each
 *                                 subtitle's; or why it is not renamed;
 *                                 writes nothing
 *   POST /imports/rename          module, owner, file, digest: rename it
 *   GET  /duplicates/recycled/restore?row=N
 *                                 what putting the removed duplicate back
 *                                 would do: where it goes, what it is linked
 *                                 to; or why it cannot; writes nothing
 *   POST /duplicates/recycled/restore
 *                                 row, digest: put it back
 *
 * All an administrator's (AXIS_WEB_ROUTE_ADMIN, and the shell's CSRF check
 * for the posts).  A confirmation says which file is touched and what
 * becomes of it before anything is done; the post carries the digest of what
 * it showed, the import module judges it all again, and when that is not
 * what was shown nothing is done and the confirmation is shown again with
 * status 409.  Names from the disk and the titles are set as text.
 */

#include "web/axis-web-imports-private.h"

#include <string.h>

#include "core/axis-size.h"
#include "library/axis-library-name.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-storage-private.h"

#define ADD axis_web_storage_add

static HtmxLi *
bullet(const gchar *text)
{
	HtmxLi *item = htmx_li_new();

	ADD(item, axis_web_breakable(text));
	return item;
}

/* A number of a query or a form, at least @min. */
static gboolean
number_of(
	const gchar *text,
	gint64       min,
	gint64      *out
){
	guint64 value = 0;

	if (text == NULL || !g_ascii_string_to_unsigned(text, 10, (guint64)MAX(min, 0), G_MAXINT64, &value, NULL))
		return FALSE;
	*out = (gint64)value;
	return TRUE;
}

/* The links page a title's file is linked on. */
static gchar *
links_href(
	const gchar *module,
	gint64       owner_id
){
	return g_strdup_printf(g_strcmp0(module, "tv") == 0 ? "/series/%" G_GINT64_FORMAT "/links" :
		"/films/%" G_GINT64_FORMAT "/links", owner_id);
}

/* ── Renaming a file to match its link ──────────────────────────── */

typedef struct
{
	gchar                   *module;
	gint64                   owner_id;
	gint64                   file_id;
	gboolean                 post;
	gchar                   *digest;
	gchar                   *user;
	AxisImportRename        *rename;
	AxisImportRenameOutcome  outcome;
	GError                  *error;
} RenameWork;

static void
rename_work_free(gpointer data)
{
	RenameWork *work = data;

	g_free(work->module);
	g_free(work->digest);
	g_free(work->user);
	axis_import_rename_free(work->rename);
	g_clear_error(&work->error);
	g_free(work);
}

static void
rename_run(
	AxisWebImports *self,
	gpointer        data
){
	RenameWork *work = data;

	if (work->post)
		axis_import_rename(self->import, work->module, work->owner_id, work->file_id, work->digest, work->user,
			&work->outcome, &work->rename, &work->error);
	else
		axis_import_rename_preview(self->import, work->module, work->owner_id, work->file_id, &work->rename,
			&work->error);
}

/* "Hearth.1995.mkv becomes Hearth (1995) {tmdb-6001}.mkv", with what keeps
 * it from being renamed, or what became of it. */
static HtmxUl *
names_list(
	const AxisImportRename *r,
	gboolean                after
){
	HtmxUl *list = htmx_ul_new();
	guint i;

	htmx_element_add_class(HTMX_ELEMENT(list), "release-reasons");
	for (i = 0; i < r->names->len; i++) {
		const AxisImportRenameName *one = g_ptr_array_index(r->names, i);
		g_autofree gchar *from = axis_library_name_display(one->from);
		g_autofree gchar *to = axis_library_name_display(one->to);
		g_autofree gchar *text = after ?
			(one->renamed ? g_strdup_printf("%s%s is %s now.", one->subtitle ? "The subtitle " : "", from, to) :
			g_strdup_printf("%s%s keeps its name%s%s", one->subtitle ? "The subtitle " : "", from,
				one->problem != NULL ? ": " : ".", one->problem != NULL ? one->problem : "")) :
			g_strdup_printf("%s%s becomes %s.%s%s", one->subtitle ? "The subtitle " : "", from, to,
				one->problem != NULL ? " " : "", one->problem != NULL ? one->problem : "");

		ADD(list, bullet(text));
	}
	return list;
}

static HtmxResponse *
rename_page(
	HtmxRequest       *request,
	const RenameWork  *work,
	const gchar       *changed
){
	const AxisImportRename *r = work->rename;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autofree gchar *back = links_href(r->module, r->owner_id);
	g_autofree gchar *folder = axis_library_name_display(r->folder);
	g_autofree gchar *where = g_strdup_printf("%s: %s, %s", r->volume_name != NULL ? r->volume_name : "its disk",
		r->root_name != NULL ? r->root_name : "its library folder", folder[0] != '\0' ? folder : "at its top");
	HtmxHeading *title = htmx_h1_new();
	HtmxResponse *response;
	HtmxNode *card;
	HtmxNode *facts;

	htmx_node_set_text_content(HTMX_NODE(title), "Rename the file to match its link?");
	ADD(content, title);
	if (changed != NULL)
		ADD(content, axis_web_auth_notice(TRUE, changed));
	card = axis_web_storage_card("What would be renamed");
	htmx_element_set_id(HTMX_ELEMENT(card), "rename-file");
	facts = axis_web_browser_facts_new();
	if (r->label != NULL)
		axis_web_browser_fact_node(facts, "Linked by hand to", axis_web_breakable(r->label));
	axis_web_browser_fact_node(facts, "In the folder", axis_web_breakable(where));
	ADD(card, facts);
	if (r->refused != NULL) {
		ADD(card, axis_web_auth_notice(TRUE, r->refused));
	} else if (r->same) {
		ADD(card, axis_web_auth_notice(FALSE, "Its name is already the one an import would give it: there is nothing "
			"to rename."));
	} else {
		ADD(card, names_list(r, FALSE));
	}
	ADD(content, card);
	if (!r->ready) {
		ADD(content, axis_web_browser_link(back, "Back to the links page"));
		response = axis_web_page_respond(request, "Rename the file", HTMX_NODE(content));
		if (changed != NULL)
			htmx_response_set_status(response, 409);
		return response;
	}
	card = axis_web_storage_card("What stays, and what else happens");
	{
		HtmxUl *list = htmx_ul_new();

		htmx_element_add_class(HTMX_ELEMENT(list), "release-reasons");
		ADD(list, bullet("Only the names change: the file and its subtitles stay in this folder, on this disk, and "
			"the file stays linked as it is. Nothing is copied or deleted."));
		ADD(list, bullet("The new name is the one an import gives a file of this title now (Settings, Imports, File "
			"naming), from what it is linked to, the quality and release its link records, and what the analysis "
			"read of it."));
		ADD(list, bullet("A name that is taken in this folder is never replaced: then nothing more is renamed, and "
			"what was renamed is said."));
		ADD(list, bullet("The media servers are asked to look at the title's folder again."));
		ADD(card, list);
	}
	{
		g_autofree gchar *owner = g_strdup_printf("%" G_GINT64_FORMAT, r->owner_id);
		g_autofree gchar *file = g_strdup_printf("%" G_GINT64_FORMAT, r->file_id);
		HtmxNode *form = axis_web_auth_post_form(request, "/imports/rename");
		HtmxDiv *actions = htmx_div_new();

		htmx_element_add_class(HTMX_ELEMENT(form), "form");
		ADD(form, axis_web_auth_hidden("module", r->module));
		ADD(form, axis_web_auth_hidden("owner", owner));
		ADD(form, axis_web_auth_hidden("file", file));
		ADD(form, axis_web_auth_hidden("confirm", "yes"));
		ADD(form, axis_web_auth_hidden("digest", r->digest));
		htmx_element_add_class(HTMX_ELEMENT(actions), "actions");
		ADD(actions, axis_web_auth_button(r->names->len > 1 ? "Rename the file and its subtitles" : "Rename the file",
			"button-primary"));
		ADD(form, actions);
		ADD(card, form);
	}
	ADD(content, card);
	ADD(content, axis_web_browser_link(back, "Back to the links page, without renaming"));
	response = axis_web_page_respond(request, "Rename the file", HTMX_NODE(content));
	if (changed != NULL)
		htmx_response_set_status(response, 409);
	return response;
}

static HtmxResponse *
rename_done(
	AxisWebImports *self,
	HtmxRequest    *request,
	gpointer        data
){
	RenameWork *work = data;
	const AxisImportRename *r = work->rename;
	g_autoptr(HtmxDiv) content = NULL;
	g_autofree gchar *back = NULL;
	HtmxHeading *title;
	HtmxNode *card;

	if (work->error != NULL) {
		if (work->error->domain == AXIS_IMPORT_ERROR && work->error->code == AXIS_IMPORT_ERROR_NOT_FOUND)
			return axis_web_error_respond(request, 404, "Not found", work->error->message);
		return axis_web_internal_error(request, work->error);
	}
	if (r == NULL)
		return axis_web_error_respond(request, 500, "Not renamed", "Axis has no reason to give. Open the links page to "
			"see what is so now.");
	if (!work->post)
		return rename_page(request, work, NULL);
	if (work->outcome == AXIS_IMPORT_RENAME_CHANGED)
		return rename_page(request, work, "What the page showed is not so any more (the file, its link, its folder or "
			"the naming changed): nothing was renamed. Here it is as it stands now.");
	if (work->outcome == AXIS_IMPORT_RENAME_REFUSED) {
		HtmxResponse *response = rename_page(request, work, "Nothing was renamed.");

		return response;
	}
	axis_web_storage_audit(request, "file %" G_GINT64_FORMAT " renamed to match its link (%s)", r->file_id,
		work->outcome == AXIS_IMPORT_RENAME_DONE ? "done" : work->outcome == AXIS_IMPORT_RENAME_STOPPED ? "stopped" :
		"unrecorded");
	content = htmx_div_new();
	back = links_href(r->module, r->owner_id);
	title = htmx_h1_new();
	htmx_node_set_text_content(HTMX_NODE(title), work->outcome == AXIS_IMPORT_RENAME_DONE ? "Renamed" :
		"Renamed in part, or not recorded yet");
	ADD(content, title);
	card = axis_web_storage_card("What was done");
	htmx_element_set_id(HTMX_ELEMENT(card), "rename-done");
	if (work->outcome == AXIS_IMPORT_RENAME_UNRECORDED && r->refused != NULL)
		ADD(card, axis_web_auth_notice(TRUE, r->refused));
	ADD(card, names_list(r, TRUE));
	ADD(content, card);
	ADD(content, axis_web_browser_link(back, "Back to the links page"));
	return axis_web_page_respond(request, "Renamed", HTMX_NODE(content));
}

static HtmxResponse *
handle_rename(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	gboolean post = htmx_request_get_method(request) == HTMX_METHOD_POST;
	const gchar *module = post ? htmx_request_get_form_value(request, "module") :
		htmx_request_get_query_param(request, "module");
	const gchar *owner = post ? htmx_request_get_form_value(request, "owner") :
		htmx_request_get_query_param(request, "owner");
	const gchar *file = post ? htmx_request_get_form_value(request, "file") :
		htmx_request_get_query_param(request, "file");
	RenameWork *work;
	gint64 owner_id = 0;
	gint64 file_id = 0;

	if ((g_strcmp0(module, "movies") != 0 && g_strcmp0(module, "tv") != 0) || !number_of(owner, 1, &owner_id) ||
	    !number_of(file, 1, &file_id))
		return axis_web_error_respond(request, 404, "Not found", "There is no such file to rename.");
	if (post) {
		const gchar *digest = htmx_request_get_form_value(request, "digest");

		if (!axis_web_storage_form_yes(request, "confirm") || digest == NULL || strlen(digest) != 32)
			return axis_web_error_respond(request, 400, "Not confirmed", "Open the confirmation from the links page and "
				"confirm there.");
	}
	work = g_new0(RenameWork, 1);
	work->module = g_strdup(module);
	work->owner_id = owner_id;
	work->file_id = file_id;
	work->post = post;
	if (post) {
		work->digest = g_strdup(htmx_request_get_form_value(request, "digest"));
		work->user = g_strdup(axis_web_request_get_username(request));
	}
	return axis_web_imports_dispatch(user_data, request, rename_run, rename_done, work, rename_work_free);
}

/* ── Putting a removed duplicate back ───────────────────────────── */

typedef struct
{
	gint64                    row;
	gboolean                  post;
	gchar                    *digest;
	gchar                    *user;
	AxisImportRestore        *restore;
	AxisImportRestoreOutcome  outcome;
	GError                   *error;
} RestoreWork;

static void
restore_work_free(gpointer data)
{
	RestoreWork *work = data;

	g_free(work->digest);
	g_free(work->user);
	axis_import_restore_free(work->restore);
	g_clear_error(&work->error);
	g_free(work);
}

static void
restore_run(
	AxisWebImports *self,
	gpointer        data
){
	RestoreWork *work = data;

	if (work->post)
		axis_import_restore(self->import, work->row, work->digest, work->user, &work->outcome, &work->restore,
			&work->error);
	else
		axis_import_restore_preview(self->import, work->row, &work->restore, &work->error);
}

static HtmxNode *
restore_facts(const AxisImportRestore *r)
{
	g_autofree gchar *now = axis_library_name_display(r->recycle_path != NULL ? r->recycle_path : "");
	g_autofree gchar *back = axis_library_name_display(r->original_path);
	g_autofree gchar *on = g_strdup_printf("%s, on %s", now, r->volume_name != NULL ? r->volume_name : "its disk");
	g_autofree gchar *size = axis_size_format((guint64)MAX(r->size, 0));
	g_autofree gchar *due = r->remove_after_us > 0 ? axis_web_format_time(r->remove_after_us, "") : NULL;
	HtmxNode *facts = axis_web_browser_facts_new();

	axis_web_browser_fact_node(facts, "Was a file of", axis_web_breakable(r->label != NULL ? r->label : ""));
	axis_web_browser_fact_node(facts, "Now", axis_web_breakable(on));
	axis_web_browser_fact_node(facts, "Goes back to", axis_web_breakable(back));
	axis_web_browser_fact(facts, "Size", size);
	if (due != NULL)
		axis_web_browser_fact(facts, "Deleted from the recycle folder", due);
	axis_web_browser_fact_node(facts, "Linked to", axis_web_breakable(r->link_label != NULL ? r->link_label :
		"Nothing: it goes back unlinked"));
	return facts;
}

static HtmxResponse *
restore_page(
	HtmxRequest        *request,
	const RestoreWork  *work,
	const gchar        *changed
){
	const AxisImportRestore *r = work->restore;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	HtmxHeading *title = htmx_h1_new();
	HtmxResponse *response;
	HtmxNode *card;

	htmx_node_set_text_content(HTMX_NODE(title), "Put this file back?");
	ADD(content, title);
	if (changed != NULL)
		ADD(content, axis_web_auth_notice(TRUE, changed));
	card = axis_web_storage_card("What would be put back");
	htmx_element_set_id(HTMX_ELEMENT(card), "restore-file");
	ADD(card, restore_facts(r));
	if (r->refused != NULL) {
		ADD(card, axis_web_auth_notice(TRUE, r->refused));
		ADD(content, card);
		ADD(content, axis_web_browser_link("/duplicates/recycled", "Back to Recycled duplicates"));
		response = axis_web_page_respond(request, "Put this file back?", HTMX_NODE(content));
		if (changed != NULL)
			htmx_response_set_status(response, 409);
		return response;
	}
	ADD(content, card);
	card = axis_web_storage_card("What happens");
	{
		HtmxUl *list = htmx_ul_new();
		g_autofree gchar *link = r->link_label != NULL ?
			g_strdup_printf("It is linked to %s again, %s. %s then holds this file and the one it kept, and the "
				"Duplicates page lists them again.", r->link_label,
				r->link_standing != NULL ? r->link_standing : "as an ordinary link, not kept by hand", r->link_label) :
			g_strdup(r->unlinked_why != NULL ? r->unlinked_why : "It goes back unlinked.");

		htmx_element_add_class(HTMX_ELEMENT(list), "release-reasons");
		ADD(list, bullet("It is moved back to its place on its own disk, by one rename: nothing is copied, and no "
			"file is replaced."));
		ADD(list, bullet(link));
		ADD(list, bullet("Its subtitles stayed where they were when it was removed, so they are beside it again."));
		ADD(list, bullet("The media servers are asked to look at the title's folder again."));
		ADD(card, list);
	}
	{
		g_autofree gchar *row = g_strdup_printf("%" G_GINT64_FORMAT, r->row);
		HtmxNode *form = axis_web_auth_post_form(request, "/duplicates/recycled/restore");
		HtmxDiv *actions = htmx_div_new();

		htmx_element_add_class(HTMX_ELEMENT(form), "form");
		ADD(form, axis_web_auth_hidden("row", row));
		ADD(form, axis_web_auth_hidden("confirm", "yes"));
		ADD(form, axis_web_auth_hidden("digest", r->digest));
		htmx_element_add_class(HTMX_ELEMENT(actions), "actions");
		ADD(actions, axis_web_auth_button("Put it back", "button-primary"));
		ADD(form, actions);
		ADD(card, form);
	}
	ADD(content, card);
	ADD(content, axis_web_browser_link("/duplicates/recycled", "Back to Recycled duplicates, without moving it"));
	response = axis_web_page_respond(request, "Put this file back?", HTMX_NODE(content));
	if (changed != NULL)
		htmx_response_set_status(response, 409);
	return response;
}

static HtmxResponse *
restore_done(
	AxisWebImports *self,
	HtmxRequest    *request,
	gpointer        data
){
	RestoreWork *work = data;
	const AxisImportRestore *r = work->restore;
	g_autoptr(HtmxDiv) content = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *back = NULL;
	HtmxHeading *title;
	HtmxNode *card;

	if (work->error != NULL) {
		if (work->error->domain == AXIS_IMPORT_ERROR && work->error->code == AXIS_IMPORT_ERROR_NOT_FOUND)
			return axis_web_error_respond(request, 404, "Not found", work->error->message);
		return axis_web_internal_error(request, work->error);
	}
	if (r == NULL)
		return axis_web_error_respond(request, 500, "Not put back", "Axis has no reason to give. Open Recycled "
			"duplicates to see what is so now.");
	if (!work->post)
		return restore_page(request, work, NULL);
	if (work->outcome == AXIS_IMPORT_RESTORE_CHANGED)
		return restore_page(request, work, "What the page showed is not so any more: nothing was moved. Here it is as "
			"it stands now.");
	if (work->outcome == AXIS_IMPORT_RESTORE_REFUSED)
		return restore_page(request, work, "Nothing was moved.");
	axis_web_storage_audit(request, "removed duplicate %" G_GINT64_FORMAT " put back (%s)", r->row,
		work->outcome == AXIS_IMPORT_RESTORE_DONE ? "done" : "unrecorded");
	content = htmx_div_new();
	title = htmx_h1_new();
	htmx_node_set_text_content(HTMX_NODE(title), "Put back");
	ADD(content, title);
	card = axis_web_storage_card("What was done");
	htmx_element_set_id(HTMX_ELEMENT(card), "restore-done");
	{
		g_autofree gchar *place = axis_library_name_display(r->original_path);

		text = work->outcome == AXIS_IMPORT_RESTORE_UNRECORDED ?
			g_strdup_printf("%s is at its place again. %s", place, r->refused != NULL ? r->refused : "") :
			r->link_label != NULL ?
			g_strdup_printf("%s is at its place again, linked to %s, %s.", place, r->link_label,
				r->link_standing != NULL ? r->link_standing : "as an ordinary link, not kept by hand") :
			g_strdup_printf("%s is at its place again, unlinked. %s", place, r->unlinked_why != NULL ?
				r->unlinked_why : "");
	}
	ADD(card, axis_web_auth_notice(work->outcome != AXIS_IMPORT_RESTORE_DONE, text));
	ADD(content, card);
	ADD(content, axis_web_browser_link("/duplicates/recycled", "Back to Recycled duplicates"));
	back = g_strdup("/duplicates");
	ADD(content, axis_web_browser_link(back, "Duplicates"));
	return axis_web_page_respond(request, "Put back", HTMX_NODE(content));
}

static HtmxResponse *
handle_restore(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	gboolean post = htmx_request_get_method(request) == HTMX_METHOD_POST;
	const gchar *row = post ? htmx_request_get_form_value(request, "row") : htmx_request_get_query_param(request,
		"row");
	RestoreWork *work;
	gint64 id = 0;

	if (!number_of(row, 1, &id))
		return axis_web_error_respond(request, 404, "Not found", "There is no such removed duplicate.");
	if (post) {
		const gchar *digest = htmx_request_get_form_value(request, "digest");

		if (!axis_web_storage_form_yes(request, "confirm") || digest == NULL || strlen(digest) != 32)
			return axis_web_error_respond(request, 400, "Not confirmed", "Open the confirmation from Recycled "
				"duplicates and confirm there.");
	}
	work = g_new0(RestoreWork, 1);
	work->row = id;
	work->post = post;
	if (post) {
		work->digest = g_strdup(htmx_request_get_form_value(request, "digest"));
		work->user = g_strdup(axis_web_request_get_username(request));
	}
	return axis_web_imports_dispatch(user_data, request, restore_run, restore_done, work, restore_work_free);
}

void
axis_web_imports_register_byhand(
	AxisWebImports *self,
	AxisWeb        *web
){
	axis_web_route_full(web, HTMX_METHOD_GET, "/imports/rename", AXIS_WEB_ROUTE_ADMIN, handle_rename, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/imports/rename", AXIS_WEB_ROUTE_ADMIN, handle_rename, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/duplicates/recycled/restore", AXIS_WEB_ROUTE_ADMIN, handle_restore,
		self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/duplicates/recycled/restore", AXIS_WEB_ROUTE_ADMIN, handle_restore,
		self);
}
