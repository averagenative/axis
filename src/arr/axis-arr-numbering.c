/*
 * axis-arr-numbering.c - the strict check: whether a series from Sonarr can
 * come under the details provider's own numbering (TMDb's) when Axis has no
 * TheTVDB key
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * openspec/specs/arr-migration/spec.md, "Without a TheTVDB key a series comes
 * under TMDb's numbering only when every episode agrees".
 *
 * Sonarr numbers a series as TheTVDB's aired order does.  TMDb often numbers
 * the same series otherwise: a double episode split in two, specials
 * elsewhere, seasons cut differently.  A file linked by Sonarr's place in the
 * wrong numbering is a file on the wrong episode, and a monitored place in the
 * wrong numbering is a search for the wrong episode.  So a series comes under
 * TMDb's numbering only when the two agree wherever it matters, and the check
 * errs toward skipping:
 *
 *  - Every place Sonarr monitors or has a file for is checked: a regular
 *    episode and a special (season 0) alike, whether Sonarr monitors the
 *    series or not.  An episode Sonarr neither monitors nor has a file for
 *    brings nothing, and is not checked.
 *  - Such a place agrees when TMDb has an episode at the same season and
 *    number and both give it the same air date.  An episode that neither
 *    side dates yet agrees only when it has no file (an announced episode);
 *    a date on one side only, or none on either for an episode with a file,
 *    does not.  Dates are compared as they are: a day apart is not the same.
 *  - A file on several episodes (a double episode) is the file of each: each
 *    of its places is checked, so the file is linked only when all agree.
 *  - A place Sonarr lists twice, and an entry of Sonarr's lists that could
 *    not be read (with a place or without), do not agree.
 *  - What was not read cannot agree: a season of TMDb's whose episodes were
 *    not read, where a checked place is or that the series would monitor,
 *    and a series whose record lists no season at all.  Such a series is
 *    "not looked up yet": reading again reads them.
 *  - An episode of TMDb's that has aired, at a place Sonarr does not list,
 *    that the series would monitor once brought (its season is monitored in
 *    Sonarr, or it is in a season Sonarr does not list while Sonarr monitors
 *    later seasons; never a special), does not agree either: it would be
 *    searched for as missing, while Sonarr's file for it most likely sits on
 *    another of its places.  One that has not aired is monitored as under
 *    TheTVDB's order.
 *
 * A series that is managed in Axis already and follows its record
 * provider's numbering is checked against its own episodes there, for a later
 * run that links its files (the extra episodes do not matter then: a later
 * run changes no monitoring).
 */

#include "arr/axis-arr-private.h"

#include <string.h>

void
axis_arr_fault_free(gpointer data)
{
	AxisArrFault *fault = data;

	if (fault == NULL)
		return;
	g_free(fault->theirs);
	g_free(fault->ours);
	g_free(fault);
}

/*
 * $1 the plan, $2 the items (NULL: all), $3 a series not managed is checked
 * (no TheTVDB key).  One row an item checked: its first fault by place
 * (definite ones before seasons not read, regular seasons before the
 * specials), or NULLs, and how many places do not agree.
 */
static const gchar *const check_sql =
	"WITH items AS ("
	"  SELECT i.seq, i.title_id, t.provider AS src, s.id AS series_id, i.monitored, coalesce(i.n_odd, 0) AS n_odd,"
	"   coalesce(i.seasons, '[]'::jsonb) AS seasons,"
	/* Later seasons are monitored as Sonarr 4 says, else as its highest season
	 * is (axis-arr-apply.c, highest_season_monitored()). */
	"   coalesce(i.monitor_new, (SELECT coalesce((e ->> 'm')::boolean, false) AND (e ->> 'n')::integer > 0"
	"    FROM jsonb_array_elements(coalesce(i.seasons, '[]'::jsonb)) e WHERE jsonb_typeof(e -> 'n') = 'number'"
	"    ORDER BY (e ->> 'n')::integer DESC LIMIT 1), false) AS later"
	"  FROM arr_plan_item i JOIN meta_title t ON t.id = i.title_id"
	"  LEFT JOIN series s ON s.title_id = i.title_id"
	"  WHERE i.plan_id = $1::bigint AND i.match = 'matched' AND i.n_episodes IS NOT NULL"
	"  AND ($2::integer[] IS NULL OR i.seq = ANY ($2::integer[]))"
	"  AND ((s.id IS NULL AND $3::boolean) OR s.episode_source = t.provider)),"
	/* Sonarr's places, one row each. */
	" theirs AS ("
	"  SELECT pe.seq, pe.season AS s, pe.episode AS n, min(pe.air_date) AS d, bool_or(pe.odd) AS x,"
	"   bool_or(pe.file_arr_id IS NOT NULL) AS f, bool_or(pe.monitored) AS m, count(*) AS times"
	"  FROM arr_plan_episode pe JOIN items it ON it.seq = pe.seq WHERE pe.plan_id = $1::bigint"
	"  GROUP BY pe.seq, pe.season, pe.episode),"
	/* The provider's: the store's for a series not managed, the series' own
	 * for one that is. */
	" ours AS ("
	"  SELECT it.seq, me.season_number AS s, me.number AS n, me.air_date AS d"
	"  FROM items it JOIN meta_episode me ON me.title_id = it.title_id AND me.source = it.src"
	"  WHERE it.series_id IS NULL"
	"  UNION ALL"
	"  SELECT it.seq, e.season_number, e.number, e.air_date"
	"  FROM items it JOIN series_episode e ON e.series_id = it.series_id AND e.source = it.src AND e.gone_at IS NULL"
	"  WHERE it.series_id IS NOT NULL),"
	/* Seasons the store lists whose episodes were not read, and series of
	 * which it lists no season at all. */
	" unread AS ("
	"  SELECT it.seq, ms.number AS s FROM items it JOIN meta_season ms ON ms.title_id = it.title_id"
	"  AND ms.source = it.src WHERE it.series_id IS NULL AND ms.episodes_fetched_at IS NULL),"
	" bare AS ("
	"  SELECT it.seq FROM items it WHERE it.series_id IS NULL AND NOT EXISTS (SELECT 1 FROM meta_season ms"
	"  WHERE ms.title_id = it.title_id AND ms.source = it.src)),"
	/* Sonarr's monitoring of each season it lists. */
	" seasons AS ("
	"  SELECT it.seq, (e ->> 'n')::integer AS s, bool_or(coalesce((e ->> 'm')::boolean, false)) AS m"
	"  FROM items it, jsonb_array_elements(it.seasons) e WHERE jsonb_typeof(e -> 'n') = 'number' GROUP BY 1, 2),"
	" faults AS ("
	"  SELECT th.seq, th.s, th.n, CASE"
	"    WHEN th.x THEN 'odd'"
	"    WHEN th.times > 1 THEN 'twice'"
	"    WHEN o.n IS NULL AND (b.seq IS NOT NULL OR u.seq IS NOT NULL) THEN 'unread'"
	"    WHEN o.n IS NULL THEN 'missing'"
	"    WHEN th.d IS NULL AND o.d IS NULL AND NOT th.f THEN NULL"
	"    WHEN th.d IS NULL OR o.d IS NULL THEN 'undated'"
	"    WHEN th.d <> o.d THEN 'date' END AS why, th.d AS theirs, o.d AS ours"
	"  FROM theirs th LEFT JOIN ours o ON o.seq = th.seq AND o.s = th.s AND o.n = th.n"
	"  LEFT JOIN bare b ON b.seq = th.seq LEFT JOIN unread u ON u.seq = th.seq AND u.s = th.s"
	"  WHERE th.x OR th.m OR th.f"
	"  UNION ALL"
	"  SELECT o.seq, o.s, o.n, 'extra', NULL::date, o.d"
	"  FROM ours o JOIN items it ON it.seq = o.seq"
	"  LEFT JOIN theirs th ON th.seq = o.seq AND th.s = o.s AND th.n = o.n"
	"  LEFT JOIN seasons sm ON sm.seq = o.seq AND sm.s = o.s"
	"  WHERE th.seq IS NULL AND it.series_id IS NULL AND it.monitored AND o.d IS NOT NULL AND o.d <= current_date"
	"  AND coalesce(sm.m, it.later AND o.s > 0)"
	/* An entry of Sonarr's lists with no place that could be read. */
	"  UNION ALL"
	"  SELECT it.seq, -1, -1, 'odd', NULL::date, NULL::date FROM items it"
	"  WHERE it.n_odd > 0 AND NOT EXISTS (SELECT 1 FROM theirs th WHERE th.seq = it.seq AND th.x)"
	/* What was not read cannot be said to agree: a series of which the store
	 * lists no season, and a season not read that the series would monitor
	 * (its aired episodes Sonarr does not list cannot be told). */
	"  UNION ALL"
	"  SELECT b.seq, -1, -1, 'unread', NULL::date, NULL::date FROM bare b"
	"  UNION ALL"
	"  SELECT u.seq, u.s, -1, 'unread', NULL::date, NULL::date FROM unread u JOIN items it ON it.seq = u.seq"
	"  LEFT JOIN seasons sm ON sm.seq = u.seq AND sm.s = u.s"
	"  WHERE it.monitored AND coalesce(sm.m, it.later AND u.s > 0)),"
	" first AS ("
	"  SELECT DISTINCT ON (f.seq) f.seq, f.why, f.s, f.n, f.theirs, f.ours, count(*) OVER (PARTITION BY f.seq) AS total"
	"  FROM faults f WHERE f.why IS NOT NULL ORDER BY f.seq, f.why = 'unread', f.s < 0, f.s = 0, f.s, f.n)"
	" SELECT it.seq, fi.why, fi.s, fi.n, fi.theirs::text, fi.ours::text, coalesce(fi.total, 0)"
	" FROM items it LEFT JOIN first fi ON fi.seq = it.seq ORDER BY it.seq";

static gboolean
kind_of(
	const gchar      *why,
	AxisArrFaultKind *kind
){
	static const struct
	{
		const gchar      *word;
		AxisArrFaultKind  kind;
	} words[] = {
		{ "unread", AXIS_ARR_FAULT_UNREAD },
		{ "odd", AXIS_ARR_FAULT_ODD },
		{ "twice", AXIS_ARR_FAULT_TWICE },
		{ "missing", AXIS_ARR_FAULT_MISSING },
		{ "undated", AXIS_ARR_FAULT_UNDATED },
		{ "date", AXIS_ARR_FAULT_DATE },
		{ "extra", AXIS_ARR_FAULT_EXTRA }
	};
	guint i;

	for (i = 0; why != NULL && i < G_N_ELEMENTS(words); i++) {
		if (strcmp(why, words[i].word) == 0) {
			*kind = words[i].kind;
			return TRUE;
		}
	}
	return FALSE;
}

gboolean
axis_arr_numbering_check(
	AxisDbConn   *conn,
	gint64        plan_id,
	const gchar  *seqs,
	gboolean      own,
	GHashTable  **checked,
	GHashTable  **faults,
	GError      **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(GHashTable) items = g_hash_table_new(g_direct_hash, g_direct_equal);
	g_autoptr(GHashTable) found = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, axis_arr_fault_free);
	g_autofree gchar *plan_text = g_strdup_printf("%" G_GINT64_FORMAT, plan_id);
	const gchar *params[3];
	guint i;

	*checked = NULL;
	*faults = NULL;
	params[0] = plan_text;
	params[1] = seqs;
	params[2] = own ? "true" : "false";
	if (!axis_db_conn_exec(conn, check_sql, 3, params, &result, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		guint seq = (guint)axis_arr_int_at(result, i, 0, 0);
		AxisArrFaultKind kind;
		AxisArrFault *fault;

		if (seq == 0)
			continue;
		g_hash_table_add(items, GUINT_TO_POINTER(seq));
		if (!kind_of(axis_db_result_get_text(result, i, 1), &kind))
			continue;
		fault = g_new0(AxisArrFault, 1);
		fault->kind = kind;
		fault->season = (gint)axis_arr_int_at(result, i, 2, -1);
		fault->number = (gint)axis_arr_int_at(result, i, 3, -1);
		fault->theirs = axis_arr_text_at(result, i, 4);
		fault->ours = axis_arr_text_at(result, i, 5);
		fault->total = (guint)MAX(axis_arr_int_at(result, i, 6, 1), 1);
		g_hash_table_insert(found, GUINT_TO_POINTER(seq), fault);
	}
	*checked = g_steal_pointer(&items);
	*faults = g_steal_pointer(&found);
	return TRUE;
}

gchar *
axis_arr_fault_text(const AxisArrFault *fault)
{
	g_autofree gchar *place = fault->season >= 0 && fault->number >= 0 ?
		g_strdup_printf("S%02dE%02d", fault->season, fault->number) : NULL;
	g_autofree gchar *first = NULL;
	g_autofree gchar *more = NULL;

	switch (fault->kind) {
	case AXIS_ARR_FAULT_UNREAD:
		first = fault->season == 0 ? g_strdup("TMDb's specials of it were not read") : fault->season > 0 ?
			g_strdup_printf("TMDb's episodes of season %d were not read", fault->season) :
			g_strdup("TMDb's episodes of it were not read");
		break;
	case AXIS_ARR_FAULT_ODD:
		first = place != NULL ? g_strdup_printf("Sonarr's entry for %s could not be read", place) :
			g_strdup("Some of Sonarr's entries for it could not be read");
		break;
	case AXIS_ARR_FAULT_TWICE:
		first = g_strdup_printf("Sonarr lists %s twice", place);
		break;
	case AXIS_ARR_FAULT_MISSING:
		first = g_strdup_printf("TMDb has no %s, which Sonarr monitors or has a file for", place);
		break;
	case AXIS_ARR_FAULT_UNDATED:
		first = fault->theirs == NULL && fault->ours == NULL ?
			g_strdup_printf("Sonarr has a file for %s, and neither Sonarr nor TMDb gives it an air date", place) :
			fault->theirs == NULL ? g_strdup_printf("Sonarr gives %s no air date, and TMDb dates it %s", place,
			fault->ours) : g_strdup_printf("TMDb gives %s no air date, and Sonarr dates it %s", place, fault->theirs);
		break;
	case AXIS_ARR_FAULT_DATE:
		first = g_strdup_printf("Sonarr dates %s %s, and TMDb %s", place, fault->theirs != NULL ? fault->theirs : "",
			fault->ours != NULL ? fault->ours : "");
		break;
	default:
		first = g_strdup_printf("TMDb has %s, aired %s, which Sonarr does not list, in a season Axis would monitor",
			place, fault->ours != NULL ? fault->ours : "");
		break;
	}
	if (fault->total > 1)
		more = g_strdup_printf(" %u more %s not agree either.", fault->total - 1,
			fault->total == 2 ? "episode does" : "episodes do");
	return g_strdup_printf("%s.%s", first, more != NULL ? more : "");
}
