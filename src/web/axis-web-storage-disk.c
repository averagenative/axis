/*
 * axis-web-storage-disk.c - a disk's page, for a disk that is filling up:
 * saving space on it, what will add to it, and its largest files
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Three cards under the state of a disk (disk-space-view):
 *
 *  - Save space on this disk (administrators): a link to the plan of a
 *    conversion run with the disk's movie, TV and other library folders
 *    ticked, the runs not over that reach one of them, and what the latest
 *    Space savings figures project for the disk.  Nothing new is
 *    estimated.
 *  - What will add to this disk: the series whose library folder is on the
 *    disk with monitored episodes that have no file, and the monitored
 *    movies set to the disk that have no file.  An import places a title's
 *    new file in the library folder the title is set to (series.root_id,
 *    movie.root_id), in the title's own folder there, whatever disk its
 *    other files are on: so the title's library folder decides, never
 *    where its files are now.  A count, never a size: Axis does not know
 *    how big a file is until it is downloaded.
 *  - Largest files on this disk: read-only, each named by its movie or
 *    series where it has one, and whether it is pinned.
 *
 * Everything is read on the page's worker thread in one transaction, in a
 * fixed number of statements, each with a LIMIT (or one row): nothing is
 * read a row at a time.  Each statement runs under a statement timeout and
 * each card's reads under their own savepoint, so a read that fails or
 * runs out of time costs that card only; it says so, the failure is logged
 * and the rest of the page is shown.  Once the reads have taken longer than
 * DISK_BUDGET_US in all, the cards not yet read are left unread.
 */

#include "web/axis-web-storage-private.h"

#include <string.h>

#include "db/axis-db-conn.h"
#include "library/axis-library-name.h"
#include "modules/movies/axis-movies.h"
#include "modules/tv/axis-tv.h"
#include "transcode/axis-conversion.h"
#include "transcode/axis-conversion-run.h"
#include "transcode/axis-estimator.h"
#include "web/axis-web-private.h"

#define ADD axis_web_storage_add

/* How long each statement of a disk's page may take (statement_timeout is
 * per statement), and how long its reads may take in all: a card is not
 * started after that, so the page holds a pool connection and a task slot
 * for about the budget and one statement. */
#define DISK_TIMEOUT    "5s"
#define DISK_BUDGET_US  (6 * G_USEC_PER_SEC)

/* A conversion run takes at most this many library folders. */
#define RUN_MAX_ROOTS 64

/* The series of "What will add to this disk" shown at most, and the largest
 * files. */
#define SERIES_CAP   20
#define LARGEST_CAP  25

/* Runs not over that reach the disk, and profiles of the estimate, shown at
 * most. */
#define RUNS_CAP      4
#define ESTIMATES_CAP 6

/* When tv.air_delay is not declared (the TV module is not registered). */
#define AIR_DELAY_FALLBACK_S 3600

/* ── What is read ───────────────────────────────────────────────── */

typedef struct
{
	gint64  id;
	gchar  *title;
	gint    year;
	gint64  missing;	/* monitored, aired, no file */
	gint64  to_air;		/* monitored, not aired yet (or no air date), no file */
	gchar  *next_air;	/* (nullable) the first air date after today */
} DiskSeries;

typedef struct
{
	gint64   file_id;
	gint64   size;
	gchar   *name;	/* the file's name, as stored */
	gboolean pinned_links;
	gboolean pinned_downloads;
	gchar   *href;	/* (nullable) its movie's or series' page */
	gchar   *label;	/* (nullable) its movie or series, with the episode */
} DiskFile;

typedef struct
{
	gint64  id;
	gchar  *state;
	gchar  *scope_text;
} DiskRun;

typedef struct
{
	gchar  *slug;
	gchar  *name;
	gint    number;
	gint64  files;
	gint64  bytes;
	gint64  low;
	gint64  mid;
	gint64  high;
	gint64  taken_us;
} DiskEstimate;

struct _AxisWebStorageDisk
{
	gboolean   tv;
	gboolean   movies;
	gboolean   save;
	gboolean   estimate;
	gboolean   coming_failed;	/* a card's reads failed: it says so */
	gboolean   largest_failed;
	gboolean   save_failed;
	gboolean   too_many_roots;	/* more video folders than a run takes */
	gint64     series_held;		/* series, and their episodes, left out because they are held */
	gint64     episodes_held;
	gint64     movies_held;
	gchar     *aired;	/* the last day whose episodes have aired */
	GPtrArray *series;	/* DiskSeries, at most SERIES_CAP */
	gint64     series_total;
	gint64     missing_total;
	gint64     to_air_total;
	gint64     movies_wanted;
	GPtrArray *largest;	/* DiskFile */
	GPtrArray *runs;	/* DiskRun */
	GPtrArray *estimates;	/* DiskEstimate */
};

static void
disk_series_free(gpointer data)
{
	DiskSeries *s = data;

	g_free(s->title);
	g_free(s->next_air);
	g_free(s);
}

static void
disk_file_free(gpointer data)
{
	DiskFile *f = data;

	g_free(f->name);
	g_free(f->href);
	g_free(f->label);
	g_free(f);
}

static void
disk_run_free(gpointer data)
{
	DiskRun *r = data;

	g_free(r->state);
	g_free(r->scope_text);
	g_free(r);
}

static void
disk_estimate_free(gpointer data)
{
	DiskEstimate *e = data;

	g_free(e->slug);
	g_free(e->name);
	g_free(e);
}

void
axis_web_storage_disk_free(AxisWebStorageDisk *disk)
{
	if (disk == NULL)
		return;
	g_free(disk->aired);
	g_clear_pointer(&disk->series, g_ptr_array_unref);
	g_clear_pointer(&disk->largest, g_ptr_array_unref);
	g_clear_pointer(&disk->runs, g_ptr_array_unref);
	g_clear_pointer(&disk->estimates, g_ptr_array_unref);
	g_free(disk);
}

static gint64
int_at(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	gint64 value = 0;

	axis_db_result_get_int64(result, row, column, &value);
	return value;
}

static gboolean
bool_at(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	gboolean value = FALSE;

	axis_db_result_get_boolean(result, row, column, &value);
	return value;
}

static gchar *
text_at(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	return g_strdup(axis_db_result_get_text(result, row, column));
}

static gboolean
module_on(
	AxisWebStorage *self,
	const gchar    *id
){
	AxisModuleRegistry *registry = self->web != NULL ? axis_web_get_registry(self->web) : NULL;

	return registry != NULL && axis_module_registry_is_enabled(registry, id);
}

AxisWebStorageDisk *
axis_web_storage_disk_new(
	AxisWebStorage *self,
	gboolean        admin
){
	AxisWebStorageDisk *disk = g_new0(AxisWebStorageDisk, 1);

	/* Asked on the main loop, where the modules' switches are read. */
	disk->tv = module_on(self, AXIS_TV_MODULE_ID);
	disk->movies = module_on(self, AXIS_MOVIES_MODULE_ID);
	disk->save = admin && module_on(self, AXIS_CONVERSION_MODULE_ID);
	disk->estimate = disk->save && module_on(self, AXIS_ESTIMATE_MODULE_ID);
	return disk;
}

/* The last day whose episodes have aired, as the TV module counts it: the
 * start of the air date (UTC) plus tv.air_delay has passed. */
static gchar *
aired_day(AxisWebStorage *self)
{
	AxisSettings *settings = axis_storage_get_settings(self->storage);
	gint64 delay = AIR_DELAY_FALLBACK_S;
	g_autoptr(GDateTime) day = NULL;

	if (settings != NULL && axis_settings_lookup(settings, AXIS_TV_SETTING_AIR_DELAY, NULL) != NULL)
		delay = axis_settings_get_duration(settings, AXIS_TV_SETTING_AIR_DELAY);
	day = g_date_time_new_from_unix_utc(g_get_real_time() / G_USEC_PER_SEC - MAX(delay, 0));
	return day != NULL ? g_date_time_format(day, "%Y-%m-%d") : g_strdup("1970-01-01");
}

/*
 * The series whose library folder is on the volume ($1) with monitored
 * episodes that are not gone, not held and have no file in the library: how many
 * aired (by $2, the last aired day; a date on or before 1970-01-01 is a
 * placeholder, not an air date) and how many have not, the first air date
 * after $2, and over every such series their number and sums.  The order:
 * a series with an aired episode missing first, the one whose latest
 * missing episode aired most recently first (it is the one being sought
 * now, and a new release is found sooner than an old one), then the others
 * by their next air date, the soonest first, those with no date last.  The
 * episodes are read once for the series on the volume (series_root,
 * series_episode_number) and their files joined; at most $3 rows.  A held
 * series or episode (search_hold set: brought over from an arr app, and
 * Axis does not search for it until a person starts searching) is left out,
 * as the TV module's searches leave it out (axis_tv_hold_stops()); held_select
 * counts it.
 */
static const gchar series_select[] =
	"WITH s AS MATERIALIZED (SELECT se.id FROM series se JOIN library_root r ON r.id = se.root_id"
	"   WHERE r.volume_id = $1::bigint AND coalesce(se.search_hold, '') = ''),"
	" e AS (SELECT e.series_id, e.air_date,"
	"   coalesce(e.air_date > DATE '1970-01-01' AND e.air_date <= $2::date, false) AS aired"
	"   FROM series_episode e WHERE e.series_id IN (SELECT s.id FROM s) AND e.gone_at IS NULL AND e.monitored"
	"   AND coalesce(e.search_hold, '') = '' AND NOT EXISTS (SELECT 1 FROM series_file_episode sfe JOIN series_file sf ON sf.file_id = sfe.file_id"
	"    JOIN library_file lf ON lf.id = sf.file_id AND lf.state = 'present' WHERE sfe.episode_id = e.id)),"
	" g AS (SELECT e.series_id, count(*) FILTER (WHERE e.aired) AS missing,"
	"   count(*) FILTER (WHERE NOT e.aired) AS to_air, max(e.air_date) FILTER (WHERE e.aired) AS last_missing,"
	"   min(e.air_date) FILTER (WHERE e.air_date > $2::date) AS next_air FROM e GROUP BY e.series_id)"
	" SELECT g.series_id, t.title, coalesce(t.year, 0), g.missing, g.to_air, g.next_air::text,"
	"  count(*) OVER (), sum(g.missing) OVER (), sum(g.to_air) OVER ()"
	" FROM g JOIN series se ON se.id = g.series_id JOIN meta_title t ON t.id = se.title_id"
	" ORDER BY g.missing > 0 DESC, g.last_missing DESC NULLS LAST, g.next_air NULLS LAST, t.title, g.series_id"
	" LIMIT $3::integer";

/* The monitored movies set to a library folder on the volume with no file
 * in the library and not held (axis_movie_hold_stops()): one row. */
static const gchar movies_select[] =
	"SELECT count(*) FROM movie m JOIN library_root r ON r.id = m.root_id"
	" WHERE r.volume_id = $1::bigint AND m.monitored AND coalesce(m.search_hold, '') = ''"
	" AND NOT EXISTS (SELECT 1 FROM movie_file mf JOIN library_file lf ON lf.id = mf.file_id"
	"  AND lf.state = 'present' WHERE mf.movie_id = m.id)";

/* What is held and so not counted: the volume's ($1) series that are held
 * and still miss a monitored episode, the monitored episodes with no file
 * that are held on their own in a series that is not, and the monitored
 * movies with no file that are held: one row. */
static const gchar held_select[] =
	"SELECT"
	" (SELECT count(*) FROM series se JOIN library_root r ON r.id = se.root_id"
	"  WHERE r.volume_id = $1::bigint AND coalesce(se.search_hold, '') <> '' AND EXISTS (SELECT 1 FROM series_episode e"
	"   WHERE e.series_id = se.id AND e.gone_at IS NULL AND e.monitored AND NOT EXISTS (SELECT 1 FROM"
	"    series_file_episode sfe JOIN series_file sf ON sf.file_id = sfe.file_id JOIN library_file lf ON lf.id = sf.file_id"
	"    AND lf.state = 'present' WHERE sfe.episode_id = e.id))),"
	" (SELECT count(*) FROM series_episode e JOIN series se ON se.id = e.series_id JOIN library_root r ON r.id = se.root_id"
	"  WHERE r.volume_id = $1::bigint AND coalesce(se.search_hold, '') = '' AND coalesce(e.search_hold, '') <> ''"
	"  AND e.gone_at IS NULL AND e.monitored AND NOT EXISTS (SELECT 1 FROM series_file_episode sfe JOIN series_file sf"
	"   ON sf.file_id = sfe.file_id JOIN library_file lf ON lf.id = sf.file_id AND lf.state = 'present'"
	"   WHERE sfe.episode_id = e.id)),"
	" (SELECT count(*) FROM movie m JOIN library_root r ON r.id = m.root_id"
	"  WHERE r.volume_id = $1::bigint AND m.monitored AND coalesce(m.search_hold, '') <> '' AND NOT EXISTS"
	"   (SELECT 1 FROM movie_file mf JOIN library_file lf ON lf.id = mf.file_id AND lf.state = 'present'"
	"    WHERE mf.movie_id = m.id))";

/*
 * The largest files of the volume's library folders ($1, their ids: a
 * downloads folder holds downloads, not the library), first chosen alone,
 * at most $2, then named: by the movie or series it is linked to, else by
 * the title its folder was identified as; with the first episode it holds
 * and how many.  The files of the folders are read first, unordered and
 * materialized (the root_id prefix of library_file_path_idx), and the top
 * is taken from them: the work is the disk's own files, never the library's
 * (library_file_size_idx covers every disk, and a scan of it down from the
 * largest reads every larger file of the other disks first).
 */
static const gchar largest_select[] =
	"WITH f AS MATERIALIZED (SELECT lf.id, lf.size, lf.rel_path, lf.pinned_links, lf.pinned_downloads"
	"   FROM library_file lf WHERE lf.root_id = ANY ($1::bigint[]) AND lf.state = 'present'),"
	" top AS MATERIALIZED (SELECT * FROM f ORDER BY f.size DESC, f.id DESC LIMIT $2::integer)"
	" SELECT top.id, top.size, top.rel_path, top.pinned_links, top.pinned_downloads,"
	"  mt.id, mt.title, coalesce(mt.year, 0), se.id, st.id, st.title, coalesce(st.year, 0),"
	"  (SELECT 'S' || lpad(e.season_number::text, 2, '0') || 'E' || lpad(e.number::text, 2, '0')"
	"   FROM series_file_episode sfe JOIN series_episode e ON e.id = sfe.episode_id WHERE sfe.file_id = top.id"
	"   ORDER BY e.season_number, e.number LIMIT 1),"
	"  (SELECT count(*) FROM series_file_episode sfe WHERE sfe.file_id = top.id),"
	"  it.id, it.title, coalesce(it.year, 0)"
	" FROM top"
	" LEFT JOIN movie_file mf ON mf.file_id = top.id LEFT JOIN movie mv ON mv.id = mf.movie_id"
	" LEFT JOIN meta_title mt ON mt.id = mv.title_id"
	" LEFT JOIN series_file sf ON sf.file_id = top.id LEFT JOIN series se ON se.id = sf.series_id"
	" LEFT JOIN meta_title st ON st.id = se.title_id"
	" LEFT JOIN library_identity_file lif ON lif.file_id = top.id"
	" LEFT JOIN library_identity li ON li.id = lif.identity_id AND li.state = 'linked'"
	" LEFT JOIN meta_title it ON it.id = li.title_id"
	" ORDER BY top.size DESC, top.id DESC";

/* The runs not over that reach a library folder of the volume: a run of
 * chosen folders sharing one ($1, the volume's video folders); a standing
 * run of every movie or TV folder that has one of them among the folders it
 * reached when it was planned (standing_roots: a folder added after is
 * not in it until the run looks again); a run of every movie or TV folder
 * that is not standing, which made its list when it was planned, when the
 * volume had a folder of that kind then ($2, the volume); the newest first,
 * at most $3. */
static const gchar runs_select[] =
	"SELECT cr.id, cr.state, cr.scope_text FROM conversion_run cr"
	" WHERE cr.state IN ('listing', 'ready', 'running', 'idle', 'paused')"
	" AND ((cr.scope = 'roots' AND cr.root_ids && $1::bigint[])"
	"  OR (cr.scope IN ('movies', 'tv') AND CASE WHEN cr.standing THEN cr.standing_roots && $1::bigint[]"
	"   ELSE EXISTS (SELECT 1 FROM library_root lr WHERE lr.volume_id = $2::bigint AND lr.media_type = cr.scope"
	"    AND lr.created_at <= cr.created_at) END))"
	" ORDER BY cr.id DESC LIMIT $3::integer";

/* What the latest Space savings figures project for the volume ($1, as the
 * figures' dimension), by profile, the largest saving first, at most $2. */
static const gchar estimates_select[] =
	"SELECT p.slug, r.name, r.number, f.paths, f.bytes, f.low, f.mid, f.high,"
	" (extract(epoch FROM s.taken_at) * 1000000)::bigint"
	" FROM (SELECT es.id, es.taken_at FROM estimate_snapshot es ORDER BY es.taken_at DESC, es.id DESC LIMIT 1) s"
	" JOIN estimate_fact f ON f.snapshot_id = s.id AND f.report = 'volume' AND f.dim = $1::text"
	" JOIN conversion_profile_revision r ON r.id = f.revision_id JOIN conversion_profile p ON p.id = r.profile_id"
	" WHERE f.paths > 0 ORDER BY f.bytes - f.mid DESC, p.slug LIMIT $2::integer";

static gboolean
is_video_root(const AxisRootInfo *root)
{
	return root->media_type == AXIS_MEDIA_MOVIES || root->media_type == AXIS_MEDIA_TV ||
		root->media_type == AXIS_MEDIA_OTHER;
}

/* The last segment of a stored path, as it is shown: through
 * axis_library_name_display(), as every page shows a file's name. */
static gchar *
file_name(const gchar *rel_path)
{
	const gchar *slash = rel_path != NULL ? strrchr(rel_path, '/') : NULL;

	if (rel_path == NULL)
		return g_strdup("");
	return axis_library_name_display(slash != NULL ? slash + 1 : rel_path);
}

static gchar *
title_text(
	const gchar *title,
	gint         year
){
	return year > 0 ? g_strdup_printf("%s (%d)", title, year) : g_strdup(title);
}

static void
read_largest(
	AxisWebStorageDisk *disk,
	AxisDbResult       *result
){
	guint i;

	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		DiskFile *f = g_new0(DiskFile, 1);

		f->file_id = int_at(result, i, 0);
		f->size = int_at(result, i, 1);
		f->name = file_name(axis_db_result_get_text(result, i, 2));
		f->pinned_links = bool_at(result, i, 3);
		f->pinned_downloads = bool_at(result, i, 4);
		if (!axis_db_result_is_null(result, i, 5)) {
			f->href = g_strdup_printf("/title/%" G_GINT64_FORMAT, int_at(result, i, 5));
			f->label = title_text(axis_db_result_get_text(result, i, 6), (gint)int_at(result, i, 7));
		} else if (!axis_db_result_is_null(result, i, 8) && !axis_db_result_is_null(result, i, 10)) {
			g_autofree gchar *series = title_text(axis_db_result_get_text(result, i, 10),
				(gint)int_at(result, i, 11));
			const gchar *episode = axis_db_result_get_text(result, i, 12);
			gint64 episodes = int_at(result, i, 13);

			/* The series' page while TV is on, else its title's page. */
			f->href = disk->tv ? g_strdup_printf("/series/%" G_GINT64_FORMAT, int_at(result, i, 8)) :
				g_strdup_printf("/title/%" G_GINT64_FORMAT, int_at(result, i, 9));
			if (episode == NULL)
				f->label = g_steal_pointer(&series);
			else if (episodes > 1)
				f->label = g_strdup_printf("%s, %s and %" G_GINT64_FORMAT " more episode%s", series, episode,
					episodes - 1, episodes == 2 ? "" : "s");
			else
				f->label = g_strdup_printf("%s, %s", series, episode);
		} else if (!axis_db_result_is_null(result, i, 14)) {
			f->href = g_strdup_printf("/title/%" G_GINT64_FORMAT, int_at(result, i, 14));
			f->label = title_text(axis_db_result_get_text(result, i, 15), (gint)int_at(result, i, 16));
		}
		g_ptr_array_add(disk->largest, f);
	}
}

typedef struct
{
	AxisDbConn         *conn;
	gint64              volume_id;
	const gchar        *id;	/* volume_id as text */
	GPtrArray          *roots;
	AxisWebStorageDisk *disk;
} ReadCtx;

/* ids as a PostgreSQL array literal: "{1,2}". */
static void
ids_add(
	GString *ids,
	gint64   id
){
	g_string_append_printf(ids, "%s%" G_GINT64_FORMAT, ids->len > 1 ? "," : "", id);
}

static gboolean
read_coming(
	ReadCtx *ctx,
	GError **error
){
	AxisDbConn *conn = ctx->conn;
	const gchar *id = ctx->id;
	AxisWebStorageDisk *disk = ctx->disk;
	g_autofree gchar *series_cap = g_strdup_printf("%d", SERIES_CAP);
	const gchar *params[3];
	guint i;

	if (disk->tv) {
		g_autoptr(AxisDbResult) result = NULL;

		params[0] = id;
		params[1] = disk->aired;
		params[2] = series_cap;
		if (!axis_db_conn_exec(conn, series_select, 3, params, &result, error))
			return FALSE;
		for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
			DiskSeries *s = g_new0(DiskSeries, 1);

			s->id = int_at(result, i, 0);
			s->title = text_at(result, i, 1);
			s->year = (gint)int_at(result, i, 2);
			s->missing = int_at(result, i, 3);
			s->to_air = int_at(result, i, 4);
			s->next_air = text_at(result, i, 5);
			if (i == 0) {
				disk->series_total = int_at(result, i, 6);
				disk->missing_total = int_at(result, i, 7);
				disk->to_air_total = int_at(result, i, 8);
			}
			g_ptr_array_add(disk->series, s);
		}
	}
	if (disk->movies) {
		g_autoptr(AxisDbResult) result = NULL;

		params[0] = id;
		if (!axis_db_conn_exec(conn, movies_select, 1, params, &result, error))
			return FALSE;
		disk->movies_wanted = int_at(result, 0, 0);
	}
	{
		g_autoptr(AxisDbResult) result = NULL;

		params[0] = id;
		if (!axis_db_conn_exec(conn, held_select, 1, params, &result, error))
			return FALSE;
		disk->series_held = disk->tv ? int_at(result, 0, 0) : 0;
		disk->episodes_held = disk->tv ? int_at(result, 0, 1) : 0;
		disk->movies_held = disk->movies ? int_at(result, 0, 2) : 0;
	}
	return TRUE;
}

static gboolean
read_largest_files(
	ReadCtx *ctx,
	GError **error
){
	GPtrArray *roots = ctx->roots;
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(GString) ids = g_string_new("{");
	g_autofree gchar *largest_cap = g_strdup_printf("%d", LARGEST_CAP);
	const gchar *params[2];
	guint i;

	/* A disk with no library folder but a downloads folder has no library
	 * file: nothing to read. */
	for (i = 0; roots != NULL && i < roots->len; i++) {
		const AxisRootInfo *root = g_ptr_array_index(roots, i);

		if (root->media_type != AXIS_MEDIA_DOWNLOADS)
			ids_add(ids, root->id);
	}
	if (ids->len == 1)
		return TRUE;
	g_string_append_c(ids, '}');
	params[0] = ids->str;
	params[1] = largest_cap;
	if (!axis_db_conn_exec(ctx->conn, largest_select, 2, params, &result, error))
		return FALSE;
	read_largest(ctx->disk, result);
	return TRUE;
}

static gboolean
read_save(
	ReadCtx *ctx,
	GError **error
){
	AxisDbConn *conn = ctx->conn;
	const gchar *id = ctx->id;
	GPtrArray *roots = ctx->roots;
	AxisWebStorageDisk *disk = ctx->disk;
	const gchar *params[3];
	guint i;

	{
		g_autoptr(AxisDbResult) result = NULL;
		g_autoptr(GString) ids = g_string_new("{");
		g_autofree gchar *cap = g_strdup_printf("%d", RUNS_CAP);
		guint video = 0;

		for (i = 0; roots != NULL && i < roots->len; i++) {
			const AxisRootInfo *root = g_ptr_array_index(roots, i);

			if (!is_video_root(root))
				continue;
			ids_add(ids, root->id);
			video++;
		}
		g_string_append_c(ids, '}');
		disk->too_many_roots = video > RUN_MAX_ROOTS;
		params[0] = ids->str;
		params[1] = id;
		params[2] = cap;
		if (!axis_db_conn_exec(conn, runs_select, 3, params, &result, error))
			return FALSE;
		for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
			DiskRun *r = g_new0(DiskRun, 1);

			r->id = int_at(result, i, 0);
			r->state = text_at(result, i, 1);
			r->scope_text = text_at(result, i, 2);
			g_ptr_array_add(disk->runs, r);
		}
	}
	if (disk->estimate) {
		g_autoptr(AxisDbResult) result = NULL;
		g_autofree gchar *cap = g_strdup_printf("%d", ESTIMATES_CAP);

		params[0] = id;
		params[1] = cap;
		if (!axis_db_conn_exec(conn, estimates_select, 2, params, &result, error))
			return FALSE;
		for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
			DiskEstimate *e = g_new0(DiskEstimate, 1);

			e->slug = text_at(result, i, 0);
			e->name = text_at(result, i, 1);
			e->number = (gint)int_at(result, i, 2);
			e->files = int_at(result, i, 3);
			e->bytes = int_at(result, i, 4);
			e->low = int_at(result, i, 5);
			e->mid = int_at(result, i, 6);
			e->high = int_at(result, i, 7);
			e->taken_us = int_at(result, i, 8);
			g_ptr_array_add(disk->estimates, e);
		}
	}
	return TRUE;
}

/* One card's reads under their own savepoint: a failure (a statement that
 * ran out of time included) rolls back to it and costs that card only.  The
 * failure is logged, with the volume; the viewer is shown a fixed sentence. */
static void
guarded(
	ReadCtx     *ctx,
	const gchar *card,
	gint64       started,
	gboolean    *failed,
	gboolean   (*read)(ReadCtx *, GError **)
){
	AxisDbConn *conn = ctx->conn;
	gint64 volume_id = ctx->volume_id;
	GError *error = NULL;

	if (g_get_monotonic_time() - started > DISK_BUDGET_US) {
		g_warning("The page of volume %" G_GINT64_FORMAT " left its %s card unread: the reads took longer than %d "
			"seconds", volume_id, card, (gint)(DISK_BUDGET_US / G_USEC_PER_SEC));
		*failed = TRUE;
		return;
	}
	if (axis_db_conn_exec(conn, "SAVEPOINT disk_card", 0, NULL, NULL, &error) && read(ctx, &error) && axis_db_conn_exec(conn, "RELEASE SAVEPOINT disk_card", 0, NULL, NULL, &error))
		return;
	g_warning("The page of volume %" G_GINT64_FORMAT " could not read its %s card: %s", volume_id, card,
		error != NULL ? error->message : "a read failed");
	g_clear_error(&error);
	*failed = TRUE;
	axis_db_conn_exec(conn, "ROLLBACK TO SAVEPOINT disk_card", 0, NULL, NULL, NULL);
}

void
axis_web_storage_disk_read(
	AxisWebStorage     *self,
	gint64              volume_id,
	GPtrArray          *roots,
	AxisWebStorageDisk *disk
){
	AxisDbPool *pool = axis_storage_get_pool(self->storage);
	AxisDbConn *conn;
	GError *local = NULL;
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, volume_id);
	gint64 started = g_get_monotonic_time();
	ReadCtx ctx = { NULL, volume_id, id, roots, disk };

	disk->aired = aired_day(self);
	disk->series = g_ptr_array_new_with_free_func(disk_series_free);
	disk->largest = g_ptr_array_new_with_free_func(disk_file_free);
	disk->runs = g_ptr_array_new_with_free_func(disk_run_free);
	disk->estimates = g_ptr_array_new_with_free_func(disk_estimate_free);
	conn = pool != NULL ? axis_db_pool_acquire(pool, &local) : NULL;
	if (conn == NULL) {
		g_warning("The page of volume %" G_GINT64_FORMAT " has no database: %s", volume_id,
			local != NULL ? local->message : "there is none");
		g_clear_error(&local);
		disk->coming_failed = disk->largest_failed = disk->save_failed = TRUE;
		return;
	}
	ctx.conn = conn;
	/* One transaction; each statement is cancelled by the server when it
	 * runs out of time, and costs the card it belongs to only. */
	if (!axis_db_conn_begin(conn, &local) ||
	    !axis_db_conn_exec(conn, "SET LOCAL statement_timeout = '" DISK_TIMEOUT "'", 0, NULL, NULL, &local)) {
		g_warning("The page of volume %" G_GINT64_FORMAT " could not start its reads: %s", volume_id,
			local != NULL ? local->message : "a read failed");
		g_clear_error(&local);
		axis_db_conn_rollback(conn, NULL);
		disk->coming_failed = disk->largest_failed = disk->save_failed = TRUE;
		axis_db_pool_release(pool, conn);
		return;
	}
	if (disk->tv || disk->movies)
		guarded(&ctx, "what will add", started, &disk->coming_failed, read_coming);
	guarded(&ctx, "largest files", started, &disk->largest_failed, read_largest_files);
	if (disk->save)
		guarded(&ctx, "save space", started, &disk->save_failed, read_save);
	if (!axis_db_conn_commit(conn, &local)) {
		g_warning("The page of volume %" G_GINT64_FORMAT " could not end its reads: %s", volume_id,
			local != NULL ? local->message : "a read failed");
		g_clear_error(&local);
		axis_db_conn_rollback(conn, NULL);
		disk->coming_failed = disk->largest_failed = disk->save_failed = TRUE;
	}
	if (disk->coming_failed) {
		g_ptr_array_set_size(disk->series, 0);
		disk->series_total = disk->missing_total = disk->to_air_total = disk->movies_wanted = 0;
		disk->series_held = disk->episodes_held = disk->movies_held = 0;
	}
	if (disk->largest_failed)
		g_ptr_array_set_size(disk->largest, 0);
	if (disk->save_failed) {
		g_ptr_array_set_size(disk->runs, 0);
		g_ptr_array_set_size(disk->estimates, 0);
	}
	axis_db_pool_release(pool, conn);
}

/* ── Pieces ─────────────────────────────────────────────────────── */

static HtmxNode *
link_to(
	const gchar *href,
	const gchar *text
){
	HtmxA *link = htmx_a_new_with_href(href);

	htmx_node_set_text_content(HTMX_NODE(link), text);
	return HTMX_NODE(link);
}

static HtmxNode *
help(const gchar *text)
{
	return axis_web_storage_text("help", text);
}

/* Text after a link, in the same line. */
static HtmxNode *
span_text(const gchar *text)
{
	HtmxSpan *span = htmx_span_new();

	htmx_node_set_text_content(HTMX_NODE(span), text);
	return HTMX_NODE(span);
}

static HtmxNode *
cell_text(const gchar *text)
{
	return HTMX_NODE(htmx_td_new_with_text(text != NULL ? text : ""));
}

static HtmxNode *
cell_with(HtmxNode *child)
{
	HtmxTd *td = htmx_td_new();

	ADD(td, child);
	return HTMX_NODE(td);
}

static HtmxNode *
cell_count(gint64 n)
{
	g_autofree gchar *text = g_strdup_printf("%" G_GINT64_FORMAT, n);

	return cell_text(text);
}

/* The failure itself is logged where it happens; the viewer is shown this. */
static HtmxNode *
not_read(void)
{
	return axis_web_storage_text("notice notice-warning", "This could not be read just now. Reload the page to try "
		"again.");
}

static gchar *
plural(
	gint64       n,
	const gchar *one,
	const gchar *many
){
	return g_strdup_printf("%" G_GINT64_FORMAT " %s", n, n == 1 ? one : many);
}

static gboolean
has_video_root(GPtrArray *roots)
{
	guint i;

	for (i = 0; roots != NULL && i < roots->len; i++) {
		if (is_video_root(g_ptr_array_index(roots, i)))
			return TRUE;
	}
	return FALSE;
}

/* "Films and Shows": the names of the volume's video folders. */
static gchar *
video_root_names(GPtrArray *roots)
{
	GString *names = g_string_new(NULL);
	guint n = 0;
	guint count = 0;
	guint i;

	for (i = 0; roots != NULL && i < roots->len; i++)
		count += is_video_root(g_ptr_array_index(roots, i)) ? 1 : 0;
	for (i = 0; roots != NULL && i < roots->len; i++) {
		const AxisRootInfo *root = g_ptr_array_index(roots, i);

		if (!is_video_root(root))
			continue;
		n++;
		g_string_append_printf(names, "%s%s", n == 1 ? "" : n == count ? " and " : ", ", root->name);
	}
	return g_string_free(names, FALSE);
}

/* ── Save space on this disk ────────────────────────────────────── */

static HtmxNode *
estimate_list(const AxisWebStorageDisk *disk)
{
	HtmxUl *list = htmx_ul_new();
	guint i;

	for (i = 0; i < disk->estimates->len; i++) {
		const DiskEstimate *e = g_ptr_array_index(disk->estimates, i);
		HtmxLi *item = htmx_li_new();
		g_autofree gchar *href = g_strdup_printf("/savings/target/%s", e->slug);
		g_autofree gchar *name = g_strdup_printf("%s, version %d", e->name, e->number);
		g_autofree gchar *mid = axis_size_format((guint64)MAX(e->bytes - e->mid, 0));
		g_autofree gchar *low = axis_size_format((guint64)MAX(e->bytes - e->high, 0));
		g_autofree gchar *high = axis_size_format((guint64)MAX(e->bytes - e->low, 0));
		g_autofree gchar *files = plural(e->files, "file", "files");
		g_autofree gchar *text = g_strdup_printf(": about %s from %s (%s to %s).", mid, files, low, high);

		ADD(item, link_to(href, name));
		ADD(item, span_text(text));
		ADD(list, item);
	}
	return HTMX_NODE(list);
}

HtmxNode *
axis_web_storage_disk_save_card(
	const AxisWebStorageDisk *disk,
	const AxisVolumeInfo     *volume,
	GPtrArray                *roots,
	gboolean                  read_only_storage
){
	HtmxNode *card;
	g_autofree gchar *plan = NULL;
	g_autofree gchar *names = NULL;
	gboolean online;
	guint i;

	if (disk == NULL || !disk->save)
		return NULL;
	card = axis_web_storage_card("Save space on this disk");
	htmx_element_set_id(HTMX_ELEMENT(card), "volume-save");
	if (roots == NULL || roots->len == 0) {
		ADD(card, help("There is no library folder on this disk yet, so there is nothing here to convert. Add one "
			"under Library folders on this disk."));
		return card;
	}
	if (!has_video_root(roots)) {
		ADD(card, help("This disk has no movie, TV or other library folder, so a conversion run has nothing here to "
			"convert."));
		return card;
	}
	names = video_root_names(roots);
	{
		g_autofree gchar *text = g_strdup_printf("A conversion run re-encodes files so that they take less space, "
			"with the same checks as any conversion, and replaces an original only once you have proven the profile "
			"and said so. A run for this disk looks at its library folders %s.", names);

		ADD(card, help(text));
	}
	if (disk->save_failed) {
		ADD(card, not_read());
	} else {
		if (disk->runs->len > 0) {
			HtmxUl *list = htmx_ul_new();

			ADD(card, axis_web_storage_text(NULL, disk->runs->len == 1 ? "A conversion run that is not over already "
				"looks at this disk:" : "Conversion runs that are not over already look at this disk:"));
			for (i = 0; i < disk->runs->len; i++) {
				const DiskRun *r = g_ptr_array_index(disk->runs, i);
				HtmxLi *item = htmx_li_new();
				g_autofree gchar *href = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT, r->id);
				g_autofree gchar *name = g_strdup_printf("Run %" G_GINT64_FORMAT, r->id);
				g_autofree gchar *text = g_strdup_printf(": %s. %s", axis_conversion_run_state_label(r->state),
					r->scope_text != NULL ? r->scope_text : "");

				ADD(item, link_to(href, name));
				ADD(item, span_text(text));
				ADD(list, item);
			}
			ADD(card, list);
		}
		if (disk->estimate && disk->estimates->len > 0) {
			const DiskEstimate *first = g_ptr_array_index(disk->estimates, 0);
			g_autofree gchar *when = axis_web_storage_format_time(first->taken_us, "unknown");
			g_autofree gchar *text = g_strdup_printf("What converting would save on this disk, by the Space savings "
				"figures of %s:", when);

			ADD(card, axis_web_storage_text(NULL, text));
			ADD(card, estimate_list(disk));
		} else if (disk->estimate) {
			ADD(card, help("Space savings has no figures for this disk yet: it works them out after each analysis of "
				"the library."));
		}
	}

	online = volume->state == AXIS_VOLUME_ONLINE;
	if (volume->state == AXIS_VOLUME_READ_ONLY) {
		ADD(card, help("This disk is mounted read-only, so Axis cannot replace a file on it. Mount it read-write to "
			"save space here."));
	} else if (!online) {
		g_autofree gchar *state = g_ascii_strdown(axis_volume_state_label(volume->state), -1);
		g_autofree gchar *text = g_strdup_printf("This disk is %s. Axis converts nothing on a disk that is not "
			"online: plan a run once it is back.", state);

		ADD(card, help(text));
	}
	if (!online)
		return card;
	if (!volume->has_marker)
		ADD(card, help("This disk has no marker yet, so no conversion worker can work on it: a run can make its "
			"list, and converts nothing here until Axis has written the marker."));
	if (read_only_storage)
		ADD(card, help("Read-only storage is on: a run can make its list, and replaces nothing until you turn it "
			"off."));
	plan = g_strdup_printf("/conversions/runs/new?volume=%" G_GINT64_FORMAT, volume->id);
	{
		HtmxNode *link = link_to(plan, !disk->save_failed && disk->runs->len > 0 ?
			"Plan another conversion run for this disk" : "Plan a conversion run for this disk");

		htmx_element_add_class(HTMX_ELEMENT(link), "button");
		if (disk->save_failed || disk->runs->len == 0)
			htmx_element_add_class(HTMX_ELEMENT(link), "button-primary");
		ADD(card, link);
	}
	if (disk->too_many_roots) {
		g_autofree gchar *text = g_strdup_printf("This disk has more than %d movie, TV and other library folders, "
			"and a conversion run takes at most %d. The plan opens with none of them ticked: choose the folders "
			"to look at yourself, or plan one run for every movie or TV library folder. Nothing is converted until "
			"you have read its list and started it.", RUN_MAX_ROOTS, RUN_MAX_ROOTS);

		ADD(card, help(text));
		return card;
	}
	ADD(card, help(!disk->save_failed && disk->runs->len > 0 ? "The plan opens with this disk's library folders "
		"ticked. A new run skips the files a run that has started holds. Nothing is converted until you have read "
		"its list and started it." : "The plan opens with this disk's library folders ticked. Nothing is converted "
		"until you have read its list and started it."));
	return card;
}

/* ── What will add to this disk ─────────────────────────────────── */

static HtmxNode *
series_table(const AxisWebStorageDisk *disk)
{
	static const AxisWebColumn columns[] = {
		{ "Series", AXIS_WEB_COL_NAME },
		{ "Aired, no file", AXIS_WEB_COL_COUNT },
		{ "Still to air", AXIS_WEB_COL_COUNT },
		{ "Next air date", AXIS_WEB_COL_TEXT },
		{ NULL, 0 }
	};
	HtmxNode *table = axis_web_table_new("volume-coming", columns);
	HtmxTbody *body = htmx_tbody_new();
	guint i;

	for (i = 0; i < disk->series->len; i++) {
		const DiskSeries *s = g_ptr_array_index(disk->series, i);
		HtmxTr *row = htmx_tr_new();
		g_autofree gchar *href = g_strdup_printf("/series/%" G_GINT64_FORMAT, s->id);
		g_autofree gchar *name = title_text(s->title, s->year);
		HtmxBdi *bdi = htmx_bdi_new();
		HtmxNode *link = link_to(href, "");

		htmx_node_set_text_content(HTMX_NODE(bdi), name);
		ADD(link, bdi);
		ADD(row, cell_with(link));
		ADD(row, cell_count(s->missing));
		ADD(row, cell_count(s->to_air));
		/* None to air: none; to air with no date given yet: not known. */
		ADD(row, cell_text(s->next_air != NULL ? s->next_air : s->to_air > 0 ? "Not known" : "None"));
		ADD(body, row);
	}
	ADD(table, body);
	return table;
}

HtmxNode *
axis_web_storage_disk_coming_card(
	const AxisWebStorageDisk *disk,
	const AxisVolumeInfo     *volume
){
	HtmxNode *card;

	if (disk == NULL)
		return NULL;
	card = axis_web_storage_card("What will add to this disk");
	htmx_element_set_id(HTMX_ELEMENT(card), "volume-coming");
	if (!disk->tv && !disk->movies) {
		ADD(card, help("Movies and TV are switched off under Modules, so Axis downloads no movie or episode to this disk."));
		return card;
	}
	ADD(card, help("Axis puts a new episode or movie in the library folder its series or movie is set to, whatever "
		"disk its other files are on. These are the monitored titles set to a library folder on this disk that can "
		"still get a file. Axis does not know how big a file will be until it is downloaded, so this is a count, "
		"not a size."));
	if (disk->coming_failed) {
		ADD(card, not_read());
		return card;
	}
	if (!axis_volume_state_is_usable(volume->state))
		ADD(card, axis_web_storage_text("notice notice-warning", "This disk is not online: Axis searches for and "
			"sends nothing for these titles until it is back."));

	if (disk->tv) {
		if (disk->series_total == 0) {
			ADD(card, axis_web_storage_text(NULL, "No monitored series set to this disk is waiting for an episode."));
		} else {
			g_autofree gchar *series = plural(disk->series_total, "series", "series");
			g_autofree gchar *missing = plural(disk->missing_total, "episode that has aired and has no file",
				"episodes that have aired and have no file");
			g_autofree gchar *to_air = plural(disk->to_air_total, "that has not aired yet", "that have not aired yet");
			g_autofree gchar *text = g_strdup_printf("%s set to this disk can still get files: %s, and %s. The "
				"series with an aired episode missing come first, the most recent first; then the others by their "
				"next air date.", series, missing, to_air);

			ADD(card, axis_web_storage_text(NULL, text));
			ADD(card, series_table(disk));
			if (disk->series_total > (gint64)disk->series->len) {
				gint64 more = disk->series_total - (gint64)disk->series->len;
				g_autofree gchar *line = g_strdup_printf("And %" G_GINT64_FORMAT " more %s.", more,
					more == 1 ? "series" : "series");

				ADD(card, help(line));
			}
		}
	}
	if (disk->movies) {
		if (disk->movies_wanted == 0) {
			ADD(card, axis_web_storage_text(NULL, "No monitored movie set to this disk is waiting for a file."));
		} else {
			HtmxP *p = htmx_p_new();
			g_autofree gchar *movies = plural(disk->movies_wanted, "monitored movie", "monitored movies");
			g_autofree gchar *text = g_strdup_printf("%s set to this disk %s no file yet. ", movies,
				disk->movies_wanted == 1 ? "has" : "have");

			ADD(p, span_text(text));
			ADD(p, link_to("/films/wanted", "Wanted movies"));
			ADD(card, p);
		}
	}
	if (disk->series_held > 0 || disk->episodes_held > 0 || disk->movies_held > 0) {
		g_autoptr(GPtrArray) parts = g_ptr_array_new_with_free_func(g_free);
		g_autofree gchar *list = NULL;
		g_autofree gchar *text = NULL;

		if (disk->series_held > 0)
			g_ptr_array_add(parts, plural(disk->series_held, "series", "series"));
		if (disk->episodes_held > 0)
			g_ptr_array_add(parts, plural(disk->episodes_held, "episode", "episodes"));
		if (disk->movies_held > 0)
			g_ptr_array_add(parts, plural(disk->movies_held, "movie", "movies"));
		g_ptr_array_add(parts, NULL);
		list = g_strjoinv(", ", (gchar **)parts->pdata);
		text = g_strdup_printf("Not counted, because Axis does not search for them until you start searching (they "
			"were brought over from another app): %s.", list);
		ADD(card, help(text));
	}
	return card;
}

/* ── Largest files on this disk ─────────────────────────────────── */

static const gchar *
pinned_text(const DiskFile *f)
{
	if (f->pinned_links && f->pinned_downloads)
		return "Yes: more than one link, and in a download folder";
	if (f->pinned_links)
		return "Yes: more than one link";
	if (f->pinned_downloads)
		return "Yes: in a download folder";
	return "No";
}

HtmxNode *
axis_web_storage_disk_largest_card(
	const AxisWebStorageDisk *disk,
	const AxisVolumeInfo     *volume
){
	static const AxisWebColumn columns[] = {
		{ "Size", AXIS_WEB_COL_SIZE },
		{ "Movie or series", AXIS_WEB_COL_NAME },
		{ "File", AXIS_WEB_COL_NAME },
		{ "Pinned", AXIS_WEB_COL_TEXT },
		{ NULL, 0 }
	};
	HtmxNode *card;
	HtmxNode *table;
	HtmxTbody *body;
	guint i;

	if (disk == NULL)
		return NULL;
	card = axis_web_storage_card("Largest files on this disk");
	htmx_element_set_id(HTMX_ELEMENT(card), "volume-largest");
	if (disk->largest_failed) {
		ADD(card, not_read());
		return card;
	}
	if (disk->largest->len == 0) {
		ADD(card, help("Axis has not indexed any file in a library folder on this disk."));
		return card;
	}
	{
		g_autofree gchar *text = g_strdup_printf("The %u largest files in the library folders on this disk%s. A pinned "
			"file has more than one link on the disk, or is in a download client's folder: Axis does not convert it "
			"in place, and deleting one name frees no space. Axis cannot move files to another disk yet.",
			disk->largest->len, axis_volume_state_is_usable(volume->state) ? "" : ", as last indexed before it went "
			"offline");

		ADD(card, help(text));
	}
	table = axis_web_table_new("volume-largest", columns);
	body = htmx_tbody_new();
	for (i = 0; i < disk->largest->len; i++) {
		const DiskFile *f = g_ptr_array_index(disk->largest, i);
		HtmxTr *row = htmx_tr_new();
		g_autofree gchar *size = axis_size_format((guint64)MAX(f->size, 0));
		HtmxBdi *name = htmx_bdi_new();

		ADD(row, cell_text(size));
		if (f->href != NULL && f->label != NULL) {
			HtmxNode *link = link_to(f->href, "");
			HtmxBdi *bdi = htmx_bdi_new();

			htmx_node_set_text_content(HTMX_NODE(bdi), f->label);
			ADD(link, bdi);
			ADD(row, cell_with(link));
		} else {
			ADD(row, cell_text("Not linked to a movie or series"));
		}
		htmx_node_set_text_content(HTMX_NODE(name), f->name);
		ADD(row, cell_with(HTMX_NODE(name)));
		ADD(row, cell_text(pinned_text(f)));
		ADD(body, row);
	}
	ADD(table, body);
	ADD(card, table);
	return card;
}
