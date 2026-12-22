/*
 * fuzz-irc-visit.c - libFuzzer target for what a visit to an IRC channel
 * reads of messages and of the channel's names (irc/axis-irc-text.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The input is a message, or the last parameter of a NAMES reply, as bytes.
 * Whatever it is, the code returns without crashing or reading outside it,
 * and:
 *
 *  - a message's words are valid UTF-8, without a character that is not
 *    seen, without a colour, and with no white space but one space between
 *    two words; read once more, they are the same;
 *  - colours put into plain words change nothing of them;
 *  - each name is a nickname, with a mark or none; there are no more of them
 *    than words; and the end is reached.
 *
 * Seeds (tests/fuzz/corpus/fuzz-irc-visit): notices with every code of a
 * client's formatting, names with every mark, and what is neither.
 */

#include <glib.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "irc/axis-irc-text.h"

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

#define FAIL(why) do { fprintf(stderr, "fuzz-irc-visit: %s\n", why); abort(); } while (0)

static void
check_plain(const gchar *text)
{
	g_autofree gchar *plain = axis_irc_text_plain(text);
	g_autofree gchar *again = NULL;
	g_autofree gchar *unpainted = NULL;
	g_autoptr(GString) painted = g_string_new("\x02");
	gboolean space = TRUE;
	const gchar *p;

	if (!g_utf8_validate(plain, -1, NULL))
		FAIL("the words are no UTF-8");
	for (p = plain; *p != '\0'; p = g_utf8_next_char(p)) {
		gunichar c = g_utf8_get_char(p);

		if (axis_irc_char_hidden(c) || (c != ' ' && g_unichar_isspace(c)))
			FAIL("a character that is not seen is left");
		if (c == ' ' && space)
			FAIL("a space too many");
		space = c == ' ';
		/* (A colour's end, so that it takes no digit of the words.) */
		g_string_append(painted, "\x03" "04,12\x03\x1f");
		if (g_ascii_isdigit(c) || c == ',')
			g_string_append_c(painted, '\x0f');
		g_string_append_unichar(painted, c);
	}
	if (plain[0] != '\0' && space)
		FAIL("a space at the end");
	again = axis_irc_text_plain(plain);
	if (strcmp(again, plain) != 0)
		FAIL("plain words read once more are others");
	unpainted = axis_irc_text_plain(painted->str);
	if (strcmp(unpainted, plain) != 0)
		FAIL("colours changed the words");
}

static void
check_names(const gchar *text)
{
	const gchar *at = text;
	gchar nick[AXIS_IRC_NICK_MAX + 1];
	gchar mark = 0;
	gsize n = 0;

	while (axis_irc_name_next(&at, nick, &mark)) {
		if (!axis_irc_nick_valid(nick, strlen(nick)))
			FAIL("a name that is no nickname");
		if (mark != 0 && strchr("~&!@%+", mark) == NULL)
			FAIL("a mark that is none");
		if (strstr(text, nick) == NULL || at > text + strlen(text))
			FAIL("a name that is not there");
		if (++n > strlen(text))
			FAIL("more names than there are");
	}
	if (*at != '\0' || nick[0] != '\0' || mark != 0)
		FAIL("something is left at the end");
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	g_autofree gchar *text = g_strndup((const gchar *)data, size);

	check_plain(text);
	check_names(text);
	return 0;
}
