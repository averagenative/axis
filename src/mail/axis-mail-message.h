/*
 * axis-mail-message.h - the one message Axis mails: a book for a Kindle
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * add-books-module, design.md, section 6c, "The message".  Every header is
 * Axis's own: a fixed subject, the sender's and the device's addresses
 * (which the address rule, axis-mail-address.h, has checked), the
 * Message-ID of the send, and one text part and one attachment.  The only
 * part of a header that a book gives is the attachment's file name, in two
 * forms that cannot hold a quote, a backslash, a semicolon, a CR or a LF:
 * a header cannot be added through a title, an author or an address.
 *
 * Every line ends with CR LF, and the builder writes no CR and no LF but in
 * such a pair (a builder that would is refused, as Axis's own fault): no
 * server finds the end of the data before the final line.  No line is longer
 * than 998 bytes.  The attachment is base64 in lines of 76 characters.
 *
 * No I/O but the write of axis_mail_message_write().
 */

#ifndef AXIS_MAIL_MESSAGE_H
#define AXIS_MAIL_MESSAGE_H

#include <gio/gio.h>
#include <glib.h>

G_BEGIN_DECLS

#define AXIS_MAIL_SUBJECT          "A book from Axis"
#define AXIS_MAIL_TEXT             "Sent by Axis."
#define AXIS_MAIL_BASE64_LINE      76	/* characters of a line of the attachment */
#define AXIS_MAIL_MAX_LINE         998	/* bytes of a line without its CR LF */
#define AXIS_MAIL_NAME_MAX_CHARS   120	/* of the file name, its extension included */
#define AXIS_MAIL_NAME_MAX_ASCII   60	/* of the ASCII name before its extension */
#define AXIS_MAIL_NAME_PART_BYTES  60	/* of one continuation of the UTF-8 name */
#define AXIS_MAIL_TOKEN_DIGITS     32	/* hexadecimal digits of a Message-ID's left part */

/* Bytes of headers that a message may have besides its attachment's lines,
 * at most: for the size shown before a send (2 KiB). */
#define AXIS_MAIL_HEAD_ALLOWANCE   2048

typedef struct _AxisMailMessage AxisMailMessage;

/**
 * AxisMailMessageSpec:
 * @from: the address Axis sends from, checked by axis_mail_address_check()
 * @to: the device's address, checked by it too
 * @token: the send's Message-ID token, %AXIS_MAIL_TOKEN_DIGITS hexadecimal
 *   digits in lower case
 * @file_name: the attachment's name as the book's file is named (any text;
 *   not valid UTF-8, or empty, is "book")
 * @content_type: "application/epub+zip" or "application/pdf"
 * @attachment: the copy's bytes
 * @date: (nullable): when, for the Date header; %NULL is now
 * @boundary: (nullable): for tests, the 32 hexadecimal digits of the
 *   boundary; %NULL draws them
 *
 * Zero it first.
 */
typedef struct
{
	const gchar *from;
	const gchar *to;
	const gchar *token;
	const gchar *file_name;
	const gchar *content_type;
	GBytes      *attachment;
	GDateTime   *date;
	const gchar *boundary;
} AxisMailMessageSpec;

/**
 * axis_mail_message_new:
 *
 * Builds the message.  Refused (%G_IO_ERROR_INVALID_ARGUMENT) when an
 * address does not pass the address rule, the token or the type is not
 * one, or, as Axis's own fault, a header line would hold a CR or a LF that
 * is not its end, or be longer than %AXIS_MAIL_MAX_LINE bytes.
 *
 * Returns: (transfer full) (nullable): the message
 */
AxisMailMessage *
axis_mail_message_new(
	const AxisMailMessageSpec  *spec,
	GError                    **error
);

void
axis_mail_message_free(AxisMailMessage *message);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisMailMessage, axis_mail_message_free)

/**
 * axis_mail_message_size:
 *
 * Returns: its size as RFC 1870 counts it: the bytes written after the
 *   answer to DATA, every CR LF included, before dot-stuffing and without
 *   the final line
 */
guint64
axis_mail_message_size(const AxisMailMessage *message);

/**
 * axis_mail_message_size_for:
 * @attachment_bytes: a file's size
 *
 * Returns: the size of a message with such an attachment: its base64 in
 *   lines of 76 and %AXIS_MAIL_HEAD_ALLOWANCE bytes of headers, which is
 *   never less than a message's own (for the book's page, before a send)
 */
guint64
axis_mail_message_size_for(guint64 attachment_bytes);

/**
 * AxisMailWriteFunc:
 * @bytes: what to write
 * @length: its bytes
 * @data: the caller's
 *
 * Writes all of @bytes, or fails: the mail client's, which holds every
 * write to the session's one deadline.
 */
typedef gboolean (*AxisMailWriteFunc)(
	const guint8  *bytes,
	gsize          length,
	gpointer       data,
	GError       **error
);

/**
 * axis_mail_message_write:
 * @write: writes each piece, in order
 *
 * Writes the message, dot-stuffed (RFC 5321, section 4.5.2), up to the CR
 * LF that ends its last line, in pieces of about 64 KiB.  The final line
 * is not written.
 */
gboolean
axis_mail_message_write(
	const AxisMailMessage  *message,
	AxisMailWriteFunc       write,
	gpointer                data,
	GCancellable           *cancellable,
	GError                **error
);

/* The message as it is, not dot-stuffed: for tests. */
GBytes *
axis_mail_message_bytes(const AxisMailMessage *message);

/**
 * axis_mail_file_names:
 * @name: (nullable): any text
 * @ascii: (out) (transfer full): the ASCII name: letters, digits, space,
 *   ".", "-", "_", "(" and ")", every other character "_", at most 60
 *   characters before the extension
 * @encoded: (out) (transfer full): the UTF-8 name, cut to 120 characters
 *   on a character boundary with its extension kept, every byte but a
 *   letter, a digit, ".", "-" and "_" percent-encoded
 *
 * The two forms of the attachment's file name (as Download makes them,
 * web/axis-web-preview.h).
 */
void
axis_mail_file_names(
	const gchar  *name,
	gchar       **ascii,
	gchar       **encoded
);

/**
 * axis_mail_date:
 *
 * Returns: (transfer full): @date as RFC 5322 writes it, in +0000, with the
 *   English names whatever the locale ("Wed, 23 Dec 2026 20:37:47 +0000")
 */
gchar *
axis_mail_date(GDateTime *date);

G_END_DECLS

#endif /* AXIS_MAIL_MESSAGE_H */
