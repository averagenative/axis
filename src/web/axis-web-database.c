/*
 * axis-web-database.c - the Database page under System
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "web/axis-web-database.h"

#include <string.h>

#include "core/axis-size.h"
#include "db/axis-db-error.h"
#include "db/axis-db-migrate.h"
#include "web/axis-web-schema.h"

/* At most this many readings at once; a page beyond that is told to try
 * again. */
#define MAX_READINGS 4

/*
 * One statement: the server, the database, its schema version and its
 * longest open transaction (the session whose transaction began first,
 * not this one).  pg_stat_activity shows another role's sessions without
 * their times unless the role may read every statistic.
 */
static const gchar reading_sql[] =
	"SELECT current_setting('server_version'), current_database(), pg_database_size(current_database()),"
	" current_setting('data_checksums'),"
	" (SELECT checksum_failures FROM pg_stat_database WHERE datname = current_database()),"
	" (SELECT coalesce(max(version), 0) FROM axis_schema_migration),"
	" a.pid, a.application_name, a.state, extract(epoch FROM now() - a.xact_start)::bigint, a.wait"
	" FROM (SELECT 1) one LEFT JOIN LATERAL (SELECT pid, coalesce(application_name, '') AS application_name,"
	"  coalesce(state, '') AS state, xact_start, coalesce(wait_event_type || ': ' || wait_event, '') AS wait"
	"  FROM pg_stat_activity WHERE datname = current_database() AND xact_start IS NOT NULL"
	"  AND pid <> pg_backend_pid() ORDER BY xact_start LIMIT 1) a ON true";

struct _AxisWebDatabase
{
	AxisDbPool               *pool;
	const AxisDbSchemaReport *schema;	/* (nullable) */
	guint                     read_ms;
	guint                     pending;	/* main loop: readings whose page is owed */
	gboolean                  stopping;	/* main loop */
	GMutex                    lock;
	GCond                     idle;
	guint                     in_flight;	/* (lock) readings whose thread runs */
};

/* What a reading found: on its thread, read on the main loop after. */
typedef struct
{
	AxisWebDatabase *self;
	HtmxRequest     *request;
	HtmxResponse    *deferred;

	gboolean         answered;
	gdouble          ms;
	AxisDbTrouble    trouble;
	gchar           *error;
	gchar           *version;
	gchar           *database;
	gint64           size;
	gchar           *checksums;
	gint64           checksum_failures;	/* -1: not known */
	gint64           schema_version;
	gboolean         open;	/* a transaction is open */
	gint64           open_pid;
	gchar           *open_app;
	gchar           *open_state;
	gint64           open_s;
	gchar           *open_wait;
	AxisDbPoolUsage  usage;
	gchar           *disk_full_text;
} Reading;

static void
reading_free(Reading *r)
{
	g_object_unref(r->request);
	g_object_unref(r->deferred);
	g_free(r->error);
	g_free(r->version);
	g_free(r->database);
	g_free(r->checksums);
	g_free(r->open_app);
	g_free(r->open_state);
	g_free(r->open_wait);
	g_free(r->disk_full_text);
	g_free(r);
}

/* ── The reading ────────────────────────────────────────────────── */

static gchar *
text_of(
	AxisDbResult *result,
	guint         column
){
	const gchar *text = axis_db_result_get_text(result, 0, column);

	return g_strdup(text != NULL ? text : "");
}

static void
read_thread(
	GTask        *task,
	gpointer      source,
	gpointer      task_data,
	GCancellable *cancellable
){
	Reading *r = task_data;
	AxisWebDatabase *self = r->self;
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(GError) error = NULL;
	gint64 began = g_get_monotonic_time();

	r->answered = axis_db_pool_query_bounded(self->pool, reading_sql, self->read_ms, &result, &error);
	r->ms = (g_get_monotonic_time() - began) / 1000.0;
	if (r->answered && axis_db_result_get_n_rows(result) == 1) {
		r->version = text_of(result, 0);
		r->database = text_of(result, 1);
		axis_db_result_get_int64(result, 0, 2, &r->size);
		r->checksums = text_of(result, 3);
		r->checksum_failures = -1;
		axis_db_result_get_int64(result, 0, 4, &r->checksum_failures);
		axis_db_result_get_int64(result, 0, 5, &r->schema_version);
		r->open = !axis_db_result_is_null(result, 0, 6);
		if (r->open) {
			axis_db_result_get_int64(result, 0, 6, &r->open_pid);
			r->open_app = text_of(result, 7);
			r->open_state = text_of(result, 8);
			axis_db_result_get_int64(result, 0, 9, &r->open_s);
			r->open_wait = text_of(result, 10);
		}
	} else if (r->answered) {
		r->answered = FALSE;
		g_set_error_literal(&error, AXIS_DB_ERROR, AXIS_DB_ERROR_QUERY, "the reading gave no row");
	}
	r->trouble = axis_db_error_trouble(error);
	if (error != NULL)
		r->error = g_strdup(error->message);
	/* Read after the statement: what it went through counts. */
	axis_db_pool_get_usage(self->pool, &r->usage);
	r->disk_full_text = axis_db_pool_get_disk_full_text(self->pool);

	/* The last use of the pool: after this, shutdown may free it. */
	g_mutex_lock(&self->lock);
	if (--self->in_flight == 0)
		g_cond_broadcast(&self->idle);
	g_mutex_unlock(&self->lock);
	g_task_return_boolean(task, TRUE);
}

/* ── Pieces ─────────────────────────────────────────────────────── */

static void
add(
	gpointer parent,
	gpointer child
){
	htmx_node_add_child(HTMX_NODE(parent), HTMX_NODE(child));
	g_object_unref(child);
}

static HtmxNode *
paragraph(const gchar *text)
{
	HtmxP *p = htmx_p_new();

	htmx_node_set_text_content(HTMX_NODE(p), text);
	return HTMX_NODE(p);
}

static HtmxNode *
card(const gchar *heading)
{
	HtmxSection *section = htmx_section_new();
	HtmxHeading *title = htmx_h2_new();

	htmx_element_add_class(HTMX_ELEMENT(section), "card");
	htmx_node_set_text_content(HTMX_NODE(title), heading);
	add(section, title);
	return HTMX_NODE(section);
}

static void
fact(
	HtmxDl      *facts,
	const gchar *term,
	const gchar *value
){
	add(facts, htmx_dt_new_with_text(term));
	add(facts, htmx_dd_new_with_text(value));
}

static HtmxDl *
facts_new(void)
{
	HtmxDl *facts = htmx_dl_new();

	htmx_element_add_class(HTMX_ELEMENT(facts), "facts");
	return facts;
}

/* "40 seconds", "12 minutes", "3 hours", "2 days". */
static gchar *
span_text(gint64 seconds)
{
	if (seconds < 120)
		return g_strdup_printf("%" G_GINT64_FORMAT " second%s", MAX(seconds, 0), seconds == 1 ? "" : "s");
	if (seconds < 2 * 3600)
		return g_strdup_printf("%" G_GINT64_FORMAT " minutes", seconds / 60);
	if (seconds < 2 * 86400)
		return g_strdup_printf("%" G_GINT64_FORMAT " hours", seconds / 3600);
	return g_strdup_printf("%" G_GINT64_FORMAT " days", seconds / 86400);
}

static gchar *
utc_text(gint64 us)
{
	g_autoptr(GDateTime) at = g_date_time_new_from_unix_utc(us / G_USEC_PER_SEC);

	return at != NULL ? g_date_time_format(at, "%Y-%m-%d %H:%M UTC") : g_strdup("?");
}

/* ── Health ─────────────────────────────────────────────────────── */

typedef enum
{
	HEALTH_ANSWERING,
	HEALTH_REFUSED,
	HEALTH_NO_ANSWER,
	HEALTH_DISK_FULL,
	HEALTH_FAILED
} Health;

static Health
health_of(const Reading *r)
{
	gint64 now_us = g_get_real_time();

	if (r->trouble == AXIS_DB_TROUBLE_DISK_FULL)
		return HEALTH_DISK_FULL;
	if (r->usage.disk_full_at_us > 0 &&
	    now_us - r->usage.disk_full_at_us < (gint64)AXIS_WEB_DATABASE_DISK_FULL_RECENT_S * G_USEC_PER_SEC)
		return HEALTH_DISK_FULL;
	switch (r->trouble) {
	case AXIS_DB_TROUBLE_NONE:
		return HEALTH_ANSWERING;
	case AXIS_DB_TROUBLE_REFUSED:
		return HEALTH_REFUSED;
	case AXIS_DB_TROUBLE_NO_ANSWER:
		return HEALTH_NO_ANSWER;
	case AXIS_DB_TROUBLE_DISK_FULL:
	case AXIS_DB_TROUBLE_FAILED:
	default:
		return HEALTH_FAILED;
	}
}

static HtmxNode *
health_card(const Reading *r)
{
	HtmxNode *section = card("Health");
	HtmxP *line = htmx_p_new();
	HtmxSpan *badge = htmx_span_new();
	Health health = health_of(r);
	static const gchar *const words[] = { "Answering", "Refused", "No answer", "Disk full", "Failed" };
	g_autofree gchar *said = NULL;

	htmx_element_add_class(HTMX_ELEMENT(line), "state-line");
	htmx_element_add_class(HTMX_ELEMENT(badge), "badge");
	htmx_element_add_class(HTMX_ELEMENT(badge), health == HEALTH_ANSWERING ? "badge-succeeded" : "badge-failed");
	htmx_element_set_id(HTMX_ELEMENT(badge), "database-health");
	htmx_node_set_text_content(HTMX_NODE(badge), words[health]);
	add(line, badge);
	add(section, line);

	switch (health) {
	case HEALTH_ANSWERING:
		said = g_strdup_printf("The database answered in %.0f ms.", r->ms);
		add(section, paragraph(said));
		break;
	case HEALTH_REFUSED:
		said = g_strdup_printf("The database turned the connection away: %s.", r->error);
		add(section, paragraph(said));
		add(section, paragraph("PostgreSQL is stopped or restarting, is starting up or shutting down, refuses "
			"Axis's password, or has no connection free. Its own log says which. Axis connects again by itself "
			"when it can; until then, pages and jobs that need the database fail. If PostgreSQL's log says \"No "
			"space left on device\", its disk is full: give its volume more room, then start it."));
		break;
	case HEALTH_NO_ANSWER:
		said = g_strdup_printf("Nothing came back from the database within %.1f s: %s.", r->ms / 1000.0, r->error);
		add(section, paragraph(said));
		if (r->usage.size > 0 && r->usage.in_use >= r->usage.size) {
			g_autofree gchar *busy = g_strdup_printf("Every one of the pool's %u connections was in use, so the page "
				"could not ask; the longest open transaction holds one of them.", r->usage.size);

			add(section, paragraph(busy));
		}
		add(section, paragraph("The server is paused or too busy to answer, or its host or the network between is "
			"down. Pages and jobs that need the database wait and then fail. Axis goes on by itself when it answers "
			"again."));
		break;
	case HEALTH_DISK_FULL:
		{
			g_autofree gchar *when = utc_text(r->usage.disk_full_at_us);

			said = g_strdup_printf("The database could not write, its disk being full: %s (at %s; %" G_GUINT64_FORMAT
				" refusal%s of this kind since Axis started).", r->disk_full_text != NULL ? r->disk_full_text :
				(r->error != NULL ? r->error : "no message"), when, r->usage.disk_full,
				r->usage.disk_full == 1 ? "" : "s");
			add(section, paragraph(said));
			add(section, paragraph(r->answered ? "It still answers reads now, but what Axis records fails until "
				"the disk has room." : "It does not answer now."));
			add(section, paragraph("Give the database's volume more room. PostgreSQL stops when it cannot write its "
				"log, and cannot start again until its disk has room; Axis connects again by itself when it is back. "
				"This word stays for 15 minutes after the last refusal."));
		}
		break;
	case HEALTH_FAILED:
	default:
		said = g_strdup_printf("The database answered with an error: %s.", r->error);
		add(section, paragraph(said));
		break;
	}
	return section;
}

/* ── The page ───────────────────────────────────────────────────── */

static HtmxNode *
server_card(
	const AxisWebDatabase *self,
	const Reading         *r
){
	HtmxNode *section = card("Server");
	HtmxDl *facts;
	const AxisDbSchemaReport *schema = self->schema;
	g_autofree gchar *size = NULL;
	g_autofree gchar *checksums = NULL;
	g_autofree gchar *version = NULL;
	g_autofree gchar *check = NULL;
	g_autofree gchar *at = NULL;
	g_autofree gchar *wanted = NULL;
	gint64 expected = axis_db_migrate_latest_version();
	HtmxP *link_line;
	HtmxA *link;

	if (!r->answered) {
		add(section, paragraph("Not read: the database did not answer."));
	} else {
		facts = facts_new();
		fact(facts, "PostgreSQL", r->version);
		fact(facts, "Database", r->database);
		size = axis_size_format((guint64)MAX(r->size, 0));
		fact(facts, "Size", size);
		if (g_strcmp0(r->checksums, "on") == 0)
			checksums = r->checksum_failures > 0 ?
				g_strdup_printf("On: %" G_GINT64_FORMAT " damaged page%s found since the statistics were reset; "
					"restore a backup", r->checksum_failures, r->checksum_failures == 1 ? "" : "s") :
				g_strdup("On: no damaged page found");
		else
			checksums = g_strdup("Off: PostgreSQL does not notice a page the disk damaged");
		fact(facts, "Data checksums", checksums);
		/* The newest applied migration's digits, as its file name has them
		 * ("0101", "20261203162159"). */
		at = axis_db_migration_format_version(r->schema_version);
		wanted = axis_db_migration_format_version(expected);
		version = r->schema_version == expected ?
			g_strdup_printf("%s, as this version of Axis expects", at) :
			g_strdup_printf("%s; this version of Axis expects %s", at, wanted);
		fact(facts, "Schema version", version);
		add(section, facts);
	}

	if (schema == NULL)
		check = g_strdup("No schema check was made at this start.");
	else if (schema->not_run != NULL)
		check = g_strdup_printf("The schema check at start could not be made: %s.", schema->not_run);
	else if (schema->differences->len == 0)
		check = g_strdup_printf("At this start the schema check found every object the migrations make (%u).",
			schema->checked);
	else
		check = g_strdup_printf("At this start the schema check found %u difference%s from what the migrations "
			"make.", schema->differences->len, schema->differences->len == 1 ? "" : "s");
	add(section, paragraph(check));
	link_line = htmx_p_new();
	link = htmx_a_new_with_href(AXIS_WEB_SCHEMA_PATH);
	htmx_node_set_text_content(HTMX_NODE(link), "Open Database schema");
	add(link_line, link);
	add(section, link_line);
	return section;
}

static HtmxNode *
pool_card(
	const AxisWebDatabase *self,
	const Reading         *r
){
	HtmxNode *section = card("Axis's connections");
	HtmxDl *facts = facts_new();
	g_autofree gchar *size = g_strdup_printf("%u", r->usage.size);
	g_autofree gchar *in_use = g_strdup_printf("%u", r->usage.in_use);
	g_autofree gchar *idle = g_strdup_printf("%u", r->usage.idle);
	g_autofree gchar *waiting = g_strdup_printf("%u", r->usage.waiting);
	g_autofree gchar *ran_out = g_strdup_printf("%" G_GUINT64_FORMAT, r->usage.wait_timeouts);
	guint statement = axis_db_pool_get_statement_timeout(self->pool);
	guint lock = axis_db_pool_get_lock_timeout(self->pool);
	g_autofree gchar *statement_text = statement > 0 ? g_strdup_printf("%u s for a statement", statement / 1000) :
		g_strdup("none for a statement");
	g_autofree gchar *lock_text = lock > 0 ? g_strdup_printf("%u s for a lock", lock / 1000) :
		g_strdup("none for a lock");
	g_autofree gchar *timeouts = g_strdup_printf("%s, %s", statement_text, lock_text);
	add(section, paragraph("The daemon's pool of database connections, as it is now."));
	fact(facts, "Connections at most", size);
	fact(facts, "In use", in_use);
	fact(facts, "Open and idle", idle);
	fact(facts, "Waiting for one", waiting);
	fact(facts, "Waits that ran out since Axis started", ran_out);
	fact(facts, "Timeouts", timeouts);
	add(section, facts);
	return section;
}

static HtmxNode *
transaction_card(const Reading *r)
{
	HtmxNode *section = card("Longest open transaction");
	HtmxDl *facts;
	g_autofree gchar *pid = NULL;
	g_autofree gchar *open_for = NULL;

	if (!r->answered) {
		add(section, paragraph("Not read: the database did not answer."));
		return section;
	}
	if (!r->open) {
		add(section, paragraph("No other session of this database has a transaction open."));
		return section;
	}
	facts = facts_new();
	pid = g_strdup_printf("%" G_GINT64_FORMAT, r->open_pid);
	open_for = span_text(r->open_s);
	fact(facts, "Open for", open_for);
	fact(facts, "Session", pid);
	fact(facts, "Program", g_strcmp0(r->open_app, "axis") == 0 ? "Axis" :
		*r->open_app != '\0' ? r->open_app : "(not named)");
	fact(facts, "State", *r->open_state != '\0' ? r->open_state : "(not shown)");
	fact(facts, "Waiting on", *r->open_wait != '\0' ? r->open_wait : "nothing");
	add(section, facts);
	if (r->open_s >= 600)
		add(section, paragraph("A transaction open this long holds back the cleanup of old rows (vacuum) for the "
			"whole database, and may hold locks that others wait for. If it is not Axis's, find out what it is; "
			"pg_terminate_backend() with its session ends it."));
	return section;
}

static HtmxResponse *
render(Reading *r)
{
	g_autoptr(HtmxDiv) content = htmx_div_new();
	HtmxHeading *title = htmx_h1_new();

	htmx_node_set_text_content(HTMX_NODE(title), "Database");
	add(content, title);
	add(content, axis_web_page_intro("How Axis's PostgreSQL database is doing, read when you opened this page. "
		"Reload it to read again."));
	add(content, health_card(r));
	add(content, server_card(r->self, r));
	add(content, pool_card(r->self, r));
	add(content, transaction_card(r));
	return axis_web_page_respond(r->request, "Database", HTMX_NODE(content));
}

static void
read_done(
	GObject      *source,
	GAsyncResult *result,
	gpointer      user_data
){
	Reading *r = user_data;
	g_autoptr(HtmxResponse) response = render(r);

	r->self->pending--;
	htmx_response_complete(r->deferred, response);
	reading_free(r);
}

static HtmxResponse *
handle_page(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	AxisWebDatabase *self = user_data;
	HtmxResponse *returned;
	Reading *r;
	GTask *task;

	if (self->stopping || self->pending >= MAX_READINGS) {
		HtmxResponse *busy = axis_web_error_respond(request, 503, "Busy",
			"The Database page is being read already. Try again in a few seconds.");

		htmx_response_add_header(busy, "Retry-After", "5");
		return busy;
	}
	r = g_new0(Reading, 1);
	r->self = self;
	r->request = g_object_ref(request);
	r->deferred = htmx_response_new_deferred();
	returned = g_object_ref(r->deferred);
	self->pending++;
	g_mutex_lock(&self->lock);
	self->in_flight++;
	g_mutex_unlock(&self->lock);
	task = g_task_new(NULL, NULL, read_done, r);
	g_task_set_task_data(task, r, NULL);
	g_task_run_in_thread(task, read_thread);
	g_object_unref(task);
	return returned;
}

/* ── Lifetime ───────────────────────────────────────────────────── */

static void
database_free(gpointer data)
{
	AxisWebDatabase *self = data;

	axis_web_database_stop(self);
	g_mutex_clear(&self->lock);
	g_cond_clear(&self->idle);
	g_free(self);
}

AxisWebDatabase *
axis_web_database_register(
	AxisWeb                  *web,
	AxisDbPool               *pool,
	const AxisDbSchemaReport *schema
){
	AxisWebDatabase *self;

	g_return_val_if_fail(web != NULL && pool != NULL, NULL);

	self = g_new0(AxisWebDatabase, 1);
	self->pool = pool;
	self->schema = schema;
	self->read_ms = AXIS_WEB_DATABASE_READ_MS;
	g_mutex_init(&self->lock);
	g_cond_init(&self->idle);
	axis_web_keep(web, self, database_free);
	axis_web_route_full(web, HTMX_METHOD_GET, AXIS_WEB_DATABASE_PATH, AXIS_WEB_ROUTE_ADMIN, handle_page, self);
	return self;
}

void
axis_web_database_stop(AxisWebDatabase *self)
{
	g_return_if_fail(self != NULL);

	self->stopping = TRUE;
	g_mutex_lock(&self->lock);
	while (self->in_flight > 0)
		g_cond_wait(&self->idle, &self->lock);
	g_mutex_unlock(&self->lock);
	/* Their pages are on their way to the main loop: deliver them. */
	while (self->pending > 0)
		g_main_context_iteration(NULL, TRUE);
}

void
axis_web_database_set_read_timeout(
	AxisWebDatabase *self,
	guint            timeout_ms
){
	g_return_if_fail(self != NULL && timeout_ms > 0);

	self->read_ms = timeout_ms;
}
