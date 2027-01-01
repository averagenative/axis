/*
 * axis-test-slskd.h - test support: a stand-in for slskd's API v0, on loopback
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * THE STAND-IN IS HAND-WRITTEN from slskd's source at 0.26.2 (commit e472ecd):
 * it answers as that source says slskd does, not as a recording does, and it
 * has no network behind it.  What a real slskd answers is checked by
 * `make check-slskd` (tests/slskd/).
 *
 * It serves, under an optional path prefix, the calls that Axis makes
 * (add-music-module, design.md section 15, "slskd's API, as read") and no
 * other, from a state that the test sets.  The rules of slskd's that matter:
 *
 *   - every call but session/enabled needs the key in X-API-Key (401)
 *   - a search is refused while slskd is not logged in (409), and its record
 *     is left behind, errored; an id twice is refused (400)
 *   - a batch's id twice is refused (409); a file that is fetched already from
 *     the same user fails "Skipped: Already in progress"; a new request of a
 *     file marks the earlier records of it removed
 *   - DELETE of a transfer answers 204 whatever it does: it cancels one that
 *     has not ended, which ends on a later read of its batch, and removes only
 *     one that has; a removed one stays in its batch's answer
 *   - a transfer that succeeds has its file put into the downloads folder,
 *     under the batch's destination
 *   - a restart ends every unfinished transfer "Application shut down" and
 *     every search; at the next login, those not removed are asked for again,
 *     with no batch
 *
 * The fields below are the test's to set between two calls of Axis's; what a
 * test sets while a call waits goes through axis_test_slskd_lock().
 */

#ifndef AXIS_TEST_SLSKD_H
#define AXIS_TEST_SLSKD_H

#include <glib.h>

#include "axis-test-plex.h"

G_BEGIN_DECLS

/* In the state's answer, for a test to look for where they must not be. */
#define AXIS_TEST_SLSKD_ACCOUNT  "sentinel-account"
#define AXIS_TEST_SLSKD_VPN      "203.0.113.77"

typedef struct
{
	gchar    *id;
	gchar    *batch;	/* NULL: of no batch: a person's, or slskd's own */
	gchar    *user;
	gchar    *name;	/* the peer's */
	gint64    size;
	gint64    done;
	gchar    *state;	/* the flags */
	gchar    *exception;	/* nullable */
	gboolean  removed;
	guint     cancelling;	/* reads of its batch until it has ended; 0: not asked to */
	gint64    ended_s;	/* real time; 0 */
	gboolean  again;	/* unfinished at the restart: asked for again at the login */
} AxisTestSlskdTransfer;

typedef struct
{
	gchar *id;
	gchar *user;
	gchar *search;
	gchar *destination;
} AxisTestSlskdBatch;

typedef struct
{
	gchar    *id;
	gchar    *text;
	gchar    *state;
	gboolean  complete;
	gint      polls;	/* reads until it completes; -1: never by itself */
	gchar    *answers;	/* a JSON list */
	guint     responses;
	gboolean  cancelled;	/* a PUT came */
} AxisTestSlskdSearch;

/**
 * AxisTestSlskdBatchPlan:
 * @status: the answer's; 0: none (the head never comes)
 * @make: how many of the files become transfers; -1: all, -2: no batch at all
 * @message: (nullable): the words of each failure, or of the answer
 *
 * How the next POST of a batch goes.
 */
typedef struct
{
	guint        status;
	gint         make;
	const gchar *message;
} AxisTestSlskdBatchPlan;

typedef struct
{
	AxisTestPlex *server;
	GMutex        lock;
	gchar        *base;
	gchar        *prefix;
	gchar        *key;

	/* ── slskd */
	gchar        *version;	/* as JSON or plain text */
	gboolean      auth_off;
	gboolean      relay_agent;	/* 403 to everything but the state and the version */
	gboolean      down;	/* no answer */
	guint         fail_state;	/* this status for the state; 0: none */
	gchar        *downloads;	/* its downloads folder on the disk of this test */

	/* ── Its login */
	gboolean      logged_in;
	gboolean      connecting;
	gboolean      watchdog;
	gboolean      watchdog_trying;
	gboolean      watchdog_vpn;
	gchar        *next_attempt;	/* nullable */
	gint          shared_folders;
	gint          shared_files;

	/* ── Searches */
	GPtrArray    *searches;	/* AxisTestSlskdSearch */
	guint         search_busy;	/* so many are answered 429 */
	guint         search_status;	/* this status for every one; 0: none */
	gboolean      search_logs_out;	/* and with it the login is lost */
	guint         delete_status;	/* this status for the deletion of one; 0: none */
	gint          search_polls;	/* of a new one */
	gboolean      search_stuck;	/* a cancel does not end it either */
	gchar        *search_answers;	/* of a new one: a JSON list */
	guint         search_responses;

	/* ── Transfers */
	GPtrArray    *batches;	/* AxisTestSlskdBatch */
	GPtrArray    *transfers;	/* AxisTestSlskdTransfer */
	GArray       *plans;	/* AxisTestSlskdBatchPlan, the next first; none: 201, all */
	guint         logout_after;	/* batches until the login is lost; 0: it is not */
	guint         cancel_reads;	/* until a cancelled transfer has ended */
	guint         batch_status;	/* this status for the reading of a batch; 0: none */
	gchar        *folder_answer;	/* of a peer's folder: JSON; NULL: 404 */
	guint         folder_status;	/* instead; G_MAXUINT: none comes */

	/* ── What it was asked */
	GPtrArray    *calls;	/* "GET /api/v0/searches/{id}", in order */
	GPtrArray    *bodies;	/* of each, "" for none */
	guint         without_key;	/* calls that needed the key and had none or another */
	guint         unknown;	/* calls that are not in the design's table */
} AxisTestSlskd;

AxisTestSlskd *
axis_test_slskd_new(
	const gchar *key,
	const gchar *downloads
);

void
axis_test_slskd_free(AxisTestSlskd *self);

void
axis_test_slskd_lock(AxisTestSlskd *self);

void
axis_test_slskd_unlock(AxisTestSlskd *self);

/* Replaces a text field of @self. */
void
axis_test_slskd_set(
	gchar       **field,
	const gchar  *text
);

void
axis_test_slskd_plan(
	AxisTestSlskd *self,
	guint          status,
	gint           make,
	const gchar   *message
);

/* How many calls so far were @call ("POST /api/v0/searches"), or began with it
 * when it ends with '*'. */
guint
axis_test_slskd_count(
	AxisTestSlskd *self,
	const gchar   *call
);

/* The body of the latest @call; "" when there was none. */
const gchar *
axis_test_slskd_last_body(
	AxisTestSlskd *self,
	const gchar   *call
);

void
axis_test_slskd_forget_calls(AxisTestSlskd *self);

AxisTestSlskdTransfer *
axis_test_slskd_transfer(
	AxisTestSlskd *self,
	guint          index
);

/* A transfer of no batch: a person's own. */
AxisTestSlskdTransfer *
axis_test_slskd_add_persons(
	AxisTestSlskd *self,
	const gchar   *user,
	const gchar   *name,
	const gchar   *state
);

/* @transfer now has the flags @state and, when it ended, @exception. */
void
axis_test_slskd_move(
	AxisTestSlskd         *self,
	AxisTestSlskdTransfer *transfer,
	const gchar           *state,
	const gchar           *exception
);

/* Every byte of @transfer came; with @placed its file is in its folder. */
void
axis_test_slskd_succeed(
	AxisTestSlskd         *self,
	AxisTestSlskdTransfer *transfer,
	gboolean               placed
);

/* Every transfer of a batch that has not ended succeeds. */
void
axis_test_slskd_succeed_all(
	AxisTestSlskd *self,
	gboolean       placed
);

/* slskd stops and starts, and is not logged in. */
void
axis_test_slskd_restart(AxisTestSlskd *self);

/* slskd logs in, and asks again for what its restart ended. */
void
axis_test_slskd_login(AxisTestSlskd *self);

G_END_DECLS

#endif /* AXIS_TEST_SLSKD_H */
