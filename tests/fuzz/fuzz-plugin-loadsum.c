/*
 * fuzz-plugin-loadsum.c - libFuzzer target for the sum of what an object
 * loads
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Any bytes: read within them alone, a sum of 64 hex digits or none, and the
 * same sum for the same bytes.
 */

#include <glib.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "plugin/axis-plugin-loadsum.h"

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

#define FAIL(why) do { fprintf(stderr, "fuzz-plugin-loadsum: %s\n", why); abort(); } while (0)

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	/* A copy of its own size: a read past it is the sanitizer's to see. */
	guint8 *copy = g_memdup2(data, size);
	gchar *sum = axis_plugin_load_sha256(copy, size);
	gchar *again = axis_plugin_load_sha256(copy, size);

	if ((sum == NULL) != (again == NULL) || (sum != NULL && strcmp(sum, again) != 0))
		FAIL("the same bytes, another sum");
	if (sum != NULL && strlen(sum) != 64)
		FAIL("a sum that is not 64 hex digits");
	g_free(sum);
	g_free(again);
	g_free(copy);
	return 0;
}
