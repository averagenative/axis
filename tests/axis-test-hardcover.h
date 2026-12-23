/*
 * axis-test-hardcover.h - a stand-in Hardcover for the tests: its sign-in
 * by the device authorization grant, its rotating refresh tokens, and its
 * GraphQL API, on loopback
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * It answers as src/meta/axis-meta-hardcover-assumed.h assumes Hardcover
 * does, from the made-up answers of tests/fixtures/hardcover (written by
 * tests/tools/make-hardcover-fixtures.py): the work "The Saltmere Ledger"
 * (9100001, ISBNs 9780000000019 and 9780000000026, the stand-in Open
 * Library's OL9000001W too), "The Copperfen Gate" (9100003, book 3 of
 * "Saltmere Cycle", ISBNs 9780000000033 and 9780000000040), an omnibus
 * (9100004) and a merged duplicate (9100099).  Any search answers those,
 * but a search with "nothing" in it (no book) and one with "gus" in it: the
 * two pages of the works of the made-up "Gus Mockname" and three books with
 * his name's words in their titles.  The search of the authors' names alone
 * finds his works, most read first, and nothing for any other words.  A GET
 * of a cover's path (/editions/...) is answered with a small PNG.
 *
 * Its tokens are made up here, a new pair at every sign-in and renewal
 * ("hc_at_made_up_N", "hc_rt_made_up_N"), and it keeps every one it gave,
 * for a test to look for them where they must not be.  A refresh token sent
 * a second time revokes the whole chain, as Hardcover's does.
 */

#ifndef AXIS_TEST_HARDCOVER_H
#define AXIS_TEST_HARDCOVER_H

#include <glib.h>

#include "axis-test-plex.h"
#include "meta/axis-meta.h"
#include "meta/axis-meta-provider.h"

G_BEGIN_DECLS

#define AXIS_TEST_HARDCOVER_LEDGER        "9100001"
#define AXIS_TEST_HARDCOVER_GATE          "9100003"
#define AXIS_TEST_HARDCOVER_GATE_ISBN     "9780000000033"
#define AXIS_TEST_HARDCOVER_GATE_COVER    "/editions/6100003/made-up-copperfen-cover.jpg"
#define AXIS_TEST_HARDCOVER_USER_CODE     "WXYZ-2345"
#define AXIS_TEST_HARDCOVER_DEVICE_CODE   "made-up-device-code-0001"

/* How the stand-in answers a renewal of the sign-in, or a query. */
typedef enum
{
	AXIS_TEST_HARDCOVER_OK,
	AXIS_TEST_HARDCOVER_REFUSE,	/* 400 invalid_grant (a renewal), 401 (a query) */
	AXIS_TEST_HARDCOVER_DROP,	/* never answers (after taking the request in) */
	AXIS_TEST_HARDCOVER_BUSY,	/* 429 with Retry-After: 1 */
	AXIS_TEST_HARDCOVER_BROKEN,	/* 500, after rotating the token (a renewal) */
	AXIS_TEST_HARDCOVER_OTHER_SHAPE,	/* a work of another shape (a query) */
	AXIS_TEST_HARDCOVER_CAPACITY,	/* 403 request_exceeds_capacity (a query) */
	AXIS_TEST_HARDCOVER_BOOK_OTHER_SHAPE,	/* a search's books with one of another shape (a query) */
	AXIS_TEST_HARDCOVER_QUESTION_OLD,	/* 200 with a "validation-failed" error, to any query */
	AXIS_TEST_HARDCOVER_GRAPHQL_BUSY	/* 200 with a "postgres-error" error, to any query */
} AxisTestHardcoverMode;

typedef struct _AxisTestHardcover AxisTestHardcover;

struct _AxisTestHardcover
{
	AxisTestPlex         *api;
	gchar                *origin;
	AxisMetaProviderInfo  info;	/* Hardcover's, pointed at the stand-in, at 50 a second */
	/* All below under @lock. */
	GMutex                lock;
	gboolean              approved;	/* a person approved the code */
	gboolean              denied;	/* a person declined it */
	gboolean              slow_down;	/* the next poll is answered slow_down */
	gboolean              elsewhere;	/* the device answer's addresses are on another host */
	gboolean              ratelimit;	/* RateLimit headers on every answer */
	gboolean              later;	/* the series' and the author's later lists (a fourth book) */
	gchar                *series_body;	/* (nullable) the answer for the series 7100001 instead */
	gchar                *author_body;	/* (nullable) the answer for the first page of 8100001 instead */
	gchar                *work_body;	/* (nullable) the answer for the work 9100003 instead */
	gchar                *books_body;	/* (nullable) the answer for the books of any search instead */
	GHashTable           *searches;	/* (nullable) the plain search's words -> the books it finds; any other
					 * words then find none */
	gchar                *searched;	/* the words of the last plain search */
	GString              *asked;	/* the words of every plain search, "; " between them */
	gboolean              signin_in_errors;	/* a token it does not take is answered as Hasura does: a 200
					 * with an "invalid-jwt" error, not a 401 */
	guint                 author_pages;	/* the author 8100002 ("Bea Sample"): this many full pages of
					 * 100 made-up works each, then an empty one */
	gboolean              author_repeat;	/* each of those pages lists the same 100 works */
	gint64                day_remaining;	/* for the headers */
	AxisTestHardcoverMode renew_mode;
	AxisTestHardcoverMode query_mode;
	gchar                *access;	/* the good access token, or NULL */
	gchar                *refresh;	/* the good refresh token, or NULL */
	gboolean              device_used;
	gboolean              chain_revoked;	/* a spent refresh token came back */
	GPtrArray            *spent;	/* refresh tokens used */
	GPtrArray            *given;	/* every token and device code given */
	guint                 serial;
	guint                 polls;
	guint                 renewals;
	guint                 revokes;
	guint                 queries;
	guint                 refused_queries;	/* answered 401 */
	guint                 images;	/* GETs of a cover */
	guint                 images_with_auth;	/* of them, with an Authorization header */
};

AxisTestHardcover *
axis_test_hardcover_new(void);

/* The text of the stand-in's answer file @name, with each @from in it
 * replaced by @to (pairs, %NULL-terminated), for series_body and
 * author_body. */
gchar *
axis_test_hardcover_fixture_text(
	const gchar *name,
	...
) G_GNUC_NULL_TERMINATED;

/* Sets series_body (or author_body: @author) under the lock; %NULL
 * answers the files again. */
void
axis_test_hardcover_set_body(
	AxisTestHardcover *self,
	gboolean           author,
	const gchar       *body
);

/* Sets work_body (or books_body: @books) under the lock; %NULL answers the
 * files again. */
void
axis_test_hardcover_set_answer(
	AxisTestHardcover *self,
	gboolean           books,
	const gchar       *body
);

/* From the first call on, a search finds only what these calls say: the
 * books @body (an answer's text) for exactly the words @words. */
void
axis_test_hardcover_set_search(
	AxisTestHardcover *self,
	const gchar       *words,
	const gchar       *body
);

/* The words of every search since the last call, "; " between them. */
gchar *
axis_test_hardcover_take_asked(AxisTestHardcover *self);

/* Sets signin_in_errors under the lock. */
void
axis_test_hardcover_set_signin_in_errors(
	AxisTestHardcover *self,
	gboolean           in_errors
);

void
axis_test_hardcover_free(AxisTestHardcover *self);

/* The person approves (or declines) the code at "hardcover.app/link". */
void
axis_test_hardcover_approve(AxisTestHardcover *self);

void
axis_test_hardcover_deny(AxisTestHardcover *self);

/* The access token given last is no longer good (its week is over): the
 * next query is answered 401. */
void
axis_test_hardcover_expire_access(AxisTestHardcover *self);

void
axis_test_hardcover_set_modes(
	AxisTestHardcover     *self,
	AxisTestHardcoverMode  renew,
	AxisTestHardcoverMode  query
);

/* A counter, read under the lock. */
guint
axis_test_hardcover_count(
	AxisTestHardcover *self,
	const guint       *counter
);

/* Every token and device code the stand-in gave, copied. */
GPtrArray *
axis_test_hardcover_secrets(AxisTestHardcover *self);

/* The refresh token that is good now, copied, or NULL. */
gchar *
axis_test_hardcover_refresh(AxisTestHardcover *self);

/* Signs @meta in to the stand-in as a person would: starts the sign-in,
 * approves the code, and waits until @meta says it is signed in.  The
 * sign-in's tuning (signin_poll_ms) must be short. */
void
axis_test_hardcover_sign_in(
	AxisTestHardcover *self,
	AxisMeta          *meta
);

/* Waits (up to @ms) until @meta's sign-in to the stand-in is in @state. */
gboolean
axis_test_hardcover_wait_state(
	AxisMeta            *meta,
	AxisMetaSigninState  state,
	guint                ms
);

G_END_DECLS

#endif /* AXIS_TEST_HARDCOVER_H */
