/*
 * axis-test-navidrome.h - test support: a stand-in for Navidrome, a Subsonic
 * server with the OpenSubsonic extensions, on loopback
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * It answers ping, getMusicFolders, getOpenSubsonicExtensions and startScan
 * in the shape of Subsonic API 1.16.1, checks the credential as Subsonic does
 * (an API key, or a user name with the token that is the MD5 of the password
 * and the salt), takes a POST with a form body only when it is made to offer
 * formPost, and records what it was asked to scan and what each request
 * looked like.  Everything it holds is made up.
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
	gboolean      api_key;		/* the extension apiKeyAuthentication is listed */
	gboolean      refuse;		/* every call with a credential answers error 40 */
	gboolean      not_admin;	/* a scan answers error 50 */
	gchar        *key;		/* the API key it takes (or NULL) */
	gchar        *user;
	gchar        *password;
	GMutex        lock;
	GPtrArray    *scans;		/* (lock) the targets asked, as decoded */
	GPtrArray    *salts;		/* (lock) the salts seen */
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

/* How many scans were asked, and the latest target. */
guint
axis_test_navidrome_n_scans(AxisTestNavidrome *self);

gchar *
axis_test_navidrome_scan(
	AxisTestNavidrome *self,
	guint              index
);

/* Every request line (method and address with its query), one per line. */
gchar *
axis_test_navidrome_request_lines(AxisTestNavidrome *self);

G_END_DECLS

#endif /* AXIS_TEST_NAVIDROME_H */
