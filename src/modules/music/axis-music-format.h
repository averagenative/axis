/*
 * axis-music-format.h - the formats a format profile tells apart, what
 * format a release's name says it is, and a profile's rules for it
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 1b; design.md section 4.)  A format profile
 * holds formats in order, each accepted; the leading ones are preferred.  A
 * release of an accepted format that is not preferred is taken only after
 * the album has been searched for the profile's wait without a preferred
 * one, since Axis never replaces a file by itself: the wait is the one
 * chance a better format gets.  Each format is kept as fetched, or (from
 * the stage that converts music at import) converted to a target; a
 * profile can say so already, and nothing converts yet.
 *
 * axis_music_format_of() is pure and reads only what the music reader read
 * (release/axis-release-music.h) and the indexer's category; the scene's
 * rule for an MP3 that names no bitrate is applied here, not in the reader.
 * axis_music_judge() is pure too: the profile's rules of a release, added
 * to a verdict of the quality layer as reasons and ranking keys.
 */

#ifndef AXIS_MUSIC_FORMAT_H
#define AXIS_MUSIC_FORMAT_H

#include <glib.h>

#include "quality/axis-quality.h"
#include "release/axis-release-music.h"

G_BEGIN_DECLS

/**
 * AxisMusicFormat:
 *
 * The formats of design.md section 4, %AXIS_MUSIC_FORMAT_FLAC to
 * %AXIS_MUSIC_FORMAT_VORBIS, which a profile names; and what a name may
 * state that is less than one of them: lossless of a codec it does not name
 * (%AXIS_MUSIC_FORMAT_LOSSLESS), MP3 of a bitrate it does not name
 * (%AXIS_MUSIC_FORMAT_MP3), and a format no profile takes
 * (%AXIS_MUSIC_FORMAT_OTHER: WMA, MP3 at 128 kbit/s, AAC under 256 kbit/s).
 * FLAC and ALAC are at 16 bits, or of a depth the name does not state.
 */
typedef enum
{
	AXIS_MUSIC_FORMAT_NONE = 0,
	AXIS_MUSIC_FORMAT_FLAC,
	AXIS_MUSIC_FORMAT_FLAC_24,
	AXIS_MUSIC_FORMAT_ALAC,
	AXIS_MUSIC_FORMAT_ALAC_24,
	AXIS_MUSIC_FORMAT_WAVPACK,
	AXIS_MUSIC_FORMAT_APE,
	AXIS_MUSIC_FORMAT_WAV,
	AXIS_MUSIC_FORMAT_MP3_320,
	AXIS_MUSIC_FORMAT_MP3_V0,
	AXIS_MUSIC_FORMAT_MP3_V2,
	AXIS_MUSIC_FORMAT_MP3_256,
	AXIS_MUSIC_FORMAT_MP3_192,
	AXIS_MUSIC_FORMAT_AAC,
	AXIS_MUSIC_FORMAT_OPUS,
	AXIS_MUSIC_FORMAT_VORBIS,
	AXIS_MUSIC_FORMAT_LOSSLESS,
	AXIS_MUSIC_FORMAT_MP3,
	AXIS_MUSIC_FORMAT_OTHER
} AxisMusicFormat;

/* The formats a profile may name: FLAC to Vorbis. */
#define AXIS_MUSIC_LAST_PROFILE_FORMAT AXIS_MUSIC_FORMAT_VORBIS
#define AXIS_MUSIC_N_FORMATS           (AXIS_MUSIC_FORMAT_OTHER + 1)

/* The most formats a profile holds (music_profile_formats). */
#define AXIS_MUSIC_MAX_FORMATS 16

/* A format's word in a profile ("FLAC", "FLAC 24-bit", "MP3 V0", the values
 * of music_profile.formats), for FLAC to Vorbis; "lossless", "MP3", "other"
 * for the three that are less; "" for none.  Stable: what a candidate's
 * quality is stored as. */
const gchar *
axis_music_format_name(AxisMusicFormat format);

/* The format in words for a sentence: "FLAC", "FLAC at 24 bits", "MP3 V0",
 * "lossless of a codec the name does not state", "MP3 of a bitrate the
 * name does not state", "a format no profile takes", "no format stated". */
const gchar *
axis_music_format_label(AxisMusicFormat format);

/* A format's word as axis_music_format_name() writes it (any case): %FALSE
 * for anything else.  With @profile_only, only FLAC to Vorbis. */
gboolean
axis_music_format_from_name(
	const gchar     *name,
	gboolean         profile_only,
	AxisMusicFormat *format
);

/* Whether the format is lossless (FLAC to WAV, and LOSSLESS). */
gboolean
axis_music_format_lossless(AxisMusicFormat format);

/* Whether the format is MP3 (MP3 320 to MP3 192, and MP3). */
gboolean
axis_music_format_mp3(AxisMusicFormat format);

/* The class of an MP3 file whose audio is @bits_per_s (0 or less: not known):
 * MP3 320 from 310 kbit/s on, MP3 V0 from 220, else
 * %AXIS_MUSIC_FORMAT_MP3.  The one place of these figures. */
AxisMusicFormat
axis_music_mp3_class(gint64 bits_per_s);

/**
 * AxisMusicCategory:
 *
 * What a release's indexer category says of its format: 3010 (MP3) or 3040
 * (lossless), or neither (3000, another child, or both, or none).
 */
typedef enum
{
	AXIS_MUSIC_CATEGORY_ANY,
	AXIS_MUSIC_CATEGORY_MP3,
	AXIS_MUSIC_CATEGORY_LOSSLESS
} AxisMusicCategory;

/* The category of a release whose indexer files it under @categories. */
AxisMusicCategory
axis_music_category_of(
	const gint *categories,
	guint       n
);

/**
 * axis_music_format_of:
 * @name: (nullable): the name as read; %NULL or refused is no format
 * @category: what its category says
 * @how: (out) (optional): static words when the format was not stated
 *   whole but read by a rule ("the scene's rule: a WEB release in MP3 is
 *   320 kbit/s"), or when the files settle it at import ("FLAC of a depth
 *   the name does not state, taken as 16-bit until its files say"); %NULL
 *   otherwise
 *
 * The format the name says: its codec with its bitrate, LAME quality and
 * depth; a scene name that states no codec is MP3 V0 (or 320 kbit/s from
 * WEB) in the MP3 category and lossless in the lossless one (design.md
 * section 5: the scene encodes MP3 with LAME at V0, and WEB at 320); a WEB
 * release that states no codec is the same; anything else that states no
 * codec is %AXIS_MUSIC_FORMAT_NONE, which a profile's rule for a release
 * that names no format decides.
 */
AxisMusicFormat
axis_music_format_of(
	const AxisReleaseMusic  *name,
	AxisMusicCategory        category,
	const gchar            **how
);

/* What a name states of a format that no profile takes, in words ("WMA",
 * "MP3 at 128 kbit/s", "AAC at 192 kbit/s", "MP3 V4"). */
gchar *
axis_music_format_stated(const AxisReleaseMusic *name);

/* ── What a profile keeps ───────────────────────────────────────── */

/**
 * AxisMusicKeep:
 *
 * What an accepted format is kept as: as fetched, or converted at import to
 * a target (from the stage that converts; a profile can say so before).  A
 * target is for a lossless format only: Axis converts nothing lossy to
 * lossy.  "FLAC 16-bit" is for a 24-bit format only.
 */
typedef enum
{
	AXIS_MUSIC_KEEP_FETCHED,
	AXIS_MUSIC_KEEP_MP3_V0,
	AXIS_MUSIC_KEEP_MP3_320,
	AXIS_MUSIC_KEEP_OPUS_128,
	AXIS_MUSIC_KEEP_FLAC_16
} AxisMusicKeep;

#define AXIS_MUSIC_N_KEEPS (AXIS_MUSIC_KEEP_FLAC_16 + 1)

/* "fetched", "MP3 V0", "MP3 320", "Opus 128", "FLAC 16-bit": the values of
 * music_profile.kept_as. */
const gchar *
axis_music_keep_name(AxisMusicKeep keep);

/* "As fetched", "Converted to MP3 V0", "Converted to MP3 at 320 kbit/s",
 * "Converted to Opus at 128 kbit/s", "Converted to FLAC at 16 bits". */
const gchar *
axis_music_keep_label(AxisMusicKeep keep);

gboolean
axis_music_keep_from_name(
	const gchar   *name,
	AxisMusicKeep *keep
);

/* Whether @format may be kept as @keep. */
gboolean
axis_music_keep_valid(
	AxisMusicFormat format,
	AxisMusicKeep   keep
);

/* ── A profile's rules ──────────────────────────────────────────── */

/**
 * AxisMusicRules:
 * @name: the profile's name, for sentences
 * @formats: its formats in order; the first @preferred preferred
 * @keep: what each is kept as
 * @wait_days: the days a format that is not preferred waits (0 to 365)
 * @unstated_ok: a release that names no format is accepted
 * @refused_words: (element-type utf8) (nullable): words a name must not
 *   hold (borrowed)
 *
 * A format profile as its rules read it.  A plain value.
 */
typedef struct
{
	const gchar     *name;
	guint            n_formats;
	AxisMusicFormat  formats[AXIS_MUSIC_MAX_FORMATS];
	AxisMusicKeep    keep[AXIS_MUSIC_MAX_FORMATS];
	guint            preferred;
	gint             wait_days;
	gboolean         unstated_ok;
	const GPtrArray *refused_words;
} AxisMusicRules;

/**
 * axis_music_rules_read:
 * @formats: (element-type utf8): the profile's formats, as stored
 * @kept_as: (element-type utf8) (nullable): what each is kept as, as stored;
 *   %NULL for each as fetched
 * @problem: (out) (optional) (transfer full): why the profile cannot be used
 *
 * Reads a stored profile into @rules (@name, @unstated_ok and
 * @refused_words are the caller's to set).
 *
 * Returns: %FALSE when it cannot be used: no format, more than
 *   %AXIS_MUSIC_MAX_FORMATS, a format that is not one or is named twice, a
 *   preferred count out of range, a wait out of range, or a format kept as
 *   a target it may not be converted to
 */
gboolean
axis_music_rules_read(
	const GPtrArray  *formats,
	const GPtrArray  *kept_as,
	guint             preferred,
	gint              wait_days,
	AxisMusicRules   *rules,
	gchar           **problem
);

/* The place of @format in @rules (0 the first), -1 when it does not take
 * it.  LOSSLESS takes the place of the profile's last lossless format and
 * MP3 that of its last MP3, so that a release that says less never ranks
 * above one that says it all. */
gint
axis_music_rules_place(
	const AxisMusicRules *rules,
	AxisMusicFormat       format
);

/* "FLAC, FLAC 24-bit, ALAC" of the formats from @from to @to. */
gchar *
axis_music_rules_formats_text(
	const AxisMusicRules *rules,
	guint                 from,
	guint                 to
);

/* At most this many words a profile refuses, of at most this many
 * characters each (the table's check is the same count). */
#define AXIS_MUSIC_MAX_REFUSED_WORDS 50
#define AXIS_MUSIC_MAX_REFUSED_WORD_CHARS 50

/**
 * axis_music_refused_words_read:
 * @text: (nullable): what an administrator typed: a word or a phrase a line
 * @words: (out) (transfer full) (element-type utf8): the words, each without
 *   spaces at either end, empty lines and repeats (in any case) left out
 * @problem: (out) (transfer full) (optional): why @text is refused
 *
 * Returns: %FALSE for text that is not valid UTF-8, holds a control
 *   character other than the line's end, or has more than
 *   AXIS_MUSIC_MAX_REFUSED_WORDS words or a word longer than
 *   AXIS_MUSIC_MAX_REFUSED_WORD_CHARS characters
 */
gboolean
axis_music_refused_words_read(
	const gchar  *text,
	GPtrArray   **words,
	gchar       **problem
);

/**
 * axis_music_kept_text:
 * @formats: (element-type utf8): a profile's formats, in order
 * @kept_as: (element-type utf8) (nullable): what each is kept as
 *
 * "As fetched" when every format is kept as fetched; else which formats are
 * converted to what at import, and that the others are kept as fetched
 * ("FLAC and FLAC 24-bit are converted to MP3 V0 at import; the others are
 * kept as fetched").
 *
 * Returns: (transfer full): the sentence
 */
gchar *
axis_music_kept_text(
	const GPtrArray *formats,
	const GPtrArray *kept_as
);

/* Whether any of @kept_as is a conversion. */
gboolean
axis_music_kept_converts(const GPtrArray *kept_as);

/* The least and the most kbit/s a release of @format may have for its
 * length (design.md section 4, "Checks at search"); the most is three times
 * the top of the format.  @depth is the depth the name states (0: none). */
void
axis_music_format_rates(
	AxisMusicFormat  format,
	gint             depth,
	gint            *floor_kbps,
	gint            *ceiling_kbps
);

/* The least kbit/s of those of the @n @formats that are of @format's codec (MP3
 * V2's 140 for any MP3, where a profile takes V2), 0 when none is: what the files
 * of an album are held to, before a fetch and at its import. */
gint
axis_music_formats_floor(
	const AxisMusicFormat *formats,
	guint                  n,
	AxisMusicFormat        format
);

/* Whether files that are @is are less than @than, which they were taken for: of
 * one kind of file, a lossy one for a lossless, 16 bits for more, an MP3 album
 * of a lower class. */
gboolean
axis_music_format_less(
	AxisMusicFormat is,
	AxisMusicFormat than
);

/* A format as a word of small letters, digits and '_' ("flac", "flac_24_bit",
 * "mp3_v0"), and back: %AXIS_MUSIC_FORMAT_NONE for a word that is none. */
gchar *
axis_music_format_key(AxisMusicFormat format);

AxisMusicFormat
axis_music_format_from_key(const gchar *key);

/**
 * AxisMusicJudge:
 * @rules: the album's profile
 * @name: (nullable): the release's name as read (%NULL or refused: no
 *   format)
 * @release_name: (nullable): the name as its indexer gave it, for the
 *   profile's words
 * @category: what its indexer's category says
 * @size_bytes: its size, -1 when not stated
 * @length_ms: the length of the album's counted release, 0 when not known
 *   (the size checks are not made)
 * @discs: that release's media, 0 when not known
 * @wait_since_us: since when the album waits for a preferred format (its
 *   first search), 0 for from now
 * @now_us: the time of the decision
 *
 * What the profile's rules are given for one release.
 */
typedef struct
{
	const AxisMusicRules   *rules;
	const AxisReleaseMusic *name;
	const gchar            *release_name;
	AxisMusicCategory       category;
	gint64                  size_bytes;
	gint64                  length_ms;
	gint                    discs;
	gint64                  wait_since_us;
	gint64                  now_us;
} AxisMusicJudge;

/**
 * AxisMusicJudged:
 * @format: what the release is taken for
 * @how: (nullable): how it was read (axis_music_format_of())
 * @place: its format's place in the profile, -1 for none
 * @preferred: its format is one the profile prefers
 * @all_discs: it names every medium of an album of several ("2CD")
 * @kbps: its size over the length, 0 when not known
 */
typedef struct
{
	AxisMusicFormat  format;
	const gchar     *how;
	gint             place;
	gboolean         preferred;
	gboolean         all_discs;
	gint             kbps;
} AxisMusicJudged;

/**
 * axis_music_judge:
 * @judge: what is judged
 * @verdict: the release's verdict, to which the profile's reasons are added
 * @judged: (out) (optional): what was found
 *
 * The rules of design.md section 4: a discography and an image with a cue
 * sheet are refused by a fixed rule ("music_discography", "music_image");
 * a format the profile does not take ("music_format"), no format stated
 * when the profile takes none such ("music_no_format"), a size below the
 * floor of its format or above three times its top ("music_size"), and a
 * word the profile refuses ("music_word") by the profile's; a format that
 * is not preferred waits ("wait", with @verdict's wait_until_us) until the
 * profile's wait after @wait_since_us is over.  The ranking keys tier (the
 * format's place, after every format for none) and score (1 for all the
 * discs named) are set; the others are the caller's.  Pure.
 */
void
axis_music_judge(
	const AxisMusicJudge *judge,
	AxisQualityVerdict   *verdict,
	AxisMusicJudged      *judged
);

G_END_DECLS

#endif /* AXIS_MUSIC_FORMAT_H */
