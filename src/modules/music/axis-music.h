/*
 * axis-music.h - the Music module: the albums Axis looks after, with
 * details from MusicBrainz and covers from the Cover Art Archive
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 1a.)  An album is one MusicBrainz release group,
 * managed at most once (music_album).  Its releases are evidence only: the
 * one its songs are counted against is the release a person chose, else the
 * one its files were matched to, else the reference release
 * (axis_meta_music_counted_release()).  Each album has one switch, "Get the
 * missing songs" (get_missing), and nothing is monitored.  An artist's
 * albums are added from a list the person reviews; adding them makes Axis
 * add no later album of the artist.
 *
 * The module is off until an administrator switches it on.  While it is
 * off, the metadata layer asks MusicBrainz nothing (the kind album is
 * switched off), its pages answer 404, and what it manages stays.  Stage 1a
 * finds and adds albums; nothing is searched for, downloaded or imported
 * until stages 1b and 1c.
 */

#ifndef AXIS_MUSIC_H
#define AXIS_MUSIC_H

#include <glib.h>

#include "core/axis-module.h"
#include "core/axis-settings.h"
#include "db/axis-db-pool.h"
#include "meta/axis-meta.h"
#include "meta/axis-meta-music.h"
#include "meta/axis-meta-musicbrainz.h"
#include "storage/axis-storage.h"

G_BEGIN_DECLS

#define AXIS_MUSIC_MODULE_ID              "music"

/* The address or web page MusicBrainz is told to reach the person who runs
 * this Axis by (meta/axis-meta-musicbrainz.h). */
#define AXIS_MUSIC_SETTING_CONTACT        AXIS_META_MUSICBRAINZ_CONTACT_SETTING
/* How albums are named in a Music folder (AxisMusicNaming). */
#define AXIS_MUSIC_SETTING_NAMING         "music.naming"
/* The format profile an album takes when none is chosen (its id; 0: the
 * first built-in one). */
#define AXIS_MUSIC_SETTING_DEFAULT_PROFILE "music.default_profile"

/* How long a page waits for MusicBrainz. */
#define AXIS_MUSIC_META_WAIT_MS           4000

/* The job that fetches an album's releases in the background, after it is
 * added (or when an administrator's visit finds them never fetched): on the
 * metadata layer's queue, asking MusicBrainz in its background lane.  Its
 * de-duplication key is the prefix and the album's title id, so that an
 * album has at most one queued or running.  Its payload is {"title": id}. */
#define AXIS_MUSIC_RELEASES_KIND          "music.releases"
#define AXIS_MUSIC_RELEASES_KEY_PREFIX    AXIS_MUSIC_RELEASES_KIND ":"
#define AXIS_MUSIC_RELEASES_ATTEMPTS      3

/* How long a failed ask of MusicBrainz, for an album's releases or for an
 * artist's albums, is remembered: an administrator's visit does not ask
 * again before then, but Try again on the page does. */
#define AXIS_MUSIC_RETRY_WAIT_S           (5 * 60)

#define AXIS_MUSIC_ERROR (axis_music_error_quark())

typedef enum
{
	AXIS_MUSIC_ERROR_NOT_FOUND,
	AXIS_MUSIC_ERROR_EXISTS,
	AXIS_MUSIC_ERROR_INVALID
} AxisMusicError;

GQuark
axis_music_error_quark(void);

typedef struct _AxisMusic AxisMusic;

/* ── Naming ─────────────────────────────────────────────────────── */

/**
 * AxisMusicNaming:
 *
 * The built-in ways an album is named in a Music folder, the first the
 * default.  Changing the choice renames nothing already filed.
 */
typedef enum
{
	AXIS_MUSIC_NAMING_ALBUM_YEAR,		/* Artist/Album (Year)/NN - Title */
	AXIS_MUSIC_NAMING_ARTIST_YEAR_ALBUM,	/* Artist/Artist -Year- Album/NN - Title */
	AXIS_MUSIC_NAMING_YEAR_ALBUM,		/* Artist/Year - Album/NN - Title */
	AXIS_MUSIC_NAMING_ALBUM			/* Artist/Album/NN - Title */
} AxisMusicNaming;

#define AXIS_MUSIC_N_NAMINGS 4

/* "album-year", "artist-year-album", "year-album", "album": the setting's
 * values, stable. */
const gchar *
axis_music_naming_value(AxisMusicNaming naming);

/* "Artist/Album (Year)/NN - Title" and the others. */
const gchar *
axis_music_naming_label(AxisMusicNaming naming);

/* The choice written out for a made-up album, as the settings page shows
 * it ("Bo Sample/Copperfen Nights (2019)/03 - Example Light.flac"). */
const gchar *
axis_music_naming_example(AxisMusicNaming naming);

/* The choice the setting holds (the first for anything else). */
AxisMusicNaming
axis_music_naming_get(AxisMusic *self);

/* ── States ─────────────────────────────────────────────────────── */

/**
 * AxisAlbumState:
 *
 * The states of design.md section 1, worked out from the facts and never
 * stored.  Stage 1a, without searches or files, has Not out yet, Wanted,
 * Needs attention (the chosen release is no longer listed) and Not wanted;
 * the others come with stages 1b and 1c.
 */
typedef enum
{
	AXIS_ALBUM_NOT_OUT_YET,
	AXIS_ALBUM_WANTED,
	AXIS_ALBUM_SEARCHING,
	AXIS_ALBUM_DOWNLOADING,
	AXIS_ALBUM_TO_IMPORT,
	AXIS_ALBUM_WAITING,
	AXIS_ALBUM_IN_LIBRARY,
	AXIS_ALBUM_PARTLY,
	AXIS_ALBUM_ATTENTION,
	AXIS_ALBUM_NOT_WANTED
} AxisAlbumState;

#define AXIS_ALBUM_N_STATES 10

/* "not_out_yet", "wanted", "searching", "downloading", "to_import",
 * "waiting", "in_library", "partly", "attention", "not_wanted": stable
 * (addresses, classes). */
const gchar *
axis_album_state_name(AxisAlbumState state);

gboolean
axis_album_state_from_name(
	const gchar    *name,
	AxisAlbumState *state
);

/* "Not out yet", "Wanted", "Searching", "Downloading", "To import",
 * "Waiting for you", "In library", "Partly in library", "Needs attention",
 * "Not wanted". */
const gchar *
axis_album_state_label(AxisAlbumState state);

/**
 * AxisAlbumFacts:
 * @id: the album's id (music_album)
 * @title_id: its release group in the metadata layer
 * @artist: (nullable): its artist credit as one line
 * @artist_id: (nullable): the store id of its first credited artist, 0 for
 *   none
 * @release_date: (nullable): its first release, YYYY-MM-DD, the first day of
 *   what @precision says
 * @future: @release_date is after today
 * @primary_type: (nullable): "album", "ep", "single", ...
 * @mbid: (nullable): its MusicBrainz id
 * @get_missing: its switch
 * @chosen_release_id: the release a person chose, 0 for none
 * @chosen_gone: MusicBrainz no longer lists that release as this album's
 *   (it is gone, or @chosen_elsewhere)
 * @chosen_elsewhere: that release is another album's now (MusicBrainz moved
 *   it): the songs are not counted against it
 * @matched_release_id: the release its files were matched to, 0 for none
 *   (and for one that is another album's now)
 * @reference_release_id: its reference release, 0 for none yet
 * @releases_fetched: its releases were fetched from MusicBrainz at least
 *   once (none may be listed)
 * @tracks: the counted release's tracks, 0 when no release is known
 * @songs: its songs in the library (stage 1c; 0 until then)
 * @added_how: "by_hand", "artist_list", "follow", "request" or "song"
 *
 * What an album's state and pages are worked out from.
 */
typedef struct
{
	gint64                 id;
	gint64                 title_id;
	gchar                 *title;
	gchar                 *artist;
	gint64                 artist_id;
	gint                   year;
	gchar                 *release_date;
	AxisMetaDatePrecision  precision;
	gboolean               future;
	gchar                 *primary_type;
	gchar                 *mbid;
	gchar                 *provider;
	gchar                 *poster_ref;
	gboolean               get_missing;
	gint64                 profile_id;
	gchar                 *profile;
	gint64                 root_id;
	gchar                 *root;
	gint64                 chosen_release_id;
	gboolean               chosen_gone;
	gboolean               chosen_elsewhere;
	gint64                 matched_release_id;
	gint64                 reference_release_id;
	gboolean               releases_fetched;
	gint                   tracks;
	gint                   songs;
	gchar                 *added_how;
	gchar                 *added_by;
	gint64                 added_us;
} AxisAlbumFacts;

void
axis_album_facts_free(AxisAlbumFacts *facts);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisAlbumFacts, axis_album_facts_free)

/* The album's state, and why in words (*@reason, nullable; free it). */
AxisAlbumState
axis_album_derive(
	const AxisAlbumFacts  *facts,
	gchar                **reason
);

/* The release the album's songs are counted against (store id, 0 for none). */
gint64
axis_album_counted_release(const AxisAlbumFacts *facts);

/* The words of the album's switch, as a button: "Stop looking" while it is
 * on; "Get the missing songs" when it has songs, "Get this album" when it
 * has none. */
const gchar *
axis_album_switch_label(const AxisAlbumFacts *facts);

/* ── An artist's list ───────────────────────────────────────────── */

/**
 * AxisMusicGroup:
 *
 * The groups of an artist's page, in their order: by the release group's
 * primary type, then its first secondary type.
 */
typedef enum
{
	AXIS_MUSIC_GROUP_ALBUMS,
	AXIS_MUSIC_GROUP_EPS,
	AXIS_MUSIC_GROUP_SINGLES,
	AXIS_MUSIC_GROUP_LIVE,
	AXIS_MUSIC_GROUP_COMPILATIONS,
	AXIS_MUSIC_GROUP_SOUNDTRACKS,
	AXIS_MUSIC_GROUP_REMIXES,
	AXIS_MUSIC_GROUP_DEMOS,
	AXIS_MUSIC_GROUP_OTHER
} AxisMusicGroup;

#define AXIS_MUSIC_N_GROUPS 9

/* The group of an album of @primary_type (nullable) and @secondary_types
 * (nullable, element-type utf8). */
AxisMusicGroup
axis_music_group_of(
	const gchar     *primary_type,
	const GPtrArray *secondary_types
);

/* "Albums", "EPs", "Singles", "Live", "Compilations", "Soundtracks",
 * "Remixes and DJ-mixes", "Demos", "Other". */
const gchar *
axis_music_group_label(AxisMusicGroup group);

/* Whether the albums of @group are ticked on an artist's page until a
 * person changes it: the studio albums and the EPs (question 2).  This is
 * the one place the rule is written. */
gboolean
axis_music_group_ticked(AxisMusicGroup group);

/* Why an album of @group is not ticked, in a few words ("a single"). */
const gchar *
axis_music_group_unticked_why(AxisMusicGroup group);

/* ── Lifetime ───────────────────────────────────────────────────── */

AxisMusic *
axis_music_new(
	AxisDbPool   *pool,
	AxisSettings *settings,
	AxisMeta     *meta,
	AxisStorage  *storage
);

AxisMusic *
axis_music_ref(AxisMusic *self);

void
axis_music_unref(AxisMusic *self);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisMusic, axis_music_unref)

/* Cancels what the pages ask MusicBrainz (an artist's list, a search), then
 * waits for the pages' work in flight (main loop). */
void
axis_music_stop(AxisMusic *self);

/* What the pages' asks of MusicBrainz are cancelled by (axis_music_stop()). */
GCancellable *
axis_music_get_cancellable(AxisMusic *self);

const AxisModuleInfo *
axis_music_get_module(void);

/* The provider of music (MusicBrainz), %NULL when none is registered. */
const AxisMetaProviderInfo *
axis_music_provider(AxisMusic *self);

/* ── Format profiles and folders ────────────────────────────────── */

typedef struct
{
	gint64     id;
	gchar     *name;
	GPtrArray *formats;	/* utf8, in order */
	GPtrArray *kept_as;	/* utf8: what each format is kept as ("fetched") */
	guint      preferred;	/* the leading formats preferred */
	gint       wait_days;
	gboolean   unstated_ok;
	GPtrArray *refused_words;	/* utf8 */
	gboolean   built_in;
} AxisMusicProfile;

void
axis_music_profile_free(AxisMusicProfile *profile);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisMusicProfile, axis_music_profile_free)

/* The format profiles, the built-in ones first. */
gboolean
axis_music_profiles(
	AxisMusic   *self,
	GPtrArray  **profiles,
	GError     **error
);

/* The format profile @id (its formats, the words it refuses and its wait),
 * or *@profile %NULL for none. */
gboolean
axis_music_profile_get(
	AxisMusic         *self,
	gint64             id,
	AxisMusicProfile **profile,
	GError           **error
);

/**
 * axis_music_profile_change:
 * @wait_days: the days to wait for a preferred format, 0 to 365; -1 keeps it
 * @words: (element-type utf8): the words it refuses, as
 *   axis_music_refused_words_read() gives them
 * @found: (out): whether there is a profile @id
 *
 * What an administrator may change of a format profile, built in or not:
 * its wait and the words it refuses.  What it accepts and in what order
 * stay.  The releases already chosen stay chosen: the next search decides
 * by the new rules.
 */
gboolean
axis_music_profile_change(
	AxisMusic        *self,
	gint64            id,
	gint              wait_days,
	const GPtrArray  *words,
	gboolean         *found,
	GError          **error
);

/* The default profile's id: music.default_profile when it names one, else
 * the first built-in one. */
gint64
axis_music_default_profile(
	AxisMusic  *self,
	GError    **error
);

typedef struct
{
	gint64  id;
	gchar  *label;	/* "music, on Disk one" */
} AxisMusicFolder;

void
axis_music_folder_free(AxisMusicFolder *folder);

/* The library folders for Music that Axis keeps. */
gboolean
axis_music_folders(
	AxisMusic   *self,
	GPtrArray  **folders,
	GError     **error
);

/* ── Adding, changing, removing ─────────────────────────────────── */

/**
 * AxisMusicAdd:
 * @title_id: the album (a stored title of the kind album)
 * @profile_id: its format profile, 0 for the default one
 * @root_id: its Music folder, 0 for none yet
 * @how: "by_hand" (%NULL), "artist_list", "request"
 */
typedef struct
{
	gint64       title_id;
	gint64       profile_id;
	gint64       root_id;
	const gchar *how;
} AxisMusicAdd;

/* Adds the album, with the switch on, in one transaction; refused with
 * %AXIS_MUSIC_ERROR_EXISTS (and *@album_id the one managed) when Axis
 * manages it already.  Its releases, when they were never fetched, are
 * fetched afterwards by a job (%AXIS_MUSIC_RELEASES_KIND) queued in the same
 * transaction: nothing here asks MusicBrainz.  Blocks. */
gboolean
axis_music_add(
	AxisMusic           *self,
	const AxisMusicAdd  *add,
	const gchar         *user,
	gint64              *album_id,
	GError             **error
);

/* Adds each album of @title_ids (element-type gint64) that Axis does not
 * manage, as from the list of the stored artist @artist_id, in one
 * transaction; *@added how many were.  Refused with
 * %AXIS_MUSIC_ERROR_INVALID, adding none, when one of them is not an album
 * whose credit names that artist.  Their releases are fetched afterwards, as
 * axis_music_add() says.  Blocks. */
gboolean
axis_music_add_many(
	AxisMusic     *self,
	gint64         artist_id,
	const GArray  *title_ids,
	gint64         profile_id,
	gint64         root_id,
	const gchar   *user,
	guint         *added,
	GError       **error
);

/* ── An album's releases, in the background ─────────────────────── */

/* Queues the job that fetches the releases of the stored album @title_id
 * (one queued or running at most), and forgets a failure remembered of it.
 * Blocks. */
gboolean
axis_music_queue_releases(
	AxisMusic  *self,
	gint64      title_id,
	GError    **error
);

/* Whether that job is queued or running for @title_id.  Blocks. */
gboolean
axis_music_releases_pending(
	AxisMusic  *self,
	gint64      title_id,
	gboolean   *pending,
	GError    **error
);

/* The job's work: the releases of the album @title_id fetched in the
 * background lane, unless they were fetched since it was queued or the
 * album is not in Music any more.  A failure that is MusicBrainz's is
 * remembered (axis_music_recent_failure()).  Blocks. */
gboolean
axis_music_fetch_releases(
	AxisMusic     *self,
	gint64         title_id,
	GCancellable  *cancellable,
	GError       **error
);

/* What failed to be fetched: an album's releases, or an artist's list. */
typedef enum
{
	AXIS_MUSIC_FAILED_RELEASES,
	AXIS_MUSIC_FAILED_ARTIST
} AxisMusicFailed;

/* Remembers that asking MusicBrainz for @what of @id (a title id, or a
 * stored artist's id) failed now, with @why (shown on the page). */
void
axis_music_remember_failure(
	AxisMusic       *self,
	AxisMusicFailed  what,
	gint64           id,
	const gchar     *why
);

void
axis_music_forget_failure(
	AxisMusic       *self,
	AxisMusicFailed  what,
	gint64           id
);

/* Whether such a failure is remembered of @id and less than
 * %AXIS_MUSIC_RETRY_WAIT_S old: when it was (*@at_us, real time), when the
 * wait ends (*@until_us, real time) and why (*@why, free it). */
gboolean
axis_music_recent_failure(
	AxisMusic        *self,
	AxisMusicFailed   what,
	gint64            id,
	gint64           *at_us,
	gint64           *until_us,
	gchar           **why
);

/* For tests: how long a failure is remembered, in milliseconds (0: the
 * default). */
void
axis_music_set_retry_wait_ms(
	AxisMusic *self,
	guint      ms
);

/* Its format profile and folder (0: none yet). */
gboolean
axis_music_edit(
	AxisMusic    *self,
	gint64        album_id,
	gint64        profile_id,
	gint64        root_id,
	const gchar  *user,
	GError      **error
);

/* Its switch: on gets what it lacks, off is "Stop looking". */
gboolean
axis_music_set_switch(
	AxisMusic    *self,
	gint64        album_id,
	gboolean      on,
	const gchar  *user,
	GError      **error
);

/* The release a person chose (a release of the album that MusicBrainz still
 * lists), or none (0): its songs are counted against the reference release
 * then. */
gboolean
axis_music_choose_release(
	AxisMusic    *self,
	gint64        album_id,
	gint64        release_id,
	const gchar  *user,
	GError      **error
);

/* Stops managing it: its details stay known, and its history keeps its
 * name. */
gboolean
axis_music_remove(
	AxisMusic    *self,
	gint64        album_id,
	const gchar  *user,
	GError      **error
);

/* ── Reading ────────────────────────────────────────────────────── */

/* Every album Axis manages (AxisAlbumFacts), by title; with @name, those
 * whose title or artist holds it. */
gboolean
axis_music_list(
	AxisMusic    *self,
	const gchar  *name,
	GPtrArray   **albums,
	GError      **error
);

/* One album, %NULL in *@facts when there is none. */
gboolean
axis_music_get(
	AxisMusic       *self,
	gint64           album_id,
	AxisAlbumFacts **facts,
	GError         **error
);

/* The albums Axis manages among the titles @title_ids: title id (gint64 *)
 * -> AxisAlbumFacts. */
gboolean
axis_music_find_titles(
	AxisMusic    *self,
	const GArray *title_ids,
	GHashTable  **albums,
	GError      **error
);

/* Counts of the albums in each state (as axis_album_derive() decides). */
gboolean
axis_music_count(
	AxisMusic  *self,
	guint       counts[AXIS_ALBUM_N_STATES],
	GError    **error
);

typedef struct
{
	gint64  id;		/* music_artist, 0 while it has no row yet */
	gint64  artist_id;	/* meta_music_artist */
	gchar  *name;
	gchar  *disambiguation;
	guint   albums;
	gint64  added_us;
} AxisMusicArtistRow;

void
axis_music_artist_row_free(AxisMusicArtistRow *row);

/* The artists that have albums in Axis, by name, as the albums' credits
 * are now: none with no album, and the first credited of an album even
 * before its row is made (a refresh moved the credit to it).  Adding and
 * removing albums keeps the rows in step. */
gboolean
axis_music_artists(
	AxisMusic   *self,
	GPtrArray  **artists,
	GError     **error
);

typedef struct
{
	gint64  id;
	gint64  album_id;	/* 0: removed since */
	gchar  *label;
	gchar  *kind;
	gchar  *text;
	gchar  *by_user;
	gint64  at_us;
} AxisMusicEvent;

void
axis_music_event_free(AxisMusicEvent *event);

/* The history, newest first: of one album (@album_id) or of all (0), before
 * the event @before (0: from the newest), at most @limit. */
gboolean
axis_music_history(
	AxisMusic   *self,
	gint64       album_id,
	gint64       before,
	guint        limit,
	GPtrArray  **events,
	GError     **error
);

G_END_DECLS

#endif /* AXIS_MUSIC_H */
