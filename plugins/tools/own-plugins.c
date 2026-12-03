/*
 * own-plugins.c - the sums of what the loader loads of each of Axis's own
 * plugins, as C, for axisd (axis_own_plugins_sha256)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Usage: own-plugins PLUGIN.so... > axis-own-plugins.c
 *
 * Built and run on the build machine.  The sum is of the loaded segments
 * (axis-plugin-loadsum.c), so that a package that strips the objects keeps
 * their approval.
 */

#include "plugin/axis-plugin-loadsum.h"

#include <stdio.h>

int
main(
	int    argc,
	char **argv
){
	int i;

	printf("#include <glib.h>\n\nconst gchar *const axis_own_plugins_sha256[] = {\n");
	for (i = 1; i < argc; i++) {
		g_autofree gchar *bytes = NULL;
		g_autofree gchar *sum = NULL;
		gsize length = 0;
		g_autoptr(GError) error = NULL;

		if (!g_file_get_contents(argv[i], &bytes, &length, &error)) {
			fprintf(stderr, "own-plugins: %s\n", error->message);
			return 1;
		}
		sum = axis_plugin_load_sha256((const guint8 *)bytes, length);
		if (sum == NULL) {
			fprintf(stderr, "own-plugins: %s is not an object this machine loads\n", argv[i]);
			return 1;
		}
		printf("\t\"%s\",\n", sum);
	}
	printf("\tNULL\n};\n");
	return 0;
}
