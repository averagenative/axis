/*
 * axis-music.c - the Music module: its settings, its lifetime, the albums a
 * person manages and their states
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 1a.)  See axis-music.h.  Every function that
 * reads or writes the database blocks: the pages call them on a worker
 * thread (axis_music_web_dispatch()).
 */

#include "modules/music/axis-music-private.h"
#include "modules/music/axis-music-soulseek.h"
#include "modules/music/axis-music-assign.h"
#include "modules/music/axis-music-fix-private.h"
#include "modules/music/axis-music-move.h"

#include <stdio.h>
#include <string.h>

#include <json-glib/json-glib.h>

#include "acquire/axis-acquire.h"
#include "download/axis-download.h"
#include "indexer/axis-indexer.h"
#include "jobs/axis-job-builtin.h"
#include "jobs/axis-job-context.h"
#include "jobs/axis-job-error.h"
#include "jobs/axis-job-lifecycle.h"
#include "jobs/axis-job-registry.h"
#include "meta/axis-meta-book.h"
#include "quality/axis-quality-store.h"
#include "release/axis-release.h"

G_DEFINE_QUARK(axis-music-error-quark, axis_music_error)

/* ── Settings ───────────────────────────────────────────────────── */

static const gchar *const naming_values[] = { "album-year", "artist-year-album", "year-album", "album", NULL };

static const gchar *const naming_labels[] = {
	"Artist/Album (Year)/NN - Title",
	"Artist/Artist -Year- Album/NN - Title",
	"Artist/Year - Album/NN - Title",
	"Artist/Album/NN - Title",
	NULL
};

/* Each choice written out for one made-up album. */
static const gchar *const naming_examples[] = {
	"Bo Sample/Copperfen Nights (2019)/03 - Example Light.flac",
	"Bo Sample/Bo Sample -2019- Copperfen Nights/03 - Example Light.flac",
	"Bo Sample/2019 - Copperfen Nights/03 - Example Light.flac",
	"Bo Sample/Copperfen Nights/03 - Example Light.flac",
	NULL
};

/* The kinds of source in their order (axis_acquire_kind_order_read()):
 * Usenet, then torrent by default (design.md, decision 19). */
static const gchar *const protocol_choices[] = { "usenet-torrent", "torrent-usenet", NULL };

/* The words the Settings page shows for the values above, in the same order. */
static const gchar *const protocol_labels[] = { "Usenet, then torrent", "Torrent, then Usenet", NULL };

static const AxisSettingInfo settings_table[] = {
	{ AXIS_MUSIC_SETTING_NAMING, AXIS_SETTING_CHOICE, "How albums are named",
	  "How Axis names an album's folder and its files in a Music folder. The choice applies to what Axis files from "
	  "then on: nothing already in a library is renamed or moved.", 0, "album-year", 0, 0, 0, 0, naming_values },
	{ AXIS_MUSIC_SETTING_DEFAULT_PROFILE, AXIS_SETTING_INTEGER, "Format profile of new albums",
	  "The format profile an album takes when none is chosen, by its number on Format profiles; 0 for the built-in "
	  "one that new albums take, MP3 first.", 0, "0", 0, G_MAXINT32, 0, 0, NULL },
	{ AXIS_MUSIC_SETTING_CONTACT, AXIS_SETTING_STRING, "Contact for MusicBrainz",
	  "An e-mail address or a web page by which MusicBrainz can reach the person who runs this Axis. Axis names it "
	  "in each request to MusicBrainz, as MusicBrainz's rules for programs ask; without one it names the Axis "
	  "project's address. It goes nowhere else.", 0, "", 0, 100, 0, 0, NULL },
	{ AXIS_MUSIC_SETTING_PER_RUN, AXIS_SETTING_INTEGER, "Album searches per 15-minute run",
	  "At most this many albums are searched for each time the scheduler runs (every 15 minutes), the least "
	  "recently searched first, so that the indexers are not hammered. An album you add is searched at the next run, "
	  "not at once.", 0, "5", 1, 100, 0, 0, NULL },
	{ AXIS_MUSIC_SETTING_FLOOR, AXIS_SETTING_DURATION, "Shortest time between two searches of an album",
	  "The scheduler does not search one album again sooner than this. Each search that grabs nothing doubles it, "
	  "up to the limit below. An album searched 20 times without an acceptable release needs attention and is "
	  "searched once a week.", 0, "6h", 3600, 7 * 86400, 0, 0, NULL },
	{ AXIS_MUSIC_SETTING_FLOOR_MAX, AXIS_SETTING_DURATION, "Longest time between two searches of an album",
	  "Where the doubling stops.", 0, "7d", 3600, 90 * 86400, 0, 0, NULL },
	{ AXIS_MUSIC_SETTING_GIVE_UP, AXIS_SETTING_DURATION, "Give up on a stalled album download after",
	  "A download that has not grown for this long is put on the album's blocklist, removed from its download client "
	  "with its data, and the next best release is sought. (The download client's own stall mark comes earlier.)", 0,
	  "6h", 600, 30 * 86400, 0, 0, NULL },
	{ AXIS_MUSIC_SETTING_PROTOCOL, AXIS_SETTING_CHOICE, "Prefer album releases from",
	  "Between two releases the format profile ranks equal (the same format, every disc named or not), the one from "
	  "the kind of source that comes first here is taken. It never makes Axis take a lower format.", 0,
	  "usenet-torrent", 0, 0, 0, 0, protocol_choices },
	{ AXIS_MUSIC_SETTING_RETENTION, AXIS_SETTING_INTEGER, "Usenet retention for album searches, in days",
	  "How long your Usenet provider keeps articles; an older Usenet release is rejected. 0: not known, nothing is "
	  "too old.", 0, "0", 0, 100000, 0, 0, NULL },
	{ AXIS_MUSIC_SETTING_TAGS_AT_IMPORT, AXIS_SETTING_BOOLEAN, "Write tags at import",
	  "On: each MP3 or FLAC song an import files gets its tags from MusicBrainz and the release it matched (titles, "
	  "artists, numbers, dates and MusicBrainz's ids), written by Axis into a new file that keeps every other byte of "
	  "the download's, and checked byte for byte before it is filed; a song that fails the check is filed as it came, "
	  "and the album's page says why. Ogg Vorbis, Opus and M4A songs are filed as they came. Off: every song is filed "
	  "as it came. An import never writes into a file that is already in a library.", 0, "true", 0, 0, 0, 0, NULL },
	/* (Not on the Settings page: Music settings leads to the page that says
	 * what switching it on permits.) */
	{ AXIS_MUSIC_SETTING_FIX_TAGS, AXIS_SETTING_BOOLEAN, "Fix tags",
	  "Whether Axis may write the tags of files that are already in a Music folder, through a plan that a person "
	  "reviewed and confirmed.", AXIS_SETTING_OWN_PAGE, "false", 0, 0, 0, 0, NULL },
	{ AXIS_MUSIC_SETTING_FIX_TAGS_KEEP, AXIS_SETTING_STRING_LIST, "Fields that Fix tags keeps in every album",
	  "What Fix tags leaves as it is in the files of every album, one on each line: title, artist, album_artist, album, "
	  "track, disc, date, original_date, release or compilation. Music settings has them as boxes to tick, and the "
	  "switch of Fix tags.", 0, "", 0,
	  AXIS_MUSIC_FIX_N_GROUPS, 0, 0, NULL },
	{ AXIS_MUSIC_SETTING_FIX_TAGS_ROOM_SHARE, AXIS_SETTING_INTEGER, "Share of a disk's free room for Fix tags' "
	  "originals, in percent",
	  "Fix tags keeps each original in the recycle folder of its disk for a while. This is the most of the disk's free "
	  "room, in percent, that those originals may take. The rest stays for imports.", 0, "50", 10, 90, 0, 0, NULL },
	{ AXIS_MUSIC_SETTING_FIX_TAGS_TRIED, AXIS_SETTING_STRING, "The first album that Fix tags wrote and a person checked",
	  NULL, AXIS_SETTING_OWN_PAGE, "", 0, 400, 0, 0, NULL },
	{ AXIS_MUSIC_SETTING_RENAME_ALBUMS, AXIS_SETTING_BOOLEAN, "Rename albums",
	  "Whether Axis may rename the files and folders of albums that are already in a Music folder, through a plan that a "
	  "person reviewed and confirmed.", AXIS_SETTING_OWN_PAGE, "false", 0, 0, 0, 0, NULL },
	{ AXIS_MUSIC_SETTING_SOULSEEK, AXIS_SETTING_BOOLEAN, "Search Soulseek",
	  "Whether Search now and Search by hand may ask Soulseek for an album, through the slskd that you run.",
	  AXIS_SETTING_OWN_PAGE, "false", 0, 0, 0, 0, NULL },
	{ AXIS_MUSIC_SETTING_SOULSEEK_SCHEDULE, AXIS_SETTING_BOOLEAN, "Search Soulseek on the schedule",
	  "Whether Axis may also ask Soulseek by itself for albums that it still looks for.", AXIS_SETTING_OWN_PAGE,
	  "false", 0, 0, 0, 0, NULL },
	{ AXIS_MUSIC_SETTING_SOULSEEK_HOUR, AXIS_SETTING_INTEGER, "Soulseek searches in an hour",
	  "The most searches of Soulseek in any 60 minutes. The schedule uses at most half of them.",
	  AXIS_SETTING_OWN_PAGE, "10", 1, 20, 0, 0, NULL },
	{ AXIS_MUSIC_SETTING_SOULSEEK_DAY, AXIS_SETTING_INTEGER, "Soulseek searches in a day",
	  "The most searches of Soulseek in a day (UTC). The schedule uses at most half of them.",
	  AXIS_SETTING_OWN_PAGE, "100", 1, 200, 0, 0, NULL },
	{ AXIS_MUSIC_SETTING_SOULSEEK_FETCHES, AXIS_SETTING_INTEGER, "Soulseek folders in a day",
	  "The most folders that Axis asks people on Soulseek for in a day (UTC). The schedule uses at most half of them.",
	  AXIS_SETTING_OWN_PAGE, "10", 1, 20, 0, 0, NULL },
	{ AXIS_MUSIC_SETTING_SOULSEEK_QUEUE, AXIS_SETTING_INTEGER, "Wait in a person's queue on Soulseek, in minutes",
	  "How long a folder may wait in the queue of the person who shares it, with no song coming, before Axis gives it up "
	  "and takes the next release.", AXIS_SETTING_OWN_PAGE, "120", 15, 720, 0, 0, NULL },
	{ AXIS_MUSIC_SETTING_SOULSEEK_RETRY, AXIS_SETTING_INTEGER, "Days before a failed Soulseek folder is tried again",
	  "How long a folder that failed by its person's fault is not taken again, and how long a person whose folders failed "
	  "three times is not asked.", AXIS_SETTING_OWN_PAGE, "7", 1, 90, 0, 0, NULL },
	{ AXIS_MUSIC_SETTING_PROVIDER_SHARE, AXIS_SETTING_INTEGER, "Share of MusicBrainz's requests for followed artists",
	  "The refresh of followed artists sends at most this many percent of the requests that MusicBrainz allows Axis "
	  "in an hour (2,880, one every 1.25 seconds), so that your searches and the recognition of your music go on while "
	  "it reads. "
	  "Half is enough for a few hundred followed artists.", 0, "50", 1, 100, 0, 0, NULL },
	{ NULL, 0, NULL, NULL, 0, NULL, 0, 0, 0, 0, NULL }
};

static gboolean
contact_validate(
	const gchar  *text,
	gchar       **reason
){
	if (axis_meta_contact_valid(text) || axis_meta_contact_web_valid(text))
		return TRUE;
	*reason = g_strdup("must be an e-mail address, or a web address that starts with https:// or http://, of "
		"printable characters without spaces, quotes, brackets, commas or semicolons");
	return FALSE;
}

const AxisSettingInfo *
axis_music_setting_table(void)
{
	axis_setting_set_choice_labels(AXIS_MUSIC_SETTING_NAMING, naming_labels);
	axis_setting_set_choice_labels(AXIS_MUSIC_SETTING_PROTOCOL, protocol_labels);
	return settings_table;
}

/* Whether @key is declared in the store (the module's table is added once
 * the registry's modules are). */
static gboolean
declared(
	AxisMusic   *self,
	const gchar *key
){
	return self->settings != NULL && axis_settings_lookup(self->settings, key, NULL) != NULL;
}

/* ── Naming ─────────────────────────────────────────────────────── */

const gchar *
axis_music_naming_value(AxisMusicNaming naming)
{
	g_return_val_if_fail((guint)naming < AXIS_MUSIC_N_NAMINGS, naming_values[0]);

	return naming_values[naming];
}

const gchar *
axis_music_naming_label(AxisMusicNaming naming)
{
	g_return_val_if_fail((guint)naming < AXIS_MUSIC_N_NAMINGS, naming_labels[0]);

	return naming_labels[naming];
}

const gchar *
axis_music_naming_example(AxisMusicNaming naming)
{
	g_return_val_if_fail((guint)naming < AXIS_MUSIC_N_NAMINGS, naming_examples[0]);

	return naming_examples[naming];
}

AxisMusicNaming
axis_music_naming_get(AxisMusic *self)
{
	g_autofree gchar *value = declared(self, AXIS_MUSIC_SETTING_NAMING) ?
		axis_settings_get_string(self->settings, AXIS_MUSIC_SETTING_NAMING) : NULL;
	guint i;

	for (i = 0; value != NULL && i < AXIS_MUSIC_N_NAMINGS; i++) {
		if (strcmp(value, naming_values[i]) == 0)
			return (AxisMusicNaming)i;
	}
	return AXIS_MUSIC_NAMING_ALBUM_YEAR;
}

gboolean
axis_music_tags_at_import(AxisMusic *self)
{
	return !declared(self, AXIS_MUSIC_SETTING_TAGS_AT_IMPORT) ||
		axis_settings_get_boolean(self->settings, AXIS_MUSIC_SETTING_TAGS_AT_IMPORT);
}

void
axis_music_set_tag_hooks_for_test(
	AxisMusic            *self,
	AxisMusicTagTamper    tamper,
	AxisMusicTagProgress  progress,
	gpointer              progress_data
){
	self->tag_tamper = tamper;
	self->tag_progress = progress;
	self->tag_progress_data = progress_data;
}

/* ── States ─────────────────────────────────────────────────────── */

static const gchar *const state_names[AXIS_ALBUM_N_STATES] = {
	"not_out_yet", "wanted", "searching", "queued", "downloading", "to_import", "waiting", "in_library", "partly", "attention",
	"not_wanted"
};

static const gchar *const state_labels[AXIS_ALBUM_N_STATES] = {
	"Not out yet", "Wanted", "Searching", "Waiting to download", "Downloading", "To import", "Waiting for you",
	"In library", "Partly in library", "Needs attention", "Not wanted"
};

const gchar *
axis_album_state_name(AxisAlbumState state)
{
	g_return_val_if_fail((guint)state < AXIS_ALBUM_N_STATES, "wanted");

	return state_names[state];
}

gboolean
axis_album_state_from_name(
	const gchar    *name,
	AxisAlbumState *state
){
	guint i;

	for (i = 0; name != NULL && i < AXIS_ALBUM_N_STATES; i++) {
		if (strcmp(name, state_names[i]) == 0) {
			*state = (AxisAlbumState)i;
			return TRUE;
		}
	}
	return FALSE;
}

const gchar *
axis_album_state_label(AxisAlbumState state)
{
	g_return_val_if_fail((guint)state < AXIS_ALBUM_N_STATES, "Wanted");

	return state_labels[state];
}

void
axis_album_facts_free(AxisAlbumFacts *facts)
{
	if (facts == NULL)
		return;
	g_free(facts->title);
	g_free(facts->artist);
	g_free(facts->release_date);
	g_free(facts->primary_type);
	g_free(facts->mbid);
	g_free(facts->provider);
	g_free(facts->poster_ref);
	g_free(facts->profile);
	g_free(facts->root);
	g_free(facts->added_how);
	g_free(facts->added_by);
	g_free(facts->grab_release);
	g_free(facts->grab_waits);
	g_free(facts->import_state);
	g_free(facts->import_reason);
	g_free(facts->import_text);
	g_free(facts);
}

static const gchar *const month_names[] = {
	"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November",
	"December"
};

/* "April 12, 2019", "April 2019", "2019"; %NULL for no date. */
static gchar *
date_text(
	const gchar           *date,
	AxisMetaDatePrecision  precision
){
	guint year;
	guint month;
	guint day;

	if (date == NULL || sscanf(date, "%4u-%2u-%2u", &year, &month, &day) != 3 || month < 1 || month > 12)
		return NULL;
	switch (precision) {
	case AXIS_META_DATE_YEAR:
		return g_strdup_printf("%u", year);
	case AXIS_META_DATE_MONTH:
		return g_strdup_printf("%s %u", month_names[month - 1], year);
	default:
		return g_strdup_printf("%s %u, %u", month_names[month - 1], day, year);
	}
}

gint64
axis_album_counted_release(const AxisAlbumFacts *facts)
{
	/* A chosen release that is another album's now is not one of this
	 * album's: its songs are not counted against it. */
	return axis_meta_music_counted_release(facts->chosen_elsewhere ? 0 : facts->chosen_release_id,
		facts->matched_release_id, facts->reference_release_id);
}

AxisAlbumState
axis_album_derive(
	const AxisAlbumFacts  *facts,
	gchar                **reason
){
	gchar *why = NULL;
	AxisAlbumState state;

	g_return_val_if_fail(facts != NULL, AXIS_ALBUM_WANTED);

	/* (Stage 1c.)  A file for every song of its release: never searched for
	 * again by itself, whatever its format. */
	if (facts->tracks > 0 && facts->songs >= facts->tracks) {
		state = AXIS_ALBUM_IN_LIBRARY;
		why = g_strdup("Every song of its release is in the library.");
	} else if (facts->grab_id != 0 && facts->grab_completed && g_strcmp0(facts->import_state, "blocked") == 0) {
		/* Its import is held for a person (axis-music-import.c): the
		 * question is on the album's page. */
		state = AXIS_ALBUM_WAITING;
		why = g_strdup_printf("%s finished downloading, and its import waits for you: %s",
			facts->grab_release != NULL ? facts->grab_release : "Its release", facts->import_text != NULL ?
			facts->import_text : "see the question below.");
	} else if (facts->grab_id != 0 && facts->grab_completed) {
		state = AXIS_ALBUM_TO_IMPORT;
		why = g_strdup_printf("%s finished downloading. Axis checks its files and files the songs the album lacks; "
			"nothing else of this album is searched for meanwhile.", facts->grab_release != NULL ? facts->grab_release :
			"Its release");
	} else if (facts->grab_id != 0 && facts->grab_queued) {
		g_autofree gchar *waits = axis_music_soulseek_fetch_waits(facts->grab_waits, facts->grab_next_us);

		state = AXIS_ALBUM_QUEUED;
		why = g_strdup_printf("The folder \"%s\" was chosen on Soulseek and is not downloading yet: %s",
			facts->grab_release != NULL ? facts->grab_release : "of a person", waits);
	} else if (facts->grab_id != 0) {
		state = AXIS_ALBUM_DOWNLOADING;
		why = g_strdup_printf("%s is downloading.", facts->grab_release != NULL ? facts->grab_release :
			"A release of it");
	} else if (!facts->get_missing) {
		state = facts->songs > 0 ? AXIS_ALBUM_PARTLY : AXIS_ALBUM_NOT_WANTED;
		why = g_strdup_printf("Axis does not look for it: %s starts it again.", axis_album_switch_label(facts));
	} else if (facts->chosen_elsewhere) {
		state = AXIS_ALBUM_ATTENTION;
		why = g_strdup("MusicBrainz lists the release chosen for it under another album now: choose another "
			"release, or count its songs against the reference release.");
	} else if (facts->chosen_gone) {
		state = AXIS_ALBUM_ATTENTION;
		why = g_strdup("MusicBrainz no longer lists the release chosen for it: choose another release, or count "
			"its songs against the reference release.");
	} else if (facts->future) {
		g_autofree gchar *when = date_text(facts->release_date, facts->precision);

		state = AXIS_ALBUM_NOT_OUT_YET;
		why = g_strdup_printf("It comes out %s %s: Axis looks for it from then.",
			facts->precision == AXIS_META_DATE_DAY ? "on" : "in", when != NULL ? when : "later");
	} else if (facts->searching) {
		state = AXIS_ALBUM_SEARCHING;
		why = g_strdup("Axis is searching the indexers for it.");
	} else if (facts->searches_unfound >= AXIS_MUSIC_SEARCHES_BEFORE_ATTENTION && facts->root_id != 0) {
		state = AXIS_ALBUM_ATTENTION;
		why = g_strdup_printf("Searched %d times without an acceptable release. Search by hand lists what the "
			"indexers have, with why each was refused; another format profile may take one. Axis searches for it "
			"once a week from now on.", facts->searches_unfound);
	} else {
		g_autofree gchar *songs = facts->tracks > 0 && facts->songs > 0 ? g_strdup_printf("It has %d of its %d songs; "
			"Axis is to get the other %d. ", facts->songs, facts->tracks, facts->tracks - facts->songs) :
			facts->tracks > 0 ? g_strdup_printf("Axis is to get its %d songs. ", facts->tracks) : g_strdup("");

		state = AXIS_ALBUM_WANTED;
		/* (It may wait without a Music folder: it is searched for once it has
		 * one.) */
		why = g_strdup_printf("%s%s", songs, facts->root_id == 0 ? "It has no Music folder yet: Axis searches for it "
			"once one is chosen for it." : "Axis searches the indexers for it, a few albums at a "
			"time.");
	}
	if (reason != NULL)
		*reason = why;
	else
		g_free(why);
	return state;
}

const gchar *
axis_album_switch_label(const AxisAlbumFacts *facts)
{
	if (facts->get_missing)
		return "Stop looking";
	return facts->songs > 0 ? "Get the missing songs" : "Get this album";
}

/* ── An artist's list ───────────────────────────────────────────── */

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

AxisMusicGroup
axis_music_group_of(
	const gchar     *primary_type,
	const GPtrArray *secondary_types
){
	/* A secondary type says more than the primary one: a live album is
	 * live first. */
	if (has_type(secondary_types, "live"))
		return AXIS_MUSIC_GROUP_LIVE;
	if (has_type(secondary_types, "compilation"))
		return AXIS_MUSIC_GROUP_COMPILATIONS;
	if (has_type(secondary_types, "soundtrack"))
		return AXIS_MUSIC_GROUP_SOUNDTRACKS;
	if (has_type(secondary_types, "remix") || has_type(secondary_types, "dj-mix"))
		return AXIS_MUSIC_GROUP_REMIXES;
	if (has_type(secondary_types, "demo"))
		return AXIS_MUSIC_GROUP_DEMOS;
	if (secondary_types != NULL && secondary_types->len > 0)
		return AXIS_MUSIC_GROUP_OTHER;
	if (g_strcmp0(primary_type, "album") == 0)
		return AXIS_MUSIC_GROUP_ALBUMS;
	if (g_strcmp0(primary_type, "ep") == 0)
		return AXIS_MUSIC_GROUP_EPS;
	if (g_strcmp0(primary_type, "single") == 0)
		return AXIS_MUSIC_GROUP_SINGLES;
	return AXIS_MUSIC_GROUP_OTHER;
}

const gchar *
axis_music_group_label(AxisMusicGroup group)
{
	static const gchar *const labels[AXIS_MUSIC_N_GROUPS] = {
		"Albums", "EPs", "Singles", "Live", "Compilations", "Soundtracks", "Remixes and DJ-mixes", "Demos", "Other"
	};

	g_return_val_if_fail((guint)group < AXIS_MUSIC_N_GROUPS, "Other");

	return labels[group];
}

gboolean
axis_music_group_ticked(AxisMusicGroup group)
{
	/* The default the owner is still to confirm (design.md, question 2):
	 * studio albums and EPs. */
	return group == AXIS_MUSIC_GROUP_ALBUMS || group == AXIS_MUSIC_GROUP_EPS;
}

const gchar *
axis_music_group_plural(AxisMusicGroup group)
{
	static const gchar *const words[AXIS_MUSIC_N_GROUPS] = {
		"albums", "EPs", "singles", "live albums", "compilations", "soundtracks", "remixes and DJ-mixes", "demos",
		"albums of other kinds"
	};

	g_return_val_if_fail((guint)group < AXIS_MUSIC_N_GROUPS, "albums");

	return words[group];
}

/* ── Lifetime ───────────────────────────────────────────────────── */

/* A failed ask of MusicBrainz, remembered (below). */
typedef struct _MusicFailure MusicFailure;

static void
music_failure_free(MusicFailure *failure);

AxisMusic *
axis_music_new(
	AxisDbPool    *pool,
	AxisSettings  *settings,
	AxisMeta      *meta,
	AxisIndexers  *indexers,
	AxisDownloads *downloads,
	AxisStorage   *storage
){
	AxisMusic *self;

	g_return_val_if_fail(pool != NULL && meta != NULL && storage != NULL, NULL);

	self = g_new0(AxisMusic, 1);
	self->refs = 1;
	self->pool = pool;
	self->settings = settings != NULL ? axis_settings_ref(settings) : NULL;
	self->meta = axis_meta_ref(meta);
	self->storage = axis_storage_ref(storage);
	self->cancel = g_cancellable_new();
	self->downloads = downloads != NULL ? axis_downloads_ref(downloads) : NULL;
	self->soulseek = axis_music_soulseek_memory_new();
	g_mutex_init(&self->lock);
	self->failures = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)music_failure_free);
	self->retry_wait_us = (gint64)AXIS_MUSIC_RETRY_WAIT_S * G_USEC_PER_SEC;
	axis_music_lookups_init(self);
	self->import_settle_ms = -1;
	/* The searches: only with indexers and download clients to search and
	 * send with. */
	if (indexers != NULL && downloads != NULL)
		self->acquire = axis_acquire_new(pool, settings, indexers, downloads, storage, axis_music_acquire_info(),
			self);
	/* Off until it is started: MusicBrainz is asked nothing. */
	axis_meta_set_kind_enabled(meta, AXIS_META_KIND_ALBUM, FALSE);
	/* The albums are kept fresh, and their covers kept. */
	axis_meta_add_reference(meta, "music", "SELECT title_id FROM music_album");
	axis_setting_set_validator(AXIS_MUSIC_SETTING_CONTACT, contact_validate);
	axis_music_fix_add_validators();
	return self;
}

AxisMusic *
axis_music_ref(AxisMusic *self)
{
	g_return_val_if_fail(self != NULL, NULL);
	g_atomic_int_inc(&self->refs);
	return self;
}

void
axis_music_unref(AxisMusic *self)
{
	if (self == NULL || !g_atomic_int_dec_and_test(&self->refs))
		return;
	/* (Stopped before; else what is looked up ends here.) */
	g_cancellable_cancel(self->cancel);
	axis_music_lookups_stop(self);
	g_hash_table_unref(self->lookups);
	g_cond_clear(&self->looked);
	g_clear_pointer(&self->acquire, axis_acquire_free);
	g_clear_pointer(&self->preview, axis_web_preview_unref);
	axis_meta_unref(self->meta);
	axis_storage_unref(self->storage);
	if (self->settings != NULL)
		axis_settings_unref(self->settings);
	g_object_unref(self->cancel);
	g_hash_table_unref(self->failures);
	if (self->downloads != NULL)
		axis_downloads_unref(self->downloads);
	g_free(self->soulseek);
	g_mutex_clear(&self->lock);
	g_free(self);
}

void
axis_music_set_preview(
	AxisMusic      *self,
	AxisWebPreview *preview
){
	g_return_if_fail(self != NULL);

	g_clear_pointer(&self->preview, axis_web_preview_unref);
	if (preview != NULL)
		self->preview = axis_web_preview_ref(preview);
}

void
axis_music_stop(AxisMusic *self)
{
	if (self == NULL)
		return;
	self->stopping = TRUE;
	/* An artist's list or a search that a page waits for ends now, rather
	 * than when its requests' time runs out: the metadata layer stops after
	 * the modules (src/axisd/main.c). */
	g_cancellable_cancel(self->cancel);
	while (self->pending > 0)
		g_main_context_iteration(NULL, TRUE);
	axis_music_lookups_stop(self);
}

GCancellable *
axis_music_get_cancellable(AxisMusic *self)
{
	return self->cancel;
}

/* ── What failed, remembered ────────────────────────────────────── */

struct _MusicFailure
{
	gint64  at_mono_us;
	gint64  at_us;
	gchar  *why;
};

static void
music_failure_free(MusicFailure *failure)
{
	if (failure == NULL)
		return;
	g_free(failure->why);
	g_free(failure);
}

static gchar *
failure_key(
	AxisMusicFailed what,
	gint64          id
){
	return g_strdup_printf("%s:%" G_GINT64_FORMAT, what == AXIS_MUSIC_FAILED_ARTIST ? "artist" : "releases", id);
}

void
axis_music_remember_failure(
	AxisMusic       *self,
	AxisMusicFailed  what,
	gint64           id,
	const gchar     *why
){
	MusicFailure *failure = g_new0(MusicFailure, 1);

	failure->at_mono_us = g_get_monotonic_time();
	failure->at_us = g_get_real_time();
	failure->why = g_strdup(why != NULL ? why : "it did not answer");
	g_mutex_lock(&self->lock);
	/* At most one an album or an artist; a table that grew past many is
	 * emptied of what is past its wait. */
	if (g_hash_table_size(self->failures) >= 1000) {
		GHashTableIter iter;
		gpointer value;

		g_hash_table_iter_init(&iter, self->failures);
		while (g_hash_table_iter_next(&iter, NULL, &value)) {
			if (failure->at_mono_us - ((MusicFailure *)value)->at_mono_us >= self->retry_wait_us)
				g_hash_table_iter_remove(&iter);
		}
	}
	g_hash_table_replace(self->failures, failure_key(what, id), failure);
	g_mutex_unlock(&self->lock);
}

void
axis_music_forget_failure(
	AxisMusic       *self,
	AxisMusicFailed  what,
	gint64           id
){
	g_autofree gchar *key = failure_key(what, id);

	g_mutex_lock(&self->lock);
	g_hash_table_remove(self->failures, key);
	g_mutex_unlock(&self->lock);
}

gboolean
axis_music_recent_failure(
	AxisMusic        *self,
	AxisMusicFailed   what,
	gint64            id,
	gint64           *at_us,
	gint64           *until_us,
	gchar           **why
){
	g_autofree gchar *key = failure_key(what, id);
	MusicFailure *failure;
	gboolean recent = FALSE;
	gint64 now = g_get_monotonic_time();

	if (why != NULL)
		*why = NULL;
	g_mutex_lock(&self->lock);
	failure = g_hash_table_lookup(self->failures, key);
	if (failure != NULL && now - failure->at_mono_us < self->retry_wait_us) {
		recent = TRUE;
		if (at_us != NULL)
			*at_us = failure->at_us;
		if (until_us != NULL)
			*until_us = failure->at_us + self->retry_wait_us;
		if (why != NULL)
			*why = g_strdup(failure->why);
	} else if (failure != NULL) {
		g_hash_table_remove(self->failures, key);
	}
	g_mutex_unlock(&self->lock);
	return recent;
}

void
axis_music_set_retry_wait_ms(
	AxisMusic *self,
	guint      ms
){
	g_mutex_lock(&self->lock);
	self->retry_wait_us = ms > 0 ? (gint64)ms * 1000 : (gint64)AXIS_MUSIC_RETRY_WAIT_S * G_USEC_PER_SEC;
	g_mutex_unlock(&self->lock);
}

void
axis_music_set_page_wait_ms(
	AxisMusic *self,
	guint      ms
){
	g_mutex_lock(&self->lock);
	self->page_wait_ms = ms;
	g_mutex_unlock(&self->lock);
}

guint
axis_music_page_wait_ms(AxisMusic *self)
{
	guint ms;

	g_mutex_lock(&self->lock);
	ms = self->page_wait_ms != 0 ? self->page_wait_ms : AXIS_MUSIC_META_WAIT_MS;
	g_mutex_unlock(&self->lock);
	return ms;
}

const AxisMetaProviderInfo *
axis_music_provider(AxisMusic *self)
{
	return axis_meta_provider_for_kind(self->meta, AXIS_META_KIND_ALBUM, NULL);
}

/* ── The module ─────────────────────────────────────────────────── */

static gboolean
start(
	gpointer   user_data,
	GError   **error
){
	AxisMusic *self = user_data;

	self->stopping = FALSE;
	axis_meta_set_kind_enabled(self->meta, AXIS_META_KIND_ALBUM, TRUE);
	return TRUE;
}

static void
stop(gpointer user_data)
{
	AxisMusic *self = user_data;

	axis_meta_set_kind_enabled(self->meta, AXIS_META_KIND_ALBUM, FALSE);
}

static void
register_routes(
	AxisWeb  *web,
	gpointer  user_data
){
	axis_music_web_register(user_data, web);
}

/* ── Jobs ───────────────────────────────────────────────────────── */

static gint64
payload_int(
	JsonObject  *payload,
	const gchar *name
){
	JsonNode *node = payload != NULL ? json_object_get_member(payload, name) : NULL;

	if (node == NULL || !JSON_NODE_HOLDS_VALUE(node) || json_node_get_value_type(node) != G_TYPE_INT64)
		return 0;
	return json_node_get_int(node);
}

/* An album's releases, fetched after it was added (axis_music_add()). */
static gboolean
releases_handler(
	AxisJobContext  *context,
	gpointer         user_data,
	GError         **error
){
	gint64 title_id = payload_int(axis_job_context_get_payload(context), "title");

	if (title_id <= 0) {
		g_set_error_literal(error, AXIS_JOB_ERROR, AXIS_JOB_ERROR_PERMANENT, "the job names no album");
		return FALSE;
	}
	return axis_music_fetch_releases(user_data, title_id, axis_job_context_get_cancellable(context), error);
}

static const gchar *
payload_text(
	JsonObject  *payload,
	const gchar *name
){
	JsonNode *node = payload != NULL ? json_object_get_member(payload, name) : NULL;

	if (node == NULL || !JSON_NODE_HOLDS_VALUE(node) || json_node_get_value_type(node) != G_TYPE_STRING)
		return NULL;
	return json_node_get_string(node);
}

/* One search of an album (stage 1b). */
static gboolean
search_handler(
	AxisJobContext  *context,
	gpointer         user_data,
	GError         **error
){
	AxisMusic *self = user_data;
	JsonObject *payload = axis_job_context_get_payload(context);
	gint64 album_id = payload_int(payload, "album");
	const gchar *cause = payload_text(payload, "cause");
	const gchar *user = payload_text(payload, "user");
	AxisAcquireSearchReport report;

	if (album_id <= 0 || !axis_acquire_cause_valid(cause)) {
		g_set_error_literal(error, AXIS_JOB_ERROR, AXIS_JOB_ERROR_PERMANENT, "the job does not name an album and a "
			"cause");
		return FALSE;
	}
	if (self->acquire == NULL) {
		g_set_error_literal(error, AXIS_JOB_ERROR, AXIS_JOB_ERROR_PERMANENT, "this Axis does not search for music");
		return FALSE;
	}
	if (user != NULL && (strlen(user) > 200 || !g_utf8_validate(user, -1, NULL)))
		user = NULL;
	if (g_strcmp0(cause, "list") == 0 && json_object_get_boolean_member_with_default(payload, AXIS_MUSIC_SEARCH_KEPT, FALSE))
		return axis_music_run_list_again(self, album_id, error);
	if (!axis_music_run_search(self, album_id, cause, user, axis_job_context_get_cancellable(context), &report,
	        error))
		return FALSE;
	if (report.skipped != NULL)
		axis_job_context_set_progress(context, 1.0, report.skipped);
	else if (report.outcome != NULL)
		axis_job_context_set_progress(context, 1.0, report.outcome);
	return TRUE;
}

static gboolean
follow_handler(
	AxisJobContext  *context,
	gpointer         user_data,
	GError         **error
){
	AxisAcquireFollowReport report;

	(void)context;
	memset(&report, 0, sizeof(report));
	if (!axis_music_run_follow(user_data, &report, error))
		return FALSE;
	if (report.failed + report.settled + report.completed > 0)
		g_info("music: %u grabs dealt with after a failure, %u claims settled, %u completions recorded, %u searches "
			"for the next best", report.failed, report.settled, report.completed, report.retries);
	return TRUE;
}

/* The followed artists' albums read again (stage 5). */
static gboolean
refresh_follows_handler(
	AxisJobContext  *context,
	gpointer         user_data,
	GError         **error
){
	AxisMusicRefreshReport report;

	if (!axis_music_run_refresh_follows(user_data, axis_job_context_get_cancellable(context), &report, error))
		return FALSE;
	if (report.due > 0)
		g_info("music: %u of %u followed artists due: %u read, %u albums added, %u failed, %u left for later, %u "
			"requests%s", report.due, report.following, report.read, report.added, report.failed, report.cut,
			report.requests, report.stopped ? ", MusicBrainz did not answer" : "");
	return TRUE;
}

static gboolean
schedule_handler(
	AxisJobContext  *context,
	gpointer         user_data,
	GError         **error
){
	AxisMusicScheduleReport report;

	(void)context;
	if (!axis_music_run_schedule(user_data, &report, error) || !axis_music_fix_run_wake(user_data, error) ||
	    !axis_music_move_wake(user_data, error))
		return FALSE;
	if (report.queued > 0)
		g_info("music: %u album searches queued of %u due", report.queued, report.due);
	return TRUE;
}

/* One run of the recognition of the music already in the Music folders
 * (stage 4, axis-music-identify.c). */
static gboolean
identify_handler(
	AxisJobContext  *context,
	gpointer         user_data,
	GError         **error
){
	AxisMusicIdentifyReport report;
	g_autofree gchar *said = NULL;

	if (!axis_music_identify_run(user_data, axis_job_context_get_cancellable(context), &report, error))
		return FALSE;
	said = axis_music_identify_said(&report);
	axis_job_context_set_progress(context, 1.0, said);
	if (report.looked + report.read + report.recorded > 0 || report.slowed || report.busy || report.away)
		g_info("music: recognition: %s", said);
	return TRUE;
}

/* (Stage 4.)  The import folders of Music: what was put into them,
 * looked at, recognized and filed. */
static gboolean
import_folder_handler(
	AxisJobContext  *context,
	gpointer         user_data,
	GError         **error
){
	AxisMusicImportFolderReport report;
	g_autofree gchar *said = NULL;

	if (!axis_music_import_folder_run(user_data, axis_job_context_get_cancellable(context), &report, error))
		return FALSE;
	said = g_strdup_printf("%u import folders looked at: %u albums sent to their import, %u filed, %u wait for you",
		report.folders, report.opened, report.filed, report.waiting);
	axis_job_context_set_progress(context, 1.0, said);
	if (report.opened + report.filed > 0)
		g_info("music: import folder: %s", said);
	return TRUE;
}

/* (Stage 6.)  The albums of a plan of Fix tags compared, one at a time. */
static gboolean
tags_compare_handler(
	AxisJobContext  *context,
	gpointer         user_data,
	GError         **error
){
	return axis_music_fix_walk(user_data, context, error);
}

static gboolean
tags_run_handler(
	AxisJobContext  *context,
	gpointer         user_data,
	GError         **error
){
	JsonObject *payload = axis_job_context_get_payload(context);

	return axis_music_fix_tags_run(user_data, context,
		payload != NULL && json_object_get_int_member_with_default(payload, "turn", 0) == 1 ? 1 : 0, error);
}

static gboolean
move_plan_handler(
	AxisJobContext  *context,
	gpointer         user_data,
	GError         **error
){
	return axis_music_move_plan_job(user_data, context, error);
}

static gboolean
move_run_handler(
	AxisJobContext  *context,
	gpointer         user_data,
	GError         **error
){
	JsonObject *payload = axis_job_context_get_payload(context);

	return axis_music_move_run(user_data, context,
		payload != NULL && json_object_get_int_member_with_default(payload, "turn", 0) == 1 ? 1 : 0, error);
}

static gboolean
tags_release_handler(
	AxisJobContext  *context,
	gpointer         user_data,
	GError         **error
){
	return axis_music_fix_release(user_data, context, error);
}

/* (Stage 8.)  Everything that is asked of Soulseek. */
static gboolean
soulseek_handler(
	AxisJobContext  *context,
	gpointer         user_data,
	GError         **error
){
	JsonObject *payload = axis_job_context_get_payload(context);

	return axis_music_soulseek_run(user_data,
		payload != NULL && json_object_get_int_member_with_default(payload, "turn", 0) == 1 ? 1 : 0,
		axis_job_context_get_cancellable(context), error);
}

static gboolean
soulseek_sweep_handler(
	AxisJobContext  *context,
	gpointer         user_data,
	GError         **error
){
	(void)context;
	return axis_music_soulseek_sweep(user_data, error);
}

/* None adds an album by itself, except recognition, which adds an album
 * it found on disk with its switch off, the import folder, which adds one
 * put into it when its page says so, also with its switch off, and the
 * refresh of follows, only for an artist that a person followed. */
static const AxisJobHandlerInfo handlers[] = {
	/* On the metadata layer's queue, beside its refresh: it is a fetch of
	 * details, in MusicBrainz's background lane. */
	{ AXIS_MUSIC_RELEASES_KIND, AXIS_META_QUEUE, AXIS_MUSIC_RELEASES_ATTEMPTS, releases_handler,
	  "Getting an album's releases from MusicBrainz", AXIS_JOB_CLASS_WORK },
	/* On the downloads queue, beside the films', the series' and the books'. */
	{ AXIS_MUSIC_SEARCH_KIND, AXIS_ACQUIRE_SEARCH_QUEUE, 2, search_handler,
	  "Searching for an album", AXIS_JOB_CLASS_WORK },
	{ AXIS_MUSIC_FOLLOW_KIND, AXIS_JOB_MAINTENANCE_QUEUE, 1, follow_handler,
	  "Following the albums' downloads", AXIS_JOB_CLASS_UPKEEP },
	{ AXIS_MUSIC_SCHEDULE_KIND, AXIS_JOB_MAINTENANCE_QUEUE, 1, schedule_handler,
	  "Choosing albums to search for", AXIS_JOB_CLASS_UPKEEP },
	/* On the metadata queue too, in short runs, after a person's jobs
	 * there: it asks MusicBrainz in the background lane. */
	{ AXIS_MUSIC_IDENTIFY_KIND, AXIS_META_QUEUE, 1, identify_handler,
	  "Recognizing the music already in the Music folders", AXIS_JOB_CLASS_WORK },
	/* On the maintenance queue, as the books' follows are: a run of up to
	 * two minutes would hold the metadata queue's workers from the
	 * albums' releases.  It asks MusicBrainz in its background lane. */
	{ AXIS_MUSIC_REFRESH_FOLLOWS_KIND, AXIS_JOB_MAINTENANCE_QUEUE, 1, refresh_follows_handler,
	  "Looking for new albums of followed artists", AXIS_JOB_CLASS_UPKEEP },
	/* On the maintenance queue, as the books' import folder is; it asks
	 * MusicBrainz in its background lane. */
	{ AXIS_MUSIC_IMPORT_FOLDER_KIND, AXIS_JOB_MAINTENANCE_QUEUE, 1, import_folder_handler,
	  "Filing the music put into the import folders", AXIS_JOB_CLASS_UPKEEP },
	/* On a queue of its own: a collection takes an hour and more.  Never
	 * scheduled: only a person's request queues it. */
	{ AXIS_MUSIC_FIX_COMPARE_KIND, AXIS_MUSIC_FIX_COMPARE_QUEUE, AXIS_MUSIC_FIX_COMPARE_ATTEMPTS, tags_compare_handler,
	  "Comparing albums' tags", AXIS_JOB_CLASS_WORK },
	/* Never scheduled either, and it writes nothing without a run that a
	 * person confirmed while Fix tags was on. */
	{ AXIS_MUSIC_FIX_TAGS_KIND, AXIS_MUSIC_FIX_TAGS_QUEUE, AXIS_MUSIC_FIX_TAGS_ATTEMPTS, tags_run_handler,
	  "Writing albums' tags", AXIS_JOB_CLASS_WORK },
	/* (Stage 8.)  It reads folders, at a person's asking. */
	{ AXIS_MUSIC_MOVE_PLAN_KIND, AXIS_MUSIC_FIX_TAGS_QUEUE, 5, move_plan_handler,
	  "Finding albums' new names", AXIS_JOB_CLASS_WORK },
	/* It begins no album without a person's yes, and finishes or puts back
	 * what a crash left. */
	{ AXIS_MUSIC_MOVE_RUN_KIND, AXIS_MUSIC_FIX_TAGS_QUEUE, AXIS_MUSIC_MOVE_RUN_ATTEMPTS, move_run_handler,
	  "Renaming albums' files and folders", AXIS_JOB_CLASS_WORK },
	/* It writes no file of a person's.  Whatever the switch of Fix tags says. */
	{ AXIS_MUSIC_FIX_RELEASE_KIND, AXIS_MUSIC_FIX_TAGS_QUEUE, 1, tags_release_handler,
	  "Letting go of the originals that Fix tags kept", AXIS_JOB_CLASS_UPKEEP },
	/* Alone on its queue: everything that reaches Soulseek is one at a time.
	 * It asks for nothing that no one switched on. */
	{ AXIS_MUSIC_SOULSEEK_KIND, AXIS_MUSIC_SOULSEEK_QUEUE, AXIS_MUSIC_SOULSEEK_ATTEMPTS, soulseek_handler,
	  "Searching Soulseek for albums", AXIS_JOB_CLASS_UPKEEP },
	{ AXIS_MUSIC_SOULSEEK_SWEEP_KIND, AXIS_JOB_MAINTENANCE_QUEUE, 1, soulseek_sweep_handler,
	  "Checking that Soulseek's searches go on", AXIS_JOB_CLASS_UPKEEP },
	{ NULL, NULL, 0, NULL, NULL, AXIS_JOB_CLASS_UNSET }
};

static const AxisJobScheduleInfo schedules[] = {
	{ AXIS_MUSIC_FOLLOW_SCHEDULE, AXIS_MUSIC_FOLLOW_KIND, NULL, AXIS_MUSIC_FOLLOW_INTERVAL_S },
	{ AXIS_MUSIC_SCHEDULE_SCHEDULE, AXIS_MUSIC_SCHEDULE_KIND, NULL, AXIS_MUSIC_SCHEDULE_INTERVAL_S },
	{ AXIS_MUSIC_IDENTIFY_SCHEDULE, AXIS_MUSIC_IDENTIFY_KIND, NULL, AXIS_MUSIC_IDENTIFY_INTERVAL_S },
	{ AXIS_MUSIC_REFRESH_FOLLOWS_SCHEDULE, AXIS_MUSIC_REFRESH_FOLLOWS_KIND, NULL,
	  AXIS_MUSIC_REFRESH_FOLLOWS_INTERVAL_S },
	{ AXIS_MUSIC_IMPORT_FOLDER_SCHEDULE, AXIS_MUSIC_IMPORT_FOLDER_KIND, NULL, AXIS_MUSIC_IMPORT_FOLDER_INTERVAL_S },
	{ AXIS_MUSIC_FIX_RELEASE_SCHEDULE, AXIS_MUSIC_FIX_RELEASE_KIND, NULL, AXIS_MUSIC_FIX_RELEASE_INTERVAL_S },
	{ AXIS_MUSIC_SOULSEEK_SWEEP_SCHEDULE, AXIS_MUSIC_SOULSEEK_SWEEP_KIND, NULL, AXIS_MUSIC_SOULSEEK_SWEEP_INTERVAL_S },
	{ NULL, NULL, NULL, 0 }
};

/* Media's third row, after Books' (150 to 185). */
static const AxisNavEntry nav_entries[] = {
	{ "All", "/music", 190, AXIS_NAV_GROUP_MEDIA, FALSE, "Music", 0 },
	{ "Artists", "/music/artists", 191, AXIS_NAV_GROUP_MEDIA, FALSE, "Music", 0 },
	{ "Wanted", "/music/wanted", 192, AXIS_NAV_GROUP_MEDIA, FALSE, "Music", 0 },
	{ "Missing songs", "/music/missing", 193, AXIS_NAV_GROUP_MEDIA, FALSE, "Music", 0 },
	{ "History", "/music/history", 194, AXIS_NAV_GROUP_MEDIA, FALSE, "Music", 0 },
	{ "Add music", "/music/add", 195, AXIS_NAV_GROUP_MEDIA, TRUE, "Music", 1 },
	{ "Format profiles", "/music/profiles", 196, AXIS_NAV_GROUP_MEDIA, TRUE, "Music", 1 },
	{ "Music settings", "/music/settings", 197, AXIS_NAV_GROUP_MEDIA, TRUE, "Music", 1 },
	{ "Music on disk", "/music/on-disk", 198, AXIS_NAV_GROUP_MEDIA, TRUE, "Music", 1 },
	{ "Import folder", AXIS_MUSIC_IMPORT_FOLDER_PATH, 199, AXIS_NAV_GROUP_MEDIA, TRUE, "Music", 1 },
	{ "Tag plans", "/music/tags", 200, AXIS_NAV_GROUP_MEDIA, TRUE, "Music", 1 },
	{ "Album names", "/music/names", 201, AXIS_NAV_GROUP_MEDIA, TRUE, "Music", 1 },
	{ NULL, NULL, 0, 0, FALSE, NULL, 0 }
};

static const gchar *const depends[] = {
	AXIS_META_MODULE_ID, AXIS_INDEXER_MODULE_ID, AXIS_DOWNLOAD_MODULE_ID, AXIS_QUALITY_MODULE_ID, NULL
};

const AxisModuleInfo *
axis_music_get_module(void)
{
	static AxisModuleInfo info;

	if (info.id == NULL) {
		info.id = AXIS_MUSIC_MODULE_ID;
		info.name = "Music";
		info.start = start;
		info.stop = stop;
		info.register_routes = register_routes;
		info.nav_entries = nav_entries;
		info.description = "The albums Axis looks after: find an artist or an album, with details from MusicBrainz "
			"and covers from the Cover Art Archive, add an album, or add an artist's albums from a list you review. "
			"Each album has one switch, Get this album, and Axis adds no album by itself. Axis searches the indexers "
			"for the albums you want, a few at a time, sends the release the album's format profile takes to a "
			"download client, and files the songs an album lacks into its Music folder. Axis recognizes the music "
			"already in your Music folders without changing a file, and adds each album it is sure of with its "
			"switch off; Music on disk asks you about the ones it is not sure of.";
		info.settings = axis_music_setting_table();
		info.flags = AXIS_MODULE_DISABLED_BY_DEFAULT;
		info.depends_on = depends;
		info.job_handlers = handlers;
		info.job_schedules = schedules;
	}
	return &info;
}

/* ── Format profiles and folders ────────────────────────────────── */

void
axis_music_profile_free(AxisMusicProfile *profile)
{
	if (profile == NULL)
		return;
	g_free(profile->name);
	g_clear_pointer(&profile->formats, g_ptr_array_unref);
	g_clear_pointer(&profile->kept_as, g_ptr_array_unref);
	g_clear_pointer(&profile->refused_words, g_ptr_array_unref);
	g_free(profile);
}

/* The items of a text[] column, read as array_to_json(...)::text would be
 * awkward: the statements give each array as lines (array_to_string with a
 * newline), and no item holds one. */
static GPtrArray *
lines_of(const gchar *text)
{
	GPtrArray *items = g_ptr_array_new_with_free_func(g_free);
	g_auto(GStrv) parts = NULL;
	guint i;

	if (text == NULL || text[0] == '\0')
		return items;
	parts = g_strsplit(text, "\n", 64);
	for (i = 0; parts[i] != NULL; i++)
		g_ptr_array_add(items, g_strdup(parts[i]));
	return items;
}

static gint64
int_at(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	gint64 value = 0;

	if (!axis_db_result_is_null(result, row, column))
		axis_db_result_get_int64(result, row, column, &value);
	return value;
}

static gboolean
bool_at(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	gboolean value = FALSE;

	if (!axis_db_result_is_null(result, row, column))
		axis_db_result_get_boolean(result, row, column, &value);
	return value;
}

static gchar *
text_at(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	return g_strdup(axis_db_result_get_text(result, row, column));
}

#define PROFILE_COLUMNS \
	"SELECT id, name, array_to_string(formats, E'\\n'), preferred, wait_days, unstated_ok," \
	" array_to_string(refused_words, E'\\n'), built_in, array_to_string(kept_as, E'\\n') FROM music_profile"

static AxisMusicProfile *
profile_at(
	AxisDbResult *result,
	guint         row
){
	AxisMusicProfile *profile = g_new0(AxisMusicProfile, 1);

	profile->id = int_at(result, row, 0);
	profile->name = text_at(result, row, 1);
	profile->formats = lines_of(axis_db_result_get_text(result, row, 2));
	profile->preferred = (guint)int_at(result, row, 3);
	profile->wait_days = (gint)int_at(result, row, 4);
	profile->unstated_ok = bool_at(result, row, 5);
	profile->refused_words = lines_of(axis_db_result_get_text(result, row, 6));
	profile->built_in = bool_at(result, row, 7);
	profile->kept_as = lines_of(axis_db_result_get_text(result, row, 8));
	return profile;
}

gboolean
axis_music_profiles(
	AxisMusic   *self,
	GPtrArray  **profiles,
	GError     **error
){
	g_autoptr(AxisDbResult) result = NULL;
	guint i;

	*profiles = NULL;
	if (!axis_db_pool_exec(self->pool, PROFILE_COLUMNS " ORDER BY built_in DESC, id", 0, NULL, &result, error))
		return FALSE;
	*profiles = g_ptr_array_new_with_free_func((GDestroyNotify)axis_music_profile_free);
	for (i = 0; i < axis_db_result_get_n_rows(result); i++)
		g_ptr_array_add(*profiles, profile_at(result, i));
	return TRUE;
}

gboolean
axis_music_profile_get(
	AxisMusic         *self,
	gint64             id,
	AxisMusicProfile **profile,
	GError           **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *text = g_strdup_printf("%" G_GINT64_FORMAT, id);
	const gchar *params[1];

	*profile = NULL;
	params[0] = text;
	if (!axis_db_pool_exec(self->pool, PROFILE_COLUMNS " WHERE id = $1::bigint", 1, params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 1)
		*profile = profile_at(result, 0);
	return TRUE;
}

gboolean
axis_music_profile_change(
	AxisMusic        *self,
	gint64            id,
	gint              wait_days,
	const GPtrArray  *words,
	gboolean         *found,
	GError          **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(GString) joined = g_string_new(NULL);
	g_autofree gchar *text = g_strdup_printf("%" G_GINT64_FORMAT, id);
	g_autofree gchar *wait = g_strdup_printf("%d", wait_days);
	const gchar *params[3];
	guint i;

	*found = FALSE;
	for (i = 0; words != NULL && i < words->len; i++)
		g_string_append_printf(joined, "%s%s", i > 0 ? "\n" : "", (const gchar *)g_ptr_array_index(words, i));
	params[0] = text;
	params[1] = wait;
	params[2] = joined->str;
	if (!axis_db_pool_exec(self->pool, "UPDATE music_profile SET wait_days = CASE WHEN $2::integer < 0 THEN wait_days"
	        " ELSE $2::integer END, refused_words = string_to_array($3::text, E'\\n') WHERE id = $1::bigint"
	        " RETURNING id", 3, params, &result, error))
		return FALSE;
	*found = axis_db_result_get_n_rows(result) == 1;
	return TRUE;
}

gint64
axis_music_default_profile(
	AxisMusic  *self,
	GError    **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *chosen = g_strdup_printf("%" G_GINT64_FORMAT, declared(self, AXIS_MUSIC_SETTING_DEFAULT_PROFILE) ?
		axis_settings_get_integer(self->settings, AXIS_MUSIC_SETTING_DEFAULT_PROFILE) : 0);
	const gchar *params[1];

	params[0] = chosen;
	/* The profile the setting names, else the built-in one marked for new
	 * albums (MP3 first), else the first built-in one. */
	if (!axis_db_pool_exec(self->pool, "SELECT id FROM music_profile WHERE id = $1::bigint OR built_in"
	        " ORDER BY id = $1::bigint DESC, new_albums DESC, id LIMIT 1", 1, params, &result, error))
		return 0;
	return axis_db_result_get_n_rows(result) == 1 ? int_at(result, 0, 0) : 0;
}

void
axis_music_folder_free(AxisMusicFolder *folder)
{
	if (folder == NULL)
		return;
	g_free(folder->label);
	g_free(folder);
}

gboolean
axis_music_folders(
	AxisMusic   *self,
	GPtrArray  **folders,
	GError     **error
){
	g_autoptr(GPtrArray) roots = NULL;
	guint i;

	*folders = NULL;
	if (!axis_storage_list_roots(self->storage, 0, &roots, error))
		return FALSE;
	*folders = g_ptr_array_new_with_free_func((GDestroyNotify)axis_music_folder_free);
	for (i = 0; i < roots->len; i++) {
		const AxisRootInfo *root = g_ptr_array_index(roots, i);
		g_autoptr(AxisVolumeInfo) volume = NULL;
		AxisMusicFolder *folder;

		if (root->media_type != AXIS_MEDIA_MUSIC || root->mode != AXIS_ROOT_MODE_KEEP)
			continue;
		volume = axis_storage_get_volume(self->storage, root->volume_id);
		folder = g_new0(AxisMusicFolder, 1);
		folder->id = root->id;
		folder->label = volume != NULL ? g_strdup_printf("%s, on %s", root->name, volume->name) :
			g_strdup(root->name);
		g_ptr_array_add(*folders, folder);
	}
	return TRUE;
}

/* ── Reading ────────────────────────────────────────────────────── */

/* An album's facts: the columns facts_of() reads, in its order. */
#define FACTS_COLUMNS \
	"SELECT a.id, a.title_id, t.title," \
	" (SELECT string_agg(coalesce(c.credited, ar.name) || coalesce(c.join_phrase, ''), '' ORDER BY c.position)" \
	"   FROM meta_music_credit c JOIN meta_music_artist ar ON ar.id = c.artist_id WHERE c.title_id = t.id)," \
	" coalesce((SELECT c.artist_id FROM meta_music_credit c WHERE c.title_id = t.id ORDER BY c.position LIMIT 1), 0)," \
	" t.year, t.release_date::text, t.date_precision, coalesce(t.release_date > current_date, false)," \
	" g.primary_type, t.provider, t.provider_id, t.poster_ref, a.get_missing, a.profile_id, p.name," \
	" coalesce(a.root_id, 0), r.name, coalesce(a.chosen_release_id, 0)," \
	" coalesce(cr.gone OR cr.title_id <> a.title_id, false)," \
	" CASE WHEN mr.title_id = a.title_id THEN mr.id ELSE 0 END," \
	" CASE WHEN rr.title_id = g.title_id THEN rr.id ELSE 0 END, coalesce(cr.track_count, 0)," \
	" coalesce(mr.track_count, 0), coalesce(rr.track_count, 0), a.added_how, a.added_by," \
	" floor(extract(epoch FROM a.added_at))::bigint, coalesce(t.poster_provider, t.provider)," \
	" g.releases_fetched_at IS NOT NULL, coalesce(cr.title_id <> a.title_id, false)," \
	" EXISTS (SELECT 1 FROM job j WHERE j.dedupe_key = '" AXIS_MUSIC_SEARCH_KEY_PREFIX "' || a.id::text" \
	"  AND j.state IN ('queued', 'running'))," \
	" coalesce(og.id, 0), og.completed_at IS NOT NULL, og.release_name, a.searches_unfound," \
	" coalesce(floor(extract(epoch FROM a.last_search_at))::bigint, 0)," \
	" coalesce(floor(extract(epoch FROM a.next_search_at))::bigint, 0)," \
	" " AXIS_MUSIC_SONGS_SQL ", coalesce(oi.id, 0), oi.state, oi.reason, oi.reason_text," \
	" coalesce(oi.id > 0 AND EXISTS (SELECT 1 FROM import j JOIN import_file f ON f.import_id = j.id" \
	"  WHERE j.download_id = og.download_id AND f.library_file_id IS NOT NULL), false)," \
	" sq.id IS NOT NULL, sq.waits, coalesce((SELECT floor(extract(epoch FROM u.until) * 1000000)::bigint" \
	"  FROM music_soulseek_source so, LATERAL (SELECT CASE sq.waits WHEN 'busy' THEN sq.next_at" \
	"  WHEN 'quiet' THEN so.quiet_until WHEN 'setup' THEN so.fetch_failing_until" \
	"  WHEN 'failing' THEN so.fetch_failing_until END AS until) u WHERE so.id = 1 AND u.until > now()), 0)" \
	" FROM music_album a JOIN meta_title t ON t.id = a.title_id JOIN music_profile p ON p.id = a.profile_id" \
	" LEFT JOIN meta_music_group g ON g.title_id = t.id" \
	" LEFT JOIN library_root r ON r.id = a.root_id" \
	" LEFT JOIN meta_music_release cr ON cr.id = a.chosen_release_id" \
	" LEFT JOIN meta_music_release mr ON mr.id = a.matched_release_id" \
	" LEFT JOIN meta_music_release rr ON rr.id = g.reference_release_id" \
	" LEFT JOIN music_grab og ON og.album_id = a.id AND og.closed_at IS NULL" \
	" LEFT JOIN music_soulseek_fetch sq ON sq.grab_id = og.id AND sq.state = 'queued' AND sq.ended_at IS NULL" \
	" LEFT JOIN LATERAL (SELECT i.id, i.state, i.reason, i.reason_text FROM import i" \
	"  WHERE i.download_id = og.download_id AND og.completed_at IS NOT NULL ORDER BY i.id DESC LIMIT 1) oi ON true"
/* (A release that MusicBrainz moved to another album is that album's now,
 * its row with it: one chosen here is as gone, and one matched or the
 * reference is no release of this album's.) */

static AxisAlbumFacts *
facts_of(
	AxisDbResult *result,
	guint         row
){
	AxisAlbumFacts *facts = g_new0(AxisAlbumFacts, 1);
	gint64 counted;

	facts->id = int_at(result, row, 0);
	facts->title_id = int_at(result, row, 1);
	facts->title = text_at(result, row, 2);
	facts->artist = text_at(result, row, 3);
	facts->artist_id = int_at(result, row, 4);
	facts->year = (gint)int_at(result, row, 5);
	facts->release_date = text_at(result, row, 6);
	facts->precision = axis_meta_date_precision_from_string(axis_db_result_get_text(result, row, 7));
	if (facts->release_date != NULL && facts->precision == AXIS_META_DATE_UNKNOWN)
		facts->precision = AXIS_META_DATE_DAY;
	facts->future = bool_at(result, row, 8);
	facts->primary_type = text_at(result, row, 9);
	/* (The record's provider; its cover's, below, is the one to fetch it
	 * from.) */
	facts->mbid = text_at(result, row, 11);
	facts->poster_ref = text_at(result, row, 12);
	facts->get_missing = bool_at(result, row, 13);
	facts->profile_id = int_at(result, row, 14);
	facts->profile = text_at(result, row, 15);
	facts->root_id = int_at(result, row, 16);
	facts->root = text_at(result, row, 17);
	facts->chosen_release_id = int_at(result, row, 18);
	facts->chosen_gone = bool_at(result, row, 19);
	facts->chosen_elsewhere = bool_at(result, row, 30);
	facts->matched_release_id = int_at(result, row, 20);
	facts->reference_release_id = int_at(result, row, 21);
	facts->releases_fetched = bool_at(result, row, 29);
	counted = axis_album_counted_release(facts);
	facts->tracks = (gint)(counted == 0 ? 0 : counted == facts->chosen_release_id ? int_at(result, row, 22) :
		counted == facts->matched_release_id ? int_at(result, row, 23) : int_at(result, row, 24));
	facts->added_how = text_at(result, row, 25);
	facts->added_by = text_at(result, row, 26);
	facts->added_us = int_at(result, row, 27) * G_USEC_PER_SEC;
	facts->provider = text_at(result, row, 28);
	facts->searching = bool_at(result, row, 31);
	facts->grab_id = int_at(result, row, 32);
	facts->grab_completed = bool_at(result, row, 33);
	facts->grab_release = text_at(result, row, 34);
	facts->searches_unfound = (gint)int_at(result, row, 35);
	facts->last_search_us = int_at(result, row, 36) * G_USEC_PER_SEC;
	facts->next_search_us = int_at(result, row, 37) * G_USEC_PER_SEC;
	facts->songs = (gint)MIN(int_at(result, row, 38), G_MAXINT);
	facts->import_id = int_at(result, row, 39);
	facts->import_state = text_at(result, row, 40);
	facts->import_reason = text_at(result, row, 41);
	facts->import_text = text_at(result, row, 42);
	facts->import_filed = bool_at(result, row, 43);
	facts->grab_queued = bool_at(result, row, 44);
	facts->grab_waits = text_at(result, row, 45);
	facts->grab_next_us = int_at(result, row, 46);
	return facts;
}

/* What was typed, as a pattern for ILIKE: its wildcards are matched as they
 * are.  %NULL for nothing typed. */
static gchar *
name_pattern(const gchar *name)
{
	GString *escaped;
	const gchar *p;

	if (name == NULL || name[0] == '\0')
		return NULL;
	escaped = g_string_new("%");
	for (p = name; *p != '\0'; p++) {
		if (*p == '%' || *p == '_' || *p == '\\')
			g_string_append_c(escaped, '\\');
		g_string_append_c(escaped, *p);
	}
	g_string_append_c(escaped, '%');
	return g_string_free(escaped, FALSE);
}

/* The condition that an album has the name $1 (a pattern, or null: all). */
#define NAMED_SQL \
	"($1::text IS NULL OR t.title ILIKE $1 OR EXISTS (SELECT 1 FROM meta_music_credit c" \
	" JOIN meta_music_artist ar ON ar.id = c.artist_id" \
	" WHERE c.title_id = t.id AND (ar.name ILIKE $1 OR c.credited ILIKE $1)))"

gboolean
axis_music_list(
	AxisMusic    *self,
	const gchar  *name,
	GPtrArray   **albums,
	GError      **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *pattern = name_pattern(name);
	const gchar *params[1];
	guint i;

	*albums = NULL;
	params[0] = pattern;
	if (!axis_db_pool_exec(self->pool, FACTS_COLUMNS " WHERE " NAMED_SQL " ORDER BY lower(t.title), a.id", 1, params,
	        &result, error))
		return FALSE;
	*albums = g_ptr_array_new_with_free_func((GDestroyNotify)axis_album_facts_free);
	for (i = 0; i < axis_db_result_get_n_rows(result); i++)
		g_ptr_array_add(*albums, facts_of(result, i));
	return TRUE;
}

/* ── A page of the albums ───────────────────────────────────────── */

/*
 * The state axis_album_derive() gives an album, in the same order, worked
 * out from the tables of list_entries.  Keep the two in step:
 * tests/test-music.c, tests/test-music-import.c and tests/test-web-music.c
 * hold the one against the other.
 */
#define LIST_STATE_SQL \
	"CASE WHEN n.tracks > 0 AND coalesce(so.songs, 0) >= n.tracks THEN 'in_library'" \
	" WHEN og.completed_at IS NOT NULL AND oi.state = 'blocked' THEN 'waiting'" \
	" WHEN og.completed_at IS NOT NULL THEN 'to_import'" \
	" WHEN sq.grab_id IS NOT NULL THEN 'queued'" \
	" WHEN og.id IS NOT NULL THEN 'downloading'" \
	" WHEN NOT a.get_missing THEN CASE WHEN so.songs > 0 THEN 'partly' ELSE 'not_wanted' END" \
	" WHEN cr.gone OR cr.title_id <> a.title_id THEN 'attention'" \
	" WHEN t.release_date > current_date THEN 'not_out_yet'" \
	" WHEN sj.dedupe_key IS NOT NULL THEN 'searching'" \
	" WHEN a.searches_unfound >= " G_STRINGIFY(AXIS_MUSIC_SEARCHES_BEFORE_ATTENTION) " AND a.root_id IS NOT NULL" \
	"  THEN 'attention'" \
	" ELSE 'wanted' END"

/*
 * Every album of the name $1, for axis_meta_list_cut().  Each kind of fact
 * is read once for every album and joined, never looked up an album at a
 * time: n is the release an album's songs are counted against and its number
 * of tracks (AXIS_MUSIC_COUNTED_SQL), so how many of those have a present
 * file of the album (AXIS_MUSIC_SONGS_SQL), counted from the files.  An
 * album came into the library when the first of its files was filed.  Its
 * artist is the first credited, by the name the Artists page sorts by.
 */
static const gchar list_entries[] =
	"WITH n AS MATERIALIZED (SELECT x.id, x.release_id, coalesce(nr.track_count, 0) AS tracks"
	"  FROM (SELECT a.id, " AXIS_MUSIC_COUNTED_SQL " AS release_id FROM music_album a) x"
	"  LEFT JOIN meta_music_release nr ON nr.id = x.release_id)"
	" SELECT a.id, " LIST_STATE_SQL " AS st, t.title, t.year,"
	" " AXIS_META_RELEASED_SQL("t.release_date", "t.year") " AS released, mf.came, a.added_at AS added, mf.size, ar.name AS made_by"
	" FROM music_album a JOIN meta_title t ON t.id = a.title_id JOIN n ON n.id = a.id"
	" LEFT JOIN (SELECT sf.album_id, count(DISTINCT st.id) AS songs FROM music_file sf"
	"  JOIN library_file slf ON slf.id = sf.file_id AND slf.state = 'present' JOIN n ON n.id = sf.album_id"
	"  JOIN meta_music_track st ON st.release_id = n.release_id AND st.recording_id = sf.recording_id"
	"  GROUP BY sf.album_id) so ON so.album_id = a.id"
	" LEFT JOIN (SELECT sf.album_id, min(sf.filed_at) AS came, sum(slf.size)::bigint AS size FROM music_file sf"
	"  JOIN library_file slf ON slf.id = sf.file_id AND slf.state = 'present' GROUP BY sf.album_id) mf"
	"  ON mf.album_id = a.id"
	" LEFT JOIN meta_music_release cr ON cr.id = a.chosen_release_id"
	" LEFT JOIN music_grab og ON og.album_id = a.id AND og.closed_at IS NULL"
	" LEFT JOIN (SELECT x.grab_id FROM music_soulseek_fetch x WHERE x.state = 'queued' AND x.ended_at IS NULL"
	"  AND x.grab_id IS NOT NULL) sq ON sq.grab_id = og.id"
	" LEFT JOIN LATERAL (SELECT i.state FROM import i WHERE i.download_id = og.download_id"
	"  AND og.completed_at IS NOT NULL ORDER BY i.id DESC LIMIT 1) oi ON true"
	" LEFT JOIN (SELECT DISTINCT j.dedupe_key FROM job j WHERE j.dedupe_key LIKE '" AXIS_MUSIC_SEARCH_KEY_PREFIX "%'"
	"  AND j.state IN ('queued', 'running')) sj ON sj.dedupe_key = '" AXIS_MUSIC_SEARCH_KEY_PREFIX "' || a.id::text"
	" LEFT JOIN (SELECT DISTINCT ON (c.title_id) c.title_id, coalesce(m.sort_name, m.name) AS name"
	"  FROM meta_music_credit c JOIN meta_music_artist m ON m.id = c.artist_id ORDER BY c.title_id, c.position) ar"
	"  ON ar.title_id = a.title_id"
	" WHERE " NAMED_SQL;

void
axis_music_list_page_clear(AxisMusicListPage *page)
{
	if (page == NULL)
		return;
	g_clear_pointer(&page->facts, g_ptr_array_unref);
	g_clear_pointer(&page->sizes, g_array_unref);
	memset(page, 0, sizeof(*page));
}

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
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *pattern = name_pattern(name);
	g_autofree gchar *ids = NULL;
	g_autoptr(GString) wanted = g_string_new("{");
	g_autoptr(GPtrArray) values = g_ptr_array_new();
	g_autoptr(GPtrArray) owned = g_ptr_array_new_with_free_func(g_free);
	g_autofree gchar *filters = NULL;
	g_autofree gchar *entries = NULL;
	AxisMetaListQuery query;
	AxisMetaListCut cut;
	const gchar *params[1];
	AxisDbConn *conn;
	gboolean ok;
	guint i;

	memset(page, 0, sizeof(*page));
	memset(&query, 0, sizeof(query));
	for (i = 0; i < AXIS_ALBUM_N_STATES; i++) {
		if ((states & (1u << i)) != 0)
			g_string_append_printf(wanted, "%s%s", wanted->len > 1 ? "," : "", axis_album_state_name(i));
	}
	g_string_append_c(wanted, '}');
	query.states = states != 0 ? wanted->str : NULL;
	query.sort = sort;
	query.skip = skip;
	query.limit = limit;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	g_ptr_array_add(values, pattern);
	filters = axis_meta_list_filter_sql(filter, values, owned);
	entries = g_strconcat(list_entries, filters, NULL);
	ok = axis_meta_list_cut(conn, entries, (const gchar *const *)values->pdata, values->len, &query, &cut, error);
	if (ok) {
		/* The page's albums, in its order; one removed between the two
		 * statements is not shown. */
		ids = axis_meta_list_ids(cut.ids);
		params[0] = ids;
		ok = axis_db_conn_exec(conn, FACTS_COLUMNS " WHERE a.id = ANY ($1::bigint[])"
			" ORDER BY array_position($1::bigint[], a.id)", 1, params, &result, error);
	}
	axis_db_pool_release(self->pool, conn);
	if (!ok) {
		axis_meta_list_cut_clear(&cut);
		return FALSE;
	}
	page->facts = g_ptr_array_new_with_free_func((GDestroyNotify)axis_album_facts_free);
	page->sizes = g_array_new(FALSE, FALSE, sizeof(gint64));
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		AxisAlbumFacts *facts = facts_of(result, i);
		guint k;

		for (k = 0; k < cut.ids->len && g_array_index(cut.ids, gint64, k) != facts->id; k++)
			;
		g_ptr_array_add(page->facts, facts);
		g_array_append_val(page->sizes, g_array_index(cut.sizes, gint64, k));
	}
	for (i = 0; i < AXIS_ALBUM_N_STATES; i++)
		page->counts[i] = GPOINTER_TO_UINT(g_hash_table_lookup(cut.counts, axis_album_state_name(i)));
	page->matching = cut.matching;
	page->letters = cut.letters;
	axis_meta_list_cut_clear(&cut);
	return TRUE;
}

gboolean
axis_music_find_held(
	AxisMusic    *self,
	const gchar  *words,
	guint         most,
	GArray      **title_ids,
	GError      **error
){
	g_autofree gchar *pattern = name_pattern(words);
	g_autofree gchar *limit = g_strdup_printf("%u", MIN(most, (guint)G_MAXINT));
	const gchar *params[3];

	*title_ids = NULL;
	if (pattern == NULL) {
		*title_ids = g_array_new(FALSE, FALSE, sizeof(gint64));
		return TRUE;
	}
	params[0] = pattern;
	params[1] = words;
	params[2] = limit;
	return axis_meta_list_read_ids(self->pool, "SELECT t.id FROM music_album a JOIN meta_title t ON t.id = a.title_id"
		" WHERE " NAMED_SQL " AND EXISTS (SELECT 1 FROM music_file f JOIN library_file lf ON lf.id = f.file_id"
		"  AND lf.state = 'present' WHERE f.album_id = a.id)"
		" ORDER BY lower(t.title) = lower($2::text) DESC, lower(t.title), t.id LIMIT $3::integer", 3, params, title_ids,
		error);
}

gboolean
axis_music_get(
	AxisMusic       *self,
	gint64           album_id,
	AxisAlbumFacts **facts,
	GError         **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, album_id);
	const gchar *params[1];

	*facts = NULL;
	params[0] = id;
	if (!axis_db_pool_exec(self->pool, FACTS_COLUMNS " WHERE a.id = $1::bigint", 1, params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 1)
		*facts = facts_of(result, 0);
	return TRUE;
}

/* "{1,2,3}" of @ids, for a bigint[] parameter. */
static gchar *
id_array(const GArray *ids)
{
	GString *text = g_string_new("{");
	guint i;

	for (i = 0; ids != NULL && i < ids->len; i++)
		g_string_append_printf(text, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "", g_array_index(ids, gint64, i));
	g_string_append_c(text, '}');
	return g_string_free(text, FALSE);
}

gboolean
axis_music_find_titles(
	AxisMusic    *self,
	const GArray *title_ids,
	GHashTable  **albums,
	GError      **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *ids = id_array(title_ids);
	const gchar *params[1];
	guint i;

	*albums = NULL;
	params[0] = ids;
	if (!axis_db_pool_exec(self->pool, FACTS_COLUMNS " WHERE a.title_id = ANY ($1::bigint[])", 1, params, &result,
	        error))
		return FALSE;
	*albums = g_hash_table_new_full(g_int64_hash, g_int64_equal, NULL, (GDestroyNotify)axis_album_facts_free);
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		AxisAlbumFacts *facts = facts_of(result, i);

		g_hash_table_replace(*albums, &facts->title_id, facts);
	}
	return TRUE;
}

gboolean
axis_music_count_of_artists(
	AxisMusic    *self,
	const GArray *artist_ids,
	GHashTable  **counts,
	GError      **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *ids = id_array(artist_ids);
	const gchar *params[1] = { ids };
	guint i;

	*counts = NULL;
	if (!axis_db_pool_exec(self->pool, "SELECT c.artist_id, count(DISTINCT a.id) FROM music_album a"
	        " JOIN meta_music_credit c ON c.title_id = a.title_id WHERE c.artist_id = ANY ($1::bigint[])"
	        " GROUP BY c.artist_id", 1, params, &result, error))
		return FALSE;
	*counts = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, NULL);
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		gint64 *id = g_new(gint64, 1);

		*id = int_at(result, i, 0);
		g_hash_table_replace(*counts, id, GUINT_TO_POINTER((guint)int_at(result, i, 1)));
	}
	return TRUE;
}

gboolean
axis_music_count(
	AxisMusic  *self,
	guint       counts[AXIS_ALBUM_N_STATES],
	GError    **error
){
	g_autoptr(GPtrArray) albums = NULL;
	guint i;

	memset(counts, 0, sizeof(guint) * AXIS_ALBUM_N_STATES);
	if (!axis_music_list(self, NULL, &albums, error))
		return FALSE;
	for (i = 0; i < albums->len; i++)
		counts[axis_album_derive(g_ptr_array_index(albums, i), NULL)]++;
	return TRUE;
}

/* Each album in Music with the artist it is by: its first credited one,
 * never Various Artists (album_id, artist_id, added_at, profile_id,
 * root_id). */
#define FIRST_CREDITS \
	"SELECT DISTINCT ON (a.id) a.id AS album_id, c.artist_id, a.added_at, a.profile_id, a.root_id" \
	" FROM music_album a JOIN meta_music_credit c ON c.title_id = a.title_id" \
	" JOIN meta_music_artist ar ON ar.id = c.artist_id" \
	" WHERE ar.mbid <> '" AXIS_META_MUSIC_VARIOUS_ARTISTS "' ORDER BY a.id, c.position"

/* The artists' rows as the albums' credits are now, in the open
 * transaction: an artist that the first credit of an album in Music names
 * has one (its first album's choices for its next ones), and one that no
 * album in Music credits any more has none: its last album was removed, or
 * a refresh moved the credit to another artist. */
static gboolean
artists_settle(
	AxisDbConn  *conn,
	GError     **error
){
	return axis_db_conn_exec(conn, "INSERT INTO music_artist (artist_id, profile_id, root_id)"
	        " SELECT DISTINCT ON (f.artist_id) f.artist_id, f.profile_id, f.root_id FROM (" FIRST_CREDITS ") f"
	        " ORDER BY f.artist_id, f.added_at, f.album_id ON CONFLICT (artist_id) DO NOTHING", 0, NULL, NULL, error) &&
		axis_db_conn_exec(conn, "DELETE FROM music_artist m WHERE NOT EXISTS (SELECT 1 FROM music_album a"
	        " JOIN meta_music_credit c ON c.title_id = a.title_id WHERE c.artist_id = m.artist_id)", 0, NULL, NULL,
	        error);
}

void
axis_music_artist_row_free(AxisMusicArtistRow *row)
{
	if (row == NULL)
		return;
	g_free(row->name);
	g_free(row->disambiguation);
	g_free(row);
}

gboolean
axis_music_artists(
	AxisMusic   *self,
	GPtrArray  **artists,
	GError     **error
){
	g_autoptr(AxisDbResult) result = NULL;
	guint i;

	*artists = NULL;
	/* The artists of the albums in Music as their credits name them now:
	 * each with a row of its own, and each that is the first credited of
	 * one (a refresh may have moved a credit to an artist that has no row
	 * yet), with at least one album; since its row was made, or its first
	 * album added. */
	if (!axis_db_pool_exec(self->pool, "WITH firsts AS (" FIRST_CREDITS "),"
	        " listed AS (SELECT artist_id FROM music_artist UNION SELECT artist_id FROM firsts"
	        "  UNION SELECT artist_id FROM music_follow)"
	        " SELECT * FROM (SELECT coalesce(m.id, 0), l.artist_id, ar.name, ar.disambiguation,"
	        "  (SELECT count(DISTINCT a.id) FROM music_album a JOIN meta_music_credit c ON c.title_id = a.title_id"
	        "   WHERE c.artist_id = l.artist_id) AS albums,"
	        "  floor(extract(epoch FROM coalesce(m.added_at,"
	        "   (SELECT min(f.added_at) FROM firsts f WHERE f.artist_id = l.artist_id))))::bigint,"
	        "  lower(coalesce(ar.sort_name, ar.name)) AS sort,"
	        "  EXISTS (SELECT 1 FROM music_follow mf WHERE mf.artist_id = l.artist_id) AS followed"
	        "  FROM listed l JOIN meta_music_artist ar ON ar.id = l.artist_id"
	        "  LEFT JOIN music_artist m ON m.artist_id = l.artist_id) x"
	        " WHERE x.albums > 0 OR x.followed ORDER BY x.sort, 2", 0, NULL, &result, error))
		return FALSE;
	*artists = g_ptr_array_new_with_free_func((GDestroyNotify)axis_music_artist_row_free);
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		AxisMusicArtistRow *row = g_new0(AxisMusicArtistRow, 1);

		row->id = int_at(result, i, 0);
		row->artist_id = int_at(result, i, 1);
		row->name = text_at(result, i, 2);
		row->disambiguation = text_at(result, i, 3);
		row->albums = (guint)int_at(result, i, 4);
		row->added_us = int_at(result, i, 5) * G_USEC_PER_SEC;
		row->followed = bool_at(result, i, 7);
		g_ptr_array_add(*artists, row);
	}
	return TRUE;
}

void
axis_music_event_free(AxisMusicEvent *event)
{
	if (event == NULL)
		return;
	g_free(event->label);
	g_free(event->kind);
	g_free(event->text);
	g_free(event->by_user);
	g_free(event);
}

gboolean
axis_music_history(
	AxisMusic   *self,
	gint64       album_id,
	gint64       before,
	guint        limit,
	GPtrArray  **events,
	GError     **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *album = g_strdup_printf("%" G_GINT64_FORMAT, album_id);
	g_autofree gchar *from = g_strdup_printf("%" G_GINT64_FORMAT, before);
	g_autofree gchar *most = g_strdup_printf("%u", MIN(limit, 500u));
	const gchar *params[3];
	guint i;

	*events = NULL;
	params[0] = album;
	params[1] = from;
	params[2] = most;
	if (!axis_db_pool_exec(self->pool, "SELECT id, coalesce(album_id, 0), title_label, kind, text, by_user,"
	        " (extract(epoch FROM created_at) * 1000000)::bigint FROM music_event"
	        " WHERE ($1::bigint = 0 OR album_id = $1::bigint) AND ($2::bigint = 0 OR id < $2::bigint)"
	        " ORDER BY id DESC LIMIT $3::integer", 3, params, &result, error))
		return FALSE;
	*events = g_ptr_array_new_with_free_func((GDestroyNotify)axis_music_event_free);
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		AxisMusicEvent *event = g_new0(AxisMusicEvent, 1);

		event->id = int_at(result, i, 0);
		event->album_id = int_at(result, i, 1);
		event->label = text_at(result, i, 2);
		event->kind = text_at(result, i, 3);
		event->text = text_at(result, i, 4);
		event->by_user = text_at(result, i, 5);
		event->at_us = int_at(result, i, 6);
		g_ptr_array_add(*events, event);
	}
	return TRUE;
}

/* ── Adding, changing, removing ─────────────────────────────────── */

static gboolean
invalid(
	GError      **error,
	const gchar  *message
){
	g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_INVALID, message);
	return FALSE;
}

static gboolean
not_found(GError **error)
{
	g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND, "there is no such album in Music");
	return FALSE;
}

/* @user when it can be stored, else %NULL. */
static const gchar *
user_of(const gchar *user)
{
	return user != NULL && user[0] != '\0' && strlen(user) <= 200 && g_utf8_validate(user, -1, NULL) ? user : NULL;
}

gchar *
axis_music_label_of(
	AxisDbConn  *conn,
	gint64       title_id,
	GError     **error
){
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, title_id);
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[1];
	const gchar *by;

	params[0] = id;
	if (!axis_db_conn_exec(conn, "SELECT t.title, (SELECT string_agg(coalesce(c.credited, ar.name)"
	        " || coalesce(c.join_phrase, ''), '' ORDER BY c.position) FROM meta_music_credit c"
	        " JOIN meta_music_artist ar ON ar.id = c.artist_id WHERE c.title_id = t.id) FROM meta_title t"
	        " WHERE t.id = $1::bigint", 1, params, &result, error))
		return NULL;
	if (axis_db_result_get_n_rows(result) != 1)
		return g_strdup("An album");
	by = axis_db_result_get_text(result, 0, 1);
	return by != NULL ? g_strdup_printf("%s by %s", axis_db_result_get_text(result, 0, 0), by) :
		g_strdup(axis_db_result_get_text(result, 0, 0));
}

gboolean
axis_music_store_event(
	AxisDbConn   *conn,
	gint64        album_id,
	gint64        title_id,
	const gchar  *label,
	const gchar  *kind,
	const gchar  *text,
	const gchar  *user,
	gint64        search_id,
	gint64        grab_id,
	GError      **error
){
	g_autofree gchar *album = g_strdup_printf("%" G_GINT64_FORMAT, album_id);
	g_autofree gchar *title = g_strdup_printf("%" G_GINT64_FORMAT, title_id);
	g_autofree gchar *search = g_strdup_printf("%" G_GINT64_FORMAT, search_id);
	g_autofree gchar *grab = g_strdup_printf("%" G_GINT64_FORMAT, grab_id);
	g_autofree gchar *name = g_utf8_substring(label, 0, MIN(g_utf8_strlen(label, -1), 600));
	g_autofree gchar *said = g_utf8_substring(text, 0, MIN(g_utf8_strlen(text, -1), 4000));
	const gchar *params[8];

	params[0] = album;
	params[1] = title;
	params[2] = name;
	params[3] = kind;
	params[4] = said;
	params[5] = user_of(user);
	params[6] = search;
	params[7] = grab;
	return axis_db_conn_exec(conn, "INSERT INTO music_event (album_id, title_id, title_label, kind, text, by_user,"
		" search_id, grab_id) VALUES (nullif($1::bigint, 0), nullif($2::bigint, 0), $3, $4, $5, $6,"
		" nullif($7::bigint, 0), nullif($8::bigint, 0))", 8, params, NULL, error);
}

static gboolean
store_event(
	AxisDbConn   *conn,
	gint64        album_id,
	gint64        title_id,
	const gchar  *label,
	const gchar  *kind,
	const gchar  *text,
	const gchar  *user,
	GError      **error
){
	return axis_music_store_event(conn, album_id, title_id, label, kind, text, user, 0, 0, error);
}

/* The profile and the folder an album may have: *@profile_id becomes the
 * default one when it is 0. */
static gboolean
check_choices(
	AxisMusic    *self,
	AxisDbConn   *conn,
	gint64       *profile_id,
	gint64        root_id,
	GError      **error
){
	g_autofree gchar *profile = NULL;
	g_autofree gchar *root = g_strdup_printf("%" G_GINT64_FORMAT, root_id);
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[2];
	gboolean ok = FALSE;
	gint64 found = 0;

	if (*profile_id == 0) {
		*profile_id = axis_music_default_profile(self, error);
		if (*profile_id == 0)
			return error == NULL || *error == NULL ? invalid(error, "there is no format profile") : FALSE;
	}
	profile = g_strdup_printf("%" G_GINT64_FORMAT, *profile_id);
	params[0] = profile;
	params[1] = root;
	if (!axis_db_conn_exec(conn, "SELECT (SELECT id FROM music_profile WHERE id = $1::bigint),"
	        " $2::bigint = 0 OR EXISTS (SELECT 1 FROM library_root WHERE id = $2::bigint AND media_type = 'music'"
	        "  AND mode = 'keep')", 2, params, &result, error))
		return FALSE;
	if (!axis_db_result_get_int64(result, 0, 0, &found) || found <= 0)
		return invalid(error, "there is no such format profile");
	axis_db_result_get_boolean(result, 0, 1, &ok);
	if (!ok)
		return invalid(error, "that is not a library folder for Music");
	return TRUE;
}

/* ── An album's releases, in the background ─────────────────────── */

static gchar *
releases_key(gint64 title_id)
{
	return g_strdup_printf(AXIS_MUSIC_RELEASES_KEY_PREFIX "%" G_GINT64_FORMAT, title_id);
}

/* The job that fetches @title_id's releases, queued on @conn (in its open
 * transaction, when there is one). */
static gboolean
queue_releases_on(
	AxisDbConn  *conn,
	gint64       title_id,
	GError     **error
){
	g_autoptr(JsonObject) payload = json_object_new();
	g_autofree gchar *key = releases_key(title_id);
	AxisJobSpec spec;

	json_object_set_int_member(payload, "title", title_id);
	memset(&spec, 0, sizeof(spec));
	spec.kind = AXIS_MUSIC_RELEASES_KIND;
	spec.queue = AXIS_META_QUEUE;
	spec.payload = payload;
	/* Before the refresh of what is stored (10): a person waits for it. */
	spec.priority = 20;
	spec.dedupe_key = key;
	spec.max_attempts = AXIS_MUSIC_RELEASES_ATTEMPTS;
	return axis_job_enqueue(conn, &spec, NULL, NULL, error);
}

gboolean
axis_music_queue_releases(
	AxisMusic  *self,
	gint64      title_id,
	GError    **error
){
	AxisDbConn *conn;
	gboolean ok;

	g_return_val_if_fail(self != NULL, FALSE);

	axis_music_forget_failure(self, AXIS_MUSIC_FAILED_RELEASES, title_id);
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = queue_releases_on(conn, title_id, error);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

gboolean
axis_music_releases_pending(
	AxisMusic  *self,
	gint64      title_id,
	gboolean   *pending,
	GError    **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *key = releases_key(title_id);
	const gchar *params[1];

	*pending = FALSE;
	params[0] = key;
	if (!axis_db_pool_exec(self->pool, "SELECT 1 FROM job WHERE dedupe_key = $1 AND state IN ('queued', 'running')", 1,
	        params, &result, error))
		return FALSE;
	*pending = axis_db_result_get_n_rows(result) > 0;
	return TRUE;
}

gboolean
axis_music_fetch_releases(
	AxisMusic     *self,
	gint64         title_id,
	GCancellable  *cancellable,
	GError       **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, title_id);
	g_autoptr(GError) local = NULL;
	const gchar *params[1];
	AxisMetaMusicRead read;
	gboolean ok;

	g_return_val_if_fail(self != NULL, FALSE);

	params[0] = id;
	/* Only an album in Music whose releases were never fetched: one that
	 * was is the refresh's (and an administrator's Try again queues the
	 * job only for one that was not). */
	if (!axis_db_pool_exec(self->pool, "SELECT 1 FROM music_album a JOIN meta_title t ON t.id = a.title_id"
	        " LEFT JOIN meta_music_group g ON g.title_id = t.id"
	        " WHERE a.title_id = $1::bigint AND t.kind = 'album' AND g.releases_fetched_at IS NULL", 1, params, &result,
	        error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 0)
		return TRUE;
	memset(&read, 0, sizeof(read));
	/* A busy MusicBrainz is asked again for as long as a run of recognition
	 * may be, so that its page shows no failure for that. */
	read.busy_until_us = g_get_monotonic_time() + (gint64)AXIS_MUSIC_IDENTIFY_RUN_S * G_USEC_PER_SEC;
	/* In the background lane: a person's look-ups go first. */
	ok = axis_meta_music_fetch_releases(self->meta, title_id, FALSE, cancellable, &read, &local);
	axis_meta_music_read_clear(&read);
	if (ok) {
		axis_music_forget_failure(self, AXIS_MUSIC_FAILED_RELEASES, title_id);
		return TRUE;
	}
	if ((cancellable != NULL && g_cancellable_is_cancelled(cancellable)) ||
	    g_error_matches(local, AXIS_META_ERROR, AXIS_META_ERROR_CANCELLED)) {
		g_set_error_literal(error, AXIS_JOB_ERROR, AXIS_JOB_ERROR_CANCELLED, "the daemon is stopping");
		return FALSE;
	}
	/* Remembered whatever failed, so that the album's page shows it and
	 * does not queue the job again at once. */
	axis_music_remember_failure(self, AXIS_MUSIC_FAILED_RELEASES, title_id, local->domain == AXIS_META_ERROR ?
		local->message : "Axis could not store them");
	g_message("music: the releases of album %" G_GINT64_FORMAT " were not fetched: %s", title_id, local->message);
	g_propagate_error(error, g_steal_pointer(&local));
	return FALSE;
}

/* Adds one album in the open transaction; refused when it is managed
 * already (*@album_id then the one managed). */
static gboolean
add_on(
	AxisMusic           *self,
	AxisDbConn          *conn,
	const AxisMusicAdd  *add,
	const gchar         *user,
	gint64              *album_id,
	GError             **error
){
	g_autofree gchar *title = g_strdup_printf("%" G_GINT64_FORMAT, add->title_id);
	g_autofree gchar *profile = NULL;
	g_autofree gchar *root = g_strdup_printf("%" G_GINT64_FORMAT, add->root_id);
	g_autofree gchar *label = NULL;
	g_autoptr(AxisDbResult) kind = NULL;
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *how = add->how != NULL ? add->how : "by_hand";
	g_autofree gchar *follow = g_strdup_printf("%" G_GINT64_FORMAT, add->follow_id);
	const gchar *params[6];
	gint64 profile_id = add->profile_id;
	const gchar *text;

	*album_id = 0;
	params[0] = title;
	if (!axis_db_conn_exec(conn, "SELECT kind FROM meta_title WHERE id = $1::bigint", 1, params, &kind, error))
		return FALSE;
	if (axis_db_result_get_n_rows(kind) == 0) {
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND, "there is no such album");
		return FALSE;
	}
	if (g_strcmp0(axis_db_result_get_text(kind, 0, 0), "album") != 0)
		return invalid(error, "that title is not an album");
	if (!check_choices(self, conn, &profile_id, add->root_id, error))
		return FALSE;
	profile = g_strdup_printf("%" G_GINT64_FORMAT, profile_id);
	params[1] = profile;
	params[2] = root;
	params[3] = user_of(user);
	params[4] = how;
	params[5] = follow;
	/* (Stage 4.)  An album the import folder adds comes with the songs put
	 * there: its switch is off, as one recognized on disk. */
	if (!axis_db_conn_exec(conn, "INSERT INTO music_album (title_id, profile_id, root_id, get_missing, added_by,"
	        " added_how, follow_id) VALUES ($1::bigint, $2::bigint, nullif($3::bigint, 0), $5 <> 'import_folder', $4,"
	        " $5, nullif($6::bigint, 0)) ON CONFLICT (title_id) DO NOTHING RETURNING id", 6, params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 0) {
		g_autoptr(AxisDbResult) existing = NULL;

		if (!axis_db_conn_exec(conn, "SELECT id FROM music_album WHERE title_id = $1::bigint", 1, params, &existing,
		        error))
			return FALSE;
		if (axis_db_result_get_n_rows(existing) == 1)
			*album_id = int_at(existing, 0, 0);
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXISTS, "Axis manages that album already");
		return FALSE;
	}
	*album_id = int_at(result, 0, 0);
	/* The artist it is by (its first credited one, never Various Artists)
	 * has albums in Axis now, with these choices for its next ones. */
	if (!axis_db_conn_exec(conn, "INSERT INTO music_artist (artist_id, profile_id, root_id, added_by)"
	        " SELECT c.artist_id, $2::bigint, nullif($3::bigint, 0), $4 FROM meta_music_credit c"
	        " JOIN meta_music_artist ar ON ar.id = c.artist_id"
	        " WHERE c.title_id = $1::bigint AND ar.mbid <> '" AXIS_META_MUSIC_VARIOUS_ARTISTS "'"
	        " ORDER BY c.position LIMIT 1 ON CONFLICT (artist_id) DO NOTHING", 4, params, NULL, error))
		goto failed;
	/* Its releases, when they were never fetched, by a job: nothing here
	 * waits for MusicBrainz. */
	{
		g_autoptr(AxisDbResult) never = NULL;

		if (!axis_db_conn_exec(conn, "SELECT 1 FROM meta_title t LEFT JOIN meta_music_group g ON g.title_id = t.id"
		        " WHERE t.id = $1::bigint AND g.releases_fetched_at IS NULL", 1, params, &never, error))
			goto failed;
		if (axis_db_result_get_n_rows(never) > 0 && !queue_releases_on(conn, add->title_id, error))
			goto failed;
	}
	label = axis_music_label_of(conn, add->title_id, error);
	if (label == NULL)
		goto failed;
	text = g_strcmp0(how, "artist_list") == 0 ? "Added from the artist's list, to get the whole album." :
		g_strcmp0(how, "follow") == 0 ? "Added by the follow of its artist, to get the whole album." :
		g_strcmp0(how, "request") == 0 ? "Added through the API, to get the whole album." :
		g_strcmp0(how, "import_folder") == 0 ? "Added by the import folder, with the songs put into it. Its switch is "
		"off: Axis does not look for the songs it lacks until you turn it on." :
		"Added by hand, to get the whole album.";
	if (!store_event(conn, *album_id, add->title_id, label, "added", text, user, error))
		goto failed;
	return TRUE;

failed:
	*album_id = 0;
	return FALSE;
}

/* @func in one transaction of a connection of the pool. */
static gboolean
in_transaction(
	AxisMusic  *self,
	gboolean  (*func)(AxisMusic *self, AxisDbConn *conn, gpointer data, GError **error),
	gpointer    data,
	GError    **error
){
	AxisDbConn *conn = axis_db_pool_acquire(self->pool, error);
	gboolean ok;

	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, error) && func(self, conn, data, error) && axis_db_conn_commit(conn, error);
	if (!ok)
		axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

typedef struct
{
	const AxisMusicAdd *add;
	const gchar        *user;
	gint64              album_id;
} AddOne;

static gboolean
add_one(
	AxisMusic   *self,
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	AddOne *one = data;

	return add_on(self, conn, one->add, one->user, &one->album_id, error) && artists_settle(conn, error);
}

gboolean
axis_music_add(
	AxisMusic           *self,
	const AxisMusicAdd  *add,
	const gchar         *user,
	gint64              *album_id,
	GError             **error
){
	AddOne one;
	gboolean ok;

	g_return_val_if_fail(self != NULL && add != NULL && album_id != NULL, FALSE);

	memset(&one, 0, sizeof(one));
	one.add = add;
	one.user = user;
	ok = in_transaction(self, add_one, &one, error);
	/* (Refused because Axis manages it already: the album is named.) */
	*album_id = one.album_id;
	if (ok)
		g_message("music: album %" G_GINT64_FORMAT " added by %s", one.album_id, user_of(user) != NULL ? user : "Axis");
	return ok;
}

typedef struct
{
	gint64        artist_id;
	const GArray *title_ids;
	gint64        profile_id;
	gint64        root_id;
	const gchar  *user;
	const gchar  *how;	/* NULL: "artist_list" */
	gint64        follow_id;
	guint         added;
} AddMany;

static gboolean
add_many_on(
	AxisMusic   *self,
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	AddMany *many = data;
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(GString) ids = g_string_new("{");
	g_autofree gchar *artist = g_strdup_printf("%" G_GINT64_FORMAT, many->artist_id);
	const gchar *params[2];
	gint64 found = 0;
	gint64 asked = 0;
	guint i;

	for (i = 0; i < many->title_ids->len; i++)
		g_string_append_printf(ids, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "", g_array_index(many->title_ids, gint64, i));
	g_string_append_c(ids, '}');
	params[0] = artist;
	params[1] = ids->str;
	/* Only the artist's own albums, as its page lists them: every pick an
	 * album whose credit names the artist, or none is added. */
	if (!axis_db_conn_exec(conn, "SELECT (SELECT count(DISTINCT c.title_id) FROM meta_music_credit c"
	        "  JOIN meta_title t ON t.id = c.title_id"
	        "  WHERE c.artist_id = $1::bigint AND t.kind = 'album' AND c.title_id = ANY($2::bigint[])),"
	        " (SELECT count(DISTINCT x) FROM unnest($2::bigint[]) x)", 2, params, &result, error))
		return FALSE;
	axis_db_result_get_int64(result, 0, 0, &found);
	axis_db_result_get_int64(result, 0, 1, &asked);
	if (found != asked)
		return invalid(error, "an album ticked is not one of this artist's");
	many->added = 0;
	for (i = 0; i < many->title_ids->len; i++) {
		g_autoptr(GError) local = NULL;
		AxisMusicAdd add;
		gint64 album_id = 0;

		memset(&add, 0, sizeof(add));
		add.title_id = g_array_index(many->title_ids, gint64, i);
		add.profile_id = many->profile_id;
		add.root_id = many->root_id;
		add.how = many->how != NULL ? many->how : "artist_list";
		add.follow_id = many->follow_id;
		if (add_on(self, conn, &add, many->user, &album_id, &local)) {
			many->added++;
			continue;
		}
		/* One that Axis manages already is passed over (nothing of the
		 * transaction failed: its insert did nothing). */
		if (g_error_matches(local, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXISTS))
			continue;
		g_propagate_error(error, g_steal_pointer(&local));
		return FALSE;
	}
	return artists_settle(conn, error);
}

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
){
	AddMany many;
	gboolean ok;

	g_return_val_if_fail(self != NULL && title_ids != NULL && added != NULL, FALSE);

	*added = 0;
	memset(&many, 0, sizeof(many));
	many.artist_id = artist_id;
	many.title_ids = title_ids;
	many.profile_id = profile_id;
	many.root_id = root_id;
	many.user = user;
	ok = in_transaction(self, add_many_on, &many, error);
	if (ok) {
		*added = many.added;
		g_message("music: %u albums of artist %" G_GINT64_FORMAT " added by %s", many.added, artist_id,
			user_of(user) != NULL ? user : "Axis");
	}
	return ok;
}

typedef struct
{
	gint64       album_id;
	gint64       profile_id;
	gint64       root_id;
	gint         on;		/* the switch: -1 unchanged */
	gboolean     choose;	/* the release chosen */
	gint64       release_id;
	gint64       accept;	/* the tracks with a song that a person said yes to; -1 any, G_MAXINT64 none yet */
	gint64       songs;	/* out: how many it leaves */
	gboolean     remove;
	const gchar *user;
} Change;

/* The album, locked, its title and label. */
static gboolean
album_locked(
	AxisDbConn   *conn,
	gint64        album_id,
	gint64       *title_id,
	gchar       **label,
	GError      **error
){
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, album_id);
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[1];

	params[0] = id;
	if (!axis_db_conn_exec(conn, "SELECT title_id FROM music_album WHERE id = $1::bigint FOR UPDATE", 1, params,
	        &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 0)
		return not_found(error);
	*title_id = int_at(result, 0, 0);
	*label = axis_music_label_of(conn, *title_id, error);
	return *label != NULL;
}

/* "the release of April 12, 2019, in XW, of 12 tracks (Deluxe edition)". */
static gchar *
release_words(
	AxisDbConn  *conn,
	gint64       release_id,
	gint64       title_id,
	gboolean    *gone,
	GError     **error
){
	g_autofree gchar *release = g_strdup_printf("%" G_GINT64_FORMAT, release_id);
	g_autofree gchar *title = g_strdup_printf("%" G_GINT64_FORMAT, title_id);
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(GString) text = NULL;
	g_autofree gchar *when = NULL;
	const gchar *params[2];

	params[0] = release;
	params[1] = title;
	if (!axis_db_conn_exec(conn, "SELECT release_date::text, date_precision, country, track_count, disambiguation,"
	        " gone FROM meta_music_release WHERE id = $1::bigint AND title_id = $2::bigint", 2, params, &result, error))
		return NULL;
	if (axis_db_result_get_n_rows(result) == 0) {
		invalid(error, "that is not a release of this album");
		return NULL;
	}
	*gone = bool_at(result, 0, 5);
	text = g_string_new("the release");
	when = date_text(axis_db_result_get_text(result, 0, 0),
		axis_meta_date_precision_from_string(axis_db_result_get_text(result, 0, 1)));
	if (when != NULL)
		g_string_append_printf(text, " of %s", when);
	if (axis_db_result_get_text(result, 0, 2) != NULL)
		g_string_append_printf(text, ", in %s", axis_db_result_get_text(result, 0, 2));
	g_string_append_printf(text, ", of %" G_GINT64_FORMAT " tracks", int_at(result, 0, 3));
	if (axis_db_result_get_text(result, 0, 4) != NULL)
		g_string_append_printf(text, " (%s)", axis_db_result_get_text(result, 0, 4));
	return g_string_free(g_steal_pointer(&text), FALSE);
}

/* What the album $1 is counted against: the release (0 for none), its tracks,
 * and how many of those have a present song. */
typedef struct
{
	gint64 release;
	gint64 tracks;
	gint64 songs;
} Counted;

static gboolean
counted_now(
	AxisDbConn   *conn,
	const gchar  *album,
	Counted      *counted,
	GError      **error
){
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[1] = { album };

	if (!axis_db_conn_exec(conn, "SELECT coalesce(" AXIS_MUSIC_COUNTED_SQL ", 0), " AXIS_MUSIC_TRACKS_SQL ", "
	        AXIS_MUSIC_SONGS_SQL " FROM music_album a WHERE a.id = $1::bigint", 1, params, &result, error))
		return FALSE;
	counted->release = int_at(result, 0, 0);
	counted->tracks = int_at(result, 0, 1);
	counted->songs = int_at(result, 0, 2);
	return TRUE;
}

/* The songs that matching them to the release left on no track of it, or on
 * one by their earlier match alone, or against the title in the file. */
static void
matched_names(
	GString                *text,
	const AxisMusicMatched *matched
){
	if (matched->left->len > 0) {
		g_autofree gchar *names = axis_music_names_said(matched->left, AXIS_MUSIC_UNPLACED_SAID);

		g_string_append_printf(text, " Nothing says which track %s: %s.", matched->left->len == 1 ? "this one is" :
			"these are", names);
	}
	if (matched->copies->len > 0) {
		g_autofree gchar *names = axis_music_names_said(matched->copies, AXIS_MUSIC_UNPLACED_SAID);

		g_string_append_printf(text, " Another file is on the track of %s: %s.", matched->copies->len == 1 ? "this one" :
			"these", names);
	}
	if (matched->earlier->len > 0) {
		g_autofree gchar *names = axis_music_names_said(matched->earlier, AXIS_MUSIC_UNPLACED_SAID);

		g_string_append_printf(text, " Only an earlier match says the track of %s, in whose tags Axis has read no title: %s.",
			matched->earlier->len == 1 ? "this one" : "these", names);
	}
	if (matched->by_id->len > 0) {
		g_autofree gchar *names = axis_music_names_said(matched->by_id, AXIS_MUSIC_UNPLACED_SAID);

		g_string_append_printf(text, " Only the recording id in the file says the track of %s, against the title: %s.",
			matched->by_id->len == 1 ? "this one" : "these", names);
	}
}

/* What the history, and the album's page after the press, say of the songs
 * matched to the release. */
static void
matched_words(
	GString                *text,
	const AxisMusicMatched *matched
){
	if (matched->songs == 0)
		return;
	if (matched->too_many) {
		g_string_append_printf(text, " Its songs in the library stay where they were: Axis matches at most %d songs to a "
			"release of at most %d tracks.", AXIS_MUSIC_ASSIGN_MAX_FILES, AXIS_MUSIC_ASSIGN_MAX_TRACKS);
		return;
	}
	g_string_append_printf(text, " %u of its %u songs in the library %s matched to that release's tracks.", matched->on,
		matched->songs, matched->on == 1 ? "is" : "are");
	matched_names(text, matched);
}

/* A choice that none of the songs is a track of. */
static gboolean
refuse_none(
	const AxisMusicMatched  *matched,
	GError                 **error
){
	if (matched->too_many)
		g_set_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED, "none of the album's songs in the library is on a "
			"track of that release, and Axis can't match them to it: it matches at most %d songs to a release of at most "
			"%d tracks. Nothing was changed. Choose another release", AXIS_MUSIC_ASSIGN_MAX_FILES,
			AXIS_MUSIC_ASSIGN_MAX_TRACKS);
	else
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED, "none of the album's songs in the library "
			"is a track of that release, by its recording or by its title and length. Nothing was changed. Choose another "
			"release; or, if the songs are that release's, correct the titles in their tags, scan the library folder, and "
			"then choose it again");
	return FALSE;
}

/*
 * (R10.)  The songs of the album matched to the release they are counted
 * against, now that a person chose it or dropped the one they had chosen
 * (@before is what it was counted against then, @without the release that
 * counts without a choice, @words the release that counts now), and what the
 * history says of it added to @text.  Songs that are all on the release that
 * counts after a drop stay as they are.  Refused when the album would have none
 * of its songs by it, but for @without chosen by hand, the way back.  A change
 * by which it lacks more songs than before turns Get this album off, so that
 * nothing is searched for because of it.  One that leaves it with fewer is
 * asked about first (Change.accept).
 */
static gboolean
songs_follow(
	AxisDbConn     *conn,
	Change         *change,
	gint64          title_id,
	const Counted  *before,
	gint64          without,
	const gchar    *words,
	GString        *text,
	GError        **error
){
	const gboolean chosen = change->release_id != 0;
	g_autoptr(AxisDbResult) elsewhere = NULL;
	g_autoptr(AxisDbResult) off = NULL;
	g_autofree gchar *album = g_strdup_printf("%" G_GINT64_FORMAT, change->album_id);
	g_autofree gchar *release = NULL;
	const gchar *params[2];
	AxisMusicMatched matched;
	Counted after;
	gboolean ok = FALSE;

	memset(&matched, 0, sizeof(matched));
	if (!counted_now(conn, album, &after, error))
		return FALSE;
	release = g_strdup_printf("%" G_GINT64_FORMAT, after.release);
	params[0] = album;
	params[1] = release;
	if (!axis_db_conn_exec(conn, "SELECT 1 FROM music_file f JOIN library_file lf ON lf.id = f.file_id"
	        " AND lf.state = 'present' LEFT JOIN meta_music_track t ON t.id = f.track_id"
	        " WHERE f.album_id = $1::bigint AND t.release_id IS DISTINCT FROM $2::bigint LIMIT 1", 2, params, &elsewhere,
	        error))
		return FALSE;
	if (after.release != 0 && (chosen || axis_db_result_get_n_rows(elsewhere) > 0)) {
		if (!axis_music_identify_match_songs(conn, change->album_id, title_id, after.release, TRUE, &matched, error) ||
		    !counted_now(conn, album, &after, error))
			goto done;
	}
	if (chosen && matched.songs > 0 && matched.on == 0 && after.release != without) {
		(void)refuse_none(&matched, error);
		goto done;
	}
	if (!chosen && before->songs > 0 && after.songs == 0) {
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED, "none of the album's songs in the library "
			"is a track of the release that they would be counted against, so the chosen release stays. Choose another "
			"release instead");
		goto done;
	}
	/* (An album with no song in the library is got as the release chosen.) */
	if ((!chosen || matched.songs > 0) && after.tracks - after.songs > before->tracks - before->songs &&
	    !axis_db_conn_exec(conn, "UPDATE music_album SET get_missing = false WHERE id = $1::bigint AND get_missing"
	        " RETURNING id", 1, params, &off, error))
		goto done;
	change->songs = after.songs;
	if (matched.songs > 0 && after.songs < before->songs && change->accept >= 0 && after.songs != change->accept) {
		g_autoptr(GString) ask = g_string_new(NULL);

		if (off != NULL && axis_db_result_get_n_rows(off) > 0)
			g_string_append(ask, "Get this album would be turned off, so that Axis doesn't look for the songs that the "
				"album would lack. ");
		g_string_append_printf(ask, "%u of the album's %u songs in the library would be on the tracks of %s. The album would "
			"have songs for %" G_GINT64_FORMAT " of its %" G_GINT64_FORMAT " tracks; of the release that counts now it has "
			"them for %" G_GINT64_FORMAT " of %" G_GINT64_FORMAT ".", matched.on, matched.songs, words, after.songs,
			after.tracks, before->songs, before->tracks);
		matched_names(ask, &matched);
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_ASK, ask->str);
		goto done;
	}
	if (off != NULL && axis_db_result_get_n_rows(off) > 0)
		g_string_append(text, " The album lacks more songs of that release, so Get this album is off now: Axis does not "
			"look for them until you turn it on.");
	matched_words(text, &matched);
	ok = TRUE;
done:
	axis_music_matched_clear(&matched);
	return ok;
}

static gboolean
change_on(
	AxisMusic   *self,
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	Change *change = data;
	g_autofree gchar *label = NULL;
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, change->album_id);
	g_autofree gchar *text = NULL;
	const gchar *params[3];
	const gchar *kind = "changed";
	gint64 title_id = 0;

	if (!album_locked(conn, change->album_id, &title_id, &label, error))
		return FALSE;
	params[0] = id;
	if (change->remove)
		return axis_music_remove_on(self, conn, change->album_id, title_id, label, "Removed from Music. Its details stay "
			"known.", change->user, error) && artists_settle(conn, error);
	if (change->choose) {
		g_autofree gchar *release = g_strdup_printf("%" G_GINT64_FORMAT, change->release_id);
		g_autoptr(GString) said = NULL;
		g_autoptr(AxisDbResult) without = NULL;
		g_autofree gchar *words = NULL;
		Counted before;

		if (!counted_now(conn, id, &before, error) ||
		    !axis_db_conn_exec(conn, "SELECT coalesce(" AXIS_MUSIC_COUNTED_SQL ", 0) FROM (SELECT id, title_id,"
		        " matched_release_id, NULL::bigint AS chosen_release_id FROM music_album) a WHERE a.id = $1::bigint", 1,
		        params, &without, error))
			return FALSE;
		if (change->release_id != 0) {
			gboolean gone = FALSE;

			words = release_words(conn, change->release_id, title_id, &gone, error);
			if (words == NULL)
				return FALSE;
			if (gone)
				return invalid(error, "MusicBrainz no longer lists that release");
			text = g_strdup_printf("Its songs are counted against %s, chosen by hand; only that release matches "
				"at import.", words);
		} else {
			text = g_strdup("The chosen release was dropped: its songs are counted against the reference release.");
		}
		params[1] = release;
		if (!axis_db_conn_exec(conn, "UPDATE music_album SET chosen_release_id = nullif($2::bigint, 0),"
		        " updated_at = now() WHERE id = $1::bigint", 2, params, NULL, error))
			return FALSE;
		said = g_string_new(text);
		if (!songs_follow(conn, change, title_id, &before, int_at(without, 0, 0), words != NULL ? words : "the release "
		        "that counts without a choice", said, error))
			return FALSE;
		g_free(text);
		text = g_strdup(said->str);
		kind = "release_chosen";
	} else if (change->on >= 0) {
		params[1] = change->on ? "true" : "false";
		if (!axis_db_conn_exec(conn, "UPDATE music_album SET get_missing = $2::boolean, updated_at = now()"
		        " WHERE id = $1::bigint", 2, params, NULL, error))
			return FALSE;
		text = g_strdup(change->on ? "Switched on: Axis is to get what it lacks." :
			"Stop looking: Axis does not look for it.");
	} else {
		g_autofree gchar *profile = NULL;
		g_autofree gchar *root = g_strdup_printf("%" G_GINT64_FORMAT, change->root_id);
		gint64 profile_id = change->profile_id;

		if (profile_id <= 0)
			return invalid(error, "choose a format profile");
		if (!check_choices(self, conn, &profile_id, change->root_id, error))
			return FALSE;
		profile = g_strdup_printf("%" G_GINT64_FORMAT, profile_id);
		params[1] = profile;
		params[2] = root;
		/* Another format profile may take what the last searches refused:
		 * the count of searches without an acceptable release starts over,
		 * the album is due at the next run, and the new profile's wait for a
		 * preferred format starts with its first search that has an answer. */
		if (!axis_db_conn_exec(conn, "UPDATE music_album SET searches_unfound = 0, next_search_at = NULL,"
		        " waiting_since = NULL WHERE id = $1::bigint AND profile_id <> $2::bigint", 2, params, NULL, error) ||
		    !axis_db_conn_exec(conn, "UPDATE music_album SET profile_id = $2::bigint,"
		        " root_id = nullif($3::bigint, 0), updated_at = now() WHERE id = $1::bigint", 3, params, NULL, error))
			return FALSE;
		text = g_strdup("Its format profile and library folder were saved.");
	}
	return store_event(conn, change->album_id, title_id, label, kind, text, change->user, error);
}

static gboolean
change(
	AxisMusic  *self,
	Change     *what,
	GError    **error
){
	return in_transaction(self, change_on, what, error);
}

gboolean
axis_music_edit(
	AxisMusic    *self,
	gint64        album_id,
	gint64        profile_id,
	gint64        root_id,
	const gchar  *user,
	GError      **error
){
	Change what;

	memset(&what, 0, sizeof(what));
	what.album_id = album_id;
	what.profile_id = profile_id;
	what.root_id = root_id;
	what.on = -1;
	what.user = user;
	return change(self, &what, error);
}

gboolean
axis_music_set_switch(
	AxisMusic    *self,
	gint64        album_id,
	gboolean      on,
	const gchar  *user,
	GError      **error
){
	Change what;

	memset(&what, 0, sizeof(what));
	what.album_id = album_id;
	what.on = on ? 1 : 0;
	what.user = user;
	return change(self, &what, error);
}

gboolean
axis_music_choose_release_asked(
	AxisMusic    *self,
	gint64        album_id,
	gint64        release_id,
	gint64        accept,
	gint64       *songs,
	const gchar  *user,
	GError      **error
){
	Change what;
	gboolean ok;

	memset(&what, 0, sizeof(what));
	what.album_id = album_id;
	what.on = -1;
	what.choose = TRUE;
	what.release_id = release_id;
	what.accept = accept;
	what.user = user;
	ok = change(self, &what, error);
	*songs = what.songs;
	return ok;
}

gboolean
axis_music_choose_release(
	AxisMusic    *self,
	gint64        album_id,
	gint64        release_id,
	const gchar  *user,
	GError      **error
){
	gint64 songs = 0;

	return axis_music_choose_release_asked(self, album_id, release_id, -1, &songs, user, error);
}

gboolean
axis_music_remove(
	AxisMusic    *self,
	gint64        album_id,
	const gchar  *user,
	GError      **error
){
	Change what;

	memset(&what, 0, sizeof(what));
	what.album_id = album_id;
	what.on = -1;
	what.remove = TRUE;
	what.user = user;
	return change(self, &what, error);
}

/* ── What a person said no to (stage 5) ─────────────────────────── */

/* The secondary types of a group as the store gives them (joined by
 * \x1f), as a list. */
static GPtrArray *
types_of(const gchar *joined)
{
	GPtrArray *types = g_ptr_array_new_with_free_func(g_free);
	g_auto(GStrv) parts = NULL;
	guint i;

	if (joined == NULL || joined[0] == '\0')
		return types;
	parts = g_strsplit(joined, "\x1f", -1);
	for (i = 0; parts[i] != NULL; i++)
		g_ptr_array_add(types, g_steal_pointer(&parts[i]));
	return types;
}

gchar *
axis_music_album_key(const gchar *title)
{
	g_autofree gchar *key = axis_release_title_key(title);

	if (key == NULL)
		return g_strdup("");
	if (g_utf8_strlen(key, -1) > 1000)
		return g_utf8_substring(key, 0, 1000);
	return g_steal_pointer(&key);
}

gboolean
axis_music_refuse_on(
	AxisDbConn   *conn,
	gint64        title_id,
	const gchar  *how,
	const gchar  *user,
	GError      **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(GPtrArray) types = NULL;
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, title_id);
	g_autofree gchar *key = NULL;
	g_autofree gchar *group = NULL;
	const gchar *params[5];

	params[0] = id;
	if (!axis_db_conn_exec(conn, "SELECT t.title, g.primary_type, array_to_string(g.secondary_types, E'\\x1f')"
	        " FROM meta_title t LEFT JOIN meta_music_group g ON g.title_id = t.id"
	        " WHERE t.id = $1::bigint AND t.kind = 'album'", 1, params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 0)
		return TRUE;
	types = types_of(axis_db_result_get_text(result, 0, 2));
	key = axis_music_album_key(axis_db_result_get_text(result, 0, 0));
	group = g_strdup_printf("%d", (gint)axis_music_group_of(axis_db_result_get_text(result, 0, 1), types));
	params[1] = key;
	params[2] = group;
	params[3] = how;
	params[4] = user_of(user);
	/* For each artist credited on it, by each of its MusicBrainz ids (a
	 * merged album keeps its former ones): a removal says more than an
	 * album left unticked, and the newest says who. */
	return axis_db_conn_exec(conn, "INSERT INTO music_follow_skip (artist_id, mbid, name_key, album_group, first_year,"
		" how, by_user) SELECT DISTINCT c.artist_id, e.value, $2, $3::smallint, nullif(t.year, 0), $4, $5"
		" FROM meta_title t JOIN meta_music_credit c ON c.title_id = t.id"
		" JOIN meta_external_id e ON e.title_id = t.id AND e.kind = 'album' AND e.scheme = '"
		AXIS_META_MUSICBRAINZ_SCHEME "' WHERE t.id = $1::bigint AND char_length(e.value) = 36"
		" ON CONFLICT (artist_id, mbid) DO UPDATE SET name_key = EXCLUDED.name_key,"
		" album_group = EXCLUDED.album_group, first_year = EXCLUDED.first_year,"
		" how = CASE WHEN EXCLUDED.how = 'removed' THEN 'removed' ELSE music_follow_skip.how END,"
		" by_user = EXCLUDED.by_user, skipped_at = now()", 5, params, NULL, error);
}

gboolean
axis_music_remove_on(
	AxisMusic    *self,
	AxisDbConn   *conn,
	gint64        album_id,
	gint64        title_id,
	const gchar  *label,
	const gchar  *text,
	const gchar  *user,
	GError      **error
){
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, album_id);
	const gchar *params[1];
	gboolean writes = FALSE;

	/* (What a run of Fix tags has in hand is known by the album's rows alone,
	 * and they go with it.) */
	if (!axis_music_fix_album_written(conn, album_id, &writes, error))
		return FALSE;
	if (writes) {
		g_autoptr(GPtrArray) parts = NULL;
		g_autofree gchar *where = g_strdup_printf("a.album_id = %" G_GINT64_FORMAT " AND " AXIS_LIBRARY_RENAMES_LEFT, album_id);
		gboolean renames = FALSE;

		if (!axis_music_move_in_hand(conn, album_id, &renames, error) ||
		    !axis_library_renames_list(NULL, conn, 0, where, &parts, error))
			return FALSE;
		if (renames && parts->len > 0) {
			g_autofree gchar *said = axis_library_renames_text(g_ptr_array_index(parts, 0), 5, FALSE);
			g_autofree gchar *advice = axis_library_renames_advice(FALSE, "album");

			g_set_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_IN_FLIGHT, "Axis renamed this album's files only in part, and "
				"only its own record says which file is which: %s %s", said, advice);
			return FALSE;
		}
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_IN_FLIGHT, renames ? "Axis is renaming this album's "
			"files. Remove the album once that is done." : "Fix tags is writing this album's files. Remove the album once that "
			"is done.");
		return FALSE;
	}
	if (!axis_music_fix_undo_active(conn, album_id, &writes, error))
		return FALSE;
	if (writes) {
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_IN_FLIGHT, "An undo of Fix tags still has to put this "
			"album's original files back. Remove the album once that is done, or stop the undo first.");
		return FALSE;
	}
	params[0] = id;
	/* No follow adds it again, whoever added it (stage 5).  (The album's
	 * events keep its name; this one no longer names it.) */
	return axis_music_refuse_on(conn, title_id, "removed", user, error) &&
		axis_music_fix_originals_end(conn, album_id, label, axis_music_recycle_retention(self), error) &&
		axis_db_conn_exec(conn, "DELETE FROM music_album WHERE id = $1::bigint", 1, params, NULL, error) &&
		store_event(conn, 0, title_id, label, "removed", text, user, error);
}

/* ── For the follows (axis-music-follow.c) ──────────────────────── */

gboolean
axis_music_in_transaction(
	AxisMusic  *self,
	gboolean  (*func)(AxisMusic *self, AxisDbConn *conn, gpointer data, GError **error),
	gpointer    data,
	GError    **error
){
	return in_transaction(self, func, data, error);
}

gboolean
axis_music_add_on(
	AxisMusic           *self,
	AxisDbConn          *conn,
	const AxisMusicAdd  *add,
	const gchar         *user,
	gint64              *album_id,
	GError             **error
){
	return add_on(self, conn, add, user, album_id, error);
}

gboolean
axis_music_add_picks_on(
	AxisMusic     *self,
	AxisDbConn    *conn,
	gint64         artist_id,
	const GArray  *title_ids,
	gint64         profile_id,
	gint64         root_id,
	const gchar   *how,
	gint64         follow_id,
	const gchar   *user,
	guint         *added,
	GError       **error
){
	AddMany many;

	memset(&many, 0, sizeof(many));
	many.artist_id = artist_id;
	many.title_ids = title_ids;
	many.profile_id = profile_id;
	many.root_id = root_id;
	many.user = user;
	many.how = how;
	many.follow_id = follow_id;
	if (!add_many_on(self, conn, &many, error))
		return FALSE;
	*added = many.added;
	return TRUE;
}

gboolean
axis_music_check_choices(
	AxisMusic    *self,
	AxisDbConn   *conn,
	gint64       *profile_id,
	gint64        root_id,
	GError      **error
){
	return check_choices(self, conn, profile_id, root_id, error);
}

gboolean
axis_music_artists_settle(
	AxisDbConn  *conn,
	GError     **error
){
	return artists_settle(conn, error);
}
