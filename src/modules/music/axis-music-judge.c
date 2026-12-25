/*
 * axis-music-judge.c - a format profile's rules for one release
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 1b; design.md section 4, "Checks at search".)
 * Pure: what the search (axis-music-search.c) gives it, and the verdict it
 * adds to.  No profile upgrades: an album that has its songs is not
 * searched, so nothing here compares a release with a file.
 */

#include "modules/music/axis-music-format.h"

#include <string.h>

#include "core/axis-size.h"
#include "release/axis-release.h"

/* Whether @word's words are in @folded (" words of the name ", folded by
 * axis_release_title_words() with a space at either end), together and in
 * order, in any case and whatever separates them in the name
 * ("live at the example hall" is in "Live_at_the_Example_Hall"). */
static gboolean
has_words(
	const gchar *folded,
	const gchar *word
){
	g_autofree gchar *words = axis_release_title_words(word, NULL);
	g_autofree gchar *spaced = NULL;

	if (folded == NULL || words == NULL || words[0] == '\0')
		return FALSE;
	spaced = g_strdup_printf(" %s ", words);
	return strstr(folded, spaced) != NULL;
}

static gchar *
minutes_text(gint64 length_ms)
{
	gint64 minutes = (length_ms + 30000) / 60000;

	return g_strdup_printf("%" G_GINT64_FORMAT " minute%s", minutes, minutes == 1 ? "" : "s");
}

/* The size checks: below the floor of its format, or above three times its
 * top. */
static void
size_checks(
	const AxisMusicJudge *judge,
	AxisMusicFormat       format,
	AxisQualityVerdict   *verdict,
	AxisMusicJudged      *judged
){
	gint depth = judge->name != NULL && judge->name->refused == NULL ? judge->name->bit_depth : 0;
	gint floor_kbps = 0;
	gint ceiling_kbps = 0;
	gint64 kbps;
	g_autofree gchar *size = NULL;
	g_autofree gchar *minutes = NULL;
	g_autofree gchar *text = NULL;

	if (judge->size_bytes < 0 || judge->length_ms <= 0)
		return;
	/* Bits a millisecond are kilobits a second. */
	kbps = judge->size_bytes / judge->length_ms * 8 + (judge->size_bytes % judge->length_ms) * 8 / judge->length_ms;
	judged->kbps = (gint)MIN(kbps, (gint64)G_MAXINT32);
	axis_music_format_rates(format, depth, &floor_kbps, &ceiling_kbps);
	if (kbps >= floor_kbps && kbps <= ceiling_kbps)
		return;
	size = axis_size_format(judge->size_bytes);
	minutes = minutes_text(judge->length_ms);
	if (kbps < floor_kbps)
		text = g_strdup_printf("it is %s for an album of %s, %" G_GINT64_FORMAT " kbit/s, less than the %d kbit/s %s "
			"has at the least", size, minutes, kbps, floor_kbps, format == AXIS_MUSIC_FORMAT_NONE ? "music" :
			axis_music_format_label(format));
	else
		text = g_strdup_printf("it is %s for an album of %s, %" G_GINT64_FORMAT " kbit/s, more than three times "
			"what %s can be: more than the album, such as several albums or a video", size, minutes, kbps,
			format == AXIS_MUSIC_FORMAT_NONE ? "music" : axis_music_format_label(format));
	axis_quality_verdict_add_reason(verdict, AXIS_QUALITY_REASON_PROFILE, "music_size", text);
}

void
axis_music_judge(
	const AxisMusicJudge *judge,
	AxisQualityVerdict   *verdict,
	AxisMusicJudged      *judged
){
	const AxisMusicRules *rules = judge->rules;
	const AxisReleaseMusic *name = judge->name != NULL && judge->name->refused == NULL ? judge->name : NULL;
	AxisMusicJudged local;
	AxisMusicJudged *out = judged != NULL ? judged : &local;
	AxisMusicFormat format;
	g_autofree gchar *taken = axis_music_rules_formats_text(rules, 0, rules->n_formats);
	g_autofree gchar *preferred = axis_music_rules_formats_text(rules, 0, rules->preferred);
	g_autofree gchar *folded = NULL;
	gboolean format_ok = TRUE;
	guint i;

	memset(out, 0, sizeof(*out));
	out->place = -1;
	format = axis_music_format_of(name, judge->category, &out->how);
	out->format = format;

	/* The fixed rules: what the release is. */
	if (name != NULL && (name->marks & AXIS_MUSIC_MARK_DISCOGRAPHY) != 0)
		axis_quality_verdict_add_reason(verdict, AXIS_QUALITY_REASON_SAFETY, "music_discography", "its name says "
			"it is a discography, many albums, not this album");
	if (name != NULL && name->image_cue)
		axis_quality_verdict_add_reason(verdict, AXIS_QUALITY_REASON_SAFETY, "music_image", "it is an image of "
			"each disc with a cue sheet, which Axis does not split into songs");

	/* The format. */
	if (format == AXIS_MUSIC_FORMAT_NONE) {
		if (!rules->unstated_ok) {
			g_autofree gchar *text = g_strdup_printf("its name states no format, and the profile takes only a "
				"release that names one of %s", taken);

			axis_quality_verdict_add_reason(verdict, AXIS_QUALITY_REASON_PROFILE, "music_no_format", text);
			format_ok = FALSE;
		} else if (judge->category == AXIS_MUSIC_CATEGORY_MP3) {
			out->place = axis_music_rules_place(rules, AXIS_MUSIC_FORMAT_MP3);
			out->how = "no format is named, and the indexer files it under MP3";
		} else if (judge->category == AXIS_MUSIC_CATEGORY_LOSSLESS) {
			out->place = axis_music_rules_place(rules, AXIS_MUSIC_FORMAT_LOSSLESS);
			out->how = "no format is named, and the indexer files it under lossless music";
		} else {
			/* After every format the profile names. */
			out->place = (gint)rules->n_formats;
		}
		if (format_ok && out->place < 0) {
			g_autofree gchar *text = g_strdup_printf("its name states no format, and its category says %s, which "
				"the profile does not take (it takes %s)", judge->category == AXIS_MUSIC_CATEGORY_MP3 ? "MP3" :
				"lossless", taken);

			axis_quality_verdict_add_reason(verdict, AXIS_QUALITY_REASON_PROFILE, "music_format", text);
			format_ok = FALSE;
		}
	} else {
		out->place = axis_music_rules_place(rules, format);
		if (out->place < 0) {
			g_autofree gchar *stated = format == AXIS_MUSIC_FORMAT_OTHER ? axis_music_format_stated(name) :
				g_strdup(axis_music_format_label(format));
			g_autofree gchar *text = g_strdup_printf("it is %s, a format the profile does not take (it takes %s)",
				stated, taken);

			axis_quality_verdict_add_reason(verdict, AXIS_QUALITY_REASON_PROFILE, "music_format", text);
			format_ok = FALSE;
		}
	}
	out->preferred = format_ok && out->place >= 0 && (guint)out->place < rules->preferred;

	/* The size for the album's length. */
	size_checks(judge, format, verdict, out);

	/* The words the profile refuses. */
	if (rules->refused_words != NULL && rules->refused_words->len > 0) {
		g_autofree gchar *words = axis_release_title_words(judge->release_name, NULL);

		folded = words != NULL ? g_strdup_printf(" %s ", words) : NULL;
	}
	for (i = 0; folded != NULL && i < rules->refused_words->len; i++) {
		const gchar *word = g_ptr_array_index(rules->refused_words, i);

		if (word != NULL && has_words(folded, word)) {
			g_autofree gchar *text = g_strdup_printf("its name has the word \"%s\", which the profile refuses",
				word);

			axis_quality_verdict_add_reason(verdict, AXIS_QUALITY_REASON_PROFILE, "music_word", text);
			break;
		}
	}

	/* The wait for a preferred format, counted from the album's first
	 * search. */
	if (format_ok && !out->preferred && rules->wait_days > 0) {
		gint64 since = judge->wait_since_us > 0 ? judge->wait_since_us : judge->now_us;
		gint64 until = since + (gint64)rules->wait_days * 86400 * G_USEC_PER_SEC;

		if (judge->now_us < until) {
			g_autofree gchar *day = axis_quality_day_text(until);
			g_autofree gchar *text = g_strdup_printf("accepted from %s: this profile waits %d day%s for %s first",
				day, rules->wait_days, rules->wait_days == 1 ? "" : "s", preferred);

			axis_quality_verdict_add_reason(verdict, AXIS_QUALITY_REASON_PROFILE, "wait", text);
			verdict->wait_until_us = until;
		}
	}

	/* Every medium named, for an album of several. */
	out->all_discs = name != NULL && judge->discs > 1 && name->discs == judge->discs;

	verdict->keys.tier = out->place >= 0 ? (guint)out->place : rules->n_formats + 1;
	verdict->keys.score = out->all_discs ? 1 : 0;
}
