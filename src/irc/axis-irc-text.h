/*
 * axis-irc-text.h - a message's plain text, and the nicknames of a channel
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * For the visit of the IRC source of books (add-books-module, design.md,
 * section 5b).  Both take what strangers and a server sent, as bytes, and
 * are hostile input.  No I/O, no state, and nothing that is read is logged.
 *
 * Fuzz target: tests/fuzz/fuzz-irc-visit.c.
 */

#ifndef AXIS_IRC_TEXT_H
#define AXIS_IRC_TEXT_H

#include <glib.h>

#include "irc/axis-irc-line.h"

G_BEGIN_DECLS

/**
 * axis_irc_text_plain:
 * @text: a message, as it came
 *
 * The words of a message, to be read or shown: valid UTF-8 without the
 * colours and the other codes of a client's formatting, without a character
 * that is not seen (axis_irc_char_hidden()), and with one space where white
 * space or another control character stood, but none at either end.  A colour
 * takes its digits with it: up to two, a comma and up to two more, as clients
 * read them.
 *
 * Returns: (transfer full): the words, "" when there are none
 */
gchar *
axis_irc_text_plain(const gchar *text);

/**
 * axis_irc_name_next:
 * @at: (inout): where to read in the last parameter of a NAMES reply (353);
 *   moved past the name that is given
 * @nick: (out caller-allocates): the nickname
 * @mark: (out): the highest mark it carries in the channel ("@", "+" and the
 *   rest), or 0 when it has none
 *
 * Takes the next nickname of a NAMES reply.  What is no nickname is passed
 * over; "nickname!user@host", which some servers send, is its nickname.
 *
 * Returns: whether there is one
 */
gboolean
axis_irc_name_next(
	const gchar **at,
	gchar         nick[AXIS_IRC_NICK_MAX + 1],
	gchar        *mark
);

G_END_DECLS

#endif /* AXIS_IRC_TEXT_H */
