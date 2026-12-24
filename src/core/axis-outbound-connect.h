/*
 * axis-outbound-connect.h - a TCP connection that the HTTP client does not
 * make, with TLS on it when asked
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Every outbound connection of the daemon that is not HTTP is made here: the
 * IRC source of books and each file it is offered (add-books-module,
 * design.md, section 5b), and the mail client (section 6c).  The HTTP ones
 * are made by core/axis-http.c, under the same rules.
 *
 *  - The binding (core/axis-outbound.h) is asked for each connection, on its
 *    socket and before connect(): the socket is tied to the outbound
 *    interface, or closed and never connected.  While the interface is down
 *    nothing is tried, and nothing leaves another way.
 *  - When only public addresses may be reached, each address is judged as it
 *    is about to be connected to, after its name was looked up, by the rule
 *    of axis_http_address_is_public().  One that is not public is passed
 *    over; no packet goes to it.
 *  - The addresses of a name are tried in turn, in the resolver's order, each
 *    under the same two rules.  One that does not answer takes its share of
 *    the time that is left, so that the next is still tried.  A caller may
 *    name addresses to try before those: the name is looked up only when none
 *    of them answers.  Once a server has answered, no other is tried,
 *    whatever TLS says of it.
 *  - TLS is 1.2 or later, and the certificate must verify for the host as it
 *    was given.  One that does not is refused, unless the caller's own
 *    decision (@trust) takes it: there is no switch that turns the check
 *    off.  Nothing of the caller's is sent before both are known, and a server
 *    that is refused gets nothing.  Who answered, and with which certificate,
 *    is given back whether it was taken or not.
 *  - No proxy, whatever the environment or the desktop's settings say.
 *    (GSocketClient is not used: it asks the default proxy resolver unless
 *    it is told not to, and the proxy would then be what is connected to,
 *    bound and judged; and it reads a port out of a host's name.)
 *  - One deadline holds for the whole: the lookup, every address and TLS.
 *
 * Name lookups are the system resolver's and are not bound, as for the HTTP
 * client.  Nothing is logged.
 *
 * Thread-safe: each connection is its own.
 */

#ifndef AXIS_OUTBOUND_CONNECT_H
#define AXIS_OUTBOUND_CONNECT_H

#include <gio/gio.h>
#include <glib.h>

#include "core/axis-outbound.h"

G_BEGIN_DECLS

#define AXIS_OUTBOUND_CONNECT_DEFAULT_TIMEOUT_MS 30000
#define AXIS_OUTBOUND_CONNECT_MAX_ADDRESSES      16	/* of a name, and as many to try first */
#define AXIS_OUTBOUND_CONNECT_MAX_SUBJECT        200	/* characters of a certificate's name */

#define AXIS_OUTBOUND_CONNECT_ERROR (axis_outbound_connect_error_quark())

/**
 * AxisOutboundConnectError:
 * @AXIS_OUTBOUND_CONNECT_ERROR_CONFIG: the host or the port is not one
 * @AXIS_OUTBOUND_CONNECT_ERROR_CANCELLED: the caller's cancellable
 * @AXIS_OUTBOUND_CONNECT_ERROR_TIMEOUT: not done within the time
 * @AXIS_OUTBOUND_CONNECT_ERROR_BINDING: the outbound interface is down, or
 *   cannot take it: Axis's own trouble, and nobody was connected to
 * @AXIS_OUTBOUND_CONNECT_ERROR_ADDRESS: no address of it is public, and only
 *   public ones may be reached
 * @AXIS_OUTBOUND_CONNECT_ERROR_NAME: the host's name has no address
 * @AXIS_OUTBOUND_CONNECT_ERROR_CONNECT: no address answered
 * @AXIS_OUTBOUND_CONNECT_ERROR_TLS: no secure connection, or one of TLS
 *   before 1.2
 * @AXIS_OUTBOUND_CONNECT_ERROR_CERTIFICATE: the certificate did not verify,
 *   and the caller did not take it: see the #AxisOutboundServer
 */
typedef enum
{
	AXIS_OUTBOUND_CONNECT_ERROR_CONFIG,
	AXIS_OUTBOUND_CONNECT_ERROR_CANCELLED,
	AXIS_OUTBOUND_CONNECT_ERROR_TIMEOUT,
	AXIS_OUTBOUND_CONNECT_ERROR_BINDING,
	AXIS_OUTBOUND_CONNECT_ERROR_ADDRESS,
	AXIS_OUTBOUND_CONNECT_ERROR_NAME,
	AXIS_OUTBOUND_CONNECT_ERROR_CONNECT,
	AXIS_OUTBOUND_CONNECT_ERROR_TLS,
	AXIS_OUTBOUND_CONNECT_ERROR_CERTIFICATE
} AxisOutboundConnectError;

GQuark
axis_outbound_connect_error_quark(void);

/**
 * AxisOutboundServer:
 * @address: the address that was connected to ("192.0.2.7")
 * @sha256: (nullable): the SHA-256 of the certificate it presented, 64
 *   hexadecimal digits in lower case; %NULL without TLS, or when the
 *   handshake ended before there was one.  The members below are of it
 * @subject: (nullable): whom the certificate names, as it writes it
 *   ("CN=irc.example.org"): a stranger's words, one line of valid UTF-8 of at
 *   most %AXIS_OUTBOUND_CONNECT_MAX_SUBJECT characters
 * @ends_at: when it ends, in seconds of Unix time, 0 when it does not say
 * @problems: what is wrong with it, 0 when it verified
 *
 * The server that answered.
 */
typedef struct
{
	gchar                *address;
	gchar                *sha256;
	gchar                *subject;
	gint64                ends_at;
	GTlsCertificateFlags  problems;
} AxisOutboundServer;

void
axis_outbound_server_free(AxisOutboundServer *server);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisOutboundServer, axis_outbound_server_free)

/**
 * AxisOutboundTrust:
 * @server: the server, whose certificate did not verify
 *
 * A caller's own decision on a certificate that does not verify: whether its
 * SHA-256 is one that a person has trusted, say.  Whatever is wrong with it
 * is then taken, an end date that has passed too.  Called in the context of
 * the connection, at most once; not for a certificate that verifies.
 *
 * Returns: whether it is taken
 */
typedef gboolean (*AxisOutboundTrust)(const AxisOutboundServer *server, gpointer user_data);

/**
 * AxisOutboundConnectConfig:
 * @host: a host name, or an IPv4 or IPv6 address: letters, digits, "-", "_",
 *   "." and, in an address, ":"
 * @port: its port
 * @peer: (nullable): what messages call it ("the IRC network"), %NULL for
 *   "the server"
 * @traffic: what it is for: whether the binding applies
 * @public_only: connect to public addresses alone
 * @tls: a TLS handshake, with @host as the server's name
 * @trust: (nullable): with @tls, asked when the certificate does not verify;
 *   without one it is refused
 * @trust_data: for @trust; it must live until the connection is finished
 * @first: (nullable) (array zero-terminated=1): addresses to try before those
 *   of @host, whether @host has them or not, at most
 *   %AXIS_OUTBOUND_CONNECT_MAX_ADDRESSES.  Each is under every rule of any
 *   other, and its certificate is judged for @host
 * @timeout_ms: for the whole, 0 for
 *   %AXIS_OUTBOUND_CONNECT_DEFAULT_TIMEOUT_MS
 *
 * Zero it first.  It is copied, but for @trust_data.
 */
typedef struct
{
	const gchar         *host;
	guint16              port;
	const gchar         *peer;
	AxisOutboundTraffic  traffic;
	gboolean             public_only;
	gboolean             tls;
	AxisOutboundTrust    trust;
	gpointer             trust_data;
	const gchar *const  *first;
	guint                timeout_ms;
} AxisOutboundConnectConfig;

/**
 * axis_outbound_connect_async:
 * @cancellable: (nullable): cancelling it, from any thread, ends it at once
 * @callback: called once, in the thread-default main context of this call
 *
 * Connects.
 */
void
axis_outbound_connect_async(
	const AxisOutboundConnectConfig *config,
	GCancellable                    *cancellable,
	GAsyncReadyCallback              callback,
	gpointer                         user_data
);

/**
 * axis_outbound_connect_finish:
 * @server: (out) (optional) (nullable) (transfer full): the server that
 *   answered, on success and after a refusal of its TLS or its certificate;
 *   %NULL when none did
 *
 * Returns: (transfer full) (nullable): the connection: a #GSocketConnection,
 *   or, with TLS, a #GTlsConnection on one; %NULL with @error
 */
GIOStream *
axis_outbound_connect_finish(
	GAsyncResult        *result,
	AxisOutboundServer **server,
	GError             **error
);

/* The same, waiting for it: for a worker thread. */
GIOStream *
axis_outbound_connect(
	const AxisOutboundConnectConfig  *config,
	GCancellable                     *cancellable,
	AxisOutboundServer              **server,
	GError                          **error
);

/**
 * axis_outbound_start_tls:
 * @connection: a connection that axis_outbound_connect() made without TLS,
 *   on which the server agreed to begin it (SMTP's STARTTLS, RFC 3207)
 * @host: the name the certificate must verify for: the one the connection
 *   was made for, never an address
 * @port: the connection's port
 * @peer: (nullable): what messages call it, %NULL for "the server"
 * @server: (nullable): the server that answered, as the connection gave it:
 *   its certificate's members are filled in, whether it is taken or not
 * @timeout_ms: the time the whole handshake may take, however the server
 *   sends its bytes; 0 for no limit but the socket's own
 * @cancellable: (nullable): cancelling it, from any thread, ends it at once
 *
 * Begins TLS on @connection under the rules of a connection made with TLS:
 * 1.2 or later, the certificate verified for @host, and no caller's
 * decision that takes one that does not verify (there is none here).
 * Nothing of the caller's is sent before both are known.  It blocks: for a
 * worker thread (the handshake runs on a main context of its own).
 *
 * Returns: (transfer full) (nullable): the #GTlsConnection on @connection,
 *   or %NULL with %AXIS_OUTBOUND_CONNECT_ERROR_TLS,
 *   %AXIS_OUTBOUND_CONNECT_ERROR_CERTIFICATE,
 *   %AXIS_OUTBOUND_CONNECT_ERROR_TIMEOUT or
 *   %AXIS_OUTBOUND_CONNECT_ERROR_CANCELLED
 */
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
);

/**
 * axis_outbound_connect_set_testing:
 * @allow_loopback: let a loopback address pass the check for a public one,
 *   and nothing else
 * @database: (nullable): the certificate authorities to verify against
 *   instead of the system's
 *
 * FOR TESTS ONLY: a stand-in listens on loopback with a test authority.
 * Nothing in the daemon calls this (tests/test-outbound.c reads the sources
 * to prove it).  %FALSE and %NULL restore the rules.
 */
void
axis_outbound_connect_set_testing(
	gboolean      allow_loopback,
	GTlsDatabase *database
);

G_END_DECLS

#endif /* AXIS_OUTBOUND_CONNECT_H */
