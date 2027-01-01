/*
 * axis-tv.c - the TV module: its lifetime, settings and jobs, adding,
 * changing and removing series, monitoring seasons and episodes, queueing
 * searches, the blocklist, giving up on a grab, and reading for the pages
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "modules/tv/axis-tv-private.h"

#include <json-glib/json-glib.h>
#include <string.h>

#include "core/axis-region.h"
#include "core/axis-size.h"
#include "identify/axis-identify-rules.h"
#include "jobs/axis-job-builtin.h"
#include "jobs/axis-job-error.h"
#include "jobs/axis-job-registry.h"
#include "library/axis-library-name.h"

/* ── Settings ───────────────────────────────────────────────────── */

static const gchar *const monitor_choices[] = { "all", "future", "latest", "first", "none", NULL };
static const gchar *const protocol_choices[] = { "any", "usenet", "torrent", NULL };

/* The words the Settings page shows for the values above, in the same order
 * (the series form's own words for the first). */
static const gchar *const monitor_labels[] = {
	"Every episode", "Future episodes only", "The latest season", "The first season", "Nothing yet", NULL
};
static const gchar *const protocol_labels[] = { "Either", "Usenet", "Torrent", NULL };
/* tvdb-keys-and-default-source: whose seasons and numbering a new series
 * takes. */
static const gchar *const source_choices[] = { "tmdb", "tvdb", NULL };
static const gchar *const source_labels[] = { "TMDb", "TheTVDB's aired order", NULL };

static const AxisSettingInfo settings_table[] = {
	{ AXIS_TV_SETTING_AIR_DELAY, AXIS_SETTING_DURATION, "Search for an episode this long after its air date",
	  "This long after the start of its air date (UTC): the details provider gives a date, not a time, and releases come "
	  "some time after an episode airs.", 0, "1h", 0, 7 * 86400, 0, 0, NULL },
	{ AXIS_TV_SETTING_PACK_SHARE, AXIS_SETTING_INTEGER, "Search for a whole season when this share of it is wanted, in percent",
	  "A season with at least two wanted aired episodes, and at least this percentage of its aired monitored ones "
	  "wanted, is sought as a whole season first, then episode by episode.", 0, "50", 1, 100, 0, 0, NULL },
	{ AXIS_TV_SETTING_PACK_FILL, AXIS_SETTING_INTEGER, "Fill a season that is partly on disk with a season pack when "
	  "this share of it is missing, in percent",
	  "A season that has some episodes on disk, at least two aired monitored episodes with no file, and at least this "
	  "percentage of its aired monitored episodes with no file, is sought as a whole season first. A season pack is "
	  "then taken for the missing episodes only: every file on disk stays, and nothing is replaced. 0 turns this off.",
	  0, G_STRINGIFY(AXIS_TV_PACK_FILL_DEFAULT), 0, 100, 0, 0, NULL },
	{ AXIS_TV_SETTING_MONITOR, AXIS_SETTING_CHOICE, "What to monitor in a new series",
	  "What a new series monitors unless chosen otherwise: every episode, future episodes only, the latest "
	  "season, the first season, or nothing yet.", 0, "all", 0, 0, 0, 0, monitor_choices },
	{ AXIS_TV_SETTING_PER_RUN, AXIS_SETTING_INTEGER, "TV searches per 15-minute run",
	  "At most this many searches (an episode or a season each) are queued each time the scheduler runs (every 15 "
	  "minutes): the episodes aired in the last week first, then the backlog, the least recently searched first; at "
	  "most three of one series.", 0, "5", 1, 100, 0, 0, NULL },
	{ AXIS_TV_SETTING_FLOOR, AXIS_SETTING_DURATION, "Shortest time between two searches of an episode",
	  "The scheduler does not search one episode again sooner than this. Each search that grabs nothing doubles "
	  "it, up to the limit below.", 0, "6h", 3600, 7 * 86400, 0, 0, NULL },
	{ AXIS_TV_SETTING_FLOOR_MAX, AXIS_SETTING_DURATION, "Longest time between two searches of an episode",
	  "Where the doubling stops.", 0, "7d", 3600, 90 * 86400, 0, 0, NULL },
	{ AXIS_TV_SETTING_GIVE_UP, AXIS_SETTING_DURATION, "Give up on a stalled TV download after",
	  "A download that has not grown for this long is put on the series' blocklist, removed from its download "
	  "client with "
	  "its data, and the next best release is sought.", 0, "6h", 600, 30 * 86400, 0, 0, NULL },
	{ AXIS_TV_SETTING_PROTOCOL, AXIS_SETTING_CHOICE, "Prefer TV releases from",
	  "Between two releases the quality profile ranks equal, the one from this kind of indexer goes first.", 0, "any", 0,
	  0, 0, 0, protocol_choices },
	{ AXIS_TV_SETTING_RETENTION, AXIS_SETTING_INTEGER, "Usenet retention for TV searches, in days",
	  "How long your Usenet provider keeps articles; an older Usenet release is rejected. 0: not known.", 0, "0", 0,
	  100000, 0, 0, NULL },
	{ AXIS_TV_SETTING_NEW_SOURCE, AXIS_SETTING_CHOICE, "Seasons and numbering of a new series",
	  "Whose seasons, episodes and numbering a series takes when it is added: TMDb's, or TheTVDB's aired order, "
	  "which release names follow more often. TheTVDB's is used only while Axis has a TheTVDB key that TheTVDB "
	  "accepts; without one, a new series follows TMDb and the Add form says so. The Add form can choose the "
	  "other for one series. A series already added keeps its numbering, and a series managed where its files "
	  "are keeps the numbering they were read under.", 0, "tmdb", 0, 0, 0, 0, source_choices },
	{ AXIS_TV_SETTING_LANGUAGES, AXIS_SETTING_STRING_LIST, "Languages wanted in TV releases",
	  "Choose them by name. A release that names its languages, none of them wanted and "
	  "with no multi-language mark, is rejected. None in the first row: no check. Follows Region and language "
	  "until it is set here.", AXIS_SETTING_LANGUAGES, NULL, 0, 16, 0, 0, NULL },
	{ NULL, 0, NULL, NULL, 0, NULL, 0, 0, 0, 0, NULL }
};

static gboolean
declared(
	AxisTv      *self,
	const gchar *key
){
	return self->settings != NULL && axis_settings_lookup(self->settings, key, NULL) != NULL;
}

gint64
axis_tv_setting_duration(
	AxisTv      *self,
	const gchar *key,
	gint64       fallback
){
	return declared(self, key) ? axis_settings_get_duration(self->settings, key) : fallback;
}

gint64
axis_tv_setting_integer(
	AxisTv      *self,
	const gchar *key,
	gint64       fallback
){
	return declared(self, key) ? axis_settings_get_integer(self->settings, key) : fallback;
}

gchar *
axis_tv_setting_string(
	AxisTv      *self,
	const gchar *key,
	const gchar *fallback
){
	return declared(self, key) ? axis_settings_get_string(self->settings, key) : g_strdup(fallback);
}

void
axis_tv_get_rules(
	AxisTv      *self,
	AxisTvRules *rules
){
	axis_tv_rules_init(rules, self->clock_us > 0 ? self->clock_us : g_get_real_time());
	rules->air_delay_s = axis_tv_setting_duration(self, AXIS_TV_SETTING_AIR_DELAY, 3600);
	rules->give_up_after_s = axis_tv_setting_duration(self, AXIS_TV_SETTING_GIVE_UP, 6 * 3600);
	rules->upgrades_never = axis_library_upgrades_never(self->settings);
}

void
axis_tv_set_clock(
	AxisTv *self,
	gint64  now_us
){
	self->clock_us = now_us;
}

void
axis_tv_set_order_wait(
	AxisTv *self,
	guint   wait_ms
){
	self->order_wait_ms = wait_ms;
}

/* ── Lifetime ───────────────────────────────────────────────────── */

AxisTv *
axis_tv_new(
	AxisDbPool       *pool,
	AxisSettings     *settings,
	AxisMeta         *meta,
	AxisIndexers     *indexers,
	AxisDownloads    *downloads,
	AxisStorage      *storage,
	AxisQualityStore *quality
){
	AxisTv *self;

	g_return_val_if_fail(pool != NULL && meta != NULL && indexers != NULL && downloads != NULL && storage != NULL &&
		quality != NULL, NULL);

	self = g_new0(AxisTv, 1);
	self->refs = 1;
	self->pool = pool;
	self->settings = settings != NULL ? axis_settings_ref(settings) : NULL;
	self->meta = axis_meta_ref(meta);
	self->indexers = axis_indexers_ref(indexers);
	self->downloads = axis_downloads_ref(downloads);
	self->storage = axis_storage_ref(storage);
	self->quality = axis_quality_store_ref(quality);
	self->acquire = axis_acquire_new(pool, settings, indexers, downloads, storage, axis_tv_acquire_info(), self);
	/* The series are kept fresh (their seasons too), and the profiles they
	 * use are kept. */
	axis_meta_add_reference(meta, "series", "SELECT title_id FROM series");
	axis_quality_store_add_user(quality, "series", "series", "SELECT quality_profile_id FROM series");
	/* A profile saved with other waits: the episodes that wait are searched
	 * again now, and then paced by the new waits. */
	axis_quality_store_add_repacer(quality, "UPDATE series_episode e SET next_search_at = NULL FROM series sr WHERE "
		"sr.id = e.series_id AND sr.quality_profile_id = $1::bigint AND e.monitored AND e.next_search_at > now() "
		"AND " AXIS_TV_EPISODE_WAITING_SQL("e"));
	/* Whose numbering the series follow: a provider followed has its notice
	 * on every page (add-metadata-tvdb). */
	axis_tv_note_followed(self);
	return self;
}

AxisTv *
axis_tv_ref(AxisTv *self)
{
	g_return_val_if_fail(self != NULL, NULL);
	g_atomic_int_inc(&self->refs);
	return self;
}

void
axis_tv_unref(AxisTv *self)
{
	if (self == NULL || !g_atomic_int_dec_and_test(&self->refs))
		return;
	axis_acquire_free(self->acquire);
	axis_meta_unref(self->meta);
	axis_indexers_unref(self->indexers);
	axis_downloads_unref(self->downloads);
	axis_storage_unref(self->storage);
	axis_quality_store_unref(self->quality);
	if (self->settings != NULL)
		axis_settings_unref(self->settings);
	g_free(self);
}

void
axis_tv_set_compat(
	AxisTv     *self,
	AxisCompat *compat
){
	axis_acquire_set_compat(self->acquire, compat);
}

void
axis_tv_stop(AxisTv *self)
{
	g_return_if_fail(self != NULL);

	self->stopping = TRUE;
	while (self->pending > 0)
		g_main_context_iteration(NULL, TRUE);
}

void
axis_tv_set_claim_hook(
	AxisTv               *self,
	AxisAcquireClaimHook  hook,
	gpointer              user_data
){
	axis_acquire_set_claim_hook(self->acquire, hook, user_data);
}

/* ── Jobs ───────────────────────────────────────────────────────── */

static gint64
payload_int(
	JsonObject  *payload,
	const gchar *name
){
	JsonNode *node = payload != NULL ? json_object_get_member(payload, name) : NULL;

	if (node == NULL || !JSON_NODE_HOLDS_VALUE(node) || json_node_get_value_type(node) != G_TYPE_INT64)
		return 0;
	return json_node_get_int(node);
}

static const gchar *
payload_text(
	JsonObject  *payload,
	const gchar *name
){
	JsonNode *node = payload != NULL ? json_object_get_member(payload, name) : NULL;

	if (node == NULL || !JSON_NODE_HOLDS_VALUE(node) || json_node_get_value_type(node) != G_TYPE_STRING)
		return NULL;
	return json_node_get_string(node);
}

static gboolean
search_handler(
	AxisJobContext  *context,
	gpointer         user_data,
	GError         **error
){
	AxisTv *self = user_data;
	JsonObject *payload = axis_job_context_get_payload(context);
	gint64 series_id = payload_int(payload, "series");
	gint64 item = payload_int(payload, "item");
	const gchar *cause = payload_text(payload, "cause");
	const gchar *user = payload_text(payload, "user");
	AxisAcquireSearchReport report;
	AxisTvScope scope;

	if (series_id <= 0 || !axis_tv_scope_from_name(payload_text(payload, "scope"), &scope) ||
	    !axis_acquire_cause_valid(cause)) {
		g_set_error_literal(error, AXIS_JOB_ERROR, AXIS_JOB_ERROR_PERMANENT, "the job does not name a series, what "
			"to search for and a cause");
		return FALSE;
	}
	if (user != NULL && (strlen(user) > 200 || !g_utf8_validate(user, -1, NULL)))
		user = NULL;
	if (!axis_tv_run_search(self, series_id, scope, item, cause, user, axis_job_context_get_cancellable(context),
	        &report, error))
		return FALSE;
	if (report.skipped != NULL)
		axis_job_context_set_progress(context, 1.0, report.skipped);
	else if (report.outcome != NULL)
		axis_job_context_set_progress(context, 1.0, report.outcome);
	return TRUE;
}

static gboolean
follow_handler(
	AxisJobContext  *context,
	gpointer         user_data,
	GError         **error
){
	AxisAcquireFollowReport report;

	if (!axis_tv_run_follow(user_data, &report, error))
		return FALSE;
	if (report.failed + report.settled + report.completed > 0)
		g_info("series: %u grabs dealt with after a failure, %u claims settled, %u completions recorded, %u "
			"searches for the next best", report.failed, report.settled, report.completed, report.retries);
	return TRUE;
}

static gboolean
schedule_handler(
	AxisJobContext  *context,
	gpointer         user_data,
	GError         **error
){
	AxisTvScheduleReport report;

	if (!axis_tv_run_schedule(user_data, &report, error))
		return FALSE;
	axis_tv_note_followed(user_data);
	if (report.queued > 0 || report.synced > 0)
		g_info("series: %u series followed the metadata; %u searches queued (%u of seasons), %u episodes due of %u "
			"wanted", report.synced, report.queued, report.seasons, report.due, report.considered);
	return TRUE;
}

static void
register_routes(
	AxisWeb  *web,
	gpointer  user_data
){
	axis_tv_web_register(user_data, web);
}

static const AxisJobHandlerInfo handlers[] = {
	{ AXIS_TV_SEARCH_KIND, AXIS_ACQUIRE_SEARCH_QUEUE, 2, search_handler,
	  "Searching for episodes of a series", AXIS_JOB_CLASS_WORK },
	{ AXIS_TV_FOLLOW_KIND, AXIS_JOB_MAINTENANCE_QUEUE, 1, follow_handler,
	  "Following the series' downloads", AXIS_JOB_CLASS_UPKEEP },
	{ AXIS_TV_SCHEDULE_KIND, AXIS_JOB_MAINTENANCE_QUEUE, 1, schedule_handler,
	  "Updating the episode lists and choosing episodes to search for", AXIS_JOB_CLASS_UPKEEP },
	{ NULL, NULL, 0, NULL, NULL, AXIS_JOB_CLASS_UNSET }
};

static const AxisJobScheduleInfo schedules[] = {
	{ AXIS_TV_FOLLOW_SCHEDULE, AXIS_TV_FOLLOW_KIND, NULL, AXIS_TV_FOLLOW_INTERVAL_S },
	{ AXIS_TV_SCHEDULE_SCHEDULE, AXIS_TV_SCHEDULE_KIND, NULL, AXIS_TV_SCHEDULE_INTERVAL_S },
	{ NULL, NULL, NULL, 0 }
};

/* Media -> TV, after Movies. */
static const AxisNavEntry nav_entries[] = {
	{ "All", "/series", 110, AXIS_NAV_GROUP_MEDIA, FALSE, "TV", 0 },
	{ "Calendar", "/series/calendar", 120, AXIS_NAV_GROUP_MEDIA, FALSE, "TV", 0 },
	{ "Wanted", "/series/wanted", 130, AXIS_NAV_GROUP_MEDIA, FALSE, "TV", 0 },
	{ "History", "/series/history", 140, AXIS_NAV_GROUP_MEDIA, FALSE, "TV", 0 },
	{ NULL, NULL, 0, 0, FALSE, NULL, 0 }
};

static const gchar *const depends[] = {
	AXIS_META_MODULE_ID, AXIS_INDEXER_MODULE_ID, AXIS_DOWNLOAD_MODULE_ID, AXIS_QUALITY_MODULE_ID, NULL
};

const AxisModuleInfo *
axis_tv_get_module(void)
{
	static AxisModuleInfo info;

	if (info.id == NULL) {
		info.id = AXIS_TV_MODULE_ID;
		info.name = "TV";
		info.job_handlers = handlers;
		info.job_schedules = schedules;
		info.register_routes = register_routes;
		info.nav_entries = nav_entries;
		info.description = "The series Axis looks after: add one from its page with what to monitor, and Axis "
			"searches for each episode once it has aired and until it is found, a season as a whole when several "
			"of its episodes are wanted, grabs each episode once, follows the download and imports the episodes "
			"file by file. Every release considered is kept with its verdict, its reasons and the episodes it holds.";
		info.settings = settings_table;
		axis_setting_set_choice_labels(AXIS_TV_SETTING_MONITOR, monitor_labels);
		axis_setting_set_choice_labels(AXIS_TV_SETTING_PROTOCOL, protocol_labels);
		axis_setting_set_choice_labels(AXIS_TV_SETTING_NEW_SOURCE, source_labels);
		axis_settings_follow_register(AXIS_TV_SETTING_LANGUAGES, axis_region_follow_languages, AXIS_REGION_SOURCE);
		info.depends_on = depends;
	}
	return &info;
}

/* ── Adding, changing, removing ─────────────────────────────────── */

typedef struct
{
	gint64  profile_id;
	gchar  *profile_name;
	gint64  root_id;
	gchar  *root_name;
} Checked;

static void
checked_clear(Checked *checked)
{
	g_free(checked->profile_name);
	g_free(checked->root_name);
}

/* A new series' root is on a disk that can be written to now: a stale page
 * or a hand-made post naming one that is away or mounted read-only is
 * refused (its episodes would never be imported). */
static gboolean
check_writable(
	AxisTv       *self,
	gint64        root_id,
	const gchar  *root_name,
	GError      **error
){
	g_autoptr(AxisRootInfo) root = NULL;
	g_autoptr(AxisVolumeInfo) volume = NULL;
	g_autoptr(GError) local = NULL;
	const gchar *why;

	if (!axis_storage_get_root(self->storage, root_id, &root, &local)) {
		g_set_error(error, AXIS_TV_ERROR, AXIS_TV_ERROR_INVALID, "The library folder %s cannot be read now: %s",
			root_name, local->message);
		return FALSE;
	}
	volume = axis_storage_get_volume(self->storage, root->volume_id);
	why = volume != NULL ? axis_volume_state_unwritable_why(volume->state) : "its disk is not known";
	if (why == NULL)
		return TRUE;
	g_set_error(error, AXIS_TV_ERROR, AXIS_TV_ERROR_INVALID, "The library folder %s cannot be written to now: %s. "
		"Choose another library folder, or add the series once it can be written to again", root_name, why);
	return FALSE;
}

static gboolean
check_spec(
	AxisTv            *self,
	AxisDbConn        *conn,
	const AxisTvSpec  *spec,
	Checked           *checked,
	GError           **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(AxisQualityStored) stored = NULL;
	g_autofree gchar *root = NULL;
	const gchar *params[1];
	AxisQualityProfile profile;

	memset(checked, 0, sizeof(*checked));
	if (spec->profile_id > 0) {
		if (!axis_quality_store_read_id(conn, spec->profile_id, &stored, error))
			return FALSE;
	} else {
		g_autofree gchar *slug = axis_quality_store_default_slug(self->quality);

		if (!axis_quality_store_read(conn, slug, &stored, error))
			return FALSE;
	}
	if (stored == NULL) {
		g_set_error_literal(error, AXIS_TV_ERROR, AXIS_TV_ERROR_INVALID, "There is no such quality profile.");
		return FALSE;
	}
	if (!axis_quality_store_load(conn, stored->id, &profile, NULL)) {
		g_set_error_literal(error, AXIS_TV_ERROR, AXIS_TV_ERROR_INVALID, "That quality profile cannot be "
			"used: its settings are not valid.");
		return FALSE;
	}
	checked->profile_id = stored->id;
	checked->profile_name = g_strdup(stored->name);
	if (spec->root_id <= 0) {
		g_set_error_literal(error, AXIS_TV_ERROR, AXIS_TV_ERROR_INVALID, "Choose a destination library folder.");
		return FALSE;
	}
	root = axis_tv_int_text(spec->root_id);
	params[0] = root;
	if (!axis_db_conn_exec(conn, "SELECT media_type, name FROM library_root WHERE id = $1::bigint", 1, params,
	        &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 0 ||
	    g_strcmp0(axis_db_result_get_text(result, 0, 0), axis_media_type_to_string(AXIS_MEDIA_TV)) != 0) {
		g_set_error_literal(error, AXIS_TV_ERROR, AXIS_TV_ERROR_INVALID, "That is not a library folder for "
			"TV.");
		return FALSE;
	}
	checked->root_id = spec->root_id;
	checked->root_name = g_strdup(axis_db_result_get_text(result, 0, 1));
	/* "As the other app had it" is no choice of a person's: only bringing a
	 * series over adds one so. */
	if ((guint)spec->monitor > AXIS_TV_MONITOR_BROUGHT ||
	    (spec->monitor == AXIS_TV_MONITOR_BROUGHT) != (spec->brought_from != NULL)) {
		g_set_error_literal(error, AXIS_TV_ERROR, AXIS_TV_ERROR_INVALID, "Choose what to monitor.");
		return FALSE;
	}
	return TRUE;
}

/* ── The numbering of a new series (tvdb-keys-and-default-source) ── */

gboolean
axis_tv_tvdb_works(AxisTv *self)
{
	gboolean works = FALSE;
	guint i;

	for (i = 0; self->meta != NULL && i < axis_meta_n_providers(self->meta); i++) {
		AxisMetaProviderStatus status;

		if (strcmp(axis_meta_provider_at(self->meta, i)->name, "tvdb") != 0)
			continue;
		axis_meta_provider_status(self->meta, i, &status);
		works = status.key_set && !status.key_refused;
		axis_meta_provider_status_clear(&status);
		break;
	}
	return works;
}

void
axis_tv_new_source(
	AxisTv          *self,
	AxisTvNewSource *out
){
	g_autofree gchar *setting = axis_tv_setting_string(self, AXIS_TV_SETTING_NEW_SOURCE, "tmdb");

	memset(out, 0, sizeof(*out));
	out->tvdb_works = axis_tv_tvdb_works(self);
	out->tvdb_setting = g_strcmp0(setting, "tvdb") == 0;
	out->tvdb = out->tvdb_works && out->tvdb_setting;
}

/* The title's episodes on disk (identified): it keeps the numbering they
 * were read under.  Unknown counts as on disk. */
static gboolean
title_on_disk(
	AxisTv *self,
	gint64  title_id
){
	AxisDbConn *conn = axis_db_pool_acquire(self->pool, NULL);
	gboolean on_disk = TRUE;

	if (conn == NULL)
		return TRUE;
	if (!axis_tv_store_is_on_disk(conn, title_id, &on_disk, NULL))
		on_disk = TRUE;
	axis_db_pool_release(self->pool, conn);
	return on_disk;
}

/* @why follows AXIS_TV_NO_ORDER_LEAD: ", and ..."; @passing: it may pass by
 * itself. */
static gboolean
no_order(
	GError      **error,
	gboolean      passing,
	const gchar  *why
){
	g_set_error(error, AXIS_TV_ERROR, passing ? AXIS_TV_ERROR_NO_ORDER_NOW : AXIS_TV_ERROR_NO_ORDER, AXIS_TV_NO_ORDER_LEAD
		"%s. Try adding it again, or add it with TMDb's numbering instead", why);
	return FALSE;
}

/*
 * TheTVDB's aired order of @title_id in the metadata store, asked for now
 * when it is not fresh, with a wait of its own: a whole order is a login
 * and every page, one after another.  Whatever stops it is said (no key
 * that works; TMDb's record, which names the TheTVDB series, not had just
 * now (@record_problem); no TheTVDB series named; TheTVDB not answering in
 * time): the series is then not added, and is never added under TMDb's
 * numbering instead.
 */
static gboolean
tvdb_order_held(
	AxisTv       *self,
	gint64        title_id,
	const gchar  *record_problem,
	GError      **error
){
	g_autoptr(AxisDbResult) named = NULL;
	g_autoptr(AxisDbResult) held = NULL;
	g_autoptr(GError) local = NULL;
	g_autofree gchar *title = axis_tv_int_text(title_id);
	g_autofree gchar *why = NULL;
	g_autofree gchar *problem = NULL;
	AxisMetaSeasonAnswer answer;
	const gchar *params[1];

	if (!axis_tv_tvdb_works(self))
		return no_order(error, FALSE, ", and Axis has no TheTVDB key that TheTVDB accepts");
	params[0] = title;
	if (!axis_db_pool_exec(self->pool, "SELECT 1 FROM meta_external_id WHERE title_id = $1::bigint AND scheme ="
	        " 'tvdb' LIMIT 1", 1, params, &named, error))
		return FALSE;
	/* A record that could not be read says nothing of its TheTVDB series. */
	if (axis_db_result_get_n_rows(named) == 0 && record_problem != NULL) {
		why = g_strdup_printf(", and TMDb's record of it, which names its TheTVDB series, could not be read just now "
			"(%s)", record_problem);
		return no_order(error, TRUE, why);
	}
	if (axis_db_result_get_n_rows(named) == 0)
		return no_order(error, FALSE, ", and TMDb names no TheTVDB series for it");
	memset(&answer, 0, sizeof(answer));
	if (!axis_meta_get_source_season(self->meta, title_id, "tvdb", 1, self->order_wait_ms > 0 ? self->order_wait_ms :
	        AXIS_TV_TVDB_ORDER_WAIT_MS, &answer, &local))
		problem = g_strdup(local->message);
	else if (answer.problem != NULL)
		problem = g_strdup(answer.problem);
	axis_meta_season_answer_clear(&answer);
	if (!axis_db_pool_exec(self->pool, "SELECT 1 FROM meta_episode WHERE title_id = $1::bigint AND source = 'tvdb'"
	        " LIMIT 1", 1, params, &held, error))
		return FALSE;
	if (axis_db_result_get_n_rows(held) > 0)
		return TRUE;
	/* The layer's messages are safe to show: they hold no key; one that did
	 * not answer in time says so ("did not answer within 30 s"). */
	why = problem != NULL ? g_strdup_printf(", and TheTVDB did not give its episodes just now (%s)", problem) :
		g_strdup(", and TheTVDB lists no episode of it");
	/* (A key that TheTVDB refused just now is a person's to put right.) */
	return no_order(error, problem != NULL && axis_tv_tvdb_works(self), why);
}

/*
 * The numbering a series added by hand or by a request takes (not one
 * brought over): @spec's own when it names one; with none named, the
 * default for new series (axis_tv_new_source()): TMDb's unless the setting
 * says TheTVDB's and its key works, and a series whose files are on disk
 * keeps the numbering they were read under; marked as anime with TMDb's the
 * default, TheTVDB's when it can be had (axis_tv_anime_source()).  When it
 * is TheTVDB's, its order must be had now.
 */
static gboolean
numbering(
	AxisTv            *self,
	const AxisTvSpec  *spec,
	const gchar       *record_problem,
	const gchar      **source,
	GError           **error
){
	AxisTvNewSource choice;

	*source = spec->source;
	/* TMDb's named (the Add form's choice): the record provider's own. */
	if (g_strcmp0(spec->source, "tmdb") == 0) {
		*source = NULL;
		return TRUE;
	}
	if (spec->source == NULL) {
		axis_tv_new_source(self, &choice);
		if (!choice.tvdb) {
			*source = spec->anime ? axis_tv_anime_source(self, spec->title_id) : NULL;
			return TRUE;
		}
		if (title_on_disk(self, spec->title_id))
			return TRUE;
		*source = "tvdb";
	} else if (axis_tv_source_is_tvdb(spec->source) && title_on_disk(self, spec->title_id)) {
		/* Named, as by a form drawn before Identify linked the files: the
		 * same rule. */
		g_set_error_literal(error, AXIS_TV_ERROR, AXIS_TV_ERROR_INVALID, "The series was not added: its episodes on "
			"disk were read under TMDb's numbering, and a series keeps the numbering its files were read under. Add "
			"it with TMDb's numbering, then use \"Change the episode numbering\" on its page, which shows how each "
			"file would map first");
		return FALSE;
	}
	if (!axis_tv_source_is_tvdb(*source))
		return TRUE;
	return tvdb_order_held(self, spec->title_id, record_problem, error);
}

/*
 * The numbering a new series follows: its record provider's own (@record),
 * or @asked when that is another one the series can follow now.  A series is
 * added under the numbering it keeps: never under one to be switched after.
 * So another source is taken only when its provider is offered (its key set)
 * and the metadata store holds that source's seasons for the title, which is
 * what the series' episodes are made from in this same transaction.
 */
static gboolean
check_source(
	AxisTv       *self,
	AxisDbConn   *conn,
	const gchar  *title_text,
	const gchar  *record,
	const gchar  *asked,
	GError      **error
){
	g_autoptr(AxisDbResult) held = NULL;
	g_autofree gchar *owner = NULL;
	const AxisMetaProviderInfo *info;
	const gchar *params[2];

	if (asked == NULL || g_strcmp0(asked, record) == 0)
		return TRUE;
	owner = axis_meta_source_provider(asked);
	info = owner != NULL ? axis_meta_provider_find(self->meta, owner) : NULL;
	if (info == NULL || !axis_tv_source_is_tvdb(asked) || !axis_meta_provider_offered(self->meta, info)) {
		g_set_error(error, AXIS_TV_ERROR, AXIS_TV_ERROR_INVALID, "The series cannot follow %s now: %s has no key in "
			"Axis.", axis_tv_source_label(asked), info != NULL ? info->label : "its provider");
		return FALSE;
	}
	params[0] = title_text;
	params[1] = asked;
	if (!axis_db_conn_exec(conn, "SELECT 1 FROM meta_episode WHERE title_id = $1::bigint AND source = $2 LIMIT 1", 2,
	        params, &held, error))
		return FALSE;
	if (axis_db_result_get_n_rows(held) == 0) {
		g_set_error(error, AXIS_TV_ERROR, AXIS_TV_ERROR_INVALID, "The series cannot follow %s now: Axis does not hold "
			"that order's episodes for it. Read again once %s answers.", axis_tv_source_label(asked), info->label);
		return FALSE;
	}
	return TRUE;
}

static gboolean
take_seasons(
	AxisDbConn    *conn,
	AxisTvSeries  *series,
	AxisTvTake    *take,
	const gchar   *user,
	GError       **error
);

gboolean
axis_tv_add_in_transaction(
	AxisTv            *self,
	AxisDbConn        *conn,
	const AxisTvSpec  *spec,
	gint64            *series_id,
	GError           **error
){
	g_autoptr(AxisDbResult) title = NULL;
	g_autoptr(AxisDbResult) inserted = NULL;
	g_autoptr(AxisTvSeries) series = NULL;
	g_autoptr(GError) local = NULL;
	g_autofree gchar *title_text = axis_tv_int_text(spec->title_id);
	g_autofree gchar *profile_text = NULL;
	g_autofree gchar *root_text = NULL;
	g_autofree gchar *monitor = g_ascii_strdown(axis_tv_monitor_label(spec->monitor), -1);
	Checked checked;
	const gchar *params[8];
	const AxisMetaProviderInfo *record;
	gboolean ok;

	params[0] = title_text;
	if (!axis_db_conn_exec(conn, "SELECT kind, provider FROM meta_title WHERE id = $1::bigint", 1, params, &title,
	        error))
		return FALSE;
	if (axis_db_result_get_n_rows(title) == 0 || g_strcmp0(axis_db_result_get_text(title, 0, 0), "series") != 0) {
		g_set_error_literal(error, AXIS_TV_ERROR, AXIS_TV_ERROR_INVALID, "That is not a series Axis knows.");
		return FALSE;
	}
	/* A series follows its record provider's own numbering, named here.  One
	 * Axis knows from a secondary provider alone (TheTVDB) cannot be added
	 * until a series can follow it (add-metadata-tvdb, V3). */
	record = axis_meta_provider_find(self->meta, axis_db_result_get_text(title, 0, 1));
	if (record == NULL || record->secondary) {
		g_set_error(error, AXIS_TV_ERROR, AXIS_TV_ERROR_INVALID, "Axis knows this series from %s alone: it can be "
			"added once TMDb knows it.", record != NULL ? record->label :
			g_strcmp0(axis_db_result_get_text(title, 0, 1), "tvdb") == 0 ? "TheTVDB" : "another provider");
		return FALSE;
	}
	if (!check_spec(self, conn, spec, &checked, error) ||
	    !check_source(self, conn, title_text, axis_db_result_get_text(title, 0, 1), spec->source, error)) {
		checked_clear(&checked);
		return FALSE;
	}
	profile_text = axis_tv_int_text(checked.profile_id);
	root_text = axis_tv_int_text(checked.root_id);
	params[0] = title_text;
	params[1] = profile_text;
	params[2] = root_text;
	params[3] = axis_tv_monitor_name(spec->monitor);
	params[4] = spec->monitor == AXIS_TV_MONITOR_ALL || spec->monitor == AXIS_TV_MONITOR_FUTURE ? "true" : "false";
	params[5] = spec->user;
	/* The numbering it follows, from the start. */
	params[6] = spec->source != NULL ? spec->source : axis_db_result_get_text(title, 0, 1);
	/* Its kind: anime only when the form's box was ticked or the other app
	 * has it so; never by anything Axis reads of the title. */
	params[7] = spec->anime ? AXIS_TV_KIND_ANIME : AXIS_TV_KIND_STANDARD;
	ok = axis_db_conn_exec(conn, "INSERT INTO series (title_id, quality_profile_id, root_id, monitor_choice,"
		" monitor_new, added_by, episode_source, kind) VALUES ($1::bigint, $2::bigint, $3::bigint, $4, $5::boolean, $6,"
		" $7, $8) RETURNING id", 8, params, &inserted, &local);
	if (!ok) {
		checked_clear(&checked);
		if (g_error_matches(local, AXIS_DB_ERROR, AXIS_DB_ERROR_UNIQUE_VIOLATION)) {
			g_set_error_literal(error, AXIS_TV_ERROR, AXIS_TV_ERROR_EXISTS, "that series is among your series "
				"already");
			return FALSE;
		}
		g_propagate_error(error, g_steal_pointer(&local));
		return FALSE;
	}
	axis_db_result_get_int64(inserted, 0, 0, series_id);
	ok = axis_tv_store_series_one(conn, *series_id, &series, error) && series != NULL &&
		axis_tv_sync_in_transaction(self, conn, series, spec, NULL, error);
	/* Its episodes already on disk (identified) are in the library at once:
	 * only the missing monitored ones are wanted. */
	if (ok) {
		guint linked = 0;
		g_autofree gchar *on_disk = NULL;

		ok = axis_tv_link_identified(conn, *series_id, spec->title_id, &linked, error);
		/* What is to be got must go where it can be imported (a series
		 * managed where its files are, searching nothing, need not; nor one
		 * migrated, which searches nothing until a person starts it). */
		ok = ok && ((linked > 0 && !spec->search_now) || spec->brought_from != NULL ||
			check_writable(self, checked.root_id, checked.root_name, error));
		if (linked > 0)
			on_disk = g_strdup_printf(" %u episode %s on disk already, and those episodes are in the library.", linked,
				linked == 1 ? "file was" : "files were");
		if (ok && spec->brought_from != NULL)
			ok = axis_tv_store_eventf(conn, series, 0, "added", spec->user, error, "Migrated from %s%s%s, with the "
				"quality profile %s, the library folder %s, numbered as %s numbers it, monitored as it was there.%s%s "
				"Axis does not search for it until searching is started.", spec->brought_from,
				spec->user != NULL ? " by " : "", spec->user != NULL ? spec->user : "", checked.profile_name,
				checked.root_name, axis_tv_source_label(series->episode_source), on_disk != NULL ? on_disk : "",
				spec->anime ? " Marked as anime, as it is there." : "");
		else if (ok && spec->anime)
			/* An anime series added by hand: its history says what it was
			 * marked as and which numbering that gave it. */
			ok = axis_tv_store_eventf(conn, series, 0, "added", spec->user, error, "Added%s%s, with the quality "
				"profile %s, the destination %s, monitoring %s%s. Marked as anime, numbered as %s numbers it%s.%s",
				spec->user != NULL ? " by " : "", spec->user != NULL ? spec->user : "", checked.profile_name,
				checked.root_name, monitor, spec->specials ? " and the specials" : "",
				axis_tv_source_label(series->episode_source),
				g_strcmp0(series->episode_source, "tvdb") == 0 ? "" : ", which has no absolute numbers",
				on_disk != NULL ? on_disk : "");
		else
			/* TheTVDB's numbering is said; TMDb's, as ever, is not. */
			ok = ok && axis_tv_store_eventf(conn, series, 0, "added", spec->user, error, "Added%s%s, with the quality "
				"profile %s, the destination %s, monitoring %s%s.%s%s%s%s", spec->user != NULL ? " by " : "",
				spec->user != NULL ? spec->user : "", checked.profile_name, checked.root_name, monitor,
				spec->specials ? " and the specials" : "", axis_tv_source_is_tvdb(series->episode_source) ?
				" Numbered as " : "", axis_tv_source_is_tvdb(series->episode_source) ?
				axis_tv_source_label(series->episode_source) : "", axis_tv_source_is_tvdb(series->episode_source) ?
				" numbers it." : "", on_disk != NULL ? on_disk : "");
	}
	if (ok && spec->search_now && spec->brought_from == NULL) {
		guint queued = 0;

		ok = axis_tv_plan_series(self, conn, *series_id, "added", spec->user, 50, NULL, &queued, error);
	}
	if (ok && spec->take != NULL)
		ok = take_seasons(conn, series, spec->take, spec->user, error);
	checked_clear(&checked);
	return ok;
}

/* Whether the store holds @title_id as a series (its record not had now). */
static gboolean
stored_series(
	AxisTv *self,
	gint64  title_id
){
	g_autoptr(AxisDbResult) kind = NULL;
	g_autofree gchar *title = axis_tv_int_text(title_id);
	const gchar *params[1];

	params[0] = title;
	return axis_db_pool_exec(self->pool, "SELECT 1 FROM meta_title WHERE id = $1::bigint AND kind = 'series'", 1,
		params, &kind, NULL) && axis_db_result_get_n_rows(kind) > 0;
}

gboolean
axis_tv_add(
	AxisTv            *self,
	const AxisTvSpec  *spec,
	gint64            *series_id,
	GError           **error
){
	AxisMetaTitleAnswer answer;
	AxisTvSpec numbered = *spec;
	AxisDbConn *conn;
	g_autoptr(GError) local = NULL;
	g_autofree gchar *record_problem = NULL;
	gint64 id = 0;
	gboolean ok;
	gboolean series;

	/* Its record and its seasons' episodes first, outside the transaction:
	 * the provider may be slow.  A record not had in time (or only as kept
	 * from before) is said, never taken for one that names nothing; and the
	 * store says whether it is a series then. */
	memset(&answer, 0, sizeof(answer));
	if (!axis_meta_get_title(self->meta, spec->title_id, AXIS_TV_META_WAIT_MS, &answer, &local))
		record_problem = g_strdup(local->message);
	else if (answer.problem != NULL)
		record_problem = g_strdup(answer.problem);
	series = answer.title != NULL ? answer.title->kind == AXIS_META_KIND_SERIES : stored_series(self, spec->title_id);
	if (series)
		axis_tv_fetch_seasons(self, spec->title_id, NULL, AXIS_TV_META_WAIT_MS);
	axis_meta_title_answer_clear(&answer);
	/* Its numbering, from the start: the one named, the default for new
	 * series, or (marked as anime, no numbering named, TMDb's the default)
	 * the one that carries absolute numbers when it can be had (question
	 * 1).  TheTVDB's order that cannot be had now adds nothing. */
	if (series && spec->brought_from == NULL && !numbering(self, spec, record_problem, &numbered.source, error))
		return FALSE;
	spec = &numbered;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, error) && axis_tv_add_in_transaction(self, conn, spec, &id, error) &&
		axis_db_conn_commit(conn, error);
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	if (ok && series_id != NULL)
		*series_id = id;
	/* (Rolled back: nothing was taken.) */
	if (!ok && spec->take != NULL) {
		g_array_set_size(spec->take->taken, 0);
		spec->take->searches = 0;
	}
	/* A series that follows TheTVDB now: its notice and its key's at once. */
	if (ok && axis_tv_source_is_tvdb(spec->source))
		axis_tv_note_followed(self);
	return ok;
}

/* The series locked and read in the open transaction, or NOT_FOUND. */
static gboolean
locked_series(
	AxisDbConn     *conn,
	gint64          series_id,
	AxisTvSeries  **series,
	GError        **error
){
	gboolean found = FALSE;

	*series = NULL;
	if (!axis_tv_store_lock(conn, series_id, &found, error))
		return FALSE;
	if (!found || !axis_tv_store_series_one(conn, series_id, series, error) || *series == NULL) {
		if (error != NULL && *error == NULL)
			g_set_error_literal(error, AXIS_TV_ERROR, AXIS_TV_ERROR_NOT_FOUND, "there is no such series");
		return FALSE;
	}
	return TRUE;
}

typedef gboolean (*InTransaction)(AxisTv *self, AxisDbConn *conn, gpointer data, GError **error);

static gboolean
in_transaction(
	AxisTv         *self,
	InTransaction   func,
	gpointer        data,
	GError        **error
){
	AxisDbConn *conn = axis_db_pool_acquire(self->pool, error);
	gboolean ok;

	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, error) && func(self, conn, data, error) && axis_db_conn_commit(conn, error);
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

typedef struct
{
	gint64            series_id;
	const AxisTvSpec *spec;
	gint64            item;
	gint              season;
	gboolean          flag;
	const gchar      *user;
	guint             count;
	AxisTvEdited      edited;
} Change;

/* The series' searches queued and running now, a manual search's list not
 * counted; of those running, the ones whose job searched again already after
 * an earlier change of profile, in this run or an earlier attempt
 * (axis_tv_run_search()): they do not search again. */
static gboolean
searches_in_flight(
	AxisDbConn  *conn,
	gint64       series_id,
	guint       *queued,
	guint       *running,
	guint       *running_again,
	GError     **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *prefix = g_strdup_printf(AXIS_TV_SEARCH_KEY_PREFIX "%" G_GINT64_FORMAT ":", series_id);
	const gchar *params[2];
	gint64 n = 0;

	*queued = 0;
	*running = 0;
	*running_again = 0;
	params[0] = prefix;
	params[1] = AXIS_TV_SEARCH_KIND;
	if (!axis_db_conn_exec(conn, "SELECT count(*) FILTER (WHERE state = 'queued'), count(*) FILTER (WHERE state ="
	        " 'running'), count(*) FILTER (WHERE state = 'running' AND payload->>'searched_again' IS NOT NULL) FROM job"
	        " WHERE dedupe_key IS NOT NULL AND state IN ('queued', 'running') AND starts_with(dedupe_key, $1)"
	        " AND strpos(dedupe_key, ':list:') = 0 AND kind = $2", 2, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) > 0 && axis_db_result_get_int64(row, 0, 0, &n))
		*queued = (guint)CLAMP(n, 0, G_MAXUINT);
	if (axis_db_result_get_n_rows(row) > 0 && axis_db_result_get_int64(row, 0, 1, &n))
		*running = (guint)CLAMP(n, 0, G_MAXUINT);
	if (axis_db_result_get_n_rows(row) > 0 && axis_db_result_get_int64(row, 0, 2, &n))
		*running_again = (guint)CLAMP(n, 0, G_MAXUINT);
	return TRUE;
}

/* With a new profile: every wanted episode searched for again now, as the
 * scheduler groups them, their waits set back; and the item the change was
 * made from, whatever the scheduler would make of it.  What the old profile
 * queued goes first (axis_tv_withdraw_searches()): kept, it held its
 * episodes from the plan, and a season whose pack the old profile refused
 * was then searched only episode by episode.  A series that cannot be
 * searched now (its destination offline) has them withdrawn all the same,
 * and no person's search asked for again: run now, each would only fail and
 * put its episodes' next search off by the floor, where withdrawn they stay
 * due, and the scheduler plans them afresh, whole seasons first, once the
 * series can be searched.  @after: (out): the series as it is after the
 * change. */
static gboolean
search_with_new_profile(
	AxisTv         *self,
	AxisDbConn     *conn,
	Change         *change,
	AxisTvSeries  **after,
	GError        **error
){
	g_autofree gchar *id = axis_tv_int_text(change->series_id);
	g_autofree gchar *floor = axis_tv_int_text(axis_tv_setting_duration(self, AXIS_TV_SETTING_FLOOR, 6 * 3600));
	const gchar *params[2];
	gboolean created = FALSE;
	gboolean searchable;
	gboolean held;
	guint withdrawn = 0;
	guint again = 0;
	guint not_asked = 0;
	guint queued = 0;
	guint live = 0;

	*after = NULL;
	params[0] = id;
	params[1] = floor;
	/* (The series' row is written already: whether it can be searched is
	 * known before anything is withdrawn.  At most 50 searches at once, as
	 * before, or as many as were withdrawn: never fewer queued than the old
	 * profile had.) */
	if (!axis_db_conn_exec(conn, "UPDATE series_episode SET next_search_at = NULL, search_floor_s = $2::integer"
	        " WHERE series_id = $1::bigint AND gone_at IS NULL AND monitored", 2, params, NULL, error) ||
	    !axis_tv_store_series_one(conn, change->series_id, after, error))
		return FALSE;
	searchable = *after != NULL && axis_tv_series_searchable(*after);
	held = *after != NULL && axis_tv_hold_stops((*after)->search_hold);
	if (!axis_tv_withdraw_searches(conn, change->series_id, searchable, &withdrawn, &again, &not_asked, error) ||
	    !axis_tv_plan_series(self, conn, change->series_id, "profile", change->user, MAX(50, withdrawn), NULL,
	        &queued, error))
		return FALSE;
	queued += again;
	/* (Not while it cannot be searched: that search would only fail.) */
	if (searchable && change->item > 0) {
		if (!axis_tv_store_enqueue_search(conn, change->series_id, AXIS_TV_SCOPE_EPISODE, change->item, "profile",
		        change->user, &created, error))
			return FALSE;
		queued += created ? 1 : 0;
	} else if (searchable && change->season >= 0) {
		if (!axis_tv_store_enqueue_search(conn, change->series_id, AXIS_TV_SCOPE_SEASON, change->season, "profile",
		        change->user, &created, error))
			return FALSE;
		queued += created ? 1 : 0;
	}
	change->edited.searches = queued;
	change->edited.asked_again = again;
	change->edited.withdrawn = withdrawn;
	change->edited.not_asked = not_asked;
	/* (A held series' hold is why nothing of Axis's own is queued, whatever
	 * else; it is said why only when a person's search was not queued
	 * again, since that person has to search again.) */
	change->edited.cannot_search = !searchable && *after != NULL && (!held || not_asked > 0);
	/* What else is queued is a person's own, from before: the change queued
	 * every other one there is. */
	if (!searches_in_flight(conn, change->series_id, &live, &change->edited.running, &change->edited.running_again,
	        error))
		return FALSE;
	change->edited.waiting = live > queued ? live - queued : 0;
	return TRUE;
}

/* Why @after cannot be searched now (a clause: "The new profile cannot be
 * used"), and when it can be (@when: "once the profile can be used"). */
static gchar *
cannot_search_why(
	const AxisTvSeries  *after,
	const gchar        **when
){
	if (!after->profile_usable) {
		*when = "once the profile can be used";
		return g_strdup("The new profile cannot be used");
	}
	if (after->root_id <= 0) {
		*when = "once it has one";
		return g_strdup("It has no destination root");
	}
	*when = "once the destination is back";
	return g_strdup_printf("Its destination, %s, is on %s, which is not online", after->root_name != NULL ?
		after->root_name : "its root", after->volume_name != NULL ? after->volume_name : "a volume");
}

/* Why Axis queues none of its own searches for @after, which cannot be
 * searched now, and when it does; or, on a held series, why the @not_asked
 * searches a person asked for are not queued again; with a space first. */
static gchar *
cannot_search_text(
	const AxisTvSeries  *after,
	gboolean             held,
	guint                not_asked
){
	const gchar *when = NULL;
	g_autofree gchar *why = cannot_search_why(after, &when);

	if (held)
		return g_strdup_printf(" %s, so %u %s that someone asked for %s not queued again: search again %s.", why,
			not_asked, not_asked == 1 ? "search" : "searches", not_asked == 1 ? "is" : "are", when);
	return g_strdup_printf(" %s, so Axis queues no search of its own now: it searches for the series' wanted episodes "
		"%s.", why, when);
}

/* What the history says of the searches after a new profile, with a space
 * first; the series is @series as it was before the change, and @after as
 * it is now. */
static gchar *
profile_searches_text(
	AxisDbConn          *conn,
	const AxisTvSeries  *series,
	const AxisTvSeries  *after,
	const AxisTvEdited  *edited,
	GError             **error
){
	g_autoptr(GString) text = g_string_new(NULL);
	gboolean held = axis_tv_hold_stops(series->search_hold);
	gboolean no_own = held || (edited->cannot_search && after != NULL);
	guint waiting = edited->waiting;
	guint running = edited->running;
	guint again = MIN(edited->running_again, running);

	if (held && edited->searches + waiting + running + edited->not_asked > 0) {
		/* Not "nothing is wanted": what is queued or running is a person's,
		 * or a person's search was not queued again (below). */
		g_string_append(text, " The series was migrated and is held, so Axis queues no search of its own.");
	} else if (!held && edited->cannot_search && after != NULL) {
		g_autofree gchar *why = cannot_search_text(after, FALSE, 0);

		g_string_append(text, why);
	} else if (edited->searches > 0) {
		g_string_append_printf(text, " %u %s queued for its wanted episodes with it", edited->searches,
			edited->searches == 1 ? "search is" : "searches are");
		if (edited->withdrawn > 0)
			g_string_append_printf(text, ", in place of %u queued with the old one", edited->withdrawn);
		g_string_append_c(text, '.');
	} else if (waiting + running > 0) {
		/* Not "nothing is wanted": searches for it are queued or running. */
		g_string_append(text, " No new search is queued.");
	} else {
		/* Nothing queued: because nothing is wanted, or because what is
		 * missing was migrated and is held.  The history says which. */
		g_autoptr(AxisDbResult) found = NULL;
		g_autofree gchar *id = axis_tv_int_text(series->id);
		const gchar *params[1];
		gint64 n = 0;

		params[0] = id;
		if (!axis_db_conn_exec(conn, "SELECT count(*) FROM series_episode e WHERE e.series_id = $1::bigint"
		        " AND e.gone_at IS NULL AND " AXIS_TV_EPISODE_HELD_SQL("e"), 1, params, &found, error))
			return NULL;
		if (axis_db_result_get_n_rows(found) > 0)
			axis_db_result_get_int64(found, 0, 0, &n);
		if (held)
			g_string_append(text, " The series was migrated and is held, so nothing is searched for until searching "
				"is started.");
		else if (n > 0)
			g_string_append_printf(text, " Nothing is searched for: %" G_GINT64_FORMAT " %s held apart because Sonarr "
				"has a file for %s that Axis does not see, and nothing else of it is wanted under the profile now.", n,
				n == 1 ? "episode is" : "episodes are", n == 1 ? "it" : "each");
		else
			g_string_append(text, " Nothing of it is wanted under it now, so nothing is searched for.");
	}
	/* Held, or not searchable now: the searches queued are only a person's,
	 * asked for again in place of their narrower ones. */
	if (no_own && edited->asked_again > 0)
		g_string_append_printf(text, " %u %s that someone asked for %s queued again with it.", edited->asked_again,
			edited->asked_again == 1 ? "search" : "searches", edited->asked_again == 1 ? "is" : "are");
	/* Held, and not searchable now: nothing searches it by itself, so the
	 * person whose search was not queued again has to search again. */
	if (held && edited->cannot_search && edited->not_asked > 0 && after != NULL) {
		g_autofree gchar *why = cannot_search_text(after, TRUE, edited->not_asked);

		g_string_append(text, why);
	}
	if (edited->withdrawn > 0 && (no_own || edited->searches == 0))
		g_string_append_printf(text, " The %u %s queued with the old one %s withdrawn.", edited->withdrawn,
			edited->withdrawn == 1 ? "search" : "searches", edited->withdrawn == 1 ? "was" : "were");
	/* Queued or running already: what each does with the new profile. */
	if (waiting > 0)
		g_string_append_printf(text, " %u %s for it %s queued already, and %s with it.", waiting,
			waiting == 1 ? "search" : "searches", waiting == 1 ? "was" : "were", waiting == 1 ? "runs" : "run");
	if (running - again > 0)
		g_string_append_printf(text, " %u %s for it %s running, begun with the old profile; %s again with the new "
			"one if the old one accepts nothing it found.", running - again, running - again == 1 ? "search" :
			"searches", running - again == 1 ? "is" : "are", running - again == 1 ? "it searches" : "each searches");
	/* A search searches again once for each job, whatever attempt of it
	 * runs (axis_tv_run_search()): this run of it, or an earlier one, did. */
	if (again > 0)
		g_string_append_printf(text, " %u %s for it searched again already, after an earlier change of profile, and "
			"%s not search again.", again, again == 1 ? "search" : "searches", again == 1 ? "does" : "do");
	return g_string_free(g_steal_pointer(&text), FALSE);
}

static gboolean
edit_one(
	AxisTv      *self,
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	Change *change = data;
	g_autoptr(AxisTvSeries) series = NULL;
	g_autoptr(GString) changes = g_string_new(NULL);
	g_autofree gchar *id = axis_tv_int_text(change->series_id);
	g_autofree gchar *profile = NULL;
	g_autofree gchar *root = NULL;
	g_autofree gchar *searched = NULL;
	g_autoptr(AxisTvSeries) after = NULL;
	Checked checked;
	const gchar *params[3];
	gboolean ok;

	if (!locked_series(conn, change->series_id, &series, error))
		return FALSE;
	if (!check_spec(self, conn, change->spec, &checked, error)) {
		checked_clear(&checked);
		return FALSE;
	}
	change->edited.profile_changed = checked.profile_id != series->profile_id;
	if (change->edited.profile_changed)
		g_string_append_printf(changes, "the quality profile to %s", checked.profile_name);
	if (checked.root_id != series->root_id)
		g_string_append_printf(changes, "%sthe destination to %s", changes->len > 0 ? ", " : "", checked.root_name);
	if (changes->len == 0) {
		checked_clear(&checked);
		return TRUE;
	}
	change->edited.changed = TRUE;
	profile = axis_tv_int_text(checked.profile_id);
	root = axis_tv_int_text(checked.root_id);
	params[0] = id;
	params[1] = profile;
	params[2] = root;
	ok = axis_db_conn_exec(conn, "UPDATE series SET quality_profile_id = $2::bigint, root_id = $3::bigint,"
		" updated_at = now() WHERE id = $1::bigint", 3, params, NULL, error);
	/* A new profile: what it wants is searched for now, not after the waits
	 * the old one's verdicts earned.  A new destination alone changes no
	 * verdict. */
	ok = ok && (!change->edited.profile_changed || search_with_new_profile(self, conn, change, &after, error));
	if (ok && change->edited.profile_changed) {
		searched = profile_searches_text(conn, series, after, &change->edited, error);
		ok = searched != NULL;
	}
	ok = ok && axis_tv_store_eventf(conn, series, 0, "changed", change->user, error, "Changed%s%s: %s.%s",
		change->user != NULL ? " by " : "", change->user != NULL ? change->user : "", changes->str,
		searched != NULL ? searched : "");
	checked_clear(&checked);
	return ok;
}

gboolean
axis_tv_edit_full(
	AxisTv            *self,
	gint64             series_id,
	const AxisTvSpec  *spec,
	gint64             episode,
	gint               season,
	AxisTvEdited      *edited,
	GError           **error
){
	Change change;
	gboolean ok;

	memset(&change, 0, sizeof(change));
	change.series_id = series_id;
	change.spec = spec;
	change.user = spec->user;
	change.item = episode;
	change.season = season;
	ok = in_transaction(self, edit_one, &change, error);
	if (ok && edited != NULL)
		*edited = change.edited;
	return ok;
}

gboolean
axis_tv_edit(
	AxisTv            *self,
	gint64             series_id,
	const AxisTvSpec  *spec,
	GError           **error
){
	return axis_tv_edit_full(self, series_id, spec, 0, -1, NULL, error);
}

/* ── The kind of a series (add-anime-support, A1) ───────────────── */

gboolean
axis_tv_tvdb_offered(AxisTv *self)
{
	const AxisMetaProviderInfo *tvdb = axis_meta_provider_find(self->meta, "tvdb");

	return tvdb != NULL && axis_meta_provider_offered(self->meta, tvdb);
}

const gchar *
axis_tv_anime_source(
	AxisTv *self,
	gint64  title_id
){
	g_autoptr(AxisDbResult) held = NULL;
	g_autoptr(GError) local = NULL;
	g_autofree gchar *title = axis_tv_int_text(title_id);
	const gchar *params[1];

	/* THE answer to the proposal's question 1, in this one function: TheTVDB's
	 * aired order from the start, when Axis has a key and TheTVDB lists the
	 * series; else whatever any new series follows.  (The other answer, "as
	 * every new series", is this function returning NULL.) */
	if (!axis_tv_tvdb_offered(self))
		return NULL;
	/* A series whose episodes Identify holds on disk ("Manage this series")
	 * keeps the numbering those files were read under: under another, a file
	 * named for an episode that numbering lacks would be linked to nothing and
	 * its episode wanted again.  Its numbering is changed on the page that
	 * shows how each episode would map first. */
	{
		AxisDbConn *conn = axis_db_pool_acquire(self->pool, NULL);
		gboolean on_disk = TRUE;

		if (conn == NULL)
			return NULL;
		if (!axis_tv_store_is_on_disk(conn, title_id, &on_disk, NULL))
			on_disk = TRUE;
		axis_db_pool_release(self->pool, conn);
		if (on_disk)
			return NULL;
	}
	/* The whole order, asked for when it is not fresh; a provider that does
	 * not answer leaves what the store holds. */
	axis_tv_fetch_seasons(self, title_id, "tvdb", AXIS_TV_META_WAIT_MS);
	params[0] = title;
	if (!axis_db_pool_exec(self->pool, "SELECT 1 FROM meta_episode WHERE title_id = $1::bigint AND source = 'tvdb'"
	        " LIMIT 1", 1, params, &held, &local)) {
		g_debug("series: whether TheTVDB lists a title could not be read: %s", local->message);
		return NULL;
	}
	return axis_db_result_get_n_rows(held) > 0 ? "tvdb" : NULL;
}

static gboolean
kind_one(
	AxisTv      *self,
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	Change *change = data;
	g_autoptr(AxisTvSeries) series = NULL;
	g_autofree gchar *id = axis_tv_int_text(change->series_id);
	const gchar *params[2];

	if (!locked_series(conn, change->series_id, &series, error))
		return FALSE;
	if (series->anime == change->flag)
		return TRUE;
	change->count = 1;
	params[0] = id;
	params[1] = change->flag ? AXIS_TV_KIND_ANIME : AXIS_TV_KIND_STANDARD;
	/* One write and one line: no file, link, episode, monitoring or numbering
	 * changes with the kind, and nothing is searched for. */
	return axis_db_conn_exec(conn, "UPDATE series SET kind = $2, updated_at = now() WHERE id = $1::bigint", 2, params,
			NULL, error) &&
		axis_tv_store_eventf(conn, series, 0, "changed", change->user, error, change->flag ?
			"Marked as anime%s%s. Nothing else changed: no file, no link and no numbering." :
			"No longer marked as anime%s%s. Nothing else changed: no file, no link and no numbering.",
			change->user != NULL ? " by " : "", change->user != NULL ? change->user : "");
}

gboolean
axis_tv_set_kind(
	AxisTv       *self,
	gint64        series_id,
	gboolean      anime,
	const gchar  *user,
	gboolean     *changed,
	GError      **error
){
	Change change;
	gboolean ok;

	memset(&change, 0, sizeof(change));
	change.series_id = series_id;
	change.flag = anime;
	change.user = user;
	ok = in_transaction(self, kind_one, &change, error);
	if (ok && changed != NULL)
		*changed = change.count > 0;
	return ok;
}

/* The monitored episodes of a season with no air date and no file, not in
 * flight: the scheduler never takes them; a person may. */
static gboolean
undated_one(
	AxisTv      *self,
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	Change *change = data;
	g_autoptr(AxisTvSeries) series = NULL;
	g_autoptr(GPtrArray) episodes = NULL;
	g_autofree gchar *ids = g_strdup_printf("{%" G_GINT64_FORMAT "}", change->series_id);
	guint found = 0;
	guint i;

	if (!locked_series(conn, change->series_id, &series, error) ||
	    !axis_tv_store_episodes(conn, ids, FALSE, &episodes, error))
		return FALSE;
	for (i = 0; i < episodes->len && change->count < 100; i++) {
		const AxisTvEpisode *e = g_ptr_array_index(episodes, i);
		gboolean created = FALSE;

		/* (Of a held series: a person's searches, which pass by their cause;
		 * never an episode held apart.) */
		if (e->season != change->season || e->gone || !e->monitored || e->air_date != NULL || e->n_files > 0 ||
		    axis_tv_episode_in_flight(e) || axis_tv_hold_stops(e->search_hold))
			continue;
		found++;
		if (!axis_tv_store_enqueue_search(conn, change->series_id, AXIS_TV_SCOPE_EPISODE, e->id, "manual",
		        change->user, &created, error))
			return FALSE;
		change->count += created ? 1 : 0;
	}
	if (found == 0) {
		g_set_error_literal(error, AXIS_TV_ERROR, AXIS_TV_ERROR_INVALID, "no monitored episode of that season is "
			"missing without an air date");
		return FALSE;
	}
	if (change->count == 0)
		return TRUE;
	{
		g_autofree gchar *where = change->season == 0 ? g_strdup("the specials") :
			g_strdup_printf("season %d", change->season);

		return axis_tv_store_eventf(conn, series, 0, "searched", change->user, error, "A search of the %u %s of %s "
			"with no air date asked for%s%s: %u %s queued.", found, found == 1 ? "episode" : "episodes", where,
			change->user != NULL ? " by " : "", change->user != NULL ? change->user : "", change->count,
			change->count == 1 ? "search" : "searches");
	}
}

gboolean
axis_tv_request_undated(
	AxisTv       *self,
	gint64        series_id,
	gint          season,
	const gchar  *user,
	guint        *queued,
	GError      **error
){
	Change change;
	gboolean ok;

	memset(&change, 0, sizeof(change));
	change.series_id = series_id;
	change.season = season;
	change.user = user;
	ok = in_transaction(self, undated_one, &change, error);
	if (ok && queued != NULL)
		*queued = change.count;
	return ok;
}

static gboolean
remove_one(
	AxisTv      *self,
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	Change *change = data;
	g_autoptr(AxisTvSeries) series = NULL;
	g_autofree gchar *id = axis_tv_int_text(change->series_id);
	g_autofree gchar *label = NULL;
	g_autofree gchar *text = NULL;
	const gchar *params[1];

	if (!locked_series(conn, change->series_id, &series, error))
		return FALSE;
	params[0] = id;
	/* What a person unlinked by hand from the series is no longer held back by
	 * it (library_hand_unlink names an owner without a foreign key). */
	if (!axis_db_conn_exec(conn, "DELETE FROM library_hand_unlink WHERE module = '" AXIS_TV_MODULE_ID "'"
	        " AND owner_id = $1::bigint", 1, params, NULL, error) ||
	    !axis_db_conn_exec(conn, "DELETE FROM series WHERE id = $1::bigint", 1, params, NULL, error))
		return FALSE;
	label = axis_tv_series_label(series->title, series->year);
	text = g_strdup_printf("Removed%s%s. No file was touched, and any download in progress was left with its client.",
		change->user != NULL ? " by " : "", change->user != NULL ? change->user : "");
	return axis_tv_store_event(conn, 0, series->title_id, label, 0, "removed", text, change->user, 0, 0, error);
}

gboolean
axis_tv_remove(
	AxisTv       *self,
	gint64        series_id,
	const gchar  *user,
	GError      **error
){
	Change change;

	memset(&change, 0, sizeof(change));
	change.series_id = series_id;
	change.user = user;
	if (!in_transaction(self, remove_one, &change, error))
		return FALSE;
	axis_tv_note_followed(self);
	return TRUE;
}

/* ── A series' files deleted (delete-with-files) ──────────────────── */

static gboolean season_one(AxisTv *self, AxisDbConn *conn, gpointer data, GError **error);

#define EPISODE_CODE_OF(e) "'S' || lpad(" e ".season_number::text, 2, '0') || 'E' || lpad(" e ".number::text, 2, '0')"

typedef struct
{
	gint64                 series_id;
	gint                   season;	/* -1: the whole series, which is removed */
	gint64                 title_id;	/* else: a series on disk that Axis does not manage */
	const gchar           *digest;	/* (nullable) the review only */
	gboolean               stop_monitoring;
	const gchar           *user;
	AxisImportTitleFiles  *plan;	/* out */
	gboolean               stale;	/* out */
	gboolean               done;	/* out */
} Files;

/* How many folders above a file of the series may go once empty: a season's
 * file its own folder when that is the season's (its name reads as that
 * season: "Season 02", "S2", "Specials"); a whole series' file its own folder
 * and, when that is a season folder, the series' folder above it. */
static guint
folders_for(
	const gchar *rel,
	gint         season
){
	const gchar *slash = rel != NULL ? strrchr(rel, '/') : NULL;
	g_autofree gchar *dir = NULL;
	g_autofree gchar *shown = NULL;
	const gchar *last;
	gint read;

	if (slash == NULL)
		return 0;
	dir = g_strndup(rel, (gsize)(slash - rel));
	last = strrchr(dir, '/');
	shown = axis_library_name_display(last != NULL ? last + 1 : dir);
	read = axis_identify_season_folder(shown);
	if (season >= 0)
		return read == season ? 1 : 0;
	return read >= 0 ? 2 : 1;
}

/* The series' video files (of the season, or all), each with what it holds
 * and, for a season, what it holds of another season, which keeps it.  For
 * the whole series also the files that identification ties to its title and
 * places on no episode (AXIS_TV_NO_EPISODE_WHERE, the series' page's "Files
 * on disk on no episode"), which nothing links to it: each marked as on no
 * episode and as tied, so that the job takes it only while identification
 * still ties it to the title. */
static gboolean
files_videos(
	AxisDbConn   *conn,
	gint64        series_id,
	gint          season,
	GPtrArray   **videos,
	GError      **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *id = axis_tv_int_text(series_id);
	g_autofree gchar *number = axis_tv_int_text(season);
	const gchar *params[2];
	guint i;

	*videos = NULL;
	params[0] = id;
	params[1] = number;
	if (!axis_db_conn_exec(conn, "SELECT sf.file_id, lf.rel_path,"
	        " string_agg(" EPISODE_CODE_OF("e") ", ', ' ORDER BY e.season_number, e.number) FILTER (WHERE e.id IS NOT NULL),"
	        " array_agg(e.id ORDER BY e.season_number, e.number) FILTER (WHERE e.id IS NOT NULL),"
	        " string_agg(" EPISODE_CODE_OF("e") ", ', ' ORDER BY e.season_number, e.number)"
	        "  FILTER (WHERE e.id IS NOT NULL AND e.season_number <> $2::integer)"
	        " FROM series_file sf JOIN library_file lf ON lf.id = sf.file_id"
	        " LEFT JOIN series_file_episode x ON x.file_id = sf.file_id"
	        " LEFT JOIN series_episode e ON e.id = x.episode_id AND e.series_id = sf.series_id"
	        " WHERE sf.series_id = $1::bigint AND lf.kind <> 'subtitle' GROUP BY sf.file_id, lf.rel_path"
	        " HAVING $2::integer < 0 OR bool_or(e.season_number = $2::integer) ORDER BY lf.rel_path, sf.file_id",
	        2, params, &rows, error))
		return FALSE;
	*videos = g_ptr_array_new_with_free_func((GDestroyNotify)axis_import_title_video_free);
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		AxisImportTitleVideo *video = axis_import_title_video_new();
		const gchar *ids = axis_db_result_get_text(rows, i, 3);
		const gchar *outside = axis_db_result_get_text(rows, i, 4);

		axis_db_result_get_int64(rows, i, 0, &video->library_file_id);
		video->label = g_strdup(axis_db_result_get_text(rows, i, 2));
		if (ids != NULL && ids[0] == '{') {
			g_auto(GStrv) parts = g_strsplit_set(ids, "{},", -1);
			guint j;

			for (j = 0; parts[j] != NULL; j++) {
				gint64 v;

				if (parts[j][0] == '\0')
					continue;
				v = g_ascii_strtoll(parts[j], NULL, 10);
				if (v > 0)
					g_array_append_val(video->items, v);
			}
		}
		if (season >= 0 && outside != NULL && outside[0] != '\0')
			video->left = g_strdup_printf("it also holds %s, which %s not in %s", outside,
				strchr(outside, ',') != NULL ? "are" : "is", season == 0 ? "the specials" : "this season");
		video->folders = folders_for(axis_db_result_get_text(rows, i, 1), season);
		video->no_item = video->items->len == 0;
		g_ptr_array_add(*videos, video);
	}
	if (season < 0) {
		g_autoptr(AxisDbResult) unplaced = NULL;

		if (!axis_db_conn_exec(conn, "SELECT llf.id, llf.rel_path, s.title_id FROM series s,"
		        AXIS_TV_ON_DISK_TABLES " WHERE s.id = $1::bigint AND" AXIS_TV_NO_EPISODE_WHERE("s.title_id")
		        " AND llf.kind <> 'subtitle'"
		        " AND NOT EXISTS (SELECT 1 FROM series_file sf WHERE sf.file_id = llf.id AND sf.series_id = s.id)"
		        " ORDER BY llf.rel_path, llf.id", 1, params, &unplaced, error)) {
			g_clear_pointer(videos, g_ptr_array_unref);
			return FALSE;
		}
		for (i = 0; i < axis_db_result_get_n_rows(unplaced); i++) {
			AxisImportTitleVideo *video = axis_import_title_video_new();

			axis_db_result_get_int64(unplaced, i, 0, &video->library_file_id);
			axis_db_result_get_int64(unplaced, i, 2, &video->tied_title_id);
			video->folders = folders_for(axis_db_result_get_text(unplaced, i, 1), -1);
			video->no_item = TRUE;
			g_ptr_array_add(*videos, video);
		}
	}
	return TRUE;
}

/* A download on the way for an episode of the season: its import would
 * place a file in it. */
static gboolean
files_grab(
	AxisDbConn   *conn,
	gint64        series_id,
	gint          season,
	gchar       **busy,
	GError      **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *id = axis_tv_int_text(series_id);
	g_autofree gchar *number = axis_tv_int_text(season);
	const gchar *params[2];

	*busy = NULL;
	params[0] = id;
	params[1] = number;
	if (!axis_db_conn_exec(conn, "SELECT " EPISODE_CODE_OF("e") ", g.release_name FROM series_grab_episode ge"
	        " JOIN series_grab g ON g.id = ge.grab_id JOIN series_episode e ON e.id = ge.episode_id"
	        " WHERE g.closed_at IS NULL AND e.series_id = $1::bigint AND e.season_number = $2::integer"
	        " ORDER BY e.number LIMIT 1", 2, params, &rows, error))
		return FALSE;
	if (axis_db_result_get_n_rows(rows) > 0)
		*busy = g_strdup_printf("A download for %s is on the way (%s), and its import would place a file in this "
			"season. Wait for it, or remove that download on the Downloads page, then look again.",
			axis_db_result_get_text(rows, 0, 0), axis_db_result_get_text(rows, 0, 1) != NULL ?
			axis_db_result_get_text(rows, 0, 1) : "a release");
	return TRUE;
}

/*
 * The files of a series on disk that Axis does not manage: every video that
 * identification ties to its title (AXIS_TV_ON_DISK_TABLES), each marked as
 * tied, so that the job takes it only while identification still ties it to
 * the title and while nothing links it to a title (a series managed
 * meanwhile links its files, and keeps them).  Nothing is removed from Axis:
 * the job's run is as a removed title's (no owner to put a file back to).
 */
static gboolean
disk_files_one(
	AxisTv      *self,
	AxisDbConn  *conn,
	Files       *files,
	GError     **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GPtrArray) disk = NULL;
	g_autoptr(GPtrArray) videos = g_ptr_array_new_with_free_func((GDestroyNotify)axis_import_title_video_free);
	g_autofree gchar *id = axis_tv_int_text(files->title_id);
	g_autofree gchar *titles = g_strdup_printf("{%" G_GINT64_FORMAT "}", files->title_id);
	g_autofree gchar *label = NULL;
	const AxisTvOnDisk *on;
	AxisImportTitleFiles *plan;
	const gchar *params[1];
	guint i;

	params[0] = id;
	/* The title first, as managing it would take it. */
	if (!axis_db_conn_exec(conn, "SELECT 1 FROM meta_title WHERE id = $1::bigint AND kind = 'series' FOR UPDATE", 1,
	        params, &rows, error))
		return FALSE;
	if (axis_db_result_get_n_rows(rows) > 0 && !axis_tv_store_on_disk(conn, titles, NULL, &disk, error))
		return FALSE;
	if (disk == NULL || disk->len == 0) {
		g_set_error_literal(error, AXIS_TV_ERROR, AXIS_TV_ERROR_NOT_FOUND, "there is no such series on disk");
		return FALSE;
	}
	on = g_ptr_array_index(disk, 0);
	g_clear_pointer(&rows, axis_db_result_free);
	if (!axis_db_conn_exec(conn, "SELECT llf.id, llf.rel_path,"
	        " NOT EXISTS (SELECT 1 FROM library_episode_file v WHERE v.file_id = llf.id AND v.title_id = li.title_id)"
	        " FROM" AXIS_TV_ON_DISK_TABLES " WHERE li.state = 'linked' AND li.title_id = $1::bigint"
	        " AND llf.kind <> 'subtitle' ORDER BY llf.rel_path, llf.id", 1, params, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		AxisImportTitleVideo *video = axis_import_title_video_new();

		axis_db_result_get_int64(rows, i, 0, &video->library_file_id);
		video->tied_title_id = files->title_id;
		video->no_item = g_strcmp0(axis_db_result_get_text(rows, i, 2), "t") == 0;
		video->folders = folders_for(axis_db_result_get_text(rows, i, 1), -1);
		g_ptr_array_add(videos, video);
	}
	label = axis_tv_series_label(on->title, on->year);
	plan = axis_import_title_files_new(AXIS_TV_MODULE_ID, 0, -1);
	files->plan = plan;
	plan->title_id = files->title_id;
	plan->title_label = g_strdup(label);
	plan->label = g_strdup(label);
	plan->href = g_strdup_printf("/series/on-disk/%" G_GINT64_FORMAT, files->title_id);
	if (!axis_import_title_files_judge(self->import, conn, plan, videos, error))
		return FALSE;
	if (files->digest == NULL)
		return TRUE;
	if (plan->digest == NULL || strcmp(plan->digest, files->digest) != 0) {
		files->stale = TRUE;
		return TRUE;
	}
	if (plan->busy != NULL)
		return TRUE;
	if (plan->take->len == 0) {
		g_set_error_literal(error, AXIS_TV_ERROR, AXIS_TV_ERROR_INVALID, "it has no file to delete");
		return FALSE;
	}
	if (!axis_import_title_files_enqueue(self->import, conn, plan, files->user, TRUE, error))
		return FALSE;
	files->done = TRUE;
	{
		g_autofree gchar *size = axis_size_format(plan->bytes);
		g_autofree gchar *text = g_strdup_printf("Its files were asked to be deleted%s%s, as a series on disk that "
			"Axis does not manage: %u %s (%s) %s into the recycle folder of %s disk (job %" G_GINT64_FORMAT ").",
			files->user != NULL ? " by " : "", files->user != NULL ? files->user : "", plan->take->len,
			plan->take->len == 1 ? "file" : "files", size, plan->take->len == 1 ? "goes" : "go",
			plan->take->len == 1 ? "its" : "their", plan->job_id);

		return axis_tv_store_event(conn, 0, files->title_id, label, 0, "removed", text, files->user, 0, 0, error);
	}
}

static gboolean
files_one(
	AxisTv      *self,
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	Files *files = data;
	g_autoptr(AxisTvSeries) series = NULL;
	g_autoptr(GPtrArray) videos = NULL;
	g_autofree gchar *label = NULL;
	AxisImportTitleFiles *plan;

	if (self->import == NULL) {
		g_set_error_literal(error, AXIS_TV_ERROR, AXIS_TV_ERROR_UNUSABLE, "files cannot be deleted without the "
			"import module");
		return FALSE;
	}
	if (files->title_id > 0)
		return disk_files_one(self, conn, files, error);
	if (!locked_series(conn, files->series_id, &series, error))
		return FALSE;
	if (files->season >= 0) {
		g_autoptr(AxisDbResult) found = NULL;
		g_autofree gchar *id = axis_tv_int_text(files->series_id);
		g_autofree gchar *number = axis_tv_int_text(files->season);
		const gchar *params[2];

		params[0] = id;
		params[1] = number;
		if (!axis_db_conn_exec(conn, "SELECT 1 FROM series_season WHERE series_id = $1::bigint AND number = $2::integer"
		        " UNION ALL SELECT 1 FROM series_episode WHERE series_id = $1::bigint AND season_number = $2::integer"
		        " LIMIT 1", 2, params, &found, error))
			return FALSE;
		if (axis_db_result_get_n_rows(found) == 0) {
			g_set_error_literal(error, AXIS_TV_ERROR, AXIS_TV_ERROR_NOT_FOUND, "the series has no such season");
			return FALSE;
		}
	}
	if (!files_videos(conn, files->series_id, files->season, &videos, error))
		return FALSE;
	label = axis_tv_series_label(series->title, series->year);
	plan = axis_import_title_files_new(AXIS_TV_MODULE_ID, files->series_id, files->season);
	files->plan = plan;
	plan->title_id = series->title_id;
	plan->title_label = g_strdup(label);
	plan->label = files->season < 0 ? g_strdup(label) : files->season == 0 ?
		g_strdup_printf("the specials of %s", label) : g_strdup_printf("season %d of %s", files->season, label);
	plan->href = g_strdup_printf("/series/%" G_GINT64_FORMAT, files->series_id);
	if (!axis_import_title_files_judge(self->import, conn, plan, videos, error))
		return FALSE;
	if (plan->busy == NULL && files->season >= 0 && !files_grab(conn, files->series_id, files->season, &plan->busy,
	        error))
		return FALSE;
	/* The review alone; or a deletion that finds what was reviewed changed,
	 * or something in its way: nothing is written. */
	if (files->digest == NULL)
		return TRUE;
	if (plan->digest == NULL || strcmp(plan->digest, files->digest) != 0) {
		files->stale = TRUE;
		return TRUE;
	}
	if (plan->busy != NULL)
		return TRUE;
	if (files->season < 0) {
		g_autofree gchar *id = axis_tv_int_text(files->series_id);
		g_autofree gchar *text = NULL;
		g_autofree gchar *size = axis_size_format(plan->bytes);
		const gchar *params[1];

		params[0] = id;
		if (!axis_db_conn_exec(conn, "DELETE FROM library_hand_unlink WHERE module = '" AXIS_TV_MODULE_ID "'"
		        " AND owner_id = $1::bigint", 1, params, NULL, error) ||
		    (plan->take->len > 0 && !axis_import_title_files_enqueue(self->import, conn, plan, files->user, TRUE,
		        error)) ||
		    !axis_db_conn_exec(conn, "DELETE FROM series WHERE id = $1::bigint", 1, params, NULL, error))
			return FALSE;
		if (plan->take->len > 0)
			text = g_strdup_printf("Removed%s%s, with its files: %u %s (%s) %s into the recycle folder of %s disk "
				"(job %" G_GINT64_FORMAT "), and this history says what went once that is done. Any download in "
				"progress was left with its client.", files->user != NULL ? " by " : "",
				files->user != NULL ? files->user : "", plan->take->len, plan->take->len == 1 ? "file" : "files",
				size, plan->take->len == 1 ? "goes" : "go", plan->take->len == 1 ? "its" : "their", plan->job_id);
		else
			text = g_strdup_printf("Removed%s%s, with its files: it had none to delete. Any download in progress was "
				"left with its client.", files->user != NULL ? " by " : "", files->user != NULL ? files->user : "");
		files->done = TRUE;
		return axis_tv_store_event(conn, 0, series->title_id, label, 0, "removed", text, files->user, 0, 0, error);
	}
	if (plan->take->len == 0) {
		g_set_error_literal(error, AXIS_TV_ERROR, AXIS_TV_ERROR_INVALID, "there is no file of that season to delete");
		return FALSE;
	}
	if (files->stop_monitoring) {
		Change change;

		memset(&change, 0, sizeof(change));
		change.series_id = files->series_id;
		change.season = files->season;
		change.flag = FALSE;
		change.user = files->user;
		if (!season_one(self, conn, &change, error))
			return FALSE;
	}
	if (!axis_import_title_files_enqueue(self->import, conn, plan, files->user, FALSE, error))
		return FALSE;
	files->done = TRUE;
	{
		g_autofree gchar *size = axis_size_format(plan->bytes);

		return axis_tv_store_eventf(conn, series, 0, "hand_link", files->user, error, "The files of %s were asked to "
			"be deleted%s%s: %u %s (%s) %s into the recycle folder of %s disk (job %" G_GINT64_FORMAT ")%s.",
			files->season == 0 ? "the specials" : "this season", files->user != NULL ? " by " : "",
			files->user != NULL ? files->user : "", plan->take->len, plan->take->len == 1 ? "file" : "files", size,
			plan->take->len == 1 ? "goes" : "go", plan->take->len == 1 ? "its" : "their", plan->job_id,
			files->stop_monitoring ? ", and the season is no longer monitored" :
			"; the season stays monitored, so Axis searches for its episodes again");
	}
}

gboolean
axis_tv_files_review(
	AxisTv                 *self,
	gint64                  series_id,
	gint                    season,
	AxisImportTitleFiles  **plan,
	GError                **error
){
	Files files;
	gboolean ok;

	*plan = NULL;
	memset(&files, 0, sizeof(files));
	files.series_id = series_id;
	files.season = season;
	ok = in_transaction(self, files_one, &files, error);
	if (ok)
		*plan = files.plan;
	else
		axis_import_title_files_free(files.plan);
	return ok;
}

gboolean
axis_tv_disk_files_review(
	AxisTv                 *self,
	gint64                  title_id,
	AxisImportTitleFiles  **plan,
	GError                **error
){
	Files files;
	gboolean ok;

	*plan = NULL;
	memset(&files, 0, sizeof(files));
	files.title_id = title_id;
	files.season = -1;
	ok = in_transaction(self, files_one, &files, error);
	if (ok)
		*plan = files.plan;
	else
		axis_import_title_files_free(files.plan);
	return ok;
}

gboolean
axis_tv_disk_files_delete(
	AxisTv                 *self,
	gint64                  title_id,
	const gchar            *digest,
	const gchar            *user,
	AxisImportTitleFiles  **plan,
	gboolean               *stale,
	GError                **error
){
	Files files;

	*plan = NULL;
	*stale = FALSE;
	g_return_val_if_fail(digest != NULL, FALSE);
	memset(&files, 0, sizeof(files));
	files.title_id = title_id;
	files.season = -1;
	files.digest = digest;
	files.user = user;
	if (!in_transaction(self, files_one, &files, error)) {
		axis_import_title_files_free(files.plan);
		return FALSE;
	}
	*plan = files.plan;
	*stale = files.stale;
	return TRUE;
}

gboolean
axis_tv_files_no_episode(
	AxisTv   *self,
	gint64    series_id,
	guint    *count,
	GError  **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *id = axis_tv_int_text(series_id);
	const gchar *params[1];

	*count = 0;
	params[0] = id;
	if (!axis_db_pool_exec(self->pool, "SELECT count(*) FROM ("
	        " SELECT sf.file_id FROM series_file sf JOIN library_file lf ON lf.id = sf.file_id AND lf.state = 'present'"
	        "  AND lf.kind <> 'subtitle' WHERE sf.series_id = $1::bigint AND NOT EXISTS (SELECT 1"
	        "  FROM series_file_episode x JOIN series_episode e ON e.id = x.episode_id AND e.series_id = sf.series_id"
	        "  WHERE x.file_id = sf.file_id)"
	        " UNION SELECT llf.id FROM series s," AXIS_TV_ON_DISK_TABLES " WHERE s.id = $1::bigint AND"
	        AXIS_TV_NO_EPISODE_WHERE("s.title_id") " AND NOT EXISTS (SELECT 1 FROM series_file sf"
	        "  WHERE sf.file_id = llf.id AND sf.series_id = s.id)) u", 1, params, &rows, error))
		return FALSE;
	if (axis_db_result_get_n_rows(rows) > 0)
		*count = (guint)g_ascii_strtoull(axis_db_result_get_text(rows, 0, 0), NULL, 10);
	return TRUE;
}

gboolean
axis_tv_files_delete(
	AxisTv                 *self,
	gint64                  series_id,
	gint                    season,
	const gchar            *digest,
	gboolean                stop_monitoring,
	const gchar            *user,
	AxisImportTitleFiles  **plan,
	gboolean               *stale,
	GError                **error
){
	Files files;
	gboolean ok;

	*plan = NULL;
	*stale = FALSE;
	g_return_val_if_fail(digest != NULL, FALSE);
	memset(&files, 0, sizeof(files));
	files.series_id = series_id;
	files.season = season;
	files.digest = digest;
	files.stop_monitoring = stop_monitoring;
	files.user = user;
	ok = in_transaction(self, files_one, &files, error);
	if (!ok) {
		axis_import_title_files_free(files.plan);
		return FALSE;
	}
	*plan = files.plan;
	*stale = files.stale;
	if (files.done && season < 0)
		axis_tv_note_followed(self);
	return TRUE;
}

/* One season of @series, locked, monitored or not as @change says, with its
 * episodes and its line in the history. */
static gboolean
change_season(
	AxisDbConn    *conn,
	AxisTvSeries  *series,
	Change        *change,
	GError       **error
){
	g_autoptr(AxisDbResult) updated = NULL;
	g_autoptr(AxisDbResult) episodes = NULL;
	g_autofree gchar *id = axis_tv_int_text(series->id);
	g_autofree gchar *season = axis_tv_int_text(change->season);
	const gchar *params[3];

	params[0] = id;
	params[1] = season;
	params[2] = change->flag ? "true" : "false";
	if (!axis_db_conn_exec(conn, "UPDATE series_season SET monitored = $3::boolean WHERE series_id = $1::bigint"
	        " AND number = $2::integer RETURNING id", 3, params, &updated, error))
		return FALSE;
	if (axis_db_result_get_n_rows(updated) == 0) {
		g_set_error_literal(error, AXIS_TV_ERROR, AXIS_TV_ERROR_NOT_FOUND, "the series has no such season");
		return FALSE;
	}
	/* Its episodes with it; one monitored now is searched for on the next run. */
	if (!axis_db_conn_exec(conn, "UPDATE series_episode SET monitored = $3::boolean,"
	        " next_search_at = CASE WHEN $3::boolean THEN NULL ELSE next_search_at END"
	        " WHERE series_id = $1::bigint AND season_number = $2::integer AND gone_at IS NULL"
	        " AND monitored IS DISTINCT FROM $3::boolean RETURNING id", 3, params, &episodes, error))
		return FALSE;
	change->count = axis_db_result_get_n_rows(episodes);
	return axis_tv_store_eventf(conn, series, 0, "monitored", change->user, error, "%s%s%s%s%s%s (%u %s changed).",
		change->season == 0 ? "The specials" : "Season ", change->season == 0 ? "" : season,
		change->flag ? " monitored" : " not monitored", change->user != NULL ? " by " : "",
		change->user != NULL ? change->user : "", "", change->count, change->count == 1 ? "episode" : "episodes");
}

static gboolean
season_one(
	AxisTv      *self,
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	Change *change = data;
	g_autoptr(AxisTvSeries) series = NULL;

	return locked_series(conn, change->series_id, &series, error) && change_season(conn, series, change, error);
}

gboolean
axis_tv_set_season_monitored(
	AxisTv       *self,
	gint64        series_id,
	gint          season,
	gboolean      monitored,
	const gchar  *user,
	GError      **error
){
	Change change;

	memset(&change, 0, sizeof(change));
	change.series_id = series_id;
	change.season = season;
	change.flag = monitored;
	change.user = user;
	return in_transaction(self, season_one, &change, error);
}

/* ── Seasons approved elsewhere (add-title-api) ─────────────────── */

/* The seasons of @take that are to be switched on now, into @found: not
 * monitored, and never named before.  Fails when one is not the series': a
 * row of series_season is not enough, for none goes when the numbering is
 * changed, so one that only the numbering before had is told by what the
 * numbering followed now lists, or has an episode of. */
static gboolean
find_take(
	AxisDbConn        *conn,
	gint64             series_id,
	const AxisTvTake  *take,
	GArray            *found,
	GError           **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GHashTable) known = g_hash_table_new(NULL, NULL);
	g_autofree gchar *id = axis_tv_int_text(series_id);
	const gchar *params[] = { id };
	guint i;

	g_array_set_size(found, 0);
	if (!axis_db_conn_exec(conn, "SELECT ss.number, NOT ss.monitored AND ss.asked_at IS NULL FROM series_season ss"
	        " JOIN series s ON s.id = ss.series_id WHERE s.id = $1::bigint"
	        " AND (EXISTS (SELECT 1 FROM meta_season ms WHERE ms.title_id = s.title_id AND ms.source = s.episode_source"
	        "   AND ms.number = ss.number)"
	        "  OR EXISTS (SELECT 1 FROM series_episode e WHERE e.series_id = s.id AND e.source = s.episode_source"
	        "   AND e.season_number = ss.number AND e.gone_at IS NULL))"
	        " ORDER BY ss.number", 1, params, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		gint64 number = 0;
		gboolean due = FALSE;
		gboolean named = FALSE;
		gint season;
		guint j;

		axis_db_result_get_int64(rows, i, 0, &number);
		axis_db_result_get_boolean(rows, i, 1, &due);
		season = (gint)number;
		g_hash_table_add(known, GINT_TO_POINTER(season + 1));
		if (take->seasons == NULL)
			named = season > 0;
		for (j = 0; take->seasons != NULL && j < take->seasons->len && !named; j++)
			named = g_array_index(take->seasons, gint, j) == season;
		if (named && due)
			g_array_append_val(found, season);
	}
	for (i = 0; take->seasons != NULL && i < take->seasons->len; i++) {
		if (!g_hash_table_contains(known, GINT_TO_POINTER(g_array_index(take->seasons, gint, i) + 1))) {
			g_array_set_size(found, 0);
			g_set_error_literal(error, AXIS_TV_ERROR, AXIS_TV_ERROR_NO_SEASON, "the series has no such season");
			return FALSE;
		}
	}
	return TRUE;
}

/* Takes the seasons of @take for @series, locked, in the open transaction. */
static gboolean
take_seasons(
	AxisDbConn    *conn,
	AxisTvSeries  *series,
	AxisTvTake    *take,
	const gchar   *user,
	GError       **error
){
	g_autoptr(GString) named = NULL;
	g_autofree gchar *id = axis_tv_int_text(series->id);
	const gchar *params[2];
	guint i;

	take->searches = 0;
	take->needed = 0;
	if (!find_take(conn, series->id, take, take->taken, error))
		return FALSE;
	take->needed = take->taken->len;
	if (take->needed > take->admitted) {
		g_set_error(error, AXIS_TV_ERROR, AXIS_TV_ERROR_NOT_ADMITTED, "%u seasons would be searched for, and %u may be",
			take->needed, take->admitted);
		return FALSE;
	}
	for (i = 0; i < take->taken->len; i++) {
		Change change;
		gboolean made = FALSE;

		memset(&change, 0, sizeof(change));
		change.series_id = series->id;
		change.season = g_array_index(take->taken, gint, i);
		change.flag = TRUE;
		change.user = user;
		if (!change_season(conn, series, &change, error) ||
		    !axis_tv_store_enqueue_search(conn, series->id, AXIS_TV_SCOPE_SEASON, change.season, "added", user, &made,
		                                  error))
			return FALSE;
		if (made)
			take->searches++;
	}
	/* Every season named, also one that was monitored already: the same call
	 * again changes nothing of it. */
	if (take->seasons != NULL) {
		named = g_string_new("{");
		for (i = 0; i < take->seasons->len; i++)
			g_string_append_printf(named, "%s%d", i > 0 ? "," : "", g_array_index(take->seasons, gint, i));
		g_string_append_c(named, '}');
	}
	params[0] = id;
	params[1] = named != NULL ? named->str : NULL;
	return axis_db_conn_exec(conn, "UPDATE series_season SET asked_at = now() WHERE series_id = $1::bigint"
		" AND asked_at IS NULL AND CASE WHEN $2::integer[] IS NULL THEN number > 0 ELSE number = ANY ($2::integer[]) END",
		2, params, NULL, error);
}

typedef struct
{
	gint64       series_id;
	AxisTvTake  *take;
	const gchar *user;
} Taking;

static gboolean
take_one(
	AxisTv      *self,
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	Taking *taking = data;
	g_autoptr(AxisTvSeries) series = NULL;

	return locked_series(conn, taking->series_id, &series, error) &&
		take_seasons(conn, series, taking->take, taking->user, error);
}

gboolean
axis_tv_take_seasons(
	AxisTv       *self,
	gint64        series_id,
	AxisTvTake   *take,
	const gchar  *user,
	GError      **error
){
	Taking taking;

	g_return_val_if_fail(take != NULL && take->taken != NULL, FALSE);

	taking.series_id = series_id;
	taking.take = take;
	taking.user = user;
	if (in_transaction(self, take_one, &taking, error))
		return TRUE;
	/* (Rolled back: nothing was taken.) */
	g_array_set_size(take->taken, 0);
	take->searches = 0;
	return FALSE;
}

gboolean
axis_tv_count_take(
	AxisTv            *self,
	gint64             series_id,
	const AxisTvTake  *take,
	guint             *count,
	GError           **error
){
	g_autoptr(GArray) found = g_array_new(FALSE, FALSE, sizeof(gint));
	AxisDbConn *conn;
	gboolean ok;

	g_return_val_if_fail(take != NULL && count != NULL, FALSE);

	*count = 0;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = find_take(conn, series_id, take, found, error);
	axis_db_pool_release(self->pool, conn);
	if (ok)
		*count = found->len;
	return ok;
}

/* TheTVDB's order of @title_id asked for again when it lacks one of
 * @seasons: asking for a season that it lacks has the whole order read. */
static gboolean
order_again(
	AxisTv        *self,
	gint64         title_id,
	const gchar   *source,
	const GArray  *seasons,
	GError       **error
){
	gboolean lacks = FALSE;
	guint i;

	for (i = 0; i < seasons->len && !lacks; i++) {
		AxisMetaSeasonAnswer answer;
		g_autofree gchar *problem = NULL;

		memset(&answer, 0, sizeof(answer));
		if (!axis_meta_get_source_season(self->meta, title_id, source, g_array_index(seasons, gint, i),
		        self->order_wait_ms > 0 ? self->order_wait_ms : AXIS_TV_TVDB_ORDER_WAIT_MS, &answer, error)) {
			axis_meta_season_answer_clear(&answer);
			return FALSE;
		}
		lacks = answer.season == NULL;
		problem = g_strdup(answer.problem);
		axis_meta_season_answer_clear(&answer);
		if (lacks && problem != NULL) {
			g_set_error(error, AXIS_TV_ERROR, axis_tv_tvdb_works(self) ? AXIS_TV_ERROR_NO_ORDER_NOW :
				AXIS_TV_ERROR_NO_ORDER, "The series follows TheTVDB's aired order, which has no such season in Axis, "
				"and TheTVDB did not give its episodes just now (%s)", problem);
			return FALSE;
		}
	}
	return TRUE;
}

gboolean
axis_tv_catch_up(
	AxisTv        *self,
	gint64         series_id,
	const GArray  *seasons,
	GError       **error
){
	g_autoptr(AxisTvSeries) series = NULL;
	AxisDbConn *conn;
	gboolean ok;

	g_return_val_if_fail(seasons != NULL, FALSE);

	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_tv_store_series_one(conn, series_id, &series, error);
	axis_db_pool_release(self->pool, conn);
	if (!ok)
		return FALSE;
	/* (No such series any more: the sync says so.) */
	if (series != NULL && axis_tv_source_is_tvdb(series->episode_source) &&
	    !order_again(self, series->title_id, series->episode_source, seasons, error))
		return FALSE;
	return axis_tv_sync(self, series_id, TRUE, NULL, error);
}

static gboolean
episode_one(
	AxisTv      *self,
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	Change *change = data;
	g_autoptr(AxisTvSeries) series = NULL;
	g_autoptr(AxisDbResult) updated = NULL;
	g_autofree gchar *id = axis_tv_int_text(change->series_id);
	g_autofree gchar *episode = axis_tv_int_text(change->item);
	g_autofree gchar *label = NULL;
	const gchar *params[3];

	if (!locked_series(conn, change->series_id, &series, error))
		return FALSE;
	params[0] = id;
	params[1] = episode;
	params[2] = change->flag ? "true" : "false";
	if (!axis_db_conn_exec(conn, "UPDATE series_episode SET monitored = $3::boolean,"
	        " next_search_at = CASE WHEN $3::boolean THEN NULL ELSE next_search_at END"
	        " WHERE series_id = $1::bigint AND id = $2::bigint RETURNING season_number, number", 3, params, &updated,
	        error))
		return FALSE;
	if (axis_db_result_get_n_rows(updated) == 0) {
		g_set_error_literal(error, AXIS_TV_ERROR, AXIS_TV_ERROR_NOT_FOUND, "the series has no such episode");
		return FALSE;
	}
	{
		gint64 season = 0;
		gint64 number = 0;

		axis_db_result_get_int64(updated, 0, 0, &season);
		axis_db_result_get_int64(updated, 0, 1, &number);
		label = axis_tv_episode_label((gint)season, (gint)number);
	}
	return axis_tv_store_eventf(conn, series, change->item, "monitored", change->user, error, "%s %s%s%s.", label,
		change->flag ? "monitored" : "not monitored", change->user != NULL ? " by " : "",
		change->user != NULL ? change->user : "");
}

gboolean
axis_tv_set_episode_monitored(
	AxisTv       *self,
	gint64        series_id,
	gint64        episode_id,
	gboolean      monitored,
	const gchar  *user,
	GError      **error
){
	Change change;

	memset(&change, 0, sizeof(change));
	change.series_id = series_id;
	change.item = episode_id;
	change.flag = monitored;
	change.user = user;
	return in_transaction(self, episode_one, &change, error);
}

/* ── The monitoring of a whole series ───────────────────────────── */

typedef struct
{
	gint64                        series_id;
	const AxisTvWholeMonitoring  *change;
	AxisTvWholeMonitored          done;
} Whole;

/* The seasons of @numbers ("{1,2}") monitored or not, each with its
 * episodes, as season_one() changes one: only what differs is written, and
 * an episode monitored now has its wait cleared, so that the next automatic
 * search takes it.  No file, link, grab or download is read or written. */
static gboolean
whole_set(
	AxisDbConn   *conn,
	const gchar  *series_id,
	const gchar  *numbers,
	gboolean      on,
	Whole        *whole,
	GError      **error
){
	g_autoptr(AxisDbResult) seasons = NULL;
	g_autoptr(AxisDbResult) episodes = NULL;
	const gchar *params[3];

	params[0] = series_id;
	params[1] = numbers;
	params[2] = on ? "true" : "false";
	if (!axis_db_conn_exec(conn, "UPDATE series_season SET monitored = $3::boolean WHERE series_id = $1::bigint"
	        " AND number = ANY ($2::integer[]) AND monitored IS DISTINCT FROM $3::boolean RETURNING id", 3, params,
	        &seasons, error) ||
	    !axis_db_conn_exec(conn, "UPDATE series_episode SET monitored = $3::boolean,"
	        " next_search_at = CASE WHEN $3::boolean THEN NULL ELSE next_search_at END"
	        " WHERE series_id = $1::bigint AND season_number = ANY ($2::integer[]) AND gone_at IS NULL"
	        " AND monitored IS DISTINCT FROM $3::boolean RETURNING id", 3, params, &episodes, error))
		return FALSE;
	whole->done.seasons += axis_db_result_get_n_rows(seasons);
	whole->done.episodes += axis_db_result_get_n_rows(episodes);
	return TRUE;
}

static gboolean
whole_one(
	AxisTv      *self,
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	Whole *whole = data;
	const AxisTvWholeMonitoring *change = whole->change;
	g_autoptr(AxisTvSeries) series = NULL;
	g_autoptr(GString) text = g_string_new(NULL);
	g_autofree gchar *id = axis_tv_int_text(whole->series_id);
	const gchar *by = change->user != NULL ? " by " : "";
	const gchar *user = change->user != NULL ? change->user : "";
	const gchar *params[3];
	gboolean choice_changed;
	gint latest = -1;

	if (change->seasons && change->monitor != AXIS_TV_MONITOR_ALL && change->monitor != AXIS_TV_MONITOR_LATEST &&
	    change->monitor != AXIS_TV_MONITOR_NONE) {
		g_set_error_literal(error, AXIS_TV_ERROR, AXIS_TV_ERROR_INVALID,
			"choose every season, the latest season only or no season");
		return FALSE;
	}
	if (!locked_series(conn, whole->series_id, &series, error))
		return FALSE;
	if (change->seasons) {
		g_autoptr(AxisDbResult) seasons = NULL;
		g_autoptr(GString) on = g_string_new("{");
		g_autoptr(GString) off = g_string_new("{");
		gint first = G_MAXINT;
		guint i;

		params[0] = id;
		if (!axis_db_conn_exec(conn, "SELECT number FROM series_season WHERE series_id = $1::bigint ORDER BY number", 1,
		        params, &seasons, error))
			return FALSE;
		for (i = 0; i < axis_db_result_get_n_rows(seasons); i++) {
			gint64 number = 0;

			axis_db_result_get_int64(seasons, i, 0, &number);
			if (number > 0) {
				first = MIN(first, (gint)number);
				latest = MAX(latest, (gint)number);
			}
		}
		for (i = 0; i < axis_db_result_get_n_rows(seasons); i++) {
			GString *side;
			gint64 number = 0;

			axis_db_result_get_int64(seasons, i, 0, &number);
			/* "Every season" leaves the specials as they are unless they
			 * were asked for with it. */
			if (number == 0 && change->monitor == AXIS_TV_MONITOR_ALL && !change->specials)
				continue;
			side = axis_tv_monitor_takes_season(change->monitor, change->specials, (gint)number, first, latest) ?
				on : off;
			g_string_append_printf(side, "%s%" G_GINT64_FORMAT, side->len > 1 ? "," : "", number);
		}
		g_string_append_c(on, '}');
		g_string_append_c(off, '}');
		if ((on->len > 2 && !whole_set(conn, id, on->str, TRUE, whole, error)) ||
		    (off->len > 2 && !whole_set(conn, id, off->str, FALSE, whole, error)))
			return FALSE;
	}
	whole->done.new_changed = series->monitor_new != change->monitor_new;
	choice_changed = change->seasons && series->monitor_choice != change->monitor;
	whole->done.changed = whole->done.new_changed || choice_changed || whole->done.seasons > 0 ||
		whole->done.episodes > 0;
	if (!whole->done.changed)
		return TRUE;
	params[0] = id;
	params[1] = change->monitor_new ? "true" : "false";
	params[2] = change->seasons ? axis_tv_monitor_name(change->monitor) : NULL;
	if (!axis_db_conn_exec(conn, "UPDATE series SET monitor_new = $2::boolean,"
	        " monitor_choice = coalesce($3, monitor_choice), updated_at = now() WHERE id = $1::bigint", 3, params, NULL,
	        error))
		return FALSE;
	if (change->seasons) {
		switch (change->monitor) {
		case AXIS_TV_MONITOR_ALL:
			g_string_append_printf(text, "Every season monitored%s", change->specials ? ", the specials too" :
				series->has_specials ? ", the specials left as they were" : "");
			break;
		case AXIS_TV_MONITOR_LATEST:
			if (latest > 0)
				g_string_append_printf(text, "Only the latest season (season %d) monitored", latest);
			else
				g_string_append(text, "No season monitored (none is known yet)");
			break;
		default:
			g_string_append(text, "No season monitored any more, the specials neither");
			break;
		}
		g_string_append_printf(text, "%s%s (%u %s and %u %s changed).", by, user, whole->done.seasons,
			whole->done.seasons == 1 ? "season" : "seasons", whole->done.episodes,
			whole->done.episodes == 1 ? "episode" : "episodes");
		if (choice_changed)
			g_string_append_printf(text, " What to monitor was \"%s\" until now.",
				axis_tv_monitor_label(series->monitor_choice));
		if (whole->done.new_changed)
			g_string_append(text, change->monitor_new ? " New seasons are monitored when they are announced from now on." :
				" New seasons are no longer monitored when they are announced.");
	} else {
		g_string_append_printf(text, change->monitor_new ? "New seasons are monitored when they are announced from now "
			"on%s%s." : "New seasons are no longer monitored when they are announced%s%s.", by, user);
	}
	g_string_append(text, " No file was touched, and nothing was searched for at once.");
	return axis_tv_store_eventf(conn, series, 0, "monitored", change->user, error, "%s", text->str);
}

gboolean
axis_tv_set_series_monitoring(
	AxisTv                       *self,
	gint64                        series_id,
	const AxisTvWholeMonitoring  *change,
	AxisTvWholeMonitored         *done,
	GError                      **error
){
	Whole whole;

	memset(&whole, 0, sizeof(whole));
	whole.series_id = series_id;
	whole.change = change;
	if (done != NULL)
		memset(done, 0, sizeof(*done));
	if (!in_transaction(self, whole_one, &whole, error))
		return FALSE;
	if (done != NULL)
		*done = whole.done;
	return TRUE;
}

/* ── Asking for a search ────────────────────────────────────────── */

gboolean
axis_tv_request_search(
	AxisTv       *self,
	gint64        series_id,
	AxisTvScope   scope,
	gint64        item,
	const gchar  *cause,
	const gchar  *user,
	gboolean     *created,
	GError      **error
){
	g_autoptr(AxisTvSeries) series = NULL;
	AxisDbConn *conn;
	gboolean made = FALSE;
	gboolean ok;

	if (created != NULL)
		*created = FALSE;
	if (!axis_acquire_cause_valid(cause)) {
		g_set_error_literal(error, AXIS_TV_ERROR, AXIS_TV_ERROR_INVALID, "The search could not be asked for.");
		return FALSE;
	}
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, error) && locked_series(conn, series_id, &series, error);
	/* A person's Search now: the hold of the one episode it names, or of the
	 * whole series when it is for all of it (axis_tv_store_end_hold()). */
	if (ok && strcmp(cause, "manual") == 0)
		ok = axis_tv_store_end_hold(conn, series, scope, item, user, "Search now", error);
	if (ok && scope == AXIS_TV_SCOPE_EPISODE) {
		g_autoptr(AxisDbResult) row = NULL;
		g_autofree gchar *series_text = axis_tv_int_text(series_id);
		g_autofree gchar *episode = axis_tv_int_text(item);
		const gchar *params[2];

		params[0] = series_text;
		params[1] = episode;
		ok = axis_db_conn_exec(conn, "SELECT season_number, number FROM series_episode WHERE series_id = $1::bigint"
			" AND id = $2::bigint AND gone_at IS NULL", 2, params, &row, error);
		if (ok && axis_db_result_get_n_rows(row) == 0) {
			g_set_error_literal(error, AXIS_TV_ERROR, AXIS_TV_ERROR_NOT_FOUND, "the series has no such episode");
			ok = FALSE;
		}
		ok = ok && axis_tv_store_enqueue_search(conn, series_id, scope, item, cause, user, &made, error);
		if (ok && made && strcmp(cause, "manual") == 0) {
			gint64 season = 0;
			gint64 number = 0;
			g_autofree gchar *label = NULL;

			axis_db_result_get_int64(row, 0, 0, &season);
			axis_db_result_get_int64(row, 0, 1, &number);
			label = axis_tv_episode_label((gint)season, (gint)number);
			ok = axis_tv_store_eventf(conn, series, item, "searched", user, error, "A search of %s asked for%s%s.",
				label, user != NULL ? " by " : "", user != NULL ? user : "");
		}
	} else if (ok && scope == AXIS_TV_SCOPE_SEASON) {
		ok = axis_tv_store_enqueue_search(conn, series_id, scope, item, cause, user, &made, error);
		if (ok && made && strcmp(cause, "manual") == 0)
			ok = axis_tv_store_eventf(conn, series, 0, "searched", user, error, "A search of %s %" G_GINT64_FORMAT
				" asked for%s%s.", item == 0 ? "the specials," : "season", item, user != NULL ? " by " : "",
				user != NULL ? user : "");
	} else if (ok) {
		guint queued = 0;

		/* Every wanted episode: what the scheduler would queue, at once. */
		ok = axis_tv_plan_series(self, conn, series_id, cause, user, 50, NULL, &queued, error);
		made = queued > 0;
		if (ok && strcmp(cause, "manual") == 0)
			ok = axis_tv_store_eventf(conn, series, 0, "searched", user, error, "A search of every wanted episode "
				"asked for%s%s: %u %s queued.", user != NULL ? " by " : "", user != NULL ? user : "", queued,
				queued == 1 ? "search" : "searches");
	}
	ok = ok && axis_db_conn_commit(conn, error);
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	if (ok && created != NULL)
		*created = made;
	return ok;
}

gboolean
axis_tv_request_manual_search(
	AxisTv       *self,
	gint64        series_id,
	AxisTvScope   scope,
	gint64        item,
	const gchar  *user,
	gboolean     *created,
	GError      **error
){
	g_autoptr(AxisTvSeries) series = NULL;
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *series_text = axis_tv_int_text(series_id);
	g_autofree gchar *item_text = axis_tv_int_text(item);
	g_autofree gchar *what = NULL;
	const gchar *params[2];
	AxisDbConn *conn;
	gboolean made = FALSE;
	gboolean ok;

	if (created != NULL)
		*created = FALSE;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	/* (A manual search only lists: its job passes a brought series' hold by
	 * its cause, and ends nothing of it.) */
	ok = axis_db_conn_begin(conn, error) && locked_series(conn, series_id, &series, error);
	/* What it is for must be in the series' data. */
	params[0] = series_text;
	params[1] = item_text;
	if (ok && scope == AXIS_TV_SCOPE_EPISODE) {
		ok = axis_db_conn_exec(conn, "SELECT season_number, number FROM series_episode WHERE series_id = $1::bigint"
			" AND id = $2::bigint AND gone_at IS NULL", 2, params, &row, error);
		if (ok && axis_db_result_get_n_rows(row) == 0) {
			g_set_error_literal(error, AXIS_TV_ERROR, AXIS_TV_ERROR_NOT_FOUND, "the series has no such episode");
			ok = FALSE;
		}
		if (ok) {
			gint64 season = 0;
			gint64 number = 0;

			axis_db_result_get_int64(row, 0, 0, &season);
			axis_db_result_get_int64(row, 0, 1, &number);
			what = axis_tv_episode_label((gint)season, (gint)number);
		}
	} else if (ok && scope == AXIS_TV_SCOPE_SEASON) {
		/* (Compared as a bigint: a number past a season's range is no
		 * season, not an error.) */
		ok = axis_db_conn_exec(conn, "SELECT 1 FROM series_episode WHERE series_id = $1::bigint"
			" AND season_number = $2::bigint AND gone_at IS NULL LIMIT 1", 2, params, &row, error);
		if (ok && axis_db_result_get_n_rows(row) == 0) {
			g_set_error_literal(error, AXIS_TV_ERROR, AXIS_TV_ERROR_NOT_FOUND, "the series has no such season");
			ok = FALSE;
		}
		what = item == 0 ? g_strdup("the specials") : g_strdup_printf("season %" G_GINT64_FORMAT, item);
	} else {
		item = 0;
		what = g_strdup("the whole series");
	}
	ok = ok && axis_tv_store_enqueue_search(conn, series_id, scope, item, "list", user, &made, error);
	if (ok && made)
		ok = axis_tv_store_eventf(conn, series, scope == AXIS_TV_SCOPE_EPISODE ? item : 0, "searched", user, error,
			"A manual search of %s asked for%s%s: it lists what the indexers have and grabs nothing by itself.", what,
			user != NULL ? " by " : "", user != NULL ? user : "");
	ok = ok && axis_db_conn_commit(conn, error);
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	if (ok && created != NULL)
		*created = made;
	return ok;
}

/* ── The blocklist, and giving up ───────────────────────────────── */

typedef struct
{
	Change   change;
	gint64   entry;
	guint    removed;
} Clear;

static gboolean
clear_one(
	AxisTv      *self,
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	Clear *clear = data;
	g_autoptr(AxisTvSeries) series = NULL;
	g_autoptr(GPtrArray) names = NULL;

	if (!locked_series(conn, clear->change.series_id, &series, error) ||
	    !axis_acquire_store_unblock(self->acquire, conn, series->id, clear->entry, &names, error))
		return FALSE;
	clear->removed = names->len;
	if (names->len == 0) {
		if (clear->entry > 0) {
			g_set_error_literal(error, AXIS_TV_ERROR, AXIS_TV_ERROR_NOT_FOUND, "that release is not on the series' "
				"blocklist");
			return FALSE;
		}
		return TRUE;
	}
	if (names->len == 1)
		return axis_tv_store_eventf(conn, series, 0, "unblocked", clear->change.user, error, "%s taken off the "
			"blocklist%s%s.", (const gchar *)g_ptr_array_index(names, 0), clear->change.user != NULL ? " by " : "",
			clear->change.user != NULL ? clear->change.user : "");
	return axis_tv_store_eventf(conn, series, 0, "unblocked", clear->change.user, error, "The blocklist cleared%s%s "
		"(%u releases).", clear->change.user != NULL ? " by " : "", clear->change.user != NULL ? clear->change.user :
		"", names->len);
}

gboolean
axis_tv_clear_blocklist(
	AxisTv       *self,
	gint64        series_id,
	gint64        entry_id,
	const gchar  *user,
	guint        *removed,
	GError      **error
){
	Clear clear;
	gboolean ok;

	memset(&clear, 0, sizeof(clear));
	clear.change.series_id = series_id;
	clear.change.user = user;
	clear.entry = entry_id;
	ok = in_transaction(self, clear_one, &clear, error);
	if (ok && removed != NULL)
		*removed = clear.removed;
	return ok;
}

gboolean
axis_tv_give_up(
	AxisTv       *self,
	gint64        series_id,
	gint64        grab_id,
	const gchar  *user,
	GError      **error
){
	AxisAcquireFailure failure;
	gboolean handled = FALSE;
	gboolean ok;

	memset(&failure, 0, sizeof(failure));
	failure.close_reason = "given_up";
	failure.block_reason = "given_up";
	failure.text = g_strdup_printf("Given up on%s%s.", user != NULL ? " by " : "", user != NULL ? user : "");
	failure.remove = TRUE;
	failure.retry = TRUE;
	ok = axis_acquire_handle_failure(self->acquire, series_id, grab_id, &failure, user, TRUE, &handled, NULL, error);
	g_free(failure.text);
	if (ok && !handled) {
		g_set_error_literal(error, AXIS_TV_ERROR, AXIS_TV_ERROR_NOT_FOUND, "that grab is not open, or not this "
			"series'");
		return FALSE;
	}
	return ok;
}

/* ── A release a person blocks (add-block-release) ──────────────── */

/* The acquisition layer's "not found" in the module's words. */
static gboolean
block_failed(
	GError      **error,
	const gchar  *words
){
	if (error != NULL && g_error_matches(*error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND)) {
		g_clear_error(error);
		g_set_error_literal(error, AXIS_TV_ERROR, AXIS_TV_ERROR_NOT_FOUND, words);
	} else if (error != NULL && g_error_matches(*error, G_IO_ERROR, G_IO_ERROR_BUSY)) {
		/* An import of the download is placing its files: a conflict (409). */
		g_autofree gchar *busy = g_strdup((*error)->message);

		g_clear_error(error);
		g_set_error_literal(error, AXIS_TV_ERROR, AXIS_TV_ERROR_IN_FLIGHT, busy);
	}
	return FALSE;
}

gboolean
axis_tv_block_candidate(
	AxisTv       *self,
	gint64        series_id,
	gint64        candidate_id,
	const gchar  *user,
	GError      **error
){
	if (!axis_acquire_block_candidate(self->acquire, series_id, candidate_id, user, NULL, error))
		return block_failed(error, "that release is not one of the series' searches'");
	return TRUE;
}

gboolean
axis_tv_block_find(
	AxisTv                 *self,
	gint64                  grab_id,
	gint64                  download_id,
	gint64                  import_id,
	AxisAcquireBlockGrab  **grab,
	AxisTvSeries          **series,
	GError                **error
){
	*series = NULL;
	if (!axis_acquire_block_grab_find(self->acquire, grab_id, download_id, import_id, grab, error))
		return FALSE;
	if (*grab == NULL) {
		g_set_error_literal(error, AXIS_TV_ERROR, AXIS_TV_ERROR_NOT_FOUND, "that download is not one Axis grabbed "
			"for a series");
		return FALSE;
	}
	if (!axis_tv_get(self, (*grab)->owner_id, series, NULL, error)) {
		g_clear_pointer(grab, axis_acquire_block_grab_free);
		return FALSE;
	}
	return TRUE;
}

gboolean
axis_tv_block_grab(
	AxisTv       *self,
	gint64        series_id,
	gint64        grab_id,
	const gchar  *user,
	gboolean     *cancelled,
	GError      **error
){
	if (!axis_acquire_block_grab(self->acquire, series_id, grab_id, user, cancelled, error))
		return block_failed(error, "that download is not one Axis grabbed for this series");
	return TRUE;
}

/* ── Reading ────────────────────────────────────────────────────── */

gboolean
axis_tv_list(
	AxisTv      *self,
	GPtrArray  **series,
	GError     **error
){
	AxisDbConn *conn = axis_db_pool_acquire(self->pool, error);
	gboolean ok;

	if (conn == NULL)
		return FALSE;
	ok = axis_tv_store_summaries(self, conn, AXIS_TV_SERIES_ALL, NULL, series, error);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

gboolean
axis_tv_list_counted(
	AxisTv      *self,
	gboolean     attention,
	GPtrArray  **series,
	GError     **error
){
	AxisDbConn *conn = axis_db_pool_acquire(self->pool, error);
	gboolean ok;

	*series = NULL;
	if (conn == NULL)
		return FALSE;
	ok = axis_tv_store_overview(self, conn, NULL, AXIS_TV_MEMBERS_OF_NONE, series, NULL, NULL, error) &&
		(!attention || axis_tv_store_overview_attention(self, conn, *series, 0, (*series)->len, error));
	axis_db_pool_release(self->pool, conn);
	if (!ok)
		g_clear_pointer(series, g_ptr_array_unref);
	return ok;
}

gboolean
axis_tv_get_by_titles(
	AxisTv      *self,
	GArray      *title_ids,
	GPtrArray  **series,
	GError     **error
){
	g_autoptr(GString) array = g_string_new("{");
	AxisDbConn *conn;
	gboolean ok;
	guint i;

	for (i = 0; i < title_ids->len; i++)
		g_string_append_printf(array, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "", g_array_index(title_ids, gint64, i));
	g_string_append_c(array, '}');
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_tv_store_summaries(self, conn, AXIS_TV_SERIES_TITLES, array->str, series, error);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

gboolean
axis_tv_get(
	AxisTv         *self,
	gint64          series_id,
	AxisTvSeries  **series,
	GPtrArray     **episodes,
	GError        **error
){
	g_autofree gchar *ids = g_strdup_printf("{%" G_GINT64_FORMAT "}", series_id);
	AxisDbConn *conn = axis_db_pool_acquire(self->pool, error);
	gboolean ok;

	*series = NULL;
	if (episodes != NULL)
		*episodes = NULL;
	if (conn == NULL)
		return FALSE;
	ok = axis_tv_store_series_one(conn, series_id, series, error);
	if (ok && *series == NULL) {
		g_set_error_literal(error, AXIS_TV_ERROR, AXIS_TV_ERROR_NOT_FOUND, "there is no such series");
		ok = FALSE;
	}
	if (ok && episodes != NULL)
		ok = axis_tv_store_episodes(conn, ids, TRUE, episodes, error);
	axis_db_pool_release(self->pool, conn);
	if (!ok)
		g_clear_pointer(series, axis_tv_series_free);
	return ok;
}

gboolean
axis_tv_get_figures(
	AxisTv         *self,
	gint64          series_id,
	gboolean        attention,
	AxisTvFigures  *figures,
	GError        **error
){
	AxisDbConn *conn = axis_db_pool_acquire(self->pool, error);
	AxisTvSeries *series = NULL;
	gboolean ok;

	memset(figures, 0, sizeof(*figures));
	if (conn == NULL)
		return FALSE;
	ok = axis_tv_store_series_one(conn, series_id, &series, error);
	if (ok && series == NULL) {
		g_set_error_literal(error, AXIS_TV_ERROR, AXIS_TV_ERROR_NOT_FOUND, "there is no such series");
		ok = FALSE;
	}
	/* (The figures own the series from here, whatever comes of it.) */
	if (ok)
		ok = axis_tv_store_figures(self, conn, series, attention, figures, error);
	axis_db_pool_release(self->pool, conn);
	if (!ok)
		axis_tv_figures_clear(figures);
	return ok;
}

gboolean
axis_tv_get_seasons(
	AxisTv        *self,
	gint64         series_id,
	const GArray  *seasons,
	GPtrArray    **episodes,
	GError       **error
){
	g_autoptr(GString) which = g_string_new(NULL);
	AxisDbConn *conn;
	gboolean ok;
	guint i;

	*episodes = NULL;
	g_string_append_printf(which, "{%" G_GINT64_FORMAT, series_id);
	for (i = 0; seasons != NULL && i < seasons->len; i++)
		g_string_append_printf(which, ",%d", g_array_index(seasons, gint, i));
	g_string_append_c(which, '}');
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_tv_store_episodes_of(conn, AXIS_TV_EPISODES_OF_SEASONS, which->str, FALSE, episodes, error);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

gboolean
axis_tv_get_season_of(
	AxisTv   *self,
	gint64    series_id,
	gint64    episode_id,
	gint     *season,
	GError  **error
){
	AxisDbConn *conn = axis_db_pool_acquire(self->pool, error);
	gboolean ok;

	*season = -1;
	if (conn == NULL)
		return FALSE;
	ok = axis_tv_store_season_of(conn, series_id, episode_id, season, error);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

gboolean
axis_tv_get_lacked(
	AxisTv      *self,
	gint64       series_id,
	GPtrArray  **episodes,
	GError     **error
){
	g_autofree gchar *ids = g_strdup_printf("{%" G_GINT64_FORMAT "}", series_id);
	AxisDbConn *conn = axis_db_pool_acquire(self->pool, error);
	gboolean ok;

	*episodes = NULL;
	if (conn == NULL)
		return FALSE;
	ok = axis_tv_store_episodes_of(conn, AXIS_TV_EPISODES_OF_LACKED, ids, TRUE, episodes, error);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

gboolean
axis_tv_get_places(
	AxisTv      *self,
	gint64       series_id,
	GPtrArray  **episodes,
	GError     **error
){
	AxisDbConn *conn = axis_db_pool_acquire(self->pool, error);
	gboolean ok;

	*episodes = NULL;
	if (conn == NULL)
		return FALSE;
	ok = axis_tv_store_places(conn, series_id, episodes, error);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

void
axis_tv_releases_free(AxisTvReleases *releases)
{
	if (releases == NULL)
		return;
	axis_acquire_search_info_free(releases->search);
	g_free(releases->scope);
	g_clear_pointer(&releases->candidates, g_ptr_array_unref);
	g_clear_pointer(&releases->holds, g_ptr_array_unref);
	g_clear_pointer(&releases->mismatched, g_array_unref);
	g_clear_pointer(&releases->episode_ids, g_ptr_array_unref);
	g_clear_pointer(&releases->fill_ids, g_ptr_array_unref);
	g_clear_pointer(&releases->blocklist, g_ptr_array_unref);
	g_free(releases);
}

/* (An entry of AxisTvReleases.fill_ids, which may be NULL.) */
static void
ids_free(gpointer ids)
{
	if (ids != NULL)
		g_array_unref(ids);
}

/* The search in @found (its id and scope, or no row) with its releases,
 * what each holds, and the blocklist. */
static gboolean
releases_read(
	AxisTv          *self,
	AxisDbConn      *conn,
	gint64           series_id,
	AxisDbResult    *found,
	AxisTvReleases  *releases,
	GError         **error
){
	g_autoptr(AxisDbResult) extra = NULL;
	gint64 search_id = 0;
	gboolean ok = TRUE;
	guint i;

	if (axis_db_result_get_n_rows(found) > 0) {
		axis_db_result_get_int64(found, 0, 0, &search_id);
		releases->scope = g_strdup(axis_db_result_get_text(found, 0, 1));
		ok = axis_acquire_store_search(self->acquire, conn, series_id, search_id, &releases->search, error) &&
			axis_acquire_store_candidates(self->acquire, conn, search_id, &releases->candidates, error);
		if (ok) {
			g_autofree gchar *search = axis_tv_int_text(search_id);
			const gchar *more[1];

			more[0] = search;
			ok = axis_db_conn_exec(conn, "SELECT id, holds, mismatched, array_to_string(episode_ids, ','),"
				" fill_ids IS NOT NULL, array_to_string(fill_ids, ',')"
				" FROM series_candidate WHERE search_id = $1::bigint ORDER BY position", 1, more, &extra, error);
		}
	}
	if (releases->candidates == NULL)
		releases->candidates = g_ptr_array_new_with_free_func((GDestroyNotify)axis_acquire_candidate_free);
	releases->holds = g_ptr_array_new_with_free_func(g_free);
	releases->mismatched = g_array_new(FALSE, TRUE, sizeof(gboolean));
	releases->episode_ids = g_ptr_array_new_with_free_func((GDestroyNotify)g_array_unref);
	releases->fill_ids = g_ptr_array_new_with_free_func(ids_free);
	for (i = 0; ok && i < releases->candidates->len; i++) {
		const AxisAcquireCandidate *c = g_ptr_array_index(releases->candidates, i);
		gboolean mismatched = FALSE;
		gboolean fill = FALSE;
		gchar *holds = NULL;
		GArray *ids = NULL;
		GArray *fills = NULL;
		guint r;

		for (r = 0; extra != NULL && r < axis_db_result_get_n_rows(extra); r++) {
			gint64 id = 0;

			axis_db_result_get_int64(extra, r, 0, &id);
			if (id != c->id)
				continue;
			holds = g_strdup(axis_db_result_get_text(extra, r, 1));
			axis_db_result_get_boolean(extra, r, 2, &mismatched);
			if (ids == NULL)
				ids = axis_import_file_ids(axis_db_result_get_text(extra, r, 3));
			/* Judged a fill, read strictly (never from its words). */
			if (fills == NULL && axis_db_result_get_boolean(extra, r, 4, &fill) && fill)
				fills = axis_import_file_ids(axis_db_result_get_text(extra, r, 5));
		}
		g_ptr_array_add(releases->holds, holds);
		g_array_append_val(releases->mismatched, mismatched);
		g_ptr_array_add(releases->episode_ids, ids != NULL ? ids : g_array_new(FALSE, FALSE, sizeof(gint64)));
		g_ptr_array_add(releases->fill_ids, fills);
	}
	return ok && axis_acquire_store_blocklist(self->acquire, conn, series_id, &releases->blocklist, error);
}

gboolean
axis_tv_get_releases(
	AxisTv           *self,
	gint64            series_id,
	gint64            episode_id,
	gint              season,
	AxisTvReleases  **releases_out,
	GError          **error
){
	g_autoptr(AxisDbResult) found = NULL;
	g_autofree gchar *series = axis_tv_int_text(series_id);
	g_autofree gchar *episode = axis_tv_int_text(episode_id);
	g_autofree gchar *season_text = axis_tv_int_text(season);
	AxisTvReleases *releases = g_new0(AxisTvReleases, 1);
	const gchar *params[3];
	AxisDbConn *conn;
	gboolean ok;

	*releases_out = NULL;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL) {
		axis_tv_releases_free(releases);
		return FALSE;
	}
	params[0] = series;
	params[1] = episode;
	params[2] = season_text;
	/* The last automatic search: a manual one has a page of its own. */
	ok = axis_db_conn_exec(conn, episode_id > 0 ?
		"SELECT id, scope FROM series_search WHERE series_id = $1::bigint AND episode_id = $2::bigint"
		" AND $3::integer IS NOT NULL AND cause <> 'list' ORDER BY id DESC LIMIT 1" :
		"SELECT id, scope FROM series_search WHERE series_id = $1::bigint AND $2::bigint = 0 AND scope = 'season'"
		" AND season_number = $3::integer AND cause <> 'list' ORDER BY id DESC LIMIT 1", 3, params, &found, error) &&
		releases_read(self, conn, series_id, found, releases, error);
	axis_db_pool_release(self->pool, conn);
	if (!ok) {
		axis_tv_releases_free(releases);
		return FALSE;
	}
	*releases_out = releases;
	return TRUE;
}

gboolean
axis_tv_get_manual(
	AxisTv           *self,
	gint64            series_id,
	AxisTvScope       scope,
	gint64            item,
	AxisTvReleases  **releases_out,
	gboolean         *running,
	GError          **error
){
	g_autoptr(AxisDbResult) found = NULL;
	g_autoptr(AxisDbResult) job = NULL;
	g_autofree gchar *series = axis_tv_int_text(series_id);
	g_autofree gchar *item_text = axis_tv_int_text(item);
	g_autofree gchar *key = axis_tv_manual_key(series_id, scope, item);
	AxisTvReleases *releases = g_new0(AxisTvReleases, 1);
	const gchar *params[3];
	AxisDbConn *conn;
	gboolean ok;

	*releases_out = NULL;
	*running = FALSE;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL) {
		axis_tv_releases_free(releases);
		return FALSE;
	}
	params[0] = series;
	params[1] = axis_tv_scope_name(scope);
	params[2] = item_text;
	ok = axis_db_conn_exec(conn, "SELECT id, scope FROM series_search WHERE series_id = $1::bigint AND cause = 'list'"
		" AND scope = $2 AND CASE scope WHEN 'episode' THEN episode_id = $3::bigint"
		" WHEN 'season' THEN season_number = $3::bigint ELSE true END ORDER BY id DESC LIMIT 1", 3, params, &found,
		error) && releases_read(self, conn, series_id, found, releases, error) &&
		/* With the blocklist as it is now: a release a person blocked from this
		 * list says so at once (add-block-release). */
		axis_acquire_candidates_mark_blocked(self->acquire, conn, series_id, releases->candidates, error);
	params[0] = key;
	ok = ok && axis_db_conn_exec(conn, "SELECT 1 FROM job WHERE dedupe_key = $1 AND state IN ('queued', 'running')"
		" LIMIT 1", 1, params, &job, error);
	axis_db_pool_release(self->pool, conn);
	if (!ok) {
		axis_tv_releases_free(releases);
		return FALSE;
	}
	*running = axis_db_result_get_n_rows(job) > 0;
	*releases_out = releases;
	return TRUE;
}
