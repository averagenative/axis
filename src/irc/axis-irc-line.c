/*
 * axis-irc-line.c - one line of IRC: taken off a stream, read and written;
 * a CTCP request, and the offer of a file (see axis-irc-line.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "irc/axis-irc-line.h"

#include <string.h>

#define CTCP_MARK '\001'

/* ── A stream's lines ───────────────────────────────────────────── */

gboolean
axis_irc_line_take(
	AxisIrcLineBuffer  *buffer,
	const gchar       **bytes,
	gsize              *length,
	const gchar       **line,
	gsize              *line_length
){
	*line = NULL;
	*line_length = 0;
	while (*length > 0) {
		const gchar *end = memchr(*bytes, '\n', *length);
		gsize n = end != NULL ? (gsize)(end - *bytes) : *length;

		/* (One byte of the line is its LF.  Nothing of a line that is dropped
		 * is left, as of an empty one.) */
		if (buffer->dropping || n > AXIS_IRC_LINE_MAX_BYTES - 1 - buffer->length) {
			buffer->dropping = TRUE;
			buffer->length = 0;
		} else {
			memcpy(buffer->bytes + buffer->length, *bytes, n);
			buffer->length += n;
		}
		*bytes += n;
		*length -= n;
		if (end == NULL)
			return FALSE;
		(*bytes)++;
		(*length)--;
		n = buffer->length;
		buffer->dropping = FALSE;
		buffer->length = 0;
		if (n > 0 && buffer->bytes[n - 1] == '\r')
			n--;
		if (n == 0)
			continue;
		buffer->bytes[n] = '\0';
		*line = buffer->bytes;
		*line_length = n;
		return TRUE;
	}
	return FALSE;
}

/* ── Reading a line ─────────────────────────────────────────────── */

gboolean
axis_irc_char_hidden(gunichar c)
{
	GUnicodeType type = g_unichar_type(c);

	return type == G_UNICODE_CONTROL || type == G_UNICODE_FORMAT || type == G_UNICODE_LINE_SEPARATOR ||
		type == G_UNICODE_PARAGRAPH_SEPARATOR;
}

gboolean
axis_irc_nick_valid(
	const gchar *nick,
	gsize        length
){
	gsize i;

	if (nick == NULL || length == 0 || length > AXIS_IRC_NICK_MAX)
		return FALSE;
	for (i = 0; i < length; i++) {
		if (!g_ascii_isalnum(nick[i]) && (nick[i] == '\0' || strchr("_`^{}|\\[]-", nick[i]) == NULL))
			return FALSE;
	}
	return TRUE;
}

/* A command of letters at @text, into @command in upper case: its length, 0
 * for none.  It ends at @text's end or at a space. */
static gsize
command_at(
	const gchar *text,
	gsize        length,
	gchar       *command
){
	gsize n = 0;
	gsize i;

	while (n < length && g_ascii_isalpha(text[n]))
		n++;
	if (n == 0 || n > AXIS_IRC_COMMAND_MAX || (n < length && text[n] != ' '))
		return 0;
	for (i = 0; i < n; i++)
		command[i] = g_ascii_toupper(text[i]);
	command[n] = '\0';
	return n;
}

/* The nickname of "nickname!user@host". */
static void
read_nick(AxisIrcLine *line)
{
	const gchar *mark = strchr(line->sender, '!');

	if (mark == NULL || strchr(mark, '@') == NULL || !axis_irc_nick_valid(line->sender, (gsize)(mark - line->sender)))
		return;
	memcpy(line->nick, line->sender, (gsize)(mark - line->sender));
}

static gchar *
skip_spaces(gchar *p)
{
	while (*p == ' ')
		p++;
	return p;
}

/* The word at @p, ended with a NUL in place; what follows it. */
static gchar *
end_word(gchar *p)
{
	gchar *end = strchr(p, ' ');

	if (end == NULL)
		return p + strlen(p);
	*end = '\0';
	return skip_spaces(end + 1);
}

static gboolean
read_line(
	const gchar *text,
	gsize        length,
	AxisIrcLine *line
){
	gchar *p;
	gsize n;

	if (length == 0 || length > AXIS_IRC_LINE_MAX_BYTES - 1 || memchr(text, '\0', length) != NULL ||
	    memchr(text, '\r', length) != NULL || memchr(text, '\n', length) != NULL)
		return FALSE;
	memcpy(line->text, text, length);
	line->text[length] = '\0';
	p = line->text;
	if (*p == ':') {
		line->sender = p + 1;
		p = end_word(p);
		if (line->sender[0] == '\0')
			return FALSE;
		read_nick(line);
	}
	n = command_at(p, strlen(p), line->command);
	if (n == 0) {
		if (!g_ascii_isdigit(p[0]) || !g_ascii_isdigit(p[1]) || !g_ascii_isdigit(p[2]) || (p[3] != ' ' && p[3] != '\0'))
			return FALSE;
		n = 3;
		memcpy(line->command, p, n);
		line->command[n] = '\0';
		line->number = (guint)(p[0] - '0') * 100 + (guint)(p[1] - '0') * 10 + (guint)(p[2] - '0');
	}
	p = skip_spaces(p + n);
	while (*p != '\0') {
		gboolean last = *p == ':' || line->n_params == AXIS_IRC_MAX_PARAMS - 1;

		if (*p == ':')
			p++;
		line->params[line->n_params++] = p;
		if (last)
			break;
		p = end_word(p);
	}
	return TRUE;
}

gboolean
axis_irc_line_parse(
	const gchar *text,
	gsize        length,
	AxisIrcLine *line
){
	g_return_val_if_fail(line != NULL, FALSE);

	memset(line, 0, sizeof(*line));
	line->sender = "";
	if (text != NULL && read_line(text, length, line))
		return TRUE;
	memset(line, 0, sizeof(*line));
	line->sender = "";
	return FALSE;
}

/* ── Writing a line ─────────────────────────────────────────────── */

/* Whether @text may be sent: UTF-8 without a character that is not seen. */
static gboolean
sendable(const gchar *text)
{
	const gchar *p;

	if (!g_utf8_validate(text, -1, NULL))
		return FALSE;
	for (p = text; *p != '\0'; p = g_utf8_next_char(p)) {
		if (axis_irc_char_hidden(g_utf8_get_char(p)))
			return FALSE;
	}
	return TRUE;
}

/* @command as it is sent, in upper case: whether it is letters alone. */
static gboolean
sendable_command(
	const gchar *command,
	gchar       *upper
){
	gsize n = command != NULL ? strlen(command) : 0;

	return n > 0 && command_at(command, n, upper) == n;
}

/* @line with its end, or %NULL when that is too long. */
static gchar *
finish_line(GString *line)
{
	g_string_append(line, "\r\n");
	if (line->len > AXIS_IRC_LINE_MAX_BYTES) {
		g_string_free(line, TRUE);
		return NULL;
	}
	return g_string_free(line, FALSE);
}

gchar *
axis_irc_line_new(
	const gchar        *command,
	const gchar *const *params,
	const gchar        *text
){
	gchar upper[AXIS_IRC_COMMAND_MAX + 1];
	GString *line;
	guint n = 0;
	guint i;

	if (!sendable_command(command, upper))
		return NULL;
	for (; params != NULL && params[n] != NULL; n++) {
		if (params[n][0] == '\0' || params[n][0] == ':' || strchr(params[n], ' ') != NULL || !sendable(params[n]))
			return NULL;
	}
	if (n + (text != NULL ? 1 : 0) > AXIS_IRC_MAX_PARAMS || (text != NULL && !sendable(text)))
		return NULL;
	line = g_string_new(upper);
	for (i = 0; i < n; i++)
		g_string_append_printf(line, " %s", params[i]);
	if (text != NULL)
		g_string_append_printf(line, " :%s", text);
	return finish_line(line);
}

/* Whether @name is a server's: letters, digits, "-", "_" and ".", with a point
 * between two of the others. */
static gboolean
server_valid(const gchar *name)
{
	gsize length = strlen(name);
	gsize i;

	if (length > 63 || strchr(name, '.') == NULL || name[length - 1] == '.')
		return FALSE;
	for (i = 0; i < length; i++) {
		if (!g_ascii_isalnum(name[i]) && name[i] != '-' && name[i] != '_' && (name[i] != '.' || i == 0 || name[i - 1] == '.'))
			return FALSE;
	}
	return TRUE;
}

gchar *
axis_irc_ctcp_answer_new(
	const gchar *who,
	const gchar *command,
	const gchar *text
){
	gchar upper[AXIS_IRC_COMMAND_MAX + 1];
	GString *line;

	if (who == NULL || (!axis_irc_nick_valid(who, strlen(who)) && !server_valid(who)) || !sendable_command(command, upper) ||
	    text == NULL || !sendable(text))
		return NULL;
	line = g_string_new(NULL);
	g_string_append_printf(line, "NOTICE %s :%c%s %s%c", who, CTCP_MARK, upper, text, CTCP_MARK);
	return finish_line(line);
}

/* ── CTCP and DCC ───────────────────────────────────────────────── */

gboolean
axis_irc_ctcp_parse(
	const gchar *text,
	AxisIrcCtcp *ctcp
){
	gsize length;
	gsize n;

	g_return_val_if_fail(ctcp != NULL, FALSE);

	memset(ctcp, 0, sizeof(*ctcp));
	ctcp->text = "";
	if (text == NULL || text[0] != CTCP_MARK)
		return FALSE;
	text++;
	length = strlen(text);
	if (length < 2 || strchr(text, CTCP_MARK) != text + length - 1)
		return FALSE;
	length--;
	n = command_at(text, length, ctcp->command);
	if (n == 0)
		return FALSE;
	while (n < length && text[n] == ' ')
		n++;
	ctcp->text = text + n;
	ctcp->length = length - n;
	return TRUE;
}

gboolean
axis_irc_ctcp_asks(
	const gchar *text,
	const gchar *command
){
	gsize n = strlen(command);

	return text != NULL && text[0] == CTCP_MARK && g_ascii_strncasecmp(text + 1, command, n) == 0 &&
		(text[n + 1] == '\0' || text[n + 1] == ' ' || text[n + 1] == CTCP_MARK);
}

/* A number written plainly: digits alone, no 0 in front, at most @max. */
static gboolean
plain_number(
	const gchar *text,
	guint64      max,
	guint64     *value
){
	const gchar *p;
	guint64 v = 0;

	*value = 0;
	if (text == NULL || text[0] == '\0' || (text[0] == '0' && text[1] != '\0'))
		return FALSE;
	for (p = text; *p != '\0'; p++) {
		guint64 digit = (guint64)(*p - '0');

		if (!g_ascii_isdigit(*p) || v > (max - digit) / 10)
			return FALSE;
		v = v * 10 + digit;
	}
	*value = v;
	return TRUE;
}

/* Whether @word can be one of the parts that follow an offer's name, and no
 * word of the name: a number, with or without a sign, one with a point (a
 * size that a bot writes as "1.5"), or an address written another way than an
 * offer writes it.  So an offer whose part is wrong is the bot's offer, and
 * not another file's. */
static gboolean
is_part(const gchar *word)
{
	const gchar *digits = word[0] == '-' ? word + 1 : word;

	if (digits[0] != '\0' && strspn(digits, "0123456789") == strlen(digits))
		return TRUE;
	if (strspn(digits, "0123456789.") == strlen(digits) && strpbrk(digits, "0123456789") != NULL)
		return TRUE;
	return g_hostname_is_ip_address(word) || (word[0] == '[' && strchr(word, ':') != NULL);
}

/* The parts of an offer: its address, its port and (%NULL when it is
 * missing) its size. */
static AxisIrcOfferState
judge(
	AxisIrcOffer *offer,
	const gchar  *address,
	const gchar  *port,
	const gchar  *size
){
	guint64 a;
	guint64 p;
	guint64 s;

	if (strcmp(port, "0") == 0)
		return AXIS_IRC_OFFER_PASSIVE;
	if (!plain_number(address, G_MAXUINT32, &a))
		return AXIS_IRC_OFFER_ADDRESS;
	if (!plain_number(port, AXIS_IRC_OFFER_MAX_PORT, &p) || p < AXIS_IRC_OFFER_MIN_PORT)
		return AXIS_IRC_OFFER_PORT;
	if (!plain_number(size, G_MAXINT64, &s) || s == 0)
		return AXIS_IRC_OFFER_SIZE;
	offer->address = (guint32)a;
	offer->port = (guint16)p;
	offer->size = (gint64)s;
	return AXIS_IRC_OFFER_GOOD;
}

/* The last word of @text, cut off it; %NULL when @text is one word. */
static gchar *
cut_last_word(gchar *text)
{
	gchar *at = strrchr(text, ' ');

	if (at == NULL)
		return NULL;
	*at = '\0';
	g_strchomp(text);
	return at + 1;
}

/* What @text, the parts after the name, says; @quoted when the name was in
 * quotation marks, so that nothing of @text is of the name.  Else @text
 * begins with the name, and what is no part is left in it. */
static AxisIrcOfferState
read_parts(
	AxisIrcOffer *offer,
	gchar        *text,
	gboolean      quoted
){
	gchar *parts[4] = { NULL, NULL, NULL, NULL };	/* the last first */
	guint n = 0;

	while (n < G_N_ELEMENTS(parts)) {
		gchar *space = strrchr(text, ' ');

		if (space == NULL || (!quoted && !is_part(space + 1)))
			break;
		parts[n++] = cut_last_word(text);
	}
	/* Passive DCC says four: an address, the port 0, a size, a token. */
	if (n == 4 && strcmp(parts[2], "0") == 0)
		return AXIS_IRC_OFFER_PASSIVE;
	if (n == 4 && !quoted) {
		/* The first of the four is a word of the name: put it back. */
		gchar *end = text + strlen(text);

		while (end < parts[3])
			*end++ = ' ';
		n = 3;
	}
	/* (A quoted name leaves @text empty.) */
	if (quoted && (n == 4 || text[0] != '\0'))
		return AXIS_IRC_OFFER_FORM;
	if (n == 3)
		return judge(offer, parts[2], parts[1], parts[0]);
	if (n == 2)
		return judge(offer, parts[1], parts[0], NULL);
	return AXIS_IRC_OFFER_FORM;
}

gboolean
axis_irc_offer_parse(
	const gchar  *text,
	AxisIrcOffer *offer
){
	gchar work[AXIS_IRC_LINE_MAX_BYTES + 1];
	AxisIrcCtcp ctcp;
	gchar *name;
	gsize i;

	g_return_val_if_fail(offer != NULL, FALSE);

	memset(offer, 0, sizeof(*offer));
	offer->state = AXIS_IRC_OFFER_FORM;
	if (!axis_irc_ctcp_parse(text, &ctcp) || strcmp(ctcp.command, "DCC") != 0 ||
	    ctcp.length >= AXIS_IRC_LINE_MAX_BYTES || ctcp.length < 5 || g_ascii_strncasecmp(ctcp.text, "SEND ", 5) != 0)
		return FALSE;
	for (i = 0; i < ctcp.length; i++) {
		if (g_ascii_iscntrl(ctcp.text[i]))
			return FALSE;
	}
	memcpy(work, ctcp.text + 5, ctcp.length - 5);
	work[ctcp.length - 5] = '\0';
	name = g_strstrip(work);
	if (name[0] == '"') {
		gchar *end = strrchr(++name, '"');

		if (end != NULL && end[1] == ' ') {
			*end = '\0';
			offer->state = read_parts(offer, end + 1, TRUE);
		} else if (end != NULL) {
			*end = '\0';
		}
	} else {
		offer->state = read_parts(offer, name, FALSE);
	}
	g_strlcpy(offer->name, g_strstrip(name), sizeof(offer->name));
	if (offer->name[0] == '\0')
		offer->state = AXIS_IRC_OFFER_FORM;
	if (offer->state != AXIS_IRC_OFFER_GOOD) {
		offer->address = 0;
		offer->port = 0;
		offer->size = 0;
	}
	return TRUE;
}

gchar *
axis_irc_offer_dup_address(const AxisIrcOffer *offer)
{
	guint32 a = offer->address;

	return g_strdup_printf("%u.%u.%u.%u", (guint)(a >> 24), (guint)(a >> 16) & 0xff, (guint)(a >> 8) & 0xff, (guint)a & 0xff);
}

const gchar *
axis_irc_offer_state_describe(AxisIrcOfferState state)
{
	switch (state) {
	case AXIS_IRC_OFFER_GOOD:
		return NULL;
	case AXIS_IRC_OFFER_PASSIVE:
		return "it was a passive offer, for which Axis would have to listen";
	case AXIS_IRC_OFFER_ADDRESS:
		return "its address is not a number of 32 bits, the only form that Axis takes";
	case AXIS_IRC_OFFER_PORT:
		return "its port is not from 1024 to 65535";
	case AXIS_IRC_OFFER_SIZE:
		return "it does not say how large the file is";
	case AXIS_IRC_OFFER_FORM:
	default:
		return "it has not the parts of an offer";
	}
}
