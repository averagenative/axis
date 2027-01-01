/*
 * axis-music-format.c - the formats a format profile tells apart, what a
 * release's name says of its format, and what a profile keeps
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "modules/music/axis-music-format.h"

#include <string.h>

/* ── Formats ────────────────────────────────────────────────────── */

static const gchar *const format_names[AXIS_MUSIC_N_FORMATS] = {
	"", "FLAC", "FLAC 24-bit", "ALAC", "ALAC 24-bit", "WavPack", "APE", "WAV", "MP3 320", "MP3 V0", "MP3 V2",
	"MP3 256", "MP3 192", "AAC", "Opus", "Vorbis", "lossless", "MP3", "other"
};

static const gchar *const format_labels[AXIS_MUSIC_N_FORMATS] = {
	"no format stated", "FLAC", "FLAC at 24 bits", "ALAC", "ALAC at 24 bits", "WavPack", "APE", "WAV",
	"MP3 at 320 kbit/s", "MP3 V0", "MP3 V2", "MP3 at 256 kbit/s", "MP3 at 192 kbit/s", "AAC", "Opus", "Vorbis",
	"lossless of a codec the name does not state", "MP3 of a bitrate the name does not state",
	"a format no profile takes"
};

const gchar *
axis_music_format_name(AxisMusicFormat format)
{
	return (guint)format < AXIS_MUSIC_N_FORMATS ? format_names[format] : "";
}

const gchar *
axis_music_format_label(AxisMusicFormat format)
{
	return (guint)format < AXIS_MUSIC_N_FORMATS ? format_labels[format] : format_labels[0];
}

gboolean
axis_music_format_from_name(
	const gchar     *name,
	gboolean         profile_only,
	AxisMusicFormat *format
){
	guint last = profile_only ? AXIS_MUSIC_LAST_PROFILE_FORMAT : AXIS_MUSIC_N_FORMATS - 1;
	guint i;

	if (name == NULL || name[0] == '\0')
		return FALSE;
	for (i = 1; i <= last; i++) {
		if (g_ascii_strcasecmp(name, format_names[i]) == 0) {
			if (format != NULL)
				*format = (AxisMusicFormat)i;
			return TRUE;
		}
	}
	return FALSE;
}

gboolean
axis_music_format_lossless(AxisMusicFormat format)
{
	return (format >= AXIS_MUSIC_FORMAT_FLAC && format <= AXIS_MUSIC_FORMAT_WAV) ||
		format == AXIS_MUSIC_FORMAT_LOSSLESS;
}

gboolean
axis_music_format_mp3(AxisMusicFormat format)
{
	return (format >= AXIS_MUSIC_FORMAT_MP3_320 && format <= AXIS_MUSIC_FORMAT_MP3_192) ||
		format == AXIS_MUSIC_FORMAT_MP3;
}

AxisMusicFormat
axis_music_mp3_class(gint64 bits_per_s)
{
	gint64 kbps = bits_per_s > 0 ? bits_per_s / 1000 : 0;

	return kbps >= 310 ? AXIS_MUSIC_FORMAT_MP3_320 : kbps >= 220 ? AXIS_MUSIC_FORMAT_MP3_V0 : AXIS_MUSIC_FORMAT_MP3;
}

AxisMusicCategory
axis_music_category_of(
	const gint *categories,
	guint       n
){
	gboolean mp3 = FALSE;
	gboolean lossless = FALSE;
	guint i;

	for (i = 0; categories != NULL && i < n; i++) {
		mp3 = mp3 || categories[i] == 3010;
		lossless = lossless || categories[i] == 3040;
	}
	if (mp3 == lossless)
		return AXIS_MUSIC_CATEGORY_ANY;
	return mp3 ? AXIS_MUSIC_CATEGORY_MP3 : AXIS_MUSIC_CATEGORY_LOSSLESS;
}

/* What a scene name or a WEB release that names no codec is, by its
 * category. */
static AxisMusicFormat
by_category(
	const AxisReleaseMusic  *name,
	AxisMusicCategory        category,
	const gchar            **how
){
	if (category == AXIS_MUSIC_CATEGORY_LOSSLESS) {
		*how = "no codec is named, and the indexer files it under lossless music";
		return AXIS_MUSIC_FORMAT_LOSSLESS;
	}
	if (category != AXIS_MUSIC_CATEGORY_MP3)
		return AXIS_MUSIC_FORMAT_NONE;
	if (name->source == AXIS_MUSIC_SOURCE_WEB) {
		*how = "the scene's rule: a WEB release in MP3 is at 320 kbit/s";
		return AXIS_MUSIC_FORMAT_MP3_320;
	}
	*how = "the scene's rule: an MP3 release that names no bitrate is LAME V0";
	return AXIS_MUSIC_FORMAT_MP3_V0;
}

static AxisMusicFormat
mp3_of(
	const AxisReleaseMusic  *name,
	AxisMusicCategory        category,
	const gchar            **how
){
	if (name->lame == 0)
		return AXIS_MUSIC_FORMAT_MP3_V0;
	if (name->lame == 2)
		return AXIS_MUSIC_FORMAT_MP3_V2;
	if (name->lame > 0)
		return AXIS_MUSIC_FORMAT_OTHER;
	switch (name->bitrate) {
	case 0:
		break;
	case 320:
		return AXIS_MUSIC_FORMAT_MP3_320;
	case 256:
		return AXIS_MUSIC_FORMAT_MP3_256;
	case 192:
		return AXIS_MUSIC_FORMAT_MP3_192;
	default:
		return AXIS_MUSIC_FORMAT_OTHER;
	}
	if (name->scene && category == AXIS_MUSIC_CATEGORY_MP3)
		return by_category(name, category, how);
	*how = "MP3 of a bitrate the name does not state, settled from its files at import";
	return AXIS_MUSIC_FORMAT_MP3;
}

AxisMusicFormat
axis_music_format_of(
	const AxisReleaseMusic  *name,
	AxisMusicCategory        category,
	const gchar            **how
){
	const gchar *said = NULL;
	AxisMusicFormat format = AXIS_MUSIC_FORMAT_NONE;

	if (name == NULL || name->refused != NULL) {
		if (how != NULL)
			*how = NULL;
		return AXIS_MUSIC_FORMAT_NONE;
	}
	switch (name->codec) {
	case AXIS_MUSIC_CODEC_FLAC:
		format = name->bit_depth == 24 || name->bit_depth == 32 ? AXIS_MUSIC_FORMAT_FLAC_24 : AXIS_MUSIC_FORMAT_FLAC;
		if (name->bit_depth == 0)
			said = "FLAC of a bit depth the name does not state, taken as 16-bit until its files say";
		break;
	case AXIS_MUSIC_CODEC_ALAC:
		format = name->bit_depth == 24 || name->bit_depth == 32 ? AXIS_MUSIC_FORMAT_ALAC_24 : AXIS_MUSIC_FORMAT_ALAC;
		if (name->bit_depth == 0)
			said = "ALAC of a bit depth the name does not state, taken as 16-bit until its files say";
		break;
	case AXIS_MUSIC_CODEC_WAVPACK:
		format = AXIS_MUSIC_FORMAT_WAVPACK;
		break;
	case AXIS_MUSIC_CODEC_APE:
		format = AXIS_MUSIC_FORMAT_APE;
		break;
	case AXIS_MUSIC_CODEC_WAV:
		format = AXIS_MUSIC_FORMAT_WAV;
		break;
	case AXIS_MUSIC_CODEC_LOSSLESS:
		format = AXIS_MUSIC_FORMAT_LOSSLESS;
		said = "lossless of a codec the name does not state, settled from its files at import";
		break;
	case AXIS_MUSIC_CODEC_MP3:
		format = mp3_of(name, category, &said);
		break;
	case AXIS_MUSIC_CODEC_AAC:
		format = name->bitrate == 0 || name->bitrate >= 256 ? AXIS_MUSIC_FORMAT_AAC : AXIS_MUSIC_FORMAT_OTHER;
		break;
	case AXIS_MUSIC_CODEC_OPUS:
		format = AXIS_MUSIC_FORMAT_OPUS;
		break;
	case AXIS_MUSIC_CODEC_VORBIS:
		format = AXIS_MUSIC_FORMAT_VORBIS;
		break;
	case AXIS_MUSIC_CODEC_WMA:
		format = AXIS_MUSIC_FORMAT_OTHER;
		break;
	default:
		/* No codec: by the scene's rule, or WEB's, with the category. */
		if (name->scene || name->source == AXIS_MUSIC_SOURCE_WEB)
			format = by_category(name, category, &said);
		break;
	}
	if (how != NULL)
		*how = said;
	return format;
}

gchar *
axis_music_format_stated(const AxisReleaseMusic *name)
{
	const gchar *codec;

	if (name == NULL || name->refused != NULL || name->codec == AXIS_MUSIC_CODEC_NONE)
		return g_strdup("no format stated");
	switch (name->codec) {
	case AXIS_MUSIC_CODEC_MP3:
		codec = "MP3";
		break;
	case AXIS_MUSIC_CODEC_AAC:
		codec = "AAC";
		break;
	case AXIS_MUSIC_CODEC_WMA:
		codec = "WMA";
		break;
	default:
		return g_strdup(axis_music_format_label(axis_music_format_of(name, AXIS_MUSIC_CATEGORY_ANY, NULL)));
	}
	if (name->lame >= 0)
		return g_strdup_printf("%s V%d", codec, name->lame);
	if (name->bitrate > 0)
		return g_strdup_printf("%s at %d kbit/s", codec, name->bitrate);
	return g_strdup(codec);
}

/* ── What a profile keeps ───────────────────────────────────────── */

static const gchar *const keep_names[AXIS_MUSIC_N_KEEPS] = {
	"fetched", "MP3 V0", "MP3 320", "Opus 128", "FLAC 16-bit"
};

static const gchar *const keep_labels[AXIS_MUSIC_N_KEEPS] = {
	"As fetched", "Converted to MP3 V0", "Converted to MP3 at 320 kbit/s", "Converted to Opus at 128 kbit/s",
	"Converted to FLAC at 16 bits"
};

/* What each is converted to, in a sentence. */
static const gchar *const keep_targets[AXIS_MUSIC_N_KEEPS] = {
	"", "MP3 V0", "MP3 at 320 kbit/s", "Opus at 128 kbit/s", "FLAC at 16 bits"
};

const gchar *
axis_music_keep_name(AxisMusicKeep keep)
{
	return (guint)keep < AXIS_MUSIC_N_KEEPS ? keep_names[keep] : keep_names[0];
}

const gchar *
axis_music_keep_label(AxisMusicKeep keep)
{
	return (guint)keep < AXIS_MUSIC_N_KEEPS ? keep_labels[keep] : keep_labels[0];
}

gboolean
axis_music_keep_from_name(
	const gchar   *name,
	AxisMusicKeep *keep
){
	guint i;

	for (i = 0; name != NULL && i < AXIS_MUSIC_N_KEEPS; i++) {
		if (strcmp(name, keep_names[i]) == 0) {
			if (keep != NULL)
				*keep = (AxisMusicKeep)i;
			return TRUE;
		}
	}
	return FALSE;
}

gboolean
axis_music_keep_valid(
	AxisMusicFormat format,
	AxisMusicKeep   keep
){
	if (keep == AXIS_MUSIC_KEEP_FETCHED)
		return TRUE;
	if (!axis_music_format_lossless(format))
		return FALSE;
	if (keep == AXIS_MUSIC_KEEP_FLAC_16)
		return format == AXIS_MUSIC_FORMAT_FLAC_24 || format == AXIS_MUSIC_FORMAT_ALAC_24;
	return (guint)keep < AXIS_MUSIC_N_KEEPS;
}

/* ── A profile's rules ──────────────────────────────────────────── */

gboolean
axis_music_rules_read(
	const GPtrArray  *formats,
	const GPtrArray  *kept_as,
	guint             preferred,
	gint              wait_days,
	AxisMusicRules   *rules,
	gchar           **problem
){
	guint i;
	guint k;

	memset(rules->formats, 0, sizeof(rules->formats));
	memset(rules->keep, 0, sizeof(rules->keep));
	rules->n_formats = 0;
	rules->preferred = 0;
	rules->wait_days = 0;
	if (formats == NULL || formats->len == 0 || formats->len > AXIS_MUSIC_MAX_FORMATS) {
		if (problem != NULL)
			*problem = g_strdup("it has no format, or more than 16");
		return FALSE;
	}
	if (kept_as != NULL && kept_as->len != formats->len) {
		if (problem != NULL)
			*problem = g_strdup("it does not say what each format is kept as");
		return FALSE;
	}
	for (i = 0; i < formats->len; i++) {
		const gchar *word = g_ptr_array_index(formats, i);
		AxisMusicFormat format;
		AxisMusicKeep keep = AXIS_MUSIC_KEEP_FETCHED;

		if (!axis_music_format_from_name(word, TRUE, &format)) {
			if (problem != NULL)
				*problem = g_strdup_printf("\"%s\" is not a format", word != NULL ? word : "");
			return FALSE;
		}
		for (k = 0; k < i; k++) {
			if (rules->formats[k] == format) {
				if (problem != NULL)
					*problem = g_strdup_printf("%s is named twice", axis_music_format_name(format));
				return FALSE;
			}
		}
		if (kept_as != NULL && (!axis_music_keep_from_name(g_ptr_array_index(kept_as, i), &keep) ||
		    !axis_music_keep_valid(format, keep))) {
			if (problem != NULL)
				*problem = g_strdup_printf("%s cannot be kept as it says", axis_music_format_name(format));
			return FALSE;
		}
		rules->formats[i] = format;
		rules->keep[i] = keep;
	}
	if (preferred < 1 || preferred > formats->len || wait_days < 0 || wait_days > 365) {
		if (problem != NULL)
			*problem = g_strdup("its preferred formats or its wait are out of range");
		return FALSE;
	}
	rules->n_formats = formats->len;
	rules->preferred = preferred;
	rules->wait_days = wait_days;
	return TRUE;
}

gint
axis_music_rules_place(
	const AxisMusicRules *rules,
	AxisMusicFormat       format
){
	gint found = -1;
	guint i;

	if (format == AXIS_MUSIC_FORMAT_NONE || format == AXIS_MUSIC_FORMAT_OTHER)
		return -1;
	for (i = 0; i < rules->n_formats; i++) {
		if (format == AXIS_MUSIC_FORMAT_LOSSLESS) {
			if (axis_music_format_lossless(rules->formats[i]))
				found = (gint)i;
		} else if (format == AXIS_MUSIC_FORMAT_MP3) {
			if (axis_music_format_mp3(rules->formats[i]))
				found = (gint)i;
		} else if (rules->formats[i] == format) {
			return (gint)i;
		}
	}
	return found;
}

gchar *
axis_music_rules_formats_text(
	const AxisMusicRules *rules,
	guint                 from,
	guint                 to
){
	GString *text = g_string_new(NULL);
	guint i;

	for (i = from; i < to && i < rules->n_formats; i++)
		g_string_append_printf(text, "%s%s", i > from ? ", " : "", axis_music_format_name(rules->formats[i]));
	return g_string_free(text, FALSE);
}

void
axis_music_format_rates(
	AxisMusicFormat  format,
	gint             depth,
	gint            *floor_kbps,
	gint            *ceiling_kbps
){
	/* The floors of design.md section 4; the tops: CD audio (16 bits, 44.1
	 * kHz, two channels) for a lossless format at 16 bits, 24 bits at 192
	 * kHz for one whose depth is not known, and each lossy format's highest
	 * rate. */
	gint low = 64;
	gint top = 9216;

	switch (format) {
	case AXIS_MUSIC_FORMAT_FLAC:
	case AXIS_MUSIC_FORMAT_ALAC:
		low = 300;
		top = depth == 16 ? 1411 : 9216;
		break;
	case AXIS_MUSIC_FORMAT_FLAC_24:
	case AXIS_MUSIC_FORMAT_ALAC_24:
	case AXIS_MUSIC_FORMAT_WAVPACK:
	case AXIS_MUSIC_FORMAT_APE:
	case AXIS_MUSIC_FORMAT_WAV:
	case AXIS_MUSIC_FORMAT_LOSSLESS:
		low = 300;
		top = depth == 16 ? 1411 : 9216;
		break;
	case AXIS_MUSIC_FORMAT_MP3_320:
		low = 280;
		top = 320;
		break;
	case AXIS_MUSIC_FORMAT_MP3_V0:
		low = 180;
		top = 320;
		break;
	case AXIS_MUSIC_FORMAT_MP3_V2:
		low = 140;
		top = 320;
		break;
	case AXIS_MUSIC_FORMAT_MP3_256:
		low = 230;
		top = 256;
		break;
	case AXIS_MUSIC_FORMAT_MP3_192:
		low = 170;
		top = 192;
		break;
	case AXIS_MUSIC_FORMAT_MP3:
		low = 100;
		top = 320;
		break;
	case AXIS_MUSIC_FORMAT_AAC:
		low = 150;
		top = 512;
		break;
	case AXIS_MUSIC_FORMAT_OPUS:
		low = 48;
		top = 512;
		break;
	case AXIS_MUSIC_FORMAT_VORBIS:
		low = 64;
		top = 500;
		break;
	default:
		break;
	}
	if (floor_kbps != NULL)
		*floor_kbps = low;
	if (ceiling_kbps != NULL)
		*ceiling_kbps = 3 * top;
}

/* ── What an administrator may change ───────────────────────────── */

gboolean
axis_music_refused_words_read(
	const gchar  *text,
	GPtrArray   **words,
	gchar       **problem
){
	g_autoptr(GPtrArray) out = g_ptr_array_new_with_free_func(g_free);
	g_auto(GStrv) lines = NULL;
	const gchar *p;
	guint i;

	*words = NULL;
	if (text == NULL)
		text = "";
	if (strlen(text) > 16384 || !g_utf8_validate(text, -1, NULL)) {
		if (problem != NULL)
			*problem = g_strdup("the words are not text");
		return FALSE;
	}
	for (p = text; *p != '\0'; p = g_utf8_next_char(p)) {
		gunichar c = g_utf8_get_char(p);

		if (c != '\n' && c != '\r' && g_unichar_iscntrl(c)) {
			if (problem != NULL)
				*problem = g_strdup("the words hold a character that is not text, such as a tab");
			return FALSE;
		}
	}
	lines = g_strsplit_set(text, "\r\n", -1);
	for (i = 0; lines[i] != NULL; i++) {
		gchar *word = g_strstrip(lines[i]);
		gboolean again = FALSE;
		guint k;

		if (word[0] == '\0')
			continue;
		if (g_utf8_strlen(word, -1) > AXIS_MUSIC_MAX_REFUSED_WORD_CHARS) {
			if (problem != NULL)
				*problem = g_strdup_printf("a word is longer than %d characters", AXIS_MUSIC_MAX_REFUSED_WORD_CHARS);
			return FALSE;
		}
		for (k = 0; k < out->len && !again; k++) {
			g_autofree gchar *a = g_utf8_casefold(word, -1);
			g_autofree gchar *b = g_utf8_casefold(g_ptr_array_index(out, k), -1);

			again = strcmp(a, b) == 0;
		}
		if (again)
			continue;
		if (out->len == AXIS_MUSIC_MAX_REFUSED_WORDS) {
			if (problem != NULL)
				*problem = g_strdup_printf("there are more than %d words", AXIS_MUSIC_MAX_REFUSED_WORDS);
			return FALSE;
		}
		g_ptr_array_add(out, g_strdup(word));
	}
	*words = g_steal_pointer(&out);
	return TRUE;
}

gboolean
axis_music_kept_converts(const GPtrArray *kept_as)
{
	guint i;

	for (i = 0; kept_as != NULL && i < kept_as->len; i++) {
		if (g_strcmp0(g_ptr_array_index(kept_as, i), axis_music_keep_name(AXIS_MUSIC_KEEP_FETCHED)) != 0)
			return TRUE;
	}
	return FALSE;
}

gchar *
axis_music_kept_text(
	const GPtrArray *formats,
	const GPtrArray *kept_as
){
	GString *text;
	guint fetched = 0;
	guint keep;
	guint i;

	if (!axis_music_kept_converts(kept_as) || formats == NULL || kept_as->len != formats->len)
		return g_strdup("As fetched");
	for (i = 0; i < kept_as->len; i++)
		fetched += g_strcmp0(g_ptr_array_index(kept_as, i), keep_names[AXIS_MUSIC_KEEP_FETCHED]) == 0 ? 1 : 0;
	text = g_string_new(NULL);
	for (keep = AXIS_MUSIC_KEEP_FETCHED + 1; keep < AXIS_MUSIC_N_KEEPS; keep++) {
		g_autoptr(GPtrArray) names = g_ptr_array_new();

		for (i = 0; i < kept_as->len; i++) {
			if (g_strcmp0(g_ptr_array_index(kept_as, i), keep_names[keep]) == 0)
				g_ptr_array_add(names, g_ptr_array_index(formats, i));
		}
		if (names->len == 0)
			continue;
		if (text->len > 0)
			g_string_append(text, "; ");
		for (i = 0; i < names->len; i++)
			g_string_append_printf(text, "%s%s", i == 0 ? "" : i + 1 == names->len ? " and " : ", ",
				(const gchar *)g_ptr_array_index(names, i));
		g_string_append_printf(text, " %s converted to %s at import", names->len == 1 ? "is" : "are",
			keep_targets[keep]);
	}
	if (fetched > 0)
		g_string_append(text, "; the others are kept as fetched");
	return g_string_free(text, FALSE);
}

gint
axis_music_formats_floor(
	const AxisMusicFormat *formats,
	guint                  n,
	AxisMusicFormat        format
){
	gint lowest = 0;
	guint i;

	for (i = 0; i < n; i++) {
		gint floor_kbps = 0;

		if (formats[i] != format && !(axis_music_format_mp3(formats[i]) && axis_music_format_mp3(format)))
			continue;
		axis_music_format_rates(formats[i], 0, &floor_kbps, NULL);
		lowest = lowest == 0 ? floor_kbps : MIN(lowest, floor_kbps);
	}
	return lowest;
}

gboolean
axis_music_format_less(
	AxisMusicFormat is,
	AxisMusicFormat than
){
	/* (MP3 320, V0 and the rest are in the order of their rates.) */
	if (axis_music_format_mp3(is) && axis_music_format_mp3(than))
		return is > than;
	if (is == AXIS_MUSIC_FORMAT_FLAC)
		return than == AXIS_MUSIC_FORMAT_FLAC_24;
	if (is == AXIS_MUSIC_FORMAT_ALAC)
		return than == AXIS_MUSIC_FORMAT_ALAC_24;
	return is == AXIS_MUSIC_FORMAT_AAC && axis_music_format_lossless(than);
}

gchar *
axis_music_format_key(AxisMusicFormat format)
{
	gchar *key = g_ascii_strdown(format == AXIS_MUSIC_FORMAT_NONE ? "none" : axis_music_format_name(format), -1);
	gchar *p;

	for (p = key; *p != '\0'; p++) {
		if (!g_ascii_isalnum(*p))
			*p = '_';
	}
	return key;
}

AxisMusicFormat
axis_music_format_from_key(const gchar *key)
{
	guint i;

	for (i = AXIS_MUSIC_FORMAT_NONE + 1; key != NULL && i < AXIS_MUSIC_N_FORMATS; i++) {
		g_autofree gchar *own = axis_music_format_key((AxisMusicFormat)i);

		if (strcmp(own, key) == 0)
			return (AxisMusicFormat)i;
	}
	return AXIS_MUSIC_FORMAT_NONE;
}
