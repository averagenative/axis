/*
 * axis-music-tag.c - a song's tag values, cleaned, and the plan of what
 * Axis writes into an MP3 or FLAC file and which keys it owns there
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * See axis-music-tag.h and design.md section 8, What Axis writes.  The keys
 * come from the tables below and nowhere else: never from the download,
 * never from MusicBrainz.  Each value is cleaned and bounded before it is
 * planned.  A field of the release that Axis has no value for is removed
 * only from a file that describes another release (its own release id
 * absent, or not Axis's), and kept as it is in a file of Axis's release.
 */

#include "modules/music/axis-music-tag.h"

#include <string.h>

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
	g_strfreev(fields->artist_ids);
	g_strfreev(fields->album_artist_ids);
	g_strfreev(fields->release_types);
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

/* ── The fields and their keys ──────────────────────────────────── */

typedef enum
{
	F_TITLE,
	F_ARTIST,
	F_ALBUM_ARTIST,
	F_ALBUM,
	F_TRACK,
	F_TRACK_TOTAL,
	F_DISC,
	F_DISC_TOTAL,
	F_DATE,
	F_ORIGINAL,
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
	/* Facts of the release that Axis never has a value for: owned only to
	 * be removed from a file of another release. */
	F_RELEASE_COUNTRY,
	F_ASIN,
	F_SCRIPT,
	F_DISC_ID,
	F_COUNT
} Field;

G_STATIC_ASSERT(F_COUNT <= 32);

/* The fields of the release (its ids, the track's ids, its facts): without
 * Axis's value, removed from a file that describes another release, since
 * the file's value is then that release's, and kept as the file has them in
 * a file of Axis's release.  Every other field without a value stays as
 * the file has it. */
#define RELEASE_FIELDS ((1u << F_RELEASE_ID) | (1u << F_GROUP_ID) | (1u << F_RECORDING_ID) | \
	(1u << F_RELEASE_TRACK_ID) | (1u << F_ARTIST_ID) | (1u << F_ALBUM_ARTIST_ID) | (1u << F_RELEASE_TYPE) | \
	(1u << F_RELEASE_STATUS) | (1u << F_MEDIA) | (1u << F_BARCODE) | (1u << F_CATALOGUE) | (1u << F_LABEL) | \
	(1u << F_RELEASE_COUNTRY) | (1u << F_ASIN) | (1u << F_SCRIPT) | (1u << F_DISC_ID))

/* How a field's value is written. */
typedef enum
{
	V_TEXT,		/* the value itself */
	V_SLASH,	/* a position: "4/12", or "4" without a total */
	V_YEAR,		/* a date's year */
	V_DDMM,		/* a full date's day and month (ID3v2.3's TDAT) */
	V_LIST,		/* several values, as MusicBrainz Picard writes them: joined by "/"
			 * in ID3v2.3, separated by NUL in one frame in 2.4, one comment
			 * each in FLAC */
	V_NONE		/* not written: owned alone */
} Form;

/* The versions of ID3v2 a row is of. */
#define V3 1u
#define V4 2u
#define V34 (V3 | V4)

typedef struct
{
	Field        field;
	Form         form;
	const gchar *id;
	const gchar *desc;
	guint        versions;
} Row;

#define MB "http://musicbrainz.org"

/* ID3v2: what each field writes, in this order, and what else it owns. */
static const Row mp3_rows[] = {
	{ F_TITLE, V_TEXT, "TIT2", NULL, V34 },
	{ F_ARTIST, V_TEXT, "TPE1", NULL, V34 },
	{ F_ALBUM_ARTIST, V_TEXT, "TPE2", NULL, V34 },
	{ F_ALBUM, V_TEXT, "TALB", NULL, V34 },
	{ F_TRACK, V_SLASH, "TRCK", NULL, V34 },
	{ F_DISC, V_SLASH, "TPOS", NULL, V34 },
	{ F_DATE, V_YEAR, "TYER", NULL, V3 },
	{ F_DATE, V_DDMM, "TDAT", NULL, V3 },
	{ F_DATE, V_TEXT, "TDRC", NULL, V4 },
	{ F_DATE, V_NONE, "TYER", NULL, V4 },
	{ F_DATE, V_NONE, "TDAT", NULL, V4 },
	{ F_DATE, V_NONE, "TIME", NULL, V34 },
	{ F_DATE, V_NONE, "TDRC", NULL, V3 },
	{ F_ORIGINAL, V_YEAR, "TORY", NULL, V3 },
	{ F_ORIGINAL, V_TEXT, "TDOR", NULL, V4 },
	{ F_ORIGINAL, V_NONE, "TORY", NULL, V4 },
	{ F_ORIGINAL, V_NONE, "TDOR", NULL, V3 },
	{ F_ORIGINAL, V_YEAR, "TXXX", "originalyear", V34 },
	{ F_RELEASE_ID, V_TEXT, "TXXX", "MusicBrainz Album Id", V34 },
	{ F_RELEASE_ID, V_NONE, "TXXX", "MUSICBRAINZ_ALBUMID", V34 },
	{ F_GROUP_ID, V_TEXT, "TXXX", "MusicBrainz Release Group Id", V34 },
	{ F_GROUP_ID, V_NONE, "TXXX", "MUSICBRAINZ_RELEASEGROUPID", V34 },
	{ F_RECORDING_ID, V_TEXT, "UFID", MB, V34 },
	{ F_RECORDING_ID, V_TEXT, "TXXX", "MusicBrainz Track Id", V34 },
	{ F_RECORDING_ID, V_NONE, "TXXX", "MUSICBRAINZ_TRACKID", V34 },
	{ F_RELEASE_TRACK_ID, V_TEXT, "TXXX", "MusicBrainz Release Track Id", V34 },
	{ F_RELEASE_TRACK_ID, V_NONE, "TXXX", "MUSICBRAINZ_RELEASETRACKID", V34 },
	{ F_ARTIST_ID, V_LIST, "TXXX", "MusicBrainz Artist Id", V34 },
	{ F_ARTIST_ID, V_NONE, "TXXX", "MUSICBRAINZ_ARTISTID", V34 },
	{ F_ALBUM_ARTIST_ID, V_LIST, "TXXX", "MusicBrainz Album Artist Id", V34 },
	{ F_ALBUM_ARTIST_ID, V_NONE, "TXXX", "MUSICBRAINZ_ALBUMARTISTID", V34 },
	{ F_RELEASE_TYPE, V_LIST, "TXXX", "MusicBrainz Album Type", V34 },
	{ F_RELEASE_STATUS, V_TEXT, "TXXX", "MusicBrainz Album Status", V34 },
	{ F_MEDIA, V_TEXT, "TMED", NULL, V34 },
	{ F_BARCODE, V_TEXT, "TXXX", "BARCODE", V34 },
	{ F_CATALOGUE, V_TEXT, "TXXX", "CATALOGNUMBER", V34 },
	{ F_LABEL, V_TEXT, "TPUB", NULL, V34 },
	{ F_COMPILATION, V_TEXT, "TCMP", NULL, V34 },
	{ F_RELEASE_COUNTRY, V_NONE, "TXXX", "MusicBrainz Album Release Country", V34 },
	{ F_RELEASE_COUNTRY, V_NONE, "TXXX", "RELEASECOUNTRY", V34 },
	{ F_ASIN, V_NONE, "TXXX", "ASIN", V34 },
	{ F_SCRIPT, V_NONE, "TXXX", "SCRIPT", V34 },
	{ F_DISC_ID, V_NONE, "TXXX", "MusicBrainz Disc Id", V34 },
	{ F_DISC_ID, V_NONE, "TXXX", "MUSICBRAINZ_DISCID", V34 },
};

/* Vorbis comments: the same.  Each MusicBrainz id, type, status, country
 * and disc id also owns the comment named as the MP3's TXXX is described
 * ("MUSICBRAINZ ALBUM ID", in any ASCII case), which some taggers and
 * ffmpeg's copy of an MP3's tags write, so that no id of another release
 * stays beside Axis's. */
static const Row flac_rows[] = {
	{ F_TITLE, V_TEXT, "TITLE", NULL, 0 },
	{ F_ARTIST, V_TEXT, "ARTIST", NULL, 0 },
	{ F_ALBUM_ARTIST, V_TEXT, "ALBUMARTIST", NULL, 0 },
	{ F_ALBUM_ARTIST, V_NONE, "ALBUM ARTIST", NULL, 0 },
	{ F_ALBUM_ARTIST, V_NONE, "ALBUM_ARTIST", NULL, 0 },
	{ F_ALBUM, V_TEXT, "ALBUM", NULL, 0 },
	{ F_TRACK, V_TEXT, "TRACKNUMBER", NULL, 0 },
	{ F_TRACK_TOTAL, V_TEXT, "TRACKTOTAL", NULL, 0 },
	{ F_TRACK_TOTAL, V_TEXT, "TOTALTRACKS", NULL, 0 },
	{ F_DISC, V_TEXT, "DISCNUMBER", NULL, 0 },
	{ F_DISC_TOTAL, V_TEXT, "DISCTOTAL", NULL, 0 },
	{ F_DISC_TOTAL, V_TEXT, "TOTALDISCS", NULL, 0 },
	{ F_DATE, V_TEXT, "DATE", NULL, 0 },
	{ F_DATE, V_NONE, "YEAR", NULL, 0 },
	{ F_ORIGINAL, V_TEXT, "ORIGINALDATE", NULL, 0 },
	{ F_ORIGINAL, V_YEAR, "ORIGINALYEAR", NULL, 0 },
	{ F_RELEASE_ID, V_TEXT, "MUSICBRAINZ_ALBUMID", NULL, 0 },
	{ F_RELEASE_ID, V_NONE, "MUSICBRAINZ ALBUM ID", NULL, 0 },
	{ F_GROUP_ID, V_TEXT, "MUSICBRAINZ_RELEASEGROUPID", NULL, 0 },
	{ F_GROUP_ID, V_NONE, "MUSICBRAINZ RELEASE GROUP ID", NULL, 0 },
	{ F_RECORDING_ID, V_TEXT, "MUSICBRAINZ_TRACKID", NULL, 0 },
	{ F_RECORDING_ID, V_NONE, "MUSICBRAINZ TRACK ID", NULL, 0 },
	{ F_RELEASE_TRACK_ID, V_TEXT, "MUSICBRAINZ_RELEASETRACKID", NULL, 0 },
	{ F_RELEASE_TRACK_ID, V_NONE, "MUSICBRAINZ RELEASE TRACK ID", NULL, 0 },
	{ F_ARTIST_ID, V_LIST, "MUSICBRAINZ_ARTISTID", NULL, 0 },
	{ F_ARTIST_ID, V_NONE, "MUSICBRAINZ ARTIST ID", NULL, 0 },
	{ F_ALBUM_ARTIST_ID, V_LIST, "MUSICBRAINZ_ALBUMARTISTID", NULL, 0 },
	{ F_ALBUM_ARTIST_ID, V_NONE, "MUSICBRAINZ ALBUM ARTIST ID", NULL, 0 },
	{ F_RELEASE_TYPE, V_LIST, "RELEASETYPE", NULL, 0 },
	{ F_RELEASE_TYPE, V_NONE, "MUSICBRAINZ ALBUM TYPE", NULL, 0 },
	{ F_RELEASE_STATUS, V_TEXT, "RELEASESTATUS", NULL, 0 },
	{ F_RELEASE_STATUS, V_NONE, "MUSICBRAINZ ALBUM STATUS", NULL, 0 },
	{ F_MEDIA, V_TEXT, "MEDIA", NULL, 0 },
	{ F_BARCODE, V_TEXT, "BARCODE", NULL, 0 },
	{ F_CATALOGUE, V_TEXT, "CATALOGNUMBER", NULL, 0 },
	{ F_LABEL, V_TEXT, "LABEL", NULL, 0 },
	{ F_COMPILATION, V_TEXT, "COMPILATION", NULL, 0 },
	{ F_RELEASE_COUNTRY, V_NONE, "RELEASECOUNTRY", NULL, 0 },
	{ F_RELEASE_COUNTRY, V_NONE, "MUSICBRAINZ ALBUM RELEASE COUNTRY", NULL, 0 },
	{ F_ASIN, V_NONE, "ASIN", NULL, 0 },
	{ F_SCRIPT, V_NONE, "SCRIPT", NULL, 0 },
	{ F_DISC_ID, V_NONE, "MUSICBRAINZ_DISCID", NULL, 0 },
	{ F_DISC_ID, V_NONE, "MUSICBRAINZ DISC ID", NULL, 0 },
};

static const Row *
rows_of(
	AxisMusicTagKind  kind,
	guint            *n
){
	switch (kind) {
	case AXIS_MUSIC_TAG_MP3:
		*n = G_N_ELEMENTS(mp3_rows);
		return mp3_rows;
	case AXIS_MUSIC_TAG_FLAC:
		*n = G_N_ELEMENTS(flac_rows);
		return flac_rows;
	case AXIS_MUSIC_TAG_NONE:
	default:
		*n = 0;
		return NULL;
	}
}

/* Whether @row is of the plan's version. */
static gboolean
of_version(
	const AxisMusicTagPlan *plan,
	const Row              *row
){
	if (plan->kind != AXIS_MUSIC_TAG_MP3)
		return TRUE;
	return (row->versions & (plan->version == 4 ? V4 : V3)) != 0;
}

static gchar *
id_value(const gchar *text)
{
	return axis_music_tag_uuid_valid(text) ? g_strdup(text) : NULL;
}

/* A number from 1 to 999, or %NULL. */
static gchar *
number_value(gint number)
{
	if (number <= 0 || number > 999)
		return NULL;
	return g_strdup_printf("%d", number);
}

/* "4/12", or "4" without a total that holds it. */
static gchar *
position_value(
	gint number,
	gint total
){
	if (number <= 0 || number > 999)
		return NULL;
	if (total >= number && total <= 999)
		return g_strdup_printf("%d/%d", number, total);
	return g_strdup_printf("%d", number);
}

/* A total, only beside a number it holds. */
static gchar *
total_value(
	gint number,
	gint total
){
	if (number <= 0 || number > 999 || total < number || total > 999)
		return NULL;
	return g_strdup_printf("%d", total);
}

/* The field's own value, as V_TEXT writes it (or a position as V_SLASH):
 * whether it has one decides whether the field is owned. */
static gchar *
field_value(
	Field                     field,
	const AxisMusicTagFields *f
){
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
		return number_value(f->track);
	case F_TRACK_TOTAL:
		return total_value(f->track, f->track_total);
	case F_DISC:
		return number_value(f->disc);
	case F_DISC_TOTAL:
		return total_value(f->disc, f->disc_total);
	case F_DATE:
		return axis_music_tag_date_valid(f->date) ? g_strdup(f->date) : NULL;
	case F_ORIGINAL:
		return axis_music_tag_date_valid(f->original_date) ? g_strdup(f->original_date) : NULL;
	case F_RELEASE_ID:
		return id_value(f->release_id);
	case F_GROUP_ID:
		return id_value(f->group_id);
	case F_RECORDING_ID:
		return id_value(f->recording_id);
	case F_RELEASE_TRACK_ID:
		return id_value(f->release_track_id);
	case F_ARTIST_ID:
	case F_ALBUM_ARTIST_ID:
	case F_RELEASE_TYPE:
		/* Lists: field_list(). */
		return NULL;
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
	case F_RELEASE_COUNTRY:
	case F_ASIN:
	case F_SCRIPT:
	case F_DISC_ID:
	case F_COUNT:
	default:
		return NULL;
	}
}

/* A credit's artist ids: each a MusicBrainz id, at most
 * AXIS_MUSIC_TAG_IDS_MAX, in the credit's order; %NULL when there is none or
 * one is no id (a list with one missing would not be the credit's). */
static GPtrArray *
ids_list(gchar **ids)
{
	g_autoptr(GPtrArray) out = g_ptr_array_new_with_free_func(g_free);
	guint i;

	for (i = 0; ids != NULL && ids[i] != NULL; i++) {
		if (!axis_music_tag_uuid_valid(ids[i]) || out->len >= AXIS_MUSIC_TAG_IDS_MAX)
			return NULL;
		g_ptr_array_add(out, g_strdup(ids[i]));
	}
	return out->len > 0 ? g_steal_pointer(&out) : NULL;
}

/* The release's types as MusicBrainz Picard writes them: each cleaned and in
 * lower case, the primary type first, each once, at most
 * AXIS_MUSIC_TAG_TYPES_MAX; %NULL when there is none or too many. */
static GPtrArray *
types_list(gchar **types)
{
	g_autoptr(GPtrArray) out = g_ptr_array_new_with_free_func(g_free);
	guint i;
	guint k;

	for (i = 0; types != NULL && types[i] != NULL; i++) {
		g_autofree gchar *clean = axis_music_tag_clean(types[i]);
		g_autofree gchar *lower = clean != NULL ? g_utf8_strdown(clean, -1) : NULL;
		gboolean seen = FALSE;

		if (lower == NULL || lower[0] == '\0')
			continue;
		for (k = 0; k < out->len; k++)
			seen = seen || strcmp(g_ptr_array_index(out, k), lower) == 0;
		if (seen)
			continue;
		if (out->len >= AXIS_MUSIC_TAG_TYPES_MAX)
			return NULL;
		g_ptr_array_add(out, g_steal_pointer(&lower));
	}
	return out->len > 0 ? g_steal_pointer(&out) : NULL;
}

/* A list field's values, or %NULL (and %NULL for any other field). */
static GPtrArray *
field_list(
	Field                     field,
	const AxisMusicTagFields *f
){
	switch (field) {
	case F_ARTIST_ID:
		return ids_list(f->artist_ids);
	case F_ALBUM_ARTIST_ID:
		return ids_list(f->album_artist_ids);
	case F_RELEASE_TYPE:
		return types_list(f->release_types);
	default:
		return NULL;
	}
}

/* Whether Axis has a value for @field. */
static gboolean
has_value(
	Field                     field,
	const AxisMusicTagFields *f
){
	g_autofree gchar *own = field_value(field, f);
	g_autoptr(GPtrArray) list = own == NULL ? field_list(field, f) : NULL;

	return own != NULL || list != NULL;
}

/* What @row writes, or %NULL when it writes nothing here. */
static gchar *
row_value(
	const Row                *row,
	const AxisMusicTagFields *f
){
	g_autofree gchar *own = NULL;

	switch (row->form) {
	case V_SLASH:
		if (row->field == F_TRACK)
			return position_value(f->track, f->track_total);
		if (row->field == F_DISC)
			return position_value(f->disc, f->disc_total);
		return NULL;
	case V_YEAR:
		own = field_value(row->field, f);
		return own != NULL ? g_strndup(own, 4) : NULL;
	case V_DDMM:
		own = field_value(row->field, f);
		if (own == NULL || strlen(own) != 10)
			return NULL;
		return g_strdup_printf("%.2s%.2s", own + 8, own + 5);
	case V_TEXT:
		return field_value(row->field, f);
	case V_NONE:
	default:
		return NULL;
	}
}

static void
value_free(gpointer data)
{
	AxisMusicTagValue *value = data;

	g_free(value->value);
	g_free(value);
}

static void
add_value(
	AxisMusicTagPlan *plan,
	const Row        *row,
	gchar            *text,
	gsize             length
){
	AxisMusicTagValue *value = g_new0(AxisMusicTagValue, 1);

	value->id = row->id;
	value->desc = row->desc;
	value->value = text;
	value->length = length;
	g_ptr_array_add(plan->values, value);
}

/* A list's values as @plan's container writes them: one comment each in
 * FLAC; one frame in an MP3, joined by "/" in ID3v2.3 and by NUL in 2.4
 * (only when the whole fits AXIS_MUSIC_TAG_VALUE_MAX). */
static void
add_list(
	AxisMusicTagPlan *plan,
	const Row        *row,
	GPtrArray        *list
){
	g_autoptr(GString) joined = NULL;
	guint i;

	if (plan->kind == AXIS_MUSIC_TAG_FLAC) {
		for (i = 0; i < list->len; i++) {
			const gchar *one = g_ptr_array_index(list, i);

			add_value(plan, row, g_strdup(one), strlen(one));
		}
		return;
	}
	joined = g_string_new(NULL);
	for (i = 0; i < list->len; i++) {
		if (i > 0)
			g_string_append_c(joined, plan->version == 4 ? '\0' : '/');
		g_string_append(joined, g_ptr_array_index(list, i));
	}
	if (joined->len > AXIS_MUSIC_TAG_VALUE_MAX)
		return;
	add_value(plan, row, g_memdup2(joined->str, joined->len + 1), joined->len);
}

AxisMusicTagPlan *
axis_music_tag_plan_new(
	AxisMusicTagKind          kind,
	guint                     version,
	const AxisMusicTagFields *fields,
	gboolean                  other_release
){
	AxisMusicTagPlan *plan = g_new0(AxisMusicTagPlan, 1);
	const Row *rows;
	guint n;
	guint i;

	plan->kind = kind;
	plan->version = kind == AXIS_MUSIC_TAG_MP3 ? (version == 4 ? 4 : 3) : 0;
	plan->values = g_ptr_array_new_with_free_func(value_free);
	plan->other_release = other_release;
	rows = rows_of(kind, &n);
	for (i = 0; i < (guint)F_COUNT; i++) {
		if (has_value((Field)i, fields) || (other_release && (RELEASE_FIELDS & (1u << i)) != 0))
			plan->owned |= 1u << i;
	}
	for (i = 0; i < n; i++) {
		gchar *text;

		if (!of_version(plan, &rows[i]) || (plan->owned & (1u << rows[i].field)) == 0)
			continue;
		if (rows[i].form == V_LIST) {
			g_autoptr(GPtrArray) list = field_list(rows[i].field, fields);

			if (list != NULL)
				add_list(plan, &rows[i], list);
			continue;
		}
		text = row_value(&rows[i], fields);
		if (text == NULL)
			continue;
		add_value(plan, &rows[i], text, strlen(text));
	}
	return plan;
}

/* The value of the TXXX frame @item of @file, read strictly, or with one
 * terminator after it, as some taggers write it; %NULL otherwise. */
static gchar *
txxx_value(
	const AxisMusicTagFile *file,
	const AxisMusicTagItem *item
){
	g_autofree gchar *desc = NULL;
	gchar *value = NULL;
	const guint8 *body = file->region + item->offset + 10;
	gsize length = item->length - 10;

	if (axis_music_tag_id3_user_text(body, length, &desc, &value))
		return value;
	/* With one terminator: cut it, and read again. */
	if (length >= 2 && body[0] != 1 && body[0] != 2 && body[length - 1] == 0)
		return axis_music_tag_id3_user_text(body, length - 1, &desc, &value) ? value : NULL;
	if (length >= 3 && (body[0] == 1 || body[0] == 2) && body[length - 1] == 0 && body[length - 2] == 0)
		return axis_music_tag_id3_user_text(body, length - 2, &desc, &value) ? value : NULL;
	return NULL;
}

gboolean
axis_music_tag_file_of_release(
	const AxisMusicTagFile *file,
	const gchar            *release_id
){
	guint found = 0;
	guint i;
	guint k;

	if (!axis_music_tag_uuid_valid(release_id))
		return FALSE;
	if (file->kind == AXIS_MUSIC_TAG_MP3) {
		for (i = 0; file->frames != NULL && i < file->frames->len; i++) {
			const AxisMusicTagItem *item = &g_array_index(file->frames, AxisMusicTagItem, i);
			gboolean release = FALSE;
			g_autofree gchar *value = NULL;

			if (strcmp(item->id, "TXXX") != 0 || item->desc == NULL)
				continue;
			for (k = 0; k < G_N_ELEMENTS(mp3_rows); k++) {
				if (mp3_rows[k].field == F_RELEASE_ID && g_ascii_strcasecmp(mp3_rows[k].desc, item->desc) == 0)
					release = TRUE;
			}
			if (!release)
				continue;
			value = txxx_value(file, item);
			if (g_strcmp0(value, release_id) != 0)
				return FALSE;
			found++;
		}
		return found > 0;
	}
	if (file->kind == AXIS_MUSIC_TAG_FLAC) {
		for (i = 0; file->comments != NULL && i < file->comments->len; i++) {
			const AxisMusicTagItem *item = &g_array_index(file->comments, AxisMusicTagItem, i);
			const gchar *text = (const gchar *)file->region + item->offset + 4;
			gsize name;
			gboolean release = FALSE;

			if (item->desc == NULL)
				continue;
			for (k = 0; k < G_N_ELEMENTS(flac_rows); k++) {
				if (flac_rows[k].field == F_RELEASE_ID && g_ascii_strcasecmp(flac_rows[k].id, item->desc) == 0)
					release = TRUE;
			}
			if (!release)
				continue;
			name = strlen(item->desc) + 1;
			if (item->length - 4 != name + 36 || memcmp(text + name, release_id, 36) != 0)
				return FALSE;
			found++;
		}
		return found > 0;
	}
	return FALSE;
}

void
axis_music_tag_plan_free(AxisMusicTagPlan *plan)
{
	if (plan == NULL)
		return;
	g_ptr_array_unref(plan->values);
	g_free(plan);
}

gboolean
axis_music_tag_plan_owns_frame(
	const AxisMusicTagPlan *plan,
	const gchar            *id,
	const gchar            *desc
){
	guint n;
	guint i;

	if (plan->kind != AXIS_MUSIC_TAG_MP3 || id == NULL)
		return FALSE;
	(void)rows_of(plan->kind, &n);
	for (i = 0; i < n; i++) {
		const Row *row = &mp3_rows[i];

		if (!of_version(plan, row) || (plan->owned & (1u << row->field)) == 0 || strcmp(row->id, id) != 0)
			continue;
		if (row->desc == NULL)
			return TRUE;
		if (desc == NULL)
			continue;
		if (strcmp(id, "UFID") == 0 ? strcmp(row->desc, desc) == 0 : g_ascii_strcasecmp(row->desc, desc) == 0)
			return TRUE;
	}
	return FALSE;
}

gboolean
axis_music_tag_plan_owns_comment(
	const AxisMusicTagPlan *plan,
	const gchar            *name
){
	guint i;

	if (plan->kind != AXIS_MUSIC_TAG_FLAC || name == NULL)
		return FALSE;
	for (i = 0; i < G_N_ELEMENTS(flac_rows); i++) {
		if ((plan->owned & (1u << flac_rows[i].field)) != 0 && g_ascii_strcasecmp(flac_rows[i].id, name) == 0)
			return TRUE;
	}
	return FALSE;
}
