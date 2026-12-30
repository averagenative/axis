/*
 * test-plugin-events.c - each event, from the change that makes it
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * A row is put there without its foreign keys, the change is made by SQL as
 * the layers make it, and what the trigger wrote is compared.  The same
 * changes are made in a transaction that is rolled back, and made again where
 * they change nothing: neither writes an event.
 *
 * The notices of "Needs attention" are not rows: their events are written
 * by attention_tell() (data/migrations/0102_attention_told.sql), which the
 * board calls with what a reading found.  Its cases call it as the board
 * does, with the board's notices, what its sources could not know, whether
 * the reading was whole, and the times; tests/test-web-attention.c has the
 * board call it.
 */

#include <string.h>

#include <libpq-fe.h>

#include "axis-test-case.h"
#include "axis-test-plugin.h"

AXIS_TEST_PLUGIN_MAIN;

typedef AxisTestPlugins Fixture;

static void
run(Fixture *fx, const gchar *sql)
{
	PGconn *conn = PQconnectdb(axis_test_db_get_url(fx->db));
	PGresult *result = PQexec(conn, sql);

	/* Several statements at once, which the pool does not send. */
	if (PQresultStatus(result) != PGRES_COMMAND_OK && PQresultStatus(result) != PGRES_TUPLES_OK)
		g_error("%s: %s", sql, PQerrorMessage(conn));
	PQclear(result);
	PQfinish(conn);
}

/* Without foreign keys (and without triggers). */
static void
put(Fixture *fx, const gchar *sql)
{
	g_autofree gchar *all = g_strdup_printf("SET session_replication_role = replica; %s; SET session_replication_role ="
		" origin", sql);

	run(fx, all);
}

#define MEDIA \
	"INSERT INTO volume (id, uuid, name, path, mount_root, state, total_bytes, free_bytes, available_bytes) OVERRIDING SYSTEM VALUE" \
	" VALUES (1, '00000000-0000-4000-8000-000000000001', 'Disk one', '/media/one', true, 'online', 1000000, 900000, 900000);" \
	"INSERT INTO library_root (id, volume_id, rel_path, name, media_type) OVERRIDING SYSTEM VALUE" \
	" VALUES (1, 1, 'films', 'Movies', 'movies');" \
	"INSERT INTO meta_title (id, provider, provider_id, kind, title, year, name_keys) OVERRIDING SYSTEM VALUE" \
	" VALUES (1, 'tmdb', '99', 'film', 'The Lantern Keepers', 2031, '');" \
	"INSERT INTO meta_external_id (kind, scheme, value, title_id) VALUES ('film', 'imdb', 'tt0000001', 1)"

/* A row here is only as whole as the trigger needs it: the checks of the
 * tables are held by the tests of the layers that write them. */
#define LOOSEN \
	"DO $$ DECLARE r record; BEGIN FOR r IN SELECT conrelid::regclass AS t, conname FROM pg_constraint WHERE contype" \
	" IN ('c', 'f') AND connamespace = 'public'::regnamespace AND conrelid::regclass::text NOT LIKE 'plugin%' LOOP" \
	" EXECUTE format('ALTER TABLE %s DROP CONSTRAINT %I', r.t, r.conname); END LOOP;" \
	" FOR r IN SELECT attrelid::regclass AS t, attname FROM pg_attribute a JOIN pg_class c ON c.oid = attrelid WHERE" \
	" relkind = 'r' AND relnamespace = 'public'::regnamespace AND attnum > 0 AND attnotnull AND attidentity = ''" \
	" AND relname NOT LIKE 'plugin%' AND NOT EXISTS (SELECT 1 FROM pg_index i WHERE i.indrelid = attrelid AND" \
	" i.indisprimary AND attnum = ANY (i.indkey)) LOOP EXECUTE format('ALTER TABLE %s ALTER COLUMN %I DROP NOT NULL'," \
	" r.t, r.attname); END LOOP; END $$"

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	if (!axis_test_plugins_setup(fx))
		return;
	run(fx, "INSERT INTO plugin (id) VALUES ('listener')");
	put(fx, MEDIA);
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	axis_test_plugins_teardown(fx);
}

AXIS_TEST_DB_CASES(Fixture, fx->db != NULL)

static void
listen_to_all(Fixture *fx)
{
	g_autoptr(GString) sql = NULL;
	const AxisPluginEventInfo *events;
	guint n;
	guint i;

	events = axis_plugin_catalogue_events(&n);
	sql = g_string_new("INSERT INTO plugin_subscription VALUES ");
	for (i = 0; i < n; i++)
		g_string_append_printf(sql, "%s('%s', 'listener')", i > 0 ? ", " : "", events[i].name);
	run(fx, sql->str);
}

/* The events there are, and none is left. */
static void
events_are(Fixture *fx, const gchar *want)
{
	g_autofree gchar *got = axis_test_db_query(fx->db, "SELECT coalesce(string_agg(event, ' ' ORDER BY id), '') FROM"
		" plugin_event");

	if (strcmp(got, want) != 0)
		g_error("expected the events \"%s\", there are \"%s\"", want, got);
	/* Each has its delivery, and carries nothing the catalogue does not
	 * name. */
	{
		g_autofree gchar *deliveries = axis_test_db_query(fx->db, "SELECT (SELECT count(*) FROM plugin_event) ="
			" (SELECT count(*) FROM plugin_delivery)");
		g_autofree gchar *pairs = axis_test_db_query(fx->db, "SELECT coalesce(string_agg(DISTINCT event || ' ' || k, ','), '')"
			" FROM plugin_event, jsonb_object_keys(fields) k");
		g_auto(GStrv) list = g_strsplit(pairs, ",", -1);
		guint i;

		g_assert_cmpstr(deliveries, ==, "t");
		for (i = 0; list[i] != NULL && *list[i] != '\0'; i++) {
			g_auto(GStrv) pair = g_strsplit(list[i], " ", 2);
			const AxisPluginEventInfo *info = axis_plugin_catalogue_event(pair[0]);

			g_assert_nonnull(info);
			if (!axis_plugin_catalogue_has(info->fields, pair[1]))
				g_error("%s carries %s, which the catalogue does not have", pair[0], pair[1]);
		}
	}
	run(fx, "DELETE FROM plugin_delivery; DELETE FROM plugin_event");
}

/* What @sql reads first in the database is @want. */
static void
told_is(Fixture *fx, const gchar *sql, const gchar *want)
{
	g_autofree gchar *got = axis_test_db_query(fx->db, sql);

	g_assert_cmpstr(got, ==, want);
}

static void
field_is(Fixture *fx, const gchar *field, const gchar *want)
{
	g_autofree gchar *sql = g_strdup_printf("SELECT fields->>'%s' FROM plugin_event ORDER BY id DESC LIMIT 1", field);
	g_autofree gchar *got = axis_test_db_query(fx->db, sql);

	g_assert_cmpstr(got, ==, want);
}

static gint
compare_names(
	gconstpointer a,
	gconstpointer b
){
	return strcmp(*(const gchar *const *)a, *(const gchar *const *)b);
}

/* ── The table ──────────────────────────────────────────────────── */

typedef struct
{
	const gchar *name;
	const gchar *put;     /* what is there before */
	const gchar *change;
	const gchar *events;
	const gchar *again;   /* the same change, that changes nothing (nullable) */
} Case;

#define DOWNLOAD(state, more) \
	"INSERT INTO download (id, client_id, client_name, module, title_id, title_label, release_name, protocol, source, state, client_ref," \
	" size_bytes, done_bytes, volume_id, rel_path) OVERRIDING SYSTEM VALUE VALUES (5, 1, 'Client one', 'movies', 1," \
	" 'The Lantern Keepers', 'The.Lantern.Keepers.2031', 'torrent', 'Indexer one', '" state "', 'ref', 1000, 0, " more ")"
#define GRAB \
	"INSERT INTO movie (id, title_id, root_id, quality_profile_id) OVERRIDING SYSTEM VALUE VALUES (3, 1, 1, 1);" \
	"INSERT INTO movie_grab (id, movie_id, release_name, protocol, source_id, indexer, name_key, why) OVERRIDING SYSTEM VALUE" \
	" VALUES (4, 3, 'The.Lantern.Keepers.2031', 'torrent', 1, 'Indexer one', 'key', 'why')"
#define IMPORT(state) \
	"INSERT INTO import (id, module, title_id, title_label, download_id, release_name, protocol, source_path, state) OVERRIDING SYSTEM VALUE" \
	" VALUES (6, 'movies', 1, 'The Lantern Keepers', 5, 'The.Lantern.Keepers.2031', 'torrent', 'x', '" state "')"

#define CONVERSION(state) \
	"INSERT INTO conversion_profile_revision (id, name) OVERRIDING SYSTEM VALUE VALUES (9, 'Space saver');" \
	"INSERT INTO conversion (id, root_id, volume_id, root_path, rel_path, revision_id, state, src_size, output_size, outcome)" \
	" OVERRIDING SYSTEM VALUE VALUES (10, 1, 1, 'films', 'a/b.mkv', 9, '" state "', 1000, 400, 'replace')"
#define TO(state) "UPDATE conversion SET state = '" state "'"
#define RECYCLE(state) \
	"INSERT INTO import_recycle (id, volume_id, original_path, recycle_path, state, label, size) OVERRIDING SYSTEM VALUE VALUES" \
	" (11, 1, 'films/a.mkv', '.recycle/a.mkv', '" state "', 'The Lantern Keepers', 5)"
#define REQUEST(decision) \
	"INSERT INTO request (id, public_id, kind, title_id, decision, requested_name) OVERRIDING SYSTEM VALUE VALUES" \
	" (12, 'abc', 'movie', 1, '" decision "', 'a person')"
#define SCAN "INSERT INTO library_scan (id, root_id, status, files) OVERRIDING SYSTEM VALUE VALUES (13, 1, 'running', 5)"
#define IDENTITY(state, title) \
	"INSERT INTO library_identity (id, root_id, rel_path, state, title_id) OVERRIDING SYSTEM VALUE VALUES (14, 1, 'a', '" state \
	"', " title ")"

/* What the board gives attention_tell(): its notices, what its sources could
 * not know yet, whether every source was read, and when it started (the
 * reading is now, the quiet time five minutes, the settle time an hour); and
 * the reasons of the notices it is about to tell ended (TELL_WHY). */
#define TELL_WHY(items, unknown, whole, started, reasons) \
	"SELECT attention_tell('" items "', '" unknown "', " whole ", now(), " started ", interval '5 minutes'," \
	" interval '1 hour', '" reasons "')"
#define TELL(items, unknown, whole, started) TELL_WHY(items, unknown, whole, started, "[]")
#define LONG_AGO "now() - interval '2 hours'"
/* The disk Attic, with id 3, offline. */
#define ATTIC(severity, count) \
	"{\"kind\": \"volume.offline\", \"subject\": \"3\", \"severity\": " severity ", \"count\": " count "," \
	" \"since\": 1964994600, \"text\": \"The disk Attic has been offline for 10 minutes.\", \"name\": \"Attic\"," \
	" \"link\": \"/storage/volumes/3\"}"
/* The indexers' notice of "3 indexers are failing". */
#define INDEXERS(severity, count) \
	"{\"kind\": \"indexer.failing\", \"subject\": \"\", \"severity\": " severity ", \"count\": " count "," \
	" \"since\": null, \"text\": \"Indexers are failing.\", \"link\": \"/indexers\"}"
/* A row of what was told: @severity, told @told ago, gone since @gone ago
 * (NULL: on the board). */
#define TOLD(kind, subject, severity, told, gone) \
	"INSERT INTO attention_told (kind, subject, severity, count, text, link, since, told_at, gone_since) VALUES ('" kind \
	"', '" subject "', " severity ", 1, 'The disk Attic has been offline for 25 minutes.', '/storage/volumes/3'," \
	" 1964994600, now() - interval '" told "', " gone ")"

static const Case cases[] = {
	{ "conversion/queued", "SELECT 1", CONVERSION("queued"), "conversion.queued", NULL },
	{ "conversion/started", CONVERSION("queued"), TO("encoding"), "conversion.started", TO("encoding") },
	{ "conversion/encoded", CONVERSION("encoding"), TO("verifying"), "conversion.encoded", NULL },
	{ "conversion/placing", CONVERSION("verifying"), TO("placing"), "", NULL },
	{ "conversion/finished", CONVERSION("placing"), TO("done"), "conversion.finished", TO("done") },
	{ "conversion/failed", CONVERSION("encoding"), TO("failed"), "conversion.failed", NULL },
	{ "conversion/cancelled", CONVERSION("encoding"), TO("cancelled"), "conversion.failed", NULL },
	{ "conversion/rejected", CONVERSION("verifying"), TO("rejected"), "conversion.rejected", NULL },
	{ "conversion/refused", CONVERSION("queued"), TO("refused"), "conversion.rejected", NULL },
	{ "run/started", "INSERT INTO conversion_run (id, state) OVERRIDING SYSTEM VALUE VALUES (1, 'ready')",
	  "UPDATE conversion_run SET state = 'running'", "conversion.run-started", "UPDATE conversion_run SET state = 'running'" },
	{ "run/paused", "INSERT INTO conversion_run (id, state) OVERRIDING SYSTEM VALUE VALUES (1, 'running')",
	  "UPDATE conversion_run SET state = 'paused'", "conversion.run-paused", NULL },
	{ "run/resumed", "INSERT INTO conversion_run (id, state) OVERRIDING SYSTEM VALUE VALUES (1, 'paused')",
	  "UPDATE conversion_run SET state = 'running'", "", NULL },
	{ "run/finished", "INSERT INTO conversion_run (id, state) OVERRIDING SYSTEM VALUE VALUES (1, 'running')",
	  "UPDATE conversion_run SET state = 'finished'", "conversion.run-finished", NULL },
	/* A statement over many rows: an event for each. */
	{ "run/skipped", "INSERT INTO conversion_run_entry (id, run_id, root_id, rel_path, state) OVERRIDING SYSTEM VALUE SELECT n, 1,"
	  " 1, 'a' || n, 'waiting' FROM generate_series(1, 3) n", "UPDATE conversion_run_entry SET state = 'skipped'",
	  "conversion.skipped conversion.skipped conversion.skipped", "UPDATE conversion_run_entry SET state = 'skipped'" },
	/* A file a standing run left out when it picked it up; one a first list
	 * left out (no added_at) tells nothing. */
	{ "run/left-out", "INSERT INTO library_file (id, root_id, rel_path) OVERRIDING SYSTEM VALUE VALUES (2, 1, 'a/b.mkv')",
	  "INSERT INTO conversion_run_excluded (run_id, reason, file_id, size, added_at) VALUES (1, 'hdr_uncertain', 2, 10,"
	  " now())", "conversion.skipped", NULL },
	{ "run/listed-out", "INSERT INTO library_file (id, root_id, rel_path) OVERRIDING SYSTEM VALUE VALUES (2, 1, 'a/b.mkv')",
	  "INSERT INTO conversion_run_excluded (run_id, reason, file_id, size) VALUES (1, 'hdr_uncertain', 2, 10)", "",
	  NULL },
	{ "file/linked", IMPORT("running") "; INSERT INTO import_file (id, import_id) OVERRIDING SYSTEM VALUE VALUES (1, 6);"
	  " INSERT INTO library_file (id, root_id, rel_path) OVERRIDING SYSTEM VALUE VALUES (2, 1, 'a/b.mkv')",
	  "UPDATE import_file SET library_file_id = 2", "file.linked", "UPDATE import_file SET library_file_id = 2" },
	{ "file/recycled", RECYCLE("moving"), "UPDATE import_recycle SET state = 'kept'", "file.recycled",
	  "UPDATE import_recycle SET state = 'kept'" },
	{ "file/purged", RECYCLE("kept"), "UPDATE import_recycle SET state = 'removed'", "file.purged", NULL },
	{ "file/restored", RECYCLE("restoring"), "UPDATE import_recycle SET state = 'restored'", "file.restored", NULL },
	{ "file/gone", RECYCLE("kept"), "UPDATE import_recycle SET state = 'gone'", "", NULL },
	{ "file/renamed", "SELECT 1", "INSERT INTO library_rename (root_id, dir_path, from_name, to_name, file_id) VALUES (1, 'a',"
	  " 'old.mkv', 'new.mkv', 2)", "file.renamed", NULL },
	{ "request/made", "SELECT 1", REQUEST("waiting"), "request.made", NULL },
	{ "request/made-approved", "SELECT 1", REQUEST("approved"), "request.made request.approved", NULL },
	{ "request/approved", REQUEST("waiting"), "UPDATE request SET decision = 'approved'", "request.approved",
	  "UPDATE request SET decision = 'approved'" },
	{ "request/declined", REQUEST("waiting"), "UPDATE request SET decision = 'declined'", "request.declined", NULL },
	{ "request/withdrawn", REQUEST("waiting"), "UPDATE request SET decision = 'withdrawn'", "request.withdrawn", NULL },
	{ "request/placed", REQUEST("approved"), "UPDATE request SET added_at = now()", "request.placed",
	  "UPDATE request SET added_at = now()" },
	/* Made by another trigger, when the movie goes. */
	{ "request/removed", REQUEST("approved") "; UPDATE request SET added_at = now(), movie_id = 3",
	  "UPDATE request SET movie_id = NULL", "request.removed", NULL },
	{ "scan/started", "SELECT 1", SCAN, "library.scan-started", NULL },
	{ "scan/finished", SCAN, "UPDATE library_scan SET status = 'complete'", "library.scan-finished",
	  "UPDATE library_scan SET status = 'complete'" },
	{ "scan/incomplete", SCAN, "UPDATE library_scan SET status = 'incomplete'", "library.scan-incomplete", NULL },
	{ "identity/linked", IDENTITY("review", "NULL"), "UPDATE library_identity SET state = 'linked', title_id = 1",
	  "library.identified", "UPDATE library_identity SET state = 'linked', title_id = 1" },
	{ "identity/review", "SELECT 1", IDENTITY("review", "NULL"), "library.needs-review", NULL },
	{ "identity/waiting", "SELECT 1", IDENTITY("waiting", "NULL"), "", NULL },
	{ "worker/registered", "INSERT INTO worker (id, name) OVERRIDING SYSTEM VALUE VALUES (1, 'worker-one')",
	  "UPDATE worker SET registered_at = now()", "worker.registered", "UPDATE worker SET registered_at = now()" },
	{ "youtube/wanted", "INSERT INTO youtube_video (video_id, state, title) VALUES ('v', 'listed', 'A film')",
	  "UPDATE youtube_video SET state = 'wanted'", "youtube.wanted", NULL },
	{ "youtube/fetched", "INSERT INTO youtube_video (video_id, state, title) VALUES ('v', 'fetching', 'A film')",
	  "UPDATE youtube_video SET state = 'fetched'", "youtube.fetched", "UPDATE youtube_video SET state = 'fetched'" },
	{ "youtube/failed", "INSERT INTO youtube_video (video_id, state, title) VALUES ('v', 'fetching', 'A film')",
	  "UPDATE youtube_video SET state = 'failed'", "youtube.failed", NULL },
	{ "login", "INSERT INTO app_user (id, username) OVERRIDING SYSTEM VALUE VALUES (1, 'root')",
	  "INSERT INTO web_session (token_hash, user_id, kind, client_address) VALUES ('x', 1, 'web', '192.0.2.1')", "system.login",
	  NULL },
	{ "download/started", DOWNLOAD("queued", "NULL, NULL"), "UPDATE download SET state = 'downloading'",
	  "download.started", "UPDATE download SET state = 'downloading'" },
	{ "download/resumed", DOWNLOAD("paused", "NULL, NULL"), "UPDATE download SET state = 'downloading'", "", NULL },
	{ "download/finished", DOWNLOAD("downloading", "1, 'done/film'"), "UPDATE download SET state = 'completed'",
	  "download.finished", "UPDATE download SET state = 'completed', updated_at = now()" },
	{ "download/failed", DOWNLOAD("downloading", "NULL, NULL"), "UPDATE download SET state = 'failed', message = 'no'",
	  "download.failed", NULL },
	{ "download/removed", DOWNLOAD("downloading", "NULL, NULL"), "UPDATE download SET state = 'removed'", "download.removed",
	  NULL },
	{ "download/gone", DOWNLOAD("downloading", "NULL, NULL"), "UPDATE download SET state = 'gone'", "download.gone", NULL },
	{ "download/stalled", DOWNLOAD("downloading", "NULL, NULL"), "UPDATE download SET stalled = true", "download.stalled",
	  "UPDATE download SET stalled = true" },
	{ "download/progress", DOWNLOAD("downloading", "NULL, NULL"), "UPDATE download SET done_bytes = 150", "download.progress",
	  "UPDATE download SET done_bytes = 199" },
	{ "download/no-progress", DOWNLOAD("downloading", "NULL, NULL"), "UPDATE download SET done_bytes = 99", "", NULL },
	{ "download/imported", DOWNLOAD("completed", "1, 'x'"), "UPDATE download SET state = 'imported'", "", NULL },
	{ "grab/decided", "SELECT 1", GRAB, "title.added grab.decided", NULL },
	{ "grab/sent", GRAB, "UPDATE movie_grab SET sent_at = now()", "grab.sent", "UPDATE movie_grab SET sent_at = now()" },
	{ "grab/failed", GRAB, "UPDATE movie_grab SET closed_at = now(), close_reason = 'failed'", "grab.failed", NULL },
	{ "grab/replaced", GRAB, "UPDATE movie_grab SET closed_at = now(), close_reason = 'replaced'", "grab.replaced", NULL },
	{ "grab/imported", GRAB, "UPDATE movie_grab SET closed_at = now(), close_reason = 'imported'", "", NULL },
	{ "import/started", IMPORT("waiting"), "UPDATE import SET state = 'running'", "import.started",
	  "UPDATE import SET state = 'running'" },
	{ "import/finished", IMPORT("running"), "UPDATE import SET state = 'imported', finished_at = now()", "import.finished", NULL },
	{ "import/upgraded", IMPORT("running"), "UPDATE import SET state = 'imported', finished_at = now(), upgrade = true",
	  "import.finished import.upgraded", NULL },
	{ "import/partial", IMPORT("running"), "UPDATE import SET state = 'partial', finished_at = now()", "import.partial", NULL },
	{ "import/blocked", IMPORT("running"), "UPDATE import SET state = 'blocked', reason = 'name', reason_text = 'x'",
	  "import.needs-review", "UPDATE import SET state = 'blocked', reason = 'name'" },
	{ "import/dismissed", IMPORT("running"), "UPDATE import SET state = 'dismissed', finished_at = now()", "import.dismissed",
	  NULL },
	{ "import/waiting", IMPORT("running"), "UPDATE import SET state = 'waiting', reason = 'disk', reason_text = 'x'",
	  "import.waiting", "UPDATE import SET state = 'waiting', reason = 'disk'" },
	{ "title/edited", GRAB, "UPDATE movie SET monitored = NOT monitored", "title.edited", NULL },
	{ "title/removed", GRAB, "DELETE FROM movie_grab; DELETE FROM movie", "title.removed", NULL },
	{ "season/monitored", "INSERT INTO series_season (id, series_id, number, monitored) OVERRIDING SYSTEM VALUE VALUES"
	  " (1, 8, 1, true); INSERT INTO series (id, title_id, root_id, quality_profile_id, episode_source) OVERRIDING SYSTEM VALUE VALUES"
	  " (8, 1, 1, 1, 'tmdb')", "UPDATE series_season SET monitored = false", "title.monitored",
	  "UPDATE series_season SET monitored = false" },
	{ "episodes/added", "INSERT INTO series (id, title_id, root_id, quality_profile_id, episode_source) OVERRIDING SYSTEM VALUE VALUES"
	  " (8, 1, 1, 1, 'tmdb'); INSERT INTO series_season (id, series_id, number, monitored) OVERRIDING SYSTEM VALUE VALUES"
	  " (1, 8, 1, true)", "INSERT INTO series_episode (series_id, season_number, number, monitored, source) SELECT 8, 1, n, true, 'tmdb' FROM"
	  " generate_series(1, 10) n", "title.episodes", NULL },
	{ "disk/offline", "SELECT 1", "UPDATE volume SET state = 'offline', state_reason = 'not_mounted'", "disk.offline",
	  "UPDATE volume SET state = 'offline', last_checked_at = now()" },
	{ "disk/back", "UPDATE volume SET state = 'offline', state_reason = 'not_mounted'",
	  "UPDATE volume SET state = 'online', state_reason = 'none'", "disk.back", NULL },
	{ "disk/read-only", "SELECT 1", "UPDATE volume SET state = 'read_only'", "", NULL },
	{ "disk/low", "SELECT 1", "UPDATE volume SET available_bytes = 49999", "disk.low",
	  "UPDATE volume SET available_bytes = 30000" },
	{ "job/failed", "INSERT INTO job (id, kind, queue, state, max_attempts) OVERRIDING SYSTEM VALUE VALUES (1, 'x.y', 'q',"
	  " 'queued', 1)", "UPDATE job SET state = 'failed', finished_at = now(), last_error = 'no'", "job.failed",
	  "UPDATE job SET state = 'failed'" },
	{ "setting/changed", "SELECT 1", "INSERT INTO setting (key, value) VALUES ('meta.key', '\"hunter2\"')",
	  "settings.changed", NULL },
	{ "setting/removed", "INSERT INTO setting (key, value) VALUES ('meta.key', '\"hunter2\"')", "DELETE FROM setting",
	  "settings.changed", "DELETE FROM setting" },
	{ "indexer/failing", "INSERT INTO indexer_source (id, name, kind, address, base_path, protocol) OVERRIDING SYSTEM VALUE"
	  " VALUES (1, 'Indexer one', 'torznab', 'http://indexer.example.com', '', 'torrent')",
	  "UPDATE indexer_source SET not_working_since = now(), state = 'failing'", "indexer.failing",
	  "UPDATE indexer_source SET not_working_since = now()" },
	{ "indexer/recovered", "INSERT INTO indexer_source (id, name, kind, address, base_path, protocol, not_working_since)"
	  " OVERRIDING SYSTEM VALUE VALUES (1, 'Indexer one', 'torznab', 'http://indexer.example.com', '', 'torrent', now())",
	  "UPDATE indexer_source SET not_working_since = NULL, state = 'ok'", "indexer.recovered", NULL },
	{ "client/failing", "INSERT INTO download_client (id, name, kind, address, base_path, category) OVERRIDING SYSTEM VALUE"
	  " VALUES (1, 'Client one', 'deluge', 'http://client.example.com', '', 'axis')",
	  "UPDATE download_client SET not_working_since = now(), state = 'unreachable'", "client.failing", NULL },
	{ "client/recovered", "INSERT INTO download_client (id, name, kind, address, base_path, category, not_working_since)"
	  " OVERRIDING SYSTEM VALUE VALUES (1, 'Client one', 'deluge', 'http://client.example.com', '', 'axis', now())",
	  "UPDATE download_client SET not_working_since = NULL, state = 'ok'", "client.recovered", NULL },
	/* A notice with no row is raised; the board as it is again tells
	 * nothing. */
	{ "attention-raised", "SELECT 1", TELL("[" ATTIC("3", "1") "]", "[]", "true", LONG_AGO), "attention.raised",
	  TELL("[" ATTIC("3", "1") "]", "[]", "true", LONG_AGO) },
	/* A level that rises is raised again; one that drops, and a number that
	 * grows, tell nothing. */
	{ "attention-level", TOLD("indexer.failing", "", "1", "1 hour", "NULL"),
	  TELL("[" INDEXERS("3", "3") "]", "[]", "true", LONG_AGO), "attention.raised",
	  TELL("[" INDEXERS("2", "4") "]", "[]", "true", LONG_AGO) },
	/* Told at the highest level: a drop tells nothing, and a rise back to the
	 * level that was told tells nothing again. */
	{ "attention-drop-rise", TOLD("indexer.failing", "", "3", "1 hour", "NULL"),
	  TELL("[" INDEXERS("1", "5") "]", "[]", "true", LONG_AGO), "",
	  TELL("[" INDEXERS("3", "6") "]", "[]", "true", LONG_AGO) },
	/* Gone for the quiet time: ended, with its last sentence.  Gone for
	 * less: nothing, and again nothing. */
	{ "attention-ended", TOLD("volume.offline", "3", "3", "1 day", "now() - interval '6 minutes'") ";"
	  TOLD("volume.offline", "4", "3", "1 day", "now() - interval '2 minutes'"),
	  TELL("[]", "[]", "true", LONG_AGO), "attention.ended", TELL("[]", "[]", "true", LONG_AGO) },
	/* Ended with the reason the board gave for it; one given for a notice
	 * that does not end is not used. */
	{ "attention-ended-reason", TOLD("volume.offline", "3", "3", "1 day", "now() - interval '6 minutes'") ";"
	  TOLD("volume.offline", "4", "3", "1 day", "now() - interval '2 minutes'"),
	  TELL_WHY("[]", "[]", "true", LONG_AGO, "[{\"kind\": \"volume.offline\", \"subject\": \"4\", \"reason\":"
	  " \"The disk Cellar is online again.\", \"stands_alone\": true}, {\"kind\": \"volume.offline\", \"subject\":"
	  " \"3\", \"reason\": \"The disk Attic is online again, after 15 minutes offline.\", \"stands_alone\": true}]"),
	  "attention.ended", NULL },
	/* A reason that does not stand alone says so; one with no word of it
	 * does not stand alone either, nor does an empty one. */
	{ "attention-ended-not-alone", TOLD("volume.offline", "3", "3", "1 day", "now() - interval '6 minutes'") ";"
	  TOLD("volume.offline", "4", "3", "1 day", "now() - interval '6 minutes'") ";"
	  TOLD("volume.offline", "5", "3", "1 day", "now() - interval '6 minutes'"),
	  TELL_WHY("[]", "[]", "true", LONG_AGO, "[{\"kind\": \"volume.offline\", \"subject\": \"3\", \"reason\":"
	  " \"The disk was removed from Axis.\", \"stands_alone\": false}, {\"kind\": \"volume.offline\", \"subject\":"
	  " \"4\", \"reason\": \"The disk was removed from Axis.\"}, {\"kind\": \"volume.offline\", \"subject\":"
	  " \"5\", \"reason\": \"\", \"stands_alone\": true}]"), "attention.ended attention.ended attention.ended", NULL },
	/* A reading that was not whole, and a kind that is not known, end
	 * nothing. */
	{ "attention-not-whole", TOLD("volume.offline", "3", "3", "1 day", "now() - interval '6 minutes'"),
	  TELL("[]", "[]", "false", LONG_AGO), "",
	  TELL("[]", "[{\"kind\": \"volume.offline\", \"subject\": null}]", "true", LONG_AGO) },
	/* Told before this start: not ended before the settle time. */
	{ "attention-settle", TOLD("volume.offline", "3", "3", "2 hours", "now() - interval '10 minutes'"),
	  TELL("[]", "[]", "true", "now() - interval '30 minutes'"), "", NULL }
};

/* Whatever breaks in a trigger, the change it watches is made: here, what it
 * calls is gone, and what it writes to. */
static void
test_never_fails(Fixture *fx, gconstpointer data)
{
	static const gchar *const breakage[] = {
		"CREATE OR REPLACE FUNCTION plugin_emit(p_event text, p_entity text, p_title bigint, p_fields jsonb) RETURNS void"
			" LANGUAGE plpgsql AS $$ BEGIN RAISE EXCEPTION 'on purpose'; END $$",
		"DROP FUNCTION plugin_emit(text, text, bigint, jsonb)"
	};
	guint i;
	guint k;

	(void)data;
	listen_to_all(fx);
	for (i = 0; i < G_N_ELEMENTS(breakage); i++) {
		run(fx, breakage[i]);
		for (k = 0; k < G_N_ELEMENTS(cases); k++) {
			g_autofree gchar *sql = g_strdup_printf("BEGIN; SET LOCAL session_replication_role = replica; %s;"
				" SET LOCAL session_replication_role = origin; %s; ROLLBACK", cases[k].put, cases[k].change);

			/* attention_tell() is no trigger, and watches no change: it
			 * fails with its caller, so that what was told and its event are
			 * both there or neither is, and the board tries again. */
			if (g_str_has_prefix(cases[k].name, "attention-"))
				continue;
			/* run() fails the test when a statement does. */
			run(fx, sql);
		}
	}
}

static void
test_case(Fixture *fx, gconstpointer data)
{
	const Case *c = data;
	g_autofree gchar *rolled = g_strdup_printf("BEGIN; %s; ROLLBACK", c->change);

	put(fx, c->put);
	/* Nobody asked: nothing. */
	if (c->again != NULL || strcmp(c->put, "SELECT 1") != 0) {
		run(fx, rolled);
		events_are(fx, "");
	}
	listen_to_all(fx);
	run(fx, rolled);
	events_are(fx, "");
	run(fx, c->change);
	if (strcmp(c->name, "download/finished") == 0) {
		field_is(fx, "title", "The Lantern Keepers");
		field_is(fx, "title_kind", "movie");
		field_is(fx, "year", "2031");
		field_is(fx, "imdb_id", "tt0000001");
		field_is(fx, "download_path", "/media/one/done/film");
		field_is(fx, "client", "Client one");
		field_is(fx, "old_state", "downloading");
		field_is(fx, "state", "completed");
	} else if (strcmp(c->name, "run/left-out") == 0) {
		field_is(fx, "file_id", "2");
		field_is(fx, "reason", "hdr_uncertain");
		field_is(fx, "size_bytes", "10");
		field_is(fx, "error", NULL);
	} else if (strcmp(c->name, "run/skipped") == 0) {
		field_is(fx, "file_id", NULL);
	} else if (strcmp(c->name, "download/progress") == 0) {
		field_is(fx, "percent", "15");
	} else if (strcmp(c->name, "episodes/added") == 0) {
		field_is(fx, "episodes", "1,2,3,4,5,6,7,8,9,10");
	} else if (strcmp(c->name, "setting/changed") == 0) {
		field_is(fx, "setting", "meta.key");
		{
			g_autofree gchar *all = axis_test_db_query(fx->db, "SELECT string_agg(fields::text, '') FROM plugin_event");

			g_assert_null(strstr(all, "hunter2"));
		}
	} else if (strcmp(c->name, "disk/low") == 0) {
		field_is(fx, "free_bytes", "49999");
	} else if (strcmp(c->name, "attention-raised") == 0) {
		field_is(fx, "notice", "volume.offline");
		field_is(fx, "subject", "3");
		field_is(fx, "text", "The disk Attic has been offline for 10 minutes.");
		field_is(fx, "link", "/storage/volumes/3");
		field_is(fx, "count", "1");
		field_is(fx, "since", "1964994600");
		field_is(fx, "state", "not-working");
		field_is(fx, "old_state", NULL);
		/* Only an end has a reason. */
		field_is(fx, "reason", NULL);
		field_is(fx, "reason_stands_alone", NULL);
		/* The name its sentence drew as a name is kept, for the end. */
		told_is(fx, "SELECT name FROM attention_told", "Attic");
		told_is(fx, "SELECT entity FROM plugin_event", "attention:volume.offline/3");
		told_is(fx, "SELECT kind || ' ' || subject || ' ' || severity || ' ' || count || ' ' || (gone_since IS NULL) FROM"
			" attention_told", "volume.offline 3 3 1 true");
	} else if (strcmp(c->name, "attention-level") == 0) {
		field_is(fx, "state", "not-working");
		field_is(fx, "old_state", "worth-a-look");
		field_is(fx, "count", "3");
	} else if (strcmp(c->name, "attention-ended") == 0) {
		field_is(fx, "subject", "3");
		field_is(fx, "text", "The disk Attic has been offline for 25 minutes.");
		field_is(fx, "state", "ended");
		field_is(fx, "old_state", "not-working");
		/* No reason was given: an empty one, which says so, and does not
		 * stand alone. */
		field_is(fx, "reason", "");
		field_is(fx, "reason_stands_alone", "false");
		told_is(fx, "SELECT string_agg(subject, ' ' ORDER BY subject) FROM attention_told", "4");
	} else if (strcmp(c->name, "attention-ended-reason") == 0) {
		field_is(fx, "subject", "3");
		field_is(fx, "reason", "The disk Attic is online again, after 15 minutes offline.");
		field_is(fx, "reason_stands_alone", "true");
		field_is(fx, "text", "The disk Attic has been offline for 25 minutes.");
		told_is(fx, "SELECT string_agg(subject, ' ' ORDER BY subject) FROM attention_told", "4");
	} else if (strcmp(c->name, "attention-ended-not-alone") == 0) {
		told_is(fx, "SELECT string_agg(fields->>'subject' || ' ' || (fields->>'reason_stands_alone'), ', ' ORDER BY"
			" fields->>'subject') FROM plugin_event", "3 false, 4 false, 5 false");
	}
	events_are(fx, c->events);
	if (c->again != NULL) {
		run(fx, c->again);
		events_are(fx, "");
	}
	if (strcmp(c->name, "attention-level") == 0) {
		/* The row keeps the level last told, and follows the number. */
		told_is(fx, "SELECT severity || ' ' || count FROM attention_told", "3 4");
	} else if (strcmp(c->name, "attention-drop-rise") == 0) {
		told_is(fx, "SELECT severity || ' ' || count FROM attention_told", "3 6");
	} else if (strcmp(c->name, "attention-ended") == 0) {
		told_is(fx, "SELECT count(*) FROM attention_told", "1");
	} else if (strcmp(c->name, "attention-not-whole") == 0) {
		/* Not known is not gone: its quiet time begins again. */
		told_is(fx, "SELECT count(*) || ' ' || count(gone_since) FROM attention_told", "1 0");
	} else if (strcmp(c->name, "attention-settle") == 0) {
		told_is(fx, "SELECT count(*) FROM attention_told", "1");
		/* An hour and a minute after the start: ended. */
		run(fx, TELL("[]", "[]", "true", "now() - interval '61 minutes'"));
		events_are(fx, "attention.ended");
		told_is(fx, "SELECT count(*) FROM attention_told", "0");
	}
}

/* ── What a notice names ────────────────────────────────────────── */

/* A series with ten aired episodes of season 5 and no file, and an automatic
 * grab of S05E03 of a scheduled search, downloading. */
#define SERIES_GRAB \
	"INSERT INTO series (id, title_id, root_id, quality_profile_id, episode_source) OVERRIDING SYSTEM VALUE VALUES" \
	" (8, 1, 1, 1, 'tmdb');" \
	"INSERT INTO series_episode (id, series_id, season_number, number, monitored, air_date) OVERRIDING SYSTEM VALUE" \
	" SELECT 80 + n, 8, 5, n, true, DATE '2020-01-01' + n FROM generate_series(1, 10) n;" \
	"INSERT INTO series_search (id, series_id, cause, scope) OVERRIDING SYSTEM VALUE VALUES (20, 8, 'scheduled', 'series')," \
	" (21, 8, 'manual', 'episode'), (22, 8, 'manual', 'season'), (23, 8, 'list', 'episode');" \
	"INSERT INTO series_grab (id, series_id, release_name, protocol, holds, episode_id, search_id, download_id, manual)" \
	" OVERRIDING SYSTEM VALUE VALUES (30, 8, 'The.Lantern.Keepers.S05E03.1080p.WEB-DL-GRP', 'usenet', 'S05E03', 83, 20, 5," \
	" false);" \
	"INSERT INTO series_grab_episode (grab_id, episode_id, open) VALUES (30, 83, true);" \
	"INSERT INTO download (id, client_id, client_name, module, title_id, release_name, protocol, state)" \
	" OVERRIDING SYSTEM VALUE VALUES (5, 1, 'Client one', 'tv', 1, 'The.Lantern.Keepers.S05E03.1080p.WEB-DL-GRP', 'usenet'," \
	" 'downloading')"

/* Download 5 fails, after @before (without triggers); the one event. */
static void
fails(Fixture *fx, const gchar *before)
{
	g_autofree gchar *sql = g_strdup_printf("UPDATE download SET state = 'downloading', failure = NULL; %s", before);

	put(fx, sql);
	run(fx, "UPDATE download SET state = 'failed', message = 'It could not be repaired.', failure = 'repair'");
}

/* Spec (plugins): A notice of a title's grab, download or import says which
 * episodes, links to the page where a person acts on it, says whether a
 * person asked for it, and, of a failed download, why and what Axis does
 * about it. */
static void
test_notice_facts(Fixture *fx, gconstpointer data)
{
	listen_to_all(fx);
	put(fx, SERIES_GRAB);
	/* Automatic: Axis puts it on the blocklist and looks again. */
	fails(fx, "SELECT 1");
	field_is(fx, "episodes", "S05E03");
	field_is(fx, "episode_count", "1");
	field_is(fx, "season", "5");
	field_is(fx, "link", "/series/8/releases?episode=83");
	field_is(fx, "by_hand", "false");
	field_is(fx, "blocklist", "true");
	field_is(fx, "retry", "true");
	field_is(fx, "missing", "10");
	field_is(fx, "failure", "repair");
	field_is(fx, "error", "It could not be repaired.");
	events_are(fx, "download.failed");
	/* Search now of one episode is by hand; of a season, not; a manual
	 * search is. */
	fails(fx, "UPDATE series_grab SET search_id = 21");
	field_is(fx, "by_hand", "true");
	events_are(fx, "download.failed");
	fails(fx, "UPDATE series_grab SET search_id = 22");
	field_is(fx, "by_hand", "false");
	events_are(fx, "download.failed");
	fails(fx, "UPDATE series_grab SET search_id = 23");
	field_is(fx, "by_hand", "true");
	events_are(fx, "download.failed");
	/* Of the search when a person added the series: not by hand, even at
	 * once (it is work on many episodes; movies only count). */
	fails(fx, "UPDATE series_search SET cause = 'added' WHERE id = 20; UPDATE series_grab SET search_id = 20;"
		" UPDATE series SET added_by = 'root', added_at = now() - interval '5 minutes'");
	field_is(fx, "by_hand", "false");
	events_are(fx, "download.failed");
	/* A release a person chose, set aside by hand: no new search. */
	fails(fx, "UPDATE series_grab SET manual = true, set_aside = 'hand'");
	field_is(fx, "by_hand", "true");
	field_is(fx, "retry", "false");
	field_is(fx, "blocklist", "true");
	events_are(fx, "download.failed");
	/* A grab of the whole season links to the season's releases. */
	fails(fx, "UPDATE series_grab SET manual = false, set_aside = NULL, episode_id = NULL, holds = 'S05',"
		" season_number = 5; INSERT INTO series_grab_episode (grab_id, episode_id, open) SELECT 30, 80 + n, true FROM"
		" generate_series(1, 10) n WHERE n <> 3; INSERT INTO library_file (id, root_id, rel_path, state)"
		" OVERRIDING SYSTEM VALUE VALUES (40, 1, 'a.mkv', 'present'); INSERT INTO series_file_episode (file_id, episode_id)"
		" VALUES (40, 81)");
	field_is(fx, "episodes", "S05");
	field_is(fx, "episode_count", "10");
	field_is(fx, "link", "/series/8/releases?season=5");
	field_is(fx, "missing", "9");
	events_are(fx, "download.failed");
	/* The import of it links to the series at the season; one that needs a
	 * person, to itself; one a person asked for is by hand. */
	put(fx, "INSERT INTO import (id, module, title_id, owner_id, grab_id, download_id, release_name, state)"
		" OVERRIDING SYSTEM VALUE VALUES (6, 'tv', 1, 8, 30, 5, 'The.Lantern.Keepers.S05.1080p.WEB-DL-GRP', 'running')");
	run(fx, "UPDATE import SET state = 'imported', finished_at = now()");
	field_is(fx, "link", "/series/8?season=5");
	field_is(fx, "episodes", "S05");
	field_is(fx, "season", "5");
	field_is(fx, "by_hand", "false");
	field_is(fx, "blocklist", NULL);
	events_are(fx, "import.finished");
	put(fx, "UPDATE import SET state = 'running', requested_by = 'root'");
	run(fx, "UPDATE import SET state = 'blocked', reason = 'name', reason_text = 'x'");
	field_is(fx, "link", "/imports/6");
	field_is(fx, "by_hand", "true");
	events_are(fx, "import.needs-review");
	/* A movie: its page; a grab of Search now is by hand. */
	put(fx, GRAB "; INSERT INTO movie_search (id, movie_id, cause) OVERRIDING SYSTEM VALUE VALUES (24, 3, 'scheduled'),"
		" (25, 3, 'manual'); UPDATE movie_grab SET search_id = 24, download_id = 9; INSERT INTO download (id, module,"
		" title_id, release_name, protocol, state) OVERRIDING SYSTEM VALUE VALUES (9, 'movies', 1,"
		" 'The.Lantern.Keepers.2031', 'torrent', 'downloading')");
	run(fx, "UPDATE download SET state = 'failed', failure = 'incomplete' WHERE id = 9");
	field_is(fx, "link", "/films/3");
	field_is(fx, "by_hand", "false");
	field_is(fx, "retry", "true");
	field_is(fx, "missing", NULL);
	field_is(fx, "episodes", NULL);
	events_are(fx, "download.failed");
	put(fx, "UPDATE download SET state = 'downloading' WHERE id = 9; UPDATE movie_grab SET search_id = 25");
	run(fx, "UPDATE download SET state = 'failed', failure = 'incomplete' WHERE id = 9");
	field_is(fx, "by_hand", "true");
	events_are(fx, "download.failed");
	/* A grab of a movie: the same facts, its own season none. */
	run(fx, "UPDATE movie_grab SET sent_at = now()");
	field_is(fx, "link", "/films/3");
	field_is(fx, "by_hand", "true");
	field_is(fx, "blocklist", NULL);
	events_are(fx, "grab.sent");
	/* Of the search when a person added the movie: for 15 minutes; when no
	 * person added it, not. */
	put(fx, "UPDATE download SET state = 'downloading' WHERE id = 9; UPDATE movie_search SET cause = 'added' WHERE id = 24;"
		" UPDATE movie_grab SET search_id = 24; UPDATE movie SET added_by = 'root', added_at = now() - interval '5 minutes'");
	run(fx, "UPDATE download SET state = 'failed', failure = 'incomplete' WHERE id = 9");
	field_is(fx, "by_hand", "true");
	events_are(fx, "download.failed");
	put(fx, "UPDATE download SET state = 'downloading' WHERE id = 9;"
		" UPDATE movie SET added_at = now() - interval '20 minutes'");
	run(fx, "UPDATE download SET state = 'failed', failure = 'incomplete' WHERE id = 9");
	field_is(fx, "by_hand", "false");
	events_are(fx, "download.failed");
	put(fx, "UPDATE download SET state = 'downloading' WHERE id = 9;"
		" UPDATE movie SET added_by = NULL, added_at = now() - interval '5 minutes'");
	run(fx, "UPDATE download SET state = 'failed', failure = 'incomplete' WHERE id = 9");
	field_is(fx, "by_hand", "false");
	events_are(fx, "download.failed");
}

/* Whoever makes the change, and however its search path is set: the change is
 * made, and told. */
static void
test_search_path(Fixture *fx, gconstpointer data)
{
	listen_to_all(fx);
	run(fx, "SET search_path TO ''; INSERT INTO public.setting (key, value) VALUES ('meta.key', '\"x\"'); RESET search_path");
	events_are(fx, "settings.changed");
	run(fx, "DELETE FROM plugin_subscription");
	run(fx, "SET search_path TO ''; UPDATE public.setting SET value = '\"y\"'; RESET search_path");
	events_are(fx, "");
}

/* A function of the events for plugins is found by the search path its
 * migration ran with (0101_plugins.sql set it on each; a CREATE OR REPLACE
 * without SET search_path FROM CURRENT drops it), so that a change made
 * under another search path calls the tables Axis means: every function
 * that 20261216154032_books_import.sql writes keeps it, among them the
 * three of books (a book's title fields, the title of a book's file, a book
 * file linked by other than an import). */
static void
test_search_path_kept(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *without = axis_test_db_query(fx->db, "SELECT coalesce(string_agg(p.proname, ','"
		" ORDER BY p.proname), '') FROM pg_proc p JOIN pg_namespace n ON n.oid = p.pronamespace"
		" WHERE n.nspname = current_schema() AND p.proname IN ('plugin_title_fields', 'plugin_title_of_file',"
		" 'plugin_on_book_file', 'plugin_grab_facts', 'plugin_import_facts', 'plugin_on_grab', 'plugin_on_download')"
		" AND NOT EXISTS (SELECT 1 FROM unnest(coalesce(p.proconfig, '{}')) c WHERE c LIKE 'search\\_path=%')");
	g_autofree gchar *found = axis_test_db_query(fx->db, "SELECT count(*) FROM pg_proc p JOIN pg_namespace n"
		" ON n.oid = p.pronamespace WHERE n.nspname = current_schema() AND p.proname IN ('plugin_title_fields',"
		" 'plugin_title_of_file', 'plugin_on_book_file', 'plugin_grab_facts', 'plugin_import_facts', 'plugin_on_grab',"
		" 'plugin_on_download')");

	g_assert_cmpstr(found, ==, "7");
	g_assert_cmpstr(without, ==, "");
}

/* Two callers at once tell a notice once: the second waits for the first to
 * commit, which pg_locks shows, and then finds the row.  Nothing here depends
 * on how fast anything is: the second statement is sent, and the test waits
 * (up to a guard against a hang) until the database says it is blocked. */
static void
test_tell_lock(Fixture *fx, gconstpointer data)
{
	static const gchar *tell = TELL("[" ATTIC("3", "1") "]", "[]", "true", LONG_AGO);
	PGconn *first = PQconnectdb(axis_test_db_get_url(fx->db));
	PGconn *second = PQconnectdb(axis_test_db_get_url(fx->db));
	gint64 deadline = g_get_monotonic_time() + 20 * G_USEC_PER_SEC;
	PGresult *result;

	listen_to_all(fx);
	g_assert_cmpint(PQstatus(first), ==, CONNECTION_OK);
	g_assert_cmpint(PQstatus(second), ==, CONNECTION_OK);
	result = PQexec(first, "BEGIN");
	PQclear(result);
	result = PQexec(first, tell);
	g_assert_cmpint(PQresultStatus(result), ==, PGRES_TUPLES_OK);
	PQclear(result);
	g_assert_cmpint(PQsendQuery(second, tell), ==, 1);
	for (;;) {
		g_autofree gchar *waiting = axis_test_db_query(fx->db, "SELECT count(*) FROM pg_locks WHERE locktype = 'advisory'"
			" AND NOT granted"
			" AND database = (SELECT oid FROM pg_database WHERE datname = current_database())");

		if (strcmp(waiting, "1") == 0)
			break;
		if (g_get_monotonic_time() > deadline)
			g_error("the second call of attention_tell() never waited for the first");
		g_usleep(5000);
	}
	result = PQexec(first, "COMMIT");
	PQclear(result);
	while ((result = PQgetResult(second)) != NULL) {
		g_assert_cmpint(PQresultStatus(result), ==, PGRES_TUPLES_OK);
		PQclear(result);
	}
	PQfinish(first);
	PQfinish(second);
	events_are(fx, "attention.raised");
}

/* What is written as it was has not changed. */
static void
test_same(Fixture *fx, gconstpointer data)
{
	listen_to_all(fx);
	run(fx, "INSERT INTO setting (key, value) VALUES ('meta.key', '\"x\"')");
	events_are(fx, "settings.changed");
	run(fx, "UPDATE setting SET value = value");
	events_are(fx, "");
	run(fx, "UPDATE setting SET value = '\"y\"'");
	events_are(fx, "settings.changed");
}

/* A statement over many rows, with a plugin listening, takes seconds and not
 * minutes (it took 106 s for 50,000 films with a foreign key checked for each
 * event); and during a migration nothing is written. */
static void
test_many_rows(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *events = NULL;
	gint64 start;

	run(fx, "INSERT INTO meta_title (id, kind, title, provider, provider_id) OVERRIDING SYSTEM VALUE SELECT 1000 + g, 'film',"
		" 'Film ' || g, 'tmdb', (1000 + g)::text FROM generate_series(1, 50000) g;"
		"INSERT INTO movie (id, title_id, root_id, quality_profile_id) OVERRIDING SYSTEM VALUE SELECT 1000 + g, 1000 + g, 1, 1"
		" FROM generate_series(1, 50000) g;"
		"ANALYZE plugin_event; ANALYZE plugin_delivery");
	run(fx, "INSERT INTO plugin_subscription (event, plugin_id) VALUES ('title.edited', 'listener')");
	start = g_get_monotonic_time();
	run(fx, "UPDATE movie SET monitored = NOT monitored WHERE id > 1000");
	g_assert_cmpint(g_get_monotonic_time() - start, <, 60 * G_USEC_PER_SEC);
	events = axis_test_db_query(fx->db, "SELECT (SELECT count(*) FROM plugin_event) || ' ' ||"
		" (SELECT count(*) FROM plugin_delivery)");
	g_assert_cmpstr(events, ==, "50000 50000");
	run(fx, "DELETE FROM plugin_delivery; DELETE FROM plugin_event");
	run(fx, "SET axis.migrating = 'on'; UPDATE movie SET monitored = NOT monitored WHERE id > 1000; RESET axis.migrating");
	g_free(events);
	events = axis_test_db_query(fx->db, "SELECT count(*) FROM plugin_event");
	g_assert_cmpstr(events, ==, "0");
}

/* The same on a connection whose first statement was over one row, as the
 * daemon's are: the plan of the trigger's query, made for that one row, is
 * kept for the connection.  And every trigger function that matches old rows
 * to new ones has nested loops off. */
static void
test_many_rows_warm(Fixture *fx, gconstpointer data)
{
	PGconn *conn;
	PGresult *result;
	g_autofree gchar *events = NULL;
	g_autofree gchar *without = NULL;
	gint64 start;

	run(fx, "INSERT INTO meta_title (id, kind, title, provider, provider_id) OVERRIDING SYSTEM VALUE SELECT 1000 + g, 'film',"
		" 'Film ' || g, 'tmdb', (1000 + g)::text FROM generate_series(1, 50000) g;"
		"INSERT INTO movie (id, title_id, root_id, quality_profile_id) OVERRIDING SYSTEM VALUE SELECT 1000 + g, 1000 + g, 1, 1"
		" FROM generate_series(1, 50000) g;"
		"ANALYZE movie; ANALYZE plugin_event; ANALYZE plugin_delivery");
	run(fx, "INSERT INTO plugin_subscription (event, plugin_id) VALUES ('title.edited', 'listener')");
	conn = PQconnectdb(axis_test_db_get_url(fx->db));
	g_assert_cmpint(PQstatus(conn), ==, CONNECTION_OK);
	result = PQexec(conn, "UPDATE movie SET monitored = NOT monitored WHERE id = 1001");
	g_assert_cmpint(PQresultStatus(result), ==, PGRES_COMMAND_OK);
	PQclear(result);
	start = g_get_monotonic_time();
	result = PQexec(conn, "SET statement_timeout = '60s'; UPDATE movie SET monitored = NOT monitored WHERE id > 1000");
	g_assert_cmpint(PQresultStatus(result), ==, PGRES_COMMAND_OK);
	PQclear(result);
	PQfinish(conn);
	g_assert_cmpint(g_get_monotonic_time() - start, <, 60 * G_USEC_PER_SEC);
	events = axis_test_db_query(fx->db, "SELECT count(*) FROM plugin_event");
	g_assert_cmpstr(events, ==, "50001");
	without = axis_test_db_query(fx->db, "SELECT coalesce(string_agg(proname, ',' ORDER BY proname), '') FROM pg_proc"
		" WHERE prosrc LIKE '%JOIN old_rows%' AND NOT coalesce('enable_nestloop=off' = ANY (proconfig), false)");
	g_assert_cmpstr(without, ==, "");
}

/* Every migration that writes events (that calls plugin_emit()), one after
 * the other.  Transfer full. */
static gchar *
migrations_that_tell(void)
{
	g_autoptr(GDir) dir = g_dir_open(AXIS_MIGRATION_DIR, 0, NULL);
	g_autoptr(GPtrArray) names = g_ptr_array_new_with_free_func(g_free);
	GString *all = g_string_new(NULL);
	const gchar *name;
	guint i;

	g_assert_nonnull(dir);
	while ((name = g_dir_read_name(dir)) != NULL) {
		if (g_str_has_suffix(name, ".sql"))
			g_ptr_array_add(names, g_strdup(name));
	}
	g_ptr_array_sort(names, compare_names);
	for (i = 0; i < names->len; i++) {
		g_autofree gchar *path = g_build_filename(AXIS_MIGRATION_DIR, g_ptr_array_index(names, i), NULL);
		g_autofree gchar *text = NULL;

		g_assert_true(g_file_get_contents(path, &text, NULL, NULL));
		if (strstr(text, "plugin_emit") != NULL)
			g_string_append(all, text);
	}
	/* 0101_plugins.sql and 0102_attention_told.sql at least. */
	g_assert_nonnull(strstr(all->str, "'attention.raised'"));
	g_assert_nonnull(strstr(all->str, "'grab.decided'"));
	return g_string_free(all, FALSE);
}

/* Each event of the catalogue is written by a migration, or by the daemon
 * itself; and the migrations write none that is not in it. */
static void
test_catalogue(void)
{
	g_autofree gchar *sql = NULL;
	const AxisPluginEventInfo *events;
	guint n;
	guint i;

	/* Every event has a case above that expects it. */
	events = axis_plugin_catalogue_events(&n);
	for (i = 0; i < n; i++) {
		gboolean found = g_str_has_prefix(events[i].name, "system.") && strcmp(events[i].name, "system.login") != 0;
		guint k;

		for (k = 0; k < G_N_ELEMENTS(cases); k++) {
			g_auto(GStrv) names = g_strsplit(cases[k].events, " ", -1);

			found = found || g_strv_contains((const gchar *const *)names, events[i].name);
		}
		if (!found)
			g_error("no case expects %s", events[i].name);
	}
	sql = migrations_that_tell();
	events = axis_plugin_catalogue_events(&n);
	for (i = 0; i < n; i++) {
		const gchar *name = events[i].name;
		g_autofree gchar *quoted = g_strdup_printf("'%s'", name);
		g_auto(GStrv) parts = g_strsplit(name, ".", 2);
		g_autofree gchar *second = g_strdup_printf("'.%s'", parts[1]);
		g_autofree gchar *built = g_strdup_printf("'%s.'", parts[0]);

		if (i > 0)
			g_assert_cmpstr(events[i - 1].name, <, name);
		if (g_str_has_prefix(name, "system.") && strcmp(name, "system.login") != 0)
			continue;
		/* Whole, or put together from its two parts. */
		if (strstr(sql, quoted) == NULL && strstr(sql, built) == NULL && strstr(sql, second) == NULL)
			g_error("nothing writes %s", name);
	}
	{
		g_autoptr(GRegex) regex = g_regex_new("'([a-z]+\\.[a-z][a-z-]+)'", 0, 0, NULL);
		g_autoptr(GMatchInfo) match = NULL;

		(void)g_regex_match(regex, sql, 0, &match);
		while (g_match_info_matches(match)) {
			g_autofree gchar *name = g_match_info_fetch(match, 1);

			/* (axis.migrating is a setting of the session, not an event.) */
			if (!g_str_has_prefix(name, "axis.") && axis_plugin_catalogue_event(name) == NULL)
				g_error("a migration that writes events has %s, which is not in the catalogue", name);
			(void)g_match_info_next(match, NULL);
		}
	}
}

/* docs/PLUGIN-EVENTS.md names every event, hook and field, and no other. */
static void
test_document(void)
{
	g_autofree gchar *text = NULL;
	g_autoptr(GRegex) regex = g_regex_new("^### `([a-z.-]+)`\\n(?:(?!^### ).*\\n)*?Fields: (.*)$", G_REGEX_MULTILINE, 0, NULL);
	g_autoptr(GMatchInfo) match = NULL;
	g_autoptr(GHashTable) seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	const gchar *const *fields = axis_plugin_catalogue_fields();
	const AxisPluginEventInfo *events;
	const AxisPluginHookInfo *hooks;
	guint n_events;
	guint n_hooks;
	guint i;

	g_assert_true(g_file_get_contents(AXIS_SOURCE_DIR "/docs/PLUGIN-EVENTS.md", &text, NULL, NULL));
	events = axis_plugin_catalogue_events(&n_events);
	hooks = axis_plugin_catalogue_hooks(&n_hooks);
	(void)g_regex_match(regex, text, 0, &match);
	while (g_match_info_matches(match)) {
		g_autofree gchar *name = g_match_info_fetch(match, 1);
		g_autofree gchar *listed = g_match_info_fetch(match, 2);
		const AxisPluginEventInfo *event = axis_plugin_catalogue_event(name);
		const AxisPluginHookInfo *hook = axis_plugin_catalogue_hook(name);
		const gchar *want = event != NULL ? event->fields : hook != NULL ? hook->fields : NULL;
		g_auto(GStrv) names = g_strsplit_set(listed, ", `.", -1);
		guint found = 0;
		g_auto(GStrv) wanted = NULL;

		if (want == NULL)
			g_error("the document describes %s, which there is not", name);
		for (i = 0; names[i] != NULL; i++) {
			if (*names[i] == '\0')
				continue;
			found++;
			if (!axis_plugin_catalogue_has(want, names[i]))
				g_error("the document says that %s has %s, which it has not", name, names[i]);
		}
		wanted = g_strsplit(want, " ", -1);
		if (found != g_strv_length(wanted))
			g_error("the document has %u fields of %s, and there are %u", found, name, g_strv_length(wanted));
		g_hash_table_add(seen, g_strdup(name));
		(void)g_match_info_next(match, NULL);
	}
	for (i = 0; i < n_events; i++) {
		if (!g_hash_table_contains(seen, events[i].name))
			g_error("the document does not describe the event %s", events[i].name);
	}
	for (i = 0; i < n_hooks; i++) {
		if (!g_hash_table_contains(seen, hooks[i].name))
			g_error("the document does not describe the hook %s", hooks[i].name);
	}
	for (i = 0; fields[i] != NULL; i++) {
		g_autofree gchar *upper = g_ascii_strup(fields[i], -1);
		g_autofree gchar *variable = g_strdup_printf("`AXIS_%s`", upper);

		if (strstr(text, variable) == NULL)
			g_error("the document does not describe the variable %s", variable);
	}
}

int
main(
	int    argc,
	char **argv
){
	static AxisTestDbCase each[G_N_ELEMENTS(cases)];
	guint i;

	g_test_init(&argc, &argv, NULL);
	axis_test_plugins_prepare = LOOSEN;
	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autofree gchar *path = g_strconcat("/plugin-events/", cases[i].name, NULL);

		each[i].func = test_case;
		each[i].data = &cases[i];
		g_test_add(path, Fixture, &each[i], axis_test_db_case_setup, axis_test_db_case_run, axis_test_db_case_teardown);
	}
	AXIS_TEST_ADD_DB_CASE("/plugin-events/never-fails", Fixture, NULL, test_never_fails);
	AXIS_TEST_ADD_DB_CASE("/plugin-events/notice-facts", Fixture, NULL, test_notice_facts);
	g_test_add_func("/plugin-events/catalogue", test_catalogue);
	g_test_add_func("/plugin-events/document", test_document);
	AXIS_TEST_ADD_DB_CASE("/plugin-events/tell-lock", Fixture, NULL, test_tell_lock);
	AXIS_TEST_ADD_DB_CASE("/plugin-events/search-path", Fixture, NULL, test_search_path);
	AXIS_TEST_ADD_DB_CASE("/plugin-events/search-path-kept", Fixture, NULL, test_search_path_kept);
	AXIS_TEST_ADD_DB_CASE("/plugin-events/same", Fixture, NULL, test_same);
	AXIS_TEST_ADD_DB_CASE("/plugin-events/many-rows", Fixture, NULL, test_many_rows);
	AXIS_TEST_ADD_DB_CASE("/plugin-events/many-rows-warm", Fixture, NULL, test_many_rows_warm);
	return g_test_run();
}
