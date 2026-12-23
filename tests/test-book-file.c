/*
 * test-book-file.c - what a downloaded book file says of itself: the
 * readers of EPUB, MOBI and PDF, and every seed of their fuzz targets
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Spec scenarios (books): A hostile file (a ZIP whose entry would inflate
 * past the bound, a package document that declares an entity), and what
 * the right book's file says; an ISBN with an X inside thirteen characters,
 * a linearized PDF locked in its first-page trailer, and what is kept of a
 * file fitting book_file's checks whatever it holds.  The seeds are the made-up files of
 * tests/fuzz/corpus/fuzz-book-{epub,mobi,pdf}: each name begins with what
 * the reader must make of it ("ok-", "locked-", "unreadable-",
 * "notformat-").
 */

#include <glib.h>
#include <string.h>

#include "import/axis-book-epub.h"
#include "import/axis-book-file.h"
#include "import/axis-book-zip-write.h"
#include "import/axis-book-zip.h"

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
	g_assert_cmpuint(each_seed("fuzz-book-epub", AXIS_BOOK_FORMAT_EPUB), >=, 54);
	g_assert_cmpuint(each_seed("fuzz-book-epub", AXIS_BOOK_FORMAT_KEPUB), >=, 54);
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
		{ "", NULL },
		/* An X is the check digit of an ISBN-10 alone: "978000000X002"
		 * would pass the ISBN-13's sum (X counted as 40), and no table
		 * takes it. */
		{ "000000006X", "9780000000064" },
		{ "urn:isbn:0-00-000006-x", "9780000000064" },
		{ "978000000X002", NULL },
		{ "urn:isbn:978-0-00-000X00-2", NULL },
		{ "000000006X1", NULL },
		{ "000000006X002", NULL },
		{ "00000000X6", NULL },
		{ "X", NULL }
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autofree gchar *isbn = axis_book_file_isbn(cases[i].text);

		g_assert_cmpstr(isbn, ==, cases[i].isbn);
		g_assert_true(isbn == NULL || axis_book_file_isbn13_valid(isbn));
	}
	g_assert_false(axis_book_file_isbn13_valid("978000000X002"));
	g_assert_false(axis_book_file_isbn13_valid("9770000000028"));
	g_assert_false(axis_book_file_isbn13_valid("978000000002"));
	g_assert_true(axis_book_file_isbn13_valid("9780000000026"));
}

/* An EPUB and a MOBI whose ISBN is "978000000X002": read, with no ISBN (it
 * was kept as an ISBN-13 and then refused by the book_file table, after the
 * file was placed). */
static void
test_isbn_x_in_file(void)
{
	g_autoptr(AxisBookFile) epub = read_seed("fuzz-book-epub", "ok-isbn-x", AXIS_BOOK_FORMAT_EPUB);
	g_autoptr(AxisBookFile) mobi = read_seed("fuzz-book-mobi", "ok-isbn-x", AXIS_BOOK_FORMAT_MOBI);

	g_assert_cmpint(epub->state, ==, AXIS_BOOK_FILE_OK);
	g_assert_cmpstr(epub->title, ==, "The Saltmere Ledger");
	g_assert_cmpuint(epub->isbns->len, ==, 0);
	g_assert_cmpint(mobi->state, ==, AXIS_BOOK_FILE_OK);
	g_assert_cmpstr(mobi->title, ==, "The Saltmere Ledger");
	g_assert_cmpuint(mobi->isbns->len, ==, 0);
}

/* A PDF of @size bytes or more: its header, @start (its first object and,
 * for a linearized PDF, its first-page trailer), filler, then @end. */
static GByteArray *
pdf_of(
	const gchar *start,
	gsize        size,
	const gchar *end
){
	GByteArray *pdf = g_byte_array_new();
	static const gchar header[] = "%PDF-1.7\n";
	static const gchar filler[] = "q Q\n";

	g_byte_array_append(pdf, (const guint8 *)header, strlen(header));
	g_byte_array_append(pdf, (const guint8 *)start, strlen(start));
	while (pdf->len + strlen(end) < size)
		g_byte_array_append(pdf, (const guint8 *)filler, strlen(filler));
	g_byte_array_append(pdf, (const guint8 *)end, strlen(end));
	return pdf;
}

/* A linearized PDF may name /Encrypt only in its first-page trailer, near
 * its start: locked, whatever its last trailer says.  The start is read to
 * AXIS_BOOK_FILE_PDF_HEAD bytes and no further.  (And the seed
 * locked-linearized of fuzz-book-pdf, which each_seed() reads.) */
static void
test_pdf_linearized(void)
{
	static const gchar first[] = "1 0 obj\n<< /Linearized 1 /L 90000 /O 3 /E 0 /N 1 /T 0 >>\nendobj\n"
		"xref\n0 1\n0000000000 65535 f \ntrailer\n<< /Size 4 /Root 2 0 R /Encrypt 5 0 R /Prev 0 >>\n"
		"startxref\n0\n%%EOF\n";
	static const gchar plain[] = "1 0 obj\n<< /Linearized 1 /L 90000 /O 3 /E 0 /N 1 /T 0 >>\nendobj\n"
		"xref\n0 1\n0000000000 65535 f \ntrailer\n<< /Size 4 /Root 2 0 R /Prev 0 >>\nstartxref\n0\n%%EOF\n";
	static const gchar end[] = "trailer\n<< /Size 4 /Root 2 0 R >>\nstartxref\n0\n%%EOF\n";
	gsize size = AXIS_BOOK_FILE_PDF_TAIL + 20000;
	g_autoptr(GByteArray) locked = pdf_of(first, size, end);
	g_autoptr(GByteArray) open = pdf_of(plain, size, end);
	g_autoptr(AxisBookFile) a = NULL;
	g_autoptr(AxisBookFile) b = NULL;
	g_autoptr(AxisBookFile) c = NULL;
	g_autoptr(AxisBookFile) seed = read_seed("fuzz-book-pdf", "locked-linearized", AXIS_BOOK_FORMAT_PDF);

	/* (Nothing of the first trailer is in the last 64 KiB.) */
	g_assert_cmpuint(locked->len, >, AXIS_BOOK_FILE_PDF_TAIL + 1000);
	a = axis_book_file_read_bytes(AXIS_BOOK_FORMAT_PDF, locked->data, locked->len);
	g_assert_cmpint(a->state, ==, AXIS_BOOK_FILE_LOCKED);
	g_assert_nonnull(strstr(a->problem, "first-page trailer"));
	b = axis_book_file_read_bytes(AXIS_BOOK_FORMAT_PDF, open->data, open->len);
	g_assert_cmpint(b->state, ==, AXIS_BOOK_FILE_OK);
	g_assert_cmpint(seed->state, ==, AXIS_BOOK_FILE_LOCKED);
	/* Bounded: an /Encrypt past the head and before the tail is not read
	 * (an /Encrypt is in a trailer, which is at one end or the other). */
	{
		g_autoptr(GByteArray) far = pdf_of(plain, AXIS_BOOK_FILE_PDF_HEAD + 100, "");
		g_autoptr(GByteArray) rest = pdf_of("/Encrypt 5 0 R\n", AXIS_BOOK_FILE_PDF_TAIL + 100, end);
		guint at = far->len;

		/* (rest without its own header.) */
		g_byte_array_append(far, rest->data + 9, rest->len - 9);
		g_assert_cmpuint(at, >, AXIS_BOOK_FILE_PDF_HEAD);
		g_assert_cmpuint(at, <, far->len - AXIS_BOOK_FILE_PDF_TAIL);
		c = axis_book_file_read_bytes(AXIS_BOOK_FORMAT_PDF, far->data, far->len);
		g_assert_cmpint(c->state, ==, AXIS_BOOK_FILE_OK);
	}
}

/* Whether @text is kept as book_file's checks take it: valid UTF-8 of
 * 1 to @max characters, one line, no control character. */
static void
assert_kept(
	const gchar *text,
	glong        max
){
	const gchar *p;

	if (text == NULL)
		return;
	g_assert_true(g_utf8_validate(text, -1, NULL));
	g_assert_cmpint(g_utf8_strlen(text, -1), >=, 1);
	g_assert_cmpint(g_utf8_strlen(text, -1), <=, max);
	g_assert_true(text[0] != ' ' && text[strlen(text) - 1] != ' ');
	for (p = text; *p != '\0'; p = g_utf8_next_char(p))
		g_assert_false(g_unichar_iscntrl(g_utf8_get_char(p)));
}

/* Whatever a reading holds, what is kept of it fits book_file's checks
 * (said_title, said_authors, said_language, said_isbn) or is dropped:
 * texts too long, empty, of control characters or of bytes that are not
 * UTF-8, too many authors, and an ISBN that is not thirteen digits. */
static void
test_stored_fits(void)
{
	g_autoptr(AxisBookFile) file = g_new0(AxisBookFile, 1);
	AxisBookFileStored stored;
	GString *title = g_string_new(NULL);
	guint i;

	file->state = AXIS_BOOK_FILE_OK;
	file->format = AXIS_BOOK_FORMAT_EPUB;
	file->authors = g_ptr_array_new_with_free_func(g_free);
	file->isbns = g_ptr_array_new_with_free_func(g_free);
	/* (Built by hand: more than any reader gives.) */
	for (i = 0; i < 1500; i++)
		g_string_append(title, i % 7 == 0 ? "\xc3\xa9\x01" : i % 11 == 0 ? "\xff\xfe" : "Saltmere ");
	file->title = g_string_free(title, FALSE);
	for (i = 0; i < 40; i++)
		g_ptr_array_add(file->authors, g_strnfill(300, 'a' + (gchar)(i % 26)));
	g_ptr_array_add(file->authors, g_strdup(""));
	file->language = g_strdup("\t \x02 ");
	g_ptr_array_add(file->isbns, g_strdup("978000000X002"));
	g_ptr_array_add(file->isbns, g_strdup(""));
	g_ptr_array_add(file->isbns, g_strdup("9780000000026"));

	axis_book_file_stored(file, &stored);
	assert_kept(stored.title, AXIS_BOOK_FILE_STORED_TITLE);
	g_assert_nonnull(stored.title);
	assert_kept(stored.authors, AXIS_BOOK_FILE_STORED_AUTHORS);
	g_assert_nonnull(stored.authors);
	g_assert_true(g_str_has_prefix(stored.authors, "aaa"));
	g_assert_null(stored.language);
	g_assert_cmpstr(stored.isbn, ==, "9780000000026");
	axis_book_file_stored_clear(&stored);

	/* Only the ISBN that is not one: none kept; a long language cut. */
	g_ptr_array_set_size(file->isbns, 0);
	g_ptr_array_add(file->isbns, g_strdup("978000000X002"));
	g_free(file->language);
	file->language = g_strnfill(200, 'e');
	axis_book_file_stored(file, &stored);
	g_assert_null(stored.isbn);
	assert_kept(stored.language, AXIS_BOOK_FILE_STORED_LANGUAGE);
	g_assert_cmpint(g_utf8_strlen(stored.language, -1), ==, AXIS_BOOK_FILE_STORED_LANGUAGE);
	axis_book_file_stored_clear(&stored);

	/* A file that was not read: nothing. */
	file->state = AXIS_BOOK_FILE_LOCKED;
	axis_book_file_stored(file, &stored);
	g_assert_true(stored.title == NULL && stored.authors == NULL && stored.language == NULL && stored.isbn == NULL);
	axis_book_file_stored(NULL, &stored);
	g_assert_true(stored.title == NULL && stored.isbn == NULL);

	/* Every seed: what is kept of it fits. */
	{
		static const struct
		{
			const gchar    *target;
			AxisBookFormat  format;
		} targets[] = {
			{ "fuzz-book-epub", AXIS_BOOK_FORMAT_EPUB }, { "fuzz-book-mobi", AXIS_BOOK_FORMAT_MOBI },
			{ "fuzz-book-pdf", AXIS_BOOK_FORMAT_PDF }
		};
		guint t;

		for (t = 0; t < G_N_ELEMENTS(targets); t++) {
			g_autofree gchar *dir_path = g_build_filename(CORPUS, targets[t].target, NULL);
			g_autoptr(GDir) dir = g_dir_open(dir_path, 0, NULL);
			const gchar *name;

			g_assert_nonnull(dir);
			while ((name = g_dir_read_name(dir)) != NULL) {
				g_autoptr(AxisBookFile) seed = read_seed(targets[t].target, name, targets[t].format);

				axis_book_file_stored(seed, &stored);
				assert_kept(stored.title, AXIS_BOOK_FILE_STORED_TITLE);
				assert_kept(stored.authors, AXIS_BOOK_FILE_STORED_AUTHORS);
				assert_kept(stored.language, AXIS_BOOK_FILE_STORED_LANGUAGE);
				g_assert_true(stored.isbn == NULL || axis_book_file_isbn13_valid(stored.isbn));
				axis_book_file_stored_clear(&stored);
			}
		}
	}
}


/* ── The EPUB check, relaxed (design.md, section 6f) ──────────────── */

#define EPUB "fuzz-book-epub"

static void
assert_epub_ok(
	const gchar *name,
	const gchar *title
){
	g_autoptr(AxisBookFile) file = read_seed(EPUB, name, AXIS_BOOK_FORMAT_EPUB);

	if (file->state != AXIS_BOOK_FILE_OK)
		g_error("%s: state %d (%s)", name, file->state, file->problem != NULL ? file->problem : "none");
	g_assert_null(file->problem);
	g_assert_cmpstr(file->title, ==, title);
}

/* A seed refused as @state, with @words in its reason, and nothing kept. */
static void
assert_epub_refused(
	const gchar    *name,
	AxisBookFileState state,
	const gchar    *words
){
	g_autoptr(AxisBookFile) file = read_seed(EPUB, name, AXIS_BOOK_FORMAT_EPUB);

	if (file->state != state)
		g_error("%s: state %d, not %d (%s)", name, file->state, state, file->problem != NULL ? file->problem : "none");
	g_assert_nonnull(file->problem);
	if (words != NULL && strstr(file->problem, words) == NULL)
		g_error("%s: the reason \"%s\" lacks \"%s\"", name, file->problem, words);
	g_assert_null(file->title);
	g_assert_cmpuint(file->authors->len, ==, 0);
}

/* Spec (books): The EPUB check takes a "mimetype" that is not first. */
static void
test_epub_mimetype_not_first(void)
{
	assert_epub_ok("ok-mimetype-third", "The Tidewrack Atlas");
	assert_epub_ok("ok-mimetype-last-deflated", "The Tidewrack Atlas");
}

static void
test_epub_mimetype_deflated(void)
{
	assert_epub_ok("ok-mimetype-deflated", "The Tidewrack Atlas");
}

static void
test_epub_mimetype_content(void)
{
	assert_epub_ok("ok-mimetype-newline", "The Tidewrack Atlas");
	assert_epub_ok("ok-mimetype-spaces", "The Tidewrack Atlas");
	assert_epub_refused("notformat-mimetype-wrong", AXIS_BOOK_FILE_NOT_FORMAT, "application/epub+zip");
	assert_epub_refused("unreadable-mimetype-65", AXIS_BOOK_FILE_UNREADABLE, "bound");
	assert_epub_refused("unreadable-mimetype-twice", AXIS_BOOK_FILE_UNREADABLE, "one name");
}

static void
test_epub_first_entry_at_zero(void)
{
	assert_epub_refused("notformat-mimetype-third-no-entry-at-zero", AXIS_BOOK_FILE_NOT_FORMAT, "first entry");
}

/* Spec (books): bytes before the first local header, with the "mimetype"
 * third, are refused; the entry at byte 0 is read by its own header. */
static void
test_epub_prefix_stub(void)
{
	assert_epub_refused("notformat-prefix-stub", AXIS_BOOK_FILE_NOT_FORMAT, "not a ZIP archive");
	/* A directory entry at offset 0 whose local header names another file. */
	assert_epub_refused("unreadable-zero-entry-name-mismatch", AXIS_BOOK_FILE_UNREADABLE, "disagree");
	/* A joined ZIP whose directory honestly lists its first entry at 0. */
	assert_epub_ok("ok-concat-other-zip", "The Tidewrack Atlas");
}

static void
test_epub_no_mimetype(void)
{
	assert_epub_refused("notformat-no-mimetype", AXIS_BOOK_FILE_NOT_FORMAT, "mimetype");
	assert_epub_refused("notformat-no-mimetype-relaxed", AXIS_BOOK_FILE_NOT_FORMAT, "mimetype");
}

static void
test_epub_package_latin1(void)
{
	assert_epub_ok("ok-package-latin1-ascii", "The Tidewrack Atlas");
	assert_epub_ok("ok-package-latin1-alias", "The Tidewrack Atlas");
	assert_epub_ok("ok-package-latin1-e9", "Le Caf\xc3\xa9 Saltmere");
	/* The C1 control character 0x85 is taken out as any control character. */
	{
		g_autoptr(AxisBookFile) file = read_seed(EPUB, "ok-package-latin1-c1", AXIS_BOOK_FORMAT_EPUB);

		g_assert_cmpint(file->state, ==, AXIS_BOOK_FILE_OK);
		g_assert_nonnull(file->title);
		g_assert_true(g_utf8_validate(file->title, -1, NULL));
		g_assert_nonnull(strstr(file->title, "Ledger"));
		g_assert_nonnull(strstr(file->title, "Atlas"));
	}
	/* container.xml too: its package document's name has a byte of Latin-1. */
	assert_epub_ok("ok-container-latin1-high", "The Tidewrack Atlas");
	/* The twin: a document type with an entity, in the same encoding. */
	assert_epub_refused("unreadable-package-latin1-entity", AXIS_BOOK_FILE_UNREADABLE, "entity");
	assert_epub_refused("unreadable-package-latin1-entity-ascii", AXIS_BOOK_FILE_UNREADABLE, "entity");
}

static void
test_epub_package_windows_1252(void)
{
	assert_epub_ok("ok-package-cp1252-quote", "The \xe2\x80\x9cTidewrack\xe2\x80\x9d Atlas");
	assert_epub_ok("ok-package-cp1252-ascii", "The Tidewrack Atlas");
	assert_epub_refused("unreadable-package-cp1252-81", AXIS_BOOK_FILE_UNREADABLE, "0x81");
	assert_epub_refused("unreadable-package-cp1252-9d", AXIS_BOOK_FILE_UNREADABLE, "0x9D");
}

static void
test_epub_package_other_encoding(void)
{
	assert_epub_refused("unreadable-package-sjis", AXIS_BOOK_FILE_UNREADABLE, "Shift_JIS");
	assert_epub_refused("unreadable-package-sjis-ascii", AXIS_BOOK_FILE_UNREADABLE, "Shift_JIS");
	assert_epub_refused("unreadable-container-sjis", AXIS_BOOK_FILE_UNREADABLE, "Shift_JIS");
	assert_epub_refused("unreadable-package-utf16", AXIS_BOOK_FILE_UNREADABLE, "UTF-16");
	assert_epub_refused("unreadable-package-utf16-declared", AXIS_BOOK_FILE_UNREADABLE, "UTF-16");
}

/* A refused encoding is named only when its name is an XML EncName; the
 * text of a problem is never anything else of the file. */
static void
test_epub_encoding_name_fixed_text(void)
{
	static const gchar *const seeds[] = {
		"unreadable-package-encoding-newline", "unreadable-package-encoding-esc",
		"unreadable-package-encoding-empty"
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(seeds); i++) {
		g_autoptr(AxisBookFile) file = read_seed(EPUB, seeds[i], AXIS_BOOK_FORMAT_EPUB);
		const gchar *c;

		g_assert_cmpint(file->state, ==, AXIS_BOOK_FILE_UNREADABLE);
		g_assert_nonnull(file->problem);
		g_assert_nonnull(strstr(file->problem, "an encoding Axis does not know"));
		for (c = file->problem; *c != '\0'; c++)
			g_assert_true((guchar)*c >= 0x20 && (guchar)*c <= 0x7e);
	}
	/* A well-formed name is still named. */
	assert_epub_refused("unreadable-package-sjis", AXIS_BOOK_FILE_UNREADABLE, "written in Shift_JIS");
}

/* Only a pseudo-attribute "encoding" counts, not the tail of another name. */
static void
test_epub_encoding_pseudo_attribute(void)
{
	assert_epub_ok("ok-package-encoding-substring", "Le Caf\xc3\xa9");
}

/* A fonts-only encryption.xml declared ISO-8859-1 in ASCII is read. */
static void
test_epub_encryption_latin1(void)
{
	assert_epub_ok("ok-encryption-latin1-ascii", "Le Caf\xc3\xa9");
}

static void
test_epub_package_bom_and_declaration(void)
{
	assert_epub_refused("unreadable-package-bom-latin1", AXIS_BOOK_FILE_UNREADABLE, "byte order mark");
	assert_epub_refused("unreadable-package-bom-cp1252", AXIS_BOOK_FILE_UNREADABLE, "byte order mark");
}

static void
test_epub_package_decoded_size(void)
{
	assert_epub_ok("ok-package-cp1252-1mib", "The Tidewrack Atlas");
	assert_epub_refused("unreadable-package-cp1252-1mib-plus-one", AXIS_BOOK_FILE_UNREADABLE, "bound");
}

/* Spec (books): what made the check safe is unchanged: every hostile seed of
 * stage 1c is refused as before, and the relaxed forms' twins are too. */
static void
test_epub_strict_unchanged(void)
{
	static const struct
	{
		const gchar    *name;
		AxisBookFileState state;
		const gchar    *words;
	} refused[] = {
		{ "unreadable-bomb", AXIS_BOOK_FILE_UNREADABLE, "inflate past the bound" },
		{ "unreadable-bomb-lying", AXIS_BOOK_FILE_UNREADABLE, "inflate past the bound" },
		{ "unreadable-entity", AXIS_BOOK_FILE_UNREADABLE, "entity" },
		{ "unreadable-dotdot", AXIS_BOOK_FILE_UNREADABLE, "leads out of the archive" },
		{ "unreadable-no-container", AXIS_BOOK_FILE_UNREADABLE, "container.xml" },
		{ "unreadable-mimetype-third-dotdot", AXIS_BOOK_FILE_UNREADABLE, "leads out of the archive" },
		{ "unreadable-mimetype-third-entity", AXIS_BOOK_FILE_UNREADABLE, "entity" },
		{ "locked-encryption", AXIS_BOOK_FILE_LOCKED, NULL },
		{ "locked-lcp", AXIS_BOOK_FILE_LOCKED, NULL },
		{ "locked-rights", AXIS_BOOK_FILE_LOCKED, NULL },
		{ "notformat-not-zip", AXIS_BOOK_FILE_NOT_FORMAT, NULL },
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(refused); i++)
		assert_epub_refused(refused[i].name, refused[i].state, refused[i].words);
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

/* ── The ZIP reader's own bounds ────────────────────────────────── */

/* One entry of a made-up ZIP, with the fields that a lie can be told in. */
typedef struct
{
	const gchar *name;
	const gchar *data;	/* stored as it is */
	guint16      flags;
	guint32      packed;	/* the directory's: 0 is the length of @data */
	guint32      size;	/* the directory's: 0 is the length of @data */
	const gchar *local_name;	/* the local header's, when it is another */
	guint        comment;	/* bytes of comment in the directory */
} RawEntry;

static void
raw16(
	GByteArray *out,
	guint       value
){
	guint8 bytes[2] = { (guint8)(value & 0xff), (guint8)(value >> 8) };

	g_byte_array_append(out, bytes, 2);
}

static void
raw32(
	GByteArray *out,
	guint32     value
){
	raw16(out, value & 0xffff);
	raw16(out, value >> 16);
}

/* A ZIP of stored entries. */
static GByteArray *
raw_zip(
	const RawEntry *entries,
	guint           n
){
	GByteArray *out = g_byte_array_new();
	g_autoptr(GByteArray) dir = g_byte_array_new();
	g_autofree guint8 *zeros = g_malloc0(65535);
	guint32 dir_at;
	guint i;

	for (i = 0; i < n; i++) {
		const RawEntry *e = &entries[i];
		guint32 length = e->data != NULL ? (guint32)strlen(e->data) : 0;
		guint32 packed = e->packed != 0 ? e->packed : length;
		guint32 size = e->size != 0 ? e->size : length;
		const gchar *local = e->local_name != NULL ? e->local_name : e->name;
		guint32 at = out->len;

		raw32(out, 0x04034b50);
		raw16(out, 20);
		raw16(out, e->flags);
		raw16(out, 0);
		raw16(out, 0);
		raw16(out, 0x21);
		raw32(out, 0);
		raw32(out, length);
		raw32(out, length);
		raw16(out, (guint)strlen(local));
		raw16(out, 0);
		g_byte_array_append(out, (const guint8 *)local, (guint)strlen(local));
		g_byte_array_append(out, (const guint8 *)(e->data != NULL ? e->data : ""), length);

		raw32(dir, 0x02014b50);
		raw16(dir, 20);
		raw16(dir, 20);
		raw16(dir, e->flags);
		raw16(dir, 0);
		raw16(dir, 0);
		raw16(dir, 0x21);
		raw32(dir, 0);
		raw32(dir, packed);
		raw32(dir, size);
		raw16(dir, (guint)strlen(e->name));
		raw16(dir, 0);
		raw16(dir, e->comment);
		raw16(dir, 0);
		raw16(dir, 0);
		raw32(dir, 0);
		raw32(dir, at);
		g_byte_array_append(dir, (const guint8 *)e->name, (guint)strlen(e->name));
		g_byte_array_append(dir, zeros, e->comment);
	}
	dir_at = out->len;
	g_byte_array_append(out, dir->data, dir->len);
	raw32(out, 0x06054b50);
	raw16(out, 0);
	raw16(out, 0);
	raw16(out, n);
	raw16(out, n);
	raw32(out, dir->len);
	raw32(out, dir_at);
	raw16(out, 0);
	return out;
}

/* What @entries make, opened and the first entry read: its state, and a
 * word of its problem. */
static void
assert_raw(
	const RawEntry    *entries,
	guint              n,
	AxisBookFileState  opens,
	AxisBookFileState  reads,
	const gchar       *words
){
	g_autoptr(GByteArray) zip = raw_zip(entries, n);
	g_auto(AxisBookZip) dir = { NULL, NULL };
	AxisBookMemorySource src;
	const gchar *problem = NULL;
	g_autofree gchar *bytes = NULL;
	gsize length = 0;

	axis_book_source_init_memory(&src, zip->data, zip->len);
	g_assert_cmpint(axis_book_zip_open(&src.source, AXIS_BOOK_FILE_MAX_ENTRIES, &dir, &problem), ==, opens);
	if (opens != AXIS_BOOK_FILE_OK) {
		if (strstr(problem, words) == NULL)
			g_error("the problem is \"%s\", not of \"%s\"", problem, words);
		return;
	}
	problem = NULL;
	g_assert_cmpint(axis_book_zip_read(&src.source, g_ptr_array_index(dir.entries, 0), 64 * 1024 * 1024, &bytes, &length, &problem), ==,
		reads);
	if (reads != AXIS_BOOK_FILE_OK) {
		if (problem == NULL || strstr(problem, words) == NULL)
			g_error("the problem is \"%s\", not of \"%s\"", problem, words);
	}
}

/* Spec: a ZIP's directory and its entries that disagree, are encrypted or
 * are too many are refused, each by its own check */
static void
test_zip_bounds(void)
{
	RawEntry one[1];
	RawEntry *many;
	guint i;

	memset(one, 0, sizeof(one));
	one[0].name = "a.txt";
	one[0].data = "hello";
	assert_raw(one, 1, AXIS_BOOK_FILE_OK, AXIS_BOOK_FILE_OK, NULL);
	/* A stored entry whose two sizes differ is no entry: its text would be
	 * as long as the larger and hold memory that was never set. */
	one[0].size = 16 * 1024 * 1024;
	assert_raw(one, 1, AXIS_BOOK_FILE_OK, AXIS_BOOK_FILE_UNREADABLE, "disagree");
	one[0].size = 100;
	assert_raw(one, 1, AXIS_BOOK_FILE_OK, AXIS_BOOK_FILE_UNREADABLE, "disagree");
	one[0].size = 0;
	one[0].packed = 3;
	assert_raw(one, 1, AXIS_BOOK_FILE_OK, AXIS_BOOK_FILE_UNREADABLE, "disagree");
	/* The ZIP's own encryption. */
	one[0].packed = 0;
	one[0].flags = 1;
	assert_raw(one, 1, AXIS_BOOK_FILE_OK, AXIS_BOOK_FILE_UNREADABLE, "encrypted");
	/* A local header that names another entry, of the same length or not. */
	one[0].flags = 0;
	one[0].local_name = "b.txt";
	assert_raw(one, 1, AXIS_BOOK_FILE_OK, AXIS_BOOK_FILE_UNREADABLE, "disagree");
	one[0].local_name = "bb.txt";
	assert_raw(one, 1, AXIS_BOOK_FILE_OK, AXIS_BOOK_FILE_UNREADABLE, "disagree");

	/* 10,000 entries are read, 10,001 are not. */
	many = g_new0(RawEntry, AXIS_BOOK_FILE_MAX_ENTRIES + 1);
	for (i = 0; i <= AXIS_BOOK_FILE_MAX_ENTRIES; i++) {
		many[i].name = g_strdup_printf("e%u.txt", i);
		many[i].data = "x";
	}
	assert_raw(many, AXIS_BOOK_FILE_MAX_ENTRIES, AXIS_BOOK_FILE_OK, AXIS_BOOK_FILE_OK, NULL);
	assert_raw(many, AXIS_BOOK_FILE_MAX_ENTRIES + 1, AXIS_BOOK_FILE_UNREADABLE, AXIS_BOOK_FILE_OK, "out of bounds");
	for (i = 0; i <= AXIS_BOOK_FILE_MAX_ENTRIES; i++)
		g_free((gchar *)many[i].name);
	g_free(many);

	/* A directory of 4 MiB is read, one a little larger is not: 64 entries
	 * with a comment of 65,535 bytes each are 4,194,304 and some. */
	many = g_new0(RawEntry, 64);
	for (i = 0; i < 64; i++) {
		many[i].data = "x";
		many[i].comment = 65535;
	}
	{
		gchar *names[64];

		for (i = 0; i < 64; i++) {
			names[i] = g_strdup_printf("e%02u.txt", i);
			many[i].name = names[i];
		}
		assert_raw(many, 63, AXIS_BOOK_FILE_OK, AXIS_BOOK_FILE_OK, NULL);
		assert_raw(many, 64, AXIS_BOOK_FILE_UNREADABLE, AXIS_BOOK_FILE_OK, "out of bounds");
		for (i = 0; i < 64; i++)
			g_free(names[i]);
	}
	g_free(many);
}

/* Names that a hash cannot keep apart: "Aa" and "B@" have one hash, so the
 * names of 14 such pairs, 16,384 of them, have one hash.  @n of them, after
 * @prefix. */
static gchar *
colliding(
	const gchar *prefix,
	guint        n
){
	GString *name = g_string_new(prefix);
	guint bit;

	for (bit = 0; bit < 14; bit++)
		g_string_append(name, (n >> bit) & 1 ? "B@" : "Aa");
	return g_string_free(name, FALSE);
}

/* An EPUB with @n entries after its package, whose names all collide.  Its
 * manifest names three of them, one of the last. */
static GByteArray *
colliding_epub(guint n)
{
	static const gchar container[] = "<?xml version=\"1.0\"?><container version=\"1.0\" "
		"xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\"><rootfiles><rootfile full-path=\"OEBPS/content.opf\" "
		"media-type=\"application/oebps-package+xml\"/></rootfiles></container>";
	g_autofree gchar *head = g_strnfill(200, 'x');
	g_autofree gchar *base = g_strconcat("OEBPS/", head, NULL);
	g_autofree RawEntry *entries = g_new0(RawEntry, n + 3);
	g_autofree gchar *opf = NULL;
	g_autofree gchar *last = colliding(head, n - 1);
	GByteArray *bytes;
	guint i;

	opf = g_strdup_printf("<?xml version=\"1.0\"?><package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\" "
		"unique-identifier=\"id\"><metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\"><dc:identifier id=\"id\">x"
		"</dc:identifier><dc:title>Saltmere</dc:title></metadata><manifest><item id=\"a\" href=\"%s\" "
		"media-type=\"application/xhtml+xml\"/><item id=\"b\" href=\"%s\" media-type=\"application/xhtml+xml\"/>"
		"</manifest><spine><itemref idref=\"a\"/><itemref idref=\"b\"/></spine></package>", head, last);
	entries[0].name = "mimetype";
	entries[0].data = "application/epub+zip";
	entries[1].name = "META-INF/container.xml";
	entries[1].data = container;
	entries[2].name = "OEBPS/content.opf";
	entries[2].data = opf;
	for (i = 0; i < n; i++) {
		entries[i + 3].name = colliding(base, i);
		entries[i + 3].data = "x";
	}
	/* (n + 3 entries, and the first of them is the one that the last item
	 * of the manifest names, with the same prefix as the rest.) */
	bytes = raw_zip(entries, n + 3);
	for (i = 0; i < n; i++)
		g_free((gchar *)entries[i + 3].name);
	return bytes;
}

/* Spec: a made-up EPUB cannot keep Axis busy for seconds: 9,990 entries,
 * manifest ids and hrefs of one hash are read in well under the second
 * that a table of hashes needed ten of */
static void
test_epub_colliding_names(void)
{
	g_autoptr(GByteArray) bytes = colliding_epub(AXIS_BOOK_FILE_MAX_ENTRIES - 3);
	AxisBookMemorySource src;
	g_autoptr(AxisBookEpub) epub = NULL;
	const gchar *problem = NULL;
	gint64 start = g_get_monotonic_time();

	axis_book_source_init_memory(&src, bytes->data, bytes->len);
	if (axis_book_epub_open(&src.source, &epub, &problem) != AXIS_BOOK_FILE_OK)
		g_error("the made-up EPUB is refused: %s", problem);
	if (axis_book_epub_read_structure(epub, &problem) != AXIS_BOOK_FILE_OK)
		g_error("the made-up EPUB's structure is refused: %s", problem);
	g_assert_cmpuint(axis_book_epub_get_n_items(epub), ==, 2);
	g_assert_cmpint(axis_book_epub_get_item(epub, 1)->entry, >=, 0);
	/* (It took more than 10 seconds with a table of hashes: 2 are allowed
	 * for a slow machine.) */
	g_assert_cmpint(g_get_monotonic_time() - start, <, 2 * G_USEC_PER_SEC);
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/book-file/hostile", test_hostile);
	g_test_add_func("/book-file/epub-says", test_epub_says);
	g_test_add_func("/book-file/mobi-says", test_mobi_says);
	g_test_add_func("/book-file/isbn", test_isbn);
	g_test_add_func("/book-file/isbn-x-in-file", test_isbn_x_in_file);
	g_test_add_func("/book-file/pdf-linearized", test_pdf_linearized);
	g_test_add_func("/book-file/stored-fits", test_stored_fits);
	g_test_add_func("/book-file/format-of-name", test_format_of_name);
	g_test_add_func("/book-file/epub/mimetype-not-first", test_epub_mimetype_not_first);
	g_test_add_func("/book-file/epub/mimetype-deflated", test_epub_mimetype_deflated);
	g_test_add_func("/book-file/epub/mimetype-content", test_epub_mimetype_content);
	g_test_add_func("/book-file/epub/first-entry-at-zero", test_epub_first_entry_at_zero);
	g_test_add_func("/book-file/epub/prefix-stub", test_epub_prefix_stub);
	g_test_add_func("/book-file/epub/encoding-name-fixed-text", test_epub_encoding_name_fixed_text);
	g_test_add_func("/book-file/epub/encoding-pseudo-attribute", test_epub_encoding_pseudo_attribute);
	g_test_add_func("/book-file/epub/encryption-latin1", test_epub_encryption_latin1);
	g_test_add_func("/book-file/epub/no-mimetype", test_epub_no_mimetype);
	g_test_add_func("/book-file/epub/package-latin1", test_epub_package_latin1);
	g_test_add_func("/book-file/epub/package-windows-1252", test_epub_package_windows_1252);
	g_test_add_func("/book-file/epub/package-other-encoding", test_epub_package_other_encoding);
	g_test_add_func("/book-file/epub/package-bom-and-declaration", test_epub_package_bom_and_declaration);
	g_test_add_func("/book-file/epub/package-decoded-size", test_epub_package_decoded_size);
	g_test_add_func("/book-file/epub/strict-unchanged", test_epub_strict_unchanged);
	g_test_add_func("/book-file/zip/bounds", test_zip_bounds);
	g_test_add_func("/book-file/epub/colliding-names", test_epub_colliding_names);
	return g_test_run();
}
