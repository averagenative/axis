/*
 * axis-outbound-connect.c - a TCP connection that the HTTP client does not
 * make, with TLS on it when asked (see axis-outbound-connect.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "core/axis-outbound-connect.h"

#include <string.h>
#include <sys/socket.h>

#include "core/axis-http.h"

#define MAX_HOST_BYTES 253

G_DEFINE_QUARK(axis-outbound-connect-error-quark, axis_outbound_connect_error)

static GMutex        testing_lock;
static gboolean      testing_loopback;	/* (testing_lock) */
static GTlsDatabase *testing_database;	/* (testing_lock) owned, nullable */

/* One connection being made: the task's data.  Whatever stops it (the
 * deadline, the caller) cancels @cancel, and the step in hand then ends it:
 * nothing is left running once the task has returned. */
typedef struct
{
	AxisOutboundConnectConfig config;	/* its texts are the two below */
	gchar        *host;
	gchar        *peer;
	GCancellable *cancel;	/* of every step */
	GCancellable *outer;	/* the caller's, or %NULL */
	gulong        handler;
	GSource      *deadline;
	gint64        ends_us;	/* monotonic */
	gboolean      timed_out;
	GPtrArray    *addresses;	/* GInetAddress */
	guint         next;	/* the address tried next */
	gboolean      looked_up;	/* the host's own addresses are among them */
	GSocketConnection *connection;	/* the one being made */
	AxisOutboundServer *server;	/* what it reached, or %NULL */
	gboolean      trusted;	/* the caller took its certificate */
	/* Why addresses were passed over. */
	gboolean      not_public;
	gchar        *no_family;
	GError       *last;	/* of the last one that did not answer */
} Run;

static void
run_free(Run *run)
{
	g_free(run->host);
	g_free(run->peer);
	g_clear_object(&run->cancel);
	g_clear_object(&run->outer);
	g_clear_pointer(&run->addresses, g_ptr_array_unref);
	g_clear_object(&run->connection);
	axis_outbound_server_free(run->server);
	g_free(run->no_family);
	g_clear_error(&run->last);
	g_free(run);
}

void
axis_outbound_server_free(AxisOutboundServer *server)
{
	if (server == NULL)
		return;
	g_free(server->address);
	g_free(server->sha256);
	g_free(server->subject);
	g_free(server);
}

/* ── The end ────────────────────────────────────────────────────── */

/* The run is over: nothing of it wakes any more. */
static void
stop_watching(Run *run)
{
	if (run->deadline != NULL) {
		g_source_destroy(run->deadline);
		g_clear_pointer(&run->deadline, g_source_unref);
	}
	if (run->handler != 0) {
		g_cancellable_disconnect(run->outer, run->handler);
		run->handler = 0;
	}
}

static void
fail(
	GTask                    *task,
	AxisOutboundConnectError  code,
	const gchar              *format,
	...
) G_GNUC_PRINTF(3, 4);

/* Ends it (and frees @task).  The caller's stop and the deadline are the
 * reason whatever a step made of them. */
static void
fail(
	GTask                    *task,
	AxisOutboundConnectError  code,
	const gchar              *format,
	...
){
	Run *run = g_task_get_task_data(task);
	GError *error = NULL;
	va_list args;

	stop_watching(run);
	/* Closed now, and not when the caller lets go of the result. */
	if (run->connection != NULL)
		(void)g_socket_close(g_socket_connection_get_socket(run->connection), NULL);
	if (g_cancellable_is_cancelled(run->outer)) {
		error = g_error_new_literal(AXIS_OUTBOUND_CONNECT_ERROR, AXIS_OUTBOUND_CONNECT_ERROR_CANCELLED, "cancelled");
	} else if (run->timed_out) {
		error = g_error_new(AXIS_OUTBOUND_CONNECT_ERROR, AXIS_OUTBOUND_CONNECT_ERROR_TIMEOUT,
			"%s did not answer in time", run->peer);
	} else {
		va_start(args, format);
		error = g_error_new_valist(AXIS_OUTBOUND_CONNECT_ERROR, (gint)code, format, args);
		va_end(args);
	}
	g_task_return_error(task, error);
	g_object_unref(task);
}

/* Ends it with @stream, whose reference it takes, unless it was stopped
 * meanwhile. */
static void
succeed(
	GTask     *task,
	GIOStream *stream
){
	Run *run = g_task_get_task_data(task);

	if (g_cancellable_is_cancelled(run->cancel)) {
		g_object_unref(stream);
		fail(task, AXIS_OUTBOUND_CONNECT_ERROR_CANCELLED, "cancelled");
		return;
	}
	stop_watching(run);
	g_task_return_pointer(task, stream, g_object_unref);
	g_object_unref(task);
}

static gboolean
on_deadline(gpointer user_data)
{
	Run *run = user_data;

	run->timed_out = TRUE;
	g_cancellable_cancel(run->cancel);
	return G_SOURCE_REMOVE;
}

/* Any thread. */
static void
on_outer_cancel(
	GCancellable *outer,
	gpointer      cancel
){
	g_cancellable_cancel(cancel);
}

/* ── TLS ────────────────────────────────────────────────────────── */

static gchar *
sha256_of(GTlsCertificate *certificate)
{
	g_autoptr(GByteArray) der = NULL;

	g_object_get(certificate, "certificate", &der, NULL);
	return der != NULL ? g_compute_checksum_for_data(G_CHECKSUM_SHA256, der->data, der->len) : NULL;
}

/* A certificate's own words as one line that may be shown and stored, or
 * %NULL. */
static gchar *
clean_subject(gchar *text)
{
	g_autofree gchar *valid = text != NULL ? g_utf8_make_valid(text, (gssize)strnlen(text, 4096)) : NULL;
	GString *out = g_string_new(NULL);
	const gchar *p;
	guint n = 0;

	g_free(text);
	for (p = valid; p != NULL && *p != '\0' && n < AXIS_OUTBOUND_CONNECT_MAX_SUBJECT; p = g_utf8_next_char(p)) {
		gunichar c = g_utf8_get_char(p);

		/* (No letter that turns the direction of the text after it.) */
		if (g_unichar_iscntrl(c) || g_unichar_type(c) == G_UNICODE_FORMAT || g_unichar_isspace(c))
			c = ' ';
		g_string_append_unichar(out, c);
		n++;
	}
	g_strstrip(out->str);
	out->len = strlen(out->str);
	return g_string_free(out, out->len == 0);
}

/* Notes the certificate that the server presented. */
static void
note_certificate(
	AxisOutboundServer   *server,
	GTlsCertificate      *certificate,
	GTlsCertificateFlags  problems
){
	g_autoptr(GDateTime) ends = g_tls_certificate_get_not_valid_after(certificate);

	g_free(server->sha256);
	g_free(server->subject);
	server->sha256 = sha256_of(certificate);
	server->subject = clean_subject(g_tls_certificate_get_subject_name(certificate));
	server->ends_at = ends != NULL ? g_date_time_to_unix(ends) : 0;
	server->problems = problems;
}

/* The certificate does not verify: the caller's decision, or no.  (GLib asks
 * in the context that the handshake was begun in.) */
static gboolean
on_accept_certificate(
	GTlsConnection       *connection,
	GTlsCertificate      *certificate,
	GTlsCertificateFlags  problems,
	gpointer              user_data
){
	Run *run = user_data;

	note_certificate(run->server, certificate, problems);
	run->trusted = run->config.trust != NULL && run->server->sha256 != NULL &&
		!g_cancellable_is_cancelled(run->cancel) && run->config.trust(run->server, run->config.trust_data);
	return run->trusted;
}

/* Whether the server that the handshake was made with is one to talk to: its
 * certificate verified, or is the very one that the caller took. */
static gboolean
certificate_taken(
	Run            *run,
	GTlsConnection *tls
){
	GTlsCertificate *certificate = g_tls_connection_get_peer_certificate(tls);
	GTlsCertificateFlags problems = g_tls_connection_get_peer_certificate_errors(tls);
	g_autofree gchar *sum = NULL;

	if (certificate == NULL)
		return FALSE;
	if (problems == 0) {
		note_certificate(run->server, certificate, problems);
		return TRUE;
	}
	sum = sha256_of(certificate);
	return run->trusted && g_strcmp0(sum, run->server->sha256) == 0;
}

static void
on_handshake(
	GObject      *source,
	GAsyncResult *result,
	gpointer      user_data
){
	g_autoptr(GTlsConnection) tls = G_TLS_CONNECTION(source);	/* start_tls()'s reference */
	g_autoptr(GError) error = NULL;
	GTask *task = user_data;
	Run *run = g_task_get_task_data(task);
	GTlsProtocolVersion version;
	gboolean done = g_tls_connection_handshake_finish(tls, result, &error);

	/* (A certificate of a later handshake on it is not this run's to judge:
	 * one that does not verify is then refused.) */
	g_signal_handlers_disconnect_by_data(tls, run);
	if (!done) {
		if (axis_http_tls_error_is_certificate(error))
			fail(task, AXIS_OUTBOUND_CONNECT_ERROR_CERTIFICATE, "%s's certificate was not accepted (%s); nothing was sent",
				run->peer, error->message);
		else
			fail(task, AXIS_OUTBOUND_CONNECT_ERROR_TLS, "%s did not complete a secure connection (%s)", run->peer,
				error->message);
		return;
	}
	version = g_tls_connection_get_protocol_version(tls);
	if (version != G_TLS_PROTOCOL_VERSION_TLS_1_2 && version != G_TLS_PROTOCOL_VERSION_TLS_1_3) {
		fail(task, AXIS_OUTBOUND_CONNECT_ERROR_TLS, "%s offers no TLS of version 1.2 or later; nothing was sent", run->peer);
		return;
	}
	/* (The handshake failed otherwise: the last guard.) */
	if (!certificate_taken(run, tls)) {
		fail(task, AXIS_OUTBOUND_CONNECT_ERROR_CERTIFICATE, "%s's certificate was not accepted; nothing was sent", run->peer);
		return;
	}
	succeed(task, G_IO_STREAM(g_steal_pointer(&tls)));
}

static void
start_tls(GTask *task)
{
	Run *run = g_task_get_task_data(task);
	g_autoptr(GInetAddress) literal = g_inet_address_new_from_string(run->host);
	g_autoptr(GSocketConnectable) identity = NULL;
	g_autoptr(GError) error = NULL;
	GIOStream *tls;

	identity = literal != NULL ? G_SOCKET_CONNECTABLE(g_inet_socket_address_new(literal, run->config.port)) :
		g_network_address_new(run->host, run->config.port);
	tls = g_tls_client_connection_new(G_IO_STREAM(run->connection), identity, &error);
	if (tls == NULL) {
		fail(task, AXIS_OUTBOUND_CONNECT_ERROR_TLS, "a secure connection to %s could not be begun (%s)", run->peer,
			error->message);
		return;
	}
	g_mutex_lock(&testing_lock);
	if (testing_database != NULL)
		g_tls_connection_set_database(G_TLS_CONNECTION(tls), testing_database);
	g_mutex_unlock(&testing_lock);
	g_signal_connect(tls, "accept-certificate", G_CALLBACK(on_accept_certificate), run);
	g_tls_connection_handshake_async(G_TLS_CONNECTION(tls), G_PRIORITY_DEFAULT, run->cancel, on_handshake, task);
}

/* ── The connection ─────────────────────────────────────────────── */

static gboolean
may_connect(
	const Run    *run,
	GInetAddress *address
){
	gboolean allowed;

	if (!run->config.public_only || axis_http_address_is_public(address))
		return TRUE;
	g_mutex_lock(&testing_lock);
	allowed = testing_loopback && axis_http_address_destination(address) == AXIS_OUTBOUND_TO_LOOPBACK;
	g_mutex_unlock(&testing_lock);
	return allowed;
}

/* Asks the binding for a connection of @socket to @address, and ties the
 * socket to the outbound interface when it applies.  *@problem is why it
 * cannot be made. */
static AxisOutboundVerdict
tie_socket(
	const Run     *run,
	GSocket       *socket,
	GInetAddress  *address,
	gchar        **problem
){
	AxisOutboundDestination destination = axis_http_address_destination(address);
	gint family = g_socket_get_family(socket) == G_SOCKET_FAMILY_IPV6 ? AF_INET6 : AF_INET;
	AxisOutboundTarget target;
	AxisOutboundScope scope;
	AxisOutboundState state;
	AxisOutboundVerdict verdict;

	axis_outbound_get_config(&target, &scope);
	if (!axis_outbound_applies(&target, scope, run->config.traffic, destination))
		return AXIS_OUTBOUND_PASS;
	axis_outbound_read(&state);
	verdict = axis_outbound_decide(&target, scope, run->config.traffic, destination, family, &state, problem);
	if (verdict == AXIS_OUTBOUND_BIND && !axis_outbound_bind_socket(g_socket_get_fd(socket), family, &state, problem))
		return AXIS_OUTBOUND_REFUSE;
	return verdict;
}

static void
try_next(GTask *task);

static void
on_connected(
	GObject      *source,
	GAsyncResult *result,
	gpointer      user_data
){
	GTask *task = user_data;
	Run *run = g_task_get_task_data(task);

	g_clear_error(&run->last);
	if (!g_socket_connection_connect_finish(G_SOCKET_CONNECTION(source), result, &run->last)) {
		g_clear_object(&run->connection);
		try_next(task);
		return;
	}
	run->server = g_new0(AxisOutboundServer, 1);
	run->server->address = g_inet_address_to_string(g_ptr_array_index(run->addresses, run->next - 1));
	/* (The time is the deadline's from here on.) */
	g_socket_set_timeout(g_socket_connection_get_socket(run->connection), 0);
	if (run->config.tls)
		start_tls(task);
	else
		succeed(task, G_IO_STREAM(g_steal_pointer(&run->connection)));
}

/* Nothing is left to try. */
static void
give_up(GTask *task)
{
	Run *run = g_task_get_task_data(task);

	if (run->last != NULL)
		fail(task, g_error_matches(run->last, G_IO_ERROR, G_IO_ERROR_TIMED_OUT) ? AXIS_OUTBOUND_CONNECT_ERROR_TIMEOUT :
			AXIS_OUTBOUND_CONNECT_ERROR_CONNECT, "could not connect to %s (%s)", run->peer, run->last->message);
	else if (run->no_family != NULL)
		fail(task, AXIS_OUTBOUND_CONNECT_ERROR_BINDING, "%s cannot be reached: %s; nothing was sent", run->peer,
			run->no_family);
	else if (run->not_public)
		fail(task, AXIS_OUTBOUND_CONNECT_ERROR_ADDRESS, "%s is not at a public address (it is on this machine or a local "
			"network); refused, and nothing was sent there", run->peer);
	else
		fail(task, AXIS_OUTBOUND_CONNECT_ERROR_NAME, "%s has no address", run->peer);
}

/* The seconds that one of @n addresses gets of the time that is left. */
static guint
share_of_time(
	const Run *run,
	guint      n
){
	gint64 left_us = MAX(run->ends_us - g_get_monotonic_time(), 0);

	return (guint)MAX((left_us / n + G_USEC_PER_SEC / 2) / G_USEC_PER_SEC, 1);
}

static void
on_resolved(
	GObject      *source,
	GAsyncResult *result,
	gpointer      user_data
);

/* Whether @address was tried already, or will be. */
static gboolean
has_address(
	const Run    *run,
	GInetAddress *address
){
	guint i;

	for (i = 0; i < run->addresses->len; i++) {
		if (g_inet_address_equal(g_ptr_array_index(run->addresses, i), address))
			return TRUE;
	}
	return FALSE;
}

/* The host's own addresses, after those to try first: itself, or what its
 * name is looked up as.  Goes on with try_next(). */
static void
look_up(GTask *task)
{
	Run *run = g_task_get_task_data(task);
	g_autoptr(GInetAddress) literal = g_inet_address_new_from_string(run->host);

	run->looked_up = TRUE;
	if (literal != NULL) {
		if (!has_address(run, literal))
			g_ptr_array_add(run->addresses, g_steal_pointer(&literal));
		try_next(task);
	} else {
		g_autoptr(GResolver) resolver = g_resolver_get_default();

		g_resolver_lookup_by_name_async(resolver, run->host, run->cancel, on_resolved, task);
	}
}

/* Connects to the next address that may be connected to. */
static void
try_next(GTask *task)
{
	Run *run = g_task_get_task_data(task);

	while (run->next < run->addresses->len && !g_cancellable_is_cancelled(run->cancel)) {
		GInetAddress *address = g_ptr_array_index(run->addresses, run->next++);
		/* (What the name has is still to come while it was not looked up.) */
		guint after = run->addresses->len - run->next + (run->looked_up ? 0 : 1);
		g_autoptr(GSocket) socket = NULL;
		g_autoptr(GSocketAddress) to = NULL;
		g_autoptr(GError) error = NULL;
		g_autofree gchar *problem = NULL;
		AxisOutboundVerdict verdict;

		if (!may_connect(run, address)) {
			run->not_public = TRUE;
			continue;
		}
		socket = g_socket_new(g_inet_address_get_family(address), G_SOCKET_TYPE_STREAM, G_SOCKET_PROTOCOL_TCP, &error);
		if (socket == NULL) {
			g_clear_error(&run->last);
			run->last = g_steal_pointer(&error);
			continue;
		}
		verdict = tie_socket(run, socket, address, &problem);
		if (verdict == AXIS_OUTBOUND_REFUSE_FAMILY) {
			/* This address alone: the interface may have the family of the
			 * next. */
			g_free(run->no_family);
			run->no_family = g_steal_pointer(&problem);
			continue;
		}
		if (verdict != AXIS_OUTBOUND_PASS && verdict != AXIS_OUTBOUND_BIND) {
			fail(task, AXIS_OUTBOUND_CONNECT_ERROR_BINDING, "%s; nothing was sent to %s", problem != NULL ? problem :
				"the outbound interface cannot be used", run->peer);
			return;
		}
		if (after > 0)
			g_socket_set_timeout(socket, share_of_time(run, after + 1));
		to = g_inet_socket_address_new(address, run->config.port);
		run->connection = g_socket_connection_factory_create_connection(socket);
		g_socket_connection_connect_async(run->connection, to, run->cancel, on_connected, task);
		return;
	}
	if (!run->looked_up && !g_cancellable_is_cancelled(run->cancel))
		look_up(task);
	else
		give_up(task);
}

static void
on_resolved(
	GObject      *source,
	GAsyncResult *result,
	gpointer      user_data
){
	GTask *task = user_data;
	Run *run = g_task_get_task_data(task);
	g_autoptr(GError) error = NULL;
	GList *found = g_resolver_lookup_by_name_finish(G_RESOLVER(source), result, &error);
	GList *l;
	guint n = 0;

	if (error != NULL) {
		fail(task, AXIS_OUTBOUND_CONNECT_ERROR_NAME, "the address of %s could not be looked up (%s)", run->peer,
			error->message);
		return;
	}
	for (l = found; l != NULL && n < AXIS_OUTBOUND_CONNECT_MAX_ADDRESSES; l = l->next) {
		if (has_address(run, l->data))
			continue;
		g_ptr_array_add(run->addresses, g_object_ref(l->data));
		n++;
	}
	g_resolver_free_addresses(found);
	try_next(task);
}

/* Whether @host is a host's name or an address, and nothing more: no port,
 * no zone, no address of the web. */
static gboolean
host_is_plain(const gchar *host)
{
	const gchar *p;

	if (host == NULL || host[0] == '\0' || strlen(host) > MAX_HOST_BYTES)
		return FALSE;
	for (p = host; *p != '\0'; p++) {
		if (!g_ascii_isalnum(*p) && strchr("-_.:", *p) == NULL)
			return FALSE;
	}
	return strchr(host, ':') == NULL || g_hostname_is_ip_address(host);
}

/* The addresses to try first, into @run: whether each is one. */
static gboolean
take_first(
	Run                *run,
	const gchar *const *first
){
	guint i;

	for (i = 0; first != NULL && first[i] != NULL; i++) {
		g_autoptr(GInetAddress) address = host_is_plain(first[i]) ? g_inet_address_new_from_string(first[i]) : NULL;

		if (address == NULL || i == AXIS_OUTBOUND_CONNECT_MAX_ADDRESSES)
			return FALSE;
		if (!has_address(run, address))
			g_ptr_array_add(run->addresses, g_steal_pointer(&address));
	}
	return TRUE;
}

void
axis_outbound_connect_async(
	const AxisOutboundConnectConfig *config,
	GCancellable                    *cancellable,
	GAsyncReadyCallback              callback,
	gpointer                         user_data
){
	Run *run = g_new0(Run, 1);
	GTask *task = g_task_new(NULL, cancellable, callback, user_data);
	guint timeout_ms = config->timeout_ms != 0 ? config->timeout_ms : AXIS_OUTBOUND_CONNECT_DEFAULT_TIMEOUT_MS;

	g_task_set_source_tag(task, axis_outbound_connect_async);
	/* The error is ours, a cancelled one too. */
	g_task_set_check_cancellable(task, FALSE);
	g_task_set_task_data(task, run, (GDestroyNotify)run_free);
	run->config = *config;
	run->host = g_strdup(config->host);
	run->peer = g_strdup(config->peer != NULL ? config->peer : "the server");
	run->config.host = run->host;
	run->config.peer = run->peer;
	run->config.first = NULL;
	run->cancel = g_cancellable_new();
	run->addresses = g_ptr_array_new_with_free_func(g_object_unref);
	if (!host_is_plain(run->host) || run->config.port == 0 || !take_first(run, config->first)) {
		fail(task, AXIS_OUTBOUND_CONNECT_ERROR_CONFIG, "the address of %s is not a host and a port", run->peer);
		return;
	}
	run->ends_us = g_get_monotonic_time() + (gint64)timeout_ms * 1000;
	run->deadline = g_timeout_source_new(timeout_ms);
	g_source_set_callback(run->deadline, on_deadline, run, NULL);
	g_source_attach(run->deadline, g_task_get_context(task));
	if (cancellable != NULL) {
		run->outer = g_object_ref(cancellable);
		run->handler = g_cancellable_connect(cancellable, G_CALLBACK(on_outer_cancel), g_object_ref(run->cancel),
			g_object_unref);
	}
	try_next(task);
}

GIOStream *
axis_outbound_connect_finish(
	GAsyncResult        *result,
	AxisOutboundServer **server,
	GError             **error
){
	Run *run;

	if (server != NULL)
		*server = NULL;
	g_return_val_if_fail(g_task_is_valid(result, NULL), NULL);

	run = g_task_get_task_data(G_TASK(result));
	if (server != NULL)
		*server = g_steal_pointer(&run->server);
	return g_task_propagate_pointer(G_TASK(result), error);
}

static void
on_blocking_done(
	GObject      *source,
	GAsyncResult *result,
	gpointer      user_data
){
	GAsyncResult **done = user_data;

	*done = g_object_ref(result);
}

GIOStream *
axis_outbound_connect(
	const AxisOutboundConnectConfig  *config,
	GCancellable                     *cancellable,
	AxisOutboundServer              **server,
	GError                          **error
){
	g_autoptr(GMainContext) context = g_main_context_new();
	g_autoptr(GAsyncResult) result = NULL;
	GIOStream *stream;

	g_main_context_push_thread_default(context);
	axis_outbound_connect_async(config, cancellable, on_blocking_done, &result);
	while (result == NULL)
		g_main_context_iteration(context, TRUE);
	stream = axis_outbound_connect_finish(result, server, error);
	g_main_context_pop_thread_default(context);
	return stream;
}

/* ── TLS begun on an open connection ────────────────────────────── */

/* A certificate that does not verify is noted, and refused: there is no
 * caller's decision here. */
static gboolean
on_refuse_certificate(
	GTlsConnection       *connection,
	GTlsCertificate      *certificate,
	GTlsCertificateFlags  problems,
	gpointer              user_data
){
	AxisOutboundServer *server = user_data;

	if (server != NULL)
		note_certificate(server, certificate, problems);
	return FALSE;
}

static gboolean
on_handshake_deadline(gpointer cancel)
{
	g_cancellable_cancel(cancel);
	return G_SOURCE_REMOVE;
}

/* The handshake of axis_outbound_start_tls(), within @timeout_ms in all:
 * begun asynchronously on a main context of its own, which a timer and the
 * caller's stop cancel.  *@timed_out when the time ended it. */
static gboolean
handshake_within(
	GTlsConnection  *tls,
	guint            timeout_ms,
	GCancellable    *cancellable,
	gboolean        *timed_out,
	GError         **error
){
	g_autoptr(GMainContext) context = g_main_context_new();
	g_autoptr(GCancellable) cancel = g_cancellable_new();
	g_autoptr(GAsyncResult) result = NULL;
	GSource *timer = NULL;
	gulong handler = 0;
	gboolean ok;

	*timed_out = FALSE;
	g_main_context_push_thread_default(context);
	if (cancellable != NULL)
		handler = g_cancellable_connect(cancellable, G_CALLBACK(on_outer_cancel), g_object_ref(cancel), g_object_unref);
	if (timeout_ms > 0) {
		timer = g_timeout_source_new(timeout_ms);
		g_source_set_callback(timer, on_handshake_deadline, cancel, NULL);
		g_source_attach(timer, context);
	}
	g_tls_connection_handshake_async(tls, G_PRIORITY_DEFAULT, cancel, on_blocking_done, &result);
	while (result == NULL)
		g_main_context_iteration(context, TRUE);
	ok = g_tls_connection_handshake_finish(tls, result, error);
	if (!ok && timer != NULL && g_cancellable_is_cancelled(cancel) && !g_cancellable_is_cancelled(cancellable))
		*timed_out = TRUE;
	if (timer != NULL) {
		g_source_destroy(timer);
		g_source_unref(timer);
	}
	if (handler != 0)
		g_cancellable_disconnect(cancellable, handler);
	g_main_context_pop_thread_default(context);
	return ok;
}

GIOStream *
axis_outbound_start_tls(
	GIOStream           *connection,
	const gchar         *host,
	guint16              port,
	const gchar         *peer,
	AxisOutboundServer  *server,
	guint                timeout_ms,
	GCancellable        *cancellable,
	GError             **error
){
	g_autoptr(GSocketConnectable) identity = NULL;
	g_autoptr(GIOStream) tls = NULL;
	g_autoptr(GError) local = NULL;
	const gchar *who = peer != NULL ? peer : "the server";
	GTlsCertificate *certificate;
	GTlsProtocolVersion version;
	gboolean timed_out = FALSE;

	g_return_val_if_fail(G_IS_IO_STREAM(connection), NULL);

	if (!host_is_plain(host) || g_hostname_is_ip_address(host) || port == 0) {
		g_set_error(error, AXIS_OUTBOUND_CONNECT_ERROR, AXIS_OUTBOUND_CONNECT_ERROR_CONFIG,
			"the name of %s is not a host's name", who);
		return NULL;
	}
	identity = g_network_address_new(host, port);
	tls = g_tls_client_connection_new(connection, identity, &local);
	if (tls == NULL) {
		g_set_error(error, AXIS_OUTBOUND_CONNECT_ERROR, AXIS_OUTBOUND_CONNECT_ERROR_TLS,
			"a secure connection to %s could not be begun (%s)", who, local->message);
		return NULL;
	}
	g_mutex_lock(&testing_lock);
	if (testing_database != NULL)
		g_tls_connection_set_database(G_TLS_CONNECTION(tls), testing_database);
	g_mutex_unlock(&testing_lock);
	g_signal_connect(tls, "accept-certificate", G_CALLBACK(on_refuse_certificate), server);
	if (!handshake_within(G_TLS_CONNECTION(tls), timeout_ms, cancellable, &timed_out, &local)) {
		g_signal_handlers_disconnect_by_func(tls, on_refuse_certificate, server);
		if (g_cancellable_is_cancelled(cancellable))
			g_set_error_literal(error, AXIS_OUTBOUND_CONNECT_ERROR, AXIS_OUTBOUND_CONNECT_ERROR_CANCELLED, "cancelled");
		else if (timed_out)
			g_set_error(error, AXIS_OUTBOUND_CONNECT_ERROR, AXIS_OUTBOUND_CONNECT_ERROR_TIMEOUT,
				"%s did not complete a secure connection in time; nothing was sent", who);
		else if (axis_http_tls_error_is_certificate(local))
			g_set_error(error, AXIS_OUTBOUND_CONNECT_ERROR, AXIS_OUTBOUND_CONNECT_ERROR_CERTIFICATE,
				"%s's certificate was not accepted (%s); nothing was sent", who, local->message);
		else
			g_set_error(error, AXIS_OUTBOUND_CONNECT_ERROR, AXIS_OUTBOUND_CONNECT_ERROR_TLS,
				"%s did not complete a secure connection (%s)", who, local->message);
		return NULL;
	}
	g_signal_handlers_disconnect_by_func(tls, on_refuse_certificate, server);
	version = g_tls_connection_get_protocol_version(G_TLS_CONNECTION(tls));
	if (version != G_TLS_PROTOCOL_VERSION_TLS_1_2 && version != G_TLS_PROTOCOL_VERSION_TLS_1_3) {
		g_set_error(error, AXIS_OUTBOUND_CONNECT_ERROR, AXIS_OUTBOUND_CONNECT_ERROR_TLS,
			"%s offers no TLS of version 1.2 or later; nothing was sent", who);
		return NULL;
	}
	/* (The handshake failed otherwise: the last guard.) */
	certificate = g_tls_connection_get_peer_certificate(G_TLS_CONNECTION(tls));
	if (certificate == NULL || g_tls_connection_get_peer_certificate_errors(G_TLS_CONNECTION(tls)) != 0) {
		g_set_error(error, AXIS_OUTBOUND_CONNECT_ERROR, AXIS_OUTBOUND_CONNECT_ERROR_CERTIFICATE,
			"%s's certificate was not accepted; nothing was sent", who);
		return NULL;
	}
	if (server != NULL)
		note_certificate(server, certificate, 0);
	return g_steal_pointer(&tls);
}

void
axis_outbound_connect_set_testing(
	gboolean      allow_loopback,
	GTlsDatabase *database
){
	g_mutex_lock(&testing_lock);
	testing_loopback = allow_loopback;
	if (database != NULL)
		g_object_ref(database);
	g_clear_object(&testing_database);
	testing_database = database;
	g_mutex_unlock(&testing_lock);
}
