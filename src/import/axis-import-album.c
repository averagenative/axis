/*
 * axis-import-album.c - the run of an album: the audio files of a download,
 * and its owner's decision on them, as plans of the files to file
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 1c.)  An owner with album_decide() (the Music
 * module) imports a download of an album as a whole: the run walks it as
 * every run does (axis-import-walk.c: no link is followed, no archive is
 * unpacked, at most AXIS_IMPORT_WALK_DEPTH levels and AXIS_IMPORT_MAX_FILES
 * files), gives every file whose name is an audio file's the kind
 * AXIS_IMPORT_FILE_AUDIO, probes those, and asks the owner what becomes of
 * the download.  The owner matches the files to a release of the album and
 * answers with the files to file, each with the folders and the name it
 * goes to (made from the album's metadata, never from the download), or a
 * hold for a person, or a refusal.  The files it takes are then placed file
 * by file as a series' episodes are (run_units() in axis-import-run.c),
 * through the volume write layer and never over a file.
 *
 * What blocks, and whether a person may import it anyway:
 *
 *  - a hold (the owner's code, "music_part", "music_near"): yes, and the
 *    owner is asked again with the code among the overrides.
 *  - nothing_wanted (the album has every song the download holds): no.
 *  - a refusal ends the import dismissed with the reason "refused": the
 *    follow-up of the acquisition layer puts the release on the album's
 *    blocklist and looks for the next best (axis-acquire-follow.c).
 */

#include "import/axis-import-private.h"

#include <string.h>

#include <json-glib/json-glib.h>

/* The extensions of the audio files the run of an album reads. */
static const gchar *const audio_extensions[] = {
	".flac", ".mp3", ".m4a", ".aac", ".alac", ".ogg", ".oga", ".opus", ".wav", ".wv", ".ape", ".aif", ".aiff",
	".wma", ".mka", NULL
};

gboolean
axis_import_audio_extension(
	const gchar *name,
	gsize        length
){
	g_autofree gchar *ext = NULL;
	guint i;

	if (name == NULL)
		return FALSE;
	ext = axis_import_extension(name, length);
	if (ext == NULL)
		return FALSE;
	for (i = 0; audio_extensions[i] != NULL; i++) {
		if (strcmp(ext, audio_extensions[i]) == 0)
			return TRUE;
	}
	return FALSE;
}

void
axis_import_album_track_free(AxisImportAlbumTrack *track)
{
	if (track == NULL)
		return;
	axis_import_unit_free(track->unit);
	g_free(track->quality_text);
	g_free(track);
}

void
axis_import_replace_offer_free(AxisImportReplaceOffer *offer)
{
	if (offer == NULL)
		return;
	g_free(offer->label);
	g_free(offer->href);
	g_free(offer->text);
	g_free(offer);
}

void
axis_import_album_verdict_init(AxisImportAlbumVerdict *verdict)
{
	memset(verdict, 0, sizeof(*verdict));
	verdict->tracks = g_ptr_array_new_with_free_func((GDestroyNotify)axis_import_album_track_free);
}

void
axis_import_album_verdict_clear(AxisImportAlbumVerdict *verdict)
{
	if (verdict == NULL)
		return;
	g_clear_pointer(&verdict->tracks, g_ptr_array_unref);
	g_clear_pointer(&verdict->text, g_free);
	g_clear_pointer(&verdict->record, g_free);
	memset(verdict, 0, sizeof(*verdict));
}

/* What the probe read, kept with the file's row. */

/* The texts of the tags the owner reads, by their names in the row. */
typedef struct
{
	const gchar *name;
	gsize        offset;
} TagText;

static const TagText tag_texts[] = {
	{ "title", G_STRUCT_OFFSET(AxisMediaMusicTags, title) },
	{ "artist", G_STRUCT_OFFSET(AxisMediaMusicTags, artist) },
	{ "album_artist", G_STRUCT_OFFSET(AxisMediaMusicTags, album_artist) },
	{ "album", G_STRUCT_OFFSET(AxisMediaMusicTags, album) },
	{ "date", G_STRUCT_OFFSET(AxisMediaMusicTags, date) },
	{ "original_date", G_STRUCT_OFFSET(AxisMediaMusicTags, original_date) },
	{ "isrc", G_STRUCT_OFFSET(AxisMediaMusicTags, isrc) },
	{ "release_id", G_STRUCT_OFFSET(AxisMediaMusicTags, release_id) },
	{ "release_group_id", G_STRUCT_OFFSET(AxisMediaMusicTags, release_group_id) },
	{ "recording_id", G_STRUCT_OFFSET(AxisMediaMusicTags, recording_id) },
	{ "release_track_id", G_STRUCT_OFFSET(AxisMediaMusicTags, release_track_id) },
	{ "artist_id", G_STRUCT_OFFSET(AxisMediaMusicTags, artist_id) },
	{ "album_artist_id", G_STRUCT_OFFSET(AxisMediaMusicTags, album_artist_id) }
};

#define TAG_TEXT(tags, i) (*(gchar **)(gpointer)((guint8 *)(tags) + tag_texts[i].offset))

gchar *
axis_import_album_media_json(const AxisMediaInfo *media)
{
	g_autoptr(JsonBuilder) builder = NULL;
	g_autoptr(JsonGenerator) generator = NULL;
	g_autoptr(JsonNode) root = NULL;
	const AxisMediaMusicTags *tags;
	guint i;

	if (media == NULL || g_strcmp0(media->status, "ok") != 0)
		return NULL;
	tags = &media->music;
	builder = json_builder_new();
	json_builder_begin_object(builder);
#define NUMBER(key, value) \
	G_STMT_START { json_builder_set_member_name(builder, key); json_builder_add_int_value(builder, value); } G_STMT_END
	NUMBER("duration_ms", media->duration_ms);
	NUMBER("audio_streams", media->audio_streams);
	NUMBER("channels", media->audio_channels);
	NUMBER("sample_rate", media->audio_sample_rate);
	NUMBER("bit_depth", media->audio_bit_depth);
	NUMBER("lossless", media->audio_lossless);
	NUMBER("bitrate", media->audio_bitrate_total);
	NUMBER("track", tags->track);
	NUMBER("track_total", tags->track_total);
	NUMBER("disc", tags->disc);
	NUMBER("disc_total", tags->disc_total);
#undef NUMBER
	if (media->audio_codec != NULL && strlen(media->audio_codec) <= 60) {
		json_builder_set_member_name(builder, "codec");
		json_builder_add_string_value(builder, media->audio_codec);
	}
	for (i = 0; i < G_N_ELEMENTS(tag_texts); i++) {
		const gchar *value = TAG_TEXT(tags, i);

		if (value == NULL || strlen(value) > AXIS_PROBE_MUSIC_VALUE_BYTES || !g_utf8_validate(value, -1, NULL))
			continue;
		json_builder_set_member_name(builder, tag_texts[i].name);
		json_builder_add_string_value(builder, value);
	}
	json_builder_end_object(builder);
	root = json_builder_get_root(builder);
	generator = json_generator_new();
	json_generator_set_root(generator, root);
	return json_generator_to_data(generator, NULL);
}

/* A number of @object, or @otherwise when it has none in [@low, @high]. */
static gint64
json_number(
	JsonObject  *object,
	const gchar *key,
	gint64       low,
	gint64       high,
	gint64       otherwise
){
	JsonNode *node = json_object_get_member(object, key);
	gint64 value;

	if (node == NULL || json_node_get_value_type(node) != G_TYPE_INT64)
		return otherwise;
	value = json_node_get_int(node);
	return value >= low && value <= high ? value : otherwise;
}

/* A text of @object, or %NULL when it has none that keeps the probe's
 * bounds. */
static gchar *
json_text(
	JsonObject  *object,
	const gchar *key,
	gsize        max
){
	JsonNode *node = json_object_get_member(object, key);
	const gchar *value;

	if (node == NULL || json_node_get_value_type(node) != G_TYPE_STRING)
		return NULL;
	value = json_node_get_string(node);
	if (value == NULL || strlen(value) > max || !g_utf8_validate(value, -1, NULL))
		return NULL;
	return g_strdup(value);
}

AxisMediaInfo *
axis_import_album_media_read(const gchar *json)
{
	g_autoptr(JsonParser) parser = NULL;
	AxisMediaInfo *media;
	AxisMediaMusicTags *tags;
	JsonObject *object;
	JsonNode *root;
	guint i;

	if (json == NULL || json[0] == '\0')
		return NULL;
	parser = json_parser_new();
	if (!json_parser_load_from_data(parser, json, -1, NULL))
		return NULL;
	root = json_parser_get_root(parser);
	if (root == NULL || !JSON_NODE_HOLDS_OBJECT(root))
		return NULL;
	object = json_node_get_object(root);
	media = axis_media_info_new();
	tags = &media->music;
	media->status = g_strdup("ok");
	media->duration_ms = json_number(object, "duration_ms", -1, G_MAXINT64, -1);
	media->audio_streams = (gint)json_number(object, "audio_streams", 0, 10000, 0);
	media->audio_channels = (gint)json_number(object, "channels", 0, 1000, 0);
	media->audio_sample_rate = (gint)json_number(object, "sample_rate", 0, 100000000, 0);
	media->audio_bit_depth = (gint)json_number(object, "bit_depth", 0, 64, 0);
	media->audio_lossless = (gint)json_number(object, "lossless", -1, 1, -1);
	media->audio_bitrate_total = json_number(object, "bitrate", -1, G_MAXINT64, -1);
	media->audio_codec = json_text(object, "codec", 60);
	tags->track = (gint)json_number(object, "track", AXIS_PROBE_UNKNOWN, AXIS_PROBE_MUSIC_NUMBER_MAX, AXIS_PROBE_UNKNOWN);
	tags->track_total = (gint)json_number(object, "track_total", AXIS_PROBE_UNKNOWN, AXIS_PROBE_MUSIC_NUMBER_MAX,
		AXIS_PROBE_UNKNOWN);
	tags->disc = (gint)json_number(object, "disc", AXIS_PROBE_UNKNOWN, AXIS_PROBE_MUSIC_NUMBER_MAX, AXIS_PROBE_UNKNOWN);
	tags->disc_total = (gint)json_number(object, "disc_total", AXIS_PROBE_UNKNOWN, AXIS_PROBE_MUSIC_NUMBER_MAX,
		AXIS_PROBE_UNKNOWN);
	for (i = 0; i < G_N_ELEMENTS(tag_texts); i++)
		TAG_TEXT(tags, i) = json_text(object, tag_texts[i].name, AXIS_PROBE_MUSIC_VALUE_BYTES);
	return media;
}

void
axis_import_album_kinds(GPtrArray *found)
{
	guint i;

	for (i = 0; i < found->len; i++) {
		AxisImportFound *f = g_ptr_array_index(found, i);

		if (f->type == AXIS_IMPORT_FOUND_FILE && f->kind == AXIS_IMPORT_FILE_OTHER && f->name != NULL &&
		    axis_import_audio_extension(f->name, strlen(f->name)))
			f->kind = AXIS_IMPORT_FILE_AUDIO;
	}
}

static AxisImportFound *
found_at(
	GPtrArray *found,
	gint       position
){
	guint i;

	for (i = 0; i < found->len; i++) {
		AxisImportFound *f = g_ptr_array_index(found, i);

		if (f->position == position)
			return f;
	}
	return NULL;
}

/* Every audio file not taken gets @code's reason (none for a file taken). */
static void
mark_audio(
	GPtrArray   *found,
	const gchar *code,
	gboolean     overridable,
	const gchar *text
){
	guint i;

	for (i = 0; i < found->len; i++) {
		AxisImportFound *f = g_ptr_array_index(found, i);

		if (f->kind != AXIS_IMPORT_FILE_AUDIO || f->accepted)
			continue;
		axis_import_found_reason(f, code, overridable, "%s", text);
	}
}

void
axis_import_album_decide(
	const AxisImportExpect *expect,
	GPtrArray              *found,
	AxisImportUnitsVerdict *verdict
){
	g_autoptr(GArray) files = g_array_new(FALSE, TRUE, sizeof(AxisImportAlbumFile));
	g_autoptr(GPtrArray) shown = g_ptr_array_new_with_free_func(g_free);
	AxisImportAlbumVerdict said;
	guint i;

	memset(verdict, 0, sizeof(*verdict));
	verdict->plans = g_ptr_array_new_with_free_func((GDestroyNotify)axis_import_plan_free);
	verdict->blockers = g_ptr_array_new_with_free_func((GDestroyNotify)axis_import_reason_free);
	for (i = 0; i < found->len; i++) {
		AxisImportFound *f = g_ptr_array_index(found, i);
		AxisImportAlbumFile file;

		f->unit_of = -1;
		f->role = NULL;
		f->accepted = FALSE;
		g_clear_pointer(&f->reasons, g_ptr_array_unref);
		if (f->type != AXIS_IMPORT_FOUND_FILE || f->kind == AXIS_IMPORT_FILE_IGNORED)
			continue;
		memset(&file, 0, sizeof(file));
		file.position = f->position;
		file.kind = f->kind;
		/* (As text to read: the owner never builds a name from them.) */
		g_ptr_array_add(shown, g_utf8_make_valid(f->dir != NULL ? f->dir : "", -1));
		file.dir = g_ptr_array_index(shown, shown->len - 1);
		g_ptr_array_add(shown, g_utf8_make_valid(f->name != NULL ? f->name : "", -1));
		file.name = g_ptr_array_index(shown, shown->len - 1);
		file.size = f->size;
		file.probed = f->probed;
		file.probe_ok = f->probe_ok;
		file.probe_text = f->probe_text;
		file.media = f->media;
		g_array_append_val(files, file);
	}
	axis_import_album_verdict_init(&said);
	expect->owner->album_decide(expect->owner_data, expect->target, (const AxisImportAlbumFile *)(gpointer)files->data,
		files->len, expect->overrides, &said);
	verdict->left = said.left;
	verdict->record = g_steal_pointer(&said.record);
	if (said.outcome == AXIS_IMPORT_ALBUM_TAKE) {
		for (i = 0; i < said.tracks->len; i++) {
			AxisImportAlbumTrack *track = g_ptr_array_index(said.tracks, i);
			AxisImportFound *f = found_at(found, track->position);
			AxisImportPlan *plan;

			/* (Only an audio file, once, with every name it goes to.) */
			if (f == NULL || f->kind != AXIS_IMPORT_FILE_AUDIO || f->accepted || track->unit == NULL ||
			    track->unit->album_artist == NULL || track->unit->album_folder == NULL ||
			    track->unit->album_file == NULL)
				continue;
			f->role = "track";
			f->accepted = TRUE;
			plan = g_new0(AxisImportPlan, 1);
			plan->found = f;
			plan->unit = g_steal_pointer(&track->unit);
			plan->quality = AXIS_QUALITY_UNKNOWN;
			plan->quality_text = g_steal_pointer(&track->quality_text);
			/* (A person confirmed that it replaces these.) */
			plan->upgrade = expect->target->album_replace && plan->unit->existing->len > 0;
			g_ptr_array_add(verdict->plans, plan);
		}
		if (verdict->plans->len > 0) {
			mark_audio(found, "album_has", FALSE, "Left in the download: the album has this song already.");
			axis_import_album_verdict_clear(&said);
			return;
		}
		/* (An owner that took nothing: nothing to import.) */
		g_free(said.text);
		said.text = g_strdup("No file of the download is a song the album lacks.");
		said.outcome = AXIS_IMPORT_ALBUM_BLOCK;
		said.code = "nothing_wanted";
	}
	if (said.outcome == AXIS_IMPORT_ALBUM_REFUSE) {
		verdict->refused = TRUE;
		verdict->code = "refused";
		verdict->summary = g_strdup(said.text != NULL ? said.text : "The download is not this album.");
		mark_audio(found, "refused", FALSE, verdict->summary);
		axis_import_album_verdict_clear(&said);
		return;
	}
	verdict->blocked = TRUE;
	verdict->code = said.code != NULL ? said.code : "nothing_wanted";
	verdict->summary = g_strdup(said.text != NULL ? said.text : "No file of the download can be filed.");
	g_ptr_array_add(verdict->blockers, axis_import_reason_new(verdict->code, verdict->summary,
		said.outcome == AXIS_IMPORT_ALBUM_HOLD));
	mark_audio(found, verdict->code, said.outcome == AXIS_IMPORT_ALBUM_HOLD, verdict->summary);
	axis_import_album_verdict_clear(&said);
}
