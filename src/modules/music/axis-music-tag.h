/*
 * axis-music-tag.h - a song's tags, written by Axis into a new MP3 or FLAC
 * file that keeps every other byte, and proven so before the file is used
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 1c's tags; design.md section 8.)  The import of
 * an album places each MP3 or FLAC song as a copy that this writes from the
 * download's file: a new ID3v2 tag (MP3) or new metadata (FLAC) with Axis's
 * values in the fields it owns, every frame, block and comment it does not
 * own copied byte for byte and in order, then the download's bytes after
 * its tag region, verbatim.  The written file is then read back and proven
 * (its audio, everything not owned, each owned value, its size) before the
 * import may give it a name.  Nothing here runs a program, opens a file by
 * its name or writes the database.
 */

#ifndef AXIS_MUSIC_TAG_H
#define AXIS_MUSIC_TAG_H

#include <gio/gio.h>
#include <glib.h>
#include <sys/stat.h>

G_BEGIN_DECLS

/* The most bytes of one value written. */
#define AXIS_MUSIC_TAG_VALUE_MAX 1000

/* The most bytes of a file's tag region read (an MP3's ID3v2 tag, a FLAC
 * file's metadata), and of the region written. */
#define AXIS_MUSIC_TAG_REGION_CAP (16 * 1024 * 1024)

/* The most ID3v2 frames, FLAC metadata blocks or Vorbis comments read. */
#define AXIS_MUSIC_TAG_ITEMS 4096

/* The padding of each written tag region, in bytes. */
#define AXIS_MUSIC_TAG_PADDING 4096

/* The most ids of a credit's artists written (26 ids joined by "/" fit
 * AXIS_MUSIC_TAG_VALUE_MAX), and the most release types. */
#define AXIS_MUSIC_TAG_IDS_MAX 26
#define AXIS_MUSIC_TAG_TYPES_MAX 8

/* How many bytes after an MP3's tag its first Layer III frame is looked
 * for in. */
#define AXIS_MUSIC_TAG_SYNC_WINDOW (64 * 1024)

/* The piece of the audio copied or compared at a time. */
#define AXIS_MUSIC_TAG_CHUNK (1024 * 1024)

/* The longest comment block FLAC allows (its length has 24 bits). */
#define AXIS_MUSIC_TAG_FLAC_BLOCK_MAX 0xffffff

/* Why a song of another format is filed as it came. */
#define AXIS_MUSIC_TAG_NOT_WRITTEN "Axis writes tags into MP3 and FLAC files only"

/* The containers Axis writes tags into. */
typedef enum
{
	AXIS_MUSIC_TAG_NONE = 0,
	AXIS_MUSIC_TAG_MP3,	/* an ID3v2.3 or 2.4 tag */
	AXIS_MUSIC_TAG_FLAC	/* Vorbis comments */
} AxisMusicTagKind;

/**
 * AxisMusicTagFields:
 *
 * What Axis owns of a song's tags, from MusicBrainz and the matched
 * release (all text nullable; numbers 0 when not known; the lists
 * %NULL-terminated or %NULL).  Each value is cleaned when the plan is made
 * (axis_music_tag_clean()).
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
	gchar   **artist_ids;		/* every artist of the track's credit, in its order */
	gchar   **album_artist_ids;	/* the same, of the album's credit */
	gchar   **release_types;	/* the group's primary type, then its secondary types */
	gchar    *release_status;
	gchar    *media;
	gchar    *barcode;
	gchar    *catalogue;
	gchar    *label;
	gboolean  compilation;
} AxisMusicTagFields;

void
axis_music_tag_fields_clear(AxisMusicTagFields *fields);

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

/* ── What Axis writes (axis-music-tag.c) ────────────────────────── */

/**
 * AxisMusicTagValue:
 * @id: (MP3) the frame's id, such as "TIT2", "TXXX" or "UFID"; (FLAC) the
 *   comment's name, such as "TITLE"
 * @desc: (MP3) a TXXX frame's description or a UFID frame's owner; %NULL
 *   otherwise
 * @value: the value written, cleaned (UTF-8); for a list in ID3v2.4, its
 *   values separated by NUL bytes, as 2.4 writes several values in one
 *   frame
 * @length: @value's bytes (its NULs among them), without its terminator
 */
typedef struct
{
	const gchar *id;
	const gchar *desc;
	gchar       *value;
	gsize        length;
} AxisMusicTagValue;

/**
 * AxisMusicTagPlan:
 * @kind: the container
 * @version: (MP3) the ID3v2 version written, 3 or 4; 0 for FLAC
 * @values: (element-type AxisMusicTagValue): what is written, in order
 * @other_release: whether the file describes another release than Axis's
 *   (its own release id absent, or not Axis's)
 *
 * What Axis writes into one file and which keys it owns there (design.md
 * section 8, What Axis writes): the fields with a value, and, when the file
 * describes another release, the fields of the release without one, which
 * are removed.
 */
typedef struct
{
	AxisMusicTagKind  kind;
	guint             version;
	GPtrArray        *values;
	gboolean          other_release;
	guint32           owned;	/* (private) a bit for each field owned */
} AxisMusicTagPlan;

/* The plan for a file of @kind and @version, given whether it describes
 * another release (axis_music_tag_file_of_release()). */
AxisMusicTagPlan *
axis_music_tag_plan_new(
	AxisMusicTagKind          kind,
	guint                     version,
	const AxisMusicTagFields *fields,
	gboolean                  other_release
);

void
axis_music_tag_plan_free(AxisMusicTagPlan *plan);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisMusicTagPlan, axis_music_tag_plan_free)

/* Whether an ID3v2 frame @id is the plan's: a text frame by its id, a TXXX
 * frame by its description @desc (ASCII case ignored), a UFID frame by its
 * owner @desc (exactly). */
gboolean
axis_music_tag_plan_owns_frame(
	const AxisMusicTagPlan *plan,
	const gchar            *id,
	const gchar            *desc
);

/* Whether a Vorbis comment named @name is the plan's (ASCII case
 * ignored). */
gboolean
axis_music_tag_plan_owns_comment(
	const AxisMusicTagPlan *plan,
	const gchar            *name
);

/* ── Axis's reader of a song's tag region (axis-music-tag-read.c) ── */

/**
 * AxisMusicTagReadAt:
 * @data: the caller's
 * @offset: where to read, in bytes from the file's start
 * @buffer: (out caller-allocates): filled with @length bytes
 *
 * Reads @length bytes of the file at @offset.  The reader never asks for
 * a byte past the size it was given.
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
 * AxisMusicTagItem:
 * @offset: where it starts in the tag region
 * @length: its bytes, its header (or a comment's length) among them
 * @id: (MP3) the frame's id; (FLAC) empty
 * @type: (FLAC block) the block's type
 * @desc: (nullable): a TXXX frame's description (UTF-8), a UFID frame's
 *   owner, a Vorbis comment's name (when it is one: ASCII from 0x20 to 0x7d
 *   without '='); %NULL otherwise
 *
 * One ID3v2 frame, FLAC metadata block or Vorbis comment, as it is in the
 * file.
 */
typedef struct
{
	guint32  offset;
	guint32  length;
	gchar    id[5];
	guint8   type;
	gchar   *desc;
} AxisMusicTagItem;

/**
 * AxisMusicTagFile:
 * @kind: what the bytes are
 * @version: (MP3) the ID3v2 tag's version, 3 or 4, 0 without a tag
 * @size: the file's size
 * @audio: where the bytes kept as they are begin: the tag region's length
 * @region: the tag region, bytes 0 to @audio
 * @frames: (MP3) (element-type AxisMusicTagItem): each frame, in order
 * @blocks: (FLAC) (element-type AxisMusicTagItem): each metadata block
 * @comment_block: (FLAC) the index of the comment block in @blocks, or -1
 * @vendor: (FLAC) where the comment block's vendor string starts in
 *   @region (at its length), when there is a comment block
 * @vendor_length: (FLAC) its bytes, the 4 of its length among them
 * @comments: (FLAC) (element-type AxisMusicTagItem): each comment, at its
 *   length, in order
 */
typedef struct
{
	AxisMusicTagKind  kind;
	guint             version;
	guint64           size;
	guint64           audio;
	guint8           *region;
	GArray           *frames;
	GArray           *blocks;
	gint              comment_block;
	guint32           vendor;
	guint32           vendor_length;
	GArray           *comments;
} AxisMusicTagFile;

void
axis_music_tag_file_free(AxisMusicTagFile *file);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisMusicTagFile, axis_music_tag_file_free)

/**
 * axis_music_tag_file_read:
 * @read_at: reads the file
 * @read_data: (closure read_at)
 * @size: the file's size
 * @why: (out) (transfer full): on %NULL, why Axis does not write the file,
 *   a sentence fragment ("it has an ID3v2.2 tag")
 *
 * Reads what a file is and its tag region, and refuses anything that Axis
 * cannot account for byte for byte (design.md section 8, MP3 and FLAC).
 * Reads at most AXIS_MUSIC_TAG_REGION_CAP bytes of region (a larger one is
 * refused from its header, before it is read), AXIS_MUSIC_TAG_ITEMS items,
 * and a window of AXIS_MUSIC_TAG_SYNC_WINDOW bytes after an MP3's tag;
 * every length is checked against the bytes left, and nothing recurses.
 *
 * Returns: (transfer full) (nullable): the file, %NULL when Axis does not
 *   write it
 */
AxisMusicTagFile *
axis_music_tag_file_read(
	AxisMusicTagReadAt   read_at,
	gpointer             read_data,
	guint64              size,
	gchar              **why
);

/* Whether @file is of the release @release_id (a MusicBrainz id): it has
 * a release id of its own, under any of the keys Axis owns for it, and every
 * one of them reads as @release_id.  %FALSE when it has none, when one is
 * another or cannot be read, and when @release_id is no id. */
gboolean
axis_music_tag_file_of_release(
	const AxisMusicTagFile *file,
	const gchar            *release_id
);

/* (The three readers below read a frame exactly as Axis writes it, for the
 * proof of what it wrote: a value with a terminator after it, as ffmpeg and
 * many taggers end theirs, is refused.  No value of a download's frames is
 * read with them; its release id is read allowing one terminator, by
 * axis_music_tag_file_of_release().) */

/* The text of an ID3v2 text frame's @body (its encoding byte, then one
 * text without a terminator) as UTF-8; %NULL when it is not that. */
gchar *
axis_music_tag_id3_text(
	const guint8 *body,
	gsize         length
);

/* A TXXX frame's @body: its description and its value (the value without a
 * terminator); %FALSE when it is not that. */
gboolean
axis_music_tag_id3_user_text(
	const guint8  *body,
	gsize          length,
	gchar        **desc,
	gchar        **value
);

/* A TXXX frame's @body as ID3v2.4 writes several values: its description,
 * then its values in encoding 0 or 3 separated by NUL bytes (the last
 * without a terminator), as UTF-8 in *@values joined by NUL bytes, *@length
 * of them; one value in any encoding as axis_music_tag_id3_user_text()
 * reads it.  %FALSE when it is not that. */
gboolean
axis_music_tag_id3_user_list(
	const guint8  *body,
	gsize          length,
	gchar        **desc,
	gchar        **values,
	gsize         *values_length
);

/* A UFID frame's @body: its owner and its id (ASCII); %FALSE when it is not
 * that. */
gboolean
axis_music_tag_id3_ufid(
	const guint8  *body,
	gsize          length,
	gchar        **owner,
	gchar        **id
);

/* ── The writer and its proof (axis-music-tag-write.c) ──────────── */

/**
 * axis_music_tag_region_new:
 * @file: the download's file, read
 * @plan: what Axis writes (of @file's kind and, for an MP3, of the version
 *   the file keeps: its own, or 3 without a tag)
 * @length: (out): the region's length
 * @why: (out) (transfer full): on %NULL, why not
 *
 * The new tag region of design.md section 8: for an MP3, an ID3v2 tag of
 * @plan's version with Axis's frames, then every frame of @file that Axis
 * does not own, byte for byte and in order, then the padding; for a FLAC
 * file, "fLaC", the STREAMINFO block, a comment block with the download's
 * vendor, Axis's comments and every comment it does not own, every other
 * block but the padding, then one padding block, last.
 *
 * Returns: (transfer full) (nullable): the region
 */
guint8 *
axis_music_tag_region_new(
	const AxisMusicTagFile  *file,
	const AxisMusicTagPlan  *plan,
	gsize                   *length,
	gchar                  **why
);

/**
 * axis_music_tag_prove:
 * @before: the download's file, read
 * @after: the written file, read by the same reader
 * @plan: what was to be written
 *
 * Steps 2 and 3 of the proof (design.md section 8): everything of @before
 * that Axis does not own is in @after, the same bytes in the same order,
 * and nothing else but Axis's own and the padding; and each owned frame or
 * comment of @after, decoded, is exactly the value planned, in order, and
 * no other is there.
 *
 * Returns: (transfer full) (nullable): %NULL when proven, else why not
 */
gchar *
axis_music_tag_prove(
	const AxisMusicTagFile *before,
	const AxisMusicTagFile *after,
	const AxisMusicTagPlan *plan
);

/**
 * axis_music_tag_audio_begins:
 * @read_at: reads the download's file
 * @read_data: (closure read_at)
 * @size: its size
 * @file: the file as axis_music_tag_file_read() read it
 *
 * The proof's second way of finding where the download's audio begins,
 * which shares no code with the reader: for an MP3, the end of its ID3v2 tag
 * by the tag's header, then zeros and an MPEG audio Layer III frame's
 * header that is valid, and the next one where that frame ends; for FLAC,
 * the end of its metadata by the blocks' headers, then a first frame whose
 * header is valid, numbered 0, consistent with STREAMINFO, and of the right
 * CRC-8.
 *
 * Returns: %TRUE when it begins at @file's @audio
 */
gboolean
axis_music_tag_audio_begins(
	AxisMusicTagReadAt      read_at,
	gpointer                read_data,
	guint64                 size,
	const AxisMusicTagFile *file
);

/* Tests only: the writer spoils what it writes in one way, so that a test
 * can show the proof (or, for the last, the volume layer's reading back)
 * refusing it. */
typedef enum
{
	AXIS_MUSIC_TAG_TAMPER_NONE = 0,
	AXIS_MUSIC_TAG_TAMPER_AUDIO_BYTE,	/* one byte of the audio changed */
	AXIS_MUSIC_TAG_TAMPER_AUDIO_END,	/* the audio's last 1,024 bytes left out */
	AXIS_MUSIC_TAG_TAMPER_SWAP,		/* two kept frames or comments swapped */
	AXIS_MUSIC_TAG_TAMPER_PICTURE_BYTE,	/* one byte of a picture changed */
	AXIS_MUSIC_TAG_TAMPER_OWNED_VALUE,	/* one byte of an owned value changed */
	AXIS_MUSIC_TAG_TAMPER_KEPT_SOURCE,	/* one byte of a kept item changed in the reader's
						 * copy of the download, before it is copied */
	AXIS_MUSIC_TAG_TAMPER_AFTER_PROOF	/* one byte of the written file's audio changed after
						 * the proof, before its fstat() (as a fault of the
						 * memory or the disk would, with no stat to show) */
} AxisMusicTagTamper;

/* Tests only: called as each step of a write begins ("read", "write",
 * "proof"), after each piece of the audio copied ("copied") and compared
 * ("compared"), and once the file is proven ("proven"). */
typedef void (*AxisMusicTagProgress)(
	gpointer     data,
	const gchar *step
);

/**
 * AxisMusicTagOptions:
 * @expected: what the import's probe says the file is: the bytes must say
 *   the same (AXIS_MUSIC_TAG_NONE takes what they say)
 * @cancellable: (nullable): stops the write within one piece of the audio
 * @tamper: tests only
 * @progress: (nullable): tests only
 * @progress_data: (closure progress)
 */
typedef struct
{
	AxisMusicTagKind      expected;
	GCancellable         *cancellable;
	AxisMusicTagTamper    tamper;
	AxisMusicTagProgress  progress;
	gpointer              progress_data;
} AxisMusicTagOptions;

/**
 * axis_music_tag_write:
 * @source: the download's file, open for reading
 * @out: the new, empty file, open for reading and writing
 * @proven: (out): on %TRUE, fstat() of @out as it was proven
 * @sha256: (out) (transfer full): on %TRUE, the SHA-256 (in hexadecimal) of
 *   the bytes proven, in the file's order: the new tag region as it was read
 *   back from @out, then the audio as the comparison read it from @source.
 *   Whoever places @out reads it back and compares (the volume layer's
 *   axis_volume_write_written_temp())
 * @why: (out) (transfer full): on %FALSE, why the file was not written, a
 *   sentence fragment; "it was stopped" when @cancellable was cancelled
 *
 * The whole write of design.md section 8: reads @source, refuses what Axis
 * does not write, writes @out (the new tag region, then @source's bytes
 * after its own, in pieces of AXIS_MUSIC_TAG_CHUNK), then proves @out from
 * the disk: its size the predicted one; where @source's audio begins, found
 * again by a second method of its own; @source's tag region read anew from
 * its file, the same bytes; @out's tag region read anew and proven against
 * it (axis_music_tag_prove()); its audio compared byte for byte with
 * @source's.  Blocks.
 *
 * Returns: %TRUE when @out holds the written file, proven
 */
gboolean
axis_music_tag_write(
	const AxisMusicTagOptions *options,
	const AxisMusicTagFields  *fields,
	gint                       source,
	gint                       out,
	struct stat               *proven,
	gchar                    **sha256,
	gchar                    **why
);

G_END_DECLS

#endif /* AXIS_MUSIC_TAG_H */
