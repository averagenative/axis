/*
 * axis-meta-tvdb-assumed.h - what Axis takes as given about TheTVDB's API
 * version 4 where its public documentation is silent, and what one session
 * against the real service on 2026-11-30 showed of it
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Everything below was first inferred, not read in TheTVDB's public
 * documentation.  The session (tvdb-keys-and-default-source, design.md)
 * ran Axis's own client against api4.thetvdb.com with a real key: 25
 * requests, the login, the key test, a search, five series' records, the
 * aired order of three series (one over three pages), a DVD order, a series
 * that does not exist and the remote-id lookups.  Each item says what the
 * session found: CONFIRMED, WRONG (and what changed), or STILL ASSUMED.  The
 * recorded answers, made up by tests/tools/scrub-fixture.py --tvdb, are in
 * tests/fixtures/tvdb/recorded/.  No other file holds an assumption about
 * TheTVDB: the provider (axis-meta-tvdb.c) and its parser
 * (axis-meta-tvdb-parse.c) take each from here.
 *
 * Read (not assumptions): the API's address https://api4.thetvdb.com; POST
 * /v4/login with {"apikey", "pin"} answering data.token; the bearer header;
 * the endpoints' paths; the episode orders' type strings; remoteIds as {id,
 * type, sourceName}; an episode's fields; three-letter language codes.  The
 * session confirmed each, and that the token is a JWT valid 30 days that
 * carries the key and the PIN in its payload: it is as secret as the key.
 */

#ifndef AXIS_META_TVDB_ASSUMED_H
#define AXIS_META_TVDB_ASSUMED_H

/* 1. The image host.  CONFIRMED: every image address in a series' record
 * and a search's results is a full address on this origin, under /banners/
 * (posters/, series/<id>/posters/ and v4/series/<id>/posters/ all occur).
 * An episode's image is a path on it, not a full address (Axis reads none).
 * A series with no poster names a placeholder, which is no poster. */
#define AXIS_META_TVDB_IMAGE_ORIGIN "https://artworks.thetvdb.com"
#define AXIS_META_TVDB_MISSING_IMAGE "/banners/images/missing/"

/* 2. Thumbnails.  WRONG as first written: a search's result has a
 * "thumbnail", the image's name with "_t" before its extension.  Axis never
 * shows TheTVDB's artwork (its terms grant no right to), so it asks for no
 * thumbnail: every size is the image's own address. */
#define AXIS_META_TVDB_THUMBNAILS 0

/* 3. Remote ids' source names.  CONFIRMED: "IMDB" (type 2) and
 * "TheMovieDB.com" (type 12), in a record's remoteIds and a search's
 * remote_ids alike.  Compared exactly. */
#define AXIS_META_TVDB_REMOTE_IMDB "IMDB"
#define AXIS_META_TVDB_REMOTE_TMDB "TheMovieDB.com"

/* 4. /search/remoteid/{id} by a TMDb id.  ANSWERED: it takes one, and
 * answers every record that names that number, a film's ("movie") beside a
 * series' ("series"): TMDb numbers films and series apart.  Axis still asks
 * it only IMDb ids (TMDb's own record names the series' TheTVDB id); were it
 * to ask a TMDb id, only the series entries would count, as the parser
 * already reads them. */
#define AXIS_META_TVDB_REMOTEID_TAKES_TMDB 0

/* 5. The episodes of an order.  CONFIRMED that the language variant,
 * /series/{id}/episodes/{order}/{lang}?page=N, has the episodes in
 * data.episodes; the rest of data is the series' own record (not under
 * data.series, as the documentation's example has it).  A page holds 500
 * episodes; links has prev, self and next (a full address, or null on the
 * last page), total_items and page_size.  A page is followed by another
 * while links.next is a non-empty string (its address is never requested),
 * up to this many pages (10,000 episodes; the longest series asked had
 * three pages). */
#define AXIS_META_TVDB_EPISODES_PATH  "/v4/series/%s/episodes/%s/%s?page=%u"
#define AXIS_META_TVDB_EPISODE_PAGES  20

/* 6. Which orders a series has.  CONFIRMED: its extended record's seasons,
 * each with type.type, name them (the absolute order is among them, and is
 * no source); the record also lists them in seasonTypes and names its
 * default in defaultSeasonType.  A season of the record has no name. */
#define AXIS_META_TVDB_SEASON_TYPE_MEMBER "type"

/* 7. A series' state: status.name.  CONFIRMED "Continuing" and "Ended";
 * "Upcoming" STILL ASSUMED (no series asked was upcoming).  A continuing
 * series' lastAired can be a date to come (its last episode scheduled). */
#define AXIS_META_TVDB_STATUS_CONTINUING "Continuing"
#define AXIS_META_TVDB_STATUS_ENDED      "Ended"
#define AXIS_META_TVDB_STATUS_UPCOMING   "Upcoming"

/* 8. Answers and errors.  CONFIRMED: every answer of the API is an object
 * whose "status" is "success" with the payload in "data".  A series that
 * does not exist is a 404 with {"status": "failure", "message":
 * "NotFoundException: not found", "data": null}; a refused key is a 401 to
 * the login with {"status": "failure", "message": "InvalidAPIKey: apikey
 * invalid", "data": null}; a token that is not good is a 401 with only
 * {"message": "Unauthorized"} (no status), which the layer acts on by its
 * status before anything reads the body.  Any other status, even in a 2xx
 * answer, is an answer that cannot be used (its "message" is never shown:
 * it is the provider's text).  A 403 to the login is taken as a 401 (not
 * seen).  A 429 for too many requests is STILL ASSUMED (not seen, and no
 * answer carries a rate-limit header) and takes the layer's pause. */
#define AXIS_META_TVDB_STATUS_SUCCESS "success"

/* 9. Search results.  CONFIRMED: data[] of objects whose tvdb_id is a string
 * of digits, with translations and overviews as objects keyed by language,
 * and image_url a full address (as 1); the status is a word there, not an
 * object.  The answer's links say page=0 for offset=0; whether offset pages
 * on is STILL ASSUMED (a lookup on the Metadata page asks for the first
 * page only). */
#define AXIS_META_TVDB_SEARCH_ID_MEMBER "tvdb_id"

/* 10. Requests a second.  STILL ASSUMED: no limit is published, no answer
 * carries a rate-limit header, and the token of an ordinary key states
 * hits_per_day and hits_per_month of 100,000,000.  The terms forbid
 * excessive calls: four a second, two at once, stays the guess on the safe
 * side (the setting metadata.tvdb_rate changes it). */
#define AXIS_META_TVDB_RATE  4.0
#define AXIS_META_TVDB_BURST 2

/* The assumptions a change of a series' numbering rests on (V3,
 * src/modules/tv/axis-tv-numbering.c); none is a constant read here, each
 * is a fact the matching relies on. */

/* 11. Air dates.  CONFIRMED that "aired" is "YYYY-MM-DD" on every episode
 * of the four orders read.  STILL ASSUMED that it is the same calendar day
 * TMDb gives (the session had no TMDb key): an episode TheTVDB dates a day
 * apart from TMDb (another time zone) is not matched by its date, and is
 * matched only by its title or a file's name. */

/* 12. Titles.  CONFIRMED for "eng": the language variant gives a Japanese
 * series' episodes English titles.  Titles are compared as letters and
 * digits, case folded, so a title one provider gives in another language
 * matches nothing. */

/* 13. Running times.  CONFIRMED in minutes (2 to 3 for shorts, 21 to 25
 * for half-hours, 43 to 58 for hours); a match by air date alone needs both
 * and within half of each other. */

/* 14. The aired order ("official") is the numbering release names and
 * indexers use (design.md section 5 of add-metadata-tvdb, inferred).  STILL
 * ASSUMED: it is no question for TheTVDB's API. */

/* 15. Absolute numbers (add-anime-support).  CONFIRMED on three series:
 * every episode has absoluteNumber; the episodes of seasons 1 and up have
 * each a number of their own, rising with season and episode.  Most specials
 * have 0, but a special can have a number of the series' sequence, which the
 * regular episodes then skip (a few specials of each of two long series).
 * Axis never counts a special's number. */

#endif /* AXIS_META_TVDB_ASSUMED_H */
