/*
 * axis-web-imports-pages.c - the import pages: Activity -> Imports, an
 * import's page with its decisions and actions, the manual import, and the
 * Naming page with its preview
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Everything that came from a download (file names, release names) and
 * from the metadata (titles) is set as text, a file's name through its
 * stored form (axis_web_browser_name_node()).  Every form posts with the
 * session's CSRF field and is drawn for administrators only; the routes that
 * take them are AXIS_WEB_ROUTE_ADMIN whatever a page offered.
 */

#include "web/axis-web-action-row.h"
#include "web/axis-web-imports-private.h"

#include <json-glib/json-glib.h>

#include "disc/axis-disc.h"
#include "import/axis-import-disc.h"

#include <string.h>

#include "core/axis-error.h"
#include "jobs/axis-job-live.h"
#include "library/axis-library-name.h"
#include "web/axis-web-activity.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-notice.h"
#include "web/axis-web-picks.h"
#include "web/axis-web-place.h"
#include "web/axis-web-storage-private.h"

#define ADD axis_web_storage_add

/* ── Small pieces ───────────────────────────────────────────────── */

static HtmxNode *
heading(
	guint        level,
	const gchar *text
){
	HtmxHeading *h = level == 1 ? htmx_h1_new() : level == 2 ? htmx_h2_new() : htmx_h3_new();

	htmx_node_set_text_content(HTMX_NODE(h), text);
	return HTMX_NODE(h);
}

static HtmxNode *
cell_text(const gchar *text)
{
	return HTMX_NODE(htmx_td_new_with_text(text != NULL ? text : ""));
}

static HtmxNode *
cell_node(HtmxNode *node)
{
	HtmxTd *cell = htmx_td_new();

	if (node != NULL)
		ADD(cell, node);
	return HTMX_NODE(cell);
}

static HtmxNode *
cell_time(gint64 us)
{
	g_autofree gchar *text = axis_web_format_time(us, "");

	return cell_text(text);
}

static HtmxNode *
text_link(
	const gchar *href,
	const gchar *text
){
	HtmxA *link = htmx_a_new_with_href(href);
	HtmxBdi *bdi = htmx_bdi_new();

	htmx_node_set_text_content(HTMX_NODE(bdi), text != NULL ? text : "");
	ADD(link, bdi);
	return HTMX_NODE(link);
}

static HtmxNode *
state_badge_for(
	const gchar *state,
	const gchar *reason
){
	/* Its files disappeared before they were imported: final, said so. */
	if (g_strcmp0(state, "dismissed") == 0 && g_strcmp0(reason, "files_gone") == 0)
		return axis_web_browser_badge("Files gone", "badge-failed");
	/* A person deleted its download ("Delete this download"): not the same
	 * as a dismissal, which leaves the download where it is. */
	if (g_strcmp0(state, "dismissed") == 0 && g_strcmp0(reason, "download_deleted") == 0)
		return axis_web_browser_badge("Download deleted", "badge-note");
	/* The download held a program: nothing was imported, and Axis blocked
	 * the release and looks for another by itself (block-fake-releases). */
	if (g_strcmp0(state, "dismissed") == 0 && g_strcmp0(reason, "fake_release") == 0)
		return axis_web_browser_badge("Fake release", "badge-failed");
	if (g_strcmp0(state, "imported") == 0)
		return axis_web_browser_badge("Imported", "badge-succeeded");
	if (g_strcmp0(state, "blocked") == 0)
		return axis_web_browser_badge("Blocked", "badge-failed");
	/* Some of its files were imported and some were not: ended, and for a
	 * person to finish or dismiss.  (It read "Waiting", as if Axis would go
	 * on by itself.) */
	if (g_strcmp0(state, "partial") == 0)
		return axis_web_browser_badge("Partly imported", "badge-warn");
	if (g_strcmp0(state, "running") == 0)
		return axis_web_browser_badge("Importing", "badge-running");
	if (g_strcmp0(state, "dismissed") == 0)
		return axis_web_browser_badge("Dismissed", "badge-note");
	return axis_web_browser_badge("Waiting", "badge-warn");
}

#define state_badge(info) state_badge_for((info)->state, (info)->reason)

static const gchar *
mode_label(const gchar *mode)
{
	if (g_strcmp0(mode, "move") == 0)
		return "Moved";
	if (g_strcmp0(mode, "move_copy") == 0)
		return "Moved (copied, verified)";
	if (g_strcmp0(mode, "hardlink") == 0)
		return "Hardlinked";
	if (g_strcmp0(mode, "copy") == 0)
		return "Copied, verified";
	return "";
}

/* "Hearth (1995) {tmdb-6001}/Hearth (1995) ....mkv" in the root, as text. */
static gchar *
destination_text(const AxisImportInfo *info)
{
	g_autofree gchar *dir = info->dest_dir != NULL ? axis_library_name_display(info->dest_dir) : NULL;
	g_autofree gchar *file = info->dest_file != NULL ? axis_library_name_display(info->dest_file) : NULL;

	if (dir == NULL)
		return NULL;
	return g_strdup_printf("%s: %s/%s", info->root_name != NULL ? info->root_name : "its library folder", dir,
		file != NULL ? file : "");
}

static gchar *
minutes_text(gint64 ms)
{
	gint64 minutes = (ms + 30000) / 60000;

	if (ms <= 0)
		return g_strdup("");
	if (ms < 60000)
		return g_strdup_printf("%" G_GINT64_FORMAT " s", (ms + 500) / 1000);
	if (minutes >= 60)
		return g_strdup_printf("%" G_GINT64_FORMAT " h %02" G_GINT64_FORMAT " min", minutes / 60, minutes % 60);
	return g_strdup_printf("%" G_GINT64_FORMAT " min", minutes);
}

static HtmxNode *
read_only_notice(AxisWebImports *self)
{
	if (!axis_storage_is_read_only_mode(axis_import_get_storage(self->import)))
		return NULL;
	return axis_web_storage_text("notice notice-warning", "Read-only storage is on (Settings, Storage; "
		"storage.read_only), so Axis imports nothing and writes nothing to any disk. Completed downloads wait here "
		"under Waiting imports. Turn it off to let imports into the library.");
}

/* ── Activity -> Imports ────────────────────────────────────────── */

/* How many blocked imports the page lists, and "Import the selected
 * anyway" looks at. */
#define BLOCKED_SHOWN 100

/* The place of the card "Blocked imports", where "Import the selected anyway"
 * comes back to with its notice. */
#define BLOCKED_PLACE "imports-blocked"

typedef struct
{
	GPtrArray *waiting;
	GPtrArray *blocked;
	GPtrArray *recent;
	GError    *error;
} ListWork;

static void
list_work_free(gpointer data)
{
	ListWork *work = data;

	g_clear_pointer(&work->waiting, g_ptr_array_unref);
	g_clear_pointer(&work->blocked, g_ptr_array_unref);
	g_clear_pointer(&work->recent, g_ptr_array_unref);
	g_clear_error(&work->error);
	g_free(work);
}

static void
list_run(
	AxisWebImports *self,
	gpointer        data
){
	ListWork *work = data;

	if (axis_import_list(self->import, AXIS_IMPORT_LIST_BLOCKED, BLOCKED_SHOWN, &work->blocked, &work->error) &&
	    axis_import_list(self->import, AXIS_IMPORT_LIST_WAITING, 100, &work->waiting, &work->error))
		axis_import_list(self->import, AXIS_IMPORT_LIST_RECENT, 50, &work->recent, &work->error);
}

static const AxisWebColumn open_columns[] = {
	{ "Import", AXIS_WEB_COL_NAME },
	{ "State", AXIS_WEB_COL_STATE },
	{ "Why", AXIS_WEB_COL_WIDE },
	{ "Since", AXIS_WEB_COL_DATE },
	{ NULL, 0 }
};

static const AxisWebColumn recent_columns[] = {
	{ "Import", AXIS_WEB_COL_NAME },
	{ "State", AXIS_WEB_COL_STATE },
	{ "How", AXIS_WEB_COL_TEXT },
	{ "Where", AXIS_WEB_COL_WIDE },
	{ "When", AXIS_WEB_COL_DATE },
	{ NULL, 0 }
};

/* The blocked table with a tick column for "Import the selected anyway". */
static const AxisWebColumn tick_columns[] = {
	{ "Include", AXIS_WEB_COL_TEXT },
	{ "Import", AXIS_WEB_COL_NAME },
	{ "State", AXIS_WEB_COL_STATE },
	{ "Why", AXIS_WEB_COL_WIDE },
	{ "Since", AXIS_WEB_COL_DATE },
	{ NULL, 0 }
};

/* The name of a tick box: the id follows it. */
#define ANYWAY_PICK "pick_"

static gboolean anyway_offered(const AxisImportInfo *info);

static HtmxNode *
name_cell(const AxisImportInfo *info)
{
	g_autofree gchar *href = g_strdup_printf("/imports/%" G_GINT64_FORMAT, info->id);
	HtmxTd *cell = htmx_td_new();

	ADD(cell, text_link(href, info->title_label));
	if (info->release_name != NULL) {
		HtmxSpan *release = htmx_span_new();
		HtmxBdi *bdi = htmx_bdi_new();

		htmx_element_add_class(HTMX_ELEMENT(release), "range-detail");
		ADD(bdi, axis_web_breakable(info->release_name));
		ADD(release, bdi);
		ADD(cell, release);
	}
	return HTMX_NODE(cell);
}

/* The tick of one blocked import its page offers "Import anyway" for,
 * ticked unless the address says "picks=none": one element a row (a page
 * holds a hundred), named for a screen reader by an attribute. */
static HtmxNode *
anyway_tick(
	const AxisImportInfo *info,
	gboolean              ticked
){
	g_autofree gchar *name = g_strdup_printf(ANYWAY_PICK "%" G_GINT64_FORMAT, info->id);
	g_autofree gchar *text = g_strdup_printf("Import anyway: %s", info->title_label != NULL ? info->title_label :
		"this one");
	HtmxInput *tick = htmx_input_new(HTMX_INPUT_CHECKBOX);

	htmx_input_set_name(tick, name);
	htmx_input_set_value(tick, "yes");
	if (ticked)
		htmx_element_set_attribute(HTMX_ELEMENT(tick), "checked", "checked");
	htmx_element_set_attribute(HTMX_ELEMENT(tick), "aria-label", text);
	return HTMX_NODE(tick);
}

/* The table of @imports; with @ticks, a first column of ticks for the rows
 * "Import anyway" can override (an empty cell for the others), each ticked
 * when @ticked. */
static HtmxNode *
open_table(
	GPtrArray *imports,
	gboolean   ticks,
	gboolean   ticked
){
	HtmxNode *table = axis_web_table_new(ticks ? "imports-pick" : "imports-open", ticks ? tick_columns : open_columns);
	HtmxTbody *body = htmx_tbody_new();
	guint i;

	for (i = 0; i < imports->len; i++) {
		const AxisImportInfo *info = g_ptr_array_index(imports, i);
		HtmxTr *row = htmx_tr_new();

		if (ticks)
			ADD(row, cell_node(anyway_offered(info) ? anyway_tick(info, ticked) : NULL));
		ADD(row, name_cell(info));
		ADD(row, cell_node(state_badge(info)));
		ADD(row, cell_text(info->reason_text != NULL ? info->reason_text : g_strcmp0(info->state, "running") == 0 ?
			"Being placed now." : "Queued."));
		ADD(row, cell_time(info->updated_us));
		ADD(body, row);
	}
	ADD(table, body);
	return table;
}

static HtmxNode *
recent_table(GPtrArray *imports)
{
	HtmxNode *table = axis_web_table_new("imports-recent", recent_columns);
	HtmxTbody *body = htmx_tbody_new();
	guint i;

	for (i = 0; i < imports->len; i++) {
		const AxisImportInfo *info = g_ptr_array_index(imports, i);
		g_autofree gchar *where = destination_text(info);
		g_autofree gchar *how = NULL;
		HtmxTr *row = htmx_tr_new();
		HtmxTd *place = htmx_td_new();

		ADD(row, name_cell(info));
		ADD(row, cell_node(state_badge(info)));
		how = g_strdup_printf("%s%s", mode_label(info->mode), info->upgrade ? ", upgrade" : "");
		ADD(row, cell_text(how));
		if (g_strcmp0(info->state, "imported") == 0 && where != NULL) {
			HtmxBdi *bdi = htmx_bdi_new();

			ADD(bdi, axis_web_breakable(where));
			ADD(place, bdi);
		} else if (info->reason_text != NULL) {
			ADD(place, axis_web_breakable(info->reason_text));
		}
		ADD(row, place);
		ADD(row, cell_time(info->finished_us));
		ADD(body, row);
	}
	ADD(table, body);
	return table;
}

/* The card's list of blocked imports.  For an administrator, when some
 * are blocked only by what "Import anyway" can override, one form wraps
 * the table (import-all-anyway): each such row has a tick, ticked, that the
 * person unticks to leave the import out, and the button imports the ticked
 * ones.  The form carries nothing else of the list: an import not ticked,
 * whether left out or blocked after the page was drawn, is left as it is.
 * A person who cannot import sees the table alone.  The heading of the
 * ticks and the links above the table tick every one or none
 * (axis-web-picks.h): "picks=none" in the address unticks them all. */
static void
blocked_add(
	HtmxNode    *card,
	HtmxRequest *request,
	GPtrArray   *blocked
){
	g_autofree gchar *help = NULL;
	gboolean ticked = axis_web_picks_ticked(axis_web_picks_read(request), TRUE);
	HtmxNode *form;
	HtmxNode *table;
	guint n = 0;
	guint i;

	for (i = 0; i < blocked->len && axis_web_request_is_admin(request); i++) {
		if (anyway_offered(g_ptr_array_index(blocked, i)))
			n++;
	}
	if (n == 0) {
		ADD(card, open_table(blocked, FALSE, FALSE));
		return;
	}
	help = g_strdup_printf("%u of the imports below %s blocked only by what \"Import anyway\" can override: the name, "
		"the runtime, the quality or the audio language check, or a file that could not be read. Each of them has a box, ticked unless you "
		"selected none. Untick the ones to leave out. When you have checked that the ticked ones are the right files, "
		"import them. Each ticked import is imported anyway as on its own page, and what you override is recorded "
		"with your name. A row without a box cannot be overridden: a disk that is away or read-only, a copy that does "
		"not verify, or a path outside a known disk is never overridden. An import blocked after this page was shown "
		"is not included.", n, n == 1 ? "is" : "are");
	ADD(card, axis_web_storage_text("help", help));
	form = axis_web_auth_post_form(request, "/imports/anyway");
	htmx_element_add_class(HTMX_ELEMENT(form), "film-form");
	table = open_table(blocked, TRUE, ticked);
	axis_web_picks_add(table, 0, "imports-picks", "imports", "/imports", ticked);
	ADD(form, axis_web_picks_links("/imports", BLOCKED_PLACE));
	ADD(form, table);
	ADD(form, axis_web_storage_checkbox("imports-anyway-confirm", "I checked: these are the right files", "confirm",
		TRUE));
	ADD(form, axis_web_auth_button("Import the selected anyway", "button-primary"));
	ADD(card, form);
}

/* A count in the address after "Import the selected anyway": digits only, at most
 * six of them; anything else is none. */
static guint
anyway_all_count(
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

/* What "Import the selected anyway" did, from the counts its redirect carries (as
 * the folder's "read again" carries its count), or %NULL. */
static gchar *
anyway_all_notice(HtmxRequest *request)
{
	guint queued;
	guint cannot;
	guint refused;
	guint gone;
	guint unticked;
	guint left;
	GString *text;

	if (g_strcmp0(htmx_request_get_query_param(request, AXIS_WEB_PLACE_DONE), "import_all") != 0)
		return NULL;
	queued = anyway_all_count(request, "queued");
	cannot = anyway_all_count(request, "cannot");
	refused = anyway_all_count(request, "refused");
	gone = anyway_all_count(request, "gone");
	unticked = anyway_all_count(request, "unticked");
	left = cannot + refused + unticked;
	text = g_string_new(NULL);
	if (queued == 0)
		g_string_append(text, "No import was queued.");
	else
		g_string_append_printf(text, "%u %s queued again, with what blocked %s overridden in your name.", queued,
			queued == 1 ? "import is" : "imports are", queued == 1 ? "it" : "them");
	if (left > 0) {
		g_autoptr(GPtrArray) parts = g_ptr_array_new_with_free_func(g_free);
		g_autofree gchar *joined = NULL;

		if (cannot > 0)
			g_ptr_array_add(parts, g_strdup_printf("%u that \"Import anyway\" cannot override", cannot));
		if (unticked > 0)
			g_ptr_array_add(parts, g_strdup_printf("%u that %s not ticked (left out, or blocked after the page was "
				"shown)", unticked, unticked == 1 ? "was" : "were"));
		if (refused > 0)
			g_ptr_array_add(parts, g_strdup_printf("%u that Axis refused when it looked again", refused));
		g_ptr_array_add(parts, NULL);
		joined = g_strjoinv(", ", (gchar **)parts->pdata);
		g_string_append_printf(text, " %u %s left as %s: %s. Open %s to see what blocks it.", left,
			left == 1 ? "is" : "are", left == 1 ? "it is" : "they are", joined, left == 1 ? "it" : "each");
	}
	if (gone > 0)
		g_string_append_printf(text, " %u %s no longer blocked, and %s left alone.", gone, gone == 1 ? "was" : "were",
			gone == 1 ? "was" : "were");
	return g_string_free(text, FALSE);
}

static HtmxResponse *
list_done(
	AxisWebImports *self,
	HtmxRequest    *request,
	gpointer        data
){
	ListWork *work = data;
	g_autoptr(HtmxDiv) content = NULL;
	HtmxNode *notice;
	HtmxNode *card;
	AxisWebNotice placed;

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	content = htmx_div_new();
	ADD(content, heading(1, "Imports"));
	{
		/* (A book's too, when the Books module is on: add-books-module.) */
		AxisWeb *web = axis_web_from_request(request);
		AxisModuleRegistry *registry = web != NULL ? axis_web_get_registry(web) : NULL;
		gboolean books = registry != NULL && axis_module_registry_is_enabled(registry, "books");

		ADD(content, axis_web_storage_text(NULL, books ? "A completed download is taken into the library for the "
			"movie, series or book it was grabbed for, under a name Plex and Jellyfin both read (a book's file is "
			"checked from inside first, and filed as Author/Title). Its files are moved there: renamed when the "
			"download is on the library's disk, else copied, verified, and the download's files deleted afterwards (a "
			"torrent's only once its download client has let go of it). They are hardlinked instead when torrents are "
			"left seeding or when \"Files taken from a download\" (Settings, Imports) is set to hardlink. An import "
			"that cannot go on by itself waits, saying why; one that needs a person is blocked, with its reasons and "
			"what resolves them." : "A completed download is taken into the library for the movie or series "
			"it was grabbed for, under a name Plex and Jellyfin both read. Its files are moved there: renamed when the "
			"download is on the library's disk, else copied, verified, and the download's files deleted afterwards (a "
			"torrent's only once its download client has let go of it). They are hardlinked instead when torrents are "
			"left seeding or when \"Files taken from a download\" (Settings, Imports) is set to hardlink. An import that cannot go on by itself waits, saying why; one that needs a "
			"person is blocked, with its reasons and what resolves them."));
	}
	notice = read_only_notice(self);
	if (notice != NULL)
		ADD(content, notice);
	if (axis_web_request_is_admin(request)) {
		HtmxDiv *links = htmx_div_new();

		htmx_element_add_class(HTMX_ELEMENT(links), "film-actions");
		ADD(links, axis_web_browser_link("/imports/manual", "Import a movie by hand"));
		/* (by-hand) A series' too, while the TV module is on. */
		if (axis_import_has_owner(self->import, "tv"))
			ADD(links, axis_web_browser_link("/imports/manual?for=series", "Import a series by hand"));
		ADD(links, axis_web_browser_link("/imports/naming", "File naming"));
		ADD(content, links);
	}
	axis_web_notice_begin(&placed, request, FALSE, anyway_all_notice(request), HTMX_NODE(content));

	card = axis_web_storage_card("Blocked imports");
	htmx_element_set_id(HTMX_ELEMENT(card), BLOCKED_PLACE);
	axis_web_notice_put(&placed, card, BLOCKED_PLACE);
	if (work->blocked->len == 0)
		ADD(card, axis_web_storage_text("help", "Nothing is blocked."));
	else
		blocked_add(card, request, work->blocked);
	ADD(content, card);

	card = axis_web_storage_card("Waiting imports");
	if (work->waiting->len == 0)
		ADD(card, axis_web_storage_text("help", "Nothing waits to be imported."));
	else
		ADD(card, open_table(work->waiting, FALSE, FALSE));
	ADD(content, card);

	card = axis_web_storage_card("Recent imports");
	if (work->recent->len == 0)
		ADD(card, axis_web_storage_text("help", "Nothing has been imported yet."));
	else
		ADD(card, recent_table(work->recent));
	ADD(content, card);
	axis_web_notice_end(&placed);
	return axis_web_page_respond(request, "Imports", HTMX_NODE(content));
}

static HtmxResponse *
handle_list(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	return axis_web_imports_dispatch(user_data, request, list_run, list_done, g_new0(ListWork, 1), list_work_free);
}

/* ── One import ─────────────────────────────────────────────────── */

typedef struct
{
	gint64          id;
	gchar          *done;
	AxisImportInfo *info;
	GPtrArray      *choices;
	GPtrArray      *live;	/* (nullable) AxisJobLive: its job in hand */
	/* Whether its release is on the title's blocklist (an import of a
	 * download of Axis's: its grab). */
	AxisImportBlockState block;
	/* A fake release (dismissed, fake_release): 1 when its files are still on
	 * the disk (they can be deleted), -1 when they are gone, 0 otherwise. */
	gint             fake_files;
	/* (nullable) What its owner says of replacing the title's files with this
	 * download's (an album's, grabbed by hand). */
	AxisImportReplaceOffer *replace;
	gint64          now_us;
	GError         *error;
} ImportWork;

static void
import_work_free(gpointer data)
{
	ImportWork *work = data;

	g_free(work->done);
	g_clear_pointer(&work->live, g_ptr_array_unref);
	axis_import_info_free(work->info);
	axis_import_block_state_clear(&work->block);
	axis_import_replace_offer_free(work->replace);
	g_clear_pointer(&work->choices, g_ptr_array_unref);
	g_clear_error(&work->error);
	g_free(work);
}

static void
import_run(
	AxisWebImports *self,
	gpointer        data
){
	ImportWork *work = data;
	g_autofree gchar *key = g_strdup_printf(AXIS_IMPORT_KEY_PREFIX "%" G_GINT64_FORMAT, work->id);
	const gchar *keys[2];
	g_autoptr(GError) local = NULL;

	keys[0] = key;
	keys[1] = NULL;
	if (axis_import_get(self->import, work->id, &work->info, &work->error) &&
	    (g_strcmp0(work->info->state, "blocked") == 0 || g_strcmp0(work->info->state, "waiting") == 0))
		axis_import_list_choices(self->import, work->info->module, &work->choices, &work->error);
	if (work->error == NULL && work->info->download_id > 0 &&
	    !axis_import_block_state(self->import, work->id, &work->block, &local))
		g_debug("imports: an import's blocklist state could not be read: %s", local->message);
	g_clear_error(&local);
	if (work->error == NULL && work->info->download_id > 0 && g_strcmp0(work->info->state, "dismissed") == 0 &&
	    g_strcmp0(work->info->reason, "fake_release") == 0) {
		g_autoptr(AxisImportDeletePreview) preview = NULL;

		if (axis_import_delete_preview(self->import, work->id, &preview, &local) && preview != NULL)
			work->fake_files = preview->allowed ? 1 : preview->gone ? -1 : 0;
		else if (local != NULL)
			g_debug("imports: a fake release's files could not be looked at: %s", local->message);
		g_clear_error(&local);
	}
	if (work->error == NULL && work->info->download_id > 0 && g_strcmp0(work->info->state, "dismissed") == 0 &&
	    g_strcmp0(work->info->reason, "nothing_wanted") == 0 &&
	    !axis_import_replace_offer(self->import, work->info->module, work->id, &work->replace, &local))
		g_debug("imports: whether an import's files may replace the title's could not be read: %s", local->message);
	g_clear_error(&local);
	/* Its job in hand: where it stands, for its line. */
	work->now_us = g_get_real_time();
	if (work->error == NULL && !axis_job_live_read_pool(axis_import_get_pool(self->import), keys, &work->live, &local))
		g_debug("imports: an import's job could not be read: %s", local->message);
}

/* "the runtime check, the name check" for the codes an override was given for. */
static gchar *
override_codes_text(gchar **codes)
{
	static const struct
	{
		const gchar *code;
		const gchar *name;
	} names[] = {
		{ "profile", "the quality profile check" },
		{ "not_upgrade", "the upgrade check" },
		{ "kept_by_hand", "the file being kept by hand or brought over" },
		{ "quality", "the quality check" },
		{ "wrong_name", "the name check" },
		{ "probe_tool", "the file reading check" },
		{ "unreadable", "the file reading check" },
		{ "runtime", "the runtime check" },
		{ "audio_language", "the audio language check" },
		{ "plugin:", "a plugin's no" },
		{ NULL, NULL }
	};
	g_autoptr(GPtrArray) parts = g_ptr_array_new();
	guint i;
	guint k;

	for (i = 0; codes != NULL && codes[i] != NULL; i++) {
		const gchar *shown = codes[i];

		for (k = 0; names[k].code != NULL; k++) {
			if (strcmp(codes[i], names[k].code) == 0)
				shown = names[k].name;
		}
		g_ptr_array_add(parts, (gpointer)shown);
	}
	g_ptr_array_add(parts, NULL);
	return g_strjoinv(", ", (gchar **)parts->pdata);
}

/* What its job is doing now, or a hidden place for the line. */
static HtmxNode *
import_line(const ImportWork *work)
{
	g_autofree gchar *key = g_strdup_printf(AXIS_IMPORT_KEY_PREFIX "%" G_GINT64_FORMAT, work->id);
	const AxisJobLive *job = axis_job_live_find(work->live, key);
	g_autofree gchar *state = NULL;
	g_autofree gchar *text = NULL;

	if (job == NULL)
		return axis_web_activity_line("activity-import", AXIS_WEB_ACTIVITY_RUNNING, NULL);
	state = axis_web_activity_state(job, work->now_us);
	text = g_strdup_printf("Its import is %s.", state);
	return axis_web_activity_line("activity-import", job->running ? AXIS_WEB_ACTIVITY_RUNNING :
		AXIS_WEB_ACTIVITY_WAITING, text);
}

static const gchar *
import_done_message_plain(const gchar *key)
{
	static const struct
	{
		const gchar *key;
		const gchar *text;
	} messages[] = {
		{ "import_anyway", "Its objections were overridden: the import is queued again." },
		{ "choose_file", "The file was chosen: the import is queued again." },
		{ "assign", "This download was assigned to another title, whose import is opened." },
		{ "dismiss", "The import was dismissed. The download was left where it is." },
		{ "retry", "The import is queued again." },
		{ "assign_files", "The files were assigned by hand: the import is queued again, and takes them as you said." },
		{ "already_queued", "Nothing new was asked for: the import is waiting for its turn already, and Axis looks at "
		  "it again as soon as its turn comes." },
		{ "manual", "The import is queued." },
		{ "replace_files", "Confirmed. The import is queued again, and replaces the album's files in the background." },
		{ "disc_title", "The DVD title was chosen: Axis assembles it into one file, checks it, and imports it." },
		/* "Delete this download": what became of it is in "About this
		 * import", under "At the download client" and the line after it. */
		{ "download_deleted", "The download was deleted, and the import is closed. What was deleted is said below." },
		{ "download_gone", "The import is closed. Nothing was left of the download to delete; what Axis found is said "
		  "below." },
		{ "download_left", "The import is closed, but the download's files were left where they are: a rule did not "
		  "let them be deleted. Which rule, and where the files are, is said below." },
		{ "download_waiting", "The import is closed, but the download is not deleted yet: the client did not answer, "
		  "or the disk could not be written. Axis looks again every hour and finishes it then; what is still to be done "
		  "is said below." },
		{ NULL, NULL }
	};
	guint i;

	for (i = 0; key != NULL && messages[i].key != NULL; i++) {
		if (strcmp(key, messages[i].key) == 0)
			return messages[i].text;
	}
	return NULL;
}

/* A "block_..." key says the release was put on the blocklist too, in front of
 * what became of the download. */
static gchar *
import_done_message(const gchar *key)
{
	const gchar *plain;

	if (key != NULL && g_str_has_prefix(key, "block_")) {
		plain = import_done_message_plain(key + 6);
		if (plain != NULL)
			return g_strconcat("The release is on the blocklist now, under your name, and Axis searches again when "
				"the title is monitored. ", plain, NULL);
		return NULL;
	}
	plain = import_done_message_plain(key);
	return plain != NULL ? g_strdup(plain) : NULL;
}

static const gchar *
role_label(const AxisImportFileInfo *file)
{
	if (!file->accepted)
		return file->role != NULL && g_strcmp0(file->role, "film") == 0 ? "The movie, not imported yet" :
			g_strcmp0(file->role, "book") == 0 ? "The book, not imported yet" : "Not imported";
	if (g_strcmp0(file->role, "film") == 0)
		return "The movie";
	if (g_strcmp0(file->role, "book") == 0)
		return "The book";
	if (g_strcmp0(file->role, "subtitle") == 0)
		return "Subtitle";
	if (g_strcmp0(file->role, "extra") == 0)
		return "Extra";
	return "Imported";
}

static const AxisWebColumn file_columns[] = {
	{ "File", AXIS_WEB_COL_NAME },
	{ "Size", AXIS_WEB_COL_SIZE },
	{ "Runtime", AXIS_WEB_COL_NUMBER },
	{ "Decision", AXIS_WEB_COL_STATE },
	{ NULL, 0 }
};

static gboolean file_is_disc(const AxisImportFileInfo *file);
static void disc_rows(const AxisImportInfo *info, HtmxTbody *body);

static HtmxNode *
files_card(
	AxisWebImports       *self,
	HtmxRequest          *request,
	const AxisImportInfo *info
){
	HtmxNode *card = axis_web_storage_card("Files in the download");
	HtmxNode *table;
	HtmxTbody *body;
	guint i;

	if (info->files == NULL || info->files->len == 0) {
		ADD(card, axis_web_storage_text("help", "Nothing has been looked at yet: the import has not run, or it waits "
			"before it looks (storage read-only, a disk away)."));
		return card;
	}
	table = axis_web_table_new("import-files", file_columns);
	body = htmx_tbody_new();
	/* A disc is one line, its files folded under it (dvd-disc-folders). */
	disc_rows(info, body);
	for (i = 0; i < info->files->len; i++) {
		const AxisImportFileInfo *file = g_ptr_array_index(info->files, i);
		HtmxTr *row;

		if (file_is_disc(file))
			continue;
		row = htmx_tr_new();
		HtmxTd *name = htmx_td_new();
		g_autofree gchar *size = file->size >= 0 && g_strcmp0(file->kind, "special") != 0 ?
			axis_size_format((guint64)file->size) : g_strdup("");
		g_autofree gchar *runs = minutes_text(file->duration_ms);
		/* (A book's file, add-books-module, as a film's.) */
		gboolean main = g_strcmp0(file->role, "film") == 0 || g_strcmp0(file->role, "book") == 0;
		const gchar *css = file->accepted ? "badge-succeeded" : main ? "badge-failed" : "badge-note";
		guint k;

		if (main)
			htmx_element_add_class(HTMX_ELEMENT(row), "release-accepted");
		if (file->path[0] != '\0')
			ADD(name, axis_web_browser_name_node(file->path));
		else
			ADD(name, axis_web_browser_name_node(info->source_path));
		{
			HtmxNode *play = axis_web_imports_play_link(self, request, info->id, file->position, info->state,
				info->files_left, file->kind, file->path);

			if (play != NULL)
				ADD(name, play);
		}
		if (file->probe_text != NULL || file->width > 0 || (file->reasons != NULL && file->reasons->len > 0) ||
		    file->dest_name != NULL || file->note != NULL) {
			HtmxUl *list = htmx_ul_new();

			htmx_element_add_class(HTMX_ELEMENT(list), "release-reasons");
			for (k = 0; file->reasons != NULL && k < file->reasons->len; k++) {
				const AxisImportReason *reason = g_ptr_array_index(file->reasons, k);
				HtmxLi *item = htmx_li_new();

				if (reason->overridable)
					htmx_element_add_class(HTMX_ELEMENT(item), "reason-note");
				htmx_node_set_text_content(HTMX_NODE(item), reason->text);
				ADD(list, item);
			}
			if (file->width > 0 && file->probe_text != NULL) {
				HtmxLi *item = htmx_li_new();
				g_autofree gchar *text = g_strdup_printf("Read from the file: %s.", file->probe_text);

				htmx_node_set_text_content(HTMX_NODE(item), text);
				ADD(list, item);
			} else if (file->probe_text != NULL && g_strcmp0(file->kind, "video") == 0) {
				HtmxLi *item = htmx_li_new();
				g_autofree gchar *text = g_strdup_printf("Reading the file: %s", file->probe_text);

				htmx_node_set_text_content(HTMX_NODE(item), text);
				ADD(list, item);
			}
			if (file->dest_name != NULL && g_strcmp0(file->step, "published") == 0) {
				HtmxLi *item = htmx_li_new();
				g_autofree gchar *shown = axis_library_name_display(file->dest_name);
				g_autofree gchar *text = g_strdup_printf("Placed as %s (%s%s%s).", shown, mode_label(file->mode),
					file->checksum != NULL ? ", SHA-256 " : "", file->checksum != NULL ? file->checksum : "");

				htmx_element_add_class(HTMX_ELEMENT(item), "reason-note");
				htmx_node_set_text_content(HTMX_NODE(item), text);
				ADD(list, item);
			}
			if (file->note != NULL) {
				HtmxLi *item = htmx_li_new();

				htmx_node_set_text_content(HTMX_NODE(item), file->note);
				ADD(list, item);
			}
			ADD(name, list);
		}
		ADD(row, name);
		ADD(row, cell_text(size));
		ADD(row, cell_text(runs));
		ADD(row, cell_node(axis_web_browser_badge(role_label(file), css)));
		ADD(body, row);
	}
	ADD(table, body);
	ADD(card, table);
	return card;
}

/* ── Disc folders (dvd-disc-folders) ────────────────────────────── */

/* Whether a file of the import is part of a disc folder (its first reason
 * says so). */
static gboolean
file_is_disc(const AxisImportFileInfo *file)
{
	const AxisImportReason *first;

	if (file->reasons == NULL || file->reasons->len == 0)
		return FALSE;
	first = g_ptr_array_index(file->reasons, 0);
	return g_strcmp0(first->code, "disc") == 0;
}

/* The import's discs as the last run read them (a JSON array), or %NULL. */
static JsonArray *
discs_of(
	const AxisImportInfo *info,
	JsonParser           *parser
){
	JsonNode *root;

	if (info->discs == NULL || !json_parser_load_from_data(parser, info->discs, -1, NULL))
		return NULL;
	root = json_parser_get_root(parser);
	return root != NULL && JSON_NODE_HOLDS_ARRAY(root) ? json_node_get_array(root) : NULL;
}

static const gchar *
disc_kind_words(const gchar *kind)
{
	if (g_strcmp0(kind, "dvd") == 0)
		return "DVD disc folder";
	if (g_strcmp0(kind, "bluray") == 0)
		return "Blu-ray disc folder";
	return "Disc image";
}

/* The title of a disc that the import works on, or failing that the
 * longest: what its line in the files table names. */
static JsonObject *
main_title(
	const AxisImportInfo *info,
	JsonObject           *disc
){
	JsonArray *titles = json_object_has_member(disc, "titles") ? json_object_get_array_member(disc, "titles") : NULL;
	JsonObject *best = NULL;
	guint i;
	guint k;

	for (i = 0; titles != NULL && i < json_array_get_length(titles); i++) {
		JsonObject *t = json_array_get_object_element(titles, i);

		for (k = 0; info->disc_titles != NULL && k < info->disc_titles->len; k++) {
			const AxisImportDiscTitleInfo *row = g_ptr_array_index(info->disc_titles, k);

			if (row->title == (guint)json_object_get_int_member_with_default(t, "number", 0) &&
			    g_strcmp0(row->folder, json_object_get_string_member_with_default(disc, "folder", "")) == 0)
				return t;
		}
		if (best == NULL || json_object_get_int_member_with_default(t, "duration_ms", 0) >
		    json_object_get_int_member_with_default(best, "duration_ms", 0))
			best = t;
	}
	return best;
}

/* One line for a title: "1 h 05 min in 4 parts, 12 chapters, English AC-3
 * 5.1". */
static gchar *
title_line(JsonObject *t)
{
	g_autofree gchar *runs = minutes_text(json_object_get_int_member_with_default(t, "duration_ms", 0));
	gint64 parts = json_object_get_int_member_with_default(t, "parts", 0);
	gint64 chapters = json_object_get_int_member_with_default(t, "chapters", 0);
	g_autofree gchar *in_parts = parts > 0 ? g_strdup_printf(" in %" G_GINT64_FORMAT " part%s", parts,
		parts == 1 ? "" : "s") : g_strdup("");

	return g_strdup_printf("%s%s, %" G_GINT64_FORMAT " chapter%s, %s", runs != NULL && runs[0] != '\0' ? runs :
		"length not known", in_parts, chapters, chapters == 1 ? "" : "s",
		json_object_get_string_member_with_default(t, "streams", ""));
}

/* The rows of the files table that stand for the discs: one for each, with
 * its files folded under it. */
static void
disc_rows(
	const AxisImportInfo *info,
	HtmxTbody            *body
){
	g_autoptr(JsonParser) parser = json_parser_new();
	JsonArray *discs = discs_of(info, parser);
	guint i;
	guint k;

	for (i = 0; discs != NULL && i < json_array_get_length(discs); i++) {
		JsonObject *d = json_array_get_object_element(discs, i);
		const gchar *kind = json_object_get_string_member_with_default(d, "kind", "image");
		const gchar *folder = json_object_get_string_member_with_default(d, "folder", "");
		JsonObject *main = g_strcmp0(kind, "dvd") == 0 ? main_title(info, d) : NULL;
		g_autoptr(GString) text = g_string_new(disc_kind_words(kind));
		HtmxTr *row = htmx_tr_new();
		HtmxTd *name = htmx_td_new();
		HtmxUl *list = htmx_ul_new();
		HtmxLi *item = htmx_li_new();
		guint folded = 0;
		guint64 bytes = 0;
		g_autofree gchar *size = NULL;

		if (g_strcmp0(kind, "dvd") == 0) {
			gint64 sets = json_object_get_int_member_with_default(d, "sets", 0);

			g_string_append_printf(text, ": %" G_GINT64_FORMAT " title set%s", sets, sets == 1 ? "" : "s");
			if (main != NULL) {
				g_autofree gchar *line = title_line(main);

				g_string_append_printf(text, ", main title %" G_GINT64_FORMAT ": %s",
					json_object_get_int_member_with_default(main, "number", 0), line);
			}
		}
		for (k = 0; info->files != NULL && k < info->files->len; k++) {
			const AxisImportFileInfo *file = g_ptr_array_index(info->files, k);

			if (!file_is_disc(file))
				continue;
			if (g_strcmp0(kind, "image") == 0 ? g_strcmp0(file->path, folder) != 0 :
			    !(folder[0] == '\0' || (g_str_has_prefix(file->path, folder) && file->path[strlen(folder)] == '/')))
				continue;
			folded++;
			bytes += file->size > 0 ? (guint64)file->size : 0;
		}
		size = axis_size_format(bytes);
		htmx_element_add_class(HTMX_ELEMENT(row), "release-accepted");
		ADD(name, axis_web_browser_name_node(folder[0] != '\0' ? folder : info->source_path));
		htmx_element_add_class(HTMX_ELEMENT(list), "release-reasons");
		htmx_node_set_text_content(HTMX_NODE(item), text->str);
		ADD(list, item);
		if (folded > 0) {
			HtmxLi *more = htmx_li_new();
			g_autofree gchar *note = g_strdup_printf("%u files of the disc (its titles' VOB parts, menus, information "
				"files and their backups) are folded into this line: none is a film of its own.", folded);

			htmx_element_add_class(HTMX_ELEMENT(more), "reason-note");
			htmx_node_set_text_content(HTMX_NODE(more), note);
			ADD(list, more);
		}
		ADD(name, list);
		ADD(row, name);
		ADD(row, cell_text(size));
		{
			g_autofree gchar *runs = main != NULL ?
				minutes_text(json_object_get_int_member_with_default(main, "duration_ms", 0)) : NULL;

			ADD(row, cell_text(runs));
		}
		ADD(row, cell_node(axis_web_browser_badge(g_strcmp0(kind, "dvd") == 0 ? "The disc" : "Not imported",
			"badge-note")));
		ADD(body, row);
	}
}

static const gchar *
disc_state_words(const AxisImportDiscTitleInfo *t)
{
	if (g_strcmp0(t->state, "queued") == 0)
		return g_strcmp0(t->where_run, "server") == 0 ? "Being assembled on this server" : "Being assembled on a worker";
	if (g_strcmp0(t->state, "checking") == 0)
		return "Assembled on a worker, being checked by this server";
	if (g_strcmp0(t->state, "assembled") == 0)
		return "Assembled and measured, being judged";
	if (g_strcmp0(t->state, "placed") == 0)
		return "Assembled and checked";
	if (g_strcmp0(t->state, "failed") == 0)
		return "Failed";
	return "To be assembled";
}

/* The checks an assembled title passed or failed, numbered. */
static HtmxNode *
checks_list(const gchar *checks)
{
	g_autoptr(JsonParser) parser = json_parser_new();
	HtmxUl *list = htmx_ul_new();
	JsonNode *root;
	guint i;

	htmx_element_add_class(HTMX_ELEMENT(list), "release-reasons");
	if (checks == NULL || !json_parser_load_from_data(parser, checks, -1, NULL) ||
	    (root = json_parser_get_root(parser)) == NULL || !JSON_NODE_HOLDS_ARRAY(root))
		return HTMX_NODE(list);
	for (i = 0; i < json_array_get_length(json_node_get_array(root)); i++) {
		JsonObject *c = json_array_get_object_element(json_node_get_array(root), i);
		gboolean ok = c != NULL && json_object_get_boolean_member_with_default(c, "ok", FALSE);
		g_autofree gchar *text = c != NULL ? g_strdup_printf("Check %" G_GINT64_FORMAT " %s: %s",
			json_object_get_int_member_with_default(c, "n", 0), ok ? "passed" : "failed",
			json_object_get_string_member_with_default(c, "t", "")) : NULL;
		HtmxLi *item = htmx_li_new();

		if (text == NULL)
			continue;
		if (!ok)
			htmx_element_add_class(HTMX_ELEMENT(item), "reason-note");
		htmx_node_set_text_content(HTMX_NODE(item), text);
		ADD(list, item);
	}
	return HTMX_NODE(list);
}

static HtmxNode *
disc_card(
	AxisWebImports       *self,
	HtmxRequest          *request,
	const AxisImportInfo *info
){
	static const AxisWebColumn columns[] = {
		{ "Title", AXIS_WEB_COL_NAME },
		{ "Runs", AXIS_WEB_COL_NUMBER },
		{ "Audio and subtitles", AXIS_WEB_COL_NAME },
		{ "State", AXIS_WEB_COL_STATE },
		{ NULL, 0 }
	};
	g_autoptr(JsonParser) parser = json_parser_new();
	JsonArray *discs = discs_of(info, parser);
	HtmxNode *card;
	gboolean admin = axis_web_request_is_admin(request);
	gboolean open = g_strcmp0(info->state, "blocked") == 0 || g_strcmp0(info->state, "waiting") == 0;
	gboolean series = g_strcmp0(info->module, "tv") == 0;
	gboolean busy = FALSE;
	gboolean placed = FALSE;
	gboolean itself = FALSE;
	guint repeated = 0;
	guint i;
	guint k;

	if (discs == NULL || json_array_get_length(discs) == 0)
		return NULL;
	card = axis_web_storage_card("The disc in this download");
	htmx_element_set_id(HTMX_ELEMENT(card), "import-disc");
	for (k = 0; info->disc_titles != NULL && k < info->disc_titles->len; k++) {
		const AxisImportDiscTitleInfo *t = g_ptr_array_index(info->disc_titles, k);

		busy = busy || g_strcmp0(t->state, "queued") == 0 || g_strcmp0(t->state, "assembled") == 0;
		placed = placed || g_strcmp0(t->state, "placed") == 0;
		if (g_strcmp0(t->state, "placed") == 0 && t->equal_dts > 0)
			repeated++;
	}
	/* A download that is the disc folder itself: no folder in it holds the
	 * disc folder (disc-download-is-the-disc). */
	for (i = 0; i < json_array_get_length(discs); i++) {
		JsonObject *d = json_array_get_object_element(discs, i);

		itself = itself || (g_strcmp0(json_object_get_string_member_with_default(d, "kind", ""), "dvd") == 0 &&
			json_object_get_string_member_with_default(d, "folder", "")[0] == '\0');
	}
	ADD(card, axis_web_storage_text("help", series && itself ?
		"A series' DVD holds its episodes as titles. Axis assembles the titles you choose into one file each, without "
		"converting anything (the picture, sound and subtitles are copied), and checks each file. The download is the "
		"disc folder itself, and Axis writes nothing inside a disc folder, so each file stays in the work area of the "
		"download's disk; then you say which episode each file is with Assign by hand." : series ?
		"A series' DVD holds its episodes as titles. Axis assembles the titles you choose into one file each, without "
		"converting anything (the picture, sound and subtitles are copied), checks each file, and puts it beside the disc "
		"folder in the download; then you say which episode each file is with Assign by hand." :
		"Axis makes the film's file from the disc's title: it assembles the title's parts into one Matroska file "
		"without converting anything (the picture, sound and subtitles are copied, with the disc's chapters and "
		"languages), checks it, and imports that file. The disc folder itself is not changed. After the import, the "
		"download, with its disc folder, is removed as any imported download is (Settings, Imports)."));
	for (i = 0; i < json_array_get_length(discs); i++) {
		JsonObject *d = json_array_get_object_element(discs, i);
		const gchar *kind = json_object_get_string_member_with_default(d, "kind", "image");
		const gchar *folder = json_object_get_string_member_with_default(d, "folder", "");
		const gchar *shown = json_object_get_string_member_with_default(d, "shown", "");
		JsonArray *titles = json_object_has_member(d, "titles") ? json_object_get_array_member(d, "titles") : NULL;
		g_autofree gchar *head = g_strdup_printf("%s %s", disc_kind_words(kind), shown[0] != '\0' ? shown :
			"(the download itself)");
		HtmxNode *table;
		HtmxTbody *body;

		ADD(card, heading(3, head));
		if (g_strcmp0(kind, "dvd") != 0) {
			ADD(card, axis_web_storage_text("help", g_strcmp0(kind, "bluray") == 0 ?
				axis_disc_kind_refusal(AXIS_DISC_KIND_BLURAY) : axis_disc_kind_refusal(AXIS_DISC_KIND_IMAGE)));
			continue;
		}
		if (json_object_has_member(d, "problem") && !json_object_get_null_member(d, "problem"))
			ADD(card, axis_web_storage_text("help", json_object_get_string_member_with_default(d, "problem", "")));
		if (json_object_get_boolean_member_with_default(d, "scrambled", FALSE))
			ADD(card, axis_web_storage_text("help", "Its VOB files are encrypted (CSS): Axis does not decrypt discs."));
		if (titles == NULL || json_array_get_length(titles) == 0)
			continue;
		table = axis_web_table_new("import-disc-titles", columns);
		body = htmx_tbody_new();
		for (k = 0; k < json_array_get_length(titles); k++) {
			JsonObject *t = json_array_get_object_element(titles, k);
			guint number = (guint)json_object_get_int_member_with_default(t, "number", 0);
			const AxisImportDiscTitleInfo *row = NULL;
			g_autofree gchar *label = g_strdup_printf("Title %u", number);
			g_autofree gchar *runs = minutes_text(json_object_get_int_member_with_default(t, "duration_ms", 0));
			gint64 parts = json_object_get_int_member_with_default(t, "parts", 0);
			gint64 chapters = json_object_get_int_member_with_default(t, "chapters", 0);
			g_autofree gchar *detail = g_strdup_printf("%" G_GINT64_FORMAT " part%s, %" G_GINT64_FORMAT " chapter%s",
				parts, parts == 1 ? "" : "s", chapters, chapters == 1 ? "" : "s");
			HtmxTr *tr = htmx_tr_new();
			HtmxTd *name = htmx_td_new();
			HtmxTd *state = htmx_td_new();
			HtmxSpan *small = htmx_span_new();
			guint r;

			for (r = 0; info->disc_titles != NULL && r < info->disc_titles->len; r++) {
				const AxisImportDiscTitleInfo *candidate = g_ptr_array_index(info->disc_titles, r);

				if (candidate->title == number && g_strcmp0(candidate->folder, folder) == 0)
					row = candidate;
			}
			htmx_node_set_text_content(HTMX_NODE(name), label);
			/* The state has its reason and its checks under it: on a phone
			 * it takes a line of its own (axis.css). */
			htmx_element_add_class(HTMX_ELEMENT(state), "state-detail");
			htmx_element_add_class(HTMX_ELEMENT(small), "range-detail");
			htmx_node_set_text_content(HTMX_NODE(small), detail);
			ADD(name, small);
			ADD(tr, name);
			ADD(tr, cell_text(runs));
			ADD(tr, cell_text(json_object_get_string_member_with_default(t, "streams", "")));
			if (json_object_has_member(t, "refusal") && !json_object_get_null_member(t, "refusal")) {
				ADD(state, axis_web_browser_badge("Cannot be assembled", "badge-warn"));
				ADD(state, axis_web_storage_text("range-detail", json_object_get_string_member_with_default(t, "refusal",
					"")));
			} else if (row != NULL) {
				ADD(state, axis_web_browser_badge(disc_state_words(row), g_strcmp0(row->state, "failed") == 0 ?
					"badge-failed" : g_strcmp0(row->state, "placed") == 0 ? "badge-succeeded" : "badge-note"));
				if (row->worker != NULL && g_strcmp0(row->state, "queued") == 0) {
					g_autofree gchar *where = g_strdup_printf("Worker %s", row->worker);

					ADD(state, axis_web_storage_text("range-detail", where));
				}
				if (row->reason != NULL)
					ADD(state, axis_web_storage_text("range-detail", row->reason));
				if (row->checks != NULL)
					ADD(state, checks_list(row->checks));
				if (row->placed_name != NULL) {
					const gchar *work_name = NULL;
					g_autofree gchar *as = axis_library_name_display(row->placed_name);
					g_autofree gchar *line = NULL;

					/* The download is the disc folder itself
					 * (disc-download-is-the-disc). */
					if (axis_import_disc_work_path(row->placed_name, &work_name))
						line = g_strdup_printf("In the work area of the download's disk as %s: the download is the disc "
							"folder itself, and Axis writes nothing inside a disc folder, so the import takes the file "
							"from there.", work_name);
					else
						line = g_strdup_printf("In the download as %s.", as);
					ADD(state, axis_web_storage_text("range-detail", line));
				}
			}
			ADD(tr, state);
			ADD(body, tr);
		}
		ADD(table, body);
		ADD(card, table);

		/* Choosing: one title for a movie, several for a series. */
		if (admin && open && !busy && !json_object_get_boolean_member_with_default(d, "scrambled", FALSE)) {
			g_autofree gchar *href = g_strdup_printf("/imports/%" G_GINT64_FORMAT "/disc", info->id);
			HtmxNode *form = axis_web_auth_post_form(request, href);

			htmx_element_add_class(HTMX_ELEMENT(form), "film-form");
			{
				g_autofree gchar *index = g_strdup_printf("%u", i);

				ADD(form, axis_web_auth_hidden("disc", index));
			}
			if (series) {
				ADD(form, axis_web_auth_hidden("action", "titles"));
				for (k = 0; k < json_array_get_length(titles); k++) {
					JsonObject *t = json_array_get_object_element(titles, k);
					guint number = (guint)json_object_get_int_member_with_default(t, "number", 0);
					g_autofree gchar *field = g_strdup_printf("title-%u", number);
					g_autofree gchar *id = g_strdup_printf("import-disc-%u-%u", i, number);
					g_autofree gchar *line = title_line(t);
					g_autofree gchar *label = g_strdup_printf("Title %u: %s", number, line);

					if (json_object_has_member(t, "refusal") && !json_object_get_null_member(t, "refusal"))
						continue;
					ADD(form, axis_web_storage_checkbox(id, label, field, FALSE));
				}
				ADD(form, axis_web_auth_button("Assemble these titles", "button-primary"));
			} else {
				HtmxDiv *field = htmx_div_new();
				HtmxLabel *label = htmx_label_new_for("import-disc-title");
				HtmxSelect *select = htmx_select_new_with_name("title");

				htmx_element_add_class(HTMX_ELEMENT(field), "field");
				htmx_element_add_class(HTMX_ELEMENT(field), "field-wide");
				htmx_node_set_text_content(HTMX_NODE(label), "The title that is the film");
				htmx_element_set_id(HTMX_ELEMENT(select), "import-disc-title");
				for (k = 0; k < json_array_get_length(titles); k++) {
					JsonObject *t = json_array_get_object_element(titles, k);
					guint number = (guint)json_object_get_int_member_with_default(t, "number", 0);
					g_autofree gchar *value = g_strdup_printf("%u", number);
					g_autofree gchar *line = title_line(t);
					g_autofree gchar *shown_title = g_strdup_printf("Title %u: %s", number, line);

					if (json_object_has_member(t, "refusal") && !json_object_get_null_member(t, "refusal"))
						continue;
					ADD(select, htmx_option_new_with_value(value, shown_title));
				}
				ADD(field, label);
				ADD(field, select);
				ADD(form, axis_web_auth_hidden("action", "title"));
				ADD(form, field);
				ADD(form, axis_web_auth_button("Assemble this title and import it", "button-primary"));
			}
			ADD(card, form);
		}
	}

	/* Imported: the file is the DVD's MPEG-2, and large.  A title whose
	 * frames repeat a timestamp at a join is not one a conversion takes: it
	 * is not offered. */
	if (placed && g_strcmp0(info->state, "imported") == 0 && repeated > 0) {
		ADD(card, axis_web_storage_text("help", repeated == 1 && !series ? "The imported file was assembled from a "
			"DVD: it is the disc's MPEG-2 picture, copied, and large. Where the disc's pieces were joined, some of its "
			"frames have the same timestamp as the frame before, or one step earlier (check 3 above counts them). A "
			"conversion's check refuses such a file, so Axis does not convert it yet: it is listed as not eligible "
			"(Repeated timestamps from a DVD)." : "The imported files were assembled from a DVD: each is the disc's "
			"MPEG-2 picture, copied, and large. In a file whose check 3 above counts frames with the same timestamp as "
			"the frame before, or one step earlier, where the disc's pieces were joined, a conversion's check refuses "
			"it, so Axis does not convert that file yet: it is listed as not eligible (Repeated timestamps from a "
			"DVD)."));
	} else if (placed && g_strcmp0(info->state, "imported") == 0) {
		HtmxNode *line = axis_web_storage_text("help", "The imported file was assembled from a DVD: it is the disc's "
			"MPEG-2 picture, copied, and large. A conversion profile can make it smaller, as for any file of the "
			"library, unless its picture is interlaced, as many DVDs' are: conversions do not deinterlace yet, so such "
			"a file is listed as not eligible (Interlaced). ");

		ADD(line, text_link("/conversions", "Conversions"));
		ADD(card, line);
	}
	return card;
}

/* "Assemble this title", "Assemble these titles", "Assemble on this
 * server". */
typedef struct
{
	gint64   id;
	gchar   *action;
	guint    disc;
	GArray  *titles;
	gchar   *user;
	GError  *error;
} DiscWork;

static void
disc_work_free(gpointer data)
{
	DiscWork *work = data;

	g_free(work->action);
	g_array_unref(work->titles);
	g_free(work->user);
	g_clear_error(&work->error);
	g_free(work);
}

static void
disc_run(
	AxisWebImports *self,
	gpointer        data
){
	DiscWork *work = data;
	g_autoptr(AxisImportInfo) info = NULL;
	g_autoptr(JsonParser) parser = json_parser_new();
	JsonArray *discs;
	JsonObject *d;

	if (!axis_import_get(self->import, work->id, &info, &work->error))
		return;
	discs = discs_of(info, parser);
	d = discs != NULL && work->disc < json_array_get_length(discs) ? json_array_get_object_element(discs, work->disc) :
		NULL;
	if (d == NULL) {
		g_set_error_literal(&work->error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_REFUSED, "That disc is not in this "
			"import's download any more.");
		return;
	}
	axis_import_disc_choose(self->import, work->id, json_object_get_string_member_with_default(d, "folder", ""),
		(const guint *)work->titles->data, work->titles->len, work->user, &work->error);
}

static HtmxResponse *
disc_done(
	AxisWebImports *self,
	HtmxRequest    *request,
	gpointer        data
){
	DiscWork *work = data;
	g_autofree gchar *location = g_strdup_printf("/imports/%" G_GINT64_FORMAT, work->id);

	(void)self;
	if (work->error != NULL) {
		if (work->error->domain != AXIS_IMPORT_ERROR)
			return axis_web_internal_error(request, work->error);
		return axis_web_error_respond(request, work->error->code == AXIS_IMPORT_ERROR_NOT_FOUND ? 404 : 409, "Not done",
			work->error->message);
	}
	axis_web_storage_audit(request, "import %" G_GINT64_FORMAT " disc %s", work->id, work->action);
	return axis_web_place_redirect(request, location, "disc_title",
		"import-disc");
}

static HtmxResponse *
handle_disc(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	DiscWork *work;
	gint64 id = axis_web_storage_param_id(params);
	const gchar *action = htmx_request_get_form_value(request, "action");
	guint64 disc = 0;
	guint64 value = 0;
	guint n;

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is no such import.");
	if (g_strcmp0(action, "title") != 0 && g_strcmp0(action, "titles") != 0)
		return axis_web_error_respond(request, 400, "Not done", "Choose what to do.");
	if (!axis_web_storage_form_u64(request, "disc", &disc) || disc >= AXIS_IMPORT_DISC_CAP)
		return axis_web_error_respond(request, 400, "Not done", "Choose a disc.");
	work = g_new0(DiscWork, 1);
	work->id = id;
	work->action = g_strdup(action);
	work->disc = (guint)disc;
	work->titles = g_array_new(FALSE, FALSE, sizeof(guint));
	work->user = g_strdup(axis_web_request_get_username(request));
	if (g_strcmp0(action, "title") == 0) {
		if (!axis_web_storage_form_u64(request, "title", &value) || value < 1 || value > 99) {
			disc_work_free(work);
			return axis_web_error_respond(request, 400, "Not done", "Choose a title.");
		}
		n = (guint)value;
		g_array_append_val(work->titles, n);
	} else if (g_strcmp0(action, "titles") == 0) {
		for (n = 1; n <= 99; n++) {
			g_autofree gchar *field = g_strdup_printf("title-%u", n);

			if (axis_web_storage_form_yes(request, field))
				g_array_append_val(work->titles, n);
		}
		if (work->titles->len == 0) {
			disc_work_free(work);
			return axis_web_error_respond(request, 400, "Not done", "Tick the titles to assemble.");
		}
	}
	return axis_web_imports_dispatch(user_data, request, disc_run, disc_done, work, disc_work_free);
}

/* What blocks it, and whether "import anyway" may override all of it: the
 * rule axis_import_act() applies (every blocker the import recorded can be
 * overridden, and there is one), so that the button is offered exactly when
 * it works.  Judged by the import's own blockers and not by its files'
 * roles: a series import's files carry no role "film", and its button was
 * never shown. */
static gboolean
overridable(const AxisImportInfo *info)
{
	guint i;

	if (info->blockers == NULL || info->blockers->len == 0)
		return FALSE;
	for (i = 0; i < info->blockers->len; i++) {
		const AxisImportReason *reason = g_ptr_array_index(info->blockers, i);

		if (!reason->overridable)
			return FALSE;
	}
	/* The reasons with no file (several films, no video) are never. */
	return g_strcmp0(info->reason, "several") != 0 && g_strcmp0(info->reason, "no_video") != 0 &&
		g_strcmp0(info->reason, "archive") != 0 && g_strcmp0(info->reason, "multi_part") != 0 &&
		g_strcmp0(info->reason, "hardlink_only") != 0 && g_strcmp0(info->reason, "name_taken") != 0 &&
		g_strcmp0(info->reason, "place_failed") != 0 && g_strcmp0(info->reason, "inside_root") != 0;
}

/* Whether an import's page offers "Import anyway": the one rule for its
 * button and for "Import the selected anyway" on the Imports page. */
static gboolean
anyway_offered(const AxisImportInfo *info)
{
	return g_strcmp0(info->state, "blocked") == 0 && overridable(info);
}

static HtmxNode *
act_form(
	HtmxRequest *request,
	gint64       id,
	const gchar *action,
	const gchar *label,
	const gchar *css
){
	g_autofree gchar *href = g_strdup_printf("/imports/%" G_GINT64_FORMAT "/act", id);
	HtmxNode *form = axis_web_auth_post_form(request, href);

	htmx_element_add_class(HTMX_ELEMENT(form), "film-button");
	ADD(form, axis_web_auth_hidden("action", action));
	ADD(form, axis_web_auth_button(label, css));
	return form;
}

/* The way to the confirmation of the deletion (a link: the confirmation
 * writes nothing, and the deletion is its post): one button and one sentence
 * for each choice.  For a release that can be blocked and is not, "Block this
 * release and delete its files" and "Delete its files only"; for one already
 * on the blocklist, only "Delete its files"; for an import with no grab,
 * "Delete this download" as before. */
static HtmxNode *
delete_choice(
	gint64       id,
	gboolean     block,
	const gchar *label,
	const gchar *sentence,
	const gchar *css
){
	g_autofree gchar *href = axis_web_imports_delete_path(id, block);
	HtmxDiv *choice = htmx_div_new();
	HtmxA *link = htmx_a_new_with_href(href);

	htmx_element_add_class(HTMX_ELEMENT(choice), "film-actions");
	htmx_element_add_class(HTMX_ELEMENT(link), "button");
	htmx_element_add_class(HTMX_ELEMENT(link), css);
	htmx_node_set_text_content(HTMX_NODE(link), label);
	ADD(choice, link);
	ADD(choice, axis_web_storage_text("help", sentence));
	return HTMX_NODE(choice);
}

static HtmxNode *
delete_choices(
	const AxisImportInfo       *info,
	const AxisImportBlockState *block
){
	HtmxDiv *box = htmx_div_new();

	htmx_element_set_id(HTMX_ELEMENT(box), "import-delete-choices");
	if (!block->has_grab) {
		ADD(box, delete_choice(info->id, FALSE, "Delete this download", "Deletes the download's files. No release is "
			"blocked: this import did not come from a search.", "button-danger"));
	} else if (block->blocked) {
		ADD(box, delete_choice(info->id, FALSE, "Delete its files", "This release is already on the blocklist; this "
			"only deletes its files.", "button-danger"));
	} else {
		ADD(box, delete_choice(info->id, TRUE, "Block this release and delete its files", "The release goes on the "
			"blocklist, the download client removes the download with its files, and Axis searches again.",
			"button-danger"));
		ADD(box, delete_choice(info->id, FALSE, "Delete its files only", "The release is not blocked, so a later search "
			"may take it again.", "button-danger"));
	}
	return HTMX_NODE(box);
}

static HtmxNode *
actions_card(
	HtmxRequest          *request,
	const AxisImportInfo *info,
	GPtrArray            *choices,
	const AxisImportBlockState *block,
	AxisWebNotice        *placed
){
	HtmxNode *card = axis_web_storage_card("Ways to resolve this import");
	g_autofree gchar *href = g_strdup_printf("/imports/%" G_GINT64_FORMAT "/act", info->id);
	gboolean blocked = g_strcmp0(info->state, "blocked") == 0;
	guint videos = 0;
	guint i;

	htmx_element_set_id(HTMX_ELEMENT(card), "import-actions");
	axis_web_notice_put(placed, card, "import-actions");
	htmx_element_add_class(HTMX_ELEMENT(card), "import-actions");
	if (anyway_offered(info)) {
		HtmxNode *form = axis_web_auth_post_form(request, href);

		htmx_element_add_class(HTMX_ELEMENT(form), "film-form");
		/* (A book's import, add-books-module: only what the file says of
		 * itself is ever overridden.) */
		if (g_strcmp0(info->module, "books") == 0)
			ADD(card, axis_web_storage_text("help", "Import anyway: what the file says of itself is not the book (its "
				"title and authors, its language or its ISBN). If you know it is the right book, import it: what you "
				"override is recorded with your name. A file locked by DRM, one Axis cannot read, a disk that is away "
				"or read-only, or a path outside a known disk is never overridden."));
		else
			ADD(card, axis_web_storage_text("help", "Import anyway: the name, the runtime, the quality or the audio "
				"language check said no (or the file could not be read). If you know it is the right movie (or the "
				"right episodes), and you want it with the audio it has, import it: it is filed as it is, and what you "
				"override is recorded with your name. A disk that is away or read-only, a copy that does not verify, or "
				"a path outside a known disk is never overridden."));
		ADD(form, axis_web_auth_hidden("action", "import_anyway"));
		ADD(form, axis_web_storage_checkbox("import-anyway-confirm", g_strcmp0(info->module, "tv") == 0 ?
			"I checked: these are its episodes" : g_strcmp0(info->module, "books") == 0 ? "I checked: it is this book" :
			"I checked: it is this movie", "confirm", TRUE));
		ADD(form, axis_web_auth_button("Import anyway", "button-primary"));
		ADD(card, form);
	}
	for (i = 0; info->files != NULL && i < info->files->len; i++) {
		const AxisImportFileInfo *file = g_ptr_array_index(info->files, i);

		/* (A disc's VOB is never offered as the film: its titles are.  A
		 * book's import offers its book files.) */
		if ((g_strcmp0(file->kind, "video") == 0 || g_strcmp0(file->kind, "book") == 0) && !file_is_disc(file))
			videos++;
	}
	if (blocked && videos > 0) {
		HtmxNode *form = axis_web_auth_post_form(request, href);
		HtmxDiv *field = htmx_div_new();
		HtmxLabel *label = htmx_label_new_for("import-choose");
		HtmxSelect *select = htmx_select_new_with_name("position");

		htmx_element_add_class(HTMX_ELEMENT(form), "film-form");
		htmx_element_add_class(HTMX_ELEMENT(field), "field");
		htmx_element_add_class(HTMX_ELEMENT(field), "field-wide");
		htmx_node_set_text_content(HTMX_NODE(label), "The file to import");
		htmx_element_set_id(HTMX_ELEMENT(select), "import-choose");
		for (i = 0; i < info->files->len; i++) {
			const AxisImportFileInfo *file = g_ptr_array_index(info->files, i);
			g_autofree gchar *value = NULL;
			g_autofree gchar *shown = NULL;
			HtmxOption *option;

			if ((g_strcmp0(file->kind, "video") != 0 && g_strcmp0(file->kind, "book") != 0) || file_is_disc(file))
				continue;
			value = g_strdup_printf("%d", file->position);
			shown = axis_library_name_display(file->path[0] != '\0' ? file->path : info->source_path);
			option = htmx_option_new_with_value(value, shown);
			ADD(select, option);
		}
		ADD(field, label);
		ADD(field, select);
		ADD(form, axis_web_auth_hidden("action", "choose_file"));
		ADD(form, field);
		/* The card's main button is its first way: Import anyway, when it is
		 * offered (a card has at most one main button). */
		ADD(form, axis_web_auth_button("Import this file", anyway_offered(info) ? NULL : "button-primary"));
		ADD(card, form);
	}
	if (choices != NULL && choices->len > 1) {
		HtmxNode *form = axis_web_auth_post_form(request, href);
		HtmxDiv *field = htmx_div_new();
		HtmxLabel *label = htmx_label_new_for("import-assign");
		HtmxSelect *select = htmx_select_new_with_name("owner");

		htmx_element_add_class(HTMX_ELEMENT(form), "film-form");
		htmx_element_add_class(HTMX_ELEMENT(field), "field");
		htmx_element_add_class(HTMX_ELEMENT(field), "field-wide");
		htmx_node_set_text_content(HTMX_NODE(label), g_strcmp0(info->module, "tv") == 0 ?
			"It is another series" : "It is another movie");
		htmx_element_set_id(HTMX_ELEMENT(select), "import-assign");
		for (i = 0; i < choices->len && i < 2000; i++) {
			const AxisImportChoice *choice = g_ptr_array_index(choices, i);
			g_autofree gchar *value = NULL;

			if (choice->owner_id == info->owner_id)
				continue;
			value = g_strdup_printf("%" G_GINT64_FORMAT, choice->owner_id);
			ADD(select, htmx_option_new_with_value(value, choice->label));
		}
		ADD(field, label);
		ADD(field, select);
		ADD(form, axis_web_auth_hidden("action", "assign"));
		ADD(form, field);
		ADD(form, axis_web_auth_button(g_strcmp0(info->module, "tv") == 0 ? "Import it for that series" :
			"Import it for that movie", NULL));
		ADD(card, form);
	}
	{
		HtmxDiv *row = htmx_div_new();

		htmx_element_add_class(HTMX_ELEMENT(row), "film-actions");
		ADD(row, act_form(request, info->id, "retry", "Retry this import", NULL));
		ADD(row, act_form(request, info->id, "dismiss", "Dismiss this import (the download stays where it is)",
			"button-danger"));
		ADD(card, row);
		/* Only for what a download of Axis's brought: a folder a person
		 * named is theirs, and the Leftovers page is where it can go. */
		if (info->download_id > 0)
			ADD(card, delete_choices(info, block));
	}
	return card;
}

static HtmxNode *
recycled_card(
	AxisWebImports       *self,
	const AxisImportInfo *info
){
	static const AxisWebColumn columns[] = {
		{ "Replaced file", AXIS_WEB_COL_NAME },
		{ "Size", AXIS_WEB_COL_SIZE },
		{ "State", AXIS_WEB_COL_STATE },
		{ "Removed after", AXIS_WEB_COL_DATE },
		{ NULL, 0 }
	};
	HtmxNode *card = axis_web_storage_card("Replaced files in the recycle folder");
	HtmxNode *table = axis_web_table_new("import-recycled", columns);
	HtmxTbody *body = htmx_tbody_new();
	guint i;

	ADD(card, axis_web_storage_text("help", "The files this upgrade replaced, kept in .axis-recycle at the top of "
		"their disk for the time set in \"Keep replaced files for\" (Settings, Imports; import.recycle_retention), so "
		"that you can put one back by hand."));
	for (i = 0; i < info->recycled->len; i++) {
		const AxisImportRecycledInfo *item = g_ptr_array_index(info->recycled, i);
		g_autofree gchar *size = axis_size_format((guint64)MAX(item->size, 0));
		HtmxTr *row = htmx_tr_new();
		HtmxTd *name = htmx_td_new();

		ADD(name, axis_web_browser_name_node(item->original_path));
		if (item->recycle_path != NULL) {
			HtmxSpan *where = htmx_span_new();
			g_autofree gchar *shown = axis_library_name_display(item->recycle_path);
			g_autofree gchar *text = g_strdup_printf("Now %s", shown);

			htmx_element_add_class(HTMX_ELEMENT(where), "range-detail");
			htmx_node_set_text_content(HTMX_NODE(where), text);
			ADD(name, where);
		}
		ADD(row, name);
		ADD(row, cell_text(size));
		ADD(row, cell_node(axis_web_browser_badge(g_strcmp0(item->state, "kept") == 0 ? "Kept" :
			g_strcmp0(item->state, "removed") == 0 ? "Removed" : g_strcmp0(item->state, "moving") == 0 ? "Moving" :
			g_strcmp0(item->state, "gone") == 0 ? "Gone" : "Left alone", g_strcmp0(item->state, "kept") == 0 ?
			"badge-note" : "badge-warn")));
		if (g_strcmp0(item->state, "kept") == 0) {
			/* Due and still here: say what holds the deletion back. */
			g_autofree gchar *wait = axis_web_storage_removal_wait_note(axis_import_get_storage(self->import),
				info->dest_volume_id, item->remove_after_us);

			if (wait != NULL) {
				g_autofree gchar *when = axis_web_format_time(item->remove_after_us, "");
				HtmxTd *due = htmx_td_new();
				HtmxSpan *why = htmx_span_new();

				htmx_node_set_text_content(HTMX_NODE(due), when);
				htmx_element_add_class(HTMX_ELEMENT(why), "range-detail");
				htmx_node_set_text_content(HTMX_NODE(why), wait);
				ADD(due, why);
				ADD(row, due);
			} else {
				ADD(row, cell_time(item->remove_after_us));
			}
		} else {
			ADD(row, cell_time(item->remove_after_us));
		}
		ADD(body, row);
	}
	ADD(table, body);
	ADD(card, table);
	return card;
}

static HtmxNode *
actions_history(const AxisImportInfo *info)
{
	HtmxNode *card = axis_web_storage_card("What people did");
	HtmxUl *list = htmx_ul_new();
	guint i;

	htmx_element_add_class(HTMX_ELEMENT(list), "release-reasons");
	for (i = 0; i < info->actions->len; i++) {
		const AxisImportActionInfo *action = g_ptr_array_index(info->actions, i);
		g_autofree gchar *when = axis_web_format_time(action->created_us, "");
		g_autofree gchar *text = g_strdup_printf("%s, %s: %s", when, action->by_user, action->text != NULL ?
			action->text : action->action);
		HtmxLi *item = htmx_li_new();

		htmx_node_set_text_content(HTMX_NODE(item), text);
		ADD(list, item);
	}
	ADD(card, list);
	return card;
}

static HtmxResponse *
import_done(
	AxisWebImports *self,
	HtmxRequest    *request,
	gpointer        data
){
	ImportWork *work = data;
	const AxisImportInfo *info = work->info;
	g_autoptr(HtmxDiv) content = NULL;
	g_autofree gchar *source = NULL;
	g_autofree gchar *where = NULL;
	g_autofree gchar *notice = import_done_message(work->done);
	HtmxNode *facts;
	HtmxDiv *line;
	HtmxNode *card;
	AxisWebNotice placed;

	if (g_error_matches(work->error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_NOT_FOUND))
		return axis_web_error_respond(request, 404, "Not found", "There is no such import.");
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	content = htmx_div_new();
	{
		HtmxHeading *h1 = htmx_h1_new();
		HtmxBdi *bdi = htmx_bdi_new();

		htmx_node_set_text_content(HTMX_NODE(bdi), info->title_label);
		ADD(h1, bdi);
		ADD(content, h1);
	}
	axis_web_notice_begin(&placed, request, FALSE, g_strdup(notice), HTMX_NODE(content));
	line = htmx_div_new();
	htmx_element_add_class(HTMX_ELEMENT(line), "film-state-line");
	htmx_element_add_class(HTMX_ELEMENT(line), "import-state");
	ADD(line, state_badge(info));
	if (info->reason_text != NULL)
		ADD(line, axis_web_storage_text("film-reason", info->reason_text));
	ADD(content, line);
	/* What its job is doing now (add-activity-feedback). */
	ADD(content, import_line(work));
	/* Whether its release is on the blocklist: said plainly, so that "delete
	 * its files" is never read as a block. */
	{
		g_autofree gchar *sentence = axis_web_imports_block_sentence(&work->block, info->title_label);
		HtmxNode *blocked = axis_web_storage_text("import-blocklist", sentence);

		htmx_element_set_id(HTMX_ELEMENT(blocked), "import-blocklist");
		ADD(content, blocked);
	}
	if (g_strcmp0(info->state, "waiting") == 0 || g_strcmp0(info->state, "blocked") == 0) {
		HtmxNode *ro = read_only_notice(self);

		if (ro != NULL)
			ADD(content, ro);
	}

	card = axis_web_storage_card("About this import");
	facts = axis_web_browser_facts_new();
	if (info->title_id > 0) {
		g_autofree gchar *href = g_strdup_printf("/title/%" G_GINT64_FORMAT, info->title_id);

		axis_web_browser_fact_node(facts, "Imported for", text_link(href, info->title_label));
	}
	source = g_strdup_printf("%s: %s", info->source_volume != NULL ? info->source_volume : "a disk no longer known",
		info->source_path);
	axis_web_browser_fact_node(facts, "From", axis_web_breakable(source));
	if (info->release_name != NULL)
		axis_web_browser_fact_node(facts, "Release", axis_web_breakable(info->release_name));
	where = destination_text(info);
	if (where != NULL)
		axis_web_browser_fact(facts, g_strcmp0(info->state, "imported") == 0 ? "Placed in" : "Goes to", where);
	else if (info->root_name != NULL)
		axis_web_browser_fact(facts, "Goes to", info->root_name);
	if (info->mode_text != NULL)
		axis_web_browser_fact(facts, "How", info->mode_text);
	if (info->quality_text != NULL)
		axis_web_browser_fact(facts, "Quality", info->quality_text);
	if (info->upgrade)
		axis_web_browser_fact(facts, "Upgrade", info->n_recycled > 0 ? "Yes: the file it replaced is in the recycle "
			"folder." : "Yes");
	if (info->override_by != NULL) {
		g_autofree gchar *codes = override_codes_text(info->override_codes);
		g_autofree gchar *text = g_strdup_printf("%s, overriding: %s", info->override_by, codes);

		axis_web_browser_fact(facts, "Imported anyway by", text);
	}
	if (info->client_removal != NULL) {
		gboolean usenet = g_strcmp0(info->protocol, "usenet") == 0;

		axis_web_browser_fact(facts, "At the download client",
			info->client_removal_text != NULL ? info->client_removal_text :
			g_strcmp0(info->client_removal, "kept") == 0 ? (usenet || g_strcmp0(info->protocol, "soulseek") == 0 ?
			"Left with its client." :
			"Left with its client (a torrent is left seeding).") :
			g_strcmp0(info->client_removal, "done") == 0 ? (usenet ? "The job was removed from its client." :
			"Removed from its client with its downloaded files.") :
			g_strcmp0(info->client_removal, "gone") == 0 ? "It was already gone from its client: something else removed "
			"it, and the client deleted none of its files." :
			usenet ? "To be removed from its client." : "To be removed from its client with its downloaded files.");
	}
	/* What SABnzbd keeps of a Usenet job, or what a torrent gone from its
	 * client left: what Axis did about it. */
	if (info->folder_removal != NULL) {
		gboolean usenet = g_strcmp0(info->protocol, "usenet") == 0;

		axis_web_browser_fact(facts, usenet ? "Folder at the download client" : "Files left at the download client",
			info->folder_removal_text != NULL ? info->folder_removal_text :
			g_strcmp0(info->folder_removal, "done") == 0 ? "Deleted, with everything the client left in it." :
			g_strcmp0(info->folder_removal, "gone") == 0 ? "It was already gone." :
			!usenet ? "To be looked at: the torrent is gone from its client, and what it left is deleted when every "
			"rule allows it." :
			g_strcmp0(info->client_removal, "done") == 0 || g_strcmp0(info->client_removal, "gone") == 0 ?
			"To be deleted, with everything the client left in it." :
			"Deleted once its client has removed the job (the client keeps a finished job's folder).");
	}
	if (info->requested_by != NULL)
		axis_web_browser_fact(facts, "Opened by", info->requested_by);
	{
		g_autofree gchar *created = axis_web_format_time(info->created_us, "");

		axis_web_browser_fact(facts, "Opened", created);
	}
	if (info->finished_us > 0) {
		g_autofree gchar *finished = axis_web_format_time(info->finished_us, "");

		axis_web_browser_fact(facts, "Finished", finished);
	}
	ADD(card, facts);
	ADD(content, card);

	/* Assign by hand: for an import a person must decide, or one that ended
	 * partly imported, once its video files were read; and (by-hand) a
	 * series' import that ended imported with files left where they were. */
	if (axis_web_request_is_admin(request) && axis_import_assign_offered(self->import, info)) {
		g_autofree gchar *href = g_strdup_printf("/imports/%" G_GINT64_FORMAT "/assign", info->id);

		card = axis_web_storage_card("Assign by hand");
		htmx_element_set_id(HTMX_ELEMENT(card), "import-assign-card");
		if (g_strcmp0(info->state, "imported") == 0)
			ADD(card, axis_web_storage_text("help", "This import placed what it could read, and left the other video "
				"files where they were, each with its reason. When one of them is an episode of the series, say "
				"which: Axis imports that file as you said, without judging its name, and leaves the rest alone. "
				"What this import placed stays. Nothing in the library is replaced without a tick for that file."));
		else
			ADD(card, axis_web_storage_text("help", g_strcmp0(info->module, "tv") == 0 ?
				"When Axis cannot tell what the files are, or reads them wrongly, say it yourself: which episodes each "
				"video file holds. Axis imports those files as you said, without judging their names, and leaves the "
				"others alone. Nothing in the library is replaced without a tick for that file." :
				"When Axis cannot tell which file is the movie, or reads its name as another movie, say it yourself. "
				"Axis imports that file as this movie, without judging its name, and leaves the others alone. Nothing "
				"in the library is replaced without a tick for that file."));
		ADD(card, axis_web_browser_link(href, "Assign by hand"));
		ADD(content, card);
	}
	if (axis_web_request_is_admin(request) &&
	    (g_strcmp0(info->state, "blocked") == 0 || g_strcmp0(info->state, "waiting") == 0))
		ADD(content, actions_card(request, info, work->choices, &work->block, &placed));
	/* An album that has every song, and a person's own grab of it: these files
	 * may take the place of the album's, by their press on the next page alone.
	 * Apart from the rest, and never filled: it takes the album's files away. */
	if (axis_web_request_is_admin(request) && work->replace != NULL) {
		card = axis_web_storage_card("Use these files for the album");
		htmx_element_set_id(HTMX_ELEMENT(card), "import-replace-card");
		ADD(card, axis_web_storage_text("help", work->replace->text));
		if (work->replace->href != NULL) {
			AxisWebActionRow *row = axis_web_action_row_new(request);

			axis_web_action_row_link(row, AXIS_WEB_ACTION_DANGER, work->replace->href, work->replace->label);
			ADD(card, axis_web_action_row_end(row));
		}
		ADD(content, card);
	}
	/* A fake release: the client removes the download with its files (asked
	 * again if it does not); while they are still on the disk they can be
	 * deleted here, and the release is on the blocklist already. */
	if (axis_web_request_is_admin(request) && work->fake_files != 0) {
		card = axis_web_storage_card(work->fake_files > 0 ? "Delete the files of this download" :
			"The files of this download");
		htmx_element_set_id(HTMX_ELEMENT(card), "import-delete-card");
		if (work->fake_files > 0) {
			ADD(card, delete_choices(info, &work->block));
		} else {
			ADD(card, axis_web_storage_text("help", "The files of this download are gone: there is nothing left to "
				"delete."));
		}
		ADD(content, card);
	}
	/* A partly imported one has no card of actions; its download can be
	 * deleted all the same (what it placed stays). */
	if (axis_web_request_is_admin(request) && g_strcmp0(info->state, "partial") == 0 && info->download_id > 0) {
		card = axis_web_storage_card("Delete the rest of this download");
		htmx_element_set_id(HTMX_ELEMENT(card), "import-delete-card");
		ADD(card, axis_web_storage_text("help", "When the files that were not imported are not wanted, delete the "
			"download, on the disk and at its client. The files this import placed in the library stay. A page shows "
			"what would go before anything is deleted."));
		ADD(card, delete_choices(info, &work->block));
		ADD(content, card);
	}
	{
		HtmxNode *disc = disc_card(self, request, info);

		if (disc != NULL) {
			axis_web_notice_put(&placed, disc, "import-disc");
			ADD(content, disc);
		}
	}
	ADD(content, files_card(self, request, info));
	if (info->recycled != NULL && info->recycled->len > 0)
		ADD(content, recycled_card(self, info));
	if (info->actions != NULL && info->actions->len > 0)
		ADD(content, actions_history(info));
	ADD(content, axis_web_browser_link("/imports", "All imports"));
	axis_web_notice_end(&placed);
	return axis_web_page_respond(request, info->title_label, HTMX_NODE(content));
}

static HtmxResponse *
handle_import(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	ImportWork *work;
	gint64 id = axis_web_storage_param_id(params);

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is no such import.");
	work = g_new0(ImportWork, 1);
	work->id = id;
	work->done = g_strdup(htmx_request_get_query_param(request, "done"));
	return axis_web_imports_dispatch(user_data, request, import_run, import_done, work, import_work_free);
}

/* ── Acting ─────────────────────────────────────────────────────── */

typedef struct
{
	gint64            id;
	AxisImportAction  action;
	gint              position;
	gint64            owner_id;
	gchar            *user;
	gint64            opened;
	GError           *error;
} ActWork;

static void
act_work_free(gpointer data)
{
	ActWork *work = data;

	g_free(work->user);
	g_clear_error(&work->error);
	g_free(work);
}

static void
act_run(
	AxisWebImports *self,
	gpointer        data
){
	ActWork *work = data;

	axis_import_act(self->import, work->id, work->action, work->position, work->owner_id, work->user,
		&work->opened, &work->error);
}

static HtmxResponse *
act_done(
	AxisWebImports *self,
	HtmxRequest    *request,
	gpointer        data
){
	ActWork *work = data;
	g_autofree gchar *location = NULL;

	/* Asked again while it waits for its turn: nothing new, said there. */
	if (g_error_matches(work->error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_IN_HAND)) {
		location = g_strdup_printf("/imports/%" G_GINT64_FORMAT, work->id);
		return axis_web_place_redirect(request, location, "already_queued", "import-actions");
	}
	if (work->error != NULL) {
		guint status;

		if (work->error->domain != AXIS_IMPORT_ERROR)
			return axis_web_internal_error(request, work->error);
		status = work->error->code == AXIS_IMPORT_ERROR_NOT_FOUND ? 404 :
			work->error->code == AXIS_IMPORT_ERROR_INVALID ? 400 : 409;
		return axis_web_error_respond(request, status, "Not done", work->error->message);
	}
	axis_web_storage_audit(request, "import %" G_GINT64_FORMAT " %s", work->id, axis_import_action_name(work->action));
	/* A dismissed or resolved import can end, or begin, a title's need for
	 * attention (its download left at its client): counted again at once,
	 * of every module (the import's owner is not read here). */
	axis_web_attention_titles_changed(axis_web_from_request(request), NULL);
	location = g_strdup_printf("/imports/%" G_GINT64_FORMAT, work->opened > 0 ? work->opened : work->id);
	return axis_web_place_redirect(request, location, work->opened > 0 ? "manual" :
		axis_import_action_name(work->action), "import-actions");
}

static HtmxResponse *
handle_act(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	ActWork *work;
	gint64 id = axis_web_storage_param_id(params);
	const gchar *action = htmx_request_get_form_value(request, "action");
	AxisImportAction which;
	guint64 value = 0;

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is no such import.");
	if (!axis_import_action_from_name(action, &which))
		return axis_web_error_respond(request, 400, "Not done", "Choose what to do.");
	work = g_new0(ActWork, 1);
	work->id = id;
	work->action = which;
	work->position = -1;
	work->user = g_strdup(axis_web_request_get_username(request));
	if (which == AXIS_IMPORT_ACT_CHOOSE) {
		if (!axis_web_storage_form_u64(request, "position", &value) || value > 100000) {
			act_work_free(work);
			return axis_web_error_respond(request, 400, "Not done", "Choose a file.");
		}
		work->position = (gint)value;
	} else if (which == AXIS_IMPORT_ACT_ASSIGN) {
		if (!axis_web_storage_form_u64(request, "owner", &value) || value == 0 || value > (guint64)G_MAXINT64) {
			act_work_free(work);
			return axis_web_error_respond(request, 400, "Not done", "Choose the movie or series.");
		}
		work->owner_id = (gint64)value;
	} else if (which == AXIS_IMPORT_ACT_ANYWAY && !axis_web_storage_form_yes(request, "confirm")) {
		act_work_free(work);
		return axis_web_error_respond(request, 400, "Not done", "Tick the box to confirm.");
	}
	return axis_web_imports_dispatch(user_data, request, act_run, act_done, work, act_work_free);
}

/* ── Import the selected anyway ─────────────────────────────────── */

/* (import-all-anyway) "Import anyway" for the blocked imports the person
 * ticked on the Imports page, as each one's own page posts it: what is
 * blocked is read again at the post, the page's own rule picks the ones
 * its button would be offered for, and axis_import_act() takes each under
 * its lock with its own checks and its own record.  The rest is left as it
 * is, counted by why. */
typedef struct
{
	GArray *picked;	/* gint64: the imports ticked */
	gchar  *user;
	GArray *queued;	/* gint64 */
	guint   cannot;	/* left: "import anyway" cannot override what blocks it */
	guint   unticked;	/* left: not ticked (left out, or blocked after the page was drawn) */
	guint   refused;	/* left: axis_import_act() said no when it looked again */
	guint   gone;	/* ticked, and no longer blocked */
	GError *error;
} AnywayAllWork;

static void
anyway_all_work_free(gpointer data)
{
	AnywayAllWork *work = data;

	g_array_unref(work->picked);
	g_array_unref(work->queued);
	g_free(work->user);
	g_clear_error(&work->error);
	g_free(work);
}

/* A whole number above 0 of at most 18 digits, else 0. */
static gint64
anyway_all_id(const gchar *text)
{
	gsize i;

	if (text == NULL || text[0] == '\0' || strlen(text) > 18)
		return 0;
	for (i = 0; text[i] != '\0'; i++) {
		if (!g_ascii_isdigit(text[i]))
			return 0;
	}
	return g_ascii_strtoll(text, NULL, 10);
}

static gboolean
anyway_all_has(
	GArray *ids,
	gint64  id
){
	guint i;

	for (i = 0; i < ids->len; i++) {
		if (g_array_index(ids, gint64, i) == id)
			return TRUE;
	}
	return FALSE;
}

/* The ticked imports ("pick_12=yes"): at most BLOCKED_SHOWN, each a number
 * of at most 18 digits and above 0; FALSE for a name or a count that is
 * not so. */
static gboolean
anyway_all_picked(
	HtmxRequest *request,
	GArray      *ids
){
	GHashTable *fields = htmx_request_get_form_data(request);
	GHashTableIter iter;
	gpointer key;
	gpointer value;

	if (fields == NULL)
		return TRUE;
	g_hash_table_iter_init(&iter, fields);
	while (g_hash_table_iter_next(&iter, &key, &value)) {
		gint64 id;

		if (!g_str_has_prefix(key, ANYWAY_PICK) || g_strcmp0(value, "yes") != 0)
			continue;
		id = anyway_all_id((const gchar *)key + strlen(ANYWAY_PICK));
		if (id <= 0 || ids->len >= BLOCKED_SHOWN)
			return FALSE;
		if (!anyway_all_has(ids, id))
			g_array_append_val(ids, id);
	}
	return TRUE;
}

static void
anyway_all_run(
	AxisWebImports *self,
	gpointer        data
){
	AnywayAllWork *work = data;
	g_autoptr(GPtrArray) blocked = NULL;
	guint i;

	/* What is blocked now, as the page lists it. */
	if (!axis_import_list(self->import, AXIS_IMPORT_LIST_BLOCKED, BLOCKED_SHOWN, &blocked, &work->error))
		return;
	for (i = 0; i < work->picked->len; i++) {
		gint64 id = g_array_index(work->picked, gint64, i);
		gboolean listed = FALSE;
		guint k;

		for (k = 0; k < blocked->len && !listed; k++)
			listed = ((const AxisImportInfo *)g_ptr_array_index(blocked, k))->id == id;
		if (!listed)
			work->gone++;
	}
	for (i = 0; i < blocked->len; i++) {
		const AxisImportInfo *info = g_ptr_array_index(blocked, i);
		g_autoptr(GError) local = NULL;
		gint64 id = info->id;

		if (!anyway_offered(info)) {
			work->cannot++;
			continue;
		}
		/* Not ticked: left out by the person, or not on the page. */
		if (!anyway_all_has(work->picked, id)) {
			work->unticked++;
			continue;
		}
		if (axis_import_act(self->import, id, AXIS_IMPORT_ACT_ANYWAY, -1, 0, work->user, NULL, &local)) {
			g_array_append_val(work->queued, id);
			continue;
		}
		if (local->domain != AXIS_IMPORT_ERROR)
			g_warning("imports: import %" G_GINT64_FORMAT " could not be imported anyway: %s", id, local->message);
		work->refused++;
	}
}

static HtmxResponse *
anyway_all_done(
	AxisWebImports *self,
	HtmxRequest    *request,
	gpointer        data
){
	AnywayAllWork *work = data;
	g_autoptr(GString) location = NULL;
	guint i;

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	/* Each one as its own page records it, then what was left. */
	for (i = 0; i < work->queued->len; i++)
		axis_web_storage_audit(request, "import %" G_GINT64_FORMAT " %s", g_array_index(work->queued, gint64, i),
			axis_import_action_name(AXIS_IMPORT_ACT_ANYWAY));
	axis_web_storage_audit(request, "imports: import selected anyway: queued=%u cannot=%u unticked=%u refused=%u "
		"gone=%u", work->queued->len, work->cannot, work->unticked, work->refused, work->gone);
	if (work->queued->len > 0)
		axis_web_attention_titles_changed(axis_web_from_request(request), NULL);
	/* The counts ride in the address, as the folder's "read again" does: the
	 * helper adds done and at. */
	location = g_string_new(NULL);
	g_string_append_printf(location, "/imports?queued=%u", work->queued->len);
	if (work->cannot > 0)
		g_string_append_printf(location, "&cannot=%u", work->cannot);
	if (work->unticked > 0)
		g_string_append_printf(location, "&unticked=%u", work->unticked);
	if (work->refused > 0)
		g_string_append_printf(location, "&refused=%u", work->refused);
	if (work->gone > 0)
		g_string_append_printf(location, "&gone=%u", work->gone);
	return axis_web_place_redirect(request, location->str, "import_all", BLOCKED_PLACE);
}

static HtmxResponse *
handle_anyway_all(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	AnywayAllWork *work;

	if (!axis_web_storage_form_yes(request, "confirm"))
		return axis_web_error_respond(request, 400, "Not done", "Tick the box to confirm.");
	work = g_new0(AnywayAllWork, 1);
	work->picked = g_array_new(FALSE, FALSE, sizeof(gint64));
	work->queued = g_array_new(FALSE, FALSE, sizeof(gint64));
	if (!anyway_all_picked(request, work->picked)) {
		anyway_all_work_free(work);
		return axis_web_error_respond(request, 400, "Not done", "Open the Imports page again, and use its button "
			"there.");
	}
	if (work->picked->len == 0) {
		anyway_all_work_free(work);
		return axis_web_error_respond(request, 400, "Not done", "Tick at least one import.");
	}
	work->user = g_strdup(axis_web_request_get_username(request));
	return axis_web_imports_dispatch(user_data, request, anyway_all_run, anyway_all_done, work,
		anyway_all_work_free);
}

/* ── Manual import ──────────────────────────────────────────────── */

/* What is imported by hand: a movie (the default), or a series (by-hand,
 * ?for=series), each with its words. */
typedef struct
{
	const gchar *module;	/* the owner's */
	const gchar *query;	/* what the page's links carry */
	const gchar *title;	/* the page's heading and title */
	const gchar *intro;
	const gchar *none;	/* no title of the kind is managed */
	const gchar *search;	/* where to add one */
	const gchar *choose;	/* the card of the form */
	const gchar *label;	/* the title's field */
	const gchar *assign;	/* the tick */
	const gchar *button;
	const gchar *missing;	/* no title chosen */
} ManualKind;

static const ManualKind manual_movie = {
	"movies", "", "Import a movie by hand",
	"For a download Axis could not decide, or a folder you put in a downloads folder yourself: look at what Axis "
	"reads from it, choose the movie, and import. A download's files are moved (or hardlinked) as any import's are; "
	"the files of a folder you put there yourself are hardlinked or copied and stay where they are, unchanged.",
	"No movie is managed yet: add the movie first, then come back here.", "Search for a movie",
	"Choose the movie and import", "The movie",
	"Assign by hand: Axis reads the files and imports nothing until I say which file is the movie (its name is then "
	"not judged)",
	"Import the file for this movie", "Choose the movie."
};

static const ManualKind manual_series = {
	"tv", "for=series", "Import a series by hand",
	"For a download Axis could not place, or a folder you put in a downloads folder yourself: look at what Axis reads "
	"from it, choose the series, and import. Axis reads which episodes each video file holds from the file's own name "
	"(S01E03, or S01E03E04 for a file that holds two) and imports each file that holds a wanted episode of the series "
	"(monitored with no file; or below the profile's cutoff, when Better releases lets the profiles decide), linking a "
	"file that holds two episodes to both. Every other file is left where it is, with its reason; on the import's page "
	"afterwards you can assign any of them by hand, saying which episodes it holds. A download's files are moved (or "
	"hardlinked) as any import's are; the files of a folder you put there yourself are hardlinked or copied and stay "
	"where they are, unchanged.",
	"No series is managed yet: add the series first, then come back here.", "Search for a series",
	"Choose the series and import", "The series",
	"Assign by hand: Axis reads the files and imports nothing until I say which episodes each file holds (their names "
	"are then not judged)",
	"Import the files for this series", "Choose the series."
};

/* The kind a page or a post is for: ?for=series (a form's field "for"), or a
 * movie. */
static const ManualKind *
manual_kind(HtmxRequest *request)
{
	const gchar *wanted = htmx_request_get_query_param(request, "for");

	if (wanted == NULL)
		wanted = htmx_request_get_form_value(request, "for");
	return g_strcmp0(wanted, "series") == 0 ? &manual_series : &manual_movie;
}

/* @path with the kind's query added (@path has a query already when @more). */
static gchar *
manual_href(
	const ManualKind *kind,
	const gchar      *path,
	gboolean          more
){
	if (kind->query[0] == '\0')
		return g_strdup(path);
	return g_strconcat(path, more ? "&" : "?", kind->query, NULL);
}

typedef struct
{
	const ManualKind *kind;
	GPtrArray        *sources;
	GError           *error;
} SourcesWork;

static void
sources_work_free(gpointer data)
{
	SourcesWork *work = data;

	g_clear_pointer(&work->sources, g_ptr_array_unref);
	g_clear_error(&work->error);
	g_free(work);
}

static void
sources_run(
	AxisWebImports *self,
	gpointer        data
){
	SourcesWork *work = data;

	axis_import_list_sources(self->import, &work->sources, &work->error);
}

static HtmxResponse *
sources_done(
	AxisWebImports *self,
	HtmxRequest    *request,
	gpointer        data
){
	static const AxisWebColumn columns[] = {
		{ "Download or folder", AXIS_WEB_COL_NAME },
		{ "Where", AXIS_WEB_COL_WIDE },
		{ "Completed", AXIS_WEB_COL_DATE },
		{ NULL, 0 }
	};
	SourcesWork *work = data;
	const ManualKind *kind = work->kind;
	g_autoptr(HtmxDiv) content = NULL;
	HtmxNode *card;
	HtmxNode *notice;
	guint i;

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	content = htmx_div_new();
	ADD(content, heading(1, kind->title));
	ADD(content, axis_web_storage_text(NULL, kind->intro));
	notice = read_only_notice(self);
	if (notice != NULL)
		ADD(content, notice);
	card = axis_web_storage_card("Completed downloads and downloads folders");
	if (work->sources->len == 0) {
		HtmxNode *none = axis_web_storage_text("help", "No completed download waits, and no downloads folder has a "
			"folder or a video at its top. A downloads folder is a library folder of type Downloads.");

		ADD(card, none);
		ADD(card, axis_web_browser_link("/storage", "Add a downloads folder under Disks"));
	} else {
		HtmxNode *table = axis_web_table_new("import-sources", columns);
		HtmxTbody *body = htmx_tbody_new();

		for (i = 0; i < work->sources->len; i++) {
			const AxisImportSource *source = g_ptr_array_index(work->sources, i);
			g_autofree gchar *base = NULL;
			g_autofree gchar *href = NULL;
			g_autofree gchar *escaped = NULL;
			HtmxTr *row = htmx_tr_new();
			HtmxTd *name = htmx_td_new();

			if (source->download_id > 0) {
				base = g_strdup_printf("/imports/manual/inspect?download=%" G_GINT64_FORMAT, source->download_id);
			} else {
				escaped = g_uri_escape_string(source->path, NULL, FALSE);
				base = g_strdup_printf("/imports/manual/inspect?root=%" G_GINT64_FORMAT "&path=%s", source->root_id,
					escaped);
			}
			href = manual_href(kind, base, TRUE);
			ADD(name, text_link(href, source->label));
			ADD(row, name);
			ADD(row, cell_text(source->where));
			ADD(row, source->when_us > 0 ? cell_time(source->when_us) : cell_text(""));
			ADD(body, row);
		}
		ADD(table, body);
		ADD(card, table);
	}
	ADD(content, card);
	ADD(content, axis_web_browser_link("/imports", "All imports"));
	return axis_web_page_respond(request, kind->title, HTMX_NODE(content));
}

static HtmxResponse *
handle_manual(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	SourcesWork *work = g_new0(SourcesWork, 1);

	work->kind = manual_kind(request);
	return axis_web_imports_dispatch(user_data, request, sources_run, sources_done, work, sources_work_free);
}

typedef struct
{
	const ManualKind *kind;
	gint64            download_id;
	gint64            root_id;
	gchar            *path;
	GPtrArray        *files;
	GPtrArray        *choices;
	gchar            *problem;
	GError           *error;
} PeekWork;

static void
peek_work_free(gpointer data)
{
	PeekWork *work = data;

	g_free(work->path);
	g_clear_pointer(&work->files, g_ptr_array_unref);
	g_clear_pointer(&work->choices, g_ptr_array_unref);
	g_free(work->problem);
	g_clear_error(&work->error);
	g_free(work);
}

static void
peek_run(
	AxisWebImports *self,
	gpointer        data
){
	PeekWork *work = data;

	if (axis_import_peek(self->import, work->download_id, work->root_id, work->path, &work->files, &work->problem,
	        &work->error))
		axis_import_list_choices(self->import, work->kind->module, &work->choices, &work->error);
}

/* A kind the peek stores ("link", "special"), as a person says it. */
static const gchar *
peek_kind_label(const gchar *kind)
{
	if (g_strcmp0(kind, "video") == 0)
		return "Video";
	if (g_strcmp0(kind, "subtitle") == 0)
		return "Subtitle";
	if (g_strcmp0(kind, "folder") == 0)
		return "Folder";
	if (g_strcmp0(kind, "link") == 0)
		return "Symbolic link";
	if (g_strcmp0(kind, "special") == 0)
		return "Not a regular file";
	if (g_strcmp0(kind, "archive") == 0)
		return "Archive";
	return "Other";
}

static HtmxResponse *
peek_done(
	AxisWebImports *self,
	HtmxRequest    *request,
	gpointer        data
){
	static const AxisWebColumn columns[] = {
		{ "File", AXIS_WEB_COL_NAME },
		{ "Kind", AXIS_WEB_COL_TEXT },
		{ "Size", AXIS_WEB_COL_SIZE },
		{ "Runtime", AXIS_WEB_COL_NUMBER },
		{ "Picture", AXIS_WEB_COL_TEXT },
		{ NULL, 0 }
	};
	PeekWork *work = data;
	const ManualKind *kind = work->kind;
	g_autofree gchar *again = manual_href(kind, "/imports/manual", FALSE);
	g_autoptr(HtmxDiv) content = NULL;
	HtmxNode *card;
	guint i;

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	content = htmx_div_new();
	ADD(content, heading(1, kind->title));
	if (work->path != NULL && work->download_id <= 0) {
		g_autofree gchar *from = g_strdup_printf("From the downloads folder: %s", work->path);

		ADD(content, axis_web_storage_text(NULL, from));
	}
	if (work->problem != NULL) {
		ADD(content, axis_web_auth_notice(TRUE, work->problem));
		ADD(content, axis_web_browser_link(again, "Choose another download or folder"));
		return axis_web_page_respond(request, kind->title, HTMX_NODE(content));
	}
	card = axis_web_storage_card("Files in this download or folder");
	if (work->files->len == 0) {
		ADD(card, axis_web_storage_text("help", "Nothing Axis would look at is in it."));
	} else {
		HtmxNode *table = axis_web_table_new("import-peek", columns);
		HtmxTbody *body = htmx_tbody_new();

		for (i = 0; i < work->files->len; i++) {
			const AxisImportPeek *peek = g_ptr_array_index(work->files, i);
			g_autofree gchar *size = g_strcmp0(peek->kind, "folder") != 0 && g_strcmp0(peek->kind, "link") != 0 ?
				axis_size_format((guint64)MAX(peek->size, 0)) : g_strdup("");
			g_autofree gchar *runs = minutes_text(peek->duration_ms);
			g_autofree gchar *picture = peek->width > 0 ? g_strdup_printf("%dx%d", peek->width, peek->height) :
				g_strdup("");
			HtmxTr *row = htmx_tr_new();
			HtmxTd *name = htmx_td_new();

			ADD(name, axis_web_browser_name_node(peek->path));
			if (peek->note != NULL && peek->width == 0) {
				HtmxSpan *note = htmx_span_new();

				htmx_element_add_class(HTMX_ELEMENT(note), "range-detail");
				htmx_node_set_text_content(HTMX_NODE(note), peek->note);
				ADD(name, note);
			}
			ADD(row, name);
			ADD(row, cell_text(peek_kind_label(peek->kind)));
			ADD(row, cell_text(size));
			ADD(row, cell_text(runs));
			ADD(row, cell_text(picture));
			ADD(body, row);
		}
		ADD(table, body);
		ADD(card, table);
	}
	ADD(content, card);

	card = axis_web_storage_card(kind->choose);
	if (work->choices == NULL || work->choices->len == 0) {
		ADD(card, axis_web_storage_text("help", kind->none));
		ADD(card, axis_web_browser_link("/search", kind->search));
	} else {
		HtmxNode *form = axis_web_auth_post_form(request, "/imports/manual");
		HtmxDiv *film_field = htmx_div_new();
		HtmxLabel *film_label = htmx_label_new_for("manual-film");
		HtmxSelect *films = htmx_select_new_with_name("owner");

		htmx_element_add_class(HTMX_ELEMENT(form), "film-form");
		htmx_element_add_class(HTMX_ELEMENT(film_field), "field");
		htmx_element_add_class(HTMX_ELEMENT(film_field), "field-wide");
		htmx_node_set_text_content(HTMX_NODE(film_label), kind->label);
		htmx_element_set_id(HTMX_ELEMENT(films), "manual-film");
		for (i = 0; i < work->choices->len && i < 5000; i++) {
			const AxisImportChoice *choice = g_ptr_array_index(work->choices, i);
			g_autofree gchar *value = g_strdup_printf("%" G_GINT64_FORMAT, choice->owner_id);

			ADD(films, htmx_option_new_with_value(value, choice->label));
		}
		ADD(film_field, film_label);
		ADD(film_field, films);
		if (work->download_id > 0) {
			g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, work->download_id);

			ADD(form, axis_web_auth_hidden("download", id));
		} else {
			g_autofree gchar *root = g_strdup_printf("%" G_GINT64_FORMAT, work->root_id);

			ADD(form, axis_web_auth_hidden("root", root));
			ADD(form, axis_web_auth_hidden("path", work->path));
		}
		if (kind == &manual_series)
			ADD(form, axis_web_auth_hidden("for", "series"));
		ADD(form, film_field);
		/* A movie is one file, chosen here or by Axis; a series' files are
		 * each read by their names. */
		if (kind == &manual_movie) {
			HtmxDiv *file_field = htmx_div_new();
			HtmxLabel *file_label = htmx_label_new_for("manual-file");
			HtmxSelect *files = htmx_select_new_with_name("position");

			htmx_element_add_class(HTMX_ELEMENT(file_field), "field");
			htmx_element_add_class(HTMX_ELEMENT(file_field), "field-wide");
			htmx_node_set_text_content(HTMX_NODE(file_label), "The movie's file");
			htmx_element_set_id(HTMX_ELEMENT(files), "manual-file");
			ADD(files, htmx_option_new_with_value("auto", "Let Axis decide"));
			for (i = 0; i < work->files->len; i++) {
				const AxisImportPeek *peek = g_ptr_array_index(work->files, i);
				g_autofree gchar *value = NULL;
				g_autofree gchar *shown = NULL;

				if (g_strcmp0(peek->kind, "video") != 0)
					continue;
				value = g_strdup_printf("%d", peek->position);
				shown = axis_library_name_display(peek->path);
				ADD(files, htmx_option_new_with_value(value, shown));
			}
			ADD(file_field, file_label);
			ADD(file_field, files);
			ADD(form, file_field);
		}
		/* Opened to be assigned by hand: Axis reads the files and waits. */
		ADD(form, axis_web_storage_checkbox("manual-assign", kind->assign, "assign", FALSE));
		ADD(form, axis_web_auth_button(kind->button, "button-primary"));
		ADD(card, form);
	}
	ADD(content, card);
	ADD(content, axis_web_browser_link(again, "Choose another download or folder"));
	return axis_web_page_respond(request, kind->title, HTMX_NODE(content));
}

static gint64
query_id(
	HtmxRequest *request,
	const gchar *name
){
	const gchar *text = htmx_request_get_query_param(request, name);
	guint64 value = 0;

	if (text == NULL || !g_ascii_string_to_unsigned(text, 10, 1, G_MAXINT64, &value, NULL))
		return 0;
	return (gint64)value;
}

static HtmxResponse *
handle_inspect(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	PeekWork *work = g_new0(PeekWork, 1);

	work->kind = manual_kind(request);
	work->download_id = query_id(request, "download");
	work->root_id = query_id(request, "root");
	work->path = g_strdup(htmx_request_get_query_param(request, "path"));
	if (work->download_id <= 0 && (work->root_id <= 0 || work->path == NULL)) {
		peek_work_free(work);
		return axis_web_error_respond(request, 400, "Not found", "Choose a download or a folder.");
	}
	return axis_web_imports_dispatch(user_data, request, peek_run, peek_done, work, peek_work_free);
}

typedef struct
{
	AxisImportManualSpec spec;
	gchar               *path;
	gchar               *user;
	gint64               id;
	GError              *error;
} ManualWork;

static void
manual_work_free(gpointer data)
{
	ManualWork *work = data;

	g_free(work->path);
	g_free(work->user);
	g_clear_error(&work->error);
	g_free(work);
}

static void
manual_run(
	AxisWebImports *self,
	gpointer        data
){
	ManualWork *work = data;

	work->spec.path = work->path;
	work->spec.user = work->user;
	axis_import_manual(self->import, &work->spec, &work->id, &work->error);
}

static HtmxResponse *
manual_done(
	AxisWebImports *self,
	HtmxRequest    *request,
	gpointer        data
){
	ManualWork *work = data;
	g_autofree gchar *location = NULL;

	if (work->error != NULL) {
		if (work->error->domain != AXIS_IMPORT_ERROR)
			return axis_web_internal_error(request, work->error);
		return axis_web_error_respond(request, work->error->code == AXIS_IMPORT_ERROR_BUSY ? 409 : 400, "Not imported",
			work->error->message);
	}
	axis_web_storage_audit(request, "import %" G_GINT64_FORMAT " opened by hand", work->id);
	location = g_strdup_printf("/imports/%" G_GINT64_FORMAT "?done=manual", work->id);
	return axis_web_auth_redirect(request, location);
}

static HtmxResponse *
handle_manual_post(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	ManualWork *work = g_new0(ManualWork, 1);
	const ManualKind *kind = manual_kind(request);
	const gchar *position = htmx_request_get_form_value(request, "position");
	guint64 value = 0;

	work->spec.module = kind->module;
	work->spec.position = -1;
	work->spec.assign = axis_web_storage_form_yes(request, "assign");
	work->user = g_strdup(axis_web_request_get_username(request));
	if (!axis_web_storage_form_u64(request, "owner", &value) || value == 0 || value > (guint64)G_MAXINT64) {
		manual_work_free(work);
		return axis_web_error_respond(request, 400, "Not imported", kind->missing);
	}
	work->spec.owner_id = (gint64)value;
	if (axis_web_storage_form_u64(request, "download", &value) && value > 0 && value <= (guint64)G_MAXINT64) {
		work->spec.download_id = (gint64)value;
	} else if (axis_web_storage_form_u64(request, "root", &value) && value > 0 && value <= (guint64)G_MAXINT64) {
		work->spec.root_id = (gint64)value;
		work->path = g_strdup(htmx_request_get_form_value(request, "path"));
	} else {
		manual_work_free(work);
		return axis_web_error_respond(request, 400, "Not imported", "Choose a download or a folder.");
	}
	/* A movie's one file, when a person chose it; a series' files are each
	 * read by their names. */
	if (kind == &manual_movie && position != NULL && g_strcmp0(position, "auto") != 0) {
		if (!g_ascii_string_to_unsigned(position, 10, 0, 100000, &value, NULL)) {
			manual_work_free(work);
			return axis_web_error_respond(request, 400, "Not imported", "Choose the file.");
		}
		work->spec.position = (gint)value;
	}
	return axis_web_imports_dispatch(user_data, request, manual_run, manual_done, work, manual_work_free);
}

/* ── Naming ─────────────────────────────────────────────────────── */

/* The preview of three sample films, for what the form says now. */
static HtmxNode *
preview_block(
	gboolean     rename,
	const gchar *layout,
	const gchar *format
){
	static const AxisWebColumn columns[] = {
		{ "Movie", AXIS_WEB_COL_NAME },
		{ "Folder and file", AXIS_WEB_COL_WIDE },
		{ NULL, 0 }
	};
	g_autoptr(GPtrArray) previews = NULL;
	g_autofree gchar *problem = NULL;
	HtmxDiv *block = htmx_div_new();
	guint i;

	htmx_element_set_id(HTMX_ELEMENT(block), "naming-preview");
	htmx_element_add_class(HTMX_ELEMENT(block), "naming-preview");
	htmx_element_set_attribute(HTMX_ELEMENT(block), "aria-live", "polite");
	if (!axis_import_preview(rename, layout, format, &previews, &problem)) {
		HtmxNode *error = axis_web_storage_text("field-error", problem != NULL ? problem : "The format is not valid.");

		htmx_element_set_attribute(HTMX_ELEMENT(error), "role", "alert");
		ADD(block, error);
		return HTMX_NODE(block);
	}
	{
		HtmxNode *table = axis_web_table_new("naming-preview", columns);
		HtmxTbody *body = htmx_tbody_new();

		for (i = 0; i < previews->len; i++) {
			const AxisImportPreview *preview = g_ptr_array_index(previews, i);
			HtmxTr *row = htmx_tr_new();
			HtmxTd *film = htmx_td_new();
			HtmxTd *names = htmx_td_new();
			HtmxSpan *release = htmx_span_new();
			HtmxCode *folder = htmx_code_new();
			HtmxCode *file = htmx_code_new();
			HtmxDiv *folder_line = htmx_div_new();
			HtmxDiv *file_line = htmx_div_new();

			htmx_node_set_text_content(HTMX_NODE(film), preview->label);
			htmx_element_add_class(HTMX_ELEMENT(release), "range-detail");
			ADD(release, axis_web_breakable(preview->release));
			ADD(film, release);
			ADD(folder, axis_web_breakable(preview->folder));
			ADD(file, axis_web_breakable(preview->file));
			ADD(folder_line, folder);
			ADD(file_line, file);
			htmx_element_add_class(HTMX_ELEMENT(folder_line), "naming-folder");
			htmx_element_add_class(HTMX_ELEMENT(file_line), "naming-file");
			ADD(names, folder_line);
			ADD(names, file_line);
			ADD(row, film);
			ADD(row, names);
			ADD(body, row);
		}
		ADD(table, body);
		ADD(block, table);
	}
	return HTMX_NODE(block);
}

static const gchar *
setting_or(
	AxisWebImports *self,
	const gchar    *key,
	gchar         **owned,
	const gchar    *fallback
){
	if (self->settings == NULL || axis_settings_lookup(self->settings, key, NULL) == NULL)
		return fallback;
	*owned = axis_settings_format(self->settings, key);
	return *owned != NULL ? *owned : fallback;
}

static HtmxResponse *
naming_page(
	AxisWebImports *self,
	HtmxRequest    *request,
	guint           status,
	const gchar    *notice,
	gboolean        notice_error,
	const gchar    *rename_value,
	const gchar    *layout_value,
	const gchar    *format_value
){
	static const struct
	{
		const gchar *value;
		const gchar *label;
	} layouts[] = {
		{ "tmdb", "Title (Year) {tmdb-12345}: Plex and Jellyfin" },
		{ "jellyfin", "Title (Year) [tmdbid-12345]: Jellyfin only" },
		{ "plain", "Title (Year): no identifier" }
	};
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autofree gchar *rename_owned = NULL;
	g_autofree gchar *layout_owned = NULL;
	g_autofree gchar *format_owned = NULL;
	const gchar *rename = rename_value != NULL ? rename_value :
		setting_or(self, AXIS_IMPORT_SETTING_RENAME, &rename_owned, "true");
	const gchar *layout = layout_value != NULL ? layout_value :
		setting_or(self, AXIS_IMPORT_SETTING_LAYOUT, &layout_owned, "tmdb");
	const gchar *format = format_value != NULL ? format_value :
		setting_or(self, AXIS_IMPORT_SETTING_FORMAT, &format_owned, AXIS_IMPORT_DEFAULT_FORMAT);
	HtmxNode *card = axis_web_storage_card("Names of imported movies and episodes");
	HtmxNode *form = axis_web_auth_post_form(request, "/imports/naming");
	HtmxResponse *response;
	AxisWebNotice placed;
	guint i;

	ADD(content, heading(1, "File naming"));
	ADD(content, axis_web_page_intro("How Axis names the folders and files it imports into the library, in the "
		"form Plex and Jellyfin read, so that a download arrives where your media server finds it."));
	axis_web_notice_begin(&placed, request, notice_error, g_strdup(notice), HTMX_NODE(content));
	htmx_element_set_id(HTMX_ELEMENT(card), "naming-card");
	axis_web_notice_put(&placed, card, "naming-card");
	ADD(card, axis_web_storage_text("help", "Every movie goes in a folder of its own, named from its title, year and "
		"identifier, and its file begins with that same text, then what its release says. Both media servers read "
		"this. '/' and '\\' become '-', ':' becomes ' -', control characters are dropped, and no name begins with a "
		"dot or ends with a dot or a space; a name too long for its filesystem loses the bracketed part first and "
		"the title last. A change names new imports only: files already imported keep their names."));
	/* The fields in a narrow column, the preview as wide as the card. */
	htmx_element_add_class(HTMX_ELEMENT(form), "form-wide");
	htmx_element_add_class(HTMX_ELEMENT(form), "naming-form");
	htmx_element_set_attribute(HTMX_ELEMENT(form), "hx-get", "/imports/naming/preview");
	htmx_element_set_attribute(HTMX_ELEMENT(form), "hx-trigger", "input changed delay:400ms, change");
	htmx_element_set_attribute(HTMX_ELEMENT(form), "hx-target", "#naming-preview");
	htmx_element_set_attribute(HTMX_ELEMENT(form), "hx-swap", "outerHTML");
	{
		HtmxDiv *field = htmx_div_new();
		HtmxLabel *label = htmx_label_new_for("naming-rename");
		HtmxSelect *select = htmx_select_new_with_name(AXIS_IMPORT_SETTING_RENAME);
		HtmxOption *on = htmx_option_new_with_value("true", "On: named from the movie");
		HtmxOption *off = htmx_option_new_with_value("false", "Off: the release's own file name, in the movie's folder");

		htmx_element_add_class(HTMX_ELEMENT(field), "field");
		htmx_node_set_text_content(HTMX_NODE(label), "Rename imported files");
		htmx_element_set_id(HTMX_ELEMENT(select), "naming-rename");
		htmx_option_set_selected(on, g_strcmp0(rename, "false") != 0);
		htmx_option_set_selected(off, g_strcmp0(rename, "false") == 0);
		ADD(select, on);
		ADD(select, off);
		ADD(field, label);
		ADD(field, select);
		ADD(form, field);
	}
	{
		HtmxDiv *field = htmx_div_new();
		HtmxLabel *label = htmx_label_new_for("naming-layout");
		HtmxSelect *select = htmx_select_new_with_name(AXIS_IMPORT_SETTING_LAYOUT);

		htmx_element_add_class(HTMX_ELEMENT(field), "field");
		htmx_node_set_text_content(HTMX_NODE(label), "Folder and file names");
		htmx_element_set_id(HTMX_ELEMENT(select), "naming-layout");
		for (i = 0; i < G_N_ELEMENTS(layouts); i++) {
			HtmxOption *option = htmx_option_new_with_value(layouts[i].value, layouts[i].label);

			htmx_option_set_selected(option, g_strcmp0(layout, layouts[i].value) == 0);
			ADD(select, option);
		}
		ADD(field, label);
		ADD(field, select);
		ADD(form, field);
	}
	ADD(form, axis_web_storage_text_field("naming-format", "What follows the title in a file's name",
		AXIS_IMPORT_SETTING_FORMAT, format, AXIS_IMPORT_DEFAULT_FORMAT, "Tokens: edition, quality, hdr, audio, codec, "
		"group and airdate (an episode's), each in braces with what should surround it: {[quality]} gives [WEB-DL 1080p], {-group} gives "
		"-GROUP; a token with nothing to say is left out with what surrounds it."));
	ADD(form, preview_block(g_strcmp0(rename, "false") != 0, layout, format));
	ADD(form, axis_web_auth_button("Save the naming", "button-primary"));
	ADD(card, form);
	ADD(content, card);
	ADD(content, axis_web_storage_text("help", "The other import settings (the hardlink policy, how long replaced "
		"files are kept, the mode of new folders, the free space to keep, subtitles and extras) are on the Settings "
		"page, under Imports."));
	ADD(content, axis_web_browser_link("/admin/settings#module-import", "Imports settings"));
	axis_web_notice_end(&placed);
	response = axis_web_page_respond(request, "File naming", HTMX_NODE(content));
	htmx_response_set_status(response, status);
	return response;
}

static HtmxResponse *
handle_naming(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	const gchar *done = htmx_request_get_query_param(request, "done");

	return naming_page(user_data, request, 200, g_strcmp0(done, "saved") == 0 ? "The naming has been saved: new "
		"imports are named so." : g_strcmp0(done, "unchanged") == 0 ? "Nothing needed saving." : NULL, FALSE, NULL,
		NULL, NULL);
}

static HtmxResponse *
handle_preview(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	const gchar *rename = htmx_request_get_query_param(request, AXIS_IMPORT_SETTING_RENAME);
	const gchar *layout = htmx_request_get_query_param(request, AXIS_IMPORT_SETTING_LAYOUT);
	const gchar *format = htmx_request_get_query_param(request, AXIS_IMPORT_SETTING_FORMAT);
	g_autoptr(HtmxNode) block = preview_block(g_strcmp0(rename, "false") != 0, layout != NULL ? layout : "tmdb",
		format != NULL ? format : "");
	g_autofree gchar *markup = NULL;
	HtmxResponse *response;

	axis_web_table_apply_roles(block);
	markup = htmx_element_render(HTMX_ELEMENT(block));
	response = htmx_response_new();
	htmx_response_set_content(response, markup);
	htmx_response_set_content_type(response, "text/html; charset=utf-8");
	return response;
}

typedef struct
{
	gchar     *rename;
	gchar     *layout;
	gchar     *format;
	GStrv      changed;
	GPtrArray *problems;
	GError    *error;
} SaveWork;

static void
save_work_free(gpointer data)
{
	SaveWork *work = data;

	g_free(work->rename);
	g_free(work->layout);
	g_free(work->format);
	g_strfreev(work->changed);
	g_clear_pointer(&work->problems, g_ptr_array_unref);
	g_clear_error(&work->error);
	g_free(work);
}

static void
save_run(
	AxisWebImports *self,
	gpointer        data
){
	SaveWork *work = data;
	AxisSettingChange changes[3];

	changes[0].key = AXIS_IMPORT_SETTING_RENAME;
	changes[0].text = work->rename;
	changes[1].key = AXIS_IMPORT_SETTING_LAYOUT;
	changes[1].text = work->layout;
	changes[2].key = AXIS_IMPORT_SETTING_FORMAT;
	changes[2].text = work->format;
	axis_settings_set_many(self->settings, changes, 3, &work->changed, &work->problems, &work->error);
}

static HtmxResponse *
save_done(
	AxisWebImports *self,
	HtmxRequest    *request,
	gpointer        data
){
	SaveWork *work = data;
	guint i;

	if (g_error_matches(work->error, AXIS_ERROR, AXIS_ERROR_SETTING)) {
		const AxisSettingProblem *problem = work->problems != NULL && work->problems->len > 0 ?
			g_ptr_array_index(work->problems, 0) : NULL;
		const AxisSettingInfo *declared = problem != NULL && self->settings != NULL ?
			axis_settings_lookup(self->settings, problem->key, NULL) : NULL;
		g_autofree gchar *text = problem == NULL ? g_strdup("Nothing was saved: a value is not valid.") :
			g_strdup_printf("Nothing was saved: \"%s\" %s (%s).", declared != NULL ? declared->label : problem->key,
				problem->reason, problem->key);

		return naming_page(self, request, 400, text, TRUE, work->rename, work->layout, work->format);
	}
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	for (i = 0; work->changed != NULL && work->changed[i] != NULL; i++)
		axis_web_storage_audit(request, "setting changed: key=%s", work->changed[i]);
	return axis_web_place_redirect(request, "/imports/naming", work->changed == NULL || work->changed[0] == NULL ?
		"unchanged" : "saved", "naming-card");
}

static HtmxResponse *
handle_naming_save(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	AxisWebImports *self = user_data;
	const gchar *rename = htmx_request_get_form_value(request, AXIS_IMPORT_SETTING_RENAME);
	const gchar *layout = htmx_request_get_form_value(request, AXIS_IMPORT_SETTING_LAYOUT);
	const gchar *format = htmx_request_get_form_value(request, AXIS_IMPORT_SETTING_FORMAT);
	g_autofree gchar *reason = NULL;
	SaveWork *work;

	if (self->settings == NULL || rename == NULL || layout == NULL || format == NULL)
		return axis_web_error_respond(request, 400, "Not saved", "The form is not complete.");
	if (!axis_import_format_check(format, &reason)) {
		g_autofree gchar *text = g_strdup_printf("Nothing was saved: %s", reason);

		return naming_page(self, request, 400, text, TRUE, rename, layout, format);
	}
	work = g_new0(SaveWork, 1);
	work->rename = g_strdup(rename);
	work->layout = g_strdup(layout);
	work->format = g_strdup(format);
	return axis_web_imports_dispatch(self, request, save_run, save_done, work, save_work_free);
}

/* ── Routes ─────────────────────────────────────────────────────── */

void
axis_web_imports_register_pages(
	AxisWebImports *self,
	AxisWeb        *web
){
	axis_web_get(web, "/imports", handle_list, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/imports/manual", AXIS_WEB_ROUTE_ADMIN, handle_manual, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/imports/manual/inspect", AXIS_WEB_ROUTE_ADMIN, handle_inspect, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/imports/manual", AXIS_WEB_ROUTE_ADMIN, handle_manual_post, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/imports/naming", AXIS_WEB_ROUTE_ADMIN, handle_naming, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/imports/naming/preview", AXIS_WEB_ROUTE_ADMIN, handle_preview, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/imports/naming", AXIS_WEB_ROUTE_ADMIN, handle_naming_save, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/imports/anyway", AXIS_WEB_ROUTE_ADMIN, handle_anyway_all, self);
	/* (by-hand) Before /imports/:id, as the pages above are. */
	axis_web_imports_register_byhand(self, web);
	axis_web_get(web, "/imports/:id", handle_import, self);
	axis_web_imports_register_assign(self, web);
	axis_web_imports_register_delete(self, web);
	axis_web_route_full(web, HTMX_METHOD_POST, "/imports/:id/act", AXIS_WEB_ROUTE_ADMIN, handle_act, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/imports/:id/disc", AXIS_WEB_ROUTE_ADMIN, handle_disc, self);
}
