/*
 * axis-book-shown-whole.h - whether the reader would show an EPUB that Axis
 * made whole: the check of a converted copy
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * add-books-module, design.md section 6e, "Shown whole".  The normaliser
 * (import/axis-book-normalise.c) checks its own output with it before it
 * ends, and the daemon checks the finished file with it again (stage
 * check).  It uses only code that already reads hostile EPUB files in the
 * daemon, unchanged: the EPUB reader and the rebuild of section 6d with
 * their usual bounds, and the image header reader; never the mending mode
 * or a widened bound.  So it may be linked into the daemon.
 *
 * The EPUB passes when:
 *
 *  - its first entry is "mimetype", stored, and the EPUB reader opens it and
 *    reads its structure;
 *  - every item of its spine is XHTML, and each, rebuilt by the rebuild of
 *    section 6d, is not refused, not cut short, and has no block cut;
 *  - the ids written in each part are bk-1, bk-2 and on, in the order of the
 *    elements, at most AXIS_BOOK_CHAPTER_MAX_IDS, and each is kept by the
 *    rebuild as written, on a page;
 *  - the text of each rebuilt part, notes included, is the text of the part
 *    outside head, both without U+0020, U+0009, U+000A and U+000D;
 *  - every image that a part names is an entry that the image header reader
 *    passes, read whole;
 *  - its navigation document, when it has one, is read as contents.
 *
 * GLib only, no file of its own opened: in the fuzz library.
 */

#ifndef AXIS_BOOK_SHOWN_WHOLE_H
#define AXIS_BOOK_SHOWN_WHOLE_H

#include <glib.h>

#include "import/axis-book-epub.h"

G_BEGIN_DECLS

/**
 * axis_book_shown_whole:
 * @src: the EPUB; a read that fails fails the check (the daemon tells an
 *   error of input apart by its own source)
 * @problem: (out): why not, a fixed sentence fragment
 *
 * Returns: whether the reader would show it whole
 */
gboolean
axis_book_shown_whole(
	const AxisBookSource  *src,
	const gchar          **problem
);

/* Appends @text to @out without U+0020, U+0009, U+000A and U+000D: the
 * text checks' form of a text. */
void
axis_book_shown_whole_strip(
	GString     *out,
	const gchar *text,
	gsize        length
);

G_END_DECLS

#endif /* AXIS_BOOK_SHOWN_WHOLE_H */
