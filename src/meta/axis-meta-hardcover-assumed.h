/*
 * axis-meta-hardcover-assumed.h - what Axis takes as given about Hardcover's
 * API where its public documentation is silent or was only read, never
 * tried
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Everything below was read in Hardcover's documentation (its repository
 * hardcoverapp/hardcover-docs, 2026-12-15) or inferred from it, and none of
 * it has been tried against the real service: no request has gone to
 * Hardcover from this project's tests or its authors' sessions.  Task 1.5 of
 * add-books-module, the scripted session with the owner's sign-in, tries
 * each item and marks it CONFIRMED, WRONG (and what changed) or STILL
 * ASSUMED, as axis-meta-tvdb-assumed.h does for TheTVDB.  Until then every
 * item is ASSUMED.  The stand-in of tests/test-meta-hardcover.c answers as
 * these items say, so the tests prove Axis follows them, not that Hardcover
 * does.  No other file holds an assumption about Hardcover: the provider
 * (axis-meta-hardcover.c), its parser (axis-meta-hardcover-parse.c) and the
 * sign-in (axis-meta-signin.c, axis-meta-oauth-parse.c) take each from here.
 *
 * Read (not assumptions, still to be seen once): the API's origin
 * https://api.hardcover.app; the GraphQL path and the three OAuth paths,
 * pinned in core/axis-http.h; the device authorization grant of RFC 8628 for
 * a public client (no secret); the scope read:catalog covering search,
 * books, editions, book_series, series, contributions and authors; access
 * tokens "hc_at_..." valid a week, refresh tokens "hc_rt_..." valid six
 * months and rotating on every use, a refresh token used twice revoking the
 * whole chain; the limits (60 a minute, bursts of 10, 5,000 a day on the
 * free plan, each top-level field of a query counting one); Retry-After on
 * a 429; a User-Agent asked for.
 */

#ifndef AXIS_META_HARDCOVER_ASSUMED_H
#define AXIS_META_HARDCOVER_ASSUMED_H

/* 1. The API's origin, and where a person types the code.  ASSUMED that the
 * device answer's verification_uri is https on this host (the documentation
 * shows https://hardcover.app/link): a link of an answer on any other host
 * is never shown, the declared one is. */
#define AXIS_META_HARDCOVER_API_ORIGIN  "https://api.hardcover.app"
#define AXIS_META_HARDCOVER_LINK        "https://hardcover.app/link"
#define AXIS_META_HARDCOVER_LINK_HOST   "hardcover.app"
#define AXIS_META_HARDCOVER_ACCOUNT_URL "https://hardcover.app/account/api/authorized-apps"

/* 2. The device answer has device_code, user_code, verification_uri,
 * verification_uri_complete, expires_in and interval, as RFC 8628 3.2 says;
 * a poll's errors are JSON {"error": "..."} with the codes of RFC 8628 3.5,
 * slow_down adding 5 seconds to the interval.  ASSUMED. */
#define AXIS_META_HARDCOVER_SLOW_DOWN_S 5

/* 3. The token answer has access_token, refresh_token and expires_in (and,
 * if anything, token_type "Bearer"); a refresh sends no scope.  ASSUMED. */

/* 4. A refused refresh (invalid_grant and the like, any 4xx but 408 and
 * 429) has not rotated the token, and the token is not usable after it
 * either: the sign-in is over.  A 429 (or a 503 with Retry-After) from the
 * token endpoint did not spend the token: it is kept and the renewal tried
 * after the wait.  A 5xx without Retry-After, an answer that cannot be read,
 * and no answer after the request was sent may have spent it: the sign-in
 * is lost.  ASSUMED: the documentation names none of these cases. */
#define AXIS_META_HARDCOVER_429_SPENDS_NOTHING 1

/* 5. Revoking the refresh token (token_type_hint refresh_token) ends the
 * access token too, as the documentation says of revoking either.  ASSUMED
 * that the answer is 200 with any body, and that a token already revoked is
 * answered 200 too (RFC 7009 2.2). */

/* 6. Who is signed in: the query "me" needs the scope read:me, which Axis
 * does not ask for, so the Book details page does not say as whom. */

/* 7. The headers: RateLimit-Policy `"Free";q=60;w=60;burst=10,
 * "daily";q=5000;w=86400` and RateLimit `"Free";r=58;t=0, "daily";r=4990;
 * t=51234`, the day's policy the one of a window of 86400 seconds (or named
 * "daily"); when the day is used up the plan's entry is left out.  ASSUMED
 * from the documentation's examples.  Without them Axis counts its own
 * requests against these, from the first of the UTC day. */
#define AXIS_META_HARDCOVER_DAY_BUDGET   5000
#define AXIS_META_HARDCOVER_RATE         1.0
#define AXIS_META_HARDCOVER_BURST        10

/* 8. Errors: 401 {"error": "invalid_token"} for an access token that is no
 * longer good (one renewal and one more try), 403 {"error":
 * "insufficient_scope", "scope": ...} and 403 {"errors":
 * ["request_exceeds_capacity"], "message": ...}, 429 with Retry-After; a 2xx
 * with "errors" is a question Hardcover does not take.  ASSUMED. */

/* 9. search(query:, query_type: "Book", per_page:, page:) answers
 * {"ids": [...]} with the books' ids in order of relevance, as integers or
 * as strings of digits (both are read).  ASSUMED: the documentation shows
 * ids only inside results, Typesense's own JSON, which Axis does not read. */
#define AXIS_META_HARDCOVER_SEARCH_PAGE 20

/* 10. A book: id, title, subtitle, release_date ("YYYY-MM-DD"),
 * release_year, compilation, is_partial_book, canonical_id (set on a
 * duplicate merged into another: a search leaves such a duplicate out, an
 * ISBN's book is followed to it once, and a book asked for by its id is
 * kept as it is, so that a stored work is never answered by another),
 * description,
 * contributions {contribution, author {id, name}} (contribution null or
 * "Author" for an author; "Editor", "Translator", "Illustrator" read as
 * such; anything else a contributor), book_series {position, details,
 * featured, series {id, name, primary_books_count}} and editions {id,
 * isbn_13, isbn_10, asin, title, edition_format, reading_format_id,
 * release_date, language {code2, code3}, publisher {name}}.  ASSUMED from
 * the schema pages; the query keeps within the depth of 3 the roadmap names
 * below each top-level field (book -> book_series -> series). */
#define AXIS_META_HARDCOVER_EDITIONS 100

/* 11. reading_format_id: 1 printed, 2 audio, 3 both (read as printed), 4
 * ebook.  ASSUMED from the documentation's table. */
#define AXIS_META_HARDCOVER_FORMAT_PRINT 1
#define AXIS_META_HARDCOVER_FORMAT_AUDIO 2
#define AXIS_META_HARDCOVER_FORMAT_BOTH  3
#define AXIS_META_HARDCOVER_FORMAT_EBOOK 4

/* 12. Covers.  Hardcover's image{url} addresses are on a host its
 * documentation does not name, and Hardcover asks for a takedown policy for
 * public images: Axis reads no Hardcover image.  A work's cover comes from
 * Open Library, by the cover id of the work Open Library finds for one of
 * the ISBNs Hardcover gave.  The image origin below is declared only
 * because every provider has one; nothing is fetched from it. */
#define AXIS_META_HARDCOVER_IMAGE_ORIGIN "https://hardcover.app"

#endif /* AXIS_META_HARDCOVER_ASSUMED_H */
