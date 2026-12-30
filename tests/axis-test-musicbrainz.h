/*
 * axis-test-musicbrainz.h - a stand-in MusicBrainz and Cover Art Archive on
 * loopback, answering from the hand-made fixtures of
 * tests/fixtures/musicbrainz/ (made-up artists, albums and ids), for the
 * Music module's tests
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * test-meta-musicbrainz.c keeps a stand-in of its own, with the faults the
 * provider's tests need; this one answers each call of design.md section 2
 * as the fixtures do, counts what it was asked, can answer with something
 * that cannot be read, can ask Axis to slow down or answer late, and can be
 * given an answer of a test's own for a request (a made-up artist's list, an
 * error status).
 */

#ifndef AXIS_TEST_MUSICBRAINZ_H
#define AXIS_TEST_MUSICBRAINZ_H

#include <glib.h>

#include "axis-test-plex.h"
#include "meta/axis-meta.h"
#include "meta/axis-meta-provider.h"

G_BEGIN_DECLS

/* The fixtures' ids. */
#define AXIS_TEST_MB_A1 "a1000000-0000-4000-8000-000000000001"	/* Bo Sample, the folk singer */
#define AXIS_TEST_MB_A2 "a1000000-0000-4000-8000-000000000002"	/* Bo Sample, the synth duo */
#define AXIS_TEST_MB_B1 "b1000000-0000-4000-8000-000000000001"	/* Copperfen Nights */
#define AXIS_TEST_MB_B2 "b1000000-0000-4000-8000-000000000002"	/* Tidewater Almanac */
#define AXIS_TEST_MB_B3 "b1000000-0000-4000-8000-000000000003"	/* Saltmere EP */
#define AXIS_TEST_MB_B4 "b1000000-0000-4000-8000-000000000004"	/* Live at the Example Hall */
#define AXIS_TEST_MB_B5 "b1000000-0000-4000-8000-000000000005"	/* Ledger Songs 2015-2020, a compilation */
#define AXIS_TEST_MB_B6 "b1000000-0000-4000-8000-000000000006"	/* Harbour Clerk, a single */
#define AXIS_TEST_MB_B7 "b1000000-0000-4000-8000-000000000007"	/* Orchard Lanterns */
#define AXIS_TEST_MB_B8 "b1000000-0000-4000-8000-000000000008"	/* Copperfen Nights (Remixes), the duo's */
#define AXIS_TEST_MB_B10 "b1000000-0000-4000-8000-000000000010"	/* Copperfen Nights, the duo's too (two_groups) */
#define AXIS_TEST_MB_B11 "b1000000-0000-4000-8000-000000000011"	/* Copperfen Nights, the single (single) */
#define AXIS_TEST_MB_B12 "b1000000-0000-4000-8000-000000000012"	/* Harbour Songs, a compilation (various) */
#define AXIS_TEST_MB_C1 "c1000000-0000-4000-8000-000000000001"	/* Copperfen Nights, 12 tracks */
#define AXIS_TEST_MB_C2 "c1000000-0000-4000-8000-000000000002"	/* its deluxe edition, 15 tracks */
#define AXIS_TEST_MB_C3 "c1000000-0000-4000-8000-000000000003"	/* its release with a DVD */

typedef struct
{
	AxisTestPlex         *api;
	AxisTestPlex         *images;
	gchar                *api_origin;
	gchar                *image_origin;
	const gchar          *image_hosts[2];
	AxisMetaProviderInfo  info;	/* the real one, pointed at the stand-ins, at 50 a second */
	gint                  requests;	/* atomic: requests to the API */
	gint                  unreadable;	/* atomic: answers that cannot be read, to come */
	gint                  failing;	/* atomic: answers of 500, to come */
	gint                  hanging;	/* atomic: requests never answered, to come */
	gint                  two_groups;	/* atomic: a search of release groups also finds B10, an album of
					 * the duo's of the same title and tracks (stage 4) */
	gint                  single;	/* atomic: it finds B11 instead, the single of the title track */
	gint                  various;	/* atomic: it finds B12 only, a compilation of Various Artists */
	gpointer              failing_path;	/* atomic (a string): requests of this path always answer 500 */
	gint                  busy;	/* atomic: answers of 503 with Retry-After (asked to slow down), to come */
	gint                  busy_skip;	/* atomic: answers given as usual before them */
	gint                  busy_wait_s;	/* atomic: their Retry-After, in seconds */
	gpointer              busy_zone;	/* atomic (a string): the X-RateLimit-Zone of those and of the pattern's */
	gpointer              busy_path;	/* atomic (a string): every request of this path is turned away, "*" all */
	gpointer              busy_pattern;	/* atomic (a string): the next requests, 'x' turned away, '.' answered */
	gint                  busy_at;	/* atomic: how many of its places were used */
	gint                  turned_away;	/* atomic: requests answered 503 by either */
	gint                  slow;	/* atomic: answers that come late, to come */
	gint                  slow_ms;	/* atomic: how late, in milliseconds */
	GMutex                lock;
	GPtrArray            *answers;	/* a test's own answers, under @lock */
	GPtrArray            *groups;	/* a test's own albums (axis_test_musicbrainz_group()), under @lock */
} AxisTestMusicBrainz;

AxisTestMusicBrainz *
axis_test_musicbrainz_new(void);

void
axis_test_musicbrainz_free(AxisTestMusicBrainz *self);

/* How many requests the stand-in MusicBrainz got. */
guint
axis_test_musicbrainz_requests(AxisTestMusicBrainz *self);

/* The next @n answers are of a shape Axis does not read. */
void
axis_test_musicbrainz_unreadable(
	AxisTestMusicBrainz *self,
	gint                 n
);

/* The next @n answers are a 500 of the service's. */
void
axis_test_musicbrainz_failing(
	AxisTestMusicBrainz *self,
	gint                 n
);

/* The next @n requests are never answered. */
void
axis_test_musicbrainz_hanging(
	AxisTestMusicBrainz *self,
	gint                 n
);

/* After @skip answers as usual, the next @n are a 503 with "Retry-After:
 * @wait_s" (0 for none to wait), as MusicBrainz asks an address to slow
 * down. */
void
axis_test_musicbrainz_busy(
	AxisTestMusicBrainz *self,
	gint                 skip,
	gint                 n,
	gint                 wait_s
);

/* The zone those 503s name (a string that lives as long as the stand-in;
 * %NULL: none, as at first): "global" when MusicBrainz is busy with
 * everyone's requests, anything of a test's own for this address's limit. */
void
axis_test_musicbrainz_busy_zone(
	AxisTestMusicBrainz *self,
	const gchar         *zone
);

/* From the next request on, one by one as @pattern says (a string that lives
 * as long as the stand-in): 'x' is turned away, a 503 with "Retry-After: 0"
 * and the zone, 'h' is never answered, and anything else is answered as usual, as is every request
 * past its end. */
void
axis_test_musicbrainz_busy_pattern(
	AxisTestMusicBrainz *self,
	const gchar         *pattern
);

/* The next @n answers come @ms milliseconds late (the stand-in answers one
 * request at a time). */
void
axis_test_musicbrainz_slow(
	AxisTestMusicBrainz *self,
	gint                 n,
	gint                 ms
);

/* From now on a request to @path (as "/ws/2/release-group") whose query
 * holds @query_part (%NULL: any query) is answered @status with @body, before
 * the fixtures are; the first such answer given wins.  For the made-up
 * artists of one test. */
void
axis_test_musicbrainz_answer(
	AxisTestMusicBrainz *self,
	const gchar         *path,
	const gchar         *query_part,
	guint                status,
	const gchar         *body
);

/* An album of a test's own, @title by @artist, the @n-th (from 1): its
 * release group has the id b5000000-0000-4000-8000-, then @n in 12 digits.  Once a test has
 * one, every search of release groups finds, of those albums and nothing
 * else, the ones whose title and credit its query matches as MusicBrainz's
 * search matches them: a phrase by the words after one another, words joined
 * by AND and OR in any order, and letters with a full stop between them
 * ("L.A.") as one word, which "l AND a" does not find.  A search for any of
 * some words ("(a OR b)") among one artist's albums ("arid:") finds those
 * whose titles have the most of them first.  Artists are numbered from 1 in
 * the order of their first album here, one for each name, with the id
 * a5000000-0000-4000-8000-, then the number in 12 digits, and each one's list
 * is all of its albums. */
void
axis_test_musicbrainz_group(
	AxisTestMusicBrainz *self,
	guint                n,
	const gchar         *title,
	const gchar         *artist
);

/* A release of the @n-th of those albums, "Official" or "Bootleg"
 * (@status), a CD of @n_songs songs, with a DVD of one film when @video; the
 * songs' titles and their lengths in milliseconds.  The @k-th has the id
 * c5000000-0000-4000-8000-, then @n and @k in 6 digits each. */
void
axis_test_musicbrainz_release(
	AxisTestMusicBrainz *self,
	guint                n,
	const gchar         *status,
	gboolean             video,
	const gchar *const  *songs,
	const gint64        *lengths,
	guint                n_songs
);

/* The answers of axis_test_musicbrainz_answer() given so far, ended. */
void
axis_test_musicbrainz_answers_clear(AxisTestMusicBrainz *self);

G_END_DECLS

#endif /* AXIS_TEST_MUSICBRAINZ_H */
