/*
 * axis-music-private.h - what the Music module's files share
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef AXIS_MUSIC_PRIVATE_H
#define AXIS_MUSIC_PRIVATE_H

#include "modules/music/axis-music.h"

#include <htmx-glib.h>

#include "web/axis-web.h"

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
	/* The probe recognition reads files with (stage 4): %NULL until
	 * axis_music_set_probe(). */
	AxisProbe    *probe;
	/* For tests: a recognition run's time (0: AXIS_MUSIC_IDENTIFY_RUN_S). */
	guint         identify_run_ms;
	/* Music on disk's notice of folders that wait (atomic): 1 while it is
	 * the counted one, which it stays until at most
	 * AXIS_MUSIC_DISK_SINGLES_BACK wait, so that a count near the line
	 * does not raise a new notice at each change. */
	gint          disk_counted;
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

G_END_DECLS

#endif /* AXIS_MUSIC_PRIVATE_H */
