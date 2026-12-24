/*
 * axis-test-smtp.h - test support: a mail server of one session at a time
 * on loopback, in the test's own process, with TLS from the tests' own
 * certificate
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * It answers as a submission server does (RFC 5321, 3207, 4954, 1870) and
 * can be told to answer otherwise at each step: a hostile or a broken
 * server.  It records what it received: the commands, the AUTH lines (to
 * find the password where it must not be), whether TLS was up for each,
 * the bytes of each message between the answer to DATA and the final line,
 * and how many ends of data it saw.  Nothing is sent anywhere.
 *
 * Its certificate is tests/fixtures/compat/tls/cert.pem, for "localhost"
 * and 127.0.0.1, which the tests trust as their own authority: a client
 * that connects to it as "localhost" verifies it; as "mail.example.com",
 * whose name it does not hold, it does not.
 */

#ifndef AXIS_TEST_SMTP_H
#define AXIS_TEST_SMTP_H

#include <gio/gio.h>
#include <glib.h>

G_BEGIN_DECLS

#define AXIS_TEST_SMTP_CERTIFICATE "tests/fixtures/compat/tls/cert.pem"
#define AXIS_TEST_SMTP_KEY         "tests/fixtures/compat/tls/key.pem"
/* A certificate that no authority of the tests vouches for. */
#define AXIS_TEST_SMTP_OTHER_CERTIFICATE "tests/fixtures/irc/tls/other.pem"
#define AXIS_TEST_SMTP_OTHER_KEY         "tests/fixtures/irc/tls/other-key.pem"

/**
 * AxisTestSmtpMode:
 * @AXIS_TEST_SMTP_TLS: implicit TLS
 * @AXIS_TEST_SMTP_STARTTLS: STARTTLS offered and taken
 * @AXIS_TEST_SMTP_PLAIN: no TLS at all: STARTTLS is not offered
 */
typedef enum
{
	AXIS_TEST_SMTP_TLS,
	AXIS_TEST_SMTP_STARTTLS,
	AXIS_TEST_SMTP_PLAIN
} AxisTestSmtpMode;

/**
 * AxisTestSmtpStep:
 *
 * The answers that a script may write a byte at a time
 * (#AxisTestSmtpScript.dribble), as flags.
 */
typedef enum
{
	AXIS_TEST_SMTP_STEP_GREETING = 1 << 0,
	AXIS_TEST_SMTP_STEP_EHLO     = 1 << 1,
	AXIS_TEST_SMTP_STEP_MAIL     = 1 << 2,
	AXIS_TEST_SMTP_STEP_FINAL    = 1 << 3,
	AXIS_TEST_SMTP_STEP_QUIT     = 1 << 4
} AxisTestSmtpStep;

/**
 * AxisTestSmtpScript:
 *
 * How the server answers; zero means the usual answer.  Each answer is the
 * whole text it writes, CR LF included, so that a broken one can be given.
 */
typedef struct
{
	const gchar *greeting;	/* "220 localhost ESMTP\r\n" */
	const gchar *capabilities;	/* lines after the first of EHLO after TLS, "SIZE 1000\r\n..." form, each
					 * without its code: NULL for "SIZE 35000000", "AUTH PLAIN LOGIN" */
	const gchar *capabilities_before;	/* before TLS (STARTTLS mode): NULL for "STARTTLS" and
						 * "AUTH PLAIN LOGIN" */
	const gchar *starttls;	/* "220 ready\r\n" */
	const gchar *after_starttls;	/* bytes written right after the answer, before TLS */
	const gchar *auth;	/* the answer to the sign-in */
	const gchar *mail;	/* to MAIL FROM */
	const gchar *rcpt;	/* to RCPT TO */
	const gchar *data;	/* to DATA */
	const gchar *final;	/* to the end of the message */
	gboolean     final_close;	/* close at the end of the message instead of answering */
	gboolean     final_hold;	/* wait for axis_test_smtp_release() before answering the end */
	gboolean     final_silent;	/* never answer the end; close when stopped */
	gboolean     greet_silent;	/* never greet */
	gboolean     bare_lf_ends;	/* also take a bare LF "." LF in the data as its end (a lax server) */
	const gchar *quit;	/* to QUIT */
	guint        dribble;	/* AxisTestSmtpStep: these answers a byte at a time */
	guint        dribble_ms;	/* between the bytes */
	const gchar *data_early;	/* written right after the answer to DATA, before the message */
	guint        data_close_after;	/* close after this many lines of the message (0: never) */
	guint        data_read_ms;	/* wait this long after each read of the message: a slow server */
	guint        misbehave_sessions;	/* data_early and data_close_after in the first N sessions only
					 * (0: in all) */
	gboolean     starttls_silent;	/* after agreeing to STARTTLS, never begin the handshake */
} AxisTestSmtpScript;

typedef struct _AxisTestSmtp AxisTestSmtp;

/* A server on 127.0.0.1 with the tests' certificate, or with @certificate
 * and @key (nullable). */
AxisTestSmtp *
axis_test_smtp_new(
	AxisTestSmtpMode  mode,
	const gchar      *certificate,
	const gchar      *key
);

void
axis_test_smtp_free(AxisTestSmtp *server);

guint16
axis_test_smtp_port(AxisTestSmtp *server);

/* The script for the next sessions (copied). */
void
axis_test_smtp_set_script(
	AxisTestSmtp             *server,
	const AxisTestSmtpScript *script
);

/* Lets a held answer to the end go. */
void
axis_test_smtp_release(AxisTestSmtp *server);

/* Waits up to @ms for a session to hold at the end of its message. */
gboolean
axis_test_smtp_wait_held(
	AxisTestSmtp *server,
	guint         ms
);

/* Waits up to @ms for @n sessions to have ended. */
gboolean
axis_test_smtp_wait_sessions(
	AxisTestSmtp *server,
	guint         n,
	guint         ms
);

/* What it saw: the sessions begun and the ends of data. */
guint
axis_test_smtp_sessions(AxisTestSmtp *server);

guint
axis_test_smtp_ends(AxisTestSmtp *server);

/* Every line received from the client (but the data), in order, each with
 * "TLS " or "CLEAR " before it: ("CLEAR EHLO [127.0.0.1]"). */
GPtrArray *
axis_test_smtp_commands(AxisTestSmtp *server);

/* Every byte received outside TLS and inside it, the data included, as
 * one text: to look for a secret. */
gchar *
axis_test_smtp_everything(AxisTestSmtp *server);

/* The last message's bytes between the answer to DATA and the final line
 * (dot-stuffed as received), or %NULL. */
GBytes *
axis_test_smtp_last_data(AxisTestSmtp *server);

/* Whether a lax end (a bare LF, ".", a LF or CR LF) was in the data before
 * its real end. */
gboolean
axis_test_smtp_lax_end_seen(AxisTestSmtp *server);

/* Forgets what was seen. */
void
axis_test_smtp_reset(AxisTestSmtp *server);

G_END_DECLS

#endif /* AXIS_TEST_SMTP_H */
