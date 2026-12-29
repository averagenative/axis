/*
 * axis-plugin-catalogue.c - every event and every hook, and what each carries
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "plugin/axis-plugin-catalogue.h"

#include <string.h>

#define TITLE "title title_id title_kind year tmdb_id tvdb_id imdb_id authors "
/* What a notice of it names and links to, and whether a person asked for it
 * (notice-grouping: data/migrations/20261213194955_notice_grouping.sql). */
#define NOTICE " episodes episode_count link by_hand"
#define GRAB TITLE "grab_id release quality size_bytes indexer protocol download_id season reason error user manual" NOTICE
#define DOWNLOAD TITLE "download_id release client client_ref protocol size_bytes done_bytes percent download_path " \
	"state old_state error failure season blocklist retry missing" NOTICE
#define IMPORT TITLE "import_id download_id release quality protocol library download_path file_path mode state " \
	"old_state reason error user season" NOTICE
#define RECYCLE "import_id file_path recycle_path title quality release size_bytes user state"
#define CONVERSION "conversion_id run_id file_id file_path old_path library profile encoder worker outcome " \
	"size_before size_after duration_s state old_state error user"
#define RUN "run_id state old_state outcome reason error user profile"
#define ITEM TITLE "item_id library monitored user"
#define REQUEST TITLE "request_id user decided_by state reason error"
#define SCAN "scan_id library file_path files new_files changed_files removed_files state reason error"
#define IDENTITY TITLE "library file_path state reason user"
#define DISK "disk file_path state old_state reason size_bytes free_bytes"
#define YOUTUBE "title video_id file_path size_bytes state old_state error user"
/* A notice of the page "Needs attention": written by Axis's readings of the
 * notices, not by a change (data/migrations/0102_attention_told.sql). */
#define ATTENTION "notice subject text link count since state old_state"

static const AxisPluginEventInfo events[] = {
	/* "reason": what is true now, and "reason_stands_alone" whether it
	 * names what the notice was about (ended-notice-says-why). */
	{ "attention.ended", "Something no longer needs your attention", ATTENTION " reason reason_stands_alone" },
	{ "attention.raised", "Something needs your attention", ATTENTION },
	{ "client.failing", "A download client stopped working", "client state old_state error" },
	{ "client.recovered", "A download client works again", "client state old_state error" },
	{ "conversion.encoded", "A conversion was encoded and is being checked", CONVERSION },
	{ "conversion.failed", "A conversion failed or was cancelled", CONVERSION },
	{ "conversion.finished", "A conversion finished", CONVERSION },
	{ "conversion.queued", "A conversion was asked for", CONVERSION },
	{ "conversion.rejected", "A conversion was rejected by a check", CONVERSION },
	{ "conversion.run-finished", "A conversion run ended", RUN },
	{ "conversion.run-paused", "A conversion run was paused", RUN },
	{ "conversion.run-started", "A conversion run started", RUN },
	{ "conversion.skipped", "A conversion run skipped a file", "run_id file_id file_path size_bytes library reason error" },
	{ "conversion.started", "A worker started a conversion", CONVERSION },
	{ "disk.back", "A disk is back", DISK },
	{ "disk.low", "A disk has less than 5% free", DISK },
	{ "disk.offline", "A disk went offline", DISK },
	{ "download.failed", "A download failed", DOWNLOAD },
	{ "download.finished", "A download finished", DOWNLOAD },
	{ "download.gone", "A download is gone from its client", DOWNLOAD },
	{ "download.progress", "A download passed another tenth", DOWNLOAD },
	{ "download.removed", "A download was removed", DOWNLOAD },
	{ "download.stalled", "A download stalled", DOWNLOAD },
	{ "download.started", "A download started", DOWNLOAD },
	{ "file.linked", "A file was taken into the library",
	  TITLE "import_id download_id release quality size_bytes library file_id file_path season" NOTICE },
	{ "file.purged", "A file was deleted from the recycle folder", RECYCLE },
	{ "file.recycled", "A file was moved to the recycle folder", RECYCLE },
	{ "file.renamed", "A file was renamed", "file_id library file_path old_path user" },
	{ "file.restored", "A file was restored from the recycle folder", RECYCLE },
	{ "grab.decided", "A release was chosen", GRAB },
	{ "grab.failed", "A grab failed", GRAB },
	{ "grab.replaced", "A grab was replaced by another", GRAB },
	{ "grab.sent", "A release was sent to a download client", GRAB },
	{ "import.dismissed", "An import was dismissed", IMPORT },
	{ "import.finished", "An import finished", IMPORT },
	{ "import.needs-review", "An import needs a person", IMPORT },
	{ "import.partial", "An import took some of the files", IMPORT },
	{ "import.started", "An import started", IMPORT },
	{ "import.upgraded", "An import replaced a file with a better one", IMPORT },
	{ "import.waiting", "An import waits", IMPORT },
	{ "indexer.failing", "An indexer stopped working", "indexer state old_state error" },
	{ "indexer.recovered", "An indexer works again", "indexer state old_state error" },
	{ "job.failed", "A job failed", "job_id job job_attempts error" },
	{ "library.identified", "A file or folder was matched to a title", IDENTITY },
	{ "library.needs-review", "A match needs a person", IDENTITY },
	{ "library.scan-finished", "A library scan finished", SCAN },
	{ "library.scan-incomplete", "A library scan ended incomplete", SCAN },
	{ "library.scan-started", "A library scan started", SCAN },
	{ "request.approved", "A request was approved", REQUEST },
	{ "request.declined", "A request was declined", REQUEST },
	{ "request.made", "A person asked for a title", REQUEST },
	{ "request.placed", "A requested title was added", REQUEST },
	{ "request.removed", "A requested title was removed again", REQUEST },
	{ "request.withdrawn", "A request was withdrawn", REQUEST },
	{ "settings.changed", "A setting was changed", "setting" },
	{ "system.login", "A person logged in", "user address via" },
	{ "system.login-failed", "A login failed", "user address" },
	{ "system.started", "Axis started", "version" },
	{ "system.stopping", "Axis is stopping", "version" },
	{ "title.added", "A movie or series was added", ITEM },
	{ "title.edited", "A movie or series was changed", ITEM },
	{ "title.episodes", "Episodes were added to a series", TITLE "item_id season episodes" },
	{ "title.monitored", "A season or episodes were set to monitored or not",
	  TITLE "item_id season episodes monitored" },
	{ "title.removed", "A movie or series was removed from Axis", ITEM },
	{ "worker.registered", "A conversion worker registered", "worker" },
	{ "youtube.failed", "A YouTube download failed", YOUTUBE },
	{ "youtube.fetched", "A YouTube video was downloaded", YOUTUBE },
	{ "youtube.wanted", "A YouTube video was asked for", YOUTUBE }
};

static const AxisPluginHookInfo hooks[] = {
	{ "convert.before", "Before a file is converted",
	  "file_id file_path library title profile outcome size_bytes user", "",
	  AXIS_PLUGIN_POLICY_HOLD, TRUE, TRUE, FALSE },
	{ "grab.before", "Before a release is sent to a download client",
	  "title title_kind item_id release quality size_bytes indexer protocol manual user", "",
	  AXIS_PLUGIN_POLICY_CARRY_ON, TRUE, TRUE, FALSE },
	{ "import.decide", "Before an import begins",
	  "title title_id title_kind import_id download_id release quality download_path library", "",
	  AXIS_PLUGIN_POLICY_HOLD, TRUE, FALSE, FALSE },
	{ "import.name", "Before a movie's file is given its name",
	  "title title_kind import_id release quality folder name", "name",
	  AXIS_PLUGIN_POLICY_CARRY_ON, FALSE, FALSE, FALSE },
	{ "metadata.title", "Before a title's details are stored",
	  "title title_kind year overview provider", "overview",
	  AXIS_PLUGIN_POLICY_CARRY_ON, FALSE, FALSE, FALSE },
	{ "page.block", "When the dashboard is drawn", "page user", "",
	  AXIS_PLUGIN_POLICY_CARRY_ON, FALSE, FALSE, FALSE },
	{ "purge.before", "Before a file in the recycle folder is deleted",
	  "file_path recycle_path title size_bytes", "",
	  AXIS_PLUGIN_POLICY_HOLD, TRUE, FALSE, FALSE },
	{ "release.judge", "When a release is considered",
	  "title title_kind release size_bytes age_days indexer protocol group seeders quality", "rank",
	  AXIS_PLUGIN_POLICY_CARRY_ON, TRUE, FALSE, FALSE },
	{ "replace.before", "Before a file in the library is replaced",
	  "file_id file_path library title size_bytes by", "",
	  AXIS_PLUGIN_POLICY_HOLD, TRUE, FALSE, FALSE },
	{ "request.decide", "When a person asks for a title", "title title_id title_kind year user seasons", "",
	  AXIS_PLUGIN_POLICY_CARRY_ON, TRUE, FALSE, TRUE },
	{ "search.query", "Before indexers are searched", "title title_kind query", "query",
	  AXIS_PLUGIN_POLICY_CARRY_ON, FALSE, FALSE, FALSE },
	{ "search.sources", "Before one indexer is asked", "indexer title_kind query", "",
	  AXIS_PLUGIN_POLICY_CARRY_ON, TRUE, FALSE, FALSE }
};

const AxisPluginEventInfo *
axis_plugin_catalogue_events(guint *n)
{
	*n = G_N_ELEMENTS(events);
	return events;
}

const AxisPluginHookInfo *
axis_plugin_catalogue_hooks(guint *n)
{
	*n = G_N_ELEMENTS(hooks);
	return hooks;
}

const AxisPluginEventInfo *
axis_plugin_catalogue_event(const gchar *name)
{
	guint i;

	for (i = 0; i < G_N_ELEMENTS(events); i++) {
		if (g_strcmp0(events[i].name, name) == 0)
			return &events[i];
	}
	return NULL;
}

const AxisPluginHookInfo *
axis_plugin_catalogue_hook(const gchar *name)
{
	guint i;

	for (i = 0; i < G_N_ELEMENTS(hooks); i++) {
		if (g_strcmp0(hooks[i].name, name) == 0)
			return &hooks[i];
	}
	return NULL;
}

gboolean
axis_plugin_catalogue_has(
	const gchar *fields,
	const gchar *field
){
	gsize length = strlen(field);
	const gchar *p = fields;

	while (length > 0 && (p = strstr(p, field)) != NULL) {
		if ((p == fields || p[-1] == ' ') && (p[length] == '\0' || p[length] == ' '))
			return TRUE;
		p += length;
	}
	return FALSE;
}

static gint
compare_names(
	gconstpointer a,
	gconstpointer b
){
	return strcmp(*(const gchar *const *)a, *(const gchar *const *)b);
}

const gchar *const *
axis_plugin_catalogue_fields(void)
{
	static gsize once;
	static GPtrArray *all;

	if (g_once_init_enter(&once)) {
		g_autoptr(GHashTable) seen = g_hash_table_new(g_str_hash, g_str_equal);
		g_autoptr(GPtrArray) names = g_ptr_array_new();
		guint i;
		guint k;

		for (i = 0; i < G_N_ELEMENTS(events) + G_N_ELEMENTS(hooks); i++) {
			g_auto(GStrv) parts = g_strsplit(i < G_N_ELEMENTS(events) ? events[i].fields :
				hooks[i - G_N_ELEMENTS(events)].fields, " ", -1);

			for (k = 0; parts[k] != NULL; k++) {
				const gchar *name = g_intern_string(parts[k]);

				if (*name != '\0' && g_hash_table_add(seen, (gpointer)name))
					g_ptr_array_add(names, (gpointer)name);
			}
		}
		g_ptr_array_sort(names, compare_names);
		g_ptr_array_add(names, NULL);
		all = g_steal_pointer(&names);
		g_once_init_leave(&once, 1);
	}
	return (const gchar *const *)all->pdata;
}

gboolean
axis_plugin_catalogue_own(
	const gchar  *id,
	const gchar **name,
	const gchar **description
){
	static const struct
	{
		const gchar *id;
		const gchar *name;
		const gchar *description;
	} own[] = {
		{ "keep-list", "Keep list",
		  "Keeps files and titles from being replaced, converted, or deleted from the recycle folder." },
		{ "quiet-hours", "Quiet hours",
		  "Holds back automatic grabs and conversions at certain hours." },
		{ "release-rules", "Release rules",
		  "Refuses or prefers releases by words in their name, group, indexer, size, age and seeders. It never "
		  "takes what Axis itself refuses." },
		{ "run-scripts", "Run scripts",
		  "Runs a script of yours when something happens (a download finished, a conversion failed and the "
		  "like), or to decide whether something may." },
		{ "webhook", "Webhook notifier",
		  "Tells an address when something happens: Discord, ntfy, Gotify, a Matrix room, or a server of yours "
		  "that takes JSON." }
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(own); i++) {
		if (g_strcmp0(own[i].id, id) == 0) {
			*name = own[i].name;
			*description = own[i].description;
			return TRUE;
		}
	}
	return FALSE;
}
