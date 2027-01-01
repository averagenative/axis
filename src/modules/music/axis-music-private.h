/*
 * axis-music-private.h - what the Music module's files share
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef AXIS_MUSIC_PRIVATE_H
#define AXIS_MUSIC_PRIVATE_H

#include "modules/music/axis-music.h"

#include <htmx-glib.h>

#include "jobs/axis-job-context.h"
#include "probe/axis-probe-model.h"
#include "web/axis-web.h"
#include "web/axis-web-action-row.h"
#include "web/axis-web-manual.h"
#include "web/axis-web-preview.h"

G_BEGIN_DECLS

/* Pages' work handed to threads at once, beyond which a page answers 503. */
#define AXIS_MUSIC_MAX_PENDING 32

struct _AxisMusic
{
	gint          refs;		/* atomic */
	AxisDbPool   *pool;
	AxisSettings *settings;		/* owned reference, nullable */
	AxisMeta     *meta;
	AxisStorage  *storage;
	/* The searches (stage 1b): %NULL without indexers or download clients. */
	AxisAcquire  *acquire;
	/* (Stage 8.)  The download clients, for slskd (%NULL without), and what
	 * axis-music-soulseek.c remembers. */
	AxisDownloads *downloads;	/* owned reference, nullable */
	struct _AxisMusicSoulseekMemory *soulseek;
	guint         pending;		/* main loop: pages' work in flight */
	gboolean      stopping;		/* main loop */
	/* What the pages ask MusicBrainz is cancelled by this, before
	 * axis_music_stop() waits for their work. */
	GCancellable *cancel;
	GMutex        lock;
	/* The asks of MusicBrainz that failed, remembered for a while:
	 * "releases:<title id>", "artist:<id>" -> MusicFailure. */
	GHashTable   *failures;		/* (lock) */
	gint64        retry_wait_us;	/* (lock) how long they are remembered */
	/* The artists' lists that pages ask MusicBrainz for, under way
	 * (axis-music-lookup.c): key -> AxisMusicLookup. */
	GHashTable   *lookups;		/* (lock) */
	GCond         looked;		/* (lock) one ended */
	GThreadPool  *lookup_threads;	/* %NULL once stopped */
	guint         page_wait_ms;	/* (lock) for tests; 0: AXIS_MUSIC_META_WAIT_MS */
	/* The import of music (stage 1c): %NULL until axis_music_set_import(). */
	AxisImport   *import;
	/* Tests only (axis_music_set_tag_hooks_for_test()): the tag writer
	 * made to spoil what it writes, and called as each step begins. */
	AxisMusicTagTamper    tag_tamper;
	AxisMusicTagProgress  tag_progress;
	gpointer              tag_progress_data;
	/* The probe recognition reads files with (stage 4): %NULL until
	 * axis_music_set_probe(). */
	AxisProbe    *probe;
	/* For tests: a recognition run's time (0: AXIS_MUSIC_IDENTIFY_RUN_S),
	 * and its first pause after MusicBrainz asked it to slow down (0:
	 * AXIS_MUSIC_IDENTIFY_SLOW_S). */
	guint         identify_run_ms;
	guint         identify_slow_ms;
	/* Recording how a recognized folder's release was chosen (the
	 * recognition's job alone, one at a time): the folder MusicBrainz last
	 * did not answer for, after which the next is taken, how many it did not
	 * answer for in a row, and until when it is not asked again (monotonic). */
	gint64        how_after;
	guint         how_failed;
	gint64        how_wait_until;
	/* Music on disk's notice of folders that wait (atomic): 1 while it is
	 * the counted one, which it stays until at most
	 * AXIS_MUSIC_DISK_SINGLES_BACK wait, so that a count near the line
	 * does not raise a new notice at each change. */
	gint          disk_counted;
	/* For tests: MusicBrainz's requests in an hour (0: the real one), and
	 * what is called after a follow's list was read, before its albums are
	 * added (axis_music_set_follow_hook()). */
	guint         provider_hour;
	AxisMusicFollowHook follow_hook;
	gpointer      follow_hook_data;
	/* For tests (axis_music_set_moving_hook()): called by Delete this copy
	 * and by Remove and recycle its files between their two transactions. */
	AxisMusicMovingHook moving_hook;
	gpointer      moving_hook_data;
	/* The file handler that the songs' players use (stage 2): %NULL until
	 * axis_music_set_preview(); owned reference. */
	AxisWebPreview *preview;
	/* (Stage 4's import folder.)  For tests: how long what was put into an
	 * import folder must stay unchanged, in milliseconds (-1: the default,
	 * AXIS_MUSIC_IMPORT_SETTLE_S); and the import folder's notice of what
	 * waits (atomic), counted as Music on disk's is. */
	gint          import_settle_ms;
	gint          drops_counted;
	/* For tests: the entries one look at an import folder reads at most (0:
	 * AXIS_IMPORT_WATCH_MAX_ENTRIES). */
	guint         import_look_max;
	/* For tests: what a comparison of tags is told of the disk and of Axis's
	 * rights (axis_music_fix_set_hooks()); not owned. */
	const AxisMusicFixHooks *fix_hooks;
	/* The album (music_tag_album) that a comparison left as it was when the
	 * database did not take that; 0: none. */
	gint64        fix_left;		/* (lock) */
};

/* Work of a page on a worker thread, and its answer on the main loop. */
typedef void (*AxisMusicWorkFunc)(AxisMusic *self, gpointer data);
typedef HtmxResponse *(*AxisMusicDoneFunc)(AxisMusic *self, HtmxRequest *request, gpointer data);

/* Runs @work on a thread and answers with what @done returns (main loop). */
HtmxResponse *
axis_music_web_dispatch(
	AxisMusic          *self,
	HtmxRequest        *request,
	AxisMusicWorkFunc   work,
	AxisMusicDoneFunc   done,
	gpointer            data,
	GDestroyNotify      free_data
);

/* ── What pages ask MusicBrainz (axis-music-lookup.c) ───────────── */

/*
 * One look-up at MusicBrainz that a page asked for, on a thread of its own,
 * so that the page can answer before it ends, and a second page that asks
 * the same joins it.  What is after @done is written by its thread before
 * @done is set, and only read from then on.
 */
typedef struct
{
	gint                  refs;	/* atomic */
	gchar                *key;
	gint64                artist_id;	/* whose list */
	gboolean              done;	/* (lock) */
	gchar                *problem;	/* why it failed, in words for the page */
} AxisMusicLookup;

void
axis_music_lookups_init(AxisMusic *self);

/* Ends every look-up and waits for their threads (axis_music_stop(), the
 * cancellable cancelled before); nothing is looked up afterwards. */
void
axis_music_lookups_stop(AxisMusic *self);

/* The look-up of the list of the stored artist @artist_id's albums, joined
 * when it is under way, else started, and waited for as long as a page
 * waits.  *@done: it ended: the list is stored, or its failure is remembered
 * (AXIS_MUSIC_FAILED_ARTIST) in the words of .problem.  Returns: free with
 * axis_music_lookup_unref(). */
AxisMusicLookup *
axis_music_lookup_artist(
	AxisMusic *self,
	gint64     artist_id,
	gboolean  *done
);

/* Whether that list is being asked for now. */
gboolean
axis_music_lookup_artist_running(
	AxisMusic *self,
	gint64     artist_id
);

/* How long a page is held for MusicBrainz (axis_music_set_page_wait_ms()). */
guint
axis_music_page_wait_ms(AxisMusic *self);

void
axis_music_lookup_unref(AxisMusicLookup *lookup);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisMusicLookup, axis_music_lookup_unref)

/* (Stage 1c.)  In a statement on music_album a: the release an album's
 * songs are counted against (axis_album_counted_release(): the chosen one
 * while it is the album's, else the one matched, else the reference), its
 * number of tracks, and how many of those tracks have a present file of
 * the album, by recording.  An album whose every song is filed: WHOLE. */
#define AXIS_MUSIC_COUNTED_SQL \
	"coalesce((SELECT cr.id FROM meta_music_release cr WHERE cr.id = a.chosen_release_id" \
	" AND cr.title_id = a.title_id), (SELECT mr.id FROM meta_music_release mr WHERE mr.id = a.matched_release_id" \
	" AND mr.title_id = a.title_id), (SELECT rr.id FROM meta_music_group mg JOIN meta_music_release rr" \
	" ON rr.id = mg.reference_release_id AND rr.title_id = mg.title_id WHERE mg.title_id = a.title_id))"
#define AXIS_MUSIC_SONGS_SQL \
	"(SELECT count(*) FROM meta_music_track st WHERE st.release_id = " AXIS_MUSIC_COUNTED_SQL \
	" AND EXISTS (SELECT 1 FROM music_file sf JOIN library_file slf ON slf.id = sf.file_id" \
	" WHERE sf.album_id = a.id AND sf.recording_id = st.recording_id AND slf.state = 'present'))"
#define AXIS_MUSIC_TRACKS_SQL \
	"coalesce((SELECT ct.track_count FROM meta_music_release ct WHERE ct.id = " AXIS_MUSIC_COUNTED_SQL "), 0)"
#define AXIS_MUSIC_WHOLE_SQL \
	"(" AXIS_MUSIC_TRACKS_SQL " > 0 AND " AXIS_MUSIC_SONGS_SQL " >= " AXIS_MUSIC_TRACKS_SQL ")"

/* (Stage 4's second part.)  Of the second copy @u (music_disk_unit, sure,
 * second_copy) of an album Axis still manages: one of its files is present
 * and fits a song that the album has in no present file of its own (its own
 * copy was deleted, or its files are gone).  Such a copy is recognized again
 * first (axis-music-identify.c), and the album's search waits for it
 * (axis-music-search.c).  (Of an album a person removed, album_id is NULL:
 * never, or the album would come back by itself.)
 *
 * second_recordings has, for each of second_files, the recording that the
 * album's song is of; or, of a song that is on no track and so of none (R10),
 * that song's file, less than 0. */
#define AXIS_MUSIC_COPY_STALE_SQL(u) \
	"(" u ".album_id IS NOT NULL AND EXISTS (SELECT 1 FROM unnest(" u ".second_files, " u ".second_recordings)" \
	" AS cs (file_id, recording_id) JOIN library_file csf ON csf.id = cs.file_id AND csf.state = 'present'" \
	" WHERE NOT EXISTS (SELECT 1 FROM music_file csm WHERE csm.album_id = " u ".album_id" \
	" AND (csm.recording_id = cs.recording_id OR csm.file_id = -cs.recording_id))))"

/* Of the album $1: its imports that are open (waiting, running or held),
 * and its grabs that are open (a download sent, or waiting To import).
 * While either is, the album's files may be changing, so nothing moves them
 * into the recycle folder (Delete this copy, and Remove and recycle its
 * files). */
#define AXIS_MUSIC_ALBUM_OPEN_SQL \
	"SELECT (SELECT count(*) FROM import WHERE module = 'music' AND owner_id = $1::bigint" \
	" AND state IN ('waiting', 'running', 'blocked')), (SELECT count(*) FROM music_grab WHERE album_id =" \
	" $1::bigint AND closed_at IS NULL)"

/* What a copy re-queued for recognition keeps of a person's answer: the
 * album it is, when a person decided so (recognition asks nothing again). */
#define AXIS_MUSIC_COPY_ANSWER_SQL \
	"answer_title_id = CASE WHEN decided_by IS NOT NULL THEN title_id END"

/* (Stage 4's second part.)  The copy @cw (music_disk_unit) of its album on
 * disk waits to be recognized again (one a person's action or Duplicates
 * sent back, at the front of recognition, or a second copy that is the
 * album's songs now). */
#define AXIS_MUSIC_COPY_WAITING_SQL(cw) \
	"(" cw ".kind = 'album' AND " cw ".gone_at IS NULL AND ((" cw ".state = 'pending' AND " cw ".asked_at IS NOT NULL)" \
	" OR (" cw ".state = 'sure' AND " cw ".code = 'second_copy' AND " AXIS_MUSIC_COPY_STALE_SQL(cw) ")))"

/* (Stage 4's second part.)  A copy of the album @a on disk waits to be
 * recognized again: the album's search waits, so that Get this album does
 * not look for songs that a folder of the library holds. */
#define AXIS_MUSIC_COPY_WAITS_SQL(a) \
	"EXISTS (SELECT 1 FROM music_disk_unit cw WHERE cw.album_id = " a ".id AND " AXIS_MUSIC_COPY_WAITING_SQL("cw") ")"

/* Queues recognition now (one at a time), on @conn (in its transaction) or
 * the pool. */
gboolean
axis_music_identify_queue(
	AxisMusic   *self,
	AxisDbConn  *conn,
	GError     **error
);

/* The module's settings. */
const AxisSettingInfo *
axis_music_setting_table(void);

/* "Copperfen Nights by Bo Sample", for the history. */
gchar *
axis_music_label_of(
	AxisDbConn  *conn,
	gint64       title_id,
	GError     **error
);

/* One entry of an album's history, in the open transaction (or alone),
 * about the search @search_id and the grab @grab_id (0 for none). */
gboolean
axis_music_store_event(
	AxisDbConn   *conn,
	gint64        album_id,
	gint64        title_id,
	const gchar  *label,
	const gchar  *kind,
	const gchar  *text,
	const gchar  *user,
	gint64        search_id,
	gint64        grab_id,
	GError      **error
);

/* Queues the album's search of @cause (in the open transaction or alone);
 * *@created whether a job was made (one of its key in hand makes none). */
gboolean
axis_music_store_enqueue_search(
	AxisDbConn   *conn,
	gint64        album_id,
	const gchar  *cause,
	const gchar  *user,
	gboolean     *created,
	GError      **error
);

/* The member of a search's job that makes it no search: the album's list is
 * told of Soulseek's answer (axis_music_run_list_again()). */
#define AXIS_MUSIC_SEARCH_KEPT "kept"

/* Queues that for the album's latest manual search; *@created as above.  A
 * person's press while it is queued makes it a search that asks. */
gboolean
axis_music_store_enqueue_list_again(
	AxisDbConn  *conn,
	gint64       album_id,
	gboolean    *created,
	GError     **error
);

/* axis-music-soulseek.c's memory: g_free(). */
struct _AxisMusicSoulseekMemory *
axis_music_soulseek_memory_new(void);

/* The follow-up's part (axis-music-import.c): an import for each completed
 * download, another look at those that wait, and a grab whose download is
 * gone before it was imported closed (task 3.15). */
gboolean
axis_music_request_imports(
	AxisMusic                *self,
	AxisAcquireFollowReport  *report,
	GError                  **error
);

/* For the follows of artists (stage 5; axis-music-follow.c): what
 * axis-music.c does of adding albums, in an open transaction. */
gboolean
axis_music_in_transaction(
	AxisMusic  *self,
	gboolean  (*func)(AxisMusic *self, AxisDbConn *conn, gpointer data, GError **error),
	gpointer    data,
	GError    **error
);

/* One album added in the open transaction (axis_music_add()'s part). */
gboolean
axis_music_add_on(
	AxisMusic           *self,
	AxisDbConn          *conn,
	const AxisMusicAdd  *add,
	const gchar         *user,
	gint64              *album_id,
	GError             **error
);

/* The albums @title_ids of the artist @artist_id added in the open
 * transaction (axis_music_add_many()'s part), as @how ("artist_list" when
 * NULL) and by the follow @follow_id (0 for none); *@added how many were
 * not managed already. */
gboolean
axis_music_add_picks_on(
	AxisMusic     *self,
	AxisDbConn    *conn,
	gint64         artist_id,
	const GArray  *title_ids,
	gint64         profile_id,
	gint64         root_id,
	const gchar   *how,
	gint64         follow_id,
	const gchar   *user,
	guint         *added,
	GError       **error
);

/* That the profile and the folder may be an album's (0: the default
 * profile, and none yet), in the open transaction. */
gboolean
axis_music_check_choices(
	AxisMusic    *self,
	AxisDbConn   *conn,
	gint64       *profile_id,
	gint64        root_id,
	GError      **error
);

/* The rows of music_artist as the albums' credits are now. */
gboolean
axis_music_artists_settle(
	AxisDbConn  *conn,
	GError     **error
);

/* An album's title as a follow compares it with the albums a person said
 * no to or has (axis_release_title_key(), at most 1,000 characters; "" when
 * it has none). */
gchar *
axis_music_album_key(const gchar *title);

/* That a person said no to the stored album @title_id (@how: "removed" or
 * "unticked"), in the open transaction: a row of music_follow_skip for each
 * artist credited on it and each of its MusicBrainz ids, so that no follow
 * adds it again, whatever follows are kept now or later. */
gboolean
axis_music_refuse_on(
	AxisDbConn   *conn,
	gint64        title_id,
	const gchar  *how,
	const gchar  *user,
	GError      **error
);

/* The album @album_id (of the title @title_id, named @label, its row locked
 * by the caller) removed as a person removes it, in the open transaction:
 * its refusal (axis_music_refuse_on()), its row, and the event @text.  The
 * caller settles the artists' rows (axis_music_artists_settle()) after. */
gboolean
axis_music_remove_on(
	AxisMusic    *self,
	AxisDbConn   *conn,
	gint64        album_id,
	gint64        title_id,
	const gchar  *label,
	const gchar  *text,
	const gchar  *user,
	GError      **error
);

/* ── The player (stage 2, axis-music-player.c) ──────────────────── */

/* A song of an album that has a file, in the order of the release. */
typedef struct
{
	gint64               track_id;	/* the release's track */
	gint64               file_id;	/* its library file */
	gchar               *title;
	gint64               length_ms;	/* 0 for unknown */
	AxisWebPreviewAudio *audio;	/* (nullable) what a browser makes of it: only when asked for */
} AxisMusicSong;

typedef struct
{
	GPtrArray *entries;	/* AxisMusicSong, in the order of the release */
	gchar     *album;
	gchar     *artist;	/* (nullable) */
} AxisMusicSongs;

/* The album's songs that have a present file, matched to the tracks of
 * @release by track and then by recording; with @players, what a browser
 * makes of each file.  Blocks on the database. */
AxisMusicSongs *
axis_music_songs_load(
	AxisMusic                  *self,
	gint64                      album_id,
	const gchar                *album,
	const gchar                *artist,
	const AxisMetaMusicRelease *release,
	gboolean                    players,
	GError                    **error
);

void
axis_music_songs_free(AxisMusicSongs *songs);

const AxisMusicSong *
axis_music_songs_find(
	const AxisMusicSongs *songs,
	gint64                track_id
);

/* The cell of a song's row that holds its player (for an administrator),
 * or "In the library" or "Not in the library".  No I/O. */
HtmxNode *
axis_music_songs_cell(
	HtmxRequest          *request,
	gint64                album_id,
	const AxisMusicSongs *songs,
	gint64                track_id
);

void
axis_music_player_register(
	AxisMusic *self,
	AxisWeb   *web
);

/* The pages (axis-music-web.c). */
void
axis_music_web_register(
	AxisMusic *self,
	AxisWeb   *web
);

/* Music on disk and Missing songs (axis-music-web-disk.c, stage 4); called
 * by axis_music_web_register(). */
void
axis_music_web_disk_register(
	AxisMusic *self,
	AxisWeb   *web
);

/* The confirmation of many folders' proposed albums at once
 * (axis-music-web-disk-confirm.c); called by axis_music_web_register(). */
void
axis_music_web_disk_confirm_register(
	AxisMusic *self,
	AxisWeb   *web
);

/* The most folders that one confirmation takes.  One request compares, or
 * answers, them all, about a hundredth of a second each at the worst, so that
 * the page comes back within seconds; the rest of a longer list is confirmed
 * next. */
#define AXIS_MUSIC_DISK_CONFIRM_MAX 500

/* The folders ticked in @request's form: "folder-<id>=<title id>", the album
 * that the page proposed, as folder id -> title id (both gint64 *).  %FALSE for
 * a field that is no such pair, or for more than AXIS_MUSIC_DISK_CONFIRM_MAX. */
gboolean
axis_music_web_disk_ticked(
	HtmxRequest  *request,
	GHashTable  **ticks
);

/* A field "1,2,3" of folder ids, at most a page of them (%FALSE for more, or
 * for one that is no id). */
gboolean
axis_music_web_disk_ids(
	const gchar  *text,
	GArray      **ids
);

/* What a confirmation left out, "12-answered.13-changed": the ids, and the
 * words, each one of a fixed few (%NULL for a word or an id that is not).
 * *@words: (element-type utf8), as many as ids. */
void
axis_music_web_disk_left_out(
	const gchar  *text,
	GArray      **ids,
	GPtrArray   **words
);

/* ── The import folder (stage 4's second part) ───────────────────── */

/* (Stage 4.)  What a question begins with when a person's answer to filing
 * among their songs no longer fits it (album_decide()). */
#define AXIS_MUSIC_ASKED_AGAIN \
	"Your folders changed since you answered, so Axis asks again. "

/* (Stage 4's second part.)  What the question of tracks that fit only in
 * part begins with when the files put into an import folder changed after a
 * person said yes to it. */
#define AXIS_MUSIC_NEAR_ASKED_AGAIN \
	"These files changed since you answered, so Axis asks again. "

/* One audio file of what was put into an import folder, as it was read:
 * its name and its disc folder's (shown), and what the probe said (%NULL
 * when it could not be read). */
typedef struct
{
	gchar         *name;
	gchar         *dir;
	AxisMediaInfo *info;
} AxisMusicDropFile;

/*
 * What recognition (axis-music-identify.c) made of the files of one name in
 * an import folder, by the rules of Music on disk (design.md section 11):
 * @state "sure" (@title_id the album), "asked" (@code, @candidates of
 * meta_title ids, @title_id the nearest), "not_recognized" (@code), or
 * "later" (MusicBrainz could not be asked now: @reason says why).
 */
typedef struct
{
	gchar  *state;
	gchar  *code;
	gchar  *reason;
	GArray *candidates;	/* gint64 */
	gint64  title_id;
} AxisMusicDropVerdict;

void
axis_music_drop_verdict_clear(AxisMusicDropVerdict *verdict);

/* Recognition of @files (AxisMusicDropFile), the files of the folder whose
 * stored path from the import folder's top is @path (what its names say is
 * evidence as a folder's on disk is), with a person's @answer (a meta_title
 * id, or 0).  Nothing is written. */
gboolean
axis_music_identify_drop(
	AxisMusic             *self,
	const gchar           *path,
	GPtrArray             *files,
	gint64                 answer,
	GCancellable          *cancellable,
	AxisMusicDropVerdict  *verdict,
	GError               **error
);

/* The answer a person gave to filing among their own songs for the album
 * @album_id's open import of what was put into an import folder (*@how and
 * *@question %NULL for none), the token of the question of songs that fit
 * only in part they said yes to (*@near, %NULL for none: a yes to that
 * question counts for that question only), the name of that import
 * folder (*@folder,
 * %NULL when the album has no such import open), and whether that folder's
 * "Tag what this folder brings in" is on (*@tags), on @conn
 * (axis-music-import-folder.c, for the import's resolve()). */
gboolean
axis_music_drop_agreed(
	AxisDbConn  *conn,
	gint64       album_id,
	gchar      **how,
	gchar      **question,
	gchar      **near,
	gchar      **folder,
	gboolean    *tags,
	GError     **error
);

/* Whether a folder of the stored name @name is a part of the album of the
 * folder it is in: a disc's ("CD2") or its bonus tracks' (recognition's
 * rule, axis-music-identify.c). */
gboolean
axis_music_part_of_album(const gchar *name);

/* The folder of the album that the file at @path (stored form, below its
 * library folder) is of, as recognition groups files: its own folder, or for a
 * disc's its parent.  "" for the library folder itself. */
gchar *
axis_music_disk_folder_of(const gchar *path);

/* How long an import of an album that Fix tags writes waits before it looks
 * again. */
#define AXIS_MUSIC_FIX_WAIT_S 600

/**
 * axis_music_fix_album_written:
 * @conn: a connection in a transaction
 * @writes: (out): whether a run of Fix tags writes the files of the album
 *   @album_id now, or puts them back (its row of a plan is "writing" or
 *   "putting_back")
 *
 * (Task 8.6, I1.)  Locks the album's row until the transaction ends, then
 * looks.  A run begins an album under the same lock, and not while an import
 * of the album is "running"; an import asks here once it is.
 */
gboolean
axis_music_fix_album_written(
	AxisDbConn  *conn,
	gint64       album_id,
	gboolean    *writes,
	GError     **error
);

/* What becomes of "Replace this album's files with these" of an album that a
 * person confirmed, until every song has its new file or the import ends. */
typedef enum
{
	AXIS_MUSIC_REPLACING_NOT,
	AXIS_MUSIC_REPLACING_GOES_ON,	/* its import waits or runs: it goes on by itself */
	AXIS_MUSIC_REPLACING_STANDS	/* its import waits for a person to retry or to dismiss it */
} AxisMusicReplacing;

/* Why Rename albums, Fix tags and their undos let such an album be: the reason's
 * code, and what a run says while it waits for one that goes on. */
#define AXIS_MUSIC_REPLACING_CODE  "being_replaced"
#define AXIS_MUSIC_REPLACING_WAITS "Its files are being replaced with those of a download first."

/* (Task 8.15.)  The confirmation names each file and its place as they were
 * then, so that nothing else renames or writes the album's files before it is
 * over.  Asked again under the lock of the album's row
 * (axis_music_fix_album_written()), which the confirmation takes. */
gboolean
axis_music_replacing(
	AxisDbConn          *conn,
	gint64               album_id,
	AxisMusicReplacing  *state,
	GError             **error
);

/* Whether an undo of Fix tags goes on that still has to do with the album
 * @album_id (0: any undo).  Asked under the lock of the album's row, which its
 * confirmation takes. */
gboolean
axis_music_fix_undo_active(
	AxisDbConn  *conn,
	gint64       album_id,
	gboolean    *active,
	GError     **error
);

/* The room that Fix tags holds in the recycle folders of every disk. */
gboolean
axis_music_fix_held_all(
	AxisMusic  *self,
	guint64    *held,
	GError    **error
);

/* The originals that Fix tags holds of the album @album_id, which is about to be
 * removed from Axis with the rows that name them, are written down with what a
 * look at their songs needs (music_tag_original).  None gets an end here: the
 * release pass looks @retention_s (at least a day) from now, and lets them go
 * only when every song of the album stands.  @label: the album's name. */
gboolean
axis_music_fix_originals_end(
	AxisDbConn  *conn,
	gint64       album_id,
	const gchar *label,
	gint64       retention_s,
	GError     **error
);

/* The originals that Fix tags holds of the songs whose files the confirmed
 * replacing of the album @album_id with the download @download_id replaced (task
 * 8.15).  Each is of a file that is no longer the song's, so that no look at the
 * song could let it go: it gets an end here, as long from now as the page of the
 * confirmation said that the files that went are kept (at least a day), and not
 * before its own period is over. */
gboolean
axis_music_fix_originals_replaced(
	AxisDbConn  *conn,
	gint64       album_id,
	gint64       download_id,
	GError     **error
);

/**
 * AxisMusicFixOriginals:
 * @files: how many originals Fix tags holds of the albums asked for, of @bytes
 * @going: and how many it let go already, of @going_bytes: the next cleanup
 *   removes them, or a person let them go, for their period
 * @going_at: when the last of those goes (seconds since the epoch); 0: at the
 *   next cleanup
 */
typedef struct
{
	guint   files;
	guint64 bytes;
	guint   going;
	guint64 going_bytes;
	gint64  going_at;
} AxisMusicFixOriginals;

/* @albums: ids, as a bigint[]'s text. */
gboolean
axis_music_fix_originals_of(
	AxisDbConn             *conn,
	const gchar            *albums,
	AxisMusicFixOriginals  *out,
	GError                **error
);

/**
 * AxisMusicFixKeptAlbum:
 * @album: its id, also of one that is removed from Axis
 * @there: it is in Axis
 * @title: its title, or the name that it had; %NULL: Axis does not know it
 * @title_id: 0 for one that is removed
 * @where: (element-type utf8): the folders of its originals, each "folder on
 *   disk"
 * @files: how many originals of it are kept, of @bytes
 * @says: (element-type utf8): each that has a reason of its own: "01.mp3: The
 *   song is gone from its place, since 2026-12-30 10:00"
 * @places: (element-type utf8): where each of them is: "01.mp3: /x/.axis-recycle/y"
 * @looks: Axis looks at its songs again each day
 * @stays: Axis looks at none of them, and deletes no original by itself
 * @until: when the time of those of a removed album is over that no look has a
 *   reason for; 0: there is none
 */
typedef struct
{
	gint64     album;
	gboolean   there;
	gchar     *title;
	gint64     title_id;
	GPtrArray *where;
	guint      files;
	guint64    bytes;
	GPtrArray *says;
	GPtrArray *places;
	gboolean   looks;
	gboolean   stays;
	gint64     until;
} AxisMusicFixKeptAlbum;

/* The most albums whose holds one press ends. */
#define AXIS_MUSIC_FIX_KEPT_ALBUMS 100

/**
 * AxisMusicFixKept:
 * @albums: (element-type AxisMusicFixKeptAlbum): the first of them, at most
 *   AXIS_MUSIC_FIX_KEPT_ALBUMS
 * @more: how many others there are
 * @files: the originals of @albums, of @bytes
 * @keep_s: how long the recycle folder keeps them once their hold is ended
 * @ids: their rows of import_recycle, as an array's text
 * @digest: of all that a page shows of @albums, and of @keep_s
 *
 * The originals of Fix tags whose period is over, and that are kept without an
 * end because of what the look at their songs found, and all those of albums
 * that are no longer in Axis (axis-music-fix-kept.c).
 */
typedef struct
{
	GPtrArray *albums;
	guint      more;
	guint      files;
	guint64    bytes;
	gint64     keep_s;
	gchar     *ids;
	gchar     *digest;
} AxisMusicFixKept;

void
axis_music_fix_kept_clear(AxisMusicFixKept *kept);

G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC(AxisMusicFixKept, axis_music_fix_kept_clear)

/* Those of the album @album; 0: of every album. */
gboolean
axis_music_fix_kept_load(
	AxisMusic         *self,
	gint64             album,
	AxisMusicFixKept  *kept,
	GError           **error
);

/* The hold of these originals ends at the word of the person @by, who saw what
 * @digest says: they are kept for AxisMusicFixKept.keep_s more, as any replaced
 * file, and the cleanup then removes them, whatever their songs are.
 * %AXIS_MUSIC_ERROR_EXPIRED, with nothing changed, when they are others by
 * now.  *@kept: what was ended. */
gboolean
axis_music_fix_kept_end(
	AxisMusic         *self,
	gint64             album,
	const gchar       *digest,
	const gchar       *by,
	AxisMusicFixKept  *kept,
	GError           **error
);

/* What becomes of them when their albums are removed from Axis, for the page
 * that confirms it; %NULL when there are none.  @songs: the songs stay in the
 * library, so that the look at them can find them. */
gchar *
axis_music_fix_originals_say(
	const AxisMusicFixOriginals *originals,
	gboolean                     songs,
	gint64                       retention_s
);

/* A file of a folder of recognition's, as the index has it (library_file;
 * a time that the index does not have is 0). */
typedef struct
{
	gint64 id;
	gint64 size;
	gint64 inode;
	gint64 mtime_sec;
	gint64 mtime_nsec;
} AxisMusicDiskFile;

/* The stamp of a folder of the kind @kind ("album" or "songs"): the SHA-256
 * of the kind and of its files' ids, sizes, inodes and modification times
 * (tags written again in place change the last), by id.  A folder whose
 * stamp is the one stored is not looked at again.  (transfer full) */
gchar *
axis_music_disk_stamp(
	const AxisMusicDiskFile *files,
	guint                    n_files,
	const gchar             *kind
);

/**
 * axis_music_disk_written:
 * @conn: a connection in the caller's transaction, in which the file's row
 *   of the index (library_file) was updated to what Axis wrote
 * @was: the file as the index had it before that update
 * @info: what the probe read in the written file
 * @kept: (out): whether the folder's stamp was written anew
 *
 * (Task 8.6, R6.)  Axis wrote the tags of a file: what recognition knows of
 * the file (music_disk_file) becomes what @info says, and its album folder's
 * stamp the one that the next scan will find, so that recognition does not
 * look at the folder again for what Axis itself wrote.  The folder's state,
 * its album and how its release was chosen stay.  When another file of the
 * folder changed or went since recognition last looked, or recognition has the
 * folder still to read or to match ("pending", or its files not read), the
 * stamp stays, and recognition looks at the folder after the next scan as it
 * would have.  A
 * file that recognition reads in no folder is left alone.  One call for each
 * file.
 */
gboolean
axis_music_disk_written(
	AxisDbConn               *conn,
	const AxisMusicDiskFile  *was,
	const AxisMediaInfo      *info,
	gboolean                 *kept,
	GError                  **error
);

/* The import folder's page and notices (axis-music-web-import-folder.c). */
void
axis_music_web_import_folder_register(
	AxisMusic *self,
	AxisWeb   *web
);

/* The credit of a track, a recording, a release or an album, and its artists'
 * ids in the credit's order, one to a line: (credit, n, mbids) of a lateral
 * join. */
#define AXIS_MUSIC_CREDIT_SQL(column) "(SELECT string_agg(coalesce(c.credited, ar.name) || coalesce(c.join_phrase, ''), ''" \
	" ORDER BY c.position) AS credit, count(*) AS n, string_agg(ar.mbid::text, E'\\n' ORDER BY c.position) AS mbids" \
	" FROM meta_music_credit c JOIN meta_music_artist ar ON ar.id = c.artist_id WHERE c." column ")"

/*
 * (Fix tags, axis-music-fix-compare.c.)  Whether the recognized folder
 * @unit_id would be recorded today, by the releases of its album as they are
 * stored now, as one whose files fit its release alone (only_fit), told apart
 * from the others by more than the year or a length just over the limit:
 * recognition's own test (axis-music-identify.c, how_chosen()) made again.
 * Reads the database only: it asks MusicBrainz nothing and writes nothing.
 */
gboolean
axis_music_identify_only_fit_now(
	AxisMusic  *self,
	gint64      unit_id,
	gboolean   *only_fit,
	GError    **error
);

/* The files that the album's page and its history name at most, of those on no
 * track of the chosen release. */
#define AXIS_MUSIC_UNPLACED_SAID 10

/* What came of matching an album's songs to a release: how many songs it has
 * in the library (@songs), how many of them are on a track of the release
 * (@on), and the names of files, shown (with their folders where two have one
 * name): @copies, always with its folders, of a song whose track another file
 * is on, which is named with it; @left, the other songs on no track of it;
 * @earlier, those on a track by their earlier match alone, their files having
 * no title in their tags, as far as Axis has read them, and another name;
 * @by_id, those on the track whose recording their files name, with both titles,
 * since the title in the file is another song's.  In
 * @left and @off, one whose title is not that of the track that its earlier
 * match says is named with both titles, and one whose number or earlier match
 * names a track with its title and more with both tracks.  Then as it was before: @off, the songs that were on no
 * track of it, and @away, those whose files are not there.  @too_many: more
 * songs or tracks than Axis matches (AXIS_MUSIC_ASSIGN_MAX_FILES, _TRACKS),
 * so none was matched. */
typedef struct
{
	guint      songs;
	guint      on;
	GPtrArray *left;
	GPtrArray *copies;
	GPtrArray *earlier;
	GPtrArray *by_id;
	GPtrArray *off;
	GPtrArray *away;
	gboolean   too_many;
} AxisMusicMatched;

void
axis_music_matched_clear(AxisMusicMatched *matched);

/*
 * (R10 of design.md section 13, axis-music-identify.c.)  Matches the present
 * songs of the album @album_id (its row locked by the caller, in the open
 * transaction) again to the tracks of @release_id, a release of its title
 * @title_id, by axis_music_place_songs(), of what the files say as they were
 * last read.  A song that is no track of the release keeps its track of
 * another; one that is on a track of the release that nothing says it is has
 * none then, and no recording.  No folder is recognized again, no file is
 * opened, and MusicBrainz is asked nothing.  Without @change nothing is
 * written, and *@matched (always filled; clear it after) says what would be,
 * its @copies only of songs that are on no track of the release now, and its
 * @earlier and @by_id only of those that stay where they are.
 */
gboolean
axis_music_identify_match_songs(
	AxisDbConn        *conn,
	gint64             album_id,
	gint64             title_id,
	gint64             release_id,
	gboolean           change,
	AxisMusicMatched  *matched,
	GError           **error
);

/* Fix tags (axis-music-fix.c): the checks of its settings' values. */
void
axis_music_fix_add_validators(void);

/* The groups that a person keeps in every album now, as an array of
 * PostgreSQL's: "{title,date}". */
gchar *
axis_music_fix_tags_keep_array(AxisMusic *self);

/* Its pages (axis-music-web-fix.c); called by axis_music_web_register().
 * And its cards on Music settings, and the groups that the second one's form
 * ticked, as the setting's text (one name a line).  @refused: that form was
 * posted in @request and not saved, so the card shows what it holds. */
void
axis_music_web_fix_register(
	AxisMusic *self,
	AxisWeb   *web
);

HtmxNode *
axis_music_web_fix_card(
	AxisMusic   *self,
	HtmxRequest *request,
	guint64      held
);

HtmxNode *
axis_music_web_fix_keep_card(
	AxisMusic   *self,
	HtmxRequest *request,
	gboolean     refused
);

gchar *
axis_music_web_fix_keep_posted(HtmxRequest *request);

/* (Stage 8.)  Soulseek's card on Music settings and the pages it leads to
 * (axis-music-web-soulseek.c); called by axis_music_web_register().  The card's
 * facts are read on the worker thread, without asking slskd for anything;
 * @refused (nullable): why its form was not saved. */
typedef struct _AxisMusicWebSoulseek AxisMusicWebSoulseek;

AxisMusicWebSoulseek *
axis_music_web_soulseek_load(
	AxisMusic  *self,
	GError    **error
);

void
axis_music_web_soulseek_free(AxisMusicWebSoulseek *view);

HtmxNode *
axis_music_web_soulseek_card(
	HtmxRequest                *request,
	const AxisMusicWebSoulseek *view
);

/* Soulseek's part of Search by hand: its line, and what its folders are.  The
 * part follows an answer that is on its way, and draws the list anew once when
 * it has changed since (@seen, NULL for the page itself, is the list that the
 * page shows). */
typedef struct _AxisMusicWebSoulseekLook AxisMusicWebSoulseekLook;

AxisMusicWebSoulseekLook *
axis_music_web_soulseek_look(
	AxisMusic  *self,
	gint64      album_id,
	GError    **error
);

void
axis_music_web_soulseek_look_free(AxisMusicWebSoulseekLook *look);

HtmxNode *
axis_music_web_soulseek_look_node(
	HtmxRequest                    *request,
	gint64                          album_id,
	const AxisMusicWebSoulseekLook *look,
	const AxisAcquireSearchInfo    *search,
	const GPtrArray                *candidates,
	const gchar                    *seen
);

/* Fills @read's names, notes and where for the folders among its releases. */
gboolean
axis_music_web_soulseek_listed(
	AxisMusic          *self,
	gint64              album_id,
	AxisWebManualRead  *read,
	GError            **error
);

void
axis_music_web_soulseek_register(
	AxisMusic *self,
	AxisWeb   *web
);

/* What every page of a comparison says. */
#define AXIS_MUSIC_WEB_READS_ONLY "Opening this page writes, moves and renames no file."

/* Where read-only storage is switched off. */
#define AXIS_MUSIC_WEB_READ_ONLY_PLACE "/admin/settings#setting-storage-read_only"

/* Tag plans, a comparison's page and the presses that start, stop and go on
 * with one (axis-music-web-tags.c); an album's plan, and the files left as
 * they are (axis-music-web-tags-album.c).  Both called by
 * axis_music_web_register(). */
void
axis_music_web_tags_register(
	AxisMusic *self,
	AxisWeb   *web
);

void
axis_music_web_tags_album_register(
	AxisMusic *self,
	AxisWeb   *web
);

/* The Tags card of an album's page, an administrator's: what it shows, read
 * on a worker thread (%NULL in *@tags for an album without a song on disk),
 * and the card; @on_plan: on the page of the plan, which it does not lead
 * to. */
typedef struct _AxisMusicAlbumTags AxisMusicAlbumTags;

gboolean
axis_music_album_tags_load(
	AxisMusic            *self,
	gint64                album_id,
	AxisMusicAlbumTags  **tags,
	GError              **error
);

void
axis_music_album_tags_free(AxisMusicAlbumTags *tags);

HtmxNode *
axis_music_web_tags_card(
	AxisMusic                 *self,
	HtmxRequest               *request,
	const AxisMusicAlbumTags  *tags,
	gboolean                   on_plan
);

/* What a person chooses about an album's plan, each a post
 * (axis-music-web-tags-choose.c); called by axis_music_web_register(). */
void
axis_music_web_tags_choose_register(
	AxisMusic *self,
	AxisWeb   *web
);

/* Of an album a (music_tag_album) of a plan, and its music_album m: a write
 * would change a file of it; it has a file that Axis cannot write; and it was
 * compared with what a person keeps of it now, in it and, as the parameter
 * @every (axis_music_fix_tags_keep_array()), in every album. */
#define AXIS_MUSIC_WEB_TAGS_CHANGES_SQL "EXISTS (SELECT 1 FROM music_tag_file x WHERE x.tag_album_id = a.id" \
	" AND x.verdict = 'changes')"
#define AXIS_MUSIC_WEB_TAGS_LEFT_SQL "EXISTS (SELECT 1 FROM music_tag_file x WHERE x.tag_album_id = a.id" \
	" AND x.verdict = 'left')"
/* ... and whether some file's write would take a value from the song's track
 * while nothing in the file itself says that it is that track (section 13,
 * R10), or an earlier version compared it, which did not ask. */
#define AXIS_MUSIC_WEB_TAGS_UNSURE_SQL "EXISTS (SELECT 1 FROM music_tag_file x WHERE x.tag_album_id = a.id" \
	" AND x.verdict = 'changes' AND x.track_writes IS NOT FALSE AND x.track_by IS NULL)"
#define AXIS_MUSIC_WEB_TAGS_BEFORE_SQL "EXISTS (SELECT 1 FROM music_tag_file x WHERE x.tag_album_id = a.id" \
	" AND x.verdict = 'changes' AND x.track_writes IS NULL)"
/* (An undo by the values writes the song's own old values, whatever is kept from
 * Axis's.) */
#define AXIS_MUSIC_WEB_TAGS_KEEP_SQL(every) "(a.undoes IS NOT NULL OR a.keep @> (m.tags_keep || " every "::text[])" \
	" AND a.keep <@ (m.tags_keep || " every "::text[]))"

/* What a run would write of a plan of many albums, with the ticks, and its
 * page of example changes (axis-music-web-tags-batch.c).  The ticks are in
 * the address of @request alone.  What the card shows is read on a worker
 * thread. */
typedef struct _AxisMusicWebBatch AxisMusicWebBatch;

AxisMusicWebBatch *
axis_music_web_batch_new(
	HtmxRequest *request,
	gint64       plan
);

void
axis_music_web_batch_free(AxisMusicWebBatch *batch);

/* What each disk of @fix has room for, when a run keeps @share percent; %NULL
 * for no disk. */
HtmxNode *
axis_music_web_fix_disks(
	const AxisMusicFixBatch *fix,
	guint                    share
);

gboolean
axis_music_web_batch_load(
	AxisMusic          *self,
	AxisMusicWebBatch  *batch,
	GError            **error
);

/* The person's ticks as a part of an address, "&ticks=yes&tick_title=yes":
 * empty for Axis's own, and for %NULL. */
/* The names that the page of a confirmation lists: the albums, or with @album
 * the files of that one, and the files that stay as they are; the old tags of
 * the files that are written; and, of many albums, the count of the files that
 * Axis cannot write, by reason.  After
 * axis_music_web_batch_load(). */
gboolean
axis_music_web_batch_names(
	AxisMusic          *self,
	AxisMusicWebBatch  *batch,
	gint64              album,
	GError            **error
);

/* Why nothing of it can be written for want of room; %NULL when some album
 * fits. */
const gchar *
axis_music_web_batch_no_room(const AxisMusicWebBatch *batch);

gchar *
axis_music_web_batch_query(const AxisMusicWebBatch *batch);

/* An album's own plan: every field, and with @partial ("Write the files Axis
 * can") an album with a file that Axis cannot write too. */
void
axis_music_web_batch_whole(
	AxisMusicWebBatch *batch,
	gboolean           partial
);

/* What a person is asked to confirm: the groups ticked, and whether an album
 * may be written in part. */
void
axis_music_web_batch_ask(
	const AxisMusicWebBatch *batch,
	AxisMusicFixAsk         *ask
);

/* Adds to @card what a run would do with these ticks: the files, the bytes,
 * the time, each field with its numbers, what stays as it is, and the
 * disks. */
void
axis_music_web_batch_outcome(
	const AxisMusicWebBatch *batch,
	HtmxNode                *card
);

/* @blocked: (nullable): why no run can be confirmed now; without it, the card
 * leads to the page that confirms one. */
HtmxNode *
axis_music_web_batch_card(
	const AxisMusicWebBatch *batch,
	const gchar             *blocked
);

void
axis_music_web_tags_batch_register(
	AxisMusic *self,
	AxisWeb   *web
);

/* The pages that start, stop and judge a run (axis-music-web-tags-write.c).
 * AxisMusicWebWrite is what an album's plan, or the page of a plan of many,
 * shows of it; read on a worker thread. */
typedef struct _AxisMusicWebWrite AxisMusicWebWrite;

/* @plan: a plan of many albums, or 0; @album: else the album (music_album),
 * with @tag_album its last comparison (music_tag_album), or 0. */
gboolean
axis_music_web_write_load(
	AxisMusic          *self,
	gint64              plan,
	gint64              album,
	gint64              tag_album,
	AxisMusicWebWrite **write,
	GError            **error
);

void
axis_music_web_write_free(AxisMusicWebWrite *write);

/* Why no run can be confirmed now, in words; %NULL when one can. */
const gchar *
axis_music_web_write_blocked(const AxisMusicWebWrite *write);

/* What the last run did, or does, with the album or the plan, with Stop and
 * They look right; %NULL when none has had it. */
HtmxNode *
axis_music_web_write_run_card(
	HtmxRequest             *request,
	const AxisMusicWebWrite *write
);

/* The card of an album's plan that leads to the page that confirms its
 * write, or says why there is none. */
HtmxNode *
axis_music_web_write_card(
	HtmxRequest             *request,
	const AxisMusicWebWrite *write
);

/* What a press did; %NULL for a word of another page's. */
HtmxNode *
axis_music_web_write_notice(HtmxRequest *request);

/* What the run's card and the run's page both show: why a run waits (@said: of
 * the album that waits, nullable), its albums by state (%NULL for none), and
 * those that it did not write whole, with why. */
HtmxNode *
axis_music_web_write_waits(
	const gchar *waits,
	gint64       until,
	const gchar *said
);

HtmxNode *
axis_music_web_write_counts(AxisDbResult *albums);

gboolean
axis_music_web_write_says(
	AxisMusic     *self,
	gint64         run,
	AxisDbResult **says,
	GError       **error
);

HtmxNode *
axis_music_web_write_says_list(AxisDbResult *says);

#define AXIS_MUSIC_WEB_WRITE_STOPS "It was told to stop, and ends once the album in hand is written whole or put back. " \
	"When that album's disk does not come back, the run ends after three more tries."

/* A run's page, and the notices about runs (axis-music-web-tags-run.c).  The
 * card of the last runs is of Tag plans; %NULL when there was none. */
gboolean
axis_music_web_runs_load(
	AxisMusic     *self,
	AxisDbResult **runs,
	GError       **error
);

HtmxNode *
axis_music_web_runs_card(AxisDbResult *runs);

void
axis_music_web_tags_run_register(
	AxisMusic *self,
	AxisWeb   *web
);

/* The last undo of a run, and whether another can be asked for
 * (axis-music-web-tags-undo.c). */
typedef struct
{
	AxisDbResult *undo;	/* no row: there was none */
	AxisDbResult *left;	/* the albums with a file that did not go back */
	gboolean      goes_on;
	gboolean      runs;	/* and has its job now */
	gboolean      offer;	/* the run has an album that is still written, and nothing goes on */
} AxisMusicWebUndo;

gboolean
axis_music_web_undo_load(
	AxisMusic        *self,
	gint64            run,
	AxisMusicWebUndo *undo,
	GError          **error
);

void
axis_music_web_undo_clear(AxisMusicWebUndo *undo);

/* %NULL when there was none. */
HtmxNode *
axis_music_web_undo_card(
	HtmxRequest            *request,
	const AxisMusicWebUndo *undo
);

/* "about 3 hours", without what a run waits. */
gchar *
axis_music_web_tags_time(gint64 seconds);

/* What an undo by the values is, and in what it differs from the one that puts
 * the originals back: on each page that offers or shows one. */
#define AXIS_MUSIC_WEB_VALUES_WHAT "An undo by the values writes the old values of the fields that the run wrote into the files as " \
	"they are now. The run recorded these values."
#define AXIS_MUSIC_WEB_VALUES_DIFFERS "It does not bring the old files back, as an undo byte for byte does. Everything else in a file " \
	"stays as it is now: its pictures, its old ID3v1 and APEv2 tags, and values that the run did not write. The order of the " \
	"values in the tag and the empty room after them can differ from the old file's."

/* Asks for the comparison of an undo by the values of @run, or of its one album
 * @tag_album (music_tag_album): the form's button, @label. */
void
axis_music_web_values_post(
	AxisWebActionRow  *row,
	AxisWebActionKind  kind,
	gint64             run,
	gint64             tag_album,
	const gchar       *label
);

void
axis_music_web_tags_undo_register(
	AxisMusic *self,
	AxisWeb   *web
);

/* The page on which a person has a run go on (axis-music-web-tags-go-on.c). */
void
axis_music_web_tags_go_on_register(
	AxisMusic *self,
	AxisWeb   *web
);

/* The originals that Fix tags keeps without an end, and the end of a hold
 * (axis-music-web-tags-kept.c).  The card is of Tag plans; %NULL when none is
 * kept. */
#define AXIS_MUSIC_WEB_KEPT_PAGE "/music/tags/kept"

HtmxNode *
axis_music_web_kept_card(const AxisMusicFixKept *kept);

void
axis_music_web_tags_kept_register(
	AxisMusic *self,
	AxisWeb   *web
);

void
axis_music_web_tags_write_register(
	AxisMusic *self,
	AxisWeb   *web
);

/* What read-only storage means for a comparison, with a link to the
 * setting. */
HtmxNode *
axis_music_web_tags_read_only(void);

/* A value out of a file, or one that Axis would write, as a cell of a table:
 * "-" for none, a long one cut; and the badge of what a write does to it. */
HtmxNode *
axis_music_web_tags_value(
	const gchar *value,
	gboolean     unreadable
);

HtmxNode *
axis_music_web_tags_action(const gchar *action);

/* Adds to @card what the files' ID3v2.4 tags and their old tags mean, each
 * where there are any: the files with an ID3v1 tag, with an APEv2 tag, with
 * one that holds fields of Axis's, and with an ID3v2.4 tag. */
void
axis_music_web_tags_old(
	HtmxNode *card,
	gint64    id3v1,
	gint64    apev2,
	gint64    apev2_fields,
	gint64    v24
);

/* Pieces that these files draw with: @text as a <span>; and a count with a
 * comma between thousands ("1 album", "2,400 albums"). */
HtmxNode *
axis_music_web_tags_words(const gchar *text);

gchar *
axis_music_web_tags_counted(
	gint64       n,
	const gchar *one,
	const gchar *many
);

/* "Every album, 500 of 2,400 albums done". */
gchar *
axis_music_web_tags_running(const AxisMusicFixRunning *running);

/* A form's hidden scope and id, for a post to /music/tags/compare. */
void
axis_music_web_tags_scope(
	HtmxNode    *form,
	const gchar *scope,
	gint64       id
);

/* A nav of links "@path?show=<word>@more" with @now marked. */
typedef struct
{
	const gchar *word;
	const gchar *label;
} AxisMusicWebShow;

HtmxNode *
axis_music_web_tags_shows(
	const gchar            *path,
	const gchar            *label,
	const AxisMusicWebShow *shows,
	guint                   n_shows,
	const gchar            *now,
	const gchar            *more
);

/* Duplicates of music (axis-music-duplicates.c); called by
 * axis_music_web_register(). */
void
axis_music_duplicates_register(
	AxisMusic *self,
	AxisWeb   *web
);

/* (Task 8.15.)  Replace this album's files with these (axis-music-import.c):
 * a song's file now, and the download's file that takes its place. */
typedef struct
{
	gchar   *label;
	gchar   *old_name;	/* its place in its library folder, as text */
	gchar   *old_format;
	guint64  old_size;
	gchar   *new_name;	/* its place in the download, as text */
	gchar   *new_format;
	guint64  new_size;
	gchar   *named;		/* the place it gets in the Music folder, as text */
} AxisMusicReplaceSong;

/* What replacing an album's files with those of a download that a person
 * grabbed does.  @why: (nullable) it cannot be done, and this says why; then
 * there is no @digest and nothing is listed. */
typedef struct
{
	gint64                   import_id;
	gint64                   download_id;
	gint64                   album_id;
	gint64                   grab_id;
	gchar                   *label;
	gchar                   *title;
	gchar                   *release_name;
	gchar                   *why;
	gchar                   *folder;
	gchar                   *root_name;
	gboolean                 tags;
	gint64                   kept_s;
	guint64                  old_size;
	guint64                  new_size;
	GPtrArray               *songs;	/* AxisMusicReplaceSong */
	GPtrArray               *disks;	/* gint64: the volumes of the files that go */
	guint                    originals;	/* of Fix tags, whose end this sets */
	gchar                   *digest;
	AxisImportTarget        *target;	/* the decision, for its record */
	AxisImportAlbumVerdict  *verdict;
} AxisMusicReplace;

void
axis_music_replace_free(AxisMusicReplace *plan);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisMusicReplace, axis_music_replace_free)

/* What it does, for the ended import @import_id, the files looked at on their
 * disk; *@plan %NULL when its page says nothing of it (not a grab by hand, the
 * album lacks a song, or the import did not end so).  Writes nothing. */
gboolean
axis_music_replace_read(
	AxisMusic          *self,
	gint64              import_id,
	AxisMusicReplace  **plan,
	GError            **error
);

/* A person's yes to the page of @digest: recorded, and the import taken up
 * again, which replaces the files.  Refused when the page would say anything
 * else now (%AXIS_MUSIC_ERROR_EXPIRED). */
gboolean
axis_music_replace_confirm(
	AxisMusic    *self,
	gint64        import_id,
	const gchar  *digest,
	const gchar  *user,
	GError      **error
);

void
axis_music_web_replace_register(
	AxisMusic *self,
	AxisWeb   *web
);

/* What the pages that move an album's files into the recycle folder say
 * (axis-music-duplicates.c, for Duplicates and for Remove and recycle its
 * files): "a, b and 3 more" (at most @most of @names); how long the
 * recycle folder keeps a file now, in seconds (the import's setting
 * import.recycle_retention as it is set, else its default of 2 days); and
 * such a time in words ("2 days", "12 hours"). */
gchar *
axis_music_names_said(
	GPtrArray *names,
	guint      most
);

gint64
axis_music_recycle_retention(AxisMusic *self);

gchar *
axis_music_kept_for(gint64 seconds);

/* One file that goes into the recycle folder, and what became of it: of
 * Remove and recycle its files and of Delete this copy, which share the steps
 * below (axis-music-remove.c). */
typedef struct
{
	AxisImportExisting  file;	/* its texts are the rows' own */
	gboolean            stays;	/* it does not go: it only has to be there */
	gboolean            moved;	/* in the recycle folder */
	gboolean            unrecorded_at_move;	/* and its record could not be made then */
	gint64              recording;	/* the caller's: the song it is, or 0 */
	gint64              mtime_sec;	/* its modification time, as the library records it */
	gint64              mtime_nsec;
	gint64              recycle_row;
	gchar              *recycle_path;
} AxisMusicGoing;

GArray *
axis_music_going_new(void);

/* The file of @files' @row, whose first columns are its id, root, volume,
 * the root's stored path, its own, its inode and its size, and whose
 * modification time is in the columns @mtime (seconds) and @mtime + 1
 * (nanoseconds).  @files must outlive @going. */
void
axis_music_going_add(
	GArray        *going,
	AxisDbResult  *files,
	guint          row,
	guint          mtime
);

/* What a confirmation's digest has of one file, of those that go and of
 * those of the copies that stay: its id, its place, its inode, its size and
 * its modification time, as the library records them.  A file that was
 * moved, replaced or changed, and then scanned, is not the one that the
 * page showed. */
void
axis_music_going_digest(
	GChecksum            *sum,
	const gchar          *what,
	const AxisMusicGoing *g
);

/* The same claim (below), asked for once, on a connection of the caller's: a
 * run of Fix tags holds it while it writes the album's files.  *@got: %FALSE
 * when another action has it. */
gboolean
axis_music_moving_try(
	AxisDbConn  *conn,
	gint64       album_id,
	gboolean    *got,
	GError     **error
);

void
axis_music_moving_leave(
	AxisDbConn *conn,
	gint64      album_id
);

/* One action at a time that moves an album's files into the recycle folder:
 * a connection (*@conn) that holds the claim on the album, from before the
 * action reads it until axis_music_moving_end().  Between the action's two
 * transactions the album's row is not locked, and the claim is what keeps a
 * second press out.  A second press waits for the first, and is refused
 * when that takes too long. */
gboolean
axis_music_moving_begin(
	AxisMusic   *self,
	gint64       album_id,
	AxisDbConn **conn,
	GError     **error
);

/* The claim let go, and @conn (its transaction rolled back) released. */
void
axis_music_moving_end(
	AxisMusic  *self,
	gint64      album_id,
	AxisDbConn *conn
);

/* What the album's history adds where it says that an action switched "Get
 * this album" off, in the transaction that does so: when the daemon stops
 * before the action ends, this is what a person finds. */
#define AXIS_MUSIC_SWITCHED_OFF_NOTE \
	" If no later entry says what became of the files, Axis was stopped before it finished: look at the album's songs, " \
	"and switch Get this album on again if you want it."

/* Each file looked at on the disk before the first one moves.  One that is
 * not where the index has it (it, or a folder on its way, deleted or
 * renamed): not found, and nothing is said to be gone.  Refused, nothing
 * changed, when one is not there, or one that goes cannot be moved now, or
 * one that stays cannot be confirmed (axis_import_look_library_file()),
 * whatever the reason.
 * @of: whose files ("Copperfen Nights"); @stays: what stays as it is ("the
 * album stays in Music"). */
gboolean
axis_music_going_all_there(
	AxisMusic     *self,
	const GArray  *going,
	const gchar   *of,
	const gchar   *stays,
	GError       **error
);

/* The files moved one at a time, in their order, their records on @conn's
 * transaction; *@moved is raised for each.  Stops at the first that could
 * not be moved, or whose record could not be made (@error says that the
 * cleanup job finishes it). */
gboolean
axis_music_going_move(
	AxisMusic    *self,
	AxisDbConn   *conn,
	const gchar  *label,
	GArray       *going,
	const gchar  *user,
	guint        *moved,
	GError      **error
);

/* The action's transaction is over without its commit, after files moved:
 * the records it held of them went with it.  Each is made again, on a
 * connection of its own, as Duplicates makes them again.  Returns how many
 * could not be: the cleanup job's to finish. */
guint
axis_music_going_record_again(
	AxisMusic    *self,
	gint64        album_id,
	const gchar  *label,
	GArray       *going,
	const gchar  *user
);

/* "Get this album" of the album, on @conn's transaction, on or off;
 * *@changed: it was not so before, and the album's history says @text. */
gboolean
axis_music_get_switch(
	AxisDbConn   *conn,
	gint64        album_id,
	gint64        title_id,
	const gchar  *label,
	gboolean      on,
	const gchar  *text,
	const gchar  *user,
	gboolean     *changed,
	GError      **error
);

/* This action moved nothing after it turned the switch off: on again, on a
 * connection of its own (the action's may be lost).  Decided by what the
 * database says under the album's lock: when a file of @going (the action's
 * first plan) is in the recycle folder, or on its way there, by any other
 * action, the switch stays off.  When it stays off, @error, already set,
 * says so too, and is Music's own when it could not be switched on, so that
 * the reply shows it. */
void
axis_music_get_switch_back(
	AxisMusic    *self,
	gint64        album_id,
	gint64        title_id,
	const gchar  *label,
	const GArray *going,
	const gchar  *text,
	const gchar  *user,
	GError      **error
);

/* Remove and recycle its files (axis-music-remove.c, task 3.12); called by
 * axis_music_web_register(). */
void
axis_music_remove_register(
	AxisMusic *self,
	AxisWeb   *web
);

G_END_DECLS

#endif /* AXIS_MUSIC_PRIVATE_H */
