/*
 * axis-meta-music-ask.c - what a page asks MusicBrainz, asked behind the
 * page (axis-meta-music-ask.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "meta/axis-meta-music-ask.h"
#include "meta/axis-meta-musicbrainz.h"
#include "meta/axis-meta-private.h"

#include <string.h>

/* Rounds that run at once: both halves of two people's searches.  More would
 * only stand in one another's way for MusicBrainz's one turn at a time. */
#define ASK_THREADS 4

static AxisMetaMusicAsk *
ask_ref(AxisMetaMusicAsk *ask)
{
	g_atomic_int_inc(&ask->refs);
	return ask;
}

void
axis_meta_music_ask_unref(AxisMetaMusicAsk *ask)
{
	if (ask == NULL || !g_atomic_int_dec_and_test(&ask->refs))
		return;
	g_free(ask->key);
	g_free(ask->words);
	g_free(ask->problem);
	g_clear_pointer(&ask->artists, g_ptr_array_unref);
	axis_meta_search_answer_clear(&ask->answer);
	g_free(ask);
}

gboolean
axis_meta_music_ask_ended(AxisMetaMusicAskState state)
{
	return state != AXIS_META_MUSIC_ASK_ASKING && state != AXIS_META_MUSIC_ASK_BUSY;
}

/* ── Words ──────────────────────────────────────────────────────── */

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

gchar *
axis_meta_music_problem_words(
	const GError            *error,
	const AxisMetaMusicRead *read
){
	if (error->domain == AXIS_META_ERROR)
		return problem_words(error->message, read);
	g_message("music: what MusicBrainz answered could not be read or kept: %s", error->message);
	return g_strdup("Axis could not read or keep MusicBrainz's answer. The log has the details.");
}

/* ── One round ──────────────────────────────────────────────────── */

/* Whether a look-up that sent nothing only found no turn, for Axis's own
 * other requests (the other half's repeats): nothing holds MusicBrainz back
 * for longer than a busy answer's second. */
static gboolean
no_turn(
	AxisMeta                *self,
	const AxisMetaMusicRead *read
){
	const AxisMetaProviderInfo *info = axis_meta_provider_for_kind(self, AXIS_META_KIND_ALBUM, NULL);
	const AxisMetaProviderEntry *entry = info != NULL ? axis_meta_entry_find(self, info->name) : NULL;
	const gint64 soon = g_get_real_time() + (gint64)AXIS_META_MUSICBRAINZ_BUSY_WAIT_S * G_USEC_PER_SEC;
	AxisMetaLimitStatus status;
	gboolean held;

	if (read->requests > 0 || read->unconnected || entry == NULL || g_cancellable_is_cancelled(self->cancel))
		return FALSE;
	memset(&status, 0, sizeof(status));
	axis_meta_limiter_get_status(entry->limiter, &status);
	held = MAX(status.paused_until_us, status.backoff_until_us) > soon;
	axis_meta_limit_status_clear(&status);
	return !held;
}

/* Asks once, on this thread.  %TRUE: @ask has what was found; else *@busy,
 * or *@problem. */
static gboolean
look(
	AxisMeta          *self,
	AxisMetaMusicAsk  *ask,
	gboolean          *busy,
	gchar            **problem
){
	g_autoptr(GError) local = NULL;
	AxisMetaMusicRead read;
	gboolean ok;

	memset(&read, 0, sizeof(read));
	read.last = ask->last;
	*busy = FALSE;
	if (ask->what == AXIS_META_MUSIC_ASK_ARTISTS) {
		ok = axis_meta_music_find_artists(self, ask->words, TRUE, self->cancel, &ask->artists, &read, &local);
		if (!ok) {
			*busy = read.busy || (g_error_matches(local, AXIS_META_ERROR, AXIS_META_ERROR_RATE_LIMITED) &&
				no_turn(self, &read));
			*problem = axis_meta_music_problem_words(local, &read);
		}
	} else {
		const AxisMetaProviderInfo *provider = axis_meta_provider_for_kind(self, AXIS_META_KIND_ALBUM, NULL);

		if (provider == NULL) {
			*problem = g_strdup("No provider of music details is set up, so nothing can be found.");
			return FALSE;
		}
		ok = axis_meta_music_search_albums(self, provider->name, ask->words, self->cancel, &ask->answer, &read, &local);
		if (!ok) {
			*problem = axis_meta_music_problem_words(local, &read);
		} else if (ask->answer.saved) {
			*busy = read.busy || no_turn(self, &read);
			*problem = problem_words(ask->answer.problem, &read);
			ok = FALSE;
		}
		if (!ok)
			axis_meta_search_answer_clear(&ask->answer);
	}
	axis_meta_music_read_clear(&read);
	return ok;
}

static gint64
pause_us(
	AxisMeta *self,
	guint     rounds
){
	const guint first = self->tuning.music_ask_pause_ms != 0 ? self->tuning.music_ask_pause_ms :
		AXIS_META_MUSIC_ASK_PAUSE_MS;

	return (gint64)first * 1000 << MIN(rounds, 10);
}

static gint64
bound_us(AxisMeta *self)
{
	return (gint64)(self->tuning.music_ask_bound_ms != 0 ? self->tuning.music_ask_bound_ms :
		AXIS_META_MUSIC_ASK_BOUND_MS) * 1000;
}

/* (lock) */
static void
end(
	AxisMetaMusicAsk      *ask,
	AxisMetaMusicAskState  state
){
	ask->state = state;
	ask->ended_us = g_get_monotonic_time();
}

/* A round's thread. */
static void
ask_run(
	gpointer data,
	gpointer user_data
){
	AxisMetaMusicAsk *ask = data;
	AxisMeta *self = user_data;
	g_autofree gchar *problem = NULL;
	gboolean busy = FALSE;
	gboolean left = FALSE;
	gboolean ok;

	/* One that goes last can wait long for a thread: when nobody looked for
	 * it meanwhile, it sends nothing. */
	if (ask->last) {
		g_mutex_lock(&self->lock);
		left = g_get_monotonic_time() > ask->looked_us + bound_us(self);
		if (left) {
			ask->running = FALSE;
			end(ask, AXIS_META_MUSIC_ASK_STILL_BUSY);
			g_cond_broadcast(&self->asked);
		}
		g_mutex_unlock(&self->lock);
		if (left) {
			axis_meta_music_ask_unref(ask);
			return;
		}
	}
	ok = look(self, ask, &busy, &problem);
	g_mutex_lock(&self->lock);
	ask->running = FALSE;
	if (ok) {
		end(ask, AXIS_META_MUSIC_ASK_FOUND);
	} else if (!busy) {
		ask->problem = g_steal_pointer(&problem);
		end(ask, AXIS_META_MUSIC_ASK_FAILED);
	} else {
		ask->next_us = g_get_monotonic_time() + pause_us(self, ask->rounds);
		ask->rounds++;
		if (ask->next_us > ask->begun_us + bound_us(self))
			end(ask, AXIS_META_MUSIC_ASK_STILL_BUSY);
		else
			ask->state = AXIS_META_MUSIC_ASK_BUSY;
	}
	g_cond_broadcast(&self->asked);
	g_mutex_unlock(&self->lock);
	axis_meta_music_ask_unref(ask);
}

/* ── Asking ─────────────────────────────────────────────────────── */

/* Not wanted any more: found of late no longer, or left by its page. */
static gboolean
kept_too_long(
	gpointer key,
	gpointer value,
	gpointer user_data
){
	const AxisMetaMusicAsk *ask = value;
	const gint64 now = *(const gint64 *)user_data;

	if (ask->running)
		return FALSE;
	if (!axis_meta_music_ask_ended(ask->state))
		return now - ask->next_us > (gint64)AXIS_META_MUSIC_ASK_KEEP_UNSEEN_S * G_USEC_PER_SEC;
	return now - ask->ended_us > (gint64)(ask->shown ? AXIS_META_MUSIC_ASK_KEEP_S : AXIS_META_MUSIC_ASK_KEEP_UNSEEN_S) *
		G_USEC_PER_SEC;
}

/* (lock) */
static void
begin_round(
	AxisMeta         *self,
	AxisMetaMusicAsk *ask
){
	GThreadPool *threads = ask->last ? self->ask_last_threads : self->ask_threads;

	if (threads == NULL) {
		ask->problem = g_strdup("Axis is stopping, so MusicBrainz was not asked. Try again in a minute.");
		end(ask, AXIS_META_MUSIC_ASK_FAILED);
		return;
	}
	ask->running = TRUE;
	ask->begun++;
	g_thread_pool_push(threads, ask_ref(ask), NULL);
}

/* (lock) The next round, when its time has come.  One that comes after the
 * bound (a tab that was hidden) is not begun. */
static void
go_on(
	AxisMeta         *self,
	AxisMetaMusicAsk *ask
){
	const gint64 now = g_get_monotonic_time();

	if (axis_meta_music_ask_ended(ask->state) || ask->running || now < ask->next_us)
		return;
	if (now > ask->begun_us + bound_us(self))
		end(ask, AXIS_META_MUSIC_ASK_STILL_BUSY);
	else
		begin_round(self, ask);
}

/* (lock) Whether a page that asks as @how takes @ask as it is. */
static gboolean
serves(
	AxisMeta               *self,
	const AxisMetaMusicAsk *ask,
	AxisMetaMusicAskHow     how
){
	if (how == AXIS_META_MUSIC_ASK_POLL || ask->state == AXIS_META_MUSIC_ASK_FOUND)
		return TRUE;
	if (axis_meta_music_ask_ended(ask->state))
		return how == AXIS_META_MUSIC_ASK_PAGE && !ask->shown;
	/* (One whose page was closed long ago is begun anew.) */
	return ask->running || g_get_monotonic_time() <= ask->begun_us + bound_us(self);
}

/* axis_meta_music_ask(), or with @last axis_meta_music_ask_last(): *@began
 * then says whether this call began a round. */
static AxisMetaMusicAsk *
ask_for(
	AxisMeta              *self,
	AxisMetaMusicAskWhat   what,
	const gchar           *words,
	AxisMetaMusicAskHow    how,
	gboolean               last,
	guint                  wait_ms,
	AxisMetaMusicAskState *state,
	gboolean              *began
){
	g_autofree gchar *plain = NULL;
	g_autofree gchar *key = NULL;
	gint64 now = g_get_monotonic_time();
	const gint64 until = now + (gint64)wait_ms * 1000;
	AxisMetaMusicAsk *ask;
	guint begun = 0;

	*began = FALSE;
	plain = axis_meta_query_key(words);
	/* (One that goes last has a name of its own: a page that joined it would
	 * wait behind the background too.) */
	key = g_strdup_printf("%s%s:%s", last ? "last:" : "", what == AXIS_META_MUSIC_ASK_ARTISTS ? "artists" : "albums",
		plain != NULL ? plain : words);
	*state = AXIS_META_MUSIC_ASK_FAILED;
	g_mutex_lock(&self->lock);
	g_hash_table_foreach_remove(self->asks, kept_too_long, &now);
	ask = g_hash_table_lookup(self->asks, key);
	if (ask != NULL && serves(self, ask, how)) {
		ask_ref(ask);
		begun = ask->begun;
	} else if (how == AXIS_META_MUSIC_ASK_POLL) {
		g_mutex_unlock(&self->lock);
		return NULL;
	} else {
		ask = g_new0(AxisMetaMusicAsk, 1);
		ask->refs = 1;
		ask->key = g_steal_pointer(&key);
		ask->what = what;
		ask->last = last;
		ask->words = g_strdup(words);
		ask->answer.total = -1;
		ask->begun_us = now;
		g_hash_table_replace(self->asks, ask->key, ask_ref(ask));
		begin_round(self, ask);
	}
	ask->looked_us = g_get_monotonic_time();
	go_on(self, ask);
	while (!axis_meta_music_ask_ended(ask->state) && (now = g_get_monotonic_time()) < until) {
		(void)g_cond_wait_until(&self->asked, &self->lock, ask->running ? until : MIN(until, ask->next_us));
		go_on(self, ask);
	}
	*state = ask->state;
	*began = ask->begun > begun;
	if (axis_meta_music_ask_ended(ask->state))
		ask->shown = TRUE;
	g_mutex_unlock(&self->lock);
	return ask;
}

AxisMetaMusicAsk *
axis_meta_music_ask(
	AxisMeta              *self,
	AxisMetaMusicAskWhat   what,
	const gchar           *words,
	AxisMetaMusicAskHow    how,
	guint                  wait_ms,
	AxisMetaMusicAskState *state
){
	gboolean began;

	g_return_val_if_fail(self != NULL && words != NULL && state != NULL, NULL);

	return ask_for(self, what, words, how, FALSE, wait_ms, state, &began);
}

AxisMetaMusicAsk *
axis_meta_music_ask_last(
	AxisMeta              *self,
	const gchar           *words,
	guint                  wait_ms,
	AxisMetaMusicAskState *state,
	gboolean              *sent
){
	AxisMetaMusicAsk *ask;

	g_return_val_if_fail(self != NULL && words != NULL && state != NULL && sent != NULL, NULL);

	ask = ask_for(self, AXIS_META_MUSIC_ASK_ALBUMS, words, AXIS_META_MUSIC_ASK_PAGE, TRUE, wait_ms, state, sent);
	/* (A search saved of late is answered with nothing sent.) */
	if (*state == AXIS_META_MUSIC_ASK_FOUND && !ask->answer.asked)
		*sent = FALSE;
	return ask;
}

/* ── The layer's ────────────────────────────────────────────────── */

void
axis_meta_music_asks_init(AxisMeta *self)
{
	g_cond_init(&self->asked);
	/* (The key is the ask's own.) */
	self->asks = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, (GDestroyNotify)axis_meta_music_ask_unref);
	self->ask_threads = g_thread_pool_new(ask_run, self, ASK_THREADS, FALSE, NULL);
	/* (Of their own, so that one that waits behind the background holds no
	 * page's.) */
	self->ask_last_threads = g_thread_pool_new(ask_run, self, ASK_THREADS, FALSE, NULL);
}

void
axis_meta_music_asks_stop(AxisMeta *self)
{
	GThreadPool *threads;
	GThreadPool *last;

	g_mutex_lock(&self->lock);
	threads = g_steal_pointer(&self->ask_threads);
	last = g_steal_pointer(&self->ask_last_threads);
	g_mutex_unlock(&self->lock);
	/* (Those queued run too, and end at once: they are cancelled.) */
	if (threads != NULL)
		g_thread_pool_free(threads, FALSE, TRUE);
	if (last != NULL)
		g_thread_pool_free(last, FALSE, TRUE);
}

void
axis_meta_music_asks_clear(AxisMeta *self)
{
	g_hash_table_unref(self->asks);
	g_cond_clear(&self->asked);
}
