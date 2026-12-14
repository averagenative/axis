/*
 * axis-tv-youtube.c - a YouTube video picked for one episode of a series
 * (youtube-episode): what a pick shows, and the pick confirmed
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * An administrator gives an episode a YouTube video.  Nothing is fetched
 * before a person confirms what the look found:
 *
 *  1. The episode, as a pick shows it, and what holds a pick back: YouTube
 *     cannot run now (axis_youtube_get_status(), which starts no program),
 *     the episode is gone, has a file (Axis never replaces a file by
 *     itself), is in flight (one copy of an episode at a time: a grab or a
 *     download Axis gave up on that is still at its client), or the series
 *     has no library folder.
 *  2. The video at the address, looked up by the YouTube downloader's look
 *     (yt-dlp asked what it is; nothing downloaded), and whether it has a
 *     place already (axis_youtube_place(): one record and one place for each
 *     video).  The confirmation shows its title, channel, length and upload
 *     date beside the episode's, and a digest of them.
 *  3. Confirmed: all of it judged again, the digest compared, the video made
 *     ready for the episode in the series' library folder
 *     (axis_youtube_aim_episode()), and a grab by hand bound to the episode
 *     claimed and sent to the built-in client (axis_tv_grab_youtube()).  From
 *     the claim on the episode is in flight: no search grabs it.  The
 *     follow-up and the series' import take it from there as any grab's
 *     download: the file is named by the series' naming, its source in the
 *     release group's place ("WEB-DL ...-YouTube"), linked as a grab by
 *     force's file is (hand_how "forced", by who picked it, kept), and the
 *     history says who picked which video of which channel, and when.
 */

#include "modules/tv/axis-tv-private.h"

#include <string.h>

#include "youtube/axis-youtube-address.h"

void
axis_tv_set_youtube(
	AxisTv      *self,
	AxisYoutube *youtube
){
	g_return_if_fail(self != NULL);

	self->youtube = youtube;
}

AxisYoutube *
axis_tv_get_youtube(AxisTv *self)
{
	g_return_val_if_fail(self != NULL, NULL);

	return self->youtube;
}

void
axis_tv_youtube_pick_free(AxisTvYoutubePick *pick)
{
	if (pick == NULL)
		return;
	g_free(pick->series_label);
	g_free(pick->episode_label);
	g_free(pick->episode_title);
	g_free(pick->air_date);
	g_free(pick->blocked);
	g_free(pick->refused);
	axis_youtube_video_free(pick->video);
	g_free(pick->length_note);
	g_free(pick->release);
	g_free(pick->digest);
	g_free(pick);
}

/* The resolution a look's format note starts with ("1080p, avc1 with
 * mp4a"), as the ladder has it: 1440p counts as 1080p, below 720p as 480p.
 * NONE when it says none. */
static AxisReleaseResolution
note_resolution(const gchar *note)
{
	guint64 height;
	gchar *end = NULL;

	if (note == NULL || !g_ascii_isdigit(note[0]))
		return AXIS_RELEASE_RESOLUTION_NONE;
	height = g_ascii_strtoull(note, &end, 10);
	if (end == NULL || *end != 'p' || height == 0)
		return AXIS_RELEASE_RESOLUTION_NONE;
	if (height >= 2160)
		return AXIS_RELEASE_RESOLUTION_2160P;
	if (height >= 1080)
		return AXIS_RELEASE_RESOLUTION_1080P;
	if (height >= 720)
		return AXIS_RELEASE_RESOLUTION_720P;
	return AXIS_RELEASE_RESOLUTION_480P;
}

static gchar *
minutes_words(gint64 seconds)
{
	if (seconds >= 3600)
		return g_strdup_printf("%" G_GINT64_FORMAT " h %02" G_GINT64_FORMAT " min", seconds / 3600,
			(seconds % 3600) / 60);
	return g_strdup_printf("%" G_GINT64_FORMAT " min %02" G_GINT64_FORMAT " s", seconds / 60, seconds % 60);
}

/* The episode, and what holds a pick back (no video yet).  *@pick %NULL
 * when there is no such episode of the series. */
static gboolean
episode_pick(
	AxisTv             *self,
	gint64              series_id,
	gint64              episode_id,
	AxisTvSeries      **series_out,
	AxisTvYoutubePick **pick_out,
	GError            **error
){
	g_autoptr(AxisTvSeries) series = NULL;
	g_autoptr(GPtrArray) episodes = NULL;
	g_autofree gchar *ids = g_strdup_printf("{%" G_GINT64_FORMAT "}", episode_id);
	const AxisTvEpisode *e = NULL;
	AxisTvYoutubePick *pick;
	AxisDbConn *conn;
	gboolean ok;
	guint i;

	*pick_out = NULL;
	if (series_out != NULL)
		*series_out = NULL;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_tv_store_series_one(conn, series_id, &series, error) &&
		(series == NULL || axis_tv_store_episodes_of(conn, AXIS_TV_EPISODES_OF_IDS, ids, TRUE, &episodes, error));
	axis_db_pool_release(self->pool, conn);
	if (!ok)
		return FALSE;
	for (i = 0; episodes != NULL && i < episodes->len; i++) {
		const AxisTvEpisode *one = g_ptr_array_index(episodes, i);

		if (one->id == episode_id && one->series_id == series_id)
			e = one;
	}
	if (series == NULL || e == NULL)
		return TRUE;

	pick = g_new0(AxisTvYoutubePick, 1);
	pick->series_id = series_id;
	pick->episode_id = episode_id;
	pick->series_label = axis_tv_series_label(series->title, series->year);
	pick->episode_label = axis_tv_episode_label(e->season, e->number);
	pick->season = e->season;
	pick->episode_title = g_strdup(e->title);
	pick->air_date = g_strdup(e->air_date);
	pick->runtime_minutes = e->runtime > 0 ? e->runtime : series->runtime;

	/* YouTube first: while it cannot run, nothing is offered at all. */
	if (self->youtube == NULL) {
		pick->blocked = g_strdup("This version of Axis has no YouTube downloader.");
	} else {
		AxisYoutubeStatus status;

		if (!axis_youtube_get_status(self->youtube, FALSE, &status, error)) {
			axis_tv_youtube_pick_free(pick);
			return FALSE;
		}
		pick->blocked = g_strdup(status.blocked);
		axis_youtube_status_clear(&status);
	}
	/* Then the episode. */
	if (e->gone)
		pick->refused = g_strdup_printf("%s is no longer in the series' data.", pick->episode_label);
	else if (e->n_files > 0)
		pick->refused = g_strdup_printf("%s has a file in the library already (%s). Axis never replaces an "
			"episode's file by itself, and a YouTube video is picked only for an episode with no file.",
			pick->episode_label, e->file_path != NULL ? e->file_path : "its file");
	else if (e->grab_id > 0)
		pick->refused = g_strdup_printf("%s is being downloaded already (%s). Axis downloads one copy of an episode "
			"at a time: wait for it, or give up on that download first.", pick->episode_label,
			e->grab_release != NULL ? e->grab_release : "a release");
	else if (axis_tv_episode_in_flight(e))
		pick->refused = g_strdup_printf("A download of %s that Axis gave up on is still at its client. Axis "
			"downloads one copy of an episode at a time: remove it on the Downloads page first.", pick->episode_label);
	else if (series->root_id <= 0)
		pick->refused = g_strdup("The series has no library folder to put the video in. Choose one in its "
			"settings.");
	if (series_out != NULL)
		*series_out = g_steal_pointer(&series);
	*pick_out = pick;
	return TRUE;
}

/* What the confirmation shows, as one text: the video as looked up, and
 * the episode it is for. */
static gchar *
digest_of(
	const AxisTvYoutubePick *pick,
	const AxisYoutubeVideo  *video
){
	g_autofree gchar *text = g_strdup_printf("%s\x1f%s\x1f%s\x1f%" G_GINT64_FORMAT "\x1f%s\x1f%s\x1f%" G_GINT64_FORMAT
		"\x1f%" G_GINT64_FORMAT "\x1f%s", video->video_id, video->title != NULL ? video->title : "",
		video->channel != NULL ? video->channel : "", video->duration_s, video->upload_date != NULL ?
		video->upload_date : "", video->format_note != NULL ? video->format_note : "", pick->series_id,
		pick->episode_id, pick->episode_label);

	return g_compute_checksum_for_string(G_CHECKSUM_SHA256, text, -1);
}

/* The video's facts against the episode's, once it is looked up: whether
 * it has a place already, its length against the runtime, the release name
 * and the digest. */
static gboolean
judge_video(
	AxisTv             *self,
	const AxisTvSeries *series,
	AxisTvYoutubePick  *pick,
	GError            **error
){
	const AxisYoutubeVideo *video = pick->video;
	g_autofree gchar *where = NULL;
	g_autofree gchar *title = NULL;
	AxisReleaseResolution resolution;
	gboolean has = FALSE;

	if (!axis_youtube_place(self->youtube, video, &has, &where, error))
		return FALSE;
	if (has && pick->refused == NULL) {
		pick->refused = g_steal_pointer(&where);
		pick->refused_video = TRUE;
	}
	/* Its length against the runtime, by the import's own rule: the import
	 * stops for a person when they differ more than that. */
	if (pick->runtime_minutes > 0 && video->duration_s > 0) {
		gint64 tolerance = axis_tv_setting_integer(self, AXIS_IMPORT_SETTING_RUNTIME, 25);
		gint64 runtime_s = (gint64)pick->runtime_minutes * 60;

		/* (An episode's: a longer one stops only at 3 times as long.) */
		if (axis_import_runtime_judge((gint)CLAMP(tolerance, 0, 1000), video->duration_s * 1000, pick->runtime_minutes,
		        TRUE) == AXIS_IMPORT_RUNTIME_OFF) {
			g_autofree gchar *runs = minutes_words(video->duration_s);

			if (video->duration_s < runtime_s)
				pick->length_note = g_strdup_printf("The video runs %s, and %s is listed at %d minutes: more than an "
					"import allows (\"Runtime difference that blocks an import\", %" G_GINT64_FORMAT " percent and at "
					"least 10 minutes). Its import will stop and ask you to confirm it with Import anyway.", runs,
					pick->episode_label, pick->runtime_minutes, tolerance);
			else
				pick->length_note = g_strdup_printf("The video runs %s, and %s is listed at %d minutes: more than %d "
					"times as long, which an import of an episode does not allow. Its import will stop and ask you to "
					"confirm it with Import anyway.", runs, pick->episode_label, pick->runtime_minutes,
					AXIS_IMPORT_EPISODE_LONG_TIMES);
		}
	}
	/* "<Series> S01E02 1080p WEB-DL-YouTube [<id>]": the source and the group
	 * an import reads, and the video it is. */
	title = axis_download_text_clean(series->title, 200);
	resolution = note_resolution(video->format_note);
	pick->release = g_strdup_printf("%s %s%s%s WEB-DL-%s [%s]", title != NULL ? title : "Series", pick->episode_label,
		resolution != AXIS_RELEASE_RESOLUTION_NONE ? " " : "", resolution != AXIS_RELEASE_RESOLUTION_NONE ?
		axis_release_resolution_name(resolution) : "", AXIS_TV_YOUTUBE_SOURCE, video->video_id);
	pick->digest = digest_of(pick, video);
	return TRUE;
}

gboolean
axis_tv_youtube_episode(
	AxisTv             *self,
	gint64              series_id,
	gint64              episode_id,
	AxisTvYoutubePick **pick,
	GError            **error
){
	g_return_val_if_fail(self != NULL && pick != NULL, FALSE);

	return episode_pick(self, series_id, episode_id, NULL, pick, error);
}

gboolean
axis_tv_youtube_look(
	AxisTv             *self,
	gint64              series_id,
	gint64              episode_id,
	const gchar        *address,
	const gchar        *user,
	AxisTvYoutubePick **pick_out,
	GError            **error
){
	g_autoptr(AxisTvSeries) series = NULL;
	g_autoptr(GError) local = NULL;
	g_autofree gchar *written = NULL;
	AxisTvYoutubePick *pick = NULL;

	g_return_val_if_fail(self != NULL && pick_out != NULL, FALSE);

	*pick_out = NULL;
	if (!episode_pick(self, series_id, episode_id, &series, &pick, error))
		return FALSE;
	if (pick == NULL)
		return TRUE;
	*pick_out = pick;
	/* Nothing is asked of YouTube for an episode that cannot have a video. */
	if (pick->blocked != NULL || pick->refused != NULL)
		return TRUE;
	/* A video's id alone (11 letters, digits, "-" and "_") is taken for the
	 * address Axis writes from it; anything else is read as an address, as
	 * strictly as on the YouTube page.  What was typed never reaches yt-dlp. */
	{
		g_autofree gchar *typed = g_strstrip(g_strdup(address != NULL ? address : ""));

		if (axis_youtube_video_id_valid(typed))
			written = axis_youtube_address_for(typed);
	}
	if (!axis_youtube_look(self->youtube, written != NULL ? written : address, user, &pick->video, &local)) {
		if (local->domain != AXIS_YOUTUBE_ERROR) {
			g_propagate_error(error, g_steal_pointer(&local));
			return FALSE;
		}
		/* The look's own words (not one video's address, needs an account,
		 * a live stream, YouTube refused this server, yt-dlp failed). */
		pick->refused = g_strdup(local->message);
		pick->refused_video = TRUE;
		return TRUE;
	}
	return judge_video(self, series, pick, error);
}

gboolean
axis_tv_youtube_confirm(
	AxisTv       *self,
	gint64        series_id,
	gint64        episode_id,
	const gchar  *video_id,
	const gchar  *digest,
	const gchar  *user,
	gint64       *grab_id,
	gchar       **problem,
	GError      **error
){
	g_autoptr(AxisTvSeries) series = NULL;
	g_autoptr(AxisTvYoutubePick) pick = NULL;
	g_autoptr(GError) local = NULL;
	g_autofree gchar *address = NULL;
	g_autofree gchar *why = NULL;
	g_autofree gchar *length = NULL;
	g_autofree gchar *target = NULL;
	g_autofree gchar *grab_problem = NULL;
	AxisAcquireAddressSpec spec;
	AxisAcquireGrabResult result = AXIS_ACQUIRE_GRAB_NOT_FOUND;
	AxisReleaseResolution resolution;
	AxisYoutubeVideo *video;

	g_return_val_if_fail(self != NULL && problem != NULL, FALSE);

	*problem = NULL;
	if (grab_id != NULL)
		*grab_id = 0;
	if (!episode_pick(self, series_id, episode_id, &series, &pick, error))
		return FALSE;
	if (pick == NULL) {
		*problem = g_strdup("There is no such episode of this series any more. Nothing was downloaded.");
		return TRUE;
	}
	if (pick->blocked != NULL || pick->refused != NULL) {
		*problem = g_strdup_printf("%s Nothing was downloaded.", pick->blocked != NULL ? pick->blocked : pick->refused);
		return TRUE;
	}
	/* The video as it was looked up (no program is run here). */
	if (video_id == NULL || !axis_youtube_get_video(self->youtube, video_id, &pick->video, &local)) {
		if (local != NULL && local->domain != AXIS_YOUTUBE_ERROR) {
			g_propagate_error(error, g_steal_pointer(&local));
			return FALSE;
		}
		*problem = g_strdup("That video was not looked up first. Look it up again. Nothing was downloaded.");
		return TRUE;
	}
	if (!judge_video(self, series, pick, error))
		return FALSE;
	if (pick->refused != NULL) {
		*problem = g_strdup_printf("%s Nothing was downloaded.", pick->refused);
		return TRUE;
	}
	if (digest == NULL || strcmp(digest, pick->digest) != 0) {
		*problem = g_strdup("What this page showed has changed since it was opened (the video's details, or the "
			"episode). Look the video up again. Nothing was downloaded.");
		return TRUE;
	}
	video = pick->video;
	/* Made ready for the episode, in the series' library folder: refused
	 * when it has a place meanwhile, YouTube cannot run, or the disk cannot
	 * take it. */
	target = g_strdup_printf("%s %s", pick->series_label, pick->episode_label);
	if (!axis_youtube_aim_episode(self->youtube, video->video_id, series->root_id, target, user, &local)) {
		if (local->domain != AXIS_YOUTUBE_ERROR) {
			g_propagate_error(error, g_steal_pointer(&local));
			return FALSE;
		}
		*problem = g_strdup_printf("%s Nothing was downloaded.", local->message);
		return TRUE;
	}
	/* The grab: who picked which video of which channel, for which episode,
	 * as recorded on it and in the history. */
	length = video->duration_s >= 0 ? minutes_words(video->duration_s) : g_strdup("an unknown length");
	why = g_strdup_printf("Picked by %s from YouTube for %s: the video %s, \"%s\" from the channel %s, %s, uploaded "
		"%s. It is downloaded as YouTube serves it, nothing re-encoded or cut; its import does not judge the file's "
		"name, and the quality profile is set aside.", user != NULL ? user : "an administrator", pick->episode_label,
		video->video_id, video->title != NULL ? video->title : "", video->channel != NULL ? video->channel : "",
		length, video->upload_date != NULL ? video->upload_date : "on an unknown date");
	address = axis_youtube_address_for(video->video_id);
	resolution = note_resolution(video->format_note);
	memset(&spec, 0, sizeof(spec));
	spec.name = pick->release;
	spec.address = address;
	spec.protocol = AXIS_DOWNLOAD_YOUTUBE;
	spec.source = AXIS_TV_YOUTUBE_SOURCE;
	spec.quality = resolution != AXIS_RELEASE_RESOLUTION_NONE ?
		axis_quality_name(axis_quality_of(AXIS_RELEASE_SOURCE_WEBDL, resolution)) : NULL;
	spec.size_bytes = video->expected_bytes;
	spec.why = why;
	spec.user = user;
	if (!axis_tv_grab_youtube(self, series_id, episode_id, pick->episode_label, &spec, grab_id, &result,
	        &grab_problem, &local)) {
		/* The series' own refusals at the claim (an import of the series is
		 * open, its numbering changed): words for the person. */
		if (local->domain != AXIS_TV_ERROR) {
			g_propagate_error(error, g_steal_pointer(&local));
			return FALSE;
		}
		*problem = g_strdup_printf("%s%s Nothing was downloaded.", local->message,
			g_str_has_suffix(local->message, ".") ? "" : ".");
		return TRUE;
	}
	if (result == AXIS_ACQUIRE_GRAB_IN_FLIGHT) {
		*problem = g_strdup_printf("%s went in flight meanwhile (a search grabbed a release for it, or someone picked "
			"another video). Axis downloads one copy of an episode at a time. Nothing was downloaded.",
			pick->episode_label);
		return TRUE;
	}
	if (result != AXIS_ACQUIRE_GRAB_SENT) {
		g_autofree gchar *said = grab_problem != NULL ? g_strdup(grab_problem) :
			g_strdup("it could not be asked for");

		said[0] = g_ascii_toupper(said[0]);
		*problem = g_strdup_printf("%s%s Nothing was downloaded.", said, g_str_has_suffix(said, ".") ? "" : ".");
		return TRUE;
	}
	return TRUE;
}
