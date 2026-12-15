/*
 * axis-meta-oauth-parse.h - reading a sign-in's answers: the device
 * authorization grant's, the token endpoint's, an OAuth error, and the
 * RateLimit headers
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-books-module.)  A provider that a person signs Axis in to (Hardcover)
 * answers as RFC 8628 (the device authorization request), RFC 6749 (the
 * token endpoint, its errors) and the IETF draft "RateLimit header fields
 * for HTTP" say.  What Axis takes as given beyond them is in
 * meta/axis-meta-hardcover-assumed.h.
 *
 * Every answer is untrusted input: a value out of shape is no value, an
 * answer without what is needed is refused whole.  The tokens and the device
 * code read here are secrets: each structure that holds one is wiped by its
 * clear function.  GLib only, no I/O: the fuzz target
 * tests/fuzz/fuzz-meta-hardcover.c reads every function here.
 */

#ifndef AXIS_META_OAUTH_PARSE_H
#define AXIS_META_OAUTH_PARSE_H

#include <glib.h>

G_BEGIN_DECLS

/* The longest device code, token or address read; a longer one is refused. */
#define AXIS_META_OAUTH_MAX_SECRET_BYTES 2048
#define AXIS_META_OAUTH_MAX_LINK_BYTES   512

/* A user code is shown and typed: at most this long. */
#define AXIS_META_OAUTH_MAX_USER_CODE    32

/**
 * AxisMetaOauthDevice:
 * @device_code: SECRET: what the polls send
 * @user_code: what a person types at the provider ("ABCD-1234"): 1 to
 *   %AXIS_META_OAUTH_MAX_USER_CODE upper-case letters, digits and '-'
 * @verification_uri: where it is typed, as the answer says (an https
 *   address; the caller checks its host)
 * @verification_uri_complete: (nullable): the same with the code in it
 * @expires_in: seconds the code lives, 1 to 86400
 * @interval: seconds between polls, 1 to 300 (5 when the answer says none)
 */
typedef struct
{
	gchar *device_code;
	gchar *user_code;
	gchar *verification_uri;
	gchar *verification_uri_complete;
	gint   expires_in;
	gint   interval;
} AxisMetaOauthDevice;

void
axis_meta_oauth_device_clear(AxisMetaOauthDevice *device);

/* The answer to the device authorization request; %FALSE (and *@device
 * cleared) when it lacks or mangles anything above. */
gboolean
axis_meta_oauth_parse_device(
	const gchar         *text,
	gsize                length,
	AxisMetaOauthDevice *device
);

/**
 * AxisMetaOauthTokens:
 * @access_token: SECRET
 * @refresh_token: SECRET
 * @expires_in: the access token's life in seconds, 60 to 31536000 (a day
 *   when the answer says none)
 */
typedef struct
{
	gchar *access_token;
	gchar *refresh_token;
	gint   expires_in;
} AxisMetaOauthTokens;

void
axis_meta_oauth_tokens_clear(AxisMetaOauthTokens *tokens);

/* The token endpoint's answer to a poll that was approved, or to a refresh:
 * both tokens (printable ASCII without a space, 8 to
 * %AXIS_META_OAUTH_MAX_SECRET_BYTES bytes) and, when it says, the type
 * "Bearer"; %FALSE (and *@tokens cleared) otherwise. */
gboolean
axis_meta_oauth_parse_tokens(
	const gchar         *text,
	gsize                length,
	AxisMetaOauthTokens *tokens
);

/**
 * AxisMetaOauthError:
 *
 * The OAuth errors Axis acts on (RFC 6749 5.2, RFC 8628 3.5); anything else
 * an error answer says is %AXIS_META_OAUTH_ERROR_OTHER.
 */
typedef enum
{
	AXIS_META_OAUTH_ERROR_NONE = 0,
	AXIS_META_OAUTH_ERROR_PENDING,		/* authorization_pending */
	AXIS_META_OAUTH_ERROR_SLOW_DOWN,	/* slow_down */
	AXIS_META_OAUTH_ERROR_DENIED,		/* access_denied */
	AXIS_META_OAUTH_ERROR_EXPIRED,		/* expired_token */
	AXIS_META_OAUTH_ERROR_INVALID_GRANT,	/* invalid_grant */
	AXIS_META_OAUTH_ERROR_INVALID_TOKEN,	/* invalid_token */
	AXIS_META_OAUTH_ERROR_INVALID_CLIENT,	/* invalid_client, unauthorized_client */
	AXIS_META_OAUTH_ERROR_SCOPE,		/* insufficient_scope, invalid_scope */
	AXIS_META_OAUTH_ERROR_CAPACITY,		/* request_exceeds_capacity (Hardcover's) */
	AXIS_META_OAUTH_ERROR_OTHER
} AxisMetaOauthError;

/* What the start of an error answer (AxisHttpResponse.refusal) says: its
 * "error" member, or the first string of its "errors" array; a body that is
 * cut off is read up to where it was cut.  %AXIS_META_OAUTH_ERROR_NONE for
 * %NULL or a body that names none. */
AxisMetaOauthError
axis_meta_oauth_error_of(const gchar *refusal);

/**
 * AxisMetaRatelimit:
 * @day_limit: the day's budget ("q" of the policy whose window is a day),
 *   or -1 when not said
 * @day_remaining: what is left of it ("r"), or -1
 * @day_reset_s: seconds until it renews ("t"), or -1
 * @minute_limit: the plan's requests in its window ("q" of the other
 *   policy), or -1
 * @minute_window_s: that window ("w"), or -1
 * @burst: the plan's burst, or -1
 * @minute_remaining: what is left of the window ("r"), or -1
 * @minute_reset_s: seconds until it renews ("t"), or -1
 *
 * What the RateLimit-Policy and RateLimit headers say: each a list of
 * items `"name";key=value;...`, the policy with q (the quota), w (the
 * window in seconds) and burst, the RateLimit with r (remaining) and t
 * (seconds to reset) for the policy of the same name.  The day's policy is
 * the one whose window is 86400 seconds, or the one named "daily".
 */
typedef struct
{
	gint64 day_limit;
	gint64 day_remaining;
	gint64 day_reset_s;
	gint64 minute_limit;
	gint64 minute_window_s;
	gint64 burst;
	gint64 minute_remaining;
	gint64 minute_reset_s;
} AxisMetaRatelimit;

/* Reads both headers (either may be %NULL); every field of @limits it
 * cannot read is -1.  Returns whether anything was read. */
gboolean
axis_meta_ratelimit_parse(
	const gchar       *policy,
	const gchar       *ratelimit,
	AxisMetaRatelimit *limits
);

G_END_DECLS

#endif /* AXIS_META_OAUTH_PARSE_H */
