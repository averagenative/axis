/*
 * axis-meta-musicbrainz-parse.c - MusicBrainz's answers, read strictly
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Each entry of a list is read whole or left out: a field of the wrong type,
 * a text past AXIS_META_MUSIC_STRING_MAX_BYTES, an id that is not a UUID, a
 * date or a length of another form leaves the entry out, with the first
 * reason kept for the page (AxisMetaMusicbrainzPage.why).  A word that Axis
 * does not know (a new type, a new status) is no reason to leave an entry
 * out: it is kept as unknown.
 */

#include "meta/axis-meta-musicbrainz-parse.h"
#include "meta/axis-meta-musicbrainz-assumed.h"
#include "meta/axis-meta-musicbrainz.h"

#include <string.h>

#include "meta/axis-meta-json.h"

#define LABEL AXIS_META_MUSICBRAINZ_LABEL

void
axis_meta_musicbrainz_page_init(AxisMetaMusicbrainzPage *page)
{
	memset(page, 0, sizeof(*page));
	page->count = -1;
	page->offset = -1;
}

void
axis_meta_musicbrainz_page_clear(AxisMetaMusicbrainzPage *page)
{
	if (page == NULL)
		return;
	g_clear_pointer(&page->why, g_free);
}

/* ── Fields ─────────────────────────────────────────────────────── */

/* Why an entry is left out (the first reason wins); FALSE. */
static gboolean
bad(
	const gchar **why,
	const gchar  *reason
){
	if (*why == NULL)
		*why = reason;
	return FALSE;
}

/* A text member: missing, null or empty after cleaning is %NULL; a string
 * cleaned and cut to @max_chars.  Another type, or a text longer than
 * AXIS_META_MUSIC_STRING_MAX_BYTES, is no shape Axis reads. */
static gboolean
text(
	const AxisJsonNode  *object,
	const gchar         *name,
	guint                max_chars,
	gchar              **out,
	const gchar        **why
){
	const AxisJsonNode *node = axis_json_member(object, name);
	const gchar *value;

	*out = NULL;
	if (node == NULL || axis_json_type(node) == AXIS_JSON_NULL)
		return TRUE;
	value = axis_json_string(node);
	if (value == NULL)
		return bad(why, "a text is not a string");
	if (strlen(value) > AXIS_META_MUSIC_STRING_MAX_BYTES)
		return bad(why, "a text is longer than Axis reads");
	*out = axis_meta_clean_text(value, max_chars);
	return TRUE;
}

/* As text(), for a member that must be there. */
static gboolean
required_text(
	const AxisJsonNode  *object,
	const gchar         *name,
	guint                max_chars,
	gchar              **out,
	const gchar        **why,
	const gchar         *reason
){
	if (!text(object, name, max_chars, out, why))
		return FALSE;
	if (*out == NULL)
		return bad(why, reason);
	return TRUE;
}

/* A MusicBrainz id member that must be there. */
static gboolean
mbid(
	const AxisJsonNode  *object,
	const gchar         *name,
	gchar              **out,
	const gchar        **why
){
	const gchar *value = axis_json_string(axis_json_member(object, name));

	*out = NULL;
	if (!axis_meta_mbid_valid(value))
		return bad(why, "its id is not a MusicBrainz id");
	*out = g_strdup(value);
	return TRUE;
}

/* A whole number member within [@min, @max]: missing or null is @absent. */
static gboolean
number(
	const AxisJsonNode  *object,
	const gchar         *name,
	gint64               min,
	gint64               max,
	gint64               absent,
	gint64              *out,
	const gchar        **why
){
	const AxisJsonNode *node = axis_json_member(object, name);

	*out = absent;
	if (node == NULL || axis_json_type(node) == AXIS_JSON_NULL)
		return TRUE;
	if (axis_json_type(node) != AXIS_JSON_NUMBER || !axis_json_get_integer(node, min, max, out))
		return bad(why, "a number is out of range");
	return TRUE;
}

/* A word of MusicBrainz's, in lower case, when @valid knows it; %NULL for
 * none or for one Axis does not know. */
static gchar *
word(
	const AxisJsonNode *object,
	const gchar        *name,
	gboolean          (*valid)(const gchar *)
){
	const gchar *value = axis_json_string(axis_json_member(object, name));
	g_autofree gchar *lower = NULL;

	if (value == NULL || strlen(value) > 64)
		return NULL;
	lower = g_ascii_strdown(value, -1);
	return valid(lower) ? g_steal_pointer(&lower) : NULL;
}

/* A country code, or %NULL. */
static gchar *
country(const AxisJsonNode *object)
{
	const gchar *value = axis_json_string(axis_json_member(object, "country"));

	return axis_meta_country_valid(value) ? g_strdup(value) : NULL;
}

/* An array member: missing or null is %NULL with %TRUE; another type is no
 * shape Axis reads. */
static gboolean
array(
	const AxisJsonNode   *object,
	const gchar          *name,
	const AxisJsonNode  **out,
	const gchar         **why
){
	const AxisJsonNode *node = axis_json_member(object, name);

	*out = NULL;
	if (node == NULL || axis_json_type(node) == AXIS_JSON_NULL)
		return TRUE;
	if (axis_json_type(node) != AXIS_JSON_ARRAY)
		return bad(why, "a list is not a list");
	*out = node;
	return TRUE;
}

gboolean
axis_meta_musicbrainz_date(
	const gchar            *text,
	gchar                 **date,
	AxisMetaDatePrecision  *precision
){
	gsize n = text != NULL ? strlen(text) : 0;
	gchar full[11];
	guint i;

	*date = NULL;
	*precision = AXIS_META_DATE_UNKNOWN;
	if (n == 0)
		return TRUE;
	if (n != 4 && n != 7 && n != 10)
		return FALSE;
	for (i = 0; i < n; i++) {
		if (i == 4 || i == 7) {
			if (text[i] != '-')
				return FALSE;
		} else if (!g_ascii_isdigit(text[i])) {
			return FALSE;
		}
	}
	memcpy(full, text, n);
	if (n == 4)
		memcpy(full + 4, "-01-01", 6);
	else if (n == 7)
		memcpy(full + 7, "-01", 3);
	full[10] = '\0';
	if (!axis_meta_date_valid(full))
		return FALSE;
	*date = g_strdup(full);
	*precision = n == 4 ? AXIS_META_DATE_YEAR : n == 7 ? AXIS_META_DATE_MONTH : AXIS_META_DATE_DAY;
	return TRUE;
}

static gboolean
date_member(
	const AxisJsonNode     *object,
	const gchar            *name,
	gchar                 **date,
	AxisMetaDatePrecision  *precision,
	const gchar           **why
){
	const AxisJsonNode *node = axis_json_member(object, name);

	*date = NULL;
	*precision = AXIS_META_DATE_UNKNOWN;
	if (node == NULL || axis_json_type(node) == AXIS_JSON_NULL)
		return TRUE;
	if (axis_json_string(node) == NULL || !axis_meta_musicbrainz_date(axis_json_string(node), date, precision))
		return bad(why, "a date is not of the form YYYY, YYYY-MM or YYYY-MM-DD");
	return TRUE;
}

/* A joining phrase as written (its spaces kept), or %NULL for none. */
static gboolean
join_phrase(
	const AxisJsonNode  *object,
	gchar              **out,
	const gchar        **why
){
	const AxisJsonNode *node = axis_json_member(object, "joinphrase");
	const gchar *value;
	const gchar *p;

	*out = NULL;
	if (node == NULL || axis_json_type(node) == AXIS_JSON_NULL)
		return TRUE;
	value = axis_json_string(node);
	if (value == NULL || strlen(value) > 64)
		return bad(why, "a credit's joining phrase is not a short text");
	for (p = value; *p != '\0'; p = g_utf8_next_char(p)) {
		gunichar c = g_utf8_get_char(p);

		if (g_unichar_iscntrl(c) || g_unichar_type(c) == G_UNICODE_FORMAT || c == 0x2028 || c == 0x2029)
			return bad(why, "a credit's joining phrase is not clean");
	}
	if (value[0] != '\0')
		*out = g_strdup(value);
	return TRUE;
}

/* An artist credit: missing or null is %NULL with %TRUE. */
static gboolean
credits(
	const AxisJsonNode  *object,
	GPtrArray          **out,
	const gchar        **why
){
	const AxisJsonNode *list;
	g_autoptr(GPtrArray) result = NULL;
	guint i;

	*out = NULL;
	if (!array(object, "artist-credit", &list, why))
		return FALSE;
	if (list == NULL)
		return TRUE;
	if (axis_json_length(list) > AXIS_META_MUSIC_MAX_CREDITS)
		return bad(why, "its artist credit names too many artists");
	result = axis_meta_music_credits_new();
	for (i = 0; i < axis_json_length(list); i++) {
		const AxisJsonNode *item = axis_json_element(list, i);
		const AxisJsonNode *artist = axis_json_member(item, "artist");
		AxisMetaMusicCredit *credit;
		g_autofree gchar *name = NULL;

		if (axis_json_type(item) != AXIS_JSON_OBJECT || axis_json_type(artist) != AXIS_JSON_OBJECT)
			return bad(why, "an artist of its credit is not of the shape Axis reads");
		credit = g_new0(AxisMetaMusicCredit, 1);
		g_ptr_array_add(result, credit);
		if (!mbid(artist, "id", &credit->artist_mbid, why) ||
		    !required_text(artist, "name", AXIS_META_MUSIC_NAME_MAX_CHARS, &credit->artist_name, why,
		        "an artist of its credit has no name") ||
		    !text(artist, "sort-name", AXIS_META_MUSIC_NAME_MAX_CHARS, &credit->artist_sort_name, why) ||
		    !text(artist, "disambiguation", AXIS_META_MUSIC_NAME_MAX_CHARS, &credit->artist_disambiguation, why) ||
		    !text(item, "name", AXIS_META_MUSIC_NAME_MAX_CHARS, &name, why) || !join_phrase(item, &credit->join, why))
			return FALSE;
		if (name != NULL && strcmp(name, credit->artist_name) != 0)
			credit->credited = g_steal_pointer(&name);
	}
	*out = g_steal_pointer(&result);
	return TRUE;
}

/* ── An artist ──────────────────────────────────────────────────── */

static AxisMetaMusicArtist *
read_artist(
	const AxisJsonNode  *object,
	gboolean             scored,
	const gchar        **why
){
	g_autoptr(AxisMetaMusicArtist) artist = axis_meta_music_artist_new();
	gint64 score = -1;

	if (axis_json_type(object) != AXIS_JSON_OBJECT) {
		bad(why, "it is not an object");
		return NULL;
	}
	if (!mbid(object, "id", &artist->mbid, why) ||
	    !required_text(object, "name", AXIS_META_MUSIC_NAME_MAX_CHARS, &artist->name, why, "it has no name") ||
	    !text(object, "sort-name", AXIS_META_MUSIC_NAME_MAX_CHARS, &artist->sort_name, why) ||
	    !text(object, "disambiguation", AXIS_META_MUSIC_NAME_MAX_CHARS, &artist->disambiguation, why) ||
	    (scored && !number(object, "score", 0, 100, 0, &score, why)))
		return NULL;
	artist->type = word(object, "type", axis_meta_music_artist_type_valid);
	artist->country = country(object);
	artist->score = scored ? (gint)score : -1;
	return g_steal_pointer(&artist);
}

/* The id of an entry left out, safe to show: its UUID, or its first
 * characters cleaned. */
static gchar *
entry_id(const AxisJsonNode *object)
{
	const gchar *id = axis_json_string(axis_json_member(object, "id"));
	g_autofree gchar *clean = NULL;

	if (id == NULL)
		return g_strdup("without an id");
	if (axis_meta_mbid_valid(id))
		return g_strdup(id);
	clean = axis_meta_clean_text(id, 40);
	return clean != NULL ? g_strdup_printf("\"%s\"", clean) : g_strdup("without an id");
}

/* One entry of @list left out: counted, and the first one's reason kept. */
static void
left_out(
	AxisMetaMusicbrainzPage *page,
	const gchar             *what,
	const AxisJsonNode      *object,
	const gchar             *why
){
	page->left_out++;
	if (page->why == NULL) {
		g_autofree gchar *id = entry_id(object);

		page->why = g_strdup_printf("%s %s is left out: %s", what, id, why != NULL ? why : "it is not of the shape "
			"Axis reads");
	}
}

/* The entries of @list from @next on, past the @most that Axis keeps of one
 * page: left out too, so that what a page kept and left out is always what
 * it listed, and a page read in part is never taken for a whole one. */
static void
left_over(
	AxisMetaMusicbrainzPage *page,
	const gchar             *what,
	const AxisJsonNode      *list,
	guint                    next,
	guint                    most
){
	guint rest = axis_json_length(list) > next ? axis_json_length(list) - next : 0;

	if (rest == 0)
		return;
	page->left_out += rest;
	if (page->why == NULL)
		page->why = g_strdup_printf("Axis keeps at most %u %s of one page: the %u after them are left out", most, what,
			rest);
}

/* The list member @name of the root and the page's numbers; %NULL with the
 * error set when the frame cannot be read. */
static const AxisJsonNode *
frame(
	AxisJsonDoc              *doc,
	const gchar              *name,
	const gchar              *count_name,
	const gchar              *offset_name,
	AxisMetaMusicbrainzPage  *page,
	GError                  **error
){
	const AxisJsonNode *root = axis_json_doc_get_root(doc);
	const AxisJsonNode *list = axis_json_member(root, name);
	const AxisJsonNode *count = axis_json_member(root, count_name);
	const AxisJsonNode *offset = axis_json_member(root, offset_name);
	gint64 value;

	if (axis_json_type(list) != AXIS_JSON_ARRAY) {
		g_autofree gchar *why = g_strdup_printf("it has no list \"%s\"", name);

		axis_meta_json_unreadable(LABEL, error, why);
		return NULL;
	}
	if (axis_json_type(count) == AXIS_JSON_NUMBER && axis_json_get_integer(count, 0, G_MAXINT32, &value))
		page->count = value;
	if (axis_json_type(offset) == AXIS_JSON_NUMBER && axis_json_get_integer(offset, 0, G_MAXINT32, &value))
		page->offset = value;
	page->listed = axis_json_length(list);
	return list;
}

gboolean
axis_meta_musicbrainz_parse_artists(
	const gchar               *data,
	gsize                      length,
	GPtrArray                **artists,
	AxisMetaMusicbrainzPage   *page,
	GError                   **error
){
	g_autoptr(AxisJsonDoc) doc = axis_meta_json_parse(LABEL, data, length, error);
	g_autoptr(GPtrArray) result = NULL;
	const AxisJsonNode *list;
	guint i;

	*artists = NULL;
	axis_meta_musicbrainz_page_init(page);
	if (doc == NULL || (list = frame(doc, "artists", "count", "offset", page, error)) == NULL)
		return FALSE;
	result = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_music_artist_free);
	for (i = 0; i < axis_json_length(list) && result->len < AXIS_META_MAX_RESULTS; i++) {
		const AxisJsonNode *item = axis_json_element(list, i);
		const gchar *why = NULL;
		AxisMetaMusicArtist *artist = read_artist(item, TRUE, &why);
		gchar *problem = NULL;

		if (artist != NULL && !axis_meta_music_artist_check(artist, &problem)) {
			axis_meta_music_artist_free(g_steal_pointer(&artist));
			why = "it is not of the shape Axis reads";
		}
		g_free(problem);
		if (artist == NULL)
			left_out(page, "the artist", item, why);
		else
			g_ptr_array_add(result, artist);
	}
	left_over(page, "artists", list, i, AXIS_META_MAX_RESULTS);
	*artists = g_steal_pointer(&result);
	return TRUE;
}

gboolean
axis_meta_musicbrainz_parse_artist(
	const gchar           *data,
	gsize                  length,
	AxisMetaMusicArtist  **artist,
	GError               **error
){
	g_autoptr(AxisJsonDoc) doc = axis_meta_json_parse(LABEL, data, length, error);
	g_autofree gchar *problem = NULL;
	const gchar *why = NULL;
	AxisMetaMusicArtist *read;

	*artist = NULL;
	if (doc == NULL)
		return FALSE;
	read = read_artist(axis_json_doc_get_root(doc), FALSE, &why);
	if (read == NULL)
		return axis_meta_json_unreadable(LABEL, error, why != NULL ? why : "it is not an artist");
	if (!axis_meta_music_artist_check(read, &problem)) {
		axis_meta_music_artist_free(read);
		return axis_meta_json_unreadable(LABEL, error, problem);
	}
	read->detail = TRUE;
	*artist = read;
	return TRUE;
}

/* ── A release group: an album ──────────────────────────────────── */

static AxisMetaTitle *
read_group(
	const AxisJsonNode  *object,
	gboolean             detail,
	const gchar        **why
){
	g_autoptr(AxisMetaTitle) title = axis_meta_title_new(AXIS_META_KIND_ALBUM);
	g_autofree gchar *id = NULL;
	const AxisJsonNode *types;
	AxisMetaAlbum *album;
	guint i;

	if (axis_json_type(object) != AXIS_JSON_OBJECT) {
		bad(why, "it is not an object");
		return NULL;
	}
	album = title->album = axis_meta_album_new();
	if (!mbid(object, "id", &id, why) ||
	    !required_text(object, "title", AXIS_META_TITLE_MAX_CHARS, &title->title, why, "it has no title") ||
	    !text(object, "disambiguation", AXIS_META_MUSIC_NAME_MAX_CHARS, &album->disambiguation, why) ||
	    !date_member(object, "first-release-date", &title->release_date, &album->precision, why) ||
	    !array(object, "secondary-types", &types, why) || !credits(object, &album->credits, why))
		return NULL;
	album->primary_type = word(object, "primary-type", axis_meta_music_primary_valid);
	/* The types Axis knows, each once; a new one is not a reason to leave
	 * the album out, but it is not a plain album of its primary type
	 * either: it is kept as "unknown", once. */
	album->secondary_types = g_ptr_array_new_with_free_func(g_free);
	for (i = 0; types != NULL && i < axis_json_length(types); i++) {
		const gchar *type = axis_json_string(axis_json_element(types, i));
		g_autofree gchar *lower = type != NULL && strlen(type) <= 64 ? g_ascii_strdown(type, -1) : NULL;
		guint j;
		gboolean twice = FALSE;

		if (lower == NULL || !axis_meta_music_secondary_valid(lower)) {
			g_free(lower);
			lower = g_strdup(AXIS_META_MUSIC_SECONDARY_UNKNOWN);
		}
		for (j = 0; j < album->secondary_types->len && !twice; j++)
			twice = strcmp(g_ptr_array_index(album->secondary_types, j), lower) == 0;
		if (!twice && album->secondary_types->len < AXIS_META_MUSIC_MAX_SECONDARY)
			g_ptr_array_add(album->secondary_types, g_steal_pointer(&lower));
	}
	title->provider = g_strdup(AXIS_META_MUSICBRAINZ_NAME);
	title->provider_id = g_strdup(id);
	axis_meta_title_add_id(title, AXIS_META_MUSICBRAINZ_SCHEME, id);
	title->year = axis_meta_json_year_of(title->release_date);
	title->poster_ref = g_strdup_printf("/release-group/%s", id);
	title->detail = detail;
	title->adult_known = TRUE;
	return g_steal_pointer(&title);
}

gboolean
axis_meta_musicbrainz_parse_groups(
	const gchar               *data,
	gsize                      length,
	gboolean                   browse,
	GPtrArray                **titles,
	AxisMetaMusicbrainzPage   *page,
	GError                   **error
){
	g_autoptr(AxisJsonDoc) doc = axis_meta_json_parse(LABEL, data, length, error);
	g_autoptr(GPtrArray) result = NULL;
	const AxisJsonNode *list;
	guint i;

	*titles = NULL;
	axis_meta_musicbrainz_page_init(page);
	if (doc == NULL || (list = frame(doc, "release-groups", browse ? AXIS_META_MUSICBRAINZ_GROUPS_COUNT : "count",
	        browse ? AXIS_META_MUSICBRAINZ_GROUPS_OFFSET : "offset", page, error)) == NULL)
		return FALSE;
	result = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_title_free);
	for (i = 0; i < axis_json_length(list) && result->len < AXIS_META_MUSIC_MAX_GROUPS; i++) {
		const AxisJsonNode *item = axis_json_element(list, i);
		const gchar *why = NULL;
		AxisMetaTitle *title = read_group(item, FALSE, &why);
		gchar *problem = NULL;

		if (title != NULL && !axis_meta_title_check(title, AXIS_META_MUSICBRAINZ_NAME, &problem)) {
			axis_meta_title_free(g_steal_pointer(&title));
			why = "it is not of the shape Axis reads";
		}
		g_free(problem);
		if (title == NULL)
			left_out(page, "the album", item, why);
		else
			g_ptr_array_add(result, title);
	}
	left_over(page, "albums", list, i, AXIS_META_MUSIC_MAX_GROUPS);
	*titles = g_steal_pointer(&result);
	return TRUE;
}

gboolean
axis_meta_musicbrainz_parse_group(
	const gchar     *data,
	gsize            length,
	AxisMetaTitle  **title,
	GError         **error
){
	g_autoptr(AxisJsonDoc) doc = axis_meta_json_parse(LABEL, data, length, error);
	g_autofree gchar *problem = NULL;
	const gchar *why = NULL;
	AxisMetaTitle *read;

	*title = NULL;
	if (doc == NULL)
		return FALSE;
	read = read_group(axis_json_doc_get_root(doc), TRUE, &why);
	if (read == NULL)
		return axis_meta_json_unreadable(LABEL, error, why != NULL ? why : "it is not an album");
	if (!axis_meta_title_check(read, AXIS_META_MUSICBRAINZ_NAME, &problem)) {
		axis_meta_title_free(read);
		return axis_meta_json_unreadable(LABEL, error, problem);
	}
	*title = read;
	return TRUE;
}

/* ── A release with its media ───────────────────────────────────── */

static GPtrArray *
isrcs(const AxisJsonNode *list)
{
	GPtrArray *result = NULL;
	guint i;

	if (axis_json_type(list) != AXIS_JSON_ARRAY)
		return NULL;
	result = g_ptr_array_new_with_free_func(g_free);
	for (i = 0; i < axis_json_length(list) && result->len < AXIS_META_MUSIC_MAX_ISRCS; i++) {
		const gchar *isrc = axis_json_string(axis_json_element(list, i));

		/* One that is not an ISRC is no reason to leave the song out. */
		if (axis_meta_music_isrc_valid(isrc))
			g_ptr_array_add(result, g_strdup(isrc));
	}
	return result;
}

static AxisMetaMusicTrack *
read_track(
	const AxisJsonNode  *object,
	const gchar        **why
){
	g_autoptr(AxisMetaMusicTrack) track = axis_meta_music_track_new();
	const AxisJsonNode *recording = axis_json_member(object, "recording");
	gint64 position = 0;

	if (axis_json_type(object) != AXIS_JSON_OBJECT || axis_json_type(recording) != AXIS_JSON_OBJECT) {
		bad(why, "a track has no recording");
		return NULL;
	}
	if (!mbid(object, "id", &track->mbid, why) ||
	    !number(object, "position", 1, AXIS_META_MUSIC_MAX_TRACKS, 0, &position, why) ||
	    !text(object, "number", AXIS_META_MUSIC_NUMBER_MAX_CHARS, &track->number, why) ||
	    !required_text(object, "title", AXIS_META_TITLE_MAX_CHARS, &track->title, why, "a track has no title") ||
	    !number(object, "length", 0, AXIS_META_MUSIC_LENGTH_MAX_MS, 0, &track->length_ms, why) ||
	    !credits(object, &track->credits, why) || !mbid(recording, "id", &track->recording_mbid, why) ||
	    !required_text(recording, "title", AXIS_META_TITLE_MAX_CHARS, &track->recording_title, why,
	        "a recording has no title") ||
	    !number(recording, "length", 0, AXIS_META_MUSIC_LENGTH_MAX_MS, 0, &track->recording_length_ms, why))
		return NULL;
	if (position == 0) {
		bad(why, "a track has no place");
		return NULL;
	}
	track->position = (gint)position;
	track->isrcs = isrcs(axis_json_member(recording, "isrcs"));
	return g_steal_pointer(&track);
}

static AxisMetaMusicMedium *
read_medium(
	const AxisJsonNode  *object,
	const gchar        **why
){
	g_autoptr(AxisMetaMusicMedium) medium = axis_meta_music_medium_new();
	const AxisJsonNode *tracks;
	const AxisJsonNode *data;
	gint64 position = 0;
	gint64 count = 0;
	guint i;

	if (axis_json_type(object) != AXIS_JSON_OBJECT) {
		bad(why, "a medium is not an object");
		return NULL;
	}
	if (!number(object, "position", 1, 999, 0, &position, why) ||
	    !text(object, "format", AXIS_META_MUSIC_CODE_MAX_CHARS, &medium->format, why) ||
	    !text(object, "title", AXIS_META_MUSIC_NAME_MAX_CHARS, &medium->name, why) ||
	    !number(object, "track-count", 0, AXIS_META_MUSIC_MAX_TRACKS, 0, &count, why) ||
	    !array(object, "tracks", &tracks, why) || !array(object, "data-tracks", &data, why))
		return NULL;
	if (position == 0) {
		bad(why, "a medium has no place");
		return NULL;
	}
	medium->position = (gint)position;
	medium->track_count = (gint)count;
	medium->data_tracks = data != NULL && axis_json_length(data) > 0;
	if (tracks != NULL) {
		if (axis_json_length(tracks) > AXIS_META_MUSIC_MAX_TRACKS) {
			bad(why, "a medium has more tracks than Axis keeps");
			return NULL;
		}
		medium->tracks = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_music_track_free);
		for (i = 0; i < axis_json_length(tracks); i++) {
			AxisMetaMusicTrack *track = read_track(axis_json_element(tracks, i), why);

			if (track == NULL)
				return NULL;
			g_ptr_array_add(medium->tracks, track);
		}
		medium->track_count = MAX(medium->track_count, (gint)medium->tracks->len);
	}
	return g_steal_pointer(&medium);
}

static AxisMetaMusicRelease *
read_release(
	const AxisJsonNode  *object,
	const gchar        **why
){
	g_autoptr(AxisMetaMusicRelease) release = axis_meta_music_release_new();
	const AxisJsonNode *media;
	const AxisJsonNode *labels;
	const AxisJsonNode *art;
	const AxisJsonNode *group;
	gboolean front = FALSE;
	guint i;

	if (axis_json_type(object) != AXIS_JSON_OBJECT) {
		bad(why, "it is not an object");
		return NULL;
	}
	if (!mbid(object, "id", &release->mbid, why) ||
	    !required_text(object, "title", AXIS_META_TITLE_MAX_CHARS, &release->title, why, "it has no title") ||
	    !date_member(object, "date", &release->date, &release->precision, why) ||
	    !text(object, "barcode", AXIS_META_MUSIC_CODE_MAX_CHARS, &release->barcode, why) ||
	    !text(object, "disambiguation", AXIS_META_MUSIC_NAME_MAX_CHARS, &release->disambiguation, why) ||
	    !credits(object, &release->credits, why) || !array(object, "media", &media, why) ||
	    !array(object, "label-info", &labels, why))
		return NULL;
	release->status = word(object, "status", axis_meta_music_status_valid);
	release->country = country(object);
	if (labels != NULL && axis_json_length(labels) > 0) {
		const AxisJsonNode *first = axis_json_element(labels, 0);

		if (axis_json_type(first) != AXIS_JSON_OBJECT ||
		    !text(first, "catalog-number", AXIS_META_MUSIC_CODE_MAX_CHARS, &release->catalogue, why) ||
		    (axis_json_type(axis_json_member(first, "label")) == AXIS_JSON_OBJECT &&
		     !text(axis_json_member(first, "label"), "name", AXIS_META_MUSIC_NAME_MAX_CHARS, &release->label, why)))
			return NULL;
	}
	art = axis_json_member(object, "cover-art-archive");
	if (axis_json_type(art) == AXIS_JSON_OBJECT && axis_json_type(axis_json_member(art, "front")) == AXIS_JSON_BOOLEAN)
		axis_json_get_boolean(axis_json_member(art, "front"), &front);
	release->has_front = front;
	group = axis_json_member(object, "release-group");
	if (axis_json_type(group) == AXIS_JSON_OBJECT && !mbid(group, "id", &release->group_mbid, why))
		return NULL;
	if (media == NULL) {
		bad(why, "it has no media");
		return NULL;
	}
	if (axis_json_length(media) > AXIS_META_MUSIC_MAX_MEDIA) {
		bad(why, "it has more media than Axis keeps");
		return NULL;
	}
	for (i = 0; i < axis_json_length(media); i++) {
		AxisMetaMusicMedium *medium = read_medium(axis_json_element(media, i), why);

		if (medium == NULL)
			return NULL;
		g_ptr_array_add(release->media, medium);
	}
	return g_steal_pointer(&release);
}

gboolean
axis_meta_musicbrainz_parse_releases(
	const gchar               *data,
	gsize                      length,
	GPtrArray                **releases,
	AxisMetaMusicbrainzPage   *page,
	GError                   **error
){
	g_autoptr(AxisJsonDoc) doc = axis_meta_json_parse(LABEL, data, length, error);
	g_autoptr(GPtrArray) result = NULL;
	const AxisJsonNode *list;
	guint i;

	*releases = NULL;
	axis_meta_musicbrainz_page_init(page);
	if (doc == NULL || (list = frame(doc, "releases", AXIS_META_MUSICBRAINZ_RELEASES_COUNT, AXIS_META_MUSICBRAINZ_RELEASES_OFFSET, page,
	        error)) == NULL)
		return FALSE;
	result = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_music_release_free);
	for (i = 0; i < axis_json_length(list) && result->len < AXIS_META_MUSIC_MAX_RELEASES; i++) {
		const AxisJsonNode *item = axis_json_element(list, i);
		const gchar *why = NULL;
		AxisMetaMusicRelease *release = read_release(item, &why);
		g_autofree gchar *problem = NULL;

		if (release != NULL && !axis_meta_music_release_check(release, &problem)) {
			axis_meta_music_release_free(g_steal_pointer(&release));
			why = "it is not of the shape Axis reads";
		}
		if (release == NULL)
			left_out(page, "the release", item, why);
		else
			g_ptr_array_add(result, release);
	}
	left_over(page, "releases", list, i, AXIS_META_MUSIC_MAX_RELEASES);
	*releases = g_steal_pointer(&result);
	return TRUE;
}

gboolean
axis_meta_musicbrainz_parse_release(
	const gchar            *data,
	gsize                   length,
	AxisMetaMusicRelease  **release,
	AxisMetaTitle         **group,
	GError                **error
){
	g_autoptr(AxisJsonDoc) doc = axis_meta_json_parse(LABEL, data, length, error);
	g_autoptr(AxisMetaMusicRelease) read = NULL;
	g_autoptr(AxisMetaTitle) brief = NULL;
	g_autofree gchar *problem = NULL;
	const AxisJsonNode *object;
	const gchar *why = NULL;

	*release = NULL;
	if (group != NULL)
		*group = NULL;
	if (doc == NULL)
		return FALSE;
	object = axis_json_doc_get_root(doc);
	read = read_release(object, &why);
	if (read == NULL)
		return axis_meta_json_unreadable(LABEL, error, why != NULL ? why : "it is not a release");
	if (!axis_meta_music_release_check(read, &problem))
		return axis_meta_json_unreadable(LABEL, error, problem);
	if (axis_json_type(axis_json_member(object, "release-group")) == AXIS_JSON_OBJECT) {
		brief = read_group(axis_json_member(object, "release-group"), FALSE, &why);
		if (brief == NULL)
			return axis_meta_json_unreadable(LABEL, error, why != NULL ? why : "its album is not of the shape Axis "
				"reads");
		g_clear_pointer(&problem, g_free);
		if (!axis_meta_title_check(brief, AXIS_META_MUSICBRAINZ_NAME, &problem))
			return axis_meta_json_unreadable(LABEL, error, problem);
	}
	*release = g_steal_pointer(&read);
	if (group != NULL)
		*group = g_steal_pointer(&brief);
	return TRUE;
}

/* ── Recordings ─────────────────────────────────────────────────── */

gboolean
axis_meta_musicbrainz_parse_recordings(
	const gchar               *data,
	gsize                      length,
	GPtrArray                **recordings,
	AxisMetaMusicbrainzPage   *page,
	GError                   **error
){
	g_autoptr(AxisJsonDoc) doc = axis_meta_json_parse(LABEL, data, length, error);
	g_autoptr(GPtrArray) result = NULL;
	const AxisJsonNode *list;
	guint i;

	*recordings = NULL;
	axis_meta_musicbrainz_page_init(page);
	if (doc == NULL || (list = frame(doc, "recordings", "count", "offset", page, error)) == NULL)
		return FALSE;
	result = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_music_recording_free);
	for (i = 0; i < axis_json_length(list) && result->len < AXIS_META_MAX_RESULTS; i++) {
		const AxisJsonNode *item = axis_json_element(list, i);
		g_autoptr(AxisMetaMusicRecording) recording = axis_meta_music_recording_new();
		g_autofree gchar *problem = NULL;
		const gchar *why = NULL;
		gint64 score = 0;
		gboolean ok;

		ok = axis_json_type(item) == AXIS_JSON_OBJECT && mbid(item, "id", &recording->mbid, &why) &&
			required_text(item, "title", AXIS_META_TITLE_MAX_CHARS, &recording->title, &why, "it has no title") &&
			number(item, "length", 0, AXIS_META_MUSIC_LENGTH_MAX_MS, 0, &recording->length_ms, &why) &&
			text(item, "disambiguation", AXIS_META_MUSIC_NAME_MAX_CHARS, &recording->disambiguation, &why) &&
			number(item, "score", 0, 100, 0, &score, &why) && credits(item, &recording->credits, &why);
		if (ok && !axis_meta_music_credits_check(recording->credits, &problem)) {
			ok = FALSE;
			why = "its artist credit is not of the shape Axis reads";
		}
		if (!ok) {
			left_out(page, "the recording", item, why);
			continue;
		}
		recording->score = (gint)score;
		recording->isrcs = isrcs(axis_json_member(item, "isrcs"));
		g_ptr_array_add(result, g_steal_pointer(&recording));
	}
	left_over(page, "recordings", list, i, AXIS_META_MAX_RESULTS);
	*recordings = g_steal_pointer(&result);
	return TRUE;
}

/* ── The search of words in any order ───────────────────────────── */

/* (Beside the parser, since it asks nothing: the fuzz program calls both.) */

/* The words of @text joined with " AND " in at most @room bytes, or %NULL;
 * *@all: whether every word fitted. */
static gchar *
words_joined(
	const gchar *text,
	const gchar *join,
	gsize        room,
	gboolean    *all
){
	const gsize between = strlen(join);
	g_auto(GStrv) words = g_strsplit(text, " ", -1);
	GString *out = g_string_new(NULL);
	guint i;

	*all = TRUE;
	for (i = 0; words[i] != NULL; i++) {
		g_autofree gchar *lower = NULL;
		g_autofree gchar *word = NULL;

		if (words[i][0] == '\0' || !g_utf8_validate(words[i], -1, NULL))
			continue;
		lower = g_utf8_strdown(words[i], -1);
		/* (Its own room is twice its bytes, so that it is escaped whole.) */
		word = axis_meta_music_query_words(lower, 2 * strlen(lower));
		if (word == NULL)
			continue;
		/* (An abbreviation, "n.e.r.d.": a phrase, as the first search
		 * writes it.) */
		if (strchr(word, '.') != NULL) {
			gchar *phrase = g_strdup_printf("\"%s\"", word);

			g_free(word);
			word = phrase;
		}
		if (out->len + (out->len > 0 ? between : 0) + strlen(word) > room) {
			*all = FALSE;
			break;
		}
		if (out->len > 0)
			g_string_append(out, join);
		g_string_append(out, word);
	}
	return g_string_free(out, out->len == 0);
}

/* "(a AND b)", or of several "((a AND b) OR (c))", in at most @room bytes. */
static gchar *
any_of(
	const gchar *const *texts,
	gsize               room
){
	g_autoptr(GString) out = g_string_new(NULL);
	guint n = 0;
	guint i;

	for (i = 0; texts != NULL && texts[i] != NULL; i++) {
		/* (Its own brackets, " OR " before it, and those about them all.) */
		gsize taken = out->len + (n > 0 ? 4 : 0) + 4;
		g_autofree gchar *joined = NULL;
		gboolean all = FALSE;

		if (taken >= room)
			break;
		joined = words_joined(texts[i], " AND ", room - taken, &all);
		if (joined == NULL || (n > 0 && !all))
			continue;
		g_string_append_printf(out, "%s(%s)", n > 0 ? " OR " : "", joined);
		n++;
	}
	if (n == 0)
		return NULL;
	return n == 1 ? g_strdup(out->str) : g_strdup_printf("(%s)", out->str);
}

gchar *
axis_meta_musicbrainz_words_query(
	const gchar        *field,
	const gchar *const *words,
	const gchar *const *artists
){
	/* field:... AND artist:... */
	const gsize room = AXIS_META_MUSIC_QUERY_MAX_BYTES - strlen(field) - 1 - strlen(" AND artist:");
	g_autofree gchar *by = any_of(artists, room / 2);
	g_autofree gchar *own = by != NULL ? any_of(words, room - strlen(by)) : NULL;

	if (own == NULL)
		return NULL;
	return g_strdup_printf("%s:%s AND artist:%s", field, own, by);
}

gchar *
axis_meta_musicbrainz_artist_words_query(
	const gchar *field,
	const gchar *words,
	const gchar *artist_mbid
){
	/* field:(...) AND arid:... */
	const gsize taken = strlen(field) + strlen(":() AND arid:") + strlen(artist_mbid);
	g_autofree gchar *any = NULL;
	gboolean all = FALSE;

	if (taken >= AXIS_META_MUSIC_QUERY_MAX_BYTES)
		return NULL;
	any = words_joined(words, " OR ", AXIS_META_MUSIC_QUERY_MAX_BYTES - taken, &all);
	return any != NULL ? g_strdup_printf("%s:(%s) AND arid:%s", field, any, artist_mbid) : NULL;
}
