/*
 * fuzz-book-chapter.c - libFuzzer target for the rebuild of a book's
 * chapter (import/axis-book-chapter.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The input is a chapter's bytes, read as the chapter "OEBPS/ch1.xhtml" of
 * a made-up book whose spine is ch1, ch2 and text/c3, and whose manifest
 * holds the images img/a.jpg and img/b.png.  Whatever it is, the rebuild
 * returns a chapter or a reason without crashing or taking long, and every
 * page it writes is checked by a checker of this file's own, written from
 * HTML's rules and from the allow-list of books' design.md (section 6d), not
 * from the rebuild's code:
 *
 *  - the page is a sequence of tags and text that a tokenizer reads whole:
 *    every '<' begins a tag, every '&' one of the five escapes, every
 *    element of the table (or Axis's span of class book-note) and nothing
 *    else, the void ones (br, wbr, hr, img) written " />" and never closed,
 *    every other one closed in order;
 *  - every attribute is one the list keeps on that element, each within its
 *    range, every id bk-N, every address one that Axis makes (a chapter's
 *    page, ?to= of percent-encoding, #bk-N, an image's address of numbers),
 *    and every img has its src, loading="lazy" and decoding="async";
 *  - the content model holds: no p with an element below it that closes a
 *    p, no heading whose parent is a heading, no a inside an a, li only in
 *    ul or ol, dt and dd only in dl, rt and rp only in ruby, a table's
 *    children caption (first only), thead, tbody and tfoot, theirs tr, a
 *    tr's td and th, with no text among them, a pre that begins with a line
 *    feed begun by two, and no element nested deeper than 32;
 *  - at most 200 pages, and reading the same bytes twice writes the same
 *    pages.
 */

#include "fuzz-book-chapter-check.h"

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	return run_target(data, size, axis_book_chapter_page_html);
}
