/*
 * test-db-schema.c - the schema check at start, the schema manifest, and
 * the indexes of the foreign keys
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Each test migrates a database of its own with the migrations compiled in,
 * changes it as the test says, and runs the check against the manifest
 * compiled in (data/schema-manifest.txt).
 *
 * /db/schema/manifest is the manifest's own test: it fails when the file is
 * not what the migrations make, read as the check reads it.  Run with
 * AXIS_SCHEMA_MANIFEST_WRITE=<path> (`make schema-manifest` does), it writes
 * that reading to <path> instead.
 */

#include <glib.h>
#include <glib/gstdio.h>
#include <string.h>

#include "axis-test-db.h"
#include "db/axis-db-migrate.h"
#include "db/axis-db-pool.h"
#include "db/axis-db-schema.h"

typedef struct
{
	AxisTestDb *db;
	AxisDbPool *pool;
} Fixture;

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;

	memset(fx, 0, sizeof(*fx));
	axis_test_log_init();
	fx->db = axis_test_db_new();
	if (fx->db == NULL)
		return;
	fx->pool = axis_db_pool_new(axis_test_db_get_url(fx->db), 2, &error);
	g_assert_no_error(error);
	g_assert_true(axis_db_migrate(fx->pool, &error));
	g_assert_no_error(error);
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	axis_db_pool_free(fx->pool);
	axis_test_db_free(fx->db);
	axis_test_log_reset();
}

static void
exec(
	Fixture     *fx,
	const gchar *sql
){
	axis_test_db_exec(fx->db, sql);
}

/* The check, with its warnings allowed (each difference is one). */
static AxisDbSchemaReport *
check(
	Fixture          *fx,
	AxisDbSchemaMode  mode
){
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "schema check:*");
	return axis_db_schema_check(fx->pool, NULL, mode);
}

static void
dump(const AxisDbSchemaReport *report)
{
	guint i;

	for (i = 0; i < report->differences->len; i++)
		g_test_message("difference: %s", (const gchar *)g_ptr_array_index(report->differences, i));
	for (i = 0; i < report->notes->len; i++)
		g_test_message("note: %s", (const gchar *)g_ptr_array_index(report->notes, i));
}

/* @report has exactly one difference, and it says @what (each of the
 * NULL-ended phrases). */
static void
assert_one_difference(
	const AxisDbSchemaReport *report,
	...
){
	const gchar *line;
	const gchar *what;
	va_list args;

	dump(report);
	g_assert_null(report->not_run);
	g_assert_cmpuint(report->differences->len, ==, 1);
	line = g_ptr_array_index(report->differences, 0);
	va_start(args, report);
	while ((what = va_arg(args, const gchar *)) != NULL) {
		if (strstr(line, what) == NULL)
			g_error("'%s' is not in: %s", what, line);
	}
	va_end(args);
	g_assert_true(axis_db_schema_report_blocks(report));
}

/* ── The manifest ───────────────────────────────────────────────── */

/* The manifest is what the migrations make: the same statement the check
 * runs, on a database that has them all and nothing else. */
static void
test_manifest(Fixture *fx, gconstpointer data)
{
	g_autoptr(GPtrArray) facts = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisDbSchemaReport) report = NULL;
	g_autofree gchar *text = NULL;
	const gchar *write_to = g_getenv("AXIS_SCHEMA_MANIFEST_WRITE");
	const gchar *manifest = axis_db_schema_manifest();

	if (fx->db == NULL)
		return;
	g_assert_true(axis_db_schema_read(fx->pool, &facts, &error));
	g_assert_no_error(error);
	text = axis_db_schema_manifest_text(facts);
	if (write_to != NULL && *write_to != '\0') {
		g_assert_true(g_file_set_contents(write_to, text, -1, &error));
		g_assert_no_error(error);
		g_test_message("wrote %u facts to %s", facts->len, write_to);
		return;
	}

	g_assert_nonnull(manifest);
	if (g_strcmp0(text, manifest) == 0)
		return;
	/* Say what differs before failing. */
	report = axis_db_schema_compare(manifest, facts, AXIS_DB_SCHEMA_STRICT);
	dump(report);
	g_error("data/schema-manifest.txt is not what the migrations make (%u differences, %u objects it does not "
		"name): run `make schema-manifest` and commit the file", report->differences->len, report->notes->len);
}

/* ── A database as the migrations make it ───────────────────────── */

/* A database restored from pg_dump: PostgreSQL reads each check's deparsed
 * text again and stores its ANDs flat, where the migration's BETWEEN had
 * nested them.  That is the same check, and the schema check passes it (54
 * checks of a restored copy differed in nothing else). */
static void
test_restored_checks(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisDbSchemaReport) report = NULL;

	if (fx->db == NULL)
		return;
	/* Every check constraint dropped and made again from its deparsed text,
	 * as a restore does. */
	exec(fx, "DO $$ DECLARE r record; BEGIN"
		" FOR r IN SELECT c.conrelid::regclass AS rel, c.conname, pg_get_constraintdef(c.oid) AS def"
		"  FROM pg_constraint c JOIN pg_namespace n ON n.oid = c.connamespace"
		"  WHERE c.contype = 'c' AND n.nspname = current_schema() LOOP"
		"  EXECUTE format('ALTER TABLE %s DROP CONSTRAINT %I', r.rel, r.conname);"
		"  EXECUTE format('ALTER TABLE %s ADD CONSTRAINT %I %s', r.rel, r.conname, r.def);"
		" END LOOP; END $$");
	report = axis_db_schema_check(fx->pool, NULL, AXIS_DB_SCHEMA_STRICT);
	dump(report);
	g_assert_null(report->not_run);
	g_assert_cmpuint(report->differences->len, ==, 0);
	g_assert_false(axis_db_schema_report_blocks(report));
}

/* Spec: a schema as the migrations make it passes, in one statement, fast. */
static void
test_clean(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisDbSchemaReport) report = NULL;
	gint64 began;
	gdouble ms;

	if (fx->db == NULL)
		return;
	began = g_get_monotonic_time();
	report = axis_db_schema_check(fx->pool, NULL, AXIS_DB_SCHEMA_STRICT);
	ms = (g_get_monotonic_time() - began) / 1000.0;
	dump(report);
	g_assert_null(report->not_run);
	g_assert_cmpuint(report->differences->len, ==, 0);
	g_assert_cmpuint(report->notes->len, ==, 0);
	g_assert_cmpuint(report->checked, >, 1000);
	g_assert_cmpuint(report->found, ==, report->checked);
	g_assert_false(axis_db_schema_report_blocks(report));
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_INFO, "schema check: the database has every object*"), ==,
		1);
	g_printerr("# the schema check: %u objects, %.1f ms reading the catalog, %.1f ms in all\n", report->checked,
		report->ms, ms);
	/* Again, on the connection that is open now: the reading alone. */
	{
		g_autoptr(GPtrArray) facts = NULL;
		g_autoptr(GError) error = NULL;

		began = g_get_monotonic_time();
		g_assert_true(axis_db_schema_read(fx->pool, &facts, &error));
		g_assert_no_error(error);
		g_printerr("# read again: %.1f ms\n", (g_get_monotonic_time() - began) / 1000.0);
	}
}

/* ── Drift: one test for each kind of object ────────────────────── */

typedef struct
{
	const gchar *name;
	const gchar *sql;
	const gchar *says[4];
} Drift;

static const Drift drifts[] = {
	/* An index dropped. */
	{ "index-dropped", "DROP INDEX movie_search_movie",
	  { "the index movie_search_movie of table movie_search is missing", NULL } },
	/* A column's type changed. */
	{ "column-type", "ALTER TABLE movie_candidate ALTER COLUMN indexer_id TYPE integer",
	  { "the column movie_candidate.indexer_id differs", "its type is \"integer\" where the migrations make "
	    "\"bigint\"", NULL } },
	/* NOT NULL dropped. */
	{ "not-null-dropped", "ALTER TABLE movie_search ALTER COLUMN cause DROP NOT NULL",
	  { "the column movie_search.cause differs", "NULL allowed is \"yes\" where the migrations make \"no\"", NULL } },
	/* A default dropped. */
	{ "default-dropped", "ALTER TABLE movie_search ALTER COLUMN started_at DROP DEFAULT",
	  { "the column movie_search.started_at differs", "its default is \"\" where the migrations make \"now()\"",
	    NULL } },
	/* A foreign key's ON DELETE changed. */
	{ "foreign-key-on-delete", "ALTER TABLE movie_search DROP CONSTRAINT movie_search_movie_id_fkey,"
	  " ADD CONSTRAINT movie_search_movie_id_fkey FOREIGN KEY (movie_id) REFERENCES movie (id) ON DELETE NO ACTION",
	  { "the foreign key constraint movie_search_movie_id_fkey of table movie_search differs",
	    "ON DELETE is \"no action\" where the migrations make \"cascade\"", NULL } },
	/* A trigger dropped. */
	{ "trigger-dropped", "DROP TRIGGER quality_profile_guarded ON quality_profile",
	  { "the trigger quality_profile_guarded of table quality_profile is missing", NULL } },
	/* A trigger switched off. */
	{ "trigger-disabled", "ALTER TABLE quality_profile DISABLE TRIGGER quality_profile_guarded",
	  { "the trigger quality_profile_guarded of table quality_profile differs", "enabled is \"no\"", NULL } },
	/* A check constraint altered. */
	{ "check-altered", "ALTER TABLE movie_search DROP CONSTRAINT movie_search_counts, ADD CONSTRAINT movie_search_counts"
	  " CHECK (n_sources >= 0)",
	  { "the check constraint movie_search_counts of table movie_search differs", "its definition is \"CHECK "
	    "n_sources >= 0\"", NULL } },
	/* A function's body replaced. */
	{ "function-body", "CREATE OR REPLACE FUNCTION quality_profile_no_truncate() RETURNS trigger LANGUAGE plpgsql AS"
	  " $$ BEGIN RETURN NULL; END $$",
	  { "the function quality_profile_no_truncate() differs", "its body is not the one the migrations make",
	    NULL } },
	/* A table dropped: one line, its columns and indexes with it. */
	{ "table-dropped", "DROP TABLE attention_dismissal",
	  { "the table attention_dismissal is missing, and with it its", "columns", NULL } },
	/* A value added to an enumerated type. */
	{ "enum-value", "ALTER TYPE job_state ADD VALUE 'resting'",
	  { "the type job_state differs", "resting", NULL } },
	/* A column dropped. */
	{ "column-dropped", "ALTER TABLE movie_candidate DROP COLUMN indexer_id",
	  { "the column movie_candidate.indexer_id is missing", NULL } },
	/* A unique constraint made to treat NULLs alike. */
	{ "unique-nulls", "ALTER TABLE movie_candidate DROP CONSTRAINT movie_candidate_position,"
	  " ADD CONSTRAINT movie_candidate_position UNIQUE NULLS NOT DISTINCT (search_id, position)",
	  { "the unique constraint movie_candidate_position of table movie_candidate differs", "NULLs is \"not "
	    "distinct\"", NULL } },
	/* A view made to read other columns. */
	{ "view-reads", "CREATE OR REPLACE VIEW conversion_estimate_seen AS SELECT revision_id, count(*) AS files,"
	  " sum(src_size) AS before_bytes, sum(src_size) AS estimated_bytes, sum(output_size) AS actual_bytes"
	  " FROM conversion c WHERE state = 'done' GROUP BY revision_id",
	  { "the view conversion_estimate_seen differs", "the columns it reads", NULL } },
};

static void
test_drift(Fixture *fx, gconstpointer data)
{
	const Drift *drift = data;
	g_autoptr(AxisDbSchemaReport) report = NULL;

	if (fx->db == NULL)
		return;
	exec(fx, drift->sql);
	report = check(fx, AXIS_DB_SCHEMA_STRICT);
	assert_one_difference(report, drift->says[0], drift->says[1], drift->says[2], drift->says[3]);
	/* One line for the object, and one that sums up and says the daemon is
	 * not ready. */
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_WARNING, "schema check: *"), ==, 2);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_WARNING, "schema check: 1 difference from what the migrations "
		"make*" AXIS_DB_SCHEMA_NOT_READY "*"), ==, 1);
}

/* An index left invalid by a CREATE INDEX CONCURRENTLY that did not
 * finish. */
static void
test_drift_invalid_index(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisDbSchemaReport) report = NULL;

	if (fx->db == NULL)
		return;
	exec(fx, "UPDATE pg_index SET indisvalid = false WHERE indexrelid = 'movie_search_movie'::regclass");
	report = check(fx, AXIS_DB_SCHEMA_STRICT);
	assert_one_difference(report, "the index movie_search_movie of table movie_search differs",
		"valid is \"no\" where the migrations make \"yes\"", NULL);
}

/* ── What Axis does not make ────────────────────────────────────── */

/* Spec: an administrator's own objects are left alone: noted, never a
 * difference; nor is anything in another schema looked at. */
static void
test_foreign_objects(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisDbSchemaReport) report = NULL;

	if (fx->db == NULL)
		return;
	/* A table of the administrator's, with its own key, index and trigger:
	 * one note, the table's. */
	exec(fx, "CREATE TABLE household_notes (id bigint PRIMARY KEY, movie_id bigint REFERENCES movie (id),"
		" note text NOT NULL)");
	exec(fx, "CREATE INDEX household_notes_note ON household_notes (note)");
	exec(fx, "CREATE TRIGGER household_notes_kept BEFORE TRUNCATE ON household_notes"
		" FOR EACH STATEMENT EXECUTE FUNCTION quality_profile_no_truncate()");
	/* A plain index and a nullable column on a table of Axis's. */
	exec(fx, "CREATE INDEX movie_search_by_how ON movie_search (how)");
	exec(fx, "ALTER TABLE movie_search ADD COLUMN household_tag text");
	/* A NOT NULL column with a default: Axis's inserts still work. */
	exec(fx, "ALTER TABLE movie_search ADD COLUMN household_rank integer NOT NULL DEFAULT 0");
	/* A view and a function of the administrator's. */
	exec(fx, "CREATE VIEW household_counts AS SELECT count(*) AS films FROM movie");
	exec(fx, "CREATE FUNCTION household_hello() RETURNS integer LANGUAGE sql AS 'SELECT 1'");
	/* Another schema, with a table of the same name as one of Axis's. */
	exec(fx, "CREATE SCHEMA elsewhere");
	exec(fx, "CREATE TABLE elsewhere.movie (id integer)");
	exec(fx, "CREATE UNIQUE INDEX elsewhere_movie_id ON elsewhere.movie (id)");

	report = axis_db_schema_check(fx->pool, NULL, AXIS_DB_SCHEMA_STRICT);
	dump(report);
	g_assert_null(report->not_run);
	g_assert_cmpuint(report->differences->len, ==, 0);
	g_assert_false(axis_db_schema_report_blocks(report));
	g_assert_cmpuint(report->notes->len, ==, 6);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_INFO, "schema check: the table household_notes is not one the "
		"migrations make; it is left alone"), ==, 1);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_INFO, "schema check: the index movie_search_by_how of table "
		"movie_search is not one*left alone"), ==, 1);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_INFO, "schema check: the column movie_search.household_tag is "
		"not one*left alone"), ==, 1);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_INFO, "*household_rank*left alone"), ==, 1);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_INFO, "*the view household_counts*left alone"), ==, 1);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_INFO, "*the function household_hello()*left alone"), ==, 1);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_INFO, "*household_notes_note*"), ==, 0);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_INFO, "*elsewhere*"), ==, 0);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_INFO, "schema check: the database has every object*"), ==,
		1);
}

/* What Axis does not make but that can refuse or change what Axis writes
 * on its own tables is a difference. */
static void
test_foreign_objects_that_interfere(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisDbSchemaReport) report = NULL;
	guint i;
	static const gchar *const says[] = {
		"the check constraint household_cap of table movie_search is not one the migrations make: it can refuse",
		"the index movie_search_one_how of table movie_search is not one the migrations make: it can refuse",
		"the trigger household_watch of table movie_search is not one the migrations make: it can change or refuse",
		"the column movie_search.household_must is not one the migrations make, and it is NOT NULL without a "
		"default: Axis's inserts into movie_search fail"
	};

	if (fx->db == NULL)
		return;
	exec(fx, "CREATE UNIQUE INDEX movie_search_one_how ON movie_search (how)");
	exec(fx, "ALTER TABLE movie_search ADD CONSTRAINT household_cap CHECK (n_found < 100000)");
	exec(fx, "CREATE TRIGGER household_watch BEFORE INSERT ON movie_search FOR EACH ROW"
		" EXECUTE FUNCTION meta_default_source()");
	exec(fx, "ALTER TABLE movie_search ADD COLUMN household_must integer");
	exec(fx, "ALTER TABLE movie_search ALTER COLUMN household_must SET NOT NULL");

	report = check(fx, AXIS_DB_SCHEMA_STRICT);
	dump(report);
	g_assert_cmpuint(report->differences->len, ==, G_N_ELEMENTS(says));
	for (i = 0; i < G_N_ELEMENTS(says); i++) {
		gboolean seen = FALSE;
		guint j;

		for (j = 0; j < report->differences->len; j++)
			seen = seen || strstr(g_ptr_array_index(report->differences, j), says[i]) != NULL;
		if (!seen)
			g_error("no difference says: %s", says[i]);
	}
	g_assert_true(axis_db_schema_report_blocks(report));
}

/* ── The override, and a check that cannot be made ──────────────── */

/* Spec: warn makes a difference a warning only: logged and shown, and the
 * daemon reports ready. */
static void
test_warn(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisDbSchemaReport) report = NULL;

	if (fx->db == NULL)
		return;
	exec(fx, "DROP INDEX movie_search_movie");
	report = check(fx, AXIS_DB_SCHEMA_WARN);
	dump(report);
	g_assert_cmpuint(report->differences->len, ==, 1);
	g_assert_false(axis_db_schema_report_blocks(report));
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_WARNING, "schema check: the index movie_search_movie*"), ==, 1);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_WARNING, "schema check: 1 difference*database.schema_check is "
		"warn, so Axis reports ready all the same"), ==, 1);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_WARNING, "*" AXIS_DB_SCHEMA_NOT_READY "*"), ==, 0);
}

/* Spec: the check takes no lock that blocks: behind another session's
 * ACCESS EXCLUSIVE lock it gives up after its lock timeout, says so, and
 * holds nothing back. */
static void
test_locked(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisDbSchemaReport) report = NULL;
	gint64 began;
	gdouble seconds;

	if (fx->db == NULL)
		return;
	exec(fx, "BEGIN");
	exec(fx, "LOCK TABLE library_file IN ACCESS EXCLUSIVE MODE");
	began = g_get_monotonic_time();
	report = check(fx, AXIS_DB_SCHEMA_STRICT);
	seconds = (g_get_monotonic_time() - began) / (gdouble)G_USEC_PER_SEC;
	exec(fx, "COMMIT");
	g_test_message("gave up after %.1f s: %s", seconds, report->not_run != NULL ? report->not_run : "(ran)");
	g_assert_nonnull(report->not_run);
	g_assert_nonnull(strstr(report->not_run, "lock"));
	g_assert_cmpfloat(seconds, <, AXIS_DB_SCHEMA_LOCK_TIMEOUT_MS / 1000.0 + 10);
	g_assert_cmpuint(report->differences->len, ==, 0);
	g_assert_false(axis_db_schema_report_blocks(report));
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_WARNING, "schema check: not made, so nothing is held back*"),
		==, 1);
}

/* The comparison by itself: a manifest that names an object the catalog
 * lacks, and the reverse, without a database. */
static void
test_compare(void)
{
	g_autoptr(GPtrArray) facts = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(AxisDbSchemaReport) report = NULL;
	static const gchar manifest[] =
		"# a comment\n"
		"\n"
		"table\tfilm\n"
		"column\tfilm.id\ttype=bigint\tnull=no\tdefault=\tidentity=always\tgenerated=\n"
		"column\tfilm.name\ttype=text\tnull=no\tdefault=\tidentity=\tgenerated=\n"
		"index\tfilm.film_name\tunique=no\tdefinition=USING btree (name)\tvalid=yes\n"
		"table\tshelf\n"
		"column\tshelf.id\ttype=bigint\tnull=no\tdefault=\tidentity=always\tgenerated=\n"
		"extension\tpg_trgm\n";

	g_ptr_array_add(facts, g_strdup("table\tfilm"));
	g_ptr_array_add(facts, g_strdup("column\tfilm.id\ttype=integer\tnull=no\tdefault=\tidentity=always\tgenerated="));
	g_ptr_array_add(facts, g_strdup("column\tfilm.name\ttype=text\tnull=no\tdefault=\tidentity=\tgenerated="));
	g_ptr_array_add(facts, g_strdup("index\tfilm.film_name\tunique=no\tdefinition=USING btree (name)\tvalid=yes"));
	g_ptr_array_add(facts, g_strdup("table\tbinder"));
	g_ptr_array_add(facts, g_strdup("column\tbinder.id\ttype=bigint\tnull=no\tdefault=\tidentity=\tgenerated="));
	report = axis_db_schema_compare(manifest, facts, AXIS_DB_SCHEMA_STRICT);
	dump(report);
	g_assert_cmpuint(report->checked, ==, 7);
	g_assert_cmpuint(report->found, ==, 6);
	g_assert_cmpuint(report->differences->len, ==, 3);
	g_assert_cmpstr(g_ptr_array_index(report->differences, 0), ==, "the column film.id differs: its type is "
		"\"integer\" where the migrations make \"bigint\"");
	g_assert_cmpstr(g_ptr_array_index(report->differences, 1), ==, "the table shelf is missing, and with it its "
		"1 column");
	g_assert_cmpstr(g_ptr_array_index(report->differences, 2), ==, "the extension pg_trgm is missing");
	g_assert_cmpuint(report->notes->len, ==, 1);
	g_assert_cmpstr(g_ptr_array_index(report->notes, 0), ==, "the table binder is not one the migrations make; it is "
		"left alone");
}

/* ── The indexes of the foreign keys ────────────────────────────── */

/*
 * Every foreign key of the schema whose referencing columns no valid index
 * leads (its first columns are the key's, in any order; a partial index
 * whose only condition is that one of them is not NULL serves too, as the
 * look-up "column = value" implies it).  Each is "table.constraint".
 */
static const gchar unindexed_sql[] =
	"SELECT coalesce(string_agg(c.conrelid::regclass::text || '.' || c.conname, ',' ORDER BY 1), '')"
	" FROM pg_constraint c WHERE c.contype = 'f'"
	" AND c.connamespace = (SELECT oid FROM pg_namespace WHERE nspname = current_schema())"
	" AND NOT EXISTS (SELECT 1 FROM pg_index i WHERE i.indrelid = c.conrelid AND i.indisvalid"
	"  AND (SELECT array_agg(x ORDER BY x) FROM unnest((i.indkey::int2[])[0:cardinality(c.conkey) - 1]) x) ="
	"   (SELECT array_agg(x ORDER BY x) FROM unnest(c.conkey) x)"
	"  AND (i.indpred IS NULL OR EXISTS (SELECT 1 FROM unnest(c.conkey) k JOIN pg_attribute a"
	"   ON a.attrelid = c.conrelid AND a.attnum = k"
	"   WHERE pg_get_expr(i.indpred, i.indrelid) = '(' || quote_ident(a.attname) || ' IS NOT NULL)')))";

/*
 * The foreign keys left without an index of their own, each with its
 * reason.  A key belongs here only when its parent's rows are never deleted
 * (nor their key changed), when the referencing table stays small, or when
 * another index's leading columns already serve the look-up.  A new key
 * that no index serves fails /db/schema/foreign-keys-indexed until it gets
 * an index (in a migration) or an entry here.
 */
static const struct
{
	const gchar *key;
	const gchar *reason;
} exempt[] = {
	{ "api_token.api_token_made_by_fkey",
	  "the referencing table stays small: an installation has a handful of tokens, and "
	  "api_token_made_by_idx serves the live ones" },
	{ "compat_folder_acceptance.compat_folder_acceptance_profile_id_fkey",
	  "conversion profiles are never deleted (the guard trigger refuses it)" },
	{ "compat_folder_acceptance.compat_folder_acceptance_revision",
	  "profile revisions are never deleted or changed (conversion_profile_revision_no_change)" },
	{ "compat_session.compat_session_device_fkey",
	  "served by compat_session_device_idx (device_id, last_seen), whose first column is the device's own id" },
	{ "compat_verdict_acceptance.compat_verdict_acceptance_profile_id_fkey",
	  "conversion profiles are never deleted (the guard trigger refuses it)" },
	{ "compat_verdict_acceptance.compat_verdict_acceptance_revision",
	  "profile revisions are never deleted or changed (conversion_profile_revision_no_change)" },
	{ "conversion_memory.conversion_memory_conversion_id_fkey",
	  "conversions are never deleted: their records are kept" },
	{ "conversion_memory.conversion_memory_revision_id_fkey",
	  "profile revisions are never deleted or changed" },
	{ "conversion_profile.conversion_profile_copied_from_fkey",
	  "conversion profiles are never deleted, and there are a handful" },
	{ "conversion_profile.conversion_profile_current",
	  "profile revisions are never deleted or changed; the primary key on id serves it besides" },
	{ "conversion_profile_assignment.conversion_profile_assignment_profile",
	  "conversion profiles are never deleted, and there is an assignment for each library folder at most" },
	{ "conversion_profile_assignment.conversion_profile_assignment_revision",
	  "profile revisions are never deleted or changed" },
	{ "conversion_profile_proof.conversion_profile_proof_carried_from_fkey",
	  "proofs are never deleted" },
	{ "conversion_run.conversion_run_revision_id_fkey",
	  "profile revisions are never deleted or changed" },
	{ "conversion_run.conversion_run_title_id_fkey",
	  "a run is started by a person: there are tens of them, not thousands" },
	{ "conversion_run_wait.conversion_run_wait_volume_id_fkey",
	  "a row for each run and volume while the run waits, deleted when it goes on: a few rows" },
	{ "download_path_map.download_path_map_volume_id_fkey",
	  "a download client's path maps: a few rows" },
	{ "meta_episode.meta_episode_season",
	  "served by meta_episode_pkey (title_id, season_number, number, source), whose first columns narrow the "
	  "look-up to one season's episodes" },
	{ "quality_profile.quality_profile_copied_from_fkey",
	  "quality profiles are a handful" },
	{ "worker_volume.worker_volume_volume_id_fkey",
	  "the volumes each worker reaches: a few rows" },
};

/* Spec: every foreign key that a delete follows has an index that serves
 * it, or a reason in the list above. */
static void
test_foreign_keys_indexed(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *found = NULL;
	g_auto(GStrv) keys = NULL;
	GString *problems = g_string_new(NULL);
	guint i;
	guint j;

	if (fx->db == NULL) {
		g_string_free(problems, TRUE);
		return;
	}
	found = axis_test_db_query(fx->db, unindexed_sql);
	keys = g_strsplit(found != NULL ? found : "", ",", -1);
	for (i = 0; keys[i] != NULL; i++) {
		gboolean listed = FALSE;

		if (*keys[i] == '\0')
			continue;
		for (j = 0; j < G_N_ELEMENTS(exempt); j++)
			listed = listed || strcmp(exempt[j].key, keys[i]) == 0;
		if (!listed)
			g_string_append_printf(problems, "\n  %s has no index that serves it: add one in a migration, or "
				"an entry with its reason to exempt[] in tests/test-db-schema.c", keys[i]);
	}
	/* An entry for a key that is gone, or that has an index now, goes. */
	for (j = 0; j < G_N_ELEMENTS(exempt); j++) {
		gboolean still = FALSE;

		g_assert_cmpuint(strlen(exempt[j].reason), >, 10);
		for (i = 0; keys[i] != NULL; i++)
			still = still || strcmp(exempt[j].key, keys[i]) == 0;
		if (!still)
			g_string_append_printf(problems, "\n  %s is in exempt[] but is gone or has an index now: remove the "
				"entry", exempt[j].key);
	}
	if (problems->len > 0)
		g_error("foreign keys:%s", problems->str);
	g_string_free(problems, TRUE);
}

/* The test above catches a key without an index: one made here. */
static void
test_foreign_keys_unindexed_caught(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *found = NULL;

	if (fx->db == NULL)
		return;
	exec(fx, "CREATE TABLE household_shelf (id bigint PRIMARY KEY, movie_id bigint REFERENCES movie (id)"
		" ON DELETE CASCADE)");
	found = axis_test_db_query(fx->db, unindexed_sql);
	g_assert_nonnull(strstr(found, "household_shelf.household_shelf_movie_id_fkey"));
	/* A partial index on "movie_id IS NOT NULL" serves it; one on another
	 * condition does not. */
	exec(fx, "CREATE INDEX household_shelf_odd ON household_shelf (movie_id) WHERE id > 10");
	g_free(found);
	found = axis_test_db_query(fx->db, unindexed_sql);
	g_assert_nonnull(strstr(found, "household_shelf.household_shelf_movie_id_fkey"));
	exec(fx, "CREATE INDEX household_shelf_movie ON household_shelf (movie_id) WHERE movie_id IS NOT NULL");
	g_free(found);
	found = axis_test_db_query(fx->db, unindexed_sql);
	g_assert_null(strstr(found, "household_shelf"));
}

#define ADD(path, func) \
	g_test_add(path, Fixture, NULL, fixture_setup, func, fixture_teardown)

int
main(int argc, char **argv)
{
	guint i;

	g_test_init(&argc, &argv, NULL);

	ADD("/db/schema/manifest", test_manifest);
	ADD("/db/schema/clean", test_clean);
	ADD("/db/schema/restored-checks", test_restored_checks);
	for (i = 0; i < G_N_ELEMENTS(drifts); i++) {
		g_autofree gchar *path = g_strdup_printf("/db/schema/drift/%s", drifts[i].name);

		g_test_add(path, Fixture, &drifts[i], fixture_setup, test_drift, fixture_teardown);
	}
	ADD("/db/schema/drift/invalid-index", test_drift_invalid_index);
	ADD("/db/schema/foreign-objects", test_foreign_objects);
	ADD("/db/schema/foreign-objects-that-interfere", test_foreign_objects_that_interfere);
	ADD("/db/schema/warn", test_warn);
	ADD("/db/schema/locked", test_locked);
	g_test_add_func("/db/schema/compare", test_compare);
	ADD("/db/schema/foreign-keys-indexed", test_foreign_keys_indexed);
	ADD("/db/schema/foreign-keys-unindexed-caught", test_foreign_keys_unindexed_caught);

	return g_test_run();
}
