/*
 * fuzz-book-contents.c - libFuzzer target for the reader of a book's table
 * of contents (axis_book_contents_read() in import/axis-book-chapter.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The input is read twice, as an EPUB 3 navigation document
 * ("OEBPS/nav.xhtml") and as an EPUB 2 NCX ("OEBPS/toc.ncx").  Whatever it
 * is, the reader returns without crashing or taking long, and what it reads
 * holds together:
 *
 *  - at most 2,000 entries, each at a level from 1 to 6, each with a label
 *    of valid UTF-8 of 1 to 300 characters with no white space at either
 *    end and no run of two spaces;
 *  - a target, when there is one, is an entry's name that stays inside the
 *    archive (no empty segment, no "." or "..", not absolute, at most 1,024
 *    bytes, valid UTF-8), and a fragment of valid UTF-8;
 *  - a refusal says why; reading the same bytes twice reads the same.
 */

#include <glib.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "import/axis-book-chapter.h"

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

#define BOUND_US (5 * G_USEC_PER_SEC)

#define FAIL(why) do { fprintf(stderr, "fuzz-book-contents: %s\n", why); abort(); } while (0)

static void
check_name(const gchar *name)
{
	g_auto(GStrv) parts = NULL;
	guint i;

	if (name == NULL)
		return;
	if (name[0] == '\0' || name[0] == '/' || strlen(name) > AXIS_BOOK_EPUB_MAX_PATH || !g_utf8_validate(name, -1, NULL))
		FAIL("a target that is empty, absolute, too long or not UTF-8");
	parts = g_strsplit(name, "/", -1);
	for (i = 0; parts[i] != NULL; i++) {
		if (parts[i][0] == '\0' || strcmp(parts[i], ".") == 0 || strcmp(parts[i], "..") == 0)
			FAIL("a target with an empty segment, \".\" or \"..\"");
	}
}

static GPtrArray *
read_form(
	AxisBookContentsForm  form,
	const uint8_t        *data,
	size_t                size
){
	GPtrArray *entries = NULL;
	const gchar *problem = NULL;
	guint i;

	if (!axis_book_contents_read(form, (const gchar *)data, size, form == AXIS_BOOK_CONTENTS_NAV ? "OEBPS/nav.xhtml" :
	        "OEBPS/toc.ncx", &entries, &problem)) {
		if (problem == NULL || entries != NULL)
			FAIL("a refusal without a reason, or with entries");
		return NULL;
	}
	if (entries == NULL || entries->len > AXIS_BOOK_CONTENTS_MAX_ENTRIES)
		FAIL("no list, or too many entries");
	for (i = 0; i < entries->len; i++) {
		AxisBookContentsEntry *e = g_ptr_array_index(entries, i);
		glong n;

		if (e->level < 1 || e->level > AXIS_BOOK_CONTENTS_MAX_LEVELS)
			FAIL("an entry's level out of its bounds");
		if (e->label == NULL || !g_utf8_validate(e->label, -1, NULL))
			FAIL("a label that is not UTF-8");
		n = g_utf8_strlen(e->label, -1);
		if (n < 1 || n > AXIS_BOOK_CONTENTS_MAX_LABEL)
			FAIL("a label empty or too long");
		if (g_ascii_isspace(e->label[0]) || g_ascii_isspace(e->label[strlen(e->label) - 1]) ||
		    strstr(e->label, "  ") != NULL)
			FAIL("a label with stray white space");
		check_name(e->name);
		if (e->fragment != NULL && !g_utf8_validate(e->fragment, -1, NULL))
			FAIL("a fragment that is not UTF-8");
	}
	return entries;
}

static void
same(
	GPtrArray *a,
	GPtrArray *b
){
	guint i;

	if ((a == NULL) != (b == NULL) || (a != NULL && a->len != b->len))
		FAIL("two readings differ");
	for (i = 0; a != NULL && i < a->len; i++) {
		AxisBookContentsEntry *x = g_ptr_array_index(a, i);
		AxisBookContentsEntry *y = g_ptr_array_index(b, i);

		if (x->level != y->level || strcmp(x->label, y->label) != 0 || g_strcmp0(x->name, y->name) != 0 ||
		    g_strcmp0(x->fragment, y->fragment) != 0)
			FAIL("two readings differ");
	}
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	gint64 start = g_get_monotonic_time();
	AxisBookContentsForm forms[] = { AXIS_BOOK_CONTENTS_NAV, AXIS_BOOK_CONTENTS_NCX };
	guint f;

	if (size > AXIS_BOOK_CHAPTER_MAX_BYTES)
		return 0;
	for (f = 0; f < G_N_ELEMENTS(forms); f++) {
		GPtrArray *one = read_form(forms[f], data, size);
		GPtrArray *two = read_form(forms[f], data, size);

		same(one, two);
		if (one != NULL)
			g_ptr_array_unref(one);
		if (two != NULL)
			g_ptr_array_unref(two);
	}
	if (g_get_monotonic_time() - start > BOUND_US)
		FAIL("contents that took too long");
	return 0;
}
