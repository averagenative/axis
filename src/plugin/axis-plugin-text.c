/*
 * axis-plugin-text.c - texts that come from outside, read
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "plugin/axis-plugin-text.h"

#include <string.h>

#include <gio/gio.h>

/* What a plugin that is compiled here may use. */
static const gchar *const allowed[] = {
	"glib-2.0", "gobject-2.0", "gio-2.0", "gmodule-2.0", "json-glib-1.0", "libsoup-3.0", NULL
};

gchar *
axis_plugin_clean(
	const gchar *text,
	gsize        max,
	gboolean     lines
){
	g_autofree gchar *valid = NULL;
	g_autoptr(GString) out = NULL;
	const gchar *p;
	gsize n = 0;

	if (text == NULL)
		return g_strdup("");
	valid = g_utf8_make_valid(text, -1);
	out = g_string_new(NULL);
	for (p = valid; *p != '\0' && n < max; p = g_utf8_next_char(p), n++) {
		gunichar c = g_utf8_get_char(p);

		if (c == '\n' && lines)
			g_string_append_c(out, '\n');
		else if (c == '\t' || c == '\n')
			g_string_append_c(out, ' ');
		else if (c >= 0x20 && c != 0x7f && !(c >= 0x80 && c < 0xa0) && !(c >= 0x202a && c <= 0x202e) &&
		         !(c >= 0x2066 && c <= 0x2069))
			g_string_append_unichar(out, c);
	}
	return g_string_free(g_steal_pointer(&out), FALSE);
}

gboolean
axis_plugin_trust_name_valid(const gchar *name)
{
	gsize i;

	if (!g_ascii_isalnum(name[0]))
		return FALSE;
	for (i = 0; name[i] != '\0'; i++) {
		if (!g_ascii_isalnum(name[i]) && strchr("-_.", name[i]) == NULL)
			return FALSE;
	}
	return i <= 100;
}

gchar **
axis_plugin_compile_packages(
	const gchar  *source,
	gsize         length,
	GError      **error
){
	static const gchar key[] = "AXIS_PLUGIN_PKGS:";
	g_autoptr(GPtrArray) names = g_ptr_array_new_with_free_func(g_free);
	const gchar *at = g_strstr_len(source, (gssize)length, key);

	g_ptr_array_add(names, g_strdup("glib-2.0"));
	g_ptr_array_add(names, g_strdup("gmodule-2.0"));
	if (at != NULL) {
		const gchar *p = at + strlen(key);
		const gchar *end = source + length;

		while (p < end && *p != '\n' && *p != '*') {
			const gchar *start;
			g_autofree gchar *name = NULL;

			while (p < end && (*p == ' ' || *p == '\t' || *p == '\r'))
				p++;
			start = p;
			while (p < end && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' && *p != '*')
				p++;
			if (p == start)
				continue;
			name = g_strndup(start, (gsize)(p - start));
			if (!g_strv_contains(allowed, name)) {
				g_autofree gchar *shown = g_strescape(name, NULL);

				g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
					"AXIS_PLUGIN_PKGS names \"%.60s\", which a plugin cannot use.", shown);
				return NULL;
			}
			if (!g_ptr_array_find_with_equal_func(names, name, g_str_equal, NULL))
				g_ptr_array_add(names, g_steal_pointer(&name));
		}
	}
	g_ptr_array_add(names, NULL);
	return (gchar **)g_ptr_array_steal(names, NULL);
}
