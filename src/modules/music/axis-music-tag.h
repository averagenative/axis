/*
 * axis-music-tag.h - a song's tags, written with ffmpeg into a new file and
 * proven before the file is used
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 1c's tags; design.md section 8.)  The import of
 * an album places each song as a copy that ffmpeg writes from the
 * download's file with Axis's tags (a stream copy, `-c copy`): this builds
 * the fields of each container from a fixed table of keys, cleans every
 * value from MusicBrainz, runs ffmpeg and ffprobe in the helpers' sandbox
 * with descriptors only, and proves the written file the same audio before
 * the import may give it a name.  Nothing here opens a file by its name or
 * writes the database.
 */

#ifndef AXIS_MUSIC_TAG_H
#define AXIS_MUSIC_TAG_H

#include <gio/gio.h>
#include <glib.h>
#include <sys/stat.h>

G_BEGIN_DECLS

/* The most bytes of one value written. */
#define AXIS_MUSIC_TAG_VALUE_MAX 1000

/* The most streams a file Axis writes may have. */
#define AXIS_MUSIC_TAG_MAX_STREAMS 16

/* The most bytes of ffmpeg's lines of hashes read. */
#define AXIS_MUSIC_TAG_HASH_CAP (64 * 1024)

/* The containers Axis writes tags into. */
typedef enum
{
	AXIS_MUSIC_TAG_NONE = 0,
	AXIS_MUSIC_TAG_MP3,		/* ID3v2.3 */
	AXIS_MUSIC_TAG_FLAC,	/* Vorbis comments */
	AXIS_MUSIC_TAG_OGG,		/* Vorbis comments on the audio stream (Vorbis, Opus, FLAC in Ogg) */
	AXIS_MUSIC_TAG_M4A		/* MP4 atoms (AAC, ALAC) */
} AxisMusicTagKind;

/**
 * AxisMusicTagFields:
 *
 * What Axis owns of a song's tags, from MusicBrainz and the matched
 * release (all text nullable; numbers 0 when not known).  Each value is
 * cleaned when the command is built (axis_music_tag_clean()).
 */
typedef struct
{
	gchar    *title;
	gchar    *artist;
	gchar    *album_artist;
	gchar    *album;
	gint      track;
	gint      track_total;
	gint      disc;
	gint      disc_total;
	gchar    *date;		/* YYYY, YYYY-MM or YYYY-MM-DD */
	gchar    *original_date;	/* the same */
	gchar    *release_id;
	gchar    *group_id;
	gchar    *recording_id;
	gchar    *release_track_id;
	gchar    *artist_id;		/* only of a credit of one artist */
	gchar    *album_artist_id;	/* the same */
	gchar    *release_type;
	gchar    *release_status;
	gchar    *media;
	gchar    *barcode;
	gchar    *catalogue;
	gchar    *label;
	gboolean  compilation;
} AxisMusicTagFields;

void
axis_music_tag_fields_clear(AxisMusicTagFields *fields);

/* One tag as the command writes it: @value %NULL clears the key. */
typedef struct
{
	const gchar *key;
	gchar       *value;
} AxisMusicTagPair;

/* @value cleaned: valid UTF-8 or nothing, control characters (C0, DEL,
 * C1) and the bidirectional controls removed, spaces at either end
 * trimmed, cut to AXIS_MUSIC_TAG_VALUE_MAX bytes at a character's boundary.
 * %NULL when nothing is left. */
gchar *
axis_music_tag_clean(const gchar *value);

/* Whether @text is a MusicBrainz id: a UUID in lower case. */
gboolean
axis_music_tag_uuid_valid(const gchar *text);

/* Whether @text is YYYY, YYYY-MM or YYYY-MM-DD (a year from 1000). */
gboolean
axis_music_tag_date_valid(const gchar *text);

/**
 * axis_music_tag_pairs:
 *
 * The tags of @fields as @kind's container takes them (design.md section
 * 8): each owned key with its cleaned value, or cleared when it has none,
 * in a fixed order.
 *
 * Returns: (transfer full) (element-type AxisMusicTagPair): the pairs
 */
GPtrArray *
axis_music_tag_pairs(
	AxisMusicTagKind          kind,
	const AxisMusicTagFields *fields
);

/**
 * axis_music_tag_write_argv:
 * @ffmpeg: the program and any words before its arguments, ended by %NULL
 * @no_xing: (MP3) the download's file has no LAME frame: none is written
 * @id3v1: (MP3) the download's file ends with an ID3v1 tag: so does the
 *   written one (with Axis's values), so that ffprobe's estimate of a
 *   length made from the file's size is the same for both
 *
 * ffmpeg's command: the download's file as descriptor 3, the written file
 * as descriptor 4, a stream copy with the download's tags and chapters, and
 * one `-metadata key=value` for each pair ("key=" to clear it).  Each value
 * is in the one argument with its key.
 *
 * Returns: (transfer full): the command, ended by %NULL
 */
gchar **
axis_music_tag_write_argv(
	const gchar *const *ffmpeg,
	AxisMusicTagKind    kind,
	gboolean            no_xing,
	gboolean            id3v1,
	GPtrArray          *pairs
);

/* ── Axis's own reader of a song's tags (axis-music-tag-read.c) ─────── */

/* The most bytes of a file that one survey reads, in all. */
#define AXIS_MUSIC_TAG_SURVEY_CAP (16 * 1024 * 1024)

/* The most ID3v2 frames, FLAC metadata blocks, Vorbis comments or Ogg
 * pages one survey reads. */
#define AXIS_MUSIC_TAG_SURVEY_ITEMS 4096

/**
 * AxisMusicTagReadAt:
 * @data: the caller's
 * @offset: where to read, in bytes from the file's start
 * @buffer: (out caller-allocates): filled with @length bytes
 *
 * Reads @length bytes of the file at @offset.  The survey never asks for a
 * byte past the size it was given.
 *
 * Returns: %FALSE when they cannot be read
 */
typedef gboolean (*AxisMusicTagReadAt)(
	gpointer  data,
	guint64   offset,
	guint8   *buffer,
	gsize     length
);

/**
 * AxisMusicTagSurvey:
 * @id3v1: (MP3) the file ends with an ID3v1 tag
 * @xing: (MP3) the first frame of the audio is a Xing or Info frame
 * @lame: (MP3) and it holds an encoder's delay and padding (LAME's tag, as
 *   LAME and ffmpeg write it)
 * @lame_delay, @lame_padding: those, in samples
 *
 * What Axis's own reader found in a file besides what ffprobe shows.
 */
typedef struct
{
	gboolean id3v1;
	gboolean xing;
	gboolean lame;
	guint    lame_delay;
	guint    lame_padding;
} AxisMusicTagSurvey;

/**
 * axis_music_tag_survey:
 * @kind: the file's container (axis_music_tag_kind())
 * @read_at: reads the file
 * @read_data: (closure read_at)
 * @size: the file's size
 * @pairs: (nullable) (element-type AxisMusicTagPair): what Axis writes or
 *   clears (axis_music_tag_pairs()): a frame or a comment of one of their
 *   keys is replaced or removed by the write, whatever it holds
 * @survey: (out): what was found
 * @why: (out) (transfer full): on %FALSE, why the song is filed as it came,
 *   naming the frame or the comment
 *
 * Do no harm (design.md section 8, What ffmpeg keeps): reads the tags of
 * @kind's container that ffprobe does not show as they are, and says no
 * when the write would lose or change one of them.  In an MP3, every
 * ID3v2 frame (versions 2.2, 2.3 and 2.4, unsynchronisation and the
 * extended header read) must be one that ffmpeg was measured to keep as it
 * is, or one of Axis's own keys; a text frame holds one value and appears
 * once; a TXXX frame's name appears once and is no name that ffmpeg writes
 * as another frame.  In a FLAC or Ogg file, no Vorbis comment repeats its
 * name or lacks one, none is one that ffmpeg renames or takes for
 * something else, and a FLAC file has no metadata block that ffmpeg drops.
 * M4A is not read (its limits are in the guide).  Reads at most
 * AXIS_MUSIC_TAG_SURVEY_CAP bytes and AXIS_MUSIC_TAG_SURVEY_ITEMS items,
 * every length checked against the bytes left, without recursion.
 *
 * Returns: %TRUE when the write keeps everything it does not own
 */
gboolean
axis_music_tag_survey(
	AxisMusicTagKind     kind,
	AxisMusicTagReadAt   read_at,
	gpointer             read_data,
	guint64              size,
	GPtrArray           *pairs,
	AxisMusicTagSurvey  *survey,
	gchar              **why
);

/**
 * axis_music_tag_survey_gapless:
 * @survey: (out): @id3v1, @xing, @lame and its numbers
 *
 * Of an MP3 file (a written one), only where its audio starts and whether
 * its first frame holds LAME's delay and padding, by the same reader; no
 * frame is judged.
 *
 * Returns: %FALSE when the file's start cannot be read
 */
gboolean
axis_music_tag_survey_gapless(
	AxisMusicTagReadAt   read_at,
	gpointer             read_data,
	guint64              size,
	AxisMusicTagSurvey  *survey
);

/* Why an MP3's gapless information (LAME's delay and padding, read by
 * Axis, the same with any ffmpeg) differs between @before and @after, or
 * %NULL when it does not. */
gchar *
axis_music_tag_gapless_differ(
	const AxisMusicTagSurvey *before,
	const AxisMusicTagSurvey *after
);

/* ffprobe's command over descriptor 3: the container, each stream with its
 * packets counted and its header hashed, the chapters and the tags, as
 * JSON. */
gchar **
axis_music_tag_probe_argv(const gchar *const *ffprobe);

/* ffmpeg's command that hashes every stream of descriptor 3 by a stream
 * copy (SHA-256 of the payloads, one line each); with @decode, the audio is
 * also decoded in the same reading, ending at its first error. */
gchar **
axis_music_tag_hash_argv(
	const gchar *const *ffmpeg,
	gboolean            decode
);

/* One stream, as ffprobe gave it. */
typedef struct
{
	gint64      index;
	gchar      *type;		/* "audio", "video", ... */
	gchar      *codec;
	gint64      sample_rate;
	gint64      channels;
	gboolean    picture;		/* an attached picture */
	gchar      *header_hash;	/* extradata's, nullable */
	gint64      packets;		/* -1 not counted */
	gboolean    has_start;
	gdouble     start;
	gboolean    has_duration;
	gdouble     duration;
	GHashTable *tags;		/* lower-case key -> value */
} AxisMusicTagStream;

/* A file, as ffprobe gave it. */
typedef struct
{
	gchar      *format;
	GPtrArray  *streams;		/* AxisMusicTagStream */
	guint       chapters;
	GHashTable *tags;		/* lower-case key -> value */
} AxisMusicTagProbe;

void
axis_music_tag_probe_free(AxisMusicTagProbe *probe);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisMusicTagProbe, axis_music_tag_probe_free)

/**
 * axis_music_tag_probe_read:
 * @problem: (out) (transfer full) (optional): why it was refused
 *
 * Reads ffprobe's answer (axis_music_tag_probe_argv()), within the bounded
 * JSON reader's limits and at most AXIS_MUSIC_TAG_MAX_STREAMS streams.
 *
 * Returns: (transfer full) (nullable): what it says, %NULL when it is not
 *   such an answer
 */
AxisMusicTagProbe *
axis_music_tag_probe_read(
	const gchar  *data,
	gsize         length,
	gchar       **problem
);

/**
 * axis_music_tag_hashes_read:
 * @n: the number of streams
 *
 * Reads the stream hashes (axis_music_tag_hash_argv()): one line
 * "k,type,SHA256=hex" for each stream 0 to @n - 1.
 *
 * Returns: (transfer full) (nullable): the hashes in lower case, %NULL
 *   when the text is not that
 */
gchar **
axis_music_tag_hashes_read(
	const gchar *data,
	gsize        length,
	guint        n
);

/* The first audio stream of @probe, or %NULL. */
const AxisMusicTagStream *
axis_music_tag_first_audio(const AxisMusicTagProbe *probe);

/* Which container @probe is, for writing; AXIS_MUSIC_TAG_NONE with *@why
 * when Axis does not write tags into it. */
AxisMusicTagKind
axis_music_tag_kind(
	const AxisMusicTagProbe  *probe,
	gchar                   **why
);

/**
 * axis_music_tag_compare:
 *
 * The proof of design.md section 8, step 3, between the download's file
 * (@before) and the written one (@after): the same container and streams,
 * each with the same kind, codec, rate, channels, picture flag, header,
 * packet count and hash (@before_hashes, @after_hashes), the same start and
 * duration of each audio stream, the same chapters; each pair read back,
 * each cleared key gone, every other tag as it was (but the writer's own).
 *
 * Returns: (transfer full) (nullable): %NULL when proven, else why not
 */
gchar *
axis_music_tag_compare(
	AxisMusicTagKind          kind,
	const AxisMusicTagProbe  *before,
	gchar                   **before_hashes,
	const AxisMusicTagProbe  *after,
	gchar                   **after_hashes,
	GPtrArray                *pairs
);

/**
 * AxisMusicTagTools:
 * @ffmpeg, @ffprobe: (nullable): the programs' commands, ended by %NULL;
 *   %NULL when one is not installed
 * @timeout_ms: the limit of a run (0: 120 seconds)
 * @cancellable: (nullable): kills a run
 * @sandbox_read: (nullable): more files a stand-in for a program may read
 *   (tests), ended by %NULL
 */
typedef struct
{
	const gchar *const *ffmpeg;
	const gchar *const *ffprobe;
	guint               timeout_ms;
	GCancellable       *cancellable;
	const gchar *const *sandbox_read;
} AxisMusicTagTools;

/**
 * axis_music_tag_write:
 * @source: the download's file, open for reading
 * @out: the new, empty file, open for reading and writing
 * @proven: (out): on %TRUE, what @out was when it was proven (fstat() of
 *   it right after ffmpeg wrote it, and found the same after the proof)
 * @why: (out) (transfer full): on %FALSE, why the file was not written, a
 *   sentence fragment ("ffmpeg is not installed")
 *
 * The whole write of design.md section 8: probe and hash @source, refuse
 * what Axis does not write (axis_music_tag_survey() among it), write @out
 * with ffmpeg, then probe, hash and decode it and compare.  The proof's
 * runs get @out again opened for reading only, never @out itself, and @out
 * must be the same file of the same size and times after them.  Blocks.
 *
 * Returns: %TRUE when @out holds the written file, proven
 */
gboolean
axis_music_tag_write(
	const AxisMusicTagTools  *tools,
	const AxisMusicTagFields *fields,
	gint                      source,
	gint                      out,
	struct stat              *proven,
	gchar                   **why
);

G_END_DECLS

#endif /* AXIS_MUSIC_TAG_H */
