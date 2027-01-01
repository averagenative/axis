/*
 * axis-http.h - the daemon's only outbound HTTP client: constrained
 * requests to one fixed origin at a time
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Every outbound connection the daemon makes goes through here (the media
 * servers of compat/, the metadata providers of meta/, the download clients
 * of download/, and later indexers), so its rules are stated and tested
 * once.  It is built to be boring and to fail closed:
 *
 *  - Requests go only to the configured origin (scheme, host and port,
 *    core/axis-http-origin.h).  The secret is a request header chosen by
 *    the caller (each kind of server has its own), never part of a URL, and
 *    goes only to that origin.  The one exception is a native indexer's key
 *    (Newznab, Torznab), which that protocol takes in the query: the indexer
 *    layer's connection puts it there (indexer/axis-indexer-kind.h), and here
 *    it is still @token, blanked out of every message as every query is.
 *  - Only GET is sent, with one exception: a connection made for a
 *    configured download client (axis_http_session_new() with
 *    %AXIS_HTTP_PURPOSE_DOWNLOAD_CLIENT) may also POST a body to its own
 *    origin, because the download clients' APIs need it.  axis_http_get()
 *    and a session of any other purpose cannot send anything but GET:
 *    asked to POST, such a session fails without sending anything.
 *    The second exception is one pinned request to a media server, declared
 *    below as data (%AXIS_HTTP_RESCAN_METHOD, %AXIS_HTTP_RESCAN_PATH):
 *    axis_http_post_rescan() asks Jellyfin to rescan folders, with a body
 *    this file builds from a fixed shape.  Nothing else can be written to a
 *    media server except Navidrome's six requests, which are a form
 *    (%AXIS_HTTP_SUBSONIC_METHOD, axis_http_post_subsonic()) so that its
 *    credential is in no address.  (Where a Navidrome takes no form, its
 *    Navidrome file sends the same requests as GETs, signed in with a user
 *    name and Subsonic's token only, never with an API key or a password:
 *    compat/axis-compat-notify-navidrome.c.)  The third is one pinned request to a metadata provider
 *    (%AXIS_HTTP_LOGIN_METHOD, %AXIS_HTTP_LOGIN_PATH): axis_http_post_login()
 *    exchanges TheTVDB's key (and PIN) for a token, with a body this file
 *    builds from those two values alone.  The fourth and fifth are a books
 *    provider's sign-in and its queries (Hardcover, add-books-module):
 *    axis_http_post_oauth() sends one of four OAuth requests to its pinned
 *    path, with a form this file builds from fixed field names and the
 *    caller's values, and axis_http_post_graphql() one GraphQL query (never
 *    a mutation) to %AXIS_HTTP_GRAPHQL_PATH, with a body built here.
 *  - A redirect is followed only to the same scheme, host and port, at most
 *    %AXIS_HTTP_MAX_REDIRECTS times.  Any other redirect fails the request
 *    without a request to the other place: the secret is not sent there.
 *    A POST is never followed on any redirect, not even to its own origin:
 *    its body is sent once, to the address it was meant for.  (libsoup's
 *    own redirect handling is switched off: each hop is checked here.)
 *    The one exception is axis_http_fetch_release(), below: an indexer's
 *    release file, behind one redirect to the indexer's own site.  The
 *    other is an image that a config with @redirect_hosts asks for: a GET
 *    that carries no secret may follow at most
 *    %AXIS_HTTP_MAX_IMAGE_REDIRECTS redirects off its origin, each to https
 *    on one of the hosts the config lists, as a release's site is followed
 *    (a session of its own, the address checked public where it is
 *    connected to, nothing of the caller's sent there).
 *  - The body is read in pieces and refused beyond a size cap, and the
 *    whole exchange (connecting, the head, the body) has a deadline, so
 *    that a response that is too large, never ends or arrives a byte at a
 *    time ends the request with an error.
 *  - TLS certificates are verified, with an explicit option to accept an
 *    untrusted (self-signed) one.
 *  - Proxy environment variables are ignored; the response is not
 *    decompressed.  No cookies are kept, except by a download client's
 *    session: there, in memory only, the cookies its origin sets
 *    (core/axis-http-cookie.h), sent back to that origin only.
 *  - Every error message is written here from fixed text; what the library
 *    adds (a socket error) is cleaned, and the secret is blanked out of it
 *    if it ever appears, as are a session's cookies and further secrets, a
 *    request's query string and anything that looks like one.  Neither a
 *    request body nor a response body is ever put in a message.
 *  - When outbound.bind names an interface (core/axis-outbound.h), each
 *    TCP connection the binding applies to (by @traffic and the address
 *    connected to) is tied to that interface and its address as it is made,
 *    or not made at all when the interface is missing, down or without an
 *    address: the request then fails with %AXIS_HTTP_ERROR_CONNECT, saying
 *    so, and nothing was sent anywhere.  Every request has a libsoup
 *    session of its own, so no connection outlives the request it was made
 *    for: there is no pool of connections bound under an older state.  The
 *    one that is kept (AxisHttpKept) is closed where the binding may apply.
 *
 * What a request carries: the path and query the caller gives, Host, the
 * fixed user agent, Accept, the secret's header (when there is one), the
 * caller's own extra headers, and for a download client's session its
 * cookies and the POST body with its content type; nothing else.
 *
 *  - A direct source of books (add-books-module, stage 6) is asked with a
 *    config whose @public_only is set: https only, the certificate verified
 *    whatever else the config says, and every connection made to a public
 *    address, checked as a release's followed redirect is, or not made.  Its
 *    file may be handed to the caller in pieces (@take) in place of being
 *    kept in memory.
 *
 * Blocking: call from a worker thread (a job).  A private main context is
 * used, so the caller's loop is not touched.
 */

#ifndef AXIS_HTTP_H
#define AXIS_HTTP_H

#include <gio/gio.h>
#include <glib.h>

#include "core/axis-http-blank.h"
#include "core/axis-http-origin.h"
#include "core/axis-outbound.h"

G_BEGIN_DECLS

#define AXIS_HTTP_MAX_REDIRECTS      3

/* How many redirects off its origin a request with @redirect_hosts may
 * follow (an image behind an archive's two: Open Library's covers). */
#define AXIS_HTTP_MAX_IMAGE_REDIRECTS 2
#define AXIS_HTTP_DEFAULT_TIMEOUT_MS 15000
#define AXIS_HTTP_DEFAULT_MAX_BYTES  (4 * 1024 * 1024)

/* The largest body a POST may carry (a release file, with the encoding a
 * client's API wraps it in). */
#define AXIS_HTTP_MAX_REQUEST_BYTES  (96 * 1024 * 1024)

/* A Location header longer than this is not followed and not reported. */
#define AXIS_HTTP_MAX_LOCATION_BYTES 4096

/* A Retry-After longer than this is taken as this. */
#define AXIS_HTTP_MAX_RETRY_AFTER_S  86400

#define AXIS_HTTP_ERROR (axis_http_error_quark())

typedef enum
{
	AXIS_HTTP_ERROR_CONFIG,		/* no address, bad path */
	AXIS_HTTP_ERROR_CONNECT,	/* could not reach the server */
	AXIS_HTTP_ERROR_TLS,		/* the certificate was not accepted */
	AXIS_HTTP_ERROR_STATUS,		/* a status other than 2xx */
	AXIS_HTTP_ERROR_REDIRECT,	/* to somewhere else, or too many */
	AXIS_HTTP_ERROR_TOO_LARGE,
	AXIS_HTTP_ERROR_TIMEOUT,
	AXIS_HTTP_ERROR_CANCELLED,
	AXIS_HTTP_ERROR_FAILED
} AxisHttpError;

GQuark
axis_http_error_quark(void);

/**
 * AxisHttpTakeFunc:
 * @data: (array length=length): the next piece of a 2xx answer's body
 *
 * Takes one piece of a body.  Returns %FALSE to end the request there.
 */
typedef gboolean (*AxisHttpTakeFunc)(
	const guint8 *data,
	gsize         length,
	gpointer      user_data
);

/* A request's head was written at @sent_us (g_get_monotonic_time()), just
 * now; on the request's thread. */
typedef void (*AxisHttpSentFunc)(
	gint64   sent_us,
	gpointer user_data
);

/**
 * AxisHttpKept:
 *
 * One connection to one origin that is kept open between requests
 * (AxisHttpConfig.kept), for a server whose TLS handshake costs far more
 * than its answers (MusicBrainz's took 8 seconds on 2026-12-27, and its
 * answers a quarter of one).  Every other request opens its own.  One
 * request at a time is on it: a second at the same moment waits for it, as
 * long as it may take to connect.  It is closed after 90 seconds with no
 * request, whether or not another comes, after a request that failed without
 * an answer, and within a second of outbound.bind coming to apply to its
 * traffic, whose requests each open and tie their own.  One that the server
 * closed is opened again, once a request.
 *
 * AxisHttpConfig.connect_timeout_ms (0: none) is a limit of its own for
 * having a connection open, name look-up and TLS included, counted from the
 * request's start, with @timeout_ms then counted from when the request's head
 * is written.  It holds too for a connection opened later in the request, for
 * a redirect or in place of one that closed with no answer, so a request
 * never takes longer than the two together.  Without it @timeout_ms holds for
 * the whole request.
 */
typedef struct _AxisHttpKept AxisHttpKept;

/* Returns: (nullable): %NULL when Axis is built with a libsoup older than
 * 3.4, with which nothing can be kept: every request then opens its own. */
AxisHttpKept *
axis_http_kept_new(void);

/* For the tests: closed after @idle_ms with no request. */
void
axis_http_kept_set_idle(
	AxisHttpKept *self,
	guint         idle_ms
);

/* (No request may be on it.) */
void
axis_http_kept_free(AxisHttpKept *self);

/**
 * AxisHttpConfig:
 * @origin: where the requests go; borrowed
 * @auth_header: (nullable): the name of the request header that carries the
 *   secret ("X-Plex-Token", "Authorization"); borrowed
 * @auth_value: (nullable): that header's value (the secret, or the secret
 *   inside the server's own syntax); borrowed.  The caller makes it from the
 *   settings of the same server @origin belongs to: it is sent to @origin
 *   and nowhere else, so one server's secret cannot reach another's address
 * @token: (nullable): the secret itself, blanked out of every message the
 *   client writes; borrowed
 * @accept_untrusted_certificate: accept a certificate that does not verify
 * @timeout_ms: the deadline of one request, 0 for the default
 * @max_bytes: the largest body accepted, 0 for the default
 * @cancellable: (nullable): cancels the request (a job being cancelled)
 * @peer: (nullable): what the messages call the server, such as "the
 *   metadata provider"; %NULL is "the media server"
 * @secret_name: (nullable): what the messages call the secret, such as
 *   "key"; %NULL is "token"
 * @user_agent: (nullable): the fixed User-Agent; %NULL is "axisd"
 * @accept: (nullable): the Accept header; %NULL is "application/json", and
 *   "" none at all
 * @traffic: what the connection is for, which decides whether outbound.bind
 *   applies to it (core/axis-outbound.h); 0 is
 *   %AXIS_OUTBOUND_TRAFFIC_UNNAMED, which is bound as an indexer's is, so a
 *   config that forgets to say is bound rather than not (a test reads the
 *   sources to check that every config says)
 * @redirect_hosts: (nullable) (array zero-terminated=1): for a GET with no
 *   secret (no @auth_value, no session) only: the hosts a redirect off the
 *   origin may lead to, at most %AXIS_HTTP_MAX_IMAGE_REDIRECTS times, each
 *   over https.  An entry is a host name, matched whole, or ".name", which
 *   matches any host under name (not name itself).  A redirect to any other
 *   host is refused as ever.  Declared by the caller, never taken from an
 *   answer; borrowed
 * @public_only: for axis_http_get_full() alone: @origin must be https, its
 *   certificate must verify (@accept_untrusted_certificate is not allowed),
 *   and each connection is made to a public address or not at all
 *   (axis_http_address_is_public(), judged as it is made).  Of an answer of
 *   400 to 599 the first bytes are in AxisHttpResponse.refusal
 * @no_redirect: with @public_only: no redirect is followed, not even one to
 *   the same origin
 * @take: (nullable): with @public_only: takes a 2xx answer's body in pieces,
 *   at most @max_bytes in all; the body returned is then empty
 * @take_data: (closure take)
 * @idle_ms: with @public_only: how long the server may send nothing, 0 for
 *   as long as the whole request may take
 * @offsite_user_agent: (nullable): the User-Agent of a request that a
 *   redirect takes off the origin (to an image host, or an indexer's site);
 *   %NULL is @user_agent.  A provider that asks for a contact address in
 *   @user_agent gets it, and the host that it sends Axis to does not
 * @connect_timeout_ms: see #AxisHttpKept
 * @kept: (nullable): the connection that is kept, see #AxisHttpKept
 * @interval_ms: the least time between two requests that this one comes to
 *   (a redirect, or one sent again because its connection closed with no
 *   answer), 0 for none
 * @sent: (nullable): called each time a request's head was written, before
 *   its answer is waited for
 * @sent_data: (closure sent)
 *
 * Fields added later are at the end: a config made with memset() to zero
 * and the fields it needs behaves as before.
 */
typedef struct
{
	const AxisHttpOrigin *origin;
	const gchar          *auth_header;
	const gchar          *auth_value;
	const gchar          *token;
	gboolean              accept_untrusted_certificate;
	guint                 timeout_ms;
	gsize                 max_bytes;
	GCancellable         *cancellable;
	const gchar          *peer;
	const gchar          *secret_name;
	const gchar          *user_agent;
	const gchar          *accept;
	AxisOutboundTraffic   traffic;
	const gchar *const   *redirect_hosts;
	gboolean              public_only;
	gboolean              no_redirect;
	AxisHttpTakeFunc      take;
	gpointer              take_data;
	guint                 idle_ms;
	const gchar          *offsite_user_agent;
	guint                 connect_timeout_ms;
	AxisHttpKept         *kept;
	guint                 interval_ms;
	AxisHttpSentFunc      sent;
	gpointer              sent_data;
} AxisHttpConfig;

/**
 * AxisHttpResponse:
 * @status: the status of the last answer received, 0 if none was
 * @retry_after_s: for an answer other than 2xx that carried Retry-After,
 *   the seconds to wait from now (0 to %AXIS_HTTP_MAX_RETRY_AFTER_S);
 *   -1 when it carried none
 * @ratelimit_wait_s: for an answer other than 2xx whose X-RateLimit-Remaining
 *   is 0 (or absent) and that carried X-RateLimit-Reset, the seconds until
 *   then (0 to %AXIS_HTTP_MAX_RETRY_AFTER_S); -1 when it carried none.  For a
 *   caller that has no Retry-After to go by (GitHub's API gives none for an
 *   ordinary refusal)
 * @content_type: (nullable): of a 2xx answer, its media type in lower case
 *   without parameters ("image/jpeg"), or %NULL when it stated none
 * @sent: the request's head was written to the server's connection: the
 *   server may have acted on it, whatever happened after.  %FALSE means it
 *   certainly was not (the connection or its TLS failed, or the request
 *   was refused here before it was made)
 * @location: (nullable): for a redirect that was refused because it leads
 *   to another origin (the request failed with %AXIS_HTTP_ERROR_REDIRECT),
 *   the Location header as the server wrote it, when it is plain printable
 *   ASCII of at most %AXIS_HTTP_MAX_LOCATION_BYTES bytes; otherwise %NULL.
 *   Nothing was sent to that place.  It is the server's text: untrusted,
 *   to be read (a magnet link, say) and never requested, and it is never
 *   put in an error message here
 * @offsite: the request followed its one redirect off the origin
 *   (axis_http_fetch_release() only): @status, @content_type and @location,
 *   and the failure if there was one, are the indexer's site's, not the
 *   configured server's
 * @refusal: (nullable): of a 403 answered to a download client's request or
 *   to an indexer's (traffic %AXIS_OUTBOUND_TRAFFIC_INDEXER, without a
 *   session), the first %AXIS_HTTP_REFUSAL_BYTES bytes of its body, so that a
 *   kind can tell one kind of refusal from another (SABnzbd's host-name check
 *   from a refused key; a site's browser challenge from a refusal).  Of a 400
 *   too for a session given axis_http_session_allow_rest().
 *   Untrusted text from the server: to be compared with, never put in a
 *   message.  %NULL for any other answer
 * @challenged: an answer that is not a 2xx came with Cloudflare's
 *   "cf-mitigated: challenge" header: a browser challenge in place of what
 *   was asked, whatever its status (403 or 503)
 * @ratelimit_policy: (nullable): the answer's RateLimit-Policy header (the
 *   IETF draft "RateLimit header fields for HTTP"), whatever its status,
 *   when it is printable ASCII of at most %AXIS_HTTP_RATELIMIT_BYTES bytes;
 *   untrusted text, for the caller's parser
 * @ratelimit: (nullable): its RateLimit header, likewise
 * @ratelimit_zone: of an answer other than 2xx, its X-RateLimit-Zone header
 *   in lower case: a word that names the limit that refused the request
 *   (MusicBrainz's "global" is everyone's together); "" when it carried
 *   none, "?" for one that is not a printable word of fewer than
 *   %AXIS_HTTP_RATELIMIT_ZONE_BYTES bytes.  Untrusted text, to be compared
 *   with only
 * @unconnected: with AxisHttpConfig.connect_timeout_ms: the request failed
 *   for want of a connection (none open in time, refused, or its handshake
 *   dropped).  It was not sent, or (@sent) once, on a kept connection that
 *   closed with no answer
 * @sent_us: when its head was last written (g_get_monotonic_time()), 0 when
 *   it was not
 *
 * For a pinned OAuth or GraphQL request (axis_http_post_oauth(),
 * axis_http_post_graphql()), @refusal holds the first
 * %AXIS_HTTP_REFUSAL_BYTES bytes of any answer of 400 to 599, which says
 * why in a member "error" or "errors".
 *
 * What the server said, beside the body: for a caller that must honour a
 * request to wait (a 429), check what the server claims a body is, know
 * whether a request that failed may still have arrived, or read what a
 * redirect it was not allowed to follow pointed at.
 */
#define AXIS_HTTP_RATELIMIT_ZONE_BYTES 32

typedef struct
{
	guint     status;
	gint64    retry_after_s;
	gint64    ratelimit_wait_s;
	gchar    *content_type;
	gboolean  sent;
	gchar    *location;
	gboolean  offsite;
	gchar    *refusal;
	gboolean  challenged;
	gchar    *ratelimit_policy;
	gchar    *ratelimit;
	gchar     ratelimit_zone[AXIS_HTTP_RATELIMIT_ZONE_BYTES];
	gboolean  unconnected;
	gint64    sent_us;
} AxisHttpResponse;

/* How much of a 403's body is kept in AxisHttpResponse.refusal. */
#define AXIS_HTTP_REFUSAL_BYTES 512

/* The longest RateLimit-Policy or RateLimit header kept. */
#define AXIS_HTTP_RATELIMIT_BYTES 512

void
axis_http_response_clear(AxisHttpResponse *response);

/**
 * axis_http_get:
 * @config: the connection
 * @path: an absolute path with an optional query ("/identity",
 *   "/library/metadata/123"); never a full URL
 * @headers: (nullable): further request headers, name and value pairs
 *   ended by %NULL (the authentication and the accept header are added here)
 * @body: (out) (transfer full): the body of a 2xx answer
 * @error: (nullable): return location for an error in %AXIS_HTTP_ERROR
 *
 * Returns: %TRUE on a 2xx answer within the limits
 */
gboolean
axis_http_get(
	const AxisHttpConfig *config,
	const gchar          *path,
	const gchar *const   *headers,
	GBytes              **body,
	GError              **error
);

/**
 * axis_http_get_full:
 * @response: (out) (optional): what the server said; cleared first, and
 *   filled whether or not the request succeeds (free with
 *   axis_http_response_clear())
 *
 * As axis_http_get().
 */
gboolean
axis_http_get_full(
	const AxisHttpConfig *config,
	const gchar          *path,
	const gchar *const   *headers,
	GBytes              **body,
	AxisHttpResponse     *response,
	GError              **error
);

/**
 * axis_http_fetch_release:
 * @config: the indexer source's connection, as for axis_http_get_full()
 * @path: the release's fetch reference on the source's own origin
 * @headers: (nullable): as for axis_http_get(), sent to the source only
 * @body: (out) (transfer full): the body of a 2xx answer
 * @response: (out) (optional): as for axis_http_get_full();
 *   @response->offsite says which server answered last
 *
 * As axis_http_get_full(), with one difference, for the one request that
 * needs it: an indexer source that answers a release's download with a
 * redirect to the indexer's own site (Prowlarr's per-indexer "Redirect").
 * A redirect off the configured origin is followed once, and only:
 *
 *  - to an absolute https address with a host and no user or password, of
 *    plain printable ASCII and at most %AXIS_HTTP_MAX_LOCATION_BYTES;
 *  - to a public address: the address each connection is about to be made
 *    to is checked before it is made, and again once it is connected, and a
 *    loopback, private, shared, link-local, unique-local, site-local,
 *    multicast, unspecified, documentation, benchmarking or reserved address
 *    (IPv4, IPv6, and IPv4 inside IPv6: mapped, NAT64, 6to4) ends the request
 *    with nothing sent there.  A name is checked by what it resolves to at
 *    the moment of connecting, so a second lookup cannot differ;
 *  - as a fresh request on a connection of its own: the method GET, the
 *    path and query of that address, its Host, and the fixed user agent.
 *    Not the source's key or its header, not the caller's @headers, not the
 *    Accept header, not a cookie (none is kept), and nothing the source said;
 *  - with the certificate verified against the system's certificate
 *    authorities, whatever @config->accept_untrusted_certificate says;
 *  - within the same deadline and the same size cap, and not redirected
 *    again: a second redirect fails the request (its Location is reported,
 *    as for any refused redirect, never followed).
 *
 * The redirect's address holds the indexer's key: it is kept only for the
 * request, wiped after it, never in @response, never logged, and blanked out
 * of every message.  The body's kind (an NZB, a torrent) is the caller's to
 * check.  Only the indexer layer's release fetch calls this (a test reads
 * the sources: tests/test-http.c).
 *
 * Returns: %TRUE on a 2xx answer within the limits
 */
gboolean
axis_http_fetch_release(
	const AxisHttpConfig *config,
	const gchar          *path,
	const gchar *const   *headers,
	GBytes              **body,
	AxisHttpResponse     *response,
	GError              **error
);

/**
 * axis_http_address_is_public:
 * @address: an IPv4 or IPv6 address
 *
 * Whether a connection to @address leaves the local networks: %FALSE for
 * every range axis_http_fetch_release() refuses.
 */
gboolean
axis_http_address_is_public(GInetAddress *address);

/* Where a connection to @address goes, for outbound.bind
 * (axis_outbound_applies()): this machine, a local network or the internet. */
AxisOutboundDestination
axis_http_address_destination(GInetAddress *address);

/**
 * axis_http_set_offsite_testing:
 * @allow_loopback: let a loopback address (127.0.0.0/8, ::1, and the same
 *   inside IPv6) pass axis_http_fetch_release()'s check, and nothing else
 * @database: (nullable): the certificate authorities its followed request
 *   verifies against instead of the system's
 *
 * FOR TESTS ONLY: the stand-in for an indexer's site listens on loopback
 * with a test authority.  Nothing in the daemon calls this and no setting
 * reaches it (tests/test-http.c reads the sources to prove it).  %FALSE and
 * %NULL restore the rules.
 */
void
axis_http_set_offsite_testing(
	gboolean      allow_loopback,
	GTlsDatabase *database
);

/**
 * axis_http_parse_retry_after:
 * @value: (nullable): a Retry-After header: delta-seconds or an HTTP date
 * @now_s: the current Unix time, for a date
 *
 * Returns: the seconds to wait (0 to %AXIS_HTTP_MAX_RETRY_AFTER_S), or -1
 *   when @value is neither form
 */
gint64
axis_http_parse_retry_after(
	const gchar *value,
	gint64       now_s
);

/**
 * axis_http_parse_ratelimit_reset:
 * @value: (nullable): an X-RateLimit-Reset header: the Unix time (seconds)
 *   at which the allowance returns, as GitHub writes it
 * @now_s: the current Unix time
 *
 * Returns: the seconds to wait (0 to %AXIS_HTTP_MAX_RETRY_AFTER_S), or -1
 *   when @value is not whole digits
 */
gint64
axis_http_parse_ratelimit_reset(
	const gchar *value,
	gint64       now_s
);

/* Text safe to store and show: @text cleaned, @token blanked out, then cut
 * to @max_chars (blanked before the cut, so that no part of it is left). */
gchar *
axis_http_scrub(
	const gchar *text,
	const gchar *token,
	guint        max_chars
);

/* @text with every query string in it ("?" up to the next space) blanked
 * out: for text a library wrote, which might hold an address. */
gchar *
axis_http_scrub_queries(const gchar *text);

/* Whether @error is a certificate fault (bad or required certificate), as
 * opposed to a handshake that was dropped or never finished. */
gboolean
axis_http_tls_error_is_certificate(const GError *error);

/* ── The one write to a media server ────────────────────────────── */

/* Declared as data, and the only thing that lets a connection that is not a
 * download client's send anything but GET: this method to exactly this path
 * (no query), with a body this file builds (axis_http_post_rescan()). */
#define AXIS_HTTP_RESCAN_METHOD       "POST"
#define AXIS_HTTP_RESCAN_PATH         "/Library/Media/Updated"

/* At most this many folders in one request, each at most this many bytes. */
#define AXIS_HTTP_RESCAN_MAX_UPDATES  32
#define AXIS_HTTP_RESCAN_MAX_PATH_BYTES 1024

typedef enum
{
	AXIS_HTTP_RESCAN_CREATED,
	AXIS_HTTP_RESCAN_MODIFIED,
	AXIS_HTTP_RESCAN_DELETED
} AxisHttpRescanType;

typedef struct
{
	const gchar        *path;	/* a folder as the server sees it: absolute, valid UTF-8, no control characters */
	AxisHttpRescanType  type;
} AxisHttpRescanUpdate;

/**
 * axis_http_rescan_permitted:
 * @method: a request's method
 * @path: its path and query as it would be sent
 *
 * Whether a request that is not made for a download client's session may be
 * sent: only the pinned rescan request, by exact method and exact path.  The
 * same test gates every request in this file.
 */
gboolean
axis_http_rescan_permitted(
	const gchar *method,
	const gchar *path
);

/**
 * axis_http_post_rescan:
 * @config: the media server's connection, as for axis_http_get()
 * @updates: the folders and what happened to each
 * @n_updates: how many, 1 to %AXIS_HTTP_RESCAN_MAX_UPDATES
 * @response: (out) (optional): as for axis_http_get_full()
 *
 * POSTs {"Updates":[{"Path":"...","UpdateType":"Created"}, ...]} to
 * %AXIS_HTTP_RESCAN_PATH, with the secret in its header as for a read.  The
 * body is built here from @updates and nothing else; an update that is out of
 * shape (no path, a path that is not absolute or has a control character or
 * is too long, an unknown type) or too many of them fail with
 * %AXIS_HTTP_ERROR_CONFIG, sending nothing.  The answer's body is not wanted
 * (a 204 is the usual one).  A redirect of any kind fails the request with
 * %AXIS_HTTP_ERROR_REDIRECT: it is never followed, so the body is sent once,
 * to the origin it was meant for.
 *
 * Returns: %TRUE on a 2xx answer
 */
gboolean
axis_http_post_rescan(
	const AxisHttpConfig       *config,
	const AxisHttpRescanUpdate *updates,
	guint                       n_updates,
	AxisHttpResponse           *response,
	GError                    **error
);

/* ── Navidrome's requests as a form ─────────────────────────────── */

/* Navidrome speaks the Subsonic API.  Where it offers OpenSubsonic's
 * formPost extension, a request goes as a POST with the credential in a form
 * body, so that the credential is in no address (the server's and a proxy's
 * logs hold addresses).  Declared as data, as the rescan is: this method to
 * exactly one of six paths (no query), with a body this file builds from
 * fixed field names (axis_http_post_subsonic()).  Only startScan changes
 * anything on the server: the others read (the connection, the libraries,
 * whether a scan runs, and whether the user is an administrator). */
#define AXIS_HTTP_SUBSONIC_METHOD     "POST"
#define AXIS_HTTP_SUBSONIC_PING_PATH    "/rest/ping"
#define AXIS_HTTP_SUBSONIC_FOLDERS_PATH "/rest/getMusicFolders"
#define AXIS_HTTP_SUBSONIC_SCAN_PATH    "/rest/startScan"
#define AXIS_HTTP_SUBSONIC_STATUS_PATH  "/rest/getScanStatus"
#define AXIS_HTTP_SUBSONIC_USER_PATH    "/rest/getUser"
#define AXIS_HTTP_SUBSONIC_TOKEN_INFO_PATH "/rest/tokenInfo"

/* The longest user name, key, token, salt and target taken. */
#define AXIS_HTTP_SUBSONIC_MAX_VALUE_BYTES 1100

/* The most folders one scan names (Navidrome takes "target" more than once,
 * and scans them all in one scan). */
#define AXIS_HTTP_SUBSONIC_MAX_TARGETS 50

typedef enum
{
	AXIS_HTTP_SUBSONIC_PING = 1,
	AXIS_HTTP_SUBSONIC_FOLDERS,
	AXIS_HTTP_SUBSONIC_SCAN,
	AXIS_HTTP_SUBSONIC_SCAN_STATUS,
	AXIS_HTTP_SUBSONIC_USER,
	AXIS_HTTP_SUBSONIC_TOKEN_INFO
} AxisHttpSubsonicCall;

/**
 * AxisHttpSubsonicForm:
 * @api_key: (nullable): OpenSubsonic's API key (the form field "apiKey"), or
 *   %NULL to sign in with a user name
 * @user: (nullable): the user name ("u"), with @token and @salt
 * @token: (nullable): the token of Subsonic's sign-in: the hexadecimal MD5 of
 *   the password followed by @salt ("t")
 * @salt: (nullable): the salt ("s"): hexadecimal
 * @targets: (nullable) (array zero-terminated=1): for the scan alone, one to
 *   %AXIS_HTTP_SUBSONIC_MAX_TARGETS folders, each "<library id>:<folder>"
 *   (a "target" field each)
 * @username: (nullable): for getUser alone, the user asked about ("username")
 */
typedef struct
{
	const gchar        *api_key;
	const gchar        *user;
	const gchar        *token;
	const gchar        *salt;
	const gchar *const *targets;
	const gchar        *username;
} AxisHttpSubsonicForm;

/**
 * axis_http_subsonic_permitted:
 * @method: a request's method
 * @path: its path as it would be sent
 *
 * Whether a request without a download client's session may be sent as one of
 * Navidrome's six: %AXIS_HTTP_SUBSONIC_METHOD to one of the six paths,
 * exactly.
 */
gboolean
axis_http_subsonic_permitted(
	const gchar *method,
	const gchar *path
);

/**
 * axis_http_post_subsonic:
 * @config: the media server's connection, as for axis_http_get(), without a
 *   header for the secret (the secret is in the form); its @token is the
 *   password or the key, and is blanked out of every message
 * @call: which of the six requests
 * @form: the credential and, for the scan, the targets (for getUser, the
 *   user name asked about)
 * @body: (out) (transfer full): the body of a 2xx answer
 * @response: (out) (optional): as for axis_http_get_full()
 *
 * POSTs a form of the fields "apiKey", or "u", "t" and "s"; "v", "c" and "f"
 * (fixed: the API's version, "axis", and JSON); for the scan a "target" for
 * each folder; and for getUser "username".  Every value is escaped as a
 * form's is.  A form out of shape (no credential, both kinds of credential,
 * a value with a control character or too long, a target for a request that
 * takes none, no target or more than %AXIS_HTTP_SUBSONIC_MAX_TARGETS for the
 * scan, a user name asked about by any request but getUser or none by it, a
 * token or a salt that is not hexadecimal) fails with
 * %AXIS_HTTP_ERROR_CONFIG, sending nothing.  A redirect of any kind fails the
 * request: the form is sent once, to the origin it was meant for.
 *
 * Returns: %TRUE on a 2xx answer
 */
gboolean
axis_http_post_subsonic(
	const AxisHttpConfig       *config,
	AxisHttpSubsonicCall        call,
	const AxisHttpSubsonicForm *form,
	GBytes                    **body,
	AxisHttpResponse           *response,
	GError                    **error
);

/* ── The one write to a metadata provider ───────────────────────── */

/* Declared as data, as the rescan is: this method to exactly this path (no
 * query), with a body this file builds (axis_http_post_login()).  TheTVDB's
 * API version 4 logs in there (add-metadata-tvdb). */
#define AXIS_HTTP_LOGIN_METHOD        "POST"
#define AXIS_HTTP_LOGIN_PATH          "/v4/login"

/* The longest key and PIN a login body carries. */
#define AXIS_HTTP_LOGIN_MAX_SECRET_BYTES 255

/**
 * axis_http_login_permitted:
 *
 * Whether a request that is not a download client's may be sent as the
 * pinned login: exactly %AXIS_HTTP_LOGIN_METHOD to %AXIS_HTTP_LOGIN_PATH.
 */
gboolean
axis_http_login_permitted(
	const gchar *method,
	const gchar *path
);

/**
 * axis_http_post_login:
 * @config: the provider's connection, as for axis_http_get(), without an
 *   @auth_header (the login carries no credential header); @token should be
 *   @key, so that it is blanked out of every message
 * @key: the API key: 1 to %AXIS_HTTP_LOGIN_MAX_SECRET_BYTES printable ASCII
 *   characters, without a space, a quote or a backslash
 * @pin: (nullable): the subscriber PIN, of the same form; %NULL or "" sends
 *   none (the field is left out, as the provider asks)
 * @body: (out) (transfer full): the body of a 2xx answer (the token in it)
 * @response: (out) (optional): as for axis_http_get_full()
 *
 * POSTs {"apikey":"...","pin":"..."} to %AXIS_HTTP_LOGIN_PATH.  The body is
 * built here from @key and @pin and nothing else; a key or PIN out of shape
 * fails with %AXIS_HTTP_ERROR_CONFIG, sending nothing.  Both are blanked out
 * of every message.  A redirect of any kind fails the request with
 * %AXIS_HTTP_ERROR_REDIRECT: the body is sent once, to @config's origin.
 *
 * Returns: %TRUE on a 2xx answer within the limits
 */
gboolean
axis_http_post_login(
	const AxisHttpConfig  *config,
	const gchar           *key,
	const gchar           *pin,
	GBytes               **body,
	AxisHttpResponse      *response,
	GError               **error
);

/* ── A books provider's sign-in and queries ─────────────────────── */

/* Declared as data, as the login is: the OAuth 2.0 requests of a sign-in by
 * the device authorization grant (RFC 8628), its refresh (RFC 6749, 6) and
 * its revocation (RFC 7009), each this method to exactly its path (no
 * query), and the one GraphQL path.  Hardcover's (add-books-module; its
 * assumptions are in meta/axis-meta-hardcover-assumed.h). */
#define AXIS_HTTP_OAUTH_METHOD        "POST"
#define AXIS_HTTP_OAUTH_DEVICE_PATH   "/oauth2/device"
#define AXIS_HTTP_OAUTH_TOKEN_PATH    "/oauth2/token"
#define AXIS_HTTP_OAUTH_REVOKE_PATH   "/oauth2/revoke"
#define AXIS_HTTP_GRAPHQL_METHOD      "POST"
#define AXIS_HTTP_GRAPHQL_PATH        "/v1/graphql"

/* The longest client id, scope, device code or token a form carries. */
#define AXIS_HTTP_OAUTH_MAX_VALUE_BYTES 2048

/* The longest GraphQL document, string variable, and integer list. */
#define AXIS_HTTP_GRAPHQL_MAX_DOCUMENT_BYTES 8192
#define AXIS_HTTP_GRAPHQL_MAX_STRING_BYTES   1024
#define AXIS_HTTP_GRAPHQL_MAX_LIST_ITEMS     100

/**
 * AxisHttpOauthStep:
 * @AXIS_HTTP_OAUTH_DEVICE: start a sign-in: client_id and scope to
 *   %AXIS_HTTP_OAUTH_DEVICE_PATH; @value is the scope (not a secret)
 * @AXIS_HTTP_OAUTH_POLL: ask whether it was approved: grant_type
 *   urn:ietf:params:oauth:grant-type:device_code, device_code and client_id
 *   to %AXIS_HTTP_OAUTH_TOKEN_PATH; @value is the device code
 * @AXIS_HTTP_OAUTH_REFRESH: exchange a refresh token: grant_type
 *   refresh_token, refresh_token and client_id to
 *   %AXIS_HTTP_OAUTH_TOKEN_PATH; @value is the refresh token
 * @AXIS_HTTP_OAUTH_REVOKE: end a sign-in: token, token_type_hint
 *   refresh_token and client_id to %AXIS_HTTP_OAUTH_REVOKE_PATH; @value is
 *   the refresh token
 */
typedef enum
{
	AXIS_HTTP_OAUTH_DEVICE = 1,
	AXIS_HTTP_OAUTH_POLL,
	AXIS_HTTP_OAUTH_REFRESH,
	AXIS_HTTP_OAUTH_REVOKE
} AxisHttpOauthStep;

/**
 * axis_http_oauth_permitted:
 *
 * Whether a request that is not a download client's may be sent as the
 * pinned OAuth request @step: exactly %AXIS_HTTP_OAUTH_METHOD to its path.
 */
gboolean
axis_http_oauth_permitted(
	AxisHttpOauthStep  step,
	const gchar       *method,
	const gchar       *path
);

/**
 * axis_http_post_oauth:
 * @config: the provider's connection, as for axis_http_get(), without an
 *   @auth_header (the form is the only credential); @token is ignored: the
 *   value is blanked out of every message whatever the caller set
 * @step: which request
 * @client_id: the public client's id: 1 to %AXIS_HTTP_OAUTH_MAX_VALUE_BYTES
 *   of letters, digits, '-', '.', '_' and '~'
 * @value: the scope, the device code or the refresh token (see
 *   #AxisHttpOauthStep): 1 to %AXIS_HTTP_OAUTH_MAX_VALUE_BYTES printable
 *   ASCII characters without a space, a quote or a backslash
 * @body: (out) (transfer full): the body of a 2xx answer
 * @response: (out) (optional): as for axis_http_get_full(); for an answer of
 *   400 to 599, @refusal holds the start of its body (the OAuth "error")
 *
 * POSTs an application/x-www-form-urlencoded form, built here from the
 * step's fixed field names and the two values, each escaped.  A value out
 * of shape fails with %AXIS_HTTP_ERROR_CONFIG, sending nothing.  The device
 * code and the refresh token are blanked out of every message.  A redirect
 * of any kind fails the request with %AXIS_HTTP_ERROR_REDIRECT.
 *
 * Returns: %TRUE on a 2xx answer within the limits
 */
gboolean
axis_http_post_oauth(
	const AxisHttpConfig  *config,
	AxisHttpOauthStep      step,
	const gchar           *client_id,
	const gchar           *value,
	GBytes               **body,
	AxisHttpResponse      *response,
	GError               **error
);

/**
 * AxisHttpGraphqlType:
 * @AXIS_HTTP_GRAPHQL_STRING: a JSON string: valid UTF-8 without a control
 *   character, at most %AXIS_HTTP_GRAPHQL_MAX_STRING_BYTES bytes
 * @AXIS_HTTP_GRAPHQL_INT: a JSON number: an integer of 1 to 15 digits
 * @AXIS_HTTP_GRAPHQL_INT_LIST: a JSON array of such integers, written
 *   "1,2,3" (no spaces), 1 to %AXIS_HTTP_GRAPHQL_MAX_LIST_ITEMS of them
 */
typedef enum
{
	AXIS_HTTP_GRAPHQL_STRING = 1,
	AXIS_HTTP_GRAPHQL_INT,
	AXIS_HTTP_GRAPHQL_INT_LIST
} AxisHttpGraphqlType;

/**
 * AxisHttpGraphqlVariable:
 * @name: 1 to 32 letters, digits and '_', not starting with a digit
 * @type: what @value is
 * @value: the value as text
 */
typedef struct
{
	const gchar         *name;
	AxisHttpGraphqlType  type;
	const gchar         *value;
} AxisHttpGraphqlVariable;

/**
 * axis_http_graphql_permitted:
 *
 * Whether a request that is not a download client's may be sent as the
 * pinned GraphQL query: exactly %AXIS_HTTP_GRAPHQL_METHOD to
 * %AXIS_HTTP_GRAPHQL_PATH.
 */
gboolean
axis_http_graphql_permitted(
	const gchar *method,
	const gchar *path
);

/**
 * axis_http_graphql_document_ok:
 *
 * Whether @document may be sent: 1 to %AXIS_HTTP_GRAPHQL_MAX_DOCUMENT_BYTES
 * of printable ASCII, spaces and newlines, without a comment ('#'),
 * starting with the word "query" and holding neither "mutation" nor
 * "subscription" anywhere (in any case): a read, never a write.
 */
gboolean
axis_http_graphql_document_ok(const gchar *document);

/**
 * axis_http_post_graphql:
 * @config: the provider's connection, as for axis_http_get(), with the
 *   access token in its @auth_header ("Authorization", "Bearer ...") and as
 *   its @token
 * @document: the query (axis_http_graphql_document_ok()): the caller's own
 *   constant text, never anything an answer or a person gave
 * @variables: (array length=n_variables) (nullable): its variables, each
 *   name once
 * @n_variables: how many, at most 8
 * @body: (out) (transfer full): the body of a 2xx answer
 * @response: (out) (optional): as for axis_http_post_oauth()
 *
 * POSTs {"query":"...","variables":{...}} as application/json, built here.
 * A document or a variable out of shape fails with %AXIS_HTTP_ERROR_CONFIG,
 * sending nothing.  A redirect of any kind fails the request.
 *
 * Returns: %TRUE on a 2xx answer within the limits (whose body may still
 *   hold GraphQL "errors": the caller reads it)
 */
gboolean
axis_http_post_graphql(
	const AxisHttpConfig           *config,
	const gchar                    *document,
	const AxisHttpGraphqlVariable  *variables,
	guint                           n_variables,
	GBytes                        **body,
	AxisHttpResponse               *response,
	GError                        **error
);

/* ── Sessions ───────────────────────────────────────────────────── */

/**
 * AxisHttpPurpose:
 * @AXIS_HTTP_PURPOSE_READ: a media server or a metadata provider: GET only,
 *   no cookies, exactly as axis_http_get()
 * @AXIS_HTTP_PURPOSE_DOWNLOAD_CLIENT: a download client an administrator
 *   configured: GET and POST to its own origin (PUT and DELETE too once
 *   axis_http_session_allow_rest() was called), its session cookies kept in
 *   memory.  Only download/ makes such a session (a test checks that no
 *   other part of the daemon names this purpose).
 *
 * What a connection is for, which decides what it may send.
 */
typedef enum
{
	AXIS_HTTP_PURPOSE_READ = 0,
	AXIS_HTTP_PURPOSE_DOWNLOAD_CLIENT,
	AXIS_HTTP_PURPOSE_PLUGIN	/* what a plugin sends (plugin/axis-plugin-host.c alone): GET, POST and PUT to its own origin */
} AxisHttpPurpose;

typedef struct _AxisHttpSession AxisHttpSession;

/**
 * axis_http_session_new:
 * @config: the connection; copied (its strings too), so it need not
 *   outlive the session; the cancellable is referenced
 * @purpose: what it is for
 *
 * A connection to @config's origin for several requests, used by one
 * thread at a time.  Every request is made as axis_http_get() makes it.
 *
 * Returns: (transfer full): the session; free it with
 *   axis_http_session_free(), which wipes its secrets and cookies
 */
AxisHttpSession *
axis_http_session_new(
	const AxisHttpConfig *config,
	AxisHttpPurpose       purpose
);

void
axis_http_session_free(AxisHttpSession *self);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisHttpSession, axis_http_session_free)

AxisHttpPurpose
axis_http_session_get_purpose(AxisHttpSession *self);

/* Further text blanked out of every message the session writes (a
 * password sent in a body, say); copied, wiped when the session is freed.
 * Text shorter than four bytes is not blanked. */
void
axis_http_session_add_secret(
	AxisHttpSession *self,
	const gchar     *secret
);

/* Lets a download client's session (%AXIS_HTTP_PURPOSE_DOWNLOAD_CLIENT, no
 * other) send PUT and DELETE too, to its own origin and never followed on a
 * redirect, and keeps the first bytes of a 400's body as those of a 403
 * (AxisHttpResponse.refusal): for a client whose API has them (slskd's).  A
 * session that was not given this sends GET and POST alone. */
void
axis_http_session_allow_rest(AxisHttpSession *self);

/* Replaces the session's cancellable (%NULL for none): a session kept
 * between jobs takes each job's. */
void
axis_http_session_set_cancellable(
	AxisHttpSession *self,
	GCancellable    *cancellable
);

/* As axis_http_get_full(), with the session's cookies. */
gboolean
axis_http_session_get(
	AxisHttpSession     *self,
	const gchar         *path,
	const gchar *const  *headers,
	GBytes             **body,
	AxisHttpResponse    *response,
	GError             **error
);

/**
 * axis_http_session_post:
 * @path: an absolute path with an optional query, as for axis_http_get()
 * @content_type: the body's media type ("application/json")
 * @request_body: the body, at most %AXIS_HTTP_MAX_REQUEST_BYTES
 * @headers: (nullable): further request headers, as for axis_http_get()
 * @body: (out) (transfer full): the body of a 2xx answer
 * @response: (out) (optional): as for axis_http_get_full()
 *
 * One POST.  Fails with %AXIS_HTTP_ERROR_CONFIG, sending nothing, unless the
 * session is a download client's (%AXIS_HTTP_PURPOSE_DOWNLOAD_CLIENT) and
 * the body is within its limit; with %AXIS_HTTP_ERROR_REDIRECT when the
 * answer is a redirect of any kind (it is never followed); otherwise as
 * axis_http_get().
 *
 * Returns: %TRUE on a 2xx answer within the limits
 */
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
);

/**
 * axis_http_session_put:
 *
 * One PUT, as axis_http_session_post(), but only for a session of
 * %AXIS_HTTP_PURPOSE_PLUGIN or a download client's that was given
 * axis_http_session_allow_rest(): any other session fails with
 * %AXIS_HTTP_ERROR_CONFIG, sending nothing.  An answer that is a redirect of
 * any kind is never followed.
 *
 * Returns: %TRUE on a 2xx answer within the limits
 */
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
);

/**
 * axis_http_session_delete:
 *
 * One DELETE, with no body, as axis_http_session_post(), but only for a
 * download client's session that was given axis_http_session_allow_rest():
 * any other session fails with %AXIS_HTTP_ERROR_CONFIG, sending nothing.  An
 * answer that is a redirect of any kind is never followed.
 *
 * Returns: %TRUE on a 2xx answer within the limits
 */
gboolean
axis_http_session_delete(
	AxisHttpSession     *self,
	const gchar         *path,
	const gchar *const  *headers,
	GBytes             **body,
	AxisHttpResponse    *response,
	GError             **error
);

/* How many cookies the session holds (never what they are). */
guint
axis_http_session_n_cookies(AxisHttpSession *self);

/* Wipes and forgets the session's cookies (a login to be made again). */
void
axis_http_session_forget_cookies(AxisHttpSession *self);

G_END_DECLS

#endif /* AXIS_HTTP_H */
