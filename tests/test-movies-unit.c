/*
 * test-movies-unit.c - a film's state from its facts (the one derivation),
 * availability, the grab-once check's in-flight rule, the blocklist's name
 * key, and what the identifiers an indexer states say; no database
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Task 4.2 (every state from its conditions; not available before the
 * release date) at the level of the derivation itself; test-movies.c checks
 * the same states from real rows.
 */

#include <glib.h>
#include <string.h>

#include "library/axis-library-keep.h"
#include "modules/movies/axis-movies.h"

/* 2026-11-14 12:00 UTC */
#define NOW_US (G_GINT64_CONSTANT(1794657600) * G_USEC_PER_SEC)

/* The rules as of NOW_US, with Better releases at "As each quality profile
 * says": these tests are of the profiles' rules; test_upgrades_never() is
 * the setting's own, at its default. */
static AxisMovieRules
rules_now(void)
{
	AxisMovieRules rules;

	axis_movie_rules_init(&rules, NOW_US);
	rules.upgrades_never = FALSE;
	return rules;
}

/* A monitored, released film with a destination online, never searched. */
static AxisMovieFacts *
facts_new(void)
{
	AxisMovieFacts *f = g_new0(AxisMovieFacts, 1);

	f->id = 7;
	f->title_id = 101;
	f->title = g_strdup("The Mazework");
	f->year = 1999;
	f->release_date = g_strdup("1999-03-31");
	f->status = AXIS_META_STATUS_RELEASED;
	f->runtime = 136;
	f->profile_id = 2;
	f->profile_name = g_strdup("Balanced");
	f->profile_usable = TRUE;
	f->profile_cutoff = AXIS_QUALITY_BLURAY_1080P;
	f->profile_upgrades = TRUE;
	f->root_id = 3;
	f->root_name = g_strdup("Films");
	f->volume_id = 1;
	f->volume_name = g_strdup("Disk one");
	f->volume_state = AXIS_VOLUME_ONLINE;
	f->monitored = TRUE;
	f->availability = AXIS_MOVIE_RELEASED;
	f->download_size = -1;
	f->download_done = -1;
	return f;
}

static AxisMovieState
derive(
	const AxisMovieFacts *f,
	gchar               **reason
){
	AxisMovieRules rules = rules_now();

	return axis_movie_derive(f, &rules, reason);
}

static void
assert_state(
	const AxisMovieFacts *f,
	AxisMovieState        expected,
	const gchar          *in_reason
){
	g_autofree gchar *reason = NULL;
	AxisMovieState state = derive(f, &reason);

	if (state != expected)
		g_error("expected %s, got %s (%s)", axis_movie_state_name(expected), axis_movie_state_name(state),
			reason != NULL ? reason : "");
	g_assert_nonnull(reason);
	if (in_reason != NULL && strstr(reason, in_reason) == NULL)
		g_error("expected '%s' in the reason: %s", in_reason, reason);
}

static void
test_names(void)
{
	guint i;

	for (i = 0; i < AXIS_MOVIE_N_STATES; i++) {
		AxisMovieState back;

		g_assert_true(axis_movie_state_from_name(axis_movie_state_name((AxisMovieState)i), &back));
		g_assert_cmpint(back, ==, i);
		g_assert_nonnull(axis_movie_state_label((AxisMovieState)i));
		g_assert_cmpuint(strlen(axis_movie_state_short((AxisMovieState)i)), <=, 17);
	}
	g_assert_false(axis_movie_state_from_name("missing", NULL));
	for (i = 0; i <= AXIS_MOVIE_RELEASED; i++) {
		AxisMovieAvailability back;

		g_assert_true(axis_movie_availability_from_name(axis_movie_availability_name((AxisMovieAvailability)i),
			&back));
		g_assert_cmpint(back, ==, i);
	}
}

static void
test_wanted(void)
{
	g_autoptr(AxisMovieFacts) f = facts_new();

	assert_state(f, AXIS_MOVIE_WANTED, "Not searched for yet");
	f->search_us = NOW_US - G_GINT64_CONSTANT(3600) * G_USEC_PER_SEC;
	f->search_outcome = g_strdup("nothing_found");
	f->next_search_us = NOW_US + G_GINT64_CONSTANT(3600) * G_USEC_PER_SEC;
	assert_state(f, AXIS_MOVIE_WANTED, "found no release");
	assert_state(f, AXIS_MOVIE_WANTED, "next automatic search");
	f->monitored = FALSE;
	assert_state(f, AXIS_MOVIE_WANTED, "Not monitored");
}

/* Spec: Before release */
static void
test_not_available(void)
{
	g_autoptr(AxisMovieFacts) f = facts_new();
	AxisMovieRules rules = rules_now();
	g_autofree gchar *from = NULL;

	/* Released: 90 days after the release date. */
	g_free(f->release_date);
	f->release_date = g_strdup("2026-10-01");
	g_assert_false(axis_movie_available(f, &rules, &from));
	g_assert_cmpstr(from, ==, "2026-12-30");
	assert_state(f, AXIS_MOVIE_NOT_AVAILABLE, "2026-12-30");
	/* In cinemas: from the date itself. */
	f->availability = AXIS_MOVIE_IN_CINEMAS;
	assert_state(f, AXIS_MOVIE_WANTED, NULL);
	g_free(f->release_date);
	f->release_date = g_strdup("2026-11-15");
	assert_state(f, AXIS_MOVIE_NOT_AVAILABLE, "2026-11-15");
	g_free(f->release_date);
	f->release_date = g_strdup("2026-11-14");
	assert_state(f, AXIS_MOVIE_WANTED, NULL);
	/* Announced: always. */
	g_free(f->release_date);
	f->release_date = g_strdup("2030-01-01");
	f->availability = AXIS_MOVIE_ANNOUNCED;
	assert_state(f, AXIS_MOVIE_WANTED, NULL);
	/* No date: only what the provider says is released. */
	g_clear_pointer(&f->release_date, g_free);
	f->availability = AXIS_MOVIE_RELEASED;
	f->status = AXIS_META_STATUS_UPCOMING;
	assert_state(f, AXIS_MOVIE_NOT_AVAILABLE, "No release date");
	f->status = AXIS_META_STATUS_RELEASED;
	assert_state(f, AXIS_MOVIE_WANTED, NULL);
	/* The setting moves the day. */
	g_free(f->release_date);
	f->release_date = g_strdup("2026-10-01");
	rules.released_after_days = 30;
	g_assert_true(axis_movie_available(f, &rules, NULL));
}

/* Spec (home-release-date): "Released" means out to buy, rent or stream.
 * The home release date makes a film available from that day; without one
 * the first release plus movies.released_after stands; neither ever makes a
 * film that was available unavailable; "In cinemas" ignores it. */
static void
set_dates(
	AxisMovieFacts *f,
	const gchar    *release,
	const gchar    *home
){
	g_free(f->release_date);
	g_free(f->home_release_date);
	f->release_date = g_strdup(release);
	f->home_release_date = g_strdup(home);
}

static void
test_home_release(void)
{
	g_autoptr(AxisMovieFacts) f = facts_new();
	AxisMovieRules rules = rules_now();
	g_autofree gchar *fact = NULL;

	/* In cinemas on 2026-10-01: 90 days would be 2026-12-30. */
	{
		g_autofree gchar *from = NULL;

		/* Out to buy or stream three weeks after the cinema, before today. */
		set_dates(f, "2026-10-01", "2026-10-22");
		g_assert_true(axis_movie_available(f, &rules, &from));
		g_assert_null(from);
		assert_state(f, AXIS_MOVIE_WANTED, NULL);
	}
	{
		g_autofree gchar *from = NULL;

		/* Out on a day still ahead: searched from that day, and said so. */
		set_dates(f, "2026-10-01", "2026-11-20");
		g_assert_false(axis_movie_available(f, &rules, &from));
		g_assert_cmpstr(from, ==, "2026-11-20");
		assert_state(f, AXIS_MOVIE_NOT_AVAILABLE,
			"Not searched for before 2026-11-20: it is out to buy or stream then (TMDb).");
	}
	{
		g_autofree gchar *from = NULL;

		/* Its home date is after the 90 days: the 90 days stand. */
		set_dates(f, "2026-10-01", "2027-03-01");
		g_assert_false(axis_movie_available(f, &rules, &from));
		g_assert_cmpstr(from, ==, "2026-12-30");
		assert_state(f, AXIS_MOVIE_NOT_AVAILABLE, "Not searched for before 2026-12-30, 90 days after the cinema, "
			"which is sooner than the date TMDb gives to buy or stream it, 2027-03-01.");
	}
	{
		g_autofree gchar *from = NULL;

		/* None known: the 90 days, and the page says that they are assumed. */
		set_dates(f, "2026-10-01", NULL);
		g_assert_false(axis_movie_available(f, &rules, &from));
		g_assert_cmpstr(from, ==, "2026-12-30");
		assert_state(f, AXIS_MOVIE_NOT_AVAILABLE, "Not searched for before 2026-12-30: no date to buy or stream it "
			"is known, so Axis assumes 90 days after the cinema.");
	}
	/* Never unreleased by it: 90 days are over, its home date is ahead. */
	set_dates(f, "2026-01-01", "2027-01-01");
	g_assert_true(axis_movie_available(f, &rules, NULL));
	/* No first release date, released by TMDb's word, home date ahead: still
	 * available, as before. */
	set_dates(f, NULL, "2027-01-01");
	g_assert_true(axis_movie_available(f, &rules, NULL));
	{
		g_autofree gchar *from = NULL;

		/* Not released by TMDb's word either: from its home date. */
		f->status = AXIS_META_STATUS_UPCOMING;
		g_assert_false(axis_movie_available(f, &rules, &from));
		g_assert_cmpstr(from, ==, "2027-01-01");
		/* And from the day it has come. */
		set_dates(f, NULL, "2026-11-14");
		g_assert_true(axis_movie_available(f, &rules, NULL));
		f->status = AXIS_META_STATUS_RELEASED;
	}
	{
		g_autofree gchar *from = NULL;

		/* In cinemas: the cinema date alone, whatever the home date says. */
		f->availability = AXIS_MOVIE_IN_CINEMAS;
		set_dates(f, "2026-11-20", "2026-11-01");
		g_assert_false(axis_movie_available(f, &rules, &from));
		g_assert_cmpstr(from, ==, "2026-11-20");
		assert_state(f, AXIS_MOVIE_NOT_AVAILABLE, "Not searched for before 2026-11-20 (search from: In cinemas).");
		/* Announced: always. */
		f->availability = AXIS_MOVIE_ANNOUNCED;
		g_assert_true(axis_movie_available(f, &rules, NULL));
		f->availability = AXIS_MOVIE_RELEASED;
	}
	/* A date that is not a date counts as none. */
	set_dates(f, "2026-10-01", "2026-02-30");
	g_assert_false(axis_movie_available(f, &rules, NULL));

	/* What the movie's card says of it: only an assumed date (a known one
	 * is the title's fact). */
	set_dates(f, "2026-10-01", "2026-10-22");
	g_assert_null(axis_movie_home_assumed(f, &rules));
	set_dates(f, "2026-10-01", NULL);
	fact = axis_movie_home_assumed(f, &rules);
	g_assert_cmpstr(fact, ==, "Not known: Axis assumes 90 days after the cinema, 2026-12-30");
	f->availability = AXIS_MOVIE_IN_CINEMAS;
	g_assert_null(axis_movie_home_assumed(f, &rules));
	f->availability = AXIS_MOVIE_RELEASED;
	set_dates(f, NULL, NULL);
	g_assert_null(axis_movie_home_assumed(f, &rules));
}

static void
test_searching(void)
{
	g_autoptr(AxisMovieFacts) f = facts_new();

	f->search_queued = TRUE;
	assert_state(f, AXIS_MOVIE_SEARCHING, "queued");
	f->search_queued = FALSE;
	f->search_running = TRUE;
	assert_state(f, AXIS_MOVIE_SEARCHING, "Searching");
}

static void
test_downloading(void)
{
	g_autoptr(AxisMovieFacts) f = facts_new();

	/* Claimed, not handed over yet: in flight already. */
	f->grab_id = 4;
	f->grab_release = g_strdup("The.Mazework.1999.1080p.BluRay.x264-GRP");
	g_assert_true(axis_movie_in_flight(f));
	assert_state(f, AXIS_MOVIE_DOWNLOADING, "Being handed");
	/* A search queued meanwhile does not change it: downloading comes first. */
	f->search_queued = TRUE;
	assert_state(f, AXIS_MOVIE_DOWNLOADING, NULL);
	f->search_queued = FALSE;
	/* Sent, and the client's answer was lost: in flight. */
	f->download_id = 9;
	f->download_known = TRUE;
	f->download_state = AXIS_DOWNLOAD_SENDING;
	f->client_name = g_strdup("SABnzbd");
	g_assert_true(axis_movie_in_flight(f));
	assert_state(f, AXIS_MOVIE_DOWNLOADING, "waiting for the client to confirm");
	f->download_state = AXIS_DOWNLOAD_DOWNLOADING;
	f->download_size = 10000000000;
	f->download_done = 4000000000;
	assert_state(f, AXIS_MOVIE_DOWNLOADING, "40% of 9.3\302\240GiB at SABnzbd.");
	assert_state(f, AXIS_MOVIE_DOWNLOADING, "GiB at SABnzbd.");
	f->download_stalled = TRUE;
	f->download_progress_us = NOW_US - G_GINT64_CONSTANT(7200) * G_USEC_PER_SEC;
	assert_state(f, AXIS_MOVIE_DOWNLOADING, "Stalled at SABnzbd");
	/* Failed, not dealt with yet: still in flight, so nothing else is grabbed. */
	f->download_stalled = FALSE;
	f->download_state = AXIS_DOWNLOAD_FAILED;
	g_assert_true(axis_movie_in_flight(f));
	assert_state(f, AXIS_MOVIE_DOWNLOADING, "blocklist");
}

/* Spec: Completed */
static void
test_to_import(void)
{
	g_autoptr(AxisMovieFacts) f = facts_new();

	f->grab_id = 4;
	f->download_id = 9;
	f->download_known = TRUE;
	f->download_state = AXIS_DOWNLOAD_COMPLETED;
	f->download_volume = g_strdup("Disk one");
	f->download_rel_path = g_strdup("downloads/complete/The.Mazework");
	g_assert_false(axis_movie_in_flight(f));
	assert_state(f, AXIS_MOVIE_TO_IMPORT, "downloads/complete/The.Mazework");
	assert_state(f, AXIS_MOVIE_TO_IMPORT, "nothing has been moved");
	/* Recorded complete, and the client has since dropped it: still waiting. */
	f->grab_completed_us = NOW_US;
	f->download_state = AXIS_DOWNLOAD_GONE;
	assert_state(f, AXIS_MOVIE_TO_IMPORT, NULL);
	g_assert_false(axis_movie_in_flight(f));
}

static void
test_library(void)
{
	g_autoptr(AxisMovieFacts) f = facts_new();

	f->n_files = 1;
	f->file_quality = AXIS_QUALITY_WEBDL_1080P;
	assert_state(f, AXIS_MOVIE_UPGRADE_WANTED, "below the cutoff of its quality profile");
	f->monitored = FALSE;
	assert_state(f, AXIS_MOVIE_IN_LIBRARY, NULL);
	f->monitored = TRUE;
	f->file_quality = AXIS_QUALITY_BLURAY_1080P;
	assert_state(f, AXIS_MOVIE_IN_LIBRARY, NULL);
	f->file_quality = AXIS_QUALITY_UNKNOWN;
	assert_state(f, AXIS_MOVIE_IN_LIBRARY, NULL);
	f->file_quality = AXIS_QUALITY_WEBDL_1080P;
	f->profile_upgrades = FALSE;
	assert_state(f, AXIS_MOVIE_IN_LIBRARY, NULL);
}

/* add-force-grab-and-assign.  Spec (movies): A movie's file kept by hand is
 * not upgraded by itself; scenarios "Below the cutoff" (the state), "Let
 * go".  A file below the cutoff that a person keeps by hand is in the
 * library, not wanted for an upgrade, and the reason says who keeps it;
 * let go, the ordinary rule is back. */
static void
test_kept_by_hand(void)
{
	g_autoptr(AxisMovieFacts) f = facts_new();

	f->n_files = 1;
	f->file_quality = AXIS_QUALITY_WEBDL_1080P;
	assert_state(f, AXIS_MOVIE_UPGRADE_WANTED, "below the cutoff of its quality profile");
	f->kept_by = g_strdup("root");
	assert_state(f, AXIS_MOVIE_IN_LIBRARY, "kept by hand by root: it is not upgraded by itself");
	g_clear_pointer(&f->kept_by, g_free);
	assert_state(f, AXIS_MOVIE_UPGRADE_WANTED, NULL);
}

/* brought-over-not-kept.  A file brought over is not kept: it is in the
 * library, not upgraded automatically, and its reason says so with no
 * person; while Better releases is never (its default, and that of
 * axis_movie_rules_init()), no file below the cutoff wants an upgrade, and a
 * brought-over one says only where it came from. */
static void
test_upgrades_never(void)
{
	g_autoptr(AxisMovieFacts) f = facts_new();
	g_autofree gchar *reason = NULL;
	AxisMovieRules rules;

	f->n_files = 1;
	f->file_quality = AXIS_QUALITY_WEBDL_1080P;
	axis_movie_rules_init(&rules, NOW_US);
	g_assert_true(rules.upgrades_never);
	g_assert_cmpint(axis_movie_derive(f, &rules, &reason), ==, AXIS_MOVIE_IN_LIBRARY);
	g_assert_cmpstr(reason, ==, "In the library as WEB-DL 1080p.");
	g_clear_pointer(&reason, g_free);
	/* The profile upgrades a file of unknown source: still nothing. */
	f->file_quality = AXIS_QUALITY_UNKNOWN;
	f->file_resolution = AXIS_RELEASE_RESOLUTION_720P;
	f->profile_upgrade_unknown = TRUE;
	g_assert_cmpint(axis_movie_derive(f, &rules, &reason), ==, AXIS_MOVIE_IN_LIBRARY);
	g_clear_pointer(&reason, g_free);
	f->file_quality = AXIS_QUALITY_WEBDL_1080P;
	f->file_resolution = AXIS_RELEASE_RESOLUTION_NONE;

	/* Brought over: "Brought over" alone while never... */
	f->kept_by = g_strdup("a person");
	f->kept_brought = TRUE;
	g_assert_cmpint(axis_movie_derive(f, &rules, &reason), ==, AXIS_MOVIE_IN_LIBRARY);
	g_assert_cmpstr(reason, ==, "In the library as WEB-DL 1080p. Brought over from Radarr.");
	g_clear_pointer(&reason, g_free);
	/* ... and not upgraded automatically while the profiles decide. */
	assert_state(f, AXIS_MOVIE_IN_LIBRARY, "Brought over from Radarr: not upgraded automatically. Let Axis upgrade "
		"it again under Files");
	/* Let go: the ordinary rule (the profile's) is back. */
	g_clear_pointer(&f->kept_by, g_free);
	f->kept_brought = FALSE;
	assert_state(f, AXIS_MOVIE_UPGRADE_WANTED, "below the cutoff of its quality profile");

	/* The one helper, its order and its words. */
	g_assert_cmpint(axis_library_release_may_replace(FALSE, FALSE, FALSE), ==, AXIS_LIBRARY_RELEASE_MAY);
	g_assert_cmpint(axis_library_release_may_replace(TRUE, FALSE, FALSE), ==, AXIS_LIBRARY_RELEASE_NEVER);
	g_assert_cmpint(axis_library_release_may_replace(TRUE, TRUE, TRUE), ==, AXIS_LIBRARY_RELEASE_BROUGHT);
	g_assert_cmpint(axis_library_release_may_replace(FALSE, TRUE, FALSE), ==, AXIS_LIBRARY_RELEASE_KEPT);
	g_assert_cmpint(axis_library_release_may_replace(TRUE, TRUE, FALSE), ==, AXIS_LIBRARY_RELEASE_KEPT);
	g_assert_false(axis_library_release_needs_tick(AXIS_LIBRARY_RELEASE_NEVER));
	g_assert_true(axis_library_release_needs_tick(AXIS_LIBRARY_RELEASE_BROUGHT));
	g_assert_true(axis_library_release_needs_tick(AXIS_LIBRARY_RELEASE_KEPT));
	g_assert_null(axis_library_release_words(AXIS_LIBRARY_RELEASE_MAY));
	g_assert_cmpstr(axis_library_release_words(AXIS_LIBRARY_RELEASE_KEPT), ==, "kept by hand");
	/* And the conversions' own question: brought over is not asked. */
	g_assert_true(axis_library_conversion_may_replace(FALSE, FALSE));
	g_assert_false(axis_library_conversion_may_replace(TRUE, FALSE));
	g_assert_true(axis_library_conversion_may_replace(TRUE, TRUE));
	/* The setting's reader: never while there is no store or no such key. */
	g_assert_true(axis_library_upgrades_never(NULL));
}

/* Review finding 2 and 6: a grab by force let go (not_imported) whose import
 * is blocked leaves the movie needing attention, and the words say it is held
 * from automatic search and what to do. */
static void
test_held_forced(void)
{
	g_autoptr(AxisMovieFacts) f = facts_new();

	f->import_state = g_strdup("blocked");
	f->import_text = g_strdup("No video file in the download.");
	assert_state(f, AXIS_MOVIE_ATTENTION, "An import of it is blocked");
	f->held_forced = g_strdup("Paper.Kite.2019.1080p");
	assert_state(f, AXIS_MOVIE_ATTENTION, "You grabbed Paper.Kite.2019.1080p by force");
	assert_state(f, AXIS_MOVIE_ATTENTION, "does not search for this movie while the download is held for you");
	assert_state(f, AXIS_MOVIE_ATTENTION, "dismiss it and Axis searches again");
}

/* A stored release with these fixed rules ("code text", ...; the list ended
 * by NULL), and a rejection of the profile's besides. */
static AxisAcquireCandidate *
ruled_out(const gchar *first, ...)
{
	AxisAcquireCandidate *c = g_new0(AxisAcquireCandidate, 1);
	const gchar *code;
	va_list ap;

	c->name = g_strdup("Paper.Lantern.2019.1080p.WEB-DL.x264-GRP");
	c->reasons = g_ptr_array_new_with_free_func((GDestroyNotify)axis_acquire_reason_free);
	g_ptr_array_add(c->reasons, axis_acquire_reason_new("profile", "too_large", "It is too large."));
	va_start(ap, first);
	for (code = first; code != NULL; code = va_arg(ap, const gchar *)) {
		g_autofree gchar *text = g_strdup_printf("The rule %s.", code);

		g_ptr_array_add(c->reasons, axis_acquire_reason_new("safety", code, text));
		c->safety = TRUE;
	}
	va_end(ap);
	return c;
}

/* add-force-grab-and-assign.  Spec (quality-profiles): Some releases are
 * never accepted; scenarios "A rule about the name" and "A rule that
 * protects the system".  Only the fixed rules about a release's name may be
 * set aside by force; one rule that protects the system among them keeps
 * the release out, and its words are given; a release with no fixed rule is
 * Grab this one's, not force's. */
static void
test_force_allowed(void)
{
	static const gchar *const about_the_name[] = { "ambiguous", "no_match", "no_title" };
	static const gchar *const protects[] = { "sample", "password", "archive", "executable", "post_subject",
		"a_rule_added_later" };
	guint i;

	for (i = 0; i < G_N_ELEMENTS(about_the_name); i++) {
		AxisAcquireCandidate *c = ruled_out(about_the_name[i], NULL);
		g_autofree gchar *kept = NULL;

		if (!axis_acquire_force_allowed(c, &kept))
			g_error("%s is a rule about the name: it may be forced", about_the_name[i]);
		g_assert_null(kept);
		axis_acquire_candidate_free(c);
	}
	for (i = 0; i < G_N_ELEMENTS(protects); i++) {
		AxisAcquireCandidate *alone = ruled_out(protects[i], NULL);
		AxisAcquireCandidate *both = ruled_out("ambiguous", protects[i], NULL);
		g_autofree gchar *kept = NULL;
		g_autofree gchar *expected = g_strdup_printf("The rule %s.", protects[i]);

		if (axis_acquire_force_allowed(alone, NULL))
			g_error("%s protects the system: no one forces it", protects[i]);
		/* With a rule about the name beside it: still not, and only the rule
		 * that stands is named. */
		g_assert_false(axis_acquire_force_allowed(both, &kept));
		g_assert_cmpstr(kept, ==, expected);
		axis_acquire_candidate_free(alone);
		axis_acquire_candidate_free(both);
	}
	{
		/* Two rules about the name: allowed.  No fixed rule: not force's. */
		AxisAcquireCandidate *two = ruled_out("ambiguous", "no_title", NULL);
		AxisAcquireCandidate *none = ruled_out(NULL);

		g_assert_true(axis_acquire_force_allowed(two, NULL));
		g_assert_false(axis_acquire_force_allowed(none, NULL));
		/* Marked ruled out with no rule kept: nothing says which. */
		none->safety = TRUE;
		g_assert_false(axis_acquire_force_allowed(none, NULL));
		g_assert_false(axis_acquire_force_allowed(NULL, NULL));
		axis_acquire_candidate_free(two);
		axis_acquire_candidate_free(none);
	}
}

/* Spec: The whole library is listed.  A movie on disk that Axis does not
 * manage is in the library, whatever else its facts hold, and says what is
 * there and when its disk is away. */
static void
test_on_disk(void)
{
	g_autoptr(AxisMovieFacts) f = g_new0(AxisMovieFacts, 1);
	g_autofree gchar *reason = NULL;

	f->library_only = TRUE;
	f->title_id = 801;
	f->title = g_strdup("Lantern Harbour");
	f->year = 2011;
	f->n_files = 1;
	f->n_copies = 1;
	f->file_quality = AXIS_QUALITY_WEBDL_720P;
	/* Never upgrade wanted, never wanted, never searched: not managed. */
	assert_state(f, AXIS_MOVIE_IN_LIBRARY, "On disk as WEB-DL 720p, not managed by Axis.");
	f->file_quality = AXIS_QUALITY_UNKNOWN;
	f->file_resolution = AXIS_RELEASE_RESOLUTION_1080P;
	assert_state(f, AXIS_MOVIE_IN_LIBRARY, "On disk as ");
	g_assert_cmpint(derive(f, &reason), ==, AXIS_MOVIE_IN_LIBRARY);
	g_assert_null(strstr(reason, "offline"));
	g_clear_pointer(&reason, g_free);
	/* Its disk away: still in the library, and said. */
	f->n_away = 1;
	f->away_volume = g_strdup("Disk two");
	assert_state(f, AXIS_MOVIE_IN_LIBRARY, "Its disk, Disk two, is offline: it stays listed");
	f->n_files = 2;
	f->n_copies = 2;
	assert_state(f, AXIS_MOVIE_IN_LIBRARY, "One of its disks, Disk two, is offline.");
	g_assert_false(axis_movie_in_flight(f));
}

/* Spec: Nothing acceptable; and the other reasons a film needs attention. */
static void
test_attention(void)
{
	g_autoptr(AxisMovieFacts) f = facts_new();

	f->search_us = NOW_US;
	f->search_outcome = g_strdup("none_acceptable");
	f->search_text = g_strdup("4 releases were found and the profile Balanced rejected them all: 4 not this film.");
	assert_state(f, AXIS_MOVIE_ATTENTION, "rejected them all");
	g_free(f->search_outcome);
	f->search_outcome = g_strdup("nothing_found");
	assert_state(f, AXIS_MOVIE_WANTED, NULL);
	/* The destination, whatever the last search said. */
	f->volume_state = AXIS_VOLUME_OFFLINE;
	assert_state(f, AXIS_MOVIE_ATTENTION, "offline");
	f->volume_state = AXIS_VOLUME_READ_ONLY;
	assert_state(f, AXIS_MOVIE_WANTED, NULL);
	f->root_id = 0;
	assert_state(f, AXIS_MOVIE_ATTENTION, "destination library folder was removed");
	f->root_id = 3;
	f->profile_usable = FALSE;
	assert_state(f, AXIS_MOVIE_ATTENTION, "cannot be used");
	f->profile_usable = TRUE;
	/* A download Axis gave up on, still at its client: nothing else. */
	f->other_live = 1;
	g_assert_true(axis_movie_in_flight(f));
	assert_state(f, AXIS_MOVIE_ATTENTION, "still in its download client");
	f->other_live = 0;
	g_assert_false(axis_movie_in_flight(f));
	/* Every outcome that means a person has to look. */
	g_assert_true(axis_movie_outcome_needs_attention("exhausted"));
	g_assert_true(axis_movie_outcome_needs_attention("no_client"));
	g_assert_true(axis_movie_outcome_needs_attention("no_indexer"));
	g_assert_true(axis_movie_outcome_needs_attention("root_offline"));
	g_assert_false(axis_movie_outcome_needs_attention("grabbed"));
	g_assert_false(axis_movie_outcome_needs_attention("nothing_found"));
	g_assert_false(axis_movie_outcome_needs_attention(NULL));
}

static void
test_name_key(void)
{
	g_autofree gchar *a = axis_movie_name_key(1, 3, "NewsOwl", "The.Mazework.1999.1080p.BluRay.x264-GRP");
	g_autofree gchar *b = axis_movie_name_key(1, 3, NULL, "the mazework 1999 1080p bluray x264 grp");
	g_autofree gchar *c = axis_movie_name_key(1, 4, NULL, "The.Mazework.1999.1080p.BluRay.x264-GRP");
	g_autofree gchar *d = axis_movie_name_key(2, 0, "Tracker One", "The.Mazework.1999.1080p.BluRay.x264-GRP");
	g_autofree gchar *e = axis_movie_name_key(2, 0, NULL, "");
	g_autoptr(GString) longer = g_string_new(NULL);
	g_autofree gchar *f = NULL;

	g_assert_cmpstr(a, ==, "1:3:the.mazework.1999.1080p.bluray.x264.grp");
	/* The same release written another way is the same key... */
	g_assert_cmpstr(a, ==, b);
	/* ...but another indexer's is another. */
	g_assert_cmpstr(a, !=, c);
	g_assert_cmpstr(d, ==, "2:trackerone:the.mazework.1999.1080p.bluray.x264.grp");
	g_assert_cmpstr(e, ==, "2:-:-");
	while (longer->len < 2000)
		g_string_append(longer, "Ab.");
	f = axis_movie_name_key(1, 3, NULL, longer->str);
	g_assert_cmpuint(strlen(f), <=, 400);
	g_assert_true(g_utf8_validate(f, -1, NULL));
}

/* Whether a torrent's client may be asked to delete the torrent at @place,
 * mapped to @rel (%NULL: not mapped) on a disk with a films root "films", a
 * series root "tv/series" and a downloads root "downloads"; *@why the
 * refusal. */
static gboolean
place_ok(
	const gchar  *place,
	const gchar  *rel,
	gchar       **why
){
	g_autoptr(GPtrArray) roots = g_ptr_array_new();

	g_ptr_array_add(roots, (gpointer)"films");
	g_ptr_array_add(roots, (gpointer)"");
	g_ptr_array_add(roots, (gpointer)"tv/series");
	g_ptr_array_add(roots, (gpointer)"");
	g_ptr_array_add(roots, (gpointer)"downloads");
	g_ptr_array_add(roots, (gpointer)"d");
	g_free(*why);
	*why = NULL;
	return axis_acquire_place_judge(place, rel != NULL, rel, roots, why);
}

/* add-replace-grab-and-delete-download, slice A: the rule for asking a
 * torrent's client to delete a torrent wherever it is now (a replace). */
static void
test_replace_place(void)
{
	g_autofree gchar *why = NULL;

	/* Its own place: in the client's download folder, a downloads root or
	 * not. */
	g_assert_true(place_ok("/data/incomplete/Lantern.Harbor.2011.720p.HDTV.x264-MADEUP",
		"incomplete/Lantern.Harbor.2011.720p.HDTV.x264-MADEUP", &why));
	g_assert_null(why);
	g_assert_true(place_ok("/data/downloads/axis/Lantern.Harbor.2011.720p.HDTV.x264-MADEUP",
		"downloads/axis/Lantern.Harbor.2011.720p.HDTV.x264-MADEUP", &why));
	/* Several slashes and one at the end are the one path they mean. */
	g_assert_true(place_ok("/data//incomplete/Lantern.Harbor/", "incomplete/Lantern.Harbor", &why));
	/* A name that only begins as a root's does is not inside it. */
	g_assert_true(place_ok("/data/films2/Lantern.Harbor", "films2/Lantern.Harbor", &why));

	/* Inside a library folder, at one, or holding one. */
	g_assert_false(place_ok("/data/films/Lantern Harbor (2011)", "films/Lantern Harbor (2011)", &why));
	g_assert_nonnull(strstr(why, "inside a library folder"));
	g_assert_false(place_ok("/data/tv/series/Marsh Lantern/Season 01", "tv/series/Marsh Lantern/Season 01", &why));
	g_assert_nonnull(strstr(why, "inside a library folder"));
	g_assert_false(place_ok("/data/films", "films", &why));
	g_assert_nonnull(strstr(why, "a library folder itself"));
	g_assert_false(place_ok("/data/tv", "tv", &why));
	g_assert_nonnull(strstr(why, "holds a library folder"));
	/* The downloads root itself is the client's whole folder, never one
	 * download's own place. */
	g_assert_false(place_ok("/data/downloads", "downloads", &why));
	g_assert_nonnull(strstr(why, "a library folder itself"));
	/* The top of a disk. */
	g_assert_false(place_ok("/data", "", &why));
	g_assert_nonnull(strstr(why, "the top of a disk"));

	/* No place; no mapping; not a plain full path (never resolved). */
	g_assert_false(place_ok(NULL, NULL, &why));
	g_assert_nonnull(strstr(why, "does not say where"));
	g_assert_false(place_ok("", NULL, &why));
	g_assert_false(place_ok("/media/films/Lantern Harbor (2011)", NULL, &why));
	g_assert_nonnull(strstr(why, "none of the client's path mappings reaches"));
	g_assert_false(place_ok("/data/incomplete/../films/Lantern.Harbor", "incomplete/../films/Lantern.Harbor", &why));
	g_assert_nonnull(strstr(why, "not a plain full path"));
	g_assert_false(place_ok("/data/./films", "films", &why));
	g_assert_false(place_ok("incomplete/Lantern.Harbor", "incomplete/Lantern.Harbor", &why));
	g_assert_nonnull(strstr(why, "not a plain full path"));
	g_assert_false(place_ok(" /data/incomplete/Lantern.Harbor", "incomplete/Lantern.Harbor", &why));
}

/* As place_ok(), for the positive half: the place is known to be one a client
 * must not delete at. */
static gboolean
place_in_library(
	const gchar  *place,
	const gchar  *rel,
	gchar       **why
){
	g_autoptr(GPtrArray) roots = g_ptr_array_new();

	g_ptr_array_add(roots, (gpointer)"films");
	g_ptr_array_add(roots, (gpointer)"");
	g_ptr_array_add(roots, (gpointer)"tv/series");
	g_ptr_array_add(roots, (gpointer)"");
	g_ptr_array_add(roots, (gpointer)"downloads");
	g_ptr_array_add(roots, (gpointer)"d");
	g_free(*why);
	*why = NULL;
	return axis_acquire_place_in_library(place, rel != NULL, rel, roots, why);
}

/* The positive half of the place rule, which Give up, Block and search again
 * and an ordinary failure use: only a place known to be in, at or holding a
 * library folder, or the top of a disk.  A place that cannot be judged is not
 * one: those removals stay with their data. */
static void
test_place_in_library(void)
{
	g_autofree gchar *why = NULL;

	g_assert_true(place_in_library("/data/films/Lantern Harbor (2011)", "films/Lantern Harbor (2011)", &why));
	g_assert_nonnull(strstr(why, "inside a library folder"));
	g_assert_true(place_in_library("/data/films", "films", &why));
	g_assert_true(place_in_library("/data/tv", "tv", &why));
	g_assert_nonnull(strstr(why, "holds a library folder"));
	g_assert_true(place_in_library("/data", "", &why));
	g_assert_nonnull(strstr(why, "the top of a disk"));
	/* A downloads root itself (a client that puts a multi-file torrent's files
	 * directly in its save path) is not a library folder. */
	g_assert_false(place_in_library("/data/downloads", "downloads", &why));

	/* Its own place. */
	g_assert_false(place_in_library("/data/incomplete/Lantern.Harbor", "incomplete/Lantern.Harbor", &why));
	g_assert_null(why);
	g_assert_false(place_in_library("/data/downloads/axis/Lantern.Harbor", "downloads/axis/Lantern.Harbor", &why));
	/* Not known: no place, no mapping, not a plain full path. */
	g_assert_false(place_in_library(NULL, NULL, &why));
	g_assert_false(place_in_library("", NULL, &why));
	g_assert_false(place_in_library("/media/films/Lantern Harbor (2011)", NULL, &why));
	g_assert_false(place_in_library("/data/incomplete/../films/Lantern.Harbor", "incomplete/../films/Lantern.Harbor",
		&why));
	g_assert_null(why);
}

/* A title a search compares names with, with these identifiers (each
 * nullable), as the store gives them. */
static AxisMetaTitle *
compared(
	AxisMetaKind  kind,
	gint          year,
	const gchar  *imdb,
	const gchar  *tmdb,
	const gchar  *tvdb
){
	AxisMetaTitle *t = axis_meta_title_new(kind);

	t->title = g_strdup(kind == AXIS_META_KIND_SERIES ? "Harbour Lights" : "The Tin Meridian");
	t->year = year;
	g_assert_true(imdb == NULL || axis_meta_title_add_id(t, "imdb", imdb));
	g_assert_true(tmdb == NULL || axis_meta_title_add_id(t, "tmdb", tmdb));
	g_assert_true(tvdb == NULL || axis_meta_title_add_id(t, "tvdb", tvdb));
	return t;
}

/* What the identifiers on a release of @imdb, @tmdb and @tvdb say about
 * titles[0], and the reason in *@why. */
static AxisAcquireStated
stated(
	const GPtrArray  *titles,
	const gchar      *noun,
	const gchar      *imdb,
	gint64            tmdb,
	gint64            tvdb,
	gchar           **why
){
	AxisIndexerRelease release;

	memset(&release, 0, sizeof(release));
	release.name = (gchar *)"The.Tin.Meridian.2026.1080p.WEB-DL.x264-GRP";
	release.imdb_id = (gchar *)imdb;
	release.tmdb_id = tmdb;
	release.tvdb_id = tvdb;
	g_clear_pointer(why, g_free);
	return axis_acquire_stated(&release, (const AxisMetaTitle *const *)titles->pdata, titles->len, noun, why);
}

/*
 * match-by-stated-identifier.  Spec (release-parsing): "An identifier the
 * indexer states on a release settles its title", every case, and its
 * scenario "Not a number".  Two films of one name and year (the second
 * known by TMDb alone, as a title search caches it): the film's own
 * identifier on a release is this film, whatever its form; the other's, or
 * any other of a kind the film has, is another film, the other named; an
 * identifier that is also the other's decides nothing; one the film has
 * none of, or one that is not a number, decides nothing and never stops the
 * code.
 */
static void
test_stated_ids(void)
{
	static const gchar *const malformed[] = { "", "tt", "tt09x0001", "tt-900001", "tt+900001", "tt 900001",
		"tt0900001 ", "0", "tt0000000", "tt12345678901234567", "tt0000000000000000900001", "\xef\xbd\x94t0900001",
		"tt\xd9\xa1" };
	g_autoptr(GPtrArray) films = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_title_free);
	g_autoptr(GPtrArray) series = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_title_free);
	g_autoptr(GPtrArray) lone = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_title_free);
	g_autofree gchar *why = NULL;
	AxisMetaExternalId *odd;
	AxisMetaTitle *bare;
	guint i;

	g_ptr_array_add(films, compared(AXIS_META_KIND_FILM, 2026, "tt0900001", "45678", NULL));
	g_ptr_array_add(films, compared(AXIS_META_KIND_FILM, 2026, NULL, "56789", NULL));

	/* The film's own, as an indexer writes it: this film, said so. */
	g_assert_cmpint(stated(films, "movie", "tt0900001", 0, 0, &why), ==, AXIS_ACQUIRE_STATED_THIS);
	g_assert_cmpstr(why, ==, "its indexer says it is this movie (IMDb tt0900001)");
	g_assert_cmpint(stated(films, "movie", "tt00900001", 0, 0, &why), ==, AXIS_ACQUIRE_STATED_THIS);
	g_assert_cmpint(stated(films, "movie", "TT0900001", 0, 0, &why), ==, AXIS_ACQUIRE_STATED_THIS);
	g_assert_cmpint(stated(films, "movie", "0900001", 0, 0, &why), ==, AXIS_ACQUIRE_STATED_THIS);
	g_assert_cmpint(stated(films, "movie", NULL, 45678, 0, &why), ==, AXIS_ACQUIRE_STATED_THIS);
	g_assert_cmpstr(why, ==, "its indexer says it is this movie (TMDb 45678)");
	g_assert_cmpint(stated(films, "movie", "tt0900001", 45678, 0, &why), ==, AXIS_ACQUIRE_STATED_THIS);

	/* The other film's: another film, which is named. */
	g_assert_cmpint(stated(films, "movie", NULL, 56789, 0, &why), ==, AXIS_ACQUIRE_STATED_OTHER);
	g_assert_cmpstr(why, ==, "its indexer says it is TMDb 56789, which is 'The Tin Meridian' (2026), another movie "
		"than this one (TMDb 45678)");
	/* Any other of a kind the film has: another film. */
	g_assert_cmpint(stated(films, "movie", "tt0900009", 0, 0, &why), ==, AXIS_ACQUIRE_STATED_OTHER);
	g_assert_cmpstr(why, ==, "its indexer says it is IMDb tt0900009, another movie than this one (IMDb tt0900001)");
	/* One of the film's and one that is not: the one that is not rules. */
	g_assert_cmpint(stated(films, "movie", "tt0900001", 56789, 0, &why), ==, AXIS_ACQUIRE_STATED_OTHER);
	g_assert_nonnull(strstr(why, "TMDb 56789"));

	/* Nothing stated, or only a kind the film has none of: nothing. */
	g_assert_cmpint(stated(films, "movie", NULL, 0, 0, &why), ==, AXIS_ACQUIRE_STATED_NOTHING);
	g_assert_null(why);
	g_assert_cmpint(stated(films, "movie", NULL, 0, 360002, &why), ==, AXIS_ACQUIRE_STATED_NOTHING);
	g_assert_null(why);

	/* Not a number of its kind, out of range: never compared. */
	for (i = 0; i < G_N_ELEMENTS(malformed); i++) {
		if (stated(films, "movie", malformed[i], 0, 0, &why) != AXIS_ACQUIRE_STATED_NOTHING)
			g_error("\"%s\" read as an identifier", malformed[i]);
		g_assert_null(why);
	}
	g_assert_cmpint(stated(films, "movie", NULL, -45678, 0, &why), ==, AXIS_ACQUIRE_STATED_NOTHING);
	g_assert_cmpint(stated(films, "movie", NULL, G_MAXINT64, -1, &why), ==, AXIS_ACQUIRE_STATED_NOTHING);

	/* The film has no IMDb identifier, the other has one: a release with the
	 * film's TMDb and the other's IMDb identifier decides nothing. */
	g_ptr_array_add(lone, compared(AXIS_META_KIND_FILM, 2026, NULL, "45678", NULL));
	g_ptr_array_add(lone, compared(AXIS_META_KIND_FILM, 2026, "tt0900002", "56789", NULL));
	g_assert_cmpint(stated(lone, "movie", "tt0900002", 45678, 0, &why), ==, AXIS_ACQUIRE_STATED_NOTHING);
	g_assert_null(why);
	g_assert_cmpint(stated(lone, "movie", "tt0900002", 0, 0, &why), ==, AXIS_ACQUIRE_STATED_NOTHING);
	g_assert_cmpint(stated(lone, "movie", NULL, 45678, 0, &why), ==, AXIS_ACQUIRE_STATED_THIS);
	/* A stored identifier that is not a number of its kind is not the
	 * film's: that kind decides nothing. */
	bare = compared(AXIS_META_KIND_FILM, 2026, NULL, NULL, NULL);
	odd = g_new0(AxisMetaExternalId, 1);
	odd->scheme = g_strdup("imdb");
	odd->value = g_strdup("ttX0900001");
	g_ptr_array_add(bare->ids, odd);
	g_ptr_array_insert(lone, 0, bare);
	g_assert_cmpint(stated(lone, "movie", "tt0900001", 0, 0, &why), ==, AXIS_ACQUIRE_STATED_NOTHING);

	/* A series, by its TheTVDB identifier. */
	g_ptr_array_add(series, compared(AXIS_META_KIND_SERIES, 2024, "tt7654321", NULL, "360002"));
	g_ptr_array_add(series, compared(AXIS_META_KIND_SERIES, 2024, NULL, NULL, "345678"));
	g_assert_cmpint(stated(series, "series", NULL, 0, 360002, &why), ==, AXIS_ACQUIRE_STATED_THIS);
	g_assert_cmpstr(why, ==, "its indexer says it is this series (TheTVDB 360002)");
	g_assert_cmpint(stated(series, "series", NULL, 0, 345678, &why), ==, AXIS_ACQUIRE_STATED_OTHER);
	g_assert_cmpstr(why, ==, "its indexer says it is TheTVDB 345678, which is 'Harbour Lights' (2024), another series "
		"than this one (TheTVDB 360002)");
	g_clear_pointer(&why, g_free);
	/* Another IMDb identifier rules nothing out for a series (an indexer may
	 * state an episode's); the series' own still says it is this one. */
	g_assert_cmpint(stated(series, "series", "tt1111111", 0, 0, &why), ==, AXIS_ACQUIRE_STATED_NOTHING);
	g_assert_null(why);
	g_assert_cmpint(stated(series, "series", "tt1111111", 0, 360002, &why), ==, AXIS_ACQUIRE_STATED_THIS);
	g_clear_pointer(&why, g_free);
	g_assert_cmpint(stated(series, "series", "tt7654321", 0, 0, &why), ==, AXIS_ACQUIRE_STATED_THIS);

	/* Nothing to compare with: nothing. */
	g_clear_pointer(&why, g_free);
	g_assert_cmpint(axis_acquire_stated(NULL, (const AxisMetaTitle *const *)films->pdata, films->len, "movie", &why),
		==, AXIS_ACQUIRE_STATED_NOTHING);
	g_assert_null(why);
	g_assert_cmpint(stated(films, NULL, "tt0900001", 0, 0, &why), ==, AXIS_ACQUIRE_STATED_THIS);
	g_assert_nonnull(strstr(why, "this title"));
	g_ptr_array_set_size(films, 0);
	g_assert_cmpint(stated(films, "movie", "tt0900001", 0, 0, &why), ==, AXIS_ACQUIRE_STATED_NOTHING);
}

/* 2160p at once, 1080p after 14 days, as @f's profile's waits. */
static void
set_waits(AxisMovieFacts *f)
{
	AxisQualityProfile p;

	axis_quality_profile_init(&p);
	p.allowed[0] = AXIS_QUALITY_WEBDL_2160P;
	p.allowed[1] = AXIS_QUALITY_WEBDL_1080P;
	p.tier[1] = 1;
	p.n_allowed = 2;
	p.cutoff = AXIS_QUALITY_WEBDL_2160P;
	p.wait_days[1] = 14;
	g_assert_true(axis_quality_profile_check(&p, NULL));
	axis_quality_waits_of(&p, &f->profile_waits);
}

#define DAY_US (G_GINT64_CONSTANT(86400) * G_USEC_PER_SEC)
/* 2026-11-01 and 2027-01-30, 00:00 UTC. */
#define NOV_1_US (G_GINT64_CONSTANT(1793491200) * G_USEC_PER_SEC)
#define JAN_30_US (G_GINT64_CONSTANT(1801267200) * G_USEC_PER_SEC)

/* Spec: When the wait starts.  The later of when the film became wanted and
 * when it is out (the day it is searched from); with no release date, when
 * it became wanted; worked out each time, so a date that moves moves it;
 * nothing for a film with a file or a profile with no waits. */
static void
test_wait_since(void)
{
	g_autoptr(AxisMovieFacts) f = facts_new();
	AxisMovieRules rules = rules_now();
	g_autofree gchar *waiting = NULL;

	/* No waits: nothing to say, but the start is given all the same, for
	 * another profile tried on the film ("Which profile would take them"). */
	f->wanted_us = NOW_US - 3 * DAY_US;
	g_assert_cmpint(axis_movie_wait_since(f, &rules), ==, NOW_US - 3 * DAY_US);
	g_assert_null(axis_movie_waiting(f, &rules));
	set_waits(f);
	/* Released long before it was wanted: from when it was wanted. */
	g_assert_cmpint(axis_movie_wait_since(f, &rules), ==, NOW_US - 3 * DAY_US);
	waiting = axis_movie_waiting(f, &rules);
	g_assert_cmpstr(waiting, ==, "Waiting for 2160p: 1080p is accepted from 2026-11-26.");
	assert_state(f, AXIS_MOVIE_WANTED, "Waiting for 2160p: 1080p is accepted from 2026-11-26.");
	/* Wanted for a year, out on 2026-11-01: from that day in cinemas, and
	 * from 90 days after it for "released"; not 400 days ago. */
	f->wanted_us = NOW_US - 400 * DAY_US;
	g_free(f->release_date);
	f->release_date = g_strdup("2026-11-01");
	f->availability = AXIS_MOVIE_IN_CINEMAS;
	g_assert_cmpint(axis_movie_wait_since(f, &rules), ==, NOV_1_US);
	f->availability = AXIS_MOVIE_ANNOUNCED;
	g_assert_cmpint(axis_movie_wait_since(f, &rules), ==, NOV_1_US);
	f->availability = AXIS_MOVIE_RELEASED;
	g_assert_cmpint(axis_movie_wait_since(f, &rules), ==, JAN_30_US);
	/* Out to buy or stream sooner (home-release-date): from that day. */
	f->home_release_date = g_strdup("2026-11-10");
	g_assert_cmpint(axis_movie_wait_since(f, &rules), ==, NOV_1_US + 9 * DAY_US);
	/* Later than the 90 days: the 90 days. */
	g_free(f->home_release_date);
	f->home_release_date = g_strdup("2027-06-01");
	g_assert_cmpint(axis_movie_wait_since(f, &rules), ==, JAN_30_US);
	/* No release date, released by TMDb's word: from when it was wanted,
	 * whatever home date is ahead. */
	g_free(f->release_date);
	f->release_date = NULL;
	g_assert_cmpint(axis_movie_wait_since(f, &rules), ==, NOW_US - 400 * DAY_US);
	f->release_date = g_strdup("2026-11-01");
	g_clear_pointer(&f->home_release_date, g_free);
	/* Not out yet: not waiting, not available. */
	g_assert_null(axis_movie_waiting(f, &rules));
	/* The date moves back: the start moves with it. */
	g_free(f->release_date);
	f->release_date = g_strdup("2026-08-03");
	g_assert_cmpint(axis_movie_wait_since(f, &rules), ==, NOV_1_US);
	/* No release date known: from when it became wanted. */
	g_clear_pointer(&f->release_date, g_free);
	g_assert_cmpint(axis_movie_wait_since(f, &rules), ==, NOW_US - 400 * DAY_US);
	/* Every step long over: nothing said. */
	g_assert_null(axis_movie_waiting(f, &rules));
	/* Not monitored: nothing said; a file, or an unusable profile: none. */
	f->wanted_us = NOW_US - DAY_US;
	f->monitored = FALSE;
	g_assert_null(axis_movie_waiting(f, &rules));
	f->monitored = TRUE;
	f->n_files = 1;
	g_assert_cmpint(axis_movie_wait_since(f, &rules), ==, 0);
	f->n_files = 0;
	f->profile_usable = FALSE;
	g_assert_cmpint(axis_movie_wait_since(f, &rules), ==, 0);
	f->profile_usable = TRUE;
	/* A film from before wanted_at was kept: when it was added. */
	f->wanted_us = 0;
	f->added_us = NOW_US - 2 * DAY_US;
	g_assert_cmpint(axis_movie_wait_since(f, &rules), ==, NOW_US - 2 * DAY_US);
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/movies/unit/wait-since", test_wait_since);
	g_test_add_func("/acquire/unit/replace-place", test_replace_place);
	g_test_add_func("/acquire/unit/place-in-library", test_place_in_library);
	g_test_add_func("/movies/unit/names", test_names);
	g_test_add_func("/movies/unit/wanted", test_wanted);
	g_test_add_func("/movies/unit/not-available", test_not_available);
	g_test_add_func("/movies/unit/home-release", test_home_release);
	g_test_add_func("/movies/unit/searching", test_searching);
	g_test_add_func("/movies/unit/downloading", test_downloading);
	g_test_add_func("/movies/unit/to-import", test_to_import);
	g_test_add_func("/movies/unit/library", test_library);
	g_test_add_func("/movies/unit/kept-by-hand", test_kept_by_hand);
	g_test_add_func("/movies/unit/upgrades-never", test_upgrades_never);
	g_test_add_func("/movies/unit/held-forced", test_held_forced);
	g_test_add_func("/acquire/unit/force-allowed", test_force_allowed);
	g_test_add_func("/acquire/unit/stated-ids", test_stated_ids);
	g_test_add_func("/movies/unit/on-disk", test_on_disk);
	g_test_add_func("/movies/unit/attention", test_attention);
	g_test_add_func("/movies/unit/name-key", test_name_key);
	return g_test_run();
}
