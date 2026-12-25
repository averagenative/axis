/*
 * axis-books-import.c - the books' side of the import pipeline: whose a
 * download is (by its grab), the formats its profile takes, the names it is
 * filed under, whether what its file says of itself is the book, linking
 * the file to the book, and the book's history
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-books-module, stage 1c.)  The pipeline's core (src/import/) knows
 * nothing of books: an owner with book_judge() has its imports run as runs
 * of a book (axis-import-book.c), which take one file of the download, read
 * it from inside (import/axis-book-file.h) and place it, never over another
 * file and never when the book has a file already.  This answers for the
 * book:
 *
 *  - resolve(): the grab that sent the download (never its name); the
 *    formats of the book's profile, best first; its names, "<Author>/
 *    <Title>/<Title> - <Author>.<ext>" with the first author as the provider
 *    gives it and the title with its subtitle, each made safe by the
 *    import's character rule, and "<Title> (<Year>)" for both of two managed
 *    works of one author with one title; its file in the library, if any.
 *  - book_judge(): the matching rule of the search (axis-books-search.c):
 *    the title the file gives must fold to the work's (or to it without its
 *    subtitle, or to an edition's), one of the authors it gives must have
 *    the family name of one of the work's, its language must be one of the
 *    profile's, and an ISBN it gives must not be an edition of another work
 *    the store knows.  An ISBN of an edition of the work settles title,
 *    authors and language.  What the file does not give is not held against
 *    it (a PDF gives nothing), nor a language Axis does not know ("und",
 *    "English (US)"): that is not stated.
 *  - link_file(): the book_file row, with what the file said of itself (each
 *    made to fit its column or dropped: axis_book_file_stored()) and its
 *    SHA-256; the grab closed as imported.  The book is held while it links,
 *    and a book that has a present file already refuses a second
 *    (one_file()).
 *  - stuck(): a file locked by DRM puts the release on the book's blocklist,
 *    closes the grab and queues a search; the download is left where it is.
 */

#include "modules/books/axis-books-private.h"

#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "import/axis-import.h"
#include "library/axis-library-hand.h"
#include "library/axis-library-name.h"
#include "modules/books/axis-books-convert.h"
#include "modules/books/axis-books-mail.h"
#include "release/axis-release.h"
#include "release/axis-release-book.h"
#include "storage/axis-storage-open.h"
#include "storage/axis-volume-guard.h"

/* The longest author's and title's part of a name, in bytes, so that
 * "<Title> - <Author>.kepub.epub" fits the import's budget. */
#define AUTHOR_NAME_MAX 80
#define TITLE_NAME_MAX  100

/* What the check of a book's file compares with (the target's owner data). */
typedef struct
{
	AxisBooks  *self;
	gint64      title_id;
	gchar      *shown;		/* "\"The Saltmere Ledger\" by Ann Example" */
	GPtrArray  *keys;		/* gchar *: the work's title keys, and its editions' */
	GPtrArray  *families;	/* gchar *: its authors' family names */
	GHashTable *isbns;		/* its editions' ISBN-13s */
	gchar     **languages;	/* the profile's (empty: any) */
} BookCheck;

static void
book_check_free(BookCheck *check)
{
	g_free(check->shown);
	g_ptr_array_unref(check->keys);
	g_ptr_array_unref(check->families);
	g_hash_table_unref(check->isbns);
	g_strfreev(check->languages);
	g_free(check);
}

static gchar *
int_text(gint64 value)
{
	return g_strdup_printf("%" G_GINT64_FORMAT, value);
}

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

/* "{epub,azw3}" (text[] of plain words) as a vector. */
static gchar **
array_words(const gchar *array)
{
	g_autofree gchar *inner = NULL;
	gsize n;

	if (array == NULL || array[0] != '{')
		return g_new0(gchar *, 1);
	n = strlen(array);
	if (n <= 2 || array[n - 1] != '}')
		return g_new0(gchar *, 1);
	inner = g_strndup(array + 1, n - 2);
	return g_strsplit(inner, ",", -1);
}

/* (Stage 3.)  The characters that Windows cannot show in a name, over a
 * share: each is "_" in a name Axis gives a book's folder (as Calibre names
 * its own).  The import's rule makes "/" and "\\" a "-" and ":" a " -", and
 * leaves no dot or space at the end. */
static void
windows_safe(gchar *name)
{
	gchar *p;

	for (p = name; *p != '\0'; p++) {
		if (strchr("<>\"|?*", *p) != NULL)
			*p = '_';
	}
}

/* @text made a name by the import's character rule, without the characters
 * Windows cannot show, at most @max bytes (cut after a word when one ends in
 * the second half, else on a character), never empty: @fallback then.  Only
 * a book filed now is named so: a file filed before keeps its name. */
static gchar *
name_part(
	const gchar *text,
	gsize        max,
	const gchar *fallback
){
	g_autofree gchar *clean = axis_import_name_clean(text, -1);
	const gchar *end;

	windows_safe(clean);

	if (strlen(clean) > max) {
		end = clean;
		while (*end != '\0') {
			const gchar *next = g_utf8_next_char(end);

			if ((gsize)(next - clean) > max)
				break;
			end = next;
		}
		{
			g_autofree gchar *cut = g_strndup(clean, (gsize)(end - clean));
			gchar *space = *end != ' ' ? strrchr(cut, ' ') : NULL;
			gsize n;

			if (space != NULL && (gsize)(space - cut) >= max / 2)
				*space = '\0';
			/* (No name ends in the dash or the comma that joined what was cut.) */
			for (n = strlen(cut); n > 0 && strchr(" -,;", cut[n - 1]) != NULL; n--)
				cut[n - 1] = '\0';
			g_free(clean);
			/* (Again: a cut may leave a trailing space or dot.) */
			clean = axis_import_name_clean(cut, -1);
		}
	}
	if (clean[0] == '\0' || !axis_import_name_valid(clean))
		return g_strdup(fallback);
	return g_steal_pointer(&clean);
}

/* The author's and the title's part of a book's names: its first author
 * (@author, nullable, of the id @author_id) and its whole title @title, its
 * subtitle with it, but for a last one that is only a publisher's label ("A
 * Novel").  When another managed work of the same first author has the same
 * title's part, both have their year. */
static gboolean
name_parts(
	AxisDbConn   *conn,
	gint64        book_id,
	const gchar  *title,
	gint64        year,
	const gchar  *author,
	gint64        author_id,
	gchar       **author_part,
	gchar       **title_part,
	GError      **error
){
	g_autofree gchar *whole = axis_books_without_label(title);
	g_autofree gchar *name = name_part(whole, TITLE_NAME_MAX, "Untitled");

	if (author != NULL && year > 0) {
		g_autofree gchar *book_text = int_text(book_id);
		g_autofree gchar *author_text = int_text(author_id);
		g_autofree gchar *key = g_utf8_casefold(name, -1);
		g_autoptr(AxisDbResult) others = NULL;
		const gchar *params[] = { book_text, author_text };
		guint i;

		if (!axis_db_conn_exec(conn, "SELECT t.title FROM book b JOIN meta_title t ON t.id = b.title_id"
		        " WHERE b.id <> $1::bigint AND (SELECT c.author_id FROM meta_book_credit c WHERE c.title_id = t.id"
		        "  AND c.role = 'author' ORDER BY c.position LIMIT 1) = $2::bigint", 2, params, &others, error))
			return FALSE;
		for (i = 0; i < axis_db_result_get_n_rows(others); i++) {
			g_autofree gchar *other = axis_books_without_label(axis_db_result_get_text(others, i, 0));
			g_autofree gchar *other_name = name_part(other, TITLE_NAME_MAX, "Untitled");
			g_autofree gchar *other_key = g_utf8_casefold(other_name, -1);

			if (g_str_equal(key, other_key)) {
				g_autofree gchar *with_year = NULL;

				/* (Cut first, so that the year of a long title is never cut off.) */
				g_free(name);
				name = name_part(whole, TITLE_NAME_MAX - 16, "Untitled");
				with_year = g_strdup_printf("%s (%" G_GINT64_FORMAT ")", name, year);
				g_free(name);
				name = g_steal_pointer(&with_year);
				break;
			}
		}
	}
	*author_part = name_part(author, AUTHOR_NAME_MAX, "Unknown author");
	*title_part = g_steal_pointer(&name);
	return TRUE;
}

gboolean
axis_books_file_place(
	AxisDbConn  *conn,
	gint64       book_id,
	gchar      **author_part,
	gchar      **title_part,
	GError     **error
){
	g_autofree gchar *book_text = int_text(book_id);
	g_autoptr(AxisDbResult) book = NULL;
	const gchar *params[1];

	*author_part = NULL;
	*title_part = NULL;
	params[0] = book_text;
	if (!axis_db_conn_exec(conn, "SELECT t.title, coalesce(t.year, 0), (SELECT a.name FROM meta_book_credit c"
	        " JOIN meta_book_author a ON a.id = c.author_id WHERE c.title_id = t.id AND c.role = 'author'"
	        " ORDER BY c.position LIMIT 1), (SELECT c.author_id FROM meta_book_credit c WHERE c.title_id = t.id"
	        " AND c.role = 'author' ORDER BY c.position LIMIT 1) FROM book b JOIN meta_title t ON t.id = b.title_id"
	        " WHERE b.id = $1::bigint", 1, params, &book, error))
		return FALSE;
	if (axis_db_result_get_n_rows(book) == 0) {
		g_set_error_literal(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND, "there is no such book");
		return FALSE;
	}
	return name_parts(conn, book_id, axis_db_result_get_text(book, 0, 0), row_int(book, 0, 1),
		axis_db_result_get_text(book, 0, 2), row_int(book, 0, 3), author_part, title_part, error);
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
	AxisBooks *self = data;
	g_autoptr(AxisDbResult) grab = NULL;
	g_autoptr(AxisDbResult) book = NULL;
	g_autoptr(AxisDbResult) authors = NULL;
	g_autoptr(AxisDbResult) editions = NULL;
	g_autoptr(AxisDbResult) files = NULL;
	g_autoptr(AxisImportTarget) target = NULL;
	g_autofree gchar *download = int_text(download_id);
	g_autofree gchar *book_text = NULL;
	g_autofree gchar *title_text = NULL;
	g_autofree gchar *author_part = NULL;
	g_autofree gchar *title_part = NULL;
	g_auto(GStrv) formats = NULL;
	const gchar *params[3];
	const gchar *first_author = NULL;
	BookCheck *check;
	gint64 book_id = owner_id;
	gint64 grab_id = 0;
	gchar *grab_release = NULL;
	g_autofree gchar *grab_by = NULL;
	gboolean set_aside = FALSE;
	gboolean bound = FALSE;
	guint n = 0;
	guint i;

	*target_out = NULL;
	*problem = NULL;
	/* Whose it is: the grab that sent it. */
	if (download_id > 0) {
		params[0] = download;
		if (!axis_db_conn_exec(conn, "SELECT g.id, g.book_id, g.release_name, g.set_aside IS NOT NULL, g.bound,"
		        " g.grabbed_by FROM book_grab g WHERE g.download_id = $1::bigint"
		        " ORDER BY g.closed_at IS NULL DESC, g.id DESC LIMIT 1", 1, params, &grab, error))
			return FALSE;
		if (axis_db_result_get_n_rows(grab) > 0) {
			gint64 grabbed_for = row_int(grab, 0, 1);

			if (owner_id <= 0 || owner_id == grabbed_for) {
				book_id = grabbed_for;
				grab_id = row_int(grab, 0, 0);
				grab_release = g_strdup(axis_db_result_get_text(grab, 0, 2));
				axis_db_result_get_boolean(grab, 0, 3, &set_aside);
				axis_db_result_get_boolean(grab, 0, 4, &bound);
				grab_by = g_strdup(axis_db_result_get_text(grab, 0, 5));
			}
		}
	}
	if (book_id <= 0) {
		g_free(grab_release);
		*problem = g_strdup("This download was not grabbed for a book Axis manages.");
		return TRUE;
	}
	book_text = int_text(book_id);
	params[0] = book_text;
	if (!axis_db_conn_exec(conn, "SELECT b.id, b.title_id, t.title, t.year, coalesce(b.root_id, 0), p.formats::text,"
	        " p.languages::text FROM book b JOIN meta_title t ON t.id = b.title_id"
	        " JOIN book_profile p ON p.id = b.profile_id WHERE b.id = $1::bigint", 1, params, &book, error)) {
		g_free(grab_release);
		return FALSE;
	}
	if (axis_db_result_get_n_rows(book) == 0) {
		g_free(grab_release);
		*problem = g_strdup("The book this download was for is not managed any more.");
		return TRUE;
	}
	target = axis_import_target_new();
	target->owner_id = book_id;
	target->grab_id = grab_id;
	target->grab_set_aside = set_aside;
	target->grab_bound = set_aside && bound;
	target->grab_by = g_steal_pointer(&grab_by);
	target->grab_release = grab_release;
	target->title_id = row_int(book, 0, 1);
	target->title = g_strdup(axis_db_result_get_text(book, 0, 2));
	target->year = (gint)row_int(book, 0, 3);
	target->root_id = row_int(book, 0, 4);
	target->label = axis_books_label_of(conn, target->title_id, error);
	if (target->label == NULL)
		return FALSE;
	/* (The film's rules have nothing to say of a book: no profile of
	 * qualities.) */
	target->profile_ok = FALSE;
	formats = array_words(axis_db_result_get_text(book, 0, 5));
	for (i = 0; formats[i] != NULL && n < AXIS_BOOK_N_FORMATS; i++) {
		AxisBookFormat format;

		if (axis_book_format_from_name(formats[i], &format) && format != AXIS_BOOK_FORMAT_NONE)
			target->book_formats[n++] = format;
	}
	target->book_formats[n] = AXIS_BOOK_FORMAT_NONE;

	check = g_new0(BookCheck, 1);
	check->self = self;
	check->title_id = target->title_id;
	check->keys = g_ptr_array_new_with_free_func(g_free);
	check->families = g_ptr_array_new_with_free_func(g_free);
	check->isbns = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	check->languages = axis_books_profile_languages(self, array_words(axis_db_result_get_text(book, 0, 6)));
	target->owner_data = check;
	target->owner_free = (GDestroyNotify)book_check_free;
	title_text = int_text(target->title_id);
	params[0] = title_text;
	if (!axis_db_conn_exec(conn, "SELECT a.name, a.id FROM meta_book_credit c JOIN meta_book_author a"
	        " ON a.id = c.author_id WHERE c.title_id = $1::bigint AND c.role = 'author' ORDER BY c.position LIMIT 20",
	        1, params, &authors, error) ||
	    !axis_db_conn_exec(conn, "SELECT e.isbn13, e.title FROM meta_book_edition e WHERE e.title_id = $1::bigint"
	        " ORDER BY e.id LIMIT 500", 1, params, &editions, error))
		return FALSE;
	axis_books_add_title_keys(check->keys, target->title);
	for (i = 0; i < axis_db_result_get_n_rows(authors); i++)
		axis_books_add_family(check->families, axis_db_result_get_text(authors, i, 0));
	for (i = 0; i < axis_db_result_get_n_rows(editions); i++) {
		const gchar *isbn = axis_db_result_get_text(editions, i, 0);

		if (isbn != NULL)
			g_hash_table_add(check->isbns, g_strdup(isbn));
		axis_books_add_title_keys(check->keys, axis_db_result_get_text(editions, i, 1));
	}
	if (axis_db_result_get_n_rows(authors) > 0)
		first_author = axis_db_result_get_text(authors, 0, 0);
	check->shown = first_author != NULL ? g_strdup_printf("\"%s\" by %s", target->title, first_author) :
		g_strdup_printf("\"%s\"", target->title);

	/* Its names. */
	if (!name_parts(conn, book_id, target->title, target->year, first_author,
	        first_author != NULL ? row_int(authors, 0, 1) : 0, &author_part, &title_part, error))
		return FALSE;
	target->book_author = g_strdup(author_part);
	target->book_title = g_strdup(title_part);
	target->book_stem = g_strdup_printf("%s - %s", title_part, author_part);

	/* Its file in the library now: a book that has one is not imported
	 * again by itself. */
	params[0] = book_text;
	if (!axis_db_conn_exec(conn, "SELECT lf.id, lf.root_id, lf.volume_id, r.rel_path, lf.rel_path, lf.inode, lf.size,"
	        " bf.release_name FROM book_file bf JOIN library_file lf ON lf.id = bf.file_id"
	        " JOIN library_root r ON r.id = lf.root_id WHERE bf.book_id = $1::bigint AND lf.state = 'present'"
	        " ORDER BY lf.id", 1, params, &files, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(files); i++) {
		AxisImportExisting *existing = g_new0(AxisImportExisting, 1);

		existing->library_file_id = row_int(files, i, 0);
		existing->root_id = row_int(files, i, 1);
		existing->volume_id = row_int(files, i, 2);
		existing->root_path = g_strdup(axis_db_result_get_text(files, i, 3));
		existing->rel_path = g_strdup(axis_db_result_get_text(files, i, 4));
		existing->inode = row_int(files, i, 5);
		existing->size = row_int(files, i, 6);
		existing->quality = AXIS_QUALITY_UNKNOWN;
		existing->release_name = g_strdup(axis_db_result_get_text(files, i, 7));
		g_ptr_array_add(target->existing, existing);
	}
	/* Its hand-over to an ingest folder that waits to be taken, or the
	 * latest that was taken (stage 2): a book handed over once is not
	 * handed over or filed again by itself. */
	{
		g_autoptr(AxisDbResult) handed = NULL;

		params[0] = book_text;
		if (!axis_db_conn_exec(conn, "SELECT h.state, h.folder_name, h.name,"
		        " to_char(h.handed_at AT TIME ZONE 'UTC', 'YYYY-MM-DD HH24:MI'),"
		        " to_char(h.taken_at AT TIME ZONE 'UTC', 'YYYY-MM-DD HH24:MI')"
		        " FROM book_handover h WHERE h.book_id = $1::bigint AND h.state IN ('handed', 'not_taken', 'taken')"
		        " ORDER BY h.state = 'taken', h.id DESC LIMIT 1", 1, params, &handed, error))
			return FALSE;
		if (axis_db_result_get_n_rows(handed) > 0) {
			const gchar *state = axis_db_result_get_text(handed, 0, 0);
			g_autofree gchar *shown = axis_library_name_display(axis_db_result_get_text(handed, 0, 2));

			target->book_handed_taken = g_strcmp0(state, "taken") == 0;
			target->book_handed = target->book_handed_taken ?
				g_strdup_printf("The file of %s was handed to the ingest folder %s as %s on %s UTC, and the library "
					"application took it on %s UTC.", target->label, axis_db_result_get_text(handed, 0, 1), shown,
					axis_db_result_get_text(handed, 0, 3), axis_db_result_get_text(handed, 0, 4)) :
				g_strdup_printf("The file of %s was handed to the ingest folder %s as %s on %s UTC, and %s.",
					target->label, axis_db_result_get_text(handed, 0, 1), shown, axis_db_result_get_text(handed, 0, 3),
					g_strcmp0(state, "not_taken") == 0 ? "the library application has not taken it" :
					"it waits there for the library application to take it");
		}
	}
	/* (Stage 3.)  In a Calibre library that Axis reads: the library
	 * application has it, as after a hand-over it took. */
	if (target->book_handed == NULL && target->existing->len == 0) {
		g_autoptr(AxisDbResult) found = NULL;

		params[0] = book_text;
		if (!axis_db_conn_exec(conn, "SELECT cr.name, cb.path FROM book b JOIN book_calibre_book cb"
		        " ON cb.title_id = b.title_id JOIN library_root cr ON cr.id = cb.root_id"
		        " WHERE b.id = $1::bigint AND cb.match_state = 'matched' ORDER BY cb.id LIMIT 1", 1, params, &found,
		        error))
			return FALSE;
		if (axis_db_result_get_n_rows(found) > 0) {
			g_autofree gchar *shown = axis_library_name_display(axis_db_result_get_text(found, 0, 1));

			target->book_handed_taken = TRUE;
			target->book_handed = g_strdup_printf("%s is in the Calibre library %s already, at %s.", target->label,
				axis_db_result_get_text(found, 0, 0), shown);
		}
	}
	*target_out = g_steal_pointer(&target);
	return TRUE;
}

static gboolean
book_judge(
	gpointer                data,
	const AxisImportTarget *target,
	const AxisBookFile     *said,
	gchar                 **contradiction
){
	const BookCheck *check = target->owner_data;
	g_autoptr(GPtrArray) wrong = g_ptr_array_new_with_free_func(g_free);
	gboolean ours = FALSE;
	guint i;

	*contradiction = NULL;
	if (check == NULL)
		return TRUE;
	/* An ISBN: of an edition of the work, it settles the title and the
	 * authors; of another work the store knows, it is that work. */
	for (i = 0; i < said->isbns->len; i++)
		ours = ours || g_hash_table_contains(check->isbns, g_ptr_array_index(said->isbns, i));
	if (!ours && said->isbns->len > 0) {
		AxisDbConn *conn = axis_db_pool_acquire(check->self->pool, NULL);

		for (i = 0; conn != NULL && i < said->isbns->len; i++) {
			g_autoptr(AxisDbResult) other = NULL;
			g_autofree gchar *title = int_text(check->title_id);
			const gchar *params[2];

			params[0] = g_ptr_array_index(said->isbns, i);
			params[1] = title;
			if (axis_db_conn_exec(conn, "SELECT t.title FROM meta_book_edition e JOIN meta_title t ON t.id = e.title_id"
			        " WHERE e.isbn13 = $1 AND e.title_id <> $2::bigint LIMIT 1", 2, params, &other, NULL) &&
			    axis_db_result_get_n_rows(other) > 0) {
				g_ptr_array_add(wrong, g_strdup_printf("its ISBN %s is of another book, \"%s\"",
					(const gchar *)params[0], axis_db_result_get_text(other, 0, 0)));
				break;
			}
		}
		if (conn != NULL)
			axis_db_pool_release(check->self->pool, conn);
	}
	if (!ours && said->title != NULL) {
		g_autoptr(GPtrArray) keys = g_ptr_array_new_with_free_func(g_free);
		gboolean fits = FALSE;

		axis_books_add_title_keys(keys, said->title);
		for (i = 0; i < keys->len && !fits; i++)
			fits = axis_books_has_key(check->keys, g_ptr_array_index(keys, i));
		if (!fits)
			g_ptr_array_add(wrong, g_strdup("its title is not the book's"));
	}
	if (!ours && said->authors->len > 0 && check->families->len > 0) {
		gboolean fits = FALSE;

		for (i = 0; i < said->authors->len && !fits; i++)
			fits = axis_books_names_family(check->families, g_ptr_array_index(said->authors, i));
		if (!fits)
			g_ptr_array_add(wrong, g_strdup(said->authors->len == 1 ? "its author is not one of the book's" :
				"none of its authors is one of the book's"));
	}
	/* Its language: one Axis does not know is not stated, and an ISBN of an
	 * edition of the work outweighs it. */
	if (!ours && said->language != NULL && check->languages[0] != NULL) {
		g_autofree gchar *two = axis_books_language_of(said->language);

		if (two != NULL && !g_strv_contains((const gchar *const *)check->languages, two)) {
			g_autofree gchar *taken = g_strjoinv(", ", check->languages);

			g_ptr_array_add(wrong, g_strdup_printf("its language (%s) is not one its format profile takes (%s)",
				said->language, taken));
		}
	}
	if (wrong->len == 0)
		return TRUE;
	{
		g_autofree gchar *says = axis_book_file_describe(said);
		GString *text = g_string_new(NULL);

		g_string_append_printf(text, "The file says it is %s, and the book is %s: ", says, check->shown);
		for (i = 0; i < wrong->len; i++)
			g_string_append_printf(text, "%s%s", i == 0 ? "" : i + 1 == wrong->len ? " and " : ", ",
				(const gchar *)g_ptr_array_index(wrong, i));
		g_string_append(text, ". If you know it is the right book, import it anyway.");
		*contradiction = g_string_free(text, FALSE);
	}
	return FALSE;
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
	return axis_books_store_event(conn, target->owner_id, target->title_id, target->label, kind, text, user, 0,
		target->grab_id, error);
}

/* The last line of "a book has one file", inside the link's transaction:
 * the book is held until it ends, and a present file of it other than
 * @file_id refuses the link (the run judged that before it placed
 * anything; another way of filing may have linked one since). */
static gboolean
one_file(
	AxisDbConn             *conn,
	const AxisImportTarget *target,
	const gchar            *book,
	const gchar            *file_id,
	GError                **error
){
	g_autoptr(AxisDbResult) held = NULL;
	g_autoptr(AxisDbResult) other = NULL;
	const gchar *params[2];

	params[0] = book;
	params[1] = file_id;
	if (!axis_db_conn_exec(conn, "SELECT 1 FROM book WHERE id = $1::bigint FOR NO KEY UPDATE", 1, params, &held,
	        error))
		return FALSE;
	if (axis_db_result_get_n_rows(held) == 0) {
		g_set_error(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_REFUSED, "%s is not a book Axis manages any more",
			target->label != NULL ? target->label : "The book");
		return FALSE;
	}
	if (!axis_db_conn_exec(conn, "SELECT r.name, lf.rel_path FROM book_file f JOIN library_file lf ON lf.id = f.file_id"
	        " JOIN library_root r ON r.id = lf.root_id WHERE f.book_id = $1::bigint AND f.file_id <> $2::bigint"
	        " AND lf.state = 'present' ORDER BY lf.id LIMIT 1", 2, params, &other, error))
		return FALSE;
	if (axis_db_result_get_n_rows(other) > 0) {
		g_autofree gchar *shown = axis_library_name_display(axis_db_result_get_text(other, 0, 1));

		g_set_error(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_REFUSED, "%s has a file in the library already (%s: "
			"%s), and Axis gives a book one file", target->label != NULL ? target->label : "The book",
			axis_db_result_get_text(other, 0, 0), shown);
		return FALSE;
	}
	return TRUE;
}

/* And of "a book is handed over once" (stage 2): a hand-over of it by
 * another import that waits to be taken refuses a file or another
 * hand-over (a taken one was judged by the run: a person may import
 * anyway). */
static gboolean
no_open_handover(
	AxisDbConn             *conn,
	const AxisImportTarget *target,
	const gchar            *book,
	const gchar            *import,
	GError                **error
){
	g_autoptr(AxisDbResult) open = NULL;
	const gchar *params[2];

	params[0] = book;
	params[1] = import;
	if (!axis_db_conn_exec(conn, "SELECT folder_name FROM book_handover WHERE book_id = $1::bigint"
	        " AND state IN ('handed', 'not_taken') AND import_id IS DISTINCT FROM $2::bigint LIMIT 1", 2, params, &open,
	        error))
		return FALSE;
	if (axis_db_result_get_n_rows(open) > 0) {
		g_set_error(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_REFUSED, "%s was handed to the ingest folder %s, and "
			"that file waits to be taken; Axis gives a book one file", target->label != NULL ? target->label :
			"The book", axis_db_result_get_text(open, 0, 0));
		return FALSE;
	}
	return TRUE;
}

/* A book handed to an ingest folder (stage 2): its book_handover, watched
 * from now on (axis-books-handover.c), and the grab done with. */
static gboolean
link_handover(
	AxisDbConn             *conn,
	const AxisImportTarget *target,
	const AxisImportLinked *linked,
	const gchar            *book,
	const gchar            *import,
	const gchar            *release,
	const gchar            *grab,
	GError                **error
){
	g_autoptr(GString) stored = g_string_new(NULL);
	g_autofree gchar *root = linked->handed_root_id > 0 ? int_text(linked->handed_root_id) : NULL;
	g_autofree gchar *volume = int_text(linked->handed_volume_id);
	g_autofree gchar *size = int_text((gint64)linked->handed_size);
	g_autofree gchar *inode = int_text((gint64)linked->handed_inode);
	g_autofree gchar *folder_name = axis_acquire_text_cut(linked->handed_folder_name != NULL ?
		linked->handed_folder_name : "Ingest folder", 64);
	const gchar *format = axis_book_format_name(linked->book_format);
	const gchar *params[12];

	if (!no_open_handover(conn, target, book, import, error))
		return FALSE;
	axis_library_name_encode(stored, linked->handed_name, strlen(linked->handed_name));
	params[0] = book;
	params[1] = import;
	params[2] = root;
	params[3] = volume;
	params[4] = linked->handed_folder;
	params[5] = folder_name;
	params[6] = stored->str;
	params[7] = format[0] != '\0' ? format : "epub";
	params[8] = size;
	params[9] = inode;
	params[10] = linked->book_sha256;
	params[11] = release;
	/* (An earlier run of this import that recorded it and died: the same.) */
	if (!axis_db_conn_exec(conn, "INSERT INTO book_handover (book_id, import_id, root_id, volume_id, folder,"
	        " folder_name, name, format, size_bytes, inode, sha256, release_name) VALUES ($1::bigint, $2::bigint,"
	        " $3::bigint, $4::bigint, $5, $6, $7, $8, $9::bigint, $10::bigint, $11, $12)"
	        " ON CONFLICT (import_id) DO NOTHING", 12, params, NULL, error))
		return FALSE;
	if (grab == NULL)
		return TRUE;
	params[0] = grab;
	return axis_db_conn_exec(conn, "UPDATE book_grab SET closed_at = now(), close_reason = 'imported',"
		" close_text = 'Handed to an ingest folder.', completed_at = coalesce(completed_at, now())"
		" WHERE id = $1::bigint AND closed_at IS NULL", 1, params, NULL, error);
}

/* In the link's upsert, SAME: the row is this import's own, linked by an
 * earlier run of it that died after (the same file linked again).  Its
 * SHA-256 stays when this run has none; and with KEEP (this run could not
 * read the file again, $12) so does what that run stored of what the file
 * said.  A row of another import (a file at a path that was another's) is
 * written afresh. */
#define SAME "book_file.import_id = EXCLUDED.import_id"
#define KEEP "$12::boolean AND " SAME

static gboolean
link_file(
	gpointer                data,
	AxisDbConn             *conn,
	const AxisImportTarget *target,
	const AxisImportLinked *linked,
	GError                **error
){
	g_autofree gchar *file = int_text(linked->library_file_id);
	g_autofree gchar *book = int_text(target->owner_id);
	g_autofree gchar *import = linked->import_id > 0 ? int_text(linked->import_id) : NULL;
	g_autofree gchar *release = linked->release_name != NULL ? axis_acquire_text_cut(linked->release_name, 300) : NULL;
	g_autofree gchar *language = NULL;
	g_autofree gchar *grab = target->grab_id > 0 ? int_text(target->grab_id) : NULL;
	const gchar *format = axis_book_format_name(linked->book_format);
	/* What the file said, each made to fit its column or dropped
	 * (axis_book_file_stored()), and its language as a code Axis knows. */
	AxisBookFileStored said;
	g_autoptr(AxisDbResult) linked_row = NULL;
	const gchar *params[12];
	gboolean ok;

	if (!one_file(conn, target, book, linked->handed_name != NULL ? "0" : file, error))
		return FALSE;
	if (linked->handed_name != NULL) {
		if (!link_handover(conn, target, linked, book, import, release, grab, error))
			return FALSE;
		/* A wish to send it to a Kindle ends unsent: Axis keeps no copy. */
		axis_books_mail_handed_in(data, conn, target->owner_id);
		return TRUE;
	}
	if (!no_open_handover(conn, target, book, import, error))
		return FALSE;
	axis_book_file_stored(linked->book, &said);
	language = axis_books_language_of(said.language);
	params[0] = book;
	params[1] = file;
	params[2] = format[0] != '\0' ? format : NULL;
	params[3] = language;
	params[4] = linked->book_sha256 != NULL && strlen(linked->book_sha256) == 64 ? linked->book_sha256 : NULL;
	params[5] = said.title;
	params[6] = said.authors;
	params[7] = said.language;
	params[8] = said.isbn;
	params[9] = import;
	params[10] = release;
	/* Not read again (a run taken up after the file was given its name,
	 * whose second read failed): what the first read of this import stored
	 * stays. */
	params[11] = linked->book == NULL ? "true" : "false";
	/* The edition: the one whose ISBN the file gives, of this work. */
	ok = axis_db_conn_exec(conn, "INSERT INTO book_file (book_id, file_id, edition_id, format, language, size_bytes,"
	        " sha256, said_title, said_authors, said_language, said_isbn, came, import_id, release_name)"
	        " SELECT $1::bigint, $2::bigint, (SELECT e.id FROM meta_book_edition e JOIN book b ON b.title_id = e.title_id"
	        "  WHERE b.id = $1::bigint AND e.isbn13 = $9 LIMIT 1),"
	        " coalesce($3, 'epub'), $4, lf.size, $5, $6, $7, $8, $9, 'import', $10::bigint, $11"
	        " FROM library_file lf WHERE lf.id = $2::bigint"
	        " ON CONFLICT (file_id) DO UPDATE SET book_id = EXCLUDED.book_id,"
	        " edition_id = CASE WHEN " KEEP " THEN book_file.edition_id ELSE EXCLUDED.edition_id END,"
	        " format = EXCLUDED.format,"
	        " language = CASE WHEN " KEEP " THEN book_file.language ELSE EXCLUDED.language END,"
	        " size_bytes = EXCLUDED.size_bytes,"
	        " sha256 = CASE WHEN EXCLUDED.sha256 IS NULL AND " SAME " THEN book_file.sha256 ELSE EXCLUDED.sha256 END,"
	        " said_title = CASE WHEN " KEEP " THEN book_file.said_title ELSE EXCLUDED.said_title END,"
	        " said_authors = CASE WHEN " KEEP " THEN book_file.said_authors ELSE EXCLUDED.said_authors END,"
	        " said_language = CASE WHEN " KEEP " THEN book_file.said_language ELSE EXCLUDED.said_language END,"
	        " said_isbn = CASE WHEN " KEEP " THEN book_file.said_isbn ELSE EXCLUDED.said_isbn END,"
	        " came = 'import', import_id = EXCLUDED.import_id, release_name = EXCLUDED.release_name, linked_at = now()"
	        " RETURNING id",
	        12, params, &linked_row, error);
	axis_book_file_stored_clear(&said);
	if (!ok ||
	    /* An import by Axis of a file at a path a person unlinked by hand is
	     * a new file: that decision does not hold for it. */
	    !axis_library_hand_unlink_clear(conn, linked->library_file_id, error))
		return FALSE;
	/* Its EPUB copy, for a file of the MOBI family: after a savepoint, so
	 * that the import never fails or waits because of it (stage 2c). */
	if (axis_books_convert_format(format) && axis_db_result_get_n_rows(linked_row) > 0) {
		gint64 book_file_id = 0;

		axis_db_result_get_int64(linked_row, 0, 0, &book_file_id);
		axis_books_convert_queue_in(data, conn, book_file_id, FALSE);
	}
	/* "Send to <device> when it arrives": after a savepoint, so that the
	 * import never fails because of it (stage 2b). */
	if (axis_db_result_get_n_rows(linked_row) > 0) {
		gint64 book_file_id = 0;

		axis_db_result_get_int64(linked_row, 0, 0, &book_file_id);
		axis_books_mail_arrived_in(data, conn, target->owner_id, book_file_id);
	}
	/* (The book's history has "imported" from the import's own record of it,
	 * through note_event().) */
	if (grab == NULL)
		return TRUE;
	/* The grab is done with. */
	params[0] = grab;
	return axis_db_conn_exec(conn, "UPDATE book_grab SET closed_at = now(), close_reason = 'imported',"
		" close_text = 'Imported into the library.', completed_at = coalesce(completed_at, now())"
		" WHERE id = $1::bigint AND closed_at IS NULL", 1, params, NULL, error);
}

static gboolean
dismissed(
	gpointer                data,
	AxisDbConn             *conn,
	const AxisImportTarget *target,
	const gchar            *user,
	GError                **error
){
	g_autofree gchar *grab = target->grab_id > 0 ? int_text(target->grab_id) : NULL;
	const gchar *params[1];

	if (grab == NULL)
		return TRUE;
	params[0] = grab;
	return axis_db_conn_exec(conn, "UPDATE book_grab SET closed_at = now(), close_reason = 'dismissed',"
		" close_text = 'Its import was dismissed by a person; the download was left with its client.'"
		" WHERE id = $1::bigint AND closed_at IS NULL", 1, params, NULL, error);
}

/* "Delete this download" on the import's page: the grab closed as deleted,
 * the book's history with who, the person's block when ticked. */
static gboolean
download_deleted(
	gpointer                data,
	AxisDbConn             *conn,
	const AxisImportTarget *target,
	const gchar            *user,
	gboolean                block,
	GError                **error
){
	AxisBooks *self = data;

	if (self->acquire == NULL)
		return dismissed(data, conn, target, user, error);
	return axis_acquire_grab_deleted(self->acquire, conn, target->owner_id, target->grab_id, target->grab_release, user,
		block, error);
}

/* The import was blocked, and nothing of it can be imported anyway.  A file
 * locked by DRM: the release goes on the book's blocklist, the grab is
 * closed and a search is queued; the download and its file are left where
 * they are, and the import stays blocked for a person to dismiss.  No book
 * file in the download: a grab by force is let go, as a film's. */
static gboolean
stuck(
	gpointer                data,
	AxisDbConn             *conn,
	const AxisImportTarget *target,
	const gchar            *code,
	const gchar            *text,
	GError                **error
){
	AxisBooks *self = data;
	g_autoptr(AxisDbResult) closed = NULL;
	g_autofree gchar *grab = target->grab_id > 0 ? int_text(target->grab_id) : NULL;
	g_autofree gchar *event = NULL;
	const gchar *params[2];
	gboolean locked = g_strcmp0(code, "book_locked") == 0;

	if (grab == NULL || (!locked && !target->grab_bound))
		return TRUE;
	params[0] = grab;
	params[1] = text;
	if (!axis_db_conn_begin(conn, error))
		return FALSE;
	if (!axis_db_conn_exec(conn, "UPDATE book_grab SET closed_at = now(), close_reason = 'not_imported',"
	        " close_text = left($2, 1000) WHERE id = $1::bigint AND closed_at IS NULL"
	        " RETURNING name_key, info_hash, release_name, indexer", 2, params, &closed, error))
		goto fail;
	if (axis_db_result_get_n_rows(closed) == 0) {
		axis_db_conn_rollback(conn, NULL);
		return TRUE;
	}
	if (locked) {
		g_autofree gchar *why = g_strdup_printf("Its file is locked by DRM. %s", text);

		if (self->acquire == NULL ||
		    !axis_acquire_store_block(self->acquire, conn, target->owner_id, axis_db_result_get_text(closed, 0, 0),
		        axis_db_result_get_text(closed, 0, 1), axis_db_result_get_text(closed, 0, 2),
		        axis_db_result_get_text(closed, 0, 3), "refused", why, target->grab_id, NULL, error))
			goto fail;
		event = g_strdup_printf("The file of %s is locked by DRM: Axis does not import it. The release is on the "
			"blocklist, and the book is searched for again. The download is left with its client; dismiss its "
			"import once you have removed it there.", target->grab_release != NULL ? target->grab_release :
			"the release");
		if (!axis_books_store_event(conn, target->owner_id, target->title_id, target->label, "blocklisted", event,
		        NULL, 0, target->grab_id, error) ||
		    !axis_books_store_enqueue_search(conn, target->owner_id, "retry", NULL, NULL, error))
			goto fail;
	} else {
		event = g_strdup_printf("The grab by force of %s is let go: its import could take no file of the download. "
			"%s The download is left with its client.", target->grab_release != NULL ? target->grab_release :
			"a release", text);
		if (!axis_books_store_event(conn, target->owner_id, target->title_id, target->label, "abandoned", event,
		        NULL, 0, target->grab_id, error))
			goto fail;
	}
	return axis_db_conn_commit(conn, error);

fail:
	axis_db_conn_rollback(conn, NULL);
	return FALSE;
}

/* Whether the grab's release is on the book's blocklist (the import's page). */
static gboolean
block_state(
	gpointer                data,
	AxisDbConn             *conn,
	const AxisImportTarget *target,
	AxisImportBlockState   *state,
	GError                **error
){
	AxisBooks *self = data;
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

gboolean
axis_books_file_seen(
	AxisBooks   *self,
	gint64       volume_id,
	const gchar *root_path,
	const gchar *rel_path,
	gint64       ino,
	gint64       size
){
	const gchar *slash = strrchr(rel_path, '/');
	g_autofree gchar *parent = slash != NULL ? g_strndup(rel_path, (gsize)(slash - rel_path)) : g_strdup("");
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autoptr(GString) name = NULL;
	struct stat st;
	gboolean seen;
	gint saved = 0;
	gint dir = -1;

	if (!axis_library_name_decode(slash != NULL ? slash + 1 : rel_path, &name) || name->len == 0)
		return FALSE;
	guard = axis_volume_guard_acquire(self->storage, volume_id, AXIS_VOLUME_INTENT_READ, NULL);
	if (guard == NULL || axis_storage_open_dir_beneath(axis_volume_guard_get_fd(guard), root_path, parent, &dir, &saved) !=
	    AXIS_STORAGE_OPEN_OK)
		return FALSE;
	seen = fstatat(dir, name->str, &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISREG(st.st_mode) && (gint64)st.st_ino == ino &&
		(gint64)st.st_size == size;
	close(dir);
	return seen;
}

/* The present files of the book @book other than @file (its book_file
 * rows): the file's path, its folder's name and its disk's; and where it is,
 * to look at it (is_seen()). */
#define OTHER_FILES_SQL \
	"SELECT f.rel_path, r.name, v.name, f.volume_id, r.rel_path, f.inode, f.size FROM book_file bf" \
	" JOIN library_file f ON f.id = bf.file_id" \
	" JOIN library_root r ON r.id = f.root_id JOIN volume v ON v.id = r.volume_id" \
	" WHERE bf.book_id = $1::bigint AND f.state = 'present' AND bf.file_id <> ALL($2::bigint[])" \
	" ORDER BY f.id"

/* Whether the file at @row of OTHER_FILES_SQL is on its disk now. */
static gboolean
is_seen(
	AxisBooks    *self,
	AxisDbResult *others,
	guint         row
){
	return axis_books_file_seen(self, row_int(others, row, 3), axis_db_result_get_text(others, row, 4),
		axis_db_result_get_text(others, row, 0), row_int(others, row, 5), row_int(others, row, 6));
}

/* That a file of the book is not deleted because the other, or the others,
 * that the library lists for it are not on their disks: the first of
 * @others is named. */
static gchar *
none_seen_text(AxisDbResult *others)
{
	g_autofree gchar *shown = axis_library_name_display(axis_db_result_get_text(others, 0, 0));
	guint n = axis_db_result_get_n_rows(others);

	return g_strdup_printf("Axis cannot see the book's other file%s on %s disk now (%s, in the library folder %s on the "
		"disk %s%s), so this one may be the only one there is, and Axis does not delete it. Scan the library, then look "
		"again.", n == 1 ? "" : "s", n == 1 ? "its" : "their", shown, axis_db_result_get_text(others, 0, 1),
		axis_db_result_get_text(others, 0, 2), n == 1 ? "" : n == 2 ? ", and one more" : ", and more");
}

/* (Stage 3, Duplicates of books.)  On @conn: the book the library file
 * @file_id is a file of, for the page of the file and its deletion; Axis
 * asks no search of a book from there.  The file can be deleted from its
 * page only while another file of the book stays, seen on its disk now (this
 * is asked again in the deletion's transaction): the review says which, and
 * that nothing is searched for. */
static gboolean
file_title(
	gpointer              data,
	AxisDbConn           *conn,
	gint64                file_id,
	AxisImportFileTitle  *title,
	GError              **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(AxisDbResult) others = NULL;
	g_autofree gchar *file = int_text(file_id);
	g_autofree gchar *book = NULL;
	g_autofree gchar *files = NULL;
	const gchar *params[2];
	guint first = 0;
	guint seen = 0;
	guint i;

	params[0] = file;
	if (!axis_db_conn_exec(conn, "SELECT b.id, b.title_id FROM book_file bf JOIN book b ON b.id = bf.book_id"
	        " WHERE bf.file_id = $1::bigint", 1, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0)
		return TRUE;
	title->owner_id = row_int(row, 0, 0);
	title->item_id = 0;
	title->title_id = row_int(row, 0, 1);
	title->title_label = axis_books_label_of(conn, title->title_id, error);
	if (title->title_label == NULL)
		return FALSE;
	title->label = g_strdup(title->title_label);
	title->href = g_strdup_printf("/books/%" G_GINT64_FORMAT, title->owner_id);
	book = int_text(title->owner_id);
	files = g_strdup_printf("{%s}", file);
	params[0] = book;
	params[1] = files;
	if (!axis_db_conn_exec(conn, OTHER_FILES_SQL, 2, params, &others, error))
		return FALSE;
	if (axis_db_result_get_n_rows(others) == 0) {
		title->kept_why = g_strdup_printf("This is the last file of %s that Axis has, so Axis does not delete it from "
			"here: the book would be left with no file. To be rid of the book, remove it on its page.",
			title->title_label);
		return TRUE;
	}
	/* Those that are on their disks now: what the index lists may be gone
	 * since the last scan, and this file the only one. */
	for (i = 0; i < axis_db_result_get_n_rows(others); i++) {
		if (!is_seen(data, others, i))
			continue;
		if (seen++ == 0)
			first = i;
	}
	if (seen == 0) {
		title->kept_why = none_seen_text(others);
	} else {
		g_autofree gchar *shown = axis_library_name_display(axis_db_result_get_text(others, first, 0));

		title->stays = g_strdup_printf("%s keeps %s: %s, in the library folder %s on the disk %s%s. So the book stays "
			"in the library, and Axis searches for nothing.", title->title_label, seen == 1 ? "its other file" :
			"its other files", shown, axis_db_result_get_text(others, first, 1), axis_db_result_get_text(others, first, 2),
			seen == 1 ? "" : seen == 2 ? ", and one more" : ", and more");
	}
	return TRUE;
}

/* (Stage 3.)  In the deletion's transaction: the book held, and refused
 * while a download of it is on the way or a file named is no longer the
 * book's.  Nothing else of the book is judged: a deletion from a file's page
 * asks a person, who sees which book it is. */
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
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(AxisDbResult) gone = NULL;
	g_autoptr(AxisDbResult) left = NULL;
	g_autoptr(GString) array = g_string_new("{");
	g_autofree gchar *book = int_text(owner_id);
	const gchar *params[2];
	guint i;

	(void)item_id;
	(void)others;
	*refusal = NULL;
	params[0] = book;
	if (!axis_db_conn_exec(conn, "SELECT 1 FROM book WHERE id = $1::bigint FOR UPDATE", 1, params, NULL, error) ||
	    !axis_db_conn_exec(conn, "SELECT release_name FROM book_grab WHERE book_id = $1::bigint AND closed_at IS NULL"
	        " LIMIT 1", 1, params, &rows, error))
		return FALSE;
	if (axis_db_result_get_n_rows(rows) > 0) {
		*refusal = g_strdup_printf("A download for this book is on the way (%s), and its import may file these very "
			"files. Wait for it, or remove that download on the Downloads page, then look again.",
			axis_db_result_get_text(rows, 0, 0) != NULL ? axis_db_result_get_text(rows, 0, 0) : "a release");
		return TRUE;
	}
	if (remove == NULL || remove->len == 0)
		return TRUE;
	for (i = 0; i < remove->len; i++)
		g_string_append_printf(array, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "", g_array_index(remove, gint64, i));
	g_string_append_c(array, '}');
	params[1] = array->str;
	if (!axis_db_conn_exec(conn, "SELECT 1 FROM book_file WHERE book_id = $1::bigint ORDER BY file_id FOR UPDATE", 1,
	        params, NULL, error) ||
	    !axis_db_conn_exec(conn, "SELECT u.id FROM unnest($2::bigint[]) u(id) WHERE NOT EXISTS (SELECT 1 FROM book_file"
	        " bf WHERE bf.file_id = u.id AND bf.book_id = $1::bigint) LIMIT 1", 2, params, &gone, error) ||
	    !axis_db_conn_exec(conn, OTHER_FILES_SQL, 2, params, &left, error))
		return FALSE;
	if (axis_db_result_get_n_rows(gone) > 0)
		*refusal = g_strdup("The file is no longer linked to this book: its link changed while the request was "
			"checked. Nothing was removed: look again.");
	/* Read under the book's lock: the book keeps another file, or nothing
	 * goes (two pages that each delete one of two copies leave one). */
	else if (axis_db_result_get_n_rows(left) == 0)
		*refusal = g_strdup("This is the last file of the book that Axis has: nothing was deleted, so that the book "
			"keeps a file. To be rid of the book, remove it on its page.");
	else {
		for (i = 0; i < axis_db_result_get_n_rows(left) && !is_seen(data, left, i); i++)
			;
		if (i == axis_db_result_get_n_rows(left))
			*refusal = none_seen_text(left);
	}
	return TRUE;
}

static const AxisImportOwnerInfo owner_info = {
	AXIS_BOOKS_MODULE_ID,
	"book",
	resolve,
	NULL,	/* name_matches: a book's file is judged by what it says (book_judge) */
	link_file,
	note_event,
	dismissed,
	NULL,	/* list: a book's download is not imported by hand (yet) */
	NULL,	/* match: a book's download gives one file */
	NULL,
	stuck,
	NULL,	/* assign_read, assigned: one file is the book */
	NULL,
	NULL,	/* assign_lock, assign_claimed */
	NULL,
	NULL,	/* dup_list: Books lists its duplicates itself (axis-books-duplicates.c) */
	dup_guard,	/* (for the deletion of one file from its page) */
	download_deleted,
	NULL,	/* file_link */
	file_title,
	NULL,	/* search_now: no search of a book from a file's page */
	NULL,	/* own_folder: a book is filed under the names Axis gives */
	book_judge,
	block_state,
	NULL,	/* album_decide: the Music module's */
	NULL	/* album_tag: the Music module's */
};

void
axis_books_set_import(
	AxisBooks  *self,
	AxisImport *import
){
	g_return_if_fail(self != NULL);

	self->import = import;
	if (import != NULL)
		axis_import_add_owner(import, &owner_info, self);
}

/* The follow-up's part: an import for every completed grab, and another
 * look at those that wait. */
gboolean
axis_books_request_imports(
	AxisBooks                *self,
	AxisAcquireFollowReport  *report,
	GError                  **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	AxisDbConn *conn;
	gboolean ok = TRUE;
	guint i;

	if (self->import == NULL)
		return TRUE;
	if (!axis_db_pool_exec(self->pool, "SELECT g.download_id FROM book_grab g JOIN download d ON d.id = g.download_id"
	        " WHERE g.closed_at IS NULL AND g.completed_at IS NOT NULL AND d.state = 'completed' ORDER BY g.id LIMIT 200",
	        0, NULL, &rows, error))
		return FALSE;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	/* Imports that wait are looked at again when due (the movies' follow-up
	 * does it too; a job queued already is not queued twice). */
	ok = axis_import_requeue_due(self->import, conn, NULL, error);
	for (i = 0; ok && i < axis_db_result_get_n_rows(rows); i++) {
		gboolean created = FALSE;

		ok = axis_import_request(self->import, conn, AXIS_BOOKS_MODULE_ID, row_int(rows, i, 0), NULL, &created,
			error);
		if (ok && created && report != NULL)
			report->imports++;
	}
	axis_db_pool_release(self->pool, conn);
	return ok;
}
