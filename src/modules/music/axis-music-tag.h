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
 * AxisMusicTagRefusal:
 *
 * Why a file was not written, or not read, as a code beside the sentence:
 * who counts files by reason, or tells a file that Axis does not write from
 * a fault of the writer, of a file or of a disk, does it by this and never
 * by the words.  Three kinds, in this order: what the file is; what stopped
 * the reading or the writing, which says nothing of what the file is; and
 * the proof's steps (design.md section 8).  A failed step of the proof means
 * that the writer, the memory or a disk is at fault, but for
 * PROOF_AUDIO_START, which is found before a byte is written and is as often
 * the file's own (a first frame that its header's checksum denies).
 */
typedef enum
{
	AXIS_MUSIC_TAG_REFUSAL_NONE = 0,
	/* What the file is. */
	AXIS_MUSIC_TAG_REFUSAL_ID3V22,		/* an ID3v2.2 tag */
	AXIS_MUSIC_TAG_REFUSAL_UNSYNCHRONISED,	/* the tag's flag */
	AXIS_MUSIC_TAG_REFUSAL_EXTENDED_HEADER,
	AXIS_MUSIC_TAG_REFUSAL_FOOTER,
	AXIS_MUSIC_TAG_REFUSAL_TAG_FLAGS,	/* experimental, or a flag not known */
	AXIS_MUSIC_TAG_REFUSAL_FRAME_FLAGS,	/* a frame compressed, encrypted, unsynchronised, ... */
	AXIS_MUSIC_TAG_REFUSAL_PLAIN_SIZE_24,	/* an ID3v2.4 frame's size not synchsafe */
	AXIS_MUSIC_TAG_REFUSAL_ASPI_SEEK,
	AXIS_MUSIC_TAG_REFUSAL_JUNK_BEFORE_AUDIO,	/* MP3: other bytes than zeros, then audio */
	AXIS_MUSIC_TAG_REFUSAL_SECOND_TAG,
	AXIS_MUSIC_TAG_REFUSAL_TAG_AT_END,
	AXIS_MUSIC_TAG_REFUSAL_TOO_LARGE,	/* the region, or a FLAC comment block, as read or as written */
	AXIS_MUSIC_TAG_REFUSAL_TOO_MANY_ITEMS,	/* the same */
	AXIS_MUSIC_TAG_REFUSAL_NO_AUDIO,	/* none found after the tag or the metadata */
	AXIS_MUSIC_TAG_REFUSAL_FLAC_ID3_BEFORE,
	AXIS_MUSIC_TAG_REFUSAL_FLAC_PADDING,	/* a padding block that is not all zeros */
	AXIS_MUSIC_TAG_REFUSAL_FLAC_BLOCKS,	/* its blocks or comments are not as FLAC has them */
	AXIS_MUSIC_TAG_REFUSAL_NOT_MP3_OR_FLAC,
	AXIS_MUSIC_TAG_REFUSAL_OTHER,		/* any other: a tag cut short, a frame past its end, ... */
	/* What stopped it. */
	AXIS_MUSIC_TAG_REFUSAL_STOPPED,		/* the cancellable */
	AXIS_MUSIC_TAG_REFUSAL_READ_FAILED,	/* the file could not be read, or changed while it was */
	AXIS_MUSIC_TAG_REFUSAL_WRITE_FAILED,	/* the new file could not be written (no room, the disk) */
	AXIS_MUSIC_TAG_REFUSAL_REGION_CHANGED,	/* the file's tags are not those of the plan (@region_sha256) */
	/* The proof. */
	AXIS_MUSIC_TAG_REFUSAL_PROOF_SIZE,
	AXIS_MUSIC_TAG_REFUSAL_PROOF_AUDIO_START,	/* the second way found it elsewhere */
	AXIS_MUSIC_TAG_REFUSAL_PROOF_SOURCE_REGION,	/* the source's region, read anew, is not the bytes copied */
	AXIS_MUSIC_TAG_REFUSAL_PROOF_ITEMS,	/* the written region, or an item Axis does not own */
	AXIS_MUSIC_TAG_REFUSAL_PROOF_VALUES,	/* a value Axis owns */
	AXIS_MUSIC_TAG_REFUSAL_PROOF_AUDIO,
	AXIS_MUSIC_TAG_REFUSAL_WRITTEN_UNREADABLE,	/* the new file could not be read back: the disk, not the source */
	AXIS_MUSIC_TAG_N_REFUSALS
} AxisMusicTagRefusal;

/* The code's name, as it is stored and counted by ("id3v22",
 * "proof_audio"); "none" for none. */
const gchar *
axis_music_tag_refusal_name(AxisMusicTagRefusal refusal);

/**
 * AxisMusicTagField:
 *
 * The fields of a song's tags that Axis owns (design.md section 8, What
 * Axis writes), each of which has its keys in the writer's tables.
 */
typedef enum
{
	AXIS_MUSIC_TAG_FIELD_TITLE = 0,
	AXIS_MUSIC_TAG_FIELD_ARTIST,
	AXIS_MUSIC_TAG_FIELD_ALBUM_ARTIST,
	AXIS_MUSIC_TAG_FIELD_ALBUM,
	AXIS_MUSIC_TAG_FIELD_TRACK,
	AXIS_MUSIC_TAG_FIELD_TRACK_TOTAL,	/* FLAC's; in an MP3, part of TRACK's frame */
	AXIS_MUSIC_TAG_FIELD_DISC,
	AXIS_MUSIC_TAG_FIELD_DISC_TOTAL,	/* the same, of DISC's */
	AXIS_MUSIC_TAG_FIELD_DATE,
	AXIS_MUSIC_TAG_FIELD_ORIGINAL,
	AXIS_MUSIC_TAG_FIELD_RELEASE_ID,
	AXIS_MUSIC_TAG_FIELD_GROUP_ID,
	AXIS_MUSIC_TAG_FIELD_RECORDING_ID,
	AXIS_MUSIC_TAG_FIELD_RELEASE_TRACK_ID,
	AXIS_MUSIC_TAG_FIELD_ARTIST_ID,
	AXIS_MUSIC_TAG_FIELD_ALBUM_ARTIST_ID,
	AXIS_MUSIC_TAG_FIELD_RELEASE_TYPE,
	AXIS_MUSIC_TAG_FIELD_RELEASE_STATUS,
	AXIS_MUSIC_TAG_FIELD_MEDIA,
	AXIS_MUSIC_TAG_FIELD_BARCODE,
	AXIS_MUSIC_TAG_FIELD_CATALOGUE,
	AXIS_MUSIC_TAG_FIELD_LABEL,
	AXIS_MUSIC_TAG_FIELD_COMPILATION,
	/* Facts of the release that Axis never has a value for: owned only to
	 * be removed from a file of another release. */
	AXIS_MUSIC_TAG_FIELD_RELEASE_COUNTRY,
	AXIS_MUSIC_TAG_FIELD_ASIN,
	AXIS_MUSIC_TAG_FIELD_SCRIPT,
	AXIS_MUSIC_TAG_FIELD_DISC_ID,
	AXIS_MUSIC_TAG_N_FIELDS
} AxisMusicTagField;

/* @field's bit in a mask of fields (guint32). */
#define AXIS_MUSIC_TAG_BIT(field) (1u << (guint)(field))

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
	gchar    *date;		/* YYYY, YYYY-MM or YYYY-MM-DD: the year of the album's first release,
				 * or a file's own fuller date of that year; never the edition's */
	gchar    *original_date;	/* the same form: the album's first release, as precise as known */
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

/* Whether axis_music_tag_clean() cuts @value: what it gives is not all of
 * it. */
gboolean
axis_music_tag_clean_cuts(const gchar *value);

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
 * @raw: (nullable): the whole frame or comment, which is written as it is: an
 *   old one (axis_music_tag_plan_old()).  @value is then what it says, %NULL
 *   when it cannot be decoded
 */
typedef struct
{
	const gchar *id;
	const gchar *desc;
	gchar       *value;
	gsize        length;
	GBytes      *raw;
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

/**
 * AxisMusicTagKeep:
 * @fields: the fields a write leaves alone (a mask of AXIS_MUSIC_TAG_BIT()):
 *   none of their frames or comments is written or removed, whatever Axis
 *   has a value for and whichever release the file is of.  An MP3's track
 *   number and total are one frame, so that keeping either keeps both; so
 *   are the disc's.
 * @unless_named: %FALSE (the import's rule): a fact of the release that Axis
 *   has no value for is removed from every file not of Axis's release, one
 *   without a release id among them.  %TRUE (a person's own files): only from
 *   a file whose own release id names another release
 *   (axis_music_tag_file_names_other_release()).
 *
 * What a write keeps of a file beyond what Axis does not own.  All zeros is
 * the import's.
 */
typedef struct
{
	guint32  fields;
	gboolean unless_named;
} AxisMusicTagKeep;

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

/* axis_music_tag_file_read(), with the reason's code in *@refusal (NONE when
 * the file is read). */
AxisMusicTagFile *
axis_music_tag_file_read_full(
	AxisMusicTagReadAt    read_at,
	gpointer              read_data,
	guint64               size,
	AxisMusicTagRefusal  *refusal,
	gchar               **why
);

/* Every release id of @file (element-type utf8), under each of the keys Axis
 * owns for it, in the file's order and as it is written there; "" for one
 * that cannot be read (one with a NUL in it among them). */
GPtrArray *
axis_music_tag_file_release_ids(const AxisMusicTagFile *file);

/* Whether @file is of the release @release_id (a MusicBrainz id): it has
 * a release id of its own, under any of the keys Axis owns for it, and every
 * one of them reads as @release_id.  %FALSE when it has none, when one is
 * another or cannot be read, and when @release_id is no id. */
gboolean
axis_music_tag_file_of_release(
	const AxisMusicTagFile *file,
	const gchar            *release_id
);

/* Whether @file names another release than @release_id: it has a release id
 * of its own (under the same keys), and every one of them is a MusicBrainz
 * id, in capitals or not, other than @release_id.  %FALSE when it has none,
 * when one of them is @release_id or cannot be read, and when @release_id is
 * no id: nothing then says that the file's facts are another release's. */
gboolean
axis_music_tag_file_names_other_release(
	const AxisMusicTagFile *file,
	const gchar            *release_id
);

/* The plan for @file as read: axis_music_tag_plan_new() of its kind and
 * version, by the rule of @keep (nullable: the import's).  The writer's own
 * plan is made by this. */
AxisMusicTagPlan *
axis_music_tag_plan_for_file(
	const AxisMusicTagFile   *file,
	const AxisMusicTagFields *fields,
	const AxisMusicTagKeep   *keep
);

/* What a write is made of that puts old values back (Fix tags' undo by the
 * values): an old frame or comment, whole, as it was in the file; @key names it
 * as "TIT2", "TXXX:" and its description or "TITLE", and those of one key are
 * in their order. */
typedef struct
{
	gchar  *key;
	GBytes *bytes;
} AxisMusicTagOldItem;

void
axis_music_tag_old_item_free(AxisMusicTagOldItem *item);

/**
 * AxisMusicTagOld:
 * @fields: the fields that are put back (a mask): each has the frames or
 *   comments of @items and no other.  An MP3's number and total are one
 * @version: (MP3) the version of the ID3v2 tag that @items are of, 0 when the
 *   file had no tag
 * @items: (element-type AxisMusicTagOldItem): of @fields only
 */
typedef struct
{
	guint32    fields;
	guint      version;
	GPtrArray *items;
} AxisMusicTagOld;

/* The plan that writes @old into @file.  A frame of one version of ID3v2 is
 * never made one of another: %NULL then, and for an item that is not whole or
 * of none of the fields, with *@why. */
AxisMusicTagPlan *
axis_music_tag_plan_old(
	const AxisMusicTagFile  *file,
	const AxisMusicTagOld   *old,
	gchar                  **why
);

/* The plan of what Axis writes with @fields in the fields of the mask @only,
 * into a file of another release: what a file that Axis wrote holds. */
AxisMusicTagPlan *
axis_music_tag_plan_of(
	AxisMusicTagKind          kind,
	guint                     version,
	const AxisMusicTagFields *fields,
	guint32                   only
);

/* The text of the frame or comment @item of @file (one of @file's @frames or
 * @comments) as a player reads it, UTF-8: a text frame's or a TXXX frame's
 * value, a UFID frame's id, a comment's value; several values, which ID3v2.4
 * separates by NUL, so separated here, *@length bytes in all; without one
 * terminator after the last.  %NULL when it is no such frame or comment, or
 * cannot be decoded. */
gchar *
axis_music_tag_item_value(
	const AxisMusicTagFile *file,
	const AxisMusicTagItem *item,
	gsize                  *length
);

/* A position as a tag gives it, "4", "04" or "4/12", of @length bytes: its
 * number, and its total or -1 without one.  %FALSE for anything else. */
gboolean
axis_music_tag_position_read(
	const gchar *text,
	gsize        length,
	gint64      *number,
	gint64      *total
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

/* What a write does to one key of a file. */
typedef enum
{
	AXIS_MUSIC_TAG_SAME = 0,	/* the file has Axis's value already */
	AXIS_MUSIC_TAG_ADDED,
	AXIS_MUSIC_TAG_CHANGED,
	AXIS_MUSIC_TAG_REMOVED
} AxisMusicTagEffect;

/**
 * AxisMusicTagHeld:
 * @value: (nullable): its text (axis_music_tag_item_value()), %NULL when it
 *   cannot be decoded
 * @length: @value's bytes, its NULs among them
 * @bytes: the whole frame or comment as it is in the file
 *
 * One frame or comment that the file holds now.
 */
typedef struct
{
	gchar  *value;
	gsize   length;
	GBytes *bytes;
} AxisMusicTagHeld;

/**
 * AxisMusicTagChange:
 * @field: the field
 * @id, @desc: the key, as AxisMusicTagValue has it (static)
 * @effect: what the write does to it
 * @before: (element-type AxisMusicTagHeld): the file's frames or comments of
 *   the key, in the file's order; none when it is added
 * @after: (element-type AxisMusicTagValue): what is written, in order; none
 *   when it is removed
 */
typedef struct
{
	AxisMusicTagField   field;
	const gchar        *id;
	const gchar        *desc;
	AxisMusicTagEffect  effect;
	GPtrArray          *before;
	GPtrArray          *after;
} AxisMusicTagChange;

/**
 * AxisMusicTagChanges:
 * @keys: (element-type AxisMusicTagChange): each key that the file has or
 *   the write gives it, in the order of the writer's tables
 * @changed: the fields (a mask) with a key added, changed or removed
 * @same: the fields with keys, all of them the same
 *
 * What a write would change.  With no field in @changed, a write would
 * change no field, though its bytes might differ (a text's encoding, the
 * order of the frames).  The fields of @same may be added to
 * AxisMusicTagKeep's, so that their frames stay byte for byte.
 */
typedef struct
{
	GPtrArray *keys;
	guint32    changed;
	guint32    same;
} AxisMusicTagChanges;

void
axis_music_tag_changes_free(AxisMusicTagChanges *changes);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisMusicTagChanges, axis_music_tag_changes_free)

/**
 * axis_music_tag_would_change:
 * @file: the file, read
 * @plan: what Axis would write into it (axis_music_tag_plan_for_file())
 * @refusal: (out): on %NULL, the reason's code
 * @why: (out) (transfer full): on %NULL, why Axis does not write it
 *
 * What the writer would do with @plan to each frame or comment of the keys
 * it owns in @file, by the writer's own tables and values, from @file's
 * memory alone: it opens nothing and writes nothing.  A key is the same when
 * the file has its text already: as decoded, exactly, one terminator
 * dropped; a position as numbers, its total apart ("03" is 3, and "3" is not
 * "3/12"); several values as their list.  What cannot be decoded is never
 * the same.  When something would change, the new region is made, in memory,
 * to know that the writer could make it.
 *
 * It does not look at the audio, so a file it lists changes for can still be
 * refused by the writer, with %AXIS_MUSIC_TAG_REFUSAL_PROOF_AUDIO_START: the
 * second way of finding the audio reads the first frame, and may not agree.
 * Whoever counts a file as one that can be written calls
 * axis_music_tag_audio_begins() on it too.
 *
 * Returns: (transfer full) (nullable): the changes, %NULL when the writer
 *   would refuse the file for its tags with this plan
 */
AxisMusicTagChanges *
axis_music_tag_would_change(
	const AxisMusicTagFile  *file,
	const AxisMusicTagPlan  *plan,
	AxisMusicTagRefusal     *refusal,
	gchar                  **why
);

/* Where the audio of a file of @size bytes ends that begins at @from: before the
 * tags at the file's end, which are an ID3v1, an APEv2 and a Lyrics3v2 tag, at
 * most one of each, in any order.  %FALSE when the file cannot be read. */
gboolean
axis_music_tag_audio_end(
	AxisMusicTagReadAt  read_at,
	gpointer            read_data,
	guint64             from,
	guint64             size,
	guint64            *end
);

/* The SHA-256 of the audio that begins at @from, as @audio_sha256 of
 * AxisMusicTagOptions has it, read in pieces of AXIS_MUSIC_TAG_CHUNK.  %NULL when
 * the file cannot be read, or for @cancellable. */
gchar *
axis_music_tag_audio_sum(
	AxisMusicTagReadAt  read_at,
	gpointer            read_data,
	guint64             from,
	guint64             size,
	GCancellable       *cancellable
);

/* The keys of @plan's fields in @file and in @plan alone, as
 * axis_music_tag_would_change() lists them, without asking whether the file
 * could be written. */
AxisMusicTagChanges *
axis_music_tag_compared(
	const AxisMusicTagFile *file,
	const AxisMusicTagPlan *plan
);

/**
 * axis_music_tag_region_new_full:
 *
 * axis_music_tag_region_new(), with the reason's code in *@refusal (NONE
 * when the region is made).
 */
guint8 *
axis_music_tag_region_new_full(
	const AxisMusicTagFile  *file,
	const AxisMusicTagPlan  *plan,
	gsize                   *length,
	AxisMusicTagRefusal     *refusal,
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

/* Called as each step of a write begins ("read", "write",
 * "proof"), after each piece of the audio copied ("copied") and compared
 * ("compared"), and once the file is proven ("proven"): for a run of Fix tags,
 * which looks at its lease there, and for tests. */
typedef void (*AxisMusicTagProgress)(
	gpointer     data,
	const gchar *step
);

/**
 * AxisMusicTagOptions:
 * @expected: what the import's probe says the file is: the bytes must say
 *   the same (AXIS_MUSIC_TAG_NONE takes what they say)
 * @keep: what is kept of the file beyond what Axis does not own (all zeros:
 *   the import's rule)
 * @old: (nullable): the old values that are written instead of the fields
 *   given, and instead of @keep's rule: every other field stays as it is
 * @refusal: (nullable): where the reason's code is put, NONE when @out is
 *   written
 * @audio_sha256: (nullable): where the SHA-256 (hexadecimal, lower case) of the
 *   audio that was written is put (g_free()): the bytes from where its tags end
 *   to axis_music_tag_audio_end(), %NULL when nothing was written
 * @region_sha256: (nullable): the SHA-256 (hexadecimal, lower case) of the
 *   tag region that the plan was made from, the source's bytes before its
 *   audio (of no bytes for a file without tags).  A source whose region is
 *   another is refused (REGION_CHANGED) before a byte is written.  The import
 *   has no plan, and gives none
 * @source_sha256: (nullable) (out) (transfer full): on %TRUE, the SHA-256 of
 *   the whole source as the write read it: its region, then its audio as the
 *   comparison read it, in the same pass; %NULL on %FALSE.  With it, a source
 *   whose region or size is another once it was copied is refused
 * @cancellable: (nullable): stops the write within one piece of the audio
 * @tamper: tests only
 * @progress: (nullable): as #AxisMusicTagProgress says
 * @progress_data: (closure progress)
 */
typedef struct
{
	AxisMusicTagKind      expected;
	AxisMusicTagKeep      keep;
	const AxisMusicTagOld *old;
	AxisMusicTagRefusal  *refusal;
	gchar               **audio_sha256;
	const gchar          *region_sha256;
	gchar               **source_sha256;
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
