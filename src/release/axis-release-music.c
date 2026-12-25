/*
 * axis-release-music.c - the reader of a music release's name
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * In order: the name is checked (at most AXIS_RELEASE_NAME_MAX bytes of
 * valid UTF-8 without a control character); an archive's or a container's
 * extension is taken off; a name without spaces is read as a scene name
 * (Artist-Album-MARKS-GROUP, underscores for spaces, a field of marks after
 * the first two) or as a dotted name (The.Artist.Album.2019.FLAC-GRP);
 * otherwise what is in brackets is read as marks or reported as not
 * understood, and the parts between " - " are the artist, the album, and
 * parts of marks ("- 2019, FLAC, lossless"); the marks at the end of the
 * album are read off (never all of it), and a last word "EP" is read as the
 * mark with the title kept whole beside it.  A discography and an image with
 * a cue sheet are looked for in the whole name.  Each step is linear in the
 * name.
 *
 * Which words are marks depends on where they stand: a field of a scene
 * name, a word in brackets, or a word at the end of an album outside them.
 * A word that is a mark of a kind ("Live", "Single", "Demo") is read as one
 * only in a scene field or in brackets, never at the end of a title, so that
 * "Copperfen Nights Live" stays an album of that title.
 */

#include "release/axis-release-music.h"
#include "release/axis-release.h"
#include "release/axis-release-private.h"

#include <string.h>

/* At most this many words not understood are kept. */
#define MAX_UNKNOWN 16

/* At most this many fields of a scene name are read. */
#define MAX_FIELDS 64

/* ── Names of the values ────────────────────────────────────────── */

static const gchar *const codec_names[AXIS_MUSIC_N_CODECS] = {
	"", "flac", "alac", "ape", "wavpack", "wav", "mp3", "aac", "opus", "vorbis", "wma", "lossless"
};

static const gchar *const source_names[AXIS_MUSIC_N_SOURCES] = {
	"", "CD", "CDS", "CDM", "CDEP", "WEB", "VINYL", "LP", "VLS", "TAPE", "DVD", "DVDA", "SACD", "BLURAY", "HDDVD",
	"FM", "SAT", "CABLE", "DAB", "SBD", "AUD", "LINE"
};

static const gchar *const mark_names[] = {
	"single", "ep", "ost", "live", "bootleg", "va", "remastered", "reissue", "deluxe", "discography", "demo", "remix",
	"edition"
};

const gchar *
axis_music_codec_name(AxisMusicCodec codec)
{
	return (guint)codec < AXIS_MUSIC_N_CODECS ? codec_names[codec] : "";
}

gboolean
axis_music_codec_lossless(AxisMusicCodec codec)
{
	switch (codec) {
	case AXIS_MUSIC_CODEC_FLAC:
	case AXIS_MUSIC_CODEC_ALAC:
	case AXIS_MUSIC_CODEC_APE:
	case AXIS_MUSIC_CODEC_WAVPACK:
	case AXIS_MUSIC_CODEC_WAV:
	case AXIS_MUSIC_CODEC_LOSSLESS:
		return TRUE;
	default:
		return FALSE;
	}
}

const gchar *
axis_music_source_name(AxisMusicSource source)
{
	return (guint)source < AXIS_MUSIC_N_SOURCES ? source_names[source] : "";
}

gboolean
axis_music_source_live(AxisMusicSource source)
{
	return source >= AXIS_MUSIC_SOURCE_FM && source <= AXIS_MUSIC_SOURCE_LINE;
}

const gchar *
axis_music_mark_name(AxisMusicMark mark)
{
	guint i;

	for (i = 0; i < G_N_ELEMENTS(mark_names); i++) {
		if ((guint)mark == (1u << i))
			return mark_names[i];
	}
	return "";
}

void
axis_release_music_free(AxisReleaseMusic *music)
{
	if (music == NULL)
		return;
	g_free(music->artist);
	g_free(music->album);
	g_free(music->album_whole);
	g_free(music->title_tail);
	g_free(music->edition);
	g_free(music->date);
	g_free(music->catalogue);
	g_free(music->fix);
	g_free(music->language);
	g_free(music->group);
	g_clear_pointer(&music->unknown, g_ptr_array_unref);
	g_free(music);
}

/* ── The patterns ───────────────────────────────────────────────── */

typedef struct
{
	GRegex *edition;
	GRegex *deluxe;
	GRegex *remaster;
	GRegex *reissue;
	GRegex *soundtrack;
	GRegex *remix;
	GRegex *discs;
	GRegex *discography;
	GRegex *image_cue;
} Patterns;

static gpointer
patterns_new(gpointer unused)
{
	Patterns *p = g_new0(Patterns, 1);
	GRegexCompileFlags flags = G_REGEX_CASELESS | G_REGEX_OPTIMIZE;

	/* An edition's note, as a whole: "Deluxe Edition", "2019 Remaster",
	 * "Remastered 2009", "30th Anniversary Edition", "Bonus Track
	 * Version", "Super Deluxe". */
	p->edition = g_regex_new("^(?:(?:\\d{4}|\\d{1,3}(?:st|nd|rd|th))\\s+)?(?:super\\s+)?(?:deluxe|expanded|special|"
		"anniversary|collector'?s|limited|bonus\\s+tracks?|remaster(?:ed)?|digitally\\s+remastered|re-?issue[ds]?|"
		"remixed\\s+(?:and|&)\\s+remastered)(?:\\s+(?:anniversary\\s+|deluxe\\s+)?(?:edition|version|reissue|"
		"remaster(?:ed)?))?(?:\\s+\\d{4})?$", flags, 0, NULL);
	p->deluxe = g_regex_new("deluxe|expanded|special|anniversary|collector|limited|bonus", flags, 0, NULL);
	p->remaster = g_regex_new("remaster", flags, 0, NULL);
	p->reissue = g_regex_new("re-?issue", flags, 0, NULL);
	p->soundtrack = g_regex_new("^(?:the\\s+)?(?:original\\s+)?(?:motion\\s+picture\\s+|film\\s+|game\\s+|video\\s+game\\s+|"
		"tv\\s+|television\\s+|series\\s+)?(?:soundtrack|score|ost)(?:\\s+recording)?$", flags, 0, NULL);
	p->remix = g_regex_new("^(?:the\\s+)?(?:remix(?:es|ed)?|remixed|mixes)$", flags, 0, NULL);
	p->discs = g_regex_new("^(\\d{1,2})\\s*x?\\s*(cds?|discs?|lps?|dvds?)$", flags, 0, NULL);
	/* (Not \\b: an underscore is a character of a word to it, and stands
	 * for a space in a scene name.) */
	p->discography = g_regex_new("(?<![a-z0-9])(?:discography|discografia|discographie|discografie)(?![a-z0-9])",
		flags, 0, NULL);
	p->image_cue = g_regex_new("(?<![a-z0-9])(?:image|img)\\s*\\+\\s*\\.?cue(?![a-z0-9])|"
		"(?<![a-z0-9])cue\\s*\\+\\s*(?:image|img)(?![a-z0-9])", flags, 0, NULL);
	return p;
}

static const Patterns *
patterns(void)
{
	static GOnce once = G_ONCE_INIT;

	return g_once(&once, patterns_new, NULL);
}

/* ── Small pieces ───────────────────────────────────────────────── */

/* @text with runs of spaces made one, without spaces or the separators
 * " -,:;" at either end; %NULL when nothing is left. */
static gchar *
tidy(
	const gchar *text,
	gsize        length
){
	GString *out = g_string_sized_new(length + 1);
	gboolean space = FALSE;
	gsize i;

	for (i = 0; i < length; i++) {
		gchar c = text[i];

		if (c == ' ' || c == '\t') {
			space = out->len > 0;
			continue;
		}
		if (space)
			g_string_append_c(out, ' ');
		space = FALSE;
		g_string_append_c(out, c);
	}
	while (out->len > 0 && strchr(" -,:;", out->str[out->len - 1]) != NULL)
		g_string_truncate(out, out->len - 1);
	while (out->len > 0 && strchr(" -,:;", out->str[0]) != NULL)
		g_string_erase(out, 0, 1);
	if (out->len == 0) {
		g_string_free(out, TRUE);
		return NULL;
	}
	return g_string_free(out, FALSE);
}

static gboolean
word_is(
	const gchar *word,
	gsize        length,
	const gchar *what
){
	return strlen(what) == length && g_ascii_strncasecmp(word, what, length) == 0;
}

/* The value of @length digits at @word, -1 when they are not all digits (or
 * there are none, or more than 4). */
static gint
digits_value(
	const gchar *word,
	gsize        length
){
	gint value = 0;
	gsize i;

	if (length == 0 || length > 4)
		return -1;
	for (i = 0; i < length; i++) {
		if (!g_ascii_isdigit(word[i]))
			return -1;
		value = value * 10 + (word[i] - '0');
	}
	return value;
}

static gboolean
is_year(
	const gchar *word,
	gsize        length
){
	gint value = length == 4 ? digits_value(word, length) : -1;

	return value >= 1900 && value <= 2100;
}

static void
add_unknown(
	AxisReleaseMusic *music,
	const gchar      *text,
	gsize             length
){
	gchar *words = tidy(text, length);

	if (words != NULL && music->unknown->len < MAX_UNKNOWN)
		g_ptr_array_add(music->unknown, words);
	else
		g_free(words);
}

static void
set_codec(
	AxisReleaseMusic *music,
	AxisMusicCodec    codec
){
	/* The first codec named is the one; "lossless" beside a codec says no
	 * more than the codec does. */
	if (music->codec == AXIS_MUSIC_CODEC_NONE || music->codec == AXIS_MUSIC_CODEC_LOSSLESS)
		music->codec = codec;
}

/* A sample rate in kHz as a name writes it ("44", "44.1", "96"): in Hz, 0
 * for anything else. */
static gint
rate_of(
	const gchar *text,
	gsize        length
){
	static const struct { const gchar *word; gint hz; } rates[] = {
		{ "44", 44100 }, { "44.1", 44100 }, { "48", 48000 }, { "88", 88200 }, { "88.2", 88200 }, { "96", 96000 },
		{ "176", 176400 }, { "176.4", 176400 }, { "192", 192000 }, { "352", 352800 }, { "352.8", 352800 },
		{ "384", 384000 }
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(rates); i++) {
		if (word_is(text, length, rates[i].word))
			return rates[i].hz;
	}
	return 0;
}

/* Whether @word ends with @suffix (any case): the length before it in
 * *@stem. */
static gboolean
ends_with(
	const gchar *word,
	gsize        length,
	const gchar *suffix,
	gsize       *stem
){
	gsize n = strlen(suffix);

	if (length <= n || g_ascii_strncasecmp(word + length - n, suffix, n) != 0)
		return FALSE;
	*stem = length - n;
	return TRUE;
}

/*
 * A bit depth, a sample rate or both: "16BIT", "24bit", "24-bit", "96KHZ",
 * "44.1kHz", "24-96", "24/192", "24bit-96khz"; a depth alone ("24") only
 * when @bare.  Applied when @apply.
 */
static gboolean
depth_rate_word(
	AxisReleaseMusic *music,
	const gchar      *word,
	gsize             length,
	gboolean          bare,
	gboolean          apply
){
	gsize stem = 0;
	gint depth = 0;
	gint rate = 0;
	const gchar *sep;

	if (ends_with(word, length, "khz", &stem)) {
		/* "96KHZ", or "24bit-96khz". */
		sep = NULL;
		{
			gsize i;

			for (i = 0; i < stem; i++) {
				if (word[i] == '-' || word[i] == '/')
					sep = word + i;
			}
		}
		if (sep == NULL) {
			rate = rate_of(word, stem);
			if (rate == 0)
				return FALSE;
		} else {
			if (!depth_rate_word(music, word, (gsize)(sep - word), TRUE, FALSE))
				return FALSE;
			rate = rate_of(sep + 1, stem - (gsize)(sep + 1 - word));
			if (rate == 0)
				return FALSE;
			if (apply)
				depth_rate_word(music, word, (gsize)(sep - word), TRUE, TRUE);
		}
		if (apply && music->sample_rate == 0)
			music->sample_rate = rate;
		return TRUE;
	}
	sep = memchr(word, '-', length);
	if (sep == NULL)
		sep = memchr(word, '/', length);
	if (sep != NULL) {
		/* "24-96", "24/192", "24bit-96", "16-bit". */
		gsize head = (gsize)(sep - word);
		const gchar *tail = sep + 1;
		gsize tail_length = length - head - 1;

		if (word_is(tail, tail_length, "bit")) {
			depth = digits_value(word, head);
		} else {
			if (ends_with(word, head, "bit", &stem))
				depth = digits_value(word, stem);
			else
				depth = digits_value(word, head);
			rate = rate_of(tail, tail_length);
			if (rate == 0)
				return FALSE;
		}
	} else if (ends_with(word, length, "bits", &stem) || ends_with(word, length, "bit", &stem)) {
		depth = digits_value(word, stem);
	} else if (bare) {
		depth = digits_value(word, length);
	} else {
		return FALSE;
	}
	if (depth != 16 && depth != 24 && depth != 32)
		return FALSE;
	if (apply) {
		if (music->bit_depth == 0)
			music->bit_depth = depth;
		if (rate != 0 && music->sample_rate == 0)
			music->sample_rate = rate;
	}
	return TRUE;
}

/* A bitrate: "320kbps", "256k", "192kbit"; a bare number ("320") only when
 * @bare.  In kbit/s, 0 for none. */
static gint
bitrate_word(
	const gchar *word,
	gsize        length,
	gboolean     bare
){
	static const gchar *const units[] = { "kbit/s", "kbits", "kbit", "kbps", "kb/s", "kbs", "kb", "k" };
	gsize stem = length;
	gboolean unit = FALSE;
	gint value;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(units) && !unit; i++)
		unit = ends_with(word, length, units[i], &stem);
	if (!unit && !bare)
		return 0;
	if (!unit)
		stem = length;
	value = digits_value(word, stem);
	return value >= 32 && value <= 512 ? value : 0;
}

/* A source's word: its AxisMusicSource, NONE for anything else. */
static AxisMusicSource
source_word(
	const gchar *word,
	gsize        length
){
	guint i;

	for (i = 1; i < AXIS_MUSIC_N_SOURCES; i++) {
		if (word_is(word, length, source_names[i]))
			return (AxisMusicSource)i;
	}
	if (word_is(word, length, "cassette"))
		return AXIS_MUSIC_SOURCE_TAPE;
	if (word_is(word, length, "blu-ray"))
		return AXIS_MUSIC_SOURCE_BLURAY;
	return AXIS_MUSIC_SOURCE_NONE;
}

static void
set_source(
	AxisReleaseMusic *music,
	AxisMusicSource   source
){
	if (music->source == AXIS_MUSIC_SOURCE_NONE)
		music->source = source;
	/* A single's source says that it is a single, and a live source that
	 * it is a live recording. */
	if (source == AXIS_MUSIC_SOURCE_CDS || source == AXIS_MUSIC_SOURCE_CDM || source == AXIS_MUSIC_SOURCE_CDEP ||
	    source == AXIS_MUSIC_SOURCE_VLS)
		music->marks |= AXIS_MUSIC_MARK_SINGLE;
	if (axis_music_source_live(source))
		music->marks |= AXIS_MUSIC_MARK_LIVE;
}

/* A codec's word: its AxisMusicCodec, NONE for anything else. */
static AxisMusicCodec
codec_word(
	const gchar *word,
	gsize        length
){
	if (word_is(word, length, "flac"))
		return AXIS_MUSIC_CODEC_FLAC;
	if (word_is(word, length, "alac"))
		return AXIS_MUSIC_CODEC_ALAC;
	if (word_is(word, length, "ape") || word_is(word, length, "monkey's"))
		return AXIS_MUSIC_CODEC_APE;
	if (word_is(word, length, "wavpack") || word_is(word, length, "wv"))
		return AXIS_MUSIC_CODEC_WAVPACK;
	if (word_is(word, length, "wav"))
		return AXIS_MUSIC_CODEC_WAV;
	if (word_is(word, length, "mp3"))
		return AXIS_MUSIC_CODEC_MP3;
	if (word_is(word, length, "aac"))
		return AXIS_MUSIC_CODEC_AAC;
	if (word_is(word, length, "opus"))
		return AXIS_MUSIC_CODEC_OPUS;
	if (word_is(word, length, "vorbis") || word_is(word, length, "ogg"))
		return AXIS_MUSIC_CODEC_VORBIS;
	if (word_is(word, length, "wma"))
		return AXIS_MUSIC_CODEC_WMA;
	if (word_is(word, length, "lossless"))
		return AXIS_MUSIC_CODEC_LOSSLESS;
	return AXIS_MUSIC_CODEC_NONE;
}

/* A number of discs and its medium: "2CD", "2xLP", "3DVD", "2discs". */
static gboolean
discs_word(
	AxisReleaseMusic *music,
	const gchar      *word,
	gsize             length,
	gboolean          apply
){
	static const struct { const gchar *word; AxisMusicSource source; } media[] = {
		{ "cd", AXIS_MUSIC_SOURCE_CD }, { "cds", AXIS_MUSIC_SOURCE_CD }, { "lp", AXIS_MUSIC_SOURCE_LP },
		{ "lps", AXIS_MUSIC_SOURCE_LP }, { "dvd", AXIS_MUSIC_SOURCE_DVD }, { "disc", AXIS_MUSIC_SOURCE_NONE },
		{ "discs", AXIS_MUSIC_SOURCE_NONE }
	};
	gsize n = 0;
	gint count;
	gsize rest;
	guint i;

	while (n < length && n < 2 && g_ascii_isdigit(word[n]))
		n++;
	if (n == 0)
		return FALSE;
	count = digits_value(word, n);
	rest = n;
	if (rest < length && (word[rest] == 'x' || word[rest] == 'X'))
		rest++;
	for (i = 0; i < G_N_ELEMENTS(media); i++) {
		if (!word_is(word + rest, length - rest, media[i].word))
			continue;
		if (count < 2 || count > 50)
			return FALSE;
		if (apply) {
			if (music->discs == 0)
				music->discs = count;
			if (media[i].source != AXIS_MUSIC_SOURCE_NONE)
				set_source(music, media[i].source);
		}
		return TRUE;
	}
	return FALSE;
}

/* A range of years ("2009-2021"), or a date ("2018-06-14"). */
static gboolean
years_word(
	AxisReleaseMusic *music,
	const gchar      *word,
	gsize             length,
	gboolean          apply
){
	gint month;
	gint day;

	if (length == 9 && word[4] == '-' && is_year(word, 4) && is_year(word + 5, 4)) {
		gint first = digits_value(word, 4);
		gint last = digits_value(word + 5, 4);

		if (last < first)
			return FALSE;
		if (apply && music->year == 0) {
			music->year = first;
			music->year_last = last;
		}
		return TRUE;
	}
	if (length == 10 && word[4] == '-' && word[7] == '-' && is_year(word, 4)) {
		month = digits_value(word + 5, 2);
		day = digits_value(word + 8, 2);
		if (month < 1 || month > 12 || day < 1 || day > 31)
			return FALSE;
		if (apply && music->date == NULL) {
			music->date = g_strndup(word, 10);
			if (music->year == 0)
				music->year = digits_value(word, 4);
		}
		return TRUE;
	}
	return FALSE;
}

/* A fix of a scene release. */
static gboolean
fix_word(
	const gchar *word,
	gsize        length
){
	static const gchar *const fixes[] = { "dirfix", "nfofix", "sfvfix", "tagfix", "proper", "repack", "rerip" };
	guint i;

	for (i = 0; i < G_N_ELEMENTS(fixes); i++) {
		if (word_is(word, length, fixes[i]))
			return TRUE;
	}
	return FALSE;
}

/* A catalogue number: letters then digits, in capitals ("PLC042",
 * "PLC-042"). */
static gboolean
catalogue_word(
	const gchar *word,
	gsize        length
){
	gsize letters = 0;
	gsize digits = 0;
	gsize i = 0;

	while (i < length && g_ascii_isupper(word[i])) {
		letters++;
		i++;
	}
	if (i < length && (word[i] == '-' || word[i] == ' '))
		i++;
	while (i < length && g_ascii_isdigit(word[i])) {
		digits++;
		i++;
	}
	while (i < length && i - letters - digits <= 3 && g_ascii_isupper(word[i]))
		i++;
	return i == length && letters >= 2 && letters <= 8 && digits >= 2 && digits <= 8;
}

/* Where a word stands, for what it may mean. */
typedef enum
{
	AT_FIELD,	/* a field of a scene name */
	AT_BRACKET,	/* a word in brackets */
	AT_END		/* a word at the end of an album, outside brackets */
} Place;

/*
 * Whether one word is a mark, and if so, applies it when @apply: a codec, a
 * bitrate or a LAME quality, a depth and a rate, a year, a range of years or
 * a date, a number of discs, a source, a fix; where @place allows it, a mark
 * of a kind, a language and the words of units that say nothing alone.
 */
static gboolean
mark_word(
	AxisReleaseMusic *music,
	const gchar      *word,
	gsize             length,
	Place             place,
	gboolean          apply
){
	AxisMusicCodec codec;
	AxisMusicSource source;
	gint bitrate;

	/* ".cue" of "image+.cue". */
	while (length > 0 && word[0] == '.') {
		word++;
		length--;
	}
	if (length == 0)
		return TRUE;
	codec = codec_word(word, length);
	if (codec != AXIS_MUSIC_CODEC_NONE) {
		if (apply)
			set_codec(music, codec);
		return TRUE;
	}
	if (length == 2 && (word[0] == 'v' || word[0] == 'V') && g_ascii_isdigit(word[1])) {
		if (apply && music->lame < 0)
			music->lame = word[1] - '0';
		return TRUE;
	}
	if (word_is(word, length, "vbr") || word_is(word, length, "cbr") || word_is(word, length, "lame"))
		return TRUE;
	if (is_year(word, length)) {
		if (apply && music->year == 0)
			music->year = digits_value(word, length);
		return TRUE;
	}
	if (years_word(music, word, length, apply))
		return TRUE;
	if (depth_rate_word(music, word, length, place == AT_BRACKET, apply))
		return TRUE;
	bitrate = bitrate_word(word, length, place == AT_BRACKET);
	if (bitrate > 0) {
		if (apply && music->bitrate == 0)
			music->bitrate = bitrate;
		return TRUE;
	}
	if (discs_word(music, word, length, apply))
		return TRUE;
	source = source_word(word, length);
	/* At the end of a title, only the sources that are no common words. */
	if (source != AXIS_MUSIC_SOURCE_NONE && (place != AT_END || source == AXIS_MUSIC_SOURCE_CD ||
	    source == AXIS_MUSIC_SOURCE_WEB || source == AXIS_MUSIC_SOURCE_VINYL || source == AXIS_MUSIC_SOURCE_SACD)) {
		if (apply)
			set_source(music, source);
		return TRUE;
	}
	if (fix_word(word, length)) {
		if (apply && music->fix == NULL)
			music->fix = g_ascii_strup(word, (gssize)length);
		return TRUE;
	}
	if (place == AT_END)
		return FALSE;
	if (place == AT_BRACKET && catalogue_word(word, length)) {
		if (apply && music->catalogue == NULL)
			music->catalogue = g_strndup(word, length);
		return TRUE;
	}
	/* The marks of a kind, in a field or in brackets. */
	if (word_is(word, length, "single")) {
		if (apply)
			music->marks |= AXIS_MUSIC_MARK_SINGLE;
		return TRUE;
	}
	if (word_is(word, length, "ep")) {
		if (apply)
			music->marks |= AXIS_MUSIC_MARK_EP;
		return TRUE;
	}
	if (word_is(word, length, "ost") || word_is(word, length, "soundtrack")) {
		if (apply)
			music->marks |= AXIS_MUSIC_MARK_OST;
		return TRUE;
	}
	if (word_is(word, length, "live")) {
		if (apply)
			music->marks |= AXIS_MUSIC_MARK_LIVE;
		return TRUE;
	}
	if (word_is(word, length, "bootleg")) {
		if (apply)
			music->marks |= AXIS_MUSIC_MARK_BOOTLEG;
		return TRUE;
	}
	if (word_is(word, length, "demo") || word_is(word, length, "demos")) {
		if (apply)
			music->marks |= AXIS_MUSIC_MARK_DEMO;
		return TRUE;
	}
	if (word_is(word, length, "remix") || word_is(word, length, "remixes") || word_is(word, length, "remixed")) {
		if (apply)
			music->marks |= AXIS_MUSIC_MARK_REMIX;
		return TRUE;
	}
	if (word_is(word, length, "va") && place == AT_FIELD) {
		if (apply)
			music->marks |= AXIS_MUSIC_MARK_VA;
		return TRUE;
	}
	if (word_is(word, length, "discography") || word_is(word, length, "discografia")) {
		if (apply)
			music->marks |= AXIS_MUSIC_MARK_DISCOGRAPHY;
		return TRUE;
	}
	/* An image's words; the mark itself is read from the whole name. */
	if (word_is(word, length, "image") || word_is(word, length, "img") || word_is(word, length, "cue"))
		return TRUE;
	if (place == AT_BRACKET && (word_is(word, length, "kbps") || word_is(word, length, "kbit/s") ||
	    word_is(word, length, "kb/s") || word_is(word, length, "kbit") || word_is(word, length, "khz") ||
	    word_is(word, length, "bit") || word_is(word, length, "hi-res") || word_is(word, length, "hires") ||
	    word_is(word, length, "web-dl") || word_is(word, length, "retail") || word_is(word, length, "tracks") ||
	    word_is(word, length, "log") || word_is(word, length, "scans")))
		return TRUE;
	/* A language: in a field only as two capitals ("DE"), as the scene's
	 * rules write it. */
	{
		const gchar *language = axis_release_book_language_word(word, length, TRUE);

		if (language != NULL && place == AT_FIELD &&
		    (length != 2 || !g_ascii_isupper(word[0]) || !g_ascii_isupper(word[1])))
			language = NULL;
		if (language != NULL) {
			if (apply && music->language == NULL)
				music->language = g_strdup(language);
			return TRUE;
		}
	}
	return FALSE;
}

/*
 * Whether @text as a whole is a phrase of marks: an edition's note, a
 * soundtrack, remixes, a number of discs in words ("2 CD"); applied when
 * @apply.
 */
static gboolean
mark_phrase(
	AxisReleaseMusic *music,
	const gchar      *text,
	gsize             length,
	gboolean          apply
){
	const Patterns *p = patterns();
	g_autofree gchar *words = tidy(text, length);
	g_autoptr(GMatchInfo) match = NULL;

	if (words == NULL)
		return FALSE;
	if (g_regex_match(p->edition, words, 0, NULL)) {
		if (!apply)
			return TRUE;
		music->marks |= AXIS_MUSIC_MARK_EDITION;
		if (g_regex_match(p->deluxe, words, 0, NULL))
			music->marks |= AXIS_MUSIC_MARK_DELUXE;
		if (g_regex_match(p->remaster, words, 0, NULL))
			music->marks |= AXIS_MUSIC_MARK_REMASTERED;
		if (g_regex_match(p->reissue, words, 0, NULL))
			music->marks |= AXIS_MUSIC_MARK_REISSUE;
		if (music->edition == NULL)
			music->edition = g_steal_pointer(&words);
		return TRUE;
	}
	if (g_regex_match(p->soundtrack, words, 0, NULL)) {
		if (apply)
			music->marks |= AXIS_MUSIC_MARK_OST;
		return TRUE;
	}
	if (g_regex_match(p->remix, words, 0, NULL)) {
		if (apply)
			music->marks |= AXIS_MUSIC_MARK_REMIX;
		return TRUE;
	}
	if (g_regex_match(p->discs, words, 0, &match)) {
		g_autofree gchar *count = g_match_info_fetch(match, 1);
		g_autofree gchar *medium = g_match_info_fetch(match, 2);
		gint n = (gint)g_ascii_strtoll(count, NULL, 10);

		if (n < 2 || n > 50)
			return FALSE;
		if (apply) {
			if (music->discs == 0)
				music->discs = n;
			if (g_ascii_strncasecmp(medium, "cd", 2) == 0)
				set_source(music, AXIS_MUSIC_SOURCE_CD);
			else if (g_ascii_strncasecmp(medium, "lp", 2) == 0)
				set_source(music, AXIS_MUSIC_SOURCE_LP);
			else if (g_ascii_strncasecmp(medium, "dvd", 3) == 0)
				set_source(music, AXIS_MUSIC_SOURCE_DVD);
		}
		return TRUE;
	}
	return FALSE;
}

/* Whether every word of @text (split at spaces and " ,;|+&_") is a mark at
 * @place, or the whole is a phrase of marks; applied when @apply. */
static gboolean
all_marks(
	AxisReleaseMusic *music,
	const gchar      *text,
	gsize             length,
	Place             place,
	gboolean          apply
){
	gsize i = 0;
	gboolean any = FALSE;

	if (mark_phrase(music, text, length, apply))
		return TRUE;
	while (i < length) {
		gsize start;

		while (i < length && strchr(" ,;|+&_", text[i]) != NULL)
			i++;
		start = i;
		while (i < length && strchr(" ,;|+&_", text[i]) == NULL)
			i++;
		if (i == start)
			continue;
		if (!mark_word(music, text + start, i - start, place, apply))
			return FALSE;
		any = TRUE;
	}
	return any;
}

/* Whether @text is Various Artists as a name writes it. */
static gboolean
various(const gchar *text)
{
	return text != NULL && (g_ascii_strcasecmp(text, "va") == 0 || g_ascii_strcasecmp(text, "v.a.") == 0 ||
		g_ascii_strcasecmp(text, "v.a") == 0 || g_ascii_strcasecmp(text, "v/a") == 0 ||
		g_ascii_strcasecmp(text, "various") == 0 || g_ascii_strcasecmp(text, "various artists") == 0);
}

static void
set_artist(
	AxisReleaseMusic *music,
	gchar            *artist
){
	g_free(music->artist);
	if (various(artist)) {
		g_free(artist);
		music->artist = g_strdup("Various Artists");
		music->marks |= AXIS_MUSIC_MARK_VA;
		return;
	}
	music->artist = artist;
}

/*
 * How many bytes at the start of @text are @artist, its spaces written as
 * spaces, underscores or dots and its letters in any case, followed by the
 * end, a hyphen or one of those: 0 when it does not begin so.
 */
static gsize
artist_prefix(
	const gchar *text,
	const gchar *artist
){
	gsize i = 0;
	const gchar *a;

	if (artist == NULL || artist[0] == '\0')
		return 0;
	for (a = artist; *a != '\0'; a++) {
		gchar t = text[i];

		if (t == '\0')
			return 0;
		if (*a == ' ') {
			if (t != ' ' && t != '_' && t != '.')
				return 0;
		} else if (g_ascii_tolower(t) != g_ascii_tolower(*a)) {
			return 0;
		}
		i++;
	}
	if (text[i] != '\0' && strchr(" -_.", text[i]) == NULL)
		return 0;
	return i;
}

/* Takes an archive's or a container's extension off @text (in place). */
static void
strip_extension(GString *text)
{
	static const gchar *const dropped[] = { "rar", "zip", "7z", "nzb", "torrent", "tar", "gz" };
	const gchar *dot = strrchr(text->str, '.');
	gsize length;
	guint i;

	if (dot == NULL || dot == text->str)
		return;
	length = text->len - (gsize)(dot + 1 - text->str);
	for (i = 0; i < G_N_ELEMENTS(dropped); i++) {
		if (word_is(dot + 1, length, dropped[i])) {
			g_string_truncate(text, (gsize)(dot - text->str));
			return;
		}
	}
}

/* The marks at the end of @text read off it (never all of it): words
 * between spaces, or the last part after a hyphen. */
static void
read_end(
	AxisReleaseMusic *music,
	GString          *text
){
	for (;;) {
		gsize end = text->len;
		gsize start;

		while (end > 0 && (text->str[end - 1] == ' ' || text->str[end - 1] == ','))
			end--;
		start = end;
		while (start > 0 && text->str[start - 1] != ' ' && text->str[start - 1] != ',')
			start--;
		if (start == 0 || start == end)
			break;
		if (!mark_word(music, text->str + start, end - start, AT_END, FALSE))
			break;
		mark_word(music, text->str + start, end - start, AT_END, TRUE);
		g_string_truncate(text, start);
	}
	while (text->len > 0 && strchr(" ,-", text->str[text->len - 1]) != NULL)
		g_string_truncate(text, text->len - 1);
}

/* A last word "EP" of the album: the mark, read off the title (the caller
 * keeps it whole beside it, "Example Lanterns EP"). */
static void
read_title_end(AxisReleaseMusic *music)
{
	const gchar *space;

	if (music->album == NULL)
		return;
	space = strrchr(music->album, ' ');
	if (space == NULL || space == music->album)
		return;
	if (strcmp(space + 1, "EP") != 0 && strcmp(space + 1, "E.P.") != 0)
		return;
	music->album[space - music->album] = '\0';
	g_strchomp(music->album);
	music->marks |= AXIS_MUSIC_MARK_EP;
	music->title_marks |= AXIS_MUSIC_MARK_EP;
}

/* ── The scene's form ───────────────────────────────────────────── */

/* Whether fields @i to @i + 2 are a date, "06-14-2018" or "2018-06-14";
 * applied when @apply. */
static gboolean
date_fields(
	AxisReleaseMusic *music,
	gchar           **fields,
	guint             n,
	guint             i,
	gboolean          apply
){
	gint year;
	gint month;
	gint day;

	if (i + 2 >= n)
		return FALSE;
	if (strlen(fields[i]) == 2 && strlen(fields[i + 1]) == 2 && is_year(fields[i + 2], strlen(fields[i + 2]))) {
		month = digits_value(fields[i], 2);
		day = digits_value(fields[i + 1], 2);
		year = digits_value(fields[i + 2], 4);
	} else if (is_year(fields[i], strlen(fields[i])) && strlen(fields[i + 1]) == 2 && strlen(fields[i + 2]) == 2) {
		year = digits_value(fields[i], 4);
		month = digits_value(fields[i + 1], 2);
		day = digits_value(fields[i + 2], 2);
	} else {
		return FALSE;
	}
	if (month < 1 || month > 12 || day < 1 || day > 31)
		return FALSE;
	if (apply && music->date == NULL) {
		music->date = g_strdup_printf("%04d-%02d-%02d", year, month, day);
		if (music->year == 0)
			music->year = year;
	}
	return TRUE;
}

/* A field in parentheses, "(PLC042)": a catalogue number. */
static gboolean
catalogue_field(
	AxisReleaseMusic *music,
	const gchar      *field,
	gboolean          apply
){
	gsize length = strlen(field);
	gsize i;

	if (length < 3 || length > 32 || field[0] != '(' || field[length - 1] != ')')
		return FALSE;
	for (i = 1; i + 1 < length; i++) {
		if (!g_ascii_isalnum(field[i]) && field[i] != '_' && field[i] != '.')
			return FALSE;
	}
	if (apply && music->catalogue == NULL) {
		g_autofree gchar *inside = g_strndup(field + 1, length - 2);

		g_strdelimit(inside, "_", ' ');
		music->catalogue = tidy(inside, strlen(inside));
	}
	return TRUE;
}

/* Whether field @i is understood (a catalogue number, part of a date, or
 * marks); applied when @apply.  *@span is how many fields it took. */
static gboolean
scene_field(
	AxisReleaseMusic *music,
	gchar           **fields,
	guint             n,
	guint             i,
	gboolean          apply,
	guint            *span
){
	g_autofree gchar *spaced = NULL;

	*span = 1;
	if (fields[i][0] == '\0')
		return FALSE;
	if (catalogue_field(music, fields[i], apply))
		return TRUE;
	if (date_fields(music, fields, n, i, apply)) {
		*span = 3;
		return TRUE;
	}
	spaced = g_strdup(fields[i]);
	g_strdelimit(spaced, "_", ' ');
	return all_marks(music, spaced, strlen(spaced), AT_FIELD, apply);
}

/*
 * A name without spaces, of fields between hyphens with underscores for
 * spaces, whose fields after the first two include one understood: its
 * artist, album and marks are set, the fields not understood right after
 * the album are its tail, its last field not understood is the group, and
 * %TRUE.  @artist, when the name begins with it, is the first field whatever
 * hyphens it holds.
 */
static gboolean
read_scene(
	AxisReleaseMusic *music,
	const gchar      *text,
	const gchar      *artist
){
	g_autoptr(GPtrArray) list = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GString) tail = g_string_new(NULL);
	gsize prefix = artist_prefix(text, artist);
	g_autofree gchar *first = NULL;
	g_autofree gchar *second = NULL;
	gchar **fields;
	gboolean marked = FALSE;
	gboolean understood_yet = FALSE;
	guint n;
	guint i;

	if (prefix > 0 && text[prefix] == '-') {
		g_auto(GStrv) rest = g_strsplit(text + prefix + 1, "-", MAX_FIELDS);

		g_ptr_array_add(list, g_strndup(text, prefix));
		for (i = 0; rest[i] != NULL; i++)
			g_ptr_array_add(list, g_strdup(rest[i]));
	} else {
		g_auto(GStrv) all = g_strsplit(text, "-", MAX_FIELDS);

		for (i = 0; all[i] != NULL; i++)
			g_ptr_array_add(list, g_strdup(all[i]));
	}
	g_ptr_array_add(list, NULL);
	fields = (gchar **)list->pdata;
	n = list->len - 1;
	for (i = 2; i < n && !marked; i++) {
		guint span;

		marked = scene_field(music, fields, n, i, FALSE, &span);
	}
	if (n < 3 || !marked)
		return FALSE;
	for (i = 0; i < 2; i++)
		g_strdelimit(fields[i], "_", ' ');
	first = tidy(fields[0], strlen(fields[0]));
	second = tidy(fields[1], strlen(fields[1]));
	if (first == NULL || second == NULL)
		return FALSE;
	music->scene = TRUE;
	set_artist(music, g_steal_pointer(&first));
	music->album = g_steal_pointer(&second);
	for (i = 2; i < n;) {
		guint span = 1;

		if (scene_field(music, fields, n, i, TRUE, &span)) {
			understood_yet = TRUE;
			i += span;
			continue;
		}
		if (i + 1 == n) {
			if (fields[i][0] != '\0')
				music->group = g_strdup(fields[i]);
			break;
		}
		g_strdelimit(fields[i], "_", ' ');
		if (!understood_yet && fields[i][0] != '\0')
			g_string_append_printf(tail, "%s%s", tail->len > 0 ? " " : "", fields[i]);
		else
			add_unknown(music, fields[i], strlen(fields[i]));
		i++;
	}
	if (tail->len > 0)
		music->title_tail = tidy(tail->str, tail->len);
	return TRUE;
}

/*
 * A name without spaces that is not a scene name: "The.Artist.Album.2019.
 * FLAC-GRP".  The last part after a hyphen, without dots, is the group; the
 * marks at the end are read off; @artist, when the name begins with it, is
 * the artist part, else a single hyphen left separates the artist from the
 * album, else the two cannot be told apart.
 */
static void
read_dotted(
	AxisReleaseMusic *music,
	GString          *text,
	const gchar      *artist
){
	const gchar *hyphen = strrchr(text->str, '-');
	gsize prefix;

	if (hyphen != NULL && hyphen > text->str && strchr(text->str, '.') != NULL) {
		gsize group = text->len - (gsize)(hyphen + 1 - text->str);

		if (group > 0 && group <= 30 && strchr(hyphen + 1, '.') == NULL && strchr(hyphen + 1, '_') == NULL) {
			music->group = g_strndup(hyphen + 1, group);
			g_string_truncate(text, (gsize)(hyphen - text->str));
		}
	}
	g_strdelimit(text->str, "._", ' ');
	read_end(music, text);
	prefix = artist_prefix(text->str, artist);
	if (prefix > 0 && prefix < text->len) {
		set_artist(music, tidy(text->str, prefix));
		music->album = tidy(text->str + prefix + 1, text->len - prefix - 1);
	} else {
		const gchar *one = strchr(text->str, '-');

		if (one != NULL && strchr(one + 1, '-') == NULL && one > text->str && one[1] != '\0') {
			set_artist(music, tidy(text->str, (gsize)(one - text->str)));
			music->album = tidy(one + 1, strlen(one + 1));
		} else {
			music->album = tidy(text->str, text->len);
			music->joined = music->album != NULL;
		}
	}
	if (music->artist == NULL && music->album != NULL && !music->joined)
		music->joined = TRUE;
}

/* ── The trackers' form ─────────────────────────────────────────── */

/* What is in brackets: read as marks, or reported as not understood; taken
 * out of @text either way. */
static void
read_brackets(
	AxisReleaseMusic *music,
	GString          *text
){
	gsize i = 0;

	while (i < text->len) {
		gchar open = text->str[i];
		gchar close = open == '(' ? ')' : open == '[' ? ']' : open == '{' ? '}' : '\0';
		const gchar *end;
		gsize length;
		const gchar *content;

		if (close == '\0') {
			i++;
			continue;
		}
		end = memchr(text->str + i + 1, close, text->len - i - 1);
		if (end == NULL) {
			/* An open bracket that never closes is a character of the name. */
			i++;
			continue;
		}
		content = text->str + i + 1;
		length = (gsize)(end - content);
		if (all_marks(music, content, length, AT_BRACKET, FALSE)) {
			all_marks(music, content, length, AT_BRACKET, TRUE);
		} else {
			/* "(Live at the Example Hall)" says that it is live. */
			if (length > 5 && g_ascii_strncasecmp(content, "live ", 5) == 0)
				music->marks |= AXIS_MUSIC_MARK_LIVE;
			add_unknown(music, content, length);
		}
		g_string_erase(text, (gssize)i, (gssize)(length + 2));
		g_string_insert_c(text, (gssize)i, ' ');
		i++;
	}
}

/* The parts between " - " (or a dash with spaces about it). */
static GPtrArray *
split_parts(const gchar *text)
{
	GPtrArray *parts = g_ptr_array_new_with_free_func(g_free);
	const gchar *start = text;
	const gchar *at = text;

	while (*at != '\0') {
		gsize sep = 0;

		if (at[0] == ' ' && at[1] == '-' && at[2] == ' ')
			sep = 3;
		else if (at[0] == ' ' && (guchar)at[1] == 0xe2 && (guchar)at[2] == 0x80 &&
		         ((guchar)at[3] == 0x93 || (guchar)at[3] == 0x94) && at[4] == ' ')
			sep = 5;
		if (sep == 0) {
			at++;
			continue;
		}
		{
			gchar *part = tidy(start, (gsize)(at - start));

			if (part != NULL)
				g_ptr_array_add(parts, part);
		}
		at += sep;
		start = at;
	}
	{
		gchar *part = tidy(start, strlen(start));

		if (part != NULL)
			g_ptr_array_add(parts, part);
	}
	return parts;
}

/* The album of the parts from @from: each part that is all marks is read
 * as marks, the others are the album, joined with " - "; when every one is
 * marks, the first is the album and is not read. */
static void
read_album_parts(
	AxisReleaseMusic *music,
	GPtrArray        *parts,
	guint             from
){
	g_autoptr(GString) album = g_string_new(NULL);
	guint i;

	for (i = from; i < parts->len; i++) {
		const gchar *part = g_ptr_array_index(parts, i);

		if (all_marks(music, part, strlen(part), AT_BRACKET, FALSE))
			continue;
		g_string_append_printf(album, "%s%s", album->len > 0 ? " - " : "", part);
	}
	if (album->len == 0) {
		const gchar *first = g_ptr_array_index(parts, from);

		/* "Bo Sample - Discography 2010-2020": its years are read. */
		if (g_regex_match(patterns()->discography, first, 0, NULL))
			all_marks(music, first, strlen(first), AT_BRACKET, TRUE);
		music->album = g_strdup(first);
	} else {
		for (i = from; i < parts->len; i++) {
			const gchar *part = g_ptr_array_index(parts, i);

			if (all_marks(music, part, strlen(part), AT_BRACKET, FALSE))
				all_marks(music, part, strlen(part), AT_BRACKET, TRUE);
		}
		music->album = g_string_free(g_steal_pointer(&album), FALSE);
	}
}

static void
read_tracker(
	AxisReleaseMusic *music,
	GString          *text,
	const gchar      *artist
){
	g_autoptr(GPtrArray) parts = NULL;

	read_brackets(music, text);
	parts = split_parts(text->str);
	if (parts->len == 0)
		return;
	if (parts->len == 1) {
		const gchar *only = g_ptr_array_index(parts, 0);
		gsize prefix = artist_prefix(only, artist);

		if (prefix > 0 && only[prefix] != '\0') {
			set_artist(music, tidy(only, prefix));
			music->album = tidy(only + prefix + 1, strlen(only + prefix + 1));
		} else {
			music->album = g_strdup(only);
			music->joined = TRUE;
		}
	} else {
		set_artist(music, g_strdup(g_ptr_array_index(parts, 0)));
		read_album_parts(music, parts, 1);
	}
	if (music->album != NULL) {
		g_autoptr(GString) album = g_string_new(music->album);
		g_autofree gchar *before = g_strdup(music->album);

		read_end(music, album);
		g_free(music->album);
		music->album = tidy(album->str, album->len);
		read_title_end(music);
		/* What was read off may be the title's own ("Summer of 1999",
		 * "Magnum Opus"): the matcher compares both. */
		if (music->album == NULL)
			music->album = g_steal_pointer(&before);
		else if (strcmp(before, music->album) != 0)
			music->album_whole = g_steal_pointer(&before);
	}
}

/* ── Reading ────────────────────────────────────────────────────── */

AxisReleaseMusic *
axis_release_music_parse(const gchar *name)
{
	return axis_release_music_parse_for(name, NULL);
}

AxisReleaseMusic *
axis_release_music_parse_for(
	const gchar *name,
	const gchar *artist
){
	const Patterns *p = patterns();
	AxisReleaseMusic *music = g_new0(AxisReleaseMusic, 1);
	g_autoptr(GString) text = NULL;
	const gchar *at;
	gsize length;

	music->lame = -1;
	music->unknown = g_ptr_array_new_with_free_func(g_free);
	if (name == NULL || *name == '\0') {
		music->refused = "there is no name";
		return music;
	}
	length = strlen(name);
	if (length > AXIS_RELEASE_NAME_MAX) {
		music->refused = "it is longer than 512 bytes";
		return music;
	}
	if (!g_utf8_validate(name, (gssize)length, NULL)) {
		music->refused = "it is not text";
		return music;
	}
	for (at = name; *at != '\0'; at = g_utf8_next_char(at)) {
		if (g_unichar_iscntrl(g_utf8_get_char(at))) {
			music->refused = "it is not text";
			return music;
		}
	}
	if (artist != NULL && (strlen(artist) > AXIS_RELEASE_NAME_MAX || !g_utf8_validate(artist, -1, NULL)))
		artist = NULL;
	text = g_string_new(name);
	strip_extension(text);
	if (strchr(text->str, ' ') == NULL) {
		if (!read_scene(music, text->str, artist))
			read_dotted(music, text, artist);
	} else {
		read_tracker(music, text, artist);
	}
	if (g_regex_match(p->discography, name, 0, NULL))
		music->marks |= AXIS_MUSIC_MARK_DISCOGRAPHY;
	if (g_regex_match(p->image_cue, name, 0, NULL))
		music->image_cue = TRUE;
	/* A bitrate alone, or a LAME quality, is MP3. */
	if (music->codec == AXIS_MUSIC_CODEC_NONE && (music->bitrate > 0 || music->lame >= 0))
		music->codec = AXIS_MUSIC_CODEC_MP3;
	/* A discography is never one album. */
	if ((music->marks & AXIS_MUSIC_MARK_DISCOGRAPHY) != 0) {
		g_clear_pointer(&music->album, g_free);
		g_clear_pointer(&music->album_whole, g_free);
		g_clear_pointer(&music->title_tail, g_free);
		music->title_marks = 0;
		music->joined = FALSE;
	}
	if (music->album == NULL)
		music->joined = FALSE;
	return music;
}

gchar *
axis_release_music_describe(const AxisReleaseMusic *music)
{
	GString *out = g_string_new(NULL);
	guint i;

	if (music->refused != NULL) {
		g_string_append_printf(out, "refused: %s", music->refused);
		return g_string_free(out, FALSE);
	}
	if (music->artist != NULL)
		g_string_append_printf(out, "artist='%s' ", music->artist);
	else
		g_string_append(out, "no-artist-part ");
	if (music->album != NULL)
		g_string_append_printf(out, "album='%s' ", music->album);
	if (music->album_whole != NULL)
		g_string_append_printf(out, "whole='%s' ", music->album_whole);
	if (music->title_tail != NULL)
		g_string_append_printf(out, "tail='%s' ", music->title_tail);
	if (music->joined)
		g_string_append(out, "joined ");
	if (music->edition != NULL)
		g_string_append_printf(out, "edition='%s' ", music->edition);
	if (music->year > 0)
		g_string_append_printf(out, "year=%d ", music->year);
	if (music->year_last > 0)
		g_string_append_printf(out, "to=%d ", music->year_last);
	if (music->date != NULL)
		g_string_append_printf(out, "date=%s ", music->date);
	if (music->discs > 0)
		g_string_append_printf(out, "discs=%d ", music->discs);
	if (music->codec != AXIS_MUSIC_CODEC_NONE)
		g_string_append_printf(out, "codec=%s ", axis_music_codec_name(music->codec));
	if (music->bitrate > 0)
		g_string_append_printf(out, "bitrate=%d ", music->bitrate);
	if (music->lame >= 0)
		g_string_append_printf(out, "lame=V%d ", music->lame);
	if (music->bit_depth > 0)
		g_string_append_printf(out, "depth=%d ", music->bit_depth);
	if (music->sample_rate > 0)
		g_string_append_printf(out, "rate=%d ", music->sample_rate);
	if (music->source != AXIS_MUSIC_SOURCE_NONE)
		g_string_append_printf(out, "source=%s ", axis_music_source_name(music->source));
	for (i = 0; i < G_N_ELEMENTS(mark_names); i++) {
		if ((music->marks & (1u << i)) != 0)
			g_string_append_printf(out, "%s%s ", (music->title_marks & (1u << i)) != 0 ? "title-" : "",
				mark_names[i]);
	}
	if (music->image_cue)
		g_string_append(out, "image-cue ");
	if (music->catalogue != NULL)
		g_string_append_printf(out, "catalogue='%s' ", music->catalogue);
	if (music->fix != NULL)
		g_string_append_printf(out, "fix=%s ", music->fix);
	if (music->language != NULL)
		g_string_append_printf(out, "language=%s ", music->language);
	if (music->group != NULL)
		g_string_append_printf(out, "group='%s' ", music->group);
	if (music->scene)
		g_string_append(out, "scene ");
	for (i = 0; i < music->unknown->len; i++)
		g_string_append_printf(out, "unknown='%s' ", (const gchar *)g_ptr_array_index(music->unknown, i));
	if (out->len > 0 && out->str[out->len - 1] == ' ')
		g_string_truncate(out, out->len - 1);
	return g_string_free(out, FALSE);
}
