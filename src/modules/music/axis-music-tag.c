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
 * absent, or not Axis's), and kept as it is in a file of Axis's release;
 * a person's own file loses one only when it names another release
 * (AxisMusicTagKeep).  What a write would change is read here too, by the
 * same tables.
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

/* @value cleaned, cut to @max bytes. */
static gchar *
clean_to(
	const gchar *value,
	gsize        max
){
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
		if (n > max - out->len)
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

gchar *
axis_music_tag_clean(const gchar *value)
{
	return clean_to(value, AXIS_MUSIC_TAG_VALUE_MAX);
}

gboolean
axis_music_tag_clean_cuts(const gchar *value)
{
	g_autofree gchar *whole = clean_to(value, G_MAXSIZE);

	return whole != NULL && strlen(whole) > AXIS_MUSIC_TAG_VALUE_MAX;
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

/* ── The refusals' names ────────────────────────────────────────── */

const gchar *
axis_music_tag_refusal_name(AxisMusicTagRefusal refusal)
{
	/* In the enum's order. */
	static const gchar *const names[] = { "none", "id3v22", "unsynchronised", "extended_header", "footer", "tag_flags",
		"frame_flags", "plain_size_24", "aspi_seek", "junk_before_audio", "second_tag", "tag_at_end", "too_large",
		"too_many_items", "no_audio", "flac_id3_before", "flac_padding", "flac_blocks", "not_mp3_or_flac", "other",
		"stopped", "read_failed", "write_failed", "region_changed", "proof_size", "proof_audio_start",
		"proof_source_region", "proof_items", "proof_values", "proof_audio",
		"written_unreadable" };

	G_STATIC_ASSERT(G_N_ELEMENTS(names) == AXIS_MUSIC_TAG_N_REFUSALS);
	return (guint)refusal < G_N_ELEMENTS(names) ? names[refusal] : "other";
}

/* ── The fields and their keys ──────────────────────────────────── */

G_STATIC_ASSERT(AXIS_MUSIC_TAG_N_FIELDS <= 32);

/* The fields of the release (its ids, the track's ids, its facts): without
 * Axis's value, removed from a file that describes another release, since
 * the file's value is then that release's, and kept as the file has them in
 * a file of Axis's release.  Every other field without a value stays as
 * the file has it. */
#define RELEASE_FIELDS (AXIS_MUSIC_TAG_BIT(AXIS_MUSIC_TAG_FIELD_RELEASE_ID) | \
	AXIS_MUSIC_TAG_BIT(AXIS_MUSIC_TAG_FIELD_GROUP_ID) | \
	AXIS_MUSIC_TAG_BIT(AXIS_MUSIC_TAG_FIELD_RECORDING_ID) | \
	AXIS_MUSIC_TAG_BIT(AXIS_MUSIC_TAG_FIELD_RELEASE_TRACK_ID) | \
	AXIS_MUSIC_TAG_BIT(AXIS_MUSIC_TAG_FIELD_ARTIST_ID) | \
	AXIS_MUSIC_TAG_BIT(AXIS_MUSIC_TAG_FIELD_ALBUM_ARTIST_ID) | \
	AXIS_MUSIC_TAG_BIT(AXIS_MUSIC_TAG_FIELD_RELEASE_TYPE) | \
	AXIS_MUSIC_TAG_BIT(AXIS_MUSIC_TAG_FIELD_RELEASE_STATUS) | \
	AXIS_MUSIC_TAG_BIT(AXIS_MUSIC_TAG_FIELD_MEDIA) | \
	AXIS_MUSIC_TAG_BIT(AXIS_MUSIC_TAG_FIELD_BARCODE) | \
	AXIS_MUSIC_TAG_BIT(AXIS_MUSIC_TAG_FIELD_CATALOGUE) | \
	AXIS_MUSIC_TAG_BIT(AXIS_MUSIC_TAG_FIELD_LABEL) | \
	AXIS_MUSIC_TAG_BIT(AXIS_MUSIC_TAG_FIELD_RELEASE_COUNTRY) | \
	AXIS_MUSIC_TAG_BIT(AXIS_MUSIC_TAG_FIELD_ASIN) | \
	AXIS_MUSIC_TAG_BIT(AXIS_MUSIC_TAG_FIELD_SCRIPT) | \
	AXIS_MUSIC_TAG_BIT(AXIS_MUSIC_TAG_FIELD_DISC_ID))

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
	AxisMusicTagField  field;
	Form               form;
	const gchar       *id;
	const gchar       *desc;
	guint              versions;
} Row;

#define MB "http://musicbrainz.org"

/* ID3v2: what each field writes, in this order, and what else it owns. */
static const Row mp3_rows[] = {
	{ AXIS_MUSIC_TAG_FIELD_TITLE, V_TEXT, "TIT2", NULL, V34 },
	{ AXIS_MUSIC_TAG_FIELD_ARTIST, V_TEXT, "TPE1", NULL, V34 },
	{ AXIS_MUSIC_TAG_FIELD_ALBUM_ARTIST, V_TEXT, "TPE2", NULL, V34 },
	{ AXIS_MUSIC_TAG_FIELD_ALBUM, V_TEXT, "TALB", NULL, V34 },
	{ AXIS_MUSIC_TAG_FIELD_TRACK, V_SLASH, "TRCK", NULL, V34 },
	{ AXIS_MUSIC_TAG_FIELD_DISC, V_SLASH, "TPOS", NULL, V34 },
	{ AXIS_MUSIC_TAG_FIELD_DATE, V_YEAR, "TYER", NULL, V3 },
	{ AXIS_MUSIC_TAG_FIELD_DATE, V_DDMM, "TDAT", NULL, V3 },
	{ AXIS_MUSIC_TAG_FIELD_DATE, V_TEXT, "TDRC", NULL, V4 },
	{ AXIS_MUSIC_TAG_FIELD_DATE, V_NONE, "TYER", NULL, V4 },
	{ AXIS_MUSIC_TAG_FIELD_DATE, V_NONE, "TDAT", NULL, V4 },
	{ AXIS_MUSIC_TAG_FIELD_DATE, V_NONE, "TIME", NULL, V34 },
	{ AXIS_MUSIC_TAG_FIELD_DATE, V_NONE, "TDRC", NULL, V3 },
	{ AXIS_MUSIC_TAG_FIELD_ORIGINAL, V_YEAR, "TORY", NULL, V3 },
	{ AXIS_MUSIC_TAG_FIELD_ORIGINAL, V_TEXT, "TDOR", NULL, V4 },
	{ AXIS_MUSIC_TAG_FIELD_ORIGINAL, V_NONE, "TORY", NULL, V4 },
	{ AXIS_MUSIC_TAG_FIELD_ORIGINAL, V_NONE, "TDOR", NULL, V3 },
	{ AXIS_MUSIC_TAG_FIELD_ORIGINAL, V_YEAR, "TXXX", "originalyear", V34 },
	{ AXIS_MUSIC_TAG_FIELD_RELEASE_ID, V_TEXT, "TXXX", "MusicBrainz Album Id", V34 },
	{ AXIS_MUSIC_TAG_FIELD_RELEASE_ID, V_NONE, "TXXX", "MUSICBRAINZ_ALBUMID", V34 },
	{ AXIS_MUSIC_TAG_FIELD_GROUP_ID, V_TEXT, "TXXX", "MusicBrainz Release Group Id", V34 },
	{ AXIS_MUSIC_TAG_FIELD_GROUP_ID, V_NONE, "TXXX", "MUSICBRAINZ_RELEASEGROUPID", V34 },
	{ AXIS_MUSIC_TAG_FIELD_RECORDING_ID, V_TEXT, "UFID", MB, V34 },
	{ AXIS_MUSIC_TAG_FIELD_RECORDING_ID, V_TEXT, "TXXX", "MusicBrainz Track Id", V34 },
	{ AXIS_MUSIC_TAG_FIELD_RECORDING_ID, V_NONE, "TXXX", "MUSICBRAINZ_TRACKID", V34 },
	{ AXIS_MUSIC_TAG_FIELD_RELEASE_TRACK_ID, V_TEXT, "TXXX", "MusicBrainz Release Track Id", V34 },
	{ AXIS_MUSIC_TAG_FIELD_RELEASE_TRACK_ID, V_NONE, "TXXX", "MUSICBRAINZ_RELEASETRACKID", V34 },
	{ AXIS_MUSIC_TAG_FIELD_ARTIST_ID, V_LIST, "TXXX", "MusicBrainz Artist Id", V34 },
	{ AXIS_MUSIC_TAG_FIELD_ARTIST_ID, V_NONE, "TXXX", "MUSICBRAINZ_ARTISTID", V34 },
	{ AXIS_MUSIC_TAG_FIELD_ALBUM_ARTIST_ID, V_LIST, "TXXX", "MusicBrainz Album Artist Id", V34 },
	{ AXIS_MUSIC_TAG_FIELD_ALBUM_ARTIST_ID, V_NONE, "TXXX", "MUSICBRAINZ_ALBUMARTISTID", V34 },
	{ AXIS_MUSIC_TAG_FIELD_RELEASE_TYPE, V_LIST, "TXXX", "MusicBrainz Album Type", V34 },
	{ AXIS_MUSIC_TAG_FIELD_RELEASE_STATUS, V_TEXT, "TXXX", "MusicBrainz Album Status", V34 },
	{ AXIS_MUSIC_TAG_FIELD_MEDIA, V_TEXT, "TMED", NULL, V34 },
	{ AXIS_MUSIC_TAG_FIELD_BARCODE, V_TEXT, "TXXX", "BARCODE", V34 },
	{ AXIS_MUSIC_TAG_FIELD_CATALOGUE, V_TEXT, "TXXX", "CATALOGNUMBER", V34 },
	{ AXIS_MUSIC_TAG_FIELD_LABEL, V_TEXT, "TPUB", NULL, V34 },
	{ AXIS_MUSIC_TAG_FIELD_COMPILATION, V_TEXT, "TCMP", NULL, V34 },
	{ AXIS_MUSIC_TAG_FIELD_RELEASE_COUNTRY, V_NONE, "TXXX", "MusicBrainz Album Release Country", V34 },
	{ AXIS_MUSIC_TAG_FIELD_RELEASE_COUNTRY, V_NONE, "TXXX", "RELEASECOUNTRY", V34 },
	{ AXIS_MUSIC_TAG_FIELD_ASIN, V_NONE, "TXXX", "ASIN", V34 },
	{ AXIS_MUSIC_TAG_FIELD_SCRIPT, V_NONE, "TXXX", "SCRIPT", V34 },
	{ AXIS_MUSIC_TAG_FIELD_DISC_ID, V_NONE, "TXXX", "MusicBrainz Disc Id", V34 },
	{ AXIS_MUSIC_TAG_FIELD_DISC_ID, V_NONE, "TXXX", "MUSICBRAINZ_DISCID", V34 },
};

/* Vorbis comments: the same.  Each MusicBrainz id, type, status, country
 * and disc id also owns the comment named as the MP3's TXXX is described
 * ("MUSICBRAINZ ALBUM ID", in any ASCII case), which some taggers and
 * ffmpeg's copy of an MP3's tags write, so that no id of another release
 * stays beside Axis's. */
static const Row flac_rows[] = {
	{ AXIS_MUSIC_TAG_FIELD_TITLE, V_TEXT, "TITLE", NULL, 0 },
	{ AXIS_MUSIC_TAG_FIELD_ARTIST, V_TEXT, "ARTIST", NULL, 0 },
	{ AXIS_MUSIC_TAG_FIELD_ALBUM_ARTIST, V_TEXT, "ALBUMARTIST", NULL, 0 },
	{ AXIS_MUSIC_TAG_FIELD_ALBUM_ARTIST, V_NONE, "ALBUM ARTIST", NULL, 0 },
	{ AXIS_MUSIC_TAG_FIELD_ALBUM_ARTIST, V_NONE, "ALBUM_ARTIST", NULL, 0 },
	{ AXIS_MUSIC_TAG_FIELD_ALBUM, V_TEXT, "ALBUM", NULL, 0 },
	{ AXIS_MUSIC_TAG_FIELD_TRACK, V_TEXT, "TRACKNUMBER", NULL, 0 },
	{ AXIS_MUSIC_TAG_FIELD_TRACK_TOTAL, V_TEXT, "TRACKTOTAL", NULL, 0 },
	{ AXIS_MUSIC_TAG_FIELD_TRACK_TOTAL, V_TEXT, "TOTALTRACKS", NULL, 0 },
	{ AXIS_MUSIC_TAG_FIELD_DISC, V_TEXT, "DISCNUMBER", NULL, 0 },
	{ AXIS_MUSIC_TAG_FIELD_DISC_TOTAL, V_TEXT, "DISCTOTAL", NULL, 0 },
	{ AXIS_MUSIC_TAG_FIELD_DISC_TOTAL, V_TEXT, "TOTALDISCS", NULL, 0 },
	{ AXIS_MUSIC_TAG_FIELD_DATE, V_TEXT, "DATE", NULL, 0 },
	{ AXIS_MUSIC_TAG_FIELD_DATE, V_NONE, "YEAR", NULL, 0 },
	{ AXIS_MUSIC_TAG_FIELD_ORIGINAL, V_TEXT, "ORIGINALDATE", NULL, 0 },
	{ AXIS_MUSIC_TAG_FIELD_ORIGINAL, V_YEAR, "ORIGINALYEAR", NULL, 0 },
	{ AXIS_MUSIC_TAG_FIELD_RELEASE_ID, V_TEXT, "MUSICBRAINZ_ALBUMID", NULL, 0 },
	{ AXIS_MUSIC_TAG_FIELD_RELEASE_ID, V_NONE, "MUSICBRAINZ ALBUM ID", NULL, 0 },
	{ AXIS_MUSIC_TAG_FIELD_GROUP_ID, V_TEXT, "MUSICBRAINZ_RELEASEGROUPID", NULL, 0 },
	{ AXIS_MUSIC_TAG_FIELD_GROUP_ID, V_NONE, "MUSICBRAINZ RELEASE GROUP ID", NULL, 0 },
	{ AXIS_MUSIC_TAG_FIELD_RECORDING_ID, V_TEXT, "MUSICBRAINZ_TRACKID", NULL, 0 },
	{ AXIS_MUSIC_TAG_FIELD_RECORDING_ID, V_NONE, "MUSICBRAINZ TRACK ID", NULL, 0 },
	{ AXIS_MUSIC_TAG_FIELD_RELEASE_TRACK_ID, V_TEXT, "MUSICBRAINZ_RELEASETRACKID", NULL, 0 },
	{ AXIS_MUSIC_TAG_FIELD_RELEASE_TRACK_ID, V_NONE, "MUSICBRAINZ RELEASE TRACK ID", NULL, 0 },
	{ AXIS_MUSIC_TAG_FIELD_ARTIST_ID, V_LIST, "MUSICBRAINZ_ARTISTID", NULL, 0 },
	{ AXIS_MUSIC_TAG_FIELD_ARTIST_ID, V_NONE, "MUSICBRAINZ ARTIST ID", NULL, 0 },
	{ AXIS_MUSIC_TAG_FIELD_ALBUM_ARTIST_ID, V_LIST, "MUSICBRAINZ_ALBUMARTISTID", NULL, 0 },
	{ AXIS_MUSIC_TAG_FIELD_ALBUM_ARTIST_ID, V_NONE, "MUSICBRAINZ ALBUM ARTIST ID", NULL, 0 },
	{ AXIS_MUSIC_TAG_FIELD_RELEASE_TYPE, V_LIST, "RELEASETYPE", NULL, 0 },
	{ AXIS_MUSIC_TAG_FIELD_RELEASE_TYPE, V_NONE, "MUSICBRAINZ ALBUM TYPE", NULL, 0 },
	{ AXIS_MUSIC_TAG_FIELD_RELEASE_STATUS, V_TEXT, "RELEASESTATUS", NULL, 0 },
	{ AXIS_MUSIC_TAG_FIELD_RELEASE_STATUS, V_NONE, "MUSICBRAINZ ALBUM STATUS", NULL, 0 },
	{ AXIS_MUSIC_TAG_FIELD_MEDIA, V_TEXT, "MEDIA", NULL, 0 },
	{ AXIS_MUSIC_TAG_FIELD_BARCODE, V_TEXT, "BARCODE", NULL, 0 },
	{ AXIS_MUSIC_TAG_FIELD_CATALOGUE, V_TEXT, "CATALOGNUMBER", NULL, 0 },
	{ AXIS_MUSIC_TAG_FIELD_LABEL, V_TEXT, "LABEL", NULL, 0 },
	{ AXIS_MUSIC_TAG_FIELD_COMPILATION, V_TEXT, "COMPILATION", NULL, 0 },
	{ AXIS_MUSIC_TAG_FIELD_RELEASE_COUNTRY, V_NONE, "RELEASECOUNTRY", NULL, 0 },
	{ AXIS_MUSIC_TAG_FIELD_RELEASE_COUNTRY, V_NONE, "MUSICBRAINZ ALBUM RELEASE COUNTRY", NULL, 0 },
	{ AXIS_MUSIC_TAG_FIELD_ASIN, V_NONE, "ASIN", NULL, 0 },
	{ AXIS_MUSIC_TAG_FIELD_SCRIPT, V_NONE, "SCRIPT", NULL, 0 },
	{ AXIS_MUSIC_TAG_FIELD_DISC_ID, V_NONE, "MUSICBRAINZ_DISCID", NULL, 0 },
	{ AXIS_MUSIC_TAG_FIELD_DISC_ID, V_NONE, "MUSICBRAINZ DISC ID", NULL, 0 },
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
	AxisMusicTagField         field,
	const AxisMusicTagFields *f
){
	switch (field) {
	case AXIS_MUSIC_TAG_FIELD_TITLE:
		return axis_music_tag_clean(f->title);
	case AXIS_MUSIC_TAG_FIELD_ARTIST:
		return axis_music_tag_clean(f->artist);
	case AXIS_MUSIC_TAG_FIELD_ALBUM_ARTIST:
		return axis_music_tag_clean(f->album_artist);
	case AXIS_MUSIC_TAG_FIELD_ALBUM:
		return axis_music_tag_clean(f->album);
	case AXIS_MUSIC_TAG_FIELD_TRACK:
		return number_value(f->track);
	case AXIS_MUSIC_TAG_FIELD_TRACK_TOTAL:
		return total_value(f->track, f->track_total);
	case AXIS_MUSIC_TAG_FIELD_DISC:
		return number_value(f->disc);
	case AXIS_MUSIC_TAG_FIELD_DISC_TOTAL:
		return total_value(f->disc, f->disc_total);
	case AXIS_MUSIC_TAG_FIELD_DATE:
		return axis_music_tag_date_valid(f->date) ? g_strdup(f->date) : NULL;
	case AXIS_MUSIC_TAG_FIELD_ORIGINAL:
		return axis_music_tag_date_valid(f->original_date) ? g_strdup(f->original_date) : NULL;
	case AXIS_MUSIC_TAG_FIELD_RELEASE_ID:
		return id_value(f->release_id);
	case AXIS_MUSIC_TAG_FIELD_GROUP_ID:
		return id_value(f->group_id);
	case AXIS_MUSIC_TAG_FIELD_RECORDING_ID:
		return id_value(f->recording_id);
	case AXIS_MUSIC_TAG_FIELD_RELEASE_TRACK_ID:
		return id_value(f->release_track_id);
	case AXIS_MUSIC_TAG_FIELD_ARTIST_ID:
	case AXIS_MUSIC_TAG_FIELD_ALBUM_ARTIST_ID:
	case AXIS_MUSIC_TAG_FIELD_RELEASE_TYPE:
		/* Lists: field_list(). */
		return NULL;
	case AXIS_MUSIC_TAG_FIELD_RELEASE_STATUS:
		return axis_music_tag_clean(f->release_status);
	case AXIS_MUSIC_TAG_FIELD_MEDIA:
		return axis_music_tag_clean(f->media);
	case AXIS_MUSIC_TAG_FIELD_BARCODE:
		return axis_music_tag_clean(f->barcode);
	case AXIS_MUSIC_TAG_FIELD_CATALOGUE:
		return axis_music_tag_clean(f->catalogue);
	case AXIS_MUSIC_TAG_FIELD_LABEL:
		return axis_music_tag_clean(f->label);
	case AXIS_MUSIC_TAG_FIELD_COMPILATION:
		return f->compilation ? g_strdup("1") : NULL;
	case AXIS_MUSIC_TAG_FIELD_RELEASE_COUNTRY:
	case AXIS_MUSIC_TAG_FIELD_ASIN:
	case AXIS_MUSIC_TAG_FIELD_SCRIPT:
	case AXIS_MUSIC_TAG_FIELD_DISC_ID:
	case AXIS_MUSIC_TAG_N_FIELDS:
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
	AxisMusicTagField         field,
	const AxisMusicTagFields *f
){
	switch (field) {
	case AXIS_MUSIC_TAG_FIELD_ARTIST_ID:
		return ids_list(f->artist_ids);
	case AXIS_MUSIC_TAG_FIELD_ALBUM_ARTIST_ID:
		return ids_list(f->album_artist_ids);
	case AXIS_MUSIC_TAG_FIELD_RELEASE_TYPE:
		return types_list(f->release_types);
	default:
		return NULL;
	}
}

/* Whether Axis has a value for @field. */
static gboolean
has_value(
	AxisMusicTagField         field,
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
		if (row->field == AXIS_MUSIC_TAG_FIELD_TRACK)
			return position_value(f->track, f->track_total);
		if (row->field == AXIS_MUSIC_TAG_FIELD_DISC)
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
	g_clear_pointer(&value->raw, g_bytes_unref);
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

/* The fields of the mask @fields that a file of @kind keeps: in an MP3, a
 * number and its total are one frame, kept whole when either is. */
static guint32
kept_fields(
	AxisMusicTagKind kind,
	guint32          fields
){
	const guint32 track = AXIS_MUSIC_TAG_BIT(AXIS_MUSIC_TAG_FIELD_TRACK) |
		AXIS_MUSIC_TAG_BIT(AXIS_MUSIC_TAG_FIELD_TRACK_TOTAL);
	const guint32 disc = AXIS_MUSIC_TAG_BIT(AXIS_MUSIC_TAG_FIELD_DISC) |
		AXIS_MUSIC_TAG_BIT(AXIS_MUSIC_TAG_FIELD_DISC_TOTAL);

	if (kind != AXIS_MUSIC_TAG_MP3)
		return fields;
	if ((fields & track) != 0)
		fields |= track;
	if ((fields & disc) != 0)
		fields |= disc;
	return fields;
}

/* The plan, the fields of the mask @kept not Axis's in it. */
static AxisMusicTagPlan *
plan_make(
	AxisMusicTagKind          kind,
	guint                     version,
	const AxisMusicTagFields *fields,
	gboolean                  other_release,
	guint32                   kept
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
	kept = kept_fields(kind, kept);
	for (i = 0; i < (guint)AXIS_MUSIC_TAG_N_FIELDS; i++) {
		if ((kept & (1u << i)) != 0)
			continue;
		if (has_value((AxisMusicTagField)i, fields) || (other_release && (RELEASE_FIELDS & (1u << i)) != 0))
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

AxisMusicTagPlan *
axis_music_tag_plan_new(
	AxisMusicTagKind          kind,
	guint                     version,
	const AxisMusicTagFields *fields,
	gboolean                  other_release
){
	return plan_make(kind, version, fields, other_release, 0);
}

AxisMusicTagPlan *
axis_music_tag_plan_for_file(
	const AxisMusicTagFile   *file,
	const AxisMusicTagFields *fields,
	const AxisMusicTagKeep   *keep
){
	gboolean other_release;

	if (keep != NULL && keep->unless_named)
		other_release = axis_music_tag_file_names_other_release(file, fields->release_id);
	else
		other_release = !axis_music_tag_file_of_release(file, fields->release_id);
	return plan_make(file->kind, file->version, fields, other_release, keep != NULL ? keep->fields : 0);
}

AxisMusicTagPlan *
axis_music_tag_plan_of(
	AxisMusicTagKind          kind,
	guint                     version,
	const AxisMusicTagFields *fields,
	guint32                   only
){
	return plan_make(kind, version, fields, TRUE, ~kept_fields(kind, only));
}

void
axis_music_tag_old_item_free(AxisMusicTagOldItem *item)
{
	if (item == NULL)
		return;
	g_free(item->key);
	g_clear_pointer(&item->bytes, g_bytes_unref);
	g_free(item);
}

/* Whether @key names the key of @row. */
static gboolean
row_is_key(
	const Row   *row,
	const gchar *key
){
	const gsize n = strlen(row->id);

	if (row->desc == NULL)
		return strcmp(row->id, key) == 0;
	return strncmp(row->id, key, n) == 0 && key[n] == ':' && strcmp(row->desc, key + n + 1) == 0;
}

/* Whether the @length bytes of @raw are one whole frame of @version, or one
 * comment (@version 0), of the key of @row, as Axis's reader takes one. */
static gboolean
raw_whole(
	const Row    *row,
	guint         version,
	const guint8 *raw,
	gsize         length
){
	const gsize name = strlen(row->id);
	guint64 size = 0;
	guint i;

	if (version == 0) {
		for (i = 0; length >= 4 && i < 4; i++)
			size |= (guint64)raw[i] << (8 * i);
		return length > 4 + name && size == length - 4 && g_ascii_strncasecmp((const gchar *)raw + 4, row->id, name) == 0 &&
			raw[4 + name] == '=';
	}
	if (length < 10 || memcmp(raw, row->id, 4) != 0)
		return FALSE;
	for (i = 4; i < 8; i++) {
		if (version == 4 && (raw[i] & 0x80) != 0)
			return FALSE;
		size = (size << (version == 4 ? 7 : 8)) | raw[i];
	}
	return size == length - 10 && raw[9] == 0;
}

AxisMusicTagPlan *
axis_music_tag_plan_old(
	const AxisMusicTagFile  *file,
	const AxisMusicTagOld   *old,
	gchar                  **why
){
	const gboolean mp3 = file->kind == AXIS_MUSIC_TAG_MP3;
	const guint version = !mp3 ? 0 : file->version != 0 ? file->version : old->version != 0 ? old->version : 3;
	g_autoptr(AxisMusicTagPlan) plan = g_new0(AxisMusicTagPlan, 1);
	const Row *rows;
	guint n;
	guint i;
	guint k;

	*why = NULL;
	plan->kind = file->kind;
	plan->version = version;
	plan->values = g_ptr_array_new_with_free_func(value_free);
	plan->owned = kept_fields(file->kind, old->fields);
	if (mp3 && old->items->len > 0 && old->version != version) {
		*why = g_strdup_printf("its tag is of ID3v2.%u, and the old values are of another version", version);
		return NULL;
	}
	rows = rows_of(file->kind, &n);
	for (i = 0; i < n; i++) {
		if (!of_version(plan, &rows[i]) || (plan->owned & (1u << rows[i].field)) == 0)
			continue;
		for (k = 0; k < old->items->len; k++) {
			const AxisMusicTagOldItem *item = g_ptr_array_index(old->items, k);
			AxisMusicTagValue *value;
			AxisMusicTagFile held;
			AxisMusicTagItem whole;
			gsize length = 0;
			gconstpointer raw = g_bytes_get_data(item->bytes, &length);

			if (!row_is_key(&rows[i], item->key) || raw == NULL || !raw_whole(&rows[i], version, raw, length))
				continue;
			memset(&held, 0, sizeof(held));
			memset(&whole, 0, sizeof(whole));
			held.kind = file->kind;
			held.version = version;
			held.region = (guint8 *)raw;
			whole.length = (guint32)length;
			if (mp3)
				g_strlcpy(whole.id, rows[i].id, sizeof(whole.id));
			whole.desc = (gchar *)(mp3 ? rows[i].desc : rows[i].id);
			value = g_new0(AxisMusicTagValue, 1);
			value->id = rows[i].id;
			value->desc = rows[i].desc;
			value->raw = g_bytes_ref(item->bytes);
			value->value = axis_music_tag_item_value(&held, &whole, &value->length);
			g_ptr_array_add(plan->values, value);
		}
	}
	/* (Each item is of one key: one left over is no item of these fields.) */
	if (plan->values->len != old->items->len) {
		*why = g_strdup("an old value is not one that Axis can write");
		return NULL;
	}
	return g_steal_pointer(&plan);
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

GPtrArray *
axis_music_tag_file_release_ids(const AxisMusicTagFile *file)
{
	GPtrArray *out = g_ptr_array_new_with_free_func(g_free);
	gboolean mp3 = file->kind == AXIS_MUSIC_TAG_MP3;
	GArray *items = mp3 ? file->frames : file->comments;
	const Row *rows;
	guint n;
	guint i;
	guint k;

	rows = rows_of(file->kind, &n);
	for (i = 0; items != NULL && i < items->len; i++) {
		const AxisMusicTagItem *item = &g_array_index(items, AxisMusicTagItem, i);
		gboolean release = FALSE;
		gchar *value = NULL;

		if (item->desc == NULL || (mp3 && strcmp(item->id, "TXXX") != 0))
			continue;
		for (k = 0; k < n; k++) {
			if (rows[k].field == AXIS_MUSIC_TAG_FIELD_RELEASE_ID &&
			    g_ascii_strcasecmp(mp3 ? rows[k].desc : rows[k].id, item->desc) == 0)
				release = TRUE;
		}
		if (!release)
			continue;
		if (mp3) {
			value = txxx_value(file, item);
		} else {
			const gchar *text = (const gchar *)file->region + item->offset + 4 + strlen(item->desc) + 1;
			gsize length = item->length - 4 - strlen(item->desc) - 1;

			if (length > 0 && memchr(text, 0, length) == NULL)
				value = g_strndup(text, length);
		}
		g_ptr_array_add(out, value != NULL ? value : g_strdup(""));
	}
	return out;
}

gboolean
axis_music_tag_file_of_release(
	const AxisMusicTagFile *file,
	const gchar            *release_id
){
	g_autoptr(GPtrArray) ids = NULL;
	guint i;

	if (!axis_music_tag_uuid_valid(release_id))
		return FALSE;
	ids = axis_music_tag_file_release_ids(file);
	for (i = 0; i < ids->len; i++) {
		if (strcmp(g_ptr_array_index(ids, i), release_id) != 0)
			return FALSE;
	}
	return ids->len > 0;
}

gboolean
axis_music_tag_file_names_other_release(
	const AxisMusicTagFile *file,
	const gchar            *release_id
){
	g_autoptr(GPtrArray) ids = NULL;
	guint i;

	if (!axis_music_tag_uuid_valid(release_id))
		return FALSE;
	ids = axis_music_tag_file_release_ids(file);
	for (i = 0; i < ids->len; i++) {
		g_autofree gchar *id = g_ascii_strdown(g_ptr_array_index(ids, i), -1);

		if (!axis_music_tag_uuid_valid(id) || strcmp(id, release_id) == 0)
			return FALSE;
	}
	return ids->len > 0;
}

void
axis_music_tag_plan_free(AxisMusicTagPlan *plan)
{
	if (plan == NULL)
		return;
	g_ptr_array_unref(plan->values);
	g_free(plan);
}

/* Whether a frame @id with @desc is of the key of @row: a text frame by its
 * id, a TXXX frame by its description (ASCII case ignored), a UFID frame by
 * its owner (exactly). */
static gboolean
row_is_frame(
	const Row   *row,
	const gchar *id,
	const gchar *desc
){
	if (strcmp(row->id, id) != 0)
		return FALSE;
	if (row->desc == NULL)
		return TRUE;
	if (desc == NULL)
		return FALSE;
	return strcmp(id, "UFID") == 0 ? strcmp(row->desc, desc) == 0 : g_ascii_strcasecmp(row->desc, desc) == 0;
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

		if (of_version(plan, row) && (plan->owned & (1u << row->field)) != 0 && row_is_frame(row, id, desc))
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

/* ── What a write would change ──────────────────────────────────── */

static void
held_free(gpointer data)
{
	AxisMusicTagHeld *held = data;

	g_free(held->value);
	g_bytes_unref(held->bytes);
	g_free(held);
}

static void
change_free(gpointer data)
{
	AxisMusicTagChange *change = data;

	g_ptr_array_unref(change->before);
	g_ptr_array_unref(change->after);
	g_free(change);
}

void
axis_music_tag_changes_free(AxisMusicTagChanges *changes)
{
	if (changes == NULL)
		return;
	g_ptr_array_unref(changes->keys);
	g_free(changes);
}

gboolean
axis_music_tag_position_read(
	const gchar *text,
	gsize        length,
	gint64      *number,
	gint64      *total
){
	gsize i = 0;
	guint part;

	*number = 0;
	*total = -1;
	for (part = 0; part < 2; part++) {
		gsize start = i;
		gint64 v = 0;

		while (i < length && g_ascii_isdigit(text[i]) && i - start < 9)
			v = v * 10 + (text[i++] - '0');
		if (i == start)
			return FALSE;
		if (part == 0)
			*number = v;
		else
			*total = v;
		if (i == length)
			return TRUE;
		if (part == 1 || text[i++] != '/')
			return FALSE;
	}
	return FALSE;
}

/* Whether the file's @held is Axis's @value of @field. */
static gboolean
same_value(
	AxisMusicTagField        field,
	const AxisMusicTagHeld  *held,
	const AxisMusicTagValue *value
){
	gint64 a;
	gint64 a_total;
	gint64 b;
	gint64 b_total;

	if (value->raw != NULL && g_bytes_equal(held->bytes, value->raw))
		return TRUE;
	if (held->value == NULL || value->value == NULL)
		return FALSE;
	if (held->length == value->length && memcmp(held->value, value->value, value->length) == 0)
		return TRUE;
	switch (field) {
	case AXIS_MUSIC_TAG_FIELD_TRACK:
	case AXIS_MUSIC_TAG_FIELD_TRACK_TOTAL:
	case AXIS_MUSIC_TAG_FIELD_DISC:
	case AXIS_MUSIC_TAG_FIELD_DISC_TOTAL:
		return axis_music_tag_position_read(held->value, held->length, &a, &a_total) &&
			axis_music_tag_position_read(value->value, value->length, &b, &b_total) && a == b && a_total == b_total;
	default:
		return FALSE;
	}
}

/* The key of @row in @file and in @plan, or %NULL when neither has it. */
static AxisMusicTagChange *
change_of(
	const AxisMusicTagFile *file,
	const AxisMusicTagPlan *plan,
	const Row              *row
){
	gboolean mp3 = file->kind == AXIS_MUSIC_TAG_MP3;
	GArray *items = mp3 ? file->frames : file->comments;
	AxisMusicTagChange *change = g_new0(AxisMusicTagChange, 1);
	guint i;

	change->field = row->field;
	change->id = row->id;
	change->desc = row->desc;
	change->before = g_ptr_array_new_with_free_func(held_free);
	change->after = g_ptr_array_new_with_free_func(value_free);
	for (i = 0; items != NULL && i < items->len; i++) {
		const AxisMusicTagItem *item = &g_array_index(items, AxisMusicTagItem, i);
		AxisMusicTagHeld *held;

		if (mp3 ? !row_is_frame(row, item->id, item->desc) : (item->desc == NULL ||
		    g_ascii_strcasecmp(row->id, item->desc) != 0))
			continue;
		held = g_new0(AxisMusicTagHeld, 1);
		held->value = axis_music_tag_item_value(file, item, &held->length);
		held->bytes = g_bytes_new(file->region + item->offset, item->length);
		g_ptr_array_add(change->before, held);
	}
	for (i = 0; i < plan->values->len; i++) {
		const AxisMusicTagValue *value = g_ptr_array_index(plan->values, i);
		AxisMusicTagValue *copy;

		if (strcmp(value->id, row->id) != 0 || g_strcmp0(value->desc, row->desc) != 0)
			continue;
		copy = g_new0(AxisMusicTagValue, 1);
		*copy = *value;
		copy->value = value->value != NULL ? g_memdup2(value->value, value->length + 1) : NULL;
		copy->raw = value->raw != NULL ? g_bytes_ref(value->raw) : NULL;
		g_ptr_array_add(change->after, copy);
	}
	if (change->before->len == 0 && change->after->len == 0) {
		change_free(change);
		return NULL;
	}
	if (change->before->len == 0) {
		change->effect = AXIS_MUSIC_TAG_ADDED;
	} else if (change->after->len == 0) {
		change->effect = AXIS_MUSIC_TAG_REMOVED;
	} else {
		change->effect = change->before->len == change->after->len ? AXIS_MUSIC_TAG_SAME : AXIS_MUSIC_TAG_CHANGED;
		for (i = 0; change->effect == AXIS_MUSIC_TAG_SAME && i < change->before->len; i++) {
			if (!same_value(row->field, g_ptr_array_index(change->before, i), g_ptr_array_index(change->after, i)))
				change->effect = AXIS_MUSIC_TAG_CHANGED;
		}
	}
	return change;
}

AxisMusicTagChanges *
axis_music_tag_compared(
	const AxisMusicTagFile *file,
	const AxisMusicTagPlan *plan
){
	AxisMusicTagChanges *changes = g_new0(AxisMusicTagChanges, 1);
	const Row *rows;
	guint32 seen = 0;
	guint n;
	guint i;

	changes->keys = g_ptr_array_new_with_free_func(change_free);
	rows = rows_of(plan->kind, &n);
	for (i = 0; plan->kind == file->kind && i < n; i++) {
		AxisMusicTagChange *change;

		if (!of_version(plan, &rows[i]) || (plan->owned & (1u << rows[i].field)) == 0)
			continue;
		change = change_of(file, plan, &rows[i]);
		if (change == NULL)
			continue;
		g_ptr_array_add(changes->keys, change);
		seen |= 1u << rows[i].field;
		if (change->effect != AXIS_MUSIC_TAG_SAME)
			changes->changed |= 1u << rows[i].field;
	}
	changes->same = seen & ~changes->changed;
	return changes;
}

AxisMusicTagChanges *
axis_music_tag_would_change(
	const AxisMusicTagFile  *file,
	const AxisMusicTagPlan  *plan,
	AxisMusicTagRefusal     *refusal,
	gchar                  **why
){
	g_autoptr(AxisMusicTagChanges) changes = axis_music_tag_compared(file, plan);

	*refusal = AXIS_MUSIC_TAG_REFUSAL_NONE;
	*why = NULL;
	/* (A plan of another kind than the file's is refused here too.) */
	if (changes->changed != 0 || plan->kind != file->kind) {
		gsize length = 0;
		g_autofree guint8 *region = axis_music_tag_region_new_full(file, plan, &length, refusal, why);

		if (region == NULL)
			return NULL;
	}
	return g_steal_pointer(&changes);
}
