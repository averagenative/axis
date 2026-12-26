/*
 * axis-music-player.c - playing an album's songs in the browser, and in
 * another player
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 2; design.md section 9.)  Axis serves no second
 * stream: a song's player points at the file handler that movies use
 * (GET /library/file/:id/play, web/axis-web-preview.c), so the preview's
 * limit of streams at once and its answer (the type of the format, byte
 * ranges, no sniffing) are the songs' too.  Nothing is converted.
 *
 *   GET  /music/albums/:id/songs/:track/player   one song's player, with
 *                                                autoplay, for htmx to put
 *                                                in place of the next one
 *   POST /music/albums/:id/play-list             an .m3u list of the
 *                                                album's songs' links for
 *                                                a media player
 *
 * Both are an administrator's.  A page of players loads no audio until
 * Play is pressed (preload="none").  One song after another is htmx: each
 * player carries hx-trigger="ended" and asks for the next song's player,
 * which takes the place of the placeholder that the page holds for it.
 * There is no script of Axis's own; whether a browser starts the next
 * player by itself is the browser's affair, and where it does not the
 * next player appears ready and the person presses Play.
 */

#include "modules/music/axis-music-private.h"

#include <string.h>

#include "web/axis-web-auth-private.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-private.h"
#include "web/axis-web-storage-private.h"
#include "web/axis-web-text.h"

#define ADD axis_web_storage_add

#define NOT_IN_LIBRARY "Not in the library"

/* ── What an album's songs have ─────────────────────────────────── */

static void
entry_free(AxisMusicSong *song)
{
	axis_web_preview_audio_free(song->audio);
	g_free(song->title);
	g_free(song);
}

void
axis_music_songs_free(AxisMusicSongs *songs)
{
	if (songs == NULL)
		return;
	g_clear_pointer(&songs->entries, g_ptr_array_unref);
	g_free(songs->album);
	g_free(songs->artist);
	g_free(songs);
}

const AxisMusicSong *
axis_music_songs_find(
	const AxisMusicSongs *songs,
	gint64                track_id
){
	guint i;

	for (i = 0; songs != NULL && i < songs->entries->len; i++) {
		const AxisMusicSong *song = g_ptr_array_index(songs->entries, i);

		if (song->track_id == track_id)
			return song;
	}
	return NULL;
}

typedef struct
{
	gint64  track_id;	/* 0 for none */
	gint64  file_id;
	gchar  *rel_path;
	gchar  *codec;
	gchar  *recording;	/* the recording's MusicBrainz id */
	gboolean used;
} FileRow;

static void
file_row_free(FileRow *row)
{
	g_free(row->rel_path);
	g_free(row->codec);
	g_free(row->recording);
	g_free(row);
}

/* The album's present files, one for each song (blocking). */
static gboolean
read_files(
	AxisMusic  *self,
	gint64      album_id,
	GPtrArray **rows,
	GError    **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, album_id);
	const gchar *params[1] = { id };
	AxisDbConn *conn = axis_db_pool_acquire(self->pool, error);
	gboolean ok;
	guint i;

	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_exec(conn, "SELECT m.track_id, m.file_id, lf.rel_path, m.codec, r.mbid FROM music_file m"
		" JOIN library_file lf ON lf.id = m.file_id AND lf.state = 'present'"
		" LEFT JOIN meta_music_recording r ON r.id = m.recording_id"
		" WHERE m.album_id = $1::bigint ORDER BY m.id", 1, params, &result, error);
	axis_db_pool_release(self->pool, conn);
	if (!ok)
		return FALSE;
	*rows = g_ptr_array_new_with_free_func((GDestroyNotify)file_row_free);
	for (i = 0; i < (guint)axis_db_result_get_n_rows(result); i++) {
		FileRow *row = g_new0(FileRow, 1);

		if (!axis_db_result_is_null(result, i, 0))
			axis_db_result_get_int64(result, i, 0, &row->track_id);
		axis_db_result_get_int64(result, i, 1, &row->file_id);
		row->rel_path = g_strdup(axis_db_result_get_text(result, i, 2));
		if (!axis_db_result_is_null(result, i, 3))
			row->codec = g_strdup(axis_db_result_get_text(result, i, 3));
		if (!axis_db_result_is_null(result, i, 4))
			row->recording = g_strdup(axis_db_result_get_text(result, i, 4));
		g_ptr_array_add(*rows, row);
	}
	return TRUE;
}

static FileRow *
file_of(
	GPtrArray                  *rows,
	const AxisMetaMusicTrack   *track
){
	guint i;

	for (i = 0; i < rows->len; i++) {
		FileRow *row = g_ptr_array_index(rows, i);

		if (!row->used && row->track_id == track->id)
			return row;
	}
	for (i = 0; track->recording_mbid != NULL && i < rows->len; i++) {
		FileRow *row = g_ptr_array_index(rows, i);

		if (!row->used && row->track_id == 0 && g_strcmp0(row->recording, track->recording_mbid) == 0)
			return row;
	}
	return NULL;
}

AxisMusicSongs *
axis_music_songs_load(
	AxisMusic                  *self,
	gint64                      album_id,
	const gchar                *album,
	const gchar                *artist,
	const AxisMetaMusicRelease *release,
	gboolean                    players,
	GError                    **error
){
	g_autoptr(GPtrArray) rows = NULL;
	AxisMusicSongs *songs;
	guint i;
	guint j;

	if (!read_files(self, album_id, &rows, error))
		return NULL;
	songs = g_new0(AxisMusicSongs, 1);
	songs->album = g_strdup(album);
	songs->artist = g_strdup(artist);
	songs->entries = g_ptr_array_new_with_free_func((GDestroyNotify)entry_free);
	for (i = 0; release != NULL && release->media != NULL && i < release->media->len; i++) {
		const AxisMetaMusicMedium *medium = g_ptr_array_index(release->media, i);

		for (j = 0; medium->tracks != NULL && j < medium->tracks->len; j++) {
			const AxisMetaMusicTrack *track = g_ptr_array_index(medium->tracks, j);
			FileRow *row = file_of(rows, track);
			AxisMusicSong *song;

			if (row == NULL)
				continue;
			row->used = TRUE;
			song = g_new0(AxisMusicSong, 1);
			song->track_id = track->id;
			song->file_id = row->file_id;
			song->title = g_strdup(track->title != NULL ? track->title : track->recording_title);
			song->length_ms = track->length_ms > 0 ? track->length_ms : track->recording_length_ms;
			/* Whether a browser plays it, from what the probe holds. */
			if (players)
				song->audio = axis_web_preview_audio_collect(self->preview, row->file_id, row->rel_path, row->codec);
			g_ptr_array_add(songs->entries, song);
		}
	}
	return songs;
}

/* The song after @index that is in the library, or %NULL. */
static const AxisMusicSong *
next_of(
	const AxisMusicSongs *songs,
	guint                 index
){
	guint i;

	for (i = index + 1; i < songs->entries->len; i++) {
		const AxisMusicSong *song = g_ptr_array_index(songs->entries, i);

		if (song->audio != NULL && song->audio->plays)
			return song;
	}
	return NULL;
}

/* ── The player ─────────────────────────────────────────────────── */

static gchar *
player_id(gint64 track_id)
{
	return g_strdup_printf("player-%" G_GINT64_FORMAT, track_id);
}

/* One song's player: with the way to the next one, which htmx asks for when
 * this one ends. */
static HtmxNode *
make_player(
	gint64                album_id,
	const AxisMusicSongs *songs,
	guint                 index,
	gboolean              autoplay
){
	const AxisMusicSong *song = g_ptr_array_index(songs->entries, index);
	const AxisMusicSong *next = next_of(songs, index);
	g_autofree gchar *id = player_id(song->track_id);
	HtmxNode *node = axis_web_preview_audio_player(song->audio, id, autoplay);

	if (next != NULL) {
		g_autofree gchar *get = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/songs/%" G_GINT64_FORMAT
			"/player", album_id, next->track_id);
		g_autofree gchar *target = g_strdup_printf("#player-%" G_GINT64_FORMAT, next->track_id);

		htmx_element_set_attribute(HTMX_ELEMENT(node), "hx-trigger", "ended");
		htmx_element_set_attribute(HTMX_ELEMENT(node), "hx-get", get);
		htmx_element_set_attribute(HTMX_ELEMENT(node), "hx-target", target);
		htmx_element_set_attribute(HTMX_ELEMENT(node), "hx-swap", "outerHTML");
	}
	return node;
}

/* A placeholder is the same element: it is the player of that song until
 * the one before it ends, and the response takes its place. */

HtmxNode *
axis_music_songs_cell(
	HtmxRequest          *request,
	gint64                album_id,
	const AxisMusicSongs *songs,
	gint64                track_id
){
	HtmxNode *cell = HTMX_NODE(htmx_td_new());
	const AxisMusicSong *song = axis_music_songs_find(songs, track_id);
	guint index = 0;
	guint i;

	if (song == NULL) {
		HtmxSpan *none = htmx_span_new();

		htmx_node_set_text_content(HTMX_NODE(none), NOT_IN_LIBRARY);
		ADD(cell, none);
		return cell;
	}
	if (!axis_web_request_is_admin(request) || song->audio == NULL) {
		HtmxSpan *have = htmx_span_new();

		htmx_node_set_text_content(HTMX_NODE(have), "In the library");
		ADD(cell, have);
		return cell;
	}
	for (i = 0; i < songs->entries->len; i++) {
		if (g_ptr_array_index(songs->entries, i) == song)
			index = i;
	}
	if (song->audio->note != NULL) {
		HtmxP *note = htmx_p_new();

		htmx_element_add_class(HTMX_ELEMENT(note), "notice");
		htmx_element_add_class(HTMX_ELEMENT(note), "notice-warning");
		htmx_node_set_text_content(HTMX_NODE(note), song->audio->note);
		ADD(cell, note);
	}
	if (song->audio->plays)
		ADD(cell, make_player(album_id, songs, index, FALSE));
	{
		HtmxNode *form = axis_web_preview_audio_link_form(request, song->audio);

		if (form != NULL && (!song->audio->plays || song->audio->note != NULL))
			ADD(cell, form);
		else if (form != NULL)
			g_object_unref(form);
	}
	return cell;
}

typedef struct
{
	gint64          album_id;
	gint64          track_id;
	AxisMusicSongs *songs;
	gboolean        found;
	GError         *error;
} PlayerWork;

static void
player_work_free(gpointer data)
{
	PlayerWork *work = data;

	axis_music_songs_free(work->songs);
	g_clear_error(&work->error);
	g_free(work);
}

/* The album's songs against the release they are counted against. */
static gboolean
load_for_album(
	AxisMusic       *self,
	gint64           album_id,
	AxisMusicSongs **songs,
	gboolean        *found,
	GError         **error
){
	g_autoptr(AxisAlbumFacts) facts = NULL;
	g_autoptr(GPtrArray) releases = NULL;
	const AxisMetaMusicRelease *counted = NULL;
	gint64 want;
	guint i;

	*found = FALSE;
	*songs = NULL;
	if (!axis_music_get(self, album_id, &facts, error))
		return FALSE;
	if (facts == NULL)
		return TRUE;
	if (!axis_meta_music_load_releases(self->meta, facts->title_id, TRUE, &releases, error))
		return FALSE;
	want = axis_album_counted_release(facts);
	for (i = 0; want != 0 && i < releases->len; i++) {
		const AxisMetaMusicRelease *release = g_ptr_array_index(releases, i);

		if (release->id == want)
			counted = release;
	}
	*found = TRUE;
	*songs = axis_music_songs_load(self, album_id, facts->title, facts->artist, counted, TRUE, error);
	return *songs != NULL;
}

static void
player_run(
	AxisMusic *self,
	gpointer   data
){
	PlayerWork *work = data;

	(void)load_for_album(self, work->album_id, &work->songs, &work->found, &work->error);
}

static HtmxResponse *
player_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	PlayerWork *work = data;
	const AxisMusicSong *song;
	g_autoptr(HtmxNode) player = NULL;
	g_autofree gchar *markup = NULL;
	HtmxResponse *response;
	guint i;

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (!work->found)
		return axis_web_error_respond(request, 404, "Not found", "There is no such album in Music.");
	song = axis_music_songs_find(work->songs, work->track_id);
	if (song == NULL || song->audio == NULL || !song->audio->plays)
		return axis_web_error_respond(request, 404, "Not found", "This song has no file Axis can play here.");
	for (i = 0; i < work->songs->entries->len; i++) {
		if (g_ptr_array_index(work->songs->entries, i) == song)
			break;
	}
	player = make_player(work->album_id, work->songs, i, TRUE);
	markup = htmx_element_render(HTMX_ELEMENT(player));
	response = htmx_response_new();
	htmx_response_set_content(response, markup);
	htmx_response_set_content_type(response, "text/html; charset=utf-8");
	htmx_response_add_header(response, "Vary", "HX-Request, HX-History-Restore-Request");
	htmx_response_add_header(response, "Cache-Control", "no-store");
	return response;
}

static HtmxResponse *
handle_player(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	PlayerWork *work;
	const gchar *album = g_hash_table_lookup(params, "id");
	const gchar *track = g_hash_table_lookup(params, "track");
	gint64 album_id = album != NULL && album[0] != '\0' && strspn(album, "0123456789") == strlen(album) &&
		strlen(album) < 18 ? g_ascii_strtoll(album, NULL, 10) : 0;
	gint64 track_id = track != NULL && track[0] != '\0' && strspn(track, "0123456789") == strlen(track) &&
		strlen(track) < 18 ? g_ascii_strtoll(track, NULL, 10) : 0;

	if (album_id <= 0 || track_id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	work = g_new0(PlayerWork, 1);
	work->album_id = album_id;
	work->track_id = track_id;
	return axis_music_web_dispatch(user_data, request, player_run, player_done, work, player_work_free);
}

/* ── Play in another player ─────────────────────────────────────── */

/* @text on one line: no control character, so that no title can add a line
 * to the list. */
static gchar *
one_line(const gchar *text)
{
	gchar *copy = g_strdup(text != NULL ? text : "");
	gchar *p;

	for (p = copy; *p != '\0'; p++) {
		if ((guchar)*p < 0x20 || *p == 0x7f)
			*p = ' ';
	}
	return g_strstrip(copy);
}

static HtmxResponse *
list_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	PlayerWork *work = data;
	g_autoptr(GString) list = g_string_new("#EXTM3U\n");
	g_autoptr(GBytes) bytes = NULL;
	g_autofree gchar *name = NULL;
	g_autofree gchar *file = NULL;
	g_autofree gchar *disposition = NULL;
	g_autofree gchar *label = NULL;
	HtmxResponse *response;
	guint made = 0;
	guint i;

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (!work->found)
		return axis_web_error_respond(request, 404, "Not found", "There is no such album in Music.");
	for (i = 0; i < work->songs->entries->len; i++) {
		const AxisMusicSong *song = g_ptr_array_index(work->songs->entries, i);
		g_autofree gchar *address = NULL;
		g_autofree gchar *title = NULL;
		g_autofree gchar *artist = NULL;

		if (song->audio == NULL)
			continue;
		address = axis_web_preview_play_address(self->preview, request, song->file_id);
		if (address == NULL)
			return axis_web_error_respond(request, 400, "Cannot make the list", "The address you opened Axis at "
				"cannot be written into a link for a media player. Open Axis at its usual address and try again.");
		title = one_line(song->title);
		artist = one_line(work->songs->artist);
		g_string_append_printf(list, "#EXTINF:%" G_GINT64_FORMAT ",%s%s%s\n%s\n",
			song->length_ms > 0 ? (song->length_ms + 500) / 1000 : (gint64)-1, artist, artist[0] != '\0' ? " - " : "",
			title, address);
		made++;
	}
	if (made == 0)
		return axis_web_error_respond(request, 409, "Nothing to play", "None of this album's songs has a file in the "
			"library yet.");
	label = one_line(work->songs->album);
	axis_web_storage_audit(request, "made a list of links for a media player to the %u songs of the album %" G_GINT64_FORMAT
		" in the library,", made, work->album_id);
	name = g_strconcat(label[0] != '\0' ? label : "album", ".m3u", NULL);
	disposition = axis_web_preview_disposition(name);
	response = htmx_response_new();
	htmx_response_set_content(response, list->str);
	htmx_response_set_content_type(response, "audio/x-mpegurl; charset=utf-8");
	htmx_response_add_header(response, "Content-Disposition", disposition);
	htmx_response_add_header(response, "Cache-Control", "no-store");
	htmx_response_add_header(response, "X-Content-Type-Options", "nosniff");
	return response;
}

static HtmxResponse *
handle_list(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	PlayerWork *work;
	const gchar *album = g_hash_table_lookup(params, "id");
	gint64 album_id = album != NULL && album[0] != '\0' && strspn(album, "0123456789") == strlen(album) &&
		strlen(album) < 18 ? g_ascii_strtoll(album, NULL, 10) : 0;
	AxisMusic *self = user_data;

	if (album_id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	if (self->preview == NULL)
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	work = g_new0(PlayerWork, 1);
	work->album_id = album_id;
	return axis_music_web_dispatch(self, request, player_run, list_done, work, player_work_free);
}

void
axis_music_player_register(
	AxisMusic *self,
	AxisWeb   *web
){
	axis_web_route_full(web, HTMX_METHOD_GET, "/music/albums/:id/songs/:track/player", AXIS_WEB_ROUTE_ADMIN,
		handle_player, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/music/albums/:id/play-list", AXIS_WEB_ROUTE_ADMIN, handle_list,
		self);
}
