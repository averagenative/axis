/*
 * axis-meta-musicbrainz-assumed.h - what Axis takes as given about
 * MusicBrainz's web service and the Cover Art Archive where their pages are
 * silent or were only read, never tried
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The items are assumptions A1 to A8 and A42 of add-music-module
 * (design.md, "Assumptions to verify").  Task 1.6, the scripted session
 * against the real MusicBrainz, ran three times with the project's address
 * as its contact.  MusicBrainz's own load stopped the first two early:
 *
 *   2026-12-24, at one request a second: its first request was answered
 *   503, and it stopped there (nothing tried again, the Cover Art Archive
 *   not asked).
 *   2026-12-25, at one request every 2 seconds, a 503 tried at most twice
 *   more after the wait asked for: 5 requests to musicbrainz.org, none to
 *   coverartarchive.org.  The search of artists was answered 503, then 200;
 *   the look-up of an artist 503 three times, and the session stopped.
 *
 * The third, on 2026-12-25 (stage 1c's start), at one request every 3
 * seconds, ran to its end with no 503: 13 requests to musicbrainz.org (11
 * calls of the web service and two pages of its documentation), 4 to
 * coverartarchive.org and 4 to archive.org's hosts, the redirects of two
 * covers followed by hand.  It asked an artist of about 600 release groups,
 * an album of about 40 releases, and a release group credited to two
 * artists.
 *
 * So A1, A2, A3, A4, A6, A7 and A42 are CONFIRMED, the shapes of every call
 * of design.md section 2 are CONFIRMED and read as Axis reads them, A8 is
 * CONFIRMED as far as the session could see and its rate limit is still
 * contradictory, and A5 is STILL ASSUMED (no merged id was known to the
 * session, and the web service lists none).  Nothing that the session saw
 * changed the code.  The stand-in of tests/test-meta-musicbrainz.c answers
 * as these items say, and the recorded shapes in
 * tests/fixtures/musicbrainz/recorded/ are read by its tests
 * (/meta/musicbrainz/parse/recorded-...).
 *
 * Read (not assumptions): the web service at https://musicbrainz.org/ws/2/
 * with fmt=json; one request a second on average for each client, and a
 * User-Agent that names the application, its version and a contact; the
 * search syntax of Lucene, whose characters are escaped with a backslash;
 * browse pages of at most 100; the Cover Art Archive at
 * https://coverartarchive.org with front-250, front-500 and front-1200 of a
 * release and of a release group, redirected to archive.org.
 */

#ifndef AXIS_META_MUSICBRAINZ_ASSUMED_H
#define AXIS_META_MUSICBRAINZ_ASSUMED_H

/* A1. A 503 of MusicBrainz carries Retry-After.  CONFIRMED (2026-12-24, and
 * again 2026-12-25): every 503 of both sessions carried Retry-After: 1 and a
 * JSON body of one member, "error".  X-RateLimit-Zone and X-RateLimit-Who
 * named the limit that refused it: "global" (the whole service's) or
 * "search" with "search-shed" (the search servers shedding load), never this
 * address's own.  So a 503 comes from others' load as well as from Axis's
 * own pace, and one second's wait does not always end it: a look-up was
 * refused three times in 8 seconds.  The metadata layer pauses the provider
 * for the time asked, and the provider sends the request again: at its pace
 * for as long as the caller's time allows when the zone is one of these two,
 * and once more when it is another (axis-meta-musicbrainz.c, get(); on
 * 2026-12-27 five of eight requests were turned away by "global"); a
 * 503 without Retry-After backs off after the second in a row, as for every
 * provider.  A 200 names the limit in X-RateLimit-Limit,
 * X-RateLimit-Remaining and X-RateLimit-Reset, which Axis does not read. */
#define AXIS_META_MUSICBRAINZ_RETRIES_AFTER_WAIT 1

/* A2. A browse of release groups by artist with no type gives every primary
 * and secondary type.  CONFIRMED (2026-12-25): its first two pages gave the
 * primary types Album, Single, EP, Broadcast and Other, groups with no
 * primary type at all (null, with a null "primary-type-id"), and the
 * secondary types Compilation, Live, Remix, Soundtrack, Demo and Interview.
 * The browse asks for no type, so that the reviewed list can show singles
 * and live albums unticked.  A group with no primary type is read with none
 * (axis-meta-musicbrainz-parse.c, word()), and its "first-release-date" may
 * be the empty text, read as no date. */

/* A3. The count of a browse is named "release-group-count" (and its offset
 * "release-group-offset"); of a browse of releases, "release-count" and
 * "release-offset".  CONFIRMED (2026-12-25), each a whole number, and the
 * page's list "release-groups" or "releases".  A page of releases with
 * inc=recordings holds fewer than asked for: the real one held 31 of 39
 * releases at limit=100, 483 tracks, so that the next offset is the
 * releases the page gave, as read_pages() advances it.  Without a count
 * the pages are read until one is short of a full page or brings nothing,
 * and at most AXIS_META_MUSIC_MAX_PAGES of them (axis-meta-music-fetch.c,
 * read_pages()). */
#define AXIS_META_MUSICBRAINZ_GROUPS_COUNT    "release-group-count"
#define AXIS_META_MUSICBRAINZ_GROUPS_OFFSET   "release-group-offset"
#define AXIS_META_MUSICBRAINZ_RELEASES_COUNT  "release-count"
#define AXIS_META_MUSICBRAINZ_RELEASES_OFFSET "release-offset"

/* A4. A browse of release groups by artist lists a group under every artist
 * of its credit.  CONFIRMED (2026-12-25): the browse of one artist listed
 * groups whose credit names it second ("<other> vs. <it>", "<other> feat.
 * <it>") as well as first, and listed none whose credit does not name it.
 * A duo that MusicBrainz keeps as an artist of its own ("A | B") is one
 * credit of that artist, not two.  The browse asks for each group's credit
 * (inc=artist-credits), which design.md section 2 did not name: the credit
 * is stored, and an artist's albums are read from the credits, so an album
 * of two artists is each one's whatever the browse of the other gives. */
#define AXIS_META_MUSICBRAINZ_BROWSE_INC "artist-credits"

/* A5. A look-up of a merged id answers with the entity it was merged into,
 * under that entity's id.  STILL ASSUMED: the session of 2026-12-25 knew
 * no merged id to ask for, and the web service lists none.  An answer
 * whose id is not the one asked for is taken as such a merge: the album
 * takes the new id and keeps the old one beside it, and two stored albums
 * become one
 * (axis-meta-musicbrainz.c, mb_title(); axis-meta-store.c).  An artist's
 * merge is handled the same way (meta_music_artist.former_mbids), and an
 * answer that names an artist by a former id changes nothing of it
 * (axis-meta-music-store.c, task 1.77). */

/* A6. MusicBrainz's core data is released under CC0.  CONFIRMED (2026-12-25)
 * by its page of the data's licence (musicbrainz.org/doc/About/Data_License):
 * the core data under CC0, the rest of the database (supplementary data)
 * under a Creative Commons licence that forbids commercial use.  Nothing in
 * the code depends on it: every page that shows its details names
 * MusicBrainz and links to the entity there. */

/* A7. Two redirects reach every image of the Cover Art Archive: from
 * coverartarchive.org to archive.org's download host, then to one of its
 * storage hosts.  CONFIRMED (2026-12-25) for a release group's front-500
 * and a release's front-1200: a 307 from coverartarchive.org to
 * https://archive.org/download/..., a 302 from there to a storage host
 * under .archive.org, over HTTPS, then 200 with image/jpeg.  A JSON
 * listing (/release/<mbid>/, /release-group/<mbid>/), which Axis does not
 * ask for, is a 307 to an index.json at archive.org.  Only these hosts are
 * followed, over HTTPS, at most AXIS_HTTP_MAX_IMAGE_REDIRECTS times, with
 * nothing of the installation sent. */
#define AXIS_META_COVERART_REDIRECT_HOST       "archive.org"
#define AXIS_META_COVERART_REDIRECT_SUBDOMAINS ".archive.org"

/* A8. How the Cover Art Archive chooses a release group's front beyond "the
 * community", and its rate limit, about which its page says both that there
 * is none and that a rate exceeded is 503.  CONFIRMED as far as could be
 * seen (2026-12-25): a group's front is the front of one of its releases,
 * which the community chose ("the image that is most suitable to be called
 * the front", intentionally vague); the session's group's front came from
 * a release other than the first official one of the browse.  Its page
 * still says both "no rate limiting rules in place" and "503 if the user
 * has exceeded their rate limit", and its answers carried no X-RateLimit
 * header, so the limit stays unknown.  Axis asks for the reference
 * release's front when the release says it has one ("cover-art-archive"
 * with "front": true in the release's answer), else the group's; covers
 * take the same limiter as MusicBrainz's answers (one a second), and a 503
 * pauses both. */

/* A42. An artist's look-up takes inc=aliases.  CONFIRMED (2026-12-25), and
 * not used: the look-up asks for no inc.  Asked with it, the answer has
 * "aliases", each with name, sort-name, type, type-id, locale, primary,
 * begin, end and ended; a search of artists gives them without being asked
 * and names the dates begin-date and end-date instead.  Axis reads neither
 * yet. */

/* The other calls of design.md section 2.  CONFIRMED (2026-12-25) as
 * axis-meta-musicbrainz-parse.c reads them, with no entry left out:
 *
 *   The look-up of an artist: its members as the search's but no score,
 *   and "disambiguation" always there, the empty text when there is none
 *   (read as none), as in a browse's and a release's answers.
 *   A browse of release groups: each group's "id", "title",
 *   "disambiguation", "first-release-date" (YYYY, YYYY-MM, YYYY-MM-DD or
 *   empty), "primary-type", "secondary-types" and, asked for,
 *   "artist-credit" (each "name", "joinphrase", "artist").
 *   A browse of releases and the look-up of one: each release's "status",
 *   "date", "country" (or null), "barcode" (the empty text or null),
 *   "label-info" (each "catalog-number" and "label"), "release-events",
 *   "cover-art-archive" ("front" true or false), and "media", each with
 *   "position", "format", "title" (often empty), "track-count",
 *   "track-offset" and "tracks": each track's "id", "position" (a number),
 *   "number" (a text, "A1" on a record), "title" and "length" (a whole
 *   number of milliseconds), which may differ from its recording's, and
 *   its "recording" with "id", "title", "length" and, in a look-up asked
 *   with isrcs, "isrcs" (a list); the look-up adds "release-group".
 *   A search of release groups and of recordings: "count", "offset" and
 *   their lists, each entry with a "score".
 *
 * The search of artists (design.md section 2, call 1).  CONFIRMED
 * (2026-12-25) as axis-meta-musicbrainz-parse.c reads it: the members
 * "count", "offset" and "artists"; each artist's "id", "name", "sort-name",
 * "type" ("Person", "Group") and "score", a whole number from 0 to 100, not
 * text; "country" only when it is known and "disambiguation" only when
 * there is one, never as an empty text; other members (areas, life-span,
 * tags, aliases) that the reader passes over.  The reader read every artist
 * of the real answer and left none out
 * (/meta/musicbrainz/parse/recorded-artists reads its shape). */

#endif /* AXIS_META_MUSICBRAINZ_ASSUMED_H */
