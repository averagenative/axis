/*
 * axis-book-helpers.c - the two helpers of the MOBI converter, as the daemon
 * runs them
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "import/axis-book-helpers.h"

#include <errno.h>
#include <signal.h>
#include <string.h>

#define MIB G_GUINT64_CONSTANT(1048576)
#define GIB G_GUINT64_CONSTANT(1073741824)

void
axis_book_helper_limits(
	AxisBookHelper        which,
	guint64               input_size,
	AxisBookHelperLimits *limits
){
	guint64 grown;

	memset(limits, 0, sizeof(*limits));
	if (which == AXIS_BOOK_HELPER_CONVERT) {
		limits->cpu_seconds = 60;
		limits->memory_limit = 512 * MIB;
		/* The smaller of 1 GiB and four times the input plus 16 MiB. */
		grown = input_size > GIB ? GIB : 4 * input_size + 16 * MIB;
	} else {
		limits->cpu_seconds = 120;
		limits->memory_limit = GIB;
		/* The smaller of 1 GiB and twice the raw file plus 16 MiB. */
		grown = input_size > GIB ? GIB : 2 * input_size + 16 * MIB;
	}
	limits->cpu_grace = 5;
	limits->timeout_ms = 3 * limits->cpu_seconds * 1000;
	limits->file_size_limit = MIN(grown, GIB);
}

void
axis_book_helper_run_init(
	AxisBookHelperRun *run,
	AxisBookHelper     which,
	const gchar       *folder,
	const gchar       *word,
	gint               in_fd,
	gint               out_fd,
	gint               words_fd,
	guint64            input_size
){
	AxisBookHelperLimits limits;
	AxisProbeRunSpec *spec = &run->spec;

	memset(run, 0, sizeof(*run));
	run->program = g_build_filename(folder, which == AXIS_BOOK_HELPER_CONVERT ?
	                                AXIS_BOOK_CONVERT_PROGRAM : AXIS_BOOK_NORMALISE_PROGRAM, NULL);
	run->argv[0] = run->program;
	run->argv[1] = word;
	run->argv[2] = NULL;
	run->read[0] = folder;
	run->read[1] = NULL;

	axis_book_helper_limits(which, input_size, &limits);
	spec->argv = run->argv;
	spec->fd = in_fd;
	spec->output_fd = out_fd >= 0 ? out_fd : 0;
	spec->timeout_ms = limits.timeout_ms;
	spec->cpu_seconds = limits.cpu_seconds;
	spec->cpu_grace = limits.cpu_grace;
	spec->oom_first = TRUE;
	spec->memory_limit = limits.memory_limit;
	spec->file_size_limit = limits.file_size_limit;
	spec->output_cap = AXIS_BOOK_HELPER_OUTPUT_CAP;
	spec->discard_output = word == NULL || strcmp(word, "--version") != 0;
	spec->error_cap = AXIS_BOOK_HELPER_ERROR_CAP;
	if (which == AXIS_BOOK_HELPER_NORMALISE && words_fd >= 0) {
		run->extra_fds[0] = words_fd;
		spec->extra_fds = run->extra_fds;
		spec->n_extra_fds = 1;
	}
	spec->sandbox.profile = AXIS_SANDBOX_PROBE;
	spec->sandbox.command = run->argv;
	spec->sandbox.read = run->read;
}

void
axis_book_helper_run_clear(AxisBookHelperRun *run)
{
	g_clear_pointer(&run->program, g_free);
}

gboolean
axis_book_helper_own_code(
	AxisBookHelper which,
	gint           code
){
	if (code == AXIS_BOOK_EXIT_DONE || code == AXIS_BOOK_EXIT_IO)
		return TRUE;
	if (which == AXIS_BOOK_HELPER_CONVERT)
		return code >= AXIS_BOOK_EXIT_LOCKED && code <= AXIS_BOOK_EXIT_TOO_LARGE;
	return code >= AXIS_BOOK_EXIT_NOT_EPUB && code <= AXIS_BOOK_EXIT_PAST_BOUND;
}

static void
book(
	AxisBookOutcome *outcome,
	const gchar     *reason,
	const gchar     *rule
){
	outcome->kind = AXIS_BOOK_OUTCOME_BOOK;
	outcome->reason = reason;
	outcome->rule = rule;
}

static void
wait_for(
	AxisBookOutcome *outcome,
	const gchar     *reason,
	gboolean         notice
){
	outcome->kind = AXIS_BOOK_OUTCOME_WAIT;
	outcome->reason = reason;
	outcome->converter_notice = notice;
}

static void
strike(
	AxisBookOutcome *outcome,
	const gchar     *reason,
	const gchar     *rule
){
	outcome->kind = AXIS_BOOK_OUTCOME_STRIKE;
	outcome->reason = reason;
	outcome->rule = rule;
}

/* An exit with a code: the helper's own verdict, an error of input or
 * output, or a code that is not the helper's (a loader's 127, a program of
 * another kind): a wait of the converter. */
static void
exited(
	AxisBookHelper   which,
	gint             code,
	AxisBookOutcome *outcome
){
	if (code == AXIS_BOOK_EXIT_DONE) {
		outcome->kind = AXIS_BOOK_OUTCOME_GO_ON;
		return;
	}
	if (code == AXIS_BOOK_EXIT_IO) {
		wait_for(outcome, "io_error", TRUE);
		outcome->by_volume = TRUE;
		return;
	}
	if (which == AXIS_BOOK_HELPER_CONVERT) {
		switch (code) {
		case AXIS_BOOK_EXIT_LOCKED:
			book(outcome, "locked", NULL);
			return;
		case AXIS_BOOK_EXIT_NOT_CONVERTIBLE:
			book(outcome, "not_convertible", NULL);
			return;
		case AXIS_BOOK_EXIT_UNREADABLE:
			book(outcome, "unreadable", NULL);
			return;
		case AXIS_BOOK_EXIT_TOO_LARGE:
			book(outcome, "too_large", NULL);
			return;
		default:
			break;
		}
	} else {
		switch (code) {
		case AXIS_BOOK_EXIT_NOT_EPUB:
			book(outcome, "not_epub", NULL);
			return;
		case AXIS_BOOK_EXIT_PART_REFUSED:
			book(outcome, "cannot_normalise", "part_refused");
			return;
		case AXIS_BOOK_EXIT_TEXT_CHANGED:
			book(outcome, "cannot_normalise", "text_changed");
			return;
		case AXIS_BOOK_EXIT_NOT_WHOLE:
			book(outcome, "cannot_normalise", "not_whole");
			return;
		case AXIS_BOOK_EXIT_PAST_BOUND:
			book(outcome, "cannot_normalise", "past_bound");
			return;
		default:
			break;
		}
	}
	wait_for(outcome, "converter_fault", TRUE);
}

/* A death by a signal that Axis did not send: a strike, by rule 3's
 * table. */
static void
signalled(
	gint             signal_number,
	AxisBookOutcome *outcome
){
	switch (signal_number) {
	case SIGSEGV:
	case SIGBUS:
	case SIGILL:
	case SIGFPE:
	case SIGABRT:
	case SIGTRAP:
	case SIGSYS:
		strike(outcome, "crashed", axis_probe_run_signal_name(signal_number));
		return;
	case SIGXCPU:
		strike(outcome, "too_slow", NULL);
		return;
	case SIGXFSZ:
		strike(outcome, "too_large", NULL);
		return;
	default:
		strike(outcome, "killed", axis_probe_run_signal_name(signal_number));
		return;
	}
}

void
axis_book_helper_outcome(
	AxisBookHelper            which,
	const AxisProbeRunResult *result,
	AxisBookOutcome          *outcome
){
	memset(outcome, 0, sizeof(*outcome));
	outcome->code = -1;
	switch (result->status) {
	case AXIS_PROBE_RUN_OK:
		outcome->code = 0;
		exited(which, 0, outcome);
		return;
	case AXIS_PROBE_RUN_EXITED:
		outcome->code = result->exit_status;
		exited(which, result->exit_status, outcome);
		return;
	case AXIS_PROBE_RUN_SIGNALLED:
		outcome->code = result->exit_status;
		signalled(result->exit_status, outcome);
		return;
	case AXIS_PROBE_RUN_TIMEOUT:
		/* Killed at its wall-clock limit: the clock's, read as the CPU
		 * limit's. */
		strike(outcome, "too_slow", NULL);
		return;
	case AXIS_PROBE_RUN_TOO_MUCH:
		strike(outcome, "crashed", "output");
		return;
	case AXIS_PROBE_RUN_CANCELLED:
		outcome->kind = AXIS_BOOK_OUTCOME_HAND_BACK;
		return;
	case AXIS_PROBE_RUN_SPAWN_FAILED:
		/* The sandbox's refusal has its own notice; a program missing or
		 * that cannot be run, the converter's. */
		wait_for(outcome, "not_started", !result->sandbox_refused);
		return;
	case AXIS_PROBE_RUN_UNKILLABLE:
		wait_for(outcome, "io_error", TRUE);
		return;
	default:
		/* A result the table does not name is a wait of the converter. */
		wait_for(outcome, "converter_fault", TRUE);
		return;
	}
}

const gchar *
axis_book_helper_wait_reason(
	gint     error,
	gboolean read_only,
	gboolean low_room
){
	if (read_only || error == EROFS)
		return "read_only";
	if (low_room || error == ENOSPC
#ifdef EDQUOT
	    || error == EDQUOT
#endif
	    )
		return "no_room";
	return "io_error";
}
