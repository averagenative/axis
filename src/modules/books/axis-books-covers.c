/*
 * axis-books-covers.c - a cover for a book whose record has none
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * A work whose record is Hardcover's shows Hardcover's cover.  Where
 * Hardcover has none, Open Library is asked for the work of one of its
 * ISBNs, whose answer joins the same stored work (found twice) and gives it
 * Open Library's cover.
 *
 * A person's add asks at once (axis_books_add_prepare()).  For every other
 * way a book comes to be here (a follow, an import folder, a Calibre
 * library, identification, a request) nothing is asked where it comes in:
 * the job books.covers looks at what is held or wanted now, whatever way it
 * came, so that no way can be forgotten and none waits for Open Library.
 *
 * At most AXIS_BOOKS_COVERS_ISBNS ISBNs of a work are asked for in a round.
 * What was asked is kept in book_cover_ask: a work whose round found nothing
 * waits AXIS_BOOKS_COVERS_AGAIN_DAYS, one whose question was not answered an
 * hour, then twice as long each time.  An ISBN not answered
 * AXIS_BOOKS_COVERS_TRIES times in a row counts as asked, so that one whose
 * answer always fails does not keep a book's others from being tried.
 */

#include "modules/books/axis-books-private.h"

#include <string.h>

/* The longest a run begins new questions, and waits for one. */
#define RUN_BUDGET_US (60 * G_USEC_PER_SEC)
#define RUN_WAIT_MS   20000

typedef enum
{
	LOOK_NOTHING,	/* nothing to ask for: it has a cover or no ISBN, or its time has not come */
	LOOK_FOUND,
	LOOK_NONE,	/* answered, without a cover */
	LOOK_FAILED	/* the provider did not answer */
} Look;

/* Whether @covers is paused or backs off: nothing is asked then, since a
 * question asked now would only wait in its queue. */
static gboolean
held(
	AxisBooks                  *self,
	const AxisMetaProviderInfo *covers
){
	guint i;

	for (i = 0; i < axis_meta_n_providers(self->meta); i++) {
		AxisMetaProviderStatus status;
		gboolean waits;

		if (axis_meta_provider_at(self->meta, i) != covers)
			continue;
		memset(&status, 0, sizeof(status));
		axis_meta_provider_status(self->meta, i, &status);
		waits = status.limit.paused_until_us != 0 || status.limit.backoff_until_us != 0;
		axis_meta_provider_status_clear(&status);
		return waits;
	}
	return TRUE;
}

/* Whether the store has a cover for @id now (or no such title any more: it
 * was merged into another). */
static gboolean
has_cover(
	AxisBooks    *self,
	const gchar  *id,
	gboolean     *has,
	GError      **error
){
	g_autoptr(AxisDbResult) row = NULL;
	const gchar *params[] = { id };

	if (!axis_db_pool_exec(self->pool, "SELECT 1 FROM meta_title WHERE id = $1::bigint AND poster_ref IS NULL", 1,
	        params, &row, error))
		return FALSE;
	*has = axis_db_result_get_n_rows(row) == 0;
	return TRUE;
}

/* The answer's work can be stored apart from @title_id (the store held it
 * already, or the work has another key of the provider's): its cover is
 * lent when the two have one title.  An ISBN that a publisher used twice
 * names another book, whose cover is not this one's. */
static gboolean
lend(
	AxisBooks                   *self,
	gint64                       title_id,
	const gchar                 *title,
	const gchar                 *covers,
	const AxisMetaSearchAnswer  *found,
	GError                     **error
){
	g_autoptr(GPtrArray) keys = g_ptr_array_new_with_free_func(g_free);
	guint i;
	guint k;

	axis_books_add_title_keys(keys, title);
	for (i = 0; found->titles != NULL && i < found->titles->len; i++) {
		const AxisMetaTitle *other = g_ptr_array_index(found->titles, i);
		g_autoptr(GPtrArray) others = g_ptr_array_new_with_free_func(g_free);

		if (other->id == title_id || other->poster_ref == NULL ||
		    g_strcmp0(axis_meta_title_poster_provider(other), covers) != 0)
			continue;
		axis_books_add_title_keys(others, other->title);
		for (k = 0; k < others->len; k++) {
			if (axis_books_has_key(keys, g_ptr_array_index(others, k)))
				return axis_meta_lend_cover(self->meta, title_id, covers, other->poster_ref, error);
		}
	}
	return TRUE;
}

/* What was asked for @id, for the next look; its row goes with its cover. */
static gboolean
remember(
	AxisBooks    *self,
	const gchar  *id,
	Look          look,
	GPtrArray    *asked,
	gint64        failures,
	GError      **error
){
	g_autoptr(GString) isbns = g_string_new(NULL);
	g_autofree gchar *count = NULL;
	g_autofree gchar *wait = NULL;
	const gchar *params[4];
	guint i;

	params[0] = id;
	if (look == LOOK_FOUND)
		return axis_db_pool_exec(self->pool, "DELETE FROM book_cover_ask WHERE title_id = $1::bigint", 1, params, NULL,
			error);
	for (i = 0; i < asked->len; i++)
		g_string_append_printf(isbns, "%s%s", i > 0 ? " " : "", (const gchar *)g_ptr_array_index(asked, i));
	failures = look == LOOK_FAILED ? failures + 1 : 0;
	count = g_strdup_printf("%" G_GINT64_FORMAT, failures);
	wait = g_strdup_printf("%" G_GINT64_FORMAT, look == LOOK_FAILED ? (gint64)3600 << MIN(failures - 1, 4) :
		(gint64)AXIS_BOOKS_COVERS_AGAIN_DAYS * 86400);
	params[1] = isbns->str;
	params[2] = count;
	params[3] = wait;
	/* (A title merged into another meanwhile has no row to write.) */
	return axis_db_pool_exec(self->pool, "INSERT INTO book_cover_ask (title_id, asked, failures, next_at)"
		" SELECT id, string_to_array($2, ' '), $3::integer, now() + make_interval(secs => $4::double precision)"
		" FROM meta_title WHERE id = $1::bigint ON CONFLICT (title_id) DO UPDATE SET asked = EXCLUDED.asked,"
		" failures = EXCLUDED.failures, next_at = EXCLUDED.next_at", 4, params, NULL, error);
}

/* Looks for a cover of the work @title_id, waiting at most @wait_ms for a
 * question and beginning none after @wait_ms in all when @whole. */
static gboolean
look_for(
	AxisBooks     *self,
	gint64         title_id,
	guint          wait_ms,
	gboolean       whole,
	GCancellable  *cancellable,
	Look          *look,
	GError       **error
){
	const AxisMetaProviderInfo *covers = axis_books_cover_provider(self);
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, title_id);
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(AxisDbResult) isbns = NULL;
	g_autoptr(GPtrArray) asked = g_ptr_array_new_with_free_func(g_free);
	const gchar *params[2];
	gint64 began = g_get_monotonic_time();
	gint64 failures = 0;
	guint i;

	*look = LOOK_NOTHING;
	if (covers == NULL || held(self, covers))
		return TRUE;
	params[0] = id;
	params[1] = covers->name;
	/* (A work whose record is the cover provider's own has what that
	 * provider has.) */
	if (!axis_db_pool_exec(self->pool, "SELECT t.title, array_to_string(a.asked, ' '), coalesce(a.failures, 0)"
	        " FROM meta_title t LEFT JOIN book_cover_ask a ON a.title_id = t.id WHERE t.id = $1::bigint"
	        " AND t.kind = 'book' AND t.poster_ref IS NULL AND t.provider <> $2"
	        " AND (a.next_at IS NULL OR a.next_at <= now())", 2, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0)
		return TRUE;
	axis_db_result_get_int64(row, 0, 2, &failures);
	/* A round cut short by a failure goes on after the ISBNs it asked for;
	 * one that ended begins again. */
	if (failures > 0) {
		g_auto(GStrv) before = g_strsplit(axis_db_result_get_text(row, 0, 1), " ", -1);

		for (i = 0; before[i] != NULL; i++) {
			if (before[i][0] != '\0')
				g_ptr_array_add(asked, g_strdup(before[i]));
		}
	}
	if (!axis_db_pool_exec(self->pool, "SELECT e.isbn13 FROM meta_book_edition e WHERE e.title_id = $1::bigint"
	        " AND e.isbn13 IS NOT NULL ORDER BY e.published NULLS LAST, e.id LIMIT 200", 1, params, &isbns, error))
		return FALSE;
	if (axis_db_result_get_n_rows(isbns) == 0)
		return TRUE;
	*look = LOOK_NONE;
	for (i = 0; i < axis_db_result_get_n_rows(isbns) && asked->len < AXIS_BOOKS_COVERS_ISBNS; i++) {
		const gchar *isbn = axis_db_result_get_text(isbns, i, 0);
		g_autoptr(GError) local = NULL;
		AxisMetaSearchAnswer found;
		gint64 spent = whole ? (g_get_monotonic_time() - began) / 1000 : 0;
		gboolean answered;
		gboolean has = FALSE;
		gboolean ok = TRUE;

		if (g_ptr_array_find_with_equal_func(asked, isbn, g_str_equal, NULL))
			continue;
		if (spent >= wait_ms) {
			*look = LOOK_FAILED;
			break;
		}
		memset(&found, 0, sizeof(found));
		answered = axis_meta_find(self->meta, covers->name, AXIS_META_KIND_BOOK, AXIS_META_ISBN_SCHEME, isbn,
			wait_ms - (guint)spent, &found, &local);
		if (!answered)
			g_debug("books: %s was not asked for a cover: %s", covers->label, local->message);
		/* An answer that cannot be read is one: the next ISBN's may be. */
		else if (found.saved && found.unreadable == NULL)
			answered = FALSE;
		else
			ok = lend(self, title_id, axis_db_result_get_text(row, 0, 0), covers->name, &found, error);
		axis_meta_search_answer_clear(&found);
		if (!ok || !has_cover(self, id, &has, error))
			return FALSE;
		if (has) {
			*look = LOOK_FOUND;
			break;
		}
		if (!answered) {
			/* (A stop is no failure of the provider's.) */
			if (g_cancellable_is_cancelled(cancellable)) {
				*look = LOOK_NOTHING;
				return TRUE;
			}
			*look = LOOK_FAILED;
			if (failures + 1 >= AXIS_BOOKS_COVERS_TRIES) {
				g_ptr_array_add(asked, g_strdup(isbn));
				failures = 0;
			}
			break;
		}
		g_ptr_array_add(asked, g_strdup(isbn));
	}
	return remember(self, id, *look, asked, failures, error);
}

void
axis_books_cover_look(
	AxisBooks *self,
	gint64     title_id
){
	g_autoptr(GError) local = NULL;
	Look look;

	if (!look_for(self, title_id, AXIS_BOOKS_META_WAIT_MS, TRUE, NULL, &look, &local))
		g_warning("books: no cover was looked for: %s", local->message);
}

gboolean
axis_books_covers_run(
	AxisBooks              *self,
	GCancellable           *cancellable,
	AxisBooksCoversReport  *report,
	GError                **error
){
	const AxisMetaProviderInfo *covers = axis_books_cover_provider(self);
	g_autoptr(AxisDbResult) due = NULL;
	const gchar *params[1];
	gint64 began = g_get_monotonic_time();
	guint i;

	memset(report, 0, sizeof(*report));
	if (covers == NULL || held(self, covers))
		return TRUE;
	params[0] = covers->name;
	/* What Axis manages, what identification found on disk, and what a
	 * Calibre library holds; never asked for first. */
	if (!axis_db_pool_exec(self->pool, "SELECT t.id FROM meta_title t LEFT JOIN book_cover_ask a ON a.title_id = t.id"
	        " WHERE t.kind = 'book' AND t.poster_ref IS NULL AND t.provider <> $1"
	        " AND (a.next_at IS NULL OR a.next_at <= now())"
	        " AND EXISTS (SELECT 1 FROM meta_book_edition e WHERE e.title_id = t.id AND e.isbn13 IS NOT NULL)"
	        " AND (EXISTS (SELECT 1 FROM book b WHERE b.title_id = t.id)"
	        "  OR EXISTS (SELECT 1 FROM library_identity i WHERE i.title_id = t.id AND i.state = 'linked')"
	        "  OR EXISTS (SELECT 1 FROM book_calibre_book c WHERE c.title_id = t.id AND c.match_state = 'matched'))"
	        " ORDER BY a.next_at NULLS FIRST, t.id LIMIT " G_STRINGIFY(AXIS_BOOKS_COVERS_PER_RUN), 1, params, &due,
	        error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(due); i++) {
		gint64 id = 0;
		Look look;

		if (g_cancellable_is_cancelled(cancellable) || g_get_monotonic_time() - began >= RUN_BUDGET_US)
			break;
		axis_db_result_get_int64(due, i, 0, &id);
		if (!look_for(self, id, RUN_WAIT_MS, FALSE, cancellable, &look, error))
			return FALSE;
		if (look != LOOK_NOTHING)
			report->looked++;
		if (look == LOOK_FOUND)
			report->found++;
		/* The others would not be answered either: they wait for the next
		 * run, still due. */
		if (look == LOOK_FAILED) {
			report->failed++;
			break;
		}
	}
	return TRUE;
}
