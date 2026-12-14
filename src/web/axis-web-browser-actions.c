/*
 * axis-web-browser-actions.c - the Library pages' actions: scan a root,
 * probe the files under a folder again, forget the files a person removed
 * that the last scan did not find
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 *   POST /library/files/forget   "I removed these: forget them now": the
 *                                ticked files of All files (pick_<id>), or
 *                                which=all: every file the list's filter
 *                                ("filter", in the address's own form)
 *                                holds now that the last scan did not find,
 *                                at most AXIS_LIBRARY_FORGET_MAX, refused
 *                                when a scan completed since the list was
 *                                shown ("since"); then back to the list
 *                                with what became of them
 *
 * An action only creates jobs: it marks what is to be done in the index and
 * puts the work on the queue, whose de-duplication keys make a second
 * request for the same thing the same job.  No file is opened or touched
 * here.  The routes are administrators' (anyone else gets 403 before
 * these run) and every POST carries the CSRF token (checked by the shell).
 * Nothing the request carries but ids is used, and nothing but numbers is
 * put in the redirect.
 */

#include "web/axis-web-browser-private.h"

#include <string.h>

#include "db/axis-db-error.h"
#include "web/axis-web-picks.h"
#include "web/axis-web-place.h"
#include "web/axis-web-unmonitor.h"

typedef struct
{
	gint64        id;		/* the root, or the folder */
	gint64        folder;	/* where to return to (a scan from a folder's page) */
	gint64        job_id;
	guint         requested;
	gboolean      capped;
	gboolean      offline;
	AxisDirRecord *dir;
	GError       *error;
} ActionWork;

static void
action_work_free(gpointer data)
{
	ActionWork *work = data;

	axis_dir_record_free(work->dir);
	g_clear_error(&work->error);
	g_free(work);
}

static HtmxResponse *
offline_response(HtmxRequest *request)
{
	return axis_web_error_respond(request, 409, "The disk is offline",
		"Axis cannot scan or read files on a disk that is offline. Its files are shown as last known; try "
		"again when the disk is back online.");
}

/* Whether the volume of @root_id is there; *@found says whether the root
 * exists at all. */
static gboolean
volume_usable(
	AxisWebBrowser *self,
	gint64          root_id,
	gboolean       *found
){
	g_autoptr(AxisRootInfo) root = NULL;
	g_autoptr(AxisVolumeInfo) volume = NULL;

	*found = axis_storage_get_root(self->storage, root_id, &root, NULL);
	if (!*found)
		return FALSE;
	volume = axis_storage_get_volume(self->storage, root->volume_id);
	return volume != NULL && axis_volume_state_is_usable(volume->state);
}

/* ── Scan now ───────────────────────────────────────────────────── */

static void
scan_run(
	AxisWebBrowser *self,
	gpointer        data
){
	ActionWork *work = data;
	gboolean found = FALSE;

	if (!volume_usable(self, work->id, &found)) {
		if (found)
			work->offline = TRUE;
		else
			g_set_error(&work->error, AXIS_LIBRARY_ERROR, AXIS_LIBRARY_ERROR_NOT_FOUND, "no such root");
		return;
	}
	axis_library_request_scan(self->library, work->id, &work->job_id, &work->error);
}

static HtmxResponse *
scan_done(
	AxisWebBrowser *self,
	HtmxRequest    *request,
	gpointer        data
){
	ActionWork *work = data;
	g_autofree gchar *location = NULL;
	g_autofree gchar *place = NULL;

	if (g_error_matches(work->error, AXIS_LIBRARY_ERROR, AXIS_LIBRARY_ERROR_NOT_FOUND))
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	if (work->offline)
		return offline_response(request);
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);

	axis_web_storage_audit(request, "root scan requested: id=%" G_GINT64_FORMAT " job=%" G_GINT64_FORMAT,
		work->id, work->job_id);
	if (work->folder > 0) {
		location = g_strdup_printf("/library/folder/%" G_GINT64_FORMAT, work->folder);
		return axis_web_place_redirect(request, location, "scan-requested", "folder-actions");
	}
	place = g_strdup_printf("root-%" G_GINT64_FORMAT "-row", work->id);
	return axis_web_place_redirect(request, "/library", "scan-requested", place);
}

static HtmxResponse *
handle_scan(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	gint64 id = axis_web_storage_param_id(params);
	const gchar *folder = htmx_request_get_form_value(request, "folder");
	ActionWork *work;
	gint64 back = 0;

	if (id == 0)
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	/* A scan asked for from a folder's page returns there: the folder is
	 * a number and nothing else. */
	if (folder != NULL && folder[0] != '\0') {
		gsize i;

		if (strlen(folder) > 18 || folder[0] == '0')
			return axis_web_error_respond(request, 400, "Bad request", "The request is not valid.");
		for (i = 0; folder[i] != '\0'; i++) {
			if (folder[i] < '0' || folder[i] > '9')
				return axis_web_error_respond(request, 400, "Bad request", "The request is not valid.");
			back = back * 10 + (folder[i] - '0');
		}
	}

	work = g_new0(ActionWork, 1);
	work->id = id;
	work->folder = back;
	return axis_web_browser_dispatch(user_data, request, scan_run, scan_done, work, action_work_free);
}

/* ── Probe a folder again ───────────────────────────────────────── */

static void
reprobe_run(
	AxisWebBrowser *self,
	gpointer        data
){
	ActionWork *work = data;
	gboolean found = FALSE;

	if (!axis_library_get_dir(self->library, work->id, &work->dir, &work->error))
		return;
	if (!volume_usable(self, work->dir->root_id, &found)) {
		if (found) {
			work->offline = TRUE;
			return;
		}
		/* The root is gone with its volume; so is the folder. */
		g_set_error(&work->error, AXIS_LIBRARY_ERROR, AXIS_LIBRARY_ERROR_NOT_FOUND, "no such folder");
		return;
	}
	axis_probe_request_folder(self->probe, work->id, &work->requested, &work->capped, &work->error);
}

static HtmxResponse *
reprobe_done(
	AxisWebBrowser *self,
	HtmxRequest    *request,
	gpointer        data
){
	ActionWork *work = data;
	g_autofree gchar *location = NULL;

	if (g_error_matches(work->error, AXIS_LIBRARY_ERROR, AXIS_LIBRARY_ERROR_NOT_FOUND) ||
	    g_error_matches(work->error, AXIS_PROBE_ERROR, AXIS_PROBE_ERROR_NOT_FOUND))
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	if (work->offline)
		return offline_response(request);
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);

	axis_web_storage_audit(request, "folder probe requested: folder=%" G_GINT64_FORMAT " files=%u capped=%d",
		work->id, work->requested, work->capped ? 1 : 0);
	/* The count rides in the path's query: the helper adds done and at. "n=0"
	 * is not an id: the page reads it as none. */
	if (work->requested == 0)
		location = g_strdup_printf("/library/folder/%" G_GINT64_FORMAT, work->id);
	else
		location = g_strdup_printf("/library/folder/%" G_GINT64_FORMAT "?n=%u%s", work->id,
			work->requested, work->capped ? "&capped=1" : "");
	return axis_web_place_redirect(request, location, "reprobe", "folder-actions");
}

static HtmxResponse *
handle_reprobe(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	gint64 id = axis_web_storage_param_id(params);
	ActionWork *work;

	if (id == 0)
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");

	work = g_new0(ActionWork, 1);
	work->id = id;
	return axis_web_browser_dispatch(user_data, request, reprobe_run, reprobe_done, work, action_work_free);
}

/* ── I removed these: forget them now ──────────────────────────── */

/* The parts of a redirect's address that are its notice's, and the list's
 * "picks", which is not a filter either. */
static const gchar *const notice_keys[] = {
	AXIS_WEB_PLACE_DONE, AXIS_WEB_PLACE_AT, "forgot", "there", "away", "unchecked", "scanned", "busy", "gone",
	AXIS_WEB_PICKS_PARAM, NULL
};

gchar *
axis_web_browser_query_without_notice(const gchar *query)
{
	g_auto(GStrv) parts = NULL;
	GString *kept;
	guint i;

	if (query == NULL)
		return NULL;
	parts = g_strsplit(query, "&", -1);
	kept = g_string_new(NULL);
	for (i = 0; parts[i] != NULL; i++) {
		const gchar *equals = strchr(parts[i], '=');
		gsize length = equals != NULL ? (gsize)(equals - parts[i]) : strlen(parts[i]);
		gboolean notice = FALSE;
		guint k;

		for (k = 0; notice_keys[k] != NULL; k++)
			notice = notice || (strlen(notice_keys[k]) == length && strncmp(parts[i], notice_keys[k], length) == 0);
		if (notice)
			continue;
		g_string_append_printf(kept, "%s%s", kept->len > 0 ? "&" : "", parts[i]);
	}
	return g_string_free(kept, FALSE);
}

guint
axis_web_browser_query_count(
	HtmxRequest *request,
	const gchar *name
){
	const gchar *text = htmx_request_get_query_param(request, name);
	gsize i;

	if (text == NULL || text[0] == '\0' || strlen(text) > 6)
		return 0;
	for (i = 0; text[i] != '\0'; i++) {
		if (!g_ascii_isdigit(text[i]))
			return 0;
	}
	return (guint)g_ascii_strtoull(text, NULL, 10);
}

typedef struct
{
	GArray               *ids;	/* gint64 */
	gboolean              all;
	AxisLibraryFilter     filter;	/* the list's, to come back to */
	gint64                since;	/* the newest complete scan the list knew */
	gchar                *user;
	gboolean              stale;	/* a scan completed since */
	AxisLibraryForgotten  result;
	GError               *error;
} ForgetWork;

static void
forget_work_free(gpointer data)
{
	ForgetWork *work = data;

	g_clear_pointer(&work->ids, g_array_unref);
	axis_library_filter_clear(&work->filter);
	g_free(work->user);
	g_clear_error(&work->error);
	g_free(work);
}

/* Every file the list's filter holds now that the last scan did not find,
 * at most AXIS_LIBRARY_FORGET_MAX, in the list's order. */
static gboolean
forget_list(
	AxisWebBrowser  *self,
	ForgetWork      *work,
	GError         **error
){
	AxisLibraryFilter filter;
	gboolean ok = TRUE;
	guint pages;

	axis_library_filter_copy(&filter, &work->filter);
	filter.state = g_strcmp0(work->filter.state, "missing") == 0 ? "missing" : "suspected";
	filter.after = 0;
	filter.since = 0;
	for (pages = 0; ok && work->ids->len < AXIS_LIBRARY_FORGET_MAX && pages <= AXIS_LIBRARY_FORGET_MAX /
	     AXIS_LIBRARY_PAGE_SIZE; pages++) {
		AxisFileList *list = NULL;
		guint i;

		ok = axis_library_list_files(self->library, &filter, &list, error);
		if (!ok)
			break;
		for (i = 0; i < list->files->len && work->ids->len < AXIS_LIBRARY_FORGET_MAX; i++) {
			const AxisBrowseFile *file = g_ptr_array_index(list->files, i);

			g_array_append_val(work->ids, file->id);
		}
		filter.after = list->next;
		axis_file_list_free(list);
		if (filter.after <= 0)
			break;
	}
	axis_library_filter_clear(&filter);
	return ok;
}

static void
forget_run(
	AxisWebBrowser *self,
	gpointer        data
){
	ForgetWork *work = data;

	if (work->all) {
		gint64 latest = 0;

		if (!axis_library_latest_scan(self->library, work->filter.root_id, &latest, &work->error))
			return;
		if (latest > work->since) {
			work->stale = TRUE;
			return;
		}
		if (!forget_list(self, work, &work->error))
			return;
	}
	axis_library_forget_suspected(self->library, work->ids, work->user, &work->result, &work->error);
}

static HtmxResponse *
forget_done(
	AxisWebBrowser *self,
	HtmxRequest    *request,
	gpointer        data
){
	ForgetWork *work = data;
	AxisLibraryFilter plain;
	g_autofree gchar *query = NULL;
	g_autoptr(GString) location = NULL;
	const struct
	{
		const gchar *name;
		guint        value;
	} counts[] = {
		{ "forgot", work->result.forgotten }, { "there", work->result.there }, { "away", work->result.away },
		{ "unchecked", work->result.unchecked }, { "scanned", work->result.found_by_scan },
		{ "busy", work->result.busy }, { "gone", work->result.gone }
	};
	guint i;

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (work->stale)
		return axis_web_error_respond(request, 409, "Nothing was forgotten", "A scan has completed since this list "
			"was shown, so the list may be out of date. Load the list again, and choose again.");
	axis_web_storage_audit(request, "library: forgot %u of %u files the last scan did not find", work->result.forgotten,
		work->ids->len);
	/* Back to the list as it was asked for (re-written from the filter, so
	 * that nothing of the post but the filter's own values is in it). */
	axis_library_filter_copy(&plain, &work->filter);
	plain.after = 0;
	plain.since = 0;
	query = axis_library_filter_to_query(&plain, FALSE);
	axis_library_filter_clear(&plain);
	location = g_string_new("/library/files");
	if (query[0] != '\0')
		g_string_append_printf(location, "?%s", query);
	for (i = 0; i < G_N_ELEMENTS(counts); i++) {
		if (counts[i].value > 0 || i == 0)
			g_string_append_printf(location, "%c%s=%u", strchr(location->str, '?') != NULL ? '&' : '?',
				counts[i].name, counts[i].value);
	}
	return axis_web_place_redirect(request, location->str, "forgotten", AXIS_WEB_BROWSER_FORGET_PLACE);
}

static HtmxResponse *
handle_forget(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	ForgetWork *work = g_new0(ForgetWork, 1);
	const gchar *filter = htmx_request_get_form_value(request, "filter");
	const gchar *since = htmx_request_get_form_value(request, "since");
	g_autofree gchar *query = axis_web_browser_query_without_notice(filter != NULL ? filter : "");
	guint64 value = 0;

	work->ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	if (!axis_library_filter_parse(query, &work->filter, NULL) || axis_library_filter_needs_estimator(&work->filter) ||
	    since == NULL || !g_ascii_string_to_unsigned(since, 10, 0, G_MAXINT64, &value, NULL)) {
		forget_work_free(work);
		return axis_web_error_respond(request, 400, "Nothing was forgotten", "The form is not one this page offers. "
			"Load the list again.");
	}
	work->since = (gint64)value;
	/* The second button: what the list holds when it is posted. */
	work->all = g_strcmp0(htmx_request_get_form_value(request, "which"), "all") == 0;
	if (!work->all) {
		gboolean all = FALSE;

		if (!axis_web_unmonitor_posted(request, work->ids, &all) || all) {
			gboolean none = work->ids->len == 0 && g_strcmp0(htmx_request_get_form_value(request, "which"),
				"picked") == 0;

			forget_work_free(work);
			return axis_web_error_respond(request, 400, "Nothing was forgotten", none ? "Tick at least one file." :
				"The form is not one this page offers. Load the list again.");
		}
	}
	work->user = g_strdup(axis_web_request_get_username(request));
	return axis_web_browser_dispatch(user_data, request, forget_run, forget_done, work, forget_work_free);
}

void
axis_web_browser_register_actions(
	AxisWebBrowser *self,
	AxisWeb        *web
){
	axis_web_route_full(web, HTMX_METHOD_POST, "/library/files/forget", AXIS_WEB_ROUTE_ADMIN, handle_forget,
		self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/library/root/:id/scan", AXIS_WEB_ROUTE_ADMIN, handle_scan,
		self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/library/folder/:id/probe", AXIS_WEB_ROUTE_ADMIN,
		handle_reprobe, self);
}
