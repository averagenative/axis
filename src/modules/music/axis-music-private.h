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

/* The module's settings. */
const AxisSettingInfo *
axis_music_setting_table(void);

/* The pages (axis-music-web.c). */
void
axis_music_web_register(
	AxisMusic *self,
	AxisWeb   *web
);

G_END_DECLS

#endif /* AXIS_MUSIC_PRIVATE_H */
