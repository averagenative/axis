/*
 * axis-books-private.h - what the Books module's files share
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef AXIS_BOOKS_PRIVATE_H
#define AXIS_BOOKS_PRIVATE_H

#include <htmx-glib.h>

#include "core/axis-setting.h"
#include "db/axis-db-conn.h"
#include "import/axis-book-file.h"
#include "modules/books/axis-books.h"
#include "web/axis-web.h"

G_BEGIN_DECLS

/* Pages' work handed to threads at once, beyond which a page answers 503. */
#define AXIS_BOOKS_MAX_PENDING 32

struct _AxisBooks
{
	gint          refs;		/* atomic */
	AxisDbPool   *pool;
	AxisSettings *settings;		/* owned reference, nullable */
	AxisMeta     *meta;
	AxisStorage  *storage;
	AxisAcquire  *acquire;		/* owned, nullable: no indexers or download clients to search with */
	AxisImport   *import;		/* nullable: borrowed, set by axis_books_set_import() */
	struct _AxisWebPreview *preview;	/* nullable, owned: Download's handler (axis-books-read.c) */
	struct _AxisBooksReader *reader;	/* owned: the reader's cache and load (axis-books-read.c) */
	struct _AxisBooksConvert *convert;	/* owned: the EPUB copies (axis-books-convert.c) */
	guint         pending;		/* main loop: pages' work in flight */
	gboolean      stopping;		/* main loop */
	gint          import_folders;	/* atomic: import folders at the last count, -1 unknown (stage 3) */
	gint          started;		/* atomic: the module is on (identification's look at a file, stage 3) */
	gint          calibre_libraries;	/* atomic: Calibre libraries at the last count, -1 unknown (stage 3) */
	struct _AxisBooksSources *sources;	/* owned: the direct sources (axis-books-source.c, stage 6) */
	struct _AxisBooksMail *mail;	/* owned: Send to Kindle's memory (axis-books-mail.c, stage 2b) */
};

/* Work of a page on a worker thread, and its answer on the main loop. */
typedef void (*AxisBooksWorkFunc)(AxisBooks *self, gpointer data);
typedef HtmxResponse *(*AxisBooksDoneFunc)(AxisBooks *self, HtmxRequest *request, gpointer data);

/* Runs @work on a thread and answers with what @done returns (main loop). */
HtmxResponse *
axis_books_web_dispatch(
	AxisBooks          *self,
	HtmxRequest        *request,
	AxisBooksWorkFunc   work,
	AxisBooksDoneFunc   done,
	gpointer            data,
	GDestroyNotify      free_data
);

/* The module's settings, with the words of their choices. */
const AxisSettingInfo *
axis_books_setting_table(void);

/* "The Saltmere Ledger by Ann Example", for the history; %NULL on error. */
gchar *
axis_books_label_of(
	AxisDbConn  *conn,
	gint64       title_id,
	GError     **error
);

/* Looks for a cover of the work @title_id now, when its record has none, as
 * books.covers does, for at most AXIS_BOOKS_META_WAIT_MS.  Nothing is lost
 * when the provider does not answer (axis-books-covers.c). */
void
axis_books_cover_look(
	AxisBooks *self,
	gint64     title_id
);

/* One entry of a book's history, in the open transaction or alone. */
gboolean
axis_books_store_event(
	AxisDbConn   *conn,
	gint64        book_id,
	gint64        title_id,
	const gchar  *label,
	const gchar  *kind,
	const gchar  *text,
	const gchar  *user,
	gint64        search_id,
	gint64        grab_id,
	GError      **error
);

/* Queues a book's search (books.search); a manual search ("list") has a key
 * of its own, and a person's search is raised above the scheduler's. */
gboolean
axis_books_store_enqueue_search(
	AxisDbConn   *conn,
	gint64        book_id,
	const gchar  *cause,
	const gchar  *user,
	gboolean     *created,
	GError      **error
);

/* ── The matching rule (axis-books-search.c), which the import's check
 * of a file uses too (axis-books-import.c) ── */

/* The key of a title as the matching rule compares it (the release
 * layer's title key): an English article that a list wrote after the title,
 * after a comma ("Saltmere Ledger, The", "Saltmere Ledger, The: Embers"),
 * is put back in front first, so that it is the same title as "The
 * Saltmere Ledger", from every source.  %NULL for %NULL. */
gchar *
axis_books_match_key(const gchar *text);

/* Adds @text's title key to @keys (gchar *), once. */
void
axis_books_add_key(
	GPtrArray   *keys,
	const gchar *text
);

/* A title's keys: as it is, and without what follows a colon (its own
 * subtitle). */
void
axis_books_add_title_keys(
	GPtrArray   *keys,
	const gchar *title
);

gboolean
axis_books_has_key(
	const GPtrArray *keys,
	const gchar     *key
);

/* Adds the family name of the person @name, folded ("Ann Example" ->
 * "example"), to @families, once; nothing for a name that has none. */
void
axis_books_add_family(
	GPtrArray   *families,
	const gchar *name
);

/* Whether one of @families is a word of @text (folded). */
gboolean
axis_books_names_family(
	const GPtrArray *families,
	const gchar     *text
);

/* The words of @text (folded) that axis_books_names_family() looks for a
 * family name in, for a text that is compared with many: (transfer full)
 * (element-type utf8), empty for a text that has none.
 * axis_books_words_name_family() is the comparison. */
GPtrArray *
axis_books_family_words(const gchar *text);

gboolean
axis_books_words_name_family(
	const GPtrArray *families,
	const GPtrArray *words
);

/* A language code (ISO 639, two or three letters) as two letters when it
 * has them. */
const gchar *
axis_books_language_two(const gchar *code);

/* The languages a format profile takes: @stored (taken), its own, when it
 * names some; else the installation's wanted languages (Region and
 * language, add-region-rule), which may be none (any language).  Free with
 * g_strfreev(). */
gchar **
axis_books_profile_languages(
	AxisBooks  *self,
	gchar     **stored
);

/* The folders a book's file is filed under, as an import names them: its
 * first author's and its title's (with its year beside a twin), each made a
 * name (axis-books-import.c). */
gboolean
axis_books_file_place(
	AxisDbConn  *conn,
	gint64       book_id,
	gchar      **author_part,
	gchar      **title_part,
	GError     **error
);

/* The language a book's file gives as its ISO 639-1 code, or %NULL when
 * Axis does not know it (axis-books-said.c). */
gchar *
axis_books_language_of(const gchar *said);

/* Whether the two texts, each what a file gives as its language (nullable),
 * name two languages.  One that names none ("und") differs from no other. */
gboolean
axis_books_language_differs(
	const gchar *said,
	const gchar *other
);

/* The format profile's words and order, for the manual search's page. */
const AxisAcquireOwnJudge *
axis_books_judge(void);

/* The module's pages, its part of the dashboard and its title actions
 * (axis-books-web.c). */
void
axis_books_web_register(
	AxisBooks *self,
	AxisWeb   *web
);

/* ── Which work a file is (axis-books-match.c, stage 3): the import
 * folder's, identification's and the Calibre library's one matcher ── */

/**
 * AxisBooksSaid:
 * @title: (nullable): the title the file gives
 * @authors: (nullable): its authors, ", " between them
 * @isbn: (nullable): its first ISBN, as ISBN-13
 * @identifiers: (nullable) (element-type utf8): its other identifiers, a
 *   scheme then its value ("amazon", "B0000000AB"), a Calibre book's
 * @path: (nullable): its path within its folder, in the stored form, for
 *   its folders' names ("Author/Title/file" or "Author - Title/file")
 * @use_folders: whether its folders' names may be used
 * @only_certain: only a work that Axis takes by itself is of use: the
 *   provider is not asked for what could only be offered to a person
 */
typedef struct
{
	const gchar     *title;
	const gchar     *authors;
	const gchar     *isbn;
	const GPtrArray *identifiers;
	const gchar     *path;
	gboolean         use_folders;
	gboolean         only_certain;
} AxisBooksSaid;

typedef enum
{
	AXIS_BOOKS_FOUND_NONE,
	AXIS_BOOKS_FOUND_ONE,
	AXIS_BOOKS_FOUND_SEVERAL,
	AXIS_BOOKS_FOUND_NO_ANSWER,	/* the provider did not answer: try again later */
	AXIS_BOOKS_FOUND_ISBN_DIFFERS,	/* the ISBN's work, one of fit, is not the one it says it is */
	AXIS_BOOKS_FOUND_FOLDER_DIFFERS,	/* nothing fits what it says, and its folders name another book */
	AXIS_BOOKS_FOUND_NEAR	/* nothing fits what it says, and fit comes close: a person tells */
} AxisBooksFound;

typedef enum
{
	AXIS_BOOKS_BY_NONE,
	AXIS_BOOKS_BY_ISBN,
	AXIS_BOOKS_BY_IDENTIFIER,
	AXIS_BOOKS_BY_TITLE,	/* its title and authors */
	AXIS_BOOKS_BY_NAME,	/* its own name: it gives no title, or only its series and number */
	AXIS_BOOKS_BY_FOLDERS	/* its folders' names alone */
} AxisBooksMatchHow;

/**
 * axis_books_match:
 * @provider: (nullable): the books provider (none: the store only)
 * @title_id: (out): with %AXIS_BOOKS_FOUND_ONE, the work
 * @fit: (element-type gint64): the works that fit, best first
 * @how: (out): with %AXIS_BOOKS_FOUND_ONE and _SEVERAL, by what
 *
 * Finds the work of a file: its ISBN, when the ISBN's work is the one it
 * says it is; another identifier the store knows; its title and authors;
 * its own name; its folders' names when they fit what it says.  Reads on
 * @conn; asks the provider (the store keeps its answers), at most twice more
 * for a file that is not found than for one that is.
 */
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
);

/**
 * axis_books_match_full:
 * @problem: (out) (nullable) (optional): with %AXIS_BOOKS_FOUND_NO_ANSWER,
 *   when the provider did answer but Axis could not use its answer: what of
 *   it, a sentence safe to show without its end ("Hardcover's answer about
 *   this file could not be read: <why>", "Hardcover's answer about this file
 *   left out 2 books it could not read: <why>"); else %NULL
 *
 * axis_books_match(), telling a provider that did not answer from one whose
 * answer could not be read, or was read with books left out of which none
 * fits the file (AxisMetaSearchAnswer.partly): such an answer is no answer,
 * never "no book fits".
 */
gboolean
axis_books_match_full(
	AxisBooks                  *self,
	AxisDbConn                 *conn,
	const AxisMetaProviderInfo *provider,
	const AxisBooksSaid        *said,
	gint64                     *title_id,
	GArray                     *fit,
	AxisBooksFound             *found,
	AxisBooksMatchHow          *how,
	gchar                     **problem,
	GError                    **error
);

/* Whether @other is the title @title, each folded without a leading
 * article ("The Diamond Age" is "Diamond Age") and without the trailing
 * groups that name a series: the whole titles alike, or the same title
 * before a subtitle that one of them lacks or that both have.  Two
 * different subtitles never fit ("Saga: Book One" is not "Saga: Book
 * Two").  A title that is a number is the same in digits and in words
 * ("1931", "Nineteen Thirty-One").  A note of the edition is no matter only
 * where the caller asks with a file's title without it
 * (axis_books_bare_title()). */
gboolean
axis_books_title_fits(
	const gchar *title,
	const gchar *other
);

/* What axis_books_title_fits() compares of a title, for one that is compared
 * with many: the whole, the part before a subtitle, and the subtitle, folded
 * (each %NULL for none).  The two functions after it are title_fits() in two
 * steps. */
typedef struct
{
	gchar *whole;
	gchar *head;
	gchar *subtitle;
} AxisBooksTitleKeys;

void
axis_books_title_keys_init(
	AxisBooksTitleKeys *keys,
	const gchar        *title
);

void
axis_books_title_keys_clear(AxisBooksTitleKeys *keys);

gboolean
axis_books_title_keys_fit(
	const AxisBooksTitleKeys *keys,
	const AxisBooksTitleKeys *other
);

/* Whether the two titles are the same, whole: word by word, folded.  A
 * leading article and a publisher's label at the end ("Grey: A Novel") may
 * differ, and nothing else is left out: no bracket, number, series, volume or
 * subtitle that only one of them has.  What axis_books_title_fits() takes for
 * one book may be two ("Grey" and "Grey: Embers"): this is the comparison
 * before a file is removed as a second copy. */
gboolean
axis_books_title_same(
	const gchar *title,
	const gchar *other
);

/* Whether what @title holds after one of its " - " or ":" fits @other
 * ("Saltmere 7 - Grey" and "Saltmere: Tides: Grey" end with "Grey"); never
 * a volume alone ("Saltmere: Book Two") or a book of an omnibus.  Said of
 * a file whose ISBN names the work already. */
gboolean
axis_books_title_ends_with(
	const gchar *title,
	const gchar *other
);

/* What @title holds after a series with a position that starts it: "Grey"
 * of "Saltmere 2 - Grey" and "Saltmere Trilogy: Grey"; %NULL for none. */
gchar *
axis_books_title_after_series(const gchar *title);

/* A title that is a number, before a subtitle, written the other way:
 * "1931" for "Nineteen Thirty-One", and the reverse; %NULL for any other. */
gchar *
axis_books_other_number(const gchar *title);

/* Whether the two titles, of eight letters or more, differ by a slip of one
 * or two letters ("Soulf of the Tide"), never when their numbers differ
 * ("Saltmere 2", "Saltmere 3") or when they fit. */
gboolean
axis_books_title_slip(
	const gchar *title,
	const gchar *other
);

/* Whether both titles name the same two books ("Grey and the Lantern",
 * "Grey / The Lantern"); never one of more than 400 bytes. */
gboolean
axis_books_title_pair(
	const gchar *title,
	const gchar *other
);

/* Whether @name, a folder's, is no person's: "Top 100 Tales of the Sea",
 * "Ebooks 2019", "Fantasy Pack", "Various". */
gboolean
axis_books_no_person(const gchar *name);

/**
 * AxisBooksNamed:
 * @title: the title, without its series, its version and notes of its edition
 * @author: (nullable): the author, "First Last"
 * @series: (nullable): the key of the series it places the book in
 * @number: the number in @series
 * @either_order: nothing tells which of @author and @title is which
 * @sure: %FALSE when it holds words that may tell another book than @title
 *   ("(Part 2)", "[Saltmere 01-03]", "Summary of ...")
 *
 * What the name of a file says of its book.
 */
typedef struct
{
	gchar    *title;
	gchar    *author;
	gchar    *series;
	guint     number;
	gboolean  either_order;
	gboolean  sure;
} AxisBooksNamed;

void
axis_books_named_clear(AxisBooksNamed *named);

G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC(AxisBooksNamed, axis_books_named_clear)

/* Reads the name of the file at @path: "Author - [SERIES 06] - Title
 * (v5.0).mobi", "[SERIES 06] - Title", "06. Title by Author", "Author -
 * Title", "Title - Author".  @authors (nullable), what the file says of its
 * authors, tells the last two apart.  %FALSE when it gives no title; @named
 * is cleared by the caller either way. */
gboolean
axis_books_read_name(
	const gchar    *path,
	const gchar    *authors,
	AxisBooksNamed *named
);

/* Whether the file's own name (of the file at @path, without its folders)
 * says that it is something else than the book that its folder's title
 * @dir_title (nullable) names: a map, errata, a guide, questions, an
 * interview, a sample.  Words that the folder's title has too ("The Map of
 * Salt") do not count.  Asked of a file that says nothing of itself, which
 * its folders' names alone would otherwise make that book. */
gboolean
axis_books_name_tells_other(
	const gchar *path,
	const gchar *dir_title
);

/* Whether the name of the file at @path, or of its folders, gives both a
 * title and an author (@authors, nullable: what the file says). */
gboolean
axis_books_path_names_book(
	const gchar *path,
	const gchar *authors
);

/* Why a person is offered a work for a file. */
typedef enum
{
	AXIS_BOOKS_WHY_SEARCH,	/* only that a search for the file's words finds it */
	AXIS_BOOKS_WHY_ISBN,	/* the file's ISBN is that of an edition of it */
	AXIS_BOOKS_WHY_TITLE,	/* it has the title that the file gives */
	AXIS_BOOKS_WHY_BOTH,	/* it holds the two books that the title names */
	AXIS_BOOKS_WHY_SLIP,	/* its title differs by a letter or two */
	AXIS_BOOKS_WHY_NAME,	/* the file's own name gives it */
	AXIS_BOOKS_WHY_FOLDERS	/* the names of its folders do */
} AxisBooksWhy;

/* Why the matcher offers the work titled @title (nullable) for the file that
 * says @said, by the same rules; @isbn: whether the file's ISBN is the
 * work's.  The first of the enumeration that holds after its fallback. */
AxisBooksWhy
axis_books_why_offered(
	const AxisBooksSaid *said,
	const gchar         *title,
	gboolean             isbn
);

/* What to look for to find the book of the file that says @said, as a person
 * would type it: "Grey Harbor Ann Example".  Its title and first author; when
 * it gives no title, or only its series and its number, those that its
 * folders or its own name give, as the matcher takes them; its ISBN when none
 * gives a title.  At most %AXIS_META_QUERY_MAX_CHARS characters.  %NULL when
 * nothing does. */
gchar *
axis_books_search_words(const AxisBooksSaid *said);

/* Whether @authors (nullable) names nobody: "Unknown", "Various". */
gboolean
axis_books_no_author(const gchar *authors);

/* The author that the name of the file at @path gives beside @title: "Ann
 * Example" of "008 Grey - Ann Example.epub" for "Grey"; %NULL when the name
 * does not hold the title, or more than one other part. */
gchar *
axis_books_name_author(
	const gchar *path,
	const gchar *title
);

/* The person's name that a file gives as its title, "First Last" ("2004 -
 * Example, Ann" is "Ann Example"); %NULL when it is no name's form. */
gchar *
axis_books_swapped_author(const gchar *title);

/* @author as a provider is asked for it: "J.R.R. Placeholder" for "J. R. R.
 * Placeholder". */
gchar *
axis_books_query_author(const gchar *author);

/* The version of the rules by which a file is matched, raised by one with
 * each change that lets a file fit a book it did not: a file of the import
 * folder that waits for a person by older rules is matched once more. */
#define AXIS_BOOKS_MATCH_RULES 4

/* @title as it is matched: without the trailing bracketed groups that name
 * a position or a series ("Grey (Saltmere Cycle #3)") and, when it begins with
 * one of @authors (nullable) and " - ", without that prefix ("Example, Ann -
 * Grey"); then without a last subtitle that is only a publisher's label
 * ("Grey: A Novel").  The same title when none holds; free with g_free(). */
gchar *
axis_books_clean_title(
	const gchar *title,
	const gchar *authors
);

/* @title without a last subtitle that is only a publisher's label ("Grey: A
 * Novel" is "Grey"), as a book's folder and file are named: any other
 * subtitle stays.  Free with g_free(). */
gchar *
axis_books_without_label(const gchar *title);

/* A file's title @title (as axis_books_clean_title() gives it) without the
 * trailing bracketed groups that are only a note of its edition, at its end
 * and before its first colon: "Grey (with bonus short story The Copperfen
 * Gate)" and "Grey (Movie Tie-in Edition)" are "Grey", "Grey (Deluxe
 * Edition): Ashes" is "Grey: Ashes".  A group with a mark of a position or
 * a number ("Grey (Deluxe Edition, Book Two)"), an omnibus, a box set, a
 * sample or an excerpt stays.  The same title when it has none; %NULL for
 * %NULL.  For the file's own title only: what identification matches when
 * the title as written fits no work, and what Duplicates compares; never a
 * provider's title of a work. */
gchar *
axis_books_bare_title(const gchar *title);

/* @text, made valid UTF-8, of at most @max characters; %NULL for %NULL.
 * (g_utf8_substring() reads past the end of a shorter text.) */
gchar *
axis_books_cut_text(
	const gchar *text,
	glong        max
);

/* @name folded, hyphens ignored ("Bo Se-ri" is "Bo Seri"). */
gchar *
axis_books_name_words(const gchar *name);

/* The names of the folders a file is in: "Author/Title/file", "Author -
 * Title/file" or "23. Title by Author/file"; %NULL each otherwise, and when
 * the author's is no person's (axis_books_no_person()). */
void
axis_books_folder_names(
	const gchar  *path,
	gchar       **author,
	gchar       **title
);

/* The first author of "Ann Example, Bo Sample" (nullable); of one author
 * written "Example, Ann", "Ann Example". */
gchar *
axis_books_first_author(const gchar *authors);

/* A name written "Last, First" ("Stephenson, Neal", "Le Guin, Ursula K.")
 * as "First Last"; any other text as it is (two people, "Neal Stephenson,
 * Neil Gaiman", stay two). */
gchar *
axis_books_author_natural(const gchar *name);

/* "\"Lantern Hours\" by Ann Example": what a file says it is. */
/* Books' part of the Duplicates page (axis-books-duplicates.c, stage 3). */
void
axis_books_duplicates_register(
	AxisBooks *self,
	AxisWeb   *web
);

gchar *
axis_books_said_label(
	const gchar *title,
	const gchar *authors
);

/* What Duplicates compares (design.md section 7): a title folded as the
 * title key is, without a leading article, before its subtitle; its
 * subtitle folded so; the first author folded, "First Last".  %NULL for
 * none. */
gchar *
axis_books_title_key(const gchar *title);

gchar *
axis_books_subtitle_key(const gchar *title);

gchar *
axis_books_author_key(const gchar *authors);

/* ── When a file is a second copy (axis-books-said.c) ───────────── */

/* What a file gives of itself (each nullable), as it writes it. */
typedef struct
{
	const gchar *title;
	const gchar *authors;
	const gchar *language;
} AxisBooksCopySaid;

typedef enum
{
	AXIS_BOOKS_COPY_SAYS_NOTHING,	/* it gives no title, or no author, of its own */
	AXIS_BOOKS_COPY_AUTHOR,		/* none of its authors is one of the book's */
	AXIS_BOOKS_COPY_OWN_SILENT,	/* the book's file gives no title to compare with */
	AXIS_BOOKS_COPY_TITLE,		/* its title is not the one of the book's file */
	AXIS_BOOKS_COPY_LANGUAGE,	/* it is in another language than the book's file */
	AXIS_BOOKS_COPY_YES
} AxisBooksCopy;

/* Whether a file that says @copy is a second copy of the book's file that
 * says @own, as far as the two say so, and what does not hold when not: the
 * last of the enumeration that was reached.  @title and @subtitle (nullable)
 * are the book's own, @families the family names of its authors.
 *
 * It is stricter than the match, for the match only files or offers a book,
 * and this deletes a file: in every doubt it is no copy.  Its title is the one
 * that the book's file gives (axis_books_title_same()), or the book's title
 * with the book's subtitle, when the book's file gives that title without. */
AxisBooksCopy
axis_books_copy_of(
	const AxisBooksCopySaid *copy,
	const AxisBooksCopySaid *own,
	const gchar             *title,
	const gchar             *subtitle,
	const GPtrArray         *families
);

/* Whether a copy of about @pages pages (AxisBookFileInside; 0: not told) is
 * clearly longer than the book's file of @own_pages, which may then be a
 * sample, or cut short: more than a quarter longer, when the two lengths are
 * counted in the same way (two of the EPUB family, or two of the MOBI
 * family).  Never when either is not told. */
gboolean
axis_books_copy_longer(
	AxisBookFormat format,
	guint          pages,
	AxisBookFormat own_format,
	guint          own_pages
);

/* Whether the file @rel_path (stored) of the folder @root_path of a disk is
 * there now, as the library's index records it by its inode and size: looked
 * at under the disk's guard, never through a link.  %FALSE too when the disk
 * is away or cannot be read (axis-books-import.c). */
gboolean
axis_books_file_seen(
	AxisBooks   *self,
	gint64       volume_id,
	const gchar *root_path,
	const gchar *rel_path,
	gint64       ino,
	gint64       size
);

/* ── Identification (axis-books-identify.c, stage 3) ───────────── */

/* The files identification linked to @title_id, linked to @book_id now (a
 * book just added); *@linked: how many. */
gboolean
axis_books_link_identified(
	AxisDbConn   *conn,
	gint64        book_id,
	gint64        title_id,
	guint        *linked,
	GError      **error
);

G_END_DECLS

#endif /* AXIS_BOOKS_PRIVATE_H */
