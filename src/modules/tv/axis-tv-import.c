/*
 * axis-tv-import.c - the series' side of the import pipeline: whose a
 * download is (by its grab), what each video file in it holds (episodes of
 * THIS series, read from the file's own name, never another series'), the
 * files the episodes have now, linking a file to every episode it holds,
 * and the series' history
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The pipeline imports a series' download file by file (the owner answers
 * match(): see axis-import-run.c).  A file is imported when what its name
 * says it holds exists in the series' data and at least one of those
 * episodes is wanted (monitored with no file, below the cutoff, or one the
 * grab was for); a pack often holds more than was asked, and those wanted
 * are imported too.  Every other file is left in the download, listed with
 * its reason.  A file that holds two episodes is linked to both.
 */

#include "modules/tv/axis-tv-private.h"

#include <string.h>

#include "import/axis-import.h"
#include "identify/axis-identify.h"
#include "identify/axis-identify-ids.h"
#include "identify/axis-identify-rules.h"
#include "library/axis-library-name.h"

/* An episode's code in SQL ("S01E02"), of the series_episode row @e. */
#define EPISODE_CODE(e) "'S' || lpad(" e ".season_number::text, 2, '0') || 'E' || lpad(" e ".number::text, 2, '0')"

/* What a series' import holds on to (the target's owner data). */
typedef struct
{
	AxisTvSeries  *series;
	GPtrArray     *episodes;	/* AxisTvEpisode, not gone */
	AxisTvKnown   *known;
	GHashTable    *files;		/* episode id -> GPtrArray of AxisImportExisting */
	/* library file id -> GPtrArray of Holds: every episode each file holds,
	 * gone ones too (what an import must not take from them). */
	GHashTable    *holds;
	GHashTable    *grabbed;		/* episode ids the grab was for */
	AxisTvRules    rules;		/* as of the import: what an episode wants (Better releases) */
	AxisMetaTitle *title;		/* the series, with its other names */
	gint           bound_season;	/* a grab by force for a whole season: it; else -1 */
	gboolean       one_file;	/* the person ticked: one file holds the episodes picked */
	/* What the matcher is given of an anime series (add-anime-support, A2);
	 * for any other series only "not anime". */
	AxisTvAnime    anime;
	/* The grab's release states absolute numbers and no season and episode
	 * (an anime series' alone; not a grab by force): the grab claimed the
	 * episodes those numbers map to, so every file of it, however its own
	 * name states its episode, is placed only on an episode the grab claimed,
	 * and the download is placed whole or not at all (the A3 review). */
	gboolean       grab_absolute;
	/* Whether the download's files that are numbered absolutely can all be
	 * placed (lot_refusal()), kept for the files of one decision. */
	guint          lot_key;
	gboolean       lot_judged;
	gchar         *lot_reason;
	/* The grab recorded files that stay ({"keep": id}): a one-click grab
	 * (Grab, Grab it anyway) of a release that holds an episode with no file
	 * and episodes whose files no release may replace by itself
	 * (grab-fills-missing-episode).  Such a grab replaces nothing at all:
	 * every file of the download is placed beside the files its episodes
	 * have, never over them, and only when it holds an episode with no file
	 * (keep_beside()). */
	gboolean       replaces_nothing;
	/* The grab is of a pack taken to fill a season that is partly on disk
	 * (season-pack-fills-holes), by a search or by a person's Grab of a
	 * release a search judged so: the grab says so itself, with the episodes
	 * it fills (AXIS_TV_GRAB_FILLS(), @fills: episode ids), whatever keep
	 * entries it has.  It replaces nothing (@replaces_nothing), and a file of
	 * it is placed only when every episode it holds is one of @fills that is
	 * still monitored, not held, with no file, and with no file a scan
	 * missed lately (AxisTvEpisode.file_suspected); else it is left in the
	 * download, a double episode's file that also holds an episode with a
	 * file included, so that no episode gets a second copy (keep_beside()).
	 * An episode of @fills that gets no file is recorded (finished()).
	 * @manual: a person's Grab. */
	gboolean       fill;
	gboolean       manual;
	GHashTable    *fills;
	/* The grab is a person's Grab this one (set_aside "hand"), by force or
	 * not: only such a grab places a file on an episode held after a
	 * migration (match()). */
	gboolean       hand;
} ImportData;

static void
import_data_free(ImportData *d)
{
	g_free(d->lot_reason);
	axis_tv_anime_clear(&d->anime);
	axis_tv_series_free(d->series);
	g_clear_pointer(&d->episodes, g_ptr_array_unref);
	g_free(d->known);
	g_clear_pointer(&d->files, g_hash_table_unref);
	g_clear_pointer(&d->holds, g_hash_table_unref);
	g_clear_pointer(&d->grabbed, g_hash_table_unref);
	g_clear_pointer(&d->fills, g_hash_table_unref);
	axis_meta_title_free(d->title);
	g_free(d);
}

/* One episode a library file holds, for ImportData.holds. */
typedef struct
{
	gint64  episode;
	gint    season;
	gint    number;
	gchar  *label;	/* "S01E02" */
} Holds;

static void
holds_free(Holds *h)
{
	g_free(h->label);
	g_free(h);
}

static gint64
row_int(
	AxisDbResult *result,
	guint         row,
	guint         column,
	gint64        fallback
){
	gint64 value = fallback;

	if (!axis_db_result_get_int64(result, row, column, &value))
		return fallback;
	return value;
}

static gchar *
row_text(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	const gchar *text = axis_db_result_get_text(result, row, column);

	return text != NULL ? g_strdup(text) : NULL;
}

static AxisImportExisting *
existing_copy(const AxisImportExisting *e)
{
	AxisImportExisting *copy = g_new0(AxisImportExisting, 1);

	*copy = *e;
	copy->root_path = g_strdup(e->root_path);
	copy->rel_path = g_strdup(e->rel_path);
	copy->release_name = g_strdup(e->release_name);
	copy->also = g_strdup(e->also);
	copy->also_episodes = e->also_episodes != NULL ? g_array_copy(e->also_episodes) : NULL;
	return copy;
}

/* The episodes the file @file_id holds that are not among @ids (gint64), in
 * words ("S01E02, S01E03"), and in *@refs (AxisImportEpisodeRef); %NULL
 * (and *@refs %NULL) when it holds none other. */
static gchar *
also_holds(
	const ImportData  *d,
	gint64             file_id,
	const GArray      *ids,
	GArray           **refs
){
	GPtrArray *holds = d->holds != NULL ? g_hash_table_lookup(d->holds, &file_id) : NULL;
	GString *out = NULL;
	guint i;
	guint k;

	*refs = NULL;
	for (i = 0; holds != NULL && i < holds->len; i++) {
		const Holds *h = g_ptr_array_index(holds, i);
		gboolean inside = FALSE;

		for (k = 0; ids != NULL && k < ids->len && !inside; k++)
			inside = g_array_index(ids, gint64, k) == h->episode;
		if (inside)
			continue;
		if (out == NULL) {
			out = g_string_new(NULL);
			*refs = g_array_new(FALSE, FALSE, sizeof(AxisImportEpisodeRef));
		}
		g_string_append_printf(out, "%s%s", out->len > 0 ? ", " : "", h->label != NULL ? h->label : "another episode");
		{
			AxisImportEpisodeRef ref = { h->season, h->number };

			g_array_append_val(*refs, ref);
		}
	}
	return out != NULL ? g_string_free(out, FALSE) : NULL;
}

/* Each file of @unit's that also holds an episode outside @ids is marked so
 * (AxisImportExisting.also): no import retires it. */
static void
mark_also(
	const ImportData *d,
	AxisImportUnit   *unit,
	const GArray     *ids
){
	guint i;

	for (i = 0; unit->existing != NULL && i < unit->existing->len; i++) {
		AxisImportExisting *existing = g_ptr_array_index(unit->existing, i);

		g_free(existing->also);
		g_clear_pointer(&existing->also_episodes, g_array_unref);
		existing->also = also_holds(d, existing->library_file_id, ids, &existing->also_episodes);
	}
}

static gboolean
resolve(
	gpointer            data,
	AxisDbConn         *conn,
	gint64              download_id,
	gint64              owner_id,
	AxisImportTarget  **target_out,
	gchar             **problem,
	GError            **error
){
	AxisTv *self = data;
	g_autoptr(AxisDbResult) grab = NULL;
	g_autoptr(AxisDbResult) profile = NULL;
	g_autoptr(AxisDbResult) files = NULL;
	g_autoptr(AxisDbResult) grabbed = NULL;
	g_autoptr(AxisDbResult) alts = NULL;
	g_autoptr(AxisImportTarget) target = NULL;
	g_autofree gchar *download = axis_tv_int_text(download_id);
	g_autofree gchar *series_text = NULL;
	g_autofree gchar *ids = NULL;
	g_autofree gchar *unusable = NULL;
	g_autofree gchar *grab_release = NULL;
	const gchar *params[1];
	gint64 series_id = owner_id;
	gint64 grab_id = 0;
	gboolean set_aside = FALSE;
	gboolean numbering_ok = FALSE;
	gboolean bound = FALSE;
	gboolean one_file = FALSE;
	gint bound_season = -1;
	g_autofree gchar *ticked = NULL;
	g_autofree gchar *grabbed_under = NULL;
	g_autofree gchar *grab_by = NULL;
	g_autofree gchar *hold = NULL;
	gboolean replaces_nothing = FALSE;
	gboolean manual = TRUE;
	gboolean fill = FALSE;
	gboolean hand = FALSE;
	g_autofree gchar *fill_ids = NULL;
	ImportData *d;
	guint i;

	*target_out = NULL;
	*problem = NULL;
	/* Whose it is: the grab that sent it, and what a person set aside and
	 * ticked when they chose it (the files ticked replacing, those still at
	 * the quality the confirmation showed). */
	if (download_id > 0) {
		params[0] = download;
		if (!axis_db_conn_exec(conn, "SELECT g.id, g.series_id, g.release_name, g.set_aside IS NOT NULL, g.numbering_ok,"
		        " (SELECT string_agg(x->>'f', ',') FROM jsonb_array_elements(g.replaces_files) x JOIN series_file sf"
		        "  ON sf.file_id = (x->>'f')::bigint AND sf.series_id = g.series_id WHERE coalesce(x->>'q', '') ="
		        "  coalesce((SELECT coalesce(c.source_quality, '') FROM conversion c WHERE c.file_id = sf.file_id"
		        "  AND c.state = 'done' AND c.outcome = 'replace' ORDER BY c.id DESC LIMIT 1), sf.quality, '')),"
		        " g.source, g.bound, coalesce(g.bound_season, -1), g.grabbed_by,"
		        " EXISTS (SELECT 1 FROM jsonb_array_elements(g.forced) x WHERE x->>'c' = 'one_file'),"
		        /* A one-click grab that left files in place ({"keep": id}). */
		        " EXISTS (SELECT 1 FROM jsonb_array_elements(g.replaces_files) x"
		        "  WHERE jsonb_typeof(x) = 'object' AND x ? 'keep'), g.manual,"
		        /* A pack taken to fill a season, and the episodes it fills. */
		        " " AXIS_TV_GRAB_IS_FILL("g") ", array_to_string(ARRAY" AXIS_TV_GRAB_FILLS("g") ", ','),"
		        " coalesce(g.set_aside = 'hand', false)"
		        " FROM series_grab g WHERE g.download_id = $1::bigint ORDER BY g.closed_at IS NULL DESC, g.id DESC"
		        " LIMIT 1", 1, params, &grab, error))
			return FALSE;
		if (axis_db_result_get_n_rows(grab) > 0) {
			gint64 grabbed_for = row_int(grab, 0, 1, 0);

			if (owner_id <= 0 || owner_id == grabbed_for) {
				series_id = grabbed_for;
				grab_id = row_int(grab, 0, 0, 0);
				grab_release = row_text(grab, 0, 2);
				axis_db_result_get_boolean(grab, 0, 3, &set_aside);
				axis_db_result_get_boolean(grab, 0, 4, &numbering_ok);
				ticked = row_text(grab, 0, 5);
				grabbed_under = row_text(grab, 0, 6);
				/* By force: bound to the episodes it claimed (or the season
				 * named): the series' name in a file's name is not judged. */
				axis_db_result_get_boolean(grab, 0, 7, &bound);
				bound_season = (gint)row_int(grab, 0, 8, -1);
				grab_by = row_text(grab, 0, 9);
				axis_db_result_get_boolean(grab, 0, 10, &one_file);
				axis_db_result_get_boolean(grab, 0, 11, &replaces_nothing);
				axis_db_result_get_boolean(grab, 0, 12, &manual);
				axis_db_result_get_boolean(grab, 0, 13, &fill);
				fill_ids = row_text(grab, 0, 14);
				axis_db_result_get_boolean(grab, 0, 15, &hand);
			}
		}
	}
	if (series_id <= 0) {
		*problem = g_strdup("This download was not grabbed for a series Axis manages: import it by hand, choosing the "
			"series.");
		return TRUE;
	}
	d = g_new0(ImportData, 1);
	if (!axis_tv_store_series_one(conn, series_id, &d->series, error)) {
		import_data_free(d);
		return FALSE;
	}
	if (d->series == NULL) {
		import_data_free(d);
		*problem = g_strdup("The series this download was for is not managed any more.");
		return TRUE;
	}
	/* Grabbed under another numbering than the series follows now: its
	 * files' names would be read against the wrong one (add-metadata-tvdb).
	 * Held for a person, never imported by their names: the target says so
	 * (its hold), and the import is blocked with it until a person assigns
	 * the files by hand, naming the episodes as the series numbers them now
	 * (add-force-grab-and-assign, slice B). */
	if (grabbed_under != NULL && g_strcmp0(grabbed_under, d->series->episode_source) != 0)
		hold = g_strdup_printf("This download was grabbed while the series was numbered as %s numbers it; it "
			"follows %s now, so the names of its files would be read against the wrong numbering and land on other "
			"episodes. Nothing was imported. Select \"Assign by hand\" to say which episodes each file holds as the "
			"series is numbered now, or dismiss it and search again for what is still wanted.",
			axis_tv_source_label(grabbed_under), axis_tv_source_label(d->series->episode_source));
	ids = g_strdup_printf("{%" G_GINT64_FORMAT "}", series_id);
	series_text = axis_tv_int_text(series_id);
	params[0] = series_text;
	if (!axis_tv_store_episodes(conn, ids, FALSE, &d->episodes, error) ||
	    !axis_db_conn_exec(conn, "SELECT qp.format, qp.definition FROM series s JOIN quality_profile qp"
	        " ON qp.id = s.quality_profile_id WHERE s.id = $1::bigint", 1, params, &profile, error) ||
	    /* The files its episodes have now: what an import replaces. */
	    !axis_db_conn_exec(conn, "SELECT sfe.episode_id, lf.id, lf.root_id, lf.volume_id, r.rel_path, lf.rel_path,"
	        " lf.inode, lf.size, sf.quality, sf.release_name, sf.resolution, sf.kept,"
	        " coalesce(sf.kept_how = '" AXIS_TV_KEPT_HOW_BROUGHT "' AND sf.hand_how = 'brought', false),"
	        /* Each episode a file holds, gone ones too, for the files that
	         * also hold an episode outside what an import places. */
	        " " EPISODE_CODE("ep") ", ep.season_number, ep.number"
	        " FROM series_file sf"
	        " JOIN series_file_episode sfe ON sfe.file_id = sf.file_id JOIN library_file lf ON lf.id = sf.file_id"
	        " JOIN series_episode ep ON ep.id = sfe.episode_id"
	        " JOIN library_root r ON r.id = lf.root_id WHERE sf.series_id = $1::bigint AND lf.state = 'present'"
	        " AND lf.kind = 'video' ORDER BY lf.id, ep.season_number, ep.number, ep.id", 1, params, &files, error)) {
		import_data_free(d);
		return FALSE;
	}
	if (grab_id > 0) {
		g_autofree gchar *grab_text = axis_tv_int_text(grab_id);

		params[0] = grab_text;
		if (!axis_db_conn_exec(conn, "SELECT episode_id FROM series_grab_episode WHERE grab_id = $1::bigint", 1, params,
		        &grabbed, error)) {
			import_data_free(d);
			return FALSE;
		}
	}
	{
		g_autofree gchar *title = axis_tv_int_text(d->series->title_id);

		params[0] = title;
		if (!axis_db_conn_exec(conn, "SELECT title FROM meta_alt_title WHERE title_id = $1::bigint ORDER BY title"
		        " LIMIT 100", 1, params, &alts, error)) {
			import_data_free(d);
			return FALSE;
		}
	}
	d->known = g_new0(AxisTvKnown, MAX(d->episodes->len, 1));
	for (i = 0; i < d->episodes->len; i++) {
		const AxisTvEpisode *e = g_ptr_array_index(d->episodes, i);

		d->known[i].id = e->id;
		d->known[i].season = e->season;
		d->known[i].number = e->number;
		d->known[i].air_date = e->air_date;
	}
	/* An anime series: its absolute numbers as they are now, at import time,
	 * and its names, for files named by absolute number.  The rules are the
	 * import's from here (what an episode wants, below). */
	axis_tv_get_rules(self, &d->rules);
	if (!axis_tv_anime_init(&d->anime, conn, d->series, d->episodes, d->rules.today, error)) {
		import_data_free(d);
		return FALSE;
	}
	/* Whether the release was grabbed by absolute numbers: by what its name
	 * states (nothing but absolute numbers, read by itself or after the
	 * series' name), whatever those numbers map to now. */
	if (d->anime.read.anime && grab_release != NULL && !(set_aside && bound)) {
		g_autoptr(AxisRelease) parsed = axis_release_parse(grab_release);
		AxisReleaseStates states;

		axis_release_states(parsed, &states);
		if (states.kind == AXIS_RELEASE_HOLDS_NOTHING && g_strcmp0(states.code, "absolute_only") == 0 &&
		    !states.with_season) {
			d->grab_absolute = TRUE;
		} else if (states.kind == AXIS_RELEASE_HOLDS_NOTHING && g_strcmp0(states.code, "no_episode") == 0 &&
		           d->anime.read.titles != NULL) {
			AxisReleaseAfter after;

			axis_release_read_after(grab_release, d->anime.read.titles, d->anime.read.n_titles, &after);
			d->grab_absolute = after.read;
		}
	}
	d->files = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, (GDestroyNotify)g_ptr_array_unref);
	d->holds = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, (GDestroyNotify)g_ptr_array_unref);
	for (i = 0; i < axis_db_result_get_n_rows(files); i++) {
		gint64 episode = row_int(files, i, 0, 0);
		gint64 file_id = row_int(files, i, 1, 0);
		GPtrArray *list = g_hash_table_lookup(d->files, &episode);
		GPtrArray *held = g_hash_table_lookup(d->holds, &file_id);
		AxisImportExisting *existing = g_new0(AxisImportExisting, 1);
		const gchar *quality = axis_db_result_get_text(files, i, 8);
		Holds *h = g_new0(Holds, 1);

		if (held == NULL) {
			gint64 *key = g_new(gint64, 1);

			*key = file_id;
			held = g_ptr_array_new_with_free_func((GDestroyNotify)holds_free);
			g_hash_table_insert(d->holds, key, held);
		}
		h->episode = episode;
		h->label = row_text(files, i, 13);
		h->season = (gint)row_int(files, i, 14, -1);
		h->number = (gint)row_int(files, i, 15, -1);
		g_ptr_array_add(held, h);

		if (list == NULL) {
			gint64 *key = g_new(gint64, 1);

			*key = episode;
			list = g_ptr_array_new_with_free_func((GDestroyNotify)axis_import_existing_free);
			g_hash_table_insert(d->files, key, list);
		}
		existing->library_file_id = row_int(files, i, 1, 0);
		existing->root_id = row_int(files, i, 2, 0);
		existing->volume_id = row_int(files, i, 3, 0);
		existing->root_path = row_text(files, i, 4);
		existing->rel_path = row_text(files, i, 5);
		existing->inode = row_int(files, i, 6, 0);
		existing->size = row_int(files, i, 7, 0);
		if (quality == NULL || !axis_quality_from_name(quality, &existing->quality))
			existing->quality = AXIS_QUALITY_UNKNOWN;
		existing->release_name = row_text(files, i, 9);
		axis_db_result_get_boolean(files, i, 11, &existing->kept);
		{
			gboolean brought = FALSE;

			axis_db_result_get_boolean(files, i, 12, &brought);
			existing->kept_from = existing->kept && brought ? "Sonarr" : NULL;
		}
		existing->resolution = AXIS_RELEASE_RESOLUTION_NONE;
		/* A file of an unknown source found on disk: its resolution. */
		if (existing->quality == AXIS_QUALITY_UNKNOWN && axis_db_result_get_text(files, i, 10) != NULL) {
			AxisReleaseResolution r;

			for (r = AXIS_RELEASE_RESOLUTION_480P; r <= AXIS_RELEASE_RESOLUTION_2160P; r++) {
				if (g_strcmp0(axis_release_resolution_name(r), axis_db_result_get_text(files, i, 10)) == 0)
					existing->resolution = r;
			}
		}
		g_ptr_array_add(list, existing);
	}
	/* A person's one-click grab (Grab, Grab it anyway) that left files in
	 * place, and a pack taken to fill a season, which says so whether or not
	 * it found a file to keep (a file linked since its claim stays all the
	 * same): only such grabs record any (not a grab by hand or by force). */
	d->fill = !bound && fill;
	d->manual = manual;
	d->hand = hand;
	d->replaces_nothing = !bound && (replaces_nothing || fill);
	if (d->fill) {
		g_auto(GStrv) each = g_strsplit(fill_ids != NULL ? fill_ids : "", ",", 0);

		d->fills = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, NULL);
		for (i = 0; each[i] != NULL; i++) {
			gint64 *key;

			if (each[i][0] == '\0')
				continue;
			key = g_new(gint64, 1);
			*key = g_ascii_strtoll(each[i], NULL, 10);
			g_hash_table_add(d->fills, key);
		}
	}
	d->grabbed = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, NULL);
	for (i = 0; grabbed != NULL && i < axis_db_result_get_n_rows(grabbed); i++) {
		gint64 *key = g_new(gint64, 1);

		*key = row_int(grabbed, i, 0, 0);
		g_hash_table_add(d->grabbed, key);
	}
	d->title = axis_meta_title_new(AXIS_META_KIND_SERIES);
	d->title->id = d->series->title_id;
	d->title->title = g_strdup(d->series->title);
	d->title->original_title = g_strdup(d->series->original_title);
	d->title->year = d->series->year;
	if (axis_db_result_get_n_rows(alts) > 0)
		d->title->alt_titles = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_alt_title_free);
	for (i = 0; i < axis_db_result_get_n_rows(alts); i++) {
		AxisMetaAltTitle *alt = g_new0(AxisMetaAltTitle, 1);

		alt->title = row_text(alts, i, 0);
		g_ptr_array_add(d->title->alt_titles, alt);
	}

	target = axis_import_target_new();
	target->owner_id = series_id;
	target->grab_id = grab_id;
	target->grab_set_aside = set_aside;
	target->grab_numbering_ok = set_aside && numbering_ok;
	target->grab_ticked = axis_import_file_ids(set_aside ? ticked : NULL);
	target->grab_bound = set_aside && bound;
	target->grab_by = g_steal_pointer(&grab_by);
	target->hold = g_steal_pointer(&hold);
	/* A review of an assignment by hand is of this numbering. */
	target->stamp = g_strdup(d->series->episode_source);
	d->bound_season = target->grab_bound ? bound_season : -1;
	d->one_file = target->grab_bound && one_file;
	target->grab_release = g_steal_pointer(&grab_release);
	target->title_id = d->series->title_id;
	target->title = g_strdup(d->series->title);
	target->original_title = g_strdup(d->series->original_title);
	target->year = d->series->year;
	target->runtime_minutes = d->series->runtime;
	target->root_id = d->series->root_id;
	target->label = axis_tv_series_label(d->series->title, d->series->year);
	if (axis_db_result_get_n_rows(profile) > 0)
		target->profile_ok = axis_quality_stored_check((gint)row_int(profile, 0, 0, 0),
			axis_db_result_get_text(profile, 0, 1), &target->profile, &unusable);
	target->tmdb_id = g_strdup(d->series->tmdb_id);
	target->imdb_id = g_strdup(d->series->imdb_id);
	target->tvdb_id = g_strdup(d->series->tvdb_id);
	target->languages = axis_acquire_setting_languages(self->acquire);
	target->owner_data = d;
	target->owner_free = (GDestroyNotify)import_data_free;
	/* For the audio check (add-region-rule). */
	if (!axis_import_target_read_language(conn, target, error))
		return FALSE;
	*target_out = g_steal_pointer(&target);
	return TRUE;
}

static gint
compare_ints(
	gconstpointer a,
	gconstpointer b
){
	gint x = *(const gint *)a;
	gint y = *(const gint *)b;

	return x < y ? -1 : x > y;
}

/* Whether every episode of @indices (into the known episodes) is one the
 * grab claimed. */
static gboolean
all_grabbed(
	const ImportData *d,
	const GArray     *indices
){
	guint i;

	for (i = 0; i < indices->len; i++) {
		const AxisTvEpisode *e = g_ptr_array_index(d->episodes, g_array_index(indices, guint, i));

		if (!g_hash_table_contains(d->grabbed, &e->id))
			return FALSE;
	}
	return TRUE;
}

/* The same for episode ids. */
static gboolean
grabbed_ids(
	const ImportData *d,
	const GArray     *ids
){
	guint i;

	for (i = 0; i < ids->len; i++) {
		if (!g_hash_table_contains(d->grabbed, &g_array_index(ids, gint64, i)))
			return FALSE;
	}
	return ids->len > 0;
}

/* The index (into the episodes) of the claimed episode @number of @season;
 * -1 when the grab claimed no such episode. */
static gint
claimed_index(
	const ImportData *d,
	gint              season,
	gint              number
){
	guint i;

	for (i = 0; i < d->episodes->len; i++) {
		const AxisTvEpisode *e = g_ptr_array_index(d->episodes, i);

		if (e->season == season && e->number == number && g_hash_table_contains(d->grabbed, &e->id))
			return (gint)i;
	}
	return -1;
}

/* Whether the series has episodes of @season under the numbering followed. */
static gboolean
season_exists(
	const ImportData *d,
	gint              season
){
	guint i;

	for (i = 0; i < d->episodes->len; i++) {
		const AxisTvEpisode *e = g_ptr_array_index(d->episodes, i);

		if (e->season == season)
			return TRUE;
	}
	return FALSE;
}

/* Whether any video file of the download states @season in its own name
 * (then the pack is numbered as the series is). */
static gboolean
download_states_season(
	const AxisImportTarget *target,
	gint                    season
){
	guint i;

	if (target->grab_names == NULL)
		return FALSE;
	for (i = 0; i < target->grab_names->len; i++) {
		const gchar *name = g_ptr_array_index(target->grab_names, i);
		g_autofree gchar *ext = axis_import_extension(name, strlen(name));
		g_autofree gchar *stem = ext != NULL ? g_strndup(name, strlen(name) - strlen(ext)) : g_strdup(name);
		g_autoptr(AxisRelease) release = axis_release_parse(stem);

		if (release->season_first == season ||
		    (release->season_first >= 0 && release->season_first <= season && season <= release->season_last))
			return TRUE;
	}
	return FALSE;
}

/* Whether the download may be re-read within the bound season at all: decided
 * once for every video file, not per file.  Of the files that would be re-read
 * (the season they state is not the series', or they state none), all must
 * state one and the same season, or none a season; else none is re-read. */
static gboolean
reread_agreed(
	const ImportData       *d,
	const AxisImportTarget *target
){
	gint seen = -3;		/* -3: nothing yet; -1: no season; -2: a range */
	guint i;

	if (target->grab_names == NULL)
		return TRUE;
	for (i = 0; i < target->grab_names->len; i++) {
		const gchar *name = g_ptr_array_index(target->grab_names, i);
		g_autofree gchar *ext = axis_import_extension(name, strlen(name));
		g_autofree gchar *stem = ext != NULL ? g_strndup(name, strlen(name) - strlen(ext)) : g_strdup(name);
		g_autoptr(AxisRelease) release = axis_release_parse(stem);
		gint key = release->season_first < 0 ? -1 : release->season_last > release->season_first ? -2 :
			release->season_first;

		/* A file that states no episode is never re-read, so it votes for
		 * nothing; nor is one of a season the series has. */
		if (release->episode_count == 0 || (key >= 0 && season_exists(d, key)))
			continue;
		if (seen == -3)
			seen = key;
		else if (seen != key || key == -2)
			return FALSE;
	}
	return TRUE;
}

static gint
compare_uints(
	gconstpointer a,
	gconstpointer b
){
	guint x = *(const guint *)a;
	guint y = *(const guint *)b;

	return x < y ? -1 : x > y;
}

static AxisImportUnit *unit_by_hand(const ImportData *d, GArray *indices, const gchar *note);

/*
 * A file of a grab by force (add-force-grab-and-assign, F2).  The person
 * named what the release is (the episodes the grab claimed, or a whole
 * season), so the series' name in the file's name is not judged, and nothing
 * is guessed:
 *
 *  - The download's one video file, the grab made for episodes named one by
 *    one (of one season, as many as a file can hold): it is those episodes,
 *    and its name is not read.
 *  - Otherwise the file's own name is read for its episodes.  When the season
 *    and numbers it states are all episodes the grab claimed, it is those.
 *    Else, when everything claimed is in one season (a season named, or
 *    episodes of one season), the episode numbers it states are read within
 *    that season, whatever season the name says (the release's own numbering
 *    is what was set aside), and it is those when the grab claimed each.
 *  - Any other file is left in the download, to be assigned by hand.
 */
static gboolean
bound_match(
	const ImportData        *d,
	const AxisImportTarget  *target,
	const AxisRelease       *parsed,
	const AxisTvAnimeRead   *read,
	AxisImportUnit         **unit_out,
	gchar                  **reason
){
	g_autoptr(GArray) indices = g_array_new(FALSE, FALSE, sizeof(guint));
	g_autofree gchar *by_absolute = NULL;
	gint season = d->bound_season;
	gboolean one_season = TRUE;
	guint n_claimed = 0;
	guint i;

	/* The season everything claimed is in, if it is one. */
	for (i = 0; i < d->episodes->len; i++) {
		const AxisTvEpisode *e = g_ptr_array_index(d->episodes, i);

		if (!g_hash_table_contains(d->grabbed, &e->id))
			continue;
		n_claimed++;
		if (season < 0)
			season = e->season;
		else if (e->season != season)
			one_season = FALSE;
	}
	if (d->bound_season < 0 && target->grab_videos == 1 && one_season && n_claimed > 0 &&
	    (n_claimed == 1 || d->one_file) && n_claimed <= AXIS_IMPORT_EPISODES_MAX) {
		/* The one file is what was named: the one episode, or the several the
		 * person ticked one file holds.  Several picked and no such tick: the
		 * file's own name must state them (below), else it waits for assigning
		 * (a sample, or a file gone on a rerun, must not make a double
		 * episode). */
		for (i = 0; i < d->episodes->len; i++) {
			const AxisTvEpisode *e = g_ptr_array_index(d->episodes, i);

			if (g_hash_table_contains(d->grabbed, &e->id))
				g_array_append_val(indices, i);
		}
	} else {
		AxisTvHolds holds;

		/* (An anime series' file named by its absolute number is the episode
		 * that has the number, when the grab claimed it.) */
		axis_tv_match_release_anime(parsed, d->known, d->episodes->len, read, &holds);
		if (holds.ok && !holds.pack && holds.indices->len <= AXIS_IMPORT_EPISODES_MAX &&
		    all_grabbed(d, holds.indices)) {
			g_array_append_vals(indices, holds.indices->data, holds.indices->len);
			if (holds.by_absolute)
				by_absolute = g_strdup_printf(AXIS_TV_ABSOLUTE_NOTE ": %s (TheTVDB's numbering as of %s). The release was "
					"grabbed by force for it: the series' name in the file's name was not judged.", holds.absolute_text,
					read != NULL && read->today != NULL ? read->today : "today");
		} else if (one_season && season >= 0 && parsed->episode_count > 0 &&
		           parsed->episode_count <= AXIS_IMPORT_EPISODES_MAX && parsed->season_last <= parsed->season_first &&
		           (parsed->season_first < 0 || !season_exists(d, parsed->season_first)) &&
		           !download_states_season(target, season) && reread_agreed(d, target)) {
			/* Its episode numbers, within the season named. */
			for (i = 0; i < parsed->episode_count; i++) {
				gint at = claimed_index(d, season, parsed->episodes[i]);
				guint index = (guint)at;

				if (at < 0) {
					g_array_set_size(indices, 0);
					break;
				}
				g_array_append_val(indices, index);
			}
		}
		axis_tv_holds_clear(&holds);
	}
	if (indices->len == 0) {
		*reason = g_strdup("its name does not say which of the episodes this release was grabbed for by force it is, "
			"and nothing is guessed: assign it by hand");
		return FALSE;
	}
	*unit_out = unit_by_hand(d, indices, by_absolute != NULL ? by_absolute : "The release was grabbed by force for it: "
		"the series' name in the file's name was not judged.");
	return TRUE;
}

/* The unit of the episodes at @indices (into the episodes; sorted here) that
 * a person named, by a grab by force or by assigning the file by hand: its
 * episodes of one season, the files they have now, and @note. */
static AxisImportUnit *
unit_by_hand(
	const ImportData *d,
	GArray           *indices,
	const gchar      *note
){
	g_autoptr(GHashTable) seen = g_hash_table_new(g_int64_hash, g_int64_equal);
	AxisImportUnit *unit;
	GArray *ids;
	guint i;

	g_array_sort(indices, compare_uints);
	unit = axis_import_unit_new();
	ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	for (i = 0; i < indices->len; i++) {
		const AxisTvEpisode *e = g_ptr_array_index(d->episodes, g_array_index(indices, guint, i));
		GPtrArray *files = g_hash_table_lookup(d->files, &e->id);
		guint k;

		g_array_append_val(ids, e->id);
		unit->season = e->season;
		unit->episodes[unit->n_episodes++] = e->number;
		unit->runtime_minutes += e->runtime > 0 ? e->runtime : d->series->runtime;
		if (unit->episode_title == NULL && e->title != NULL)
			unit->episode_title = g_strdup(e->title);
		if (unit->air_date == NULL && e->air_date != NULL)
			unit->air_date = g_strdup(e->air_date);
		for (k = 0; files != NULL && k < files->len; k++) {
			const AxisImportExisting *existing = g_ptr_array_index(files, k);

			if (g_hash_table_contains(seen, &existing->library_file_id))
				continue;
			g_hash_table_add(seen, (gpointer)&existing->library_file_id);
			g_ptr_array_add(unit->existing, existing_copy(existing));
		}
	}
	{
		g_autofree gchar *first = axis_tv_episode_label(unit->season, unit->episodes[0]);

		unit->label = unit->n_episodes > 1 ? g_strdup_printf("%s-E%02d", first, unit->episodes[unit->n_episodes - 1]) :
			g_strdup(first);
	}
	mark_also(d, unit, ids);
	unit->by_hand = TRUE;
	unit->note = g_strdup(note);
	unit->owner_data = ids;
	unit->owner_free = (GDestroyNotify)g_array_unref;
	return unit;
}

/* ── Assigned by hand (add-force-grab-and-assign, slice B) ──────── */

/* "S01E03 S01E04", as a person writes what a file holds: episodes of the
 * series in the numbering it follows now, of one season, as many as one file
 * can hold.  Their ids, in the order of the data. */
static gboolean
assign_read(
	gpointer                 data,
	const AxisImportTarget  *target,
	const gchar             *said,
	GArray                 **ids_out,
	gchar                  **problem
){
	const ImportData *d = target->owner_data;
	g_autoptr(GArray) ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_auto(GStrv) tokens = NULL;
	gint season = -1;
	guint i;
	guint k;

	*ids_out = NULL;
	*problem = NULL;
	if (d == NULL || said == NULL || strlen(said) > 400) {
		*problem = g_strdup("That is too long to be a list of episodes");
		return FALSE;
	}
	tokens = g_strsplit_set(said, " ,;\t\r\n", -1);
	for (i = 0; tokens[i] != NULL; i++) {
		const gchar *token = tokens[i];
		gchar *end = NULL;
		gint64 s;
		gint64 n;
		gint64 id = 0;

		if (token[0] == '\0')
			continue;
		if (strlen(token) > 16 || (token[0] != 's' && token[0] != 'S') || !g_ascii_isdigit(token[1]))
			goto bad;
		s = g_ascii_strtoll(token + 1, &end, 10);
		if (end == NULL || (*end != 'e' && *end != 'E') || !g_ascii_isdigit(end[1]))
			goto bad;
		n = g_ascii_strtoll(end + 1, &end, 10);
		if (end == NULL || *end != '\0' || s < 0 || s > 100000 || n < 0 || n > 100000)
			goto bad;
		for (k = 0; k < d->episodes->len && id == 0; k++) {
			const AxisTvEpisode *e = g_ptr_array_index(d->episodes, k);

			if (e->season == s && e->number == n)
				id = e->id;
		}
		if (id == 0) {
			g_autofree gchar *label = axis_tv_episode_label((gint)s, (gint)n);

			*problem = g_strdup_printf("The series has no episode %s in the numbering it follows", label);
			return FALSE;
		}
		if (season >= 0 && season != s) {
			*problem = g_strdup("One file holds episodes of one season: these are of two");
			return FALSE;
		}
		season = (gint)s;
		for (k = 0; k < ids->len; k++) {
			if (g_array_index(ids, gint64, k) == id)
				break;
		}
		if (k == ids->len)
			g_array_append_val(ids, id);
		if (ids->len > AXIS_IMPORT_EPISODES_MAX) {
			*problem = g_strdup_printf("One file can hold at most %d episodes", AXIS_IMPORT_EPISODES_MAX);
			return FALSE;
		}
		continue;
	bad:
		*problem = g_strdup_printf("\"%s\" is not an episode: write each as S01E03, with a space between two", token);
		return FALSE;
	}
	if (ids->len == 0) {
		*problem = g_strdup("Say which episodes it holds, each as S01E03, with a space between two");
		return FALSE;
	}
	*ids_out = g_steal_pointer(&ids);
	return TRUE;
}

/* The unit of the episodes a person assigned a file to: its name is not
 * read, and whether they are wanted is not asked. */
static gboolean
assigned(
	gpointer                 data,
	const AxisImportTarget  *target,
	const GArray            *ids,
	AxisImportUnit         **unit_out,
	gchar                  **reason
){
	const ImportData *d = target->owner_data;
	g_autoptr(GArray) indices = g_array_new(FALSE, FALSE, sizeof(guint));
	gint season = -1;
	guint i;
	guint k;

	*unit_out = NULL;
	*reason = NULL;
	for (i = 0; d != NULL && ids != NULL && i < ids->len; i++) {
		gboolean found = FALSE;

		for (k = 0; k < d->episodes->len && !found; k++) {
			const AxisTvEpisode *e = g_ptr_array_index(d->episodes, k);

			if (e->id != g_array_index(ids, gint64, i))
				continue;
			found = season < 0 || season == e->season;
			season = e->season;
			if (found)
				g_array_append_val(indices, k);
		}
		if (!found) {
			*reason = g_strdup("an episode it was assigned to is not in the series' data any more (the numbering or "
				"the data changed since)");
			return FALSE;
		}
	}
	if (indices->len == 0 || indices->len > AXIS_IMPORT_EPISODES_MAX) {
		*reason = g_strdup("it was assigned to no episode");
		return FALSE;
	}
	*unit_out = unit_by_hand(d, indices, "Assigned by hand: its name was not read.");
	return TRUE;
}

/* The series is locked while its files are assigned, as it is for every
 * change of its links. */
static gboolean
assign_lock(
	gpointer     data,
	AxisDbConn  *conn,
	gint64       owner_id,
	GError     **error
){
	gboolean found = FALSE;

	return axis_tv_store_lock(conn, owner_id, &found, error);
}

/* An episode another grab holds is that grab's: its download is on the way
 * for it.  (The import's own grab is expected.) */
static gboolean
assign_claimed(
	gpointer                 data,
	AxisDbConn              *conn,
	const AxisImportTarget  *target,
	const GArray            *ids,
	gchar                  **problem,
	GError                 **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GString) array = g_string_new("{");
	g_autofree gchar *grab = axis_tv_int_text(target->grab_id);
	const gchar *params[2];
	guint i;

	*problem = NULL;
	for (i = 0; ids != NULL && i < ids->len; i++)
		g_string_append_printf(array, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "", g_array_index(ids, gint64, i));
	g_string_append_c(array, '}');
	params[0] = array->str;
	params[1] = grab;
	if (!axis_db_conn_exec(conn, "SELECT 'S' || lpad(e.season_number::text, 2, '0') || 'E' || lpad(e.number::text, 2, '0'),"
	        " g.release_name FROM series_grab_episode ge JOIN series_grab g ON g.id = ge.grab_id"
	        " JOIN series_episode e ON e.id = ge.episode_id WHERE ge.episode_id = ANY ($1::bigint[])"
	        " AND g.closed_at IS NULL AND g.id <> $2::bigint ORDER BY e.season_number, e.number LIMIT 1", 2, params,
	        &rows, error))
		return FALSE;
	if (axis_db_result_get_n_rows(rows) > 0)
		*problem = g_strdup_printf("%s is being downloaded by another grab (%s). Wait for it, or remove that download "
			"on the Downloads page, then assign again.", axis_db_result_get_text(rows, 0, 0),
			axis_db_result_get_text(rows, 0, 1) != NULL ? axis_db_result_get_text(rows, 0, 1) : "a release");
	return TRUE;
}

/*
 * A download of an anime series whose files are numbered absolutely is placed
 * whole or not at all (add-anime-support, A2).  One file whose number maps to
 * no episode, to an episode not aired, or to an episode the grab did not
 * claim is the first sign of a mapping that is off by some episodes, and then
 * every other file's place is in doubt too.  So when any video file of the
 * download is numbered absolutely and cannot be placed, none that is read by
 * an absolute number is: they wait for "Assign by hand".  A file that states
 * a season and an episode, a special named by a word and a file that names no
 * episode at all stand in nobody's way.
 *
 * Returns: (nullable) (transfer none): why the lot is refused, naming the
 * first file at fault; %NULL when it is not.
 */
static const gchar *
lot_refusal(
	ImportData              *d,
	const AxisImportTarget  *target
){
	g_autoptr(GHashTable) covered = g_hash_table_new(g_int64_hash, g_int64_equal);
	const gchar *stray = NULL;
	guint key = 17;
	guint i;

	if (!d->anime.read.anime || target->grab_names == NULL)
		return NULL;
	for (i = 0; i < target->grab_names->len; i++)
		key = key * 31 + g_str_hash(g_ptr_array_index(target->grab_names, i));
	if (d->lot_judged && d->lot_key == key)
		return d->lot_reason;
	g_clear_pointer(&d->lot_reason, g_free);
	d->lot_judged = TRUE;
	d->lot_key = key;
	for (i = 0; i < target->grab_names->len && d->lot_reason == NULL; i++) {
		const gchar *name = g_ptr_array_index(target->grab_names, i);
		g_autofree gchar *ext = axis_import_extension(name, strlen(name));
		g_autofree gchar *stem = ext != NULL ? g_strndup(name, strlen(name) - strlen(ext)) : g_strdup(name);
		g_autoptr(AxisRelease) release = axis_release_parse(stem);
		AxisTvAnimeRead read = d->anime.read;
		AxisTvHolds holds;

		read.name = name;
		/* Another title's file is not this series', as in match(). */
		if (release->title != NULL) {
			const AxisMetaTitle *candidates[1];

			candidates[0] = d->title;
			if (axis_release_match(release, candidates, 1, NULL, NULL) == AXIS_RELEASE_MATCH_NONE &&
			    !axis_tv_anime_claims(release, &read, NULL, NULL)) {
				/* (Unless it begins with the series' name and what follows is
				 * a doubtful number: that is a file numbered absolutely, and
				 * match() leaves it for that reason.  So does the lot: the
				 * matcher is not asked about a name match() never gives it.) */
				AxisReleaseAfter after;

				axis_release_read_after(name, read.titles, read.n_titles, &after);
				if (after.titled && after.code != NULL && strcmp(after.code, "no_number") != 0 &&
				    strcmp(after.code, "special") != 0 && axis_release_after_words(after.code) != NULL)
					d->lot_reason = g_strdup_printf("another file of this download, %s, begins with the series' name "
						"and is not read: %s", name, axis_release_after_words(after.code));
				else if (stray == NULL)
					stray = name;
				continue;
			}
		}
		axis_tv_match_release_anime(release, d->known, d->episodes->len, &read, &holds);
		if (holds.ok && holds.by_absolute && !all_grabbed(d, holds.indices))
			d->lot_reason = g_strdup_printf("another file of this download, %s, gives %s by its absolute number (%s), "
				"which this download was not grabbed for", name, holds.label, holds.absolute_text);
		else if (!holds.ok && holds.code != NULL && (g_str_has_prefix(holds.code, "absolute_") ||
		         strcmp(holds.code, "season_and_absolute") == 0 || strcmp(holds.code, "numberings_differ") == 0))
			d->lot_reason = g_strdup_printf("another file of this download, %s, is numbered absolutely and cannot be "
				"placed: %s", name, holds.text);
		/* A download grabbed by absolute numbers: a file that states a season
		 * and an episode the grab did not claim is outside the claim too. */
		else if (d->grab_absolute && holds.ok && !holds.pack && !all_grabbed(d, holds.indices))
			d->lot_reason = g_strdup_printf("another file of this download, %s, gives %s, which this download was not "
				"grabbed for", name, holds.label);
		else if (holds.ok && !holds.pack) {
			guint k;

			for (k = 0; k < holds.indices->len; k++) {
				const AxisTvEpisode *e = g_ptr_array_index(d->episodes, g_array_index(holds.indices, guint, k));

				g_hash_table_add(covered, (gpointer)&e->id);
			}
		} else if (stray == NULL) {
			stray = name;
		}
		axis_tv_holds_clear(&holds);
	}
	/* A download grabbed by absolute numbers whose files' names do not account
	 * for every episode it was grabbed for, while one of its files does not
	 * say which episode it is: that file may be the missing one.  Placing the
	 * others would end the import as done, remove the download and leave the
	 * episode to be searched for again (and this very release grabbed again):
	 * nothing is placed, and a person assigns the files. */
	if (d->grab_absolute && d->lot_reason == NULL && stray != NULL &&
	    g_hash_table_size(covered) < g_hash_table_size(d->grabbed))
		d->lot_reason = g_strdup_printf("another file of this download, %s, does not say which episode it is, and the "
			"names of the files account for %u of the %u episodes the download was grabbed for", stray,
			g_hash_table_size(covered), g_hash_table_size(d->grabbed));
	return d->lot_reason;
}

/*
 * A one-click grab took this download for the episodes that had no file, and
 * recorded files that stay: such a grab replaces nothing at all
 * (grab-fills-missing-episode; ImportData.replaces_nothing).  For every file
 * of the download, whatever episodes the grab claimed: each file its
 * episodes (@indices, into the known ones) have now, recorded or not,
 * protected or not, linked since the grab or not, is taken out of @unit's
 * existing ones, so that nothing decides against it, retires it or records
 * it as replaced, whatever "import anyway" says; @unit says which of its
 * episodes keep theirs (AxisImportUnit.beside).  The file is placed only
 * when it holds an episode that has no file now: one that holds only
 * episodes that have files is left in the download (*@reason), since placing
 * it would only make a second copy.  A pack taken to fill a season
 * (ImportData.fill, season-pack-fills-holes) leaves a file that holds both
 * in the download too: placed, it would give the episodes that have a file a
 * second one, which a fill never does (a person's one click of another
 * release does, and says so first).  And it places a file only when each
 * episode it holds with no file is one the fill was taken for that is still
 * monitored and not held, and whose file, if it had one, no scan missed
 * lately: an episode held, or not wanted, when the fill was judged gets
 * nothing from it, whatever its grab claimed.  %TRUE when the file goes on
 * to be decided as any other.
 */
static gboolean
keep_beside(
	const ImportData        *d,
	const AxisImportTarget  *target,
	AxisImportUnit          *unit,
	const GArray            *indices,
	const gchar             *label,
	gchar                  **reason
){
	g_autoptr(GString) beside = NULL;
	const AxisTvEpisode *stop = NULL;
	const gchar *how = d->manual ? "grabbed with one click to fill a season" : "taken by a search to fill a season";
	gboolean hole = FALSE;
	guint n_beside = 0;
	guint i;

	if (!d->replaces_nothing || target->grab_bound || target->assigned)
		return TRUE;
	beside = g_string_new(NULL);
	for (i = 0; i < indices->len; i++) {
		const AxisTvEpisode *e = g_ptr_array_index(d->episodes, g_array_index(indices, guint, i));
		GPtrArray *files = g_hash_table_lookup(d->files, &e->id);
		g_autofree gchar *code = NULL;

		if (files == NULL || files->len == 0) {
			hole = TRUE;
			/* A fill's: an episode it fills, as it is now. */
			/* (A file a scan did not see lately, which may be seen again: its
			 * episode is not filled, so that it does not end with two files;
			 * the same fact judge() and plan_one_series() read.) */
			/* (One held after a migration is refused before, for any grab
			 * but Grab this one: match().) */
			if (d->fill && stop == NULL && (d->fills == NULL || !g_hash_table_contains(d->fills, &e->id) ||
			    !e->monitored || e->file_suspected))
				stop = e;
			continue;
		}
		code = axis_tv_episode_label(e->season, e->number);
		g_string_append_printf(beside, "%s%s", beside->len > 0 ? ", " : "", code);
		n_beside++;
	}
	if (unit->existing != NULL)
		g_ptr_array_set_size(unit->existing, 0);
	if (!hole) {
		*reason = g_strdup_printf("it holds %s, and %s a file already: this download was %s for the episodes that had "
			"no file, and it replaces nothing, so a file that holds only episodes that have files is not placed", label,
			n_beside == 1 ? "that episode has" : "each of those episodes has", d->fill ? how : "grabbed with one click");
		return FALSE;
	}
	if (d->fill && n_beside > 0) {
		*reason = g_strdup_printf("it holds %s, and %s %s a file already: this download was %s for the episodes that "
			"had no file, and it replaces nothing, so a file that also holds an episode with a file is not placed, which "
			"would give that episode a second copy. The episode with no file is searched for again", label, beside->str,
			n_beside == 1 ? "has" : "have", how);
		return FALSE;
	}
	if (stop != NULL) {
		g_autofree gchar *code = axis_tv_episode_label(stop->season, stop->number);

		if (stop->file_suspected)
			*reason = g_strdup_printf("it holds %s, whose file a scan of the library did not see lately and may see "
				"again: this download was %s, and it gives no episode a second copy, so the file is not placed", code,
				how);
		else
			*reason = g_strdup_printf("it holds %s, which %s: this download was %s, and it places a file only on an "
				"episode it was taken to fill that is still monitored, not held and without a file, so the file is not "
				"placed", code, d->fills == NULL || !g_hash_table_contains(d->fills, &stop->id) ? "it was not taken to "
				"fill" : "is not monitored now", how);
		return FALSE;
	}
	if (n_beside > 0)
		unit->beside = g_string_free(g_steal_pointer(&beside), FALSE);
	return TRUE;
}

static gboolean
match(
	gpointer                 data,
	const AxisImportTarget  *target,
	const AxisRelease       *parsed,
	const gchar             *file_name,
	AxisImportUnit         **unit_out,
	gchar                  **reason
){
	ImportData *d = target->owner_data;
	g_autoptr(GHashTable) seen = g_hash_table_new(g_int64_hash, g_int64_equal);
	g_autoptr(GArray) numbers = g_array_new(FALSE, FALSE, sizeof(gint));
	g_autofree gchar *note = NULL;
	AxisTvAnimeRead read;
	AxisTvHolds holds;
	AxisImportUnit *unit;
	GArray *ids;
	gboolean wanted = FALSE;
	guint i;

	*unit_out = NULL;
	*reason = NULL;
	if (d == NULL || parsed == NULL)
		return FALSE;
	/* An anime series: the file's own name, for a name numbered absolutely.
	 * For any other series this says "not anime" and nothing more. */
	read = d->anime.read;
	read.name = read.anime ? file_name : NULL;
	/* By force: bound to what the person named. */
	if (target->grab_bound)
		return bound_match(d, target, parsed, &read, unit_out, reason);
	/* A name that states a title states this series' (with its other
	 * names), or it is not this series' file. */
	if (parsed->title != NULL) {
		const AxisMetaTitle *candidates[1];
		gint matched = -1;

		candidates[0] = d->title;
		if (axis_release_match(parsed, candidates, 1, &matched, NULL) == AXIS_RELEASE_MATCH_NONE) {
			g_autofree gchar *why_not = NULL;

			/* An anime series' name with a bare number after it reads, by
			 * itself, as another title ("Tenkuu Rangers 137"). */
			if (!axis_tv_anime_claims(parsed, &read, NULL, &why_not)) {
				*reason = why_not != NULL ?
					g_strdup_printf("its name begins with the series' name, but %s", why_not) :
					g_strdup_printf("its name says \"%s\", not %s", parsed->title, target->label);
				return FALSE;
			}
		}
	}
	axis_tv_match_release_anime(parsed, d->known, d->episodes->len, &read, &holds);
	/* A release a person took although it numbers its episodes otherwise
	 * than the data, as its confirmation said: a file that holds episodes
	 * the grab claimed and a number the data does not have is placed for
	 * the claimed ones alone, the other number noted.  Never otherwise. */
	if (!holds.ok && target->grab_numbering_ok && holds.found != NULL && holds.found->len > 0 &&
	    all_grabbed(d, holds.found)) {
		guint first = g_array_index(holds.found, guint, 0);

		note = g_strdup_printf("Its name also says %s, which the series' data does not have: it is placed for %s "
			"alone.", holds.missing, holds.found_label);
		g_array_set_size(holds.indices, 0);
		g_array_append_vals(holds.indices, holds.found->data, holds.found->len);
		g_free(holds.label);
		holds.label = g_strdup(holds.found_label);
		holds.season_first = d->known[first].season;
		holds.season_last = d->known[first].season;
		holds.ok = TRUE;
	}
	if (!holds.ok) {
		*reason = g_steal_pointer(&holds.text);
		axis_tv_holds_clear(&holds);
		return FALSE;
	}
	if (holds.pack) {
		*reason = g_strdup_printf("its name says it is a whole season (%s), not an episode", holds.label);
		axis_tv_holds_clear(&holds);
		return FALSE;
	}
	if (holds.indices->len > AXIS_IMPORT_EPISODES_MAX) {
		*reason = g_strdup_printf("it holds more episodes (%u) than a name can state", holds.indices->len);
		axis_tv_holds_clear(&holds);
		return FALSE;
	}
	/* Read by an absolute number: placed only on an episode its grab
	 * claimed, whatever else is wanted.  The claim was made by episode id, so
	 * a number TheTVDB moved since the grab places nothing on an episode
	 * nobody decided on. */
	if (holds.by_absolute) {
		const gchar *lot;

		if (!all_grabbed(d, holds.indices)) {
			*reason = g_strdup_printf("its name gives %s by its absolute number (%s), and this download was not "
				"grabbed for that episode: a file read by an absolute number is placed only on an episode its grab "
				"claimed. Assign it by hand", holds.label, holds.absolute_text);
			axis_tv_holds_clear(&holds);
			return FALSE;
		}
		/* Whole or not at all. */
		lot = lot_refusal(d, target);
		if (lot != NULL) {
			*reason = g_strdup_printf("its name gives %s by its absolute number (%s), but %s. A download whose files "
				"are numbered absolutely is placed whole or not at all, since one number that does not fit puts the "
				"others in doubt. Assign the files by hand", holds.label, holds.absolute_text, lot);
			axis_tv_holds_clear(&holds);
			return FALSE;
		}
		note = g_strdup_printf(AXIS_TV_ABSOLUTE_NOTE ": %s (TheTVDB's numbering as of %s).", holds.absolute_text,
			read.today != NULL ? read.today : "today");
	} else if (d->grab_absolute) {
		/* The download was grabbed by absolute numbers, for the episodes those
		 * map to and no other.  A file of it that states a season and an
		 * episode is held to the same claim (it was placed on whatever wanted
		 * episode its name said: the A3 review's blocker), and to the lot. */
		const gchar *lot;

		if (!all_grabbed(d, holds.indices)) {
			*reason = g_strdup_printf("it holds %s, and this download was grabbed by absolute numbers for other "
				"episodes: a file of such a download is placed only on an episode its grab claimed. Assign it by hand",
				holds.label);
			axis_tv_holds_clear(&holds);
			return FALSE;
		}
		lot = lot_refusal(d, target);
		if (lot != NULL) {
			*reason = g_strdup_printf("it holds %s, but %s. A download that was grabbed by absolute numbers is placed "
				"whole or not at all, since one file that does not fit puts the others in doubt. Assign the files by "
				"hand", holds.label, lot);
			axis_tv_holds_clear(&holds);
			return FALSE;
		}
	}
	/* Held after a migration, monitored or not, claimed or not: the app it was
	 * brought from has a file for it that Axis does not see, so a file placed
	 * on it would be a second copy.  Only a person's Grab this one places it
	 * (by force too, bound_match(), and an assignment by hand, which does not
	 * come here); any other grab leaves the file in the download, as its
	 * search said (judge() in axis-tv-search.c: the second review's finding
	 * 6). */
	for (i = 0; !d->hand && i < holds.indices->len; i++) {
		const AxisTvEpisode *e = g_ptr_array_index(d->episodes, g_array_index(holds.indices, guint, i));
		g_autofree gchar *code = NULL;

		if (!axis_tv_hold_stops(e->search_hold))
			continue;
		code = axis_tv_episode_label(e->season, e->number);
		*reason = g_strdup_printf("it holds %s, which is held after the migration from Sonarr, which has a file for it "
			"that Axis does not see: only Grab this one, from a manual search, places a file on it, so that it does "
			"not end with two copies", code);
		axis_tv_holds_clear(&holds);
		return FALSE;
	}
	unit = axis_import_unit_new();
	ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	for (i = 0; i < holds.indices->len; i++) {
		const AxisTvEpisode *e = g_ptr_array_index(d->episodes, g_array_index(holds.indices, guint, i));
		GPtrArray *files = g_hash_table_lookup(d->files, &e->id);
		guint k;

		g_array_append_val(ids, e->id);
		g_array_append_val(numbers, e->number);
		if (e->monitored && (e->n_files == 0 || axis_tv_episode_upgradable(e, d->series, &d->rules)))
			wanted = TRUE;
		if (g_hash_table_contains(d->grabbed, &e->id))
			wanted = TRUE;
		unit->runtime_minutes += e->runtime > 0 ? e->runtime : d->series->runtime;
		if (unit->episode_title == NULL && e->title != NULL)
			unit->episode_title = g_strdup(e->title);
		if (unit->air_date == NULL && e->air_date != NULL)
			unit->air_date = g_strdup(e->air_date);
		/* The files these episodes have now, each once (a double episode's
		 * file is both's). */
		for (k = 0; files != NULL && k < files->len; k++) {
			const AxisImportExisting *existing = g_ptr_array_index(files, k);

			if (g_hash_table_contains(seen, &existing->library_file_id))
				continue;
			g_hash_table_add(seen, (gpointer)&existing->library_file_id);
			g_ptr_array_add(unit->existing, existing_copy(existing));
		}
	}
	if (!wanted) {
		*reason = g_strdup_printf("it holds %s, which is not wanted (in the library already, or not monitored)",
			holds.label);
		axis_import_unit_free(unit);
		g_array_unref(ids);
		axis_tv_holds_clear(&holds);
		return FALSE;
	}
	if (!keep_beside(d, target, unit, holds.indices, holds.label, reason)) {
		axis_import_unit_free(unit);
		g_array_unref(ids);
		axis_tv_holds_clear(&holds);
		return FALSE;
	}
	mark_also(d, unit, ids);
	g_array_sort(numbers, compare_ints);
	unit->season = holds.season_first;
	unit->n_episodes = numbers->len;
	for (i = 0; i < numbers->len; i++)
		unit->episodes[i] = g_array_index(numbers, gint, i);
	unit->label = g_strdup(holds.label);
	/* What a person set aside is for the episodes their grab claimed: a
	 * file of any other is judged as any import's. */
	unit->by_hand = target->grab_set_aside && grabbed_ids(d, ids);
	unit->note = g_steal_pointer(&note);
	unit->owner_data = ids;
	unit->owner_free = (GDestroyNotify)g_array_unref;
	axis_tv_holds_clear(&holds);
	*unit_out = unit;
	return TRUE;
}

static gboolean
link_file(
	gpointer                data,
	AxisDbConn             *conn,
	const AxisImportTarget *target,
	const AxisImportLinked *linked,
	GError                **error
){
	const GArray *ids = linked->unit != NULL ? linked->unit->owner_data : NULL;
	g_autoptr(GString) array = g_string_new("{");
	g_autofree gchar *file = axis_tv_int_text(linked->library_file_id);
	g_autofree gchar *series = axis_tv_int_text(target->owner_id);
	/* (No import: a recycled duplicate a person put back, by-hand.) */
	g_autofree gchar *import = linked->import_id > 0 ? axis_tv_int_text(linked->import_id) : NULL;
	g_autofree gchar *release = axis_tv_text_cut(linked->release_name, 300);
	g_autofree gchar *quality_text = axis_tv_text_cut(linked->quality_text, 1000);
	/* A file a person assigned by hand is theirs; else the file of a grab by
	 * force is the person's who forced it. */
	g_autofree gchar *by = axis_tv_text_cut(linked->hand_how != NULL ? linked->hand_by :
		target->grab_by != NULL ? target->grab_by : linked->user, 200);
	gboolean forced = target->grab_bound && linked->unit != NULL && linked->unit->by_hand;
	const gchar *how = linked->hand_how != NULL ? linked->hand_how : forced ? "forced" : NULL;
	const gchar *params[11];
	guint i;

	if (ids == NULL || ids->len == 0) {
		g_set_error_literal(error, AXIS_TV_ERROR, AXIS_TV_ERROR_INVALID, "a series' file must hold an episode");
		return FALSE;
	}
	for (i = 0; i < ids->len; i++)
		g_string_append_printf(array, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "", g_array_index(ids, gint64, i));
	g_string_append_c(array, '}');
	params[0] = file;
	params[1] = series;
	params[2] = linked->quality != AXIS_QUALITY_UNKNOWN ? axis_quality_name(linked->quality) : NULL;
	params[3] = release;
	params[4] = quality_text;
	params[5] = import;
	params[6] = linked->user;
	/* The file of a grab by force is linked by the person who forced it, and
	 * kept by hand: no automatic search replaces it until a person lets it
	 * go (0062_force_grab.sql); so is a file a person assigned by hand
	 * ("assigned").  Any other import's link is the import's. */
	params[7] = how;
	params[8] = how != NULL ? by : NULL;
	/* A link put back as it was: when the hand made it, and why it is kept. */
	params[9] = how != NULL ? linked->hand_at : NULL;
	params[10] = how != NULL ? linked->kept_how : NULL;
	if (!axis_db_conn_exec(conn, "INSERT INTO series_file (file_id, series_id, quality, release_name, quality_text,"
	        " import_id, linked_by, hand_how, hand_by, hand_at, kept, kept_how) VALUES ($1::bigint, $2::bigint, $3, $4, $5,"
	        " $6::bigint, $7, $8, $9, CASE WHEN $8::text IS NOT NULL THEN coalesce($10::timestamptz, now()) END,"
	        " $8::text IS NOT NULL, $11::text)"
	        " ON CONFLICT (file_id) DO UPDATE SET series_id = EXCLUDED.series_id, quality = EXCLUDED.quality,"
	        " release_name = EXCLUDED.release_name, quality_text = EXCLUDED.quality_text, import_id = EXCLUDED.import_id,"
	        " identity_id = NULL, resolution = NULL, linked_by = EXCLUDED.linked_by, linked_at = now(),"
	        /* What a person did to the file stays (a re-link by an import is
	         * not theirs); only a link by force replaces it. */
	        " hand_how = coalesce(EXCLUDED.hand_how, series_file.hand_how),"
	        " hand_by = CASE WHEN EXCLUDED.hand_how IS NOT NULL THEN EXCLUDED.hand_by ELSE series_file.hand_by END,"
	        " hand_at = coalesce(EXCLUDED.hand_at, series_file.hand_at), kept = EXCLUDED.kept OR series_file.kept,"
	        /* Kept because it was brought over only while the stamp stays the
	         * bringing over's (0073_arr_brought_kept.sql). */
	        " kept_how = CASE WHEN EXCLUDED.hand_how IS NULL THEN series_file.kept_how ELSE EXCLUDED.kept_how END",
	        11, params, NULL, error))
		return FALSE;
	params[1] = array->str;
	/* An import by Axis of a file at a path a person unlinked by hand is a new
	 * file: that decision does not hold for it. */
	if (!axis_db_conn_exec(conn, "DELETE FROM library_hand_unlink WHERE file_id = $1::bigint", 1, params, NULL, error))
		return FALSE;
	/* Every episode it holds (a double episode's file is both's). */
	if (!axis_db_conn_exec(conn, "DELETE FROM series_file_episode WHERE file_id = $1::bigint", 1, params, NULL,
		    error) ||
	    !axis_db_conn_exec(conn, "INSERT INTO series_file_episode (file_id, episode_id) SELECT $1::bigint, e.id"
		    " FROM series_episode e WHERE e.id = ANY ($2::bigint[])", 2, params, NULL, error))
		return FALSE;
	/* Placed through an absolute number: the episode's history says so, with
	 * both numbers and the day (add-anime-support, A2). */
	if (linked->unit->note != NULL && g_str_has_prefix(linked->unit->note, AXIS_TV_ABSOLUTE_NOTE)) {
		g_autofree gchar *text = g_strdup_printf("The file %s was placed on %s. %s", linked->release_name != NULL ?
			linked->release_name : "of this import", linked->unit->label != NULL ? linked->unit->label : "its episode",
			linked->unit->note);

		return axis_tv_store_event(conn, target->owner_id, target->title_id, target->label, g_array_index(ids, gint64,
			0), "changed", text, linked->user, 0, target->grab_id, error);
	}
	return TRUE;
}

static gboolean
note_event(
	gpointer                data,
	AxisDbConn             *conn,
	const AxisImportTarget *target,
	const gchar            *kind,
	const gchar            *text,
	const gchar            *user,
	GError                **error
){
	return axis_tv_store_event(conn, target->owner_id, target->title_id, target->label, 0, kind, text, user, 0,
		target->grab_id, error);
}

static gboolean
dismissed(
	gpointer                data,
	AxisDbConn             *conn,
	const AxisImportTarget *target,
	const gchar            *user,
	GError                **error
){
	g_autofree gchar *grab = target->grab_id > 0 ? axis_tv_int_text(target->grab_id) : NULL;
	const gchar *params[1];

	if (grab == NULL)
		return TRUE;
	params[0] = grab;
	return axis_db_conn_exec(conn, "UPDATE series_grab SET closed_at = now(), close_reason = 'dismissed',"
		" close_text = 'Its import was dismissed by a person; the download was left with its client.'"
		" WHERE id = $1::bigint AND closed_at IS NULL", 1, params, NULL, error);
}

/* "Delete this download" on the import's page: the grab closed as deleted
 * (its episodes are free again; those a partial import placed keep their
 * files and links), the series' history with who, the person's block when
 * ticked. */
static gboolean
download_deleted(
	gpointer                data,
	AxisDbConn             *conn,
	const AxisImportTarget *target,
	const gchar            *user,
	gboolean                block,
	GError                **error
){
	AxisTv *self = data;

	return axis_acquire_grab_deleted(self->acquire, conn, target->owner_id, target->grab_id, target->grab_release, user,
		block, error);
}

/* Every file it was to import is in the library: the grab is done with
 * (its episodes are free again for upgrades).  Partly imported, it stays
 * open: what failed is still that grab's. */
static gboolean
finished(
	gpointer                data,
	AxisDbConn             *conn,
	const AxisImportTarget *target,
	gboolean                complete,
	GError                **error
){
	const ImportData *d = target->owner_data;
	g_autoptr(AxisDbResult) holes = NULL;
	g_autofree gchar *grab = target->grab_id > 0 ? axis_tv_int_text(target->grab_id) : NULL;
	g_autofree gchar *text = NULL;
	const gchar *left;
	const gchar *params[2];

	if (grab == NULL || !complete)
		return TRUE;
	params[0] = grab;
	/* A download grabbed by absolute numbers that had no file for one of the
	 * episodes it was grabbed for (every file it had is placed: a file that
	 * could have been the missing one stops the import before this): the
	 * grab's record and the series' history say which, and no search grabs
	 * the same release again for it (load() in axis-tv-search.c reads this
	 * record by how it begins).  So does a pack taken to fill a season, for
	 * an episode it was taken to fill that got no file and is still monitored
	 * and not held (the pack had no file for it alone, or the import left
	 * that file: keep_beside()), so that the same pack is not downloaded
	 * again for nothing (season-pack-fills-holes): an anime series' range of
	 * absolute numbers that is whole seasons is such a pack too, said by
	 * season and episode.  An episode with a file a scan missed lately has a
	 * file still, and is not named. */
	if (d != NULL && (d->grab_absolute || d->fill)) {
		params[1] = d->fill ? "t" : "f";
		if (!axis_db_conn_exec(conn, "SELECT string_agg(x.label, ', ' ORDER BY x.season_number, x.number) FROM (SELECT"
		        " e.season_number, e.number, 'S' || lpad(e.season_number::text, 2, '0') || 'E' ||"
		        " lpad(e.number::text, 2, '0') AS label FROM series_grab_episode ge JOIN series_episode e"
		        " ON e.id = ge.episode_id JOIN series_grab g ON g.id = ge.grab_id WHERE ge.grab_id = $1::bigint"
		        " AND e.gone_at IS NULL AND NOT EXISTS (SELECT 1 FROM series_file_episode sfe WHERE sfe.episode_id = e.id)"
		        " AND (NOT $2::boolean OR (e.monitored AND coalesce(e.search_hold, '') = '' AND e.id IN "
		        AXIS_TV_GRAB_FILLS("g") "))) x", 2, params, &holes, error))
			return FALSE;
		left = axis_db_result_get_n_rows(holes) > 0 ? axis_db_result_get_text(holes, 0, 0) : NULL;
		if (left != NULL && left[0] != '\0') {
			g_autofree gchar *event = !d->fill ? g_strdup_printf("The download of %s was imported, and %s, which "
				"it was grabbed for, got no file from it: none of its files is named for that. No search grabs this "
				"release again for it; another release is searched for.", target->grab_release != NULL ?
				target->grab_release : "a release", left) :
				g_strdup_printf("The download of %s was imported, and %s, which it was taken to fill, got no file from "
				"it: it has no file for that alone, or the import left that file in the download and says why. No "
				"search takes this release again for it; another release is searched for.",
				target->grab_release != NULL ? target->grab_release : "a release", left);

			text = g_strdup_printf(AXIS_TV_GRAB_LEFT_HOLES " %s", left);
			if (!axis_tv_store_event(conn, target->owner_id, target->title_id, target->label, 0, "changed", event, NULL,
			        0, target->grab_id, error))
				return FALSE;
		}
	}
	params[1] = text != NULL ? text : "Imported into the library.";
	return axis_db_conn_exec(conn, "UPDATE series_grab SET closed_at = now(), close_reason = 'imported',"
		" close_text = left($2, 2000), completed_at = coalesce(completed_at, now())"
		" WHERE id = $1::bigint AND closed_at IS NULL", 2, params, NULL, error);
}

/* No file of the download can be taken: a grab a person chose by hand lets
 * go of its episodes, so they are wanted again, and the series' history
 * says why.  The import and the download stay, for a person. */
static gboolean
stuck(
	gpointer                data,
	AxisDbConn             *conn,
	const AxisImportTarget *target,
	const gchar            *code,
	const gchar            *text,
	GError                **error
){
	g_autoptr(AxisDbResult) closed = NULL;
	g_autofree gchar *grab = target->grab_id > 0 ? axis_tv_int_text(target->grab_id) : NULL;
	g_autofree gchar *why = NULL;
	g_autofree gchar *event = NULL;
	const gchar *params[2];

	(void)code;
	if (grab == NULL)
		return TRUE;
	why = g_strdup_printf("Grabbed by hand, but its import could take no file of the download: %s", text);
	params[0] = grab;
	params[1] = why;
	if (!axis_db_conn_exec(conn, "UPDATE series_grab SET closed_at = now(), close_reason = 'not_imported',"
	        " close_text = left($2, 2000) WHERE id = $1::bigint AND closed_at IS NULL AND set_aside = 'hand'"
	        " RETURNING (SELECT string_agg(x.label, ', ' ORDER BY x.season_number, x.number) FROM (SELECT"
	        " e.season_number, e.number, 'S' || lpad(e.season_number::text, 2, '0') || 'E' ||"
	        " lpad(e.number::text, 2, '0') AS label FROM series_grab_episode ge JOIN series_episode e"
	        " ON e.id = ge.episode_id WHERE ge.grab_id = $1::bigint) x)", 2, params, &closed, error))
		return FALSE;
	if (axis_db_result_get_n_rows(closed) == 0)
		return TRUE;
	event = g_strdup_printf("The grab by hand of %s is let go: its import could take no file of the download. %s %s "
		"may be searched for again; the download is left with its client.", target->grab_release != NULL ?
		target->grab_release : "a release", text, axis_db_result_get_text(closed, 0, 0) != NULL ?
		axis_db_result_get_text(closed, 0, 0) : "Its episodes");
	return axis_tv_store_event(conn, target->owner_id, target->title_id, target->label, 0, "abandoned", event, NULL, 0,
		target->grab_id, error);
}

static gboolean
list_series(
	gpointer     data,
	AxisDbConn  *conn,
	GPtrArray  **choices,
	GError     **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	guint i;

	*choices = NULL;
	if (!axis_db_conn_exec(conn, "SELECT s.id, t.title, t.year FROM series s JOIN meta_title t ON t.id = s.title_id"
	        " ORDER BY lower(t.title), t.year, s.id LIMIT 5000", 0, NULL, &rows, error))
		return FALSE;
	*choices = g_ptr_array_new_with_free_func((GDestroyNotify)axis_import_choice_free);
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		AxisImportChoice *choice = g_new0(AxisImportChoice, 1);

		choice->owner_id = row_int(rows, i, 0, 0);
		choice->label = axis_tv_series_label(axis_db_result_get_text(rows, i, 1), (gint)row_int(rows, i, 2, 0));
		g_ptr_array_add(*choices, choice);
	}
	return TRUE;
}

/* ── Duplicates (add-force-grab-and-assign, slice D) ────────────── */

/* The episodes (never one the numbering lacks) that hold more than one
 * linked video file that is present, each with its files.  A file that
 * holds two episodes is one file on each: it is listed only where another
 * file is too, and is held (never offered for removal) while it is the only
 * file of another episode. */
static gboolean
dup_list(
	gpointer     data,
	AxisDbConn  *conn,
	gint64       owner_id,
	GPtrArray   *groups,
	GError     **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *series = axis_tv_int_text(owner_id);
	AxisImportDupGroup *group = NULL;
	const gchar *params[1];
	guint i;

	params[0] = series;
	if (!axis_db_conn_exec(conn, "SELECT s.id, s.title_id, t.title, t.year, qp.format, qp.definition, e.id, "
	        EPISODE_CODE("e") ", lf.id, lf.root_id, lf.volume_id, r.rel_path, lf.rel_path, lf.inode, lf.size, sf.quality,"
	        " sf.release_name, sf.resolution, sf.kept, sf.hand_how, sf.hand_by, sf.import_id IS NOT NULL, lf.pinned_links,"
	        " lf.pinned_downloads,"
	        " (SELECT string_agg(" EPISODE_CODE("o") ", ', ' ORDER BY o.season_number, o.number)"
	        "  FROM series_file_episode x JOIN series_episode o ON o.id = x.episode_id"
	        "  WHERE x.file_id = sf.file_id AND x.episode_id <> e.id),"
	        " (SELECT string_agg(" EPISODE_CODE("o") ", ', ' ORDER BY o.season_number, o.number)"
	        "  FROM series_file_episode x JOIN series_episode o ON o.id = x.episode_id"
	        "  WHERE x.file_id = sf.file_id AND x.episode_id <> e.id AND NOT EXISTS (SELECT 1 FROM series_file_episode y"
	        "   JOIN library_file yl ON yl.id = y.file_id JOIN volume yv ON yv.id = yl.volume_id"
	        "   WHERE y.episode_id = x.episode_id AND y.file_id <> sf.file_id"
	        "   AND yl.state = 'present' AND yl.kind = 'video' AND yv.state IN ('online', 'read_only'))),"
	        " mi.status, mi.duration_ms, (mi.inode = lf.inode AND mi.file_size = lf.size),"
	        " coalesce(sf.kept_how = '" AXIS_TV_KEPT_HOW_BROUGHT "' AND sf.hand_how = 'brought', false)"
	        " FROM series_file_episode sfe JOIN series_file sf ON sf.file_id = sfe.file_id"
	        " JOIN library_file lf ON lf.id = sf.file_id JOIN library_root r ON r.id = lf.root_id"
	        " JOIN series_episode e ON e.id = sfe.episode_id JOIN series s ON s.id = sf.series_id"
	        " JOIN meta_title t ON t.id = s.title_id JOIN quality_profile qp ON qp.id = s.quality_profile_id"
	        " LEFT JOIN media_info mi ON mi.file_id = lf.id"
	        " WHERE lf.state = 'present' AND lf.kind = 'video' AND e.gone_at IS NULL AND e.series_id = s.id"
	        " AND ($1::bigint = 0 OR s.id = $1::bigint)"
	        " AND (SELECT count(*) FROM series_file_episode c JOIN library_file cl ON cl.id = c.file_id"
	        "  WHERE c.episode_id = e.id AND cl.state = 'present' AND cl.kind = 'video') > 1"
	        " ORDER BY lower(t.title), s.id, e.season_number, e.number, e.id, lf.id LIMIT 5000", 1, params, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		AxisImportDupFile *f = axis_import_dup_file_new();
		const gchar *quality = axis_db_result_get_text(rows, i, 15);
		const gchar *also = axis_db_result_get_text(rows, i, 24);
		const gchar *sole = axis_db_result_get_text(rows, i, 25);
		gint64 episode = row_int(rows, i, 6, 0);
		gboolean current = FALSE;

		if (group == NULL || group->item_id != episode) {
			g_autofree gchar *unusable = NULL;

			group = axis_import_dup_group_new();
			group->owner_id = row_int(rows, i, 0, 0);
			group->item_id = episode;
			group->title_id = row_int(rows, i, 1, 0);
			group->title_label = axis_tv_series_label(axis_db_result_get_text(rows, i, 2), (gint)row_int(rows, i, 3, 0));
			group->label = g_strdup_printf("%s %s", group->title_label, axis_db_result_get_text(rows, i, 7));
			group->href = g_strdup_printf("/series/%" G_GINT64_FORMAT, group->owner_id);
			group->profile_ok = axis_quality_stored_check((gint)row_int(rows, i, 4, 0), axis_db_result_get_text(rows, i, 5),
				&group->profile, &unusable);
			g_ptr_array_add(groups, group);
		}
		f->file->library_file_id = row_int(rows, i, 8, 0);
		f->file->root_id = row_int(rows, i, 9, 0);
		f->file->volume_id = row_int(rows, i, 10, 0);
		f->file->root_path = row_text(rows, i, 11);
		f->file->rel_path = row_text(rows, i, 12);
		f->file->inode = row_int(rows, i, 13, 0);
		f->file->size = row_int(rows, i, 14, 0);
		if (quality == NULL || !axis_quality_from_name(quality, &f->file->quality))
			f->file->quality = AXIS_QUALITY_UNKNOWN;
		f->file->release_name = row_text(rows, i, 16);
		f->file->resolution = AXIS_RELEASE_RESOLUTION_NONE;
		if (f->file->quality == AXIS_QUALITY_UNKNOWN && axis_db_result_get_text(rows, i, 17) != NULL) {
			AxisReleaseResolution r;

			for (r = AXIS_RELEASE_RESOLUTION_480P; r <= AXIS_RELEASE_RESOLUTION_2160P; r++) {
				if (g_strcmp0(axis_release_resolution_name(r), axis_db_result_get_text(rows, i, 17)) == 0)
					f->file->resolution = r;
			}
		}
		axis_db_result_get_boolean(rows, i, 18, &f->file->kept);
		{
			gboolean brought = FALSE;

			axis_db_result_get_boolean(rows, i, 29, &brought);
			f->file->kept_from = f->file->kept && brought ? "Sonarr" : NULL;
		}
		f->hand_how = row_text(rows, i, 19);
		f->hand_by = row_text(rows, i, 20);
		axis_db_result_get_boolean(rows, i, 21, &f->by_import);
		axis_db_result_get_boolean(rows, i, 22, &f->pinned_links);
		axis_db_result_get_boolean(rows, i, 23, &f->pinned_downloads);
		axis_db_result_get_boolean(rows, i, 28, &current);
		axis_import_dup_file_set_probe(f, axis_db_result_get_text(rows, i, 26), row_int(rows, i, 27, 0),
			!axis_db_result_is_null(rows, i, 28) && current);
		if (also != NULL)
			f->also = g_strdup_printf("It also holds %s: removing it takes it from there too.", also);
		if (sole != NULL)
			f->held = g_strdup_printf("it is the only file of %s that is on a disk Axis can read now", sole);
		g_ptr_array_add(group->files, f);
	}
	return TRUE;
}

/* The series is locked while an episode's duplicates are judged and removed.
 * Refused while a grab is open for an episode that one of the episode's
 * files holds (its import may replace these very files).  With @remove: the
 * links of the named files and of the files that would stay are locked, a
 * named file that is no longer the episode's refuses the request, and every
 * episode a named file holds is appended to @others with the present video
 * files that would still be linked to it, read under that lock.
 * Whether one of those is a file that can stay (seen on its disk, readable)
 * is the layer's to say, not the index's: library_file.state is what the
 * last scan saw, which may be long ago. */
static gboolean
dup_guard(
	gpointer       data,
	AxisDbConn    *conn,
	gint64         owner_id,
	gint64         item_id,
	const GArray  *remove,
	GPtrArray     *others,
	gchar        **refusal,
	GError       **error
){
	g_autoptr(AxisDbResult) grabs = NULL;
	g_autoptr(AxisDbResult) left = NULL;
	g_autoptr(AxisDbResult) gone = NULL;
	g_autoptr(GString) array = g_string_new("{");
	g_autofree gchar *episode = axis_tv_int_text(item_id);
	g_autofree gchar *series = axis_tv_int_text(owner_id);
	AxisImportDupGroup *other = NULL;
	const gchar *params[1];
	const gchar *more[3];
	gboolean found = FALSE;
	gint64 last = 0;
	guint i;

	*refusal = NULL;
	if (!axis_tv_store_lock(conn, owner_id, &found, error))
		return FALSE;
	params[0] = episode;
	if (!axis_db_conn_exec(conn, "SELECT " EPISODE_CODE("e") ", g.release_name FROM series_grab_episode ge"
	        " JOIN series_grab g ON g.id = ge.grab_id JOIN series_episode e ON e.id = ge.episode_id"
	        " WHERE g.closed_at IS NULL AND (ge.episode_id = $1::bigint OR ge.episode_id IN (SELECT x.episode_id"
	        "  FROM series_file_episode x WHERE x.file_id IN (SELECT file_id FROM series_file_episode"
	        "  WHERE episode_id = $1::bigint))) ORDER BY e.season_number, e.number LIMIT 1", 1, params, &grabs, error))
		return FALSE;
	if (axis_db_result_get_n_rows(grabs) > 0) {
		*refusal = g_strdup_printf("A download for %s is on the way (%s), and its import may replace these very files. "
			"Wait for it, or remove that download on the Downloads page, then look again.",
			axis_db_result_get_text(grabs, 0, 0), axis_db_result_get_text(grabs, 0, 1) != NULL ?
			axis_db_result_get_text(grabs, 0, 1) : "a release");
		return TRUE;
	}
	if (remove == NULL || remove->len == 0 || others == NULL)
		return TRUE;
	for (i = 0; i < remove->len; i++)
		g_string_append_printf(array, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "", g_array_index(remove, gint64, i));
	g_string_append_c(array, '}');
	params[0] = array->str;
	/* First the links of the named files, and of every file of an episode
	 * one of them holds, are locked (in one order, so that two removals wait
	 * for each other and never on each other): none of them is linked
	 * elsewhere, or unlinked, between the look below and the removal.  (The
	 * retirement deletes the named files' links on this connection.) */
	if (!axis_db_conn_exec(conn, "SELECT 1 FROM series_file WHERE file_id = ANY ($1::bigint[])"
	        " OR file_id IN (SELECT y.file_id FROM series_file_episode y WHERE y.episode_id IN (SELECT x.episode_id"
	        "  FROM series_file_episode x WHERE x.file_id = ANY ($1::bigint[]))) ORDER BY file_id FOR UPDATE", 1, params,
	        NULL, error) ||
	    !axis_db_conn_exec(conn, "SELECT 1 FROM series_file_episode WHERE file_id = ANY ($1::bigint[])"
	        " OR episode_id IN (SELECT x.episode_id FROM series_file_episode x WHERE x.file_id = ANY ($1::bigint[]))"
	        " ORDER BY file_id, episode_id FOR UPDATE", 1, params, NULL, error))
		return FALSE;
	/* A named file that is no longer a file of this episode of this series,
	 * read under the lock, may be another title's or another episode's only
	 * file by now: nothing is removed. */
	more[0] = array->str;
	more[1] = series;
	more[2] = episode;
	if (!axis_db_conn_exec(conn, "SELECT u.id FROM unnest($1::bigint[]) u(id) WHERE NOT EXISTS (SELECT 1"
	        " FROM series_file sf JOIN series_file_episode x ON x.file_id = sf.file_id WHERE sf.file_id = u.id"
	        " AND sf.series_id = $2::bigint AND x.episode_id = $3::bigint) LIMIT 1", 3, more, &gone, error))
		return FALSE;
	if (axis_db_result_get_n_rows(gone) > 0) {
		*refusal = g_strdup("A ticked file is no longer linked to this episode: its link changed while the request "
			"was checked, and it may be another episode's or another series' file now. Nothing was removed: look "
			"again.");
		return TRUE;
	}
	/* Then every episode a named file holds (the group's own among them),
	 * each with the files that would still be linked to it (a row without a
	 * file: it would have none). */
	if (!axis_db_conn_exec(conn, "SELECT o.id, " EPISODE_CODE("o") ", k.id, k.root_id, k.volume_id, k.root_path,"
	        " k.rel_path, k.inode, k.size, k.status, k.duration_ms, k.current"
	        " FROM (SELECT DISTINCT x.episode_id FROM series_file_episode x WHERE x.file_id = ANY ($1::bigint[])) h"
	        " JOIN series_episode o ON o.id = h.episode_id"
	        " LEFT JOIN LATERAL (SELECT yl.id, yl.root_id, yl.volume_id, r.rel_path AS root_path, yl.rel_path, yl.inode,"
	        "  yl.size, mi.status, mi.duration_ms, (mi.inode = yl.inode AND mi.file_size = yl.size) AS current"
	        "  FROM series_file_episode y JOIN library_file yl ON yl.id = y.file_id"
	        "  JOIN library_root r ON r.id = yl.root_id LEFT JOIN media_info mi ON mi.file_id = yl.id"
	        "  WHERE y.episode_id = o.id AND NOT (y.file_id = ANY ($1::bigint[])) AND yl.state = 'present'"
	        "  AND yl.kind = 'video') k ON true"
	        " ORDER BY o.season_number, o.number, o.id, k.id LIMIT 5000", 1, params, &left, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(left); i++) {
		gint64 id = row_int(left, i, 0, 0);
		gboolean current = FALSE;
		AxisImportDupFile *f;

		if (other == NULL || id != last) {
			other = axis_import_dup_group_new();
			other->owner_id = owner_id;
			other->item_id = id;
			other->label = row_text(left, i, 1);
			g_ptr_array_add(others, other);
			last = id;
		}
		if (axis_db_result_is_null(left, i, 2))
			continue;
		f = axis_import_dup_file_new();
		f->file->library_file_id = row_int(left, i, 2, 0);
		f->file->root_id = row_int(left, i, 3, 0);
		f->file->volume_id = row_int(left, i, 4, 0);
		f->file->root_path = row_text(left, i, 5);
		f->file->rel_path = row_text(left, i, 6);
		f->file->inode = row_int(left, i, 7, 0);
		f->file->size = row_int(left, i, 8, 0);
		axis_db_result_get_boolean(left, i, 11, &current);
		axis_import_dup_file_set_probe(f, axis_db_result_get_text(left, i, 9), row_int(left, i, 10, 0),
			!axis_db_result_is_null(left, i, 11) && current);
		g_ptr_array_add(other->files, f);
	}
	return TRUE;
}

/* (by-hand) How @file_id is linked to the series @owner_id, if it is, with
 * the episodes it holds in the order of the data. */
static gboolean
file_link(
	gpointer             data,
	AxisDbConn          *conn,
	gint64               owner_id,
	gint64               file_id,
	AxisImportFileLink **link_out,
	GError             **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(AxisDbResult) episodes = NULL;
	g_autofree gchar *series = axis_tv_int_text(owner_id);
	g_autofree gchar *file = axis_tv_int_text(file_id);
	const gchar *quality;
	AxisImportFileLink *link;
	const gchar *params[2];
	guint i;

	*link_out = NULL;
	params[0] = series;
	params[1] = file;
	if (!axis_db_conn_exec(conn, "SELECT quality, release_name, hand_how, hand_by, kept, hand_at::text,"
	        " kept_how FROM series_file"
	        " WHERE series_id = $1::bigint AND file_id = $2::bigint", 2, params, &row, error) ||
	    !axis_db_conn_exec(conn, "SELECT e.id FROM series_file_episode x JOIN series_episode e ON e.id = x.episode_id"
	        " WHERE x.file_id = $2::bigint AND e.series_id = $1::bigint AND e.gone_at IS NULL"
	        " ORDER BY e.season_number, e.number, e.id LIMIT 64", 2, params, &episodes, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0)
		return TRUE;
	link = axis_import_file_link_new();
	quality = axis_db_result_get_text(row, 0, 0);
	if (quality == NULL || !axis_quality_from_name(quality, &link->quality))
		link->quality = AXIS_QUALITY_UNKNOWN;
	link->release_name = row_text(row, 0, 1);
	link->hand_how = row_text(row, 0, 2);
	link->hand_by = row_text(row, 0, 3);
	axis_db_result_get_boolean(row, 0, 4, &link->kept);
	link->hand_at = row_text(row, 0, 5);
	link->kept_how = row_text(row, 0, 6);
	for (i = 0; i < axis_db_result_get_n_rows(episodes); i++) {
		gint64 id = row_int(episodes, i, 0, 0);

		g_array_append_val(link->items, id);
	}
	*link_out = link;
	return TRUE;
}

/* ── A file's page (file-delete-and-replace) ────────────────────── */

/* The series and the episodes the library file @file_id holds, and whether a
 * person's Search now can be asked for them now: the series still has one
 * of them, and no grab of any of them is under way.  @item_id: an episode
 * it is linked to, for dup_guard(); -1 when it is linked to none. */
static gboolean
file_title(
	gpointer              data,
	AxisDbConn           *conn,
	gint64                file_id,
	AxisImportFileTitle  *title,
	GError              **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(AxisDbResult) grabs = NULL;
	g_autoptr(GString) codes = g_string_new(NULL);
	g_autoptr(GString) array = g_string_new("{");
	g_autoptr(GArray) numbers = g_array_new(FALSE, FALSE, sizeof(gint));
	g_autofree gchar *file = axis_tv_int_text(file_id);
	g_autofree gchar *run = NULL;
	const gchar *params[1];
	gint64 season = -1;
	gboolean one_season = TRUE;
	guint i;

	params[0] = file;
	if (!axis_db_conn_exec(conn, "SELECT s.id, s.title_id, t.title, t.year, e.id, e.season_number, e.number,"
	        " e.gone_at IS NOT NULL FROM series_file sf JOIN series s ON s.id = sf.series_id"
	        " JOIN meta_title t ON t.id = s.title_id LEFT JOIN series_file_episode x ON x.file_id = sf.file_id"
	        " LEFT JOIN series_episode e ON e.id = x.episode_id AND e.series_id = s.id"
	        " WHERE sf.file_id = $1::bigint ORDER BY e.season_number, e.number, e.id LIMIT 64", 1, params, &rows, error))
		return FALSE;
	if (axis_db_result_get_n_rows(rows) == 0)
		return TRUE;
	title->owner_id = row_int(rows, 0, 0, 0);
	title->item_id = -1;
	title->title_id = row_int(rows, 0, 1, 0);
	title->title_label = axis_tv_series_label(axis_db_result_get_text(rows, 0, 2), (gint)row_int(rows, 0, 3, 0));
	title->href = g_strdup_printf("/series/%" G_GINT64_FORMAT, title->owner_id);
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		gint64 episode = row_int(rows, i, 4, 0);
		gint64 number = row_int(rows, i, 6, 0);
		gint shown = (gint)number;
		gboolean gone = FALSE;
		g_autofree gchar *code = NULL;

		if (episode <= 0)
			continue;
		if (title->item_id < 0)
			title->item_id = episode;
		axis_db_result_get_boolean(rows, i, 7, &gone);
		if (gone)
			continue;
		g_array_append_val(title->items, episode);
		g_string_append_printf(array, "%s%" G_GINT64_FORMAT, title->items->len > 1 ? "," : "", episode);
		code = axis_tv_episode_label((gint)row_int(rows, i, 5, 0), shown);
		g_string_append_printf(codes, "%s%s", codes->len > 0 ? ", " : "", code);
		if (season < 0)
			season = row_int(rows, i, 5, 0);
		else if (season != row_int(rows, i, 5, 0))
			one_season = FALSE;
		g_array_append_val(numbers, shown);
	}
	g_string_append_c(array, '}');
	if (title->items->len == 0) {
		title->label = g_strdup(title->title_label);
		title->search_why = g_strdup("The episodes it held are no longer in the series' data, so there is nothing to "
			"search for.");
		return TRUE;
	}
	run = one_season ? axis_tv_episode_label_of((gint)season, (const gint *)numbers->data, numbers->len) : NULL;
	title->label = g_strdup_printf("%s %s", title->title_label, run != NULL && run[0] != '\0' ? run : codes->str);
	params[0] = array->str;
	if (!axis_db_conn_exec(conn, "SELECT " EPISODE_CODE("e") " FROM series_grab_episode ge"
	        " JOIN series_grab g ON g.id = ge.grab_id JOIN series_episode e ON e.id = ge.episode_id"
	        " WHERE g.closed_at IS NULL AND ge.episode_id = ANY ($1::bigint[]) ORDER BY e.season_number, e.number LIMIT 1",
	        1, params, &grabs, error))
		return FALSE;
	if (axis_db_result_get_n_rows(grabs) > 0)
		title->search_why = g_strdup_printf("A download for %s is on the way, so no search is asked for it now.",
			axis_db_result_get_text(grabs, 0, 0));
	return TRUE;
}

/* A person's Search now for each episode the file held, as the series' page
 * asks it for one episode (ACT_SEARCH in axis-tv-web.c, scope episode). */
static gboolean
search_now(
	gpointer       data,
	gint64         owner_id,
	const GArray  *items,
	const gchar   *user,
	gchar        **said,
	GError       **error
){
	g_autoptr(GError) first = NULL;
	guint queued = 0;
	guint recent = 0;
	guint failed = 0;
	guint i;

	*said = NULL;
	for (i = 0; items != NULL && i < items->len; i++) {
		g_autoptr(GError) local = NULL;
		AxisTvAsked asked = AXIS_TV_ASKED_NOTHING;
		guint n = 0;

		if (!axis_tv_ask_search(data, owner_id, AXIS_TV_SCOPE_EPISODE, g_array_index(items, gint64, i), FALSE, user,
		        &asked, &n, &local)) {
			failed++;
			if (first == NULL)
				first = g_steal_pointer(&local);
			continue;
		}
		if (asked == AXIS_TV_ASKED_QUEUED)
			queued++;
		else if (asked == AXIS_TV_ASKED_RECENT)
			recent++;
	}
	if (failed > 0) {
		/* An error, so that the caller shows it as a problem: how many went. */
		g_set_error(error, AXIS_TV_ERROR, AXIS_TV_ERROR_FAILED, "%u of the %u episodes it held were queued for a "
			"search and %u could not be: %s", queued, items->len, failed, first->message);
		return FALSE;
	}
	if (items == NULL || items->len == 0)
		*said = g_strdup("No search was asked: it held no episode the series still has.");
	else if (queued == items->len)
		*said = g_strdup(items->len == 1 ? "A search for the episode is queued: the series' page shows what it found "
			"once it has run." : "A search is queued for each episode it held: the series' page shows what each "
			"found once it has run.");
	else if (queued > 0)
		*said = g_strdup_printf("A search is queued for %u of the %u episodes it held; for the others a search was "
			"queued or running already, or ran a moment ago.", queued, items->len);
	else if (recent > 0)
		*said = g_strdup("No new search was queued: it was searched for a moment ago. You can ask again on the series' "
			"page in a minute.");
	else
		*said = g_strdup("No new search was queued: a search of it was queued or running already.");
	return TRUE;
}

/* ── The series' own folder on disk (series-existing-folder) ────── */

/* At most this many of the series' files are read for it (the first by
 * their id, so that the same files give the same choice). */
#define FOLDER_FILES_MAX 20000

/* One top-level folder of a library folder that holds files of the series. */
typedef struct
{
	gint64       root_id;
	gchar       *top;	/* stored form of its name */
	guint        files;
	gint64       newest_sec;
	gint64       newest_nsec;
	gboolean     shared;
	gboolean     axis_form;
	/* Why its name cannot be used (axis_import_folder_name_problem()), or
	 * %NULL; and the identifier of another title its name carries
	 * ("TVDB 350001"), or %NULL. */
	const gchar *problem;
	gchar       *foreign;
	/* season (GINT_TO_POINTER(season + 1)) -> GHashTable of the stored name
	 * of a folder directly in it -> count (GUINT_TO_POINTER). */
	GHashTable  *seasons;
} FolderGroup;

static void
folder_group_free(FolderGroup *g)
{
	g_free(g->top);
	g_free(g->foreign);
	g_clear_pointer(&g->seasons, g_hash_table_unref);
	g_free(g);
}

static void
count_season(
	FolderGroup *g,
	gint         season,
	const gchar *sub
){
	GHashTable *subs;
	gpointer key = GINT_TO_POINTER(season + 1);

	if (g->seasons == NULL)
		g->seasons = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, (GDestroyNotify)g_hash_table_unref);
	subs = g_hash_table_lookup(g->seasons, key);
	if (subs == NULL) {
		subs = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
		g_hash_table_insert(g->seasons, key, subs);
	}
	g_hash_table_insert(subs, g_strdup(sub), GUINT_TO_POINTER(GPOINTER_TO_UINT(g_hash_table_lookup(subs, sub)) + 1));
}

/* The identifier of another title than @target that the folder's name
 * @bytes carries, as shown ("TVDB 350001"), or %NULL: one of a scheme the
 * series has an identifier of, with another value.  A name that carries two
 * of one scheme says nothing of it (axis_identify_name_ids()). */
static gchar *
foreign_id(
	const AxisImportTarget *target,
	const gchar            *bytes
){
	AxisIdentifyIds ids;
	g_autofree gchar *rest = axis_identify_name_ids(bytes, -1, &ids);

	if (ids.tvdb[0] != '\0' && target->tvdb_id != NULL && target->tvdb_id[0] != '\0' &&
	    strcmp(ids.tvdb, target->tvdb_id) != 0)
		return g_strdup_printf("TVDB %s", ids.tvdb);
	if (ids.tmdb[0] != '\0' && target->tmdb_id != NULL && target->tmdb_id[0] != '\0' &&
	    strcmp(ids.tmdb, target->tmdb_id) != 0)
		return g_strdup_printf("TMDB %s", ids.tmdb);
	if (ids.imdb[0] != '\0' && target->imdb_id != NULL && target->imdb_id[0] != '\0' &&
	    g_ascii_strcasecmp(ids.imdb, target->imdb_id) != 0)
		return g_strdup_printf("IMDb %s", ids.imdb);
	return NULL;
}

/* Whether @a is to be chosen before @b: the most files; on a tie the one
 * not in Axis's own form when exactly one of the tied is not (@one_not:
 * that one, or NULL); then the newest file; then the lowest library folder;
 * then the name, byte-wise.  A total order: no two groups have the same
 * library folder and name. */
static gboolean
folder_before(
	const FolderGroup *a,
	const FolderGroup *b,
	const FolderGroup *one_not
){
	if (a->files != b->files)
		return a->files > b->files;
	if (one_not != NULL && (a == one_not || b == one_not))
		return a == one_not;
	if (a->newest_sec != b->newest_sec)
		return a->newest_sec > b->newest_sec;
	if (a->newest_nsec != b->newest_nsec)
		return a->newest_nsec > b->newest_nsec;
	if (a->root_id != b->root_id)
		return a->root_id < b->root_id;
	return strcmp(a->top, b->top) < 0;
}

static gint
folder_order(
	gconstpointer a,
	gconstpointer b,
	gpointer      one_not
){
	const FolderGroup *x = *(const FolderGroup *const *)a;
	const FolderGroup *y = *(const FolderGroup *const *)b;

	if (x == y)
		return 0;
	return folder_before(x, y, one_not) ? -1 : 1;
}

/* The folder of season @season in @g: the one Axis reads as that season
 * that holds most of its files; on a tie Axis's own "Season NN", else the
 * first name byte-wise; %NULL for none. */
static gchar *
season_folder_of(
	const FolderGroup *g,
	gint               season
){
	GHashTable *subs = g->seasons != NULL ? g_hash_table_lookup(g->seasons, GINT_TO_POINTER(season + 1)) : NULL;
	g_autofree gchar *own = g_strdup_printf("Season %02d", season);
	GHashTableIter iter;
	gpointer key;
	gpointer value;
	const gchar *best = NULL;
	guint best_n = 0;

	if (subs == NULL)
		return NULL;
	g_hash_table_iter_init(&iter, subs);
	while (g_hash_table_iter_next(&iter, &key, &value)) {
		const gchar *stored = key;
		g_autofree gchar *bytes = NULL;
		guint n = GPOINTER_TO_UINT(value);

		if (stored[0] == '\0' || axis_import_folder_name_problem(stored, &bytes) != NULL ||
		    axis_identify_season_folder(bytes) != season)
			continue;
		if (best == NULL || n > best_n) {
			best = stored;
			best_n = n;
		} else if (n == best_n && strcmp(best, own) != 0 && (strcmp(stored, own) == 0 || strcmp(stored, best) < 0)) {
			best = stored;
		}
	}
	return g_strdup(best);
}

/* @g's season folders, into @target. */
static void
give_seasons(
	AxisImportTarget  *target,
	const FolderGroup *g
){
	GHashTableIter iter;
	gpointer key;

	if (g == NULL || g->seasons == NULL)
		return;
	target->folder_seasons = g_ptr_array_new_with_free_func((GDestroyNotify)axis_import_season_folder_free);
	g_hash_table_iter_init(&iter, g->seasons);
	while (g_hash_table_iter_next(&iter, &key, NULL)) {
		gint season = GPOINTER_TO_INT(key) - 1;
		gchar *stored = season_folder_of(g, season);

		if (stored != NULL) {
			AxisImportSeasonFolder *folder = g_new0(AxisImportSeasonFolder, 1);

			folder->season = season;
			folder->stored = stored;
			g_ptr_array_add(target->folder_seasons, folder);
		}
	}
}

static gboolean
own_folder(
	gpointer           data,
	AxisDbConn        *conn,
	AxisImportTarget  *target,
	GError           **error
){
	g_autoptr(AxisDbResult) files = NULL;
	g_autoptr(AxisDbResult) shared = NULL;
	g_autoptr(GPtrArray) groups = g_ptr_array_new_with_free_func((GDestroyNotify)folder_group_free);
	g_autoptr(GPtrArray) order = NULL;
	g_autoptr(GHashTable) by_place = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	g_autoptr(GString) roots = g_string_new("{");
	g_autoptr(GString) tops = g_string_new("{");
	g_autofree gchar *series = axis_tv_int_text(target->owner_id);
	g_autofree gchar *title = axis_tv_int_text(target->title_id);
	g_autofree gchar *name_tmdb = NULL;
	g_autofree gchar *name_jellyfin = NULL;
	g_autofree gchar *name_plain = NULL;
	const gchar *axis_names[3];
	const FolderGroup *chosen = NULL;
	const FolderGroup *one_not = NULL;
	const FolderGroup *biggest = NULL;
	const gchar *params[4];
	gboolean pinned = target->folder != NULL && target->folder_root_id > 0;
	guint n_rows;
	guint loose = 0;
	guint total = 0;
	guint not_axis = 0;
	guint best_files = 0;
	guint i;

	(void)data;
	params[0] = series;
	/* Every present video of the series in a library folder for TV, with the
	 * seasons of the episodes it holds: one more than are counted, to know
	 * that there are more. */
	if (!axis_db_conn_exec(conn, "SELECT lf.root_id, lf.rel_path, lf.mtime_sec, lf.mtime_nsec,"
	        " (SELECT string_agg(DISTINCT ep.season_number::text, ',') FROM series_file_episode sfe"
	        "  JOIN series_episode ep ON ep.id = sfe.episode_id WHERE sfe.file_id = lf.id)"
	        " FROM series_file sf JOIN library_file lf ON lf.id = sf.file_id"
	        " JOIN library_root r ON r.id = lf.root_id AND r.media_type = 'tv'"
	        " WHERE sf.series_id = $1::bigint AND lf.state = 'present' AND lf.kind = 'video'"
	        " ORDER BY lf.id LIMIT " G_STRINGIFY(FOLDER_FILES_MAX) " + 1", 1, params, &files, error))
		return FALSE;
	n_rows = axis_db_result_get_n_rows(files);
	if (n_rows > FOLDER_FILES_MAX) {
		target->folder_capped = TRUE;
		n_rows = FOLDER_FILES_MAX;
	}
	for (i = 0; i < n_rows; i++) {
		const gchar *rel = axis_db_result_get_text(files, i, 1);
		const gchar *slash = rel != NULL ? strchr(rel, '/') : NULL;
		const gchar *seasons = axis_db_result_get_text(files, i, 4);
		gint64 root_id = row_int(files, i, 0, 0);
		gint64 sec = row_int(files, i, 2, 0);
		gint64 nsec = row_int(files, i, 3, 0);
		g_autofree gchar *top = NULL;
		g_autofree gchar *key = NULL;
		g_autofree gchar *sub = NULL;
		FolderGroup *g;

		if (rel == NULL)
			continue;
		total++;
		/* Directly in the library folder: no folder of its own. */
		if (slash == NULL || slash == rel) {
			loose++;
			continue;
		}
		top = g_strndup(rel, (gsize)(slash - rel));
		key = g_strdup_printf("%" G_GINT64_FORMAT "/%s", root_id, top);
		g = g_hash_table_lookup(by_place, key);
		if (g == NULL) {
			g = g_new0(FolderGroup, 1);
			g->root_id = root_id;
			g->top = g_strdup(top);
			g->newest_sec = G_MININT64;
			g_ptr_array_add(groups, g);
			g_hash_table_insert(by_place, g_steal_pointer(&key), g);
		}
		g->files++;
		if (sec > g->newest_sec || (sec == g->newest_sec && nsec > g->newest_nsec)) {
			g->newest_sec = sec;
			g->newest_nsec = nsec;
		}
		/* The folder directly in it the file is in ("" for none). */
		{
			const gchar *rest = slash + 1;
			const gchar *next = strchr(rest, '/');

			sub = next != NULL ? g_strndup(rest, (gsize)(next - rest)) : g_strdup("");
		}
		/* (Every season the file holds: a file of more than one season counts
		 * for each.) */
		if (seasons != NULL) {
			g_auto(GStrv) each = g_strsplit(seasons, ",", 0);
			guint k;

			for (k = 0; each[k] != NULL; k++) {
				gint64 season = -1;

				if (g_ascii_string_to_signed(each[k], 10, 0, 10000, &season, NULL))
					count_season(g, (gint)season, sub);
			}
		}
	}
	/* The folder an earlier run of the import used: kept, with its seasons
	 * and the counts (no choice is made). */
	if (pinned) {
		g_autofree gchar *key = g_strdup_printf("%" G_GINT64_FORMAT "/%s", target->folder_root_id, target->folder);
		const FolderGroup *g = g_hash_table_lookup(by_place, key);

		target->folder_files = g != NULL ? g->files : 0;
		target->folder_others = total - target->folder_files;
		target->folder_places = groups->len - (g != NULL ? 1 : 0) + (loose > 0 ? 1 : 0);
		give_seasons(target, g);
		return TRUE;
	}
	if (groups->len > 0) {
		for (i = 0; i < groups->len; i++) {
			const FolderGroup *g = g_ptr_array_index(groups, i);
			g_autoptr(GString) quoted = g_string_new(NULL);
			const gchar *p;

			/* An array literal of text: each name quoted, '"' and '\' escaped. */
			for (p = g->top; *p != '\0'; p++) {
				if (*p == '"' || *p == '\\')
					g_string_append_c(quoted, '\\');
				g_string_append_c(quoted, *p);
			}
			g_string_append_printf(roots, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "", g->root_id);
			g_string_append_printf(tops, "%s\"%s\"", i > 0 ? "," : "", quoted->str);
		}
		g_string_append_c(roots, '}');
		g_string_append_c(tops, '}');
		params[1] = roots->str;
		params[2] = tops->str;
		params[3] = title;
		/* A folder shared with another title: a present file under it is
		 * another series' or a movie's, or identification linked a folder or a
		 * file under it (or it) to another title. */
		if (!axis_db_conn_exec(conn, "SELECT g.ord FROM unnest($2::bigint[], $3::text[]) WITH ORDINALITY AS g(root_id, top, ord)"
		        " WHERE EXISTS (SELECT 1 FROM library_file o LEFT JOIN series_file osf ON osf.file_id = o.id"
		        "   LEFT JOIN movie_file omf ON omf.file_id = o.id"
		        "   WHERE o.root_id = g.root_id AND o.state = 'present' AND starts_with(o.rel_path, g.top || '/')"
		        "   AND left(o.rel_path, 600) COLLATE \"C\" >= left(g.top || '/', 600)"
		        "   AND (length(g.top) >= 599 OR left(o.rel_path, 600) COLLATE \"C\" < g.top || '0')"
		        "   AND ((osf.series_id IS NOT NULL AND osf.series_id <> $1::bigint) OR omf.movie_id IS NOT NULL))"
		        " OR EXISTS (SELECT 1 FROM library_identity li WHERE li.root_id = g.root_id AND li.state = 'linked'"
		        "   AND li.title_id IS NOT NULL AND li.title_id <> $4::bigint"
		        "   AND (li.rel_path = g.top OR starts_with(li.rel_path, g.top || '/')))", 4, params, &shared, error))
			return FALSE;
		for (i = 0; i < axis_db_result_get_n_rows(shared); i++) {
			gint64 ord = row_int(shared, i, 0, 0);

			if (ord >= 1 && ord <= (gint64)groups->len)
				((FolderGroup *)g_ptr_array_index(groups, (guint)(ord - 1)))->shared = TRUE;
		}
	}
	/* Axis's own form: the name Axis gives the series' folder under any of
	 * its layouts. */
	name_tmdb = axis_import_series_folder_name(target, AXIS_IMPORT_LAYOUT_TMDB);
	name_jellyfin = axis_import_series_folder_name(target, AXIS_IMPORT_LAYOUT_JELLYFIN);
	name_plain = axis_import_series_folder_name(target, AXIS_IMPORT_LAYOUT_PLAIN);
	axis_names[0] = name_tmdb;
	axis_names[1] = name_jellyfin;
	axis_names[2] = name_plain;
	order = g_ptr_array_new();
	for (i = 0; i < groups->len; i++) {
		FolderGroup *g = g_ptr_array_index(groups, i);
		g_autofree gchar *bytes = NULL;
		guint k;

		if (biggest == NULL || folder_before(g, biggest, NULL))
			biggest = g;
		g->problem = axis_import_folder_name_problem(g->top, &bytes);
		if (bytes != NULL) {
			for (k = 0; k < G_N_ELEMENTS(axis_names); k++) {
				if (axis_names[k] != NULL && strcmp(axis_names[k], bytes) == 0)
					g->axis_form = TRUE;
			}
			/* A folder named for another show is that show's. */
			g->foreign = foreign_id(target, bytes);
		}
		if (g->shared || g->foreign != NULL)
			continue;
		g_ptr_array_add(order, g);
		best_files = MAX(best_files, g->files);
	}
	/* The tie on the most files: the one not in Axis's own form, when exactly
	 * one of the tied is not. */
	for (i = 0; i < order->len; i++) {
		const FolderGroup *g = g_ptr_array_index(order, i);

		if (g->files == best_files && !g->axis_form) {
			not_axis++;
			one_not = g;
		}
	}
	if (not_axis != 1)
		one_not = NULL;
	/* The first by the rule whose name Axis can write exactly. */
	g_ptr_array_sort_with_data(order, folder_order, (gpointer)one_not);
	for (i = 0; i < order->len && chosen == NULL; i++) {
		const FolderGroup *g = g_ptr_array_index(order, i);

		if (g->problem == NULL)
			chosen = g;
	}
	if (chosen == NULL) {
		/* Files, but no folder of theirs that can be used: Axis's own name, and
		 * why, of the folder that holds the most of them. */
		const FolderGroup *g = order->len > 0 ? g_ptr_array_index(order, 0) : biggest;

		if (g != NULL) {
			g_autofree gchar *shown = axis_library_name_display(g->top);

			if (g->shared) {
				target->folder_refused = g_strdup_printf("the folder its other episode files are in, %s, also holds files "
					"of another title, so Axis does not put this series' files there", shown);
				target->folder_shared_root_id = g->root_id;
				target->folder_shared = g_strdup(g->top);
			} else if (g->foreign != NULL) {
				target->folder_refused = g_strdup_printf("the folder its other episode files are in, %s, has the "
					"identifier of another title in its name (%s), so Axis does not put this series' files there", shown,
					g->foreign);
			} else {
				g_autofree gchar *exact = axis_library_name_exact(g->top);

				target->folder_refused = g_strdup_printf("the name of the folder its other episode files are in, %s, %s, "
					"and Axis uses a folder's name only when it can write it exactly", exact, g->problem);
			}
		} else if (loose > 0) {
			target->folder_refused = g_strdup("its other episode files lie directly in the library folder, in no folder "
				"of their own");
		}
		return TRUE;
	}
	target->folder_root_id = chosen->root_id;
	target->folder = g_strdup(chosen->top);
	target->folder_files = chosen->files;
	target->folder_others = total - chosen->files;
	target->folder_places = groups->len - 1 + (loose > 0 ? 1 : 0);
	give_seasons(target, chosen);
	return TRUE;
}

/* Whether the grab's release is on the series's blocklist (the import's page). */
static gboolean
block_state(
	gpointer                data,
	AxisDbConn             *conn,
	const AxisImportTarget *target,
	AxisImportBlockState   *state,
	GError                **error
){
	AxisTv *self = data;
	AxisAcquireBlockState got;

	if (self->acquire == NULL)
		return TRUE;
	if (!axis_acquire_grab_block_state(self->acquire, conn, target->owner_id, target->grab_id, &got, error))
		return FALSE;
	state->blocked = got.blocked;
	state->reason = g_steal_pointer(&got.reason);
	state->by = g_steal_pointer(&got.by);
	state->since_us = got.since_us;
	axis_acquire_block_state_clear(&got);
	return TRUE;
}

static const AxisImportOwnerInfo owner_info = {
	AXIS_TV_MODULE_ID,
	"series",
	resolve,
	NULL,
	link_file,
	note_event,
	dismissed,
	list_series,
	match,
	finished,
	stuck,
	assign_read,
	assigned,
	assign_lock,
	assign_claimed,
	dup_list,
	dup_guard,
	download_deleted,
	file_link,
	file_title,
	search_now,
	own_folder,
	NULL,	/* book_judge: not books */
	block_state,
	NULL,	/* album_decide: the Music module's */
	NULL	/* album_tag: the Music module's */
};

void
axis_tv_set_import(
	AxisTv     *self,
	AxisImport *import
){
	g_return_if_fail(self != NULL);

	self->import = import;
	if (import != NULL)
		axis_import_add_owner(import, &owner_info, self);
}

gboolean
axis_tv_request_imports(
	AxisTv                   *self,
	AxisAcquireFollowReport  *report,
	GError                  **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	AxisDbConn *conn;
	gboolean ok;
	guint i;

	if (self->import == NULL)
		return TRUE;
	if (!axis_db_pool_exec(self->pool, "SELECT g.download_id FROM series_grab g JOIN download d ON d.id = g.download_id"
	        " WHERE g.closed_at IS NULL AND g.completed_at IS NOT NULL AND d.state = 'completed' ORDER BY g.id LIMIT 200",
	        0, NULL, &rows, error))
		return FALSE;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_import_requeue_due(self->import, conn, NULL, error);
	for (i = 0; ok && i < axis_db_result_get_n_rows(rows); i++) {
		gboolean created = FALSE;

		ok = axis_import_request(self->import, conn, AXIS_TV_MODULE_ID, row_int(rows, i, 0, 0), NULL, &created, error);
		if (ok && created && report != NULL)
			report->imports++;
	}
	axis_db_pool_release(self->pool, conn);
	return ok;
}
