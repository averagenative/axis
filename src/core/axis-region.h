/*
 * axis-region.h - Region and language: the installation's one choice of a
 * country and of the languages it wants, and the settings that follow it
 * (add-region-rule)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * A required module with three settings: the region (an ISO 3166-1 alpha-2
 * code), the languages wanted (ISO 639-1 codes, the first the most wanted)
 * and the check of a file's audio at import.  The release-name languages of
 * movies and series, Discover's languages, the details providers' language
 * and region and the languages of a book format profile follow it while
 * they are not set by hand: each registers one of the functions below with
 * axis_settings_follow_register().  No language wanted is the state of an
 * installation upgraded from before (migration region_rule): every follower
 * then behaves as it did before the choice existed.
 */

#ifndef AXIS_REGION_H
#define AXIS_REGION_H

#include <glib.h>

#include "core/axis-module.h"
#include "core/axis-settings.h"

G_BEGIN_DECLS

#define AXIS_REGION_MODULE_ID         "region"
#define AXIS_REGION_SETTING_COUNTRY   "region.country"
#define AXIS_REGION_SETTING_LANGUAGES "region.languages"
#define AXIS_REGION_SETTING_AUDIO     "region.audio_check"

/* What a follower follows, as the Settings page names it. */
#define AXIS_REGION_SOURCE "Region and language"

/* The most languages wanted. */
#define AXIS_REGION_MAX_LANGUAGES 8

/* The required module: its settings only. */
const AxisModuleInfo *
axis_region_get_module(void);

/* Its settings (for a store without the registry, such as a test's). */
const AxisSettingInfo *
axis_region_setting_table(void);

/* ── Reading the choice ─────────────────────────────────────────── */

/* The languages wanted, two-letter codes in order, each once; empty when
 * none is wanted or @settings (nullable) does not declare them.  Free with
 * g_strfreev(). */
gchar **
axis_region_languages(AxisSettings *settings);

/* The region, "US" when @settings (nullable) does not declare it. */
gchar *
axis_region_country(AxisSettings *settings);

/* Whether the audio check at import is on: %FALSE when @settings
 * (nullable) does not declare it. */
gboolean
axis_region_audio_check(AxisSettings *settings);

/* ── Names and codes ────────────────────────────────────────────── */

/* "United States" for "US"; %NULL for a code that is not a region. */
const gchar *
axis_region_country_name(const gchar *code);

/* The ISO 639-1 code (static, lower case) of a two- or three-letter code in
 * any case and either ISO 639-2 form ("GER", "deu", "de" are "de"); %NULL
 * for none ("und", "mul", "mis", "zxx", empty) and for a code that is not a
 * language Axis knows. */
const gchar *
axis_region_language_two(const gchar *code);

/* Every language Axis names, as ISO 639-1 codes in the alphabetical order
 * of their names ("English" before "French"), ended by %NULL (static): what
 * a list of languages offers to choose from. */
const gchar *const *
axis_region_language_choices(void);

/* "German" for "de" or "ger"; %NULL when not known. */
const gchar *
axis_region_language_name(const gchar *code);

/* Whether @code states no language: %NULL, empty, "und", "mul", "mis",
 * "zxx", in any case. */
gboolean
axis_region_language_none(const gchar *code);

/* The names of @codes joined as a sentence lists them ("English, German and
 * French"), the code itself for one with no name; @conjunction "and" or
 * "or".  Empty for none. */
gchar *
axis_region_languages_words(
	const gchar *const *codes,
	const gchar        *conjunction
);

/* ── What the followers follow ──────────────────────────────────── */

/* TMDb's language for @languages and @country: the first language and the
 * country ("en-US") when the country is one of the language's own, else
 * the first language alone ("en"); %NULL with no language. */
gchar *
axis_region_tmdb_language(
	const gchar *const *languages,
	const gchar        *country
);

/* TheTVDB's language: the ISO 639-2/T code of the first language ("eng",
 * "deu"); %NULL with none. */
const gchar *
axis_region_tvdb_language(const gchar *const *languages);

/* The follow functions (AxisSettingsFollowFunc): the languages wanted as a
 * list; TMDb's language; the region; TheTVDB's language.  Each gives %NULL
 * (the follower's default) where the store does not declare the choice. */
gchar *
axis_region_follow_languages(AxisSettings *settings);

gchar *
axis_region_follow_tmdb_language(AxisSettings *settings);

gchar *
axis_region_follow_tmdb_region(AxisSettings *settings);

gchar *
axis_region_follow_tvdb_language(AxisSettings *settings);

G_END_DECLS

#endif /* AXIS_REGION_H */
