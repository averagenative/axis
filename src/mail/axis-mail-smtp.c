/*
 * axis-mail-smtp.c - Axis's mail client (see axis-mail-smtp.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "mail/axis-mail-smtp.h"

#include <string.h>

#include "core/axis-http-blank.h"
#include "core/axis-outbound-connect.h"
#include "mail/axis-mail-address.h"
#include "web/axis-secret.h"

#define READ_CHUNK 4096

/* A secret that a kept text is blanked of (axis_mail_kept_text()): wiped. */
typedef struct
{
	gchar *text;
	gsize  min_part;
} Secret;

G_DEFINE_QUARK(axis-mail-error-quark, axis_mail_error)

static gint test_ends;	/* (atomic) */

struct _AxisMailSmtp
{
	AxisMailSmtpConfig  config;	/* its texts are the ones below */
	gchar              *host;
	gchar              *user;
	gchar              *password;	/* wiped when let go */
	gchar             **first;
	GIOStream          *stream;	/* the connection, or TLS on it */
	GSocketConnection  *base;	/* the TCP connection under it */
	guint8              in[READ_CHUNK];
	gsize               in_at;	/* what is not yet taken of @in */
	gsize               in_length;
	AxisMailReplyReader reader;
	AxisMailCapabilities caps;
	AxisMailSmtpFacts   facts;
	AxisMailAnswer      answer;
	GArray             *secrets;	/* of Secret: what is blanked out of a kept text */
	gint64              ends_us;	/* the session's one deadline, up to the final line */
	gboolean            tls;	/* TLS is up */
	gboolean            data_sent;	/* the message is written up to its end */
	gboolean            ended;	/* the final line was written */
	gboolean            broken;	/* nothing more may be written */
};

const gchar *
axis_mail_error_reason(gint code)
{
	switch (code) {
	case AXIS_MAIL_ERROR_CONFIG: return "mail_settings";
	case AXIS_MAIL_ERROR_BINDING: return "interface_down";
	case AXIS_MAIL_ERROR_CONNECT: return "no_connection";
	case AXIS_MAIL_ERROR_TIMEOUT: return "no_answer";
	case AXIS_MAIL_ERROR_LOST: return "lost";
	case AXIS_MAIL_ERROR_UNREADABLE: return "unreadable";
	case AXIS_MAIL_ERROR_NO_TLS: return "no_tls";
	case AXIS_MAIL_ERROR_TLS: return "tls_version";
	case AXIS_MAIL_ERROR_CERTIFICATE: return "certificate";
	case AXIS_MAIL_ERROR_INJECTED: return "injected";
	case AXIS_MAIL_ERROR_NO_MECHANISM: return "no_mechanism";
	case AXIS_MAIL_ERROR_AUTH_REFUSED: return "auth_refused";
	case AXIS_MAIL_ERROR_TEMPORARY: return "temporary";
	case AXIS_MAIL_ERROR_SENDER_REFUSED: return "sender_refused";
	case AXIS_MAIL_ERROR_RECIPIENT_REFUSED: return "recipient_refused";
	case AXIS_MAIL_ERROR_REFUSED: return "refused";
	case AXIS_MAIL_ERROR_TOO_LARGE: return "too_large";
	case AXIS_MAIL_ERROR_CANCELLED: return "cancelled";
	default: return "mail_error";
	}
}

gboolean
axis_mail_error_may_pass(gint code)
{
	return code == AXIS_MAIL_ERROR_BINDING || code == AXIS_MAIL_ERROR_CONNECT || code == AXIS_MAIL_ERROR_TIMEOUT ||
		code == AXIS_MAIL_ERROR_LOST || code == AXIS_MAIL_ERROR_UNREADABLE || code == AXIS_MAIL_ERROR_TEMPORARY;
}

gboolean
axis_mail_error_is_server(gint code)
{
	return code == AXIS_MAIL_ERROR_CONFIG || code == AXIS_MAIL_ERROR_NO_TLS || code == AXIS_MAIL_ERROR_TLS ||
		code == AXIS_MAIL_ERROR_CERTIFICATE || code == AXIS_MAIL_ERROR_NO_MECHANISM ||
		code == AXIS_MAIL_ERROR_AUTH_REFUSED || code == AXIS_MAIL_ERROR_SENDER_REFUSED;
}

guint
axis_mail_smtp_get_test_ends(void)
{
	return (guint)g_atomic_int_get(&test_ends);
}

static void
secret_clear(gpointer data)
{
	Secret *secret = data;

	axis_secret_free(secret->text);
	secret->text = NULL;
}

/* @text, a copy of it, as a secret; parts of @min_part bytes too. */
static void
secret_add(
	AxisMailSmtp *smtp,
	const gchar  *text,
	gsize         min_part
){
	Secret secret;

	secret.text = g_strdup(text);
	secret.min_part = min_part;
	g_array_append_val(smtp->secrets, secret);
}

/* @text as it may be kept and shown: the session's secrets blanked out of
 * it before the cut to @max characters. */
static gchar *
kept_of(
	AxisMailSmtp *smtp,
	const gchar  *text,
	gboolean      any_case,
	guint         max
){
	AxisMailSecret *view = g_new0(AxisMailSecret, smtp->secrets->len + 1);
	gchar *kept;
	guint i;

	for (i = 0; i < smtp->secrets->len; i++) {
		view[i].text = g_array_index(smtp->secrets, Secret, i).text;
		view[i].min_part = g_array_index(smtp->secrets, Secret, i).min_part;
	}
	kept = axis_mail_kept_text(text, view, smtp->secrets->len, any_case, max);
	g_free(view);
	return kept;
}

AxisMailSmtp *
axis_mail_smtp_new(const AxisMailSmtpConfig *config)
{
	AxisMailSmtp *smtp = g_new0(AxisMailSmtp, 1);

	smtp->config = *config;
	smtp->host = g_strdup(config->host);
	smtp->user = config->user != NULL && config->user[0] != '\0' ? g_strdup(config->user) : NULL;
	smtp->password = g_strdup(config->password != NULL ? config->password : "");
	smtp->first = g_strdupv((gchar **)config->first);
	smtp->config.host = smtp->host;
	smtp->config.user = smtp->user;
	smtp->config.password = NULL;
	smtp->config.first = (const gchar *const *)smtp->first;
	if (smtp->config.connect_ms == 0)
		smtp->config.connect_ms = AXIS_MAIL_CONNECT_MS;
	if (smtp->config.answer_ms == 0)
		smtp->config.answer_ms = AXIS_MAIL_ANSWER_MS;
	if (smtp->config.end_ms == 0)
		smtp->config.end_ms = AXIS_MAIL_END_MS;
	if (smtp->config.session_ms == 0)
		smtp->config.session_ms = AXIS_MAIL_SESSION_MS;
	if (smtp->config.quit_ms == 0)
		smtp->config.quit_ms = AXIS_MAIL_QUIT_MS;
	smtp->secrets = g_array_new(FALSE, TRUE, sizeof(Secret));
	g_array_set_clear_func(smtp->secrets, secret_clear);
	/* The password whole and in each part of 8 bytes or more; the user name,
	 * which is no secret of its own, whole. */
	if (smtp->password[0] != '\0')
		secret_add(smtp, smtp->password, AXIS_MAIL_SECRET_PART);
	if (smtp->user != NULL)
		secret_add(smtp, smtp->user, 0);
	return smtp;
}

static void
close_now(AxisMailSmtp *smtp)
{
	if (smtp->base != NULL)
		(void)g_socket_close(g_socket_connection_get_socket(smtp->base), NULL);
	g_clear_object(&smtp->stream);
	g_clear_object(&smtp->base);
	smtp->broken = TRUE;
}

void
axis_mail_smtp_free(AxisMailSmtp *smtp)
{
	if (smtp == NULL)
		return;
	close_now(smtp);
	g_free(smtp->host);
	g_free(smtp->user);
	axis_secret_free(smtp->password);
	g_strfreev(smtp->first);
	axis_mail_reply_reader_clear(&smtp->reader);
	memset(smtp->in, 0, sizeof(smtp->in));
	g_free(smtp->facts.tls_version);
	g_free(smtp->facts.certificate);
	g_free(smtp->facts.auth);
	g_free(smtp->answer.text);
	g_array_unref(smtp->secrets);
	g_free(smtp);
}

const AxisMailSmtpFacts *
axis_mail_smtp_get_facts(AxisMailSmtp *smtp)
{
	return &smtp->facts;
}

const AxisMailAnswer *
axis_mail_smtp_get_answer(AxisMailSmtp *smtp)
{
	return &smtp->answer;
}

/* ── Failing ────────────────────────────────────────────────────── */

static gboolean
fail(
	AxisMailSmtp  *smtp,
	GError       **error,
	AxisMailError  code,
	const gchar   *format,
	...
) G_GNUC_PRINTF(4, 5);

/* Ends the session: nothing more is written.  Always %FALSE. */
static gboolean
fail(
	AxisMailSmtp  *smtp,
	GError       **error,
	AxisMailError  code,
	const gchar   *format,
	...
){
	va_list args;

	close_now(smtp);
	va_start(args, format);
	if (error != NULL && *error == NULL)
		*error = g_error_new_valist(AXIS_MAIL_ERROR, (gint)code, format, args);
	va_end(args);
	return FALSE;
}

/* A failure of I/O, as the session's: the caller's stop, the time, or the
 * connection lost. */
static gboolean
fail_io(
	AxisMailSmtp  *smtp,
	GCancellable  *cancellable,
	const GError  *io,
	GError       **error
){
	if (g_cancellable_is_cancelled(cancellable))
		return fail(smtp, error, AXIS_MAIL_ERROR_CANCELLED, "cancelled");
	if (io != NULL && g_error_matches(io, G_IO_ERROR, G_IO_ERROR_TIMED_OUT))
		return fail(smtp, error, AXIS_MAIL_ERROR_TIMEOUT, "the mail server did not answer in time");
	return fail(smtp, error, AXIS_MAIL_ERROR_LOST, "the connection to the mail server was lost");
}

/* ── Time ───────────────────────────────────────────────────────── */

/* A deadline @ms from now, and never past the session's own unless
 * @own_time (the end's answer, and QUIT's after it). */
static gint64
deadline_in(
	AxisMailSmtp *smtp,
	guint         ms,
	gboolean      own_time
){
	gint64 at = g_get_monotonic_time() + (gint64)ms * 1000;

	return own_time ? at : MIN(at, smtp->ends_us);
}

/* The milliseconds left until @deadline_us, at least 1. */
static guint
ms_left(gint64 deadline_us)
{
	gint64 left = (deadline_us - g_get_monotonic_time() + 999) / 1000;

	return (guint)CLAMP(left, 1, (gint64)G_MAXUINT);
}

/* Waits for @condition on the connection's socket until @deadline_us. */
static gboolean
wait_for(
	AxisMailSmtp  *smtp,
	GIOCondition   condition,
	gint64         deadline_us,
	GCancellable  *cancellable,
	GError       **error
){
	gint64 left = deadline_us - g_get_monotonic_time();

	if (left <= 0) {
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT, "no answer in time");
		return FALSE;
	}
	return g_socket_condition_timed_wait(g_socket_connection_get_socket(smtp->base), condition, left, cancellable,
		error);
}

/* ── Reading and writing, each against one deadline ──────────────── */

/* Reads what has come into @in, waiting until @deadline_us at most: its
 * bytes, 0 at the end, -1 with @error. */
static gssize
read_some(
	AxisMailSmtp  *smtp,
	gint64         deadline_us,
	GCancellable  *cancellable,
	GError       **error
){
	GPollableInputStream *in = G_POLLABLE_INPUT_STREAM(g_io_stream_get_input_stream(smtp->stream));

	for (;;) {
		g_autoptr(GError) local = NULL;
		gssize n;

		if (g_cancellable_set_error_if_cancelled(cancellable, error))
			return -1;
		n = g_pollable_input_stream_read_nonblocking(in, smtp->in, sizeof(smtp->in), cancellable, &local);
		if (n >= 0)
			return n;
		if (!g_error_matches(local, G_IO_ERROR, G_IO_ERROR_WOULD_BLOCK)) {
			g_propagate_error(error, g_steal_pointer(&local));
			return -1;
		}
		if (!wait_for(smtp, G_IO_IN, deadline_us, cancellable, error))
			return -1;
	}
}

/* Writes all of @bytes by @deadline_us; *@written how many were taken. */
static gboolean
write_by(
	AxisMailSmtp  *smtp,
	const guint8  *bytes,
	gsize          length,
	gint64         deadline_us,
	GCancellable  *cancellable,
	gsize         *written,
	GError       **error
){
	GPollableOutputStream *out = G_POLLABLE_OUTPUT_STREAM(g_io_stream_get_output_stream(smtp->stream));
	gsize at = 0;

	if (written != NULL)
		*written = 0;
	while (at < length) {
		g_autoptr(GError) local = NULL;
		gssize n;

		if (g_cancellable_set_error_if_cancelled(cancellable, error))
			return FALSE;
		if (g_get_monotonic_time() >= deadline_us) {
			g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT, "not written in time");
			return FALSE;
		}
		n = g_pollable_output_stream_write_nonblocking(out, bytes + at, length - at, cancellable, &local);
		if (n > 0) {
			at += (gsize)n;
			if (written != NULL)
				*written = at;
			continue;
		}
		if (n < 0 && !g_error_matches(local, G_IO_ERROR, G_IO_ERROR_WOULD_BLOCK)) {
			g_propagate_error(error, g_steal_pointer(&local));
			return FALSE;
		}
		if (!wait_for(smtp, G_IO_OUT, deadline_us, cancellable, error))
			return FALSE;
	}
	return TRUE;
}

/* ── Answers ────────────────────────────────────────────────────── */

static void
keep_answer(
	AxisMailSmtp        *smtp,
	const AxisMailReply *reply,
	gboolean             of_auth
){
	smtp->answer.code = reply->code;
	g_strlcpy(smtp->answer.status, reply->status, sizeof(smtp->answer.status));
	g_clear_pointer(&smtp->answer.text, g_free);
	if (!of_auth)
		smtp->answer.text = kept_of(smtp, reply->whole_text, FALSE, AXIS_MAIL_REPLY_MAX_TEXT);
}

/**
 * read_answer:
 * @deadline_us: the time of the whole answer, however its bytes come
 * @cancellable: (nullable)
 * @of_auth: an answer to AUTH: only its codes are kept
 *
 * Returns: (transfer full) (nullable): the next answer, or %NULL with the
 *   session ended
 */
static AxisMailReply *
read_answer(
	AxisMailSmtp  *smtp,
	gint64         deadline_us,
	GCancellable  *cancellable,
	gboolean       of_auth,
	GError       **error
){
	if (smtp->stream == NULL) {
		fail(smtp, error, AXIS_MAIL_ERROR_LOST, "the connection to the mail server was lost");
		return NULL;
	}
	for (;;) {
		AxisMailReply *reply = NULL;
		g_autoptr(GError) io = NULL;
		gsize used = 0;
		gssize n;

		if (smtp->in_at < smtp->in_length) {
			AxisMailReplyResult result = axis_mail_reply_take(&smtp->reader, smtp->in + smtp->in_at,
				smtp->in_length - smtp->in_at, &used, &reply);

			smtp->in_at += used;
			if (result == AXIS_MAIL_REPLY_BAD) {
				fail(smtp, error, AXIS_MAIL_ERROR_UNREADABLE, "the mail server's answer could not be read");
				return NULL;
			}
			if (result == AXIS_MAIL_REPLY_DONE) {
				keep_answer(smtp, reply, of_auth);
				return reply;
			}
		}
		/* The answer's whole time, not each read's: an answer a byte at a
		 * time is not given more. */
		if (g_get_monotonic_time() >= deadline_us) {
			fail(smtp, error, AXIS_MAIL_ERROR_TIMEOUT, "the mail server did not answer in time");
			return NULL;
		}
		memset(smtp->in, 0, sizeof(smtp->in));
		smtp->in_at = 0;
		smtp->in_length = 0;
		n = read_some(smtp, deadline_us, cancellable, &io);
		if (n < 0) {
			fail_io(smtp, cancellable, io, error);
			return NULL;
		}
		if (n == 0) {
			fail(smtp, error, AXIS_MAIL_ERROR_LOST, "the mail server closed the connection");
			return NULL;
		}
		smtp->in_length = (gsize)n;
	}
}

/* Writes @line and its CR LF by @deadline_us.  The line is the caller's to
 * wipe. */
static gboolean
write_line(
	AxisMailSmtp  *smtp,
	const gchar   *line,
	gint64         deadline_us,
	GCancellable  *cancellable,
	GError       **error
){
	g_autoptr(GError) io = NULL;
	gsize n = strlen(line);
	gchar *bytes;
	gboolean ok;

	if (smtp->stream == NULL || smtp->broken)
		return fail(smtp, error, AXIS_MAIL_ERROR_LOST, "the connection to the mail server was lost");
	/* (Nothing Axis writes holds a CR or a LF of its own.) */
	if (strpbrk(line, "\r\n") != NULL || n > AXIS_MAIL_MAX_LINE)
		return fail(smtp, error, AXIS_MAIL_ERROR_CONFIG, "a command would hold a line break (Axis's fault)");
	bytes = g_malloc(n + 2);
	memcpy(bytes, line, n);
	bytes[n] = '\r';
	bytes[n + 1] = '\n';
	ok = write_by(smtp, (const guint8 *)bytes, n + 2, deadline_us, cancellable, NULL, &io);
	memset(bytes, 0, n + 2);
	g_free(bytes);
	if (!ok)
		return fail_io(smtp, cancellable, io, error);
	return TRUE;
}

/* A command and its answer, within one answer's time (and the session's).
 * (nullable) with the session ended. */
static AxisMailReply *
command(
	AxisMailSmtp  *smtp,
	const gchar   *line,
	GCancellable  *cancellable,
	gboolean       of_auth,
	GError       **error
){
	gint64 deadline = deadline_in(smtp, smtp->config.answer_ms, FALSE);

	if (!write_line(smtp, line, deadline, cancellable, error))
		return NULL;
	return read_answer(smtp, deadline, cancellable, of_auth, error);
}

/* Whether nothing came from the server since its last answer: a byte, or
 * its close, before the end of the message is not the answer to the end.
 * Else the session ends, with an answer that does not fit or the
 * connection lost: both a try that may pass, for nothing was ended. */
static gboolean
nothing_waiting(
	AxisMailSmtp  *smtp,
	GError       **error
){
	g_autoptr(GError) io = NULL;
	gssize n;

	if (smtp->stream == NULL || smtp->broken)
		return fail(smtp, error, AXIS_MAIL_ERROR_LOST, "the connection to the mail server was lost");
	if (smtp->in_at < smtp->in_length)
		return fail(smtp, error, AXIS_MAIL_ERROR_UNREADABLE, "the mail server answered before the end of the message");
	n = g_pollable_input_stream_read_nonblocking(G_POLLABLE_INPUT_STREAM(g_io_stream_get_input_stream(smtp->stream)),
		smtp->in, sizeof(smtp->in), NULL, &io);
	if (n < 0 && g_error_matches(io, G_IO_ERROR, G_IO_ERROR_WOULD_BLOCK))
		return TRUE;
	memset(smtp->in, 0, sizeof(smtp->in));
	if (n > 0)
		return fail(smtp, error, AXIS_MAIL_ERROR_UNREADABLE, "the mail server answered before the end of the message");
	return fail(smtp, error, AXIS_MAIL_ERROR_LOST, "the mail server closed the connection before the end of the "
		"message");
}

/* An answer that is not @want's class: the session ends with the right
 * error.  @refused is the error of a 5xx. */
static gboolean
refusal(
	AxisMailSmtp        *smtp,
	const AxisMailReply *reply,
	AxisMailError        refused,
	const gchar         *what,
	GError             **error
){
	if (reply->code >= 400 && reply->code < 500)
		return fail(smtp, error, AXIS_MAIL_ERROR_TEMPORARY, "the mail server said to try later (%u)", reply->code);
	if (reply->code >= 500)
		return fail(smtp, error, refused, "%s (%u)", what, reply->code);
	return fail(smtp, error, AXIS_MAIL_ERROR_UNREADABLE, "the mail server's answer does not fit (%u)", reply->code);
}

/* ── The session ────────────────────────────────────────────────── */

static gboolean
ehlo(
	AxisMailSmtp  *smtp,
	GCancellable  *cancellable,
	GError       **error
){
	g_autoptr(AxisMailReply) reply = command(smtp, AXIS_MAIL_EHLO, cancellable, FALSE, error);

	if (reply == NULL)
		return FALSE;
	if (reply->code != 250)
		return refusal(smtp, reply, AXIS_MAIL_ERROR_REFUSED, "the mail server refused the greeting", error);
	axis_mail_capabilities_read(reply, &smtp->caps);
	if (smtp->tls) {
		g_autofree gchar *words = axis_mail_capabilities_auth_words(reply);

		/* (In capitals: a password given back among them is found so too.) */
		g_free(smtp->facts.auth);
		smtp->facts.auth = kept_of(smtp, words, TRUE, AXIS_MAIL_REPLY_MAX_TEXT);
		smtp->facts.size_listed = smtp->caps.size_listed;
		smtp->facts.size = smtp->caps.size;
	}
	return TRUE;
}

static void
note_tls(
	AxisMailSmtp       *smtp,
	AxisOutboundServer *server
){
	GTlsProtocolVersion version = g_tls_connection_get_protocol_version(G_TLS_CONNECTION(smtp->stream));

	smtp->tls = TRUE;
	g_free(smtp->facts.tls_version);
	smtp->facts.tls_version = g_strdup(version == G_TLS_PROTOCOL_VERSION_TLS_1_3 ? "TLS 1.3" : "TLS 1.2");
	g_free(smtp->facts.certificate);
	smtp->facts.certificate = server != NULL ? kept_of(smtp, server->subject, TRUE, G_MAXUINT) : NULL;
}

static gboolean
connect_error(
	AxisMailSmtp  *smtp,
	const GError  *local,
	GError       **error
){
	if (g_error_matches(local, AXIS_OUTBOUND_CONNECT_ERROR, AXIS_OUTBOUND_CONNECT_ERROR_CANCELLED))
		return fail(smtp, error, AXIS_MAIL_ERROR_CANCELLED, "cancelled");
	if (g_error_matches(local, AXIS_OUTBOUND_CONNECT_ERROR, AXIS_OUTBOUND_CONNECT_ERROR_BINDING))
		return fail(smtp, error, AXIS_MAIL_ERROR_BINDING, "the outbound interface is down: nothing was sent");
	if (g_error_matches(local, AXIS_OUTBOUND_CONNECT_ERROR, AXIS_OUTBOUND_CONNECT_ERROR_CERTIFICATE))
		return fail(smtp, error, AXIS_MAIL_ERROR_CERTIFICATE,
			"the mail server's certificate is not valid for %s, or no authority this server trusts signed it; nothing "
			"was sent", smtp->host);
	if (g_error_matches(local, AXIS_OUTBOUND_CONNECT_ERROR, AXIS_OUTBOUND_CONNECT_ERROR_TLS))
		return fail(smtp, error, AXIS_MAIL_ERROR_TLS,
			"the mail server offers no TLS of version 1.2 or later, or the secure connection failed; nothing was "
			"sent");
	if (g_error_matches(local, AXIS_OUTBOUND_CONNECT_ERROR, AXIS_OUTBOUND_CONNECT_ERROR_TIMEOUT))
		return fail(smtp, error, AXIS_MAIL_ERROR_TIMEOUT, "the mail server did not answer in time");
	if (g_error_matches(local, AXIS_OUTBOUND_CONNECT_ERROR, AXIS_OUTBOUND_CONNECT_ERROR_CONFIG))
		return fail(smtp, error, AXIS_MAIL_ERROR_CONFIG, "the mail server's name or port is not one");
	return fail(smtp, error, AXIS_MAIL_ERROR_CONNECT, "Axis could not connect to the mail server %s", smtp->host);
}

/* The TCP connection under the session's stream.  Every read and write is
 * one that does not block, held to a deadline of its own: the socket has no
 * time of its own.  Whether the streams can be so read and written. */
static gboolean
take_stream(
	AxisMailSmtp *smtp,
	GIOStream    *stream
){
	GIOStream *base = stream;
	GInputStream *in;
	GOutputStream *out;

	g_clear_object(&smtp->stream);
	smtp->stream = stream;
	if (G_IS_TLS_CONNECTION(stream))
		g_object_get(stream, "base-io-stream", &base, NULL);
	else
		g_object_ref(base);
	g_clear_object(&smtp->base);
	smtp->base = G_SOCKET_CONNECTION(base);
	g_socket_set_timeout(g_socket_connection_get_socket(smtp->base), 0);
	in = g_io_stream_get_input_stream(stream);
	out = g_io_stream_get_output_stream(stream);
	return G_IS_POLLABLE_INPUT_STREAM(in) && g_pollable_input_stream_can_poll(G_POLLABLE_INPUT_STREAM(in)) &&
		G_IS_POLLABLE_OUTPUT_STREAM(out) && g_pollable_output_stream_can_poll(G_POLLABLE_OUTPUT_STREAM(out));
}

/* Step 2 for STARTTLS, after the greeting: TLS begun on the open
 * connection. */
static gboolean
start_tls(
	AxisMailSmtp       *smtp,
	AxisOutboundServer *server,
	GCancellable       *cancellable,
	GError            **error
){
	g_autoptr(AxisMailReply) reply = NULL;
	g_autoptr(GError) local = NULL;
	GSocket *socket;
	GIOStream *tls;

	if (!ehlo(smtp, cancellable, error))
		return FALSE;
	if (!smtp->caps.starttls)
		return fail(smtp, error, AXIS_MAIL_ERROR_NO_TLS,
			"the mail server does not offer TLS, and Axis sends mail only over TLS");
	reply = command(smtp, "STARTTLS", cancellable, FALSE, error);
	if (reply == NULL)
		return FALSE;
	if (reply->code != 220)
		return fail(smtp, error, AXIS_MAIL_ERROR_NO_TLS,
			"the mail server did not agree to begin TLS (%u), and Axis sends mail only over TLS", reply->code);
	/* Not a byte before the handshake: text injected by someone in the path
	 * would be read as the server's after it. */
	socket = g_socket_connection_get_socket(smtp->base);
	if (smtp->in_at < smtp->in_length || g_socket_get_available_bytes(socket) > 0)
		return fail(smtp, error, AXIS_MAIL_ERROR_INJECTED,
			"the mail server sent more right after agreeing to TLS, before TLS began: someone may be in the way; "
			"nothing was sent");
	/* The handshake within one answer's time, and the session's. */
	if (g_get_monotonic_time() >= smtp->ends_us)
		return fail(smtp, error, AXIS_MAIL_ERROR_TIMEOUT, "the mail server did not answer in time");
	tls = axis_outbound_start_tls(smtp->stream, smtp->host, smtp->config.port, "the mail server", server,
		ms_left(deadline_in(smtp, smtp->config.answer_ms, FALSE)), cancellable, &local);
	if (tls == NULL)
		return connect_error(smtp, local, error);
	if (!take_stream(smtp, tls))
		return fail(smtp, error, AXIS_MAIL_ERROR_CONNECT, "the secure connection cannot be read within a time "
			"(Axis's fault)");
	axis_mail_reply_reader_clear(&smtp->reader);
	memset(&smtp->caps, 0, sizeof(smtp->caps));
	note_tls(smtp, server);
	return TRUE;
}

/* The base64 of @text, kept as a secret to blank. */
static gchar *
secret_base64(
	AxisMailSmtp *smtp,
	const guint8 *bytes,
	gsize         length
){
	gchar *encoded = g_base64_encode(bytes, length);

	/* (Whole and in parts: a part of it is a part of the password.) */
	secret_add(smtp, encoded, AXIS_MAIL_SECRET_PART);
	return encoded;
}

static gboolean
auth_answer(
	AxisMailSmtp  *smtp,
	AxisMailReply *reply,
	GError       **error
){
	if (reply->code == 235)
		return TRUE;
	if (reply->code >= 400 && reply->code < 500)
		return fail(smtp, error, AXIS_MAIL_ERROR_TEMPORARY, "the mail server could not take the sign-in now (%u)",
			reply->code);
	return fail(smtp, error, AXIS_MAIL_ERROR_AUTH_REFUSED, "the mail server refused the sign-in (%u%s%s)", reply->code,
		reply->status[0] != '\0' ? " " : "", reply->status);
}

/* Step 5. */
static gboolean
sign_in(
	AxisMailSmtp  *smtp,
	GCancellable  *cancellable,
	GError       **error
){
	g_autoptr(AxisMailReply) reply = NULL;

	if (smtp->user == NULL)
		return TRUE;
	/* (Never outside TLS: there is no way here to get to this without it.) */
	if (!smtp->tls)
		return fail(smtp, error, AXIS_MAIL_ERROR_NO_TLS, "the mail server does not offer TLS, and Axis sends mail "
			"only over TLS");
	if (smtp->caps.auth_plain) {
		gsize nu = strlen(smtp->user);
		gsize np = strlen(smtp->password);
		guint8 *plain = g_malloc(nu + np + 2);
		g_autofree gchar *encoded = NULL;
		gchar *line;

		plain[0] = '\0';
		memcpy(plain + 1, smtp->user, nu);
		plain[nu + 1] = '\0';
		memcpy(plain + nu + 2, smtp->password, np);
		encoded = secret_base64(smtp, plain, nu + np + 2);
		memset(plain, 0, nu + np + 2);
		g_free(plain);
		line = g_strconcat("AUTH PLAIN ", encoded, NULL);
		memset(encoded, 0, strlen(encoded));
		reply = command(smtp, line, cancellable, TRUE, error);
		memset(line, 0, strlen(line));
		g_free(line);
	} else if (smtp->caps.auth_login) {
		gchar *user64;
		gchar *pass64;

		reply = command(smtp, "AUTH LOGIN", cancellable, TRUE, error);
		if (reply == NULL)
			return FALSE;
		if (reply->code != 334)
			return auth_answer(smtp, reply, error);
		g_clear_pointer(&reply, axis_mail_reply_free);
		user64 = secret_base64(smtp, (const guint8 *)smtp->user, strlen(smtp->user));
		reply = command(smtp, user64, cancellable, TRUE, error);
		memset(user64, 0, strlen(user64));
		g_free(user64);
		if (reply == NULL)
			return FALSE;
		if (reply->code != 334)
			return auth_answer(smtp, reply, error);
		g_clear_pointer(&reply, axis_mail_reply_free);
		pass64 = secret_base64(smtp, (const guint8 *)smtp->password, strlen(smtp->password));
		reply = command(smtp, pass64, cancellable, TRUE, error);
		memset(pass64, 0, strlen(pass64));
		g_free(pass64);
	} else {
		return fail(smtp, error, AXIS_MAIL_ERROR_NO_MECHANISM, "the mail server offers no sign-in that Axis uses "
			"(AUTH PLAIN or AUTH LOGIN)");
	}
	if (reply == NULL)
		return FALSE;
	if (!auth_answer(smtp, reply, error))
		return FALSE;
	smtp->facts.signed_in = TRUE;
	return TRUE;
}

gboolean
axis_mail_smtp_open(
	AxisMailSmtp  *smtp,
	GCancellable  *cancellable,
	GError       **error
){
	g_autoptr(AxisOutboundServer) server = NULL;
	g_autoptr(GError) local = NULL;
	g_autoptr(AxisMailReply) greeting = NULL;
	g_autofree gchar *name = axis_mail_domain_check(smtp->host, 1, NULL);
	AxisOutboundConnectConfig config;
	GIOStream *stream;

	if (name == NULL || smtp->config.port == 0)
		return fail(smtp, error, AXIS_MAIL_ERROR_CONFIG, "the mail server is not set as a name and a port");
	smtp->ends_us = g_get_monotonic_time() + (gint64)smtp->config.session_ms * 1000;
	memset(&config, 0, sizeof(config));
	config.host = smtp->host;
	config.port = smtp->config.port;
	config.peer = "the mail server";
	config.traffic = AXIS_OUTBOUND_TRAFFIC_MAIL;
	/* (A relay on the local network may be one: the binding decides.) */
	config.public_only = FALSE;
	config.tls = smtp->config.security == AXIS_MAIL_SECURITY_TLS;
	config.first = smtp->config.first;
	/* (The connection, and its TLS, within the session's time too.) */
	config.timeout_ms = MIN(smtp->config.connect_ms, smtp->config.session_ms);
	stream = axis_outbound_connect(&config, cancellable, &server, &local);
	if (stream == NULL)
		return connect_error(smtp, local, error);
	if (!take_stream(smtp, stream))
		return fail(smtp, error, AXIS_MAIL_ERROR_CONNECT, "the connection cannot be read within a time (Axis's "
			"fault)");
	if (config.tls)
		note_tls(smtp, server);
	greeting = read_answer(smtp, deadline_in(smtp, smtp->config.answer_ms, FALSE), cancellable, FALSE, error);
	if (greeting == NULL)
		return FALSE;
	if (greeting->code != 220)
		return refusal(smtp, greeting, AXIS_MAIL_ERROR_REFUSED, "the mail server refused the connection", error);
	if (!smtp->tls && !start_tls(smtp, server, cancellable, error))
		return FALSE;
	if (!ehlo(smtp, cancellable, error))
		return FALSE;
	return sign_in(smtp, cancellable, error);
}

gboolean
axis_mail_smtp_envelope(
	AxisMailSmtp  *smtp,
	const gchar   *from,
	const gchar   *to,
	guint64        size,
	guint64        limit,
	GCancellable  *cancellable,
	GError       **error
){
	g_autofree gchar *checked_from = axis_mail_address_check(from, NULL);
	g_autofree gchar *checked_to = axis_mail_address_check(to, NULL);
	g_autoptr(AxisMailReply) reply = NULL;
	g_autofree gchar *mail = NULL;
	g_autofree gchar *rcpt = NULL;
	guint64 most = smtp->caps.size_listed && smtp->caps.size > 0 ? smtp->caps.size : limit;

	/* The one guard on what goes in the envelope, again. */
	if (checked_from == NULL || checked_to == NULL || strcmp(checked_from, from) != 0 || strcmp(checked_to, to) != 0)
		return fail(smtp, error, AXIS_MAIL_ERROR_CONFIG, "an address does not pass the rule of an address");
	if (!smtp->tls)
		return fail(smtp, error, AXIS_MAIL_ERROR_NO_TLS, "the mail server does not offer TLS, and Axis sends mail "
			"only over TLS");
	if (most > 0 && size > most)
		return fail(smtp, error, AXIS_MAIL_ERROR_TOO_LARGE, "the mail server takes messages up to %" G_GUINT64_FORMAT
			" MB, and this one is %" G_GUINT64_FORMAT " MB", most / 1000000, (size + 999999) / 1000000);
	mail = smtp->caps.size_listed ? g_strdup_printf("MAIL FROM:<%s> SIZE=%" G_GUINT64_FORMAT, from, size) :
		g_strdup_printf("MAIL FROM:<%s>", from);
	reply = command(smtp, mail, cancellable, FALSE, error);
	if (reply == NULL)
		return FALSE;
	if (reply->code == 552)
		return fail(smtp, error, AXIS_MAIL_ERROR_TOO_LARGE, "the mail server refused a message of this size (552)");
	if (reply->code != 250)
		return refusal(smtp, reply, AXIS_MAIL_ERROR_SENDER_REFUSED, "the mail server refused the address Axis sends "
			"from", error);
	g_clear_pointer(&reply, axis_mail_reply_free);
	rcpt = g_strdup_printf("RCPT TO:<%s>", to);
	reply = command(smtp, rcpt, cancellable, FALSE, error);
	if (reply == NULL)
		return FALSE;
	if (reply->code != 250 && reply->code != 251)
		return refusal(smtp, reply, AXIS_MAIL_ERROR_RECIPIENT_REFUSED, "the mail server refused the device's address",
			error);
	return TRUE;
}

/* The message's pieces, all of them by the session's one deadline. */
typedef struct
{
	AxisMailSmtp *smtp;
	GCancellable *cancellable;
} Piece;

static gboolean
write_piece(
	const guint8  *bytes,
	gsize          length,
	gpointer       data,
	GError       **error
){
	Piece *piece = data;

	return write_by(piece->smtp, bytes, length, piece->smtp->ends_us, piece->cancellable, NULL, error);
}

gboolean
axis_mail_smtp_data(
	AxisMailSmtp           *smtp,
	const AxisMailMessage  *message,
	GCancellable           *cancellable,
	GError                **error
){
	g_autoptr(AxisMailReply) reply = command(smtp, "DATA", cancellable, FALSE, error);
	g_autoptr(GError) io = NULL;
	Piece piece;

	if (reply == NULL)
		return FALSE;
	if (reply->code != 354)
		return refusal(smtp, reply, AXIS_MAIL_ERROR_REFUSED, "the mail server refused the message", error);
	/* (The whole of what is left of the session's time, however slowly the
	 * server takes it.) */
	piece.smtp = smtp;
	piece.cancellable = cancellable;
	if (!axis_mail_message_write(message, write_piece, &piece, cancellable, &io))
		return fail_io(smtp, cancellable, io, error);
	if (g_get_monotonic_time() > smtp->ends_us)
		return fail(smtp, error, AXIS_MAIL_ERROR_TIMEOUT, "the session with the mail server took too long");
	/* An answer or a close before the end: the end is not the server's to
	 * answer then, and nothing was ended. */
	if (!nothing_waiting(smtp, error))
		return FALSE;
	smtp->data_sent = TRUE;
	return TRUE;
}

AxisMailEnd
axis_mail_smtp_end(
	AxisMailSmtp  *smtp,
	gchar        **why
){
	g_autoptr(AxisMailReply) reply = NULL;
	g_autoptr(GError) error = NULL;
	gint64 deadline;
	gsize written = 0;
	gboolean ok;

	if (why != NULL)
		*why = NULL;
	g_return_val_if_fail(smtp->data_sent && !smtp->ended, AXIS_MAIL_END_NOT_KNOWN);
	smtp->ended = TRUE;
	/* (The answer kept is the end's own, or none: never DATA's.) */
	smtp->answer.code = 0;
	smtp->answer.status[0] = '\0';
	g_clear_pointer(&smtp->answer.text, g_free);
	/* Still nothing from the server since the message: else the final line
	 * is not written, and the server saw no end. */
	if (!nothing_waiting(smtp, &error)) {
		if (why != NULL)
			*why = g_strdup(g_error_matches(error, AXIS_MAIL_ERROR, AXIS_MAIL_ERROR_UNREADABLE) ? "unreadable" :
				"lost");
		return AXIS_MAIL_END_NOT_BEGUN;
	}
	/* No cancellable: no stop request cuts the write or the wait short, only
	 * the end's own time, for the write and the whole answer. */
	deadline = deadline_in(smtp, smtp->config.end_ms, TRUE);
	ok = write_by(smtp, (const guint8 *)".\r\n", 3, deadline, NULL, &written, &error);
	if (written > 0)
		g_atomic_int_inc(&test_ends);
	if (!ok) {
		close_now(smtp);
		if (why != NULL)
			*why = g_strdup("lost");
		/* (Not a byte of it taken: the server cannot have seen it.) */
		return written == 0 ? AXIS_MAIL_END_NOT_BEGUN : AXIS_MAIL_END_NOT_KNOWN;
	}
	reply = read_answer(smtp, deadline, NULL, FALSE, &error);
	if (reply == NULL) {
		if (why != NULL)
			*why = g_strdup(g_error_matches(error, AXIS_MAIL_ERROR, AXIS_MAIL_ERROR_TIMEOUT) ? "no_answer" :
				g_error_matches(error, AXIS_MAIL_ERROR, AXIS_MAIL_ERROR_UNREADABLE) ? "unreadable" : "lost");
		return AXIS_MAIL_END_NOT_KNOWN;
	}
	if (reply->code >= 200 && reply->code < 300)
		return AXIS_MAIL_END_SENT;
	if (reply->code >= 400)
		return AXIS_MAIL_END_FAILED;
	if (why != NULL)
		*why = g_strdup("not_an_end");
	return AXIS_MAIL_END_NOT_KNOWN;
}

void
axis_mail_smtp_quit(AxisMailSmtp *smtp)
{
	if (smtp->stream != NULL && !smtp->broken && (!smtp->data_sent || smtp->ended)) {
		g_autoptr(GError) error = NULL;
		AxisMailAnswer kept = smtp->answer;
		/* QUIT's write and answer in %AXIS_MAIL_QUIT_MS in all; before an end,
		 * within the session's time too (Check the server's 30 seconds). */
		gint64 deadline = deadline_in(smtp, smtp->config.quit_ms, smtp->ended);

		/* (Its answer decides nothing, and is not the one a failure keeps.) */
		smtp->answer.text = NULL;
		if (g_get_monotonic_time() < deadline && write_line(smtp, "QUIT", deadline, NULL, &error)) {
			AxisMailReply *reply = read_answer(smtp, deadline, NULL, FALSE, &error);

			axis_mail_reply_free(reply);
		}
		g_free(smtp->answer.text);
		smtp->answer = kept;
	}
	close_now(smtp);
}
