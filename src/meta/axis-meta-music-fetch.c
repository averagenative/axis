/*
 * axis-meta-music-fetch.c - the music part of the metadata layer: asking
 * the provider of music on the calling thread, and storing what it says
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 1a.)  Unlike a title's questions, which run on
 * the provider's fetch threads, these run where they are called: a job's
 * thread (the refresh, adding an artist's albums) or a page's that says it
 * waits (the Add page's search, the reviewed list).  Every request still
 * takes the provider's one token at a time, a person's first
 * (AxisMetaFetch.first), and a person's waits for it at most
 * AXIS_META_MUSIC_PERSON_WAIT_MS, never for a long pause the provider asked
 * for; one that a person who is not an administrator causes is within their
 * share of the provider (meta/axis-meta-share.h), one share for music.
 */

#include "meta/axis-meta-private.h"

#include <string.h>

#include "core/axis-region.h"

void
axis_meta_music_read_clear(AxisMetaMusicRead *read)
{
	if (read == NULL)
		return;
	g_clear_pointer(&read->why, g_free);
	read->left_out = 0;
	read->whole = FALSE;
	read->requests = 0;
	read->status = 0;
	read->answered = 0;
	read->turned_away = 0;
	read->busy = FALSE;
	read->late = FALSE;
	read->unconnected = FALSE;
}

static guint
background_ms(AxisMeta *self)
{
	return self->tuning.background_ms != 0 ? self->tuning.background_ms : AXIS_META_BACKGROUND_MS;
}

/* How long one request of @fetch may wait for its turn: a person's a few
 * seconds, the background's its minute. */
static gint64
request_deadline(AxisMetaFetch *fetch)
{
	return g_get_monotonic_time() + (gint64)(fetch->first ? AXIS_META_MUSIC_PERSON_WAIT_MS :
		background_ms(fetch->meta)) * 1000;
}

/* The provider of music, with its fetch handle filled in; @read (nullable)
 * says until when a busy MusicBrainz is asked again. */
static AxisMetaProviderEntry *
music_provider(
	AxisMeta       *self,
	gboolean        person,
	GCancellable   *cancellable,
	const AxisMetaMusicRead *read,
	AxisMetaFetch  *fetch,
	GError        **error
){
	AxisMetaProviderEntry *entry = NULL;
	guint i;

	for (i = 0; i < self->providers->len && entry == NULL; i++) {
		AxisMetaProviderEntry *candidate = g_ptr_array_index(self->providers, i);

		if (candidate->info->music != NULL)
			entry = candidate;
	}
	if (entry == NULL) {
		g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_INVALID, "there is no provider of music details");
		return NULL;
	}
	if (axis_meta_provider_switched_off(self, entry)) {
		axis_meta_set_switched_off(entry, AXIS_META_ERROR_UNAVAILABLE, error);
		return NULL;
	}
	if (g_atomic_int_get(&self->stopped)) {
		g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_CANCELLED, "the daemon is stopping");
		return NULL;
	}
	memset(fetch, 0, sizeof(*fetch));
	fetch->meta = self;
	fetch->provider = entry;
	fetch->cancellable = cancellable != NULL ? cancellable : self->cancel;
	fetch->found_total = -1;
	fetch->first = person;
	fetch->busy_until_us = read != NULL ? read->busy_until_us : 0;
	fetch->end_us = read != NULL ? read->end_us : 0;
	fetch->deadline_us = request_deadline(fetch);
	return entry;
}

/* One request that @asker (the account of a person who is not an
 * administrator; 0: anyone else) causes is within their share of the
 * provider of music, or it is not sent: %AXIS_META_ERROR_SHARE says how
 * long until it may be. */
static gboolean
take_share(
	AxisMeta  *self,
	gint64     asker,
	GError   **error
){
	g_autofree gchar *words = NULL;
	gint64 wait;

	if (asker == 0)
		return TRUE;
	g_mutex_lock(&self->lock);
	wait = axis_meta_share_take(self->music_share, asker, AXIS_META_SHARE_OTHER, self->share_clock_us != 0 ?
		self->share_clock_us : g_get_monotonic_time(), self->share_clock_us != 0 ? self->share_clock_us :
		g_get_real_time());
	g_mutex_unlock(&self->lock);
	if (wait <= 0)
		return TRUE;
	words = axis_meta_share_words_of(wait, "music");
	g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_SHARE, words);
	return FALSE;
}

/* Each request is sent within its own time (request_deadline()). */
static void
next_request(AxisMetaFetch *fetch)
{
	fetch->deadline_us = request_deadline(fetch);
}

/* After the provider answered (@ok) or not: whether its answer could be
 * read is remembered (the notice of three in a row), and what it left out
 * goes into @read. */
static gboolean
finish(
	AxisMetaFetch      *fetch,
	gboolean            ok,
	GError             *local,
	AxisMetaMusicRead  *read,
	GError            **error
){
	if (ok)
		axis_meta_fetch_mark_readable(fetch->provider, TRUE, NULL);
	else if (g_error_matches(local, AXIS_META_ERROR, AXIS_META_ERROR_UNREADABLE))
		axis_meta_fetch_mark_readable(fetch->provider, FALSE, local);
	if (read != NULL) {
		read->left_out = fetch->partly;
		read->requests = fetch->requests;
		read->status = ok ? 0 : fetch->failed_status;
		read->answered = fetch->answered;
		read->turned_away = fetch->turned_away;
		read->busy = !ok && fetch->busy;
		read->late = !ok && fetch->late;
		read->unconnected = !ok && fetch->unconnected;
		g_free(read->why);
		read->why = g_strdup(fetch->partly_why);
	}
	g_clear_pointer(&fetch->partly_why, g_free);
	if (local != NULL)
		g_propagate_error(error, local);
	return ok;
}

static AxisDbConn *
acquire(
	AxisMeta  *self,
	GError   **error
){
	g_autoptr(GError) local = NULL;
	AxisDbConn *conn = axis_db_pool_acquire(self->pool, &local);

	if (conn == NULL)
		axis_meta_set_failed(error, local);
	return conn;
}

static gboolean
stored(
	AxisMeta    *self,
	AxisDbConn  *conn,
	gboolean     ok,
	GError      *local,
	GError     **error
){
	axis_db_pool_release(self->pool, conn);
	if (!ok) {
		axis_meta_set_failed(error, local);
		g_clear_error(&local);
	}
	return ok;
}

/* ── Artists ────────────────────────────────────────────────────── */

static gboolean
find_artists(
	AxisMeta           *self,
	const gchar        *text,
	gboolean            person,
	gint64              asker,
	GCancellable       *cancellable,
	GPtrArray         **artists,
	AxisMetaMusicRead  *read,
	GError            **error
){
	g_autoptr(GPtrArray) answer = NULL;
	g_autofree gchar *words = NULL;
	AxisMetaProviderEntry *entry;
	AxisMetaFetch fetch;
	GError *local = NULL;
	AxisDbConn *conn;
	gboolean ok;
	guint i;

	g_return_val_if_fail(self != NULL && artists != NULL, FALSE);

	*artists = NULL;
	if (read != NULL)
		axis_meta_music_read_clear(read);
	words = axis_meta_query_clean(text);
	if (words == NULL) {
		g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_INVALID, "there is nothing to search for");
		return FALSE;
	}
	entry = music_provider(self, person, cancellable, read, &fetch, error);
	if (entry == NULL || !take_share(self, asker, error))
		return FALSE;
	ok = entry->info->music->artists(entry->info, &fetch, words, &answer, &local);
	if (!finish(&fetch, ok, local, read, error))
		return FALSE;
	if (read != NULL)
		read->whole = read->left_out == 0;
	conn = acquire(self, error);
	if (conn == NULL)
		return FALSE;
	for (i = 0, ok = TRUE; ok && i < answer->len; i++) {
		AxisMetaMusicArtist *artist = g_ptr_array_index(answer, i);

		ok = axis_meta_music_store_artist(conn, artist, NULL, &artist->id, &local);
	}
	if (!stored(self, conn, ok, local, error))
		return FALSE;
	*artists = g_steal_pointer(&answer);
	return TRUE;
}

gboolean
axis_meta_music_find_artists(
	AxisMeta           *self,
	const gchar        *text,
	gboolean            person,
	GCancellable       *cancellable,
	GPtrArray         **artists,
	AxisMetaMusicRead  *read,
	GError            **error
){
	return find_artists(self, text, person, 0, cancellable, artists, read, error);
}

gboolean
axis_meta_music_find_artists_for(
	AxisMeta           *self,
	gint64              asker,
	const gchar        *text,
	GCancellable       *cancellable,
	GPtrArray         **artists,
	AxisMetaMusicRead  *read,
	GError            **error
){
	return find_artists(self, text, TRUE, asker, cancellable, artists, read, error);
}

gboolean
axis_meta_music_fetch_artist(
	AxisMeta      *self,
	const gchar   *mbid,
	gboolean       person,
	GCancellable  *cancellable,
	gint64        *artist_id,
	GError       **error
){
	g_autoptr(AxisMetaMusicArtist) artist = NULL;
	AxisMetaProviderEntry *entry;
	AxisMetaFetch fetch;
	GError *local = NULL;
	AxisDbConn *conn;
	gboolean ok;

	g_return_val_if_fail(self != NULL, FALSE);

	if (artist_id != NULL)
		*artist_id = 0;
	if (!axis_meta_mbid_valid(mbid)) {
		g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_INVALID, "that is not a MusicBrainz id");
		return FALSE;
	}
	entry = music_provider(self, person, cancellable, NULL, &fetch, error);
	if (entry == NULL)
		return FALSE;
	ok = entry->info->music->artist(entry->info, &fetch, mbid, &artist, &local);
	if (!finish(&fetch, ok, local, NULL, error))
		return FALSE;
	conn = acquire(self, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_meta_music_store_artist(conn, artist, mbid, &artist->id, &local);
	if (!stored(self, conn, ok, local, error))
		return FALSE;
	if (artist_id != NULL)
		*artist_id = artist->id;
	return TRUE;
}

/* Every page of a list, by @fetch_page from its start, into @all, at most
 * @most entries.  With a count (the largest any page gave, so that a list
 * that shrank while it was read is not taken as whole by a smaller one),
 * the list is *@whole when the entries the pages listed reach it, those
 * left out among them; a page that brings nothing before then ends it, not
 * whole.  Without a count, a page short of a full one (or empty) is the
 * last, and the list whole.  Neither is whole past @most entries or after
 * AXIS_META_MUSIC_MAX_PAGES pages; *@count is the count, -1 for none.
 * Whether entries were left out is the caller's to add (fetch->left_out). */
typedef gboolean (*PageFunc)(AxisMetaProviderEntry *entry, AxisMetaFetch *fetch, const gchar *mbid, guint offset,
                             GPtrArray **items, gint64 *count, guint *listed, GError **error);

static gboolean
read_pages(
	AxisMetaProviderEntry  *entry,
	AxisMetaFetch          *fetch,
	PageFunc                fetch_page,
	const gchar            *mbid,
	guint                   most,
	GPtrArray              *all,
	gint64                 *count_out,
	gboolean               *whole,
	GError                **error
){
	gint64 total = -1;
	guint offset = 0;
	guint page;

	*whole = FALSE;
	*count_out = -1;
	for (page = 0; page < AXIS_META_MUSIC_MAX_PAGES; page++) {
		g_autoptr(GPtrArray) items = NULL;
		gint64 count = -1;
		guint listed = 0;
		guint i;

		next_request(fetch);
		if (!fetch_page(entry, fetch, mbid, offset, &items, &count, &listed, error))
			return FALSE;
		total = MAX(total, count);
		*count_out = total;
		for (i = 0; items != NULL && i < items->len; i++)
			g_ptr_array_add(all, g_ptr_array_steal_index(items, i--));
		/* More than Axis keeps of one list: the rest is never read, and
		 * what was is not the whole list. */
		if (all->len > most) {
			g_ptr_array_set_size(all, most);
			break;
		}
		/* The offset advances by the entries the page gave (a page of
		 * releases holds fewer than asked for when they have many tracks). */
		offset = (guint)MIN((guint64)offset + listed, (guint64)G_MAXUINT);
		if (total >= 0) {
			if ((gint64)offset >= total) {
				*whole = TRUE;
				break;
			}
			if (listed == 0)
				break;
		} else if (listed < AXIS_META_MUSIC_PAGE) {
			*whole = TRUE;
			break;
		}
		/* As many as Axis keeps, and the list says there are more. */
		if (all->len == most)
			break;
	}
	return TRUE;
}

/* How many of @titles' albums are distinct. */
static guint
distinct_albums(const GPtrArray *titles)
{
	g_autoptr(GHashTable) seen = g_hash_table_new(g_str_hash, g_str_equal);
	guint i;

	for (i = 0; i < titles->len; i++)
		g_hash_table_add(seen, ((const AxisMetaTitle *)g_ptr_array_index(titles, i))->provider_id);
	return g_hash_table_size(seen);
}

static gboolean
groups_page(
	AxisMetaProviderEntry  *entry,
	AxisMetaFetch          *fetch,
	const gchar            *mbid,
	guint                   offset,
	GPtrArray             **items,
	gint64                 *count,
	guint                  *listed,
	GError                **error
){
	return entry->info->music->artist_groups(entry->info, fetch, mbid, offset, items, count, listed, error);
}

static gboolean
releases_page(
	AxisMetaProviderEntry  *entry,
	AxisMetaFetch          *fetch,
	const gchar            *mbid,
	guint                   offset,
	GPtrArray             **items,
	gint64                 *count,
	guint                  *listed,
	GError                **error
){
	return entry->info->music->group_releases(entry->info, fetch, mbid, offset, items, count, listed, error);
}

static gboolean
fetch_artist_albums(
	AxisMeta           *self,
	gint64              artist_id,
	gboolean            person,
	GCancellable       *cancellable,
	guint               request_cap,
	GArray            **title_ids,
	AxisMetaMusicRead  *read,
	GError            **error
){
	g_autoptr(GPtrArray) all = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_title_free);
	g_autoptr(GArray) ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autoptr(AxisMetaMusicArtist) artist = NULL;
	AxisMetaProviderEntry *entry;
	AxisMetaFetch fetch;
	GError *local = NULL;
	AxisDbConn *conn;
	gint64 count = -1;
	gboolean whole = FALSE;
	gboolean ok;
	guint i;

	g_return_val_if_fail(self != NULL && title_ids != NULL, FALSE);

	*title_ids = NULL;
	if (read != NULL)
		axis_meta_music_read_clear(read);
	conn = acquire(self, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_meta_music_store_load_artist(conn, artist_id, NULL, &artist, &local);
	if (!stored(self, conn, ok, local, error))
		return FALSE;
	if (artist == NULL || artist->id != artist_id) {
		g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_NOT_FOUND, "there is no such artist");
		return FALSE;
	}
	entry = music_provider(self, person, cancellable, read, &fetch, error);
	if (entry == NULL)
		return FALSE;
	fetch.request_cap = request_cap;
	ok = read_pages(entry, &fetch, groups_page, artist->mbid, AXIS_META_MUSIC_MAX_GROUPS, all, &count, &whole, &local);
	if (!finish(&fetch, ok, local, read, error))
		return FALSE;
	/* Whole when none was left out and no album came twice in place of
	 * another (a list that changed while it was read). */
	whole = whole && fetch.left_out == 0 && (count < 0 || (gint64)distinct_albums(all) >= count);
	if (read != NULL)
		read->whole = whole;
	conn = acquire(self, error);
	if (conn == NULL)
		return FALSE;
	for (i = 0, ok = TRUE; ok && i < all->len; i++) {
		AxisMetaTitle *title = g_ptr_array_index(all, i);
		gint64 id = 0;
		guint j;
		gboolean twice = FALSE;

		ok = axis_meta_store_title(conn, title, &id, &local);
		for (j = 0; ok && j < ids->len && !twice; j++)
			twice = g_array_index(ids, gint64, j) == id;
		if (ok && !twice)
			g_array_append_val(ids, id);
	}
	if (ok)
		ok = axis_meta_music_store_artist_groups(conn, artist_id, whole, &local);
	if (!stored(self, conn, ok, local, error))
		return FALSE;
	*title_ids = g_steal_pointer(&ids);
	return TRUE;
}

gboolean
axis_meta_music_fetch_artist_albums(
	AxisMeta           *self,
	gint64              artist_id,
	gboolean            person,
	GCancellable       *cancellable,
	GArray            **title_ids,
	AxisMetaMusicRead  *read,
	GError            **error
){
	return fetch_artist_albums(self, artist_id, person, cancellable, 0, title_ids, read, error);
}

gboolean
axis_meta_music_fetch_artist_albums_within(
	AxisMeta           *self,
	gint64              artist_id,
	GCancellable       *cancellable,
	guint               max_requests,
	GArray            **title_ids,
	AxisMetaMusicRead  *read,
	GError            **error
){
	g_return_val_if_fail(max_requests > 0, FALSE);
	return fetch_artist_albums(self, artist_id, FALSE, cancellable, max_requests, title_ids, read, error);
}

/* ── Releases ───────────────────────────────────────────────────── */

/*
 * The fetch of one album's releases under way (AxisMeta.release_flights).
 * Its list is read page by page and stored a group at a time, then what it
 * did not name is marked gone: two fetches of one album at once would store
 * their groups between each other's, and an older list ended last could
 * mark a newer release gone.  So an album has one fetch at a time, and a
 * second caller waits for the first and takes its outcome, asking nothing
 * itself.  Nothing of the title lock is held meanwhile.
 */
typedef struct
{
	gint64    title_id;	/* the key */
	gint      refs;		/* (meta lock) the fetch's and each waiter's */
	guint     waiters;	/* (meta lock) */
	gboolean  done;		/* (meta lock) */
	gboolean  ok;		/* (meta lock) written before done */
	GError   *error;
	guint     left_out;
	gchar    *why;
	gboolean  whole;
} ReleasesFlight;

/* (meta lock) */
static void
flight_unref(ReleasesFlight *flight)
{
	if (--flight->refs > 0)
		return;
	g_clear_error(&flight->error);
	g_free(flight->why);
	g_free(flight);
}

/* What @flight came to, into the caller's @read and @error (meta lock). */
static gboolean
flight_outcome(
	const ReleasesFlight  *flight,
	AxisMetaMusicRead     *read,
	GError               **error
){
	if (read != NULL) {
		axis_meta_music_read_clear(read);
		read->left_out = flight->left_out;
		read->why = g_strdup(flight->why);
		read->whole = flight->whole;
	}
	if (!flight->ok && flight->error != NULL)
		g_propagate_error(error, g_error_copy(flight->error));
	return flight->ok;
}

guint
axis_meta_music_release_waiters(
	AxisMeta *self,
	gint64    title_id
){
	ReleasesFlight *flight;
	guint waiters;

	g_mutex_lock(&self->lock);
	flight = g_hash_table_lookup(self->release_flights, &title_id);
	waiters = flight != NULL ? flight->waiters : 0;
	g_mutex_unlock(&self->lock);
	return waiters;
}

static gboolean
fetch_releases_now(
	AxisMeta           *self,
	gint64              title_id,
	gboolean            person,
	GCancellable       *cancellable,
	AxisMetaMusicRead  *read,
	GError            **error
);

gboolean
axis_meta_music_fetch_releases(
	AxisMeta           *self,
	gint64              title_id,
	gboolean            person,
	GCancellable       *cancellable,
	AxisMetaMusicRead  *read,
	GError            **error
){
	AxisMetaMusicRead mine;
	ReleasesFlight *flight;
	GError *local = NULL;
	gboolean ok;

	g_return_val_if_fail(self != NULL, FALSE);

	if (read != NULL)
		axis_meta_music_read_clear(read);
	g_mutex_lock(&self->lock);
	flight = g_hash_table_lookup(self->release_flights, &title_id);
	if (flight != NULL) {
		/* Its fetch is under way: waited for, and its outcome taken.  The
		 * waiter looks at its own cancellable and at the stop now and
		 * then. */
		flight->refs++;
		flight->waiters++;
		while (!flight->done && !g_atomic_int_get(&self->stopped) &&
		       (cancellable == NULL || !g_cancellable_is_cancelled(cancellable)))
			g_cond_wait_until(&self->flight_done, &self->lock, g_get_monotonic_time() + 100 * 1000);
		flight->waiters--;
		if (flight->done) {
			ok = flight_outcome(flight, read, error);
		} else {
			ok = FALSE;
			g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_CANCELLED, g_atomic_int_get(&self->stopped) ?
				"the daemon is stopping" : "the fetch was cancelled");
		}
		flight_unref(flight);
		g_mutex_unlock(&self->lock);
		return ok;
	}
	flight = g_new0(ReleasesFlight, 1);
	flight->title_id = title_id;
	flight->refs = 1;
	g_hash_table_insert(self->release_flights, &flight->title_id, flight);
	g_mutex_unlock(&self->lock);

	memset(&mine, 0, sizeof(mine));
	mine.busy_until_us = read != NULL ? read->busy_until_us : 0;
	mine.end_us = read != NULL ? read->end_us : 0;
	ok = fetch_releases_now(self, title_id, person, cancellable, &mine, &local);

	g_mutex_lock(&self->lock);
	flight->ok = ok;
	flight->error = local != NULL ? g_error_copy(local) : NULL;
	flight->left_out = mine.left_out;
	flight->why = g_strdup(mine.why);
	flight->whole = mine.whole;
	flight->done = TRUE;
	g_hash_table_remove(self->release_flights, &flight->title_id);
	g_cond_broadcast(&self->flight_done);
	flight_unref(flight);
	g_mutex_unlock(&self->lock);

	if (read != NULL)
		*read = mine;
	else
		axis_meta_music_read_clear(&mine);
	if (local != NULL)
		g_propagate_error(error, local);
	return ok;
}

static gboolean
fetch_releases_now(
	AxisMeta           *self,
	gint64              title_id,
	gboolean            person,
	GCancellable       *cancellable,
	AxisMetaMusicRead  *read,
	GError            **error
){
	g_autoptr(GPtrArray) all = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_music_release_free);
	g_autoptr(AxisMetaTitle) title = NULL;
	g_autofree gchar *region = NULL;
	AxisMetaProviderEntry *entry;
	AxisMetaFetch fetch;
	GError *local = NULL;
	AxisDbConn *conn;
	gint64 count = -1;
	gboolean whole = FALSE;
	gboolean ok;
	guint past = 0;
	guint i;

	g_return_val_if_fail(self != NULL, FALSE);

	if (read != NULL)
		axis_meta_music_read_clear(read);
	conn = acquire(self, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_meta_store_load_title(conn, title_id, FALSE, &title, &local);
	if (!stored(self, conn, ok, local, error))
		return FALSE;
	if (title == NULL || title->kind != AXIS_META_KIND_ALBUM || !axis_meta_mbid_valid(title->provider_id)) {
		g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_NOT_FOUND, "there is no such album");
		return FALSE;
	}
	entry = music_provider(self, person, cancellable, read, &fetch, error);
	if (entry == NULL)
		return FALSE;
	ok = read_pages(entry, &fetch, releases_page, title->provider_id, AXIS_META_MUSIC_MAX_RELEASES, all, &count, &whole,
		&local);
	if (!finish(&fetch, ok, local, read, error))
		return FALSE;
	/* Each release once: a page that repeats one (the list changed while
	 * it was read) does not store it twice, and the list is then whole
	 * only if the distinct ones still reach the count. */
	{
		g_autoptr(GHashTable) seen = g_hash_table_new(g_str_hash, g_str_equal);

		for (i = 0; i < all->len; i++) {
			const AxisMetaMusicRelease *release = g_ptr_array_index(all, i);

			if (!g_hash_table_add(seen, release->mbid))
				g_ptr_array_remove_index(all, i--);
		}
	}
	whole = whole && fetch.left_out == 0 && (count < 0 || (gint64)all->len >= count);
	region = axis_region_country(self->settings);
	conn = acquire(self, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_meta_music_store_releases(conn, title->id, all, TRUE, whole, region, &whole, &past, &local);
	if (!stored(self, conn, ok, local, error))
		return FALSE;
	if (read != NULL) {
		read->whole = whole;
		/* Past the most tracks Axis keeps of one album. */
		if (past > 0) {
			read->left_out += past;
			if (read->why == NULL)
				read->why = g_strdup_printf("%u release%s past the most tracks Axis keeps of one album (%u)", past,
					past == 1 ? "" : "s", (guint)AXIS_META_MUSIC_MAX_ALBUM_TRACKS);
		}
	}
	return TRUE;
}

gboolean
axis_meta_music_fetch_release(
	AxisMeta           *self,
	const gchar        *mbid,
	gboolean            person,
	GCancellable       *cancellable,
	gint64             *title_id,
	AxisMetaMusicRead  *read,
	GError            **error
){
	g_autoptr(AxisMetaMusicRelease) release = NULL;
	g_autoptr(AxisMetaTitle) group = NULL;
	g_autoptr(GPtrArray) one = g_ptr_array_new();
	g_autofree gchar *region = NULL;
	AxisMetaProviderEntry *entry;
	AxisMetaFetch fetch;
	GError *local = NULL;
	AxisDbConn *conn;
	gint64 stored_id = 0;
	gboolean ok;

	g_return_val_if_fail(self != NULL, FALSE);

	if (title_id != NULL)
		*title_id = 0;
	if (read != NULL)
		axis_meta_music_read_clear(read);
	if (!axis_meta_mbid_valid(mbid)) {
		g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_INVALID, "that is not a MusicBrainz id");
		return FALSE;
	}
	entry = music_provider(self, person, cancellable, read, &fetch, error);
	if (entry == NULL)
		return FALSE;
	ok = entry->info->music->release(entry->info, &fetch, mbid, &release, &group, &local);
	if (ok && group == NULL) {
		ok = FALSE;
		g_set_error_literal(&local, AXIS_META_ERROR, AXIS_META_ERROR_UNREADABLE, "MusicBrainz's answer cannot be "
			"read: the release names no album");
	}
	if (!finish(&fetch, ok, local, read, error))
		return FALSE;
	region = axis_region_country(self->settings);
	conn = acquire(self, error);
	if (conn == NULL)
		return FALSE;
	g_ptr_array_add(one, release);
	ok = axis_meta_store_title(conn, group, &stored_id, &local) &&
		axis_meta_music_store_releases(conn, stored_id, one, FALSE, FALSE, region, NULL, NULL, &local);
	if (!stored(self, conn, ok, local, error))
		return FALSE;
	if (title_id != NULL)
		*title_id = stored_id;
	return TRUE;
}

/* ── Albums, for the recognition of a Music folder (stage 4) ────── */

/* The albums a search found, stored, their ids in the answer's order. */
static gboolean
store_found(
	AxisMeta                     *self,
	const AxisMetaProviderEntry  *entry,
	const GPtrArray              *titles,
	GArray                      **title_ids,
	GError                      **error
){
	g_autoptr(GArray) ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	AxisDbConn *conn = acquire(self, error);
	GError *local = NULL;
	gboolean ok = TRUE;
	guint i;

	if (conn == NULL)
		return FALSE;
	for (i = 0; ok && titles != NULL && i < titles->len; i++) {
		AxisMetaTitle *title = g_ptr_array_index(titles, i);
		g_autofree gchar *problem = NULL;
		gint64 id = 0;

		if (title == NULL || title->kind != AXIS_META_KIND_ALBUM ||
		    !axis_meta_title_check(title, entry->info->name, &problem))
			continue;
		ok = axis_meta_store_title(conn, title, &id, &local);
		if (ok && id > 0)
			g_array_append_val(ids, id);
	}
	if (!stored(self, conn, ok, local, error))
		return FALSE;
	*title_ids = g_steal_pointer(&ids);
	return TRUE;
}

gboolean
axis_meta_music_find_albums(
	AxisMeta           *self,
	const gchar        *artist,
	const gchar        *album,
	gboolean            person,
	GCancellable       *cancellable,
	GArray            **title_ids,
	AxisMetaMusicRead  *read,
	GError            **error
){
	g_autoptr(GPtrArray) titles = NULL;
	g_autofree gchar *by = NULL;
	g_autofree gchar *what = NULL;
	g_autofree gchar *text = NULL;
	AxisMetaProviderEntry *entry;
	AxisMetaFetch fetch;
	GError *local = NULL;
	gboolean ok;

	g_return_val_if_fail(self != NULL && title_ids != NULL, FALSE);

	*title_ids = NULL;
	if (read != NULL)
		axis_meta_music_read_clear(read);
	what = axis_meta_query_clean(album);
	by = axis_meta_query_clean(artist);
	if (what == NULL) {
		g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_INVALID, "there is nothing to search for");
		return FALSE;
	}
	/* "Artist - Album", which the provider's search splits at its first
	 * " - ": an artist's own " - " would split it wrong, so it is a space. */
	if (by != NULL) {
		gchar *dash;

		while ((dash = strstr(by, " - ")) != NULL)
			dash[1] = ' ';
		text = g_strdup_printf("%s - %s", by, what);
	} else {
		text = g_strdup(what);
	}
	entry = music_provider(self, person, cancellable, read, &fetch, error);
	if (entry == NULL)
		return FALSE;
	ok = entry->info->search(entry->info, &fetch, AXIS_META_KIND_ALBUM, text, 0, 1, &titles, &local);
	if (!finish(&fetch, ok, local, read, error))
		return FALSE;
	return store_found(self, entry, titles, title_ids, error);
}

gboolean
axis_meta_music_find_albums_of_words(
	AxisMeta            *self,
	const gchar *const  *artists,
	const gchar *const  *albums,
	GCancellable        *cancellable,
	GArray             **title_ids,
	AxisMetaMusicRead   *read,
	GError             **error
){
	g_autoptr(GPtrArray) titles = NULL;
	AxisMetaProviderEntry *entry;
	AxisMetaFetch fetch;
	GError *local = NULL;
	gboolean ok;

	g_return_val_if_fail(self != NULL && title_ids != NULL, FALSE);

	*title_ids = NULL;
	if (read != NULL)
		axis_meta_music_read_clear(read);
	entry = music_provider(self, FALSE, cancellable, read, &fetch, error);
	if (entry == NULL)
		return FALSE;
	ok = entry->info->music->groups_of_words(entry->info, &fetch, albums, artists, &titles, &local);
	if (!finish(&fetch, ok, local, read, error))
		return FALSE;
	return store_found(self, entry, titles, title_ids, error);
}

gboolean
axis_meta_music_find_artist_albums_of_words(
	AxisMeta           *self,
	const gchar        *artist_mbid,
	const gchar        *words,
	GCancellable       *cancellable,
	GArray            **title_ids,
	AxisMetaMusicRead  *read,
	GError            **error
){
	g_autoptr(GPtrArray) titles = NULL;
	AxisMetaProviderEntry *entry;
	AxisMetaFetch fetch;
	GError *local = NULL;
	gboolean ok;

	g_return_val_if_fail(self != NULL && title_ids != NULL, FALSE);

	*title_ids = NULL;
	if (read != NULL)
		axis_meta_music_read_clear(read);
	entry = music_provider(self, FALSE, cancellable, read, &fetch, error);
	if (entry == NULL)
		return FALSE;
	ok = entry->info->music->artist_groups_of_words(entry->info, &fetch, artist_mbid, words, &titles, &local);
	if (!finish(&fetch, ok, local, read, error))
		return FALSE;
	return store_found(self, entry, titles, title_ids, error);
}

gboolean
axis_meta_music_fetch_album(
	AxisMeta           *self,
	const gchar        *mbid,
	gboolean            person,
	GCancellable       *cancellable,
	gint64             *title_id,
	AxisMetaMusicRead  *read,
	GError            **error
){
	g_autoptr(AxisMetaTitle) title = NULL;
	g_autofree gchar *problem = NULL;
	AxisMetaProviderEntry *entry;
	AxisMetaFetch fetch;
	GError *local = NULL;
	AxisDbConn *conn;
	gint64 stored_id = 0;
	gboolean ok;

	g_return_val_if_fail(self != NULL, FALSE);

	if (title_id != NULL)
		*title_id = 0;
	if (read != NULL)
		axis_meta_music_read_clear(read);
	if (!axis_meta_mbid_valid(mbid)) {
		g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_INVALID, "that is not a MusicBrainz id");
		return FALSE;
	}
	entry = music_provider(self, person, cancellable, read, &fetch, error);
	if (entry == NULL)
		return FALSE;
	ok = entry->info->title(entry->info, &fetch, AXIS_META_KIND_ALBUM, mbid, &title, &local);
	/* (One MusicBrainz merged into another is answered with that one, which
	 * names the id asked for.) */
	if (ok && (title == NULL || title->kind != AXIS_META_KIND_ALBUM ||
	    !axis_meta_title_check(title, entry->info->name, &problem) || (g_strcmp0(title->provider_id, mbid) != 0 &&
	    (title->album == NULL || g_strcmp0(title->album->merged_from, mbid) != 0)))) {
		ok = FALSE;
		g_set_error(&local, AXIS_META_ERROR, AXIS_META_ERROR_UNREADABLE, "MusicBrainz's answer cannot be used: %s",
			problem != NULL ? problem : "it is about another album");
	}
	if (!finish(&fetch, ok, local, read, error))
		return FALSE;
	title->detail = TRUE;
	conn = acquire(self, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_meta_store_title(conn, title, &stored_id, &local);
	if (!stored(self, conn, ok, local, error))
		return FALSE;
	if (title_id != NULL)
		*title_id = stored_id;
	return TRUE;
}

gboolean
axis_meta_music_find_recordings(
	AxisMeta           *self,
	const gchar        *title,
	const gchar        *artist,
	gboolean            person,
	GCancellable       *cancellable,
	GPtrArray         **recordings,
	AxisMetaMusicRead  *read,
	GError            **error
){
	g_autofree gchar *words = NULL;
	g_autofree gchar *by = NULL;
	AxisMetaProviderEntry *entry;
	AxisMetaFetch fetch;
	GError *local = NULL;
	gboolean ok;

	g_return_val_if_fail(self != NULL && recordings != NULL, FALSE);

	*recordings = NULL;
	if (read != NULL)
		axis_meta_music_read_clear(read);
	words = axis_meta_query_clean(title);
	by = axis_meta_query_clean(artist);
	if (words == NULL) {
		g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_INVALID, "there is nothing to search for");
		return FALSE;
	}
	entry = music_provider(self, person, cancellable, read, &fetch, error);
	if (entry == NULL)
		return FALSE;
	ok = entry->info->music->recordings(entry->info, &fetch, words, by, recordings, &local);
	if (!finish(&fetch, ok, local, read, error))
		return FALSE;
	if (read != NULL)
		read->whole = read->left_out == 0;
	return TRUE;
}

/* ── Reading the store ──────────────────────────────────────────── */

gboolean
axis_meta_music_load_artist(
	AxisMeta              *self,
	gint64                 artist_id,
	const gchar           *mbid,
	AxisMetaMusicArtist  **artist,
	GError               **error
){
	GError *local = NULL;
	AxisDbConn *conn;
	gboolean ok;

	g_return_val_if_fail(self != NULL && artist != NULL, FALSE);

	*artist = NULL;
	conn = acquire(self, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_meta_music_store_load_artist(conn, artist_id, mbid, artist, &local);
	return stored(self, conn, ok, local, error);
}

gboolean
axis_meta_music_load_artist_albums(
	AxisMeta    *self,
	gint64       artist_id,
	GPtrArray  **titles,
	GError     **error
){
	g_autoptr(GArray) ids = NULL;
	GError *local = NULL;
	AxisDbConn *conn;
	gboolean ok;

	g_return_val_if_fail(self != NULL && titles != NULL, FALSE);

	*titles = NULL;
	conn = acquire(self, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_meta_music_store_artist_albums(conn, artist_id, &ids, &local) &&
		axis_meta_store_load_titles(conn, ids, titles, &local);
	return stored(self, conn, ok, local, error);
}

gboolean
axis_meta_music_find_stored_artists(
	AxisMeta     *self,
	const gchar  *text,
	guint         most,
	GPtrArray   **artists,
	GError      **error
){
	g_autoptr(GArray) ids = NULL;
	g_autofree gchar *words = NULL;
	GError *local = NULL;
	AxisDbConn *conn;
	gboolean ok;

	g_return_val_if_fail(self != NULL && artists != NULL, FALSE);

	*artists = NULL;
	words = axis_meta_query_clean(text);
	if (words == NULL) {
		*artists = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_music_artist_free);
		return TRUE;
	}
	conn = acquire(self, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_meta_music_store_find_artists(conn, words, CLAMP(most, 1, 100), &ids, &local) &&
		axis_meta_music_store_load_artists(conn, ids, artists, &local);
	return stored(self, conn, ok, local, error);
}

gboolean
axis_meta_music_find_stored_albums(
	AxisMeta     *self,
	const gchar  *text,
	guint         most,
	GPtrArray   **titles,
	GError      **error
){
	g_autoptr(GArray) ids = NULL;
	g_autofree gchar *words = NULL;
	GError *local = NULL;
	AxisDbConn *conn;
	gboolean ok;

	g_return_val_if_fail(self != NULL && titles != NULL, FALSE);

	*titles = NULL;
	words = axis_meta_query_clean(text);
	if (words == NULL) {
		*titles = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_title_free);
		return TRUE;
	}
	conn = acquire(self, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_meta_music_store_find_albums(conn, words, CLAMP(most, 1, 100), &ids, &local) &&
		axis_meta_store_load_titles(conn, ids, titles, &local);
	return stored(self, conn, ok, local, error);
}

gboolean
axis_meta_music_load_releases(
	AxisMeta    *self,
	gint64       title_id,
	gboolean     tracks,
	GPtrArray  **releases,
	GError     **error
){
	GError *local = NULL;
	AxisDbConn *conn;
	gboolean ok;

	g_return_val_if_fail(self != NULL && releases != NULL, FALSE);

	*releases = NULL;
	conn = acquire(self, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_meta_music_store_load_releases(conn, title_id, tracks, releases, &local);
	return stored(self, conn, ok, local, error);
}
