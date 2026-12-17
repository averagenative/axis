/*
 * main.c - axis-book-normalise, the helper that rebuilds libmobi's raw EPUB
 * clean into an EPUB of Axis's own
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 *   axis-book-normalise               reads descriptors 3 and 5, writes 4
 *   axis-book-normalise --version     one line on standard output
 *   axis-book-normalise --self-test   normalises its own made-up raw EPUB,
 *                                     and writes its EPUB to descriptor 4
 *
 * add-books-module, design.md section 6e, "The normaliser".  The daemon runs
 * it only in the helpers' sandbox (src/import/axis-book-helpers.c), with
 * descriptor 3 the raw EPUB that the converter wrote, 5 the words of the
 * package document (import/axis-book-normalise.h) and 4 the new EPUB.  It
 * never links libmobi.  Exit codes: 0, done; 14, an error of input or
 * output; 20, not_epub; 21, part_refused; 22, text_changed; 23, not_whole;
 * 24, past_bound.  A write past its file size limit ends it with SIGXFSZ.
 * Nothing is written to standard output but --version's line; at most 4
 * KiB of standard error, with control characters taken out.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <errno.h>
#include <signal.h>
#include <string.h>
#include <unistd.h>

#include <glib.h>

#include "axis-version.h"
#include "import/axis-book-helpers.h"
#include "import/axis-book-normalise.h"

/* A signal at its default action, and not blocked: a disposition of ignore
 * passes through exec() from whatever started the daemon. */
static void
default_action(int signal_number)
{
	struct sigaction action;
	sigset_t set;

	memset(&action, 0, sizeof(action));
	action.sa_handler = SIG_DFL;
	sigemptyset(&action.sa_mask);
	(void)sigaction(signal_number, &action, NULL);
	sigemptyset(&set);
	sigaddset(&set, signal_number);
	(void)sigprocmask(SIG_UNBLOCK, &set, NULL);
}

/* Standard error: at most AXIS_BOOK_HELPER_ERROR_CAP bytes, every control
 * character but the line break taken out. */
static void
tell(const gchar *line)
{
	gchar text[AXIS_BOOK_HELPER_ERROR_CAP];
	gsize n = 0;
	gsize done = 0;
	const gchar *p;

	for (p = line; *p != '\0' && n + 1 < sizeof(text); p++) {
		guchar c = (guchar)*p;

		if ((c < 0x20 && c != '\n') || c == 0x7f)
			continue;
		text[n++] = (gchar)c;
	}
	if (n > 0 && text[n - 1] != '\n')
		text[n++] = '\n';
	while (done < n) {
		gssize w = write(STDERR_FILENO, text + done, n - done);

		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0)
			break;
		done += (gsize)w;
	}
}

static gint
version(void)
{
	g_autofree gchar *line = g_strdup_printf("axis-book-normalise %s (%s) normaliser %s\n", AXIS_VERSION, AXIS_GIT_SHA,
	                                         AXIS_BOOK_NORMALISER_VERSION);
	gsize length = strlen(line);
	gsize done = 0;

	while (done < length) {
		gssize w = write(STDOUT_FILENO, line + done, length - done);

		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0)
			return AXIS_BOOK_EXIT_IO;
		done += (gsize)w;
	}
	return AXIS_BOOK_EXIT_DONE;
}

static gint
ended(
	gint                           code,
	const AxisBookNormaliseReport *report
){
	if (code != AXIS_BOOK_EXIT_DONE && report->problem != NULL) {
		g_autofree gchar *line = g_strdup_printf("axis-book-normalise: exit %d: %s", code, report->problem);

		tell(line);
	}
	if (code == AXIS_BOOK_EXIT_DONE) {
		/* What the daemon records of the copy: its last line, when it ends
		 * well. */
		g_autofree gchar *line = g_strdup_printf("axis-book-normalise: mends %u parts %u images-dropped %u",
			report->mends, report->parts, report->images_dropped);

		tell(line);
	}
	if (report->write_errno == EFBIG)
		raise(SIGXFSZ);
	return code;
}

int
main(int argc, char **argv)
{
	AxisBookNormaliseReport report;
	gint code;

	default_action(SIGXFSZ);
	default_action(SIGXCPU);
	default_action(SIGPIPE);

	memset(&report, 0, sizeof(report));
	if (argc == 2 && strcmp(argv[1], "--version") == 0)
		return version();
	if (argc == 2 && strcmp(argv[1], "--self-test") == 0) {
		code = axis_book_normalise_self_test(4, &report);
		return ended(code, &report);
	}
	if (argc != 1) {
		tell("usage: axis-book-normalise [--version | --self-test]");
		return 2;
	}
	code = axis_book_normalise_run(3, 4, 5, NULL, &report);
	return ended(code, &report);
}
