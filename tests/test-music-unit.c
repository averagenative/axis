/*
 * test-music-unit.c - the rules of words for music's titles and artists,
 * and a format profile's decision on one release; no database
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Task 2.2 (axis-music-words.c, design.md section 5, "Words, titles and
 * artists") by tables of made-up titles and artists, and task 2.5 (the
 * format profiles decide, design.md section 4) at the level of the
 * decision: spec scenarios FLAC before MP3, A lower format after the wait,
 * A size that does not fit the format and A discography
 * (/music/profile/...).  That the search grabs what is decided here is
 * tested with the search (task 2.4).
 */

#include <glib.h>
#include <string.h>

#include "modules/music/axis-music-format.h"
#include "modules/music/axis-music-words.h"
#include "release/axis-release-music.h"

/* 2026-12-20 12:00 UTC */
#define NOW_US (G_GINT64_CONSTANT(1797768000) * G_USEC_PER_SEC)
#define DAY_US (G_GINT64_CONSTANT(86400) * G_USEC_PER_SEC)
#define MIB (G_GINT64_CONSTANT(1024) * 1024)

/* ── Words ──────────────────────────────────────────────────────── */

static void
test_words_fold(void)
{
	static const gchar *const rows[][2] = {
		{ "Harbor's Song", "harbors song" },
		{ "  Copperfen   Nights ", "copperfen nights" },
		{ "Bo & the Placeholders", "bo and the placeholders" },
		{ "S\xc3\xb8ren Example", "soren example" },
		{ "Caf\xc3\xa9 Sample!", "cafe sample" },
		{ "Example-Light", "example light" },
		{ "Part II", "part ii" },
		{ "", "" },
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		g_autofree gchar *folded = axis_music_fold(rows[i][0]);

		g_assert_cmpstr(folded, ==, rows[i][1]);
	}
	g_assert_null(axis_music_fold(NULL));
	g_assert_null(axis_music_fold("Bad \xff text"));
}

static void
test_words_clean_title(void)
{
	static const gchar *const rows[][2] = {
		{ "Example Light (feat. Ann Example)", "Example Light" },
		{ "Example Light [feat. Ann Example]", "Example Light" },
		{ "Example Light feat. Ann Example", "Example Light" },
		{ "Example Light (Remastered 2011)", "Example Light" },
		{ "Example Light (2011 Remaster)", "Example Light" },
		{ "Example Light - Remastered 2011", "Example Light" },
		{ "Example Light - 2011 Remaster", "Example Light" },
		{ "Example Light (Explicit)", "Example Light" },
		{ "Example Light (Radio Edit)", "Example Light" },
		{ "Example Light - Radio Edit", "Example Light" },
		{ "Example Light (Single Version)", "Example Light" },
		{ "Example Light - Mono", "Example Light" },
		{ "Example Light (From \"Example Score\")", "Example Light" },
		{ "Example Light (Bonus Track)", "Example Light" },
		{ "Copperfen Nights (Deluxe Edition)", "Copperfen Nights" },
		{ "Copperfen Nights [Expanded Edition]", "Copperfen Nights" },
		{ "Copperfen Nights (30th Anniversary Edition)", "Copperfen Nights" },
		{ "Copperfen Nights (Original Motion Picture Soundtrack)", "Copperfen Nights" },
		/* What names another recording stays. */
		{ "Example Light (Live)", "Example Light (Live)" },
		{ "Example Light - Live at the Example Hall", "Example Light - Live at the Example Hall" },
		{ "Example Light (Acoustic)", "Example Light (Acoustic)" },
		{ "Example Light (Extended Version)", "Example Light (Extended Version)" },
		{ "Example Light (Sample Remix)", "Example Light (Sample Remix)" },
		{ "Example Light (Live Bonus Track)", "Example Light (Live Bonus Track)" },
		{ "Example Light - Demo", "Example Light - Demo" },
		/* A title that is a hyphen's: the part after it stays. */
		{ "Copperfen Nights - Part Two", "Copperfen Nights - Part Two" },
		{ "Example Light", "Example Light" },
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		g_autofree gchar *clean = axis_music_clean_title(rows[i][0]);

		if (g_strcmp0(clean, rows[i][1]) != 0)
			g_error("\"%s\" was cleaned to \"%s\", not \"%s\"", rows[i][0], clean, rows[i][1]);
	}
	{
		g_autofree gchar *core = axis_music_core_title("Example Light (Extended Version) [feat. Ann Example]");

		g_assert_cmpstr(core, ==, "Example Light");
	}
	g_assert_null(axis_music_clean_title(NULL));
}

static void
test_words_titles_same(void)
{
	static const struct { const gchar *a; const gchar *b; gboolean same; } rows[] = {
		{ "Example Light", "example light", TRUE },
		{ "Harbor's Song", "Harbors Song", TRUE },
		{ "Bo & Ann", "Bo and Ann", TRUE },
		{ "Example Light (feat. Ann Example)", "Example Light", TRUE },
		{ "Copperfen Nights (Deluxe Edition)", "Copperfen Nights", TRUE },
		{ "Example Light - 2011 Remaster", "Example Light", TRUE },
		{ "Goin' Down the Example Road", "Going Down the Example Road", TRUE },
		{ "Sh*t Sample", "Shit Sample", TRUE },
		{ "F**k Example", "Fuck Example", TRUE },
		{ "Caf\xc3\xa9 Sample", "Cafe Sample", TRUE },
		/* Not the same. */
		{ "Example Light (Live Bonus Track)", "Example Light", FALSE },
		{ "Example Light (Live)", "Example Light", FALSE },
		{ "Example Light (Acoustic)", "Example Light", FALSE },
		{ "Sin", "Sing", FALSE },
		{ "Example Light", "Example Lights", FALSE },
		{ "Copperfen Nights", "Copperfen Nights Live", FALSE },
		{ "Sh*t Sample", "Shut Samples", FALSE },
		{ "", "", FALSE },
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		gboolean same = axis_music_titles_same(rows[i].a, rows[i].b);

		if (same != rows[i].same || axis_music_titles_same(rows[i].b, rows[i].a) != rows[i].same)
			g_error("\"%s\" and \"%s\" are %sthe same", rows[i].a, rows[i].b, same ? "" : "not ");
	}
	g_assert_false(axis_music_titles_same(NULL, "Example"));
	g_assert_false(axis_music_titles_same("Bad \xff", "Bad"));
}

static void
test_words_artists(void)
{
	static const struct { const gchar *a; const gchar *b; gboolean same; } rows[] = {
		{ "The Saltmere Lights", "Saltmere Lights", TRUE },
		{ "Saltmere Lights, The", "The Saltmere Lights", TRUE },
		{ "Bo Sample", "bo sample", TRUE },
		{ "Ann Example & Bo Sample", "Bo Sample & Ann Example", TRUE },
		{ "Ann Example and Bo Sample", "Ann Example & Bo Sample", TRUE },
		{ "Ann Example feat. Bo Sample", "Ann Example", TRUE },
		{ "Ann Example x Bo Sample", "Bo Sample", TRUE },
		{ "Ann Example, Bo Sample", "Ann Example", TRUE },
		{ "Ann Example & The Placeholders", "Ann Example and the Placeholders", TRUE },
		{ "S\xc3\xb8ren Example", "Soren Example", TRUE },
		{ "VA", "Various Artists", TRUE },
		{ "V.A.", "various artists", TRUE },
		{ "Various", "Various Artists", TRUE },
		/* Not the same. */
		{ "Ann Example", "Ann Sample", FALSE },
		{ "Example & Sample", "Tom Sample", FALSE },
		{ "Bo Sample", "Bo Samples", FALSE },
		{ "Various Artists", "Bo Sample", FALSE },
		{ "The Saltmere Lights", "The Copperfen Lights", FALSE },
		{ "", "", FALSE },
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		gboolean same = axis_music_artists_same(rows[i].a, rows[i].b);

		if (same != rows[i].same || axis_music_artists_same(rows[i].b, rows[i].a) != rows[i].same)
			g_error("\"%s\" and \"%s\" are %sthe same artist", rows[i].a, rows[i].b, same ? "" : "not ");
	}
	{
		g_autofree gchar *key = axis_music_artist_key("Saltmere Lights, The");
		g_autofree gchar *the = axis_music_artist_key("The The");
		g_autofree gchar *va = axis_music_artist_key("V.A.");

		g_assert_cmpstr(key, ==, "saltmere lights");
		/* A name that is only "the" and a word keeps its word. */
		g_assert_cmpstr(the, ==, "the");
		g_assert_cmpstr(va, ==, "various artists");
	}
	g_assert_true(axis_music_is_various("Various Artists"));
	g_assert_false(axis_music_is_various("Various Samples"));
	g_assert_false(axis_music_artists_same(NULL, "Bo Sample"));
}

/* ── Formats ────────────────────────────────────────────────────── */

static void
test_format_names(void)
{
	AxisMusicFormat format = AXIS_MUSIC_FORMAT_NONE;
	AxisMusicKeep keep = AXIS_MUSIC_KEEP_FETCHED;
	guint i;

	/* Every format a profile may name, as the migration names them. */
	for (i = 1; i <= AXIS_MUSIC_LAST_PROFILE_FORMAT; i++) {
		g_assert_true(axis_music_format_from_name(axis_music_format_name((AxisMusicFormat)i), TRUE, &format));
		g_assert_cmpint(format, ==, (AxisMusicFormat)i);
	}
	g_assert_false(axis_music_format_from_name("lossless", TRUE, &format));
	g_assert_true(axis_music_format_from_name("lossless", FALSE, &format));
	g_assert_false(axis_music_format_from_name("MP3 128", TRUE, NULL));
	g_assert_true(axis_music_format_lossless(AXIS_MUSIC_FORMAT_ALAC_24));
	g_assert_false(axis_music_format_lossless(AXIS_MUSIC_FORMAT_MP3_320));
	g_assert_true(axis_music_format_mp3(AXIS_MUSIC_FORMAT_MP3_V2));
	/* What a profile keeps. */
	for (i = 0; i < AXIS_MUSIC_N_KEEPS; i++) {
		g_assert_true(axis_music_keep_from_name(axis_music_keep_name((AxisMusicKeep)i), &keep));
		g_assert_cmpint(keep, ==, (AxisMusicKeep)i);
	}
	g_assert_true(axis_music_keep_valid(AXIS_MUSIC_FORMAT_FLAC, AXIS_MUSIC_KEEP_MP3_V0));
	g_assert_true(axis_music_keep_valid(AXIS_MUSIC_FORMAT_MP3_V0, AXIS_MUSIC_KEEP_FETCHED));
	g_assert_false(axis_music_keep_valid(AXIS_MUSIC_FORMAT_MP3_320, AXIS_MUSIC_KEEP_MP3_V0));
	g_assert_false(axis_music_keep_valid(AXIS_MUSIC_FORMAT_FLAC, AXIS_MUSIC_KEEP_FLAC_16));
	g_assert_true(axis_music_keep_valid(AXIS_MUSIC_FORMAT_FLAC_24, AXIS_MUSIC_KEEP_FLAC_16));
	/* The category of the indexer's answer. */
	{
		const gint mp3[] = { 3000, 3010 };
		const gint lossless[] = { 3040 };
		const gint both[] = { 3010, 3040 };

		g_assert_cmpint(axis_music_category_of(mp3, 2), ==, AXIS_MUSIC_CATEGORY_MP3);
		g_assert_cmpint(axis_music_category_of(lossless, 1), ==, AXIS_MUSIC_CATEGORY_LOSSLESS);
		g_assert_cmpint(axis_music_category_of(both, 2), ==, AXIS_MUSIC_CATEGORY_ANY);
		g_assert_cmpint(axis_music_category_of(NULL, 0), ==, AXIS_MUSIC_CATEGORY_ANY);
	}
}

/* The rules of a profile from its stored words. */
static void
rules_of(
	AxisMusicRules     *rules,
	const gchar *const *formats,
	const gchar *const *kept_as,
	guint               preferred,
	gint                wait_days
){
	g_autoptr(GPtrArray) list = g_ptr_array_new();
	g_autoptr(GPtrArray) keep = kept_as != NULL ? g_ptr_array_new() : NULL;
	g_autofree gchar *problem = NULL;
	guint i;

	for (i = 0; formats[i] != NULL; i++) {
		g_ptr_array_add(list, (gpointer)formats[i]);
		if (keep != NULL)
			g_ptr_array_add(keep, (gpointer)kept_as[i]);
	}
	memset(rules, 0, sizeof(*rules));
	if (!axis_music_rules_read(list, keep, preferred, wait_days, rules, &problem))
		g_error("the profile was refused: %s", problem);
}

/* The built-in profile "Lossless" of the migration. */
static void
lossless_rules(AxisMusicRules *rules)
{
	static const gchar *const formats[] = {
		"FLAC", "FLAC 24-bit", "ALAC", "ALAC 24-bit", "MP3 320", "MP3 V0", NULL
	};

	rules_of(rules, formats, NULL, 4, 7);
	rules->name = "Lossless";
}

/* The built-in profile "MP3 first" of migration music_search, which new
 * albums take, with its wait of 1 day (the owner, 2026-12-25). */
static void
mp3_first_rules(AxisMusicRules *rules)
{
	static const gchar *const formats[] = { "MP3 V0", "MP3 320", "FLAC", "FLAC 24-bit", "MP3 V2", NULL };

	rules_of(rules, formats, NULL, 2, 1);
	rules->name = "MP3 first";
}

static void
test_rules_read(void)
{
	static const gchar *const formats[] = { "FLAC", "MP3 V0", NULL };
	static const gchar *const twice[] = { "FLAC", "FLAC", NULL };
	static const gchar *const unknown[] = { "FLAC", "MP3 128", NULL };
	static const gchar *const kept[] = { "MP3 V0", "fetched", NULL };
	static const gchar *const bad_keep[] = { "fetched", "MP3 V0", NULL };
	AxisMusicRules rules;
	g_autoptr(GPtrArray) list = g_ptr_array_new();
	g_autoptr(GPtrArray) keep = g_ptr_array_new();
	gchar *problem = NULL;
	guint i;

	rules_of(&rules, formats, kept, 1, 7);
	g_assert_cmpuint(rules.n_formats, ==, 2);
	g_assert_cmpint(rules.keep[0], ==, AXIS_MUSIC_KEEP_MP3_V0);
	g_assert_cmpint(rules.keep[1], ==, AXIS_MUSIC_KEEP_FETCHED);
	g_assert_cmpint(axis_music_rules_place(&rules, AXIS_MUSIC_FORMAT_MP3), ==, 1);
	g_assert_cmpint(axis_music_rules_place(&rules, AXIS_MUSIC_FORMAT_LOSSLESS), ==, 0);
	g_assert_cmpint(axis_music_rules_place(&rules, AXIS_MUSIC_FORMAT_AAC), ==, -1);
	for (i = 0; twice[i] != NULL; i++)
		g_ptr_array_add(list, (gpointer)twice[i]);
	g_assert_false(axis_music_rules_read(list, NULL, 1, 0, &rules, &problem));
	g_assert_cmpstr(problem, ==, "FLAC is named twice");
	g_clear_pointer(&problem, g_free);
	g_ptr_array_set_size(list, 0);
	for (i = 0; unknown[i] != NULL; i++)
		g_ptr_array_add(list, (gpointer)unknown[i]);
	g_assert_false(axis_music_rules_read(list, NULL, 1, 0, &rules, &problem));
	g_assert_cmpstr(problem, ==, "\"MP3 128\" is not a format");
	g_clear_pointer(&problem, g_free);
	g_ptr_array_set_size(list, 0);
	for (i = 0; formats[i] != NULL; i++) {
		g_ptr_array_add(list, (gpointer)formats[i]);
		g_ptr_array_add(keep, (gpointer)bad_keep[i]);
	}
	g_assert_false(axis_music_rules_read(list, keep, 1, 0, &rules, &problem));
	g_assert_cmpstr(problem, ==, "MP3 V0 cannot be kept as it says");
	g_clear_pointer(&problem, g_free);
	g_assert_false(axis_music_rules_read(list, NULL, 3, 0, &rules, &problem));
	g_clear_pointer(&problem, g_free);
	g_assert_false(axis_music_rules_read(list, NULL, 1, -1, &rules, &problem));
	g_clear_pointer(&problem, g_free);
}

/* What a profile's page says it keeps, and the words an administrator
 * types. */
static void
test_kept_and_words(void)
{
	g_autoptr(GPtrArray) formats = g_ptr_array_new();
	g_autoptr(GPtrArray) kept = g_ptr_array_new();
	g_autoptr(GPtrArray) words = NULL;
	g_autofree gchar *fetched = NULL;
	g_autofree gchar *converted = NULL;
	g_autofree gchar *all = NULL;
	g_autofree gchar *long_word = g_strnfill(51, 'a');
	g_autoptr(GString) many = g_string_new(NULL);
	gchar *problem = NULL;
	guint i;

	g_ptr_array_add(formats, (gpointer)"FLAC");
	g_ptr_array_add(formats, (gpointer)"FLAC 24-bit");
	g_ptr_array_add(formats, (gpointer)"MP3 V0");
	for (i = 0; i < 3; i++)
		g_ptr_array_add(kept, (gpointer)"fetched");
	fetched = axis_music_kept_text(formats, kept);
	g_assert_cmpstr(fetched, ==, "As fetched");
	g_assert_false(axis_music_kept_converts(kept));
	kept->pdata[0] = (gpointer)"MP3 V0";
	kept->pdata[1] = (gpointer)"MP3 V0";
	converted = axis_music_kept_text(formats, kept);
	g_assert_cmpstr(converted, ==, "FLAC and FLAC 24-bit are converted to MP3 V0 at import; the others are kept as "
		"fetched");
	g_assert_true(axis_music_kept_converts(kept));
	kept->pdata[2] = (gpointer)"fetched";
	kept->pdata[1] = (gpointer)"FLAC 16-bit";
	g_ptr_array_set_size(formats, 2);
	g_ptr_array_set_size(kept, 2);
	all = axis_music_kept_text(formats, kept);
	g_assert_cmpstr(all, ==, "FLAC is converted to MP3 V0 at import; FLAC 24-bit is converted to FLAC at 16 bits at "
		"import");

	g_assert_true(axis_music_refused_words_read(" karaoke \r\nTribute\n\nKARAOKE\n", &words, NULL));
	g_assert_cmpuint(words->len, ==, 2);
	g_assert_cmpstr(g_ptr_array_index(words, 0), ==, "karaoke");
	g_assert_cmpstr(g_ptr_array_index(words, 1), ==, "Tribute");
	g_clear_pointer(&words, g_ptr_array_unref);
	g_assert_true(axis_music_refused_words_read(NULL, &words, NULL));
	g_assert_cmpuint(words->len, ==, 0);
	g_clear_pointer(&words, g_ptr_array_unref);
	g_assert_false(axis_music_refused_words_read("a\tb", &words, &problem));
	g_assert_null(words);
	g_assert_nonnull(problem);
	g_clear_pointer(&problem, g_free);
	g_assert_false(axis_music_refused_words_read("bad \xff", &words, &problem));
	g_clear_pointer(&problem, g_free);
	g_assert_false(axis_music_refused_words_read(long_word, &words, &problem));
	g_assert_cmpstr(problem, ==, "a word is longer than 50 characters");
	g_clear_pointer(&problem, g_free);
	for (i = 0; i < 51; i++)
		g_string_append_printf(many, "word%u\n", i);
	g_assert_false(axis_music_refused_words_read(many->str, &words, &problem));
	g_assert_cmpstr(problem, ==, "there are more than 50 words");
	g_clear_pointer(&problem, g_free);
}

/* ── A profile's decision ───────────────────────────────────────── */

typedef struct
{
	AxisQualityVerdict *verdict;
	AxisMusicJudged     judged;
} Judged;

static void
judged_clear(Judged *j)
{
	g_clear_pointer(&j->verdict, axis_quality_verdict_free);
}

G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC(Judged, judged_clear)

/* @name judged by @rules for an album of 45 minutes and one disc, at
 * @now_us, its album first searched at @since_us, of @size bytes (-1 not
 * known). */
static void
judge(
	Judged               *out,
	const AxisMusicRules *rules,
	const gchar          *name,
	AxisMusicCategory     category,
	gint64                size,
	gint64                since_us,
	gint64                now_us
){
	g_autoptr(AxisReleaseMusic) music = axis_release_music_parse(name);
	AxisMusicJudge j;

	memset(&j, 0, sizeof(j));
	j.rules = rules;
	j.name = music;
	j.release_name = name;
	j.category = category;
	j.size_bytes = size;
	j.length_ms = 45 * 60 * 1000;
	j.discs = 1;
	j.wait_since_us = since_us;
	j.now_us = now_us;
	out->verdict = axis_quality_verdict_new();
	axis_music_judge(&j, out->verdict, &out->judged);
	/* The reader's text is not kept. */
	out->judged.how = NULL;
}

static const AxisQualityReason *
reason(
	const AxisQualityVerdict *verdict,
	guint                     i
){
	g_assert_cmpuint(verdict->reasons->len, >, i);
	return g_ptr_array_index(verdict->reasons, i);
}

static void
test_profile_flac_before_mp3(void)
{
	AxisMusicRules rules;
	g_auto(Judged) flac = { NULL };
	g_auto(Judged) mp3 = { NULL };
	g_auto(Judged) depth = { NULL };

	lossless_rules(&rules);
	judge(&flac, &rules, "Bo Sample - Copperfen Nights (2019) [FLAC]", AXIS_MUSIC_CATEGORY_ANY, 300 * MIB, 0, NOW_US);
	judge(&mp3, &rules, "Bo Sample - Copperfen Nights (2019) [MP3 320]", AXIS_MUSIC_CATEGORY_ANY, 100 * MIB, 0,
		NOW_US);
	judge(&depth, &rules, "Bo Sample - Copperfen Nights (2019) [FLAC 24-96]", AXIS_MUSIC_CATEGORY_ANY, 900 * MIB, 0,
		NOW_US);
	g_assert_true(flac.verdict->accepted);
	g_assert_true(flac.judged.preferred);
	g_assert_cmpint(flac.judged.format, ==, AXIS_MUSIC_FORMAT_FLAC);
	g_assert_cmpuint(flac.verdict->keys.tier, ==, 0);
	/* 16-bit before 24-bit: the profile's order. */
	g_assert_true(depth.verdict->accepted);
	g_assert_cmpuint(depth.verdict->keys.tier, ==, 1);
	/* MP3 320 is the profile's, after its wait: on the first search, it
	 * waits for a preferred format. */
	g_assert_false(mp3.verdict->accepted);
	g_assert_false(mp3.verdict->safety);
	g_assert_false(mp3.judged.preferred);
	g_assert_cmpuint(mp3.verdict->keys.tier, ==, 4);
	g_assert_cmpstr(reason(mp3.verdict, 0)->code, ==, "wait");
	g_assert_cmpuint(flac.verdict->keys.tier, <, mp3.verdict->keys.tier);
}

static void
test_profile_lower_after_wait(void)
{
	AxisMusicRules rules;
	const gchar *name = "Bo Sample - Copperfen Nights (2019) [MP3 V0]";
	gint64 since = NOW_US - 6 * DAY_US;
	g_auto(Judged) before = { NULL };
	g_auto(Judged) after = { NULL };
	g_auto(Judged) scene = { NULL };
	g_auto(Judged) other = { NULL };
	g_autofree gchar *day = NULL;

	lossless_rules(&rules);
	/* Six days in: it waits a day more. */
	judge(&before, &rules, name, AXIS_MUSIC_CATEGORY_ANY, 120 * MIB, since, NOW_US);
	g_assert_false(before.verdict->accepted);
	g_assert_cmpuint(before.verdict->reasons->len, ==, 1);
	g_assert_cmpint(reason(before.verdict, 0)->kind, ==, AXIS_QUALITY_REASON_PROFILE);
	g_assert_cmpstr(reason(before.verdict, 0)->code, ==, "wait");
	g_assert_cmpint(before.verdict->wait_until_us, ==, since + 7 * DAY_US);
	day = axis_quality_day_text(since + 7 * DAY_US);
	g_assert_nonnull(strstr(reason(before.verdict, 0)->text, day));
	g_assert_nonnull(strstr(reason(before.verdict, 0)->text, "waits 7 days for FLAC, FLAC 24-bit, ALAC, ALAC 24-bit"));
	/* Seven days in: accepted. */
	judge(&after, &rules, name, AXIS_MUSIC_CATEGORY_ANY, 120 * MIB, since, since + 7 * DAY_US);
	g_assert_true(after.verdict->accepted);
	g_assert_cmpint(after.verdict->wait_until_us, ==, 0);
	g_assert_cmpuint(after.verdict->keys.tier, ==, 5);
	/* A scene name in MP3's category is V0 by the scene's rule. */
	judge(&scene, &rules, "Bo_Sample-Copperfen_Nights-2019-GRP", AXIS_MUSIC_CATEGORY_MP3, 120 * MIB, since,
		since + 7 * DAY_US);
	g_assert_true(scene.verdict->accepted);
	g_assert_cmpint(scene.judged.format, ==, AXIS_MUSIC_FORMAT_MP3_V0);
	/* A format the profile does not name is refused whatever the wait. */
	judge(&other, &rules, "Bo Sample - Copperfen Nights (2019) [MP3 V2]", AXIS_MUSIC_CATEGORY_ANY, 90 * MIB, since,
		since + 30 * DAY_US);
	g_assert_false(other.verdict->accepted);
	g_assert_cmpstr(reason(other.verdict, 0)->code, ==, "music_format");
	g_assert_nonnull(strstr(reason(other.verdict, 0)->text, "MP3 V2"));
}

/*
 * "MP3 first": MP3 V0 and MP3 320 are preferred, V0 first; FLAC, then FLAC
 * 24-bit, then MP3 V2 are taken only once the wait is over without a
 * preferred one, and an MP3 V0 still ranks above a FLAC after it.
 */
static void
test_profile_mp3_first(void)
{
	static const gchar v0_name[] = "Bo Sample - Copperfen Nights (2019) [MP3 V0]";
	static const gchar flac_name[] = "Bo Sample - Copperfen Nights (2019) [FLAC]";
	AxisMusicRules rules;
	gint64 since = NOW_US - DAY_US;
	g_auto(Judged) v0 = { NULL };
	g_auto(Judged) mp3 = { NULL };
	g_auto(Judged) flac = { NULL };
	g_auto(Judged) flac_later = { NULL };
	g_auto(Judged) depth_later = { NULL };
	g_auto(Judged) v2_later = { NULL };
	g_auto(Judged) v0_later = { NULL };

	mp3_first_rules(&rules);
	judge(&v0, &rules, v0_name, AXIS_MUSIC_CATEGORY_ANY, 100 * MIB, 0, NOW_US);
	judge(&mp3, &rules, "Bo Sample - Copperfen Nights (2019) [MP3 320]", AXIS_MUSIC_CATEGORY_ANY, 105 * MIB, 0,
		NOW_US);
	judge(&flac, &rules, flac_name, AXIS_MUSIC_CATEGORY_ANY, 300 * MIB, 0, NOW_US);
	/* Both MP3s are preferred, V0 first. */
	g_assert_true(v0.verdict->accepted);
	g_assert_true(v0.judged.preferred);
	g_assert_cmpuint(v0.verdict->keys.tier, ==, 0);
	g_assert_true(mp3.verdict->accepted);
	g_assert_true(mp3.judged.preferred);
	g_assert_cmpuint(mp3.verdict->keys.tier, ==, 1);
	/* FLAC waits on the first search. */
	g_assert_false(flac.verdict->accepted);
	g_assert_false(flac.verdict->safety);
	g_assert_false(flac.judged.preferred);
	g_assert_cmpuint(flac.verdict->reasons->len, ==, 1);
	g_assert_cmpstr(reason(flac.verdict, 0)->code, ==, "wait");
	g_assert_nonnull(strstr(reason(flac.verdict, 0)->text, "waits 1 day for MP3 V0, MP3 320"));
	g_assert_cmpint(flac.verdict->wait_until_us, ==, NOW_US + DAY_US);
	g_assert_cmpuint(v0.verdict->keys.tier, <, flac.verdict->keys.tier);

	/* The wait over: FLAC, FLAC 24-bit and MP3 V2 are accepted, in that
	 * order, and an MP3 V0 still comes first. */
	judge(&flac_later, &rules, flac_name, AXIS_MUSIC_CATEGORY_ANY, 300 * MIB, since, NOW_US);
	judge(&depth_later, &rules, "Bo Sample - Copperfen Nights (2019) [FLAC 24-96]", AXIS_MUSIC_CATEGORY_ANY,
		900 * MIB, since, NOW_US);
	judge(&v2_later, &rules, "Bo Sample - Copperfen Nights (2019) [MP3 V2]", AXIS_MUSIC_CATEGORY_ANY, 70 * MIB, since,
		NOW_US);
	judge(&v0_later, &rules, v0_name, AXIS_MUSIC_CATEGORY_ANY, 100 * MIB, since, NOW_US);
	g_assert_true(flac_later.verdict->accepted);
	g_assert_cmpint(flac_later.verdict->wait_until_us, ==, 0);
	g_assert_cmpuint(flac_later.verdict->keys.tier, ==, 2);
	g_assert_true(depth_later.verdict->accepted);
	g_assert_cmpuint(depth_later.verdict->keys.tier, ==, 3);
	g_assert_true(v2_later.verdict->accepted);
	g_assert_cmpuint(v2_later.verdict->keys.tier, ==, 4);
	g_assert_true(v0_later.verdict->accepted);
	g_assert_cmpuint(v0_later.verdict->keys.tier, <, flac_later.verdict->keys.tier);
	g_assert_cmpint(axis_quality_keys_compare(&v0_later.verdict->keys, &flac_later.verdict->keys, NULL), <, 0);
}

static void
test_profile_size_check(void)
{
	AxisMusicRules rules;
	g_auto(Judged) small = { NULL };
	g_auto(Judged) large = { NULL };
	g_auto(Judged) fits = { NULL };
	g_auto(Judged) unknown = { NULL };

	lossless_rules(&rules);
	/* 40 MB for 45 minutes is about 124 kbit/s: no FLAC is that small. */
	judge(&small, &rules, "Bo Sample - Copperfen Nights (2019) [FLAC]", AXIS_MUSIC_CATEGORY_ANY, 40 * 1000 * 1000, 0,
		NOW_US);
	g_assert_false(small.verdict->accepted);
	g_assert_false(small.verdict->safety);
	g_assert_cmpuint(small.verdict->reasons->len, ==, 1);
	g_assert_cmpstr(reason(small.verdict, 0)->code, ==, "music_size");
	g_assert_nonnull(strstr(reason(small.verdict, 0)->text, "45 minutes"));
	g_assert_nonnull(strstr(reason(small.verdict, 0)->text, "less than the 300 kbit/s"));
	g_assert_cmpint(small.judged.kbps, ==, 118);
	/* 2 GiB for 45 minutes of CD audio is more than the album. */
	judge(&large, &rules, "Bo Sample - Copperfen Nights (2019) [FLAC 16-44]", AXIS_MUSIC_CATEGORY_ANY, 2048 * MIB, 0,
		NOW_US);
	g_assert_false(large.verdict->accepted);
	g_assert_cmpstr(reason(large.verdict, 0)->code, ==, "music_size");
	g_assert_nonnull(strstr(reason(large.verdict, 0)->text, "more than three times"));
	/* 300 MiB fits. */
	judge(&fits, &rules, "Bo Sample - Copperfen Nights (2019) [FLAC]", AXIS_MUSIC_CATEGORY_ANY, 300 * MIB, 0,
		NOW_US);
	g_assert_true(fits.verdict->accepted);
	/* A size not known is not checked. */
	judge(&unknown, &rules, "Bo Sample - Copperfen Nights (2019) [FLAC]", AXIS_MUSIC_CATEGORY_ANY, -1, 0, NOW_US);
	g_assert_true(unknown.verdict->accepted);
	g_assert_cmpint(unknown.judged.kbps, ==, 0);
}

static void
test_profile_discography(void)
{
	AxisMusicRules rules;
	g_auto(Judged) discography = { NULL };
	g_auto(Judged) image = { NULL };

	lossless_rules(&rules);
	judge(&discography, &rules, "Bo Sample - Discography (2009-2021) [FLAC]", AXIS_MUSIC_CATEGORY_ANY, -1, 0, NOW_US);
	g_assert_false(discography.verdict->accepted);
	g_assert_true(discography.verdict->safety);
	g_assert_cmpstr(reason(discography.verdict, 0)->code, ==, "music_discography");
	g_assert_nonnull(strstr(reason(discography.verdict, 0)->text, "discography"));
	judge(&image, &rules, "(Indie Rock) [CD] Bo Sample - Copperfen Nights - 2019, FLAC (image+.cue), lossless",
		AXIS_MUSIC_CATEGORY_ANY, -1, 0, NOW_US);
	g_assert_true(image.verdict->safety);
	g_assert_cmpstr(reason(image.verdict, 0)->code, ==, "music_image");
}

/* No format stated, words the profile refuses, and every medium named. */
static void
test_profile_unstated_and_words(void)
{
	static const gchar *const formats[] = { "MP3 320", "MP3 V0", "MP3 V2", NULL };
	AxisMusicRules rules;
	g_autoptr(GPtrArray) words = g_ptr_array_new();
	g_auto(Judged) bare = { NULL };
	g_auto(Judged) bare_ok = { NULL };
	g_auto(Judged) lossless = { NULL };
	g_auto(Judged) refused = { NULL };
	g_auto(Judged) word_inside = { NULL };
	g_auto(Judged) phrase = { NULL };

	rules_of(&rules, formats, NULL, 3, 0);
	rules.name = "MP3 for players";
	judge(&bare, &rules, "Bo Sample - Copperfen Nights (2019)", AXIS_MUSIC_CATEGORY_ANY, -1, 0, NOW_US);
	g_assert_false(bare.verdict->accepted);
	g_assert_cmpstr(reason(bare.verdict, 0)->code, ==, "music_no_format");
	/* Taken when the profile says so, in MP3's category at its last MP3. */
	rules.unstated_ok = TRUE;
	judge(&bare_ok, &rules, "Bo Sample - Copperfen Nights (2019)", AXIS_MUSIC_CATEGORY_MP3, -1, 0, NOW_US);
	g_assert_true(bare_ok.verdict->accepted);
	g_assert_cmpuint(bare_ok.verdict->keys.tier, ==, 2);
	judge(&lossless, &rules, "Bo Sample - Copperfen Nights (2019)", AXIS_MUSIC_CATEGORY_LOSSLESS, -1, 0, NOW_US);
	g_assert_false(lossless.verdict->accepted);
	g_assert_cmpstr(reason(lossless.verdict, 0)->code, ==, "music_format");
	/* A word never accepted, as a word of its own in any case. */
	g_ptr_array_add(words, (gpointer)"karaoke");
	rules.refused_words = words;
	judge(&refused, &rules, "Bo Sample - Copperfen Nights (Karaoke) (2019) [MP3 320]", AXIS_MUSIC_CATEGORY_ANY, -1, 0,
		NOW_US);
	g_assert_false(refused.verdict->accepted);
	g_assert_cmpstr(reason(refused.verdict, 0)->code, ==, "music_word");
	g_assert_nonnull(strstr(reason(refused.verdict, 0)->text, "\"karaoke\""));
	judge(&word_inside, &rules, "Bo Sample - Karaokeland (2019) [MP3 320]", AXIS_MUSIC_CATEGORY_ANY, -1, 0, NOW_US);
	g_assert_true(word_inside.verdict->accepted);
	/* A phrase, whatever separates its words in the name. */
	g_ptr_array_add(words, (gpointer)"Live at the Example Hall");
	judge(&phrase, &rules, "Bo_Sample-Live_at_the_Example_Hall-WEB-2019-GRP", AXIS_MUSIC_CATEGORY_MP3, -1, 0, NOW_US);
	g_assert_false(phrase.verdict->accepted);
	g_assert_cmpstr(reason(phrase.verdict, 0)->code, ==, "music_word");
}

static void
test_profile_all_discs(void)
{
	AxisMusicRules rules;
	g_autoptr(AxisReleaseMusic) two = axis_release_music_parse("Bo Sample - Copperfen Nights (2CD) [FLAC]");
	g_autoptr(AxisReleaseMusic) one = axis_release_music_parse("Bo Sample - Copperfen Nights [FLAC]");
	g_autoptr(AxisQualityVerdict) named = axis_quality_verdict_new();
	g_autoptr(AxisQualityVerdict) unnamed = axis_quality_verdict_new();
	AxisMusicJudge j;
	AxisMusicJudged out;

	lossless_rules(&rules);
	memset(&j, 0, sizeof(j));
	j.rules = &rules;
	j.name = two;
	j.release_name = "Bo Sample - Copperfen Nights (2CD) [FLAC]";
	j.size_bytes = -1;
	j.discs = 2;
	j.now_us = NOW_US;
	axis_music_judge(&j, named, &out);
	g_assert_true(out.all_discs);
	g_assert_cmpint(named->keys.score, ==, 1);
	j.name = one;
	axis_music_judge(&j, unnamed, &out);
	g_assert_false(out.all_discs);
	g_assert_cmpint(unnamed->keys.score, ==, 0);
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/music/words/fold", test_words_fold);
	g_test_add_func("/music/words/clean-title", test_words_clean_title);
	g_test_add_func("/music/words/titles-same", test_words_titles_same);
	g_test_add_func("/music/words/artists", test_words_artists);
	g_test_add_func("/music/format/names", test_format_names);
	g_test_add_func("/music/format/rules-read", test_rules_read);
	g_test_add_func("/music/format/kept-and-words", test_kept_and_words);
	g_test_add_func("/music/profile/flac-before-mp3", test_profile_flac_before_mp3);
	g_test_add_func("/music/profile/lower-after-wait", test_profile_lower_after_wait);
	g_test_add_func("/music/profile/mp3-first", test_profile_mp3_first);
	g_test_add_func("/music/profile/size-check", test_profile_size_check);
	g_test_add_func("/music/profile/discography", test_profile_discography);
	g_test_add_func("/music/profile/unstated-and-words", test_profile_unstated_and_words);
	g_test_add_func("/music/profile/all-discs", test_profile_all_discs);
	return g_test_run();
}
