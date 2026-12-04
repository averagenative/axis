#!/bin/sh
# gate.sh - whether a gate of the checks on GitHub passed, from its jobs
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Usage: sh tests/gate.sh DECISION DOCUMENTS-ONLY [JOB=RESULT]...
#                         [--always JOB=RESULT...]
#
# The jobs named after the four gates (make check, make fuzz, make
# check-container, make check-examples) do no work of their own: each
# calls this with the results of the jobs that do it
# (.github/workflows/checks.yml).  DECISION is the result of the job that
# decides whether the change holds documents only, DOCUMENTS-ONLY what it
# decided ("true", or anything else), and each RESULT that of a job:
# success, failure, cancelled, skipped, or empty when it did not run.
#
# Prints one line for each job, and exits 0 when the gate passed:
#   - a JOB before --always passed, or was skipped because the change holds
#     documents only: DECISION is success and DOCUMENTS-ONLY is true;
#   - a JOB after --always (one that runs for every change) passed.
# Anything else fails the gate, exit 1: a job that failed or was
# cancelled, and a job skipped for any other reason, which GitHub would
# count as passed.  `make check-documents-only` runs this on made-up
# results.

set -u

usage() {
	echo "usage: $0 DECISION DOCUMENTS-ONLY [JOB=RESULT]... [--always JOB=RESULT...]" >&2
	exit 2
}

[ $# -ge 3 ] || usage
decision=$1
documents_only=$2
shift 2

always=no
jobs=0
status=0
for part in "$@"; do
	if [ "$part" = --always ]; then
		always=yes
		continue
	fi
	case $part in
		*=*) ;;
		*) usage ;;
	esac
	jobs=$((jobs + 1))
	job=${part%%=*}
	result=${part#*=}
	if [ "$result" = success ]; then
		echo "  passed   $job"
	elif [ "$result" = skipped ] && [ "$always" = no ] &&
		[ "$decision" = success ] && [ "$documents_only" = true ]; then
		echo "  skipped  $job: the change holds documents only"
	elif [ "$result" = skipped ]; then
		echo "  FAILED   $job: skipped, and not because the change holds documents only"
		status=1
	else
		echo "  FAILED   $job: ${result:-did not run}"
		status=1
	fi
done
[ "$jobs" -gt 0 ] || usage
exit $status
