/*
 * axis-api-search.c - the API's reads of titles: list_request_kinds,
 * search_titles and get_title
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-title-search-api.)  For a client that offers a window to ask for
 * titles.  A search is the engine's own, as the header's search and the
 * request portal's ask it: a film or a series of the provider that add_movie
 * and add_series look titles up with (so that its TMDb number is the one they
 * take), a book of the first books provider that can answer, held to the
 * share of look-ups of the token's maker, and an album from what the store
 * holds and what MusicBrainz finds behind the call (meta/axis-meta-music-ask.h):
 * a call that the ask has not answered yet is told stale, and the next one
 * joins it.  A search that asks a provider counts in the budget of title
 * searches (api/axis-api-limits.h).
 *
 * What an answer says of a title, it says the same way everywhere:
 *
 *  - A film, a series or a book marked as adult, or whose mark is not known,
 *    is never in an answer, whoever stored it; get_title answers 404 for it,
 *    as for a number that no title has.  An album has no such mark.
 *  - Its state: what the Requests layer reads of it (on disk, in flight, a
 *    request of the portal), with what Axis manages and what is closed to
 *    requests beside it (title_state_word()).
 *  - Its poster: an address at its provider's own image host, made from the
 *    reference the stored record holds by the provider's own rule
 *    (AxisMetaProviderInfo.image_path), never a value from the call.  Nothing
 *    is fetched for it, and the client fetches it without the token.
 */

#include "api/axis-api-private.h"

#include <string.h>

#include "api/axis-portal-proto.h"
#include "meta/axis-meta-music-ask.h"
#include "meta/axis-meta-provider.h"
#include "modules/music/axis-music.h"
#include "requests/axis-requests.h"

/* The most titles an answer holds, and the longest overview (characters). */
#define TITLES_A_PAGE 20
#define OVERVIEW_MAX  300

/* How long a search of albums waits for MusicBrainz, behind the call. */
#define ALBUM_ASK_WAIT_MS 1500

/* The kinds, in the order of list_request_kinds. */
typedef enum
{
	KIND_MOVIE,
	KIND_SERIES,
	KIND_BOOK,
	KIND_ALBUM,
	N_KINDS
} Kind;

static const gchar *const kind_words[N_KINDS] = { "movie", "series", "book", "album" };
static const gchar *const add_operations[N_KINDS] = { "add_movie", "add_series", "add_book", "add_album" };
static const AxisMetaKind meta_kinds[N_KINDS] = {
	AXIS_META_KIND_FILM, AXIS_META_KIND_SERIES, AXIS_META_KIND_BOOK, AXIS_META_KIND_ALBUM
};

static gboolean
kind_of_word(
	const gchar *word,
	Kind        *kind
){
	guint k;

	for (k = 0; k < N_KINDS; k++) {
		if (g_strcmp0(word, kind_words[k]) == 0) {
			*kind = (Kind)k;
			return TRUE;
		}
	}
	return FALSE;
}

static gboolean
kind_of_meta(
	AxisMetaKind  meta_kind,
	Kind         *kind
){
	guint k;

	for (k = 0; k < N_KINDS; k++) {
		if (meta_kinds[k] == meta_kind) {
			*kind = (Kind)k;
			return TRUE;
		}
	}
	return FALSE;
}

/* Whether the module of @kind is given and switched on. */
static gboolean
module_on(
	const AxisApiEngine *engine,
	Kind                 kind
){
	switch (kind) {
	case KIND_MOVIE:
		return axis_requests_kind_on(engine->requests, AXIS_REQUEST_MOVIE);
	case KIND_SERIES:
		return axis_requests_kind_on(engine->requests, AXIS_REQUEST_SERIES);
	case KIND_BOOK:
		return axis_requests_kind_on(engine->requests, AXIS_REQUEST_BOOK);
	case KIND_ALBUM:
		return engine->music != NULL && axis_requests_music_on(engine->requests);
	default:
		return FALSE;
	}
}

static const gchar *
module_off_words(Kind kind)
{
	switch (kind) {
	case KIND_MOVIE:
		return "The Movies module is switched off.";
	case KIND_SERIES:
		return "The TV module is switched off.";
	case KIND_BOOK:
		return "The Books module is switched off.";
	default:
		return "The Music module is switched off.";
	}
}

/* The provider a title of @kind is searched with, when it can answer (has
 * its key): for a film or a series the one add_movie and add_series look titles
 * up with, else the first that serves the kind, as the engine's own search
 * chooses it.  %NULL: none can. */
static const AxisMetaProviderInfo *
provider_of_kind(
	const AxisApiEngine *engine,
	Kind                 kind
){
	const gchar *named = kind == KIND_MOVIE || kind == KIND_SERIES ?
		(engine->title_provider != NULL ? engine->title_provider : "tmdb") : NULL;
	const AxisMetaProviderInfo *found = NULL;
	guint i;

	for (i = 0; found == NULL && i < axis_meta_n_providers(engine->meta); i++) {
		AxisMetaProviderStatus status;

		memset(&status, 0, sizeof(status));
		axis_meta_provider_status(engine->meta, i, &status);
		if ((status.info->kinds & AXIS_META_KIND_BIT(meta_kinds[kind])) != 0 &&
		    (named != NULL ? g_strcmp0(status.info->name, named) == 0 : !status.info->secondary) &&
		    axis_meta_provider_ready(&status))
			found = status.info;
		axis_meta_provider_status_clear(&status);
	}
	return found;
}

static const AxisMetaProviderInfo *
provider_named(
	AxisMeta    *meta,
	const gchar *name
){
	guint i;

	for (i = 0; name != NULL && i < axis_meta_n_providers(meta); i++) {
		const AxisMetaProviderInfo *info = axis_meta_provider_at(meta, i);

		if (g_strcmp0(info->name, name) == 0)
			return info;
	}
	return NULL;
}

/* ── list_request_kinds ─────────────────────────────────────────── */

void
axis_api_op_list_request_kinds(AxisApiCall *call)
{
	const AxisApiEngine *engine = axis_api_call_engine(call);
	g_autoptr(JsonBuilder) b = json_builder_new();
	g_autoptr(GError) error = NULL;
	AxisRequestDefaults defaults;
	gboolean requests_on;
	guint k;

	if (engine->requests == NULL || engine->meta == NULL) {
		axis_api_call_busy(call, NULL);
		return;
	}
	if (!axis_requests_get_defaults(engine->requests, &defaults, &error)) {
		axis_api_call_busy(call, error);
		return;
	}
	requests_on = axis_requests_is_on(engine->requests);
	json_builder_begin_object(b);
	json_builder_set_member_name(b, "kinds");
	json_builder_begin_array(b);
	for (k = 0; k < N_KINDS; k++) {
		const AxisMetaProviderInfo *provider = provider_of_kind(engine, (Kind)k);
		gboolean on = module_on(engine, (Kind)k);
		gboolean placed;
		const gchar *reason = NULL;

		switch (k) {
		case KIND_MOVIE:
			placed = defaults.movies_ok;
			break;
		case KIND_SERIES:
			placed = defaults.series_ok;
			break;
		case KIND_BOOK:
			placed = defaults.books_ok;
			break;
		default:
			placed = defaults.music_ok;
			break;
		}
		if (!on)
			reason = "module-off";
		else if (!requests_on)
			reason = "requests-off";
		else if (provider == NULL)
			reason = "needs-provider-key";
		else if (!placed)
			reason = "needs-placement";
		json_builder_begin_object(b);
		json_builder_set_member_name(b, "kind");
		json_builder_add_string_value(b, kind_words[k]);
		json_builder_set_member_name(b, "ready");
		json_builder_add_boolean_value(b, reason == NULL);
		json_builder_set_member_name(b, "reason");
		if (reason != NULL)
			json_builder_add_string_value(b, reason);
		else
			json_builder_add_null_value(b);
		json_builder_set_member_name(b, "searchable");
		json_builder_add_boolean_value(b, on && provider != NULL);
		json_builder_set_member_name(b, "provider");
		if (on && provider != NULL)
			json_builder_add_string_value(b, provider->name);
		else
			json_builder_add_null_value(b);
		json_builder_set_member_name(b, "add");
		json_builder_add_string_value(b, add_operations[k]);
		json_builder_end_object(b);
	}
	json_builder_end_array(b);
	json_builder_end_object(b);
	axis_api_call_answer(call, json_builder_get_root(b));
}

/* ── What an answer says of a title ─────────────────────────────── */

/* "{1,2,3}" of gint64 values. */
static gchar *
id_array_text(const GArray *ids)
{
	GString *text = g_string_new("{");
	guint i;

	for (i = 0; i < ids->len; i++)
		g_string_append_printf(text, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "", g_array_index(ids, gint64, i));
	g_string_append_c(text, '}');
	return g_string_free(text, FALSE);
}

/* The first column of @sql's rows (with @ids as its one parameter) to the
 * second, or to itself when there is no second. */
static gboolean
id_map(
	AxisDbPool    *pool,
	const gchar   *sql,
	const GArray  *ids,
	GHashTable   **map,
	GError       **error
){
	g_autofree gchar *array = id_array_text(ids);
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[] = { array };
	guint i;

	*map = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, g_free);
	if (ids->len == 0)
		return TRUE;
	if (!axis_db_pool_exec(pool, sql, 1, params, &result, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		gint64 *key = g_new0(gint64, 1);
		gint64 *value = g_new0(gint64, 1);

		axis_db_result_get_int64(result, i, 0, key);
		if (axis_db_result_get_n_columns(result) > 1)
			axis_db_result_get_int64(result, i, 1, value);
		else
			*value = *key;
		g_hash_table_replace(*map, key, value);
	}
	return TRUE;
}

/* What an answer needs of a page of titles beside their records, read in a
 * bounded number of statements. */
typedef struct
{
	GHashTable *adult;	/* title ids marked as adult, or whose mark is not known */
	GHashTable *states;	/* title id -> AxisRequestTitleState (films, series, books) */
	GHashTable *managed;	/* title id -> the movie's, series', book's or album's id */
	GHashTable *closed;	/* title ids closed to requests */
	GHashTable *authors;	/* title id -> gchar *: a book's authors */
	GHashTable *albums;	/* title id -> AxisAlbumFacts * */
} Facts;

static void
facts_clear(Facts *facts)
{
	g_clear_pointer(&facts->adult, g_hash_table_unref);
	g_clear_pointer(&facts->states, g_hash_table_unref);
	g_clear_pointer(&facts->managed, g_hash_table_unref);
	g_clear_pointer(&facts->closed, g_hash_table_unref);
	g_clear_pointer(&facts->authors, g_hash_table_unref);
	g_clear_pointer(&facts->albums, g_hash_table_unref);
}

/* The authors of the books among @ids, each as one text, as the portal says
 * them. */
static gboolean
load_authors(
	AxisDbPool    *pool,
	const GArray  *ids,
	GHashTable   **authors,
	GError       **error
){
	g_autofree gchar *array = id_array_text(ids);
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(GHashTable) names = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free,
		(GDestroyNotify)g_ptr_array_unref);
	const gchar *params[] = { array };
	GHashTableIter iter;
	gpointer key;
	gpointer value;
	guint i;

	*authors = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, g_free);
	if (ids->len == 0)
		return TRUE;
	if (!axis_db_pool_exec(pool, "SELECT c.title_id, a.name FROM meta_book_credit c JOIN meta_book_author a"
	        " ON a.id = c.author_id WHERE c.title_id = ANY ($1::bigint[]) AND c.role = 'author'"
	        " ORDER BY c.title_id, c.position", 1, params, &result, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		GPtrArray *list;
		gint64 id = 0;

		axis_db_result_get_int64(result, i, 0, &id);
		list = g_hash_table_lookup(names, &id);
		if (list == NULL) {
			list = g_ptr_array_new_with_free_func(g_free);
			g_hash_table_replace(names, g_memdup2(&id, sizeof(id)), list);
		}
		/* (One more than is named, so that the text says "and others".) */
		if (list->len <= AXIS_PORTAL_BOOK_MAX_AUTHORS)
			g_ptr_array_add(list, g_strdup(axis_db_result_get_text(result, i, 1)));
	}
	g_hash_table_iter_init(&iter, names);
	while (g_hash_table_iter_next(&iter, &key, &value))
		g_hash_table_replace(*authors, g_memdup2(key, sizeof(gint64)), axis_portal_authors_text(value));
	return TRUE;
}

/* The facts of @titles (stored records). */
static gboolean
load_facts(
	const AxisApiEngine  *engine,
	const GPtrArray      *titles,
	Facts                *facts,
	GError              **error
){
	g_autoptr(GArray) ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autoptr(GArray) books = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autoptr(GArray) albums = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autoptr(GHashTable) album_rows = NULL;
	GHashTableIter iter;
	gpointer key;
	gpointer value;
	guint i;

	memset(facts, 0, sizeof(*facts));
	facts->albums = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, (GDestroyNotify)axis_album_facts_free);
	for (i = 0; i < titles->len; i++) {
		const AxisMetaTitle *title = g_ptr_array_index(titles, i);

		g_array_append_val(ids, title->id);
		if (title->kind == AXIS_META_KIND_BOOK)
			g_array_append_val(books, title->id);
		if (title->kind == AXIS_META_KIND_ALBUM)
			g_array_append_val(albums, title->id);
	}
	/* (An album has no mark; every other kind's is read from the record
	 * itself, as the portal reads it.) */
	if (!id_map(engine->pool, "SELECT id FROM meta_title WHERE id = ANY ($1::bigint[]) AND kind <> 'album'"
	        " AND adult IS NOT FALSE", ids, &facts->adult, error) ||
	    !id_map(engine->pool, "SELECT title_id, id FROM movie WHERE title_id = ANY ($1::bigint[])"
	        " UNION ALL SELECT title_id, id FROM series WHERE title_id = ANY ($1::bigint[])"
	        " UNION ALL SELECT title_id, id FROM book WHERE title_id = ANY ($1::bigint[])", ids, &facts->managed,
	        error) ||
	    !id_map(engine->pool, "SELECT title_id FROM request_closed_title WHERE title_id = ANY ($1::bigint[])", ids,
	        &facts->closed, error) ||
	    !id_map(engine->pool, "SELECT title_id, id FROM music_album WHERE title_id = ANY ($1::bigint[])", albums,
	        &album_rows, error) ||
	    !load_authors(engine->pool, books, &facts->authors, error) ||
	    !axis_requests_title_states(engine->requests, ids, &facts->states, error))
		return FALSE;
	g_hash_table_iter_init(&iter, album_rows);
	while (g_hash_table_iter_next(&iter, &key, &value)) {
		AxisAlbumFacts *album = NULL;

		g_hash_table_replace(facts->managed, g_memdup2(key, sizeof(gint64)), g_memdup2(value, sizeof(gint64)));
		if (engine->music == NULL)
			continue;
		if (!axis_music_get(engine->music, *(const gint64 *)value, &album, error))
			return FALSE;
		if (album != NULL)
			g_hash_table_replace(facts->albums, g_memdup2(key, sizeof(gint64)), album);
	}
	return TRUE;
}

/* Whether a stored title may be in an answer: of a kind the API knows, and
 * not marked as adult (nor of an unknown mark) unless it is an album. */
static gboolean
title_shown(
	const Facts         *facts,
	const AxisMetaTitle *title
){
	Kind kind;

	if (!kind_of_meta(title->kind, &kind))
		return FALSE;
	if (kind == KIND_ALBUM)
		return TRUE;
	return !title->adult && title->adult_known && !g_hash_table_contains(facts->adult, &title->id);
}

/* One state of a title or of a season, with what Axis manages and what is
 * closed to requests beside what the Requests layer read. */
static const gchar *
state_word(
	AxisRequestState state,
	gboolean         managed,
	gboolean         closed
){
	switch (state) {
	case AXIS_REQUEST_STATE_AVAILABLE:
		return "available";
	case AXIS_REQUEST_STATE_PARTLY:
		return "partly_available";
	case AXIS_REQUEST_STATE_DOWNLOADING:
		return "downloading";
	default:
		break;
	}
	/* An add of a closed title is refused, whether Axis has it or not. */
	if (closed || state == AXIS_REQUEST_STATE_CLOSED)
		return "closed";
	if (managed || state == AXIS_REQUEST_STATE_APPROVED || state == AXIS_REQUEST_STATE_FAILED)
		return "wanted";
	switch (state) {
	case AXIS_REQUEST_STATE_REQUESTED:
		return "requested";
	case AXIS_REQUEST_STATE_DECLINED:
		return "declined";
	default:
		return "absent";
	}
}

/* An album's state: Music's own facts of it. */
static const gchar *
album_state_word(const AxisAlbumFacts *album)
{
	if (album == NULL)
		return "absent";
	if (album->tracks > 0 && album->songs >= album->tracks)
		return "available";
	if (album->songs > 0)
		return "partly_available";
	if (album->grab_id != 0)
		return "downloading";
	return "wanted";
}

/* The address of @title's small poster at its provider's image host, or
 * %NULL. */
static gchar *
poster_address(
	AxisMeta            *meta,
	const AxisMetaTitle *title
){
	const AxisMetaProviderInfo *info = provider_named(meta, axis_meta_title_poster_provider(title));
	g_autofree gchar *path = NULL;
	const gchar *origin;
	gsize length;

	if (info == NULL || info->image_path == NULL || info->image_origin == NULL || title->poster_ref == NULL ||
	    title->poster_ref[0] == '\0')
		return NULL;
	/* Hardcover's covers are its people's uploads, which Axis shows on its own
	 * pages alone, to people signed in to it (meta/axis-meta-hardcover-assumed.h):
	 * never an address handed on. */
	if (g_strcmp0(info->name, "hardcover") == 0)
		return NULL;
	path = info->image_path(info, title->poster_ref, AXIS_META_ART_POSTER_SMALL);
	if (path == NULL || path[0] != '/')
		return NULL;
	origin = info->image_origin;
	length = strlen(origin);
	while (length > 0 && origin[length - 1] == '/')
		length--;
	return g_strdup_printf("%.*s%s", (gint)length, origin, path);
}

/* An album's artist credit as one text ("Bo Sample & The Placeholders"), or
 * %NULL. */
static gchar *
artist_text(const AxisMetaTitle *title)
{
	GString *text;
	guint i;

	if (title->album == NULL || title->album->credits == NULL || title->album->credits->len == 0)
		return NULL;
	text = g_string_new(NULL);
	for (i = 0; i < title->album->credits->len; i++) {
		const AxisMetaMusicCredit *credit = g_ptr_array_index(title->album->credits, i);
		const gchar *name = credit->credited != NULL ? credit->credited : credit->artist_name;

		if (name != NULL)
			g_string_append(text, name);
		if (credit->join != NULL && i + 1 < title->album->credits->len)
			g_string_append(text, credit->join);
	}
	if (text->len == 0) {
		g_string_free(text, TRUE);
		return NULL;
	}
	return g_string_free(text, FALSE);
}

/* @text cut to OVERVIEW_MAX characters, on a character. */
static gchar *
overview_text(const gchar *text)
{
	const gchar *end;

	if (text == NULL)
		return g_strdup("");
	if (g_utf8_strlen(text, -1) <= OVERVIEW_MAX)
		return g_strdup(text);
	end = g_utf8_offset_to_pointer(text, OVERVIEW_MAX - 3);
	return g_strdup_printf("%.*s...", (gint)(end - text), text);
}

/* Where a managed title's page is, before its number. */
static const gchar *
page_prefix(Kind kind)
{
	switch (kind) {
	case KIND_MOVIE:
		return "/films/";
	case KIND_SERIES:
		return "/series/";
	case KIND_BOOK:
		return "/books/";
	default:
		return "/music/albums/";
	}
}

/* The TMDb number of a film or a series whose record is of the provider that
 * add_movie and add_series look titles up with, else -1. */
static gint64
tmdb_number(
	const AxisApiEngine *engine,
	const AxisMetaTitle *title
){
	const gchar *named = engine->title_provider != NULL ? engine->title_provider : "tmdb";
	gint64 number = 0;

	if ((title->kind != AXIS_META_KIND_FILM && title->kind != AXIS_META_KIND_SERIES) ||
	    g_strcmp0(title->provider, named) != 0 || title->provider_id == NULL ||
	    !g_ascii_string_to_signed(title->provider_id, 10, 1, G_MAXINT32, &number, NULL))
		return -1;
	return number;
}

/* The members of FOUND_TITLE_MEMBERS for @title, into the open object of @b.
 * Sets *@state_out to the title's state when it is not %NULL. */
static void
write_found(
	const AxisApiEngine *engine,
	JsonBuilder         *b,
	const Facts         *facts,
	const AxisMetaTitle *title,
	const gchar        **state_out
){
	const gint64 *managed = g_hash_table_lookup(facts->managed, &title->id);
	const AxisRequestTitleState *state = g_hash_table_lookup(facts->states, &title->id);
	g_autofree gchar *poster = poster_address(engine->meta, title);
	g_autofree gchar *overview = overview_text(title->overview);
	g_autofree gchar *artist = NULL;
	const gchar *authors = NULL;
	const gchar *word;
	gint64 tmdb = tmdb_number(engine, title);
	Kind kind = KIND_MOVIE;

	kind_of_meta(title->kind, &kind);
	if (kind == KIND_ALBUM)
		word = album_state_word(g_hash_table_lookup(facts->albums, &title->id));
	else
		word = state_word(state != NULL ? state->state : AXIS_REQUEST_STATE_CAN, managed != NULL,
			g_hash_table_contains(facts->closed, &title->id));
	if (kind == KIND_BOOK)
		authors = g_hash_table_lookup(facts->authors, &title->id);
	if (kind == KIND_ALBUM)
		artist = artist_text(title);
	if (state_out != NULL)
		*state_out = word;

	json_builder_set_member_name(b, "title_id");
	json_builder_add_int_value(b, title->id);
	json_builder_set_member_name(b, "kind");
	json_builder_add_string_value(b, kind_words[kind]);
	json_builder_set_member_name(b, "provider");
	json_builder_add_string_value(b, title->provider != NULL ? title->provider : "");
	json_builder_set_member_name(b, "provider_id");
	json_builder_add_string_value(b, title->provider_id != NULL ? title->provider_id : "");
	json_builder_set_member_name(b, "tmdb_id");
	if (tmdb > 0)
		json_builder_add_int_value(b, tmdb);
	else
		json_builder_add_null_value(b);
	json_builder_set_member_name(b, "name");
	json_builder_add_string_value(b, title->title != NULL ? title->title : "");
	json_builder_set_member_name(b, "year");
	if (title->year > 0)
		json_builder_add_int_value(b, title->year);
	else
		json_builder_add_null_value(b);
	json_builder_set_member_name(b, "overview");
	json_builder_add_string_value(b, overview);
	json_builder_set_member_name(b, "poster");
	if (poster != NULL)
		json_builder_add_string_value(b, poster);
	else
		json_builder_add_null_value(b);
	json_builder_set_member_name(b, "state");
	json_builder_add_string_value(b, word);
	json_builder_set_member_name(b, "authors");
	if (authors != NULL && authors[0] != '\0')
		json_builder_add_string_value(b, authors);
	else
		json_builder_add_null_value(b);
	json_builder_set_member_name(b, "artist");
	if (artist != NULL)
		json_builder_add_string_value(b, artist);
	else
		json_builder_add_null_value(b);
	json_builder_set_member_name(b, "page");
	if (managed != NULL && *managed > 0) {
		g_autofree gchar *page = g_strdup_printf("%s%" G_GINT64_FORMAT, page_prefix(kind), *managed);

		json_builder_add_string_value(b, page);
	} else {
		json_builder_add_null_value(b);
	}
}

/* ── search_titles ──────────────────────────────────────────────── */

/* Appends the titles of @from to @found, those it has already left out; with
 * @owned, @from's are stolen into it, else they are borrowed. */
static void
take_titles(
	GPtrArray  *found,
	GHashTable *seen,
	GPtrArray  *from,
	GPtrArray  *owned
){
	guint i;

	for (i = 0; from != NULL && i < from->len; i++) {
		AxisMetaTitle *title = g_ptr_array_index(from, i);

		if (title->id <= 0 || g_hash_table_contains(seen, &title->id))
			continue;
		g_hash_table_add(seen, g_memdup2(&title->id, sizeof(gint64)));
		g_ptr_array_add(found, title);
	}
	if (owned != NULL) {
		g_ptr_array_set_free_func(from, NULL);
		for (i = 0; i < from->len; i++) {
			AxisMetaTitle *title = g_ptr_array_index(from, i);

			/* (Borrowed by @found, or left out: owned either way.) */
			g_ptr_array_add(owned, title);
		}
		g_ptr_array_set_size(from, 0);
	}
}

/* Albums: what MusicBrainz finds, asked behind the call (*@ask keeps its
 * titles, which @found borrows), then what the store holds that the words
 * find; *@stale while that ask has not answered. */
static gboolean
search_albums(
	AxisApiCall          *call,
	const gchar          *query,
	GPtrArray            *owned,
	GPtrArray            *found,
	AxisMetaMusicAsk    **ask,
	gboolean             *stale,
	GError              **error
){
	const AxisApiEngine *engine = axis_api_call_engine(call);
	g_autoptr(GHashTable) seen = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, NULL);
	g_autoptr(GPtrArray) stored = NULL;
	AxisMetaMusicAskState state = AXIS_META_MUSIC_ASK_ASKING;
	gboolean waits = axis_api_call_may_wait(call);
	gboolean sent = FALSE;

	/* Behind everything else that Axis asks MusicBrainz, Music's own work
	 * too.  Only some calls wait for it, so that the API's other threads
	 * answer: the rest are told stale at once. */
	*ask = axis_meta_music_ask_last(engine->meta, query, waits ? ALBUM_ASK_WAIT_MS : 0, &state, &sent);
	if (waits)
		axis_api_call_waited(call);
	if (sent)
		axis_api_call_asked_provider(call);
	if (*ask != NULL && state == AXIS_META_MUSIC_ASK_FOUND)
		take_titles(found, seen, (*ask)->answer.titles, NULL);
	else
		*stale = TRUE;
	if (!axis_meta_music_find_stored_albums(engine->meta, query, TITLES_A_PAGE, &stored, error))
		return FALSE;
	take_titles(found, seen, stored, owned);
	return TRUE;
}

/* A film's, a series' or a book's search, page @page, into @found (owned by
 * @owned).  *@answered when the call was answered: the share of look-ups of
 * books is used up. */
static gboolean
search_provider(
	AxisApiCall                 *call,
	const AxisMetaProviderInfo  *provider,
	Kind                         kind,
	const gchar                 *query,
	gint                         year,
	guint                        page,
	GPtrArray                   *owned,
	GPtrArray                   *found,
	gboolean                    *more,
	gboolean                    *stale,
	gboolean                    *answered,
	GError                     **error
){
	const AxisApiEngine *engine = axis_api_call_engine(call);
	g_autoptr(GHashTable) seen = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, NULL);
	gint64 asker = axis_api_call_token(call)->maker_id;
	AxisMetaSearchAnswer answer;
	guint n;

	memset(&answer, 0, sizeof(answer));
	if (!axis_meta_search_page_for(engine->meta, asker, provider->name, meta_kinds[kind], query, year, page,
	        AXIS_META_DEFAULT_WAIT_MS, &answer, error))
		return FALSE;
	if (answer.asked)
		axis_api_call_asked_provider(call);
	/* A provider of books that a person signs in to (Hardcover) that did not
	 * answer gives way to the next one, as on Axis's own search. */
	if (kind == KIND_BOOK && answer.saved && !answer.held && provider->signin != NULL) {
		const AxisMetaProviderInfo *next = axis_meta_provider_for_kind(engine->meta, meta_kinds[kind], provider);
		AxisMetaSearchAnswer other;

		memset(&other, 0, sizeof(other));
		if (next != NULL && axis_meta_search_page_for(engine->meta, asker, next->name, meta_kinds[kind], query, year,
		        page, AXIS_META_DEFAULT_WAIT_MS, &other, NULL)) {
			axis_meta_search_answer_clear(&answer);
			answer = other;
			if (answer.asked)
				axis_api_call_asked_provider(call);
		}
	}
	if (answer.held) {
		gint64 wait_us = axis_meta_share_wait_for_search(engine->meta, asker);

		axis_meta_search_answer_clear(&answer);
		axis_api_call_error_wait(call, 429, "books-limit", "The share of look-ups of books of the token's maker is "
			"used up: call again later.", (guint)MAX((wait_us + G_USEC_PER_SEC - 1) / G_USEC_PER_SEC, 1));
		*answered = TRUE;
		return TRUE;
	}
	n = answer.titles != NULL ? answer.titles->len : 0;
	*more = page == 1 && (kind == KIND_BOOK ? answer.more : n >= TITLES_A_PAGE);
	*stale = answer.saved || answer.stale || (kind == KIND_BOOK && answer.partly && n == 0);
	if (answer.titles != NULL)
		take_titles(found, seen, answer.titles, owned);
	axis_meta_search_answer_clear(&answer);
	return TRUE;
}

void
axis_api_op_search_titles(AxisApiCall *call)
{
	const AxisApiEngine *engine = axis_api_call_engine(call);
	g_autoptr(GPtrArray) owned = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_title_free);
	g_autoptr(GPtrArray) found = g_ptr_array_new();
	g_autoptr(AxisMetaMusicAsk) ask = NULL;
	g_autoptr(JsonBuilder) b = json_builder_new();
	g_autoptr(GError) error = NULL;
	const AxisMetaProviderInfo *provider;
	const gchar *query = axis_api_call_string(call, "query");
	gint year = (gint)axis_api_call_integer(call, "year", 0);
	guint page = (guint)axis_api_call_integer(call, "page", 1);
	gboolean more = FALSE;
	gboolean stale = FALSE;
	gboolean answered = FALSE;
	gboolean searched;
	guint written = 0;
	Facts facts;
	Kind kind;
	guint i;

	if (engine->requests == NULL || engine->meta == NULL) {
		axis_api_call_busy(call, NULL);
		return;
	}
	if (!kind_of_word(axis_api_call_string(call, "kind"), &kind)) {
		axis_api_call_error(call, 400, "invalid", "There is no such kind of title.", "kind");
		return;
	}
	if (!module_on(engine, kind)) {
		axis_api_call_error(call, 409, "module-off", module_off_words(kind), "kind");
		return;
	}
	provider = provider_of_kind(engine, kind);
	if (provider == NULL) {
		axis_api_call_error(call, 409, "needs-provider-key", "No details provider that serves the kind can answer: "
			"set its key first (Settings, Metadata).", "kind");
		return;
	}
	/* Words that leave nothing to look for, as the metadata layer folds
	 * them, are the caller's; any other refusal of the layer is not. */
	{
		g_autofree gchar *folded = axis_meta_query_key(query);

		if (folded == NULL || folded[0] == '\0') {
			axis_api_call_error(call, 400, "invalid", "The query holds nothing to look for.", "query");
			return;
		}
	}
	/* Albums have one page: what MusicBrainz and the store have. */
	if (kind == KIND_ALBUM)
		searched = page > 1 || search_albums(call, query, owned, found, &ask, &stale, &error);
	else
		searched = search_provider(call, provider, kind, query, year, page, owned, found, &more, &stale, &answered,
			&error);
	if (!searched) {
		/* (The kind's module was switched off at this moment: its provider
		 * is not asked.) */
		if (g_error_matches(error, AXIS_META_ERROR, AXIS_META_ERROR_INVALID))
			axis_api_call_error(call, 409, "module-off", module_off_words(kind), "kind");
		else
			axis_api_call_busy(call, error);
		return;
	}
	if (answered)
		return;
	if (!load_facts(engine, found, &facts, &error)) {
		facts_clear(&facts);
		axis_api_call_busy(call, error);
		return;
	}
	json_builder_begin_object(b);
	json_builder_set_member_name(b, "titles");
	json_builder_begin_array(b);
	for (i = 0; i < found->len && written < TITLES_A_PAGE; i++) {
		const AxisMetaTitle *title = g_ptr_array_index(found, i);

		/* (A title of another kind, which a provider can mix in, is left
		 * out too.) */
		if (title->kind != meta_kinds[kind] || !title_shown(&facts, title))
			continue;
		json_builder_begin_object(b);
		write_found(engine, b, &facts, title, NULL);
		json_builder_end_object(b);
		written++;
	}
	json_builder_end_array(b);
	json_builder_set_member_name(b, "page");
	json_builder_add_int_value(b, page);
	json_builder_set_member_name(b, "more");
	json_builder_add_boolean_value(b, more);
	json_builder_set_member_name(b, "stale");
	json_builder_add_boolean_value(b, stale);
	json_builder_end_object(b);
	facts_clear(&facts);
	axis_api_call_answer(call, json_builder_get_root(b));
}

/* ── get_title ──────────────────────────────────────────────────── */

AxisMetaTitle *
axis_api_title_load(
	AxisApiCall *call,
	gint64       title_id
){
	const AxisApiEngine *engine = axis_api_call_engine(call);
	g_autoptr(GArray) ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autoptr(GPtrArray) titles = NULL;
	g_autoptr(GError) error = NULL;
	AxisMetaTitle *title;
	Facts facts;
	gboolean shown;

	g_array_append_val(ids, title_id);
	if (!axis_meta_load_titles(engine->meta, ids, &titles, &error)) {
		axis_api_call_busy(call, error);
		return NULL;
	}
	if (titles == NULL || titles->len == 0) {
		axis_api_call_error(call, 404, "not-found", "No stored title has that number.", "title_id");
		return NULL;
	}
	title = g_ptr_array_steal_index(titles, 0);
	memset(&facts, 0, sizeof(facts));
	if (!id_map(engine->pool, "SELECT id FROM meta_title WHERE id = ANY ($1::bigint[]) AND kind <> 'album'"
	        " AND adult IS NOT FALSE", ids, &facts.adult, &error)) {
		axis_meta_title_free(title);
		axis_api_call_busy(call, error);
		return NULL;
	}
	shown = title_shown(&facts, title);
	facts_clear(&facts);
	/* Marked as adult, of an unknown mark, or of a kind the API does not
	 * know: as a number no title has, so that the answer does not tell them
	 * apart. */
	if (!shown) {
		axis_meta_title_free(title);
		axis_api_call_error(call, 404, "not-found", "No stored title has that number.", "title_id");
		return NULL;
	}
	return title;
}

/* The season numbers that the series @title_id follows in Axis, with the
 * episodes its record lists (-1: not said). */
static gboolean
load_seasons(
	const AxisApiEngine  *engine,
	gint64                title_id,
	GArray              **numbers,
	GHashTable          **episodes,
	GError              **error
){
	g_autofree gchar *title = g_strdup_printf("%" G_GINT64_FORMAT, title_id);
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(GPtrArray) record = NULL;
	g_autofree gchar *shown = NULL;
	const gchar *params[] = { title };
	guint i;

	*numbers = g_array_new(FALSE, FALSE, sizeof(gint));
	*episodes = g_hash_table_new_full(g_int_hash, g_int_equal, g_free, g_free);
	if (!axis_db_pool_exec(engine->pool, "SELECT number FROM meta_season_followed WHERE title_id = $1::bigint"
	        " ORDER BY number", 1, params, &result, error) ||
	    !axis_meta_load_source_seasons(engine->meta, title_id, NULL, &shown, NULL, NULL, &record, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		gint64 number = 0;
		gint season;

		axis_db_result_get_int64(result, i, 0, &number);
		season = (gint)number;
		g_array_append_val(*numbers, season);
	}
	for (i = 0; record != NULL && i < record->len; i++) {
		const AxisMetaSeason *season = g_ptr_array_index(record, i);

		g_hash_table_replace(*episodes, g_memdup2(&season->number, sizeof(gint)),
			g_memdup2(&season->episode_count, sizeof(gint)));
	}
	return TRUE;
}

void
axis_api_op_get_title(AxisApiCall *call)
{
	const AxisApiEngine *engine = axis_api_call_engine(call);
	g_autoptr(GPtrArray) titles = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_title_free);
	g_autoptr(JsonBuilder) b = json_builder_new();
	g_autoptr(GError) error = NULL;
	g_autoptr(GArray) numbers = NULL;
	g_autoptr(GHashTable) episodes = NULL;
	gint64 title_id = axis_api_call_integer(call, "title_id", 0);
	AxisMetaTitle *title;
	const gchar *word = NULL;
	gboolean stale = FALSE;
	gint latest = -1;
	Facts facts;
	Kind kind;
	guint i;

	if (engine->requests == NULL || engine->meta == NULL) {
		axis_api_call_busy(call, NULL);
		return;
	}
	title = axis_api_title_load(call, title_id);
	if (title == NULL)
		return;
	kind_of_meta(title->kind, &kind);
	if (!module_on(engine, kind)) {
		axis_meta_title_free(title);
		axis_api_call_error(call, 409, "module-off", module_off_words(kind), NULL);
		return;
	}
	/* A series' seasons are in its full record: as the title's page does, the
	 * provider is asked when the store has none or one that is too old.  A
	 * provider that does not answer leaves what the store holds, marked. */
	if (kind == KIND_SERIES) {
		g_autoptr(GError) local = NULL;
		AxisMetaTitleAnswer answer;

		memset(&answer, 0, sizeof(answer));
		if (axis_meta_get_title_for(engine->meta, axis_api_call_token(call)->maker_id, title_id,
		        AXIS_META_DEFAULT_WAIT_MS, &answer, &local)) {
			stale = answer.saved || answer.stale;
		} else {
			stale = TRUE;
			g_debug("API: the record of title %" G_GINT64_FORMAT " was not read: %s", title_id, local->message);
		}
		axis_meta_title_answer_clear(&answer);
		/* Read again: the full record can change what the title is, and can be
		 * the first to mark it as adult (then it is answered 404 here). */
		axis_meta_title_free(title);
		title = axis_api_title_load(call, title_id);
		if (title == NULL)
			return;
	}
	g_ptr_array_add(titles, title);
	if (!load_facts(engine, titles, &facts, &error) ||
	    (kind == KIND_SERIES && !load_seasons(engine, title_id, &numbers, &episodes, &error))) {
		facts_clear(&facts);
		axis_api_call_busy(call, error);
		return;
	}
	json_builder_begin_object(b);
	json_builder_set_member_name(b, "title");
	json_builder_begin_object(b);
	write_found(engine, b, &facts, title, &word);
	json_builder_set_member_name(b, "seasons");
	json_builder_begin_array(b);
	for (i = 0; numbers != NULL && i < numbers->len; i++) {
		gint number = g_array_index(numbers, gint, i);
		const gint *count = g_hash_table_lookup(episodes, &number);
		const AxisRequestTitleState *state = g_hash_table_lookup(facts.states, &title->id);
		AxisRequestState season_state = AXIS_REQUEST_STATE_CAN;
		guint j;

		for (j = 0; state != NULL && state->seasons != NULL && j < state->seasons->len; j++) {
			const AxisRequestSeasonState *s = &g_array_index(state->seasons, AxisRequestSeasonState, j);

			if (s->season == number)
				season_state = s->state;
		}
		if (number > 0)
			latest = number;
		json_builder_begin_object(b);
		json_builder_set_member_name(b, "number");
		json_builder_add_int_value(b, number);
		json_builder_set_member_name(b, "episodes");
		if (count != NULL && *count >= 0)
			json_builder_add_int_value(b, *count);
		else
			json_builder_add_null_value(b);
		json_builder_set_member_name(b, "state");
		/* (A season Axis has no episode of reads as the series does.) */
		json_builder_add_string_value(b, state_word(season_state,
			g_hash_table_contains(facts.managed, &title->id) && season_state != AXIS_REQUEST_STATE_CAN,
			g_hash_table_contains(facts.closed, &title->id)));
		json_builder_end_object(b);
	}
	json_builder_end_array(b);
	json_builder_set_member_name(b, "latest_season");
	if (latest > 0)
		json_builder_add_int_value(b, latest);
	else
		json_builder_add_null_value(b);
	json_builder_end_object(b);
	json_builder_set_member_name(b, "stale");
	json_builder_add_boolean_value(b, stale);
	json_builder_end_object(b);
	facts_clear(&facts);
	axis_api_call_answer(call, json_builder_get_root(b));
}
