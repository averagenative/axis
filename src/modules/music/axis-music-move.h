/*
 * axis-music-move.h - albums moved to the names of the naming choice: the
 * plan, a person's yes to it, and the moves
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 8; design.md section 13, "Names and folders".)
 * A plan reads folders and writes nothing but its own rows
 * (axis-music-move-plan.c).  Nothing here renames yet.
 */

#ifndef AXIS_MUSIC_MOVE_H
#define AXIS_MUSIC_MOVE_H

#include "modules/music/axis-music-private.h"

#include "jobs/axis-job-context.h"
#include "storage/axis-volume-guard.h"

G_BEGIN_DECLS

/* The temporary name of a thing on its way is this and its row's id (the
 * migration's too: music_move_file.temp_name). */
#define AXIS_MUSIC_MOVE_TEMP_BASE G_GINT64_CONSTANT(3000000000000000000)

/* The job that makes plans, on the queue of the runs of Fix tags, so that one
 * of them works at a time. */
#define AXIS_MUSIC_MOVE_PLAN_KIND "music.move_plan"

/* An album of more files and folders than this is left as it is, since its
 * page could not show each. */
#define AXIS_MUSIC_MOVE_ENTRIES 2000
/* A page shows, and a yes covers, so many albums at most. */
#define AXIS_MUSIC_MOVE_BATCH 25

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

G_END_DECLS

#endif /* AXIS_MUSIC_MOVE_H */
