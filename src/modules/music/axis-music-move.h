/*
 * axis-music-move.h - albums moved to the names of the naming choice: the
 * plan, a person's yes to it, and the moves
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 8; design.md section 13, "Names and folders".)
 * A plan reads folders and writes nothing but its own rows
 * (axis-music-move-plan.c).  Files and folders move only in a run
 * (axis-music-move-run.c, album by album by axis-music-move-engine.c), which
 * only a person's yes makes, and a run of new names only while "Rename albums"
 * (AXIS_MUSIC_SETTING_RENAME_ALBUMS) is on.
 */

#ifndef AXIS_MUSIC_MOVE_H
#define AXIS_MUSIC_MOVE_H

#include "modules/music/axis-music-private.h"
#include "modules/music/axis-music-fix-write.h"

#include "jobs/axis-job-context.h"
#include "storage/axis-library-renames.h"
#include "storage/axis-volume-guard.h"

#include <sys/stat.h>

G_BEGIN_DECLS

/* The job that makes plans, on the queue of the runs of Fix tags, so that one
 * of them works at a time. */
#define AXIS_MUSIC_MOVE_PLAN_KIND "music.move_plan"

/* The job that renames, there too.  It is queued by a person's yes, by itself
 * for what waits, and by the schedule for what a crash left. */
#define AXIS_MUSIC_MOVE_RUN_KIND "music.move_run"
#define AXIS_MUSIC_MOVE_RUN_ATTEMPTS 8

/* An album of more files and folders than this is left as it is, since its
 * page could not show each. */
#define AXIS_MUSIC_MOVE_ENTRIES 2000
/* A page shows, and a yes covers, so many albums at most. */
#define AXIS_MUSIC_MOVE_BATCH 25

/* AxisMusicMoveThing.note of an undo's file that stays where it is, as its page
 * says: it is not looked for. */
#define AXIS_MUSIC_MOVE_STAYS "stays"

typedef enum
{
	AXIS_MUSIC_MOVE_SCOPE_ALBUM = 0,
	AXIS_MUSIC_MOVE_SCOPE_ARTIST,
	AXIS_MUSIC_MOVE_SCOPE_FOLDER,
	AXIS_MUSIC_MOVE_SCOPE_ALL,
	AXIS_MUSIC_MOVE_N_SCOPES
} AxisMusicMoveScope;

/* "album", "artist", "folder", "all". */
const gchar *
axis_music_move_scope_name(AxisMusicMoveScope scope);

gboolean
axis_music_move_scope_from_name(
	const gchar        *name,
	AxisMusicMoveScope *scope
);

typedef enum
{
	AXIS_MUSIC_MOVE_ARTIST = 0,	/* the folder an album is in: a folder */
	AXIS_MUSIC_MOVE_ALBUM,		/* the album's: a folder */
	AXIS_MUSIC_MOVE_DISC,		/* one in it: a folder */
	AXIS_MUSIC_MOVE_SONG,
	AXIS_MUSIC_MOVE_LYRICS,
	AXIS_MUSIC_MOVE_BESIDE,		/* goes where its folder goes */
	AXIS_MUSIC_MOVE_N_KINDS
} AxisMusicMoveKind;

/* Which of its names a thing has. */
typedef enum
{
	AXIS_MUSIC_MOVE_AT_NONE = 0,	/* a folder that the run makes: not made yet */
	AXIS_MUSIC_MOVE_AT_FROM,
	AXIS_MUSIC_MOVE_AT_TEMP,
	AXIS_MUSIC_MOVE_AT_TO,
	AXIS_MUSIC_MOVE_AT_LOST,	/* none of them */
	AXIS_MUSIC_MOVE_AT_GONE,	/* a folder that was empty, removed */
	AXIS_MUSIC_MOVE_N_AT
} AxisMusicMoveAt;

const gchar *
axis_music_move_kind_name(AxisMusicMoveKind kind);

const gchar *
axis_music_move_at_name(AxisMusicMoveAt at);

/**
 * AxisMusicMoveThing:
 *
 * A row of music_move_file: a folder or a file of an album, its name before
 * and after, and the folder it is in then: the place in the album's things of
 * another one, or -1 for the library folder itself.
 */
typedef struct
{
	gint64            id;		/* 0: not stored */
	AxisMusicMoveKind kind;
	gint              in_from;
	gint              in_to;
	gchar            *name_from;	/* in the stored form, as is the next */
	gchar            *name_to;
	gint64            library_file;	/* 0: none */
	gint64            song;		/* music_file; 0: none */
	gboolean          made;
	gboolean          empties;
	gboolean          by_temp;
	gchar            *temp;		/* nullable: once stored */
	guint64           inode;	/* 0: not known */
	gint64            size;		/* -1: a folder, or not known; so is the next */
	gint64            mtime_ns;
	AxisMusicMoveAt   at;
	gint              going;	/* an AxisMusicMoveAt, or -1 */
	gchar            *note;		/* nullable */
} AxisMusicMoveThing;

void
axis_music_move_thing_free(AxisMusicMoveThing *thing);

/* Whether @kind is a folder that the plan has files or folders in. */
gboolean
axis_music_move_kind_is_folder(AxisMusicMoveKind kind);

/* Whether the thing itself gets another name or another folder (not only the
 * folder it is in). */
gboolean
axis_music_move_thing_moves(const AxisMusicMoveThing *thing);

/* The path of the thing @index of @things below the library folder, in the
 * stored form: the one it has before the moves (@after %FALSE) or after. */
gchar *
axis_music_move_path(
	GPtrArray *things,
	gint       index,
	gboolean   after
);

/**
 * AxisMusicMoveLook:
 * @reason: (nullable): why the album is left as it is: a code of
 *   axis_music_move_reason_text()
 * @said: (nullable): what that sentence is about, in words
 * @same: it has its names already
 * @folder_from: (nullable): the album's folder, in the stored form
 * @folder_stays: (nullable): why its folder is not moved though its name is
 *   another: a code; its files get their names in it
 * @follows: the naming choice that its folder's name follows now, or -1
 *
 * What a look at an album on its disk found: the plan of it.
 */
typedef struct
{
	gchar       *reason;
	gchar       *said;
	gboolean     same;
	gint64       root;
	gint64       volume;
	gchar       *root_path;
	gchar       *folder_from;
	gchar       *folder_to;
	const gchar *folder_stays;
	gint         follows;
	GPtrArray   *things;	/* AxisMusicMoveThing, each folder before what is in it */
} AxisMusicMoveLook;

void
axis_music_move_look_free(AxisMusicMoveLook *look);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisMusicMoveLook, axis_music_move_look_free)

/**
 * axis_music_move_look:
 * @conn: a connection to read by
 * @guard: (nullable): the guard of the album's disk, when the caller has one
 *   (a run); %NULL to take one for reading
 * @naming: the choice to name it by
 *
 * Looks at the album's songs in the index and at its folder on the disk, and
 * says what every file and folder of it would be named.  Changes nothing.  An
 * album that is not to be moved, or cannot be now, has a reason.
 *
 * Returns: (transfer full) (nullable): the look, or %NULL with @error for a
 *   fault of the system
 */
AxisMusicMoveLook *
axis_music_move_look(
	AxisMusic        *self,
	AxisDbConn       *conn,
	AxisVolumeGuard  *guard,
	gint64            album,
	AxisMusicNaming   naming,
	GError          **error
);

/* Whether the album is still as the plan @a says, by a look @b now: the same
 * files and folders, each the very same on the disk, go to the same names, with
 * the same files beside them.  The artist's folder that the plan makes may be
 * there by now. */
gboolean
axis_music_move_things_same(
	GPtrArray *a,
	GPtrArray *b
);

/* The things of the album row @move_album (music_move_album), by place. */
GPtrArray *
axis_music_move_things_load(
	AxisDbConn  *conn,
	gint64       move_album,
	GError     **error
);

/* Stores them, and sets their ids and temporary names. */
gboolean
axis_music_move_things_store(
	AxisDbConn  *conn,
	gint64       move_album,
	GPtrArray   *things,
	GError     **error
);

/* The sentence of a reason, or of why a folder stays; the code itself for one
 * it does not know. */
const gchar *
axis_music_move_reason_text(const gchar *reason);

/* Whether "Rename albums" is on. */
gboolean
axis_music_move_on(AxisMusic *self);

/**
 * axis_music_move_may:
 *
 * Whether a run may begin: "Rename albums" is on and storage is not
 * read-only.  %FALSE with %AXIS_MUSIC_ERROR_REFUSED and the sentence that says
 * where to change it.
 */
gboolean
axis_music_move_may(
	AxisMusic  *self,
	GError    **error
);

/**
 * axis_music_move_plan:
 *
 * Makes a plan of the albums of @scope of @id (0 for every album) by the
 * naming choice as it is now, and queues the job that reads their folders.
 *
 * Returns: %FALSE with %AXIS_MUSIC_ERROR_NOT_FOUND when there is nothing of the
 *   kind, or no album there has a song
 */
gboolean
axis_music_move_plan(
	AxisMusic           *self,
	AxisMusicMoveScope   scope,
	gint64               id,
	const gchar         *made_by,
	gint64              *plan,
	GError             **error
);

/* The job's work: every album of the plan that was not looked at yet.  %TRUE
 * when the plan is ready, or gone. */
gboolean
axis_music_move_plan_make(
	AxisMusic     *self,
	GCancellable  *cancellable,
	gint64         plan,
	GError       **error
);

gboolean
axis_music_move_plan_job(
	AxisMusic       *self,
	AxisJobContext  *context,
	GError         **error
);

/**
 * AxisMusicMoveBatch:
 * @ids: the albums' rows (music_move_album)
 * @things: their folders and files, moved or not: at most
 *   AXIS_MUSIC_MOVE_ENTRIES, or one album's
 * @files: the files of theirs that get another path, each counted once
 * @renamed: the songs and lyrics files that get another name
 * @folders: the album folders that move
 * @digest: of all that the page shows of them; a yes is to this and no other
 *
 * What one page of a plan shows and one yes to it covers: its albums that are
 * to be moved, from the place @from (music_move_album.place; 0 for the first)
 * on.  @next is the place of the first one that did not fit, or -1.
 */
typedef struct
{
	GArray *ids;
	guint   albums;
	guint   things;
	guint   files;
	guint   renamed;
	guint   folders;
	gchar  *digest;
	gint    next;
} AxisMusicMoveBatch;

void
axis_music_move_batch_clear(AxisMusicMoveBatch *batch);

G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC(AxisMusicMoveBatch, axis_music_move_batch_clear)

gboolean
axis_music_move_batch(
	AxisDbConn          *conn,
	gint64               plan,
	gint                 from,
	AxisMusicMoveBatch  *batch,
	GError             **error
);

/* ── The moves of one album (axis-music-move-engine.c) ──────────── */

/**
 * AxisMusicMoveHand:
 *
 * An album in hand: its writer (locks and guard), and its folders and files
 * with where each of them is.
 */
typedef struct
{
	AxisMusicFixWriter  w;
	gint64              row;	/* music_move_album */
	gint64              root;
	gchar              *root_path;
	gint                tries;
	gboolean            undo;
	gchar              *by;		/* who said yes */
	gchar              *state;
	gchar              *reason;	/* nullable */
	gchar              *said;	/* nullable */
	gchar              *folder_from;
	gchar              *folder_to;
	GPtrArray          *things;
} AxisMusicMoveHand;

typedef enum
{
	AXIS_MUSIC_MOVE_END_DONE = 0,
	AXIS_MUSIC_MOVE_END_REFUSED,	/* @hand's reason and said say why; what was moved is moved */
	AXIS_MUSIC_MOVE_END_DISK,	/* the disk is away: later; said says why */
	AXIS_MUSIC_MOVE_END_FAILED	/* with an error: the job ends */
} AxisMusicMoveEnd;

/* Finds each folder and file on the disk, by its inode (and where its row does
 * not have it by size and time too), at one of its names, and records it.
 * *@lost: how many are at none, or were written into before Axis moved them, but
 * for those that stay (AXIS_MUSIC_MOVE_STAYS); *@folder_lost: the album's
 * folder, or the one it is in, is among them, and nothing can be moved.  What is
 * in a lost folder keeps its row as it is.  @hand's reason and said are of the
 * first.  Of an album that is renamed in part, a folder that a person made again
 * is taken for the one that is gone when the album's own files are in it,
 * unchanged.  _END_DISK, with said, for whatever keeps Axis from looking. */
AxisMusicMoveEnd
axis_music_move_locate(
	AxisMusicMoveHand  *hand,
	guint              *lost,
	gboolean           *folder_lost,
	GError            **error
);

/* Each move that is not made, in order, until all are or one is refused. */
AxisMusicMoveEnd
axis_music_move_forward(
	AxisMusicMoveHand  *hand,
	GError            **error
);

/* Each move that is made taken back, the last first; and the folders that the
 * run made removed, where they are empty. */
AxisMusicMoveEnd
axis_music_move_back(
	AxisMusicMoveHand  *hand,
	GError            **error
);

/* What is at a temporary name goes to its old name, or else to its new one, or
 * stays.  *@left: how many stay. */
AxisMusicMoveEnd
axis_music_move_from_temp(
	AxisMusicMoveHand  *hand,
	guint              *left,
	GError            **error
);

/* Whether a thing at a temporary name could have one of its two names now. */
gboolean
axis_music_move_can_name(const AxisMusicMoveHand *hand);

/* The folders that the run emptied, removed where nothing is in them. */
AxisMusicMoveEnd
axis_music_move_tidy(
	AxisMusicMoveHand  *hand,
	GError            **error
);

/* The path of a thing now, below the library folder, in the stored form. */
gchar *
axis_music_move_path_now(
	const AxisMusicMoveHand *hand,
	gint                     index
);

/* Whether a folder that the thing is in is at none of its names. */
gboolean
axis_music_move_in_lost(
	const AxisMusicMoveHand *hand,
	gint                     index
);

/* Whether it is a file that an undo leaves where it is. */
gboolean
axis_music_move_stays(const AxisMusicMoveThing *thing);

/* Its stat now, by that path, when it is the file or folder known. */
gboolean
axis_music_move_stat(
	const AxisMusicMoveHand *hand,
	gint                     index,
	struct stat             *st
);

/* How many files that get a name of their own have the new one now, or do not
 * have the old one. */
guint
axis_music_move_renamed(const AxisMusicMoveHand *hand);

/* The folder @path of recognition's is at @to now (R7): the unit keeps its
 * match and its answer, and its names are read again from the new path. */
gboolean
axis_music_disk_moved(
	AxisDbConn   *conn,
	gint64        root,
	const gchar  *path,
	const gchar  *to,
	GError      **error
);

/* ── A person's yes, and the run (axis-music-move-run.c) ────────── */

/**
 * axis_music_move_confirm:
 *
 * A person's yes to what one page of a plan showed (axis_music_move_batch() from
 * @from; @digest is of that).  Refused with %AXIS_MUSIC_ERROR_REFUSED while
 * "Rename albums" is off or storage is read-only, with _EXPIRED when the plan is
 * another by now, with _IN_FLIGHT while a run goes on, with _NOT_FOUND.
 */
gboolean
axis_music_move_confirm(
	AxisMusic    *self,
	gint64        plan,
	gint          from,
	const gchar  *digest,
	const gchar  *by,
	gint64       *run,
	GError      **error
);

/* The run (0: whichever is active) ends after the album in hand.  *@stopped:
 * whether there was one. */
gboolean
axis_music_move_stop(
	AxisMusic    *self,
	gint64        run,
	const gchar  *by,
	gboolean     *stopped,
	GError      **error
);

/* An album of a run that can go back: its things turned round, @left the paths
 * of the files that stay where they are, @code why it does not go back at all
 * (or %NULL). */
typedef struct
{
	gint64     row;		/* music_move_album, the run's */
	gint64     album;
	gchar     *title;
	gchar     *folder_from;	/* now; stored, as is the next */
	gchar     *folder_to;
	gchar     *code;
	GPtrArray *things;	/* AxisMusicMoveThing */
	GPtrArray *left;	/* gchar * */
} AxisMusicMoveUndoAlbum;

typedef struct
{
	GPtrArray *albums;	/* AxisMusicMoveUndoAlbum */
	guint      can;		/* albums that go back */
	guint      files;	/* and their files that get another path */
	gchar     *digest;
} AxisMusicMoveUndo;

void
axis_music_move_undo_clear(AxisMusicMoveUndo *undo);

G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC(AxisMusicMoveUndo, axis_music_move_undo_clear)

/* What an undo of @run would do, or of its one album @album (music_move_album;
 * 0: all).  Reads the index alone. */
gboolean
axis_music_move_undo_look(
	AxisMusic          *self,
	gint64              run,
	gint64              album,
	AxisMusicMoveUndo  *undo,
	GError            **error
);

/* A person's yes to it, whatever "Rename albums" says.  *@id: the run that takes
 * it back.  Refused as axis_music_move_confirm() is. */
gboolean
axis_music_move_undo_confirm(
	AxisMusic    *self,
	gint64        run,
	gint64        album,
	const gchar  *digest,
	const gchar  *by,
	gint64       *id,
	GError      **error
);

/* The job's work: what a crash left in hand, then the albums of the active run.
 * Nothing without either.  @turn: the job's (0 or 1). */
gboolean
axis_music_move_run(
	AxisMusic       *self,
	AxisJobContext  *context,
	guint            turn,
	GError         **error
);

/* Queues that job when something waits for it and none is queued. */
gboolean
axis_music_move_wake(
	AxisMusic  *self,
	GError    **error
);

/* Whether renames of the album's files are not over: its names are in between,
 * or one of its files is at a temporary name.  (Not when what is missing may
 * never come back: Axis looks for it, and nothing else waits for that.) */
gboolean
axis_music_move_in_hand(
	AxisDbConn  *conn,
	gint64       album,
	gboolean    *in_hand,
	GError     **error
);

/* Its pages (axis-music-web-move.c); called by axis_music_web_register(). */
void
axis_music_web_move_register(
	AxisMusic *self,
	AxisWeb   *web
);

/* The card on an album's or an artist's page with the button that makes a plan
 * of it, for an administrator. */
HtmxNode *
axis_music_web_move_card(
	HtmxRequest        *request,
	AxisMusicMoveScope  scope,
	gint64              id
);

/* The switch, the runs and their undo (axis-music-web-move-run.c), called by
 * axis_music_web_move_register(). */
void
axis_music_web_move_run_register(
	AxisMusic *self,
	AxisWeb   *web
);

/* The card of Rename albums on Music settings. */
HtmxNode *
axis_music_web_move_switch_card(
	AxisMusic   *self,
	HtmxRequest *request
);

/* What a press on one of these pages came to, by the address' done= (nullable). */
HtmxNode *
axis_music_web_move_notice(HtmxRequest *request);

/* On a plan's page: what confirming it does, and its button; %NULL when it has
 * no album to rename.  @made and @emptied: the folders of @batch that are. */
HtmxNode *
axis_music_web_move_confirm_card(
	AxisMusic                *self,
	HtmxRequest              *request,
	gint64                    plan,
	gint                      from,
	const AxisMusicMoveBatch *batch,
	guint                     made,
	guint                     emptied
);

/* The columns of the rows of axis_music_web_move_runs(). */
#define AXIS_MUSIC_WEB_MOVE_RUNS "SELECT id, undo::integer, state, confirmed_by, extract(epoch FROM confirmed_at)::bigint" \
	" FROM music_move_run "

/* A card with a link to each run (nullable: no run). */
HtmxNode *
axis_music_web_move_runs(AxisDbResult *runs);

G_END_DECLS

#endif /* AXIS_MUSIC_MOVE_H */
