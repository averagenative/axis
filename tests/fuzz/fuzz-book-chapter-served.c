/*
 * fuzz-book-chapter-served.c - libFuzzer target for the writer whose output
 * the reader serves (modules/books/axis-books-read-page.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The input is a chapter's bytes, as for fuzz-book-chapter.c, whose checker
 * it shares (fuzz-book-chapter-check.h): each page is written as the reader
 * serves it, htmx-glib nodes rendered by htmx_element_render(), not by the
 * string writer that tests and fuzz-book-chapter.c use, and is checked by
 * the same checker: no element outside the table, no attribute outside the
 * list or its range, every address one that Axis makes, the content model,
 * and the same pages when the same bytes are read twice.
 */

#include "fuzz-book-chapter-check.h"
#include "modules/books/axis-books-read-page.h"

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static gchar *
served(
	AxisBookChapter           *chapter,
	const AxisBookPageContext *page
){
	g_autoptr(HtmxNode) node = axis_books_read_page_content(chapter, page);

	return htmx_element_render(HTMX_ELEMENT(node));
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	return run_target(data, size, served);
}
