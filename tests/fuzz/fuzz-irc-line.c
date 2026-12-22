/*
 * fuzz-irc-line.c - libFuzzer target for one line of IRC
 * (irc/axis-irc-line.h): taken off a stream, read, and written
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The input is what a server sends, as bytes.  Whatever it is, the code
 * returns without crashing or reading outside it, and:
 *
 *  - it gives the same lines whether it comes at once or a few bytes at a
 *    time, each of at most 511 bytes without its end, and none of an empty
 *    line;
 *  - a line that is read has a command of capital letters or three digits,
 *    at most 15 parameters, none but the last with a space, a colon in
 *    front or nothing in it, and a nickname that is one or none at all;
 *  - a line that is not read says nothing;
 *  - a line that is written, from what was read or from the input itself,
 *    is one line of at most 512 bytes with its end, without a control
 *    character (but the two marks of a CTCP answer), and is read as what
 *    was written.
 *
 * Seeds (tests/fuzz/corpus/fuzz-irc-line): the server's lines that design.md,
 * section 5b, names, a session's start, and a line that is too long between
 * two that are not.
 */

#include <glib.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "irc/axis-irc-line.h"

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

#define FAIL(why) do { fprintf(stderr, "fuzz-irc-line: %s\n", why); abort(); } while (0)

/* A line written: one line, of its bounds, that says what it was given. */
static void
check_written(
	const gchar *text,
	const gchar *to,
	const gchar *what,
	gboolean     answer
){
	AxisIrcLine line;
	gsize length = strlen(text);
	gsize i;

	if (length > AXIS_IRC_LINE_MAX_BYTES || length < 3 || strcmp(text + length - 2, "\r\n") != 0)
		FAIL("a line written is too long, or has no end");
	if (!g_utf8_validate(text, -1, NULL))
		FAIL("a line written is no UTF-8");
	for (i = 0; i < length - 2; i++) {
		if (((guchar)text[i] < 0x20 || text[i] == 0x7f) && !(answer && text[i] == '\001'))
			FAIL("a line written has a control character");
	}
	if (!axis_irc_line_parse(text, length - 2, &line) || line.n_params != 2 || strcmp(line.params[0], to) != 0)
		FAIL("a line written is not read");
	if (!answer && strcmp(line.params[1], what) != 0)
		FAIL("a line written says something else");
	if (answer) {
		AxisIrcCtcp ctcp;

		if (!axis_irc_ctcp_parse(line.params[1], &ctcp) || strcmp(ctcp.command, "VERSION") != 0)
			FAIL("an answer written is not read");
	}
}

/* @text, a stranger's, given to the writer. */
static void
write_it(const gchar *text)
{
	const gchar *params[2] = { "#shelf", NULL };
	g_autofree gchar *message = axis_irc_line_new("PRIVMSG", params, text);
	g_autofree gchar *answer = axis_irc_ctcp_answer_new("ShelfBot", "VERSION", text);
	g_autofree gchar *command = axis_irc_line_new(text, params, "x");
	g_autofree gchar *join = NULL;
	g_autofree gchar *to = axis_irc_ctcp_answer_new(text, "VERSION", "x");

	if (message != NULL)
		check_written(message, "#shelf", text, FALSE);
	if (answer != NULL)
		check_written(answer, "ShelfBot", text, TRUE);
	if (command != NULL)
		check_written(command, "#shelf", "x", FALSE);
	if (to != NULL)
		check_written(to, text, "x", TRUE);
	params[0] = text;
	join = axis_irc_line_new("JOIN", params, "x");
	if (join != NULL)
		check_written(join, text, "x", FALSE);
}

static void
check_line(const AxisIrcLine *line)
{
	guint i;

	if (line->nick[0] != '\0' && (!axis_irc_nick_valid(line->nick, strlen(line->nick)) ||
	        !g_str_has_prefix(line->sender, line->nick) || line->sender[strlen(line->nick)] != '!'))
		FAIL("a nickname that is none, or is not the sender's");
	if (strchr(line->sender, ' ') != NULL)
		FAIL("a sender with a space");
	if (g_ascii_isdigit(line->command[0])) {
		if (strlen(line->command) != 3 || strspn(line->command, "0123456789") != 3 ||
		    line->number != (guint)g_ascii_strtoull(line->command, NULL, 10))
			FAIL("a number that is not three digits");
	} else if (line->number != 0 || line->command[0] == '\0' || strlen(line->command) > AXIS_IRC_COMMAND_MAX ||
	           strspn(line->command, "ABCDEFGHIJKLMNOPQRSTUVWXYZ") != strlen(line->command)) {
		FAIL("a command that is not of capital letters");
	}
	if (line->n_params > AXIS_IRC_MAX_PARAMS)
		FAIL("too many parameters");
	for (i = 0; i < AXIS_IRC_MAX_PARAMS; i++) {
		if ((line->params[i] != NULL) != (i < line->n_params))
			FAIL("a parameter that is not counted");
		if (i + 1 < line->n_params && (line->params[i][0] == '\0' || line->params[i][0] == ':' ||
		                               strchr(line->params[i], ' ') != NULL))
			FAIL("a parameter before the last that could not be sent");
		if (i < line->n_params && strpbrk(line->params[i], "\r\n") != NULL)
			FAIL("a parameter with a line's end in it");
	}
}

/* Reads @bytes, @step at a time: a digest of the lines, each of which is
 * read when @check. */
static gchar *
read_stream(
	const gchar *bytes,
	gsize        size,
	gsize        step,
	gboolean     check
){
	g_autoptr(GChecksum) sum = g_checksum_new(G_CHECKSUM_SHA256);
	AxisIrcLineBuffer buffer;
	gsize at = 0;

	memset(&buffer, 0, sizeof(buffer));
	while (at < size) {
		const gchar *p = bytes + at;
		gsize left = MIN(step, size - at);
		const gchar *text;
		gsize length;

		at += left;
		while (axis_irc_line_take(&buffer, &p, &left, &text, &length)) {
			AxisIrcLine line;

			if (length == 0 || length > AXIS_IRC_LINE_MAX_BYTES - 1 || memchr(text, '\n', length) != NULL ||
			    text[length] != '\0')
				FAIL("a line out of its bounds");
			g_checksum_update(sum, (const guchar *)text, (gssize)length + 1);
			if (!check)
				continue;
			if (axis_irc_line_parse(text, length, &line)) {
				check_line(&line);
				if (line.n_params > 0)
					write_it(line.params[line.n_params - 1]);
			} else if (line.command[0] != '\0' || line.nick[0] != '\0' || line.sender[0] != '\0' || line.n_params != 0) {
				FAIL("a line that is not read says something");
			}
		}
		if (left != 0 || p != bytes + at)
			FAIL("something is left over");
	}
	return g_strdup(g_checksum_get_string(sum));
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	const gchar *bytes = (const gchar *)data;
	g_autofree gchar *whole = NULL;
	g_autofree gchar *pieces = NULL;
	g_autofree gchar *text = NULL;

	if (size == 0)
		return 0;
	whole = read_stream(bytes, size, size, TRUE);
	pieces = read_stream(bytes, size, 1 + data[0] % 64, FALSE);
	if (strcmp(whole, pieces) != 0)
		FAIL("the same bytes in pieces give other lines");
	text = g_strndup(bytes, size);
	write_it(text);
	return 0;
}
