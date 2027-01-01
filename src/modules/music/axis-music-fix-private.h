/*
 * axis-music-fix-private.h - what the files of Fix tags' comparison share
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef AXIS_MUSIC_FIX_PRIVATE_H
#define AXIS_MUSIC_FIX_PRIVATE_H

#include "modules/music/axis-music-private.h"

#include <sys/stat.h>

#include "jobs/axis-job-context.h"
#include "storage/axis-volume-guard.h"

#include <json-glib/json-glib.h>

G_BEGIN_DECLS

/* The most of an APEv2 tag's items that is read for their names. */
#define AXIS_MUSIC_FIX_APE_READ (64 * 1024)
/* The most names of its items that are kept. */
#define AXIS_MUSIC_FIX_APE_KEYS 100
/* The most bytes that an undo by the values keeps of a frame or comment. */
#define AXIS_MUSIC_FIX_UNDO_ITEM_MAX (16 * 1024)

/* A row that a run wrote of a file: a frame or comment before and after. */
typedef struct
{
	guint32  field;		/* its bit */
	gchar   *key;		/* as music_tag_change has it */
	gboolean same;		/* the run changed another key of the field, not this one */
	GBytes  *before;	/* nullable */
	gchar   *said;		/* its text, where @same and there is no @before; nullable */
	GBytes  *after;		/* nullable; only of a run that was an undo by the values itself */
} AxisMusicFixOldRow;

/**
 * AxisMusicFixOld:
 *
 * What a run found in a file, and what it wrote there: what an undo by the
 * values goes by (axis-music-fix-values.c).
 */
typedef struct
{
	gint64              library_file;	/* 0: gone */
	gint64              length_ms;	/* or -1 */
	const gchar        *audio;	/* "mp3" or "flac" */
	gchar              *audio_sum;	/* of the audio that the run wrote; %NULL: from before this was stored */
	guint               version;	/* of its ID3v2 tag before the run: 3, 4, or 0 without one */
	gboolean            undid;	/* the run was an undo by the values: @fields is empty, and each row has what it wrote */
	AxisMusicTagFields  fields;	/* that Axis wrote */
	guint32             written;	/* of the fields, those that it wrote */
	GPtrArray          *rows;	/* AxisMusicFixOldRow, of those fields, in their order */
	GHashTable         *chosen;	/* field -> what a person was shown when they chose its old value */
	GPtrArray          *later;	/* AxisMusicFixLater: who wrote its fields after the run, and stands */
} AxisMusicFixOld;

/* The write that stands of the fields @fields of a file, after the run that is
 * undone. */
typedef struct
{
	guint32          fields;
	gboolean         its_undo;	/* it is an undo of that run itself */
	AxisMusicFixOld *wrote;
} AxisMusicFixLater;

/**
 * AxisMusicFixFile:
 *
 * A song of an album whose tags are compared: what the index and
 * recognition have of it, then what its file is now
 * (axis_music_fix_file_look()).
 */
typedef struct
{
	/* From the database. */
	gint64    song;
	gint64    track;	/* 0: matched to none */
	gint64    release;	/* its track's */
	gint64    library_file;
	gint64    root;
	gint64    volume;
	gchar    *root_path;
	gchar    *rel_path;	/* in the stored form */
	gchar    *codec;	/* as the probe read it, nullable */
	gboolean  present;
	gboolean  keep;		/* its library folder is of the mode Keep */
	gboolean  downloads;	/* it is in a download client's folder */
	gboolean  converting;
	gboolean  by_axis;	/* Axis's import filed it */
	gboolean  axis_tags;	/* and wrote its tags */
	const gchar *track_by;	/* what the file said of its track before Axis wrote its tags, or %NULL */
	gint64    length_ms;	/* of the file as it is indexed; -1: not known; so is the next */
	gint64    track_length_ms;
	guint32   let;		/* what of its own identity a person lets Axis write, though the lengths differ */
	gint64    unit;		/* the folder of recognition's that is sure of it, or 0 */
	/* (What recognition read of it, music_disk_file.) */
	gboolean  recorded;
	gboolean  recorded_ok;
	gint64    recorded_size;
	gint64    recorded_inode;
	gint64    recorded_sec;
	gint64    recorded_nsec;
	gchar    *recorded_release;	/* nullable */
	/* (The file that the last scan saw at its path, library_file.) */
	gint64    indexed_size;
	gint64    indexed_inode;
	gint64    indexed_sec;
	gint64    indexed_nsec;

	AxisMusicFixOld *old;	/* of the run that is undone by the values; %NULL for any other comparison */

	/* From the disk. */
	const gchar *reason;	/* why it is left as it is: a code, %NULL when it is not */
	gboolean     looked;	/* @st and what follows are filled */
	struct stat  st;
	gboolean     read;	/* Axis's reader read its tags */
	gchar       *region_sum;
	const gchar *audio;	/* "mp3" or "flac" */
	const gchar *id3_version;	/* "none", "2.2", "2.3", "2.4", or %NULL */
	gboolean     id3v1;
	gboolean     apev2;
	GPtrArray   *ape_keys;	/* the names of its items of fields Axis owns */
	gchar       *selinux;
	gboolean     selinux_differs;
	gboolean     audio_begins;	/* the writer's second reading agrees */
	gchar       *audio_sum;	/* of its audio now, where @old has one; else %NULL */
	guint64      audio_read;	/* the bytes that were read for it */
	GPtrArray   *release_ids;	/* as written in its tags; "" for one that cannot be read */
} AxisMusicFixFile;

void
axis_music_fix_file_free(AxisMusicFixFile *file);

/* Leaves @file as it is for @reason (a code, static), unless it is left
 * already for another. */
void
axis_music_fix_file_leave(
	AxisMusicFixFile *file,
	const gchar      *reason
);

/**
 * axis_music_fix_file_look:
 * @self: the module
 * @guard: a read guard of the file's disk
 * @file: the song
 * @tags: (out) (transfer full) (nullable): its tag region as Axis's reader
 *   reads it, %NULL when it refuses the file or the file is not there
 * @cancellable: (nullable): ends the read of the audio
 * @error: (nullable): return location for an error
 *
 * Opens the file read-only (axis_probe_file_open(): one name at a time, no
 * link followed, its access time not written where the system allows it),
 * reads its tag region, 64 KiB after it and its end, and finds whether Fix
 * tags could write it (design.md section 13, Which files Fix tags writes):
 * the first reason why not is its @reason.  Called again for the same @file,
 * it leaves it ("changing") when it is not as it was the first time.
 * Nothing is opened for writing.  The second time, the whole audio of a song is
 * read for its sum where the run that is undone stored one of it.
 *
 * Returns: %FALSE for an error of the system (the disk is away, or does not
 *   read), which says nothing of the file: nothing is to be stored then
 */
gboolean
axis_music_fix_file_look(
	AxisMusic         *self,
	AxisVolumeGuard   *guard,
	AxisMusicFixFile  *file,
	AxisMusicTagFile **tags,
	GCancellable      *cancellable,
	GError           **error
);

/* What was worked out of a file, as it is stored. */
typedef struct
{
	const gchar *verdict;
	gchar       *fields;	/* nullable */
	gchar       *rows;	/* a JSON array of music_tag_change's rows, nullable */
	guint32      kept;
	const gchar *track_by;	/* what of the file says that it is its track, or %NULL */
	gboolean     track_writes;	/* a write puts a value of the track into it */
} AxisMusicFixOutcome;

/* ── What the comparison and the undo by the values share ───────── */

/* A field's name as it is stored, and its group's. */
const gchar *
axis_music_fix_field_name(AxisMusicTagField field);

const gchar *
axis_music_fix_field_group(AxisMusicTagField field);

/* A value of @length bytes as a text of PostgreSQL, which holds no NUL:
 * "; " between a list's values.  %NULL for what is no text. */
gchar *
axis_music_fix_shown(
	const gchar *value,
	gsize        length
);

/* How a write changes the text of @held into that of @value, where neither is
 * missing: "same" only for the same bytes, since a list of two values may be
 * shown as one text is. */
const gchar *
axis_music_fix_changed_how(
	const AxisMusicTagHeld  *held,
	const AxisMusicTagValue *value,
	const gchar             *before,
	const gchar             *after
);

/* Members of an object of @builder: a text (none for %NULL), and bytes as
 * hexadecimal digits. */
void
axis_music_fix_add_text(
	JsonBuilder *builder,
	const gchar *name,
	const gchar *value
);

void
axis_music_fix_add_bytes(
	JsonBuilder *builder,
	const gchar *name,
	GBytes      *bytes
);

gchar *
axis_music_fix_builder_text(JsonBuilder *builder);

/* Whether an undo by the values could keep what a write takes out. */
gboolean
axis_music_fix_undo_fits(const AxisMusicTagChanges *changes);

/* ── The undo by the values (axis-music-fix-values.c) ───────────── */

/*
 * What of Fix tags' writes stands, field by field: the table "stands" for a WITH,
 * of the songs that the query @songs names (ids of music_file, each once).  Its
 * columns are those of w.
 *
 *  - w: each field that a run, or an undo by the values, wrote into the file
 *    that the song has now.  @now is the row of music_tag_file that is being
 *    recorded in this transaction and is not settled yet, or 0.  A song that
 *    a run left for a person ("stuck") counts once its original had its second
 *    name (linked_ctime_ns): the exchange comes right after that, so that the
 *    run's file can have the song's name from then on, whether or not that was
 *    recorded.  Before that it never had it.
 *  - u: each field of w that an undo by the values undid: the undo wrote the old
 *    value, or found it in the file already.  A field that it kept, or that had
 *    no tick, it did not undo, nor one of a file that it left out.
 *  - d: from each write to its undo, the undo of that, and so on.
 *  - stands: the writes that are not undone.  Whichever of a write's undos and
 *    their undos was written last says how it is.
 *
 * An undo byte for byte leaves its album "undone", which counts for nothing.
 *
 * It is asked song by song (LATERAL): d and stands look through all of w and d
 * for each row, which have no index, so that of a whole album at once the time
 * grew with the square of its songs.
 */
#define AXIS_MUSIC_FIX_STANDS_SQL(songs, now) \
	" stands AS MATERIALIZED (SELECT one.* FROM (" songs ") AS of_these (id) CROSS JOIN LATERAL (WITH RECURSIVE" \
	" w AS (SELECT DISTINCT f.music_file_id AS song, f.id AS file, a.id AS album, a.undoes, c.field" \
	"  FROM music_tag_file f JOIN music_tag_album a ON a.id = f.tag_album_id JOIN music_tag_run r ON r.id = a.run_id" \
	"  JOIN music_file m ON m.id = f.music_file_id AND m.file_id = f.library_file_id" \
	"  JOIN music_tag_change c ON c.tag_file_id = f.id AND c.field_group = ANY (r.field_groups)" \
	"   AND c.action NOT IN ('same', 'kept')" \
	"  WHERE f.music_file_id = of_these.id AND (f.id = " now " OR ((f.step = 'settled'" \
	"   OR (f.step = 'stuck' AND f.linked_ctime_ns IS NOT NULL)) AND a.state IN ('written', 'part_written'))))," \
	" u AS (SELECT w.field, w.album AS undone, a.id AS undo" \
	"  FROM w JOIN music_tag_album a ON a.undoes = w.album JOIN music_tag_run r ON r.id = a.run_id" \
	"  JOIN music_tag_file f ON f.tag_album_id = a.id AND f.music_file_id = w.song" \
	"  WHERE (f.id = " now " OR ((f.step = 'settled' OR f.verdict = 'matches') AND a.state IN ('written', 'part_written')))" \
	"   AND NOT EXISTS (SELECT 1 FROM music_tag_change c WHERE c.tag_file_id = f.id AND c.field = w.field" \
	"    AND (c.action = 'kept' OR (c.action <> 'same' AND c.field_group <> ALL (r.field_groups)))))," \
	" d AS (SELECT w.field, w.album, w.album AS last, 0 AS deep FROM w" \
	"  UNION ALL SELECT d.field, d.album, u.undo, d.deep + 1 FROM d JOIN u ON u.field = d.field AND u.undone = d.last)" \
	" SELECT w.* FROM w WHERE (SELECT d.deep % 2 = 0 FROM d WHERE d.field = w.field AND d.album = w.album" \
	"  ORDER BY d.last DESC LIMIT 1)) one)"

void
axis_music_fix_old_free(AxisMusicFixOld *old);

/* Gives each of @files (AxisMusicFixFile) the @old of the run's row @source of
 * music_tag_album, and takes out of @files the songs that the run did not
 * write, or whose original is back.  A song that it wrote and that is in another
 * album now is added, with that as its reason. */
gboolean
axis_music_fix_old_load(
	AxisMusic  *self,
	gint64      source,
	GPtrArray  *files,
	GError    **error
);

/* Whether the song has another file than the one that the run wrote, by what is
 * known before its audio is read: the library's file, its format, its length. */
gboolean
axis_music_fix_old_apart(const AxisMusicFixFile *file);

/* Why the album that a run wrote as its row @source is not undone by the
 * values now, a code (static); %NULL when it can be. */
gboolean
axis_music_fix_values_why(
	AxisMusic    *self,
	gint64        source,
	const gchar **code,
	GError      **error
);

/* The plan that undoes the albums of @values, in the transaction of @conn under
 * the lock of a person's presses, or the one that goes on and has one of them
 * (axis-music-fix-walk.c). */
gboolean
axis_music_fix_plan_undo(
	AxisDbConn                *conn,
	const AxisMusicFixValues  *values,
	const gchar               *made_by,
	gint64                    *plan_id,
	AxisMusicFixAsked         *asked,
	GError                   **error
);

/* The bytes that the hexadecimal digits @hex name, %NULL for %NULL. */
GBytes *
axis_music_fix_bytes_of(const gchar *hex);

/* Adds a frame or comment of a field, in the order of the plan's rows, to the
 * sum by which a person's choice names what the field held. */
void
axis_music_fix_seen_add(
	GChecksum   *sum,
	const gchar *key,
	GBytes      *bytes
);

/* What an undo by the values writes into @file, whose tags are @tags, by its
 * @old; or its reason is set. */
void
axis_music_fix_values_work_out(
	AxisMusicFixFile       *file,
	const AxisMusicTagFile *tags,
	AxisMusicFixOutcome    *outcome
);

/* The plans of @plans (a bigint[] as text) that are being compared and have
 * no album left to compare: ready, or superseded where they have none. */
gboolean
axis_music_fix_plan_settle(
	AxisDbConn  *conn,
	const gchar *plans,
	GError     **error
);

/* One run of the job music.tags_compare (axis-music-fix-walk.c). */
gboolean
axis_music_fix_walk(
	AxisMusic       *self,
	AxisJobContext  *context,
	GError         **error
);

/* The fields of @names, a list with commas, as a mask of AXIS_MUSIC_TAG_BIT();
 * and those that a write takes from the song's track. */
guint32
axis_music_fix_field_bits(const gchar *names);

guint32
axis_music_fix_track_facts(void);

/**
 * axis_music_fix_compare_again:
 * @tag_album: a row of a plan that is compared ("planned")
 * @same: (out): whether a comparison of the album now would say what the plan
 *   says: the same songs, tracks, files, tags, values and reasons
 * @state: (out) (transfer full) (nullable): what the album is now, to be
 *   compared by axis_music_fix_album_as_read() under its lock
 *
 * What a run asks before it writes an album: every check of the comparison
 * again, by the comparison itself.  Reads files, and stores nothing.
 */
gboolean
axis_music_fix_compare_again(
	AxisMusic     *self,
	gint64         tag_album,
	GCancellable  *cancellable,
	gboolean      *same,
	gchar        **state,
	GError       **error
);

gboolean
axis_music_fix_album_as_read(
	AxisDbConn   *conn,
	gint64        album_id,
	const gchar  *state,
	gboolean     *same,
	GError      **error
);

/* One press of a person after another, until the transaction of @conn ends. */
gboolean
axis_music_fix_lock_presses(
	AxisDbConn  *conn,
	GError     **error
);

/* ── A run (axis-music-fix-run.c) ───────────────────────────────── */

/* How long the write of @files files of @bytes takes at @rate_mb million bytes
 * read and written a second, and a second a file. */
gint64
axis_music_fix_run_seconds(
	gint64 bytes,
	guint  files,
	guint  rate_mb
);

/**
 * AxisMusicFixHeld:
 * @bytes: the room of a disk that Fix tags holds in the recycle folder: the
 *   originals of the songs that it wrote, and its own files where an original
 *   was put back
 * @ending: of these, those that go at the end of a period, or whose period
 *   ended less than a day ago
 * @first_s: in how many seconds the first of those periods ends, 0 for now
 */
typedef struct
{
	guint64 bytes;
	guint64 ending;
	gint64  first_s;
} AxisMusicFixHeld;

gboolean
axis_music_fix_held(
	AxisMusic         *self,
	gint64             volume,
	AxisMusicFixHeld  *held,
	GError           **error
);

/* The same, its @bytes alone. */
gboolean
axis_music_fix_held_bytes(
	AxisMusic  *self,
	gint64      volume,
	guint64    *held,
	GError    **error
);

/* How many seconds from @now_s (after midnight, local time) an album that
 * takes @needs_s waits for the hours of its run (minutes after midnight; -1:
 * any time): 0 when it is begun now, since it is done before they end, or
 * they begin and it is longer than they are. */
gint64
axis_music_fix_run_wait_s(
	gint   window_start,
	gint   window_end,
	gint   now_s,
	gint64 needs_s
);

/* Whether a disk has room for an album's new files, which stand beside its
 * originals. */
typedef enum
{
	AXIS_MUSIC_FIX_ROOM_FITS = 0,
	AXIS_MUSIC_FIX_ROOM_SHARE,	/* once originals that Fix tags holds there are gone */
	AXIS_MUSIC_FIX_ROOM_DISK,	/* others took room, so that this would not do */
	AXIS_MUSIC_FIX_ROOM_NEVER	/* the album is larger than the share */
} AxisMusicFixRoom;

/* @held_bytes: the originals that Fix tags holds on the disk; @floor_bytes:
 * what imports leave free; @share: the percent of the rest that Fix tags may
 * hold. */
AxisMusicFixRoom
axis_music_fix_run_room(
	guint64 free_bytes,
	guint64 floor_bytes,
	guint64 held_bytes,
	guint64 needs_bytes,
	guint   share
);

/* What of a disk is free beyond what imports leave free, with what Fix tags
 * holds there counted as free. */
guint64
axis_music_fix_all_room(
	guint64 free_bytes,
	guint64 floor_bytes,
	guint64 held_bytes
);

/* The same as axis_music_fix_run_room() for a run that found @all_bytes of room
 * on the disk (axis_music_fix_all_room()) when it first came to it: what is not
 * its share of that stays for others, whatever they took since. */
AxisMusicFixRoom
axis_music_fix_run_room_of(
	guint64 all_bytes,
	guint64 free_bytes,
	guint64 floor_bytes,
	guint64 held_bytes,
	guint64 needs_bytes,
	guint   share
);

/* What imports leave free on each disk. */
guint64
axis_music_fix_floor_bytes(AxisMusic *self);

/* Of a run that a person undid as a whole. */
#define AXIS_MUSIC_FIX_UNDONE "This run was undone, so it does not go on. To write albums that it did not write, compare them " \
	"again, and confirm that comparison."

/* Why nothing of a plan can be confirmed that has no room for an album. */
#define AXIS_MUSIC_FIX_NO_ROOM "There is not room on the disk for the new files beside the originals that Fix tags keeps, so " \
	"Axis would write nothing. Free some room, or raise the share of the room in Music settings."

/* Why nothing is written any more when the first album ended part written. */
#define AXIS_MUSIC_FIX_FIRST_IN_PART "The first album that Fix tags wrote is written in part, so nobody can say that it " \
	"looks right. Axis writes no other album until its undo put every file back."

/* One run of the job music.tags_run: the run that a person confirmed, if there
 * is one, until nothing of it can be done now.  @context: %NULL in tests.
 * @turn: of the job's payload. */
gboolean
axis_music_fix_tags_run(
	AxisMusic       *self,
	AxisJobContext  *context,
	guint            turn,
	GError         **error
);

/* The job of a run just confirmed, or (@stop) of one that is to stop, in the
 * transaction of @conn. */
gboolean
axis_music_fix_run_queue(
	AxisDbConn  *conn,
	gboolean     stop,
	GError     **error
);

/* A run that goes on and has no job (its last one failed for good, or Axis was
 * taken back to a backup) gets one: an album in hand is never left so. */
gboolean
axis_music_fix_run_wake(
	AxisMusic  *self,
	GError    **error
);

/* One run of the job music.tags_release (axis-music-fix-release.c): the
 * originals whose period is over are let go, for the cleanup of the recycle
 * folders to remove.  @context: %NULL in tests. */
gboolean
axis_music_fix_release(
	AxisMusic       *self,
	AxisJobContext  *context,
	GError         **error
);

/* The undo @undo is over: it was @stopped, or has no album left. */
gboolean
axis_music_fix_undo_end(
	AxisDbConn  *conn,
	gint64       undo,
	gboolean     stopped,
	GError     **error
);

/* The originals that are kept without an end for what a look at their songs
 * found, and those of albums that are no longer in Axis, looked at or not: those of the album @album or (0) of all, in the order of their albums:
 * the row's id, the album's (also of one that is gone), the size, the reason
 * (NULL: kept with another song's of the album), since when, the original's
 * path, its place in the recycle folder, the disk's name, the album's title, the
 * name it had, its id again when it is in Axis, else 0, its title's, the path of the disk, and when the time of one of a removed
 * album is over, else 0. */
gboolean
axis_music_fix_kept_rows(
	AxisDbConn    *conn,
	gint64         album,
	AxisDbResult **rows,
	GError       **error
);

/* The cleanup removes the originals @ids (an array's text) in @keep_s seconds,
 * whatever their songs are by then. */
gboolean
axis_music_fix_kept_end_rows(
	AxisDbConn   *conn,
	const gchar  *ids,
	gint64        keep_s,
	guint        *ended,
	GError      **error
);

/* The run @run is over: it was @stopped, or has no album left. */
gboolean
axis_music_fix_run_end(
	AxisDbConn   *conn,
	gint64        run,
	gboolean      stopped,
	GError      **error
);

G_END_DECLS

#endif /* AXIS_MUSIC_FIX_PRIVATE_H */
