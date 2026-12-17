/*
 * main.c - axis-book-convert, the helper that converts a file of the MOBI
 * family to a raw EPUB with libmobi
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 *   axis-book-convert                 reads descriptor 3, writes descriptor 4
 *   axis-book-convert --version       one line on standard output
 *   axis-book-convert --self-test     converts its own made-up files
 *
 * add-books-module, design.md section 6e.  The daemon runs it only in the
 * helpers' sandbox (src/import/axis-book-helpers.c), with descriptor 3 the
 * run's copy of the book's file and 4 the raw file it made; the command is
 * the program and a fixed word, nothing of the book.  Exit codes: 0, done;
 * 10, locked; 11, not convertible; 12, unreadable; 13, past its bounds; 14,
 * an error of input or output.  A write past its file size limit ends it
 * with SIGXFSZ.  Nothing is written to standard output but --version's line;
 * at most 4 KiB of standard error, with control characters taken out.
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
#include "axis-book-convert-run.h"
#include "axis-book-convert-selftest.h"
#include "import/axis-book-helpers.h"

#ifndef AXIS_LIBMOBI_COMMIT
#define AXIS_LIBMOBI_COMMIT "unknown"
#endif
#ifndef AXIS_LIBMOBI_PATCHES
#define AXIS_LIBMOBI_PATCHES ""
#endif

#define ERROR_MAX 4096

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

/* Standard error: at most ERROR_MAX bytes, every control character but the
 * line break taken out. */
static void
tell(const GString *log)
{
	gsize n = MIN(log->len, (gsize)ERROR_MAX);
	gchar *text = g_strndup(log->str, n);
	gsize i;
	gsize done = 0;

	for (i = 0; i < n; i++) {
		guchar c = (guchar)text[i];

		if ((c < 0x20 && c != '\n') || c == 0x7F)
			text[i] = '?';
	}
	while (done < n) {
		gssize w = write(STDERR_FILENO, text + done, n - done);

		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0)
			break;
		done += (gsize)w;
	}
	g_free(text);
}

static gint
version(void)
{
	g_autofree gchar *line = g_strdup_printf("axis-book-convert %s (%s) converter %s libmobi %s (%s) patches %s\n",
	                                         AXIS_VERSION, AXIS_GIT_SHA, AXIS_BOOK_CONVERTER_VERSION,
	                                         axis_book_convert_libmobi_version(), AXIS_LIBMOBI_COMMIT,
	                                         *AXIS_LIBMOBI_PATCHES != '\0' ? AXIS_LIBMOBI_PATCHES : "none");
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

/* Whether @haystack holds @needle. */
static gboolean
holds(
	const GByteArray *haystack,
	const gchar      *needle
){
	gsize n = strlen(needle);
	gsize i;

	for (i = 0; i + n <= haystack->len; i++) {
		if (memcmp(haystack->data + i, needle, n) == 0)
			return TRUE;
	}
	return FALSE;
}

/* One built-in file: it converts, stored its part holds its marker, and
 * deflated it converts too. */
static gboolean
self_test_one(
	const guint8 *data,
	gsize         length,
	const gchar  *marker,
	GString      *log
){
	AxisBookConvertOptions options;
	GByteArray *out = NULL;
	gboolean ok;

	memset(&options, 0, sizeof(options));
	options.store = TRUE;
	if (axis_book_convert_bytes(data, length, &options, &out, log) != AXIS_BOOK_EXIT_DONE || out == NULL) {
		g_string_append_printf(log, "self-test: %s did not convert\n", marker);
		return FALSE;
	}
	ok = out->len > 4 && memcmp(out->data, "PK\003\004", 4) == 0 && holds(out, "mimetypeapplication/epub+zip") &&
	     holds(out, "OEBPS/content.opf") && holds(out, marker);
	g_byte_array_unref(out);
	if (!ok) {
		g_string_append_printf(log, "self-test: %s: the output is not what it should be\n", marker);
		return FALSE;
	}
	if (axis_book_convert_bytes(data, length, NULL, &out, log) != AXIS_BOOK_EXIT_DONE || out == NULL) {
		g_string_append_printf(log, "self-test: %s did not convert deflated\n", marker);
		return FALSE;
	}
	g_byte_array_unref(out);
	return TRUE;
}

static gint
self_test(GString *log)
{
	if (!self_test_one(axis_book_convert_selftest_six, sizeof(axis_book_convert_selftest_six),
	                   AXIS_BOOK_CONVERT_SELFTEST_SIX_MARKER, log) ||
	    !self_test_one(axis_book_convert_selftest_eight, sizeof(axis_book_convert_selftest_eight),
	                   AXIS_BOOK_CONVERT_SELFTEST_EIGHT_MARKER, log))
		return 1;
	return AXIS_BOOK_EXIT_DONE;
}

int
main(int argc, char **argv)
{
	g_autoptr(GString) log = g_string_new(NULL);
	gint write_errno = 0;
	gint code;

	default_action(SIGXFSZ);
	default_action(SIGXCPU);
	default_action(SIGPIPE);

	if (argc == 2 && strcmp(argv[1], "--version") == 0)
		return version();
	if (argc == 2 && strcmp(argv[1], "--self-test") == 0) {
		code = self_test(log);
		tell(log);
		return code;
	}
	if (argc != 1) {
		g_string_append(log, "usage: axis-book-convert [--version | --self-test]\n");
		tell(log);
		return 2;
	}
	code = axis_book_convert_fds(3, 4, NULL, &write_errno, log);
	tell(log);
	if (write_errno == EFBIG)
		raise(SIGXFSZ);
	return code;
}
