/*
 * axis-web-preview-pages.c - the Play cards of a file's and a conversion's
 * page, and the page of a new link for a media player
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Every piece is an administrator's.  A player's address is the file's or
 * the conversion's number, never a name or a path.  What a browser can
 * probably play is said from what the probe holds, without asking which
 * browser it is.
 */

#include "web/axis-web-preview-private.h"
#include "web/axis-web-preview-parse.h"

#include <string.h>

#include "transcode/axis-conversion-trial-file.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-storage-private.h"
#include "web/axis-web-text.h"

#define ADD axis_web_storage_add

#define PLAYS_AS_IT_IS \
	"Plays here, straight from the disk. Axis sends the file as it is and converts nothing, so whether it " \
	"plays depends on this browser."
#define LINK_HELP \
	"A link for a media player works for 4 hours, without logging in, for this one file. Use it in VLC, mpv " \
	"or another player when this browser cannot play the file."
#define MAKE_A_LINK "Make a link for a media player"

/* The containers of a trial's file, by ffprobe's names. */
#define MP4_NAME      "mov,mp4,m4a,3gp,3g2,mj2"
#define MATROSKA_NAME "matroska,webm"

struct _AxisWebPreviewTrial
{
	AxisConversionTrialFile *trial;
	AxisFileView            *original;	/* nullable: the original, while the last scan found it */
};

static gchar *
absolute_address(
	HtmxRequest *request,
	const gchar *path
);

static gboolean
playable_kind(const gchar *kind)
{
	return g_strcmp0(kind, "video") == 0 || g_strcmp0(kind, "audio") == 0;
}

static void
media_of_view(
	const AxisFileView *view,
	AxisPreviewMedia   *media
){
	const AxisMediaInfo *info = view->info;

	memset(media, 0, sizeof(*media));
	media->name = view->rel_path;
	media->known = info != NULL && g_strcmp0(info->status, "ok") == 0;
	if (media->known) {
		media->container = info->container;
		media->has_video = info->video_streams > 0;
		media->video_codec = info->video_codec;
		media->bit_depth = info->bit_depth > 0 ? info->bit_depth : 0;
		media->audio_codec = info->audio_codec;
	} else {
		media->has_video = g_strcmp0(view->kind, "video") == 0;
	}
}

/* The player, with words for a browser that shows none. */
static HtmxNode *
player(
	const gchar *src,
	gboolean     video,
	const gchar *none
){
	HtmxNode *node;
	HtmxP *fallback = htmx_p_new();

	if (video) {
		HtmxVideo *element = htmx_video_new_with_src(src);

		htmx_video_set_controls(element, TRUE);
		node = HTMX_NODE(element);
	} else {
		HtmxAudio *element = htmx_audio_new_with_src(src);

		htmx_audio_set_controls(element, TRUE);
		node = HTMX_NODE(element);
	}
	/* Only the head and the index are fetched until play is pressed. */
	htmx_element_set_attribute(HTMX_ELEMENT(node), "preload", "metadata");
	htmx_element_add_class(HTMX_ELEMENT(node), "preview-player");
	htmx_node_set_text_content(HTMX_NODE(fallback), none);
	ADD(node, fallback);
	return node;
}

static HtmxNode *
note_node(const gchar *text)
{
	HtmxP *notice = htmx_p_new();

	htmx_element_add_class(HTMX_ELEMENT(notice), "notice");
	htmx_element_add_class(HTMX_ELEMENT(notice), "notice-warning");
	htmx_node_set_text_content(HTMX_NODE(notice), text);
	return HTMX_NODE(notice);
}

/* What a browser probably makes of @media, the player, and the button for
 * a link. */
static void
add_player(
	HtmxNode               *parent,
	HtmxRequest            *request,
	const gchar            *src,
	const gchar            *link_action,
	const AxisPreviewMedia *media
){
	g_autofree gchar *note = axis_preview_playable_note(media);
	HtmxNode *form = axis_web_auth_post_form(request, link_action);

	if (note != NULL)
		ADD(parent, note_node(note));
	ADD(parent, player(src, media->has_video, "This browser shows no player here. " MAKE_A_LINK " instead."));
	htmx_element_add_class(HTMX_ELEMENT(form), "inline-form");
	ADD(form, axis_web_auth_button(MAKE_A_LINK, "button-small"));
	ADD(parent, form);
}

/* ── The file page ──────────────────────────────────────────────── */

HtmxNode *
axis_web_preview_file_card(
	AxisWebPreview     *self,
	HtmxRequest        *request,
	const AxisFileView *view
){
	g_autofree gchar *src = NULL;
	g_autofree gchar *action = NULL;
	AxisPreviewMedia media;
	HtmxNode *card;

	if (self == NULL || view == NULL || !axis_web_request_is_admin(request) || !playable_kind(view->kind) ||
	    g_strcmp0(view->state, "present") != 0)
		return NULL;

	src = g_strdup_printf("/library/file/%" G_GINT64_FORMAT "/play", view->file_id);
	action = g_strdup_printf("/library/file/%" G_GINT64_FORMAT "/play-link", view->file_id);
	media_of_view(view, &media);
	card = axis_web_storage_card("Play");
	htmx_element_set_id(HTMX_ELEMENT(card), "file-play");
	ADD(card, axis_web_storage_text("help", PLAYS_AS_IT_IS));
	add_player(card, request, src, action, &media);
	ADD(card, axis_web_storage_text("help", LINK_HELP));
	return card;
}

/* ── A file of an import ────────────────────────────────────────── */

HtmxNode *
axis_web_preview_import_player(const AxisImportPlayInfo *info)
{
	g_autofree gchar *src = NULL;
	g_autofree gchar *note = NULL;
	AxisPreviewMedia media;
	HtmxDiv *block = htmx_div_new();

	g_return_val_if_fail(info != NULL, NULL);

	src = g_strdup_printf("/imports/%" G_GINT64_FORMAT "/files/%d/stream", info->import_id, info->position);
	memset(&media, 0, sizeof(media));
	media.name = info->name;
	media.has_video = TRUE;
	media.no_link = TRUE;
	/* What the import read: its codec when it read one (its container is
	 * the file's name's). */
	media.known = info->video_codec != NULL && info->width > 0;
	media.video_codec = info->video_codec;
	note = axis_preview_playable_note(&media);
	if (note != NULL)
		ADD(block, note_node(note));
	ADD(block, player(src, TRUE, "This browser shows no player here. Open the file in a media player, such as VLC or "
		"mpv, from where it is on the disk."));
	ADD(block, axis_web_storage_text("help", "Axis sends the file as it is, straight from where the download is, and "
		"changes nothing. Whether it plays depends on this browser."));
	return HTMX_NODE(block);
}

/* ── A conversion's page ────────────────────────────────────────── */

AxisWebPreviewTrial *
axis_web_preview_trial_collect(
	AxisWebPreview *self,
	gint64          conversion_id
){
	g_autoptr(AxisConversionTrialFile) trial = NULL;
	g_autoptr(AxisFileView) view = NULL;
	g_autoptr(GError) error = NULL;
	AxisWebPreviewTrial *found;

	if (self == NULL || self->conversions == NULL)
		return NULL;
	if (!axis_conversions_trial_file(self->conversions, conversion_id, &trial, &error)) {
		g_message("preview: the trial of conversion %" G_GINT64_FORMAT " could not be read: %s", conversion_id,
			error->message);
		return NULL;
	}
	if (trial == NULL)
		return NULL;
	found = g_new0(AxisWebPreviewTrial, 1);
	if (trial->file_id > 0 && axis_probe_get_file_view(self->probe, trial->file_id, &view, NULL) &&
	    playable_kind(view->kind) && g_strcmp0(view->state, "present") == 0)
		found->original = g_steal_pointer(&view);
	found->trial = g_steal_pointer(&trial);
	return found;
}

void
axis_web_preview_trial_free(AxisWebPreviewTrial *trial)
{
	if (trial == NULL)
		return;
	axis_conversion_trial_file_free(trial->trial);
	axis_file_view_free(trial->original);
	g_free(trial);
}

/* What the trial's file is: its container and the profile's codec; its
 * sound is the original's unless the profile puts a stereo AAC track
 * first. */
static void
media_of_trial(
	const AxisWebPreviewTrial *t,
	AxisPreviewMedia          *media
){
	const AxisConversionTrialFile *trial = t->trial;
	const AxisMediaInfo *original = t->original != NULL && t->original->info != NULL &&
		g_strcmp0(t->original->info->status, "ok") == 0 ? t->original->info : NULL;

	memset(media, 0, sizeof(*media));
	media->known = TRUE;
	media->container = g_strcmp0(trial->container, "mp4") == 0 ? MP4_NAME : MATROSKA_NAME;
	media->name = trial->trial_name;
	media->has_video = g_strcmp0(trial->kind, "video") == 0;
	if (media->has_video) {
		media->video_codec = trial->codec;
		media->bit_depth = trial->bit_depth;
		media->audio_codec = g_strcmp0(trial->audio, "stereo_first") == 0 ? "aac" :
			original != NULL ? original->audio_codec : NULL;
	} else {
		media->audio_codec = trial->codec;
	}
}

HtmxNode *
axis_web_preview_trial_card(
	AxisWebPreview            *self,
	HtmxRequest               *request,
	const AxisWebPreviewTrial *t
){
	g_autofree gchar *src = NULL;
	g_autofree gchar *action = NULL;
	AxisPreviewMedia media;
	HtmxNode *card;

	if (self == NULL || t == NULL || !axis_web_request_is_admin(request))
		return NULL;

	card = axis_web_storage_card("Play the original and the trial");
	htmx_element_set_id(HTMX_ELEMENT(card), "conversion-play");
	ADD(card, axis_web_storage_text("help", "Compare the two here, each straight from the disk. Axis sends each "
		"file as it is and converts nothing, so whether each plays depends on this browser."));

	ADD(card, axis_web_storage_text("scan-subhead", "The original"));
	if (t->original != NULL) {
		g_autofree gchar *original_src = g_strdup_printf("/library/file/%" G_GINT64_FORMAT "/play",
			t->original->file_id);
		g_autofree gchar *original_action = g_strdup_printf("/library/file/%" G_GINT64_FORMAT "/play-link",
			t->original->file_id);

		media_of_view(t->original, &media);
		add_player(card, request, original_src, original_action, &media);
	} else {
		ADD(card, axis_web_storage_text("help", "The original is not in the library's list now (the last scan did "
			"not find it), so it is not played here."));
	}

	ADD(card, axis_web_storage_text("scan-subhead", "The trial's converted file"));
	src = g_strdup_printf("/conversions/%" G_GINT64_FORMAT "/play", t->trial->conversion_id);
	action = g_strdup_printf("/conversions/%" G_GINT64_FORMAT "/play-link", t->trial->conversion_id);
	media_of_trial(t, &media);
	add_player(card, request, src, action, &media);
	ADD(card, axis_web_storage_text("help", LINK_HELP));
	return card;
}

/* ── A track of an album ────────────────────────────────────────── */

AxisWebPreviewAudio *
axis_web_preview_audio_collect(
	AxisWebPreview *self,
	gint64          file_id,
	const gchar    *name,
	const gchar    *codec
){
	g_autoptr(AxisFileView) view = NULL;
	AxisWebPreviewAudio *audio;
	AxisPreviewMedia media;
	const gchar *sound;
	const gchar *container;
	const gchar *type;

	if (self == NULL || !axis_probe_get_file_view(self->probe, file_id, &view, NULL) || !playable_kind(view->kind) ||
	    g_strcmp0(view->state, "present") != 0)
		return NULL;
	media_of_view(view, &media);
	/* A picture inside (a cover) does not make the track a video. */
	media.has_video = FALSE;
	media.video_codec = NULL;
	media.bit_depth = 0;
	if (name != NULL)
		media.name = name;
	if (!media.known && codec != NULL) {
		media.known = TRUE;
		media.audio_codec = codec;
	}
	sound = media.audio_codec;
	container = media.container;

	audio = g_new0(AxisWebPreviewAudio, 1);
	audio->file_id = file_id;
	audio->src = g_strdup_printf("/library/file/%" G_GINT64_FORMAT "/play", file_id);
	audio->link_action = g_strdup_printf("/library/file/%" G_GINT64_FORMAT "/play-link", file_id);
	type = axis_preview_content_type(container, media.name, FALSE);
	if (g_strcmp0(type, "audio/ogg") == 0 && (g_strcmp0(sound, "opus") == 0 || g_strcmp0(sound, "vorbis") == 0))
		audio->type = g_strdup_printf("audio/ogg; codecs=%s", sound);
	else
		audio->type = g_strdup(type);
	audio->note = axis_preview_playable_note(&media);
	audio->plays = audio->note == NULL || !media.known;
	if (g_strcmp0(sound, "alac") == 0) {
		/* Safari plays it, and the other browsers do not. */
		g_free(audio->note);
		audio->note = g_strdup("Most browsers cannot play this kind of sound (ALAC): Safari can. If it does not "
			"play, use a link for a media player, such as VLC or mpv.");
		audio->plays = TRUE;
	}
	return audio;
}

void
axis_web_preview_audio_free(AxisWebPreviewAudio *audio)
{
	if (audio == NULL)
		return;
	g_free(audio->type);
	g_free(audio->note);
	g_free(audio->src);
	g_free(audio->link_action);
	g_free(audio);
}

HtmxNode *
axis_web_preview_audio_player(
	const AxisWebPreviewAudio *audio,
	const gchar               *id,
	gboolean                   autoplay
){
	HtmxAudio *element = htmx_audio_new();
	HtmxP *fallback = htmx_p_new();
	HtmxNode *node = HTMX_NODE(element);

	g_return_val_if_fail(audio != NULL, NULL);

	htmx_audio_set_controls(element, TRUE);
	/* A page of twenty tracks loads no audio until Play is pressed. */
	htmx_audio_set_preload(element, "none");
	if (autoplay)
		htmx_audio_set_autoplay(element, TRUE);
	if (id != NULL)
		htmx_element_set_id(HTMX_ELEMENT(element), id);
	htmx_element_add_class(HTMX_ELEMENT(element), "preview-player");
	ADD(node, htmx_source_new_with_src(audio->src, audio->type));
	htmx_node_set_text_content(HTMX_NODE(fallback), "This browser shows no player here. Open the track in a media "
		"player instead: ");
	ADD(fallback, axis_web_browser_link(audio->src, "open the track"));
	ADD(node, fallback);
	return node;
}

HtmxNode *
axis_web_preview_audio_link_form(
	HtmxRequest               *request,
	const AxisWebPreviewAudio *audio
){
	HtmxNode *form;

	g_return_val_if_fail(audio != NULL, NULL);

	if (!axis_web_request_is_admin(request))
		return NULL;
	form = axis_web_auth_post_form(request, audio->link_action);
	htmx_element_add_class(HTMX_ELEMENT(form), "inline-form");
	ADD(form, axis_web_auth_button(MAKE_A_LINK, "button-small"));
	return form;
}

gchar *
axis_web_preview_play_address(
	AxisWebPreview *self,
	HtmxRequest    *request,
	gint64          file_id
){
	g_autofree gchar *path = NULL;

	g_return_val_if_fail(self != NULL, NULL);

	path = axis_web_preview_link_path(self, FALSE, file_id, axis_web_preview_now_s(self) + AXIS_WEB_PREVIEW_LINK_S);
	return absolute_address(request, path);
}

/* ── A new link ─────────────────────────────────────────────────── */

/* Whether @host can be written into an address as it is: a name, an IPv4
 * address or a bracketed IPv6 one, with a port. */
static gboolean
plain_host(const gchar *host)
{
	gsize length = host != NULL ? strlen(host) : 0;
	gsize i;

	if (length == 0 || length > 255)
		return FALSE;
	for (i = 0; i < length; i++) {
		if (!g_ascii_isalnum(host[i]) && strchr(".-:[]", host[i]) == NULL)
			return FALSE;
	}
	return TRUE;
}

/* @path with the scheme and the host the browser used (a trusted proxy's,
 * when there is one), or %NULL when that host cannot be written as it is. */
static gchar *
absolute_address(
	HtmxRequest *request,
	const gchar *path
){
	const AxisAuthState *state = axis_web_auth_state(request);
	SoupServerMessage *message = htmx_request_get_message(request);
	const gchar *host = state != NULL ? state->forwarded_host : NULL;

	if (host == NULL && message != NULL)
		host = soup_message_headers_get_one(soup_server_message_get_request_headers(message), "Host");
	if (!plain_host(host))
		return NULL;
	return g_strdup_printf("%s://%s%s", state != NULL && state->https ? "https" : "http", host, path);
}

static HtmxResponse *
build_link_page(
	AxisWebPreview *self,
	HtmxRequest    *request,
	gboolean        trial,
	gint64          id
){
	gint64 until = axis_web_preview_now_s(self) + AXIS_WEB_PREVIEW_LINK_S;
	g_autofree gchar *path = axis_web_preview_link_path(self, trial, id, until);
	g_autofree gchar *address = absolute_address(request, path);
	g_autofree gchar *when = axis_web_format_time(until * G_USEC_PER_SEC, "");
	g_autofree gchar *works = g_strdup_printf("%s (4 hours from now)", when);
	g_autofree gchar *back = trial ? g_strdup_printf("/conversions/%" G_GINT64_FORMAT "#conversion-play", id) :
		g_strdup_printf("/library/file/%" G_GINT64_FORMAT "#file-play", id);
	g_autoptr(HtmxDiv) content = htmx_div_new();
	HtmxHeading *title = htmx_h1_new();
	HtmxP *crumbs = htmx_p_new();
	HtmxA *link;
	HtmxNode *card;
	HtmxNode *facts;

	axis_web_storage_audit(request, "made a link for a media player to %s %" G_GINT64_FORMAT ", until %s,",
		trial ? "the trial file of conversion" : "file", id, when);

	ADD(crumbs, axis_web_browser_link(back, trial ? "Back to the conversion" : "Back to the file"));
	ADD(content, crumbs);
	htmx_node_set_text_content(HTMX_NODE(title), "A link for a media player");
	ADD(content, title);
	ADD(content, axis_web_page_intro("Open this address in a media player, such as VLC (Media, then Open Network "
		"Stream) or mpv. It plays this one file without logging in to Axis."));

	card = axis_web_storage_card("The link");
	htmx_element_set_id(HTMX_ELEMENT(card), "play-link");
	facts = axis_web_browser_facts_new();
	link = htmx_a_new_with_href(address != NULL ? address : path);
	htmx_element_set_id(HTMX_ELEMENT(link), "play-link-address");
	ADD(link, axis_web_breakable(address != NULL ? address : path));
	axis_web_browser_fact_node(facts, "Address", HTMX_NODE(link));
	axis_web_browser_fact(facts, "Works until", works);
	ADD(card, facts);
	if (address == NULL)
		ADD(card, axis_web_storage_text("help", "Put the address you open Axis at in front of it, for example "
			"https://axis.example.com."));
	ADD(card, axis_web_storage_text("help", "Anyone who has this address can play the file until then, so keep it "
		"to your own devices. Restarting Axis ends every link made before. Axis sends the file as it is on the "
		"disk: the player decides whether it can play it."));
	ADD(content, card);
	return axis_web_page_respond(request, "A link for a media player", HTMX_NODE(content));
}

/* ── Asking whether there is a file to make a link to ───────────── */

typedef struct
{
	AxisWebPreview *owner;		/* owned reference */
	HtmxRequest    *request;	/* owned reference */
	HtmxResponse   *deferred;	/* owned reference */
	gboolean        trial;
	gint64          id;
	gboolean        found;		/* what the thread found */
	GError         *error;
} LinkCheck;

static void
link_check_free(LinkCheck *check)
{
	g_clear_error(&check->error);
	g_object_unref(check->deferred);
	g_object_unref(check->request);
	axis_web_preview_unref(check->owner);
	g_free(check);
}

static void
link_check_thread(
	GTask        *task,
	gpointer      source,
	gpointer      task_data,
	GCancellable *cancellable
){
	LinkCheck *check = task_data;

	check->found = axis_web_preview_qualifies(check->owner, check->trial, check->id, &check->error);
	g_task_return_boolean(task, TRUE);
}

static void
link_check_done(
	GObject      *source,
	GAsyncResult *result,
	gpointer      user_data
){
	LinkCheck *check = user_data;
	AxisWebPreview *self = check->owner;
	g_autoptr(HtmxResponse) response = NULL;

	self->opening--;
	if (check->error != NULL)
		response = axis_web_internal_error(check->request, check->error);
	else if (!check->found)
		response = axis_web_error_respond(check->request, 404, "Not found", check->trial ?
			"There is no kept trial file to make a link to." : "There is no video or audio file here to make a link to.");
	else
		response = build_link_page(self, check->request, check->trial, check->id);
	htmx_response_complete(check->deferred, response);
	link_check_free(check);
}

HtmxResponse *
axis_web_preview_link_page(
	AxisWebPreview *self,
	HtmxRequest    *request,
	gboolean        trial,
	gint64          id
){
	g_autoptr(GTask) task = NULL;
	LinkCheck *check;

	/* A link is signed for something that is there, so that the key is
	 * never a way to sign for anything else; the database is asked on a
	 * thread. */
	check = g_new0(LinkCheck, 1);
	check->owner = axis_web_preview_ref(self);
	check->request = g_object_ref(request);
	check->deferred = htmx_response_new_deferred();
	check->trial = trial;
	check->id = id;
	self->opening++;
	task = g_task_new(NULL, NULL, link_check_done, check);
	g_task_set_task_data(task, check, NULL);
	g_task_run_in_thread(task, link_check_thread);
	return g_object_ref(check->deferred);
}
