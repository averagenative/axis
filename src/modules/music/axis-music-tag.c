/*
 * axis-music-tag.c - a song's tags, written with ffmpeg into a new file and
 * proven before the file is used
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * See axis-music-tag.h and design.md section 8.  The keys come from the
 * tables below and nowhere else; each value is cleaned and goes into the one
 * argument "key=value" after -metadata, so that nothing from MusicBrainz is
 * ever read as an option or a name, and nothing passes through a shell
 * (axis_probe_run() executes the command as an array).  The download's file
 * and the written one reach ffmpeg and ffprobe as descriptors 3 and 4 only,
 * under the probe profile of the helpers' sandbox.
 */

#include "modules/music/axis-music-tag.h"

#include <string.h>

#include "probe/axis-probe-json.h"

/* The most ffmpeg's lines of hashes may take. */
#define HASH_CAP AXIS_MUSIC_TAG_HASH_CAP

/* The containers' demuxers ffmpeg and ffprobe may use here (the MP4 one is
 * named "mov,mp4,m4a,3gp,3g2,mj2", which "mov" matches). */
#define FORMATS "mp3,flac,ogg,mov"

/* The start of an audio stream, and its duration, are the same to within
 * these, in seconds (the same ffprobe reads both files). */
#define START_SLACK 0.001
#define DURATION_SLACK 0.005

void
axis_music_tag_fields_clear(AxisMusicTagFields *fields)
{
	g_free(fields->title);
	g_free(fields->artist);
	g_free(fields->album_artist);
	g_free(fields->album);
	g_free(fields->date);
	g_free(fields->original_date);
	g_free(fields->release_id);
	g_free(fields->group_id);
	g_free(fields->recording_id);
	g_free(fields->release_track_id);
	g_free(fields->artist_id);
	g_free(fields->album_artist_id);
	g_free(fields->release_type);
	g_free(fields->release_status);
	g_free(fields->media);
	g_free(fields->barcode);
	g_free(fields->catalogue);
	g_free(fields->label);
	memset(fields, 0, sizeof(*fields));
}

/* ── Values ─────────────────────────────────────────────────────── */

static gboolean
dropped(gunichar c)
{
	/* C0, DEL and C1; the bidirectional marks, embeddings, overrides and
	 * isolates. */
	return c < 0x20 || c == 0x7f || (c >= 0x80 && c <= 0x9f) || c == 0x061c || c == 0x200e || c == 0x200f ||
		(c >= 0x202a && c <= 0x202e) || (c >= 0x2066 && c <= 0x2069);
}

gchar *
axis_music_tag_clean(const gchar *value)
{
	GString *out;
	const gchar *p;

	if (value == NULL || !g_utf8_validate(value, -1, NULL))
		return NULL;
	out = g_string_new(NULL);
	for (p = value; *p != '\0'; p = g_utf8_next_char(p)) {
		gunichar c = g_utf8_get_char(p);
		gsize n = (gsize)(g_utf8_next_char(p) - p);

		if (dropped(c))
			continue;
		if (out->len + n > AXIS_MUSIC_TAG_VALUE_MAX)
			break;
		g_string_append_len(out, p, (gssize)n);
	}
	g_strstrip(out->str);
	out->len = strlen(out->str);
	if (out->len == 0) {
		g_string_free(out, TRUE);
		return NULL;
	}
	return g_string_free(out, FALSE);
}

gboolean
axis_music_tag_uuid_valid(const gchar *text)
{
	guint i;

	if (text == NULL || strlen(text) != 36)
		return FALSE;
	for (i = 0; i < 36; i++) {
		if (i == 8 || i == 13 || i == 18 || i == 23) {
			if (text[i] != '-')
				return FALSE;
		} else if (!g_ascii_isxdigit(text[i]) || g_ascii_isupper(text[i])) {
			return FALSE;
		}
	}
	return TRUE;
}

static gboolean
digits(
	const gchar *text,
	guint        n
){
	guint i;

	for (i = 0; i < n; i++) {
		if (!g_ascii_isdigit(text[i]))
			return FALSE;
	}
	return TRUE;
}

gboolean
axis_music_tag_date_valid(const gchar *text)
{
	gsize n;
	gint month;
	gint day;

	if (text == NULL)
		return FALSE;
	n = strlen(text);
	if ((n != 4 && n != 7 && n != 10) || !digits(text, 4) || text[0] == '0')
		return FALSE;
	if (n == 4)
		return TRUE;
	if (text[4] != '-' || !digits(text + 5, 2))
		return FALSE;
	month = (text[5] - '0') * 10 + (text[6] - '0');
	if (month < 1 || month > 12)
		return FALSE;
	if (n == 7)
		return TRUE;
	if (text[7] != '-' || !digits(text + 8, 2))
		return FALSE;
	day = (text[8] - '0') * 10 + (text[9] - '0');
	return day >= 1 && day <= 31;
}

/* ── The keys of each container ─────────────────────────────────── */

typedef enum
{
	F_TITLE,
	F_ARTIST,
	F_ALBUM_ARTIST,
	F_ALBUM,
	F_TRACK,		/* "4", or "4/9" with @slash */
	F_TRACK_TOTAL,
	F_DISC,
	F_DISC_TOTAL,
	F_DATE,			/* YYYY-MM cut to YYYY with @year_or_day */
	F_ORIGINAL,
	F_ORIGINAL_YEAR,
	F_RELEASE_ID,
	F_GROUP_ID,
	F_RECORDING_ID,
	F_RELEASE_TRACK_ID,
	F_ARTIST_ID,
	F_ALBUM_ARTIST_ID,
	F_RELEASE_TYPE,
	F_RELEASE_STATUS,
	F_MEDIA,
	F_BARCODE,
	F_CATALOGUE,
	F_LABEL,
	F_COMPILATION,
	F_CLEAR			/* always cleared */
} Field;

typedef struct
{
	const gchar *key;
	Field        field;
	/* A field without a value is cleared (an id, a release fact); the
	 * titles, artists, numbers and dates are kept as the file has them. */
	gboolean     clear;
} Key;

/* ID3v2.3 (ffmpeg's names: title is TIT2, album_artist TPE2, publisher
 * TPUB; another name is a TXXX frame of that description, but for the
 * four-letter frame names TORY, TDOR and TMED). */
static const Key mp3_keys[] = {
	{ "title", F_TITLE, FALSE },
	{ "artist", F_ARTIST, FALSE },
	{ "album_artist", F_ALBUM_ARTIST, FALSE },
	{ "album", F_ALBUM, FALSE },
	{ "track", F_TRACK, FALSE },
	{ "disc", F_DISC, FALSE },
	{ "date", F_DATE, FALSE },
	{ "TORY", F_ORIGINAL_YEAR, FALSE },
	{ "TDOR", F_CLEAR, TRUE },
	{ "MusicBrainz Album Id", F_RELEASE_ID, TRUE },
	{ "MusicBrainz Release Group Id", F_GROUP_ID, TRUE },
	{ "MusicBrainz Track Id", F_RECORDING_ID, TRUE },
	{ "MusicBrainz Release Track Id", F_RELEASE_TRACK_ID, TRUE },
	{ "MusicBrainz Artist Id", F_ARTIST_ID, TRUE },
	{ "MusicBrainz Album Artist Id", F_ALBUM_ARTIST_ID, TRUE },
	{ "MusicBrainz Album Type", F_RELEASE_TYPE, TRUE },
	{ "MusicBrainz Album Status", F_RELEASE_STATUS, TRUE },
	{ "TMED", F_MEDIA, TRUE },
	{ "BARCODE", F_BARCODE, TRUE },
	{ "CATALOGNUMBER", F_CATALOGUE, TRUE },
	{ "publisher", F_LABEL, TRUE },
};

/* Vorbis comments (ffmpeg's names: album_artist is ALBUMARTIST, track
 * TRACKNUMBER, disc DISCNUMBER). */
static const Key vorbis_keys[] = {
	{ "title", F_TITLE, FALSE },
	{ "artist", F_ARTIST, FALSE },
	{ "album_artist", F_ALBUM_ARTIST, FALSE },
	{ "album", F_ALBUM, FALSE },
	{ "track", F_TRACK, FALSE },
	{ "TRACKTOTAL", F_TRACK_TOTAL, FALSE },
	{ "TOTALTRACKS", F_TRACK_TOTAL, FALSE },
	{ "disc", F_DISC, FALSE },
	{ "DISCTOTAL", F_DISC_TOTAL, FALSE },
	{ "TOTALDISCS", F_DISC_TOTAL, FALSE },
	{ "date", F_DATE, FALSE },
	{ "ORIGINALDATE", F_ORIGINAL, FALSE },
	{ "MUSICBRAINZ_ALBUMID", F_RELEASE_ID, TRUE },
	{ "MUSICBRAINZ_RELEASEGROUPID", F_GROUP_ID, TRUE },
	{ "MUSICBRAINZ_TRACKID", F_RECORDING_ID, TRUE },
	{ "MUSICBRAINZ_RELEASETRACKID", F_RELEASE_TRACK_ID, TRUE },
	{ "MUSICBRAINZ_ARTISTID", F_ARTIST_ID, TRUE },
	{ "MUSICBRAINZ_ALBUMARTISTID", F_ALBUM_ARTIST_ID, TRUE },
	{ "RELEASETYPE", F_RELEASE_TYPE, TRUE },
	{ "RELEASESTATUS", F_RELEASE_STATUS, TRUE },
	{ "MEDIA", F_MEDIA, TRUE },
	{ "BARCODE", F_BARCODE, TRUE },
	{ "CATALOGNUMBER", F_CATALOGUE, TRUE },
	{ "LABEL", F_LABEL, TRUE },
	{ "COMPILATION", F_COMPILATION, TRUE },
};

/* MP4 atoms: the ordinary ones alone (ffmpeg writes no freeform atom). */
static const Key m4a_keys[] = {
	{ "title", F_TITLE, FALSE },
	{ "artist", F_ARTIST, FALSE },
	{ "album_artist", F_ALBUM_ARTIST, FALSE },
	{ "album", F_ALBUM, FALSE },
	{ "track", F_TRACK, FALSE },
	{ "disc", F_DISC, FALSE },
	{ "date", F_DATE, FALSE },
	{ "compilation", F_COMPILATION, TRUE },
};

static gchar *
id_value(const gchar *text)
{
	return axis_music_tag_uuid_valid(text) ? g_strdup(text) : NULL;
}

static gchar *
number_value(
	gint number,
	gint total,
	gboolean slash
){
	if (number <= 0 || number > 999)
		return NULL;
	if (slash && total >= number && total <= 999)
		return g_strdup_printf("%d/%d", number, total);
	return g_strdup_printf("%d", number);
}

static gchar *
value_of(
	AxisMusicTagKind          kind,
	Field                     field,
	const AxisMusicTagFields *f
){
	gboolean slash = kind == AXIS_MUSIC_TAG_MP3 || kind == AXIS_MUSIC_TAG_M4A;

	switch (field) {
	case F_TITLE:
		return axis_music_tag_clean(f->title);
	case F_ARTIST:
		return axis_music_tag_clean(f->artist);
	case F_ALBUM_ARTIST:
		return axis_music_tag_clean(f->album_artist);
	case F_ALBUM:
		return axis_music_tag_clean(f->album);
	case F_TRACK:
		return number_value(f->track, f->track_total, slash);
	case F_TRACK_TOTAL:
		return f->track > 0 && f->track_total >= f->track ? number_value(f->track_total, 0, FALSE) : NULL;
	case F_DISC:
		return number_value(f->disc, f->disc_total, slash);
	case F_DISC_TOTAL:
		return f->disc > 0 && f->disc_total >= f->disc ? number_value(f->disc_total, 0, FALSE) : NULL;
	case F_DATE:
		if (!axis_music_tag_date_valid(f->date))
			return NULL;
		/* ID3v2.3 keeps a year (TYER) and a day of the year (TDAT), not a
		 * month alone. */
		if (kind == AXIS_MUSIC_TAG_MP3 && strlen(f->date) == 7)
			return g_strndup(f->date, 4);
		return g_strdup(f->date);
	case F_ORIGINAL:
		return axis_music_tag_date_valid(f->original_date) ? g_strdup(f->original_date) : NULL;
	case F_ORIGINAL_YEAR:
		return axis_music_tag_date_valid(f->original_date) ? g_strndup(f->original_date, 4) : NULL;
	case F_RELEASE_ID:
		return id_value(f->release_id);
	case F_GROUP_ID:
		return id_value(f->group_id);
	case F_RECORDING_ID:
		return id_value(f->recording_id);
	case F_RELEASE_TRACK_ID:
		return id_value(f->release_track_id);
	case F_ARTIST_ID:
		return id_value(f->artist_id);
	case F_ALBUM_ARTIST_ID:
		return id_value(f->album_artist_id);
	case F_RELEASE_TYPE:
		return axis_music_tag_clean(f->release_type);
	case F_RELEASE_STATUS:
		return axis_music_tag_clean(f->release_status);
	case F_MEDIA:
		return axis_music_tag_clean(f->media);
	case F_BARCODE:
		return axis_music_tag_clean(f->barcode);
	case F_CATALOGUE:
		return axis_music_tag_clean(f->catalogue);
	case F_LABEL:
		return axis_music_tag_clean(f->label);
	case F_COMPILATION:
		return f->compilation ? g_strdup("1") : NULL;
	case F_CLEAR:
	default:
		return NULL;
	}
}

static void
pair_free(gpointer data)
{
	AxisMusicTagPair *pair = data;

	g_free(pair->value);
	g_free(pair);
}

GPtrArray *
axis_music_tag_pairs(
	AxisMusicTagKind          kind,
	const AxisMusicTagFields *fields
){
	GPtrArray *pairs = g_ptr_array_new_with_free_func(pair_free);
	const Key *keys;
	guint n;
	guint i;

	switch (kind) {
	case AXIS_MUSIC_TAG_MP3:
		keys = mp3_keys;
		n = G_N_ELEMENTS(mp3_keys);
		break;
	case AXIS_MUSIC_TAG_FLAC:
	case AXIS_MUSIC_TAG_OGG:
		keys = vorbis_keys;
		n = G_N_ELEMENTS(vorbis_keys);
		break;
	case AXIS_MUSIC_TAG_M4A:
		keys = m4a_keys;
		n = G_N_ELEMENTS(m4a_keys);
		break;
	case AXIS_MUSIC_TAG_NONE:
	default:
		return pairs;
	}
	for (i = 0; i < n; i++) {
		gchar *value = value_of(kind, keys[i].field, fields);
		AxisMusicTagPair *pair;

		if (value == NULL && !keys[i].clear)
			continue;
		pair = g_new0(AxisMusicTagPair, 1);
		pair->key = keys[i].key;
		pair->value = value;
		g_ptr_array_add(pairs, pair);
	}
	return pairs;
}

/* ── The commands ───────────────────────────────────────────────── */

static GPtrArray *
command(const gchar *const *prefix)
{
	GPtrArray *argv = g_ptr_array_new_with_free_func(g_free);
	guint i;

	for (i = 0; prefix != NULL && prefix[i] != NULL; i++)
		g_ptr_array_add(argv, g_strdup(prefix[i]));
	return argv;
}

static gchar **
finish(GPtrArray *argv)
{
	g_ptr_array_add(argv, NULL);
	return (gchar **)g_ptr_array_free(argv, FALSE);
}

static void
add(
	GPtrArray   *argv,
	const gchar *word
){
	g_ptr_array_add(argv, g_strdup(word));
}

static void
add_input(GPtrArray *argv)
{
	add(argv, "-protocol_whitelist");
	add(argv, "fd");
	add(argv, "-format_whitelist");
	add(argv, FORMATS);
	add(argv, "-fd");
	add(argv, "3");
	add(argv, "-i");
	add(argv, "fd:");
}

gchar **
axis_music_tag_write_argv(
	const gchar *const *ffmpeg,
	AxisMusicTagKind    kind,
	gboolean            no_xing,
	gboolean            id3v1,
	GPtrArray          *pairs
){
	GPtrArray *argv = command(ffmpeg);
	const gchar *where = kind == AXIS_MUSIC_TAG_OGG ? "-metadata:s:a:0" : "-metadata";
	guint i;

	add(argv, "-nostdin");
	add(argv, "-hide_banner");
	add(argv, "-v");
	add(argv, "error");
	add(argv, "-nostats");
	add_input(argv);
	/* Every stream (an Ogg file's audio alone: its writer takes no
	 * picture, and a file with one is not written), the tags and chapters
	 * as they are, the packets copied. */
	add(argv, "-map");
	add(argv, kind == AXIS_MUSIC_TAG_OGG ? "0:a" : "0");
	add(argv, "-c");
	add(argv, "copy");
	add(argv, "-map_metadata");
	add(argv, "0");
	add(argv, "-map_chapters");
	add(argv, "0");
	if (kind == AXIS_MUSIC_TAG_MP3) {
		add(argv, "-id3v2_version");
		add(argv, "3");
		/* (An ID3v1 tag at the end counts in ffprobe's estimate of the
		 * length of an MP3 without a Xing frame: the written file has one
		 * when the download's has.) */
		add(argv, "-write_id3v1");
		add(argv, id3v1 ? "1" : "0");
		if (no_xing) {
			add(argv, "-write_xing");
			add(argv, "0");
		}
	}
	for (i = 0; pairs != NULL && i < pairs->len; i++) {
		const AxisMusicTagPair *pair = g_ptr_array_index(pairs, i);

		add(argv, where);
		g_ptr_array_add(argv, g_strconcat(pair->key, "=", pair->value != NULL ? pair->value : "", NULL));
	}
	add(argv, "-f");
	add(argv, kind == AXIS_MUSIC_TAG_MP3 ? "mp3" : kind == AXIS_MUSIC_TAG_FLAC ? "flac" :
		kind == AXIS_MUSIC_TAG_OGG ? "ogg" : "ipod");
	add(argv, "-protocol_whitelist");
	add(argv, "fd");
	add(argv, "-fd");
	add(argv, "4");
	add(argv, "fd:");
	return finish(argv);
}

gchar **
axis_music_tag_probe_argv(const gchar *const *ffprobe)
{
	GPtrArray *argv = command(ffprobe);

	add(argv, "-v");
	add(argv, "error");
	add(argv, "-hide_banner");
	add_input(argv);
	add(argv, "-count_packets");
	add(argv, "-show_data_hash");
	add(argv, "sha256");
	add(argv, "-show_entries");
	add(argv, "format=format_name:format_tags:stream=index,codec_type,codec_name,sample_rate,channels,start_time,"
		"duration,nb_read_packets,extradata_hash:stream_disposition=attached_pic:stream_tags:chapter=id");
	add(argv, "-of");
	add(argv, "json");
	return finish(argv);
}

gchar **
axis_music_tag_hash_argv(
	const gchar *const *ffmpeg,
	gboolean            decode
){
	GPtrArray *argv = command(ffmpeg);

	add(argv, "-nostdin");
	add(argv, "-hide_banner");
	add(argv, "-v");
	add(argv, "error");
	add(argv, "-nostats");
	if (decode)
		add(argv, "-xerror");
	add_input(argv);
	if (decode) {
		add(argv, "-map");
		add(argv, "0:a");
		add(argv, "-f");
		add(argv, "null");
		add(argv, "-");
	}
	add(argv, "-map");
	add(argv, "0");
	add(argv, "-c");
	add(argv, "copy");
	add(argv, "-copyinkf");
	add(argv, "-f");
	add(argv, "streamhash");
	add(argv, "-hash");
	add(argv, "sha256");
	add(argv, "-");
	return finish(argv);
}

/* ── Reading ffprobe's answer ───────────────────────────────────── */

static void
stream_free(gpointer data)
{
	AxisMusicTagStream *s = data;

	g_free(s->type);
	g_free(s->codec);
	g_free(s->header_hash);
	g_clear_pointer(&s->tags, g_hash_table_unref);
	g_free(s);
}

void
axis_music_tag_probe_free(AxisMusicTagProbe *probe)
{
	if (probe == NULL)
		return;
	g_free(probe->format);
	g_clear_pointer(&probe->streams, g_ptr_array_unref);
	g_clear_pointer(&probe->tags, g_hash_table_unref);
	g_free(probe);
}

/* An object of tags into a table of lower-case keys (the first of a key
 * that appears twice); %FALSE when it is not an object of strings. */
static gboolean
read_tags(
	const AxisJsonNode *node,
	GHashTable         *tags
){
	guint i;

	if (node == NULL)
		return TRUE;
	if (axis_json_type(node) != AXIS_JSON_OBJECT)
		return FALSE;
	for (i = 0; i < axis_json_length(node); i++) {
		const gchar *name = axis_json_member_name(node, i);
		const gchar *value = axis_json_string(axis_json_member_value(node, i));
		gchar *key;

		if (name == NULL || value == NULL || !g_utf8_validate(name, -1, NULL))
			return FALSE;
		key = g_utf8_strdown(name, -1);
		if (g_hash_table_contains(tags, key)) {
			g_free(key);
			continue;
		}
		g_hash_table_insert(tags, key, g_strdup(value));
	}
	return TRUE;
}

static GHashTable *
tags_new(void)
{
	return g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
}

static gboolean
read_stream(
	const AxisJsonNode *node,
	AxisMusicTagStream *s
){
	const AxisJsonNode *disposition = axis_json_member(node, "disposition");
	const AxisJsonNode *hash = axis_json_member(node, "extradata_hash");
	const gchar *type = axis_json_string(axis_json_member(node, "codec_type"));
	const gchar *codec = axis_json_string(axis_json_member(node, "codec_name"));
	gint64 picture = 0;

	if (axis_json_type(node) != AXIS_JSON_OBJECT || type == NULL ||
	    !axis_json_get_integer(axis_json_member(node, "index"), 0, AXIS_MUSIC_TAG_MAX_STREAMS - 1, &s->index))
		return FALSE;
	s->type = g_strdup(type);
	s->codec = codec != NULL ? g_strdup(codec) : NULL;
	if (!axis_json_get_integer(axis_json_member(node, "sample_rate"), 0, G_MAXINT32, &s->sample_rate))
		s->sample_rate = 0;
	if (!axis_json_get_integer(axis_json_member(node, "channels"), 0, 1024, &s->channels))
		s->channels = 0;
	if (!axis_json_get_integer(axis_json_member(node, "nb_read_packets"), 0, G_MAXINT64, &s->packets))
		s->packets = -1;
	s->has_start = axis_json_get_double(axis_json_member(node, "start_time"), -1e9, 1e9, &s->start);
	s->has_duration = axis_json_get_double(axis_json_member(node, "duration"), 0, 1e9, &s->duration);
	if (hash != NULL) {
		const gchar *text = axis_json_string(hash);

		if (text == NULL || strlen(text) > 100)
			return FALSE;
		s->header_hash = g_strdup(text);
	}
	if (disposition != NULL && axis_json_type(disposition) != AXIS_JSON_OBJECT)
		return FALSE;
	if (disposition != NULL && axis_json_get_integer(axis_json_member(disposition, "attached_pic"), 0, 1, &picture))
		s->picture = picture == 1;
	s->tags = tags_new();
	return read_tags(axis_json_member(node, "tags"), s->tags);
}

AxisMusicTagProbe *
axis_music_tag_probe_read(
	const gchar  *data,
	gsize         length,
	gchar       **problem
){
	g_autoptr(AxisJsonDoc) doc = NULL;
	g_autoptr(AxisMusicTagProbe) probe = NULL;
	const AxisJsonNode *root;
	const AxisJsonNode *streams;
	const AxisJsonNode *chapters;
	const AxisJsonNode *format;
	const gchar *name;
	guint i;

	if (problem != NULL)
		*problem = NULL;
	doc = axis_json_parse(data, length, problem);
	if (doc == NULL)
		return NULL;
	root = axis_json_doc_get_root(doc);
	streams = axis_json_member(root, "streams");
	chapters = axis_json_member(root, "chapters");
	format = axis_json_member(root, "format");
	name = axis_json_string(axis_json_member(format, "format_name"));
	if (axis_json_type(root) != AXIS_JSON_OBJECT || axis_json_type(streams) != AXIS_JSON_ARRAY || name == NULL ||
	    (chapters != NULL && axis_json_type(chapters) != AXIS_JSON_ARRAY)) {
		if (problem != NULL && *problem == NULL)
			*problem = g_strdup("it is not ffprobe's answer of a file");
		return NULL;
	}
	if (axis_json_length(streams) > AXIS_MUSIC_TAG_MAX_STREAMS) {
		if (problem != NULL)
			*problem = g_strdup_printf("it has more than %d streams", AXIS_MUSIC_TAG_MAX_STREAMS);
		return NULL;
	}
	probe = g_new0(AxisMusicTagProbe, 1);
	probe->format = g_strdup(name);
	probe->streams = g_ptr_array_new_with_free_func(stream_free);
	probe->chapters = chapters != NULL ? axis_json_length(chapters) : 0;
	probe->tags = tags_new();
	for (i = 0; i < axis_json_length(streams); i++) {
		AxisMusicTagStream *s = g_new0(AxisMusicTagStream, 1);

		g_ptr_array_add(probe->streams, s);
		/* In order: stream i is at index i. */
		if (!read_stream(axis_json_element(streams, i), s) || s->index != (gint64)i) {
			if (problem != NULL && *problem == NULL)
				*problem = g_strdup("a stream of ffprobe's answer is not as ffprobe writes one");
			return NULL;
		}
	}
	if (!read_tags(axis_json_member(format, "tags"), probe->tags)) {
		if (problem != NULL && *problem == NULL)
			*problem = g_strdup("the tags of ffprobe's answer are not as ffprobe writes them");
		return NULL;
	}
	return g_steal_pointer(&probe);
}

gchar **
axis_music_tag_hashes_read(
	const gchar *data,
	gsize        length,
	guint        n
){
	g_autofree gchar *text = NULL;
	g_auto(GStrv) lines = NULL;
	gchar **hashes = NULL;
	guint i;

	if (n == 0 || n > AXIS_MUSIC_TAG_MAX_STREAMS || length > HASH_CAP || memchr(data, '\0', length) != NULL)
		return NULL;
	text = g_strndup(data, length);
	lines = g_strsplit(text, "\n", -1);
	/* (Filled in any order: freed entry by entry, never as a vector that
	 * ends at its first gap.) */
	hashes = g_new0(gchar *, n + 1);
	for (i = 0; lines[i] != NULL; i++) {
		const gchar *at;
		gchar *end = NULL;
		guint64 k;
		guint j;

		g_strstrip(lines[i]);
		if (lines[i][0] == '\0')
			continue;
		if (!g_ascii_isdigit(lines[i][0]))
			goto fail;
		k = g_ascii_strtoull(lines[i], &end, 10);
		if (end == lines[i] || *end != ',' || k >= n || hashes[k] != NULL)
			goto fail;
		at = end + 1;
		if (!g_ascii_isalpha(at[0]) || at[1] != ',' || strncmp(at + 2, "SHA256=", 7) != 0)
			goto fail;
		at += 9;
		for (j = 0; at[j] != '\0'; j++) {
			if (!g_ascii_isxdigit(at[j]))
				goto fail;
		}
		if (j != 64)
			goto fail;
		hashes[k] = g_ascii_strdown(at, -1);
	}
	for (i = 0; i < n; i++) {
		if (hashes[i] == NULL)
			goto fail;
	}
	return hashes;

fail:
	for (i = 0; i < n; i++)
		g_free(hashes[i]);
	g_free(hashes);
	return NULL;
}

/* ── Which file Axis writes ─────────────────────────────────────── */

const AxisMusicTagStream *
axis_music_tag_first_audio(const AxisMusicTagProbe *probe)
{
	guint i;

	for (i = 0; i < probe->streams->len; i++) {
		const AxisMusicTagStream *s = g_ptr_array_index(probe->streams, i);

		if (g_strcmp0(s->type, "audio") == 0)
			return s;
	}
	return NULL;
}

AxisMusicTagKind
axis_music_tag_kind(
	const AxisMusicTagProbe  *probe,
	gchar                   **why
){
	const AxisMusicTagStream *audio = axis_music_tag_first_audio(probe);
	const gchar *codec = audio != NULL ? audio->codec : NULL;
	guint i;

	*why = NULL;
	if (audio == NULL) {
		*why = g_strdup("it has no audio stream");
		return AXIS_MUSIC_TAG_NONE;
	}
	for (i = 0; i < probe->streams->len; i++) {
		const AxisMusicTagStream *s = g_ptr_array_index(probe->streams, i);

		if (g_strcmp0(s->type, "audio") != 0 && !s->picture) {
			*why = g_strdup("it holds a stream that is neither audio nor a picture");
			return AXIS_MUSIC_TAG_NONE;
		}
	}
	if (g_strcmp0(probe->format, "mp3") == 0 && g_strcmp0(codec, "mp3") == 0)
		return AXIS_MUSIC_TAG_MP3;
	if (g_strcmp0(probe->format, "flac") == 0 && g_strcmp0(codec, "flac") == 0)
		return AXIS_MUSIC_TAG_FLAC;
	if (g_strcmp0(probe->format, "ogg") == 0 && (g_strcmp0(codec, "vorbis") == 0 || g_strcmp0(codec, "opus") == 0 ||
	    g_strcmp0(codec, "flac") == 0)) {
		for (i = 0; i < probe->streams->len; i++) {
			const AxisMusicTagStream *s = g_ptr_array_index(probe->streams, i);

			if (s->picture) {
				*why = g_strdup("ffmpeg cannot keep the picture inside an Ogg file");
				return AXIS_MUSIC_TAG_NONE;
			}
		}
		return AXIS_MUSIC_TAG_OGG;
	}
	if (g_strcmp0(probe->format, "mov,mp4,m4a,3gp,3g2,mj2") == 0 && (g_strcmp0(codec, "aac") == 0 ||
	    g_strcmp0(codec, "alac") == 0))
		return AXIS_MUSIC_TAG_M4A;
	*why = g_strdup_printf("Axis writes tags into MP3, FLAC, Ogg and M4A files only, and this is %s%s%s",
		codec != NULL ? codec : "another codec", " in ", probe->format);
	return AXIS_MUSIC_TAG_NONE;
}

/* ── The proof ──────────────────────────────────────────────────── */

/* The tags the writer sets itself, never compared. */
static gboolean
writer_key(const gchar *key)
{
	static const gchar *const keys[] = { "encoder", "major_brand", "minor_version", "compatible_brands",
		"handler_name", "vendor_id", NULL };
	guint i;

	for (i = 0; keys[i] != NULL; i++) {
		if (strcmp(key, keys[i]) == 0)
			return TRUE;
	}
	return FALSE;
}

/* A key of the file in words for a page: cleaned, at most 60 bytes. */
static void
say_key(
	GString     *out,
	const gchar *key
){
	g_autofree gchar *clean = axis_music_tag_clean(key);
	g_autofree gchar *cut = NULL;

	if (clean == NULL)
		return;
	if (strlen(clean) > 60) {
		const gchar *end = clean + 60;

		while (end > clean && (*end & 0xc0) == 0x80)
			end--;
		cut = g_strndup(clean, (gsize)(end - clean));
	}
	g_string_append_printf(out, "%s%s", out->len > 0 ? ", " : "", cut != NULL ? cut : clean);
}

/*
 * @before's tags as @after should have them: the writer's own left out, and
 * @pairs (when given) applied.  Then the same of @after.  NULL when they are
 * the same; else why, naming the keys lost first, then those that differ.
 */
static gchar *
tags_differ(
	GHashTable *before,
	GHashTable *after,
	GPtrArray  *pairs
){
	g_autoptr(GHashTable) expected = tags_new();
	g_autoptr(GString) lost = g_string_new(NULL);
	g_autoptr(GString) changed = g_string_new(NULL);
	GHashTableIter iter;
	gpointer key;
	gpointer value;
	guint n_lost = 0;
	guint n_changed = 0;
	guint i;

	g_hash_table_iter_init(&iter, before);
	while (g_hash_table_iter_next(&iter, &key, &value)) {
		if (!writer_key(key))
			g_hash_table_insert(expected, g_strdup(key), g_strdup(value));
	}
	for (i = 0; pairs != NULL && i < pairs->len; i++) {
		const AxisMusicTagPair *pair = g_ptr_array_index(pairs, i);
		gchar *lower = g_utf8_strdown(pair->key, -1);

		if (pair->value != NULL)
			g_hash_table_insert(expected, lower, g_strdup(pair->value));
		else {
			g_hash_table_remove(expected, lower);
			g_free(lower);
		}
	}
	g_hash_table_iter_init(&iter, expected);
	while (g_hash_table_iter_next(&iter, &key, &value)) {
		const gchar *now = g_hash_table_lookup(after, key);

		if (now == NULL) {
			if (n_lost++ < 5)
				say_key(lost, key);
		} else if (strcmp(now, value) != 0) {
			if (n_changed++ < 5)
				say_key(changed, key);
		}
	}
	g_hash_table_iter_init(&iter, after);
	while (g_hash_table_iter_next(&iter, &key, &value)) {
		if (!writer_key(key) && !g_hash_table_contains(expected, key) && n_changed++ < 5)
			say_key(changed, key);
	}
	if (n_lost > 0)
		return g_strdup_printf("ffmpeg would lose tags it cannot write into this file (%s%s)", lost->str,
			n_lost > 5 ? ", and more" : "");
	if (n_changed > 0)
		return g_strdup_printf("the written file's tags are not as written (%s%s)", changed->str,
			n_changed > 5 ? ", and more" : "");
	return NULL;
}

gchar *
axis_music_tag_compare(
	AxisMusicTagKind          kind,
	const AxisMusicTagProbe  *before,
	gchar                   **before_hashes,
	const AxisMusicTagProbe  *after,
	gchar                   **after_hashes,
	GPtrArray                *pairs
){
	gchar *why;
	guint i;

	if (g_strcmp0(before->format, after->format) != 0)
		return g_strdup("the written file is not of the download's container");
	if (before->streams->len != after->streams->len)
		return g_strdup("the written file does not have the download's streams");
	if (before->chapters != after->chapters)
		return g_strdup("the written file does not have the download's chapters");
	for (i = 0; i < before->streams->len; i++) {
		const AxisMusicTagStream *b = g_ptr_array_index(before->streams, i);
		const AxisMusicTagStream *a = g_ptr_array_index(after->streams, i);
		gboolean audio = g_strcmp0(b->type, "audio") == 0;

		if (g_strcmp0(b->type, a->type) != 0 || g_strcmp0(b->codec, a->codec) != 0 || b->picture != a->picture ||
		    b->sample_rate != a->sample_rate || b->channels != a->channels)
			return g_strdup("the written file's streams are not the download's");
		if (g_strcmp0(b->header_hash, a->header_hash) != 0)
			return g_strdup("the written file's codec header is not the download's");
		if (b->packets < 0 || a->packets < 0 || b->packets != a->packets)
			return g_strdup("the written file does not have the download's packets");
		if (before_hashes == NULL || after_hashes == NULL || before_hashes[i] == NULL || after_hashes[i] == NULL ||
		    strcmp(before_hashes[i], after_hashes[i]) != 0)
			return g_strdup("the written file's audio is not the download's: its packets differ");
		if (audio && (b->has_start != a->has_start || (b->has_start && (b->start - a->start > START_SLACK ||
		    a->start - b->start > START_SLACK))))
			return g_strdup("the written file's audio would start at another point (its gapless information "
				"differs)");
		if (audio && (b->has_duration != a->has_duration || (b->has_duration &&
		    (b->duration - a->duration > DURATION_SLACK || a->duration - b->duration > DURATION_SLACK))))
			return g_strdup("the written file's audio does not last as long as the download's");
		/* The audio stream of an Ogg file holds its comments, with Axis's
		 * tags; every other stream's tags as they were. */
		why = tags_differ(b->tags, a->tags, kind == AXIS_MUSIC_TAG_OGG && audio && i == 0 ? pairs : NULL);
		if (why != NULL)
			return why;
	}
	return tags_differ(before->tags, after->tags, kind == AXIS_MUSIC_TAG_OGG ? NULL : pairs);
}
