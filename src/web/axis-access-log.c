/*
 * axis-access-log.c - one line in access.log or api.log for each request a
 * listener answers
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "web/axis-access-log.h"

#include <string.h>

#include "web/axis-web-limits.h"

#define LOG_KEY    "axis-access-log"
#define RECORD_KEY "axis-access-log-record"

/* Shared by the listener and each request's record (an atomic box): a
 * request may end after its listener's data went. */
typedef struct
{
	HtmxServer              *server;	/* weak: NULL once it is finalized */
	AxisLogStream            stream;
	gchar                   *api_prefix;
	gchar                  **secret_prefixes;
	AxisAccessLogRoutineFunc routine;
} AccessLog;

/* What is known of one request until its line is written. */
typedef struct
{
	AccessLog *log;		/* a reference */
	gint64     start_us;	/* monotonic, its first byte */
	guint64    bytes;	/* of the body, written */
	gchar     *user;
	gchar     *client;
	gchar     *caller;
	gboolean   done;	/* its line is written (or left out) */
	gboolean   routine;	/* its handler said so: left out when it succeeded */
} Record;

/* Set when a listener logs its routine requests too. */
static gint logs_routine;

gboolean
axis_access_log_logs_routine(void)
{
	return g_atomic_int_get(&logs_routine) != 0;
}

static void
access_log_clear(gpointer data)
{
	AccessLog *log = data;

	if (log->server != NULL)
		g_object_remove_weak_pointer(G_OBJECT(log->server), (gpointer *)&log->server);
	g_free(log->api_prefix);
	g_strfreev(log->secret_prefixes);
}

static void
access_log_release(gpointer data)
{
	g_atomic_rc_box_release_full(data, access_log_clear);
}

static void
record_free(gpointer data)
{
	Record *record = data;

	access_log_release(record->log);
	g_free(record->user);
	g_free(record->client);
	g_free(record->caller);
	g_free(record);
}

static void
write_line(
	Record            *record,
	SoupServerMessage *message,
	guint              status
){
	AccessLog *log = record->log;
	const gchar *method = soup_server_message_get_method(message);
	GUri *uri = soup_server_message_get_uri(message);
	const gchar *path = uri != NULL ? g_uri_get_path(uri) : NULL;
	g_autofree gchar *masked = NULL;
	g_autofree gchar *client = NULL;
	g_autofree gchar *line = NULL;
	AxisAccessEntry entry;
	AxisLogStream stream;

	if (record->done)
		return;
	record->done = TRUE;
	/* A connection that ended before a request line arrived is no request. */
	if (method == NULL)
		return;
	if (path == NULL || *path == '\0')
		path = "-";
	if (log->routine != NULL && (log->routine(path, status) || (record->routine && status >= 200 && status < 300)))
		return;

	masked = axis_log_files_mask_path(path, (const gchar *const *)log->secret_prefixes);
	stream = log->api_prefix != NULL && g_str_has_prefix(path, log->api_prefix) ? AXIS_LOG_STREAM_API : log->stream;
	if (record->client == NULL) {
		AxisWebLimits *limits = log->server != NULL ? axis_web_limits_get(log->server) : NULL;

		client = limits != NULL ? axis_web_limits_client_of(limits, message) :
			g_strdup(soup_server_message_get_remote_host(message));
	}

	memset(&entry, 0, sizeof(entry));
	entry.time_us = g_get_real_time();
	entry.caller = record->caller;
	entry.user = record->user;
	entry.client = record->client != NULL ? record->client : client;
	entry.method = method;
	entry.path = masked;
	entry.status = status;
	entry.bytes = record->bytes;
	entry.duration_us = g_get_monotonic_time() - record->start_us;
	line = axis_log_files_format_access(&entry, axis_log_get_format(), stream == AXIS_LOG_STREAM_API);
	axis_log_files_write_installed(stream, line, -1);
}

static void
on_wrote_body_data(
	SoupServerMessage *message,
	guint              chunk_size,
	gpointer           user_data
){
	Record *record = user_data;

	record->bytes += chunk_size;
}

/* The client went away: an event stream its browser closed, or a request
 * it gave up on before the answer (logged with the status it had then, 0
 * when none was set).  libsoup reports neither as a finished request. */
static void
on_disconnected(
	SoupServerMessage *message,
	gpointer           user_data
){
	Record *record = user_data;

	write_line(record, message, soup_server_message_get_status(message));
}

static void
on_request_started(
	SoupServer        *soup,
	SoupServerMessage *message,
	gpointer           user_data
){
	Record *record = g_new0(Record, 1);

	record->log = g_atomic_rc_box_acquire((AccessLog *)user_data);
	record->start_us = g_get_monotonic_time();
	g_object_set_data_full(G_OBJECT(message), RECORD_KEY, record, record_free);
	/* The record goes with the message, and so does the handler. */
	g_signal_connect(message, "wrote-body-data", G_CALLBACK(on_wrote_body_data), record);
	g_signal_connect(message, "disconnected", G_CALLBACK(on_disconnected), record);
}

/* "request-finished" and "request-aborted": the response was written, or
 * the connection ended first (a client that went away, an event stream
 * closed by its browser). */
static void
on_request_ended(
	SoupServer        *soup,
	SoupServerMessage *message,
	gpointer           user_data
){
	Record *record = g_object_get_data(G_OBJECT(message), RECORD_KEY);

	if (record != NULL)
		write_line(record, message, soup_server_message_get_status(message));
}

void
axis_access_log_install(
	HtmxServer                 *server,
	const AxisAccessLogOptions *options
){
	SoupServer *soup;
	AccessLog *log;

	g_return_if_fail(HTMX_IS_SERVER(server) && options != NULL);

	soup = htmx_server_get_soup_server(server);
	if (g_object_get_data(G_OBJECT(soup), LOG_KEY) != NULL)
		return;
	log = g_atomic_rc_box_new0(AccessLog);
	log->server = server;
	g_object_add_weak_pointer(G_OBJECT(server), (gpointer *)&log->server);
	log->stream = options->stream;
	log->api_prefix = g_strdup(options->api_prefix);
	log->secret_prefixes = g_strdupv((gchar **)options->secret_prefixes);
	log->routine = options->routine;
	if (options->stream == AXIS_LOG_STREAM_ACCESS)
		g_atomic_int_set(&logs_routine, options->routine == NULL);
	g_object_set_data_full(G_OBJECT(soup), LOG_KEY, log, access_log_release);
	g_signal_connect(soup, "request-started", G_CALLBACK(on_request_started), log);
	g_signal_connect(soup, "request-finished", G_CALLBACK(on_request_ended), log);
	g_signal_connect(soup, "request-aborted", G_CALLBACK(on_request_ended), log);
}

static void
replace(
	gchar       **field,
	const gchar  *value
){
	if (value == NULL)
		return;
	g_free(*field);
	*field = g_strdup(value);
}

void
axis_access_log_note(
	SoupServerMessage *message,
	const gchar       *user,
	const gchar       *client,
	const gchar       *caller
){
	Record *record;

	if (message == NULL)
		return;
	record = g_object_get_data(G_OBJECT(message), RECORD_KEY);
	if (record == NULL)
		return;
	replace(&record->user, user);
	replace(&record->client, client);
	replace(&record->caller, caller);
}

void
axis_access_log_routine(SoupServerMessage *message)
{
	Record *record;

	if (message == NULL)
		return;
	record = g_object_get_data(G_OBJECT(message), RECORD_KEY);
	if (record != NULL)
		record->routine = TRUE;
}

void
axis_access_log_refused(
	SoupServerMessage *message,
	guint              status,
	gsize              bytes
){
	Record *record;

	if (message == NULL)
		return;
	record = g_object_get_data(G_OBJECT(message), RECORD_KEY);
	if (record == NULL)
		return;
	record->bytes += bytes;
	write_line(record, message, status);
}
