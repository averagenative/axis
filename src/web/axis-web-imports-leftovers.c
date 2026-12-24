/*
 * axis-web-imports-leftovers.c - Downloads -> Leftovers: what is in each
 * download client's folder for Axis that no download and no import accounts
 * for, the deliberate deletion of one entry, and of the entries of a review
 * (the empty folders, or every leftover that can be deleted)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 *   GET  /downloads/leftovers              the list
 *   GET  /downloads/leftovers/delete       client, name, inode: one entry's
 *                                          confirmation
 *   POST /downloads/leftovers/delete       the same, confirm: delete it
 *   GET  /downloads/leftovers/delete-many  client, what (empty or all): the
 *                                          review of what would go; writes
 *                                          nothing
 *   POST /downloads/leftovers/delete-many  client, what, review, confirm:
 *                                          delete what was reviewed
 *
 * Administrators only (the routes are AXIS_WEB_ROUTE_ADMIN, and the forms
 * post with the session's CSRF field, which the shell checks with the
 * request's origin).  The list deletes nothing; a person opens an entry's
 * confirmation, ticks the box and posts, and the import module asks every
 * rule again (axis_import_leftover_delete()).  An entry that vanished between
 * the list and the deletion is said to be gone, on an ordinary page.  Names
 * from the disk are set as text.
 *
 * A deletion of many is bound to its review: the review's entries (each by
 * its name and inode, as one entry's confirmation is) are kept here, on the
 * main loop, under a random identifier that the review's form carries, for
 * the person who made it, for REVIEW_MINUTES, at most REVIEWS_KEPT of them.
 * The post must name a review that is kept, of that client, that action and
 * that person; it is used once.  Only its entries are deleted, each by the
 * import module's deletion of one entry, so an entry that appeared after the
 * review stays, and one that is in use or changed by then is left.  One run
 * works for at most RUN_SECONDS, off the main loop, with no transaction or
 * lock held between two entries, and one client has one run at a time; a
 * person reviews again to go on with what was not reached.
 */

#include "web/axis-web-imports-private.h"

#include <string.h>

#include "core/axis-size.h"
#include "web/axis-secret.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-storage-private.h"
#include "web/axis-web-table.h"
#include "web/axis-web-action-row.h"

#define ADD axis_web_storage_add

/* The names a review shows (the rest are counted). */
#define REVIEW_SHOWN    50
/* Reviews kept for a confirmation, and for how long. */
#define REVIEWS_KEPT    8
#define REVIEW_MINUTES  30
/* No entry of a run is begun after this many seconds: a run answers well
 * within the minute a proxy in front of Axis may wait. */
#define RUN_SECONDS     30

static const AxisWebColumn columns[] = {
	{ "Name", AXIS_WEB_COL_NAME },
	{ "Size", AXIS_WEB_COL_SIZE },
	{ "Changed", AXIS_WEB_COL_DATE },
	{ "Can be deleted", AXIS_WEB_COL_WIDE },
	{ "", AXIS_WEB_COL_ACTIONS },
	{ NULL, 0 }
};

/* ── The list ───────────────────────────────────────────────────── */

typedef struct
{
	GPtrArray *folders;
	GError    *error;
} ListWork;

static void
list_work_free(gpointer data)
{
	ListWork *work = data;

	g_clear_pointer(&work->folders, g_ptr_array_unref);
	g_clear_error(&work->error);
	g_free(work);
}

static void
list_run(
	AxisWebImports *self,
	gpointer        data
){
	ListWork *work = data;

	axis_import_leftovers(self->import, 0, TRUE, &work->folders, &work->error);
}

static HtmxNode *
text_cell(const gchar *text)
{
	return HTMX_NODE(htmx_td_new_with_text(text != NULL ? text : ""));
}

static HtmxNode *
entry_row(
	const AxisImportLeftoverFolder *folder,
	const AxisImportLeftover       *entry
){
	HtmxTr *row = htmx_tr_new();
	HtmxTd *name = htmx_td_new();
	HtmxTd *action = htmx_td_new();
	HtmxBdi *bdi = htmx_bdi_new();
	g_autofree gchar *size = axis_size_format(entry->size_bytes);
	g_autofree gchar *size_text = g_strdup_printf("%s%s", entry->size_partial ? "at least " : "", size);
	g_autofree gchar *changed = axis_web_format_time(entry->modified_us, "");

	ADD(bdi, axis_web_breakable(entry->name));
	ADD(name, bdi);
	if (entry->folder)
		ADD(name, axis_web_browser_badge("Folder", "badge-note"));
	ADD(row, name);
	ADD(row, text_cell(size_text));
	ADD(row, text_cell(changed));
	ADD(row, text_cell(entry->deletable ? "Yes" : entry->why));
	if (entry->deletable) {
		g_autofree gchar *escaped = g_uri_escape_string(entry->stored, NULL, FALSE);
		g_autofree gchar *href = g_strdup_printf("/downloads/leftovers/delete?client=%" G_GINT64_FORMAT "&name=%s"
			"&inode=%" G_GUINT64_FORMAT, folder->client_id, escaped, entry->inode);

		/* Its page confirms: drawn as what deletes. */
		HtmxNode *link = axis_web_action_link_new(AXIS_WEB_ACTION_DANGER, href, "Delete");
		g_autofree gchar *aria = g_strdup_printf("Delete %s", entry->name);

		htmx_element_set_attribute(HTMX_ELEMENT(link), "aria-label", aria);
		ADD(action, link);
	}
	ADD(row, action);
	return HTMX_NODE(row);
}

/* A button to the review of a deletion of many: a GET, which writes
 * nothing. */
static HtmxNode *
review_button(
	gint64       client_id,
	const gchar *what,
	const gchar *label
){
	HtmxForm *form = htmx_form_new();
	g_autofree gchar *client = g_strdup_printf("%" G_GINT64_FORMAT, client_id);

	htmx_element_set_attribute(HTMX_ELEMENT(form), "method", "get");
	htmx_element_set_attribute(HTMX_ELEMENT(form), "action", "/downloads/leftovers/delete-many");
	ADD(form, axis_web_auth_hidden("client", client));
	ADD(form, axis_web_auth_hidden("what", what));
	ADD(form, axis_web_auth_button(label, "button-danger"));
	return HTMX_NODE(form);
}

/* The ways to the reviews of a deletion of many, when anything can be
 * deleted: the empty folders, when there are any; every leftover that can
 * be deleted. */
static HtmxNode *
many_actions(const AxisImportLeftoverFolder *folder)
{
	g_autofree gchar *all_label = NULL;
	g_autofree gchar *size = NULL;
	HtmxDiv *actions;

	if (folder->n_deletable == 0)
		return NULL;
	actions = htmx_div_new();
	htmx_element_add_class(HTMX_ELEMENT(actions), "actions");
	htmx_element_add_class(HTMX_ELEMENT(actions), "leftover-actions");
	if (folder->n_empty > 0) {
		g_autofree gchar *label = g_strdup_printf("Delete the empty folders (%u)", folder->n_empty);

		ADD(actions, review_button(folder->client_id, "empty", label));
	}
	size = axis_size_format(folder->bytes_deletable);
	all_label = g_strdup_printf("Delete every leftover that can be deleted (%u, %s%s)", folder->n_deletable,
		folder->bytes_partial ? "at least " : "", size);
	ADD(actions, review_button(folder->client_id, "all", all_label));
	return HTMX_NODE(actions);
}

static HtmxNode *
folder_card(const AxisImportLeftoverFolder *folder)
{
	g_autofree gchar *card_title = g_strdup_printf("Leftovers at %s", folder->client_name);
	HtmxNode *card = axis_web_storage_card(card_title);
	HtmxNode *facts = axis_web_browser_facts_new();
	guint i;

	if (folder->folder != NULL)
		axis_web_browser_fact_node(facts, "Download folder for Axis", axis_web_breakable(folder->folder));
	if (folder->volume_name != NULL)
		axis_web_browser_fact(facts, "Disk", folder->volume_name);
	ADD(card, facts);
	if (folder->problem != NULL) {
		ADD(card, axis_web_storage_text("help", folder->problem));
		return card;
	}
	if (folder->caution != NULL)
		ADD(card, axis_web_storage_text("help", folder->caution));
	if (folder->n_total == 0 && folder->n_kept == 0) {
		ADD(card, axis_web_storage_text("help", "No leftovers: everything in this folder belongs to a download or an import."));
		return card;
	}
	{
		guint all = folder->n_total + folder->n_kept;
		g_autofree gchar *count = folder->more ?
			g_strdup_printf("More than %u files and folders in it belong to no download and no import; the first %u "
				"by name are shown.", (guint)AXIS_IMPORT_LEFTOVERS_COUNTED, folder->entries->len) :
			folder->n_total == 0 ?
			g_strdup("Nothing in it can be deleted now: what is listed is in use at the client, cannot be told apart "
				"from what it has, or is not Axis's to delete.") :
			all > folder->entries->len ?
			g_strdup_printf("%u files and folders in it belong to no download and no import; the first %u by name "
				"are shown.", folder->n_total, folder->entries->len) :
			g_strdup_printf("%u %s to no download and no import.", folder->n_total, folder->n_total == 1 ?
				"file or folder in it belongs" : "files and folders in it belong");

		ADD(card, axis_web_storage_text(NULL, count));
		if (folder->n_total > 0 && folder->n_kept > 0) {
			g_autofree gchar *kept = g_strdup_printf("%u more %s listed but cannot be deleted: %s in use at the "
				"download client, cannot be told apart from what it has, or %s not Axis's to delete.", folder->n_kept,
				folder->n_kept == 1 ? "file or folder is" : "files and folders are",
				folder->n_kept == 1 ? "it is" : "they are", folder->n_kept == 1 ? "is" : "are");

			ADD(card, axis_web_storage_text("help", kept));
		}
	}
	{
		HtmxNode *actions = many_actions(folder);

		if (actions != NULL)
			ADD(card, actions);
	}
	{
		HtmxNode *table = axis_web_table_new("leftovers", columns);
		HtmxTbody *body = htmx_tbody_new();

		for (i = 0; i < folder->entries->len; i++)
			ADD(body, entry_row(folder, g_ptr_array_index(folder->entries, i)));
		ADD(table, body);
		ADD(card, table);
	}
	return card;
}

static HtmxResponse *
list_done(
	AxisWebImports *self,
	HtmxRequest    *request,
	gpointer        data
){
	ListWork *work = data;
	g_autoptr(HtmxDiv) content = NULL;
	HtmxHeading *title;
	guint i;

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	content = htmx_div_new();
	title = htmx_h1_new();
	htmx_node_set_text_content(HTMX_NODE(title), "Leftovers in the download folders");
	ADD(content, title);
	ADD(content, axis_web_storage_text(NULL, "What is in each download client's folder for Axis that no download Axis "
		"follows and no import still open accounts for. An import moves what it takes into the library, so none of "
		"this was imported: a download given up on whose files its client kept, one that failed, what a rule left of a "
		"download's folder (the import's page says which rule), something a person put there. Nothing here is "
		"deleted unless you ask: one entry, or a client's empty folders or every leftover that can be deleted, after "
		"a page that shows what would go; a cleanup job of your own that deletes old things in these folders by age "
		"is safe too, as Axis expects that."));
	if (work->folders->len == 0) {
		HtmxP *line = htmx_p_new();
		HtmxSpan *words = htmx_span_new();

		htmx_element_add_class(HTMX_ELEMENT(line), "help");
		htmx_node_set_text_content(HTMX_NODE(words), "No download client is set up yet. ");
		ADD(line, words);
		ADD(line, axis_web_browser_link("/downloads/clients", "Add a download client"));
		ADD(content, line);
	}
	for (i = 0; i < work->folders->len; i++)
		ADD(content, folder_card(g_ptr_array_index(work->folders, i)));
	ADD(content, axis_web_browser_link("/downloads", "Back to Downloads"));
	return axis_web_page_respond(request, "Leftovers in the download folders", HTMX_NODE(content));
}

static HtmxResponse *
handle_list(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	return axis_web_imports_dispatch(user_data, request, list_run, list_done, g_new0(ListWork, 1), list_work_free);
}

/* ── Deleting one ───────────────────────────────────────────────── */

typedef struct
{
	gboolean                   post;
	gint64                     client_id;
	gchar                     *stored;
	guint64                    inode;
	gchar                     *user;
	GPtrArray                 *folders;	/* the confirmation's: this client's */
	AxisImportLeftoverOutcome  outcome;
	gchar                     *text;
	GError                    *error;
} DeleteWork;

static void
delete_work_free(gpointer data)
{
	DeleteWork *work = data;

	g_free(work->stored);
	g_free(work->user);
	g_free(work->text);
	g_clear_pointer(&work->folders, g_ptr_array_unref);
	g_clear_error(&work->error);
	g_free(work);
}

static void
delete_run(
	AxisWebImports *self,
	gpointer        data
){
	DeleteWork *work = data;

	if (!work->post) {
		axis_import_leftovers(self->import, work->client_id, TRUE, &work->folders, &work->error);
		return;
	}
	axis_import_leftover_delete(self->import, work->client_id, work->stored, work->inode, &work->outcome, &work->text,
		&work->error);
}

/* The entry the confirmation is for, as the list sees it now. */
static const AxisImportLeftover *
find_entry(
	DeleteWork                       *work,
	const AxisImportLeftoverFolder  **folder_out
){
	guint i;
	guint k;

	*folder_out = NULL;
	for (i = 0; work->folders != NULL && i < work->folders->len; i++) {
		const AxisImportLeftoverFolder *folder = g_ptr_array_index(work->folders, i);

		if (folder->client_id != work->client_id)
			continue;
		*folder_out = folder;
		for (k = 0; k < folder->entries->len; k++) {
			const AxisImportLeftover *entry = g_ptr_array_index(folder->entries, k);

			if (g_strcmp0(entry->stored, work->stored) == 0)
				return entry;
		}
	}
	return NULL;
}

static HtmxResponse *
result_page(
	HtmxRequest *request,
	gboolean     is_error,
	const gchar *text
){
	g_autoptr(HtmxDiv) content = htmx_div_new();
	HtmxHeading *title = htmx_h1_new();

	htmx_node_set_text_content(HTMX_NODE(title), "Delete a leftover");
	ADD(content, title);
	ADD(content, axis_web_auth_notice(is_error, text));
	ADD(content, axis_web_browser_link("/downloads/leftovers", "Back to Leftovers in the download folders"));
	return axis_web_page_respond(request, "Delete a leftover", HTMX_NODE(content));
}

static HtmxResponse *
confirm_page(
	HtmxRequest *request,
	DeleteWork  *work
){
	const AxisImportLeftoverFolder *folder = NULL;
	const AxisImportLeftover *entry = find_entry(work, &folder);
	g_autoptr(HtmxDiv) content = NULL;
	g_autofree gchar *client = NULL;
	g_autofree gchar *inode = NULL;
	g_autofree gchar *size = NULL;
	g_autofree gchar *confirm = NULL;
	HtmxHeading *title;
	HtmxNode *card;
	HtmxNode *facts;
	HtmxNode *form;
	HtmxDiv *actions;
	g_autofree gchar *card_title = NULL;

	/* Gone since the list was made: said so, not an error. */
	if (folder == NULL || entry == NULL || entry->inode != work->inode)
		return result_page(request, FALSE, folder != NULL && folder->problem != NULL ? folder->problem :
			"That entry is not in the client's folder for Axis any more as it was listed (it was already gone, or "
			"something else has its name now): nothing was deleted. Look at the list again.");
	if (!entry->deletable)
		return result_page(request, TRUE, entry->why != NULL ? entry->why : "Axis's rules do not let it be deleted.");
	content = htmx_div_new();
	title = htmx_h1_new();
	htmx_node_set_text_content(HTMX_NODE(title), "Delete a leftover");
	ADD(content, title);
	card_title = g_strdup_printf("Leftover at %s", folder->client_name);
	card = axis_web_storage_card(card_title);
	facts = axis_web_browser_facts_new();
	axis_web_browser_fact_node(facts, "Name", axis_web_breakable(entry->name));
	axis_web_browser_fact(facts, "What", entry->folder ? "A folder, with everything in it" : "A file");
	size = axis_size_format(entry->size_bytes);
	axis_web_browser_fact(facts, "Size", size);
	if (folder->folder != NULL)
		axis_web_browser_fact_node(facts, "In folder", axis_web_breakable(folder->folder));
	ADD(card, facts);
	ADD(card, axis_web_storage_text(NULL, "No download Axis follows and no import still open accounts for it, so it "
		"was not imported. Deleting it cannot be undone. Only this entry goes, through the same strict removal Axis uses "
		"for a download's folder: no symbolic link is followed, no other filesystem is entered, and a file that has "
		"another name (in the library) keeps it."));
	form = axis_web_auth_post_form(request, "/downloads/leftovers/delete");
	htmx_element_add_class(HTMX_ELEMENT(form), "form");
	client = g_strdup_printf("%" G_GINT64_FORMAT, work->client_id);
	inode = g_strdup_printf("%" G_GUINT64_FORMAT, entry->inode);
	ADD(form, axis_web_auth_hidden("client", client));
	ADD(form, axis_web_auth_hidden("name", entry->stored));
	ADD(form, axis_web_auth_hidden("inode", inode));
	confirm = g_strdup_printf("Delete %s for good", entry->name);
	ADD(form, axis_web_storage_checkbox("leftover-confirm", confirm, "confirm", TRUE));
	actions = htmx_div_new();
	htmx_element_add_class(HTMX_ELEMENT(actions), "actions");
	ADD(actions, axis_web_auth_button("Delete this leftover", "button-danger"));
	ADD(form, actions);
	ADD(card, form);
	ADD(content, card);
	ADD(content, axis_web_browser_link("/downloads/leftovers", "Back to Leftovers in the download folders"));
	return axis_web_page_respond(request, "Delete a leftover", HTMX_NODE(content));
}

static HtmxResponse *
delete_done(
	AxisWebImports *self,
	HtmxRequest    *request,
	gpointer        data
){
	DeleteWork *work = data;

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (!work->post)
		return confirm_page(request, work);
	axis_web_storage_audit(request, "leftover of download client %" G_GINT64_FORMAT ": %s", work->client_id,
		work->text != NULL ? work->text : "");
	return result_page(request, work->outcome == AXIS_IMPORT_LEFTOVER_REFUSED ||
		work->outcome == AXIS_IMPORT_LEFTOVER_CHANGED, work->text != NULL ? work->text : "Nothing was done.");
}

static HtmxResponse *
handle_delete(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	gboolean post = htmx_request_get_method(request) == HTMX_METHOD_POST;
	const gchar *client = post ? htmx_request_get_form_value(request, "client") :
		htmx_request_get_query_param(request, "client");
	const gchar *name = post ? htmx_request_get_form_value(request, "name") :
		htmx_request_get_query_param(request, "name");
	const gchar *inode = post ? htmx_request_get_form_value(request, "inode") :
		htmx_request_get_query_param(request, "inode");
	DeleteWork *work;
	guint64 client_id = 0;
	guint64 ino = 0;

	if (client == NULL || name == NULL || inode == NULL || name[0] == '\0' || strlen(name) > 4096 ||
	    !g_ascii_string_to_unsigned(client, 10, 1, G_MAXINT64, &client_id, NULL) ||
	    !g_ascii_string_to_unsigned(inode, 10, 1, G_MAXUINT64, &ino, NULL))
		return axis_web_error_respond(request, 400, "Bad request", "That is not an entry of a client's folder.");
	if (post && !axis_web_storage_form_yes(request, "confirm"))
		return axis_web_error_respond(request, 400, "Not confirmed", "Tick the box to delete it.");
	work = g_new0(DeleteWork, 1);
	work->post = post;
	work->client_id = (gint64)client_id;
	work->stored = g_strdup(name);
	work->inode = ino;
	work->user = g_strdup(axis_web_request_get_username(request));
	return axis_web_imports_dispatch(user_data, request, delete_run, delete_done, work, delete_work_free);
}

/* ── Deleting many: the review ──────────────────────────────────── */

/* A review a person may still confirm: what it holds, for whom. */
typedef struct
{
	gchar                    *id;	/* the form's "review": 32 lower-case hex digits */
	gchar                    *user;
	gint64                    made_us;	/* monotonic */
	gboolean                  empty_only;
	AxisImportLeftoverFolder *folder;	/* its client, its folder, and its entries */
} Review;

static void
review_free(gpointer data)
{
	Review *review = data;

	g_free(review->id);
	g_free(review->user);
	axis_import_leftover_folder_free(review->folder);
	g_free(review);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC(Review, review_free)

/* The reviews kept, without those whose time is up. */
static GPtrArray *
reviews_now(AxisWebImports *self)
{
	gint64 now = g_get_monotonic_time();
	guint i;

	if (self->leftover_reviews == NULL)
		self->leftover_reviews = g_ptr_array_new_with_free_func(review_free);
	for (i = self->leftover_reviews->len; i > 0; i--) {
		const Review *review = g_ptr_array_index(self->leftover_reviews, i - 1);

		if (now - review->made_us > (gint64)REVIEW_MINUTES * 60 * G_USEC_PER_SEC)
			g_ptr_array_remove_index(self->leftover_reviews, i - 1);
	}
	return self->leftover_reviews;
}

/* Kept for a confirmation: its identifier, the form's. */
static const gchar *
review_keep(
	AxisWebImports           *self,
	const gchar              *user,
	gboolean                  empty_only,
	AxisImportLeftoverFolder *folder
){
	GPtrArray *kept = reviews_now(self);
	Review *review = g_new0(Review, 1);

	while (kept->len >= REVIEWS_KEPT)
		g_ptr_array_remove_index(kept, 0);
	review->id = axis_random_setup_token();
	review->user = g_strdup(user != NULL ? user : "");
	review->made_us = g_get_monotonic_time();
	review->empty_only = empty_only;
	review->folder = folder;
	g_ptr_array_add(kept, review);
	return review->id;
}

typedef struct
{
	AxisWebImports            *owner;
	gboolean                   post;
	gint64                     client_id;
	gboolean                   empty_only;
	gchar                     *user;
	AxisImportLeftoverFolder  *folder;	/* the review's; the post's, what was reviewed */
	gboolean                   running;	/* the post holds its client's mark */
	gint64                     deadline_us;
	GCancellable              *cancellable;
	AxisImportLeftoversReport  report;
	GPtrArray                 *after;	/* the post's: the client's folder counted again */
	GError                    *error;
} ManyWork;

static void
many_work_free(gpointer data)
{
	ManyWork *work = data;

	if (work->running)
		g_hash_table_remove(work->owner->leftover_runs, &work->client_id);
	g_free(work->user);
	axis_import_leftover_folder_free(work->folder);
	g_clear_object(&work->cancellable);
	axis_import_leftovers_report_clear(&work->report);
	g_clear_pointer(&work->after, g_ptr_array_unref);
	g_clear_error(&work->error);
	g_free(work);
}

static void
many_run(
	AxisWebImports *self,
	gpointer        data
){
	ManyWork *work = data;
	g_autoptr(GError) local = NULL;

	if (!work->post) {
		axis_import_leftovers_review(self->import, work->client_id, work->empty_only, &work->folder, &work->error);
		return;
	}
	/* The time a run may take starts now, not when it was queued. */
	work->deadline_us = g_get_monotonic_time() + (gint64)RUN_SECONDS * G_USEC_PER_SEC;
	axis_import_leftovers_delete_reviewed(self->import, work->folder, work->empty_only, work->deadline_us,
		work->cancellable, &work->report);
	/* Stopping: no more asking of clients and the database. */
	if (g_cancellable_is_cancelled(work->cancellable))
		return;
	/* What is left now, and the count the Downloads page and the dashboard
	 * show, made exact again. */
	if (!axis_import_leftovers(self->import, work->client_id, FALSE, &work->after, &local))
		g_clear_pointer(&work->after, g_ptr_array_unref);
}

static const gchar *
many_title(gboolean empty_only)
{
	return empty_only ? "Delete the empty folders" : "Delete every leftover that can be deleted";
}

static const gchar *
many_what(gboolean empty_only)
{
	return empty_only ? "empty" : "all";
}

/* A page with one notice and the way back. */
static HtmxResponse *
many_notice(
	HtmxRequest *request,
	guint        status,
	gint64       client_id,
	gboolean     empty_only,
	gboolean     is_error,
	const gchar *text,
	gboolean     again
){
	g_autoptr(HtmxDiv) content = htmx_div_new();
	HtmxHeading *title = htmx_h1_new();
	HtmxResponse *response;

	htmx_node_set_text_content(HTMX_NODE(title), many_title(empty_only));
	ADD(content, title);
	ADD(content, axis_web_auth_notice(is_error, text));
	if (again) {
		g_autofree gchar *href = g_strdup_printf("/downloads/leftovers/delete-many?client=%" G_GINT64_FORMAT "&what=%s",
			client_id, many_what(empty_only));
		HtmxP *line = htmx_p_new();

		ADD(line, axis_web_browser_link(href, "Review it again"));
		ADD(content, line);
	}
	ADD(content, axis_web_browser_link("/downloads/leftovers", "Back to Leftovers in the download folders"));
	response = axis_web_page_respond(request, many_title(empty_only), HTMX_NODE(content));
	if (status != 200)
		htmx_response_set_status(response, status);
	return response;
}

static const AxisWebColumn review_columns[] = {
	{ "Name", AXIS_WEB_COL_NAME },
	{ "Size", AXIS_WEB_COL_SIZE },
	{ "Changed", AXIS_WEB_COL_DATE },
	{ NULL, 0 }
};

static HtmxNode *
review_row(const AxisImportLeftover *entry)
{
	HtmxTr *row = htmx_tr_new();
	HtmxTd *name = htmx_td_new();
	HtmxBdi *bdi = htmx_bdi_new();
	g_autofree gchar *size = axis_size_format(entry->size_bytes);
	g_autofree gchar *size_text = g_strdup_printf("%s%s", entry->size_partial ? "at least " : "", size);
	g_autofree gchar *changed = axis_web_format_time(entry->modified_us, "");

	ADD(bdi, axis_web_breakable(entry->name));
	ADD(name, bdi);
	if (entry->folder)
		ADD(name, axis_web_browser_badge(entry->empty ? "Empty folder" : "Folder", "badge-note"));
	ADD(row, name);
	ADD(row, text_cell(entry->size_partial && entry->size_bytes == 0 ? "not added up" : size_text));
	ADD(row, text_cell(changed));
	return HTMX_NODE(row);
}

static HtmxResponse *
review_page(
	AxisWebImports *self,
	HtmxRequest    *request,
	ManyWork       *work
){
	AxisImportLeftoverFolder *folder = work->folder;
	g_autoptr(HtmxDiv) content = NULL;
	g_autofree gchar *card_title = NULL;
	g_autofree gchar *client = NULL;
	g_autofree gchar *count = NULL;
	g_autofree gchar *size = NULL;
	g_autofree gchar *size_text = NULL;
	g_autofree gchar *confirm = NULL;
	const gchar *id;
	HtmxHeading *title;
	HtmxNode *card;
	HtmxNode *facts;
	HtmxNode *form;
	HtmxDiv *actions;
	guint64 bytes = 0;
	gboolean partial = FALSE;
	guint n;
	guint i;

	if (folder == NULL)
		return axis_web_error_respond(request, 404, "Not found", "There is no such download client.");
	if (folder->problem != NULL) {
		g_autofree gchar *text = g_strdup_printf("Nothing at %s can be deleted now. %s", folder->client_name,
			folder->problem);

		return many_notice(request, 200, work->client_id, work->empty_only, TRUE, text, FALSE);
	}
	n = folder->entries->len;
	if (n == 0) {
		g_autofree gchar *text = folder->caution != NULL ?
			g_strdup_printf("Nothing at %s can be deleted now. %s", folder->client_name, folder->caution) :
			folder->write_problem != NULL ?
			g_strdup_printf("Nothing at %s can be deleted now: %s", folder->client_name, folder->write_problem) :
			work->empty_only ?
			g_strdup_printf("%s has no empty folder that can be deleted now.", folder->client_name) :
			g_strdup_printf("%s has nothing that can be deleted now.", folder->client_name);

		return many_notice(request, 200, work->client_id, work->empty_only, FALSE, text, FALSE);
	}
	for (i = 0; i < n; i++) {
		const AxisImportLeftover *entry = g_ptr_array_index(folder->entries, i);

		bytes += entry->size_bytes;
		if (entry->size_partial)
			partial = TRUE;
	}
	content = htmx_div_new();
	title = htmx_h1_new();
	htmx_node_set_text_content(HTMX_NODE(title), many_title(work->empty_only));
	ADD(content, title);
	card_title = g_strdup_printf("Leftovers at %s", folder->client_name);
	card = axis_web_storage_card(card_title);
	facts = axis_web_browser_facts_new();
	if (folder->folder != NULL)
		axis_web_browser_fact_node(facts, "Download folder for Axis", axis_web_breakable(folder->folder));
	if (folder->volume_name != NULL)
		axis_web_browser_fact(facts, "Disk", folder->volume_name);
	count = g_strdup_printf("%u", n);
	axis_web_browser_fact(facts, work->empty_only ? "Empty folders" : "Files and folders", count);
	size = axis_size_format(bytes);
	size_text = g_strdup_printf("%s%s", partial ? "at least " : "", size);
	axis_web_browser_fact(facts, "Size", size_text);
	ADD(card, facts);
	ADD(card, axis_web_storage_text(NULL, work->empty_only ?
		"Each of these folders holds nothing at all. A folder that holds only empty folders is not empty, and is "
		"not here. Axis removes each folder alone and never anything in it, so a folder that gets a file before Axis "
		"comes to it stays." :
		"No download Axis follows and no import still open accounts for these, so none of them was imported. Each "
		"file is deleted, and each folder with everything in it, through the same strict removal as Delete on one "
		"entry: no symbolic link is followed, no other filesystem is entered, and a file that has another name (in "
		"the library) keeps it."));
	ADD(card, axis_web_storage_text(NULL, "Deleting them is for good and cannot be undone. As Axis comes to each "
		"one, it asks the client again what it has and checks every rule again, as Delete on one entry does: one "
		"that is in use by then, or changed, is left. Nothing that appears after this page was made is deleted."));
	{
		g_autofree gchar *budget = g_strdup_printf("Axis works on them for at most %d seconds at a time. When some "
			"are left for that reason, the page after says so: review again to go on with them.", RUN_SECONDS);

		ADD(card, axis_web_storage_text("help", budget));
	}
	if (folder->more) {
		g_autofree gchar *more = g_strdup_printf("This folder holds more than %u files and folders that belong to no "
			"download and no import: this review holds those of the first %u that Axis counted.",
			(guint)AXIS_IMPORT_LEFTOVERS_COUNTED, (guint)AXIS_IMPORT_LEFTOVERS_COUNTED);

		ADD(card, axis_web_storage_text("help", more));
	}
	{
		HtmxNode *table = axis_web_table_new("leftovers-review", review_columns);
		HtmxTbody *body = htmx_tbody_new();

		for (i = 0; i < n && i < REVIEW_SHOWN; i++)
			ADD(body, review_row(g_ptr_array_index(folder->entries, i)));
		ADD(table, body);
		ADD(card, table);
	}
	if (n > REVIEW_SHOWN) {
		g_autofree gchar *rest = g_strdup_printf("And %u more, by name after these.", n - REVIEW_SHOWN);

		ADD(card, axis_web_storage_text(NULL, rest));
	}
	/* Kept for the confirmation: its identifier goes with the form. */
	work->folder = NULL;
	id = review_keep(self, work->user, work->empty_only, folder);
	form = axis_web_auth_post_form(request, "/downloads/leftovers/delete-many");
	htmx_element_add_class(HTMX_ELEMENT(form), "form");
	client = g_strdup_printf("%" G_GINT64_FORMAT, work->client_id);
	ADD(form, axis_web_auth_hidden("client", client));
	ADD(form, axis_web_auth_hidden("what", many_what(work->empty_only)));
	ADD(form, axis_web_auth_hidden("review", id));
	confirm = work->empty_only ?
		(n == 1 ? g_strdup("Delete this empty folder for good") :
			g_strdup_printf("Delete these %u empty folders for good", n)) :
		(n == 1 ? g_strdup("Delete this leftover for good") :
			g_strdup_printf("Delete these %u leftovers for good", n));
	ADD(form, axis_web_storage_checkbox("leftovers-confirm", confirm, "confirm", TRUE));
	actions = htmx_div_new();
	htmx_element_add_class(HTMX_ELEMENT(actions), "actions");
	ADD(actions, axis_web_auth_button(work->empty_only ?
		(n == 1 ? "Delete this empty folder" : "Delete these empty folders") :
		(n == 1 ? "Delete this leftover" : "Delete these leftovers"), "button-danger"));
	ADD(form, actions);
	ADD(card, form);
	ADD(content, card);
	ADD(content, axis_web_browser_link("/downloads/leftovers", "Back to Leftovers in the download folders"));
	return axis_web_page_respond(request, many_title(work->empty_only), HTMX_NODE(content));
}

/* ── Deleting many: what happened ───────────────────────────────── */

/* A line "N is ..." or "N are ...": @one after the number 1, @many after any
 * other; under it, the words for the first, when given. */
static void
add_count(
	HtmxNode    *list,
	guint        n,
	const gchar *one,
	const gchar *many,
	const gchar *first
){
	g_autofree gchar *text = NULL;
	HtmxLi *item;
	HtmxP *line;

	if (n == 0)
		return;
	text = g_strdup_printf("%u %s", n, n == 1 ? one : many);
	item = htmx_li_new();
	htmx_node_set_text_content(HTMX_NODE(item), text);
	if (first != NULL) {
		g_autofree gchar *words = n == 1 ? g_strdup(first) : g_strdup_printf("The first: %s", first);

		/* A sentence of its own. */
		if (n == 1 && g_ascii_islower(words[0]))
			words[0] = g_ascii_toupper(words[0]);

		line = htmx_p_new();
		htmx_element_add_class(HTMX_ELEMENT(line), "help");
		htmx_node_set_text_content(HTMX_NODE(line), words);
		ADD(item, line);
	}
	ADD(list, item);
}

/* What is in the client's folder now, after the run. */
static gchar *
left_words(ManyWork *work)
{
	guint i;

	for (i = 0; work->after != NULL && i < work->after->len; i++) {
		const AxisImportLeftoverFolder *folder = g_ptr_array_index(work->after, i);

		if (folder->client_id != work->client_id)
			continue;
		if (folder->problem != NULL)
			return g_strdup_printf("Now: %s", folder->problem);
		if (folder->n_total == 0 && folder->n_kept == 0)
			return g_strdup_printf("Nothing is left at %s that belongs to no download and no import.",
				folder->client_name);
		if (folder->n_kept == 0)
			return g_strdup_printf("Left at %s: %s%u %s to no download and no import.", folder->client_name,
				folder->more ? "more than " : "", folder->n_total, folder->n_total == 1 ? "file or folder that belongs" :
				"files and folders that belong");
		if (folder->n_total == 0)
			return g_strdup_printf("Left at %s: %s%u %s to no download and no import, and none of them can be deleted "
				"now.", folder->client_name, folder->more ? "more than " : "", folder->n_kept,
				folder->n_kept == 1 ? "file or folder that belongs" : "files and folders that belong");
		return g_strdup_printf("Left at %s: %s%u %s to no download and no import, and %u more that cannot be deleted "
			"now.", folder->client_name, folder->more ? "more than " : "", folder->n_total,
			folder->n_total == 1 ? "file or folder that belongs" : "files and folders that belong", folder->n_kept);
	}
	return g_strdup("What is left could not be counted now: open the list again.");
}

static HtmxResponse *
done_page(
	HtmxRequest *request,
	ManyWork    *work
){
	const AxisImportLeftoversReport *report = &work->report;
	const AxisImportLeftoverFolder *folder = work->folder;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autofree gchar *card_title = g_strdup_printf("Leftovers at %s", folder->client_name);
	g_autofree gchar *headline = NULL;
	g_autofree gchar *left = left_words(work);
	HtmxHeading *title = htmx_h1_new();
	HtmxNode *card = axis_web_storage_card(card_title);
	HtmxNode *list = HTMX_NODE(htmx_ul_new());
	guint reviewed = folder->entries->len;
	gboolean any = FALSE;
	gboolean stopped_line;
	guint i;

	htmx_node_set_text_content(HTMX_NODE(title), many_title(work->empty_only));
	ADD(content, title);
	if (report->deleted > 0) {
		g_autofree gchar *size = axis_size_format(report->deleted_bytes);
		const gchar *least = report->deleted_partial ? "at least " : "";

		if (work->empty_only && report->deleted == reviewed)
			headline = reviewed == 1 ? g_strdup("The empty folder was deleted.") :
				g_strdup_printf("The %u empty folders were deleted.", reviewed);
		else if (work->empty_only)
			headline = g_strdup_printf("%u of the %u empty folders %s deleted.", report->deleted, reviewed,
				report->deleted == 1 ? "was" : "were");
		else if (report->deleted == reviewed)
			headline = reviewed == 1 ? g_strdup_printf("The file or folder reviewed was deleted, %s%s.", least, size) :
				g_strdup_printf("The %u files and folders reviewed were deleted, %s%s in all.", reviewed, least, size);
		else
			headline = g_strdup_printf("%u of the %u files and folders reviewed %s deleted, %s%s in all.",
				report->deleted, reviewed, report->deleted == 1 ? "was" : "were", least, size);
	} else if (report->stopped != NULL && report->stopped_why != AXIS_IMPORT_LEFTOVER_WHY_NONE) {
		headline = g_strdup_printf("Nothing was deleted: %s", report->stopped);
	} else {
		headline = g_strdup("Nothing was deleted.");
	}
	ADD(content, axis_web_auth_notice(report->deleted == 0 && report->gone < reviewed, headline));
	add_count(list, report->gone, "was already gone.", "were already gone.", NULL);
	add_count(list, report->skipped[AXIS_IMPORT_LEFTOVER_WHY_IN_USE],
		"is in use: a download Axis follows, or an import still open, is in it or around it now. It was left.",
		"are in use: a download Axis follows, or an import still open, is in them or around them now. They were "
		"left.", report->skipped_first[AXIS_IMPORT_LEFTOVER_WHY_IN_USE]);
	add_count(list, report->skipped[AXIS_IMPORT_LEFTOVER_WHY_CLIENT],
		"may be what the client has now (a name it gives a download it has not finished, or one that differs "
		"from a download's only by case). It was left.",
		"may be what the client has now (a name it gives a download it has not finished, or one that differs "
		"from a download's only by case). They were left.", report->skipped_first[AXIS_IMPORT_LEFTOVER_WHY_CLIENT]);
	add_count(list, report->skipped[AXIS_IMPORT_LEFTOVER_WHY_NOT_AXIS],
		"is not Axis's to delete (a symbolic link, another filesystem, a library root, or a folder too large or "
		"too deep). It was left.",
		"are not Axis's to delete (a symbolic link, another filesystem, a library root, or a folder too large or "
		"too deep). They were left.", report->skipped_first[AXIS_IMPORT_LEFTOVER_WHY_NOT_AXIS]);
	add_count(list, report->skipped[AXIS_IMPORT_LEFTOVER_WHY_NOT_EMPTY],
		"is not an empty folder now. It was left with what is in it.",
		"are not empty folders now. They were left with what is in them.",
		report->skipped_first[AXIS_IMPORT_LEFTOVER_WHY_NOT_EMPTY]);
	add_count(list, report->skipped[AXIS_IMPORT_LEFTOVER_WHY_CHANGED],
		"changed after the review. It was left.",
		"changed after the review. They were left.",
		report->skipped_first[AXIS_IMPORT_LEFTOVER_WHY_CHANGED]);
	add_count(list, report->skipped[AXIS_IMPORT_LEFTOVER_WHY_FAILED], "failed:", "failed:", NULL);
	if (report->skipped[AXIS_IMPORT_LEFTOVER_WHY_FAILED] > 0) {
		HtmxNode *failures = HTMX_NODE(htmx_ul_new());

		for (i = 0; report->failures != NULL && i < report->failures->len; i++) {
			HtmxLi *item = htmx_li_new();

			htmx_node_set_text_content(HTMX_NODE(item), g_ptr_array_index(report->failures, i));
			ADD(failures, item);
		}
		if (report->failures != NULL && report->skipped[AXIS_IMPORT_LEFTOVER_WHY_FAILED] > report->failures->len) {
			g_autofree gchar *rest = g_strdup_printf("And %u more.",
				report->skipped[AXIS_IMPORT_LEFTOVER_WHY_FAILED] - report->failures->len);
			HtmxLi *item = htmx_li_new();

			htmx_node_set_text_content(HTMX_NODE(item), rest);
			ADD(failures, item);
		}
		ADD(list, failures);
	}
	/* Why the rest was not reached (when the run stopped at the first, the
	 * notice says why). */
	stopped_line = report->not_reached > 0 && !(report->not_reached == reviewed &&
		report->stopped_why != AXIS_IMPORT_LEFTOVER_WHY_NONE);
	if (stopped_line) {
		g_autofree gchar *text = NULL;
		HtmxLi *item = htmx_li_new();

		if (report->stopped_why != AXIS_IMPORT_LEFTOVER_WHY_NONE)
			text = g_strdup_printf("Axis stopped before the other %u, and deleted none of them: %s", report->not_reached,
				report->stopped != NULL ? report->stopped : "");
		else if (report->out_of_time)
			text = g_strdup_printf("Axis stopped after about %d seconds, before the other %u. Review again to go on "
				"with them.", RUN_SECONDS, report->not_reached);
		else
			text = g_strdup_printf("Axis stopped before the other %u: %s", report->not_reached,
				report->stopped != NULL ? report->stopped : "");
		htmx_node_set_text_content(HTMX_NODE(item), text);
		ADD(list, item);
	}
	for (i = 0; i < AXIS_IMPORT_LEFTOVER_WHY_N; i++) {
		if (report->skipped[i] > 0)
			any = TRUE;
	}
	if (any || report->gone > 0 || stopped_line)
		ADD(card, list);
	else
		g_object_unref(list);
	ADD(card, axis_web_storage_text(NULL, left));
	ADD(content, card);
	ADD(content, axis_web_browser_link("/downloads/leftovers", "Back to Leftovers in the download folders"));
	return axis_web_page_respond(request, many_title(work->empty_only), HTMX_NODE(content));
}

static HtmxResponse *
many_done(
	AxisWebImports *self,
	HtmxRequest    *request,
	gpointer        data
){
	ManyWork *work = data;
	const AxisImportLeftoversReport *report = &work->report;

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (!work->post)
		return review_page(self, request, work);
	/* One line for the action, with its counts; the daemon's log has a line
	 * for each entry deleted. */
	axis_web_storage_audit(request, "leftovers of download client %" G_GINT64_FORMAT " (%s): %u reviewed, %u deleted, "
		"%u already gone, %u in use, %u the client's, %u not Axis's, %u not empty, %u changed, %u failed, %u not "
		"reached%s%s", work->client_id, many_title(work->empty_only), work->folder->entries->len, report->deleted,
		report->gone, report->skipped[AXIS_IMPORT_LEFTOVER_WHY_IN_USE], report->skipped[AXIS_IMPORT_LEFTOVER_WHY_CLIENT],
		report->skipped[AXIS_IMPORT_LEFTOVER_WHY_NOT_AXIS], report->skipped[AXIS_IMPORT_LEFTOVER_WHY_NOT_EMPTY],
		report->skipped[AXIS_IMPORT_LEFTOVER_WHY_CHANGED], report->skipped[AXIS_IMPORT_LEFTOVER_WHY_FAILED],
		report->not_reached, report->stopped != NULL ? ": " : "", report->stopped != NULL ? report->stopped : "");
	return done_page(request, work);
}

/* ── Deleting many: the routes ──────────────────────────────────── */

static gboolean
review_id_valid(const gchar *id)
{
	guint i;

	if (id == NULL || strlen(id) != 32)
		return FALSE;
	for (i = 0; i < 32; i++) {
		if (!g_ascii_isxdigit(id[i]) || g_ascii_isupper(id[i]))
			return FALSE;
	}
	return TRUE;
}

static HtmxResponse *
handle_many(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	AxisWebImports *self = user_data;
	gboolean post = htmx_request_get_method(request) == HTMX_METHOD_POST;
	const gchar *client = post ? htmx_request_get_form_value(request, "client") :
		htmx_request_get_query_param(request, "client");
	const gchar *what = post ? htmx_request_get_form_value(request, "what") :
		htmx_request_get_query_param(request, "what");
	const gchar *user = axis_web_request_get_username(request);
	g_autoptr(Review) review = NULL;
	const gchar *id = NULL;
	ManyWork *work;
	GPtrArray *kept;
	guint64 client_id = 0;
	gboolean empty_only;
	guint i;

	if (client == NULL || what == NULL || !g_ascii_string_to_unsigned(client, 10, 1, G_MAXINT64, &client_id, NULL) ||
	    (strcmp(what, "empty") != 0 && strcmp(what, "all") != 0))
		return axis_web_error_respond(request, 400, "Bad request", "That is not a client's leftovers.");
	empty_only = strcmp(what, "empty") == 0;
	work = g_new0(ManyWork, 1);
	work->owner = self;
	work->post = post;
	work->client_id = (gint64)client_id;
	work->empty_only = empty_only;
	work->user = g_strdup(user);
	if (!post)
		return axis_web_imports_dispatch(self, request, many_run, many_done, work, many_work_free);

	/* The post: confirmed, and naming a review kept for this person, of this
	 * client and this action. */
	id = htmx_request_get_form_value(request, "review");
	if (!review_id_valid(id)) {
		many_work_free(work);
		return axis_web_error_respond(request, 400, "Bad request", "That is not a review of leftovers.");
	}
	if (!axis_web_storage_form_yes(request, "confirm")) {
		many_work_free(work);
		return axis_web_error_respond(request, 400, "Not confirmed", "Tick the box to delete them.");
	}
	kept = reviews_now(self);
	for (i = 0; i < kept->len; i++) {
		Review *one = g_ptr_array_index(kept, i);

		if (strcmp(one->id, id) != 0)
			continue;
		if (one->folder->client_id != work->client_id || one->empty_only != empty_only ||
		    g_strcmp0(one->user, user != NULL ? user : "") != 0) {
			many_work_free(work);
			return many_notice(request, 409, (gint64)client_id, empty_only, TRUE, "Nothing was deleted: this "
				"confirmation does not belong to the review it names (that review is of another client, of the other "
				"action, or another person's). Review it again.", TRUE);
		}
		review = g_ptr_array_steal_index(kept, i);
		break;
	}
	if (review == NULL) {
		g_autofree gchar *text = g_strdup_printf("Nothing was deleted: this review is not current. It was confirmed "
			"already, it is more than %d minutes old, or Axis started again since. Review it again.", REVIEW_MINUTES);

		many_work_free(work);
		return many_notice(request, 409, (gint64)client_id, empty_only, TRUE, text, TRUE);
	}
	if (g_hash_table_contains(self->leftover_runs, &work->client_id)) {
		/* Kept: it may be confirmed once the other run is over. */
		g_ptr_array_add(kept, g_steal_pointer(&review));
		many_work_free(work);
		return many_notice(request, 409, (gint64)client_id, empty_only, TRUE, "Nothing was deleted: Axis is deleting "
			"leftovers at this client already. Wait until that is done, then confirm again.", FALSE);
	}
	if (self->stopping || self->pending >= AXIS_WEB_IMPORTS_MAX_PENDING) {
		/* Not accepted: the review stays, to confirm again. */
		HtmxResponse *busy;

		g_ptr_array_add(kept, g_steal_pointer(&review));
		many_work_free(work);
		busy = many_notice(request, 503, (gint64)client_id, empty_only, TRUE, "Nothing was deleted: Axis is busy or "
			"stopping. Wait a few seconds, then confirm again.", FALSE);
		htmx_response_add_header(busy, "Retry-After", "5");
		return busy;
	}
	work->folder = g_steal_pointer(&review->folder);
	work->running = TRUE;
	g_hash_table_add(self->leftover_runs, g_memdup2(&work->client_id, sizeof(work->client_id)));
	work->cancellable = g_object_ref(self->cancellable);
	return axis_web_imports_dispatch(self, request, many_run, many_done, work, many_work_free);
}

void
axis_web_imports_register_leftovers(
	AxisWebImports *self,
	AxisWeb        *web
){
	axis_web_route_full(web, HTMX_METHOD_GET, "/downloads/leftovers", AXIS_WEB_ROUTE_ADMIN, handle_list, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/downloads/leftovers/delete", AXIS_WEB_ROUTE_ADMIN, handle_delete, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/downloads/leftovers/delete", AXIS_WEB_ROUTE_ADMIN, handle_delete, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/downloads/leftovers/delete-many", AXIS_WEB_ROUTE_ADMIN, handle_many,
		self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/downloads/leftovers/delete-many", AXIS_WEB_ROUTE_ADMIN, handle_many,
		self);
}
