/*
 * axis-meta-list.c - a page of a module's titles, cut by the database
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "meta/axis-meta-list.h"

#include <string.h>

/* The most parameters a module's own statement has. */
#define ENTRIES_PARAMS_MAX 8

static const gchar *const orders[] = {
	[AXIS_META_LIST_TITLE] = "lower(e.title), coalesce(e.year, 0), e.id",
	[AXIS_META_LIST_BY] = "lower(e.made_by) NULLS LAST, nullif(e.year, 0) NULLS LAST, lower(e.title), e.id",
	[AXIS_META_LIST_RECENT] = "e.came DESC NULLS LAST, e.added DESC, e.id DESC",
	[AXIS_META_LIST_NEWEST] = "e.released DESC NULLS LAST, lower(e.title), e.id",
	[AXIS_META_LIST_OLDEST] = "e.released NULLS LAST, lower(e.title), e.id",
	[AXIS_META_LIST_SIZE] = "coalesce(e.size, 0) DESC, lower(e.title), e.id"
};

/* What a row of the statement is. */
enum
{
	C_KIND, C_NAME, C_NUMBER, C_SIZE, C_PLACE
};

void
axis_meta_letters_set(
	AxisMetaLetters *letters,
	const gchar     *letter,
	gint64           first
){
	guint i;

	if (letter == NULL || first < 1)
		return;
	i = letter[0] >= 'A' && letter[0] <= 'Z' ? (guint)(letter[0] - 'A') + 1 : 0;
	letters->first[i] = (guint)MIN(first, G_MAXUINT);
}

void
axis_meta_list_cut_clear(AxisMetaListCut *cut)
{
	if (cut == NULL)
		return;
	g_clear_pointer(&cut->ids, g_array_unref);
	g_clear_pointer(&cut->sizes, g_array_unref);
	g_clear_pointer(&cut->counts, g_hash_table_unref);
	memset(cut, 0, sizeof(*cut));
}

gchar *
axis_meta_list_ids(const GArray *ids)
{
	GString *text = g_string_new("{");
	guint i;

	for (i = 0; ids != NULL && i < ids->len; i++)
		g_string_append_printf(text, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "", g_array_index(ids, gint64, i));
	g_string_append_c(text, '}');
	return g_string_free(text, FALSE);
}

gboolean
axis_meta_list_cut(
	AxisDbConn               *conn,
	const gchar              *entries,
	const gchar *const       *params,
	guint                     n_params,
	const AxisMetaListQuery  *query,
	AxisMetaListCut          *cut,
	GError                  **error
){
	AxisMetaListSort sort = (guint)query->sort < G_N_ELEMENTS(orders) ? query->sort : AXIS_META_LIST_TITLE;
	gboolean lettered = sort == AXIS_META_LIST_TITLE || sort == AXIS_META_LIST_BY;
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(GString) sql = g_string_new("WITH e AS MATERIALIZED (");
	g_autofree gchar *skip = g_strdup_printf("%u", MIN(query->skip, (guint)G_MAXINT));
	g_autofree gchar *limit = g_strdup_printf("%u", MIN(query->limit, (guint)G_MAXINT));
	g_autofree gchar *after = g_strdup_printf("%" G_GINT64_FORMAT, query->after);
	g_autofree gchar *before = g_strdup_printf("%" G_GINT64_FORMAT, query->before);
	const gchar *values[ENTRIES_PARAMS_MAX + 5];
	guint n = n_params;
	guint i;

	g_return_val_if_fail(n_params <= ENTRIES_PARAMS_MAX, FALSE);

	memset(cut, 0, sizeof(*cut));
	for (i = 0; i < n_params; i++)
		values[i] = params[i];
	values[n++] = query->states;
	values[n++] = skip;
	values[n++] = limit;
	values[n++] = after;
	values[n++] = before;

	/* (Appended as it is: it may hold a '%'.) */
	g_string_append(sql, entries);
	/* Each entry of the states asked for, with its place in the order. */
	g_string_append(sql, "), r AS MATERIALIZED (SELECT e.id, coalesce(e.size, 0) AS size, ");
	if (!lettered)
		g_string_append(sql, "NULL::text");
	else if (sort == AXIS_META_LIST_BY)
		g_string_append(sql, AXIS_META_LETTER_SQL("e.made_by"));
	else
		g_string_append(sql, AXIS_META_LETTER_SQL("e.title"));
	g_string_append_printf(sql, " AS letter, row_number() OVER (ORDER BY %s) AS place FROM e"
		" WHERE $%u::text[] IS NULL OR e.st = ANY ($%u::text[]))", orders[sort], n_params + 1, n_params + 1);
	/* The places the page holds: past those skipped, or beside an entry. */
	g_string_append_printf(sql, ", p AS (SELECT CASE"
		" WHEN $%u::bigint <> 0 THEN coalesce((SELECT r.place FROM r WHERE r.id = $%u::bigint), 0)"
		" WHEN $%u::bigint <> 0 THEN greatest(coalesce((SELECT r.place FROM r WHERE r.id = $%u::bigint), 1)"
		"  - 1 - $%u::bigint, 0)"
		" ELSE $%u::bigint END AS skip)", n_params + 4, n_params + 4, n_params + 5, n_params + 5, n_params + 3,
		n_params + 2);
	g_string_append(sql, " SELECT 'state' AS kind, e.st AS name, count(*) AS number, 0::bigint AS size,"
		" 0::bigint AS place FROM e GROUP BY e.st"
		" UNION ALL SELECT 'all', NULL, count(*), 0, 0 FROM r");
	if (lettered)
		g_string_append(sql, " UNION ALL SELECT 'letter', r.letter, 0, 0, min(r.place) FROM r GROUP BY r.letter");
	g_string_append_printf(sql, " UNION ALL SELECT 'entry', NULL, r.id, r.size, r.place FROM r, p"
		" WHERE r.place > p.skip AND r.place <= p.skip + $%u::bigint ORDER BY kind, place", n_params + 3);
	if (!axis_db_conn_exec(conn, sql->str, n, values, &result, error))
		return FALSE;

	cut->ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	cut->sizes = g_array_new(FALSE, FALSE, sizeof(gint64));
	cut->counts = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		const gchar *kind = axis_db_result_get_text(result, i, C_KIND);
		const gchar *name = axis_db_result_get_text(result, i, C_NAME);
		gint64 number = 0;
		gint64 size = 0;
		gint64 place = 0;

		axis_db_result_get_int64(result, i, C_NUMBER, &number);
		axis_db_result_get_int64(result, i, C_SIZE, &size);
		axis_db_result_get_int64(result, i, C_PLACE, &place);
		if (g_strcmp0(kind, "entry") == 0) {
			if (cut->ids->len == 0)
				cut->start = (guint)place;
			g_array_append_val(cut->ids, number);
			g_array_append_val(cut->sizes, size);
		} else if (g_strcmp0(kind, "letter") == 0) {
			axis_meta_letters_set(&cut->letters, name, place);
		} else if (g_strcmp0(kind, "all") == 0) {
			cut->matching = (guint)number;
		} else if (name != NULL) {
			g_hash_table_replace(cut->counts, g_strdup(name), GUINT_TO_POINTER((guint)number));
		}
	}
	return TRUE;
}

gboolean
axis_meta_list_read_ids(
	AxisDbPool          *pool,
	const gchar         *sql,
	guint                n_params,
	const gchar *const  *params,
	GArray             **ids,
	GError             **error
){
	g_autoptr(AxisDbResult) result = NULL;
	guint i;

	*ids = NULL;
	if (!axis_db_pool_exec(pool, sql, n_params, params, &result, error))
		return FALSE;
	*ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		gint64 id = 0;

		axis_db_result_get_int64(result, i, 0, &id);
		g_array_append_val(*ids, id);
	}
	return TRUE;
}

/* ── The filters ────────────────────────────────────────────────── */

void
axis_meta_list_filter_clear(AxisMetaListFilter *filter)
{
	if (filter == NULL)
		return;
	g_free(filter->genre);
	g_free(filter->author);
	g_free(filter->series);
	g_free(filter->artist);
	memset(filter, 0, sizeof(*filter));
}

gboolean
axis_meta_list_filter_is_set(const AxisMetaListFilter *filter)
{
	return filter != NULL && (filter->genre != NULL || filter->decade != 0 || filter->author != NULL ||
		filter->series != NULL || filter->artist != NULL);
}

/* @text as a pattern that finds it anywhere, its wildcards as they are. */
static gchar *
pattern_of(const gchar *text)
{
	GString *pattern = g_string_new("%");
	const gchar *p;

	for (p = text; *p != '\0'; p++) {
		if (*p == '%' || *p == '_' || *p == '\\')
			g_string_append_c(pattern, '\\');
		g_string_append_c(pattern, *p);
	}
	g_string_append_c(pattern, '%');
	return g_string_free(pattern, FALSE);
}

/* The number of @value's placeholder, added; @owned takes @value. */
static guint
add_value(
	GPtrArray *values,
	GPtrArray *owned,
	gchar     *value
){
	g_ptr_array_add(owned, value);
	g_ptr_array_add(values, value);
	return values->len;
}

gchar *
axis_meta_list_filter_sql(
	const AxisMetaListFilter *filter,
	GPtrArray                *values,
	GPtrArray                *owned
){
	GString *sql = g_string_new(NULL);
	guint n;

	if (filter == NULL)
		return g_string_free(sql, FALSE);
	if (filter->genre != NULL)
		g_string_append_printf(sql, " AND $%u::text = ANY (t.genres)", add_value(values, owned, g_strdup(filter->genre)));
	if (filter->decade != 0) {
		n = add_value(values, owned, g_strdup_printf("%u", filter->decade));
		g_string_append_printf(sql, " AND t.year BETWEEN $%u::integer AND $%u::integer + 9", n, n);
	}
	/* The people and the series: found by name once, not for each title. */
	if (filter->author != NULL) {
		n = add_value(values, owned, pattern_of(filter->author));
		g_string_append_printf(sql, " AND t.id IN (SELECT fc.title_id FROM meta_book_credit fc JOIN meta_book_author fa"
			" ON fa.id = fc.author_id WHERE fc.role = 'author' AND (fa.name ILIKE $%u::text"
			" OR fa.sort_name ILIKE $%u::text))", n, n);
	}
	if (filter->series != NULL) {
		n = add_value(values, owned, pattern_of(filter->series));
		g_string_append_printf(sql, " AND t.id IN (SELECT fm.title_id FROM meta_book_series_member fm"
			" JOIN meta_book_series fs ON fs.id = fm.series_id WHERE fs.name ILIKE $%u::text)", n);
	}
	if (filter->artist != NULL) {
		n = add_value(values, owned, pattern_of(filter->artist));
		g_string_append_printf(sql, " AND t.id IN (SELECT fc.title_id FROM meta_music_credit fc JOIN meta_music_artist fa"
			" ON fa.id = fc.artist_id WHERE fa.name ILIKE $%u::text OR fa.sort_name ILIKE $%u::text"
			" OR fc.credited ILIKE $%u::text)", n, n, n);
	}
	return g_string_free(sql, FALSE);
}

void
axis_meta_list_choices_clear(AxisMetaListChoices *choices)
{
	if (choices == NULL)
		return;
	g_clear_pointer(&choices->genres, g_ptr_array_unref);
	g_clear_pointer(&choices->decades, g_array_unref);
}

gboolean
axis_meta_list_read_choices(
	AxisDbPool           *pool,
	const gchar          *titles,
	AxisMetaListChoices  *choices,
	GError              **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *sql = g_strconcat("WITH m AS MATERIALIZED (SELECT t.genres, t.year FROM meta_title t"
		" WHERE t.id IN (", titles, ")) SELECT g.name, 0 AS decade FROM (SELECT DISTINCT unnest(m.genres) AS name FROM m) g"
		" WHERE g.name <> '' UNION ALL SELECT DISTINCT NULL::text, m.year / 10 * 10 FROM m WHERE m.year > 0"
		" ORDER BY decade DESC, name", NULL);
	guint i;

	memset(choices, 0, sizeof(*choices));
	if (!axis_db_pool_exec(pool, sql, 0, NULL, &result, error))
		return FALSE;
	choices->genres = g_ptr_array_new_with_free_func(g_free);
	choices->decades = g_array_new(FALSE, FALSE, sizeof(guint));
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		const gchar *genre = axis_db_result_get_text(result, i, 0);
		gint64 year = 0;
		guint decade;

		if (genre != NULL) {
			g_ptr_array_add(choices->genres, g_strdup(genre));
			continue;
		}
		axis_db_result_get_int64(result, i, 1, &year);
		decade = (guint)CLAMP(year, 0, 9999);
		g_array_append_val(choices->decades, decade);
	}
	return TRUE;
}
