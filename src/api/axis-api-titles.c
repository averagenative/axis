/*
 * axis-api-titles.c - the API's operations that add a movie or a series:
 * add_movie and add_series
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-title-api.)  For a service that takes and decides requests of its
 * own, such as Jellyseerr, and hands Axis what it approved.  The title is
 * named by its TMDb number and looked up with the details provider, as the
 * Radarr and Sonarr reading does; it is then placed by
 * axis_requests_add_decided(), the path an approval of one of Axis's own
 * requests takes, with the actor "<maker> via API (<token>)".  Neither
 * operation removes, narrows or replaces anything: a title Axis has keeps
 * its folder, profile and monitoring, seasons are only switched on, and the
 * same call again changes nothing.
 *
 * What a token may add and search for in 24 hours has two ceilings
 * (api/axis-api-limits.h).  They are asked twice: before the details
 * provider is, so that a token with no room left costs it nothing, and under
 * the title's lock, where what will be added is counted before it is.
 *
 * (add-title-search-api.)  add_book and add_album take the stored title that
 * search_titles gave: a book is placed by axis_requests_add_decided() as an
 * approval of a request for it places one, and an album by
 * axis_requests_add_album_decided() with the defaults for albums added through
 * the API.  Each counts one title and one search.  Every add takes "for": who
 * the client asks for, added to the actor ("alice via API (lattice) for
 * @sam:matrix.example.com") wherever the modules keep or tell who added the
 * title: its history, its added_by (an album's artist's too), the event that
 * plugins get, and for an album the log.
 */

#include "api/axis-api-private.h"

#include <string.h>

#include "meta/axis-meta.h"
#include "requests/axis-requests.h"

/* How long a call waits for the details provider (as the Radarr reading). */
#define LOOKUP_WAIT_MS 10000

/* What a caller is told to wait when the provider did not answer. */
#define PROVIDER_WAIT_S 60

/* The highest season number taken. */
#define SEASON_MAX 10000

static const gchar *
provider_of(AxisApiCall *call)
{
	const AxisApiEngine *engine = axis_api_call_engine(call);

	return engine->title_provider != NULL ? engine->title_provider : "tmdb";
}

/* Whether the details provider takes a key and none is set: a state that
 * asking again does not change. */
static gboolean
lacks_key(AxisApiCall *call)
{
	AxisMeta *meta = axis_api_call_engine(call)->meta;
	guint i;

	for (i = 0; i < axis_meta_n_providers(meta); i++) {
		AxisMetaProviderStatus status;
		gboolean lacks;

		if (g_strcmp0(axis_meta_provider_at(meta, i)->name, provider_of(call)) != 0)
			continue;
		memset(&status, 0, sizeof(status));
		axis_meta_provider_status(meta, i, &status);
		lacks = status.needs_key && !status.key_set;
		axis_meta_provider_status_clear(&status);
		return lacks;
	}
	return FALSE;
}

static void
provider_silent(AxisApiCall *call)
{
	axis_api_call_error_wait(call, 503, "busy", "The details provider did not answer: call again later.",
		PROVIDER_WAIT_S);
}

/* Looks the title up; answers the call and returns %NULL when it cannot. */
static AxisMetaTitle *
title_of(
	AxisApiCall          *call,
	AxisMetaKind          kind,
	const gchar          *id,
	AxisMetaTitleAnswer  *answer
){
	const AxisApiEngine *engine = axis_api_call_engine(call);
	g_autoptr(GError) error = NULL;
	gboolean found;

	found = axis_meta_lookup(engine->meta, provider_of(call), kind, id, LOOKUP_WAIT_MS, answer, &error);
	if (g_error_matches(error, AXIS_META_ERROR, AXIS_META_ERROR_NOT_FOUND) || (found && (answer->not_found ||
	    (answer->title != NULL && answer->title->kind != kind)))) {
		axis_api_call_error(call, 404, "not-found", kind == AXIS_META_KIND_FILM ? "TMDb has no film with that "
			"number." : "TMDb has no series with that number.", "tmdb_id");
		return NULL;
	}
	if (found && answer->title != NULL && answer->title->id > 0)
		return answer->title;
	if (lacks_key(call))
		axis_api_call_error(call, 409, "needs-provider-key", "No key is set for the details provider, so Axis cannot "
			"look the title up. Set it first (Settings, Metadata).", NULL);
	else if (!found)
		axis_api_call_busy(call, error);
	else
		provider_silent(call);
	return NULL;
}

static gint
compare_ints(
	gconstpointer a,
	gconstpointer b
){
	gint x = *(const gint *)a;
	gint y = *(const gint *)b;

	return x < y ? -1 : x > y;
}

static void
no_such_season(AxisApiCall *call)
{
	axis_api_call_error(call, 400, "invalid", "A season number given is not one that the series has in Axis. Nothing "
		"was added.", "seasons");
}

/* The seasons asked for, sorted and without a number twice, into @seasons
 * (%NULL: none were given).  Whether the series has them is the TV module's
 * to say: it follows a numbering of its own.  Answers the call and returns
 * %FALSE when one cannot be a season. */
static gboolean
seasons_of(
	AxisApiCall  *call,
	GArray      **seasons
){
	GArray *given = axis_api_call_ids(call, "seasons");
	g_autoptr(GArray) read = NULL;
	guint i;

	if (given == NULL)
		return TRUE;
	read = g_array_new(FALSE, FALSE, sizeof(gint));
	for (i = 0; i < given->len; i++) {
		gint64 number = g_array_index(given, gint64, i);
		gint n = (gint)number;

		if (number < 0 || number > SEASON_MAX) {
			no_such_season(call);
			return FALSE;
		}
		g_array_append_val(read, n);
	}
	g_array_sort(read, compare_ints);
	for (i = 1; i < read->len; ) {
		if (g_array_index(read, gint, i) == g_array_index(read, gint, i - 1))
			g_array_remove_index(read, i);
		else
			i++;
	}
	*seasons = g_steal_pointer(&read);
	return TRUE;
}

static void
answer_title(
	AxisApiCall         *call,
	AxisRequestKind      kind,
	gint64               managed_id,
	const AxisMetaTitle *title,
	gint64               tmdb_id,
	gboolean             added,
	const GArray        *seasons
){
	g_autoptr(JsonBuilder) b = json_builder_new();
	g_autofree gchar *page = g_strdup_printf(kind == AXIS_REQUEST_SERIES ? "/series/%" G_GINT64_FORMAT :
		"/films/%" G_GINT64_FORMAT, managed_id);
	guint i;

	json_builder_begin_object(b);
	json_builder_set_member_name(b, "title");
	json_builder_begin_object(b);
	json_builder_set_member_name(b, "kind");
	json_builder_add_string_value(b, kind == AXIS_REQUEST_SERIES ? "series" : "movie");
	json_builder_set_member_name(b, "id");
	json_builder_add_int_value(b, managed_id);
	json_builder_set_member_name(b, "title_id");
	json_builder_add_int_value(b, title->id);
	json_builder_set_member_name(b, "tmdb_id");
	json_builder_add_int_value(b, tmdb_id);
	json_builder_set_member_name(b, "name");
	json_builder_add_string_value(b, title->title != NULL ? title->title : "");
	json_builder_set_member_name(b, "year");
	if (title->year > 0)
		json_builder_add_int_value(b, title->year);
	else
		json_builder_add_null_value(b);
	json_builder_set_member_name(b, "added");
	json_builder_add_boolean_value(b, added);
	json_builder_set_member_name(b, "seasons");
	json_builder_begin_array(b);
	for (i = 0; seasons != NULL && i < seasons->len; i++)
		json_builder_add_int_value(b, g_array_index(seasons, gint, i));
	json_builder_end_array(b);
	json_builder_set_member_name(b, "page");
	json_builder_add_string_value(b, page);
	json_builder_end_object(b);
	json_builder_end_object(b);
	axis_api_call_answer(call, json_builder_get_root(b));
}

/* The most bytes of who added a title: what every module's history and
 * added_by take, in bytes or in characters.  One longer is kept by none of
 * them, or refused by the database. */
#define ACTOR_MAX_BYTES 200

/* A character that changes the direction of the text around it, so that a
 * reader of the history sees another order than the one stored. */
static gboolean
is_direction(gunichar c)
{
	return c == 0x061c || c == 0x200e || c == 0x200f || (c >= 0x202a && c <= 0x202e) ||
		(c >= 0x2066 && c <= 0x2069);
}

/* Who added it, as the title's history says: the actor, and whom the client
 * asks for when it said, cut on a character so that the whole fits.  The
 * maker and the token's name always stay: at most 107 characters of ASCII,
 * they leave "for" 88 bytes or more.  (The reader bounded "for" and refused
 * control characters.)  %NULL with the call answered: "for" holds a
 * character that changes the direction of text. */
static gchar *
actor_of(AxisApiCall *call)
{
	const gchar *asked_for = axis_api_call_has(call, "for") ? axis_api_call_string(call, "for") : NULL;
	const gchar *actor = axis_api_call_actor(call);
	GString *text;
	const gchar *p;

	if (asked_for == NULL || asked_for[0] == '\0')
		return g_strdup(actor);
	for (p = asked_for; *p != '\0'; p = g_utf8_next_char(p)) {
		if (is_direction(g_utf8_get_char(p))) {
			axis_api_call_error(call, 400, "invalid", "It holds a character that changes the direction of text. "
				"Nothing was added.", "for");
			return NULL;
		}
	}
	text = g_string_new(actor);
	g_string_append(text, " for ");
	for (p = asked_for; *p != '\0'; p = g_utf8_next_char(p)) {
		gsize length = (gsize)(g_utf8_next_char(p) - p);

		if (text->len + length > ACTOR_MAX_BYTES)
			break;
		g_string_append_len(text, p, (gssize)length);
	}
	return g_string_free(text, FALSE);
}

/* #AxisRequestsAdmitFunc: counted now, or the call is answered. */
static gboolean
admit(
	guint    titles,
	guint    searches,
	gpointer user_data
){
	return axis_api_call_room(user_data, titles, searches, TRUE);
}

/* The answer to what axis_requests_add_decided() failed with; @old_record: the
 * details provider did not answer, and the title's record is one kept from
 * before. */
static void
answer_failure(
	AxisApiCall      *call,
	AxisRequestKind   kind,
	gboolean          old_record,
	const GError     *error
){
	gboolean series = kind == AXIS_REQUEST_SERIES;

	switch (error->domain == AXIS_REQUESTS_ERROR ? error->code : -1) {
	case AXIS_REQUESTS_ERROR_OFF:
		axis_api_call_error(call, 409, "module-off", "The Requests module is switched off. It holds the library "
			"folders and quality profiles that titles are added with.", NULL);
		return;
	case AXIS_REQUESTS_ERROR_KIND_OFF:
		axis_api_call_error(call, 409, "module-off", series ? "The TV module is switched off." :
			"The Movies module is switched off.", NULL);
		return;
	case AXIS_REQUESTS_ERROR_CLOSED:
		axis_api_call_error(call, 409, "closed", "An administrator closed this title to requests. Nothing was added.",
			NULL);
		return;
	case AXIS_REQUESTS_ERROR_PLACEMENT:
		axis_api_call_error(call, 409, "needs-placement", series ? "Set a library folder and a quality profile for "
			"requested series first (Media, Requests, Defaults)." : "Set a library folder and a quality profile for "
			"requested movies first (Media, Requests, Defaults).", NULL);
		return;
	case AXIS_REQUESTS_ERROR_NO_SEASON:
		/* (A season that the record kept lacks may be a new one.) */
		if (old_record)
			provider_silent(call);
		else
			no_such_season(call);
		return;
	case AXIS_REQUESTS_ERROR_LATER:
		axis_api_call_error_wait(call, 503, "busy", "TheTVDB, whose numbering the series follows, did not answer. "
			"Nothing was added: call again later.", PROVIDER_WAIT_S);
		return;
	case AXIS_REQUESTS_ERROR_NOT_ADMITTED:
		/* Answered by admit(). */
		return;
	default:
		axis_api_call_did_not_say(call);
		axis_api_call_busy(call, error);
		return;
	}
}

static void
add_title(
	AxisApiCall      *call,
	AxisRequestKind   kind
){
	const AxisApiEngine *engine = axis_api_call_engine(call);
	gboolean series = kind == AXIS_REQUEST_SERIES;
	gint64 tmdb_id = axis_api_call_integer(call, "tmdb_id", 0);
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, tmdb_id);
	g_autofree gchar *target = g_strdup_printf("%s tmdb:%s", series ? "series" : "movie", id);
	g_autoptr(GError) error = NULL;
	g_autoptr(GArray) seasons = NULL;
	g_auto(AxisRequestPlaced) placed = { 0 };
	g_autofree gchar *actor = NULL;
	AxisRequestDecided decided;
	AxisMetaTitleAnswer answer;
	AxisMetaTitle *title;
	gboolean managed = FALSE;

	/* First, so that the record of a refused call names the title too. */
	axis_api_call_set_target(call, target);
	actor = actor_of(call);
	if (actor == NULL)
		return;
	if (engine->requests == NULL || engine->meta == NULL) {
		axis_api_call_busy(call, NULL);
		return;
	}
	if (series && !seasons_of(call, &seasons))
		return;
	if (!axis_requests_may_add_decided(engine->requests, kind, &error) ||
	    !axis_requests_manages(engine->requests, kind, provider_of(call), id, &managed, &error)) {
		answer_failure(call, kind, FALSE, error);
		return;
	}
	if (!managed && !axis_api_call_room(call, 1, seasons != NULL ? seasons->len : 1, FALSE))
		return;
	memset(&answer, 0, sizeof(answer));
	title = title_of(call, series ? AXIS_META_KIND_SERIES : AXIS_META_KIND_FILM, id, &answer);
	if (title == NULL) {
		axis_meta_title_answer_clear(&answer);
		return;
	}
	memset(&decided, 0, sizeof(decided));
	decided.kind = kind;
	decided.title_id = title->id;
	decided.seasons = seasons;
	decided.user = actor;
	decided.admit = admit;
	decided.admit_data = call;
	if (!axis_requests_add_decided(engine->requests, &decided, &placed, &error)) {
		/* (Whose words may hold text from outside Axis, as below.) */
		if (g_error_matches(error, AXIS_REQUESTS_ERROR, AXIS_REQUESTS_ERROR_LATER))
			g_message("API: %s could not be added: %s", target, error->message);
		answer_failure(call, kind, answer.problem != NULL, error);
	} else if (placed.problem != NULL) {
		/* A module's sentence may name the title, which is text from
		 * outside Axis: it goes to the log, and the answer is Axis's own. */
		g_message("API: %s could not be added: %s", target, placed.problem);
		axis_api_call_error(call, 409, "refused", series ? "The TV module refused to add the series or its seasons, "
			"and nothing was added. Axis's log says why." : "The Movies module refused to add the film. Axis's log "
			"says why.", NULL);
	} else {
		axis_api_call_did(call, placed.added ? 1 : 0, placed.searches);
		answer_title(call, kind, placed.managed_id, title, tmdb_id, placed.added, placed.seasons);
	}
	axis_meta_title_answer_clear(&answer);
}

void
axis_api_op_add_movie(AxisApiCall *call)
{
	add_title(call, AXIS_REQUEST_MOVIE);
}

void
axis_api_op_add_series(AxisApiCall *call)
{
	add_title(call, AXIS_REQUEST_SERIES);
}

/* ── A book and an album (add-title-search-api) ─────────────────── */

/* The answer of add_book or add_album: @member "book" or "album". */
static void
answer_stored(
	AxisApiCall         *call,
	const gchar         *member,
	const gchar         *page_prefix,
	gint64               managed_id,
	const AxisMetaTitle *title,
	gboolean             added
){
	g_autoptr(JsonBuilder) b = json_builder_new();
	g_autofree gchar *page = g_strdup_printf("%s%" G_GINT64_FORMAT, page_prefix, managed_id);

	json_builder_begin_object(b);
	json_builder_set_member_name(b, member);
	json_builder_begin_object(b);
	json_builder_set_member_name(b, "kind");
	json_builder_add_string_value(b, member);
	json_builder_set_member_name(b, "id");
	json_builder_add_int_value(b, managed_id);
	json_builder_set_member_name(b, "title_id");
	json_builder_add_int_value(b, title->id);
	json_builder_set_member_name(b, "name");
	json_builder_add_string_value(b, title->title != NULL ? title->title : "");
	json_builder_set_member_name(b, "year");
	if (title->year > 0)
		json_builder_add_int_value(b, title->year);
	else
		json_builder_add_null_value(b);
	json_builder_set_member_name(b, "added");
	json_builder_add_boolean_value(b, added);
	json_builder_set_member_name(b, "page");
	json_builder_add_string_value(b, page);
	json_builder_end_object(b);
	json_builder_end_object(b);
	axis_api_call_answer(call, json_builder_get_root(b));
}

/* What adding a book or an album failed with. */
static void
answer_stored_failure(
	AxisApiCall              *call,
	gboolean                  book,
	const AxisRequestPlaced  *placed,
	const GError             *error
){
	switch (error->domain == AXIS_REQUESTS_ERROR ? error->code : -1) {
	case AXIS_REQUESTS_ERROR_OFF:
		axis_api_call_error(call, 409, "module-off", "The Requests module is switched off. It holds the library "
			"folders and profiles that titles are added with.", NULL);
		return;
	case AXIS_REQUESTS_ERROR_KIND_OFF:
		axis_api_call_error(call, 409, "module-off", book ? "The Books module is switched off." :
			"The Music module is switched off.", NULL);
		return;
	case AXIS_REQUESTS_ERROR_INVALID:
		axis_api_call_error(call, 409, book ? "not-a-book" : "not-an-album", book ? "The stored title is not a book. "
			"Nothing was added." : "The stored title is not an album. Nothing was added.", "title_id");
		return;
	case AXIS_REQUESTS_ERROR_CLOSED:
		axis_api_call_error(call, 409, "closed", "An administrator closed this title to requests. Nothing was added.",
			NULL);
		return;
	case AXIS_REQUESTS_ERROR_SAME_BOOK:
		axis_api_call_error_id(call, 409, "looks-alike", "It looks like the same book as another that Books has, or "
			"that is asked for: id is that one's stored title. A person decides that on Axis's pages. Nothing was "
			"added.", placed->alike_title_id);
		return;
	case AXIS_REQUESTS_ERROR_PLACEMENT:
		axis_api_call_error(call, 409, "needs-placement", book ? "Set a library folder and a format profile for "
			"requested books first (Media, Requests, Defaults)." : "Set a Music folder and a format profile for "
			"albums added through the API first (Media, Requests, Defaults).", NULL);
		return;
	case AXIS_REQUESTS_ERROR_NOT_ADMITTED:
		/* Answered by admit(). */
		return;
	default:
		axis_api_call_did_not_say(call);
		axis_api_call_busy(call, error);
		return;
	}
}

/* Whether Axis has the book or the album of the stored title already. */
static gboolean
manages_stored(
	const AxisApiEngine  *engine,
	gboolean              book,
	gint64                title_id,
	gboolean             *managed,
	GError              **error
){
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, title_id);
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[] = { id };

	if (!axis_db_pool_exec(engine->pool, book ? "SELECT 1 FROM book WHERE title_id = $1::bigint" :
	        "SELECT 1 FROM music_album WHERE title_id = $1::bigint", 1, params, &result, error))
		return FALSE;
	*managed = axis_db_result_get_n_rows(result) > 0;
	return TRUE;
}

static void
add_stored(
	AxisApiCall *call,
	gboolean     book
){
	const AxisApiEngine *engine = axis_api_call_engine(call);
	gint64 title_id = axis_api_call_integer(call, "title_id", 0);
	g_autofree gchar *target = g_strdup_printf("%s title:%" G_GINT64_FORMAT, book ? "book" : "album", title_id);
	g_autofree gchar *actor = NULL;
	g_autoptr(AxisMetaTitle) title = NULL;
	g_autoptr(GError) error = NULL;
	g_auto(AxisRequestPlaced) placed = { 0 };
	gboolean managed = FALSE;
	gboolean ok;

	axis_api_call_set_target(call, target);
	actor = actor_of(call);
	if (actor == NULL)
		return;
	if (engine->requests == NULL || engine->meta == NULL) {
		axis_api_call_busy(call, NULL);
		return;
	}
	title = axis_api_title_load(call, title_id);
	if (title == NULL)
		return;
	if (title->kind != (book ? AXIS_META_KIND_BOOK : AXIS_META_KIND_ALBUM)) {
		axis_api_call_error(call, 409, book ? "not-a-book" : "not-an-album", book ? "The stored title is not a book. "
			"Nothing was added." : "The stored title is not an album. Nothing was added.", "title_id");
		return;
	}
	/* What may be added is asked first, so that a token with no room left
	 * costs nothing; a title Axis has needs no room, as add_movie's. */
	if (!manages_stored(engine, book, title_id, &managed, &error)) {
		axis_api_call_busy(call, error);
		return;
	}
	if (!managed && !axis_api_call_room(call, 1, 1, FALSE))
		return;
	if (book) {
		AxisRequestDecided decided;

		memset(&decided, 0, sizeof(decided));
		decided.kind = AXIS_REQUEST_BOOK;
		decided.title_id = title_id;
		decided.user = actor;
		decided.admit = admit;
		decided.admit_data = call;
		ok = axis_requests_add_decided(engine->requests, &decided, &placed, &error);
	} else {
		ok = axis_requests_add_album_decided(engine->requests, title_id, actor, admit, call, &placed, &error);
	}
	if (!ok) {
		answer_stored_failure(call, book, &placed, error);
	} else if (placed.problem != NULL) {
		/* A module's sentence may name the title: the log has it, and the
		 * answer is Axis's own. */
		g_message("API: %s could not be added: %s", target, placed.problem);
		axis_api_call_error(call, 409, "refused", book ? "The Books module refused to add the book. Axis's log says "
			"why." : "The Music module refused to add the album. Axis's log says why.", NULL);
	} else {
		axis_api_call_did(call, placed.added ? 1 : 0, placed.searches);
		answer_stored(call, book ? "book" : "album", book ? "/books/" : "/music/albums/", placed.managed_id, title,
			placed.added);
	}
}

void
axis_api_op_add_book(AxisApiCall *call)
{
	add_stored(call, TRUE);
}

void
axis_api_op_add_album(AxisApiCall *call)
{
	add_stored(call, FALSE);
}
