/*
 * axis-music-web-tags-album.c - Tag plans: an album's plan, its Tags card, and
 * the files that a comparison leaves as they are
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 *   GET  /music/tags/albums/:id           the last comparison of the album
 *                                         (music_album) :id: each file with
 *                                         its values now and after (page=)
 *   GET  /music/tags/plans/:id/left       the files that the comparison :id
 *                                         leaves as they are for one reason
 *                                         (reason=, page=)
 *
 * And the Tags card of an album's page.  (add-music-module, stage 6, task 8.5;
 * design.md section 13.)  All of it reads the database alone, is an
 * administrator's, and has no button but the one that compares the album
 * again.  The values shown come out of files that other programs wrote: each
 * is drawn as text, and a long one is cut by the database.
 */

#include "modules/music/axis-music-private.h"

#include <string.h>

#include "web/axis-web-action-row.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-private.h"
#include "web/axis-web-storage-private.h"
#include "web/axis-web-table.h"
#include "web/axis-web-titles.h"

#define ADD axis_web_storage_add
#define ID  G_GINT64_FORMAT

/* Files on a page: with their changes, and of the list of those left. */
#define FILES_PAGE 25
#define LEFT_PAGE  100
/* The most characters of a value that are shown. */
#define VALUE_CHARS 300

/* ── Pieces ─────────────────────────────────────────────────────── */

static gint64
number_of(const gchar *text)
{
	guint64 value = 0;

	if (text == NULL || text[0] == '\0' || strlen(text) > 18 ||
	    !g_ascii_string_to_unsigned(text, 10, 1, G_MAXINT64, &value, NULL))
		return 0;
	return (gint64)value;
}

static gint64
param_id(GHashTable *params)
{
	return number_of(params != NULL ? g_hash_table_lookup(params, "id") : NULL);
}

static gint64
int_at(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	gint64 value = 0;

	return axis_db_result_get_int64(result, row, column, &value) ? value : 0;
}

/* A heading of @level (1 to 3) whose name comes from outside. */
static HtmxNode *
name_heading(
	guint        level,
	const gchar *before,
	HtmxNode    *name
){
	HtmxNode *node = level == 1 ? HTMX_NODE(htmx_h1_new()) : HTMX_NODE(htmx_h3_new());
	HtmxBdi *bdi = htmx_bdi_new();

	if (before != NULL)
		ADD(node, axis_music_web_tags_words(before));
	ADD(bdi, name);
	ADD(node, bdi);
	return node;
}

/* "3:05". */
static gchar *
length_words(gint64 ms)
{
	const gint64 s = (ms + 500) / 1000;

	return s >= 3600 ? g_strdup_printf("%" ID ":%02d:%02d", s / 3600, (gint)(s / 60 % 60), (gint)(s % 60)) :
		g_strdup_printf("%" ID ":%02d", s / 60, (gint)(s % 60));
}

/* ── The Tags card of an album's page ───────────────────────────── */

struct _AxisMusicAlbumTags
{
	gint64               album_id;
	/* Its last comparison that was stored. */
	gboolean             compared;
	gboolean             left_out;
	gchar               *reason;	/* (nullable) a code; %NULL when a person skipped it */
	gint64               compared_at;	/* seconds */
	gint64               files;
	gint64               changing;
	gint64               left;
	gint64               fields;	/* the values that a write would change */
	/* A newer one, still to be made, or that failed. */
	gint64               plan;	/* 0: there is none */
	gboolean             failed;
	gchar               *error;
	AxisMusicFixPlanNow  now;
	gchar               *why;
	/* The comparison that goes on and has the album, and how the album is in
	 * it. */
	AxisMusicFixRunning *running;	/* (nullable) */
	gboolean             waits;	/* it is still to be compared there */
	gboolean             in_hand;	/* and its files are being read */
	gchar               *trouble;	/* (nullable) and could not be read, for this reason */
	gint64               try_at;	/* and is tried again then, in seconds */
	gboolean             read_only;	/* read-only storage is on */
};

void
axis_music_album_tags_free(AxisMusicAlbumTags *tags)
{
	g_free(tags->reason);
	g_free(tags->error);
	g_free(tags->why);
	g_free(tags->trouble);
	axis_music_fix_running_free(tags->running);
	g_free(tags);
}

gboolean
axis_music_album_tags_load(
	AxisMusic            *self,
	gint64                album_id,
	AxisMusicAlbumTags  **tags,
	GError              **error
){
	g_autoptr(AxisDbResult) songs = NULL;
	g_autoptr(AxisDbResult) last = NULL;
	g_autoptr(AxisDbResult) newer = NULL;
	g_autoptr(AxisMusicFixRunning) running = NULL;
	g_autofree gchar *id = g_strdup_printf("%" ID, album_id);
	const gchar *params[1] = { id };
	AxisMusicAlbumTags *t;

	*tags = NULL;
	if (!axis_db_pool_exec(self->pool, "SELECT 1 FROM music_file WHERE album_id = $1::bigint LIMIT 1", 1, params, &songs,
	        error))
		return FALSE;
	if (axis_db_result_get_n_rows(songs) == 0)
		return TRUE;
	if (!axis_db_pool_exec(self->pool, "SELECT (a.state <> 'planned')::integer, a.reason,"
	        " extract(epoch FROM a.compared_at)::bigint, count(DISTINCT f.id), count(DISTINCT f.id) FILTER (WHERE f.verdict ="
	        " 'changes'), count(DISTINCT f.id) FILTER (WHERE f.verdict = 'left'), count(c.id) FROM (SELECT * FROM"
	        " music_tag_album WHERE album_id = $1::bigint AND state IN ('planned', 'left', 'skipped') ORDER BY id DESC"
	        " LIMIT 1) a LEFT JOIN music_tag_file f ON f.tag_album_id = a.id LEFT JOIN music_tag_change c"
	        " ON c.tag_file_id = f.id AND f.verdict = 'changes' AND c.action IN ('added', 'changed', 'style', 'removed')"
	        " GROUP BY a.id, a.state, a.reason, a.compared_at", 1, params, &last, error) ||
	    !axis_db_pool_exec(self->pool, "SELECT a.plan_id, (a.state = 'failed')::integer, a.error"
	        " FROM music_tag_album a WHERE a.album_id = $1::bigint AND a.state IN ('to_compare', 'failed') AND a.id >"
	        " coalesce((SELECT max(b.id)"
	        " FROM music_tag_album b WHERE b.album_id = $1::bigint AND b.state IN ('planned', 'left', 'skipped')), 0)"
	        " ORDER BY a.id DESC LIMIT 1", 1, params, &newer, error) ||
	    !axis_music_fix_running(self, AXIS_MUSIC_FIX_SCOPE_ALBUM, album_id, &running, error))
		return FALSE;
	t = g_new0(AxisMusicAlbumTags, 1);
	t->album_id = album_id;
	t->read_only = axis_storage_is_read_only_mode(self->storage);
	t->running = g_steal_pointer(&running);
	if (t->running != NULL) {
		g_autoptr(AxisDbResult) row = NULL;
		g_autofree gchar *plan = g_strdup_printf("%" ID, t->running->plan);
		const gchar *of[2] = { id, plan };

		/* (begun_at is set while the job reads the album's files.) */
		if (!axis_db_pool_exec(self->pool, "SELECT (begun_at IS NOT NULL)::integer, error, extract(epoch FROM try_at)::bigint"
		        " FROM music_tag_album WHERE album_id = $1::bigint AND plan_id = $2::bigint AND state = 'to_compare'", 2, of,
		        &row, error)) {
			axis_music_album_tags_free(t);
			return FALSE;
		}
		t->waits = axis_db_result_get_n_rows(row) > 0;
		if (t->waits) {
			t->in_hand = int_at(row, 0, 0) != 0;
			t->trouble = g_strdup(axis_db_result_get_text(row, 0, 1));
			t->try_at = int_at(row, 0, 2);
		}
	}
	if (axis_db_result_get_n_rows(last) > 0) {
		t->compared = TRUE;
		t->left_out = int_at(last, 0, 0) != 0;
		t->reason = g_strdup(axis_db_result_get_text(last, 0, 1));
		t->compared_at = int_at(last, 0, 2);
		t->files = int_at(last, 0, 3);
		t->changing = int_at(last, 0, 4);
		t->left = int_at(last, 0, 5);
		t->fields = int_at(last, 0, 6);
	}
	if (axis_db_result_get_n_rows(newer) > 0) {
		t->plan = int_at(newer, 0, 0);
		t->failed = int_at(newer, 0, 1) != 0;
		t->error = g_strdup(axis_db_result_get_text(newer, 0, 2));
		if (!axis_music_fix_plan_look(self, t->plan, &t->now, &t->why, error)) {
			axis_music_album_tags_free(t);
			return FALSE;
		}
	}
	*tags = t;
	return TRUE;
}

/* What the last comparison found, in one line. */
static gchar *
found_line(const AxisMusicAlbumTags *t)
{
	g_autofree gchar *files = axis_music_web_tags_counted(t->files, "file", "files");
	g_autofree gchar *fields = axis_music_web_tags_counted(t->fields, "value", "values");
	GString *out;

	if (t->left_out)
		return g_strdup_printf("Axis leaves this album out. %s", t->reason == NULL ? "A person left it out." :
			axis_music_fix_album_reason_words(t->reason) != NULL ? axis_music_fix_album_reason_words(t->reason) : "");
	out = g_string_new(NULL);
	if (t->changing > 0)
		g_string_append_printf(out, "%s: %s would change in %" ID " of them.", files, fields, t->changing);
	else
		g_string_append_printf(out, "%s: nothing would change.", files);
	if (t->left > 0)
		g_string_append_printf(out, " %" ID " %s.", t->left, t->left == 1 ? "is left as it is" : "are left as they are");
	return g_string_free(out, FALSE);
}

/* What a comparison that goes on does with the album. */
static HtmxNode *
running_text(const AxisMusicAlbumTags *t)
{
	g_autofree gchar *far = axis_music_web_tags_running(t->running);
	g_autofree gchar *said = NULL;

	if (t->in_hand)
		return axis_web_storage_text("notice", "This album is being compared now.");
	if (t->trouble != NULL) {
		g_autofree gchar *when = axis_web_format_time(t->try_at * G_USEC_PER_SEC, "now");

		said = g_strdup_printf("This album could not be read: %s The next try is at %s.", t->trouble, when);
		return axis_web_storage_text("notice notice-warning", said);
	}
	if (t->waits && t->running->same)
		return axis_web_storage_text("notice", "This album waits for its turn: Axis makes one comparison at a time.");
	if (t->waits)
		said = g_strdup_printf("This album waits for its turn in a comparison that goes on: %s. To compare it by itself, "
			"open that comparison and stop it first.", far);
	else
		said = g_strdup_printf("A comparison that goes on is done with this album already: %s. To compare the album again, "
			"open that comparison and stop it first, or wait until it ends.", far);
	return axis_web_storage_text("notice", said);
}

HtmxNode *
axis_music_web_tags_card(
	AxisMusic                 *self,
	HtmxRequest               *request,
	const AxisMusicAlbumTags  *t,
	gboolean                   on_plan
){
	HtmxNode *card = axis_web_storage_card("Tags");
	AxisWebActionRow *row = axis_web_action_row_new(request);
	const gint64 plan_id = t->running != NULL ? t->running->plan : t->failed ? 0 : t->plan;
	const gboolean has_plan = t->compared && !t->left_out;
	g_autofree gchar *plan = g_strdup_printf("/music/tags/plans/%" ID, plan_id);
	g_autofree gchar *album = g_strdup_printf("/music/tags/albums/%" ID, t->album_id);
	HtmxP *line;

	htmx_element_set_id(HTMX_ELEMENT(card), "tags");
	if (t->compared) {
		g_autofree gchar *found = found_line(t);
		g_autofree gchar *when = axis_web_format_time(t->compared_at * G_USEC_PER_SEC, "");
		g_autofree gchar *said = g_strdup_printf("Last compared at %s.", when);

		ADD(card, axis_web_storage_text(NULL, found));
		ADD(card, axis_web_storage_text("help", said));
	} else {
		ADD(card, axis_web_storage_text(NULL, "Axis can compare the tags of this album's files with what MusicBrainz says, "
			"and list what it would change."));
	}
	if (t->failed) {
		g_autofree gchar *said = g_strdup_printf("The last comparison could not read this album: %s", t->error != NULL ?
			t->error : "Axis does not know why.");

		ADD(card, axis_web_storage_text("notice notice-warning", said));
	} else if (t->running == NULL && t->plan > 0 && t->why != NULL) {
		g_autofree gchar *said = g_strdup_printf("%s This album was not compared by then.", t->why);

		ADD(card, axis_web_storage_text("notice", said));
	} else if (t->running == NULL && t->plan > 0 && t->now == AXIS_MUSIC_FIX_PLAN_COMPARING) {
		ADD(card, axis_web_storage_text("notice", "The comparison that this album waits in is being stopped."));
	}
	if (t->running != NULL)
		ADD(card, running_text(t));
	if (t->read_only)
		ADD(card, axis_web_storage_text("notice", AXIS_MUSIC_FIX_READ_ONLY_WORDS));
	line = htmx_p_new();
	htmx_element_add_class(HTMX_ELEMENT(line), "help");
	ADD(line, axis_music_web_tags_words(axis_music_fix_tags(self) ? "Comparing only reads the files. Fix tags is on in " :
		"Comparing only reads the files. Fix tags is off in "));
	ADD(line, axis_web_browser_link("/music/settings#fix-tags", "Music settings"));
	ADD(line, axis_music_web_tags_words(", and this version of Axis cannot write the tags of files in your library."));
	ADD(card, line);
	/* (An album that is left out has no plan to read.) */
	if (has_plan && !on_plan)
		axis_web_action_row_link(row, AXIS_WEB_ACTION_MAIN, album, "Open the plan");
	if (plan_id > 0)
		axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, plan, "Open the comparison");
	if (t->read_only)
		axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, AXIS_MUSIC_WEB_READ_ONLY_PLACE, AXIS_MUSIC_WEB_READ_ONLY_LABEL);
	else if (t->running == NULL)
		axis_music_web_tags_scope(axis_web_action_row_post(row, has_plan ? AXIS_WEB_ACTION_PLAIN : AXIS_WEB_ACTION_MAIN,
			"/music/tags/compare", t->compared ? "Compare again" : "Compare tags"), "album", t->album_id);
	if (axis_web_action_row_is_empty(row))
		axis_web_action_row_free(row);
	else
		ADD(card, axis_web_action_row_end(row));
	return card;
}

/* ── An album's plan ────────────────────────────────────────────── */

typedef struct
{
	gint64              id;	/* music_album */
	guint               page;
	AxisDbResult       *album;	/* no row: there is no such album */
	AxisMusicAlbumTags *tags;
	AxisDbResult       *plan;	/* no row: it was never compared */
	AxisDbResult       *counts;	/* by action */
	AxisDbResult       *left;	/* by reason */
	AxisDbResult       *files;
	AxisDbResult       *changes;	/* of those files */
	GError             *error;
} AlbumWork;

/* The columns of AlbumWork.plan. */
enum { A_ID, A_STATE, A_REASON, A_CERTAIN, A_CANDIDATES, A_WHOLE, A_COMPARED, A_FILES, A_CHANGING, A_MATCHING, A_ID3V1,
	A_APEV2, A_APEV2_FIELDS };
/* Of AlbumWork.files. */
enum { F_ID, F_PATH, F_VERDICT, F_REASON, F_LENGTH, F_TRACK_LENGTH, F_OUTLIER, F_AUDIO, F_SAME };
/* Of AlbumWork.changes. */
enum { C_FILE, C_FIELD, C_KEY, C_ACTION, C_WHY, C_BEFORE, C_AFTER, C_UNREADABLE };

static void
album_work_free(gpointer data)
{
	AlbumWork *work = data;

	g_clear_pointer(&work->album, axis_db_result_free);
	g_clear_pointer(&work->tags, axis_music_album_tags_free);
	g_clear_pointer(&work->plan, axis_db_result_free);
	g_clear_pointer(&work->counts, axis_db_result_free);
	g_clear_pointer(&work->left, axis_db_result_free);
	g_clear_pointer(&work->files, axis_db_result_free);
	g_clear_pointer(&work->changes, axis_db_result_free);
	g_clear_error(&work->error);
	g_free(work);
}

static void
album_run(
	AxisMusic *self,
	gpointer   data
){
	AlbumWork *work = data;
	g_autofree gchar *id = g_strdup_printf("%" ID, work->id);
	g_autofree gchar *offset = g_strdup_printf("%u", (work->page - 1) * FILES_PAGE);
	g_autoptr(GString) shown = g_string_new("{");
	const gchar *params[3] = { id, G_STRINGIFY(FILES_PAGE), offset };
	guint i;

	if (!axis_db_pool_exec(self->pool, "SELECT t.title FROM music_album a JOIN meta_title t ON t.id = a.title_id"
	        " WHERE a.id = $1::bigint", 1, params, &work->album, &work->error) ||
	    axis_db_result_get_n_rows(work->album) == 0 ||
	    !axis_music_album_tags_load(self, work->id, &work->tags, &work->error) ||
	    !axis_db_pool_exec(self->pool, "SELECT a.id, a.state, a.reason, a.certain_by, cardinality(a.candidates),"
	        " a.candidates_whole::integer, extract(epoch FROM a.compared_at)::bigint, count(f.id), count(*) FILTER (WHERE"
	        " f.verdict = 'changes'), count(*) FILTER (WHERE f.verdict = 'matches'), count(*) FILTER (WHERE f.id3v1),"
	        " count(*) FILTER (WHERE f.apev2), count(*) FILTER (WHERE f.apev2_keys <> '{}')"
	        " FROM (SELECT * FROM music_tag_album WHERE album_id = $1::bigint AND state IN"
	        " ('planned', 'left', 'skipped') ORDER BY id DESC LIMIT 1) a LEFT JOIN music_tag_file f ON f.tag_album_id = a.id"
	        " GROUP BY a.id, a.state, a.reason, a.certain_by, a.candidates, a.candidates_whole, a.compared_at", 1, params,
	        &work->plan, &work->error) ||
	    axis_db_result_get_n_rows(work->plan) == 0)
		return;
	params[0] = axis_db_result_get_text(work->plan, 0, A_ID);
	if (!axis_db_pool_exec(self->pool, "SELECT c.action, count(*) FROM music_tag_file f JOIN music_tag_change c"
	        " ON c.tag_file_id = f.id WHERE f.tag_album_id = $1::bigint AND f.verdict = 'changes' GROUP BY c.action", 1,
	        params, &work->counts, &work->error) ||
	    !axis_db_pool_exec(self->pool, "SELECT reason, count(*) FROM music_tag_file WHERE tag_album_id = $1::bigint"
	        " AND verdict = 'left' GROUP BY reason ORDER BY count(*) DESC, reason", 1, params, &work->left, &work->error) ||
	    !axis_db_pool_exec(self->pool, "SELECT f.id, f.rel_path, f.verdict, f.reason, f.length_ms, f.track_length_ms,"
	        " f.outlier::integer, f.audio, (SELECT count(*) FROM music_tag_change c WHERE c.tag_file_id = f.id AND c.action"
	        " = 'same') FROM music_tag_file f WHERE f.tag_album_id = $1::bigint ORDER BY f.rel_path, f.id LIMIT $2::bigint"
	        " OFFSET $3::bigint", 3, params, &work->files, &work->error))
		return;
	for (i = 0; i < axis_db_result_get_n_rows(work->files); i++)
		g_string_append_printf(shown, "%s%s", i > 0 ? "," : "", axis_db_result_get_text(work->files, i, F_ID));
	g_string_append_c(shown, '}');
	params[0] = shown->str;
	/* (One character more than is shown says that there is more.) */
	(void)axis_db_pool_exec(self->pool, "SELECT tag_file_id, field, key, action, why, left(before, "
		G_STRINGIFY(VALUE_CHARS) " + 1), left(after, " G_STRINGIFY(VALUE_CHARS) " + 1), (before IS NULL AND before_bytes"
		" IS NOT NULL)::integer FROM music_tag_change WHERE tag_file_id = ANY ($1::bigint[]) AND action <> 'same'"
		" ORDER BY tag_file_id, id", 1, params, &work->changes, &work->error);
}

/* Which release the files are of, and what Axis would write because of it. */
static HtmxNode *
release_text(AlbumWork *work)
{
	const gchar *certain = axis_db_result_get_text(work->plan, 0, A_CERTAIN);
	const gint64 candidates = int_at(work->plan, 0, A_CANDIDATES);
	g_autofree gchar *album = NULL;
	g_autofree gchar *text = NULL;
	HtmxP *line;

	if (certain != NULL)
		return axis_web_storage_text(NULL, strcmp(certain, "person") == 0 ? "Axis is sure which release this is: a person "
			"chose it." : strcmp(certain, "files") == 0 ? "Axis is sure which release this is: the files name it." :
			strcmp(certain, "only_fit") == 0 ? "Axis is sure which release this is: no other release fits the files." :
			"Axis is sure which release this is: the files' tags name another edition, which they do not fit.");
	line = htmx_p_new();
	album = g_strdup_printf("/music/albums/%" ID "#releases", work->id);
	if (int_at(work->plan, 0, A_WHOLE) != 0 && candidates > 1)
		text = g_strdup_printf("Axis is not sure which edition these files are: they may be any of %" ID ". It would keep the "
			"facts of their release, their date and the numbers of tracks and discs as they are, and each value that these "
			"editions write differently. To have the rest written too, ", candidates);
	else
		text = g_strdup("Axis is not sure which edition these files are. It would write only the album's MusicBrainz id and "
			"the original date, and keep everything else as it is. To have the rest written too, ");
	htmx_element_add_class(HTMX_ELEMENT(line), "notice");
	ADD(line, axis_music_web_tags_words(text));
	ADD(line, axis_web_browser_link(album, "choose the release on the album's page"));
	ADD(line, axis_music_web_tags_words(", and compare the album again."));
	return HTMX_NODE(line);
}

static gint64
action_count(
	AlbumWork   *work,
	const gchar *action
){
	guint i;

	for (i = 0; i < axis_db_result_get_n_rows(work->counts); i++) {
		if (g_strcmp0(axis_db_result_get_text(work->counts, i, 0), action) == 0)
			return int_at(work->counts, i, 1);
	}
	return 0;
}

/* What a write would do to the album, in numbers. */
static HtmxNode *
numbers_card(AlbumWork *work)
{
	HtmxNode *card = axis_web_storage_card("What Axis would change");
	const gint64 matching = int_at(work->plan, 0, A_MATCHING);
	const gint64 id3v1 = int_at(work->plan, 0, A_ID3V1);
	const gint64 apev2 = int_at(work->plan, 0, A_APEV2);
	const gint64 fields = int_at(work->plan, 0, A_APEV2_FIELDS);
	const guint reasons = axis_db_result_get_n_rows(work->left);
	g_autofree gchar *files = axis_music_web_tags_counted(int_at(work->plan, 0, A_FILES), "file", "files");
	g_autofree gchar *when = axis_web_format_time(int_at(work->plan, 0, A_COMPARED) * G_USEC_PER_SEC, "");
	g_autofree gchar *compared = g_strdup_printf("Compared at %s. A file that changed since is not in this list as it is "
		"now: compare the album again.", when);
	g_autoptr(GString) text = g_string_new(NULL);
	guint i;

	htmx_element_set_id(HTMX_ELEMENT(card), "changes");
	if (int_at(work->plan, 0, A_CHANGING) > 0)
		g_string_append_printf(text, "Axis would change %" ID " of %s. Values: %" ID " changed, %" ID " in style only, %" ID
			" added, %" ID " removed.", int_at(work->plan, 0, A_CHANGING), files, action_count(work, "changed"),
			action_count(work, "style"), action_count(work, "added"), action_count(work, "removed"));
	else
		g_string_append_printf(text, "Axis would change none of %s.", files);
	if (matching > 0)
		g_string_append_printf(text, " %" ID " %s.", matching, matching == 1 ? "matches already" : "match already");
	ADD(card, axis_web_storage_text(NULL, text->str));
	if (reasons > 0) {
		HtmxUl *list = htmx_ul_new();

		ADD(card, axis_web_storage_text(NULL, "Why Axis leaves a file as it is, and how many files. Axis does not touch "
			"such a file, and you need to do nothing about it:"));
		for (i = 0; i < reasons; i++) {
			const gchar *words = axis_music_fix_file_reason_words(axis_db_result_get_text(work->left, i, 0));
			g_autofree gchar *count = axis_music_web_tags_counted(int_at(work->left, i, 1), "file", "files");
			g_autofree gchar *item = g_strdup_printf("%s: %s", words != NULL ? words : "For another reason", count);

			ADD(list, htmx_li_new_with_text(item));
		}
		ADD(card, list);
	}
	if (id3v1 > 0 || apev2 > 0) {
		g_autofree gchar *some = g_strdup_printf("After the audio, %" ID " of them %s an old ID3v1 tag, and %" ID " an APEv2 "
			"tag. Axis would leave those as they are; some players show their values for what the new tag does not have.",
			id3v1, id3v1 == 1 ? "has" : "have", apev2);

		ADD(card, axis_web_storage_text(NULL, some));
	}
	if (fields > 0) {
		g_autofree gchar *some = axis_music_web_tags_counted(fields, "APEv2 tag holds a title, an artist or other values that "
			"Axis writes. A player that reads it may show those in place of the new tag's.", "APEv2 tags hold titles, artists "
			"or other values that Axis writes. A player that reads them may show those in place of the new tag's.");

		ADD(card, axis_web_storage_text(NULL, some));
	}
	ADD(card, axis_web_storage_text("help", compared));
	return card;
}

/* A value out of a file, or one that Axis would write; "-" for none. */
static HtmxNode *
value_cell(
	const gchar *value,
	gboolean     unreadable
){
	HtmxTd *cell;
	HtmxBdi *bdi;
	g_autofree gchar *cut = NULL;

	if (value == NULL)
		return HTMX_NODE(htmx_td_new_with_text(unreadable ? "Not readable as text" : "-"));
	cell = htmx_td_new();
	bdi = htmx_bdi_new();
	if (g_utf8_strlen(value, -1) > VALUE_CHARS) {
		g_autofree gchar *begins = g_utf8_substring(value, 0, VALUE_CHARS);

		cut = g_strconcat(begins, " ...", NULL);
	}
	htmx_node_set_text_content(HTMX_NODE(bdi), cut != NULL ? cut : value);
	ADD(cell, bdi);
	return HTMX_NODE(cell);
}

/* What a write does to a value: a badge, and why. */
static HtmxNode *
action_cell(
	AlbumWork *work,
	guint      file,
	guint      change
){
	static const struct
	{
		const gchar *action;
		const gchar *label;
		const gchar *css;
	} actions[] = {
		{ "added", "Added", "badge-succeeded" },
		{ "changed", "Changed", "badge-warn" },
		{ "style", "Style only", "badge-note" },
		{ "removed", "Removed", "badge-failed" },
		{ "kept", "Kept", NULL }
	};
	const gchar *action = axis_db_result_get_text(work->changes, change, C_ACTION);
	const gchar *code = axis_db_result_get_text(work->changes, change, C_WHY);
	const gchar *why = axis_music_fix_why_words(code);
	HtmxTd *cell = htmx_td_new();
	g_autofree gchar *text = NULL;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(actions); i++) {
		if (g_strcmp0(action, actions[i].action) == 0)
			ADD(cell, axis_web_browser_badge(actions[i].label, actions[i].css));
	}
	if (code == NULL)
		return HTMX_NODE(cell);
	if (strcmp(code, "outlier") == 0) {
		const gint64 length = int_at(work->files, file, F_LENGTH);
		const gint64 track = int_at(work->files, file, F_TRACK_LENGTH);

		if (length > 0 && track > 0) {
			g_autofree gchar *a = length_words(length);
			g_autofree gchar *b = length_words(track);

			text = g_strdup_printf(" its length is %s, its track's %s; it may be another version", a, b);
		} else {
			text = g_strdup(" its length or its track's is not known, so it may be another version");
		}
	} else {
		text = g_strdup_printf(" %s", why != NULL ? why : "for another reason");
	}
	ADD(cell, axis_music_web_tags_words(text));
	return HTMX_NODE(cell);
}

static void
add_file(
	HtmxDiv   *content,
	AlbumWork *work,
	guint      i
){
	static const AxisWebColumn columns[] = {
		{ "Field", AXIS_WEB_COL_NAME },
		{ "Now", AXIS_WEB_COL_WIDE },
		{ "After", AXIS_WEB_COL_WIDE },
		{ "What Axis would do", AXIS_WEB_COL_WIDE },
		{ NULL, 0 }
	};
	const gchar *id = axis_db_result_get_text(work->files, i, F_ID);
	const gchar *verdict = axis_db_result_get_text(work->files, i, F_VERDICT);
	const gint64 same = int_at(work->files, i, F_SAME);
	HtmxTbody *body = NULL;
	HtmxNode *table;
	guint c;

	ADD(content, name_heading(3, NULL, axis_web_breakable(axis_db_result_get_text(work->files, i, F_PATH))));
	if (g_strcmp0(verdict, "left") == 0) {
		const gchar *words = axis_music_fix_file_reason_words(axis_db_result_get_text(work->files, i, F_REASON));
		g_autofree gchar *text = g_strdup_printf("Left as it is: %s.", words != NULL ? words : "For another reason");

		ADD(content, axis_web_storage_text(NULL, text));
		return;
	}
	if (g_strcmp0(verdict, "matches") == 0)
		ADD(content, axis_web_storage_text(NULL, "Nothing to change."));
	for (c = 0; c < axis_db_result_get_n_rows(work->changes); c++) {
		const gchar *name = axis_db_result_get_text(work->changes, c, C_FIELD);
		const gchar *label = axis_music_fix_field_words(name);
		HtmxTr *row;
		HtmxTd *cell;

		if (g_strcmp0(axis_db_result_get_text(work->changes, c, C_FILE), id) != 0)
			continue;
		if (body == NULL) {
			table = axis_web_table_new("music-tag-changes", columns);
			body = htmx_tbody_new();
			ADD(table, body);
			ADD(content, table);
		}
		row = htmx_tr_new();
		cell = htmx_td_new();
		ADD(cell, axis_music_web_tags_words(label != NULL ? label : name));
		ADD(cell, axis_music_web_tags_words(" "));
		/* (The frame or comment, whose name can come from the file.) */
		ADD(cell, htmx_code_new_with_text(axis_db_result_get_text(work->changes, c, C_KEY)));
		ADD(row, cell);
		ADD(row, value_cell(axis_db_result_get_text(work->changes, c, C_BEFORE), int_at(work->changes, c, C_UNREADABLE) !=
			0));
		ADD(row, value_cell(g_strcmp0(axis_db_result_get_text(work->changes, c, C_ACTION), "kept") == 0 ?
			axis_db_result_get_text(work->changes, c, C_BEFORE) : axis_db_result_get_text(work->changes, c, C_AFTER), FALSE));
		ADD(row, action_cell(work, i, c));
		ADD(body, row);
	}
	if (same > 0) {
		g_autofree gchar *text = axis_music_web_tags_counted(same, "more value is the same already.",
			"more values are the same already.");

		ADD(content, axis_web_storage_text("help", text));
	}
}

static gchar *
album_page_href(
	guint    page,
	gpointer data
){
	return g_strdup_printf("/music/tags/albums/%" ID "?page=%u", ((const AlbumWork *)data)->id, page);
}

static HtmxResponse *
album_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	AlbumWork *work = data;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autofree gchar *album = g_strdup_printf("/music/albums/%" ID, work->id);
	g_autofree gchar *title = NULL;
	HtmxP *back;
	gint64 files;
	guint i;

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (axis_db_result_get_n_rows(work->album) == 0)
		return axis_web_error_respond(request, 404, "Not found", "There is no such album in Music.");
	title = g_strdup_printf("Tags of %s", axis_db_result_get_text(work->album, 0, 0));
	ADD(content, name_heading(1, "Tags of ", axis_music_web_tags_words(axis_db_result_get_text(work->album, 0, 0))));
	ADD(content, axis_web_page_intro("What Axis would change in the tags of this album's files, file by file. "
		AXIS_MUSIC_WEB_READS_ONLY));
	back = htmx_p_new();
	ADD(back, axis_web_browser_link(album, "Open the album"));
	ADD(content, back);
	if (work->tags != NULL && work->tags->running != NULL &&
	    g_strcmp0(htmx_request_get_query_param(request, "done"), "held") == 0)
		ADD(content, axis_web_storage_text("notice notice-ok", "Nothing was started: a comparison that goes on has this "
			"album."));
	if (work->tags != NULL)
		ADD(content, axis_music_web_tags_card(self, request, work->tags, TRUE));
	if (work->plan == NULL || axis_db_result_get_n_rows(work->plan) == 0) {
		if (work->tags == NULL)
			ADD(content, axis_web_storage_text(NULL, "This album has no song in your library, so there is nothing to "
				"compare."));
		return axis_web_page_respond(request, title, HTMX_NODE(content));
	}
	if (g_strcmp0(axis_db_result_get_text(work->plan, 0, A_STATE), "planned") != 0)
		return axis_web_page_respond(request, title, HTMX_NODE(content));
	ADD(content, release_text(work));
	ADD(content, numbers_card(work));
	{
		HtmxHeading *h2 = htmx_h2_new();

		htmx_element_set_id(HTMX_ELEMENT(h2), "files");
		htmx_node_set_text_content(HTMX_NODE(h2), "Files");
		ADD(content, h2);
	}
	for (i = 0; i < axis_db_result_get_n_rows(work->files); i++)
		add_file(content, work, i);
	files = int_at(work->plan, 0, A_FILES);
	if (files > FILES_PAGE) {
		HtmxNode *pager = axis_web_pager_new(work->page, (guint)MIN((files + FILES_PAGE - 1) / FILES_PAGE,
			(gint64)AXIS_WEB_LIST_PAGE_MAX), album_page_href, work);

		if (pager != NULL)
			ADD(content, pager);
	}
	return axis_web_page_respond(request, title, HTMX_NODE(content));
}

static HtmxResponse *
handle_album(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	const gint64 id = param_id(params);
	AlbumWork *work;

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	work = g_new0(AlbumWork, 1);
	work->id = id;
	work->page = axis_web_list_page_asked(request);
	return axis_music_web_dispatch(user_data, request, album_run, album_done, work, album_work_free);
}

/* ── The files left as they are, for one reason ─────────────────── */

typedef struct
{
	gint64        id;	/* music_tag_plan */
	gchar        *reason;
	guint         page;
	AxisDbResult *files;
	GError       *error;
} LeftWork;

static void
left_work_free(gpointer data)
{
	LeftWork *work = data;

	g_free(work->reason);
	g_clear_pointer(&work->files, axis_db_result_free);
	g_clear_error(&work->error);
	g_free(work);
}

static void
left_run(
	AxisMusic *self,
	gpointer   data
){
	LeftWork *work = data;
	g_autofree gchar *id = g_strdup_printf("%" ID, work->id);
	g_autofree gchar *offset = g_strdup_printf("%u", (work->page - 1) * LEFT_PAGE);
	const gchar *params[4] = { id, work->reason, G_STRINGIFY(LEFT_PAGE), offset };

	(void)axis_db_pool_exec(self->pool, "SELECT a.album_id, t.title, f.rel_path, count(*) OVER () FROM music_tag_album a"
		" JOIN music_tag_file f ON f.tag_album_id = a.id JOIN music_album m ON m.id = a.album_id JOIN meta_title t"
		" ON t.id = m.title_id WHERE a.plan_id = $1::bigint AND f.verdict = 'left' AND f.reason = $2"
		" ORDER BY a.place, f.rel_path, f.id LIMIT $3::bigint OFFSET $4::bigint", 4, params, &work->files, &work->error);
}

static gchar *
left_href(
	guint    page,
	gpointer data
){
	const LeftWork *work = data;

	return g_strdup_printf("/music/tags/plans/%" ID "/left?reason=%s&page=%u", work->id, work->reason, page);
}

static HtmxResponse *
left_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	static const AxisWebColumn columns[] = {
		{ "File", AXIS_WEB_COL_NAME },
		{ "Album", AXIS_WEB_COL_WIDE },
		{ NULL, 0 }
	};
	LeftWork *work = data;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autofree gchar *plan = g_strdup_printf("/music/tags/plans/%" ID, work->id);
	const gchar *words = axis_music_fix_file_reason_words(work->reason);
	g_autofree gchar *why = NULL;
	g_autofree gchar *count = NULL;
	HtmxHeading *title;
	HtmxP *back;
	HtmxNode *table;
	HtmxTbody *body;
	gint64 total;
	guint i;

	(void)self;
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (axis_db_result_get_n_rows(work->files) == 0)
		return axis_web_error_respond(request, 404, "Not found", "This comparison leaves no file as it is for that "
			"reason. Its albums may have been compared again since.");
	total = int_at(work->files, 0, 3);
	title = htmx_h1_new();
	htmx_node_set_text_content(HTMX_NODE(title), "Files left as they are");
	ADD(content, title);
	ADD(content, axis_web_page_intro("The files whose tags Axis would not change, for one reason. "
		AXIS_MUSIC_WEB_READS_ONLY));
	count = axis_music_web_tags_counted(total, "file", "files");
	why = g_strdup_printf("%s: %s. Axis does not touch such a file, and you need to do nothing about it.", words != NULL ?
		words : "For another reason", count);
	ADD(content, axis_web_storage_text(NULL, why));
	back = htmx_p_new();
	ADD(back, axis_web_browser_link(plan, "Open the comparison"));
	ADD(content, back);
	table = axis_web_table_new("music-tag-left", columns);
	body = htmx_tbody_new();
	for (i = 0; i < axis_db_result_get_n_rows(work->files); i++) {
		g_autofree gchar *href = g_strdup_printf("/music/tags/albums/%s", axis_db_result_get_text(work->files, i, 0));
		HtmxTr *row = htmx_tr_new();
		HtmxTd *cell = htmx_td_new();
		HtmxBdi *path = htmx_bdi_new();

		ADD(path, axis_web_breakable(axis_db_result_get_text(work->files, i, 2)));
		ADD(cell, path);
		ADD(row, cell);
		cell = htmx_td_new();
		ADD(cell, axis_web_browser_link(href, axis_db_result_get_text(work->files, i, 1)));
		ADD(row, cell);
		ADD(body, row);
	}
	ADD(table, body);
	ADD(content, table);
	if (total > LEFT_PAGE) {
		HtmxNode *pager = axis_web_pager_new(work->page, (guint)MIN((total + LEFT_PAGE - 1) / LEFT_PAGE,
			(gint64)AXIS_WEB_LIST_PAGE_MAX), left_href, work);

		if (pager != NULL)
			ADD(content, pager);
	}
	return axis_web_page_respond(request, "Files left as they are", HTMX_NODE(content));
}

/* Whether @code can be a reason, as the check of music_tag_file has it. */
static gboolean
is_code(const gchar *code)
{
	const gsize n = strlen(code);

	return n > 0 && n <= 40 && strspn(code, "abcdefghijklmnopqrstuvwxyz0123456789_") == n;
}

static HtmxResponse *
handle_left(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	const gchar *reason = htmx_request_get_query_param(request, "reason");
	const gint64 id = param_id(params);
	LeftWork *work;

	if (id <= 0 || reason == NULL || !is_code(reason))
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	work = g_new0(LeftWork, 1);
	work->id = id;
	work->reason = g_strdup(reason);
	work->page = axis_web_list_page_asked(request);
	return axis_music_web_dispatch(user_data, request, left_run, left_done, work, left_work_free);
}

void
axis_music_web_tags_album_register(
	AxisMusic *self,
	AxisWeb   *web
){
	axis_web_route_full(web, HTMX_METHOD_GET, "/music/tags/albums/:id", AXIS_WEB_ROUTE_ADMIN, handle_album, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/music/tags/plans/:id/left", AXIS_WEB_ROUTE_ADMIN, handle_left, self);
}
