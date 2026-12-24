/*
 * axis-mail-smtp.h - Axis's mail client: one session with one SMTP server,
 * over TLS always
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * add-books-module, design.md, section 6c, "SMTP" (RFC 5321, RFC 3207 for
 * STARTTLS, RFC 4954 for AUTH, RFC 1870 for SIZE, RFC 3463 for the enhanced
 * status codes).  It sends one message to one recipient, and nothing else:
 * Axis receives no mail.
 *
 *  1. Connect through the outbound binding, as mail
 *     (core/axis-outbound-connect.h), within the time of a connection.
 *  2. TLS: with %AXIS_MAIL_SECURITY_TLS the handshake comes first.  With
 *     %AXIS_MAIL_SECURITY_STARTTLS: the greeting, EHLO, STARTTLS required
 *     among the capabilities ("the mail server does not offer TLS"), its
 *     answer 220, no byte after that answer before the handshake (text
 *     injected before TLS), and after the handshake every capability
 *     forgotten and EHLO sent again.
 *  3. The certificate checked against the server's name as set, never its
 *     address; TLS 1.2 or later.  No switch skips either.
 *  4. EHLO [127.0.0.1]: an address literal that names nothing of the
 *     installation.
 *  5. The sign-in, only inside TLS and only when a user is set: AUTH PLAIN
 *     when offered, else AUTH LOGIN, else none ("the mail server offers no
 *     sign-in that Axis uses").  Of an answer to AUTH only the code and the
 *     enhanced status code are kept, never its text.
 *  6. SIZE: the number a server lists after TLS is its limit; SIZE with no
 *     number, SIZE 0, or no SIZE announce none.  MAIL FROM (with SIZE= when
 *     it is listed) and RCPT TO, one recipient always.
 *  7. DATA, and the message up to the CR LF of its last line.  Then nothing
 *     may have come from the server: an answer or a close before the end is
 *     a try that may pass, never the answer to the end.  The caller then
 *     decides whether the final line is sent.
 *  8. The final line, and its answer: 2xx sent; 4xx and 5xx failed, never
 *     tried again; anything else (a 3xx, an answer that cannot be read, no
 *     answer within its time, the connection lost) not known; not a byte of
 *     it written (something came from the server first, or the connection
 *     failed at once) not begun.  Neither the write nor the wait is cut
 *     short by any stop request: only by the time of the end.
 *  9. QUIT, whose answer decides nothing.
 *
 * Time limits, each for the whole of its step however the server sends or
 * takes its bytes (no read and no write is given its time again): a
 * connection with its TLS (30 seconds), each command with its answer and
 * the STARTTLS handshake (2 minutes), the final line with its answer (10
 * minutes), QUIT with its answer (10 seconds), and the whole session up to
 * the final line, the message included (30 minutes; Check the server gives
 * it 30 seconds, QUIT included).  Every read and write is one that does not
 * block, with a wait on the socket for what is left of its time.
 *
 * The password is read once, when the session begins, kept in memory that
 * is wiped when it is let go, and put only in the AUTH lines, inside TLS,
 * which are wiped once written.  Nothing here logs.  The text of a server's
 * answer that is kept, the mechanisms of AUTH and the certificate's subject
 * have the password and the AUTH lines' base64, whole and in each part of
 * %AXIS_MAIL_SECRET_PART bytes or more, and the user whole, blanked out of
 * them before they are cut (axis_mail_kept_text()).  No program is
 * started.
 *
 * Blocking: for a worker thread.  One session is one thread's.
 */

#ifndef AXIS_MAIL_SMTP_H
#define AXIS_MAIL_SMTP_H

#include <gio/gio.h>
#include <glib.h>

#include "mail/axis-mail-message.h"
#include "mail/axis-mail-reply.h"

G_BEGIN_DECLS

#define AXIS_MAIL_CONNECT_MS     30000
#define AXIS_MAIL_ANSWER_MS      (2 * 60 * 1000)
#define AXIS_MAIL_END_MS         (10 * 60 * 1000)
#define AXIS_MAIL_SESSION_MS     (30 * 60 * 1000)
#define AXIS_MAIL_QUIT_MS        10000
#define AXIS_MAIL_EHLO           "EHLO [127.0.0.1]"

#define AXIS_MAIL_ERROR (axis_mail_error_quark())

GQuark
axis_mail_error_quark(void);

/**
 * AxisMailError:
 * @AXIS_MAIL_ERROR_CONFIG: the settings are not ones that a session can
 *   begin with
 * @AXIS_MAIL_ERROR_BINDING: the outbound interface is down: nothing was
 *   tried (may pass)
 * @AXIS_MAIL_ERROR_CONNECT: no address of the server answered, or its name
 *   has none (may pass)
 * @AXIS_MAIL_ERROR_TIMEOUT: an answer did not come in time (may pass)
 * @AXIS_MAIL_ERROR_LOST: the connection was closed or lost (may pass)
 * @AXIS_MAIL_ERROR_UNREADABLE: an answer could not be read (may pass)
 * @AXIS_MAIL_ERROR_NO_TLS: STARTTLS is not offered, or not agreed to
 * @AXIS_MAIL_ERROR_TLS: TLS below 1.2, or no handshake
 * @AXIS_MAIL_ERROR_CERTIFICATE: the certificate did not verify for the name
 * @AXIS_MAIL_ERROR_INJECTED: bytes came after the answer to STARTTLS
 * @AXIS_MAIL_ERROR_NO_MECHANISM: a user is set and neither AUTH PLAIN nor
 *   AUTH LOGIN is offered
 * @AXIS_MAIL_ERROR_AUTH_REFUSED: the sign-in was refused
 * @AXIS_MAIL_ERROR_TEMPORARY: a 4xx before the end of the message (may pass)
 * @AXIS_MAIL_ERROR_SENDER_REFUSED: a 5xx to MAIL FROM
 * @AXIS_MAIL_ERROR_RECIPIENT_REFUSED: a 5xx to RCPT TO
 * @AXIS_MAIL_ERROR_REFUSED: another 5xx before the end of the message
 * @AXIS_MAIL_ERROR_TOO_LARGE: the message is larger than the server's SIZE
 *   (or its 552 to MAIL FROM)
 * @AXIS_MAIL_ERROR_CANCELLED: the caller's stop, before the end
 */
typedef enum
{
	AXIS_MAIL_ERROR_CONFIG,
	AXIS_MAIL_ERROR_BINDING,
	AXIS_MAIL_ERROR_CONNECT,
	AXIS_MAIL_ERROR_TIMEOUT,
	AXIS_MAIL_ERROR_LOST,
	AXIS_MAIL_ERROR_UNREADABLE,
	AXIS_MAIL_ERROR_NO_TLS,
	AXIS_MAIL_ERROR_TLS,
	AXIS_MAIL_ERROR_CERTIFICATE,
	AXIS_MAIL_ERROR_INJECTED,
	AXIS_MAIL_ERROR_NO_MECHANISM,
	AXIS_MAIL_ERROR_AUTH_REFUSED,
	AXIS_MAIL_ERROR_TEMPORARY,
	AXIS_MAIL_ERROR_SENDER_REFUSED,
	AXIS_MAIL_ERROR_RECIPIENT_REFUSED,
	AXIS_MAIL_ERROR_REFUSED,
	AXIS_MAIL_ERROR_TOO_LARGE,
	AXIS_MAIL_ERROR_CANCELLED
} AxisMailError;

/* The reason's code that a send keeps for @code ("no_tls"): lower-case
 * letters and "_", static. */
const gchar *
axis_mail_error_reason(gint code);

/* Whether a failure of @code before the end of the message may pass, and
 * is tried again. */
gboolean
axis_mail_error_may_pass(gint code);

/* Whether a failure of @code is the server's or its settings', which the
 * notice of the mail server names. */
gboolean
axis_mail_error_is_server(gint code);

/**
 * AxisMailSecurity:
 * @AXIS_MAIL_SECURITY_TLS: implicit TLS (port 465)
 * @AXIS_MAIL_SECURITY_STARTTLS: STARTTLS (port 587)
 */
typedef enum
{
	AXIS_MAIL_SECURITY_TLS,
	AXIS_MAIL_SECURITY_STARTTLS
} AxisMailSecurity;

/**
 * AxisMailSmtpConfig:
 * @host: the server's DNS name (axis_mail_domain_check() with one label at
 *   least): never an address
 * @port: its port
 * @security: how TLS begins
 * @user: (nullable): the user name; %NULL or empty for a relay that takes
 *   mail without a sign-in
 * @password: (nullable): its password, copied into memory that is wiped
 * @first: (nullable) (array zero-terminated=1): FOR TESTS: addresses to
 *   connect to before the name's (core/axis-outbound-connect.h)
 * @connect_ms, @answer_ms, @end_ms, @session_ms, @quit_ms: the time
 *   limits, 0 for the defaults above (tests make them short; Check the
 *   server gives the session 30 seconds)
 *
 * Zero it first.  It is copied.
 */
typedef struct
{
	const gchar        *host;
	guint16             port;
	AxisMailSecurity    security;
	const gchar        *user;
	const gchar        *password;
	const gchar *const *first;
	guint               connect_ms;
	guint               answer_ms;
	guint               end_ms;
	guint               session_ms;
	guint               quit_ms;
} AxisMailSmtpConfig;

/**
 * AxisMailSmtpFacts:
 * @tls_version: "TLS 1.2" or "TLS 1.3", once TLS is up
 * @certificate: (nullable): whom the server's certificate names, a
 *   stranger's words cleaned to one line
 * @size_listed: SIZE was listed after TLS
 * @size: its number, 0 for none
 * @auth: (nullable): the mechanisms of AUTH listed after TLS
 * @signed_in: a user was set and the sign-in was taken
 *
 * What a session found: for Check the server, and the SIZE a send keeps.
 */
typedef struct
{
	gchar    *tls_version;
	gchar    *certificate;
	gboolean  size_listed;
	guint64   size;
	gchar    *auth;
	gboolean  signed_in;
} AxisMailSmtpFacts;

/**
 * AxisMailAnswer:
 * @code: the last answer's code, 0 when none was read
 * @status: its enhanced status code, or empty
 * @text: (nullable): its text, cleaned, cut and blanked; never of an answer
 *   to AUTH
 *
 * The last answer of a session, which a failure is about.
 */
typedef struct
{
	guint  code;
	gchar  status[AXIS_MAIL_STATUS_MAX + 1];
	gchar *text;
} AxisMailAnswer;

typedef struct _AxisMailSmtp AxisMailSmtp;

AxisMailSmtp *
axis_mail_smtp_new(const AxisMailSmtpConfig *config);

/* Closes the connection without QUIT, and wipes the secrets. */
void
axis_mail_smtp_free(AxisMailSmtp *smtp);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisMailSmtp, axis_mail_smtp_free)

/**
 * axis_mail_smtp_open:
 * @cancellable: (nullable): the caller's stop
 *
 * Steps 1 to 5: connected, TLS up, greeted, signed in when a user is set.
 */
gboolean
axis_mail_smtp_open(
	AxisMailSmtp  *smtp,
	GCancellable  *cancellable,
	GError       **error
);

const AxisMailSmtpFacts *
axis_mail_smtp_get_facts(AxisMailSmtp *smtp);

const AxisMailAnswer *
axis_mail_smtp_get_answer(AxisMailSmtp *smtp);

/**
 * axis_mail_smtp_envelope:
 * @from: the address Axis sends from, which passed the address rule
 * @to: the device's address, which passed it too
 * @size: the message's size (axis_mail_message_size())
 * @limit: the limit when the server announces none (books.mail_max_bytes)
 *
 * Step 6: the size against the server's SIZE or @limit
 * (%AXIS_MAIL_ERROR_TOO_LARGE, "the mail server takes messages up to N
 * MB"), then MAIL FROM and RCPT TO.
 */
gboolean
axis_mail_smtp_envelope(
	AxisMailSmtp  *smtp,
	const gchar   *from,
	const gchar   *to,
	guint64        size,
	guint64        limit,
	GCancellable  *cancellable,
	GError       **error
);

/**
 * axis_mail_smtp_data:
 *
 * Step 7: DATA, its 354, and @message up to the CR LF that ends its last
 * line, flushed.  The final line is not written.
 */
gboolean
axis_mail_smtp_data(
	AxisMailSmtp           *smtp,
	const AxisMailMessage  *message,
	GCancellable           *cancellable,
	GError                **error
);

/**
 * AxisMailEnd:
 * @AXIS_MAIL_END_SENT: a 2xx: the server took the message
 * @AXIS_MAIL_END_FAILED: a 4xx or a 5xx: the server said it did not take it
 * @AXIS_MAIL_END_NOT_KNOWN: anything else
 * @AXIS_MAIL_END_NOT_BEGUN: not a byte of the final line was taken, for the
 *   server answered or closed the connection before it, or the connection
 *   failed at its first byte: the server saw no end, and the send may be
 *   tried again
 */
typedef enum
{
	AXIS_MAIL_END_SENT,
	AXIS_MAIL_END_FAILED,
	AXIS_MAIL_END_NOT_KNOWN,
	AXIS_MAIL_END_NOT_BEGUN
} AxisMailEnd;

/**
 * axis_mail_smtp_end:
 * @why: (out) (optional) (transfer full): with %AXIS_MAIL_END_NOT_KNOWN or
 *   %AXIS_MAIL_END_NOT_BEGUN, a reason's code ("no_answer", "lost",
 *   "unreadable", "not_an_end")
 *
 * Step 8: when nothing came from the server since the message, writes the
 * final line at once and waits for its answer, which
 * axis_mail_smtp_get_answer() then holds.  No cancellable: only the time of
 * the end, %AXIS_MAIL_END_MS for the write and the whole answer, ends the
 * wait.  Call it once, and only after axis_mail_smtp_data() succeeded.
 */
AxisMailEnd
axis_mail_smtp_end(
	AxisMailSmtp  *smtp,
	gchar        **why
);

/* Step 9, when the connection is still up: QUIT, within a short time; its
 * answer decides nothing.  Then the connection is closed. */
void
axis_mail_smtp_quit(AxisMailSmtp *smtp);

/* FOR TESTS: how many times the session wrote the final line. */
guint
axis_mail_smtp_get_test_ends(void);

G_END_DECLS

#endif /* AXIS_MAIL_SMTP_H */
