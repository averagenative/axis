/*
 * axis-irc-line.h - one line of IRC: taken off a stream, read and written;
 * a CTCP request, and the offer of a file (DCC SEND)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * For the IRC source of books (add-books-module, design.md, section 5b).
 * Everything here comes from a server and from strangers in a channel, and
 * is hostile input.  No I/O, no state of its own (the one buffer is the
 * caller's), and nothing that is read is ever logged.
 *
 * What is read is bytes, and may be no UTF-8: a caller that shows or stores
 * a part of it cleans it first.  A NUL, a CR or a LF is never in it.
 *
 * The bounds are IRC's own: a line is at most 512 bytes with its end (Axis
 * asks for no capability that would make it longer), and has at most 15
 * parameters.
 *
 * Fuzz targets: tests/fuzz/fuzz-irc-line.c and tests/fuzz/fuzz-irc-dcc.c.
 */

#ifndef AXIS_IRC_LINE_H
#define AXIS_IRC_LINE_H

#include <glib.h>

G_BEGIN_DECLS

#define AXIS_IRC_LINE_MAX_BYTES 512	/* of a line, with its CR LF */
#define AXIS_IRC_MAX_PARAMS     15
#define AXIS_IRC_NICK_MAX       30	/* characters of a nickname */
#define AXIS_IRC_COMMAND_MAX    20	/* letters of a command, a CTCP one too */

/* The ports an offer may name (R8, "Offers"). */
#define AXIS_IRC_OFFER_MIN_PORT 1024
#define AXIS_IRC_OFFER_MAX_PORT 65535

/* ── A stream's lines ───────────────────────────────────────────── */

/**
 * AxisIrcLineBuffer:
 *
 * The line that is arriving: the caller's, zeroed before the first byte of
 * a connection.  Its members are for axis_irc_line_take() alone.
 */
typedef struct
{
	gchar    bytes[AXIS_IRC_LINE_MAX_BYTES + 1];
	gsize    length;
	gboolean dropping;	/* the line is too long: up to its end */
} AxisIrcLineBuffer;

/**
 * axis_irc_line_take:
 * @bytes: (inout): what was received; moved past what was taken
 * @length: (inout): how much of it is left
 * @line: (out): a whole line without its end, NUL-ended, in @buffer: valid
 *   until the next call
 * @line_length: (out): its bytes (a NUL that the line itself holds makes
 *   strlen() shorter; axis_irc_line_parse() refuses such a line)
 *
 * Takes the next line off what was received.  A line ends at a LF, with or
 * without a CR before it.  One of more than %AXIS_IRC_LINE_MAX_BYTES bytes
 * with its end is dropped up to its end, and an empty one is passed over.
 * Call it until it returns %FALSE; the rest is then in @buffer.
 *
 * Returns: whether there is a line
 */
gboolean
axis_irc_line_take(
	AxisIrcLineBuffer  *buffer,
	const gchar       **bytes,
	gsize              *length,
	const gchar       **line,
	gsize              *line_length
);

/* ── Reading a line ─────────────────────────────────────────────── */

/**
 * AxisIrcLine:
 * @nick: the sender's nickname, when the line says "nickname!user@host";
 *   "" for a line from the server, or from a sender whose nickname no
 *   nickname may be
 * @sender: who sent it, as the line says; "" when it does not
 * @command: the command, in upper case, or three digits
 * @number: the number of those digits, 0 for a command
 * @n_params: how many parameters it has
 * @params: the parameters; those past @n_params are %NULL
 *
 * It points into itself: it is never copied with "=".
 */
typedef struct
{
	gchar        nick[AXIS_IRC_NICK_MAX + 1];
	const gchar *sender;
	gchar        command[AXIS_IRC_COMMAND_MAX + 1];
	guint        number;
	guint        n_params;
	const gchar *params[AXIS_IRC_MAX_PARAMS];
	gchar        text[AXIS_IRC_LINE_MAX_BYTES];	/* what they point into */
} AxisIrcLine;

/**
 * axis_irc_line_parse:
 * @text: a line without its end
 * @length: its bytes
 *
 * Reads "[:sender ]COMMAND[ parameter]...[ :last parameter]".  Not read:
 * an empty line, one that would be past %AXIS_IRC_LINE_MAX_BYTES with its
 * end, one with a NUL, a CR or a LF in it, one that begins with "@" (the
 * tags of a capability that Axis never asks for), and one whose command is
 * neither letters nor three digits.
 *
 * Returns: whether it is a line; @line is empty when it is not
 */
gboolean
axis_irc_line_parse(
	const gchar *text,
	gsize        length,
	AxisIrcLine *line
);

/* Whether @c is text that is not seen and may not be written to a channel or
 * kept from a list: a control character, a format character (a direction
 * mark, a zero-width joiner, a soft hyphen, a byte order mark, a tag letter)
 * or a line or paragraph separator. */
gboolean
axis_irc_char_hidden(gunichar c);

/* Whether @nick is a nickname: 1 to %AXIS_IRC_NICK_MAX letters, digits and
 * "_ ` ^ { } | \ [ ] -".  A bot's name in a list is judged by it too. */
gboolean
axis_irc_nick_valid(
	const gchar *nick,
	gsize        length
);

/* ── Writing a line ─────────────────────────────────────────────── */

/**
 * axis_irc_line_new:
 * @command: letters alone
 * @params: (nullable) (array zero-terminated=1): the parameters before the
 *   last
 * @text: (nullable): the last parameter, which may hold spaces and be empty
 *
 * A line to send, with its CR LF.  Whatever it is given, what it returns is
 * one line: it is refused when anything holds a control character (a line
 * break first of all) or is not UTF-8, when a parameter before the last is
 * empty, holds a space or begins with ":", when there are more than
 * %AXIS_IRC_MAX_PARAMS, and when the line would be longer than
 * %AXIS_IRC_LINE_MAX_BYTES bytes.  It is never cut.
 *
 * Returns: (transfer full) (nullable): the line, or %NULL
 */
gchar *
axis_irc_line_new(
	const gchar        *command,
	const gchar *const *params,
	const gchar        *text
);

/* The answer to a CTCP request of @who, a nickname or a server's name
 * ("irc.example.org"): a NOTICE with "@command @text" between two \001;
 * refused as axis_irc_line_new() refuses.  The two \001 are the only control
 * characters it has. */
gchar *
axis_irc_ctcp_answer_new(
	const gchar *who,
	const gchar *command,
	const gchar *text
);

/* ── CTCP and DCC ───────────────────────────────────────────────── */

/**
 * AxisIrcCtcp:
 * @command: its command, in upper case ("VERSION", "DCC")
 * @text: what follows it, without the spaces between; "" for nothing.  In
 *   the text that was read
 * @length: the bytes of @text
 */
typedef struct
{
	gchar        command[AXIS_IRC_COMMAND_MAX + 1];
	const gchar *text;
	gsize        length;
} AxisIrcCtcp;

/**
 * axis_irc_ctcp_parse:
 * @text: the last parameter of a PRIVMSG
 *
 * Reads a CTCP request.  It must be the whole message, from one \001 to
 * another: one without its end may have been cut off, and with it a digit
 * of a number.  A command is of letters alone.
 *
 * Returns: whether @text is one
 */
gboolean
axis_irc_ctcp_parse(
	const gchar *text,
	AxisIrcCtcp *ctcp
);

/* Whether @text is a CTCP request of @command, in any case, with its closing
 * \001 or without one: for a request whose answer does not depend on what
 * follows, so that nothing is lost when that was cut off. */
gboolean
axis_irc_ctcp_asks(
	const gchar *text,
	const gchar *command
);

/**
 * AxisIrcOfferState:
 * @AXIS_IRC_OFFER_GOOD: every part is there and within its range
 * @AXIS_IRC_OFFER_PASSIVE: its port is 0: the sender wants Axis to listen
 * @AXIS_IRC_OFFER_ADDRESS: its address is no decimal number of 32 bits (an
 *   IPv6 address, or one written with dots)
 * @AXIS_IRC_OFFER_PORT: its port is not from %AXIS_IRC_OFFER_MIN_PORT to
 *   %AXIS_IRC_OFFER_MAX_PORT
 * @AXIS_IRC_OFFER_SIZE: its size is missing, 0 or no number of 63 bits
 * @AXIS_IRC_OFFER_FORM: it has no name, or not the parts of an offer
 */
typedef enum
{
	AXIS_IRC_OFFER_GOOD = 0,
	AXIS_IRC_OFFER_PASSIVE,
	AXIS_IRC_OFFER_ADDRESS,
	AXIS_IRC_OFFER_PORT,
	AXIS_IRC_OFFER_SIZE,
	AXIS_IRC_OFFER_FORM
} AxisIrcOfferState;

/**
 * AxisIrcOffer:
 * @state: whether it can be taken at all
 * @name: the name it offers, without its quotation marks: only ever
 *   compared.  It is a stranger's text, and no name of a file of Axis's.
 *   There whatever @state is, so that the request it answers can be told
 * @address: the IPv4 address, 0 unless %AXIS_IRC_OFFER_GOOD.  Whether it is
 *   public is judged on the connection (axis_outbound_connect())
 * @port: 0 unless %AXIS_IRC_OFFER_GOOD
 * @size: its bytes, 0 unless %AXIS_IRC_OFFER_GOOD
 *
 * A plain value: copy it with "=".
 */
typedef struct
{
	AxisIrcOfferState state;
	gchar             name[AXIS_IRC_LINE_MAX_BYTES];
	guint32           address;
	guint16           port;
	gint64            size;
} AxisIrcOffer;

/**
 * axis_irc_offer_parse:
 * @text: the last parameter of a PRIVMSG
 *
 * Reads the CTCP message "DCC SEND name address port size", from its end,
 * since a name without quotation marks may hold spaces.  A number is plain
 * digits, without a sign and without a 0 in front.  Passive DCC's fifth
 * part, a token after the size, is known by the port 0 before it.
 *
 * Returns: whether @text offers a file.  %FALSE for anything else ("DCC
 *   CHAT", "DCC RESUME", a message, an offer with a control character in
 *   it); see @state for one that cannot be taken
 */
gboolean
axis_irc_offer_parse(
	const gchar  *text,
	AxisIrcOffer *offer
);

/* The offer's address as text ("203.0.113.7"), for the connection. */
gchar *
axis_irc_offer_dup_address(const AxisIrcOffer *offer);

/* Why @state cannot be taken, a static sentence fragment ("it was a passive
 * offer, for which Axis would have to listen"), or %NULL when it can. */
const gchar *
axis_irc_offer_state_describe(AxisIrcOfferState state);

G_END_DECLS

#endif /* AXIS_IRC_LINE_H */
