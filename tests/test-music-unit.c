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
 * tested with the search (task 2.4).  Task 3.7 of stage 1c (the assignment
 * of files to tracks and the distance, axis-music-assign.c) against cases
 * worked by hand, with the grace for CD and vinyl (/music/assign/...), and
 * the names of task 3.10 (axis-music-names.c) by each choice and the safe
 * name's rules (/music/names/...).
 */

#include <glib.h>
#include <string.h>

#include "modules/music/axis-music-assign.h"
#include "modules/music/axis-music-format.h"
#include "modules/music/axis-music-names.h"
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
		/* (Stage 4.)  The multiplication sign is the letter x. */
		{ "tallow x amber", "tallow \xc3\x97 amber", TRUE },
		{ "2x4 Example", "2\xc3\x97" "4 Example", TRUE },
		/* MusicBrainz's titles of a track whose title is not known, and a
		 * bare "untitled", are one title. */
		{ "[untitled]", "[unknown]", TRUE },
		{ "[unknown]", "[no title]", TRUE },
		{ "Untitled", "[unknown]", TRUE },
		{ " UNTITLED ", "[No Title]", TRUE },
		{ "[unknown]", "Unknown", TRUE },
		/* Signs alone: the same text is the same title. */
		{ "\\\\\\\\\\\\\\\\\\\\", "\\\\\\\\\\\\\\\\\\\\", TRUE },
		{ ">>>>>>>>>>", " >>>>>>>>>> ", TRUE },
		{ "//////////", "//////////", TRUE },
		/* Not the same. */
		{ "Example Light (Live Bonus Track)", "Example Light", FALSE },
		{ "Example Light (Live)", "Example Light", FALSE },
		{ "Example Light (Acoustic)", "Example Light", FALSE },
		{ "Sin", "Sing", FALSE },
		{ "Example Light", "Example Lights", FALSE },
		{ "Copperfen Nights", "Copperfen Nights Live", FALSE },
		{ "Sh*t Sample", "Shut Samples", FALSE },
		{ "", "", FALSE },
		{ "   ", "   ", FALSE },
		/* (Stage 4.)  A placeholder is not a title that only begins like
		 * one, nor "Unknown" another placeholder (a song may be called so). */
		{ "[untitled]", "Untitled Example", FALSE },
		{ "[untitled]", "Unknown", FALSE },
		{ "tallow x amber", "tallow amber", FALSE },
		/* Signs alone: another text is another title, and no title of
		 * letters is one of signs. */
		{ "\\\\\\\\\\\\\\\\\\\\", ">>>>>>>>>>", FALSE },
		{ "++++++++++", "//////////", FALSE },
		{ ">>>>>>>>>>", ">>>>>>>>>", FALSE },
		{ "++++++++++", "Example Light", FALSE },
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
		/* (Stage 4's review: a part of a name is not the name.) */
		{ "Sample", "Bo Sample", FALSE },
		{ "Bo Sample", "Bo Sample Trio", FALSE },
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

/* The one place of the two figures, at each side of both. */
static void
test_mp3_class(void)
{
	static const struct {
		gint64           bits_per_s;
		AxisMusicFormat  format;
		const gchar     *word;
	} cases[] = {
		{ 320000, AXIS_MUSIC_FORMAT_MP3_320, "MP3 320" },
		{ 310000, AXIS_MUSIC_FORMAT_MP3_320, "MP3 320" },
		{ 309999, AXIS_MUSIC_FORMAT_MP3_V0, "MP3 V0" },
		{ 309000, AXIS_MUSIC_FORMAT_MP3_V0, "MP3 V0" },
		{ 220000, AXIS_MUSIC_FORMAT_MP3_V0, "MP3 V0" },
		{ 219999, AXIS_MUSIC_FORMAT_MP3, "MP3" },
		{ 219000, AXIS_MUSIC_FORMAT_MP3, "MP3" },
		{ 0, AXIS_MUSIC_FORMAT_MP3, "MP3" },
		{ -1, AXIS_MUSIC_FORMAT_MP3, "MP3" },
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_assert_cmpint(axis_music_mp3_class(cases[i].bits_per_s), ==, cases[i].format);
		g_assert_cmpstr(axis_music_format_name(axis_music_mp3_class(cases[i].bits_per_s)), ==, cases[i].word);
	}
}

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

/* ── The assignment and the distance (stage 1c) ─────────────────── */

/* The edit distance by the plain table, for the bit-parallel one. */
static guint
plain_edit_distance(
	const gchar *a,
	gsize        la,
	const gchar *b,
	gsize        lb
){
	g_autofree guint *row = g_new(guint, lb + 1);
	gsize i;
	gsize j;

	for (j = 0; j <= lb; j++)
		row[j] = (guint)j;
	for (i = 1; i <= la; i++) {
		guint diagonal = row[0];

		row[0] = (guint)i;
		for (j = 1; j <= lb; j++) {
			guint above = row[j];
			guint best = MIN(row[j] + 1, row[j - 1] + 1);

			best = MIN(best, diagonal + (a[i - 1] == b[j - 1] ? 0u : 1u));
			diagonal = above;
			row[j] = best;
		}
	}
	return row[lb];
}

static void
test_assign_edit_distance(void)
{
	static const gchar letters[] = "abcde ";
	g_autoptr(GRand) rand = g_rand_new_with_seed(20261225);
	guint k;

	g_assert_cmpuint(axis_music_edit_distance("kitten", 6, "sitting", 7), ==, 3);
	g_assert_cmpuint(axis_music_edit_distance("", 0, "abc", 3), ==, 3);
	g_assert_cmpuint(axis_music_edit_distance("abc", 3, "", 0), ==, 3);
	g_assert_cmpuint(axis_music_edit_distance("example light", 13, "example night", 13), ==, 1);
	for (k = 0; k < 2000; k++) {
		gchar a[64];
		gchar b[64];
		gsize la = (gsize)g_rand_int_range(rand, 0, 65);
		gsize lb = (gsize)g_rand_int_range(rand, 0, 65);
		gsize i;

		for (i = 0; i < la; i++)
			a[i] = letters[g_rand_int_range(rand, 0, 6)];
		for (i = 0; i < lb; i++)
			b[i] = letters[g_rand_int_range(rand, 0, 6)];
		g_assert_cmpuint(axis_music_edit_distance(a, la, b, lb), ==, plain_edit_distance(a, la, b, lb));
	}
}

/* The least total cost, by trying every assignment of a small matrix: each
 * row takes a column no other row took, and with more rows than columns,
 * as many rows as are over are left without one. */
static gdouble
best_by_hand(
	const gdouble *cost,
	guint          rows,
	guint          cols,
	guint          row,
	guint          used,
	guint          left_out
){
	gdouble best = G_MAXDOUBLE;
	guint j;

	if (row == rows)
		return 0.0;
	for (j = 0; j < cols; j++) {
		if (!(used & (1u << j)))
			best = MIN(best, cost[row * cols + j] + best_by_hand(cost, rows, cols, row + 1, used | (1u << j),
				left_out));
	}
	if (rows > cols && left_out < rows - cols)
		best = MIN(best, best_by_hand(cost, rows, cols, row + 1, used, left_out + 1));
	return best;
}

static void
test_assign_hungarian(void)
{
	static const gdouble three[] = {
		4, 1, 3,
		2, 0, 5,
		3, 2, 2,
	};
	g_autoptr(GRand) rand = g_rand_new_with_seed(25);
	gint got[8];
	guint k;

	axis_music_hungarian(three, 3, 3, got);
	g_assert_cmpint(got[0], ==, 1);
	g_assert_cmpint(got[1], ==, 0);
	g_assert_cmpint(got[2], ==, 2);
	/* Random rectangular ones, each against every assignment. */
	for (k = 0; k < 300; k++) {
		guint rows = (guint)g_rand_int_range(rand, 1, 7);
		guint cols = (guint)g_rand_int_range(rand, 1, 7);
		gdouble cost[36];
		gdouble total = 0.0;
		guint taken = 0;
		guint n = 0;
		guint i;

		for (i = 0; i < rows * cols; i++)
			cost[i] = g_rand_double_range(rand, 0.0, 1.0);
		axis_music_hungarian(cost, rows, cols, got);
		for (i = 0; i < rows; i++) {
			if (got[i] < 0)
				continue;
			g_assert_cmpint(got[i], <, (gint)cols);
			g_assert_false(taken & (1u << got[i]));
			taken |= 1u << got[i];
			total += cost[i * cols + (guint)got[i]];
			n++;
		}
		g_assert_cmpuint(n, ==, MIN(rows, cols));
		g_assert_cmpfloat_with_epsilon(total, best_by_hand(cost, rows, cols, 0, 0, 0), 1e-9);
	}
}

/* A made-up release of three tracks. */
static const AxisMusicTrackFacts copperfen_tracks[] = {
	{ 1, 1, 1, 241000, "Example Light", "Bo Sample", "e7000000-0000-4000-8000-000000000001" },
	{ 1, 2, 2, 198000, "Copperfen Nights", "Bo Sample", "e7000000-0000-4000-8000-000000000002" },
	{ 1, 3, 3, 305000, "Saltmere Road", "Bo Sample", "e7000000-0000-4000-8000-000000000003" },
};

static const AxisMusicReleaseFacts copperfen = {
	"c7000000-0000-4000-8000-000000000001", "Bo Sample", FALSE, "Copperfen Nights", "Copperfen Nights", 2019, 2019, 1,
	copperfen_tracks, 3
};

static const AxisMusicFolderFacts copperfen_folder = { "Bo Sample", "Copperfen Nights", NULL, -1, -1, FALSE, 0,
	FALSE };

/* Spec 3.50: the assignment and the distance against cases worked by hand,
 * with the grace for CD and vinyl. */
static void
test_assign_distance(void)
{
	/* The files out of order, each as its track says. */
	AxisMusicFileFacts files[4] = {
		{ 305000, 3, -1, "Saltmere Road", "Bo Sample", NULL },
		{ 241000, 1, -1, "Example Light", "Bo Sample", NULL },
		{ 198000, 2, -1, "Copperfen Nights", "Bo Sample", NULL },
		{ 100000, 4, -1, "Bonus Demo", "Bo Sample", NULL },
	};
	AxisMusicAssignment a;
	gdouble length_penalty;
	gdouble pair;

	g_assert_true(axis_music_assign(&copperfen_folder, files, 3, &copperfen, AXIS_MUSIC_GRACE_MS, &a));
	g_assert_cmpint(a.pairs[0].track, ==, 2);
	g_assert_cmpint(a.pairs[1].track, ==, 0);
	g_assert_cmpint(a.pairs[2].track, ==, 1);
	g_assert_cmpint(a.file_of[0], ==, 1);
	g_assert_cmpuint(a.matched, ==, 3);
	g_assert_cmpuint(a.unmatched, ==, 0);
	g_assert_cmpuint(a.missing, ==, 0);
	g_assert_cmpfloat_with_epsilon(a.distance, 0.0, 1e-12);
	g_assert_cmpfloat_with_epsilon(a.worst, 0.0, 1e-12);
	g_assert_true(a.pairs[0].title_fits);
	g_assert_true(a.pairs[0].length_fits);
	axis_music_assignment_clear(&a);

	/* One file 5 seconds long of its track on a CD: (5 - 3) / (40 - 3) of
	 * the length's penalty; the pair's distance is that times 2 over the
	 * weights of title, length, index and artist (3 + 2 + 1 + 2); the
	 * album's, the pair's times 2 over artist, album and three tracks' 2
	 * (3 + 3 + 6). */
	files[1].length_ms = 246000;
	length_penalty = 2000.0 / 37000.0;
	pair = 2.0 * length_penalty / 8.0;
	g_assert_true(axis_music_assign(&copperfen_folder, files, 3, &copperfen, AXIS_MUSIC_GRACE_MS, &a));
	g_assert_cmpint(a.pairs[1].track, ==, 0);
	g_assert_cmpfloat_with_epsilon(a.pairs[1].distance, pair, 1e-9);
	g_assert_false(a.pairs[1].length_fits);
	g_assert_true(a.pairs[1].length_near);
	g_assert_cmpfloat_with_epsilon(a.worst, pair, 1e-9);
	g_assert_cmpint(a.worst_file, ==, 1);
	g_assert_cmpfloat_with_epsilon(a.distance, 2.0 * pair / 12.0, 1e-9);
	axis_music_assignment_clear(&a);
	/* On vinyl, 5 seconds is within the grace of 10. */
	g_assert_cmpint(axis_music_grace_ms(AXIS_MUSIC_SOURCE_VINYL), ==, AXIS_MUSIC_GRACE_LONG_MS);
	g_assert_cmpint(axis_music_grace_ms(AXIS_MUSIC_SOURCE_SBD), ==, AXIS_MUSIC_GRACE_LONG_MS);
	g_assert_cmpint(axis_music_grace_ms(AXIS_MUSIC_SOURCE_CD), ==, AXIS_MUSIC_GRACE_MS);
	g_assert_cmpint(axis_music_grace_ms(AXIS_MUSIC_SOURCE_NONE), ==, AXIS_MUSIC_GRACE_MS);
	g_assert_true(axis_music_assign(&copperfen_folder, files, 3, &copperfen,
		axis_music_grace_ms(AXIS_MUSIC_SOURCE_VINYL), &a));
	g_assert_cmpfloat_with_epsilon(a.distance, 0.0, 1e-12);
	g_assert_true(a.pairs[1].length_fits);
	axis_music_assignment_clear(&a);
	files[1].length_ms = 241000;

	/* A file more than the tracks: one left without a track, 0.9 over
	 * 3 + 3 + 6 + 0.9. */
	g_assert_true(axis_music_assign(&copperfen_folder, files, 4, &copperfen, AXIS_MUSIC_GRACE_MS, &a));
	g_assert_cmpint(a.pairs[3].track, ==, -1);
	g_assert_cmpuint(a.unmatched, ==, 1);
	g_assert_cmpfloat_with_epsilon(a.distance, 0.9 / 12.9, 1e-9);
	axis_music_assignment_clear(&a);

	/* A track without a file: 0.6 over 3 + 3 + 4 + 0.6. */
	g_assert_true(axis_music_assign(&copperfen_folder, files + 1, 2, &copperfen, AXIS_MUSIC_GRACE_MS, &a));
	g_assert_cmpuint(a.missing, ==, 1);
	g_assert_cmpint(a.file_of[2], ==, -1);
	g_assert_cmpfloat_with_epsilon(a.distance, 0.6 / 10.6, 1e-9);
	axis_music_assignment_clear(&a);

	/* A title one letter off: 1 of 13 letters, times 3 over 3 + 2 + 1 + 2.
	 * (Rule 4 takes it, its number and length the track's: the distance is
	 * the same, /music/assign/title-anchored.) */
	files[1].title = "Example Night";
	g_assert_true(axis_music_assign(&copperfen_folder, files, 3, &copperfen, AXIS_MUSIC_GRACE_MS, &a));
	g_assert_false(a.pairs[1].title_fits);
	g_assert_true(a.pairs[1].title_fits_anchored);
	g_assert_cmpfloat_with_epsilon(a.pairs[1].distance, 3.0 * (1.0 / 13.0) / 8.0, 1e-9);
	axis_music_assignment_clear(&a);
	/* A title with censoring marks is the track's own, by the rules of
	 * the search's words, and so is one without its "g". */
	files[1].title = "Ex*mple Light";
	g_assert_true(axis_music_assign(&copperfen_folder, files, 3, &copperfen, AXIS_MUSIC_GRACE_MS, &a));
	g_assert_true(a.pairs[1].title_fits);
	g_assert_cmpfloat_with_epsilon(a.pairs[1].distance, 0.0, 1e-12);
	axis_music_assignment_clear(&a);
	g_assert_cmpfloat_with_epsilon(axis_music_title_distance("Goin' Down the Example Road",
		"Going Down the Example Road"), 0.0, 1e-12);
	/* "example light live" folded: 5 letters more of 18. */
	g_assert_cmpfloat_with_epsilon(axis_music_title_distance("Example Light (Live)", "Example Light"), 5.0 / 18.0,
		1e-9);
	g_assert_cmpfloat_with_epsilon(axis_music_title_distance(NULL, "Example Light"), 1.0, 1e-12);
	files[1].title = "Example Light";

	/* A recording id that is another's weighs 10 on a pair that no number
	 * anchors: over 3 + 2 + 2 + 10 (with its number, /music/assign/
	 * recording-stale). */
	files[1].recording_id = "e7000000-0000-4000-8000-000000000009";
	files[1].number = -1;
	g_assert_true(axis_music_assign(&copperfen_folder, files, 3, &copperfen, AXIS_MUSIC_GRACE_MS, &a));
	g_assert_cmpfloat_with_epsilon(a.pairs[1].distance, 10.0 / 17.0, 1e-9);
	g_assert_cmpfloat(a.worst, >, AXIS_MUSIC_TRACK_DISTANCE_MAX);
	axis_music_assignment_clear(&a);
	files[1].number = 1;
	/* Its own recording id costs nothing. */
	files[1].recording_id = "E7000000-0000-4000-8000-000000000001";
	g_assert_true(axis_music_assign(&copperfen_folder, files, 3, &copperfen, AXIS_MUSIC_GRACE_MS, &a));
	g_assert_cmpfloat_with_epsilon(a.pairs[1].distance, 0.0, 1e-12);
	axis_music_assignment_clear(&a);
	files[1].recording_id = NULL;

	/* A file with no title of its own costs the title's whole penalty (3
	 * over the title's and the artist's 3 + 2); one with no length or
	 * number is not held to another. */
	files[1].title = NULL;
	files[1].length_ms = -1;
	files[1].number = -1;
	g_assert_true(axis_music_assign(&copperfen_folder, files, 3, &copperfen, AXIS_MUSIC_GRACE_MS, &a));
	g_assert_cmpint(a.pairs[1].track, ==, 0);
	g_assert_cmpfloat_with_epsilon(a.pairs[1].distance, 3.0 / 5.0, 1e-9);
	axis_music_assignment_clear(&a);
}

/*
 * (Stage 4, design.md section 11.)  A pair whose title and number (on its
 * disc, when the file says one) are its track's has its length taken as
 * fitting up to the long grace of 10 seconds, on a CD as on vinyl
 * (length_fits_anchored), while length_fits and the distance stay as the
 * grace gives them; without the number, with another disc, or with another
 * title, it does not.  And how many outliers a folder may have.
 */
static void
test_assign_anchored(void)
{
	static const AxisMusicTrackFacts two_discs[] = {
		{ 1, 1, 1, 241000, "Example Light", "Bo Sample", NULL },
		{ 1, 2, 2, 198000, "Copperfen Nights", "Bo Sample", NULL },
		{ 2, 1, 3, 305000, "Saltmere Road", "Bo Sample", NULL },
	};
	AxisMusicReleaseFacts release = copperfen;
	AxisMusicFileFacts files[3] = {
		{ 245071, 1, -1, "Example Light", "Bo Sample", NULL },
		{ 198000, 2, -1, "Copperfen Nights", "Bo Sample", NULL },
		{ 309000, 1, 2, "Saltmere Road", "Bo Sample", NULL },
	};
	AxisMusicAssignment a;
	gdouble pair;

	release.tracks = two_discs;
	release.n_tracks = G_N_ELEMENTS(two_discs);
	release.media = 2;

	/* 4,071 ms longer, its title and number its track's: fits; the
	 * distance is the penalty from the grace of 3 seconds on. */
	g_assert_true(axis_music_assign(&copperfen_folder, files, 3, &release, AXIS_MUSIC_GRACE_MS, &a));
	g_assert_cmpint(a.pairs[0].track, ==, 0);
	g_assert_true(a.pairs[0].title_fits);
	g_assert_true(a.pairs[0].number_fits);
	g_assert_true(a.pairs[0].length_known);
	g_assert_cmpint(a.pairs[0].longer_ms, ==, 4071);
	g_assert_false(a.pairs[0].length_fits);
	g_assert_true(a.pairs[0].length_fits_anchored);
	pair = 2.0 * (1071.0 / 37000.0) / 8.0;
	g_assert_cmpfloat_with_epsilon(a.pairs[0].distance, pair, 1e-9);
	/* Disc 2, track 1, 4 seconds longer: its disc and number. */
	g_assert_cmpint(a.pairs[2].track, ==, 2);
	g_assert_true(a.pairs[2].number_fits);
	g_assert_true(a.pairs[2].length_fits_anchored);
	g_assert_true(a.pairs[1].length_fits);
	g_assert_true(a.pairs[1].length_fits_anchored);
	axis_music_assignment_clear(&a);

	/* 10 seconds longer, and 10 shorter: within; 10.001 seconds: not. */
	files[0].length_ms = 251000;
	g_assert_true(axis_music_assign(&copperfen_folder, files, 3, &release, AXIS_MUSIC_GRACE_MS, &a));
	g_assert_true(a.pairs[0].length_fits_anchored);
	axis_music_assignment_clear(&a);
	files[0].length_ms = 231000;
	g_assert_true(axis_music_assign(&copperfen_folder, files, 3, &release, AXIS_MUSIC_GRACE_MS, &a));
	g_assert_cmpint(a.pairs[0].longer_ms, ==, -10000);
	g_assert_true(a.pairs[0].length_fits_anchored);
	axis_music_assignment_clear(&a);
	files[0].length_ms = 251001;
	g_assert_true(axis_music_assign(&copperfen_folder, files, 3, &release, AXIS_MUSIC_GRACE_MS, &a));
	g_assert_cmpint(a.pairs[0].track, ==, 0);
	g_assert_true(a.pairs[0].title_fits);
	g_assert_true(a.pairs[0].number_fits);
	g_assert_false(a.pairs[0].length_fits_anchored);
	axis_music_assignment_clear(&a);

	/* No number: the grace of 3 seconds. */
	files[0].length_ms = 245071;
	files[0].number = -1;
	g_assert_true(axis_music_assign(&copperfen_folder, files, 3, &release, AXIS_MUSIC_GRACE_MS, &a));
	g_assert_cmpint(a.pairs[0].track, ==, 0);
	g_assert_false(a.pairs[0].number_fits);
	g_assert_false(a.pairs[0].length_fits_anchored);
	axis_music_assignment_clear(&a);
	/* Another number. */
	files[0].number = 3;
	g_assert_true(axis_music_assign(&copperfen_folder, files, 3, &release, AXIS_MUSIC_GRACE_MS, &a));
	g_assert_cmpint(a.pairs[0].track, ==, 0);
	g_assert_false(a.pairs[0].number_fits);
	g_assert_false(a.pairs[0].length_fits_anchored);
	axis_music_assignment_clear(&a);
	files[0].number = 1;
	/* Another disc: disc 1 has no Saltmere Road at 1. */
	files[2].disc = 1;
	g_assert_true(axis_music_assign(&copperfen_folder, files, 3, &release, AXIS_MUSIC_GRACE_MS, &a));
	g_assert_cmpint(a.pairs[2].track, ==, 2);
	g_assert_false(a.pairs[2].number_fits);
	g_assert_false(a.pairs[2].length_fits_anchored);
	axis_music_assignment_clear(&a);
	files[2].disc = 2;
	/* Another title. */
	files[0].title = "Example Light (Demo)";
	g_assert_true(axis_music_assign(&copperfen_folder, files, 3, &release, AXIS_MUSIC_GRACE_MS, &a));
	g_assert_cmpint(a.pairs[0].track, ==, 0);
	g_assert_false(a.pairs[0].title_fits);
	g_assert_true(a.pairs[0].number_fits);
	g_assert_false(a.pairs[0].length_fits_anchored);
	axis_music_assignment_clear(&a);
	files[0].title = "Example Light";
	/* A length not known fits, as before. */
	files[0].length_ms = -1;
	g_assert_true(axis_music_assign(&copperfen_folder, files, 3, &release, AXIS_MUSIC_GRACE_MS, &a));
	g_assert_false(a.pairs[0].length_known);
	g_assert_true(a.pairs[0].length_fits);
	g_assert_true(a.pairs[0].length_fits_anchored);
	axis_music_assignment_clear(&a);

	/* Outliers: none below 4 files, then one, then one in ten. */
	g_assert_cmpuint(axis_music_outliers_allowed(0), ==, 0);
	g_assert_cmpuint(axis_music_outliers_allowed(3), ==, 0);
	g_assert_cmpuint(axis_music_outliers_allowed(4), ==, 1);
	g_assert_cmpuint(axis_music_outliers_allowed(19), ==, 1);
	g_assert_cmpuint(axis_music_outliers_allowed(20), ==, 2);
	g_assert_cmpuint(axis_music_outliers_allowed(27), ==, 2);
	g_assert_cmpuint(axis_music_outliers_allowed(30), ==, 3);
	g_assert_cmpuint(axis_music_outliers_allowed(200), ==, 20);
}

/*
 * (Stage 4, design.md section 11.)  A recording id that is not the track's,
 * on a pair whose title, number (on the file's disc, when it states one)
 * and length (within the anchored grace, or not known) are the track's, is
 * left out of the pair's distance, as a stale tag, and recorded on the pair
 * (recording_differs), and so is it when the title is close to the track's
 * and taken by rule 4 (title_fits_anchored); with another title, another
 * number or disc, or a length beyond the anchored grace (beyond the plain
 * grace with a close title), it weighs 10 as before; the same id
 * weighs as before.  The assignment uses the same distance, so a file whose
 * stale id is another track's is still its own track's.
 */
static void
test_assign_recording_stale(void)
{
	static const gchar *const stale = "e7000000-0000-4000-8000-000000000009";
	AxisMusicFileFacts files[3] = {
		{ 241000, 1, -1, "Example Light", "Bo Sample", NULL },
		{ 198000, 2, -1, "Copperfen Nights", "Bo Sample", "e7000000-0000-4000-8000-000000000002" },
		{ 305000, 3, -1, "Saltmere Road", "Bo Sample", "e7000000-0000-4000-8000-000000000003" },
	};
	AxisMusicPair pair;
	AxisMusicAssignment a;

	/* Anchored: left out, the pair as close as with no id. */
	files[0].recording_id = stale;
	g_assert_true(axis_music_assign(&copperfen_folder, files, 3, &copperfen, AXIS_MUSIC_GRACE_MS, &a));
	g_assert_cmpint(a.pairs[0].track, ==, 0);
	g_assert_true(a.pairs[0].recording_differs);
	g_assert_cmpfloat_with_epsilon(a.pairs[0].distance, 0.0, 1e-12);
	g_assert_false(a.pairs[1].recording_differs);
	g_assert_cmpfloat_with_epsilon(a.worst, 0.0, 1e-12);
	g_assert_cmpfloat_with_epsilon(a.distance, 0.0, 1e-12);
	axis_music_assignment_clear(&a);
	/* (The cost of the assignment's matrix, with no pair to fill.) */
	g_assert_cmpfloat_with_epsilon(axis_music_track_distance(&files[0], &copperfen_tracks[0], AXIS_MUSIC_GRACE_MS,
		NULL), 0.0, 1e-12);
	/* 5 seconds longer, within the anchored grace: the length's penalty
	 * over 3 + 2 + 1 + 2, as with no id. */
	files[0].length_ms = 246000;
	g_assert_cmpfloat_with_epsilon(axis_music_track_distance(&files[0], &copperfen_tracks[0], AXIS_MUSIC_GRACE_MS,
		&pair), 2.0 * (2000.0 / 37000.0) / 8.0, 1e-9);
	g_assert_true(pair.recording_differs);
	g_assert_false(pair.length_fits);
	g_assert_true(pair.length_fits_anchored);
	/* 10 seconds longer: still within; 10.001 seconds: the id weighs. */
	files[0].length_ms = 251000;
	g_assert_cmpfloat_with_epsilon(axis_music_track_distance(&files[0], &copperfen_tracks[0], AXIS_MUSIC_GRACE_MS,
		&pair), 2.0 * (7000.0 / 37000.0) / 8.0, 1e-9);
	files[0].length_ms = 251001;
	g_assert_cmpfloat_with_epsilon(axis_music_track_distance(&files[0], &copperfen_tracks[0], AXIS_MUSIC_GRACE_MS,
		&pair), (2.0 * (7001.0 / 37000.0) + 10.0) / 18.0, 1e-9);
	g_assert_true(pair.recording_differs);
	g_assert_false(pair.length_fits_anchored);
	/* No length known: left out. */
	files[0].length_ms = -1;
	g_assert_cmpfloat_with_epsilon(axis_music_track_distance(&files[0], &copperfen_tracks[0], AXIS_MUSIC_GRACE_MS,
		&pair), 0.0, 1e-12);
	g_assert_true(pair.recording_differs);
	files[0].length_ms = 241000;

	/* A title close to the track's (one letter of 13), taken by rule 4 as
	 * its number and its length within 3 seconds name the track: the id is
	 * left out too, the title's soft penalty over 3 + 2 + 1 + 2. */
	files[0].title = "Example Night";
	g_assert_true(axis_music_assign(&copperfen_folder, files, 3, &copperfen, AXIS_MUSIC_GRACE_MS, &a));
	g_assert_cmpint(a.pairs[0].track, ==, 0);
	g_assert_false(a.pairs[0].title_fits);
	g_assert_true(a.pairs[0].title_fits_anchored);
	g_assert_true(a.pairs[0].recording_differs);
	g_assert_cmpfloat_with_epsilon(a.pairs[0].distance, (3.0 / 13.0) / 8.0, 1e-9);
	axis_music_assignment_clear(&a);
	/* A close title 5 seconds off: rule 4 asks for the plain grace, so the
	 * title is not taken and the id weighs, over 3 + 2 + 1 + 2 + 10. */
	files[0].length_ms = 246000;
	g_assert_cmpfloat_with_epsilon(axis_music_track_distance(&files[0], &copperfen_tracks[0], AXIS_MUSIC_GRACE_MS,
		&pair), (3.0 / 13.0 + 2.0 * (2000.0 / 37000.0) + 10.0) / 18.0, 1e-9);
	g_assert_false(pair.title_fits_anchored);
	g_assert_false(pair.length_fits_anchored);
	files[0].length_ms = 241000;
	/* Another title, beyond the bound ("example nights out", 6 of 18): the
	 * id weighs, over 3 + 2 + 1 + 2 + 10. */
	files[0].title = "Example Nights Out";
	g_assert_true(axis_music_assign(&copperfen_folder, files, 3, &copperfen, AXIS_MUSIC_GRACE_MS, &a));
	g_assert_cmpint(a.pairs[0].track, ==, 0);
	g_assert_false(a.pairs[0].title_fits);
	g_assert_false(a.pairs[0].title_fits_anchored);
	g_assert_true(a.pairs[0].recording_differs);
	g_assert_cmpfloat_with_epsilon(a.pairs[0].distance, (3.0 * (6.0 / 18.0) + 10.0) / 18.0, 1e-9);
	g_assert_cmpfloat(a.worst, >, AXIS_MUSIC_TRACK_DISTANCE_MAX);
	axis_music_assignment_clear(&a);
	files[0].title = "Example Light";
	/* Another number: the id weighs, with the number's 1. */
	files[0].number = 3;
	g_assert_true(axis_music_assign(&copperfen_folder, files, 3, &copperfen, AXIS_MUSIC_GRACE_MS, &a));
	g_assert_cmpint(a.pairs[0].track, ==, 0);
	g_assert_false(a.pairs[0].number_fits);
	g_assert_cmpfloat_with_epsilon(a.pairs[0].distance, 11.0 / 18.0, 1e-9);
	axis_music_assignment_clear(&a);
	/* No number: no place says it, and the id weighs, over 3 + 2 + 2 + 10. */
	files[0].number = -1;
	g_assert_cmpfloat_with_epsilon(axis_music_track_distance(&files[0], &copperfen_tracks[0], AXIS_MUSIC_GRACE_MS,
		&pair), 10.0 / 17.0, 1e-9);
	g_assert_true(pair.recording_differs);
	files[0].number = 1;
	/* Its number on another disc than the track's. */
	files[0].disc = 2;
	g_assert_cmpfloat_with_epsilon(axis_music_track_distance(&files[0], &copperfen_tracks[0], AXIS_MUSIC_GRACE_MS,
		&pair), 11.0 / 18.0, 1e-9);
	g_assert_false(pair.number_fits);
	files[0].disc = -1;

	/* The same id, in another case: weighed as before, 0 of 10, so 5
	 * seconds off is the length's penalty over 3 + 2 + 1 + 2 + 10. */
	files[0].recording_id = "E7000000-0000-4000-8000-000000000001";
	g_assert_cmpfloat_with_epsilon(axis_music_track_distance(&files[0], &copperfen_tracks[0], AXIS_MUSIC_GRACE_MS,
		&pair), 0.0, 1e-12);
	g_assert_false(pair.recording_differs);
	files[0].length_ms = 246000;
	g_assert_cmpfloat_with_epsilon(axis_music_track_distance(&files[0], &copperfen_tracks[0], AXIS_MUSIC_GRACE_MS,
		&pair), 2.0 * (2000.0 / 37000.0) / 18.0, 1e-9);
	g_assert_false(pair.recording_differs);
	files[0].length_ms = 241000;

	/* A stale id that is another track's recording (MusicBrainz merged
	 * them): the file is still assigned to its own track, at 0, and that
	 * other track keeps its own file. */
	files[0].recording_id = "e7000000-0000-4000-8000-000000000002";
	g_assert_true(axis_music_assign(&copperfen_folder, files, 3, &copperfen, AXIS_MUSIC_GRACE_MS, &a));
	g_assert_cmpint(a.pairs[0].track, ==, 0);
	g_assert_cmpint(a.pairs[1].track, ==, 1);
	g_assert_cmpint(a.pairs[2].track, ==, 2);
	g_assert_true(a.pairs[0].recording_differs);
	g_assert_cmpfloat_with_epsilon(a.distance, 0.0, 1e-12);
	axis_music_assignment_clear(&a);
}

/* (Recognition's rule 6, its last try.)  Two titles of albums: how alike,
 * the same either way round. */
static void
test_assign_titles_of_albums(void)
{
	static const struct { const gchar *a; const gchar *b; gdouble like; } rows[] = {
		{ "All Harbour Lights", "All Harbour Light", 1.0 },
		{ "The Sound of Grey Water", "Sound of Grey Water", 8.0 / 9.0 },
		{ "Grey Harbour Water", "Grey Water", 0.8 },
		{ "Harbour Lights", "Harbour Songs", 0.5 },
		{ "L.A.Harbour", "L.A. Harbour", 1.0 },
		{ "Saltmere", "Salt Mere", 1.0 },
		{ "Lights", "Light", 1.0 },
		{ "Tide Life", "Tide Life: The Long Shore", 0.9 },
		{ "Old Harbour Lights Song", "Harbour Lights", 2.0 / 3.0 },
		{ "Tide Life: The Long Shore", "Tide Life: Another Day", 0.6 },
		/* Alike for a question, though they are often two albums. */
		{ "Riverton", "Riverton II", 2.0 / 3.0 },
		{ "Riverton", "Riverton 2", 2.0 / 3.0 },
		{ "Riverton", "Riverton Two", 2.0 / 3.0 },
		{ "Riverton XXI", "Riverton XXII", 0.5 },
		{ "Tide Life", "Tide Life: Volume 1", 0.9 },
		{ "Tide Life Volume 1", "Tide Life Volume 2", 0.75 },
		{ "Harbour Songs A", "Harbour Songs B", 2.0 / 3.0 },
		{ "Harbour Lights EP", "Harbour Lights", 0.8 },
		{ "Harbour Lights (Live)", "Harbour Lights", 0.8 },
		{ "Harbour Lights Remixes", "Harbour Lights", 0.8 },
		{ "Harbour Lights Demos", "Harbour Lights", 0.8 },
		{ "Harbour Lights Compilation", "Harbour Lights", 0.8 },
		{ "Harbour Lights Single", "Harbour Lights", 0.8 },
		{ "Harbour Lights Split", "Harbour Lights", 0.8 },
		{ "Harbour Lights Revisited", "Harbour Lights", 0.8 },
		/* Not alike: nothing, or only small words. */
		{ "Harbour Lights", "Iron Valve", 0.0 },
		{ "The Sound of It", "The End of It", 0.75 },
		{ "The Valve", "The Piston", 0.0 },
		{ "Volume One", "Volume Two", 0.0 },
		{ "+++", "+++", 1.0 },
		{ "+++", "Harbour", 0.0 },
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		guint k;

		for (k = 0; k < 2; k++) {
			const gchar *a = k == 0 ? rows[i].a : rows[i].b;
			const gchar *b = k == 0 ? rows[i].b : rows[i].a;
			gdouble like = axis_music_titles_likeness(a, b);

			if (ABS(like - rows[i].like) > 1e-9)
				g_error("\"%s\" and \"%s\": alike %f", a, b, like);
		}
	}
	g_assert_cmpfloat(axis_music_titles_likeness(NULL, "Harbour"), ==, 0.0);
}

/*
 * (Stage 4, rule 4.)  Two titles close to one another.  The shapes of a real
 * collection's title tags against MusicBrainz's titles, with made-up names,
 * are close: (a) spacing, (b) one letter mistyped; or the same: (c) the
 * multiplication sign, (d) the placeholders, (e) signs alone, the same text.
 * The pairs that are two songs are not, however few letters they differ by:
 * another number in digits, in words or in roman numerals, an intro and an
 * outro, a reprise, a live version, a remix.  The bound is pinned from both
 * sides: 2 of 10 letters is close, 2 of 9 is not.
 */
static void
test_assign_titles_near(void)
{
	static const struct { const gchar *a; const gchar *b; gboolean same; gboolean near; } rows[] = {
		/* (a) */
		{ "Saltmere 214", "Saltmere214", FALSE, TRUE },
		{ "Wadin'In", "Wadin\xe2\x80\x99 In", FALSE, TRUE },
		{ "Fen light", "Fenlight", FALSE, TRUE },
		{ "B D Q", "BDQ", FALSE, TRUE },
		/* (b) */
		{ "Saltglass", "Saltgrass", FALSE, TRUE },
		{ "Example Night", "Example Light", FALSE, TRUE },
		{ "Copperfens", "Coppervans", FALSE, TRUE },
		{ "Ferry", "Furry", FALSE, TRUE },
		/* (c), (d), (e) */
		{ "tallow x amber", "tallow \xc3\x97 amber", TRUE, TRUE },
		{ "[untitled]", "[unknown]", TRUE, TRUE },
		{ "\\\\\\\\\\\\\\\\\\\\", "\\\\\\\\\\\\\\\\\\\\", TRUE, TRUE },
		{ ">>>>>>>>>>", ">>>>>>>>>", FALSE, FALSE },
		{ "//////////", "++++++++++", FALSE, FALSE },
		{ "++++++++++", "Example Light", FALSE, FALSE },
		/* Beyond the bound. */
		{ "Copperfen", "Coppervan", FALSE, FALSE },
		{ "Sin", "Sing", FALSE, FALSE },
		{ "Example Nights Out", "Example Light", FALSE, FALSE },
		/* Two songs: each but "Intro" and "Outro" (2 of 5) within the bound
		 * by its letters. */
		{ "Part 1", "Part 2", FALSE, FALSE },
		{ "Saltmere 214", "Saltmere 215", FALSE, FALSE },
		{ "Part I", "Part II", FALSE, FALSE },
		{ "Chapter Nine", "Chapter Five", FALSE, FALSE },
		{ "Intro", "Outro", FALSE, FALSE },
		{ "Copperfen Intro", "Copperfen Outro", FALSE, FALSE },
		{ "The Slow and Silted Copperfen Lane", "The Slow and Silted Copperfen Lane (Reprise)", FALSE, FALSE },
		{ "The Slow and Silted Copperfen Lane", "The Slow and Silted Copperfen Lane (Live)", FALSE, FALSE },
		{ "The Slow and Silted Copperfen Lane", "The Slow and Silted Copperfen Lane (Remix)", FALSE, FALSE },
		{ "Example Alive", "Example A Live", FALSE, FALSE },
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		gboolean same = axis_music_titles_same(rows[i].a, rows[i].b);
		gboolean near = axis_music_titles_near(rows[i].a, rows[i].b);

		if (same != rows[i].same || near != rows[i].near || axis_music_titles_near(rows[i].b, rows[i].a) != near)
			g_error("\"%s\" and \"%s\": same %d, near %d", rows[i].a, rows[i].b, same, near);
	}
	/* (Each of the two songs is within the bound by its letters: what keeps
	 * them apart is what they count.) */
	g_assert_cmpfloat(axis_music_title_distance("Part 1", "Part 2"), <=, AXIS_MUSIC_TITLE_NEAR_MAX);
	g_assert_cmpfloat(axis_music_title_distance("Part I", "Part II"), <=, AXIS_MUSIC_TITLE_NEAR_MAX);
	g_assert_cmpfloat(axis_music_title_distance("Chapter Nine", "Chapter Five"), <=, AXIS_MUSIC_TITLE_NEAR_MAX);
	g_assert_cmpfloat(axis_music_title_distance("Copperfen Intro", "Copperfen Outro"), <=, AXIS_MUSIC_TITLE_NEAR_MAX);
	g_assert_cmpfloat(axis_music_title_distance("The Slow and Silted Copperfen Lane",
		"The Slow and Silted Copperfen Lane (Reprise)"), <=, AXIS_MUSIC_TITLE_NEAR_MAX);
	g_assert_cmpfloat(axis_music_title_distance("The Slow and Silted Copperfen Lane",
		"The Slow and Silted Copperfen Lane (Live)"), <=, AXIS_MUSIC_TITLE_NEAR_MAX);
	g_assert_cmpfloat_with_epsilon(axis_music_title_distance("Copperfens", "Coppervans"), 0.2, 1e-12);
	g_assert_cmpfloat_with_epsilon(axis_music_title_distance("Copperfen", "Coppervan"), 2.0 / 9.0, 1e-12);
	/* Spaces alone, beyond the bound by its letters (2 of 5). */
	g_assert_cmpfloat(axis_music_title_distance("B D Q", "BDQ"), >, AXIS_MUSIC_TITLE_NEAR_MAX);
	/* Signs alone have no folded form: the same text is at 0, another at 1. */
	g_assert_cmpfloat_with_epsilon(axis_music_title_distance(">>>>>>>>>>", ">>>>>>>>>>"), 0.0, 1e-12);
	g_assert_cmpfloat_with_epsilon(axis_music_title_distance(">>>>>>>>>>", ">>>>>>>>>"), 1.0, 1e-12);
	{
		g_autoptr(AxisMusicTitleForm) signs = axis_music_title_form_new(" ++++++++++ ");
		g_autoptr(AxisMusicTitleForm) times = axis_music_title_form_new("tallow \xc3\x97 amber");

		g_assert_nonnull(signs);
		g_assert_null(axis_music_title_form_folded(signs));
		g_assert_cmpstr(axis_music_title_form_folded(times), ==, "tallow x amber");
		g_assert_null(axis_music_title_form_new("   "));
		g_assert_null(axis_music_title_form_new(NULL));
	}
	g_assert_false(axis_music_titles_near(NULL, "Example Light"));
	g_assert_false(axis_music_titles_near("Example Light", NULL));
	/* (What other modules fold is as it was: the shared folding drops the
	 * sign.) */
	{
		g_autofree gchar *shared = axis_music_fold("tallow \xc3\x97 amber");

		g_assert_cmpstr(shared, ==, "tallow amber");
	}
}

/*
 * (Stage 4, rule 4.)  A title close to its track's is taken as the track's
 * (title_fits_anchored) only when the number is the track's (on its disc,
 * when the file states one) and both lengths are known and within the plain
 * grace of the source, never the long grace of rule 1; title_fits stays
 * the exact fact, and the distance keeps the title's soft penalty.  The
 * shapes of a real collection's tags, numbered and timed as their tracks,
 * are all taken; an intro for an outro is not.
 */
static void
test_assign_title_anchored(void)
{
	static const AxisMusicTrackFacts two_discs[] = {
		{ 1, 1, 1, 241000, "Example Light", "Bo Sample", NULL },
		{ 2, 1, 2, 241000, "Example Light", "Bo Sample", NULL },
	};
	static const AxisMusicTrackFacts shapes[] = {
		{ 1, 1, 1, 201000, "Saltmere214", NULL, NULL },
		{ 1, 2, 2, 202000, "Wadin\xe2\x80\x99 In", NULL, NULL },
		{ 1, 3, 3, 203000, "Saltgrass", NULL, NULL },
		{ 1, 4, 4, 204000, "tallow \xc3\x97 amber", NULL, NULL },
		{ 1, 5, 5, 205000, "[unknown]", NULL, NULL },
		{ 1, 6, 6, 206000, "\\\\\\\\\\\\\\\\\\\\", NULL, NULL },
		{ 1, 7, 7, 207000, ">>>>>>>>>>", NULL, NULL },
		{ 1, 8, 8, 208000, "Copperfen Outro", NULL, NULL },
	};
	static const struct { const gchar *title; gboolean exact; gboolean taken; } tags[] = {
		{ "Saltmere 214", FALSE, TRUE },
		{ "Wadin'In", FALSE, TRUE },
		{ "Saltglass", FALSE, TRUE },
		{ "tallow x amber", TRUE, TRUE },
		{ "[untitled]", TRUE, TRUE },
		{ "\\\\\\\\\\\\\\\\\\\\", TRUE, TRUE },
		{ ">>>>>>>>>>", TRUE, TRUE },
		{ "Copperfen Intro", FALSE, FALSE },
	};
	AxisMusicTrackFacts t = copperfen_tracks[0];
	AxisMusicFileFacts file = { 241000, 1, -1, "Example Night", "Bo Sample", NULL };
	AxisMusicReleaseFacts release = copperfen;
	AxisMusicFileFacts files[G_N_ELEMENTS(shapes)];
	AxisMusicPair pair;
	AxisMusicAssignment a;
	guint i;

	t.recording_id = NULL;
	/* Number and length the track's: taken, at the title's soft penalty, 1
	 * of 13 letters times 3 over 3 + 2 + 1 + 2. */
	g_assert_cmpfloat_with_epsilon(axis_music_track_distance(&file, &t, AXIS_MUSIC_GRACE_MS, &pair),
		3.0 * (1.0 / 13.0) / 8.0, 1e-9);
	g_assert_false(pair.title_fits);
	g_assert_true(pair.title_fits_anchored);
	/* The number: none, or another. */
	file.number = -1;
	(void)axis_music_track_distance(&file, &t, AXIS_MUSIC_GRACE_MS, &pair);
	g_assert_false(pair.title_fits_anchored);
	file.number = 2;
	(void)axis_music_track_distance(&file, &t, AXIS_MUSIC_GRACE_MS, &pair);
	g_assert_false(pair.title_fits_anchored);
	file.number = 1;
	/* The disc, when the file states one: its own, taken; another, not. */
	file.disc = 2;
	(void)axis_music_track_distance(&file, &two_discs[1], AXIS_MUSIC_GRACE_MS, &pair);
	g_assert_true(pair.number_fits);
	g_assert_true(pair.title_fits_anchored);
	(void)axis_music_track_distance(&file, &two_discs[0], AXIS_MUSIC_GRACE_MS, &pair);
	g_assert_false(pair.number_fits);
	g_assert_false(pair.title_fits_anchored);
	file.disc = -1;
	/* The length known on both sides. */
	file.length_ms = -1;
	(void)axis_music_track_distance(&file, &t, AXIS_MUSIC_GRACE_MS, &pair);
	g_assert_true(pair.length_fits);
	g_assert_false(pair.title_fits_anchored);
	file.length_ms = 241000;
	t.length_ms = -1;
	(void)axis_music_track_distance(&file, &t, AXIS_MUSIC_GRACE_MS, &pair);
	g_assert_false(pair.title_fits_anchored);
	t.length_ms = 241000;
	/* The plain grace: 3 seconds off, taken; 3.001, not; 10 seconds, within
	 * rule 1's long grace, not either, and rule 1 does not take the length
	 * of a close title. */
	file.length_ms = 244000;
	(void)axis_music_track_distance(&file, &t, AXIS_MUSIC_GRACE_MS, &pair);
	g_assert_true(pair.title_fits_anchored);
	file.length_ms = 244001;
	(void)axis_music_track_distance(&file, &t, AXIS_MUSIC_GRACE_MS, &pair);
	g_assert_false(pair.title_fits_anchored);
	g_assert_false(pair.length_fits_anchored);
	file.length_ms = 251000;
	(void)axis_music_track_distance(&file, &t, AXIS_MUSIC_GRACE_MS, &pair);
	g_assert_false(pair.title_fits_anchored);
	g_assert_false(pair.length_fits_anchored);
	/* The grace is the source's: on vinyl, 10 seconds is plain. */
	(void)axis_music_track_distance(&file, &t, AXIS_MUSIC_GRACE_LONG_MS, &pair);
	g_assert_true(pair.length_fits);
	g_assert_true(pair.title_fits_anchored);
	file.length_ms = 241000;
	/* Close: beyond the bound, not taken. */
	file.title = "Example Nights Out";
	(void)axis_music_track_distance(&file, &t, AXIS_MUSIC_GRACE_MS, &pair);
	g_assert_false(pair.title_fits_anchored);
	file.title = "Example Light";
	(void)axis_music_track_distance(&file, &t, AXIS_MUSIC_GRACE_MS, &pair);
	g_assert_true(pair.title_fits);
	g_assert_true(pair.title_fits_anchored);
	/* A file with no title is not close to any. */
	file.title = NULL;
	(void)axis_music_track_distance(&file, &t, AXIS_MUSIC_GRACE_MS, &pair);
	g_assert_false(pair.title_fits_anchored);

	/* The shapes, each numbered and timed as its track. */
	release.tracks = shapes;
	release.n_tracks = G_N_ELEMENTS(shapes);
	for (i = 0; i < G_N_ELEMENTS(shapes); i++) {
		files[i].length_ms = shapes[i].length_ms + 1200;
		files[i].number = (gint)i + 1;
		files[i].disc = -1;
		files[i].title = tags[i].title;
		files[i].artist = NULL;
		files[i].recording_id = NULL;
	}
	g_assert_true(axis_music_assign(NULL, files, G_N_ELEMENTS(shapes), &release, AXIS_MUSIC_GRACE_MS, &a));
	for (i = 0; i < G_N_ELEMENTS(shapes); i++) {
		const AxisMusicPair *p = &a.pairs[i];

		if (p->track != (gint)i || p->title_fits != tags[i].exact || p->title_fits_anchored != tags[i].taken)
			g_error("\"%s\" against \"%s\": track %d, exact %d, taken %d", tags[i].title, shapes[i].title, p->track,
				p->title_fits, p->title_fits_anchored);
	}
	axis_music_assignment_clear(&a);
}

/* Another artist and another album, by the folder's tags: the album is
 * farther off than a download is taken at, though every song fits; a
 * compilation's folder says Various Artists. */
static void
test_assign_album_evidence(void)
{
	AxisMusicFileFacts files[3] = {
		{ 241000, 1, -1, "Example Light", NULL, NULL },
		{ 198000, 2, -1, "Copperfen Nights", NULL, NULL },
		{ 305000, 3, -1, "Saltmere Road", NULL, NULL },
	};
	AxisMusicFolderFacts other = { "Ann Example", "Tidewater Almanac", NULL, 2019, 1, FALSE, 0, FALSE };
	AxisMusicFolderFacts released = { "Bo Sample", "Copperfen Nights", "c7000000-0000-4000-8000-000000000009", 2021, 2,
		FALSE, 0, FALSE };
	AxisMusicReleaseFacts various = copperfen;
	AxisMusicFolderFacts va = { "VA", "Copperfen Nights", NULL, -1, -1, FALSE, 0, FALSE };
	AxisMusicAssignment a;

	g_assert_true(axis_music_assign(&other, files, 3, &copperfen, AXIS_MUSIC_GRACE_MS, &a));
	g_assert_cmpfloat(a.distance, >, AXIS_MUSIC_ALBUM_DISTANCE_MAX);
	g_assert_cmpfloat_with_epsilon(a.worst, 0.0, 1e-12);
	axis_music_assignment_clear(&a);
	/* Another release's id (5), a year that is neither (1), two discs for
	 * one (1): 7 over 3 + 3 + 5 + 1 + 1 + 6. */
	g_assert_true(axis_music_assign(&released, files, 3, &copperfen, AXIS_MUSIC_GRACE_MS, &a));
	g_assert_cmpfloat_with_epsilon(a.distance, 7.0 / 19.0, 1e-9);
	axis_music_assignment_clear(&a);
	various.various = TRUE;
	various.artist = AXIS_MUSIC_VARIOUS_ARTISTS;
	g_assert_true(axis_music_assign(&va, files, 3, &various, AXIS_MUSIC_GRACE_MS, &a));
	g_assert_cmpfloat_with_epsilon(a.distance, 0.0, 1e-12);
	axis_music_assignment_clear(&a);
	/* Nothing to assign, or more than Axis matches. */
	g_assert_false(axis_music_assign(&va, files, 0, &copperfen, AXIS_MUSIC_GRACE_MS, &a));
	g_assert_false(axis_music_assign(&va, files, AXIS_MUSIC_ASSIGN_MAX_FILES + 1, &copperfen, AXIS_MUSIC_GRACE_MS,
		&a));
	g_assert_null(a.pairs);
}

/* The place of one song that says @title, @number and @length on @copperfen,
 * with @known and @on: "track evidence", or "none". */
static gchar *
placed(
	const gchar *title,
	gint         number,
	gint64       length,
	const gchar *known,
	gint         on
){
	static const gchar *const by[] = { "none", "recording", "title", "earlier", "stays" };
	AxisMusicPlaceSong song = { { length, number, -1, title, "Bo Sample", NULL }, known, on, FALSE };
	AxisMusicPlace place;

	g_assert_true(axis_music_place_songs(&song, 1, &copperfen, &place));
	return place.track < 0 ? g_strdup("none") :
		g_strdup_printf("%d %s", place.track, by[place.by]);
}

#define ASSERT_PLACED(expected, ...) G_STMT_START { \
	g_autofree gchar *got = placed(__VA_ARGS__); \
	g_assert_cmpstr(got, ==, expected); \
} G_STMT_END

/* (R10.)  The evidence that puts a song on a track of a chosen release, one
 * piece at a time. */
static void
test_assign_place_songs(void)
{
	const gchar *second = copperfen_tracks[1].recording_id;

	/* By title and length together; 3 s, or 10 with the number. */
	ASSERT_PLACED("0 title", "Example Light", 9, 244000, NULL, -1);
	ASSERT_PLACED("none", "Example Light", 9, 244001, NULL, -1);
	ASSERT_PLACED("0 title", "Example Light", 1, 251000, NULL, -1);
	ASSERT_PLACED("none", "Example Light", 1, 251001, NULL, -1);
	ASSERT_PLACED("none", "Example Light", 1, -1, NULL, -1);
	/* A length and a number with another title are none, near or not. */
	ASSERT_PLACED("none", "Example Lights", 1, 241000, NULL, -1);
	ASSERT_PLACED("none", "Example Light (Live)", 1, 241000, NULL, -1);
	ASSERT_PLACED("none", "Example Light, Part 2", 1, 241000, NULL, -1);
	ASSERT_PLACED("none", "Other Words", 1, 241000, NULL, -1);
	ASSERT_PLACED("none", NULL, 1, 241000, NULL, -1);
	/* By an earlier match, where the file has no title or the track's, and
	 * neither its number nor its length is against it: not with any other
	 * title, be it another version, another track's, or one that no track has. */
	ASSERT_PLACED("none", "Qwx Jkv", 7, 150000, second, -1);
	ASSERT_PLACED("none", "Qwx Jkv", 2, 198000, second, 1);
	ASSERT_PLACED("none", "Copperfen Night", 2, 198000, second, 1);
	ASSERT_PLACED("1 earlier", NULL, -1, -1, second, 1);
	ASSERT_PLACED("1 earlier", NULL, 2, 198000, second, -1);
	ASSERT_PLACED("none", NULL, 7, 198000, second, 1);
	ASSERT_PLACED("none", NULL, -1, 150000, second, 1);
	ASSERT_PLACED("1 earlier", "Copperfen Nights", -1, -1, second, -1);
	ASSERT_PLACED("1 earlier", "Copperfen Nights (Explicit)", 2, -1, second, -1);
	ASSERT_PLACED("none", "Copperfen Nights", 7, -1, second, 1);
	ASSERT_PLACED("none", "Copperfen Nights", 7, 150000, second, -1);
	ASSERT_PLACED("none", "Copperfen Nights", 2, 150000, second, 1);
	ASSERT_PLACED("none", "Copperfen Nights (Demo)", 2, 198000, second, 1);
	ASSERT_PLACED("none", "Copperfen Nights (With Strings)", 2, 198000, second, 1);
	ASSERT_PLACED("none", "Copperfen Nights feat. Ada Sample (Live)", 2, 198000, second, 1);
	ASSERT_PLACED("0 title", "Example Light", 1, 241000, second, 1);
	ASSERT_PLACED("0 title", "Example Light", 2, 241000, second, -1);
	ASSERT_PLACED("0 title", "Example Light", 7, 241000, second, 1);
	ASSERT_PLACED("0 title", "Example Light", -1, 241000, second, 1);
	ASSERT_PLACED("none", "Example Light", 7, 261000, second, 1);
	/* A name is no title of its tags: an earlier match goes before it, unless it
	 * is another track's or another version; and a song that stays by nothing
	 * else has a name like its track's. */
	{
		static const struct { const gchar *name; gboolean known; gint track; gint against; } rows[] = {
			{ "Qwx Jkv", TRUE, 1, -1 },
			{ "Copperfen Night", TRUE, 1, -1 },
			{ "Copperfen Nights (Demo)", TRUE, -1, 1 },
			{ "Example Light", TRUE, -1, 1 },
			{ "Copperfen Night", FALSE, 1, -1 },
			{ "Qwx Jkv", FALSE, -1, 1 },
		};
		guint k;

		for (k = 0; k < G_N_ELEMENTS(rows); k++) {
			const AxisMusicPlaceSong song = { { 198000, 2, -1, rows[k].name, NULL, NULL }, rows[k].known ? second : NULL, 1,
				TRUE };
			AxisMusicPlace place;

			g_assert_true(axis_music_place_songs(&song, 1, &copperfen, &place));
			if (place.track != rows[k].track || place.against != rows[k].against)
				g_error("row %u: track %d, against %d", k, place.track, place.against);
		}
	}
	/* One that is on a track stays, but not with another song's title. */
	ASSERT_PLACED("2 stays", "Saltmere Road", 3, -1, NULL, 2);
	ASSERT_PLACED("2 stays", NULL, -1, -1, NULL, 2);
	ASSERT_PLACED("none", "Saltmere Roads", 3, 305000, NULL, 2);
	ASSERT_PLACED("none", "Saltmere Road (Live)", 3, 305000, NULL, 2);
	ASSERT_PLACED("none", "Saltmere Road (B)", 3, 305000, NULL, 2);
	ASSERT_PLACED("none", "Saltmere Road feat. Ada Sample (Live)", 3, 305000, NULL, 2);

	/* The recording that a file names goes first, then what its title and
	 * length say, then an earlier match, in either order: the junk title has
	 * track 2 by its own id, and the file of no title by an earlier match. */
	{
		const AxisMusicPlaceSong titled = { { 198000, 2, 1, "Copperfen Nights", "Bo Sample", NULL }, second, 1, FALSE };
		const AxisMusicPlaceSong named = { { 150000, 9, -1, "Qwx Jkv", "Bo Sample", second }, NULL, -1, FALSE };
		const AxisMusicPlaceSong bare = { { 198000, 2, 1, "Copperfen Nights", "Bo Sample", NULL }, NULL, -1, FALSE };
		const AxisMusicPlaceSong earlier = { { 198000, -1, -1, NULL, "Bo Sample", NULL }, second, 1, FALSE };
		const AxisMusicPlaceSong pairs[4][2] = { { named, titled }, { titled, named }, { bare, earlier }, { earlier, bare } };
		const guint first[4] = { 0, 1, 0, 1 };
		guint k;

		for (k = 0; k < 4; k++) {
			const guint on = first[k];
			AxisMusicPlace places[2];

			g_assert_true(axis_music_place_songs(pairs[k], 2, &copperfen, places));
			g_assert_cmpint(places[on].track, ==, 1);
			g_assert_cmpint(places[on].by, ==, k < 2 ? AXIS_MUSIC_PLACED_RECORDING : AXIS_MUSIC_PLACED_TITLE);
			g_assert_cmpint(places[on].rival, ==, -1);
			g_assert_cmpint(places[1 - on].track, ==, -1);
			g_assert_cmpint(places[1 - on].by, ==, AXIS_MUSIC_PLACED_NOT);
			g_assert_cmpint(places[1 - on].rival, ==, (gint)on);
		}
	}
	/* A file's own recording id, but for a stale one, whose title, number and
	 * length are all another track's; and one that has lost its track to
	 * another file of that id is not put on another by its title. */
	{
		const AxisMusicPlaceSong stale = { { 241000, 1, -1, "Example Light", NULL, second }, NULL, -1, FALSE };
		const AxisMusicPlaceSong wrong = { { 241000, 7, -1, "Example Light", NULL, second }, NULL, -1, FALSE };
		const AxisMusicPlaceSong right = { { 198000, 2, -1, "Copperfen Nights", NULL, second }, NULL, -1, FALSE };
		const AxisMusicPlaceSong pair[2] = { right, wrong };
		AxisMusicPlace places[2];

		g_assert_true(axis_music_place_songs(&stale, 1, &copperfen, places));
		g_assert_cmpint(places[0].track, ==, 0);
		g_assert_cmpint(places[0].by, ==, AXIS_MUSIC_PLACED_TITLE);
		g_assert_true(axis_music_place_songs(&wrong, 1, &copperfen, places));
		g_assert_cmpint(places[0].track, ==, 1);
		g_assert_cmpint(places[0].by, ==, AXIS_MUSIC_PLACED_RECORDING);
		g_assert_true(axis_music_place_songs(pair, 2, &copperfen, places));
		g_assert_cmpint(places[0].track, ==, 1);
		g_assert_cmpint(places[1].track, ==, -1);
		g_assert_cmpint(places[1].rival, ==, 0);
	}
	g_assert_true(axis_music_titles_other_version("Example Light", "Example Light (Live at the Hall)"));
	g_assert_true(axis_music_titles_other_version("Example Light, Part 1", "Example Light, Part 2"));
	g_assert_true(axis_music_titles_other_version("Example Light (Acoustic)", "Example Light"));
	g_assert_false(axis_music_titles_other_version("Example Light", "example light"));
	g_assert_false(axis_music_titles_other_version("Example Light", "Saltmere Road (Live)"));
	g_assert_true(axis_music_titles_other_version("Example Light feat. Ann Example (Live)", "Example Light"));
	g_assert_true(axis_music_titles_other_version("Example Light", "Example Light (With Strings)"));
	g_assert_false(axis_music_titles_other_version("Example Light (2011 Remaster)", "Example Light"));
}

/* The tracks that @n songs, all "Interlude", with the numbers @numbers
 * (nullable; 0 for none), are put on of the release of @n_tracks tracks of that
 * title, numbered 1, 5, 9 and 13 ("0,-,2"). */
static gchar *
interludes(
	const gint64 *files,
	const gint   *numbers,
	const gint   *on,
	guint         n,
	const gint64 *lengths,
	guint         n_tracks
){
	AxisMusicReleaseFacts release = copperfen;
	AxisMusicTrackFacts tracks[4];
	AxisMusicPlaceSong songs[4];
	AxisMusicPlace places[4];
	GString *out = g_string_new(NULL);
	guint i;

	memset(tracks, 0, sizeof(tracks));
	memset(songs, 0, sizeof(songs));
	for (i = 0; i < n_tracks; i++) {
		tracks[i].medium = 1;
		tracks[i].position = tracks[i].index = 4 * (gint)i + 1;
		tracks[i].length_ms = lengths[i];
		tracks[i].title = "Interlude";
	}
	for (i = 0; i < n; i++) {
		songs[i].file.length_ms = files[i];
		songs[i].file.number = numbers != NULL && numbers[i] > 0 ? numbers[i] : -1;
		songs[i].file.disc = -1;
		songs[i].file.title = "Interlude";
		songs[i].on = on != NULL ? on[i] : -1;
	}
	release.tracks = tracks;
	release.n_tracks = n_tracks;
	g_assert_true(axis_music_place_songs(songs, n, &release, places));
	for (i = 0; i < n; i++) {
		if (places[i].track < 0)
			g_string_append(out, i > 0 ? ",-" : "-");
		else
			g_string_append_printf(out, "%s%d", i > 0 ? "," : "", places[i].track);
	}
	return g_string_free(out, FALSE);
}

/* (R10.)  Of songs that nothing tells apart none is placed: of several tracks
 * of its title a song is on the one that its number names, and never on one by
 * its length; and of several songs for one track, the one that has its number,
 * or one of two files of one song, has it. */
static void
test_assign_place_ties(void)
{
	static const struct
	{
		const gchar *want;
		gint64       files[4];
		gint         numbers[4];
		guint        n;
		gint64       tracks[4];
		guint        n_tracks;
	} rows[] = {
		{ "-", { 61000 }, { 0 }, 1, { 60000, 62000 }, 2 },
		{ "-,-", { 60100, 64100 }, { 0 }, 2, { 60000, 64000 }, 2 },
		{ "-,-,-", { 61000, 63000, 90100 }, { 0 }, 3, { 60000, 62000, 64000, 90000 }, 4 },
		{ "0,1", { 60100, 60100 }, { 1, 5 }, 2, { 60000, 60000 }, 2 },
		{ "1,-", { 60100, 60000 }, { 5, 7 }, 2, { 60000, 60100 }, 2 },
		{ "-", { 60000 }, { 5 }, 1, { 60000, 90000 }, 2 },
		{ "-,-", { 61000, 63000 }, { 0 }, 2, { 62000 }, 1 },
		{ "0,-", { 61000, 61100 }, { 0 }, 2, { 61000 }, 1 },
		{ "-,0", { 61000, 63000 }, { 0, 1 }, 2, { 62000 }, 1 },
		{ "-,-", { 61000, 61100 }, { 7, 8 }, 2, { 61000 }, 1 },
	};
	/* An earlier match says which only where the file has no number. */
	static const struct { const gchar *want; gint number; } earlier[] = { { "0", 0 }, { "1", 5 }, { "0", 1 }, { "-", 7 } };
	guint i;

	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		g_autofree gchar *got = interludes(rows[i].files, rows[i].numbers, NULL, rows[i].n, rows[i].tracks,
			rows[i].n_tracks);

		if (strcmp(got, rows[i].want) != 0)
			g_error("row %u: %s, not %s", i, got, rows[i].want);
	}
	for (i = 0; i < G_N_ELEMENTS(earlier); i++) {
		static const gint64 file = 61000;
		static const gint64 lengths[2] = { 62800, 61100 };
		static const gint on = 0;
		g_autofree gchar *got = interludes(&file, &earlier[i].number, &on, 1, lengths, 2);

		if (strcmp(got, earlier[i].want) != 0)
			g_error("number %d: %s, not %s", earlier[i].number, got, earlier[i].want);
	}
	/* The first track of each of two discs, one title and one length: the disc
	 * says which, also against the earlier match; and without a disc nothing
	 * does, as the number is that of both. */
	{
		const AxisMusicTrackFacts tracks[2] = {
			{ 1, 3, 3, 220000, "Quiet Engine", NULL, "e7000000-0000-4000-8000-000000000008" },
			{ 2, 3, 15, 220200, "Quiet Engine", NULL, "e7000000-0000-4000-8000-000000000009" },
		};
		static const struct { gint number; gint disc; gint want; } files[] = {
			{ 3, 2, 1 }, { 3, 1, 0 }, { 15, -1, 1 }, { -1, 2, 1 }, { 3, -1, -1 }, { 3, 3, -1 }, { 7, 2, -1 }, { -1, -1, 0 },
		};
		AxisMusicReleaseFacts release = copperfen;

		release.tracks = tracks;
		release.n_tracks = 2;
		for (i = 0; i < G_N_ELEMENTS(files); i++) {
			const AxisMusicPlaceSong song = { { 220200, files[i].number, files[i].disc, "Quiet Engine", NULL, NULL },
				tracks[0].recording_id, -1, FALSE };
			AxisMusicPlace place;

			g_assert_true(axis_music_place_songs(&song, 1, &release, &place));
			if (place.track != files[i].want)
				g_error("disc %d, number %d: track %d", files[i].disc, files[i].number, place.track);
		}
	}
	/* One recording on two tracks: the file that names it is on the one that its
	 * exact title names, then its number; and on none by the length. */
	{
		static const gchar id[] = "e7000000-0000-4000-8000-000000000008";
		AxisMusicTrackFacts tracks[2] = {
			{ 1, 3, 3, 220000, "Quiet Engine", NULL, id }, { 1, 9, 9, 230000, "Quiet Engine", NULL, id },
		};
		AxisMusicPlaceSong song = { { 230000, 9, -1, "Quiet Engine", NULL, id }, NULL, -1, FALSE };
		AxisMusicReleaseFacts release = copperfen;
		AxisMusicPlace place;

		release.tracks = tracks;
		release.n_tracks = 2;
		g_assert_true(axis_music_place_songs(&song, 1, &release, &place));
		g_assert_cmpint(place.track, ==, 1);
		g_assert_cmpint(place.by, ==, AXIS_MUSIC_PLACED_RECORDING);
		/* (Not with a length that is neither's, as one track alone would be.) */
		song.file.length_ms = 300000;
		g_assert_true(axis_music_place_songs(&song, 1, &release, &place));
		g_assert_cmpint(place.track, ==, -1);
		song.file.length_ms = 230000;
		song.file.number = -1;
		g_assert_true(axis_music_place_songs(&song, 1, &release, &place));
		g_assert_cmpint(place.track, ==, -1);
		tracks[0].title = "Quiet Engine (Explicit)";
		g_assert_true(axis_music_place_songs(&song, 1, &release, &place));
		g_assert_cmpint(place.track, ==, 1);
		song.file.title = "Quiet Engine (Album Version)";
		song.file.number = 9;
		g_assert_true(axis_music_place_songs(&song, 1, &release, &place));
		g_assert_cmpint(place.track, ==, -1);
	}
}

/* The track of @release that one song is put on, -1 for none. */
static gint
credited(
	const AxisMusicReleaseFacts *release,
	const gchar                 *title,
	gint                         number,
	gint64                       length,
	const gchar                 *own,
	const gchar                 *known,
	gint                         on
){
	AxisMusicPlaceSong song;
	AxisMusicPlace place;

	memset(&song, 0, sizeof(song));
	song.file.length_ms = length;
	song.file.number = number;
	song.file.disc = -1;
	song.file.title = title;
	song.file.artist = "Bo Sample";
	song.file.recording_id = own;
	song.known = known;
	song.on = on;
	g_assert_true(axis_music_place_songs(&song, 1, release, &place));
	return place.track;
}

/* (R10.)  A release that has a song plain and with a guest: a file goes on the
 * one that has its title, credit and all, or on none, whatever its number and
 * its length say; and where it has neither's, nothing but its own recording id
 * tells the two apart. */
static void
test_assign_place_credits(void)
{
	AxisMusicTrackFacts tracks[2] = {
		{ 1, 3, 3, 220000, "Quiet Engine", "Bo Sample", "e7000000-0000-4000-8000-000000000003" },
		{ 1, 4, 4, 221000, "Quiet Engine (feat. Ann Example)", "Bo Sample", "e7000000-0000-4000-8000-000000000004" },
	};
	static const gchar guest[] = "Quiet Engine (feat. Ann Example)";
	AxisMusicReleaseFacts release = copperfen;
	guint i;

	release.tracks = tracks;
	release.n_tracks = 2;
	g_assert_cmpint(credited(&release, guest, 3, 221000, NULL, NULL, -1), ==, 1);
	g_assert_cmpint(credited(&release, guest, 3, 221000, NULL, tracks[1].recording_id, 1), ==, 1);
	g_assert_cmpint(credited(&release, guest, 3, 220000, NULL, tracks[0].recording_id, 0), ==, 1);
	g_assert_cmpint(credited(&release, "Quiet Engine ft Ann Example", 3, 220000, NULL, NULL, -1), ==, 1);
	/* (A file that may lack the guest: the number says so, or does not.) */
	g_assert_cmpint(credited(&release, "Quiet Engine", 4, 221000, NULL, NULL, -1), ==, -1);
	g_assert_cmpint(credited(&release, "Quiet Engine", 3, 221000, NULL, tracks[1].recording_id, 1), ==, 0);
	g_assert_cmpint(credited(&release, "Quiet Engine", 7, 221000, NULL, NULL, -1), ==, 0);
	/* (Too short for the guest's: on none, and not on the plain one.) */
	g_assert_cmpint(credited(&release, guest, 3, 215000, NULL, NULL, -1), ==, -1);
	g_assert_cmpint(credited(&release, guest, 3, 215000, NULL, tracks[0].recording_id, 0), ==, -1);

	/* Two guests' versions, and a file that names none. */
	tracks[0].title = "Quiet Engine (feat. Cy Placeholder)";
	g_assert_cmpint(credited(&release, "Quiet Engine", 3, 220000, NULL, NULL, -1), ==, -1);
	g_assert_cmpint(credited(&release, "Quiet Engine", 3, 220000, NULL, tracks[0].recording_id, 0), ==, -1);
	g_assert_cmpint(credited(&release, "Quiet Engine", 3, 220000, tracks[0].recording_id, NULL, -1), ==, 0);
	g_assert_cmpint(credited(&release, "Quiet Engine", 3, 220000, tracks[1].recording_id, NULL, -1), ==, 1);

	/* With the plain one alone: a guest is no other song; but the song that
	 * has the whole title goes first, also as the longer way off. */
	tracks[0].title = "Quiet Engine";
	release.n_tracks = 1;
	g_assert_cmpint(credited(&release, guest, 3, 221000, NULL, NULL, -1), ==, 0);
	for (i = 0; i < 2; i++) {
		AxisMusicPlaceSong songs[2];
		AxisMusicPlace places[2];

		memset(songs, 0, sizeof(songs));
		songs[i].file.title = guest;
		songs[i].file.length_ms = 220000;
		songs[i].file.number = 3;
		songs[1 - i].file.title = "Quiet Engine";
		songs[1 - i].file.length_ms = 222000;
		songs[0].on = songs[1].on = -1;
		g_assert_true(axis_music_place_songs(songs, 2, &release, places));
		g_assert_cmpint(places[i].track, ==, -1);
		g_assert_cmpint(places[i].rival, ==, (gint)(1 - i));
		g_assert_cmpint(places[1 - i].track, ==, 0);
	}

	/* (Nor does it get the track that two songs of the whole title share.) */
	{
		AxisMusicPlaceSong songs[3];
		AxisMusicPlace places[3];

		memset(songs, 0, sizeof(songs));
		for (i = 0; i < 3; i++) {
			songs[i].file.title = i < 2 ? "Quiet Engine" : guest;
			songs[i].file.length_ms = 219500 + 1000 * (gint64)i;
			songs[i].on = -1;
		}
		g_assert_true(axis_music_place_songs(songs, 3, &release, places));
		for (i = 0; i < 3; i++)
			g_assert_cmpint(places[i].track, ==, -1);
	}

	/* A credit in no brackets counts as one where the track's artists have
	 * each name of it, and nothing else is in it. */
	tracks[0].artist = "Bo Sample feat. Ann Example & Cy Placeholder";
	g_assert_cmpint(credited(&release, "Quiet Engine feat. Ann Example", 3, 220000, NULL, NULL, -1), ==, 0);
	g_assert_cmpint(credited(&release, "Quiet Engine ft Cy Placeholder & Ann Example", 3, 220000, NULL, NULL, -1), ==, 0);
	{
		static const gchar *const more[] = {
			"Rework", "Bootleg", "Slowed", "en vivo", "Remixes", "Demos", "/ Paper Boats", ": Second Movement", "-Rework-",
			"~Rework~", "/ Cy Placeholder", "Sample", "\xef\xbc\x88Rework\xef\xbc\x89", "(Rework)", "- Rework", NULL
		};

		for (i = 0; more[i] != NULL; i++) {
			g_autofree gchar *title = g_strdup_printf("Quiet Engine feat. Ann Example %s", more[i]);

			if (credited(&release, title, 3, 220000, NULL, NULL, -1) != -1 ||
			    credited(&release, title, 3, 220000, NULL, tracks[0].recording_id, 0) != -1)
				g_error("\"%s\" is on the track", title);
		}
	}
	tracks[0].artist = "Bo Sample";
	g_assert_cmpint(credited(&release, "Quiet Engine feat. Ann Example", 3, 220000, NULL, NULL, -1), ==, -1);
	tracks[0].artist = NULL;
	g_assert_cmpint(credited(&release, "Quiet Engine feat. Ann Example", 3, 220000, NULL, NULL, -1), ==, -1);

	/* A guest is found inside one artist's name, never across two. */
	tracks[0].artist = "Ann Example Trio, Rework Union";
	g_assert_cmpint(credited(&release, "Quiet Engine feat. Ann Example", 3, 220000, NULL, NULL, -1), ==, 0);
	g_assert_cmpint(credited(&release, "Quiet Engine feat. Ann Example & Rework Union", 3, 220000, NULL, NULL, -1), ==, 0);
	g_assert_cmpint(credited(&release, "Quiet Engine feat. Ann Example Rework", 3, 220000, NULL, NULL, -1), ==, -1);
	g_assert_cmpint(credited(&release, "Quiet Engine feat. Trio Rework", 3, 220000, NULL, NULL, -1), ==, -1);
	/* A "/" joins two songs as well as two guests, in brackets and in none, also
	 * where an artist's name has all of its words. */
	tracks[0].artist = "Ann Example Extra Verse";
	g_assert_cmpint(credited(&release, "Quiet Engine feat. Ann Example Extra Verse", 3, 220000, NULL, NULL, -1), ==, 0);
	g_assert_cmpint(credited(&release, "Quiet Engine feat. Ann Example / Extra Verse", 3, 220000, NULL, NULL, -1), ==, -1);
	g_assert_cmpint(credited(&release, "Quiet Engine (feat. Ann Example / Extra Verse)", 3, 220000, NULL, NULL, -1), ==,
		-1);
	g_assert_cmpint(credited(&release, "Quiet Engine (feat. Ann Example Extra Verse)", 3, 220000, NULL, NULL, -1), ==, 0);
}

/* (R10.)  A release that has a song plain and with a note that makes no other
 * recording: the exact title decides, whatever the length says, and a file that
 * has neither's is on none; but a title without the note does not go against the
 * number of the track that has it, nor, without a number, against an earlier
 * match. */
static void
test_assign_place_notes(void)
{
	static const gchar *const notes[] = { "Explicit", "Album Version", "2011 Remaster", "Bonus Track", NULL };
	AxisMusicTrackFacts tracks[2] = {
		{ 1, 3, 3, 220000, "Quiet Engine", "Bo Sample", "e7000000-0000-4000-8000-000000000003" },
		{ 1, 4, 4, 221000, NULL, "Bo Sample", "e7000000-0000-4000-8000-000000000004" },
	};
	AxisMusicReleaseFacts release = copperfen;
	guint i;

	release.tracks = tracks;
	for (i = 0; notes[i] != NULL; i++) {
		g_autofree gchar *noted = g_strdup_printf("Quiet Engine (%s)", notes[i]);
		g_autofree gchar *dashed = g_strdup_printf("quiet engine - %s", notes[i]);

		tracks[0].title = "Quiet Engine";
		tracks[1].title = noted;
		release.n_tracks = 2;
		g_assert_cmpint(credited(&release, noted, 3, 221000, NULL, NULL, -1), ==, 1);
		g_assert_cmpint(credited(&release, dashed, 3, 220000, NULL, tracks[0].recording_id, 0), ==, 1);
		g_assert_cmpint(credited(&release, noted, -1, 220400, NULL, NULL, -1), ==, 1);
		g_assert_cmpint(credited(&release, noted, 3, 215000, NULL, tracks[0].recording_id, 0), ==, -1);
		g_assert_cmpint(credited(&release, "Quiet Engine", 4, 221000, NULL, tracks[1].recording_id, 1), ==, -1);
		g_assert_cmpint(credited(&release, "Quiet Engine", -1, 221000, NULL, tracks[1].recording_id, 1), ==, -1);
		g_assert_cmpint(credited(&release, "Quiet Engine", -1, 221000, NULL, NULL, -1), ==, 0);
		g_assert_cmpint(credited(&release, "Quiet Engine", 3, 221000, NULL, tracks[1].recording_id, 1), ==, 0);
		g_assert_cmpint(credited(&release, "Quiet Engine (Digital Remaster)", 3, 220000, NULL, tracks[0].recording_id, 0),
			==, -1);
		/* (A credit that is not certain to be one makes a second track that it
		 * may be, too.) */
		g_assert_cmpint(credited(&release, "Quiet Engine feat. Ann Example", 3, 220000, NULL, NULL, -1), ==, -1);
		/* A plain title where every track has a note may be either's. */
		tracks[0].title = "Quiet Engine (Live)";
		g_assert_cmpint(credited(&release, "Quiet Engine", 4, 221000, NULL, NULL, -1), ==, -1);
		/* With one track alone, the note is no other song. */
		tracks[0].title = "Quiet Engine";
		release.n_tracks = 1;
		g_assert_cmpint(credited(&release, noted, 3, 221000, NULL, NULL, -1), ==, 0);
		tracks[0].title = noted;
		g_assert_cmpint(credited(&release, "Quiet Engine", 3, 221000, NULL, NULL, -1), ==, 0);
	}
}

/* (R10.)  What goes against the track that a title names: the file's number, its
 * disc, or an earlier match, unless the number is that of the title's track,
 * where that names a track with all of the title and more, whatever harmless note
 * or guest the file's title has; and any of them, where the title is the file's
 * name.  The song is on none, with both tracks. */
static void
test_assign_place_contradicted(void)
{
	static const struct
	{
		const gchar *more;	/* the title of track 4, on disc 2 */
		const gchar *title;
		gint         number;
		gint         disc;
		gint         earlier;	/* the track of its earlier match, or -1 */
		gboolean     untagged;
		gint         want;
		gint         against;
	} rows[] = {
		{ "Quiet Engine (Live)", "Quiet Engine", 4, -1, -1, FALSE, -1, 1 },
		{ "Quiet Engine, Part 2", "Quiet Engine", 4, 2, 0, FALSE, -1, 1 },
		{ "Quiet Engine?", "Quiet Engine", 4, -1, -1, FALSE, -1, 1 },
		{ "Quiet Engine (Live)", "Quiet Engine", -1, 2, -1, FALSE, -1, 1 },
		{ "Quiet Engine (Live)", "Quiet Engine", -1, 1, 1, FALSE, 0, -1 },
		{ "Quiet Engine (Live)", "Quiet Engine", -1, -1, 1, FALSE, -1, 1 },
		{ "Quiet Engine (Live)", "Quiet Engine", -1, -1, 0, FALSE, 0, -1 },
		{ "Quiet Engine (Live)", "Quiet Engine", -1, -1, -1, FALSE, 0, -1 },
		{ "Quiet Engine (Live)", "Quiet Engine", 3, 1, 1, FALSE, 0, -1 },
		{ "Quiet Engine (Live)", "Quiet Engine", 9, -1, 1, FALSE, -1, 1 },
		{ "Quiet Engine (Explicit)", "Quiet Engine", 9, 1, 1, FALSE, -1, 1 },
		{ "Quiet Engine (Live)", "Quiet Engine", 9, -1, 0, FALSE, 0, -1 },
		{ "Quiet Engine (Live)", "Quiet Engine", 9, -1, -1, FALSE, 0, -1 },
		{ "Paper Boats", "Quiet Engine", 9, -1, 1, FALSE, 0, -1 },
		{ "Quiet Engine (Live)", "Quiet Engine (2011 Remaster)", 4, 2, -1, FALSE, -1, 1 },
		{ "Quiet Engine (Live)", "Quiet Engine - Remastered", -1, -1, 1, FALSE, -1, 1 },
		{ "Quiet Engine (Live)", "Quiet Engine (feat. Ann Example)", -1, 2, -1, FALSE, -1, 1 },
		{ "Quiet Engine, Part 2", "Quiet Engine (Explicit)", 4, 2, -1, FALSE, -1, 1 },
		{ "Quiet Engine (Live)", "Quiet Engine (2011 Remaster)", 3, 1, 1, FALSE, 0, -1 },
		{ "Quiet Engine (Live)", "Quiet Engine (Live)", 3, 1, 0, FALSE, 1, -1 },
		{ "Paper Boats", "Quiet Engine", 4, 2, 1, FALSE, 0, -1 },
		{ "Paper Boats", "Quiet Engine", 4, 2, -1, TRUE, -1, 1 },
		{ "Paper Boats", "Quiet Engine", 9, -1, -1, TRUE, -1, -1 },
		{ "Paper Boats", "Quiet Engine", 3, -1, -1, TRUE, 0, -1 },
		{ "Paper Boats", "Quiet Engine", -1, -1, 1, FALSE, 0, -1 },
		{ "Paper Boats", "Quiet Engine", -1, -1, 1, TRUE, -1, 1 },
		{ "Paper Boats", "Quiet Engine", -1, -1, -1, TRUE, 0, -1 },
	};
	AxisMusicTrackFacts tracks[2] = {
		{ 1, 3, 3, 220000, "Quiet Engine", "Bo Sample", "e7000000-0000-4000-8000-000000000003" },
		{ 2, 4, 8, 221000, NULL, "Bo Sample", "e7000000-0000-4000-8000-000000000004" },
	};
	AxisMusicReleaseFacts release = copperfen;
	AxisMusicPlace place;
	guint i;

	release.tracks = tracks;
	release.n_tracks = 2;
	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		const AxisMusicPlaceSong song = { { 220500, rows[i].number, rows[i].disc, rows[i].title, "Bo Sample", NULL },
			rows[i].earlier >= 0 ? tracks[rows[i].earlier].recording_id : NULL, rows[i].earlier, rows[i].untagged };

		tracks[1].title = rows[i].more;
		g_assert_true(axis_music_place_songs(&song, 1, &release, &place));
		if (place.track != rows[i].want || place.against != rows[i].against || place.titled != (rows[i].against >= 0 ? 0 : -1))
			g_error("row %u: track %d, title of %d, against %d", i, place.track, place.titled, place.against);
	}

	/* The number is that of both, on two discs: the earlier match says which. */
	tracks[1].title = "Quiet Engine (Mono)";
	tracks[1].position = 3;
	g_assert_cmpint(credited(&release, "Quiet Engine", 3, 220500, NULL, tracks[1].recording_id, 1), ==, -1);
	g_assert_cmpint(credited(&release, "Quiet Engine", 3, 220500, NULL, tracks[0].recording_id, 0), ==, 0);
	g_assert_cmpint(credited(&release, "Quiet Engine", 3, 220500, NULL, NULL, -1), ==, 0);
	tracks[1].position = 4;
	/* One harmless note, or guest, instead of the other track's note, also where
	 * the title's track has it too; but strings are no such note. */
	tracks[1].title = "Quiet Engine (Live)";
	{
		static const gchar *const notes[] = { " (2011 Remaster)", " - Album Version", " (feat. Ann Example)",
			" feat. Ann Example", NULL };

		for (i = 0; notes[i] != NULL; i++) {
			g_autofree gchar *noted = g_strconcat("Quiet Engine", notes[i], NULL);

			tracks[0].title = noted;
			if (credited(&release, noted, 4, 220500, NULL, NULL, -1) != -1 || credited(&release, noted, 9, 220500, NULL,
			    tracks[1].recording_id, 1) != -1 || credited(&release, noted, 3, 220500, NULL, NULL, -1) != 0)
				g_error("\"%s\"", noted);
		}
	}
	/* The title's track is written otherwise than the file's title. */
	tracks[0].title = "Quiet Engine?";
	g_assert_cmpint(credited(&release, "Quiet Engine (2011 Remaster)", 9, 220500, NULL, tracks[1].recording_id, 1), ==, -1);
	g_assert_cmpint(credited(&release, "Quiet Engine (2011 Remaster)", 3, 220500, NULL, NULL, -1), ==, 0);
	tracks[0].title = "Quiet Engine";
	g_assert_cmpint(credited(&release, "Qu*et Engine", 4, 220500, NULL, NULL, -1), ==, -1);
	tracks[0].title = "Quiet Engine (With Strings)";
	g_assert_cmpint(credited(&release, "Quiet Engine (With Strings)", 4, 220500, NULL, NULL, -1), ==, 0);
	/* The note may be before the words that both have. */
	tracks[0].title = "Quiet Engine (Live)";
	tracks[1].title = "Quiet Engine (feat. Ann Example) [Live]";
	g_assert_cmpint(credited(&release, "Quiet Engine (Live)", 4, 220500, NULL, NULL, -1), ==, -1);
	g_assert_cmpint(credited(&release, "Quiet Engine (Live)", 3, 220500, NULL, NULL, -1), ==, 0);
	/* Both have a note that tells versions apart, or a sign, and the other track
	 * has a further or another one: the file has all of the title of the one and
	 * the number of the other. */
	{
		static const struct { const gchar *title; const gchar *more; } pairs[] = {
			{ "Quiet Engine (Radio Edit) (2011 Remaster)", "Quiet Engine (Radio Edit) (Explicit)" },
			{ "Quiet Engine?", "Quiet Engine (Explicit)" },
		};

		tracks[1].position = 13;
		for (i = 0; i < G_N_ELEMENTS(pairs); i++) {
			const AxisMusicPlaceSong song = { { 220500, 13, -1, pairs[i].title, "Bo Sample", NULL }, NULL, -1, FALSE };

			tracks[0].title = pairs[i].title;
			tracks[1].title = pairs[i].more;
			g_assert_true(axis_music_place_songs(&song, 1, &release, &place));
			if (place.track != -1 || place.titled != 0 || place.against != 1) {
				g_test_message("\"%s\": track %d, title of %d, against %d", pairs[i].title, place.track, place.titled,
					place.against);
				g_test_fail();
			}
			g_assert_cmpint(credited(&release, pairs[i].title, 3, 220500, NULL, NULL, -1), ==, 0);
		}
		tracks[1].position = 4;
	}
	/* One recording on both: the same. */
	tracks[0].title = "Quiet Engine";
	tracks[1].title = "Quiet Engine (Explicit)";
	tracks[1].recording_id = tracks[0].recording_id;
	g_assert_cmpint(credited(&release, "Quiet Engine", 4, 220500, tracks[0].recording_id, NULL, -1), ==, -1);
	g_assert_cmpint(credited(&release, "Quiet Engine", 3, 220500, tracks[0].recording_id, NULL, -1), ==, 0);
}

/* (R10.)  Two titles that a sign tells apart are two between two tracks, and one
 * where only one track may be the song. */
static void
test_assign_place_signs(void)
{
	static const struct { const gchar *a; const gchar *b; const gchar *title; gint number; gint want; gint alone; } rows[] = {
		{ "Study in C", "Study in C#", "Study in C#", 3, 1, 0 },
		{ "Study in C", "Study in C sharp", "Study in C#", 4, 1, 0 },
		{ "Study in C", "Study in C\xe2\x99\xaf", "study in c sharp", -1, 1, -1 },
		{ "Study in B", "Study in B\xe2\x99\xad", "Study in B flat", -1, 1, -1 },
		{ "Study in C", "Study in C#", "Study in C", -1, 0, 0 },
		{ "Study in C", "Study in C#", "Study in C", 4, -1, -1 },
		{ "Example Light", "Example Light?", "Example Light?", 3, 1, 0 },
		{ "Example Light", "Example Light!", "Example Light?", 3, -1, 0 },
		{ "Example Light?", "Paper Boats", "Example Light", 3, 0, 0 },
		{ "Example Light", "Example Light+", "Example Light +", 3, 1, 0 },
		{ "Example \xe2\x80\x93 Light's", "Paper Boats", "example - light\xe2\x80\x99s", 3, 0, 0 },
	};
	AxisMusicTrackFacts tracks[2] = {
		{ 1, 3, 3, 220000, NULL, "Bo Sample", NULL }, { 1, 4, 4, 221000, NULL, "Bo Sample", NULL },
	};
	AxisMusicReleaseFacts release = copperfen;
	guint i;

	release.tracks = tracks;
	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		gint got;
		gint alone;

		tracks[0].title = rows[i].a;
		tracks[1].title = rows[i].b;
		release.n_tracks = 2;
		got = credited(&release, rows[i].title, rows[i].number, 220500, NULL, NULL, -1);
		release.n_tracks = 1;
		alone = credited(&release, rows[i].title, rows[i].number, 220500, NULL, NULL, -1);
		if (got != rows[i].want || (alone != rows[i].alone && rows[i].want >= 0))
			g_error("row %u: track %d, and %d alone", i, got, alone);
	}
}

/* (R10.)  A credit is read with eight guests at most, so that 200 songs of 40
 * guests each take no longer than others. */
static void
test_assign_place_many_guests(void)
{
	g_autoptr(GString) by = g_string_new("Bo Sample");
	g_autoptr(GString) title = g_string_new("Quiet Engine feat. ");
	g_autofree gchar *bracket = NULL;
	g_autofree AxisMusicTrackFacts *tracks = g_new0(AxisMusicTrackFacts, 200);
	g_autofree AxisMusicPlaceSong *songs = g_new0(AxisMusicPlaceSong, 200);
	g_autofree AxisMusicPlace *places = g_new0(AxisMusicPlace, 200);
	AxisMusicReleaseFacts release = copperfen;
	gint64 began;
	guint i;

	for (i = 0; i < 40; i++) {
		/* (No number, by which a part in brackets is no credit.) */
		g_string_append_printf(by, ", Guest %c%c", 'a' + (gchar)(i % 20), 'k' + (gchar)(i / 20));
		g_string_append_printf(title, "%sGuest %c%c", i > 0 ? ", " : "", 'a' + (gchar)(i % 20), 'k' + (gchar)(i / 20));
		if (i == 7 || i == 8) {
			AxisMusicTrackFacts one = { 1, 3, 3, 220000, "Quiet Engine", by->str, NULL };
			g_autofree gchar *held = g_strdup_printf("Quiet Engine (%s)", title->str + strlen("Quiet Engine "));

			release.tracks = &one;
			release.n_tracks = 1;
			g_assert_cmpint(credited(&release, title->str, 3, 220000, NULL, NULL, -1), ==, i == 7 ? 0 : -1);
			g_assert_cmpint(credited(&release, held, 3, 220000, NULL, NULL, -1), ==, i == 7 ? 0 : -1);
		}
	}
	bracket = g_strdup_printf("Quiet Engine (%s)", title->str + strlen("Quiet Engine "));
	for (i = 0; i < 200; i++) {
		tracks[i].medium = 1;
		tracks[i].position = tracks[i].index = (gint)i + 1;
		tracks[i].length_ms = songs[i].file.length_ms = 200000;
		tracks[i].title = "Quiet Engine";
		tracks[i].artist = by->str;
		songs[i].file.number = songs[i].file.disc = songs[i].on = -1;
		songs[i].file.title = i % 2 == 0 ? title->str : bracket;
	}
	release.tracks = tracks;
	release.n_tracks = 200;
	began = g_get_monotonic_time();
	g_assert_true(axis_music_place_songs(songs, 200, &release, places));
	g_assert_cmpint(g_get_monotonic_time() - began, <, 5 * G_USEC_PER_SEC);
	for (i = 0; i < 200; i++)
		g_assert_cmpint(places[i].track, ==, -1);
}

/* ── Every song on its own track or on none, of made-up releases ── */

#define MADE_SEED     2490612u
#define MADE_RELEASES 800
#define MADE_TRACKS   30

typedef struct
{
	gchar  title[96];
	gchar  id[40];
	gchar  known[40];
	guint  source;		/* the track that it was made from */
	gboolean added;		/* its title got a note that its track lacks */
	gboolean swapped;	/* its title has a harmless note, or a guest, instead of its track's */
	gboolean clean;		/* it says all that its track is */
} MadeFile;

/* @title in lower case with one space for each run of anything but letters,
 * digits, "?" and "#": the test's own way to say that two titles are the same. */
static gchar *
made_plain(const gchar *title)
{
	GString *out = g_string_new(NULL);
	const gchar *p;

	for (p = title; *p != '\0'; p++) {
		if (g_ascii_isalnum(*p) || *p == '?' || *p == '#')
			g_string_append_c(out, g_ascii_tolower(*p));
		else if (out->len > 0 && out->str[out->len - 1] != ' ')
			g_string_append_c(out, ' ');
	}
	while (out->len > 0 && out->str[out->len - 1] == ' ')
		g_string_truncate(out, out->len - 1);
	return g_string_free(out, FALSE);
}

static gboolean
made_same(
	const gchar *a,
	const gchar *b
){
	g_autofree gchar *x = made_plain(a);
	g_autofree gchar *y = made_plain(b);

	return strcmp(x, y) == 0;
}

/* What the disc and the number of @song say of @track: 1 it, 0 nothing, -1
 * another. */
static gint
made_named(
	const AxisMusicFileFacts  *file,
	const AxisMusicTrackFacts *track
){
	if (file->number > 0) {
		if (file->disc > 0)
			return file->number == track->position && file->disc == track->medium ? 1 : -1;
		return file->number == track->position || file->number == track->index ? 1 : -1;
	}
	return file->disc > 0 ? (file->disc == track->medium ? 1 : -1) : 0;
}

/* Whether an earlier match has @song as track @j. */
static gboolean
made_earlier(
	const AxisMusicPlaceSong    *song,
	const AxisMusicReleaseFacts *release,
	guint                        j
){
	return song->on == (gint)j || g_strcmp0(song->known, release->tracks[j].recording_id) == 0;
}

/* Whether track @at is right for @song, which was made from track @source: that
 * one; or the one that the file's own tags name:
 *  - the one whose recording the file names, and no other track has, unless its
 *    title, its number and its length are all another's (*@why 1);
 *  - of all tracks, or of those of the recording that it names, with a length
 *    that fits: the only one of its exact title; or of several of that title the
 *    only one of its disc and number, or, when it has no number, the only one
 *    that an earlier match has and its disc is not against (*@why 2).  But not
 *    when what else the file has names its own track, and not this one: its
 *    number, or its earlier match, unless the number is this one's and not its own
 *    track's.  Only a title with a note @added to all that its track's has names
 *    the track of all of it, whatever the number.  And a file's name is a
 *    title that is never against the number (AxisMusicPlaceSong.untagged);
 *  - without a title, the one of its number among those of its recording, or the
 *    one of its earlier match, which its disc and number are not against (without
 *    a disc a number may be that of a track on each). */
static gboolean
made_right(
	const AxisMusicPlaceSong    *song,
	guint                        source,
	gboolean                     added,
	const AxisMusicReleaseFacts *release,
	guint                        at,
	guint                       *why
){
	const AxisMusicTrackFacts *track = &release->tracks[at];
	const gchar *title = song->file.title;
	const gboolean exact = title == NULL || made_same(title, track->title);
	const gint here = made_named(&song->file, track);
	const gint own = made_named(&song->file, &release->tracks[source]);
	guint of_id = 0;
	gboolean by_id;
	guint alike = 0;
	guint named = 0;
	guint earlier = 0;
	gboolean stale = FALSE;
	guint j;

	*why = 0;
	if (at == source)
		return TRUE;
	for (j = 0; j < release->n_tracks; j++) {
		const AxisMusicTrackFacts *t = &release->tracks[j];

		of_id += g_strcmp0(song->file.recording_id, t->recording_id) == 0 ? 1 : 0;
		stale = stale || (!exact && made_same(title, t->title) && song->file.number > 0 && made_named(&song->file, t) > 0 &&
			ABS(song->file.length_ms - t->length_ms) <= AXIS_MUSIC_GRACE_MS);
	}
	by_id = g_strcmp0(song->file.recording_id, track->recording_id) == 0 && !stale;
	if (by_id && of_id == 1) {
		*why = 1;
		return TRUE;
	}
	for (j = 0; j < release->n_tracks; j++) {
		const AxisMusicTrackFacts *t = &release->tracks[j];
		const gint said = made_named(&song->file, t);

		if ((by_id && g_strcmp0(song->file.recording_id, t->recording_id) != 0) || (title != NULL && !made_same(title, t->title)))
			continue;
		alike++;
		named += said > 0 ? 1 : 0;
		earlier += said >= 0 && made_earlier(song, release, j) ? 1 : 0;
	}
	if (!exact || ABS(song->file.length_ms - track->length_ms) > AXIS_MUSIC_GRACE_LONG_MS || (song->untagged && here < 0))
		return FALSE;
	if (title != NULL && !added && ((here <= 0 && own > 0) || (made_earlier(song, release, source) &&
	    !made_earlier(song, release, at) && !(here > 0 && own < 0))))
		return FALSE;
	if ((title != NULL && alike == 1) || (named == 1 && here > 0))
		return TRUE;
	*why = 2;
	return (song->file.number <= 0 || title == NULL) && earlier == 1 && here >= 0 && made_earlier(song, release, at);
}

/*
 * (R10.)  Releases of 2 to 30 tracks over 1 to 3 discs, their titles a few songs
 * in many versions, and files made from their tracks with a title that lost or
 * got a note, or has another instead, or that is only the file's name, right or another song's, or none at
 * all; a disc, a number and a length that are right, wrong or missing, a recording
 * id, which two tracks may have, and an earlier match that are right or not.  Of
 * some releases the files have the numbers of another edition.  Whatever the files
 * say, each is on the track that it was made from, or on the one that its own
 * tags name (made_right()), or on none; and no track has two.  And a file that
 * says all that its track is, with no recording id of another, is on that track
 * when no other file is there to have it.
 */
static void
test_assign_place_made_up(void)
{
	static const gchar *const bases[] = { "Quiet Engine", "Paper Boats", "Harbour", "Harbour Clerk" };
	/* (The first is plain; those from OTHER on make another recording.) */
	static const gchar *const versions[] = {
		"", " (feat. Ann Example)", " feat. Ann Example", " (Explicit)", " (2011 Remaster)", " (Album Version)",
		"?", "#", " (Live)", " (Demo)", " - Reprise", " Part 2"
	};
	enum { SIGN = 6, OTHER = 8 };
	const gchar *asked = g_getenv("AXIS_TEST_MADE_SEED");	/* (another seed, by hand) */
	const guint32 seed = asked != NULL ? (guint32)g_ascii_strtoull(asked, NULL, 10) : MADE_SEED;
	g_autoptr(GRand) rand = g_rand_new_with_seed(seed);
	g_autoptr(GString) first = g_string_new(NULL);
	guint files = 0;
	guint on = 0;
	guint wrong = 0;
	guint by_id = 0;
	guint by_earlier = 0;
	guint by_words = 0;
	guint clean = 0;
	guint r;
	const gint64 began = g_get_monotonic_time();

#define ONE_OF(n) ((guint)g_rand_int_range(rand, 0, (gint32)(n)))
	for (r = 0; r < MADE_RELEASES; r++) {
		AxisMusicTrackFacts tracks[MADE_TRACKS];
		gchar titles[MADE_TRACKS][96];
		gchar ids[MADE_TRACKS][40];
		guint base_of[MADE_TRACKS];
		guint version_of[MADE_TRACKS];
		AxisMusicPlaceSong songs[MADE_TRACKS + 8];
		MadeFile made[MADE_TRACKS + 8];
		AxisMusicPlace places[MADE_TRACKS + 8];
		gint64 lengths[G_N_ELEMENTS(bases)];
		AxisMusicReleaseFacts release = copperfen;
		const guint n_tracks = 2 + ONE_OF(MADE_TRACKS - 1);
		const guint n_bases = 1 + ONE_OF(G_N_ELEMENTS(bases));
		const guint discs = 1 + ONE_OF(3);
		/* (How far the numbers are off that another edition has.) */
		const guint edition = ONE_OF(3) == 0 ? 1 + ONE_OF(n_tracks + 3) : 0;
		guint n_songs = 0;
		guint i;
		guint j;

		memset(tracks, 0, sizeof(tracks));
		for (i = 0; i < G_N_ELEMENTS(bases); i++)
			lengths[i] = 60000 + (gint64)ONE_OF(200000);
		for (j = 0; j < n_tracks; j++) {
			const guint per = (n_tracks + discs - 1) / discs;

			base_of[j] = ONE_OF(n_bases);
			version_of[j] = ONE_OF(3) == 0 ? 0 : ONE_OF(G_N_ELEMENTS(versions));
			g_snprintf(titles[j], sizeof(titles[j]), "%s%s", bases[base_of[j]], versions[version_of[j]]);
			/* (Now and then one recording is on two tracks, mostly of one
			 * title.) */
			g_snprintf(ids[j], sizeof(ids[j]), "e8000000-0000-4000-8000-%012u", j);
			if (j > 0 && ONE_OF(strcmp(titles[j], titles[j - 1]) == 0 ? 4 : 16) == 0)
				g_strlcpy(ids[j], ids[j - 1], sizeof(ids[j]));
			tracks[j].medium = 1 + (gint)(j / per);
			tracks[j].position = 1 + (gint)(j % per);
			tracks[j].index = 1 + (gint)j;
			tracks[j].length_ms = lengths[base_of[j]] + (ONE_OF(4) > 0 ? (gint64)ONE_OF(1000) : 15000 +
				(gint64)ONE_OF(60000));
			tracks[j].title = titles[j];
			tracks[j].artist = ONE_OF(2) == 0 ? "Bo Sample" : "Bo Sample, Ann Example";
			tracks[j].recording_id = ids[j];
		}
		release.tracks = tracks;
		release.n_tracks = n_tracks;

		for (i = 0; i < n_tracks + 8; i++) {
			const guint from = i < n_tracks ? i : ONE_OF(n_tracks);
			AxisMusicPlaceSong *song = &songs[n_songs];
			MadeFile *file = &made[n_songs];
			guint pick;

			if (ONE_OF(5) == 0)
				continue;
			memset(song, 0, sizeof(*song));
			memset(file, 0, sizeof(*file));
			file->source = from;
			g_strlcpy(file->title, titles[from], sizeof(file->title));
			file->clean = TRUE;
			pick = ONE_OF(8);
			if (pick == 0 && version_of[from] != 0) {
				/* A note or a credit is dropped. */
				g_strlcpy(file->title, bases[base_of[from]], sizeof(file->title));
				file->clean = FALSE;
			} else if (pick == 1) {
				/* One is added: of another recording only to a plain title. */
				g_strlcat(file->title, versions[1 + ONE_OF(version_of[from] == 0 ? G_N_ELEMENTS(versions) - 1 : OTHER - 1)],
					sizeof(file->title));
				file->added = TRUE;
				file->clean = FALSE;
			} else if (pick == 2 && version_of[from] != 0) {
				/* A harmless one, or a guest, is there instead. */
				const guint other = 1 + ONE_OF(SIGN - 1);

				g_snprintf(file->title, sizeof(file->title), "%s%s", bases[base_of[from]], versions[other]);
				file->clean = other == version_of[from];
				file->swapped = TRUE;
			}
			song->file.title = file->title;
			pick = ONE_OF(12);
			if (pick < 3) {
				/* No title in its tags: its name, that of another song, or
				 * nothing. */
				song->untagged = TRUE;
				file->clean = file->clean && pick == 0;
				if (pick == 1) {
					g_strlcpy(file->title, titles[ONE_OF(n_tracks)], sizeof(file->title));
					file->added = FALSE;
				} else if (pick == 2) {
					song->file.title = NULL;
				}
			}
			song->file.artist = "Bo Sample";
			song->file.number = tracks[from].position;
			song->file.disc = tracks[from].medium;
			pick = ONE_OF(8);
			if (pick == 0) {
				song->file.disc = -1;
				song->file.number = tracks[from].index;
			} else if (pick == 1) {
				song->file.disc = -1;
			} else if (pick == 2) {
				song->file.number = -1;
			} else if (pick == 3) {
				song->file.number = song->file.disc = -1;
			} else if (pick == 4) {
				song->file.number = 1 + (gint)ONE_OF(MADE_TRACKS);
			} else if (pick == 5) {
				song->file.disc = 1 + (gint)ONE_OF(3);
			}
			file->clean = file->clean && pick > 5;
			if (edition > 0 && song->file.number > 0) {
				const guint as = (from + edition) % (n_tracks + 4);

				song->file.number = as < n_tracks ? tracks[as].position : (gint)as + 1;
				if (song->file.disc > 0)
					song->file.disc = as < n_tracks ? tracks[as].medium : 1;
				file->clean = FALSE;
			}
			pick = ONE_OF(8);
			song->file.length_ms = tracks[from].length_ms + (pick == 0 ? 11000 + (gint64)ONE_OF(50000) : pick == 1 ?
				(gint64)ONE_OF(10000) : (gint64)ONE_OF(2000) - 1000);
			file->clean = file->clean && pick > 1;
			pick = ONE_OF(8);
			if (pick == 0)
				g_strlcpy(file->id, ids[from], sizeof(file->id));
			else if (pick == 1)
				g_strlcpy(file->id, "e8000000-0000-4000-8000-999999999999", sizeof(file->id));
			else if (pick == 2)
				g_strlcpy(file->id, ids[ONE_OF(n_tracks)], sizeof(file->id));
			song->file.recording_id = file->id[0] != '\0' ? file->id : NULL;
			file->clean = file->clean && pick != 2;
			song->on = -1;
			pick = ONE_OF(edition > 0 ? 2 : 4);
			if (pick < 2) {
				const guint was = pick == 0 ? from : ONE_OF(n_tracks);

				g_strlcpy(file->known, ids[was], sizeof(file->known));
				song->known = file->known;
				song->on = ONE_OF(2) == 0 ? (gint)was : -1;
			}
			n_songs++;
		}
		if (n_songs == 0)
			continue;
		g_assert_true(axis_music_place_songs(songs, n_songs, &release, places));
		files += n_songs;
		for (i = 0; i < n_songs; i++) {
			const gint at = places[i].track;
			guint why = 0;

			if (made[i].clean) {
				AxisMusicPlace alone;

				clean++;
				g_assert_true(axis_music_place_songs(&songs[i], 1, &release, &alone));
				if (alone.track != (gint)made[i].source && wrong == 0)
					g_error("seed %u, release %u: \"%s\", which says all that track %u is, is on track %d", seed, r,
						made[i].title, made[i].source, alone.track);
			}
			if (at < 0)
				continue;
			on++;
			for (j = 0; j < i; j++) {
				if (places[j].track == at)
					g_error("seed %u, release %u: songs %u and %u are both on track %d", seed, r, j, i, at);
			}
			if (made_right(&songs[i], made[i].source, made[i].added, &release, (guint)at, &why)) {
				by_id += why == 1 ? 1 : 0;
				by_earlier += why == 2 ? 1 : 0;
				continue;
			}
			/* A file whose title has a harmless note, or a guest, instead of what
			 * its track's has ("Paper Boats (Album Version)" of "Paper Boats
			 * (Demo)") says that it is the plain song.  Where one track alone is
			 * that, notes and guests left out, and neither the file's number nor
			 * its earlier match counts for its own track, its tags are false and
			 * nothing can tell: that track is right, by what the file says.
			 * (Decided in the sixth review of pull request 249: the other way,
			 * "(2011 Remaster)" would be on none wherever a release has the song
			 * plain and live.)  Counted by itself. */
			/* (A sign tells titles apart only in the exact comparison: with one loosely alike track it is as a harmless note.) */
			if (made[i].swapped && !songs[i].untagged && base_of[at] == base_of[made[i].source] && version_of[at] < OTHER) {
				const gint here = made_named(&songs[i].file, &tracks[at]);
				const gint own = made_named(&songs[i].file, &tracks[made[i].source]);
				guint plain = 0;

				for (j = 0; j < n_tracks; j++)
					plain += base_of[j] == base_of[at] && version_of[j] < OTHER ? 1 : 0;
				if (plain == 1 && !(own > 0 && here <= 0) && (!made_earlier(&songs[i], &release, made[i].source) ||
				    made_earlier(&songs[i], &release, (guint)at) || (here > 0 && own < 0))) {
					by_words++;
					continue;
				}
			}
			wrong++;
			if (first->len > 0)
				continue;
			g_string_printf(first, "release %u: the file \"%s\"%s (disc %d, number %d, %" G_GINT64_FORMAT " ms, recording %s,"
				" earlier match %s, on %d), made from track %u, is on track %d by %d, of\n", r, songs[i].file.title !=
				NULL ? made[i].title : "-", songs[i].untagged ? " (its name)" : "", songs[i].file.disc, songs[i].file.number, songs[i].file.length_ms, songs[i].file.recording_id != NULL ?
				songs[i].file.recording_id : "-", songs[i].known != NULL ? songs[i].known : "-", songs[i].on, made[i].source,
				at, (gint)places[i].by);
			for (j = 0; j < n_tracks; j++)
				g_string_append_printf(first, "  %u: disc %d, number %d, %" G_GINT64_FORMAT " ms, \"%s\", %s\n", j,
					tracks[j].medium, tracks[j].position, tracks[j].length_ms, titles[j], ids[j]);
		}
	}
#undef ONE_OF
	g_test_message("seed %u: %u files of %u releases, %u on a track, %u wrong; %u by the file's recording id alone, %u where "
		"only an earlier match says which, %u of another version whose title says the plain one; %u say all that their track is; %" G_GINT64_FORMAT " ms", seed, files,
		MADE_RELEASES, on, wrong, by_id, by_earlier, by_words, clean, (g_get_monotonic_time() - began) / 1000);
	if (wrong > 0)
		g_error("seed %u: %u of %u files are on a wrong track; the first, %s", seed, wrong, files, first->str);
}

/* (R10.)  Two files are copies of one song by a recording id that both name,
 * or, where neither names one, by title, artist and a length within a second:
 * by nothing less, since one may be deleted for the other. */
static void
test_assign_copies(void)
{
	static const gchar one[] = "e7000000-0000-4000-8000-000000000001";
	static const gchar two[] = "e7000000-0000-4000-8000-000000000002";
	static const struct { gint64 length; const gchar *title; const gchar *artist; const gchar *id; gboolean copy; } rows[] = {
		{ 187000, "Low Fen Light", "Bo Sample", NULL, TRUE },
		{ 188000, "low fen light", "bo sample", NULL, TRUE },
		{ 187000, "Low Fen Light (Explicit)", "Bo Sample", NULL, FALSE },
		{ 187000, "Low Fen Light?", "Bo Sample", NULL, FALSE },
		{ 187000, "Low Fen Light (2011 Remaster)", "Bo Sample", NULL, FALSE },
		{ 186000, "Low Fen Light", "Bo Sample", NULL, TRUE },
		{ 188001, "Low Fen Light", "Bo Sample", NULL, FALSE },
		{ -1, "Low Fen Light", "Bo Sample", NULL, FALSE },
		{ 187000, "Low Fen Light (Live)", "Bo Sample", NULL, FALSE },
		{ 187000, "Low Fen Light (feat. Ann Example)", "Bo Sample", NULL, FALSE },
		{ 187000, "Low Fen Lights", "Bo Sample", NULL, FALSE },
		{ 187000, "Low Fen Light", "Ann Example", NULL, FALSE },
		{ 187000, "Low Fen Light", NULL, NULL, FALSE },
		{ 187000, NULL, "Bo Sample", NULL, FALSE },
		{ 187000, "Low Fen Light", "Bo Sample", one, FALSE },
	};
	const AxisMusicFileFacts song = { 187000, 7, -1, "Low Fen Light", "Bo Sample", NULL };
	const AxisMusicFileFacts named = { 187000, 7, -1, "Low Fen Light", "Bo Sample", one };
	const AxisMusicFileFacts same = { 90000, 3, -1, "Qwx Jkv", NULL, one };
	const AxisMusicFileFacts other = { 187000, 7, -1, "Low Fen Light", "Bo Sample", two };
	const AxisMusicFileFacts unknown = { 187000, 7, -1, "[untitled]", "Bo Sample", NULL };
	guint i;

	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		const AxisMusicFileFacts file = { rows[i].length, 7, -1, rows[i].title, rows[i].artist, rows[i].id };

		if (axis_music_files_one_song(&song, &file) != rows[i].copy || axis_music_files_one_song(&file, &song) !=
		    rows[i].copy)
			g_error("row %u", i);
	}
	g_assert_true(axis_music_files_one_song(&named, &same));
	g_assert_false(axis_music_files_one_song(&named, &other));
	g_assert_false(axis_music_files_one_song(&unknown, &unknown));

	/* The nearest lengths first, each song of one file. */
	{
		const AxisMusicFileFacts songs[2] = { { 60000, 1, -1, "Interlude", "Bo Sample", NULL },
			{ 60900, 5, -1, "Interlude", "Bo Sample", NULL } };
		const AxisMusicFileFacts files[3] = { { 60500, 1, -1, "Interlude", "Bo Sample", NULL },
			{ 60950, 5, -1, "Interlude", "Bo Sample", NULL }, { 60600, 9, -1, "Interlude", "Bo Sample", NULL } };
		gint song_of[3];

		axis_music_pair_copies(songs, 2, files, 3, song_of);
		g_assert_cmpint(song_of[0], ==, 0);
		g_assert_cmpint(song_of[1], ==, 1);
		g_assert_cmpint(song_of[2], ==, -1);
	}

	/* 300 songs, all but as long as each other: each title is read once, so
	 * that this takes milliseconds.  (Every title compared with every other
	 * again for each song found is 27 million comparisons.) */
	{
		g_autoptr(GPtrArray) titles = g_ptr_array_new_with_free_func(g_free);
		g_autofree AxisMusicFileFacts *many = g_new0(AxisMusicFileFacts, 300);
		g_autofree gint *song_of = g_new(gint, 300);
		gint64 began;

		for (i = 0; i < 300; i++) {
			g_ptr_array_add(titles, g_strdup_printf("Example Light %u (feat. Ann Example)", i));
			many[i].length_ms = 180000 + i;
			many[i].title = g_ptr_array_index(titles, i);
			many[i].artist = "Bo Sample";
		}
		began = g_get_monotonic_time();
		axis_music_pair_copies(many, 300, many, 300, song_of);
		g_assert_cmpint(g_get_monotonic_time() - began, <, 5 * G_USEC_PER_SEC);
		for (i = 0; i < 300; i++)
			g_assert_cmpint(song_of[i], ==, (gint)i);
	}

	/* 1,001 songs that nothing tells apart: 100,000 pairs are weighed, which is
	 * the first 100 files; any other is no copy, and so is never offered for
	 * deletion. */
	{
		g_autofree AxisMusicFileFacts *many = g_new0(AxisMusicFileFacts, 1001);
		g_autofree gint *song_of = g_new(gint, 200);

		for (i = 0; i < 1001; i++)
			many[i] = song;
		axis_music_pair_copies(many, 1001, many, 200, song_of);
		for (i = 0; i < 200; i++) {
			if ((song_of[i] >= 0) != (i < 100))
				g_error("file %u is a copy of %d", i, song_of[i]);
		}
	}
}

/* (R10.)  The whole titles that are one for a chosen release, and those that
 * recognition alone takes for one. */
static void
test_words_whole_titles(void)
{
	static const gchar *const same[][2] = {
		{ "Example Light (feat. Ann Example)", "Example Light" },
		{ "Example Light [Ft Ann Example]", "Example Light" },
		{ "Example Light feat. Ann Example", "Example Light (ft Ann Example)" },
		{ "Example Light ft Ann Example & Bo Sample", "Example Light featuring ann example and bo sample" },
		{ "Example Light (ft. Ann Example & Bo Sample)", "Example Light [featuring Bo Sample]" },
		{ "Example Light feat. Ann Example (Live)", "Example Light (Live) [feat. Ann Example]" },
		{ "Example Light (Live) [feat. Ann Example]", "Example Light - Live" },
		{ "Example Light feat. Ann Example - Acoustic", "Example Light (feat. Ann Example) (Acoustic)" },
		{ "Example Light feat. Ann Example Rework", "Example Light ft. Ann Example Rework" },
		{ "Example Light (Remaster)", "Example Light" },
		{ "Example Light [Remastered]", "Example Light" },
		{ "Example Light (2011 Remaster)", "Example Light" },
		{ "Example Light (Remastered 2011)", "Example Light (2019 Digital Remaster)" },
		{ "Example Light - Remastered in 2011", "Example Light" },
		{ "Example Light - 2011 Remastered Version", "Example Light" },
		{ "Example Light (Live) - 2011 Remaster", "Example Light (Live)" },
		{ "Example Light feat. Ann Example - 2011 Remaster", "Example Light (feat. Ann Example)" },
		{ "Example Light (Explicit)", "Example Light (Album Version)" },
		{ "Example Light (Bonus Track)", "example light!" },
		{ "Example Light (Bonus Tracks)", "Example Light - Bonus Track" },
		{ "Example Light (Mono)", "Example Light - Mono" },
		{ "Example Light (With Strings)", "Example Light - With Strings" },
		{ "Goin' Down", "Going Down" },
		{ "\\\\", "\\\\" },
	};
	/* (Those marked are one for recognition.) */
	static const struct { const gchar *a; const gchar *b; gboolean cleaned; } other[] = {
		{ "Example Light feat. Ann Example (Live)", "Example Light", TRUE },
		{ "Example Light ft. Ann Example - Acoustic", "Example Light", TRUE },
		{ "Example Light featuring Ann Example (Remix)", "Example Light", TRUE },
		{ "Example Light feat. Ann Example [Take 2]", "Example Light", TRUE },
		{ "Example Light feat. Ann Example Live", "Example Light", TRUE },
		{ "Example Light feat. Ann Example Remix", "Example Light", TRUE },
		{ "Example Light feat. Ann Example", "Example Light", TRUE },
		{ "Example Light ft Ann Example", "Example Light", FALSE },
		{ "Example Light feat. Ann Example Rework", "Example Light feat. Ann Example", TRUE },
		{ "Example Light feat. Ann Example Rework", "Example Light (feat. Ann Example)", TRUE },
		{ "Example Light feat. Ann Example / Paper Boats", "Example Light (feat. Ann Example)", TRUE },
		{ "Example Light ft. Ann Example & Bo Sample", "Example Light featuring Bo Sample", TRUE },
		{ "Example Light (feat. Ann Example Take)", "Example Light", TRUE },
		{ "Example Light (feat. Ann Example Remix)", "Example Light", FALSE },
		{ "Example Light (feat. Ann Example Mix)", "Example Light", FALSE },
		{ "Example Light (with Ann Example)", "Example Light", TRUE },
		{ "Example Light (feat. Ann Example, With Strings)", "Example Light", TRUE },
		{ "Example Light (With Strings)", "Example Light", TRUE },
		{ "Example Light (From the Cellar Tapes)", "Example Light", TRUE },
		{ "Example Light - From the Cellar Tapes", "Example Light", TRUE },
		{ "Example Light (Radio Edit)", "Example Light", TRUE },
		{ "Example Light - Single Version", "Example Light", TRUE },
		{ "Example Light (Mono)", "Example Light", TRUE },
		{ "Example Light (Mono)", "Example Light (Stereo)", TRUE },
		{ "Example Light (Clean)", "Example Light", TRUE },
		{ "Example Light (feat. Ann Example)", "Example Light (feat. Ada Placeholder)", TRUE },
		{ "Great Feat of Strength", "Great", TRUE },
		{ "Example Light (Remastered Demo Take)", "Example Light", FALSE },
		{ "Example Light (2011 Mix)", "Example Light", FALSE },
		{ "Example Light (Orchestral)", "Example Light", FALSE },
		{ "Example Light 2", "Example Light", FALSE },
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(same); i++) {
		if (!axis_music_titles_same_whole(same[i][0], same[i][1]) || !axis_music_titles_same_whole(same[i][1],
		        same[i][0]))
			g_error("\"%s\" is not \"%s\"", same[i][0], same[i][1]);
	}
	for (i = 0; i < G_N_ELEMENTS(other); i++) {
		if (axis_music_titles_same_whole(other[i].a, other[i].b) || axis_music_titles_same_whole(other[i].b, other[i].a))
			g_error("\"%s\" is \"%s\"", other[i].a, other[i].b);
		if (axis_music_titles_same(other[i].a, other[i].b) != other[i].cleaned)
			g_error("recognition: \"%s\" and \"%s\"", other[i].a, other[i].b);
	}
	g_assert_false(axis_music_titles_same_whole(NULL, NULL));
	g_assert_null(axis_music_title_form_whole("Bad \xff text"));
}

/* The largest case Axis matches by itself, 200 files to 200 tracks, each
 * file's title another track's: the assignment finds each one's own. */
static void
test_assign_largest(void)
{
	g_autofree AxisMusicTrackFacts *tracks = g_new0(AxisMusicTrackFacts, AXIS_MUSIC_ASSIGN_MAX_TRACKS);
	g_autofree AxisMusicFileFacts *files = g_new0(AxisMusicFileFacts, AXIS_MUSIC_ASSIGN_MAX_FILES);
	g_autoptr(GPtrArray) titles = g_ptr_array_new_with_free_func(g_free);
	AxisMusicReleaseFacts release = copperfen;
	AxisMusicAssignment a;
	guint i;

	for (i = 0; i < AXIS_MUSIC_ASSIGN_MAX_TRACKS; i++) {
		g_ptr_array_add(titles, g_strdup_printf("Made Up Song Number %u of a Long Example Box", i + 1));
		tracks[i].medium = (gint)(i / 20) + 1;
		tracks[i].position = (gint)(i % 20) + 1;
		tracks[i].index = (gint)i + 1;
		tracks[i].length_ms = 180000 + (gint64)i * 1000;
		tracks[i].title = g_ptr_array_index(titles, i);
		tracks[i].artist = "Bo Sample";
	}
	for (i = 0; i < AXIS_MUSIC_ASSIGN_MAX_FILES; i++) {
		guint t = (i * 7) % AXIS_MUSIC_ASSIGN_MAX_TRACKS;

		files[i].length_ms = tracks[t].length_ms;
		files[i].number = tracks[t].position;
		files[i].disc = tracks[t].medium;
		files[i].title = tracks[t].title;
		files[i].artist = "Bo Sample";
	}
	release.tracks = tracks;
	release.n_tracks = AXIS_MUSIC_ASSIGN_MAX_TRACKS;
	release.media = 10;
	g_assert_true(axis_music_assign(&copperfen_folder, files, AXIS_MUSIC_ASSIGN_MAX_FILES, &release,
		AXIS_MUSIC_GRACE_MS, &a));
	for (i = 0; i < AXIS_MUSIC_ASSIGN_MAX_FILES; i++)
		g_assert_cmpint(a.pairs[i].track, ==, (gint)((i * 7) % AXIS_MUSIC_ASSIGN_MAX_TRACKS));
	g_assert_cmpfloat_with_epsilon(a.distance, 0.0, 1e-12);
	axis_music_assignment_clear(&a);
}

static void
test_assign_name_facts(void)
{
	static const struct {
		const gchar *name;
		gint         number;
		gint         disc;
		const gchar *title;
	} rows[] = {
		{ "03 - Example Light.flac", 3, -1, "Example Light" },
		{ "03. Example Light.mp3", 3, -1, "Example Light" },
		{ "03 Example Light.ogg", 3, -1, "Example Light" },
		{ "1-03 Example Light.flac", 3, 1, "Example Light" },
		{ "2.11 - Saltmere Road.flac", 11, 2, "Saltmere Road" },
		{ "Bo Sample - 03 - Example Light.flac", 3, -1, "Example Light" },
		{ "03 - Bo Sample - Example Light.flac", 3, -1, "Example Light" },
		{ "03_example_light.mp3", 3, -1, "example light" },
		{ "A1. Example Light.flac", -1, -1, "Example Light" },
		{ "Example Light.flac", -1, -1, "Example Light" },
		{ "2019 - Copperfen Nights.flac", -1, -1, "2019 - Copperfen Nights" },
		{ "103 Example Light.flac", 103, -1, "Example Light" },
		{ "03.flac", 3, -1, NULL },
		/* (A number in "Track NN" forms, and no title.) */
		{ "Track 03.mp3", 3, -1, NULL },
		{ "track03.flac", 3, -1, NULL },
		{ "TRACK_7.ogg", 7, -1, NULL },
		{ "Track 03 - Example Light.flac", 3, -1, "Example Light" },
		{ "Tracker Light.flac", -1, -1, "Tracker Light" },
		{ "Track 1234.flac", -1, -1, "Track 1234" },
		{ "", -1, -1, NULL },
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		g_autofree gchar *title = NULL;
		gint number = 0;
		gint disc = 0;

		axis_music_name_facts(rows[i].name, "Bo Sample", &number, &disc, &title);
		g_assert_cmpint(number, ==, rows[i].number);
		g_assert_cmpint(disc, ==, rows[i].disc);
		g_assert_cmpstr(title, ==, rows[i].title);
	}
	{
		g_autofree gchar *title = NULL;
		g_autofree gchar *long_name = g_strnfill(300, 'x');
		gint number = 0;
		gint disc = 0;

		axis_music_name_facts("03 - Bad \xff.flac", NULL, &number, &disc, &title);
		g_assert_null(title);
		g_assert_cmpint(number, ==, -1);
		axis_music_name_facts(long_name, NULL, &number, &disc, &title);
		g_assert_null(title);
	}
}

/* ── Names (stage 1c) ───────────────────────────────────────────── */

/* Each choice writes the example the settings page shows. */
static void
test_names_choices(void)
{
	guint i;

	for (i = 0; i < AXIS_MUSIC_N_NAMINGS; i++) {
		g_autofree gchar *artist = axis_music_name_artist("Bo Sample", FALSE);
		g_autofree gchar *album = axis_music_name_album((AxisMusicNaming)i, artist, 2019, "Copperfen Nights");
		g_autofree gchar *track = axis_music_name_track(1, 1, 3, 9, "Example Light", "FLAC");
		g_autofree gchar *path = g_build_path("/", artist, album, track, NULL);

		g_assert_cmpstr(path, ==, axis_music_naming_example((AxisMusicNaming)i));
	}
}

/* No date drops the year and its marks; a compilation is Various Artists;
 * discs have folders; three digits on a medium of 100 tracks. */
static void
test_names_parts(void)
{
	static const struct {
		AxisMusicNaming naming;
		const gchar    *want;
	} undated[] = {
		{ AXIS_MUSIC_NAMING_ALBUM_YEAR, "Copperfen Nights" },
		{ AXIS_MUSIC_NAMING_ARTIST_YEAR_ALBUM, "Bo Sample - Copperfen Nights" },
		{ AXIS_MUSIC_NAMING_YEAR_ALBUM, "Copperfen Nights" },
		{ AXIS_MUSIC_NAMING_ALBUM, "Copperfen Nights" },
	};
	g_autofree gchar *various = axis_music_name_artist("Bo Sample", TRUE);
	g_autofree gchar *nobody = axis_music_name_artist(NULL, FALSE);
	g_autofree gchar *credit = axis_music_name_artist("Bo Sample & The Placeholders", FALSE);
	g_autofree gchar *disc = axis_music_name_track(2, 2, 11, 12, "Saltmere Road", "mp3");
	g_autofree gchar *long_medium = axis_music_name_track(1, 1, 7, 120, "Saltmere Road", "opus");
	g_autofree gchar *untitled = axis_music_name_track(1, 1, 1, 9, NULL, "flac");
	g_autofree gchar *odd_extension = axis_music_name_track(1, 1, 1, 9, "Example Light", "fl/ac");
	g_autofree gchar *colon = axis_music_name_album(AXIS_MUSIC_NAMING_ALBUM_YEAR, NULL, 2019, "Act I: The Start");
	g_autofree gchar *nameless = axis_music_name_album(AXIS_MUSIC_NAMING_ARTIST_YEAR_ALBUM, "Bo Sample", 2019, "..");
	guint i;

	for (i = 0; i < G_N_ELEMENTS(undated); i++) {
		g_autofree gchar *album = axis_music_name_album(undated[i].naming, "Bo Sample", 0, "Copperfen Nights");

		g_assert_cmpstr(album, ==, undated[i].want);
	}
	g_assert_cmpstr(various, ==, "Various Artists");
	g_assert_cmpstr(nobody, ==, "Various Artists");
	g_assert_cmpstr(credit, ==, "Bo Sample & The Placeholders");
	g_assert_cmpstr(disc, ==, "Disc 2/11 - Saltmere Road.mp3");
	g_assert_cmpstr(long_medium, ==, "007 - Saltmere Road.opus");
	g_assert_cmpstr(untitled, ==, "01 - Untitled.flac");
	g_assert_cmpstr(odd_extension, ==, "01 - Example Light");
	g_assert_cmpstr(colon, ==, "Act I - The Start (2019)");
	g_assert_cmpstr(nameless, ==, "Bo Sample -2019- Untitled");
}

/* What a person's folder says of its album. */
static void
test_names_read_album(void)
{
	static const struct {
		const gchar *name;
		const gchar *album;
		gint         year;
	} rows[] = {
		/* (As it was.) */
		{ "Iron Wren -1986- Turbine", "Turbine", 1986 },
		{ "Turbine (1986)", "Turbine", 1986 },
		{ "[1986] Turbine", "Turbine", 1986 },
		{ "1986 - Turbine", "Turbine", 1986 },
		{ "Iron Wren - Turbine", "Turbine", 0 },
		{ "Iron Wren - Iron Wren", "Iron Wren", 0 },
		{ "1986", "", 1986 },
		{ "Summer 1986 Songs", "Summer 1986 Songs", 0 },
		/* A bitrate, and the artist's name after a year in brackets. */
		{ "(1986)(320kbps) Iron Wren - Turbine", "Turbine", 1986 },
		{ "(1986) Iron Wren - Turbine", "Turbine", 1986 },
		{ "[1986] iron wren - Turbine", "Turbine", 1986 },
		{ "Turbine (1986) [192 kbps]", "Turbine", 1986 },
		{ "(320kbps) Iron Wren - Turbine", "Turbine", 0 },
		/* What is a title's stays, as it was before. */
		{ "1986 - Iron Wren-Tide", "Iron Wren-Tide", 1986 },
		{ "(1986) Iron Wren-Tide", "Iron Wren-Tide", 1986 },
		{ "2010 - Iron Wren - Pale Motor", "Iron Wren - Pale Motor", 2010 },
		{ "(1986) Iron Wrens - Turbine", "Iron Wrens - Turbine", 1986 },
		{ "(1986) Pale Motor - Turbine", "Pale Motor - Turbine", 1986 },
		{ "2010 - Pale Motor - Iron Wren [Split]", "Pale Motor - Iron Wren [Split]", 2010 },
		{ "Turbine [Compilation Album]", "Turbine [Compilation Album]", 0 },
		{ "Turbine (Single)", "Turbine (Single)", 0 },
		{ "Turbine (Web)", "Turbine (Web)", 0 },
		{ "Turbine (V2)", "Turbine (V2)", 0 },
		{ "Turbine [FLAC]", "Turbine [FLAC]", 0 },
		{ "Turbine 320kbps", "Turbine 320kbps", 0 },
		{ "1971 - L.A.Harbour", "L.A.Harbour", 1971 },
		{ "Turbine (Live)", "Turbine (Live)", 0 },
		{ "Turbine [EP]", "Turbine [EP]", 0 },
		{ "Turbine (Deluxe Edition)", "Turbine (Deluxe Edition)", 0 },
		{ "(320kbps)", "(320kbps)", 0 },
		{ "Turbine (256)", "Turbine (256)", 0 },
		{ "1986 - Iron Wren II", "Iron Wren II", 1986 },
		{ "Turbine (Half", "Turbine (Half", 0 },
		{ "", "", 0 },
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		gint year = -1;
		g_autofree gchar *album = axis_music_name_read_album(rows[i].name, "Iron Wren", &year);

		g_test_message("%s", rows[i].name);
		g_assert_cmpstr(album, ==, rows[i].album);
		g_assert_cmpint(year, ==, rows[i].year);
	}
	{
		gint year = -1;
		g_autofree gchar *album = axis_music_name_read_album("Iron Wren - Turbine", NULL, &year);

		g_assert_cmpstr(album, ==, "Iron Wren - Turbine");
	}
}

/* An album's title without its edition (recognition's rule 6). */
static void
test_words_less_edition(void)
{
	static const struct {
		const gchar *text;
		const gchar *want;
	} rows[] = {
		{ "Harbour Lights (2021 Remaster)", "Harbour Lights" },
		{ "Harbour Lights (Special Edition)", "Harbour Lights" },
		{ "Harbour Lights (Deluxe Version)", "Harbour Lights" },
		{ "Harbour Lights [The Re-Masters]", "Harbour Lights" },
		{ "Harbour Lights CD", "Harbour Lights" },
		{ "Harbour Lights (Northland Limited Edition)", "Harbour Lights" },
		{ "Harbour Lights [Reissue] (2 CD)", "Harbour Lights" },
		{ "Harbour Lights - Deluxe Edition", "Harbour Lights" },
		{ "Harbour Lights Digitally Remastered 2009", "Harbour Lights" },
		{ "Harbour Lights 25th Anniversary Edition", "Harbour Lights" },
		/* The kind of release. */
		{ "Harbour Lights [EP]", "Harbour Lights [EP]" },
		{ "Harbour Lights EP", "Harbour Lights EP" },
		{ "Harbour Lights LP", "Harbour Lights LP" },
		{ "Harbour Lights EP (Deluxe Edition)", "Harbour Lights EP" },
		{ "Harbour Lights (Limited Edition EP)", "Harbour Lights (Limited Edition EP)" },
		{ "Harbour Lights (Remastered EP)", "Harbour Lights (Remastered EP)" },
		{ "Harbour Lights (Single Version)", "Harbour Lights (Single Version)" },
		{ "Harbour Lights (Single)", "Harbour Lights (Single)" },
		{ "Harbour Lights [Split]", "Harbour Lights [Split]" },
		{ "Harbour Lights [Compilation Album]", "Harbour Lights [Compilation Album]" },
		/* Another recording, or a title. */
		{ "Harbour Lights (Live)", "Harbour Lights (Live)" },
		{ "Harbour Lights (Live Deluxe Edition)", "Harbour Lights (Live Deluxe Edition)" },
		{ "Harbour Lights (Acoustic Version)", "Harbour Lights (Acoustic Version)" },
		{ "Harbour Lights II", "Harbour Lights II" },
		{ "(Deluxe Edition)", "(Deluxe Edition)" },
		{ "The EP", "The EP" },
		{ "Special", "Special" },
		{ "Harbour Lights", "Harbour Lights" },
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		g_autofree gchar *got = axis_music_less_edition(rows[i].text);

		g_test_message("%s", rows[i].text);
		g_assert_cmpstr(got, ==, rows[i].want);
	}
	g_assert_true(axis_music_kind_lost("Harbour Lights EP", "Harbour Lights"));
	g_assert_true(axis_music_kind_lost("Harbour Lights (Remixes)", "Harbour Lights"));
	g_assert_false(axis_music_kind_lost("Harbour Lights [ep]", "Harbour Lights EP"));
	g_assert_false(axis_music_kind_lost("Harbour Lights CD", "Harbour Lights"));
	g_assert_false(axis_music_kind_lost("Harbour Lights", "Harbour Lights EP"));
	g_assert_false(axis_music_kind_lost(NULL, "Harbour Lights"));
	{
		g_autofree gchar *less = axis_music_less_kind("Harbour Lights Split EP");
		g_autofree gchar *title = axis_music_less_kind("The EP");

		g_assert_cmpstr(less, ==, "Harbour Lights");
		g_assert_cmpstr(title, ==, "The EP");
	}
	g_assert_null(axis_music_less_edition(NULL));
	g_assert_null(axis_music_less_edition("bad \xff"));
	g_assert_true(axis_music_is_self_titled("s/t"));
	g_assert_true(axis_music_is_self_titled("Self-Titled"));
	g_assert_true(axis_music_is_self_titled("self titled"));
	g_assert_false(axis_music_is_self_titled("St"));
	g_assert_false(axis_music_is_self_titled(NULL));
}

/* The words of a search that is no phrase. */
static void
test_words_search_words(void)
{
	static const struct {
		const gchar *text;
		const gchar *want;
	} rows[] = {
		{ "In Search Of...", "in search of" },
		{ "In Search Of\xe2\x80\xa6", "in search of" },
		{ "Lamp Is Lamp // Return to Dust", "lamp is lamp return to dust" },
		{ "Pt. 1: Greatest Hits", "greatest hits" },
		{ "L.A.Harbour", "harbour" },
		{ "Hall & Smith", "hall smith" },
		/* An abbreviation is no word of single letters. */
		{ "The L.A. Harbour", "harbour" },
		{ "L.A.", "l.a." },
		{ "The Q.U.I.L", "q.u.i.l" },
		{ "Q.U.I.L. + T.O.R.", "q.u.i.l. t.o.r." },
		{ "A. Sample", "sample" },
		{ "A B", "a b" },
		{ "The Clerk's Wadin' Song", "song" },
		{ "The", "the" },
		{ "NOT OR AND", "not or" },
		{ "\xc3\x89toile (Noire)", "\xc3\xa9toile noire" },
		{ "...", NULL },
	};
	static const struct {
		const gchar *text;
		const gchar *want;
	} cuts[] = {
		{ "The Long Voyage with Captain Z", "The Long Voyage with Captain" },
		{ "Harbour Lights (Northland Limi", "Harbour Lights" },
		{ "Harbour Lights", "Harbour Lights" },
		{ "Abcdefghijabcdefghijabcdefghij", "Abcdefghijabcdefghijabcdefghij" },
	};
	guint more = 0;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		g_autofree gchar *got = axis_music_search_words(rows[i].text);

		g_test_message("%s", rows[i].text);
		g_assert_cmpstr(got, ==, rows[i].want);
	}
	for (i = 0; i < G_N_ELEMENTS(cuts); i++) {
		g_autofree gchar *got = axis_music_less_cut_word(cuts[i].text);

		g_assert_cmpstr(got, ==, cuts[i].want);
	}
	g_assert_true(axis_music_holds_words("Daniel Hall & John Smith", "hall smith", &more));
	g_assert_cmpuint(more, ==, 3);
	g_assert_true(axis_music_holds_words("Q.U.I.L", "q.u.i.l.", NULL));
	g_assert_true(axis_music_holds_words("\xc3\x89toile", "etoile", &more));
	g_assert_cmpuint(more, ==, 0);
	g_assert_false(axis_music_holds_words("Daniel Hall", "hall smith", NULL));
	g_assert_false(axis_music_holds_words("Hallway Smith", "hall smith", NULL));
	g_assert_false(axis_music_holds_words("Daniel Hall", NULL, NULL));
}

/* The safe name's rules (design.md section 7, "Safe names"). */
static void
test_names_safe(void)
{
	static const struct {
		const gchar *text;
		const gchar *extension;
		const gchar *want;
	} rows[] = {
		{ "Copperfen Nights", NULL, "Copperfen Nights" },
		{ "a<b>c\"d/e\\f|g?h*i", NULL, "a b c d e f g h i" },
		{ "Live: Example Hall", NULL, "Live - Example Hall" },
		{ "  Saltmere   Road  ", NULL, "Saltmere Road" },
		{ "Saltmere Road...", NULL, "Saltmere Road" },
		{ "Saltmere Road. . ", NULL, "Saltmere Road" },
		/* No name starts with a dot or a space: it would be hidden. */
		{ "...Ready", NULL, "Ready" },
		{ ".hidden", NULL, "hidden" },
		{ " . .Example Light", "flac", "Example Light.flac" },
		{ ".", NULL, "Untitled" },
		{ "..", NULL, "Untitled" },
		{ "....", NULL, "Untitled" },
		{ "", NULL, "Untitled" },
		{ NULL, "flac", "Untitled.flac" },
		{ "///", NULL, "Untitled" },
		{ "../../etc", NULL, "etc" },
		{ "Saltmere/../Road", NULL, "Saltmere .. Road" },
		/* A name Windows keeps for a device, in any case, before the first
		 * dot. */
		{ "CON", NULL, "CON_" },
		{ "con.", NULL, "con_" },
		{ "Nul", "flac", "Nul_.flac" },
		{ "aux.live", NULL, "aux_.live" },
		{ "COM1", NULL, "COM1_" },
		{ "lpt9", "mp3", "lpt9_.mp3" },
		{ "Console", NULL, "Console" },
		{ "COMA", NULL, "COMA" },
		{ "Live at CON", NULL, "Live at CON" },
		{ "Tab\there\nand\rline", NULL, "Tab here and line" },
		{ "Bad \xff byte", NULL, "Untitled" },
		/* "e" and a combining acute become one character. */
		{ "Cafe\xcc\x81 Example", NULL, "Caf\xc3\xa9 Example" },
		/* A right-to-left override and a zero width space are removed. */
		{ "Example\xe2\x80\xae Light\xe2\x80\x8b", NULL, "Example Light" },
		{ "Example Light", "FLAC", "Example Light.flac" },
		{ "Example Light", "toolongext", "Example Light" },
		{ "Example Light", "", "Example Light" },
		/* The spec's case: none of "? / : \"", nor the control. */
		{ "What? / Why: \"Now\"\xe2\x80\x8f", NULL, "What Why - Now" },
	};
	g_autoptr(GString) long_text = g_string_new(NULL);
	g_autofree gchar *cut = NULL;
	g_autofree gchar *cut_ext = NULL;
	g_autofree gchar *huge = g_strnfill(100000, 'y');
	g_autofree gchar *huge_safe = NULL;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		g_autofree gchar *got = axis_music_name_safe(rows[i].text, rows[i].extension);

		g_assert_cmpstr(got, ==, rows[i].want);
	}
	/* 180 bytes at most, cut at a character's boundary, the extension
	 * kept: "e" with an acute is two bytes. */
	for (i = 0; i < 100; i++)
		g_string_append(long_text, "\xc3\xa9");
	cut = axis_music_name_safe(long_text->str, NULL);
	g_assert_cmpuint(strlen(cut), ==, AXIS_MUSIC_NAME_PART_BYTES);
	g_assert_true(g_utf8_validate(cut, -1, NULL));
	g_string_prepend_c(long_text, 'x');
	cut_ext = axis_music_name_safe(long_text->str, "flac");
	g_assert_cmpuint(strlen(cut_ext), <=, AXIS_MUSIC_NAME_PART_BYTES);
	g_assert_cmpuint(strlen(cut_ext), >=, AXIS_MUSIC_NAME_PART_BYTES - 1);
	g_assert_true(g_str_has_suffix(cut_ext, ".flac"));
	g_assert_true(g_utf8_validate(cut_ext, -1, NULL));
	huge_safe = axis_music_name_safe(huge, NULL);
	g_assert_cmpuint(strlen(huge_safe), ==, AXIS_MUSIC_NAME_PART_BYTES);
}

/* Made-up hostile text of every kind gives a name that is one part and
 * neither "." nor "..". */
static void
test_names_never_leave(void)
{
	static const gchar pieces[][8] = { "/", "\\", ".", "..", " ", ":", "\xe2\x80\xae", "a", "\xc3\xa9", "\t", "*",
		"\xcc\x81" };
	g_autoptr(GRand) rand = g_rand_new_with_seed(1225);
	guint k;

	for (k = 0; k < 3000; k++) {
		g_autoptr(GString) text = g_string_new(NULL);
		g_autofree gchar *name = NULL;
		g_autofree gchar *track = NULL;
		guint n = (guint)g_rand_int_range(rand, 0, 40);
		guint i;

		for (i = 0; i < n; i++)
			g_string_append(text, pieces[g_rand_int_range(rand, 0, G_N_ELEMENTS(pieces))]);
		name = axis_music_name_safe(text->str, NULL);
		g_assert_null(strchr(name, '/'));
		g_assert_null(strchr(name, '\\'));
		g_assert_cmpstr(name, !=, ".");
		g_assert_cmpstr(name, !=, "..");
		g_assert_cmpuint(strlen(name), >, 0);
		g_assert_cmpuint(strlen(name), <=, AXIS_MUSIC_NAME_PART_BYTES);
		g_assert_true(g_utf8_validate(name, -1, NULL));
		g_assert_false(name[strlen(name) - 1] == '.' || name[strlen(name) - 1] == ' ' || name[0] == ' ');
		track = axis_music_name_track(1, 1, 1, 9, text->str, "flac");
		g_assert_null(strchr(track, '/'));
	}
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
	g_test_add_func("/music/format/mp3-class", test_mp3_class);
	g_test_add_func("/music/format/rules-read", test_rules_read);
	g_test_add_func("/music/format/kept-and-words", test_kept_and_words);
	g_test_add_func("/music/profile/flac-before-mp3", test_profile_flac_before_mp3);
	g_test_add_func("/music/profile/lower-after-wait", test_profile_lower_after_wait);
	g_test_add_func("/music/profile/mp3-first", test_profile_mp3_first);
	g_test_add_func("/music/profile/size-check", test_profile_size_check);
	g_test_add_func("/music/profile/discography", test_profile_discography);
	g_test_add_func("/music/profile/unstated-and-words", test_profile_unstated_and_words);
	g_test_add_func("/music/profile/all-discs", test_profile_all_discs);
	g_test_add_func("/music/assign/edit-distance", test_assign_edit_distance);
	g_test_add_func("/music/assign/hungarian", test_assign_hungarian);
	g_test_add_func("/music/assign/distance", test_assign_distance);
	g_test_add_func("/music/assign/anchored", test_assign_anchored);
	g_test_add_func("/music/assign/recording-stale", test_assign_recording_stale);
	g_test_add_func("/music/assign/titles-near", test_assign_titles_near);
	g_test_add_func("/music/assign/titles-of-albums", test_assign_titles_of_albums);
	g_test_add_func("/music/assign/title-anchored", test_assign_title_anchored);
	g_test_add_func("/music/assign/album-evidence", test_assign_album_evidence);
	g_test_add_func("/music/assign/place-songs", test_assign_place_songs);
	g_test_add_func("/music/assign/place-ties", test_assign_place_ties);
	g_test_add_func("/music/assign/place-credits", test_assign_place_credits);
	g_test_add_func("/music/assign/place-notes", test_assign_place_notes);
	g_test_add_func("/music/assign/place-contradicted", test_assign_place_contradicted);
	g_test_add_func("/music/assign/place-signs", test_assign_place_signs);
	g_test_add_func("/music/assign/place-many-guests", test_assign_place_many_guests);
	g_test_add_func("/music/assign/place-made-up", test_assign_place_made_up);
	g_test_add_func("/music/assign/copies", test_assign_copies);
	g_test_add_func("/music/words/whole-titles", test_words_whole_titles);
	g_test_add_func("/music/assign/largest", test_assign_largest);
	g_test_add_func("/music/assign/name-facts", test_assign_name_facts);
	g_test_add_func("/music/names/choices", test_names_choices);
	g_test_add_func("/music/names/parts", test_names_parts);
	g_test_add_func("/music/names/read-album", test_names_read_album);
	g_test_add_func("/music/words/less-edition", test_words_less_edition);
	g_test_add_func("/music/words/search-words", test_words_search_words);
	g_test_add_func("/music/names/safe", test_names_safe);
	g_test_add_func("/music/names/never-leave", test_names_never_leave);
	return g_test_run();
}
