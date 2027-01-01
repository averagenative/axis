/*
 * axis-music-search.c - the albums' side of the acquisition layer: what an
 * album wants, how a release's name is read and matched to it, how its
 * format profile decides and ranks its releases, the claim and the history;
 * the music.search job's work, the schedule, a person's search and grab
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 1b; design.md sections 4 and 5.)  The search
 * itself (asking the indexers, storing every release with its verdict,
 * claiming, fetching and sending once, following the download) is the
 * acquisition layer's (src/acquire/), as a film's and a book's is.  What an
 * album brings:
 *
 *  - load(): the album, its format profile and its Music folder; nothing is
 *    asked by itself while a grab of it is in flight, once it has its songs
 *    (Axis replaces nothing), while its switch is off, before it is out, or
 *    while it has no Music folder.
 *  - prepare(): what the store holds of it (MusicBrainz is never asked by a
 *    search): its title and its releases' titles, its credit, its types, its
 *    first year, the other albums of its artists, and the length and the
 *    discs of the release its songs are counted against; and the request:
 *    the indexer layer's music query, by artist and album, a compilation of
 *    Various Artists by its album alone.
 *  - The reader and the matcher (the AxisAcquireOwnJudge's read()): a name
 *    is read by the music reader (release/axis-release-music.h), never the
 *    film reader, with the wanted artist.  A release is this album when its
 *    artist fits the album's credit, its album fits the album's title or a
 *    release's, by the rules of axis-music-words.h, and no other album of
 *    the artist that the store holds fits as well.
 *  - The decision (decide()): the fixed rules (not this album, a mark of a
 *    kind the album is not, a year before the album came out, outside the
 *    music categories, a program's name) and the format profile's
 *    (axis_music_judge(): the format, the wait for a preferred one, a release
 *    that names none, the words it refuses, the size for the album's
 *    length), and the Usenet retention; the ranking keys: the format's
 *    place, every disc named, the order of sources (music.protocol), the
 *    most seeders (a torrent) or the youngest (Usenet), the newest.
 *  - follow_more(): an import for each completed download (stage 1c,
 *    axis-music-import.c), and a completed grab whose download its client
 *    no longer has closed.
 */

#include "modules/music/axis-music-private.h"
#include "modules/music/axis-music-format.h"
#include "modules/music/axis-music-soulseek-private.h"
#include "modules/music/axis-music-words.h"

#include <string.h>

#include <json-glib/json-glib.h>

#include "jobs/axis-job-lifecycle.h"
#include "release/axis-release.h"
#include "release/axis-release-music.h"

/* Other albums of the album's artists read for the matcher, at most. */
#define MAX_OTHER_ALBUMS 500

/* Titles of the album's own releases read for the matcher, at most. */
#define MAX_RELEASE_TITLES 100

typedef struct
{
	gchar *title;
	gint   year;
} OtherAlbum;

static void
other_album_free(OtherAlbum *other)
{
	g_free(other->title);
	g_free(other);
}

/* What an album's search holds (the want's data). */
typedef struct
{
	AxisMusic        *self;
	gint64            album_id;
	gint64            title_id;
	gint64            counted_release_id;
	gchar            *title;
	gchar            *credit;	/* nullable: its credit as one line */
	gchar            *artist;	/* nullable: its first credited artist, as credited */
	gboolean          various;	/* a compilation of Various Artists */
	gint              year;		/* its first release's, 0 when not known */
	gchar            *primary_type;	/* nullable: "album", "ep", "single", ... */
	GPtrArray        *secondary;	/* utf8: "live", "soundtrack", ... */
	gboolean          official;	/* it has an official release */
	gint64            wait_since_us;	/* the start of the profile's wait, 0 for now */
	gboolean          by_switch;	/* Axis's own search, for "Get this album": not a person's look or grab */
	/* Its format profile. */
	AxisMusicProfile *profile;
	AxisMusicRules    rules;
	/* What its releases are matched against (prepare()). */
	GPtrArray        *titles;	/* utf8: its title, and its releases' */
	GPtrArray        *others;	/* OtherAlbum */
	/* (Stage 8.)  Soulseek is asked first: until then nothing is taken that is
	 * not of a preferred format; 0 no. */
	gint64            hold_until_us;
	gint64            length_ms;	/* the counted release's, 0 when not known */
	gint              discs;
	/* Soulseek's kept answer (kept_of()), read once. */
	GPtrArray        *kept;		/* AxisMusicSoulseekKept, the best fit first */
	gboolean          answered;	/* there is one */
	gchar            *shut;		/* (nullable) why no folder can be fetched now */
} Album;

static void
album_free(Album *album)
{
	g_free(album->title);
	g_free(album->credit);
	g_free(album->artist);
	g_free(album->primary_type);
	g_clear_pointer(&album->secondary, g_ptr_array_unref);
	g_clear_pointer(&album->profile, axis_music_profile_free);
	g_clear_pointer(&album->titles, g_ptr_array_unref);
	g_clear_pointer(&album->others, g_ptr_array_unref);
	g_clear_pointer(&album->kept, g_ptr_array_unref);
	g_free(album->shut);
	g_free(album);
}

/* What a release's name says (the considered release's data). */
typedef struct
{
	AxisReleaseMusic  *name;
	AxisMusicCategory  category;
	AxisMusicFormat    format;
	guint              marks;	/* the marks of a kind, without those that are the title's */
	gboolean           preferred;	/* of a format the profile prefers (own_decide()) */
	const AxisMusicSoulseekKept *kept;	/* (nullable) the folder of Soulseek's that it is, the album's */
	guint              place;	/* and its place by its fit */
} Read;

static void
read_free(Read *read)
{
	axis_release_music_free(read->name);
	g_free(read);
}

/* ── Whether an album still needs anything ──────────────────────── */

/* Why the album is not searched for now, %NULL when it is: the one place of
 * these conditions.  @copy_waits: AXIS_MUSIC_COPY_WAITS_SQL's answer. */
static const gchar *
not_needed(
	const AxisAlbumFacts *facts,
	gboolean              copy_waits,
	gboolean              by_hand
){
	if (facts == NULL)
		return "the album was removed";
	/* With no Music folder nothing is searched for, a person's look
	 * included: an album is filed into its folder (the shared code's words
	 * would say that a folder it had was removed). */
	if (facts->root_id == 0)
		return "it has no Music folder: choose one under Album settings on its page";
	/* A person's own look or grab: whatever the automatic rules say now (a
	 * grab by hand is still refused while one is in flight). */
	if (by_hand)
		return NULL;
	if (facts->grab_id != 0)
		return "a grab of it is in flight";
	/* Once it has its songs, never by itself, whatever their format: Axis
	 * replaces nothing (stage 1c files them). */
	if (facts->tracks > 0 && facts->songs >= facts->tracks)
		return "it has every song in the library";
	if (!facts->get_missing)
		return "Get this album is off for it";
	/* (Stage 4's second part.)  A copy of it in a Music folder waits to be
	 * recognized again: its songs may be there. */
	if (copy_waits)
		return "a copy of it in a Music folder waits to be recognized again";
	if (facts->future)
		return "it is not out yet";
	return NULL;
}

gboolean
axis_music_still_needed(
	AxisMusic    *self,
	gint64        album_id,
	gboolean      by_hand,
	const gchar **why,
	GError      **error
){
	return axis_music_still_needed_for(self, album_id, 0, by_hand, why, error);
}

gboolean
axis_music_still_needed_for(
	AxisMusic    *self,
	gint64        album_id,
	gint64        grab_id,
	gboolean      by_hand,
	const gchar **why,
	GError      **error
){
	g_autoptr(AxisAlbumFacts) facts = NULL;
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, album_id);
	const gchar *params[1];

	*why = NULL;
	params[0] = id;
	if (!axis_music_get(self, album_id, &facts, error) ||
	    !axis_db_pool_exec(self->pool, "SELECT " AXIS_MUSIC_COPY_WAITS_SQL("a") " FROM music_album a"
	        " WHERE a.id = $1::bigint", 1, params, &row, error))
		return FALSE;
	if (facts != NULL && grab_id != 0 && facts->grab_id == grab_id)
		facts->grab_id = 0;
	*why = not_needed(facts, axis_db_result_get_n_rows(row) > 0 &&
		g_strcmp0(axis_db_result_get_text(row, 0, 0), "t") == 0, by_hand);
	return TRUE;
}

/* ── load() ─────────────────────────────────────────────────────── */

static gboolean
load(
	gpointer                  data,
	AxisDbConn               *conn,
	const AxisAcquireTarget  *target,
	AxisAcquireWant         **want_out,
	const gchar             **skip,
	GError                  **error
){
	AxisMusic *self = data;
	g_autoptr(AxisAlbumFacts) facts = NULL;
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, target->owner_id);
	g_autofree gchar *problem = NULL;
	const gchar *params[1];
	AxisAcquireWant *want;
	Album *album;

	*want_out = NULL;
	*skip = NULL;
	if (!axis_music_get(self, target->owner_id, &facts, error))
		return FALSE;
	if (facts == NULL) {
		*skip = not_needed(NULL, FALSE, target->by_hand);
		return TRUE;
	}
	params[0] = id;
	if (!axis_db_conn_exec(conn, "SELECT r.name, coalesce(r.volume_id, 0), v.name,"
	        " coalesce(floor(extract(epoch FROM a.waiting_since) * 1000000)::bigint, 0), " AXIS_MUSIC_COPY_WAITS_SQL("a")
	        " FROM music_album a LEFT JOIN library_root r ON r.id = a.root_id LEFT JOIN volume v ON v.id = r.volume_id"
	        " WHERE a.id = $1::bigint", 1, params, &row, error))
		return FALSE;
	album = g_new0(Album, 1);
	album->self = self;
	album->album_id = facts->id;
	album->title_id = facts->title_id;
	album->counted_release_id = axis_album_counted_release(facts);
	album->title = g_strdup(facts->title);
	album->credit = g_strdup(facts->artist);
	album->year = facts->year;
	album->by_switch = !target->by_hand;
	album->primary_type = g_strdup(facts->primary_type);
	if (!axis_music_profile_get(self, facts->profile_id, &album->profile, error)) {
		album_free(album);
		return FALSE;
	}

	want = axis_acquire_want_new();
	want->owner_id = facts->id;
	want->title_id = facts->title_id;
	want->label = facts->artist != NULL ? g_strdup_printf("%s by %s", facts->title, facts->artist) :
		g_strdup(facts->title);
	want->in_flight = facts->grab_id != 0;
	want->profile_id = facts->profile_id;
	want->profile_name = g_strdup(facts->profile);
	want->profile_usable = album->profile != NULL && axis_music_rules_read(album->profile->formats,
		album->profile->kept_as, album->profile->preferred, album->profile->wait_days, &album->rules, &problem);
	if (want->profile_usable) {
		album->rules.name = album->profile->name;
		album->rules.unstated_ok = album->profile->unstated_ok;
		album->rules.refused_words = album->profile->refused_words;
	}
	want->root_id = facts->root_id;
	if (axis_db_result_get_n_rows(row) > 0) {
		want->root_name = g_strdup(axis_db_result_get_text(row, 0, 0));
		axis_db_result_get_int64(row, 0, 1, &want->volume_id);
		want->volume_name = g_strdup(axis_db_result_get_text(row, 0, 2));
		axis_db_result_get_int64(row, 0, 3, &album->wait_since_us);
	}
	g_array_append_val(want->pace_ids, facts->id);
	want->data = album;
	want->data_free = (GDestroyNotify)album_free;
	*skip = not_needed(facts, axis_db_result_get_n_rows(row) > 0 &&
		g_strcmp0(axis_db_result_get_text(row, 0, 4), "t") == 0, target->by_hand);
	*want_out = want;
	return TRUE;
}

/* ── prepare() ──────────────────────────────────────────────────── */

static void
add_title(
	GPtrArray   *titles,
	const gchar *title
){
	guint i;

	if (title == NULL || title[0] == '\0' || titles->len >= MAX_RELEASE_TITLES + 1)
		return;
	for (i = 0; i < titles->len; i++) {
		if (strcmp(g_ptr_array_index(titles, i), title) == 0)
			return;
	}
	g_ptr_array_add(titles, g_strdup(title));
}

/* The other albums of the album's artists that the store holds. */
static gboolean
read_others(
	AxisMusic  *self,
	Album      *album,
	GError    **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *title = g_strdup_printf("%" G_GINT64_FORMAT, album->title_id);
	g_autofree gchar *limit = g_strdup_printf("%d", MAX_OTHER_ALBUMS);
	const gchar *params[2];
	guint i;

	params[0] = title;
	params[1] = limit;
	if (!axis_db_pool_exec(self->pool, "SELECT t.title, coalesce(t.year, 0) FROM meta_title t"
	        " WHERE t.kind = 'album' AND t.id <> $1::bigint AND t.id IN (SELECT c2.title_id FROM meta_music_credit c"
	        "  JOIN meta_music_credit c2 ON c2.artist_id = c.artist_id WHERE c.title_id = $1::bigint"
	        "  AND c2.title_id IS NOT NULL)"
	        " ORDER BY t.id LIMIT $2::integer", 2, params, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		OtherAlbum *other = g_new0(OtherAlbum, 1);
		gint64 year = 0;

		other->title = g_strdup(axis_db_result_get_text(rows, i, 0));
		axis_db_result_get_int64(rows, i, 1, &year);
		other->year = (gint)year;
		if (other->title == NULL) {
			other_album_free(other);
			continue;
		}
		g_ptr_array_add(album->others, other);
	}
	return TRUE;
}

static gboolean
prepare(
	gpointer             data,
	AxisAcquireWant     *want,
	GCancellable        *cancellable,
	AxisIndexerRequest  *request,
	GPtrArray          **titles,
	gchar              **problem,
	GError             **error
){
	AxisMusic *self = data;
	Album *album = want->data;
	g_autoptr(GArray) ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autoptr(GPtrArray) records = NULL;
	g_autoptr(GPtrArray) releases = NULL;
	const AxisMetaTitle *record;
	guint i;

	*titles = NULL;
	*problem = NULL;
	(void)cancellable;
	/* What the store holds: a search asks MusicBrainz nothing. */
	g_array_append_val(ids, album->title_id);
	if (!axis_meta_load_titles(self->meta, ids, &records, error) ||
	    !axis_meta_music_load_releases(self->meta, album->title_id, TRUE, &releases, error))
		return FALSE;
	if (records->len == 0 || ((const AxisMetaTitle *)g_ptr_array_index(records, 0))->title == NULL) {
		*problem = g_strdup("Its details could not be read from the store.");
		return TRUE;
	}
	record = g_ptr_array_index(records, 0);
	album->titles = g_ptr_array_new_with_free_func(g_free);
	album->others = g_ptr_array_new_with_free_func((GDestroyNotify)other_album_free);
	album->secondary = g_ptr_array_new_with_free_func(g_free);
	add_title(album->titles, record->title);
	if (record->album != NULL) {
		const AxisMetaAlbum *group = record->album;

		for (i = 0; group->secondary_types != NULL && i < group->secondary_types->len; i++)
			g_ptr_array_add(album->secondary, g_ascii_strdown(g_ptr_array_index(group->secondary_types, i), -1));
		album->official = group->reference_official;
		if (group->credits != NULL && group->credits->len > 0) {
			const AxisMetaMusicCredit *first = g_ptr_array_index(group->credits, 0);

			album->artist = g_strdup(first->credited != NULL ? first->credited : first->artist_name);
		}
		if (album->primary_type == NULL && group->primary_type != NULL)
			album->primary_type = g_strdup(group->primary_type);
	}
	if (album->artist == NULL && album->credit != NULL)
		album->artist = g_strdup(album->credit);
	album->various = album->artist == NULL || axis_music_is_various(album->artist) ||
		(album->credit != NULL && axis_music_is_various(album->credit));
	if (!album->various && album->credit == NULL) {
		*problem = g_strdup("Its record names no artist: a release of an album is matched by its artist and its "
			"title, and nothing was searched for.");
		return TRUE;
	}

	/* Its releases' titles, and the length and the discs of the one its
	 * songs are counted against (for the profile's size checks). */
	for (i = 0; releases != NULL && i < releases->len; i++) {
		const AxisMetaMusicRelease *release = g_ptr_array_index(releases, i);
		guint m;

		if (!release->gone)
			add_title(album->titles, release->title);
		if (release->id != album->counted_release_id || release->media == NULL)
			continue;
		album->discs = (gint)release->media->len;
		album->length_ms = 0;
		for (m = 0; m < release->media->len; m++) {
			const AxisMetaMusicMedium *medium = g_ptr_array_index(release->media, m);
			guint t;

			for (t = 0; medium->tracks != NULL && t < medium->tracks->len; t++) {
				const AxisMetaMusicTrack *track = g_ptr_array_index(medium->tracks, t);
				gint64 length = track->length_ms > 0 ? track->length_ms : track->recording_length_ms;

				/* One song of no known length: the album's length is not known. */
				if (length <= 0 || album->length_ms < 0) {
					album->length_ms = -1;
					continue;
				}
				album->length_ms += length;
			}
			if (medium->tracks == NULL || medium->tracks->len == 0)
				album->length_ms = -1;
		}
		if (album->length_ms < 0)
			album->length_ms = 0;
	}

	/* The other albums of its artists: a release that fits one as well is
	 * not taken. */
	if (!read_others(self, album, error))
		return FALSE;

	*titles = g_steal_pointer(&records);
	axis_indexer_request_init(request, AXIS_INDEXER_QUERY_MUSIC);
	request->title = album->title;
	/* A compilation of Various Artists is asked by its album alone. */
	request->artist = album->various ? NULL : album->artist;
	return TRUE;
}

/* ── The reader and the matcher ─────────────────────────────────── */

static gboolean
has_secondary(
	const Album *album,
	const gchar *type
){
	guint i;

	for (i = 0; album->secondary != NULL && i < album->secondary->len; i++) {
		if (strcmp(g_ptr_array_index(album->secondary, i), type) == 0)
			return TRUE;
	}
	return FALSE;
}

/* "an album", "an EP", "a single", ... */
static const gchar *
type_words(const gchar *primary)
{
	if (g_ascii_strcasecmp(primary != NULL ? primary : "", "single") == 0)
		return "a single";
	if (g_ascii_strcasecmp(primary != NULL ? primary : "", "ep") == 0)
		return "an EP";
	if (g_ascii_strcasecmp(primary != NULL ? primary : "", "broadcast") == 0)
		return "a broadcast";
	if (g_ascii_strcasecmp(primary != NULL ? primary : "", "other") == 0)
		return "of another kind";
	return "an album";
}

/* Rule 3 of design.md section 5: the marks of a kind a name states agree
 * with the album's types.  Returns the words of the first that does not,
 * or %NULL. */
static gchar *
kind_disagrees(
	const Album *album,
	guint        marks
){
	const gchar *is = type_words(album->primary_type);
	gboolean single = g_ascii_strcasecmp(album->primary_type != NULL ? album->primary_type : "", "single") == 0;
	gboolean ep = g_ascii_strcasecmp(album->primary_type != NULL ? album->primary_type : "", "ep") == 0;

	if ((marks & AXIS_MUSIC_MARK_SINGLE) != 0 && !single)
		return g_strdup_printf("another kind of release: its name marks a single, and %s is %s", album->title, is);
	if ((marks & AXIS_MUSIC_MARK_EP) != 0 && !ep)
		return g_strdup_printf("another kind of release: its name marks an EP, and %s is %s", album->title, is);
	if ((marks & AXIS_MUSIC_MARK_OST) != 0 && !has_secondary(album, "soundtrack"))
		return g_strdup_printf("another kind of release: its name marks a soundtrack, and %s is not one",
			album->title);
	if ((marks & AXIS_MUSIC_MARK_LIVE) != 0 && !has_secondary(album, "live"))
		return g_strdup_printf("another kind of release: its name marks a live recording, and %s is not a live "
			"album", album->title);
	if ((marks & AXIS_MUSIC_MARK_REMIX) != 0 && !has_secondary(album, "remix"))
		return g_strdup_printf("another kind of release: its name marks remixes, and %s is not a remix album",
			album->title);
	if ((marks & AXIS_MUSIC_MARK_DEMO) != 0 && !has_secondary(album, "demo"))
		return g_strdup_printf("another kind of release: its name marks demos, and %s is not a demo",
			album->title);
	if ((marks & AXIS_MUSIC_MARK_BOOTLEG) != 0 && album->official)
		return g_strdup_printf("another kind of release: its name marks a bootleg, and %s has an official release",
			album->title);
	if ((marks & AXIS_MUSIC_MARK_VA) != 0 && !album->various)
		return g_strdup_printf("another kind of release: its name marks a compilation of Various Artists, and %s "
			"is by %s", album->title, album->credit != NULL ? album->credit : "one artist");
	return NULL;
}


/* Whether @text fits one of @titles. */
static const gchar *
title_fit(
	const GPtrArray *titles,
	const gchar     *text
){
	guint i;

	for (i = 0; text != NULL && i < titles->len; i++) {
		if (axis_music_titles_same(text, g_ptr_array_index(titles, i)))
			return g_ptr_array_index(titles, i);
	}
	return NULL;
}

/* The forms of the album's title a name may hold: as read, with the words
 * read off its end, and with the fields that followed it (a title with a
 * hyphen in it, in a scene name). */
static const gchar *
name_fit(
	const GPtrArray        *titles,
	const AxisReleaseMusic *name,
	gboolean               *whole
){
	const gchar *fit;

	*whole = FALSE;
	if ((fit = title_fit(titles, name->album)) != NULL)
		return fit;
	if (name->album_whole != NULL && (fit = title_fit(titles, name->album_whole)) != NULL) {
		*whole = TRUE;
		return fit;
	}
	if (name->title_tail != NULL && name->album != NULL) {
		g_autofree gchar *hyphen = g_strdup_printf("%s - %s", name->album, name->title_tail);
		g_autofree gchar *space = g_strdup_printf("%s %s", name->album, name->title_tail);

		if ((fit = title_fit(titles, hyphen)) != NULL || (fit = title_fit(titles, space)) != NULL)
			return fit;
	}
	return NULL;
}

/* Another album of the artist that fits @name as this one's title does. */
static const OtherAlbum *
other_fit(
	const Album            *album,
	const AxisReleaseMusic *name
){
	guint i;

	for (i = 0; i < album->others->len; i++) {
		const OtherAlbum *other = g_ptr_array_index(album->others, i);
		g_autoptr(GPtrArray) one = g_ptr_array_new();
		gboolean whole;

		g_ptr_array_add(one, other->title);
		if (name_fit(one, name, &whole) != NULL)
			return other;
	}
	return NULL;
}

static gboolean
artist_fits(
	const Album            *album,
	const AxisReleaseMusic *name
){
	if (album->various)
		return (name->marks & AXIS_MUSIC_MARK_VA) != 0 || (name->artist != NULL && axis_music_is_various(name->artist)) ||
			(name->artist == NULL && !name->joined);
	if (name->artist == NULL)
		return FALSE;
	return axis_music_artists_same(name->artist, album->credit) ||
		(album->artist != NULL && axis_music_artists_same(name->artist, album->artist));
}

/* The folders of Soulseek that are kept for @album. */
static gboolean
kept_of(
	AxisMusic  *self,
	Album      *album,
	GError    **error
){
	return album->kept != NULL || axis_music_soulseek_kept_now(self, album->album_id, !album->by_switch, &album->kept,
		&album->answered, &album->shut, error);
}

/* A folder of Soulseek's: its songs were fitted to the album before it was
 * kept, which says more than its name could. */
static void
read_folder(
	AxisMusic              *self,
	Album                  *album,
	AxisAcquireConsidered  *c,
	Read                   *read
){
	g_autoptr(GError) error = NULL;
	guint i;

	c->match = AXIS_RELEASE_MATCH_NONE;
	c->matched = -1;
	if (!kept_of(self, album, &error)) {
		g_warning("music: a kept answer of Soulseek could not be read: %s", error->message);
		c->match_text = g_strdup("its folder could not be read");
		return;
	}
	for (i = 0; i < album->kept->len && read->kept == NULL; i++) {
		const AxisMusicSoulseekKept *kept = g_ptr_array_index(album->kept, i);

		if (kept->folder->id == c->release->id) {
			read->kept = kept;
			read->place = i;
		}
	}
	if (read->kept == NULL) {
		c->match_text = g_strdup("its folder is not kept any more");
		return;
	}
	read->format = read->kept->folder->format;
	/* (No stranger's text in a key of the blocklist.) */
	c->name_key = g_strdup(read->kept->folder->key);
	c->match = AXIS_RELEASE_MATCH_YES;
	c->matched = 0;
	c->match_text = read->kept->folder->whole ? g_strdup_printf("its %u songs fit the album's",
		read->kept->folder->files->len) : g_strdup_printf("the %u songs its peer listed fit the album's, and some are "
		"missing: its whole folder is read before it is fetched", read->kept->folder->files->len);
	if (read->kept->folder->found) {
		gchar *text = g_strdup_printf("%s; its files were %s when it was fetched before, which is less than its sizes give",
			c->match_text, axis_music_format_label(read->format));

		g_free(c->match_text);
		c->match_text = text;
	}
}

static void
own_read(
	gpointer                data,
	AxisAcquireWant        *want,
	const GPtrArray        *titles,
	AxisAcquireConsidered  *c
){
	Album *album = want->data;
	const AxisIndexerRelease *release = c->release;
	Read *read = g_new0(Read, 1);
	const AxisReleaseMusic *name;
	const gchar *fit;
	const OtherAlbum *other;
	const gchar *by = album->various ? "Various Artists" : album->credit;
	gboolean whole = FALSE;
	gboolean artist;

	(void)titles;
	c->data = read;
	c->data_free = (GDestroyNotify)read_free;
	if (release->protocol == AXIS_DOWNLOAD_SOULSEEK) {
		read_folder(data, album, c, read);
		return;
	}
	read->name = axis_release_music_parse_for(release->name, album->various ? NULL : album->artist);
	read->category = axis_music_category_of(release->categories, MIN(release->n_categories,
		(guint)AXIS_INDEXER_MAX_CATEGORIES));
	c->match = AXIS_RELEASE_MATCH_NONE;
	c->matched = -1;
	name = read->name;
	if (name->refused != NULL) {
		c->match_text = g_strdup_printf("its name could not be read: %s", name->refused);
		return;
	}
	read->format = axis_music_format_of(name, read->category, NULL);
	read->marks = name->marks;
	if (name->album == NULL) {
		c->match_text = g_strdup((name->marks & AXIS_MUSIC_MARK_DISCOGRAPHY) != 0 ? "it is a discography, not one "
			"album" : "its name names no album");
		return;
	}
	artist = artist_fits(album, name);
	fit = name_fit(album->titles, name, &whole);
	/* A mark read off the end of the album's title that is the title's own
	 * ("Example Lanterns EP" of an album of that title) marks no kind. */
	if (fit != NULL && whole)
		read->marks &= ~name->title_marks;
	/* Rule 4: "Copperfen Nights" and "Copperfen Nights Live" are told apart
	 * by the whole title only.  A word read off the end of the title that
	 * marks another kind than the album's makes the whole title another
	 * album's; one that agrees ("Example Lanterns EP" of the EP "Example
	 * Lanterns") marks this one. */
	if (artist && fit != NULL && !whole && name->album_whole != NULL && name->title_marks != 0) {
		g_autofree gchar *kind = kind_disagrees(album, name->title_marks);

		if (kind != NULL) {
			c->match_text = g_strdup_printf("it is another album: %s, not %s (the whole title tells them apart)",
				name->album_whole, album->title);
			return;
		}
	}
	if (artist && fit != NULL) {
		guint i;

		/* No other album of its artists may fit as well: told apart by the
		 * whole title only. */
		for (i = 0; i < album->others->len; i++) {
			const OtherAlbum *same = g_ptr_array_index(album->others, i);

			if (axis_music_titles_same(same->title, fit)) {
				c->match = AXIS_RELEASE_MATCH_AMBIGUOUS;
				if (same->year > 0)
					c->match_text = g_strdup_printf("it fits %s (%d) as well, another album of that title by %s",
						same->title, same->year, by);
				else
					c->match_text = g_strdup_printf("it fits %s as well, another album of that title by %s",
						same->title, by);
				return;
			}
		}
		c->match = AXIS_RELEASE_MATCH_YES;
		c->matched = 0;
		c->match_text = g_strdup_printf("its artist is %s and its album is %s", by, fit);
		return;
	}
	if (artist && (other = other_fit(album, name)) != NULL) {
		c->match_text = g_strdup_printf("it is another album of %s: %s", by, other->title);
		return;
	}
	if (artist) {
		c->match_text = g_strdup_printf("it is another album: %s, not %s", name->album_whole != NULL ?
			name->album_whole : name->album, album->title);
		return;
	}
	if (fit != NULL) {
		c->match_text = name->artist != NULL ? g_strdup_printf("it is by %s, not %s", name->artist, by) :
			g_strdup_printf("its name does not name %s", by);
		return;
	}
	c->match_text = g_strdup_printf("its album, %s, is not %s, and %s", name->album, album->title,
		name->artist != NULL ? "its artist is another" : "it names no artist of it");
}

/* ── The decision ───────────────────────────────────────────────── */

/* Whether @name ends in a program's extension. */
static gboolean
program_name(const gchar *name)
{
	static const gchar *const programs[] = { ".exe", ".scr", ".bat", ".cmd", ".com", ".msi", ".lnk", ".vbs",
		".jar", ".apk", ".ps1", NULL };
	g_autofree gchar *lower = g_ascii_strdown(name, -1);
	guint i;

	for (i = 0; programs[i] != NULL; i++) {
		if (g_str_has_suffix(lower, programs[i]))
			return TRUE;
	}
	return FALSE;
}

static gint
age_days(
	const AxisIndexerRelease    *release,
	const AxisAcquireOwnContext *context
){
	if (release->published_us <= 0 || context->now_us <= 0)
		return -1;
	if (context->now_us <= release->published_us)
		return 0;
	return (gint)MIN((context->now_us - release->published_us) / ((gint64)86400 * G_USEC_PER_SEC), (gint64)G_MAXINT32);
}

/* The decision about a folder of Soulseek's: the profile's rules, then whether
 * it can be fetched now. */
static AxisQualityVerdict *
decide_folder(
	AxisAcquireWant             *want,
	const AxisAcquireConsidered *c,
	guint                        index,
	const AxisAcquireOwnContext *context
){
	const Album *album = want->data;
	Read *read = c->data;
	const AxisMusicSoulseekKept *kept = read->kept;
	AxisQualityVerdict *v = axis_quality_verdict_new();
	AxisMusicJudged judged;
	AxisMusicJudge judge;

	memset(&judged, 0, sizeof(judged));
	if (kept == NULL) {
		g_autofree gchar *text = g_strdup_printf("it cannot be taken: %s", c->match_text);

		axis_quality_verdict_add_reason(v, AXIS_QUALITY_REASON_SAFETY, "soulseek_gone", text);
	} else {
		memset(&judge, 0, sizeof(judge));
		judge.rules = &album->rules;
		judge.length_ms = album->length_ms;
		judge.discs = album->discs;
		judge.wait_since_us = album->wait_since_us;
		judge.now_us = context->now_us;
		axis_music_soulseek_folder_judge(kept->folder, &judge, v, &judged);
		read->preferred = judged.preferred;
		if (kept->why != NULL && !kept->blocked)
			axis_quality_verdict_add_reason(v, kept->never ? AXIS_QUALITY_REASON_SAFETY : AXIS_QUALITY_REASON_PROFILE,
				kept->never ? "soulseek_refused" : "soulseek_peer", kept->why);
		if (album->shut != NULL) {
			g_autofree gchar *text = g_strdup_printf("nothing is fetched from Soulseek now: %s", album->shut);

			axis_quality_verdict_add_reason(v, AXIS_QUALITY_REASON_PROFILE, "soulseek_shut", text);
		}
		/* (Another answer of Soulseek is on its way.) */
		if (v->accepted && !judged.preferred && album->hold_until_us > context->now_us) {
			axis_quality_verdict_add_reason(v, AXIS_QUALITY_REASON_PROFILE, AXIS_ACQUIRE_REASON_SOURCE_WAITS,
				"accepted once Soulseek was asked for a preferred format, within an hour");
			v->wait_until_us = album->hold_until_us;
		}
	}
	v->keys.protocol = AXIS_DOWNLOAD_SOULSEEK;
	v->keys.preferred = axis_acquire_kind_order_rank(&context->order, AXIS_DOWNLOAD_SOULSEEK);
	/* In the place of an age: its place by its fit and its peer's claims. */
	v->keys.availability = (gint)read->place;
	v->keys.size = -1;
	v->keys.index = index;
	return v;
}

static AxisQualityVerdict *
own_decide(
	gpointer                     data,
	AxisAcquireWant             *want,
	const AxisAcquireConsidered *c,
	guint                        index,
	const AxisAcquireOwnContext *context
){
	const Album *album = want->data;
	Read *read = c->data;
	const AxisIndexerRelease *release = c->release;
	AxisMusicJudged judged;
	AxisQualityVerdict *v;
	const AxisReleaseMusic *name = read != NULL && read->name != NULL && read->name->refused == NULL ? read->name :
		NULL;
	gint age = age_days(release, context);
	AxisMusicJudge judge;
	guint i;

	(void)data;
	if (release->protocol == AXIS_DOWNLOAD_SOULSEEK && read != NULL)
		return decide_folder(want, c, index, context);
	v = axis_quality_verdict_new();
	/* The fixed rules: what the name says it is.  A name the music reader
	 * refuses (too long, or with a control character) says nothing of what
	 * it is: not this album by a rule no one sets aside, since the rules of
	 * a discography and of an image with a cue sheet cannot be read from it
	 * either. */
	if (read != NULL && read->name != NULL && read->name->refused != NULL) {
		g_autofree gchar *text = g_strdup_printf("its name cannot be read as an album's (%s): Axis cannot tell what "
			"it is, and never takes it, by force either", read->name->refused);

		axis_quality_verdict_add_reason(v, AXIS_QUALITY_REASON_SAFETY, "music_unreadable", text);
	} else if (c->match == AXIS_RELEASE_MATCH_AMBIGUOUS) {
		g_autofree gchar *text = g_strdup_printf("it could be more than one album (%s); an ambiguous match is never "
			"taken", c->match_text != NULL ? c->match_text : "another album fits as well");

		axis_quality_verdict_add_reason(v, AXIS_QUALITY_REASON_SAFETY, "ambiguous", text);
	} else if (c->match != AXIS_RELEASE_MATCH_YES) {
		g_autofree gchar *text = g_strdup_printf("it is not this album (%s)", c->match_text != NULL ? c->match_text :
			"its name does not fit it");

		axis_quality_verdict_add_reason(v, AXIS_QUALITY_REASON_SAFETY, "no_match", text);
	} else if (read != NULL) {
		g_autofree gchar *kind = kind_disagrees(album, read->marks);

		if (kind != NULL) {
			g_autofree gchar *text = g_strdup_printf("it is %s", kind);

			axis_quality_verdict_add_reason(v, AXIS_QUALITY_REASON_SAFETY, "music_kind", text);
		}
	}
	/* A year in the name refuses nothing, but one before the album first came
	 * out: a remaster or a reissue carries a later one. */
	if (name != NULL && name->year > 0 && album->year > 0 && name->year < album->year) {
		g_autofree gchar *text = g_strdup_printf("its name gives the year %d, before the album first came out, in "
			"%d", name->year, album->year);

		axis_quality_verdict_add_reason(v, AXIS_QUALITY_REASON_SAFETY, "music_year", text);
	}
	if (!axis_indexer_release_is_music(release)) {
		gboolean audiobook = FALSE;
		gboolean video = FALSE;

		for (i = 0; i < release->n_categories && i < AXIS_INDEXER_MAX_CATEGORIES; i++) {
			audiobook = audiobook || release->categories[i] == AXIS_INDEXER_CATEGORY_AUDIOBOOK;
			video = video || release->categories[i] == AXIS_INDEXER_CATEGORY_MUSIC_VIDEO;
		}
		axis_quality_verdict_add_reason(v, AXIS_QUALITY_REASON_SAFETY, "music_category", audiobook ? "its indexer "
			"files it as an audiobook" : video ? "its indexer files it as a music video" : "its indexer does not file "
			"it under music");
	}
	if (program_name(release->name))
		axis_quality_verdict_add_reason(v, AXIS_QUALITY_REASON_SAFETY, "executable", "the name ends in a program's "
			"extension (.exe and the like)");

	/* The format profile's rules. */
	memset(&judge, 0, sizeof(judge));
	judge.rules = &album->rules;
	judge.name = name;
	judge.release_name = release->name;
	judge.category = read != NULL ? read->category : AXIS_MUSIC_CATEGORY_ANY;
	judge.size_bytes = release->size_bytes;
	judge.length_ms = album->length_ms;
	judge.discs = album->discs;
	judge.wait_since_us = album->wait_since_us;
	judge.now_us = context->now_us;
	memset(&judged, 0, sizeof(judged));
	axis_music_judge(&judge, v, &judged);
	if (read != NULL)
		read->preferred = judged.preferred;
	if (release->protocol == AXIS_DOWNLOAD_USENET && context->retention_days > 0 && age > context->retention_days) {
		g_autofree gchar *text = g_strdup_printf("it was posted %d days ago, beyond the %d days the Usenet provider "
			"keeps", age, context->retention_days);

		axis_quality_verdict_add_reason(v, AXIS_QUALITY_REASON_PROFILE, "retention", text);
	}
	/* One that would be taken, while Soulseek is asked for better. */
	if (v->accepted && !judged.preferred && album->hold_until_us > context->now_us) {
		axis_quality_verdict_add_reason(v, AXIS_QUALITY_REASON_PROFILE, AXIS_ACQUIRE_REASON_SOURCE_WAITS,
			"accepted once Soulseek was asked for a preferred format, within an hour");
		v->wait_until_us = album->hold_until_us;
	}

	/* The ranking: the format's place and every disc named (the judge's),
	 * then the preferred kind of source, the most seeders (a torrent no one
	 * seeds last of all) or the youngest post, then the newest. */
	v->keys.last_resort = release->protocol == AXIS_DOWNLOAD_TORRENT && release->seeders == 0;
	v->keys.revision = 0;
	v->keys.protocol = release->protocol;
	v->keys.preferred = axis_acquire_kind_order_rank(&context->order, release->protocol);
	v->keys.availability = release->protocol == AXIS_DOWNLOAD_TORRENT ? (release->seeders >= 0 ? release->seeders :
		-1) : age;
	/* The newest first: its age, in seconds (the size key's order, smaller
	 * first and the unknown last). */
	v->keys.size = release->published_us > 0 && context->now_us > 0 ?
		MAX(context->now_us - release->published_us, 0) / G_USEC_PER_SEC : -1;
	v->keys.size_first = FALSE;
	v->keys.index = index;
	return v;
}

/* The word a release's format is stored as (music_candidate_quality). */
static const gchar *
own_quality(
	gpointer                     data,
	const AxisAcquireConsidered *c
){
	const Read *read = c->data;

	(void)data;
	if (read == NULL || read->format == AXIS_MUSIC_FORMAT_NONE)
		return "none";
	return axis_music_format_name(read->format);
}

static const gchar *
own_label(const gchar *quality)
{
	AxisMusicFormat format;

	if (quality != NULL && axis_music_format_from_name(quality, FALSE, &format))
		return axis_music_format_label(format);
	return axis_music_format_label(AXIS_MUSIC_FORMAT_NONE);
}

/* What puts one folder of Soulseek before another of its format. */
static const gchar *
folder_versus(
	const Read *best,
	const Read *next
){
	AxisMusicSoulseekBy by = AXIS_MUSIC_SOULSEEK_BY_NOTHING;

	if (best != NULL && best->kept != NULL && next != NULL && next->kept != NULL)
		(void)axis_music_soulseek_folder_compare(best->kept->folder, next->kept->folder, &by);
	switch (by) {
	case AXIS_MUSIC_SOULSEEK_BY_WHOLE:
		return "listing every song";
	case AXIS_MUSIC_SOULSEEK_BY_FIT:
		return "its songs, which fit the album better";
	case AXIS_MUSIC_SOULSEEK_BY_CLAIMS:
		return "what its peer says of the files, which agrees with their size";
	case AXIS_MUSIC_SOULSEEK_BY_SLOT:
		return "its peer, which has a free slot";
	case AXIS_MUSIC_SOULSEEK_BY_QUEUE:
		return "its peer, which has the shorter queue";
	case AXIS_MUSIC_SOULSEEK_BY_SPEED:
		return "its peer, which is the faster";
	default:
		return "nothing: the two are alike";
	}
}

/* Why @best is ranked above @next: the key that decided it. */
static gchar *
own_versus(
	gpointer                     data,
	const AxisAcquireConsidered *best,
	const AxisAcquireConsidered *next
){
	const AxisQualityKeys *a = &best->verdict->keys;
	const AxisQualityKeys *b = &next->verdict->keys;
	AxisQualityKey key = AXIS_QUALITY_KEY_NONE;

	(void)axis_quality_keys_compare(a, b, &key);
	switch (key) {
	case AXIS_QUALITY_KEY_LAST_RESORT:
		return g_strdup("seeders: no one seeds the next");
	case AXIS_QUALITY_KEY_TIER:
		return g_strdup_printf("its format: %s comes before %s in the format profile",
			own_label(own_quality(data, best)), own_label(own_quality(data, next)));
	case AXIS_QUALITY_KEY_SCORE:
		return g_strdup("naming every disc of the album");
	case AXIS_QUALITY_KEY_PROTOCOL:
		return g_strdup("the kind of source preferred in Settings");
	case AXIS_QUALITY_KEY_AVAILABILITY:
		if (a->protocol == AXIS_DOWNLOAD_SOULSEEK)
			return g_strdup(folder_versus(best->data, next->data));
		if (a->protocol == AXIS_DOWNLOAD_TORRENT)
			return g_strdup_printf("seeders: %d against %d", a->availability, b->availability);
		return g_strdup_printf("its age: posted %d days ago against %d", a->availability, b->availability);
	case AXIS_QUALITY_KEY_SIZE:
		return g_strdup("being newer");
	default:
		return g_strdup("the order the indexers gave them, all else being equal");
	}
}

/* A format's place for a list sorted by format: FLAC first, as a profile
 * lists them; no format stated last. */
static gint
own_order(const gchar *quality)
{
	AxisMusicFormat format;

	if (quality == NULL || !axis_music_format_from_name(quality, FALSE, &format) || format == AXIS_MUSIC_FORMAT_NONE)
		return -1;
	return (gint)format;
}

static const AxisAcquireOwnJudge own_judge = {
	"format profile",
	own_read,
	own_decide,
	own_quality,
	own_label,
	own_versus,
	own_order
};

const AxisAcquireOwnJudge *
axis_music_judge_info(void)
{
	return &own_judge;
}

/* ── The claim, the history, what follows a failure ─────────────── */

static gboolean
claim_check(
	gpointer                   data,
	AxisDbConn                *conn,
	AxisAcquireWant           *want,
	const AxisAcquireGrabSpec *grab,
	gboolean                  *gone,
	gboolean                  *in_flight,
	GError                   **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, want->owner_id);
	const Album *album = want->data;
	const gchar *params[1];
	gboolean on = FALSE;

	(void)data;
	*gone = FALSE;
	*in_flight = FALSE;
	params[0] = id;
	if (!axis_db_conn_exec(conn, "SELECT EXISTS (SELECT 1 FROM music_grab g WHERE g.album_id = a.id"
	        " AND g.closed_at IS NULL), a.get_missing FROM music_album a WHERE a.id = $1::bigint", 1, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0) {
		*gone = TRUE;
		return TRUE;
	}
	axis_db_result_get_boolean(row, 0, 0, in_flight);
	axis_db_result_get_boolean(row, 0, 1, &on);
	/* Switched off since the search began, by a person or by Remove and
	 * recycle its files before it moves the first song: a search of Axis's
	 * own downloads nothing for it any more. */
	if (!*in_flight && !on && !grab->manual && album != NULL && album->by_switch) {
		g_free(want->refusal);
		want->refusal = g_strdup("Get this album was switched off meanwhile");
		*in_flight = TRUE;
	}
	return TRUE;
}

static gboolean
event(
	gpointer               data,
	AxisDbConn            *conn,
	gint64                 owner_id,
	const AxisAcquireWant *want,
	const gchar           *kind,
	const gchar           *user,
	gint64                 search_id,
	gint64                 grab_id,
	const gchar           *text,
	GError               **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = NULL;
	g_autofree gchar *label = NULL;
	const gchar *params[1];
	gint64 title_id = 0;

	(void)data;
	if (want != NULL)
		return axis_music_store_event(conn, want->owner_id, want->title_id, want->label, kind, text, user, search_id,
			grab_id, error);
	id = g_strdup_printf("%" G_GINT64_FORMAT, owner_id);
	params[0] = id;
	if (!axis_db_conn_exec(conn, "SELECT title_id FROM music_album WHERE id = $1::bigint", 1, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0)
		return TRUE;
	axis_db_result_get_int64(row, 0, 0, &title_id);
	label = axis_music_label_of(conn, title_id, error);
	if (label == NULL)
		return FALSE;
	return axis_music_store_event(conn, owner_id, title_id, label, kind, text, user, search_id, grab_id, error);
}

static gboolean
retry(
	gpointer      data,
	AxisDbConn   *conn,
	gint64        owner_id,
	gint64        grab_id,
	const gchar  *user,
	GError      **error
){
	(void)data;
	(void)grab_id;
	return axis_music_store_enqueue_search(conn, owner_id, "retry", user, NULL, error);
}

/* Whether its switch is on ("monitored" is the layer's word). */
static gboolean
monitored(
	gpointer      data,
	AxisDbConn   *conn,
	gint64        owner_id,
	gint64        grab_id,
	gboolean     *is_on,
	GError      **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, owner_id);
	const gchar *params[1];

	(void)data;
	(void)grab_id;
	*is_on = FALSE;
	params[0] = id;
	if (!axis_db_conn_exec(conn, "SELECT get_missing FROM music_album WHERE id = $1::bigint", 1, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) > 0)
		axis_db_result_get_boolean(row, 0, 0, is_on);
	return TRUE;
}

/* The follow-up's part: an import for each completed download. */
static gboolean
follow_more(
	gpointer                  data,
	AxisAcquireFollowReport  *report,
	GError                  **error
){
	return axis_music_request_imports(data, report, error);
}

/* A grab by hand fills the album and replaces nothing: an album that has
 * every song is refused one (stage 1c files only what an album lacks). */
static gboolean
hand_preview(
	gpointer                    data,
	AxisDbConn                 *conn,
	AxisAcquireWant            *want,
	const AxisAcquireCandidate *candidate,
	AxisAcquireHandPreview     *preview,
	GError                    **error
){
	g_autoptr(AxisAlbumFacts) facts = NULL;
	gboolean whole;

	(void)conn;
	(void)candidate;
	if (!axis_music_get(data, want->owner_id, &facts, error))
		return FALSE;
	whole = facts != NULL && facts->tracks > 0 && facts->songs >= facts->tracks;
	if (whole) {
		g_free(preview->refused);
		preview->refused = g_strdup_printf("%s has every song already.", facts->title != NULL ? facts->title :
			"The album");
		return TRUE;
	}
	g_ptr_array_add(preview->fills, g_strdup(facts != NULL && facts->songs > 0 ? "the songs the album lacks" :
		"the album"));
	g_free(preview->import_text);
	preview->import_text = g_strdup("Once it has downloaded, Axis checks its files, matches them to a release of the "
		"album and files the songs the album lacks in its Music folder; a download that brings only part of them "
		"waits for you. The format profile is set aside.");
	return TRUE;
}

/* ── Soulseek (stage 8, axis-music-soulseek.h) ──────────────────── */

static gboolean
soulseek_usable(
	gpointer    data,
	gboolean   *usable,
	GError    **error
){
	return axis_music_soulseek_usable(data, usable, error);
}

/* The kept folders as releases, in the order of their fit. */
static GPtrArray *
folder_releases(const GPtrArray *kept)
{
	GPtrArray *releases = g_ptr_array_new_with_free_func((GDestroyNotify)axis_indexer_release_free);
	guint i;

	for (i = 0; i < kept->len; i++) {
		const AxisMusicSoulseekKept *one = g_ptr_array_index(kept, i);
		AxisIndexerRelease *release = axis_indexer_release_new();

		release->id = one->folder->id;
		release->name = axis_music_soulseek_folder_name(one->folder);
		release->protocol = AXIS_DOWNLOAD_SOULSEEK;
		release->size_bytes = one->folder->size;
		release->indexer_name = g_strdup("Soulseek");
		release->seeders = -1;
		release->categories[0] = AXIS_INDEXER_CATEGORY_AUDIO;
		release->n_categories = 1;
		g_ptr_array_add(releases, release);
	}
	return releases;
}

/* The album's search, once the indexers' releases are judged: Soulseek is
 * asked when none of them is of a preferred format.  It answers later. */
static gboolean
soulseek_search(
	gpointer                      data,
	AxisAcquireWant              *want,
	const AxisAcquireSourceAsk   *ask,
	GCancellable                 *cancellable,
	AxisIndexerSearchResult     **result_out,
	GError                      **error
){
	g_autoptr(AxisIndexerSearchResult) result = g_new0(AxisIndexerSearchResult, 1);
	AxisIndexerSearchPart *part = g_new0(AxisIndexerSearchPart, 1);
	AxisMusicSoulseekAsked asked;
	Album *album = want->data;
	gboolean have = FALSE;
	guint i;

	(void)cancellable;
	if (!kept_of(data, album, error))
		return FALSE;
	result->releases = folder_releases(album->kept);
	result->parts = g_ptr_array_new_with_free_func((GDestroyNotify)axis_indexer_search_part_free);
	result->n_indexers = -1;
	g_ptr_array_add(result->parts, part);
	part->name = g_strdup("Soulseek");
	part->kind = g_strdup("soulseek");
	part->mode = AXIS_INDEXER_BY_TEXT;
	for (i = 0; i < ask->takeable->len; i++) {
		const AxisAcquireConsidered *c = g_ptr_array_index(ask->takeable, i);
		const Read *read = c->data;

		have = have || (read != NULL && read->preferred);
	}
	if (!axis_music_soulseek_ask(data, album->album_id, album->various ? NULL : album->artist, album->title, ask->cause,
	        ask->user, have, &asked, error))
		return FALSE;
	album->hold_until_us = asked.hold_until_us;
	part->later = asked.later;
	if (album->answered && (!part->later || result->releases->len > 0)) {
		/* What it said last stands for this search, whether or not it is asked
		 * anew (an answer that held nothing is not worth a word then). */
		part->asked = part->kept = TRUE;
		part->n_releases = result->releases->len;
	} else {
		part->not_asked = g_steal_pointer(&asked.not_asked);
		if (!part->later && part->not_asked == NULL)
			part->not_asked = g_strdup("it is asked only by a search of the schedule or of a person");
	}
	axis_music_soulseek_asked_clear(&asked);
	*result_out = g_steal_pointer(&result);
	return TRUE;
}

/* Whether a person can have the folder @release_id now: what its turn at
 * Soulseek would refuse is refused here, with the reason. */
static gboolean
soulseek_reference(
	gpointer      data,
	gint64        release_id,
	gchar       **reference,
	gboolean     *expired,
	gchar       **problem,
	GError      **error
){
	AxisMusic *self = data;
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(GPtrArray) kept = NULL;
	g_autofree gchar *id = int_text(release_id);
	g_autofree gchar *shut = NULL;
	const gchar *params[1] = { id };
	gboolean answered = FALSE;
	guint i;

	*reference = NULL;
	*expired = TRUE;
	if (!axis_db_pool_exec(self->pool, "SELECT s.album_id FROM music_soulseek_folder f JOIN music_soulseek_search s"
	        " ON s.id = f.search_id WHERE f.id = $1::bigint AND s.album_id IS NOT NULL", 1, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0)
		return TRUE;
	if (!axis_music_soulseek_kept_now(self, row_int(row, 0, 0), TRUE, &kept, &answered, &shut, error))
		return FALSE;
	for (i = 0; i < kept->len; i++) {
		const AxisMusicSoulseekKept *one = g_ptr_array_index(kept, i);

		if (one->folder->id != release_id)
			continue;
		*expired = FALSE;
		if (shut != NULL)
			*problem = g_strdup_printf("nothing is fetched from Soulseek now: %s", shut);
		else if (one->why != NULL && !one->chosen_ok)
			*problem = g_strdup(one->why);
		else
			*reference = g_strdup(one->folder->key);
	}
	return TRUE;
}

static gboolean
soulseek_live(
	gpointer       data,
	const GArray  *ids,
	GHashTable   **live,
	GError       **error
){
	AxisMusic *self = data;
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GString) list = g_string_new("{");
	g_autofree gchar *at = NULL;
	const gchar *params[2];
	gint64 now = 0;
	guint i;

	*live = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, NULL);
	for (i = 0; i < ids->len; i++)
		g_string_append_printf(list, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "", g_array_index(ids, gint64, i));
	g_string_append_c(list, '}');
	if (!axis_music_soulseek_now(self, NULL, &now, error))
		return FALSE;
	at = int_text(now);
	params[0] = list->str;
	params[1] = at;
	/* (A folder kept only for the fetch that waits for it is no one's.) */
	if (!axis_db_pool_exec(self->pool, "SELECT f.id FROM music_soulseek_folder f JOIN music_soulseek_search s ON s.id ="
	        " f.search_id WHERE f.id = ANY ($1::bigint[]) AND f.kept_until > " AT("$2") " AND s.kept_until > " AT("$2"), 2,
	        params, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		gint64 *key = g_new(gint64, 1);

		*key = row_int(rows, i, 0);
		g_hash_table_add(*live, key);
	}
	return TRUE;
}

static const AxisAcquireOwnSources own_sources = {
	soulseek_usable,
	NULL,	/* search: it is asked after the indexers' releases were judged */
	soulseek_reference,
	soulseek_live,
	soulseek_search
};

static const AxisAcquireOwnerInfo acquire_info = {
	AXIS_MUSIC_MODULE_ID,
	"album",
	"music_album",
	"album_id",
	"music_search",
	"music_candidate",
	"music_grab",
	"music_blocklist",
	"music_album",
	/* A manual search's job has a key of its own. */
	"'" AXIS_MUSIC_SEARCH_KEY_PREFIX "' || s.album_id::text || CASE WHEN s.cause = 'list' THEN ':list' ELSE '' END",
	"'" AXIS_MUSIC_SEARCH_KEY_PREFIX "' || g.album_id::text",
	AXIS_MUSIC_SETTING_FLOOR,
	AXIS_MUSIC_SETTING_FLOOR_MAX,
	AXIS_MUSIC_SETTING_GIVE_UP,
	AXIS_MUSIC_SETTING_PROTOCOL,
	AXIS_MUSIC_SETTING_RETENTION,
	NULL,	/* languages: an album has none to choose */
	FALSE,
	load,
	NULL,	/* read_disk: an album with its songs is not searched for by itself (load()) */
	prepare,
	NULL,	/* judge: the format profile decides (own) */
	NULL,
	NULL,
	claim_check,
	axis_music_soulseek_claimed,
	event,
	retry,
	follow_more,
	monitored,
	hand_preview,
	TRUE,	/* force: Grab it by force is offered (another kind, a name that does not fit) */
	NULL,	/* unmatched: the music reader reads every name */
	NULL,	/* standing: an album's own open grab stands in the way */
	NULL,	/* search_kept_sql: an album's page reads its latest searches */
	&own_judge,
	&own_sources,	/* Soulseek, asked when the indexers have nothing preferred */
	TRUE,	/* takes_soulseek */
	TRUE,	/* blocks_end: music_blocklist.expires_at */
	axis_music_soulseek_sends_later,
	axis_music_soulseek_claim_waits,
	axis_music_soulseek_own_failure,
	axis_music_soulseek_own_refusal
};

const AxisAcquireOwnerInfo *
axis_music_acquire_info(void)
{
	return &acquire_info;
}

gboolean
axis_music_searches(AxisMusic *self)
{
	return self->acquire != NULL;
}

AxisAcquire *
axis_music_get_acquire(AxisMusic *self)
{
	return self->acquire;
}

/* ── The job's work ─────────────────────────────────────────────── */

/* After an automatic search (or Search now): one more without an acceptable
 * release, or none after a grab; from the twentieth on, the album needs
 * attention and is searched once a week. */
static gboolean
count_search(
	AxisMusic                     *self,
	gint64                         album_id,
	gboolean                       arrived,
	const AxisAcquireSearchReport *report,
	GError                       **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, album_id);
	g_autofree gchar *limit = g_strdup_printf("%d", AXIS_MUSIC_SEARCHES_BEFORE_ATTENTION);
	g_autofree gchar *text = NULL;
	const gchar *params[2];
	gboolean fruitless;
	gboolean became = FALSE;
	gint64 count = 0;
	AxisDbConn *conn;
	gboolean ok;

	if (!report->searched || report->outcome == NULL)
		return TRUE;
	fruitless = strcmp(report->outcome, "nothing_found") == 0 || strcmp(report->outcome, "none_acceptable") == 0 ||
		strcmp(report->outcome, "exhausted") == 0;
	if (!fruitless && strcmp(report->outcome, "grabbed") != 0)
		return TRUE;
	/* One more look at what the last search began is none of the twenty. */
	if (fruitless && arrived)
		return TRUE;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	params[0] = id;
	params[1] = limit;
	ok = axis_db_conn_begin(conn, error);
	if (ok && !fruitless)
		ok = axis_db_conn_exec(conn, "UPDATE music_album SET searches_unfound = 0 WHERE id = $1::bigint", 1, params,
			NULL, error);
	if (ok && fruitless) {
		/* The pacing wrote the next search already; from the twentieth on it is
		 * a week after this one at the soonest. */
		ok = axis_db_conn_exec(conn, "UPDATE music_album SET searches_unfound = searches_unfound + 1,"
			" next_search_at = CASE WHEN searches_unfound + 1 >= $2::integer"
			"  THEN greatest(next_search_at, now() + interval '7 days') ELSE next_search_at END"
			" WHERE id = $1::bigint RETURNING searches_unfound", 2, params, &row, error);
		if (ok && axis_db_result_get_n_rows(row) > 0) {
			axis_db_result_get_int64(row, 0, 0, &count);
			became = count == AXIS_MUSIC_SEARCHES_BEFORE_ATTENTION;
		}
	}
	if (ok && became) {
		g_autoptr(AxisDbResult) title = NULL;
		g_autofree gchar *label = NULL;
		gint64 title_id = 0;

		text = g_strdup_printf("Searched %d times without an acceptable release: it needs attention. Search by hand "
			"lists what the indexers have, with why each was refused; another format profile may take one. Axis "
			"searches for it once a week from now on.", AXIS_MUSIC_SEARCHES_BEFORE_ATTENTION);
		ok = axis_db_conn_exec(conn, "SELECT title_id FROM music_album WHERE id = $1::bigint", 1, params, &title,
			error);
		if (ok && axis_db_result_get_n_rows(title) > 0) {
			axis_db_result_get_int64(title, 0, 0, &title_id);
			label = axis_music_label_of(conn, title_id, error);
			ok = label != NULL && axis_music_store_event(conn, album_id, title_id, label, "attention", text, NULL,
				report->search_id, 0, error);
		}
	}
	ok = ok && axis_db_conn_commit(conn, error);
	if (!ok)
		axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

gboolean
axis_music_run_search(
	AxisMusic                *self,
	gint64                    album_id,
	const gchar              *cause,
	const gchar              *user,
	GCancellable             *cancellable,
	AxisAcquireSearchReport  *report_out,
	GError                  **error
){
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, album_id);
	AxisAcquireSearchReport report;
	AxisAcquireTarget target;
	const gchar *params[1];

	memset(&report, 0, sizeof(report));
	if (report_out != NULL)
		*report_out = report;
	if (self->acquire == NULL) {
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_UNUSABLE, "this Axis does not search for music");
		return FALSE;
	}
	params[0] = id;
	memset(&target, 0, sizeof(target));
	target.owner_id = album_id;
	target.person = g_strcmp0(cause, "manual") == 0 || g_strcmp0(cause, "list") == 0;
	if (!axis_acquire_run_search(self->acquire, &target, cause, user, cancellable, &report, error))
		return FALSE;
	/* The first search that asked the indexers and had an answer starts the
	 * profile's wait for a preferred format (it judged its releases as if
	 * the wait began with it).  A search skipped (the album not out yet, no
	 * Music folder, every song there) or settled before asking anyone, and
	 * one that ended only in the indexers' errors, start nothing: else the
	 * wait could be over before the first real search.  Only for the profile
	 * the search read: one chosen meanwhile waits from its own first search. */
	if (report.answered) {
		g_autofree gchar *profile = g_strdup_printf("%" G_GINT64_FORMAT, report.profile_id);
		const gchar *stamp[2];

		stamp[0] = id;
		stamp[1] = profile;
		if (!axis_db_pool_exec(self->pool, "UPDATE music_album SET waiting_since = now() WHERE id = $1::bigint"
		        " AND waiting_since IS NULL AND profile_id = $2::bigint", 2, stamp, NULL, error))
			return FALSE;
	}
	/* A release that waits for the profile's wait: the next search comes no
	 * later than the wait's end (the floor alone could be a week after it). */
	if (report.searched && g_strcmp0(report.outcome, "waiting") == 0 && g_strcmp0(cause, "list") != 0 &&
	    !axis_db_pool_exec(self->pool, "UPDATE music_album a SET next_search_at = least(a.next_search_at,"
	        " greatest(a.waiting_since + p.wait_days * interval '1 day', now() + interval '1 hour'))"
	        " FROM music_profile p WHERE p.id = a.profile_id AND a.id = $1::bigint AND a.waiting_since IS NOT NULL"
	        " AND p.wait_days > 0 AND a.waiting_since + p.wait_days * interval '1 day' > now()", 1, params, NULL, error))
		return FALSE;
	/* A person's look counts for nothing; every other search does. */
	if (g_strcmp0(cause, "list") != 0 && !count_search(self, album_id, g_strcmp0(cause, "arrived") == 0, &report,
	        error))
		return FALSE;
	if (report_out != NULL)
		*report_out = report;
	return TRUE;
}

/* The list keeps its releases and what the indexers said, whatever became of
 * their stored answers, of an indexer or of a client since.  One that waits
 * for an answer of its own is told of that one only. */
gboolean
axis_music_run_list_again(
	AxisMusic  *self,
	gint64      album_id,
	GError    **error
){
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, album_id);
	const gchar *params[2] = { id, "Soulseek" AXIS_ACQUIRE_ANSWERS_LATER };
	g_autoptr(AxisDbResult) waits = NULL;
	g_autoptr(GPtrArray) kept = NULL;
	g_autofree gchar *shut = NULL;
	gboolean answered = FALSE;

	/* Its folders first: done again after a crash between the two, they are
	 * there already and the words still wait. */
	if (!axis_db_pool_exec(self->pool, "SELECT 1 FROM music_soulseek_search w WHERE w.album_id = $1::bigint AND w.for_list"
	        " AND w.ended_at IS NULL", 1, params, &waits, error))
		return FALSE;
	if (self->acquire != NULL && axis_db_result_get_n_rows(waits) == 0) {
		if (!axis_music_soulseek_kept_now(self, album_id, TRUE, &kept, &answered, &shut, error))
			return FALSE;
		if (kept->len > 0) {
			g_autoptr(GPtrArray) releases = folder_releases(kept);
			AxisAcquireTarget target;
			guint added = 0;

			memset(&target, 0, sizeof(target));
			target.owner_id = album_id;
			target.by_hand = TRUE;
			if (!axis_acquire_extend_list(self->acquire, &target, releases, &added, error))
				return FALSE;
		}
	}
	return axis_db_pool_exec(self->pool, "UPDATE music_search l SET how = left(CASE"
		"  WHEN strpos(coalesce(l.how, ''), $2::text) > 0 THEN replace(l.how, $2::text, 'Soulseek: ' || a.said)"
		"  ELSE concat_ws('; ', nullif(l.how, ''), 'Soulseek: ' || a.said) END, 1000)"
		" FROM (SELECT CASE WHEN s.state <> 'read' THEN 'its search has no answer: ' || s.problem"
		"   WHEN s.responses = 0 THEN 'nobody answered' WHEN s.responses = 1 THEN '1 person answered'"
		"   ELSE s.responses || ' people answered' END AS said FROM music_soulseek_search s"
		"  WHERE s.album_id = $1::bigint AND s.ended_at IS NOT NULL ORDER BY s.id DESC LIMIT 1) a"
		" WHERE a.said IS NOT NULL AND l.id = (SELECT max(m.id) FROM music_search m WHERE m.album_id = $1::bigint"
		" AND m.cause = 'list') AND NOT EXISTS (SELECT 1 FROM music_soulseek_search w WHERE w.album_id = $1::bigint"
		" AND w.for_list AND w.ended_at IS NULL)", 2, params, NULL, error);
}

gboolean
axis_music_run_follow(
	AxisMusic                *self,
	AxisAcquireFollowReport  *report,
	GError                  **error
){
	if (self->acquire == NULL) {
		if (report != NULL)
			memset(report, 0, sizeof(*report));
		return TRUE;
	}
	return axis_acquire_run_follow(self->acquire, report, error);
}

gboolean
axis_music_run_schedule(
	AxisMusic                *self,
	AxisMusicScheduleReport  *report_out,
	GError                  **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	AxisMusicScheduleReport report;
	gint64 per_run = 5;
	AxisDbConn *conn;
	gboolean ok;
	guint i;

	memset(&report, 0, sizeof(report));
	if (self->acquire == NULL) {
		if (report_out != NULL)
			*report_out = report;
		return TRUE;
	}
	if (self->settings != NULL && axis_settings_lookup(self->settings, AXIS_MUSIC_SETTING_PER_RUN, NULL) != NULL)
		per_run = axis_settings_get_integer(self->settings, AXIS_MUSIC_SETTING_PER_RUN);
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	/* The times of the next searches were written by the database's clock,
	 * and are read against it.  Only a few at a time are read: at most
	 * per_run are queued, and one on a volume that is not usable is passed
	 * over. */
	ok = axis_db_conn_exec(conn, "SELECT a.id, v.state FROM music_album a JOIN meta_title t ON t.id = a.title_id"
		" JOIN music_profile p ON p.id = a.profile_id JOIN library_root r ON r.id = a.root_id"
		" JOIN volume v ON v.id = r.volume_id"
		" WHERE a.get_missing AND NOT coalesce(t.release_date > current_date, false) AND cardinality(p.formats) > 0"
		" AND (a.next_search_at IS NULL OR a.next_search_at <= now())"
		" AND NOT EXISTS (SELECT 1 FROM music_grab g WHERE g.album_id = a.id AND g.closed_at IS NULL)"
		" AND NOT EXISTS (SELECT 1 FROM job j WHERE j.dedupe_key = '" AXIS_MUSIC_SEARCH_KEY_PREFIX "' || a.id::text"
		"  AND j.state IN ('queued', 'running'))"
		/* (Task 3.16.)  One whose every song is filed, as load() skips it. */
		" AND NOT " AXIS_MUSIC_WHOLE_SQL
		/* (Stage 4's second part.)  Nor one a copy of which waits to be
		 * recognized again, as load() skips it. */
		" AND NOT " AXIS_MUSIC_COPY_WAITS_SQL("a")
		" ORDER BY a.last_search_at ASC NULLS FIRST, a.added_at, a.id LIMIT 500", 0, NULL, &rows, error);
	for (i = 0; ok && i < axis_db_result_get_n_rows(rows); i++) {
		AxisVolumeState state = AXIS_VOLUME_OFFLINE;
		gboolean created = FALSE;
		gint64 album_id = 0;

		if (!axis_volume_state_from_string(axis_db_result_get_text(rows, i, 1), &state) ||
		    !axis_volume_state_is_usable(state))
			continue;
		report.due++;
		if ((gint64)report.queued >= per_run)
			continue;
		axis_db_result_get_int64(rows, i, 0, &album_id);
		ok = axis_music_store_enqueue_search(conn, album_id, "scheduled", NULL, &created, error);
		if (ok && created)
			report.queued++;
	}
	axis_db_pool_release(self->pool, conn);
	if (report_out != NULL)
		*report_out = report;
	return ok;
}

/* ── A person's search ──────────────────────────────────────────── */

static gchar *
key_of(
	gint64   album_id,
	gboolean list
){
	return g_strdup_printf(AXIS_MUSIC_SEARCH_KEY_PREFIX "%" G_GINT64_FORMAT "%s", album_id, list ? ":list" : "");
}

/* The album's search is queued already, by the scheduler say: raised to a
 * person's priority, not left behind the scheduler's backlog, and with @cause
 * "manual" made that person's own (one that is a person's stays theirs).  A
 * manual search that was only to be listed again asks, now that a person wants
 * one.  One that runs is left as it is. */
static gboolean
raise_queued(
	AxisDbConn   *conn,
	const gchar  *key,
	const gchar  *cause,
	const gchar  *user,
	GError      **error
){
	const gchar *params[2];

	params[0] = key;
	params[1] = user;
	if (g_strcmp0(cause, "manual") == 0)
		return axis_db_conn_exec(conn, "UPDATE job SET priority = greatest(priority, 10), payload = (payload - 'user')"
			" || jsonb_build_object('cause', 'manual') || CASE WHEN $2::text IS NULL THEN '{}'::jsonb"
			" ELSE jsonb_build_object('user', $2::text) END WHERE dedupe_key = $1 AND state = 'queued'"
			" AND payload->>'cause' IS DISTINCT FROM 'manual'", 2, params, NULL, error);
	if (g_strcmp0(cause, "list") == 0 &&
	    !axis_db_conn_exec(conn, "UPDATE job SET payload = (payload - '" AXIS_MUSIC_SEARCH_KEPT "') || CASE WHEN $2::text IS NULL"
	        " THEN '{}'::jsonb ELSE jsonb_build_object('user', $2::text) END WHERE dedupe_key = $1 AND state = 'queued'"
	        " AND payload->'" AXIS_MUSIC_SEARCH_KEPT "' IS NOT NULL", 2, params, NULL, error))
		return FALSE;
	return axis_db_conn_exec(conn, "UPDATE job SET priority = 10 WHERE dedupe_key = $1 AND state = 'queued'"
		" AND priority < 10", 1, params, NULL, error);
}

static gboolean
enqueue_search(
	AxisDbConn   *conn,
	gint64        album_id,
	const gchar  *cause,
	const gchar  *user,
	gboolean      kept,
	gboolean     *created,
	GError      **error
){
	g_autoptr(JsonObject) payload = json_object_new();
	/* A manual search's job is never merged with an automatic one. */
	g_autofree gchar *key = key_of(album_id, g_strcmp0(cause, "list") == 0);
	gboolean made = FALSE;
	AxisJobSpec spec;

	if (created != NULL)
		*created = FALSE;
	json_object_set_int_member(payload, "album", album_id);
	json_object_set_string_member(payload, "cause", cause);
	if (user != NULL)
		json_object_set_string_member(payload, "user", user);
	if (kept)
		json_object_set_boolean_member(payload, AXIS_MUSIC_SEARCH_KEPT, TRUE);
	memset(&spec, 0, sizeof(spec));
	spec.kind = AXIS_MUSIC_SEARCH_KIND;
	spec.queue = AXIS_ACQUIRE_SEARCH_QUEUE;
	spec.payload = payload;
	spec.priority = g_strcmp0(cause, "scheduled") == 0 ? 0 : 10;
	spec.dedupe_key = key;
	spec.max_attempts = 2;
	if (!axis_job_enqueue(conn, &spec, NULL, &made, error))
		return FALSE;
	if (created != NULL)
		*created = made;
	return made || kept || spec.priority == 0 || raise_queued(conn, key, cause, user, error);
}

gboolean
axis_music_store_enqueue_search(
	AxisDbConn   *conn,
	gint64        album_id,
	const gchar  *cause,
	const gchar  *user,
	gboolean     *created,
	GError      **error
){
	return enqueue_search(conn, album_id, cause, user, FALSE, created, error);
}

gboolean
axis_music_store_enqueue_list_again(
	AxisDbConn  *conn,
	gint64       album_id,
	gboolean    *created,
	GError     **error
){
	return enqueue_search(conn, album_id, "list", NULL, TRUE, created, error);
}

/* Whether a job of @key is queued or running. */
static gboolean
job_in_hand(
	AxisDbConn   *conn,
	const gchar  *key,
	gboolean     *in_hand,
	GError      **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	const gchar *params[1];

	*in_hand = FALSE;
	params[0] = key;
	if (!axis_db_conn_exec(conn, "SELECT 1 FROM job WHERE dedupe_key = $1 AND state IN ('queued', 'running') LIMIT 1",
	        1, params, &rows, error))
		return FALSE;
	*in_hand = axis_db_result_get_n_rows(rows) > 0;
	return TRUE;
}

gboolean
axis_music_ask_search(
	AxisMusic       *self,
	gint64           album_id,
	gboolean         list,
	const gchar     *user,
	AxisMusicAsked  *asked,
	GError         **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, album_id);
	g_autofree gchar *within = g_strdup_printf("%d", AXIS_ACQUIRE_SEARCH_AGAIN_S);
	g_autofree gchar *key = key_of(album_id, list);
	const gchar *params[3];
	gboolean in_hand = FALSE;
	gboolean made = FALSE;
	gint64 title_id = 0;
	AxisDbConn *conn;
	gboolean ok;

	*asked = AXIS_MUSIC_ASKED_IN_HAND;
	if (self->acquire == NULL) {
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_UNUSABLE, "this Axis does not search for "
			"music: it needs an indexer and a download client");
		return FALSE;
	}
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	params[0] = id;
	params[1] = within;
	params[2] = list ? "true" : "false";
	ok = axis_db_conn_exec(conn, "SELECT a.title_id, EXISTS (SELECT 1 FROM music_search s WHERE s.album_id = a.id"
		"  AND (s.cause = 'list') = $3::boolean AND s.finished_at > now() - $2::integer * interval '1 second')"
		" FROM music_album a WHERE a.id = $1::bigint", 3, params, &rows, error);
	if (ok && axis_db_result_get_n_rows(rows) == 0) {
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND, "there is no such album in Music");
		ok = FALSE;
	}
	ok = ok && job_in_hand(conn, key, &in_hand, error);
	if (ok && in_hand) {
		ok = raise_queued(conn, key, list ? "list" : "manual", user, error);
	} else if (ok) {
		gboolean recent = FALSE;

		axis_db_result_get_int64(rows, 0, 0, &title_id);
		axis_db_result_get_boolean(rows, 0, 1, &recent);
		if (recent) {
			*asked = AXIS_MUSIC_ASKED_RECENT;
		} else {
			ok = axis_db_conn_begin(conn, error) &&
				axis_music_store_enqueue_search(conn, album_id, list ? "list" : "manual", user, &made, error);
			if (ok && made && list) {
				g_autofree gchar *label = axis_music_label_of(conn, title_id, error);
				g_autofree gchar *text = g_strdup_printf("A search by hand asked for%s%s: it lists what the indexers "
					"have and grabs nothing by itself.", user != NULL ? " by " : "", user != NULL ? user : "");

				ok = label != NULL && axis_music_store_event(conn, album_id, title_id, label, "searched", text, user,
					0, 0, error);
			}
			ok = ok && axis_db_conn_commit(conn, error);
			axis_db_conn_rollback(conn, NULL);
			if (ok)
				*asked = made ? AXIS_MUSIC_ASKED_QUEUED : AXIS_MUSIC_ASKED_IN_HAND;
		}
	}
	axis_db_pool_release(self->pool, conn);
	return ok;
}

gboolean
axis_music_get_search(
	AxisMusic              *self,
	gint64                  album_id,
	gboolean                list,
	AxisAcquireSearchInfo **search,
	GPtrArray             **candidates,
	gboolean               *running,
	GError                **error
){
	g_autoptr(AxisDbResult) found = NULL;
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, album_id);
	g_autofree gchar *key = key_of(album_id, list);
	const gchar *params[2];
	gboolean in_hand = FALSE;
	gint64 search_id = 0;
	AxisDbConn *conn;
	gboolean ok;

	*search = NULL;
	*candidates = NULL;
	if (running != NULL)
		*running = FALSE;
	if (self->acquire == NULL) {
		*candidates = g_ptr_array_new_with_free_func((GDestroyNotify)axis_acquire_candidate_free);
		return TRUE;
	}
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	params[0] = id;
	params[1] = list ? "true" : "false";
	ok = axis_db_conn_exec(conn, "SELECT id FROM music_search WHERE album_id = $1::bigint AND (cause = 'list') ="
		" $2::boolean ORDER BY id DESC LIMIT 1", 2, params, &found, error);
	if (ok && axis_db_result_get_n_rows(found) > 0) {
		axis_db_result_get_int64(found, 0, 0, &search_id);
		/* With the blocklist as it is now. */
		ok = axis_acquire_store_search(self->acquire, conn, album_id, search_id, search, error) &&
			axis_acquire_store_candidates(self->acquire, conn, search_id, candidates, error) &&
			axis_acquire_candidates_mark_blocked(self->acquire, conn, album_id, *candidates, error);
	}
	ok = ok && job_in_hand(conn, key, &in_hand, error);
	axis_db_pool_release(self->pool, conn);
	if (!ok) {
		g_clear_pointer(search, axis_acquire_search_info_free);
		g_clear_pointer(candidates, g_ptr_array_unref);
		return FALSE;
	}
	if (*candidates == NULL)
		*candidates = g_ptr_array_new_with_free_func((GDestroyNotify)axis_acquire_candidate_free);
	if (running != NULL)
		*running = in_hand;
	return TRUE;
}

gboolean
axis_music_blocklist(
	AxisMusic    *self,
	gint64        album_id,
	GPtrArray   **blocks,
	GError      **error
){
	AxisDbConn *conn;
	gboolean ok;

	*blocks = NULL;
	if (self->acquire == NULL) {
		*blocks = g_ptr_array_new_with_free_func((GDestroyNotify)axis_acquire_block_free);
		return TRUE;
	}
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_acquire_store_blocklist(self->acquire, conn, album_id, blocks, error);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

gboolean
axis_music_unblock(
	AxisMusic    *self,
	gint64        album_id,
	gint64        entry_id,
	const gchar  *user,
	GError      **error
){
	g_autoptr(GPtrArray) deleted = NULL;
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, album_id);
	g_autofree gchar *label = NULL;
	const gchar *params[1];
	gboolean found = FALSE;
	gint64 title_id = 0;
	AxisDbConn *conn;
	gboolean ok;

	if (self->acquire == NULL) {
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND, "there is no such entry");
		return FALSE;
	}
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	params[0] = id;
	ok = axis_db_conn_begin(conn, error) && axis_acquire_store_lock(self->acquire, conn, album_id, &found, error);
	if (ok && !found) {
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND, "there is no such album in Music");
		ok = FALSE;
	}
	ok = ok && axis_db_conn_exec(conn, "SELECT title_id FROM music_album WHERE id = $1::bigint", 1, params, &row,
		error) && axis_acquire_store_unblock(self->acquire, conn, album_id, entry_id, &deleted, error);
	if (ok && deleted->len == 0) {
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND, "that release is not on the album's "
			"blocklist");
		ok = FALSE;
	}
	if (ok) {
		const gchar *name = g_ptr_array_index(deleted, 0);
		g_autofree gchar *text = g_strdup_printf("%s was taken off the blocklist%s%s: a search may take it again.",
			name, user != NULL ? " by " : "", user != NULL ? user : "");

		axis_db_result_get_int64(row, 0, 0, &title_id);
		label = axis_music_label_of(conn, title_id, error);
		ok = label != NULL && axis_music_store_event(conn, album_id, title_id, label, "unblocked", text, user, 0, 0,
			error);
	}
	ok = ok && axis_db_conn_commit(conn, error);
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

/* ── An administrator's grab ────────────────────────────────────── */

/* SENT, or claimed to be sent when its turn comes: %TRUE; anything else in the
 * album's words. */
static gboolean
grab_failed(
	AxisAcquireGrabResult   result,
	const gchar            *problem,
	GError                **error
){
	switch (result) {
	case AXIS_ACQUIRE_GRAB_SENT:
	case AXIS_ACQUIRE_GRAB_CLAIMED:
		return TRUE;
	case AXIS_ACQUIRE_GRAB_NOT_FOUND:
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND, "there is no such album in Music");
		break;
	case AXIS_ACQUIRE_GRAB_NO_CANDIDATE:
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND, "that release is not one of the "
			"album's searches'");
		break;
	case AXIS_ACQUIRE_GRAB_REFUSED:
		g_set_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED, "a fixed rule rejects this release: %s",
			problem != NULL ? problem : "it is not certainly this album.");
		break;
	case AXIS_ACQUIRE_GRAB_BLOCKLISTED:
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED, "this release is on the album's "
			"blocklist: take it off the blocklist first");
		break;
	case AXIS_ACQUIRE_GRAB_IN_FLIGHT:
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_IN_FLIGHT, "a grab of the album is in flight "
			"already");
		break;
	case AXIS_ACQUIRE_GRAB_NEEDS_TICK:
	case AXIS_ACQUIRE_GRAB_CHANGED:
		g_set_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED, "%s", problem != NULL ? problem : "what its "
			"confirmation showed has changed. Nothing was sent");
		break;
	case AXIS_ACQUIRE_GRAB_REPLACE_STUCK:
		g_set_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_IN_FLIGHT, "%s", problem != NULL ? problem : "the "
			"download in flight could not be replaced. Nothing was sent");
		break;
	case AXIS_ACQUIRE_GRAB_OFFLINE:
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_UNUSABLE, "the album's Music folder is not "
			"online: nothing is sent until it is back");
		break;
	case AXIS_ACQUIRE_GRAB_EXPIRED:
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXPIRED, "the search that found it has "
			"expired: search again");
		break;
	case AXIS_ACQUIRE_GRAB_GONE:
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND, "the album was removed meanwhile");
		break;
	case AXIS_ACQUIRE_GRAB_NO_CLIENT:
		g_set_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_UNUSABLE, "%s", problem != NULL ? problem :
			"no usable download client takes it");
		break;
	default:
		g_set_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_FAILED, "%s", problem != NULL ? problem :
			"it could not be sent");
		break;
	}
	return FALSE;
}

/* The layer's "not one of its searches'" in the album's words. */
static gboolean
not_found(GError **error)
{
	if (error != NULL && g_error_matches(*error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND)) {
		g_clear_error(error);
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND, "that release is not one of the "
			"album's searches'");
	}
	return FALSE;
}

static gboolean
no_searches(
	AxisMusic  *self,
	GError    **error
){
	if (self->acquire != NULL)
		return FALSE;
	g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_UNUSABLE, "this Axis does not search for music");
	return TRUE;
}

static void
target_of(
	AxisAcquireTarget *target,
	gint64             album_id
){
	memset(target, 0, sizeof(*target));
	target->owner_id = album_id;
	target->by_hand = TRUE;
	target->person = TRUE;
}

gboolean
axis_music_hand_preview(
	AxisMusic                *self,
	gint64                    album_id,
	gint64                    candidate_id,
	AxisAcquireHandPreview  **preview,
	GError                  **error
){
	AxisAcquireTarget target;

	if (no_searches(self, error))
		return FALSE;
	target_of(&target, album_id);
	if (!axis_acquire_hand_preview(self->acquire, &target, candidate_id, preview, error))
		return not_found(error);
	return TRUE;
}

gboolean
axis_music_grab_by_hand(
	AxisMusic                   *self,
	gint64                       album_id,
	gint64                       candidate_id,
	const AxisAcquireHandTicks  *ticks,
	const gchar                 *user,
	AxisAcquireHandGrabbed      *grabbed,
	AxisAcquireGrabResult       *result_out,
	GError                     **error
){
	g_autofree gchar *problem = NULL;
	AxisAcquireGrabResult result = AXIS_ACQUIRE_GRAB_SOURCE_ERROR;
	AxisAcquireTarget target;

	if (no_searches(self, error))
		return FALSE;
	target_of(&target, album_id);
	if (!axis_acquire_grab_by_hand(self->acquire, &target, candidate_id, user, ticks, grabbed, &result, &problem,
	        error))
		return FALSE;
	if (result_out != NULL)
		*result_out = result;
	return grab_failed(result, problem, error);
}

gboolean
axis_music_force_preview(
	AxisMusic                *self,
	gint64                    album_id,
	gint64                    candidate_id,
	AxisAcquireHandPreview  **preview,
	GError                  **error
){
	AxisAcquireTarget target;

	if (no_searches(self, error))
		return FALSE;
	target_of(&target, album_id);
	if (!axis_acquire_force_preview(self->acquire, &target, candidate_id, preview, error))
		return not_found(error);
	return TRUE;
}

gboolean
axis_music_grab_by_force(
	AxisMusic                    *self,
	gint64                        album_id,
	gint64                        candidate_id,
	const AxisAcquireForceTicks  *ticks,
	const gchar                  *user,
	AxisAcquireHandGrabbed       *grabbed,
	AxisAcquireGrabResult        *result_out,
	GError                      **error
){
	g_autofree gchar *problem = NULL;
	AxisAcquireGrabResult result = AXIS_ACQUIRE_GRAB_SOURCE_ERROR;
	AxisAcquireTarget target;

	if (no_searches(self, error))
		return FALSE;
	target_of(&target, album_id);
	if (!axis_acquire_grab_by_force(self->acquire, &target, candidate_id, user, ticks, grabbed, &result, &problem,
	        error))
		return FALSE;
	if (result_out != NULL)
		*result_out = result;
	/* By force, a refusal is a rule that protects the system (or no fixed
	 * rule at all): its own words. */
	if (result == AXIS_ACQUIRE_GRAB_REFUSED) {
		g_set_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED, "this release cannot be grabbed by force: %s",
			problem != NULL ? problem : "a fixed rule that protects the system rules it out");
		return FALSE;
	}
	return grab_failed(result, problem, error);
}

gboolean
axis_music_block_candidate(
	AxisMusic    *self,
	gint64        album_id,
	gint64        candidate_id,
	const gchar  *user,
	GError      **error
){
	if (no_searches(self, error))
		return FALSE;
	if (!axis_acquire_block_candidate(self->acquire, album_id, candidate_id, user, NULL, error))
		return not_found(error);
	return TRUE;
}
