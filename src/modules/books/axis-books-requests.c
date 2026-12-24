/*
 * axis-books-requests.c - what the requests layer asks of the Books module:
 * what Books has of a work, which other works look like the same book, and
 * looking for a stopped book again
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-books-module, stage 7, design.md section 10.)  The module knows
 * nothing of requests: it is asked about works, and the add
 * (axis_books_add_on(), axis-books.c) is the one every book goes through.
 *
 * Two works look like one book by the fit that identification and the follows
 * use: a shared family name of an author, and titles that fit
 * (axis_books_title_fits()).  The titles of a work's editions count too, which
 * is how a translation that the provider keeps as a work of its own is found
 * beside the original.  A work that names no author may be anyone's, so there
 * the titles alone decide.  It is evidence for a person, never a decision.
 *
 * Every title and name is folded once, before the comparing: a page of fifty
 * works beside an author of a thousand books compares millions of pairs.
 */

#include "modules/books/axis-books-private.h"

#include <string.h>

#include "modules/books/axis-books-calibre.h"

/* The most works named as like another. */
#define MAX_ALIKE 5

static gchar *
int_text(gint64 value)
{
	return g_strdup_printf("%" G_GINT64_FORMAT, value);
}

static gchar *
ids_text(const GArray *ids)
{
	GString *text = g_string_new("{");
	guint i;

	for (i = 0; ids != NULL && i < ids->len; i++)
		g_string_append_printf(text, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "", g_array_index(ids, gint64, i));
	g_string_append_c(text, '}');
	return g_string_free(text, FALSE);
}

static gint64 *
key_of(gint64 id)
{
	gint64 *key = g_new(gint64, 1);

	*key = id;
	return key;
}

/* ── What Books has of a work ───────────────────────────────────── */

/* A work's file is in a Books folder, found by identification, or the work is
 * in a Calibre library that Axis reads, whether or not Books manages it. */
#define HAD_UNMANAGED(t) \
	"(EXISTS (SELECT 1 FROM library_identity hi JOIN library_identity_file hf ON hf.identity_id = hi.id" \
	"  JOIN library_file hl ON hl.id = hf.file_id WHERE hi.title_id = " t " AND hi.state = 'linked'" \
	"  AND hl.state = 'present')" \
	" OR EXISTS (SELECT 1 FROM book_calibre_book hc WHERE hc.title_id = " t " AND hc.match_state = 'matched'))"

void
axis_books_work_free(AxisBooksWork *work)
{
	if (work == NULL)
		return;
	g_free(work->published);
	g_free(work);
}

static void
from_book(
	AxisBooksWork       *work,
	const AxisBookFacts *book
){
	AxisBookState state = axis_book_derive(book, NULL);

	work->book_id = book->id;
	work->looked_for = book->monitored && book->root_id != 0;
	work->had = state == AXIS_BOOK_IN_LIBRARY || state == AXIS_BOOK_HANDED_OVER;
	work->in_flight = state == AXIS_BOOK_DOWNLOADING || state == AXIS_BOOK_TO_IMPORT;
	/* Only a person can go on: its import is blocked, or the library
	 * application did not take its file.  (A book whose searches find nothing
	 * needs attention too, and is still looked for.) */
	work->blocked = state == AXIS_BOOK_ATTENTION && (g_strcmp0(book->handover_state, "not_taken") == 0 ||
		(book->grab_id != 0 && book->grab_completed && book->import_id != 0 && book->import_of_grab));
}

gboolean
axis_books_works(
	AxisBooks     *self,
	const GArray  *title_ids,
	GHashTable   **works,
	GError       **error
){
	g_autoptr(GHashTable) out = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free,
		(GDestroyNotify)axis_books_work_free);
	g_autoptr(GHashTable) books = NULL;
	g_autoptr(GArray) ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *list = ids_text(title_ids);
	const gchar *params[] = { list };
	guint i;

	*works = NULL;
	if (title_ids == NULL || title_ids->len == 0) {
		*works = g_steal_pointer(&out);
		return TRUE;
	}
	g_array_append_vals(ids, title_ids->data, title_ids->len);
	if (!axis_books_find_titles(self, ids, &books, error))
		return FALSE;
	/* Of every work: whether it is had without being managed, its first
	 * publication, and how the last grab of its book ended. */
	if (!axis_db_pool_exec(self->pool, "SELECT t.id, " HAD_UNMANAGED("t.id") ", t.release_date::text, t.date_precision,"
	        " coalesce(t.release_date > current_date, false),"
	        " coalesce((SELECT g.close_reason IN ('failed', 'stalled', 'gone', 'fake') FROM book_grab g"
	        "  JOIN book b ON b.id = g.book_id WHERE b.title_id = t.id ORDER BY g.id DESC LIMIT 1), false),"
	        " EXISTS (SELECT 1 FROM book_event e WHERE e.title_id = t.id AND e.kind = 'removed')"
	        " FROM meta_title t WHERE t.id = ANY ($1::bigint[]) AND t.kind = 'book'", 1, params, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		AxisBooksWork *work = g_new0(AxisBooksWork, 1);
		const AxisBookFacts *book;
		gboolean had = FALSE;
		gboolean failed = FALSE;

		axis_db_result_get_int64(rows, i, 0, &work->title_id);
		axis_db_result_get_boolean(rows, i, 1, &had);
		work->published = g_strdup(axis_db_result_get_text(rows, i, 2));
		work->precision = axis_meta_date_precision_from_string(axis_db_result_get_text(rows, i, 3));
		if (work->published != NULL && work->precision == AXIS_META_DATE_UNKNOWN)
			work->precision = AXIS_META_DATE_DAY;
		axis_db_result_get_boolean(rows, i, 4, &work->future);
		axis_db_result_get_boolean(rows, i, 5, &failed);
		axis_db_result_get_boolean(rows, i, 6, &work->removed);
		book = g_hash_table_lookup(books, &work->title_id);
		if (book != NULL)
			from_book(work, book);
		else
			work->had = had;
		work->failed = failed && !work->had && !work->in_flight && !work->blocked;
		g_hash_table_insert(out, key_of(work->title_id), work);
	}
	*works = g_steal_pointer(&out);
	return TRUE;
}

/* ── The works that look like the same book ─────────────────────── */

void
axis_books_alike_free(AxisBooksAlike *alike)
{
	if (alike == NULL)
		return;
	g_free(alike->label);
	g_free(alike);
}

typedef struct
{
	gint64              id;
	gchar              *title;	/* with its subtitle */
	AxisBooksTitleKeys  keys;	/* that title's */
	gchar              *authors;	/* "Ann Example, Bo Sample" (nullable) */
	GPtrArray          *families;	/* their family names; empty: no author is known */
	GPtrArray          *names;	/* the words of @authors a family name is looked for in */
	GArray             *printed;	/* AxisBooksTitleKeys, of the titles of its editions */
	gint64              book_id;
	gboolean            removed;
} Work;

static void
keys_clear(gpointer data)
{
	axis_books_title_keys_clear(data);
}

static void
work_free(gpointer data)
{
	Work *work = data;

	g_free(work->title);
	axis_books_title_keys_clear(&work->keys);
	g_free(work->authors);
	g_ptr_array_unref(work->families);
	g_ptr_array_unref(work->names);
	g_array_unref(work->printed);
	g_free(work);
}

static void
add_families(
	GPtrArray   *families,
	const gchar *authors
){
	g_auto(GStrv) names = g_strsplit(authors != NULL ? authors : "", ", ", -1);
	guint i;

	for (i = 0; names[i] != NULL; i++) {
		if (names[i][0] != '\0')
			axis_books_add_family(families, names[i]);
	}
}

#define WORK_COLUMNS \
	"SELECT t.id, t.title, coalesce(t.subtitle, ''), (SELECT string_agg(a.name, ', ' ORDER BY c.position)" \
	"  FROM meta_book_credit c JOIN meta_book_author a ON a.id = c.author_id WHERE c.title_id = t.id" \
	"  AND c.role = 'author'), coalesce(b.id, 0)," \
	" EXISTS (SELECT 1 FROM book_event e WHERE e.title_id = t.id AND e.kind = 'removed')"

static GPtrArray *
works_from(AxisDbResult *rows)
{
	GPtrArray *works = g_ptr_array_new_with_free_func(work_free);
	guint i;

	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		Work *work = g_new0(Work, 1);
		const gchar *title = axis_db_result_get_text(rows, i, 1);
		const gchar *subtitle = axis_db_result_get_text(rows, i, 2);

		axis_db_result_get_int64(rows, i, 0, &work->id);
		work->title = subtitle[0] == '\0' || strchr(title, ':') != NULL ? g_strdup(title) :
			g_strdup_printf("%s: %s", title, subtitle);
		axis_books_title_keys_init(&work->keys, work->title);
		work->authors = g_strdup(axis_db_result_get_text(rows, i, 3));
		axis_db_result_get_int64(rows, i, 4, &work->book_id);
		axis_db_result_get_boolean(rows, i, 5, &work->removed);
		work->families = g_ptr_array_new_with_free_func(g_free);
		work->names = axis_books_family_words(work->authors);
		work->printed = g_array_new(FALSE, FALSE, sizeof(AxisBooksTitleKeys));
		g_array_set_clear_func(work->printed, keys_clear);
		add_families(work->families, work->authors);
		g_ptr_array_add(works, work);
	}
	return works;
}

/* The titles that the editions of @works are printed with. */
static gboolean
load_printed(
	AxisDbConn  *conn,
	GPtrArray   *works,
	GError     **error
){
	g_autoptr(GArray) ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autoptr(GHashTable) by_id = g_hash_table_new(g_int64_hash, g_int64_equal);
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *list = NULL;
	const gchar *params[1];
	guint i;

	for (i = 0; i < works->len; i++) {
		Work *work = g_ptr_array_index(works, i);

		g_array_append_val(ids, work->id);
		g_hash_table_insert(by_id, &work->id, work);
	}
	if (ids->len == 0)
		return TRUE;
	params[0] = list = ids_text(ids);
	if (!axis_db_conn_exec(conn, "SELECT DISTINCT title_id, title FROM meta_book_edition"
	        " WHERE title_id = ANY ($1::bigint[]) AND title IS NOT NULL", 1, params, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		AxisBooksTitleKeys keys;
		Work *work;
		gint64 id = 0;

		axis_db_result_get_int64(rows, i, 0, &id);
		work = g_hash_table_lookup(by_id, &id);
		if (work == NULL)
			continue;
		axis_books_title_keys_init(&keys, axis_db_result_get_text(rows, i, 1));
		g_array_append_val(work->printed, keys);
	}
	return TRUE;
}

static gboolean
printed_as(
	const Work *work,
	const Work *other
){
	guint i;

	for (i = 0; i < work->printed->len; i++) {
		if (axis_books_title_keys_fit(&g_array_index(work->printed, AxisBooksTitleKeys, i), &other->keys))
			return TRUE;
	}
	return FALSE;
}

/* Whether an author of the one can be an author of the other: a family name
 * in common, or no author known of one of them. */
static gboolean
share_family(
	const Work *one,
	const Work *other
){
	return one->families->len == 0 || other->families->len == 0 ||
		axis_books_words_name_family(one->families, other->names);
}

gboolean
axis_books_find_alike(
	AxisBooks     *self,
	AxisDbConn    *conn,
	const GArray  *title_ids,
	const GArray  *others,
	GHashTable   **alike,
	GError       **error
){
	g_autoptr(GHashTable) out = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free,
		(GDestroyNotify)g_ptr_array_unref);
	g_autofree gchar *asked = ids_text(title_ids);
	g_autofree gchar *also = ids_text(others);
	g_autoptr(AxisDbResult) mine = NULL;
	g_autoptr(AxisDbResult) rest = NULL;
	g_autoptr(GPtrArray) works = NULL;
	g_autoptr(GPtrArray) all = NULL;
	g_autoptr(GPtrArray) near = g_ptr_array_new();
	const gchar *params[] = { asked };
	const gchar *also_params[] = { also };
	guint i;
	guint j;

	*alike = NULL;
	if (title_ids == NULL || title_ids->len == 0) {
		*alike = g_steal_pointer(&out);
		return TRUE;
	}
	if (!axis_db_conn_exec(conn, WORK_COLUMNS " FROM meta_title t LEFT JOIN book b ON b.title_id = t.id"
	        " WHERE t.id = ANY ($1::bigint[]) AND t.kind = 'book'", 1, params, &mine, error) ||
	    /* What Books manages, had and a person removed, or has without
	     * managing it, and the works the caller names. */
	    !axis_db_conn_exec(conn, WORK_COLUMNS " FROM (SELECT title_id FROM book UNION SELECT title_id FROM book_event"
	        "  WHERE kind = 'removed' AND title_id IS NOT NULL UNION SELECT title_id FROM book_calibre_book"
	        "  WHERE match_state = 'matched' AND title_id IS NOT NULL UNION SELECT i.title_id FROM library_identity i"
	        "  JOIN meta_title it ON it.id = i.title_id AND it.kind = 'book' WHERE i.state = 'linked'"
	        "  UNION SELECT unnest($1::bigint[])) x JOIN meta_title t ON t.id = x.title_id"
	        " LEFT JOIN book b ON b.title_id = t.id WHERE t.kind = 'book' ORDER BY b.id IS NULL, t.id", 1, also_params,
	        &rest, error))
		return FALSE;
	works = works_from(mine);
	all = works_from(rest);
	/* Only works that share an author are looked at closer. */
	for (i = 0; i < all->len; i++) {
		Work *other = g_ptr_array_index(all, i);
		gboolean shares = FALSE;

		for (j = 0; !shares && j < works->len; j++)
			shares = share_family(g_ptr_array_index(works, j), other);
		if (shares)
			g_ptr_array_add(near, other);
	}
	if (near->len > 0 && (!load_printed(conn, works, error) || !load_printed(conn, near, error)))
		return FALSE;
	for (i = 0; i < works->len; i++) {
		const Work *work = g_ptr_array_index(works, i);
		GPtrArray *found = NULL;

		for (j = 0; j < near->len && (found == NULL || found->len < MAX_ALIKE); j++) {
			const Work *other = g_ptr_array_index(near, j);
			AxisBooksAlike *one;

			if (other->id == work->id || !share_family(work, other) ||
			    (!axis_books_title_keys_fit(&work->keys, &other->keys) && !printed_as(work, other) &&
			     !printed_as(other, work)))
				continue;
			if (found == NULL) {
				found = g_ptr_array_new_with_free_func((GDestroyNotify)axis_books_alike_free);
				g_hash_table_insert(out, key_of(work->id), found);
			}
			one = g_new0(AxisBooksAlike, 1);
			one->title_id = other->id;
			one->book_id = other->book_id;
			one->removed = other->removed && other->book_id == 0;
			one->label = other->authors != NULL ? g_strdup_printf("%s by %s", other->title, other->authors) :
				g_strdup(other->title);
			g_ptr_array_add(found, one);
		}
	}
	*alike = g_steal_pointer(&out);
	return TRUE;
}

/* ── Languages ──────────────────────────────────────────────────── */

gboolean
axis_books_other_languages(
	AxisBooks     *self,
	AxisDbConn    *conn,
	const GArray  *title_ids,
	gint64         profile_id,
	GHashTable   **languages,
	GError       **error
){
	g_autoptr(GHashTable) out = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, g_free);
	g_autofree gchar *profile = int_text(profile_id);
	g_autofree gchar *list = ids_text(title_ids);
	g_autoptr(AxisDbResult) taken = NULL;
	g_autoptr(AxisDbResult) rows = NULL;
	const gchar *profile_params[] = { profile };
	const gchar *params[] = { list };
	g_auto(GStrv) wanted = NULL;
	guint i;
	guint j;

	*languages = NULL;
	if (!axis_db_conn_exec(conn, "SELECT unnest(languages) FROM book_profile WHERE id = $1::bigint", 1, profile_params,
	        &taken, error))
		return FALSE;
	/* Its own languages, or the installation's when it names none
	 * (add-region-rule). */
	{
		GPtrArray *own = g_ptr_array_new();

		for (i = 0; i < axis_db_result_get_n_rows(taken); i++) {
			const gchar *two = axis_books_language_two(axis_db_result_get_text(taken, i, 0));

			if (two != NULL)
				g_ptr_array_add(own, g_strdup(two));
		}
		g_ptr_array_add(own, NULL);
		wanted = axis_books_profile_languages(self, (gchar **)g_ptr_array_free(own, FALSE));
	}
	if (wanted[0] == NULL) {
		*languages = g_steal_pointer(&out);
		return TRUE;
	}
	if (!axis_db_conn_exec(conn, "SELECT title_id, string_agg(DISTINCT language, ',' ORDER BY language)"
	        " FROM meta_book_edition WHERE title_id = ANY ($1::bigint[]) AND language IS NOT NULL GROUP BY title_id", 1,
	        params, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		g_auto(GStrv) codes = g_strsplit(axis_db_result_get_text(rows, i, 1), ",", -1);
		g_autoptr(GPtrArray) names = g_ptr_array_new();
		g_autoptr(GString) words = g_string_new(NULL);
		gboolean one_taken = FALSE;
		gint64 id = 0;
		guint k;

		for (j = 0; codes[j] != NULL && !one_taken; j++) {
			const gchar *two = axis_books_language_two(codes[j]);
			const gchar *name = axis_meta_language_name(two);

			for (k = 0; !one_taken && wanted[k] != NULL; k++)
				one_taken = g_strcmp0(two, wanted[k]) == 0;
			g_ptr_array_add(names, (gpointer)(name != NULL ? name : two));
		}
		if (one_taken || names->len == 0)
			continue;
		for (j = 0; j < names->len && j < 3; j++)
			g_string_append_printf(words, "%s%s", j == 0 ? "" : j + 1 == MIN(names->len, 3u) ? " and " : ", ",
				(const gchar *)g_ptr_array_index(names, j));
		axis_db_result_get_int64(rows, i, 0, &id);
		g_hash_table_insert(out, key_of(id), g_strdup(words->str));
	}
	*languages = g_steal_pointer(&out);
	return TRUE;
}

/* ── A stopped book, looked for again ───────────────────────────── */

gboolean
axis_books_look_again_on(
	AxisBooks    *self,
	AxisDbConn   *conn,
	gint64        book_id,
	gint64        root_id,
	const gchar  *user,
	const gchar  *text,
	GError      **error
){
	g_autofree gchar *id = int_text(book_id);
	g_autofree gchar *root = int_text(root_id);
	g_autofree gchar *label = NULL;
	g_autoptr(AxisDbResult) changed = NULL;
	const gchar *params[] = { id, root };
	gint64 title_id = 0;

	if (!axis_db_conn_exec(conn, "UPDATE book SET monitored = true, next_search_at = NULL, updated_at = now(),"
	        " root_id = coalesce(root_id, (SELECT id FROM library_root WHERE id = $2::bigint AND media_type = 'books'"
	        "  AND mode IN ('keep', 'handover'))) WHERE id = $1::bigint AND (NOT monitored OR root_id IS NULL)"
	        " RETURNING title_id", 2, params, &changed, error))
		return FALSE;
	if (axis_db_result_get_n_rows(changed) == 0) {
		g_autoptr(AxisDbResult) there = NULL;

		/* Looked for already; or removed at this moment.  One that is there
		 * stays there until the caller's transaction ends. */
		if (!axis_db_conn_exec(conn, "SELECT 1 FROM book WHERE id = $1::bigint FOR KEY SHARE", 1, params, &there, error))
			return FALSE;
		if (axis_db_result_get_n_rows(there) > 0)
			return TRUE;
		g_set_error_literal(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND,
			"the book was removed from Books at this moment; look at it again");
		return FALSE;
	}
	axis_db_result_get_int64(changed, 0, 0, &title_id);
	label = axis_books_label_of(conn, title_id, error);
	return label != NULL && axis_books_store_event(conn, book_id, title_id, label, "changed", text, user, 0, 0, error);
}
