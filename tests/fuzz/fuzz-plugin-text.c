/*
 * fuzz-plugin-text.c - libFuzzer target for the texts that plugins bring
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The input is a text that is shown, a file name, and a source that is
 * compiled.  What is shown has nothing in it that changes a page or a
 * terminal; a name that is taken names one file of the folder and nothing
 * else; the packages a source names are words that no shell would read.
 */

#include <glib.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "plugin/axis-plugin-text.h"

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

#define FAIL(why) do { fprintf(stderr, "fuzz-plugin-text: %s\n", why); abort(); } while (0)

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	gchar *text = g_strndup((const gchar *)data, size);
	gchar *clean = axis_plugin_clean(text, 100, (size & 1) != 0);
	gchar *again = axis_plugin_clean(clean, 100, (size & 1) != 0);
	gchar **packages;
	const gchar *p;

	if (!g_utf8_validate(clean, -1, NULL) || g_utf8_strlen(clean, -1) > 100)
		FAIL("a text that is shown is not UTF-8, or too long");
	if (strcmp(clean, again) != 0)
		FAIL("cleaning is not idempotent");
	for (p = clean; *p != '\0'; p++) {
		if ((guchar)*p == 0x7f || ((guchar)*p < 0x20 && (*p != '\n' || (size & 1) == 0)))
			FAIL("a control character is shown");
	}
	if (axis_plugin_trust_name_valid(text) && (*text == '\0' || *text == '.' || *text == '-' ||
	    strpbrk(text, "/\\ \n\t\"'$`;&|<>*?") != NULL || strlen(text) > 100))
		FAIL("a name that is not one file's was taken");
	packages = axis_plugin_compile_packages((const gchar *)data, size, NULL);
	if (packages != NULL) {
		guint i;

		for (i = 0; packages[i] != NULL; i++) {
			if (*packages[i] == '-' || strspn(packages[i], "abcdefghijklmnopqrstuvwxyz0123456789-.") != strlen(packages[i]))
				FAIL("a package that could be an option was taken");
		}
		g_strfreev(packages);
	}
	g_free(again);
	g_free(clean);
	g_free(text);
	return 0;
}
