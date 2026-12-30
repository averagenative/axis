/*
 * axis-music-lookup.c - an artist's list of albums, asked of MusicBrainz
 * behind the page, on threads of its own
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * MusicBrainz takes one request at a time, turns some away as busy and can
 * take seconds to open a connection, so a look-up that a person waits for
 * can take longer than a page may be held: one request 44 seconds at most
 * (axis-meta-musicbrainz.c, get()), a list one for each 100 albums.  The
 * page waits a few seconds, then says that Axis is still asking, and asks
 * for the outcome by itself; the look-up here goes on meanwhile, and is the
 * same one for every page that asks the same.  (A search of artists or
 * albums is the metadata layer's: meta/axis-meta-music-ask.h.)
 */

#include "modules/music/axis-music-private.h"

#include "meta/axis-meta-music-ask.h"

#include <string.h>

/* Look-ups that run at once: more would only stand in one another's way for
 * MusicBrainz's one turn at a time, and spend their time waiting for it. */
#define LOOKUP_THREADS 2

static AxisMusicLookup *
lookup_ref(AxisMusicLookup *lookup)
{
	g_atomic_int_inc(&lookup->refs);
	return lookup;
}

void
axis_music_lookup_unref(AxisMusicLookup *lookup)
{
	if (lookup == NULL || !g_atomic_int_dec_and_test(&lookup->refs))
		return;
	g_free(lookup->key);
	g_free(lookup->problem);
	g_free(lookup);
}

static void
look_artist(
	AxisMusic       *self,
	AxisMusicLookup *lookup
){
	g_autoptr(AxisMetaMusicArtist) artist = NULL;
	g_autoptr(GArray) ids = NULL;
	g_autoptr(GError) local = NULL;
	AxisMetaMusicRead read;

	memset(&read, 0, sizeof(read));
	/* (Read since the page looked, by a look-up that ended in between.) */
	if (axis_meta_music_load_artist(self->meta, lookup->artist_id, NULL, &artist, &local) && artist != NULL &&
	    artist->groups_fetched_us != 0)
		return;
	if (local == NULL && axis_meta_music_fetch_artist_albums(self->meta, lookup->artist_id, TRUE, self->cancel, &ids,
	        &read, &local)) {
		axis_music_forget_failure(self, AXIS_MUSIC_FAILED_ARTIST, lookup->artist_id);
	} else {
		lookup->problem = axis_meta_music_problem_words(local, &read);
		/* A visit does not ask again before a while; the stop's is no
		 * failure of MusicBrainz's. */
		if (!g_error_matches(local, AXIS_META_ERROR, AXIS_META_ERROR_CANCELLED))
			axis_music_remember_failure(self, AXIS_MUSIC_FAILED_ARTIST, lookup->artist_id, lookup->problem);
	}
	axis_meta_music_read_clear(&read);
}

/* A look-up's thread. */
static void
lookup_run(
	gpointer data,
	gpointer user_data
){
	AxisMusicLookup *lookup = data;
	AxisMusic *self = user_data;

	look_artist(self, lookup);
	g_mutex_lock(&self->lock);
	lookup->done = TRUE;
	/* (The list is in the store, or its failure remembered.) */
	if (g_hash_table_lookup(self->lookups, lookup->key) == lookup)
		g_hash_table_remove(self->lookups, lookup->key);
	g_cond_broadcast(&self->looked);
	g_mutex_unlock(&self->lock);
	axis_music_lookup_unref(lookup);
}

void
axis_music_lookups_init(AxisMusic *self)
{
	g_cond_init(&self->looked);
	/* (Its key is the look-up's own.) */
	self->lookups = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, (GDestroyNotify)axis_music_lookup_unref);
	self->lookup_threads = g_thread_pool_new(lookup_run, self, LOOKUP_THREADS, FALSE, NULL);
}

void
axis_music_lookups_stop(AxisMusic *self)
{
	GThreadPool *threads;

	g_mutex_lock(&self->lock);
	threads = g_steal_pointer(&self->lookup_threads);
	g_mutex_unlock(&self->lock);
	/* (Those queued run too, and end at once: they are cancelled.) */
	if (threads != NULL)
		g_thread_pool_free(threads, FALSE, TRUE);
}

static gchar *
artist_key(gint64 artist_id)
{
	return g_strdup_printf("artist:%" G_GINT64_FORMAT, artist_id);
}

AxisMusicLookup *
axis_music_lookup_artist(
	AxisMusic *self,
	gint64     artist_id,
	gboolean  *done
){
	g_autofree gchar *key = artist_key(artist_id);
	const gint64 now = g_get_monotonic_time();
	AxisMusicLookup *lookup;
	gint64 until;

	g_mutex_lock(&self->lock);
	lookup = g_hash_table_lookup(self->lookups, key);
	if (lookup != NULL) {
		lookup_ref(lookup);
	} else {
		lookup = g_new0(AxisMusicLookup, 1);
		lookup->refs = 1;
		lookup->key = g_steal_pointer(&key);
		lookup->artist_id = artist_id;
		if (self->lookup_threads == NULL) {
			lookup->problem = g_strdup("Axis is stopping, so MusicBrainz was not asked. Try again in a minute.");
			lookup->done = TRUE;
		} else {
			g_hash_table_replace(self->lookups, lookup->key, lookup_ref(lookup));
			g_thread_pool_push(self->lookup_threads, lookup_ref(lookup), NULL);
		}
	}
	until = now + (gint64)(self->page_wait_ms != 0 ? self->page_wait_ms : AXIS_MUSIC_META_WAIT_MS) * 1000;
	while (!lookup->done && g_cond_wait_until(&self->looked, &self->lock, until))
		;
	*done = lookup->done;
	g_mutex_unlock(&self->lock);
	return lookup;
}

gboolean
axis_music_lookup_artist_running(
	AxisMusic *self,
	gint64     artist_id
){
	g_autofree gchar *key = artist_key(artist_id);
	gboolean running;

	g_mutex_lock(&self->lock);
	running = g_hash_table_contains(self->lookups, key);
	g_mutex_unlock(&self->lock);
	return running;
}
