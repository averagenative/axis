/*
 * test-meta-unit.c - the metadata layer's parts that need no database: the
 * model's checks, the image header sniffer, the rate limiter, the fixture
 * provider's parser and the freshness rules
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Spec scenarios (metadata): Not an image (types and dimensions read from
 * the header, a type that lies refused), Malformed answer (an unreadable
 * answer is a failure, nothing partial), Rate limit and Told to wait (the
 * bucket's arithmetic, the pause, the back-off), and the freshness rules.
 */

#include <glib.h>
#include <string.h>

#include "axis-test-meta-fixture.h"
#include "axis-test-meta-fixture-parse.h"
#include "meta/axis-meta.h"
#include "meta/axis-meta-image.h"
#include "meta/axis-meta-limit.h"
#include "meta/axis-meta-model.h"
#include "meta/axis-meta-musicbrainz.h"
#include "meta/axis-meta-share.h"

/* ── The model ──────────────────────────────────────────────────── */

static void
test_identifiers(void)
{
	static const struct
	{
		const gchar *scheme;
		const gchar *value;
		gboolean     ok;
	} table[] = {
		{ "imdb", "tt0600003", TRUE },
		{ "imdb", "tt12345678", TRUE },
		{ "imdb", "tt123456", FALSE },
		{ "imdb", "nm0000206", FALSE },
		{ "imdb", "tt0600003 ", FALSE },
		{ "tmdb", "6003", TRUE },
		{ "tmdb", "0603", FALSE },
		{ "tmdb", "-6003", FALSE },
		{ "tmdb", "1234567890123", FALSE },
		{ "tvdb", "350001", TRUE },
		{ "fixture", "101", TRUE },
		{ "fixture", "a-b", FALSE },
		{ "fixture", "", FALSE },
		{ "x", "1", FALSE },
		{ "Imdb", "tt0600003", FALSE },
		{ "imdb", NULL, FALSE },
		{ NULL, "1", FALSE }
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(table); i++) {
		if (axis_meta_id_valid(table[i].scheme, table[i].value) != table[i].ok)
			g_error("identifier case %u: %s %s", i, table[i].scheme, table[i].value);
	}
}

static void
test_dates_refs_and_codes(void)
{
	g_assert_true(axis_meta_date_valid("1999-03-31"));
	g_assert_true(axis_meta_date_valid("2024-02-29"));
	g_assert_false(axis_meta_date_valid("2023-02-29"));
	g_assert_false(axis_meta_date_valid("1999-13-01"));
	g_assert_false(axis_meta_date_valid("1999-3-31"));
	g_assert_false(axis_meta_date_valid("1800-01-01"));
	g_assert_false(axis_meta_date_valid("1999-03-31T00"));
	g_assert_false(axis_meta_date_valid(NULL));

	g_assert_true(axis_meta_image_ref_valid("/p101.png"));
	g_assert_true(axis_meta_image_ref_valid("/a/b_c-d.jpg"));
	g_assert_false(axis_meta_image_ref_valid("p101.png"));
	g_assert_false(axis_meta_image_ref_valid("/"));
	g_assert_false(axis_meta_image_ref_valid("/a//b.png"));
	g_assert_false(axis_meta_image_ref_valid("/../etc/passwd"));
	g_assert_false(axis_meta_image_ref_valid("/a/./b.png"));
	g_assert_false(axis_meta_image_ref_valid("/a/"));
	g_assert_false(axis_meta_image_ref_valid("/a?b.png"));
	g_assert_false(axis_meta_image_ref_valid("/a%2fb.png"));
	g_assert_false(axis_meta_image_ref_valid("https://elsewhere/x.png"));

	g_assert_true(axis_meta_country_valid("DE"));
	g_assert_false(axis_meta_country_valid("de"));
	g_assert_true(axis_meta_language_valid("en"));
	g_assert_true(axis_meta_language_valid("deu"));
	g_assert_false(axis_meta_language_valid("EN"));
	g_assert_true(axis_meta_provider_name_valid("fixture"));
	g_assert_true(axis_meta_provider_name_valid("tmdb"));
	g_assert_false(axis_meta_provider_name_valid("fixture-b"));
	g_assert_false(axis_meta_provider_name_valid("12abc"));
	g_assert_false(axis_meta_provider_name_valid("abcdefghijklmnopq"));
}

static void
test_clean_text(void)
{
	g_autofree gchar *a = axis_meta_clean_text("  The\tMazework \n\n Reloaded  ", 100);
	g_autofree gchar *b = axis_meta_clean_text("\x01\x02 \x1b[31m", 100);
	g_autofree gchar *c = axis_meta_clean_text("abcdef", 3);
	g_autofree gchar *d = axis_meta_clean_text("bad \xff byte", 100);
	g_autofree gchar *e = axis_meta_clean_text("right\xe2\x80\xaeleft", 100);

	g_assert_cmpstr(a, ==, "The Mazework Reloaded");
	g_assert_cmpstr(b, ==, "[31m");
	g_assert_cmpstr(c, ==, "abc");
	g_assert_true(g_utf8_validate(d, -1, NULL));
	g_assert_null(strchr(d, '\xff'));
	/* A direction override is not kept. */
	g_assert_null(strstr(e, "\xe2\x80\xae"));
	g_assert_null(axis_meta_clean_text("   ", 10));
	g_assert_null(axis_meta_clean_text(NULL, 10));
}

static void
test_query_key(void)
{
	g_autofree gchar *a = axis_meta_query_key("The  Mazework");
	g_autofree gchar *b = axis_meta_query_key("the mazework ");
	g_autofree gchar *c = axis_meta_query_key("\xef\xbc\xb4\xef\xbd\x88\xef\xbd\x85 mazework");	/* full-width "The" */
	g_autofree gchar *long_text = g_strnfill(5000, 'x');
	g_autofree gchar *d = axis_meta_query_key(long_text);
	g_autofree gchar *sent = axis_meta_query_clean(long_text);
	g_autofree gchar *e = axis_meta_query_key("\xef\xb7\xba");	/* expands to 18 characters */

	g_assert_cmpstr(a, ==, b);
	g_assert_cmpstr(a, ==, c);
	g_assert_cmpuint(strlen(d), <=, 300);
	g_assert_cmpuint(g_utf8_strlen(sent, -1), ==, AXIS_META_QUERY_MAX_CHARS);
	g_assert_nonnull(e);
	g_assert_true(g_utf8_validate(e, -1, NULL));
	g_assert_null(axis_meta_query_key(" \t "));
}

static AxisMetaTitle *
good_title(void)
{
	AxisMetaTitle *title = axis_meta_title_new(AXIS_META_KIND_FILM);

	title->provider = g_strdup("fixture");
	title->provider_id = g_strdup("101");
	title->title = g_strdup("The Mazework");
	g_assert_true(axis_meta_title_add_id(title, "fixture", "101"));
	g_assert_true(axis_meta_title_add_id(title, "imdb", "tt0600003"));
	g_assert_false(axis_meta_title_add_id(title, "imdb", "tt0680000"));
	g_assert_false(axis_meta_title_add_id(title, "imdb", "bad"));
	return title;
}

static void
test_title_check(void)
{
	g_autoptr(AxisMetaTitle) title = good_title();
	g_autofree gchar *problem = NULL;

	g_assert_true(axis_meta_title_check(title, "fixture", &problem));
	g_assert_false(axis_meta_title_check(title, "other", NULL));

	g_free(title->title);
	title->title = g_strdup(" padded ");
	g_assert_false(axis_meta_title_check(title, "fixture", &problem));
	g_clear_pointer(&problem, g_free);
	g_free(title->title);
	title->title = g_strdup("The Mazework");

	title->year = 1500;
	g_assert_false(axis_meta_title_check(title, "fixture", NULL));
	title->year = 1999;
	title->poster_ref = g_strdup("/../x");
	g_assert_false(axis_meta_title_check(title, "fixture", NULL));
	g_clear_pointer(&title->poster_ref, g_free);
	title->release_date = g_strdup("1999-02-30");
	g_assert_false(axis_meta_title_check(title, "fixture", NULL));
	g_clear_pointer(&title->release_date, g_free);
	title->seasons = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_season_free);
	g_assert_false(axis_meta_title_check(title, "fixture", NULL));	/* a film has no seasons */
	g_clear_pointer(&title->seasons, g_ptr_array_unref);
	g_free(title->provider_id);
	title->provider_id = g_strdup("102");
	g_assert_false(axis_meta_title_check(title, "fixture", NULL));	/* not its own id */
}

/* ── The image sniffer ──────────────────────────────────────────── */

static void
test_sniff_accepted(void)
{
	g_autoptr(GBytes) png = axis_test_meta_png();
	g_autoptr(GBytes) jpeg = axis_test_meta_jpeg(500, 750, 2000);
	g_autoptr(GBytes) webp = axis_test_meta_webp(342, 513, 600);
	AxisMetaImageInfo info;
	gsize n;
	const guint8 *data;

	data = g_bytes_get_data(png, &n);
	g_assert_true(axis_meta_image_sniff(data, n, &info));
	g_assert_cmpint(info.type, ==, AXIS_META_IMAGE_PNG);
	g_assert_cmpuint(info.width, ==, 180);
	g_assert_cmpuint(info.height, ==, 180);

	data = g_bytes_get_data(jpeg, &n);
	g_assert_true(axis_meta_image_sniff(data, n, &info));
	g_assert_cmpint(info.type, ==, AXIS_META_IMAGE_JPEG);
	g_assert_cmpuint(info.width, ==, 500);
	g_assert_cmpuint(info.height, ==, 750);

	data = g_bytes_get_data(webp, &n);
	g_assert_true(axis_meta_image_sniff(data, n, &info));
	g_assert_cmpint(info.type, ==, AXIS_META_IMAGE_WEBP);
	g_assert_cmpuint(info.width, ==, 342);
	g_assert_cmpuint(info.height, ==, 513);
}

/* A copy of @bytes, and its length (order of evaluation matters). */
static guint8 *
copy_of(
	GBytes *bytes,
	gsize  *length
){
	gconstpointer data = g_bytes_get_data(bytes, length);

	return g_memdup2(data, *length);
}

static void
test_sniff_refused(void)
{
	static const gchar html[] = "<!DOCTYPE html><html><script>alert(1)</script></html>";
	static const guint8 png_sig_only[] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
	g_autoptr(GBytes) png = axis_test_meta_png();
	g_autoptr(GBytes) jpeg = axis_test_meta_jpeg(500, 750, 2000);
	g_autoptr(GBytes) webp = axis_test_meta_webp(342, 513, 600);
	AxisMetaImageInfo info;
	guint8 *copy;
	gsize n;

	g_assert_false(axis_meta_image_sniff((const guint8 *)html, sizeof(html) - 1, &info));
	g_assert_cmpint(info.type, ==, AXIS_META_IMAGE_NONE);
	g_assert_false(axis_meta_image_sniff(png_sig_only, sizeof(png_sig_only), &info));
	g_assert_false(axis_meta_image_sniff(NULL, 0, &info));

	/* A PNG whose IHDR says width 0. */
	copy = copy_of(png, &n);
	memset(copy + 16, 0, 4);
	g_assert_false(axis_meta_image_sniff(copy, n, &info));
	g_free(copy);
	/* A PNG with a colour type it cannot have. */
	copy = copy_of(png, &n);
	copy[25] = 5;
	g_assert_false(axis_meta_image_sniff(copy, n, &info));
	g_free(copy);

	/* A JPEG whose frame header is cut off, and one with a scan first. */
	g_assert_false(axis_meta_image_sniff(g_bytes_get_data(jpeg, NULL), 28, &info));
	copy = copy_of(jpeg, &n);
	copy[21] = 0xDA;
	g_assert_false(axis_meta_image_sniff(copy, n, &info));
	g_free(copy);
	/* Zero height. */
	copy = copy_of(jpeg, &n);
	copy[25] = 0;
	copy[26] = 0;
	g_assert_false(axis_meta_image_sniff(copy, n, &info));
	g_free(copy);

	/* A WebP whose RIFF says it is longer than it is. */
	copy = copy_of(webp, &n);
	g_assert_false(axis_meta_image_sniff(copy, n - 1, &info));
	copy[20] = 0x2E;	/* not the VP8L signature */
	g_assert_false(axis_meta_image_sniff(copy, n, &info));
	g_free(copy);

	g_assert_cmpint(axis_meta_image_type_from_mime("image/jpg"), ==, AXIS_META_IMAGE_JPEG);
	g_assert_cmpint(axis_meta_image_type_from_mime("IMAGE/PNG"), ==, AXIS_META_IMAGE_PNG);
	g_assert_cmpint(axis_meta_image_type_from_mime("image/svg+xml"), ==, AXIS_META_IMAGE_NONE);
	g_assert_cmpint(axis_meta_image_type_from_mime("text/html"), ==, AXIS_META_IMAGE_NONE);
}

/* ── The limiter ────────────────────────────────────────────────── */

static void
test_gcra(void)
{
	gint64 tat = 0;
	const gint64 interval = 200000;	/* 5 a second */

	/* A burst of two at once, then one every interval. */
	g_assert_cmpint(axis_meta_gcra(&tat, 1000000, interval, 2, TRUE), ==, 1000000);
	g_assert_cmpint(axis_meta_gcra(&tat, 1000000, interval, 2, TRUE), ==, 1000000);
	g_assert_cmpint(axis_meta_gcra(&tat, 1000000, interval, 2, TRUE), ==, 1200000);
	g_assert_cmpint(axis_meta_gcra(&tat, 1200000, interval, 2, TRUE), ==, 1200000);
	g_assert_cmpint(axis_meta_gcra(&tat, 1200000, interval, 2, FALSE), ==, 1400000);
	/* After a quiet spell the burst is back, never more. */
	g_assert_cmpint(axis_meta_gcra(&tat, 9000000, interval, 2, TRUE), ==, 9000000);
	g_assert_cmpint(axis_meta_gcra(&tat, 9000000, interval, 2, TRUE), ==, 9000000);
	g_assert_cmpint(axis_meta_gcra(&tat, 9000000, interval, 2, TRUE), ==, 9200000);
}

static void
test_limiter_rate(void)
{
	AxisMetaLimiter *limiter = axis_meta_limiter_new(20.0, 1);
	gint64 start = g_get_monotonic_time();
	guint i;

	for (i = 0; i < 10; i++)
		g_assert_cmpint(axis_meta_limiter_acquire(limiter, G_MAXINT64, NULL, NULL), ==, AXIS_META_LIMIT_OK);
	/* Ten at 20 a second with no burst: nine intervals of 50 ms. */
	g_assert_cmpint(g_get_monotonic_time() - start, >=, 440000);
	/* With a deadline that comes first, no wait. */
	g_assert_cmpint(axis_meta_limiter_acquire(limiter, g_get_monotonic_time(), NULL, NULL), ==,
		AXIS_META_LIMIT_DEADLINE);
	axis_meta_limiter_free(limiter);
}

/* A request that spent 8 seconds opening its connection after its turn: the
 * next one's turn is an interval after it went out, not at once. */
static void
test_limiter_sent_late(void)
{
	AxisMetaLimiter *limiter = axis_meta_limiter_new(AXIS_META_MUSICBRAINZ_RATE, 1);
	gint64 sent = g_get_monotonic_time() + 8 * G_USEC_PER_SEC;
	gint64 interval = (gint64)AXIS_META_MUSICBRAINZ_INTERVAL_MS * 1000;

	g_assert_cmpint(axis_meta_limiter_acquire(limiter, g_get_monotonic_time(), NULL, NULL), ==, AXIS_META_LIMIT_OK);
	axis_meta_limiter_sent(limiter, sent);
	/* (A deadline before its turn ends the wait at once: nothing sleeps.) */
	g_assert_cmpint(axis_meta_limiter_acquire(limiter, sent + interval - 1000, NULL, NULL), ==,
		AXIS_META_LIMIT_DEADLINE);
	axis_meta_limiter_free(limiter);
}

static gpointer
be_out(gpointer data)
{
	AxisMetaLimiter *limiter = data;

	g_usleep(600000);
	axis_meta_limiter_sent(limiter, g_get_monotonic_time());
	axis_meta_limiter_done(limiter);
	return NULL;
}

/* A request sent alone: no other gets its turn while it is out, however long
 * ago its own was, but waits, no longer than it may; then it has the time it
 * came with for its turn, an interval after the one before was sent. */
static void
test_limiter_alone(void)
{
	AxisMetaLimiter *limiter = axis_meta_limiter_new(10.0, 1);
	gint64 start = g_get_monotonic_time();
	GThread *thread;

	g_assert_cmpint(axis_meta_limiter_acquire_alone(limiter, FALSE, start, start, NULL, NULL), ==, AXIS_META_LIMIT_OK);
	thread = g_thread_new("out", be_out, limiter);
	g_assert_cmpint(axis_meta_limiter_acquire_alone(limiter, TRUE, start + 200000, start + 200000, NULL, NULL), ==,
		AXIS_META_LIMIT_DEADLINE);
	/* (A picture's, which goes to another host, does not wait.) */
	g_assert_cmpint(axis_meta_limiter_acquire(limiter, start + 300000, NULL, NULL), ==, AXIS_META_LIMIT_OK);
	g_assert_cmpint(axis_meta_limiter_acquire_alone(limiter, TRUE, start + 500000, start + 20 * G_USEC_PER_SEC, NULL,
		NULL), ==, AXIS_META_LIMIT_OK);
	g_assert_cmpint(g_get_monotonic_time() - start, >=, 700000);
	g_thread_join(thread);
	axis_meta_limiter_free(limiter);
}

typedef struct
{
	AxisMetaLimiter *limiter;
	gboolean         last;
	gint            *turns;		/* atomic */
	gint             turn;		/* which turn this one had, from 1 */
} Turn;

static gpointer
take_turn(gpointer data)
{
	Turn *turn = data;
	const gint64 until = g_get_monotonic_time() + 20 * G_USEC_PER_SEC;

	g_assert_cmpint(turn->last ? axis_meta_limiter_acquire_alone_last(turn->limiter, until, NULL, NULL) :
		axis_meta_limiter_acquire_alone(turn->limiter, FALSE, until, until, NULL, NULL), ==, AXIS_META_LIMIT_OK);
	turn->turn = g_atomic_int_add(turn->turns, 1) + 1;
	axis_meta_limiter_done(turn->limiter);
	return NULL;
}

/* (add-title-search-api.)  What goes last has its turn after everything that
 * waits, the background too, though it came first; with nobody waiting it has
 * the next one. */
static void
test_limiter_last(void)
{
	AxisMetaLimiter *limiter = axis_meta_limiter_new(20.0, 1);
	guint round;
	guint i;

	/* (Several rounds: without the rule it would be last in some by chance.) */
	for (round = 0; round < 6; round++) {
		Turn turns[4] = { { 0 } };
		GThread *threads[4];
		gint had = 0;

		/* One is out, so that they all wait. */
		g_assert_cmpint(axis_meta_limiter_acquire_alone(limiter, FALSE, G_MAXINT64, G_MAXINT64, NULL, NULL), ==,
			AXIS_META_LIMIT_OK);
		for (i = 0; i < 4; i++) {
			turns[i].limiter = limiter;
			turns[i].last = i == 0;
			turns[i].turns = &had;
			threads[i] = g_thread_new("turn", take_turn, &turns[i]);
			g_usleep(50000);
		}
		axis_meta_limiter_done(limiter);
		for (i = 0; i < 4; i++)
			g_thread_join(threads[i]);
		g_assert_cmpint(turns[0].turn, ==, 4);
	}
	g_assert_cmpint(axis_meta_limiter_acquire_alone_last(limiter, g_get_monotonic_time() + G_USEC_PER_SEC, NULL, NULL), ==,
		AXIS_META_LIMIT_OK);
	axis_meta_limiter_done(limiter);
	axis_meta_limiter_free(limiter);
}

/* MusicBrainz's pace: one request every AXIS_META_MUSICBRAINZ_INTERVAL_MS,
 * clearly under its one a second, with no burst; and a request sent again
 * after MusicBrainz asked Axis to wait, once the wait is over, still keeps
 * that interval after the one before (the repeat counts in the pace). */
static void
test_limiter_musicbrainz_pace(void)
{
	const gint64 interval = (gint64)AXIS_META_MUSICBRAINZ_INTERVAL_MS * 1000;
	AxisMetaLimiter *limiter = axis_meta_limiter_new(AXIS_META_MUSICBRAINZ_RATE, 1);
	AxisMetaLimitStatus status;
	gint64 tat = 0;
	gint64 start;

	g_assert_cmpint(interval, ==, 1250000);
	g_assert_cmpint(AXIS_META_MUSICBRAINZ_HOUR, ==, 2880);
	/* The arithmetic: one at once, the next not before the interval. */
	g_assert_cmpint(axis_meta_gcra(&tat, 0, interval, 1, TRUE), ==, 0);
	g_assert_cmpint(axis_meta_gcra(&tat, interval - 1, interval, 1, FALSE), ==, interval);
	g_assert_cmpint(axis_meta_gcra(&tat, interval, interval, 1, TRUE), ==, interval);

	memset(&status, 0, sizeof(status));
	axis_meta_limiter_get_status(limiter, &status);
	g_assert_cmpfloat(status.rate, ==, 0.8);
	g_assert_cmpuint(status.burst, ==, 1);
	axis_meta_limit_status_clear(&status);
	start = g_get_monotonic_time();
	g_assert_cmpint(axis_meta_limiter_acquire(limiter, G_MAXINT64, NULL, NULL), ==, AXIS_META_LIMIT_OK);
	/* The next is not due before the interval: refused at once by a
	 * deadline short of it. */
	g_assert_cmpint(axis_meta_limiter_acquire(limiter, start + interval - 20000, NULL, NULL), ==,
		AXIS_META_LIMIT_DEADLINE);
	/* Asked to wait a second (a 503 with Retry-After: 1), and the wait
	 * over: the repeat is not due before the interval either. */
	axis_meta_limiter_pause(limiter, 1, "asked to wait");
	axis_meta_limiter_skip_waits(limiter);
	g_assert_cmpint(axis_meta_limiter_acquire(limiter, start + interval - 20000, NULL, NULL), ==,
		AXIS_META_LIMIT_DEADLINE);
	/* (Nor after a wait of none, Retry-After: 0.) */
	axis_meta_limiter_pause(limiter, 0, "asked to wait");
	g_assert_cmpint(axis_meta_limiter_acquire(limiter, start + interval - 20000, NULL, NULL), ==,
		AXIS_META_LIMIT_DEADLINE);
	axis_meta_limiter_free(limiter);
}

static void
test_limiter_pause_and_backoff(void)
{
	AxisMetaLimiter *limiter = axis_meta_limiter_new(50.0, 5);
	AxisMetaLimitStatus status;
	gint64 until = 0;
	gint64 start;

	axis_meta_limiter_pause(limiter, 1, "asked to wait");
	start = g_get_monotonic_time();
	/* Refused at once when the pause outlasts the deadline. */
	g_assert_cmpint(axis_meta_limiter_acquire(limiter, start + 200000, NULL, &until), ==, AXIS_META_LIMIT_PAUSED);
	g_assert_cmpint(g_get_monotonic_time() - start, <, 100000);
	g_assert_cmpint(until, >, g_get_real_time());
	/* Waited for when the deadline allows. */
	g_assert_cmpint(axis_meta_limiter_acquire(limiter, start + 3 * G_USEC_PER_SEC, NULL, NULL), ==,
		AXIS_META_LIMIT_OK);
	g_assert_cmpint(g_get_monotonic_time() - start, >=, 900000);

	/* One failure is not a back-off; two are; an answer ends it. */
	axis_meta_limiter_failed(limiter, "first");
	memset(&status, 0, sizeof(status));
	axis_meta_limiter_get_status(limiter, &status);
	g_assert_cmpuint(status.failures, ==, 1);
	g_assert_cmpint(status.backoff_until_us, ==, 0);
	axis_meta_limit_status_clear(&status);
	axis_meta_limiter_failed(limiter, "second");
	axis_meta_limiter_get_status(limiter, &status);
	g_assert_cmpint(status.backoff_until_us, >, g_get_real_time());
	g_assert_cmpstr(status.last_error, ==, "second");
	axis_meta_limit_status_clear(&status);
	g_assert_cmpint(axis_meta_limiter_acquire(limiter, g_get_monotonic_time() + 100000, NULL, NULL), ==,
		AXIS_META_LIMIT_PAUSED);
	axis_meta_limiter_answered(limiter);
	g_assert_cmpint(axis_meta_limiter_acquire(limiter, g_get_monotonic_time() + 100000, NULL, NULL), ==,
		AXIS_META_LIMIT_OK);

	/* Their time passed (a test's hook): the pause and the back-off are
	 * over, and the failures in a row are kept, so the next one backs off
	 * for longer (10 s, not 5). */
	axis_meta_limiter_failed(limiter, "third");
	axis_meta_limiter_failed(limiter, "fourth");
	axis_meta_limiter_pause(limiter, 30, "asked to wait");
	axis_meta_limiter_skip_waits(limiter);
	axis_meta_limiter_get_status(limiter, &status);
	g_assert_cmpuint(status.failures, ==, 2);
	g_assert_cmpint(status.backoff_until_us, ==, 0);
	g_assert_cmpint(status.paused_until_us, ==, 0);
	axis_meta_limit_status_clear(&status);
	g_assert_cmpint(axis_meta_limiter_acquire(limiter, g_get_monotonic_time() + 100000, NULL, NULL), ==,
		AXIS_META_LIMIT_OK);
	axis_meta_limiter_failed(limiter, "fifth");
	axis_meta_limiter_get_status(limiter, &status);
	g_assert_cmpint(status.backoff_until_us, >, g_get_real_time() + (AXIS_META_LIMIT_BACKOFF_BASE_S + 1) *
		G_USEC_PER_SEC);
	axis_meta_limit_status_clear(&status);
	axis_meta_limiter_free(limiter);
}

typedef struct
{
	GCancellable *cancellable;
} Canceller;

static gpointer
cancel_soon(gpointer data)
{
	Canceller *c = data;

	g_usleep(100000);
	g_cancellable_cancel(c->cancellable);
	return NULL;
}

static void
test_limiter_cancel(void)
{
	AxisMetaLimiter *limiter = axis_meta_limiter_new(1.0, 1);
	g_autoptr(GCancellable) cancellable = g_cancellable_new();
	Canceller c = { cancellable };
	GThread *thread;
	gint64 start;

	axis_meta_limiter_pause(limiter, 30, NULL);
	thread = g_thread_new("cancel", cancel_soon, &c);
	start = g_get_monotonic_time();
	g_assert_cmpint(axis_meta_limiter_acquire(limiter, G_MAXINT64, cancellable, NULL), ==, AXIS_META_LIMIT_CANCELLED);
	g_assert_cmpint(g_get_monotonic_time() - start, <, 2 * G_USEC_PER_SEC);
	g_thread_join(thread);
	axis_meta_limiter_free(limiter);
}

/* ── The fixture provider's parser ──────────────────────────────── */

static gchar *
read_fixture(
	const gchar *name,
	gsize       *length
){
	g_autofree gchar *path = g_build_filename("tests/fixtures/meta", name, NULL);
	gchar *data = NULL;
	g_autoptr(GError) error = NULL;

	if (!g_file_get_contents(path, &data, length, &error))
		g_error("%s", error->message);
	return data;
}

static void
test_fixture_results(void)
{
	gsize length = 0;
	g_autofree gchar *data = read_fixture("search-film.json", &length);
	g_autoptr(GPtrArray) titles = NULL;
	g_autoptr(GError) error = NULL;
	guint i;

	g_assert_true(axis_test_meta_fixture_parse_results("fixture", AXIS_META_KIND_FILM, data, length, &titles, &error));
	/* The entry without a title, the series and the string are left out. */
	g_assert_cmpuint(titles->len, ==, 3);
	for (i = 0; i < titles->len; i++) {
		const AxisMetaTitle *title = g_ptr_array_index(titles, i);
		g_autofree gchar *problem = NULL;

		if (!axis_meta_title_check(title, "fixture", &problem))
			g_error("result %u fails its check: %s", i, problem);
		g_assert_null(title->genres);
		g_assert_null(title->alt_titles);
	}
	g_assert_cmpstr(((AxisMetaTitle *)g_ptr_array_index(titles, 2))->provider_id, ==, "103");
	g_assert_cmpstr(axis_meta_title_get_id(g_ptr_array_index(titles, 0), "imdb"), ==, "tt0600003");
}

static void
test_fixture_title_and_season(void)
{
	gsize length = 0;
	g_autofree gchar *film = read_fixture("title-film-101.json", &length);
	g_autofree gchar *series = NULL;
	g_autofree gchar *season = NULL;
	g_autoptr(AxisMetaTitle) title = NULL;
	g_autoptr(AxisMetaTitle) show = NULL;
	g_autoptr(AxisMetaSeason) two = NULL;
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_test_meta_fixture_parse_title("fixture", AXIS_META_KIND_FILM, film, length, &title, &error));
	g_assert_true(axis_meta_title_check(title, "fixture", NULL));
	g_assert_cmpuint(title->genres->len, ==, 2);
	g_assert_cmpuint(title->alt_titles->len, ==, 2);
	g_assert_cmpint(title->status, ==, AXIS_META_STATUS_RELEASED);
	g_assert_cmpstr(title->release_date, ==, "1999-03-31");
	/* Asked for a series, the film is not one. */
	g_assert_false(axis_test_meta_fixture_parse_title("fixture", AXIS_META_KIND_SERIES, film, length, &show, &error));
	g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNREADABLE);
	g_clear_error(&error);

	series = read_fixture("title-series-201.json", &length);
	g_assert_true(axis_test_meta_fixture_parse_title("fixture", AXIS_META_KIND_SERIES, series, length, &show, &error));
	g_assert_true(axis_meta_title_check(show, "fixture", NULL));
	g_assert_cmpuint(show->seasons->len, ==, 2);

	season = read_fixture("season-201-2.json", &length);
	g_assert_true(axis_test_meta_fixture_parse_season(2, season, length, &two, &error));
	g_assert_true(axis_meta_season_check(two, NULL));
	g_assert_cmpuint(two->episodes->len, ==, 2);
	g_clear_pointer(&two, axis_meta_season_free);
	g_assert_false(axis_test_meta_fixture_parse_season(3, season, length, &two, &error));
	g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNREADABLE);
}

static void
test_fixture_malformed(void)
{
	static const gchar *const bad[] = {
		"", "{not json", "[]", "{\"results\": 3}", "{\"results\": [", "null", "\"text\"", NULL
	};
	guint i;

	for (i = 0; bad[i] != NULL; i++) {
		g_autoptr(GPtrArray) titles = NULL;
		g_autoptr(AxisMetaTitle) title = NULL;
		g_autoptr(GError) error = NULL;

		g_assert_false(axis_test_meta_fixture_parse_results("fixture", AXIS_META_KIND_FILM, bad[i], strlen(bad[i]),
			&titles, &error));
		g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNREADABLE);
		g_assert_null(titles);
		g_clear_error(&error);
		g_assert_false(axis_test_meta_fixture_parse_title("fixture", AXIS_META_KIND_FILM, bad[i], strlen(bad[i]),
			&title, &error));
		g_assert_null(title);
	}
}

/* ── Freshness ──────────────────────────────────────────────────── */

static void
test_freshness_rules(void)
{
	AxisMetaFreshness f;
	g_autoptr(AxisMetaTitle) film = axis_meta_title_new(AXIS_META_KIND_FILM);
	g_autoptr(AxisMetaTitle) series = axis_meta_title_new(AXIS_META_KIND_SERIES);

	f.search = 1;
	f.unreleased = 2;
	f.released = 3;
	f.ended = 4;
	f.current_season = 5;
	f.negative = 6;
	f.viewed = 7;
	f.home_watch_days = 0;

	film->status = AXIS_META_STATUS_RELEASED;
	g_assert_cmpint(axis_meta_title_period(film, &f, "2026-11-13"), ==, 3);
	film->status = AXIS_META_STATUS_UPCOMING;
	g_assert_cmpint(axis_meta_title_period(film, &f, "2026-11-13"), ==, 2);
	film->status = AXIS_META_STATUS_UNKNOWN;
	g_assert_cmpint(axis_meta_title_period(film, &f, "2026-11-13"), ==, 2);
	film->release_date = g_strdup("2027-01-01");
	g_assert_cmpint(axis_meta_title_period(film, &f, "2026-11-13"), ==, 2);
	g_free(film->release_date);
	film->release_date = g_strdup("2026-11-13");
	g_assert_cmpint(axis_meta_title_period(film, &f, "2026-11-13"), ==, 3);

	/* (home-release-date.)  Released, but less than the watch's days ago
	 * and with no date to buy or stream that has come: as unreleased, so
	 * that one TMDb adds is seen within a day. */
	f.home_watch_days = 90;
	film->status = AXIS_META_STATUS_RELEASED;
	g_free(film->release_date);
	film->release_date = g_strdup("2026-10-01");
	g_assert_cmpint(axis_meta_title_period(film, &f, "2026-11-13"), ==, 2);
	/* A date ahead: still watched. */
	film->home_release_date = g_strdup("2026-12-01");
	g_assert_cmpint(axis_meta_title_period(film, &f, "2026-11-13"), ==, 2);
	/* Its date has come (today counts): released. */
	g_free(film->home_release_date);
	film->home_release_date = g_strdup("2026-11-13");
	g_assert_cmpint(axis_meta_title_period(film, &f, "2026-11-13"), ==, 3);
	g_clear_pointer(&film->home_release_date, g_free);
	/* The watch is over (2026-10-01 plus 90 days is 2026-12-30). */
	g_assert_cmpint(axis_meta_title_period(film, &f, "2026-12-30"), ==, 3);
	g_assert_cmpint(axis_meta_title_period(film, &f, "2026-12-29"), ==, 2);
	/* No watch: as before. */
	f.home_watch_days = 0;
	g_assert_cmpint(axis_meta_title_period(film, &f, "2026-11-13"), ==, 3);
	/* No first release date: released by its status, as before. */
	f.home_watch_days = 90;
	g_clear_pointer(&film->release_date, g_free);
	g_assert_cmpint(axis_meta_title_period(film, &f, "2026-11-13"), ==, 3);
	/* Not released: unreleased, whatever the home date says. */
	film->status = AXIS_META_STATUS_UPCOMING;
	film->home_release_date = g_strdup("2026-01-01");
	g_assert_cmpint(axis_meta_title_period(film, &f, "2026-11-13"), ==, 2);

	series->status = AXIS_META_STATUS_CONTINUING;
	g_assert_cmpint(axis_meta_title_period(series, &f, "2026-11-13"), ==, 2);
	series->status = AXIS_META_STATUS_UNKNOWN;
	g_assert_cmpint(axis_meta_title_period(series, &f, "2026-11-13"), ==, 2);
	series->status = AXIS_META_STATUS_ENDED;
	g_assert_cmpint(axis_meta_title_period(series, &f, "2026-11-13"), ==, 4);
}

/* A picture leaves half of the burst: with five of ten taken by pictures, no
 * more go, and five questions still go at once. */
static void
test_limiter_spare(void)
{
	AxisMetaLimiter *limiter = axis_meta_limiter_new(0.01, 10);
	gint64 now = g_get_monotonic_time();
	gint64 later = now + 60 * G_USEC_PER_SEC;
	guint i;

	for (i = 0; i < 5; i++)
		g_assert_cmpint(axis_meta_limiter_acquire_full(limiter, later, now, NULL, NULL), ==, AXIS_META_LIMIT_OK);
	g_assert_cmpint(axis_meta_limiter_acquire_full(limiter, later, now, NULL, NULL), ==, AXIS_META_LIMIT_DEADLINE);
	for (i = 0; i < 5; i++)
		g_assert_cmpint(axis_meta_limiter_acquire(limiter, now, NULL, NULL), ==, AXIS_META_LIMIT_OK);
	g_assert_cmpint(axis_meta_limiter_acquire(limiter, now, NULL, NULL), ==, AXIS_META_LIMIT_DEADLINE);
	axis_meta_limiter_free(limiter);
	/* A bucket of one still lets a picture through. */
	limiter = axis_meta_limiter_new(0.01, 1);
	now = g_get_monotonic_time();
	g_assert_cmpint(axis_meta_limiter_acquire_full(limiter, now + 60 * G_USEC_PER_SEC, now, NULL, NULL), ==,
		AXIS_META_LIMIT_OK);
	axis_meta_limiter_free(limiter);
}

/* A picture that has waited long enough takes any token, and not before; and
 * its wait is not longer than it may be. */
static void
test_limiter_patience(void)
{
	AxisMetaLimiter *limiter = axis_meta_limiter_new(0.01, 10);
	gint64 now = g_get_monotonic_time();
	guint i;

	for (i = 0; i < 6; i++)
		g_assert_cmpint(axis_meta_limiter_acquire(limiter, now, NULL, NULL), ==, AXIS_META_LIMIT_OK);
	g_assert_cmpint(axis_meta_limiter_acquire_full(limiter, now + 60 * G_USEC_PER_SEC, now + G_USEC_PER_SEC, NULL, NULL),
		==, AXIS_META_LIMIT_DEADLINE);
	now = g_get_monotonic_time();
	g_assert_cmpint(axis_meta_limiter_acquire_full(limiter, now + 200 * 1000, now + 60 * G_USEC_PER_SEC, NULL, NULL), ==,
		AXIS_META_LIMIT_OK);
	g_assert_cmpint(g_get_monotonic_time() - now, >=, 200 * 1000);
	axis_meta_limiter_free(limiter);
}

/* ── The people's share of look-ups of books ────────────────────── */

#define SHARE_NOW G_GINT64_CONSTANT(1795521600000000)	/* noon, UTC */

static void
test_share_minute(void)
{
	g_autoptr(AxisMetaShare) share = axis_meta_share_new();
	gint64 now = 50 * G_USEC_PER_SEC;
	gint64 wait;
	guint i;

	/* Three searches at once, and then one each ten seconds. */
	for (i = 0; i < 3; i++)
		g_assert_cmpint(axis_meta_share_take(share, 1, AXIS_META_SHARE_SEARCH, now, SHARE_NOW), ==, 0);
	wait = axis_meta_share_take(share, 1, AXIS_META_SHARE_SEARCH, now, SHARE_NOW);
	g_assert_cmpint(wait, >, 9 * G_USEC_PER_SEC);
	g_assert_cmpint(wait, <=, 10 * G_USEC_PER_SEC);
	/* A refusal takes nothing: the wait does not grow. */
	g_assert_cmpint(axis_meta_share_take(share, 1, AXIS_META_SHARE_SEARCH, now, SHARE_NOW), ==, wait);
	/* All of them together have the same nine at once, and one more search
	 * each six seconds: another person waits that long. */
	wait = axis_meta_share_take(share, 2, AXIS_META_SHARE_SEARCH, now, SHARE_NOW);
	g_assert_cmpint(wait, >, 5 * G_USEC_PER_SEC);
	g_assert_cmpint(wait, <=, 6 * G_USEC_PER_SEC);
	g_assert_cmpint(axis_meta_share_take(share, 2, AXIS_META_SHARE_SEARCH, now + wait, SHARE_NOW), ==, 0);
	/* A minute later everything is whole: nine, of any kind. */
	now += 2 * 60 * G_USEC_PER_SEC;
	for (i = 0; i < 9; i++)
		g_assert_cmpint(axis_meta_share_take(share, 3, AXIS_META_SHARE_OTHER, now, SHARE_NOW), ==, 0);
	g_assert_cmpint(axis_meta_share_take(share, 3, AXIS_META_SHARE_OTHER, now, SHARE_NOW), >, 0);
	/* In a minute without pause: 18 more for one person, 30 for all. */
	{
		gint64 end = now + 60 * G_USEC_PER_SEC;
		gint64 at = now;
		guint one = 0;
		guint all = 0;

		for (; at <= end; at += G_USEC_PER_SEC / 10) {
			one += axis_meta_share_take(share, 3, AXIS_META_SHARE_OTHER, at, SHARE_NOW) == 0 ? 1 : 0;
			all += axis_meta_share_take(share, 4, AXIS_META_SHARE_OTHER, at, SHARE_NOW) == 0 ? 1 : 0;
		}
		all += one;
		g_assert_cmpuint(one, <=, 18);
		g_assert_cmpuint(all, >=, 28);
		g_assert_cmpuint(all, <=, 30);
	}
}

static void
test_share_day(void)
{
	g_autoptr(AxisMetaShare) share = axis_meta_share_new();
	gint64 now = 0;
	gint64 wait;
	guint taken = 0;
	guint person;

	/* One person's day: 500 questions, at any pace. */
	while (axis_meta_share_take(share, 1, AXIS_META_SHARE_OTHER, now, SHARE_NOW) == 0) {
		taken++;
		now += 60 * G_USEC_PER_SEC;
	}
	g_assert_cmpuint(taken, ==, AXIS_META_SHARE_PERSON_A_DAY);
	/* Until the UTC day turns. */
	wait = axis_meta_share_take(share, 1, AXIS_META_SHARE_OTHER, now, SHARE_NOW);
	g_assert_cmpint(wait, ==, G_GINT64_CONSTANT(12) * 3600 * G_USEC_PER_SEC);
	/* All of them together: 1,500. */
	for (person = 2; person < 9; person++) {
		while (axis_meta_share_take(share, person, AXIS_META_SHARE_OTHER, now, SHARE_NOW) == 0) {
			taken++;
			now += 60 * G_USEC_PER_SEC;
		}
	}
	g_assert_cmpuint(taken, ==, AXIS_META_SHARE_ALL_A_DAY);
	g_assert_cmpint(axis_meta_share_take(share, 1, AXIS_META_SHARE_OTHER, now, SHARE_NOW + wait), ==, 0);
}

/* How long somebody would wait is what a take would say, and takes nothing. */
static void
test_share_wait(void)
{
	g_autoptr(AxisMetaShare) share = axis_meta_share_new();
	const gint64 now = 50 * G_USEC_PER_SEC;
	const gint64 hours = G_GINT64_CONSTANT(3600) * G_USEC_PER_SEC;
	gint64 wait;
	guint i;

	for (i = 0; i < 3; i++) {
		/* (Also of somebody nothing is remembered of, however often.) */
		g_assert_cmpint(axis_meta_share_wait(share, 1, AXIS_META_SHARE_SEARCH, now, SHARE_NOW), ==, 0);
		g_assert_cmpint(axis_meta_share_wait(share, 1, AXIS_META_SHARE_SEARCH, now, SHARE_NOW), ==, 0);
		g_assert_cmpint(axis_meta_share_take(share, 1, AXIS_META_SHARE_SEARCH, now, SHARE_NOW), ==, 0);
	}
	wait = axis_meta_share_wait(share, 1, AXIS_META_SHARE_SEARCH, now, SHARE_NOW);
	g_assert_cmpint(wait, >, 0);
	g_assert_cmpint(axis_meta_share_take(share, 1, AXIS_META_SHARE_SEARCH, now, SHARE_NOW), ==, wait);
	/* All of them together have asked as much: another person waits too. */
	wait = axis_meta_share_wait(share, 2, AXIS_META_SHARE_SEARCH, now, SHARE_NOW);
	g_assert_cmpint(wait, >, 0);
	g_assert_cmpint(axis_meta_share_wait(share, 2, AXIS_META_SHARE_SEARCH, now + wait, SHARE_NOW), ==, 0);
	/* The day's end, and the day after it. */
	for (i = 9; i < AXIS_META_SHARE_PERSON_A_DAY; i++)
		g_assert_cmpint(axis_meta_share_take(share, 1, AXIS_META_SHARE_OTHER, now + (gint64)i * 60 * G_USEC_PER_SEC,
			SHARE_NOW), ==, 0);
	g_assert_cmpint(axis_meta_share_wait(share, 1, AXIS_META_SHARE_OTHER, now + hours * 24, SHARE_NOW), ==, 12 * hours);
	g_assert_cmpint(axis_meta_share_wait(share, 1, AXIS_META_SHARE_OTHER, now + hours * 24, SHARE_NOW + 12 * hours), ==,
		0);
}

static void
test_share_words(void)
{
	g_autofree gchar *soon = axis_meta_share_words(19 * G_USEC_PER_SEC + 1);
	g_autofree gchar *one = axis_meta_share_words(1);
	g_autofree gchar *day = axis_meta_share_words(G_GINT64_CONSTANT(7) * 3600 * G_USEC_PER_SEC);

	g_assert_cmpstr(soon, ==, "Axis cannot look up more books for you right now. Try again in 20 seconds");
	g_assert_cmpstr(one, ==, "Axis cannot look up more books for you right now. Try again in 1 second");
	g_assert_cmpstr(day, ==, "Axis cannot look up more books for you today. Try again tomorrow");
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);

	g_test_add_func("/meta-unit/model/identifiers", test_identifiers);
	g_test_add_func("/meta-unit/model/dates-refs-codes", test_dates_refs_and_codes);
	g_test_add_func("/meta-unit/model/clean-text", test_clean_text);
	g_test_add_func("/meta-unit/model/query-key", test_query_key);
	g_test_add_func("/meta-unit/model/title-check", test_title_check);
	g_test_add_func("/meta-unit/image/accepted", test_sniff_accepted);
	g_test_add_func("/meta-unit/image/refused", test_sniff_refused);
	g_test_add_func("/meta-unit/limit/gcra", test_gcra);
	g_test_add_func("/meta/limiter/sent-late", test_limiter_sent_late);
	g_test_add_func("/meta/limiter/alone", test_limiter_alone);
	g_test_add_func("/meta/limiter/last", test_limiter_last);
	g_test_add_func("/meta-unit/limit/rate", test_limiter_rate);
	g_test_add_func("/meta-unit/limit/pause-and-backoff", test_limiter_pause_and_backoff);
	g_test_add_func("/meta-unit/limit/musicbrainz-pace", test_limiter_musicbrainz_pace);
	g_test_add_func("/meta-unit/limit/cancel", test_limiter_cancel);
	g_test_add_func("/meta-unit/limit/spare", test_limiter_spare);
	g_test_add_func("/meta-unit/limit/patience", test_limiter_patience);
	g_test_add_func("/meta-unit/share/minute", test_share_minute);
	g_test_add_func("/meta-unit/share/day", test_share_day);
	g_test_add_func("/meta-unit/share/wait", test_share_wait);
	g_test_add_func("/meta-unit/share/words", test_share_words);
	g_test_add_func("/meta-unit/fixture/results", test_fixture_results);
	g_test_add_func("/meta-unit/fixture/title-and-season", test_fixture_title_and_season);
	g_test_add_func("/meta-unit/fixture/malformed", test_fixture_malformed);
	g_test_add_func("/meta-unit/freshness", test_freshness_rules);
	return g_test_run();
}
