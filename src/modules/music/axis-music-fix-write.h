/*
 * axis-music-fix-write.h - Fix tags: the write of one song's file, what a
 * crash left of it, and its original put back
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef AXIS_MUSIC_FIX_WRITE_H
#define AXIS_MUSIC_FIX_WRITE_H

#include "modules/music/axis-music-fix-private.h"

G_BEGIN_DECLS

/* The acts of a write, in their order, as music_tag_file.step has them.  Each
 * is recorded before what it names ("writing", "linking", "exchanging",
 * "settling", "undoing") or after it. */
typedef enum
{
	AXIS_MUSIC_FIX_STEP_NONE = 0,
	AXIS_MUSIC_FIX_STEP_WRITING,
	AXIS_MUSIC_FIX_STEP_WRITTEN,
	AXIS_MUSIC_FIX_STEP_READY,
	AXIS_MUSIC_FIX_STEP_LINKING,
	AXIS_MUSIC_FIX_STEP_LINKED,
	AXIS_MUSIC_FIX_STEP_EXCHANGING,
	AXIS_MUSIC_FIX_STEP_EXCHANGED,
	AXIS_MUSIC_FIX_STEP_PLACED,
	AXIS_MUSIC_FIX_STEP_DONE,
	AXIS_MUSIC_FIX_STEP_SETTLING,
	AXIS_MUSIC_FIX_STEP_SETTLED,
	AXIS_MUSIC_FIX_STEP_UNDOING,
	AXIS_MUSIC_FIX_STEP_UNDONE,
	AXIS_MUSIC_FIX_STEP_GIVEN_UP,
	AXIS_MUSIC_FIX_STEP_STUCK,
	AXIS_MUSIC_FIX_N_STEPS
} AxisMusicFixStep;

/**
 * AxisMusicFixEnd:
 * @AXIS_MUSIC_FIX_END_WRITTEN: Axis's file has the song's name, and the index
 *   and the song's row say so
 * @AXIS_MUSIC_FIX_END_AGAIN: the song is as it was and nothing of a write is
 *   left: it may be begun again
 * @AXIS_MUSIC_FIX_END_GIVEN_UP: it is not written, and Axis's file does not
 *   have its name (outcome says why)
 * @AXIS_MUSIC_FIX_END_STUCK: its names are left as they are; a person must look
 * @AXIS_MUSIC_FIX_END_WAIT: a program has one of its files open for writing:
 *   nothing was done, and it is looked at again later
 * @AXIS_MUSIC_FIX_END_DISK: the disk failed: the names are left where they are,
 *   and it is taken up from there later
 * @AXIS_MUSIC_FIX_END_FAILED: with an error: the database is away, or Axis is
 *   stopping; taken up later the same way
 *
 * What came of a song's file.
 */
typedef enum
{
	AXIS_MUSIC_FIX_END_WRITTEN = 0,
	AXIS_MUSIC_FIX_END_AGAIN,
	AXIS_MUSIC_FIX_END_GIVEN_UP,
	AXIS_MUSIC_FIX_END_STUCK,
	AXIS_MUSIC_FIX_END_WAIT,
	AXIS_MUSIC_FIX_END_DISK,
	AXIS_MUSIC_FIX_END_FAILED
} AxisMusicFixEnd;

/**
 * AxisMusicFixWriter:
 *
 * What the writes of one album share.  @conn holds the shared scan lock of the
 * album's disk and the claim of its files (axis_music_moving_try()) as long as
 * the writer is used; everything is recorded on it.
 */
typedef struct
{
	AxisMusic       *self;
	AxisDbConn      *conn;
	AxisVolumeGuard *guard;		/* for writing */
	GCancellable    *cancellable;	/* Axis is stopping */
	gchar           *boot;
	gint64           album;
	gint64           title;
	gint64           volume;
	guint            groups;	/* of fields, that the run writes: 1 << AxisMusicFixGroup */
	gboolean         keep_date;
	guint            dir_mode;	/* of folders made in the recycle folder */
	gint64           retention_s;	/* of Axis's file, where an original went back */
	gboolean         claimed;	/* (axis_music_fix_writer_open()'s) */
	gboolean         locked;	/* against a scan of the disk */
	gboolean         placeless;	/* a song whose library folder is gone is loaded too, without its paths */
	gboolean         looks;		/* the album is over: an original that changed since stays where it is */
} AxisMusicFixWriter;

/* What a file is at a look: a later one asks whether it is that still. */
typedef struct
{
	gint64  size;
	gint64  mtime;	/* ns */
	gint64  ctime;
	nlink_t names;
} AxisMusicFixSeen;

/**
 * AxisMusicFixSong:
 *
 * A row of music_tag_file: the plan of the file, how far its write is, and
 * where its names are.
 */
typedef struct
{
	gint64              id;
	gint64              song;
	gint64              library_file;
	guint64             indexed;	/* the inode that the index has at the song's path; 0: none */
	gint64              root;
	gchar              *root_path;	/* now; %NULL when the folder is gone */
	gchar              *rel_path;	/* in the stored form */
	gboolean            wanted;	/* the run writes it: a change of a ticked group */
	gboolean            track_writes;	/* and that puts a value of its track in it */

	/* The plan. */
	guint64             inode;
	gint64              size;
	guint               mode;
	guint               uid;
	guint               gid;
	gchar              *region_sum;
	AxisMusicTagKind    kind;
	AxisMusicTagFields  fields;
	gboolean            fields_ok;
	guint32             keep;	/* the fields left alone, the unticked groups' with them */
	gchar              *track_by;	/* nullable */
	AxisMusicTagOld    *old;	/* what an undo by the values writes instead of @fields; %NULL for any other run */
	gchar              *audio_sum;	/* of the new file's audio, once this process wrote it; else %NULL */

	/* The record. */
	AxisMusicFixStep    step;
	gboolean            back;
	gchar              *step_boot;
	gchar              *proof_boot;
	gchar              *temp_name;
	guint64             temp_inode;	/* 0: not known */
	gchar              *source_sum;
	gint64              source_size;
	gint64              source_mtime;	/* ns, as every time here */
	gint64              source_ctime;
	gint64              linked_ctime;
	gint64              swapped_ctime;
	gint64              settled_ctime;
	gchar              *written_sum;
	gint64              written_size;
	gint64              written_mtime;
	gint64              ready_ctime;
	gint64              placed_ctime;
	gint64              recycle_id;
	gchar              *recycle_path;	/* in the stored form, nullable */
	gboolean            recorded;
	gchar              *outcome;	/* a code, nullable */
	gchar              *said;	/* nullable */

	/* The disk. */
	gchar              *folder;	/* from the top of the volume */
	gchar              *name;
	gchar             **parts;	/* the song's path */
	gchar             **temp_parts;
	gchar             **where;	/* its folder's names, for the recycle folder */
	gint                dir;	/* or -1 */
	gint                old_fd;	/* the original by its lease, or -1 */
	gint                new_fd;	/* Axis's file, the same */

	/* The look before its original is let go. */
	gboolean            elsewhere;	/* its file is on another disk than the writer's */
	gboolean            held_before;	/* an earlier look kept its original */
	const gchar        *held;	/* why its original is kept: a code, static */
	gboolean            stands;	/* its file was read whole and is the song */
	guint64             stood_inode;	/* and which one that was */
	AxisMusicFixSeen    stood;
	gint64              kept_ctime;	/* its original's; 0: it is gone */
	gboolean     keep_new;	/* Axis's file stays in the recycle folder without an end: the song that an undo put back
				 * has another audio by now */
} AxisMusicFixSong;

void
axis_music_fix_song_free(AxisMusicFixSong *song);

/* Takes for @writer (its self, album, volume and cancellable set) what every act
 * on the album's files needs: its claim and the shared scan lock of its disk,
 * each tried once, and the disk.  *@busy: %NULL when it has them; else "moving",
 * "scan" or "disk", with *@said the reason in words.  %FALSE for an error of
 * the database.  axis_music_fix_writer_close() in every case. */
gboolean
axis_music_fix_writer_open(
	AxisMusicFixWriter  *writer,
	const gchar        **busy,
	gchar              **said,
	GError             **error
);

void
axis_music_fix_writer_close(AxisMusicFixWriter *writer);

/* The songs of the row @tag_album of music_tag_album, in the order of their
 * paths; those only that the comparison did not leave as they are.  @now: each
 * at the path that the index has for it now, where a rename may have moved it;
 * else at the plan's, the only one that a run writes.  One without a place is an
 * error; with @writer's placeless it has no root_path, and nothing but
 * axis_music_fix_song_undo_look() may be asked of it. */
GPtrArray *
axis_music_fix_songs_load(
	AxisMusicFixWriter *writer,
	gint64              tag_album,
	gboolean            now,
	GError            **error
);

/* The boot id of the system, or the tests'. */
gchar *
axis_music_fix_boot(AxisMusic *self);

/* Steps 1 to 9 of design.md section 13, Each file: @song is written, proven and
 * recorded, or as the crash tables say. */
AxisMusicFixEnd
axis_music_fix_song_write(
	AxisMusicFixWriter *writer,
	AxisMusicFixSong   *song,
	GError            **error
);

/* What an earlier run left of @song's write, by what its names hold (the crash
 * tables of the same section).  For a song that has no step, or one whose
 * write is over, it does nothing. */
AxisMusicFixEnd
axis_music_fix_song_recover(
	AxisMusicFixWriter *writer,
	AxisMusicFixSong   *song,
	GError            **error
);

/* The original of a written @song under its name again, and Axis's file in the
 * recycle folder (AXIS_MUSIC_FIX_END_GIVEN_UP); AXIS_MUSIC_FIX_END_WRITTEN when
 * it cannot be, with the reason in @song. */
AxisMusicFixEnd
axis_music_fix_song_put_back(
	AxisMusicFixWriter *writer,
	AxisMusicFixSong   *song,
	GError            **error
);

/* At the album's end, after syncfs(): the temporary name that still names the
 * original goes. */
AxisMusicFixEnd
axis_music_fix_song_settle(
	AxisMusicFixWriter *writer,
	AxisMusicFixSong   *song,
	GError            **error
);

/* Whether the original of a written @song could be put back, by its two names
 * alone: nothing is opened, recorded or changed, and no lease is taken.  %NULL
 * when it could; else why not, a code (static), with the reason in @song.
 * @writer needs its guard only, which may be for reading; %NULL there: the
 * disk is away. */
const gchar *
axis_music_fix_song_undo_look(
	AxisMusicFixWriter *writer,
	AxisMusicFixSong   *song
);

/* The same by reading both files whole, by their leases, as the undo itself
 * does before it exchanges their names.  Nothing is recorded or changed.
 * AXIS_MUSIC_FIX_END_WRITTEN with *@code %NULL: the original could be put back
 * now; with a code (static), why not.  Any other end: not now, or an error. */
AxisMusicFixEnd
axis_music_fix_song_undo_prove(
	AxisMusicFixWriter  *writer,
	AxisMusicFixSong    *song,
	const gchar        **code,
	GError             **error
);

/* @song's files are left as they are for a person ("stuck"), for @code: what
 * it waited for did not come, and its undo was told to stop. */
AxisMusicFixEnd
axis_music_fix_song_leave(
	AxisMusicFixWriter *writer,
	AxisMusicFixSong   *song,
	const gchar        *code,
	GError            **error
);

/* Whether a disk lost the undo of @song, which its record says is made, when
 * the power went (*@lost): Axis's file has the song's name again, and the
 * original the one in the recycle folder.  The record then says that the undo
 * is to be made, and axis_music_fix_song_recover() makes it.  %FALSE for an
 * error of the database; a disk that does not answer has lost nothing that is
 * known. */
gboolean
axis_music_fix_song_undone_look(
	AxisMusicFixWriter *writer,
	AxisMusicFixSong   *song,
	gboolean           *lost,
	GError            **error
);

/* Whether the original of a written @song, whose period is over, may go: its
 * @held is %NULL then, else a code that says why it is kept.  It may go when the
 * file under the song's name was read whole just now and is Axis's, byte for
 * byte, or has the original's audio, byte for byte, where a player finds it (a
 * person's tagger wrote other tags, or a later run did), and the original is as
 * Axis left it.  It may go too when it is not in the recycle folder any more.
 *
 * Names that are not as they were left go to the recovery, and what comes of
 * that is returned: anything but AXIS_MUSIC_FIX_END_WRITTEN changed the song, or
 * could not be done now, and @held says nothing.  An original that changed since
 * the album's end stays where it is ("original_changed").  It removes no name of
 * the original in the recycle folder.  @writer is one that looks. */
AxisMusicFixEnd
axis_music_fix_song_release(
	AxisMusicFixWriter *writer,
	AxisMusicFixSong   *song,
	GError            **error
);

/* Whether @song, and its original, are still what the look above found: asked
 * once every song of the album was looked at, since reading them takes time. */
gboolean
axis_music_fix_song_still(
	AxisMusicFixWriter *writer,
	AxisMusicFixSong   *song
);

/* The song's path from the top of its disk, in the stored form. */
gchar *
axis_music_fix_song_place(const AxisMusicFixSong *song);

/* Whether there is a file at the place @stored of an original in the recycle
 * folder of the disk of @guard.  %FALSE when that cannot be said now.  (One that
 * is not the original is for the look at its album.) */
gboolean
axis_music_fix_original_there(
	AxisVolumeGuard  *guard,
	const gchar      *stored,
	gboolean         *there
);

/* The songs of the originals of the former album @album (music_tag_original),
 * whose rows of music_tag_file went with it: those whose time is over.
 * axis_music_fix_original_look() is the look at one of them.  It asks the same,
 * and changes nothing on the disk or in the database. */
GPtrArray *
axis_music_fix_originals_load(
	AxisMusicFixWriter  *writer,
	gint64               album,
	GError             **error
);

AxisMusicFixEnd
axis_music_fix_original_look(
	AxisMusicFixWriter *writer,
	AxisMusicFixSong   *song,
	GError            **error
);

/* The write of the album's songs ends where it is, since their disk or their
 * folder does not come back: each that has begun and is not over is left for a
 * person ("stuck"), with its names.  *@left: how many may have the new tags. */
gboolean
axis_music_fix_songs_leave(
	AxisDbConn  *conn,
	gint64       tag_album,
	guint       *left,
	GError     **error
);

/* Whether a lease can be had on @song's file now, taken and given back:
 * AXIS_MUSIC_FIX_END_AGAIN; AXIS_MUSIC_FIX_END_WAIT while a program has it open
 * for writing; AXIS_MUSIC_FIX_END_GIVEN_UP when it is not the plan's. */
AxisMusicFixEnd
axis_music_fix_song_try(
	AxisMusicFixWriter *writer,
	AxisMusicFixSong   *song,
	GError            **error
);

/* The media servers are told of each folder of @songs (AxisMusicFixSong) that a
 * write began in, once.  @writer has the disk. */
void
axis_music_fix_tell(
	const AxisMusicFixWriter *writer,
	GPtrArray                *songs
);

/* Whether a media server is still to be told of @folder (in the volume) or of a
 * folder in it, or was told less than compat.notify_quiet ago: a player that is
 * told of new tags and of a new path at once takes a song for another one. */
gboolean
axis_music_fix_notice_waits(
	const AxisMusicFixWriter  *writer,
	const gchar               *folder,
	gboolean                  *waits,
	GError                   **error
);

/* Calls the tests' hook; %FALSE ends the run as a crash would. */
gboolean
axis_music_fix_point(
	AxisMusic    *self,
	const gchar  *point,
	GError      **error
);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisMusicFixSong, axis_music_fix_song_free)

G_END_DECLS

#endif /* AXIS_MUSIC_FIX_WRITE_H */
