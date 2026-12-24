/*
 * axis-books-source-take.c - what Books takes of a direct source's result,
 * and the source's key blanked out of what it said
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "modules/books/axis-books-source-take.h"

#include "core/axis-http-blank.h"
#include "release/axis-release-book.h"

gboolean
axis_books_source_take_result(AxisDefSourceResult *result)
{
	if (result->format != NULL) {
		AxisBookFormat format = AXIS_BOOK_FORMAT_NONE;

		if (!axis_book_format_from_name(result->format, &format))
			return FALSE;
		g_free(result->format);
		result->format = g_strdup(axis_book_format_name(format));
	}
	if (result->language != NULL && axis_release_book_language(result->language) != NULL) {
		const gchar *code = axis_release_book_language(result->language);

		g_free(result->language);
		result->language = g_strdup(code);
	}
	return TRUE;
}

gchar *
axis_books_source_key_blanked(
	gchar       *text,
	const gchar *key
){
	return key != NULL ? axis_http_blank_secret(text, key, 0, TRUE) : text;
}
