/*
 * axis-test-navidrome.h - test support: a stand-in for Navidrome, a Subsonic
 * server with the OpenSubsonic extensions, on loopback
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * It answers getOpenSubsonicExtensions, ping, getUser, tokenInfo,
 * getMusicFolders, getScanStatus and startScan in the shape of Subsonic API
 * 1.16.1 as Navidrome 0.66.0 was measured to (design.md, section 10): it
 * checks the credential as Subsonic does (an API key, taken only while it
 * offers apiKeyAuthentication, or a user name with the token that is the MD5
 * of the password and the salt), takes a POST with a form body only when it
 * is made to offer formPost, reads a form as a browser writes one ("+" is a
 * space, a field may come more than once), and keeps startScan for an
 * administrator.  Like Navidrome, a startScan that arrives while a scan runs
 * is answered "ok" and dropped: its folders are not scanned.  It records what
 * it scanned, what it dropped, and what each request looked like.
 * Everything it holds is made up.
 */

#ifndef AXIS_TEST_NAVIDROME_H
#define AXIS_TEST_NAVIDROME_H

#include <glib.h>

#include "axis-test-plex.h"

G_BEGIN_DECLS

/* Credentials no page, log line, row or message may ever show. */
#define AXIS_TEST_NAVIDROME_KEY      "nd-key-3c91e7a05b2d48f6a1"
#define AXIS_TEST_NAVIDROME_USER     "axis-sample"
#define AXIS_TEST_NAVIDROME_PASSWORD "nd-pass-8e24b7d9c0a15f36e2"

typedef struct
{
	AxisTestPlex *server;
	/* What it offers and accepts (set before the first request, or while
	 * nothing is asked). */
	gboolean      form_post;	/* the extension formPost is listed, and a POST is taken */
	gboolean      api_key;		/* the extension apiKeyAuthentication is listed, and a key is taken */
	gboolean      refuse;		/* every call with a credential answers error 40 */
	gboolean      not_admin;	/* the user is no administrator: getUser says so, a scan answers error 50 */
	gchar        *server_type;	/* "navidrome" */
	gchar        *server_version;	/* "0.66.0 (test)" */
	gchar        *folders_body;	/* (nullable) getMusicFolders answers this body instead */
	gchar        *refuse_target;	/* (nullable) a scan naming a target with this in it answers error 0 */
	gchar        *fail_target;	/* (nullable) ... answers HTTP 500 */
	guint         scan_ms;		/* how long a scan runs (0: it is over at once) */
	guint         answer_ms;	/* every answer comes this late */
	gchar        *key;		/* the API key it takes (or NULL) */
	gchar        *user;
	gchar        *password;
	GMutex        lock;
	gint64        scanning_until;	/* (lock) monotonic */
	GPtrArray    *scans;		/* (lock) the targets scanned, as decoded, one by one */
	GPtrArray    *dropped;		/* (lock) the targets of scans dropped because one ran */
	GPtrArray    *salts;		/* (lock) the salts seen */
	guint         scan_requests;	/* (lock) startScan requests taken (not dropped) */
	guint         status_requests;	/* (lock) getScanStatus requests */
	guint         pings;		/* (lock) */
	guint         credential_in_address;	/* (lock) requests that carried a credential in the address */
} AxisTestNavidrome;

/* Starts it (key and user name both accepted; formPost and keys offered). */
AxisTestNavidrome *
axis_test_navidrome_new(void);

void
axis_test_navidrome_free(AxisTestNavidrome *self);

/* "http://127.0.0.1:PORT" */
gchar *
axis_test_navidrome_base(AxisTestNavidrome *self);

/* How many folders were scanned, and the @index-th one's target. */
guint
axis_test_navidrome_n_scans(AxisTestNavidrome *self);

gchar *
axis_test_navidrome_scan(
	AxisTestNavidrome *self,
	guint              index
);

/* How many targets were dropped because a scan ran. */
guint
axis_test_navidrome_n_dropped(AxisTestNavidrome *self);

/* A scan that Axis did not ask for runs from now for @ms. */
void
axis_test_navidrome_scan_for(
	AxisTestNavidrome *self,
	guint              ms
);

/* Every request line (method and address with its query), one per line. */
gchar *
axis_test_navidrome_request_lines(AxisTestNavidrome *self);

G_END_DECLS

#endif /* AXIS_TEST_NAVIDROME_H */
