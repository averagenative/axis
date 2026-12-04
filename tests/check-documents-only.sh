#!/bin/sh
# check-documents-only.sh - the two scripts that let a change of documents
# skip the heavy checks on GitHub, on made-up input
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Usage: sh tests/check-documents-only.sh   (`make check-documents-only`)
#
#   - tests/documents-only.sh on made-up lists of changed paths;
#   - that no file a test program reads counts as a document: every page
#     of docs/ named in tests/*.c, and every file such a page links to
#     (tests/test-plugin-docs.c follows the links of the pages it reads);
#   - tests/gate.sh on made-up results of jobs.
# Run from the top of the source tree; needs no build.

set -u

here=$(dirname "$0")
failures=0

fail() {
	echo "check-documents-only: $*" >&2
	failures=$((failures + 1))
}

# documents WANT PATH...: tests/documents-only.sh says WANT (yes or no) for
# a change of exactly these paths.
documents() {
	want=$1
	shift
	if printf '%s\n' "$@" | sh "$here/documents-only.sh" >/dev/null; then
		got=yes
	else
		got=no
	fi
	[ "$got" = "$want" ] || fail "documents only: '$*' gave $got, not $want"
}

documents yes docs/03-made-up-page.md
documents yes openspec/changes/made-up-change/proposal.md openspec/changes/made-up-change/specs/made-up/spec.md
documents yes README.md AGENTS.md deploy/README.md deploy/examples/made-up/README.md
documents yes docs/images/01-made-up.png docs/SCREENSHOTS.md
documents yes LICENSE COPYRIGHT
documents yes .github/MADE-UP.md
documents no ''
documents no Makefile
documents no docs/03-made-up-page.md src/core/axis-made-up.c
documents no .github/workflows/checks.yml
documents no tests/documents-only.sh
documents no tests/fixtures/made-up/README.md
documents no data/web/icons/README.md data/web/vendor/LICENSE-made-up
documents no src/made-up/README.md clients/made-up.md plugins/made-up.md examples/plugins/README.md
documents no deploy/examples/made-up/compose.yaml
documents no LICENSE.txt docs
documents no '"docs/made\303\251-up.md"'
documents no docs/28-write-a-plugin.md docs/README.md docs/PLUGIN-EVENTS.md docs/images/24-plugins.png
documents no openspec/../Makefile.md.c

# Every page of docs/ that a test program names (a string in tests/*.c
# that ends in .md, or a path in docs/), and every file those pages link to
# as tests/test-plugin-docs.c reads a link (a target with no ':' and no
# space), other than the links of docs/README.md, which no test follows.
read_by_tests=$(
	{
		grep -ohE '"[^"]*\.md"' tests/*.c | tr -d '"' | sed 's|.*/||'
		grep -ohE 'docs/[A-Za-z0-9._/-]+' tests/*.c | sed 's|^docs/||'
	} | sort -u |
	while read -r name; do
		[ -f "docs/$name" ] || continue
		echo "docs/$name"
		[ "$name" = README.md ] && continue
		case $name in *.md) ;; *) continue ;; esac
		grep -oE '\]\([^)#: ]+[)#]' "docs/$name" | sed -E 's/^\]\(//; s/[)#]$//' |
		while read -r target; do
			realpath -m --relative-to=. "docs/$target"
		done
	done | sort -u
)
[ -n "$read_by_tests" ] || fail "found no page of docs/ that a test program reads: is this run from the top of the tree?"
for path in $read_by_tests; do
	if [ ! -e "$path" ]; then
		fail "$path: a page that a test program reads links to it, and it is not there"
	elif printf '%s\n' "$path" | sh "$here/documents-only.sh" >/dev/null; then
		fail "$path: a test program reads it, so tests/documents-only.sh must not count it as a document"
	fi
done

# gate WANT DECISION DOCUMENTS-ONLY PART...: tests/gate.sh exits WANT.
gate() {
	want=$1
	shift
	sh "$here/gate.sh" "$@" >/dev/null 2>&1
	got=$?
	[ "$got" = "$want" ] || fail "gate: '$*' exited $got, not $want"
}

gate 0 success false work=success
gate 0 success true work=skipped
gate 0 success true one=skipped two=skipped --always documents=success
gate 0 failure '' work=success --always documents=success
gate 1 success false work=skipped
gate 1 failure '' work=skipped
gate 1 cancelled '' work=skipped
gate 1 skipped '' work=skipped
gate 1 success true work=failure
gate 1 success true work=cancelled
gate 1 success true work=
gate 1 success true work=skipped --always documents=skipped
gate 1 success true work=skipped --always documents=failure
gate 1 success false one=success two=failure --always documents=success
gate 2 success true
gate 2 success true --always
gate 2 success true work

if [ "$failures" -gt 0 ]; then
	echo "check-documents-only: $failures failed" >&2
	exit 1
fi
exit 0
