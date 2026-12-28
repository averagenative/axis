/*
 * axis-music-lookup.c - what the Music module's pages ask MusicBrainz, on
 * threads of its own
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * MusicBrainz takes one request at a time, turns some away as busy and can
 * take seconds to open a connection, so a look-up that a person waits for
 * can take longer than a page may be held: one request 44 seconds at most
 * (axis-meta-musicbrainz.c, get()), a search two of them.  The page waits a
 * few seconds, then says that Axis is still asking, and asks for the outcome
 * by itself; the look-up here goes on meanwhile, and is the same one for
 * every page that asks the same.
 */

#include "modules/music/axis-music-private.h"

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
	g_free(lookup->query);
	g_clear_pointer(&lookup->artists, g_ptr_array_unref);
	g_free(lookup->artists_problem);
	axis_meta_search_answer_clear(&lookup->answer);
	g_free(lookup->problem);
	g_free(lookup);
}

/* What a look-up that failed with @message says on the page, and what to
 * do. */
static gchar *
problem_words(
	const gchar             *message,
	const AxisMetaMusicRead *read
){
	if (read->busy)
		return g_strdup("MusicBrainz is turning requests away as busy at the moment. Try again in a minute.");
	if (read->unconnected)
		return g_strdup("Axis could not open a connection to MusicBrainz. Check the server's internet connection, or "
			"try again in a minute.");
	return g_strdup_printf("MusicBrainz did not answer: %s. Try again in a minute.",
		message != NULL ? message : "it gave no reason");
}

/* The same of an error; a fault of Axis's own goes to the log. */
static gchar *
error_words(
	const GError            *error,
	const AxisMetaMusicRead *read
){
	if (error->domain == AXIS_META_ERROR)
		return problem_words(error->message, read);
	g_message("music: what MusicBrainz answered could not be read or kept: %s", error->message);
	return g_strdup("Axis could not read or keep MusicBrainz's answer. The log has the details.");
}

static void
look_words(
	AxisMusic       *self,
	AxisMusicLookup *lookup
){
	const AxisMetaProviderInfo *provider = axis_music_provider(self);
	g_autofree gchar *artist = NULL;
	g_autofree gchar *album = NULL;
	g_autoptr(GError) local = NULL;
	AxisMetaMusicRead read;

	memset(&read, 0, sizeof(read));
	/* "Bo Sample - Copperfen Nights" is the artist and the album: the
	 * artists are found by the artist's words; anything else is one search
	 * of both. */
	axis_meta_music_split_query(lookup->query, &artist, &album);
	if (!axis_meta_music_find_artists(self->meta, artist != NULL ? artist : lookup->query, TRUE, self->cancel,
	        &lookup->artists, &read, &local)) {
		lookup->artists_problem = error_words(local, &read);
		g_clear_error(&local);
	}
	axis_meta_music_read_clear(&read);
	if (provider == NULL) {
		lookup->problem = g_strdup("No provider of music details is set up, so nothing can be found.");
		return;
	}
	if (!axis_meta_music_search_albums(self->meta, provider->name, lookup->query, self->cancel, &lookup->answer, &read,
	        &local)) {
		axis_meta_search_answer_clear(&lookup->answer);
		lookup->problem = error_words(local, &read);
	} else if (lookup->answer.saved) {
		lookup->problem = problem_words(lookup->answer.problem, &read);
	}
	axis_meta_music_read_clear(&read);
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
		lookup->problem = error_words(local, &read);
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

	if (lookup->query != NULL)
		look_words(self, lookup);
	else
		look_artist(self, lookup);
	g_mutex_lock(&self->lock);
	lookup->done = TRUE;
	lookup->done_us = g_get_monotonic_time();
	/* (An artist's list is in the store, or its failure remembered.) */
	if (lookup->query == NULL && g_hash_table_lookup(self->lookups, lookup->key) == lookup)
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

static gboolean
kept_too_long(
	gpointer key,
	gpointer value,
	gpointer user_data
){
	const AxisMusicLookup *lookup = value;

	return lookup->done && *(const gint64 *)user_data - lookup->done_us >
		(gint64)AXIS_MUSIC_LOOKUP_KEEP_S * G_USEC_PER_SEC;
}

/* Joins the look-up of @wanted's key, or starts @wanted (taken). */
static AxisMusicLookup *
join_or_start(
	AxisMusic       *self,
	AxisMusicLookup *wanted,
	gboolean         again,
	gboolean        *done
){
	gint64 now = g_get_monotonic_time();
	AxisMusicLookup *lookup;

	g_mutex_lock(&self->lock);
	g_hash_table_foreach_remove(self->lookups, kept_too_long, &now);
	lookup = g_hash_table_lookup(self->lookups, wanted->key);
	if (lookup != NULL && !(lookup->done && lookup->shown && !again)) {
		lookup_ref(lookup);
		axis_music_lookup_unref(wanted);
	} else {
		lookup = wanted;
		if (self->lookup_threads == NULL) {
			lookup->problem = g_strdup("Axis is stopping, so MusicBrainz was not asked. Try again in a minute.");
			lookup->artists_problem = g_strdup(lookup->problem);
			lookup->done = TRUE;
		} else {
			g_hash_table_replace(self->lookups, lookup->key, lookup_ref(lookup));
			g_thread_pool_push(self->lookup_threads, lookup_ref(lookup), NULL);
		}
	}
	if (!again) {
		const gint64 until = now + (gint64)(self->page_wait_ms != 0 ? self->page_wait_ms : AXIS_MUSIC_META_WAIT_MS) *
			1000;

		while (!lookup->done && g_cond_wait_until(&self->looked, &self->lock, until))
			;
	}
	*done = lookup->done;
	if (lookup->done)
		lookup->shown = TRUE;
	g_mutex_unlock(&self->lock);
	return lookup;
}

AxisMusicLookup *
axis_music_lookup_words(
	AxisMusic   *self,
	const gchar *query,
	gboolean     again,
	gboolean    *done
){
	AxisMusicLookup *wanted = g_new0(AxisMusicLookup, 1);
	g_autofree gchar *key = axis_meta_query_key(query);

	wanted->refs = 1;
	wanted->key = g_strdup_printf("words:%s", key != NULL ? key : query);
	wanted->query = g_strdup(query);
	return join_or_start(self, wanted, again, done);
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
	AxisMusicLookup *wanted = g_new0(AxisMusicLookup, 1);

	wanted->refs = 1;
	wanted->key = artist_key(artist_id);
	wanted->artist_id = artist_id;
	return join_or_start(self, wanted, FALSE, done);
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
