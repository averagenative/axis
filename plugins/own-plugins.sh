#!/bin/sh
# own-plugins.sh - the SHA-256 of each of Axis's own plugins, as C
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Usage: own-plugins.sh PLUGIN.so... > axis-own-plugins.c
set -eu
printf '#include <glib.h>\n\nconst gchar *const axis_own_plugins_sha256[] = {\n'
for f in "$@"; do
	printf '\t"%s",\n' "$(sha256sum "$f" | cut -d' ' -f1)"
done
printf '\tNULL\n};\n'
