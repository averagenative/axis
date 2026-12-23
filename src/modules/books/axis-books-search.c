/*
 * axis-books-search.c - the books' side of the acquisition layer: what a
 * book wants, how a release's name is read and matched to the work, how the
 * book's format profile decides and ranks its releases, the claim and the
 * history; the books.search job's work and an administrator's grab
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The search itself (asking the indexers, storing every release with its
 * verdict, claiming, fetching and sending once, following the download) is
 * the acquisition layer's (src/acquire/), as a film's is.  What a book
 * brings (add-books-module, design.md sections 3 and 4):
 *
 *  - load(): the book, its format profile and its library folder; nothing
 *    is asked by itself while a grab of it is in flight, before it is out,
 *    while it is not monitored or while it has no library folder.
 *  - prepare(): the book's whole record (its people and editions), the
 *    other works of its authors that Axis knows and the provider's answers
 *    for its title, and the request: the indexer layer's book query, by
 *    author and title.
 *  - The reader and the matcher (the AxisAcquireOwnJudge's read()): a name
 *    is read by the book name reader, never the film reader.  A release is
 *    this book when its title, folded as titles are, is the work's title,
 *    its title without the subtitle or an edition's title in a language of
 *    the profile; when the family name of one of the work's authors is in
 *    its author part (anywhere in the name when it has none); and when no
 *    other work of those authors, or of the provider's answers, fits as
 *    well.  An ISBN its indexer states settles it: an edition of the work is
 *    this book, an edition of another work is not.
 *  - The decision (decide()): the fixed rules (not this book, a pack, a
 *    summary, a study guide, an audio release, outside the book categories,
 *    a program's name) and the profile's (a format it does not take, none
 *    stated when it wants one, a language, the largest size, under 10 KiB,
 *    the Usenet retention, a word it refuses); the ranking keys: the place
 *    of the format, retail first when preferred, the preferred kind of
 *    source, the most seeders (a torrent) or the youngest (Usenet), the
 *    newest.
 *  - claim_check(): the book still there, and no grab of it open (the
 *    unique index book_grab_one_open refuses a second besides).
 *  - follow_more(): an import for each completed download
 *    (axis-books-import.c), which checks its file and files it.
 *  - A book with a file in the library is not searched for by itself, and
 *    a person's grab of it is blocked at its import (no replacement yet).
 */

#include "modules/books/axis-books-private.h"
#include "modules/books/axis-books-irc.h"
#include "modules/books/axis-books-source.h"

#include <string.h>

#include "release/axis-release-book.h"

/* The smallest release that can hold a book. */
#define MIN_BOOK_BYTES 10240

/* Works of the same authors read for the matcher, at most. */
#define MAX_OTHER_WORKS 500

/* Another work a release could be: its title's keys and its authors'
 * family names. */
typedef struct
{
	gchar     *title;
	gchar     *author;	/* nullable: its first author */
	GPtrArray *keys;
	GPtrArray *families;
} OtherWork;

static void
other_work_free(OtherWork *other)
{
	g_free(other->title);
	g_free(other->author);
	g_ptr_array_unref(other->keys);
	g_ptr_array_unref(other->families);
	g_free(other);
}

/* What a book's search holds (the want's data). */
typedef struct
{
	AxisBooks           *self;
	gint64               book_id;
	gint64               title_id;
	gboolean             by_hand;	/* a manual search, or a grab by hand */
	gboolean             person;	/* a person's search, by hand or not */
	gchar               *title;
	gchar               *author;	/* nullable: its first author */
	/* Its format profile. */
	AxisBookFormat       formats[AXIS_BOOK_N_FORMATS];
	guint                n_formats;
	gboolean             unstated_ok;
	gchar              **languages;
	gint64               max_bytes;
	gboolean             prefer_retail;
	gchar              **refused_words;
	/* What its releases are matched against (prepare()). */
	AxisMetaTitleAnswer  record;
	GPtrArray           *compared;	/* AxisMetaTitle, owned: the other works, for the count */
	GPtrArray           *keys;		/* gchar *: this work's title keys */
	GPtrArray           *families;	/* gchar *: its authors' family names */
	GPtrArray           *others;	/* OtherWork */
	GHashTable          *isbns;		/* its editions' ISBN-13s */
	GHashTable          *isbn_owners;	/* ISBN -> another work's title ("": none known) */
	gchar               *isbn;		/* one of its editions', for a direct source's search */
	GHashTable          *direct;	/* nullable: what a direct source says of a release, by its id */
} Book;

static void
book_free(Book *book)
{
	g_free(book->title);
	g_free(book->author);
	g_strfreev(book->languages);
	g_strfreev(book->refused_words);
	axis_meta_title_answer_clear(&book->record);
	g_clear_pointer(&book->compared, g_ptr_array_unref);
	g_clear_pointer(&book->keys, g_ptr_array_unref);
	g_clear_pointer(&book->families, g_ptr_array_unref);
	g_clear_pointer(&book->others, g_ptr_array_unref);
	g_clear_pointer(&book->isbns, g_hash_table_unref);
	g_clear_pointer(&book->isbn_owners, g_hash_table_unref);
	g_clear_pointer(&book->direct, g_hash_table_unref);
	g_free(book->isbn);
	g_free(book);
}

/* What a release's name says, and the format it would be taken in (the
 * considered release's data). */
typedef struct
{
	AxisReleaseBook *name;
	AxisBookFormat   format;	/* the best of its formats the profile takes, else its first */
	gint             place;	/* that format's place in the profile, -1: none taken */
	gboolean         audio;	/* its indexer files it as an audiobook */
} Read;

static void
read_free(Read *read)
{
	axis_release_book_free(read->name);
	g_free(read);
}

/* ── Words ──────────────────────────────────────────────────────── */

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

/* Adds @text's title key to @keys, once. */
void
axis_books_add_key(
	GPtrArray   *keys,
	const gchar *text
){
	g_autofree gchar *key = axis_release_title_key(text);
	guint i;

	if (key == NULL || key[0] == '\0')
		return;
	for (i = 0; i < keys->len; i++) {
		if (strcmp(g_ptr_array_index(keys, i), key) == 0)
			return;
	}
	g_ptr_array_add(keys, g_steal_pointer(&key));
}

/* A title's keys: as it is, and without what follows a colon (its own
 * subtitle). */
void
axis_books_add_title_keys(
	GPtrArray   *keys,
	const gchar *title
){
	const gchar *colon;

	if (title == NULL)
		return;
	axis_books_add_key(keys, title);
	colon = strchr(title, ':');
	if (colon != NULL && colon > title) {
		g_autofree gchar *head = g_strndup(title, (gsize)(colon - title));

		axis_books_add_key(keys, head);
	}
}

gboolean
axis_books_has_key(
	const GPtrArray *keys,
	const gchar     *key
){
	guint i;

	for (i = 0; key != NULL && key[0] != '\0' && i < keys->len; i++) {
		if (strcmp(g_ptr_array_index(keys, i), key) == 0)
			return TRUE;
	}
	return FALSE;
}

/* The family name of a person, folded: the last word of the name that is
 * not a suffix ("Ann Example" -> "example"; "Example, Ann" too); %NULL for
 * none. */
static gchar *
family_of(const gchar *name)
{
	static const gchar *const suffixes[] = { "jr", "sr", "ii", "iii", "iv", NULL };
	g_autofree gchar *natural = axis_books_author_natural(name);
	g_autofree gchar *words = axis_books_name_words(natural);
	g_auto(GStrv) parts = NULL;
	gint n;

	if (words == NULL)
		return NULL;
	parts = g_strsplit(words, " ", -1);
	n = (gint)g_strv_length(parts);
	while (n > 1 && g_strv_contains(suffixes, parts[n - 1]))
		n--;
	if (n < 1 || strlen(parts[n - 1]) < 2)
		return NULL;
	return g_strdup(parts[n - 1]);
}

void
axis_books_add_family(
	GPtrArray   *families,
	const gchar *name
){
	g_autofree gchar *family = family_of(name);
	guint i;

	if (family == NULL)
		return;
	for (i = 0; i < families->len; i++) {
		if (strcmp(g_ptr_array_index(families, i), family) == 0)
			return;
	}
	g_ptr_array_add(families, g_steal_pointer(&family));
}

GPtrArray *
axis_books_family_words(const gchar *text)
{
	GPtrArray *found = g_ptr_array_new_with_free_func(g_free);
	g_autofree gchar *words = axis_books_name_words(text);
	g_autofree gchar *spaced = axis_meta_book_words(text);
	g_auto(GStrv) names = NULL;
	g_auto(GStrv) parts = NULL;
	guint i;

	if (words == NULL)
		return found;
	names = g_strsplit(words, " ", -1);
	for (i = 0; names[i] != NULL; i++)
		g_ptr_array_add(found, g_strdup(names[i]));
	/* A hyphen written as a space ("Se ri" for "Se-ri"): two words of the
	 * text joined are the family name. */
	parts = g_strsplit(spaced != NULL ? spaced : "", " ", -1);
	for (i = 0; parts[i] != NULL && parts[i + 1] != NULL; i++)
		g_ptr_array_add(found, g_strconcat(parts[i], parts[i + 1], NULL));
	return found;
}

gboolean
axis_books_words_name_family(
	const GPtrArray *families,
	const GPtrArray *words
){
	guint i;
	guint j;

	for (i = 0; i < families->len; i++) {
		for (j = 0; j < words->len; j++) {
			if (strcmp(g_ptr_array_index(families, i), g_ptr_array_index(words, j)) == 0)
				return TRUE;
		}
	}
	return FALSE;
}

/* Whether one of @families is a word of @text (folded). */
gboolean
axis_books_names_family(
	const GPtrArray *families,
	const gchar     *text
){
	g_autoptr(GPtrArray) words = axis_books_family_words(text);

	return axis_books_words_name_family(families, words);
}

/* An edition's language (ISO 639, two or three letters) as two letters, for
 * the profile's languages. */
const gchar *
axis_books_language_two(const gchar *code)
{
	static const struct
	{
		const gchar *three;
		const gchar *two;
	} codes[] = {
		{ "eng", "en" }, { "ger", "de" }, { "deu", "de" }, { "fre", "fr" }, { "fra", "fr" }, { "spa", "es" },
		{ "ita", "it" }, { "dut", "nl" }, { "nld", "nl" }, { "por", "pt" }, { "rus", "ru" }, { "pol", "pl" },
		{ "swe", "sv" }, { "dan", "da" }, { "nor", "no" }, { "fin", "fi" }, { "jpn", "ja" }, { "chi", "zh" },
		{ "zho", "zh" }, { "kor", "ko" }, { "cze", "cs" }, { "ces", "cs" }, { "hun", "hu" }, { "tur", "tr" },
		{ "gre", "el" }, { "ell", "el" }
	};
	guint i;

	if (code == NULL || strlen(code) == 2)
		return code;
	for (i = 0; i < G_N_ELEMENTS(codes); i++) {
		if (strcmp(codes[i].three, code) == 0)
			return codes[i].two;
	}
	return code;
}

/* Whether the profile takes @code (an empty list takes every language; a
 * language not known takes the profile's). */
static gboolean
language_taken(
	const Book  *book,
	const gchar *code
){
	const gchar *two = axis_books_language_two(code);

	if (book->languages == NULL || book->languages[0] == NULL || code == NULL)
		return TRUE;
	return g_strv_contains((const gchar *const *)book->languages, two) ||
		g_strv_contains((const gchar *const *)book->languages, code);
}

/* "EPUB, AZW3 and MOBI". */
static gchar *
formats_words(
	const AxisBookFormat *formats,
	guint                 n
){
	g_autoptr(GString) text = g_string_new(NULL);
	guint i;

	for (i = 0; i < n; i++)
		g_string_append_printf(text, "%s%s", i == 0 ? "" : i + 1 == n ? " and " : ", ",
			axis_book_format_label(formats[i]));
	return g_strdup(text->str);
}

/* The formats @mask names, in their order. */
static gchar *
mask_words(guint mask)
{
	AxisBookFormat formats[AXIS_BOOK_N_FORMATS];
	guint n = 0;
	gint f;

	for (f = AXIS_BOOK_FORMAT_EPUB; f < AXIS_BOOK_N_FORMATS; f++) {
		if ((mask & AXIS_BOOK_FORMAT_BIT(f)) != 0)
			formats[n++] = (AxisBookFormat)f;
	}
	return formats_words(formats, n);
}

/* ── load() ─────────────────────────────────────────────────────── */

static gboolean
load(
	gpointer                  data,
	AxisDbConn               *conn,
	const AxisAcquireTarget  *target,
	AxisAcquireWant         **want_out,
	const gchar             **skip,
	GError                  **error
){
	AxisBooks *self = data;
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, target->owner_id);
	g_auto(GStrv) formats = NULL;
	const gchar *params[1];
	AxisAcquireWant *want;
	gboolean monitored = FALSE;
	gboolean future = FALSE;
	gboolean open = FALSE;
	gboolean has_file = FALSE;
	const gchar *handed = NULL;
	const gchar *calibre = NULL;
	Book *book;
	guint i;

	*want_out = NULL;
	*skip = NULL;
	params[0] = id;
	if (!axis_db_conn_exec(conn, "SELECT b.id, b.title_id, t.title, b.monitored,"
	        " coalesce(t.release_date > current_date, false), b.profile_id, p.name, p.formats::text, p.unstated_ok,"
	        " p.languages::text, p.max_bytes, p.prefer_retail, p.refused_words::text, coalesce(b.root_id, 0), r.name,"
	        " coalesce(r.volume_id, 0), v.name,"
	        " EXISTS (SELECT 1 FROM book_grab g WHERE g.book_id = b.id AND g.closed_at IS NULL),"
	        " (SELECT a.name FROM meta_book_credit c JOIN meta_book_author a ON a.id = c.author_id"
	        "  WHERE c.title_id = t.id AND c.role = 'author' ORDER BY c.position LIMIT 1),"
	        " EXISTS (SELECT 1 FROM book_file bf JOIN library_file lf ON lf.id = bf.file_id"
	        "  WHERE bf.book_id = b.id AND lf.state = 'present'),"
	        " (SELECT h.state FROM book_handover h WHERE h.book_id = b.id AND h.state IN ('handed', 'not_taken', 'taken')"
	        "  ORDER BY h.state = 'taken', h.id DESC LIMIT 1),"
	        " (SELECT cr.name FROM book_calibre_book cb JOIN library_root cr ON cr.id = cb.root_id"
	        "  WHERE cb.title_id = b.title_id AND cb.match_state = 'matched' ORDER BY cb.id LIMIT 1)"
	        " FROM book b JOIN meta_title t ON t.id = b.title_id JOIN book_profile p ON p.id = b.profile_id"
	        " LEFT JOIN library_root r ON r.id = b.root_id LEFT JOIN volume v ON v.id = r.volume_id"
	        " WHERE b.id = $1::bigint", 1, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0) {
		*skip = "the book was removed";
		return TRUE;
	}
	book = g_new0(Book, 1);
	book->self = self;
	book->by_hand = target->by_hand;
	book->person = target->person;
	axis_db_result_get_int64(row, 0, 0, &book->book_id);
	axis_db_result_get_int64(row, 0, 1, &book->title_id);
	book->title = g_strdup(axis_db_result_get_text(row, 0, 2));
	axis_db_result_get_boolean(row, 0, 3, &monitored);
	axis_db_result_get_boolean(row, 0, 4, &future);
	formats = array_words(axis_db_result_get_text(row, 0, 7));
	for (i = 0; formats[i] != NULL && book->n_formats < AXIS_BOOK_N_FORMATS; i++) {
		AxisBookFormat format;

		if (axis_book_format_from_name(formats[i], &format) && format != AXIS_BOOK_FORMAT_NONE)
			book->formats[book->n_formats++] = format;
	}
	axis_db_result_get_boolean(row, 0, 8, &book->unstated_ok);
	book->languages = array_words(axis_db_result_get_text(row, 0, 9));
	axis_db_result_get_int64(row, 0, 10, &book->max_bytes);
	axis_db_result_get_boolean(row, 0, 11, &book->prefer_retail);
	book->refused_words = array_words(axis_db_result_get_text(row, 0, 12));
	axis_db_result_get_boolean(row, 0, 17, &open);
	book->author = g_strdup(axis_db_result_get_text(row, 0, 18));
	axis_db_result_get_boolean(row, 0, 19, &has_file);
	handed = axis_db_result_get_text(row, 0, 20);
	calibre = axis_db_result_get_text(row, 0, 21);

	want = axis_acquire_want_new();
	want->owner_id = book->book_id;
	want->title_id = book->title_id;
	want->label = book->author != NULL ? g_strdup_printf("%s by %s", book->title, book->author) :
		g_strdup(book->title);
	want->in_flight = open;
	axis_db_result_get_int64(row, 0, 5, &want->profile_id);
	want->profile_name = g_strdup(axis_db_result_get_text(row, 0, 6));
	want->profile_usable = book->n_formats > 0;
	axis_db_result_get_int64(row, 0, 13, &want->root_id);
	want->root_name = g_strdup(axis_db_result_get_text(row, 0, 14));
	axis_db_result_get_int64(row, 0, 15, &want->volume_id);
	want->volume_name = g_strdup(axis_db_result_get_text(row, 0, 16));
	g_array_append_val(want->pace_ids, book->book_id);
	want->data = book;
	want->data_free = (GDestroyNotify)book_free;
	/* With no library folder nothing is searched for, a person's look
	 * included: a book is filed into its folder (the shared code's words
	 * would say that a folder it had was removed). */
	if (want->root_id == 0)
		*skip = "it has no library folder for Books: choose one under Settings on its page";
	/* A person's own look or grab: whatever the automatic rules say now (a
	 * grab by hand is still refused while one is in flight). */
	else if (!target->by_hand && open)
		*skip = "a grab of it is in flight";
	/* Once it has a file, never by itself (whatever its format). */
	else if (!target->by_hand && has_file)
		*skip = "it has a file in the library";
	/* Nor once a Calibre library that Axis reads holds it (stage 3). */
	else if (!target->by_hand && calibre != NULL)
		*skip = "it is in a Calibre library that Axis reads";
	/* Nor once it was handed to an ingest folder (stage 2): taken, or
	 * waiting to be. */
	else if (!target->by_hand && g_strcmp0(handed, "taken") == 0)
		*skip = "it was handed to the library application, which took it";
	else if (!target->by_hand && handed != NULL)
		*skip = "its file waits in an ingest folder for the library application to take it";
	else if (!target->by_hand && !monitored)
		*skip = "it is not monitored";
	else if (!target->by_hand && future)
		*skip = "it is not out yet";
	*want_out = want;
	return TRUE;
}

/* ── prepare() ──────────────────────────────────────────────────── */

/* The other works of the book's authors that Axis knows. */
static gboolean
read_other_works(
	AxisBooks  *self,
	Book       *book,
	GError    **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *title = g_strdup_printf("%" G_GINT64_FORMAT, book->title_id);
	g_autofree gchar *limit = g_strdup_printf("%d", MAX_OTHER_WORKS);
	const gchar *params[2];
	guint i;

	params[0] = title;
	params[1] = limit;
	if (!axis_db_pool_exec(self->pool, "SELECT t.title, t.subtitle,"
	        " (SELECT string_agg(a.name, '|' ORDER BY c3.position) FROM meta_book_credit c3"
	        "  JOIN meta_book_author a ON a.id = c3.author_id WHERE c3.title_id = t.id AND c3.role = 'author')"
	        " FROM meta_title t WHERE t.kind = 'book' AND t.id <> $1::bigint AND t.id IN (SELECT c2.title_id"
	        "  FROM meta_book_credit c JOIN meta_book_credit c2 ON c2.author_id = c.author_id"
	        "  WHERE c.title_id = $1::bigint AND c.role = 'author' AND c2.role = 'author')"
	        " ORDER BY t.id LIMIT $2::integer", 2, params, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		OtherWork *other = g_new0(OtherWork, 1);
		const gchar *subtitle = axis_db_result_get_text(rows, i, 1);
		g_auto(GStrv) names = g_strsplit(axis_db_result_get_text(rows, i, 2) != NULL ?
			axis_db_result_get_text(rows, i, 2) : "", "|", -1);
		guint j;

		other->title = g_strdup(axis_db_result_get_text(rows, i, 0));
		other->keys = g_ptr_array_new_with_free_func(g_free);
		other->families = g_ptr_array_new_with_free_func(g_free);
		axis_books_add_title_keys(other->keys, other->title);
		if (subtitle != NULL) {
			g_autofree gchar *whole = g_strdup_printf("%s: %s", other->title, subtitle);

			axis_books_add_key(other->keys, whole);
		}
		for (j = 0; names[j] != NULL; j++) {
			if (names[j][0] == '\0')
				continue;
			if (other->author == NULL)
				other->author = g_strdup(names[j]);
			axis_books_add_family(other->families, names[j]);
		}
		g_ptr_array_add(book->others, other);
	}
	return TRUE;
}

/* A provider's answer for the title, as another work to tell apart. */
static void
add_answer(
	Book                *book,
	const AxisMetaTitle *title
){
	OtherWork *other = g_new0(OtherWork, 1);
	guint i;

	other->title = g_strdup(title->title);
	other->keys = g_ptr_array_new_with_free_func(g_free);
	other->families = g_ptr_array_new_with_free_func(g_free);
	axis_books_add_title_keys(other->keys, title->title);
	for (i = 0; title->book != NULL && title->book->credits != NULL && i < title->book->credits->len; i++) {
		const AxisMetaBookCredit *credit = g_ptr_array_index(title->book->credits, i);

		if (g_strcmp0(credit->role, "author") != 0)
			continue;
		if (other->author == NULL)
			other->author = g_strdup(credit->name);
		axis_books_add_family(other->families, credit->name);
	}
	g_ptr_array_add(book->others, other);
}

static gboolean
prepare(
	gpointer             data,
	AxisAcquireWant     *want,
	GCancellable        *cancellable,
	AxisIndexerRequest  *request,
	GPtrArray          **titles,
	gchar              **problem,
	GError             **error
){
	AxisBooks *self = data;
	Book *book = want->data;
	g_autoptr(GError) local = NULL;
	const AxisMetaTitle *record;
	AxisMetaSearchAnswer same;
	gboolean isbn_of_ebook = FALSE;
	guint i;

	*titles = NULL;
	*problem = NULL;
	if (!axis_meta_get_title(self->meta, book->title_id, AXIS_BOOKS_META_WAIT_MS, &book->record, &local) ||
	    book->record.title == NULL) {
		*problem = g_strdup_printf("Its details could not be read%s%s", local != NULL ? ": " : ".",
			local != NULL ? local->message : "");
		return TRUE;
	}
	g_clear_error(&local);
	record = book->record.title;
	book->keys = g_ptr_array_new_with_free_func(g_free);
	book->families = g_ptr_array_new_with_free_func(g_free);
	book->others = g_ptr_array_new_with_free_func((GDestroyNotify)other_work_free);
	book->compared = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_title_free);
	book->isbns = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	book->isbn_owners = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);

	/* Its title, without its subtitle and with it, and its editions' titles
	 * in a language of the profile. */
	axis_books_add_title_keys(book->keys, record->title);
	if (record->book != NULL && record->book->subtitle != NULL) {
		g_autofree gchar *whole = g_strdup_printf("%s: %s", record->title, record->book->subtitle);

		axis_books_add_key(book->keys, whole);
	}
	for (i = 0; record->book != NULL && record->book->editions != NULL && i < record->book->editions->len; i++) {
		const AxisMetaBookEdition *edition = g_ptr_array_index(record->book->editions, i);

		if (edition->isbn13 != NULL)
			g_hash_table_add(book->isbns, g_strdup(edition->isbn13));
		/* The first of an ebook in a language of the profile, else of any
		 * edition in one. */
		if (edition->isbn13 != NULL && language_taken(book, edition->language) && (book->isbn == NULL ||
		    (!isbn_of_ebook && g_strcmp0(edition->format, "ebook") == 0))) {
			g_free(book->isbn);
			book->isbn = g_strdup(edition->isbn13);
			isbn_of_ebook = g_strcmp0(edition->format, "ebook") == 0;
		}
		if (edition->title != NULL && language_taken(book, edition->language))
			axis_books_add_title_keys(book->keys, edition->title);
	}
	for (i = 0; record->book != NULL && record->book->credits != NULL && i < record->book->credits->len; i++) {
		const AxisMetaBookCredit *credit = g_ptr_array_index(record->book->credits, i);

		if (g_strcmp0(credit->role, "author") == 0)
			axis_books_add_family(book->families, credit->name);
	}
	if (book->author == NULL) {
		for (i = 0; record->book != NULL && record->book->credits != NULL && i < record->book->credits->len; i++) {
			const AxisMetaBookCredit *credit = g_ptr_array_index(record->book->credits, i);

			if (g_strcmp0(credit->role, "author") == 0) {
				book->author = g_strdup(credit->name);
				break;
			}
		}
	}
	if (book->families->len == 0) {
		*problem = g_strdup("Its record names no author: a release of a book is matched by its title and its "
			"author, and nothing was searched for.");
		return TRUE;
	}

	/* The other works of its authors, and the provider's answers for its
	 * title: a release that fits one of them as well is not taken. */
	if (!read_other_works(self, book, error))
		return FALSE;
	memset(&same, 0, sizeof(same));
	if (axis_meta_search(self->meta, record->provider, AXIS_META_KIND_BOOK, record->title, 0,
	        AXIS_BOOKS_META_WAIT_MS, &same, &local)) {
		for (i = 0; same.titles != NULL && i < same.titles->len; i++) {
			AxisMetaTitle *other = g_ptr_array_index(same.titles, i);

			if (other->id == record->id || (other->id == 0 && g_strcmp0(other->provider_id,
			        record->provider_id) == 0))
				continue;
			add_answer(book, other);
			same.titles->pdata[i] = NULL;
			g_ptr_array_add(book->compared, other);
		}
	} else {
		g_debug("books: the works of that title could not be looked up: %s", local->message);
	}
	axis_meta_search_answer_clear(&same);

	*titles = g_ptr_array_new();
	g_ptr_array_add(*titles, (gpointer)record);
	for (i = 0; i < book->compared->len; i++)
		g_ptr_array_add(*titles, g_ptr_array_index(book->compared, i));

	axis_indexer_request_init(request, AXIS_INDEXER_QUERY_BOOK);
	request->title = record->title;
	request->author = book->author;
	(void)cancellable;
	return TRUE;
}

/* ── The reader and the matcher ─────────────────────────────────── */

/* The title of another stored work whose edition @isbn is, or %NULL; asked
 * once per ISBN. */
static const gchar *
isbn_owner(
	Book        *book,
	const gchar *isbn
){
	const gchar *known = g_hash_table_lookup(book->isbn_owners, isbn);
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *title = g_strdup_printf("%" G_GINT64_FORMAT, book->title_id);
	const gchar *params[2];

	if (known != NULL)
		return known[0] != '\0' ? known : NULL;
	params[0] = isbn;
	params[1] = title;
	if (!axis_db_pool_exec(book->self->pool, "SELECT t.title FROM meta_book_edition e JOIN meta_title t"
	        " ON t.id = e.title_id WHERE e.isbn13 = $1 AND e.title_id <> $2::bigint LIMIT 1", 2, params, &row,
	        &error)) {
		g_debug("books: an ISBN's work could not be read: %s", error->message);
		return NULL;
	}
	g_hash_table_insert(book->isbn_owners, g_strdup(isbn), g_strdup(axis_db_result_get_n_rows(row) > 0 &&
		axis_db_result_get_text(row, 0, 0) != NULL ? axis_db_result_get_text(row, 0, 0) : ""));
	known = g_hash_table_lookup(book->isbn_owners, isbn);
	return known != NULL && known[0] != '\0' ? known : NULL;
}

/* How a name fits a work: its title, and an author of it named. */
typedef struct
{
	gboolean title;
	gboolean author;
} Fit;

static Fit
fit_of(
	const GPtrArray *keys,
	const GPtrArray *families,
	const gchar     *title,
	const gchar     *author,
	const gchar     *whole
){
	g_autofree gchar *key = axis_release_title_key(title);
	Fit fit;

	fit.title = axis_books_has_key(keys, key);
	fit.author = families->len > 0 && axis_books_names_family(families, author != NULL ? author : whole);
	return fit;
}

/* The format a release would be taken in: the best of those it names that
 * the profile takes, with its place; else the first it names. */
static void
choose_format(
	const Book *book,
	Read       *read
){
	guint i;

	read->format = read->name->format;
	read->place = -1;
	for (i = 0; i < book->n_formats; i++) {
		if ((read->name->formats & AXIS_BOOK_FORMAT_BIT(book->formats[i])) != 0) {
			read->format = book->formats[i];
			read->place = (gint)i;
			return;
		}
	}
}

static void
own_read(
	gpointer                data,
	AxisAcquireWant        *want,
	const GPtrArray        *titles,
	AxisAcquireConsidered  *c
){
	Book *book = want->data;
	const AxisIndexerRelease *release = c->release;
	Read *read = g_new0(Read, 1);
	const AxisReleaseBook *name;
	const AxisBooksSourceFacts *stated;
	const gchar *title;
	const gchar *author;
	const gchar *other;
	Fit fit;
	guint i;

	read->name = axis_release_book_parse_for(release->name, book->author);
	read->place = -1;
	c->data = read;
	c->data_free = (GDestroyNotify)read_free;
	c->match = AXIS_RELEASE_MATCH_NONE;
	c->matched = -1;
	name = read->name;
	for (i = 0; i < release->n_categories; i++)
		read->audio = read->audio || release->categories[i] == AXIS_INDEXER_CATEGORY_AUDIOBOOK;
	if (name->refused != NULL) {
		c->match_text = g_strdup_printf("its name could not be read: %s", name->refused);
		return;
	}
	choose_format(book, read);

	/* A direct source states its title, its authors, its format and its
	 * language each by itself: what the name says of the format and the
	 * language is made from them, and the title and the authors are compared
	 * as it states them before the name is read as any release's. */
	stated = release->protocol == AXIS_DOWNLOAD_DIRECT && book->direct != NULL ?
		g_hash_table_lookup(book->direct, &release->id) : NULL;

	/* An ISBN its indexer states: an edition of this work settles it, one of
	 * another work rules it out, one Axis does not know decides nothing. */
	if (release->isbn != NULL && g_hash_table_contains(book->isbns, release->isbn)) {
		c->stated = AXIS_ACQUIRE_STATED_THIS;
		c->match = AXIS_RELEASE_MATCH_YES;
		c->matched = 0;
		c->match_text = g_strdup_printf("its indexer gives the ISBN %s, an edition of this book", release->isbn);
		return;
	}
	if (release->isbn != NULL && (other = isbn_owner(book, release->isbn)) != NULL) {
		c->stated = AXIS_ACQUIRE_STATED_OTHER;
		c->match_text = g_strdup_printf("its indexer gives the ISBN %s, an edition of %s, another work",
			release->isbn, other);
		return;
	}

	/* The title and an author, in the order the name has them; a name of two
	 * parts that may be "Title - Author" is read the other way too. */
	title = name->title;
	author = name->author;
	fit = fit_of(book->keys, book->families, title, author, release->name);
	if (stated != NULL && !(fit.title && fit.author)) {
		Fit as_stated = fit_of(book->keys, book->families, stated->title, stated->authors, stated->title);

		if (as_stated.title && as_stated.author) {
			fit = as_stated;
			title = stated->title;
			author = stated->authors;
		}
	}
	if (name->either_order && !(fit.title && fit.author)) {
		Fit swapped = fit_of(book->keys, book->families, name->author, name->title, release->name);

		if ((swapped.title && swapped.author) || ((swapped.title || swapped.author) && !fit.title && !fit.author)) {
			fit = swapped;
			title = name->author;
			author = name->title;
		}
	}
	if (fit.title && fit.author) {
		g_autofree gchar *key = axis_release_title_key(title);

		/* No other work of its authors, or of the provider's answers, may fit
		 * as well. */
		for (i = 0; i < book->others->len; i++) {
			const OtherWork *work = g_ptr_array_index(book->others, i);

			if (axis_books_has_key(work->keys, key) && work->families->len > 0 && axis_books_names_family(work->families,
			        author != NULL ? author : release->name)) {
				c->match = AXIS_RELEASE_MATCH_AMBIGUOUS;
				c->match_text = g_strdup_printf("it fits %s%s%s as well, another work of that title and author",
					work->title, work->author != NULL ? " by " : "", work->author != NULL ? work->author : "");
				return;
			}
		}
		c->match = AXIS_RELEASE_MATCH_YES;
		c->matched = 0;
		c->match_text = g_strdup_printf("its title is this book's, and it names %s", book->author != NULL ?
			book->author : "its author");
		return;
	}
	if (fit.author) {
		g_autofree gchar *key = axis_release_title_key(title);

		for (i = 0; i < book->others->len; i++) {
			const OtherWork *work = g_ptr_array_index(book->others, i);

			if (axis_books_has_key(work->keys, key)) {
				c->match_text = g_strdup_printf("another of %s's works: it is %s", book->author != NULL ? book->author :
					"the author", work->title);
				return;
			}
		}
		c->match_text = g_strdup_printf("another of %s's works: its title, %s, is not %s",
			book->author != NULL ? book->author : "the author", title != NULL ? title : "none that can be read",
			book->title);
		return;
	}
	if (fit.title) {
		c->match_text = author != NULL ? g_strdup_printf("no author of this book is named: it is by %s", author) :
			g_strdup("no author of this book is named in it");
		return;
	}
	c->match_text = g_strdup_printf("its title, %s, is not this book's, and it names no author of it",
		title != NULL ? title : "none that can be read");
}

/* ── The decision ───────────────────────────────────────────────── */

/* Whether @name ends in a program's extension. */
static gboolean
program_name(const gchar *name)
{
	static const gchar *const programs[] = { ".exe", ".scr", ".bat", ".cmd", ".com", ".msi", ".lnk", ".vbs",
		".jar", ".apk", ".ps1", NULL };
	g_autofree gchar *lower = g_ascii_strdown(name, -1);
	guint i;

	for (i = 0; programs[i] != NULL; i++) {
		if (g_str_has_suffix(lower, programs[i]))
			return TRUE;
	}
	return FALSE;
}

/* Whether @word, folded, is a word of @name, folded. */
static gboolean
has_word(
	const gchar *name,
	const gchar *word
){
	g_autofree gchar *words = axis_meta_book_words(name);
	g_autofree gchar *wanted = axis_meta_book_words(word);
	g_autofree gchar *padded = NULL;
	g_autofree gchar *needle = NULL;

	if (words == NULL || wanted == NULL)
		return FALSE;
	padded = g_strdup_printf(" %s ", words);
	needle = g_strdup_printf(" %s ", wanted);
	return strstr(padded, needle) != NULL;
}

static gint
age_days(
	const AxisIndexerRelease    *release,
	const AxisAcquireOwnContext *context
){
	if (release->published_us <= 0 || context->now_us <= 0)
		return -1;
	if (context->now_us <= release->published_us)
		return 0;
	return (gint)MIN((context->now_us - release->published_us) / ((gint64)86400 * G_USEC_PER_SEC), (gint64)G_MAXINT32);
}

static AxisQualityVerdict *
own_decide(
	gpointer                     data,
	AxisAcquireWant             *want,
	const AxisAcquireConsidered *c,
	guint                        index,
	const AxisAcquireOwnContext *context
){
	const Book *book = want->data;
	const Read *read = c->data;
	const AxisIndexerRelease *release = c->release;
	AxisQualityVerdict *v = axis_quality_verdict_new();
	const AxisReleaseBook *name = read != NULL ? read->name : NULL;
	gboolean book_category = release->n_categories == 0;
	gint age = age_days(release, context);
	guint i;

	/* The fixed rules: what the name says it is. */
	if (c->match == AXIS_RELEASE_MATCH_AMBIGUOUS) {
		g_autofree gchar *text = g_strdup_printf("it could be more than one book (%s); an ambiguous match is never "
			"taken", c->match_text != NULL ? c->match_text : "another work fits as well");

		axis_quality_verdict_add_reason(v, AXIS_QUALITY_REASON_SAFETY, "ambiguous", text);
	} else if (c->match != AXIS_RELEASE_MATCH_YES) {
		g_autofree gchar *text = g_strdup_printf("it is not this book (%s)", c->match_text != NULL ? c->match_text :
			"its name does not fit it");

		axis_quality_verdict_add_reason(v, AXIS_QUALITY_REASON_SAFETY, "no_match", text);
	}
	if (name != NULL && name->refused == NULL) {
		if (name->pack) {
			g_autofree gchar *text = g_strdup_printf("it is a pack of several books (\"%s\"), not this book alone",
				name->pack_words != NULL ? name->pack_words : "a pack");

			axis_quality_verdict_add_reason(v, AXIS_QUALITY_REASON_SAFETY, "book_pack", text);
		}
		if (name->summary)
			axis_quality_verdict_add_reason(v, AXIS_QUALITY_REASON_SAFETY, "book_summary", "it is a summary of the "
				"book, not the book");
		if (name->study_guide)
			axis_quality_verdict_add_reason(v, AXIS_QUALITY_REASON_SAFETY, "book_study", "it is a study guide or a "
				"workbook, not the book");
	}
	if ((name != NULL && name->audio) || (read != NULL && read->audio))
		axis_quality_verdict_add_reason(v, AXIS_QUALITY_REASON_SAFETY, "book_audio", "it is an audio release, not "
			"an ebook");
	for (i = 0; i < release->n_categories; i++)
		book_category = book_category || axis_indexer_category_is_book(release->categories[i]);
	if (!book_category && !(read != NULL && read->audio))
		axis_quality_verdict_add_reason(v, AXIS_QUALITY_REASON_SAFETY, "book_category", "its indexer does not file "
			"it under ebooks or books");
	if (program_name(release->name))
		axis_quality_verdict_add_reason(v, AXIS_QUALITY_REASON_SAFETY, "executable", "the name ends in a program's "
			"extension (.exe and the like)");

	/* The profile's rules. */
	if (name != NULL && name->refused == NULL) {
		g_autofree gchar *taken = formats_words(book->formats, book->n_formats);

		if (name->formats == 0 && !book->unstated_ok) {
			g_autofree gchar *text = g_strdup_printf("it states no format, and the profile takes only %s, named",
				taken);

			axis_quality_verdict_add_reason(v, AXIS_QUALITY_REASON_PROFILE, "book_no_format", text);
		} else if (name->formats != 0 && read->place < 0) {
			g_autofree gchar *stated = mask_words(name->formats);
			g_autofree gchar *text = g_strdup_printf("it is %s, a format the profile does not take (it takes %s)",
				stated, taken);

			axis_quality_verdict_add_reason(v, AXIS_QUALITY_REASON_PROFILE, "book_format", text);
		}
		if (name->language != NULL && !language_taken(book, name->language)) {
			g_autofree gchar *wanted = g_strjoinv(", ", book->languages);
			g_autofree gchar *text = g_strdup_printf("its name says it is in %s, and the profile takes %s",
				name->language, wanted);

			axis_quality_verdict_add_reason(v, AXIS_QUALITY_REASON_PROFILE, "language", text);
		}
	}
	if (release->size_bytes >= 0 && book->max_bytes > 0 && release->size_bytes > book->max_bytes) {
		g_autofree gchar *size = axis_quality_format_size(release->size_bytes);
		g_autofree gchar *limit = axis_quality_format_size(book->max_bytes);
		g_autofree gchar *text = g_strdup_printf("%s is above the profile's largest, %s", size, limit);

		axis_quality_verdict_add_reason(v, AXIS_QUALITY_REASON_PROFILE, "too_large", text);
	} else if (release->size_bytes >= 0 && release->size_bytes < MIN_BOOK_BYTES) {
		g_autofree gchar *size = axis_quality_format_size(release->size_bytes);
		g_autofree gchar *text = g_strdup_printf("%s is too small to be a book (less than 10 KiB)", size);

		axis_quality_verdict_add_reason(v, AXIS_QUALITY_REASON_PROFILE, "too_small", text);
	}
	if (release->protocol == AXIS_DOWNLOAD_USENET && context->retention_days > 0 && age > context->retention_days) {
		g_autofree gchar *text = g_strdup_printf("it was posted %d days ago, beyond the %d days the Usenet provider "
			"keeps", age, context->retention_days);

		axis_quality_verdict_add_reason(v, AXIS_QUALITY_REASON_PROFILE, "retention", text);
	}
	/* A direct source that cannot give its file now (its limit for the day,
	 * a rest), or whose file failed a while ago for a reason that is not the
	 * release's: the release waits, whatever else it is. */
	if (release->protocol == AXIS_DOWNLOAD_DIRECT && book->direct != NULL) {
		const AxisBooksSourceFacts *stated = g_hash_table_lookup(book->direct, &release->id);

		if (stated != NULL && stated->waits != NULL) {
			g_autofree gchar *text = g_strdup_printf("it waits: %s", stated->waits);

			axis_quality_verdict_add_reason(v, AXIS_QUALITY_REASON_PROFILE, AXIS_ACQUIRE_REASON_SOURCE_WAITS, text);
			/* (Until a person acts: looked at again in a day.) */
			v->wait_until_us = stated->waits_until_us > 0 ? stated->waits_until_us : context->now_us +
				G_GINT64_CONSTANT(86400) * G_USEC_PER_SEC;
		}
	}
	for (i = 0; book->refused_words != NULL && book->refused_words[i] != NULL; i++) {
		if (book->refused_words[i][0] != '\0' && has_word(release->name, book->refused_words[i])) {
			g_autofree gchar *text = g_strdup_printf("its name has the word \"%s\", which the profile refuses",
				book->refused_words[i]);

			axis_quality_verdict_add_reason(v, AXIS_QUALITY_REASON_PROFILE, "book_refused_word", text);
			break;
		}
	}

	/* The ranking: the format's place (none stated after every format), a
	 * retail release first when the profile prefers it, the preferred kind
	 * of source, the most seeders (a torrent no one seeds last of all) or the
	 * youngest post, then the newest. */
	v->keys.last_resort = release->protocol == AXIS_DOWNLOAD_TORRENT && release->seeders == 0;
	v->keys.tier = read != NULL && read->place >= 0 ? (guint)read->place : book->n_formats;
	v->keys.score = book->prefer_retail && name != NULL && name->retail ? 1 : 0;
	v->keys.revision = 0;
	v->keys.protocol = release->protocol;
	v->keys.preferred = axis_acquire_kind_order_rank(&context->order, release->protocol);
	v->keys.availability = release->protocol == AXIS_DOWNLOAD_TORRENT ? (release->seeders >= 0 ? release->seeders :
		-1) : age;
	/* The newest first: its age, in seconds (the size key's order, smaller
	 * first and the unknown last). */
	v->keys.size = release->published_us > 0 && context->now_us > 0 ?
		MAX(context->now_us - release->published_us, 0) / G_USEC_PER_SEC : -1;
	v->keys.size_first = FALSE;
	v->keys.index = index;
	return v;
}

/* The word a release's format is stored as. */
static const gchar *
own_quality(
	gpointer                     data,
	const AxisAcquireConsidered *c
){
	const Read *read = c->data;

	if (read == NULL || read->name == NULL || read->format == AXIS_BOOK_FORMAT_NONE)
		return "none";
	return axis_book_format_name(read->format);
}

static const gchar *
own_label(const gchar *quality)
{
	AxisBookFormat format;

	if (quality != NULL && axis_book_format_from_name(quality, &format))
		return axis_book_format_label(format);
	return axis_book_format_label(AXIS_BOOK_FORMAT_NONE);
}

/* Why @best is ranked above @next: the key that decided it. */
static gchar *
own_versus(
	gpointer                     data,
	const AxisAcquireConsidered *best,
	const AxisAcquireConsidered *next
){
	const AxisQualityKeys *a = &best->verdict->keys;
	const AxisQualityKeys *b = &next->verdict->keys;
	AxisQualityKey key = AXIS_QUALITY_KEY_NONE;

	(void)axis_quality_keys_compare(a, b, &key);
	switch (key) {
	case AXIS_QUALITY_KEY_LAST_RESORT:
		return g_strdup("seeders: no one seeds the next");
	case AXIS_QUALITY_KEY_TIER:
		return g_strdup_printf("its format: %s comes before %s in the format profile",
			own_label(own_quality(data, best)), own_label(own_quality(data, next)));
	case AXIS_QUALITY_KEY_SCORE:
		return g_strdup("being retail, which the format profile prefers");
	case AXIS_QUALITY_KEY_PROTOCOL:
		return g_strdup("the kind of source preferred in Settings");
	case AXIS_QUALITY_KEY_AVAILABILITY:
		if (a->protocol == AXIS_DOWNLOAD_TORRENT)
			return g_strdup_printf("seeders: %d against %d", a->availability, b->availability);
		return g_strdup_printf("its age: posted %d days ago against %d", a->availability, b->availability);
	case AXIS_QUALITY_KEY_SIZE:
		return g_strdup("being newer");
	default:
		return g_strdup("the order the indexers gave them, all else being equal");
	}
}

/* A format's place for a list sorted by format: EPUB first, as the
 * readers' formats are listed; no format stated last. */
static gint
own_order(const gchar *quality)
{
	AxisBookFormat format;

	if (quality == NULL || !axis_book_format_from_name(quality, &format) || format == AXIS_BOOK_FORMAT_NONE)
		return -1;
	return (gint)format;
}

static const AxisAcquireOwnJudge own_judge = {
	"format profile",
	own_read,
	own_decide,
	own_quality,
	own_label,
	own_versus,
	own_order
};

const AxisAcquireOwnJudge *
axis_books_judge(void)
{
	return &own_judge;
}

/* ── The claim, the history, what follows a failure ─────────────── */

static gboolean
claim_check(
	gpointer                   data,
	AxisDbConn                *conn,
	AxisAcquireWant           *want,
	const AxisAcquireGrabSpec *grab,
	gboolean                  *gone,
	gboolean                  *in_flight,
	GError                   **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, want->owner_id);
	const gchar *params[1];

	*gone = FALSE;
	*in_flight = FALSE;
	params[0] = id;
	if (!axis_db_conn_exec(conn, "SELECT EXISTS (SELECT 1 FROM book_grab g WHERE g.book_id = b.id"
	        " AND g.closed_at IS NULL) FROM book b WHERE b.id = $1::bigint", 1, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0)
		*gone = TRUE;
	else
		axis_db_result_get_boolean(row, 0, 0, in_flight);
	(void)grab;
	return TRUE;
}

static gboolean
event(
	gpointer               data,
	AxisDbConn            *conn,
	gint64                 owner_id,
	const AxisAcquireWant *want,
	const gchar           *kind,
	const gchar           *user,
	gint64                 search_id,
	gint64                 grab_id,
	const gchar           *text,
	GError               **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = NULL;
	g_autofree gchar *label = NULL;
	const gchar *params[1];
	gint64 title_id = 0;

	if (want != NULL)
		return axis_books_store_event(conn, want->owner_id, want->title_id, want->label, kind, text, user, search_id,
			grab_id, error);
	id = g_strdup_printf("%" G_GINT64_FORMAT, owner_id);
	params[0] = id;
	if (!axis_db_conn_exec(conn, "SELECT title_id FROM book WHERE id = $1::bigint", 1, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0)
		return TRUE;
	axis_db_result_get_int64(row, 0, 0, &title_id);
	label = axis_books_label_of(conn, title_id, error);
	if (label == NULL)
		return FALSE;
	return axis_books_store_event(conn, owner_id, title_id, label, kind, text, user, search_id, grab_id, error);
}

static gboolean
retry(
	gpointer      data,
	AxisDbConn   *conn,
	gint64        owner_id,
	gint64        grab_id,
	const gchar  *user,
	GError      **error
){
	return axis_books_store_enqueue_search(conn, owner_id, "retry", user, NULL, error);
}

static gboolean
monitored(
	gpointer      data,
	AxisDbConn   *conn,
	gint64        owner_id,
	gint64        grab_id,
	gboolean     *is_monitored,
	GError      **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, owner_id);
	const gchar *params[1];

	*is_monitored = FALSE;
	params[0] = id;
	if (!axis_db_conn_exec(conn, "SELECT monitored FROM book WHERE id = $1::bigint", 1, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) > 0)
		axis_db_result_get_boolean(row, 0, 0, is_monitored);
	return TRUE;
}

/* A grab by hand fills the book and replaces nothing: a book that has a
 * file is not given another (its import is blocked). */
static gboolean
hand_preview(
	gpointer                    data,
	AxisDbConn                 *conn,
	AxisAcquireWant            *want,
	const AxisAcquireCandidate *candidate,
	AxisAcquireHandPreview     *preview,
	GError                    **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, want->owner_id);
	const gchar *params[1];
	const gchar *handed = NULL;
	const gchar *calibre = NULL;
	gboolean has_file = FALSE;
	gboolean ingest = FALSE;

	params[0] = id;
	if (!axis_db_conn_exec(conn, "SELECT EXISTS (SELECT 1 FROM book_file bf JOIN library_file lf ON lf.id = bf.file_id"
	        " WHERE bf.book_id = $1::bigint AND lf.state = 'present'),"
	        " (SELECT h.state FROM book_handover h WHERE h.book_id = $1::bigint"
	        "  AND h.state IN ('handed', 'not_taken', 'taken') ORDER BY h.state = 'taken', h.id DESC LIMIT 1),"
	        " coalesce((SELECT r.mode = 'handover' FROM book b JOIN library_root r ON r.id = b.root_id"
	        "  WHERE b.id = $1::bigint), false),"
	        " (SELECT cr.name FROM book b JOIN book_calibre_book cb ON cb.title_id = b.title_id"
	        "  JOIN library_root cr ON cr.id = cb.root_id WHERE b.id = $1::bigint AND cb.match_state = 'matched'"
	        "  ORDER BY cb.id LIMIT 1)", 1, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) > 0) {
		axis_db_result_get_boolean(row, 0, 0, &has_file);
		handed = axis_db_result_get_text(row, 0, 1);
		axis_db_result_get_boolean(row, 0, 2, &ingest);
		calibre = axis_db_result_get_text(row, 0, 3);
	}
	if (!has_file && handed == NULL && calibre == NULL)
		g_ptr_array_add(preview->fills, g_strdup("the book"));
	g_free(preview->import_text);
	if (!has_file && calibre != NULL)
		preview->import_text = g_strdup_printf("The book is in the Calibre library %s already: once this has "
			"downloaded, its import waits for you to import it anyway, since the library application makes a second "
			"record of a book it is given again. The format profile is set aside.", calibre);
	else if (has_file)
		preview->import_text = g_strdup("The book has a file in the library already, and this version of Axis does "
			"not replace a book's file: once it has downloaded, its import is blocked, and the download is left with "
			"its client. The format profile is set aside.");
	else if (handed != NULL && strcmp(handed, "taken") != 0)
		preview->import_text = g_strdup("The book's file waits in an ingest folder for the library application to "
			"take it: once this has downloaded, its import is blocked until that file is taken back. The format "
			"profile is set aside.");
	else if (handed != NULL)
		preview->import_text = g_strdup("The book was handed to the library application already, which took it: "
			"once this has downloaded, its import waits for you to import it anyway, since the application makes a "
			"second record of a book it is given twice. The format profile is set aside.");
	else if (ingest)
		preview->import_text = g_strdup("Once it has downloaded, Axis checks the file from inside and hands it to "
			"the ingest folder that is the book's library folder. The format profile is set aside.");
	else
		preview->import_text = g_strdup("Once it has downloaded, Axis checks the file from inside and files it in "
			"the book's library folder. The format profile is set aside.");
	return TRUE;
}

/* The follow-up's part: an import for each completed download. */
static gboolean
follow_more(
	gpointer                  data,
	AxisAcquireFollowReport  *report,
	GError                  **error
){
	return axis_books_request_imports(data, report, error);
}

/* ── The direct sources (stage 6) ───────────────────────────────── */

static gboolean
sources_usable(
	gpointer   data,
	gboolean  *usable,
	GError   **error
){
	return axis_books_sources_usable(data, usable, error);
}

static gboolean
sources_search(
	gpointer                   data,
	AxisAcquireWant           *want,
	const AxisIndexerRequest  *request,
	GCancellable              *cancellable,
	AxisIndexerSearchResult  **result,
	GError                   **error
){
	Book *book = want->data;

	g_clear_pointer(&book->direct, g_hash_table_unref);
	return axis_books_sources_search(data, book->book_id, request->title, request->author, book->isbn, book->by_hand,
		book->person, cancellable, result, &book->direct, error);
}

static gboolean
sources_reference(
	gpointer   data,
	gint64     release_id,
	gchar    **reference,
	gboolean  *expired,
	gchar    **problem,
	GError   **error
){
	return axis_books_sources_reference(data, release_id, reference, expired, problem, error);
}

static gboolean
sources_live(
	gpointer       data,
	const GArray  *ids,
	GHashTable   **live,
	GError       **error
){
	return axis_books_sources_live(data, ids, live, error);
}

static const AxisAcquireOwnSources own_sources = {
	sources_usable,
	sources_search,
	sources_reference,
	sources_live
};

static const AxisAcquireOwnerInfo acquire_info = {
	AXIS_BOOKS_MODULE_ID,
	"book",
	"book",
	"book_id",
	"book_search",
	"book_candidate",
	"book_grab",
	"book_blocklist",
	"book",
	/* A manual search's job has a key of its own. */
	"'" AXIS_BOOKS_SEARCH_KEY_PREFIX "' || s.book_id::text || CASE WHEN s.cause = 'list' THEN ':list' ELSE '' END",
	"'" AXIS_BOOKS_SEARCH_KEY_PREFIX "' || g.book_id::text",
	AXIS_BOOKS_SETTING_FLOOR,
	AXIS_BOOKS_SETTING_FLOOR_MAX,
	AXIS_BOOKS_SETTING_GIVE_UP,
	AXIS_BOOKS_SETTING_PROTOCOL,
	AXIS_BOOKS_SETTING_RETENTION,
	AXIS_BOOKS_SETTING_LANGUAGES,
	FALSE,
	load,
	NULL,	/* read_disk: a book with a file is not searched for by itself (load()) */
	prepare,
	NULL,	/* judge: the format profile decides (own) */
	NULL,
	NULL,
	claim_check,
	NULL,
	event,
	retry,
	follow_more,
	monitored,
	hand_preview,
	TRUE,	/* force: Grab it by force is offered (a pack, a name that does not fit) */
	NULL,	/* unmatched: the book reader reads every name */
	NULL,	/* standing: a book has no parts; its own open grab stands in the way */
	NULL,	/* search_kept_sql: a book's page reads its latest searches, which the owner's latest keep */
	&own_judge,
	&own_sources
};

const AxisAcquireOwnerInfo *
axis_books_acquire_info(void)
{
	return &acquire_info;
}

/* ── The job's work ─────────────────────────────────────────────── */

/* After an automatic search (or Search now): one more without an acceptable
 * release, or none after a grab; from the twentieth on, the book needs
 * attention and is searched once a week. */
static gboolean
count_search(
	AxisBooks                     *self,
	gint64                         book_id,
	gboolean                       arrived,
	const AxisAcquireSearchReport *report,
	GError                       **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, book_id);
	g_autofree gchar *limit = g_strdup_printf("%d", AXIS_BOOKS_SEARCHES_BEFORE_ATTENTION);
	g_autofree gchar *text = NULL;
	const gchar *params[3];
	gboolean fruitless;
	gboolean became = FALSE;
	gint64 count = 0;
	AxisDbConn *conn;
	gboolean ok;

	if (!report->searched || report->outcome == NULL)
		return TRUE;
	fruitless = strcmp(report->outcome, "nothing_found") == 0 || strcmp(report->outcome, "none_acceptable") == 0 ||
		strcmp(report->outcome, "exhausted") == 0;
	if (!fruitless && strcmp(report->outcome, "grabbed") != 0)
		return TRUE;
	/* One more look at what the last search began is none of the twenty. */
	if (fruitless && arrived)
		return TRUE;
	text = g_strdup_printf("Searched %d times without an acceptable release: an ebook is often posted once or not "
		"at all. A manual search lists what the indexers have, with why each was refused; another format profile "
		"may take one. Axis searches for it once a week from now on.", AXIS_BOOKS_SEARCHES_BEFORE_ATTENTION);
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	params[0] = id;
	params[1] = limit;
	params[2] = text;
	ok = axis_db_conn_begin(conn, error);
	if (ok && !fruitless)
		ok = axis_db_conn_exec(conn, "UPDATE book SET searches_unfound = 0, attention = NULL WHERE id = $1::bigint",
			1, params, NULL, error);
	if (ok && fruitless) {
		/* The pacing wrote the next search already; from the twentieth on it is
		 * a week after this one at the soonest. */
		ok = axis_db_conn_exec(conn, "UPDATE book SET searches_unfound = searches_unfound + 1,"
			" attention = CASE WHEN searches_unfound + 1 >= $2::integer THEN coalesce(attention, $3) ELSE attention END,"
			" next_search_at = CASE WHEN searches_unfound + 1 >= $2::integer"
			"  THEN greatest(next_search_at, now() + interval '7 days') ELSE next_search_at END"
			" WHERE id = $1::bigint RETURNING searches_unfound", 3, params, &row, error);
		if (ok && axis_db_result_get_n_rows(row) > 0) {
			axis_db_result_get_int64(row, 0, 0, &count);
			became = count == AXIS_BOOKS_SEARCHES_BEFORE_ATTENTION;
		}
	}
	if (ok && became) {
		g_autoptr(AxisDbResult) title = NULL;
		g_autofree gchar *label = NULL;
		gint64 title_id = 0;

		ok = axis_db_conn_exec(conn, "SELECT title_id FROM book WHERE id = $1::bigint", 1, params, &title, error);
		if (ok && axis_db_result_get_n_rows(title) > 0) {
			axis_db_result_get_int64(title, 0, 0, &title_id);
			label = axis_books_label_of(conn, title_id, error);
			ok = label != NULL && axis_books_store_event(conn, book_id, title_id, label, "attention", text, NULL,
				report->search_id, 0, error);
		}
	}
	ok = ok && axis_db_conn_commit(conn, error);
	if (!ok)
		axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

gboolean
axis_books_run_search(
	AxisBooks                *self,
	gint64                    book_id,
	const gchar              *cause,
	const gchar              *user,
	GCancellable             *cancellable,
	AxisAcquireSearchReport  *report_out,
	GError                  **error
){
	AxisAcquireSearchReport report;
	AxisAcquireTarget target;

	memset(&report, 0, sizeof(report));
	memset(&target, 0, sizeof(target));
	target.owner_id = book_id;
	target.person = g_strcmp0(cause, "manual") == 0 || g_strcmp0(cause, "list") == 0;
	if (!axis_acquire_run_search(self->acquire, &target, cause, user, cancellable, &report, error))
		return FALSE;
	/* A person's look counts for nothing; every other search does. */
	if (g_strcmp0(cause, "list") != 0 && !count_search(self, book_id, g_strcmp0(cause, "arrived") == 0, &report, error))
		return FALSE;
	/* When something answered, and had nothing acceptable, the channel is asked
	 * later (IRC, stage 6b).  A search that its own list asked for never does. */
	if (g_strcmp0(cause, "list") != 0 && g_strcmp0(cause, "arrived") != 0 && report.searched &&
	    (g_strcmp0(report.outcome, "nothing_found") == 0 || g_strcmp0(report.outcome, "none_acceptable") == 0 ||
	     g_strcmp0(report.outcome, "exhausted") == 0) &&
	    !axis_books_irc_ask(self, book_id, g_strcmp0(cause, "manual") == 0, FALSE, FALSE, NULL, NULL, error))
		return FALSE;
	if (report_out != NULL)
		*report_out = report;
	return TRUE;
}

/* ── An administrator's grab ────────────────────────────────────── */

/* SENT: %TRUE; anything else in the book's words. */
static gboolean
grab_failed(
	AxisAcquireGrabResult   result,
	const gchar            *problem,
	GError                **error
){
	switch (result) {
	case AXIS_ACQUIRE_GRAB_SENT:
		return TRUE;
	case AXIS_ACQUIRE_GRAB_NOT_FOUND:
		g_set_error_literal(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND, "there is no such book");
		break;
	case AXIS_ACQUIRE_GRAB_NO_CANDIDATE:
		g_set_error_literal(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND, "that release is not one of the "
			"book's searches'");
		break;
	case AXIS_ACQUIRE_GRAB_REFUSED:
		g_set_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_REFUSED, "a fixed rule rejects this release: %s",
			problem != NULL ? problem : "it is not certainly this book.");
		break;
	case AXIS_ACQUIRE_GRAB_BLOCKLISTED:
		g_set_error_literal(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_REFUSED, "this release is on the book's "
			"blocklist: take it off the blocklist first");
		break;
	case AXIS_ACQUIRE_GRAB_IN_FLIGHT:
		g_set_error_literal(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_IN_FLIGHT, "a grab of the book is in flight "
			"already");
		break;
	case AXIS_ACQUIRE_GRAB_NEEDS_TICK:
	case AXIS_ACQUIRE_GRAB_CHANGED:
		g_set_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_REFUSED, "%s", problem != NULL ? problem : "what its "
			"confirmation showed has changed. Nothing was sent");
		break;
	case AXIS_ACQUIRE_GRAB_REPLACE_STUCK:
		g_set_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_IN_FLIGHT, "%s", problem != NULL ? problem : "the "
			"download in flight could not be replaced. Nothing was sent");
		break;
	case AXIS_ACQUIRE_GRAB_OFFLINE:
		g_set_error_literal(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_UNUSABLE, "the book's library folder is not "
			"online: nothing is sent until it is back");
		break;
	case AXIS_ACQUIRE_GRAB_EXPIRED:
		g_set_error_literal(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_EXPIRED, "the search that found it has "
			"expired: search again");
		break;
	case AXIS_ACQUIRE_GRAB_GONE:
		g_set_error_literal(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND, "the book was removed meanwhile");
		break;
	case AXIS_ACQUIRE_GRAB_NO_CLIENT:
		g_set_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_UNUSABLE, "%s", problem != NULL ? problem :
			"no usable download client takes it");
		break;
	default:
		g_set_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_FAILED, "%s", problem != NULL ? problem :
			"it could not be sent");
		break;
	}
	return FALSE;
}

/* The layer's "not one of its searches'" in the book's words. */
static gboolean
not_found(GError **error)
{
	if (error != NULL && g_error_matches(*error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND)) {
		g_clear_error(error);
		g_set_error_literal(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND, "that release is not one of the "
			"book's searches'");
	}
	return FALSE;
}

static void
target_of(
	AxisAcquireTarget *target,
	gint64             book_id
){
	memset(target, 0, sizeof(*target));
	target->owner_id = book_id;
	target->by_hand = TRUE;
	target->person = TRUE;
}

gboolean
axis_books_hand_preview(
	AxisBooks                *self,
	gint64                    book_id,
	gint64                    candidate_id,
	AxisAcquireHandPreview  **preview,
	GError                  **error
){
	AxisAcquireTarget target;

	target_of(&target, book_id);
	if (!axis_acquire_hand_preview(self->acquire, &target, candidate_id, preview, error))
		return not_found(error);
	return TRUE;
}

gboolean
axis_books_grab_by_hand(
	AxisBooks                   *self,
	gint64                       book_id,
	gint64                       candidate_id,
	const AxisAcquireHandTicks  *ticks,
	const gchar                 *user,
	AxisAcquireHandGrabbed      *grabbed,
	AxisAcquireGrabResult       *result_out,
	GError                     **error
){
	g_autofree gchar *problem = NULL;
	AxisAcquireGrabResult result = AXIS_ACQUIRE_GRAB_SOURCE_ERROR;
	AxisAcquireTarget target;

	target_of(&target, book_id);
	if (!axis_acquire_grab_by_hand(self->acquire, &target, candidate_id, user, ticks, grabbed, &result, &problem,
	        error))
		return FALSE;
	if (result_out != NULL)
		*result_out = result;
	return grab_failed(result, problem, error);
}

gboolean
axis_books_force_preview(
	AxisBooks                *self,
	gint64                    book_id,
	gint64                    candidate_id,
	AxisAcquireHandPreview  **preview,
	GError                  **error
){
	AxisAcquireTarget target;

	target_of(&target, book_id);
	if (!axis_acquire_force_preview(self->acquire, &target, candidate_id, preview, error))
		return not_found(error);
	return TRUE;
}

gboolean
axis_books_grab_by_force(
	AxisBooks                    *self,
	gint64                        book_id,
	gint64                        candidate_id,
	const AxisAcquireForceTicks  *ticks,
	const gchar                  *user,
	AxisAcquireHandGrabbed       *grabbed,
	AxisAcquireGrabResult        *result_out,
	GError                      **error
){
	g_autofree gchar *problem = NULL;
	AxisAcquireGrabResult result = AXIS_ACQUIRE_GRAB_SOURCE_ERROR;
	AxisAcquireTarget target;

	target_of(&target, book_id);
	if (!axis_acquire_grab_by_force(self->acquire, &target, candidate_id, user, ticks, grabbed, &result, &problem,
	        error))
		return FALSE;
	if (result_out != NULL)
		*result_out = result;
	/* By force, a refusal is a rule that protects the system (or no fixed
	 * rule at all): its own words. */
	if (result == AXIS_ACQUIRE_GRAB_REFUSED) {
		g_set_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_REFUSED, "this release cannot be grabbed by force: %s",
			problem != NULL ? problem : "a fixed rule that protects the system rules it out");
		return FALSE;
	}
	return grab_failed(result, problem, error);
}

gboolean
axis_books_block_candidate(
	AxisBooks    *self,
	gint64        book_id,
	gint64        candidate_id,
	const gchar  *user,
	GError      **error
){
	if (!axis_acquire_block_candidate(self->acquire, book_id, candidate_id, user, NULL, error))
		return not_found(error);
	return TRUE;
}
