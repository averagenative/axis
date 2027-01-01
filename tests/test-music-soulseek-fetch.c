/*
 * test-music-soulseek-fetch.c - Soulseek's folders as releases, and the fetch of
 * one for a grab
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 8, tasks 10.12 to 10.14.)  Which folder of an answer
 * an album's search takes and which it does not; the grab's turn, its listing,
 * its batches and its limits; whose fault a failure is and what follows; and the
 * hand-off to the import.  Against the stand-in slskd of tests/axis-test-slskd.c
 * on loopback: nothing here can reach the Soulseek network.  The source's own
 * tests (switches, pace, stops) are tests/test-music-soulseek.c, and those of
 * the folders' rules tests/test-music-soulseek-folder.c.
 */

#include <glib.h>
#include <glib/gstdio.h>
#include <string.h>
#include <unistd.h>

#include "axis-test-soulseek.h"
#include "modules/books/axis-books.h"
#include "modules/movies/axis-movies-private.h"
#include "modules/music/axis-music-private.h"
#include "modules/music/axis-music-soulseek-folder.h"
#include "modules/music/axis-music-soulseek-private.h"
#include "modules/tv/axis-tv-private.h"

#define BATCH   "POST /api/v0/transfers/downloads/batches"
#define LISTING "POST /api/v0/users/{user}/directory"
#define DAY     86400

/* ── Helpers ────────────────────────────────────────────────────── */

/* Soulseek ready, its downloads folder mapped. */
static void
ready_to_fetch(
	Fixture  *fx,
	gboolean  schedule
){
	g_autoptr(GError) error = NULL;

	ready(fx, schedule);
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	g_assert_no_error(error);
	g_assert_true(axis_downloads_add_path_map(fx->downloads, fx->client_id, "/app/downloads", fx->volume_id, "slskd",
		&error));
	g_assert_no_error(error);
}

static guint
batches(Fixture *fx)
{
	return axis_test_slskd_count(fx->slskd, BATCH);
}

static guint
listings(Fixture *fx)
{
	return axis_test_slskd_count(fx->slskd, LISTING);
}

/* The latest fetch: "state waits". */
static void
assert_fetch(
	Fixture     *fx,
	const gchar *expected
){
	g_autofree gchar *now = q(fx, "SELECT coalesce((SELECT state || coalesce(' ' || waits, '') FROM music_soulseek_fetch"
		" ORDER BY id DESC LIMIT 1), 'none')");
	g_autofree gchar *why = q(fx, "SELECT coalesce((SELECT problem FROM music_soulseek_fetch ORDER BY id DESC LIMIT 1), '')");

	g_test_message("%s: %s", now, why);
	g_assert_cmpstr(now, ==, expected);
}

/* The latest grab: "open" or its close_reason. */
static void
assert_grab(
	Fixture     *fx,
	const gchar *expected
){
	g_autofree gchar *now = q(fx, "SELECT coalesce((SELECT coalesce(close_reason, 'open') FROM music_grab ORDER BY id DESC"
		" LIMIT 1), 'none')");

	g_assert_cmpstr(now, ==, expected);
}

/* The latest strike: "fault", "" for none. */
static void
assert_strike(
	Fixture     *fx,
	const gchar *expected
){
	g_autofree gchar *now = q(fx, "SELECT coalesce((SELECT fault FROM music_soulseek_strike ORDER BY id DESC LIMIT 1), '')");

	g_assert_cmpstr(now, ==, expected);
}

/* What the latest fetch ended with. */
static gchar *
problem_of(Fixture *fx)
{
	gchar *text = q(fx, "SELECT coalesce((SELECT problem FROM music_soulseek_fetch ORDER BY id DESC LIMIT 1), '')");

	g_test_message("%s", text);
	return text;
}

static void
assert_problem(
	Fixture     *fx,
	const gchar *part
){
	g_autofree gchar *text = problem_of(fx);

	g_assert_nonnull(strstr(text, part));
}

/* The album's blocklist: "never" or "in N days" for its latest entry, "" for
 * none. */
static void
assert_blocked(
	Fixture     *fx,
	const gchar *expected
){
	g_autofree gchar *now = q(fx, "SELECT coalesce((SELECT CASE WHEN expires_at IS NULL THEN 'never' ELSE 'in ' ||"
		" round(extract(epoch FROM expires_at - now()) / 86400) || ' days' END FROM music_blocklist ORDER BY id DESC LIMIT"
		" 1), '')");

	g_assert_cmpstr(now, ==, expected);
}

/* How many hours the peer @user rests from the source's now; -1: it does not. */
static gint64
rests(
	Fixture     *fx,
	const gchar *user
){
	g_autofree gchar *hours = q(fx, "SELECT coalesce((SELECT round(extract(epoch FROM rests_until - now() - interval '%"
		G_GINT64_FORMAT " seconds') / 3600) FROM music_soulseek_peer WHERE username = '%s' AND rests_until > now() +"
		" interval '%" G_GINT64_FORMAT " seconds'), -1)", fx->ahead, user, fx->ahead);

	return g_ascii_strtoll(hours, NULL, 10);
}

/* slskd's downloads read, and what came of them followed. */
static void
follow(Fixture *fx)
{
	AxisDownloadPollReport poll;
	AxisAcquireFollowReport report;
	g_autoptr(GError) error = NULL;

	memset(&poll, 0, sizeof(poll));
	memset(&report, 0, sizeof(report));
	g_assert_true(axis_downloads_poll_client(fx->downloads, fx->client_id, NULL, &poll, &error));
	g_assert_no_error(error);
	g_assert_true(axis_music_run_follow(fx->music, &report, &error));
	g_assert_no_error(error);
}

/* The album's folder is grabbed by a search that finds the kept answer: whose. */
static void
take(
	Fixture     *fx,
	gint64       id,
	const gchar *user
){
	g_autofree gchar *name = NULL;

	assert_search(fx, id, "arrived", "grabbed");
	forget_jobs(fx);
	name = grabbed(fx);
	g_assert_true(g_str_has_prefix(name, user));
	assert_fetch(fx, "queued");
}

/* A turn in which the queued fetch goes out. */
static void
go(Fixture *fx)
{
	step(fx, MINUTE);
	(void)turn(fx);
}

/* Every transfer of Axis's now has @state and @words. */
static void
all_move(
	Fixture     *fx,
	const gchar *state,
	const gchar *words
){
	guint i;

	for (i = 0; i < fx->slskd->transfers->len; i++) {
		AxisTestSlskdTransfer *t = axis_test_slskd_transfer(fx->slskd, i);

		if (t->batch != NULL && !t->removed && !g_str_has_prefix(t->state, "Completed"))
			axis_test_slskd_move(fx->slskd, t, state, words);
	}
}

/* ── The releases ───────────────────────────────────────────────── */

/* Nothing that is not preferred is taken while the answer is on its way, and the
 * folder of a preferred format is once it came. */
static void
test_waits_for_answer(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };
	gint64 id = copperfen(fx);

	(void)data;
	usenet(fx, "MP3 320");
	ready_to_fetch(fx, TRUE);
	offers(fx, &one, 1);
	assert_search(fx, id, "scheduled", "waiting");
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_grab"), ==, 0);
	(void)turn(fx);
	g_assert_cmpint(queued(fx, id, "arrived"), ==, 1);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_event WHERE kind = 'soulseek' AND text LIKE '%1 person"
		" answered%1 of their folders holds the album%'"), ==, 1);
	forget_jobs(fx);
	take(fx, id, "peer one:");
	/* Claimed, and nothing sent by the search itself. */
	g_assert_cmpuint(batches(fx), ==, 0);
	assert_grab(fx, "open");
}

/* The answer stands for the album's next searches, which ask no one. */
static void
test_kept_answer(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one", .ext = "mp3", .kbps = 325 };
	g_autofree gchar *list = NULL;
	gint64 id = copperfen(fx);

	(void)data;
	ready_to_fetch(fx, TRUE);
	axis_test_db_exec(fx->t->db, "UPDATE music_profile SET wait_days = 7 WHERE name = 'Lossless'");
	offers(fx, &one, 1);
	g_assert_cmpint(answered(fx, id, "scheduled"), ==, 1);
	assert_search(fx, id, "arrived", "waiting");
	list = releases(fx);
	g_assert_true(g_str_has_prefix(list, "peer one:Music\\Copperfen Nights no "));
	step(fx, 2 * DAY);
	assert_search(fx, id, "scheduled", "waiting");
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, 1);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_search"), ==, 1);
	/* Once the wait is over it is taken from the same answer. */
	axis_test_db_exec(fx->t->db, "UPDATE music_profile SET wait_days = 0 WHERE name = 'Lossless'");
	take(fx, id, "peer one:");
	g_assert_cmpuint(posts(fx), ==, 1);
}

/* A kept folder that is not preferred waits while a person's search asks anew. */
static void
test_kept_folder_waits(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one", .ext = "mp3", .kbps = 325 };
	gint64 id = copperfen(fx);

	(void)data;
	ready_to_fetch(fx, FALSE);
	offers(fx, &one, 1);
	g_assert_cmpint(answered(fx, id, "manual"), ==, 1);
	step(fx, MINUTE);
	assert_search(fx, id, "manual", "waiting");
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_grab"), ==, 0);
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, 2);
	forget_jobs(fx);
	take(fx, id, "peer one:");
}

static void
test_long_queue_not_grabbed(Fixture *fx, gconstpointer data)
{
	const Offer peers[] = { { .user = "peer one", .queue = 50, .busy = TRUE } };
	const Offer shorter[] = { { .user = "peer one", .queue = 49, .busy = TRUE } };
	g_autofree gchar *list = NULL;
	gint64 id = copperfen(fx);

	(void)data;
	ready_to_fetch(fx, FALSE);
	offers(fx, peers, 1);
	g_assert_cmpint(answered(fx, id, "manual"), ==, 1);
	g_free(search(fx, id, "arrived"));
	list = releases(fx);
	g_assert_nonnull(strstr(list, "no soulseek_peer"));
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_grab"), ==, 0);
	/* A person asks anew, since nothing of that answer can be taken. */
	step(fx, MINUTE);
	offers(fx, shorter, 1);
	g_assert_cmpint(answered(fx, id, "manual"), ==, 1);
	g_assert_cmpuint(posts(fx), ==, 2);
	take(fx, id, "peer one:");
}

/* What is stored is bounded, and goes when its time is over. */
static void
test_stored_bounds(Fixture *fx, gconstpointer data)
{
	Offer peers[14];
	gchar *names[14];
	gint64 id = copperfen(fx);
	guint i;

	(void)data;
	memset(peers, 0, sizeof(peers));
	for (i = 0; i < G_N_ELEMENTS(peers); i++)
		peers[i].user = names[i] = g_strdup_printf("peer %02u", i);
	ready_to_fetch(fx, FALSE);
	offers(fx, peers, G_N_ELEMENTS(peers));
	g_assert_cmpint(answered(fx, id, "manual"), ==, AXIS_MUSIC_SOULSEEK_MAX_FOLDERS);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_folder WHERE kept_until <= now() + interval '8 days'"),
		==, AXIS_MUSIC_SOULSEEK_MAX_FOLDERS);
	/* Its next answer takes the place of this one. */
	step(fx, MINUTE);
	axis_test_db_exec(fx->t->db, "UPDATE music_soulseek_folder SET refused = 'it is of a test'");
	offers(fx, peers, 2);
	g_assert_cmpint(answered(fx, id, "manual"), ==, 2);
	step(fx, 9 * DAY);
	(void)turn(fx);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_folder"), ==, 0);
	for (i = 0; i < G_N_ELEMENTS(names); i++)
		g_free(names[i]);
}

static void
test_profile_mp3_first(Fixture *fx, gconstpointer data)
{
	const Offer peers[] = { { .user = "peer flac" }, { .user = "peer vzero", .ext = "mp3", .kbps = 247, .busy = TRUE },
		{ .user = "peer low", .ext = "mp3", .kbps = 130 } };
	g_autofree gchar *list = NULL;
	gint64 id = copperfen(fx);

	(void)data;
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET profile_id = (SELECT id FROM music_profile WHERE name ="
		" 'MP3 first')");
	ready_to_fetch(fx, FALSE);
	offers(fx, peers, G_N_ELEMENTS(peers));
	(void)answered(fx, id, "manual");
	take(fx, id, "peer vzero:");
	list = releases(fx);
	g_assert_null(strstr(list, "peer low:Music\\Copperfen Nights yes"));
}

/* Of one format, Usenet's comes before Soulseek's. */
static void
test_order_of_sources(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };
	g_autofree gchar *list = NULL;
	g_autofree gchar *name = NULL;
	gint64 id = copperfen(fx);

	(void)data;
	ready_to_fetch(fx, FALSE);
	offers(fx, &one, 1);
	g_assert_cmpint(answered(fx, id, "manual"), ==, 1);
	usenet(fx, "FLAC");
	assert_search(fx, id, "arrived", "grabbed");
	name = grabbed(fx);
	g_assert_true(g_str_has_prefix(name, "Bo Sample"));
	list = releases(fx);
	g_assert_nonnull(strstr(list, "; peer one:Music\\Copperfen Nights yes"));
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_fetch"), ==, 0);
}

static void
test_one_per_peer(Fixture *fx, gconstpointer data)
{
	const Offer peers[] = { { .user = "peer one", .folder = "Copperfen Nights", .to = 11 },
		{ .user = "peer one", .folder = "Copperfen Nights (2019)" }, { .user = "peer two" } };
	g_autofree gchar *names = NULL;
	gint64 id = copperfen(fx);

	(void)data;
	ready_to_fetch(fx, FALSE);
	offers(fx, peers, G_N_ELEMENTS(peers));
	g_assert_cmpint(answered(fx, id, "manual"), ==, 2);
	names = q(fx, "SELECT string_agg(username || '/' || folder, ' ' ORDER BY username) FROM music_soulseek_folder");
	g_assert_cmpstr(names, ==, "peer one/Music\\Copperfen Nights (2019) peer two/Music\\Copperfen Nights");
}

/* A refused word counts in the folder's own name alone. */
static void
test_refused_words_folder_only(Fixture *fx, gconstpointer data)
{
	const Offer peers[] = { { .user = "bootleg peer", .folder = "Bootleg\\\\Copperfen Nights" },
		{ .user = "peer two", .folder = "Copperfen Nights (Bootleg)" } };
	g_autofree gchar *list = NULL;
	gint64 id = copperfen(fx);

	(void)data;
	axis_test_db_exec(fx->t->db, "UPDATE music_profile SET refused_words = ARRAY['bootleg']");
	ready_to_fetch(fx, FALSE);
	offers(fx, peers, G_N_ELEMENTS(peers));
	(void)answered(fx, id, "manual");
	take(fx, id, "bootleg peer:");
	list = releases(fx);
	g_assert_null(strstr(list, "peer two:Music\\Copperfen Nights (Bootleg) yes"));
}

/* Of folders that are alike, what their peers claim decides, in its order. */
static void
test_peer_claims_order(Fixture *fx, gconstpointer data)
{
	const Offer peers[] = {
		{ .user = "e slow", .queue = 3, .speed = 10 },
		{ .user = "d fast", .queue = 3, .speed = 90000 },
		{ .user = "c short", .queue = 1, .speed = 10 },
		{ .user = "b busy", .busy = TRUE, .speed = 900000 },
		{ .user = "a silent", .silent = TRUE, .speed = 900000 },
		{ .user = "f part", .to = 9, .speed = 900000 }
	};
	g_autofree gchar *order = NULL;
	gint64 id = copperfen(fx);

	(void)data;
	ready_to_fetch(fx, FALSE);
	offers(fx, peers, G_N_ELEMENTS(peers));
	(void)answered(fx, id, "manual");
	take(fx, id, "c short:");
	order = q(fx, "SELECT string_agg(split_part(name, ':', 1), ', ' ORDER BY rank) FROM music_candidate WHERE search_id"
		" = (SELECT max(id) FROM music_search)");
	g_assert_cmpstr(order, ==, "c short, d fast, e slow, b busy, a silent, f part");
}

/* The answer that Search by hand waited for is ranked into its list, once, and
 * nobody is asked for it. */
static void
test_list_extended(Fixture *fx, gconstpointer data)
{
	const Offer peers[] = { { .user = "peer one" }, { .user = "peer two", .ext = "mp3", .kbps = 325 } };
	g_autofree gchar *list = NULL;
	g_autofree gchar *again = NULL;
	g_autofree gchar *how = NULL;
	g_autoptr(GError) error = NULL;
	gint64 id = copperfen(fx);
	guint asked;

	(void)data;
	usenet(fx, "MP3 320");
	ready_to_fetch(fx, FALSE);
	offers(fx, peers, G_N_ELEMENTS(peers));
	g_free(search(fx, id, "list"));
	asked = axis_test_newznab_n_searches(fx->nzb);
	(void)turn(fx);
	g_assert_cmpuint(run_list_job(fx, id), ==, 1);
	list = releases(fx);
	g_assert_true(g_str_has_prefix(list, "peer one:Music\\Copperfen Nights yes; Bo Sample - Copperfen Nights (2019) [MP3"
		" 320] yes; peer two:Music\\Copperfen Nights yes"));
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_search"), ==, 1);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_grab"), ==, 0);
	g_assert_cmpuint(axis_test_newznab_n_searches(fx->nzb), ==, asked);
	g_assert_cmpuint(posts(fx), ==, 1);
	/* Done again, as after a crash, it adds nothing. */
	g_assert_true(axis_music_run_list_again(fx->music, id, &error));
	g_assert_no_error(error);
	again = releases(fx);
	g_assert_cmpstr(again, ==, list);
	how = q(fx, "SELECT how FROM music_search");
	g_assert_null(strstr(how, "answers later"));
}

/* ── The grab and its turn ──────────────────────────────────────── */

/* A search that found @peers' folders, the best grabbed: the album. */
static gint64
grabbed_from(
	Fixture     *fx,
	const Offer *peers,
	guint        n,
	const gchar *cause,
	const gchar *user
){
	gint64 id = copperfen(fx);

	offers(fx, peers, n);
	(void)answered(fx, id, cause);
	take(fx, id, user);
	return id;
}

/* The folder is sent in its turn: one batch of its twelve songs, at its peer, to
 * Axis's own folder, and counted once. */
static void
test_fetch_sent(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };
	const gchar *body;

	(void)data;
	ready_to_fetch(fx, FALSE);
	(void)grabbed_from(fx, &one, 1, "manual", "peer one:");
	g_assert_cmpint(number(fx, "SELECT count(*) FROM job WHERE kind = '" AXIS_MUSIC_SOULSEEK_KIND "'"), >, 0);
	/* Not within 30 seconds of the search. */
	(void)turn(fx);
	assert_fetch(fx, "queued gap");
	g_assert_cmpuint(batches(fx), ==, 0);
	go(fx);
	assert_fetch(fx, "sent");
	g_assert_cmpuint(batches(fx), ==, 1);
	g_assert_cmpuint(listings(fx), ==, 0);
	g_assert_cmpuint(fx->slskd->transfers->len, ==, 12);
	body = axis_test_slskd_last_body(fx->slskd, BATCH);
	g_assert_nonnull(strstr(body, "\"username\":\"peer one\""));
	g_assert_nonnull(strstr(body, "Music\\\\Copperfen Nights\\\\01 - Copperfen Nights.flac"));
	g_assert_nonnull(strstr(body, "\"destination\":\"axis-slskd/"));
	g_assert_null(strstr(body, "searchId"));
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_use WHERE kind = 'fetch' AND made"), ==, 1);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_grab g JOIN download d ON d.id = g.download_id WHERE g.closed_at"
		" IS NULL AND d.protocol = 'soulseek' AND d.state = 'queued'"), ==, 1);
	/* And never a second time. */
	go(fx);
	go(fx);
	g_assert_cmpuint(batches(fx), ==, 1);
	g_assert_cmpuint(fx->slskd->without_key, ==, 0);
	g_assert_cmpuint(fx->slskd->unknown, ==, 0);
}

/* A claim that waits for its turn is not taken for one that was abandoned. */
static void
test_grab_waits_an_hour(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };
	guint i;

	(void)data;
	ready_to_fetch(fx, FALSE);
	(void)grabbed_from(fx, &one, 1, "manual", "peer one:");
	fx->slskd->logged_in = FALSE;
	for (i = 0; i < 4; i++) {
		step(fx, MINUTE);
		(void)turn(fx);
	}
	assert_fetch(fx, "queued logged_out");
	axis_test_db_exec(fx->t->db, "UPDATE music_grab SET created_at = now() - interval '1 hour'");
	follow(fx);
	assert_grab(fx, "open");
	fx->slskd->logged_in = TRUE;
	go(fx);
	assert_fetch(fx, "sent");
	g_assert_cmpuint(batches(fx), ==, 1);
	assert_grab(fx, "open");
}

/* The answer that is kept stands for ten days more. */
static void
keep_longer(Fixture *fx)
{
	axis_test_db_exec(fx->t->db, "UPDATE music_soulseek_search SET kept_until = kept_until + interval '10 days' WHERE"
		" kept_until IS NOT NULL");
	axis_test_db_exec(fx->t->db, "UPDATE music_soulseek_folder SET kept_until = kept_until + interval '10 days'");
}

/* The folder of @o's peer is at slskd. */
static gint64
sent_from(
	Fixture     *fx,
	const Offer *o,
	guint        n
){
	g_autofree gchar *user = g_strdup_printf("%s:", o->user);
	gint64 id = grabbed_from(fx, o, n, "manual", user);

	go(fx);
	assert_fetch(fx, "sent");
	return id;
}

/* All that was held against anyone, slskd too, is forgotten, and the kept answer
 * stands. */
static void
forget_strikes(Fixture *fx)
{
	axis_test_db_exec(fx->t->db, "UPDATE music_soulseek_fetch SET fault = NULL");
	axis_test_db_exec(fx->t->db, "UPDATE music_soulseek_source SET fetch_failures = 0, fetch_failing_until = NULL,"
		" fetch_fault = NULL");
	axis_test_db_exec(fx->t->db, "DELETE FROM music_soulseek_peer");
	axis_test_db_exec(fx->t->db, "DELETE FROM music_soulseek_strike");
	axis_test_db_exec(fx->t->db, "DELETE FROM music_blocklist");
	axis_test_db_exec(fx->t->db, "DELETE FROM music_soulseek_use WHERE kind <> 'search'");
}

/* The peer's own listing of Copperfen Nights: @o's songs. */
static void
listing(
	Fixture     *fx,
	const Offer *o
){
	g_autoptr(GString) json = g_string_new("[{\"name\":\"Music\\\\Copperfen Nights\",\"files\":[");

	offer_files(json, o, o->from, o->to != 0 ? o->to : G_N_ELEMENTS(songs), FALSE);
	g_string_append(json, "]}]");
	axis_test_slskd_set(&fx->slskd->folder_answer, json->str);
}

static gint64
uses(
	Fixture     *fx,
	const gchar *kind
){
	g_autofree gchar *n = q(fx, "SELECT count(*) FROM music_soulseek_use WHERE kind = '%s' AND made", kind);

	return g_ascii_strtoll(n, NULL, 10);
}

/* @n uses of @kind, an hour before the source's now. */
static void
used_up(
	Fixture     *fx,
	const gchar *kind,
	guint        n,
	gboolean     person
){
	g_free(q(fx, "WITH u AS (INSERT INTO music_soulseek_use (kind, person, at) SELECT '%s', %s, now() + interval '1 second'"
		" * %" G_GINT64_FORMAT " FROM generate_series(1, %u) RETURNING 1) SELECT 1", kind, person ? "true" : "false",
		fx->ahead - 60, n));
}

/* @n downloads of Soulseek's are at slskd, the first of @user's. */
static void
at_slskd_already(
	Fixture     *fx,
	guint        n,
	const gchar *user
){
	g_free(q(fx, "WITH d AS (INSERT INTO download (client_id, client_name, source, protocol, module, release_name, state)"
		" SELECT c.id, c.name, 'file', 'soulseek', 'music', CASE WHEN n = 1 THEN '%s' ELSE 'peer ' || n END || ':Music',"
		" 'sending' FROM download_client c, generate_series(1, %u) n WHERE c.id = %" G_GINT64_FORMAT " RETURNING 1) SELECT 1",
		user, n, fx->client_id));
}

static void
assert_nothing_held(Fixture *fx)
{
	assert_strike(fx, "");
	assert_blocked(fx, "");
}

/* Each reason for which a queued fetch waits for nothing: dropped at once, with
 * nothing held, and the next best searched for. */
static void
test_queued_fetch_dropped(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *name;
		const gchar *make;
		const gchar *undo;
		const gchar *why;
	} rows[] = {
		{ "stop", "UPDATE music_soulseek_source SET stop_kind = 'silent', stopped_at = now()",
		  "UPDATE music_soulseek_source SET stop_kind = NULL, stopped_at = NULL", "stopped" },
		{ "rest", "INSERT INTO music_soulseek_peer (username, rests_until, why) VALUES ('peer one', now() + interval '9 hours',"
		  " 'it is of a test')", "DELETE FROM music_soulseek_peer", "it is of a test" },
		{ "listings of the answer", "INSERT INTO music_soulseek_use (kind, search_id, person) SELECT 'listing', s.id, true FROM"
		  " music_soulseek_search s, generate_series(1, 3)", "DELETE FROM music_soulseek_use WHERE kind = 'listing'",
		  "of that answer were listed" },
		{ "listings of the day", "INSERT INTO music_soulseek_use (kind, person) SELECT 'listing', true FROM"
		  " generate_series(1, 30)", "DELETE FROM music_soulseek_use WHERE kind = 'listing'", "the listings that may be asked for now are used" },
		{ "fetches of the day", "INSERT INTO music_soulseek_use (kind, person) SELECT 'fetch', true FROM generate_series(1, 10)",
		  "DELETE FROM music_soulseek_use WHERE kind = 'fetch'", "were fetched" },
		{ "refused", "UPDATE music_soulseek_folder SET refused = 'it is of a test'", "UPDATE music_soulseek_folder SET refused ="
		  " NULL", "it is of a test" },
		{ "six hours", "UPDATE music_soulseek_fetch SET created_at = created_at - interval '6 hours 1 minute'",
		  "SELECT 1", "it waited 6 hours" },
		{ "not wanted", "UPDATE music_album SET get_missing = false", "UPDATE music_album SET get_missing = true",
		  "Get this album is off" },
		{ "ban", "INSERT INTO music_soulseek_peer (username, banned_at, why) VALUES ('peer one', now(), 'it banned Axis')",
		  "SELECT 1", "banned Axis" }
	};
	const Offer one = { .user = "peer one", .to = 11 };
	gint64 id = copperfen(fx);
	guint i;

	(void)data;
	ready_to_fetch(fx, FALSE);
	offers(fx, &one, 1);
	g_assert_cmpint(answered(fx, id, "manual"), ==, 1);
	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		g_test_message("%s", rows[i].name);
		take(fx, id, "peer one:");
		forget_jobs(fx);
		axis_test_db_exec(fx->t->db, rows[i].make);
		(void)turn(fx);
		assert_fetch(fx, "dropped");
		assert_problem(fx, rows[i].why);
		assert_grab(fx, "not_sent");
		assert_nothing_held(fx);
		g_assert_cmpint(queued(fx, id, "retry"), ==, 1);
		forget_jobs(fx);
		if (strcmp(rows[i].undo, "SELECT 1") != 0)
			axis_test_db_exec(fx->t->db, rows[i].undo);
	}
	g_assert_cmpuint(batches(fx) + listings(fx), ==, 0);
	/* The same reason holds for the search that follows: another source's. */
	usenet(fx, "MP3 320");
	assert_search(fx, id, "retry", "grabbed");
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_grab WHERE protocol = 'usenet'"), ==, 1);
}

/* The switch off drops it at once too. */
static void
test_queued_fetch_switched_off(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };

	(void)data;
	ready_to_fetch(fx, FALSE);
	(void)grabbed_from(fx, &one, 1, "manual", "peer one:");
	set(fx, AXIS_MUSIC_SETTING_SOULSEEK, "false");
	go(fx);
	assert_fetch(fx, "dropped");
	assert_grab(fx, "not_sent");
	assert_nothing_held(fx);
	g_assert_cmpuint(batches(fx), ==, 0);
}

/* An answer that lacked songs: its peer's own listing first, and every song of
 * it then. */
static void
test_listing_asked(Fixture *fx, gconstpointer data)
{
	const Offer part = { .user = "peer one", .to = 9 };
	const Offer all = { .user = "peer one" };
	const gchar *body;

	(void)data;
	ready_to_fetch(fx, FALSE);
	(void)grabbed_from(fx, &part, 1, "manual", "peer one:");
	listing(fx, &all);
	go(fx);
	assert_fetch(fx, "sent");
	g_assert_cmpuint(listings(fx), ==, 1);
	g_assert_cmpuint(batches(fx), ==, 1);
	g_assert_cmpuint(fx->slskd->transfers->len, ==, 12);
	body = axis_test_slskd_last_body(fx->slskd, LISTING);
	g_assert_nonnull(strstr(body, "Music\\\\Copperfen Nights"));
	g_assert_cmpint(uses(fx, "listing"), ==, 1);
	g_assert_cmpint(uses(fx, "fetch"), ==, 1);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_folder WHERE whole AND jsonb_array_length(files) = 12"),
		==, 1);
}

/* A folder that its own listing refused is not taken again, and not listed
 * again: no more than three of an answer are. */
static void
test_listing_caps(Fixture *fx, gconstpointer data)
{
	const Offer peers[] = { { .user = "peer one", .to = 9, .speed = 4 }, { .user = "peer two", .to = 9, .speed = 3 },
		{ .user = "peer three", .to = 9, .speed = 2 }, { .user = "peer four", .to = 9, .speed = 1 } };
	const Offer other = { .user = "peer one", .ext = "mp3", .kbps = 325 };
	g_autofree gchar *list = NULL;
	gint64 id = copperfen(fx);
	guint i;

	(void)data;
	ready_to_fetch(fx, FALSE);
	offers(fx, peers, G_N_ELEMENTS(peers));
	(void)answered(fx, id, "manual");
	listing(fx, &other);
	for (i = 0; i < 3; i++) {
		take(fx, id, peers[i].user);
		go(fx);
		assert_fetch(fx, "dropped");
		assert_grab(fx, "not_sent");
		g_assert_cmpuint(listings(fx), ==, i + 1);
		g_assert_cmpint(queued(fx, id, "retry"), ==, 1);
	}
	assert_nothing_held(fx);
	assert_search(fx, id, "retry", "none_acceptable");
	list = releases(fx);
	g_assert_nonnull(strstr(list, "peer one:Music\\Copperfen Nights no soulseek_refused"));
	g_assert_nonnull(strstr(list, "peer four:Music\\Copperfen Nights no soulseek_"));
	g_assert_cmpuint(batches(fx), ==, 0);
}

/* What the peer's own listing of its folder refuses, in its words. */
static void
test_listing_refused_once(Fixture *fx, gconstpointer data)
{
	static const gchar *const answers[] = {
		"[{\"name\":\"Music\\\\Another\",\"files\":[]}]",
		"[{\"name\":\"Music\\\\Copperfen Nights\",\"files\":[]}]",
		"{}",
		"" /* eleven songs of the twelve */
	};
	const Offer lacks = { .user = "peer one", .to = 11 };
	const Offer part = { .user = "peer one", .to = 9 };
	gint64 id = copperfen(fx);
	guint i;

	(void)data;
	ready_to_fetch(fx, FALSE);
	offers(fx, &part, 1);
	(void)answered(fx, id, "manual");
	for (i = 0; i < G_N_ELEMENTS(answers); i++) {
		take(fx, id, "peer one:");
		axis_test_slskd_set(&fx->slskd->folder_answer, answers[i]);
		if (*answers[i] == '\0')
			listing(fx, &lacks);
		go(fx);
		assert_fetch(fx, "dropped");
		assert_problem(fx, "its peer's own listing of it refused it");
		g_assert_cmpuint(listings(fx), ==, i + 1);
		assert_nothing_held(fx);
		assert_search(fx, id, "retry", "none_acceptable");
		axis_test_db_exec(fx->t->db, "UPDATE music_soulseek_folder SET refused = NULL");
		axis_test_db_exec(fx->t->db, "DELETE FROM music_soulseek_use WHERE kind = 'listing'");
	}
	g_assert_cmpuint(batches(fx), ==, 0);
}

/* A peer that does not answer its listing is not asked for an hour. */
static void
test_listing_not_reached(Fixture *fx, gconstpointer data)
{
	static const guint status[] = { 404, 500, G_MAXUINT };
	const Offer part = { .user = "peer one", .to = 9 };
	gint64 id = copperfen(fx);
	guint i;

	(void)data;
	ready_to_fetch(fx, FALSE);
	offers(fx, &part, 1);
	(void)answered(fx, id, "manual");
	for (i = 0; i < G_N_ELEMENTS(status); i++) {
		take(fx, id, "peer one:");
		fx->slskd->folder_status = status[i];
		go(fx);
		assert_fetch(fx, "dropped");
		assert_problem(fx, "could not be reached");
		g_assert_cmpint(rests(fx, "peer one"), ==, 1);
		assert_nothing_held(fx);
		g_assert_cmpint(uses(fx, "fetch"), ==, 0);
		g_assert_cmpint(uses(fx, "listing"), ==, i + 1);
		g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_use WHERE kind = 'listing' AND search_id IS NOT"
			" NULL"), ==, 0);
		assert_search(fx, id, "retry", "none_acceptable");
		step(fx, 3600);
	}
	g_assert_cmpuint(batches(fx), ==, 0);
}

/* Peers that are offline use none of the day's fetches nor of their answer's
 * listings, and the answer's other folders are still tried. */
static void
test_offline_peers_count(Fixture *fx, gconstpointer data)
{
	Offer peers[10];
	gchar *names[10];
	const Offer all = { .user = "peer 9" };
	gint64 id = copperfen(fx);
	guint i;

	(void)data;
	memset(peers, 0, sizeof(peers));
	for (i = 0; i < G_N_ELEMENTS(peers); i++) {
		peers[i].user = names[i] = g_strdup_printf("peer %u", i);
		peers[i].to = i < 5 ? 0 : 9;
		peers[i].speed = 100 - i;
	}
	ready_to_fetch(fx, FALSE);
	offers(fx, peers, G_N_ELEMENTS(peers));
	(void)answered(fx, id, "manual");
	for (i = 0; i < 9; i++) {
		take(fx, id, peers[i].user);
		if (i < 5)
			axis_test_slskd_plan(fx->slskd, 404, -2, NULL);
		go(fx);
		assert_problem(fx, i < 5 ? "peer" : "could not be reached");
		g_assert_cmpint(rests(fx, peers[i].user), ==, 1);
		g_assert_cmpint(queued(fx, id, "retry"), ==, 1);
	}
	assert_nothing_held(fx);
	g_assert_cmpint(uses(fx, "listing"), ==, 9);
	g_assert_cmpint(uses(fx, "fetch"), ==, 0);
	take(fx, id, "peer 9:");
	listing(fx, &all);
	go(fx);
	assert_fetch(fx, "sent");
	for (i = 0; i < G_N_ELEMENTS(names); i++)
		g_free(names[i]);
}

/* No folder of the kept answer can be taken: a person's search asks anew, and
 * the schedule's does not. */
static void
test_spent_answer_asked_again(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };
	gint64 id = copperfen(fx);

	(void)data;
	ready_to_fetch(fx, TRUE);
	offers(fx, &one, 1);
	(void)answered(fx, id, "manual");
	step(fx, MINUTE);
	/* It can: nobody is asked. */
	g_free(search(fx, id, "list"));
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, 1);
	/* On the album's blocklist, and no longer. */
	axis_test_db_exec(fx->t->db, "INSERT INTO music_blocklist (album_id, key, name_key, release_name, reason, reason_text,"
		" expires_at) SELECT s.album_id, 'name:' || f.key, f.key, f.username || ':' || f.folder, 'failed', 'it is of a test', now() - interval '1 second'"
		" FROM music_soulseek_folder f JOIN music_soulseek_search s ON s.id = f.search_id");
	step(fx, MINUTE);
	g_free(search(fx, id, "list"));
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, 1);
	axis_test_db_exec(fx->t->db, "UPDATE music_blocklist SET expires_at = now() + interval '1 hour'");
	step(fx, MINUTE);
	g_free(search(fx, id, "list"));
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, 2);
	axis_test_db_exec(fx->t->db, "DELETE FROM music_blocklist");
	axis_test_slskd_forget_calls(fx->slskd);
	axis_test_db_exec(fx->t->db, "INSERT INTO music_soulseek_peer (username, banned_at, why) VALUES ('peer one', now(), 'it"
		" banned Axis')");
	step(fx, 3600);
	assert_search(fx, id, "scheduled", "none_acceptable");
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, 0);
	assert_search(fx, id, "manual", "none_acceptable");
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_search WHERE how LIKE '%Soulseek, from an answer that was kept: 1"
		" release; Soulseek, which answers later' AND cause = 'manual'"), ==, 1);
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, 1);
}

/* The listings of a day at half the budget. */
static void
test_half_budget_listings(Fixture *fx, gconstpointer data)
{
	const Offer part = { .user = "peer one", .to = 9 };
	gint64 id = copperfen(fx);

	(void)data;
	ready_to_fetch(fx, FALSE);
	offers(fx, &part, 1);
	(void)answered(fx, id, "manual");
	used_up(fx, "listing", 15, TRUE);
	take(fx, id, "peer one:");
	axis_test_db_exec(fx->t->db, "UPDATE music_soulseek_source SET half_until = now() + interval '20 hours'");
	go(fx);
	assert_fetch(fx, "dropped");
	assert_problem(fx, "the listings that may be asked for now are used");
	assert_search(fx, id, "retry", "none_acceptable");
	axis_test_db_exec(fx->t->db, "DELETE FROM music_soulseek_use WHERE id = (SELECT max(id) FROM music_soulseek_use)");
	take(fx, id, "peer one:");
	g_assert_cmpuint(listings(fx) + batches(fx), ==, 0);
}

/* The day's fetches, of which the schedule has half. */
static void
test_budget_fetches(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		guint        n;
		gboolean     half;
		gboolean     person;
		const gchar *outcome;
	} rows[] = {
		{ 4, FALSE, FALSE, "grabbed" }, { 5, FALSE, FALSE, "none_acceptable" }, { 9, FALSE, TRUE, "grabbed" },
		{ 10, FALSE, TRUE, "none_acceptable" }, { 1, TRUE, FALSE, "grabbed" }, { 2, TRUE, FALSE, "none_acceptable" },
		{ 4, TRUE, TRUE, "grabbed" }, { 5, TRUE, TRUE, "none_acceptable" }
	};
	const Offer one = { .user = "peer one" };
	gint64 id = copperfen(fx);
	guint i;

	(void)data;
	ready_to_fetch(fx, TRUE);
	offers(fx, &one, 1);
	(void)answered(fx, id, "scheduled");
	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		g_test_message("%u %d %d", rows[i].n, rows[i].half, rows[i].person);
		axis_test_db_exec(fx->t->db, "DELETE FROM music_soulseek_use WHERE kind = 'fetch'");
		used_up(fx, "fetch", rows[i].n, rows[i].person);
		axis_test_db_exec(fx->t->db, rows[i].half ? "UPDATE music_soulseek_source SET half_until = now() + interval '20 hours'" :
			"UPDATE music_soulseek_source SET half_until = NULL");
		axis_test_db_exec(fx->t->db, rows[i].person ? "UPDATE music_soulseek_search SET person = true,"
			" cause = 'manual'" : "UPDATE music_soulseek_search SET person = false, cause = 'scheduled'");
		assert_search(fx, id, rows[i].person ? "retry" : "scheduled", rows[i].outcome);
		axis_test_db_exec(fx->t->db, "UPDATE music_grab SET closed_at = now(), close_reason = 'not_sent' WHERE closed_at IS"
			" NULL");
		axis_test_db_exec(fx->t->db, "UPDATE music_soulseek_fetch SET state = 'dropped', ended_at = now() WHERE ended_at IS"
			" NULL");
	}
	g_assert_cmpuint(batches(fx), ==, 0);
}

/* After three failed fetches of an album the schedule takes no more for it. */
static void
test_album_cap_fetches(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };
	gint64 id = copperfen(fx);

	(void)data;
	ready_to_fetch(fx, TRUE);
	offers(fx, &one, 1);
	(void)answered(fx, id, "scheduled");
	axis_test_db_exec(fx->t->db, "INSERT INTO music_soulseek_strike (album_id, folder_key, username, person, fault) SELECT"
		" a.id, 'soulseek:' || repeat('a', 64), 'peer x', false, 'no_one' FROM music_album a, generate_series(1, 9)");
	/* (What was no one's fault is none of the album's.) */
	axis_test_db_exec(fx->t->db, "INSERT INTO music_soulseek_strike (album_id, folder_key, username, person, fault) SELECT"
		" a.id, 'soulseek:' || repeat('a', 64), 'peer x', false, unnest(ARRAY['peer', 'folder', 'limit']) FROM music_album a");
	assert_search(fx, id, "arrived", "none_acceptable");
	axis_test_db_exec(fx->t->db, "DELETE FROM music_soulseek_strike WHERE id = (SELECT max(id) FROM music_soulseek_strike)");
	take(fx, id, "peer one:");
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_fetch WHERE person"), ==, 0);
}

/* ── At slskd ───────────────────────────────────────────────────── */

/* The source's turn and the follow-up, which close what ended. */
static void
after(
	Fixture *fx,
	gint64   seconds
){
	step(fx, seconds);
	follow(fx);
	(void)turn(fx);
}

static void
assert_ended(
	Fixture     *fx,
	const gchar *fault,
	const gchar *why,
	const gchar *blocked,
	gint64       hours
){
	assert_problem(fx, why);
	assert_strike(fx, fault);
	assert_grab(fx, "failed");
	assert_blocked(fx, blocked);
	g_assert_cmpint(rests(fx, "peer one"), ==, hours);
}

/* Every transfer of Axis's is cancelled and gone from slskd's list. */
static void
assert_removed(Fixture *fx)
{
	guint i;

	for (i = 0; i < 4; i++)
		follow(fx);
	for (i = 0; i < fx->slskd->transfers->len; i++) {
		const AxisTestSlskdTransfer *t = axis_test_slskd_transfer(fx->slskd, i);

		g_assert_true(t->removed);
		g_assert_true(g_str_has_prefix(t->state, "Completed"));
	}
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_grab WHERE removal IN ('pending', 'failed')"), ==, 0);
}

static void
test_fetch_queue_limit(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };
	gint64 id;

	(void)data;
	ready_to_fetch(fx, FALSE);
	id = sent_from(fx, &one, 1);
	all_move(fx, "Queued, Remotely", NULL);
	after(fx, 118 * MINUTE);
	assert_grab(fx, "open");
	after(fx, 2 * MINUTE);
	assert_ended(fx, "peer", "its queue was too long", "in 7 days", 24);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_fetch WHERE cancelled_at IS NOT NULL AND"
		" jsonb_array_length(cancelled) = 12"), ==, 1);
	g_assert_cmpint(queued(fx, id, "retry"), ==, 1);
	assert_removed(fx);
}

/* slskd's own queue is not the peer's fault, and has no limit but the whole's. */
static void
test_fetch_local_queue(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };

	(void)data;
	ready_to_fetch(fx, FALSE);
	(void)sent_from(fx, &one, 1);
	all_move(fx, "Queued, Locally", NULL);
	after(fx, 11 * 60 * MINUTE);
	assert_grab(fx, "open");
	after(fx, 61 * MINUTE);
	assert_ended(fx, "", "within 12 hours", "", -1);
}

static void
test_fetch_stall(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };

	(void)data;
	ready_to_fetch(fx, FALSE);
	(void)sent_from(fx, &one, 1);
	all_move(fx, "Queued, Remotely", NULL);
	after(fx, 60 * MINUTE);
	/* It has its ten minutes from when it began to move. */
	axis_test_slskd_move(fx->slskd, axis_test_slskd_transfer(fx->slskd, 0), "InProgress", NULL);
	after(fx, MINUTE);
	after(fx, 9 * MINUTE);
	assert_grab(fx, "open");
	after(fx, 2 * MINUTE);
	assert_ended(fx, "peer", "it stalled", "in 7 days", 24);
}

static void
test_fetch_whole_limit(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };

	(void)data;
	ready_to_fetch(fx, FALSE);
	set(fx, AXIS_MUSIC_SETTING_SOULSEEK_QUEUE, "720");
	(void)sent_from(fx, &one, 1);
	all_move(fx, "Queued, Remotely", NULL);
	axis_test_slskd_move(fx->slskd, axis_test_slskd_transfer(fx->slskd, 0), "Queued, Locally", NULL);
	after(fx, 719 * MINUTE - MINUTE);
	assert_grab(fx, "open");
	after(fx, 2 * MINUTE);
	assert_ended(fx, "peer", "within 12 hours", "in 7 days", 24);
}

/* One transfer of the fetch ends with @state and @words, and it is followed. */
static void
fails(
	Fixture     *fx,
	const gchar *state,
	const gchar *words
){
	AxisTestSlskdTransfer *t = axis_test_slskd_transfer(fx->slskd, fx->slskd->transfers->len - 3);

	assert_fetch(fx, "sent");
	axis_test_slskd_move(fx->slskd, t, state, words);
	follow(fx);
	(void)turn(fx);
}

/* A second refusal of the same folder is the last. */
static void
test_fetch_rejected(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };
	gint64 id;

	(void)data;
	ready_to_fetch(fx, FALSE);
	id = sent_from(fx, &one, 1);
	fails(fx, "Completed, Rejected", "Transfer rejected: File not shared.");
	assert_ended(fx, "peer", "in the words \"Transfer rejected: File not shared.\"", "in 7 days", 24);
	assert_removed(fx);
	keep_longer(fx);
	step(fx, 25 * 3600);
	axis_test_db_exec(fx->t->db, "UPDATE music_blocklist SET expires_at = now() - interval '1 second'");
	take(fx, id, "peer one:");
	go(fx);
	fails(fx, "Completed, Rejected", "File not shared");
	assert_ended(fx, "peer", "File not shared", "never", 24);
	g_assert_cmpuint(posts(fx), ==, 1);
}

static void
test_fetch_cancelled_by_person(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };
	gint64 id;

	(void)data;
	ready_to_fetch(fx, FALSE);
	id = sent_from(fx, &one, 1);
	fails(fx, "Completed, Cancelled", NULL);
	assert_ended(fx, "no_one", "was cancelled at slskd, and not by Axis", "", -1);
	/* Once more, and its folder is left for the retry days. */
	take(fx, id, "peer one:");
	go(fx);
	fails(fx, "Completed, Cancelled", NULL);
	assert_ended(fx, "no_one", "was cancelled at slskd, and not by Axis", "in 7 days", -1);
	assert_search(fx, id, "retry", "exhausted");
}

/* Offline at the send: no one's, and the next person's folder at once. */
static void
test_fetch_offline(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		guint status;
		gint  make;
	} rows[] = { { 404, -2 }, { 500, 0 } };
	const Offer peers[] = { { .user = "peer one", .speed = 9 }, { .user = "peer two" } };
	gint64 id = copperfen(fx);
	guint i;

	(void)data;
	ready_to_fetch(fx, FALSE);
	offers(fx, peers, G_N_ELEMENTS(peers));
	(void)answered(fx, id, "manual");
	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		take(fx, id, "peer one:");
		axis_test_slskd_plan(fx->slskd, rows[i].status, rows[i].make, NULL);
		go(fx);
		assert_nothing_held(fx);
		assert_grab(fx, "not_sent");
		g_assert_cmpint(rests(fx, "peer one"), ==, 1);
		g_assert_cmpint(uses(fx, "fetch"), ==, 0);
		g_assert_cmpint(uses(fx, "listing"), ==, 1);
		g_assert_cmpint(queued(fx, id, "retry"), ==, 1);
		if (i == 0)
			forget_strikes(fx);
	}
	take(fx, id, "peer two:");
}

/* What another program fetches is no one's fault. */
static void
test_already_in_progress(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };
	gint64 id = copperfen(fx);

	(void)data;
	ready_to_fetch(fx, FALSE);
	offers(fx, &one, 1);
	(void)answered(fx, id, "manual");
	take(fx, id, "peer one:");
	axis_test_slskd_plan(fx->slskd, 200, 0, "Skipped: Already in progress");
	go(fx);
	assert_strike(fx, "no_one");
	assert_blocked(fx, "");
	assert_grab(fx, "not_sent");
	g_assert_cmpint(rests(fx, "peer one"), ==, -1);
	take(fx, id, "peer one:");
	axis_test_slskd_plan(fx->slskd, 200, 0, "Skipped: Already in progress");
	go(fx);
	assert_strike(fx, "no_one");
	assert_blocked(fx, "in 7 days");
	assert_search(fx, id, "retry", "exhausted");
}

/* Whose fault the end of a fetch is, with what it does to the folder and to the
 * peer; slskd's own answers to a batch among them. */
static void
test_fault_table(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		guint        status;	/* of the batch; 0: it is sent */
		gint         make;
		const gchar *state;
		const gchar *words;
		const gchar *fault;
		const gchar *blocked;
		gint64       hours;
	} rows[] = {
		{ 0, 0, "Completed, Rejected", "Banned", "banned", "never", -1 },
		{ 0, 0, "Completed, Rejected", "Too many files", "limit", "in 1 days", 24 },
		{ 0, 0, "Completed, Rejected", "Too many megabytes this week", "limit", "in 7 days", 168 },
		{ 0, 0, "Completed, Rejected", "File read error.", "peer", "in 7 days", 24 },
		{ 0, 0, "Completed, TimedOut", NULL, "peer", "in 7 days", 24 },
		{ 0, 0, "Completed, Errored", "The user went offline", "peer", "in 7 days", 24 },
		{ 0, 0, "Completed, Aborted", "Another size", "peer", "in 7 days", 24 },
		{ 0, 0, "Completed, Cancelled", NULL, "no_one", "", -1 },
		{ 0, 0, "Completed, Errored", "Application shut down", "", "", -1 },
		{ 207, 4, NULL, "Disk full", "", "", -1 },
		{ 400, -2, NULL, "Bad request", "", "in 7 days", -1 },
		{ 500, 3, NULL, NULL, "", "", -1 }
	};
	const Offer one = { .user = "peer one" };
	gint64 id = copperfen(fx);
	guint i;

	(void)data;
	ready_to_fetch(fx, FALSE);
	offers(fx, &one, 1);
	(void)answered(fx, id, "manual");
	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		g_test_message("%u %s %s", rows[i].status, rows[i].state, rows[i].words);
		forget_strikes(fx);
		take(fx, id, "peer one:");
		if (rows[i].status != 0) {
			if (rows[i].status == 400)
				g_test_expect_message("axis", G_LOG_LEVEL_WARNING, "*400*");
			axis_test_slskd_plan(fx->slskd, rows[i].status, rows[i].make, rows[i].words);
			go(fx);
			if (rows[i].status == 400)
				g_test_assert_expected_messages();
			assert_grab(fx, "not_sent");
		} else {
			go(fx);
			fails(fx, rows[i].state, rows[i].words);
			assert_grab(fx, "failed");
		}
		g_free(problem_of(fx));
		assert_strike(fx, rows[i].fault);
		/* (What no one was asked for takes nothing of the day's fetches.) */
		g_assert_cmpint(uses(fx, "fetch"), ==, rows[i].status != 400);
		g_assert_cmpint(number(fx, "SELECT fetch_failures FROM music_soulseek_source"), ==, *rows[i].fault == '\0');
		assert_blocked(fx, rows[i].blocked);
		g_assert_cmpint(rests(fx, "peer one"), ==, rows[i].hours);
		g_assert_cmpint(queued(fx, id, "retry"), ==, 1);
		assert_stop(fx, "");
	}
	g_assert_cmpuint(posts(fx), ==, 1);
}

/* Each of the peers' words, with slskd's prefix and without. */
static void
test_peer_words(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *words;
		const gchar *fault;
	} rows[] = {
		{ "Banned", "banned" }, { "banned, for a reason", "banned" }, { "Blocked country", "banned" },
		{ "Too many files", "limit" }, { "Too many megabytes today", "limit" }, { "Too many failed transfers this week",
		"limit" }, { "User limit of 50 megabytes exceeded", "limit" }, { "Overwhelmed with requests; try again later.",
		"limit" }, { "Pending shutdown.", "limit" }, { "Queued", "limit" }, { "File not shared.", "peer" }, { "File read error.",
		"peer" }, { "Remote file error", "peer" }, { "Disallowed extension", "peer" }, { "Cancelled", "peer" }, { "Complete",
		"peer" }, { "Queued for ever", "peer" }, { "You are not banned", "peer" }, { "Too manyfold", "peer" }
	};
	const Offer one = { .user = "peer one" };
	gint64 id = copperfen(fx);
	guint i;

	(void)data;
	ready_to_fetch(fx, FALSE);
	offers(fx, &one, 1);
	(void)answered(fx, id, "manual");
	for (i = 0; i < 2 * G_N_ELEMENTS(rows); i++) {
		guint k = i / 2;
		g_autofree gchar *words = g_strdup_printf("%s%s", i % 2 == 0 ? "" : "Transfer rejected: ", rows[k].words);

		g_test_message("%s", words);
		forget_strikes(fx);
		take(fx, id, "peer one:");
		go(fx);
		fails(fx, "Completed, Rejected", words);
		assert_strike(fx, rows[k].fault);
		if (strcmp(rows[k].fault, "limit") == 0)
			g_assert_cmpint(rests(fx, "peer one"), ==, g_str_has_suffix(words, "this week") ? 168 : 24);
	}
}

/* Ordinary limits stop nothing, however many people have them. */
static void
test_limits_never_stop(Fixture *fx, gconstpointer data)
{
	Offer peers[10];
	gchar *names[10];
	gint64 id = copperfen(fx);
	guint i;

	(void)data;
	memset(peers, 0, sizeof(peers));
	for (i = 0; i < G_N_ELEMENTS(peers); i++) {
		peers[i].user = names[i] = g_strdup_printf("peer %u", i);
		peers[i].speed = 100 - i;
	}
	ready_to_fetch(fx, FALSE);
	offers(fx, peers, G_N_ELEMENTS(peers));
	(void)answered(fx, id, "manual");
	for (i = 0; i < G_N_ELEMENTS(peers); i++) {
		take(fx, id, peers[i].user);
		go(fx);
		fails(fx, "Completed, Rejected", "Too many files this week");
		g_assert_cmpint(rests(fx, peers[i].user), ==, 168);
		assert_stop(fx, "");
	}
	for (i = 0; i < G_N_ELEMENTS(names); i++)
		g_free(names[i]);
}

/* The third person within 30 days who banned Axis stops the source, and not
 * again once a person switched it on. */
static void
test_three_bans_stop(Fixture *fx, gconstpointer data)
{
	const Offer peers[] = { { .user = "peer one", .speed = 9 }, { .user = "peer two", .speed = 8 }, { .user = "peer three",
		.speed = 7 }, { .user = "peer four", .speed = 6 } };
	gint64 id = copperfen(fx);
	g_autofree gchar *problem = NULL;
	guint i;

	(void)data;
	ready_to_fetch(fx, FALSE);
	offers(fx, peers, G_N_ELEMENTS(peers));
	(void)answered(fx, id, "manual");
	for (i = 0; i < 3; i++) {
		assert_stop(fx, "");
		take(fx, id, peers[i].user);
		go(fx);
		fails(fx, "Completed, Rejected", "Banned");
	}
	assert_stop(fx, "bans");
	assert_search(fx, id, "retry", "none_acceptable");
	step(fx, MINUTE);
	problem = resume(fx);
	g_assert_null(problem);
	assert_stop(fx, "");
	/* (Ten quiet minutes come after the press.) */
	step(fx, 10 * MINUTE);
	take(fx, id, "peer four:");
	go(fx);
	fails(fx, "Completed, Rejected", "Banned");
	assert_stop(fx, "");
}

/* A person who banned Axis is asked for nothing until Allow again, over a
 * longer time than any rest. */
static void
test_allow_again(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };
	g_autoptr(GError) error = NULL;
	gboolean allowed = TRUE;
	gint64 id;

	(void)data;
	ready_to_fetch(fx, FALSE);
	id = sent_from(fx, &one, 1);
	g_assert_true(axis_music_soulseek_allow_peer(fx->music, "peer one", "root", &allowed, &error));
	g_assert_false(allowed);
	fails(fx, "Completed, Rejected", "Banned");
	assert_ended(fx, "banned", "peer one banned Axis", "never", -1);
	/* (Its folder stays on the album's blocklist, which a person clears.) */
	axis_test_db_exec(fx->t->db, "DELETE FROM music_blocklist");
	keep_longer(fx);
	step(fx, 7 * DAY);
	assert_search(fx, id, "retry", "none_acceptable");
	g_assert_true(axis_music_soulseek_allow_peer(fx->music, "peer one", "root", &allowed, &error));
	g_assert_no_error(error);
	g_assert_true(allowed);
	take(fx, id, "peer one:");
}

/* The third failure of one person within 30 days is the longer rest. */
static void
test_peer_rests(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };

	(void)data;
	ready_to_fetch(fx, FALSE);
	set(fx, AXIS_MUSIC_SETTING_SOULSEEK_RETRY, "9");
	axis_test_db_exec(fx->t->db, "INSERT INTO music_soulseek_strike (folder_key, username, person, fault, at) SELECT"
		" 'soulseek:' || repeat('b', 64), 'peer one', true, f, now() - interval '1 day' * d FROM (VALUES ('peer', 31), ('peer',"
		" 3), ('limit', 2), ('slskd', 1)) x (f, d)");
	(void)sent_from(fx, &one, 1);
	fails(fx, "Completed, TimedOut", NULL);
	assert_ended(fx, "peer", "took too long", "in 9 days", 24);
	forget_strikes(fx);
	axis_test_db_exec(fx->t->db, "INSERT INTO music_soulseek_strike (folder_key, username, person, fault, at) SELECT"
		" 'soulseek:' || repeat('b', 64), 'peer one', true, 'peer', now() - interval '1 day' * d FROM generate_series(3, 4) d");
	take(fx, number(fx, "SELECT id FROM music_album"), "peer one:");
	go(fx);
	fails(fx, "Completed, TimedOut", NULL);
	assert_ended(fx, "peer", "took too long", "in 9 days", 9 * 24);
}

/* An entry with an end stops counting at it. */
static void
test_blocklist_expires(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };
	g_autofree gchar *list = NULL;
	gint64 id;

	(void)data;
	ready_to_fetch(fx, FALSE);
	id = sent_from(fx, &one, 1);
	fails(fx, "Completed, TimedOut", NULL);
	axis_test_db_exec(fx->t->db, "DELETE FROM music_soulseek_peer");
	assert_search(fx, id, "retry", "exhausted");
	list = releases(fx);
	g_assert_nonnull(strstr(list, "blocklisted"));
	axis_test_db_exec(fx->t->db, "UPDATE music_blocklist SET expires_at = now() - interval '1 second'");
	take(fx, id, "peer one:");
}

/* A person's removal of the download on Axis's own page is nobody's fault, and
 * what follows is as for every kind: no search takes it again by itself. */
static void
test_removed_by_person(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };
	g_autoptr(GError) error = NULL;

	(void)data;
	ready_to_fetch(fx, FALSE);
	(void)sent_from(fx, &one, 1);
	g_assert_true(axis_downloads_remove(fx->downloads, number(fx, "SELECT id FROM download"), TRUE, &error));
	g_assert_no_error(error);
	follow(fx);
	(void)turn(fx);
	assert_strike(fx, "");
	g_assert_cmpint(rests(fx, "peer one"), ==, -1);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_grab WHERE closed_at IS NULL"), ==, 0);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_fetch WHERE ended_at IS NULL"), ==, 0);
}

/* The follow-up and the source's turn conclude one end at the same moment: it
 * is counted once. */
static gpointer
follow_along(gpointer data)
{
	follow(data);
	return NULL;
}

static void
test_concluded_once(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(GError) error = NULL;
	AxisDbConn *conn;
	GThread *thread;

	(void)data;
	ready_to_fetch(fx, FALSE);
	(void)sent_from(fx, &one, 1);
	all_move(fx, "Completed, TimedOut", NULL);
	conn = axis_db_pool_acquire(fx->t->pool, &error);
	g_assert_no_error(error);
	g_assert_true(axis_db_conn_begin(conn, &error));
	g_assert_true(axis_db_conn_exec(conn, "SELECT 1 FROM music_soulseek_source FOR UPDATE", 0, NULL, &row, &error));
	thread = g_thread_new("follow", follow_along, fx);
	/* It read the end, and waits for the source's row. */
	while (number(fx, "SELECT count(*) FROM pg_stat_activity WHERE datname = current_database() AND wait_event_type ="
	        " 'Lock'") == 0)
		g_usleep(5000);
	g_assert_true(axis_db_conn_exec(conn, "INSERT INTO music_soulseek_strike (folder_key, username, person, fault) SELECT"
		" folder_key, username, person, 'peer' FROM music_soulseek_fetch", 0, NULL, NULL, &error));
	g_assert_true(axis_db_conn_exec(conn, "UPDATE music_soulseek_fetch SET ended_at = now(), problem = 'it is of a test'", 0,
		NULL, NULL, &error));
	g_assert_true(axis_db_conn_commit(conn, &error));
	g_assert_no_error(error);
	axis_db_pool_release(fx->t->pool, conn);
	g_thread_join(thread);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_strike"), ==, 1);
	assert_problem(fx, "it is of a test");
	assert_grab(fx, "failed");
}

/* A folder that was refused or went between the search and its claim is not
 * claimed, with the reason. */
static void
test_claim_of_refused(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };
	g_autoptr(AxisAcquireWant) want = axis_acquire_want_new();
	g_autoptr(GError) error = NULL;
	AxisAcquireGrabSpec spec;
	AxisDbConn *conn;
	gint64 id = copperfen(fx);

	(void)data;
	ready_to_fetch(fx, FALSE);
	offers(fx, &one, 1);
	(void)answered(fx, id, "manual");
	axis_test_db_exec(fx->t->db, "UPDATE music_soulseek_folder SET refused = 'it is of a test'");
	memset(&spec, 0, sizeof(spec));
	spec.protocol = AXIS_DOWNLOAD_SOULSEEK;
	spec.release_id = number(fx, "SELECT id FROM music_soulseek_folder");
	want->owner_id = id;
	conn = axis_db_pool_acquire(fx->t->pool, &error);
	g_assert_false(axis_music_soulseek_claimed(fx->music, conn, want, &spec, 1, &error));
	g_assert_error(error, AXIS_DB_ERROR, AXIS_DB_ERROR_UNIQUE_VIOLATION);
	g_assert_nonnull(strstr(want->refusal, "is not kept any more"));
	axis_db_pool_release(fx->t->pool, conn);
}

/* ── The turn's checks ──────────────────────────────────────────── */

static void
test_two_at_once(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };

	(void)data;
	ready_to_fetch(fx, FALSE);
	(void)grabbed_from(fx, &one, 1, "manual", "peer one:");
	at_slskd_already(fx, 2, "peer x");
	go(fx);
	assert_fetch(fx, "queued two_running");
	axis_test_db_exec(fx->t->db, "DELETE FROM download WHERE id = (SELECT max(id) FROM download)");
	go(fx);
	assert_fetch(fx, "sent");
}

static void
test_never_two_from_one_peer(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };

	(void)data;
	ready_to_fetch(fx, FALSE);
	(void)grabbed_from(fx, &one, 1, "manual", "peer one:");
	at_slskd_already(fx, 1, "peer one");
	go(fx);
	assert_fetch(fx, "queued peer_busy");
	g_assert_cmpuint(batches(fx), ==, 0);
	axis_test_db_exec(fx->t->db, "DELETE FROM download");
	go(fx);
	assert_fetch(fx, "sent");
}

/* slskd's own business is waited for, and counted for nothing. */
static void
test_fetch_busy(Fixture *fx, gconstpointer data)
{
	const Offer part = { .user = "peer one", .to = 9 };
	const Offer all = { .user = "peer one" };

	(void)data;
	ready_to_fetch(fx, FALSE);
	(void)grabbed_from(fx, &part, 1, "manual", "peer one:");
	fx->slskd->folder_status = 429;
	go(fx);
	assert_fetch(fx, "queued busy");
	g_assert_cmpint(uses(fx, "listing") + uses(fx, "fetch"), ==, 0);
	fx->slskd->folder_status = 0;
	listing(fx, &all);
	step(fx, 31);
	(void)turn(fx);
	assert_fetch(fx, "queued busy");
	go(fx);
	assert_fetch(fx, "sent");
	g_assert_cmpint(uses(fx, "listing"), ==, 1);
}

static void
test_audio_only(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one", .extra = "setup.exe" };
	guint i;

	(void)data;
	ready_to_fetch(fx, FALSE);
	(void)sent_from(fx, &one, 1);
	g_assert_cmpuint(fx->slskd->transfers->len, ==, 12);
	for (i = 0; i < fx->slskd->transfers->len; i++)
		g_assert_true(g_str_has_suffix(axis_test_slskd_transfer(fx->slskd, i)->name, ".flac"));
}

/* A description of some files of a folder is sent as those files. */
static void
test_part_of_folder(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };

	(void)data;
	ready_to_fetch(fx, FALSE);
	(void)grabbed_from(fx, &one, 1, "manual", "peer one:");
	axis_test_db_exec(fx->t->db, "UPDATE music_soulseek_folder SET files = jsonb_build_array(files->0, files->1)");
	go(fx);
	assert_fetch(fx, "sent");
	g_assert_cmpuint(fx->slskd->transfers->len, ==, 2);
	axis_test_slskd_succeed_all(fx->slskd, TRUE);
	follow(fx);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM download WHERE state = 'completed'"), ==, 1);
}

/* The latest list's release of @user, grabbed by a person. */
static void
by_hand(
	Fixture     *fx,
	gint64       id,
	const gchar *user
){
	AxisAcquireHandTicks ticks;
	AxisAcquireGrabResult result = AXIS_ACQUIRE_GRAB_IN_FLIGHT;
	g_autoptr(GError) error = NULL;
	AxisAcquireHandGrabbed grabbed;
	g_autofree gchar *candidate = q(fx, "SELECT id FROM music_candidate WHERE name LIKE '%s:%%' ORDER BY id DESC LIMIT 1", user);

	memset(&ticks, 0, sizeof(ticks));
	memset(&grabbed, 0, sizeof(grabbed));
	g_assert_true(axis_music_grab_by_hand(fx->music, id, g_ascii_strtoll(candidate, NULL, 10), &ticks, "root", &grabbed, &result,
		&error));
	g_assert_no_error(error);
	assert_fetch(fx, "queued");
}

/* A grab by hand is the person's half, whoever asked; it waits for its turn as
 * any does, and no search follows its end. */
static void
test_hand_grab_half(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };
	gint64 id = copperfen(fx);

	(void)data;
	ready_to_fetch(fx, TRUE);
	offers(fx, &one, 1);
	(void)answered(fx, id, "scheduled");
	used_up(fx, "fetch", 5, FALSE);
	g_free(search(fx, id, "list"));
	by_hand(fx, id, "peer one");
	g_assert_cmpuint(batches(fx), ==, 0);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_fetch WHERE person"), ==, 1);
	go(fx);
	assert_fetch(fx, "sent");
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_use WHERE kind = 'fetch' AND person"), ==, 1);
}

static void
test_hand_grab_no_retry(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };
	gint64 id = copperfen(fx);

	(void)data;
	ready_to_fetch(fx, FALSE);
	offers(fx, &one, 1);
	(void)answered(fx, id, "manual");
	g_free(search(fx, id, "list"));
	by_hand(fx, id, "peer one");
	go(fx);
	fails(fx, "Completed, TimedOut", NULL);
	assert_ended(fx, "peer", "took too long", "in 7 days", 24);
	g_assert_cmpint(queued(fx, id, "retry"), ==, 0);
}

/* The login is lost after the first of three discs: what was sent goes. */
static void
test_fetch_partly_sent(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one", .discs = 3 };
	gint64 id = copperfen(fx);

	(void)data;
	ready_to_fetch(fx, FALSE);
	offers(fx, &one, 1);
	(void)answered(fx, id, "manual");
	take(fx, id, "peer one:");
	fx->slskd->logout_after = 1;
	go(fx);
	g_assert_cmpuint(batches(fx), ==, 1);
	assert_nothing_held(fx);
	/* (Its peer was asked for the first disc.) */
	g_assert_cmpint(uses(fx, "fetch"), ==, 1);
	assert_grab(fx, "not_sent");
	assert_blocked(fx, "");
	g_assert_cmpint(queued(fx, id, "retry"), ==, 1);
	assert_removed(fx);
	/* All three, once it is logged in. */
	fx->slskd->logged_in = TRUE;
	forget_strikes(fx);
	axis_test_slskd_forget_calls(fx->slskd);
	watch(fx, 16);
	take(fx, id, "peer one:");
	go(fx);
	assert_fetch(fx, "sent");
	g_assert_cmpuint(batches(fx), ==, 3);
}

/* Switched off while a folder of several discs is sent: no further batch. */
static gpointer
switch_off_soon(gpointer data)
{
	Fixture *fx = data;

	while (batches(fx) == 0)
		g_usleep(2000);
	axis_test_db_exec(fx->t->db, "UPDATE music_soulseek_source SET stop_kind = 'silent', stopped_at = now()");
	return NULL;
}

static gpointer
stop_when_listed(gpointer data)
{
	Fixture *fx = data;

	while (listings(fx) == 0)
		g_usleep(2000);
	axis_test_db_exec(fx->t->db, "UPDATE music_soulseek_source SET stop_kind = 'silent', stopped_at = now()");
	return NULL;
}

/* A stop between the listing and the folder's batches: none goes out. */
static void
test_stopped_while_listed(Fixture *fx, gconstpointer data)
{
	const Offer part = { .user = "peer one", .to = 9 };
	const Offer all = { .user = "peer one" };
	GThread *thread;

	(void)data;
	ready_to_fetch(fx, FALSE);
	(void)grabbed_from(fx, &part, 1, "manual", "peer one:");
	listing(fx, &all);
	thread = g_thread_new("stop", stop_when_listed, fx);
	go(fx);
	g_thread_join(thread);
	g_assert_cmpuint(listings(fx), ==, 1);
	g_assert_cmpuint(batches(fx), ==, 0);
	assert_fetch(fx, "dropped");
	assert_grab(fx, "not_sent");
	assert_nothing_held(fx);
}

/* slskd says that it failed, and not why: nothing is held against anyone until
 * it answers, or an hour went by. */
static void
test_failure_unread(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };
	AxisDownloadPollReport poll;
	AxisAcquireFollowReport report;
	g_autoptr(GError) error = NULL;
	guint i;

	(void)data;
	ready_to_fetch(fx, FALSE);
	(void)sent_from(fx, &one, 1);
	for (i = 0; i < 2; i++) {
		all_move(fx, "Completed, Rejected", "Banned");
		g_assert_true(axis_downloads_poll_client(fx->downloads, fx->client_id, NULL, &poll, &error));
		fx->slskd->batch_status = 500;
		g_assert_true(axis_music_run_follow(fx->music, &report, &error));
		g_assert_no_error(error);
		assert_grab(fx, "open");
		assert_nothing_held(fx);
		if (i == 1)
			break;
		fx->slskd->batch_status = 0;
		g_assert_true(axis_music_run_follow(fx->music, &report, &error));
		assert_strike(fx, "banned");
		forget_strikes(fx);
		take(fx, number(fx, "SELECT id FROM music_album"), "peer one:");
		go(fx);
	}
	step(fx, 61 * MINUTE);
	g_assert_true(axis_music_run_follow(fx->music, &report, &error));
	assert_nothing_held(fx);
	assert_grab(fx, "failed");
}

/* A person may take the folder of a long queue, and no folder that its turn
 * would refuse. */
static void
test_hand_grab_refused(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one", .queue = 70, .busy = TRUE };
	AxisAcquireHandTicks ticks;
	AxisAcquireHandGrabbed grabbed_one;
	AxisAcquireGrabResult result = AXIS_ACQUIRE_GRAB_IN_FLIGHT;
	g_autoptr(GError) error = NULL;
	gint64 id = copperfen(fx);
	gint64 candidate;

	(void)data;
	ready_to_fetch(fx, FALSE);
	offers(fx, &one, 1);
	(void)answered(fx, id, "manual");
	g_free(search(fx, id, "arrived"));
	axis_test_db_exec(fx->t->db, "INSERT INTO music_soulseek_peer (username, rests_until, why) VALUES ('peer one', now() +"
		" interval '9 hours', 'it is of a test')");
	candidate = number(fx, "SELECT max(id) FROM music_candidate");
	memset(&ticks, 0, sizeof(ticks));
	memset(&grabbed_one, 0, sizeof(grabbed_one));
	g_assert_false(axis_music_grab_by_hand(fx->music, id, candidate, &ticks, "root", &grabbed_one, &result, &error));
	g_assert_nonnull(error);
	g_test_message("%s", error->message);
	g_assert_nonnull(strstr(error->message, "it is of a test"));
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_grab"), ==, 0);
	axis_test_db_exec(fx->t->db, "DELETE FROM music_soulseek_peer");
	by_hand(fx, id, "peer one");
	go(fx);
	assert_fetch(fx, "sent");
}

static void
test_stopped_while_sent(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one", .discs = 3 };
	GThread *thread;

	(void)data;
	ready_to_fetch(fx, FALSE);
	(void)grabbed_from(fx, &one, 1, "manual", "peer one:");
	thread = g_thread_new("off", switch_off_soon, fx);
	go(fx);
	g_thread_join(thread);
	g_assert_cmpuint(batches(fx), ==, 1);
	assert_nothing_held(fx);
	assert_grab(fx, "not_sent");
	assert_removed(fx);
}

/* ── The import, and the removal ────────────────────────────────── */

/* Whether the tools are here; the test is skipped otherwise. */
static gboolean
tools(Fixture *fx)
{
	g_autofree gchar *ffmpeg = g_find_program_in_path("ffmpeg");

	if (fx->ffprobe[0] != NULL && ffmpeg != NULL)
		return TRUE;
	g_test_skip("ffmpeg and ffprobe are needed to make and read audio files");
	return FALSE;
}

/* Songs @from to before @to of silence of @format in @dir, tagged as the album
 * @album. */
static void
make_songs(
	const gchar *dir,
	const gchar *format,
	const gchar *album,
	guint        from,
	guint        to
){
	g_autoptr(GPtrArray) argv = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *err = NULL;
	const gchar *const options[] = { "sh", "tests/tools/make-music-album.sh", "-f", format, "-a", "Bo Sample", "-A", album,
		"-y", "2019", dir };
	gint status = 0;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(options); i++)
		g_ptr_array_add(argv, g_strdup(options[i]));
	for (i = from; i < to; i++)
		g_ptr_array_add(argv, g_strdup_printf("%u:%d:%s", i + 1, (gint)(SONG_MS(i) / 1000), songs[i]));
	g_ptr_array_add(argv, NULL);
	g_assert_true(g_spawn_sync(NULL, (gchar **)argv->pdata, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, &err, &status,
		&error));
	g_assert_no_error(error);
	if (!g_spawn_check_wait_status(status, NULL))
		g_error("make-music-album.sh failed: %s", err);
}

/* The folder of slskd's that the transfer's batch is put into. */
static gchar *
place_of(
	Fixture                     *fx,
	const AxisTestSlskdTransfer *t
){
	guint i;

	for (i = 0; i < fx->slskd->batches->len; i++) {
		const AxisTestSlskdBatch *batch = g_ptr_array_index(fx->slskd->batches, i);

		if (strcmp(batch->id, t->batch) == 0)
			return g_build_filename(fx->folder, batch->destination, NULL);
	}
	g_error("no batch %s", t->batch);
}

/* Every file that is asked for came, as the files of @made, of their own sizes
 * (silence is smaller than what the peer said). */
static void
arrive(
	Fixture     *fx,
	const gchar *made
){
	guint i;

	for (i = 0; i < fx->slskd->transfers->len; i++) {
		AxisTestSlskdTransfer *t = axis_test_slskd_transfer(fx->slskd, i);
		g_autofree gchar *place = NULL;
		g_autofree gchar *from = NULL;
		g_autofree gchar *to = NULL;
		g_autofree gchar *bytes = NULL;
		const gchar *name = strrchr(t->name, '\\') + 1;
		gsize length = 0;
		g_autoptr(GError) error = NULL;

		if (t->batch == NULL || g_str_has_prefix(t->state, "Completed"))
			continue;
		place = place_of(fx, t);
		from = g_build_filename(made, name, NULL);
		to = g_build_filename(place, name, NULL);
		g_assert_true(g_file_get_contents(from, &bytes, &length, &error));
		g_assert_cmpint(g_mkdir_with_parents(place, 0755), ==, 0);
		g_assert_true(g_file_set_contents(to, bytes, (gssize)length, &error));
		g_assert_no_error(error);
		t->size = (gint64)length;
		axis_test_slskd_succeed(fx->slskd, t, FALSE);
	}
}

/* Runs the import of the latest download: "state reason: text". */
static gchar *
import(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	AxisImportReport report;
	gint64 id;
	gchar *said;

	follow(fx);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM download WHERE state = 'completed'"), >, 0);
	id = number(fx, "SELECT coalesce(max(id), 0) FROM import");
	g_assert_cmpint(id, >, 0);
	memset(&report, 0, sizeof(report));
	g_assert_true(axis_import_run(fx->import, id, NULL, &report, &error));
	g_assert_no_error(error);
	said = q(fx, "SELECT state || ' ' || coalesce(reason, '-') || ': ' || coalesce(reason_text, '') FROM import WHERE id = %"
		G_GINT64_FORMAT, id);
	g_test_message("%s", said);
	follow(fx);
	(void)turn(fx);
	return said;
}

/* No folder of a download of Axis's is left at slskd. */
static void
assert_no_folder(Fixture *fx)
{
	g_autofree gchar *own = g_build_filename(fx->folder, "axis-slskd", NULL);
	g_autoptr(GDir) dir = g_dir_open(own, 0, NULL);

	if (dir != NULL)
		g_assert_cmpstr(g_dir_read_name(dir), ==, NULL);
}

static gint64
songs_filed(Fixture *fx)
{
	return number(fx, "SELECT count(*) FROM library_file");
}

/* Filed as every album is, and everything of it gone from slskd. */
static void
test_imported_unchanged(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };
	g_autofree gchar *made = g_build_filename(fx->t->dir, "made", NULL);
	g_autofree gchar *said = NULL;
	AxisTestSlskdTransfer *own;

	(void)data;
	if (!tools(fx))
		return;
	ready_to_fetch(fx, FALSE);
	(void)sent_from(fx, &one, 1);
	own = axis_test_slskd_add_persons(fx->slskd, "peer one", "Music\\Other\\1.flac", "Completed, Succeeded");
	make_songs(made, "flac", "Copperfen Nights", 0, 12);
	arrive(fx, made);
	said = import(fx);
	g_assert_true(g_str_has_prefix(said, "imported"));
	assert_grab(fx, "imported");
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_file"), ==, 12);
	assert_nothing_held(fx);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_fetch WHERE ended_at IS NOT NULL AND cancelled_at IS"
		" NULL"), ==, 1);
	g_assert_false(own->removed);
	axis_test_slskd_lock(fx->slskd);
	own->removed = TRUE;
	axis_test_slskd_unlock(fx->slskd);
	assert_removed(fx);
	assert_no_folder(fx);
}

/* Another album's songs under the names of this one's: the folder's fault, for
 * good, and nothing of its peer's. */
static void
test_refused_at_import(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };
	g_autofree gchar *made = g_build_filename(fx->t->dir, "made", NULL);
	g_autofree gchar *said = NULL;
	gint64 id;

	(void)data;
	if (!tools(fx))
		return;
	ready_to_fetch(fx, FALSE);
	id = sent_from(fx, &one, 1);
	make_songs(made, "mp3", "Copperfen Nights", 0, 12);
	{
		guint i;

		/* (MP3 in files that say FLAC.) */
		for (i = 0; i < 12; i++) {
			g_autofree gchar *from = g_strdup_printf("%s/%02u - %s.mp3", made, i + 1, songs[i]);
			g_autofree gchar *to = g_strdup_printf("%s/%02u - %s.flac", made, i + 1, songs[i]);

			g_assert_cmpint(g_rename(from, to), ==, 0);
		}
	}
	arrive(fx, made);
	said = import(fx);
	g_assert_true(g_str_has_prefix(said, "dismissed refused"));
	assert_grab(fx, "not_imported");
	assert_strike(fx, "folder");
	assert_blocked(fx, "never");
	g_assert_cmpint(rests(fx, "peer one"), ==, -1);
	g_assert_cmpint(queued(fx, id, "retry"), ==, 1);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_file"), ==, 0);
	assert_removed(fx);
	assert_no_folder(fx);
	assert_search(fx, id, "retry", "exhausted");
}

/* The album's mean against the format that its sizes gave. */
static void
test_class_below_grab(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one", .ext = "mp3", .kbps = 247 };
	g_autofree gchar *made = g_build_filename(fx->t->dir, "made", NULL);
	g_autofree gchar *good = g_build_filename(fx->t->dir, "good", NULL);
	g_autofree gchar *said = NULL;
	g_autofree gchar *then = NULL;
	gint64 id = copperfen(fx);

	(void)data;
	if (!tools(fx))
		return;
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET profile_id = (SELECT id FROM music_profile WHERE name ="
		" 'MP3 first')");
	ready_to_fetch(fx, FALSE);
	offers(fx, &one, 1);
	(void)answered(fx, id, "manual");
	take(fx, id, "peer one:");
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_fetch WHERE format = 'mp3_v0'"), ==, 1);
	go(fx);
	make_songs(made, "mp3-160", "Copperfen Nights", 0, 12);
	arrive(fx, made);
	said = import(fx);
	g_assert_nonnull(strstr(said, "Its files are MP3 at 160 kbit/s on average; it was offered as MP3 V0, which it was taken"
		" for. Axis ranks that folder by what its files are from now on, and fetches it again only when it is the best that"
		" the format profile MP3 first takes. Axis filed nothing from it, removes the download from its client with its"
		" files, and searches again."));
	assert_grab(fx, "not_imported");
	assert_problem(fx, "its files were less than it was offered as");
	assert_nothing_held(fx);
	assert_removed(fx);
	assert_no_folder(fx);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_fetch WHERE found_format = 'mp3' AND found_kbps = 160"), ==,
		1);
	/* One song of less, and the album's mean is what it was grabbed for. */
	axis_test_db_exec(fx->t->db, "UPDATE music_soulseek_fetch SET found_format = NULL, found_kbps = NULL");
	take(fx, id, "peer one:");
	go(fx);
	make_songs(good, "mp3-320", "Copperfen Nights", 0, 11);
	make_songs(good, "mp3-160", "Copperfen Nights", 11, 12);
	arrive(fx, good);
	then = import(fx);
	g_assert_true(g_str_has_prefix(then, "imported"));
}

/* Better than its sizes gave is no reason to refuse it, in a format that is not
 * preferred either. */
static void
test_class_above_grab(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one", .ext = "mp3", .kbps = 247 };
	g_autofree gchar *made = g_build_filename(fx->t->dir, "made", NULL);
	g_autofree gchar *said = NULL;
	gint64 id = copperfen(fx);

	(void)data;
	if (!tools(fx))
		return;
	axis_test_db_exec(fx->t->db, "UPDATE music_profile SET preferred = 1 WHERE name = 'MP3 first'");
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET profile_id = (SELECT id FROM music_profile WHERE name ="
		" 'MP3 first')");
	ready_to_fetch(fx, FALSE);
	offers(fx, &one, 1);
	(void)answered(fx, id, "manual");
	take(fx, id, "peer one:");
	go(fx);
	make_songs(made, "mp3-320", "Copperfen Nights", 0, 12);
	arrive(fx, made);
	said = import(fx);
	g_assert_true(g_str_has_prefix(said, "imported"));
}

/* The same files of any other source are filed as they were before. */
static void
test_class_of_others(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one", .ext = "mp3", .kbps = 247 };
	g_autofree gchar *made = g_build_filename(fx->t->dir, "made", NULL);
	g_autofree gchar *said = NULL;
	gint64 id = copperfen(fx);

	(void)data;
	if (!tools(fx))
		return;
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET profile_id = (SELECT id FROM music_profile WHERE name ="
		" 'MP3 first')");
	ready_to_fetch(fx, FALSE);
	offers(fx, &one, 1);
	(void)answered(fx, id, "manual");
	take(fx, id, "peer one:");
	go(fx);
	make_songs(made, "mp3-160", "Copperfen Nights", 0, 12);
	arrive(fx, made);
	axis_test_db_exec(fx->t->db, "UPDATE music_grab SET protocol = 'usenet'");
	axis_test_db_exec(fx->t->db, "UPDATE music_soulseek_fetch SET grab_id = NULL, ended_at = now()");
	said = import(fx);
	g_assert_true(g_str_has_prefix(said, "imported"));
}

/* ── The other kinds of client ──────────────────────────────────── */

/* A release of an indexer's is sent by the search itself, fails as it did, with
 * no end on the blocklist and a search after it, and has nothing of Soulseek's,
 * also while Soulseek is on. */
static void
test_other_kinds_unchanged(Fixture *fx, gconstpointer data)
{
	gint64 id = copperfen(fx);

	(void)data;
	ready_to_fetch(fx, FALSE);
	g_assert_true(axis_books_acquire_info()->sends_later == NULL && axis_books_acquire_info()->claim_waits == NULL &&
		axis_books_acquire_info()->own_failure == NULL && axis_books_acquire_info()->claimed == NULL);
	g_assert_true(axis_movies_acquire_info()->sends_later == NULL && axis_movies_acquire_info()->claim_waits == NULL &&
		axis_movies_acquire_info()->own_failure == NULL);
	g_assert_true(axis_tv_acquire_info()->sends_later == NULL && axis_tv_acquire_info()->claim_waits == NULL &&
		axis_tv_acquire_info()->own_failure == NULL);
	usenet(fx, "FLAC");
	assert_search(fx, id, "manual", "grabbed");
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_grab WHERE protocol = 'usenet' AND download_id IS NOT NULL AND"
		" sent_at IS NOT NULL AND closed_at IS NULL"), ==, 1);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_fetch"), ==, 0);
	axis_test_db_exec(fx->t->db, "UPDATE download SET state = 'failed', message = 'it is of a test'");
	forget_jobs(fx);
	follow(fx);
	assert_grab(fx, "failed");
	assert_blocked(fx, "never");
	assert_strike(fx, "");
	g_assert_cmpint(queued(fx, id, "retry"), ==, 1);
	/* One that was never sent is closed after its ten minutes. */
	axis_test_db_exec(fx->t->db, "DELETE FROM music_blocklist");
	assert_search(fx, id, "manual", "grabbed");
	axis_test_db_exec(fx->t->db, "UPDATE music_grab SET download_id = NULL, sent_at = NULL, created_at = now() - interval '11"
		" minutes' WHERE closed_at IS NULL");
	axis_test_db_exec(fx->t->db, "DELETE FROM download");
	follow(fx);
	assert_grab(fx, "abandoned");
	g_assert_cmpuint(batches(fx), ==, 0);
}

/* Files of no audio at all: nothing of them comes near the library. */
static void
test_other_file_sent(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };
	g_autofree gchar *said = NULL;

	(void)data;
	if (!tools(fx))
		return;
	ready_to_fetch(fx, FALSE);
	(void)sent_from(fx, &one, 1);
	axis_test_slskd_succeed_all(fx->slskd, TRUE);
	said = import(fx);
	g_assert_true(g_str_has_prefix(said, "dismissed refused"));
	assert_grab(fx, "not_imported");
	assert_blocked(fx, "never");
	g_assert_cmpint(songs_filed(fx), ==, 0);
	assert_removed(fx);
	assert_no_folder(fx);
}

/* A link in the download's folder is not followed, by the import or by the
 * removal. */
static void
test_link_in_folder(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };
	g_autofree gchar *made = g_build_filename(fx->t->dir, "made", NULL);
	g_autofree gchar *outside = g_build_filename(fx->disk, "outside", NULL);
	g_autofree gchar *kept = g_build_filename(outside, "13 - Kept.flac", NULL);
	g_autofree gchar *place = NULL;
	g_autofree gchar *to_dir = NULL;
	g_autofree gchar *to_file = NULL;
	g_autofree gchar *said = NULL;

	(void)data;
	if (!tools(fx))
		return;
	ready_to_fetch(fx, FALSE);
	(void)sent_from(fx, &one, 1);
	make_songs(made, "flac", "Copperfen Nights", 0, 12);
	axis_test_storage_mkdir(outside);
	g_assert_true(g_file_set_contents(kept, "a person's own", -1, NULL));
	arrive(fx, made);
	place = place_of(fx, axis_test_slskd_transfer(fx->slskd, 0));
	to_dir = g_build_filename(place, "CD2", NULL);
	to_file = g_build_filename(place, "13 - Kept.flac", NULL);
	g_assert_cmpint(symlink(outside, to_dir), ==, 0);
	g_assert_cmpint(symlink(kept, to_file), ==, 0);
	said = import(fx);
	g_assert_true(g_str_has_prefix(said, "imported"));
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_file"), ==, 12);
	assert_removed(fx);
	assert_no_folder(fx);
	g_assert_true(g_file_test(kept, G_FILE_TEST_IS_REGULAR));
}

/* ── A crash, a restart and a switch at each step ───────────────── */

/* Axis starts again. */
static void
restart_axis(Fixture *fx)
{
	if (fx->first == NULL) {
		fx->first = fx->music;
	} else {
		axis_music_stop(fx->music);
		axis_music_unref(fx->music);
	}
	fx->music = music_new(fx);
	axis_music_set_import(fx->music, fx->import);
	axis_music_soulseek_set_clock(fx->music, fx->ahead);
}

/* slskd restarts during a fetch: its own fault, and History says what slskd may
 * do with the files. */
static void
test_slskd_restart_history(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };
	gint64 id;
	guint i;
	guint own = 0;

	(void)data;
	ready_to_fetch(fx, FALSE);
	id = sent_from(fx, &one, 1);
	axis_test_slskd_restart(fx->slskd);
	axis_test_slskd_login(fx->slskd);
	follow(fx);
	assert_nothing_held(fx);
	/* (Its peer was asked for it.) */
	g_assert_cmpint(uses(fx, "fetch"), ==, 1);
	assert_grab(fx, "failed");
	g_assert_cmpint(queued(fx, id, "retry"), ==, 1);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_event WHERE text LIKE '%slskd restarted during the fetch from peer"
		" one; slskd may fetch these files again by itself, outside Axis''s folder, and Axis leaves them%'"), ==, 1);
	/* slskd's own are left alone. */
	for (i = 0; i < 4; i++)
		follow(fx);
	for (i = 0; i < fx->slskd->transfers->len; i++) {
		const AxisTestSlskdTransfer *t = axis_test_slskd_transfer(fx->slskd, i);

		if (t->batch != NULL) {
			g_assert_true(t->removed);
			continue;
		}
		own++;
		g_assert_false(t->removed);
		g_assert_false(g_str_has_prefix(t->state, "Completed"));
	}
	g_assert_cmpuint(own, ==, 12);
}

/* The job of a queued fetch is lost: the sweep makes it again. */
static void
test_crash_fetch_queued(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };
	g_autoptr(GError) error = NULL;

	(void)data;
	ready_to_fetch(fx, FALSE);
	(void)grabbed_from(fx, &one, 1, "manual", "peer one:");
	forget_jobs(fx);
	restart_axis(fx);
	g_assert_true(axis_music_soulseek_sweep(fx->music, &error));
	g_assert_no_error(error);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM job WHERE kind = '" AXIS_MUSIC_SOULSEEK_KIND "' AND state = 'queued'"),
		==, 1);
	go(fx);
	assert_fetch(fx, "sent");
}

/* A crash between the listing and the batches: the turn is made again, and what
 * the first used stays counted. */
static void
test_crash_listing(Fixture *fx, gconstpointer data)
{
	const Offer part = { .user = "peer one", .to = 9 };
	const Offer all = { .user = "peer one" };

	(void)data;
	ready_to_fetch(fx, FALSE);
	(void)grabbed_from(fx, &part, 1, "manual", "peer one:");
	listing(fx, &all);
	axis_test_db_exec(fx->t->db, "UPDATE music_soulseek_fetch SET state = 'sending'");
	axis_test_db_exec(fx->t->db, "INSERT INTO music_soulseek_use (kind, search_id, album_id, person) SELECT k, x.search_id,"
		" x.album_id, x.person FROM music_soulseek_fetch x, unnest(ARRAY['fetch', 'listing']) k");
	restart_axis(fx);
	go(fx);
	if (batches(fx) == 0)
		go(fx);
	assert_fetch(fx, "sent");
	g_assert_cmpuint(listings(fx), ==, 1);
	g_assert_cmpuint(batches(fx), ==, 1);
	g_assert_cmpint(uses(fx, "fetch"), ==, 2);
	g_assert_cmpint(uses(fx, "listing"), ==, 2);
}

/* A crash once slskd had it: nothing is sent twice, and its limits go on. */
static void
test_crash_during_fetch(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };

	(void)data;
	ready_to_fetch(fx, FALSE);
	(void)sent_from(fx, &one, 1);
	axis_test_db_exec(fx->t->db, "UPDATE music_soulseek_fetch SET state = 'sending', sent_at = NULL");
	restart_axis(fx);
	go(fx);
	assert_fetch(fx, "sent");
	/* The grab not told of its download either. */
	axis_test_db_exec(fx->t->db, "UPDATE music_soulseek_fetch SET state = 'sending', sent_at = NULL");
	axis_test_db_exec(fx->t->db, "UPDATE music_grab SET download_id = NULL, sent_at = NULL");
	restart_axis(fx);
	go(fx);
	assert_fetch(fx, "sent");
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_grab WHERE download_id IS NOT NULL"), ==, 1);
	g_assert_cmpuint(batches(fx), ==, 1);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM download"), ==, 1);
	/* A limit's cancel on record, and Axis died before it was sent. */
	axis_test_db_exec(fx->t->db, "UPDATE music_soulseek_fetch SET ended_at = now(), cancelled_at = now(), cancel_why = 'it is"
		" of a test', problem = 'it is of a test'");
	axis_test_db_exec(fx->t->db, "INSERT INTO music_soulseek_strike (folder_key, username, person, fault, at) SELECT"
		" folder_key, username, person, 'peer', ended_at FROM music_soulseek_fetch");
	restart_axis(fx);
	after(fx, MINUTE);
	assert_grab(fx, "failed");
	assert_blocked(fx, "in 7 days");
	assert_removed(fx);
}

/* slskd does not answer the removal: it is asked again, until it is done. */
static void
test_crash_during_removal(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };
	guint i;

	(void)data;
	ready_to_fetch(fx, FALSE);
	(void)sent_from(fx, &one, 1);
	fx->slskd->cancel_reads = 1000;
	all_move(fx, "Queued, Remotely", NULL);
	after(fx, 121 * MINUTE);
	assert_grab(fx, "failed");
	g_free(q(fx, "SELECT removal || ': ' || coalesce(removal_text, '') FROM music_grab"));
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_grab WHERE removal IN ('pending', 'failed')"), ==, 1);
	axis_test_slskd_lock(fx->slskd);
	for (i = 0; i < fx->slskd->transfers->len; i++) {
		AxisTestSlskdTransfer *t = axis_test_slskd_transfer(fx->slskd, i);

		g_assert_false(t->removed);
		t->cancelling = 1;
	}
	axis_test_slskd_unlock(fx->slskd);
	restart_axis(fx);
	assert_removed(fx);
}

/* A fetch in flight is followed to its end while the source is stopped or
 * switched off, and no other begins. */
static void
in_flight(
	Fixture  *fx,
	gboolean  stop
){
	const Offer one = { .user = "peer one" };

	ready_to_fetch(fx, FALSE);
	(void)sent_from(fx, &one, 1);
	if (stop)
		axis_test_db_exec(fx->t->db, "UPDATE music_soulseek_source SET stop_kind = 'silent', stopped_at = now()");
	else
		set(fx, AXIS_MUSIC_SETTING_SOULSEEK, "false");
	all_move(fx, "InProgress", NULL);
	after(fx, MINUTE);
	assert_grab(fx, "open");
	/* (And held to its limits.) */
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_fetch WHERE next_at IS NOT NULL"), ==, 1);
	axis_test_slskd_succeed_all(fx->slskd, TRUE);
	after(fx, MINUTE);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM download WHERE state = 'completed'"), ==, 1);
	assert_grab(fx, "open");
	assert_nothing_held(fx);
	g_assert_cmpuint(batches(fx), ==, 1);
	g_assert_cmpuint(posts(fx), ==, 1);
}

static void
test_stopped_mid_fetch(Fixture *fx, gconstpointer data)
{
	(void)data;
	in_flight(fx, TRUE);
}

static void
test_switched_off_mid_fetch(Fixture *fx, gconstpointer data)
{
	(void)data;
	in_flight(fx, FALSE);
}

/* The album removed: its transfers go, and what was used and held stays. */
static void
test_album_removed(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };
	g_autoptr(GError) error = NULL;
	gint64 id;
	guint i;

	(void)data;
	ready_to_fetch(fx, FALSE);
	id = sent_from(fx, &one, 1);
	axis_test_db_exec(fx->t->db, "INSERT INTO music_soulseek_strike (album_id, folder_key, username, person, fault) SELECT id,"
		" 'soulseek:' || repeat('c', 64), 'peer one', true, 'peer' FROM music_album");
	g_assert_true(axis_music_remove(fx->music, id, "root", &error));
	g_assert_no_error(error);
	for (i = 0; i < 3; i++)
		after(fx, MINUTE);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_fetch WHERE ended_at IS NOT NULL AND album_id IS NULL"
		" AND cancelled_at IS NOT NULL"), ==, 1);
	assert_problem(fx, "the album was removed");
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_strike"), ==, 1);
	g_assert_cmpint(uses(fx, "fetch"), ==, 1);
	g_assert_cmpint(uses(fx, "search"), ==, 1);
	assert_removed(fx);
	assert_no_folder(fx);
	/* One that waited goes too. */
	id = copperfen(fx);
	(void)answered(fx, id, "manual");
	take(fx, id, "peer one:");
	g_assert_true(axis_music_remove(fx->music, id, "root", &error));
	g_assert_no_error(error);
	go(fx);
	assert_fetch(fx, "dropped");
	g_assert_cmpuint(batches(fx), ==, 1);
}

/* The client switched off: what waits is dropped, and what is there followed. */
static void
test_client_switched_off(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };
	gint64 id;

	(void)data;
	ready_to_fetch(fx, FALSE);
	id = sent_from(fx, &one, 1);
	axis_test_db_exec(fx->t->db, "UPDATE download_client SET enabled = false");
	after(fx, MINUTE);
	assert_grab(fx, "open");
	axis_test_db_exec(fx->t->db, "UPDATE download_client SET enabled = true");
	fails(fx, "Completed, Cancelled", NULL);
	assert_grab(fx, "failed");
	take(fx, id, "peer one:");
	axis_test_db_exec(fx->t->db, "UPDATE download_client SET enabled = false");
	go(fx);
	assert_fetch(fx, "dropped");
	assert_grab(fx, "not_sent");
	g_assert_cmpuint(batches(fx), ==, 1);
}

/* Music switched off: nothing of it runs, and the sweep goes on with what was
 * left once it is on again. */
static void
test_module_off(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };
	g_autoptr(GError) error = NULL;

	(void)data;
	ready_to_fetch(fx, FALSE);
	(void)grabbed_from(fx, &one, 1, "manual", "peer one:");
	g_assert_true(axis_module_registry_set_enabled(fx->registry, AXIS_MUSIC_MODULE_ID, FALSE, &error));
	g_assert_no_error(error);
	forget_jobs(fx);
	assert_fetch(fx, "queued");
	g_assert_true(axis_module_registry_set_enabled(fx->registry, AXIS_MUSIC_MODULE_ID, TRUE, &error));
	g_assert_true(axis_music_soulseek_sweep(fx->music, &error));
	g_assert_no_error(error);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM job WHERE kind = '" AXIS_MUSIC_SOULSEEK_KIND "' AND state = 'queued'"),
		==, 1);
	go(fx);
	assert_fetch(fx, "sent");
}

/* ── What is no one's fault, and what the files are ─────────────── */

/* A stop while Axis waits after slskd's 429 to a batch: it is not posted again. */
static void
test_busy_stopped(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };
	GThread *thread;

	(void)data;
	ready_to_fetch(fx, FALSE);
	(void)grabbed_from(fx, &one, 1, "manual", "peer one:");
	axis_test_slskd_plan(fx->slskd, 429, -2, NULL);
	thread = g_thread_new("off", switch_off_soon, fx);
	go(fx);
	g_thread_join(thread);
	g_test_message("batches posted: %u", batches(fx));
	g_assert_cmpuint(batches(fx), ==, 1);
}

/* The source's last request is that of the latest fetch that was counted. */
static void
assert_no_request_since(Fixture *fx)
{
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_source s WHERE s.last_request_at = (SELECT at FROM"
		" music_soulseek_use WHERE kind IN ('fetch', 'search') AND made ORDER BY id DESC LIMIT 1)"), ==, 1);
}

static gpointer
log_out_soon(gpointer data)
{
	Fixture *fx = data;

	while (batches(fx) == 0)
		g_usleep(2000);
	axis_test_slskd_lock(fx->slskd);
	fx->slskd->logged_in = FALSE;
	axis_test_slskd_unlock(fx->slskd);
	return NULL;
}

static gpointer
unconfirm_soon(gpointer data)
{
	Fixture *fx = data;

	while (batches(fx) == 0)
		g_usleep(2000);
	axis_test_db_exec(fx->t->db, "UPDATE music_soulseek_source SET account_confirmed_address = 'another'");
	return NULL;
}

/* Every other check is made again too before a folder that slskd was too busy
 * for is sent again: the login, which it waits for, and the account. */
static void
test_busy_checked_again(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };
	GThread *thread;

	(void)data;
	ready_to_fetch(fx, FALSE);
	(void)grabbed_from(fx, &one, 1, "manual", "peer one:");
	axis_test_slskd_plan(fx->slskd, 429, -2, NULL);
	thread = g_thread_new("out", log_out_soon, fx);
	go(fx);
	g_thread_join(thread);
	g_assert_cmpuint(batches(fx), ==, 1);
	assert_fetch(fx, "queued logged_out");
	assert_grab(fx, "open");
	assert_nothing_held(fx);
	fx->slskd->logged_in = TRUE;
	axis_test_slskd_forget_calls(fx->slskd);
	axis_test_slskd_plan(fx->slskd, 429, -2, NULL);
	thread = g_thread_new("account", unconfirm_soon, fx);
	go(fx);
	g_thread_join(thread);
	g_assert_cmpuint(batches(fx), ==, 1);
	assert_fetch(fx, "dropped");
	assert_problem(fx, "no one has confirmed the Soulseek account");
	assert_nothing_held(fx);
	g_assert_cmpint(uses(fx, "fetch"), ==, 0);
	assert_no_request_since(fx);
}

/* slskd busy three times at the batch: no failure, nothing is counted, and the
 * fetch waits a quarter of an hour, when it is sent. */
static void
test_busy_no_failure(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };
	guint i;

	(void)data;
	ready_to_fetch(fx, FALSE);
	(void)grabbed_from(fx, &one, 1, "manual", "peer one:");
	for (i = 0; i < 3; i++)
		axis_test_slskd_plan(fx->slskd, 429, -2, NULL);
	go(fx);
	g_free(problem_of(fx));
	g_assert_cmpint(uses(fx, "fetch"), ==, 0);
	assert_nothing_held(fx);
	assert_fetch(fx, "queued busy");
	assert_grab(fx, "open");
	assert_no_request_since(fx);
	g_assert_cmpint(number(fx, "SELECT fetch_failures FROM music_soulseek_source"), ==, 0);
	step(fx, 13 * MINUTE);
	(void)turn(fx);
	g_assert_cmpuint(batches(fx), ==, 3);
	assert_fetch(fx, "queued busy");
	step(fx, MINUTE);
	go(fx);
	g_assert_cmpuint(batches(fx), ==, 4);
	assert_fetch(fx, "sent");
	g_assert_cmpint(uses(fx, "fetch"), ==, 1);
	/* (The record of the first try is not taken for the download.) */
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_grab g JOIN download d ON d.id = g.download_id WHERE d.state ="
		" 'queued'"), ==, 1);
}

/* slskd busy at four turns: the one grab waits, and the schedule goes on with the
 * album. */
static void
test_busy_album(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };
	guint i;
	guint k;

	(void)data;
	ready_to_fetch(fx, TRUE);
	(void)grabbed_from(fx, &one, 1, "scheduled", "peer one:");
	for (i = 0; i < 4; i++) {
		for (k = 0; k < 3; k++)
			axis_test_slskd_plan(fx->slskd, 429, -2, NULL);
		step(fx, 15 * MINUTE);
		(void)turn(fx);
		assert_fetch(fx, "queued busy");
	}
	assert_nothing_held(fx);
	g_assert_cmpuint(batches(fx), ==, 12);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_grab"), ==, 1);
	step(fx, 15 * MINUTE);
	(void)turn(fx);
	assert_fetch(fx, "sent");
	g_assert_cmpint(uses(fx, "fetch"), ==, 1);
}

/* A peer that is offline takes one of the day's listings: when they are used,
 * nobody is asked for anything. */
static void
test_offline_budget(Fixture *fx, gconstpointer data)
{
	const Offer peers[] = { { .user = "peer one", .speed = 9 }, { .user = "peer two", .speed = 8 }, { .user = "peer three",
		.speed = 7 } };
	gint64 id = copperfen(fx);

	(void)data;
	ready_to_fetch(fx, FALSE);
	offers(fx, peers, G_N_ELEMENTS(peers));
	(void)answered(fx, id, "manual");
	used_up(fx, "listing", 29, TRUE);
	take(fx, id, "peer one:");
	axis_test_slskd_plan(fx->slskd, 404, -2, NULL);
	go(fx);
	g_assert_cmpint(uses(fx, "listing"), ==, 30);
	g_assert_cmpuint(batches(fx), ==, 1);
	assert_search(fx, id, "retry", "none_acceptable");
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_grab"), ==, 1);
	/* One that waits already is dropped, and asks nobody. */
	axis_test_db_exec(fx->t->db, "DELETE FROM music_soulseek_use WHERE id = (SELECT max(id) FROM music_soulseek_use)");
	take(fx, id, "peer two:");
	used_up(fx, "listing", 1, TRUE);
	go(fx);
	assert_fetch(fx, "dropped");
	g_assert_cmpuint(batches(fx), ==, 1);
	assert_nothing_held(fx);
	/* The next day is another. */
	keep_longer(fx);
	step(fx, DAY);
	(void)turn(fx);
	take(fx, id, "peer one:");
}

/* A path mapping that leads nowhere is Axis's own: nothing is held, and the folder
 * waits. */
static void
test_setup(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };
	gint64 id = copperfen(fx);
	guint i;

	(void)data;
	ready(fx, TRUE);
	offers(fx, &one, 1);
	(void)answered(fx, id, "scheduled");
	take(fx, id, "peer one:");
	go(fx);
	assert_fetch(fx, "queued setup");
	assert_grab(fx, "open");
	assert_nothing_held(fx);
	g_assert_cmpint(uses(fx, "fetch"), ==, 0);
	assert_no_request_since(fx);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM download_client WHERE state = 'refused' AND state_message LIKE 'Set up"
		" so that it cannot take%'"), ==, 1);
	/* One look at the folder an hour, and the next album is not grabbed for it. */
	for (i = 0; i < 29; i++) {
		step(fx, 2 * MINUTE);
		(void)turn(fx);
	}
	assert_fetch(fx, "queued setup");
	g_assert_cmpint(number(fx, "SELECT count(*) FROM download"), ==, 0);
	g_assert_cmpint(number(fx, "SELECT last_value FROM download_id_seq"), ==, 1);
	step(fx, 3 * MINUTE);
	(void)turn(fx);
	g_assert_cmpint(number(fx, "SELECT last_value FROM download_id_seq"), ==, 2);
	/* (A try of which slskd had nothing leaves no record of a download.) */
	g_assert_cmpint(number(fx, "SELECT count(*) FROM download"), ==, 0);
	axis_test_db_exec(fx->t->db, "UPDATE music_grab SET closed_at = now(), close_reason = 'not_sent'");
	(void)turn(fx);
	assert_search(fx, id, "retry", "no_client");
	/* (Also after a look at the client that only asks for its version.) */
	axis_test_db_exec(fx->t->db, "UPDATE download_client SET state = 'ok', state_message = NULL, not_working_since = NULL");
	assert_search(fx, id, "retry", "none_acceptable");
	g_assert_cmpuint(batches(fx), ==, 0);
	/* Set up as it should be, and the account confirmed again: at once. */
	axis_test_db_exec(fx->t->db, "DELETE FROM music_soulseek_fetch");
	axis_test_db_exec(fx->t->db, "DELETE FROM music_grab");
	ready_to_fetch(fx, TRUE);
	take(fx, id, "peer one:");
	go(fx);
	assert_fetch(fx, "sent");
}

/* The folder of @user fails at slskd, in no one else's fault. */
static void
slskd_fails(
	Fixture     *fx,
	gint64       id,
	const gchar *user
){
	take(fx, id, user);
	axis_test_slskd_plan(fx->slskd, 207, 4, "Disk full");
	go(fx);
	assert_grab(fx, "not_sent");
}

/* slskd fails one fetch after the other: nobody is held for it, and it is asked
 * once an hour, until one comes to where its peer has a say. */
static void
test_slskd_failing(Fixture *fx, gconstpointer data)
{
	const Offer peers[] = { { .user = "peer one", .speed = 9 }, { .user = "peer two", .speed = 8 }, { .user = "peer three",
		.speed = 7 } };
	gint64 id = copperfen(fx);

	(void)data;
	ready_to_fetch(fx, TRUE);
	offers(fx, peers, G_N_ELEMENTS(peers));
	(void)answered(fx, id, "scheduled");
	slskd_fails(fx, id, "peer one:");
	slskd_fails(fx, id, "peer one:");
	/* (A folder that it failed twice is passed over for a day.) */
	slskd_fails(fx, id, "peer two:");
	assert_nothing_held(fx);
	/* (Each had files of it queued: they are of the day's fetches.) */
	g_assert_cmpint(uses(fx, "fetch"), ==, 3);
	g_assert_cmpuint(batches(fx), ==, 3);
	assert_search(fx, id, "retry", "none_acceptable");
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_grab WHERE closed_at IS NULL"), ==, 0);
	step(fx, 58 * MINUTE);
	assert_search(fx, id, "retry", "none_acceptable");
	step(fx, 3 * MINUTE);
	(void)turn(fx);
	slskd_fails(fx, id, "peer two:");
	assert_search(fx, id, "retry", "none_acceptable");
	g_assert_cmpuint(batches(fx), ==, 4);
	step(fx, 61 * MINUTE);
	(void)turn(fx);
	take(fx, id, "peer three:");
	go(fx);
	fails(fx, "Completed, TimedOut", NULL);
	assert_strike(fx, "peer");
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_source WHERE fetch_failures = 0 AND fetch_failing_until"
		" IS NULL"), ==, 1);
	/* A day after its failures the first is taken again. */
	keep_longer(fx);
	step(fx, DAY);
	(void)turn(fx);
	take(fx, id, "peer one:");
}

/* The album removed while its finished download waits for the import. */
static void
test_removed_when_done(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };
	g_autoptr(GError) error = NULL;
	gint64 id;
	guint i;

	(void)data;
	ready_to_fetch(fx, FALSE);
	id = sent_from(fx, &one, 1);
	axis_test_slskd_succeed_all(fx->slskd, TRUE);
	follow(fx);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM download WHERE state = 'completed'"), ==, 1);
	g_assert_true(axis_music_remove(fx->music, id, "root", &error));
	g_assert_no_error(error);
	for (i = 0; i < 5; i++)
		after(fx, MINUTE);
	assert_removed(fx);
	assert_no_folder(fx);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM import WHERE state IN ('waiting', 'running', 'blocked')"), ==, 0);
}

/* One that a person gave another album is that album's. */
static void
test_removed_and_assigned(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };
	g_autoptr(GError) error = NULL;
	gint64 id;
	guint i;

	(void)data;
	ready_to_fetch(fx, FALSE);
	id = sent_from(fx, &one, 1);
	axis_test_slskd_succeed_all(fx->slskd, TRUE);
	follow(fx);
	g_assert_true(axis_music_remove(fx->music, id, "root", &error));
	g_assert_no_error(error);
	(void)album(fx);
	axis_test_db_exec(fx->t->db, "UPDATE import SET owner_id = (SELECT max(id) FROM music_album)");
	for (i = 0; i < 3; i++)
		after(fx, MINUTE);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM download WHERE state = 'completed'"), ==, 1);
	g_assert_false(axis_test_slskd_transfer(fx->slskd, 0)->removed);
}

/* Each file's claim of its depth, in the answer as it stands. */
static void
claim_depth(
	Fixture *fx,
	guint    depth
){
	g_auto(GStrv) parts = g_strsplit(fx->slskd->search_answers, "\"size\":", -1);
	g_autofree gchar *with = g_strdup_printf("\"bitDepth\":%u,\"size\":", depth);
	g_autofree gchar *json = g_strjoinv(with, parts);

	axis_test_slskd_set(&fx->slskd->search_answers, json);
}

/* A peer claims a format that the profile prefers, and sends the lesser one
 * that it takes: it is not filed in the place of the other. */
static void
claimed_format(
	Fixture     *fx,
	const Offer *o,
	guint        depth,
	const gchar *formats,
	const gchar *as,
	const gchar *made_as
){
	g_autofree gchar *made = g_build_filename(fx->t->dir, "made", NULL);
	g_autofree gchar *said = NULL;
	g_autofree gchar *sql = g_strdup_printf("UPDATE music_profile SET formats = ARRAY[%s], preferred = 1, kept_as ="
		" ARRAY['fetched', 'fetched'], wait_days = 7 WHERE name = 'Lossless'", formats);
	g_autofree gchar *grabbed_as = NULL;
	g_autofree gchar *then = NULL;
	gint64 id = copperfen(fx);

	if (!tools(fx))
		return;
	axis_test_db_exec(fx->t->db, sql);
	ready_to_fetch(fx, FALSE);
	offers(fx, o, 1);
	claim_depth(fx, depth);
	(void)answered(fx, id, "manual");
	take(fx, id, "peer one:");
	grabbed_as = q(fx, "SELECT format FROM music_soulseek_fetch");
	g_assert_cmpstr(grabbed_as, ==, as);
	go(fx);
	make_songs(made, made_as, "Copperfen Nights", 0, 12);
	arrive(fx, made);
	said = import(fx);
	g_assert_nonnull(strstr(said, "which it was taken for. Axis ranks that folder by what its files are"));
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_file"), ==, 0);
	assert_nothing_held(fx);
	assert_search(fx, id, "retry", "waiting");
	/* Once the wait for the preferred one is over, the profile takes what it is. */
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET waiting_since = now() - interval '8 days'");
	take(fx, id, "peer one:");
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_fetch x WHERE x.format = (SELECT o.found_format FROM"
		" music_soulseek_fetch o WHERE o.found_format IS NOT NULL) AND x.found_format IS NULL"), ==, 1);
	go(fx);
	arrive(fx, made);
	then = import(fx);
	g_assert_true(g_str_has_prefix(then, "imported"));
}

static void
test_claims_24(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };

	(void)data;
	claimed_format(fx, &one, 24, "'FLAC 24-bit', 'FLAC'", "flac_24_bit", "flac");
}

static void
test_claims_alac(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one", .ext = "m4a", .kbps = 330 };

	(void)data;
	claimed_format(fx, &one, 16, "'ALAC', 'AAC'", "alac", "m4a-256");
}

/* The same lesser files of an indexer's release are filed, as they were before:
 * what a name says is not held to there. */
static void
test_claims_of_others(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };
	g_autofree gchar *made = g_build_filename(fx->t->dir, "made", NULL);
	g_autofree gchar *said = NULL;
	gint64 id = copperfen(fx);

	(void)data;
	if (!tools(fx))
		return;
	axis_test_db_exec(fx->t->db, "UPDATE music_profile SET formats = ARRAY['FLAC 24-bit', 'FLAC'], preferred = 1, kept_as ="
		" ARRAY['fetched', 'fetched'], wait_days = 7 WHERE name = 'Lossless'");
	ready_to_fetch(fx, FALSE);
	offers(fx, &one, 1);
	claim_depth(fx, 24);
	(void)answered(fx, id, "manual");
	take(fx, id, "peer one:");
	go(fx);
	make_songs(made, "flac", "Copperfen Nights", 0, 12);
	arrive(fx, made);
	axis_test_db_exec(fx->t->db, "UPDATE music_grab SET protocol = 'usenet'");
	said = import(fx);
	g_assert_true(g_str_has_prefix(said, "imported"));
}

/* A folder of a format that the profile takes and does not prefer, and that is of
 * a lower one of those: another may be better, which the search finds or not. */
static void
test_class_not_preferred(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one", .ext = "mp3", .kbps = 247 };
	g_autofree gchar *made = g_build_filename(fx->t->dir, "made", NULL);
	g_autofree gchar *said = NULL;
	g_autofree gchar *then = NULL;
	gint64 id = copperfen(fx);

	(void)data;
	if (!tools(fx))
		return;
	axis_test_db_exec(fx->t->db, "UPDATE music_profile SET formats = ARRAY['MP3 320', 'MP3 V0', 'MP3 V2'], preferred = 1,"
		" kept_as = ARRAY['fetched', 'fetched', 'fetched'], wait_days = 0 WHERE name = 'MP3 first'");
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET profile_id = (SELECT id FROM music_profile WHERE name ="
		" 'MP3 first')");
	ready_to_fetch(fx, FALSE);
	offers(fx, &one, 1);
	(void)answered(fx, id, "manual");
	take(fx, id, "peer one:");
	go(fx);
	make_songs(made, "mp3-160", "Copperfen Nights", 0, 12);
	arrive(fx, made);
	said = import(fx);
	g_assert_true(g_str_has_prefix(said, "dismissed refused"));
	assert_nothing_held(fx);
	take(fx, id, "peer one:");
	go(fx);
	arrive(fx, made);
	then = import(fx);
	g_assert_true(g_str_has_prefix(then, "imported"));
}

/* The album's grab is closed between two discs: the next is not sent. */
static gpointer
close_soon(gpointer data)
{
	Fixture *fx = data;

	while (batches(fx) == 0)
		g_usleep(2000);
	axis_test_db_exec(fx->t->db, "UPDATE music_grab SET closed_at = now(), close_reason = 'removed', close_text = 'it is of a"
		" test'");
	return NULL;
}

static void
test_closed_while_sent(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one", .discs = 3 };
	GThread *thread;

	(void)data;
	ready_to_fetch(fx, FALSE);
	(void)grabbed_from(fx, &one, 1, "manual", "peer one:");
	thread = g_thread_new("close", close_soon, fx);
	go(fx);
	g_thread_join(thread);
	g_assert_cmpuint(batches(fx), ==, 1);
	/* (What was not asked for is not on record as a request.) */
	assert_no_request_since(fx);
	(void)turn(fx);
	assert_removed(fx);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_fetch WHERE ended_at IS NULL"), ==, 0);
}

/* The listing gives another format than the folder was grabbed for. */
static void
test_listing_other_format(Fixture *fx, gconstpointer data)
{
	const Offer part = { .user = "peer one", .to = 9, .ext = "mp3", .kbps = 320 };
	const Offer all = { .user = "peer one", .ext = "mp3", .kbps = 200 };
	gint64 id = copperfen(fx);

	(void)data;
	axis_test_db_exec(fx->t->db, "UPDATE music_profile SET preferred = 3 WHERE name = 'MP3 for players'");
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET profile_id = (SELECT id FROM music_profile WHERE name ="
		" 'MP3 for players')");
	ready_to_fetch(fx, FALSE);
	offers(fx, &part, 1);
	(void)answered(fx, id, "manual");
	take(fx, id, "peer one:");
	listing(fx, &all);
	go(fx);
	assert_fetch(fx, "dropped");
	assert_problem(fx, "with every song it is");
	g_assert_cmpuint(batches(fx), ==, 0);
}

/* slskd restarts twice: the schedule goes on with the album.  (After a restart
 * slskd asks for the files again by itself, and Axis's next try of the same
 * folder is answered "already in progress", a second strike.) */
static void
test_restarts_album(Fixture *fx, gconstpointer data)
{
	const Offer peers[] = { { .user = "peer one", .speed = 9 }, { .user = "peer two", .speed = 8 }, { .user = "peer three",
		.speed = 7 }, { .user = "peer four", .speed = 6 } };
	gint64 id = copperfen(fx);
	guint restarts = 0;
	guint i;

	(void)data;
	ready_to_fetch(fx, TRUE);
	offers(fx, peers, G_N_ELEMENTS(peers));
	(void)answered(fx, id, "scheduled");
	for (i = 0; i < 3; i++) {
		g_autofree gchar *state = NULL;

		assert_search(fx, id, "arrived", "grabbed");
		forget_jobs(fx);
		go(fx);
		state = q(fx, "SELECT state FROM music_soulseek_fetch ORDER BY id DESC LIMIT 1");
		if (strcmp(state, "sent") == 0) {
			restarts++;
			axis_test_slskd_restart(fx->slskd);
			axis_test_slskd_login(fx->slskd);
			follow(fx);
		}
		step(fx, 11 * MINUTE);
		(void)turn(fx);
	}
	g_test_message("restarts: %u, strikes: %" G_GINT64_FORMAT, restarts, number(fx, "SELECT count(*) FROM"
		" music_soulseek_strike WHERE fault IN ('slskd', 'no_one')"));
	g_free(releases(fx));
	assert_search(fx, id, "retry", "grabbed");
}

/* A folder of @kbps by its sizes, whose files are MP3 at 160 kbit/s, for the
 * built-in profile "MP3 for players", which prefers MP3 320, V0 and V2 alike. */
static void
players(
	Fixture *fx,
	guint    kbps
){
	const Offer one = { .user = "peer one", .ext = "mp3", .kbps = kbps };
	g_autofree gchar *made = g_build_filename(fx->t->dir, "made", NULL);
	g_autofree gchar *said = NULL;
	g_autofree gchar *grabbed_as = NULL;
	gint64 id = copperfen(fx);

	if (!tools(fx))
		return;
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_profile WHERE name = 'MP3 for players' AND formats[3] = 'MP3 V2'"
		" AND preferred = 3"), ==, 1);
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET profile_id = (SELECT id FROM music_profile WHERE name ="
		" 'MP3 for players')");
	ready_to_fetch(fx, FALSE);
	offers(fx, &one, 1);
	(void)answered(fx, id, "manual");
	take(fx, id, "peer one:");
	grabbed_as = q(fx, "SELECT format FROM music_soulseek_fetch");
	g_test_message("grabbed as %s", grabbed_as);
	go(fx);
	make_songs(made, "mp3-160", "Copperfen Nights", 0, 12);
	arrive(fx, made);
	/* (Also while the profile would wait for one that it prefers: this is one.) */
	axis_test_db_exec(fx->t->db, "UPDATE music_profile SET wait_days = 7 WHERE name = 'MP3 for players'");
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET waiting_since = now()");
	if (kbps > 200) {
		/* Taken for a better one of them: at once again, as what it is. */
		g_autofree gchar *first = import(fx);

		g_assert_true(g_str_has_prefix(first, "dismissed refused"));
		assert_nothing_held(fx);
		take(fx, id, "peer one:");
		go(fx);
		arrive(fx, made);
	}
	said = import(fx);
	g_assert_true(g_str_has_prefix(said, "imported"));
}

static void
test_players_as_offered(Fixture *fx, gconstpointer data)
{
	(void)data;
	players(fx, 165);
}

static void
test_players_sizes_of_v0(Fixture *fx, gconstpointer data)
{
	(void)data;
	players(fx, 247);
}

/* The songs of Copperfen Nights in three discs' folders, each with its own
 * listing: each is one of the day's listings, and together one of the answer's. */
static void
test_listing_discs(Fixture *fx, gconstpointer data)
{
	const Offer part = { .user = "peer one", .discs = 3, .to = 9 };
	const Offer all = { .user = "peer one" };
	g_autoptr(GString) json = g_string_new("[");
	gint64 id = copperfen(fx);
	guint i;

	(void)data;
	ready_to_fetch(fx, FALSE);
	offers(fx, &part, 1);
	(void)answered(fx, id, "manual");
	for (i = 0; i < 3; i++) {
		g_string_append_printf(json, "%s{\"name\":\"Music\\\\Copperfen Nights\\\\CD%u\",\"files\":[", i > 0 ? "," : "", i + 1);
		offer_files(json, &all, i * 4, i * 4 + 4, FALSE);
		g_string_append(json, "]}");
	}
	g_string_append_c(json, ']');
	axis_test_slskd_set(&fx->slskd->folder_answer, json->str);
	/* Two listings are left, and it has three discs. */
	used_up(fx, "listing", 28, TRUE);
	assert_search(fx, id, "arrived", "none_acceptable");
	axis_test_db_exec(fx->t->db, "DELETE FROM music_soulseek_use WHERE id = (SELECT max(id) FROM music_soulseek_use)");
	take(fx, id, "peer one:");
	used_up(fx, "listing", 1, TRUE);
	go(fx);
	assert_fetch(fx, "dropped");
	assert_problem(fx, "too few of the day's listings are left");
	g_assert_cmpuint(listings(fx), ==, 0);
	axis_test_db_exec(fx->t->db, "DELETE FROM music_soulseek_use WHERE kind = 'listing'");
	take(fx, id, "peer one:");
	go(fx);
	assert_fetch(fx, "sent");
	g_assert_cmpuint(listings(fx), ==, 3);
	g_assert_cmpint(uses(fx, "listing"), ==, 3);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_use WHERE kind = 'listing' AND search_id IS NOT NULL"),
		==, 1);
}

/* A person's search of an album with a kept answer waits for no second
 * connection while it holds one. */
static void
test_ask_one_connection(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };
	AxisDbPool *pool = axis_downloads_get_pool(fx->downloads);
	guint n = axis_db_pool_get_size(pool) - 1;
	g_autofree AxisDbConn **held = g_new0(AxisDbConn *, n);
	AxisMusicSoulseekAsked asked;
	g_autoptr(GError) error = NULL;
	gint64 id = copperfen(fx);
	gboolean ok;
	guint i;

	(void)data;
	ready_to_fetch(fx, FALSE);
	offers(fx, &one, 1);
	(void)answered(fx, id, "manual");
	for (i = 0; i < n; i++) {
		held[i] = axis_db_pool_acquire(pool, &error);
		g_assert_no_error(error);
	}
	ok = axis_music_soulseek_ask(fx->music, id, "Bo Sample", "Copperfen Nights", "manual", NULL, FALSE, &asked, &error);
	for (i = 0; i < n; i++)
		axis_db_pool_release(pool, held[i]);
	g_assert_no_error(error);
	g_assert_true(ok);
	g_assert_nonnull(strstr(asked.not_asked, "has a folder of a preferred format"));
	axis_music_soulseek_asked_clear(&asked);
}


/* ── What slskd refuses, and what a folder is found to be ───────── */

/* slskd refuses every request of Axis's (400), as after a change of its API:
 * the folders of an answer are not gone through one after the other, each on
 * the blocklist for good. */
static void
test_refused_all(Fixture *fx, gconstpointer data)
{
	const Offer peers[] = { { .user = "peer a", .speed = 9 }, { .user = "peer b", .speed = 8 }, { .user = "peer c", .speed = 7 },
		{ .user = "peer d", .speed = 6 }, { .user = "peer e", .speed = 5 }, { .user = "peer f", .speed = 4 } };
	gint64 id = copperfen(fx);
	guint i;

	(void)data;
	/* (slskd's 400 is a warning.) */
	g_log_set_always_fatal(G_LOG_FATAL_MASK);
	ready_to_fetch(fx, TRUE);
	offers(fx, peers, G_N_ELEMENTS(peers));
	(void)answered(fx, id, "scheduled");
	for (i = 0; i < G_N_ELEMENTS(peers); i++) {
		g_autofree gchar *is = search(fx, id, i == 0 ? "arrived" : "retry");

		if (strcmp(is, "grabbed") != 0)
			break;
		forget_jobs(fx);
		axis_test_slskd_plan(fx->slskd, 400, -2, "The request is not valid");
		go(fx);
	}
	g_test_message("batches %u, for good on the blocklist %" G_GINT64_FORMAT ", fetches counted %" G_GINT64_FORMAT
		", failures of slskd %" G_GINT64_FORMAT, batches(fx),
		number(fx, "SELECT count(*) FROM music_blocklist WHERE expires_at IS NULL"), uses(fx, "fetch"),
		number(fx, "SELECT fetch_failures FROM music_soulseek_source"));
	g_assert_cmpuint(batches(fx), ==, 3);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_blocklist WHERE reason = 'refused' AND expires_at BETWEEN now() +"
		" interval '6 days 23 hours' AND now() + interval '7 days 1 hour'"), ==, 3);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_blocklist"), ==, 3);
	assert_strike(fx, "");
	g_assert_cmpint(uses(fx, "fetch"), ==, 0);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_source WHERE fetch_failures = 3 AND fetch_fault = 'failing'"),
		==, 1);
}

/* A profile with its wait over, one folder that is less than it was offered as,
 * and one of a truly preferred format beside it. */
static void
better_beside(
	Fixture  *fx,
	guint     kbps
){
	const Offer peers[] = { { .user = "peer one", .ext = "mp3", .kbps = kbps, .speed = 900 }, { .user = "peer two", .ext = "mp3",
		.kbps = 247, .speed = 1 } };
	g_autofree gchar *made = g_build_filename(fx->t->dir, "made", NULL);
	g_autofree gchar *said = NULL;
	g_autofree gchar *name = NULL;
	gint64 id = copperfen(fx);

	if (!tools(fx))
		return;
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET profile_id = (SELECT id FROM music_profile WHERE name = 'MP3 first'),"
		" waiting_since = now() - interval '8 days'");
	ready_to_fetch(fx, FALSE);
	offers(fx, peers, G_N_ELEMENTS(peers));
	(void)answered(fx, id, "manual");
	assert_search(fx, id, "arrived", "grabbed");
	forget_jobs(fx);
	name = grabbed(fx);
	g_test_message("grabbed %s", name);
	if (g_str_has_prefix(name, "peer two:"))
		return;
	go(fx);
	make_songs(made, "mp3-160", "Copperfen Nights", 0, 12);
	arrive(fx, made);
	said = import(fx);
	g_assert_false(g_str_has_prefix(said, "imported"));
	/* The better one is next, and the lesser after it. */
	take(fx, id, "peer two:");
	axis_test_db_exec(fx->t->db, "UPDATE music_grab SET closed_at = now(), close_reason = 'not_sent' WHERE closed_at IS NULL");
	(void)turn(fx);
	axis_test_db_exec(fx->t->db, "INSERT INTO music_soulseek_peer (username, rests_until, why) VALUES ('peer two', now() +"
		" interval '9 hours', 'it is of a test')");
	take(fx, id, "peer one:");
}

static void
test_better_beside(Fixture *fx, gconstpointer data)
{
	(void)data;
	better_beside(fx, 247);
}

/* The control: the same files offered as what they are. */
static void
test_better_beside_honest(Fixture *fx, gconstpointer data)
{
	(void)data;
	better_beside(fx, 165);
}

/* The profile prefers V0 and 256, and takes V2: files at 160 are V2's, which wait
 * when they are offered as that. */
static void
least_of_all(
	Fixture  *fx,
	guint     kbps
){
	const Offer one = { .user = "peer one", .ext = "mp3", .kbps = kbps };
	g_autofree gchar *made = g_build_filename(fx->t->dir, "made", NULL);
	g_autofree gchar *said = NULL;
	g_autofree gchar *is = NULL;
	gint64 id = copperfen(fx);

	if (!tools(fx))
		return;
	axis_test_db_exec(fx->t->db, "UPDATE music_profile SET formats = ARRAY['MP3 V0', 'MP3 256', 'MP3 V2'], preferred = 2, kept_as ="
		" ARRAY['fetched', 'fetched', 'fetched'], wait_days = 7 WHERE name = 'Lossless'");
	ready_to_fetch(fx, FALSE);
	offers(fx, &one, 1);
	(void)answered(fx, id, "manual");
	is = search(fx, id, "arrived");
	g_test_message("offered at %u: %s", kbps, is);
	if (strcmp(is, "waiting") == 0)
		return;
	forget_jobs(fx);
	go(fx);
	make_songs(made, "mp3-160", "Copperfen Nights", 0, 12);
	arrive(fx, made);
	said = import(fx);
	g_assert_true(g_str_has_prefix(said, "dismissed refused"));
	assert_search(fx, id, "retry", "waiting");
}

static void
test_least_of_all(Fixture *fx, gconstpointer data)
{
	(void)data;
	least_of_all(fx, 247);
}

static void
test_least_of_all_honest(Fixture *fx, gconstpointer data)
{
	(void)data;
	least_of_all(fx, 165);
}

/* Refused only for the wait: once that is over the folder can be taken. */
static void
test_after_the_wait(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };
	g_autofree gchar *made = g_build_filename(fx->t->dir, "made", NULL);
	g_autofree gchar *said = NULL;
	gint64 id = copperfen(fx);

	(void)data;
	if (!tools(fx))
		return;
	axis_test_db_exec(fx->t->db, "UPDATE music_profile SET formats = ARRAY['FLAC 24-bit', 'FLAC'], preferred = 1, kept_as ="
		" ARRAY['fetched', 'fetched'], wait_days = 7 WHERE name = 'Lossless'");
	ready_to_fetch(fx, FALSE);
	offers(fx, &one, 1);
	claim_depth(fx, 24);
	(void)answered(fx, id, "manual");
	take(fx, id, "peer one:");
	go(fx);
	make_songs(made, "flac", "Copperfen Nights", 0, 12);
	arrive(fx, made);
	said = import(fx);
	g_assert_true(g_str_has_prefix(said, "dismissed refused"));
	assert_blocked(fx, "");
	keep_longer(fx);
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET waiting_since = now() - interval '8 days'");
	step(fx, 8 * DAY);
	(void)turn(fx);
	if (data != NULL)
		axis_test_db_exec(fx->t->db, "DELETE FROM music_blocklist");
	assert_search(fx, id, "scheduled", "grabbed");
	forget_jobs(fx);
	go(fx);
	arrive(fx, made);
	g_free(said);
	said = import(fx);
	g_assert_true(g_str_has_prefix(said, "imported"));
}

/* A profile that takes FLAC 24-bit alone, and a folder with one such song. */
static void
test_one_deep_song(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };
	g_autofree gchar *made = g_build_filename(fx->t->dir, "made", NULL);
	g_autofree gchar *from = g_build_filename(made, "01 - Copperfen Nights.flac", NULL);
	g_autofree gchar *to = g_build_filename(fx->t->dir, "deep.flac", NULL);
	const gchar *argv[] = { "ffmpeg", "-v", "error", "-y", "-i", from, "-c:a", "flac", "-sample_fmt", "s32",
		"-bits_per_raw_sample", "24", to, NULL };
	g_autofree gchar *said = NULL;
	g_autofree gchar *bytes = NULL;
	g_autoptr(GError) error = NULL;
	gint64 id = copperfen(fx);
	gint status = 0;
	gsize length = 0;

	(void)data;
	if (!tools(fx))
		return;
	axis_test_db_exec(fx->t->db, "UPDATE music_profile SET formats = ARRAY['FLAC 24-bit'], preferred = 1, kept_as ="
		" ARRAY['fetched'], wait_days = 0 WHERE name = 'Lossless'");
	ready_to_fetch(fx, FALSE);
	offers(fx, &one, 1);
	claim_depth(fx, 24);
	(void)answered(fx, id, "manual");
	take(fx, id, "peer one:");
	go(fx);
	make_songs(made, "flac", "Copperfen Nights", 0, 12);
	g_assert_true(g_spawn_sync(NULL, (gchar **)argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL, &status, &error));
	g_assert_true(g_spawn_check_wait_status(status, NULL));
	g_assert_true(g_file_get_contents(to, &bytes, &length, NULL));
	g_assert_true(g_file_set_contents(from, bytes, (gssize)length, NULL));
	arrive(fx, made);
	said = import(fx);
	g_assert_true(g_str_has_prefix(said, "dismissed refused"));
	assert_nothing_held(fx);
	assert_search(fx, id, "retry", "none_acceptable");
}

/* slskd busy for a whole day: the records that the tries leave. */
static void
test_busy_day(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };
	gint64 id = copperfen(fx);
	guint i;
	guint k;

	(void)data;
	ready_to_fetch(fx, TRUE);
	offers(fx, &one, 1);
	(void)answered(fx, id, "scheduled");
	take(fx, id, "peer one:");
	for (i = 0; i < 96; i++) {
		g_autofree gchar *open = q(fx, "SELECT count(*)::text FROM music_grab WHERE closed_at IS NULL");

		if (strcmp(open, "0") == 0) {
			g_free(search(fx, id, "retry"));
			forget_jobs(fx);
		}
		for (k = 0; k < 3; k++)
			axis_test_slskd_plan(fx->slskd, 429, -2, NULL);
		step(fx, 15 * MINUTE);
		(void)turn(fx);
	}
	g_test_message("records %" G_GINT64_FORMAT ", grabs %" G_GINT64_FORMAT ", named by a grab %" G_GINT64_FORMAT
		", without an end %" G_GINT64_FORMAT, number(fx, "SELECT count(*) FROM download"),
		number(fx, "SELECT count(*) FROM music_grab"),
		number(fx, "SELECT count(*) FROM download d JOIN music_grab g ON g.download_id = d.id"),
		number(fx, "SELECT count(*) FROM download WHERE finished_at IS NULL OR state <> 'failed'"));
	assert_nothing_held(fx);
	/* Nobody was asked for anything: no record of a download that was not sent. */
	g_assert_cmpuint(batches(fx), >, 90);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM download"), ==, 0);
}

/* A person gave the download to another album, which has a part of it: what is
 * left of it is theirs to retry. */
static void
test_removed_and_partial(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };
	g_autoptr(GError) error = NULL;
	gint64 id;
	guint i;

	(void)data;
	ready_to_fetch(fx, FALSE);
	id = sent_from(fx, &one, 1);
	axis_test_slskd_succeed_all(fx->slskd, TRUE);
	follow(fx);
	g_assert_true(axis_music_remove(fx->music, id, "root", &error));
	g_assert_no_error(error);
	(void)album(fx);
	axis_test_db_exec(fx->t->db, "UPDATE import SET owner_id = (SELECT max(id) FROM music_album), state = 'partial',"
		" finished_at = now(), reason = 'partly_imported', reason_text = 'It is of a test.'");
	for (i = 0; i < 3; i++)
		after(fx, MINUTE);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM download WHERE state = 'completed'"), ==, 1);
	g_assert_false(axis_test_slskd_transfer(fx->slskd, 0)->removed);
}

/* Without any wait: what claims 24 bits and has 16 gives way to another that
 * claims them, and its next answer is ranked as what it was. */
static void
test_claims_no_wait(Fixture *fx, gconstpointer data)
{
	const Offer peers[] = { { .user = "peer one", .speed = 900 }, { .user = "peer two", .speed = 1 } };
	g_autofree gchar *made = g_build_filename(fx->t->dir, "made", NULL);
	g_autofree gchar *said = NULL;
	g_autofree gchar *formats = NULL;
	gint64 id = copperfen(fx);

	(void)data;
	if (!tools(fx))
		return;
	axis_test_db_exec(fx->t->db, "UPDATE music_profile SET formats = ARRAY['FLAC 24-bit', 'FLAC'], preferred = 2, kept_as ="
		" ARRAY['fetched', 'fetched'], wait_days = 0 WHERE name = 'Lossless'");
	ready_to_fetch(fx, FALSE);
	offers(fx, peers, G_N_ELEMENTS(peers));
	claim_depth(fx, 24);
	(void)answered(fx, id, "manual");
	take(fx, id, "peer one:");
	go(fx);
	make_songs(made, "flac", "Copperfen Nights", 0, 12);
	arrive(fx, made);
	said = import(fx);
	g_assert_true(g_str_has_prefix(said, "dismissed refused"));
	take(fx, id, "peer two:");
	axis_test_db_exec(fx->t->db, "UPDATE music_grab SET closed_at = now(), close_reason = 'not_sent' WHERE closed_at IS NULL");
	(void)turn(fx);
	/* The same claims in a later answer. */
	axis_test_db_exec(fx->t->db, "UPDATE music_soulseek_search SET kept_until = now()");
	axis_test_db_exec(fx->t->db, "UPDATE music_soulseek_folder SET kept_until = now()");
	step(fx, DAY);
	(void)answered(fx, id, "manual");
	g_assert_cmpuint(posts(fx), ==, 2);
	formats = q(fx, "SELECT string_agg(username || ' ' || format, ', ' ORDER BY username) FROM music_soulseek_folder WHERE"
		" search_id = (SELECT max(id) FROM music_soulseek_search)");
	g_assert_cmpstr(formats, ==, "peer one flac, peer two flac_24_bit");
	take(fx, id, "peer two:");
}

/* A folder whose listing is asked: what its files were holds there too, in the
 * place of the same claims. */
static void
test_found_and_listed(Fixture *fx, gconstpointer data)
{
	const Offer part = { .user = "peer one", .to = 9, .ext = "mp3", .kbps = 247 };
	const Offer all = { .user = "peer one", .ext = "mp3", .kbps = 247 };
	gint64 id = copperfen(fx);

	(void)data;
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET profile_id = (SELECT id FROM music_profile WHERE name ="
		" 'MP3 for players')");
	ready_to_fetch(fx, FALSE);
	offers(fx, &part, 1);
	(void)answered(fx, id, "manual");
	axis_test_db_exec(fx->t->db, "INSERT INTO music_soulseek_fetch (username, folder_key, person, state, format, ended_at,"
		" found_format, found_kbps) SELECT username, key, true, 'sent', 'mp3_v0', now(), 'mp3', 160 FROM music_soulseek_folder");
	take(fx, id, "peer one:");
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_fetch WHERE format = 'mp3' AND ended_at IS NULL"), ==, 1);
	listing(fx, &all);
	go(fx);
	assert_fetch(fx, "sent");
}

/* slskd too busy for the second of three discs: no failure either.  The first was
 * asked for, so that each try is one of the day's fetches. */
static void
test_busy_later_disc(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one", .discs = 3 };
	guint i;

	(void)data;
	ready_to_fetch(fx, FALSE);
	(void)grabbed_from(fx, &one, 1, "manual", "peer one:");
	axis_test_slskd_plan(fx->slskd, 201, -1, NULL);
	for (i = 0; i < 3; i++)
		axis_test_slskd_plan(fx->slskd, 429, -2, NULL);
	go(fx);
	g_free(problem_of(fx));
	g_assert_cmpuint(batches(fx), ==, 4);
	assert_fetch(fx, "queued busy");
	assert_grab(fx, "open");
	assert_nothing_held(fx);
	assert_removed(fx);
	g_assert_cmpint(number(fx, "SELECT fetch_failures FROM music_soulseek_source"), ==, 0);
	g_assert_cmpint(uses(fx, "fetch"), ==, 1);
	step(fx, 13 * MINUTE);
	(void)turn(fx);
	g_assert_cmpuint(batches(fx), ==, 4);
	step(fx, 2 * MINUTE);
	watch(fx, 16);
	(void)turn(fx);
	assert_fetch(fx, "sent");
	g_assert_cmpuint(batches(fx), ==, 7);
	g_assert_cmpint(uses(fx, "fetch"), ==, 2);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_grab"), ==, 1);
}

/* A 400 for the second disc: the first was asked for, and counts. */
static void
test_refused_later_disc(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one", .discs = 3 };

	(void)data;
	ready_to_fetch(fx, FALSE);
	(void)grabbed_from(fx, &one, 1, "manual", "peer one:");
	axis_test_slskd_plan(fx->slskd, 201, -1, NULL);
	axis_test_slskd_plan(fx->slskd, 400, -2, NULL);
	g_test_expect_message("axis", G_LOG_LEVEL_WARNING, "*400*");
	go(fx);
	g_test_assert_expected_messages();
	assert_grab(fx, "not_sent");
	assert_blocked(fx, "in 7 days");
	assert_strike(fx, "");
	assert_removed(fx);
	g_assert_cmpint(uses(fx, "fetch"), ==, 1);
	g_assert_cmpint(number(fx, "SELECT fetch_failures FROM music_soulseek_source"), ==, 1);
}

/* A try of which slskd had a disc, and that it ends as no fault of a release's,
 * keeps its record: what slskd makes of that disc later is looked for by it. */
static void
test_r3_part_recorded(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one", .discs = 3 };

	(void)data;
	ready_to_fetch(fx, FALSE);
	(void)grabbed_from(fx, &one, 1, "manual", "peer one:");
	axis_test_slskd_plan(fx->slskd, 201, -1, NULL);
	axis_test_slskd_plan(fx->slskd, 401, -2, NULL);
	go(fx);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM download"), ==, 1);
}

/* slskd that says that a peer is offline works: its failures before are not in a
 * row with the next. */
static void
test_offline_between_failures(Fixture *fx, gconstpointer data)
{
	const Offer peers[] = { { .user = "peer one", .speed = 9 }, { .user = "peer two", .speed = 8 }, { .user = "peer three",
		.speed = 7 } };
	gint64 id = copperfen(fx);

	(void)data;
	ready_to_fetch(fx, FALSE);
	offers(fx, peers, G_N_ELEMENTS(peers));
	(void)answered(fx, id, "manual");
	slskd_fails(fx, id, "peer one:");
	slskd_fails(fx, id, "peer one:");
	g_assert_cmpint(number(fx, "SELECT fetch_failures FROM music_soulseek_source"), ==, 2);
	take(fx, id, "peer two:");
	axis_test_slskd_plan(fx->slskd, 404, -2, NULL);
	go(fx);
	g_assert_cmpint(number(fx, "SELECT fetch_failures FROM music_soulseek_source"), ==, 0);
	slskd_fails(fx, id, "peer three:");
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_source WHERE fetch_failures = 1 AND fetch_failing_until"
		" IS NULL"), ==, 1);
}

/* The day's listings, of which the schedule has half. */
static void
test_budget_listings(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		guint        n;		/* the schedule's */
		gboolean     half;
		gboolean     person;
		const gchar *outcome;
	} rows[] = {
		{ 14, FALSE, FALSE, "grabbed" }, { 15, FALSE, FALSE, "none_acceptable" }, { 15, FALSE, TRUE, "grabbed" },
		{ 6, TRUE, FALSE, "grabbed" }, { 7, TRUE, FALSE, "none_acceptable" }, { 7, TRUE, TRUE, "grabbed" }
	};
	const Offer one = { .user = "peer one" };
	gint64 id = copperfen(fx);
	guint i;

	(void)data;
	ready_to_fetch(fx, TRUE);
	offers(fx, &one, 1);
	(void)answered(fx, id, "scheduled");
	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		g_test_message("%u %d %d", rows[i].n, rows[i].half, rows[i].person);
		axis_test_db_exec(fx->t->db, "DELETE FROM music_soulseek_use WHERE kind = 'listing'");
		used_up(fx, "listing", rows[i].n, FALSE);
		axis_test_db_exec(fx->t->db, rows[i].half ? "UPDATE music_soulseek_source SET half_until = now() + interval '20 hours'" :
			"UPDATE music_soulseek_source SET half_until = NULL");
		axis_test_db_exec(fx->t->db, rows[i].person ? "UPDATE music_soulseek_search SET person = true,"
			" cause = 'manual'" : "UPDATE music_soulseek_search SET person = false, cause = 'scheduled'");
		assert_search(fx, id, rows[i].person ? "retry" : "scheduled", rows[i].outcome);
		axis_test_db_exec(fx->t->db, "UPDATE music_grab SET closed_at = now(), close_reason = 'not_sent' WHERE closed_at IS"
			" NULL");
		axis_test_db_exec(fx->t->db, "UPDATE music_soulseek_fetch SET state = 'dropped', ended_at = now() WHERE ended_at IS"
			" NULL");
	}
	g_assert_cmpuint(batches(fx), ==, 0);
}

/* An album is removed when its download came, and then its import is as @sql
 * says: what Axis does with the download's files. */
typedef struct
{
	const gchar *name;
	const gchar *sql;
	gboolean     kept;
	gboolean     told;	/* on the Downloads page that Axis left it */
} Left;

#define OTHER "owner_id = (SELECT max(id) FROM music_album)"

static const Left lefts[] = {
	{ "partial", "UPDATE import SET " OTHER ", state = 'partial', finished_at = now()", TRUE, FALSE },
	{ "partial-of-removed", "UPDATE import SET owner_id = 999999, state = 'partial', finished_at = now()", TRUE, TRUE },
	{ "partial-without-owner", "UPDATE import SET state = 'partial', finished_at = now()", TRUE, TRUE },
	{ "imported", "UPDATE import SET " OTHER ", state = 'imported', finished_at = now()", TRUE, FALSE },
	{ "assigned-waiting", "UPDATE import SET " OTHER, TRUE, FALSE },
	{ "assigned-failed", "UPDATE import SET " OTHER ", state = 'blocked', reason = 'failed'", TRUE, FALSE },
	{ "assigned-refused", "UPDATE import SET " OTHER ", state = 'dismissed', reason = 'refused', finished_at = now()", TRUE,
	  FALSE },
	{ "question-of-removed", "UPDATE import SET owner_id = 999999, state = 'blocked', reason = 'music_near'", TRUE, TRUE },
	{ "dismissed-by-person", "WITH i AS (UPDATE import SET state = 'dismissed', finished_at = now() RETURNING id) INSERT INTO"
	  " import_action (import_id, action, by_user, text) SELECT id, 'dismiss', 'root', 'It is of a test.' FROM i", TRUE, TRUE },
	{ "retried-by-person", "INSERT INTO import_action (import_id, action, by_user, text) SELECT id, 'retry', 'root',"
	  " 'It is of a test.' FROM import", TRUE, TRUE },
	{ "by-hand", "UPDATE import SET kind = 'manual', requested_by = 'root'", TRUE, TRUE },
	{ "file-moved", "INSERT INTO import_file (import_id, position, path, kind, source_state) SELECT id, 1, '01.flac', 'audio',"
	  " 'moved' FROM import", TRUE, TRUE },
	{ "older-partial", "WITH p AS (INSERT INTO import (module, download_id, source_path, title_label, kind, state, finished_at)"
	  " SELECT module, download_id, source_path, title_label, 'auto', 'partial', now() FROM import RETURNING 1) UPDATE import"
	  " SET state = 'waiting'", TRUE, TRUE },
	{ "looked-at", "INSERT INTO import_file (import_id, position, path, kind) SELECT id, 1, '01.flac', 'audio' FROM import",
	  FALSE, FALSE },
	{ "dismissed-by-axis", "WITH i AS (UPDATE import SET state = 'dismissed', finished_at = now() RETURNING id) INSERT INTO"
	  " import_action (import_id, action, by_user, text) SELECT id, 'dismiss', 'Axis', 'It is of a test.' FROM i", FALSE, FALSE }
};

static void
test_removed_left(Fixture *fx, gconstpointer data)
{
	const Left *left = data;
	const Offer one = { .user = "peer one" };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *told = NULL;
	g_autofree gchar *then = NULL;
	gint64 id;
	guint i;

	ready_to_fetch(fx, FALSE);
	id = sent_from(fx, &one, 1);
	axis_test_slskd_succeed_all(fx->slskd, TRUE);
	follow(fx);
	g_assert_true(axis_music_remove(fx->music, id, "root", &error));
	g_assert_no_error(error);
	(void)album(fx);
	axis_test_db_exec(fx->t->db, left->sql);
	for (i = 0; i < 4; i++)
		after(fx, MINUTE);
	if (!left->kept) {
		assert_removed(fx);
		assert_no_folder(fx);
		g_assert_cmpint(number(fx, "SELECT count(*) FROM download WHERE state = 'completed' OR folder_removal = 'left'"), ==, 0);
		return;
	}
	g_assert_cmpint(number(fx, "SELECT count(*) FROM download WHERE state = 'completed'"), ==, 1);
	for (i = 0; i < fx->slskd->transfers->len; i++)
		g_assert_false(axis_test_slskd_transfer(fx->slskd, i)->removed);
	told = q(fx, "SELECT coalesce(folder_removal || ' ' || folder_removal_text, '') || ' ' || updated_at FROM download");
	g_test_message("%s", told);
	g_assert_cmpint(g_str_has_prefix(told, "left Its album was removed from Axis"), ==, left->told);
	/* Once. */
	after(fx, MINUTE);
	then = q(fx, "SELECT coalesce(folder_removal || ' ' || folder_removal_text, '') || ' ' || updated_at FROM download");
	if (left->told)
		g_assert_cmpstr(then, ==, told);
}

#define ADD(name, func) AXIS_TEST_ADD_DB_CASE("/music/soulseek/" name, Fixture, NULL, func)

/* ── The third review ───────────────────────────────────────────── */

/* What the files are cannot be recorded: nothing goes, and a retry ends as the
 * first try would have. */
static void
test_r3_not_noted(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one", .ext = "mp3", .kbps = 247 };
	g_autofree gchar *made = g_build_filename(fx->t->dir, "made", NULL);
	g_autofree gchar *said = NULL;
	g_autofree gchar *then = NULL;
	g_autoptr(GError) error = NULL;
	gint64 id = copperfen(fx);

	(void)data;
	if (!tools(fx))
		return;
	g_log_set_always_fatal(G_LOG_FATAL_MASK);
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET profile_id = (SELECT id FROM music_profile WHERE name = 'MP3 first'),"
		" waiting_since = now() - interval '8 days'");
	ready_to_fetch(fx, FALSE);
	offers(fx, &one, 1);
	(void)answered(fx, id, "manual");
	take(fx, id, "peer one:");
	go(fx);
	make_songs(made, "mp3-160", "Copperfen Nights", 0, 12);
	arrive(fx, made);
	axis_test_db_exec(fx->t->db, "ALTER TABLE music_soulseek_fetch ADD CONSTRAINT made_up CHECK (found_format IS NULL)");
	said = import(fx);
	g_assert_true(g_str_has_prefix(said, "blocked music_not_noted"));
	assert_grab(fx, "open");
	assert_nothing_held(fx);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM download WHERE state = 'completed'"), ==, 1);
	axis_test_db_exec(fx->t->db, "ALTER TABLE music_soulseek_fetch DROP CONSTRAINT made_up");
	g_assert_true(axis_import_act(fx->import, number(fx, "SELECT max(id) FROM import"), AXIS_IMPORT_ACT_RETRY, -1, 0, "root",
		NULL, &error));
	g_assert_no_error(error);
	then = import(fx);
	g_assert_true(g_str_has_prefix(then, "dismissed refused"));
	assert_nothing_held(fx);
	take(fx, id, "peer one:");
}

/* Each fetch of one folder brings less than it was taken for: it is fetched
 * twice, and then no more. */
static void
test_r3_ever_less(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one", .ext = "mp3", .kbps = 325 };
	static const gchar *const made_as[] = { "mp3-256", "mp3-160" };
	gint64 id = copperfen(fx);
	guint i;

	(void)data;
	if (!tools(fx))
		return;
	axis_test_db_exec(fx->t->db, "UPDATE music_profile SET formats = ARRAY['MP3 320', 'MP3 V0', 'MP3 V2'], preferred = 3,"
		" kept_as = ARRAY['fetched', 'fetched', 'fetched'], wait_days = 0 WHERE name = 'Lossless'");
	ready_to_fetch(fx, FALSE);
	offers(fx, &one, 1);
	(void)answered(fx, id, "manual");
	for (i = 0; i < 2; i++) {
		g_autofree gchar *name = g_strdup_printf("made%u", i);
		g_autofree gchar *made = g_build_filename(fx->t->dir, name, NULL);
		g_autofree gchar *said = NULL;

		take(fx, id, "peer one:");
		go(fx);
		make_songs(made, made_as[i], "Copperfen Nights", 0, 12);
		arrive(fx, made);
		said = import(fx);
		g_assert_true(g_str_has_prefix(said, "dismissed refused"));
		assert_blocked(fx, i == 0 ? "" : "never");
	}
	/* Not a third time. */
	g_free(search(fx, id, "retry"));
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_grab"), ==, 2);
	g_assert_cmpint(uses(fx, "fetch"), ==, 2);
	assert_strike(fx, "");
}

/* What one peer's folder was says nothing of another's of the same path, nor of
 * another folder of the same peer. */
static void
test_r3_own_folder_only(Fixture *fx, gconstpointer data)
{
	const Offer peers[] = { { .user = "peer one", .ext = "mp3", .kbps = 247, .speed = 9 }, { .user = "peer two", .ext = "mp3",
		.kbps = 247, .speed = 1 }, { .user = "peer one2", .folder = "Other Copperfen Nights", .ext = "mp3", .kbps = 247 } };
	g_autofree gchar *is = NULL;
	gint64 id = copperfen(fx);

	(void)data;
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET profile_id = (SELECT id FROM music_profile WHERE name = 'MP3 first'),"
		" waiting_since = now() - interval '8 days'");
	ready_to_fetch(fx, FALSE);
	offers(fx, peers, G_N_ELEMENTS(peers));
	(void)answered(fx, id, "manual");
	axis_test_db_exec(fx->t->db, "INSERT INTO music_soulseek_fetch (username, folder_key, person, state, format, ended_at,"
		" found_format, found_kbps) SELECT username, key, true, 'sent', 'mp3_v0', now(), 'mp3', 160 FROM music_soulseek_folder"
		" WHERE username = 'peer one'");
	take(fx, id, "peer two:");
	is = q(fx, "SELECT format FROM music_soulseek_fetch ORDER BY id DESC LIMIT 1");
	g_assert_cmpstr(is, ==, "mp3_v0");
}

/* A person gives the download of a removed album to another while slskd is being
 * asked to let go of it: after the last look, before the folder goes.  They are
 * told so, and no import is opened that would lose its files.  @data: slskd does
 * not let go of it, and then the person has it. */
static Fixture *racing;
static gint64 race_album;
static gint64 race_import;
static gchar *race_said;
static gboolean race_fails;

static gboolean
race_remove(
	const AxisDownloadKindInfo  *self,
	AxisDownloadConn            *conn,
	const gchar                 *client_ref,
	gboolean                     delete_data,
	GError                     **error
){
	const AxisDownloadKindInfo *own = axis_download_slskd_kind();

	(void)self;
	if (racing != NULL && race_album != 0 && race_said == NULL) {
		AxisImportManualSpec spec;
		g_autoptr(GError) local = NULL;

		memset(&spec, 0, sizeof(spec));
		spec.module = "music";
		spec.owner_id = race_album;
		spec.download_id = number(racing, "SELECT max(id) FROM download");
		spec.position = -1;
		spec.user = "root";
		g_assert_false(axis_import_manual(racing->import, &spec, &race_import, &local));
		g_assert_error(local, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_BUSY);
		race_said = g_strdup(local->message);
	}
	if (race_fails) {
		g_set_error_literal(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_UNREACHABLE, "slskd did not answer");
		return FALSE;
	}
	return own->remove(own, conn, client_ref, delete_data, error);
}

static void
test_r3_given_while_removed(Fixture *fx, gconstpointer data)
{
	static AxisDownloadKindInfo kind;
	const Offer one = { .user = "peer one" };
	g_autofree gchar *made = g_build_filename(fx->t->dir, "made", NULL);
	g_autofree gchar *said = NULL;
	g_autoptr(GError) error = NULL;
	AxisMusicAdd add;
	AxisImportReport report;
	AxisImportManualSpec spec;
	gint64 id;
	guint i;

	if (!tools(fx))
		return;
	racing = fx;
	race_album = race_import = 0;
	race_fails = data != NULL;
	ready_to_fetch(fx, FALSE);
	id = sent_from(fx, &one, 1);
	make_songs(made, "flac", "Copperfen Nights", 0, 12);
	arrive(fx, made);
	follow(fx);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM download WHERE state = 'completed'"), ==, 1);
	g_assert_true(axis_music_remove(fx->music, id, "root", &error));
	g_assert_no_error(error);
	/* The same album, added again. */
	memset(&add, 0, sizeof(add));
	add.title_id = number(fx, "SELECT id FROM meta_title WHERE kind = 'album' AND provider_id = '" AXIS_TEST_MB_B1 "'");
	add.root_id = fx->root_id;
	add.profile_id = number(fx, "SELECT id FROM music_profile WHERE name = 'Lossless'");
	g_assert_true(axis_music_add(fx->music, &add, "root", &race_album, &error));
	g_assert_no_error(error);
	/* (Only now: a search goes through slskd's own kind alone.) */
	kind = *axis_download_slskd_kind();
	kind.remove = race_remove;
	axis_downloads_drop_kind(fx->downloads, axis_download_slskd_kind());
	g_assert_true(axis_downloads_add_kind(fx->downloads, &kind, &error));
	g_assert_no_error(error);
	for (i = 0; i < 3 && race_said == NULL; i++)
		after(fx, MINUTE);
	racing = NULL;
	g_assert_nonnull(race_said);
	g_test_message("the person was told: %s", race_said);
	g_assert_nonnull(strstr(race_said, "Axis is deleting that download now"));
	g_clear_pointer(&race_said, g_free);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM import WHERE kind = 'manual'"), ==, 0);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM download WHERE removing_at IS NOT NULL"), ==, race_fails ? 0 : 1);
	if (!race_fails) {
		g_assert_cmpint(number(fx, "SELECT count(*) FROM download WHERE state = 'removed'"), ==, 1);
		return;
	}
	memset(&spec, 0, sizeof(spec));
	spec.module = "music";
	spec.owner_id = race_album;
	spec.download_id = number(fx, "SELECT max(id) FROM download");
	spec.position = -1;
	spec.user = "root";
	g_assert_true(axis_import_manual(fx->import, &spec, &race_import, &error));
	g_assert_no_error(error);
	/* (And from then on it is the person's.) */
	after(fx, MINUTE);
	memset(&report, 0, sizeof(report));
	g_assert_true(axis_import_run(fx->import, race_import, NULL, &report, &error));
	g_assert_no_error(error);
	said = q(fx, "SELECT state || ' ' || coalesce(reason, '-') || ': ' || coalesce(reason_text, '') FROM import WHERE id = %"
		G_GINT64_FORMAT, race_import);
	g_test_message("the person's import: %s; songs filed %" G_GINT64_FORMAT, said, number(fx, "SELECT count(*) FROM music_file"));
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_file"), ==, 12);
}

typedef struct
{
	Fixture  *fx;
	gint64    download_id;
	gboolean  claimed;
	gint      done;
} Claimer;

static gpointer
claim_thread(gpointer data)
{
	Claimer *c = data;
	g_autoptr(GError) error = NULL;
	AxisDbConn *conn = axis_db_pool_acquire(axis_downloads_get_pool(c->fx->downloads), &error);

	g_assert_no_error(error);
	g_assert_true(axis_db_conn_begin(conn, &error));
	g_assert_true(axis_downloads_claim_removal(conn, c->download_id, "NOT EXISTS (SELECT 1 FROM import i WHERE"
		" i.download_id = d.id AND i.state <> 'dismissed')", &c->claimed, &error));
	g_assert_true(axis_db_conn_commit(conn, &error));
	g_assert_no_error(error);
	axis_db_pool_release(axis_downloads_get_pool(c->fx->downloads), conn);
	g_atomic_int_set(&c->done, 1);
	return NULL;
}

static gpointer
open_thread(gpointer data)
{
	Claimer *c = data;
	AxisImportManualSpec spec;
	g_autoptr(GError) error = NULL;

	memset(&spec, 0, sizeof(spec));
	spec.module = "music";
	spec.owner_id = number(c->fx, "SELECT max(id) FROM music_album");
	spec.download_id = c->download_id;
	spec.position = -1;
	spec.user = "root";
	c->claimed = !axis_import_manual(c->fx->import, &spec, NULL, &error);
	if (c->claimed)
		g_assert_error(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_BUSY);
	else
		g_assert_no_error(error);
	g_atomic_int_set(&c->done, 1);
	return NULL;
}

/* The claim and the opening of an import, each while the other's transaction is
 * open: the second waits for the first, and sees it. */
static void
test_r3_claim_waits(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };
	AxisDbPool *pool = axis_downloads_get_pool(fx->downloads);
	g_autoptr(GError) error = NULL;
	AxisImportManualSpec spec;
	Claimer c = { fx, 0, FALSE, 0 };
	GThread *thread;
	AxisDbConn *conn;
	gint64 opened = 0;
	gboolean claimed = FALSE;

	(void)data;
	ready_to_fetch(fx, FALSE);
	(void)sent_from(fx, &one, 1);
	axis_test_slskd_succeed_all(fx->slskd, TRUE);
	follow(fx);
	axis_test_db_exec(fx->t->db, "DELETE FROM import");
	c.download_id = number(fx, "SELECT max(id) FROM download WHERE state = 'completed'");
	g_assert_cmpint(c.download_id, >, 0);
	memset(&spec, 0, sizeof(spec));
	spec.module = "music";
	spec.owner_id = number(fx, "SELECT max(id) FROM music_album");
	spec.download_id = c.download_id;
	spec.position = -1;
	spec.user = "root";

	conn = axis_db_pool_acquire(pool, &error);
	g_assert_no_error(error);
	g_assert_true(axis_db_conn_begin(conn, &error));
	g_assert_true(axis_import_manual_on(fx->import, conn, &spec, &opened, &error));
	g_assert_no_error(error);
	thread = g_thread_new("claim", claim_thread, &c);
	g_usleep(G_USEC_PER_SEC / 2);
	g_assert_cmpint(g_atomic_int_get(&c.done), ==, 0);
	g_assert_true(axis_db_conn_commit(conn, &error));
	g_thread_join(thread);
	g_assert_false(c.claimed);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM download WHERE removing_at IS NOT NULL"), ==, 0);

	axis_test_db_exec(fx->t->db, "DELETE FROM import");
	c.done = 0;
	g_assert_true(axis_db_conn_begin(conn, &error));
	g_assert_true(axis_downloads_claim_removal(conn, c.download_id, NULL, &claimed, &error));
	g_assert_true(claimed);
	thread = g_thread_new("open", open_thread, &c);
	g_usleep(G_USEC_PER_SEC / 2);
	g_assert_cmpint(g_atomic_int_get(&c.done), ==, 0);
	g_assert_true(axis_db_conn_commit(conn, &error));
	g_thread_join(thread);
	g_assert_true(c.claimed);
	g_assert_no_error(error);
	/* Nor does the follower ask for an import of it. */
	{
		gint64 asked = 0;
		gboolean created = TRUE;

		g_assert_true(axis_db_conn_begin(conn, &error));
		g_assert_true(axis_import_request(fx->import, conn, "music", c.download_id, &asked, &created, &error));
		g_assert_no_error(error);
		g_assert_true(axis_db_conn_rollback(conn, &error));
		g_assert_cmpint(asked, ==, 0);
		g_assert_false(created);
	}
	axis_db_pool_release(pool, conn);

	/* A claim that Axis's stop left ends by itself. */
	axis_test_db_exec(fx->t->db, "UPDATE download SET removing_at = now() - interval '59 minutes'");
	(void)open_thread(&c);
	g_assert_true(c.claimed);
	axis_test_db_exec(fx->t->db, "UPDATE download SET removing_at = now() - interval '61 minutes'");
	(void)open_thread(&c);
	g_assert_false(c.claimed);
}

/* The follower asks for an import while the claim's transaction
 * is still open. */
static gpointer
request_thread(gpointer data)
{
	Claimer *c = data;
	AxisDbPool *pool = axis_downloads_get_pool(c->fx->downloads);
	g_autoptr(GError) error = NULL;
	AxisDbConn *conn = axis_db_pool_acquire(pool, &error);
	gint64 asked = 0;
	gboolean created = FALSE;

	g_assert_true(axis_import_request(c->fx->import, conn, "music", c->download_id, &asked, &created, &error));
	g_assert_no_error(error);
	axis_db_pool_release(pool, conn);
	c->claimed = !created;
	g_atomic_int_set(&c->done, 1);
	return NULL;
}

static void
test_request_while_claimed(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one" };
	AxisDbPool *pool = axis_downloads_get_pool(fx->downloads);
	g_autoptr(GError) error = NULL;
	Claimer c = { fx, 0, FALSE, 0 };
	GThread *thread;
	AxisDbConn *conn;
	gboolean claimed = FALSE;

	(void)data;
	ready_to_fetch(fx, FALSE);
	(void)sent_from(fx, &one, 1);
	axis_test_slskd_succeed_all(fx->slskd, TRUE);
	follow(fx);
	axis_test_db_exec(fx->t->db, "DELETE FROM import");
	c.download_id = number(fx, "SELECT max(id) FROM download WHERE state = 'completed'");
	conn = axis_db_pool_acquire(pool, &error);
	g_assert_true(axis_db_conn_begin(conn, &error));
	g_assert_true(axis_downloads_claim_removal(conn, c.download_id, NULL, &claimed, &error));
	g_assert_true(claimed);
	thread = g_thread_new("request", request_thread, &c);
	g_usleep(G_USEC_PER_SEC / 2);
	g_test_message("the request waits for the claim: %d", !g_atomic_int_get(&c.done));
	g_assert_true(axis_db_conn_commit(conn, &error));
	g_thread_join(thread);
	axis_db_pool_release(pool, conn);
	g_assert_no_error(error);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM download d JOIN import i ON i.download_id = d.id WHERE d.removing_at IS NOT"
		" NULL AND i.state = 'waiting'"), ==, 0);
	/* A claim that Axis's stop left ends by itself. */
	axis_test_db_exec(fx->t->db, "UPDATE download SET removing_at = now() - interval '59 minutes'");
	(void)request_thread(&c);
	g_assert_true(c.claimed);
	axis_test_db_exec(fx->t->db, "UPDATE download SET removing_at = now() - interval '61 minutes'");
	(void)request_thread(&c);
	g_assert_false(c.claimed);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM import WHERE state = 'waiting' AND kind = 'auto'"), ==, 1);
}

/* Every other download of every module opens its import as it did before there
 * was a claim: it neither looks for one nor waits for whoever writes the
 * record meanwhile. */
static void
test_request_of_others(Fixture *fx, gconstpointer data)
{
	static const gchar *const modules[] = { "movies", "tv", "books", "music" };
	static const gchar *const protocols[] = { "usenet", "torrent" };
	AxisDbPool *pool = axis_downloads_get_pool(fx->downloads);
	g_autoptr(GError) error = NULL;
	AxisDbConn *writer = axis_db_pool_acquire(pool, &error);
	AxisDbConn *conn = axis_db_pool_acquire(pool, &error);
	guint i;

	(void)data;
	g_assert_true(axis_db_conn_exec(conn, "SET lock_timeout = '2s'", 0, NULL, NULL, &error));
	for (i = 0; i < G_N_ELEMENTS(modules) * G_N_ELEMENTS(protocols); i++) {
		const gchar *module = modules[i / 2];
		g_autofree gchar *sql = g_strdup_printf("WITH d AS (INSERT INTO download (client_id, client_name, client_ref, state,"
			" source, protocol, module, release_name, title_label, volume_id, rel_path, completed_at) SELECT"
			" %" G_GINT64_FORMAT ", 'made up', 'ref-%u', 'completed', 'file', '%s', '%s', 'Made.Up.%u', 'Made Up %u',"
			" (SELECT min(id) FROM volume), 'made/%u', now() RETURNING id) SELECT id FROM d", fx->client_id, i,
			protocols[i % 2], module, i, i, i);
		g_autofree gchar *row = NULL;
		g_autofree gchar *want = NULL;
		gint64 id = number(fx, sql);
		g_autofree gchar *held = g_strdup_printf("UPDATE download SET progress_at = now() WHERE id = %" G_GINT64_FORMAT, id);
		g_autofree gchar *read = g_strdup_printf("SELECT concat_ws(' ', module, protocol, kind, state, release_name,"
			" title_label, source_path) FROM import WHERE download_id = %" G_GINT64_FORMAT, id);
		gint64 asked = 0;
		gboolean created = FALSE;

		g_assert_cmpint(id, >, 0);
		g_assert_true(axis_db_conn_begin(writer, &error));
		g_assert_true(axis_db_conn_exec(writer, held, 0, NULL, NULL, &error));
		g_assert_no_error(error);
		g_assert_true(axis_import_request(fx->import, conn, module, id, &asked, &created, &error));
		g_assert_no_error(error);
		g_assert_true(created);
		g_assert_true(axis_db_conn_commit(writer, &error));
		row = axis_test_db_query(fx->t->db, read);
		want = g_strdup_printf("%s %s auto waiting Made.Up.%u Made Up %u made/%u", module, protocols[i % 2], i, i, i);
		g_assert_cmpstr(row, ==, want);
	}
	g_assert_true(axis_db_conn_exec(conn, "RESET lock_timeout", 0, NULL, NULL, &error));
	axis_db_pool_release(pool, writer);
	axis_db_pool_release(pool, conn);
	g_assert_no_error(error);
}

/* "Replace this album's files with these" with a download of Soulseek's.  @data
 * "lesser": its files turn out to be less than it was grabbed for once the page
 * is read (the profile changed since). */
static void
test_r3_replace(Fixture *fx, gconstpointer data)
{
	const Offer peers[] = { { .user = "peer one", .speed = 9 }, { .user = "peer two", .speed = 1 } };
	gboolean lesser = data != NULL;
	AxisDbPool *pool = axis_downloads_get_pool(fx->downloads);
	guint n = axis_db_pool_get_size(pool) - 1;
	g_autofree AxisDbConn **held = g_new0(AxisDbConn *, n);
	g_autofree gchar *made = g_build_filename(fx->t->dir, "made", NULL);
	g_autofree gchar *said = NULL;
	g_autofree gchar *then = NULL;
	g_autofree gchar *found = NULL;
	g_autoptr(AxisMusicReplace) plan = NULL;
	g_autoptr(GError) error = NULL;
	gint64 id;
	gint64 took;
	gboolean ok;
	guint i;

	if (!tools(fx))
		return;
	g_log_set_always_fatal(G_LOG_FATAL_MASK);
	ready_to_fetch(fx, FALSE);
	id = sent_from(fx, peers, 2);
	make_songs(made, "flac", "Copperfen Nights", 0, 12);
	arrive(fx, made);
	said = import(fx);
	g_assert_true(g_str_has_prefix(said, "imported"));
	g_free(search(fx, id, "list"));
	/* (The album is filled while the person's grab is on its way: its songs are
	 * put aside for the grab.) */
	axis_test_db_exec(fx->t->db, "CREATE TABLE made_up_files AS SELECT * FROM music_file");
	axis_test_db_exec(fx->t->db, "DELETE FROM music_file");
	by_hand(fx, id, "peer two");
	go(fx);
	axis_test_db_exec(fx->t->db, "INSERT INTO music_file OVERRIDING SYSTEM VALUE SELECT * FROM made_up_files");
	arrive(fx, made);
	then = import(fx);
	g_assert_true(g_str_has_prefix(then, "dismissed nothing_wanted"));
	if (lesser) {
		axis_test_db_exec(fx->t->db, "UPDATE music_grab SET set_aside = NULL");
		axis_test_db_exec(fx->t->db, "UPDATE music_soulseek_fetch SET format = 'flac_24_bit' WHERE id = (SELECT max(id) FROM"
			" music_soulseek_fetch)");
		axis_test_db_exec(fx->t->db, "UPDATE music_profile SET formats = ARRAY['FLAC 24-bit', 'FLAC'], preferred = 1,"
			" kept_as = ARRAY['fetched', 'fetched'] WHERE name = 'Lossless'");
	}
	/* The page is read with one connection left, which it holds. */
	for (i = 0; i < n; i++) {
		held[i] = axis_db_pool_acquire(pool, &error);
		g_assert_no_error(error);
	}
	took = g_get_monotonic_time();
	ok = axis_music_replace_read(fx->music, number(fx, "SELECT max(id) FROM import"), &plan, &error);
	took = (g_get_monotonic_time() - took) / 1000;
	for (i = 0; i < n; i++)
		axis_db_pool_release(pool, held[i]);
	g_assert_no_error(error);
	g_assert_true(ok);
	g_assert_nonnull(plan);
	/* (A second connection would be waited for for 30 seconds.) */
	g_assert_cmpint(took, <, 15000);
	g_test_message("read in %" G_GINT64_FORMAT " ms: %s", took, plan->why != NULL ? plan->why : "can be replaced");
	g_clear_pointer(&plan, axis_music_replace_free);
	g_assert_true(axis_music_replace_read(fx->music, number(fx, "SELECT max(id) FROM import"), &plan, &error));
	g_assert_no_error(error);
	g_test_message("read again: %s", plan->why != NULL ? plan->why : "can be replaced");
	found = q(fx, "SELECT coalesce((SELECT found_format FROM music_soulseek_fetch ORDER BY id DESC LIMIT 1), 'none')");
	g_test_message("found_format after reading the page: %s", found);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_file"), ==, 12);
	if (!lesser) {
		g_autofree gchar *last = NULL;

		g_assert_null(plan->why);
		g_assert_true(axis_music_replace_confirm(fx->music, plan->import_id, plan->digest, "root", &error));
		g_assert_no_error(error);
		last = import(fx);
		g_assert_true(g_str_has_prefix(last, "imported"));
		g_assert_cmpint(number(fx, "SELECT count(*) FROM music_file"), ==, 12);
		return;
	}
	g_assert_nonnull(plan->why);
	/* Reading a page writes nothing. */
	g_assert_cmpstr(found, ==, "none");
}

/* slskd takes the first disc and then no more, at each try: what that leaves of
 * the day's fetches, and how often the peer is asked. */
static void
test_r3_busy_later_all_day(Fixture *fx, gconstpointer data)
{
	const Offer one = { .user = "peer one", .discs = 3 };
	guint i;
	guint k;

	(void)data;
	ready_to_fetch(fx, FALSE);
	(void)grabbed_from(fx, &one, 1, "manual", "peer one:");
	for (i = 0; i < 30; i++) {
		axis_test_slskd_plan(fx->slskd, 201, -1, NULL);
		for (k = 0; k < 3; k++)
			axis_test_slskd_plan(fx->slskd, 429, -2, NULL);
		watch(fx, 15);
		(void)turn(fx);
		g_array_set_size(fx->slskd->plans, 0);
	}
	g_test_message("fetches of the day used %" G_GINT64_FORMAT ", batches %u, grabs open %" G_GINT64_FORMAT, uses(fx, "fetch"),
		batches(fx), number(fx, "SELECT count(*) FROM music_grab WHERE closed_at IS NULL"));
	g_assert_cmpint(uses(fx, "fetch"), ==, AXIS_MUSIC_SOULSEEK_PART_TRIES);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_grab WHERE closed_at IS NULL"), ==, 0);
	assert_problem(fx, "slskd was too busy for all its discs, 2 times");
	assert_nothing_held(fx);
	assert_strike(fx, "");
	g_assert_cmpint(number(fx, "SELECT fetch_failures FROM music_soulseek_source"), ==, 1);
	/* The next search passes over it, for the day. */
	g_free(search(fx, number(fx, "SELECT max(id) FROM music_album"), "retry"));
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_grab"), ==, 1);
	/* (slskd had the first disc each time, and may yet put its songs somewhere:
	 * both tries keep their record.) */
	g_assert_cmpint(number(fx, "SELECT count(*) FROM download WHERE state = 'failed'"), ==, 2);
}

int
main(int argc, char **argv)
{
	guint i;

	g_test_init(&argc, &argv, NULL);
	ADD("class-of-others", test_class_of_others);
	ADD("other-kinds-unchanged", test_other_kinds_unchanged);
	ADD("waits-for-answer", test_waits_for_answer);
	ADD("kept-answer", test_kept_answer);
	ADD("kept-folder-waits", test_kept_folder_waits);
	ADD("long-queue-not-grabbed", test_long_queue_not_grabbed);
	ADD("stored-bounds", test_stored_bounds);
	ADD("profile-mp3-first", test_profile_mp3_first);
	ADD("order-of-sources", test_order_of_sources);
	ADD("one-per-peer", test_one_per_peer);
	ADD("refused-words-folder-only", test_refused_words_folder_only);
	ADD("peer-claims-order", test_peer_claims_order);
	ADD("list-extended", test_list_extended);
	ADD("fetch-sent", test_fetch_sent);
	ADD("grab-waits-an-hour", test_grab_waits_an_hour);
	ADD("queued-fetch-dropped", test_queued_fetch_dropped);
	ADD("queued-fetch-switched-off", test_queued_fetch_switched_off);
	ADD("listing-asked", test_listing_asked);
	ADD("listing-caps", test_listing_caps);
	ADD("listing-refused-once", test_listing_refused_once);
	ADD("listing-not-reached", test_listing_not_reached);
	ADD("offline-peers-count", test_offline_peers_count);
	ADD("spent-answer-asked-again", test_spent_answer_asked_again);
	ADD("half-budget-listings", test_half_budget_listings);
	ADD("budget-fetches", test_budget_fetches);
	ADD("album-cap-fetches", test_album_cap_fetches);
	ADD("fetch-queue-limit", test_fetch_queue_limit);
	ADD("fetch-local-queue", test_fetch_local_queue);
	ADD("fetch-stall", test_fetch_stall);
	ADD("fetch-whole-limit", test_fetch_whole_limit);
	ADD("fetch-rejected", test_fetch_rejected);
	ADD("fetch-cancelled-by-person", test_fetch_cancelled_by_person);
	ADD("fetch-offline", test_fetch_offline);
	ADD("already-in-progress", test_already_in_progress);
	ADD("fault-table", test_fault_table);
	ADD("peer-words", test_peer_words);
	ADD("limits-never-stop", test_limits_never_stop);
	ADD("three-bans-stop", test_three_bans_stop);
	ADD("allow-again", test_allow_again);
	ADD("peer-rests", test_peer_rests);
	ADD("blocklist-expires", test_blocklist_expires);
	ADD("two-at-once", test_two_at_once);
	ADD("never-two-from-one-peer", test_never_two_from_one_peer);
	ADD("fetch-busy", test_fetch_busy);
	ADD("audio-only", test_audio_only);
	ADD("part-of-folder", test_part_of_folder);
	ADD("hand-grab-half", test_hand_grab_half);
	ADD("hand-grab-no-retry", test_hand_grab_no_retry);
	ADD("fetch-partly-sent", test_fetch_partly_sent);
	ADD("stopped-while-sent", test_stopped_while_sent);
	ADD("stopped-while-listed", test_stopped_while_listed);
	ADD("failure-unread", test_failure_unread);
	ADD("hand-grab-refused", test_hand_grab_refused);
	ADD("imported-unchanged", test_imported_unchanged);
	ADD("refused-at-import", test_refused_at_import);
	ADD("class-below-grab", test_class_below_grab);
	ADD("class-above-grab", test_class_above_grab);
	ADD("removed-by-person", test_removed_by_person);
	ADD("concluded-once", test_concluded_once);
	ADD("claim-of-refused", test_claim_of_refused);
	ADD("other-file-sent", test_other_file_sent);
	ADD("link-in-folder", test_link_in_folder);
	ADD("slskd-restart-history", test_slskd_restart_history);
	ADD("crash-fetch-queued", test_crash_fetch_queued);
	ADD("crash-listing", test_crash_listing);
	ADD("crash-during-fetch", test_crash_during_fetch);
	ADD("crash-during-removal", test_crash_during_removal);
	ADD("stopped-mid-fetch", test_stopped_mid_fetch);
	ADD("switched-off-mid-fetch", test_switched_off_mid_fetch);
	ADD("album-removed", test_album_removed);
	ADD("client-switched-off", test_client_switched_off);
	ADD("module-off", test_module_off);
	ADD("busy-stopped", test_busy_stopped);
	ADD("busy-checked-again", test_busy_checked_again);
	ADD("busy-no-failure", test_busy_no_failure);
	ADD("busy-album", test_busy_album);
	ADD("offline-budget", test_offline_budget);
	ADD("setup", test_setup);
	ADD("slskd-failing", test_slskd_failing);
	ADD("removed-when-done", test_removed_when_done);
	ADD("removed-and-assigned", test_removed_and_assigned);
	ADD("claims-24", test_claims_24);
	ADD("claims-alac", test_claims_alac);
	ADD("claims-of-others", test_claims_of_others);
	ADD("listing-discs", test_listing_discs);
	ADD("ask-one-connection", test_ask_one_connection);
	ADD("class-not-preferred", test_class_not_preferred);
	ADD("closed-while-sent", test_closed_while_sent);
	ADD("listing-other-format", test_listing_other_format);
	ADD("restarts-album", test_restarts_album);
	ADD("players-as-offered", test_players_as_offered);
	ADD("players-sizes-of-v0", test_players_sizes_of_v0);
	ADD("refused-all", test_refused_all);
	ADD("better-beside", test_better_beside);
	ADD("better-beside-honest", test_better_beside_honest);
	ADD("least-of-all", test_least_of_all);
	ADD("least-of-all-honest", test_least_of_all_honest);
	ADD("after-the-wait", test_after_the_wait);
	AXIS_TEST_ADD_DB_CASE("/music/soulseek/after-the-wait-unblocked", Fixture, "unblocked", test_after_the_wait);
	ADD("one-deep-song", test_one_deep_song);
	ADD("busy-day", test_busy_day);
	ADD("removed-and-partial", test_removed_and_partial);
	ADD("claims-no-wait", test_claims_no_wait);
	ADD("found-and-listed", test_found_and_listed);
	ADD("busy-later-disc", test_busy_later_disc);
	ADD("refused-later-disc", test_refused_later_disc);
	ADD("offline-between-failures", test_offline_between_failures);
	ADD("budget-listings", test_budget_listings);
	ADD("review3/not-noted", test_r3_not_noted);
	ADD("review3/ever-less", test_r3_ever_less);
	ADD("review3/own-folder-only", test_r3_own_folder_only);
	ADD("review3/given-while-removed", test_r3_given_while_removed);
	ADD("request-while-claimed", test_request_while_claimed);
	ADD("request-of-others", test_request_of_others);
	ADD("review3/claim-waits", test_r3_claim_waits);
	AXIS_TEST_ADD_DB_CASE("/music/soulseek/review3/given-after-all", Fixture, "fails", test_r3_given_while_removed);
	ADD("review3/part-recorded", test_r3_part_recorded);
	ADD("review3/replace", test_r3_replace);
	ADD("review3/busy-later-all-day", test_r3_busy_later_all_day);
	AXIS_TEST_ADD_DB_CASE("/music/soulseek/review3/replace-lesser", Fixture, "lesser", test_r3_replace);
	/* (AXIS_TEST_ADD_DB_CASE() has one place for its data: each of the loop needs
	 * its own.) */
	for (i = 0; i < G_N_ELEMENTS(lefts); i++) {
		static AxisTestDbCase cases[G_N_ELEMENTS(lefts)];
		g_autofree gchar *path = g_strconcat("/music/soulseek/removed-left/", lefts[i].name, NULL);

		cases[i].func = test_removed_left;
		cases[i].data = &lefts[i];
		g_test_add(path, Fixture, &cases[i], axis_test_db_case_setup, axis_test_db_case_run, axis_test_db_case_teardown);
	}
	return g_test_run();
}
