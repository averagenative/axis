/*
 * axis-release-music.h - the reader of a music release's name
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 1b; design.md section 5.)  A music release's
 * name has no identifier.  This reader, apart from the film and episode
 * reader (axis-release.h) and the book reader (axis-release-book.h), reads
 * the forms the design lists:
 *
 *   The_Saltmere_Lights-Copperfen_Nights-(PLC042)-2CD-2019-GRP
 *   The_Saltmere_Lights-Copperfen_Nights-24BIT-96KHZ-WEB-FLAC-2024-GRP
 *   VA-Sample_Harbour_Vol_3-2CD-2021-GRP
 *   The Saltmere Lights - Copperfen Nights (2019) [FLAC 24-96] {Deluxe Edition}
 *   Ann Example - Example Lanterns EP (2017) [MP3 320]
 *   (Indie Rock) [CD] The Saltmere Lights - Copperfen Nights - 2019, FLAC (image+.cue), lossless
 *   The.Saltmere.Lights.Copperfen.Nights.2019.FLAC-GRP
 *
 * into the artist part, the album, an edition's note, a year (or a
 * broadcast's date), the codec, a bitrate or a LAME quality, a bit depth and
 * a sample rate, the source, the number of discs, the marks of a kind, a
 * discography, an image with a cue sheet, a catalogue number, a fix, a
 * language and the group.  Nothing is inferred beyond what the design's
 * rules say a word states: a bitrate alone is MP3 and a LAME quality is MP3;
 * a single's source (CDS, CDM, CDEP, VLS) marks a single, and a live source
 * (FM, SAT, CABLE, DAB, SBD, AUD, LINE) a live recording.  Which format of a
 * profile a release is, from these and its category, is the module's
 * (modules/music/axis-music-format.h), not this reader's.  What is in
 * brackets and not understood is reported as such.  The reader never fails
 * on text: a part it cannot find is %NULL (or 0).  Input longer than
 * %AXIS_RELEASE_NAME_MAX bytes, or that is not valid UTF-8 or holds a control
 * character, is refused and no field is reported.  Reading is linear in the
 * name.  Pure: no I/O; the name is text, never a path.
 */

#ifndef AXIS_RELEASE_MUSIC_H
#define AXIS_RELEASE_MUSIC_H

#include <glib.h>

G_BEGIN_DECLS

/**
 * AxisMusicCodec:
 *
 * The codec a name states.  %AXIS_MUSIC_CODEC_LOSSLESS is the word
 * "lossless" with no codec named, settled from the files at import.
 */
typedef enum
{
	AXIS_MUSIC_CODEC_NONE = 0,
	AXIS_MUSIC_CODEC_FLAC,
	AXIS_MUSIC_CODEC_ALAC,
	AXIS_MUSIC_CODEC_APE,
	AXIS_MUSIC_CODEC_WAVPACK,
	AXIS_MUSIC_CODEC_WAV,
	AXIS_MUSIC_CODEC_MP3,
	AXIS_MUSIC_CODEC_AAC,
	AXIS_MUSIC_CODEC_OPUS,
	AXIS_MUSIC_CODEC_VORBIS,
	AXIS_MUSIC_CODEC_WMA,
	AXIS_MUSIC_CODEC_LOSSLESS
} AxisMusicCodec;

#define AXIS_MUSIC_N_CODECS (AXIS_MUSIC_CODEC_LOSSLESS + 1)

/* "flac", "alac", "ape", "wavpack", "wav", "mp3", "aac", "opus", "vorbis",
 * "wma", "lossless"; "" for none: stable (tests, logs). */
const gchar *
axis_music_codec_name(AxisMusicCodec codec);

/* Whether the codec is lossless (FLAC, ALAC, APE, WavPack, WAV, "lossless"). */
gboolean
axis_music_codec_lossless(AxisMusicCodec codec);

/**
 * AxisMusicSource:
 *
 * Where a release says its audio came from.  The live sources are FM to
 * LINE.
 */
typedef enum
{
	AXIS_MUSIC_SOURCE_NONE = 0,
	AXIS_MUSIC_SOURCE_CD,
	AXIS_MUSIC_SOURCE_CDS,
	AXIS_MUSIC_SOURCE_CDM,
	AXIS_MUSIC_SOURCE_CDEP,
	AXIS_MUSIC_SOURCE_WEB,
	AXIS_MUSIC_SOURCE_VINYL,
	AXIS_MUSIC_SOURCE_LP,
	AXIS_MUSIC_SOURCE_VLS,
	AXIS_MUSIC_SOURCE_TAPE,
	AXIS_MUSIC_SOURCE_DVD,
	AXIS_MUSIC_SOURCE_DVDA,
	AXIS_MUSIC_SOURCE_SACD,
	AXIS_MUSIC_SOURCE_BLURAY,
	AXIS_MUSIC_SOURCE_HDDVD,
	AXIS_MUSIC_SOURCE_FM,
	AXIS_MUSIC_SOURCE_SAT,
	AXIS_MUSIC_SOURCE_CABLE,
	AXIS_MUSIC_SOURCE_DAB,
	AXIS_MUSIC_SOURCE_SBD,
	AXIS_MUSIC_SOURCE_AUD,
	AXIS_MUSIC_SOURCE_LINE
} AxisMusicSource;

#define AXIS_MUSIC_N_SOURCES (AXIS_MUSIC_SOURCE_LINE + 1)

/* "CD", "CDS", ..., "LINE" as the scene writes them; "" for none. */
const gchar *
axis_music_source_name(AxisMusicSource source);

/* Whether the source is a broadcast or a recording at a concert (FM to
 * LINE). */
gboolean
axis_music_source_live(AxisMusicSource source);

/**
 * AxisMusicMark:
 *
 * The marks of a kind a name states, as bits of AxisReleaseMusic.marks.
 * %AXIS_MUSIC_MARK_EDITION is any edition's note (deluxe, expanded,
 * anniversary, special, remastered, reissue), with %AXIS_MUSIC_MARK_DELUXE,
 * %AXIS_MUSIC_MARK_REMASTERED or %AXIS_MUSIC_MARK_REISSUE besides when it
 * says one.
 */
typedef enum
{
	AXIS_MUSIC_MARK_SINGLE      = 1 << 0,
	AXIS_MUSIC_MARK_EP          = 1 << 1,
	AXIS_MUSIC_MARK_OST         = 1 << 2,
	AXIS_MUSIC_MARK_LIVE        = 1 << 3,
	AXIS_MUSIC_MARK_BOOTLEG     = 1 << 4,
	AXIS_MUSIC_MARK_VA          = 1 << 5,
	AXIS_MUSIC_MARK_REMASTERED  = 1 << 6,
	AXIS_MUSIC_MARK_REISSUE     = 1 << 7,
	AXIS_MUSIC_MARK_DELUXE      = 1 << 8,
	AXIS_MUSIC_MARK_DISCOGRAPHY = 1 << 9,
	AXIS_MUSIC_MARK_DEMO        = 1 << 10,
	AXIS_MUSIC_MARK_REMIX       = 1 << 11,
	AXIS_MUSIC_MARK_EDITION     = 1 << 12
} AxisMusicMark;

#define AXIS_MUSIC_MARKS_ALL ((1u << 13) - 1u)

/* The name of one mark ("single", "ep", "ost", "live", "bootleg", "va",
 * "remastered", "reissue", "deluxe", "discography", "demo", "remix",
 * "edition"); "" for anything else. */
const gchar *
axis_music_mark_name(AxisMusicMark mark);

/**
 * AxisReleaseMusic:
 * @refused: (nullable): static words when the name was not read at all ("it
 *   is longer than 512 bytes", "it is not text"); then nothing else is set
 * @artist: (nullable): the artist part as the name writes it ("The Saltmere
 *   Lights", "Various Artists" for VA); %NULL when the name has none, or
 *   when @joined
 * @album: (nullable): the album, without what was read off it; %NULL for a
 *   discography
 * @album_whole: (nullable): the album with the words that were read off its
 *   end ("Example Lanterns EP", "Summer of 1999"), when any were: a matcher
 *   compares both, since a word that is a mark may be a title's
 * @title_tail: (nullable): of a scene name, the fields after the album that
 *   were not understood, joined with spaces ("Part Two"): the end of an
 *   album whose title holds a hyphen, or words of no meaning
 * @joined: a name whose artist and album the reader cannot tell apart (a
 *   dotted name, read without the wanted artist): @album holds both
 * @edition: (nullable): an edition's note as written ("Deluxe Edition",
 *   "2019 Remaster")
 * @year: a year the name states, 0 for none; for a discography, its first
 * @year_last: the last year of a range ("2009-2021"), 0 for none
 * @date: (nullable): a broadcast's date, YYYY-MM-DD
 * @discs: the number of discs stated ("2CD"), 0 for none
 * @codec: the codec stated
 * @bitrate: a constant bitrate stated, in kbit/s (320, 256, 192, 128), 0
 *   for none
 * @lame: a LAME quality stated (0 for V0, 2 for V2), -1 for none
 * @bit_depth: 16 or 24 when stated, 0 for none
 * @sample_rate: in Hz when stated (44100, 96000), 0 for none
 * @source: the source stated
 * @marks: AxisMusicMark bits
 * @title_marks: those of @marks read off the end of the album's title
 * @image_cue: an image of the whole disc with a cue sheet ("image+cue")
 * @catalogue: (nullable): a catalogue number ("PLC042")
 * @fix: (nullable): DIRFIX, NFOFIX, PROPER, REPACK and the like
 * @language: (nullable): an ISO 639-1 code the name states
 * @group: (nullable): the group, the last field of a scene or dotted name
 * @scene: read as a scene name (fields between hyphens)
 * @unknown: (element-type utf8): what was in brackets and not understood
 */
typedef struct
{
	const gchar     *refused;
	gchar           *artist;
	gchar           *album;
	gchar           *album_whole;
	gchar           *title_tail;
	gboolean         joined;
	gchar           *edition;
	gint             year;
	gint             year_last;
	gchar           *date;
	gint             discs;
	AxisMusicCodec   codec;
	gint             bitrate;
	gint             lame;
	gint             bit_depth;
	gint             sample_rate;
	AxisMusicSource  source;
	guint            marks;
	guint            title_marks;
	gboolean         image_cue;
	gchar           *catalogue;
	gchar           *fix;
	gchar           *language;
	gchar           *group;
	gboolean         scene;
	GPtrArray       *unknown;
} AxisReleaseMusic;

/**
 * axis_release_music_parse:
 * @name: (nullable): a release name
 *
 * Returns: (transfer full): what the name says (never %NULL; see @refused)
 */
AxisReleaseMusic *
axis_release_music_parse(const gchar *name);

/**
 * axis_release_music_parse_for:
 * @name: (nullable): a release name
 * @artist: (nullable): the album's artist that is looked for
 *
 * As axis_release_music_parse(), and a name that begins with @artist (its
 * spaces written as underscores, dots or spaces, whatever the case) has that
 * for its artist part: a hyphen inside the artist ("Kestrel-Example") is
 * then the artist's, and a dotted name is split after it.  Without the
 * artist nothing tells them from the hyphen between fields.
 *
 * Returns: (transfer full): what the name says (never %NULL; see @refused)
 */
AxisReleaseMusic *
axis_release_music_parse_for(
	const gchar *name,
	const gchar *artist
);

void
axis_release_music_free(AxisReleaseMusic *music);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisReleaseMusic, axis_release_music_free)

/* One line naming every field found, for logs and test messages. */
gchar *
axis_release_music_describe(const AxisReleaseMusic *music);

G_END_DECLS

#endif /* AXIS_RELEASE_MUSIC_H */
