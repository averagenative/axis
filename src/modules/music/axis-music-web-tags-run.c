/*
 * axis-music-web-tags-run.c - Tag plans: a run of Fix tags, how far it is, and
 * the notices about runs
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 *   GET /music/tags/runs/:id          the run's page
 *   GET /music/tags/runs/:id/status   its progress, which the page asks for
 *                                     again while the run, or its undo, goes
 *                                     on
 *
 * (add-music-module, stage 6, task 8.8; design.md section 13, Pace, stop and
 * progress.)  An administrator's.  It starts nothing: a run is confirmed and
 * stopped by axis-music-web-tags-write.c, and goes on by
 * axis-music-web-tags-go-on.c.
 *
 * The notices, each of one run, never of one album after another:
 *
 *   music.fix_run      the last run ended: for a week, or until the next one
 *   music.fix_paused   a run waits for something that a person can change: the
 *                      room of a disk, or Keep replaced files
 *   music.fix_album    a run left albums written in part
 *
 * A run that waits for its own originals to go, for its hours or for a scan
 * has none: that is how a run goes, and its page says it.
 */

#include "modules/music/axis-music-fix-private.h"

#include <string.h>

#include "library/axis-library-name.h"
#include "web/axis-web-action-row.h"
#include "web/axis-web-attention.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-place.h"
#include "web/axis-web-private.h"
#include "web/axis-web-storage-private.h"
#include "web/axis-web-titles.h"

#define ADD axis_web_storage_add
#define ID  G_GINT64_FORMAT
/* The page's list of runs. */
#define RUNS_MOST 10
/* And of files whose library folder was removed from Axis. */
#define GONE_MOST 500

static gint64
int_at(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	gint64 value = 0;

	return axis_db_result_get_int64(result, row, column, &value) ? value : 0;
}

/* ── The page ───────────────────────────────────────────────────── */

typedef struct
{
	gint64        id;
	gboolean      status;	/* the progress alone */
	AxisDbResult *run;	/* no row: there is none */
	AxisDbResult *albums;	/* by state */
	AxisDbResult *hand;	/* the album in hand */
	AxisDbResult *disks;
	AxisDbResult *says;	/* those that were not written whole */
	AxisMusicWebUndo undo;
	AxisMusicFixGoOn go;	/* what a run that is over could go on with */
	AxisDbResult *kept;	/* the originals that are kept although their time is over; not those of gone */
	AxisDbResult *gone;	/* the files with two names whose library folder is no longer Axis's */
	guint64      *most;	/* for each of disks, what Fix tags may keep there; 0: not known */
	GError       *error;
} RunWork;

/* The columns of run and of disks. */
enum { U_STATE, U_WAITS, U_UNTIL, U_STOP, U_BY, U_AT, U_ENDED, U_FROM, U_TO, U_RATE, U_SHARE, U_PLAN, U_ALBUM, U_LABEL,
	U_FILES, U_BYTES, U_FILES_DONE, U_BYTES_DONE, U_SAID, U_GONE_BY, U_GONE_AT, U_GONE_OUT,
	U_UNDOES };
enum { D_ID, D_NAME, D_ROOM, D_PAUSED, D_HELD };

static void
run_work_free(gpointer data)
{
	RunWork *work = data;

	g_clear_pointer(&work->run, axis_db_result_free);
	g_clear_pointer(&work->albums, axis_db_result_free);
	g_clear_pointer(&work->hand, axis_db_result_free);
	g_clear_pointer(&work->disks, axis_db_result_free);
	g_clear_pointer(&work->says, axis_db_result_free);
	axis_music_web_undo_clear(&work->undo);
	axis_music_fix_go_on_clear(&work->go);
	g_clear_pointer(&work->kept, axis_db_result_free);
	g_clear_pointer(&work->gone, axis_db_result_free);
	g_free(work->most);
	g_clear_error(&work->error);
	g_free(work);
}

static void
run_run(
	AxisMusic *self,
	gpointer   data
){
	RunWork *work = data;
	g_autofree gchar *id = g_strdup_printf("%" ID, work->id);
	const gchar *params[1] = { id };
	guint i;

	/* (A file counts once its album is over, written or not: the files of an
	 * album in hand can still be put back.) */
	if (!axis_db_pool_exec(self->pool, "SELECT r.state, r.waits_for, extract(epoch FROM r.waits_until)::bigint,"
	        " r.stop_asked::integer, r.confirmed_by, extract(epoch FROM r.confirmed_at)::bigint,"
	        " extract(epoch FROM r.ended_at)::bigint, coalesce(r.window_start, -1), coalesce(r.window_end, -1), r.rate_mb,"
	        " r.room_share, r.plan_id, p.album_id, coalesce(t.title, p.label), n.files, n.bytes, n.files_done, n.bytes_done,"
	        " (SELECT a.said FROM music_tag_album a WHERE a.run_id = r.id AND a.state IN ('planned', 'writing',"
	        "  'putting_back') AND a.said IS NOT NULL ORDER BY a.run_try_at IS NULL, a.place LIMIT 1),"
	        " r.gone_on_by, extract(epoch FROM r.gone_on_at)::bigint, r.left_out, p.undoes"
	        " FROM music_tag_run r JOIN music_tag_plan p ON p.id = r.plan_id LEFT JOIN music_album m ON m.id = p.album_id"
	        " LEFT JOIN meta_title t ON t.id = m.title_id CROSS JOIN LATERAL (SELECT count(*) AS files,"
	        "  coalesce(sum(f.size), 0)::bigint AS bytes, count(*) FILTER (WHERE a.ended_at IS NOT NULL) AS files_done,"
	        "  coalesce(sum(f.size) FILTER (WHERE a.ended_at IS NOT NULL), 0)::bigint AS bytes_done FROM music_tag_album a"
	        "  JOIN music_tag_file f ON f.tag_album_id = a.id WHERE a.run_id = r.id AND f.verdict = 'changes' AND EXISTS"
	        "  (SELECT 1 FROM music_tag_change c WHERE c.tag_file_id = f.id AND c.action IN ('added', 'changed', 'style',"
	        "  'removed') AND c.field_group = ANY (r.field_groups))) n WHERE r.id = $1::bigint", 1, params, &work->run,
	        &work->error) || axis_db_result_get_n_rows(work->run) == 0 ||
	    !axis_db_pool_exec(self->pool, "SELECT state, count(*) FROM music_tag_album WHERE run_id = $1::bigint GROUP BY state",
	        1, params, &work->albums, &work->error) ||
	    !axis_db_pool_exec(self->pool, "SELECT a.album_id, t.title, a.state, (SELECT f.rel_path FROM music_tag_file f WHERE"
	        " f.tag_album_id = a.id AND f.step NOT IN ('settled', 'undone', 'stuck') ORDER BY f.rel_path LIMIT 1)"
	        " FROM music_tag_album a JOIN music_album m ON m.id = a.album_id JOIN meta_title t ON t.id = m.title_id"
	        " WHERE a.run_id = $1::bigint AND a.state IN ('writing', 'putting_back') ORDER BY a.place LIMIT 1", 1, params,
	        &work->hand, &work->error) ||
	    !axis_db_pool_exec(self->pool, "SELECT d.volume_id, v.name, d.room, d.paused::integer FROM music_tag_run_disk d"
	        " JOIN volume v ON v.id = d.volume_id WHERE d.run_id = $1::bigint ORDER BY v.name, v.id", 1, params, &work->disks,
	        &work->error) ||
	    !axis_music_web_write_says(self, work->id, &work->says, &work->error) ||
	    !axis_music_web_undo_load(self, work->id, &work->undo, &work->error) ||
	    !axis_music_fix_go_on_look(self, work->id, &work->go, &work->error) ||
	    !axis_db_pool_exec(self->pool, "SELECT a.album_id, t.title, f.rel_path, o.reason FROM music_tag_original o"
	        " JOIN music_tag_file f ON f.recycle_id = o.recycle_id JOIN music_tag_album a ON a.id = f.tag_album_id"
	        " JOIN music_album m ON m.id = a.album_id JOIN meta_title t ON t.id = m.title_id JOIN import_recycle c"
	        " ON c.id = o.recycle_id WHERE a.run_id = $1::bigint AND o.reason <> 'root_removed' AND c.state = 'kept'"
	        " AND c.remove_after IS NULL ORDER BY a.place, f.rel_path LIMIT 100", 1, params, &work->kept, &work->error) ||
	    /* (With its disk, the record of an original in its recycle folder went
	     * too: Axis deletes it no more.) */
	    !axis_db_pool_exec(self->pool, "SELECT a.album_id, t.title, a.said, f.rel_path, f.step, f.said, rtrim(v.path, '/'),"
	        " f.recycle_path, count(*) OVER () FROM music_tag_album a JOIN music_tag_file f ON f.tag_album_id = a.id JOIN"
	        " music_album m ON m.id = a.album_id JOIN meta_title t ON t.id = m.title_id LEFT JOIN import_recycle c ON c.id ="
	        " f.recycle_id LEFT JOIN volume v ON v.id = c.volume_id WHERE a.run_id = $1::bigint AND f.root_id IS NULL AND"
	        " (f.step = 'stuck' OR (f.step = 'settled' AND f.recycle_path IS NOT NULL AND (c.id IS NULL OR (c.state = 'kept'"
	        " AND c.remove_after IS NULL)))) ORDER BY a.place, f.rel_path LIMIT " G_STRINGIFY(GONE_MOST), 1, params, &work->gone,
	        &work->error))
		return;
	work->most = g_new0(guint64, axis_db_result_get_n_rows(work->disks) * 2 + 1);
	for (i = 0; i < axis_db_result_get_n_rows(work->disks); i++) {
		work->most[2 * i] = (guint64)MAX(int_at(work->disks, i, D_ROOM), 0) / 100 *
			(guint64)MIN(int_at(work->run, 0, U_SHARE), 90);
		if (!axis_music_fix_held_bytes(self, int_at(work->disks, i, D_ID), &work->most[2 * i + 1], &work->error))
			return;
	}
}

static gboolean
is_state(
	const RunWork *work,
	const gchar   *state
){
	return strcmp(axis_db_result_get_text(work->run, 0, U_STATE), state) == 0;
}

static gboolean
goes_on(const RunWork *work)
{
	return is_state(work, "waiting") || is_state(work, "running");
}

gchar *
axis_music_web_tags_time(gint64 seconds)
{
	const gint64 minutes = (seconds + 59) / 60;

	if (minutes < 90)
		return g_strdup_printf("about %" ID " %s", minutes, minutes == 1 ? "minute" : "minutes");
	return g_strdup_printf("about %" ID " hours", (minutes + 30) / 60);
}

static void
add_disks(
	HtmxNode      *card,
	const RunWork *work
){
	HtmxUl *list;
	guint i;

	if (axis_db_result_get_n_rows(work->disks) == 0)
		return;
	list = htmx_ul_new();
	for (i = 0; i < axis_db_result_get_n_rows(work->disks); i++) {
		g_autofree gchar *most = axis_web_browser_format_size(work->most[2 * i]);
		g_autofree gchar *held = axis_web_browser_format_size(work->most[2 * i + 1]);
		g_autofree gchar *text = g_strdup_printf("%s: Fix tags keeps %s of originals there, and may keep %s.%s",
			axis_db_result_get_text(work->disks, i, D_NAME), held, most, goes_on(work) && int_at(work->disks, i, D_PAUSED) != 0 ?
			" It writes nothing there now: this disk needs its room for imports. If other files are to stay there, stop this "
			"run, and then select Go on: Axis measures the room anew." : "");

		ADD(list, htmx_li_new_with_text(text));
	}
	ADD(card, list);
}

/* The songs that keep the originals of their albums, and why. */
static HtmxNode *
kept_card(AxisDbResult *kept)
{
	HtmxNode *card = axis_web_storage_card("Originals that Axis keeps");
	HtmxUl *list = htmx_ul_new();
	AxisWebActionRow *row;
	guint i;

	htmx_element_add_class(HTMX_ELEMENT(card), "tag-run");
	htmx_element_set_id(HTMX_ELEMENT(card), "run-kept");
	ADD(card, axis_web_storage_text(NULL, "The time of these originals is over. Axis keeps them, with the others of their "
		"albums, because of what it found when it read the songs. It changes neither file, and looks again each day."));
	for (i = 0; i < axis_db_result_get_n_rows(kept); i++) {
		g_autofree gchar *href = g_strdup_printf("/music/tags/albums/%s", axis_db_result_get_text(kept, i, 0));
		const gchar *file = axis_db_result_get_text(kept, i, 2);
		const gchar *slash = strrchr(file, '/');
		g_autofree gchar *shown = axis_library_name_display(slash != NULL ? slash + 1 : file);
		const gchar *words = axis_music_fix_file_reason_words(axis_db_result_get_text(kept, i, 3));
		g_autofree gchar *text = g_strdup_printf(", the file %s: %s.", shown, words != NULL ? words : "Axis kept it");
		HtmxLi *item = htmx_li_new();

		ADD(item, axis_web_browser_link(href, axis_db_result_get_text(kept, i, 1)));
		ADD(item, axis_music_web_tags_words(text));
		ADD(list, item);
	}
	ADD(card, list);
	row = axis_web_action_row_new(NULL);
	axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, AXIS_MUSIC_WEB_KEPT_PAGE, "See all the originals that Axis keeps");
	ADD(card, axis_web_action_row_end(row));
	return card;
}

/* Where the files are of albums whose library folder, or disk, was removed from
 * Axis after the run: the page that removed it said that this one keeps them. */
static HtmxNode *
gone_card(AxisDbResult *gone)
{
	HtmxNode *card = axis_web_storage_card("Files in a library folder that was removed from Axis");
	HtmxUl *list = NULL;
	const gchar *last = NULL;
	gint64 more;
	guint i;

	htmx_element_add_class(HTMX_ELEMENT(card), "tag-run");
	htmx_element_set_id(HTMX_ELEMENT(card), "run-gone");
	ADD(card, axis_web_storage_text(NULL, "Axis cannot put these originals back any more, and it does not delete them by itself. "
		"Each is in the recycle folder of its disk. While that disk is in Axis, you can let them go under Music, Tag plans:"));
	for (i = 0; i < axis_db_result_get_n_rows(gone); i++) {
		const gchar *album = axis_db_result_get_text(gone, i, 0);
		const gchar *disk = axis_db_result_get_text(gone, i, 6);
		const gchar *path = axis_db_result_get_text(gone, i, 3);
		const gchar *recycled = axis_db_result_get_text(gone, i, 7);
		const gchar *file_said = axis_db_result_get_text(gone, i, 5);
		const gchar *slash = strrchr(path, '/');
		g_autofree gchar *name = axis_library_name_display(slash != NULL ? slash + 1 : path);
		g_autofree gchar *place = recycled != NULL ? axis_library_name_display(recycled) : NULL;
		g_autofree gchar *text = strcmp(axis_db_result_get_text(gone, i, 4), "stuck") == 0 ? g_strdup_printf("%s: %s", name,
			file_said != NULL ? file_said : "Axis left it where it was.") : g_strdup_printf("%s: its original is at %s%s%s", name,
			disk != NULL ? disk : "", disk != NULL ? "/" : "", place);

		if (last == NULL || strcmp(last, album) != 0) {
			g_autofree gchar *href = g_strdup_printf("/music/tags/albums/%s", album);
			const gchar *said = axis_db_result_get_text(gone, i, 2);
			HtmxP *line = htmx_p_new();

			ADD(line, axis_web_browser_link(href, axis_db_result_get_text(gone, i, 1)));
			if (said != NULL) {
				g_autofree gchar *tail = g_strdup_printf(". %s", said);

				ADD(line, axis_music_web_tags_words(tail));
			}
			ADD(card, line);
			list = htmx_ul_new();
			ADD(card, list);
			last = album;
		}
		ADD(list, htmx_li_new_with_text(text));
	}
	more = int_at(gone, 0, 8) - (gint64)i;
	if (more > 0) {
		g_autofree gchar *text = g_strdup_printf("%" ID " more", more);

		ADD(list, htmx_li_new_with_text(text));
	}
	return card;
}

/* The progress.  While the run goes on, it asks for itself again. */
static HtmxNode *
status_block(
	HtmxRequest   *request,
	const RunWork *work
){
	HtmxDiv *block = htmx_div_new();
	HtmxNode *card = axis_web_storage_card("Progress");
	HtmxNode *counts;
	HtmxNode *undo;
	const gint64 files = int_at(work->run, 0, U_FILES);
	const gint64 files_done = int_at(work->run, 0, U_FILES_DONE);
	const gint64 bytes = int_at(work->run, 0, U_BYTES);
	const gint64 bytes_done = int_at(work->run, 0, U_BYTES_DONE);
	g_autofree gchar *all = axis_music_web_tags_counted(files, "file", "files");
	g_autofree gchar *size = axis_web_browser_format_size((guint64)bytes);
	g_autofree gchar *size_done = axis_web_browser_format_size((guint64)bytes_done);
	g_autofree gchar *far = g_strdup_printf("%" ID " of %s looked at, %s of %s.", files_done, all, size_done, size);

	htmx_element_set_id(HTMX_ELEMENT(block), "run-status");
	htmx_element_add_class(HTMX_ELEMENT(card), "tag-run");
	if (goes_on(work) || work->undo.goes_on) {
		g_autofree gchar *href = g_strdup_printf("/music/tags/runs/%" ID "/status", work->id);

		htmx_element_set_attribute(HTMX_ELEMENT(block), "hx-get", href);
		htmx_element_set_attribute(HTMX_ELEMENT(block), "hx-trigger", is_state(work, "running") || work->undo.runs ?
			"every 3s" : "every 60s");
		htmx_element_set_attribute(HTMX_ELEMENT(block), "hx-swap", "outerHTML");
	}
	ADD(card, axis_web_storage_text(NULL, is_state(work, "running") ? "Fix tags is writing." : is_state(work, "waiting") ?
		"This run waits." : is_state(work, "stopped") ? "This run was stopped. The albums that it did not come to are not "
		"confirmed any more." : "This run is done."));
	if (!goes_on(work) && work->go.undone && work->go.batch.albums > 0) {
		ADD(card, axis_web_storage_text(NULL, AXIS_MUSIC_FIX_UNDONE));
	} else if (!goes_on(work) && work->go.batch.albums > 0) {
		g_autofree gchar *left = axis_music_web_tags_counted(work->go.batch.albums, "album", "albums");
		g_autofree gchar *of = axis_music_web_tags_counted(work->go.batch.files, "file", "files");
		g_autofree gchar *said = g_strdup_printf("It has %s with %s left that it can go on with.%s%s", left, of,
			work->go.blocked != NULL ? " Not now: " : "", work->go.blocked != NULL ? work->go.blocked : "");

		ADD(card, axis_web_storage_text(NULL, said));
	}
	ADD(card, axis_web_storage_text(NULL, far));
	counts = axis_music_web_write_counts(work->albums);
	if (counts != NULL)
		ADD(card, counts);
	if (axis_db_result_get_n_rows(work->hand) > 0) {
		const gchar *file = axis_db_result_get_text(work->hand, 0, 3);
		const gchar *slash = file != NULL ? strrchr(file, '/') : NULL;
		g_autofree gchar *href = g_strdup_printf("/music/tags/albums/%s", axis_db_result_get_text(work->hand, 0, 0));
		g_autofree gchar *shown = file != NULL ? axis_library_name_display(slash != NULL ? slash + 1 : file) : NULL;
		g_autofree gchar *tail = shown != NULL ? g_strdup_printf(", the file %s.", shown) : g_strdup(".");
		HtmxP *line = htmx_p_new();

		ADD(line, axis_music_web_tags_words(strcmp(axis_db_result_get_text(work->hand, 0, 2), "writing") == 0 ? "Now: writing " :
			"Now: putting back the originals of "));
		ADD(line, axis_web_browser_link(href, axis_db_result_get_text(work->hand, 0, 1)));
		ADD(line, axis_music_web_tags_words(tail));
		ADD(card, line);
	}
	if (is_state(work, "waiting"))
		ADD(card, axis_music_web_write_waits(axis_db_result_get_text(work->run, 0, U_WAITS), int_at(work->run, 0, U_UNTIL),
			axis_db_result_get_text(work->run, 0, U_SAID)));
	if (goes_on(work) && files > files_done) {
		g_autofree gchar *time = axis_music_web_tags_time(axis_music_fix_run_seconds(bytes - bytes_done, (guint)MIN(files - files_done,
			G_MAXUINT), (guint)int_at(work->run, 0, U_RATE)));
		g_autofree gchar *said = g_strdup_printf("The rest takes %s of writing at %" ID " MB a second. The time in which the run "
			"waits comes on top.", time, int_at(work->run, 0, U_RATE));

		ADD(card, axis_web_storage_text("help", said));
	}
	add_disks(card, work);
	if (goes_on(work) && int_at(work->run, 0, U_STOP) != 0) {
		ADD(card, axis_web_storage_text("notice", AXIS_MUSIC_WEB_WRITE_STOPS));
	} else if (goes_on(work)) {
		AxisWebActionRow *row = axis_web_action_row_new(request);
		g_autofree gchar *path = g_strdup_printf("/music/tags/runs/%" ID "/stop", work->id);
		HtmxNode *form = axis_web_action_row_post(row, AXIS_WEB_ACTION_PLAIN, path, "Stop writing");

		ADD(form, axis_web_auth_hidden("from", "run"));
		ADD(card, axis_web_action_row_end(row));
	} else if (work->go.batch.albums > 0 && work->go.blocked == NULL) {
		AxisWebActionRow *row = axis_web_action_row_new(request);
		g_autofree gchar *path = g_strdup_printf("/music/tags/runs/%" ID "/go-on", work->id);

		axis_web_action_row_link(row, AXIS_WEB_ACTION_MAIN, path, "Go on");
		ADD(card, axis_web_action_row_end(row));
	}
	undo = axis_music_web_undo_card(request, &work->undo);
	if (undo != NULL)
		ADD(block, undo);
	ADD(block, card);
	if (axis_db_result_get_n_rows(work->says) > 0) {
		HtmxNode *others = axis_web_storage_card("Not written whole");

		htmx_element_add_class(HTMX_ELEMENT(others), "tag-run");
		ADD(others, axis_music_web_write_says_list(work->says));
		ADD(block, others);
	}
	if (axis_db_result_get_n_rows(work->kept) > 0)
		ADD(block, kept_card(work->kept));
	if (axis_db_result_get_n_rows(work->gone) > 0)
		ADD(block, gone_card(work->gone));
	return HTMX_NODE(block);
}

/* "01:00". */
static gchar *
clock_words(gint64 minute)
{
	return g_strdup_printf("%02" ID ":%02" ID, minute / 60, minute % 60);
}

static HtmxResponse *
run_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	RunWork *work = data;
	g_autoptr(HtmxDiv) content = NULL;
	g_autoptr(GString) said = NULL;
	g_autofree gchar *when = NULL;
	g_autofree gchar *plan = NULL;
	HtmxNode *card;
	HtmxNode *notice;
	HtmxNode *title;
	AxisWebActionRow *row;

	(void)self;
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (axis_db_result_get_n_rows(work->run) == 0)
		return axis_web_error_respond(request, 404, "Not found", "There is no such run. Its comparison may have been removed, "
			"with its album.");
	if (work->status) {
		g_autoptr(HtmxNode) block = status_block(request, work);
		g_autofree gchar *markup = htmx_element_render(HTMX_ELEMENT(block));
		HtmxResponse *response = htmx_response_new();

		htmx_response_set_content(response, markup);
		htmx_response_set_content_type(response, "text/html; charset=utf-8");
		htmx_response_add_header(response, "Vary", "HX-Request, HX-History-Restore-Request");
		/* It ended: the page is drawn again, whole. */
		if (!goes_on(work) && !work->undo.goes_on)
			htmx_response_add_header(response, "HX-Refresh", "true");
		return response;
	}
	content = htmx_div_new();
	title = HTMX_NODE(htmx_h1_new());
	htmx_node_set_text_content(title, "A run of Fix tags");
	ADD(content, title);
	notice = axis_music_web_write_notice(request);
	if (notice != NULL)
		ADD(content, notice);
	ADD(content, status_block(request, work));
	card = axis_web_storage_card("What was confirmed");
	htmx_element_add_class(HTMX_ELEMENT(card), "tag-run");
	when = axis_web_format_time(int_at(work->run, 0, U_AT) * G_USEC_PER_SEC, "");
	said = g_string_new(NULL);
	g_string_append_printf(said, "%s confirmed it at %s: %s.", axis_db_result_get_text(work->run, 0, U_BY), when,
		int_at(work->run, 0, U_ALBUM) > 0 ? axis_db_result_get_text(work->run, 0, U_LABEL) : "albums of a comparison");
	if (int_at(work->run, 0, U_FROM) >= 0) {
		g_autofree gchar *from = clock_words(int_at(work->run, 0, U_FROM));
		g_autofree gchar *to = clock_words(int_at(work->run, 0, U_TO));

		g_string_append_printf(said, " It writes only from %s to %s.", from, to);
	}
	if (axis_db_result_get_text(work->run, 0, U_GONE_BY) != NULL) {
		g_autofree gchar *again = axis_web_format_time(int_at(work->run, 0, U_GONE_AT) * G_USEC_PER_SEC, "");
		g_autofree gchar *out = axis_music_web_tags_counted(int_at(work->run, 0, U_GONE_OUT), "album", "albums");

		g_string_append_printf(said, " It ended early, and %s had it go on at %s.", axis_db_result_get_text(work->run, 0,
			U_GONE_BY), again);
		if (int_at(work->run, 0, U_GONE_OUT) > 0)
			g_string_append_printf(said, " %s stayed out of it, compared again, skipped or changed since, or taken by another "
				"run.", out);
	}
	ADD(card, axis_web_storage_text(NULL, said->str));
	if (axis_db_result_get_text(work->run, 0, U_UNDOES) != NULL)
		ADD(card, axis_web_storage_text(NULL, "It is an undo by the values. " AXIS_MUSIC_WEB_VALUES_WHAT));
	plan = int_at(work->run, 0, U_ALBUM) > 0 ? g_strdup_printf("/music/tags/albums/%" ID, int_at(work->run, 0, U_ALBUM)) :
		g_strdup_printf("/music/tags/plans/%" ID, int_at(work->run, 0, U_PLAN));
	row = axis_web_action_row_new(request);
	axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, plan, int_at(work->run, 0, U_ALBUM) > 0 ? "Open the album's tags" :
		"Open the comparison");
	if (axis_db_result_get_text(work->run, 0, U_UNDOES) != NULL) {
		g_autofree gchar *first = g_strdup_printf("/music/tags/runs/%" ID, int_at(work->run, 0, U_UNDOES));

		axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, first, "Open the run that it undoes");
	}
	if (work->undo.offer) {
		g_autofree gchar *undo = g_strdup_printf("/music/tags/runs/%" ID "/undo", work->id);

		axis_web_action_row_link(row, AXIS_WEB_ACTION_DANGER, undo, "Undo this run");
	}
	ADD(card, axis_web_action_row_end(row));
	ADD(content, card);
	return axis_web_page_respond(request, "A run of Fix tags", HTMX_NODE(content));
}

static HtmxResponse *
open_run(
	HtmxRequest *request,
	GHashTable  *params,
	AxisMusic   *self,
	gboolean     status
){
	const gchar *text = params != NULL ? g_hash_table_lookup(params, "id") : NULL;
	guint64 id = 0;
	RunWork *work;

	if (text == NULL || strlen(text) > 18 || !g_ascii_string_to_unsigned(text, 10, 1, G_MAXINT64, &id, NULL))
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	work = g_new0(RunWork, 1);
	work->id = (gint64)id;
	work->status = status;
	return axis_music_web_dispatch(self, request, run_run, run_done, work, run_work_free);
}

static HtmxResponse *
handle_run(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return open_run(request, params, user_data, FALSE);
}

static HtmxResponse *
handle_status(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return open_run(request, params, user_data, TRUE);
}

/* ── The last runs, on Tag plans ────────────────────────────────── */

gboolean
axis_music_web_runs_load(
	AxisMusic     *self,
	AxisDbResult **runs,
	GError       **error
){
	return axis_db_pool_exec(self->pool, "SELECT r.id, r.state, extract(epoch FROM r.confirmed_at)::bigint, count(a.id),"
		" count(a.id) FILTER (WHERE a.state = 'written'), t.title FROM music_tag_run r JOIN music_tag_plan p ON p.id = r.plan_id"
		" LEFT JOIN music_album m ON m.id = p.album_id LEFT JOIN meta_title t ON t.id = m.title_id LEFT JOIN music_tag_album a"
		" ON a.run_id = r.id GROUP BY r.id, t.title ORDER BY coalesce(r.gone_on_at, r.confirmed_at) DESC, r.id DESC LIMIT " G_STRINGIFY(RUNS_MOST), 0, NULL, runs, error);
}

HtmxNode *
axis_music_web_runs_card(AxisDbResult *runs)
{
	HtmxNode *card;
	HtmxUl *list;
	guint i;

	if (runs == NULL || axis_db_result_get_n_rows(runs) == 0)
		return NULL;
	card = axis_web_storage_card("The last runs of Fix tags");
	htmx_element_add_class(HTMX_ELEMENT(card), "tag-run");
	list = htmx_ul_new();
	for (i = 0; i < axis_db_result_get_n_rows(runs); i++) {
		const gchar *state = axis_db_result_get_text(runs, i, 1);
		const gchar *title = axis_db_result_get_text(runs, i, 5);
		g_autofree gchar *href = g_strdup_printf("/music/tags/runs/%s", axis_db_result_get_text(runs, i, 0));
		g_autofree gchar *when = axis_web_format_time(int_at(runs, i, 2) * G_USEC_PER_SEC, "");
		g_autofree gchar *albums = axis_music_web_tags_counted(int_at(runs, i, 3), "album", "albums");
		g_autofree gchar *label = g_strdup_printf("%s, %s", when, title != NULL ? title : albums);
		g_autofree gchar *tail = g_strdup_printf(": %s, %" ID " of %s written.", strcmp(state, "running") == 0 ? "writing now" :
			strcmp(state, "waiting") == 0 ? "waiting" : state, int_at(runs, i, 4), albums);
		HtmxLi *item = htmx_li_new();

		ADD(item, axis_web_browser_link(href, label));
		ADD(item, axis_music_web_tags_words(tail));
		ADD(list, item);
	}
	ADD(card, list);
	return card;
}

/* ── The notices ────────────────────────────────────────────────── */

/* The runs that left an album written in part, for which nothing better came
 * since: the newest run that had the album is the one that says how it is. */
#define IN_PART "SELECT a.run_id, count(*), min(t.title), min(a.album_id) FROM music_tag_album a JOIN music_album m" \
	" ON m.id = a.album_id JOIN meta_title t ON t.id = m.title_id JOIN music_tag_run r ON r.id = a.run_id" \
	" WHERE a.state = 'part_written' AND a.turned_at IS NULL AND r.state IN ('done', 'stopped') AND NOT EXISTS (SELECT 1 FROM music_tag_album n" \
	" WHERE n.album_id = a.album_id AND n.run_id IS NOT NULL AND n.id > a.id AND n.state <> 'not_written')" \
	" GROUP BY a.run_id ORDER BY a.run_id DESC LIMIT " G_STRINGIFY(AXIS_ATTENTION_MAX_OF_A_KIND)

/* The runs of albums of which a song was not as Fix tags left it, when Axis
 * looked before it let go of the originals: kept for it, for a week, or put
 * back; an album that is part written for it, until a later run has it. */
#define NOT_AS_LEFT "SELECT a.run_id, count(*), min(t.title), min(a.album_id) FROM music_tag_album a JOIN music_album m" \
	" ON m.id = a.album_id JOIN meta_title t ON t.id = m.title_id WHERE a.run_id IS NOT NULL AND ((a.turned_at IS NOT NULL" \
	" AND ((a.state = 'put_back' AND a.turned_at > now() - interval '7 days') OR (a.state = 'part_written' AND NOT EXISTS" \
	" (SELECT 1 FROM music_tag_album n WHERE n.album_id = a.album_id AND n.run_id IS NOT NULL AND n.id > a.id AND n.state" \
	" <> 'not_written')))) OR EXISTS (SELECT 1 FROM music_tag_file f JOIN music_tag_original o ON o.recycle_id = f.recycle_id" \
	" JOIN import_recycle c ON c.id = o.recycle_id WHERE f.tag_album_id = a.id AND o.reason <> 'root_removed' AND c.state = 'kept'" \
	" AND c.remove_after IS NULL AND o.since > now() - interval '7 days'))" \
	" GROUP BY a.run_id ORDER BY a.run_id DESC LIMIT " G_STRINGIFY(AXIS_ATTENTION_MAX_OF_A_KIND)

/* What the item says, and where it leads. */
static void
add_item(
	GPtrArray         *items,
	AxisAttentionItem *item,
	const gchar       *text,
	const gchar       *name,
	const gchar       *tail,
	const gchar       *href,
	const gchar       *page
){
	axis_attention_item_say(item, text, name, tail);
	axis_attention_item_link(item, href, page);
	g_ptr_array_add(items, item);
}

static gboolean
run_source(
	const AxisAttentionReading  *reading,
	GPtrArray                   *items,
	gpointer                     user_data,
	GError                     **error
){
	AxisMusic *self = user_data;
	g_autoptr(AxisDbResult) last = NULL;
	g_autoptr(AxisDbResult) disk = NULL;
	g_autoptr(AxisDbResult) part = NULL;
	g_autoptr(AxisDbResult) kept = NULL;
	guint i;

	/* Off, the pages answer 404: no notice links there. */
	if (self->pool == NULL || axis_music_provider(self) == NULL)
		return TRUE;
	/* (A run that a person stopped before it wrote anything says nothing.) */
	if (!axis_db_pool_query_bounded(self->pool, "SELECT r.id, r.state, r.waits_for, (r.ended_at > now() - interval '7 days')"
	        "::integer, count(a.id) FILTER (WHERE a.state IN ('written', 'undone')), count(a.id) FILTER (WHERE a.state = 'put_back'),"
	        " count(a.id) FILTER (WHERE a.state = 'not_written'), count(a.id) FILTER (WHERE a.state = 'part_written'),"
	        " min(t.title), r.gone_on FROM music_tag_run r LEFT JOIN music_tag_album a ON a.run_id = r.id LEFT JOIN music_album m"
	        " ON m.id = a.album_id LEFT JOIN meta_title t ON t.id = m.title_id WHERE r.id = (SELECT id FROM music_tag_run ORDER"
	        " BY coalesce(gone_on_at, confirmed_at) DESC, id DESC LIMIT 1) GROUP BY r.id", reading->deadline_ms, &last,
	        error) ||
	    !axis_db_pool_query_bounded(self->pool, "SELECT v.name FROM music_tag_run_disk d JOIN music_tag_run r ON r.id = d.run_id"
	        " JOIN volume v ON v.id = d.volume_id WHERE d.paused AND r.state IN ('waiting', 'running') ORDER BY v.name",
	        reading->deadline_ms, &disk, error) ||
	    !axis_db_pool_query_bounded(self->pool, IN_PART, reading->deadline_ms, &part, error) ||
	    !axis_db_pool_query_bounded(self->pool, NOT_AS_LEFT, reading->deadline_ms, &kept, error))
		return FALSE;
	if (axis_db_result_get_n_rows(last) > 0) {
		const gchar *run = axis_db_result_get_text(last, 0, 0);
		const gchar *state = axis_db_result_get_text(last, 0, 1);
		const gchar *waits = axis_db_result_get_text(last, 0, 2);
		/* (Higher each time that it goes on: what it says then is new.) */
		const gint64 number = int_at(last, 0, 0) + int_at(last, 0, 9);
		const gint64 written = int_at(last, 0, 4);
		const gint64 back = int_at(last, 0, 5);
		const gint64 not = int_at(last, 0, 6);
		const gint64 in_part = int_at(last, 0, 7);
		g_autofree gchar *page = g_strdup_printf("/music/tags/runs/%s", run);

		/* (Nothing to say of a run whose albums are gone, or of one that ended
		 * in part alone, which has a notice of its own.) */
		if (int_at(last, 0, 3) != 0 && written + back + not == 1 && in_part == 0) {
			add_item(items, axis_attention_item_new("music.fix_run", run, AXIS_ATTENTION_LOOK, 1, number),
				strcmp(state, "done") == 0 ? "Fix tags is done: " : "Fix tags was stopped: ", axis_db_result_get_text(last, 0, 8),
				written > 0 ? " is written." : back > 0 ? " has its original files back." : " is not written.", page,
				"Open the run");
		} else if (int_at(last, 0, 3) != 0 && written + back + not > 0) {
			g_autofree gchar *albums = axis_music_web_tags_counted(written, "album", "albums");
			g_autoptr(GString) text = g_string_new(NULL);

			g_string_append_printf(text, "Fix tags %s: %s written", strcmp(state, "done") == 0 ? "is done" : "was stopped",
				albums);
			if (back > 0)
				g_string_append_printf(text, ", %" ID " put back", back);
			if (not > 0)
				g_string_append_printf(text, ", %" ID " not written", not);
			if (in_part > 0)
				g_string_append_printf(text, ", %" ID " written in part", in_part);
			g_string_append_c(text, '.');
			add_item(items, axis_attention_item_new("music.fix_run", run, AXIS_ATTENTION_LOOK, 1, number), text->str, NULL, NULL, page, "Open the run");
		}
		if (axis_db_result_get_n_rows(disk) > 0) {
			const guint more = axis_db_result_get_n_rows(disk) - 1;
			g_autofree gchar *tail = more == 0 ? g_strdup(" needs its room for imports.") : g_strdup_printf(" and %u other %s need "
				"their room for imports.", more, more == 1 ? "disk" : "disks");

			add_item(items, axis_attention_item_new("music.fix_paused", run, AXIS_ATTENTION_WAITING, 1, number),
				"Fix tags paused: ",
				axis_db_result_get_text(disk, 0, 0), tail, page, "Open the run");
		} else if (strcmp(state, "waiting") == 0 && g_strcmp0(waits, "retention") == 0) {
			add_item(items, axis_attention_item_new("music.fix_paused", run, AXIS_ATTENTION_WAITING, 1, number),
				"Fix tags paused: Keep replaced files is set to "
				"less than a day, and Fix tags keeps each original at least a day.", NULL, NULL,
				"/admin/settings#setting-import-recycle_retention", "Open Keep replaced files");
		}
	}
	for (i = 0; i < axis_db_result_get_n_rows(part); i++) {
		const gchar *run = axis_db_result_get_text(part, i, 0);
		const gint64 albums = int_at(part, i, 1);
		g_autofree gchar *href = albums == 1 ? g_strdup_printf("/music/tags/albums/%s", axis_db_result_get_text(part, i, 3)) :
			g_strdup_printf("/music/tags/runs/%s", run);
		g_autofree gchar *tail = albums == 1 ? g_strdup(" only in part. Some of its files have the new tags, and some are the "
			"originals.") : g_strdup_printf(" and %" ID " other %s only in part. Some of their files have the new tags, and some "
			"are the originals.", albums - 1, albums == 2 ? "album" : "albums");

		add_item(items, axis_attention_item_new("music.fix_album", run, AXIS_ATTENTION_WAITING, (guint64)albums,
			int_at(part, i, 0)), "Fix tags wrote ",
			axis_db_result_get_text(part, i, 2), tail, href, albums == 1 ? "Open the album's tags" : "Open the run");
	}
	for (i = 0; i < axis_db_result_get_n_rows(kept); i++) {
		const gchar *run = axis_db_result_get_text(kept, i, 0);
		const gint64 albums = int_at(kept, i, 1);
		g_autofree gchar *href = albums == 1 ? g_strdup_printf("/music/tags/albums/%s", axis_db_result_get_text(kept, i, 3)) :
			g_strdup_printf("/music/tags/runs/%s", run);
		g_autofree gchar *tail = albums == 1 ? g_strdup(" is not as Fix tags left it. Its page says what Axis found and did.") :
			g_strdup_printf(" and %" ID " other %s are not as Fix tags left them. The run's page says what Axis found and did.",
				albums - 1, albums == 2 ? "album" : "albums");

		add_item(items, axis_attention_item_new("music.fix_kept", run, AXIS_ATTENTION_WAITING, (guint64)albums,
			int_at(kept, i, 0)), albums == 1 ? "A song of " : "Songs of ", axis_db_result_get_text(kept, i, 2), tail, href,
			albums == 1 ? "Open the album's tags" : "Open the run");
	}
	return TRUE;
}

void
axis_music_web_tags_run_register(
	AxisMusic *self,
	AxisWeb   *web
){
	axis_web_add_attention_source(web, "the runs of Fix tags", run_source, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/music/tags/runs/:id", AXIS_WEB_ROUTE_ADMIN, handle_run, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/music/tags/runs/:id/status", AXIS_WEB_ROUTE_ADMIN, handle_status, self);
}
