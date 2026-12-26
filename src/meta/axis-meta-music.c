/*
 * axis-meta-music.c - the music part of an answer, its checks, the
 * reference release and a search's words
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "meta/axis-meta-music.h"

#include <string.h>

/* ── Lifetime ───────────────────────────────────────────────────── */

AxisMetaAlbum *
axis_meta_album_new(void)
{
	return g_new0(AxisMetaAlbum, 1);
}

void
axis_meta_album_free(AxisMetaAlbum *album)
{
	if (album == NULL)
		return;
	g_free(album->primary_type);
	if (album->secondary_types != NULL)
		g_ptr_array_unref(album->secondary_types);
	g_free(album->disambiguation);
	if (album->credits != NULL)
		g_ptr_array_unref(album->credits);
	g_free(album->merged_from);
	g_free(album);
}

AxisMetaMusicArtist *
axis_meta_music_artist_new(void)
{
	AxisMetaMusicArtist *artist = g_new0(AxisMetaMusicArtist, 1);

	artist->score = -1;
	return artist;
}

void
axis_meta_music_artist_free(AxisMetaMusicArtist *artist)
{
	if (artist == NULL)
		return;
	g_free(artist->mbid);
	g_free(artist->name);
	g_free(artist->sort_name);
	g_free(artist->disambiguation);
	g_free(artist->type);
	g_free(artist->country);
	g_free(artist);
}

void
axis_meta_music_credit_free(AxisMetaMusicCredit *credit)
{
	if (credit == NULL)
		return;
	g_free(credit->artist_mbid);
	g_free(credit->artist_name);
	g_free(credit->artist_sort_name);
	g_free(credit->artist_disambiguation);
	g_free(credit->credited);
	g_free(credit->join);
	g_free(credit);
}

GPtrArray *
axis_meta_music_credits_new(void)
{
	return g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_music_credit_free);
}

AxisMetaMusicTrack *
axis_meta_music_track_new(void)
{
	return g_new0(AxisMetaMusicTrack, 1);
}

void
axis_meta_music_track_free(AxisMetaMusicTrack *track)
{
	if (track == NULL)
		return;
	g_free(track->mbid);
	g_free(track->number);
	g_free(track->title);
	g_free(track->recording_mbid);
	g_free(track->recording_title);
	if (track->isrcs != NULL)
		g_ptr_array_unref(track->isrcs);
	if (track->credits != NULL)
		g_ptr_array_unref(track->credits);
	g_free(track);
}

AxisMetaMusicMedium *
axis_meta_music_medium_new(void)
{
	return g_new0(AxisMetaMusicMedium, 1);
}

void
axis_meta_music_medium_free(AxisMetaMusicMedium *medium)
{
	if (medium == NULL)
		return;
	g_free(medium->format);
	g_free(medium->name);
	if (medium->tracks != NULL)
		g_ptr_array_unref(medium->tracks);
	g_free(medium);
}

AxisMetaMusicRelease *
axis_meta_music_release_new(void)
{
	AxisMetaMusicRelease *release = g_new0(AxisMetaMusicRelease, 1);

	release->media = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_music_medium_free);
	return release;
}

void
axis_meta_music_release_free(AxisMetaMusicRelease *release)
{
	if (release == NULL)
		return;
	g_free(release->mbid);
	g_free(release->group_mbid);
	g_free(release->title);
	g_free(release->status);
	g_free(release->date);
	g_free(release->country);
	g_free(release->barcode);
	g_free(release->label);
	g_free(release->catalogue);
	g_free(release->disambiguation);
	if (release->media != NULL)
		g_ptr_array_unref(release->media);
	if (release->credits != NULL)
		g_ptr_array_unref(release->credits);
	g_free(release);
}

AxisMetaMusicRecording *
axis_meta_music_recording_new(void)
{
	return g_new0(AxisMetaMusicRecording, 1);
}

void
axis_meta_music_recording_free(AxisMetaMusicRecording *recording)
{
	if (recording == NULL)
		return;
	g_free(recording->mbid);
	g_free(recording->title);
	g_free(recording->disambiguation);
	if (recording->credits != NULL)
		g_ptr_array_unref(recording->credits);
	if (recording->isrcs != NULL)
		g_ptr_array_unref(recording->isrcs);
	g_free(recording);
}

/* ── Words MusicBrainz uses ─────────────────────────────────────── */

static gboolean
one_of(
	const gchar        *text,
	const gchar *const *words
){
	guint i;

	for (i = 0; text != NULL && words[i] != NULL; i++) {
		if (strcmp(text, words[i]) == 0)
			return TRUE;
	}
	return FALSE;
}

static const gchar *const primary_types[] = { "album", "single", "ep", "broadcast", "other", NULL };

static const gchar *const secondary_types[] = {
	"compilation", "soundtrack", "spokenword", "interview", "audiobook", "audio drama", "live", "remix", "dj-mix",
	"mixtape/street", "demo", "field recording", AXIS_META_MUSIC_SECONDARY_UNKNOWN, NULL
};

static const gchar *const statuses[] = {
	"official", "promotion", "bootleg", "pseudo-release", "withdrawn", "expunged", "cancelled", NULL
};

static const gchar *const artist_types[] = { "person", "group", "orchestra", "choir", "character", "other", NULL };

gboolean
axis_meta_music_primary_valid(const gchar *type)
{
	return one_of(type, primary_types);
}

gboolean
axis_meta_music_secondary_valid(const gchar *type)
{
	return one_of(type, secondary_types);
}

gboolean
axis_meta_music_status_valid(const gchar *status)
{
	return one_of(status, statuses);
}

gboolean
axis_meta_music_artist_type_valid(const gchar *type)
{
	return one_of(type, artist_types);
}

gboolean
axis_meta_music_isrc_valid(const gchar *isrc)
{
	guint i;

	if (isrc == NULL || strlen(isrc) != 12)
		return FALSE;
	for (i = 0; i < 12; i++) {
		gchar c = isrc[i];

		if (i < 2 ? !g_ascii_isupper(c) : i < 5 ? !(g_ascii_isupper(c) || g_ascii_isdigit(c)) : !g_ascii_isdigit(c))
			return FALSE;
	}
	return TRUE;
}

gboolean
axis_meta_music_format_is_video(const gchar *format)
{
	static const gchar *const video[] = {
		"Blu-ray", "HD-DVD", "VHS", "VCD", "SVCD", "LaserDisc", "UMD", "Betamax", "CED", "VHD", NULL
	};
	guint i;

	if (format == NULL)
		return FALSE;
	/* DVD, DVD-Video, DVDplus and their kind; DVD-Audio is a disc of sound. */
	if (strstr(format, "DVD") != NULL && strstr(format, "DVD-Audio") == NULL)
		return TRUE;
	for (i = 0; video[i] != NULL; i++) {
		if (g_str_has_prefix(format, video[i]))
			return TRUE;
	}
	return FALSE;
}

gint
axis_meta_music_release_tracks(const AxisMetaMusicRelease *release)
{
	gint64 total = 0;
	guint i;

	for (i = 0; release->media != NULL && i < release->media->len; i++) {
		const AxisMetaMusicMedium *medium = g_ptr_array_index(release->media, i);

		total += medium->tracks != NULL ? (gint64)medium->tracks->len : MAX(medium->track_count, 0);
	}
	return (gint)MIN(total, (gint64)G_MAXINT);
}

gboolean
axis_meta_music_release_audio_only(const AxisMetaMusicRelease *release)
{
	guint i;

	for (i = 0; release->media != NULL && i < release->media->len; i++) {
		const AxisMetaMusicMedium *medium = g_ptr_array_index(release->media, i);

		if (medium->data_tracks || axis_meta_music_format_is_video(medium->format))
			return FALSE;
	}
	return TRUE;
}

/* ── Checks ─────────────────────────────────────────────────────── */

static gboolean
refuse(
	gchar      **problem,
	const gchar *text
){
	if (problem != NULL)
		*problem = g_strdup(text);
	return FALSE;
}

/* What cleaning @text gives is @text. */
static gboolean
clean(
	const gchar *text,
	guint        max_chars
){
	g_autofree gchar *again = NULL;

	if (text == NULL || !g_utf8_validate(text, -1, NULL))
		return FALSE;
	again = axis_meta_clean_text(text, max_chars);
	return again != NULL && strcmp(again, text) == 0;
}

static gboolean
optional_clean(
	const gchar *text,
	guint        max_chars
){
	return text == NULL || clean(text, max_chars);
}

/* A joining phrase may be empty or end in a space, so it is checked as text
 * of no control character rather than as cleaned text. */
static gboolean
join_valid(const gchar *join)
{
	const gchar *p;

	if (join == NULL)
		return TRUE;
	if (strlen(join) > 64 || !g_utf8_validate(join, -1, NULL))
		return FALSE;
	for (p = join; *p != '\0'; p = g_utf8_next_char(p)) {
		gunichar c = g_utf8_get_char(p);

		if (g_unichar_iscntrl(c) || g_unichar_type(c) == G_UNICODE_FORMAT || c == 0x2028 || c == 0x2029)
			return FALSE;
	}
	return TRUE;
}

gboolean
axis_meta_music_credits_check(
	const GPtrArray  *credits,
	gchar           **problem
){
	guint i;

	if (credits == NULL)
		return TRUE;
	if (credits->len > AXIS_META_MUSIC_MAX_CREDITS)
		return refuse(problem, "an artist credit names too many artists");
	for (i = 0; i < credits->len; i++) {
		const AxisMetaMusicCredit *credit = g_ptr_array_index(credits, i);

		if (!axis_meta_mbid_valid(credit->artist_mbid))
			return refuse(problem, "an artist of a credit has no MusicBrainz id");
		if (!clean(credit->artist_name, AXIS_META_MUSIC_NAME_MAX_CHARS) ||
		    !optional_clean(credit->artist_sort_name, AXIS_META_MUSIC_NAME_MAX_CHARS) ||
		    !optional_clean(credit->artist_disambiguation, AXIS_META_MUSIC_NAME_MAX_CHARS) ||
		    !optional_clean(credit->credited, AXIS_META_MUSIC_NAME_MAX_CHARS) || !join_valid(credit->join))
			return refuse(problem, "an artist credit's text is not clean");
	}
	return TRUE;
}

gboolean
axis_meta_album_check(
	const AxisMetaAlbum  *album,
	gchar               **problem
){
	guint i;
	guint j;

	if (album->primary_type != NULL && !axis_meta_music_primary_valid(album->primary_type))
		return refuse(problem, "an album's type is not one Axis knows");
	if (album->secondary_types != NULL) {
		if (album->secondary_types->len > AXIS_META_MUSIC_MAX_SECONDARY)
			return refuse(problem, "an album has too many types");
		for (i = 0; i < album->secondary_types->len; i++) {
			const gchar *type = g_ptr_array_index(album->secondary_types, i);

			if (!axis_meta_music_secondary_valid(type))
				return refuse(problem, "an album's type is not one Axis knows");
			for (j = 0; j < i; j++) {
				if (strcmp(g_ptr_array_index(album->secondary_types, j), type) == 0)
					return refuse(problem, "an album has a type twice");
			}
		}
	}
	if (!optional_clean(album->disambiguation, AXIS_META_MUSIC_NAME_MAX_CHARS))
		return refuse(problem, "an album's disambiguation is not clean");
	if ((guint)album->precision > AXIS_META_DATE_YEAR)
		return refuse(problem, "an album's date has no precision Axis knows");
	if (album->merged_from != NULL && !axis_meta_mbid_valid(album->merged_from))
		return refuse(problem, "an album's former id is not a MusicBrainz id");
	return axis_meta_music_credits_check(album->credits, problem);
}

gboolean
axis_meta_music_artist_check(
	const AxisMetaMusicArtist  *artist,
	gchar                     **problem
){
	if (!axis_meta_mbid_valid(artist->mbid))
		return refuse(problem, "an artist has no MusicBrainz id");
	if (!clean(artist->name, AXIS_META_MUSIC_NAME_MAX_CHARS) ||
	    !optional_clean(artist->sort_name, AXIS_META_MUSIC_NAME_MAX_CHARS) ||
	    !optional_clean(artist->disambiguation, AXIS_META_MUSIC_NAME_MAX_CHARS))
		return refuse(problem, "an artist's text is not clean");
	if (artist->type != NULL && !axis_meta_music_artist_type_valid(artist->type))
		return refuse(problem, "an artist's type is not one Axis knows");
	if (artist->country != NULL && !axis_meta_country_valid(artist->country))
		return refuse(problem, "an artist's country is not a country code");
	if (artist->score < -1 || artist->score > 100)
		return refuse(problem, "an artist's score is out of range");
	return TRUE;
}

static gboolean
length_valid(gint64 length_ms)
{
	return length_ms >= 0 && length_ms <= AXIS_META_MUSIC_LENGTH_MAX_MS;
}

static gboolean
isrcs_valid(const GPtrArray *isrcs)
{
	guint i;

	if (isrcs == NULL)
		return TRUE;
	if (isrcs->len > AXIS_META_MUSIC_MAX_ISRCS)
		return FALSE;
	for (i = 0; i < isrcs->len; i++) {
		if (!axis_meta_music_isrc_valid(g_ptr_array_index(isrcs, i)))
			return FALSE;
	}
	return TRUE;
}

gboolean
axis_meta_music_release_check(
	const AxisMetaMusicRelease  *release,
	gchar                      **problem
){
	guint tracks = 0;
	guint i;
	guint j;

	if (!axis_meta_mbid_valid(release->mbid))
		return refuse(problem, "a release has no MusicBrainz id");
	if (release->group_mbid != NULL && !axis_meta_mbid_valid(release->group_mbid))
		return refuse(problem, "a release's album has no MusicBrainz id");
	if (!clean(release->title, AXIS_META_TITLE_MAX_CHARS) ||
	    !optional_clean(release->disambiguation, AXIS_META_MUSIC_NAME_MAX_CHARS) ||
	    !optional_clean(release->barcode, AXIS_META_MUSIC_CODE_MAX_CHARS) ||
	    !optional_clean(release->label, AXIS_META_MUSIC_NAME_MAX_CHARS) ||
	    !optional_clean(release->catalogue, AXIS_META_MUSIC_CODE_MAX_CHARS))
		return refuse(problem, "a release's text is not clean");
	if (release->status != NULL && !axis_meta_music_status_valid(release->status))
		return refuse(problem, "a release's status is not one Axis knows");
	if (release->date != NULL && !axis_meta_date_valid(release->date))
		return refuse(problem, "a release's date is not a date");
	if ((guint)release->precision > AXIS_META_DATE_YEAR || (release->date == NULL) !=
	    (release->precision == AXIS_META_DATE_UNKNOWN))
		return refuse(problem, "a release's date has no precision Axis knows");
	if (release->country != NULL && !axis_meta_country_valid(release->country))
		return refuse(problem, "a release's country is not a country code");
	if (!axis_meta_music_credits_check(release->credits, problem))
		return FALSE;
	if (release->media == NULL || release->media->len > AXIS_META_MUSIC_MAX_MEDIA)
		return refuse(problem, "a release has too many media");
	for (i = 0; i < release->media->len; i++) {
		const AxisMetaMusicMedium *medium = g_ptr_array_index(release->media, i);

		if (medium->position < 1 || medium->position > 999)
			return refuse(problem, "a medium's place is out of range");
		for (j = 0; j < i; j++) {
			if (((const AxisMetaMusicMedium *)g_ptr_array_index(release->media, j))->position == medium->position)
				return refuse(problem, "a release has two media in one place");
		}
		if (!optional_clean(medium->format, AXIS_META_MUSIC_CODE_MAX_CHARS) ||
		    !optional_clean(medium->name, AXIS_META_MUSIC_NAME_MAX_CHARS))
			return refuse(problem, "a medium's text is not clean");
		if (medium->track_count < 0 || medium->track_count > AXIS_META_MUSIC_MAX_TRACKS)
			return refuse(problem, "a medium's count of tracks is out of range");
		tracks += medium->tracks != NULL ? medium->tracks->len : (guint)medium->track_count;
		if (tracks > AXIS_META_MUSIC_MAX_TRACKS)
			return refuse(problem, "a release has more tracks than Axis keeps");
		for (j = 0; medium->tracks != NULL && j < medium->tracks->len; j++) {
			const AxisMetaMusicTrack *track = g_ptr_array_index(medium->tracks, j);
			guint k;

			if (!axis_meta_mbid_valid(track->mbid) || !axis_meta_mbid_valid(track->recording_mbid))
				return refuse(problem, "a track has no MusicBrainz id");
			if (track->position < 1 || track->position > AXIS_META_MUSIC_MAX_TRACKS)
				return refuse(problem, "a track's place is out of range");
			for (k = 0; k < j; k++) {
				if (((const AxisMetaMusicTrack *)g_ptr_array_index(medium->tracks, k))->position == track->position)
					return refuse(problem, "a medium has two tracks in one place");
			}
			if (!clean(track->title, AXIS_META_TITLE_MAX_CHARS) ||
			    !clean(track->recording_title, AXIS_META_TITLE_MAX_CHARS) ||
			    !optional_clean(track->number, AXIS_META_MUSIC_NUMBER_MAX_CHARS))
				return refuse(problem, "a track's text is not clean");
			if (!length_valid(track->length_ms) || !length_valid(track->recording_length_ms))
				return refuse(problem, "a track's length is out of range");
			if (!isrcs_valid(track->isrcs))
				return refuse(problem, "a recording's ISRC is not an ISRC");
			if (!axis_meta_music_credits_check(track->credits, problem))
				return FALSE;
		}
	}
	return TRUE;
}

/* ── The reference release ──────────────────────────────────────── */

/* 0 all on Digital Media, 1 all on discs of the CD's family or digital, 2
 * anything else. */
static gint
format_rank(const AxisMetaMusicRelease *release)
{
	gint rank = 0;
	guint i;

	for (i = 0; i < release->media->len; i++) {
		const AxisMetaMusicMedium *medium = g_ptr_array_index(release->media, i);
		gint own = 2;

		if (g_strcmp0(medium->format, "Digital Media") == 0)
			own = 0;
		else if (medium->format != NULL && strstr(medium->format, "CD") != NULL)
			own = 1;
		rank = MAX(rank, own);
	}
	return release->media->len > 0 ? rank : 2;
}

/* Whether @a goes before @b. */
static gboolean
before(
	const AxisMetaMusicRelease *a,
	const AxisMetaMusicRelease *b,
	const gchar                *region
){
	gint ta;
	gint tb;
	gint fa;
	gint fb;
	gboolean ra;
	gboolean rb;

	if ((a->date != NULL) != (b->date != NULL))
		return a->date != NULL;
	if (a->date != NULL && strcmp(a->date, b->date) != 0)
		return strcmp(a->date, b->date) < 0;
	ta = axis_meta_music_release_tracks(a);
	tb = axis_meta_music_release_tracks(b);
	if (ta != tb)
		return ta < tb;
	fa = format_rank(a);
	fb = format_rank(b);
	if (fa != fb)
		return fa < fb;
	ra = region != NULL && g_strcmp0(a->country, region) == 0;
	rb = region != NULL && g_strcmp0(b->country, region) == 0;
	if (ra != rb)
		return ra;
	return g_strcmp0(a->mbid, b->mbid) < 0;
}

gint
axis_meta_music_reference(
	const GPtrArray *releases,
	const gchar     *region,
	gboolean        *official
){
	guint tier;

	if (official != NULL)
		*official = FALSE;
	if (releases == NULL)
		return -1;
	/* Official and of sound; of sound; official; any. */
	for (tier = 0; tier < 4; tier++) {
		gint best = -1;
		guint i;

		for (i = 0; i < releases->len; i++) {
			const AxisMetaMusicRelease *release = g_ptr_array_index(releases, i);

			if (release->gone || release->media == NULL)
				continue;
			if ((tier == 0 || tier == 2) && g_strcmp0(release->status, "official") != 0)
				continue;
			if (tier < 2 && !axis_meta_music_release_audio_only(release))
				continue;
			if (best < 0 || before(release, g_ptr_array_index(releases, (guint)best), region))
				best = (gint)i;
		}
		if (best >= 0) {
			if (official != NULL)
				*official = g_strcmp0(((const AxisMetaMusicRelease *)g_ptr_array_index(releases,
					(guint)best))->status, "official") == 0;
			return best;
		}
	}
	return -1;
}

gint64
axis_meta_music_counted_release(
	gint64 chosen,
	gint64 matched,
	gint64 reference
){
	return chosen > 0 ? chosen : matched > 0 ? matched : MAX(reference, 0);
}

/* ── Search words ───────────────────────────────────────────────── */

gchar *
axis_meta_music_query_words(
	const gchar *text,
	gsize        max_bytes
){
	static const gchar special[] = "+-&|!(){}[]^\"~*?:\\/";
	g_autofree gchar *plain = NULL;
	GString *out;
	const gchar *p;

	/* Cleaned to no more than can fit, then escaped as it fits. */
	plain = axis_meta_clean_text(text, (guint)MIN(max_bytes, (gsize)AXIS_META_MUSIC_QUERY_MAX_BYTES));
	if (plain == NULL)
		return NULL;
	out = g_string_new(NULL);
	for (p = plain; *p != '\0'; p = g_utf8_next_char(p)) {
		const gchar *next = g_utf8_next_char(p);
		gsize n = (gsize)(next - p);
		gboolean escape = n == 1 && strchr(special, *p) != NULL;

		if (out->len + n + (escape ? 1 : 0) > max_bytes)
			break;
		if (escape)
			g_string_append_c(out, '\\');
		g_string_append_len(out, p, (gssize)n);
	}
	/* No space at the end of what was cut. */
	while (out->len > 0 && out->str[out->len - 1] == ' ' && (out->len < 2 || out->str[out->len - 2] != '\\'))
		g_string_truncate(out, out->len - 1);
	if (out->len == 0) {
		g_string_free(out, TRUE);
		return NULL;
	}
	return g_string_free(out, FALSE);
}

void
axis_meta_music_split_query(
	const gchar  *text,
	gchar       **artist,
	gchar       **album
){
	const gchar *dash = text != NULL ? strstr(text, " - ") : NULL;

	*artist = NULL;
	*album = NULL;
	if (text == NULL)
		return;
	if (dash == NULL) {
		*album = g_strstrip(g_strdup(text));
		return;
	}
	*artist = g_strstrip(g_strndup(text, (gsize)(dash - text)));
	*album = g_strstrip(g_strdup(dash + 3));
	if ((*artist)[0] == '\0' || (*album)[0] == '\0') {
		g_clear_pointer(artist, g_free);
		g_free(*album);
		*album = g_strstrip(g_strdup(text));
	}
}

gchar *
axis_meta_music_credit_line(const GPtrArray *credits)
{
	GString *line;
	guint i;

	if (credits == NULL || credits->len == 0)
		return NULL;
	line = g_string_new(NULL);
	for (i = 0; i < credits->len; i++) {
		const AxisMetaMusicCredit *credit = g_ptr_array_index(credits, i);

		g_string_append(line, credit->credited != NULL ? credit->credited : credit->artist_name);
		if (credit->join != NULL && i + 1 < credits->len)
			g_string_append(line, credit->join);
	}
	return g_string_free(line, FALSE);
}

static gboolean
has_type(
	const GPtrArray *types,
	const gchar     *type
){
	guint i;

	for (i = 0; types != NULL && i < types->len; i++) {
		if (g_strcmp0(g_ptr_array_index(types, i), type) == 0)
			return TRUE;
	}
	return FALSE;
}

const gchar *
axis_meta_music_type_words(
	const gchar     *primary,
	const GPtrArray *secondary
){
	if (has_type(secondary, "live"))
		return "Live album";
	if (has_type(secondary, "compilation"))
		return "Compilation";
	if (has_type(secondary, "soundtrack"))
		return "Soundtrack";
	if (has_type(secondary, "remix") || has_type(secondary, "dj-mix"))
		return "Remixes";
	if (has_type(secondary, "demo"))
		return "Demo";
	if (secondary != NULL && secondary->len > 0)
		return "Other";
	if (g_strcmp0(primary, "album") == 0)
		return "Album";
	if (g_strcmp0(primary, "ep") == 0)
		return "EP";
	if (g_strcmp0(primary, "single") == 0)
		return "Single";
	return "Other";
}
