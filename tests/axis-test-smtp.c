/*
 * axis-test-smtp.c - a mail server on loopback for tests (see
 * axis-test-smtp.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * One thread accepts and serves the sessions one after the other.
 */

#include "axis-test-smtp.h"

#include <string.h>

#define LINE_MAX_BYTES 8192

typedef struct
{
	gchar   *greeting;
	gchar   *capabilities;
	gchar   *capabilities_before;
	gchar   *starttls;
	gchar   *after_starttls;
	gchar   *auth;
	gchar   *mail;
	gchar   *rcpt;
	gchar   *data;
	gchar   *final;
	gboolean final_close;
	gboolean final_hold;
	gboolean final_silent;
	gboolean greet_silent;
	gboolean bare_lf_ends;
	gchar   *quit;
	guint    dribble;
	guint    dribble_ms;
	gchar   *data_early;
	guint    data_close_after;
	guint    data_read_ms;
	guint    misbehave_sessions;
	gboolean starttls_silent;
} Script;

struct _AxisTestSmtp
{
	GMutex            lock;
	GCond             changed;
	AxisTestSmtpMode  mode;
	GTlsCertificate  *certificate;
	GSocket          *listener;
	guint16           port;
	GCancellable     *stop;
	GThread          *thread;
	Script            script;	/* (lock) */
	/* What was seen (lock). */
	guint             sessions;
	guint             ended_sessions;
	guint             ends;
	gboolean          held;
	gboolean          released;
	gboolean          lax_seen;
	GPtrArray        *commands;
	GString          *everything;
	GBytes           *last_data;
};

/* One session being served. */
typedef struct
{
	AxisTestSmtp *server;
	GSocketConnection *connection;
	GIOStream    *stream;
	gboolean      tls;
	guint8        buffer[4096];
	gsize         at;
	gsize         length;
	Script        script;	/* a copy for the session */
	guint         number;	/* 1 for the first */
	gboolean      in_data;	/* the message is being read */
} Session;

static void
script_clear(Script *s)
{
	g_free(s->greeting);
	g_free(s->capabilities);
	g_free(s->capabilities_before);
	g_free(s->starttls);
	g_free(s->after_starttls);
	g_free(s->auth);
	g_free(s->mail);
	g_free(s->rcpt);
	g_free(s->data);
	g_free(s->final);
	g_free(s->quit);
	g_free(s->data_early);
	memset(s, 0, sizeof(*s));
}

static void
script_copy(
	Script       *to,
	const Script *from
){
	to->greeting = g_strdup(from->greeting);
	to->capabilities = g_strdup(from->capabilities);
	to->capabilities_before = g_strdup(from->capabilities_before);
	to->starttls = g_strdup(from->starttls);
	to->after_starttls = g_strdup(from->after_starttls);
	to->auth = g_strdup(from->auth);
	to->mail = g_strdup(from->mail);
	to->rcpt = g_strdup(from->rcpt);
	to->data = g_strdup(from->data);
	to->final = g_strdup(from->final);
	to->final_close = from->final_close;
	to->final_hold = from->final_hold;
	to->final_silent = from->final_silent;
	to->greet_silent = from->greet_silent;
	to->bare_lf_ends = from->bare_lf_ends;
	to->quit = g_strdup(from->quit);
	to->dribble = from->dribble;
	to->dribble_ms = from->dribble_ms;
	to->data_early = g_strdup(from->data_early);
	to->data_close_after = from->data_close_after;
	to->data_read_ms = from->data_read_ms;
	to->misbehave_sessions = from->misbehave_sessions;
	to->starttls_silent = from->starttls_silent;
}

static void
seen(
	Session      *s,
	const guint8 *bytes,
	gsize         length
){
	g_mutex_lock(&s->server->lock);
	g_string_append_len(s->server->everything, (const gchar *)bytes, (gssize)length);
	g_mutex_unlock(&s->server->lock);
}

static gboolean
put(
	Session     *s,
	const gchar *text
){
	/* An error is always taken and freed: some versions of the TLS backend
	 * leak the error of a failed read or write when none is asked for. */
	g_autoptr(GError) error = NULL;

	if (text == NULL || text[0] == '\0')
		return TRUE;
	return g_output_stream_write_all(g_io_stream_get_output_stream(s->stream), text, strlen(text), NULL, NULL, &error) &&
		g_output_stream_flush(g_io_stream_get_output_stream(s->stream), NULL, &error);
}

/* @text as @step's answer: a byte at a time when the script says so. */
static gboolean
put_step(
	Session          *s,
	AxisTestSmtpStep  step,
	const gchar      *text
){
	const gchar *p;

	if ((s->script.dribble & step) == 0 || text == NULL)
		return put(s, text);
	for (p = text; *p != '\0'; p++) {
		gchar one[2] = { *p, '\0' };

		if (g_cancellable_is_cancelled(s->server->stop) || !put(s, one))
			return FALSE;
		if (p[1] != '\0')
			g_usleep((gulong)s->script.dribble_ms * 1000);
	}
	return TRUE;
}

/* The next byte, or -1 at the end. */
static gint
next_byte(Session *s)
{
	if (s->at == s->length) {
		g_autoptr(GError) error = NULL;	/* taken and freed, as in put() */
		gssize n;

		if (s->in_data && s->script.data_read_ms > 0)
			g_usleep((gulong)s->script.data_read_ms * 1000);
		n = g_input_stream_read(g_io_stream_get_input_stream(s->stream), s->buffer, sizeof(s->buffer),
			s->server->stop, &error);

		if (n <= 0)
			return -1;
		seen(s, s->buffer, (gsize)n);
		s->at = 0;
		s->length = (gsize)n;
	}
	return s->buffer[s->at++];
}

/* A line without its CR LF (a bare LF ends it too), or %NULL at the end. */
static gchar *
read_line(Session *s)
{
	GString *line = g_string_new(NULL);

	for (;;) {
		gint c = next_byte(s);

		if (c < 0 || line->len > LINE_MAX_BYTES) {
			g_string_free(line, TRUE);
			return NULL;
		}
		if (c == '\n') {
			if (line->len > 0 && line->str[line->len - 1] == '\r')
				g_string_truncate(line, line->len - 1);
			return g_string_free(line, FALSE);
		}
		g_string_append_c(line, (gchar)c);
	}
}

static void
note_command(
	Session     *s,
	const gchar *line
){
	g_mutex_lock(&s->server->lock);
	g_ptr_array_add(s->server->commands, g_strdup_printf("%s %s", s->tls ? "TLS" : "CLEAR", line));
	g_cond_broadcast(&s->server->changed);
	g_mutex_unlock(&s->server->lock);
}

static gboolean
handshake(Session *s)
{
	g_autoptr(GError) error = NULL;	/* taken and freed, as in put() */
	GIOStream *tls = g_tls_server_connection_new(s->stream, s->server->certificate, NULL);

	if (tls == NULL)
		return FALSE;
	if (!g_tls_connection_handshake(G_TLS_CONNECTION(tls), s->server->stop, &error)) {
		g_object_unref(tls);
		return FALSE;
	}
	g_object_unref(s->stream);
	s->stream = tls;
	s->tls = TRUE;
	s->at = 0;
	s->length = 0;
	return TRUE;
}

static gboolean
ehlo_answer(Session *s)
{
	const gchar *lines = s->tls || s->server->mode == AXIS_TEST_SMTP_TLS ?
		(s->script.capabilities != NULL ? s->script.capabilities : "SIZE 35000000\r\nAUTH PLAIN LOGIN\r\n") :
		s->server->mode == AXIS_TEST_SMTP_PLAIN ?
		(s->script.capabilities_before != NULL ? s->script.capabilities_before : "AUTH PLAIN LOGIN\r\n") :
		(s->script.capabilities_before != NULL ? s->script.capabilities_before : "STARTTLS\r\nAUTH PLAIN LOGIN\r\n");
	g_auto(GStrv) each = g_strsplit(lines, "\r\n", -1);
	GString *out = g_string_new(NULL);
	guint n = 0;
	guint i;
	gboolean ok;

	for (i = 0; each[i] != NULL; i++)
		n += each[i][0] != '\0';
	g_string_append_printf(out, "250%slocalhost greets you\r\n", n > 0 ? "-" : " ");
	for (i = 0; each[i] != NULL; i++) {
		if (each[i][0] == '\0')
			continue;
		n--;
		g_string_append_printf(out, "250%s%s\r\n", n > 0 ? "-" : " ", each[i]);
	}
	ok = put_step(s, AXIS_TEST_SMTP_STEP_EHLO, out->str);
	g_string_free(out, TRUE);
	return ok;
}

/* Whether the script's misbehaviours apply to this session. */
static gboolean
misbehaves(Session *s)
{
	return s->script.misbehave_sessions == 0 || s->number <= s->script.misbehave_sessions;
}

/* The data, up to its end; whether it ended. */
static gboolean
read_data(Session *s)
{
	GByteArray *data = g_byte_array_new();
	gboolean ended = FALSE;
	guint lines = 0;

	s->in_data = TRUE;
	for (;;) {
		gint c = next_byte(s);
		guint8 byte;
		gsize n;

		if (c < 0)
			break;
		/* A drop in the middle of the message. */
		if (c == '\n' && s->script.data_close_after > 0 && misbehaves(s) && ++lines >= s->script.data_close_after)
			break;
		byte = (guint8)c;
		g_byte_array_append(data, &byte, 1);
		n = data->len;
		/* The real end: CR LF "." CR LF, or "." CR LF first. */
		if ((n >= 5 && memcmp(data->data + n - 5, "\r\n.\r\n", 5) == 0) ||
		    (n == 3 && memcmp(data->data, ".\r\n", 3) == 0)) {
			g_byte_array_set_size(data, n >= 5 ? n - 3 : 0);
			ended = TRUE;
			break;
		}
		/* A lax end: a LF without its CR, "." and a LF or a CR LF. */
		if ((n >= 3 && memcmp(data->data + n - 3, "\n.\n", 3) == 0 && (n == 3 || data->data[n - 4] != '\r')) ||
		    (n >= 4 && memcmp(data->data + n - 4, "\n.\r\n", 4) == 0 && (n == 4 || data->data[n - 5] != '\r'))) {
			g_mutex_lock(&s->server->lock);
			s->server->lax_seen = TRUE;
			g_mutex_unlock(&s->server->lock);
			if (s->script.bare_lf_ends) {
				ended = TRUE;
				break;
			}
		}
	}
	s->in_data = FALSE;
	g_mutex_lock(&s->server->lock);
	g_clear_pointer(&s->server->last_data, g_bytes_unref);
	s->server->last_data = g_byte_array_free_to_bytes(data);
	if (ended)
		s->server->ends++;
	g_cond_broadcast(&s->server->changed);
	g_mutex_unlock(&s->server->lock);
	return ended;
}

static gboolean
answer_end(Session *s)
{
	AxisTestSmtp *server = s->server;

	if (s->script.final_close)
		return FALSE;
	if (s->script.final_silent) {
		/* Until the client closes, or the server stops. */
		while (next_byte(s) >= 0)
			;
		return FALSE;
	}
	if (s->script.final_hold) {
		g_mutex_lock(&server->lock);
		server->held = TRUE;
		g_cond_broadcast(&server->changed);
		while (!server->released && !g_cancellable_is_cancelled(server->stop))
			g_cond_wait_until(&server->changed, &server->lock, g_get_monotonic_time() + 50 * G_TIME_SPAN_MILLISECOND);
		server->released = FALSE;
		server->held = FALSE;
		g_mutex_unlock(&server->lock);
	}
	return put_step(s, AXIS_TEST_SMTP_STEP_FINAL, s->script.final != NULL ? s->script.final :
		"250 2.0.0 OK queued as made-up\r\n");
}

static void
serve(Session *s)
{
	if (s->server->mode == AXIS_TEST_SMTP_TLS && !handshake(s))
		return;
	if (s->script.greet_silent) {
		while (next_byte(s) >= 0)
			;
		return;
	}
	if (!put_step(s, AXIS_TEST_SMTP_STEP_GREETING, s->script.greeting != NULL ? s->script.greeting :
	        "220 localhost ESMTP made-up\r\n"))
		return;
	for (;;) {
		g_autofree gchar *line = read_line(s);
		g_autofree gchar *upper = NULL;

		if (line == NULL)
			return;
		note_command(s, line);
		upper = g_ascii_strup(line, -1);
		if (g_str_has_prefix(upper, "EHLO ") || g_str_has_prefix(upper, "HELO ")) {
			if (!ehlo_answer(s))
				return;
		} else if (strcmp(upper, "STARTTLS") == 0 && s->server->mode == AXIS_TEST_SMTP_STARTTLS && !s->tls) {
			/* In one write, so that what follows the answer is there when
			 * the client looks for it before its handshake. */
			g_autofree gchar *answer = g_strconcat(s->script.starttls != NULL ? s->script.starttls :
				"220 2.0.0 Ready to start TLS\r\n", s->script.after_starttls, NULL);

			if (!put(s, answer))
				return;
			if (s->script.starttls != NULL && !g_str_has_prefix(s->script.starttls, "220"))
				continue;
			if (s->script.starttls_silent) {
				while (next_byte(s) >= 0)
					;
				return;
			}
			if (!handshake(s))
				return;
		} else if (g_str_has_prefix(upper, "AUTH PLAIN")) {
			if (!put(s, s->script.auth != NULL ? s->script.auth : "235 2.7.0 Accepted\r\n"))
				return;
		} else if (strcmp(upper, "AUTH LOGIN") == 0) {
			g_autofree gchar *user = NULL;
			g_autofree gchar *password = NULL;

			if (!put(s, "334 VXNlcm5hbWU6\r\n") || (user = read_line(s)) == NULL)
				return;
			note_command(s, user);
			if (!put(s, "334 UGFzc3dvcmQ6\r\n") || (password = read_line(s)) == NULL)
				return;
			note_command(s, password);
			if (!put(s, s->script.auth != NULL ? s->script.auth : "235 2.7.0 Accepted\r\n"))
				return;
		} else if (g_str_has_prefix(upper, "MAIL FROM:")) {
			if (!put_step(s, AXIS_TEST_SMTP_STEP_MAIL, s->script.mail != NULL ? s->script.mail : "250 2.1.0 OK\r\n"))
				return;
		} else if (g_str_has_prefix(upper, "RCPT TO:")) {
			if (!put(s, s->script.rcpt != NULL ? s->script.rcpt : "250 2.1.5 OK\r\n"))
				return;
		} else if (strcmp(upper, "DATA") == 0) {
			const gchar *answer = s->script.data != NULL ? s->script.data : "354 Go ahead\r\n";

			/* The answer that comes too early goes out in one write with the
			 * 354: written after it, it raced the client, which looks for it
			 * without waiting just before it ends the message, and on a
			 * loaded machine arrived only after that look. */
			if (g_str_has_prefix(answer, "354") && misbehaves(s) && s->script.data_early != NULL) {
				g_autofree gchar *both = g_strconcat(answer, s->script.data_early, NULL);

				if (!put(s, both))
					return;
			} else if (!put(s, answer)) {
				return;
			}
			if (!g_str_has_prefix(answer, "354"))
				continue;
			if (!read_data(s) || !answer_end(s))
				return;
		} else if (strcmp(upper, "QUIT") == 0) {
			(void)put_step(s, AXIS_TEST_SMTP_STEP_QUIT, s->script.quit != NULL ? s->script.quit : "221 2.0.0 Bye\r\n");
			return;
		} else if (strcmp(upper, "RSET") == 0 || strcmp(upper, "NOOP") == 0) {
			if (!put(s, "250 2.0.0 OK\r\n"))
				return;
		} else if (!put(s, "502 5.5.1 Unrecognized command\r\n")) {
			return;
		}
	}
}

static gpointer
run(gpointer data)
{
	AxisTestSmtp *server = data;

	for (;;) {
		GSocket *socket = g_socket_accept(server->listener, server->stop, NULL);
		Session s;

		if (socket == NULL)
			break;
		memset(&s, 0, sizeof(s));
		s.server = server;
		g_socket_set_timeout(socket, 30);
		s.connection = g_socket_connection_factory_create_connection(socket);
		s.stream = g_object_ref(G_IO_STREAM(s.connection));
		g_mutex_lock(&server->lock);
		server->sessions++;
		s.number = server->sessions;
		script_copy(&s.script, &server->script);
		g_cond_broadcast(&server->changed);
		g_mutex_unlock(&server->lock);
		serve(&s);
		{
			g_autoptr(GError) error = NULL;	/* taken and freed, as in put() */

			(void)g_io_stream_close(s.stream, NULL, &error);
		}
		(void)g_socket_close(socket, NULL);
		g_object_unref(s.stream);
		g_object_unref(s.connection);
		g_object_unref(socket);
		script_clear(&s.script);
		g_mutex_lock(&server->lock);
		server->ended_sessions++;
		g_cond_broadcast(&server->changed);
		g_mutex_unlock(&server->lock);
	}
	return NULL;
}

AxisTestSmtp *
axis_test_smtp_new(
	AxisTestSmtpMode  mode,
	const gchar      *certificate,
	const gchar      *key
){
	AxisTestSmtp *server = g_new0(AxisTestSmtp, 1);
	g_autoptr(GInetAddress) loopback = g_inet_address_new_loopback(G_SOCKET_FAMILY_IPV4);
	g_autoptr(GSocketAddress) address = g_inet_socket_address_new(loopback, 0);
	g_autoptr(GSocketAddress) bound = NULL;
	g_autoptr(GError) error = NULL;

	g_mutex_init(&server->lock);
	g_cond_init(&server->changed);
	server->mode = mode;
	server->certificate = g_tls_certificate_new_from_files(certificate != NULL ? certificate :
		AXIS_TEST_SMTP_CERTIFICATE, key != NULL ? key : AXIS_TEST_SMTP_KEY, &error);
	g_assert_no_error(error);
	server->listener = g_socket_new(G_SOCKET_FAMILY_IPV4, G_SOCKET_TYPE_STREAM, G_SOCKET_PROTOCOL_TCP, &error);
	g_assert_no_error(error);
	g_assert_true(g_socket_bind(server->listener, address, TRUE, &error));
	g_assert_true(g_socket_listen(server->listener, &error));
	bound = g_socket_get_local_address(server->listener, &error);
	g_assert_no_error(error);
	server->port = g_inet_socket_address_get_port(G_INET_SOCKET_ADDRESS(bound));
	server->stop = g_cancellable_new();
	server->commands = g_ptr_array_new_with_free_func(g_free);
	server->everything = g_string_new(NULL);
	server->thread = g_thread_new("smtp stand-in", run, server);
	return server;
}

void
axis_test_smtp_free(AxisTestSmtp *server)
{
	if (server == NULL)
		return;
	g_cancellable_cancel(server->stop);
	g_mutex_lock(&server->lock);
	g_cond_broadcast(&server->changed);
	g_mutex_unlock(&server->lock);
	g_thread_join(server->thread);
	(void)g_socket_close(server->listener, NULL);
	g_object_unref(server->listener);
	g_object_unref(server->stop);
	g_object_unref(server->certificate);
	script_clear(&server->script);
	g_ptr_array_unref(server->commands);
	g_string_free(server->everything, TRUE);
	g_clear_pointer(&server->last_data, g_bytes_unref);
	g_mutex_clear(&server->lock);
	g_cond_clear(&server->changed);
	g_free(server);
}

guint16
axis_test_smtp_port(AxisTestSmtp *server)
{
	return server->port;
}

void
axis_test_smtp_set_script(
	AxisTestSmtp             *server,
	const AxisTestSmtpScript *script
){
	Script copy;

	memset(&copy, 0, sizeof(copy));
	if (script != NULL) {
		Script from;

		from.greeting = (gchar *)script->greeting;
		from.capabilities = (gchar *)script->capabilities;
		from.capabilities_before = (gchar *)script->capabilities_before;
		from.starttls = (gchar *)script->starttls;
		from.after_starttls = (gchar *)script->after_starttls;
		from.auth = (gchar *)script->auth;
		from.mail = (gchar *)script->mail;
		from.rcpt = (gchar *)script->rcpt;
		from.data = (gchar *)script->data;
		from.final = (gchar *)script->final;
		from.final_close = script->final_close;
		from.final_hold = script->final_hold;
		from.final_silent = script->final_silent;
		from.greet_silent = script->greet_silent;
		from.bare_lf_ends = script->bare_lf_ends;
		from.quit = (gchar *)script->quit;
		from.dribble = script->dribble;
		from.dribble_ms = script->dribble_ms;
		from.data_early = (gchar *)script->data_early;
		from.data_close_after = script->data_close_after;
		from.data_read_ms = script->data_read_ms;
		from.misbehave_sessions = script->misbehave_sessions;
		from.starttls_silent = script->starttls_silent;
		script_copy(&copy, &from);
	}
	g_mutex_lock(&server->lock);
	script_clear(&server->script);
	server->script = copy;
	g_mutex_unlock(&server->lock);
}

void
axis_test_smtp_release(AxisTestSmtp *server)
{
	g_mutex_lock(&server->lock);
	server->released = TRUE;
	g_cond_broadcast(&server->changed);
	g_mutex_unlock(&server->lock);
}

static gboolean
wait_for(
	AxisTestSmtp *server,
	gboolean    (*done)(AxisTestSmtp *server, guint n),
	guint         n,
	guint         ms
){
	gint64 until = g_get_monotonic_time() + (gint64)ms * 1000;
	gboolean ok;

	g_mutex_lock(&server->lock);
	while (!(ok = done(server, n)) && g_get_monotonic_time() < until) {
		g_mutex_unlock(&server->lock);
		/* (The test's own main context may have work meanwhile.) */
		while (g_main_context_iteration(NULL, FALSE))
			;
		g_mutex_lock(&server->lock);
		g_cond_wait_until(&server->changed, &server->lock, MIN(until, g_get_monotonic_time() + 10000));
	}
	g_mutex_unlock(&server->lock);
	return ok;
}

static gboolean
is_held(
	AxisTestSmtp *server,
	guint         n
){
	return server->held;
}

static gboolean
sessions_ended(
	AxisTestSmtp *server,
	guint         n
){
	return server->ended_sessions >= n;
}

gboolean
axis_test_smtp_wait_held(
	AxisTestSmtp *server,
	guint         ms
){
	return wait_for(server, is_held, 0, ms);
}

gboolean
axis_test_smtp_wait_sessions(
	AxisTestSmtp *server,
	guint         n,
	guint         ms
){
	return wait_for(server, sessions_ended, n, ms);
}

guint
axis_test_smtp_sessions(AxisTestSmtp *server)
{
	guint n;

	g_mutex_lock(&server->lock);
	n = server->sessions;
	g_mutex_unlock(&server->lock);
	return n;
}

guint
axis_test_smtp_ends(AxisTestSmtp *server)
{
	guint n;

	g_mutex_lock(&server->lock);
	n = server->ends;
	g_mutex_unlock(&server->lock);
	return n;
}

GPtrArray *
axis_test_smtp_commands(AxisTestSmtp *server)
{
	GPtrArray *out = g_ptr_array_new_with_free_func(g_free);
	guint i;

	g_mutex_lock(&server->lock);
	for (i = 0; i < server->commands->len; i++)
		g_ptr_array_add(out, g_strdup(g_ptr_array_index(server->commands, i)));
	g_mutex_unlock(&server->lock);
	return out;
}

gchar *
axis_test_smtp_everything(AxisTestSmtp *server)
{
	gchar *out;

	g_mutex_lock(&server->lock);
	out = g_strndup(server->everything->str, server->everything->len);
	g_mutex_unlock(&server->lock);
	return out;
}

GBytes *
axis_test_smtp_last_data(AxisTestSmtp *server)
{
	GBytes *out;

	g_mutex_lock(&server->lock);
	out = server->last_data != NULL ? g_bytes_ref(server->last_data) : NULL;
	g_mutex_unlock(&server->lock);
	return out;
}

gboolean
axis_test_smtp_lax_end_seen(AxisTestSmtp *server)
{
	gboolean seen_it;

	g_mutex_lock(&server->lock);
	seen_it = server->lax_seen;
	g_mutex_unlock(&server->lock);
	return seen_it;
}

void
axis_test_smtp_reset(AxisTestSmtp *server)
{
	g_mutex_lock(&server->lock);
	server->sessions = 0;
	server->ended_sessions = 0;
	server->ends = 0;
	server->lax_seen = FALSE;
	g_ptr_array_set_size(server->commands, 0);
	g_string_truncate(server->everything, 0);
	g_clear_pointer(&server->last_data, g_bytes_unref);
	g_mutex_unlock(&server->lock);
}
