/*
 * axis-music-web-tags-write.c - Tag plans: a person confirms that Fix tags
 * writes, stops it, and says that the first album looks right
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 *   GET  /music/tags/plans/:id/write    the page that says what a run would do
 *                                       with the plan: the ticks of the plan's
 *                                       page in the address (ticks=yes,
 *                                       tick_<group>=yes), or partial=yes for
 *                                       "Write the files Axis can"
 *   POST /music/tags/plans/:id/write    the yes (digest=, the same ticks,
 *                                       partial=, keep_date=, window_from=,
 *                                       window_to=)
 *   POST /music/tags/runs/:id/stop      stop after the album in hand
 *   POST /music/tags/albums/:id/right   They look right
 *
 * (add-music-module, stage 6, task 8.7; design.md section 13, An album's plan,
 * One album first and A plan of many albums.)  The one place where a person
 * can start a write of files that are in the library.  Whether it may start is
 * axis_music_fix_run_confirm()'s to decide, under its locks; what is asked
 * here before is so that no page offers what would be refused.  A yes carries
 * the digest of what its page showed.  Everything here is an administrator's.
 */

#include "modules/music/axis-music-fix-private.h"

#include <string.h>

#include "library/axis-library-name.h"
#include "web/axis-web-action-row.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-place.h"
#include "web/axis-web-private.h"
#include "web/axis-web-storage-private.h"
#include "web/axis-web-titles.h"

#define ADD axis_web_storage_add
#define ID  G_GINT64_FORMAT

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
int_at(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	gint64 value = 0;

	return axis_db_result_get_int64(result, row, column, &value) ? value : 0;
}

static HtmxNode *
heading(const gchar *text)
{
	HtmxNode *node = HTMX_NODE(htmx_h1_new());

	htmx_node_set_text_content(node, text);
	return node;
}

/* ── What the pages show of a run ───────────────────────────────── */

struct _AxisMusicWebWrite
{
	gint64        plan;	/* the plan that a press would write, or 0 */
	gint64        album;	/* 0 on the page of a plan of many */
	gchar        *blocked;	/* why no run can be confirmed now, nullable */
	gchar        *never;	/* why this album's plan is not to be written, nullable */
	gboolean      undoes;	/* the plan is an undo by the values */
	gboolean      left;	/* the album has a file that Axis cannot write */
	gboolean      tried;
	AxisDbResult *run;	/* the last one that had it: no row for none */
	AxisDbResult *albums;	/* of a plan of many: by state */
	AxisDbResult *says;	/* of a plan of many: those that were not written */
	AxisDbResult *earlier;	/* of an album whose last run is undone, or was an undo: the run before that can be undone */
};

/* The columns of run. */
enum { R_ID, R_STATE, R_WAITS, R_UNTIL, R_STOP, R_BY, R_AT, R_ALBUM_STATE, R_REASON, R_SAID, R_ENDED, R_FILES, R_KEPT,
	R_BYTES, R_GO, R_GOING, R_WHY, R_WHY_FILE, R_GOES, R_ROW, R_UNDO, R_UNDO_LEFT,
	R_UNDOES };

void
axis_music_web_write_free(AxisMusicWebWrite *write)
{
	g_free(write->blocked);
	g_free(write->never);
	g_clear_pointer(&write->run, axis_db_result_free);
	g_clear_pointer(&write->albums, axis_db_result_free);
	g_clear_pointer(&write->says, axis_db_result_free);
	g_clear_pointer(&write->earlier, axis_db_result_free);
	g_free(write);
}

const gchar *
axis_music_web_write_blocked(const AxisMusicWebWrite *write)
{
	return write->blocked;
}

/* Why a run cannot be confirmed now, of any plan of many albums (@many) or of
 * an album's own; *@why stays %NULL when it can. */
static gboolean
look_blocked(
	AxisMusic  *self,
	gboolean    many,
	gchar     **why,
	GError    **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(GError) refused = NULL;

	*why = NULL;
	if (!axis_music_fix_may_write(self, &refused)) {
		*why = g_strdup(refused->message);
		return TRUE;
	}
	if (!axis_db_pool_exec(self->pool, "SELECT (SELECT count(*) FROM music_tag_run WHERE state IN ('waiting',"
	        " 'running')), count(*) FILTER (WHERE state IN ('writing', 'putting_back', 'written')), count(*) FILTER (WHERE"
	        " state = 'part_written'), (SELECT count(*) FROM music_tag_undo WHERE state IN ('waiting', 'running'))"
	        " FROM music_tag_album", 0, NULL, &row, error))
		return FALSE;
	if (int_at(row, 0, 0) != 0)
		*why = g_strdup("Fix tags is writing already. Once that run is done, you can confirm another.");
	else if (int_at(row, 0, 3) != 0)
		*why = g_strdup("An undo of Fix tags goes on. Once it is done, you can confirm a run.");
	else if (axis_music_fix_tags_tried(self))
		*why = NULL;
	else if (int_at(row, 0, 2) != 0)
		*why = g_strdup(AXIS_MUSIC_FIX_FIRST_IN_PART);
	else if (many)
		*why = g_strdup("Write one album first, from its own plan, and look at it in your player. Until you did, and said "
			"on its page that it looks right, Axis writes no plan of many albums.");
	else if (int_at(row, 0, 1) != 0)
		*why = g_strdup("Fix tags wrote a first album. Look at it in your player, and say on the page of its tags that it "
			"looks right. Axis writes no other album until then.");
	return TRUE;
}

gboolean
axis_music_web_write_load(
	AxisMusic          *self,
	gint64              plan,
	gint64              album,
	gint64              tag_album,
	AxisMusicWebWrite **write,
	GError            **error
){
	g_autoptr(AxisDbResult) own = NULL;
	g_autofree gchar *of = g_strdup_printf("%" ID, album > 0 ? album : plan);
	g_autofree gchar *row = g_strdup_printf("%" ID, tag_album);
	g_autofree gchar *every = axis_music_fix_tags_keep_array(self);
	const gchar *params[2] = { row, every };
	const gchar *ids[1] = { of };
	AxisMusicWebWrite *w = g_new0(AxisMusicWebWrite, 1);

	*write = NULL;
	w->plan = plan;
	w->album = album;
	w->tried = axis_music_fix_tags_tried(self);
	if (!look_blocked(self, album <= 0, &w->blocked, error))
		goto fail;
	if (album > 0 && tag_album > 0) {
		if (!axis_db_pool_exec(self->pool, "SELECT a.plan_id, (p.scope = 'album' AND p.state = 'ready')::integer, "
		        AXIS_MUSIC_WEB_TAGS_LEFT_SQL "::integer, " AXIS_MUSIC_WEB_TAGS_BEFORE_SQL "::integer, "
		        AXIS_MUSIC_WEB_TAGS_UNSURE_SQL "::integer, " AXIS_MUSIC_WEB_TAGS_KEEP_SQL("$2") "::integer, (a.undoes IS NOT NULL)::integer FROM music_tag_album a"
		        " JOIN music_tag_plan p ON p.id = a.plan_id JOIN music_album m ON m.id = a.album_id WHERE a.id = $1::bigint"
		        " AND a.state = 'planned' AND a.run_id IS NULL AND NOT m.tags_skipped AND " AXIS_MUSIC_WEB_TAGS_CHANGES_SQL, 2,
		        params, &own, error))
			goto fail;
		if (axis_db_result_get_n_rows(own) > 0) {
			w->plan = int_at(own, 0, 0);
			w->left = int_at(own, 0, 2) != 0;
			w->undoes = int_at(own, 0, 6) != 0;
			/* (Of a comparison of many, a yes would be to all of them.) */
			if (int_at(own, 0, 3) != 0)
				w->never = g_strdup(axis_music_fix_album_reason_words("compared_before"));
			else if (int_at(own, 0, 4) != 0)
				w->never = g_strdup(axis_music_fix_album_reason_words("track_not_sure"));
			else if (int_at(own, 0, 5) == 0)
				w->never = g_strdup(axis_music_fix_album_reason_words("keep_changed"));
			else if (int_at(own, 0, 1) == 0 && w->undoes)
				w->never = g_strdup("This plan is from the undo of a whole run. To undo this album alone, select Compare the old "
					"values again.");
			else if (int_at(own, 0, 1) == 0)
				w->never = g_strdup("This plan is from a comparison of more than one album. To write this album alone, compare "
					"it again, by itself.");
			if (w->never == NULL && w->blocked == NULL) {
				const AxisMusicFixAsk ask = { (1u << AXIS_MUSIC_FIX_N_GROUPS) - 1, w->left, FALSE, -1, -1 };
				g_auto(AxisMusicFixBatch) batch = { 0 };

				if (!axis_music_fix_batch(self, w->plan, &ask, &batch, error))
					goto fail;
				if (batch.albums > 0 && batch.fits + batch.waits == 0)
					w->never = g_strdup(AXIS_MUSIC_FIX_NO_ROOM);
			}
		}
	}
	/* (The bytes of originals: those that are still in a recycle folder.) */
	if (!axis_db_pool_exec(self->pool, album > 0 ? "SELECT r.id, r.state, r.waits_for, extract(epoch FROM"
	        " r.waits_until)::bigint, r.stop_asked::integer, r.confirmed_by, extract(epoch FROM r.confirmed_at)::bigint,"
	        " a.state, a.reason, a.said, extract(epoch FROM a.ended_at)::bigint, (SELECT count(*) FROM music_tag_file f"
	        "  WHERE f.tag_album_id = a.id AND f.step = 'settled'), count(c.id), coalesce(sum(c.size), 0)::bigint,"
	        " extract(epoch FROM max(x.original_until) FILTER (WHERE c.id IS NOT NULL))::bigint, count(c.remove_after),"
	        " (array_agg(o.reason ORDER BY x.rel_path) FILTER (WHERE o.reason IS NOT NULL AND c.remove_after IS NULL))[1],"
	        " (array_agg(x.rel_path ORDER BY x.rel_path) FILTER (WHERE o.reason IS NOT NULL AND c.remove_after IS NULL))[1],"
	        " extract(epoch FROM max(c.remove_after) FILTER (WHERE c.remove_after > now()))::bigint,"
	        " a.id, (EXISTS (SELECT 1 FROM music_tag_undo WHERE state IN ('waiting', 'running')))::integer, a.undo_left,"
	        " (a.undoes IS NOT NULL)::integer"
	        " FROM music_tag_album a JOIN music_tag_run r ON r.id = a.run_id LEFT JOIN music_tag_file x"
	        " ON x.tag_album_id = a.id LEFT JOIN import_recycle c ON c.id = x.recycle_id AND c.state = 'kept'"
	        " LEFT JOIN music_tag_original o ON o.recycle_id = c.id"
	        " WHERE a.id = (SELECT max(id) FROM music_tag_album WHERE album_id = $1::bigint AND run_id IS NOT NULL)"
	        " GROUP BY r.id, a.id" :
	        "SELECT r.id, r.state, r.waits_for, extract(epoch FROM r.waits_until)::bigint, r.stop_asked::integer,"
	        " r.confirmed_by, extract(epoch FROM r.confirmed_at)::bigint, NULL, NULL, (SELECT a.said FROM music_tag_album a"
	        "  WHERE a.run_id = r.id AND a.state IN ('planned', 'writing', 'putting_back') AND a.said IS NOT NULL"
	        "  ORDER BY a.place LIMIT 1), extract(epoch FROM r.ended_at)::bigint FROM music_tag_run r"
	        " WHERE r.plan_id = $1::bigint ORDER BY coalesce(r.gone_on_at, r.confirmed_at) DESC, r.id DESC LIMIT 1", 1, ids, &w->run, error))
		goto fail;
	/* (After an undo by the values: the last run of which something stands, which
	 * is the one that it undid in part, or one before.  What a person keeps of a
	 * run stands for good: a run of which nothing else is left comes last, and
	 * so does a file that it left for a person.  Kept is a field that the last
	 * comparison of the run's undo would not write, for another reason than a
	 * later run's, and whose old value the person did not choose since.  While
	 * an original of that run is kept, neither undo of it can be made.) */
	if (album > 0 && !axis_db_pool_exec(self->pool, "WITH" AXIS_MUSIC_FIX_STANDS_SQL("SELECT id FROM music_file"
	        " WHERE album_id = $1::bigint", "0") ", still AS (SELECT s.album, bool_or(f.step = 'settled' AND (EXISTS (SELECT 1 FROM"
	        " music_tag_back b WHERE b.tag_file_id = s.file AND b.field = s.field AND b.back) OR (SELECT bool_and(c.action ="
	        " 'same' OR (c.action = 'kept' AND c.why <> 'later_run')) FROM music_tag_file g JOIN music_tag_change c ON"
	        " c.tag_file_id = g.id WHERE g.tag_album_id = (SELECT max(n.id) FROM music_tag_album n WHERE n.undoes = s.album AND"
	        " n.state IN ('planned', 'written', 'part_written')) AND g.music_file_id = s.song AND c.field = s.field) IS NOT TRUE))"
	        " AS more FROM stands s JOIN music_tag_file f ON f.id = s.file GROUP BY s.album),"
	        " l AS (SELECT id, state, undoes FROM music_tag_album WHERE album_id = $1::bigint AND run_id IS NOT NULL"
	        " ORDER BY id DESC LIMIT 1), e AS (SELECT a.run_id, a.id, a.undoes, EXISTS (SELECT 1"
	        " FROM music_tag_file f JOIN import_recycle c ON c.id = f.recycle_id WHERE f.tag_album_id = a.id AND c.state ="
	        " 'kept') AS kept FROM music_tag_album a WHERE a.album_id = $1::bigint AND a.state IN ('written', 'part_written'))"
	        " SELECT run_id, id, kept::integer FROM (SELECT e.*, l.state IN ('undone', 'put_back', 'not_written') AS back"
	        " FROM e JOIN l ON e.id < l.id LEFT JOIN still s ON s.album = e.id WHERE l.state IN ('undone', 'put_back',"
	        " 'not_written') OR (l.undoes IS NOT NULL AND l.state IN ('written', 'part_written') AND e.undoes IS NULL"
	        " AND s.album IS NOT NULL)"
	        " ORDER BY (l.state IN ('undone', 'put_back', 'not_written') OR s.more) DESC, e.id DESC LIMIT 1) x WHERE back OR NOT kept", 1,
	        ids, &w->earlier, error))
		goto fail;
	if (album <= 0 && axis_db_result_get_n_rows(w->run) > 0) {
		ids[0] = axis_db_result_get_text(w->run, 0, R_ID);
		if (!axis_db_pool_exec(self->pool, "SELECT state, count(*) FROM music_tag_album WHERE run_id = $1::bigint"
		        " GROUP BY state", 1, ids, &w->albums, error) ||
		    !axis_music_web_write_says(self, int_at(w->run, 0, R_ID), &w->says, error))
			goto fail;
	}
	*write = w;
	return TRUE;

fail:
	axis_music_web_write_free(w);
	return FALSE;
}

/* What became of an album, in one sentence. */
static const gchar *
outcome_words(const gchar *state)
{
	static const struct
	{
		const gchar *state;
		const gchar *words;
	} outcomes[] = {
		{ "planned", "Fix tags will write this album in the run that goes on now." },
		{ "writing", "Fix tags is writing this album." },
		{ "putting_back", "Fix tags is putting this album's original files back." },
		{ "written", "Fix tags wrote this album." },
		{ "put_back", "Fix tags put this album back: each of its files is the original again." },
		{ "not_written", "Fix tags wrote none of this album's files." },
		{ "part_written", "Fix tags could not put every file of this album back. Some have the new tags, and some are the "
		  "originals." },
		{ "undone", "Fix tags wrote this album, and it was undone: each of its files is the original again." }
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(outcomes); i++) {
		if (g_strcmp0(state, outcomes[i].state) == 0)
			return outcomes[i].words;
	}
	return "Fix tags had this album.";
}

HtmxNode *
axis_music_web_write_waits(
	const gchar *waits,
	gint64       until,
	const gchar *said
){
	g_autofree gchar *when = NULL;
	g_autofree gchar *text = NULL;

	if (waits == NULL)
		return axis_web_storage_text(NULL, "It waits for its turn.");
	when = axis_web_format_time(until * G_USEC_PER_SEC, "now");
	if (strcmp(waits, "album") != 0 && strcmp(waits, "room") != 0)
		said = NULL;
	text = g_strdup_printf("%s%s%s %s %s.", strcmp(waits, "hours") == 0 ? "It waits for its hours, or for enough "
		"of them to finish the next album." : strcmp(waits, "read_only") == 0 ? "It waits: read-only storage is on." :
		strcmp(waits, "retention") == 0 ? "It waits: Keep replaced files is set to less than a day." :
		strcmp(waits, "room") == 0 ? "It waits for room on a disk." :
		"It waits: an album cannot be written now.", said != NULL ? " " : "", said != NULL ? said : "",
		strcmp(waits, "hours") == 0 ? "It goes on at" : "It looks again at", when);
	return axis_web_storage_text(NULL, text);
}

HtmxNode *
axis_music_web_write_counts(AxisDbResult *albums)
{
	static const gchar *const states[][2] = { { "written", "Written" }, { "writing", "Being written" },
		{ "putting_back", "Being put back" }, { "planned", "Still to write" }, { "put_back", "Put back" },
		{ "not_written", "Not written" }, { "part_written", "Written in part" },
		{ "undone", "Undone" } };
	HtmxUl *list;
	guint i;
	guint k;

	if (axis_db_result_get_n_rows(albums) == 0)
		return NULL;
	list = htmx_ul_new();
	for (i = 0; i < G_N_ELEMENTS(states); i++) {
		for (k = 0; k < axis_db_result_get_n_rows(albums); k++) {
			g_autofree gchar *count = axis_music_web_tags_counted(int_at(albums, k, 1), "album", "albums");
			g_autofree gchar *item = g_strdup_printf("%s: %s", states[i][1], count);

			if (strcmp(axis_db_result_get_text(albums, k, 0), states[i][0]) == 0)
				ADD(list, htmx_li_new_with_text(item));
		}
	}
	return HTMX_NODE(list);
}

gboolean
axis_music_web_write_says(
	AxisMusic     *self,
	gint64         run,
	AxisDbResult **says,
	GError       **error
){
	g_autofree gchar *id = g_strdup_printf("%" ID, run);
	const gchar *params[1] = { id };

	return axis_db_pool_exec(self->pool, "SELECT a.album_id, t.title, a.state, a.reason, a.said FROM music_tag_album a"
		" JOIN music_album m ON m.id = a.album_id JOIN meta_title t ON t.id = m.title_id WHERE a.run_id = $1::bigint"
		" AND a.state IN ('put_back', 'not_written', 'part_written') ORDER BY a.place LIMIT "
		G_STRINGIFY(AXIS_MUSIC_FIX_BULK_ALBUMS), 1, params, says, error);
}

HtmxNode *
axis_music_web_write_says_list(AxisDbResult *says)
{
	HtmxUl *list = htmx_ul_new();
	guint i;

	for (i = 0; i < axis_db_result_get_n_rows(says); i++) {
		g_autofree gchar *href = g_strdup_printf("/music/tags/albums/%s", axis_db_result_get_text(says, i, 0));
		const gchar *reason = axis_db_result_get_text(says, i, 3);
		const gchar *words = reason != NULL ? axis_music_fix_album_reason_words(reason) : NULL;
		const gchar *said = axis_db_result_get_text(says, i, 4);
		g_autofree gchar *text = g_strdup_printf(": %s%s%s%s%s",
			strcmp(axis_db_result_get_text(says, i, 2), "not_written") == 0 ? "not written." :
			strcmp(axis_db_result_get_text(says, i, 2), "put_back") == 0 ? "put back; each file is the original again." :
			"some files have the new tags, and some are the originals.", words != NULL ? " " : "", words != NULL ? words : "",
			said != NULL ? " " : "", said != NULL ? said : "");
		HtmxLi *item = htmx_li_new();

		ADD(item, axis_web_browser_link(href, axis_db_result_get_text(says, i, 1)));
		ADD(item, axis_music_web_tags_words(text));
		ADD(list, item);
	}
	return HTMX_NODE(list);
}

/* Whether a person can still answer for the album, and has to. */
static gboolean
asks(const AxisMusicWebWrite *write)
{
	return write->album > 0 && !write->tried && int_at(write->run, 0, R_UNDO) == 0 &&
		g_strcmp0(axis_db_result_get_text(write->run, 0, R_ALBUM_STATE), "written") == 0;
}

static void
add_reason(
	HtmxNode    *card,
	const gchar *state,
	const gchar *reason,
	const gchar *said
){
	const gchar *words = reason != NULL ? axis_music_fix_album_reason_words(reason) : NULL;

	if (g_strcmp0(state, "written") == 0)
		return;
	if (words != NULL)
		ADD(card, axis_web_storage_text(NULL, words));
	if (said != NULL)
		ADD(card, axis_web_storage_text(NULL, said));
}

HtmxNode *
axis_music_web_write_run_card(
	HtmxRequest             *request,
	const AxisMusicWebWrite *write
){
	HtmxNode *card;
	HtmxNode *counts;
	AxisWebActionRow *row;
	const gchar *state;
	const gchar *album;
	gboolean goes_on;
	gboolean stands;	/* the album has files with the new tags, which an undo takes back */
	gboolean values;	/* the same, of which no original is kept any more */
	g_autofree gchar *run = NULL;

	if (axis_db_result_get_n_rows(write->run) == 0)
		return NULL;
	card = axis_web_storage_card("What Fix tags wrote");
	htmx_element_add_class(HTMX_ELEMENT(card), "tag-run");
	htmx_element_set_id(HTMX_ELEMENT(card), "written");
	row = axis_web_action_row_new(request);
	state = axis_db_result_get_text(write->run, 0, R_STATE);
	album = axis_db_result_get_text(write->run, 0, R_ALBUM_STATE);
	goes_on = strcmp(state, "waiting") == 0 || strcmp(state, "running") == 0;
	stands = write->album > 0 && int_at(write->run, 0, R_KEPT) > 0 && (g_strcmp0(album, "written") == 0 ||
		g_strcmp0(album, "part_written") == 0);
	values = write->album > 0 && int_at(write->run, 0, R_KEPT) == 0 && int_at(write->run, 0, R_FILES) > 0 && (g_strcmp0(album, "written") == 0 ||
		g_strcmp0(album, "part_written") == 0) && !goes_on && int_at(write->run, 0, R_UNDO) == 0;
	{
		g_autofree gchar *when = axis_web_format_time(int_at(write->run, 0, R_AT) * G_USEC_PER_SEC, "");
		g_autofree gchar *said = g_strdup_printf("%s confirmed it at %s.%s", axis_db_result_get_text(write->run, 0, R_BY), when,
			strcmp(state, "stopped") == 0 ? " The run was stopped." : "");

		if (write->album > 0) {
			const gboolean before = axis_db_result_get_n_rows(write->earlier) > 0;

			/* (An undo brings back what the last run found, which can be what an
			 * earlier one wrote.) */
			ADD(card, axis_web_storage_text(NULL, before && g_strcmp0(album, "undone") == 0 ? "Fix tags wrote this album more "
				"than once, and the last time was undone: its files have the tags that an earlier run wrote." : before &&
				g_strcmp0(album, "put_back") == 0 ? "Fix tags put this album back: its files have the tags that an earlier run "
				"wrote." : outcome_words(album)));
			if (int_at(write->run, 0, R_UNDOES) != 0)
				ADD(card, axis_web_storage_text(NULL, "This run was an undo by the values: it writes the old values of an earlier "
					"run back."));
			add_reason(card, album, axis_db_result_get_text(write->run, 0, R_REASON),
				axis_db_result_get_text(write->run, 0, R_SAID));
		} else {
			ADD(card, axis_web_storage_text(NULL, strcmp(state, "running") == 0 ? "A run is writing albums of this "
				"comparison." : strcmp(state, "waiting") == 0 ? "A run of this comparison waits." : strcmp(state, "stopped") == 0 ?
				"The last run was stopped. The albums that it did not come to are not confirmed any more. The run's page says whether "
				"it can go on." :
				"The last run is done."));
		}
		ADD(card, axis_web_storage_text("help", said));
	}
	counts = write->albums != NULL ? axis_music_web_write_counts(write->albums) : NULL;
	if (counts != NULL)
		ADD(card, counts);
	if (write->says != NULL && axis_db_result_get_n_rows(write->says) > 0)
		ADD(card, axis_music_web_write_says_list(write->says));
	if (goes_on && strcmp(state, "waiting") == 0)
		/* (On the page of an album, what it says is above already.) */
		ADD(card, axis_music_web_write_waits(axis_db_result_get_text(write->run, 0, R_WAITS), int_at(write->run, 0, R_UNTIL),
			write->album > 0 ? NULL : axis_db_result_get_text(write->run, 0, R_SAID)));
	if (goes_on && int_at(write->run, 0, R_STOP) != 0)
		ADD(card, axis_web_storage_text("notice", AXIS_MUSIC_WEB_WRITE_STOPS));
	if (write->album > 0 && !write->tried && g_strcmp0(album, "part_written") == 0)
		ADD(card, axis_web_storage_text("notice notice-warning", AXIS_MUSIC_FIX_FIRST_IN_PART " The originals are in the "
			"recycle folder of the album's disk."));
	if (write->album > 0 && int_at(write->run, 0, R_KEPT) > 0) {
		g_autofree gchar *files = axis_music_web_tags_counted(int_at(write->run, 0, R_KEPT), "original file is",
			"original files are");
		g_autofree gchar *bytes = axis_web_browser_format_size((guint64)int_at(write->run, 0, R_BYTES));
		/* (Without an end: the album is written in part, or it is the first
		 * one, and the person's answer is awaited.) */
		g_autofree gchar *when = int_at(write->run, 0, R_GO) > 0 ? axis_web_format_time(int_at(write->run, 0, R_GO) *
			G_USEC_PER_SEC, "") : NULL;
		const gchar *why = axis_music_fix_file_reason_words(axis_db_result_get_text(write->run, 0, R_WHY));
		const gchar *file = axis_db_result_get_text(write->run, 0, R_WHY_FILE);
		const gchar *slash = file != NULL ? strrchr(file, '/') : NULL;
		g_autofree gchar *name = file != NULL ? axis_library_name_display(slash != NULL ? slash + 1 : file) : NULL;
		/* (Why a look at the song kept them, when their time was over.) */
		g_autofree gchar *held = g_strcmp0(axis_db_result_get_text(write->run, 0, R_WHY), "root_removed") == 0 ? g_strdup(
			"Axis keeps them without an end, because their library folder was removed from Axis.") : why != NULL ?
			g_strdup_printf("Their time is over, and Axis keeps them, without an end, "
			"because of the file %s: %s. Axis looks at the album again each day.", name, why) : NULL;
		/* (Only a person's press gives them a time that is still to come.) */
		g_autofree gchar *goes = int_at(write->run, 0, R_GOES) > 0 ? axis_web_format_time(int_at(write->run, 0, R_GOES) *
			G_USEC_PER_SEC, "") : NULL;
		g_autofree gchar *let = goes != NULL ? g_strdup_printf("A person let them go. Axis removes them at the first cleanup of "
			"the recycle folders after %s, whatever the songs are then.", goes) : NULL;
		g_autofree gchar *said = g_strdup_printf("%s in the recycle folder of the disk, %s. %s%s%s %s", files, bytes,
			held != NULL ? held : let != NULL ? let : int_at(write->run, 0, R_GOING) > 0 ?
			"Axis removes them at the next cleanup of the recycle folders." : when == NULL ?
			"Axis keeps them until this album is written whole, or undone." :
			!write->tried ? "Axis keeps them until you say that this album looks right, and at least until " :
			"Axis reads the album's songs again, and removes the originals when every song is whole, after ",
			when != NULL && held == NULL && int_at(write->run, 0, R_GOING) == 0 ? when : "",
			when != NULL && held == NULL && int_at(write->run, 0, R_GOING) == 0 ? "." : "", held != NULL ?
			"An undo puts back the files that are as Axis left them." : "Until then, an undo puts them back.");

		ADD(card, axis_web_storage_text(NULL, said));
		if (held != NULL) {
			g_autofree gchar *path = g_strdup_printf(AXIS_MUSIC_WEB_KEPT_PAGE "/let-go?album=%" ID, write->album);

			axis_web_action_row_link(row, AXIS_WEB_ACTION_DANGER, path, "Let these originals go");
		}
	}
	if (write->album > 0 && axis_db_result_get_text(write->run, 0, R_UNDO_LEFT) != NULL) {
		const gchar *said = axis_db_result_get_text(write->run, 0, R_SAID);
		g_autofree gchar *text = g_strdup_printf("Its undo did not put every file back.%s%s", said != NULL && g_strcmp0(album,
			"written") == 0 ? " " : "", said != NULL && g_strcmp0(album, "written") == 0 ? said : "");

		ADD(card, axis_web_storage_text("notice notice-warning", text));
	}
	if (stands && int_at(write->run, 0, R_UNDO) != 0)
		ADD(card, axis_web_storage_text(NULL, "An undo of Fix tags goes on now. You can ask for this album's once that is "
			"done."));
	if (asks(write)) {
		g_autofree gchar *path = g_strdup_printf("/music/tags/albums/%" ID "/right", write->album);

		ADD(card, axis_web_storage_text("notice", "Play a few of these songs, and look at the album in your player. Do its "
			"songs, titles and cover show as you expect? Once you say so, Axis can write other albums, up to "
			G_STRINGIFY(AXIS_MUSIC_FIX_BULK_ALBUMS) " for each time that you confirm. You cannot take the answer back. Axis asks again "
			"only when you undo all that Fix tags wrote."));
		axis_web_action_row_post(row, AXIS_WEB_ACTION_MAIN, path, "They look right");
	}
	if (values)
		ADD(card, axis_web_storage_text(NULL, "Axis keeps no original of this album any more. It can still write the old values of "
			"the tags back into the files."));
	run = g_strdup_printf("/music/tags/runs/%" ID, int_at(write->run, 0, R_ID));
	axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, run, "Open the run");
	if (goes_on && int_at(write->run, 0, R_STOP) == 0) {
		g_autofree gchar *path = g_strdup_printf("/music/tags/runs/%" ID "/stop", int_at(write->run, 0, R_ID));

		axis_web_action_row_post(row, AXIS_WEB_ACTION_PLAIN, path, "Stop writing");
	}
	if (values) {
		g_autofree gchar *path = g_strdup_printf("/music/tags/runs/%" ID "/undo?album=%" ID, int_at(write->run, 0, R_ID),
			int_at(write->run, 0, R_ROW));

		axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, path, "Undo this album by the values");
	}
	if (stands && !goes_on && int_at(write->run, 0, R_UNDO) == 0) {
		g_autofree gchar *path = g_strdup_printf("/music/tags/runs/%" ID "/undo?album=%" ID, int_at(write->run, 0, R_ID),
			int_at(write->run, 0, R_ROW));

		axis_web_action_row_link(row, AXIS_WEB_ACTION_DANGER, path, "Undo this album");
	}
	if (write->album > 0 && axis_db_result_get_n_rows(write->earlier) > 0 && !goes_on &&
	    int_at(write->run, 0, R_UNDO) == 0) {
		g_autofree gchar *path = g_strdup_printf("/music/tags/runs/%" ID "/undo?album=%" ID, int_at(write->earlier, 0, 0),
			int_at(write->earlier, 0, 1));

		if (int_at(write->earlier, 0, 2) != 0)
			axis_web_action_row_link(row, AXIS_WEB_ACTION_DANGER, path, "Undo the earlier run too");
		else
			axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, path, "Undo the earlier run by the values");
	}
	ADD(card, axis_web_action_row_end(row));
	return card;
}

HtmxNode *
axis_music_web_write_card(
	HtmxRequest             *request,
	const AxisMusicWebWrite *write
){
	HtmxNode *card;
	AxisWebActionRow *row;
	g_autofree gchar *path = g_strdup_printf("/music/tags/plans/%" ID "/write", write->plan);
	g_autofree gchar *part = g_strconcat(path, "?partial=yes", NULL);

	if (write->plan <= 0)
		return NULL;
	card = axis_web_storage_card("Write the tags");
	htmx_element_set_id(HTMX_ELEMENT(card), "write");
	if (write->never != NULL || write->blocked != NULL) {
		g_autofree gchar *said = g_strdup_printf("Axis does not write this album now. %s", write->never != NULL ? write->never :
			write->blocked);

		ADD(card, axis_web_storage_text("notice", said));
		return card;
	}
	row = axis_web_action_row_new(request);
	if (write->left) {
		ADD(card, axis_web_storage_text(NULL, "This album has a file that Axis cannot write. You can have the others written. A "
			"player may then show the album as two."));
		axis_web_action_row_link(row, AXIS_WEB_ACTION_DANGER, part, "Write the files Axis can");
	} else {
		ADD(card, axis_web_storage_text(NULL, write->undoes ? "Axis can write the old values below back into the files. The next "
			"page says what happens, and asks you to confirm." : "Axis can write the changes below into the files. The next page "
			"says what happens, and asks you to confirm."));
		/* (Outlined until the owner decides: design.md section 13.) */
		axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, path, write->undoes ? "Write the old values back" :
			"Write these tags");
	}
	ADD(card, axis_web_action_row_end(row));
	return card;
}

HtmxNode *
axis_music_web_write_notice(HtmxRequest *request)
{
	static const struct
	{
		const gchar *word;
		const gchar *text;
	} notices[] = {
		{ "write-started", "Confirmed. Axis writes the tags in the background, and you can leave this page." },
		{ "write-changed", "Nothing was confirmed and nothing is written: the plan changed since the page was shown. This is "
		  "the plan as it is now." },
		{ "write-goes-on", "Fix tags is writing already. This press started nothing more." },
		{ "go-on-started", "Confirmed. The run goes on in the background, and you can leave this page." },
		{ "go-on-changed", "Nothing was confirmed and nothing is written: what is left of this run changed since the page was "
		  "shown. Open Go on again, if it is still here." },
		{ "write-stopping", "Axis was told to stop writing. An album in hand is written whole or put back first." },
		{ "write-ended", "There was nothing to stop: that run is over." },
		{ "undo-started", "Confirmed. Axis puts the original files back in the background, and you can leave this page." },
		{ "undo-changed", "Nothing was confirmed and nothing is undone: what the undo would do changed since the page was "
		  "shown. Open it again." },
		{ "undo-goes-on", "Nothing more was started: a run or an undo of Fix tags goes on already." },
		{ "undo-stopping", "Axis was told to stop the undo. The album in hand is finished first." },
		{ "undo-ended", "There was nothing to stop: that undo is over." },
		{ "right", "Saved. Axis can now write other albums, each time after you confirm." },
		{ "let-go", "Saved. The recycle folders keep these originals for the time that the page said, and then Axis deletes them for "
		  "good. The history of each album says so." },
		{ "kept-changed", "Nothing was changed: the originals that Axis keeps are not the ones that the page showed any more. "
		  "These are the ones that it keeps now." },
		{ "right-already", "Nothing was changed: it was said before." }
	};
	const gchar *done = htmx_request_get_query_param(request, "done");
	guint i;

	for (i = 0; i < G_N_ELEMENTS(notices); i++) {
		if (g_strcmp0(done, notices[i].word) == 0)
			return axis_web_storage_text("notice notice-ok", notices[i].text);
	}
	return NULL;
}

/* ── Write these tags ───────────────────────────────────────────── */

typedef struct
{
	gint64             plan;
	gboolean           confirm;	/* the post */
	AxisMusicFixAsk    ask;
	gchar             *digest;	/* the post's */
	gchar             *user;
	AxisMusicWebBatch *batch;	/* the page's */
	AxisDbResult      *of;	/* the plan: no row for none */
	gchar             *blocked;
	AxisMusicFixBatch  shown;
	gboolean           moved;	/* it changed while it was read */
	gboolean           tried;	/* a person looked at a first album */
	gint64             run;
	GError            *error;
} WriteWork;

/* The columns of WriteWork.of. */
enum { O_ALBUM, O_TITLE, O_READY, O_UNDOES };

static void
write_work_free(gpointer data)
{
	WriteWork *work = data;

	g_free(work->digest);
	g_free(work->user);
	g_free(work->blocked);
	g_clear_pointer(&work->batch, axis_music_web_batch_free);
	g_clear_pointer(&work->of, axis_db_result_free);
	axis_music_fix_batch_clear(&work->shown);
	g_clear_error(&work->error);
	g_free(work);
}

static void
write_run(
	AxisMusic *self,
	gpointer   data
){
	WriteWork *work = data;
	g_auto(AxisMusicFixBatch) after = { 0 };
	g_autofree gchar *id = g_strdup_printf("%" ID, work->plan);
	const gchar *params[1] = { id };

	/* (An album's own plan names its album; a plan of many has none.) */
	if (!axis_db_pool_exec(self->pool, "SELECT p.album_id, t.title, (p.state = 'ready')::integer, (p.undoes IS NOT NULL)::integer FROM music_tag_plan p"
	        " LEFT JOIN music_album m ON m.id = p.album_id LEFT JOIN meta_title t ON t.id = m.title_id"
	        " WHERE p.id = $1::bigint", 1, params, &work->of, &work->error) || axis_db_result_get_n_rows(work->of) == 0)
		return;
	if (work->confirm) {
		(void)axis_music_fix_run_confirm(self, work->plan, &work->ask, work->digest, work->user, &work->run, &work->error);
		return;
	}
	if (!look_blocked(self, int_at(work->of, 0, O_ALBUM) == 0, &work->blocked, &work->error) || work->blocked != NULL)
		return;
	if (int_at(work->of, 0, O_ALBUM) > 0)
		axis_music_web_batch_whole(work->batch, work->ask.partial);
	/* The digest is of what the page shows: it is taken before and after. */
	axis_music_web_batch_ask(work->batch, &work->ask);
	if (!axis_music_fix_batch(self, work->plan, &work->ask, &work->shown, &work->error) ||
	    !axis_music_web_batch_load(self, work->batch, &work->error) ||
	    !axis_music_web_batch_names(self, work->batch, int_at(work->of, 0, O_ALBUM), &work->error) ||
	    !axis_music_fix_batch(self, work->plan, &work->ask, &after, &work->error))
		return;
	work->moved = g_strcmp0(work->shown.digest, after.digest) != 0;
	work->tried = axis_music_fix_tags_tried(self);
	if (!work->moved)
		work->blocked = g_strdup(axis_music_web_batch_no_room(work->batch));
}

/* Where the person came from: the album's plan, or the plan of many. */
static gchar *
back_to(const WriteWork *work)
{
	return int_at(work->of, 0, O_ALBUM) > 0 ? g_strdup_printf("/music/tags/albums/%" ID, int_at(work->of, 0, O_ALBUM)) :
		g_strdup_printf("/music/tags/plans/%" ID, work->plan);
}

static HtmxNode *
write_form(
	HtmxRequest     *request,
	const WriteWork *work,
	const gchar     *back
){
	g_autofree gchar *path = g_strdup_printf("/music/tags/plans/%" ID "/write", work->plan);
	HtmxNode *form = axis_web_auth_post_form(request, path);
	HtmxDiv *choice = htmx_div_new();
	HtmxInput *box = htmx_input_new(HTMX_INPUT_CHECKBOX);
	HtmxLabel *label = htmx_label_new_for("write-keep-date");
	AxisWebActionRow *row = axis_web_action_row_new(NULL);
	guint i;

	ADD(form, axis_web_auth_hidden("digest", work->shown.digest));
	for (i = 0; i < AXIS_MUSIC_FIX_N_GROUPS; i++) {
		g_autofree gchar *name = g_strdup_printf("tick_%s", axis_music_fix_group_name(i));

		if ((work->ask.groups & (1u << i)) != 0)
			ADD(form, axis_web_auth_hidden(name, "yes"));
	}
	if (work->ask.partial)
		ADD(form, axis_web_auth_hidden("partial", "yes"));
	htmx_element_add_class(HTMX_ELEMENT(choice), "field-check");
	htmx_element_set_id(HTMX_ELEMENT(box), "write-keep-date");
	htmx_input_set_name(box, "keep_date");
	htmx_input_set_value(box, "yes");
	htmx_node_set_text_content(HTMX_NODE(label), "Keep each file's date");
	ADD(choice, box);
	ADD(choice, label);
	ADD(form, choice);
	ADD(form, axis_web_storage_text("help", "With a tick, a file keeps the date of its last change. A player or a backup that "
		"goes by that date may then not see the new tags."));
	ADD(form, axis_web_auth_optional_field("write-from", "Only from (HH:MM)", "window_from", HTMX_INPUT_TIME, "off", ""));
	ADD(form, axis_web_auth_optional_field("write-to", "Until (HH:MM)", "window_to", HTMX_INPUT_TIME, "off", ""));
	ADD(form, axis_web_storage_text("help", "Hours in this server's local time, for example 01:00 to 07:00. Leave both empty "
		"for any time. Axis finishes the album that it is writing when the hours end."));
	if (work->ask.partial)
		axis_web_action_row_add(row, AXIS_WEB_ACTION_DANGER, axis_web_auth_button("Write the files Axis can",
			"button-danger"));
	else
		axis_web_action_row_add(row, AXIS_WEB_ACTION_PLAIN, axis_web_auth_button(int_at(work->of, 0, O_UNDOES) != 0 ?
			"Write the old values back" : "Write these tags", NULL));
	axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, back, "Leave the files as they are");
	ADD(form, axis_web_action_row_end(row));
	return form;
}

static HtmxResponse *
write_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	WriteWork *work = data;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autofree gchar *back = NULL;
	g_autofree gchar *kept = NULL;
	g_autofree gchar *room = NULL;
	const gchar *title;
	HtmxNode *card;

	if (work->error != NULL && (work->error->domain != AXIS_MUSIC_ERROR || axis_db_result_get_n_rows(work->of) == 0))
		return axis_web_internal_error(request, work->error);
	if (axis_db_result_get_n_rows(work->of) == 0)
		return axis_web_error_respond(request, 404, "Not found", "There is no such comparison. Its album may have been "
			"removed from Axis.");
	back = back_to(work);
	if (work->error != NULL && work->error->code == AXIS_MUSIC_ERROR_EXPIRED)
		return axis_web_place_redirect(request, back, "write-changed", NULL);
	/* (The second post of a double click: the first one's run goes on, and the
	 * page of the plan shows it.) */
	if (work->error != NULL && work->error->code == AXIS_MUSIC_ERROR_IN_FLIGHT)
		return axis_web_place_redirect(request, back, "write-goes-on", NULL);
	if (work->error != NULL)
		return axis_web_error_respond(request, 409, "Nothing is written", work->error->message);
	if (work->confirm) {
		axis_web_storage_audit(request, "Fix tags: run %" ID " of the tag plan %" ID " confirmed", work->run, work->plan);
		return axis_web_place_redirect(request, back, "write-started", NULL);
	}
	if (work->blocked != NULL)
		return axis_web_error_respond(request, 409, "Nothing is written", work->blocked);
	if (work->moved || work->shown.albums == 0 || int_at(work->of, 0, O_READY) == 0)
		return axis_web_place_redirect(request, back, "write-changed", NULL);
	title = work->ask.partial ? "Write the files Axis can?" : int_at(work->of, 0, O_UNDOES) != 0 ?
		"Write the old values back?" : "Write these tags?";
	ADD(content, heading(title));
	if (int_at(work->of, 0, O_ALBUM) > 0)
		ADD(content, axis_web_storage_text("tag-run", axis_db_result_get_text(work->of, 0, O_TITLE)));
	card = axis_web_storage_card("What happens");
	htmx_element_add_class(HTMX_ELEMENT(card), "tag-run");
	if (int_at(work->of, 0, O_UNDOES) != 0) {
		ADD(card, axis_web_storage_text(NULL, "This is an undo by the values. " AXIS_MUSIC_WEB_VALUES_WHAT));
		ADD(card, axis_web_storage_text(NULL, AXIS_MUSIC_WEB_VALUES_DIFFERS));
		ADD(card, axis_web_storage_text(NULL, "A value that changed after the run stays as it is, unless its old value was chosen "
			"in the plan."));
	}
	axis_music_web_batch_outcome(work->batch, card);
	ADD(card, axis_web_storage_text(NULL, "Axis makes a new file beside each song, checks that its audio is the original's "
		"byte for byte, and then exchanges the two. The original goes to the recycle folder of its disk. If a file fails a "
		"check, Axis puts the album's originals back. A file that another program holds or changes by then can stay with "
		"the new tags, and the album's page says so."));
	if (!work->tried)
		ADD(card, axis_web_storage_text("notice notice-warning", "This is the first album that Fix tags writes. If it ends "
			"with new tags in some files and originals in the others, Axis writes no other album until this one is undone. "
			"Choose an album that no other program uses now."));
	kept = axis_music_kept_for(MAX(axis_music_recycle_retention(self), 86400));
	room = g_strdup_printf("The originals stay in the recycle folder for %s after their album is written%s, and take up room "
		"there. Until Axis removes them then, Undo this album puts each file back byte for byte.", kept, work->tried ?
		"" : ", and those of this first album until you say that it looks right");
	ADD(card, axis_web_storage_text("notice notice-warning", room));
	ADD(content, card);
	ADD(content, write_form(request, work, back));
	return axis_web_page_respond(request, title, HTMX_NODE(content));
}

static HtmxResponse *
handle_write_page(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	const gint64 id = number_of(params != NULL ? g_hash_table_lookup(params, "id") : NULL);
	WriteWork *work;

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	work = g_new0(WriteWork, 1);
	work->plan = id;
	work->ask.partial = g_strcmp0(htmx_request_get_query_param(request, "partial"), "yes") == 0;
	work->batch = axis_music_web_batch_new(request, id);
	return axis_music_web_dispatch(user_data, request, write_run, write_done, work, write_work_free);
}

/* "01:00" as minutes after midnight, or -1 for an empty field. */
static gboolean
form_clock(
	HtmxRequest *request,
	const gchar *name,
	gint        *minute
){
	const gchar *text = htmx_request_get_form_value(request, name);
	g_auto(GStrv) parts = NULL;
	guint64 hours = 0;
	guint64 minutes = 0;

	*minute = -1;
	if (text == NULL || text[0] == '\0')
		return TRUE;
	parts = g_strsplit(text, ":", 3);
	if (g_strv_length(parts) != 2 || !g_ascii_string_to_unsigned(parts[0], 10, 0, 23, &hours, NULL) ||
	    !g_ascii_string_to_unsigned(parts[1], 10, 0, 59, &minutes, NULL))
		return FALSE;
	*minute = (gint)(hours * 60 + minutes);
	return TRUE;
}

static HtmxResponse *
handle_write(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	const gint64 id = number_of(params != NULL ? g_hash_table_lookup(params, "id") : NULL);
	const gchar *user = axis_web_request_get_username(request);
	const gchar *digest = htmx_request_get_form_value(request, "digest");
	WriteWork *work;
	gint from;
	gint to;
	guint i;

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	/* (Only one of the two would run the whole day against what was typed.) */
	if (!form_clock(request, "window_from", &from) || !form_clock(request, "window_to", &to) || (from < 0) != (to < 0) ||
	    (from >= 0 && from == to))
		return axis_web_error_respond(request, 400, "Nothing is written", "Give both hours, as two different times such as "
			"01:00 and 07:00, or leave both empty.");
	if (digest == NULL || digest[0] == '\0' || !g_str_is_ascii(digest))
		return axis_web_error_respond(request, 400, "Nothing is written", "Open the plan again, and confirm it there.");
	work = g_new0(WriteWork, 1);
	work->plan = id;
	work->confirm = TRUE;
	work->digest = g_strdup(digest);
	work->user = g_strdup(user != NULL && user[0] != '\0' ? user : "an administrator");
	work->ask.partial = axis_web_storage_form_yes(request, "partial");
	work->ask.keep_date = axis_web_storage_form_yes(request, "keep_date");
	work->ask.window_start = from;
	work->ask.window_end = to;
	for (i = 0; i < AXIS_MUSIC_FIX_N_GROUPS; i++) {
		g_autofree gchar *name = g_strdup_printf("tick_%s", axis_music_fix_group_name(i));

		if (axis_web_storage_form_yes(request, name))
			work->ask.groups |= 1u << i;
	}
	return axis_music_web_dispatch(user_data, request, write_run, write_done, work, write_work_free);
}

/* ── Stop writing, and They look right ──────────────────────────── */

typedef struct
{
	gint64        id;	/* the run, or the album */
	gboolean      right;
	gboolean      from_run;	/* pressed on the run's page */
	gboolean      did;
	gchar        *user;
	AxisDbResult *of;	/* the run's plan and the plan's album */
	GError       *error;
} PressWork;

static void
press_work_free(gpointer data)
{
	PressWork *work = data;

	g_free(work->user);
	g_clear_pointer(&work->of, axis_db_result_free);
	g_clear_error(&work->error);
	g_free(work);
}

static void
press_run(
	AxisMusic *self,
	gpointer   data
){
	PressWork *work = data;
	g_autofree gchar *id = g_strdup_printf("%" ID, work->id);
	const gchar *params[1] = { id };

	if (work->right) {
		(void)axis_music_fix_looks_right(self, work->id, work->user, &work->did, &work->error);
		return;
	}
	if (!axis_db_pool_exec(self->pool, "SELECT p.id, p.album_id FROM music_tag_run r JOIN music_tag_plan p"
	        " ON p.id = r.plan_id WHERE r.id = $1::bigint", 1, params, &work->of, &work->error) ||
	    axis_db_result_get_n_rows(work->of) == 0)
		return;
	work->did = axis_music_fix_run_stop(self, work->id, &work->error);
	if (g_error_matches(work->error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND))
		g_clear_error(&work->error);
}

static HtmxResponse *
press_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	PressWork *work = data;
	g_autofree gchar *location = NULL;

	(void)self;
	if (work->error != NULL && work->error->domain == AXIS_MUSIC_ERROR)
		return axis_web_error_respond(request, 409, "Not saved", work->error->message);
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (work->right) {
		location = g_strdup_printf("/music/tags/albums/%" ID, work->id);
		if (work->did)
			axis_web_storage_audit(request, "Fix tags: the first album written, %" ID ", looks right", work->id);
		return axis_web_place_redirect(request, location, work->did ? "right" : "right-already", NULL);
	}
	if (axis_db_result_get_n_rows(work->of) == 0)
		return axis_web_error_respond(request, 404, "Not found", "There is no such run.");
	location = work->from_run ? g_strdup_printf("/music/tags/runs/%" ID, work->id) : int_at(work->of, 0, 1) > 0 ?
		g_strdup_printf("/music/tags/albums/%" ID, int_at(work->of, 0, 1)) :
		g_strdup_printf("/music/tags/plans/%" ID, int_at(work->of, 0, 0));
	if (work->did)
		axis_web_storage_audit(request, "Fix tags: run %" ID " told to stop", work->id);
	return axis_web_place_redirect(request, location, work->did ? "write-stopping" : "write-ended", NULL);
}

static HtmxResponse *
press(
	HtmxRequest *request,
	GHashTable  *params,
	AxisMusic   *self,
	gboolean     right
){
	const gint64 id = number_of(params != NULL ? g_hash_table_lookup(params, "id") : NULL);
	const gchar *user = axis_web_request_get_username(request);
	PressWork *work;

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	work = g_new0(PressWork, 1);
	work->id = id;
	work->right = right;
	work->from_run = g_strcmp0(htmx_request_get_form_value(request, "from"), "run") == 0;
	work->user = g_strdup(user != NULL && user[0] != '\0' ? user : "an administrator");
	return axis_music_web_dispatch(self, request, press_run, press_done, work, press_work_free);
}

static HtmxResponse *
handle_stop(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return press(request, params, user_data, FALSE);
}

static HtmxResponse *
handle_right(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return press(request, params, user_data, TRUE);
}

void
axis_music_web_tags_write_register(
	AxisMusic *self,
	AxisWeb   *web
){
	axis_web_route_full(web, HTMX_METHOD_GET, "/music/tags/plans/:id/write", AXIS_WEB_ROUTE_ADMIN, handle_write_page, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/music/tags/plans/:id/write", AXIS_WEB_ROUTE_ADMIN, handle_write, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/music/tags/runs/:id/stop", AXIS_WEB_ROUTE_ADMIN, handle_stop, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/music/tags/albums/:id/right", AXIS_WEB_ROUTE_ADMIN, handle_right, self);
}
