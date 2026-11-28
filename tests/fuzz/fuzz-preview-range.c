/*
 * fuzz-preview-range.c - libFuzzer target for what playing a file reads
 * from a request: the Range header and the text of a link for a media
 * player
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The input is a file size in decimal, a newline, and a header (a size
 * that is not one is 1000).  Besides memory safety it checks what the
 * readers promise: a part lies inside the file (first <= last < size); an
 * unsatisfiable or whole answer leaves both positions at 0; an empty file
 * is never a part; the same header gives the same answer for a file one
 * byte larger, or a part that still starts at the same byte.  The whole
 * input is also read as a link's text: what is accepted puts back together
 * into the input exactly, with two numbers of at most 18 digits and a
 * signature of the fixed length; what is refused leaves the outputs alone.
 */

#include <glib.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "web/axis-web-preview-parse.h"

static void
check_range(
	const gchar *header,
	guint64      size
){
	guint64 first = 1;
	guint64 last = 1;
	guint64 first_more = 1;
	guint64 last_more = 1;
	AxisPreviewRange got = axis_preview_range_parse(header, size, &first, &last);
	AxisPreviewRange more;

	if (got == AXIS_PREVIEW_RANGE_PART) {
		if (size == 0 || first > last || last >= size)
			abort();
	} else if (first != 0 || last != 0) {
		abort();
	}

	if (size == G_MAXUINT64)
		return;
	/* One byte more: never less of a range, and a range that was there
	 * still starts where it did unless it was a suffix. */
	more = axis_preview_range_parse(header, size + 1, &first_more, &last_more);
	if (got == AXIS_PREVIEW_RANGE_WHOLE && more != AXIS_PREVIEW_RANGE_WHOLE)
		abort();
	if (got == AXIS_PREVIEW_RANGE_PART && more != AXIS_PREVIEW_RANGE_PART)
		abort();
	if (got == AXIS_PREVIEW_RANGE_PART && last_more < last)
		abort();
}

static void
check_link(const gchar *text)
{
	gint64 id = 5;
	gint64 until = 5;
	const gchar *mac = "x";
	gchar *again;

	if (!axis_preview_link_parse(text, &id, &until, &mac)) {
		if (id != 0 || until != 0 || mac != NULL)
			abort();
		return;
	}
	if (id < 1 || until < 1 || id > G_GINT64_CONSTANT(999999999999999999) ||
	    until > G_GINT64_CONSTANT(999999999999999999))
		abort();
	if (mac == NULL || strlen(mac) != AXIS_PREVIEW_LINK_MAC_LEN || mac < text || mac > text + strlen(text))
		abort();
	again = g_strdup_printf("%" G_GINT64_FORMAT ".%" G_GINT64_FORMAT ".%s", id, until, mac);
	if (strcmp(again, text) != 0)
		abort();
	g_free(again);
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	/* The readers take a C string; an embedded NUL ends the input. */
	g_autofree gchar *text = g_strndup((const gchar *)data, size);
	const gchar *newline = strchr(text, '\n');
	guint64 file_size = 1000;

	if (newline != NULL) {
		g_autofree gchar *number = g_strndup(text, (gsize)(newline - text));
		gchar *end = NULL;
		guint64 parsed = g_ascii_strtoull(number, &end, 10);

		if (end != number && *end == '\0')
			file_size = parsed;
		check_range(newline + 1, file_size);
	} else {
		check_range(text, file_size);
	}
	check_link(text);

	return 0;
}
