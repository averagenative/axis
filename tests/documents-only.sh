#!/bin/sh
# documents-only.sh - whether a change holds documents only
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Usage: git diff --no-renames --name-only BASE HEAD | sh tests/documents-only.sh
#
# Reads the paths a change touches, one per line, and exits 0 when every
# one is a document as listed below.  Otherwise it prints the paths that
# are not, and exits 1.  An empty list is not documents only.  Give git
# --no-renames: a file moved shows its new path alone without it, and a
# program moved into docs/ would look like a document.  A path that git
# quotes (one with a byte outside ASCII) is never a document.
#
# The checks on GitHub (.github/workflows/checks.yml) skip the test
# programs, the fuzz targets, the image and the examples for a change of
# documents only, and run the checks of the documents (`make
# check-documents`) alone.  So the list is an allow list, and narrow: a
# path that is not on it gets every check.  `make check-documents-only`
# (tests/check-documents-only.sh) runs this on made-up lists of paths, and
# checks that no page a test program reads is on it.
#
# A document here is:
#   - anything under openspec/: nothing reads it but `make check-made-up`,
#     which every change gets;
#   - anything under docs/, but the pages that test programs read and the
#     files those pages link to (listed below): tests/test-plugin-docs.c
#     compiles the samples of the plugin pages and follows every link of
#     those pages to the page or the image it names, and
#     tests/test-plugin-events.c reads the list of events, and
#     tests/test-web-music.c holds the page on Soulseek to the words of the
#     pages that it is about.  The rest of
#     docs/ is read by `make check-made-up`, and one page by `make
#     check-portal-review`, which every change gets;
#   - a file named *.md anywhere else, but under the trees below: the
#     README files of deploy/ are read by `make check-portal-review` alone.
#     `make check-examples` carries the commands of those README files as
#     copies of its own and never opens one, and no part of the image is
#     built from one;
#   - LICENSE and COPYRIGHT at the top: no build, test or check reads them
#     but `make check-made-up`.
# Never a document, whatever its name, the trees the build and the tests
# read: data/ (the web interface's files and the migrations; a test asks
# that the README of data/web/icons is not served), tests/ (a fixture
# folder's files are read whole), src/, clients/, plugins/, examples/ and
# deps/.  Nor is a path with . or .. in it, which git never prints.

set -u

# document PATH: whether PATH is a document, by the list above.
document() {
	case $1 in
		/*|./*|../*|*/./*|*/../*|*/.|*/..)
			return 1 ;;
		docs/README.md|docs/19-see-what-needs-your-attention.md|docs/22-send-axis-traffic-through-a-vpn.md|\
		docs/24-use-plugins.md|docs/25-run-scripts-on-events.md|\
		docs/26-get-notices-outside-axis.md|\
		docs/27-filter-delay-and-protect.md|docs/28-write-a-plugin.md|\
		docs/31-read-or-download-a-book.md|\
		docs/32-run-your-own-matrix-server.md|\
		docs/39-find-and-download-music.md|\
		docs/44-put-music-into-an-import-folder.md|\
		docs/45-get-music-from-soulseek.md|\
		docs/PLUGIN-API.md|docs/PLUGIN-EVENTS.md|docs/PLUGIN-INTERNALS.md|\
		docs/images/24-plugin.png|docs/images/24-plugins.png|\
		docs/images/25-script-ran.png)
			return 1 ;;
		openspec/*|docs/*)
			return 0 ;;
		data/*|tests/*|src/*|clients/*|plugins/*|examples/*|deps/*)
			return 1 ;;
		*.md|LICENSE|COPYRIGHT)
			return 0 ;;
	esac
	return 1
}

[ $# -eq 0 ] || { echo "usage: git diff --no-renames --name-only BASE HEAD | $0" >&2; exit 2; }

paths=0
status=0
while IFS= read -r path; do
	[ -n "$path" ] || continue
	paths=$((paths + 1))
	if ! document "$path"; then
		echo "$path"
		status=1
	fi
done
if [ "$paths" -eq 0 ]; then
	echo "(no path: an empty change gets every check)"
	exit 1
fi
exit $status
