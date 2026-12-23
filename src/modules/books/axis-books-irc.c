/*
 * axis-books-irc.c - the IRC source of Books: its settings and certificates,
 * what waits for a visit and what is left of one, its searches and the lists
 * that are kept, and its requests for files (see axis-books-irc.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Everything here is in the database; the connection is
 * axis-books-irc-visit.c's.
 */

#include "modules/books/axis-books-irc.h"

#include <json-glib/json-glib.h>
#include <string.h>

#include "irc/axis-irc-text.h"
#include "jobs/axis-job-lifecycle.h"
#include "modules/books/axis-books-calibre.h"
#include "modules/books/axis-books-irc-words.h"

/* A time column as microseconds since 1970; none, and "infinity", as 0. */
#define US(column) \
	"CASE WHEN isfinite(" column ") THEN (extract(epoch FROM " column ") * 1000000)::bigint ELSE 0 END"

/* The start of this UTC day. */
#define TODAY "(date_trunc('day', now() AT TIME ZONE 'UTC') AT TIME ZONE 'UTC')"

/* Whether the book @b has what a search is for, or will have it: a file, a
 * hand-over, a place in a Calibre library that Axis reads, or an open grab. */
#define HAS_IT(b) \
	"(EXISTS (SELECT 1 FROM book_grab g WHERE g.book_id = " b ".id AND g.closed_at IS NULL)" \
	" OR EXISTS (SELECT 1 FROM book_file bf JOIN library_file lf ON lf.id = bf.file_id WHERE bf.book_id = " b ".id" \
	"  AND lf.state = 'present')" \
	" OR EXISTS (SELECT 1 FROM book_handover h WHERE h.book_id = " b ".id AND h.state IN ('handed', 'not_taken', 'taken'))" \
	" OR " AXIS_BOOKS_IN_CALIBRE_SQL(b) ")"

/* The seconds of a constant, in SQL. */
#define SECONDS(n) G_STRINGIFY(n) " * interval '1 second'"

static gchar *
int_text(gint64 value)
{
	return g_strdup_printf("%" G_GINT64_FORMAT, value);
}

static gint64
row_int(
	AxisDbResult *result,
	guint         row,
	guint         column,
	gint64        fallback
){
	gint64 value = fallback;

	if (axis_db_result_get_text(result, row, column) == NULL)
		return fallback;
	(void)axis_db_result_get_int64(result, row, column, &value);
	return value;
}

static gboolean
row_true(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	gboolean value = FALSE;

	axis_db_result_get_boolean(result, row, column, &value);
	return value;
}

static gboolean
fail(
	GError         **error,
	AxisBooksError   code,
	const gchar     *format,
	...
) G_GNUC_PRINTF(3, 4);

static gboolean
fail(
	GError         **error,
	AxisBooksError   code,
	const gchar     *format,
	...
){
	g_autofree gchar *text = NULL;
	va_list args;

	va_start(args, format);
	text = g_strdup_vprintf(format, args);
	va_end(args);
	g_set_error_literal(error, AXIS_BOOKS_ERROR, code, text);
	return FALSE;
}

/* "14:05 UTC", for a sentence about today. */
static gchar *
clock_text(void)
{
	g_autoptr(GDateTime) now = g_date_time_new_now_utc();

	return g_date_time_format(now, "%H:%M UTC");
}

/* ── The visit in hand ──────────────────────────────────────────── */

struct _AxisBooksIrcMemory
{
	GMutex              settling;	/* held while a visit begins or ends, and while the minute's look settles */
	GMutex              refusing;	/* held while the stop that waits below is written */
	GMutex              lock;	/* the members below */
	gboolean            running;
	gint64              connects_us;
	gint64              joined_us;
	gchar              *nick;
	gchar              *refusal;	/* nullable: Axis was put out, and the database does not say so yet */
	AxisBooksIrcTuning  tuning;
};

struct _AxisBooksIrcMemory *
axis_books_irc_memory_new(void)
{
	struct _AxisBooksIrcMemory *memory = g_new0(struct _AxisBooksIrcMemory, 1);

	g_mutex_init(&memory->settling);
	g_mutex_init(&memory->refusing);
	g_mutex_init(&memory->lock);
	return memory;
}

void
axis_books_irc_memory_free(struct _AxisBooksIrcMemory *memory)
{
	if (memory == NULL)
		return;
	g_mutex_clear(&memory->settling);
	g_mutex_clear(&memory->refusing);
	g_mutex_clear(&memory->lock);
	g_free(memory->nick);
	g_free(memory->refusal);
	g_free(memory);
}

static void
remember(
	AxisBooks   *books,
	gboolean     running,
	const gchar *nick
){
	struct _AxisBooksIrcMemory *memory = books->sources->irc;

	g_mutex_lock(&memory->lock);
	memory->running = running;
	memory->connects_us = 0;
	if (nick == NULL)
		memory->joined_us = 0;
	else if (memory->joined_us == 0)
		memory->joined_us = g_get_real_time();
	g_free(memory->nick);
	memory->nick = g_strdup(nick);
	g_mutex_unlock(&memory->lock);
}

void
axis_books_irc_visit_info(
	AxisBooks              *books,
	AxisBooksIrcVisitInfo  *info
){
	struct _AxisBooksIrcMemory *memory = books->sources->irc;

	g_mutex_lock(&memory->lock);
	info->running = memory->running;
	info->connects_us = memory->connects_us;
	info->joined_us = memory->joined_us;
	info->nick = g_strdup(memory->nick);
	g_mutex_unlock(&memory->lock);
}

void
axis_books_irc_visit_info_clear(AxisBooksIrcVisitInfo *info)
{
	g_free(info->nick);
	memset(info, 0, sizeof(*info));
}

void
axis_books_irc_set_tuning(
	AxisBooks                 *books,
	const AxisBooksIrcTuning  *tuning
){
	g_mutex_lock(&books->sources->irc->lock);
	books->sources->irc->tuning = *tuning;
	g_mutex_unlock(&books->sources->irc->lock);
}

void
axis_books_irc_get_tuning(
	AxisBooks          *books,
	AxisBooksIrcTuning *tuning
){
	static const AxisBooksIrcTuning own = {
		500,		/* tick */
		5000,		/* look */
		2000,		/* line */
		60000,		/* turn */
		60000,		/* welcome */
		10000,		/* motd */
		60000,		/* join */
		10000,		/* first */
		600000,		/* quiet */
		120000,		/* again */
		600000,		/* list */
		600000,		/* silent */
		7200000,	/* held */
		300000,		/* names */
		240000,		/* ping */
		60000,		/* pong */
		900000,		/* steady */
		60000,		/* reach */
		120000,		/* idle */
		3600000,	/* file */
		AXIS_BOOKS_IRC_APART_S * 1000	/* apart */
	};
	const guint *from = (const guint *)&own;
	guint *to = (guint *)tuning;
	guint i;

	g_mutex_lock(&books->sources->irc->lock);
	*tuning = books->sources->irc->tuning;
	g_mutex_unlock(&books->sources->irc->lock);
	for (i = 0; i < sizeof(own) / sizeof(guint); i++) {
		if (to[i] == 0)
			to[i] = from[i];
	}
}

/* ── The source ─────────────────────────────────────────────────── */

static void
certificate_free(AxisBooksIrcCertificate *certificate)
{
	if (certificate == NULL)
		return;
	g_free(certificate->sha256);
	g_free(certificate->address);
	g_free(certificate->subject);
	g_free(certificate->trusted_by);
	g_free(certificate);
}

void
axis_books_irc_free(AxisBooksIrc *irc)
{
	if (irc == NULL)
		return;
	axis_books_source_free(irc->source);
	g_free(irc->network);
	g_free(irc->host);
	g_free(irc->channel);
	g_free(irc->search_bot);
	g_free(irc->list_bot);
	g_free(irc->nickname);
	g_free(irc->topic);
	g_free(irc->said);
	g_free(irc->said_by);
	g_free(irc->offered_by);
	g_clear_pointer(&irc->trusted, g_ptr_array_unref);
	certificate_free(irc->unknown);
	g_free(irc);
}

static gboolean
load_certificates(
	AxisBooks     *books,
	AxisBooksIrc  *irc,
	const gchar   *id,
	GError       **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	const gchar *params[1] = { id };
	guint i;

	irc->trusted = g_ptr_array_new_with_free_func((GDestroyNotify)certificate_free);
	if (!axis_db_pool_exec(books->pool, "SELECT id, sha256, address, subject, " US("ends_at") ", " US("met_at") ","
	        " trusted_by, " US("trusted_at") " FROM book_irc_certificate WHERE source_id = $1::bigint ORDER BY met_at DESC,"
	        " id DESC", 1, params, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		AxisBooksIrcCertificate *one = g_new0(AxisBooksIrcCertificate, 1);

		one->id = row_int(rows, i, 0, 0);
		one->sha256 = g_strdup(axis_db_result_get_text(rows, i, 1));
		one->address = g_strdup(axis_db_result_get_text(rows, i, 2));
		one->subject = g_strdup(axis_db_result_get_text(rows, i, 3));
		one->ends_us = row_int(rows, i, 4, 0);
		one->met_us = row_int(rows, i, 5, 0);
		one->trusted_by = g_strdup(axis_db_result_get_text(rows, i, 6));
		one->trusted_us = row_int(rows, i, 7, 0);
		if (one->trusted_us > 0) {
			g_ptr_array_add(irc->trusted, one);
		} else {
			certificate_free(irc->unknown);
			irc->unknown = one;
		}
	}
	return TRUE;
}

gboolean
axis_books_irc_load(
	AxisBooks     *books,
	AxisBooksIrc **irc_out,
	GError       **error
){
	g_autoptr(AxisBooksIrc) irc = g_new0(AxisBooksIrc, 1);
	g_autoptr(GPtrArray) sources = NULL;
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = NULL;
	const gchar *params[1];
	const gchar *text;

	*irc_out = NULL;
	if (!axis_books_source_load(books, "s.kind = 'irc'", NULL, &sources, error))
		return FALSE;
	/* (The migration writes both rows, and nothing removes them.) */
	if (sources->len == 0)
		return fail(error, AXIS_BOOKS_ERROR_NOT_FOUND, "the IRC source is not in the database");
	irc->source = g_ptr_array_index(sources, 0);
	sources->pdata[0] = NULL;
	id = int_text(irc->source->id);
	params[0] = id;
	if (!axis_db_pool_exec(books->pool, "SELECT channel, search_bot, list_bot, failures, " US("failing_since") ", refusals,"
	        " silent, " US("joined_at") ", topic, said, said_by, " US("said_at") ", offered_by, " US("offered_at") ", "
	        US("connected_at") ", saves FROM book_irc WHERE source_id = $1::bigint", 1, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0)
		return fail(error, AXIS_BOOKS_ERROR_NOT_FOUND, "the IRC source has no settings in the database");
	irc->network_set = irc->source->host != NULL;
	irc->network = g_strdup(irc->network_set ? irc->source->host : AXIS_BOOKS_IRC_NETWORK);
	text = strrchr(irc->network, ':');
	irc->host = text != NULL ? g_strndup(irc->network, (gsize)(text - irc->network)) : g_strdup(irc->network);
	irc->port = text != NULL ? (guint16)g_ascii_strtoull(text + 1, NULL, 10) : 0;
	text = axis_db_result_get_text(row, 0, 0);
	irc->channel_set = text != NULL;
	irc->channel = g_strdup(text != NULL ? text : AXIS_BOOKS_IRC_CHANNEL);
	text = axis_db_result_get_text(row, 0, 1);
	irc->search_bot_set = text != NULL;
	irc->search_bot = g_strdup(text != NULL ? text : AXIS_BOOKS_IRC_SEARCH_BOT);
	irc->list_bot = g_strdup(axis_db_result_get_text(row, 0, 2));
	irc->nickname = g_strdup(irc->source->nickname);
	irc->failures = (gint)row_int(row, 0, 3, 0);
	irc->failing_us = row_int(row, 0, 4, 0);
	irc->refusals = (gint)row_int(row, 0, 5, 0);
	irc->silent = (gint)row_int(row, 0, 6, 0);
	irc->joined_us = row_int(row, 0, 7, 0);
	irc->topic = g_strdup(axis_db_result_get_text(row, 0, 8));
	irc->said = g_strdup(axis_db_result_get_text(row, 0, 9));
	irc->said_by = g_strdup(axis_db_result_get_text(row, 0, 10));
	irc->said_us = row_int(row, 0, 11, 0);
	irc->offered_by = g_strdup(axis_db_result_get_text(row, 0, 12));
	irc->offered_us = row_int(row, 0, 13, 0);
	irc->connected_us = row_int(row, 0, 14, 0);
	irc->saves = (gint)row_int(row, 0, 15, 0);
	if (!load_certificates(books, irc, id, error))
		return FALSE;
	*irc_out = g_steal_pointer(&irc);
	return TRUE;
}

/* ── What an administrator sets ─────────────────────────────────── */

static gchar *
typed(const gchar *text)
{
	return g_strstrip(g_strdup(text != NULL ? text : ""));
}

static gboolean
nickname_valid(const gchar *nick)
{
	gsize n = strlen(nick);
	gsize i;

	if (n < 3 || n > 24 || !g_ascii_isalpha(nick[0]))
		return FALSE;
	for (i = 1; i < n; i++) {
		if (!g_ascii_isalnum(nick[i]) && nick[i] != '-' && nick[i] != '_')
			return FALSE;
	}
	return TRUE;
}

/* "irc.example.org:6697" of what was typed; %NULL when it is no network. */
static gchar *
network_clean(const gchar *text)
{
	g_autofree gchar *clean = axis_def_source_host_clean(text, NULL);

	if (clean == NULL || strchr(clean, ':') != NULL)
		return g_steal_pointer(&clean);
	/* (The port that the reader of a site's host leaves out is one here.) */
	return g_strconcat(clean, g_str_has_suffix(text, ":443") ? ":443" : ":6697", NULL);
}

/* "#shelf" of what was typed; %NULL when it is no channel. */
static gchar *
channel_clean(const gchar *text)
{
	g_autofree gchar *channel = text[0] == '#' ? g_strdup(text) : g_strconcat("#", text, NULL);
	const gchar *p;

	if (!g_utf8_validate(channel, -1, NULL) || g_utf8_strlen(channel, -1) < 2 || g_utf8_strlen(channel, -1) > 50)
		return NULL;
	for (p = channel; *p != '\0'; p = g_utf8_next_char(p)) {
		if (*p == ' ' || *p == ',' || *p == ':' || axis_irc_char_hidden(g_utf8_get_char(p)))
			return NULL;
	}
	return g_steal_pointer(&channel);
}

/* What the page showed, and what is set: none of what the code names. */
static const gchar *
unless_default(
	const gchar *value,
	const gchar *own
){
	return value != NULL && g_ascii_strcasecmp(value, own) != 0 ? value : NULL;
}

/* Whether another network ($7) ends the rest: not that of a refusal. */
#define ENDS_REST "$7::boolean AND rest_reason IS DISTINCT FROM 'refused'"

gboolean
axis_books_irc_set(
	AxisBooks                   *books,
	gint64                       revision,
	const AxisBooksIrcSettings  *settings,
	GError                     **error
){
	g_autoptr(AxisBooksIrc) irc = NULL;
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(AxisDbResult) saved = NULL;
	g_autofree gchar *nickname = typed(settings->nickname);
	g_autofree gchar *network_text = typed(settings->network);
	g_autofree gchar *channel_text = typed(settings->channel);
	g_autofree gchar *search_text = typed(settings->search_bot);
	g_autofree gchar *list_text = typed(settings->list_bot);
	g_autofree gchar *network = NULL;
	g_autofree gchar *channel = NULL;
	g_autofree gchar *id = NULL;
	g_autofree gchar *looked = int_text(revision);
	g_autofree gchar *saves = int_text(settings->saves);
	g_autofree gchar *searches = int_text(settings->searches_day);
	g_autofree gchar *files = int_text(settings->files_day);
	const gchar *search_bot = search_text[0] == '@' ? search_text + 1 : search_text;
	const gchar *list_bot = list_text[0] == '@' ? list_text + 1 : list_text;
	const gchar *params[10];
	gboolean other_network;
	gboolean other;
	AxisDbConn *conn;
	gboolean ok;

	if (!axis_books_irc_load(books, &irc, error))
		return FALSE;
	if (nickname[0] != '\0' && !nickname_valid(nickname))
		return fail(error, AXIS_BOOKS_ERROR_INVALID, "A nickname has 3 to 24 letters, digits, \"-\" and \"_\", and begins with "
			"a letter.");
	if (nickname[0] == '\0' && irc->source->enabled)
		return fail(error, AXIS_BOOKS_ERROR_INVALID, "IRC is switched on and needs a nickname. Switch it off first to take the "
			"nickname away.");
	if (network_text[0] != '\0') {
		network = network_clean(network_text);
		if (network == NULL)
			return fail(error, AXIS_BOOKS_ERROR_INVALID, "The network cannot be used: it is a host name, and a port when that "
				"is not 6697, such as irc.example.org:6697.");
	}
	if (channel_text[0] != '\0') {
		channel = channel_clean(channel_text);
		if (channel == NULL)
			return fail(error, AXIS_BOOKS_ERROR_INVALID, "The channel cannot be used: it is a name of at most 49 characters "
				"after its \"#\", without a space, a comma or a colon.");
	}
	if (search_bot[0] != '\0' && !axis_irc_nick_valid(search_bot, strlen(search_bot)))
		return fail(error, AXIS_BOOKS_ERROR_INVALID, "The search bot cannot be used: it is a nickname of at most 30 "
			"characters, such as search.");
	if (list_bot[0] != '\0' && !axis_irc_nick_valid(list_bot, strlen(list_bot)))
		return fail(error, AXIS_BOOKS_ERROR_INVALID, "The list bot cannot be used: it is a nickname of at most 30 characters, "
			"or empty.");
	if (settings->searches_day < 1 || settings->searches_day > AXIS_BOOKS_IRC_SEARCHES_DAY || settings->files_day < 1 ||
	    settings->files_day > AXIS_BOOKS_IRC_FILES_DAY)
		return fail(error, AXIS_BOOKS_ERROR_INVALID, "Set 1 to %d searches a day and 1 to %d files a day. Axis asks the channel "
			"for no more.", AXIS_BOOKS_IRC_SEARCHES_DAY, AXIS_BOOKS_IRC_FILES_DAY);
	other_network = g_ascii_strcasecmp(network != NULL ? network : AXIS_BOOKS_IRC_NETWORK, irc->network) != 0;
	other = other_network || g_ascii_strcasecmp(channel != NULL ? channel : AXIS_BOOKS_IRC_CHANNEL, irc->channel) != 0 ||
		g_ascii_strcasecmp(search_bot[0] != '\0' ? search_bot : AXIS_BOOKS_IRC_SEARCH_BOT, irc->search_bot) != 0;

	id = int_text(irc->source->id);
	params[0] = id;
	params[1] = looked;
	params[2] = unless_default(network, AXIS_BOOKS_IRC_NETWORK);
	params[3] = settings->searches_day < AXIS_BOOKS_IRC_SEARCHES_DAY ? searches : NULL;
	params[4] = settings->files_day < AXIS_BOOKS_IRC_FILES_DAY ? files : NULL;
	params[5] = other ? "true" : "false";
	params[6] = other_network ? "true" : "false";
	conn = axis_db_pool_acquire(books->pool, error);
	if (conn == NULL)
		return FALSE;
	/* A new network has done nothing yet: a rest ends, and its certificates are
	 * asked about anew.  But nothing here ends the stop after a kick, a ban or a
	 * refusal, another network neither: that is Try the connection alone. */
	ok = axis_db_conn_begin(conn, error) &&
		axis_db_conn_exec(conn, "UPDATE book_source SET host = $3, searches_day = $4::integer, fetches_day = $5::integer,"
			" revision = revision + CASE WHEN $6::boolean THEN 1 ELSE 0 END,"
			" rest_reason = CASE WHEN " ENDS_REST " THEN NULL ELSE rest_reason END,"
			" rest_until = CASE WHEN " ENDS_REST " THEN NULL ELSE rest_until END,"
			" refusal = CASE WHEN " ENDS_REST " THEN NULL ELSE refusal END,"
			" refused_at = CASE WHEN " ENDS_REST " THEN NULL ELSE refused_at END, updated_at = now()"
			" WHERE id = $1::bigint AND revision = $2::integer RETURNING id", 7, params, &row, error);
	if (ok && axis_db_result_get_n_rows(row) == 0)
		ok = fail(error, AXIS_BOOKS_ERROR_REFUSED, "IRC was changed since you opened this page: it has another network, "
			"channel or search bot. Look at its card again, and then try again.");
	params[1] = nickname[0] != '\0' ? nickname : NULL;
	params[2] = unless_default(channel, AXIS_BOOKS_IRC_CHANNEL);
	params[3] = search_bot[0] != '\0' ? unless_default(search_bot, AXIS_BOOKS_IRC_SEARCH_BOT) : NULL;
	params[4] = list_bot[0] != '\0' ? list_bot : NULL;
	params[7] = saves;
	/* (The source's row is held: of two who save at once, the second meets what
	 * the first has saved.) */
	ok = ok && axis_db_conn_exec(conn, "UPDATE book_irc SET nickname = $2, channel = $3, search_bot = $4, list_bot = $5,"
		" saves = saves + 1, not_let_in = CASE WHEN $6::boolean THEN 0 ELSE not_let_in END,"
		" silent = CASE WHEN $6::boolean THEN 0 ELSE silent END,"
		" refusals = CASE WHEN $7::boolean THEN 0 ELSE refusals END,"
		" failures = CASE WHEN $7::boolean THEN 0 ELSE failures END,"
		" failing_since = CASE WHEN $7::boolean THEN NULL ELSE failing_since END,"
		" joined_at = CASE WHEN $6::boolean THEN NULL ELSE joined_at END,"
		" topic = CASE WHEN $6::boolean THEN NULL ELSE topic END,"
		" offered_by = CASE WHEN $6::boolean OR lower(offered_by) = lower($5::text) THEN NULL ELSE offered_by END,"
		" offered_at = CASE WHEN $6::boolean OR lower(offered_by) = lower($5::text) THEN NULL ELSE offered_at END"
		" WHERE source_id = $1::bigint AND ($8::integer = 0 OR saves = $8::integer) RETURNING saves", 8, params, &saved, error);
	if (ok && axis_db_result_get_n_rows(saved) == 0)
		ok = fail(error, AXIS_BOOKS_ERROR_REFUSED, "IRC was changed since you opened this page: somebody saved its settings. Look "
			"at what they are now, and then try again.");
	/* The lists that were kept are of another channel, and so are the releases
	 * that were read from them. */
	if (other)
		ok = ok && axis_db_conn_exec(conn, "UPDATE book_irc_search SET list = NULL WHERE source_id = $1::bigint"
				" AND list IS NOT NULL", 1, params, NULL, error) &&
			axis_db_conn_exec(conn, "DELETE FROM book_source_release WHERE source_id = $1::bigint", 1, params, NULL, error);
	if (other_network)
		ok = ok && axis_db_conn_exec(conn, "DELETE FROM book_irc_certificate WHERE source_id = $1::bigint", 1, params, NULL,
			error);
	ok = ok && axis_db_conn_commit(conn, error);
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(books->pool, conn);
	return ok;
}

gboolean
axis_books_irc_call(
	AxisDbConn  *conn,
	gboolean     try_only,
	GError     **error
){
	g_autoptr(JsonObject) payload = json_object_new();
	AxisJobSpec spec;

	if (try_only)
		json_object_set_boolean_member(payload, "try", TRUE);
	memset(&spec, 0, sizeof(spec));
	spec.kind = AXIS_BOOKS_IRC_KIND;
	spec.queue = AXIS_BOOKS_IRC_QUEUE;
	spec.payload = payload;
	spec.dedupe_key = AXIS_BOOKS_IRC_KEY;
	spec.max_attempts = AXIS_BOOKS_IRC_MAX_ATTEMPTS;
	return axis_job_enqueue(conn, &spec, NULL, NULL, error);
}

/* ── Put out ────────────────────────────────────────────────────── */

/* Writes the stop that is kept in memory, if there is one: *@put_out
 * (nullable) what it says then.  It is of whatever the source is now: another
 * network, channel or search bot since does not undo that Axis was put out.
 * With %FALSE it is kept, and nobody goes to the network before it is
 * written. */
static gboolean
write_refusal(
	AxisBooks  *books,
	gchar     **put_out,
	GError    **error
){
	struct _AxisBooksIrcMemory *memory = books->sources->irc;
	g_autofree gchar *text = NULL;
	const gchar *params[1];
	gboolean ok = TRUE;

	g_mutex_lock(&memory->refusing);
	g_mutex_lock(&memory->lock);
	text = g_strdup(memory->refusal);
	g_mutex_unlock(&memory->lock);
	if (text != NULL) {
		params[0] = text;
		ok = axis_db_pool_exec(books->pool, "UPDATE book_source SET rest_reason = 'refused', rest_until = 'infinity', refusal = $1,"
			" refused_at = now(), updated_at = now() WHERE kind = 'irc' AND rest_reason IS DISTINCT FROM 'refused'", 1, params, NULL,
			error);
		if (ok) {
			g_mutex_lock(&memory->lock);
			g_clear_pointer(&memory->refusal, g_free);
			g_mutex_unlock(&memory->lock);
		}
	}
	g_mutex_unlock(&memory->refusing);
	if (ok && put_out != NULL)
		*put_out = g_steal_pointer(&text);
	return ok;
}

/* Axis was put out, or is not let in: the source stops until a person acts. */
static gboolean
refuse(
	AxisBooks    *books,
	const gchar  *text,
	GError      **error
){
	struct _AxisBooksIrcMemory *memory = books->sources->irc;
	gchar *said = axis_download_text_clean(text, 500);

	g_mutex_lock(&memory->lock);
	g_free(memory->refusal);
	memory->refusal = said != NULL ? said : g_strdup("IRC refused Axis.");
	g_mutex_unlock(&memory->lock);
	return write_refusal(books, NULL, error);
}

/* Queues the visit in a statement of its own. */
static gboolean
call_now(
	AxisBooks  *books,
	gboolean    try_only,
	GError    **error
){
	AxisDbConn *conn = axis_db_pool_acquire(books->pool, error);
	gboolean ok = conn != NULL && axis_books_irc_call(conn, try_only, error);

	if (conn != NULL)
		axis_db_pool_release(books->pool, conn);
	return ok;
}

gboolean
axis_books_irc_trust(
	AxisBooks    *books,
	const gchar  *sha256,
	const gchar  *user,
	GError      **error
){
	g_autoptr(AxisDbResult) source = NULL;
	g_autoptr(AxisDbResult) n = NULL;
	g_autoptr(AxisDbResult) row = NULL;
	const gchar *params[3];
	AxisDbConn *conn = axis_db_pool_acquire(books->pool, error);
	gboolean ok;

	if (conn == NULL)
		return FALSE;
	params[1] = sha256 != NULL ? sha256 : "";
	params[2] = user != NULL && user[0] != '\0' ? user : "an administrator";
	/* (The source's row is held, so that two at once are not a seventeenth.) */
	ok = axis_db_conn_begin(conn, error) &&
		axis_db_conn_exec(conn, "SELECT id FROM book_source WHERE kind = 'irc' FOR UPDATE", 0, NULL, &source, error);
	if (ok && axis_db_result_get_n_rows(source) == 0)
		ok = fail(error, AXIS_BOOKS_ERROR_NOT_FOUND, "the IRC source is not in the database");
	if (ok) {
		params[0] = axis_db_result_get_text(source, 0, 0);
		ok = axis_db_conn_exec(conn, "SELECT count(*) FROM book_irc_certificate WHERE source_id = $1::bigint"
			" AND trusted_at IS NOT NULL", 1, params, &n, error);
	}
	if (ok && row_int(n, 0, 0, 0) >= AXIS_BOOKS_IRC_MAX_TRUSTED)
		ok = fail(error, AXIS_BOOKS_ERROR_REFUSED, "%d servers are trusted already. Remove one first.",
			AXIS_BOOKS_IRC_MAX_TRUSTED);
	/* The one that the person saw, and no other that Axis has met since. */
	ok = ok && axis_db_conn_exec(conn, "UPDATE book_irc_certificate SET trusted_by = left($3, 200), trusted_at = now()"
		" WHERE source_id = $1::bigint AND sha256 = $2 AND trusted_at IS NULL RETURNING id", 3, params, &row, error);
	if (ok && axis_db_result_get_n_rows(row) == 0)
		ok = fail(error, AXIS_BOOKS_ERROR_REFUSED, "That is not the server that Axis asks about now. Look at what the page "
			"shows, and decide again.");
	ok = ok && axis_db_conn_exec(conn, "UPDATE book_source SET rest_reason = NULL, rest_until = NULL, refusal = NULL,"
			" refused_at = NULL, updated_at = now() WHERE id = $1::bigint AND rest_reason = 'certificate'", 1, params, NULL,
			error) &&
		axis_db_conn_commit(conn, error);
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(books->pool, conn);
	/* (What waits goes on within the minute: the look asks whether something does.) */
	return ok;
}

gboolean
axis_books_irc_untrust(
	AxisBooks  *books,
	gint64      id,
	GError    **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *text = int_text(id);
	const gchar *params[1] = { text };

	if (!axis_db_pool_exec(books->pool, "DELETE FROM book_irc_certificate WHERE id = $1::bigint AND trusted_at IS NOT NULL"
	        " RETURNING id", 1, params, &row, error))
		return FALSE;
	return axis_db_result_get_n_rows(row) > 0 || fail(error, AXIS_BOOKS_ERROR_NOT_FOUND, "that server is not trusted any "
		"more");
}

gboolean
axis_books_irc_try(
	AxisBooks  *books,
	GError    **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *put_out = NULL;
	AxisDbConn *conn;
	gboolean ok;

	/* (A stop that no page has shown yet is not one that a person ends.) */
	if (!write_refusal(books, &put_out, error))
		return FALSE;
	if (put_out != NULL)
		return fail(error, AXIS_BOOKS_ERROR_REFUSED, "IRC has stopped since you opened this page. %s Look at its card, and then "
			"decide again.", put_out);
	conn = axis_db_pool_acquire(books->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, error) &&
		axis_db_conn_exec(conn, "UPDATE book_source SET rest_reason = NULL, rest_until = NULL, updated_at = now()"
			" WHERE kind = 'irc' AND enabled RETURNING id", 0, NULL, &row, error);
	if (ok && axis_db_result_get_n_rows(row) == 0)
		ok = fail(error, AXIS_BOOKS_ERROR_REFUSED, "IRC is switched off. Switch it on first.");
	ok = ok && axis_db_conn_exec(conn, "UPDATE book_irc SET failures = 0, failing_since = NULL, refusals = 0, silent = 0,"
			" not_let_in = 0", 0, NULL, NULL, error) &&
		axis_books_irc_call(conn, TRUE, error) && axis_db_conn_commit(conn, error);
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(books->pool, conn);
	return ok;
}

/* ── What a visit meets ─────────────────────────────────────────── */

/* One statement about the source, with $1 its id, @a and @b. */
static gboolean
note(
	AxisBooks           *books,
	const AxisBooksIrc  *irc,
	const gchar         *sql,
	guint                n,
	const gchar         *a,
	const gchar         *b,
	GError             **error
){
	g_autofree gchar *id = int_text(irc->source->id);
	const gchar *params[3];

	params[0] = id;
	params[1] = a;
	params[2] = b;
	return axis_db_pool_exec(books->pool, sql, n, params, NULL, error);
}

gboolean
axis_books_irc_rest(
	AxisBooks           *books,
	const AxisBooksIrc  *irc,
	const gchar         *reason,
	gint64               rest_s,
	const gchar         *text,
	GError             **error
){
	AxisBooksSourceFault fault;
	gboolean ok;

	if (strcmp(reason, "refused") == 0)
		return refuse(books, text, error);
	memset(&fault, 0, sizeof(fault));
	fault.reason = reason;
	fault.rest_s = rest_s;
	fault.text = g_strdup(text);
	/* (Never in place of a longer one, and not for a network it no longer has.) */
	ok = axis_books_source_note(books, irc->source, &fault, error);
	axis_books_source_fault_clear(&fault);
	return ok;
}

gboolean
axis_books_irc_note_failure(
	AxisBooks           *books,
	const AxisBooksIrc  *irc,
	gboolean             turned_away,
	const gchar         *text,
	GError             **error
){
	static const gint64 pauses[] = { 60, 120, 300, 600, 1800 };
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(irc->source->id);
	const gchar *params[2];
	gint64 failures;

	params[0] = id;
	params[1] = turned_away ? "1" : "0";
	/* (Since when: the first of those that no stay in the channel came
	 * between.) */
	if (!axis_db_pool_exec(books->pool, "UPDATE book_irc SET failures = failures + 1, refusals = refusals + $2::integer,"
	        " failing_since = CASE WHEN failing_since IS NULL OR joined_at > failing_since THEN now() ELSE failing_since END"
	        " WHERE source_id = $1::bigint RETURNING failures, refusals", 2, params, &row, error))
		return FALSE;
	failures = MAX(row_int(row, 0, 0, 1), 1);
	if (turned_away && row_int(row, 0, 1, 0) >= AXIS_BOOKS_IRC_MAX_REFUSALS)
		return axis_books_irc_rest(books, irc, "refused", 0, text, error);
	return axis_books_irc_rest(books, irc, "no_answer", turned_away ? pauses[G_N_ELEMENTS(pauses) - 1] :
		pauses[MIN(failures, (gint64)G_N_ELEMENTS(pauses)) - 1], text, error);
}

gboolean
axis_books_irc_note_not_let_in(
	AxisBooks           *books,
	const AxisBooksIrc  *irc,
	const gchar         *text,
	GError             **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(irc->source->id);
	const gchar *params[1] = { id };

	if (!axis_db_pool_exec(books->pool, "UPDATE book_irc SET not_let_in = not_let_in + 1 WHERE source_id = $1::bigint RETURNING"
	        " not_let_in", 1, params, &row, error))
		return FALSE;
	if (row_int(row, 0, 0, 0) >= AXIS_BOOKS_IRC_MAX_REFUSALS)
		return refuse(books, text, error);
	return axis_books_irc_rest(books, irc, "no_answer", AXIS_BOOKS_IRC_NOT_LET_IN_S, text, error);
}

gboolean
axis_books_irc_connect_take(
	AxisBooks           *books,
	const AxisBooksIrc  *irc,
	guint                apart_ms,
	gboolean            *mine,
	gint64              *wait_us,
	GError             **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(AxisDbResult) left = NULL;
	g_autofree gchar *id = int_text(irc->source->id);
	g_autofree gchar *revision = int_text(irc->source->revision);
	g_autofree gchar *apart = int_text(apart_ms);
	const gchar *params[3];

	*mine = FALSE;
	*wait_us = 0;
	params[0] = id;
	params[1] = revision;
	params[2] = apart;
	/* (A connection of the future is of a clock that was ahead: it counts as one
	 * of now.) */
	if (!axis_db_pool_exec(books->pool, "UPDATE book_irc SET connected_at = now() WHERE source_id = $1::bigint AND connected_at >"
	        " now()", 1, params, NULL, error) ||
	    !axis_db_pool_exec(books->pool, "UPDATE book_irc i SET connected_at = now() FROM book_source s WHERE i.source_id ="
	        " $1::bigint AND s.id = i.source_id AND s.enabled AND s.revision = $2::integer AND (s.rest_until IS NULL OR"
	        " s.rest_until <= now()) AND (i.connected_at IS NULL OR i.connected_at <= now() - $3::bigint * interval '1 millisecond')"
	        " RETURNING i.source_id", 3, params, &row, error))
		return FALSE;
	*mine = axis_db_result_get_n_rows(row) > 0;
	if (*mine)
		return TRUE;
	if (!axis_db_pool_exec(books->pool, "SELECT (extract(epoch FROM i.connected_at + $3::bigint * interval '1 millisecond' - now())"
	        " * 1000000)::bigint FROM book_irc i JOIN book_source s ON s.id = i.source_id WHERE s.id = $1::bigint AND s.enabled AND"
	        " s.revision = $2::integer AND (s.rest_until IS NULL OR s.rest_until <= now()) AND i.connected_at IS NOT NULL", 3, params,
	        &left, error))
		return FALSE;
	/* (None: the source is off, was changed, or rests.) */
	if (axis_db_result_get_n_rows(left) > 0)
		*wait_us = MAX(row_int(left, 0, 0, 0), 1);
	return TRUE;
}

gint64
axis_books_irc_stopped_at(const AxisBooksIrc *irc)
{
	return g_strcmp0(irc->source->rest_reason, "refused") == 0 ? irc->source->refused_us : 0;
}

gint64
axis_books_irc_connects_at(const AxisBooksIrc *irc)
{
	gint64 at = MIN(irc->connected_us, irc->source->now_us) + (gint64)AXIS_BOOKS_IRC_APART_S * G_USEC_PER_SEC;

	return irc->connected_us > 0 && at > irc->source->now_us ? at : 0;
}

gboolean
axis_books_irc_note_well(
	AxisBooks           *books,
	const AxisBooksIrc  *irc,
	gboolean             joined,
	GError             **error
){
	return note(books, irc, joined ? "UPDATE book_irc SET joined_at = now(), not_let_in = 0 WHERE source_id = $1::bigint" :
		"UPDATE book_irc SET failures = 0, failing_since = NULL WHERE source_id = $1::bigint", 1, NULL, NULL, error);
}

gboolean
axis_books_irc_note_welcome(
	AxisBooks           *books,
	const AxisBooksIrc  *irc,
	GError             **error
){
	return note(books, irc, "UPDATE book_irc SET refusals = 0 WHERE source_id = $1::bigint AND refusals > 0", 1, NULL, NULL,
		error);
}

/* A stranger's words as they are kept, of at most @max characters; %NULL for
 * none. */
static gchar *
words_kept(
	const gchar *text,
	guint        max
){
	g_autofree gchar *plain = axis_irc_text_plain(text);

	return axis_download_text_clean(plain, max);
}

gboolean
axis_books_irc_note_topic(
	AxisBooks           *books,
	const AxisBooksIrc  *irc,
	const gchar         *topic,
	GError             **error
){
	g_autofree gchar *kept = words_kept(topic, 400);

	return note(books, irc, "UPDATE book_irc SET topic = $2 WHERE source_id = $1::bigint", 2, kept, NULL, error);
}

gboolean
axis_books_irc_note_said(
	AxisBooks           *books,
	const AxisBooksIrc  *irc,
	const gchar         *by,
	const gchar         *said,
	GError             **error
){
	g_autofree gchar *kept = words_kept(said, 200);
	g_autofree gchar *who = words_kept(by, 60);

	if (kept == NULL)
		return TRUE;
	return note(books, irc, "UPDATE book_irc SET said = $2, said_by = $3, said_at = now() WHERE source_id = $1::bigint", 3,
		kept, who, error);
}

gboolean
axis_books_irc_note_renamed(
	AxisBooks           *books,
	const AxisBooksIrc  *irc,
	const gchar         *nick,
	GError             **error
){
	/* (No nickname: what is said of the source may be said beyond its card,
	 * and the card shows the nickname set.) */
	const gchar *text = "The network gave Axis another nickname: the one set here belongs to someone else there. Choose "
		"another one.";

	(void)nick;

	return note(books, irc, "UPDATE book_source SET refusal = $2, refused_at = now(), updated_at = now() WHERE id = $1::bigint"
		" AND rest_reason IS NULL", 2, text, NULL, error);
}

gboolean
axis_books_irc_note_offered(
	AxisBooks           *books,
	const AxisBooksIrc  *irc,
	const gchar         *by,
	GError             **error
){
	return note(books, irc, "UPDATE book_irc SET offered_by = $2, offered_at = now() WHERE source_id = $1::bigint", 2, by, NULL,
		error);
}

gboolean
axis_books_irc_note_certificate(
	AxisBooks                 *books,
	const AxisBooksIrc        *irc,
	const AxisOutboundServer  *server,
	GError                   **error
){
	g_autofree gchar *id = int_text(irc->source->id);
	g_autofree gchar *ends = server->ends_at != 0 ? int_text(server->ends_at) : NULL;
	g_autofree gchar *subject = axis_download_text_clean(server->subject, 200);
	g_autofree gchar *revision = int_text(irc->source->revision);
	g_autofree gchar *text = g_strdup_printf("The server at %s has a certificate that Axis does not know. Nothing was sent.",
		server->address);
	const gchar *params[6];
	AxisDbConn *conn = axis_db_pool_acquire(books->pool, error);
	gboolean ok;

	if (conn == NULL)
		return FALSE;
	params[0] = id;
	params[1] = server->sha256;
	params[2] = server->address;
	params[3] = subject;
	params[4] = ends;
	params[5] = revision;
	/* One is asked about at a time: the last one met. */
	ok = axis_db_conn_begin(conn, error) &&
		axis_db_conn_exec(conn, "DELETE FROM book_irc_certificate WHERE source_id = $1::bigint AND trusted_at IS NULL", 1,
			params, NULL, error) &&
		axis_db_conn_exec(conn, "INSERT INTO book_irc_certificate (source_id, sha256, address, subject, ends_at)"
			" SELECT s.id, $2::text, $3::text, $4::text, to_timestamp($5::bigint) FROM book_source s WHERE s.id = $1::bigint"
			" AND s.revision = $6::integer ON CONFLICT (source_id, sha256) DO NOTHING", 6, params, NULL, error) &&
		axis_db_conn_commit(conn, error);
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(books->pool, conn);
	return ok && axis_books_irc_rest(books, irc, "certificate", 0, text, error);
}

gboolean
axis_books_irc_note_met(
	AxisBooks                 *books,
	const AxisBooksIrc        *irc,
	const AxisOutboundServer  *server,
	GError                   **error
){
	return note(books, irc, "UPDATE book_irc_certificate SET address = $3, met_at = now() WHERE source_id = $1::bigint"
		" AND sha256 = $2 AND trusted_at IS NOT NULL", 3, server->sha256, server->address, error);
}

/* ── What is left, and what waits ───────────────────────────────── */

/* One line of the history of @search's book. */
static gboolean
tell_book(
	AxisDbConn   *conn,
	const gchar  *search_id,
	const gchar  *text,
	GError      **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *label = NULL;
	const gchar *params[1] = { search_id };

	if (!axis_db_conn_exec(conn, "SELECT b.id, b.title_id FROM book_irc_search q JOIN book b ON b.id = q.book_id"
	        " WHERE q.id = $1::bigint", 1, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0)
		return TRUE;
	label = axis_books_label_of(conn, row_int(row, 0, 1, 0), error);
	return label != NULL && axis_books_store_event(conn, row_int(row, 0, 0, 0), row_int(row, 0, 1, 0), label, "searched", text,
		NULL, 0, 0, error);
}

/* The searches that a visit left: they wait once more, or have failed. */
static gboolean
settle_left(
	AxisDbConn   *conn,
	const gchar  *id,
	GError      **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	const gchar *params[1] = { id };
	guint i;

	/* (That Axis was stopped, or the network lost, is held against no bot.) */
	if (!axis_db_conn_exec(conn, "UPDATE book_irc_request SET state = 'ended', outcome = 'lost', ended_at = now(),"
	        " message = 'The connection to the network ended before the file came.'"
	        " WHERE source_id = $1::bigint AND state <> 'ended'", 1, params, NULL, error) ||
	    !axis_db_conn_exec(conn, "UPDATE book_source_fetch SET state = 'queued', done_bytes = NULL, updated_at = now(),"
	        " message = 'The connection to the network ended before the file came. Axis asks once more.'"
	        " WHERE source_id = $1::bigint AND state = 'fetching'", 1, params, NULL, error) ||
	    /* (A search bot refuses a new search while it still offers an old
	     * list.) */
	    !axis_db_conn_exec(conn, "UPDATE book_irc_search SET state = CASE WHEN tries >= " G_STRINGIFY(AXIS_BOOKS_IRC_MAX_TRIES)
	        " THEN 'failed' ELSE 'waiting' END, ended_at = CASE WHEN tries >= " G_STRINGIFY(AXIS_BOOKS_IRC_MAX_TRIES)
	        " THEN now() END, not_before = now() + " SECONDS(AXIS_BOOKS_IRC_NOT_NOW_S) ","
	        " message = 'The connection to the network ended before the answer came.'"
	        " WHERE source_id = $1::bigint AND state = 'asked' RETURNING id, state", 1, params, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		if (g_strcmp0(axis_db_result_get_text(rows, i, 1), "failed") == 0 &&
		    !tell_book(conn, axis_db_result_get_text(rows, i, 0), "IRC was asked for it three times, and no answer came.",
		        error))
			return FALSE;
	}
	return TRUE;
}

/* The fetches of @which (a condition on f) fail: *@n how many. */
static gboolean
fail_fetches(
	AxisDbConn   *conn,
	const gchar  *id,
	const gchar  *revision,
	const gchar  *which,
	const gchar  *fault,
	const gchar  *text,
	guint        *n,
	GError      **error
){
	g_autofree gchar *sql = g_strconcat("UPDATE book_source_fetch f SET state = 'failed', fault = $3, counted = false,"
		" message = $4, finished_at = now(), updated_at = now() WHERE f.source_id = $1::bigint"
		" AND f.state IN ('queued', 'fetching') AND $2::integer > 0 AND (", which, ") RETURNING f.id", NULL);
	g_autofree gchar *said = axis_download_text_clean(text, AXIS_DOWNLOAD_MESSAGE_MAX_CHARS);
	g_autoptr(AxisDbResult) rows = NULL;
	const gchar *params[4];

	params[0] = id;
	params[1] = revision;
	params[2] = fault;
	params[3] = said;
	if (!axis_db_conn_exec(conn, sql, 4, params, &rows, error))
		return FALSE;
	*n += axis_db_result_get_n_rows(rows);
	return TRUE;
}

/* A fetch that no bot has a request of. */
#define IDLE_FETCH "f.state = 'queued' AND NOT EXISTS (SELECT 1 FROM book_irc_request r WHERE r.fetch_id = f.id" \
	" AND r.state <> 'ended')"

static gboolean
settle_fetches(
	AxisDbConn          *conn,
	const AxisBooksIrc  *irc,
	const gchar         *id,
	const gchar         *revision,
	guint               *n,
	GError             **error
){
	const AxisBooksSource *source = irc->source;
	g_autofree gchar *down = NULL;
	gint64 long_rest = source->now_us + (gint64)AXIS_BOOKS_IRC_LONG_REST_S * G_USEC_PER_SEC;

	if (!source->enabled)
		return fail_fetches(conn, id, revision, "true", "source", "IRC was switched off meanwhile.", n, error);
	if (!fail_fetches(conn, id, revision, "f.revision <> $2::integer", "source", "IRC was changed since it listed this release: it "
	        "has another network, channel or search bot. The next search asks it anew.", n, error))
		return FALSE;
	if (source->rest_reason != NULL && (source->rest_until_us == 0 || source->rest_until_us > long_rest)) {
		g_autofree gchar *why = NULL;
		gint64 until = 0;

		(void)axis_books_source_ready(source, TRUE, &why, &until);
		return fail_fetches(conn, id, revision, "true", "source", why != NULL ? why : "IRC rests.", n, error);
	}
	down = axis_books_source_interface_problem();
	if (down != NULL) {
		g_autofree gchar *why = g_strdup_printf("Nothing was sent to IRC: %s.", down);

		return fail_fetches(conn, id, revision, "true", "here", why, n, error);
	}
	/* (One that a bot holds was asked for: it needs no other request yet.) */
	if (source->fetches_today >= source->fetches_day) {
		g_autofree gchar *when = axis_books_source_when_text(source->day_ends_us);
		g_autofree gchar *why = g_strdup_printf("IRC has given its %u files of the day: it is asked again from %s.",
			source->fetches_day, when);

		if (!fail_fetches(conn, id, revision, IDLE_FETCH, "source", why, n, error))
			return FALSE;
	}
	return fail_fetches(conn, id, revision, "f.created_at < now() - " SECONDS(AXIS_BOOKS_IRC_FETCH_S) " AND " IDLE_FETCH,
		"source", "No bot of the channel gave the file within a day.", n, error);
}

/* Searches of @which (a condition on q) end. */
static gboolean
fail_searches(
	AxisDbConn   *conn,
	const gchar  *id,
	const gchar  *revision,
	const gchar  *which,
	const gchar  *text,
	GError      **error
){
	g_autofree gchar *sql = g_strconcat("UPDATE book_irc_search q SET state = 'failed', ended_at = now(), for_list = false,"
		" for_grab = false, message = $3 WHERE q.source_id = $1::bigint AND q.state IN ('waiting', 'asked')"
		" AND $2::integer > 0 AND (", which, ")", NULL);
	const gchar *params[3];

	params[0] = id;
	params[1] = revision;
	params[2] = text;
	return axis_db_conn_exec(conn, sql, 3, params, NULL, error);
}

/* Whether the book of a waiting search has no use for an answer. */
#define UNWANTED "q.state = 'waiting' AND (q.book_id IS NULL OR EXISTS (SELECT 1 FROM book b WHERE b.id = q.book_id" \
	" AND (" HAS_IT("b") " OR (NOT q.person AND NOT b.monitored))))"

static gboolean
settle_searches(
	AxisDbConn          *conn,
	const AxisBooksIrc  *irc,
	const gchar         *id,
	const gchar         *revision,
	GError             **error
){
	const AxisBooksSource *source = irc->source;

	if (!source->enabled)
		return fail_searches(conn, id, revision, "true", "IRC was switched off.", error);
	if (g_strcmp0(source->rest_reason, "refused") == 0) {
		/* (A book's search is read by those who are not administrators too.) */
		g_autofree gchar *said = axis_books_irc_refusal_plain(source->refusal);

		return fail_searches(conn, id, revision, "true", said != NULL ? said : "IRC refused Axis.", error);
	}
	/* (A question that is with the bot is worth its answer: other searches of
	 * the next 30 days use it.) */
	return fail_searches(conn, id, revision, "q.revision <> $2::integer", "IRC has another network, channel or search bot "
			"since.", error) &&
		fail_searches(conn, id, revision, UNWANTED, "The book was removed, or needs no search any more.", error);
}

gboolean
axis_books_irc_settle(
	AxisBooks           *books,
	const AxisBooksIrc  *irc,
	gboolean             left,
	GError             **error
){
	g_autofree gchar *id = int_text(irc->source->id);
	g_autofree gchar *revision = int_text(irc->source->revision);
	AxisDbConn *conn = axis_db_pool_acquire(books->pool, error);
	guint n = 0;
	gboolean ok;

	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, error) && (!left || settle_left(conn, id, error)) &&
		settle_fetches(conn, irc, id, revision, &n, error) && settle_searches(conn, irc, id, revision, error) &&
		axis_db_conn_commit(conn, error);
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(books->pool, conn);
	if (ok && n > 0) {
		g_message("books: %u file(s) that waited for IRC were given up", n);
		axis_books_source_poll(books);
	}
	return ok;
}

guint
axis_books_irc_scheduled_day(const AxisBooksSource *source)
{
	return source->searches_day / 2;
}

gboolean
axis_books_irc_wanted(
	AxisBooks           *books,
	const AxisBooksIrc  *irc,
	gboolean             begin,
	gboolean            *wanted,
	GError             **error
){
	const AxisBooksSource *source = irc->source;
	g_autofree gchar *id = int_text(source->id);
	g_autofree gchar *revision = int_text(source->revision);
	g_autofree gchar *down = NULL;
	g_autoptr(AxisDbResult) row = NULL;
	const gchar *params[2];
	gint64 scheduled;

	*wanted = FALSE;
	if (!source->enabled || source->nickname == NULL || source->rest_reason != NULL)
		return TRUE;
	down = axis_books_source_interface_problem();
	if (down != NULL)
		return TRUE;
	params[0] = id;
	params[1] = revision;
	if (!axis_db_pool_exec(books->pool, "SELECT EXISTS (SELECT 1 FROM book_source_fetch f WHERE f.source_id = $1::bigint"
	        "  AND f.revision = $2::integer AND f.state IN ('queued', 'fetching')),"
	        " count(*) FILTER (WHERE q.person), count(*) FILTER (WHERE NOT q.person),"
	        " coalesce(bool_or(NOT q.person AND q.created_at <= now() - " SECONDS(AXIS_BOOKS_IRC_SCHEDULED_S) "), false)"
	        " FROM book_irc_search q WHERE q.source_id = $1::bigint AND q.revision = $2::integer AND q.state = 'waiting'"
	        " AND q.not_before <= now()", 2, params, &row, error))
		return FALSE;
	scheduled = source->searches_today < axis_books_irc_scheduled_day(source) ? row_int(row, 0, 2, 0) : 0;
	*wanted = row_true(row, 0, 0) || (row_int(row, 0, 1, 0) > 0 && source->searches_today < source->searches_day) ||
		(scheduled > 0 && (!begin || scheduled >= AXIS_BOOKS_IRC_SCHEDULED || row_true(row, 0, 3)));
	return TRUE;
}

/* The book's searches that the row @id asked for: made, or tried again at the
 * next look, since one that runs has read IRC's part already. */
static gboolean
follow_answer(
	AxisDbConn   *conn,
	const gchar  *id,
	GError      **error
){
	g_autoptr(AxisDbResult) row = NULL;
	const gchar *params[3];
	gboolean list;
	gboolean grab;
	gint64 book_id;

	params[0] = id;
	if (!axis_db_conn_exec(conn, "SELECT coalesce(book_id, 0), for_list, for_grab FROM book_irc_search WHERE id = $1::bigint"
	        " AND state = 'listed' FOR UPDATE", 1, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0)
		return TRUE;
	book_id = row_int(row, 0, 0, 0);
	list = row_true(row, 0, 1);
	grab = row_true(row, 0, 2);
	if (book_id == 0)
		list = grab = FALSE;
	if (list) {
		gboolean made = FALSE;

		if (!axis_books_store_enqueue_search(conn, book_id, "list", NULL, &made, error))
			return FALSE;
		list = !made;
	}
	if (grab) {
		gboolean made = FALSE;

		if (!axis_books_store_enqueue_search(conn, book_id, "arrived", NULL, &made, error))
			return FALSE;
		grab = !made;
	}
	params[1] = list ? "true" : "false";
	params[2] = grab ? "true" : "false";
	return axis_db_conn_exec(conn, "UPDATE book_irc_search SET for_list = $2::boolean, for_grab = $3::boolean"
		" WHERE id = $1::bigint", 3, params, NULL, error);
}

gboolean
axis_books_irc_follow(
	AxisBooks  *books,
	GError    **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	AxisDbConn *conn;
	gboolean ok = TRUE;
	guint i;

	if (!axis_db_pool_exec(books->pool, "SELECT id FROM book_irc_search WHERE state = 'listed' AND (for_list OR for_grab)"
	        " AND ended_at > now() - interval '7 days' ORDER BY id LIMIT 100", 0, NULL, &rows, error))
		return FALSE;
	if (axis_db_result_get_n_rows(rows) == 0)
		return TRUE;
	conn = axis_db_pool_acquire(books->pool, error);
	if (conn == NULL)
		return FALSE;
	for (i = 0; ok && i < axis_db_result_get_n_rows(rows); i++)
		ok = axis_db_conn_begin(conn, error) && follow_answer(conn, axis_db_result_get_text(rows, i, 0), error) &&
			axis_db_conn_commit(conn, error);
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(books->pool, conn);
	return ok;
}

gboolean
axis_books_irc_look(
	AxisBooks  *books,
	GError    **error
){
	struct _AxisBooksIrcMemory *memory = books->sources->irc;
	g_autoptr(AxisBooksIrc) irc = NULL;
	AxisBooksIrcVisitInfo info;
	gboolean running;
	gboolean wanted = FALSE;
	gboolean ok;

	/* (No visit begins or ends while this settles, so that nothing a visit has
	 * in hand is taken for what one left.) */
	g_mutex_lock(&memory->settling);
	axis_books_irc_visit_info(books, &info);
	running = info.running;
	axis_books_irc_visit_info_clear(&info);
	ok = write_refusal(books, NULL, error) && axis_books_irc_load(books, &irc, error) &&
		(running || axis_books_irc_settle(books, irc, TRUE, error));
	g_mutex_unlock(&memory->settling);
	if (!ok || !axis_books_irc_follow(books, error))
		return FALSE;
	/* The lists that are old, and the rows that are. */
	if (!axis_db_pool_exec(books->pool, "UPDATE book_irc_search SET list = NULL WHERE list IS NOT NULL"
	        " AND ended_at < now() - " SECONDS(AXIS_BOOKS_IRC_KEEP_S), 0, NULL, NULL, error) ||
	    !axis_db_pool_exec(books->pool, "DELETE FROM book_irc_search WHERE ended_at < now() - " SECONDS(AXIS_BOOKS_IRC_ROWS_S),
	        0, NULL, NULL, error))
		return FALSE;
	/* The whole question of a visit's first step, so that a source that is off
	 * or rests gets no job a minute. */
	if (running || !axis_books_irc_wanted(books, irc, TRUE, &wanted, error))
		return running;
	return !wanted || call_now(books, FALSE, error);
}

gboolean
axis_books_irc_visit_begin(
	AxisBooks  *books,
	GError    **error
){
	struct _AxisBooksIrcMemory *memory = books->sources->irc;
	g_autoptr(AxisBooksIrc) irc = NULL;
	gboolean ok;

	g_mutex_lock(&memory->settling);
	ok = write_refusal(books, NULL, error) && axis_books_irc_load(books, &irc, error) &&
		axis_books_irc_settle(books, irc, TRUE, error);
	remember(books, ok, NULL);
	g_mutex_unlock(&memory->settling);
	return ok;
}

void
axis_books_irc_visit_waits(
	AxisBooks *books,
	gint64     connects_us
){
	struct _AxisBooksIrcMemory *memory = books->sources->irc;

	g_mutex_lock(&memory->lock);
	memory->connects_us = connects_us;
	g_mutex_unlock(&memory->lock);
}

void
axis_books_irc_visit_joined(
	AxisBooks   *books,
	const gchar *nick
){
	remember(books, TRUE, nick);
}

gboolean
axis_books_irc_visit_end(
	AxisBooks  *books,
	GError    **error
){
	struct _AxisBooksIrcMemory *memory = books->sources->irc;
	g_autoptr(AxisBooksIrc) irc = NULL;
	gboolean ok;

	g_mutex_lock(&memory->settling);
	ok = write_refusal(books, NULL, error) && axis_books_irc_load(books, &irc, error) &&
		axis_books_irc_settle(books, irc, TRUE, error);
	/* (Ended, whatever the database says: the next look settles then.) */
	remember(books, FALSE, NULL);
	g_mutex_unlock(&memory->settling);
	return ok;
}

/* ── A message to the channel ───────────────────────────────────── */

/* One message's turn, in @conn's transaction, with the source's row held: only
 * while the source is on, is what @irc was loaded as and does not rest; no
 * sooner than @turn_ms after the last one, whatever it was; and within the
 * day's number of its @kind ('search', 'fetch').  *@mine: it was taken, and
 * counted.  The transaction is committed when it was not, too: a turn that was
 * cut stays so. */
static gboolean
take_message(
	AxisDbConn          *conn,
	const AxisBooksIrc  *irc,
	const gchar         *kind,
	gint64               book_id,
	guint                most,
	guint                turn_ms,
	gboolean            *mine,
	GError             **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(irc->source->id);
	g_autofree gchar *revision = int_text(irc->source->revision);
	g_autofree gchar *turn = int_text(turn_ms);
	g_autofree gchar *book = book_id > 0 ? int_text(book_id) : NULL;
	const gchar *cut[2] = { id, turn };
	const gchar *params[3];

	*mine = FALSE;
	params[0] = id;
	params[1] = revision;
	params[2] = kind;
	/* A turn that lies further ahead than the wait itself was stored before the
	 * clock was put back.  It is cut to the wait and then waited for: Axis cannot
	 * tell how long ago the last message was. */
	if (!axis_db_conn_exec(conn, "UPDATE book_source SET next_request_at = now() + $2::bigint * interval '1 millisecond'"
	        " WHERE id = $1::bigint AND next_request_at > now() + $2::bigint * interval '1 millisecond'", 2, cut, NULL, error))
		return FALSE;
	if (!axis_db_conn_exec(conn, "SELECT s.enabled AND s.revision = $2::integer AND (s.rest_until IS NULL"
	        " OR s.rest_until <= now()) AND (s.next_request_at IS NULL OR s.next_request_at <= now()),"
	        " (SELECT count(*) FROM book_source_use u WHERE u.source_id = s.id AND u.kind = $3 AND u.used_at >= " TODAY
	        "  AND u.used_at < " AXIS_BOOKS_IRC_USED_BEFORE ") FROM book_source s WHERE s.id = $1::bigint FOR UPDATE", 3, params, &row,
	        error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0 || !row_true(row, 0, 0) || row_int(row, 0, 1, 0) >= (gint64)most)
		return TRUE;
	params[1] = kind;
	params[2] = book;
	if (!axis_db_conn_exec(conn, "INSERT INTO book_source_use (source_id, kind, book_id) VALUES ($1::bigint, $2, $3::bigint)",
	        3, params, NULL, error))
		return FALSE;
	params[1] = turn;
	*mine = TRUE;
	return axis_db_conn_exec(conn, "UPDATE book_source SET next_request_at = now() + $2::bigint * interval '1 millisecond'"
		" WHERE id = $1::bigint", 2, params, NULL, error);
}

gboolean
axis_books_irc_resend(
	AxisBooks           *books,
	const AxisBooksIrc  *irc,
	gboolean             file,
	guint                turn_ms,
	gboolean            *mine,
	GError             **error
){
	AxisDbConn *conn = axis_db_pool_acquire(books->pool, error);
	gboolean ok;

	*mine = FALSE;
	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, error) &&
		take_message(conn, irc, file ? "fetch" : "search", 0, file ? irc->source->fetches_day : irc->source->searches_day,
			turn_ms, mine, error) &&
		axis_db_conn_commit(conn, error);
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(books->pool, conn);
	return ok;
}

/* ── The question ───────────────────────────────────────────────── */

/* What a book is asked for with, and whether the channel's answer is of use
 * for it. */
typedef struct
{
	gboolean  there;
	gboolean  has_it;
	gboolean  monitored;
	gchar    *question;	/* nullable: it cannot be asked for */
	gchar    *key;
} Asking;

static void
asking_clear(Asking *asking)
{
	g_free(asking->question);
	g_free(asking->key);
}

G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC(Asking, asking_clear)

/* The last word of a person's name that is no suffix: "Example" of "Ann
 * Example" and of "Example, Ann". */
static gchar *
family_name(const gchar *author)
{
	static const gchar *const suffixes[] = { "jr", "jr.", "sr", "sr.", "ii", "iii", "iv", NULL };
	g_autofree gchar *natural = author != NULL ? axis_books_author_natural(author) : NULL;
	g_auto(GStrv) parts = NULL;
	gint n;

	if (natural == NULL)
		return NULL;
	parts = g_strsplit_set(g_strstrip(natural), " \t", -1);
	for (n = (gint)g_strv_length(parts); n > 0; n--) {
		g_autofree gchar *lower = g_ascii_strdown(parts[n - 1], -1);

		if (parts[n - 1][0] != '\0' && (n == 1 || !g_strv_contains(suffixes, lower)))
			return g_strdup(parts[n - 1]);
	}
	return NULL;
}

static gboolean
read_asking(
	AxisBooks  *books,
	gint64      book_id,
	Asking     *asking,
	GError    **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(book_id);
	g_autofree gchar *family = NULL;
	const gchar *params[1] = { id };

	memset(asking, 0, sizeof(*asking));
	if (!axis_db_pool_exec(books->pool, "SELECT t.title, (SELECT a.name FROM meta_book_credit c JOIN meta_book_author a"
	        "  ON a.id = c.author_id WHERE c.title_id = t.id AND c.role = 'author' ORDER BY c.position LIMIT 1), " HAS_IT("b")
	        ", b.monitored FROM book b JOIN meta_title t ON t.id = b.title_id WHERE b.id = $1::bigint", 1, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0)
		return TRUE;
	asking->there = TRUE;
	asking->has_it = row_true(row, 0, 2);
	asking->monitored = row_true(row, 0, 3);
	family = family_name(axis_db_result_get_text(row, 0, 1));
	asking->question = axis_books_irc_question_new(axis_db_result_get_text(row, 0, 0), family);
	asking->key = asking->question != NULL ? axis_books_irc_key(asking->question, -1) : NULL;
	return TRUE;
}

/* An answer that is kept. */
typedef struct
{
	gint64  id;	/* 0: none */
	gint64  ended_us;
	guint   files;	/* 0: none that Axis can use */
	gboolean listed;	/* there was a list; else the search bot found nothing */
} Answer;

/* The newest answer to the question @key at the source's revision, within the
 * time that one is kept. */
static gboolean
find_answer(
	AxisBooks              *books,
	const AxisBooksSource  *source,
	const gchar            *key,
	Answer                 *answer,
	GError                **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(source->id);
	g_autofree gchar *revision = int_text(source->revision);
	const gchar *params[3];

	memset(answer, 0, sizeof(*answer));
	params[0] = id;
	params[1] = key;
	params[2] = revision;
	/* (Not the row of a book that used another's answer: it has no list.) */
	if (!axis_db_pool_exec(books->pool, "SELECT id, " US("ended_at") ", coalesce(n_kept, 0), state = 'listed' FROM book_irc_search"
	        " WHERE source_id = $1::bigint AND question_key = $2 AND revision = $3::integer AND state IN ('listed', 'nothing')"
	        " AND ended_at > now() - " SECONDS(AXIS_BOOKS_IRC_KEEP_S) " AND ended_at <= now()"
	        " AND (state = 'nothing' OR list IS NOT NULL OR n_kept = 0) ORDER BY ended_at DESC, id DESC LIMIT 1", 3, params,
	        &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) > 0) {
		answer->id = row_int(row, 0, 0, 0);
		answer->ended_us = row_int(row, 0, 1, 0);
		answer->files = (guint)row_int(row, 0, 2, 0);
		answer->listed = row_true(row, 0, 3);
	}
	return TRUE;
}

/* Why the channel is not asked for a person now, or %NULL: what follows "IRC:
 * not asked."  A search waits for a rest that is over soon. */
static gchar *
not_asked_now(
	const AxisBooksSource *source,
	const Asking          *asking,
	gboolean               person
){
	if (asking->question == NULL)
		return g_strdup("Its title and its author make no question that the search bot could tell from another.");
	if (asking->has_it)
		return g_strdup("The book has a file, was handed over, or has a download in hand.");
	if (source->rest_reason != NULL && (source->rest_until_us == 0 ||
	        source->rest_until_us > source->now_us + (gint64)AXIS_BOOKS_IRC_STOPPED_S * G_USEC_PER_SEC)) {
		/* (Axis's own words: what the network said is the card's alone.) */
		g_autofree gchar *said = axis_books_irc_refusal_plain(source->refusal);

		return g_strdup_printf("%s See Book sources.", said != NULL ? said : "The source rests.");
	}
	if (person && source->searches_today >= source->searches_day)
		return source->searches_day == 1 ? g_strdup("The one search of today is used up. The next is possible from 00:00 UTC.") :
			g_strdup_printf("The %u searches of today are used up. The next is possible from 00:00 UTC.", source->searches_day);
	return NULL;
}

/* Whether the channel has answered as many searches of the book as the
 * scheduler makes: three that were sent, and then no more by itself. */
static gboolean
is_spent(
	AxisBooks              *books,
	const AxisBooksSource  *source,
	gint64                  book_id,
	gboolean               *spent,
	GError                **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(source->id);
	g_autofree gchar *book = int_text(book_id);
	const gchar *params[2] = { id, book };

	*spent = FALSE;
	if (!axis_db_pool_exec(books->pool, "SELECT count(*) FROM book_irc_search WHERE source_id = $1::bigint"
	        " AND book_id = $2::bigint AND state IN ('listed', 'nothing') AND tries > 0", 2, params, &row, error))
		return FALSE;
	*spent = row_int(row, 0, 0, 0) >= AXIS_BOOKS_IRC_BOOK_SEARCHES;
	return TRUE;
}

gboolean
axis_books_irc_ask(
	AxisBooks          *books,
	gint64              book_id,
	gboolean            person,
	gboolean            for_list,
	gboolean            again,
	AxisBooksIrcAsked  *asked,
	gchar             **why,
	GError            **error
){
	g_autoptr(AxisBooksIrc) irc = NULL;
	g_auto(Asking) asking = { 0 };
	g_autofree gchar *not = NULL;
	g_autofree gchar *id = NULL;
	g_autofree gchar *book = int_text(book_id);
	g_autofree gchar *revision = NULL;
	const gchar *params[7];
	AxisDbConn *conn;
	Answer answer;
	gboolean ok;

	if (asked != NULL)
		*asked = AXIS_BOOKS_IRC_ASKED_NOT;
	if (why != NULL)
		*why = NULL;
	if (!axis_books_irc_load(books, &irc, error))
		return FALSE;
	if (!irc->source->enabled || books->sources->downloads == NULL) {
		if (why != NULL)
			*why = g_strdup("It is switched off.");
		return TRUE;
	}
	if (!read_asking(books, book_id, &asking, error))
		return FALSE;
	not = asking.there ? not_asked_now(irc->source, &asking, person) : g_strdup("The book was removed.");
	if (not == NULL) {
		if (!find_answer(books, irc->source, asking.key, &answer, error))
			return FALSE;
		/* An answer is as good as a new one for a day, whoever asks. */
		if (answer.id > 0 && !(again && person && answer.ended_us <= irc->source->now_us -
		        (gint64)AXIS_BOOKS_IRC_AGAIN_S * G_USEC_PER_SEC)) {
			if (asked != NULL)
				*asked = AXIS_BOOKS_IRC_ASKED_KEPT;
			return TRUE;
		}
	}
	id = int_text(irc->source->id);
	params[0] = id;
	params[1] = book;
	if (not == NULL && !person) {
		gboolean spent = FALSE;

		if (!asking.monitored)
			return TRUE;
		if (!is_spent(books, irc->source, book_id, &spent, error))
			return FALSE;
		if (spent)
			return TRUE;
	}
	if (not != NULL) {
		if (why != NULL)
			*why = g_steal_pointer(&not);
		return TRUE;
	}
	revision = int_text(irc->source->revision);
	params[2] = asking.question;
	params[3] = asking.key;
	params[4] = person ? "true" : "false";
	params[5] = for_list ? "true" : "false";
	params[6] = revision;
	conn = axis_db_pool_acquire(books->pool, error);
	if (conn == NULL)
		return FALSE;
	/* One question is open once for a book: a second click joins its row, and
	 * one of an old network, channel or search bot is over. */
	ok = axis_db_conn_begin(conn, error) &&
		axis_db_conn_exec(conn, "SELECT id FROM book_source WHERE id = $1::bigint FOR UPDATE", 1, params, NULL, error) &&
		axis_db_conn_exec(conn, "UPDATE book_irc_search SET state = 'failed', ended_at = now(), for_list = false,"
			" for_grab = false, message = 'IRC has another network, channel or search bot since.'"
			" WHERE source_id = $1::bigint AND book_id = $2::bigint AND question_key = $4::text AND $3::text IS NOT NULL"
			" AND $5::boolean IS NOT NULL AND $6::boolean IS NOT NULL"
			" AND revision <> $7::integer AND state IN ('waiting', 'asked')", 7, params, NULL, error) &&
		axis_db_conn_exec(conn, "INSERT INTO book_irc_search AS q (source_id, book_id, question, question_key, person, for_list,"
			" for_grab, revision) VALUES ($1::bigint, $2::bigint, $3, $4, $5::boolean, $6::boolean, NOT $6::boolean,"
			" $7::integer) ON CONFLICT (source_id, question_key, book_id) WHERE state IN ('waiting', 'asked')"
			" DO UPDATE SET person = q.person OR EXCLUDED.person, for_list = q.for_list OR EXCLUDED.for_list,"
			" for_grab = q.for_grab OR EXCLUDED.for_grab", 7, params, NULL, error) &&
		(!person || axis_books_irc_call(conn, FALSE, error)) && axis_db_conn_commit(conn, error);
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(books->pool, conn);
	if (ok && asked != NULL)
		*asked = AXIS_BOOKS_IRC_ASKED_WAITS;
	return ok;
}

void
axis_books_irc_part_clear(AxisBooksIrcPart *part)
{
	g_free(part->why);
	memset(part, 0, sizeof(*part));
}

gboolean
axis_books_irc_part(
	AxisBooks         *books,
	gint64             book_id,
	AxisBooksIrcPart  *part,
	GError           **error
){
	g_autoptr(AxisBooksIrc) irc = NULL;
	g_autoptr(AxisDbResult) row = NULL;
	g_auto(Asking) asking = { 0 };
	g_autofree gchar *id = NULL;
	g_autofree gchar *book = int_text(book_id);
	g_autofree gchar *not = NULL;
	const gchar *params[3];
	const gchar *state = NULL;
	Answer answer;

	memset(part, 0, sizeof(*part));
	if (!axis_books_irc_load(books, &irc, error))
		return FALSE;
	if (!irc->source->enabled || books->sources->downloads == NULL)
		return TRUE;
	if (!read_asking(books, book_id, &asking, error))
		return FALSE;
	part->on = asking.there;
	if (!asking.there)
		return TRUE;
	not = not_asked_now(irc->source, &asking, TRUE);
	if (asking.question == NULL) {
		part->why = g_steal_pointer(&not);
		return TRUE;
	}
	id = int_text(irc->source->id);
	params[0] = id;
	params[1] = book;
	params[2] = asking.key;
	if (!axis_db_pool_exec(books->pool, "SELECT state, " US("asked_at") ", for_list, message FROM book_irc_search"
	        " WHERE source_id = $1::bigint AND book_id = $2::bigint AND question_key = $3 ORDER BY id DESC LIMIT 1", 3, params,
	        &row, error) || !find_answer(books, irc->source, asking.key, &answer, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) > 0)
		state = axis_db_result_get_text(row, 0, 0);
	part->waiting = g_strcmp0(state, "waiting") == 0;
	part->asked_us = g_strcmp0(state, "asked") == 0 ? row_int(row, 0, 1, 0) : 0;
	part->answered_us = answer.ended_us;
	part->files = answer.files;
	part->listed = answer.listed;
	/* One that waits for what is not over soon, or for a person, is waited for by
	 * nobody on a page. */
	if (part->waiting && not != NULL) {
		part->waiting = FALSE;
		part->why = g_steal_pointer(&not);
		return TRUE;
	}
	if (part->waiting || part->asked_us > 0)
		return TRUE;
	if (answer.id > 0) {
		part->again = not == NULL && answer.ended_us <= irc->source->now_us - (gint64)AXIS_BOOKS_IRC_AGAIN_S * G_USEC_PER_SEC;
		part->arriving = g_strcmp0(state, "listed") == 0 && row_true(row, 0, 2);
		return TRUE;
	}
	/* Not asked, or no answer came of it. */
	if (not == NULL && g_strcmp0(state, "failed") == 0)
		not = g_strdup(axis_db_result_get_text(row, 0, 3));
	part->why = g_steal_pointer(&not);
	return TRUE;
}

/* ── A book's search ────────────────────────────────────────────── */

static void
member(
	JsonBuilder *builder,
	const gchar *name,
	const gchar *value
){
	json_builder_set_member_name(builder, name);
	if (value != NULL)
		json_builder_add_string_value(builder, value);
	else
		json_builder_add_null_value(builder);
}

/* The releases of a list, as rows for the statement that stores them. */
static gchar *
releases_json(const gchar *lines)
{
	g_autoptr(GPtrArray) releases = axis_books_irc_releases_new(lines);
	g_autoptr(JsonBuilder) builder = json_builder_new();
	g_autoptr(JsonNode) root = NULL;
	guint i;

	json_builder_begin_array(builder);
	for (i = 0; i < releases->len; i++) {
		const AxisBooksIrcRelease *release = g_ptr_array_index(releases, i);
		g_autoptr(GHashTable) fields = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
		g_autofree gchar *size = release->size > 0 ? int_text(release->size) : NULL;
		g_autofree gchar *text = NULL;
		guint k;

		g_hash_table_insert(fields, g_strdup("title"), g_strdup(release->title));
		if (release->authors != NULL)
			g_hash_table_insert(fields, g_strdup("authors"), g_strdup(release->authors));
		for (k = 0; k < release->files->len; k++)
			g_hash_table_insert(fields, g_strdup_printf("line%u", k + 1),
				g_strdup(((const AxisBooksIrcFile *)g_ptr_array_index(release->files, k))->line));
		text = axis_books_source_fields_text(fields);
		json_builder_begin_object(builder);
		json_builder_set_member_name(builder, "n");
		json_builder_add_int_value(builder, i);
		member(builder, "name", release->name);
		member(builder, "title", release->title);
		member(builder, "authors", release->authors);
		member(builder, "format", axis_book_format_name(release->format));
		member(builder, "size", size);
		member(builder, "file_key", release->file_key);
		member(builder, "fields", text);
		json_builder_end_object(builder);
	}
	json_builder_end_array(builder);
	root = json_builder_get_root(builder);
	return json_to_string(root, FALSE);
}

/* The kept answer @answer as a use of the source, with its releases. */
static gboolean
use_answer(
	AxisBooks              *books,
	const AxisBooksSource  *source,
	gint64                  book_id,
	const Answer           *answer,
	gint64                 *use_id,
	GError                **error
){
	g_autoptr(AxisDbResult) list = NULL;
	g_autoptr(AxisDbResult) made = NULL;
	g_autofree gchar *id = int_text(source->id);
	g_autofree gchar *book = int_text(book_id);
	g_autofree gchar *from = int_text(answer->id);
	g_autofree gchar *rows = NULL;
	const gchar *params[3];
	AxisDbConn *conn;
	gboolean ok;

	*use_id = 0;
	params[0] = from;
	if (!axis_db_pool_exec(books->pool, "SELECT list FROM book_irc_search WHERE id = $1::bigint", 1, params, &list, error))
		return FALSE;
	/* (Read again each time: a better reader gets more from a list already
	 * kept.) */
	rows = releases_json(axis_db_result_get_n_rows(list) > 0 ? axis_db_result_get_text(list, 0, 0) : NULL);
	conn = axis_db_pool_acquire(books->pool, error);
	if (conn == NULL)
		return FALSE;
	params[0] = id;
	params[1] = book;
	ok = axis_db_conn_begin(conn, error) &&
		axis_db_conn_exec(conn, "INSERT INTO book_source_use (source_id, kind, book_id, answered) VALUES ($1::bigint, 'kept',"
			" $2::bigint, true) RETURNING id", 2, params, &made, error);
	if (ok) {
		params[1] = axis_db_result_get_text(made, 0, 0);
		params[2] = rows;
		ok = axis_db_conn_exec(conn, "INSERT INTO book_source_release (source_id, use_id, name, title, authors, format,"
				" size_bytes, file_key, fields) SELECT $1::bigint, $2::bigint, r.name, r.title, r.authors, r.format,"
				" r.size::bigint, r.file_key, r.fields::jsonb FROM jsonb_to_recordset($3::jsonb) AS r(n integer, name text,"
				" title text, authors text, format text, size text, file_key text, fields text) ORDER BY r.n", 3, params, NULL,
				error) &&
			axis_db_conn_commit(conn, error);
	}
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(books->pool, conn);
	if (ok)
		*use_id = row_int(made, 0, 0, 0);
	return ok;
}

gboolean
axis_books_irc_search(
	AxisBooks              *books,
	const AxisBooksSource  *source,
	gint64                  book_id,
	gboolean                by_hand,
	gboolean                person,
	AxisIndexerSearchPart  *part,
	gint64                 *use_id,
	GError                **error
){
	g_auto(Asking) asking = { 0 };
	g_autofree gchar *not = NULL;
	AxisBooksIrcAsked asked = AXIS_BOOKS_IRC_ASKED_NOT;
	Answer answer;

	*use_id = 0;
	if (!read_asking(books, book_id, &asking, error))
		return FALSE;
	memset(&answer, 0, sizeof(answer));
	if (asking.key != NULL && !find_answer(books, source, asking.key, &answer, error))
		return FALSE;
	if (answer.id > 0) {
		part->asked = part->kept = TRUE;
		return use_answer(books, source, book_id, &answer, use_id, error);
	}
	/* A person who looks has the channel asked at once, whatever the others
	 * have; else it is asked when they have nothing acceptable. */
	if (by_hand) {
		if (!axis_books_irc_ask(books, book_id, TRUE, TRUE, FALSE, &asked, &not, error))
			return FALSE;
		part->later = asked != AXIS_BOOKS_IRC_ASKED_NOT;
	} else {
		gboolean spent = FALSE;

		not = not_asked_now(source, &asking, FALSE);
		part->later = not == NULL;
		if (part->later && !person && !is_spent(books, source, book_id, &spent, error))
			return FALSE;
		/* (What the book's history says: nobody in the channel has seen the title
		 * yet, and perhaps nobody will.) */
		if (part->later)
			part->not_asked = g_strdup(spent ? "it has answered three searches of the book, and only a person's search asks it again" :
				person && source->searches_today >= source->searches_day ? "its searches of today are used up" :
				"it is asked later, and only when nothing else has the book");
	}
	if (!part->later) {
		gsize n = not != NULL ? strlen(not) : 0;

		/* (It is said after the source's name, and before a full stop.) */
		if (n > 0 && not[n - 1] == '.')
			not[n - 1] = '\0';
		part->problem = g_steal_pointer(&not);
	}
	return TRUE;
}

/* ── The search in hand ─────────────────────────────────────────── */

void
axis_books_irc_search_free(AxisBooksIrcSearch *search)
{
	if (search == NULL)
		return;
	g_free(search->question);
	g_free(search->key);
	g_free(search);
}

/* The waiting search that comes next, its row held; %NULL for none. */
static gboolean
next_search(
	AxisDbConn           *conn,
	const AxisBooksIrc   *irc,
	AxisBooksIrcSearch  **search,
	gint64               *answered_by,
	GError              **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(irc->source->id);
	g_autofree gchar *revision = int_text(irc->source->revision);
	g_autofree gchar *scheduled = int_text(axis_books_irc_scheduled_day(irc->source));
	const gchar *params[3];

	*search = NULL;
	*answered_by = 0;
	params[0] = id;
	params[1] = revision;
	params[2] = scheduled;
	/* Whether its book still wants it is asked right here, and whether its
	 * question was answered since it was written (for another book). */
	if (!axis_db_conn_exec(conn, "SELECT q.id, q.book_id, q.question, q.question_key, (SELECT a.id FROM book_irc_search a"
	        "  WHERE a.source_id = q.source_id AND a.question_key = q.question_key AND a.revision = q.revision"
	        "  AND a.id <> q.id AND a.state IN ('listed', 'nothing') AND a.ended_at > q.created_at"
	        "  AND (a.state = 'nothing' OR a.list IS NOT NULL OR a.n_kept = 0) ORDER BY a.ended_at DESC LIMIT 1)"
	        " FROM book_irc_search q WHERE q.source_id = $1::bigint AND q.revision = $2::integer AND q.state = 'waiting'"
	        " AND q.not_before <= now() AND NOT (" UNWANTED ")"
	        " AND (q.person OR (SELECT count(*) FROM book_source_use u WHERE u.source_id = q.source_id AND u.kind = 'search'"
	        "  AND u.used_at >= " TODAY " AND u.used_at < " AXIS_BOOKS_IRC_USED_BEFORE ") < $3::bigint)"
	        " ORDER BY NOT q.person, q.created_at, q.id LIMIT 1 FOR UPDATE", 3, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0)
		return TRUE;
	*search = g_new0(AxisBooksIrcSearch, 1);
	(*search)->id = row_int(row, 0, 0, 0);
	(*search)->book_id = row_int(row, 0, 1, 0);
	(*search)->question = g_strdup(axis_db_result_get_text(row, 0, 2));
	(*search)->key = g_strdup(axis_db_result_get_text(row, 0, 3));
	*answered_by = row_int(row, 0, 4, 0);
	return TRUE;
}

gboolean
axis_books_irc_search_take(
	AxisBooks            *books,
	const AxisBooksIrc   *irc,
	guint                 turn_ms,
	AxisBooksIrcSearch  **search_out,
	GError              **error
){
	g_autoptr(AxisBooksIrcSearch) search = NULL;
	AxisDbConn *conn = axis_db_pool_acquire(books->pool, error);
	gint64 answered_by = 0;
	gboolean mine = FALSE;
	gboolean ok;

	*search_out = NULL;
	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, error);
	while (ok) {
		g_autofree gchar *id = NULL;
		g_autofree gchar *from = NULL;
		const gchar *params[2];

		g_clear_pointer(&search, axis_books_irc_search_free);
		ok = next_search(conn, irc, &search, &answered_by, error);
		if (!ok || search == NULL || answered_by == 0)
			break;
		/* Another book's row had the same question: it ends as that one did. */
		id = int_text(search->id);
		from = int_text(answered_by);
		params[0] = id;
		params[1] = from;
		ok = axis_db_conn_exec(conn, "UPDATE book_irc_search q SET state = a.state, ended_at = now(), n_lines = a.n_lines,"
				" n_kept = a.n_kept, message = 'The answer to the same question, asked for another book.',"
				" for_list = q.for_list AND coalesce(a.n_kept, 0) > 0, for_grab = q.for_grab AND coalesce(a.n_kept, 0) > 0"
				" FROM book_irc_search a WHERE q.id = $1::bigint AND a.id = $2::bigint", 2, params, NULL, error) &&
			follow_answer(conn, id, error);
	}
	if (ok && search != NULL)
		ok = take_message(conn, irc, "search", search->book_id, irc->source->searches_day, turn_ms, &mine, error);
	if (ok && mine) {
		g_autofree gchar *id = int_text(search->id);
		const gchar *params[1] = { id };

		ok = axis_db_conn_exec(conn, "UPDATE book_irc_search SET state = 'asked', asked_at = now(), tries = tries + 1,"
			" message = NULL WHERE id = $1::bigint", 1, params, NULL, error);
	}
	ok = ok && axis_db_conn_commit(conn, error);
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(books->pool, conn);
	if (ok && mine)
		*search_out = g_steal_pointer(&search);
	return ok;
}

gboolean
axis_books_irc_search_answer(
	AxisBooks               *books,
	const AxisBooksIrc      *irc,
	gint64                   search_id,
	const AxisBooksIrcList  *list,
	GError                 **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(search_id);
	g_autofree gchar *source = int_text(irc->source->id);
	g_autofree gchar *lines = list != NULL ? int_text(list->n_lines) : NULL;
	g_autofree gchar *kept = list != NULL ? int_text(list->n_kept) : NULL;
	g_autofree gchar *text = list == NULL ? g_strdup("IRC was asked for it: the search bot found nothing.") :
		list->n_kept == 0 ? g_strdup("IRC was asked for it: the search bot's list has no file that Axis can use.") :
		g_strdup_printf("IRC was asked for it: the search bot's list has %u %s that Axis can use.", list->n_kept,
			list->n_kept == 1 ? "file" : "files");
	const gchar *params[5];
	AxisDbConn *conn = axis_db_pool_acquire(books->pool, error);
	gboolean ok;

	if (conn == NULL)
		return FALSE;
	params[0] = id;
	params[1] = list != NULL ? "listed" : "nothing";
	params[2] = list != NULL ? list->lines : NULL;
	params[3] = lines;
	params[4] = kept;
	/* The list and the book's search in one transaction: both are there, or the
	 * search is still in hand. */
	ok = axis_db_conn_begin(conn, error) &&
		axis_db_conn_exec(conn, "UPDATE book_irc_search SET state = $2, ended_at = now(), list = $3, n_lines = $4::integer,"
			" n_kept = $5::integer, message = NULL, for_list = for_list AND coalesce($5::integer, 0) > 0,"
			" for_grab = for_grab AND coalesce($5::integer, 0) > 0 WHERE id = $1::bigint AND state = 'asked' RETURNING id", 5,
			params, &row, error);
	if (ok && axis_db_result_get_n_rows(row) > 0)
		ok = tell_book(conn, id, text, error) && follow_answer(conn, id, error);
	params[0] = source;
	ok = ok && axis_db_conn_exec(conn, "UPDATE book_irc SET silent = 0 WHERE source_id = $1::bigint", 1, params, NULL, error) &&
		axis_db_conn_commit(conn, error);
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(books->pool, conn);
	return ok;
}

gboolean
axis_books_irc_search_heard(
	AxisBooks           *books,
	const AxisBooksIrc  *irc,
	GError             **error
){
	return note(books, irc, "UPDATE book_irc SET silent = 0 WHERE source_id = $1::bigint AND silent > 0", 1, NULL, NULL, error);
}

gboolean
axis_books_irc_search_retry(
	AxisBooks           *books,
	const AxisBooksIrc  *irc,
	gint64               search_id,
	gint64               again_s,
	gboolean             silent,
	const gchar         *text,
	GError             **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(AxisDbResult) count = NULL;
	g_autofree gchar *id = int_text(search_id);
	g_autofree gchar *source = int_text(irc->source->id);
	g_autofree gchar *again = int_text(again_s);
	g_autofree gchar *said = axis_download_text_clean(text, 300);
	const gchar *params[3];
	AxisDbConn *conn = axis_db_pool_acquire(books->pool, error);
	gboolean rests = FALSE;
	gboolean ok;

	if (conn == NULL)
		return FALSE;
	params[0] = id;
	params[1] = again;
	params[2] = said;
	ok = axis_db_conn_begin(conn, error) &&
		axis_db_conn_exec(conn, "UPDATE book_irc_search SET state = CASE WHEN tries >= " G_STRINGIFY(AXIS_BOOKS_IRC_MAX_TRIES)
			" THEN 'failed' ELSE 'waiting' END, ended_at = CASE WHEN tries >= " G_STRINGIFY(AXIS_BOOKS_IRC_MAX_TRIES)
			" THEN now() END, not_before = now() + $2::bigint * interval '1 second', message = $3"
			" WHERE id = $1::bigint AND state = 'asked' RETURNING state", 3, params, &row, error);
	if (ok && axis_db_result_get_n_rows(row) > 0 && g_strcmp0(axis_db_result_get_text(row, 0, 0), "failed") == 0) {
		g_autofree gchar *told = g_strdup_printf("IRC was asked for it three times, and no answer came. The last time: %s",
			said != NULL ? said : "nothing was said.");

		ok = tell_book(conn, id, told, error);
	}
	if (ok && silent) {
		params[0] = source;
		ok = axis_db_conn_exec(conn, "UPDATE book_irc SET silent = CASE WHEN silent + 1 >= "
			G_STRINGIFY(AXIS_BOOKS_IRC_MAX_SILENT) " THEN 0 ELSE silent + 1 END WHERE source_id = $1::bigint RETURNING silent",
			1, params, &count, error);
		rests = ok && row_int(count, 0, 0, 1) == 0;
	}
	ok = ok && axis_db_conn_commit(conn, error);
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(books->pool, conn);
	/* (Perhaps nobody in the channel hears Axis.) */
	return ok && (!rests || axis_books_irc_rest(books, irc, "no_answer", 86400, "The search bot did not answer the last three "
		"searches.", error));
}

gboolean
axis_books_irc_search_still(
	AxisBooks  *books,
	gint64      search_id,
	gboolean   *still,
	GError    **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(search_id);
	const gchar *params[1] = { id };

	*still = FALSE;
	if (!axis_db_pool_exec(books->pool, "SELECT 1 FROM book_irc_search WHERE id = $1::bigint AND state = 'asked'", 1, params,
	        &row, error))
		return FALSE;
	*still = axis_db_result_get_n_rows(row) > 0;
	return TRUE;
}

/* ── The bots ───────────────────────────────────────────────────── */

typedef struct
{
	gchar  *bot;
	gchar  *file_key;
	gchar  *outcome;
	gint64  ended_us;
} Past;

struct _AxisBooksIrcBots
{
	GPtrArray *past;	/* Past, the newest first */
	gint64     now_us;
};

static void
past_free(Past *past)
{
	g_free(past->bot);
	g_free(past->file_key);
	g_free(past->outcome);
	g_free(past);
}

void
axis_books_irc_bots_free(AxisBooksIrcBots *bots)
{
	if (bots == NULL)
		return;
	g_ptr_array_unref(bots->past);
	g_free(bots);
}

AxisBooksIrcBots *
axis_books_irc_bots_new(
	AxisBooks  *books,
	gint64      source_id,
	GError    **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *id = int_text(source_id);
	const gchar *params[1] = { id };
	AxisBooksIrcBots *bots;
	guint i;

	if (!axis_db_pool_exec(books->pool, "SELECT bot, file_key, outcome, " US("ended_at") ", " US("now()") " FROM book_irc_request"
	        " WHERE source_id = $1::bigint AND state = 'ended' AND ended_at > now() - " SECONDS(AXIS_BOOKS_IRC_KEEP_S)
	        " AND ended_at <= now() ORDER BY ended_at DESC, id DESC", 1, params, &rows, error))
		return NULL;
	bots = g_new0(AxisBooksIrcBots, 1);
	bots->past = g_ptr_array_new_with_free_func((GDestroyNotify)past_free);
	bots->now_us = g_get_real_time();
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		Past *past = g_new0(Past, 1);

		past->bot = g_strdup(axis_db_result_get_text(rows, i, 0));
		past->file_key = g_strdup(axis_db_result_get_text(rows, i, 1));
		past->outcome = g_strdup(axis_db_result_get_text(rows, i, 2));
		past->ended_us = row_int(rows, i, 3, 0);
		bots->now_us = row_int(rows, i, 4, bots->now_us);
		g_ptr_array_add(bots->past, past);
	}
	return bots;
}

gboolean
axis_books_irc_bot_may(
	const AxisBooksIrcBots *bots,
	const gchar            *bot,
	const gchar            *file_key,
	gint64                 *until_us
){
	gint64 until = 0;
	gint64 keep = (gint64)AXIS_BOOKS_IRC_KEEP_S * G_USEC_PER_SEC;
	gint64 rest = (gint64)AXIS_BOOKS_IRC_BOT_REST_S * G_USEC_PER_SEC;
	guint asked = 0;
	guint last = 0;
	gint64 broke_us = 0;
	guint i;

	for (i = 0; i < bots->past->len; i++) {
		const Past *past = g_ptr_array_index(bots->past, i);
		gboolean nobody = strcmp(past->outcome, "lost") == 0;

		if (g_ascii_strcasecmp(past->bot, bot) != 0)
			continue;
		if (strcmp(past->file_key, file_key) == 0 && !nobody) {
			if (strcmp(past->outcome, "bad_file") == 0)
				until = MAX(until, past->ended_us + keep);
			if (++asked == AXIS_BOOKS_IRC_MAX_TRIES)
				until = MAX(until, past->ended_us + keep);
		}
		/* What it did last, whatever the file: what was nobody's fault says
		 * nothing of it. */
		if (nobody || strcmp(past->outcome, "stopped") == 0 || last >= 2)
			continue;
		last++;
		if (last == 1 && (strcmp(past->outcome, "silent") == 0 || strcmp(past->outcome, "not_given") == 0 ||
		        strcmp(past->outcome, "bad_offer") == 0))
			until = MAX(until, past->ended_us + rest);
		if (last == 1 && strcmp(past->outcome, "broke") == 0)
			broke_us = past->ended_us;
		if (last == 2 && broke_us > 0 && strcmp(past->outcome, "broke") == 0)
			until = MAX(until, broke_us + rest);
	}
	if (until_us != NULL)
		*until_us = until > bots->now_us ? until : 0;
	return until <= bots->now_us;
}

/* The bots' nicknames of a release's lines, in their order. */
static GPtrArray *
files_of(GHashTable *fields)
{
	GPtrArray *files = g_ptr_array_new_with_free_func((GDestroyNotify)axis_books_irc_file_free);
	guint i;

	for (i = 1; i <= AXIS_BOOKS_IRC_MAX_BOTS; i++) {
		g_autofree gchar *name = g_strdup_printf("line%u", i);
		const gchar *line = g_hash_table_lookup(fields, name);
		/* (Read again by the same grammar: what is sent is a line that passed.) */
		AxisBooksIrcFile *file = line != NULL ? axis_books_irc_file_new(line, strlen(line)) : NULL;

		if (file != NULL)
			g_ptr_array_add(files, file);
	}
	return files;
}

guint
axis_books_irc_bots_of(GHashTable *fields)
{
	g_autoptr(GPtrArray) files = files_of(fields);

	return files->len;
}

gboolean
axis_books_irc_bots_ready(
	const AxisBooksIrcBots  *bots,
	const gchar             *file_key,
	GHashTable              *fields,
	gchar                  **why,
	gint64                  *until_us
){
	g_autoptr(GPtrArray) files = files_of(fields);
	g_autofree gchar *when = NULL;
	gint64 first = 0;
	guint i;

	*why = NULL;
	*until_us = 0;
	for (i = 0; i < files->len; i++) {
		gint64 until = 0;

		if (axis_books_irc_bot_may(bots, ((const AxisBooksIrcFile *)g_ptr_array_index(files, i))->bot, file_key, &until))
			return TRUE;
		if (first == 0 || until < first)
			first = until;
	}
	*until_us = first;
	when = first > 0 ? axis_books_source_when_text(first) : NULL;
	if (when == NULL)
		*why = g_strdup("no bot lists it any more.");
	else
		*why = g_strdup_printf(files->len == 1 ? "the bot that lists it did not give its last file, and is not asked for it "
			"before %s." : "none of the bots that list it gave its last file, and none is asked for it before %s.", when);
	return FALSE;
}

/* ── A file's fetch, and its requests ───────────────────────────── */

void
axis_books_irc_fetch_free(AxisBooksIrcFetch *fetch)
{
	if (fetch == NULL)
		return;
	g_free(fetch->file_key);
	g_clear_pointer(&fetch->fields, g_hash_table_unref);
	g_clear_pointer(&fetch->files, g_ptr_array_unref);
	g_free(fetch->last_bot);
	g_free(fetch->last_outcome);
	g_free(fetch);
}

gboolean
axis_books_irc_fetches(
	AxisBooks           *books,
	const AxisBooksIrc  *irc,
	GPtrArray          **fetches,
	GError             **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *id = int_text(irc->source->id);
	g_autofree gchar *revision = int_text(irc->source->revision);
	const gchar *params[2];
	guint i;

	*fetches = NULL;
	params[0] = id;
	params[1] = revision;
	if (!axis_db_pool_exec(books->pool, "SELECT f.id, f.file_key, f.format, f.size_bytes, f.max_bytes, coalesce(f.volume_id, 0),"
	        " f.fields::text, (SELECT count(*) FROM book_irc_request r WHERE r.fetch_id = f.id), l.bot, l.outcome, "
	        US("l.ended_at") " FROM book_source_fetch f LEFT JOIN LATERAL (SELECT r.bot, r.outcome, r.ended_at"
	        "  FROM book_irc_request r WHERE r.fetch_id = f.id ORDER BY r.id DESC LIMIT 1) l ON true"
	        " WHERE f.source_id = $1::bigint AND f.revision = $2::integer AND " IDLE_FETCH " ORDER BY f.id LIMIT 100", 2, params,
	        &rows, error))
		return FALSE;
	*fetches = g_ptr_array_new_with_free_func((GDestroyNotify)axis_books_irc_fetch_free);
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		AxisBooksIrcFetch *fetch = g_new0(AxisBooksIrcFetch, 1);
		const gchar *format = axis_db_result_get_text(rows, i, 2);

		fetch->id = row_int(rows, i, 0, 0);
		fetch->file_key = g_strdup(axis_db_result_get_text(rows, i, 1));
		(void)axis_book_format_from_name(format != NULL ? format : "", &fetch->format);
		fetch->size_bytes = row_int(rows, i, 3, -1);
		fetch->max_bytes = row_int(rows, i, 4, AXIS_BOOKS_FETCH_MAX_BYTES);
		fetch->volume_id = row_int(rows, i, 5, 0);
		fetch->fields = axis_books_source_fields_read(axis_db_result_get_text(rows, i, 6));
		fetch->files = files_of(fetch->fields);
		fetch->n_requests = (guint)row_int(rows, i, 7, 0);
		fetch->last_bot = g_strdup(axis_db_result_get_text(rows, i, 8));
		fetch->last_outcome = g_strdup(axis_db_result_get_text(rows, i, 9));
		fetch->last_us = row_int(rows, i, 10, 0);
		g_ptr_array_add(*fetches, fetch);
	}
	return TRUE;
}

gboolean
axis_books_irc_request_new(
	AxisBooks                *books,
	const AxisBooksIrc       *irc,
	const AxisBooksIrcFetch  *fetch,
	const AxisBooksIrcFile   *file,
	guint                     turn_ms,
	gint64                   *request_id,
	GError                  **error
){
	g_autoptr(AxisDbResult) held = NULL;
	g_autoptr(AxisDbResult) made = NULL;
	g_autofree gchar *source = int_text(irc->source->id);
	g_autofree gchar *id = int_text(fetch->id);
	g_autofree gchar *bot = g_ascii_strdown(file->bot, -1);
	g_autofree gchar *when = clock_text();
	g_autofree gchar *text = g_strdup_printf("Asked %s at %s. A bot may keep a request in its queue for a while.", file->bot,
		when);
	const gchar *params[5];
	AxisDbConn *conn = axis_db_pool_acquire(books->pool, error);
	gboolean mine = FALSE;
	gboolean ok;

	*request_id = 0;
	if (conn == NULL)
		return FALSE;
	params[0] = id;
	/* (Its download may have been removed since the look.) */
	ok = axis_db_conn_begin(conn, error) &&
		axis_db_conn_exec(conn, "SELECT id FROM book_source_fetch WHERE id = $1::bigint AND state = 'queued' FOR UPDATE", 1,
			params, &held, error);
	if (ok && axis_db_result_get_n_rows(held) > 0)
		ok = take_message(conn, irc, "fetch", 0, irc->source->fetches_day, turn_ms, &mine, error);
	if (ok && mine) {
		params[0] = source;
		params[1] = id;
		params[2] = fetch->file_key;
		params[3] = bot;
		params[4] = file->line;
		ok = axis_db_conn_exec(conn, "INSERT INTO book_irc_request (source_id, fetch_id, file_key, bot, line) VALUES"
			" ($1::bigint, $2::bigint, $3, $4, $5) RETURNING id", 5, params, &made, error);
		params[0] = id;
		params[1] = text;
		ok = ok && axis_db_conn_exec(conn, "UPDATE book_source_fetch SET message = $2, updated_at = now()"
			" WHERE id = $1::bigint", 2, params, NULL, error);
	}
	ok = ok && axis_db_conn_commit(conn, error);
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(books->pool, conn);
	if (ok && mine) {
		*request_id = row_int(made, 0, 0, 0);
		axis_books_source_poll(books);
	}
	return ok;
}

gboolean
axis_books_irc_request_heard(
	AxisBooks  *books,
	gint64      request_id,
	GError    **error
){
	g_autofree gchar *id = int_text(request_id);
	const gchar *params[1] = { id };

	return axis_db_pool_exec(books->pool, "UPDATE book_irc_request SET spoke = true WHERE id = $1::bigint AND state <> 'ended'",
		1, params, NULL, error);
}

gboolean
axis_books_irc_request_taking(
	AxisBooks  *books,
	gint64      request_id,
	gint64      size,
	gboolean   *mine,
	GError    **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(request_id);
	g_autofree gchar *bytes = int_text(size);
	const gchar *params[2];

	params[0] = id;
	params[1] = bytes;
	*mine = FALSE;
	if (!axis_db_pool_exec(books->pool, "WITH f AS (UPDATE book_source_fetch f SET state = 'fetching', folder = true,"
	        " size_bytes = $2::bigint, done_bytes = 0, message = NULL, updated_at = now() FROM book_irc_request r"
	        " WHERE r.id = $1::bigint AND r.state = 'asked' AND f.id = r.fetch_id AND f.state = 'queued' RETURNING f.id)"
	        " UPDATE book_irc_request r SET state = 'taking', offered_at = now(), size_bytes = $2::bigint FROM f"
	        " WHERE r.id = $1::bigint RETURNING r.id", 2, params, &row, error))
		return FALSE;
	*mine = axis_db_result_get_n_rows(row) > 0;
	return TRUE;
}

gboolean
axis_books_irc_request_end(
	AxisBooks       *books,
	gint64           request_id,
	const gchar     *outcome,
	const gchar     *text,
	gint64           bytes,
	AxisBookFormat   format,
	GError         **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(request_id);
	g_autofree gchar *done = int_text(bytes);
	g_autofree gchar *said = axis_download_text_clean(text, 300);
	gboolean taken = strcmp(outcome, "taken") == 0;
	const gchar *params[3];
	AxisDbConn *conn = axis_db_pool_acquire(books->pool, error);
	gboolean ok;

	if (conn == NULL)
		return FALSE;
	params[0] = id;
	params[1] = outcome;
	params[2] = said;
	ok = axis_db_conn_begin(conn, error) &&
		axis_db_conn_exec(conn, "UPDATE book_irc_request SET state = 'ended', outcome = $2, message = $3, ended_at = now()"
			" WHERE id = $1::bigint AND state <> 'ended' RETURNING fetch_id", 3, params, &row, error);
	if (ok && axis_db_result_get_n_rows(row) > 0) {
		params[0] = axis_db_result_get_text(row, 0, 0);
		if (taken) {
			params[1] = done;
			params[2] = format != AXIS_BOOK_FORMAT_NONE ? axis_book_format_name(format) : NULL;
			ok = axis_db_conn_exec(conn, "UPDATE book_source_fetch SET state = 'fetched', done_bytes = $2::bigint,"
				" size_bytes = $2::bigint, format = coalesce($3, format), message = NULL, finished_at = now(), updated_at = now()"
				" WHERE id = $1::bigint AND state = 'fetching'", 3, params, NULL, error);
		} else {
			/* It waits for its next request, or for what the visit makes of it. */
			params[1] = said;
			ok = axis_db_conn_exec(conn, "UPDATE book_source_fetch SET state = 'queued', done_bytes = NULL, message = $2,"
				" updated_at = now() WHERE id = $1::bigint AND state IN ('queued', 'fetching')", 2, params, NULL, error);
		}
	}
	ok = ok && axis_db_conn_commit(conn, error);
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(books->pool, conn);
	if (ok)
		axis_books_source_poll(books);
	return ok;
}

gboolean
axis_books_irc_request_still(
	AxisBooks  *books,
	gint64      request_id,
	gboolean   *still,
	GError    **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(request_id);
	const gchar *params[1] = { id };

	*still = FALSE;
	if (!axis_db_pool_exec(books->pool, "SELECT 1 FROM book_irc_request r JOIN book_source_fetch f ON f.id = r.fetch_id"
	        " JOIN book_source s ON s.id = f.source_id AND s.enabled AND s.revision = f.revision"
	        " WHERE r.id = $1::bigint AND r.state <> 'ended' AND f.state IN ('queued', 'fetching')", 1, params, &row, error))
		return FALSE;
	*still = axis_db_result_get_n_rows(row) > 0;
	return TRUE;
}

gboolean
axis_books_irc_fetch_fail(
	AxisBooks    *books,
	gint64        fetch_id,
	gboolean      here,
	const gchar  *text,
	GError      **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(fetch_id);
	g_autofree gchar *said = axis_download_text_clean(text, AXIS_DOWNLOAD_MESSAGE_MAX_CHARS);
	const gchar *params[4];

	params[0] = id;
	params[1] = here ? "here" : "source";
	params[2] = here ? "false" : "true";
	params[3] = said != NULL ? said : "The file could not be fetched.";
	/* Never the release's: the next list may have five good bots with it. */
	if (!axis_db_pool_exec(books->pool, "UPDATE book_source_fetch SET state = 'failed', fault = $2, counted = $3::boolean,"
	        " message = $4, finished_at = now(), updated_at = now() WHERE id = $1::bigint AND state IN ('queued', 'fetching')"
	        " RETURNING id", 4, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) > 0) {
		g_message("books: a file could not be fetched from IRC: %s", params[3]);
		axis_books_source_poll(books);
	}
	return TRUE;
}

gboolean
axis_books_irc_fetch_told(
	AxisBooks  *books,
	gint64      fetch_id,
	gchar     **told,
	GError    **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(fetch_id);
	const gchar *params[1] = { id };

	*told = NULL;
	if (!axis_db_pool_exec(books->pool, "SELECT string_agg(message, ' ' ORDER BY id) FROM book_irc_request"
	        " WHERE fetch_id = $1::bigint AND message IS NOT NULL", 1, params, &row, error))
		return FALSE;
	*told = g_strdup(axis_db_result_get_text(row, 0, 0));
	return TRUE;
}
