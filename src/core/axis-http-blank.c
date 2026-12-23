/*
 * axis-http-blank.c - a secret blanked out of a text, whole or in part
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "core/axis-http-blank.h"

#include <string.h>

static gboolean
same_byte(
	gchar     a,
	gchar     b,
	gboolean  any_case
){
	return any_case ? g_ascii_tolower(a) == g_ascii_tolower(b) : a == b;
}

gchar *
axis_http_blank_secret(
	gchar       *text,
	const gchar *secret,
	gsize        min_part,
	gboolean     any_case
){
	gsize n;
	gsize m;
	gsize least;
	g_autofree guint *run = NULL;
	g_autofree guint *reach = NULL;
	GString *out;
	gsize i;
	gsize j;
	gsize until = 0;
	gboolean blanking = FALSE;

	if (text == NULL || secret == NULL || (m = strlen(secret)) < AXIS_HTTP_MIN_SECRET_BYTES)
		return text;
	n = strlen(text);
	least = min_part > 0 && min_part < m ? MAX(min_part, AXIS_HTTP_MIN_SECRET_BYTES) : m;
	if (n < least)
		return text;
	/* run[j]: how long the part of @secret that ends at its byte j and at
	 * the text's byte i is; reach[i]: where the longest such part of at
	 * least @least bytes that ends at or after i begins, as a mark. */
	run = g_new0(guint, m + 1);
	reach = g_new0(guint, n + 1);
	for (i = 0; i < n; i++) {
		guint longest = 0;

		for (j = m; j > 0; j--) {
			run[j] = same_byte(text[i], secret[j - 1], any_case) ? run[j - 1] + 1 : 0;
			longest = MAX(longest, run[j]);
		}
		if (longest >= least)
			reach[i + 1 - longest] = MAX(reach[i + 1 - longest], (guint)(i + 1));
	}
	out = g_string_sized_new(n);
	for (i = 0; i < n; i++) {
		if (reach[i] > until)
			until = reach[i];
		if (i < until) {
			if (!blanking)
				g_string_append(out, "***");
			blanking = TRUE;
			continue;
		}
		blanking = FALSE;
		g_string_append_c(out, text[i]);
	}
	if (out->len == n && memcmp(out->str, text, n) == 0) {
		g_string_free(out, TRUE);
		return text;
	}
	memset(text, 0, n);
	g_free(text);
	/* (A part of a secret that is not ASCII may begin inside a character.) */
	if (!g_utf8_validate(out->str, (gssize)out->len, NULL)) {
		gchar *valid = g_utf8_make_valid(out->str, (gssize)out->len);

		g_string_free(out, TRUE);
		return valid;
	}
	return g_string_free(out, FALSE);
}

gboolean
axis_http_holds_secret(
	const gchar *text,
	const gchar *secret,
	gboolean     any_case
){
	gsize m;
	const gchar *p;

	if (text == NULL || secret == NULL || (m = strlen(secret)) < AXIS_HTTP_MIN_SECRET_BYTES)
		return FALSE;
	for (p = text; *p != '\0'; p++) {
		gsize k;

		for (k = 0; k < m && p[k] != '\0' && same_byte(p[k], secret[k], any_case); k++)
			;
		if (k == m)
			return TRUE;
	}
	return FALSE;
}
