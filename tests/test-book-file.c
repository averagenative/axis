/*
 * test-book-file.c - what a downloaded book file says of itself: the
 * readers of EPUB, MOBI and PDF, and every seed of their fuzz targets
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Spec scenarios (books): A hostile file (a ZIP whose entry would inflate
 * past the bound, a package document that declares an entity), and what
 * the right book's file says.  The seeds are the made-up files of
 * tests/fuzz/corpus/fuzz-book-{epub,mobi,pdf}: each name begins with what
 * the reader must make of it ("ok-", "locked-", "unreadable-",
 * "notformat-").
 */

#include <glib.h>
#include <string.h>

#include "import/axis-book-file.h"

#define CORPUS "tests/fuzz/corpus/"

static AxisBookFile *
read_seed(
	const gchar    *target,
	const gchar    *name,
	AxisBookFormat  format
){
	g_autofree gchar *path = g_build_filename(CORPUS, target, name, NULL);
	g_autofree gchar *bytes = NULL;
	gsize length = 0;
	g_autoptr(GError) error = NULL;

	g_assert_true(g_file_get_contents(path, &bytes, &length, &error));
	g_assert_no_error(error);
	return axis_book_file_read_bytes(format, (const guint8 *)bytes, length);
}

/* Every seed of @target, read as @format, is what its name says. */
static guint
each_seed(
	const gchar    *target,
	AxisBookFormat  format
){
	g_autofree gchar *dir_path = g_build_filename(CORPUS, target, NULL);
	g_autoptr(GDir) dir = NULL;
	g_autoptr(GError) error = NULL;
	const gchar *name;
	guint n = 0;

	dir = g_dir_open(dir_path, 0, &error);
	g_assert_no_error(error);
	while ((name = g_dir_read_name(dir)) != NULL) {
		g_autoptr(AxisBookFile) file = read_seed(target, name, format);
		AxisBookFileState expected;

		if (g_str_has_prefix(name, "ok-"))
			expected = AXIS_BOOK_FILE_OK;
		else if (g_str_has_prefix(name, "locked-"))
			expected = AXIS_BOOK_FILE_LOCKED;
		else if (g_str_has_prefix(name, "unreadable-"))
			expected = AXIS_BOOK_FILE_UNREADABLE;
		else if (g_str_has_prefix(name, "notformat-"))
			expected = AXIS_BOOK_FILE_NOT_FORMAT;
		else
			continue;
		if (file->state != expected)
			g_error("%s/%s: state %d, not %d (%s)", target, name, file->state, expected,
				file->problem != NULL ? file->problem : "no problem");
		g_assert_true((file->problem == NULL) == (expected == AXIS_BOOK_FILE_OK));
		n++;
	}
	return n;
}

/* Spec (books): A hostile file.  A ZIP whose entry inflates past the bound
 * (whether its directory states the size or lies about it), a package
 * document that declares an entity and an entry named "../../outside.txt"
 * are files Axis cannot read; nothing of them is kept.  And every seed is
 * read as its name says. */
static void
test_hostile(void)
{
	static const gchar *const hostile[] = { "unreadable-bomb", "unreadable-bomb-lying", "unreadable-entity",
		"unreadable-dotdot", NULL };
	guint i;

	for (i = 0; hostile[i] != NULL; i++) {
		g_autoptr(AxisBookFile) file = read_seed("fuzz-book-epub", hostile[i], AXIS_BOOK_FORMAT_EPUB);

		g_assert_cmpint(file->state, ==, AXIS_BOOK_FILE_UNREADABLE);
		g_assert_null(file->title);
		g_assert_cmpuint(file->authors->len, ==, 0);
	}
	{
		g_autoptr(AxisBookFile) bomb = read_seed("fuzz-book-epub", "unreadable-bomb", AXIS_BOOK_FORMAT_EPUB);
		g_autoptr(AxisBookFile) lying = read_seed("fuzz-book-epub", "unreadable-bomb-lying", AXIS_BOOK_FORMAT_EPUB);
		g_autoptr(AxisBookFile) entity = read_seed("fuzz-book-epub", "unreadable-entity", AXIS_BOOK_FORMAT_EPUB);
		g_autoptr(AxisBookFile) dotdot = read_seed("fuzz-book-epub", "unreadable-dotdot", AXIS_BOOK_FORMAT_EPUB);

		g_assert_nonnull(strstr(bomb->problem, "inflate past the bound"));
		g_assert_nonnull(strstr(lying->problem, "inflate past the bound"));
		g_assert_nonnull(strstr(entity->problem, "entity"));
		g_assert_nonnull(strstr(dotdot->problem, "leads out of the archive"));
	}
	g_assert_cmpuint(each_seed("fuzz-book-epub", AXIS_BOOK_FORMAT_EPUB), >=, 13);
	g_assert_cmpuint(each_seed("fuzz-book-epub", AXIS_BOOK_FORMAT_KEPUB), >=, 13);
	g_assert_cmpuint(each_seed("fuzz-book-mobi", AXIS_BOOK_FORMAT_MOBI), >=, 7);
	g_assert_cmpuint(each_seed("fuzz-book-mobi", AXIS_BOOK_FORMAT_AZW3), >=, 7);
	g_assert_cmpuint(each_seed("fuzz-book-pdf", AXIS_BOOK_FORMAT_PDF), >=, 4);
}

/* What the right book's EPUB says: its title, its author (not the
 * illustrator, whose EPUB 3 role is "ill"), its language and its ISBN. */
static void
test_epub_says(void)
{
	g_autoptr(AxisBookFile) file = read_seed("fuzz-book-epub", "ok-saltmere", AXIS_BOOK_FORMAT_EPUB);
	g_autoptr(AxisBookFile) other = read_seed("fuzz-book-epub", "ok-copper-lanterns", AXIS_BOOK_FORMAT_EPUB);
	g_autoptr(AxisBookFile) fonts = read_seed("fuzz-book-epub", "ok-font-obfuscation", AXIS_BOOK_FORMAT_EPUB);
	g_autofree gchar *said = NULL;

	g_assert_cmpint(file->state, ==, AXIS_BOOK_FILE_OK);
	g_assert_cmpstr(file->title, ==, "The Saltmere Ledger");
	g_assert_cmpuint(file->authors->len, ==, 1);
	g_assert_cmpstr(g_ptr_array_index(file->authors, 0), ==, "Ann Example");
	g_assert_cmpstr(file->language, ==, "en");
	g_assert_cmpuint(file->isbns->len, ==, 1);
	g_assert_cmpstr(g_ptr_array_index(file->isbns, 0), ==, "9780000000026");
	said = axis_book_file_describe(file);
	g_assert_cmpstr(said, ==, "\"The Saltmere Ledger\" by Ann Example, in en, ISBN 9780000000026");
	g_assert_cmpstr(other->title, ==, "Copper Lanterns");
	g_assert_cmpstr(g_ptr_array_index(other->isbns, 0), ==, "9780000000033");
	/* Fonts obfuscated, the content not: read. */
	g_assert_cmpint(fonts->state, ==, AXIS_BOOK_FILE_OK);
}

static void
test_mobi_says(void)
{
	g_autoptr(AxisBookFile) file = read_seed("fuzz-book-mobi", "ok-saltmere", AXIS_BOOK_FORMAT_MOBI);
	g_autoptr(AxisBookFile) locked = read_seed("fuzz-book-mobi", "locked-encrypted", AXIS_BOOK_FORMAT_MOBI);
	g_autoptr(AxisBookFile) pdf = read_seed("fuzz-book-pdf", "locked-encrypt", AXIS_BOOK_FORMAT_PDF);

	g_assert_cmpint(file->state, ==, AXIS_BOOK_FILE_OK);
	g_assert_cmpstr(file->title, ==, "The Saltmere Ledger");
	g_assert_cmpstr(g_ptr_array_index(file->authors, 0), ==, "Ann Example");
	g_assert_cmpstr(file->language, ==, "en");
	g_assert_cmpstr(g_ptr_array_index(file->isbns, 0), ==, "9780000000026");
	g_assert_cmpint(locked->state, ==, AXIS_BOOK_FILE_LOCKED);
	g_assert_nonnull(strstr(locked->problem, "encryption field"));
	g_assert_cmpint(pdf->state, ==, AXIS_BOOK_FILE_LOCKED);
	g_assert_nonnull(strstr(pdf->problem, "/Encrypt"));
}

static void
test_isbn(void)
{
	static const struct
	{
		const gchar *text;
		const gchar *isbn;
	} cases[] = {
		{ "urn:isbn:9780000000026", "9780000000026" },
		{ "978-0-00-000002-6", "9780000000026" },
		{ "ISBN 0000000019", "9780000000019" },
		{ "isbn:000000001X", NULL },
		{ "9780000000027", NULL },
		{ "urn:uuid:12345678-1234-1234-1234-123456789012", NULL },
		{ "", NULL }
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autofree gchar *isbn = axis_book_file_isbn(cases[i].text);

		g_assert_cmpstr(isbn, ==, cases[i].isbn);
	}
}

static void
test_format_of_name(void)
{
	g_assert_cmpint(axis_book_file_format_of_name("The Saltmere Ledger.epub", 24), ==, AXIS_BOOK_FORMAT_EPUB);
	g_assert_cmpint(axis_book_file_format_of_name("a.KEPUB.EPUB", 12), ==, AXIS_BOOK_FORMAT_KEPUB);
	g_assert_cmpint(axis_book_file_format_of_name("a.azw3", 6), ==, AXIS_BOOK_FORMAT_AZW3);
	g_assert_cmpint(axis_book_file_format_of_name("a.azw", 5), ==, AXIS_BOOK_FORMAT_AZW);
	g_assert_cmpint(axis_book_file_format_of_name("a.Mobi", 6), ==, AXIS_BOOK_FORMAT_MOBI);
	g_assert_cmpint(axis_book_file_format_of_name("a.pdf", 5), ==, AXIS_BOOK_FORMAT_PDF);
	g_assert_cmpint(axis_book_file_format_of_name(".epub", 5), ==, AXIS_BOOK_FORMAT_NONE);
	g_assert_cmpint(axis_book_file_format_of_name("cover.jpg", 9), ==, AXIS_BOOK_FORMAT_NONE);
	g_assert_cmpint(axis_book_file_format_of_name("a.epub.part", 11), ==, AXIS_BOOK_FORMAT_NONE);
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/book-file/hostile", test_hostile);
	g_test_add_func("/book-file/epub-says", test_epub_says);
	g_test_add_func("/book-file/mobi-says", test_mobi_says);
	g_test_add_func("/book-file/isbn", test_isbn);
	g_test_add_func("/book-file/format-of-name", test_format_of_name);
	return g_test_run();
}
