/*
 * axis-books-read-page.h - a page of a book's chapter as htmx-glib nodes
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef AXIS_BOOKS_READ_PAGE_H
#define AXIS_BOOKS_READ_PAGE_H

#include <glib.h>
#include <htmx-glib.h>

#include "import/axis-book-chapter.h"

G_BEGIN_DECLS

/**
 * axis_books_read_page_content:
 *
 * Page @ctx->page of @chapter as the reader's views write it: an
 * #HtmxFragment holding the page's blocks, each element made with a tag
 * name of Axis's table and the attributes Axis wrote, each run of the
 * book's text a fragment with its text set.  Its HTML is that of
 * axis_book_chapter_page_html(), the order of attributes aside.
 *
 * Returns: (transfer full): the fragment
 */
HtmxNode *
axis_books_read_page_content(
	AxisBookChapter           *chapter,
	const AxisBookPageContext *ctx
);

G_END_DECLS

#endif /* AXIS_BOOKS_READ_PAGE_H */
