/*
 * axis-books-follows.c - a followed series and a followed author
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * See axis-books-follows.h.  Every question to Hardcover goes through the
 * metadata layer (axis_meta_fetch_series_works(), _author_works()), which
 * stores what it answers; what a follow takes is then read from the store.
 * A book a follow adds is added from the store (AxisBooksAdd.stored_only),
 * so that a refresh asks Hardcover no more than its share allows.
 */

#include "modules/books/axis-books-follows.h"

#include <string.h>

#include "disc/axis-disc.h"
#include "meta/axis-meta-book.h"
#include "meta/axis-meta-hardcover-parse.h"
#include "modules/books/axis-books-calibre.h"
#include "modules/books/axis-books-private.h"

/* The only provider that lists a series' works and an author's. */
#define PROVIDER AXIS_META_HARDCOVER_NAME

/* Without the settings (a test's module without them). */
#define DEFAULT_SHARE   2000
#define DEFAULT_EVERY_S 86400

/* Follows read in one run of the job, at most. */
#define RUN_FOLLOWS 100

/* What a follow did with a work that is final: it is never weighed again.
 * 'skipped' and 'waiting' are weighed again at each read. */
#define FINAL_STATES "('added', 'managed', 'before', 'unticked')"

/* A follow kept before its start finished is read by the refresh after
 * this long, should the start not finish (an error, a restart). */
#define START_GRACE "interval '15 minutes'"

#define EPOCH_US(column) "coalesce((extract(epoch FROM " column ") * 1000000)::bigint, 0)"

/* Hardcover's key of the follow's series or author. */
#define KEY_OF(f) \
	"coalesce((SELECT k.value FROM meta_book_series_key k WHERE k.series_id = " f ".series_id" \
	" AND k.scheme = '" PROVIDER "' ORDER BY k.value LIMIT 1), (SELECT k.value FROM meta_book_author_key k" \
	" WHERE k.author_id = " f ".author_id AND k.scheme = '" PROVIDER "' ORDER BY k.value LIMIT 1))"

/* The work @t is in the library already: a Calibre library that Axis reads
 * holds it, or identification linked a file of a Books folder to it. */
#define IN_LIBRARY(t) \
	"(EXISTS (SELECT 1 FROM book_calibre_book cb WHERE cb.title_id = " t ".id AND cb.match_state = 'matched')" \
	" OR EXISTS (SELECT 1 FROM library_identity li WHERE li.title_id = " t ".id AND li.state = 'linked'))"

/* A person removed a book of the work @t from Books. */
#define REMOVED(t) "EXISTS (SELECT 1 FROM book_event e WHERE e.title_id = " t " AND e.kind = 'removed')"

static const gchar removed_reason[] = "A person removed it from Books, and Axis does not add again a book that was "
	"removed. To have it again, add it from Add.";

static gint64
row_int(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	gint64 value = 0;

	(void)axis_db_result_get_int64(result, row, column, &value);
	return value;
}

static gboolean
row_bool(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	gboolean value = FALSE;

	(void)axis_db_result_get_boolean(result, row, column, &value);
	return value;
}

static gchar *
int_text(gint64 value)
{
	return g_strdup_printf("%" G_GINT64_FORMAT, value);
}

/* "{1,2,3}", for a bigint[] parameter. */
static gchar *
array_text(GArray *ids)
{
	GString *text = g_string_new("{");
	guint i;

	for (i = 0; ids != NULL && i < ids->len; i++)
		g_string_append_printf(text, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "", g_array_index(ids, gint64, i));
	g_string_append_c(text, '}');
	return g_string_free(text, FALSE);
}

/* The ids of a bigint[] as the database writes it ("{1,2,3}"); %NULL for
 * NULL. */
static GArray *
array_of(const gchar *text)
{
	g_auto(GStrv) parts = NULL;
	GArray *ids;
	guint i;

	if (text == NULL)
		return NULL;
	ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	if (text[0] != '{' || strlen(text) < 2)
		return ids;
	{
		g_autofree gchar *inside = g_strndup(text + 1, strlen(text) - 2);

		parts = g_strsplit(inside, ",", -1);
	}
	for (i = 0; parts[i] != NULL; i++) {
		gint64 id = g_ascii_strtoll(parts[i], NULL, 10);

		if (id > 0)
			g_array_append_val(ids, id);
	}
	return ids;
}

static gboolean
has_id(
	GArray *ids,
	gint64  id
){
	guint i;

	for (i = 0; ids != NULL && i < ids->len; i++) {
		if (g_array_index(ids, gint64, i) == id)
			return TRUE;
	}
	return FALSE;
}

static gboolean
invalid(
	GError      **error,
	const gchar  *text
){
	g_set_error_literal(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID, text);
	return FALSE;
}

static gint64
setting_of(
	AxisBooks   *self,
	const gchar *key,
	gboolean     duration,
	gint64       fallback
){
	if (self->settings == NULL || axis_settings_lookup(self->settings, key, NULL) == NULL)
		return fallback;
	return duration ? axis_settings_get_duration(self->settings, key) : axis_settings_get_integer(self->settings, key);
}

static const gchar *
kind_word(AxisBooksFollowKind kind)
{
	return kind == AXIS_BOOKS_FOLLOW_SERIES ? "series" : "author";
}

void
axis_books_follow_work_free(AxisBooksFollowWork *work)
{
	if (work == NULL)
		return;
	g_free(work->title);
	g_free(work->position);
	g_free(work->state);
	g_free(work->reason);
	g_free(work);
}

void
axis_books_follow_info_free(AxisBooksFollowInfo *info)
{
	if (info == NULL)
		return;
	g_free(info->name);
	g_free(info->profile);
	g_free(info->root);
	g_free(info->followed_by);
	g_free(info->last_error);
	g_clear_pointer(&info->works, g_ptr_array_unref);
	g_free(info);
}

void
axis_books_follow_target_free(AxisBooksFollowTarget *target)
{
	if (target == NULL)
		return;
	g_free(target->name);
	g_free(target->key);
	g_free(target);
}

void
axis_books_book_follows_clear(AxisBooksBookFollows *follows)
{
	if (follows == NULL)
		return;
	g_clear_pointer(&follows->series, g_ptr_array_unref);
	g_clear_pointer(&follows->authors, g_ptr_array_unref);
	g_clear_pointer(&follows->added_by, g_free);
	g_clear_pointer(&follows->gone, g_free);
	follows->added_by_id = 0;
}

/* ── A follow ───────────────────────────────────────────────────── */

typedef struct
{
	gint64               id;
	AxisBooksFollowKind  kind;
	gint64               target_id;
	gchar               *name;
	gchar               *key;
	gboolean             all;
	gboolean             main_only;
	gint64               profile_id;
	gint64               root_id;
	gchar               *followed_day;	/* "YYYY-MM-DD", UTC */
	gboolean             started;	/* its start finished */
	GArray              *listed;	/* (all, not started) the works the review listed */
	GArray              *picked;	/* (all, not started) those left ticked */
} Follow;

static void
follow_free(Follow *follow)
{
	if (follow == NULL)
		return;
	g_free(follow->name);
	g_free(follow->key);
	g_free(follow->followed_day);
	g_clear_pointer(&follow->listed, g_array_unref);
	g_clear_pointer(&follow->picked, g_array_unref);
	g_free(follow);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC(Follow, follow_free)

/* The follow @id, or %NULL with %AXIS_BOOKS_ERROR_NOT_FOUND. */
static Follow *
load_follow(
	AxisBooks  *self,
	gint64      id,
	GError    **error
){
	g_autofree gchar *id_text = int_text(id);
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[1];
	Follow *follow;

	params[0] = id_text;
	if (!axis_db_pool_exec(self->pool, "SELECT f.id, f.kind, coalesce(f.series_id, f.author_id), f.name, " KEY_OF("f") ","
	        " f.mode = 'all', f.main_only, f.profile_id, coalesce(f.root_id, 0),"
	        " to_char(f.followed_at AT TIME ZONE 'UTC', 'YYYY-MM-DD'), f.started_at IS NOT NULL,"
	        " f.pending_listed::text, f.pending_picked::text FROM book_follow f WHERE f.id = $1::bigint", 1,
	        params, &result, error))
		return NULL;
	if (axis_db_result_get_n_rows(result) == 0) {
		g_set_error_literal(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND, "there is no such follow");
		return NULL;
	}
	follow = g_new0(Follow, 1);
	follow->id = row_int(result, 0, 0);
	follow->kind = g_strcmp0(axis_db_result_get_text(result, 0, 1), "series") == 0 ? AXIS_BOOKS_FOLLOW_SERIES :
		AXIS_BOOKS_FOLLOW_AUTHOR;
	follow->target_id = row_int(result, 0, 2);
	follow->name = g_strdup(axis_db_result_get_text(result, 0, 3));
	follow->key = g_strdup(axis_db_result_get_text(result, 0, 4));
	follow->all = row_bool(result, 0, 5);
	follow->main_only = row_bool(result, 0, 6);
	follow->profile_id = row_int(result, 0, 7);
	follow->root_id = row_int(result, 0, 8);
	follow->followed_day = g_strdup(axis_db_result_get_text(result, 0, 9));
	follow->started = row_bool(result, 0, 10);
	follow->listed = array_of(axis_db_result_get_text(result, 0, 11));
	follow->picked = array_of(axis_db_result_get_text(result, 0, 12));
	return follow;
}

/* Whether the follow @id still exists. */
static gboolean
follow_exists(
	AxisBooks *self,
	gint64     id
){
	g_autofree gchar *id_text = int_text(id);
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[1];

	params[0] = id_text;
	if (!axis_db_pool_exec(self->pool, "SELECT 1 FROM book_follow WHERE id = $1::bigint", 1, params, &result, NULL))
		return TRUE;
	return axis_db_result_get_n_rows(result) > 0;
}

/* What the follow did with the work @title_id.  A final record stays as it
 * is; a record that is weighed again ('skipped', 'waiting') takes the new
 * outcome.  A follow that has ended records nothing. */
static gboolean
record_work(
	AxisBooks    *self,
	gint64        follow_id,
	gint64        title_id,
	const gchar  *state,
	const gchar  *reason,
	GError      **error
){
	g_autofree gchar *follow = int_text(follow_id);
	g_autofree gchar *title = int_text(title_id);
	const gchar *params[4];

	params[0] = follow;
	params[1] = title;
	params[2] = state;
	params[3] = reason;
	return axis_db_pool_exec(self->pool, "INSERT INTO book_follow_work (follow_id, title_id, state, reason)"
		" SELECT $1::bigint, $2::bigint, $3, $4 WHERE EXISTS (SELECT 1 FROM book_follow WHERE id = $1::bigint)"
		" ON CONFLICT (follow_id, title_id) DO UPDATE SET state = EXCLUDED.state, reason = EXCLUDED.reason"
		" WHERE book_follow_work.state NOT IN " FINAL_STATES, 4, params, NULL, error);
}

/* Adds the work @title_id as the follow's book, recorded 'added' with it
 * (axis_books_add()); or records it 'managed' when Axis manages it
 * already.  Fails with %AXIS_BOOKS_ERROR_NOT_FOUND when the follow ended
 * meanwhile. */
static gboolean
take_work(
	AxisBooks     *self,
	const Follow  *follow,
	gint64         title_id,
	const gchar   *user,
	guint         *added,
	GError       **error
){
	g_autofree gchar *how = g_strdup_printf("Added by the follow of the %s %s.", kind_word(follow->kind),
		follow->name);
	g_autoptr(GError) local = NULL;
	AxisBooksAdd add;
	gint64 book_id = 0;

	memset(&add, 0, sizeof(add));
	add.title_id = title_id;
	add.profile_id = follow->profile_id;
	add.root_id = follow->root_id;
	add.monitored = TRUE;
	add.follow_id = follow->id;
	add.how = how;
	add.stored_only = TRUE;
	if (axis_books_add(self, &add, user, &book_id, &local)) {
		(*added)++;
		return TRUE;
	}
	if (g_error_matches(local, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_EXISTS))
		return record_work(self, follow->id, title_id, "managed", NULL, error);
	g_propagate_error(error, g_steal_pointer(&local));
	return FALSE;
}

/* ── The same book again ────────────────────────────────────────── */

/* A work that is a book Axis manages, or one a person removed: what a work
 * a follow would take is compared with (its title with its subtitle, its
 * authors). */
typedef struct
{
	gint64    id;
	gchar    *title;
	gchar    *authors;
	gboolean  managed;
} Other;

static void
other_free(Other *other)
{
	g_free(other->title);
	g_free(other->authors);
	g_free(other);
}

/* The others, read once for a read of a follow, when first needed. */
typedef struct
{
	GPtrArray *list;
} Others;

static void
others_clear(Others *others)
{
	g_clear_pointer(&others->list, g_ptr_array_unref);
}

/* "Title: Subtitle", or the title alone. */
static gchar *
full_title(
	const gchar *title,
	const gchar *subtitle
){
	if (title == NULL)
		return NULL;
	if (subtitle == NULL || subtitle[0] == '\0' || strchr(title, ':') != NULL)
		return g_strdup(title);
	return g_strdup_printf("%s: %s", title, subtitle);
}

#define AUTHORS_OF(t) \
	"(SELECT string_agg(a.name, ', ' ORDER BY c.position) FROM meta_book_credit c" \
	" JOIN meta_book_author a ON a.id = c.author_id WHERE c.title_id = " t " AND c.role = 'author')"

static gboolean
others_load(
	AxisBooks  *self,
	Others     *others,
	GError    **error
){
	g_autoptr(AxisDbResult) result = NULL;
	guint i;

	if (others->list != NULL)
		return TRUE;
	if (!axis_db_pool_exec(self->pool, "SELECT t.id, t.title, coalesce(t.subtitle, ''), " AUTHORS_OF("t.id") ","
	        " b.id IS NOT NULL FROM (SELECT title_id FROM book UNION SELECT title_id FROM book_event"
	        "  WHERE kind = 'removed' AND title_id IS NOT NULL) x JOIN meta_title t ON t.id = x.title_id"
	        " LEFT JOIN book b ON b.title_id = t.id WHERE t.kind = 'book' ORDER BY b.id IS NULL, t.id", 0, NULL, &result,
	        error))
		return FALSE;
	others->list = g_ptr_array_new_with_free_func((GDestroyNotify)other_free);
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		Other *other = g_new0(Other, 1);

		other->id = row_int(result, i, 0);
		other->title = full_title(axis_db_result_get_text(result, i, 1), axis_db_result_get_text(result, i, 2));
		other->authors = g_strdup(axis_db_result_get_text(result, i, 3));
		other->managed = row_bool(result, i, 4);
		g_ptr_array_add(others->list, other);
	}
	return TRUE;
}

/* Why a follow does not take the work @title_id after all, or *@reason
 * %NULL when it may: a person removed a book of it from Books; or it is the
 * same book, by the title and author fit that identification uses
 * (axis_books_title_fits(), the authors' family names), as a book Axis
 * manages or one a person removed, such as a work Hardcover merged another
 * into and lists under a new key. */
static gboolean
not_again(
	AxisBooks  *self,
	Others     *others,
	gint64      title_id,
	gchar     **reason,
	GError    **error
){
	g_autofree gchar *id = int_text(title_id);
	g_autofree gchar *title = NULL;
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(GPtrArray) families = g_ptr_array_new_with_free_func(g_free);
	const gchar *params[1];
	guint i;

	*reason = NULL;
	params[0] = id;
	if (!axis_db_pool_exec(self->pool, "SELECT t.title, coalesce(t.subtitle, ''), " REMOVED("t.id") ", a.name"
	        " FROM meta_title t LEFT JOIN meta_book_credit c ON c.title_id = t.id AND c.role = 'author'"
	        " LEFT JOIN meta_book_author a ON a.id = c.author_id WHERE t.id = $1::bigint ORDER BY c.position LIMIT 20",
	        1, params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 0)
		return TRUE;
	if (row_bool(result, 0, 2)) {
		*reason = g_strdup(removed_reason);
		return TRUE;
	}
	title = full_title(axis_db_result_get_text(result, 0, 0), axis_db_result_get_text(result, 0, 1));
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		if (!axis_db_result_is_null(result, i, 3))
			axis_books_add_family(families, axis_db_result_get_text(result, i, 3));
	}
	if (title == NULL || families->len == 0)
		return TRUE;
	if (!others_load(self, others, error))
		return FALSE;
	for (i = 0; i < others->list->len; i++) {
		const Other *other = g_ptr_array_index(others->list, i);

		if (other->id == title_id || other->title == NULL || other->authors == NULL ||
		    !axis_books_title_fits(title, other->title) || !axis_books_names_family(families, other->authors))
			continue;
		*reason = other->managed ?
			g_strdup_printf("Axis already manages a book of the same title by the same author, %s; Hardcover may "
				"list one book twice.", other->title) :
			g_strdup_printf("A person removed a book of the same title by the same author, %s, from Books, and "
				"Axis does not add it again.", other->title);
		return TRUE;
	}
	return TRUE;
}

/* Takes the work @title_id, unless it is one a person removed or the same
 * book as another (not_again()): then it is skipped, with the reason. */
static gboolean
take_checked(
	AxisBooks     *self,
	const Follow  *follow,
	Others        *others,
	gint64         title_id,
	const gchar   *user,
	guint         *added,
	GError       **error
){
	g_autofree gchar *reason = NULL;

	if (!not_again(self, others, title_id, &reason, error))
		return FALSE;
	if (reason != NULL)
		return record_work(self, follow->id, title_id, "skipped", reason, error);
	return take_work(self, follow, title_id, user, added, error);
}

/* ── A series ───────────────────────────────────────────────────── */

/* Why a work of a series is not one of its main books. */
static gchar *
series_reason(
	const gchar *position,
	gboolean     compilation,
	gboolean     partial,
	gboolean     shadowed
){
	if (position != NULL && strchr(position, '-') != NULL)
		return g_strdup_printf("A compilation of books %s, not a main book of the series.", position);
	if (compilation)
		return g_strdup("A compilation, not a main book of the series.");
	if (partial)
		return g_strdup("A part of a book, not a main book of the series.");
	if (position == NULL)
		return g_strdup("It has no number in the series, so it is not one of its main books.");
	if (!axis_meta_book_position_whole(position))
		return g_strdup_printf("Its place is %s, between the series' main books, so it is not one of them.",
			position);
	if (shadowed)
		return g_strdup_printf("Another book has place %s in the series and is the one more people read.", position);
	return g_strdup("A compilation, not a main book of the series.");
}

/* What the series' follow takes of the series as stored: each work it has
 * no final record of (one met before and skipped is weighed again, so that
 * a place Hardcover corrects is taken); and, when Hardcover's whole list
 * was read (@whole), the works it no longer lists in it.  A list that was
 * cut, or that left a work out, marks nothing gone: the work may still be
 * in the series, whatever the store holds now. */
static gboolean
apply_series(
	AxisBooks     *self,
	const Follow  *follow,
	gboolean       whole,
	const gchar   *user,
	guint         *added,
	GError       **error
){
	g_autofree gchar *series = int_text(follow->target_id);
	g_autofree gchar *id = int_text(follow->id);
	g_autoptr(AxisDbResult) result = NULL;
	Others others = { NULL };
	const gchar *params[2];
	gboolean ok = TRUE;
	guint i;

	params[0] = series;
	params[1] = id;
	if (!axis_db_pool_exec(self->pool, "SELECT m.title_id, m.position, m.main, t.compilation, t.partial_book,"
	        " coalesce(b.id, 0), coalesce(w.state IN " FINAL_STATES ", false), EXISTS (SELECT 1"
	        "  FROM meta_book_series_member o WHERE o.series_id = m.series_id AND o.position = m.position AND o.main"
	        "  AND o.title_id <> m.title_id)"
	        " FROM meta_book_series_member m JOIN meta_title t ON t.id = m.title_id"
	        " LEFT JOIN book b ON b.title_id = m.title_id"
	        " LEFT JOIN book_follow_work w ON w.follow_id = $2::bigint AND w.title_id = m.title_id"
	        " WHERE m.series_id = $1::bigint ORDER BY m.sort_key NULLS LAST, m.main DESC, m.title_id", 2, params, &result,
	        error))
		return FALSE;
	for (i = 0; ok && i < axis_db_result_get_n_rows(result); i++) {
		gint64 title = row_int(result, i, 0);
		const gchar *position = axis_db_result_get_text(result, i, 1);

		if (row_bool(result, i, 6))
			continue;
		if (row_int(result, i, 5) != 0) {
			ok = record_work(self, follow->id, title, "managed", NULL, error);
		} else if (follow->main_only && !row_bool(result, i, 2)) {
			g_autofree gchar *reason = series_reason(position, row_bool(result, i, 3), row_bool(result, i, 4),
				row_bool(result, i, 7));

			ok = record_work(self, follow->id, title, "skipped", reason, error);
		} else {
			ok = take_checked(self, follow, &others, title, user, added, error);
		}
	}
	others_clear(&others);
	if (!ok)
		return FALSE;
	/* A work Hardcover no longer lists stays managed; its page says so.  A
	 * work listed again is no longer gone, whole list or not. */
	if (!whole)
		return axis_db_pool_exec(self->pool, "UPDATE book_follow_work w SET gone_at = NULL WHERE w.follow_id ="
			" $2::bigint AND w.gone_at IS NOT NULL AND EXISTS (SELECT 1 FROM meta_book_series_member m WHERE"
			" m.series_id = $1::bigint AND m.title_id = w.title_id)", 2, params, NULL, error);
	return axis_db_pool_exec(self->pool, "UPDATE book_follow_work w SET gone_at = CASE WHEN EXISTS (SELECT 1"
		" FROM meta_book_series_member m WHERE m.series_id = $1::bigint AND m.title_id = w.title_id) THEN NULL"
		" ELSE coalesce(w.gone_at, now()) END WHERE w.follow_id = $2::bigint", 2, params, NULL, error);
}

/* ── An author ──────────────────────────────────────────────────── */

/* The facts of an author's works that a follow weighs, in the order of
 * $1. */
#define AUTHOR_WORKS_SQL \
	"SELECT t.id, t.title, coalesce(t.subtitle, ''), t.release_date::text, t.date_precision, t.compilation," \
	" t.partial_book, coalesce(b.id, 0), (SELECT string_agg(DISTINCT e.language, ',' ORDER BY e.language)" \
	"  FROM meta_book_edition e WHERE e.title_id = t.id AND e.language IS NOT NULL), " IN_LIBRARY("t") "," \
	" coalesce(t.year, 0), coalesce(w.state IN " FINAL_STATES ", false)," \
	" coalesce(t.release_date > (now() AT TIME ZONE 'UTC')::date, false)" \
	" FROM unnest($1::bigint[]) WITH ORDINALITY AS u(id, n) JOIN meta_title t ON t.id = u.id" \
	" LEFT JOIN book b ON b.title_id = t.id" \
	" LEFT JOIN book_follow_work w ON w.follow_id = $2::bigint AND w.title_id = t.id" \
	" ORDER BY u.n"

enum
{
	W_ID, W_TITLE, W_SUBTITLE, W_DATE, W_PRECISION, W_COMPILATION, W_PARTIAL, W_BOOK, W_LANGUAGES, W_LIBRARY,
	W_YEAR, W_FINAL, W_FUTURE
};

static gboolean
author_works(
	AxisBooks      *self,
	GArray         *ids,
	gint64          follow_id,
	AxisDbResult  **result,
	GError        **error
){
	g_autofree gchar *list = array_text(ids);
	g_autofree gchar *follow = int_text(follow_id);
	const gchar *params[2];

	params[0] = list;
	params[1] = follow;
	return axis_db_pool_exec(self->pool, AUTHOR_WORKS_SQL, 2, params, result, error);
}

/* What a follow of an author weighs beside the works: the author's name,
 * the profile's name and languages (two letters each; empty: any), and the
 * author's own language (the one most of the works' editions are in;
 * %NULL when none is most). */
typedef struct
{
	gchar  *author;
	gchar  *profile;
	gchar **wanted;
	gchar  *main;
} Weigh;

static void
weigh_clear(Weigh *weigh)
{
	g_clear_pointer(&weigh->author, g_free);
	g_clear_pointer(&weigh->profile, g_free);
	g_clear_pointer(&weigh->wanted, g_strfreev);
	g_clear_pointer(&weigh->main, g_free);
}

/* The two-letter codes of "eng,fre". */
static gchar **
languages_of(const gchar *list)
{
	g_auto(GStrv) codes = list != NULL && list[0] != '\0' ? g_strsplit(list, ",", -1) : NULL;
	GPtrArray *out = g_ptr_array_new();
	guint i;

	for (i = 0; codes != NULL && codes[i] != NULL; i++) {
		const gchar *two = axis_books_language_two(codes[i]);
		gboolean twice = FALSE;
		guint j;

		for (j = 0; j < out->len && !twice; j++)
			twice = g_strcmp0(g_ptr_array_index(out, j), two) == 0;
		if (two != NULL && two[0] != '\0' && !twice)
			g_ptr_array_add(out, g_strdup(two));
	}
	g_ptr_array_add(out, NULL);
	return (gchar **)g_ptr_array_free(out, FALSE);
}

static gboolean
weigh_init(
	AxisBooks     *self,
	gint64         author_id,
	gint64         profile_id,
	AxisDbResult  *works,
	Weigh         *weigh,
	GError       **error
){
	g_autofree gchar *author = int_text(author_id);
	g_autofree gchar *profile = int_text(profile_id);
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(GHashTable) votes = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	GHashTableIter iter;
	gpointer key;
	gpointer value;
	guint best = 0;
	gboolean tie = FALSE;
	const gchar *params[2];
	guint i;

	memset(weigh, 0, sizeof(*weigh));
	params[0] = author;
	params[1] = profile;
	if (!axis_db_pool_exec(self->pool, "SELECT (SELECT name FROM meta_book_author WHERE id = $1::bigint),"
	        " p.name, array_to_string(p.languages, ',') FROM book_profile p WHERE ($2::bigint = 0 AND p.built_in)"
	        " OR p.id = $2::bigint ORDER BY p.id LIMIT 1", 2, params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 0)
		return invalid(error, "there is no such format profile");
	weigh->author = g_strdup(axis_db_result_get_text(result, 0, 0) != NULL ? axis_db_result_get_text(result, 0, 0) :
		"the author");
	weigh->profile = g_strdup(axis_db_result_get_text(result, 0, 1));
	weigh->wanted = axis_books_profile_languages(self, languages_of(axis_db_result_get_text(result, 0, 2)));
	/* Each work votes once for each language its editions are in. */
	for (i = 0; i < axis_db_result_get_n_rows(works); i++) {
		g_auto(GStrv) codes = languages_of(axis_db_result_get_text(works, i, W_LANGUAGES));
		guint j;

		for (j = 0; codes[j] != NULL; j++) {
			guint n = GPOINTER_TO_UINT(g_hash_table_lookup(votes, codes[j])) + 1;

			g_hash_table_replace(votes, g_strdup(codes[j]), GUINT_TO_POINTER(n));
		}
	}
	g_hash_table_iter_init(&iter, votes);
	while (g_hash_table_iter_next(&iter, &key, &value)) {
		guint n = GPOINTER_TO_UINT(value);

		if (n > best) {
			best = n;
			tie = FALSE;
			g_free(weigh->main);
			weigh->main = g_strdup(key);
		} else if (n == best) {
			tie = TRUE;
		}
	}
	if (tie)
		g_clear_pointer(&weigh->main, g_free);
	return TRUE;
}

/* "German", "German and French". */
static gchar *
language_words(gchar **codes)
{
	GString *text = g_string_new(NULL);
	guint n = g_strv_length(codes);
	guint i;

	for (i = 0; i < n; i++) {
		const gchar *name = axis_disc_language_name(codes[i]);

		if (i > 0)
			g_string_append(text, i + 1 == n ? " and " : ", ");
		g_string_append(text, name != NULL ? name : codes[i]);
	}
	return g_string_free(text, FALSE);
}

/* A summary of a book or a guide to one, by the words of its title. */
static gboolean
summary_or_guide(
	const gchar *title,
	const gchar *subtitle
){
	static const gchar *const words[] = {
		"summary", "study guide", "workbook", "reader's guide", "readers guide", "reading guide", "a guide to",
		"analysis of", "sparknotes", "cliffsnotes", "notes on", NULL
	};
	g_autofree gchar *both = g_strdup_printf("%s %s", title != NULL ? title : "", subtitle != NULL ? subtitle : "");
	g_autofree gchar *folded = g_utf8_casefold(both, -1);
	guint i;

	for (i = 0; words[i] != NULL; i++) {
		if (strstr(folded, words[i]) != NULL)
			return TRUE;
	}
	return FALSE;
}

/* Why a work of the author is left out, or %NULL when it is taken (row
 * @i of AUTHOR_WORKS_SQL). */
static gchar *
author_reason(
	AxisDbResult *works,
	guint         i,
	const Weigh  *weigh
){
	g_auto(GStrv) codes = languages_of(axis_db_result_get_text(works, i, W_LANGUAGES));
	guint j;

	if (row_int(works, i, W_BOOK) != 0)
		return g_strdup("Axis manages it already.");
	if (row_bool(works, i, W_LIBRARY))
		return g_strdup("It is in the library already: in a Calibre library that Axis reads, or a file Axis "
			"identified in a Books folder.");
	if (row_bool(works, i, W_COMPILATION))
		return g_strdup("A compilation, such as a box set or an omnibus.");
	if (row_bool(works, i, W_PARTIAL))
		return g_strdup("A part of a book, published on its own.");
	if (summary_or_guide(axis_db_result_get_text(works, i, W_TITLE), axis_db_result_get_text(works, i, W_SUBTITLE)))
		return g_strdup("Its title says it is a summary of a book or a guide to one.");
	if (codes[0] == NULL)
		return NULL;
	if (weigh->wanted != NULL && weigh->wanted[0] != NULL) {
		g_autofree gchar *said = NULL;

		for (j = 0; codes[j] != NULL; j++) {
			if (g_strv_contains((const gchar *const *)weigh->wanted, codes[j]))
				return NULL;
		}
		said = language_words(codes);
		return g_strdup_printf("Its editions are in %s, which the format profile %s does not take.", said,
			weigh->profile);
	}
	if (weigh->main == NULL || g_strv_contains((const gchar *const *)codes, weigh->main))
		return NULL;
	{
		g_autofree gchar *said = language_words(codes);
		const gchar *main = axis_disc_language_name(weigh->main);

		return g_strdup_printf("Its editions are in %s, while most of %s's books are in %s: it is likely a "
			"translation.", said, weigh->author, main != NULL ? main : weigh->main);
	}
}

/* When the work's first publication (row @i) is, against the day @day
 * ("YYYY-MM-DD") of the follow, at the date's precision. */
typedef enum
{
	WHEN_BEFORE,	/* known to be before the day */
	WHEN_FROM,	/* known to be on the day or after it */
	WHEN_UNKNOWN	/* no date, or one that does not say (a year, or a month, of the day's own) */
} When;

static When
when_of(
	AxisDbResult *works,
	guint         i,
	const gchar  *day
){
	const gchar *date = axis_db_result_get_text(works, i, W_DATE);
	const gchar *precision = axis_db_result_get_text(works, i, W_PRECISION);
	gsize n = 10;
	gint cmp;

	if (date == NULL || strlen(date) != 10 || day == NULL || strlen(day) != 10)
		return WHEN_UNKNOWN;
	if (g_strcmp0(precision, "year") == 0)
		n = 4;
	else if (g_strcmp0(precision, "month") == 0)
		n = 7;
	cmp = strncmp(date, day, n);
	if (cmp < 0)
		return WHEN_BEFORE;
	if (cmp > 0 || n == 10)
		return WHEN_FROM;
	return WHEN_UNKNOWN;
}

static const gchar waiting_reason[] = "Hardcover does not yet say when it is first published; Axis adds it once that "
	"is known to be on or after the day the follow began.";

/* What the author's follow takes of the works @ids (Hardcover's list, as
 * stored): each work it has no final record of that is first published on
 * or after the day of the follow, and is not left out; one whose date does
 * not yet say waits for it.  A list with no work at all while the follow
 * met some is a failed read that changes nothing: Hardcover may have merged
 * the author into another. */
static gboolean
apply_author(
	AxisBooks     *self,
	const Follow  *follow,
	GArray        *ids,
	gboolean       complete,
	const gchar   *user,
	guint         *added,
	GError       **error
){
	g_autoptr(AxisDbResult) works = NULL;
	Others others = { NULL };
	Weigh weigh;
	gboolean ok = TRUE;
	guint i;

	if (ids == NULL || ids->len == 0) {
		g_autofree gchar *id = int_text(follow->id);
		g_autoptr(AxisDbResult) met = NULL;
		const gchar *params[1];

		params[0] = id;
		if (!axis_db_pool_exec(self->pool, "SELECT EXISTS (SELECT 1 FROM book_follow_work WHERE follow_id ="
		        " $1::bigint)", 1, params, &met, error))
			return FALSE;
		if (row_bool(met, 0, 0)) {
			g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_NOT_FOUND, "Hardcover lists no book of the author "
				"%s now, though it listed some before. It may have merged the author into another: if it did, follow "
				"that author and stop following this one", follow->name);
			return FALSE;
		}
		return TRUE;
	}
	if (!author_works(self, ids, follow->id, &works, error) ||
	    !weigh_init(self, follow->target_id, follow->profile_id, works, &weigh, error))
		return FALSE;
	for (i = 0; ok && i < axis_db_result_get_n_rows(works); i++) {
		gint64 title = row_int(works, i, W_ID);
		When when = when_of(works, i, follow->followed_day);
		g_autofree gchar *reason = NULL;

		if (row_bool(works, i, W_FINAL))
			continue;
		if (row_int(works, i, W_BOOK) != 0)
			ok = record_work(self, follow->id, title, "managed", NULL, error);
		else if (when == WHEN_BEFORE)
			ok = record_work(self, follow->id, title, "before", "First published before the follow began.", error);
		else if ((reason = author_reason(works, i, &weigh)) != NULL)
			ok = record_work(self, follow->id, title, "skipped", reason, error);
		else if (when == WHEN_UNKNOWN)
			ok = record_work(self, follow->id, title, "waiting", waiting_reason, error);
		else
			ok = take_checked(self, follow, &others, title, user, added, error);
	}
	weigh_clear(&weigh);
	others_clear(&others);
	if (!ok)
		return FALSE;
	/* Hardcover's whole list was read: a work it no longer lists is gone
	 * from it, and stays managed.  A list that was cut marks nothing. */
	if (complete) {
		g_autofree gchar *list = array_text(ids);
		g_autofree gchar *id = int_text(follow->id);
		const gchar *params[2];

		params[0] = list;
		params[1] = id;
		return axis_db_pool_exec(self->pool, "UPDATE book_follow_work SET gone_at = CASE WHEN title_id ="
			" ANY ($1::bigint[]) THEN NULL ELSE coalesce(gone_at, now()) END WHERE follow_id = $2::bigint", 2, params,
			NULL, error);
	}
	return TRUE;
}

/* The start of a follow of an author, with the works @ids: "Only new
 * books" takes nothing now and records the works there are, each first
 * published before the day of the follow as 'before', each whose date does
 * not yet say as 'waiting' (one first published from that day on is not
 * recorded: the refresh adds it); "All books" adds the works a person left
 * ticked (@picked), and records the rest as left unticked, with the reason
 * Axis unticked it, if any.  A work recorded finally before (a start cut
 * short and finished now) stays as it is. */
static gboolean
start_author(
	AxisBooks     *self,
	const Follow  *follow,
	GArray        *ids,
	GArray        *picked,
	const gchar   *user,
	guint         *added,
	GError       **error
){
	g_autoptr(AxisDbResult) works = NULL;
	Others others = { NULL };
	Weigh weigh;
	gboolean ok = TRUE;
	guint i;

	if (!author_works(self, ids, follow->id, &works, error) ||
	    !weigh_init(self, follow->target_id, follow->profile_id, works, &weigh, error))
		return FALSE;
	for (i = 0; ok && i < axis_db_result_get_n_rows(works); i++) {
		gint64 title = row_int(works, i, W_ID);
		When when = when_of(works, i, follow->followed_day);

		if (row_bool(works, i, W_FINAL))
			continue;
		if (row_int(works, i, W_BOOK) != 0) {
			ok = record_work(self, follow->id, title, "managed", NULL, error);
		} else if (follow->all && has_id(picked, title)) {
			/* A person's choice: taken, whatever Axis would have said. */
			ok = take_work(self, follow, title, user, added, error);
		} else if (follow->all) {
			g_autofree gchar *reason = author_reason(works, i, &weigh);

			if (reason == NULL)
				ok = not_again(self, &others, title, &reason, error);
			ok = ok && record_work(self, follow->id, title, "unticked", reason, error);
		} else if (when == WHEN_BEFORE) {
			ok = record_work(self, follow->id, title, "before", "Listed before the follow began.", error);
		} else if (when == WHEN_UNKNOWN) {
			ok = record_work(self, follow->id, title, "waiting", waiting_reason, error);
		}
	}
	weigh_clear(&weigh);
	others_clear(&others);
	return ok;
}

/* The works the store credits to the author @author_id as their author,
 * among @ids. */
static gboolean
credited(
	AxisBooks  *self,
	gint64      author_id,
	GArray     *ids,
	GArray    **out,
	GError    **error
){
	g_autofree gchar *author = int_text(author_id);
	g_autofree gchar *list = array_text(ids);
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[2];
	guint i;

	*out = g_array_new(FALSE, FALSE, sizeof(gint64));
	params[0] = author;
	params[1] = list;
	if (!axis_db_pool_exec(self->pool, "SELECT u.id FROM unnest($2::bigint[]) WITH ORDINALITY AS u(id, n)"
	        " WHERE EXISTS (SELECT 1 FROM meta_book_credit c JOIN meta_title t ON t.id = c.title_id"
	        "  WHERE c.title_id = u.id AND c.author_id = $1::bigint AND c.role = 'author' AND t.kind = 'book')"
	        " ORDER BY u.n", 2, params, &result, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		gint64 id = row_int(result, i, 0);

		if (!has_id(*out, id))
			g_array_append_val(*out, id);
	}
	return TRUE;
}

/* ── Starting, ending, reading again ────────────────────────────── */

/* Hardcover's key of the series or author @id, its name, and its follow
 * (0 for none) and whether that follow's start finished. */
static gboolean
target_of(
	AxisBooks             *self,
	AxisBooksFollowKind    kind,
	gint64                 id,
	gchar                **name,
	gchar                **key,
	gint64                *follow_id,
	gboolean              *started,
	GError               **error
){
	g_autofree gchar *id_text = int_text(id);
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[1];

	*name = NULL;
	*key = NULL;
	*follow_id = 0;
	*started = FALSE;
	params[0] = id_text;
	if (!axis_db_pool_exec(self->pool, kind == AXIS_BOOKS_FOLLOW_SERIES ?
	        "SELECT s.name, (SELECT k.value FROM meta_book_series_key k WHERE k.series_id = s.id AND k.scheme = '"
	        PROVIDER "' ORDER BY k.value LIMIT 1), coalesce(f.id, 0), f.started_at IS NOT NULL"
	        " FROM meta_book_series s LEFT JOIN book_follow f ON f.series_id = s.id WHERE s.id = $1::bigint" :
	        "SELECT a.name, (SELECT k.value FROM meta_book_author_key k WHERE k.author_id = a.id AND k.scheme = '"
	        PROVIDER "' ORDER BY k.value LIMIT 1), coalesce(f.id, 0), f.started_at IS NOT NULL"
	        " FROM meta_book_author a LEFT JOIN book_follow f ON f.author_id = a.id WHERE a.id = $1::bigint", 1, params,
	        &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 0) {
		g_set_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND, "there is no such %s", kind_word(kind));
		return FALSE;
	}
	*name = g_strdup(axis_db_result_get_text(result, 0, 0));
	*key = g_strdup(axis_db_result_get_text(result, 0, 1));
	*follow_id = row_int(result, 0, 2);
	*started = row_bool(result, 0, 3);
	return TRUE;
}

static gboolean
refresh_follow(
	AxisBooks     *self,
	gint64         follow_id,
	gint64         share,
	const gchar   *user,
	GCancellable  *cancellable,
	guint         *added,
	GError       **error
);

static gboolean
note_read(
	AxisBooks  *self,
	gint64      follow_id,
	GError    **error
);

gboolean
axis_books_follow_start(
	AxisBooks                  *self,
	const AxisBooksFollowSpec  *spec,
	const gchar                *user,
	gint64                     *follow_id,
	guint                      *added,
	GError                    **error
){
	g_autofree gchar *name = NULL;
	g_autofree gchar *key = NULL;
	g_autofree gchar *target = NULL;
	g_autofree gchar *profile = NULL;
	g_autofree gchar *root = NULL;
	g_autofree gchar *who = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *listed = NULL;
	g_autofree gchar *picked = NULL;
	g_autoptr(GArray) ids = NULL;
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(Follow) follow = NULL;
	const gchar *params[10];
	gint64 existing = 0;
	gboolean started = FALSE;
	gint64 profile_id = 0;
	gint64 stored = 0;
	gboolean whole = FALSE;
	AxisDbConn *conn;
	gboolean ok;

	g_return_val_if_fail(self != NULL && spec != NULL && follow_id != NULL && added != NULL, FALSE);

	*follow_id = 0;
	*added = 0;
	if (!target_of(self, spec->kind, spec->target_id, &name, &key, &existing, &started, error))
		return FALSE;
	if (existing != 0 && started) {
		g_set_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_EXISTS, "the %s %s is followed already",
			kind_word(spec->kind), name);
		return FALSE;
	}
	/* Followed, its start cut short: finished now, as it was chosen. */
	if (existing != 0) {
		*follow_id = existing;
		return refresh_follow(self, existing, 0, user, NULL, added, error);
	}
	if (key == NULL) {
		g_set_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID, "Hardcover does not know the %s %s by a key "
			"of its own, so Axis cannot follow it", kind_word(spec->kind), name);
		return FALSE;
	}
	/* The choices, as an add checks them. */
	profile = int_text(spec->profile_id);
	root = int_text(spec->root_id);
	params[0] = profile;
	params[1] = root;
	if (!axis_db_pool_exec(self->pool, "SELECT (SELECT id FROM book_profile WHERE ($1::bigint = 0 AND built_in)"
	        "  OR id = $1::bigint ORDER BY id LIMIT 1),"
	        " $2::bigint = 0 OR EXISTS (SELECT 1 FROM library_root WHERE id = $2::bigint AND media_type = 'books'"
	        "  AND mode IN ('keep', 'handover'))", 2, params, &result, error))
		return FALSE;
	if (!axis_db_result_get_int64(result, 0, 0, &profile_id) || profile_id <= 0)
		return invalid(error, "there is no such format profile");
	if (!row_bool(result, 0, 1))
		return invalid(error, "that is not a library folder for Books");
	g_clear_pointer(&result, axis_db_result_free);

	/* Hardcover, now: a person's question.  "All books" was asked in the
	 * review; what the person confirms is read from the store. */
	if (spec->kind == AXIS_BOOKS_FOLLOW_SERIES) {
		if (!axis_meta_fetch_series_works(self->meta, PROVIDER, key, 0, NULL, &stored, &whole, error))
			return FALSE;
	} else if (!spec->all) {
		if (!axis_meta_fetch_author_works(self->meta, PROVIDER, key, 0, NULL, &ids, NULL, error))
			return FALSE;
	} else if (!credited(self, spec->target_id, spec->listed, &ids, error)) {
		return FALSE;
	}
	if (spec->kind == AXIS_BOOKS_FOLLOW_AUTHOR && spec->all) {
		guint i;

		for (i = 0; spec->picked != NULL && i < spec->picked->len; i++) {
			if (!has_id(ids, g_array_index(spec->picked, gint64, i)))
				return invalid(error, "a book ticked is not one of the author's that the list showed");
		}
		if (ids->len > 1000)
			return invalid(error, "the list of books sent is longer than any list Axis shows");
		listed = array_text(ids);
		picked = array_text(spec->picked);
	}

	g_free(profile);
	profile = int_text(profile_id);
	target = int_text(spec->target_id);
	who = user != NULL && user[0] != '\0' && strlen(user) <= 200 && g_utf8_validate(user, -1, NULL) ?
		g_strdup(user) : NULL;
	params[0] = kind_word(spec->kind);
	params[1] = target;
	params[2] = name;
	params[3] = spec->kind == AXIS_BOOKS_FOLLOW_AUTHOR ? (spec->all ? "all" : "new") : NULL;
	params[4] = spec->kind == AXIS_BOOKS_FOLLOW_SERIES && !spec->main_only ? "false" : "true";
	params[5] = profile;
	params[6] = root;
	params[7] = who;
	params[8] = listed;
	params[9] = picked;
	if (spec->kind == AXIS_BOOKS_FOLLOW_SERIES)
		text = g_strdup_printf("Followed the series: Axis adds %s of its books it does not manage, with the format "
			"profile of the follow, now and as Hardcover lists more.", spec->main_only ? "the main ones" : "every one");
	else
		text = g_strdup_printf("Followed the author with %s: Axis adds the books first published from today on%s.",
			spec->all ? "all books" : "only new books", spec->all ? ", and the ones ticked in the list" : "");
	/* The follow, the person's choice and its line of History, in one
	 * transaction, before anything is added: a start cut short is finished
	 * as chosen (refresh_follow()), and is read by the refresh after
	 * START_GRACE should nothing else finish it. */
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, error) &&
		axis_db_conn_exec(conn, "INSERT INTO book_follow (kind, series_id, author_id, name, mode, main_only,"
			" profile_id, root_id, followed_by, next_refresh_at, pending_listed, pending_picked) VALUES ($1,"
			" CASE WHEN $1 = 'series' THEN $2::bigint END, CASE WHEN $1 = 'author' THEN $2::bigint END, $3, $4,"
			" $5::boolean, $6::bigint, nullif($7::bigint, 0), $8, now() + " START_GRACE ", $9::bigint[],"
			" $10::bigint[]) ON CONFLICT DO NOTHING RETURNING id", 10, params, &result, error);
	if (ok && axis_db_result_get_n_rows(result) == 0) {
		axis_db_conn_rollback(conn, NULL);
		axis_db_pool_release(self->pool, conn);
		g_set_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_EXISTS, "the %s %s is followed already",
			kind_word(spec->kind), name);
		return FALSE;
	}
	if (ok) {
		*follow_id = row_int(result, 0, 0);
		ok = axis_books_store_event(conn, 0, 0, name, "followed", text, user, 0, 0, error) &&
			axis_db_conn_commit(conn, error);
	}
	if (!ok) {
		axis_db_conn_rollback(conn, NULL);
		*follow_id = 0;
	}
	axis_db_pool_release(self->pool, conn);
	if (!ok)
		return FALSE;
	/* The start: what the follow takes now.  A failure leaves the follow
	 * with its start to be finished (*@follow_id set). */
	follow = load_follow(self, *follow_id, error);
	if (follow == NULL)
		return FALSE;
	if (spec->kind == AXIS_BOOKS_FOLLOW_SERIES)
		ok = apply_series(self, follow, whole, user, added, error);
	else
		ok = start_author(self, follow, ids, follow->picked, user, added, error);
	return ok && note_read(self, follow->id, error);
}

gboolean
axis_books_follow_remove(
	AxisBooks    *self,
	gint64        follow_id,
	gboolean      remove_books,
	const gchar  *user,
	guint        *removed,
	GError      **error
){
	g_autoptr(Follow) follow = load_follow(self, follow_id, error);
	g_autofree gchar *id = int_text(follow_id);
	g_autofree gchar *text = NULL;
	const gchar *params[1];
	guint gone = 0;
	AxisDbConn *conn;
	gboolean ok;

	if (removed != NULL)
		*removed = 0;
	if (follow == NULL)
		return FALSE;
	params[0] = id;
	if (remove_books) {
		g_autoptr(AxisDbResult) books = NULL;
		g_autofree gchar *why = g_strdup_printf("Removed with the end of the follow of the %s %s: it had no file, "
			"nothing handed over and no download, search or import under way.", kind_word(follow->kind),
			follow->name);
		guint i;

		/* The books it added that no other follow met: one that another
		 * follow met stays, as that follow's. */
		if (!axis_db_pool_exec(self->pool, "SELECT b.id FROM book b WHERE b.follow_id = $1::bigint"
		        " AND NOT EXISTS (SELECT 1 FROM book_follow_work w WHERE w.title_id = b.title_id"
		        "  AND w.follow_id <> $1::bigint) ORDER BY b.id", 1, params, &books, error))
			return FALSE;
		for (i = 0; i < axis_db_result_get_n_rows(books); i++) {
			gboolean bare = FALSE;

			if (!axis_books_remove_bare(self, row_int(books, i, 0), user, why, &bare, error))
				return FALSE;
			if (bare)
				gone++;
		}
	}
	text = remove_books ? g_strdup_printf("Stopped following the %s, and removed %u book%s it added that had no "
		"file; the others stay in Books.", kind_word(follow->kind), gone, gone == 1 ? "" : "s") :
		g_strdup_printf("Stopped following the %s; the books it added stay in Books.", kind_word(follow->kind));
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, error) &&
		axis_books_store_event(conn, 0, 0, follow->name, "unfollowed", text, user, 0, 0, error) &&
		axis_db_conn_exec(conn, "DELETE FROM book_follow WHERE id = $1::bigint", 1, params, NULL, error) &&
		axis_db_conn_commit(conn, error);
	if (!ok)
		axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	if (ok && removed != NULL)
		*removed = gone;
	return ok;
}

/* The follow read, and when it is read next; its start, if it was not
 * finished, finished. */
static gboolean
note_read(
	AxisBooks  *self,
	gint64      follow_id,
	GError    **error
){
	gint64 every = MAX(setting_of(self, AXIS_BOOKS_SETTING_REFRESH_FOLLOWS, TRUE, DEFAULT_EVERY_S), 3600);
	g_autofree gchar *id = int_text(follow_id);
	g_autofree gchar *after = int_text(every);
	const gchar *params[2];

	params[0] = id;
	params[1] = after;
	return axis_db_pool_exec(self->pool, "UPDATE book_follow SET refreshed_at = now(), next_refresh_at = now()"
		" + make_interval(secs => $2::bigint), failures = 0, failed_at = NULL, tried_at = NULL, last_error = NULL,"
		" started_at = coalesce(started_at, now()), pending_listed = NULL, pending_picked = NULL"
		" WHERE id = $1::bigint", 2, params, NULL, error);
}

/*
 * A failed read, noted on the follow, which is read again in a quarter of
 * the refresh's time, at least an hour.  A failure that is the follow's own
 * (@counted: its series or author not found, its key gone) counts towards
 * the notice at once.  Any other (no sign-in, Hardcover switched off, down,
 * or an answer that cannot be read) may be Hardcover's for every follow,
 * which the Book details page says once: the refresh counts it only when
 * another follow was read in the same run (count_failures()), so that one
 * cause is not a notice of every follow.  The words are kept either way,
 * for the follow's card.
 */
static void
note_failure(
	AxisBooks    *self,
	gint64        follow_id,
	const gchar  *problem,
	gboolean      counted
){
	gint64 every = MAX(setting_of(self, AXIS_BOOKS_SETTING_REFRESH_FOLLOWS, TRUE, DEFAULT_EVERY_S), 3600);
	g_autofree gchar *id = int_text(follow_id);
	g_autofree gchar *after = int_text(MAX(every / 4, 3600));
	g_autofree gchar *said = g_utf8_substring(problem, 0, MIN(g_utf8_strlen(problem, -1), 900));
	const gchar *params[4];

	params[0] = id;
	params[1] = after;
	params[2] = said;
	params[3] = counted ? "1" : "0";
	if (!axis_db_pool_exec(self->pool, "UPDATE book_follow SET next_refresh_at = now() + make_interval(secs =>"
	        " $2::bigint), tried_at = now(), last_error = $3, failures = failures + $4::integer,"
	        " failed_at = CASE WHEN $4::integer > 0 THEN coalesce(failed_at, now()) ELSE failed_at END"
	        " WHERE id = $1::bigint", 4, params, NULL, NULL))
		g_warning("books: the failed read of the follow %" G_GINT64_FORMAT " could not be noted", follow_id);
}

/* The follows @ids failed for a cause that is not their own while another
 * follow was read in the same run: each counts towards its notice. */
static void
count_failures(
	AxisBooks *self,
	GArray    *ids
){
	g_autofree gchar *list = array_text(ids);
	const gchar *params[1];

	params[0] = list;
	if (!axis_db_pool_exec(self->pool, "UPDATE book_follow SET failures = failures + 1, failed_at ="
	        " coalesce(failed_at, now()) WHERE id = ANY ($1::bigint[])", 1, params, NULL, NULL))
		g_warning("books: the failed reads of %u follows could not be counted", ids->len);
}

/* Whether @error is the follow's own failure (note_failure()). */
static gboolean
own_failure(const GError *error)
{
	return g_error_matches(error, AXIS_META_ERROR, AXIS_META_ERROR_NOT_FOUND) ||
		g_error_matches(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID);
}

/*
 * Reads the follow @follow_id again with the share @share (0: a person's
 * question) and takes what is new; a start that was cut short is finished
 * as it was chosen.  A failure is noted on the follow (note_failure()), but
 * not a share or a day used up, a stop, nor a follow that has ended
 * meanwhile.
 */
static gboolean
refresh_follow(
	AxisBooks     *self,
	gint64         follow_id,
	gint64         share,
	const gchar   *user,
	GCancellable  *cancellable,
	guint         *added,
	GError       **error
){
	g_autoptr(Follow) follow = load_follow(self, follow_id, error);
	g_autoptr(GArray) ids = NULL;
	g_autoptr(GError) local = NULL;
	gboolean complete = FALSE;
	gint64 stored = 0;
	gboolean ok;

	*added = 0;
	if (follow == NULL)
		return FALSE;
	if (follow->key == NULL) {
		g_set_error(&local, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID, "Hardcover no longer knows the %s by a key",
			kind_word(follow->kind));
		ok = FALSE;
	} else if (follow->kind == AXIS_BOOKS_FOLLOW_SERIES) {
		ok = axis_meta_fetch_series_works(self->meta, PROVIDER, follow->key, share, cancellable, &stored, &complete,
			&local) && apply_series(self, follow, complete, user, added, &local);
		if (!ok && g_error_matches(local, AXIS_META_ERROR, AXIS_META_ERROR_NOT_FOUND)) {
			g_clear_error(&local);
			g_set_error(&local, AXIS_META_ERROR, AXIS_META_ERROR_NOT_FOUND, "Hardcover lists no book in the series %s "
				"now. It may have merged the series into another: if it did, follow that series and stop following "
				"this one", follow->name);
		}
	} else if (!follow->started && follow->all) {
		/* "All books", its start cut short: the works the person saw. */
		ok = credited(self, follow->target_id, follow->listed, &ids, &local) &&
			start_author(self, follow, ids, follow->picked, user, added, &local);
	} else if (!follow->started) {
		ok = axis_meta_fetch_author_works(self->meta, PROVIDER, follow->key, share, cancellable, &ids, NULL, &local) &&
			start_author(self, follow, ids, NULL, user, added, &local);
	} else {
		ok = axis_meta_fetch_author_works(self->meta, PROVIDER, follow->key, share, cancellable, &ids, &complete,
			&local) && apply_author(self, follow, ids, complete, user, added, &local);
	}
	if (ok)
		return note_read(self, follow->id, error);
	if (!g_error_matches(local, AXIS_META_ERROR, AXIS_META_ERROR_RATE_LIMITED) &&
	    !g_error_matches(local, AXIS_META_ERROR, AXIS_META_ERROR_CANCELLED) &&
	    !g_error_matches(local, G_IO_ERROR, G_IO_ERROR_CANCELLED) && follow_exists(self, follow->id)) {
		g_autofree gchar *problem = g_strdup_printf("%c%s%s", g_ascii_toupper(local->message[0]), local->message + 1,
			g_str_has_suffix(local->message, ".") ? "" : ".");

		note_failure(self, follow->id, problem, own_failure(local));
	}
	g_propagate_error(error, g_steal_pointer(&local));
	return FALSE;
}

gboolean
axis_books_follow_refresh_now(
	AxisBooks    *self,
	gint64        follow_id,
	const gchar  *user,
	guint        *added,
	GError      **error
){
	guint got = 0;
	gboolean ok = refresh_follow(self, follow_id, 0, user, NULL, &got, error);

	if (added != NULL)
		*added = got;
	return ok;
}

/* ── The refresh ────────────────────────────────────────────────── */

G_LOCK_DEFINE_STATIC(test_budget);
static gint64 test_budget_us = -1;

void
axis_books_follows_test_budget(gint64 budget_us)
{
	G_LOCK(test_budget);
	test_budget_us = budget_us;
	G_UNLOCK(test_budget);
}

static gint64
run_budget_us(void)
{
	gint64 budget;

	G_LOCK(test_budget);
	budget = test_budget_us;
	G_UNLOCK(test_budget);
	return budget >= 0 ? budget : AXIS_BOOKS_FOLLOWS_RUN_BUDGET_S * G_USEC_PER_SEC;
}

/* The follow @id waits for the next UTC day, when the share is new. */
static void
wait_next_day(
	AxisBooks *self,
	gint64     id
){
	g_autofree gchar *id_text = int_text(id);
	const gchar *params[1];

	params[0] = id_text;
	if (!axis_db_pool_exec(self->pool, "UPDATE book_follow SET next_refresh_at = (date_trunc('day', now() AT TIME ZONE"
	        " 'UTC') + interval '1 day') AT TIME ZONE 'UTC' WHERE id = $1::bigint", 1, params, NULL, NULL))
		g_warning("books: the follow %" G_GINT64_FORMAT " could not be set to wait for the next day", id);
}

gboolean
axis_books_follows_refresh(
	AxisBooks               *self,
	GCancellable            *cancellable,
	AxisBooksFollowsReport  *report,
	GError                 **error
){
	gint64 share = MAX(setting_of(self, AXIS_BOOKS_SETTING_PROVIDER_BUDGET, FALSE, DEFAULT_SHARE), 1);
	gint64 started = g_get_monotonic_time();
	gint64 budget = run_budget_us();
	g_autoptr(AxisDbResult) due = NULL;
	g_autoptr(GArray) uncounted = g_array_new(FALSE, FALSE, sizeof(gint64));
	guint n;
	guint i;

	memset(report, 0, sizeof(*report));
	if (!axis_db_pool_exec(self->pool, "SELECT id FROM book_follow WHERE next_refresh_at <= now()"
	        " ORDER BY next_refresh_at, id LIMIT " G_STRINGIFY(RUN_FOLLOWS), 0, NULL, &due, error))
		return FALSE;
	n = axis_db_result_get_n_rows(due);
	for (i = 0; i < n; i++) {
		g_autoptr(GError) local = NULL;
		gint64 id = row_int(due, i, 0);
		gint64 before;
		guint added = 0;

		if (g_cancellable_is_cancelled(cancellable))
			break;
		/* The run's time used up: the next run goes on. */
		if (i > 0 && g_get_monotonic_time() - started >= budget) {
			report->left = n - i;
			g_info("books: %u followed series and authors are left to the next run", report->left);
			break;
		}
		before = axis_meta_signin_share_used(self->meta, PROVIDER);
		if (refresh_follow(self, id, share, NULL, cancellable, &added, &local)) {
			report->refreshed++;
			report->added += added;
			continue;
		}
		if (g_error_matches(local, AXIS_META_ERROR, AXIS_META_ERROR_RATE_LIMITED)) {
			/* It asked, then the share ran out: it needed more than was
			 * left, and waits for the next UTC day, behind the follows that
			 * were not read; the others go on, which read only if any is
			 * left. */
			if (axis_meta_signin_share_used(self->meta, PROVIDER) > before) {
				wait_next_day(self, id);
				report->waiting++;
				g_info("books: the follow %" G_GINT64_FORMAT " needs more of today's share than was left, and waits "
					"for the next day: %s", id, local->message);
				continue;
			}
			/* Nothing was asked: the share or the day is used up, and the
			 * follows left wait, still due. */
			report->waiting += n - i;
			g_info("books: %u followed series and authors wait for the next day: %s", n - i, local->message);
			break;
		}
		if (g_error_matches(local, AXIS_META_ERROR, AXIS_META_ERROR_CANCELLED) ||
		    g_error_matches(local, G_IO_ERROR, G_IO_ERROR_CANCELLED))
			break;
		/* Ended while it was read: nothing to say of it. */
		if (!follow_exists(self, id))
			continue;
		report->failed++;
		if (!own_failure(local))
			g_array_append_val(uncounted, id);
		g_info("books: the follow %" G_GINT64_FORMAT " could not be read: %s", id, local->message);
	}
	/* Hardcover answered another follow: those failures were their own. */
	if (report->refreshed > 0 && uncounted->len > 0)
		count_failures(self, uncounted);
	return TRUE;
}

/* ── What pages show ────────────────────────────────────────────── */

gboolean
axis_books_author_review(
	AxisBooks    *self,
	gint64        author_id,
	gint64        profile_id,
	gchar       **name,
	GPtrArray   **works_out,
	GError      **error
){
	g_autofree gchar *key = NULL;
	g_autoptr(GArray) ids = NULL;
	g_autoptr(AxisDbResult) works = NULL;
	g_autoptr(GPtrArray) out = NULL;
	Others others = { NULL };
	gint64 followed = 0;
	gboolean started = FALSE;
	gboolean ok = TRUE;
	Weigh weigh;
	guint i;

	*name = NULL;
	*works_out = NULL;
	if (!target_of(self, AXIS_BOOKS_FOLLOW_AUTHOR, author_id, name, &key, &followed, &started, error))
		return FALSE;
	if (followed != 0) {
		g_set_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_EXISTS, "the author %s is followed already", *name);
		return FALSE;
	}
	if (key == NULL) {
		g_set_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID, "Hardcover does not know the author %s by a "
			"key of its own, so Axis cannot follow them", *name);
		return FALSE;
	}
	if (!axis_meta_fetch_author_works(self->meta, PROVIDER, key, 0, NULL, &ids, NULL, error) ||
	    !author_works(self, ids, 0, &works, error) ||
	    !weigh_init(self, author_id, profile_id, works, &weigh, error))
		return FALSE;
	out = g_ptr_array_new_with_free_func((GDestroyNotify)axis_books_follow_work_free);
	for (i = 0; ok && i < axis_db_result_get_n_rows(works); i++) {
		AxisBooksFollowWork *work = g_new0(AxisBooksFollowWork, 1);

		work->title_id = row_int(works, i, W_ID);
		work->title = g_strdup(axis_db_result_get_text(works, i, W_TITLE));
		work->year = (gint)row_int(works, i, W_YEAR);
		work->future = row_bool(works, i, W_FUTURE);
		work->book_id = row_int(works, i, W_BOOK);
		work->reason = author_reason(works, i, &weigh);
		/* One a person removed, or the same book as another: unticked. */
		if (work->reason == NULL)
			ok = not_again(self, &others, work->title_id, &work->reason, error);
		g_ptr_array_add(out, work);
	}
	weigh_clear(&weigh);
	others_clear(&others);
	if (!ok)
		return FALSE;
	*works_out = g_steal_pointer(&out);
	return TRUE;
}

/* The states of the managed books, by id. */
static GHashTable *
book_states(
	AxisBooks  *self,
	GError    **error
){
	g_autoptr(GPtrArray) facts = NULL;
	GHashTable *states;
	guint i;

	if (!axis_books_list(self, NULL, &facts, error))
		return NULL;
	states = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, NULL);
	for (i = 0; i < facts->len; i++) {
		const AxisBookFacts *book = g_ptr_array_index(facts, i);
		gint64 *key = g_new(gint64, 1);

		*key = book->id;
		g_hash_table_insert(states, key, GINT_TO_POINTER((gint)axis_book_derive(book, NULL) + 1));
	}
	return states;
}

static gboolean
load_works(
	AxisBooks            *self,
	AxisBooksFollowInfo  *info,
	GHashTable           *states,
	GError              **error
){
	g_autofree gchar *id = int_text(info->id);
	g_autofree gchar *target = int_text(info->target_id);
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[2];
	guint i;

	params[0] = id;
	params[1] = target;
	if (info->kind == AXIS_BOOKS_FOLLOW_SERIES) {
		if (!axis_db_pool_exec(self->pool, "SELECT t.id, t.title, coalesce(t.year, 0),"
		        " coalesce(t.release_date > (now() AT TIME ZONE 'UTC')::date, false), m.position, coalesce(b.id, 0),"
		        " w.state, w.reason, w.gone_at IS NOT NULL OR m.title_id IS NULL, b.id IS NULL AND " REMOVED("t.id")
		        " FROM (SELECT title_id FROM meta_book_series_member WHERE series_id = $2::bigint"
		        "  UNION SELECT title_id FROM book_follow_work WHERE follow_id = $1::bigint) x"
		        " JOIN meta_title t ON t.id = x.title_id"
		        " LEFT JOIN meta_book_series_member m ON m.series_id = $2::bigint AND m.title_id = t.id"
		        " LEFT JOIN book b ON b.title_id = t.id"
		        " LEFT JOIN book_follow_work w ON w.follow_id = $1::bigint AND w.title_id = t.id"
		        " ORDER BY m.sort_key NULLS LAST, m.main DESC, t.id LIMIT " G_STRINGIFY(AXIS_BOOKS_FOLLOW_WORKS_SHOWN), 2,
		        params, &result, error))
			return FALSE;
	} else {
		g_autoptr(AxisDbResult) earlier = NULL;

		if (!axis_db_pool_exec(self->pool, "SELECT t.id, t.title, coalesce(t.year, 0),"
		        " coalesce(t.release_date > (now() AT TIME ZONE 'UTC')::date, false), NULL, coalesce(b.id, 0),"
		        " w.state, w.reason, w.gone_at IS NOT NULL, b.id IS NULL AND " REMOVED("t.id")
		        " FROM book_follow_work w JOIN meta_title t ON t.id = w.title_id LEFT JOIN book b ON b.title_id = t.id"
		        " WHERE w.follow_id = $1::bigint AND (w.state <> 'before' OR b.id IS NOT NULL)"
		        " ORDER BY t.release_date DESC NULLS FIRST, t.id LIMIT " G_STRINGIFY(AXIS_BOOKS_FOLLOW_WORKS_SHOWN), 1,
		        params, &result, error) ||
		    !axis_db_pool_exec(self->pool, "SELECT count(*) FROM book_follow_work w WHERE w.follow_id = $1::bigint"
		        " AND w.state = 'before' AND NOT EXISTS (SELECT 1 FROM book b WHERE b.title_id = w.title_id)", 1, params,
		        &earlier, error))
			return FALSE;
		info->earlier = (guint)row_int(earlier, 0, 0);
	}
	info->works = g_ptr_array_new_with_free_func((GDestroyNotify)axis_books_follow_work_free);
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		AxisBooksFollowWork *work = g_new0(AxisBooksFollowWork, 1);
		gint64 book = row_int(result, i, 5);

		work->title_id = row_int(result, i, 0);
		work->title = g_strdup(axis_db_result_get_text(result, i, 1));
		work->year = (gint)row_int(result, i, 2);
		work->future = row_bool(result, i, 3);
		work->position = g_strdup(axis_db_result_get_text(result, i, 4));
		work->book_id = book;
		work->state = g_strdup(axis_db_result_get_text(result, i, 6));
		work->reason = g_strdup(axis_db_result_get_text(result, i, 7));
		work->gone = row_bool(result, i, 8);
		work->removed = row_bool(result, i, 9);
		if (book != 0 && states != NULL) {
			gint state = GPOINTER_TO_INT(g_hash_table_lookup(states, &book));

			work->book_state = state > 0 ? (AxisBookState)(state - 1) : AXIS_BOOK_WANTED;
		}
		g_ptr_array_add(info->works, work);
	}
	return TRUE;
}

/* The facts of a follow that its card shows, in the order info_from()
 * reads them. */
#define INFO_SQL \
	"SELECT f.id, coalesce(f.series_id, f.author_id), f.name, f.mode = 'all', f.main_only, p.name, r.name," \
	" f.followed_by, " EPOCH_US("f.followed_at") ", " EPOCH_US("f.refreshed_at") ", " EPOCH_US("f.next_refresh_at") "," \
	" f.failures, f.last_error, f.started_at IS NOT NULL, f.kind" \
	" FROM book_follow f JOIN book_profile p ON p.id = f.profile_id LEFT JOIN library_root r ON r.id = f.root_id"

static AxisBooksFollowInfo *
info_from(
	AxisDbResult *result,
	guint         i
){
	AxisBooksFollowInfo *info = g_new0(AxisBooksFollowInfo, 1);

	info->id = row_int(result, i, 0);
	info->kind = g_strcmp0(axis_db_result_get_text(result, i, 14), "series") == 0 ? AXIS_BOOKS_FOLLOW_SERIES :
		AXIS_BOOKS_FOLLOW_AUTHOR;
	info->target_id = row_int(result, i, 1);
	info->name = g_strdup(axis_db_result_get_text(result, i, 2));
	info->all = row_bool(result, i, 3);
	info->main_only = row_bool(result, i, 4);
	info->profile = g_strdup(axis_db_result_get_text(result, i, 5));
	info->root = g_strdup(axis_db_result_get_text(result, i, 6));
	info->followed_by = g_strdup(axis_db_result_get_text(result, i, 7));
	info->followed_us = row_int(result, i, 8);
	info->refreshed_us = row_int(result, i, 9);
	info->next_us = row_int(result, i, 10);
	info->failures = (gint)row_int(result, i, 11);
	info->last_error = g_strdup(axis_db_result_get_text(result, i, 12));
	info->started = row_bool(result, i, 13);
	return info;
}

gboolean
axis_books_follows_list(
	AxisBooks            *self,
	AxisBooksFollowKind   kind,
	GPtrArray           **follows,
	GError              **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(GPtrArray) out = g_ptr_array_new_with_free_func((GDestroyNotify)axis_books_follow_info_free);
	g_autoptr(GHashTable) states = NULL;
	const gchar *params[1];
	guint i;

	*follows = NULL;
	params[0] = kind_word(kind);
	if (!axis_db_pool_exec(self->pool, INFO_SQL " WHERE f.kind = $1 ORDER BY lower(f.name), f.id"
	        " LIMIT " G_STRINGIFY(AXIS_BOOKS_FOLLOWS_LISTED), 1, params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) > 0 && (states = book_states(self, error)) == NULL)
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		AxisBooksFollowInfo *info = info_from(result, i);

		g_ptr_array_add(out, info);
		/* The others are listed by name, each linking to its own page. */
		if (i < AXIS_BOOKS_FOLLOWS_SHOWN && !load_works(self, info, states, error))
			return FALSE;
	}
	*follows = g_steal_pointer(&out);
	return TRUE;
}

gboolean
axis_books_follow_get(
	AxisBooks             *self,
	gint64                 id,
	AxisBooksFollowInfo  **info,
	GError               **error
){
	g_autofree gchar *id_text = int_text(id);
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(GHashTable) states = NULL;
	AxisBooksFollowInfo *got;
	const gchar *params[1];

	*info = NULL;
	params[0] = id_text;
	if (!axis_db_pool_exec(self->pool, INFO_SQL " WHERE f.id = $1::bigint", 1, params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 0)
		return TRUE;
	if ((states = book_states(self, error)) == NULL)
		return FALSE;
	got = info_from(result, 0);
	if (!load_works(self, got, states, error)) {
		axis_books_follow_info_free(got);
		return FALSE;
	}
	*info = got;
	return TRUE;
}

static AxisBooksFollowTarget *
target_from(
	AxisDbResult *result,
	guint         i
){
	AxisBooksFollowTarget *target = g_new0(AxisBooksFollowTarget, 1);

	target->id = row_int(result, i, 0);
	target->name = g_strdup(axis_db_result_get_text(result, i, 1));
	target->key = g_strdup(axis_db_result_get_text(result, i, 2));
	target->follow_id = row_int(result, i, 3);
	target->books = (guint)row_int(result, i, 4);
	return target;
}

gboolean
axis_books_follow_candidates(
	AxisBooks            *self,
	AxisBooksFollowKind   kind,
	GPtrArray           **targets,
	GError              **error
){
	g_autoptr(AxisDbResult) result = NULL;
	GPtrArray *out;
	guint i;

	*targets = NULL;
	if (!axis_db_pool_exec(self->pool, kind == AXIS_BOOKS_FOLLOW_SERIES ?
	        "SELECT s.id, s.name, (SELECT k.value FROM meta_book_series_key k WHERE k.series_id = s.id"
	        "  AND k.scheme = '" PROVIDER "' ORDER BY k.value LIMIT 1), 0, count(DISTINCT b.id)"
	        " FROM book b JOIN meta_book_series_member m ON m.title_id = b.title_id"
	        " JOIN meta_book_series s ON s.id = m.series_id"
	        " WHERE NOT EXISTS (SELECT 1 FROM book_follow f WHERE f.series_id = s.id)"
	        " GROUP BY s.id, s.name ORDER BY count(DISTINCT b.id) DESC, lower(s.name), s.id"
	        " LIMIT " G_STRINGIFY(AXIS_BOOKS_FOLLOWS_SHOWN) :
	        "SELECT a.id, a.name, (SELECT k.value FROM meta_book_author_key k WHERE k.author_id = a.id"
	        "  AND k.scheme = '" PROVIDER "' ORDER BY k.value LIMIT 1), 0, count(DISTINCT b.id)"
	        " FROM book b JOIN meta_book_credit c ON c.title_id = b.title_id AND c.role = 'author'"
	        " JOIN meta_book_author a ON a.id = c.author_id"
	        " WHERE NOT EXISTS (SELECT 1 FROM book_follow f WHERE f.author_id = a.id)"
	        " GROUP BY a.id, a.name ORDER BY count(DISTINCT b.id) DESC, lower(a.name), a.id"
	        " LIMIT " G_STRINGIFY(AXIS_BOOKS_FOLLOWS_SHOWN), 0, NULL, &result, error))
		return FALSE;
	out = g_ptr_array_new_with_free_func((GDestroyNotify)axis_books_follow_target_free);
	for (i = 0; i < axis_db_result_get_n_rows(result); i++)
		g_ptr_array_add(out, target_from(result, i));
	*targets = out;
	return TRUE;
}

gboolean
axis_books_follow_target(
	AxisBooks               *self,
	AxisBooksFollowKind      kind,
	gint64                   id,
	AxisBooksFollowTarget  **target,
	GError                 **error
){
	g_autofree gchar *id_text = int_text(id);
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[1];

	*target = NULL;
	params[0] = id_text;
	if (!axis_db_pool_exec(self->pool, kind == AXIS_BOOKS_FOLLOW_SERIES ?
	        "SELECT s.id, s.name, (SELECT k.value FROM meta_book_series_key k WHERE k.series_id = s.id"
	        "  AND k.scheme = '" PROVIDER "' ORDER BY k.value LIMIT 1),"
	        " coalesce((SELECT f.id FROM book_follow f WHERE f.series_id = s.id), 0),"
	        " (SELECT count(*) FROM book b JOIN meta_book_series_member m ON m.title_id = b.title_id"
	        "  WHERE m.series_id = s.id)"
	        " FROM meta_book_series s WHERE s.id = $1::bigint" :
	        "SELECT a.id, a.name, (SELECT k.value FROM meta_book_author_key k WHERE k.author_id = a.id"
	        "  AND k.scheme = '" PROVIDER "' ORDER BY k.value LIMIT 1),"
	        " coalesce((SELECT f.id FROM book_follow f WHERE f.author_id = a.id), 0),"
	        " (SELECT count(DISTINCT b.id) FROM book b JOIN meta_book_credit c ON c.title_id = b.title_id"
	        "  WHERE c.author_id = a.id AND c.role = 'author')"
	        " FROM meta_book_author a WHERE a.id = $1::bigint", 1, params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) > 0)
		*target = target_from(result, 0);
	return TRUE;
}

gboolean
axis_books_book_follows(
	AxisBooks             *self,
	gint64                 book_id,
	gint64                 title_id,
	AxisBooksBookFollows  *follows,
	GError               **error
){
	g_autofree gchar *book = int_text(book_id);
	g_autofree gchar *title = int_text(title_id);
	g_autoptr(AxisDbResult) series = NULL;
	g_autoptr(AxisDbResult) authors = NULL;
	g_autoptr(AxisDbResult) added = NULL;
	g_autoptr(AxisDbResult) gone = NULL;
	const gchar *params[2];
	guint i;

	memset(follows, 0, sizeof(*follows));
	params[0] = title;
	params[1] = book;
	if (!axis_db_pool_exec(self->pool, "SELECT s.id, s.name, (SELECT k.value FROM meta_book_series_key k"
	        "  WHERE k.series_id = s.id AND k.scheme = '" PROVIDER "' ORDER BY k.value LIMIT 1),"
	        " coalesce((SELECT f.id FROM book_follow f WHERE f.series_id = s.id), 0), 0"
	        " FROM meta_book_series_member m JOIN meta_book_series s ON s.id = m.series_id"
	        " WHERE m.title_id = $1::bigint ORDER BY m.main DESC, lower(s.name), s.id LIMIT 10", 1, params, &series,
	        error) ||
	    !axis_db_pool_exec(self->pool, "SELECT a.id, a.name, (SELECT k.value FROM meta_book_author_key k"
	        "  WHERE k.author_id = a.id AND k.scheme = '" PROVIDER "' ORDER BY k.value LIMIT 1),"
	        " coalesce((SELECT f.id FROM book_follow f WHERE f.author_id = a.id), 0), 0"
	        " FROM meta_book_credit c JOIN meta_book_author a ON a.id = c.author_id"
	        " WHERE c.title_id = $1::bigint AND c.role = 'author' ORDER BY c.position LIMIT 5", 1, params, &authors,
	        error) ||
	    !axis_db_pool_exec(self->pool, "SELECT f.id, f.kind, f.name FROM book b JOIN book_follow f ON f.id = b.follow_id"
	        " WHERE b.id = $2::bigint AND b.title_id = $1::bigint", 2, params, &added, error) ||
	    !axis_db_pool_exec(self->pool, "SELECT string_agg(f.name, ', ' ORDER BY f.name) FROM book_follow_work w"
	        " JOIN book_follow f ON f.id = w.follow_id WHERE w.title_id = $1::bigint AND w.gone_at IS NOT NULL"
	        " AND f.kind = 'series'", 1, params, &gone, error))
		return FALSE;
	follows->series = g_ptr_array_new_with_free_func((GDestroyNotify)axis_books_follow_target_free);
	follows->authors = g_ptr_array_new_with_free_func((GDestroyNotify)axis_books_follow_target_free);
	for (i = 0; i < axis_db_result_get_n_rows(series); i++)
		g_ptr_array_add(follows->series, target_from(series, i));
	for (i = 0; i < axis_db_result_get_n_rows(authors); i++)
		g_ptr_array_add(follows->authors, target_from(authors, i));
	if (axis_db_result_get_n_rows(added) == 1) {
		follows->added_by_id = row_int(added, 0, 0);
		follows->added_by_kind = g_strcmp0(axis_db_result_get_text(added, 0, 1), "series") == 0 ?
			AXIS_BOOKS_FOLLOW_SERIES : AXIS_BOOKS_FOLLOW_AUTHOR;
		follows->added_by = g_strdup_printf("the %s %s", kind_word(follows->added_by_kind),
			axis_db_result_get_text(added, 0, 2));
	}
	if (axis_db_result_get_n_rows(gone) == 1 && !axis_db_result_is_null(gone, 0, 0))
		follows->gone = g_strdup(axis_db_result_get_text(gone, 0, 0));
	return TRUE;
}

/* ── Needs attention ────────────────────────────────────────────── */

gboolean
axis_books_follows_attention(
	AxisBooks                   *self,
	const AxisAttentionReading  *reading,
	GPtrArray                   *items,
	GError                     **error
){
	g_autoptr(AxisDbResult) result = NULL;
	guint i;

	if (!axis_db_pool_query_bounded(self->pool, "SELECT id, kind, name, failures, last_error,"
	        " coalesce(floor(extract(epoch FROM failed_at)), 0)::bigint, " EPOCH_US("failed_at")
	        " FROM book_follow WHERE failures >= " G_STRINGIFY(AXIS_BOOKS_FOLLOW_NOTICE_AFTER)
	        " ORDER BY id LIMIT 1000", reading->deadline_ms, &result, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		gboolean series = g_strcmp0(axis_db_result_get_text(result, i, 1), "series") == 0;
		g_autofree gchar *subject = int_text(row_int(result, i, 0));
		g_autofree gchar *href = g_strdup_printf(AXIS_BOOKS_FOLLOW_PATH "/%s", subject);
		const gchar *why = axis_db_result_get_text(result, i, 4);
		g_autofree gchar *tail = g_strdup_printf(" could not be read at Hardcover %" G_GINT64_FORMAT " times in a row, "
			"so Axis adds nothing new of it: %s", row_int(result, i, 3), why != NULL ? why : "it did not answer.");
		AxisAttentionItem *item;

		item = axis_attention_item_new("books.follow", subject, AXIS_ATTENTION_LOOK, 1, row_int(result, i, 5));
		axis_attention_item_say(item, series ? "The followed series " : "The followed author ",
			axis_db_result_get_text(result, i, 2), tail);
		axis_attention_item_link(item, href, "Open the follow");
		item->since_us = row_int(result, i, 6);
		g_ptr_array_add(items, item);
	}
	return TRUE;
}
