/*
 * axis-meta-music.h - the music part of a provider's answer: an album's
 * types and artist credit, its releases with their media and tracks, an
 * artist, a recording; and the rules about them that are Axis's own (the
 * reference release, a search's words)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * An album is a title of the kind album (AxisMetaTitle): one MusicBrainz
 * release group, never a release (add-music-module).  What no title column
 * holds of it is here, carried by the title (AxisMetaTitle.album) and stored
 * by the metadata layer in the same transaction as the title
 * (meta_music_group and meta_music_credit, migration music_catalogue).  Its
 * releases, an edition each, with their media and tracks, are evidence for
 * matching: stored apart (axis_meta_music_fetch_releases()), never followed.
 * Artists are not titles: each is a row of its own (meta_music_artist),
 * named by the credits of albums, releases and tracks.
 *
 * MusicBrainz is edited by anyone, so everything here is untrusted: a
 * provider builds it with the cleaning helpers of meta/axis-meta-model.h,
 * and the checks below look at it whole before anything is stored.  GLib
 * only, no I/O: the fuzz target of MusicBrainz's reader reads through it.
 */

#ifndef AXIS_META_MUSIC_H
#define AXIS_META_MUSIC_H

#include <glib.h>

#include "meta/axis-meta-book.h"
#include "meta/axis-meta-model.h"

G_BEGIN_DECLS

/* Limits on one answer's music part. */
#define AXIS_META_MUSIC_MAX_CREDITS     20
#define AXIS_META_MUSIC_MAX_SECONDARY   12
#define AXIS_META_MUSIC_MAX_MEDIA       100
#define AXIS_META_MUSIC_MAX_TRACKS      1000	/* of one release, all its media */
#define AXIS_META_MUSIC_MAX_ISRCS       16
/* The most releases of one album stored (a popular album has a few hundred). */
#define AXIS_META_MUSIC_MAX_RELEASES    1000
/* The most tracks of one album's releases stored, all of them together (a
 * popular album's few hundred releases have a few thousand): the releases
 * past them are left out, and the list is not whole.  This bounds the time
 * one album's store takes. */
#define AXIS_META_MUSIC_MAX_ALBUM_TRACKS 20000
/* The most release groups of one artist stored. */
#define AXIS_META_MUSIC_MAX_GROUPS      2000
/* A page of a list (an artist's release groups, an album's releases) holds
 * at most this many entries. */
#define AXIS_META_MUSIC_PAGE            100

/* No text of an answer is read past this many bytes: an entry with a longer
 * one is left out (design.md section 2, "What is stored"). */
#define AXIS_META_MUSIC_STRING_MAX_BYTES 1000

/* A length is a whole number of milliseconds below a day. */
#define AXIS_META_MUSIC_LENGTH_MAX_MS   (24 * 3600 * 1000 - 1)

/* What a person typed is cut to this many bytes, escaped, in a query. */
#define AXIS_META_MUSIC_QUERY_MAX_BYTES 200

/* The most characters a short text of the music part keeps. */
#define AXIS_META_MUSIC_NAME_MAX_CHARS  500	/* a name, a title, a disambiguation */
#define AXIS_META_MUSIC_CODE_MAX_CHARS  64	/* a format, a barcode, a catalogue number */
#define AXIS_META_MUSIC_NUMBER_MAX_CHARS 16	/* a track's number as printed ("A1") */

/* MusicBrainz's special artist "Various Artists": an album credited to it is
 * a compilation, whose album artist is "Various Artists". */
#define AXIS_META_MUSIC_VARIOUS_ARTISTS "89ad4ac3-39f7-470e-963a-56509c546377"

/**
 * AxisMetaMusicCredit:
 * @artist_mbid: the artist's MusicBrainz id
 * @artist_name: the artist's own name
 * @artist_sort_name: (nullable): its sort name
 * @artist_disambiguation: (nullable): what tells it from another of that name
 * @credited: (nullable): the name as credited here, when it is not the
 *   artist's own
 * @join: (nullable): the phrase that joins it to the next ("feat. ", " & ")
 *
 * One artist of an artist credit, in order: "Bo Sample & The Placeholders"
 * is a credit of two.
 */
typedef struct
{
	gchar *artist_mbid;
	gchar *artist_name;
	gchar *artist_sort_name;
	gchar *artist_disambiguation;
	gchar *credited;
	gchar *join;
} AxisMetaMusicCredit;

/**
 * AxisMetaMusicArtist:
 * @id: the store's id, 0 for an answer not stored yet
 * @mbid: its MusicBrainz id
 * @name: its name
 * @type: (nullable): "person", "group", "orchestra", "choir", "character"
 *   or "other"
 * @country: (nullable): ISO 3166-1 alpha-2, upper case
 * @score: a search's score, 0 to 100; -1 when not from a search
 * @detail: from a look-up of the artist (%FALSE: a search or a credit)
 * @fetched_us, @groups_fetched_us: from the store, 0 if never
 * @groups_whole: from the store: the last browse of its release groups read
 *   every page and left none out
 */
typedef struct
{
	gint64    id;
	gchar    *mbid;
	gchar    *name;
	gchar    *sort_name;
	gchar    *disambiguation;
	gchar    *type;
	gchar    *country;
	gint      score;
	gboolean  detail;
	gint64    fetched_us;
	gint64    groups_fetched_us;
	gboolean  groups_whole;
} AxisMetaMusicArtist;

/**
 * AxisMetaMusicTrack:
 * @id: the store's id, 0 for an answer not stored yet
 * @mbid: the MusicBrainz id of the release's track
 * @position: its place on its medium, 1 and up
 * @number: (nullable): its number as printed ("3", "A1")
 * @length_ms: 0 for unknown
 * @recording_mbid: the id of its recording
 * @recording_title: the recording's title
 * @recording_length_ms: 0 for unknown (MusicBrainz gives the median of its
 *   tracks)
 * @isrcs: (element-type utf8) (nullable): the recording's ISRCs
 * @credits: (element-type AxisMetaMusicCredit) (nullable): the track's own
 *   credit; %NULL when the answer gave none (from the store: when it is the
 *   release's)
 *
 * The unit a file is matched to (stage 1c).
 */
typedef struct
{
	gint64     id;
	gchar     *mbid;
	gint       position;
	gchar     *number;
	gchar     *title;
	gint64     length_ms;
	gchar     *recording_mbid;
	gchar     *recording_title;
	gint64     recording_length_ms;
	GPtrArray *isrcs;
	GPtrArray *credits;
} AxisMetaMusicTrack;

/**
 * AxisMetaMusicMedium:
 * @position: 1 and up
 * @format: (nullable): as MusicBrainz names it ("CD", "Digital Media",
 *   "12\" Vinyl"); %NULL when it does not say
 * @name: (nullable): the medium's own title
 * @track_count: how many tracks it has
 * @data_tracks: it has data tracks (a disc with a video or a program on it)
 * @tracks: (element-type AxisMetaMusicTrack) (nullable): its tracks in order;
 *   %NULL when the answer did not include them
 */
typedef struct
{
	gint       position;
	gchar     *format;
	gchar     *name;
	gint       track_count;
	gboolean   data_tracks;
	GPtrArray *tracks;
} AxisMetaMusicMedium;

/**
 * AxisMetaMusicRelease:
 * @id: the store's id, 0 for an answer not stored yet
 * @mbid: its MusicBrainz id
 * @group_mbid: (nullable): its release group's, when the answer named it
 *   (a look-up of one release)
 * @status: (nullable): "official", "promotion", "bootleg", "pseudo-release",
 *   "withdrawn", "expunged" or "cancelled"
 * @date: (nullable): "YYYY-MM-DD", the first day of @precision
 * @country: (nullable): ISO 3166-1 alpha-2, or MusicBrainz's "XW" (the world)
 *   and "XE" (Europe)
 * @has_front: the Cover Art Archive holds a front image of it
 * @media: (element-type AxisMetaMusicMedium): in order
 * @credits: (element-type AxisMetaMusicCredit) (nullable): its artist credit
 * @gone: from the store: MusicBrainz no longer lists it (the last whole
 *   list of the group's releases did not name it)
 *
 * One release of an album: something one can buy, evidence only.
 */
typedef struct
{
	gint64                 id;
	gchar                 *mbid;
	gchar                 *group_mbid;
	gchar                 *title;
	gchar                 *status;
	gchar                 *date;
	AxisMetaDatePrecision  precision;
	gchar                 *country;
	gchar                 *barcode;
	gchar                 *label;
	gchar                 *catalogue;
	gchar                 *disambiguation;
	gboolean               has_front;
	GPtrArray             *media;
	GPtrArray             *credits;
	gboolean               gone;
} AxisMetaMusicRelease;

/**
 * AxisMetaAlbum:
 * @primary_type: (nullable): "album", "single", "ep", "broadcast" or "other"
 * @secondary_types: (element-type utf8) (nullable): of "compilation",
 *   "soundtrack", "spokenword", "interview", "audiobook", "audio drama",
 *   "live", "remix", "dj-mix", "mixtape/street", "demo" and "field
 *   recording", each once, and "unknown" (once) for any type that Axis does
 *   not know, so that the album is not taken for a plain one of its primary
 *   type; %NULL when the answer did not say
 * @disambiguation: (nullable): what tells it from another of its name
 * @precision: of the title's release_date (its first release)
 * @credits: (element-type AxisMetaMusicCredit) (nullable): its artist
 *   credit; %NULL when the answer did not include it, so that the stored one
 *   is kept
 * @merged_from: (nullable): the id that was asked for, when MusicBrainz
 *   answered with another (the group it was merged into): the stored album
 *   that holds it is this one, and keeps it as another of its ids
 * @reference_release_id: from the store: the reference release
 *   (meta_music_release.id), 0 for none yet
 * @reference_official: from the store: the reference release was chosen
 *   among official releases (%FALSE: the group has none, so all its releases
 *   were candidates, which its page says)
 * @releases_fetched_us: from the store: when its releases were, 0 if never
 * @releases_whole: from the store: that list read every page and left none
 *   out
 *
 * A studio album is the primary type "album" with no secondary type.
 */
typedef struct _AxisMetaAlbum
{
	gchar                 *primary_type;
	GPtrArray             *secondary_types;
	gchar                 *disambiguation;
	AxisMetaDatePrecision  precision;
	GPtrArray             *credits;
	gchar                 *merged_from;
	gint64                 reference_release_id;
	gboolean               reference_official;
	gint64                 releases_fetched_us;
	gboolean               releases_whole;
} AxisMetaAlbum;

/**
 * AxisMetaMusicRecording:
 * @score: a search's score, 0 to 100
 * @credits: (element-type AxisMetaMusicCredit) (nullable)
 * @isrcs: (element-type utf8) (nullable)
 *
 * One recording as a search of recordings gives it (stage 9 takes its
 * releases).
 */
typedef struct
{
	gchar     *mbid;
	gchar     *title;
	gint64     length_ms;
	gchar     *disambiguation;
	gint       score;
	GPtrArray *credits;
	GPtrArray *isrcs;
} AxisMetaMusicRecording;

AxisMetaAlbum *
axis_meta_album_new(void);

void
axis_meta_album_free(AxisMetaAlbum *album);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisMetaAlbum, axis_meta_album_free)

AxisMetaMusicArtist *
axis_meta_music_artist_new(void);

void
axis_meta_music_artist_free(AxisMetaMusicArtist *artist);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisMetaMusicArtist, axis_meta_music_artist_free)

void
axis_meta_music_credit_free(AxisMetaMusicCredit *credit);

/* A new list of credits (frees its entries). */
GPtrArray *
axis_meta_music_credits_new(void);

AxisMetaMusicTrack *
axis_meta_music_track_new(void);

void
axis_meta_music_track_free(AxisMetaMusicTrack *track);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisMetaMusicTrack, axis_meta_music_track_free)

AxisMetaMusicMedium *
axis_meta_music_medium_new(void);

void
axis_meta_music_medium_free(AxisMetaMusicMedium *medium);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisMetaMusicMedium, axis_meta_music_medium_free)

AxisMetaMusicRelease *
axis_meta_music_release_new(void);

void
axis_meta_music_release_free(AxisMetaMusicRelease *release);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisMetaMusicRelease, axis_meta_music_release_free)

AxisMetaMusicRecording *
axis_meta_music_recording_new(void);

void
axis_meta_music_recording_free(AxisMetaMusicRecording *recording);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisMetaMusicRecording, axis_meta_music_recording_free)

/* ── Words MusicBrainz uses ─────────────────────────────────────── */

/* Whether @type is a primary type as stored ("album", ...). */
gboolean
axis_meta_music_primary_valid(const gchar *type);

/* What is stored among an album's secondary types for one that MusicBrainz
 * gives and Axis does not know (its album is among the others). */
#define AXIS_META_MUSIC_SECONDARY_UNKNOWN "unknown"

/* Whether @type is a secondary type as stored ("live", ..., "unknown"). */
gboolean
axis_meta_music_secondary_valid(const gchar *type);

/* Whether @status is a release's status as stored ("official", ...). */
gboolean
axis_meta_music_status_valid(const gchar *status);

/* Whether @type is an artist's type as stored ("person", ...). */
gboolean
axis_meta_music_artist_type_valid(const gchar *type);

/* Whether @isrc is an ISRC: two letters, three letters or digits, seven
 * digits, in upper case. */
gboolean
axis_meta_music_isrc_valid(const gchar *isrc);

/* Whether @format is a medium of film rather than of sound (DVD-Video,
 * Blu-ray, VHS and the like; "DVD-Audio" is sound): a release with one is
 * not one of an album's candidates. */
gboolean
axis_meta_music_format_is_video(const gchar *format);

/* The total of @release's tracks: each medium's count. */
gint
axis_meta_music_release_tracks(const AxisMetaMusicRelease *release);

/* Whether every medium of @release is of sound and none has data tracks. */
gboolean
axis_meta_music_release_audio_only(const AxisMetaMusicRelease *release);

/* ── Checks ─────────────────────────────────────────────────────── */

/* Within its limits: a clean disambiguation, known types each once, and its
 * credit valid (axis_meta_music_credits_check()). */
gboolean
axis_meta_album_check(
	const AxisMetaAlbum  *album,
	gchar               **problem
);

/* At most %AXIS_META_MUSIC_MAX_CREDITS, each with a MusicBrainz id and a
 * clean name; @credits may be %NULL. */
gboolean
axis_meta_music_credits_check(
	const GPtrArray  *credits,
	gchar           **problem
);

/* A MusicBrainz id, a clean name and texts, a known type, a country code. */
gboolean
axis_meta_music_artist_check(
	const AxisMetaMusicArtist  *artist,
	gchar                     **problem
);

/* A MusicBrainz id, a clean title, a known status, a date, a country code,
 * at most %AXIS_META_MUSIC_MAX_MEDIA media numbered each once and at most
 * %AXIS_META_MUSIC_MAX_TRACKS tracks in all, each with its id and its
 * recording's, a clean title and a length below a day. */
gboolean
axis_meta_music_release_check(
	const AxisMetaMusicRelease  *release,
	gchar                      **problem
);

/* ── The reference release ──────────────────────────────────────── */

/**
 * axis_meta_music_reference:
 * @releases: (element-type AxisMetaMusicRelease): an album's releases, those
 *   no longer listed (@gone) left out of the choice
 * @region: (nullable): the installation's region (core/axis-region.h)
 * @official: (out) (optional): the release chosen is an official one
 *   (%FALSE: the album has no official release, so every release was a
 *   candidate)
 *
 * The album's reference release, by the rules of design.md section 2
 * (question 1): among the official releases whose every medium is of sound
 * and has no data tracks, the earliest dated (a date of a month or a year
 * counts from its first day; an undated release after every dated one), then
 * the one with the fewest tracks (so that a deluxe edition's bonus tracks do
 * not count), then one all on Digital Media before one on CD before any
 * other, then one of @region's country, then the lowest id.  An album with
 * no such release takes, in this order, its releases of sound of any status,
 * then its official releases, then all of them.  This is the one place the
 * rule is written.
 *
 * Returns: the index of the reference release in @releases, -1 when there
 *   is none
 */
gint
axis_meta_music_reference(
	const GPtrArray *releases,
	const gchar     *region,
	gboolean        *official
);

/**
 * axis_meta_music_counted_release:
 * @chosen: the release a person chose for the album, 0 for none
 * @matched: the release its files were matched to, 0 for none
 * @reference: its reference release, 0 for none
 *
 * The release an album's songs are counted against (design.md section 1,
 * "Wanted", without monitoring): the one a person chose, else the one its
 * files were matched to, else the reference release.  This is the one place
 * the rule is written.
 *
 * Returns: that release's store id, 0 for none
 */
gint64
axis_meta_music_counted_release(
	gint64 chosen,
	gint64 matched,
	gint64 reference
);

/* ── Search words ───────────────────────────────────────────────── */

/**
 * axis_meta_music_query_words:
 * @text: (nullable): what a person typed
 * @max_bytes: the most bytes the result may have
 *
 * @text cleaned (axis_meta_clean_text()), with a backslash before each
 * character MusicBrainz's search syntax gives a meaning
 * (+ - & | ! ( ) { } [ ] ^ " ~ * ? : \ /), cut at a character's boundary so
 * that the whole is at most @max_bytes (never between a backslash and what
 * it escapes): words that can only change what a search finds, to be put
 * between double quotes.
 *
 * Returns: (transfer full) (nullable): the words, %NULL when none are left
 */
gchar *
axis_meta_music_query_words(
	const gchar *text,
	gsize        max_bytes
);

/**
 * axis_meta_music_split_query:
 * @text: what a person typed in the box that finds artists and albums
 * @artist: (out) (transfer full) (nullable): the artist's words, %NULL when
 *   there is no " - "
 * @album: (out) (transfer full): the album's words, or the whole
 *
 * "Bo Sample - Copperfen Nights" is an artist and an album; anything
 * without " - " is one search of both artists and albums.
 */
void
axis_meta_music_split_query(
	const gchar  *text,
	gchar       **artist,
	gchar       **album
);

/* The credit as one line, as MusicBrainz writes it: each name as credited
 * with its joining phrase ("Bo Sample & The Placeholders"); %NULL for none. */
gchar *
axis_meta_music_credit_line(const GPtrArray *credits);

/* An album's kind in a line, from its types: a secondary type says more
 * than the primary one ("Live album" before "Album"): "Album", "EP",
 * "Single", "Live album", "Compilation", "Soundtrack", "Remixes", "Demo" or
 * "Other".  Static. */
const gchar *
axis_meta_music_type_words(
	const gchar     *primary,
	const GPtrArray *secondary
);

G_END_DECLS

#endif /* AXIS_META_MUSIC_H */
