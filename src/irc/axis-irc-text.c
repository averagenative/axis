/*
 * axis-irc-text.c - a message's plain text, and the nicknames of a channel
 * (see axis-irc-text.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "irc/axis-irc-text.h"

#include <string.h>

/* What a client's formatting is written with. */
#define COLOUR     '\x03'
#define HEX_COLOUR '\x04'

/* The marks of a member in a channel, the highest first. */
#define MARKS "~&!@%+"

/* The other codes: bold, plain again, one width, turned round, slanted,
 * struck through, underlined. */
static gboolean
is_code(gchar c)
{
	return c != '\0' && strchr("\x02\x0f\x11\x16\x1d\x1e\x1f", c) != NULL;
}

/* After up to @most digits at @p (of base 16 with @hex). */
static const gchar *
skip_digits(
	const gchar *p,
	guint        most,
	gboolean     hex
){
	guint n = 0;

	while (n < most && (hex ? g_ascii_isxdigit(p[n]) : g_ascii_isdigit(p[n])))
		n++;
	return p + n;
}

/* After a colour's digits: "4", "04,12"; a comma without a digit after it is
 * the message's. */
static const gchar *
skip_colour(
	const gchar *p,
	guint        most,
	gboolean     hex
){
	const gchar *end = skip_digits(p, most, hex);

	if (end > p && *end == ',' && skip_digits(end + 1, 1, hex) > end + 1)
		end = skip_digits(end + 1, most, hex);
	return end;
}

gchar *
axis_irc_text_plain(const gchar *text)
{
	g_autoptr(GString) bare = g_string_new(NULL);
	g_autofree gchar *valid = NULL;
	GString *out = g_string_new(NULL);
	gboolean space = FALSE;
	const gchar *p = text != NULL ? text : "";

	/* The codes first, as bytes: each is one, and none is part of a letter. */
	while (*p != '\0') {
		if (*p == COLOUR || *p == HEX_COLOUR)
			p = skip_colour(p + 1, *p == COLOUR ? 2 : 6, *p == HEX_COLOUR);
		else if (is_code(*p))
			p++;
		else
			g_string_append_c(bare, *p++);
	}
	valid = g_utf8_make_valid(bare->str, (gssize)bare->len);
	for (p = valid; *p != '\0'; p = g_utf8_next_char(p)) {
		gunichar c = g_utf8_get_char(p);

		if (g_unichar_isspace(c) || g_unichar_type(c) == G_UNICODE_CONTROL) {
			space = out->len > 0;
			continue;
		}
		if (axis_irc_char_hidden(c))
			continue;
		if (space)
			g_string_append_c(out, ' ');
		space = FALSE;
		g_string_append_unichar(out, c);
	}
	return g_string_free(out, FALSE);
}

gboolean
axis_irc_name_next(
	const gchar **at,
	gchar         nick[AXIS_IRC_NICK_MAX + 1],
	gchar        *mark
){
	const gchar *p = *at;

	nick[0] = '\0';
	*mark = 0;
	for (;;) {
		gsize length;
		gsize marks;
		gsize n;

		while (*p == ' ')
			p++;
		length = strcspn(p, " ");
		if (length == 0) {
			*at = p;
			return FALSE;
		}
		/* (No nickname begins with one of the marks.) */
		marks = MIN(strspn(p, MARKS), length);
		n = MIN(strcspn(p + marks, " !"), length - marks);
		if (axis_irc_nick_valid(p + marks, n)) {
			const gchar *highest;

			for (highest = MARKS; marks > 0 && *mark == 0 && *highest != '\0'; highest++) {
				if (memchr(p, *highest, marks) != NULL)
					*mark = *highest;
			}
			memcpy(nick, p + marks, n);
			nick[n] = '\0';
			*at = p + length;
			return TRUE;
		}
		p += length;
	}
}
