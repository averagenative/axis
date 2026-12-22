/*
 * axis-release-book.h - the reader of a book's release name
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * A book's release name has no identifier and no fixed order.  This reader,
 * apart from the film and episode reader (axis-release.h), reads the forms
 * the design of the books module lists (add-books-module, design.md,
 * section 4):
 *
 *   Ann Example - The Saltmere Ledger (2021) (retail) (epub)
 *   Ann Example - Saltmere Cycle 03 - The Copperfen Gate [epub]
 *   Ann Example - [Saltmere Cycle 03] - The Copperfen Gate
 *   Example, Ann - The Saltmere Ledger
 *   The Saltmere Ledger by Ann Example [ENG / epub]
 *   The Saltmere Ledger (2021) - Ann Example.epub
 *   Ann_Example-The_Saltmere_Ledger-RETAIL-EPUB-2021-GRP
 *   The.Saltmere.Ledger.2021.EPUB
 *   Ann Example - The Saltmere Ledger (Epub).rar
 *
 * into the author part, the title, a series and its number, a year, the
 * formats the name states (epub, kepub, azw3, azw, mobi, pdf), a language,
 * the mark "retail", and the marks of a pack, a summary, a study guide and an
 * audio release.  Nothing is inferred: a format is reported only when the
 * name states it.  What is in brackets and not understood is reported as
 * such.  The reader never fails on text: a part it cannot find is %NULL (or
 * 0), and a name with no author part says so.  Input longer than
 * %AXIS_RELEASE_NAME_MAX bytes, or that is not valid UTF-8 or holds a control
 * character, is refused and no field is reported.  Reading is linear in the
 * name.  Pure: no I/O.
 */

#ifndef AXIS_RELEASE_BOOK_H
#define AXIS_RELEASE_BOOK_H

#include <glib.h>

G_BEGIN_DECLS

/**
 * AxisBookFormat:
 *
 * The formats of an ebook a name may state.  %AXIS_BOOK_FORMAT_NONE: none
 * stated.  Their names ("epub", "kepub", "azw3", "azw", "mobi", "pdf") are
 * the words of a format profile (book_profile.formats).
 */
typedef enum
{
	AXIS_BOOK_FORMAT_NONE = 0,
	AXIS_BOOK_FORMAT_EPUB,
	AXIS_BOOK_FORMAT_KEPUB,
	AXIS_BOOK_FORMAT_AZW3,
	AXIS_BOOK_FORMAT_AZW,
	AXIS_BOOK_FORMAT_MOBI,
	AXIS_BOOK_FORMAT_PDF
} AxisBookFormat;

#define AXIS_BOOK_N_FORMATS (AXIS_BOOK_FORMAT_PDF + 1)
#define AXIS_BOOK_FORMAT_BIT(f) (1u << (guint)(f))

/* "epub", ...; "" for none. */
const gchar *
axis_book_format_name(AxisBookFormat format);

/* "EPUB", "KEPUB", "AZW3", "AZW", "MOBI", "PDF"; "no format stated" for
 * none. */
const gchar *
axis_book_format_label(AxisBookFormat format);

/* A format's word, in any case ("EPUB", "epub"), without a dot; %FALSE for
 * anything else. */
gboolean
axis_book_format_from_name(
	const gchar    *name,
	AxisBookFormat *format
);

/**
 * AxisReleaseBook:
 * @refused: (nullable): static words when the name was not read at all ("it
 *   is longer than 512 bytes", "it is not text"); then nothing else is set
 * @author: (nullable): the author part as the name writes it ("Ann
 *   Example", "Example, Ann"); %NULL when the name has no author part
 * @title: (nullable): the title, without what was read off it
 * @series: (nullable): a series the name places the book in
 * @series_number: its number in @series, -1 for none
 * @year: a year the name states, 0 for none
 * @formats: every format the name states (AXIS_BOOK_FORMAT_BIT())
 * @format: the first of them as written, %AXIS_BOOK_FORMAT_NONE for none
 * @language: (nullable): an ISO 639-1 code the name states
 * @retail: the name says "retail"
 * @pack: several books in one release ("Books 1-4", "Collected Works",
 *   "Complete Series", "Omnibus", "Box Set", "Collection")
 * @pack_words: (nullable): with @pack, the words that said so, as written
 * @summary: a summary of a book ("Summary of ...", "(Summary)")
 * @study_guide: a study guide or a workbook for a book
 * @audio: an audio release (an audiobook, "unabridged", "m4b", "mp3",
 *   "narrated by")
 * @either_order: two parts, "A - B", that may be "Title - Author" as well:
 *   a matcher may try @title as the author part and @author as the title
 * @unknown: (element-type utf8): what was in brackets and not understood
 */
typedef struct
{
	const gchar    *refused;
	gchar          *author;
	gchar          *title;
	gchar          *series;
	gint            series_number;
	gint            year;
	guint           formats;
	AxisBookFormat  format;
	gchar          *language;
	gboolean        retail;
	gboolean        pack;
	gchar          *pack_words;
	gboolean        summary;
	gboolean        study_guide;
	gboolean        audio;
	gboolean        either_order;
	GPtrArray      *unknown;
} AxisReleaseBook;

/**
 * axis_release_book_parse:
 * @name: (nullable): a release name
 *
 * Returns: (transfer full): what the name says (never %NULL; see @refused)
 */
AxisReleaseBook *
axis_release_book_parse(const gchar *name);

/**
 * axis_release_book_parse_for:
 * @name: (nullable): a release name
 * @author: (nullable): the first author of the book that is looked for
 *
 * As axis_release_book_parse(), and a hyphen without spaces that touches
 * @author in @name is read as the one between the author and the title
 * ("Ann.Example-Ashes.EPUB", "Ashes-Ann Example [epub]"): without the author
 * nothing tells it from the hyphen of a word.
 *
 * Returns: (transfer full): what the name says (never %NULL; see @refused)
 */
AxisReleaseBook *
axis_release_book_parse_for(
	const gchar *name,
	const gchar *author
);

void
axis_release_book_free(AxisReleaseBook *book);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisReleaseBook, axis_release_book_free)

/* One line naming every field found, for logs and test messages. */
gchar *
axis_release_book_describe(const AxisReleaseBook *book);

/* The ISO 639-1 code of a language as a book's release names it, in any
 * case: its name ("English", "deutsch"), its three-letter code ("eng") or
 * its two-letter code ("en"); static, %NULL for one the reader does not
 * know. */
const gchar *
axis_release_book_language(const gchar *word);

G_END_DECLS

#endif /* AXIS_RELEASE_BOOK_H */
