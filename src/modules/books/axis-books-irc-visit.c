/*
 * axis-books-irc-visit.c - one stay in the channel of the IRC source: the
 * connection, the session, the messages and the files that bots send
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-books-module, design.md, section 5b; what is in the database is
 * axis-books-irc.c's.)  The job books.irc runs this in its own thread, with a
 * main context of its own: the connection to the network, at most four files
 * and a list, and a clock are its sources, so that a transfer never holds up
 * the answer to a PING.  In order:
 *
 *  1. Settle, and ask whether there is something to do; if not, the job ends.
 *  2. Connect with TLS, to the servers that are trusted first, a minute after
 *     the last connection at the soonest.  A server whose certificate nobody
 *     knows gets nothing, not even the nickname.
 *  3. NICK and USER; the welcome; the end of the message of the day; JOIN.
 *  4. Ten seconds later the work: files first, then searches, one message a
 *     minute, each counted and written before it is sent.
 *  5. QUIT after ten quiet minutes, when the source is switched off, changed
 *     or rests, or when Axis stops.
 *
 * When Axis is put out (a kick, a kill, a ban), that is in the database before
 * it says QUIT, and no visit begins before it is.
 *
 * What Axis sends is this alone: NICK, USER, JOIN, NAMES, PRIVMSG to the
 * channel, PONG, PING, the answer to VERSION, and QUIT, one line in two seconds
 * at most.  It writes nothing on a connection to a bot, listens on no port,
 * and logs nothing of what others say.
 */

#include "modules/books/axis-books-irc.h"

#include <string.h>

#include "axis-version.h"
#include "core/axis-outbound-connect.h"
#include "irc/axis-irc-line.h"
#include "irc/axis-irc-text.h"
#include "jobs/axis-job-error.h"
#include "modules/books/axis-books-irc-words.h"

/* What Axis answers to VERSION.  No setting changes it. */
#define VERSION_ANSWER "Axis " AXIS_VERSION " https://github.com/averagenative/axis"

#define READ_BYTES        (64 * 1024)	/* of a file, at a time */
#define MAX_NAMES         10000	/* of the channel */
#define MAX_OUT           16	/* lines that wait to be sent */
#define MAX_ANSWERS       10	/* to VERSION, in a minute */
#define NICKS             3	/* the nickname, and it with _1 and with _2 */

typedef enum
{
	PHASE_WAITING,	/* for the minute since the last connection */
	PHASE_CONNECTING,
	PHASE_REGISTERING,
	PHASE_WELCOMED,
	PHASE_JOINING,
	PHASE_IN,
	PHASE_LEAVING
} Phase;

typedef enum
{
	END_NONE,
	END_WELL,	/* nothing to do any more, tried, or the source is off, changed or rests */
	END_STOPPED,	/* the job or the daemon stops */
	END_FAILED,	/* the connection failed or was lost: once more after a pause */
	END_TURNED_AWAY,	/* the same, said by the network before its welcome */
	END_REFUSED,	/* put out, or not let in: until a person acts */
	END_NOT_LET_IN,	/* a refusal of a kind that Axis does not know: an hour; the third in a row stops it */
	END_LATER,	/* the source rests for a while */
	END_BROKEN	/* the database failed */
} End;

typedef struct _Visit Visit;
typedef struct _Request Request;

/* A file or a list on its way.  Its owner drops it; what is in flight holds a
 * reference of its own. */
typedef struct
{
	gint             refs;
	Visit           *visit;
	Request         *request;	/* NULL: the list */
	gboolean         dropped;
	GCancellable    *cancellable;
	GIOStream       *stream;
	gint64           size;
	GByteArray      *bytes;	/* the list */
	AxisBooksTaking *taking;	/* a file */
	gint64           began_us;
	gint64           last_us;	/* the last byte */
	guint8           buffer[READ_BYTES];
} Transfer;

struct _Request
{
	gint64            id;
	gint64            fetch_id;
	AxisBooksIrcFile *file;
	gint64            max_bytes;
	gint64            volume_id;
	GHashTable       *fields;
	gint64            asked_us;
	gboolean          spoke;
	Transfer         *transfer;	/* nullable */
};

struct _Visit
{
	AxisBooks           *books;
	AxisJobContext      *context;
	AxisBooksIrcTuning   wait;
	AxisBooksIrc        *irc;	/* read again at each look */
	gint                 revision;
	gboolean             try_only;
	GMainContext        *loop;

	Phase                phase;
	gint64               connect_us;	/* it connects then */
	gint64               since_us;	/* of the phase; the connection's and the registration's is one */
	End                  end;
	gchar               *why;	/* what came of it, a sentence */
	GError              *error;	/* END_BROKEN */

	GIOStream           *stream;
	GCancellable        *io;	/* what the connection has in flight */
	guint                in_flight;	/* callbacks that will still come */
	gboolean             closed;	/* by the server */
	AxisIrcLineBuffer    buffer;
	gchar                in[4096];
	GQueue               out;	/* gchar *: lines */
	gchar               *pong;	/* it goes before them */
	gchar               *writing;
	gint64               sent_us;	/* the last line */
	gint64               heard_us;	/* the last byte of the server's */
	gint64               pinged_us;	/* 0: not asked */

	gchar               *nick;
	guint                nick_try;
	GHashTable          *names;	/* nickname in small letters -> its mark, or 0 */
	GHashTable          *names_next;	/* (nullable) while they come */
	gint64               names_us;	/* when they were read, 0: never */
	gint64               names_asked_us;	/* 0: not on their way */
	GHashTable          *answered;	/* nickname -> gint64: when its VERSION was answered, within a minute */

	/* What others can say again and again: the last words to Axis, who offered a
	 * list unasked, the topic, another nickname.  Each is kept here and written
	 * later, all of them once in the time of a line. */
	gchar               *said;	/* (nullable) not written yet */
	gchar               *said_by;
	gchar               *offered_by;	/* (nullable) the last that was seen */
	gboolean             offered;	/* not written yet */
	gchar               *topic;	/* (nullable) the last that was seen */
	gboolean             topic_read;
	gboolean             topic_new;	/* not written yet */
	gboolean             renamed;	/* the nickname was changed, and that is not written yet */
	gint64               kept_us;	/* the last were written then */

	gint64               looked_us;
	gint64               turn_us;	/* no message before it */
	gint64               quiet_us;	/* since when there is nothing to do */
	gboolean             steady;

	AxisBooksIrcSearch  *search;	/* in hand */
	gint64               search_us;
	gboolean             search_spoke;
	Transfer            *list;
	GPtrArray           *requests;	/* Request: in hand */

	/* The last message to the channel, in case that it did not take it. */
	gchar               *message;
	gint64               message_id;	/* the search's, or the request's */
	gboolean             message_file;
	guint                refused;	/* how often it was not taken */
	gint64               resend_us;	/* 0: not to be sent once more */
};

static void
look(Visit *v);

static void
keep_words(Visit *v);

static gboolean
passed(
	gint64 since_us,
	guint  ms
){
	return g_get_monotonic_time() - since_us >= (gint64)ms * 1000;
}

/* The visit is over: @why, a sentence.  The first end holds, but that Axis was
 * put out outweighs any other. */
static void
finish(
	Visit *v,
	End    end,
	gchar *why
){
	if (v->end != END_NONE && (end != END_REFUSED || v->end == END_REFUSED)) {
		g_free(why);
		return;
	}
	v->end = end;
	g_free(v->why);
	v->why = why;
}

/* A call into the database: %FALSE ends the visit. */
static gboolean
stored(
	Visit    *v,
	gboolean  ok
){
	if (!ok)
		finish(v, END_BROKEN, NULL);
	return ok;
}

/* Where a call's error goes: the first is kept. */
#define DB_ERROR(v) ((v)->error == NULL ? &(v)->error : NULL)

/* ── Sending ────────────────────────────────────────────────────── */

static void
pump(Visit *v);

static void
on_written(
	GObject      *source,
	GAsyncResult *result,
	gpointer      user_data
){
	Visit *v = user_data;

	v->in_flight--;
	(void)g_output_stream_write_all_finish(G_OUTPUT_STREAM(source), result, NULL, NULL);
	/* (One that failed is told by the reader, whose stream it is too.) */
	g_clear_pointer(&v->writing, g_free);
	pump(v);
}

/* The next line, when its time has come: one line in two seconds, and the
 * answer to a PING before any other. */
static void
pump(Visit *v)
{
	if (v->stream == NULL || v->closed || v->writing != NULL || !passed(v->sent_us, v->wait.line))
		return;
	v->writing = v->pong != NULL ? g_steal_pointer(&v->pong) : g_queue_pop_head(&v->out);
	if (v->writing == NULL)
		return;
	v->sent_us = g_get_monotonic_time();
	v->in_flight++;
	g_output_stream_write_all_async(g_io_stream_get_output_stream(v->stream), v->writing, strlen(v->writing),
		G_PRIORITY_DEFAULT, v->io, on_written, v);
}

/* Whether a line put in the queue goes out at once. */
static gboolean
can_send(const Visit *v)
{
	return v->stream != NULL && !v->closed && v->writing == NULL && v->pong == NULL && g_queue_is_empty((GQueue *)&v->out) &&
		passed(v->sent_us, v->wait.line);
}

/* Queues @line (owned, nullable: it could not be written).  A server that
 * makes Axis answer without end gets no more than fits. */
static void
send_line(
	Visit *v,
	gchar *line
){
	if (line == NULL || v->out.length >= MAX_OUT) {
		g_free(line);
		return;
	}
	g_queue_push_tail(&v->out, line);
	pump(v);
}

static gchar *
to_channel(
	const Visit *v,
	const gchar *text
){
	const gchar *params[2] = { v->irc->channel, NULL };

	return axis_irc_line_new("PRIVMSG", params, text);
}

/* ── Files and lists on their way ───────────────────────────────── */

static Transfer *
transfer_new(
	Visit   *v,
	Request *request,
	gint64   size
){
	Transfer *t = g_new0(Transfer, 1);

	t->refs = 1;
	t->visit = v;
	t->request = request;
	t->cancellable = g_cancellable_new();
	t->size = size;
	t->began_us = t->last_us = g_get_monotonic_time();
	return t;
}

static void
transfer_unref(Transfer *t)
{
	if (--t->refs > 0)
		return;
	g_clear_object(&t->stream);
	g_clear_object(&t->cancellable);
	g_clear_pointer(&t->bytes, g_byte_array_unref);
	axis_books_taking_free(t->taking);
	g_free(t);
}

/* The connection is closed, and what came and was not kept goes. */
static void
transfer_drop(Transfer **at)
{
	Transfer *t = g_steal_pointer(at);

	if (t == NULL)
		return;
	t->dropped = TRUE;
	t->request = NULL;
	g_cancellable_cancel(t->cancellable);
	g_clear_pointer(&t->taking, axis_books_taking_free);
	/* (Never with an operation in flight: what is in flight closes it when it
	 * ends.) */
	if (t->refs == 1 && t->stream != NULL)
		(void)g_io_stream_close(t->stream, NULL, NULL);
	transfer_unref(t);
}

static void
request_free(Request *request)
{
	transfer_drop(&request->transfer);
	axis_books_irc_file_free(request->file);
	g_hash_table_unref(request->fields);
	g_free(request);
}

/* Ends @request, in the database too, and forgets it. */
static void
request_end(
	Visit       *v,
	Request     *request,
	const gchar *outcome,
	const gchar *text,
	gint64       bytes,
	AxisBookFormat format
){
	gint64 id = request->id;

	if (v->message_file && v->message_id == id)
		v->resend_us = v->message_id = 0;
	transfer_drop(&request->transfer);
	g_ptr_array_remove(v->requests, request);
	(void)stored(v, axis_books_irc_request_end(v->books, id, outcome, text, bytes, format, DB_ERROR(v)));
	/* The next bot is asked at the next look, which is due now. */
	v->looked_us = 0;
}

/* Axis's own disk or interface: no bot is asked any more. */
static void
request_here(
	Visit       *v,
	Request     *request,
	const gchar *text
){
	gint64 fetch_id = request->fetch_id;

	request_end(v, request, "stopped", text, 0, AXIS_BOOK_FORMAT_NONE);
	(void)stored(v, axis_books_irc_fetch_fail(v->books, fetch_id, TRUE, text, DB_ERROR(v)));
}

/* The search gets no answer now: it is sent again after @again_s. */
static void
search_retry(
	Visit       *v,
	gint64       again_s,
	gboolean     silent,
	const gchar *text
){
	g_autoptr(AxisBooksIrcSearch) search = g_steal_pointer(&v->search);

	if (!v->message_file && v->message_id == search->id)
		v->resend_us = v->message_id = 0;
	transfer_drop(&v->list);
	(void)stored(v, axis_books_irc_search_retry(v->books, v->irc, search->id, again_s, silent, text, DB_ERROR(v)));
	v->looked_us = 0;
}

static void
search_answered(
	Visit                  *v,
	const AxisBooksIrcList *list
){
	g_autoptr(AxisBooksIrcSearch) search = g_steal_pointer(&v->search);

	if (!v->message_file && v->message_id == search->id)
		v->resend_us = v->message_id = 0;
	transfer_drop(&v->list);
	(void)stored(v, axis_books_irc_search_answer(v->books, v->irc, search->id, list, DB_ERROR(v)));
	v->looked_us = 0;
}

/* The connection to a bot could not be made, broke, stalled or took too
 * long. */
static void
transfer_broke(
	Transfer    *t,
	const gchar *text
){
	Visit *v = t->visit;

	if (t->request != NULL) {
		g_autofree gchar *said = g_strdup_printf("%s: %s", t->request->file->bot, text);

		request_end(v, t->request, "broke", said, 0, AXIS_BOOK_FORMAT_NONE);
	} else {
		search_retry(v, AXIS_BOOKS_IRC_NOT_NOW_S, FALSE, "The search bot's list did not arrive whole.");
	}
}

/* The whole of it is there. */
static void
transfer_done(Transfer *t)
{
	Visit *v = t->visit;
	Request *request = t->request;
	g_autofree gchar *why = NULL;
	AxisBookFormat format = AXIS_BOOK_FORMAT_NONE;
	gboolean here = FALSE;
	gboolean still = FALSE;
	gint64 bytes = 0;

	if (request == NULL) {
		g_auto(AxisBooksIrcList) list = { 0 };
		const gchar *problem = NULL;

		if (axis_books_irc_list_read(t->bytes->data, t->bytes->len, &list, &problem)) {
			search_answered(v, &list);
		} else {
			g_autofree gchar *text = g_strdup_printf("The search bot's list cannot be read: %s.", problem);

			search_retry(v, AXIS_BOOKS_IRC_NOT_NOW_S, FALSE, text);
		}
		return;
	}
	if (!axis_books_taking_check(t->taking, &why, &here)) {
		if (here)
			request_here(v, request, why);
		else
			request_end(v, request, "bad_file", why, 0, AXIS_BOOK_FORMAT_NONE);
		return;
	}
	/* Once more right before it gets its name: the source is on and unchanged,
	 * and its download is still there. */
	if (!stored(v, axis_books_irc_request_still(v->books, request->id, &still, DB_ERROR(v))))
		return;
	if (!still)
		request_end(v, request, "stopped", "The file was not wanted any more.", 0, AXIS_BOOK_FORMAT_NONE);
	else if (!axis_books_taking_keep(t->taking, &format, &bytes, &why))
		request_here(v, request, why);
	else
		request_end(v, request, "taken", NULL, bytes, format);
}

static void
transfer_read(Transfer *t);

static void
on_bytes(
	GObject      *source,
	GAsyncResult *result,
	gpointer      user_data
){
	Transfer *t = user_data;
	Visit *v = t->visit;
	gssize n = g_input_stream_read_finish(G_INPUT_STREAM(source), result, NULL);

	v->in_flight--;
	if (t->dropped) {
		(void)g_io_stream_close(t->stream, NULL, NULL);
	} else if (n <= 0) {
		transfer_broke(t, n == 0 ? "the connection ended before the file was whole." : "the connection broke.");
	} else {
		g_autofree gchar *why = NULL;
		gboolean here = FALSE;

		t->last_us = g_get_monotonic_time();
		if (t->bytes != NULL)
			g_byte_array_append(t->bytes, t->buffer, (guint)n);
		if (t->taking != NULL && !axis_books_taking_take(t->taking, t->buffer, (gsize)n, &why, &here)) {
			if (here)
				request_here(v, t->request, why);
			else
				request_end(v, t->request, "bad_file", why, 0, AXIS_BOOK_FORMAT_NONE);
		} else if ((t->bytes != NULL ? t->size - (gint64)t->bytes->len : axis_books_taking_missing(t->taking)) > 0) {
			transfer_read(t);
		} else {
			/* All that was offered: closed, and nothing past it is read. */
			(void)g_io_stream_close(t->stream, NULL, NULL);
			transfer_done(t);
		}
	}
	transfer_unref(t);
}

/* No more is asked for than is still to come. */
static void
transfer_read(Transfer *t)
{
	gint64 missing = t->bytes != NULL ? t->size - (gint64)t->bytes->len : axis_books_taking_missing(t->taking);

	t->refs++;
	t->visit->in_flight++;
	g_input_stream_read_async(g_io_stream_get_input_stream(t->stream), t->buffer, (gsize)MIN(missing, READ_BYTES),
		G_PRIORITY_DEFAULT_IDLE, t->cancellable, on_bytes, t);
}

static void
on_reached(
	GObject      *source,
	GAsyncResult *result,
	gpointer      user_data
){
	Transfer *t = user_data;
	Visit *v = t->visit;
	g_autoptr(GError) error = NULL;
	g_autoptr(GIOStream) stream = axis_outbound_connect_finish(result, NULL, &error);

	(void)source;
	v->in_flight--;
	if (t->dropped) {
		if (stream != NULL)
			(void)g_io_stream_close(stream, NULL, NULL);
	} else if (stream != NULL) {
		t->stream = g_steal_pointer(&stream);
		t->last_us = g_get_monotonic_time();
		transfer_read(t);
	} else if (t->request != NULL && g_error_matches(error, AXIS_OUTBOUND_CONNECT_ERROR, AXIS_OUTBOUND_CONNECT_ERROR_ADDRESS)) {
		g_autofree gchar *text = g_strdup_printf("%s offered the file at an address that is not public.",
			t->request->file->bot);

		request_end(v, t->request, "bad_offer", text, 0, AXIS_BOOK_FORMAT_NONE);
	} else if (t->request != NULL && g_error_matches(error, AXIS_OUTBOUND_CONNECT_ERROR,
	           AXIS_OUTBOUND_CONNECT_ERROR_BINDING)) {
		g_autofree gchar *text = g_strdup_printf("Nothing was sent to a bot of IRC: %s.", error->message);

		request_here(v, t->request, text);
	} else {
		transfer_broke(t, "it could not be connected to.");
	}
	transfer_unref(t);
}

void
axis_books_irc_reach_bot(
	AxisOutboundConnectConfig *config_out,
	const gchar               *address,
	guint16                    port,
	guint                      timeout_ms
){
	AxisOutboundConnectConfig config;

	memset(&config, 0, sizeof(config));
	config.host = address;
	config.port = port;
	config.peer = "the bot";
	config.traffic = AXIS_OUTBOUND_TRAFFIC_BOOK_SOURCE;
	config.public_only = TRUE;
	config.timeout_ms = timeout_ms;
	*config_out = config;
}

/* Goes for what @offer offers: outward, to a public address, and nothing is
 * ever written there. */
static void
transfer_begin(
	Transfer           *t,
	const AxisIrcOffer *offer
){
	Visit *v = t->visit;
	g_autofree gchar *address = axis_irc_offer_dup_address(offer);
	AxisOutboundConnectConfig config;

	axis_books_irc_reach_bot(&config, address, offer->port, v->wait.reach);
	t->refs++;
	v->in_flight++;
	axis_outbound_connect_async(&config, t->cancellable, on_reached, t);
}

/* ── What bots say and offer ────────────────────────────────────── */

static Request *
request_of(
	const Visit *v,
	const gchar *nick
){
	guint i;

	for (i = 0; i < v->requests->len; i++) {
		Request *request = g_ptr_array_index(v->requests, i);

		if (g_ascii_strcasecmp(request->file->bot, nick) == 0)
			return request;
	}
	return NULL;
}

static gboolean
same_nick(
	const gchar *a,
	const gchar *b
){
	return a != NULL && b != NULL && g_ascii_strcasecmp(a, b) == 0;
}

/* The offer of @request's file by the bot that was asked for it. */
static gboolean
take_file(
	Visit              *v,
	Request            *request,
	const AxisIrcOffer *offer
){
	const gchar *bot = request->file->bot;
	g_autofree gchar *why = NULL;
	AxisBooksTakingFor what;
	gboolean mine = FALSE;

	switch (axis_books_irc_offer_of_file(offer, request->file, request->max_bytes)) {
	case AXIS_BOOKS_IRC_OFFER_BAD_OFFER:
		why = g_strdup_printf("%s offered the file in a way that Axis does not take: %s.", bot,
			axis_irc_offer_state_describe(offer->state));
		request_end(v, request, "bad_offer", why, 0, AXIS_BOOK_FORMAT_NONE);
		return TRUE;
	case AXIS_BOOKS_IRC_OFFER_BAD_SIZE:
		why = g_strdup_printf(offer->size > request->max_bytes ? "%s offered a file that is larger than the format profile "
			"takes." : "%s offered a file that is not of about the size it listed.", bot);
		request_end(v, request, "bad_file", why, 0, AXIS_BOOK_FORMAT_NONE);
		return TRUE;
	case AXIS_BOOKS_IRC_OFFER_TAKE:
		break;
	default:
		return FALSE;
	}
	if (!stored(v, axis_books_irc_request_taking(v->books, request->id, offer->size, &mine, DB_ERROR(v))))
		return TRUE;
	if (!mine) {
		request_end(v, request, "stopped", "The file was not wanted any more.", 0, AXIS_BOOK_FORMAT_NONE);
		return TRUE;
	}
	/* The volume's guard was let go while the bot kept the request: it is taken
	 * again, with the folder. */
	request->transfer = transfer_new(v, request, offer->size);
	memset(&what, 0, sizeof(what));
	what.fetch_id = request->fetch_id;
	what.volume_id = request->volume_id;
	what.from = bot;
	what.format = request->file->format;
	what.size = offer->size;
	what.max_bytes = request->max_bytes;
	what.fields = request->fields;
	request->transfer->taking = axis_books_taking_new(v->books, &what, &why);
	if (request->transfer->taking == NULL)
		request_here(v, request, why);
	else
		transfer_begin(request->transfer, offer);
	return TRUE;
}

/* The offer of a list. */
static void
take_list(
	Visit              *v,
	const gchar        *nick,
	const AxisIrcOffer *offer
){
	AxisBooksIrcOfferVerdict verdict = axis_books_irc_offer_of_list(offer, v->search->key);

	if (verdict == AXIS_BOOKS_IRC_OFFER_OTHER)
		return;
	if (!same_nick(nick, v->irc->search_bot) && !same_nick(nick, v->irc->list_bot)) {
		g_autofree gchar *key = g_ascii_strdown(nick, -1);

		/* It is not taken.  A person may know it as the second list bot. */
		if (GPOINTER_TO_INT(g_hash_table_lookup(v->names, key)) != 0 && !same_nick(nick, v->offered_by)) {
			g_free(v->offered_by);
			v->offered_by = g_strdup(nick);
			v->offered = TRUE;
			keep_words(v);
		}
		return;
	}
	v->search_spoke = TRUE;
	if (verdict != AXIS_BOOKS_IRC_OFFER_TAKE) {
		g_autofree gchar *text = g_strdup_printf("The search bot offered a list that Axis does not take: %s.",
			verdict == AXIS_BOOKS_IRC_OFFER_BAD_SIZE ? "it is larger than 4 MiB" : axis_irc_offer_state_describe(offer->state));

		if (stored(v, axis_books_irc_search_heard(v->books, v->irc, DB_ERROR(v))))
			search_retry(v, AXIS_BOOKS_IRC_NOT_NOW_S, FALSE, text);
		return;
	}
	v->list = transfer_new(v, NULL, offer->size);
	v->list->bytes = g_byte_array_new();
	transfer_begin(v->list, offer);
}

static void
on_offer(
	Visit              *v,
	const gchar        *nick,
	const AxisIrcOffer *offer
){
	Request *request = request_of(v, nick);

	/* Of the bot that was asked, for the file that was asked for, once. */
	if (request != NULL && request->transfer == NULL && take_file(v, request, offer))
		return;
	if (v->search != NULL && v->list == NULL)
		take_list(v, nick, offer);
	/* Any other is dropped without an answer. */
}

/* Writes what others have said, once in the time of a line at most, however
 * much comes: the last of each. */
static void
keep_words(Visit *v)
{
	g_autofree gchar *said = NULL;

	if ((v->said == NULL && !v->offered && !v->topic_new && !v->renamed) || !passed(v->kept_us, v->wait.line))
		return;
	v->kept_us = g_get_monotonic_time();
	said = g_steal_pointer(&v->said);
	/* (As what puts Axis out: without its nickname or the address that the
	 * network saw, which the card would show.) */
	if (said != NULL) {
		const gchar *nicks[3] = { v->nick, v->irc->nickname, NULL };
		gchar *kept = axis_books_irc_words_kept(said, v->nick != NULL ? nicks : nicks + 1);

		g_free(said);
		said = kept;
	}
	if (said != NULL && !stored(v, axis_books_irc_note_said(v->books, v->irc, v->said_by, said, DB_ERROR(v))))
		return;
	if (v->offered && !stored(v, axis_books_irc_note_offered(v->books, v->irc, v->offered_by, DB_ERROR(v))))
		return;
	v->offered = FALSE;
	if (v->topic_new && !stored(v, axis_books_irc_note_topic(v->books, v->irc, v->topic, DB_ERROR(v))))
		return;
	v->topic_new = FALSE;
	if (v->renamed && !stored(v, axis_books_irc_note_renamed(v->books, v->irc, v->nick, DB_ERROR(v))))
		return;
	v->renamed = FALSE;
}

/* The channel's topic, %NULL for none. */
static void
read_topic(
	Visit       *v,
	const gchar *topic
){
	if (v->topic_read && g_strcmp0(topic, v->topic) == 0)
		return;
	g_free(v->topic);
	v->topic = g_strdup(topic);
	v->topic_read = v->topic_new = TRUE;
	keep_words(v);
}

/* A message or a notice to Axis. */
static void
on_words(
	Visit       *v,
	const gchar *nick,
	const gchar *text
){
	Request *request = request_of(v, nick);
	gboolean search_bot = v->search != NULL && same_nick(nick, v->irc->search_bot);
	g_autofree gchar *plain = NULL;

	/* What anyone else says is dropped, and kept nowhere. */
	if (request == NULL && !search_bot)
		return;
	plain = axis_irc_text_plain(text);
	if (plain[0] != '\0') {
		g_free(v->said);
		g_free(v->said_by);
		v->said = g_strdup(plain);
		v->said_by = g_strdup(nick);
	}
	if (request != NULL && request->transfer == NULL) {
		if (axis_books_irc_said_of_file(plain, request->file) == AXIS_BOOKS_IRC_SAID_REFUSED) {
			g_autofree gchar *why = g_strdup_printf("%s does not give the file.", request->file->bot);

			request_end(v, request, "not_given", why, 0, AXIS_BOOK_FORMAT_NONE);
		} else if (!request->spoke) {
			request->spoke = TRUE;
			(void)stored(v, axis_books_irc_request_heard(v->books, request->id, DB_ERROR(v)));
		}
	}
	if (!search_bot)
		return;
	/* It heard, whatever the notice is about. */
	if (!v->search_spoke && !stored(v, axis_books_irc_search_heard(v->books, v->irc, DB_ERROR(v))))
		return;
	v->search_spoke = TRUE;
	if (v->list != NULL)
		return;
	switch (axis_books_irc_said_of_search(plain, v->irc->search_bot, v->search->question)) {
	case AXIS_BOOKS_IRC_SAID_NOTHING:
		search_answered(v, NULL);
		break;
	case AXIS_BOOKS_IRC_SAID_NOT_NOW:
		search_retry(v, AXIS_BOOKS_IRC_NOT_NOW_S, FALSE, "The search bot does not search now.");
		break;
	default:
		break;
	}
}

static gboolean
is_old(
	gpointer key,
	gpointer value,
	gpointer user_data
){
	(void)key;
	return passed(*(const gint64 *)value, *(const guint *)user_data);
}

/* VERSION, from anyone, a server by its name too: what Axis is, once a minute
 * to one who asks, and ten times a minute in all. */
static void
answer_version(
	Visit       *v,
	const gchar *who
){
	g_autofree gchar *key = g_ascii_strdown(who, -1);
	g_autofree gchar *line = axis_irc_ctcp_answer_new(who, "VERSION", VERSION_ANSWER);
	gint64 *now;

	/* (One who has no name to answer to takes nobody's place.) */
	g_hash_table_foreach_remove(v->answered, is_old, &v->wait.turn);
	if (line == NULL || g_hash_table_size(v->answered) >= MAX_ANSWERS || g_hash_table_contains(v->answered, key))
		return;
	now = g_new(gint64, 1);
	*now = g_get_monotonic_time();
	g_hash_table_insert(v->answered, g_steal_pointer(&key), now);
	send_line(v, g_steal_pointer(&line));
}

static void
on_message(
	Visit             *v,
	const AxisIrcLine *line,
	gboolean           notice
){
	const gchar *text;
	gboolean to_me;
	AxisIrcOffer offer;

	if (line->n_params < 2)
		return;
	text = line->params[line->n_params - 1];
	to_me = same_nick(line->params[0], v->nick);
	/* (Some ask as soon as Axis is there, some ask the whole channel, some ask by
	 * the server's name, and some leave out the closing mark.) */
	if (!notice && axis_irc_ctcp_asks(text, "VERSION")) {
		if (to_me || same_nick(line->params[0], v->irc->channel))
			answer_version(v, line->nick[0] != '\0' ? line->nick : line->sender);
		return;
	}
	/* (A server's name is no nickname: nothing else of a server's passes for a
	 * bot's.) */
	if (line->nick[0] == '\0' || !to_me || v->phase != PHASE_IN)
		return;
	if (text[0] != '\001')
		on_words(v, line->nick, text);
	else if (!notice && axis_irc_offer_parse(text, &offer))
		on_offer(v, line->nick, &offer);
}

/* ── The session ────────────────────────────────────────────────── */

/* What the server or an operator said, for a sentence: in quotation marks
 * after a colon, or nothing.  Never with Axis's nickname or the address
 * that the network saw, which a ban's words name: these stay with the
 * network (axis_books_irc_words_kept()), and only the card on Book sources
 * shows the words at all (axis_books_irc_refusal_plain()). */
static gchar *
quoted(
	const Visit       *v,
	const AxisIrcLine *line
){
	const gchar *nicks[3] = { v->nick, v->irc->nickname, NULL };
	g_autofree gchar *plain = line->n_params > 0 ? axis_irc_text_plain(line->params[line->n_params - 1]) : NULL;
	g_autofree gchar *kept = plain != NULL ? axis_books_irc_words_kept(plain, v->nick != NULL ? nicks : nicks + 1) : NULL;
	g_autofree gchar *cut = axis_download_text_clean(kept, 200);

	return cut != NULL ? g_strdup_printf(": \"%s\".", cut) : g_strdup(".");
}

static void
refused(
	Visit             *v,
	const AxisIrcLine *line,
	const gchar       *what
){
	g_autofree gchar *said = quoted(v, line);

	finish(v, END_REFUSED, g_strdup_printf("%s%s", what, said));
}

static void
register_as(
	Visit       *v,
	const gchar *nick
){
	const gchar *params[2] = { nick, NULL };

	g_free(v->nick);
	v->nick = g_strdup(nick);
	send_line(v, axis_irc_line_new("NICK", params, NULL));
}

/* Whether a refusal names the channel, before its words. */
static gboolean
names_channel(
	const Visit       *v,
	const AxisIrcLine *line
){
	guint i;

	for (i = 0; i + 1 < line->n_params; i++) {
		if (same_nick(line->params[i], v->irc->channel))
			return TRUE;
	}
	return FALSE;
}

/* The channel does not let Axis in, and why is none of what Axis knows. */
static void
not_let_in(
	Visit             *v,
	const AxisIrcLine *line
){
	g_autofree gchar *said = quoted(v, line);

	if (v->phase == PHASE_JOINING && names_channel(v, line))
		finish(v, END_NOT_LET_IN, g_strdup_printf("The channel %s did not let Axis in%s", v->irc->channel, said));
}

/* The network puts Axis into a channel that it did not ask for. */
static void
forwarded(
	Visit       *v,
	const gchar *channel
){
	g_autofree gchar *plain = axis_irc_text_plain(channel);

	finish(v, END_REFUSED, g_strdup_printf("The network sends Axis to another channel, %s, and not to %s.", plain,
		v->irc->channel));
}

/* The nickname is taken: with _1 behind it, then with _2. */
static void
nick_taken(Visit *v)
{
	if (v->phase != PHASE_REGISTERING)
		return;
	if (++v->nick_try >= NICKS) {
		/* (Not the nickname: it goes where the network's words go, and the
		 * card shows it.) */
		finish(v, END_LATER, g_strdup("Axis's nickname is in use at the network, and so are its variants."));
		return;
	}
	{
		g_autofree gchar *nick = g_strdup_printf("%s_%u", v->irc->nickname, v->nick_try);

		register_as(v, nick);
	}
}

static void
join(Visit *v)
{
	const gchar *params[2] = { v->irc->channel, NULL };

	v->phase = PHASE_JOINING;
	v->since_us = g_get_monotonic_time();
	send_line(v, axis_irc_line_new("JOIN", params, NULL));
}

static void
ask_names(Visit *v)
{
	const gchar *params[2] = { v->irc->channel, NULL };

	if (v->names_asked_us != 0)
		return;
	v->names_asked_us = g_get_monotonic_time();
	send_line(v, axis_irc_line_new("NAMES", params, NULL));
}

static void
joined(Visit *v)
{
	if (v->phase != PHASE_JOINING)
		return;
	v->phase = PHASE_IN;
	v->since_us = v->quiet_us = g_get_monotonic_time();
	/* (The names come by themselves after it.) */
	v->names_asked_us = v->since_us;
	axis_books_irc_visit_joined(v->books, v->nick);
	(void)stored(v, axis_books_irc_note_well(v->books, v->irc, TRUE, DB_ERROR(v)));
	axis_job_context_set_progress(v->context, 0.5, "In the channel");
}

static void
add_names(
	Visit       *v,
	const gchar *text
){
	gchar nick[AXIS_IRC_NICK_MAX + 1];
	gchar mark;

	if (v->names_next == NULL)
		v->names_next = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	while (g_hash_table_size(v->names_next) < MAX_NAMES && axis_irc_name_next(&text, nick, &mark))
		g_hash_table_replace(v->names_next, g_ascii_strdown(nick, -1), GINT_TO_POINTER((gint)mark));
}

/* The channel did not take the last message: nothing reached it, since some
 * keep newcomers silent for a while. */
static void
not_taken(
	Visit             *v,
	const AxisIrcLine *line
){
	if (v->message_id == 0 || v->resend_us != 0)
		return;
	if (++v->refused > 1) {
		g_autofree gchar *what = g_strdup_printf("Axis cannot speak in the channel %s", v->irc->channel);

		refused(v, line, what);
		return;
	}
	v->resend_us = g_get_monotonic_time() + (gint64)v->wait.again * 1000;
}

static void
on_number(
	Visit             *v,
	const AxisIrcLine *line
){
	/* "<number> <nickname> <channel> ..." */
	gboolean here = line->n_params > 2 && same_nick(line->params[1], v->irc->channel);
	const gchar *last = line->n_params > 0 ? line->params[line->n_params - 1] : "";

	switch (line->number) {
	case 1:
		if (v->phase != PHASE_REGISTERING)
			break;
		if (line->n_params > 0 && axis_irc_nick_valid(line->params[0], strlen(line->params[0]))) {
			g_free(v->nick);
			v->nick = g_strdup(line->params[0]);
		}
		v->phase = PHASE_WELCOMED;
		v->since_us = g_get_monotonic_time();
		(void)stored(v, axis_books_irc_note_welcome(v->books, v->irc, DB_ERROR(v)));
		break;
	case 376:	/* the end of the message of the day, */
	case 422:	/* or none */
		if (v->phase == PHASE_WELCOMED)
			join(v);
		break;
	case 331:	/* no topic */
	case 332:
		if (here && v->phase >= PHASE_JOINING)
			read_topic(v, line->number == 332 ? last : NULL);
		break;
	case 353:	/* names: "<nickname> = <channel> :names" */
		if (v->phase == PHASE_IN && line->n_params > 3 && same_nick(line->params[2], v->irc->channel))
			add_names(v, last);
		break;
	case 366:
		if (v->phase != PHASE_IN || !here)
			break;
		if (v->names_next != NULL) {
			g_hash_table_unref(v->names);
			v->names = g_steal_pointer(&v->names_next);
		}
		v->names_us = g_get_monotonic_time();
		v->names_asked_us = 0;
		/* (A bot may be waited for.) */
		v->looked_us = 0;
		break;
	case 404:
		if (v->phase == PHASE_JOINING)
			not_let_in(v, line);
		else if (here)
			not_taken(v, line);
		break;
	case 432:
		if (v->phase == PHASE_REGISTERING)
			refused(v, line, "The network refuses the nickname");
		break;
	case 433:
	case 436:
	case 437:	/* a nickname, or a channel, that is not to be had now */
		if (v->phase == PHASE_JOINING)
			not_let_in(v, line);
		else
			nick_taken(v);
		break;
	case 464:
		refused(v, line, "The network asks for a password");
		break;
	case 474:
		if (here && v->phase == PHASE_JOINING)
			refused(v, line, "Axis is banned from the channel");
		break;
	case 473:
	case 475:
	case 477:
	case 489:
	case 520:
		if (here && v->phase == PHASE_JOINING)
			refused(v, line, "The channel does not let Axis in");
		break;
	case 403:
	case 405:
	case 471:
	case 476:
		if (here && v->phase == PHASE_JOINING) {
			g_autofree gchar *said = quoted(v, line);

			finish(v, END_LATER, g_strdup_printf("The channel %s cannot be joined now%s", v->irc->channel, said));
		}
		break;
	case 470:	/* "<nickname> <channel> <another> :words" */
		if (here && v->phase == PHASE_JOINING)
			forwarded(v, line->n_params > 3 ? line->params[2] : "which it does not name");
		break;
	default:
		if (line->number >= 400)
			not_let_in(v, line);
		break;
	}
}

/* What puts Axis out of the channel or of the network: a kick, a kill, a ban,
 * and a connection that the server closes with the words of one.  It is looked
 * for in what comes while Axis leaves, too. */
static void
on_put_out(
	Visit             *v,
	const AxisIrcLine *line
){
	guint i;

	if (line->number == 465) {
		refused(v, line, "The network has banned Axis");
	} else if (strcmp(line->command, "KICK") == 0) {
		if (line->n_params > 1 && same_nick(line->params[0], v->irc->channel) && same_nick(line->params[1], v->nick)) {
			g_autofree gchar *said = line->n_params > 2 ? quoted(v, line) : g_strdup(".");

			finish(v, END_REFUSED, g_strdup_printf("Axis was removed from the channel %s by one of its operators%s",
				v->irc->channel, said));
		}
	} else if (strcmp(line->command, "KILL") == 0) {
		if (line->n_params > 0 && same_nick(line->params[0], v->nick))
			refused(v, line, "An operator of the network ended Axis's connection");
	} else if (strcmp(line->command, "ERROR") == 0) {
		for (i = 0; i < line->n_params; i++) {
			g_autofree gchar *plain = axis_irc_text_plain(line->params[i]);

			if (axis_books_irc_says_put_out(plain)) {
				refused(v, line, "The network put Axis out");
				break;
			}
		}
	}
}

static void
on_line(
	Visit             *v,
	const AxisIrcLine *line
){
	const gchar *last = line->n_params > 0 ? line->params[line->n_params - 1] : "";
	gboolean own = same_nick(line->nick, v->nick);

	/* (An ERROR closes the connection: nothing more is sent on it.) */
	if (strcmp(line->command, "ERROR") == 0)
		v->closed = TRUE;
	on_put_out(v, line);
	if (v->end != END_NONE)
		return;
	if (line->number > 0) {
		on_number(v, line);
	} else if (strcmp(line->command, "PING") == 0) {
		/* (One that waits is enough, however many are asked for.) */
		g_free(v->pong);
		v->pong = axis_irc_line_new("PONG", NULL, last);
		pump(v);
	} else if (strcmp(line->command, "PRIVMSG") == 0 || strcmp(line->command, "NOTICE") == 0) {
		on_message(v, line, line->command[0] == 'N');
	} else if (strcmp(line->command, "ERROR") == 0) {
		g_autofree gchar *said = quoted(v, line);

		if (v->phase <= PHASE_REGISTERING)
			finish(v, END_TURNED_AWAY, g_strdup_printf("The network turned Axis away%s", said));
		else
			finish(v, END_FAILED, g_strdup_printf("The network closed the connection%s", said));
	} else if (strcmp(line->command, "JOIN") == 0) {
		if (own && line->n_params > 0 && same_nick(line->params[0], v->irc->channel))
			joined(v);
		else if (own && line->n_params > 0 && v->phase == PHASE_JOINING)
			forwarded(v, line->params[0]);
	} else if (strcmp(line->command, "PART") == 0) {
		if (own && v->phase == PHASE_IN && line->n_params > 0 && same_nick(line->params[0], v->irc->channel))
			finish(v, END_REFUSED, g_strdup_printf("Axis was taken out of the channel %s.", v->irc->channel));
	} else if (strcmp(line->command, "NICK") == 0) {
		if (own && axis_irc_nick_valid(last, strlen(last)) && !same_nick(last, v->nick)) {
			g_free(v->nick);
			v->nick = g_strdup(last);
			if (v->phase == PHASE_IN)
				axis_books_irc_visit_joined(v->books, v->nick);
			v->renamed = TRUE;
			keep_words(v);
		}
	}
	/* Everything else is dropped unread. */
}

/* ── The connection ─────────────────────────────────────────────── */

static void
read_more(Visit *v);

static void
on_read(
	GObject      *source,
	GAsyncResult *result,
	gpointer      user_data
){
	Visit *v = user_data;
	gssize n = g_input_stream_read_finish(G_INPUT_STREAM(source), result, NULL);
	const gchar *p = v->in;
	gsize left = n > 0 ? (gsize)n : 0;
	const gchar *text;
	gsize length;

	v->in_flight--;
	if (n <= 0) {
		v->closed = TRUE;
		finish(v, END_FAILED, g_strdup(v->phase <= PHASE_REGISTERING ? "The network closed the connection before its welcome." :
			"The connection to the network was lost."));
		return;
	}
	v->heard_us = g_get_monotonic_time();
	v->pinged_us = 0;
	/* Nothing that comes after the end is answered: Axis is leaving.  Only that
	 * it was put out meanwhile is seen still. */
	while (axis_irc_line_take(&v->buffer, &p, &left, &text, &length)) {
		AxisIrcLine line;

		if (!axis_irc_line_parse(text, length, &line))
			continue;
		if (v->end == END_NONE)
			on_line(v, &line);
		else
			on_put_out(v, &line);
	}
	read_more(v);
}

static void
read_more(Visit *v)
{
	v->in_flight++;
	g_input_stream_read_async(g_io_stream_get_input_stream(v->stream), v->in, sizeof(v->in), G_PRIORITY_DEFAULT, v->io,
		on_read, v);
}

/* Whether an administrator has trusted the server's certificate, which does
 * not verify. */
static gboolean
is_trusted(
	const AxisOutboundServer *server,
	gpointer                  user_data
){
	const Visit *v = user_data;
	guint i;

	for (i = 0; server->sha256 != NULL && i < v->irc->trusted->len; i++) {
		if (strcmp(((const AxisBooksIrcCertificate *)g_ptr_array_index(v->irc->trusted, i))->sha256, server->sha256) == 0)
			return TRUE;
	}
	return FALSE;
}

static void
on_connected(
	GObject      *source,
	GAsyncResult *result,
	gpointer      user_data
){
	static const gchar *const user[] = { "axis", "0", "*", NULL };
	Visit *v = user_data;
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisOutboundServer) server = NULL;

	(void)source;
	v->in_flight--;
	v->stream = axis_outbound_connect_finish(result, &server, &error);
	if (v->stream == NULL && g_error_matches(error, AXIS_OUTBOUND_CONNECT_ERROR, AXIS_OUTBOUND_CONNECT_ERROR_CERTIFICATE) &&
	    server != NULL && server->sha256 != NULL) {
		/* It got nothing, and nobody goes on before a person has looked. */
		if (stored(v, axis_books_irc_note_certificate(v->books, v->irc, server, DB_ERROR(v))))
			finish(v, END_WELL, g_strdup("A server of the network has a certificate that Axis does not know."));
		return;
	}
	if (v->stream == NULL && g_error_matches(error, AXIS_OUTBOUND_CONNECT_ERROR, AXIS_OUTBOUND_CONNECT_ERROR_BINDING)) {
		/* (Axis's own trouble: the next look asks whether it is over.) */
		finish(v, END_WELL, g_strdup("The outbound interface is down."));
		return;
	}
	if (v->stream == NULL) {
		finish(v, END_FAILED, g_strdup_printf("The network does not answer: %s%s", error->message,
			g_str_has_suffix(error->message, ".") ? "" : "."));
		return;
	}
	if (v->end != END_NONE)
		return;
	if (server != NULL && server->problems != 0 &&
	    !stored(v, axis_books_irc_note_met(v->books, v->irc, server, DB_ERROR(v))))
		return;
	v->phase = PHASE_REGISTERING;
	v->heard_us = g_get_monotonic_time();
	read_more(v);
	register_as(v, v->irc->nickname);
	send_line(v, axis_irc_line_new("USER", user, "Axis"));
}

void
axis_books_irc_reach_network(
	AxisOutboundConnectConfig *config_out,
	const gchar               *host,
	guint16                    port,
	const gchar *const        *first,
	guint                      timeout_ms
){
	AxisOutboundConnectConfig config;

	memset(&config, 0, sizeof(config));
	config.host = host;
	config.port = port;
	config.peer = "the IRC network";
	config.traffic = AXIS_OUTBOUND_TRAFFIC_BOOK_SOURCE;
	config.public_only = TRUE;
	config.tls = TRUE;
	config.first = first;
	config.timeout_ms = timeout_ms;
	*config_out = config;
}

static void
begin(Visit *v)
{
	g_autoptr(GPtrArray) first = g_ptr_array_new();
	AxisOutboundConnectConfig config;
	guint i;

	/* The addresses of the servers that are trusted, so that Axis does not ask
	 * again at each turn of the name's. */
	for (i = 0; i < v->irc->trusted->len; i++) {
		const AxisBooksIrcCertificate *one = g_ptr_array_index(v->irc->trusted, i);
		guint k;

		for (k = 0; k < first->len && strcmp(g_ptr_array_index(first, k), one->address) != 0; k++)
			;
		if (k == first->len && first->len < AXIS_OUTBOUND_CONNECT_MAX_ADDRESSES)
			g_ptr_array_add(first, one->address);
	}
	g_ptr_array_add(first, NULL);
	axis_books_irc_reach_network(&config, v->irc->host, v->irc->port, (const gchar *const *)first->pdata, v->wait.welcome);
	config.trust = is_trusted;
	config.trust_data = v;
	v->phase = PHASE_CONNECTING;
	v->since_us = g_get_monotonic_time();
	v->in_flight++;
	axis_job_context_set_progress(v->context, 0.1, "Connecting to the network");
	axis_outbound_connect_async(&config, v->io, on_connected, v);
}

/* Connects, when a minute has gone by since the last connection, whatever
 * became of that one: else once more when it has.  The source is looked at
 * right before, as before a message. */
static void
begin_when_due(Visit *v)
{
	gboolean mine = FALSE;
	gint64 wait_us = 0;

	v->looked_us = g_get_monotonic_time();
	if (!stored(v, axis_books_irc_connect_take(v->books, v->irc, v->wait.apart, &mine, &wait_us, DB_ERROR(v))))
		return;
	if (mine) {
		v->looked_us = 0;
		axis_books_irc_visit_waits(v->books, 0);
		begin(v);
	} else if (wait_us > 0) {
		if (v->connect_us == 0)
			axis_job_context_set_progress(v->context, 0.05, "Waiting: one connection a minute");
		v->connect_us = v->looked_us + wait_us;
		axis_books_irc_visit_waits(v->books, g_get_real_time() + wait_us);
	} else {
		finish(v, END_WELL, g_strdup("The source is off, rests, or was changed."));
	}
}

/* ── The work ───────────────────────────────────────────────────── */

/* A message went to the channel now. */
static void
sent(
	Visit *v,
	gchar *line,
	gint64 id,
	gboolean file
){
	g_free(v->message);
	v->message = g_strdup(line);
	v->message_id = id;
	v->message_file = file;
	v->refused = 0;
	v->resend_us = 0;
	v->turn_us = g_get_monotonic_time() + (gint64)v->wait.turn * 1000;
	v->quiet_us = g_get_monotonic_time();
	send_line(v, line);
}

typedef enum
{
	CHOICE_ASK,
	CHOICE_WAIT,
	CHOICE_NONE
} Choice;

/* Which bot is asked for @fetch next: *@file its line. */
static Choice
choose_bot(
	const Visit              *v,
	const AxisBooksIrcFetch  *fetch,
	const AxisBooksIrcBots   *bots,
	const AxisBooksIrcFile  **file
){
	gboolean busy = FALSE;
	gboolean again = fetch->last_outcome != NULL && (strcmp(fetch->last_outcome, "broke") == 0 ||
		strcmp(fetch->last_outcome, "lost") == 0);
	guint i;

	*file = NULL;
	if (fetch->n_requests >= AXIS_BOOKS_IRC_MAX_REQUESTS)
		return CHOICE_NONE;
	for (i = 0; i < fetch->files->len; i++) {
		const AxisBooksIrcFile *one = g_ptr_array_index(fetch->files, i);
		g_autofree gchar *key = g_ascii_strdown(one->bot, -1);

		/* In the channel, with a mark there; not one that failed before; and one
		 * request in hand at each. */
		if (GPOINTER_TO_INT(g_hash_table_lookup(v->names, key)) == 0 ||
		    !axis_books_irc_bot_may(bots, one->bot, fetch->file_key, NULL))
			continue;
		if (request_of(v, one->bot) != NULL) {
			busy = TRUE;
			continue;
		}
		if (*file == NULL)
			*file = one;
		/* The same bot once more, when that is what the last request ended
		 * for. */
		if (again && strcmp(key, fetch->last_bot) == 0) {
			*file = one;
			break;
		}
	}
	if (*file == NULL)
		return busy ? CHOICE_WAIT : CHOICE_NONE;
	if (again && strcmp(fetch->last_outcome, "broke") == 0 && same_nick((*file)->bot, fetch->last_bot) &&
	    g_get_real_time() - fetch->last_us < (gint64)AXIS_BOOKS_IRC_BROKE_S * G_USEC_PER_SEC)
		return CHOICE_WAIT;
	return CHOICE_ASK;
}

/* No bot is left for @fetch. */
static void
give_up(
	Visit                   *v,
	const AxisBooksIrcFetch *fetch
){
	g_autofree gchar *told = NULL;
	g_autofree gchar *text = NULL;

	if (!stored(v, axis_books_irc_fetch_told(v->books, fetch->id, &told, DB_ERROR(v))))
		return;
	text = told == NULL ? g_strdup("None of the bots that list the file is in the channel and may be asked now.") :
		fetch->n_requests >= AXIS_BOOKS_IRC_MAX_REQUESTS ? g_strdup_printf("Four requests brought no file. %s", told) :
		g_strdup_printf("No bot is left to ask. %s", told);
	(void)stored(v, axis_books_irc_fetch_fail(v->books, fetch->id, FALSE, text, DB_ERROR(v)));
}

/* Asks for one file: %TRUE when a message was sent. */
static gboolean
ask_file(Visit *v)
{
	g_autoptr(GPtrArray) fetches = NULL;
	g_autoptr(AxisBooksIrcBots) bots = NULL;
	guint i;

	if (!stored(v, axis_books_irc_fetches(v->books, v->irc, &fetches, DB_ERROR(v))))
		return FALSE;
	if (fetches->len == 0 || v->requests->len >= AXIS_BOOKS_IRC_MAX_FILES)
		return FALSE;
	/* Who is here is asked again before a bot is chosen, once in five minutes;
	 * nothing of that is seen in the channel. */
	if (v->names_us == 0 || passed(v->names_us, v->wait.names)) {
		ask_names(v);
		if (!passed(v->names_asked_us, v->wait.join))
			return FALSE;
		/* They do not come (a server that is busy says so, once): the ones that
		 * were read last must do, and the next choice asks again. */
		v->names_asked_us = 0;
		g_clear_pointer(&v->names_next, g_hash_table_unref);
	}
	bots = axis_books_irc_bots_new(v->books, v->irc->source->id, DB_ERROR(v));
	if (!stored(v, bots != NULL))
		return FALSE;
	for (i = 0; i < fetches->len && v->end == END_NONE; i++) {
		const AxisBooksIrcFetch *fetch = g_ptr_array_index(fetches, i);
		const AxisBooksIrcFile *file = NULL;
		g_autofree gchar *line = NULL;
		g_autofree gchar *why = NULL;
		gint64 id = 0;
		Request *request;

		switch (choose_bot(v, fetch, bots, &file)) {
		case CHOICE_NONE:
			give_up(v, fetch);
			continue;
		case CHOICE_WAIT:
			continue;
		default:
			break;
		}
		/* The line as the list has it: what a person sends who copies it. */
		line = to_channel(v, file->line);
		if (line == NULL) {
			(void)stored(v, axis_books_irc_fetch_fail(v->books, fetch->id, FALSE, "Its line cannot be sent to this channel.",
				DB_ERROR(v)));
			continue;
		}
		/* The disk is proven before anyone is asked.  Its guard is let go while
		 * the bot keeps the request, which may take hours. */
		if (!axis_books_taking_prove(v->books, fetch->volume_id, fetch->size_bytes > 0 ? MIN(fetch->size_bytes,
		        fetch->max_bytes) : fetch->max_bytes, &why)) {
			(void)stored(v, axis_books_irc_fetch_fail(v->books, fetch->id, TRUE, why, DB_ERROR(v)));
			continue;
		}
		if (!stored(v, axis_books_irc_request_new(v->books, v->irc, fetch, file, v->wait.turn, &id, DB_ERROR(v))))
			return FALSE;
		/* (The minute or the day of the message is not there.) */
		if (id == 0)
			return FALSE;
		request = g_new0(Request, 1);
		request->id = id;
		request->fetch_id = fetch->id;
		request->file = axis_books_irc_file_new(file->line, strlen(file->line));
		request->max_bytes = fetch->max_bytes;
		request->volume_id = fetch->volume_id;
		request->fields = g_hash_table_ref(fetch->fields);
		request->asked_us = g_get_monotonic_time();
		g_ptr_array_add(v->requests, request);
		sent(v, g_steal_pointer(&line), id, TRUE);
		return TRUE;
	}
	return FALSE;
}

static gboolean
ask_search(Visit *v)
{
	g_autofree gchar *text = NULL;

	if (v->search != NULL)
		return FALSE;
	if (!stored(v, axis_books_irc_search_take(v->books, v->irc, v->wait.turn, &v->search, DB_ERROR(v))) || v->search == NULL)
		return FALSE;
	v->search_us = g_get_monotonic_time();
	v->search_spoke = FALSE;
	text = g_strdup_printf("@%s %s", v->irc->search_bot, v->search->question);
	sent(v, to_channel(v, text), v->search->id, FALSE);
	return TRUE;
}

/* The last message once more, which the channel did not take. */
static void
send_again(Visit *v)
{
	Request *request = NULL;
	gboolean mine = FALSE;
	gint64 now = g_get_monotonic_time();
	guint i;

	if (now < v->resend_us)
		return;
	for (i = 0; v->message_file && i < v->requests->len; i++) {
		Request *one = g_ptr_array_index(v->requests, i);

		if (one->id == v->message_id)
			request = one;
	}
	if (!stored(v, axis_books_irc_resend(v->books, v->irc, v->message_file, v->wait.turn, &mine, DB_ERROR(v))))
		return;
	if (mine) {
		v->resend_us = 0;
		v->turn_us = now + (gint64)v->wait.turn * 1000;
		if (request != NULL)
			request->asked_us = now;
		else
			v->search_us = now;
		send_line(v, g_strdup(v->message));
	} else if (passed(v->resend_us, v->wait.again)) {
		/* The day's number was reached meanwhile: it was never asked. */
		if (request != NULL)
			request_end(v, request, "lost", "The request did not reach the channel.", 0, AXIS_BOOK_FORMAT_NONE);
		else if (v->search != NULL)
			search_retry(v, AXIS_BOOKS_IRC_NOT_NOW_S, FALSE, "The question did not reach the channel.");
		v->resend_us = v->message_id = 0;
	}
}

/* What is in hand and is not wanted any more: a person removed the download,
 * or it was settled. */
static void
drop_unwanted(Visit *v)
{
	guint i;

	if (v->search != NULL) {
		gboolean still = FALSE;

		if (!stored(v, axis_books_irc_search_still(v->books, v->search->id, &still, DB_ERROR(v))))
			return;
		if (!still) {
			if (!v->message_file && v->message_id == v->search->id)
				v->resend_us = v->message_id = 0;
			transfer_drop(&v->list);
			g_clear_pointer(&v->search, axis_books_irc_search_free);
		}
	}
	for (i = v->requests->len; i > 0 && v->end == END_NONE; i--) {
		Request *request = g_ptr_array_index(v->requests, i - 1);
		gboolean still = FALSE;

		if (!stored(v, axis_books_irc_request_still(v->books, request->id, &still, DB_ERROR(v))))
			return;
		if (!still)
			request_end(v, request, "stopped", "The file was not wanted any more.", 0, AXIS_BOOK_FORMAT_NONE);
	}
}

/* Every five seconds: the source as it is now, what is settled, and new
 * work.  The database is asked again right before each message. */
static void
look(Visit *v)
{
	g_autoptr(AxisBooksIrc) irc = NULL;
	gboolean wanted = FALSE;

	v->looked_us = g_get_monotonic_time();
	if (!stored(v, axis_books_irc_load(v->books, &irc, DB_ERROR(v))))
		return;
	if (!irc->source->enabled || irc->source->revision != v->revision || irc->source->rest_reason != NULL) {
		finish(v, END_WELL, g_strdup(irc->source->enabled ? "The source rests, or was changed." :
			"The source was switched off."));
		return;
	}
	axis_books_irc_free(v->irc);
	v->irc = g_steal_pointer(&irc);
	/* (One that only tries the connection does nothing else.) */
	if (v->try_only)
		return;
	if (!stored(v, axis_books_irc_settle(v->books, v->irc, FALSE, DB_ERROR(v))) ||
	    !stored(v, axis_books_irc_follow(v->books, DB_ERROR(v))))
		return;
	drop_unwanted(v);
	if (v->end != END_NONE || !passed(v->since_us, v->wait.first))
		return;
	if (v->resend_us != 0) {
		if (can_send(v))
			send_again(v);
	} else if (g_get_monotonic_time() >= v->turn_us && can_send(v)) {
		/* (Not behind a NAMES that waits for its line's time: the source is
		 * looked at right before a message goes out.) */
		if (!ask_file(v) && v->end == END_NONE && can_send(v))
			(void)ask_search(v);
	}
	if (v->end != END_NONE)
		return;
	if (!stored(v, axis_books_irc_wanted(v->books, v->irc, FALSE, &wanted, DB_ERROR(v))))
		return;
	if (wanted || v->search != NULL || v->requests->len > 0)
		v->quiet_us = g_get_monotonic_time();
	else if (passed(v->quiet_us, v->wait.quiet))
		finish(v, END_WELL, g_strdup("Nothing waits any more."));
}

/* What has taken too long. */
static void
check_waits(Visit *v)
{
	guint i;

	/* A list has ten minutes from the question, whatever the bot said. */
	if (v->search != NULL && v->resend_us == 0 && passed(v->search_us, v->wait.list))
		search_retry(v, AXIS_BOOKS_IRC_NO_LIST_S, !v->search_spoke, v->search_spoke ?
			"The search bot sent no list within 10 minutes." : "The search bot did not answer within 10 minutes.");
	else if (v->list != NULL && v->list->stream != NULL && passed(v->list->last_us, v->wait.idle))
		transfer_broke(v->list, "nothing came for too long.");
	for (i = v->requests->len; i > 0 && v->end == END_NONE; i--) {
		Request *request = g_ptr_array_index(v->requests, i - 1);
		g_autofree gchar *text = NULL;

		if (request->transfer != NULL) {
			if (request->transfer->stream != NULL && passed(request->transfer->last_us, v->wait.idle))
				transfer_broke(request->transfer, "nothing came for too long.");
			else if (passed(request->transfer->began_us, v->wait.file))
				transfer_broke(request->transfer, "the file took too long.");
		} else if (v->message_file && v->message_id == request->id && v->resend_us != 0) {
			continue;	/* it did not reach the channel yet */
		} else if (!request->spoke && passed(request->asked_us, v->wait.silent)) {
			text = g_strdup_printf("%s did not answer.", request->file->bot);
			request_end(v, request, "silent", text, 0, AXIS_BOOK_FORMAT_NONE);
		} else if (passed(request->asked_us, v->wait.held)) {
			text = g_strdup_printf("%s offered nothing within two hours.", request->file->bot);
			request_end(v, request, "not_given", text, 0, AXIS_BOOK_FORMAT_NONE);
		}
	}
}

static gboolean
on_tick(gpointer user_data)
{
	Visit *v = user_data;

	pump(v);
	if (v->end != END_NONE || v->phase == PHASE_LEAVING)
		return G_SOURCE_CONTINUE;
	keep_words(v);
	/* A server that says nothing is asked, and left when it does not
	 * answer. */
	if (v->phase >= PHASE_WELCOMED) {
		if (v->pinged_us == 0 && passed(v->heard_us, v->wait.ping)) {
			v->pinged_us = g_get_monotonic_time();
			send_line(v, axis_irc_line_new("PING", NULL, "axis"));
		} else if (v->pinged_us != 0 && passed(v->pinged_us, v->wait.pong)) {
			finish(v, END_FAILED, g_strdup("The network does not answer any more."));
			return G_SOURCE_CONTINUE;
		}
	}
	switch (v->phase) {
	case PHASE_WAITING:
		if (g_get_monotonic_time() >= v->connect_us || passed(v->looked_us, v->wait.look))
			begin_when_due(v);
		break;
	case PHASE_CONNECTING:	/* (the helper has the same deadline) */
	case PHASE_REGISTERING:
		if (v->phase == PHASE_REGISTERING && passed(v->since_us, v->wait.welcome))
			finish(v, END_FAILED, g_strdup("The network did not welcome Axis within a minute."));
		break;
	case PHASE_WELCOMED:
		if (passed(v->since_us, v->wait.motd))
			join(v);
		break;
	case PHASE_JOINING:
		if (passed(v->since_us, v->wait.join))
			finish(v, END_FAILED, g_strdup_printf("The channel %s did not let Axis in within a minute.", v->irc->channel));
		break;
	case PHASE_IN:
		if (!v->steady && passed(v->since_us, v->wait.steady)) {
			v->steady = TRUE;
			(void)stored(v, axis_books_irc_note_well(v->books, v->irc, FALSE, DB_ERROR(v)));
		}
		if (v->try_only && passed(v->since_us, v->wait.first)) {
			finish(v, END_WELL, g_strdup("The channel let Axis in."));
			break;
		}
		if (v->end == END_NONE)
			check_waits(v);
		/* (A turn that comes between two looks is not waited out.) */
		if (v->end == END_NONE && (passed(v->looked_us, v->wait.look) || (v->turn_us != 0 &&
		        g_get_monotonic_time() >= v->turn_us && v->looked_us < v->turn_us)))
			look(v);
		break;
	default:
		break;
	}
	return G_SOURCE_CONTINUE;
}

static gboolean
on_stopped(
	GCancellable *cancellable,
	gpointer      user_data
){
	(void)cancellable;
	finish(user_data, END_STOPPED, NULL);
	return G_SOURCE_REMOVE;
}

/* ── From its beginning to its end ──────────────────────────────── */

/* QUIT, when there is a server that still listens, and then its end. */
static void
leave(Visit *v)
{
	gint64 began = g_get_monotonic_time();
	/* Two lines' time and a second: that of a line just sent, of QUIT, and for
	 * the server to close. */
	guint most = 2 * v->wait.line + 1000;

	if (v->stream != NULL && !v->closed && v->phase >= PHASE_REGISTERING) {
		v->phase = PHASE_LEAVING;
		/* (Nothing that still waits is sent.) */
		g_queue_clear_full(&v->out, g_free);
		g_clear_pointer(&v->pong, g_free);
		send_line(v, axis_irc_line_new("QUIT", NULL, "Axis"));
		while (!v->closed && !passed(began, most))
			g_main_context_iteration(v->loop, TRUE);
	}
	v->phase = PHASE_LEAVING;
	transfer_drop(&v->list);
	g_ptr_array_set_size(v->requests, 0);
	/* What is in flight ends, and then everything is this function's alone. */
	g_cancellable_cancel(v->io);
	while (v->in_flight > 0)
		g_main_context_iteration(v->loop, TRUE);
	if (v->stream != NULL) {
		g_autoptr(GIOStream) base = NULL;

		/* (The connection below TLS: a server that takes nothing would hold up
		 * TLS's own goodbye.) */
		if (G_IS_TLS_CONNECTION(v->stream))
			g_object_get(v->stream, "base-io-stream", &base, NULL);
		(void)g_io_stream_close(base != NULL ? base : v->stream, NULL, NULL);
		g_clear_object(&v->stream);
	}
}

/* What came of it, in the source's row. */
static gboolean
conclude(
	Visit   *v,
	GError **error
){
	gboolean person = v->end == END_STOPPED && axis_job_context_get_stop_reason(v->context) == AXIS_JOB_STOP_CANCELLED;

	switch (v->end) {
	case END_WELL:
		return v->steady || v->since_us == 0 || v->irc == NULL || v->nick == NULL ||
			axis_books_irc_note_well(v->books, v->irc, FALSE, error);
	case END_STOPPED:
		/* A person said stop: the next look does not begin once more. */
		return !person || axis_books_irc_rest(v->books, v->irc, "stopped", AXIS_BOOKS_IRC_STOPPED_S, "A person stopped the "
			"visit to the channel on the Jobs page.", error);
	case END_FAILED:
		return axis_books_irc_note_failure(v->books, v->irc, FALSE, v->why, error);
	case END_TURNED_AWAY:
		return axis_books_irc_note_failure(v->books, v->irc, TRUE, v->why, error);
	case END_REFUSED:
		return axis_books_irc_rest(v->books, v->irc, "refused", 0, v->why, error);
	case END_NOT_LET_IN:
		return axis_books_irc_note_not_let_in(v->books, v->irc, v->why, error);
	case END_LATER:
		return axis_books_irc_rest(v->books, v->irc, "no_answer", v->nick_try >= NICKS ? 600 : 1800, v->why, error);
	default:
		return TRUE;
	}
}

static void
visit_clear(Visit *v)
{
	axis_books_irc_free(v->irc);
	axis_books_irc_search_free(v->search);
	g_ptr_array_unref(v->requests);
	g_queue_clear_full(&v->out, g_free);
	g_clear_pointer(&v->names, g_hash_table_unref);
	g_clear_pointer(&v->names_next, g_hash_table_unref);
	g_clear_pointer(&v->answered, g_hash_table_unref);
	g_clear_object(&v->io);
	g_free(v->why);
	g_free(v->pong);
	g_free(v->writing);
	g_free(v->nick);
	g_free(v->message);
	g_free(v->said);
	g_free(v->said_by);
	g_free(v->offered_by);
	g_free(v->topic);
	g_clear_error(&v->error);
}

gboolean
axis_books_irc_run(
	AxisBooks       *books,
	AxisJobContext  *context,
	GError         **error
){
	JsonObject *payload = axis_job_context_get_payload(context);
	AxisBooksSourceLink link;
	g_autoptr(GError) local = NULL;
	GSource *tick;
	GSource *stop;
	gboolean wanted = FALSE;
	gboolean told = FALSE;
	gboolean ok;
	Visit v;

	memset(&v, 0, sizeof(v));
	v.books = books;
	v.context = context;
	v.try_only = payload != NULL && json_object_has_member(payload, "try");
	axis_books_irc_get_tuning(books, &v.wait);
	/* 1. What an earlier visit left, and whether there is something to do. */
	if (!axis_books_irc_visit_begin(books, error))
		return FALSE;
	ok = axis_books_irc_load(books, &v.irc, &local);
	if (ok)
		ok = axis_books_irc_wanted(books, v.irc, TRUE, &wanted, &local);
	if (ok && v.try_only)
		wanted = v.irc->source->enabled && v.irc->nickname != NULL && v.irc->source->rest_reason == NULL;
	if (!ok || !wanted) {
		(void)axis_books_irc_visit_end(books, NULL);
		axis_books_irc_free(v.irc);
		if (!ok)
			g_propagate_error(error, g_steal_pointer(&local));
		else
			axis_job_context_set_progress(context, 1.0, "Nothing to do there");
		return ok;
	}
	v.revision = v.irc->source->revision;
	v.requests = g_ptr_array_new_with_free_func((GDestroyNotify)request_free);
	v.names = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	v.answered = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	g_queue_init(&v.out);
	v.io = g_cancellable_new();
	v.loop = g_main_context_new();
	g_main_context_push_thread_default(v.loop);
	axis_books_source_link(books, axis_job_context_get_cancellable(context), &link);
	stop = g_cancellable_source_new(link.both);
	g_source_set_callback(stop, G_SOURCE_FUNC(on_stopped), &v, NULL);
	g_source_attach(stop, v.loop);
	tick = g_timeout_source_new(v.wait.tick);
	g_source_set_callback(tick, on_tick, &v, NULL);
	g_source_attach(tick, v.loop);
	g_message("books: a visit to the IRC channel begins");
	begin_when_due(&v);
	while (v.end == END_NONE)
		g_main_context_iteration(v.loop, TRUE);
	/* That Axis was put out is written before it says goodbye, so that nothing
	 * that happens meanwhile loses it.  What cannot be written is kept, and is
	 * written before the next visit begins. */
	if (v.end == END_REFUSED)
		told = conclude(&v, NULL);
	leave(&v);
	g_source_destroy(stop);
	g_source_unref(stop);
	g_source_destroy(tick);
	g_source_unref(tick);
	axis_books_source_unlink(&link);
	g_main_context_pop_thread_default(v.loop);
	g_main_context_unref(v.loop);
	g_message("books: the visit to the IRC channel ended");

	v.kept_us = 0;
	keep_words(&v);
	/* What came of it first, so that what is left is settled by it. */
	ok = v.end != END_BROKEN && (told || conclude(&v, &local));
	if (!axis_books_irc_visit_end(books, ok ? &local : NULL))
		ok = FALSE;
	if (v.end == END_BROKEN && v.error != NULL)
		g_propagate_error(error, g_steal_pointer(&v.error));
	else if (!ok && local != NULL)
		g_propagate_error(error, g_steal_pointer(&local));
	else if (!ok)
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "The visit's state could not be stored.");
	else if (v.end == END_STOPPED)
		g_set_error_literal(error, AXIS_JOB_ERROR, AXIS_JOB_ERROR_CANCELLED, "The visit was stopped.");
	else
		axis_job_context_set_progress(context, 1.0, v.end == END_WELL ? "Left the channel" : "The network or the channel did not "
			"let Axis stay");
	ok = ok && v.end != END_STOPPED;
	visit_clear(&v);
	return ok;
}
