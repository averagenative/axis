/*
 * axis-meta-musicbrainz-assumed.h - what Axis takes as given about
 * MusicBrainz's web service and the Cover Art Archive where their pages are
 * silent or were only read, never tried
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The items are assumptions A1 to A8 and A42 of add-music-module
 * (design.md, "Assumptions to verify").  Task 1.6, the scripted session
 * against the real MusicBrainz, ran on 2026-12-24 at one request a second
 * with the project's address as its contact: MusicBrainz answered its first
 * request with 503, and the session stopped there, as its brief said (no
 * request was retried, and the Cover Art Archive was not asked).  So A1 is
 * CONFIRMED and every other item is STILL ASSUMED; the next session tries
 * them and marks each CONFIRMED, WRONG (and what changed) or STILL ASSUMED,
 * as axis-meta-tvdb-assumed.h does for TheTVDB.  The stand-in of
 * tests/test-meta-musicbrainz.c answers as these items say, so the tests
 * prove Axis follows them, not that MusicBrainz does.  What the session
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

/* A1. A 503 of MusicBrainz carries Retry-After.  CONFIRMED (2026-12-24): the
 * session's first request was answered 503 with Retry-After: 1 and a JSON
 * body of one member, "error"; X-RateLimit-Zone and X-RateLimit-Who said the
 * limit was the whole service's, not this address's.  So a 503 can come
 * from others' load as well as from Axis's own pace.  The metadata layer
 * pauses the provider for the time asked, and the provider sends the
 * request once more when the pause ends within the caller's time
 * (axis-meta-musicbrainz.c, get()); a 503 without Retry-After backs off
 * after the second in a row, as for every provider. */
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
 * merge is handled the same way (meta_music_artist.former_mbids). */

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

/* A42. An artist's look-up takes inc=aliases.  STILL ASSUMED, and not used
 * yet: the look-up asks for no inc; the header's search, later in stage 1a,
 * would use the aliases. */

#endif /* AXIS_META_MUSICBRAINZ_ASSUMED_H */
