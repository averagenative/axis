/*
 * axis-accept-language.c - the languages a browser asks for
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "core/axis-accept-language.h"

#include <string.h>

typedef struct
{
	gchar  code[4];
	guint  weight;	/* thousandths: 0 to 1000 */
	guint  order;
} Entry;

gboolean
axis_accept_language_code_valid(const gchar *code)
{
	gsize n;
	gsize i;

	if (code == NULL)
		return FALSE;
	n = strlen(code);
	if (n < 2 || n > 3)
		return FALSE;
	for (i = 0; i < n; i++) {
		if (!g_ascii_islower(code[i]))
			return FALSE;
	}
	return TRUE;
}

gboolean
axis_accept_language_codes_valid(const gchar *const *codes)
{
	guint n;
	guint i;
	guint j;

	if (codes == NULL)
		return FALSE;
	n = g_strv_length((gchar **)codes);
	if (n < 1 || n > AXIS_ACCEPT_LANGUAGE_MAX)
		return FALSE;
	for (i = 0; i < n; i++) {
		if (!axis_accept_language_code_valid(codes[i]))
			return FALSE;
		for (j = 0; j < i; j++) {
			if (strcmp(codes[i], codes[j]) == 0)
				return FALSE;
		}
	}
	return TRUE;
}

/* A weight "0", "0.5", "1", "1.000": 0 to 1000 thousandths, or -1. */
static gint
weight_of(const gchar *text)
{
	gint whole;
	gint thousandths = 0;
	guint digits = 0;
	gint scale = 100;

	if (text[0] != '0' && text[0] != '1')
		return -1;
	whole = text[0] - '0';
	text++;
	if (*text == '\0')
		return whole * 1000;
	if (*text != '.')
		return -1;
	text++;
	for (; *text != '\0'; text++) {
		if (!g_ascii_isdigit(*text) || ++digits > 3)
			return -1;
		thousandths += (*text - '0') * scale;
		scale /= 10;
	}
	if (whole == 1 && thousandths != 0)
		return -1;
	return whole * 1000 + thousandths;
}

/* One entry, "tag" or "tag;q=weight", without its surrounding blanks.
 * %FALSE: pass it over. */
static gboolean
read_entry(
	const gchar *text,
	Entry       *entry
){
	const gchar *semi = strchr(text, ';');
	gsize tag_len = semi != NULL ? (gsize)(semi - text) : strlen(text);
	gsize primary = 0;
	gint weight = 1000;
	gsize i;
	gboolean dash_seen = FALSE;
	gsize run = 0;

	while (tag_len > 0 && (text[tag_len - 1] == ' ' || text[tag_len - 1] == '\t'))
		tag_len--;
	/* The tag: letters and digits in groups of one to eight, between '-'. */
	if (tag_len == 0 || (tag_len == 1 && text[0] == '*'))
		return FALSE;
	for (i = 0; i < tag_len; i++) {
		if (text[i] == '-') {
			if (run == 0)
				return FALSE;
			if (!dash_seen)
				primary = run;
			dash_seen = TRUE;
			run = 0;
		} else if (g_ascii_isalnum(text[i])) {
			if (++run > 8)
				return FALSE;
		} else {
			return FALSE;
		}
	}
	if (run == 0)
		return FALSE;
	if (!dash_seen)
		primary = run;
	if (primary < 2 || primary > 3)
		return FALSE;
	for (i = 0; i < primary; i++) {
		if (!g_ascii_isalpha(text[i]))
			return FALSE;
		entry->code[i] = g_ascii_tolower(text[i]);
	}
	entry->code[primary] = '\0';

	if (semi != NULL) {
		const gchar *param = semi + 1;

		while (*param == ' ' || *param == '\t')
			param++;
		if ((param[0] != 'q' && param[0] != 'Q') || param[1] != '=')
			return FALSE;
		weight = weight_of(param + 2);
		if (weight < 0)
			return FALSE;
	}
	if (weight == 0)
		return FALSE;
	entry->weight = (guint)weight;
	if (strcmp(entry->code, "nb") == 0 || strcmp(entry->code, "nn") == 0)
		memcpy(entry->code, "no", 3);
	return TRUE;
}

static gint
entry_compare(
	gconstpointer a,
	gconstpointer b
){
	const Entry *x = a;
	const Entry *y = b;

	if (x->weight != y->weight)
		return x->weight > y->weight ? -1 : 1;
	return x->order < y->order ? -1 : x->order > y->order ? 1 : 0;
}

gchar **
axis_accept_language_parse(const gchar *header)
{
	g_autoptr(GArray) entries = NULL;
	g_autoptr(GPtrArray) out = NULL;
	gsize length;
	gsize i;
	gsize start = 0;
	guint seen = 0;

	if (header == NULL)
		return NULL;
	length = strnlen(header, AXIS_ACCEPT_LANGUAGE_MAX_BYTES + 1);
	if (length == 0 || length > AXIS_ACCEPT_LANGUAGE_MAX_BYTES)
		return NULL;
	for (i = 0; i < length; i++) {
		guchar c = (guchar)header[i];

		if ((c < 0x20 && c != '\t') || c >= 0x7f)
			return NULL;
	}
	entries = g_array_new(FALSE, TRUE, sizeof(Entry));
	for (i = 0; i <= length && seen < AXIS_ACCEPT_LANGUAGE_MAX_ENTRIES; i++) {
		if (i < length && header[i] != ',')
			continue;
		{
			g_autofree gchar *piece = g_strndup(header + start, i - start);
			Entry entry;

			memset(&entry, 0, sizeof(entry));
			entry.order = seen++;
			if (read_entry(g_strstrip(piece), &entry))
				g_array_append_val(entries, entry);
		}
		start = i + 1;
	}
	g_array_sort(entries, entry_compare);
	out = g_ptr_array_new_with_free_func(g_free);
	for (i = 0; i < entries->len && out->len < AXIS_ACCEPT_LANGUAGE_MAX; i++) {
		const Entry *entry = &g_array_index(entries, Entry, i);
		guint j;
		gboolean again = FALSE;

		for (j = 0; j < out->len; j++) {
			if (strcmp(g_ptr_array_index(out, j), entry->code) == 0)
				again = TRUE;
		}
		if (!again)
			g_ptr_array_add(out, g_strdup(entry->code));
	}
	if (out->len == 0)
		return NULL;
	g_ptr_array_add(out, NULL);
	return (gchar **)g_ptr_array_free(g_steal_pointer(&out), FALSE);
}
