/*
 * axis-meta-musicbrainz-assumed.h - what Axis takes as given about
 * MusicBrainz's web service and the Cover Art Archive where their pages are
 * silent or were only read, never tried
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The items are assumptions A1 to A8 and A42 of add-music-module
 * (design.md, "Assumptions to verify").  Task 1.6, the scripted session
 * against the real MusicBrainz, ran twice with the project's address as its
 * contact, and each time MusicBrainz's own load stopped it early:
 *
 *   2026-12-24, at one request a second: its first request was answered
 *   503, and it stopped there (nothing tried again, the Cover Art Archive
 *   not asked).
 *   2026-12-25, at one request every 2 seconds, a 503 tried at most twice
 *   more after the wait asked for: 5 requests to musicbrainz.org, none to
 *   coverartarchive.org.  The search of artists was answered 503, then 200;
 *   the look-up of an artist 503 three times, and the session stopped.
 *
 * So A1 is CONFIRMED, the shape of the search of artists (design.md
 * section 2, call 1) is CONFIRMED and read as Axis reads it, and every
 * other item is STILL ASSUMED; the next session tries them and marks each
 * CONFIRMED, WRONG (and what changed) or STILL ASSUMED, as
 * axis-meta-tvdb-assumed.h does for TheTVDB.  The stand-in of
 * tests/test-meta-musicbrainz.c answers as these items say, so the tests
 * prove Axis follows them, not that MusicBrainz does.  What the sessions
 * recorded, in shape only, is in tests/fixtures/musicbrainz/recorded/.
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
 * for the time asked, and the provider sends the request once more when the
 * pause ends within the caller's time (axis-meta-musicbrainz.c, get()); a
 * 503 without Retry-After backs off after the second in a row, as for every
 * provider.  A 200 names the limit in X-RateLimit-Limit,
 * X-RateLimit-Remaining and X-RateLimit-Reset, which Axis does not read. */
#define AXIS_META_MUSICBRAINZ_RETRIES_AFTER_WAIT 1

/* A2. A browse of release groups by artist with no type gives every primary
 * and secondary type.  STILL ASSUMED.  The browse asks for no type, so that
 * the reviewed list can show singles and live albums unticked. */

/* A3. The count of a browse is named "release-group-count" (and its offset
 * "release-group-offset"); of a browse of releases, "release-count" and
 * "release-offset".  STILL ASSUMED: read in other software.  Without a count
 * the pages are read until one is short of a full page or brings nothing,
 * and at most AXIS_META_MUSIC_MAX_PAGES of them (axis-meta-music-fetch.c,
 * read_pages()). */
#define AXIS_META_MUSICBRAINZ_GROUPS_COUNT    "release-group-count"
#define AXIS_META_MUSICBRAINZ_GROUPS_OFFSET   "release-group-offset"
#define AXIS_META_MUSICBRAINZ_RELEASES_COUNT  "release-count"
#define AXIS_META_MUSICBRAINZ_RELEASES_OFFSET "release-offset"

/* A4. A browse of release groups by artist lists a group under every artist
 * of its credit.  STILL ASSUMED.  The browse asks for each group's credit
 * (inc=artist-credits), which design.md section 2 did not name: the credit
 * is stored, and an artist's albums are read from the credits, so an album
 * of two artists is each one's whatever the browse of the other gives. */
#define AXIS_META_MUSICBRAINZ_BROWSE_INC "artist-credits"

/* A5. A look-up of a merged id answers with the entity it was merged into,
 * under that entity's id.  STILL ASSUMED.  An answer whose id is not the one
 * asked for is taken as such a merge: the album takes the new id and keeps
 * the old one beside it, and two stored albums become one
 * (axis-meta-musicbrainz.c, mb_title(); axis-meta-store.c).  An artist's
 * merge is handled the same way (meta_music_artist.former_mbids), and an
 * answer that names an artist by a former id changes nothing of it
 * (axis-meta-music-store.c, task 1.77). */

/* A6. MusicBrainz's core data is released under CC0.  STILL ASSUMED; nothing
 * in the code depends on it: every page that shows its details names
 * MusicBrainz and links to the entity there. */

/* A7. Two redirects reach every image of the Cover Art Archive: from
 * coverartarchive.org to archive.org's download host, then to one of its
 * storage hosts.  STILL ASSUMED.  Only these hosts are followed, over
 * HTTPS, at most AXIS_HTTP_MAX_IMAGE_REDIRECTS times, with nothing of the
 * installation sent. */
#define AXIS_META_COVERART_REDIRECT_HOST       "archive.org"
#define AXIS_META_COVERART_REDIRECT_SUBDOMAINS ".archive.org"

/* A8. How the Cover Art Archive chooses a release group's front beyond "the
 * community", and its rate limit, about which its page says both that there
 * is none and that a rate exceeded is 503.  STILL ASSUMED.  Axis asks for
 * the reference release's front when the release says it has one, else the
 * group's; covers take the same limiter as MusicBrainz's answers (one a
 * second), and a 503 pauses both. */

/* A42. An artist's look-up takes inc=aliases.  STILL ASSUMED, and not used:
 * the look-up asks for no inc.  The session of 2026-12-25 stopped at that
 * look-up.  A search of artists gives each artist's aliases without being
 * asked (each with name, sort-name, type, locale, primary, begin-date and
 * end-date), which Axis does not read yet. */

/* The search of artists (design.md section 2, call 1).  CONFIRMED
 * (2026-12-25) as axis-meta-musicbrainz-parse.c reads it: the members
 * "count", "offset" and "artists"; each artist's "id", "name", "sort-name",
 * "type" ("Person", "Group") and "score", a whole number from 0 to 100, not
 * text; "country" only when it is known and "disambiguation" only when
 * there is one, never as an empty text; other members (areas, life-span,
 * tags, aliases) that the reader passes over.  The reader read every artist
 * of the real answer and left none out
 * (/meta/musicbrainz/parse/recorded-artists reads its shape). */

#endif /* AXIS_META_MUSICBRAINZ_ASSUMED_H */
