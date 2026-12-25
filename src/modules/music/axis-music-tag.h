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
	GPtrArray          *pairs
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
 * @why: (out) (transfer full): on %FALSE, why the file was not written, a
 *   sentence fragment ("ffmpeg is not installed")
 *
 * The whole write of design.md section 8: probe and hash @source, refuse
 * what Axis does not write, write @out with ffmpeg, then probe, hash and
 * decode it and compare.  Blocks.
 *
 * Returns: %TRUE when @out holds the written file, proven
 */
gboolean
axis_music_tag_write(
	const AxisMusicTagTools  *tools,
	const AxisMusicTagFields *fields,
	gint                      source,
	gint                      out,
	gchar                   **why
);

G_END_DECLS

#endif /* AXIS_MUSIC_TAG_H */
