#!/bin/sh
# check-docs-modules.sh - every media module has a row in the guide's table
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Usage: sh tests/check-docs-modules.sh
#
# Each folder under src/modules/ is a media module. The modules table of
# docs/README.md names each one in its first column, as "Name (`folder`)".
# A module with no row fails the check, so that a change that adds a module
# cannot forget the guide (docs/AGENTS-contributing.md). It reads no prose
# and checks nothing else.

set -u

status=0
for dir in src/modules/*/; do
	name=$(basename "$dir")
	if ! grep -q "^| [^|]*(\`$name\`) |" docs/README.md; then
		echo "check-docs-modules: src/modules/$name has no row in the modules table of docs/README.md" >&2
		echo "  add \"| Name (\`$name\`) | ... |\" under \"## Modules\"" >&2
		status=1
	fi
done
exit $status
