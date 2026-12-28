/*
 * axis-meta-musicbrainz.h - MusicBrainz as the details provider of music,
 * with covers from the Cover Art Archive
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * add-music-module, stage 1a.  MusicBrainz's web service (/ws/2/, fmt=json)
 * answers without a key: a search of artists, of release groups and of
 * recordings, an artist, a release group, an artist's release groups by
 * browse, a release group's releases with their media and tracks, and a
 * release (design.md section 2, "The calls").  An album is a release group
 * (AXIS_META_KIND_ALBUM), whose MusicBrainz id is its own id in the scheme
 * "musicbrainz".
 *
 * MusicBrainz allows one request a second from one address, on average, and
 * declines every request from an address above that with 503 until its rate
 * drops: the provider asks clearly under it, one request every
 * AXIS_META_MUSICBRAINZ_INTERVAL_MS with no burst, and its rate setting
 * cannot be raised above that (AxisMetaProviderInfo.max_rate).  It asks every application to name
 * itself, its version and a contact in its User-Agent, as
 * "Axis/<version> ( <contact> )": the contact is the setting music.contact
 * (the Music module's), an e-mail address or a web address, and the
 * project's repository address while it is not set.  Nothing else about the installation is sent.
 *
 * Covers come from the Cover Art Archive's own host, which answers with a
 * redirect to the Internet Archive: a front is asked for by a release
 * group's id (/release-group/<id>) or a release's (/release/<id>), at 250,
 * 500 or 1200 pixels, and followed at most twice, over HTTPS, to
 * archive.org and its subdomains only (AxisMetaProviderInfo.image_hosts).
 */

#ifndef AXIS_META_MUSICBRAINZ_H
#define AXIS_META_MUSICBRAINZ_H

#include "meta/axis-meta-musicbrainz-parse.h"
#include "meta/axis-meta-provider.h"

G_BEGIN_DECLS

#define AXIS_META_MUSICBRAINZ_API_ORIGIN   "https://musicbrainz.org"
#define AXIS_META_MUSICBRAINZ_IMAGE_ORIGIN "https://coverartarchive.org"

/* The setting whose address goes in the User-Agent (the Music module's). */
#define AXIS_META_MUSICBRAINZ_CONTACT_SETTING "music.contact"

/* The contact named while music.contact is not set: the project's public
 * repository, never anything of the installation. */
#define AXIS_META_MUSICBRAINZ_CONTACT_DEFAULT "https://github.com/averagenative/axis"

/* One request every 1.25 seconds for the whole installation, whatever the
 * setting: 0.8 a second, a fifth under MusicBrainz's one a second.  Axis
 * times its requests where it sends them, and MusicBrainz measures them where
 * they arrive, so two requests sent exactly a second apart can arrive closer
 * than that.  The quarter second between them takes that up, and every request
 * counts in it: one sent again after MusicBrainz asked Axis to wait, or
 * because its connection closed with no answer, a cover's (which goes to
 * another host), a person's search.  One connection is kept for them
 * (AxisHttpKept): its TLS handshake took 8 seconds on 2026-12-27, so the
 * pace is counted from when a request was sent (axis_meta_limiter_sent()),
 * and none takes its turn while another is out
 * (axis_meta_limiter_acquire_alone()).  (Until the first real collection,
 * 2026-12-27, it was 1.0, at the edge.) */
#define AXIS_META_MUSICBRAINZ_INTERVAL_MS 1250
#define AXIS_META_MUSICBRAINZ_RATE        (1000.0 / AXIS_META_MUSICBRAINZ_INTERVAL_MS)
/* The requests of an hour at that pace: 2,880. */
#define AXIS_META_MUSICBRAINZ_HOUR        (3600 * 1000 / AXIS_META_MUSICBRAINZ_INTERVAL_MS)

/*
 * Turned away because MusicBrainz is busy.  Its 503 with "Retry-After: 1"
 * and "X-RateLimit-Zone: global" is a limit of everyone's requests together,
 * which turns away a share of them whoever asks (measured on 2026-12-27: five
 * of eight, at one every two seconds), so the request is sent again at the
 * pace above, which honours the second asked for, with no growing pause.
 *
 * A person's request is sent at most this many times in all, and again only
 * within AXIS_META_MUSICBRAINZ_PERSON_BUSY_MS of when it was first sent (the
 * handshake before it does not count): six turns of the
 * pace are 6.25 seconds, and a turn may be taken by the background before the
 * first.  With six in ten turned away, six tries fail 5 times in 100 (two
 * failed 36 times).
 */
#define AXIS_META_MUSICBRAINZ_PERSON_TRIES   6
#define AXIS_META_MUSICBRAINZ_PERSON_BUSY_MS 7500
/* A busy MusicBrainz asks for a second.  A longer wait is asked of this
 * address, or is no matter of turns: it is not repeated against, whatever
 * its zone says. */
#define AXIS_META_MUSICBRAINZ_BUSY_WAIT_S    2

/* The most bytes of one answer read (design.md section 2): 4 MB, 4,000,000
 * bytes.  An honest answer of MusicBrainz's spends 15 to 21 bytes a value
 * written compactly (the fixtures), and at least 10, so one of this size
 * holds at most the JSON reader's most values (AXIS_JSON_MAX_NODES,
 * 400,000): the size is the limit an honest answer meets first, and the
 * assertion in axis-meta-musicbrainz.c (bytes <= 10 x values) keeps the two
 * in step.  The largest page MusicBrainz sends, of releases with their
 * tracks, is about a megabyte. */
#define AXIS_META_MUSICBRAINZ_MAX_ANSWER_BYTES (4 * 1000 * 1000)

/* A page of a browse holds at most this many entries. */
#define AXIS_META_MUSICBRAINZ_PAGE AXIS_META_MUSIC_PAGE

/* A search of artists asks for this many; one of albums or of recordings
 * for this many a page. */
#define AXIS_META_MUSICBRAINZ_ARTIST_RESULTS 10
#define AXIS_META_MUSICBRAINZ_GROUP_RESULTS  25

#define AXIS_META_MUSICBRAINZ_ATTRIBUTION \
	"Music details from MusicBrainz; covers from the Cover Art Archive."
#define AXIS_META_MUSICBRAINZ_ATTRIBUTION_URL "https://musicbrainz.org"

/* MusicBrainz's pages for people: where its rules for the web service are,
 * and an entity's own page ("release-group", "artist", "release"). */
#define AXIS_META_MUSICBRAINZ_RULES_URL "https://musicbrainz.org/doc/MusicBrainz_API/Rate_Limiting"
#define AXIS_META_COVERART_URL          "https://coverartarchive.org"

const AxisMetaProviderInfo *
axis_meta_musicbrainz_get_info(void);

/**
 * axis_meta_musicbrainz_is_busy:
 * @status: an answer's status
 * @wait_s: its Retry-After in seconds, -1 for none
 * @zone: its X-RateLimit-Zone in lower case, "" for none
 *
 * Whether the answer says that MusicBrainz is busy, and not that this address
 * or Axis asks too much: a 503 that asks for a wait of at most
 * %AXIS_META_MUSICBRAINZ_BUSY_WAIT_S seconds, by a limit of the whole service
 * ("global"), of its search servers ("search", which shed load: assumption
 * A1), or with no zone named.  Any other zone, a longer wait and a 429 are
 * this address's.
 */
gboolean
axis_meta_musicbrainz_is_busy(
	guint        status,
	gint64       wait_s,
	const gchar *zone
);

/* The path on the image origin of cover @ref ("/release-group/<id>" or
 * "/release/<id>") at @size: its front at 250, 500 or 1200 pixels; %NULL for
 * a reference of another form. */
gchar *
axis_meta_musicbrainz_image_path(
	const gchar     *ref,
	AxisMetaArtSize  size
);

/* The address of @mbid's page at MusicBrainz, for an entity of @type
 * ("artist", "release-group", "release"); %NULL for an id that is not one. */
gchar *
axis_meta_musicbrainz_page_url(
	const gchar *type,
	const gchar *mbid
);

/**
 * axis_meta_musicbrainz_query:
 * @field: the search's field ("artist", "releasegroup", "recording")
 * @words: what a person typed
 * @artist: (nullable): an artist's name to add ("AND artist:")
 *
 * The query MusicBrainz's search is sent, before it is escaped for the
 * address: each field's words between double quotes, escaped
 * (axis_meta_music_query_words()), the whole query at most
 * %AXIS_META_MUSIC_QUERY_MAX_BYTES bytes (spec: "Syntax in the words"); an
 * artist's name takes at most half of what the words may take.
 *
 * Returns: (transfer full) (nullable): the query, %NULL when no words are
 *   left
 */
gchar *
axis_meta_musicbrainz_query(
	const gchar *field,
	const gchar *words,
	const gchar *artist
);

/**
 * axis_meta_musicbrainz_words_query:
 * @field: the search's field ("releasegroup")
 * @words: (array zero-terminated=1): what may be there: each some words with
 *   a space between them
 * @artists: (array zero-terminated=1): the artists it may be by, written so
 *
 * The query of a search that is no phrase: every word of one of @words, in
 * any order, and every word of one of @artists: "releasegroup:(harbour AND
 * lights) AND artist:((bo AND sample) OR (ann AND example))".  Each word is
 * escaped (axis_meta_music_query_words()) and in lower case, since AND, OR
 * and NOT are the search's own; words are never cut in two.  The whole is at
 * most %AXIS_META_MUSIC_QUERY_MAX_BYTES bytes: of the first of @words and of
 * @artists the last words are left out when they do not fit, and each
 * further one is left out whole.
 *
 * Returns: (transfer full) (nullable): the query, %NULL when no words are
 *   left of either
 */
gchar *
axis_meta_musicbrainz_words_query(
	const gchar        *field,
	const gchar *const *words,
	const gchar *const *artists
);

/**
 * axis_meta_musicbrainz_artist_words_query:
 * @field: the search's field ("releasegroup")
 * @words: some words with a space between them
 * @artist_mbid: the MusicBrainz id of the artist
 *
 * The query of a search among one artist's albums: any of @words, and the
 * artist by its id: "releasegroup:(all OR harbour OR lights) AND arid:...".
 * The words are written as in axis_meta_musicbrainz_words_query(), and the
 * last ones left out when they do not fit.  MusicBrainz lists first what has
 * the most of the words.
 *
 * Returns: (transfer full) (nullable): the query, %NULL when no words are
 *   left
 */
gchar *
axis_meta_musicbrainz_artist_words_query(
	const gchar *field,
	const gchar *words,
	const gchar *artist_mbid
);

G_END_DECLS

#endif /* AXIS_META_MUSICBRAINZ_H */
