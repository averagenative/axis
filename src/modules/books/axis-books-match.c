/*
 * axis-books-match.c - which work a book file is, from what it says of
 * itself: the one matcher of the import folder, of identification and of
 * the Calibre library
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-books-module, stage 3, design.md section 7.)  What a file says of
 * itself (its title, its authors, its first ISBN, and in a Calibre library
 * its other identifiers) and the names of the folders it is in are matched
 * to a work, in this order: an ISBN of an edition of the work (the store's,
 * else the provider's), when the work is the one the file says it is; then
 * another identifier the store knows; then its title and authors, which
 * only one work may fit; then its folders' names, when they are the file's
 * own.  Built for the import folder (axis-books-import-folder.c), taken out
 * of it for identification and the Calibre library without a change of
 * rule ("Hold and ask": a clean candidate only, never a guess).
 */

#include "modules/books/axis-books-private.h"

#include <string.h>

#include "library/axis-library-name.h"
#include "meta/axis-meta-book.h"
#include "release/axis-release-book.h"

static gchar *
int_text(gint64 value)
{
	return g_strdup_printf("%" G_GINT64_FORMAT, value);
}

/* The family names of the authors of the work @title_id that the store
 * keeps, and those of @extra's credits (nullable: an answer's work). */
static gboolean
work_families(
	AxisDbConn           *conn,
	gint64                title_id,
	const AxisMetaTitle  *extra,
	GPtrArray            *families,
	GError              **error
){
	g_autoptr(AxisDbResult) credits = NULL;
	g_autofree gchar *title_text = int_text(title_id);
	const gchar *params[1];
	guint k;

	params[0] = title_text;
	if (!axis_db_conn_exec(conn, "SELECT a.name FROM meta_book_credit c JOIN meta_book_author a"
	        " ON a.id = c.author_id WHERE c.title_id = $1::bigint AND c.role = 'author' ORDER BY c.position"
	        " LIMIT 20", 1, params, &credits, error))
		return FALSE;
	for (k = 0; k < axis_db_result_get_n_rows(credits); k++)
		axis_books_add_family(families, axis_db_result_get_text(credits, k, 0));
	if (extra != NULL && extra->book != NULL && extra->book->credits != NULL) {
		for (k = 0; k < extra->book->credits->len; k++)
			axis_books_add_family(families, ((const AxisMetaBookCredit *)g_ptr_array_index(extra->book->credits,
				k))->name);
	}
	return TRUE;
}

gboolean
axis_books_title_fits(
	const gchar *title,
	const gchar *other
){
	g_autoptr(GPtrArray) keys = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GPtrArray) others = g_ptr_array_new_with_free_func(g_free);
	guint k;

	axis_books_add_title_keys(keys, title);
	axis_books_add_title_keys(others, other);
	for (k = 0; k < others->len; k++) {
		if (axis_books_has_key(keys, g_ptr_array_index(others, k)))
			return TRUE;
	}
	return FALSE;
}

/* Whether the family name of @author is a word of @authors. */
static gboolean
author_fits(
	const gchar *authors,
	const gchar *author
){
	g_autoptr(GPtrArray) families = g_ptr_array_new_with_free_func(g_free);

	axis_books_add_family(families, author);
	return families->len > 0 && axis_books_names_family(families, authors);
}

/* The works the answer holds that fit @title and @author: a title key of
 * the work is one of @title's, and a family name of its authors is a word
 * of @author. */
static gboolean
fitting(
	AxisDbConn                 *conn,
	const AxisMetaSearchAnswer *answer,
	const gchar                *title,
	const gchar                *author,
	GArray                     *fit,
	GError                    **error
){
	guint i;

	for (i = 0; answer->titles != NULL && i < answer->titles->len; i++) {
		const AxisMetaTitle *t = g_ptr_array_index(answer->titles, i);
		g_autoptr(GPtrArray) families = g_ptr_array_new_with_free_func(g_free);
		guint k;

		if (t->kind != AXIS_META_KIND_BOOK || t->title == NULL || !axis_books_title_fits(title, t->title))
			continue;
		if (!work_families(conn, t->id, t, families, error))
			return FALSE;
		if (families->len == 0 || !axis_books_names_family(families, author))
			continue;
		for (k = 0; k < fit->len; k++) {
			if (g_array_index(fit, gint64, k) == t->id)
				break;
		}
		if (k == fit->len)
			g_array_append_val(fit, t->id);
	}
	return TRUE;
}

/* A search of @title and @author at @provider: the works that fit. */
static gboolean
search(
	AxisBooks                  *self,
	AxisDbConn                 *conn,
	const AxisMetaProviderInfo *provider,
	const gchar                *title,
	const gchar                *author,
	GArray                     *fit,
	gboolean                   *answered,
	GError                    **error
){
	g_autofree gchar *text = g_strdup_printf("%s %s", title, author);
	g_autoptr(GError) local = NULL;
	AxisMetaSearchAnswer answer;
	gboolean ok;

	memset(&answer, 0, sizeof(answer));
	if (!axis_meta_search(self->meta, provider->name, AXIS_META_KIND_BOOK, text, 0, AXIS_BOOKS_META_WAIT_MS,
	        &answer, &local)) {
		/* Nothing to look for (a title of punctuation): no work. */
		if (g_error_matches(local, AXIS_META_ERROR, AXIS_META_ERROR_INVALID)) {
			*answered = TRUE;
			return TRUE;
		}
		g_propagate_error(error, g_steal_pointer(&local));
		return FALSE;
	}
	*answered = !(answer.saved && answer.fetched_us == 0);
	ok = !*answered || fitting(conn, &answer, title, author, fit, error);
	axis_meta_search_answer_clear(&answer);
	return ok;
}

/* Whether the work @title_id (with @extra, nullable: the answer's work) is
 * the one the file says it is: its title fits the file's own title, and,
 * when both name authors, a family name of the work's is a word of the
 * file's.  A file that gives no title of its own has nothing to say
 * against it. */
static gboolean
work_fits_file(
	AxisDbConn           *conn,
	gint64                title_id,
	const AxisMetaTitle  *extra,
	const AxisBooksSaid  *said,
	gboolean             *fits,
	GError              **error
){
	g_autoptr(GPtrArray) families = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(AxisDbResult) stored = NULL;
	g_autofree gchar *title_text = int_text(title_id);
	const gchar *title = extra != NULL ? extra->title : NULL;
	const gchar *params[1];

	*fits = TRUE;
	if (said->title == NULL)
		return TRUE;
	if (title == NULL) {
		params[0] = title_text;
		if (!axis_db_conn_exec(conn, "SELECT title FROM meta_title WHERE id = $1::bigint", 1, params, &stored, error))
			return FALSE;
		title = axis_db_result_get_n_rows(stored) == 1 ? axis_db_result_get_text(stored, 0, 0) : NULL;
	}
	if (title == NULL || !axis_books_title_fits(said->title, title)) {
		*fits = FALSE;
		return TRUE;
	}
	if (said->authors == NULL)
		return TRUE;
	if (!work_families(conn, title_id, extra, families, error))
		return FALSE;
	*fits = families->len == 0 || axis_books_names_family(families, said->authors);
	return TRUE;
}

/* The work of the file's ISBN: the store's, else the provider's (without a
 * provider: the store's only), and whether it is the one the file says it
 * is (work_fits_file()). */
static gboolean
by_isbn(
	AxisBooks                  *self,
	AxisDbConn                 *conn,
	const AxisMetaProviderInfo *provider,
	const AxisBooksSaid        *said,
	gint64                     *title_id,
	gboolean                   *fits,
	gboolean                   *answered,
	GError                    **error
){
	g_autoptr(GError) local = NULL;
	const AxisMetaTitle *found = NULL;
	AxisMetaSearchAnswer answer;
	gboolean ok;
	guint i;
	guint n = 0;

	*title_id = 0;
	*fits = FALSE;
	*answered = TRUE;
	if (!axis_meta_find_book_by_isbn(self->meta, said->isbn, title_id, error))
		return FALSE;
	if (*title_id > 0)
		return work_fits_file(conn, *title_id, NULL, said, fits, error);
	if (provider == NULL)
		return TRUE;
	memset(&answer, 0, sizeof(answer));
	if (!axis_meta_find(self->meta, provider->name, AXIS_META_KIND_BOOK, AXIS_META_ISBN_SCHEME, said->isbn,
	        AXIS_BOOKS_META_WAIT_MS, &answer, &local)) {
		if (g_error_matches(local, AXIS_META_ERROR, AXIS_META_ERROR_INVALID))
			return TRUE;
		g_propagate_error(error, g_steal_pointer(&local));
		return FALSE;
	}
	*answered = !(answer.saved && answer.fetched_us == 0);
	for (i = 0; answer.titles != NULL && i < answer.titles->len; i++) {
		const AxisMetaTitle *t = g_ptr_array_index(answer.titles, i);

		if (t->kind == AXIS_META_KIND_BOOK) {
			found = t;
			n++;
		}
	}
	/* An edition of one work settles it, when it is the file's. */
	ok = TRUE;
	if (n == 1) {
		*title_id = found->id;
		ok = work_fits_file(conn, *title_id, found, said, fits, error);
	}
	axis_meta_search_answer_clear(&answer);
	return ok;
}

/* The work the store knows by one of @said's other identifiers ("amazon",
 * "asin" and "mobi-asin": an edition's ASIN; a provider's name: its key of
 * an edition or of the work), when they all name one work and it is the
 * file's.  Never asks a provider. */
static gboolean
by_identifier(
	AxisDbConn           *conn,
	const AxisBooksSaid  *said,
	gint64               *title_id,
	GError              **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GString) schemes = g_string_new("{");
	g_autoptr(GString) values = g_string_new("{");
	const gchar *params[2];
	gboolean fits = FALSE;
	guint i;

	*title_id = 0;
	for (i = 0; said->identifiers != NULL && i + 1 < said->identifiers->len && i < 40; i += 2) {
		const gchar *scheme = g_ptr_array_index(said->identifiers, i);
		const gchar *value = g_ptr_array_index(said->identifiers, i + 1);
		const gchar *p;

		/* (Letters and digits only, as the store keeps them: nothing to
		 * quote in the arrays.) */
		for (p = scheme; *p != '\0' && (g_ascii_isalnum(*p) || *p == '-'); p++)
			;
		if (*p != '\0' || scheme[0] == '\0' || strlen(scheme) > 16)
			continue;
		for (p = value; *p != '\0' && g_ascii_isalnum(*p); p++)
			;
		if (*p != '\0' || value[0] == '\0' || strlen(value) > 24)
			continue;
		g_string_append_printf(schemes, "%s%s", schemes->len > 1 ? "," : "", scheme);
		g_string_append_printf(values, "%s%s", values->len > 1 ? "," : "", value);
	}
	if (schemes->len == 1)
		return TRUE;
	g_string_append_c(schemes, '}');
	g_string_append_c(values, '}');
	params[0] = schemes->str;
	params[1] = values->str;
	if (!axis_db_conn_exec(conn, "WITH said AS (SELECT lower(s) AS scheme, v AS value FROM unnest($1::text[], $2::text[])"
	        " AS x (s, v))"
	        " SELECT DISTINCT w FROM ("
	        "  SELECT e.title_id AS w FROM meta_book_edition e JOIN said ON said.scheme IN ('amazon', 'asin', 'mobi-asin')"
	        "   AND e.asin = upper(said.value)"
	        "  UNION SELECT e.title_id FROM meta_book_edition_key k JOIN meta_book_edition e ON e.id = k.edition_id"
	        "   JOIN said ON k.scheme = said.scheme AND k.value = said.value"
	        "  UNION SELECT t.id FROM meta_title t JOIN said ON t.kind = 'book' AND t.provider = said.scheme"
	        "   AND t.provider_id = said.value) x LIMIT 2", 2, params, &rows, error))
		return FALSE;
	if (axis_db_result_get_n_rows(rows) != 1 || !axis_db_result_get_int64(rows, 0, 0, title_id))
		return TRUE;
	if (!work_fits_file(conn, *title_id, NULL, said, &fits, error))
		return FALSE;
	if (!fits)
		*title_id = 0;
	return TRUE;
}

void
axis_books_folder_names(
	const gchar  *path,
	gchar       **author,
	gchar       **title
){
	g_auto(GStrv) parts = NULL;
	guint n;

	*author = NULL;
	*title = NULL;
	if (path == NULL)
		return;
	parts = g_strsplit(path, "/", -1);
	n = g_strv_length(parts);
	if (n >= 2) {
		g_autofree gchar *parent = axis_library_name_display(parts[n - 2]);
		const gchar *dash = strstr(parent, " - ");

		if (dash != NULL && dash != parent && dash[3] != '\0') {
			*author = g_strstrip(g_strndup(parent, (gsize)(dash - parent)));
			*title = g_strstrip(g_strdup(dash + 3));
		} else if (n >= 3) {
			*author = axis_library_name_display(parts[n - 3]);
			*title = g_strdup(parent);
		}
	}
	if (*author != NULL && (*author)[0] == '\0')
		g_clear_pointer(author, g_free);
	if (*title != NULL && (*title)[0] == '\0')
		g_clear_pointer(title, g_free);
}

gchar *
axis_books_first_author(const gchar *authors)
{
	const gchar *comma;

	if (authors == NULL)
		return NULL;
	comma = strchr(authors, ',');
	return comma != NULL ? g_strstrip(g_strndup(authors, (gsize)(comma - authors))) : g_strdup(authors);
}

gchar *
axis_books_said_label(
	const gchar *title,
	const gchar *authors
){
	if (title != NULL && authors != NULL)
		return g_strdup_printf("\"%s\" by %s", title, authors);
	if (title != NULL)
		return g_strdup_printf("\"%s\"", title);
	return g_strdup("a book it does not name");
}

/* Whether the folders' names are the file's: it gives no title of its own,
 * or they fit its title and, when it names authors, its authors.  A
 * folder's names never override what a file says of itself. */
static gboolean
folders_fit(
	const AxisBooksSaid *said,
	const gchar         *dir_author,
	const gchar         *dir_title
){
	if (dir_author == NULL || dir_title == NULL)
		return FALSE;
	if (said->title == NULL)
		return TRUE;
	return axis_books_title_fits(said->title, dir_title) &&
		(said->authors == NULL || author_fits(said->authors, dir_author));
}

gboolean
axis_books_match(
	AxisBooks                  *self,
	AxisDbConn                 *conn,
	const AxisMetaProviderInfo *provider,
	const AxisBooksSaid        *said,
	gint64                     *title_id,
	GArray                     *fit,
	AxisBooksFound             *found,
	AxisBooksMatchHow          *how,
	GError                    **error
){
	g_autofree gchar *author = axis_books_first_author(said->authors);
	g_autofree gchar *dir_author = NULL;
	g_autofree gchar *dir_title = NULL;
	gboolean answered = TRUE;
	gboolean by_folders;
	gboolean fits = FALSE;
	gint64 isbn_work = 0;
	guint k;

	*title_id = 0;
	*found = AXIS_BOOKS_FOUND_NONE;
	*how = AXIS_BOOKS_BY_NONE;
	if (said->use_folders)
		axis_books_folder_names(said->path, &dir_author, &dir_title);
	by_folders = folders_fit(said, dir_author, dir_title);
	/* 1. An ISBN the file gives, when its work is the one the file says. */
	if (said->isbn != NULL) {
		if (!by_isbn(self, conn, provider, said, &isbn_work, &fits, &answered, error))
			return FALSE;
		if (isbn_work > 0 && fits) {
			*title_id = isbn_work;
			*found = AXIS_BOOKS_FOUND_ONE;
			*how = AXIS_BOOKS_BY_ISBN;
			return TRUE;
		}
		if (isbn_work <= 0 && !answered) {
			*found = AXIS_BOOKS_FOUND_NO_ANSWER;
			return TRUE;
		}
	}
	/* 2. Another identifier the store knows, when its work is the file's. */
	if (isbn_work <= 0 && said->identifiers != NULL) {
		gint64 work = 0;

		if (!by_identifier(conn, said, &work, error))
			return FALSE;
		if (work > 0) {
			*title_id = work;
			*found = AXIS_BOOKS_FOUND_ONE;
			*how = AXIS_BOOKS_BY_IDENTIFIER;
			return TRUE;
		}
	}
	if (provider == NULL) {
		/* Nothing more can be told without a provider. */
		if (isbn_work > 0) {
			g_array_append_val(fit, isbn_work);
			*found = AXIS_BOOKS_FOUND_ISBN_DIFFERS;
		} else if (said->title != NULL || by_folders) {
			*found = AXIS_BOOKS_FOUND_NO_ANSWER;
		}
		return TRUE;
	}
	/* 3. Its title and authors (the folder's author when it names none: the
	 * title that has to fit is still the file's own). */
	if (said->title != NULL && (author != NULL || dir_author != NULL)) {
		if (!search(self, conn, provider, said->title, author != NULL ? author : dir_author, fit, &answered, error))
			return FALSE;
		if (!answered) {
			*found = AXIS_BOOKS_FOUND_NO_ANSWER;
			return TRUE;
		}
		if (fit->len > 0)
			*how = AXIS_BOOKS_BY_TITLE;
	}
	/* 4. The folder's names, after the file's own words, when they are its. */
	if (fit->len == 0 && by_folders) {
		if (!search(self, conn, provider, dir_title, dir_author, fit, &answered, error))
			return FALSE;
		if (!answered) {
			*found = AXIS_BOOKS_FOUND_NO_ANSWER;
			return TRUE;
		}
		if (fit->len > 0)
			*how = said->title != NULL ? AXIS_BOOKS_BY_TITLE : AXIS_BOOKS_BY_FOLDERS;
	}
	/* An ISBN of another book than the file says: a person chooses, the
	 * ISBN's work first among what fits. */
	if (isbn_work > 0) {
		for (k = 0; k < fit->len && g_array_index(fit, gint64, k) != isbn_work; k++)
			;
		if (k < fit->len)
			g_array_remove_index(fit, k);
		g_array_prepend_val(fit, isbn_work);
		*found = AXIS_BOOKS_FOUND_ISBN_DIFFERS;
		*how = AXIS_BOOKS_BY_NONE;
		return TRUE;
	}
	if (fit->len == 1) {
		*title_id = g_array_index(fit, gint64, 0);
		*found = AXIS_BOOKS_FOUND_ONE;
	} else if (fit->len > 1) {
		*found = AXIS_BOOKS_FOUND_SEVERAL;
	} else if (dir_author != NULL && dir_title != NULL && !by_folders) {
		/* Its folders name another book than it says it is: offered, never
		 * taken (a provider that does not answer now only offers nothing). */
		if (!search(self, conn, provider, dir_title, dir_author, fit, &answered, error))
			return FALSE;
		if (!answered)
			g_array_set_size(fit, 0);
		*found = AXIS_BOOKS_FOUND_FOLDER_DIFFERS;
		*how = AXIS_BOOKS_BY_NONE;
	}
	if (*found != AXIS_BOOKS_FOUND_ONE && *found != AXIS_BOOKS_FOUND_SEVERAL)
		*how = AXIS_BOOKS_BY_NONE;
	return TRUE;
}

gchar *
axis_books_title_key(const gchar *title)
{
	const gchar *colon;
	g_autofree gchar *head = NULL;
	gchar *key;

	if (title == NULL)
		return NULL;
	colon = strchr(title, ':');
	head = colon != NULL && colon > title ? g_strndup(title, (gsize)(colon - title)) : g_strdup(title);
	key = axis_release_title_key(head);
	if (key != NULL && key[0] == '\0')
		g_clear_pointer(&key, g_free);
	return key;
}

gchar *
axis_books_author_key(const gchar *authors)
{
	g_autofree gchar *first = axis_books_first_author(authors);
	gchar *key = first != NULL ? axis_meta_book_words(first) : NULL;

	if (key != NULL && key[0] == '\0')
		g_clear_pointer(&key, g_free);
	return key;
}
