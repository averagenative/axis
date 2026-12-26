/*
 * axis-music-private.h - what the Music module's files share
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef AXIS_MUSIC_PRIVATE_H
#define AXIS_MUSIC_PRIVATE_H

#include "modules/music/axis-music.h"

#include <htmx-glib.h>

#include "web/axis-web.h"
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
	/* The import of music (stage 1c): %NULL until axis_music_set_import(). */
	AxisImport   *import;
	/* Tests only (axis_music_set_tag_tools_for_test()): the tag writer's
	 * programs, its time limit and its stand-ins' files. */
	gboolean      tag_tools_set;
	gchar       **tag_ffmpeg;
	gchar       **tag_ffprobe;
	guint         tag_timeout_ms;
	gchar       **tag_sandbox_read;
	/* The file handler that the songs' players use (stage 2): %NULL until
	 * axis_music_set_preview(); owned reference. */
	AxisWebPreview *preview;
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

/* The follow-up's part (axis-music-import.c): an import for each completed
 * download, another look at those that wait, and a grab whose download is
 * gone before it was imported closed (task 3.15). */
gboolean
axis_music_request_imports(
	AxisMusic                *self,
	AxisAcquireFollowReport  *report,
	GError                  **error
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

G_END_DECLS

#endif /* AXIS_MUSIC_PRIVATE_H */
