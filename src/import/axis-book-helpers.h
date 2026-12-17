/*
 * axis-book-helpers.h - the two helpers of the MOBI converter, as the daemon
 * runs them: their exit codes, the specification of each run, and what
 * each result of a run means
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * add-books-module, design.md section 6e: "The two helpers", "How they are
 * run" and "The outcome of a run".  The helpers themselves are
 * clients/book-convert (axis-book-convert, which links libmobi) and
 * clients/book-normalise (axis-book-normalise); both include this header
 * for their exit codes.  Nothing here touches the database: the job that
 * records an outcome on its conversion (task 13.8) is built after this.
 */

#ifndef AXIS_BOOK_HELPERS_H
#define AXIS_BOOK_HELPERS_H

#include <glib.h>

#include "probe/axis-probe-run.h"

G_BEGIN_DECLS

/* The exit codes of both helpers.  0 is done; 14 is an error of input or
 * output (any errno); the others are the helper's verdict on the book. */
#define AXIS_BOOK_EXIT_DONE            0
#define AXIS_BOOK_EXIT_LOCKED          10	/* converter: locked by DRM */
#define AXIS_BOOK_EXIT_NOT_CONVERTIBLE 11	/* converter: KFX, a print replica */
#define AXIS_BOOK_EXIT_UNREADABLE      12	/* converter: libmobi refused the bytes */
#define AXIS_BOOK_EXIT_TOO_LARGE       13	/* converter: past its own bounds */
#define AXIS_BOOK_EXIT_IO              14	/* either: input or output */
#define AXIS_BOOK_EXIT_NOT_EPUB        20	/* normaliser: not_epub */
#define AXIS_BOOK_EXIT_PART_REFUSED    21	/* normaliser: cannot_normalise (part_refused) */
#define AXIS_BOOK_EXIT_TEXT_CHANGED    22	/* normaliser: cannot_normalise (text_changed) */
#define AXIS_BOOK_EXIT_NOT_WHOLE       23	/* normaliser: cannot_normalise (not_whole) */
#define AXIS_BOOK_EXIT_PAST_BOUND      24	/* normaliser: cannot_normalise (past_bound) */

#define AXIS_BOOK_CONVERT_PROGRAM   "axis-book-convert"
#define AXIS_BOOK_NORMALISE_PROGRAM "axis-book-normalise"
#define AXIS_BOOK_LIBMOBI_LIBRARY   "libmobi.so.0"

/* The most of standard output and of standard error a run keeps (output
 * is counted and dropped: a helper writes there only for --version). */
#define AXIS_BOOK_HELPER_OUTPUT_CAP 4096
#define AXIS_BOOK_HELPER_ERROR_CAP  4096
/* The package document's words, written into the normaliser's descriptor
 * 5 before it starts. */
#define AXIS_BOOK_HELPER_WORDS_MAX  (16 * 1024)

typedef enum
{
	AXIS_BOOK_HELPER_CONVERT,
	AXIS_BOOK_HELPER_NORMALISE
} AxisBookHelper;

/* The limits of one helper's run (the table "How they are run"). */
typedef struct
{
	guint   cpu_seconds;	/* RLIMIT_CPU's soft value: SIGXCPU */
	guint   cpu_grace;	/* hard = soft + this: SIGKILL */
	guint   timeout_ms;	/* the wall clock: three times the CPU limit */
	guint64 memory_limit;	/* RLIMIT_AS */
	guint64 file_size_limit;	/* RLIMIT_FSIZE */
} AxisBookHelperLimits;

/* The limits for an input of @input_size bytes (the book's file for the
 * converter, the raw file for the normaliser). */
void
axis_book_helper_limits(
	AxisBookHelper        which,
	guint64               input_size,
	AxisBookHelperLimits *limits
);

/**
 * AxisBookHelperRun:
 *
 * One run's specification, ready for axis_probe_run(): the helper found in
 * @folder (the setting books.converter_dir, never PATH), with the probe
 * profile and @folder in its read list (the loader reads libmobi.so.0
 * there), its own process group, the lowest priority, the minimal
 * environment, the CPU limit's grace and the out-of-memory killer's first
 * choice; descriptor 3 for reading, 4 for writing, and for the normaliser
 * 5, the package's words.
 */
typedef struct
{
	AxisProbeRunSpec  spec;
	gchar            *program;
	const gchar      *argv[3];
	const gchar      *read[2];
	gint              extra_fds[1];
} AxisBookHelperRun;

/**
 * axis_book_helper_run_init:
 * @word: (nullable): "--version", "--self-test", or %NULL for a conversion
 * @in_fd: descriptor 3, or -1 for none (--version, the converter's
 *   --self-test)
 * @out_fd: descriptor 4, or -1 for none
 * @words_fd: the normaliser's descriptor 5, or -1 for none
 * @input_size: the input's size, for the file size limit
 *
 * The spec's other fields are zero: a caller may set its cancellable.
 */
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
);

void
axis_book_helper_run_clear(AxisBookHelperRun *run);

/* What a run's result means (rules 1 to 3 and the table of "The outcome of
 * a run"). */
typedef enum
{
	/* Exit 0: the next step. */
	AXIS_BOOK_OUTCOME_GO_ON,
	/* The book's (rule 1): final for the versions of its stage, once a
	 * self-test of the same build has passed. */
	AXIS_BOOK_OUTCOME_BOOK,
	/* A strike (rule 3), counted once a self-test run after it passes;
	 * final at the third, with @reason. */
	AXIS_BOOK_OUTCOME_STRIKE,
	/* A wait (rule 2 and the table): never final, never a strike. */
	AXIS_BOOK_OUTCOME_WAIT,
	/* Cancelled: the daemon stops; the job is handed back. */
	AXIS_BOOK_OUTCOME_HAND_BACK
} AxisBookOutcomeKind;

typedef struct
{
	AxisBookOutcomeKind kind;
	/* "locked", "not_convertible", "unreadable", "too_large", "not_epub",
	 * "cannot_normalise" (the book's); "crashed", "too_slow", "too_large",
	 * "killed" (a strike's, at the third); "io_error", "converter_fault",
	 * "not_started" (a wait's); NULL for GO_ON and HAND_BACK. */
	const gchar *reason;
	/* For cannot_normalise: "part_refused", "text_changed", "not_whole" or
	 * "past_bound"; for crashed and killed: the signal's name (without
	 * "SIG"), or "output" past the output cap; else NULL. */
	const gchar *rule;
	/* The exit code, or the signal's number; -1 when there is none. */
	gint         code;
	/* Exit 14: the daemon chooses the wait's reason by the volume
	 * (axis_book_helper_wait_reason()); @reason is "io_error" until then. */
	gboolean     by_volume;
	/* A wait of the converter that makes the converter's one notice. */
	gboolean     converter_notice;
} AxisBookOutcome;

void
axis_book_helper_outcome(
	AxisBookHelper            which,
	const AxisProbeRunResult *result,
	AxisBookOutcome          *outcome
);

/* Rule 2's choice of a wait's reason for an error of input or output:
 * "read_only" when the volume is mounted read-only or @error is EROFS;
 * else "no_room" when @low_room (below the floor plus the step's need) or
 * @error is ENOSPC or EDQUOT; else "io_error". */
const gchar *
axis_book_helper_wait_reason(
	gint     error,
	gboolean read_only,
	gboolean low_room
);

/* Whether @code is one of @which's own exit codes (0 and 10 to 14 for the
 * converter; 0, 14 and 20 to 24 for the normaliser). */
gboolean
axis_book_helper_own_code(
	AxisBookHelper which,
	gint           code
);

G_END_DECLS

#endif /* AXIS_BOOK_HELPERS_H */
