/*
 * axis-http.c - the daemon's only outbound HTTP client
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Moved from compat/axis-compat-http.c when the metadata providers became
 * its second user; its behaviour for the media servers is unchanged (their
 * configs leave the newer fields at NULL, which are the old texts).  The
 * download clients added sessions: a connection that keeps its origin's
 * cookies in memory and, for a download client only, may POST (and PUT and
 * DELETE, when it was given axis_http_session_allow_rest()).
 */

#include "core/axis-http.h"

#include <libsoup/soup.h>
#include <string.h>
#include <sys/socket.h>

#include "core/axis-http-cookie.h"
#include "core/axis-outbound.h"
#include "library/axis-library-name.h"

G_DEFINE_QUARK(axis-http-error-quark, axis_http_error)

#define READ_CHUNK 8192

/* Strings shorter than this are not blanked out of messages. */
#define MIN_SECRET_BYTES AXIS_HTTP_MIN_SECRET_BYTES

struct _AxisHttpSession
{
	AxisHttpPurpose  purpose;
	AxisHttpOrigin   origin;	/* a copy */
	AxisHttpConfig   config;	/* points at the copies here */
	gchar           *auth_header;
	gchar           *auth_value;	/* secret */
	gchar           *token;		/* secret */
	gchar           *peer;
	gchar           *secret_name;
	gchar           *user_agent;
	gchar           *accept;
	GCancellable    *cancellable;	/* owned reference, nullable */
	AxisHttpCookies *cookies;	/* download clients only */
	GPtrArray       *secrets;	/* gchar *, wiped */
	gboolean         rest;		/* axis_http_session_allow_rest() */
};

typedef struct
{
	const AxisHttpConfig *config;
	AxisHttpSession *session;	/* nullable */
	const gchar  *method;
	const gchar  *path;		/* as the caller gave it, for scrubbing */
	const gchar  *content_type;	/* POST */
	GBytes       *request_body;	/* POST, borrowed */
	const gchar  *body_secret;	/* in the body (the login's PIN), blanked out of messages; borrowed */
	const gchar  *peer;
	const gchar  *secret_name;
	AxisHttpResponse *response;	/* nullable */
	GMainContext *context;
	GMainLoop    *loop;
	SoupSession  *soup;
	SoupMessage  *message;
	GCancellable *cancel;
	GError       *error;
	GInputStream *stream;
	GByteArray   *body;
	guint         redirects;
	gsize         max_bytes;
	gsize         taken;		/* handed to the config's take(), in place of @body */
	guint         timeout_ms;
	gboolean      finished;
	gboolean      timed_out;
	gboolean      too_large;
	gboolean      reading_refusal;	/* the body being read is a refusal's, kept in part */
	guint         refusal_status;	/* its status */
	gboolean      keep_refusal;	/* a pinned OAuth or GraphQL request: any 4xx or 5xx body is kept in part */
	gboolean      sent;		/* a request's head was written */
	/* AxisHttpConfig.kept and connect_timeout_ms. */
	AxisHttpKept *kept;		/* held by this run, nullable */
	GSource      *timer;		/* the limit that runs now */
	guint         connect_ms;	/* 0: the one limit is for all of it */
	gboolean      opening;		/* the timer is the connection's */
	gboolean      opened;		/* a connection was made for this run */
	gboolean      reopened;		/* the request was sent again on a new one */
	gboolean      pending;		/* the library has not given the request back */
	gboolean      draining;		/* an error's body is read, to keep the connection */
	gint64        started_us;	/* what @connect_ms counts from */
	gint64        last_sent_us;	/* when a head was last written, 0 for never */
	/* A release's fetch (axis_http_fetch_release()): its one redirect off
	 * the origin, to the indexer's site. */
	gboolean      offsite_allowed;
	gboolean      offsite;		/* the request now goes to the indexer's site */
	gchar        *offsite_url;	/* SECRET (the indexer's key is in it), wiped */
	SoupSession  *offsite_soup;	/* its own: nothing of the first is shared */
	/* An image's request (AxisHttpConfig.redirect_hosts): its redirects off
	 * the origin, each to a listed host. */
	gboolean      listed_allowed;
	guint         offsite_hops;
	gboolean      address_checked;	/* the address connected to was found public */
	/* outbound.bind (core/axis-outbound.h), for a run it may apply to. */
	guint         bound;		/* connections tied to the outbound interface */
	guint         let_through;	/* connections not refused by the binding */
	gchar        *bind_problem;	/* why a connection of one family was not made */
	gchar         buffer[READ_CHUNK];
} Run;

/* The longest body of an error read to keep its connection. */
#define DRAIN_BYTES (64 * 1024)
/* How long a kept connection stays open unused. */
#define KEPT_IDLE_MS 90000
/* How often one that is open and unused is looked at: outbound.bind closes
 * it. */
#define KEPT_CHECK_US G_USEC_PER_SEC
/* An HTTP/2 connection is its thread's alone in libsoup, and a kept one's
 * requests come from any thread: without soup_message_set_force_http1()
 * nothing is kept. */
#define KEEPS_CONNECTIONS SOUP_CHECK_VERSION(3, 4, 0)
/* The most waited for a cancelled request on one to be given back. */
#define KEPT_END_MS 1000

struct _AxisHttpKept
{
	GMutex        lock;
	GCond         changed;
	gboolean      taken;	/* (lock) a request is on it, and has the two below alone */
	GMainContext *context;	/* (lock) its sources' */
	SoupSession  *soup;	/* (lock) nullable: none open */
	gint64        used_us;	/* (lock) when a request last left it */
	guint         idle_ms;	/* (lock) */
	AxisOutboundTraffic traffic;	/* (lock) the last request's */
	GThread      *watch;	/* (lock) nullable: closes it when it is unused for too long */
	gboolean      ending;	/* (lock) */
};

/* The tests' allowances for the followed redirect (axis_http_set_offsite_testing()). */
static GMutex        testing_lock;
static gboolean      testing_loopback;	/* (testing_lock) */
static GTlsDatabase *testing_database;	/* (testing_lock) owned, nullable */

/* ── Messages ───────────────────────────────────────────────────── */

/* @secret blanked out of @text, a cleaned text (control characters made
 * spaces): also where a server gave it back with a control character or a
 * space inside it (axis_http_blank_spaced()). */
static gchar *
blank(
	gchar       *text,
	const gchar *secret
){
	if (secret == NULL || strlen(secret) < MIN_SECRET_BYTES)
		return text;
	return axis_http_blank_spaced(text, secret);
}

/* The longer of @n and @text's bytes. */
static gsize
longer(
	gsize        n,
	const gchar *text
){
	return text != NULL ? MAX(n, strlen(text)) : n;
}

/* How far past the cut a text is cleaned before its secrets are blanked out:
 * one that begins before the cut ends within this. */
static guint
room_for(
	guint  max_chars,
	gsize  secret_bytes
){
	return (guint)MIN((gsize)max_chars + secret_bytes, (gsize)G_MAXUINT / 8);
}

gchar *
axis_http_scrub(
	const gchar *text,
	const gchar *token,
	guint        max_chars
){
	g_autofree gchar *clean = NULL;

	if (token == NULL || token[0] == '\0')
		return axis_library_text_clean(text != NULL ? text : "", max_chars);
	/* Blanked before the cut: a token that the cut ends is found no more.
	 * And cleaned first: a token given back with a control character inside
	 * it is a token with a space then, which the blanking passes by. */
	clean = axis_library_text_clean(text != NULL ? text : "", room_for(max_chars, strlen(token)));
	if (strlen(token) >= MIN_SECRET_BYTES) {
		clean = blank(clean, token);
	} else {
		gchar **parts = g_strsplit(clean, token, -1);

		g_free(clean);
		clean = g_strjoinv("***", parts);
		g_strfreev(parts);
	}
	return axis_library_text_clean(clean, max_chars);
}

gchar *
axis_http_scrub_queries(const gchar *text)
{
	GString *out = g_string_new(NULL);
	const gchar *p;

	for (p = text != NULL ? text : ""; *p != '\0'; p++) {
		if (*p != '?') {
			g_string_append_c(out, *p);
			continue;
		}
		g_string_append(out, "?***");
		while (p[1] != '\0' && p[1] != ' ' && p[1] != '\t' && p[1] != '\n' && p[1] != ')' && p[1] != '"' &&
		       p[1] != '\'')
			p++;
	}
	return g_string_free(out, FALSE);
}

/* Everything a message of @run must not hold, blanked out. */
static gchar *
scrub_message(
	Run         *run,
	const gchar *text
){
	gsize longest = 0;
	gchar *out;
	gchar *cut;
	const gchar *query;
	guint i;

	longest = longer(longest, run->config->token);
	longest = longer(longest, run->config->auth_value);
	longest = longer(longest, run->body_secret);
	longest = longer(longest, run->path);
	longest = longer(longest, run->offsite_url);
	if (run->session != NULL) {
		for (i = 0; i < run->session->secrets->len; i++)
			longest = longer(longest, g_ptr_array_index(run->session->secrets, i));
		if (run->session->cookies != NULL)
			longest = MAX(longest, (gsize)AXIS_HTTP_MAX_COOKIE_VALUE);
	}
	/* Every secret is blanked out before the cut at 300 characters: one that
	 * the cut ends would no longer be found whole. */
	out = axis_http_scrub(text, run->config->token, room_for(300, longest));
	out = blank(out, run->config->auth_value);
	out = blank(out, run->body_secret);
	if (run->path != NULL && (query = strchr(run->path, '?')) != NULL && query[1] != '\0')
		out = blank(out, query + 1);
	/* The indexer's address and its query, which hold its key. */
	if (run->offsite_url != NULL) {
		out = blank(out, run->offsite_url);
		if ((query = strchr(run->offsite_url, '?')) != NULL && query[1] != '\0')
			out = blank(out, query + 1);
	}
	if (run->session != NULL) {
		gchar *scrubbed;

		for (i = 0; i < run->session->secrets->len; i++)
			out = blank(out, g_ptr_array_index(run->session->secrets, i));
		if (run->session->cookies != NULL) {
			scrubbed = axis_http_cookies_scrub(run->session->cookies, out);
			g_free(out);
			out = scrubbed;
		}
	}
	cut = axis_library_text_clean(out, 300);
	g_free(out);
	return cut;
}

void
axis_http_response_clear(AxisHttpResponse *response)
{
	if (response == NULL)
		return;
	g_clear_pointer(&response->content_type, g_free);
	g_clear_pointer(&response->location, g_free);
	g_clear_pointer(&response->refusal, g_free);
	g_clear_pointer(&response->ratelimit_policy, g_free);
	g_clear_pointer(&response->ratelimit, g_free);
	response->status = 0;
	response->retry_after_s = -1;
	response->ratelimit_wait_s = -1;
	response->ratelimit_zone[0] = '\0';
	response->sent = FALSE;
	response->offsite = FALSE;
	response->challenged = FALSE;
	response->unconnected = FALSE;
}

static void
fail(
	Run          *run,
	AxisHttpError code,
	const gchar  *format,
	...
) G_GNUC_PRINTF(3, 4);

static void
fail(
	Run          *run,
	AxisHttpError code,
	const gchar  *format,
	...
){
	va_list args;
	g_autofree gchar *text = NULL;
	g_autofree gchar *clean = NULL;

	if (run->finished)
		return;
	va_start(args, format);
	text = g_strdup_vprintf(format, args);
	va_end(args);
	clean = scrub_message(run, text);
	g_set_error_literal(&run->error, AXIS_HTTP_ERROR, (gint)code, clean);
	if (run->response != NULL && run->opening && code != AXIS_HTTP_ERROR_CANCELLED)
		run->response->unconnected = TRUE;
	run->finished = TRUE;
	g_cancellable_cancel(run->cancel);
	g_main_loop_quit(run->loop);
}

static void
succeed(Run *run)
{
	if (run->finished)
		return;
	run->finished = TRUE;
	g_main_loop_quit(run->loop);
}

gboolean
axis_http_tls_error_is_certificate(const GError *error)
{
	return error != NULL && error->domain == G_TLS_ERROR &&
	       (error->code == G_TLS_ERROR_BAD_CERTIFICATE || error->code == G_TLS_ERROR_CERTIFICATE_REQUIRED);
}

/* No connection within its limit. */
static void
fail_connecting(Run *run)
{
	fail(run, AXIS_HTTP_ERROR_TIMEOUT, "%s took too long to connect", run->peer);
}

/* An answer that is an error: the origin's, or the indexer's site's, which
 * never saw the source's key (its 401 is its own). */
static void
fail_status(
	Run  *run,
	guint status
){
	if ((status == 401 || status == 403) && !run->offsite)
		fail(run, AXIS_HTTP_ERROR_STATUS, "%s answered %u: the %s was refused", run->peer, status,
			run->secret_name);
	else
		fail(run, AXIS_HTTP_ERROR_STATUS, "%s answered %u", run->peer, status);
}

/* An error from the library, as ours. */
static void
fail_from(
	Run          *run,
	const GError *error
){
	g_autofree gchar *said = axis_http_scrub_queries(error->message);

	if (run->opening && g_error_matches(error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT)) {
		fail_connecting(run);
	} else if (run->timed_out) {
		fail(run, AXIS_HTTP_ERROR_TIMEOUT, "%s did not finish answering in time", run->peer);
	} else if (run->too_large) {
		fail(run, AXIS_HTTP_ERROR_TOO_LARGE, "%s's answer is larger than the limit", run->peer);
	} else if (g_cancellable_is_cancelled(run->config->cancellable)) {
		fail(run, AXIS_HTTP_ERROR_CANCELLED, "cancelled");
	} else if (error->domain == G_TLS_ERROR && !axis_http_tls_error_is_certificate(error)) {
		/* The handshake was dropped or never finished: not a certificate fault. */
		fail(run, AXIS_HTTP_ERROR_TLS, "%s did not complete a secure connection (%s); this is a fault at the "
			"site or on the way to it, and Axis will try again", run->peer, said);
	} else if ((run->offsite || run->config->public_only) && error->domain == G_TLS_ERROR) {
		/* No setting accepts the indexer's certificate: it must verify. */
		fail(run, AXIS_HTTP_ERROR_TLS, "%s's certificate was not accepted (%s); it must be valid for the system's "
			"certificate authorities, and a self-signed one is never accepted there", run->peer, said);
	} else if (error->domain == G_TLS_ERROR) {
		fail(run, AXIS_HTTP_ERROR_TLS, "%s's certificate was not accepted (%s); "
			"if it is self-signed, allow that in the settings", run->peer, said);
	} else if (run->bind_problem != NULL && run->let_through == 0) {
		/* Every address of the server was of a family the outbound
		 * interface has no address of: no connection was made. */
		fail(run, AXIS_HTTP_ERROR_CONNECT, "%s cannot be reached: %s; nothing was sent", run->peer,
			run->bind_problem);
	} else {
		fail(run, AXIS_HTTP_ERROR_CONNECT, "could not get an answer from %s (%s)", run->peer, said);
	}
}

/* ── Public addresses ───────────────────────────────────────────── */

/* Whether the IPv4 address @a (four bytes, network order) is public. */
static gboolean
ipv4_is_public(const guint8 *a)
{
	static const struct
	{
		guint32 net;
		guint   bits;
	} local[] = {
		{ 0x00000000, 8 },	/* 0.0.0.0/8: this network, unspecified */
		{ 0x0a000000, 8 },	/* 10.0.0.0/8: private */
		{ 0x64400000, 10 },	/* 100.64.0.0/10: shared (carrier-grade NAT) */
		{ 0x7f000000, 8 },	/* 127.0.0.0/8: loopback */
		{ 0xa9fe0000, 16 },	/* 169.254.0.0/16: link-local */
		{ 0xac100000, 12 },	/* 172.16.0.0/12: private */
		{ 0xc0000000, 24 },	/* 192.0.0.0/24: protocol assignments */
		{ 0xc0000200, 24 },	/* 192.0.2.0/24: documentation */
		{ 0xc0586300, 24 },	/* 192.88.99.0/24: 6to4 relays */
		{ 0xc0a80000, 16 },	/* 192.168.0.0/16: private */
		{ 0xc6120000, 15 },	/* 198.18.0.0/15: benchmarking */
		{ 0xc6336400, 24 },	/* 198.51.100.0/24: documentation */
		{ 0xcb007100, 24 },	/* 203.0.113.0/24: documentation */
		{ 0xe0000000, 4 },	/* 224.0.0.0/4: multicast */
		{ 0xf0000000, 4 }	/* 240.0.0.0/4: reserved, and the broadcast address */
	};
	guint32 value = ((guint32)a[0] << 24) | ((guint32)a[1] << 16) | ((guint32)a[2] << 8) | (guint32)a[3];
	guint i;

	for (i = 0; i < G_N_ELEMENTS(local); i++) {
		guint32 mask = 0xffffffffu << (32 - local[i].bits);

		if ((value & mask) == local[i].net)
			return FALSE;
	}
	return TRUE;
}

/* Whether the IPv6 address @a (sixteen bytes) is public: global unicast
 * outside the special ranges, with an IPv4 address inside judged as one. */
static gboolean
ipv6_is_public(const guint8 *a)
{
	static const guint8 zeros[16] = { 0 };

	/* ::ffff:0:0/96, IPv4-mapped: the IPv4 address it is. */
	if (memcmp(a, zeros, 10) == 0 && a[10] == 0xff && a[11] == 0xff)
		return ipv4_is_public(a + 12);
	/* 64:ff9b::/96, NAT64: reaches the IPv4 address inside. */
	if (a[0] == 0x00 && a[1] == 0x64 && a[2] == 0xff && a[3] == 0x9b && memcmp(a + 4, zeros, 8) == 0)
		return ipv4_is_public(a + 12);
	/* 2002::/16, 6to4: the IPv4 address in its second to fifth bytes. */
	if (a[0] == 0x20 && a[1] == 0x02)
		return ipv4_is_public(a + 2);
	/* 2001:db8::/32 documentation; 2001::/32 Teredo, which tunnels to an
	 * address that cannot be seen here. */
	if (a[0] == 0x20 && a[1] == 0x01 && ((a[2] == 0x0d && a[3] == 0xb8) || (a[2] == 0x00 && a[3] == 0x00)))
		return FALSE;
	/* Only global unicast, 2000::/3, is public: that leaves out ::/128
	 * (unspecified), ::1 (loopback), ::/96 (the old IPv4-compatible forms),
	 * 100::/64 (discard), fc00::/7 (unique local), fe80::/10 (link-local),
	 * fec0::/10 (site-local) and ff00::/8 (multicast). */
	return (a[0] & 0xe0) == 0x20;
}

gboolean
axis_http_address_is_public(GInetAddress *address)
{
	const guint8 *bytes;

	g_return_val_if_fail(G_IS_INET_ADDRESS(address), FALSE);

	bytes = g_inet_address_to_bytes(address);
	switch (g_inet_address_get_family(address)) {
	case G_SOCKET_FAMILY_IPV4:
		return ipv4_is_public(bytes);
	case G_SOCKET_FAMILY_IPV6:
		return ipv6_is_public(bytes);
	default:
		return FALSE;
	}
}

/* A loopback address, IPv4 or IPv6, or IPv4 loopback inside IPv6. */
static gboolean
is_loopback(GInetAddress *address)
{
	static const guint8 zeros[16] = { 0 };
	const guint8 *a = g_inet_address_to_bytes(address);

	if (g_inet_address_get_family(address) == G_SOCKET_FAMILY_IPV4)
		return a[0] == 127;
	if (memcmp(a, zeros, 15) == 0 && a[15] == 1)
		return TRUE;
	return memcmp(a, zeros, 10) == 0 && a[10] == 0xff && a[11] == 0xff && a[12] == 127;
}

void
axis_http_set_offsite_testing(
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

/* Whether a connection may be made to @address: a public one, or, for the
 * tests, loopback when they allowed it. */
static gboolean
may_connect(GSocketAddress *address)
{
	GInetAddress *inet;
	gboolean allowed;

	if (address == NULL || !G_IS_INET_SOCKET_ADDRESS(address))
		return FALSE;
	inet = g_inet_socket_address_get_address(G_INET_SOCKET_ADDRESS(address));
	if (axis_http_address_is_public(inet))
		return TRUE;
	g_mutex_lock(&testing_lock);
	allowed = testing_loopback && is_loopback(inet);
	g_mutex_unlock(&testing_lock);
	return allowed;
}

/* ── The outbound binding ───────────────────────────────────────── */

AxisOutboundDestination
axis_http_address_destination(GInetAddress *address)
{
	g_return_val_if_fail(G_IS_INET_ADDRESS(address), AXIS_OUTBOUND_TO_PUBLIC);

	if (is_loopback(address))
		return AXIS_OUTBOUND_TO_LOOPBACK;
	return axis_http_address_is_public(address) ? AXIS_OUTBOUND_TO_PUBLIC : AXIS_OUTBOUND_TO_LOCAL;
}

/*
 * Each TCP connection of a run that outbound.bind may apply to, at
 * "connecting": the socket exists and connect() has not been called (GLib
 * gives the address it is about to connect to).  Whether the binding
 * applies is judged on that address; then the interface's state is read
 * now, and the socket is tied to the interface and its address, or closed
 * there and then, so that the connection is never made.  The run fails
 * unless only this address's family was missing (the server's other
 * addresses are still tried).
 */
static void
on_bind_event(
	SoupMessage        *message,
	GSocketClientEvent  event,
	GIOStream          *connection,
	gpointer            user_data
){
	Run *run = user_data;
	AxisOutboundTarget target;
	AxisOutboundScope scope;
	AxisOutboundState state;
	AxisOutboundVerdict verdict;
	AxisOutboundDestination destination;
	GSocketAddress *address = NULL;
	GSocket *socket;
	g_autofree gchar *problem = NULL;
	gint family;

	if (event != G_SOCKET_CLIENT_CONNECTING || run->finished)
		return;
	if (!G_IS_SOCKET_CONNECTION(connection)) {
		fail(run, AXIS_HTTP_ERROR_CONNECT, "the connection to %s could not be checked against the outbound "
			"interface; refused, and nothing was sent", run->peer);
		return;
	}
	socket = g_socket_connection_get_socket(G_SOCKET_CONNECTION(connection));
	address = g_socket_connection_get_remote_address(G_SOCKET_CONNECTION(connection), NULL);
	if (address == NULL || !G_IS_INET_SOCKET_ADDRESS(address)) {
		g_clear_object(&address);
		g_socket_close(socket, NULL);
		fail(run, AXIS_HTTP_ERROR_CONNECT, "the connection to %s could not be checked against the outbound "
			"interface; refused, and nothing was sent", run->peer);
		return;
	}
	axis_outbound_get_config(&target, &scope);
	family = g_socket_get_family(socket) == G_SOCKET_FAMILY_IPV6 ? AF_INET6 : AF_INET;
	destination = axis_http_address_destination(g_inet_socket_address_get_address(G_INET_SOCKET_ADDRESS(address)));
	g_object_unref(address);
	if (!axis_outbound_applies(&target, scope, run->config->traffic, destination)) {
		run->let_through++;
		return;
	}
	axis_outbound_read(&state);
	verdict = axis_outbound_decide(&target, scope, run->config->traffic, destination, family, &state, &problem);
	switch (verdict) {
	case AXIS_OUTBOUND_PASS:
		run->let_through++;
		return;
	case AXIS_OUTBOUND_BIND:
		if (axis_outbound_bind_socket(g_socket_get_fd(socket), family, &state, &problem)) {
			run->bound++;
			run->let_through++;
			return;
		}
		break;
	case AXIS_OUTBOUND_REFUSE_FAMILY:
		/* This connection only: the server may have an address of the other
		 * family, which GLib tries next. */
		g_socket_close(socket, NULL);
		g_free(run->bind_problem);
		run->bind_problem = g_steal_pointer(&problem);
		return;
	case AXIS_OUTBOUND_REFUSE:
	default:
		break;
	}
	g_socket_close(socket, NULL);
	fail(run, AXIS_HTTP_ERROR_CONNECT, "%s; nothing was sent to %s", problem != NULL ? problem :
		"the outbound interface cannot be used", run->peer);
}

/* Just before a request is written: when its address is one the binding
 * applies to, a connection of this run must have been tied to the outbound
 * interface (every connection of the run's sessions is made by them, so this
 * holds while on_bind_event() does; it is the last guard). */
static void
on_bind_starting(
	SoupMessage *message,
	gpointer     user_data
){
	Run *run = user_data;
	AxisOutboundTarget target;
	AxisOutboundScope scope;
	GSocketAddress *address = soup_message_get_remote_address(message);
	gboolean applies = TRUE;

	if (run->finished)
		return;
	axis_outbound_get_config(&target, &scope);
	if (address != NULL && G_IS_INET_SOCKET_ADDRESS(address))
		applies = axis_outbound_applies(&target, scope, run->config->traffic,
			axis_http_address_destination(g_inet_socket_address_get_address(G_INET_SOCKET_ADDRESS(address))));
	if (applies && run->bound == 0)
		fail(run, AXIS_HTTP_ERROR_CONNECT, "the connection to %s was not tied to the outbound interface; refused, "
			"and nothing was sent", run->peer);
}

/* The binding's handlers, on a message of a run it may apply to. */
static void
watch_binding(Run *run)
{
	if (!axis_outbound_may_apply(run->config->traffic))
		return;
	g_signal_connect(run->message, "network-event", G_CALLBACK(on_bind_event), run);
	g_signal_connect(run->message, "starting", G_CALLBACK(on_bind_starting), run);
}

/* ── The exchange ───────────────────────────────────────────────── */

static void
send_request(
	Run         *run,
	const gchar *url,
	const gchar *const *headers
);

static void
start_timer(
	Run  *run,
	guint timeout_ms
);

static void
start_opening(Run *run);

static void
send_offsite(Run *run);

static void
on_read(
	GObject      *source,
	GAsyncResult *result,
	gpointer      user_data
){
	Run *run = user_data;
	g_autoptr(GError) error = NULL;
	gssize n = g_input_stream_read_finish(G_INPUT_STREAM(source), result, &error);

	if (run->finished)
		return;
	if (run->draining) {
		run->taken += n > 0 ? (gsize)n : 0;
		if (n > 0 && run->taken <= DRAIN_BYTES) {
			g_input_stream_read_async(run->stream, run->buffer, READ_CHUNK, G_PRIORITY_DEFAULT, run->cancel,
				on_read, run);
			return;
		}
		/* (Not read to its end: the connection cannot be used again.) */
		if (n == 0)
			run->draining = FALSE;
		fail_status(run, run->refusal_status);
		return;
	}
	if (run->reading_refusal) {
		/* A 403: the first bytes are kept for the caller, and it fails whatever
		 * becomes of the rest. */
		if (n > 0) {
			gsize room = AXIS_HTTP_REFUSAL_BYTES - run->body->len;

			g_byte_array_append(run->body, (const guint8 *)run->buffer, (guint)MIN((gsize)n, room));
			if (run->body->len < AXIS_HTTP_REFUSAL_BYTES) {
				g_input_stream_read_async(run->stream, run->buffer, READ_CHUNK, G_PRIORITY_DEFAULT, run->cancel,
					on_read, run);
				return;
			}
		}
		if (run->body->len > 0)
			run->response->refusal = g_strndup((const gchar *)run->body->data, run->body->len);
		if (run->refusal_status == 401 || run->refusal_status == 403)
			fail(run, AXIS_HTTP_ERROR_STATUS, "%s answered %u: the %s was refused", run->peer, run->refusal_status,
				run->secret_name);
		else
			fail(run, AXIS_HTTP_ERROR_STATUS, "%s answered %u", run->peer, run->refusal_status);
		return;
	}
	if (n < 0) {
		fail_from(run, error);
		return;
	}
	if (n == 0) {
		succeed(run);
		return;
	}
	if (run->body->len + run->taken + (gsize)n > run->max_bytes) {
		run->too_large = TRUE;
		fail(run, AXIS_HTTP_ERROR_TOO_LARGE, "%s's answer is larger than the limit", run->peer);
		return;
	}
	if (run->config->public_only && run->config->take != NULL) {
		run->taken += (gsize)n;
		if (!run->config->take((const guint8 *)run->buffer, (gsize)n, run->config->take_data)) {
			fail(run, AXIS_HTTP_ERROR_FAILED, "the answer of %s was not taken to its end", run->peer);
			return;
		}
	} else {
		g_byte_array_append(run->body, (const guint8 *)run->buffer, (guint)n);
	}
	g_input_stream_read_async(run->stream, run->buffer, READ_CHUNK, G_PRIORITY_DEFAULT, run->cancel, on_read, run);
}

/* Whether @target is the configured origin (scheme, host and port). */
static gboolean
same_origin(
	const AxisHttpOrigin *origin,
	GUri                 *target
){
	const gchar *scheme = g_uri_get_scheme(target);
	const gchar *host = g_uri_get_host(target);
	gint port = g_uri_get_port(target);

	if (scheme == NULL || host == NULL)
		return FALSE;
	if (g_ascii_strcasecmp(scheme, origin->https ? "https" : "http") != 0)
		return FALSE;
	if (g_ascii_strcasecmp(host, origin->host) != 0)
		return FALSE;
	if (port < 0)
		port = (gint)(origin->https ? 443 : 80);
	if ((guint)port != origin->port)
		return FALSE;
	if (g_uri_get_user(target) != NULL || g_uri_get_password(target) != NULL)
		return FALSE;
	return TRUE;
}

/* Keeps a refused redirect's Location for the caller, when it is plain
 * printable ASCII (no space, no control character): the caller reads it
 * and never requests it. */
static void
note_location(
	Run         *run,
	const gchar *location
){
	const gchar *p;

	if (run->response == NULL)
		return;
	g_clear_pointer(&run->response->location, g_free);
	for (p = location; *p != '\0'; p++) {
		if ((guchar)*p <= 0x20 || (guchar)*p >= 0x7f)
			return;
	}
	run->response->location = g_strdup(location);
}

/* Plain printable ASCII: no space, no control character, nothing beyond. */
static gboolean
plain_ascii(const gchar *text)
{
	const gchar *p;

	for (p = text; *p != '\0'; p++) {
		if ((guchar)*p <= 0x20 || (guchar)*p >= 0x7f)
			return FALSE;
	}
	return TRUE;
}

/*
 * The one redirect a release's fetch may follow off the origin, to the
 * indexer's own site, under the rules of axis_http_fetch_release().  Where
 * it points is kept for this request only: the indexer's key is in it.
 */
static void
follow_offsite(
	Run         *run,
	const gchar *location,
	GUri        *target
){
	const gchar *scheme = g_uri_get_scheme(target);
	g_autoptr(GUri) exact = NULL;

	if (scheme == NULL || g_ascii_strcasecmp(scheme, "https") != 0) {
		/* A magnet link is the caller's to read; nothing else is taken. */
		note_location(run, location);
		fail(run, AXIS_HTTP_ERROR_REDIRECT,
			"%s redirected to an address that is not https; refused, and nothing was sent there", run->peer);
		return;
	}
	/* The address as it was written, %-encoding and all (a key can hold
	 * "%2B"), less any fragment, which is never sent. */
	exact = g_uri_parse_relative(soup_message_get_uri(run->message), location, G_URI_FLAGS_ENCODED, NULL);
	if (exact == NULL || !plain_ascii(location) || g_uri_get_host(exact) == NULL || g_uri_get_host(exact)[0] == '\0' ||
	    g_uri_get_user(exact) != NULL || g_uri_get_password(exact) != NULL) {
		fail(run, AXIS_HTTP_ERROR_REDIRECT,
			"%s redirected to an address that cannot be used; refused, and nothing was sent there", run->peer);
		return;
	}
	run->offsite_url = g_uri_to_string_partial(exact, G_URI_HIDE_FRAGMENT);
	run->offsite = TRUE;
	run->peer = "the indexer's site";
	if (run->response != NULL)
		run->response->offsite = TRUE;
	g_clear_object(&run->stream);
	send_offsite(run);
}

/* Whether @host is one of @hosts: a name matched whole, or under ".name". */
static gboolean
host_listed(
	const gchar *const *hosts,
	const gchar        *host
){
	gsize n = strlen(host);
	guint i;

	if (n == 0 || n > 253 || host[n - 1] == '.')
		return FALSE;
	for (i = 0; hosts != NULL && hosts[i] != NULL; i++) {
		const gchar *entry = hosts[i];
		gsize m = strlen(entry);

		if (entry[0] == '.') {
			/* Under it: at least one label before the dot. */
			if (m > 1 && n > m && g_ascii_strcasecmp(host + n - m, entry) == 0 && host[n - m - 1] != '.')
				return TRUE;
		} else if (m > 0 && g_ascii_strcasecmp(host, entry) == 0) {
			return TRUE;
		}
	}
	return FALSE;
}

/*
 * A redirect of an image's request (AxisHttpConfig.redirect_hosts) off its
 * origin: over https, to a host the caller listed, at most
 * %AXIS_HTTP_MAX_IMAGE_REDIRECTS times, sent as a release's site is
 * (send_offsite()).  The request carries no secret: there is none to keep
 * from the host.
 */
static void
follow_listed(
	Run         *run,
	const gchar *location,
	GUri        *target
){
	const gchar *scheme = g_uri_get_scheme(target);
	const gchar *host = g_uri_get_host(target);
	g_autoptr(GUri) exact = NULL;

	if (run->offsite_hops >= AXIS_HTTP_MAX_IMAGE_REDIRECTS) {
		fail(run, AXIS_HTTP_ERROR_REDIRECT, "%s redirected too many times", run->peer);
		return;
	}
	if (scheme == NULL || g_ascii_strcasecmp(scheme, "https") != 0 || host == NULL ||
	    !host_listed(run->config->redirect_hosts, host)) {
		fail(run, AXIS_HTTP_ERROR_REDIRECT,
			"%s redirected to an address that is not one of its image hosts; refused, and nothing was sent there",
			run->peer);
		return;
	}
	exact = g_uri_parse_relative(soup_message_get_uri(run->message), location, G_URI_FLAGS_ENCODED, NULL);
	if (exact == NULL || !plain_ascii(location) || g_uri_get_host(exact) == NULL ||
	    g_ascii_strcasecmp(g_uri_get_host(exact), host) != 0 || g_uri_get_user(exact) != NULL ||
	    g_uri_get_password(exact) != NULL) {
		fail(run, AXIS_HTTP_ERROR_REDIRECT,
			"%s redirected to an address that cannot be used; refused, and nothing was sent there", run->peer);
		return;
	}
	if (run->offsite_url != NULL) {
		memset(run->offsite_url, 0, strlen(run->offsite_url));
		g_clear_pointer(&run->offsite_url, g_free);
	}
	run->offsite_url = g_uri_to_string_partial(exact, G_URI_HIDE_FRAGMENT);
	run->offsite = TRUE;
	run->offsite_hops++;
	run->peer = "the image's host";
	if (run->response != NULL)
		run->response->offsite = TRUE;
	g_clear_object(&run->stream);
	send_offsite(run);
}

static void
follow_redirect(Run *run)
{
	SoupMessageHeaders *headers = soup_message_get_response_headers(run->message);
	const gchar *location = soup_message_headers_get_one(headers, "Location");
	g_autoptr(GUri) target = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *url = NULL;

	/* A body is sent once, to the address it was meant for: a POST is
	 * never sent again, wherever the redirect points. */
	if (strcmp(run->method, SOUP_METHOD_GET) != 0) {
		fail(run, AXIS_HTTP_ERROR_REDIRECT,
			"%s answered with a redirect; a request with a body is never sent again, so it was not followed",
			run->peer);
		return;
	}
	if (location == NULL || strlen(location) > AXIS_HTTP_MAX_LOCATION_BYTES) {
		fail(run, AXIS_HTTP_ERROR_REDIRECT, "%s redirected without saying where", run->peer);
		return;
	}
	/* The indexer's site answers once and is not followed further: one
	 * redirect off the origin, and no more of any kind. */
	if (run->offsite && run->listed_allowed) {
		target = g_uri_parse_relative(soup_message_get_uri(run->message), location, G_URI_FLAGS_NONE, &error);
		if (target != NULL) {
			follow_listed(run, location, target);
			return;
		}
	}
	if (run->offsite) {
		note_location(run, location);
		fail(run, AXIS_HTTP_ERROR_REDIRECT, "%s redirected again; only one redirect is followed, so this was not",
			run->peer);
		return;
	}
	target = g_uri_parse_relative(soup_message_get_uri(run->message), location, G_URI_FLAGS_NONE, &error);
	if (target != NULL && !same_origin(run->config->origin, target) && run->offsite_allowed) {
		follow_offsite(run, location, target);
		return;
	}
	if (target != NULL && !same_origin(run->config->origin, target) && run->listed_allowed) {
		follow_listed(run, location, target);
		return;
	}
	if (target == NULL || !same_origin(run->config->origin, target)) {
		note_location(run, location);
		fail(run, AXIS_HTTP_ERROR_REDIRECT,
			"%s redirected to a different address; refused, and the %s was not sent there", run->peer,
			run->secret_name);
		return;
	}
	if (run->config->public_only && run->config->no_redirect) {
		note_location(run, location);
		fail(run, AXIS_HTTP_ERROR_REDIRECT, "%s redirected; this address is asked alone, so it was not followed",
			run->peer);
		return;
	}
	if (run->redirects >= AXIS_HTTP_MAX_REDIRECTS) {
		fail(run, AXIS_HTTP_ERROR_REDIRECT, "%s redirected too many times", run->peer);
		return;
	}
	run->redirects++;
	url = g_uri_to_string(target);
	g_clear_object(&run->stream);
	send_request(run, url, NULL);
}

gint64
axis_http_parse_retry_after(
	const gchar *value,
	gint64       now_s
){
	const gchar *p;
	gint64 seconds = 0;
	g_autoptr(GDateTime) when = NULL;

	if (value == NULL)
		return -1;
	while (*value == ' ' || *value == '\t')
		value++;
	if (*value == '\0' || strlen(value) > 64)
		return -1;
	if (g_ascii_isdigit(*value)) {
		for (p = value; g_ascii_isdigit(*p); p++) {
			if (seconds < AXIS_HTTP_MAX_RETRY_AFTER_S)
				seconds = seconds * 10 + (*p - '0');
		}
		while (*p == ' ' || *p == '\t')
			p++;
		if (*p != '\0')
			return -1;
		return MIN(seconds, (gint64)AXIS_HTTP_MAX_RETRY_AFTER_S);
	}
	when = soup_date_time_new_from_http_string(value);
	if (when == NULL)
		return -1;
	seconds = g_date_time_to_unix(when) - now_s;
	return CLAMP(seconds, 0, (gint64)AXIS_HTTP_MAX_RETRY_AFTER_S);
}

gint64
axis_http_parse_ratelimit_reset(
	const gchar *value,
	gint64       now_s
){
	const gchar *p;
	gint64 reset = 0;

	if (value == NULL)
		return -1;
	while (*value == ' ' || *value == '\t')
		value++;
	if (!g_ascii_isdigit(*value) || strlen(value) > 20)
		return -1;
	for (p = value; g_ascii_isdigit(*p); p++) {
		/* Far beyond any real time: stop growing, the clamp decides. */
		if (reset < G_MAXINT64 / 100)
			reset = reset * 10 + (*p - '0');
	}
	while (*p == ' ' || *p == '\t')
		p++;
	if (*p != '\0')
		return -1;
	return CLAMP(reset - now_s, 0, (gint64)AXIS_HTTP_MAX_RETRY_AFTER_S);
}

/* A RateLimit header as it is kept: printable ASCII within the limit. */
static gchar *
ratelimit_header(
	SoupMessageHeaders *headers,
	const gchar        *name
){
	const gchar *value = soup_message_headers_get_list(headers, name);
	const gchar *p;

	if (value == NULL || value[0] == '\0' || strlen(value) > AXIS_HTTP_RATELIMIT_BYTES)
		return NULL;
	for (p = value; *p != '\0'; p++) {
		if ((guchar)*p < 0x20 || (guchar)*p >= 0x7f)
			return NULL;
	}
	return g_strdup(value);
}

/* An X-RateLimit-Zone header into @zone (AxisHttpResponse.ratelimit_zone). */
static void
ratelimit_zone(
	SoupMessageHeaders *headers,
	gchar               zone[AXIS_HTTP_RATELIMIT_ZONE_BYTES]
){
	const gchar *value = soup_message_headers_get_one(headers, "X-RateLimit-Zone");
	gsize i;

	zone[0] = '\0';
	if (value == NULL || value[0] == '\0')
		return;
	for (i = 0; value[i] != '\0'; i++) {
		if (i + 1 >= AXIS_HTTP_RATELIMIT_ZONE_BYTES || !g_ascii_isgraph(value[i])) {
			g_strlcpy(zone, "?", AXIS_HTTP_RATELIMIT_ZONE_BYTES);
			return;
		}
		zone[i] = g_ascii_tolower(value[i]);
	}
	zone[i] = '\0';
}

/* What the answer said beside its body, for the caller. */
static void
note_response(
	Run     *run,
	guint    status,
	gboolean success
){
	SoupMessageHeaders *headers;

	if (run->response == NULL)
		return;
	headers = soup_message_get_response_headers(run->message);
	run->response->status = status;
	run->response->retry_after_s = -1;
	run->response->ratelimit_wait_s = -1;
	run->response->challenged = FALSE;
	run->response->ratelimit_zone[0] = '\0';
	g_clear_pointer(&run->response->content_type, g_free);
	g_clear_pointer(&run->response->ratelimit_policy, g_free);
	g_clear_pointer(&run->response->ratelimit, g_free);
	if (!run->offsite) {
		run->response->ratelimit_policy = ratelimit_header(headers, "RateLimit-Policy");
		run->response->ratelimit = ratelimit_header(headers, "RateLimit");
	}
	if (success) {
		const gchar *type = soup_message_headers_get_content_type(headers, NULL);

		if (type != NULL && strlen(type) <= 127)
			run->response->content_type = g_ascii_strdown(type, -1);
	} else {
		const gchar *mitigated = soup_message_headers_get_one(headers, "cf-mitigated");
		const gchar *remaining = soup_message_headers_get_one(headers, "x-ratelimit-remaining");

		ratelimit_zone(headers, run->response->ratelimit_zone);
		/* Out of allowance (or not said): when it returns. */
		if (remaining == NULL || g_strcmp0(remaining, "0") == 0)
			run->response->ratelimit_wait_s = axis_http_parse_ratelimit_reset(
				soup_message_headers_get_one(headers, "x-ratelimit-reset"), g_get_real_time() / G_USEC_PER_SEC);

		run->response->retry_after_s = axis_http_parse_retry_after(
			soup_message_headers_get_one(headers, "Retry-After"), g_get_real_time() / G_USEC_PER_SEC);
		run->response->challenged = mitigated != NULL && g_ascii_strcasecmp(mitigated, "challenge") == 0;
	}
}

/* A download client's session keeps the cookies its origin sets (every
 * answer is from the origin: a redirect elsewhere is never followed). */
static void
keep_cookies(Run *run)
{
	SoupMessageHeaders *headers;
	SoupMessageHeadersIter iter;
	const gchar *name;
	const gchar *value;

	if (run->session == NULL || run->session->cookies == NULL)
		return;
	headers = soup_message_get_response_headers(run->message);
	soup_message_headers_iter_init(&iter, headers);
	while (soup_message_headers_iter_next(&iter, &name, &value)) {
		if (g_ascii_strcasecmp(name, "Set-Cookie") == 0)
			axis_http_cookies_take(run->session->cookies, value);
	}
}

/* A kept connection that the server had closed: the request (a GET) is sent
 * once more, on a new connection.  %FALSE when that is not what happened. */
static gboolean
reopen(Run *run)
{
	g_autofree gchar *url = NULL;

	if (run->kept == NULL || run->opened || run->reopened || run->timed_out ||
	    g_cancellable_is_cancelled(run->config->cancellable))
		return FALSE;
	run->reopened = TRUE;
	soup_session_abort(run->soup);
	url = g_uri_to_string(soup_message_get_uri(run->message));
	start_opening(run);
	send_request(run, url, NULL);
	return TRUE;
}

static void
on_sent(
	GObject      *source,
	GAsyncResult *result,
	gpointer      user_data
){
	Run *run = user_data;
	g_autoptr(GError) error = NULL;
	GInputStream *stream = soup_session_send_finish(SOUP_SESSION(source), result, &error);
	guint status;
	goffset length;

	run->pending = FALSE;
	if (run->finished) {
		g_clear_object(&stream);
		return;
	}
	if (stream == NULL) {
		if (!reopen(run))
			fail_from(run, error);
		return;
	}
	status = soup_message_get_status(run->message);
	/* What the indexer's site sets is never kept: it is not the origin. */
	if (!run->offsite)
		keep_cookies(run);
	if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
		g_object_unref(stream);
		note_response(run, status, FALSE);
		follow_redirect(run);
		return;
	}
	note_response(run, status, status >= 200 && status <= 299);
	if ((status == 403 && !run->offsite && run->response != NULL &&
	     ((run->session != NULL && (run->session->purpose == AXIS_HTTP_PURPOSE_DOWNLOAD_CLIENT ||
	       run->session->purpose == AXIS_HTTP_PURPOSE_PLUGIN)) ||
	      (run->session == NULL && run->config->traffic == AXIS_OUTBOUND_TRAFFIC_INDEXER))) ||
	    (status == 400 && run->session != NULL && run->session->rest && run->response != NULL) ||
	    (run->keep_refusal && run->response != NULL && status >= 400 && status <= 599)) {
		/* A download client's 403 may say why in its body, and an indexer's
		 * may be a browser challenge's page; a pinned OAuth or GraphQL
		 * request's error says why in its body: read the first bytes. */
		run->reading_refusal = TRUE;
		run->refusal_status = status;
		run->stream = stream;
		g_input_stream_read_async(run->stream, run->buffer, READ_CHUNK, G_PRIORITY_DEFAULT, run->cancel, on_read, run);
		return;
	}
	if ((status < 200 || status > 299) && run->kept != NULL) {
		/* Read to its end, so that the connection can carry the next. */
		run->draining = TRUE;
		run->refusal_status = status;
		run->stream = stream;
		g_input_stream_read_async(run->stream, run->buffer, READ_CHUNK, G_PRIORITY_DEFAULT, run->cancel, on_read, run);
		return;
	}
	if (status < 200 || status > 299) {
		g_object_unref(stream);
		fail_status(run, status);
		return;
	}
	length = soup_message_headers_get_content_length(soup_message_get_response_headers(run->message));
	if (length > 0 && (guint64)length > run->max_bytes) {
		g_object_unref(stream);
		run->too_large = TRUE;
		fail(run, AXIS_HTTP_ERROR_TOO_LARGE, "%s's answer is larger than the limit", run->peer);
		return;
	}
	run->stream = stream;
	g_input_stream_read_async(run->stream, run->buffer, READ_CHUNK, G_PRIORITY_DEFAULT, run->cancel, on_read, run);
}

static gboolean
on_accept_certificate(
	SoupMessage         *message,
	GTlsCertificate     *certificate,
	GTlsCertificateFlags errors,
	gpointer             user_data
){
	/* Connected only when the administrator allowed it. */
	return TRUE;
}

static void
on_wrote_headers(
	SoupMessage *message,
	gpointer     user_data
){
	Run *run = user_data;

	run->sent = TRUE;
	run->last_sent_us = g_get_monotonic_time();
	if (run->response != NULL) {
		run->response->sent = TRUE;
		run->response->sent_us = run->last_sent_us;
	}
	if (run->config->sent != NULL)
		run->config->sent(run->last_sent_us, run->config->sent_data);
	/* Connected: from here on the answer's own limit. */
	if (run->opening && !run->finished) {
		run->opening = FALSE;
		start_timer(run, run->timeout_ms);
	}
}

/* A connection is being made for the run's message: by this file, or by
 * libsoup by itself, for a redirect or for a request whose reused connection
 * closed with no answer (it sends a GET again then).  Whatever the run waited
 * for before, it is the connection now. */
static void
on_opening(
	SoupMessage        *message,
	GSocketClientEvent  event,
	GIOStream          *connection,
	gpointer            user_data
){
	Run *run = user_data;

	run->opened = TRUE;
	if (!run->opening && !run->finished)
		start_opening(run);
}

/* Just before a request is written, on its open connection: when the run sent
 * one before (a redirect, or one that got no answer), this one goes no sooner
 * than the server's pace allows (AxisHttpConfig.interval_ms).  The run's
 * thread is this one's alone, so it waits here. */
static void
on_paced_starting(
	SoupMessage *message,
	gpointer     user_data
){
	Run *run = user_data;
	const gint64 next = run->last_sent_us + (gint64)run->config->interval_ms * 1000;
	gint64 left;

	if (run->last_sent_us == 0)
		return;
	while (!run->finished && !g_cancellable_is_cancelled(run->cancel) && (left = next - g_get_monotonic_time()) > 0)
		g_usleep((gulong)MIN(left, 20000));
	/* (The wait is not the answer's time.) */
	if (!run->finished)
		start_opening(run);
}

static void
watch_address(Run *run);

static void
send_request(
	Run                *run,
	const gchar        *url,
	const gchar *const *headers
){
	SoupMessageHeaders *request_headers;
	guint i;

	g_clear_object(&run->message);
	run->message = soup_message_new(run->method, url);
	if (run->message == NULL) {
		fail(run, AXIS_HTTP_ERROR_CONFIG, "%s's address cannot be used", run->peer);
		return;
	}
	/* Every hop is checked here; the library never follows one. */
	soup_message_add_flags(run->message, SOUP_MESSAGE_NO_REDIRECT);
	request_headers = soup_message_get_request_headers(run->message);
	if (run->config->accept == NULL || run->config->accept[0] != '\0')
		soup_message_headers_replace(request_headers, "Accept",
			run->config->accept != NULL ? run->config->accept : "application/json");
	if (run->config->auth_header != NULL && run->config->auth_header[0] != '\0' &&
	    run->config->auth_value != NULL && run->config->auth_value[0] != '\0')
		soup_message_headers_replace(request_headers, run->config->auth_header, run->config->auth_value);
	for (i = 0; headers != NULL && headers[i] != NULL && headers[i + 1] != NULL; i += 2)
		soup_message_headers_replace(request_headers, headers[i], headers[i + 1]);
	if (run->session != NULL && run->session->cookies != NULL) {
		gchar *cookie = axis_http_cookies_header(run->session->cookies);

		/* Only to this origin: the request goes nowhere else. */
		if (cookie != NULL)
			soup_message_headers_replace(request_headers, "Cookie", cookie);
		axis_http_cookies_header_free(cookie);
	}
	if (run->request_body != NULL)
		soup_message_set_request_body_from_bytes(run->message, run->content_type, run->request_body);
	if (run->config->accept_untrusted_certificate)
		g_signal_connect(run->message, "accept-certificate", G_CALLBACK(on_accept_certificate), run);
	g_signal_connect(run->message, "wrote-headers", G_CALLBACK(on_wrote_headers), run);
	if (run->config->interval_ms != 0)
		g_signal_connect(run->message, "starting", G_CALLBACK(on_paced_starting), run);
	if (run->kept != NULL || run->connect_ms != 0)
		g_signal_connect(run->message, "network-event", G_CALLBACK(on_opening), run);
#if KEEPS_CONNECTIONS
	if (run->kept != NULL)
		soup_message_set_force_http1(run->message, TRUE);
#endif
	/* A connection of its own for each request, its address judged as it is
	 * made. */
	if (run->config->public_only) {
		soup_message_add_flags(run->message, SOUP_MESSAGE_NEW_CONNECTION);
		run->address_checked = FALSE;
		watch_address(run);
	}
	watch_binding(run);
	run->pending = TRUE;
	soup_session_send_async(run->soup, run->message, G_PRIORITY_DEFAULT, run->cancel, on_sent, run);
}

/* A session: no proxy (the environment is not read, and the address
 * connected to is the server's own), no cookie jar of the library's (a
 * session keeps its own), no decoding. */
static SoupSession *
new_soup(
	const gchar *user_agent,
	guint        timeout_ms
){
	SoupSession *soup = soup_session_new_with_options("proxy-resolver", (GProxyResolver *)NULL,
		"user-agent", user_agent != NULL ? user_agent : "axisd",
		"timeout", (guint)((timeout_ms + 999) / 1000), NULL);

	soup_session_remove_feature_by_type(soup, SOUP_TYPE_CONTENT_DECODER);
	soup_session_remove_feature_by_type(soup, SOUP_TYPE_COOKIE_JAR);
	return soup;
}

static void
refuse_address(Run *run)
{
	fail(run, run->offsite ? AXIS_HTTP_ERROR_REDIRECT : AXIS_HTTP_ERROR_CONNECT, "%s is not at a public address (it is on "
		"this machine or a local network); refused, and nothing was sent there", run->peer);
}

/*
 * The address of each connection to the indexer's site, as it is made: at
 * "connecting" the address the connection is about to be made to (GLib
 * gives it before it calls connect()), at "connected" the peer it reached,
 * before a byte of TLS or HTTP.  One that is not public closes the socket
 * there and then, so the connection is never made (or nothing is sent on
 * it), and fails the request.
 */
static void
on_offsite_event(
	SoupMessage        *message,
	GSocketClientEvent  event,
	GIOStream          *connection,
	gpointer            user_data
){
	Run *run = user_data;
	GSocketAddress *address = NULL;
	gboolean allowed;

	if (event != G_SOCKET_CLIENT_CONNECTING && event != G_SOCKET_CLIENT_CONNECTED)
		return;
	if (G_IS_SOCKET_CONNECTION(connection))
		address = g_socket_connection_get_remote_address(G_SOCKET_CONNECTION(connection), NULL);
	allowed = !run->finished && may_connect(address);
	g_clear_object(&address);
	if (allowed) {
		if (event == G_SOCKET_CLIENT_CONNECTED)
			run->address_checked = TRUE;
		return;
	}
	if (G_IS_SOCKET_CONNECTION(connection))
		g_socket_close(g_socket_connection_get_socket(G_SOCKET_CONNECTION(connection)), NULL);
	run->address_checked = FALSE;
	refuse_address(run);
}

/* Just before the request is written: the connection it goes on must be one
 * that was checked, to an address that may be reached. */
static void
on_offsite_starting(
	SoupMessage *message,
	gpointer     user_data
){
	Run *run = user_data;

	if (!run->address_checked || !may_connect(soup_message_get_remote_address(message)))
		refuse_address(run);
}

/* The last guard: a request that went out on a connection that was not
 * checked fails, whatever it is answered (it cannot happen while the two
 * checks above hold). */
static void
on_offsite_wrote_headers(
	SoupMessage *message,
	gpointer     user_data
){
	Run *run = user_data;

	if (!run->address_checked)
		refuse_address(run);
}

/* The three checks of the address of each connection of the run's message. */
static void
watch_address(Run *run)
{
	g_signal_connect(run->message, "network-event", G_CALLBACK(on_offsite_event), run);
	g_signal_connect(run->message, "starting", G_CALLBACK(on_offsite_starting), run);
	g_signal_connect(run->message, "wrote-headers", G_CALLBACK(on_offsite_wrote_headers), run);
}

/* The tests' own certificate authorities, when they set some. */
static void
use_testing_database(SoupSession *soup)
{
	GTlsDatabase *database = NULL;

	g_mutex_lock(&testing_lock);
	if (testing_database != NULL)
		database = g_object_ref(testing_database);
	g_mutex_unlock(&testing_lock);
	if (database != NULL) {
		soup_session_set_tls_database(soup, database);
		g_object_unref(database);
	}
}

/* The followed request to the indexer's site: a session of its own, the
 * system's authorities (or the tests' own), a connection of its own, the
 * address checked where it is connected to, and no header of the caller's,
 * of the source's or of Axis's but the user agent the session sets. */
static void
send_offsite(Run *run)
{
	/* A second hop (an image's) gets a session of its own again. */
	g_clear_object(&run->offsite_soup);
	/* (Not the contact address that the origin asked for: another host gets
	 * Axis's plain name.) */
	run->offsite_soup = new_soup(run->config->offsite_user_agent != NULL ? run->config->offsite_user_agent :
		run->config->user_agent, run->timeout_ms);
	use_testing_database(run->offsite_soup);
	g_clear_object(&run->message);
	run->message = soup_message_new(SOUP_METHOD_GET, run->offsite_url);
	if (run->message == NULL) {
		fail(run, AXIS_HTTP_ERROR_REDIRECT, "%s's address cannot be used; refused, and nothing was sent there",
			run->peer);
		return;
	}
	soup_message_add_flags(run->message, SOUP_MESSAGE_NO_REDIRECT | SOUP_MESSAGE_NEW_CONNECTION);
	watch_address(run);
	/* The indexer's site is the indexer's traffic: bound as the source is.
	 * Its connections are counted afresh: none of the source's carries it. */
	run->bound = 0;
	run->let_through = 0;
	g_clear_pointer(&run->bind_problem, g_free);
	watch_binding(run);
	soup_session_send_async(run->offsite_soup, run->message, G_PRIORITY_DEFAULT, run->cancel, on_sent, run);
}

static gboolean
on_deadline(gpointer user_data)
{
	Run *run = user_data;

	if (!run->finished) {
		/* (An error's body that did not end: the error was answered.) */
		if (run->draining) {
			fail_status(run, run->refusal_status);
			return G_SOURCE_REMOVE;
		}
		if (run->opening) {
			fail_connecting(run);
			return G_SOURCE_REMOVE;
		}
		run->timed_out = TRUE;
		fail(run, AXIS_HTTP_ERROR_TIMEOUT, "%s did not finish answering in time", run->peer);
	}
	return G_SOURCE_REMOVE;
}

/* The run's limit from now on, in place of the one that ran. */
static void
start_timer(
	Run  *run,
	guint timeout_ms
){
	if (run->timer != NULL) {
		g_source_destroy(run->timer);
		g_source_unref(run->timer);
	}
	run->timer = g_timeout_source_new(timeout_ms);
	g_source_set_callback(run->timer, on_deadline, run, NULL);
	g_source_attach(run->timer, run->context);
}

/* From now on the run waits for a connection, within what is left of the limit
 * for that; one limit holds for all the connections of a run, so that it never
 * takes longer than the two limits together. */
static void
start_opening(Run *run)
{
	gint64 left;

	if (run->connect_ms == 0)
		return;
	left = (gint64)run->connect_ms - (g_get_monotonic_time() - run->started_us) / 1000;
	run->opening = TRUE;
	start_timer(run, (guint)MAX(left, 1));
}

/* ── A kept connection ──────────────────────────────────────────── */

AxisHttpKept *
axis_http_kept_new(void)
{
	AxisHttpKept *self;

	if (!KEEPS_CONNECTIONS)
		return NULL;
	self = g_new0(AxisHttpKept, 1);
	g_mutex_init(&self->lock);
	g_cond_init(&self->changed);
	self->idle_ms = KEPT_IDLE_MS;
	self->context = g_main_context_new();
	return self;
}

/* Its connection closed, and its context with it: a handshake cancelled on
 * it can end later, on the TLS library's thread, and its callback must find
 * a context that nothing runs any more, not the next request's. */
static void
kept_close(AxisHttpKept *self)
{
	g_main_context_push_thread_default(self->context);
	if (self->soup != NULL)
		soup_session_abort(self->soup);
	g_clear_object(&self->soup);
	while (g_main_context_iteration(self->context, FALSE))
		;
	g_main_context_pop_thread_default(self->context);
	g_main_context_unref(self->context);
	self->context = g_main_context_new();
}

void
axis_http_kept_set_idle(
	AxisHttpKept *self,
	guint         idle_ms
){
	g_mutex_lock(&self->lock);
	self->idle_ms = idle_ms;
	g_cond_broadcast(&self->changed);
	g_mutex_unlock(&self->lock);
}

/* Whether @self, which no request is on, may not stay open: unused for too
 * long, or made before outbound.bind was switched on. */
static gboolean
kept_over(AxisHttpKept *self)
{
	return g_get_monotonic_time() >= self->used_us + (gint64)self->idle_ms * 1000 ||
		axis_outbound_may_apply(self->traffic);
}

/* Closes the connection when it is over, whether or not another request
 * comes. */
static gpointer
kept_watch(gpointer data)
{
	AxisHttpKept *self = data;

	g_mutex_lock(&self->lock);
	while (!self->ending) {
		if (self->taken || self->soup == NULL)
			g_cond_wait(&self->changed, &self->lock);
		else if (kept_over(self))
			kept_close(self);
		else
			g_cond_wait_until(&self->changed, &self->lock, MIN(self->used_us + (gint64)self->idle_ms * 1000,
				g_get_monotonic_time() + KEPT_CHECK_US));
	}
	g_mutex_unlock(&self->lock);
	return NULL;
}

void
axis_http_kept_free(AxisHttpKept *self)
{
	if (self == NULL)
		return;
	g_mutex_lock(&self->lock);
	self->ending = TRUE;
	g_cond_broadcast(&self->changed);
	g_mutex_unlock(&self->lock);
	if (self->watch != NULL)
		g_thread_join(self->watch);
	kept_close(self);
	g_main_context_unref(self->context);
	g_cond_clear(&self->changed);
	g_mutex_clear(&self->lock);
	g_free(self);
}

/* The request on @self is over. */
static void
kept_release(AxisHttpKept *self)
{
	g_mutex_lock(&self->lock);
	self->taken = FALSE;
	self->used_us = g_get_monotonic_time();
	if (self->soup != NULL && self->watch == NULL)
		self->watch = g_thread_new("axis-http-kept", kept_watch, self);
	g_cond_broadcast(&self->changed);
	g_mutex_unlock(&self->lock);
}

static void
on_kept_cancel(
	GCancellable *cancellable,
	gpointer      user_data
){
	AxisHttpKept *self = user_data;

	g_mutex_lock(&self->lock);
	g_cond_broadcast(&self->changed);
	g_mutex_unlock(&self->lock);
}

/* The kept connection of @config for this request, held, in *@out; %NULL when
 * the request opens its own.  Another request on it is waited for, until
 * @until_us: %FALSE when it was not free by then, or on a cancel.  Only a plain GET to the origin is on one: no
 * session, no check of the address at each connection (public_only) and no
 * certificate accepted by hand.  A binding to an interface is made and
 * checked as a connection is opened, so where one may apply none is kept. */
static gboolean
kept_take(
	const AxisHttpConfig *config,
	const AxisHttpSession *session,
	const gchar          *method,
	const gchar *const   *headers,
	gint64                until_us,
	AxisHttpKept        **out
){
	AxisHttpKept *kept = config->kept;
	gulong handler = 0;
	gboolean taken;

	*out = NULL;
	if (kept == NULL || session != NULL || strcmp(method, SOUP_METHOD_GET) != 0 || headers != NULL ||
	    config->public_only || config->accept_untrusted_certificate || config->redirect_hosts != NULL)
		return TRUE;
	if (config->cancellable != NULL)
		handler = g_cancellable_connect(config->cancellable, G_CALLBACK(on_kept_cancel), kept, NULL);
	g_mutex_lock(&kept->lock);
	while (kept->taken && !g_cancellable_is_cancelled(config->cancellable) &&
	       g_cond_wait_until(&kept->changed, &kept->lock, until_us))
		;
	taken = !kept->taken && !g_cancellable_is_cancelled(config->cancellable);
	if (taken) {
		kept->traffic = config->traffic;
		if (kept->soup != NULL && kept_over(kept))
			kept_close(kept);
		if (!axis_outbound_may_apply(config->traffic)) {
			kept->taken = TRUE;
			*out = kept;
		}
	}
	g_mutex_unlock(&kept->lock);
	if (handler != 0)
		g_cancellable_disconnect(config->cancellable, handler);
	return taken;
}

static void
on_external_cancel(
	GCancellable *cancellable,
	gpointer      user_data
){
	Run *run = user_data;

	/* Any thread: cancelling wakes the loop through the operations. */
	g_cancellable_cancel(run->cancel);
	g_main_context_wakeup(run->context);
}

static gboolean
path_is_plain(const gchar *path)
{
	const gchar *p;

	if (path == NULL || path[0] != '/' || path[1] == '/' || strlen(path) > AXIS_HTTP_MAX_PATH_BYTES)
		return FALSE;
	for (p = path; *p != '\0'; p++) {
		if ((guchar)*p <= 0x20 || (guchar)*p >= 0x7f || *p == '\\' || *p == '#')
			return FALSE;
	}
	return TRUE;
}

/* A media type for a request body: printable ASCII, no line breaks. */
static gboolean
content_type_is_plain(const gchar *type)
{
	const gchar *p;

	if (type == NULL || type[0] == '\0' || strlen(type) > 200 || strchr(type, '/') == NULL)
		return FALSE;
	for (p = type; *p != '\0'; p++) {
		if ((guchar)*p < 0x20 || (guchar)*p >= 0x7f)
			return FALSE;
	}
	return TRUE;
}

/* The pinned requests that are not a download client's and not a GET. */
typedef enum
{
	PINNED_NONE = 0,
	PINNED_RESCAN,	/* axis_http_post_rescan() */
	PINNED_SUBSONIC,	/* axis_http_post_subsonic() */
	PINNED_LOGIN,	/* axis_http_post_login() */
	PINNED_OAUTH_DEVICE,	/* axis_http_post_oauth() */
	PINNED_OAUTH_TOKEN,
	PINNED_OAUTH_REVOKE,
	PINNED_GRAPHQL	/* axis_http_post_graphql() */
} Pinned;

static gboolean pinned_permitted(Pinned pinned, const gchar *method, const gchar *path);

/* One request, as the module comment describes; with @offsite_allowed, a
 * release's fetch (axis_http_fetch_release()); @pinned names the one pinned
 * request it is, if any, and @body_secret a secret its body holds. */
static gboolean
request(
	const AxisHttpConfig *config,
	AxisHttpSession      *session,
	const gchar          *method,
	const gchar          *path,
	const gchar          *content_type,
	GBytes               *request_body,
	const gchar *const   *headers,
	gboolean              offsite_allowed,
	Pinned                pinned,
	const gchar          *body_secret,
	GBytes              **body,
	AxisHttpResponse     *response,
	GError              **error
){
	Run run;
	AxisHttpKept *kept;
	const gint64 started = g_get_monotonic_time();
	g_autofree gchar *url = NULL;
	const gchar *peer;
	gulong handler = 0;
	guint timeout_ms;
	gboolean ok;

	*body = NULL;
	if (response != NULL) {
		response->status = 0;
		response->retry_after_s = -1;
		response->ratelimit_wait_s = -1;
		response->content_type = NULL;
		response->sent = FALSE;
		response->location = NULL;
		response->offsite = FALSE;
		response->refusal = NULL;
		response->challenged = FALSE;
		response->ratelimit_policy = NULL;
		response->ratelimit_zone[0] = '\0';
		response->ratelimit = NULL;
		response->unconnected = FALSE;
		response->sent_us = 0;
	}
	peer = config->peer != NULL ? config->peer : "the media server";
	if (config->origin->base == NULL || !path_is_plain(path)) {
		g_set_error(error, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_CONFIG,
			"%s's address or the request is not valid", peer);
		return FALSE;
	}
	if (config->public_only && (!config->origin->https || config->accept_untrusted_certificate || session != NULL ||
	    strcmp(method, SOUP_METHOD_GET) != 0)) {
		g_set_error(error, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_CONFIG,
			"%s is asked over https alone, with a certificate that verifies; nothing was sent", peer);
		return FALSE;
	}
	if (strcmp(method, SOUP_METHOD_GET) != 0) {
		/* Only a download client's connection, and the pinned requests
		 * (made by axis_http_post_rescan(), axis_http_post_login(),
		 * axis_http_post_oauth() and axis_http_post_graphql() alone, with no
		 * session), send anything but GET. */
		gboolean download_post = session != NULL && (session->purpose == AXIS_HTTP_PURPOSE_DOWNLOAD_CLIENT ||
			session->purpose == AXIS_HTTP_PURPOSE_PLUGIN) &&
			strcmp(method, SOUP_METHOD_POST) == 0;
		/* A PUT is a plugin's alone (a notice sent to Matrix). */
		if (session != NULL && session->purpose == AXIS_HTTP_PURPOSE_PLUGIN && strcmp(method, SOUP_METHOD_PUT) == 0)
			download_post = TRUE;
		/* And a download client's whose session was given it: one whose API has
		 * them (slskd's).  A DELETE has no body. */
		gboolean bare = FALSE;
		if (session != NULL && session->purpose == AXIS_HTTP_PURPOSE_DOWNLOAD_CLIENT && session->rest) {
			bare = strcmp(method, SOUP_METHOD_DELETE) == 0;
			if (bare || strcmp(method, SOUP_METHOD_PUT) == 0)
				download_post = TRUE;
		}
		gboolean is_pinned = session == NULL && pinned_permitted(pinned, method, path);

		if (!download_post && !is_pinned) {
			g_set_error(error, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_CONFIG,
				"only a download client's connection may send anything but GET (and a media server one request, "
				"to rescan a folder, and a metadata provider those of its login, its sign-in and its queries); "
				"nothing was sent to %s", peer);
			return FALSE;
		}
		if (!bare && (request_body == NULL || !content_type_is_plain(content_type))) {
			g_set_error(error, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_CONFIG,
				"the request to %s has no body or no valid content type; nothing was sent", peer);
			return FALSE;
		}
		if (request_body != NULL && g_bytes_get_size(request_body) > AXIS_HTTP_MAX_REQUEST_BYTES) {
			g_set_error(error, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_TOO_LARGE,
				"the request to %s is larger than the limit; nothing was sent", peer);
			return FALSE;
		}
	}
	if (g_cancellable_is_cancelled(config->cancellable)) {
		g_set_error_literal(error, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_CANCELLED, "cancelled");
		return FALSE;
	}
	timeout_ms = config->timeout_ms != 0 ? config->timeout_ms : AXIS_HTTP_DEFAULT_TIMEOUT_MS;
	if (!kept_take(config, session, method, headers, started +
	        (gint64)(config->connect_timeout_ms != 0 ? config->connect_timeout_ms : timeout_ms) * 1000, &kept)) {
		if (g_cancellable_is_cancelled(config->cancellable)) {
			g_set_error_literal(error, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_CANCELLED, "cancelled");
			return FALSE;
		}
		if (response != NULL)
			response->unconnected = TRUE;
		g_set_error(error, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_TIMEOUT, "%s took too long to connect", peer);
		return FALSE;
	}

	memset(&run, 0, sizeof(run));
	run.started_us = started;
	run.config = config;
	run.session = session;
	run.method = method;
	run.path = path;
	run.content_type = content_type;
	run.request_body = request_body;
	run.body_secret = body_secret;
	run.keep_refusal = session == NULL && (pinned == PINNED_OAUTH_DEVICE || pinned == PINNED_OAUTH_TOKEN ||
		pinned == PINNED_OAUTH_REVOKE || pinned == PINNED_GRAPHQL || config->public_only);
	run.peer = peer;
	run.secret_name = config->secret_name != NULL ? config->secret_name : "token";
	run.response = response;
	run.max_bytes = config->max_bytes != 0 ? config->max_bytes : AXIS_HTTP_DEFAULT_MAX_BYTES;
	run.body = g_byte_array_new();
	run.cancel = g_cancellable_new();
	run.kept = kept;
	run.context = run.kept != NULL ? g_main_context_ref(run.kept->context) : g_main_context_new();
	run.loop = g_main_loop_new(run.context, FALSE);
	run.offsite_allowed = offsite_allowed && session == NULL && strcmp(method, SOUP_METHOD_GET) == 0;
	/* Only a GET that carries no secret follows an image's hosts. */
	run.listed_allowed = !run.offsite_allowed && config->redirect_hosts != NULL && config->redirect_hosts[0] != NULL &&
		session == NULL && strcmp(method, SOUP_METHOD_GET) == 0 &&
		(config->auth_value == NULL || config->auth_value[0] == '\0') && config->token == NULL;
	run.timeout_ms = timeout_ms;
	run.connect_ms = config->connect_timeout_ms;
	/* (The library's own limit is of one read or write: the longer.) */
	timeout_ms = MAX(timeout_ms, run.connect_ms);

	g_main_context_push_thread_default(run.context);
	if (run.kept != NULL) {
		/* (What happened to it while nothing was on it.) */
		while (g_main_context_iteration(run.context, FALSE))
			;
		if (run.kept->soup == NULL) {
			run.kept->soup = new_soup(config->user_agent, timeout_ms);
			/* (Not the library's own 60 seconds: kept_watch() closes it.) */
			soup_session_set_idle_timeout(run.kept->soup, KEPT_IDLE_MS / 1000);
			use_testing_database(run.kept->soup);
		}
		run.soup = g_object_ref(run.kept->soup);
		soup_session_set_user_agent(run.soup, config->user_agent != NULL ? config->user_agent : "axisd");
	} else {
		run.soup = new_soup(config->user_agent, config->public_only && config->idle_ms != 0 ? MIN(config->idle_ms, timeout_ms) :
			timeout_ms);
	}
	if (config->public_only)
		use_testing_database(run.soup);

	if (run.connect_ms != 0)
		start_opening(&run);
	else
		start_timer(&run, run.timeout_ms);
	if (config->cancellable != NULL)
		handler = g_cancellable_connect(config->cancellable, G_CALLBACK(on_external_cancel), &run, NULL);

	url = g_strconcat(config->origin->base, path, NULL);
	send_request(&run, url, headers);
	if (!run.finished)
		g_main_loop_run(run.loop);

	if (handler != 0)
		g_cancellable_disconnect(config->cancellable, handler);
	g_source_destroy(run.timer);
	g_clear_pointer(&run.timer, g_source_unref);
	g_cancellable_cancel(run.cancel);
	/* A handshake that is cancelled ends on the TLS library's thread, a moment
	 * later: only then is its socket let go of. */
	if (run.kept != NULL && run.pending) {
		start_timer(&run, KEPT_END_MS);
		while (run.pending && !g_source_is_destroyed(run.timer))
			g_main_context_iteration(run.context, TRUE);
		g_source_destroy(run.timer);
		g_source_unref(run.timer);
	}
	if (run.stream != NULL && run.kept != NULL)
		g_input_stream_close(run.stream, NULL, NULL);
	g_clear_object(&run.stream);
	g_clear_object(&run.message);
	g_clear_object(&run.soup);
	g_clear_object(&run.offsite_soup);
	while (g_main_context_iteration(run.context, FALSE))
		;
	g_main_context_pop_thread_default(run.context);
	/* An answer read to its end leaves the connection open. */
	if (run.kept != NULL && run.error != NULL &&
	    (run.draining || !g_error_matches(run.error, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_STATUS)))
		kept_close(run.kept);
	if (run.kept != NULL)
		kept_release(run.kept);
	if (run.offsite_url != NULL) {
		memset(run.offsite_url, 0, strlen(run.offsite_url));
		g_clear_pointer(&run.offsite_url, g_free);
	}
	g_free(run.bind_problem);

	ok = run.error == NULL;
	if (ok)
		*body = g_byte_array_free_to_bytes(run.body);
	else {
		g_byte_array_unref(run.body);
		g_propagate_error(error, run.error);
	}
	g_main_loop_unref(run.loop);
	g_main_context_unref(run.context);
	g_object_unref(run.cancel);
	return ok;
}

gboolean
axis_http_get(
	const AxisHttpConfig *config,
	const gchar          *path,
	const gchar *const   *headers,
	GBytes              **body,
	GError              **error
){
	return axis_http_get_full(config, path, headers, body, NULL, error);
}

gboolean
axis_http_get_full(
	const AxisHttpConfig *config,
	const gchar          *path,
	const gchar *const   *headers,
	GBytes              **body,
	AxisHttpResponse     *response,
	GError              **error
){
	g_return_val_if_fail(config != NULL && config->origin != NULL && body != NULL, FALSE);

	return request(config, NULL, SOUP_METHOD_GET, path, NULL, NULL, headers, FALSE, PINNED_NONE, NULL, body, response,
		error);
}

gboolean
axis_http_fetch_release(
	const AxisHttpConfig *config,
	const gchar          *path,
	const gchar *const   *headers,
	GBytes              **body,
	AxisHttpResponse     *response,
	GError              **error
){
	g_return_val_if_fail(config != NULL && config->origin != NULL && body != NULL, FALSE);

	return request(config, NULL, SOUP_METHOD_GET, path, NULL, NULL, headers, TRUE, PINNED_NONE, NULL, body, response,
		error);
}

/* ── Sessions ───────────────────────────────────────────────────── */

static void
wipe(gchar *text)
{
	if (text == NULL)
		return;
	memset(text, 0, strlen(text));
	g_free(text);
}

AxisHttpSession *
axis_http_session_new(
	const AxisHttpConfig *config,
	AxisHttpPurpose       purpose
){
	AxisHttpSession *self;

	g_return_val_if_fail(config != NULL && config->origin != NULL, NULL);

	self = g_new0(AxisHttpSession, 1);
	self->purpose = purpose == AXIS_HTTP_PURPOSE_DOWNLOAD_CLIENT || purpose == AXIS_HTTP_PURPOSE_PLUGIN ? purpose :
		AXIS_HTTP_PURPOSE_READ;
	self->origin.https = config->origin->https;
	self->origin.host = g_strdup(config->origin->host);
	self->origin.port = config->origin->port;
	self->origin.base = g_strdup(config->origin->base);
	self->auth_header = g_strdup(config->auth_header);
	self->auth_value = g_strdup(config->auth_value);
	self->token = g_strdup(config->token);
	self->peer = g_strdup(config->peer);
	self->secret_name = g_strdup(config->secret_name);
	self->user_agent = g_strdup(config->user_agent);
	self->accept = g_strdup(config->accept);
	self->cancellable = config->cancellable != NULL ? g_object_ref(config->cancellable) : NULL;
	self->secrets = g_ptr_array_new_with_free_func((GDestroyNotify)wipe);
	if (self->purpose == AXIS_HTTP_PURPOSE_DOWNLOAD_CLIENT)
		self->cookies = axis_http_cookies_new();

	memset(&self->config, 0, sizeof(self->config));
	self->config.origin = &self->origin;
	self->config.auth_header = self->auth_header;
	self->config.auth_value = self->auth_value;
	self->config.token = self->token;
	self->config.accept_untrusted_certificate = config->accept_untrusted_certificate;
	self->config.timeout_ms = config->timeout_ms;
	self->config.max_bytes = config->max_bytes;
	self->config.cancellable = self->cancellable;
	self->config.peer = self->peer;
	self->config.secret_name = self->secret_name;
	self->config.user_agent = self->user_agent;
	self->config.accept = self->accept;
	self->config.traffic = config->traffic;
	return self;
}

void
axis_http_session_free(AxisHttpSession *self)
{
	if (self == NULL)
		return;
	axis_http_origin_clear(&self->origin);
	g_free(self->auth_header);
	wipe(self->auth_value);
	wipe(self->token);
	g_free(self->peer);
	g_free(self->secret_name);
	g_free(self->user_agent);
	g_free(self->accept);
	g_clear_object(&self->cancellable);
	axis_http_cookies_free(self->cookies);
	g_ptr_array_unref(self->secrets);
	g_free(self);
}

AxisHttpPurpose
axis_http_session_get_purpose(AxisHttpSession *self)
{
	return self->purpose;
}

void
axis_http_session_add_secret(
	AxisHttpSession *self,
	const gchar     *secret
){
	g_return_if_fail(self != NULL);

	if (secret != NULL && strlen(secret) >= MIN_SECRET_BYTES)
		g_ptr_array_add(self->secrets, g_strdup(secret));
}

void
axis_http_session_allow_rest(AxisHttpSession *self)
{
	g_return_if_fail(self != NULL && self->purpose == AXIS_HTTP_PURPOSE_DOWNLOAD_CLIENT);

	self->rest = TRUE;
}

void
axis_http_session_set_cancellable(
	AxisHttpSession *self,
	GCancellable    *cancellable
){
	g_return_if_fail(self != NULL);

	if (cancellable != NULL)
		g_object_ref(cancellable);
	g_clear_object(&self->cancellable);
	self->cancellable = cancellable;
	self->config.cancellable = cancellable;
}

gboolean
axis_http_session_get(
	AxisHttpSession     *self,
	const gchar         *path,
	const gchar *const  *headers,
	GBytes             **body,
	AxisHttpResponse    *response,
	GError             **error
){
	g_return_val_if_fail(self != NULL && body != NULL, FALSE);

	return request(&self->config, self, SOUP_METHOD_GET, path, NULL, NULL, headers, FALSE, PINNED_NONE, NULL, body,
		response, error);
}

gboolean
axis_http_session_post(
	AxisHttpSession     *self,
	const gchar         *path,
	const gchar         *content_type,
	GBytes              *request_body,
	const gchar *const  *headers,
	GBytes             **body,
	AxisHttpResponse    *response,
	GError             **error
){
	g_return_val_if_fail(self != NULL && body != NULL, FALSE);

	return request(&self->config, self, SOUP_METHOD_POST, path, content_type, request_body, headers, FALSE,
		PINNED_NONE, NULL, body, response, error);
}

gboolean
axis_http_session_put(
	AxisHttpSession     *self,
	const gchar         *path,
	const gchar         *content_type,
	GBytes              *request_body,
	const gchar *const  *headers,
	GBytes             **body,
	AxisHttpResponse    *response,
	GError             **error
){
	g_return_val_if_fail(self != NULL && body != NULL, FALSE);

	return request(&self->config, self, SOUP_METHOD_PUT, path, content_type, request_body, headers, FALSE,
		PINNED_NONE, NULL, body, response, error);
}

gboolean
axis_http_session_delete(
	AxisHttpSession     *self,
	const gchar         *path,
	const gchar *const  *headers,
	GBytes             **body,
	AxisHttpResponse    *response,
	GError             **error
){
	g_return_val_if_fail(self != NULL && body != NULL, FALSE);

	return request(&self->config, self, SOUP_METHOD_DELETE, path, NULL, NULL, headers, FALSE, PINNED_NONE, NULL,
		body, response, error);
}

/* ── The one write to a media server ────────────────────────────── */

/* The pinned request, as data: nothing else lets a connection without a
 * download client's session send a method other than GET. */
static const struct
{
	const gchar *method;
	const gchar *path;
} rescan_request = { AXIS_HTTP_RESCAN_METHOD, AXIS_HTTP_RESCAN_PATH };

static const gchar *const rescan_types[] = { "Created", "Modified", "Deleted" };

gboolean
axis_http_rescan_permitted(
	const gchar *method,
	const gchar *path
){
	return method != NULL && path != NULL && strcmp(method, rescan_request.method) == 0 &&
		strcmp(path, rescan_request.path) == 0;
}

/* @text as the inside of a JSON string; the caller has checked it is valid
 * UTF-8 with no control character, so only the quote and the backslash
 * need an escape. */
static void
append_json_string(
	GString     *out,
	const gchar *text
){
	const gchar *p;

	g_string_append_c(out, '"');
	for (p = text; *p != '\0'; p++) {
		if (*p == '"' || *p == '\\')
			g_string_append_c(out, '\\');
		g_string_append_c(out, *p);
	}
	g_string_append_c(out, '"');
}

static gboolean
rescan_path_ok(const gchar *path)
{
	const gchar *p;
	gsize length;

	if (path == NULL || path[0] != '/')
		return FALSE;
	length = strlen(path);
	if (length > AXIS_HTTP_RESCAN_MAX_PATH_BYTES || !g_utf8_validate(path, (gssize)length, NULL))
		return FALSE;
	for (p = path; *p != '\0'; p = g_utf8_next_char(p)) {
		if (g_unichar_iscntrl(g_utf8_get_char(p)))
			return FALSE;
	}
	return TRUE;
}

gboolean
axis_http_post_rescan(
	const AxisHttpConfig       *config,
	const AxisHttpRescanUpdate *updates,
	guint                       n_updates,
	AxisHttpResponse           *response,
	GError                    **error
){
	g_autoptr(GBytes) payload = NULL;
	g_autoptr(GBytes) body = NULL;
	GString *text;
	guint i;
	gboolean ok;

	g_return_val_if_fail(config != NULL && config->origin != NULL, FALSE);

	if (response != NULL)
		memset(response, 0, sizeof(*response));
	if (updates == NULL || n_updates == 0 || n_updates > AXIS_HTTP_RESCAN_MAX_UPDATES) {
		g_set_error(error, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_CONFIG,
			"a rescan request names from 1 to %d folders; nothing was sent", AXIS_HTTP_RESCAN_MAX_UPDATES);
		return FALSE;
	}
	text = g_string_new("{\"Updates\":[");
	for (i = 0; i < n_updates; i++) {
		if (!rescan_path_ok(updates[i].path) || (guint)updates[i].type >= G_N_ELEMENTS(rescan_types)) {
			g_string_free(text, TRUE);
			g_set_error(error, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_CONFIG,
				"a folder of the rescan request is not valid; nothing was sent");
			return FALSE;
		}
		if (i > 0)
			g_string_append_c(text, ',');
		g_string_append(text, "{\"Path\":");
		append_json_string(text, updates[i].path);
		g_string_append(text, ",\"UpdateType\":");
		append_json_string(text, rescan_types[updates[i].type]);
		g_string_append_c(text, '}');
	}
	g_string_append(text, "]}");
	{
		gsize length = text->len;

		payload = g_bytes_new_take(g_string_free(text, FALSE), length);
	}
	ok = request(config, NULL, rescan_request.method, rescan_request.path, "application/json", payload, NULL, FALSE,
		PINNED_RESCAN, NULL, &body, response, error);
	return ok;
}

/* ── Navidrome's requests as a form ─────────────────────────────── */

static void append_form_field(GString *out, const gchar *name, const gchar *value);

static const struct
{
	AxisHttpSubsonicCall  call;
	const gchar          *path;
} subsonic_requests[] = {
	{ AXIS_HTTP_SUBSONIC_PING, AXIS_HTTP_SUBSONIC_PING_PATH },
	{ AXIS_HTTP_SUBSONIC_FOLDERS, AXIS_HTTP_SUBSONIC_FOLDERS_PATH },
	{ AXIS_HTTP_SUBSONIC_SCAN, AXIS_HTTP_SUBSONIC_SCAN_PATH },
	{ AXIS_HTTP_SUBSONIC_SCAN_STATUS, AXIS_HTTP_SUBSONIC_STATUS_PATH },
	{ AXIS_HTTP_SUBSONIC_USER, AXIS_HTTP_SUBSONIC_USER_PATH },
	{ AXIS_HTTP_SUBSONIC_TOKEN_INFO, AXIS_HTTP_SUBSONIC_TOKEN_INFO_PATH }
};

gboolean
axis_http_subsonic_permitted(
	const gchar *method,
	const gchar *path
){
	guint i;

	if (method == NULL || path == NULL || strcmp(method, AXIS_HTTP_SUBSONIC_METHOD) != 0)
		return FALSE;
	for (i = 0; i < G_N_ELEMENTS(subsonic_requests); i++) {
		if (strcmp(path, subsonic_requests[i].path) == 0)
			return TRUE;
	}
	return FALSE;
}

/* A value a form field may hold: valid UTF-8, no control character, not
 * empty, not long. */
static gboolean
subsonic_value_ok(const gchar *value)
{
	const gchar *p;
	gsize length;

	if (value == NULL || value[0] == '\0')
		return FALSE;
	length = strlen(value);
	if (length > AXIS_HTTP_SUBSONIC_MAX_VALUE_BYTES || !g_utf8_validate(value, (gssize)length, NULL))
		return FALSE;
	for (p = value; *p != '\0'; p = g_utf8_next_char(p)) {
		if (g_unichar_iscntrl(g_utf8_get_char(p)))
			return FALSE;
	}
	return TRUE;
}

static gboolean
subsonic_hex_ok(const gchar *value)
{
	const gchar *p;

	if (value == NULL || value[0] == '\0' || strlen(value) > 128)
		return FALSE;
	for (p = value; *p != '\0'; p++) {
		if (!g_ascii_isxdigit(*p))
			return FALSE;
	}
	return TRUE;
}

/* The scan's folders: one to AXIS_HTTP_SUBSONIC_MAX_TARGETS, each a value a
 * form may hold. */
static gboolean
subsonic_targets_ok(const gchar *const *targets)
{
	guint n;

	if (targets == NULL || targets[0] == NULL)
		return FALSE;
	for (n = 0; targets[n] != NULL; n++) {
		if (n >= AXIS_HTTP_SUBSONIC_MAX_TARGETS || !subsonic_value_ok(targets[n]))
			return FALSE;
	}
	return TRUE;
}

gboolean
axis_http_post_subsonic(
	const AxisHttpConfig       *config,
	AxisHttpSubsonicCall        call,
	const AxisHttpSubsonicForm *form,
	GBytes                    **body,
	AxisHttpResponse           *response,
	GError                    **error
){
	g_autoptr(GBytes) payload = NULL;
	const gchar *path = NULL;
	AxisHttpConfig copy;
	gboolean by_key;
	gboolean by_user;
	gboolean ok;
	GString *text;
	gsize length;
	gchar *data;
	guint i;

	g_return_val_if_fail(config != NULL && config->origin != NULL && form != NULL && body != NULL, FALSE);

	*body = NULL;
	if (response != NULL)
		memset(response, 0, sizeof(*response));
	for (i = 0; i < G_N_ELEMENTS(subsonic_requests); i++) {
		if (subsonic_requests[i].call == call)
			path = subsonic_requests[i].path;
	}
	by_key = form->api_key != NULL;
	by_user = form->user != NULL || form->token != NULL || form->salt != NULL;
	if (path == NULL || config->auth_header != NULL || by_key == by_user ||
	    (by_key && !subsonic_value_ok(form->api_key)) ||
	    (by_user && (!subsonic_value_ok(form->user) || !subsonic_hex_ok(form->token) || !subsonic_hex_ok(form->salt))) ||
	    (call == AXIS_HTTP_SUBSONIC_SCAN) != (form->targets != NULL) ||
	    (form->targets != NULL && !subsonic_targets_ok(form->targets)) ||
	    (call == AXIS_HTTP_SUBSONIC_USER) != (form->username != NULL) ||
	    (form->username != NULL && !subsonic_value_ok(form->username))) {
		g_set_error(error, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_CONFIG,
			"the request to %s is not one Axis can send; nothing was sent",
			config->peer != NULL ? config->peer : "the media server");
		return FALSE;
	}
	/* The key or the password is blanked out of every message, whatever the
	 * caller set. */
	copy = *config;
	if (copy.token == NULL)
		copy.token = form->api_key;
	text = g_string_new(NULL);
	if (by_key) {
		append_form_field(text, "apiKey", form->api_key);
	} else {
		append_form_field(text, "u", form->user);
		append_form_field(text, "t", form->token);
		append_form_field(text, "s", form->salt);
	}
	append_form_field(text, "v", "1.16.1");
	append_form_field(text, "c", "axis");
	append_form_field(text, "f", "json");
	for (i = 0; form->targets != NULL && form->targets[i] != NULL; i++)
		append_form_field(text, "target", form->targets[i]);
	if (form->username != NULL)
		append_form_field(text, "username", form->username);
	length = text->len;
	data = g_string_free(text, FALSE);
	payload = g_bytes_new_with_free_func(data, length, (GDestroyNotify)wipe, data);
	ok = request(&copy, NULL, AXIS_HTTP_SUBSONIC_METHOD, path, "application/x-www-form-urlencoded", payload, NULL,
		FALSE, PINNED_SUBSONIC, form->api_key != NULL ? NULL : form->token, body, response, error);
	return ok;
}

/* ── The one write to a metadata provider ───────────────────────── */

/* The pinned login, as data: with the rescan, the only request without a
 * download client's session that may be anything but a GET. */
static const struct
{
	const gchar *method;
	const gchar *path;
} login_request = { AXIS_HTTP_LOGIN_METHOD, AXIS_HTTP_LOGIN_PATH };

gboolean
axis_http_login_permitted(
	const gchar *method,
	const gchar *path
){
	return method != NULL && path != NULL && strcmp(method, login_request.method) == 0 &&
		strcmp(path, login_request.path) == 0;
}

static gboolean
pinned_permitted(
	Pinned       pinned,
	const gchar *method,
	const gchar *path
){
	switch (pinned) {
	case PINNED_RESCAN:
		return axis_http_rescan_permitted(method, path);
	case PINNED_SUBSONIC:
		return axis_http_subsonic_permitted(method, path);
	case PINNED_LOGIN:
		return axis_http_login_permitted(method, path);
	case PINNED_OAUTH_DEVICE:
		return axis_http_oauth_permitted(AXIS_HTTP_OAUTH_DEVICE, method, path);
	case PINNED_OAUTH_TOKEN:
		/* The poll and the refresh go to the same path. */
		return axis_http_oauth_permitted(AXIS_HTTP_OAUTH_POLL, method, path);
	case PINNED_OAUTH_REVOKE:
		return axis_http_oauth_permitted(AXIS_HTTP_OAUTH_REVOKE, method, path);
	case PINNED_GRAPHQL:
		return axis_http_graphql_permitted(method, path);
	default:
		return FALSE;
	}
}

/* A key or PIN as it goes into the login's body: printable ASCII with no
 * space, quote or backslash, so it needs no escape. */
static gboolean
login_secret_ok(const gchar *secret)
{
	const gchar *p;

	if (secret == NULL || secret[0] == '\0' || strlen(secret) > AXIS_HTTP_LOGIN_MAX_SECRET_BYTES)
		return FALSE;
	for (p = secret; *p != '\0'; p++) {
		if ((guchar)*p <= 0x20 || (guchar)*p >= 0x7f || *p == '"' || *p == '\\')
			return FALSE;
	}
	return TRUE;
}

gboolean
axis_http_post_login(
	const AxisHttpConfig  *config,
	const gchar           *key,
	const gchar           *pin,
	GBytes               **body,
	AxisHttpResponse      *response,
	GError               **error
){
	g_autoptr(GBytes) payload = NULL;
	gboolean with_pin = pin != NULL && pin[0] != '\0';
	AxisHttpConfig login;
	gchar *text;
	gboolean ok;

	g_return_val_if_fail(config != NULL && config->origin != NULL && body != NULL, FALSE);

	/* The key is blanked out of every message whatever the caller set. */
	login = *config;
	login.token = key;
	*body = NULL;
	if (response != NULL)
		memset(response, 0, sizeof(*response));
	if (config->auth_header != NULL || !login_secret_ok(key) || (with_pin && !login_secret_ok(pin))) {
		g_set_error(error, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_CONFIG,
			"the key or PIN for %s is not one a login can carry; nothing was sent",
			config->peer != NULL ? config->peer : "the provider");
		return FALSE;
	}
	text = with_pin ? g_strconcat("{\"apikey\":\"", key, "\",\"pin\":\"", pin, "\"}", NULL) :
		g_strconcat("{\"apikey\":\"", key, "\"}", NULL);
	payload = g_bytes_new_with_free_func(text, strlen(text), (GDestroyNotify)wipe, text);
	ok = request(&login, NULL, login_request.method, login_request.path, "application/json", payload, NULL, FALSE,
		PINNED_LOGIN, with_pin ? pin : NULL, body, response, error);
	return ok;
}

/* ── A books provider's sign-in and queries ─────────────────────── */

/* The pinned OAuth requests and the GraphQL query, as data: with the rescan
 * and the login, the only requests without a download client's session that
 * may be anything but a GET. */
static const struct
{
	AxisHttpOauthStep  step;
	const gchar       *path;
	const gchar       *grant;	/* the grant_type field, or NULL for none */
	const gchar       *field;	/* the field the value goes in */
	const gchar       *hint;	/* token_type_hint, or NULL */
	Pinned             pinned;
	gboolean           secret;	/* the value is blanked out of messages */
} oauth_requests[] = {
	{ AXIS_HTTP_OAUTH_DEVICE, AXIS_HTTP_OAUTH_DEVICE_PATH, NULL, "scope", NULL, PINNED_OAUTH_DEVICE, FALSE },
	{ AXIS_HTTP_OAUTH_POLL, AXIS_HTTP_OAUTH_TOKEN_PATH, "urn:ietf:params:oauth:grant-type:device_code",
	  "device_code", NULL, PINNED_OAUTH_TOKEN, TRUE },
	{ AXIS_HTTP_OAUTH_REFRESH, AXIS_HTTP_OAUTH_TOKEN_PATH, "refresh_token", "refresh_token", NULL,
	  PINNED_OAUTH_TOKEN, TRUE },
	{ AXIS_HTTP_OAUTH_REVOKE, AXIS_HTTP_OAUTH_REVOKE_PATH, NULL, "token", "refresh_token", PINNED_OAUTH_REVOKE,
	  TRUE },
};

static const struct
{
	const gchar *method;
	const gchar *path;
} graphql_request = { AXIS_HTTP_GRAPHQL_METHOD, AXIS_HTTP_GRAPHQL_PATH };

gboolean
axis_http_oauth_permitted(
	AxisHttpOauthStep  step,
	const gchar       *method,
	const gchar       *path
){
	guint i;

	if (method == NULL || path == NULL || strcmp(method, AXIS_HTTP_OAUTH_METHOD) != 0)
		return FALSE;
	for (i = 0; i < G_N_ELEMENTS(oauth_requests); i++) {
		if (oauth_requests[i].step == step)
			return strcmp(path, oauth_requests[i].path) == 0;
	}
	return FALSE;
}

gboolean
axis_http_graphql_permitted(
	const gchar *method,
	const gchar *path
){
	return method != NULL && path != NULL && strcmp(method, graphql_request.method) == 0 &&
		strcmp(path, graphql_request.path) == 0;
}

/* A client id as a form carries it unescaped: letters, digits and "-._~". */
static gboolean
client_id_ok(const gchar *id)
{
	const gchar *p;

	if (id == NULL || id[0] == '\0' || strlen(id) > AXIS_HTTP_OAUTH_MAX_VALUE_BYTES)
		return FALSE;
	for (p = id; *p != '\0'; p++) {
		if (!g_ascii_isalnum(*p) && strchr("-._~", *p) == NULL)
			return FALSE;
	}
	return TRUE;
}

/* A scope, a device code or a token: printable ASCII with no space, quote or
 * backslash (escaped as it goes into the form). */
static gboolean
oauth_value_ok(const gchar *value)
{
	const gchar *p;

	if (value == NULL || value[0] == '\0' || strlen(value) > AXIS_HTTP_OAUTH_MAX_VALUE_BYTES)
		return FALSE;
	for (p = value; *p != '\0'; p++) {
		if ((guchar)*p <= 0x20 || (guchar)*p >= 0x7f || *p == '"' || *p == '\\')
			return FALSE;
	}
	return TRUE;
}

/* "name=value", the value escaped as a form's (RFC 3986 unreserved kept). */
static void
append_form_field(
	GString     *out,
	const gchar *name,
	const gchar *value
){
	gchar *escaped = g_uri_escape_string(value, NULL, FALSE);

	if (out->len > 0)
		g_string_append_c(out, '&');
	g_string_append(out, name);
	g_string_append_c(out, '=');
	g_string_append(out, escaped);
	memset(escaped, 0, strlen(escaped));
	g_free(escaped);
}

gboolean
axis_http_post_oauth(
	const AxisHttpConfig  *config,
	AxisHttpOauthStep      step,
	const gchar           *client_id,
	const gchar           *value,
	GBytes               **body,
	AxisHttpResponse      *response,
	GError               **error
){
	g_autoptr(GBytes) payload = NULL;
	AxisHttpConfig oauth;
	GString *form;
	gsize length;
	gchar *text;
	guint i;

	g_return_val_if_fail(config != NULL && config->origin != NULL && body != NULL, FALSE);

	*body = NULL;
	if (response != NULL)
		memset(response, 0, sizeof(*response));
	for (i = 0; i < G_N_ELEMENTS(oauth_requests) && oauth_requests[i].step != step; i++)
		;
	if (i == G_N_ELEMENTS(oauth_requests) || config->auth_header != NULL || !client_id_ok(client_id) ||
	    !oauth_value_ok(value)) {
		g_set_error(error, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_CONFIG,
			"the sign-in request to %s is not one Axis can send; nothing was sent",
			config->peer != NULL ? config->peer : "the provider");
		return FALSE;
	}
	/* The device code and the token are blanked out of every message,
	 * whatever the caller set. */
	oauth = *config;
	oauth.token = oauth_requests[i].secret ? value : NULL;
	oauth.auth_value = NULL;
	form = g_string_new(NULL);
	if (oauth_requests[i].grant != NULL)
		append_form_field(form, "grant_type", oauth_requests[i].grant);
	append_form_field(form, oauth_requests[i].field, value);
	if (oauth_requests[i].hint != NULL)
		append_form_field(form, "token_type_hint", oauth_requests[i].hint);
	append_form_field(form, "client_id", client_id);
	length = form->len;
	text = g_string_free(form, FALSE);
	payload = g_bytes_new_with_free_func(text, length, (GDestroyNotify)wipe, text);
	return request(&oauth, NULL, AXIS_HTTP_OAUTH_METHOD, oauth_requests[i].path, "application/x-www-form-urlencoded",
		payload, NULL, FALSE, oauth_requests[i].pinned, NULL, body, response, error);
}

/* Whether @word occurs in @text. */
static gboolean
holds_word(
	const gchar *text,
	const gchar *word
){
	g_autofree gchar *lower = g_ascii_strdown(text, -1);

	return strstr(lower, word) != NULL;
}

gboolean
axis_http_graphql_document_ok(const gchar *document)
{
	const gchar *p;
	gsize n;

	if (document == NULL)
		return FALSE;
	n = strlen(document);
	if (n == 0 || n > AXIS_HTTP_GRAPHQL_MAX_DOCUMENT_BYTES)
		return FALSE;
	for (p = document; *p != '\0'; p++) {
		/* No comment: the newlines become spaces in the body. */
		if (((guchar)*p < 0x20 && *p != '\n') || (guchar)*p >= 0x7f || *p == '#')
			return FALSE;
	}
	for (p = document; *p == ' ' || *p == '\n'; p++)
		;
	if (strncmp(p, "query", 5) != 0 || g_ascii_isalnum(p[5]) || p[5] == '_')
		return FALSE;
	return !holds_word(document, "mutation") && !holds_word(document, "subscription");
}

static gboolean
graphql_name_ok(const gchar *name)
{
	gsize n;
	gsize i;

	if (name == NULL || (n = strlen(name)) == 0 || n > 32 || g_ascii_isdigit(name[0]))
		return FALSE;
	for (i = 0; i < n; i++) {
		if (!g_ascii_isalnum(name[i]) && name[i] != '_')
			return FALSE;
	}
	return TRUE;
}

static gboolean
graphql_int_ok(
	const gchar *text,
	gsize        n
){
	gsize i;

	if (n == 0 || n > 15)
		return FALSE;
	for (i = 0; i < n; i++) {
		if (!g_ascii_isdigit(text[i]))
			return FALSE;
	}
	return n == 1 || text[0] != '0';
}

/* @variable as JSON in @out, or %FALSE when it is out of shape. */
static gboolean
append_graphql_variable(
	GString                       *out,
	const AxisHttpGraphqlVariable *variable
){
	const gchar *value = variable->value;
	const gchar *p;

	if (!graphql_name_ok(variable->name) || value == NULL)
		return FALSE;
	switch (variable->type) {
	case AXIS_HTTP_GRAPHQL_STRING:
		if (strlen(value) > AXIS_HTTP_GRAPHQL_MAX_STRING_BYTES || !g_utf8_validate(value, -1, NULL))
			return FALSE;
		for (p = value; *p != '\0'; p++) {
			if ((guchar)*p < 0x20 || (guchar)*p == 0x7f)
				return FALSE;
		}
		g_string_append_printf(out, "\"%s\":", variable->name);
		append_json_string(out, value);
		return TRUE;
	case AXIS_HTTP_GRAPHQL_INT:
		if (!graphql_int_ok(value, strlen(value)))
			return FALSE;
		g_string_append_printf(out, "\"%s\":%s", variable->name, value);
		return TRUE;
	case AXIS_HTTP_GRAPHQL_INT_LIST: {
		const gchar *start = value;
		guint items = 0;

		g_string_append_printf(out, "\"%s\":[", variable->name);
		for (p = value;; p++) {
			if (*p != ',' && *p != '\0')
				continue;
			if (!graphql_int_ok(start, (gsize)(p - start)) || ++items > AXIS_HTTP_GRAPHQL_MAX_LIST_ITEMS)
				return FALSE;
			if (items > 1)
				g_string_append_c(out, ',');
			g_string_append_len(out, start, p - start);
			if (*p == '\0')
				break;
			start = p + 1;
		}
		g_string_append_c(out, ']');
		return TRUE;
	}
	default:
		return FALSE;
	}
}

gboolean
axis_http_post_graphql(
	const AxisHttpConfig           *config,
	const gchar                    *document,
	const AxisHttpGraphqlVariable  *variables,
	guint                           n_variables,
	GBytes                        **body,
	AxisHttpResponse               *response,
	GError                        **error
){
	g_autoptr(GBytes) payload = NULL;
	GString *text;
	gboolean ok = TRUE;
	gsize length;
	gchar *built;
	guint i;
	guint j;

	g_return_val_if_fail(config != NULL && config->origin != NULL && body != NULL, FALSE);

	*body = NULL;
	if (response != NULL)
		memset(response, 0, sizeof(*response));
	text = g_string_new("{\"query\":");
	if (!axis_http_graphql_document_ok(document) || n_variables > 8 || (n_variables > 0 && variables == NULL))
		ok = FALSE;
	else {
		/* The document is printable ASCII and newlines: a newline is the one
		 * character that needs more than a backslash. */
		gchar **lines = g_strsplit(document, "\n", -1);
		g_autofree gchar *joined = g_strjoinv(" ", lines);

		g_strfreev(lines);
		append_json_string(text, joined);
		g_string_append(text, ",\"variables\":{");
		for (i = 0; ok && i < n_variables; i++) {
			for (j = 0; j < i; j++) {
				if (g_strcmp0(variables[i].name, variables[j].name) == 0)
					ok = FALSE;
			}
			if (i > 0)
				g_string_append_c(text, ',');
			if (ok)
				ok = append_graphql_variable(text, &variables[i]);
		}
		g_string_append(text, "}}");
	}
	if (!ok) {
		g_string_free(text, TRUE);
		g_set_error(error, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_CONFIG,
			"the query to %s is not one Axis can send; nothing was sent",
			config->peer != NULL ? config->peer : "the provider");
		return FALSE;
	}
	length = text->len;
	built = g_string_free(text, FALSE);
	payload = g_bytes_new_take(built, length);
	return request(config, NULL, graphql_request.method, graphql_request.path, "application/json", payload, NULL,
		FALSE, PINNED_GRAPHQL, NULL, body, response, error);
}

guint
axis_http_session_n_cookies(AxisHttpSession *self)
{
	return self != NULL ? axis_http_cookies_count(self->cookies) : 0;
}

void
axis_http_session_forget_cookies(AxisHttpSession *self)
{
	if (self != NULL)
		axis_http_cookies_clear(self->cookies);
}
