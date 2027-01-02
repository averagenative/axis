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
 * finds and adds albums.  Stage 1b searches the indexers for a wanted album
 * (axis-music-search.c: a format profile's decision and the rules of names
 * of design.md section 5), on a schedule that searches a few albums at a
 * time (music.searches_per_run every 15 minutes, each album again no sooner
 * than its floor, which doubles while nothing acceptable is found), and
 * grabs the release chosen through the download clients.  Nothing is
 * imported until stage 1c: a finished download stays where its client put
 * it, and the album is To import.  An album that has its songs is never
 * searched for by itself: Axis replaces nothing.
 */

#ifndef AXIS_MUSIC_H
#define AXIS_MUSIC_H

#include <glib.h>

#include "acquire/axis-acquire.h"
#include "core/axis-module.h"
#include "core/axis-settings.h"
#include "db/axis-db-pool.h"
#include "download/axis-download.h"
#include "import/axis-import.h"
#include "indexer/axis-indexer.h"
#include "meta/axis-meta-list.h"
#include "meta/axis-meta.h"
#include "meta/axis-meta-music.h"
#include "meta/axis-meta-musicbrainz.h"
#include "modules/music/axis-music-tag.h"
#include "probe/axis-probe.h"
#include "storage/axis-storage.h"
#include "web/axis-web-preview.h"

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

/* The searches (stage 1b), as the books' are: how many albums the scheduler
 * searches each run, the floor between two searches of one album and where
 * its doubling stops, when a stalled download is given up, the order of the
 * kinds of source, and the Usenet provider's retention. */
#define AXIS_MUSIC_SETTING_PER_RUN        "music.searches_per_run"
#define AXIS_MUSIC_SETTING_FLOOR          "music.search_floor"
#define AXIS_MUSIC_SETTING_FLOOR_MAX      "music.search_floor_max"
#define AXIS_MUSIC_SETTING_GIVE_UP        "music.give_up_after"
#define AXIS_MUSIC_SETTING_PROTOCOL       "music.protocol"
#define AXIS_MUSIC_SETTING_RETENTION      "music.usenet_retention"
/* Following an artist (stage 5): the share of MusicBrainz's requests in an
 * hour that the refresh of follows may use, in percent. */
#define AXIS_MUSIC_SETTING_PROVIDER_SHARE "music.provider_share"

/* (Stage 1c.)  Whether an import writes the tags of the songs it files
 * (design.md section 8): on by default. */
#define AXIS_MUSIC_SETTING_TAGS_AT_IMPORT "music.tags_at_import"

/* (Stage 6, design.md section 13.)  Fix tags: whether Axis may write the
 * tags of files that are already in a library, and rename them, through a
 * plan a person confirmed (off by default, and switched on only on its own
 * page, which says what it permits); the groups of fields kept in every
 * album; the share of a disk's free room that a run's originals may take, in
 * percent; and the first album whose tags a person said look right
 * ("<album's id> <seconds since 1970> <user>", empty until then). */
#define AXIS_MUSIC_SETTING_FIX_TAGS            "music.fix_tags"
#define AXIS_MUSIC_SETTING_FIX_TAGS_KEEP       "music.fix_tags_keep"
#define AXIS_MUSIC_SETTING_FIX_TAGS_ROOM_SHARE "music.fix_tags_room_share"
#define AXIS_MUSIC_SETTING_FIX_TAGS_TRIED      "music.fix_tags_tried"
/* Whether Axis may rename files and folders of albums on disk, through a plan
 * that a person confirmed (stage 8, design.md section 13).  Off by default. */
#define AXIS_MUSIC_SETTING_RENAME_ALBUMS       "music.rename_albums"
/* (Stage 8, design.md section 15.)  Soulseek, through slskd
 * (axis-music-soulseek.h): whether a person's search may ask it, and whether
 * the schedule's may (both off by default), and the most searches in an hour
 * and in a day, and folders in a day, of which the schedule has half. */
#define AXIS_MUSIC_SETTING_SOULSEEK            "music.soulseek"
#define AXIS_MUSIC_SETTING_SOULSEEK_SCHEDULE   "music.soulseek_schedule"
#define AXIS_MUSIC_SETTING_SOULSEEK_HOUR       "music.soulseek_searches_hour"
#define AXIS_MUSIC_SETTING_SOULSEEK_DAY        "music.soulseek_searches_day"
#define AXIS_MUSIC_SETTING_SOULSEEK_FETCHES    "music.soulseek_fetches_day"
#define AXIS_MUSIC_SETTING_SOULSEEK_QUEUE      "music.soulseek_queue_minutes"
#define AXIS_MUSIC_SETTING_SOULSEEK_RETRY      "music.soulseek_retry_days"

/* (Stage 8, design.md section 13, "Names and folders".)  Rename albums: whether
 * Axis may rename the files and folders of albums that are already in a
 * library, through a plan a person confirmed (off by default, and switched on
 * only on its own page). */

/* An album's search: on the acquisition layer's queue, beside the films',
 * the series' and the books'.  Its de-duplication key is the prefix and the
 * album's id (":list" after it for a manual search).  Its payload is
 * {"album": id, "cause": ..., "user": ...}. */
#define AXIS_MUSIC_SEARCH_KIND            "music.search"
#define AXIS_MUSIC_SEARCH_KEY_PREFIX      AXIS_MUSIC_SEARCH_KIND ":"
/* The refresh of followed artists (stage 5): every hour, it reads the follows
 * that are due, a day's share of them at each run. */
#define AXIS_MUSIC_REFRESH_FOLLOWS_KIND     "music.refresh_follows"
#define AXIS_MUSIC_REFRESH_FOLLOWS_SCHEDULE "music.refresh_follows"
#define AXIS_MUSIC_REFRESH_FOLLOWS_INTERVAL_S 3600
/* The longest a run reads follows; those left are read by the next run. */
#define AXIS_MUSIC_REFRESH_RUN_BUDGET_S     120
/* How often a follow is read again, and after a failure. */
#define AXIS_MUSIC_FOLLOW_READ_EVERY_S      (24 * 3600)
#define AXIS_MUSIC_FOLLOW_RETRY_AFTER_S     (6 * 3600)
/* Reads of one follow that fail in a row before it is a notice. */
#define AXIS_MUSIC_FOLLOW_NOTICE_AFTER      3
/* Different follows whose reads fail in a row, with MusicBrainz not
 * answering, before a run takes it as MusicBrainz's failure: it stops, and
 * those failures count against none of them. */
#define AXIS_MUSIC_FOLLOW_PROVIDER_DOWN_AFTER 2
/* MusicBrainz's requests in an hour at Axis's pace (2,880, one every 1.25
 * seconds).  The share is a part of this (music.provider_share, half by
 * default). */
#define AXIS_MUSIC_PROVIDER_HOUR            AXIS_META_MUSICBRAINZ_HOUR
/* After the grab: failures, stalls and completions (every minute). */
#define AXIS_MUSIC_FOLLOW_KIND            "music.follow"
#define AXIS_MUSIC_FOLLOW_SCHEDULE        "music.follow"
#define AXIS_MUSIC_FOLLOW_INTERVAL_S      60
/* The scheduler of automatic searches (every 15 minutes). */
#define AXIS_MUSIC_SCHEDULE_KIND          "music.schedule"
#define AXIS_MUSIC_SCHEDULE_SCHEDULE      "music.schedule"
#define AXIS_MUSIC_SCHEDULE_INTERVAL_S    900
/* Automatic searches in a row without an acceptable release after which an
 * album needs attention and is searched once a week. */
#define AXIS_MUSIC_SEARCHES_BEFORE_ATTENTION 20

/* How long an artist's page waits for the artist's list from MusicBrainz
 * before it says that Axis is still asking, and asks for the outcome by
 * itself every two seconds; and how long Add music is held for its answers
 * when it is read without script (else it is not held at all).  The look-up
 * goes on: one request of it can take 44 seconds (its turn 4, the connection
 * 30, the answer 10; axis-meta-musicbrainz.c, get()). */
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
	AXIS_MUSIC_ERROR_INVALID,
	/* A grab (stage 1b): refused by a rule or the blocklist, another in
	 * flight, nothing to send it with, its search expired, or it failed. */
	AXIS_MUSIC_ERROR_REFUSED,
	AXIS_MUSIC_ERROR_IN_FLIGHT,
	AXIS_MUSIC_ERROR_UNUSABLE,
	AXIS_MUSIC_ERROR_EXPIRED,
	AXIS_MUSIC_ERROR_FAILED,
	/* A choice of a release that wants a yes first (axis_music_choose_release_asked()). */
	AXIS_MUSIC_ERROR_ASK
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
 * stored.  Stage 1b adds Searching, Downloading, To import (the download
 * finished; it stays at its client until stage 1c imports) and Needs
 * attention for an album searched %AXIS_MUSIC_SEARCHES_BEFORE_ATTENTION
 * times in a row without an acceptable release, or without a Music folder;
 * Waiting for you, In library and Partly in library come with stage 1c.
 */
typedef enum
{
	AXIS_ALBUM_NOT_OUT_YET,
	AXIS_ALBUM_WANTED,
	AXIS_ALBUM_SEARCHING,
	AXIS_ALBUM_QUEUED,
	AXIS_ALBUM_DOWNLOADING,
	AXIS_ALBUM_TO_IMPORT,
	AXIS_ALBUM_WAITING,
	AXIS_ALBUM_IN_LIBRARY,
	AXIS_ALBUM_PARTLY,
	AXIS_ALBUM_ATTENTION,
	AXIS_ALBUM_NOT_WANTED
} AxisAlbumState;

#define AXIS_ALBUM_N_STATES 11

/* "not_out_yet", "wanted", "searching", "queued", "downloading", "to_import",
 * "waiting", "in_library", "partly", "attention", "not_wanted": stable
 * (addresses, classes). */
const gchar *
axis_album_state_name(AxisAlbumState state);

gboolean
axis_album_state_from_name(
	const gchar    *name,
	AxisAlbumState *state
);

/* "Not out yet", "Wanted", "Searching", "Waiting to download", "Downloading", "To import",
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
 * @songs: its songs in the library: the counted release's tracks whose
 *   recording has a present file of the album (stage 1c)
 * @added_how: "by_hand", "artist_list", "follow", "request" or "song"
 * @searching: its search (Search now or an automatic one) is queued or
 *   running
 * @grab_id: its open grab, 0 for none
 * @grab_completed: that grab's download finished
 * @grab_release: (nullable): that grab's release name, as its indexer gave
 *   it (hostile text: escaped where it is shown)
 * @grab_queued: that grab is of a folder on Soulseek that is not at slskd
 *   yet; @grab_waits: (nullable) what it waits for, a word of the source's own,
 *   and @grab_next_us until when, 0 for no such time
 * @import_id, @import_state, @import_reason, @import_text: (nullable) the
 *   latest import of that grab's download once it finished (0 and %NULL
 *   for none): a blocked one is the album's hold, Waiting for you
 * @import_filed: an import of that download gave the library a file: its
 *   release is not refused for it, nor its download deleted
 * @searches_unfound: automatic searches in a row without an acceptable
 *   release
 * @last_search_us, @next_search_us: the schedule's, 0 for none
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
	gboolean               searching;
	gint64                 grab_id;
	gboolean               grab_completed;
	gchar                 *grab_release;
	gboolean               grab_queued;
	gchar                 *grab_waits;
	gint64                 grab_next_us;
	gint                   searches_unfound;
	gint64                 last_search_us;
	gint64                 next_search_us;
	gint64                 import_id;
	gchar                 *import_state;
	gchar                 *import_reason;
	gchar                 *import_text;
	gboolean               import_filed;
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

/* What the albums of @group are, plural, in running words ("live albums"). */
const gchar *
axis_music_group_plural(AxisMusicGroup group);

/* ── Lifetime ───────────────────────────────────────────────────── */

/* @indexers and @downloads (nullable both): without either, nothing is
 * searched for (the pages say so). */
AxisMusic *
axis_music_new(
	AxisDbPool    *pool,
	AxisSettings  *settings,
	AxisMeta      *meta,
	AxisIndexers  *indexers,
	AxisDownloads *downloads,
	AxisStorage   *storage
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

/* (Stage 1c.)  The import module: the Music module becomes the owner of
 * the imports of music (axis-music-import.c), and its follow-up opens an
 * import for each completed download.  Not owned. */
void
axis_music_set_import(
	AxisMusic  *self,
	AxisImport *import
);

/* Whether imports write the tags of the songs they file (the setting). */
gboolean
axis_music_tags_at_import(AxisMusic *self);

/* ── Fix tags (stage 6, axis-music-fix.c) ───────────────────────── */

/**
 * AxisMusicFixGroup:
 *
 * The groups of fields that a person may keep as they are, for an album
 * (music_album.tags_keep) or for every album (the setting): some fields are
 * right only together.  Each field Axis owns is in one of them.
 */
typedef enum
{
	AXIS_MUSIC_FIX_GROUP_TITLE = 0,
	AXIS_MUSIC_FIX_GROUP_ARTIST,
	AXIS_MUSIC_FIX_GROUP_ALBUM_ARTIST,
	AXIS_MUSIC_FIX_GROUP_ALBUM,
	AXIS_MUSIC_FIX_GROUP_TRACK,
	AXIS_MUSIC_FIX_GROUP_DISC,
	AXIS_MUSIC_FIX_GROUP_DATE,
	AXIS_MUSIC_FIX_GROUP_ORIGINAL_DATE,
	AXIS_MUSIC_FIX_GROUP_RELEASE,
	AXIS_MUSIC_FIX_GROUP_COMPILATION,
	AXIS_MUSIC_FIX_N_GROUPS
} AxisMusicFixGroup;

/* The group's name as it is stored ("album_artist"), its label ("Album
 * artist") and what it holds, in words. */
const gchar *
axis_music_fix_group_name(AxisMusicFixGroup group);

const gchar *
axis_music_fix_group_label(AxisMusicFixGroup group);

const gchar *
axis_music_fix_group_what(AxisMusicFixGroup group);

/* Its fields, a mask of AXIS_MUSIC_TAG_BIT(). */
guint32
axis_music_fix_group_fields(AxisMusicFixGroup group);

/* Whether Fix tags is on.  Off whenever that cannot be told (no settings, or
 * the setting not declared): nothing of a library may be written then. */
gboolean
axis_music_fix_tags(AxisMusic *self);

/* The groups kept in every album: a mask, bit 1 << group. */
guint
axis_music_fix_tags_keep(AxisMusic *self);

/* The share of a disk's free room, in percent (10 to 90). */
guint
axis_music_fix_tags_room_share(AxisMusic *self);

/**
 * axis_music_file_tag_fields:
 * @self: the module
 * @music_file_id: a song of an album (music_file)
 * @fields: (out caller-allocates): what Axis would write into it; clear with
 *   axis_music_tag_fields_clear()
 * @why: (out) (transfer full): on %FALSE, why there is nothing to write, a
 *   sentence fragment
 * @fault: (out) (nullable): on %FALSE, the database's error when that is why
 *
 * The fields of a song from the store, as an import that files it gives them
 * to the writer: of the track it is matched to, that track's release, its
 * group and the album's credit.  Blocks (the database); reads only.
 *
 * Returns: %FALSE when the song is gone or matched to no track, or the store
 *   cannot be read; @fields is then empty
 */
gboolean
axis_music_file_tag_fields(
	AxisMusic           *self,
	gint64               music_file_id,
	AxisMusicTagFields  *fields,
	gchar              **why,
	GError             **fault
);

/* ── Fix tags: comparing an album's tags (axis-music-fix-compare.c) ── */

/* The job that compares the albums of a plan (axis-music-fix-walk.c), on a
 * queue of its own, one at a time.  It has no schedule: a
 * person's press queues it (axis_music_fix_plan_ask(), and _go_on() for one
 * that was cancelled or stopped), and the job itself for what is left. */
#define AXIS_MUSIC_FIX_COMPARE_KIND     "music.tags_compare"
#define AXIS_MUSIC_FIX_COMPARE_QUEUE    "music.tags_compare"
/* How often a job of a comparison is tried, when the database went away while
 * it ran or Axis crashed.  The next job counts anew, and so does Retry. */
#define AXIS_MUSIC_FIX_COMPARE_ATTEMPTS 8
/* The job that writes tags (axis-music-fix-tags-run.c), on a queue of its own,
 * one at a time.  It has no schedule: only a person's yes makes a run, and the
 * job does nothing without one. */
#define AXIS_MUSIC_FIX_TAGS_KIND     "music.tags_run"
#define AXIS_MUSIC_FIX_TAGS_QUEUE    "music.tags"
#define AXIS_MUSIC_FIX_TAGS_ATTEMPTS 8
/* The job that lets go of the originals whose period is over
 * (axis-music-fix-release.c), each hour.  On the queue of the runs, so that it
 * never acts on a file beside one. */
#define AXIS_MUSIC_FIX_RELEASE_KIND       "music.tags_release"
#define AXIS_MUSIC_FIX_RELEASE_SCHEDULE   "music.tags_release"
#define AXIS_MUSIC_FIX_RELEASE_INTERVAL_S 3600
/* The temporary name of the row n of music_tag_file is .axis-partial- and this
 * number plus n: above those of the conversions (10^18), below those of the
 * renames (3 x 10^18) and of the Books import folder (9 x 10^18). */
#define AXIS_MUSIC_FIX_TEMP_BASE G_GINT64_CONSTANT(2000000000000000000)

/* The temporary name of a thing on its way is this and its row's id (the
 * migration's too: music_move_file.temp_name). */
#define AXIS_MUSIC_MOVE_TEMP_BASE G_GINT64_CONSTANT(3000000000000000000)
/* The pace of its reads (design.md section 13, As built: the job): after each
 * file a rest as long as its look took, at least and at most this long, and
 * at most so many bytes a second. */
#define AXIS_MUSIC_FIX_COMPARE_REST_MS    50
#define AXIS_MUSIC_FIX_COMPARE_REST_MAX_S 5
#define AXIS_MUSIC_FIX_COMPARE_RATE       (40u * 1000 * 1000)
/* How long it waits at most, before each album, for an import, a conversion,
 * a scan or recognition to be done. */
#define AXIS_MUSIC_FIX_COMPARE_GIVE_WAY_S 60
/* An album whose files the system cannot read, or in which Axis ended, is
 * tried this often in all,
 * after this long and then five times as long each time (1, 5, 25 and 125
 * minutes). */
#define AXIS_MUSIC_FIX_COMPARE_TRIES   5
#define AXIS_MUSIC_FIX_COMPARE_RETRY_S 60

/* What a plan covers. */
typedef enum
{
	AXIS_MUSIC_FIX_SCOPE_ALBUM = 0,
	AXIS_MUSIC_FIX_SCOPE_ARTIST,	/* the albums that credit the artist */
	AXIS_MUSIC_FIX_SCOPE_FOLDER,	/* those with a song in the library folder */
	AXIS_MUSIC_FIX_SCOPE_ALL,
	AXIS_MUSIC_FIX_SCOPE_RUN	/* those that a run wrote, to undo it by the values: only
					 * axis_music_fix_values_ask() makes such a plan */
} AxisMusicFixScope;

/**
 * axis_music_fix_plan:
 * @self: the module
 * @scope: what is to be compared
 * @id: the album (music_album), the artist (meta_music_artist) or the library
 *   folder (library_root); not used for every album
 * @made_by: who asks
 * @plan_id: (out) (optional): the plan (music_tag_plan)
 * @error: (nullable): return location for an error
 *
 * Makes a plan of the albums, each still to be compared, and queues the job
 * that compares them, in one transaction.  Albums without a song on disk are
 * not in a plan of several.  Only for a person's request: nothing in Axis
 * calls it by itself, and the pages call axis_music_fix_plan_ask().  An
 * album's plan goes before an artist's, and that before a folder's or every
 * album's.  An older running plan gives up the albums of this one that it
 * has still to compare, unless it goes first; one that was cancelled or
 * stopped keeps them until they are compared; and what was compared before
 * stays until the album is compared again.  Reads no file;
 * whether Fix tags is on does not matter.  Blocks: not for the main loop.
 *
 * Returns: %FALSE with %AXIS_MUSIC_ERROR_NOT_FOUND when there is no such
 *   album, artist or folder or no song there, or the database's error
 */
gboolean
axis_music_fix_plan(
	AxisMusic          *self,
	AxisMusicFixScope   scope,
	gint64              id,
	const gchar        *made_by,
	gint64             *plan_id,
	GError            **error
);

/* The most albums of a plan that one confirmation will cover. */
#define AXIS_MUSIC_FIX_BULK_ALBUMS 100

/* What the pages of a comparison say while read-only storage is on. */
#define AXIS_MUSIC_FIX_READ_ONLY_WORDS "Read-only storage is on. Axis can compare tags, since that only reads your " \
	"files, but nothing can be written while the setting is on. Files on a disk that is mounted read-only, such as one that a " \
	"container mounts with :ro, are left out of a comparison: Axis shows no changes for them until the disk is mounted " \
	"for writing."

/**
 * AxisMusicFixRunning:
 * @plan: a running comparison (music_tag_plan)
 * @same: it is of the same album, artist or folder as was asked about, or
 *   both are of every album
 * @scope: "album", "artist", "folder" or "all"
 * @label: what it covers, as music_tag_plan has it
 * @albums: its albums
 * @done: those that are not still to be compared
 */
typedef struct
{
	gint64    plan;
	gboolean  same;
	gchar    *scope;
	gchar    *label;
	gint64    albums;
	gint64    done;
} AxisMusicFixRunning;

void
axis_music_fix_running_free(AxisMusicFixRunning *running);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisMusicFixRunning, axis_music_fix_running_free)

/**
 * axis_music_fix_running:
 * @self: the module
 * @scope: what a person may want compared
 * @id: as for axis_music_fix_plan()
 * @running: (out) (nullable): the running comparison that has at least one
 *   of those albums, first the one of the same scope and id; %NULL for none.
 *   One that is being stopped does not go on
 * @error: (nullable): return location for an error
 *
 * Blocks: not for the main loop.
 *
 * Returns: %FALSE on a database error
 */
gboolean
axis_music_fix_running(
	AxisMusic            *self,
	AxisMusicFixScope     scope,
	gint64                id,
	AxisMusicFixRunning **running,
	GError              **error
);

/* The same, of the albums that the plan @plan has still to compare. */
gboolean
axis_music_fix_plan_held(
	AxisMusic            *self,
	gint64                plan,
	AxisMusicFixRunning **running,
	GError              **error
);

/**
 * AxisMusicFixAsked:
 * @AXIS_MUSIC_FIX_ASKED_STARTED: a new comparison
 * @AXIS_MUSIC_FIX_ASKED_RUNS: none: the same one goes on already
 * @AXIS_MUSIC_FIX_ASKED_HELD: none: another running one has at least one
 *   of the albums
 */
typedef enum
{
	AXIS_MUSIC_FIX_ASKED_STARTED = 0,
	AXIS_MUSIC_FIX_ASKED_RUNS,
	AXIS_MUSIC_FIX_ASKED_HELD
} AxisMusicFixAsked;

/**
 * axis_music_fix_plan_ask:
 * @self: the module
 * @scope: what is to be compared
 * @id: as for axis_music_fix_plan()
 * @made_by: who asks
 * @plan_id: (out): the plan: the new one, or the running one
 * @asked: (out): which of the two it is
 * @error: (nullable): return location for an error
 *
 * A person's press on a page: axis_music_fix_plan(), but where a comparison
 * goes on that has at least one of the albums, that one is given back and
 * nothing is started: a second plan would read files twice, or take albums
 * from the running one.  Of two presses at once, one starts.  Blocks:
 * not for the main loop.
 *
 * Returns: as axis_music_fix_plan()
 */
gboolean
axis_music_fix_plan_ask(
	AxisMusic          *self,
	AxisMusicFixScope   scope,
	gint64              id,
	const gchar        *made_by,
	gint64             *plan_id,
	AxisMusicFixAsked  *asked,
	GError            **error
);

/**
 * axis_music_fix_plan_stop:
 * @self: the module
 * @plan: a plan (music_tag_plan)
 * @stopping: (out): whether there was a job to stop
 * @error: (nullable): return location for an error
 *
 * Cancels the plan's jobs, also one that is queued while this runs: one that
 * waits ends at once, one that runs after the file in hand, once it hears of
 * it.  The albums that were compared stay
 * so.  Blocks: not for the main loop.
 *
 * Returns: %FALSE on a database error
 */
gboolean
axis_music_fix_plan_stop(
	AxisMusic  *self,
	gint64      plan,
	gboolean   *stopping,
	GError    **error
);

/**
 * axis_music_fix_plan_go_on:
 * @self: the module
 * @plan: a plan (music_tag_plan) that was cancelled or stopped
 * @queued: (out): %FALSE when there is nothing to go on with: no such plan,
 *   none of its albums is left to compare, a job of it waits or runs, or
 *   @held
 * @held: (out): whether another running comparison has an album that this
 *   one has still to compare (axis_music_fix_plan_held())
 * @error: (nullable): return location for an error
 *
 * Queues a job for the albums of the plan that are still to be compared, also
 * when its last job is no longer kept.  Only for a person's press.  Blocks:
 * not for the main loop.
 *
 * Returns: %FALSE on a database error
 */
gboolean
axis_music_fix_plan_go_on(
	AxisMusic  *self,
	gint64      plan,
	gboolean   *queued,
	gboolean   *held,
	GError    **error
);

/**
 * AxisMusicFixPlanNow:
 * @AXIS_MUSIC_FIX_PLAN_GONE: there is no such plan
 * @AXIS_MUSIC_FIX_PLAN_COMPARING: a job of it runs or waits
 * @AXIS_MUSIC_FIX_PLAN_CANCELLED: a person cancelled it, with albums left
 * @AXIS_MUSIC_FIX_PLAN_STOPPED: its job failed for good, or is no longer
 *   kept, with albums left
 * @AXIS_MUSIC_FIX_PLAN_READY: no album is left to compare; some may have
 *   failed or be left out
 * @AXIS_MUSIC_FIX_PLAN_SUPERSEDED: it has no album any more
 *
 * How a comparison stands.
 */
typedef enum
{
	AXIS_MUSIC_FIX_PLAN_GONE = 0,
	AXIS_MUSIC_FIX_PLAN_COMPARING,
	AXIS_MUSIC_FIX_PLAN_CANCELLED,
	AXIS_MUSIC_FIX_PLAN_STOPPED,
	AXIS_MUSIC_FIX_PLAN_READY,
	AXIS_MUSIC_FIX_PLAN_SUPERSEDED
} AxisMusicFixPlanNow;

/**
 * axis_music_fix_plan_look:
 * @self: the module
 * @plan: a plan (music_tag_plan)
 * @now: (out): how it stands
 * @why: (out) (transfer full) (nullable): for one that was cancelled or
 *   stopped, a sentence that says so and why
 * @error: (nullable): return location for an error
 *
 * Reads how a comparison stands from its row and its jobs together.  The
 * row's own state is 'comparing' for as long as an album is left, also when
 * the job was cancelled or has failed: nothing goes on with such a plan by
 * itself.  Starts nothing.  Blocks: not for the main loop.
 *
 * Returns: %FALSE on a database error
 */
gboolean
axis_music_fix_plan_look(
	AxisMusic            *self,
	gint64                plan,
	AxisMusicFixPlanNow  *now,
	gchar               **why,
	GError              **error
);

/* ── A run of Fix tags: what a person confirms ──────────────────── */

/**
 * AxisMusicFixAsk:
 * @groups: the groups of fields that are ticked, bit 1 << AxisMusicFixGroup:
 *   any other is kept
 * @partial: "Write the files Axis can": also an album with a file that Axis
 *   cannot write
 * @keep_date: "Keep each file's date"
 * @window_start: minutes after midnight, local time, or -1: at any time
 * @window_end: as @window_start
 */
typedef struct
{
	guint    groups;
	gboolean partial;
	gboolean keep_date;
	gint     window_start;
	gint     window_end;
} AxisMusicFixAsk;

/**
 * AxisMusicFixBatch:
 * @albums: how many albums of the plan one yes covers, at most
 *   %AXIS_MUSIC_FIX_BULK_ALBUMS
 * @files: the files of them that would be written
 * @bytes: and their size
 * @digest: of all this, of what was asked, and of the plan's last run: a yes is
 *   to these numbers alone, and for one run
 * @ids: the albums (music_tag_album), as an array's text: a yes is to these
 * @fits: how many of the albums have room now, one after another in the plan's
 *   order (one whose disk is away counts: its run waits for the disk)
 * @waits: how many have it once originals are removed whose period ends: the
 *   run waits for that
 * @disks: (element-type AxisMusicFixDisk): where they are
 */
typedef struct
{
	guint      albums;
	guint      files;
	gint64     bytes;
	gchar     *digest;
	gchar     *ids;
	guint      fits;
	guint      waits;
	GPtrArray *disks;
} AxisMusicFixBatch;

/**
 * AxisMusicFixDisk:
 * @volume: the disk, or 0 for albums that are on none that Axis knows, or on
 *   more than one: a run writes none of them
 * @name: its name
 * @online: it is there
 * @known: its room could be read: only then are @most, @held and @fits right
 * @most: what Fix tags may hold there at once: its share of the room beyond
 *   what imports leave free
 * @held: what it holds there now, the originals of earlier runs
 * @albums: the albums of a batch there
 * @bytes: the size of their files that would be written
 * @fits: how many of the albums have room now, one after another
 * @waits: how many of the others have it once originals are removed: a run
 *   leaves the rest as they are
 * @fit_bytes: and the size of the files of those
 */
typedef struct
{
	gint64    volume;
	gchar    *name;
	gboolean  online;
	gboolean  known;
	guint64   most;
	guint64   held;
	guint     albums;
	gint64    bytes;
	guint     fits;
	guint     waits;
	gint64    fit_bytes;
} AxisMusicFixDisk;

void
axis_music_fix_batch_clear(AxisMusicFixBatch *batch);

G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC(AxisMusicFixBatch, axis_music_fix_batch_clear)

/* What a yes to @ask would cover of the plan now.  It changes nothing. */
gboolean
axis_music_fix_batch(
	AxisMusic              *self,
	gint64                  plan,
	const AxisMusicFixAsk  *ask,
	AxisMusicFixBatch      *batch,
	GError                **error
);

/* @groups as an array of PostgreSQL. */
gchar *
axis_music_fix_group_array(guint groups);

/* Whether a person said of the first album that Fix tags wrote that it looks
 * right. */
gboolean
axis_music_fix_tags_tried(AxisMusic *self);

/* Whether Fix tags may write a file now: it is on, storage is not read-only,
 * and replaced files are kept for at least a day.  %AXIS_MUSIC_ERROR_REFUSED
 * with the reason when not. */
gboolean
axis_music_fix_may_write(
	AxisMusic  *self,
	GError    **error
);

/**
 * axis_music_fix_run_confirm:
 * @self: the module
 * @plan: a plan (music_tag_plan)
 * @ask: what is to be written of it
 * @digest: that of the page to which the person said yes
 * @by: who did
 * @run: (out): the run (music_tag_run)
 * @error: (nullable): return location for an error
 *
 * A person's yes: the only thing that makes a run.  Refused with
 * %AXIS_MUSIC_ERROR_REFUSED as by axis_music_fix_may_write(), and until a
 * person looked at a first album, for more than that one album;
 * %AXIS_MUSIC_ERROR_IN_FLIGHT while another run goes on;
 * %AXIS_MUSIC_ERROR_EXPIRED when the plan is not what the page showed.  It
 * touches no file.
 */
gboolean
axis_music_fix_run_confirm(
	AxisMusic              *self,
	gint64                  plan,
	const AxisMusicFixAsk  *ask,
	const gchar            *digest,
	const gchar            *by,
	gint64                 *run,
	GError                **error
);

/**
 * AxisMusicFixGoOn:
 * @plan: the run's plan
 * @album: the album (music_album) of a plan of one, or 0
 * @title: its title, or what the plan is of
 * @by: who confirmed the run
 * @at: and when, in seconds since 1970
 * @ended: whether the run is over; else nothing below but @written is known
 * @ask: what was confirmed, which stays so
 * @rate_mb: the run's rate
 * @written: the albums that it wrote whole, as they are now
 * @written_files: and their files
 * @batch: the albums that it can go on with, and its digest
 * @again: how many of them it had come to, and left without a file begun, for
 *   want of room or since another program had a file open
 * @out: how many of those that it had not come to are not in @batch, since they
 *   were compared again, skipped, taken by another run, or lost their library
 *   folder
 * @outs: of those, the ones whose plan is still there: the album, its title, and
 *   why, a word of axis_music_fix_album_reason_words()
 * @undone: whether a person undid the whole run: it does not go on any more.  An
 *   undo that put nothing back is none
 * @taken_back: the albums that it wrote and that were undone since, whole or in
 *   part, each with its title and, in part, a word of
 *   axis_music_fix_album_reason_words(): they stay out
 * @blocked: (nullable): why it cannot go on now
 */
typedef struct
{
	gint64             plan;
	gint64             album;
	gchar             *title;
	gchar             *by;
	gint64             at;
	gboolean           ended;
	AxisMusicFixAsk    ask;
	guint              rate_mb;
	guint              written;
	guint              written_files;
	AxisMusicFixBatch  batch;
	guint              again;
	guint              out;
	AxisDbResult      *outs;
	gboolean           undone;
	AxisDbResult      *taken_back;
	gchar             *blocked;
} AxisMusicFixGoOn;

void
axis_music_fix_go_on_clear(AxisMusicFixGoOn *go);

G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC(AxisMusicFixGoOn, axis_music_fix_go_on_clear)

/**
 * axis_music_fix_go_on_look:
 * @self: the module
 * @run: a run (music_tag_run)
 * @go: (out caller-allocates): what it could go on with
 * @error: (nullable): return location for an error
 *
 * Writes nothing.  %AXIS_MUSIC_ERROR_NOT_FOUND for an unknown run.  Blocks:
 * not for the main loop.
 */
gboolean
axis_music_fix_go_on_look(
	AxisMusic         *self,
	gint64             run,
	AxisMusicFixGoOn  *go,
	GError           **error
);

/**
 * axis_music_fix_go_on_confirm:
 * @self: the module
 * @run: a run that is over
 * @digest: that of the page to which the person said yes
 * @by: who did
 * @error: (nullable): return location for an error
 *
 * A person's yes that a run goes on with the albums that it has left: the same
 * run, with the fields, the hours and the rate that were confirmed.  The room of
 * each disk is measured anew.  Refused as axis_music_fix_run_confirm() is.  It
 * touches no file.
 */
gboolean
axis_music_fix_go_on_confirm(
	AxisMusic    *self,
	gint64        run,
	const gchar  *digest,
	const gchar  *by,
	GError      **error
);

/**
 * axis_music_fix_looks_right:
 * @self: the module
 * @album: the album (music_album)
 * @by: who says so
 * @changed: (out): whether it was stored; %FALSE when it was said before
 * @error: (nullable): return location for an error
 *
 * "They look right": a person looked at the first album that Fix tags wrote.
 * From then on a plan of many albums may be confirmed.  Refused with
 * %AXIS_MUSIC_ERROR_REFUSED for an album that Fix tags did not write whole,
 * and while any album is part written.  There is no way back.
 */
gboolean
axis_music_fix_looks_right(
	AxisMusic    *self,
	gint64        album,
	const gchar  *by,
	gboolean     *changed,
	GError      **error
);

/* The run that goes on, if any, as axis_music_fix_run_stop() stops it: Fix tags
 * was switched off.  Its yes does not outlive the switch. */
gboolean
axis_music_fix_run_stop_any(
	AxisMusic  *self,
	GError    **error
);

/* Asks the run @run to stop after the album in hand. */
gboolean
axis_music_fix_run_stop(
	AxisMusic  *self,
	gint64      run,
	GError    **error
);

/* A file that an undo leaves as Axis wrote it, or (without @said) an album that
 * a later run wrote again. */
typedef struct
{
	gint64       album;	/* music_album */
	gchar       *title;
	const gchar *code;	/* static; axis_music_fix_file_reason_words() */
	gchar       *said;	/* with the file's name, nullable */
} AxisMusicFixUndoLeft;

/**
 * AxisMusicFixUndo:
 * @run: the run whose writes it takes back
 * @tag_album: the one album of it (music_tag_album), or 0 for all of them
 * @partial: an album with a file that cannot go back has the others put back
 * @album: that one album (music_album), or 0
 * @title: and its title, nullable
 * @albums: how many albums it would undo
 * @can: how many of their files go back, byte for byte
 * @bytes: how much it reads for that
 * @files: the files that the run wrote, of every album but those of @later
 * @parts: the albums with a file that cannot go back, and one that can
 * @later: the albums that a later run wrote again, which is to be undone first,
 *   and those whose files are being replaced with a download's
 * @left: (element-type AxisMusicFixUndoLeft): what stays as it is
 * @let: the originals among @can that a person let go, so that the recycle
 *   folder keeps them only for a while more
 * @let_at: when the first of them goes, in seconds since the epoch
 * @rate_mb: how fast it reads, as the run did
 * @window_start: and its hours, in minutes after midnight; -1: any time
 * @window_end: their end
 * @digest: of all this, for the confirmation
 * @ids: the albums (music_tag_album), as an array of PostgreSQL
 * @files_held: and the files (music_tag_file) that go back
 *
 * What an undo would do now.
 */
typedef struct
{
	gint64     run;
	gint64     tag_album;
	gboolean   partial;
	gint64     album;
	gchar     *title;
	guint      albums;
	guint      can;
	gint64     bytes;
	guint      files;
	guint      parts;
	guint      later;
	GPtrArray *left;
	guint      let;
	gint64     let_at;
	guint      rate_mb;
	gint       window_start;
	gint       window_end;
	gchar     *digest;
	gchar     *ids;
	gchar     *files_held;
} AxisMusicFixUndo;

void
axis_music_fix_undo_clear(AxisMusicFixUndo *undo);

G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC(AxisMusicFixUndo, axis_music_fix_undo_clear)

/* What an undo of @run, or of its album @tag_album alone, would do, by the names
 * of the files on their disks.  No file is opened, and nothing is changed.
 * %AXIS_MUSIC_ERROR_NOT_FOUND for no such run or album. */
gboolean
axis_music_fix_undo_look(
	AxisMusic         *self,
	gint64             run,
	gint64             tag_album,
	gboolean           partial,
	AxisMusicFixUndo  *undo,
	GError           **error
);

/**
 * axis_music_fix_undo_confirm:
 * @self: the module
 * @run: the run
 * @tag_album: its one album (music_tag_album), or 0
 * @partial: see #AxisMusicFixUndo
 * @digest: that of the page to which the person said yes
 * @by: who did
 * @id: (out): the undo (music_tag_undo)
 * @error: (nullable): return location for an error
 *
 * A person's yes: the only thing that makes an undo.  It does not need Fix tags
 * to be on.  %AXIS_MUSIC_ERROR_REFUSED while storage is read-only,
 * %AXIS_MUSIC_ERROR_IN_FLIGHT while a run or another undo goes on,
 * %AXIS_MUSIC_ERROR_EXPIRED when the undo is not what the page showed, or an
 * original was removed meanwhile.  It touches no file, and holds the originals
 * until the undo is over.
 */
gboolean
axis_music_fix_undo_confirm(
	AxisMusic    *self,
	gint64        run,
	gint64        tag_album,
	gboolean      partial,
	const gchar  *digest,
	const gchar  *by,
	gint64       *id,
	GError      **error
);

/* Asks the undo @undo to stop after the album in hand. */
gboolean
axis_music_fix_undo_stop(
	AxisMusic  *self,
	gint64      undo,
	GError    **error
);

/**
 * AxisMusicFixValues:
 * @run: the run
 * @tag_album: its one album (music_tag_album), or 0 for all of them
 * @albums: how many albums can be undone by the values
 * @files: and how many of their files the run wrote and has not put back
 * @gone: the songs among those that are no longer in Axis
 * @held: the albums whose originals are still kept, so that the undo that
 *   brings the files back is theirs
 * @left: (element-type AxisMusicFixUndoLeft): the albums that cannot, with a
 *   word of axis_music_fix_album_reason_words(); no @said
 * @label: what the run's comparison covered
 * @ids: the albums (music_tag_album), as an array of PostgreSQL
 *
 * What an undo by the values would be of: the old values that the run
 * recorded, written into the files as they are now.  It is for albums of which
 * no original is kept any more.
 */
typedef struct
{
	gint64     run;
	gint64     tag_album;
	guint      albums;
	guint      files;
	guint      gone;
	guint      held;
	GPtrArray *left;
	gchar     *label;
	gchar     *ids;
} AxisMusicFixValues;

void
axis_music_fix_values_clear(AxisMusicFixValues *values);

G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC(AxisMusicFixValues, axis_music_fix_values_clear)

/* Reads the database only.  %AXIS_MUSIC_ERROR_NOT_FOUND for no such run or
 * album. */
gboolean
axis_music_fix_values_look(
	AxisMusic           *self,
	gint64               run,
	gint64               tag_album,
	AxisMusicFixValues  *values,
	GError             **error
);

/**
 * axis_music_fix_values_ask:
 * @self: the module
 * @run: the run
 * @tag_album: its one album (music_tag_album), or 0 for all of them
 * @made_by: who asks
 * @plan: (out): the plan (music_tag_plan)
 * @asked: (out): as axis_music_fix_plan_ask()'s
 * @error: (nullable): return location for an error
 *
 * Makes the plan that writes the old values back, and queues its comparison:
 * axis_music_fix_run_confirm() then writes it like any other, and only while
 * Fix tags is on.  Nothing is written here.
 *
 * Returns: %FALSE with %AXIS_MUSIC_ERROR_NOT_FOUND for no such run or album,
 *   %AXIS_MUSIC_ERROR_REFUSED when no album of it can be undone so now, as
 *   while its originals are kept, or the database's error
 */
gboolean
axis_music_fix_values_ask(
	AxisMusic          *self,
	gint64              run,
	gint64              tag_album,
	const gchar        *made_by,
	gint64             *plan,
	AxisMusicFixAsked  *asked,
	GError            **error
);

/**
 * axis_music_fix_back:
 * @self: the module
 * @album_id: an album (music_album)
 * @tag_file_id: a file (music_tag_file) of its plan, which undoes a run by the
 *   values
 * @field: a field of it that changed since the run
 * @back: whether its old value goes back all the same; %FALSE to keep it again
 * @user: who chose
 * @changed: (out): %FALSE when it was so already
 * @error: (nullable): return location for an error
 *
 * Counts from the next comparison on, for what the field held when the plan was
 * made: one that changes again is kept again.
 *
 * Returns: %FALSE with %AXIS_MUSIC_ERROR_NOT_FOUND when the plan has no such
 *   file or field any more, or the database's error
 */
gboolean
axis_music_fix_back(
	AxisMusic    *self,
	gint64        album_id,
	gint64        tag_file_id,
	const gchar  *field,
	gboolean      back,
	const gchar  *user,
	gboolean     *changed,
	GError      **error
);

/**
 * axis_music_fix_compare:
 * @self: the module
 * @tag_album_id: an album of a plan, still to be compared
 * @cancellable: (nullable): stops it between two files; nothing is stored
 * @error: (nullable): return location for an error
 *
 * Compares the tags of an album's files with what Axis would write, and
 * stores what a write would change as the album's plan (design.md section 13,
 * The comparison and the plan).  Every file is opened for reading only, and
 * none is written, moved or renamed; whether Fix tags is on does not matter.
 * What was compared of the album before is superseded and goes; when a newer
 * comparison of it was stored meanwhile, that one stays, and this one's row
 * goes instead.  Everything is stored in one transaction, or nothing is, and
 * only of the album as it is then: one that changed while it was read is read
 * again, and one that keeps changing is an error.  An album with a file that
 * is not the one the last scan indexed is left, with that reason.  A fault of the system (a disk
 * that is away or does not read, the database) is an error, and leaves the
 * album still to be compared; it is never the reason of a file.  An album
 * that was compared meanwhile is left alone.  After each file it rests for
 * the disk's other readers.  Blocks: not for the main loop.
 *
 * Returns: %TRUE when the album is compared, or left with a reason
 */
gboolean
axis_music_fix_compare(
	AxisMusic     *self,
	gint64         tag_album_id,
	GCancellable  *cancellable,
	GError       **error
);

/**
 * axis_music_fix_keep:
 * @self: the module
 * @album_id: an album (music_album)
 * @group: a group of fields
 * @keep: "Keep as it is", or %FALSE to take it back
 * @user: who chose
 * @changed: (out): %FALSE when it was so already
 * @error: (nullable): return location for an error
 *
 * Adds @group to what Fix tags keeps of the album (music_album.tags_keep), or
 * takes it out, with an entry in the album's history.  It counts from the
 * next comparison of the album on.  Blocks: not for the main loop.
 *
 * Returns: %FALSE with %AXIS_MUSIC_ERROR_NOT_FOUND when there is no such
 *   album, or the database's error
 */
gboolean
axis_music_fix_keep(
	AxisMusic          *self,
	gint64              album_id,
	AxisMusicFixGroup   group,
	gboolean            keep,
	const gchar        *user,
	gboolean           *changed,
	GError            **error
);

/* The same, for "Skip this album": it is left out of every run until a person
 * takes it back.  What was compared of it stays until a comparison comes to
 * the album, also one that it waits in already: that one drops it. */
gboolean
axis_music_fix_skip(
	AxisMusic    *self,
	gint64        album_id,
	gboolean      skip,
	const gchar  *user,
	gboolean     *changed,
	GError      **error
);

/**
 * axis_music_fix_let:
 * @self: the module
 * @album_id: an album (music_album)
 * @tag_file_id: a file of its plan (music_tag_file), whose length is not its
 *   track's and is known
 * @field: a field of the song's own identity (axis_music_fix_own_field())
 * @let: whether Axis may write it all the same; %FALSE to keep it again
 * @user: who chose
 * @changed: (out): %FALSE when it was so already
 * @error: (nullable): return location for an error
 *
 * Counts from the next comparison of this album by itself on, for as long as
 * the song is matched to the same track and its file has the same length.  A
 * comparison of many albums keeps such a value always.  Blocks: not for the
 * main loop.
 *
 * Returns: %FALSE with %AXIS_MUSIC_ERROR_NOT_FOUND when there is no such
 *   file or field, or the song is of another album now, or the database's
 *   error
 */
gboolean
axis_music_fix_let(
	AxisMusic    *self,
	gint64        album_id,
	gint64        tag_file_id,
	const gchar  *field,
	gboolean      let,
	const gchar  *user,
	gboolean     *changed,
	GError      **error
);

/* The bit of a field of a song's own identity (its title, its artist, or an id
 * of its own), which is kept where the file's length is not its track's; 0
 * for any other. */
guint32
axis_music_fix_own_field(const gchar *name);

/* What a plan's codes mean, in words for a person (axis-music-fix-words.c):
 * why an album is left out (a sentence); why a file is left as it is (a
 * sentence without its full stop); why a value is kept or goes (a part of a
 * sentence); and the field that a value is of.  %NULL for a code that is not
 * known. */
const gchar *
axis_music_fix_album_reason_words(const gchar *code);

const gchar *
axis_music_fix_file_reason_words(const gchar *code);

const gchar *
axis_music_fix_why_words(const gchar *code);

const gchar *
axis_music_fix_field_words(const gchar *name);

/* @fields as a plan stores them, a JSON object of those with a value, each
 * cleaned; and read back (cleared first; %FALSE when @json is none). */
gchar *
axis_music_fix_fields_to_json(const AxisMusicTagFields *fields);

gboolean
axis_music_fix_fields_from_json(
	const gchar        *json,
	AxisMusicTagFields *fields
);

/**
 * AxisMusicFixHooks:
 * @fs_type: the filesystem's type, as statfs() would give it (0: as it is)
 * @other_owner: the files are another user's than Axis's
 * @may_chown: with @other_owner, whether Axis has CAP_CHOWN
 * @no_lease: the system refuses a lease (at a comparison, with @other_owner)
 * @attribute: (nullable): in place of fgetxattr(): -1 with errno, or the
 *   bytes put in @value
 * @read: (nullable): called before a song's file is looked at, with its
 *   place among the album's (from 0) and how often it was before
 * @rest: (nullable): called in place of the rest after a file, with its length
 * @read_data: for @read, @rest, @point, @unreadable and @flush_disk
 * @give_way_ms: in place of AXIS_MUSIC_FIX_COMPARE_GIVE_WAY_S (0: that)
 * @point: (nullable): called at each point of a run's write, with its name;
 *   %FALSE ends the run there, as a crash of Axis would, with nothing undone
 * @boot: (nullable): in place of the system's boot id
 * @unreadable: (nullable): the errno with which the whole read of "original"
 *   or "written" fails, 0 for none
 * @flush_disk: (nullable): the errno with which the flush of the whole disk at
 *   an album's end fails, 0 to make it
 *
 * Tests only: what a comparison and a run are told of the disk and of Axis's
 * rights.
 */
typedef struct
{
	guint64   fs_type;
	gboolean  other_owner;
	gboolean  may_chown;
	gboolean  no_lease;
	gssize  (*attribute)(const gchar *name, gchar *value, gsize size);
	void    (*read)(gpointer data, guint place, guint times);
	void    (*rest)(gpointer data, gint64 us);
	gpointer  read_data;
	guint     give_way_ms;
	gboolean (*point)(gpointer data, const gchar *point);
	const gchar *boot;
	gint    (*unreadable)(gpointer data, const gchar *file);
	gint    (*flush_disk)(gpointer data);
} AxisMusicFixHooks;

/* Tests only.  @hooks is not copied. */
void
axis_music_fix_set_hooks(
	AxisMusic               *self,
	const AxisMusicFixHooks *hooks
);

/* Tests only: the tag writer made to spoil what it writes in one way
 * (AXIS_MUSIC_TAG_TAMPER_NONE: not), and @progress called as each step of
 * a write begins (nullable). */
void
axis_music_set_tag_hooks_for_test(
	AxisMusic            *self,
	AxisMusicTagTamper    tamper,
	AxisMusicTagProgress  progress,
	gpointer              progress_data
);

/* (Stage 2.)  The file handler that the songs' players and the list for
 * another player go through (web/axis-web-preview.h): referenced.  Without
 * it an album's page shows no player. */
void
axis_music_set_preview(
	AxisMusic      *self,
	AxisWebPreview *preview
);

/* (Stage 1c, axis-music-import.c.)  Whether the album's download's import
 * waits for a person (Waiting for you, its page's #hold), and whether its
 * question is one "File these songs" answers (its blocker's @code). */
gboolean
axis_music_album_held(const AxisAlbumFacts *facts);

gboolean
axis_music_hold_answerable(const gchar *code);

/* "File these songs": the import @import_id, the album's question, imports
 * anyway, overriding it.  @question: the token of the question the page
 * showed (axis_import_question_token() of its reason and words).  (Stage
 * 4.)  @how: for a question of filing among a person's own songs, the
 * answer: "beside" (File these songs beside them) or "own" (File the album
 * in its own folder), recorded with the question's token for the download
 * (music_beside), so that the import files so only while it would ask that
 * very question; %NULL for any other question.
 * %AXIS_MUSIC_ERROR_REFUSED when the import is not the album's hold any
 * more, or its question is not one a person can answer so (or not with
 * @how); %AXIS_MUSIC_ERROR_EXPIRED, writing nothing, when the question is
 * another than the one shown (the page is shown again). */
gboolean
axis_music_file_held(
	AxisMusic    *self,
	gint64        album_id,
	gint64        import_id,
	const gchar  *question,
	const gchar  *how,
	const gchar  *user,
	GError      **error
);

/* (Stage 4.)  The answers a question of an album's hold offers: "beside",
 * "own", both, or neither (%NULL, %NULL) for one that is not of filing
 * among a person's own songs. */
void
axis_music_hold_hows(
	const gchar  *code,
	const gchar **first,
	const gchar **second
);

/* "Retry the import": the album's hold @import_id, of a question that
 * "File these songs" does not answer (a Music folder missing, a disk, a
 * name), run again.  %AXIS_MUSIC_ERROR_REFUSED when it is not the album's
 * hold any more. */
gboolean
axis_music_retry_held(
	AxisMusic    *self,
	gint64        album_id,
	gint64        import_id,
	const gchar  *user,
	GError      **error
);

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
 * the built-in one marked for new albums (MP3 first), else the first
 * built-in one. */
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
 * @how: "by_hand" (%NULL), "artist_list", "follow", "request" (a client of
 *   the API, which hands over what people asked it for; the album's page and
 *   history say "through the API")
 * @follow_id: the follow that adds it (stage 5), 0 for none
 */
typedef struct
{
	gint64       title_id;
	gint64       profile_id;
	gint64       root_id;
	const gchar *how;
	gint64       follow_id;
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

/* For tests: how long a page waits for a look-up, in milliseconds (0:
 * %AXIS_MUSIC_META_WAIT_MS). */
void
axis_music_set_page_wait_ms(
	AxisMusic *self,
	guint      ms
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
 * then.  The songs in the library are matched to the tracks of the release
 * that counts, by their recordings, or by title and length, as their files
 * said when they were last read; the history names those that nothing says a
 * track of, and those that only their earlier match puts on one.  Choosing the
 * chosen one again matches them again.  Either is %AXIS_MUSIC_ERROR_REFUSED
 * when none of the songs in the library would be on the release; only the
 * release that the songs are counted against without a choice can be chosen
 * all the same, so that a person can always go back to it.  Either turns the
 * album's switch off when the album, having songs in the library, would lack
 * more than before.  No file is touched. */
gboolean
axis_music_choose_release(
	AxisMusic    *self,
	gint64        album_id,
	gint64        release_id,
	const gchar  *user,
	GError      **error
);

/* The same, asking first: when the album would have songs for fewer tracks than
 * before, and @accept is not how many exactly, nothing is changed, it is
 * %AXIS_MUSIC_ERROR_ASK with what would be in the error's words, and *@songs is
 * the number of those tracks, which a yes gives as @accept.  G_MAXINT64: no yes
 * was given; -1: any number is right. */
gboolean
axis_music_choose_release_asked(
	AxisMusic    *self,
	gint64        album_id,
	gint64        release_id,
	gint64        accept,
	gint64       *songs,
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

/**
 * AxisMusicRemoval:
 * @files: the files that go: each present file of the library that Axis
 *   linked to one of the album's songs (music_file), and no other
 * @names: their names, shown, in the order they go
 * @folders: the folders they are in, shown ("Bo Sample/Copperfen Nights
 *   (2019) in music")
 * @top: one of them is the top of a Music folder, whose folders below are
 *   not the album's: @stay counts only the files right in it
 * @stay: every other present file in those folders, in the album's own
 *   folder and in the folders below them, which stays: a cover, a log, a
 *   song Axis did not link to the album's songs, a file of another album
 * @stay_audio: of those, the audio files: recognition looks at their folder
 *   again once the others went, and may add the album again
 * @stay_names: their names, shown, from the folder that they are in or below
 * @copies: the folders of the album's second copies, shown, which stay
 * @linked: of the files that go, those that the index records with another
 *   name on their disk (a hard link), which Axis never moves
 * @busy: an import or a download of the album is open
 * @retention_s: how long the recycle folder keeps a file, as set now
 * @originals: what becomes of the originals that Fix tags keeps of it when the
 *   songs stay where they are; %NULL: it keeps none
 * @originals_alone: the same, when the songs go to the recycle folder
 * @digest: of what the page states: the album's name, @retention_s, every
 *   file that goes (its id, inode, size, number of names and path), every
 *   file that stays (its id and path) and every second copy
 *
 * What Remove and recycle its files does to one album (task 3.12), as the
 * page shows it and as the action reads it again before it moves anything.
 */
typedef struct
{
	gint64     album_id;
	gchar     *title;
	gchar     *label;
	guint      files;
	guint64    size;
	GPtrArray *names;
	GPtrArray *folders;
	gboolean   top;
	guint      stay;
	guint      stay_audio;
	GPtrArray *stay_names;
	GPtrArray *copies;
	guint      linked;
	gboolean   busy;
	gint64     retention_s;
	gchar     *originals;
	gchar     *originals_alone;
	gchar     *digest;
} AxisMusicRemoval;

void
axis_music_removal_free(AxisMusicRemoval *removal);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisMusicRemoval, axis_music_removal_free)

/* What removing the album @album_id with its files does now (*@removal
 * %NULL when Axis does not manage it).  Reads only. */
gboolean
axis_music_removal_read(
	AxisMusic          *self,
	gint64              album_id,
	AxisMusicRemoval  **removal,
	GError            **error
);

/* What Remove and recycle its files did: of the @going files, @moved went
 * to the recycle folder (of which @unrecorded, those whose record the
 * clean-up job finishes); @retention_s, how long it keeps them; @removed,
 * the album is no longer in Music. */
typedef struct
{
	guint    going;
	guint    moved;
	guint    unrecorded;
	gint64   retention_s;
	gboolean removed;
} AxisMusicRecycled;

/**
 * axis_music_remove_and_recycle:
 * @digest: the digest of the AxisMusicRemoval that the person confirmed
 *
 * Remove and recycle its files: under the album's lock, the removal is read
 * again (axis_music_removal_read()'s reading, on the same connection) and
 * must be what @digest says (%AXIS_MUSIC_ERROR_EXPIRED, nothing moved,
 * otherwise); refused (%AXIS_MUSIC_ERROR_REFUSED, nothing moved) while an
 * import or a download of the album is open, when a file that goes has
 * another name on its disk, when the album has no file, and when a file is
 * not where the index has it (it or its folder deleted, renamed or moved
 * since the last scan).  Then "Get this album" is switched off and that
 * committed, before the first file moves, so that nothing downloads again
 * the songs of a run that ends part-way, however it ends; it is switched on
 * again when nothing moved.  Each file that goes is moved into the recycle
 * folder of its disk by axis_import_retire_duplicate(), the one way
 * Duplicates moves a file there, one at a time in the order of the page.
 * When every file went, the album is removed as Remove removes it, in the
 * same transaction, with one event in its history.  When one cannot be
 * moved, Axis stops there: the files moved stay in the recycle folder, the
 * album stays in Music with the rest of its songs, its history says what
 * happened, and the error (%AXIS_MUSIC_ERROR_FAILED, @done with what moved)
 * says what went, what stays and why.  When the transaction is lost after
 * files moved, their records and the history are written on connections of
 * their own, and the error says so in the same way.  The media servers are
 * told once of each folder files went from.  No notice: a person did it.
 */
gboolean
axis_music_remove_and_recycle(
	AxisMusic          *self,
	gint64              album_id,
	const gchar        *digest,
	const gchar        *user,
	AxisMusicRecycled  *done,
	GError            **error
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

/**
 * AxisMusicListPage:
 * @facts: (element-type AxisAlbumFacts): the page's albums, in order
 * @sizes: (element-type gint64): the size of each on disk, 0 for none known
 * @counts: how many albums of that name are in each state
 * @matching: how many the list holds
 * @letters: where each letter begins, in an order by letter
 */
typedef struct
{
	GPtrArray       *facts;
	GArray          *sizes;
	guint            counts[AXIS_ALBUM_N_STATES];
	guint            matching;
	AxisMetaLetters  letters;
} AxisMusicListPage;

void
axis_music_list_page_clear(AxisMusicListPage *page);

/**
 * axis_music_list_page:
 * @name: (nullable): only albums whose title or artist holds this
 * @filter: (nullable): what else they are narrowed to
 * @states: bit (1 << state) for each state wanted; 0 for every state
 * @sort: the order
 * @skip, @limit: the page
 * @page: (out caller-allocates): the page; clear it
 *
 * One page of the albums, in two statements whatever their number: the
 * state of every album worked out in the database as axis_album_derive()
 * works it out, with the order, the counts and the letters
 * (axis_meta_list_cut()), then the facts of the page's albums.
 */
gboolean
axis_music_list_page(
	AxisMusic          *self,
	const gchar        *name,
	const AxisMetaListFilter *filter,
	guint               states,
	AxisMetaListSort    sort,
	guint               skip,
	guint               limit,
	AxisMusicListPage  *page,
	GError            **error
);

/* The titles of the albums with a song in the library whose title or artist
 * holds @words: at most @most, the one of exactly that title first, then by
 * title.  One statement. */
gboolean
axis_music_find_held(
	AxisMusic    *self,
	const gchar  *words,
	guint         most,
	GArray      **title_ids,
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

/* How many albums in Music credit each of the artists @artist_ids
 * (meta_music_artist): id (gint64 *) -> the count (GPOINTER_TO_UINT()); one
 * with none is not there. */
gboolean
axis_music_count_of_artists(
	AxisMusic    *self,
	const GArray *artist_ids,
	GHashTable  **counts,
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
	gboolean followed;	/* stage 5: a follow of it is kept */
} AxisMusicArtistRow;

void
axis_music_artist_row_free(AxisMusicArtistRow *row);

/* The artists that have albums in Axis, by name, as the albums' credits
 * are now: none with no album unless it is followed, and the first credited of an album even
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

/* ── Following an artist (stage 5; axis-music-follow.c) ─────────── */

/* The album types a follow takes when none is chosen, as a bit set over
 * AxisMusicGroup (bit n is the group n): the groups that an artist's page
 * ticks, the studio albums and the EPs (question 2). */
guint
axis_music_follow_default_types(void);

/* "Albums, EPs": the labels of the groups in @types, as an artist's page
 * names them. */
gchar *
axis_music_follow_types_text(guint types);

/**
 * AxisMusicFollow:
 * @artist_id: the artist (meta_music_artist)
 * @all: the follow was made with "All albums, from a list I review"
 * @types: the album types it takes, a bit set over AxisMusicGroup
 * @since: the day it was made, the date in UTC, "2026-12-26": an album is
 *   new when its first release is after it
 * @read_us: when its list was last read, 0 for never
 * @tried_us: when it was last tried (a read cut short by the share
 *   included), 0 for never
 * @failures: reads of it that failed in a row and count against it
 * @albums: the albums in Music that it added
 */
typedef struct
{
	gint64   id;
	gint64   artist_id;
	gchar   *artist_name;
	gboolean all;
	guint    types;
	gint64   profile_id;
	gchar   *profile_name;
	gint64   root_id;
	gchar   *since;
	gchar   *by_user;
	gint64   started_us;
	gint64   read_us;
	gint64   tried_us;
	guint    failures;
	gchar   *failed_why;
	guint    albums;
} AxisMusicFollow;

void
axis_music_follow_free(AxisMusicFollow *follow);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisMusicFollow, axis_music_follow_free)

/* The follow of the stored artist @artist_id, %NULL in *@follow when there
 * is none. */
gboolean
axis_music_follow_get(
	AxisMusic         *self,
	gint64             artist_id,
	AxisMusicFollow  **follow,
	GError           **error
);

/**
 * AxisMusicFollowSpec:
 * @artist_id: the artist
 * @all: "All albums": @picks are added now; else "Only new albums"
 * @types: the album types to take (0: the default ones)
 * @profile_id: the format profile of what it adds (0: the default one)
 * @root_id: their Music folder (0: none yet)
 * @picks: (element-type gint64): with @all, the albums a person left ticked
 *   on the artist's list, each credited to the artist
 * @offered: (element-type gint64) (nullable): with @all, every album that
 *   list offered to tick: those of them not in @picks were left unticked,
 *   which is a person's no (axis_music_refuse_on()), each credited to the
 *   artist
 */
typedef struct
{
	gint64        artist_id;
	gboolean      all;
	guint         types;
	gint64        profile_id;
	gint64        root_id;
	const GArray *picks;
	const GArray *offered;
} AxisMusicFollowSpec;

/* Follows the artist, in one transaction: the follow's row (dated today,
 * in UTC), the picks added as an artist's list adds them (with the follow
 * as the album's follow), the albums offered and left unticked refused, so
 * that no follow adds them later, and an entry of History.  Nothing here asks MusicBrainz:
 * the albums' releases are fetched afterwards by jobs, and the follow is
 * first read by the refresh.  Refused with %AXIS_MUSIC_ERROR_EXISTS when
 * the artist is followed, %AXIS_MUSIC_ERROR_INVALID for Various Artists, for
 * a type, profile or folder that is not one, and for a pick that is not an
 * album of the artist.  *@added: the picks that were not managed already.
 * Blocks. */
gboolean
axis_music_follow_start(
	AxisMusic                  *self,
	const AxisMusicFollowSpec  *spec,
	const gchar                *user,
	gint64                     *follow_id,
	guint                      *added,
	GError                    **error
);

typedef struct
{
	gint64  album_id;
	gchar  *label;		/* "Tidewater Almanac by Bo Sample" */
	gchar  *why;		/* (nullable) why it was not removed */
} AxisMusicFollowAlbum;

void
axis_music_follow_album_free(AxisMusicFollowAlbum *album);

/**
 * AxisMusicFollowPlan:
 * @follow: the follow
 * @removable: (element-type AxisMusicFollowAlbum): the albums it added that
 *   have no file and no download under way: what the second way of stopping
 *   removes
 * @with_files: the albums it added that have a file (never removed)
 * @downloading: the albums it added with no file yet but a download sent or
 *   waiting to be imported (not removed either)
 * @originals: what becomes of the originals that Fix tags keeps of @removable;
 *   %NULL: it keeps none
 *
 * What stopping a follow does, for its confirmation pages.
 */
typedef struct
{
	AxisMusicFollow *follow;
	GPtrArray       *removable;
	guint            with_files;
	guint            downloading;
	gchar           *originals;
} AxisMusicFollowPlan;

void
axis_music_follow_plan_free(AxisMusicFollowPlan *plan);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisMusicFollowPlan, axis_music_follow_plan_free)

/* *@plan is %NULL when the artist is not followed. */
gboolean
axis_music_follow_plan(
	AxisMusic             *self,
	gint64                 artist_id,
	AxisMusicFollowPlan  **plan,
	GError               **error
);

/* Ends the follow of @artist_id; the albums it added stay.  With @remove,
 * of the albums @listed (album ids: those the confirmation listed), each
 * that is still one the follow added and has no file and no download under
 * way is removed too, as a person removes an album (so no follow adds it
 * again), its row locked before it is weighed so that a file or a download
 * that comes meanwhile is not lost; no other album is.  No file is
 * touched.  *@removed: how many albums were removed; *@kept (element-type
 * AxisMusicFollowAlbum): those listed that were not, each with why.
 * Blocks. */
gboolean
axis_music_follow_stop(
	AxisMusic     *self,
	gint64         artist_id,
	gboolean       remove,
	const GArray  *listed,
	const gchar   *user,
	guint         *removed,
	GPtrArray    **kept,
	GError       **error
);

/* Of @titles (AxisMetaTitle, the stored albums of the artist @artist_id),
 * those a person said no to, which no follow adds: *@refused maps the
 * title's id (gint64) to "removed" or "unticked".  One is refused by any of
 * its MusicBrainz ids, or as the same album (its title as compared, its
 * type group and its year) as one of the artist's refused ones.  Blocks. */
gboolean
axis_music_follow_refused(
	AxisMusic         *self,
	gint64             artist_id,
	const GPtrArray   *titles,
	GHashTable       **refused,
	GError           **error
);

/**
 * AxisMusicRefreshReport:
 * @following: the follows
 * @due: those that were due and within this run's share of the day
 * @read: those read
 * @added: the albums added
 * @failed: the reads that failed for their artist, which count against
 *   their follows
 * @cut: the reads left for later because the share of the hour was used,
 *   or the run's time
 * @stopped: the run ended early because MusicBrainz asked to be left
 *   alone, was not asked (off, or held after its failures), or did not
 *   answer the reads of several follows in a row (it counts against none
 *   of them)
 * @requests: the requests the run sent
 */
typedef struct
{
	guint  following;
	guint  due;
	guint  read;
	guint  added;
	guint  failed;
	guint  cut;
	gboolean stopped;
	guint  requests;
} AxisMusicRefreshReport;

/* What the job music.refresh_follows does: reads the follows that are due,
 * the least recently read first (a read that failed for its artist counts
 * as its turn), a day's share of them in each run, and adds the albums of
 * the list each read found.  A read that fails for its artist counts
 * against its follow, and the run goes on to the next: one more than the
 * share when it is the last, so that another read tells whether
 * MusicBrainz answers.  It sends at most music.provider_share of
 * MusicBrainz's requests in an hour, counting what the last hour's runs
 * sent (kept in the database, so that a restart does not forget it).
 * Blocks. */
gboolean
axis_music_run_refresh_follows(
	AxisMusic               *self,
	GCancellable            *cancellable,
	AxisMusicRefreshReport  *report,
	GError                 **error
);

/* For tests: MusicBrainz's requests in an hour that the share is a part of
 * (0: %AXIS_MUSIC_PROVIDER_HOUR). */
void
axis_music_set_provider_hour(
	AxisMusic *self,
	guint      requests
);

/* For tests: called on the refresh's thread after the list of the follow
 * @follow_id was read and before its albums are added (%NULL: none). */
typedef void (*AxisMusicFollowHook)(AxisMusic *self, gint64 follow_id, gpointer data);

void
axis_music_set_follow_hook(
	AxisMusic            *self,
	AxisMusicFollowHook   hook,
	gpointer              data
);

/* For tests: called by Delete this copy and by Remove and recycle its files
 * once "Get this album" is off and that is committed, before the transaction
 * that moves the files begins (%NULL: none). */
typedef void (*AxisMusicMovingHook)(AxisMusic *self, gint64 album_id, gpointer data);

void
axis_music_set_moving_hook(
	AxisMusic            *self,
	AxisMusicMovingHook   hook,
	gpointer              data
);

/* ── Searches (stage 1b; axis-music-search.c) ───────────────────── */

/* Whether this Axis searches for music (it has indexers and download
 * clients to search and send with). */
gboolean
axis_music_searches(AxisMusic *self);

/* The acquisition layer's owner of albums, and its decision's words for the
 * shared pages of a manual search. */
const AxisAcquireOwnerInfo *
axis_music_acquire_info(void);

const AxisAcquireOwnJudge *
axis_music_judge_info(void);

/* The layer for albums (%NULL when it does not search: no indexers or no
 * download clients). */
AxisAcquire *
axis_music_get_acquire(AxisMusic *self);

/**
 * axis_music_run_search:
 * @cause: "scheduled", "manual" (Search now), "list" (a manual search, which
 *   grabs nothing), "retry" or "added"
 *
 * One search of an album, as the music.search job runs it.  Every one but a
 * manual search counts: from the %AXIS_MUSIC_SEARCHES_BEFORE_ATTENTION th in
 * a row without an acceptable release the album needs attention and is
 * searched once a week; a grab starts the count again.  The first search of
 * an album starts its profile's wait for a preferred format.
 */
gboolean
axis_music_run_search(
	AxisMusic                *self,
	gint64                    album_id,
	const gchar              *cause,
	const gchar              *user,
	GCancellable             *cancellable,
	AxisAcquireSearchReport  *report,
	GError                  **error
);

/* The album's latest manual search once Soulseek's answer to it came or never
 * will: the list says what became of it, and keeps all else that it has.
 * Nobody is asked, neither Soulseek nor an indexer. */
gboolean
axis_music_run_list_again(
	AxisMusic  *self,
	gint64      album_id,
	GError    **error
);

/* What the music.follow job does: the acquisition layer's follow-up of the
 * albums' grabs.  A completed download stays open, To import, until stage
 * 1c. */
gboolean
axis_music_run_follow(
	AxisMusic                *self,
	AxisAcquireFollowReport  *report,
	GError                  **error
);

/**
 * AxisMusicScheduleReport:
 * @due: the albums whose next search had come, on a usable volume
 * @queued: the searches queued (at most music.searches_per_run)
 */
typedef struct
{
	guint due;
	guint queued;
} AxisMusicScheduleReport;

/* The scheduler (music.schedule): of the wanted albums that are out, have
 * a Music folder on a usable volume, nothing in flight and no search in
 * hand, and whose next search has come, the never searched first, then the
 * least recently searched; at most music.searches_per_run.  None is
 * searched when it is added: it waits for the next run. */
gboolean
axis_music_run_schedule(
	AxisMusic                *self,
	AxisMusicScheduleReport  *report,
	GError                  **error
);

/**
 * axis_music_still_needed:
 * @by_hand: a person asked for the album themselves: only an album with no
 *   Music folder (or none at all) is not searched for
 * @why: (out): %NULL when it still needs something; else why it is not
 *   searched for now, in the words of a search that is skipped (static)
 *
 * Whether the album still needs anything that a search can find: the
 * conditions under which a search of it asks anyone, for every other job
 * that asks or fetches for it.
 */
gboolean
axis_music_still_needed(
	AxisMusic    *self,
	gint64        album_id,
	gboolean      by_hand,
	const gchar **why,
	GError      **error
);

/* The same for what is fetched for the album's open grab @grab_id, which is not
 * in its own way. */
gboolean
axis_music_still_needed_for(
	AxisMusic    *self,
	gint64        album_id,
	gint64        grab_id,
	gboolean      by_hand,
	const gchar **why,
	GError      **error
);

/**
 * AxisMusicAsked:
 * @AXIS_MUSIC_ASKED_QUEUED: a search was queued
 * @AXIS_MUSIC_ASKED_IN_HAND: one of its kind is queued or running already
 * @AXIS_MUSIC_ASKED_RECENT: one of its kind ended less than
 *   AXIS_ACQUIRE_SEARCH_AGAIN_S ago (nothing new)
 */
typedef enum
{
	AXIS_MUSIC_ASKED_QUEUED,
	AXIS_MUSIC_ASKED_IN_HAND,
	AXIS_MUSIC_ASKED_RECENT
} AxisMusicAsked;

/* An administrator's Search now (@list %FALSE) or manual search (%TRUE).
 * Search now on an album whose search is queued already, by the schedule
 * say, makes that one the person's: its priority, its cause "manual" and
 * @user.  One that runs is left as it is. */
gboolean
axis_music_ask_search(
	AxisMusic       *self,
	gint64           album_id,
	gboolean         list,
	const gchar     *user,
	AxisMusicAsked  *asked,
	GError         **error
);

/* The album's last search of a kind (@list: a manual search) with its
 * releases and their verdicts, the blocklist as it is now; *@search %NULL
 * when none; *@running whether one of the kind is queued or running. */
gboolean
axis_music_get_search(
	AxisMusic              *self,
	gint64                  album_id,
	gboolean                list,
	AxisAcquireSearchInfo **search,
	GPtrArray             **candidates,
	gboolean               *running,
	GError                **error
);

/* The album's blocklist (AxisAcquireBlock), newest first. */
gboolean
axis_music_blocklist(
	AxisMusic   *self,
	gint64       album_id,
	GPtrArray  **blocks,
	GError     **error
);

/* Takes the entry @entry_id off the album's blocklist (Not found when it is
 * not one of its). */
gboolean
axis_music_unblock(
	AxisMusic    *self,
	gint64        album_id,
	gint64        entry_id,
	const gchar  *user,
	GError      **error
);

/* A manual search's grab, grab by force and block (the shared pages',
 * web/axis-web-manual.h), in the album's words. */
gboolean
axis_music_hand_preview(
	AxisMusic                *self,
	gint64                    album_id,
	gint64                    candidate_id,
	AxisAcquireHandPreview  **preview,
	GError                  **error
);

gboolean
axis_music_grab_by_hand(
	AxisMusic                   *self,
	gint64                       album_id,
	gint64                       candidate_id,
	const AxisAcquireHandTicks  *ticks,
	const gchar                 *user,
	AxisAcquireHandGrabbed      *grabbed,
	AxisAcquireGrabResult       *result,
	GError                     **error
);

gboolean
axis_music_force_preview(
	AxisMusic                *self,
	gint64                    album_id,
	gint64                    candidate_id,
	AxisAcquireHandPreview  **preview,
	GError                  **error
);

gboolean
axis_music_grab_by_force(
	AxisMusic                    *self,
	gint64                        album_id,
	gint64                        candidate_id,
	const AxisAcquireForceTicks  *ticks,
	const gchar                  *user,
	AxisAcquireHandGrabbed       *grabbed,
	AxisAcquireGrabResult        *result,
	GError                      **error
);

gboolean
axis_music_block_candidate(
	AxisMusic    *self,
	gint64        album_id,
	gint64        candidate_id,
	const gchar  *user,
	GError      **error
);

/* ── The music already in a Music folder (stage 4) ──────────────── */

/*
 * Recognition (axis-music-identify.c; design.md section 11): the audio
 * files of each Music library folder of the mode Keep are grouped into
 * album folders (disc folders joined) and folders of songs on their own,
 * read once for each name, size and inode through a read guard, and
 * matched to MusicBrainz's albums in the background lane.  Nothing on disk
 * is written.  A folder recognized for sure adds its album with its switch
 * off; one Axis is unsure of waits for a person on Music on disk.
 */
#define AXIS_MUSIC_IDENTIFY_KIND          "music.identify"
#define AXIS_MUSIC_IDENTIFY_SCHEDULE      "music.identify"
#define AXIS_MUSIC_IDENTIFY_INTERVAL_S    60
#define AXIS_MUSIC_IDENTIFY_KEY           "music.identify"
/* A run's bounds: so that a job of a person's on the metadata queue (an
 * album's releases) waits at most about this long behind it. */
#define AXIS_MUSIC_IDENTIFY_RUN_S         30
#define AXIS_MUSIC_IDENTIFY_RUN_FOLDERS   25
/* No look-up starts in the last this many seconds of a run's
 * AXIS_MUSIC_IDENTIFY_RUN_S (in proportion, for a shorter run): four of
 * MusicBrainz's requests, so that the last one ends about when the run does.
 * The run's end never cuts a request. */
#define AXIS_MUSIC_IDENTIFY_ROOM_S        5
/* When MusicBrainz asks this address to slow down for a folder (a 429, or a
 * 503 whose zone or wait is not a busy service's, again after the wait it
 * asked for: axis_meta_musicbrainz_is_busy()), the run waits
 * this long more, twice as long each further time in a row, at most
 * AXIS_MUSIC_IDENTIFY_SLOW_MAX_S, and asks again for the same folder; one
 * the run's time does not leave room for stays as it was, and the next run
 * starts with it. */
#define AXIS_MUSIC_IDENTIFY_SLOW_S        2
#define AXIS_MUSIC_IDENTIFY_SLOW_MAX_S    16
/* After MusicBrainz could not be asked, or a file of it opened, a folder
 * waits this long, twice as long after each further try that failed (at
 * most a day). */
#define AXIS_MUSIC_IDENTIFY_RETRY_S       600
/* After this many tries in a row that failed, a folder whose files could
 * not all be opened is matched with those that could, and one MusicBrainz
 * could not answer for is not recognized, with the problem. */
#define AXIS_MUSIC_IDENTIFY_ATTEMPTS      5
/* The most candidates a folder that waits is asked between. */
#define AXIS_MUSIC_IDENTIFY_CANDIDATES    5

/* The probe that reads the files (not owned); without one, recognition
 * reads nothing. */
void
axis_music_set_probe(
	AxisMusic *self,
	AxisProbe *probe
);

/* For tests: how long one run of recognition may take, in milliseconds
 * (0: AXIS_MUSIC_IDENTIFY_RUN_S). */
void
axis_music_set_identify_run_ms(
	AxisMusic *self,
	guint      ms
);

/* For tests: the run's first pause after MusicBrainz asked Axis to slow
 * down, in milliseconds (0: AXIS_MUSIC_IDENTIFY_SLOW_S seconds); it grows as
 * that does. */
void
axis_music_set_identify_slow_ms(
	AxisMusic *self,
	guint      ms
);

/**
 * AxisMusicIdentifyReport:
 * @grouped: library folders whose folders were grouped again
 * @read: folders whose files were read; @looked: folders matched
 * @sure, @asked, @not_recognized: what the folders matched came to
 * @recorded: folders recognized before for which how their release was
 *   chosen was recorded (only by a run that had none to read or match)
 * @away: MusicBrainz did not answer, or was held back after its failures:
 *   the rest waits
 * @busy: MusicBrainz was busy with everyone's requests until the run's time
 *   was up: the folder it was at stays as it was, the next run's first
 * @slowed: MusicBrainz asked this address to slow down past the run's time:
 *   likewise
 * @yielded: the run gave the metadata queue up to a job that waited there
 * @sent: the requests the run sent; @answered, @turned_away: of them, those that MusicBrainz answered, and
 *   those it turned away because it was busy
 * @in_tries: the last folder's second tries (recognition's rule 6) were not done when its look ended
 */
typedef struct
{
	guint    grouped;
	guint    read;
	guint    looked;
	guint    sure;
	guint    asked;
	guint    not_recognized;
	guint    recorded;
	gboolean away;
	gboolean busy;
	gboolean slowed;
	gboolean yielded;
	guint    sent;
	guint    unconnected;	/* of @sent: failed for want of a connection */
	guint    answered;
	guint    turned_away;
	gboolean in_tries;
} AxisMusicIdentifyReport;

/* The run in one line, as its job and the log say it (transfer full). */
gchar *
axis_music_identify_said(const AxisMusicIdentifyReport *report);

/* One run of the job: the library folders whose last complete scan is new
 * grouped again, then folders read and matched within the run's bounds. */
gboolean
axis_music_identify_run(
	AxisMusic                *self,
	GCancellable             *cancellable,
	AxisMusicIdentifyReport  *report,
	GError                  **error
);

/* What Music on disk shows at its top. */
typedef struct
{
	gint64 albums;		/* album folders */
	gint64 looked;		/* of them, looked at */
	gint64 sure;
	gint64 asked;
	gint64 not_recognized;
	gint64 songs;		/* folders of songs on their own */
	gint64 song_files;
	gint64 roots;		/* Music folders of the mode Keep */
	gint64 unscanned;	/* of them, never scanned completely */
	gint64 proposed;	/* of @asked, those with one album proposed */
} AxisMusicDiskProgress;

gboolean
axis_music_disk_progress(
	AxisMusic              *self,
	AxisMusicDiskProgress  *progress,
	GError                **error
);

/* An album a folder that waits may be. */
typedef struct
{
	gint64  title_id;
	gchar  *label;		/* "Copperfen Nights (2019) by Bo Sample" */
	gchar  *note;		/* (nullable) its kind, its artist's disambiguation */
} AxisMusicDiskCandidate;

/**
 * AxisMusicDiskUnit:
 * @kind: "album" or "songs"
 * @shown: the folder in words, valid text
 * @state: "pending", "sure", "asked" or "not_recognized"; @code, @reason:
 *   why, in a code and a sentence (nullable)
 * @read_artist, @read_album: what its files' tags say (nullable)
 * @name_artist, @name_album: what its folders' names say (nullable)
 * @album_id: the album it was recognized as, 0 for none; @album_label
 * @candidates: (element-type AxisMusicDiskCandidate)
 * @person: a person's answer or search waits for the job
 * @answer_label: (nullable) the album a person said it is, until the job acts
 * @decided_by: (nullable) who answered
 * @problem: (nullable) why a folder that is not looked at yet waits (a
 *   file that could not be opened, MusicBrainz that did not answer); @waits:
 *   it is not tried again before a while
 */
typedef struct
{
	gint64     id;
	gint64     root_id;
	gchar     *root_name;
	gchar     *kind;
	gchar     *shown;
	gint       files;
	gchar     *state;
	gchar     *code;
	gchar     *reason;
	gchar     *read_artist;
	gchar     *read_album;
	gchar     *name_artist;
	gchar     *name_album;
	gint64     album_id;
	gchar     *album_label;
	gchar     *answer_label;
	GPtrArray *candidates;
	gboolean   person;
	gchar     *decided_by;
	gchar     *problem;
	gboolean   waits;
} AxisMusicDiskUnit;

void
axis_music_disk_unit_free(AxisMusicDiskUnit *unit);

/* The folders of @state ("asked", "sure", "not_recognized", "pending"; or
 * the one @unit_id, whatever its state), by path, from @offset.  @also: a
 * folder that stands in its place among them whatever its state (0: none), so
 * that the page of a folder just answered is the page it was answered on. */
gboolean
axis_music_disk_list(
	AxisMusic    *self,
	const gchar  *state,
	gint64        unit_id,
	gint64        also,
	guint         offset,
	guint         limit,
	GPtrArray   **units,
	gint64       *total,
	GError      **error
);

/* A person's answer to a folder that waits: @title_id one of its
 * candidates, or 0 for "It is none of these".  Refused
 * (%AXIS_MUSIC_ERROR_EXPIRED) when the folder no longer waits, and
 * (%AXIS_MUSIC_ERROR_INVALID) for an album that is not one of its answers.
 * Writes the database only: the job acts on it, and is queued. */
gboolean
axis_music_disk_answer(
	AxisMusic    *self,
	gint64        unit_id,
	gint64        title_id,
	const gchar  *user,
	GError      **error
);

/* An album that a person found by a search of their own and chose for a folder
 * that waits, or that was not recognized: it becomes one of the albums the
 * folder may be, so that axis_music_disk_answer() takes it like any other.
 * Refused (%AXIS_MUSIC_ERROR_EXPIRED) for a folder in another state. */
gboolean
axis_music_disk_offer(
	AxisMusic    *self,
	gint64        unit_id,
	gint64        title_id,
	GError      **error
);

/**
 * AxisMusicDiskProposal:
 * @unit_id, @title_id: a folder that waits, and the one album asked about
 * @shown, @label: both in words
 * @reason: (nullable): the question, as the folder's card has it
 * @files: its audio files
 * @songs: with @weighed, how many of them a yes links to the album's songs
 * @weighed: Axis has the album's releases stored and compared them
 * @weak: the files do not fit the album cleanly, or their tags name another
 *   edition or another album
 */
typedef struct
{
	gint64    unit_id;
	gint64    title_id;
	gchar    *shown;
	gchar    *label;
	gchar    *reason;
	gint      files;
	guint     songs;
	gboolean  weighed;
	gboolean  weak;
} AxisMusicDiskProposal;

void
axis_music_disk_proposal_free(AxisMusicDiskProposal *proposal);

/* The folders that wait with one album proposed: those of @ids, or every one
 * (%NULL), without those of @except (nullable), by path, at most @limit;
 * *@total counts them all (0 when none is given back).  With @weigh each is
 * compared with its album from what is stored: MusicBrainz is asked nothing. */
gboolean
axis_music_disk_proposals(
	AxisMusic     *self,
	const GArray  *ids,
	const GArray  *except,
	guint          limit,
	gboolean       weigh,
	GPtrArray    **proposals,
	gint64        *total,
	GError       **error
);

/* The folders @ids in words, by id (gint64 *); one that is gone is left out. */
gboolean
axis_music_disk_names(
	AxisMusic     *self,
	const GArray  *ids,
	GHashTable   **names,
	GError       **error
);

/* "Search for its album" of a folder that was not recognized (or waits):
 * the job searches MusicBrainz for @album (by @artist, nullable) as a
 * person's search, first, and is queued.  Writes the database only. */
gboolean
axis_music_disk_search(
	AxisMusic    *self,
	gint64        unit_id,
	const gchar  *artist,
	const gchar  *album,
	const gchar  *user,
	GError      **error
);

/* An album that has some of its songs and lacks others (Missing songs).
 * (Stage 4.)  For the albums of @ids (the confirmation) also where their
 * songs go: the album's folder in words (nullable), whether it holds songs
 * of the person's (then they go beside those), the person's other folders
 * that hold songs of it (in words), the titles it lacks and those it has,
 * and the token of its folders that a confirmation posts back
 * (axis_music_missing_consent()). */
typedef struct
{
	gint64     album_id;
	gchar     *label;		/* "Copperfen Nights by Bo Sample" */
	gint64     title_id;
	gint       songs;
	gint       tracks;
	gboolean   get_missing;
	gchar     *folder;
	gboolean   folder_person;
	GPtrArray *others;
	GPtrArray *lacking;
	GPtrArray *having;
	gchar     *token;
} AxisMusicMissing;

void
axis_music_missing_free(AxisMusicMissing *missing);

/* The albums that lack at most @most songs (0: any number) and have at
 * least one, the fewest missing first; or only those of @ids (nullable,
 * element-type gint64), whatever they lack. */
gboolean
axis_music_missing_list(
	AxisMusic    *self,
	gint          most,
	const GArray *ids,
	guint         offset,
	guint         limit,
	GPtrArray   **albums,
	gint64       *total,
	GError      **error
);

/* (Stage 4.)  "Get the missing songs" confirmed for album @album_id on a
 * page that named its folders (@token, AxisMusicMissing.token): recorded
 * (music_album.missing_folders, the album's folder first) when the album's
 * folder holds songs of the person's, so that an import of its songs files
 * beside them without asking while those are its folders; cleared
 * otherwise.  %AXIS_MUSIC_ERROR_EXPIRED, writing nothing, when the folders
 * are not those any more.  Writes the database only. */
gboolean
axis_music_missing_consent(
	AxisMusic    *self,
	gint64        album_id,
	const gchar  *token,
	const gchar  *user,
	GError      **error
);

/* ── The import folder and duplicates (stage 4's second part) ───── */

/*
 * The import folder (axis-music-import-folder.c; design.md section 11, "The
 * import folder"): a library folder for Music of the kind Import.  Each name
 * at its top (an album's folder, or a file on its own) is looked at every
 * minute; once it has stayed unchanged for AXIS_MUSIC_IMPORT_SETTLE_S, its
 * hostile cases are judged, its audio files read and recognized by the
 * rules of Music on disk, and an album recognized for sure is filed by the
 * import of a download (an import of the kind "folder", which moves the
 * files): the same checks, the same naming and the same question before
 * filing among a person's own songs.  Anything less waits on the Import
 * folder page under Music, with one notice for each that waits.
 */
#define AXIS_MUSIC_IMPORT_FOLDER_KIND       "music.import-folder"
#define AXIS_MUSIC_IMPORT_FOLDER_SCHEDULE   "music.import-folder"
#define AXIS_MUSIC_IMPORT_FOLDER_INTERVAL_S 60
#define AXIS_MUSIC_IMPORT_FOLDER_KEY        "music.import-folder"
#define AXIS_MUSIC_IMPORT_FOLDER_PATH       "/music/import-folder"
#define AXIS_MUSIC_IMPORT_SETTLE_S          120
/* The most audio files one album's folder may hold (more: it waits). */
#define AXIS_MUSIC_IMPORT_SONGS_MAX         200

typedef struct
{
	guint folders;		/* import folders looked at */
	guint opened;		/* albums whose import was opened */
	guint filed;		/* imports that ended filed */
	guint waiting;		/* names that wait for a person now */
	guint cleaned;		/* files sent to the recycle folder after filing */
} AxisMusicImportFolderReport;

/* One run of the job: every import folder of Music looked at once. */
gboolean
axis_music_import_folder_run(
	AxisMusic                    *self,
	GCancellable                 *cancellable,
	AxisMusicImportFolderReport  *report,
	GError                      **error
);

/* For tests: how long a name must stay unchanged, in milliseconds (-1: the
 * default). */
void
axis_music_set_import_settle_ms(
	AxisMusic *self,
	gint       ms
);

/* For tests: the entries one look at an import folder reads at most (0: the
 * bound, AXIS_IMPORT_WATCH_MAX_ENTRIES). */
void
axis_music_set_import_look_max(
	AxisMusic *self,
	guint      entries
);

/**
 * AxisMusicImportFolderChoices:
 * @dest_root_id: the Music folder (of the kind Keep) an album it adds files
 *   into; 0 for none yet
 * @profile_id: the profile of an album it adds; 0 for the default one
 * @add_albums: an album that is not in Axis is added with its switch off
 *   (else it waits for a person's Add the album and file it)
 * @cleanup: once an album is filed and no audio file is left in its
 *   folder, the files left in it go to the recycle folder of the disk and
 *   the folders left empty are removed
 * @tags: "Tag what this folder brings in" (off by default): each song it
 *   files is written with the album's facts from MusicBrainz, as a
 *   download's is at import; off, it is filed byte for byte as it was put
 *   there.  The folder's own choice, whatever "Write tags at import" says.
 */
typedef struct
{
	gint64   dest_root_id;
	gint64   profile_id;
	gboolean add_albums;
	gboolean cleanup;
	gboolean tags;
} AxisMusicImportFolderChoices;

gboolean
axis_music_import_folder_save(
	AxisMusic                          *self,
	gint64                              root_id,
	const AxisMusicImportFolderChoices *choices,
	const gchar                        *user,
	GError                            **error
);

typedef enum
{
	AXIS_MUSIC_DROP_ANSWER,		/* it is the album @title_id */
	AXIS_MUSIC_DROP_ADD,		/* add the album it is, and file it */
	AXIS_MUSIC_DROP_FILE,		/* the import's question answered: @how, @question */
	AXIS_MUSIC_DROP_AGAIN,		/* look at it again */
	AXIS_MUSIC_DROP_LEAVE		/* leave it there: no notice, nothing filed */
} AxisMusicDropAction;

/* A person's answer about what was put into an import folder, refused with
 * %AXIS_MUSIC_ERROR_REFUSED when it is not one its state offers, and
 * %AXIS_MUSIC_ERROR_EXPIRED when the question changed since the page was
 * shown.  The job is queued. */
gboolean
axis_music_drop_act(
	AxisMusic            *self,
	gint64                drop_id,
	AxisMusicDropAction   action,
	gint64                title_id,
	const gchar          *how,
	const gchar          *question,
	const gchar          *user,
	GError              **error
);

/* One name in an import folder, for its page. */
typedef struct
{
	gint64     id;
	gchar     *shown;		/* its name, as shown */
	gboolean   is_folder;
	gchar     *state;		/* settling, waiting, importing, filed, left */
	gchar     *code;		/* why it waits */
	gchar     *reason;
	guint      files;
	guint      songs;
	guint64    size;
	gint64     title_id;
	gchar     *title_label;	/* "Copperfen Nights by Bo Sample" */
	gint64     album_id;
	GArray    *candidates;	/* gint64 meta_title ids */
	GPtrArray *candidate_labels;
	gint64     import_id;
	gchar     *import_reason;	/* the import's blocker's code, while blocked */
	gchar     *question;	/* the token of the import's question */
	gchar     *import_state;	/* its import's state (waiting, running...), %NULL for none */
} AxisMusicDrop;

void
axis_music_drop_free(AxisMusicDrop *drop);

typedef struct
{
	gint64     root_id;
	gchar     *name;
	gint64     dest_root_id;
	gint64     profile_id;
	gboolean   add_albums;
	gboolean   cleanup;
	gboolean   tags;		/* Tag what this folder brings in */
	gboolean   chosen;		/* its choices were saved once, by a person */
	GPtrArray *drops;		/* AxisMusicDrop: waiting first */
	guint      total;		/* the names it holds, of which @drops are the first */
} AxisMusicImportFolder;

void
axis_music_import_folder_free(AxisMusicImportFolder *folder);

/* The import folders of Music and what is in each (at most 200 names of
 * each, those that wait first). */
gboolean
axis_music_import_folders(
	AxisMusic   *self,
	GPtrArray  **folders,
	GError     **error
);

/* Duplicates (axis-music-duplicates.c; design.md section 11, "Duplicates"):
 * the copies of one album in the library, the album's own and each folder
 * recognized as a second copy of it.  Nothing is ever chosen for a person. */
typedef struct
{
	gchar     *key;		/* "u<unit id>", or "a" for the album's songs */
	gchar     *root_name;
	gchar     *folder;		/* shown */
	gchar     *formats;		/* "FLAC", "FLAC, MP3" */
	guint      songs;		/* its audio files */
	guint      matched;		/* of them, files matched to a track of the album */
	guint      unmatched;	/* of them, files Axis did not match to a track */
	GPtrArray *unmatched_names;
	guint64    size;
	gboolean   own;		/* the album's own copy (its songs are linked) */
	gchar     *reason;		/* what recognition said of it */
	gchar     *files_digest;	/* of its files as they are, and of @lost */
	gchar     *places;		/* of its files' places, inodes, sizes and modification times */
	gchar     *digest;		/* of all that Delete this copy's page states: what a person confirms */
	gboolean   switch_off;	/* deleting it switches "Get this album" off: a song of it is in no copy
						 * that stays and is recognized for sure once this one is gone */
	GPtrArray *names;		/* the names of the files Delete this copy moves */
	GPtrArray *lost;		/* the songs only this copy holds, by title */
	GArray    *lost_ids;	/* gint64: their recordings, in the same order */
} AxisMusicCopy;

typedef struct
{
	gint64     album_id;
	gchar     *label;
	gchar     *signature;	/* of the copies, for Keep both */
	gint64     retention_s;	/* how long the recycle folder keeps a file, as @digest has it */
	GPtrArray *copies;		/* AxisMusicCopy */
} AxisMusicCopies;

void
axis_music_copies_free(AxisMusicCopies *copies);

/* The albums that have two copies or more, that a person did not keep
 * both of as they are (at most 300); or with @album_id one album's
 * copies, kept or not. */
gboolean
axis_music_copies_list(
	AxisMusic   *self,
	gint64       album_id,
	GPtrArray  **albums,
	GError     **error
);

/* Delete this copy: the audio files of the copy @key moved into the
 * recycle folder of its disk (all of the album's own copy; of a second copy,
 * those matched to a track of the album), while all that its page states is
 * as @digest says (AXIS_MUSIC_ERROR_EXPIRED otherwise) and another copy
 * stays.  Refused, nothing moved, while an import or a grab of the album is
 * open, when a file that goes is not where the index has it, and when a song
 * of a copy that stays is not on the disk, readable, as the index records it.
 * Unless each of its songs is in another copy that stays recognized for sure
 * (@switch_off), "Get this album" is off, and that committed, before the
 * first file moves.  Once the own copy is gone, its
 * second copies are recognized again first.  When the transaction is lost
 * after files moved, all of it is recorded again on other connections; what
 * could not be is said by the error (%AXIS_MUSIC_ERROR_FAILED), as is a stop
 * part-way.  *@moved: how many files went. */
gboolean
axis_music_copy_delete(
	AxisMusic    *self,
	gint64        album_id,
	const gchar  *key,
	const gchar  *digest,
	const gchar  *user,
	guint        *moved,
	GError      **error
);

/* Keep both: the album is no longer listed while its copies are as
 * @signature says. */
gboolean
axis_music_copies_keep(
	AxisMusic    *self,
	gint64        album_id,
	const gchar  *signature,
	const gchar  *user,
	GError      **error
);

/* (Stage 8.)  The job that asks Soulseek (axis-music-soulseek.h), on a queue
 * of its own, and the sweep that starts it again when nothing queued it. */
#define AXIS_MUSIC_SOULSEEK_KIND             "music.soulseek"
#define AXIS_MUSIC_SOULSEEK_QUEUE            "music.soulseek"
#define AXIS_MUSIC_SOULSEEK_ATTEMPTS         3
#define AXIS_MUSIC_SOULSEEK_SWEEP_KIND       "music.soulseek-sweep"
#define AXIS_MUSIC_SOULSEEK_SWEEP_SCHEDULE   "music.soulseek-sweep"
#define AXIS_MUSIC_SOULSEEK_SWEEP_INTERVAL_S (15 * 60)

G_END_DECLS

#endif /* AXIS_MUSIC_H */
