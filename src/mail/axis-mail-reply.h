/*
 * axis-mail-reply.h - an SMTP server's answer, read within bounds
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * For the mail client that sends books to a Kindle (add-books-module,
 * design.md, section 6c, "SMTP").  What a mail server answers is hostile
 * input.  No I/O and no state of its own: the reader is the caller's.
 * GLib and core/axis-http-blank.c only: linked into the fuzz target.
 *
 * An answer (RFC 5321, section 4.2) is one or more lines, each of at most
 * %AXIS_MAIL_REPLY_MAX_LINE bytes with its CR LF, each beginning with the
 * same three digits, the first from 2 to 5 and the second from 0 to 5, then
 * a hyphen on every line but the last, and a space or nothing on the last.
 * At most %AXIS_MAIL_REPLY_MAX_LINES lines.  Anything else (a line too long,
 * a LF without its CR, a CR without its LF, a NUL, another code on a later
 * line, a first digit of 0, 1 or 6 to 9, a second of 6 to 9, a line of no
 * code) is an answer that cannot be read, and the session ends: so every
 * code that Axis keeps is from 200 to 559 with a second digit from 0 to 5.
 *
 * Fuzz target: tests/fuzz/fuzz-mail-smtp-reply.c.
 */

#ifndef AXIS_MAIL_REPLY_H
#define AXIS_MAIL_REPLY_H

#include <glib.h>

G_BEGIN_DECLS

#define AXIS_MAIL_REPLY_MAX_LINE   1000	/* bytes of a line, with its CR LF */
#define AXIS_MAIL_REPLY_MAX_LINES  64
#define AXIS_MAIL_REPLY_MAX_TEXT   200	/* characters of the text that is kept */
#define AXIS_MAIL_STATUS_MAX       11	/* "5.123.123" and its NUL, with room */

/**
 * AxisMailReply:
 * @code: 200 to 559, with a second digit from 0 to 5
 * @status: the enhanced status code of the first line (RFC 3463), such as
 *   "5.7.9", when the first line has one whose first digit is @code's;
 *   else empty
 * @whole_text: (nullable): the first line's text after the code (and after
 *   @status), as one line of valid UTF-8 without control characters
 *   (axis_mail_clean_text()), NOT cut: of at most
 *   %AXIS_MAIL_REPLY_MAX_LINE characters (a byte that is not UTF-8 is one
 *   U+FFFD); %NULL when it has none.  A stranger's
 *   words, which may give back a secret of the session: never kept or shown
 *   as it is.  axis_mail_kept_text() makes what may be, with the secrets
 *   blanked out before the cut (a secret cut short is found whole no more)
 * @lines: (element-type utf8): each line's text after its code and its
 *   hyphen or space, as received but for any byte outside printable ASCII,
 *   which is a "?"; for the capabilities of EHLO
 */
typedef struct
{
	guint      code;
	gchar      status[AXIS_MAIL_STATUS_MAX + 1];
	gchar     *whole_text;	/* wiped when freed */
	GPtrArray *lines;
} AxisMailReply;

void
axis_mail_reply_free(AxisMailReply *reply);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisMailReply, axis_mail_reply_free)

/**
 * AxisMailReplyReader:
 *
 * The answer that is arriving: the caller's, zeroed before the first byte
 * of a session and after each answer.  Its members are for
 * axis_mail_reply_take() alone; axis_mail_reply_reader_clear() frees what
 * it holds.
 */
typedef struct
{
	gchar          line[AXIS_MAIL_REPLY_MAX_LINE + 1];
	gsize          length;	/* of @line */
	AxisMailReply *building;	/* (nullable) the lines read so far */
} AxisMailReplyReader;

void
axis_mail_reply_reader_clear(AxisMailReplyReader *reader);

/**
 * AxisMailReplyResult:
 * @AXIS_MAIL_REPLY_MORE: every byte was taken and the answer is not whole
 * @AXIS_MAIL_REPLY_DONE: an answer is whole; the bytes after it are not
 *   taken
 * @AXIS_MAIL_REPLY_BAD: the answer cannot be read: the session ends
 */
typedef enum
{
	AXIS_MAIL_REPLY_MORE,
	AXIS_MAIL_REPLY_DONE,
	AXIS_MAIL_REPLY_BAD
} AxisMailReplyResult;

/**
 * axis_mail_reply_take:
 * @bytes: what was received
 * @length: its bytes
 * @used: (out): how many of them were taken
 * @reply: (out) (transfer full): with %AXIS_MAIL_REPLY_DONE, the answer
 *
 * Takes what was received.  After %AXIS_MAIL_REPLY_DONE the reader is ready
 * for the next answer, and the bytes from @used on are the next answer's
 * (or, after the answer to STARTTLS, bytes injected before TLS).  After
 * %AXIS_MAIL_REPLY_BAD, @used is the bytes before the one that could not
 * be taken, and nothing more is read.
 */
AxisMailReplyResult
axis_mail_reply_take(
	AxisMailReplyReader  *reader,
	const guint8         *bytes,
	gsize                 length,
	gsize                *used,
	AxisMailReply       **reply
);

/**
 * AxisMailCapabilities:
 * @starttls: STARTTLS is offered
 * @auth_plain: AUTH PLAIN is offered
 * @auth_login: AUTH LOGIN is offered
 * @size_listed: SIZE is listed
 * @size: the number SIZE gives, 0 when it gives none, 0, or one that is
 *   not a number (RFC 1870, section 4: no limit announced); %G_MAXUINT64
 *   for a number past it
 *
 * What the answer to EHLO says that Axis reads.
 */
typedef struct
{
	gboolean starttls;
	gboolean auth_plain;
	gboolean auth_login;
	gboolean size_listed;
	guint64  size;
} AxisMailCapabilities;

/* Reads @reply, an answer to EHLO, into @caps.  The first line is the
 * server's greeting and names no capability. */
void
axis_mail_capabilities_read(
	const AxisMailReply  *reply,
	AxisMailCapabilities *caps
);

/* The mechanisms of AUTH that the answer lists, as one line of at most
 * 200 characters ("LOGIN PLAIN XOAUTH2"), or %NULL: for Check the server. */
gchar *
axis_mail_capabilities_auth_words(const AxisMailReply *reply);

/* Text of a stranger as one line that may be kept and shown: valid UTF-8,
 * every control character and every one that turns the direction of the
 * text a space, at most @max characters, trimmed; %NULL when nothing is
 * left. */
gchar *
axis_mail_clean_text(
	const gchar *text,
	gsize        length,
	guint        max
);

/* The bytes from which a part of a secret is blanked out too (design.md,
 * section 6c): a server that gives a password back cut short. */
#define AXIS_MAIL_SECRET_PART 8

/**
 * AxisMailSecret:
 * @text: what must not be kept: the password, the user name, the base64 of
 *   an AUTH line
 * @min_part: 0 for @text whole only; else each part of it of this many
 *   bytes or more as well (%AXIS_MAIL_SECRET_PART)
 */
typedef struct
{
	const gchar *text;
	gsize        min_part;
} AxisMailSecret;

/**
 * axis_mail_kept_text:
 * @text: (nullable): a stranger's words, uncut (#AxisMailReply.whole_text)
 * @secrets: (array length=n_secrets) (nullable): what must not be kept
 * @n_secrets: how many
 * @any_case: ASCII letters match in either case (words written in
 *   capitals, as the mechanisms of AUTH are)
 * @max: the characters kept
 *
 * Cleans @text whole (axis_mail_clean_text()), blanks out each secret and,
 * as its @min_part says, each part of it, and each secret as the cleaner
 * makes it, as "***" (axis_http_blank_secret()), again until nothing is
 * found, and only then cuts it to @max characters.  So no part of a secret
 * of its @min_part bytes or more is in what it returns, whatever the cut.
 * The copies it makes on the way are wiped.
 *
 * Returns: (transfer full) (nullable): what may be kept and shown, or
 *   %NULL when nothing is left
 */
gchar *
axis_mail_kept_text(
	const gchar          *text,
	const AxisMailSecret *secrets,
	guint                 n_secrets,
	gboolean              any_case,
	guint                 max
);

G_END_DECLS

#endif /* AXIS_MAIL_REPLY_H */
