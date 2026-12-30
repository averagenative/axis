/*
 * test-conversion-runs.c - conversion runs against a database: the list
 * (ranked by estimated saving, a series kept together and its episodes in
 * order, every file left out with its one reason), the scopes, the step
 * asking for one file at a time through the single conversion's request,
 * each automatic pause and wait, trials then replacing originals without a
 * new list, caps, hours, cancelling, a restart mid-run, an offline volume
 * (the list and its pages at scale: tests/test-web-conversion-runs.c)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Files are written to a scratch disk at the sizes their probe records
 * imply and scanned by the real scanner; the probe records are written by
 * SQL (tests/axis-test-savings.h), and the worker is rows of the database
 * with measured software encoders.  No encoder runs: a conversion the run
 * asked for is ended by the test, the way its finish job would end it, so
 * that what the run makes of each ending can be shown.  Where the claim,
 * check 10 and the placement themselves are shown (kept files), the test
 * claims the work as a worker would, writes an output of its own to the
 * disk's work area, and lets the real finish job check it again (checks 1,
 * 2, 9 and 10, which need no encoder) and place it.  Without a database
 * every test skips; none needs ffmpeg.
 */

#include <glib.h>
#include <glib/gstdio.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "axis-test-analysis.h"
#include "axis-test-case.h"
#include "axis-test-db.h"
#include "axis-test-jobs.h"
#include "axis-test-library.h"
#include "axis-test-savings.h"
#include "axis-test-storage.h"
#include "api/axis-worker-proto.h"
#include "api/axis-worker-store.h"
#include "jobs/axis-job-error.h"
#include "jobs/axis-job-lifecycle.h"
#include "library/axis-analysis.h"
#include "probe/axis-probe.h"
#include "storage/axis-file-check.h"
#include "transcode/axis-convert-picture.h"
#include "storage/axis-volume-write.h"
#include "transcode/axis-conversion.h"
#include "transcode/axis-conversion-run.h"
#include "transcode/axis-convert-caps.h"
#include "transcode/axis-estimator.h"
#include "transcode/axis-estimator-private.h"
#include "transcode/axis-profile-store.h"

typedef struct
{
	gint64               root;
	gchar               *rel;
	AxisTestProbeStream  streams[3];
	gint                 season;
	gint                 episode;
} Pending;

typedef struct
{
	AxisTestLibrary    *t;
	AxisSettings       *settings;
	AxisEstimator      *estimator;
	AxisProbe          *probe;
	AxisConversions    *conv;
	AxisConversionRuns *runs;
	gchar              *disk;
	gint64              volume;
	gint64              movies;
	gint64              tv;
	gint64              space_saver;
	gint64              worker;
	AxisCompatVerdict   verdict;
	const gchar        *accepted;	/* the acceptance of an unknown verdict, or NULL */
	GPtrArray          *pending;
	GPtrArray          *strings;	/* what Q() read, freed at the end */
} Fixture;

static AxisCompatVerdict
verdict_of(
	gpointer     data,
	gint64       root_id,
	const gchar *slug,
	gchar      **accepted
){
	Fixture *fx = data;

	*accepted = g_strdup(fx->accepted);
	return fx->verdict;
}

static void
pending_free(gpointer data)
{
	Pending *p = data;

	g_free(p->rel);
	g_free(p);
}

static void
set(
	Fixture     *fx,
	const gchar *key,
	const gchar *value
){
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_settings_set(fx->settings, key, value, &error));
	g_assert_no_error(error);
}

static void
sql(
	Fixture     *fx,
	const gchar *format,
	...
) G_GNUC_PRINTF(2, 3);

static void
sql(
	Fixture     *fx,
	const gchar *format,
	...
){
	g_autoptr(GError) error = NULL;
	g_autofree gchar *statement = NULL;
	va_list args;

	va_start(args, format);
	statement = g_strdup_vprintf(format, args);
	va_end(args);
	if (!axis_db_pool_exec(fx->t->pool, statement, 0, NULL, NULL, &error))
		g_error("%s: %s", statement, error->message);
}

/* @text, freed with the fixture. */
static const gchar *
keep(
	Fixture *fx,
	gchar   *text
){
	if (text != NULL)
		g_ptr_array_add(fx->strings, text);
	return text;
}

#define N(fx, ...) axis_test_library_n((fx)->t, __VA_ARGS__)
#define Q(fx, ...) keep((fx), axis_test_library_q((fx)->t, __VA_ARGS__))
/* The same, for the caller to free. */
#define QA(fx, ...) axis_test_library_q((fx)->t, __VA_ARGS__)

/* A worker as its register leaves it: connected now, the disk proved, its
 * software encoders measured (the hardware ones not usable here). */
static gint64
add_worker(
	Fixture     *fx,
	const gchar *name,
	gint         max_jobs
){
	g_autoptr(AxisEncoderCapabilities) caps = axis_encoder_capabilities_new();
	g_autoptr(GError) error = NULL;
	g_autofree gchar *machine = axis_worker_machine(name);
	const AxisConvertEncoder *table = axis_convert_encoders();
	AxisDbConn *conn;
	gint64 id;
	guint i;

	sql(fx, "INSERT INTO worker (name, token_hash, registered_at, last_seen_at, max_jobs, worker_version)"
		" VALUES ('%s', md5('%s') || md5('%s'), now(), now(), %d, '1.0')", name, name, name, max_jobs);
	id = N(fx, "SELECT id FROM worker WHERE name = '%s'", name);
	sql(fx, "INSERT INTO worker_volume (worker_id, volume_id, path) VALUES (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT
		", '/media/disk1')", id, fx->volume);
	caps->tool_version = g_strdup("8.1.3");
	caps->tool_digest = g_strdup("0000000000000000000000000000000000000000000000000000000000000000");
	caps->aac = caps->mov_text = caps->subrip = TRUE;
	for (i = 0; i < AXIS_CONVERT_N_ENCODERS; i++) {
		gboolean soft = table[i].family == AXIS_ENCODER_SOFTWARE;

		axis_encoder_capabilities_set(caps, &table[i], soft, soft && table[i].ten_bit, soft && table[i].ten_bit,
			soft ? NULL : "not on this test's worker");
	}
	conn = axis_db_pool_acquire(fx->t->pool, &error);
	g_assert_nonnull(conn);
	g_assert_true(axis_convert_capabilities_store(conn, machine, caps, &error));
	axis_db_pool_release(fx->t->pool, conn);
	g_assert_no_error(error);
	return id;
}

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;

	memset(fx, 0, sizeof(*fx));
	fx->strings = g_ptr_array_new_with_free_func(g_free);
	axis_test_log_init();
	axis_test_log_reset();
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*is offline at*");
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*does not match what is at*");
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "conversions: *");
	fx->t = axis_test_library_new(12);
	if (fx->t == NULL)
		return;
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	fx->settings = axis_settings_new();
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_ESTIMATE_MODULE_ID, axis_estimator_get_setting_table(),
		&error));
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_ANALYSIS_MODULE_ID, axis_analysis_get_setting_table(),
		&error));
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_CONVERSION_MODULE_ID,
		axis_conversions_get_setting_table(), &error));
	g_assert_true(axis_settings_load(fx->settings, NULL, &error));
	g_assert_no_error(error);
	set(fx, AXIS_CONVERSION_SETTING_MIN_FREE, "1MiB");
	set(fx, AXIS_CONVERSION_SETTING_MIN_FREE_PERCENT, "0");

	fx->estimator = axis_estimator_new(fx->t->pool, fx->t->storage, fx->settings);
	fx->probe = axis_probe_new(fx->t->pool, fx->t->storage, NULL);
	g_assert_true(axis_profile_store_sync_builtins(fx->t->pool, NULL, &error));
	g_assert_no_error(error);
	fx->conv = axis_conversions_new(fx->t->pool, fx->settings, fx->t->storage, fx->probe, fx->estimator);
	fx->verdict = AXIS_VERDICT_SAFE;
	axis_conversions_set_verdict(fx->conv, verdict_of, fx);
	fx->runs = axis_conversion_runs_new(fx->conv);

	fx->disk = axis_test_library_disk(fx->t, "disk1");
	fx->volume = axis_test_library_add_volume(fx->t, fx->disk, "Disk one");
	fx->movies = axis_test_library_add_root(fx->t, fx->volume, fx->disk, "Movies", AXIS_MEDIA_MOVIES);
	fx->tv = axis_test_library_add_root(fx->t, fx->volume, fx->disk, "TV", AXIS_MEDIA_TV);
	fx->space_saver = N(fx, "SELECT current_revision_id FROM conversion_profile WHERE slug = 'space_saver'");
	fx->worker = add_worker(fx, "garage", 1);
	fx->pending = g_ptr_array_new_with_free_func(pending_free);
	/* A run of trials pauses once enough have passed to prove its revision:
	 * the tests of that set this lower. */
	set(fx, AXIS_CONVERSION_SETTING_PROVE_TRIALS, "20");
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	g_ptr_array_unref(fx->strings);
	if (fx->t == NULL) {
		axis_test_log_reset();
		return;
	}
	g_ptr_array_unref(fx->pending);
	axis_conversion_runs_unref(fx->runs);
	axis_conversions_unref(fx->conv);
	axis_probe_unref(fx->probe);
	axis_estimator_unref(fx->estimator);
	axis_settings_unref(fx->settings);
	g_free(fx->disk);
	axis_test_library_free(fx->t);
	axis_test_log_reset();
}

AXIS_TEST_DB_CASES(Fixture, fx->t != NULL)

/* ── The library ────────────────────────────────────────────────── */

static const gchar *
root_dir(
	Fixture *fx,
	gint64   root
){
	return root == fx->tv ? "TV" : "Movies";
}

/* A video of @mbits Mbit/s (H.264 1080p, AAC stereo), one second long,
 * written now and probed by settle(); @codec and @uncertain for the files
 * the estimator leaves out. */
static void
put_video(
	Fixture     *fx,
	gint64       root,
	const gchar *rel,
	const gchar *codec,
	gdouble      mbits,
	gboolean     uncertain,
	gint         season,
	gint         episode
){
	Pending *p = g_new0(Pending, 1);

	p->root = root;
	p->rel = g_strdup(rel);
	p->season = season;
	p->episode = episode;
	p->streams[0].kind = "video";
	p->streams[0].codec = codec;
	p->streams[0].bitrate = (gint64)(mbits * 1000000);
	p->streams[0].width = 1920;
	p->streams[0].height = 1080;
	p->streams[0].fps = 24.0;
	p->streams[0].hdr = "sdr";
	p->streams[0].hdr_uncertain = uncertain;
	p->streams[0].field_order = "progressive";
	p->streams[1].kind = "audio";
	p->streams[1].codec = "aac";
	p->streams[1].bitrate = 128000;
	p->streams[1].channels = 2;
	p->streams[1].sample_rate = 48000;
	p->streams[1].lossless = "false";
	p->streams[1].language = "eng";
	axis_test_scenario_put(fx->disk, root_dir(fx, root), rel, axis_test_savings_size(p->streams, 1.0));
	g_ptr_array_add(fx->pending, p);
}

static void
movie(
	Fixture     *fx,
	const gchar *title,
	gdouble      mbits
){
	g_autofree gchar *rel = g_strdup_printf("%s/%s.mkv", title, title);

	put_video(fx, fx->movies, rel, "h264", mbits, FALSE, -1, -1);
}

static void
episode(
	Fixture     *fx,
	const gchar *show,
	gint         season,
	gint         number,
	gdouble      mbits
){
	g_autofree gchar *rel = g_strdup_printf("%s/Season %02d/%s - S%02dE%02d.mkv", show, season, show, season, number);

	put_video(fx, fx->tv, rel, "h264", mbits, FALSE, season, number);
}

static gint64
file_of(
	Fixture     *fx,
	gint64       root,
	const gchar *rel
){
	return axis_test_scenario_file(fx->t, root, rel);
}

/* Scans both roots and writes the probe records of what was put. */
static void
settle(Fixture *fx)
{
	guint i;

	axis_scan_result_free(axis_test_library_scan_expect(fx->t, fx->movies, AXIS_SCAN_COMPLETE, AXIS_SCAN_REASON_NONE));
	axis_scan_result_free(axis_test_library_scan_expect(fx->t, fx->tv, AXIS_SCAN_COMPLETE, AXIS_SCAN_REASON_NONE));
	for (i = 0; i < fx->pending->len; i++) {
		Pending *p = g_ptr_array_index(fx->pending, i);
		gint64 id = file_of(fx, p->root, p->rel);

		if (N(fx, "SELECT count(*) FROM media_info WHERE file_id = %" G_GINT64_FORMAT, id) > 0)
			continue;
		axis_test_savings_probe(fx->t, id, "matroska,webm", 1.0, p->streams, "false");
		sql(fx, "UPDATE media_stream SET pixel_format = 'yuv420p' WHERE file_id = %" G_GINT64_FORMAT " AND kind = 'video'",
			id);
	}
}

/* The series at @show's folder, identified (linked) as the made-up series
 * @title, with its files' episodes as their names say. */
static gint64
identify_series(
	Fixture     *fx,
	const gchar *show,
	const gchar *title,
	gint         year
){
	gint64 title_id;
	gint64 identity;
	guint i;

	sql(fx, "INSERT INTO meta_title (kind, title, year, status, provider, provider_id, detail_fetched_at, name_keys)"
		" VALUES ('series', '%s', %d, 'ended', 'fixture', 'test-%s', now(), lower(replace('%s', ' ', '')))", title, year,
		show, title);
	title_id = N(fx, "SELECT id FROM meta_title WHERE provider_id = 'test-%s'", show);
	sql(fx, "INSERT INTO library_identity (root_id, scope_hash, unit_kind, rel_path, state, confidence, title_id,"
		" linked_how) VALUES (%" G_GINT64_FORMAT ", library_path_hash('%s'), 'folder', '%s', 'linked', 'sure', %"
		G_GINT64_FORMAT ", 'auto')", fx->tv, show, show, title_id);
	identity = N(fx, "SELECT id FROM library_identity WHERE root_id = %" G_GINT64_FORMAT " AND rel_path = '%s'", fx->tv,
		show);
	for (i = 0; i < fx->pending->len; i++) {
		Pending *p = g_ptr_array_index(fx->pending, i);
		gint64 file;

		if (p->root != fx->tv || !g_str_has_prefix(p->rel, show) || p->rel[strlen(show)] != '/')
			continue;
		file = file_of(fx, p->root, p->rel);
		sql(fx, "INSERT INTO library_identity_file (file_id, identity_id, best, quality) VALUES (%" G_GINT64_FORMAT ", %"
			G_GINT64_FORMAT ", false, 'webdl_1080p')", file, identity);
		if (p->season >= 0)
			sql(fx, "INSERT INTO library_identity_episode (file_id, position, season_number, number) VALUES (%"
				G_GINT64_FORMAT ", 0, %d, %d)", file, p->season, p->episode);
	}
	return title_id;
}

/* ── Runs ───────────────────────────────────────────────────────── */

static gint64
make_run(
	Fixture                *fx,
	AxisConversionRunScope  scope,
	const gint64           *roots,
	guint                   n_roots,
	gint64                  title,
	gint64                  revision
){
	g_autoptr(GError) error = NULL;
	gint64 id = 0;

	g_assert_true(axis_conversion_runs_create(fx->runs, scope, roots, n_roots, title, revision, "alice", &id, &error));
	g_assert_no_error(error);
	g_assert_cmpint(id, >, 0);
	g_assert_cmpstr(Q(fx, "SELECT state FROM conversion_run WHERE id = %" G_GINT64_FORMAT, id), ==, "listing");
	/* The job's work, done here. */
	g_assert_true(axis_conversion_runs_build_list(fx->runs, id, NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(Q(fx, "SELECT state FROM conversion_run WHERE id = %" G_GINT64_FORMAT, id), ==, "ready");
	return id;
}

static void
start(
	Fixture                *fx,
	gint64                  run,
	AxisConversionOutcome   outcome
){
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_conversion_runs_start(fx->runs, run, outcome, outcome == AXIS_CONVERSION_REPLACE, "alice",
		&error));
	g_assert_no_error(error);
}

static AxisConversionRunStepReport
step(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	AxisConversionRunStepReport report;

	g_assert_true(axis_conversion_runs_step(fx->runs, &report, &error));
	g_assert_no_error(error);
	return report;
}

static gchar *
run_state(
	Fixture *fx,
	gint64   run
){
	return QA(fx, "SELECT state || coalesce('/' || pause_code, '') || coalesce('+' || wait_code, '') FROM conversion_run"
		" WHERE id = %" G_GINT64_FORMAT, run);
}

static void
assert_state(
	Fixture     *fx,
	gint64       run,
	const gchar *expected
){
	g_autofree gchar *state = run_state(fx, run);

	if (g_strcmp0(state, expected) != 0) {
		g_autofree gchar *why = QA(fx, "SELECT coalesce(pause_text, '') || ' | ' || coalesce(wait_text, '') FROM"
			" conversion_run WHERE id = %" G_GINT64_FORMAT, run);

		g_error("run %" G_GINT64_FORMAT " is %s, not %s (%s)", run, state, expected, why);
	}
}

/* The files of the run in flight, in the run's order, as "name" of their
 * paths' last part. */
static const gchar *
asked_names(
	Fixture *fx,
	gint64   run
){
	return Q(fx, "SELECT coalesce(string_agg(regexp_replace(rel_path, '^.*/', ''), ',' ORDER BY position), '')"
		" FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT " AND state = 'asked'", run);
}

/* The conversion of the entry in flight named @name. */
static gint64
asked_conversion(
	Fixture     *fx,
	gint64       run,
	const gchar *name
){
	return N(fx, "SELECT conversion_id FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT " AND state = 'asked'"
		" AND rel_path LIKE '%%%s'", run, name);
}

/* Ends a conversion the way its finish job would have: done (with its ten
 * checks passed and the converted file's size), rejected by @check, or
 * failed. */
static void
end_conversion(
	Fixture     *fx,
	gint64       conversion,
	const gchar *state,
	gint         check,
	gdouble      ratio
){
	if (g_strcmp0(state, "done") == 0) {
		sql(fx, "INSERT INTO conversion_check (conversion_id, number, result, detail) SELECT %" G_GINT64_FORMAT ", n,"
			" 'passed', 'as planned' FROM generate_series(1, 10) n", conversion);
		/* Passed by this build's rules, as a conversion's checks record it. */
		sql(fx, "UPDATE conversion SET state = 'done', finished_at = now(), output_size = (src_size * %f)::bigint,"
			" output_reported = (src_size * %f)::bigint, trial_name = CASE WHEN outcome = 'trial' THEN 'trial-' || id || '.mkv'"
			" END, trial_state = CASE WHEN outcome = 'trial' THEN 'kept' END, checks_version = %d WHERE id = %"
			G_GINT64_FORMAT, ratio, ratio, AXIS_CONVERSION_CHECKS_VERSION, conversion);
	} else if (g_strcmp0(state, "rejected") == 0) {
		sql(fx, "UPDATE conversion SET state = 'rejected', failed_check = %d, finished_at = now(),"
			" result_text = 'Rejected by check %d in this test.' WHERE id = %" G_GINT64_FORMAT, check, check, conversion);
	} else {
		sql(fx, "UPDATE conversion SET state = '%s', finished_at = now(), result_text = 'It %s in this test.' WHERE id = %"
			G_GINT64_FORMAT, state, state, conversion);
	}
}

/* Ends the one conversion in flight of @run, done. */
static void
end_asked(
	Fixture     *fx,
	gint64       run,
	const gchar *state,
	gint         check
){
	gint64 conversion = N(fx, "SELECT conversion_id FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND state = 'asked' ORDER BY position LIMIT 1", run);

	g_assert_cmpint(conversion, >, 0);
	end_conversion(fx, conversion, state, check, 0.4);
}

static gchar *
unit_order(
	Fixture *fx,
	gint64   run
){
	return QA(fx, "SELECT string_agg(u.kind || ':' || coalesce(t.title, regexp_replace(u.rel_path, '^.*/', '')), ','"
		" ORDER BY u.position) FROM conversion_run_unit u LEFT JOIN meta_title t ON t.id = u.title_id WHERE u.run_id = %"
		G_GINT64_FORMAT, run);
}

static gchar *
entry_order(
	Fixture *fx,
	gint64   run
){
	return QA(fx, "SELECT string_agg(regexp_replace(rel_path, '^.*/', ''), ',' ORDER BY position)"
		" FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT, run);
}

static gint64
reason_count(
	Fixture     *fx,
	gint64       run,
	const gchar *reason
){
	return N(fx, "SELECT coalesce((SELECT files FROM conversion_run_reason WHERE run_id = %" G_GINT64_FORMAT
		" AND reason = '%s'), 0)", run, reason);
}

/* Four movies to convert, scanned and probed: by saving, Copper Road,
 * Glass Orchard, Lantern Hill, Paper Tide. */
static void
four_movies(Fixture *fx)
{
	movie(fx, "Lantern Hill (2001)", 12);
	movie(fx, "Copper Road (2002)", 24);
	movie(fx, "Glass Orchard (2003)", 18);
	movie(fx, "Paper Tide (2004)", 9);
	settle(fx);
}

/* ── The list ───────────────────────────────────────────────────── */

/*
 * Spec (conversion-runs): A suggested list ranked by saving; Files left out
 * keep their reason.  The list holds what the estimator would convert,
 * largest estimated saving first, with the estimator's own figures; every
 * other file of the scope is counted under the one reason that keeps it
 * out (the conversions' memory and a conversion in flight before the
 * estimate), and can be looked at.
 */
static void
test_list_ranked(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GArray) estimates = NULL;
	g_autoptr(GPtrArray) left = NULL;
	g_autoptr(AxisConversionRunInfo) info = NULL;
	g_autofree gchar *order = NULL;
	gint64 copper;
	gint64 lantern;
	gint64 run;
	gint64 conversion = 0;
	gboolean more = FALSE;
	guint i;

	movie(fx, "Lantern Hill (2001)", 12);
	movie(fx, "Copper Road (2002)", 24);
	movie(fx, "Glass Orchard (2003)", 18);
	movie(fx, "Paper Tide (2004)", 9);
	put_video(fx, fx->movies, "Quiet Field (2005)/Quiet Field (2005).mkv", "hevc", 1.5, FALSE, -1, -1);
	put_video(fx, fx->movies, "Faint Signal (2006)/Faint Signal (2006).mkv", "h264", 12, TRUE, -1, -1);
	movie(fx, "Worn Map (2007)", 12);
	movie(fx, "Second Look (2008)", 12);
	movie(fx, "Busy Line (2009)", 12);
	axis_test_scenario_put(fx->disk, "Movies", "Unread (2010)/Unread (2010).mkv", 5000);
	settle(fx);
	/* A hard link makes a file pinned: both its names are. */
	{
		g_autofree gchar *from = g_build_filename(fx->disk, "Movies", "Worn Map (2007)", "Worn Map (2007).mkv", NULL);
		g_autofree gchar *to = g_build_filename(fx->disk, "Movies", "Worn Map (2007)", "Worn Map copy.mkv", NULL);

		g_assert_cmpint(link(from, to), ==, 0);
		axis_scan_result_free(axis_test_library_scan_expect(fx->t, fx->movies, AXIS_SCAN_COMPLETE,
			AXIS_SCAN_REASON_NONE));
	}
	/* Remembered as not worth it with this revision; one in flight. */
	sql(fx, "INSERT INTO conversion_memory (file_id, revision_id, reason) VALUES (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT
		", 'not_worth_it')", file_of(fx, fx->movies, "Second Look (2008)/Second Look (2008).mkv"), fx->space_saver);
	g_assert_true(axis_conversions_request(fx->conv, file_of(fx, fx->movies, "Busy Line (2009)/Busy Line (2009).mkv"),
		fx->space_saver, AXIS_CONVERSION_TRIAL, FALSE, "bob", &conversion, &error));
	g_assert_no_error(error);

	run = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	order = entry_order(fx, run);
	g_assert_cmpstr(order, ==, "Copper Road (2002).mkv,Glass Orchard (2003).mkv,Lantern Hill (2001).mkv,"
		"Paper Tide (2004).mkv");
	/* Every movie is a unit of its own, ranked by its saving. */
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_unit WHERE run_id = %" G_GINT64_FORMAT
		" AND kind = 'file' AND files = 1", run), ==, 4);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM (SELECT position, bytes - mid AS saving, lag(bytes - mid) OVER (ORDER BY"
		" position) AS before FROM conversion_run_unit WHERE run_id = %" G_GINT64_FORMAT ") t WHERE t.saving > t.before",
		run), ==, 0);
	/* The estimator's own figures. */
	copper = file_of(fx, fx->movies, "Copper Road (2002)/Copper Road (2002).mkv");
	g_assert_true(axis_estimator_estimate_file(fx->estimator, copper, &estimates, &error));
	g_assert_no_error(error);
	for (i = 0; i < estimates->len; i++) {
		const AxisFileEstimate *e = &g_array_index(estimates, AxisFileEstimate, i);

		if (g_strcmp0(e->target.id, "space_saver") != 0)
			continue;
		g_assert_cmpint(N(fx, "SELECT mid FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT " AND file_id = %"
			G_GINT64_FORMAT, run, copper), ==, e->result.mid);
		g_assert_cmpint(N(fx, "SELECT low FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT " AND file_id = %"
			G_GINT64_FORMAT, run, copper), ==, e->result.low);
	}
	/* What is left out, and why. */
	g_assert_cmpint(reason_count(fx, run, "already_efficient") + reason_count(fx, run, "better_codec"), ==, 1);
	g_assert_cmpint(reason_count(fx, run, "hdr_uncertain"), ==, 1);
	g_assert_cmpint(reason_count(fx, run, "pinned"), ==, 2);
	g_assert_cmpint(reason_count(fx, run, "not_probed"), ==, 1);
	g_assert_cmpint(reason_count(fx, run, "not_worth_it"), ==, 1);
	g_assert_cmpint(reason_count(fx, run, "in_flight"), ==, 1);
	g_assert_cmpint(N(fx, "SELECT scope_files FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==, 11);
	g_assert_true(axis_conversion_runs_excluded(fx->runs, run, "pinned", 0, 0, 1, &left, &more, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(left->len, ==, 1);
	g_assert_true(more);
	g_assert_cmpstr(((AxisConversionRunExcluded *)g_ptr_array_index(left, 0))->rel_path, !=, NULL);
	g_clear_pointer(&left, g_ptr_array_unref);
	{
		const AxisConversionRunExcluded *first = NULL;
		g_autoptr(GPtrArray) all = NULL;
		g_autoptr(GPtrArray) rest = NULL;

		g_assert_true(axis_conversion_runs_excluded(fx->runs, run, "pinned", 0, 0, 10, &all, &more, &error));
		g_assert_cmpuint(all->len, ==, 2);
		first = g_ptr_array_index(all, 0);
		g_assert_true(axis_conversion_runs_excluded(fx->runs, run, "pinned", first->size, first->file_id, 10, &rest,
			&more, &error));
		g_assert_cmpuint(rest->len, ==, 1);
		g_assert_false(more);
	}

	/* The summary: the list's totals and the scope. */
	if (!axis_conversion_runs_get(fx->runs, run, &info, &error))
		g_error("the run's summary: %s", error->message);
	g_assert_no_error(error);
	g_assert_cmpint(info->units, ==, 4);
	g_assert_cmpint(info->files, ==, 4);
	g_assert_cmpint(info->waiting, ==, 4);
	g_assert_cmpstr(info->scope_text, ==, "Every movie library folder");
	g_assert_cmpint(info->bytes, ==, N(fx, "SELECT sum(size) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT,
		run));
	g_assert_cmpint(info->mid, <, info->bytes);
	lantern = file_of(fx, fx->movies, "Lantern Hill (2001)/Lantern Hill (2001).mkv");
	g_assert_cmpint(lantern, >, 0);
	/* Nothing is converted by making a list. */
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion WHERE run_id = %" G_GINT64_FORMAT, run), ==, 0);
}

/*
 * brought-over-not-kept.  A file whose link is kept by hand is left out of
 * the list with the reason "kept" ("Kept by hand"), for a movie's file and an
 * episode's alike, and counted under it; letting it go lists it again in the
 * next run.  A file brought over from Radarr or Sonarr (kept, kept_how and
 * hand_how 'brought': not upgraded automatically) is not kept for this: a run
 * without the choice lists it, a movie's and an episode's alike.  One
 * database holds both kinds, as one upgraded from before the change does.
 */
static void
test_list_kept(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *order = NULL;
	gint64 film;
	gint64 show;
	gint64 brought;
	gint64 run;

	movie(fx, "Lantern Hill (2001)", 12);
	movie(fx, "Copper Road (2002)", 24);
	movie(fx, "Glass Orchard (2003)", 18);
	movie(fx, "Paper Tide (2004)", 6);
	settle(fx);
	film = file_of(fx, fx->movies, "Lantern Hill (2001)/Lantern Hill (2001).mkv");
	show = file_of(fx, fx->movies, "Copper Road (2002)/Copper Road (2002).mkv");
	brought = file_of(fx, fx->movies, "Paper Tide (2004)/Paper Tide (2004).mkv");
	sql(fx, "INSERT INTO meta_title (kind, title, year, provider, provider_id) VALUES ('film', 'Kept Film', 2001,"
		" 'fixture', 'kept-film'), ('series', 'Kept Show', 2002, 'fixture', 'kept-show'), ('film', 'Brought Film',"
		" 2004, 'fixture', 'brought-film')");
	sql(fx, "INSERT INTO movie (title_id, quality_profile_id) SELECT t.id, (SELECT min(id) FROM quality_profile)"
		" FROM meta_title t WHERE t.provider_id IN ('kept-film', 'brought-film')");
	sql(fx, "INSERT INTO series (title_id, quality_profile_id) SELECT t.id, (SELECT min(id) FROM quality_profile)"
		" FROM meta_title t WHERE t.provider_id = 'kept-show'");
	/* Kept by hand: a movie's file, and an episode's that a person keeps
	 * after it was brought over (kept_how went, hand_how stayed). */
	sql(fx, "INSERT INTO movie_file (file_id, movie_id, quality, kept) SELECT %" G_GINT64_FORMAT
		", m.id, 'webdl_1080p',"
		" true FROM movie m JOIN meta_title t ON t.id = m.title_id WHERE t.provider_id = 'kept-film'", film);
	sql(fx, "INSERT INTO series_file (file_id, series_id, quality, kept, hand_how, hand_at) SELECT %" G_GINT64_FORMAT
		", id, 'webdl_1080p', true, 'brought', now() FROM series", show);
	/* Brought over, and not let go of. */
	sql(fx, "INSERT INTO movie_file (file_id, movie_id, quality, kept, kept_how, hand_how, hand_at) SELECT %"
		G_GINT64_FORMAT
		", m.id, 'webdl_1080p', true, 'brought', 'brought', now() FROM movie m JOIN meta_title t ON t.id = m.title_id"
		" WHERE t.provider_id = 'brought-film'", brought);

	run = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	order = entry_order(fx, run);
	g_assert_cmpstr(order, ==, "Glass Orchard (2003).mkv,Paper Tide (2004).mkv");
	g_assert_cmpint(reason_count(fx, run, "kept"), ==, 2);
	g_assert_cmpint(N(fx, "SELECT scope_files FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==, 4);
	/* Listed as any file: the choice does not cover it, and its marks stay. */
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND file_id = %" G_GINT64_FORMAT " AND NOT convert_kept", run, brought), ==, 1);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM movie_file WHERE file_id = %" G_GINT64_FORMAT
		" AND kept AND kept_how = 'brought' AND hand_how = 'brought'", brought), ==, 1);
	g_assert_cmpstr(axis_conversion_run_reason_label("kept"), ==, "Kept by hand: Axis does not replace this file");
	/* The help says what kept by hand means, how a file comes to be kept,
	 * that a brought-over file is not, and both ways on: the run's choice,
	 * and the file's own page. */
	g_assert_nonnull(strstr(axis_conversion_run_reason_help("kept"), "A file kept by hand is one a person chose "
		"to keep"));
	g_assert_nonnull(strstr(axis_conversion_run_reason_help("kept"), "Files brought over from Radarr or Sonarr are not "
		"kept: a run lists them like any other file."));
	g_assert_null(strstr(axis_conversion_run_reason_help("kept"), "every file brought over starts kept"));
	g_assert_nonnull(strstr(axis_conversion_run_reason_help("kept"), "\"Keep it by hand\""));
	g_assert_nonnull(strstr(axis_conversion_run_reason_help("kept"), "\"Also convert files Axis keeps\""));
	g_assert_nonnull(strstr(axis_conversion_run_reason_help("kept"), "on its movie or series page"));
	/* The default is off, and nothing of the choice is recorded. */
	g_assert_cmpstr(Q(fx, "SELECT convert_kept::text || coalesce(convert_kept_by, '-') FROM conversion_run WHERE id = %"
		G_GINT64_FORMAT, run), ==, "false-");

	/* A run planned before brought-over-not-kept left the brought-over file
	 * out as kept: that row is its history, kept as it was, and its list
	 * says what the file is now (brought over, not kept). */
	sql(fx, "INSERT INTO conversion_run_excluded (run_id, reason, file_id, size) SELECT %" G_GINT64_FORMAT
		", 'kept', id,"
		" size FROM library_file WHERE id = %" G_GINT64_FORMAT, run, brought);
	{
		g_autoptr(GError) error = NULL;
		g_autoptr(GPtrArray) left = NULL;
		gboolean more = FALSE;
		guint i;
		guint seen = 0;

		g_assert_true(axis_conversion_runs_excluded(fx->runs, run, "kept", 0, 0, 10, &left, &more, &error));
		g_assert_no_error(error);
		g_assert_cmpuint(left->len, ==, 3);
		for (i = 0; i < left->len; i++) {
			const AxisConversionRunExcluded *x = g_ptr_array_index(left, i);

			if (x->file_id == brought) {
				g_assert_false(x->kept);
				g_assert_cmpstr(x->kept_how, ==, "brought");
				seen++;
			} else {
				g_assert_true(x->kept);
				g_assert_null(x->kept_how);
				seen++;
			}
		}
		g_assert_cmpuint(seen, ==, 3);
	}

	/* A person lets one go: the next run lists it. */
	sql(fx, "UPDATE movie_file SET kept = false, kept_how = NULL WHERE file_id = %" G_GINT64_FORMAT, film);
	run = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	g_assert_cmpint(reason_count(fx, run, "kept"), ==, 1);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT, run), ==, 3);
}

/*
 * Spec (conversion-runs): A series is one unit.  Its episode files, in
 * whichever folder, are ranked together by their total saving and listed in
 * season and episode order; a TV folder that no identified series is is
 * taken as one; a file at a TV root's top is a unit of its own.
 */
static void
test_list_series(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) units = NULL;
	g_autoptr(AxisConversionRunUnit) harbour = NULL;
	g_autofree gchar *order = NULL;
	gboolean more = FALSE;
	gint64 run;

	/* Made in no order: the list puts them in order. */
	episode(fx, "Harbour Lights", 1, 3, 10);
	episode(fx, "Harbour Lights", 1, 1, 10);
	episode(fx, "Harbour Lights", 2, 1, 10);
	episode(fx, "Harbour Lights", 1, 2, 10);
	episode(fx, "Quiet Meadow", 1, 2, 30);
	episode(fx, "Quiet Meadow", 1, 1, 30);
	episode(fx, "Loose Folder", 1, 1, 14);
	put_video(fx, fx->tv, "Pilot.mkv", "h264", 11, FALSE, -1, -1);
	settle(fx);
	identify_series(fx, "Harbour Lights", "Harbour Lights", 2011);
	identify_series(fx, "Quiet Meadow", "Quiet Meadow", 2015);

	run = make_run(fx, AXIS_CONVERSION_RUN_TV, NULL, 0, 0, fx->space_saver);
	order = unit_order(fx, run);
	g_assert_cmpstr(order, ==, "series:Quiet Meadow,series:Harbour Lights,folder:Loose Folder,file:Pilot.mkv");
	g_clear_pointer(&order, g_free);
	order = entry_order(fx, run);
	g_assert_cmpstr(order, ==, "Quiet Meadow - S01E01.mkv,Quiet Meadow - S01E02.mkv,Harbour Lights - S01E01.mkv,"
		"Harbour Lights - S01E02.mkv,Harbour Lights - S01E03.mkv,Harbour Lights - S02E01.mkv,"
		"Loose Folder - S01E01.mkv,Pilot.mkv");
	/* Per unit, its progress from its files. */
	g_assert_true(axis_conversion_runs_units(fx->runs, run, 0, 50, &units, &more, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(units->len, ==, 4);
	g_assert_false(more);
	g_assert_cmpstr(((AxisConversionRunUnit *)g_ptr_array_index(units, 1))->title, ==, "Harbour Lights");
	g_assert_cmpint(((AxisConversionRunUnit *)g_ptr_array_index(units, 1))->year, ==, 2011);
	g_assert_cmpint(((AxisConversionRunUnit *)g_ptr_array_index(units, 1))->files, ==, 4);
	g_assert_cmpint(((AxisConversionRunUnit *)g_ptr_array_index(units, 1))->waiting, ==, 4);
	g_assert_true(axis_conversion_runs_unit(fx->runs, run, 2, &harbour, &error));
	g_assert_cmpint(harbour->files, ==, 4);
	/* A page of one: the pager says there is more. */
	g_clear_pointer(&units, g_ptr_array_unref);
	g_assert_true(axis_conversion_runs_units(fx->runs, run, 1, 1, &units, &more, &error));
	g_assert_cmpuint(units->len, ==, 1);
	g_assert_cmpint(((AxisConversionRunUnit *)g_ptr_array_index(units, 0))->position, ==, 2);
	g_assert_true(more);
}

/* Spec (conversion-runs): A film's file is a movie unit, listed under the
 * film's title; a movie nothing identifies stays a file. */
static void
test_list_movie_title(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *order = NULL;
	gint64 title_id;
	gint64 identity;
	gint64 file;
	gint64 run;

	movie(fx, "Lantern Hill (2001)", 20);
	movie(fx, "Copper Road (2002)", 10);
	settle(fx);
	sql(fx, "INSERT INTO meta_title (kind, title, year, status, provider, provider_id, detail_fetched_at, name_keys)"
		" VALUES ('film', 'Lantern Hill', 2001, 'released', 'fixture', 'test-lantern', now(), 'lanternhill')");
	title_id = N(fx, "SELECT id FROM meta_title WHERE provider_id = 'test-lantern'");
	sql(fx, "INSERT INTO library_identity (root_id, scope_hash, unit_kind, rel_path, state, confidence, title_id,"
		" linked_how) VALUES (%" G_GINT64_FORMAT ", library_path_hash('Lantern Hill (2001)'), 'folder',"
		" 'Lantern Hill (2001)', 'linked', 'sure', %" G_GINT64_FORMAT ", 'auto')", fx->movies, title_id);
	identity = N(fx, "SELECT id FROM library_identity WHERE title_id = %" G_GINT64_FORMAT, title_id);
	file = file_of(fx, fx->movies, "Lantern Hill (2001)/Lantern Hill (2001).mkv");
	sql(fx, "INSERT INTO library_identity_file (file_id, identity_id, best, quality) VALUES (%" G_GINT64_FORMAT ", %"
		G_GINT64_FORMAT ", false, 'webdl_1080p')", file, identity);

	run = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	order = unit_order(fx, run);
	g_assert_cmpstr(order, ==, "movie:Lantern Hill,file:Copper Road (2002).mkv");
}

/* Spec (conversion-runs): Scopes.  Libraries chosen, and one series. */
static void
test_list_scopes(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *order = NULL;
	gint64 title;
	gint64 run;
	gint64 roots[1];
	gint64 none = 0;

	movie(fx, "Lantern Hill (2001)", 12);
	episode(fx, "Harbour Lights", 1, 1, 10);
	episode(fx, "Harbour Lights", 1, 2, 10);
	episode(fx, "Quiet Meadow", 1, 1, 30);
	settle(fx);
	title = identify_series(fx, "Harbour Lights", "Harbour Lights", 2011);
	identify_series(fx, "Quiet Meadow", "Quiet Meadow", 2015);

	roots[0] = fx->movies;
	run = make_run(fx, AXIS_CONVERSION_RUN_ROOTS, roots, 1, 0, fx->space_saver);
	order = entry_order(fx, run);
	g_assert_cmpstr(order, ==, "Lantern Hill (2001).mkv");
	g_assert_cmpstr(Q(fx, "SELECT scope_text FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==,
		"The library folder Movies");
	g_clear_pointer(&order, g_free);

	run = make_run(fx, AXIS_CONVERSION_RUN_SERIES, NULL, 0, title, fx->space_saver);
	order = entry_order(fx, run);
	g_assert_cmpstr(order, ==, "Harbour Lights - S01E01.mkv,Harbour Lights - S01E02.mkv");
	g_assert_cmpstr(Q(fx, "SELECT scope_text FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==,
		"The series Harbour Lights (2011)");

	/* A person's click on the same roots in another order, its run not
	 * started: that run, not another (add-activity-feedback). */
	{
		gint64 both[2];
		gint64 first = 0;
		gint64 again = 0;
		gboolean created = FALSE;

		both[0] = fx->movies;
		both[1] = fx->tv;
		g_assert_true(axis_conversion_runs_create_full(fx->runs, AXIS_CONVERSION_RUN_ROOTS, both, 2, 0, fx->space_saver,
			FALSE, AXIS_CONVERSION_RUN_BY_SAVING, "alice", &first, &created, &error));
		g_assert_no_error(error);
		g_assert_true(created);
		both[0] = fx->tv;
		both[1] = fx->movies;
		g_assert_true(axis_conversion_runs_create_full(fx->runs, AXIS_CONVERSION_RUN_ROOTS, both, 2, 0, fx->space_saver,
			FALSE, AXIS_CONVERSION_RUN_BY_SAVING, "alice", &again, &created, &error));
		g_assert_no_error(error);
		g_assert_false(created);
		g_assert_cmpint(again, ==, first);
		/* The same selection with the other choice about kept files is
		 * another run (convert-kept-files). */
		g_assert_true(axis_conversion_runs_create_full(fx->runs, AXIS_CONVERSION_RUN_ROOTS, both, 2, 0, fx->space_saver,
			TRUE, AXIS_CONVERSION_RUN_BY_SAVING, "alice", &again, &created, &error));
		g_assert_no_error(error);
		g_assert_true(created);
		g_assert_cmpint(again, !=, first);
	}

	/* What a run cannot be made of. */
	g_assert_false(axis_conversion_runs_create(fx->runs, AXIS_CONVERSION_RUN_SERIES, NULL, 0, title + 1000,
		fx->space_saver, "alice", &none, &error));
	g_assert_error(error, AXIS_CONVERSION_ERROR, AXIS_CONVERSION_ERROR_REFUSED);
	g_clear_error(&error);
	g_assert_false(axis_conversion_runs_create(fx->runs, AXIS_CONVERSION_RUN_ROOTS, NULL, 0, 0, fx->space_saver,
		"alice", &none, &error));
	g_assert_error(error, AXIS_CONVERSION_ERROR, AXIS_CONVERSION_ERROR_REFUSED);
	g_clear_error(&error);
	g_assert_false(axis_conversion_runs_create(fx->runs, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver, NULL,
		&none, &error));
	g_assert_error(error, AXIS_CONVERSION_ERROR, AXIS_CONVERSION_ERROR_REFUSED);
}

/* ── Asking ─────────────────────────────────────────────────────── */

/*
 * Spec (conversion-runs): One file at a time, through the single request.
 * The run asks for its first file, an ordinary conversion of its own
 * (queued, its encode job for a worker, the run and the person recorded),
 * and for nothing more until it has ended; then the next, in the list's
 * order.  At once is a setting, never more than the workers can take.
 */
static void
test_one_at_a_time(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisConversionRunLimits limits;
	AxisConversionRunStepReport report;
	const gchar *names = NULL;
	gint64 conversion;
	gint64 run;

	four_movies(fx);
	run = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);

	/* Not started: nothing is asked for. */
	report = step(fx);
	g_assert_cmpuint(report.asked, ==, 0);
	start(fx, run, AXIS_CONVERSION_TRIAL);
	report = step(fx);
	g_assert_cmpuint(report.asked, ==, 1);
	names = asked_names(fx, run);
	g_assert_cmpstr(names, ==, "Copper Road (2002).mkv");
	conversion = asked_conversion(fx, run, "Copper Road (2002).mkv");
	/* An ordinary conversion, the run's. */
	g_assert_cmpstr(Q(fx, "SELECT state || ' ' || outcome || ' ' || requested_by || ' ' || source_hdr || ' ' || run_id"
		" FROM conversion WHERE id = %" G_GINT64_FORMAT, conversion), ==, keep(fx, g_strdup_printf("queued trial alice "
		"sdr %" G_GINT64_FORMAT, run)));
	g_assert_cmpint(N(fx, "SELECT count(*) FROM job j JOIN conversion c ON c.job_id = j.id WHERE c.id = %"
		G_GINT64_FORMAT " AND j.kind = 'convert.encode' AND j.state = 'queued'", conversion), ==, 1);
	g_assert_cmpint(N(fx, "SELECT run_entry_id FROM conversion WHERE id = %" G_GINT64_FORMAT, conversion), ==,
		N(fx, "SELECT id FROM conversion_run_entry WHERE conversion_id = %" G_GINT64_FORMAT, conversion));

	/* One at a time. */
	report = step(fx);
	g_assert_cmpuint(report.asked, ==, 0);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion WHERE run_id = %" G_GINT64_FORMAT, run), ==, 1);
	/* It ends: the next. */
	end_conversion(fx, conversion, "done", 0, 0.4);
	report = step(fx);
	g_assert_cmpuint(report.settled, ==, 1);
	g_assert_cmpuint(report.asked, ==, 1);
	names = asked_names(fx, run);
	g_assert_cmpstr(names, ==, "Glass Orchard (2003).mkv");
	g_assert_cmpstr(Q(fx, "SELECT state || ' ' || result_size FROM conversion_run_entry WHERE conversion_id = %"
		G_GINT64_FORMAT, conversion), ==, Q(fx, "SELECT 'done ' || output_size FROM conversion WHERE id = %"
		G_GINT64_FORMAT, conversion));

	/* Two at once, but the one worker takes one job at a time. */
	memset(&limits, 0, sizeof(limits));
	limits.at_once = 2;
	limits.window_start = limits.window_end = -1;
	g_assert_true(axis_conversion_runs_set_limits(fx->runs, run, &limits, "alice", &error));
	g_assert_no_error(error);
	report = step(fx);
	g_assert_cmpuint(report.asked, ==, 0);
	sql(fx, "UPDATE worker SET max_jobs = 4 WHERE id = %" G_GINT64_FORMAT, fx->worker);
	report = step(fx);
	g_assert_cmpuint(report.asked, ==, 1);
	names = asked_names(fx, run);
	g_assert_cmpstr(names, ==, "Glass Orchard (2003).mkv,Lantern Hill (2001).mkv");
	/* The rest, and the run finishes when its list is. */
	end_conversion(fx, asked_conversion(fx, run, "Glass Orchard (2003).mkv"), "done", 0, 0.4);
	end_conversion(fx, asked_conversion(fx, run, "Lantern Hill (2001).mkv"), "done", 0, 0.4);
	report = step(fx);
	g_assert_cmpuint(report.asked, ==, 1);
	end_asked(fx, run, "done", 0);
	step(fx);
	assert_state(fx, run, "finished");
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND state = 'done'", run), ==, 4);
}

/*
 * Spec (conversion-runs): A series is finished before the next.  With one
 * file at a time the run asks for a series' episodes one after another, in
 * order, before the next unit's; its progress reads "N of M".
 */
static void
test_series_together(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GString) asked = g_string_new(NULL);
	gint64 run;
	guint i;

	episode(fx, "Harbour Lights", 1, 2, 10);
	episode(fx, "Harbour Lights", 1, 1, 10);
	episode(fx, "Quiet Meadow", 1, 1, 30);
	episode(fx, "Quiet Meadow", 1, 2, 30);
	episode(fx, "Quiet Meadow", 1, 3, 30);
	settle(fx);
	identify_series(fx, "Harbour Lights", "Harbour Lights", 2011);
	identify_series(fx, "Quiet Meadow", "Quiet Meadow", 2015);
	run = make_run(fx, AXIS_CONVERSION_RUN_TV, NULL, 0, 0, fx->space_saver);
	start(fx, run, AXIS_CONVERSION_TRIAL);
	for (i = 0; i < 5; i++) {
		step(fx);
		g_string_append_printf(asked, "%s%s", i > 0 ? "," : "", asked_names(fx, run));
		if (i == 1) {
			g_autoptr(AxisConversionRunUnit) meadow = NULL;

			g_assert_true(axis_conversion_runs_unit(fx->runs, run, 1, &meadow, &error));
			g_assert_cmpint(meadow->done, ==, 1);
			g_assert_cmpint(meadow->asked, ==, 1);
			g_assert_cmpint(meadow->files, ==, 3);
		}
		end_asked(fx, run, "done", 0);
	}
	g_assert_cmpstr(asked->str, ==, "Quiet Meadow - S01E01.mkv,Quiet Meadow - S01E02.mkv,Quiet Meadow - S01E03.mkv,"
		"Harbour Lights - S01E01.mkv,Harbour Lights - S01E02.mkv");
	step(fx);
	assert_state(fx, run, "finished");
}

/*
 * Spec (conversion-runs): A series started is finished first.  The run went
 * on with the second series while the first one's files waited (its disk
 * away): when the first one's files can be asked for again, the run first
 * finishes the series it is working through, then goes back.
 */
static void
test_series_started_first(Fixture *fx, gconstpointer data)
{
	gint64 run;

	episode(fx, "Quiet Meadow", 1, 1, 30);
	episode(fx, "Quiet Meadow", 1, 2, 30);
	episode(fx, "Quiet Meadow", 1, 3, 30);
	episode(fx, "Harbour Lights", 1, 1, 10);
	episode(fx, "Harbour Lights", 1, 2, 10);
	settle(fx);
	identify_series(fx, "Quiet Meadow", "Quiet Meadow", 2015);
	identify_series(fx, "Harbour Lights", "Harbour Lights", 2011);
	run = make_run(fx, AXIS_CONVERSION_RUN_TV, NULL, 0, 0, fx->space_saver);
	start(fx, run, AXIS_CONVERSION_TRIAL);
	step(fx);
	g_assert_cmpstr(asked_names(fx, run), ==, "Quiet Meadow - S01E01.mkv");
	end_asked(fx, run, "done", 0);
	/* As the run left it, having gone on with Harbour Lights. */
	sql(fx, "UPDATE conversion_run SET current_unit = 2 WHERE id = %" G_GINT64_FORMAT, run);
	step(fx);
	g_assert_cmpstr(asked_names(fx, run), ==, "Harbour Lights - S01E01.mkv");
	end_asked(fx, run, "done", 0);
	step(fx);
	g_assert_cmpstr(asked_names(fx, run), ==, "Harbour Lights - S01E02.mkv");
	end_asked(fx, run, "done", 0);
	step(fx);
	g_assert_cmpstr(asked_names(fx, run), ==, "Quiet Meadow - S01E02.mkv");
	g_assert_cmpint(N(fx, "SELECT current_unit FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==, 1);
}

/* ── Pauses and waits ───────────────────────────────────────────── */

/*
 * Spec (conversion-runs): Failures in a row pause the run.  Three files in
 * a row rejected by a check of the converted file (or failed) pause it,
 * saying why; one done between starts the count again; a file not worth
 * it, or changed, is skipped with its reason and does not count; a resume
 * starts the count again.
 */
static void
test_failures_pause(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gint64 run;

	movie(fx, "Lantern Hill (2001)", 12);
	movie(fx, "Copper Road (2002)", 24);
	movie(fx, "Glass Orchard (2003)", 18);
	movie(fx, "Paper Tide (2004)", 9);
	movie(fx, "Amber Coast (2005)", 10);
	movie(fx, "Night Ferry (2006)", 14);
	movie(fx, "Rain Hollow (2007)", 16);
	settle(fx);
	run = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	start(fx, run, AXIS_CONVERSION_TRIAL);

	step(fx);
	end_asked(fx, run, "rejected", 9);	/* not worth it: skipped */
	step(fx);
	end_asked(fx, run, "failed", 0);	/* 1 */
	step(fx);
	end_asked(fx, run, "done", 0);	/* the count starts again */
	step(fx);
	end_asked(fx, run, "rejected", 1);	/* 1 */
	step(fx);
	end_asked(fx, run, "failed", 0);	/* 2 */
	step(fx);
	assert_state(fx, run, "running");
	g_assert_cmpint(N(fx, "SELECT failed_in_row FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==, 2);
	end_asked(fx, run, "failed", 0);	/* 3 */
	step(fx);
	assert_state(fx, run, "paused/failures");
	g_assert_cmpstr(asked_names(fx, run), ==, "");
	g_assert_nonnull(strstr(Q(fx, "SELECT pause_text FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run),
		"3 files in a row failed or were rejected"));
	g_assert_cmpstr(Q(fx, "SELECT state || ' ' || reason_code FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" ORDER BY position LIMIT 1", run), ==, "skipped check_9");

	/* A person resumes: the count starts again, the next file is asked. */
	g_assert_true(axis_conversion_runs_resume(fx->runs, run, "alice", &error));
	g_assert_no_error(error);
	g_assert_cmpint(N(fx, "SELECT failed_in_row FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==, 0);
	g_assert_cmpuint(step(fx).asked, ==, 1);
}

/*
 * Spec (conversion-runs, review of convert-source-already-damaged): files
 * converted with a copied track damaged in the original are done, not
 * failures: three in a row do not pause the run, which goes on by itself;
 * each is listed with the note that says which track, apart from the
 * skips, and counts in neither row.
 */
static void
test_damaged_in_original_goes_on(Fixture *fx, gconstpointer data)
{
	static const gchar *const titles[] = {
		"Lantern Hill (2001)", "Copper Road (2002)", "Glass Orchard (2003)", "Paper Tide (2004)"
	};
	g_autoptr(GPtrArray) skips = NULL;
	g_autoptr(GPtrArray) listed = NULL;
	g_autoptr(GError) error = NULL;
	gboolean more = TRUE;
	gint64 run;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(titles); i++)
		movie(fx, titles[i], 12 + (gint)i);
	settle(fx);
	run = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	start(fx, run, AXIS_CONVERSION_TRIAL);
	for (i = 0; i < 3; i++) {
		gint64 conversion;

		step(fx);
		conversion = N(fx, "SELECT conversion_id FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
			" AND state = 'asked' ORDER BY position LIMIT 1", run);
		g_assert_cmpint(conversion, >, 0);
		end_conversion(fx, conversion, "done", 0, 0.4);
		sql(fx, "UPDATE conversion SET damaged_in_original = 'Sound track 2 (E-AC-3) has the same decode errors in "
			"the original; it was copied unchanged.' WHERE id = %" G_GINT64_FORMAT, conversion);
	}
	step(fx);
	assert_state(fx, run, "running");
	g_assert_cmpint(N(fx, "SELECT failed_in_row FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==, 0);
	g_assert_cmpint(N(fx, "SELECT refused_in_row FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==, 0);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND state = 'done' AND reason_code = 'damaged_in_original' AND reason_text = 'Sound track 2 (E-AC-3) has the "
		"same decode errors in the original; it was copied unchanged.'", run), ==, 3);
	/* The fourth was asked for: the run did not stop. */
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND state = 'asked'", run), ==, 1);

	/* Listed as the skips are, by their own code; and the files. */
	g_assert_true(axis_conversion_runs_skips(fx->runs, run, &skips, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(skips->len, ==, 1);
	g_assert_cmpstr(((AxisConversionRunReason *)g_ptr_array_index(skips, 0))->reason, ==, "damaged_in_original");
	g_assert_cmpint(((AxisConversionRunReason *)g_ptr_array_index(skips, 0))->files, ==, 3);
	g_assert_true(axis_conversion_runs_skipped(fx->runs, run, "damaged_in_original", 0, 10, &listed, &more, NULL,
		&error));
	g_assert_no_error(error);
	g_assert_cmpuint(listed->len, ==, 3);
	g_assert_false(more);
	g_assert_cmpstr(((AxisConversionRunEntry *)g_ptr_array_index(listed, 0))->state, ==, "done");
	{
		g_autofree gchar *label = axis_conversion_run_skip_label("damaged_in_original");
		g_autofree gchar *help = axis_conversion_run_skip_help("damaged_in_original");

		g_assert_cmpstr(label, ==, "Converted with a track already damaged in the original");
		g_assert_true(g_str_has_prefix(help, "Not skipped: converted like any other file."));
	}
}

/*
 * Spec (conversion-runs): An encoder crash pauses the run.  The worker
 * paused itself after its encoder died on the run's file: the run pauses
 * too, naming the worker and the file.
 */
static void
test_crash_pause(Fixture *fx, gconstpointer data)
{
	gint64 conversion;
	gint64 run;

	four_movies(fx);
	run = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	start(fx, run, AXIS_CONVERSION_TRIAL);
	step(fx);
	conversion = asked_conversion(fx, run, "Copper Road (2002).mkv");
	sql(fx, "UPDATE conversion SET state = 'encoding' WHERE id = %" G_GINT64_FORMAT, conversion);
	sql(fx, "UPDATE worker SET paused_at = now(), paused_job = (SELECT job_id FROM conversion WHERE id = %"
		G_GINT64_FORMAT "), paused_reason = 'ffmpeg died of signal 11' WHERE id = %" G_GINT64_FORMAT, conversion,
		fx->worker);
	step(fx);
	assert_state(fx, run, "paused/crash");
	g_assert_nonnull(strstr(Q(fx, "SELECT pause_text FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run),
		"The encoder crashed on worker garage while it converted Copper Road (2002).mkv (ffmpeg died of signal 11)"));
	/* Nothing more is asked for, and the file stays in flight. */
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion WHERE run_id = %" G_GINT64_FORMAT, run), ==, 1);
	g_assert_cmpstr(asked_names(fx, run), ==, "Copper Road (2002).mkv");
}

/*
 * Spec (conversion-runs): No worker, no request.  With no suitable worker
 * connected the run waits and says so, and asks for nothing (this server
 * never converts in a worker's place); it goes on by itself when one is.
 */
static void
test_no_worker_waits(Fixture *fx, gconstpointer data)
{
	gint64 run;

	four_movies(fx);
	set(fx, AXIS_CONVERSION_SETTING_CHECKS_WHERE, "worker_only");
	run = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	start(fx, run, AXIS_CONVERSION_TRIAL);
	sql(fx, "UPDATE worker SET last_seen_at = now() - interval '10 minutes' WHERE id = %" G_GINT64_FORMAT, fx->worker);
	g_assert_cmpuint(step(fx).asked, ==, 0);
	assert_state(fx, run, "running+no_worker");
	g_assert_nonnull(strstr(Q(fx, "SELECT wait_text FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run),
		"this server neither converts nor checks in a worker's place"));
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion WHERE run_id = %" G_GINT64_FORMAT, run), ==, 0);
	/* A paused worker is no help either. */
	sql(fx, "UPDATE worker SET last_seen_at = now(), paused_at = now(), paused_job = 1, paused_reason = 'x' WHERE id = %"
		G_GINT64_FORMAT, fx->worker);
	g_assert_cmpuint(step(fx).asked, ==, 0);
	assert_state(fx, run, "running+no_worker");
	sql(fx, "UPDATE worker SET paused_at = NULL, paused_job = NULL, paused_reason = NULL WHERE id = %" G_GINT64_FORMAT,
		fx->worker);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	assert_state(fx, run, "running");
}

static gchar *
own_worker_off(gpointer data)
{
	return g_strdup("This server's own worker is off: the setting \"Convert on this server\" is off (Settings, "
		"Conversions).");
}

static gchar *
own_worker_runs(gpointer data)
{
	return NULL;
}

/*
 * Spec (conversion-runs): This server's own worker is off; this server's
 * own worker is paused.  Waiting for a worker, the run says why this
 * server's own worker is not one: what the daemon says of it, and its row
 * paused after an encoder crash.
 */
static void
test_no_worker_says_why(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *text = NULL;
	gint64 run;

	four_movies(fx);
	run = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	start(fx, run, AXIS_CONVERSION_TRIAL);
	sql(fx, "UPDATE worker SET last_seen_at = now() - interval '10 minutes' WHERE id = %" G_GINT64_FORMAT, fx->worker);
	axis_conversions_set_this_server(fx->conv, own_worker_off, NULL);
	g_assert_cmpuint(step(fx).asked, ==, 0);
	assert_state(fx, run, "running+no_worker");
	text = QA(fx, "SELECT wait_text FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run);
	g_assert_nonnull(strstr(text, "No conversion worker is connected"));
	g_assert_nonnull(strstr(text, "This server's own worker is off: the setting \"Convert on this server\" is off"));
	g_assert_null(strstr(text, "never converts in a worker's place"));

	/* It runs, but is paused after its encoder crashed. */
	axis_conversions_set_this_server(fx->conv, own_worker_runs, NULL);
	sql(fx, "INSERT INTO worker (name, token_hash, created_by, built_in, registered_at, last_seen_at, max_jobs,"
		" paused_at, paused_job, paused_reason) VALUES ('this-server', repeat('c', 64), 'Axis', true, now(), now(), 1,"
		" now(), 4321, 'killed by signal 11')");
	g_assert_cmpuint(step(fx).asked, ==, 0);
	g_clear_pointer(&text, g_free);
	text = QA(fx, "SELECT wait_text FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run);
	g_assert_nonnull(strstr(text, "This server's own worker is paused: its encoder crashed on job 4321 (killed by "
		"signal 11). It takes no work until it is resumed on the Conversion workers page."));
	axis_conversions_set_this_server(fx->conv, NULL, NULL);
}

/* Spec (conversion-runs): Read-only storage holds the run, by itself. */
static void
test_read_only_waits(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gint64 run;

	four_movies(fx);
	run = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	start(fx, run, AXIS_CONVERSION_TRIAL);
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "true", &error));
	g_assert_cmpuint(step(fx).asked, ==, 0);
	assert_state(fx, run, "running+read_only");
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	g_assert_no_error(error);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	assert_state(fx, run, "running");
}

/*
 * Spec (conversion-runs): An offline volume freezes its files.  The disk
 * goes away: the run asks for nothing on it, marks nothing failed or
 * skipped, and says which volume its files wait for; the disk comes back
 * and the run goes on by itself.  A file in flight stays in flight.
 */
static void
test_offline_volume(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gint64 run;

	four_movies(fx);
	run = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	start(fx, run, AXIS_CONVERSION_TRIAL);
	step(fx);
	end_asked(fx, run, "done", 0);

	axis_test_library_unplug(fx->t, fx->disk, "away");
	g_assert_true(axis_storage_check_volume(fx->t->storage, fx->volume, NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(step(fx).asked, ==, 0);
	assert_state(fx, run, "running+volumes");
	g_assert_cmpstr(Q(fx, "SELECT code FROM conversion_run_wait WHERE run_id = %" G_GINT64_FORMAT " AND volume_id = %"
		G_GINT64_FORMAT, run, fx->volume), ==, "offline");
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND state IN ('skipped', 'failed')", run), ==, 0);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND state = 'waiting'", run), ==, 3);
	/* A list made while it is away still has its files (a trial leaves the
	 * library as it was): they wait for the volume. */
	{
		gint64 later = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);

		g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT, later), ==, 4);
	}

	axis_test_library_plug(fx->t, fx->disk, "away");
	g_assert_true(axis_storage_check_volume(fx->t->storage, fx->volume, NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	assert_state(fx, run, "running");
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_wait WHERE run_id = %" G_GINT64_FORMAT, run), ==, 0);
}

/*
 * Spec (conversion-runs): A volume below its floor freezes its files.  The
 * request is refused by the free-space gate: the file stays in the list,
 * the volume's files wait, and the run says so.
 */
static void
test_full_volume(Fixture *fx, gconstpointer data)
{
	gint64 run;

	four_movies(fx);
	run = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	start(fx, run, AXIS_CONVERSION_TRIAL);
	set(fx, AXIS_CONVERSION_SETTING_MIN_FREE, "1000000TiB");
	g_assert_cmpuint(step(fx).asked, ==, 0);
	assert_state(fx, run, "running+volumes");
	g_assert_cmpstr(Q(fx, "SELECT code FROM conversion_run_wait WHERE run_id = %" G_GINT64_FORMAT, run), ==, "full");
	g_assert_nonnull(strstr(Q(fx, "SELECT text FROM conversion_run_wait WHERE run_id = %" G_GINT64_FORMAT, run),
		"Enough free space stays on the disk"));
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND state = 'waiting'", run), ==, 4);
	set(fx, AXIS_CONVERSION_SETTING_MIN_FREE, "1MiB");
	g_assert_cmpuint(step(fx).asked, ==, 1);
}

/*
 * Spec (conversion-runs): A restart holds the run.  The daemon starts again
 * with a file of the run in flight: while conversion work is held
 * (convert.wait_after_start) the run asks for nothing and says why, the file
 * in flight is still followed and recorded when it ends; after the resume
 * the run goes on by itself.
 */
static void
test_restart(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisConversions) conv = NULL;
	g_autoptr(AxisConversionRuns) runs = NULL;
	AxisConversionRunStepReport report;
	gboolean was_held = FALSE;
	gint64 run;

	four_movies(fx);
	run = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	start(fx, run, AXIS_CONVERSION_TRIAL);
	step(fx);
	g_assert_cmpstr(asked_names(fx, run), ==, "Copper Road (2002).mkv");

	/* The daemon again: new objects on the same database, held. */
	conv = axis_conversions_new(fx->t->pool, fx->settings, fx->t->storage, fx->probe, fx->estimator);
	axis_conversions_set_verdict(conv, verdict_of, fx);
	axis_conversions_hold_after_start(conv);
	runs = axis_conversion_runs_new(conv);
	g_assert_true(axis_conversion_runs_step(runs, &report, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(report.asked, ==, 0);
	assert_state(fx, run, "running+held");
	g_assert_cmpstr(asked_names(fx, run), ==, "Copper Road (2002).mkv");
	/* The file in flight ends while held: it is recorded; nothing new. */
	end_asked(fx, run, "done", 0);
	g_assert_true(axis_conversion_runs_step(runs, &report, &error));
	g_assert_cmpuint(report.settled, ==, 1);
	g_assert_cmpuint(report.asked, ==, 0);
	assert_state(fx, run, "running+held");
	/* A person resumes conversion work: the run goes on. */
	g_assert_true(axis_conversions_resume(conv, "alice", &was_held, &error));
	g_assert_true(was_held);
	g_assert_true(axis_conversion_runs_step(runs, &report, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(report.asked, ==, 1);
	assert_state(fx, run, "running");
}

/*
 * Spec (conversion-runs): The player check stops saying safe.  A run
 * replacing originals asks for replacements while the gate holds; when the
 * verdict for the library is not safe any more, the request is refused by
 * that gate and the run pauses, the file left in the list.
 */
static void
test_verdict_pause(Fixture *fx, gconstpointer data)
{
	gint64 conversion;
	gint64 run;

	four_movies(fx);
	sql(fx, "INSERT INTO conversion_profile_proof (revision_id, method) VALUES (%" G_GINT64_FORMAT ", 'canary')",
		fx->space_saver);
	run = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	start(fx, run, AXIS_CONVERSION_REPLACE);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	conversion = asked_conversion(fx, run, "Copper Road (2002).mkv");
	g_assert_cmpstr(Q(fx, "SELECT outcome || ' ' || verdict || ' ' || requested_by FROM conversion WHERE id = %"
		G_GINT64_FORMAT, conversion), ==, "replace safe alice");
	end_conversion(fx, conversion, "done", 0, 0.4);
	fx->verdict = AXIS_VERDICT_UNKNOWN;
	step(fx);
	assert_state(fx, run, "paused/verdict");
	g_assert_nonnull(strstr(Q(fx, "SELECT pause_text FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run),
		"The verdict is unknown; a replacement needs safe, or the unknown verdict accepted by an administrator on "
		"Player compatibility, Playback verdicts."));
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND state = 'waiting'", run), ==, 3);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion WHERE run_id = %" G_GINT64_FORMAT, run), ==, 1);
}

/*
 * Spec (conversion-runs): The player check stops saying safe, with an
 * acceptance.  A run replacing originals asks for replacements while the
 * verdict is unknown and accepted, each recording who accepted it; when the
 * acceptance is withdrawn, or the verdict turns risky with the acceptance
 * still there, the request is refused by that gate and the run pauses
 * itself, saying where to look.
 */
static void
test_verdict_accepted_then_withdrawn(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gint64 conversion;
	gint64 run;

	four_movies(fx);
	sql(fx, "INSERT INTO conversion_profile_proof (revision_id, method) VALUES (%" G_GINT64_FORMAT ", 'canary')",
		fx->space_saver);
	fx->verdict = AXIS_VERDICT_UNKNOWN;
	fx->accepted = "alice on 2026-11-28";
	run = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	start(fx, run, AXIS_CONVERSION_REPLACE);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	conversion = asked_conversion(fx, run, "Copper Road (2002).mkv");
	g_assert_cmpstr(Q(fx, "SELECT outcome || ' ' || verdict || ' ' || verdict_accepted || ' ' || requested_by"
		" FROM conversion WHERE id = %" G_GINT64_FORMAT, conversion), ==, "replace unknown alice on 2026-11-28 alice");
	end_conversion(fx, conversion, "done", 0, 0.4);

	/* Risky, the acceptance still there: refused, and the run pauses. */
	fx->verdict = AXIS_VERDICT_RISKY;
	step(fx);
	assert_state(fx, run, "paused/verdict");
	g_assert_nonnull(strstr(Q(fx, "SELECT pause_text FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run),
		"The verdict is risky; a replacement needs safe, and risky is never accepted."));
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion WHERE run_id = %" G_GINT64_FORMAT, run), ==, 1);

	/* Unknown and accepted again: resumed, it goes on. */
	fx->verdict = AXIS_VERDICT_UNKNOWN;
	g_assert_true(axis_conversion_runs_resume(fx->runs, run, "root", &error));
	g_assert_no_error(error);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion WHERE run_id = %" G_GINT64_FORMAT
		" AND verdict_accepted = 'alice on 2026-11-28'", run), ==, 2);
	end_conversion(fx, N(fx, "SELECT max(id) FROM conversion WHERE run_id = %" G_GINT64_FORMAT, run), "done", 0, 0.4);

	/* Withdrawn: refused, and the run pauses, the file left waiting. */
	fx->accepted = NULL;
	step(fx);
	assert_state(fx, run, "paused/verdict");
	g_assert_nonnull(strstr(Q(fx, "SELECT pause_text FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run),
		"Player compatibility, Playback verdicts."));
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND state = 'waiting'", run), ==, 2);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion WHERE run_id = %" G_GINT64_FORMAT, run), ==, 2);
}

/*
 * Spec (conversion-runs): Trials, then replacing, with the same list.  A run
 * with a locked revision makes trials only, and pauses once enough have
 * passed to prove the revision; it cannot replace until a person proved it;
 * then it replaces, asking again for the files it converted as trials, and
 * the requests are replacements by the person who confirmed.
 */
static void
test_trials_then_replace(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisConversionProving) proving = NULL;
	g_autoptr(GArray) trials = g_array_new(FALSE, FALSE, sizeof(gint64));
	gint64 run;
	guint i;

	four_movies(fx);
	set(fx, AXIS_CONVERSION_SETTING_PROVE_TRIALS, "2");
	run = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	/* A locked revision cannot start replacing. */
	g_assert_false(axis_conversion_runs_start(fx->runs, run, AXIS_CONVERSION_REPLACE, TRUE, "alice", &error));
	g_assert_error(error, AXIS_CONVERSION_ERROR, AXIS_CONVERSION_ERROR_REFUSED);
	g_clear_error(&error);
	start(fx, run, AXIS_CONVERSION_TRIAL);
	step(fx);
	end_asked(fx, run, "done", 0);
	step(fx);
	end_asked(fx, run, "done", 0);
	step(fx);
	assert_state(fx, run, "paused/prove");
	g_assert_nonnull(strstr(Q(fx, "SELECT pause_text FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run),
		"2 trials of this version passed every check"));
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion WHERE run_id = %" G_GINT64_FORMAT, run), ==, 2);

	/* Not without the revision proven. */
	g_assert_false(axis_conversion_runs_replace(fx->runs, run, TRUE, -1, "carol", &error));
	g_assert_error(error, AXIS_CONVERSION_ERROR, AXIS_CONVERSION_ERROR_REFUSED);
	g_clear_error(&error);
	/* Nor without the box. */
	g_assert_false(axis_conversion_runs_replace(fx->runs, run, TRUE, -1, "carol", &error));
	g_assert_error(error, AXIS_CONVERSION_ERROR, AXIS_CONVERSION_ERROR_REFUSED);
	g_clear_error(&error);

	/* A person proves it by hand from the run's trials. */
	g_assert_true(axis_conversions_proving(fx->conv, fx->space_saver, &proving, &error));
	g_assert_no_error(error);
	g_assert_true(proving->allowed);
	for (i = 0; i < proving->trials->len; i++)
		g_array_append_val(trials, ((AxisConversionRecord *)g_ptr_array_index(proving->trials, i))->id);
	g_assert_true(axis_conversions_prove(fx->conv, fx->space_saver, (const gint64 *)trials->data, trials->len, "carol",
		&error));
	g_assert_no_error(error);

	/* The same run, replacing: the trial files are asked for again. */
	g_assert_true(axis_conversion_runs_replace(fx->runs, run, TRUE, -1, "carol", &error));
	g_assert_no_error(error);
	assert_state(fx, run, "running");
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND state = 'waiting' AND trial_id IS NOT NULL", run), ==, 2);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	g_assert_cmpstr(asked_names(fx, run), ==, "Copper Road (2002).mkv");
	g_assert_cmpstr(Q(fx, "SELECT outcome || ' ' || requested_by FROM conversion WHERE id = %" G_GINT64_FORMAT,
		asked_conversion(fx, run, "Copper Road (2002).mkv")), ==, "replace carol");
	g_assert_cmpstr(Q(fx, "SELECT outcome || ' ' || confirmed_by FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run),
		==, "replace carol");
}

/*
 * Spec (conversion-runs): A trial rejected by a check of the converted file
 * pauses a run of trials: the revision cannot be proven by hand any more.
 */
static void
test_bad_trial(Fixture *fx, gconstpointer data)
{
	gint64 run;

	four_movies(fx);
	run = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	start(fx, run, AXIS_CONVERSION_TRIAL);
	step(fx);
	end_asked(fx, run, "rejected", 4);
	step(fx);
	assert_state(fx, run, "paused/bad_trial");
	g_assert_nonnull(strstr(Q(fx, "SELECT pause_text FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run),
		"was rejected by check 4, \"The converted picture has the planned properties\""));
}

/*
 * Spec (conversion-runs): Caps keep a series whole; a time budget.  A cap of
 * files or of saving ends the list after the unit in which it is reached;
 * the run finishes with what is within it.  Its time budget used up, the
 * run asks for nothing more and finishes when nothing is in flight.
 */
static void
test_caps(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisConversionRunInfo) info = NULL;
	AxisConversionRunLimits limits;
	gint64 run;

	episode(fx, "Quiet Meadow", 1, 1, 30);
	episode(fx, "Quiet Meadow", 1, 2, 30);
	episode(fx, "Quiet Meadow", 1, 3, 30);
	episode(fx, "Harbour Lights", 1, 1, 10);
	put_video(fx, fx->tv, "Pilot.mkv", "h264", 12, FALSE, -1, -1);
	settle(fx);
	identify_series(fx, "Quiet Meadow", "Quiet Meadow", 2015);
	identify_series(fx, "Harbour Lights", "Harbour Lights", 2011);
	run = make_run(fx, AXIS_CONVERSION_RUN_TV, NULL, 0, 0, fx->space_saver);

	/* Two files: the first series is kept whole (three). */
	memset(&limits, 0, sizeof(limits));
	limits.at_once = 1;
	limits.cap_files = 2;
	limits.window_start = limits.window_end = -1;
	g_assert_true(axis_conversion_runs_set_limits(fx->runs, run, &limits, "alice", &error));
	g_assert_no_error(error);
	g_assert_cmpint(N(fx, "SELECT cap_unit FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==, 1);
	if (!axis_conversion_runs_get(fx->runs, run, &info, &error))
		g_error("the run's summary: %s", error->message);
	g_assert_cmpint(info->cap_files_in, ==, 3);
	g_assert_cmpint(info->cap_units_in, ==, 1);
	g_clear_pointer(&info, axis_conversion_run_info_free);
	/* A saving just over the first series': the second is in too. */
	limits.cap_files = 0;
	limits.cap_bytes = N(fx, "SELECT bytes - mid + 1 FROM conversion_run_unit WHERE run_id = %" G_GINT64_FORMAT
		" AND position = 1", run);
	g_assert_true(axis_conversion_runs_set_limits(fx->runs, run, &limits, "alice", &error));
	g_assert_cmpint(N(fx, "SELECT cap_unit FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==, 2);

	start(fx, run, AXIS_CONVERSION_TRIAL);
	while (N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT " AND state = 'waiting'"
	       " AND unit_position <= 2", run) > 0) {
		g_assert_cmpuint(step(fx).asked, ==, 1);
		end_asked(fx, run, "done", 0);
	}
	step(fx);
	assert_state(fx, run, "finished");
	g_assert_cmpstr(Q(fx, "SELECT finish_text FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==,
		"Every file within its caps is done or was skipped.");
	g_assert_cmpstr(Q(fx, "SELECT state FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT " AND unit_position = 3",
		run), ==, "waiting");

	/* A time budget of an hour, an hour and a minute later. */
	run = make_run(fx, AXIS_CONVERSION_RUN_TV, NULL, 0, 0, fx->space_saver);
	memset(&limits, 0, sizeof(limits));
	limits.at_once = 1;
	limits.cap_seconds = 3600;
	limits.window_start = limits.window_end = -1;
	g_assert_true(axis_conversion_runs_set_limits(fx->runs, run, &limits, "alice", &error));
	start(fx, run, AXIS_CONVERSION_TRIAL);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	axis_conversion_runs_set_now(fx->runs, g_get_real_time() + G_GINT64_CONSTANT(3660) * G_USEC_PER_SEC);
	g_assert_cmpuint(step(fx).asked, ==, 0);
	assert_state(fx, run, "running+budget");
	end_asked(fx, run, "done", 0);
	step(fx);
	assert_state(fx, run, "finished");
	g_assert_cmpstr(Q(fx, "SELECT finish_text FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==,
		"Its time budget of 1 hour is used up.");
}

/* Spec (conversion-runs): Hours.  Outside its hours the run waits. */
static void
test_window(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisConversionRunLimits limits;
	gint64 now = g_get_real_time();
	g_autoptr(GDateTime) local = g_date_time_new_from_unix_local(now / G_USEC_PER_SEC);
	gint minute = g_date_time_get_hour(local) * 60 + g_date_time_get_minute(local);
	gint64 run;

	four_movies(fx);
	run = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	axis_conversion_runs_set_now(fx->runs, now);
	memset(&limits, 0, sizeof(limits));
	limits.at_once = 1;
	/* Two hours from now until three hours from now (past midnight as it
	 * may be). */
	limits.window_start = (minute + 120) % 1440;
	limits.window_end = (minute + 180) % 1440;
	g_assert_true(axis_conversion_runs_set_limits(fx->runs, run, &limits, "alice", &error));
	g_assert_no_error(error);
	start(fx, run, AXIS_CONVERSION_TRIAL);
	g_assert_cmpuint(step(fx).asked, ==, 0);
	assert_state(fx, run, "running+window");
	/* From an hour ago until in an hour. */
	limits.window_start = (minute + 1380) % 1440;
	limits.window_end = (minute + 60) % 1440;
	g_assert_true(axis_conversion_runs_set_limits(fx->runs, run, &limits, "alice", &error));
	g_assert_cmpuint(step(fx).asked, ==, 1);
	assert_state(fx, run, "running");
}

typedef struct
{
	AxisConversionRuns *runs;
	gint64              run;
	gboolean            ok;
	gint                done;	/* atomic */
	GError             *error;
} CancelCall;

static gpointer
cancel_thread(gpointer data)
{
	CancelCall *call = data;

	call->ok = axis_conversion_runs_cancel(call->runs, call->run, "alice", &call->error);
	g_atomic_int_set(&call->done, 1);
	return NULL;
}

static gboolean
cancel_done(gpointer data)
{
	return g_atomic_int_get(&((CancelCall *)data)->done) == 1;
}

/*
 * Review of db-resilience-1, finding 2: the list job inserts entries in a
 * transaction that stays open, and each insert holds FOR KEY SHARE on the
 * run's row through its foreign key.  Cancelling the run takes the row FOR NO
 * KEY UPDATE, which does not conflict with it, so the cancel does not wait
 * for the list (it used to fail after its lock timeout).
 */
static void
test_cancel_during_list(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *id = NULL;
	CancelCall call;
	AxisDbConn *holder;
	const gchar *params[1];
	GThread *thread;
	gboolean in_time;
	gint64 run;

	four_movies(fx);
	run = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	id = g_strdup_printf("%" G_GINT64_FORMAT, run);
	params[0] = id;
	holder = axis_db_pool_acquire(fx->t->pool, &error);
	g_assert_no_error(error);
	g_assert_true(axis_db_conn_begin(holder, &error));
	g_assert_true(axis_db_conn_exec(holder, "INSERT INTO conversion_run_reason (run_id, reason, files, bytes)"
		" VALUES ($1::bigint, 'probe', 1, 1)", 1, params, NULL, &error));
	g_assert_no_error(error);

	memset(&call, 0, sizeof(call));
	call.runs = fx->runs;
	call.run = run;
	thread = g_thread_new("cancel", cancel_thread, &call);
	in_time = axis_test_pump_until(cancel_done, &call, 5000);
	/* Let a cancel that waits go, so that the test ends either way. */
	g_assert_true(axis_db_conn_rollback(holder, &error));
	axis_db_pool_release(fx->t->pool, holder);
	g_thread_join(thread);
	g_assert_true(in_time);
	g_assert_no_error(call.error);
	g_assert_true(call.ok);
	assert_state(fx, run, "cancelled");
}

/*
 * Spec (conversion-runs): Stopping is safe.  A person pauses: nothing more
 * is asked for, what is in flight finishes.  Cancelling gives back what
 * waits for a worker (an ordinary cancelled conversion) and leaves what is
 * being checked to finish; nothing is half placed.
 */
static void
test_pause_and_cancel(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisConversionRunLimits limits;
	gint64 first;
	gint64 second;
	gint64 run;

	four_movies(fx);
	sql(fx, "UPDATE worker SET max_jobs = 4 WHERE id = %" G_GINT64_FORMAT, fx->worker);
	run = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	memset(&limits, 0, sizeof(limits));
	limits.at_once = 2;
	limits.window_start = limits.window_end = -1;
	g_assert_true(axis_conversion_runs_set_limits(fx->runs, run, &limits, "alice", &error));
	start(fx, run, AXIS_CONVERSION_TRIAL);
	g_assert_cmpuint(step(fx).asked, ==, 2);

	g_assert_true(axis_conversion_runs_pause(fx->runs, run, "alice", &error));
	g_assert_no_error(error);
	assert_state(fx, run, "paused/person");
	first = asked_conversion(fx, run, "Copper Road (2002).mkv");
	second = asked_conversion(fx, run, "Glass Orchard (2003).mkv");
	end_conversion(fx, first, "done", 0, 0.4);
	g_assert_cmpuint(step(fx).asked, ==, 0);
	g_assert_cmpstr(Q(fx, "SELECT state FROM conversion_run_entry WHERE conversion_id = %" G_GINT64_FORMAT, first), ==,
		"done");
	/* A second pause is not one. */
	g_assert_false(axis_conversion_runs_pause(fx->runs, run, "alice", &error));
	g_assert_error(error, AXIS_CONVERSION_ERROR, AXIS_CONVERSION_ERROR_STATE);
	g_clear_error(&error);
	g_assert_true(axis_conversion_runs_resume(fx->runs, run, "alice", &error));
	g_assert_cmpuint(step(fx).asked, ==, 1);
	first = asked_conversion(fx, run, "Lantern Hill (2001).mkv");

	/* One being checked, one waiting for a worker: cancel. */
	sql(fx, "UPDATE conversion SET state = 'verifying' WHERE id = %" G_GINT64_FORMAT, second);
	g_assert_true(axis_conversion_runs_cancel(fx->runs, run, "alice", &error));
	g_assert_no_error(error);
	assert_state(fx, run, "cancelled");
	g_assert_cmpstr(Q(fx, "SELECT state FROM conversion WHERE id = %" G_GINT64_FORMAT, first), ==, "cancelled");
	g_assert_cmpstr(Q(fx, "SELECT state FROM conversion WHERE id = %" G_GINT64_FORMAT, second), ==, "verifying");
	g_assert_cmpstr(Q(fx, "SELECT j.state::text FROM job j JOIN conversion c ON c.job_id = j.id WHERE c.id = %"
		G_GINT64_FORMAT, first), ==, "cancelled");
	step(fx);
	g_assert_cmpstr(Q(fx, "SELECT state || ': ' || reason_text FROM conversion_run_entry WHERE conversion_id = %"
		G_GINT64_FORMAT, first), ==, "skipped: Cancelled with the run.");
	/* The one being checked finishes, and is recorded. */
	g_assert_cmpstr(Q(fx, "SELECT state FROM conversion_run_entry WHERE conversion_id = %" G_GINT64_FORMAT, second), ==,
		"asked");
	end_conversion(fx, second, "done", 0, 0.4);
	step(fx);
	g_assert_cmpstr(Q(fx, "SELECT state FROM conversion_run_entry WHERE conversion_id = %" G_GINT64_FORMAT, second), ==,
		"done");
	g_assert_false(axis_conversion_runs_resume(fx->runs, run, "alice", &error));
	g_assert_error(error, AXIS_CONVERSION_ERROR, AXIS_CONVERSION_ERROR_STATE);
}

/*
 * Spec (conversion-runs): A file's own matter is skipped.  A file not
 * eligible any more, changed since the list, or gone from the index when
 * the run reaches it is refused by the gates of the request: it is skipped
 * with the gate's words and the run goes on with the next.  Taking files
 * out of the list; one run at a time.
 */
static void
test_skips(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisConversionRunStepReport report;
	gint64 run;
	gint64 other;

	movie(fx, "Lantern Hill (2001)", 14);
	movie(fx, "Copper Road (2002)", 24);
	movie(fx, "Glass Orchard (2003)", 18);
	movie(fx, "Paper Tide (2004)", 9);
	movie(fx, "Amber Coast (2005)", 11);
	settle(fx);
	run = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	/* Not eligible any more (its probe says HDR uncertain), remembered,
	 * gone from the index; and one taken out by a person. */
	sql(fx, "UPDATE media_info SET hdr_uncertain = true WHERE file_id = %" G_GINT64_FORMAT,
		file_of(fx, fx->movies, "Copper Road (2002)/Copper Road (2002).mkv"));
	sql(fx, "INSERT INTO conversion_memory (file_id, revision_id, reason) VALUES (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT
		", 'not_worth_it')", file_of(fx, fx->movies, "Glass Orchard (2003)/Glass Orchard (2003).mkv"), fx->space_saver);
	g_assert_true(axis_conversion_runs_remove_unit(fx->runs, run, 3, "alice", &error));
	g_assert_no_error(error);
	sql(fx, "DELETE FROM library_file WHERE id = %" G_GINT64_FORMAT,
		file_of(fx, fx->movies, "Amber Coast (2005)/Amber Coast (2005).mkv"));
	start(fx, run, AXIS_CONVERSION_TRIAL);
	report = step(fx);
	g_assert_cmpuint(report.skipped, ==, 3);
	g_assert_cmpuint(report.asked, ==, 1);
	g_assert_cmpstr(asked_names(fx, run), ==, "Paper Tide (2004).mkv");
	g_assert_cmpstr(Q(fx, "SELECT string_agg(reason_code, ',' ORDER BY position) FROM conversion_run_entry"
		" WHERE run_id = %" G_GINT64_FORMAT " AND state IN ('skipped', 'removed')", run), ==,
		"gate_eligible,gate_memory,removed,gone");
	g_assert_nonnull(strstr(Q(fx, "SELECT reason_text FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND reason_code = 'gate_eligible'", run), "The file is eligible for the profile now"));
	g_assert_cmpint(N(fx, "SELECT refused_in_row FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==, 0);

	/* Another run cannot start while this one runs. */
	other = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	g_assert_false(axis_conversion_runs_start(fx->runs, other, AXIS_CONVERSION_TRIAL, FALSE, "alice", &error));
	g_assert_error(error, AXIS_CONVERSION_ERROR, AXIS_CONVERSION_ERROR_REFUSED);
	g_clear_error(&error);
	/* A file asked for cannot be taken out. */
	g_assert_false(axis_conversion_runs_remove_entry(fx->runs, run, N(fx, "SELECT id FROM conversion_run_entry WHERE"
		" run_id = %" G_GINT64_FORMAT " AND state = 'asked'", run), "alice", &error));
	g_assert_error(error, AXIS_CONVERSION_ERROR, AXIS_CONVERSION_ERROR_STATE);
}

/*
 * Spec (conversion-runs): Refusals in a row pause the run.  A condition
 * every file shares (here, every file made not eligible) does not mark the
 * whole list skipped: after AXIS_CONVERSION_RUN_REFUSALS refusals in a row
 * the run pauses.
 */
static void
test_refusals_pause(Fixture *fx, gconstpointer data)
{
	gint64 run;
	guint i;

	for (i = 0; i < AXIS_CONVERSION_RUN_REFUSALS + 3; i++) {
		g_autofree gchar *title = g_strdup_printf("Shelf Film %02u (2001)", i);

		movie(fx, title, 10 + i);
	}
	settle(fx);
	run = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	sql(fx, "UPDATE media_info SET hdr_uncertain = true");
	start(fx, run, AXIS_CONVERSION_TRIAL);
	step(fx);
	assert_state(fx, run, "paused/refusals");
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND state = 'skipped'", run), ==, AXIS_CONVERSION_RUN_REFUSALS);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND state = 'waiting'", run), ==, 3);
}

/*
 * Spec (conversion-runs): Real savings beside the estimates.  The files
 * done record what they came to; the run's summary puts it beside the
 * estimate; per revision the ratio is kept (conversion_estimate_seen) and
 * nothing of it is read back into the estimator.
 */
static void
test_estimates_and_reality(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisConversionRunInfo) info = NULL;
	g_autoptr(GPtrArray) recent = NULL;
	gint64 samples;
	gint64 run;

	four_movies(fx);
	run = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	start(fx, run, AXIS_CONVERSION_TRIAL);
	samples = N(fx, "SELECT count(*) FROM estimate_sample");
	step(fx);
	end_asked(fx, run, "done", 0);
	step(fx);
	end_asked(fx, run, "done", 0);
	step(fx);
	if (!axis_conversion_runs_get(fx->runs, run, &info, &error))
		g_error("the run's summary: %s", error->message);
	g_assert_no_error(error);
	g_assert_cmpint(info->done, ==, 2);
	g_assert_cmpint(info->done_after, ==, N(fx, "SELECT sum(output_size) FROM conversion WHERE run_id = %"
		G_GINT64_FORMAT " AND state = 'done'", run));
	g_assert_cmpint(info->done_before, ==, N(fx, "SELECT sum(src_size) FROM conversion WHERE run_id = %"
		G_GINT64_FORMAT " AND state = 'done'", run));
	g_assert_cmpint(info->done_estimate, ==, N(fx, "SELECT sum(mid) FROM conversion_run_entry WHERE run_id = %"
		G_GINT64_FORMAT " AND state = 'done'", run));
	g_assert_cmpint(info->seen_files, ==, 2);
	g_assert_cmpint(info->seen_actual, ==, info->done_after);
	g_assert_cmpint(info->seen_estimated, ==, N(fx, "SELECT sum(estimate_bytes) FROM conversion WHERE run_id = %"
		G_GINT64_FORMAT " AND state = 'done'", run));
	/* Nothing went into the estimator's calibration from the run. */
	g_assert_cmpint(N(fx, "SELECT count(*) FROM estimate_sample"), ==, samples);
	g_assert_true(axis_conversion_runs_recent(fx->runs, run, 10, &recent, &error));
	g_assert_cmpuint(recent->len, ==, 2);
	g_assert_cmpint(((AxisConversionRunEntry *)g_ptr_array_index(recent, 0))->result_size, >, 0);
}

/*
 * A list, once committed, analyses the run's entries and units again, so
 * that what reads the run is planned knowing its rows.  A table that
 * another session holds (here as a VACUUM or another ANALYZE would) is
 * skipped rather than waited for: the list is made as quickly, the other
 * table is analysed, and the skip is logged.
 */
static void
test_list_analysed(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisDbConn *holder;
	gint64 began;
	gint64 first;

	four_movies(fx);
	holder = axis_db_pool_acquire(fx->t->pool, &error);
	g_assert_no_error(error);
	g_assert_true(axis_db_conn_begin(holder, &error));
	g_assert_true(axis_db_conn_exec(holder, "LOCK TABLE conversion_run_entry IN SHARE UPDATE EXCLUSIVE MODE", 0, NULL,
		NULL, &error));
	g_assert_no_error(error);
	began = g_get_monotonic_time();
	first = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	/* Not held up to the lock timeout (15 s). */
	g_assert_cmpint(g_get_monotonic_time() - began, <, 10 * G_USEC_PER_SEC);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE,
		"*skipping analyze of \"conversion_run_entry\"*lock not available*"), ==, 1);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry"), ==, 4);
	g_assert_cmpint(N(fx, "SELECT c.reltuples::bigint FROM pg_class c WHERE c.oid = 'conversion_run_entry'::regclass"), <,
		4);
	g_assert_cmpint(N(fx, "SELECT c.reltuples::bigint FROM pg_class c WHERE c.oid = 'conversion_run_unit'::regclass"), ==,
		4);
	g_assert_true(axis_db_conn_rollback(holder, &error));
	axis_db_pool_release(fx->t->pool, holder);

	/* Unhindered, both: a second run of the same files. */
	g_assert_true(axis_conversion_runs_cancel(fx->runs, first, "alice", &error));
	g_assert_no_error(error);
	make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	g_assert_cmpint(N(fx, "SELECT c.reltuples::bigint FROM pg_class c WHERE c.oid = 'conversion_run_entry'::regclass"), ==,
		8);
	g_assert_cmpint(N(fx, "SELECT c.reltuples::bigint FROM pg_class c WHERE c.oid = 'conversion_run_unit'::regclass"), ==,
		8);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*skipping analyze*"), ==, 1);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*could not be analysed*"), ==, 0);
}

/* A list job that ended without a list leaves no run being listed for ever. */
static void
test_lost_list(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gint64 run = 0;

	g_assert_true(axis_conversion_runs_create(fx->runs, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver, "alice",
		&run, &error));
	sql(fx, "UPDATE job SET state = 'failed', finished_at = now(), last_error = 'stopped in a test' WHERE id ="
		" (SELECT list_job_id FROM conversion_run WHERE id = %" G_GINT64_FORMAT ")", run);
	sql(fx, "UPDATE conversion_run SET created_at = now() - interval '1 minute' WHERE id = %" G_GINT64_FORMAT, run);
	step(fx);
	g_assert_cmpstr(Q(fx, "SELECT state FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==, "failed");
	g_assert_nonnull(strstr(Q(fx, "SELECT list_text FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run),
		"stopped in a test"));
}

/* A movie of @mbits Mbit/s on another disk's movies root (@disk, @root), for
 * settle() to probe once that root was scanned. */
static void
movie_on(
	Fixture     *fx,
	const gchar *disk,
	gint64       root,
	const gchar *title,
	gdouble      mbits
){
	Pending *p = g_new0(Pending, 1);

	p->root = root;
	p->rel = g_strdup_printf("%s/%s.mkv", title, title);
	p->season = -1;
	p->episode = -1;
	p->streams[0].kind = "video";
	p->streams[0].codec = "h264";
	p->streams[0].bitrate = (gint64)(mbits * 1000000);
	p->streams[0].width = 1920;
	p->streams[0].height = 1080;
	p->streams[0].fps = 24.0;
	p->streams[0].hdr = "sdr";
	p->streams[0].field_order = "progressive";
	p->streams[1].kind = "audio";
	p->streams[1].codec = "aac";
	p->streams[1].bitrate = 128000;
	p->streams[1].channels = 2;
	p->streams[1].sample_rate = 48000;
	p->streams[1].lossless = "false";
	p->streams[1].language = "eng";
	axis_test_scenario_put(disk, "Movies", p->rel, axis_test_savings_size(p->streams, 1.0));
	g_ptr_array_add(fx->pending, p);
}

/*
 * Spec (conversion-runs, A file in flight that no worker can take; hunt
 * finding H4): a run with one file at a time asked for a file of disk one;
 * then the only worker stops proving disk one (its mount hung and it
 * registered again without it).  The run gives that conversion back (no
 * worker took it: nothing was made of it), the file waits in the list
 * again, and the run goes on with disk two's file, naming disk one as the
 * volume whose files wait and why; once the worker proves disk one again,
 * the run comes back to it.
 */
static void
test_in_flight_volume_without_worker(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *disk2 = NULL;
	g_autofree gchar *state = NULL;
	gint64 volume2;
	gint64 movies2;
	gint64 copper;
	gint64 run;

	/* Two "disks" are directories of one filesystem, which storage only lets
	 * be two volumes while the first is away. */
	{
		g_autoptr(GError) error = NULL;

		axis_test_library_unplug(fx->t, fx->disk, "away");
		g_assert_true(axis_storage_check_volume(fx->t->storage, fx->volume, NULL, &error));
		disk2 = axis_test_library_disk(fx->t, "disk2");
		volume2 = axis_test_library_add_volume_beside(fx->t, disk2, "Disk two");
		axis_test_library_plug(fx->t, fx->disk, "away");
		g_assert_true(axis_storage_check_volume(fx->t->storage, fx->volume, NULL, &error));
		g_assert_no_error(error);
	}
	movies2 = axis_test_library_add_root(fx->t, volume2, disk2, "Movies", AXIS_MEDIA_MOVIES);
	sql(fx, "INSERT INTO worker_volume (worker_id, volume_id, path) VALUES (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT
		", '/media/disk2')", fx->worker, volume2);
	movie(fx, "Copper Road (2002)", 24);
	movie_on(fx, disk2, movies2, "Glass Orchard (2003)", 18);
	movie_on(fx, disk2, movies2, "Paper Tide (2004)", 9);
	axis_scan_result_free(axis_test_library_scan_expect(fx->t, movies2, AXIS_SCAN_COMPLETE, AXIS_SCAN_REASON_NONE));
	settle(fx);

	run = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	start(fx, run, AXIS_CONVERSION_TRIAL);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	g_assert_cmpstr(asked_names(fx, run), ==, "Copper Road (2002).mkv");

	copper = asked_conversion(fx, run, "Copper Road (2002).mkv");

	/* The worker no longer proves disk one; it is still connected, with disk
	 * two proved. */
	sql(fx, "DELETE FROM worker_volume WHERE worker_id = %" G_GINT64_FORMAT " AND volume_id = %" G_GINT64_FORMAT,
		fx->worker, fx->volume);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	state = run_state(fx, run);
	g_assert_cmpstr(state, ==, "running");
	g_assert_cmpstr(asked_names(fx, run), ==, "Glass Orchard (2003).mkv");
	/* Given back, not skipped: it waits in the list. */
	g_assert_cmpstr(Q(fx, "SELECT state FROM conversion WHERE id = %" G_GINT64_FORMAT, copper), ==, "cancelled");
	g_assert_nonnull(strstr(Q(fx, "SELECT result_text FROM conversion WHERE id = %" G_GINT64_FORMAT, copper),
		"No connected worker can reach Disk one"));
	g_assert_cmpstr(Q(fx, "SELECT state FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND rel_path LIKE '%%Copper Road (2002).mkv'", run), ==, "waiting");
	g_assert_cmpstr(Q(fx, "SELECT code FROM conversion_run_wait WHERE run_id = %" G_GINT64_FORMAT " AND volume_id = %"
		G_GINT64_FORMAT, run, fx->volume), ==, "no_worker");
	g_assert_nonnull(strstr(Q(fx, "SELECT text FROM conversion_run_wait WHERE run_id = %" G_GINT64_FORMAT, run),
		"Disk one"));
	/* The cancelled conversion is never taken for the entry's again. */
	step(fx);
	g_assert_cmpstr(Q(fx, "SELECT state FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND rel_path LIKE '%%Copper Road (2002).mkv'", run), ==, "waiting");

	/* Disk two's file done, and disk one proved again: back to it. */
	end_asked(fx, run, "done", 0);
	sql(fx, "INSERT INTO worker_volume (worker_id, volume_id, path) VALUES (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT
		", '/media/disk1')", fx->worker, fx->volume);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	g_assert_cmpstr(asked_names(fx, run), ==, "Copper Road (2002).mkv");
	g_assert_cmpint(asked_conversion(fx, run, "Copper Road (2002).mkv"), >, copper);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_wait WHERE run_id = %" G_GINT64_FORMAT, run), ==, 0);
}

/*
 * Spec (conversion-runs, A file not judged is asked for again; hunt finding
 * H5): a conversion of a run that ended not judged (the plan could not be
 * made again as the worker was given it) is not a failure in a row: the file
 * waits in the list and is asked for again.
 */
static void
test_not_judged_asked_again(Fixture *fx, gconstpointer data)
{
	gint64 first;
	gint64 run;

	four_movies(fx);
	run = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	start(fx, run, AXIS_CONVERSION_TRIAL);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	first = asked_conversion(fx, run, "Copper Road (2002).mkv");
	sql(fx, "UPDATE conversion SET state = 'failed', retryable = true, finished_at = now(), result_text = 'Not judged:"
		" in this test.' WHERE id = %" G_GINT64_FORMAT, first);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	g_assert_cmpstr(asked_names(fx, run), ==, "Copper Road (2002).mkv");
	g_assert_cmpint(asked_conversion(fx, run, "Copper Road (2002).mkv"), >, first);
	g_assert_cmpint(N(fx, "SELECT failed_in_row FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==, 0);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND state = 'failed'", run), ==, 0);
}

/*
 * Spec (conversion-runs, One file at a time, through the single request): a
 * request whose conversion committed but whose entry was not linked yet (the
 * step stopped in between) is linked to that conversion at the next step.
 * After a run moved from trials to replacing, the entry has two conversions
 * (its trial, done, and the replacement asked for now): the link is the
 * replacement's, the one asked for since the entry was marked.
 */
static void
test_link_after_stop(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *gate = NULL;
	gint64 file;
	gint64 entry;
	gint64 trial;
	gint64 replacement = 0;
	gint64 run;

	four_movies(fx);
	run = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	start(fx, run, AXIS_CONVERSION_TRIAL);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	entry = N(fx, "SELECT id FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT " AND state = 'asked'", run);
	trial = N(fx, "SELECT conversion_id FROM conversion_run_entry WHERE id = %" G_GINT64_FORMAT, entry);
	file = N(fx, "SELECT file_id FROM conversion_run_entry WHERE id = %" G_GINT64_FORMAT, entry);
	end_conversion(fx, trial, "done", 0, 0.4);
	step(fx);
	g_assert_cmpstr(Q(fx, "SELECT state FROM conversion_run_entry WHERE id = %" G_GINT64_FORMAT, entry), ==, "done");

	/* Proven; the run replaces from now on, with the same list. */
	sql(fx, "INSERT INTO conversion_profile_proof (revision_id, method) VALUES (%" G_GINT64_FORMAT ", 'canary')",
		fx->space_saver);
	g_assert_true(axis_conversion_runs_replace(fx->runs, run, TRUE, -1, "alice", &error));
	g_assert_no_error(error);
	g_assert_cmpstr(Q(fx, "SELECT state FROM conversion_run_entry WHERE id = %" G_GINT64_FORMAT, entry), ==, "waiting");

	/* The step marks the entry asked and its request commits; the step stops
	 * before it links the entry. */
	sql(fx, "UPDATE conversion_run_entry SET state = 'asked', outcome = 'replace', asked_at = now() WHERE id = %"
		G_GINT64_FORMAT, entry);
	g_assert_true(axis_conversions_request_for_run(fx->conv, file, fx->space_saver, AXIS_CONVERSION_REPLACE, TRUE,
		NULL, "alice", run, entry, &replacement, &gate, &error));
	g_assert_no_error(error);
	g_assert_cmpint(replacement, >, trial);

	/* The next step links the entry to the replacement, which is in flight. */
	step(fx);
	g_assert_cmpint(N(fx, "SELECT coalesce(conversion_id, 0) FROM conversion_run_entry WHERE id = %" G_GINT64_FORMAT,
		entry), ==, replacement);
	g_assert_cmpstr(Q(fx, "SELECT state FROM conversion_run_entry WHERE id = %" G_GINT64_FORMAT, entry), ==, "asked");
}

/*
 * Spec (conversion-execution, A rejected trial set aside; conversion-runs, A
 * run paused for a bad trial goes on once nothing counts; hunt finding H6): a
 * run of trials paused because a trial was rejected by a check of the
 * converted file cannot be resumed while that trial counts against its
 * revision; an administrator sets it aside, saying why (audited), and the run
 * resumes and asks for its next file.  (Rejections cleared by a mark:
 * /conversion-runs/pause/marks.)
 */
static void
test_bad_trial_set_aside(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisConversionProving) proving = NULL;
	gint64 copper;
	gint64 glass;
	gint64 run;

	four_movies(fx);
	run = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	start(fx, run, AXIS_CONVERSION_TRIAL);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	copper = asked_conversion(fx, run, "Copper Road (2002).mkv");
	/* Rejected by check 4, as a build that judged before versions were
	 * recorded did. */
	end_conversion(fx, copper, "rejected", 4, 0.4);
	step(fx);
	assert_state(fx, run, "paused/bad_trial");
	g_assert_nonnull(strstr(Q(fx, "SELECT pause_text FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run),
		"set the trial aside on its page, then resume this run"));

	/* It still counts: resuming is refused, saying why. */
	g_assert_false(axis_conversion_runs_resume(fx->runs, run, "alice", &error));
	g_assert_error(error, AXIS_CONVERSION_ERROR, AXIS_CONVERSION_ERROR_REFUSED);
	g_assert_nonnull(strstr(error->message, "1 trial of this version still counts against proving it"));
	g_clear_error(&error);
	assert_state(fx, run, "paused/bad_trial");

	/* What cannot be set aside. */
	g_assert_false(axis_conversions_set_aside(fx->conv, copper, "alice", "  ", &error));
	g_assert_error(error, AXIS_CONVERSION_ERROR, AXIS_CONVERSION_ERROR_REFUSED);
	g_clear_error(&error);
	g_assert_false(axis_conversions_set_aside(fx->conv, copper, NULL, "check 4 was wrong", &error));
	g_assert_error(error, AXIS_CONVERSION_ERROR, AXIS_CONVERSION_ERROR_REFUSED);
	g_clear_error(&error);

	/* Set aside by a person, with the reason: counted neither way. */
	g_assert_true(axis_conversions_set_aside(fx->conv, copper, "alice", "check 4 was wrong for untagged sources; fixed",
		&error));
	g_assert_no_error(error);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*audit: alice set trial*aside*check 4 was wrong for "
		"untagged sources; fixed*"), ==, 1);
	g_assert_false(axis_conversions_set_aside(fx->conv, copper, "alice", "again", &error));
	g_assert_error(error, AXIS_CONVERSION_ERROR, AXIS_CONVERSION_ERROR_REFUSED);
	g_clear_error(&error);
	g_assert_true(axis_conversions_proving(fx->conv, fx->space_saver, &proving, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(proving->bad_trials, ==, 0);
	g_assert_cmpuint(proving->set_aside, ==, 1);
	g_clear_pointer(&proving, axis_conversion_proving_free);

	/* The run goes on with its next file. */
	g_assert_true(axis_conversion_runs_resume(fx->runs, run, "alice", &error));
	g_assert_no_error(error);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	assert_state(fx, run, "running");
	g_assert_cmpstr(asked_names(fx, run), ==, "Glass Orchard (2003).mkv");

	/* Rejected by check 5 by this build's rules: it counts, and the run
	 * pauses. */
	glass = asked_conversion(fx, run, "Glass Orchard (2003).mkv");
	end_conversion(fx, glass, "rejected", 5, 0.4);
	sql(fx, "UPDATE conversion SET checks_version = %d WHERE id = %" G_GINT64_FORMAT, AXIS_CONVERSION_CHECKS_VERSION,
		glass);
	step(fx);
	assert_state(fx, run, "paused/bad_trial");
}

/*
 * Spec (conversion-execution, Rejections and passes by a rule found wrong
 * since; review of fix-conversion-hunt-findings, item 3): the marks.  A
 * version recorded later than the rules of now changes nothing by itself.  A
 * mark that check 5 was wrongly strict before version 2 clears the
 * rejections by check 5 judged before it (one recorded before versions were
 * counts as earlier than any), and only those: one judged by version 2, or by
 * another check, still counts.  A mark that a check was too lenient before
 * version 2 takes the passes judged before it out of proving; a pass judged
 * by version 2 still counts.
 */
static void
test_marks(Fixture *fx, gconstpointer data)
{
	static const AxisConversionMark strict[] = {
		{ 5, AXIS_CONVERSION_MARK_STRICT, 2, "it refused files whose last frame was short" }
	};
	static const AxisConversionMark lenient[] = {
		{ 6, AXIS_CONVERSION_MARK_LENIENT, 2, "it did not compare the last sound track" }
	};
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisConversionProving) proving = NULL;
	gint64 copper;
	gint64 glass;
	gint64 run;

	four_movies(fx);
	run = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	start(fx, run, AXIS_CONVERSION_TRIAL);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	copper = asked_conversion(fx, run, "Copper Road (2002).mkv");
	end_conversion(fx, copper, "rejected", 5, 0.4);
	sql(fx, "UPDATE conversion SET checks_version = 2 WHERE id = %" G_GINT64_FORMAT, copper);
	step(fx);
	assert_state(fx, run, "paused/bad_trial");

	/* Wrongly strict before version 2: judged by version 2, it counts. */
	axis_conversion_marks_set_for_test(strict, G_N_ELEMENTS(strict));
	g_assert_true(axis_conversions_proving(fx->conv, fx->space_saver, &proving, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(proving->bad_trials, ==, 1);
	g_clear_pointer(&proving, axis_conversion_proving_free);
	g_assert_false(axis_conversion_runs_resume(fx->runs, run, "alice", &error));
	g_clear_error(&error);
	/* Judged by version 1, before the mark: it counts no more, and the run
	 * goes on. */
	sql(fx, "UPDATE conversion SET checks_version = 1 WHERE id = %" G_GINT64_FORMAT, copper);
	g_assert_true(axis_conversions_proving(fx->conv, fx->space_saver, &proving, &error));
	g_assert_cmpuint(proving->bad_trials, ==, 0);
	g_assert_cmpuint(proving->set_aside, ==, 0);
	g_clear_pointer(&proving, axis_conversion_proving_free);
	g_assert_true(axis_conversion_runs_resume(fx->runs, run, "alice", &error));
	g_assert_no_error(error);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	assert_state(fx, run, "running");
	/* Recorded before versions: earlier than any, cleared too. */
	sql(fx, "UPDATE conversion SET checks_version = NULL WHERE id = %" G_GINT64_FORMAT, copper);
	g_assert_true(axis_conversions_proving(fx->conv, fx->space_saver, &proving, &error));
	g_assert_cmpuint(proving->bad_trials, ==, 0);
	g_clear_pointer(&proving, axis_conversion_proving_free);
	/* A rejection by another check is not cleared by check 5's mark. */
	sql(fx, "UPDATE conversion SET failed_check = 4 WHERE id = %" G_GINT64_FORMAT, copper);
	g_assert_true(axis_conversions_proving(fx->conv, fx->space_saver, &proving, &error));
	g_assert_cmpuint(proving->bad_trials, ==, 1);
	g_clear_pointer(&proving, axis_conversion_proving_free);
	/* Without the mark, the build's rules: it counts. */
	axis_conversion_marks_set_for_test(NULL, 0);
	sql(fx, "UPDATE conversion SET failed_check = 5 WHERE id = %" G_GINT64_FORMAT, copper);
	g_assert_true(axis_conversions_proving(fx->conv, fx->space_saver, &proving, &error));
	g_assert_cmpuint(proving->bad_trials, ==, 1);
	g_clear_pointer(&proving, axis_conversion_proving_free);
	sql(fx, "UPDATE conversion SET state = 'failed', failed_check = NULL WHERE id = %" G_GINT64_FORMAT, copper);

	/* Passes: too lenient before version 2.  One judged before (here
	 * recorded before versions) is no trial towards proving; one judged by
	 * version 2 is.  Judged by this build's rules, it is one. */
	glass = asked_conversion(fx, run, "Glass Orchard (2003).mkv");
	end_conversion(fx, glass, "done", 0, 0.4);
	g_assert_true(axis_conversions_proving(fx->conv, fx->space_saver, &proving, &error));
	g_assert_cmpuint(proving->trials->len, ==, 1);
	g_clear_pointer(&proving, axis_conversion_proving_free);
	/* Recorded before versions, the build's own mark (check 6 too lenient
	 * before version 3, convert-track-start) takes it out. */
	sql(fx, "UPDATE conversion SET checks_version = NULL WHERE id = %" G_GINT64_FORMAT, glass);
	g_assert_true(axis_conversions_proving(fx->conv, fx->space_saver, &proving, &error));
	g_assert_cmpuint(proving->trials->len, ==, 0);
	g_clear_pointer(&proving, axis_conversion_proving_free);
	axis_conversion_marks_set_for_test(lenient, G_N_ELEMENTS(lenient));
	g_assert_true(axis_conversions_proving(fx->conv, fx->space_saver, &proving, &error));
	g_assert_cmpuint(proving->trials->len, ==, 0);
	g_clear_pointer(&proving, axis_conversion_proving_free);
	sql(fx, "UPDATE conversion SET checks_version = 2 WHERE id = %" G_GINT64_FORMAT, glass);
	g_assert_true(axis_conversions_proving(fx->conv, fx->space_saver, &proving, &error));
	g_assert_cmpuint(proving->trials->len, ==, 1);
	g_clear_pointer(&proving, axis_conversion_proving_free);
	axis_conversion_marks_set_for_test(NULL, 0);
}

/* ── Kept files, by choice (convert-kept-files) ─────────────────── */

/* Marks @file kept by hand: as a movie's file, or as an episode's that a person
 * kept after it was brought over (hand_how 'brought' stayed, kept_how went:
 * brought-over-not-kept), each of a made-up movie or series of its own. */
static void
keep_file(
	Fixture  *fx,
	gint64    file,
	gboolean  brought
){
	sql(fx, "INSERT INTO meta_title (kind, title, year, provider, provider_id) VALUES ('%s', 'Kept %" G_GINT64_FORMAT
		"', 2001, 'fixture', 'kept-%" G_GINT64_FORMAT "')", brought ? "series" : "film", file, file);
	if (brought) {
		sql(fx, "INSERT INTO series (title_id, quality_profile_id) SELECT t.id, (SELECT min(id) FROM quality_profile)"
			" FROM meta_title t WHERE t.provider_id = 'kept-%" G_GINT64_FORMAT "'", file);
		sql(fx, "INSERT INTO series_file (file_id, series_id, quality, kept, hand_how, hand_at) SELECT %"
			G_GINT64_FORMAT
			", s.id, 'webdl_1080p', true, 'brought', now() FROM series s JOIN meta_title t ON t.id = s.title_id"
			" WHERE t.provider_id = 'kept-%" G_GINT64_FORMAT "'", file, file);
	} else {
		sql(fx, "INSERT INTO movie (title_id, quality_profile_id) SELECT t.id, (SELECT min(id) FROM quality_profile)"
			" FROM meta_title t WHERE t.provider_id = 'kept-%" G_GINT64_FORMAT "'", file);
		sql(fx, "INSERT INTO movie_file (file_id, movie_id, quality, kept) SELECT %" G_GINT64_FORMAT
			", m.id, 'webdl_1080p', true FROM movie m JOIN meta_title t ON t.id = m.title_id"
			" WHERE t.provider_id = 'kept-%" G_GINT64_FORMAT "'", file, file);
	}
}

/* How many links of files are kept: the mark, as everything else reads it. */
static gint64
kept_marks(Fixture *fx)
{
	return N(fx, "SELECT (SELECT count(*) FROM movie_file WHERE kept) + (SELECT count(*) FROM series_file WHERE kept)");
}

/* The words every reason with files of @run, "reason:files", by reason. */
static const gchar *
reasons_of(
	Fixture *fx,
	gint64   run
){
	return Q(fx, "SELECT coalesce(string_agg(reason || ':' || files, ',' ORDER BY reason), '') FROM conversion_run_reason"
		" WHERE run_id = %" G_GINT64_FORMAT, run);
}

/* A run made with the choice to convert kept files (by "alice"), listed. */
static gint64
make_run_kept(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	gint64 id = 0;

	g_assert_true(axis_conversion_runs_create_full(fx->runs, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver,
		TRUE, AXIS_CONVERSION_RUN_BY_SAVING, "alice", &id, NULL, &error));
	g_assert_no_error(error);
	g_assert_true(axis_conversion_runs_build_list(fx->runs, id, NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(Q(fx, "SELECT state FROM conversion_run WHERE id = %" G_GINT64_FORMAT, id), ==, "ready");
	return id;
}

/* Lantern Hill kept by hand, Copper Road brought over, Glass Orchard not
 * kept; and two kept files that have another reason of their own to be left
 * out: Quiet Field (efficient already) and Faint Signal (HDR uncertain). */
static void
kept_library(Fixture *fx)
{
	movie(fx, "Lantern Hill (2001)", 12);
	movie(fx, "Copper Road (2002)", 24);
	movie(fx, "Glass Orchard (2003)", 18);
	put_video(fx, fx->movies, "Quiet Field (2005)/Quiet Field (2005).mkv", "hevc", 1.5, FALSE, -1, -1);
	put_video(fx, fx->movies, "Faint Signal (2006)/Faint Signal (2006).mkv", "h264", 12, TRUE, -1, -1);
	settle(fx);
	keep_file(fx, file_of(fx, fx->movies, "Lantern Hill (2001)/Lantern Hill (2001).mkv"), FALSE);
	keep_file(fx, file_of(fx, fx->movies, "Copper Road (2002)/Copper Road (2002).mkv"), TRUE);
	keep_file(fx, file_of(fx, fx->movies, "Quiet Field (2005)/Quiet Field (2005).mkv"), FALSE);
	keep_file(fx, file_of(fx, fx->movies, "Faint Signal (2006)/Faint Signal (2006).mkv"), TRUE);
	g_assert_cmpint(kept_marks(fx), ==, 4);
}

/* "dora" adds the kept files to @run (@confirmed: she ticked that their
 * originals are replaced), and the list job does its work, as the job
 * would; the run is then @expected_state. */
static void
add_kept_confirmed(
	Fixture     *fx,
	gint64       run,
	gboolean     confirmed,
	const gchar *expected_state
){
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_conversion_runs_include_kept(fx->runs, run, confirmed, "dora", &error));
	g_assert_no_error(error);
	g_assert_cmpstr(Q(fx, "SELECT state || ' ' || convert_kept::text || ' ' || convert_kept_by FROM conversion_run"
		" WHERE id = %" G_GINT64_FORMAT, run), ==, "listing true dora");
	g_assert_cmpint(N(fx, "SELECT count(*) FROM job j JOIN conversion_run r ON r.list_job_id = j.id WHERE r.id = %"
		G_GINT64_FORMAT " AND j.kind = 'convert.run.list' AND j.state = 'queued'", run), ==, 1);
	g_assert_true(axis_conversion_runs_build_list(fx->runs, run, NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(Q(fx, "SELECT state || coalesce(' ' || relist_state, '') FROM conversion_run WHERE id = %"
		G_GINT64_FORMAT, run), ==, expected_state);
}

/* The same for a run of trials, or one not started: no tick. */
static void
add_kept(
	Fixture     *fx,
	gint64       run,
	const gchar *expected_state
){
	add_kept_confirmed(fx, run, FALSE, expected_state);
}

/*
 * Spec (conversion-runs, Kept files are converted only by choice): off by
 * default, a run leaves every kept file out as today.  With the choice the
 * kept files are listed like any other; a kept file that has another reason
 * of its own stays out, under that reason; the request of every file the
 * choice covers (kept when listed) carries it, so the gate "kept" holds for
 * it, and a file that is not kept is asked for without it; and the mark
 * itself is not changed by listing or asking.  (The claim, check 10 and the
 * placement with the choice: /conversion-runs/kept/claim-check-place.)
 */
static void
test_kept_by_choice(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisConversionRunInfo) info = NULL;
	g_autofree gchar *order = NULL;
	g_autofree gchar *gate = NULL;
	gint64 plain;
	gint64 chosen;
	gint64 copper;
	gint64 conversion;
	gint64 refused = 0;

	kept_library(fx);
	sql(fx, "INSERT INTO conversion_profile_proof (revision_id, method) VALUES (%" G_GINT64_FORMAT ", 'canary')",
		fx->space_saver);
	copper = file_of(fx, fx->movies, "Copper Road (2002)/Copper Road (2002).mkv");

	/* Off by default: exactly as before. */
	plain = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	order = entry_order(fx, plain);
	g_assert_cmpstr(order, ==, "Glass Orchard (2003).mkv");
	g_assert_cmpstr(reasons_of(fx, plain), ==, "kept:4");
	g_clear_pointer(&order, g_free);

	/* Chosen: the kept files that would be converted are listed, by saving;
	 * the two with a reason of their own stay out, under it. */
	chosen = make_run_kept(fx);
	order = entry_order(fx, chosen);
	g_assert_cmpstr(order, ==, "Copper Road (2002).mkv,Glass Orchard (2003).mkv,Lantern Hill (2001).mkv");
	g_assert_cmpint(reason_count(fx, chosen, "kept"), ==, 0);
	g_assert_cmpint(reason_count(fx, chosen, "hdr_uncertain"), ==, 1);
	g_assert_cmpint(reason_count(fx, chosen, "already_efficient") + reason_count(fx, chosen, "better_codec"), ==, 1);
	g_assert_cmpint(N(fx, "SELECT scope_files FROM conversion_run WHERE id = %" G_GINT64_FORMAT, chosen), ==, 5);
	g_assert_true(axis_conversion_runs_get(fx->runs, chosen, &info, &error));
	g_assert_no_error(error);
	g_assert_true(info->convert_kept);
	g_assert_cmpstr(info->convert_kept_by, ==, "alice");
	g_assert_cmpint(info->convert_kept_us, >, 0);
	g_assert_cmpint(kept_marks(fx), ==, 4);
	/* The entries the choice covers: the two kept files, not Glass Orchard. */
	g_assert_cmpstr(Q(fx, "SELECT string_agg(regexp_replace(rel_path, '^.*/', '') || '=' || convert_kept::text, ','"
		" ORDER BY position) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT, chosen), ==,
		"Copper Road (2002).mkv=true,Glass Orchard (2003).mkv=false,Lantern Hill (2001).mkv=true");

	/* Without the choice the request of a kept file is refused by its gate,
	 * for a run as for a person. */
	g_assert_false(axis_conversions_request_for_run(fx->conv, copper, fx->space_saver, AXIS_CONVERSION_REPLACE, TRUE,
		NULL, "alice", chosen, N(fx, "SELECT id FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND file_id = %" G_GINT64_FORMAT, chosen, copper), &refused, &gate, &error));
	g_assert_error(error, AXIS_CONVERSION_ERROR, AXIS_CONVERSION_ERROR_REFUSED);
	g_assert_cmpstr(gate, ==, "kept");
	g_assert_nonnull(strstr(error->message, "Kept by hand: Axis does not replace this file."));
	g_clear_error(&error);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion"), ==, 0);

	/* The run asks, replacing: its requests carry the choice. */
	start(fx, chosen, AXIS_CONVERSION_REPLACE);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	g_assert_cmpstr(asked_names(fx, chosen), ==, "Copper Road (2002).mkv");
	conversion = asked_conversion(fx, chosen, "Copper Road (2002).mkv");
	g_assert_cmpstr(Q(fx, "SELECT outcome || ' ' || state || ' ' || convert_kept::text || ' ' || requested_by"
		" FROM conversion WHERE id = %" G_GINT64_FORMAT, conversion), ==, "replace queued true alice");
	end_conversion(fx, conversion, "done", 0, 0.4);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	g_assert_cmpstr(Q(fx, "SELECT state FROM conversion_run_entry WHERE conversion_id = %" G_GINT64_FORMAT, conversion),
		==, "done");
	/* A file that is not kept is asked for without the choice: it does not
	 * cover it, so a mark set on it later refuses it as without the choice. */
	g_assert_cmpstr(asked_names(fx, chosen), ==, "Glass Orchard (2003).mkv");
	g_assert_cmpstr(Q(fx, "SELECT outcome || ' ' || convert_kept::text || ' ' || requested_by FROM conversion"
		" WHERE id = %" G_GINT64_FORMAT, asked_conversion(fx, chosen, "Glass Orchard (2003).mkv")), ==,
		"replace false alice");
	/* Nothing of it changed a mark. */
	g_assert_cmpint(kept_marks(fx), ==, 4);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM series_file WHERE file_id = %" G_GINT64_FORMAT " AND kept"
		" AND kept_how IS NULL AND hand_how = 'brought'", copper), ==, 1);
}

/*
 * Spec (conversion-runs, The choice stays with the run): a run of trials made
 * with the choice keeps it when it is switched to replacing originals: the
 * kept file it tried is asked for again as a replacement, with the choice.
 */
static void
test_kept_trials_then_replace(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gint64 run;
	gint64 trial;
	gint64 replacement;

	kept_library(fx);
	run = make_run_kept(fx);
	start(fx, run, AXIS_CONVERSION_TRIAL);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	trial = asked_conversion(fx, run, "Copper Road (2002).mkv");
	g_assert_cmpstr(Q(fx, "SELECT outcome || ' ' || convert_kept::text FROM conversion WHERE id = %" G_GINT64_FORMAT,
		trial), ==, "trial true");
	end_conversion(fx, trial, "done", 0, 0.4);
	step(fx);
	g_assert_true(axis_conversion_runs_pause(fx->runs, run, "alice", &error));
	g_assert_no_error(error);
	/* What is in flight finishes before the switch. */
	end_asked(fx, run, "done", 0);
	step(fx);

	sql(fx, "INSERT INTO conversion_profile_proof (revision_id, method) VALUES (%" G_GINT64_FORMAT ", 'canary')",
		fx->space_saver);
	g_assert_true(axis_conversion_runs_replace(fx->runs, run, TRUE, -1, "carol", &error));
	g_assert_no_error(error);
	/* The choice, and who made it, are as they were: not the switch's. */
	g_assert_cmpstr(Q(fx, "SELECT outcome || ' ' || convert_kept::text || ' ' || convert_kept_by || ' ' || confirmed_by"
		" FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==, "replace true alice carol");
	g_assert_true(axis_conversion_runs_resume(fx->runs, run, "carol", &error));
	g_assert_no_error(error);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	g_assert_cmpstr(asked_names(fx, run), ==, "Copper Road (2002).mkv");
	replacement = asked_conversion(fx, run, "Copper Road (2002).mkv");
	g_assert_cmpint(replacement, >, trial);
	g_assert_cmpstr(Q(fx, "SELECT outcome || ' ' || convert_kept::text || ' ' || requested_by FROM conversion WHERE id = %"
		G_GINT64_FORMAT, replacement), ==, "replace true carol");
	g_assert_cmpint(kept_marks(fx), ==, 4);
}

/*
 * Spec (conversion-runs, Kept files added to a run): "Add these N files to
 * the run" turns the choice on for a run that is ready and adds the files it
 * left out as kept to its list: each is listed after what was there (ranked
 * among themselves), or left out for its other reason; none stays left out as
 * kept, and what was listed is untouched.  It is refused for a run that has
 * the choice, that is running, cancelled, being listed, or has a file in
 * flight; and a job that ends without adding them leaves the run as it was.
 */
static void
test_kept_added_to_ready(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *order = NULL;
	gint64 run;
	gint64 glass_entry;
	gint64 other;

	kept_library(fx);
	run = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	glass_entry = N(fx, "SELECT id FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT, run);
	g_assert_cmpstr(reasons_of(fx, run), ==, "kept:4");

	/* A job that ended without adding them: the run is ready as it was, the
	 * choice off, and it says so. */
	g_assert_true(axis_conversion_runs_include_kept(fx->runs, run, FALSE, "dora", &error));
	g_assert_no_error(error);
	g_assert_cmpstr(Q(fx, "SELECT state || ' ' || relist_state || ' ' || convert_kept::text || ' ' || convert_kept_by"
		" FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==, "listing ready true dora");
	/* Being listed: not again, and nothing else of it. */
	g_assert_false(axis_conversion_runs_include_kept(fx->runs, run, FALSE, "dora", &error));
	g_assert_error(error, AXIS_CONVERSION_ERROR, AXIS_CONVERSION_ERROR_STATE);
	g_clear_error(&error);
	sql(fx, "UPDATE job SET state = 'failed', finished_at = now(), last_error = 'stopped in a test' WHERE id ="
		" (SELECT list_job_id FROM conversion_run WHERE id = %" G_GINT64_FORMAT ")", run);
	sql(fx, "UPDATE conversion_run SET updated_at = now() - interval '1 minute' WHERE id = %" G_GINT64_FORMAT, run);
	step(fx);
	g_assert_cmpstr(Q(fx, "SELECT state || ' ' || coalesce(relist_state, '-') || ' ' || convert_kept::text || ' ' ||"
		" coalesce(convert_kept_by, '-') FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==,
		"ready - false -");
	g_assert_nonnull(strstr(Q(fx, "SELECT list_text FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run),
		"The files Axis keeps were not added, and the run is as it was"));
	g_assert_cmpstr(reasons_of(fx, run), ==, "kept:4");
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT, run), ==, 1);

	/* Added. */
	add_kept(fx, run, "ready");
	order = entry_order(fx, run);
	g_assert_cmpstr(order, ==, "Glass Orchard (2003).mkv,Copper Road (2002).mkv,Lantern Hill (2001).mkv");
	g_assert_cmpint(N(fx, "SELECT id FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT " AND position = 1", run),
		==, glass_entry);
	g_assert_cmpstr(Q(fx, "SELECT string_agg(position::text || ':' || files, ',' ORDER BY position) FROM"
		" conversion_run_unit WHERE run_id = %" G_GINT64_FORMAT, run), ==, "1:1,2:1,3:1");
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND (position < 1 OR unit_position < 1 OR state <> 'waiting')", run), ==, 0);
	g_assert_cmpint(reason_count(fx, run, "kept"), ==, 0);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_excluded WHERE run_id = %" G_GINT64_FORMAT
		" AND reason = 'kept'", run), ==, 0);
	g_assert_cmpint(reason_count(fx, run, "hdr_uncertain"), ==, 1);
	g_assert_cmpint(reason_count(fx, run, "already_efficient") + reason_count(fx, run, "better_codec"), ==, 1);
	g_assert_cmpint(N(fx, "SELECT scope_files FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==, 5);
	g_assert_cmpstr(Q(fx, "SELECT convert_kept::text || ' ' || convert_kept_by || ' ' || created_by || coalesce(list_text, '')"
		" FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==, "true dora alice");
	g_assert_cmpint(kept_marks(fx), ==, 4);
	/* It has the choice now: not twice. */
	g_assert_false(axis_conversion_runs_include_kept(fx->runs, run, FALSE, "dora", &error));
	g_assert_error(error, AXIS_CONVERSION_ERROR, AXIS_CONVERSION_ERROR_STATE);
	g_clear_error(&error);

	/* Not for a run that is running, has a file in flight, or was cancelled;
	 * not without a person; not for a run that is not there. */
	other = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	g_assert_false(axis_conversion_runs_include_kept(fx->runs, other, FALSE, "", &error));
	g_assert_error(error, AXIS_CONVERSION_ERROR, AXIS_CONVERSION_ERROR_REFUSED);
	g_clear_error(&error);
	g_assert_false(axis_conversion_runs_include_kept(fx->runs, other + 1000, FALSE, "dora", &error));
	g_assert_error(error, AXIS_CONVERSION_ERROR, AXIS_CONVERSION_ERROR_NOT_FOUND);
	g_clear_error(&error);
	start(fx, other, AXIS_CONVERSION_TRIAL);
	g_assert_false(axis_conversion_runs_include_kept(fx->runs, other, FALSE, "dora", &error));
	g_assert_error(error, AXIS_CONVERSION_ERROR, AXIS_CONVERSION_ERROR_STATE);
	g_clear_error(&error);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	g_assert_true(axis_conversion_runs_pause(fx->runs, other, "alice", &error));
	g_assert_false(axis_conversion_runs_include_kept(fx->runs, other, FALSE, "dora", &error));
	g_assert_error(error, AXIS_CONVERSION_ERROR, AXIS_CONVERSION_ERROR_STATE);
	g_assert_nonnull(strstr(error->message, "in flight"));
	g_clear_error(&error);
	g_assert_true(axis_conversion_runs_cancel(fx->runs, other, "alice", &error));
	g_assert_no_error(error);
	step(fx);
	g_assert_false(axis_conversion_runs_include_kept(fx->runs, other, FALSE, "dora", &error));
	g_assert_error(error, AXIS_CONVERSION_ERROR, AXIS_CONVERSION_ERROR_STATE);
	g_clear_error(&error);
	g_assert_cmpstr(Q(fx, "SELECT state || ' ' || convert_kept::text FROM conversion_run WHERE id = %" G_GINT64_FORMAT,
		other), ==, "cancelled false");
	g_assert_cmpstr(reasons_of(fx, other), ==, "kept:4");

	/* Cancelled while the files are being added: the run is cancelled, and
	 * the job that comes afterwards adds nothing. */
	other = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	g_assert_true(axis_conversion_runs_include_kept(fx->runs, other, FALSE, "dora", &error));
	g_assert_no_error(error);
	g_assert_true(axis_conversion_runs_cancel(fx->runs, other, "alice", &error));
	g_assert_no_error(error);
	g_assert_true(axis_conversion_runs_build_list(fx->runs, other, NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(Q(fx, "SELECT state || ' ' || coalesce(relist_state, '-') FROM conversion_run WHERE id = %"
		G_GINT64_FORMAT, other), ==, "cancelled -");
	g_assert_cmpstr(reasons_of(fx, other), ==, "kept:4");
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT, other), ==, 1);
	g_assert_cmpint(kept_marks(fx), ==, 4);
}

/*
 * Spec (conversion-runs, Kept files added to a run): a paused run with files
 * done keeps everything it had: the entries done, their conversions, its
 * pause and why; the kept files come after.  A finished run to which files
 * were added waits, paused, for a person to resume it; then it asks for them
 * with the choice.
 */
static void
test_kept_added_later(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *order = NULL;
	gint64 run;
	gint64 done;
	gint64 conversion;

	kept_library(fx);
	movie(fx, "Paper Tide (2004)", 9);
	settle(fx);
	run = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	start(fx, run, AXIS_CONVERSION_TRIAL);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	done = asked_conversion(fx, run, "Glass Orchard (2003).mkv");
	end_conversion(fx, done, "done", 0, 0.4);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	g_assert_true(axis_conversion_runs_pause(fx->runs, run, "alice", &error));
	g_assert_no_error(error);
	/* Paper Tide is in flight still. */
	g_assert_false(axis_conversion_runs_include_kept(fx->runs, run, FALSE, "dora", &error));
	g_assert_error(error, AXIS_CONVERSION_ERROR, AXIS_CONVERSION_ERROR_STATE);
	g_clear_error(&error);
	g_assert_cmpstr(Q(fx, "SELECT convert_kept::text FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==, "false");
	end_asked(fx, run, "done", 0);
	step(fx);

	add_kept(fx, run, "paused");
	assert_state(fx, run, "paused/person");
	g_assert_cmpstr(Q(fx, "SELECT pause_text || ' ' || paused_by FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run),
		==, "Paused by alice. alice");
	order = entry_order(fx, run);
	g_assert_cmpstr(order, ==, "Glass Orchard (2003).mkv,Paper Tide (2004).mkv,Copper Road (2002).mkv,"
		"Lantern Hill (2001).mkv");
	g_assert_cmpstr(Q(fx, "SELECT string_agg(state, ',' ORDER BY position) FROM conversion_run_entry WHERE run_id = %"
		G_GINT64_FORMAT, run), ==, "done,done,waiting,waiting");
	g_assert_cmpint(N(fx, "SELECT conversion_id FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND position = 1", run), ==, done);
	g_assert_true(axis_conversion_runs_resume(fx->runs, run, "alice", &error));
	g_assert_no_error(error);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	g_assert_cmpstr(asked_names(fx, run), ==, "Copper Road (2002).mkv");
	conversion = asked_conversion(fx, run, "Copper Road (2002).mkv");
	g_assert_cmpstr(Q(fx, "SELECT convert_kept::text FROM conversion WHERE id = %" G_GINT64_FORMAT, conversion), ==, "true");
	/* The trial made before the choice does not carry it. */
	g_assert_cmpstr(Q(fx, "SELECT convert_kept::text FROM conversion WHERE id = %" G_GINT64_FORMAT, done), ==, "false");
	end_conversion(fx, conversion, "done", 0, 0.4);
	step(fx);
	end_asked(fx, run, "done", 0);
	step(fx);
	assert_state(fx, run, "finished");
	g_assert_cmpint(kept_marks(fx), ==, 4);

	/* A finished run. */
	{
		gint64 finished;

		sql(fx, "DELETE FROM conversion_memory");
		finished = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
		g_assert_cmpstr(reasons_of(fx, finished), ==, "kept:4");
		start(fx, finished, AXIS_CONVERSION_TRIAL);
		step(fx);
		end_asked(fx, finished, "done", 0);
		step(fx);
		end_asked(fx, finished, "done", 0);
		step(fx);
		assert_state(fx, finished, "finished");
		add_kept(fx, finished, "paused");
		assert_state(fx, finished, "paused/person");
		g_assert_cmpstr(Q(fx, "SELECT pause_text FROM conversion_run WHERE id = %" G_GINT64_FORMAT, finished), ==,
			"dora added 2 files Axis keeps to the list of this run, which had finished. Resume the run to convert them "
			"as trials.");
		g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run WHERE id = %" G_GINT64_FORMAT
			" AND finished_at IS NULL AND finish_text IS NULL AND paused_by = 'dora'", finished), ==, 1);
		g_assert_true(axis_conversion_runs_resume(fx->runs, finished, "dora", &error));
		g_assert_no_error(error);
		g_assert_cmpuint(step(fx).asked, ==, 1);
		g_assert_cmpstr(asked_names(fx, finished), ==, "Copper Road (2002).mkv");
	}
}

/*
 * Spec (conversion-runs, Kept files added to a run): an episode that was
 * left out as kept joins its series' unit, after the episodes that were
 * listed; the unit's totals count it; a unit a person took out of the list
 * stays out, its new file with it; a cap is worked out again.
 */
static void
test_kept_added_to_series(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *order = NULL;
	AxisConversionRunLimits limits;
	gint64 run;

	episode(fx, "Harbour Lights", 1, 1, 10);
	episode(fx, "Harbour Lights", 1, 2, 10);
	episode(fx, "Harbour Lights", 1, 3, 10);
	episode(fx, "Quiet Meadow", 1, 1, 30);
	episode(fx, "Quiet Meadow", 1, 2, 30);
	episode(fx, "Tin Lantern", 1, 1, 20);
	settle(fx);
	identify_series(fx, "Harbour Lights", "Harbour Lights", 2011);
	identify_series(fx, "Quiet Meadow", "Quiet Meadow", 2015);
	identify_series(fx, "Tin Lantern", "Tin Lantern", 2018);
	keep_file(fx, file_of(fx, fx->tv, "Harbour Lights/Season 01/Harbour Lights - S01E02.mkv"), TRUE);
	keep_file(fx, file_of(fx, fx->tv, "Quiet Meadow/Season 01/Quiet Meadow - S01E01.mkv"), TRUE);
	keep_file(fx, file_of(fx, fx->tv, "Tin Lantern/Season 01/Tin Lantern - S01E01.mkv"), TRUE);

	run = make_run(fx, AXIS_CONVERSION_RUN_TV, NULL, 0, 0, fx->space_saver);
	order = unit_order(fx, run);
	g_assert_cmpstr(order, ==, "series:Quiet Meadow,series:Harbour Lights");
	g_clear_pointer(&order, g_free);
	/* Quiet Meadow is taken out by a person; a cap of three files. */
	g_assert_true(axis_conversion_runs_remove_unit(fx->runs, run, 1, "alice", &error));
	g_assert_no_error(error);
	memset(&limits, 0, sizeof(limits));
	limits.at_once = 1;
	limits.cap_files = 3;
	limits.window_start = limits.window_end = -1;
	g_assert_true(axis_conversion_runs_set_limits(fx->runs, run, &limits, "alice", &error));
	g_assert_no_error(error);
	g_assert_cmpint(N(fx, "SELECT coalesce(cap_unit, -1) FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==, -1);

	add_kept(fx, run, "ready");
	order = unit_order(fx, run);
	g_assert_cmpstr(order, ==, "series:Quiet Meadow,series:Harbour Lights,series:Tin Lantern");
	g_clear_pointer(&order, g_free);
	order = entry_order(fx, run);
	g_assert_cmpstr(order, ==, "Quiet Meadow - S01E02.mkv,Harbour Lights - S01E01.mkv,Harbour Lights - S01E03.mkv,"
		"Quiet Meadow - S01E01.mkv,Harbour Lights - S01E02.mkv,Tin Lantern - S01E01.mkv");
	g_assert_cmpstr(Q(fx, "SELECT string_agg(unit_position::text || state, ',' ORDER BY position) FROM"
		" conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT, run), ==,
		"1removed,2waiting,2waiting,1removed,2waiting,3waiting");
	g_assert_cmpstr(Q(fx, "SELECT string_agg(position::text || ':' || files || ':' || removed::text, ',' ORDER BY position)"
		" FROM conversion_run_unit WHERE run_id = %" G_GINT64_FORMAT, run), ==, "1:2:true,2:3:false,3:1:false");
	g_assert_cmpint(N(fx, "SELECT bytes FROM conversion_run_unit WHERE run_id = %" G_GINT64_FORMAT " AND position = 2",
		run), ==, N(fx, "SELECT sum(size) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND unit_position = 2", run));
	/* The cap of three files is reached in Harbour Lights now. */
	g_assert_cmpint(N(fx, "SELECT coalesce(cap_unit, -1) FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==, 2);
	g_assert_cmpint(reason_count(fx, run, "kept"), ==, 0);
	g_assert_cmpint(kept_marks(fx), ==, 3);
}

/* ── The claim, check 10 and the placement, with no encoder ──────── */

/* The path of @conversion's output in the disk's work area, by the name its
 * claim gave it. */
static gchar *
output_path(
	Fixture *fx,
	gint64   conversion
){
	g_autofree gchar *name = QA(fx, "SELECT output_name FROM conversion WHERE id = %" G_GINT64_FORMAT, conversion);

	g_assert_nonnull(name);
	return g_build_filename(fx->disk, AXIS_VOLUME_WORK_DIR, name, NULL);
}

/* The path of @conversion's file in the Movies folder now, by the name the
 * conversion gives it. */
static gchar *
movie_path(
	Fixture *fx,
	gint64   conversion
){
	g_autofree gchar *rel = QA(fx, "SELECT new_rel_path FROM conversion WHERE id = %" G_GINT64_FORMAT, conversion);

	g_assert_nonnull(rel);
	return g_build_filename(fx->disk, "Movies", rel, NULL);
}

/*
 * The worker "garage" takes @conversion: the claim (the gates again, with
 * what the conversion recorded, and the plan for its encoders); then, when
 * the claim gave it the work, it writes an output of @ratio of the
 * original's size to the disk's work area and reports it, and the
 * conversion waits for its checks.  NULL when the claim gave the work, else
 * why it did not (for the caller to free).
 */
static gchar *
claim_and_encode(
	Fixture *fx,
	gint64   conversion,
	gdouble  ratio
){
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisConvertWork) work = NULL;
	g_autofree gchar *machine = axis_worker_machine("garage");
	g_autofree gchar *path = NULL;
	g_autofree gchar *bytes = NULL;
	gchar *why_not = NULL;
	AxisJobClaim claim;
	AxisConvertResult result;
	AxisDbConn *conn;
	gboolean permanent = FALSE;
	gsize size;
	gsize i;

	memset(&claim, 0, sizeof(claim));
	claim.id = N(fx, "SELECT job_id FROM conversion WHERE id = %" G_GINT64_FORMAT, conversion);
	claim.attempt = 1;
	g_assert_cmpint(claim.id, >, 0);
	conn = axis_db_pool_acquire(fx->t->pool, &error);
	g_assert_no_error(error);
	if (!axis_conversions_describe(fx->conv, conn, &claim, "garage", machine, &work, &why_not, &permanent, &error))
		g_error("the claim of conversion %" G_GINT64_FORMAT ": %s", conversion, error->message);
	if (work == NULL) {
		axis_db_pool_release(fx->t->pool, conn);
		g_assert_nonnull(why_not);
		return why_not;
	}
	g_assert_null(why_not);
	/* What it made: smaller than the original by @ratio, bytes of no format
	 * (checks 3 to 8, which read it, passed in an earlier turn). */
	size = (gsize)((gdouble)work->size * ratio);
	bytes = g_malloc(size);
	for (i = 0; i < size; i++)
		bytes[i] = (gchar)((i * 31 + 7) & 0x7f);
	path = g_build_filename(fx->disk, AXIS_VOLUME_WORK_DIR, work->output, NULL);
	g_assert_true(g_file_set_contents(path, bytes, (gssize)size, &error));
	g_assert_no_error(error);
	memset(&result, 0, sizeof(result));
	result.output = work->output;
	result.size = (gint64)size;
	g_assert_true(axis_db_conn_begin(conn, &error));
	if (!axis_conversions_encoded(fx->conv, conn, claim.id, &result, "garage", &error) ||
	    !axis_db_conn_commit(conn, &error))
		g_error("the encode of conversion %" G_GINT64_FORMAT ": %s", conversion, error->message);
	axis_db_pool_release(fx->t->pool, conn);
	g_assert_cmpstr(Q(fx, "SELECT state FROM conversion WHERE id = %" G_GINT64_FORMAT, conversion), ==, "verifying");
	return NULL;
}

/*
 * Every check of @conversion passed in an earlier turn of its finish job,
 * for its output as it is now, as a turn that stopped before placing leaves
 * it: the next turn makes checks 1, 2, 9 and 10 again (none needs an
 * encoder: the file asked for, the original unchanged, worth it, every
 * condition of the request) and places the output.
 */
static void
passed_before(
	Fixture *fx,
	gint64   conversion
){
	g_autofree gchar *path = output_path(fx, conversion);
	g_autofree gchar *sample = NULL;
	struct stat st;
	gint err = 0;
	gint fd;

	g_assert_cmpint(stat(path, &st), ==, 0);
	fd = open(path, O_RDONLY | O_CLOEXEC);
	g_assert_cmpint(fd, >=, 0);
	g_assert_true(axis_file_sample_digest(fd, (gint64)st.st_size, &sample, &err));
	close(fd);
	sql(fx, "INSERT INTO conversion_check (conversion_id, number, result, detail) SELECT %" G_GINT64_FORMAT ", n,"
		" 'passed', 'as planned' FROM generate_series(1, 10) n", conversion);
	sql(fx, "UPDATE conversion SET checked_where = 'server', passed_at = now(), passed_inode = %" G_GINT64_FORMAT
		", passed_size = %" G_GINT64_FORMAT ", passed_mtime_sec = %" G_GINT64_FORMAT ", passed_mtime_nsec = %ld,"
		" passed_ctime_sec = %" G_GINT64_FORMAT ", passed_ctime_nsec = %ld, passed_sample = '%s', checks_version = %d"
		" WHERE id = %" G_GINT64_FORMAT, (gint64)st.st_ino, (gint64)st.st_size, (gint64)st.st_mtim.tv_sec,
		(long)st.st_mtim.tv_nsec, (gint64)st.st_ctim.tv_sec, (long)st.st_ctim.tv_nsec, sample,
		AXIS_CONVERSION_CHECKS_VERSION, conversion);
}

/* The finish job's turn for @conversion: its checks, then its placement. */
static void
finish(
	Fixture *fx,
	gint64   conversion
){
	g_autoptr(GError) error = NULL;

	if (!axis_conversions_finish(fx->conv, conversion, NULL, &error))
		g_error("the finish of conversion %" G_GINT64_FORMAT ": %s", conversion, error->message);
}

/*
 * Spec (conversion-execution, A kept file is converted only by choice), with
 * no encoder: a kept movie file asked for with the choice is taken by a
 * worker (the claim works the conditions out again with the choice the
 * conversion recorded); just before placement check 10 works them out
 * again, with it, and the output takes its original's place; the file is as
 * kept afterwards as before, in the same link and the same row.  The choice
 * covers a file kept at the request only: one chosen but not kept then,
 * and kept afterwards, is refused when a worker takes it; one asked for
 * without the choice that becomes kept after the claim is rejected by check
 * 10, the original as it was.
 */
static void
test_kept_claim_check_place(Fixture *fx, gconstpointer data)
{
	static const gchar *const kept_text = "Kept by hand: Axis does not replace this file.";
	g_autoptr(GError) error = NULL;
	g_autofree gchar *why = NULL;
	g_autofree gchar *original = NULL;
	g_autofree gchar *output = NULL;
	struct stat before;
	struct stat after;
	gint64 lantern;
	gint64 glass;
	gint64 paper;
	gint64 placed = 0;
	gint64 refused = 0;
	gint64 rejected = 0;

	kept_library(fx);
	movie(fx, "Paper Tide (2004)", 9);
	settle(fx);
	sql(fx, "INSERT INTO conversion_profile_proof (revision_id, method) VALUES (%" G_GINT64_FORMAT ", 'canary')",
		fx->space_saver);
	lantern = file_of(fx, fx->movies, "Lantern Hill (2001)/Lantern Hill (2001).mkv");
	glass = file_of(fx, fx->movies, "Glass Orchard (2003)/Glass Orchard (2003).mkv");
	paper = file_of(fx, fx->movies, "Paper Tide (2004)/Paper Tide (2004).mkv");

	/* Kept by hand, asked for with the choice: recorded, and the claim lets
	 * it through. */
	g_assert_true(axis_conversions_request_full(fx->conv, lantern, fx->space_saver, AXIS_CONVERSION_REPLACE, TRUE, TRUE,
		"alice", &placed, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(Q(fx, "SELECT convert_kept::text FROM conversion WHERE id = %" G_GINT64_FORMAT, placed), ==, "true");
	why = claim_and_encode(fx, placed, 0.4);
	if (why != NULL)
		g_error("the claim refused a kept file asked for with the choice: %s", why);
	/* Check 10 just before placement, then the placement. */
	original = movie_path(fx, placed);
	g_assert_cmpint(stat(original, &before), ==, 0);
	passed_before(fx, placed);
	finish(fx, placed);
	g_assert_cmpstr(Q(fx, "SELECT state FROM conversion WHERE id = %" G_GINT64_FORMAT, placed), ==, "done");
	g_assert_cmpstr(Q(fx, "SELECT detail FROM conversion_check WHERE conversion_id = %" G_GINT64_FORMAT
		" AND number = 10", placed), ==, "Every gate of the request holds now.");
	g_assert_cmpint(stat(original, &after), ==, 0);
	g_assert_cmpint((gint64)after.st_ino, !=, (gint64)before.st_ino);
	g_assert_cmpint((gint64)after.st_ino, ==, N(fx, "SELECT output_inode FROM conversion WHERE id = %" G_GINT64_FORMAT,
		placed));
	g_assert_cmpint((gint64)after.st_size, <, (gint64)before.st_size);
	/* The same row of the library, and still kept, as it was, in the same
	 * link. */
	g_assert_cmpint(N(fx, "SELECT inode FROM library_file WHERE id = %" G_GINT64_FORMAT, lantern), ==,
		(gint64)after.st_ino);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM movie_file mf JOIN movie m ON m.id = mf.movie_id JOIN meta_title t"
		" ON t.id = m.title_id WHERE mf.file_id = %" G_GINT64_FORMAT " AND mf.kept AND t.provider_id = 'kept-%"
		G_GINT64_FORMAT "'", lantern, lantern), ==, 1);
	g_assert_cmpint(kept_marks(fx), ==, 4);
	g_clear_pointer(&original, g_free);

	/* Chosen, but not kept at the request (a form that says so, or a file
	 * let go in between): nothing of the choice is recorded, so the mark set
	 * afterwards refuses it when a worker takes it. */
	g_assert_true(axis_conversions_request_full(fx->conv, glass, fx->space_saver, AXIS_CONVERSION_REPLACE, TRUE, TRUE,
		"alice", &refused, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(Q(fx, "SELECT convert_kept::text FROM conversion WHERE id = %" G_GINT64_FORMAT, refused), ==,
		"false");
	keep_file(fx, glass, FALSE);
	why = claim_and_encode(fx, refused, 0.4);
	g_assert_nonnull(why);
	g_assert_nonnull(strstr(why, "Refused when a worker took it: The file is not kept by hand"));
	g_assert_nonnull(strstr(why, kept_text));
	g_assert_cmpstr(Q(fx, "SELECT state FROM conversion WHERE id = %" G_GINT64_FORMAT, refused), ==, "refused");
	g_clear_pointer(&why, g_free);

	/* Asked for without the choice, kept after the claim: check 10 rejects it
	 * before placement; the output is removed, the original as it was. */
	g_assert_true(axis_conversions_request(fx->conv, paper, fx->space_saver, AXIS_CONVERSION_REPLACE, TRUE, "alice",
		&rejected, &error));
	g_assert_no_error(error);
	why = claim_and_encode(fx, rejected, 0.4);
	g_assert_null(why);
	keep_file(fx, paper, TRUE);
	original = movie_path(fx, rejected);
	output = output_path(fx, rejected);
	g_assert_cmpint(stat(original, &before), ==, 0);
	passed_before(fx, rejected);
	finish(fx, rejected);
	g_assert_cmpstr(Q(fx, "SELECT state || ' ' || failed_check FROM conversion WHERE id = %" G_GINT64_FORMAT, rejected),
		==, "rejected 10");
	g_assert_nonnull(strstr(Q(fx, "SELECT detail FROM conversion_check WHERE conversion_id = %" G_GINT64_FORMAT
		" AND number = 10 AND result = 'failed'", rejected), kept_text));
	g_assert_cmpint(stat(original, &after), ==, 0);
	g_assert_cmpint((gint64)after.st_ino, ==, (gint64)before.st_ino);
	g_assert_cmpint((gint64)after.st_size, ==, (gint64)before.st_size);
	g_assert_false(g_file_test(output, G_FILE_TEST_EXISTS));
	g_assert_cmpint(kept_marks(fx), ==, 6);
}

/*
 * Spec (conversion-runs, Kept files are converted only by choice): a run's
 * choice covers the files kept when its list was made.  A file of the list
 * that was not kept then and is marked kept afterwards is refused, as
 * without the choice, when its turn comes: skipped with the reason kept,
 * and nothing is asked for it; the run goes on with the next file.
 */
static void
test_kept_after_listing(Fixture *fx, gconstpointer data)
{
	gint64 run;
	gint64 glass;
	gint64 conversion;

	kept_library(fx);
	sql(fx, "INSERT INTO conversion_profile_proof (revision_id, method) VALUES (%" G_GINT64_FORMAT ", 'canary')",
		fx->space_saver);
	glass = file_of(fx, fx->movies, "Glass Orchard (2003)/Glass Orchard (2003).mkv");
	run = make_run_kept(fx);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT " AND file_id = %"
		G_GINT64_FORMAT " AND NOT convert_kept", run, glass), ==, 1);
	/* Glass Orchard is kept by hand after the list was made. */
	keep_file(fx, glass, FALSE);

	start(fx, run, AXIS_CONVERSION_REPLACE);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	conversion = asked_conversion(fx, run, "Copper Road (2002).mkv");
	g_assert_cmpstr(Q(fx, "SELECT convert_kept::text FROM conversion WHERE id = %" G_GINT64_FORMAT, conversion), ==,
		"true");
	end_conversion(fx, conversion, "done", 0, 0.4);
	/* Its turn: refused for the mark, and the run goes on with the next. */
	g_assert_cmpuint(step(fx).asked, ==, 1);
	g_assert_cmpstr(Q(fx, "SELECT state || ' ' || reason_code FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND file_id = %" G_GINT64_FORMAT, run, glass), ==, "skipped gate_kept");
	g_assert_nonnull(strstr(Q(fx, "SELECT reason_text FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND file_id = %" G_GINT64_FORMAT, run, glass), "Kept by hand: Axis does not replace this file."));
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion WHERE file_id = %" G_GINT64_FORMAT, glass), ==, 0);
	g_assert_cmpstr(asked_names(fx, run), ==, "Lantern Hill (2001).mkv");
	g_assert_cmpstr(Q(fx, "SELECT convert_kept::text FROM conversion WHERE id = %" G_GINT64_FORMAT,
		asked_conversion(fx, run, "Lantern Hill (2001).mkv")), ==, "true");
	g_assert_cmpint(kept_marks(fx), ==, 5);
}

/*
 * Spec (conversion-runs, Kept files added to a run): adding the kept files to
 * a run that replaces originals needs the confirmation that their originals
 * are replaced; without it (a form forged without the tick) it is refused
 * and nothing changes.  With it, each file added records who confirmed it
 * and when, not the run's earlier confirmation; the run waits, paused, and
 * does not start by itself; once resumed, each file added is asked for as a
 * replacement with the choice, as the person who confirmed it.
 */
static void
test_kept_added_to_replacing(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisConversionRunInfo) info = NULL;
	gint64 run;
	gint64 job;
	gint64 conversion;

	kept_library(fx);
	sql(fx, "INSERT INTO conversion_profile_proof (revision_id, method) VALUES (%" G_GINT64_FORMAT ", 'canary')",
		fx->space_saver);
	run = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	start(fx, run, AXIS_CONVERSION_REPLACE);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	end_asked(fx, run, "done", 0);
	step(fx);
	assert_state(fx, run, "finished");
	g_assert_cmpstr(Q(fx, "SELECT outcome || ' ' || confirmed_by FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run),
		==, "replace alice");
	job = N(fx, "SELECT coalesce(list_job_id, 0) FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run);

	/* Without the tick: refused, and the run is as it was. */
	g_assert_false(axis_conversion_runs_include_kept(fx->runs, run, FALSE, "dora", &error));
	g_assert_error(error, AXIS_CONVERSION_ERROR, AXIS_CONVERSION_ERROR_REFUSED);
	g_assert_nonnull(strstr(error->message, "This run replaces originals"));
	g_assert_nonnull(strstr(error->message, "confirmation ticked"));
	g_clear_error(&error);
	g_assert_cmpstr(Q(fx, "SELECT state || ' ' || convert_kept::text || ' ' || coalesce(convert_kept_by, '-') || ' ' ||"
		" coalesce(relist_state, '-') FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==, "finished false - -");
	g_assert_cmpint(N(fx, "SELECT coalesce(list_job_id, 0) FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==,
		job);
	g_assert_cmpstr(reasons_of(fx, run), ==, "kept:4");

	/* With it: the files added carry dora's confirmation; the run waits. */
	add_kept_confirmed(fx, run, TRUE, "paused");
	assert_state(fx, run, "paused/person");
	g_assert_cmpstr(Q(fx, "SELECT pause_text || ' | ' || paused_by FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run),
		==, "dora added 2 files Axis keeps to the list of this run, which had finished, and confirmed that their "
		"originals are replaced. Resume the run to convert them. | dora");
	g_assert_cmpstr(Q(fx, "SELECT string_agg(regexp_replace(e.rel_path, '^.*/', '') || '=' || coalesce(e.confirmed_by,"
		" '-') || CASE WHEN e.confirmed_at = r.convert_kept_at THEN ' then' ELSE '' END, ',' ORDER BY e.position)"
		" FROM conversion_run_entry e JOIN conversion_run r ON r.id = e.run_id WHERE e.run_id = %" G_GINT64_FORMAT, run),
		==, "Glass Orchard (2003).mkv=-,Copper Road (2002).mkv=dora then,Lantern Hill (2001).mkv=dora then");
	/* It does not start by itself. */
	g_assert_cmpuint(step(fx).asked, ==, 0);
	assert_state(fx, run, "paused/person");
	g_assert_true(axis_conversion_runs_get(fx->runs, run, &info, &error));
	g_assert_no_error(error);
	g_assert_cmpint(info->waiting_in, ==, 2);

	/* Resumed by another administrator: each file added is replaced on its
	 * own confirmation, as dora; the run's is alice's still. */
	g_assert_true(axis_conversion_runs_resume(fx->runs, run, "erin", &error));
	g_assert_no_error(error);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	conversion = asked_conversion(fx, run, "Copper Road (2002).mkv");
	g_assert_cmpstr(Q(fx, "SELECT outcome || ' ' || convert_kept::text || ' ' || requested_by FROM conversion WHERE id = %"
		G_GINT64_FORMAT, conversion), ==, "replace true dora");
	end_conversion(fx, conversion, "done", 0, 0.4);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	g_assert_cmpstr(Q(fx, "SELECT outcome || ' ' || convert_kept::text || ' ' || requested_by FROM conversion WHERE id = %"
		G_GINT64_FORMAT, asked_conversion(fx, run, "Lantern Hill (2001).mkv")), ==, "replace true dora");
	g_assert_cmpstr(Q(fx, "SELECT confirmed_by FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==, "alice");
	g_assert_cmpint(kept_marks(fx), ==, 4);
}

/*
 * Spec (conversion-runs, Kept files added to a run): a finished run to which
 * the kept files are added but that can convert none of them (they are
 * beyond its cap) stays finished, and says why; it does not wait for a
 * resume that would do nothing.
 */
static void
test_kept_added_beyond_cap(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisConversionRunLimits limits;
	gint64 run;

	kept_library(fx);
	run = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	memset(&limits, 0, sizeof(limits));
	limits.at_once = 1;
	limits.cap_files = 1;
	limits.window_start = limits.window_end = -1;
	g_assert_true(axis_conversion_runs_set_limits(fx->runs, run, &limits, "alice", &error));
	g_assert_no_error(error);
	start(fx, run, AXIS_CONVERSION_TRIAL);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	end_asked(fx, run, "done", 0);
	step(fx);
	assert_state(fx, run, "finished");

	add_kept(fx, run, "finished");
	assert_state(fx, run, "finished");
	g_assert_nonnull(strstr(Q(fx, "SELECT finish_text FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run),
		"dora added 2 files Axis keeps to the list after the run finished; it cannot convert any of them, as they are "
		"beyond its caps. Make a new run with \"Also convert files Axis keeps\" to convert them."));
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run WHERE id = %" G_GINT64_FORMAT " AND finished_at IS NOT NULL"
		" AND pause_code IS NULL", run), ==, 1);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry e JOIN conversion_run r ON r.id = e.run_id"
		" WHERE e.run_id = %" G_GINT64_FORMAT " AND e.state = 'waiting' AND e.unit_position > r.cap_unit", run), ==, 2);
}

/*
 * The relist branch of a list job that fails (convert-kept-files): adding
 * the kept files to a finished run whose revision cannot decide files any
 * more leaves the run as it was (finished, at the same time, with its list)
 * with the choice off, and says that the files were not added.
 */
static void
test_kept_add_fails(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *finished_at = NULL;
	gint64 run;

	kept_library(fx);
	run = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	start(fx, run, AXIS_CONVERSION_TRIAL);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	end_asked(fx, run, "done", 0);
	step(fx);
	assert_state(fx, run, "finished");
	finished_at = QA(fx, "SELECT finished_at::text FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run);

	g_assert_true(axis_conversion_runs_include_kept(fx->runs, run, FALSE, "dora", &error));
	g_assert_no_error(error);
	/* A version of the profile whose stored text is not in canonical form
	 * (unusable), given to the run. */
	sql(fx, "INSERT INTO conversion_profile_revision (profile_id, number, name, definition, hash, origin)"
		" SELECT r.profile_id, (SELECT max(x.number) + 1 FROM conversion_profile_revision x WHERE x.profile_id ="
		" r.profile_id), r.name, r.definition || ' ', encode(sha256(convert_to(r.definition || ' ', 'UTF8')), 'hex'),"
		" 'code' FROM conversion_profile_revision r WHERE r.id = %" G_GINT64_FORMAT, fx->space_saver);
	sql(fx, "UPDATE conversion_run SET revision_id = (SELECT max(id) FROM conversion_profile_revision) WHERE id = %"
		G_GINT64_FORMAT, run);
	g_assert_true(axis_conversion_runs_build_list(fx->runs, run, NULL, &error));
	g_assert_no_error(error);

	g_assert_cmpstr(Q(fx, "SELECT state || ' ' || coalesce(relist_state, '-') || ' ' || convert_kept::text || ' ' ||"
		" coalesce(convert_kept_by, '-') || ' ' || coalesce(convert_kept_at::text, '-') FROM conversion_run WHERE id = %"
		G_GINT64_FORMAT, run), ==, "finished - false - -");
	g_assert_cmpstr(Q(fx, "SELECT finished_at::text FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==,
		finished_at);
	g_assert_cmpstr(Q(fx, "SELECT list_text FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==,
		"The files Axis keeps were not added, and the run is as it was. The run's profile revision cannot be used to "
		"decide files (its definition is not usable).");
	g_assert_cmpstr(reasons_of(fx, run), ==, "kept:4");
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT, run), ==, 1);
	g_assert_cmpint(kept_marks(fx), ==, 4);
}

/*
 * Spec (conversion-runs, A kept file with another reason): with the choice, a
 * kept file that is pinned (another hard link), remembered as not worth
 * converting with the revision, or that has a conversion in flight is left
 * out under that reason, as a file that is not kept would be.
 */
static void
test_kept_other_reasons(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *order = NULL;
	gint64 conversion = 0;
	gint64 run;

	movie(fx, "Glass Orchard (2003)", 18);
	movie(fx, "Worn Map (2007)", 12);
	movie(fx, "Second Look (2008)", 12);
	movie(fx, "Busy Line (2009)", 12);
	settle(fx);
	{
		g_autofree gchar *from = g_build_filename(fx->disk, "Movies", "Worn Map (2007)", "Worn Map (2007).mkv", NULL);
		g_autofree gchar *to = g_build_filename(fx->disk, "Movies", "Worn Map (2007)", "Worn Map copy.mkv", NULL);

		g_assert_cmpint(link(from, to), ==, 0);
		axis_scan_result_free(axis_test_library_scan_expect(fx->t, fx->movies, AXIS_SCAN_COMPLETE,
			AXIS_SCAN_REASON_NONE));
	}
	keep_file(fx, file_of(fx, fx->movies, "Worn Map (2007)/Worn Map (2007).mkv"), FALSE);
	keep_file(fx, file_of(fx, fx->movies, "Second Look (2008)/Second Look (2008).mkv"), TRUE);
	keep_file(fx, file_of(fx, fx->movies, "Busy Line (2009)/Busy Line (2009).mkv"), FALSE);
	sql(fx, "INSERT INTO conversion_memory (file_id, revision_id, reason) VALUES (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT
		", 'not_worth_it')", file_of(fx, fx->movies, "Second Look (2008)/Second Look (2008).mkv"), fx->space_saver);
	g_assert_true(axis_conversions_request(fx->conv, file_of(fx, fx->movies, "Busy Line (2009)/Busy Line (2009).mkv"),
		fx->space_saver, AXIS_CONVERSION_TRIAL, FALSE, "bob", &conversion, &error));
	g_assert_no_error(error);

	run = make_run_kept(fx);
	order = entry_order(fx, run);
	g_assert_cmpstr(order, ==, "Glass Orchard (2003).mkv");
	g_assert_cmpstr(reasons_of(fx, run), ==, "in_flight:1,not_worth_it:1,pinned:2");
	g_assert_cmpint(kept_marks(fx), ==, 3);
}

/* ── Orders, corrected estimates, the space on each disk ─────────── */

/* A run listed as make_run(), in @order. */
static gint64
make_run_in(
	Fixture                *fx,
	AxisConversionRunScope  scope,
	gint64                  title,
	AxisConversionRunOrder  order
){
	g_autoptr(GError) error = NULL;
	gint64 id = 0;

	g_assert_true(axis_conversion_runs_create_full(fx->runs, scope, NULL, 0, title, fx->space_saver, FALSE, order,
		"alice", &id, NULL, &error));
	g_assert_no_error(error);
	g_assert_true(axis_conversion_runs_build_list(fx->runs, id, NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(Q(fx, "SELECT state FROM conversion_run WHERE id = %" G_GINT64_FORMAT, id), ==, "ready");
	return id;
}

/* A second disk, "Disk two", with a movies root (*@movies2) the worker has
 * proved; two "disks" are directories of one filesystem, which storage only
 * lets be two volumes while the first is away. */
static gint64
second_disk(
	Fixture  *fx,
	gchar   **disk2,
	gint64   *movies2
){
	g_autoptr(GError) error = NULL;
	gint64 volume2;

	axis_test_library_unplug(fx->t, fx->disk, "away");
	g_assert_true(axis_storage_check_volume(fx->t->storage, fx->volume, NULL, &error));
	*disk2 = axis_test_library_disk(fx->t, "disk2");
	volume2 = axis_test_library_add_volume_beside(fx->t, *disk2, "Disk two");
	axis_test_library_plug(fx->t, fx->disk, "away");
	g_assert_true(axis_storage_check_volume(fx->t->storage, fx->volume, NULL, &error));
	g_assert_no_error(error);
	*movies2 = axis_test_library_add_root(fx->t, volume2, *disk2, "Movies", AXIS_MEDIA_MOVIES);
	sql(fx, "INSERT INTO worker_volume (worker_id, volume_id, path) VALUES (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT
		", '/media/disk2')", fx->worker, volume2);
	return volume2;
}

/* The disk sizes the tests give: as each disk's last check stored them. */
static void
disk_space(
	Fixture *fx,
	gint64   volume,
	gint64   total,
	gint64   free_bytes
){
	sql(fx, "UPDATE volume SET total_bytes = %" G_GINT64_FORMAT ", free_bytes = %s, available_bytes = %s,"
		" space_checked_at = now() WHERE id = %" G_GINT64_FORMAT, total, free_bytes >= 0 ?
		keep(fx, g_strdup_printf("%" G_GINT64_FORMAT, free_bytes)) : "NULL", free_bytes >= 0 ?
		keep(fx, g_strdup_printf("%" G_GINT64_FORMAT, free_bytes)) : "NULL", volume);
}

/* Ends the file in flight of @run as done, its converted file @ratio of its
 * size, and settles it. */
static void
done_at(
	Fixture *fx,
	gint64   run,
	gdouble  ratio
){
	gint64 conversion = N(fx, "SELECT conversion_id FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND state = 'asked' ORDER BY position LIMIT 1", run);

	g_assert_cmpint(conversion, >, 0);
	end_conversion(fx, conversion, "done", 0, ratio);
	step(fx);
}

/*
 * Spec (conversion-runs, The order of the list): the fullest disk first.
 * Two disks; the second has the least free space: its files come first, the
 * largest saving first on it, then the first disk's.  A disk whose free
 * space is not known comes last.  The order is stored with the run and
 * holds: started after a restart, with the disks' space changed meanwhile,
 * the run asks for its files in the order its list was made in.  The same
 * selection in another order is another run; in the same order, the same.
 */
static void
test_order_fullest_volume(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *disk2 = NULL;
	g_autofree gchar *order = NULL;
	gint64 volume2;
	gint64 movies2;
	gint64 saving;
	gint64 fullest;
	gint64 unknown;
	gint64 again = 0;
	gboolean created = FALSE;

	volume2 = second_disk(fx, &disk2, &movies2);
	movie(fx, "Copper Road (2002)", 24);
	movie(fx, "Lantern Hill (2001)", 12);
	movie_on(fx, disk2, movies2, "Glass Orchard (2003)", 18);
	movie_on(fx, disk2, movies2, "Paper Tide (2004)", 9);
	axis_scan_result_free(axis_test_library_scan_expect(fx->t, movies2, AXIS_SCAN_COMPLETE, AXIS_SCAN_REASON_NONE));
	settle(fx);
	disk_space(fx, fx->volume, G_GINT64_CONSTANT(4000000000000), G_GINT64_CONSTANT(900000000000));
	disk_space(fx, volume2, G_GINT64_CONSTANT(2000000000000), G_GINT64_CONSTANT(100000000000));

	saving = make_run_in(fx, AXIS_CONVERSION_RUN_MOVIES, 0, AXIS_CONVERSION_RUN_BY_SAVING);
	order = entry_order(fx, saving);
	g_assert_cmpstr(order, ==, "Copper Road (2002).mkv,Glass Orchard (2003).mkv,Lantern Hill (2001).mkv,"
		"Paper Tide (2004).mkv");
	g_clear_pointer(&order, g_free);
	g_assert_cmpstr(Q(fx, "SELECT ordering FROM conversion_run WHERE id = %" G_GINT64_FORMAT, saving), ==, "saving");

	fullest = make_run_in(fx, AXIS_CONVERSION_RUN_MOVIES, 0, AXIS_CONVERSION_RUN_FULLEST_VOLUME);
	g_assert_cmpstr(Q(fx, "SELECT ordering FROM conversion_run WHERE id = %" G_GINT64_FORMAT, fullest), ==,
		"fullest_volume");
	order = entry_order(fx, fullest);
	g_assert_cmpstr(order, ==, "Glass Orchard (2003).mkv,Paper Tide (2004).mkv,Copper Road (2002).mkv,"
		"Lantern Hill (2001).mkv");
	g_clear_pointer(&order, g_free);

	/* Not known: last. */
	disk_space(fx, volume2, G_GINT64_CONSTANT(2000000000000), -1);
	unknown = make_run_in(fx, AXIS_CONVERSION_RUN_MOVIES, 0, AXIS_CONVERSION_RUN_FULLEST_VOLUME);
	order = entry_order(fx, unknown);
	g_assert_cmpstr(order, ==, "Copper Road (2002).mkv,Lantern Hill (2001).mkv,Glass Orchard (2003).mkv,"
		"Paper Tide (2004).mkv");
	g_clear_pointer(&order, g_free);

	/* A person's second click: the same order is that run, another order
	 * another run. */
	g_assert_true(axis_conversion_runs_create_full(fx->runs, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver,
		FALSE, AXIS_CONVERSION_RUN_FULLEST_VOLUME, "alice", &again, &created, &error));
	g_assert_no_error(error);
	g_assert_false(created);
	g_assert_cmpint(again, ==, unknown);
	g_assert_true(axis_conversion_runs_create_full(fx->runs, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver,
		FALSE, AXIS_CONVERSION_RUN_BY_SIZE, "alice", &again, &created, &error));
	g_assert_no_error(error);
	g_assert_true(created);
	g_assert_cmpstr(Q(fx, "SELECT ordering FROM conversion_run WHERE id = %" G_GINT64_FORMAT, again), ==, "size");

	/* The first disk is the fullest now, and the daemon starts again: the
	 * run of the fullest disk first keeps the order its list was made in. */
	disk_space(fx, volume2, G_GINT64_CONSTANT(2000000000000), G_GINT64_CONSTANT(1500000000000));
	disk_space(fx, fx->volume, G_GINT64_CONSTANT(4000000000000), G_GINT64_CONSTANT(10000000));
	axis_conversion_runs_unref(fx->runs);
	fx->runs = axis_conversion_runs_new(fx->conv);
	start(fx, fullest, AXIS_CONVERSION_TRIAL);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	g_assert_cmpstr(asked_names(fx, fullest), ==, "Glass Orchard (2003).mkv");
	done_at(fx, fullest, 0.4);
	g_assert_cmpstr(asked_names(fx, fullest), ==, "Paper Tide (2004).mkv");
	done_at(fx, fullest, 0.4);
	g_assert_cmpstr(asked_names(fx, fullest), ==, "Copper Road (2002).mkv");
}

/* Five samples of a real result for every quality level of the HEVC software
 * cells of 1080p: the model's own calibration (from the measurement job and
 * every verified conversion) moves its estimates away from its priors. */
static void
calibrate_model(Fixture *fx)
{
	sql(fx, "INSERT INTO estimate_sample (origin, codec, family, quality, part, source_codec, width, height, frame_rate,"
		" source_bitrate, seconds, output_bitrate, revision_id, out_bit_depth, reduce_to_cd)"
		" SELECT 'measured', 'hevc', 'software', q, 'video', 'h264', 1920, 1080, 24, 12000000, 60, 1500000, %"
		G_GINT64_FORMAT ", 10, false FROM generate_series(1, 7) q, generate_series(1, 20) n", fx->space_saver);
}

/*
 * Spec (conversion-runs, Estimates corrected from results): five episodes of
 * one kind (H.264, 1080p, a bitrate high for that size) are converted, each
 * to 70% of its size, far less of a saving than the model said (but more than
 * the profile's minimum).  Meanwhile
 * the model is calibrated from samples, so its estimates are not its priors.
 * A later run's estimate of a movie of that kind is corrected from the five:
 * its uncalibrated middle times their ratio of real size to uncalibrated
 * middle (not the calibrated estimate: the calibration is not counted
 * twice), with the estimator's figure kept beside it; a movie of another
 * kind keeps the model's.  The order follows the corrected figures: by
 * saving the other movie comes first; by size, the larger.
 */
static void
test_estimates_corrected(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *order = NULL;
	gint64 series;
	gint64 first;
	gint64 movies;
	gint64 sizes;
	gint64 copper;
	gint64 paper;
	gint64 expected;
	guint i;

	for (i = 1; i <= 5; i++)
		episode(fx, "Glass Harbour", 1, (gint)i, 14.0 + i);
	movie(fx, "Copper Road (2002)", 12);
	movie(fx, "Paper Tide (2004)", 9);
	settle(fx);
	series = identify_series(fx, "Glass Harbour", "Glass Harbour", 2018);

	/* No result yet: the model's, each with its kind and uncalibrated
	 * figure. */
	first = make_run(fx, AXIS_CONVERSION_RUN_SERIES, NULL, 0, series, fx->space_saver);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND kind = '%d/software/h264/1080p/high' AND prior_mid > 0 AND model_mid IS NULL AND corrected_from IS NULL",
		first, AXIS_ESTIMATE_MODEL_VERSION), ==, 5);
	start(fx, first, AXIS_CONVERSION_TRIAL);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	/* Each settled, and the next asked for, by the step. */
	for (i = 0; i < 5; i++)
		done_at(fx, first, 0.7);
	assert_state(fx, first, "finished");

	calibrate_model(fx);
	movies = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	copper = file_of(fx, fx->movies, "Copper Road (2002)/Copper Road (2002).mkv");
	paper = file_of(fx, fx->movies, "Paper Tide (2004)/Paper Tide (2004).mkv");
	/* Corrected from the five: the uncalibrated middle times their ratio,
	 * within the size now. */
	g_assert_cmpint(N(fx, "SELECT corrected_from FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND file_id = %" G_GINT64_FORMAT, movies, copper), ==, 5);
	expected = N(fx, "SELECT least(round(e.prior_mid * (SELECT sum(x.result_size)::numeric / sum(x.prior_mid)"
		" FROM conversion_run_entry x WHERE x.run_id = %" G_GINT64_FORMAT " AND x.state = 'done')), e.size)::bigint"
		" FROM conversion_run_entry e WHERE e.run_id = %" G_GINT64_FORMAT " AND e.file_id = %" G_GINT64_FORMAT, first,
		movies, copper);
	g_assert_cmpint(ABS(N(fx, "SELECT mid FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT " AND file_id = %"
		G_GINT64_FORMAT, movies, copper) - expected), <=, 1);
	/* The estimator's figure is kept, and it is the calibrated one, not the
	 * priors the correction is measured against. */
	{
		g_autoptr(GArray) estimates = NULL;

		g_assert_true(axis_estimator_estimate_file(fx->estimator, copper, &estimates, &error));
		g_assert_no_error(error);
		for (i = 0; i < estimates->len; i++) {
			const AxisFileEstimate *e = &g_array_index(estimates, AxisFileEstimate, i);

			if (g_strcmp0(e->target.id, "space_saver") != 0)
				continue;
			g_assert_cmpint(N(fx, "SELECT model_mid FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
				" AND file_id = %" G_GINT64_FORMAT, movies, copper), ==, e->result.mid);
		}
	}
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND file_id = %" G_GINT64_FORMAT " AND model_mid <> prior_mid", movies, copper), ==, 1);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND file_id = %" G_GINT64_FORMAT " AND low <= mid AND mid <= high AND high <= size", movies, copper), ==, 1);
	/* Another kind: the model's. */
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND file_id = %" G_GINT64_FORMAT " AND kind = '%d/software/h264/1080p/typical' AND corrected_from IS NULL"
		" AND model_mid IS NULL", movies, paper, AXIS_ESTIMATE_MODEL_VERSION), ==, 1);
	/* The order follows: Copper Road saves much less now. */
	order = entry_order(fx, movies);
	g_assert_cmpstr(order, ==, "Paper Tide (2004).mkv,Copper Road (2002).mkv");
	g_clear_pointer(&order, g_free);
	{
		g_autoptr(AxisConversionRunInfo) info = NULL;

		g_assert_true(axis_conversion_runs_get(fx->runs, movies, &info, &error));
		g_assert_no_error(error);
		g_assert_cmpint(info->corrected, ==, 1);
		g_assert_cmpint(info->order, ==, AXIS_CONVERSION_RUN_BY_SAVING);
	}
	/* The files of the unit say where their estimates came from. */
	{
		g_autoptr(GPtrArray) entries = NULL;
		gboolean more = FALSE;
		const AxisConversionRunEntry *e;

		g_assert_true(axis_conversion_runs_entries(fx->runs, movies, 2, 0, 10, &entries, &more, &error));
		g_assert_no_error(error);
		g_assert_cmpuint(entries->len, ==, 1);
		e = g_ptr_array_index(entries, 0);
		g_assert_cmpint(e->corrected_from, ==, 5);
		g_assert_cmpint(e->model_mid, >, 0);
	}
	/* By size, the larger first, whatever it saves. */
	sizes = make_run_in(fx, AXIS_CONVERSION_RUN_MOVIES, 0, AXIS_CONVERSION_RUN_BY_SIZE);
	order = entry_order(fx, sizes);
	g_assert_cmpstr(order, ==, "Copper Road (2002).mkv,Paper Tide (2004).mkv");
}

/*
 * Spec (conversion-runs, The space on each disk): before the run starts, each
 * disk with its size, used and free space as its last check found it, the
 * files to convert on it and their estimated saving, and the free space when
 * the run is done; while it runs, what was saved, the originals still in the
 * recycle folder and when they go, and what is still to come.  A disk that
 * is away shows no free space.
 */
static void
test_projection(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisConversionProving) proving = NULL;
	g_autoptr(AxisConversionRunProjection) p = NULL;
	g_autoptr(GArray) trials = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autofree gchar *disk2 = NULL;
	const AxisConversionRunVolume *one;
	const AxisConversionRunVolume *two;
	gint64 volume2;
	gint64 movies2;
	gint64 run;
	gint64 copper;
	guint i;

	volume2 = second_disk(fx, &disk2, &movies2);
	movie(fx, "Copper Road (2002)", 24);
	movie(fx, "Lantern Hill (2001)", 12);
	movie_on(fx, disk2, movies2, "Glass Orchard (2003)", 18);
	movie_on(fx, disk2, movies2, "Paper Tide (2004)", 9);
	axis_scan_result_free(axis_test_library_scan_expect(fx->t, movies2, AXIS_SCAN_COMPLETE, AXIS_SCAN_REASON_NONE));
	settle(fx);
	disk_space(fx, fx->volume, G_GINT64_CONSTANT(4000000000000), G_GINT64_CONSTANT(900000000000));
	disk_space(fx, volume2, G_GINT64_CONSTANT(2000000000000), G_GINT64_CONSTANT(100000000000));
	set(fx, AXIS_CONVERSION_SETTING_KEEP_ORIGINAL, "2d");
	set(fx, AXIS_CONVERSION_SETTING_PROVE_TRIALS, "2");

	/* Before it starts. */
	run = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	g_assert_true(axis_conversion_runs_projection(fx->runs, run, &p, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(p->volumes->len, ==, 2);
	one = g_ptr_array_index(p->volumes, 0);
	two = g_ptr_array_index(p->volumes, 1);
	g_assert_cmpstr(one->name, ==, "Disk one");
	g_assert_cmpstr(two->name, ==, "Disk two");
	g_assert_true(one->usable && one->has_space && two->usable && two->has_space);
	g_assert_cmpint(one->total_bytes, ==, G_GINT64_CONSTANT(4000000000000));
	g_assert_cmpint(two->free_bytes, ==, G_GINT64_CONSTANT(100000000000));
	g_assert_cmpint(one->to_come, ==, 2);
	g_assert_cmpint(two->to_come, ==, 2);
	g_assert_cmpint(one->estimate, ==, N(fx, "SELECT sum(size - mid) FROM conversion_run_entry WHERE run_id = %"
		G_GINT64_FORMAT " AND volume_id = %" G_GINT64_FORMAT, run, fx->volume));
	g_assert_cmpint(two->estimate, ==, N(fx, "SELECT sum(size - mid) FROM conversion_run_entry WHERE run_id = %"
		G_GINT64_FORMAT " AND volume_id = %" G_GINT64_FORMAT, run, volume2));
	g_assert_cmpint(one->expected, ==, one->estimate);
	g_assert_cmpint(one->free_after, ==, G_GINT64_CONSTANT(900000000000) + one->estimate);
	g_assert_cmpint(two->free_after, ==, G_GINT64_CONSTANT(100000000000) + two->estimate);
	g_assert_cmpfloat(p->share, ==, 0.0);
	g_assert_cmpint(one->done + one->saved + one->held + one->corrected, ==, 0);
	g_assert_cmpint(p->estimate, ==, one->estimate + two->estimate);
	g_assert_cmpint(p->keep_original_s, ==, 2 * 86400);
	g_clear_pointer(&p, axis_conversion_run_projection_free);

	/* Two trials prove the version, the run replaces from then on, and its
	 * first replacement is done; its original waits in the recycle folder. */
	start(fx, run, AXIS_CONVERSION_TRIAL);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	done_at(fx, run, 0.4);
	done_at(fx, run, 0.4);
	assert_state(fx, run, "paused/prove");
	g_assert_true(axis_conversions_proving(fx->conv, fx->space_saver, &proving, &error));
	for (i = 0; i < proving->trials->len; i++)
		g_array_append_val(trials, ((AxisConversionRecord *)g_ptr_array_index(proving->trials, i))->id);
	g_assert_true(axis_conversions_prove(fx->conv, fx->space_saver, (const gint64 *)trials->data, trials->len, "carol",
		&error));
	g_assert_no_error(error);
	g_assert_true(axis_conversion_runs_replace(fx->runs, run, TRUE, -1, "carol", &error));
	g_assert_no_error(error);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	g_assert_cmpstr(asked_names(fx, run), ==, "Copper Road (2002).mkv");
	copper = asked_conversion(fx, run, "Copper Road (2002).mkv");
	done_at(fx, run, 0.4);
	sql(fx, "UPDATE conversion SET recycle_state = 'kept', recycle_size = src_size, recycle_inode = src_inode,"
		" recycle_path = '.axis-recycle/Copper Road (2002).mkv', recycle_remove_after = now() + interval '2 days'"
		" WHERE id = %" G_GINT64_FORMAT, copper);
	g_assert_true(axis_conversion_runs_pause(fx->runs, run, "alice", &error));
	g_assert_no_error(error);

	g_assert_true(axis_conversion_runs_projection(fx->runs, run, &p, &error));
	g_assert_no_error(error);
	one = g_ptr_array_index(p->volumes, 0);
	two = g_ptr_array_index(p->volumes, 1);
	g_assert_cmpint(one->done, ==, 1);
	g_assert_cmpint(one->saved, ==, N(fx, "SELECT src_size - output_size FROM conversion WHERE id = %" G_GINT64_FORMAT,
		copper));
	g_assert_cmpint(one->held, ==, N(fx, "SELECT src_size FROM conversion WHERE id = %" G_GINT64_FORMAT, copper));
	g_assert_cmpint(one->held_until_us, ==, N(fx, "SELECT (extract(epoch FROM recycle_remove_after) * 1000000)::bigint"
		" FROM conversion WHERE id = %" G_GINT64_FORMAT, copper));
	g_assert_cmpint(one->to_come, ==, 1);
	g_assert_cmpint(two->to_come, ==, 2);
	g_assert_cmpint(two->done + two->saved + two->held, ==, 0);
	g_assert_cmpint(p->saved, ==, one->saved);
	/* Free when done counts the original as removed. */
	g_assert_cmpint(one->free_after, ==, G_GINT64_CONSTANT(900000000000) + one->held + one->expected);
	g_clear_pointer(&p, axis_conversion_run_projection_free);

	/* Disk two away: no free space is shown for it; its files stay to come. */
	sql(fx, "UPDATE volume SET state = 'offline', state_reason = 'path_missing' WHERE id = %" G_GINT64_FORMAT, volume2);
	g_assert_true(axis_conversion_runs_projection(fx->runs, run, &p, &error));
	g_assert_no_error(error);
	two = g_ptr_array_index(p->volumes, 1);
	g_assert_false(two->usable);
	g_assert_cmpint(two->free_after, ==, -1);
	g_assert_cmpint(two->to_come, ==, 2);
	g_clear_pointer(&p, axis_conversion_run_projection_free);

	/* Cancelled: nothing more to come. */
	g_assert_true(axis_conversion_runs_cancel(fx->runs, run, "alice", &error));
	g_assert_no_error(error);
	g_assert_true(axis_conversion_runs_projection(fx->runs, run, &p, &error));
	g_assert_no_error(error);
	g_assert_cmpint(p->to_come, ==, 0);
	g_assert_cmpint(p->saved, >, 0);
}

/*
 * Spec (conversion-runs, Estimates corrected from results): of six files of
 * the version that ran to their end, three saved nothing (two failed, one
 * was not smaller by the minimum saving): the projection takes half of the
 * rest as saving nothing.  A file skipped for its own matter does not count.
 */
static void
test_projection_share(Fixture *fx, gconstpointer data)
{
	static const gchar *const endings[] = { "done", "failed", "done", "failed", "done", "rejected", NULL };
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisConversionRunProjection) p = NULL;
	const AxisConversionRunVolume *one;
	gint64 run;
	guint i;

	for (i = 0; i < 9; i++) {
		g_autofree gchar *title = g_strdup_printf("Quiet Signal %u (20%02u)", i + 1, i + 1);

		movie(fx, title, 10.0 + i);
	}
	settle(fx);
	run = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	start(fx, run, AXIS_CONVERSION_TRIAL);
	/* Each step settles the file that ended and asks for the next. */
	for (i = 0; endings[i] != NULL; i++) {
		gint64 conversion;

		g_assert_cmpuint(step(fx).asked, ==, 1);
		conversion = N(fx, "SELECT conversion_id FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
			" AND state = 'asked'", run);
		end_conversion(fx, conversion, endings[i], g_strcmp0(endings[i], "rejected") == 0 ? 9 : 0, 0.4);
	}
	/* One skipped for its own matter (the source changed): not counted. */
	g_assert_cmpuint(step(fx).asked, ==, 1);
	end_conversion(fx, N(fx, "SELECT conversion_id FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND state = 'asked'", run), "rejected", 2, 0.4);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	g_assert_true(axis_conversion_runs_pause(fx->runs, run, "alice", &error));
	g_assert_no_error(error);

	g_assert_true(axis_conversion_runs_projection(fx->runs, run, &p, &error));
	g_assert_no_error(error);
	g_assert_cmpint(p->settled, ==, 6);
	g_assert_cmpint(p->nothing, ==, 3);
	g_assert_cmpfloat_with_epsilon(p->share, 0.5, 1e-12);
	one = g_ptr_array_index(p->volumes, 0);
	/* What is to come: the one that waits, the one in flight and the three
	 * converted as trials. */
	g_assert_cmpint(one->to_come, ==, 5);
	/* The two that wait or are in flight are estimates; the three trials are
	 * what they saved, for real, and no share comes off them. */
	{
		gint64 rest = N(fx, "SELECT sum(size - mid) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
			" AND state IN ('waiting', 'asked')", run);
		gint64 real = N(fx, "SELECT sum(size - result_size) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
			" AND state = 'done' AND outcome = 'trial'", run);

		g_assert_cmpint(one->known, ==, real);
		g_assert_cmpint(one->estimate, ==, rest + real);
		g_assert_cmpint(one->expected, ==, axis_conversion_run_expected(rest, 0.5) + real);
	}
	g_assert_cmpint(one->expected, <, one->estimate);
}

/* The same as disk_space() with the space a conversion may use apart from
 * the free space: a file system keeps some back for itself. */
static void
disk_space_available(
	Fixture *fx,
	gint64   volume,
	gint64   total,
	gint64   free_bytes,
	gint64   available
){
	sql(fx, "UPDATE volume SET total_bytes = %" G_GINT64_FORMAT ", free_bytes = %" G_GINT64_FORMAT ", available_bytes = %"
		G_GINT64_FORMAT ", space_checked_at = now() WHERE id = %" G_GINT64_FORMAT, total, free_bytes, available, volume);
}

/*
 * Spec (conversion-runs, The order of the list; The space on each disk): the
 * fullest disk is the one with the least space available to a conversion (the
 * figure the free-space check reads), not the least free space: a disk with
 * 600 GB free of which none may be used is fuller than one with 300 GB free
 * and 100 GB available.  "Free now" and "free when done" are that figure.
 */
static void
test_order_available_space(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisConversionRunProjection) p = NULL;
	g_autofree gchar *disk2 = NULL;
	g_autofree gchar *order = NULL;
	const AxisConversionRunVolume *one;
	gint64 volume2;
	gint64 movies2;
	gint64 run;

	volume2 = second_disk(fx, &disk2, &movies2);
	movie(fx, "Copper Road (2002)", 24);
	movie(fx, "Lantern Hill (2001)", 12);
	movie_on(fx, disk2, movies2, "Glass Orchard (2003)", 18);
	movie_on(fx, disk2, movies2, "Paper Tide (2004)", 9);
	axis_scan_result_free(axis_test_library_scan_expect(fx->t, movies2, AXIS_SCAN_COMPLETE, AXIS_SCAN_REASON_NONE));
	settle(fx);
	/* Disk one has more free space but none a conversion may use. */
	disk_space_available(fx, fx->volume, G_GINT64_CONSTANT(14000000000000), G_GINT64_CONSTANT(600000000000), 0);
	disk_space_available(fx, volume2, G_GINT64_CONSTANT(4000000000000), G_GINT64_CONSTANT(300000000000),
		G_GINT64_CONSTANT(100000000000));
	run = make_run_in(fx, AXIS_CONVERSION_RUN_MOVIES, 0, AXIS_CONVERSION_RUN_FULLEST_VOLUME);
	order = entry_order(fx, run);
	g_assert_cmpstr(order, ==, "Copper Road (2002).mkv,Lantern Hill (2001).mkv,Glass Orchard (2003).mkv,"
		"Paper Tide (2004).mkv");

	g_assert_true(axis_conversion_runs_projection(fx->runs, run, &p, &error));
	g_assert_no_error(error);
	one = g_ptr_array_index(p->volumes, 0);
	g_assert_cmpint(one->available_bytes, ==, 0);
	g_assert_cmpint(one->free_bytes, ==, G_GINT64_CONSTANT(600000000000));
	g_assert_cmpint(one->free_after, ==, one->expected);
}

/*
 * Spec (conversion-runs, The space on each disk): a disk with less available
 * than the run's next file on it needs (its high estimate and the free-space
 * floor, the check every conversion passes) is too full to convert on: the
 * space table says so under every order, with the figures; a disk with enough
 * does not.  Which files are converted does not change.
 */
static void
test_space_blocked(Fixture *fx, gconstpointer data)
{
	static const AxisConversionRunOrder orders[] = {
		AXIS_CONVERSION_RUN_FULLEST_VOLUME, AXIS_CONVERSION_RUN_BY_SAVING, AXIS_CONVERSION_RUN_BY_SIZE
	};
	g_autoptr(GError) error = NULL;
	g_autofree gchar *disk2 = NULL;
	gint64 volume2;
	gint64 movies2;
	guint i;

	volume2 = second_disk(fx, &disk2, &movies2);
	movie(fx, "Copper Road (2002)", 24);
	movie(fx, "Lantern Hill (2001)", 12);
	movie_on(fx, disk2, movies2, "Glass Orchard (2003)", 18);
	movie_on(fx, disk2, movies2, "Paper Tide (2004)", 9);
	axis_scan_result_free(axis_test_library_scan_expect(fx->t, movies2, AXIS_SCAN_COMPLETE, AXIS_SCAN_REASON_NONE));
	settle(fx);
	/* The floor is 5% of a 4 TB disk, 200 GB (more than 10 GiB): disk one
	 * has 100 GB. */
	set(fx, AXIS_CONVERSION_SETTING_MIN_FREE, "10GiB");
	set(fx, AXIS_CONVERSION_SETTING_MIN_FREE_PERCENT, "5");
	disk_space(fx, fx->volume, G_GINT64_CONSTANT(4000000000000), G_GINT64_CONSTANT(100000000000));
	disk_space(fx, volume2, G_GINT64_CONSTANT(2000000000000), G_GINT64_CONSTANT(1500000000000));

	for (i = 0; i < G_N_ELEMENTS(orders); i++) {
		g_autoptr(AxisConversionRunProjection) p = NULL;
		const AxisConversionRunVolume *one;
		const AxisConversionRunVolume *two;
		gint64 run = make_run_in(fx, AXIS_CONVERSION_RUN_MOVIES, 0, orders[i]);
		gint64 high = N(fx, "SELECT high FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT " AND volume_id = %"
			G_GINT64_FORMAT " AND state = 'waiting' ORDER BY position LIMIT 1", run, fx->volume);

		g_assert_true(axis_conversion_runs_projection(fx->runs, run, &p, &error));
		g_assert_no_error(error);
		one = g_ptr_array_index(p->volumes, 0);
		two = g_ptr_array_index(p->volumes, 1);
		g_assert_true(one->blocked);
		g_assert_cmpint(one->need_next, ==, high + G_GINT64_CONSTANT(200000000000));
		/* 5% of 4000000000000 bytes; the 10 GiB is less. */
		g_assert_false(two->blocked);
		g_assert_cmpint(two->need_next, >, 0);
		/* The files are what they were: nothing is left out for it. */
		g_assert_cmpint(one->to_come + two->to_come, ==, 4);
		/* The next run of this selection is a new one: cancel this. */
		g_assert_true(axis_conversion_runs_cancel(fx->runs, run, "alice", &error));
		g_assert_no_error(error);
	}
	/* The free-space floor lowered: it is not blocked now. */
	set(fx, AXIS_CONVERSION_SETTING_MIN_FREE_PERCENT, "0");
	set(fx, AXIS_CONVERSION_SETTING_MIN_FREE, "1MiB");
	{
		g_autoptr(AxisConversionRunProjection) p = NULL;
		gint64 run = make_run_in(fx, AXIS_CONVERSION_RUN_MOVIES, 0, AXIS_CONVERSION_RUN_BY_SAVING);

		g_assert_true(axis_conversion_runs_projection(fx->runs, run, &p, &error));
		g_assert_no_error(error);
		g_assert_false(((AxisConversionRunVolume *)g_ptr_array_index(p->volumes, 0))->blocked);
	}
}

/*
 * Spec (conversion-runs, Estimates corrected from results): a trial that is
 * done is counted at its real saving, not at the estimate less the share of
 * files expected to save nothing; and its result stays a result (for the
 * correction and the share) when the run is switched to replacing, which asks
 * for the file again.
 */
static void
test_projection_trials(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisConversionProving) proving = NULL;
	g_autoptr(AxisConversionRunProjection) p = NULL;
	g_autoptr(AxisConversionRunProjection) after = NULL;
	g_autoptr(GArray) trials = g_array_new(FALSE, FALSE, sizeof(gint64));
	const AxisConversionRunVolume *one;
	gint64 run;
	gint64 real;
	gint64 rest;
	guint i;

	for (i = 0; i < 7; i++) {
		g_autofree gchar *title = g_strdup_printf("Quiet Signal %u (20%02u)", i + 1, i + 1);

		movie(fx, title, 10.0 + i);
	}
	settle(fx);
	set(fx, AXIS_CONVERSION_SETTING_PROVE_TRIALS, "2");
	run = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	start(fx, run, AXIS_CONVERSION_TRIAL);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	done_at(fx, run, 0.4);
	done_at(fx, run, 0.4);
	assert_state(fx, run, "paused/prove");
	/* Three more files ended as failures: five settled, three saved nothing. */
	sql(fx, "UPDATE conversion_run_entry SET state = 'failed', reason_code = 'convert', settled_at = now()"
		" WHERE id IN (SELECT id FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT " AND state = 'waiting'"
		" ORDER BY position LIMIT 3)", run);

	g_assert_true(axis_conversion_runs_projection(fx->runs, run, &p, &error));
	g_assert_no_error(error);
	g_assert_cmpint(p->settled, ==, 5);
	g_assert_cmpint(p->nothing, ==, 3);
	g_assert_cmpfloat_with_epsilon(p->share, 0.6, 1e-12);
	one = g_ptr_array_index(p->volumes, 0);
	real = N(fx, "SELECT sum(size - result_size) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND state = 'done' AND outcome = 'trial'", run);
	rest = N(fx, "SELECT sum(size - mid) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND state IN ('waiting', 'asked')", run);
	g_assert_cmpint(real, >, 0);
	/* The trials' real saving, whole; the share off the others only. */
	g_assert_cmpint(one->known, ==, real);
	g_assert_cmpint(one->estimate, ==, rest + real);
	g_assert_cmpint(one->expected, ==, axis_conversion_run_expected(rest, p->share) + real);
	g_assert_cmpint(p->results, ==, 2);

	/* The switch to replacing asks for the two files again: their results
	 * stay results, and their saving stays known. */
	g_assert_true(axis_conversions_proving(fx->conv, fx->space_saver, &proving, &error));
	for (i = 0; i < proving->trials->len; i++)
		g_array_append_val(trials, ((AxisConversionRecord *)g_ptr_array_index(proving->trials, i))->id);
	g_assert_true(axis_conversions_prove(fx->conv, fx->space_saver, (const gint64 *)trials->data, trials->len, "carol",
		&error));
	g_assert_no_error(error);
	g_assert_true(axis_conversion_runs_replace(fx->runs, run, TRUE, -1, "carol", &error));
	g_assert_no_error(error);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND state = 'waiting' AND trial_id IS NOT NULL AND trial_size IS NOT NULL AND result_size IS NULL", run),
		==, 2);
	g_assert_true(axis_conversion_runs_projection(fx->runs, run, &after, &error));
	g_assert_no_error(error);
	g_assert_cmpint(after->results, ==, 2);
	g_assert_cmpint(after->settled, ==, 5);
	g_assert_cmpint(after->nothing, ==, 3);
	one = g_ptr_array_index(after->volumes, 0);
	g_assert_cmpint(one->known, ==, real);
	g_assert_cmpint(one->expected, ==, axis_conversion_run_expected(rest, after->share) + real);
}

/*
 * Spec (conversion-runs, Estimates corrected from results): the results and
 * the share count the same files, each once, by its latest outcome: a file
 * that failed in a run and was converted in a later one is one file that
 * converted, whether or not its file row is still there.
 */
static void
test_projection_counts_files(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisConversionRunProjection) p = NULL;
	gint64 first;
	gint64 second;
	guint i;

	for (i = 0; i < 3; i++) {
		g_autofree gchar *title = g_strdup_printf("Quiet Signal %u (20%02u)", i + 1, i + 1);

		movie(fx, title, 10.0 + i);
	}
	settle(fx);
	first = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	sql(fx, "UPDATE conversion_run_entry SET state = 'failed', reason_code = 'convert',"
		" settled_at = now() - interval '1 hour' WHERE run_id = %" G_GINT64_FORMAT " AND position = 1", first);
	g_assert_true(axis_conversion_runs_cancel(fx->runs, first, "alice", &error));
	g_assert_no_error(error);

	second = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	g_assert_cmpint(second, !=, first);
	start(fx, second, AXIS_CONVERSION_TRIAL);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	done_at(fx, second, 0.4);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry a JOIN conversion_run_entry b ON b.file_id = a.file_id"
		" WHERE a.run_id = %" G_GINT64_FORMAT " AND a.state = 'failed' AND b.run_id = %" G_GINT64_FORMAT
		" AND b.state = 'done'", first, second), ==, 1);

	g_assert_true(axis_conversion_runs_projection(fx->runs, second, &p, &error));
	g_assert_no_error(error);
	g_assert_cmpint(p->results, ==, 1);
	g_assert_cmpint(p->settled, ==, 1);
	g_assert_cmpint(p->nothing, ==, 0);
	g_clear_pointer(&p, axis_conversion_run_projection_free);

	/* The file row gone (its id is NULL in both entries): still one file. */
	sql(fx, "UPDATE conversion_run_entry SET file_id = NULL WHERE run_id IN (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT
		") AND state IN ('failed', 'done')", first, second);
	g_assert_true(axis_conversion_runs_projection(fx->runs, second, &p, &error));
	g_assert_no_error(error);
	g_assert_cmpint(p->results, ==, 1);
	g_assert_cmpint(p->settled, ==, 1);
	g_assert_cmpint(p->nothing, ==, 0);
}

/* Five episodes of one kind converted to @ratio of their size with the
 * profile as listed, then two movies listed: the returns are the second
 * run's id. */
static gint64
corrected_movies(
	Fixture *fx,
	gdouble  ratio,
	gint64  *series_run
){
	gint64 series;
	gint64 first;
	guint i;

	for (i = 1; i <= 5; i++)
		episode(fx, "Glass Harbour", 1, (gint)i, 14.0 + i);
	movie(fx, "Copper Road (2002)", 12);
	movie(fx, "Paper Tide (2004)", 9);
	settle(fx);
	series = identify_series(fx, "Glass Harbour", "Glass Harbour", 2018);
	first = make_run(fx, AXIS_CONVERSION_RUN_SERIES, NULL, 0, series, fx->space_saver);
	start(fx, first, AXIS_CONVERSION_TRIAL);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	for (i = 0; i < 5; i++)
		done_at(fx, first, ratio);
	assert_state(fx, first, "finished");
	if (series_run != NULL)
		*series_run = first;
	return make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
}

/*
 * Spec (conversion-runs, Estimates corrected from results): a file whose
 * corrected estimate saves less than the profile's minimum is left out of the
 * list as a file that would not shrink enough, as one is on the model's
 * figure.  Five episodes converted to 95% of their size: the movie of that
 * kind is left out with that reason; the movie of another kind is listed.
 */
static void
test_estimates_corrected_not_worth(Fixture *fx, gconstpointer data)
{
	gint64 movies = corrected_movies(fx, 0.95, NULL);

	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT, movies), ==, 1);
	g_assert_cmpstr(Q(fx, "SELECT regexp_replace(rel_path, '^.*/', '') FROM conversion_run_entry WHERE run_id = %"
		G_GINT64_FORMAT, movies), ==, "Paper Tide (2004).mkv");
	g_assert_cmpint(reason_count(fx, movies, "would_not_shrink"), ==, 1);
}

/*
 * Spec (conversion-runs, Estimates corrected from results): results are
 * measured against the priors of the encoder the estimate assumes, so results
 * of one encoder family correct no estimate made for another.  Five episodes
 * converted with the software estimate: a list made for NVENC is the model's;
 * made for the software encoder again, it is corrected.
 */
static void
test_estimates_encoder_family(Fixture *fx, gconstpointer data)
{
	gint64 series_run = 0;
	gint64 movies = corrected_movies(fx, 0.7, &series_run);
	gint64 nvenc;
	gint64 again;

	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND corrected_from = 5 AND kind LIKE '%%/software/%%'", movies), ==, 1);
	g_assert_true(axis_conversion_runs_cancel(fx->runs, movies, "alice", NULL));
	set(fx, AXIS_ESTIMATE_SETTING_ENCODER, "nvenc");
	nvenc = make_run_in(fx, AXIS_CONVERSION_RUN_MOVIES, 0, AXIS_CONVERSION_RUN_BY_SAVING);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND kind LIKE '%%/nvenc/%%'", nvenc), ==, 2);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND corrected_from IS NOT NULL", nvenc), ==, 0);
	g_assert_true(axis_conversion_runs_cancel(fx->runs, nvenc, "alice", NULL));
	set(fx, AXIS_ESTIMATE_SETTING_ENCODER, "software");
	again = make_run_in(fx, AXIS_CONVERSION_RUN_MOVIES, 0, AXIS_CONVERSION_RUN_BY_SAVING);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND corrected_from = 5", again), ==, 1);
}

/* ── Not smaller (not-smaller-not-failed) ───────────────────────── */

/*
 * The worker "garage" takes @conversion, as claim_and_encode() does, and
 * reports that its encode was stopped because its output would not have
 * been smaller, with @read and @written (fractions of the file's size).
 * The daemon's own handling of the report, in its transaction, committed
 * when it took it; its answer.
 */
static gboolean
claim_and_report(
	Fixture  *fx,
	gint64    conversion,
	gdouble   read,
	gdouble   written,
	GError  **out
){
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisConvertWork) work = NULL;
	g_autofree gchar *machine = axis_worker_machine("garage");
	g_autofree gchar *why_not = NULL;
	AxisJobClaim claim;
	AxisConvertResult result;
	AxisDbConn *conn;
	gboolean permanent = FALSE;
	gboolean taken;

	memset(&claim, 0, sizeof(claim));
	claim.id = N(fx, "SELECT job_id FROM conversion WHERE id = %" G_GINT64_FORMAT, conversion);
	claim.attempt = 1;
	g_assert_cmpint(claim.id, >, 0);
	conn = axis_db_pool_acquire(fx->t->pool, &error);
	g_assert_no_error(error);
	if (!axis_conversions_describe(fx->conv, conn, &claim, "garage", machine, &work, &why_not, &permanent, &error))
		g_error("the claim of conversion %" G_GINT64_FORMAT ": %s", conversion, error->message);
	if (work == NULL)
		g_error("the claim of conversion %" G_GINT64_FORMAT " was refused: %s", conversion, why_not);
	memset(&result, 0, sizeof(result));
	result.output = work->output;
	result.not_smaller = TRUE;
	result.size = (gint64)((gdouble)work->size * written);
	result.read = (gint64)((gdouble)work->size * read);
	g_assert_true(axis_db_conn_begin(conn, &error));
	taken = axis_conversions_encoded(fx->conv, conn, claim.id, &result, "garage", out);
	if (taken)
		g_assert_true(axis_db_conn_commit(conn, &error));
	else
		g_assert_true(axis_db_conn_rollback(conn, &error));
	g_assert_no_error(error);
	axis_db_pool_release(fx->t->pool, conn);
	return taken;
}

/* The same, stopped at the file's size with @share of it read. */
static void
claim_and_stop(
	Fixture *fx,
	gint64   conversion,
	gdouble  share
){
	g_autoptr(GError) error = NULL;

	if (!claim_and_report(fx, conversion, share, 1.0, &error))
		g_error("the encode of conversion %" G_GINT64_FORMAT ": %s", conversion, error->message);
	g_assert_cmpstr(Q(fx, "SELECT state || ' ' || failed_check FROM conversion WHERE id = %" G_GINT64_FORMAT,
		conversion), ==, "rejected 9");
}

/*
 * Spec (worker-protocol): The result of an encode that would not have been
 * smaller.  The daemon does not take figures that do not hold: more written
 * than the file's size (the limit), or more read than written.  Refused as
 * malformed, the conversion is as it was; figures that hold are taken.
 */
static void
test_not_smaller_figures(Fixture *fx, gconstpointer data)
{
	static const struct { gdouble read; gdouble written; } wrong[] = {
		{ 0.6, 1.1 },	/* more than the file */
		{ 0.6, 0.5 },	/* more read than written */
	};
	gint64 run;
	gint64 conversion;
	guint i;

	movie(fx, "Lantern Hill (2001)", 12);
	settle(fx);
	run = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	start(fx, run, AXIS_CONVERSION_TRIAL);
	step(fx);
	conversion = asked_conversion(fx, run, "Lantern Hill (2001).mkv");
	for (i = 0; i < G_N_ELEMENTS(wrong); i++) {
		g_autoptr(GError) error = NULL;

		if (claim_and_report(fx, conversion, wrong[i].read, wrong[i].written, &error))
			g_error("the figures %.2f read, %.2f written were taken", wrong[i].read, wrong[i].written);
		g_assert_error(error, AXIS_JOB_ERROR, AXIS_JOB_ERROR_INVALID);
		g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion WHERE id = %" G_GINT64_FORMAT
			" AND not_smaller_read IS NULL AND state <> 'rejected'", conversion), ==, 1);
	}
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_memory"), ==, 0);
	{
		g_autoptr(GError) error = NULL;

		g_assert_true(claim_and_report(fx, conversion, 0.5, 1.0, &error));
		g_assert_no_error(error);
	}
	g_assert_nonnull(strstr(Q(fx, "SELECT result_text FROM conversion WHERE id = %" G_GINT64_FORMAT, conversion),
		"Its encode was stopped when its output reached the size of the file"));
	g_assert_nonnull(strstr(Q(fx, "SELECT result_text FROM conversion WHERE id = %" G_GINT64_FORMAT, conversion),
		"with 50% of the file read"));
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_memory WHERE reason = 'not_smaller'"), ==, 1);
}

/* The one reason code (and the skip's text) of @run's entry named @name. */
static const gchar *
entry_state(
	Fixture     *fx,
	gint64       run,
	const gchar *name
){
	return Q(fx, "SELECT state || coalesce(' ' || reason_code, '') FROM conversion_run_entry WHERE run_id = %"
		G_GINT64_FORMAT " AND rel_path LIKE '%%/%s'", run, name);
}

/* The skips of @run by reason, as "code:files:bytes" joined by commas. */
static gchar *
skips_of(
	Fixture *fx,
	gint64   run
){
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) skips = NULL;
	GString *text = g_string_new(NULL);
	guint i;

	g_assert_true(axis_conversion_runs_skips(fx->runs, run, &skips, &error));
	g_assert_no_error(error);
	for (i = 0; i < skips->len; i++) {
		const AxisConversionRunReason *r = g_ptr_array_index(skips, i);

		g_string_append_printf(text, "%s%s:%" G_GINT64_FORMAT ":%" G_GINT64_FORMAT, i > 0 ? "," : "", r->reason,
			r->files, r->bytes);
	}
	return g_string_free(text, FALSE);
}

/*
 * Spec (conversion-runs): A file that would not have been smaller is
 * skipped.  Four movies in a row whose encodes were stopped because their
 * output would not have been smaller: each is skipped with a reason of its
 * own and the conversion's words, its result the file's own size, counted
 * in neither row, and the run goes on; the run's skips by reason count them
 * and their size, and list them.  Real failures in a row still pause it
 * (convert.run_failures).  A new list with the version leaves the four out
 * as remembered, saying so.
 */
static void
test_not_smaller_skipped(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) listed = NULL;
	g_autofree gchar *skips = NULL;
	g_autofree gchar *expected = NULL;
	gboolean more = TRUE;
	gint64 run;
	gint64 other;
	guint i;

	movie(fx, "Lantern Hill (2001)", 12);
	movie(fx, "Copper Road (2002)", 24);
	movie(fx, "Glass Orchard (2003)", 18);
	movie(fx, "Paper Tide (2004)", 9);
	movie(fx, "Amber Coast (2005)", 10);
	movie(fx, "Night Ferry (2006)", 14);
	movie(fx, "Rain Hollow (2007)", 16);
	settle(fx);
	run = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	start(fx, run, AXIS_CONVERSION_TRIAL);
	for (i = 0; i < 4; i++) {
		gint64 conversion;

		step(fx);
		conversion = N(fx, "SELECT conversion_id FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
			" AND state = 'asked'", run);
		claim_and_stop(fx, conversion, 0.6);
	}
	g_assert_cmpuint(step(fx).asked, ==, 1);
	assert_state(fx, run, "running");
	g_assert_cmpint(N(fx, "SELECT failed_in_row + refused_in_row FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run),
		==, 0);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND state = 'skipped' AND reason_code = 'not_smaller' AND result_size = size"
		" AND reason_text LIKE 'Not converted: the result would not have been smaller than the file.%%'", run), ==, 4);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_memory WHERE reason = 'not_smaller' AND revision_id = %"
		G_GINT64_FORMAT, fx->space_saver), ==, 4);
	/* The run's report: the reason, its files and their size, and the list
	 * of them. */
	skips = skips_of(fx, run);
	expected = g_strdup_printf("not_smaller:4:%" G_GINT64_FORMAT, N(fx, "SELECT sum(size) FROM conversion_run_entry"
		" WHERE run_id = %" G_GINT64_FORMAT " AND reason_code = 'not_smaller'", run));
	g_assert_cmpstr(skips, ==, expected);
	g_assert_true(axis_conversion_runs_skipped(fx->runs, run, "not_smaller", 0, 10, &listed, &more, NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(listed->len, ==, 4);
	g_assert_false(more);

	/* Real failures in a row still pause it. */
	for (i = 0; i < 3; i++) {
		end_asked(fx, run, "failed", 0);
		step(fx);
	}
	assert_state(fx, run, "paused/failures");
	g_assert_nonnull(strstr(Q(fx, "SELECT pause_text FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run),
		"3 files in a row failed or were rejected"));

	/* Not listed again with the version. */
	g_assert_true(axis_conversion_runs_cancel(fx->runs, run, "alice", &error));
	g_assert_no_error(error);
	other = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	g_assert_cmpint(reason_count(fx, other, "not_smaller"), ==, 4);
	g_assert_cmpstr(axis_conversion_run_reason_label("not_smaller"), ==, "Would not have been smaller with this version");
}

/*
 * Spec (conversion-runs): Files alike are skipped.  Episodes of one season
 * of the same kind of picture: after the first stopped as not smaller,
 * nothing more is skipped (one result is not enough); after the second, the
 * waiting episodes of that season at about their bitrate or lower are
 * skipped, saying the evidence and keeping the conversions it was (the
 * newest first, as the run's page of skipped files lists them), and are not
 * remembered (a single conversion of one is asked for as any); one of a
 * clearly higher bitrate is asked for, and so is an episode of another
 * season.  Counted in neither row.
 */
static void
test_not_smaller_alike(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) listed = NULL;
	g_autoptr(GPtrArray) evidence = NULL;
	g_autofree gchar *skips = NULL;
	g_autofree gchar *expected = NULL;
	const gchar *text;
	gboolean more = TRUE;
	gint64 first;
	gint64 second;
	gint64 series;
	gint64 single = 0;
	gint64 run;
	guint i;

	episode(fx, "Glass Harbour", 1, 1, 14.0);
	episode(fx, "Glass Harbour", 1, 2, 14.2);
	episode(fx, "Glass Harbour", 1, 3, 14.6);
	episode(fx, "Glass Harbour", 1, 4, 16.0);
	episode(fx, "Glass Harbour", 1, 5, 13.0);
	episode(fx, "Glass Harbour", 2, 1, 14.0);
	settle(fx);
	series = identify_series(fx, "Glass Harbour", "Glass Harbour", 2018);
	run = make_run(fx, AXIS_CONVERSION_RUN_SERIES, NULL, 0, series, fx->space_saver);
	/* One kind for all. */
	g_assert_cmpint(N(fx, "SELECT count(DISTINCT kind) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT,
		run), ==, 1);
	start(fx, run, AXIS_CONVERSION_TRIAL);
	step(fx);
	g_assert_cmpstr(asked_names(fx, run), ==, "Glass Harbour - S01E01.mkv");
	first = asked_conversion(fx, run, "S01E01.mkv");
	claim_and_stop(fx, first, 0.5);
	/* One result: nothing skipped for it. */
	g_assert_cmpuint(step(fx).skipped, ==, 0);
	g_assert_cmpstr(asked_names(fx, run), ==, "Glass Harbour - S01E02.mkv");
	g_assert_cmpstr(entry_state(fx, run, "Glass Harbour - S01E03.mkv"), ==, "waiting");
	second = asked_conversion(fx, run, "S01E02.mkv");
	claim_and_stop(fx, second, 0.5);
	/* Two: the episodes of the season at about their bitrate or lower. */
	g_assert_cmpuint(step(fx).skipped, ==, 2);
	g_assert_cmpstr(entry_state(fx, run, "Glass Harbour - S01E01.mkv"), ==, "skipped not_smaller");
	g_assert_cmpstr(entry_state(fx, run, "Glass Harbour - S01E03.mkv"), ==, "skipped alike_not_smaller");
	g_assert_cmpstr(entry_state(fx, run, "Glass Harbour - S01E05.mkv"), ==, "skipped alike_not_smaller");
	/* A higher bitrate: more to give, asked for; another season waits. */
	g_assert_cmpstr(asked_names(fx, run), ==, "Glass Harbour - S01E04.mkv");
	g_assert_cmpstr(entry_state(fx, run, "Glass Harbour - S02E01.mkv"), ==, "waiting");
	text = Q(fx, "SELECT reason_text FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND rel_path LIKE '%%S01E03.mkv'", run);
	g_assert_nonnull(strstr(text, "Skipped: 2 files of this season with the same kind of picture"));
	g_assert_nonnull(strstr(text, "(the last, Glass Harbour - S01E02.mkv)"));
	g_assert_nonnull(strstr(text, "To try it anyway, convert it from its page."));
	g_assert_cmpint(N(fx, "SELECT failed_in_row + refused_in_row FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run),
		==, 0);
	/* The conversions it was skipped on, the newest first. */
	expected = g_strdup_printf("{%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT "}", second, first);
	g_assert_cmpstr(Q(fx, "SELECT string_agg(DISTINCT alike_of::text, ' ') FROM conversion_run_entry WHERE run_id = %"
		G_GINT64_FORMAT " AND reason_code = 'alike_not_smaller'", run), ==, expected);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE alike_of IS NOT NULL"
		" AND reason_code IS DISTINCT FROM 'alike_not_smaller'"), ==, 0);
	g_assert_true(axis_conversion_runs_skipped(fx->runs, run, "alike_not_smaller", 0, 10, &listed, &more, &evidence,
		&error));
	g_assert_no_error(error);
	g_assert_cmpuint(listed->len, ==, 2);
	g_assert_cmpuint(evidence->len, ==, 4);
	for (i = 0; i < evidence->len; i++) {
		const AxisConversionRunEvidence *ev = g_ptr_array_index(evidence, i);
		const AxisConversionRunEntry *e = g_ptr_array_index(listed, i / 2);

		g_assert_cmpint(ev->entry_id, ==, e->id);
		g_assert_cmpint(ev->conversion_id, ==, i % 2 == 0 ? second : first);
		g_assert_cmpstr(ev->name, ==, i % 2 == 0 ? "Glass Harbour/Season 01/Glass Harbour - S01E02.mkv" :
			"Glass Harbour/Season 01/Glass Harbour - S01E01.mkv");
	}
	skips = skips_of(fx, run);
	g_assert_nonnull(strstr(skips, "alike_not_smaller:2:"));
	g_assert_nonnull(strstr(skips, "not_smaller:2:"));
	/* Not remembered: asked for on its own, it is converted. */
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_memory WHERE file_id = %" G_GINT64_FORMAT,
		file_of(fx, fx->tv, "Glass Harbour/Season 01/Glass Harbour - S01E03.mkv")), ==, 0);
	g_assert_true(axis_conversions_request(fx->conv, file_of(fx, fx->tv,
		"Glass Harbour/Season 01/Glass Harbour - S01E03.mkv"), fx->space_saver, AXIS_CONVERSION_TRIAL, TRUE, "alice",
		&single, &error));
	g_assert_no_error(error);
	g_assert_cmpint(single, >, 0);
}

/*
 * Spec (conversion-runs, Estimates corrected from results): a file that
 * would not have been smaller is a result of its kind at its own size (a
 * ratio of at least 1 to its estimate).  Five movies of one kind stopped
 * so: a later list leaves them out as remembered, and leaves a new movie of
 * that kind out as one that would not shrink enough, while a movie of
 * another kind is listed.
 */
static void
test_not_smaller_corrects(Fixture *fx, gconstpointer data)
{
	gint64 first;
	gint64 later;
	guint i;

	for (i = 1; i <= 5; i++) {
		g_autofree gchar *title = g_strdup_printf("Shelf Film %02u (2001)", i);

		movie(fx, title, 14.0 + i);
	}
	settle(fx);
	first = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	start(fx, first, AXIS_CONVERSION_TRIAL);
	for (i = 0; i < 5; i++) {
		step(fx);
		claim_and_stop(fx, N(fx, "SELECT conversion_id FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
			" AND state = 'asked'", first), 0.6);
	}
	step(fx);
	assert_state(fx, first, "finished");
	movie(fx, "Copper Road (2002)", 12);
	movie(fx, "Paper Tide (2004)", 9);
	settle(fx);
	later = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	g_assert_cmpint(reason_count(fx, later, "not_smaller"), ==, 5);
	g_assert_cmpint(reason_count(fx, later, "would_not_shrink"), ==, 1);
	g_assert_cmpstr(Q(fx, "SELECT string_agg(regexp_replace(rel_path, '^.*/', ''), ',') FROM conversion_run_entry"
		" WHERE run_id = %" G_GINT64_FORMAT, later), ==, "Paper Tide (2004).mkv");
}

/* ── Standing runs (standing-conversion-runs) ───────────────────── */

static void
prove(Fixture *fx)
{
	if (N(fx, "SELECT count(*) FROM conversion_profile_proof WHERE revision_id = %" G_GINT64_FORMAT, fx->space_saver) == 0)
		sql(fx, "INSERT INTO conversion_profile_proof (revision_id, method) VALUES (%" G_GINT64_FORMAT ", 'canary')",
			fx->space_saver);
}

static gint64
plan_standing(
	Fixture                *fx,
	AxisConversionRunScope  scope,
	const gint64           *roots,
	guint                   n_roots,
	gint64                  title,
	gboolean                convert_kept,
	GError                **error
){
	gint64 id = 0;
	gboolean created = FALSE;

	if (!axis_conversion_runs_plan(fx->runs, scope, roots, n_roots, title, fx->space_saver, convert_kept,
	        AXIS_CONVERSION_RUN_BY_SAVING, TRUE, "alice", &id, &created, error))
		return 0;
	g_assert_true(created);
	return id;
}

/* A standing run planned and listed, ready to start. */
static gint64
make_standing(
	Fixture                *fx,
	AxisConversionRunScope  scope,
	gint64                  title,
	gboolean                convert_kept
){
	g_autoptr(GError) error = NULL;
	gint64 id = plan_standing(fx, scope, NULL, 0, title, convert_kept, &error);

	g_assert_no_error(error);
	g_assert_cmpint(id, >, 0);
	g_assert_true(axis_conversion_runs_build_list(fx->runs, id, NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(Q(fx, "SELECT state || ' ' || standing FROM conversion_run WHERE id = %" G_GINT64_FORMAT, id), ==,
		"ready true");
	return id;
}

static AxisConversionRunPickupReport
pick_up(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	AxisConversionRunPickupReport report;

	g_assert_true(axis_conversion_runs_pick_up(fx->runs, &report, &error));
	g_assert_no_error(error);
	return report;
}

/* The run asks for its files one at a time and each is done, until it
 * waits for new files. */
static void
work_through(
	Fixture *fx,
	gint64   run
){
	guint i;

	for (i = 0; i < 30; i++) {
		step(fx);
		if (N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT " AND state = 'asked'",
		        run) == 0)
			break;
		end_asked(fx, run, "done", 0);
	}
	assert_state(fx, run, "idle");
}

/* The file as found (or imported) @hours ago. */
static void
arrived(
	Fixture *fx,
	gint64   file,
	gint     hours
){
	sql(fx, "UPDATE library_file SET created_at = now() - %d * interval '1 hour', content_changed_at = now() - %d"
		" * interval '1 hour' WHERE id = %" G_GINT64_FORMAT, hours, hours, file);
}

/* A made-up movie title with a movie of it, its id. */
static gint64
movie_title(
	Fixture     *fx,
	const gchar *title,
	gint         year
){
	sql(fx, "INSERT INTO meta_title (kind, title, year, provider, provider_id) VALUES ('film', '%s', %d, 'fixture',"
		" 'standing-%d')", title, year, year);
	sql(fx, "INSERT INTO movie (title_id, quality_profile_id) SELECT t.id, (SELECT min(id) FROM quality_profile)"
		" FROM meta_title t WHERE t.provider_id = 'standing-%d'", year);
	return N(fx, "SELECT m.id FROM movie m JOIN meta_title t ON t.id = m.title_id WHERE t.provider_id = 'standing-%d'",
		year);
}

/* An import of @label in @state, its id. */
static gint64
import_row(
	Fixture     *fx,
	const gchar *label,
	const gchar *state
){
	gboolean ended = g_strcmp0(state, "imported") == 0 || g_strcmp0(state, "dismissed") == 0 ||
		g_strcmp0(state, "partial") == 0;

	sql(fx, "INSERT INTO import (module, source_path, title_label, state, finished_at) VALUES ('movies', 'downloads/%s',"
		" '%s', '%s', %s)", label, label, state, ended ? "now()" : "NULL");
	return N(fx, "SELECT max(id) FROM import");
}

/*
 * Spec (conversion-runs): A standing run takes the files that arrive later;
 * New files settle first.  A standing run done with its list waits for new
 * files instead of finishing, and asks a worker for nothing.  A movie found
 * after it started is not taken within its quiet period (the run says that
 * one waits, and until when); once the period is over it is decided like the
 * list's files, takes the place after every file there is, the run goes on
 * and converts it, and waits again.  A file is taken once.
 */
static void
test_standing_quiet(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisConversionRunInfo) info = NULL;
	AxisConversionRunPickupReport report;
	gint64 conversions;
	gint64 ferry;
	gint64 run;

	four_movies(fx);
	prove(fx);
	run = make_standing(fx, AXIS_CONVERSION_RUN_MOVIES, 0, FALSE);
	start(fx, run, AXIS_CONVERSION_REPLACE);
	work_through(fx, run);
	conversions = N(fx, "SELECT count(*) FROM conversion");
	g_assert_cmpint(conversions, ==, 4);
	/* Nothing new: it looks, and adds nothing; it asks for nothing. */
	report = pick_up(fx);
	g_assert_cmpuint(report.runs, ==, 1);
	g_assert_cmpuint(report.added, ==, 0);
	step(fx);
	assert_state(fx, run, "idle");
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run WHERE id = %" G_GINT64_FORMAT " AND looked_at IS NOT NULL",
		run), ==, 1);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion"), ==, conversions);

	/* A movie arrives: within its quiet period it waits, and is neither
	 * listed nor left out. */
	movie(fx, "Night Ferry (2005)", 20);
	settle(fx);
	ferry = file_of(fx, fx->movies, "Night Ferry (2005)/Night Ferry (2005).mkv");
	report = pick_up(fx);
	g_assert_cmpuint(report.added, ==, 0);
	g_assert_cmpuint(report.quiet, ==, 1);
	g_assert_cmpuint(report.held, ==, 0);
	g_assert_cmpstr(Q(fx, "SELECT looked_added || ' ' || looked_quiet || ' ' || looked_held || ' '"
		" || (quiet_until > now() + interval '47 hours') FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==,
		"0 1 0 true");
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT " AND file_id = %"
		G_GINT64_FORMAT, run, ferry), ==, 0);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_excluded WHERE run_id = %" G_GINT64_FORMAT
		" AND file_id = %" G_GINT64_FORMAT, run, ferry), ==, 0);
	step(fx);
	assert_state(fx, run, "idle");
	/* Almost two days (convert.run_quiet's default): still waiting. */
	arrived(fx, ferry, 47);
	g_assert_cmpuint(pick_up(fx).added, ==, 0);

	/* Two days after it arrived: taken, after every file there is. */
	arrived(fx, ferry, 49);
	report = pick_up(fx);
	g_assert_cmpuint(report.added, ==, 1);
	g_assert_cmpuint(report.quiet, ==, 0);
	g_assert_cmpstr(Q(fx, "SELECT position || ' ' || unit_position || ' ' || state || ' ' || (added_at IS NOT NULL)"
		" FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT " AND file_id = %" G_GINT64_FORMAT, run, ferry), ==,
		"5 5 waiting true");
	g_assert_cmpint(N(fx, "SELECT scope_files FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==, 5);
	assert_state(fx, run, "idle");
	/* The step makes it running and asks for it, as for any file. */
	g_assert_cmpuint(step(fx).asked, ==, 1);
	assert_state(fx, run, "running");
	g_assert_cmpstr(asked_names(fx, run), ==, "Night Ferry (2005).mkv");
	g_assert_cmpstr(Q(fx, "SELECT outcome || ' ' || requested_by FROM conversion WHERE id = %" G_GINT64_FORMAT,
		asked_conversion(fx, run, "Night Ferry (2005).mkv")), ==, "replace alice");
	end_asked(fx, run, "done", 0);
	step(fx);
	assert_state(fx, run, "idle");
	/* Taken once. */
	g_assert_cmpuint(pick_up(fx).added, ==, 0);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT, run), ==, 5);

	g_assert_true(axis_conversion_runs_get(fx->runs, run, &info, &error));
	g_assert_no_error(error);
	g_assert_true(info->standing);
	g_assert_cmpstr(info->state, ==, "idle");
	g_assert_cmpint(info->added, ==, 1);
	g_assert_cmpint(info->added_done, ==, 1);
	g_assert_cmpint(info->looked_us, >, 0);
	g_assert_cmpint(info->quiet_s, ==, 2 * 86400);
	g_assert_cmpstr(axis_conversion_run_state_label("idle"), ==, "Waiting for new files");
}

/*
 * Spec (conversion-runs): New files settle first.  A file past its quiet
 * period still waits while its import is open, while a file its import
 * replaced is in the recycle folder (a person can put it back), while a step
 * by hand on it (a rename) is not over, and while another import that would
 * replace it is open; each is taken once that is over.
 */
static void
test_standing_settling(Fixture *fx, gconstpointer data)
{
	const gchar *names[] = { "Copper Road (2002)", "Glass Orchard (2003)", "Paper Tide (2004)", "Night Ferry (2005)" };
	gint64 files[4];
	gint64 movies[4];
	gint64 open_import;
	gint64 replacing;
	gint64 waiting;
	AxisConversionRunPickupReport report;
	gint64 run;
	guint i;

	movie(fx, "Lantern Hill (2001)", 12);
	settle(fx);
	prove(fx);
	run = make_standing(fx, AXIS_CONVERSION_RUN_MOVIES, 0, FALSE);
	start(fx, run, AXIS_CONVERSION_REPLACE);
	work_through(fx, run);

	movie(fx, names[0], 24);
	movie(fx, names[1], 18);
	movie(fx, names[2], 9);
	movie(fx, names[3], 20);
	settle(fx);
	for (i = 0; i < 4; i++) {
		g_autofree gchar *rel = g_strdup_printf("%s/%s.mkv", names[i], names[i]);

		files[i] = file_of(fx, fx->movies, rel);
		arrived(fx, files[i], 24 * 7);
		movies[i] = movie_title(fx, names[i], 2002 + (gint)i);
	}
	/* Its import is still running. */
	open_import = import_row(fx, "Copper Road", "running");
	sql(fx, "INSERT INTO movie_file (file_id, movie_id, quality, import_id, linked_at) VALUES (%" G_GINT64_FORMAT ", %"
		G_GINT64_FORMAT ", 'webdl_1080p', %" G_GINT64_FORMAT ", now() - interval '7 days')", files[0], movies[0],
		open_import);
	/* Its import ended, and the file it replaced is in the recycle folder. */
	replacing = import_row(fx, "Glass Orchard", "imported");
	sql(fx, "INSERT INTO movie_file (file_id, movie_id, quality, import_id, linked_at) VALUES (%" G_GINT64_FORMAT ", %"
		G_GINT64_FORMAT ", 'webdl_1080p', %" G_GINT64_FORMAT ", now() - interval '7 days')", files[1], movies[1],
		replacing);
	sql(fx, "INSERT INTO import_recycle (import_id, volume_id, original_path, recycle_path, inode, size, state, how,"
		" remove_after) VALUES (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT ", 'Movies/Glass Orchard (2003)/Glass Orchard"
		" (2003) older.mkv', '.axis-recycle/glass-orchard-older.mkv', 4242, 1000, 'kept', 'moved', now() + interval"
		" '1 day')", replacing, fx->volume);
	/* A person renames it by hand, and the rename is not recorded yet. */
	sql(fx, "INSERT INTO library_rename (root_id, dir_path, from_name, to_name, inode, file_id, by_user) VALUES (%"
		G_GINT64_FORMAT ", 'Paper Tide (2004)', 'Paper Tide (2004).mkv', 'Paper Tide (2004) WEBDL-1080p.mkv', 4343, %"
		G_GINT64_FORMAT ", 'bob')", fx->movies, files[2]);
	/* An import waiting to run would replace it. */
	waiting = import_row(fx, "Night Ferry", "waiting");
	sql(fx, "INSERT INTO import_file (import_id, path, position, kind, replaces) VALUES (%" G_GINT64_FORMAT ","
		" 'Night Ferry (2005).mkv', 0, 'video', ARRAY[%" G_GINT64_FORMAT "]::bigint[])", waiting, files[3]);

	report = pick_up(fx);
	g_assert_cmpuint(report.added, ==, 0);
	g_assert_cmpuint(report.left_out, ==, 0);
	g_assert_cmpuint(report.held, ==, 4);
	g_assert_cmpuint(report.quiet, ==, 0);
	g_assert_cmpstr(Q(fx, "SELECT looked_added || ' ' || looked_quiet || ' ' || looked_held FROM conversion_run"
		" WHERE id = %" G_GINT64_FORMAT, run), ==, "0 0 4");
	/* Its mark stays below the first of them. */
	g_assert_cmpint(N(fx, "SELECT standing_after FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), <, files[0]);
	step(fx);
	assert_state(fx, run, "idle");

	/* Each is over: taken. */
	sql(fx, "UPDATE import SET state = 'imported', finished_at = now() WHERE id = %" G_GINT64_FORMAT, open_import);
	sql(fx, "UPDATE import_recycle SET state = 'removed', removed_at = now() WHERE import_id = %" G_GINT64_FORMAT,
		replacing);
	sql(fx, "DELETE FROM library_rename");
	sql(fx, "UPDATE import SET state = 'dismissed', finished_at = now() WHERE id = %" G_GINT64_FORMAT, waiting);
	report = pick_up(fx);
	g_assert_cmpuint(report.added, ==, 4);
	g_assert_cmpuint(report.held, ==, 0);
	g_assert_cmpstr(keep(fx, entry_order(fx, run)), ==, "Lantern Hill (2001).mkv,Copper Road (2002).mkv,Night Ferry (2005).mkv,"
		"Glass Orchard (2003).mkv,Paper Tide (2004).mkv");
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND added_at IS NOT NULL AND state = 'waiting'", run), ==, 4);
}

/*
 * Spec (conversion-runs): A file is decided once.  A new file remembered as
 * converted with the version is left out for that, and never listed; one a
 * person took out of the list stays out; a file kept by hand is left out as
 * kept even in a run with the choice to convert kept files (the choice covers
 * the files kept when it was made).  Looking again changes none of them.
 */
static void
test_standing_decided_once(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisConversionRunPickupReport report;
	gint64 copper;
	gint64 glass;
	gint64 paper;
	gint64 entry;
	gint64 run;

	movie(fx, "Lantern Hill (2001)", 12);
	settle(fx);
	prove(fx);
	run = make_standing(fx, AXIS_CONVERSION_RUN_MOVIES, 0, TRUE);
	start(fx, run, AXIS_CONVERSION_REPLACE);
	work_through(fx, run);

	movie(fx, "Copper Road (2002)", 24);
	movie(fx, "Glass Orchard (2003)", 18);
	movie(fx, "Paper Tide (2004)", 9);
	settle(fx);
	copper = file_of(fx, fx->movies, "Copper Road (2002)/Copper Road (2002).mkv");
	glass = file_of(fx, fx->movies, "Glass Orchard (2003)/Glass Orchard (2003).mkv");
	paper = file_of(fx, fx->movies, "Paper Tide (2004)/Paper Tide (2004).mkv");
	arrived(fx, copper, 50);
	arrived(fx, glass, 50);
	arrived(fx, paper, 50);
	/* Converted with this version already (a single conversion). */
	sql(fx, "INSERT INTO conversion_memory (file_id, revision_id, reason) VALUES (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT
		", 'converted')", copper, fx->space_saver);
	/* Kept by hand. */
	sql(fx, "INSERT INTO movie_file (file_id, movie_id, quality, kept, linked_at) VALUES (%" G_GINT64_FORMAT ", %"
		G_GINT64_FORMAT ", 'webdl_1080p', true, now() - interval '3 days')", paper,
		movie_title(fx, "Paper Tide", 2004));

	report = pick_up(fx);
	g_assert_cmpuint(report.added, ==, 1);
	g_assert_cmpuint(report.left_out, ==, 2);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_excluded WHERE run_id = %" G_GINT64_FORMAT
		" AND file_id = %" G_GINT64_FORMAT " AND reason = 'converted'", run, copper), ==, 1);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_excluded WHERE run_id = %" G_GINT64_FORMAT
		" AND file_id = %" G_GINT64_FORMAT " AND reason = 'kept'", run, paper), ==, 1);
	g_assert_cmpint(reason_count(fx, run, "converted"), ==, 1);
	g_assert_cmpint(reason_count(fx, run, "kept"), ==, 1);
	/* A person takes the one added out before the run asks for it. */
	entry = N(fx, "SELECT id FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT " AND file_id = %" G_GINT64_FORMAT,
		run, glass);
	g_assert_true(axis_conversion_runs_remove_entry(fx->runs, run, entry, "bob", &error));
	g_assert_no_error(error);
	step(fx);
	assert_state(fx, run, "idle");

	/* Looking again: nothing changes. */
	report = pick_up(fx);
	g_assert_cmpuint(report.added, ==, 0);
	g_assert_cmpuint(report.left_out, ==, 0);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT, run), ==, 2);
	g_assert_cmpstr(Q(fx, "SELECT state FROM conversion_run_entry WHERE id = %" G_GINT64_FORMAT, entry), ==, "removed");
	g_assert_cmpint(reason_count(fx, run, "converted"), ==, 1);
	step(fx);
	assert_state(fx, run, "idle");
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion WHERE file_id IN (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT
		", %" G_GINT64_FORMAT ")", copper, glass, paper), ==, 0);
}

/*
 * Spec (conversion-runs): One standing run for each kind of library folder.
 * A standing run is refused while another that is not over claims a kind of
 * library folder its scope reaches, and the database refuses such a row too;
 * a standing run of another kind, and an ordinary run beside it, are made; a
 * run whose standing was switched off, or that was cancelled, claims nothing.
 */
static void
test_standing_overlap(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gint64 roots[2];
	gint64 movies;
	gint64 tv;
	gint64 other;
	gint64 run = 0;
	gboolean created = FALSE;

	roots[0] = fx->movies;
	roots[1] = fx->tv;
	prove(fx);
	movies = plan_standing(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, FALSE, &error);
	g_assert_no_error(error);
	g_assert_cmpint(movies, >, 0);
	g_assert_cmpstr(Q(fx, "SELECT array_to_string(standing_media, ',') FROM conversion_run WHERE id = %" G_GINT64_FORMAT,
		movies), ==, "movies");

	/* The movie folder again, through the folders chosen. */
	g_assert_cmpint(plan_standing(fx, AXIS_CONVERSION_RUN_ROOTS, roots, 1, 0, FALSE, &error), ==, 0);
	g_assert_error(error, AXIS_CONVERSION_ERROR, AXIS_CONVERSION_ERROR_REFUSED);
	g_assert_nonnull(strstr(error->message, "stands for the movie library folders already"));
	g_clear_error(&error);
	/* TV: another kind. */
	tv = plan_standing(fx, AXIS_CONVERSION_RUN_TV, NULL, 0, 0, FALSE, &error);
	g_assert_no_error(error);
	g_assert_cmpint(tv, >, 0);
	/* Both folders: both kinds are claimed. */
	g_assert_cmpint(plan_standing(fx, AXIS_CONVERSION_RUN_ROOTS, roots, 2, 0, FALSE, &error), ==, 0);
	g_assert_error(error, AXIS_CONVERSION_ERROR, AXIS_CONVERSION_ERROR_REFUSED);
	g_clear_error(&error);
	/* An ordinary run beside a standing one. */
	g_assert_true(axis_conversion_runs_create_full(fx->runs, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver,
		FALSE, AXIS_CONVERSION_RUN_BY_SAVING, "alice", &run, &created, &error));
	g_assert_no_error(error);
	g_assert_true(created);
	/* The database refuses a second live claim of a kind, whatever asks. */
	{
		g_autoptr(GError) local = NULL;

		g_autofree gchar *again = g_strdup_printf("INSERT INTO conversion_run (revision_id, scope, scope_text, created_by,"
			" standing, standing_media, standing_roots) SELECT revision_id, 'roots', 'The library folder Movies',"
			" 'mallory', true, '{movies,other}', standing_roots FROM conversion_run WHERE id = %" G_GINT64_FORMAT, movies);

		g_assert_false(axis_db_pool_exec(fx->t->pool, again, 0, NULL, NULL, &local));
		g_assert_error(local, AXIS_DB_ERROR, AXIS_DB_ERROR_UNIQUE_VIOLATION);
	}
	/* Switched off, the movie run claims nothing: another may stand. */
	g_assert_true(axis_conversion_runs_stop_standing(fx->runs, movies, "bob", &error));
	g_assert_no_error(error);
	g_assert_cmpstr(Q(fx, "SELECT standing || ' ' || standing_off_by FROM conversion_run WHERE id = %" G_GINT64_FORMAT,
		movies), ==, "false bob");
	other = plan_standing(fx, AXIS_CONVERSION_RUN_ROOTS, roots, 1, 0, FALSE, &error);
	g_assert_no_error(error);
	g_assert_cmpint(other, >, 0);
	/* Cancelled, the TV run claims nothing either. */
	g_assert_true(axis_conversion_runs_cancel(fx->runs, tv, "bob", &error));
	g_assert_no_error(error);
	g_assert_cmpint(plan_standing(fx, AXIS_CONVERSION_RUN_TV, NULL, 0, 0, FALSE, &error), >, 0);
	g_assert_no_error(error);
	/* Switching standing off is not undone, and an ordinary run never stands. */
	g_assert_false(axis_conversion_runs_stop_standing(fx->runs, movies, "bob", &error));
	g_assert_error(error, AXIS_CONVERSION_ERROR, AXIS_CONVERSION_ERROR_STATE);
	g_clear_error(&error);
	g_assert_false(axis_conversion_runs_stop_standing(fx->runs, run, "bob", &error));
	g_assert_error(error, AXIS_CONVERSION_ERROR, AXIS_CONVERSION_ERROR_STATE);
}

/*
 * Spec (conversion-runs): A standing run replaces originals with a proven
 * version.  It is refused with a locked version, cannot start with trials,
 * pauses itself when its version cannot replace any more (and says so):
 * not proven any more, not its profile's current version (a new one was
 * made), or its profile archived; and switched off while it waits for new
 * files with nothing left to convert, it finishes.
 */
static void
test_standing_rules(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gint64 run;

	four_movies(fx);
	g_assert_cmpint(plan_standing(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, FALSE, &error), ==, 0);
	g_assert_error(error, AXIS_CONVERSION_ERROR, AXIS_CONVERSION_ERROR_REFUSED);
	g_assert_nonnull(strstr(error->message, "only a run with a proven version can stand"));
	g_clear_error(&error);
	prove(fx);
	run = make_standing(fx, AXIS_CONVERSION_RUN_MOVIES, 0, FALSE);
	g_assert_false(axis_conversion_runs_start(fx->runs, run, AXIS_CONVERSION_TRIAL, FALSE, "alice", &error));
	g_assert_error(error, AXIS_CONVERSION_ERROR, AXIS_CONVERSION_ERROR_REFUSED);
	g_clear_error(&error);
	/* The database holds it too: a standing run that runs replaces. */
	{
		g_autoptr(GError) local = NULL;

		g_assert_false(axis_db_pool_exec(fx->t->pool, "UPDATE conversion_run SET state = 'running' WHERE standing", 0,
			NULL, NULL, &local));
		g_assert_nonnull(local);
	}
	start(fx, run, AXIS_CONVERSION_REPLACE);
	work_through(fx, run);
	/* Paused and resumed as any run; it waits for new files again. */
	g_assert_true(axis_conversion_runs_pause(fx->runs, run, "bob", &error));
	g_assert_no_error(error);
	assert_state(fx, run, "paused/person");
	g_assert_true(axis_conversion_runs_resume(fx->runs, run, "bob", &error));
	g_assert_no_error(error);
	step(fx);
	assert_state(fx, run, "idle");

	/* Its version is not proven any more: it pauses, saying why. */
	sql(fx, "DELETE FROM conversion_profile_proof WHERE revision_id = %" G_GINT64_FORMAT, fx->space_saver);
	pick_up(fx);
	assert_state(fx, run, "paused/revision");
	g_assert_nonnull(strstr(Q(fx, "SELECT pause_text FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run),
		"Cancel this run (or switch its standing off), then make a new standing run with the current version"));
	prove(fx);
	g_assert_true(axis_conversion_runs_resume(fx->runs, run, "bob", &error));
	g_assert_no_error(error);
	step(fx);
	assert_state(fx, run, "idle");
	/* Switched off while it waits, with nothing left: finished. */
	g_assert_true(axis_conversion_runs_stop_standing(fx->runs, run, "bob", &error));
	g_assert_no_error(error);
	assert_state(fx, run, "finished");
	g_assert_nonnull(strstr(Q(fx, "SELECT finish_text FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run),
		"Standing was switched off by bob"));
	g_assert_cmpuint(pick_up(fx).runs, ==, 0);

	/* Its profile archived: the same (a copy of the built-in profile, which
	 * cannot be archived, proven). */
	{
		g_autofree gchar *slug = NULL;
		gint64 copy;
		gboolean created = FALSE;

		g_assert_true(axis_profile_store_copy(fx->t->pool, "space_saver", "Space saver copy", "alice", &slug, &error));
		g_assert_no_error(error);
		copy = N(fx, "SELECT current_revision_id FROM conversion_profile WHERE slug = '%s'", slug);
		sql(fx, "INSERT INTO conversion_profile_proof (revision_id, method) VALUES (%" G_GINT64_FORMAT ", 'canary')", copy);
		g_assert_true(axis_conversion_runs_plan(fx->runs, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, copy, FALSE,
			AXIS_CONVERSION_RUN_BY_SAVING, TRUE, "alice", &run, &created, &error));
		g_assert_no_error(error);
		g_assert_true(axis_conversion_runs_build_list(fx->runs, run, NULL, &error));
		g_assert_no_error(error);
		start(fx, run, AXIS_CONVERSION_REPLACE);
		work_through(fx, run);
		g_assert_true(axis_profile_store_set_archived(fx->t->pool, slug, TRUE, &error));
		g_assert_no_error(error);
		pick_up(fx);
		assert_state(fx, run, "paused/revision");
		g_assert_true(axis_conversion_runs_cancel(fx->runs, run, "bob", &error));
		g_assert_no_error(error);
	}

	/* A new version of its profile is made: its own is not the current one
	 * any more, and it pauses the same way. */
	run = make_standing(fx, AXIS_CONVERSION_RUN_MOVIES, 0, FALSE);
	start(fx, run, AXIS_CONVERSION_REPLACE);
	work_through(fx, run);
	sql(fx, "INSERT INTO conversion_profile_revision (profile_id, number, name, definition, hash, origin)"
		" SELECT r.profile_id, (SELECT max(x.number) FROM conversion_profile_revision x WHERE x.profile_id = r.profile_id)"
		" + 1, r.name, '{\"newer\": true}', encode(sha256(convert_to('{\"newer\": true}', 'UTF8')), 'hex'), 'code'"
		" FROM conversion_profile_revision r WHERE r.id = %" G_GINT64_FORMAT, fx->space_saver);
	sql(fx, "UPDATE conversion_profile p SET current_revision_id = (SELECT max(r.id) FROM conversion_profile_revision r"
		" WHERE r.profile_id = p.id) WHERE p.current_revision_id = %" G_GINT64_FORMAT, fx->space_saver);
	pick_up(fx);
	assert_state(fx, run, "paused/revision");
}

/*
 * Spec (conversion-runs): An idle standing run costs almost nothing.  With
 * nothing to do, the step reads what it reads with no run at all, and the
 * look for new files is one statement; neither asks a worker for anything.
 */
static void
test_standing_idle_cost(Fixture *fx, gconstpointer data)
{
	AxisConversionRunPickupReport report;
	guint64 before;
	guint64 bare;
	guint64 idle;
	guint64 look;
	gint64 run;

	/* The step with no run. */
	before = axis_db_pool_get_statements_sent(fx->t->pool);
	step(fx);
	bare = axis_db_pool_get_statements_sent(fx->t->pool) - before;

	four_movies(fx);
	prove(fx);
	run = make_standing(fx, AXIS_CONVERSION_RUN_MOVIES, 0, FALSE);
	start(fx, run, AXIS_CONVERSION_REPLACE);
	work_through(fx, run);
	/* Every file older than the margin: its mark passes them. */
	sql(fx, "UPDATE library_file SET created_at = now() - interval '2 hours', content_changed_at = now() - interval"
		" '2 hours'");
	pick_up(fx);

	before = axis_db_pool_get_statements_sent(fx->t->pool);
	report = pick_up(fx);
	look = axis_db_pool_get_statements_sent(fx->t->pool) - before;
	g_assert_cmpuint(report.runs, ==, 1);
	g_assert_cmpuint(report.looked, ==, 0);
	g_test_message("an idle standing run: the look for new files %" G_GUINT64_FORMAT " statement(s)", look);
	g_assert_cmpuint(look, ==, 1);

	before = axis_db_pool_get_statements_sent(fx->t->pool);
	g_assert_cmpuint(step(fx).asked, ==, 0);
	idle = axis_db_pool_get_statements_sent(fx->t->pool) - before;
	g_test_message("the step: %" G_GUINT64_FORMAT " statements with no run, %" G_GUINT64_FORMAT " with an idle standing"
		" run", bare, idle);
	g_assert_cmpuint(idle, ==, bare);
	assert_state(fx, run, "idle");
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion WHERE state IN ('queued', 'encoding', 'verifying',"
		" 'placing')"), ==, 0);
}

/*
 * Spec (conversion-runs): A standing run and conversion work held after a
 * restart.  While conversion work is held, a standing run that waits for new
 * files with nothing to convert is not work that waits (the notice counts
 * none); a file taken then makes it count, but it stays idle, holding no
 * place and saying why, until a person resumes conversion work: then it runs
 * and asks for the file.
 */
static void
test_standing_held(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisConversions) conv = NULL;
	g_autoptr(AxisConversionRuns) runs = NULL;
	AxisConversionRunStepReport step_report;
	AxisConversionRunPickupReport report;
	gboolean was_held = FALSE;
	guint64 jobs = 0;
	guint64 held_runs = 0;
	gint64 run;

	movie(fx, "Lantern Hill (2001)", 12);
	settle(fx);
	prove(fx);
	run = make_standing(fx, AXIS_CONVERSION_RUN_MOVIES, 0, FALSE);
	start(fx, run, AXIS_CONVERSION_REPLACE);
	work_through(fx, run);

	/* The daemon again, held. */
	conv = axis_conversions_new(fx->t->pool, fx->settings, fx->t->storage, fx->probe, fx->estimator);
	axis_conversions_set_verdict(conv, verdict_of, fx);
	axis_conversions_hold_after_start(conv);
	runs = axis_conversion_runs_new(conv);
	g_assert_true(axis_conversions_held_work(conv, 5000, &jobs, &held_runs, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(held_runs, ==, 0);

	movie(fx, "Night Ferry (2005)", 20);
	settle(fx);
	arrived(fx, file_of(fx, fx->movies, "Night Ferry (2005)/Night Ferry (2005).mkv"), 50);
	g_assert_true(axis_conversion_runs_pick_up(runs, &report, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(report.added, ==, 1);
	g_assert_true(axis_conversions_held_work(conv, 5000, &jobs, &held_runs, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(held_runs, ==, 1);
	g_assert_true(axis_conversion_runs_step(runs, &step_report, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(step_report.asked, ==, 0);
	assert_state(fx, run, "idle+held");
	g_assert_true(axis_conversions_resume(conv, "alice", &was_held, &error));
	g_assert_true(was_held);
	g_assert_true(axis_conversion_runs_step(runs, &step_report, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(step_report.asked, ==, 1);
	g_assert_cmpstr(asked_names(fx, run), ==, "Night Ferry (2005).mkv");
}

/*
 * Spec (conversion-runs): A new episode joins its series.  A TV file that
 * identification has not looked at waits; once it is linked to a series of
 * the list, it is added to that series (after every file there is), and the
 * series' totals count it.
 */
static void
test_standing_series(Fixture *fx, gconstpointer data)
{
	AxisConversionRunPickupReport report;
	gint64 third;
	gint64 run;

	episode(fx, "Harbor Lights", 1, 1, 14);
	episode(fx, "Harbor Lights", 1, 2, 14);
	settle(fx);
	identify_series(fx, "Harbor Lights", "Harbor Lights", 2019);
	prove(fx);
	run = make_standing(fx, AXIS_CONVERSION_RUN_TV, 0, FALSE);
	g_assert_cmpstr(keep(fx, unit_order(fx, run)), ==, "series:Harbor Lights");
	start(fx, run, AXIS_CONVERSION_REPLACE);
	work_through(fx, run);

	episode(fx, "Harbor Lights", 1, 3, 14);
	settle(fx);
	third = file_of(fx, fx->tv, "Harbor Lights/Season 01/Harbor Lights - S01E03.mkv");
	arrived(fx, third, 50);
	report = pick_up(fx);
	g_assert_cmpuint(report.added, ==, 0);
	g_assert_cmpuint(report.held, ==, 1);

	/* Identification links it to the series. */
	sql(fx, "INSERT INTO library_identity_file (file_id, identity_id, best, quality) SELECT %" G_GINT64_FORMAT ", id,"
		" false, 'webdl_1080p' FROM library_identity WHERE rel_path = 'Harbor Lights'", third);
	sql(fx, "INSERT INTO library_identity_episode (file_id, position, season_number, number) VALUES (%" G_GINT64_FORMAT
		", 0, 1, 3)", third);
	report = pick_up(fx);
	g_assert_cmpuint(report.added, ==, 1);
	g_assert_cmpstr(keep(fx, unit_order(fx, run)), ==, "series:Harbor Lights");
	g_assert_cmpstr(Q(fx, "SELECT position || ' ' || unit_position || ' ' || unit_kind FROM conversion_run_entry"
		" WHERE run_id = %" G_GINT64_FORMAT " AND file_id = %" G_GINT64_FORMAT, run, third), ==, "3 1 series");
	g_assert_cmpint(N(fx, "SELECT files FROM conversion_run_unit WHERE run_id = %" G_GINT64_FORMAT, run), ==, 3);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	g_assert_cmpstr(asked_names(fx, run), ==, "Harbor Lights - S01E03.mkv");
}

/* A movie put in the library folder @root (directory @dir of the disk),
 * probed by settle() once it is scanned. */
static void
film_in(
	Fixture     *fx,
	gint64       root,
	const gchar *dir,
	const gchar *title,
	gdouble      mbits
){
	Pending *p;

	movie(fx, title, mbits);
	p = g_ptr_array_index(fx->pending, fx->pending->len - 1);
	/* movie() put it under Movies: moved to @dir, and to @root. */
	{
		g_autofree gchar *from = g_build_filename(fx->disk, "Movies", p->rel, NULL);
		g_autofree gchar *to = g_build_filename(fx->disk, dir, p->rel, NULL);
		g_autofree gchar *folder = g_path_get_dirname(to);
		g_autofree gchar *old = g_path_get_dirname(from);

		g_assert_cmpint(g_mkdir_with_parents(folder, 0755), ==, 0);
		g_assert_cmpint(g_rename(from, to), ==, 0);
		g_assert_cmpint(g_rmdir(old), ==, 0);
	}
	p->root = root;
}

/* An ordinary run of one episode (replacing: the version is proven), with
 * its episode in flight: it holds the one running place while a standing
 * run waits. */
static gint64
running_beside(Fixture *fx)
{
	gint64 run;

	episode(fx, "Harbor Lights", 1, 1, 14);
	settle(fx);
	run = make_run(fx, AXIS_CONVERSION_RUN_TV, NULL, 0, 0, fx->space_saver);
	start(fx, run, AXIS_CONVERSION_REPLACE);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	assert_state(fx, run, "running");
	return run;
}

/* A standing run of every movie library folder, started and done with its
 * list of one movie. */
static gint64
standing_idle(Fixture *fx)
{
	gint64 run;

	movie(fx, "Lantern Hill (2001)", 12);
	settle(fx);
	prove(fx);
	run = make_standing(fx, AXIS_CONVERSION_RUN_MOVIES, 0, FALSE);
	start(fx, run, AXIS_CONVERSION_REPLACE);
	work_through(fx, run);
	return run;
}

/* A movie that arrived a week ago, scanned and probed; its file. */
static gint64
arrived_movie(
	Fixture     *fx,
	const gchar *title,
	gdouble      mbits
){
	g_autofree gchar *rel = g_strdup_printf("%s/%s.mkv", title, title);
	gint64 file;

	movie(fx, title, mbits);
	settle(fx);
	file = file_of(fx, fx->movies, rel);
	arrived(fx, file, 24 * 7);
	return file;
}

/*
 * Spec (conversion-runs): A standing run covers the library folders it was
 * planned with.  A movie library folder added afterwards is not taken (no one
 * read a list of it): its movie is neither listed nor left out, the run's
 * page names the folder as one it does not cover, and a movie in the folder
 * it covers is taken.
 */
static void
test_standing_folders(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisConversionRunInfo) info = NULL;
	g_autofree gchar *covered = NULL;
	AxisConversionRunPickupReport report;
	gint64 films;
	gint64 ferry;
	gint64 run;

	run = standing_idle(fx);
	covered = g_strdup_printf("{%" G_GINT64_FORMAT "}", fx->movies);
	g_assert_cmpstr(Q(fx, "SELECT standing_roots::text FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==,
		covered);

	films = axis_test_library_add_root(fx->t, fx->volume, fx->disk, "Films", AXIS_MEDIA_MOVIES);
	film_in(fx, films, "Films", "Night Ferry (2005)", 20);
	axis_scan_result_free(axis_test_library_scan_expect(fx->t, films, AXIS_SCAN_COMPLETE, AXIS_SCAN_REASON_NONE));
	settle(fx);
	ferry = file_of(fx, films, "Night Ferry (2005)/Night Ferry (2005).mkv");
	arrived(fx, ferry, 24 * 7);
	arrived_movie(fx, "Copper Road (2002)", 24);

	report = pick_up(fx);
	g_assert_cmpuint(report.added, ==, 1);
	g_assert_cmpuint(report.held, ==, 0);
	g_assert_cmpstr(keep(fx, entry_order(fx, run)), ==, "Lantern Hill (2001).mkv,Copper Road (2002).mkv");
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_excluded WHERE run_id = %" G_GINT64_FORMAT
		" AND file_id = %" G_GINT64_FORMAT, run, ferry), ==, 0);
	/* Looked at again: still not. */
	g_assert_cmpuint(pick_up(fx).added, ==, 0);
	g_assert_true(axis_conversion_runs_get(fx->runs, run, &info, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(info->uncovered, ==, "Films");
}

/*
 * Spec (conversion-runs): Many files at once are held for a person.  A look
 * that would add more files than convert.run_pickup_limit adds them but holds
 * the run (paused, "added"), which says so and converts none of its files;
 * Resume is refused; a paused run takes no new file; taking one out leaves
 * the hold; an administrator's confirmation lets the run go on, and the files
 * are replaced on that confirmation.  Taking every held file out ends the
 * hold too, and a look within the limit holds nothing.
 */
static void
test_standing_held_bulk(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) held = NULL;
	AxisConversionRunPickupReport report;
	gboolean more = FALSE;
	gint64 glass;
	gint64 run;

	run = standing_idle(fx);
	set(fx, AXIS_CONVERSION_SETTING_RUN_PICKUP_LIMIT, "2");
	arrived_movie(fx, "Copper Road (2002)", 24);
	glass = arrived_movie(fx, "Glass Orchard (2003)", 18);
	arrived_movie(fx, "Paper Tide (2004)", 9);

	report = pick_up(fx);
	g_assert_cmpuint(report.added, ==, 3);
	g_assert_cmpuint(report.held_runs, ==, 1);
	assert_state(fx, run, "paused/added");
	g_assert_cmpint(N(fx, "SELECT held_from FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==, 2);
	g_assert_nonnull(strstr(Q(fx, "SELECT pause_text FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run),
		"3 new files were found at once; read the list before they are converted."));
	g_assert_true(axis_conversion_runs_held(fx->runs, run, 100, &held, &more, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(held->len, ==, 3);
	g_assert_false(more);
	g_assert_cmpuint(step(fx).asked, ==, 0);
	assert_state(fx, run, "paused/added");
	g_assert_false(axis_conversion_runs_resume(fx->runs, run, "bob", &error));
	g_assert_error(error, AXIS_CONVERSION_ERROR, AXIS_CONVERSION_ERROR_REFUSED);
	g_assert_nonnull(strstr(error->message, "confirm them on its page"));
	g_clear_error(&error);
	/* Held, it takes no new file. */
	arrived_movie(fx, "Night Ferry (2005)", 20);
	g_assert_cmpuint(pick_up(fx).added, ==, 0);
	/* One taken out: the others still wait to be read. */
	g_assert_true(axis_conversion_runs_remove_entry(fx->runs, run, N(fx, "SELECT id FROM conversion_run_entry"
		" WHERE run_id = %" G_GINT64_FORMAT " AND file_id = %" G_GINT64_FORMAT, run, glass), "bob", &error));
	g_assert_no_error(error);
	assert_state(fx, run, "paused/added");

	g_assert_true(axis_conversion_runs_confirm_added(fx->runs, run, "bob", &error));
	g_assert_no_error(error);
	g_assert_cmpstr(Q(fx, "SELECT state || ' ' || coalesce(held_from::text, '-') FROM conversion_run WHERE id = %"
		G_GINT64_FORMAT, run), ==, "idle -");
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND state = 'waiting' AND confirmed_by = 'bob'", run), ==, 2);
	g_assert_false(axis_conversion_runs_confirm_added(fx->runs, run, "bob", &error));
	g_assert_error(error, AXIS_CONVERSION_ERROR, AXIS_CONVERSION_ERROR_STATE);
	g_clear_error(&error);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	assert_state(fx, run, "running");
	g_assert_cmpstr(Q(fx, "SELECT requested_by FROM conversion WHERE id = %" G_GINT64_FORMAT,
		asked_conversion(fx, run, "Copper Road (2002).mkv")), ==, "bob");
	work_through(fx, run);
	/* Within the limit: taken, and not held. */
	report = pick_up(fx);
	g_assert_cmpuint(report.added, ==, 1);
	g_assert_cmpuint(report.held_runs, ==, 0);
	assert_state(fx, run, "idle");
	work_through(fx, run);

	/* Held again; every held file taken out: nothing is left to read. */
	set(fx, AXIS_CONVERSION_SETTING_RUN_PICKUP_LIMIT, "1");
	arrived_movie(fx, "Quiet Valley (2006)", 20);
	arrived_movie(fx, "Stone Harbor (2007)", 20);
	g_assert_cmpuint(pick_up(fx).held_runs, ==, 1);
	assert_state(fx, run, "paused/added");
	g_assert_true(axis_conversion_runs_remove_unit(fx->runs, run, (gint)N(fx, "SELECT max(unit_position)"
		" FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT, run) - 1, "bob", &error));
	g_assert_no_error(error);
	assert_state(fx, run, "paused/added");
	g_assert_true(axis_conversion_runs_remove_unit(fx->runs, run, (gint)N(fx, "SELECT max(unit_position)"
		" FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT, run), "bob", &error));
	g_assert_no_error(error);
	assert_state(fx, run, "idle");
}

/*
 * Spec (conversion-runs): Caps count the files added later.  A standing run
 * capped at two files waits beside another run; the look that adds two files
 * reaches its cap, and later looks do not finish it while the file within the
 * cap waits.  Once the other run is paused it converts that file, and then
 * ends, saying its caps are reached; the file beyond them is left waiting.
 */
static void
test_standing_caps_added(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisConversionRunLimits limits;
	gint64 beside;
	gint64 run;

	movie(fx, "Lantern Hill (2001)", 12);
	settle(fx);
	prove(fx);
	run = make_standing(fx, AXIS_CONVERSION_RUN_MOVIES, 0, FALSE);
	memset(&limits, 0, sizeof(limits));
	limits.at_once = 1;
	limits.cap_files = 2;
	limits.window_start = -1;
	limits.window_end = -1;
	g_assert_true(axis_conversion_runs_set_limits(fx->runs, run, &limits, "alice", &error));
	g_assert_no_error(error);
	start(fx, run, AXIS_CONVERSION_REPLACE);
	work_through(fx, run);
	beside = running_beside(fx);

	arrived_movie(fx, "Copper Road (2002)", 24);
	arrived_movie(fx, "Glass Orchard (2003)", 18);
	g_assert_cmpuint(pick_up(fx).added, ==, 2);
	g_assert_cmpint(N(fx, "SELECT cap_unit FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==, 2);
	step(fx);
	assert_state(fx, run, "idle");
	/* A later look: the file within its cap still waits. */
	pick_up(fx);
	assert_state(fx, run, "idle");

	g_assert_true(axis_conversion_runs_pause(fx->runs, beside, "bob", &error));
	g_assert_no_error(error);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	g_assert_cmpstr(asked_names(fx, run), ==, "Copper Road (2002).mkv");
	end_asked(fx, run, "done", 0);
	step(fx);
	assert_state(fx, run, "finished");
	g_assert_nonnull(strstr(Q(fx, "SELECT finish_text FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run),
		"Every file within its caps is done or was skipped."));
	g_assert_cmpstr(Q(fx, "SELECT state FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND rel_path LIKE 'Glass%%'", run), ==, "waiting");
}

/*
 * Spec (conversion-runs): Switching standing off with files waiting.  A
 * standing run waits beside another run with a file added to its list;
 * switched off, it does not finish: it takes no new file, and once the other
 * run is paused it converts its file, and then ends with its list.
 */
static void
test_standing_off_with_files(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gint64 beside;
	gint64 run;

	run = standing_idle(fx);
	beside = running_beside(fx);
	arrived_movie(fx, "Copper Road (2002)", 24);
	g_assert_cmpuint(pick_up(fx).added, ==, 1);
	step(fx);
	assert_state(fx, run, "idle");

	g_assert_true(axis_conversion_runs_stop_standing(fx->runs, run, "bob", &error));
	g_assert_no_error(error);
	g_assert_cmpstr(Q(fx, "SELECT state || ' ' || standing || ' ' || standing_off_by FROM conversion_run WHERE id = %"
		G_GINT64_FORMAT, run), ==, "idle false bob");
	arrived_movie(fx, "Glass Orchard (2003)", 18);
	g_assert_cmpuint(pick_up(fx).runs, ==, 0);

	g_assert_true(axis_conversion_runs_pause(fx->runs, beside, "bob", &error));
	g_assert_no_error(error);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	assert_state(fx, run, "running");
	g_assert_cmpstr(asked_names(fx, run), ==, "Copper Road (2002).mkv");
	end_asked(fx, run, "done", 0);
	step(fx);
	assert_state(fx, run, "finished");
	g_assert_cmpstr(Q(fx, "SELECT finish_text FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==,
		"Every file of the list is done or was skipped.");
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT, run), ==, 2);
}

/*
 * Spec (conversion-runs): A standing run never holds the place of a person's
 * run.  With a file to convert outside its hours, with no worker, or with its
 * disk away, the step leaves it idle and it says why; a person starts another
 * run meanwhile.  A standing run that runs but converts nothing gives way to
 * a person's start, and a start that meets the step making a standing run
 * running at the same moment is answered plainly.  Within its hours, with a
 * worker and its disk, it runs and converts.
 */
static void
test_standing_wake(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisConversionRunLimits limits;
	gint64 now = g_get_real_time();
	g_autoptr(GDateTime) local = g_date_time_new_from_unix_local(now / G_USEC_PER_SEC);
	gint minute = g_date_time_get_hour(local) * 60 + g_date_time_get_minute(local);
	gint64 other;
	gint64 run;

	run = standing_idle(fx);
	axis_conversion_runs_set_now(fx->runs, now);
	memset(&limits, 0, sizeof(limits));
	limits.at_once = 1;
	limits.window_start = (minute + 120) % 1440;
	limits.window_end = (minute + 180) % 1440;
	g_assert_true(axis_conversion_runs_set_limits(fx->runs, run, &limits, "alice", &error));
	g_assert_no_error(error);
	arrived_movie(fx, "Copper Road (2002)", 24);
	g_assert_cmpuint(pick_up(fx).added, ==, 1);

	/* Outside its hours: idle, saying why, and never made running (it is
	 * not woken only to wait). */
	sql(fx, "UPDATE conversion_run SET updated_at = now() - interval '1 hour' WHERE id = %" G_GINT64_FORMAT, run);
	g_assert_cmpuint(step(fx).asked, ==, 0);
	assert_state(fx, run, "idle+window");
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run WHERE id = %" G_GINT64_FORMAT
		" AND updated_at < now() - interval '30 minutes'", run), ==, 1);
	/* A person's run starts meanwhile. */
	episode(fx, "Harbor Lights", 1, 1, 14);
	settle(fx);
	other = make_run(fx, AXIS_CONVERSION_RUN_TV, NULL, 0, 0, fx->space_saver);
	start(fx, other, AXIS_CONVERSION_TRIAL);
	g_assert_true(axis_conversion_runs_cancel(fx->runs, other, "alice", &error));
	g_assert_no_error(error);
	step(fx);

	/* Within its hours, but no worker: idle. */
	limits.window_start = (minute + 1380) % 1440;
	limits.window_end = (minute + 60) % 1440;
	g_assert_true(axis_conversion_runs_set_limits(fx->runs, run, &limits, "alice", &error));
	g_assert_no_error(error);
	sql(fx, "UPDATE worker SET last_seen_at = now() - interval '1 hour'");
	sql(fx, "UPDATE conversion_run SET updated_at = now() - interval '1 hour' WHERE id = %" G_GINT64_FORMAT, run);
	g_assert_cmpuint(step(fx).asked, ==, 0);
	assert_state(fx, run, "idle+no_worker");
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run WHERE id = %" G_GINT64_FORMAT
		" AND updated_at < now() - interval '30 minutes'", run), ==, 1);
	sql(fx, "UPDATE worker SET last_seen_at = now()");
	/* Its disk away: idle. */
	axis_test_library_unplug(fx->t, fx->disk, "away");
	g_assert_true(axis_storage_check_volume(fx->t->storage, fx->volume, NULL, &error));
	g_assert_no_error(error);
	sql(fx, "UPDATE conversion_run SET updated_at = now() - interval '1 hour' WHERE id = %" G_GINT64_FORMAT, run);
	g_assert_cmpuint(step(fx).asked, ==, 0);
	assert_state(fx, run, "idle+volumes");
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run WHERE id = %" G_GINT64_FORMAT
		" AND updated_at < now() - interval '30 minutes'", run), ==, 1);
	axis_test_library_plug(fx->t, fx->disk, "away");
	g_assert_true(axis_storage_check_volume(fx->t->storage, fx->volume, NULL, &error));
	g_assert_no_error(error);

	/* Running but converting nothing (as a step left it): a person's start
	 * takes its place, and it waits again. */
	sql(fx, "UPDATE conversion_run SET state = 'running', wait_code = 'window', wait_text = 'Outside its hours.'"
		" WHERE id = %" G_GINT64_FORMAT, run);
	other = make_run(fx, AXIS_CONVERSION_RUN_TV, NULL, 0, 0, fx->space_saver);
	start(fx, other, AXIS_CONVERSION_TRIAL);
	assert_state(fx, run, "idle");
	g_assert_true(axis_conversion_runs_cancel(fx->runs, other, "alice", &error));
	g_assert_no_error(error);

	/* The step makes it running at the moment a person starts a run: the
	 * person is told plainly. */
	other = make_run(fx, AXIS_CONVERSION_RUN_TV, NULL, 0, 0, fx->space_saver);
	sql(fx, "CREATE FUNCTION test_wake_race() RETURNS trigger LANGUAGE plpgsql AS $$ BEGIN"
		" IF NEW.id = %" G_GINT64_FORMAT " AND NEW.state = 'running' AND OLD.state = 'ready' THEN"
		"  UPDATE conversion_run SET state = 'running' WHERE id = %" G_GINT64_FORMAT " AND state = 'idle'; END IF;"
		" RETURN NEW; END $$", other, run);
	sql(fx, "CREATE TRIGGER test_wake_race BEFORE UPDATE ON conversion_run FOR EACH ROW EXECUTE FUNCTION"
		" test_wake_race()");
	g_assert_false(axis_conversion_runs_start(fx->runs, other, AXIS_CONVERSION_TRIAL, FALSE, "alice", &error));
	g_assert_error(error, AXIS_CONVERSION_ERROR, AXIS_CONVERSION_ERROR_REFUSED);
	g_assert_nonnull(strstr(error->message, "Another conversion run started at the same moment"));
	g_clear_error(&error);
	sql(fx, "DROP TRIGGER test_wake_race ON conversion_run");
	assert_state(fx, run, "idle");
	assert_state(fx, other, "ready");

	/* Within its hours, a worker, its disk: it runs and converts. */
	g_assert_cmpuint(step(fx).asked, ==, 1);
	assert_state(fx, run, "running");
	g_assert_cmpstr(asked_names(fx, run), ==, "Copper Road (2002).mkv");
}

/*
 * Spec (conversion-runs): New files settle first, checked again when their
 * turn comes.  A file the run added waits beside another run; meanwhile an
 * import replaces it under the same name, its old file in the recycle folder.
 * When its turn comes it is not asked for: it waits, saying why, and the run
 * waits idle; once that is over and its quiet period too, it is asked for.
 */
static void
test_standing_handout(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gint64 beside;
	gint64 copper;
	gint64 import;
	gint64 run;

	run = standing_idle(fx);
	beside = running_beside(fx);
	copper = arrived_movie(fx, "Copper Road (2002)", 24);
	g_assert_cmpuint(pick_up(fx).added, ==, 1);

	/* An import replaces it, the old file in the recycle folder. */
	import = import_row(fx, "Copper Road", "imported");
	sql(fx, "INSERT INTO movie_file (file_id, movie_id, quality, import_id, linked_at) VALUES (%" G_GINT64_FORMAT ", %"
		G_GINT64_FORMAT ", 'webdl_1080p', %" G_GINT64_FORMAT ", now())", copper, movie_title(fx, "Copper Road", 2002),
		import);
	sql(fx, "INSERT INTO import_recycle (import_id, volume_id, original_path, recycle_path, inode, size, state, how,"
		" remove_after) VALUES (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT ", 'Movies/Copper Road (2002)/Copper Road"
		" (2002).mkv', '.axis-recycle/copper-road.mkv', 4242, 1000, 'kept', 'moved', now() + interval '2 days')", import,
		fx->volume);
	sql(fx, "UPDATE library_file SET content_changed_at = now() WHERE id = %" G_GINT64_FORMAT, copper);

	g_assert_true(axis_conversion_runs_pause(fx->runs, beside, "bob", &error));
	g_assert_no_error(error);
	g_assert_cmpuint(step(fx).asked, ==, 0);
	assert_state(fx, run, "idle+settling");
	g_assert_cmpstr(Q(fx, "SELECT state || ' ' || reason_code || ' ' || (waits_until > now()) FROM conversion_run_entry"
		" WHERE run_id = %" G_GINT64_FORMAT " AND file_id = %" G_GINT64_FORMAT, run, copper), ==, "waiting settle true");
	g_assert_nonnull(strstr(Q(fx, "SELECT reason_text FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND file_id = %" G_GINT64_FORMAT, run, copper), "recycle folder"));
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion WHERE file_id = %" G_GINT64_FORMAT, copper), ==, 0);
	/* Its time to be asked again: still in the recycle folder. */
	sql(fx, "UPDATE conversion_run_entry SET waits_until = now() - interval '1 second' WHERE file_id = %" G_GINT64_FORMAT,
		copper);
	g_assert_cmpuint(step(fx).asked, ==, 0);
	assert_state(fx, run, "idle+settling");

	/* The recycle folder let it go; its quiet period is over. */
	sql(fx, "UPDATE import_recycle SET state = 'removed', removed_at = now() WHERE import_id = %" G_GINT64_FORMAT, import);
	sql(fx, "UPDATE library_file SET content_changed_at = now() - interval '7 days' WHERE id = %" G_GINT64_FORMAT, copper);
	sql(fx, "UPDATE movie_file SET linked_at = now() - interval '7 days' WHERE file_id = %" G_GINT64_FORMAT, copper);
	sql(fx, "UPDATE conversion_run_entry SET waits_until = now() - interval '1 second' WHERE file_id = %" G_GINT64_FORMAT,
		copper);
	g_assert_cmpuint(step(fx).asked, ==, 1);
	assert_state(fx, run, "running");
	g_assert_cmpstr(asked_names(fx, run), ==, "Copper Road (2002).mkv");
}

/*
 * Spec (conversion-runs): A movie taken out stays out.  A person takes a
 * movie out of a standing run's list; another file of the same movie that
 * arrives later is taken out with it, and the run asks for nothing.
 */
static void
test_standing_movie_out(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gint64 title_id;
	gint64 identity;
	gint64 remux;
	gint64 run;

	movie(fx, "Lantern Hill (2001)", 12);
	settle(fx);
	sql(fx, "INSERT INTO meta_title (kind, title, year, status, provider, provider_id, detail_fetched_at, name_keys)"
		" VALUES ('film', 'Lantern Hill', 2001, 'released', 'fixture', 'test-lantern', now(), 'lanternhill')");
	title_id = N(fx, "SELECT id FROM meta_title WHERE provider_id = 'test-lantern'");
	sql(fx, "INSERT INTO library_identity (root_id, scope_hash, unit_kind, rel_path, state, confidence, title_id,"
		" linked_how) VALUES (%" G_GINT64_FORMAT ", library_path_hash('Lantern Hill (2001)'), 'folder',"
		" 'Lantern Hill (2001)', 'linked', 'sure', %" G_GINT64_FORMAT ", 'auto')", fx->movies, title_id);
	identity = N(fx, "SELECT id FROM library_identity WHERE title_id = %" G_GINT64_FORMAT, title_id);
	sql(fx, "INSERT INTO library_identity_file (file_id, identity_id, best, quality) VALUES (%" G_GINT64_FORMAT ", %"
		G_GINT64_FORMAT ", false, 'webdl_1080p')", file_of(fx, fx->movies, "Lantern Hill (2001)/Lantern Hill (2001).mkv"),
		identity);
	prove(fx);
	run = make_standing(fx, AXIS_CONVERSION_RUN_MOVIES, 0, FALSE);
	g_assert_cmpstr(keep(fx, unit_order(fx, run)), ==, "movie:Lantern Hill");
	g_assert_true(axis_conversion_runs_remove_entry(fx->runs, run, N(fx, "SELECT id FROM conversion_run_entry"
		" WHERE run_id = %" G_GINT64_FORMAT, run), "bob", &error));
	g_assert_no_error(error);
	start(fx, run, AXIS_CONVERSION_REPLACE);
	step(fx);
	assert_state(fx, run, "idle");

	/* Another file of the movie (the first deleted, the movie wanted again). */
	put_video(fx, fx->movies, "Lantern Hill (2001)/Lantern Hill (2001) Remux.mkv", "h264", 30, FALSE, -1, -1);
	settle(fx);
	remux = file_of(fx, fx->movies, "Lantern Hill (2001)/Lantern Hill (2001) Remux.mkv");
	arrived(fx, remux, 24 * 7);
	sql(fx, "INSERT INTO library_identity_file (file_id, identity_id, best, quality) VALUES (%" G_GINT64_FORMAT ", %"
		G_GINT64_FORMAT ", true, 'remux_1080p')", remux, identity);
	g_assert_cmpuint(pick_up(fx).added, ==, 1);
	g_assert_cmpstr(Q(fx, "SELECT state || ' ' || unit_kind FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND file_id = %" G_GINT64_FORMAT, run, remux), ==, "removed movie");
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_unit WHERE run_id = %" G_GINT64_FORMAT
		" AND NOT removed AND title_id = %" G_GINT64_FORMAT, run, title_id), ==, 1);
	g_assert_cmpuint(step(fx).asked, ==, 0);
	assert_state(fx, run, "idle");
}

/*
 * Spec (conversion-runs): A pinned file is judged after its probe, and looked
 * at again when its links drop.  A new file with another hard link (a
 * download client's) that is not probed waits; probed, it is left out as
 * pinned; once a scan finds its other link gone, the next look takes it.
 */
static void
test_standing_pinned(Fixture *fx, gconstpointer data)
{
	AxisConversionRunPickupReport report;
	gint64 copper;
	gint64 glass;
	gint64 run;

	run = standing_idle(fx);
	copper = arrived_movie(fx, "Copper Road (2002)", 24);
	glass = arrived_movie(fx, "Glass Orchard (2003)", 18);
	sql(fx, "UPDATE library_file SET nlink = 2, pinned = true, pinned_links = true WHERE id IN (%" G_GINT64_FORMAT ", %"
		G_GINT64_FORMAT ")", copper, glass);
	/* Glass Orchard is not probed yet. */
	sql(fx, "DELETE FROM media_info WHERE file_id = %" G_GINT64_FORMAT, glass);

	report = pick_up(fx);
	g_assert_cmpuint(report.added, ==, 0);
	g_assert_cmpuint(report.left_out, ==, 1);
	g_assert_cmpuint(report.held, ==, 1);
	g_assert_cmpstr(Q(fx, "SELECT reason || ' ' || (added_at IS NOT NULL) FROM conversion_run_excluded WHERE run_id = %"
		G_GINT64_FORMAT " AND file_id = %" G_GINT64_FORMAT, run, copper), ==, "pinned true");
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_excluded WHERE file_id = %" G_GINT64_FORMAT, glass), ==, 0);
	g_assert_cmpint(reason_count(fx, run, "pinned"), ==, 1);
	/* Looked at again with its links as they were: nothing changes. */
	report = pick_up(fx);
	g_assert_cmpuint(report.added, ==, 0);
	g_assert_cmpuint(report.left_out, ==, 0);

	/* The client removed its copy, and a scan saw it. */
	sql(fx, "UPDATE library_file SET nlink = 1, pinned = false, pinned_links = false WHERE id = %" G_GINT64_FORMAT,
		copper);
	report = pick_up(fx);
	g_assert_cmpuint(report.added, ==, 1);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_excluded WHERE file_id = %" G_GINT64_FORMAT, copper), ==, 0);
	g_assert_cmpint(reason_count(fx, run, "pinned"), ==, 0);
	g_assert_cmpstr(Q(fx, "SELECT state FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT " AND file_id = %"
		G_GINT64_FORMAT, run, copper), ==, "waiting");
	g_assert_cmpint(N(fx, "SELECT scope_files FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==, 2);
}

/*
 * Spec (conversion-execution, add-no-conversion-checks): Left out before the
 * setting was on.  A new file a standing run left out as already efficient
 * stays out while "Convert every file by size alone" is off; switched on, the
 * next look adds it and its exclusion goes.  A file of the run's first list
 * left out for the same reason is not looked at again.
 */
static void
test_standing_no_checks_relook(Fixture *fx, gconstpointer data)
{
	AxisConversionRunPickupReport report;
	gint64 early;
	gint64 late;
	gint64 run;

	movie(fx, "Lantern Hill (2001)", 12);
	put_video(fx, fx->movies, "Quiet Field (2005)/Quiet Field (2005).mkv", "hevc", 1.5, FALSE, -1, -1);
	settle(fx);
	early = file_of(fx, fx->movies, "Quiet Field (2005)/Quiet Field (2005).mkv");
	prove(fx);
	run = make_standing(fx, AXIS_CONVERSION_RUN_MOVIES, 0, FALSE);
	start(fx, run, AXIS_CONVERSION_REPLACE);
	work_through(fx, run);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_excluded WHERE run_id = %" G_GINT64_FORMAT
		" AND file_id = %" G_GINT64_FORMAT " AND added_at IS NULL", run, early), ==, 1);

	put_video(fx, fx->movies, "Faint Signal (2006)/Faint Signal (2006).mkv", "hevc", 1.5, FALSE, -1, -1);
	settle(fx);
	late = file_of(fx, fx->movies, "Faint Signal (2006)/Faint Signal (2006).mkv");
	arrived(fx, late, 24 * 7);
	report = pick_up(fx);
	g_assert_cmpuint(report.added, ==, 0);
	g_assert_cmpuint(report.left_out, ==, 1);
	g_assert_cmpstr(Q(fx, "SELECT reason FROM conversion_run_excluded WHERE run_id = %" G_GINT64_FORMAT
		" AND file_id = %" G_GINT64_FORMAT, run, late), ==, "already_efficient");
	/* Off: looked at again, nothing changes. */
	report = pick_up(fx);
	g_assert_cmpuint(report.added, ==, 0);
	g_assert_cmpuint(report.left_out, ==, 0);

	set(fx, AXIS_CONVERSION_SETTING_NO_CHECKS, "true");
	report = pick_up(fx);
	g_assert_cmpuint(report.added, ==, 1);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_excluded WHERE run_id = %" G_GINT64_FORMAT
		" AND file_id = %" G_GINT64_FORMAT, run, late), ==, 0);
	g_assert_cmpstr(Q(fx, "SELECT state FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT " AND file_id = %"
		G_GINT64_FORMAT, run, late), ==, "waiting");
	/* The first list's file stays out. */
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_excluded WHERE run_id = %" G_GINT64_FORMAT
		" AND file_id = %" G_GINT64_FORMAT " AND added_at IS NULL", run, early), ==, 1);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND file_id = %" G_GINT64_FORMAT, run, early), ==, 0);
	/* And once more: nothing changes. */
	report = pick_up(fx);
	g_assert_cmpuint(report.added, ==, 0);
	g_assert_cmpuint(report.left_out, ==, 0);
}

/* A new file a standing run left out: the id of the reason, or "". */
static const gchar *
left_out_as(
	Fixture *fx,
	gint64   run,
	gint64   file
){
	return Q(fx, "SELECT coalesce((SELECT reason FROM conversion_run_excluded WHERE run_id = %" G_GINT64_FORMAT
		" AND file_id = %" G_GINT64_FORMAT " AND added_at IS NOT NULL), '')", run, file);
}

/*
 * Spec (conversion-execution, add-unsure-conversions): Left out for a doubt
 * before the setting was on.  New files a standing run left out for each of
 * the four doubts are added at the next look once "Convert files Axis is not
 * sure of" is on, and are asked for in turn; one that is also already
 * efficient, one with dynamic HDR metadata and one that is Dolby Vision with
 * a doubt are left out once more, each for that, and are not looked at again;
 * one left out as already efficient before is not looked at at all, and with
 * no checks on besides, that setting reaches it.
 */
static void
test_standing_unsure_relook(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *title;
		const gchar *codec;
		gdouble      mbits;
		const gchar *change;	/* of its picture */
		const gchar *file;	/* of its file */
		const gchar *before;
		const gchar *after;	/* "": added */
	} cases[] = {
		{ "Copper Road (2002)", "h264", 12, "field_order = NULL", "interlaced = NULL", "field_order_unknown", "" },
		{ "Glass Orchard (2003)", "h264", 12, "hdr_format = NULL, hdr_uncertain = true, bit_depth = 10,"
			" pixel_format = 'yuv420p10le'", "hdr_format = NULL, hdr_uncertain = true", "hdr_uncertain", "" },
		{ "Paper Tide (2004)", "h264", 12, "bitrate = NULL", "bitrate = NULL", "facts_missing", "" },
		{ "Quiet Field (2005)", "h264", 12, "bitrate = bitrate * 3", "interlaced = false", "facts_inconsistent", "" },
		{ "Faint Signal (2006)", "hevc", 1.5, "field_order = NULL", "interlaced = NULL", "field_order_unknown",
			"already_efficient" },
		{ "Amber Coast (2007)", "h264", 12, "hdr_format = NULL, hdr_uncertain = true, color_transfer = 'smpte2084',"
			" hdr_note = 'Dynamic HDR metadata of an unrecognised kind is present.'",
			"hdr_format = NULL, hdr_uncertain = true", "hdr_uncertain", "hdr10plus" },
		{ "Silver Mill (2008)", "h264", 12, "hdr_format = 'dolby_vision', hdr_uncertain = true",
			"hdr_format = 'dolby_vision', hdr_uncertain = true", "hdr_uncertain", "dolby_vision" },
		{ "Hollow Pine (2009)", "hevc", 1.5, "field_order = 'progressive'", "interlaced = false", "already_efficient",
			"already_efficient" }
	};
	AxisConversionRunPickupReport report;
	g_autofree gchar *key_off = NULL;
	g_autofree gchar *key_on = NULL;
	g_autofree gchar *looked = NULL;
	gint64 files[G_N_ELEMENTS(cases)];
	gint64 run;
	guint added = 0;
	guint i;

	run = standing_idle(fx);
	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autofree gchar *rel = g_strdup_printf("%s/%s.mkv", cases[i].title, cases[i].title);

		put_video(fx, fx->movies, rel, cases[i].codec, cases[i].mbits, FALSE, -1, -1);
		settle(fx);
		files[i] = file_of(fx, fx->movies, rel);
		arrived(fx, files[i], 24 * 7);
		sql(fx, "UPDATE media_stream SET %s WHERE file_id = %" G_GINT64_FORMAT " AND kind = 'video'", cases[i].change,
			files[i]);
		sql(fx, "UPDATE media_info SET %s WHERE file_id = %" G_GINT64_FORMAT, cases[i].file, files[i]);
		added += cases[i].after[0] == '\0' ? 1 : 0;
	}
	report = pick_up(fx);
	g_assert_cmpuint(report.added, ==, 0);
	g_assert_cmpuint(report.left_out, ==, G_N_ELEMENTS(cases));
	for (i = 0; i < G_N_ELEMENTS(cases); i++)
		g_assert_cmpstr(left_out_as(fx, run, files[i]), ==, cases[i].before);
	/* Off: nothing is looked at again. */
	report = pick_up(fx);
	g_assert_cmpuint(report.added + report.left_out, ==, 0);

	key_off = axis_estimator_config_key(fx->estimator, NULL);
	set(fx, AXIS_CONVERSION_SETTING_UNSURE, "true");
	key_on = axis_estimator_config_key(fx->estimator, NULL);
	g_assert_cmpstr(key_off, !=, key_on);
	looked = g_strdup(Q(fx, "SELECT added_at::text FROM conversion_run_excluded WHERE file_id = %" G_GINT64_FORMAT,
		files[G_N_ELEMENTS(cases) - 1]));
	report = pick_up(fx);
	g_assert_cmpuint(report.added, ==, added);
	/* (The three with another reason; the last was not looked at.) */
	g_assert_cmpuint(report.left_out, ==, G_N_ELEMENTS(cases) - added - 1);
	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_assert_cmpstr(left_out_as(fx, run, files[i]), ==, cases[i].after);
		g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
			" AND file_id = %" G_GINT64_FORMAT, run, files[i]), ==, cases[i].after[0] == '\0' ? 1 : 0);
	}
	g_assert_cmpstr(Q(fx, "SELECT added_at::text FROM conversion_run_excluded WHERE file_id = %" G_GINT64_FORMAT,
		files[G_N_ELEMENTS(cases) - 1]), ==, looked);
	/* And no file is looked at again while it stays on. */
	for (i = 0; i < 2; i++) {
		report = pick_up(fx);
		g_assert_cmpuint(report.added + report.left_out, ==, 0);
	}
	/* The plan would refuse the dynamic metadata too: it is told of it. */
	{
		g_autoptr(GError) error = NULL;
		g_autoptr(AxisMediaInfo) info = NULL;
		AxisDbConn *conn = axis_db_pool_acquire(fx->t->pool, &error);

		g_assert_no_error(error);
		g_assert_true(axis_probe_load_info(conn, files[5], &info, &error));
		g_assert_no_error(error);
		axis_db_pool_release(fx->t->pool, conn);
		g_assert_cmpstr(((const AxisMediaStream *)g_ptr_array_index(info->streams, 0))->hdr_note, ==,
			AXIS_HDR_NOTE_DYNAMIC_OTHER);
	}
	/* Each is asked for and planned as the setting has it. */
	work_through(fx, run);
	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		if (cases[i].after[0] == '\0')
			g_assert_cmpstr(Q(fx, "SELECT state FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
				" AND file_id = %" G_GINT64_FORMAT, run, files[i]), ==, "done");
	}

	/* A file with no size cannot be counted at it: its reason comes back, so
	 * it is not looked at again. */
	arrived_movie(fx, "Misty Vale (2010)", 12);
	sql(fx, "UPDATE library_file SET size = 0 WHERE id = %" G_GINT64_FORMAT, files[6]);
	sql(fx, "UPDATE media_info SET file_size = 0, hdr_format = 'sdr', hdr_uncertain = false WHERE file_id = %"
		G_GINT64_FORMAT, files[6]);
	sql(fx, "UPDATE media_stream SET hdr_format = 'sdr', hdr_uncertain = false WHERE file_id = %" G_GINT64_FORMAT
		" AND kind = 'video'", files[6]);
	sql(fx, "UPDATE conversion_run_excluded SET reason = 'facts_missing' WHERE file_id = %" G_GINT64_FORMAT, files[6]);
	g_free(looked);
	looked = g_strdup(Q(fx, "SELECT added_at::text FROM conversion_run_excluded WHERE file_id = %" G_GINT64_FORMAT,
		files[6]));
	report = pick_up(fx);
	g_assert_cmpuint(report.added, ==, 1);
	g_assert_cmpuint(report.left_out, ==, 0);
	g_assert_cmpstr(Q(fx, "SELECT added_at::text FROM conversion_run_excluded WHERE file_id = %" G_GINT64_FORMAT,
		files[6]), ==, looked);
	sql(fx, "UPDATE library_file SET size = 1500000 WHERE id = %" G_GINT64_FORMAT, files[6]);
	sql(fx, "UPDATE media_info SET file_size = 1500000 WHERE file_id = %" G_GINT64_FORMAT, files[6]);

	/* No checks on besides: that setting's own reasons. */
	set(fx, AXIS_CONVERSION_SETTING_NO_CHECKS, "true");
	report = pick_up(fx);
	g_assert_cmpuint(report.added, ==, G_N_ELEMENTS(cases) - added);
	g_assert_cmpuint(report.left_out, ==, 0);
}

/*
 * Spec (conversion-execution, add-unsure-conversions): Counted at its own
 * size.  Five files of one kind came out far larger than the model said, so
 * a file of that kind is corrected; one whose facts do not add up is of the
 * same kind, and is listed at its own size, not left out as one that would
 * not shrink, and its figure is not one that others are corrected by.
 */
static void
test_list_unsure_own_size(Fixture *fx, gconstpointer data)
{
	gint64 series;
	gint64 first;
	gint64 run;
	gint64 quiet;
	guint i;

	for (i = 1; i <= 5; i++)
		episode(fx, "Glass Harbour", 1, (gint)i, 14.0 + i);
	movie(fx, "Copper Road (2002)", 12);
	movie(fx, "Quiet Field (2005)", 12);
	settle(fx);
	quiet = file_of(fx, fx->movies, "Quiet Field (2005)/Quiet Field (2005).mkv");
	sql(fx, "UPDATE media_stream SET bitrate = bitrate * 3 / 2 WHERE file_id = %" G_GINT64_FORMAT " AND kind = 'video'",
		quiet);
	series = identify_series(fx, "Glass Harbour", "Glass Harbour", 2018);
	first = make_run(fx, AXIS_CONVERSION_RUN_SERIES, NULL, 0, series, fx->space_saver);
	start(fx, first, AXIS_CONVERSION_TRIAL);
	step(fx);
	for (i = 0; i < 5; i++)
		done_at(fx, first, 0.7);

	set(fx, AXIS_CONVERSION_SETTING_UNSURE, "true");
	run = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND file_id <> %" G_GINT64_FORMAT " AND corrected_from = 5 AND kind = '%d/software/h264/1080p/high'", run, quiet,
		AXIS_ESTIMATE_MODEL_VERSION), ==, 1);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND file_id = %" G_GINT64_FORMAT " AND mid = size AND corrected_from IS NULL AND prior_mid IS NULL"
		" AND kind = '%d/software/h264/1080p/high'", run, quiet, AXIS_ESTIMATE_MODEL_VERSION), ==, 1);

	/* With no checks on besides, as that setting has it. */
	set(fx, AXIS_CONVERSION_SETTING_NO_CHECKS, "true");
	run = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND file_id = %" G_GINT64_FORMAT " AND corrected_from = 5 AND prior_mid = size", run, quiet), ==, 1);
}

/*
 * Spec (space-estimate, dvd-disc-folders): A DVD title whose frames repeat a
 * timestamp at a join is not converted.  Its import keeps the count with its
 * library file (library_file.equal_dts, written here as the import writes
 * it); a run's list leaves it out with the reason "Repeated timestamps from
 * a DVD", and one conversion asked for by hand, a trial or a replacement, is
 * refused at its eligibility gate with the same words: no encode is spent on
 * a file a conversion's check 5 would refuse.  A scan that finds it again,
 * at its path or moved, keeps the count; one that finds other content at
 * its path forgets it.
 */
static void
test_repeated_timestamps(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *from = g_build_filename(fx->disk, "Movies", "Lantern Hill (2001)", "Lantern Hill (2001).mkv",
		NULL);
	g_autofree gchar *to = g_build_filename(fx->disk, "Movies", "Lantern Hill (2001)", "Lantern Hill (2001) DVD.mkv",
		NULL);
	AxisConversionOutcome outcomes[2] = { AXIS_CONVERSION_TRIAL, AXIS_CONVERSION_REPLACE };
	gint64 lantern;
	gint64 copper;
	gint64 run;
	guint k;

	movie(fx, "Lantern Hill (2001)", 14);
	movie(fx, "Copper Road (2002)", 24);
	settle(fx);
	lantern = file_of(fx, fx->movies, "Lantern Hill (2001)/Lantern Hill (2001).mkv");
	copper = file_of(fx, fx->movies, "Copper Road (2002)/Copper Road (2002).mkv");
	sql(fx, "UPDATE library_file SET equal_dts = 3 WHERE id = %" G_GINT64_FORMAT, lantern);

	run = make_run(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, fx->space_saver);
	g_assert_cmpstr(Q(fx, "SELECT reason FROM conversion_run_excluded WHERE run_id = %" G_GINT64_FORMAT
		" AND file_id = %" G_GINT64_FORMAT, run, lantern), ==, "repeated_timestamps");
	g_assert_cmpint(reason_count(fx, run, "repeated_timestamps"), ==, 1);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND file_id = %" G_GINT64_FORMAT, run, lantern), ==, 0);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND file_id = %" G_GINT64_FORMAT, run, copper), ==, 1);
	g_assert_cmpstr(axis_conversion_run_reason_label("repeated_timestamps"), ==, "Repeated timestamps from a DVD");
	g_assert_nonnull(strstr(axis_conversion_run_reason_help("repeated_timestamps"), "Axis cannot convert it yet"));

	for (k = 0; k < G_N_ELEMENTS(outcomes); k++) {
		g_autoptr(AxisConversionPreview) preview = NULL;
		const AxisConversionGate *eligible = NULL;
		guint i;

		g_assert_true(axis_conversions_preview(fx->conv, lantern, fx->space_saver, outcomes[k], &preview, &error));
		g_assert_no_error(error);
		g_assert_false(preview->ok);
		for (i = 0; i < preview->gates->len; i++) {
			const AxisConversionGate *gate = g_ptr_array_index(preview->gates, i);

			if (g_strcmp0(gate->id, "eligible") == 0)
				eligible = gate;
		}
		g_assert_nonnull(eligible);
		g_assert_false(eligible->passed);
		g_assert_true(g_str_has_prefix(eligible->detail, "Repeated timestamps from a DVD: Axis assembled it from a "
			"DVD title"));
	}

	/* Found again unchanged, then moved within its folder: the same row
	 * and its count. */
	axis_scan_result_free(axis_test_library_scan_expect(fx->t, fx->movies, AXIS_SCAN_COMPLETE, AXIS_SCAN_REASON_NONE));
	g_assert_cmpint(N(fx, "SELECT equal_dts FROM library_file WHERE id = %" G_GINT64_FORMAT, lantern), ==, 3);
	g_assert_cmpint(g_rename(from, to), ==, 0);
	axis_scan_result_free(axis_test_library_scan_expect(fx->t, fx->movies, AXIS_SCAN_COMPLETE, AXIS_SCAN_REASON_NONE));
	g_assert_cmpint(file_of(fx, fx->movies, "Lantern Hill (2001)/Lantern Hill (2001) DVD.mkv"), ==, lantern);
	g_assert_cmpint(N(fx, "SELECT equal_dts FROM library_file WHERE id = %" G_GINT64_FORMAT, lantern), ==, 3);
	/* Other content at its path: forgotten. */
	axis_test_scenario_put(fx->disk, "Movies", "Lantern Hill (2001)/Lantern Hill (2001) DVD.mkv", 4096);
	axis_scan_result_free(axis_test_library_scan_expect(fx->t, fx->movies, AXIS_SCAN_COMPLETE, AXIS_SCAN_REASON_NONE));
	g_assert_cmpint(file_of(fx, fx->movies, "Lantern Hill (2001)/Lantern Hill (2001) DVD.mkv"), ==, lantern);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM library_file WHERE id = %" G_GINT64_FORMAT " AND equal_dts IS NULL",
		lantern), ==, 1);
}

/*
 * Spec (conversion-runs, dvd-disc-folders): A standing run leaves out a DVD
 * title whose frames repeat a timestamp, with that reason, when it arrives:
 * it is decided once, and not handed out.
 */
static void
test_standing_repeated_timestamps(Fixture *fx, gconstpointer data)
{
	AxisConversionRunPickupReport report;
	gint64 copper;
	gint64 run;

	run = standing_idle(fx);
	copper = arrived_movie(fx, "Copper Road (2002)", 24);
	sql(fx, "UPDATE library_file SET equal_dts = 2 WHERE id = %" G_GINT64_FORMAT, copper);
	report = pick_up(fx);
	g_assert_cmpuint(report.added, ==, 0);
	g_assert_cmpuint(report.left_out, ==, 1);
	g_assert_cmpstr(Q(fx, "SELECT reason FROM conversion_run_excluded WHERE run_id = %" G_GINT64_FORMAT
		" AND file_id = %" G_GINT64_FORMAT, run, copper), ==, "repeated_timestamps");
	g_assert_cmpint(reason_count(fx, run, "repeated_timestamps"), ==, 1);
	report = pick_up(fx);
	g_assert_cmpuint(report.added, ==, 0);
	g_assert_cmpuint(report.left_out, ==, 0);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE file_id = %" G_GINT64_FORMAT, copper), ==, 0);
}

/*
 * Spec (conversion-runs): A series' run waits for its own files only.  A
 * standing run of one series counts an episode identification has not looked
 * at in that series' folder as waiting, but not one in another series' folder,
 * which neither waits nor holds its mark.  A standing run of every TV folder
 * takes an identified episode while one identification has not looked at
 * waits (as with no details provider for series).
 */
static void
test_standing_series_waits(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisConversionRunPickupReport report;
	gint64 harbor;
	gint64 valley;
	gint64 third;
	gint64 fourth;
	gint64 run;

	episode(fx, "Harbor Lights", 1, 1, 14);
	episode(fx, "Harbor Lights", 1, 2, 14);
	settle(fx);
	harbor = identify_series(fx, "Harbor Lights", "Harbor Lights", 2019);
	prove(fx);
	run = make_standing(fx, AXIS_CONVERSION_RUN_SERIES, harbor, FALSE);
	start(fx, run, AXIS_CONVERSION_REPLACE);
	work_through(fx, run);

	episode(fx, "Quiet Valley", 1, 1, 14);
	settle(fx);
	valley = file_of(fx, fx->tv, "Quiet Valley/Season 01/Quiet Valley - S01E01.mkv");
	arrived(fx, valley, 50);
	episode(fx, "Harbor Lights", 1, 3, 14);
	settle(fx);
	third = file_of(fx, fx->tv, "Harbor Lights/Season 01/Harbor Lights - S01E03.mkv");
	arrived(fx, third, 50);
	report = pick_up(fx);
	g_assert_cmpuint(report.added, ==, 0);
	g_assert_cmpuint(report.held, ==, 1);
	g_assert_cmpint(N(fx, "SELECT standing_after FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), >=, valley);
	g_assert_cmpint(N(fx, "SELECT standing_after FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), <, third);

	/* Every TV folder: what is identified is taken, beside what waits. */
	g_assert_true(axis_conversion_runs_cancel(fx->runs, run, "alice", &error));
	g_assert_no_error(error);
	run = make_standing(fx, AXIS_CONVERSION_RUN_TV, 0, FALSE);
	start(fx, run, AXIS_CONVERSION_REPLACE);
	work_through(fx, run);
	episode(fx, "Quiet Valley", 1, 2, 14);
	episode(fx, "Harbor Lights", 1, 4, 14);
	settle(fx);
	arrived(fx, file_of(fx, fx->tv, "Quiet Valley/Season 01/Quiet Valley - S01E02.mkv"), 50);
	fourth = file_of(fx, fx->tv, "Harbor Lights/Season 01/Harbor Lights - S01E04.mkv");
	arrived(fx, fourth, 50);
	sql(fx, "INSERT INTO library_identity_file (file_id, identity_id, best, quality) SELECT %" G_GINT64_FORMAT ", id,"
		" false, 'webdl_1080p' FROM library_identity WHERE rel_path = 'Harbor Lights'", fourth);
	report = pick_up(fx);
	g_assert_cmpuint(report.added, ==, 1);
	g_assert_cmpuint(report.held, ==, 1);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT " AND file_id = %"
		G_GINT64_FORMAT, run, fourth), ==, 1);
}

/*
 * Spec (conversion-runs): A standing run that ended stays ended.  Adding the
 * files Axis keeps to a standing run that finished (its caps reached) is
 * refused with a plain sentence, not the database's refusal of a second
 * standing run, and the run stays finished.  The plan of a standing run that
 * meets another planned at the same moment is refused plainly too.
 */
static void
test_standing_ended(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gint64 again;
	gint64 run;

	movie(fx, "Lantern Hill (2001)", 12);
	movie(fx, "Copper Road (2002)", 24);
	settle(fx);
	keep_file(fx, file_of(fx, fx->movies, "Copper Road (2002)/Copper Road (2002).mkv"), FALSE);
	prove(fx);
	run = make_standing(fx, AXIS_CONVERSION_RUN_MOVIES, 0, FALSE);
	g_assert_cmpint(reason_count(fx, run, "kept"), ==, 1);
	start(fx, run, AXIS_CONVERSION_REPLACE);
	work_through(fx, run);
	/* Ended by its caps, as the pick-up ends one. */
	sql(fx, "UPDATE conversion_run SET state = 'finished', finished_at = now(), finish_text = 'Every file within its caps"
		" is done or was skipped.' WHERE id = %" G_GINT64_FORMAT, run);
	again = make_standing(fx, AXIS_CONVERSION_RUN_MOVIES, 0, FALSE);
	g_assert_cmpint(again, >, 0);

	g_assert_false(axis_conversion_runs_include_kept(fx->runs, run, TRUE, "bob", &error));
	g_assert_error(error, AXIS_CONVERSION_ERROR, AXIS_CONVERSION_ERROR_REFUSED);
	g_assert_nonnull(strstr(error->message, "This standing run has ended"));
	g_clear_error(&error);
	assert_state(fx, run, "finished");

	/* Planned at the same moment as another: refused plainly. */
	g_assert_true(axis_conversion_runs_cancel(fx->runs, again, "alice", &error));
	g_assert_no_error(error);
	sql(fx, "CREATE FUNCTION test_plan_race() RETURNS trigger LANGUAGE plpgsql AS $$ BEGIN"
		" IF NEW.standing AND NEW.created_by = 'alice' THEN"
		"  INSERT INTO conversion_run (revision_id, scope, scope_text, created_by, standing, standing_media, standing_roots)"
		"  VALUES (NEW.revision_id, 'movies', 'Every movie library folder', 'mallory', true, '{movies}', '{}'); END IF;"
		" RETURN NEW; END $$");
	sql(fx, "CREATE TRIGGER test_plan_race BEFORE INSERT ON conversion_run FOR EACH ROW EXECUTE FUNCTION"
		" test_plan_race()");
	g_assert_cmpint(plan_standing(fx, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, FALSE, &error), ==, 0);
	g_assert_error(error, AXIS_CONVERSION_ERROR, AXIS_CONVERSION_ERROR_REFUSED);
	g_assert_nonnull(strstr(error->message, "planned for these library folders at the same moment"));
	sql(fx, "DROP TRIGGER test_plan_race ON conversion_run");
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);

	AXIS_TEST_ADD_DB_CASE("/conversion-runs/order/fullest-volume", Fixture, NULL, test_order_fullest_volume);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/estimates/corrected", Fixture, NULL, test_estimates_corrected);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/projection", Fixture, NULL, test_projection);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/projection/share", Fixture, NULL, test_projection_share);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/order/available-space", Fixture, NULL, test_order_available_space);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/space/blocked", Fixture, NULL, test_space_blocked);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/projection/trials", Fixture, NULL, test_projection_trials);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/projection/counts-files", Fixture, NULL, test_projection_counts_files);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/estimates/corrected-not-worth", Fixture, NULL,
		test_estimates_corrected_not_worth);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/estimates/encoder-family", Fixture, NULL, test_estimates_encoder_family);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/not-smaller/skipped", Fixture, NULL, test_not_smaller_skipped);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/not-smaller/alike", Fixture, NULL, test_not_smaller_alike);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/not-smaller/corrects", Fixture, NULL, test_not_smaller_corrects);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/not-smaller/figures", Fixture, NULL, test_not_smaller_figures);

	AXIS_TEST_ADD_DB_CASE("/conversion-runs/kept/by-choice", Fixture, NULL, test_kept_by_choice);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/kept/trials-then-replace", Fixture, NULL, test_kept_trials_then_replace);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/kept/added-to-ready", Fixture, NULL, test_kept_added_to_ready);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/kept/added-later", Fixture, NULL, test_kept_added_later);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/kept/added-to-series", Fixture, NULL, test_kept_added_to_series);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/kept/claim-check-place", Fixture, NULL, test_kept_claim_check_place);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/kept/after-listing", Fixture, NULL, test_kept_after_listing);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/kept/added-to-replacing", Fixture, NULL, test_kept_added_to_replacing);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/kept/added-beyond-cap", Fixture, NULL, test_kept_added_beyond_cap);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/kept/add-fails", Fixture, NULL, test_kept_add_fails);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/kept/other-reasons", Fixture, NULL, test_kept_other_reasons);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/list/ranked", Fixture, NULL, test_list_ranked);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/list/series", Fixture, NULL, test_list_series);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/list/movie-title", Fixture, NULL, test_list_movie_title);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/list/scopes", Fixture, NULL, test_list_scopes);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/list/lost", Fixture, NULL, test_lost_list);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/list/analysed", Fixture, NULL, test_list_analysed);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/ask/one-at-a-time", Fixture, NULL, test_one_at_a_time);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/ask/series-together", Fixture, NULL, test_series_together);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/ask/series-started-first", Fixture, NULL, test_series_started_first);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/ask/skips", Fixture, NULL, test_skips);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/pause/failures", Fixture, NULL, test_failures_pause);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/pause/damaged-in-original-goes-on", Fixture, NULL,
		test_damaged_in_original_goes_on);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/pause/refusals", Fixture, NULL, test_refusals_pause);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/pause/crash", Fixture, NULL, test_crash_pause);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/pause/verdict", Fixture, NULL, test_verdict_pause);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/pause/verdict-accepted", Fixture, NULL, test_verdict_accepted_then_withdrawn);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/pause/bad-trial", Fixture, NULL, test_bad_trial);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/wait/no-worker", Fixture, NULL, test_no_worker_waits);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/wait/no-worker-says-why", Fixture, NULL, test_no_worker_says_why);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/wait/read-only", Fixture, NULL, test_read_only_waits);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/wait/offline", Fixture, NULL, test_offline_volume);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/wait/full", Fixture, NULL, test_full_volume);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/wait/restart", Fixture, NULL, test_restart);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/wait/window", Fixture, NULL, test_window);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/trials-then-replace", Fixture, NULL, test_trials_then_replace);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/caps", Fixture, NULL, test_caps);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/cancel-during-list", Fixture, NULL, test_cancel_during_list);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/pause-and-cancel", Fixture, NULL, test_pause_and_cancel);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/estimates", Fixture, NULL, test_estimates_and_reality);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/wait/in-flight-volume-without-worker", Fixture, NULL,
		test_in_flight_volume_without_worker);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/ask/not-judged-asked-again", Fixture, NULL, test_not_judged_asked_again);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/list/kept", Fixture, NULL, test_list_kept);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/ask/link-after-stop",Fixture, NULL, test_link_after_stop);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/pause/bad-trial-set-aside", Fixture, NULL, test_bad_trial_set_aside);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/pause/marks", Fixture, NULL, test_marks);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/standing/quiet", Fixture, NULL, test_standing_quiet);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/standing/settling", Fixture, NULL, test_standing_settling);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/standing/decided-once", Fixture, NULL, test_standing_decided_once);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/standing/overlap", Fixture, NULL, test_standing_overlap);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/standing/rules", Fixture, NULL, test_standing_rules);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/standing/idle-cost", Fixture, NULL, test_standing_idle_cost);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/standing/held", Fixture, NULL, test_standing_held);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/standing/series", Fixture, NULL, test_standing_series);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/standing/folders", Fixture, NULL, test_standing_folders);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/standing/held-bulk", Fixture, NULL, test_standing_held_bulk);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/standing/caps-added", Fixture, NULL, test_standing_caps_added);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/standing/off-with-files", Fixture, NULL, test_standing_off_with_files);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/standing/wake", Fixture, NULL, test_standing_wake);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/standing/handout", Fixture, NULL, test_standing_handout);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/standing/movie-out", Fixture, NULL, test_standing_movie_out);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/standing/pinned", Fixture, NULL, test_standing_pinned);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/standing/no-checks-relook", Fixture, NULL,
		test_standing_no_checks_relook);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/standing/unsure-relook", Fixture, NULL, test_standing_unsure_relook);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/list/unsure-own-size", Fixture, NULL, test_list_unsure_own_size);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/list/repeated-timestamps", Fixture, NULL, test_repeated_timestamps);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/standing/repeated-timestamps", Fixture, NULL,
		test_standing_repeated_timestamps);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/standing/series-waits", Fixture, NULL, test_standing_series_waits);
	AXIS_TEST_ADD_DB_CASE("/conversion-runs/standing/ended", Fixture, NULL, test_standing_ended);
	return g_test_run();
}
