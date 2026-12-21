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
 * with "errors" is a question Hardcover did not answer: Hasura's
 * extensions.code "validation-failed" or "parse-failed" (and GraphQL's own)
 * that the question no longer fits the schema, "invalid-jwt",
 * "access-denied" or "invalid-headers" that the token was refused (as a
 * 401), any other code ("unexpected", "postgres-error") Hardcover's own
 * trouble, tried again later.  ASSUMED. */

/* 9. search(query:, query_type: "Book", per_page:, page:) answers
 * {"ids": [...], "results": {...}} with the books' ids in order, as
 * integers or as strings of digits (both are read), and results, Typesense's
 * own answer, whose "found" is how many books the whole search has.  Read in
 * the documentation's Searching guide (2026-12-15): ids "in order", results
 * "returned from Typesense", the options fields, weights, typos and sort,
 * and the defaults of a search of books (fields title, isbns, series_names,
 * author_names, alternative_titles weighted 5, 5, 3, 1, 1; sort
 * _text_match:desc, users_count:desc), which is why a search by an author's
 * name ranks books by the words of their titles first.  Read in Hardcover's
 * SDK (hardcoverapp/hardcover-sdk, 2026-12-03): results.found and
 * results.hits[].document.  ASSUMED: that "found" is a whole number at the
 * top of results; without it the count is not shown and the page after is
 * offered while a page came back full.  ASSUMED: that a search with fields
 * "author_names", weights "1", typos "0" and sort "users_count:desc" answers
 * the books whose authors' names have the words, most read first (the
 * documentation's "Getting an author's books" orders by users_count for
 * "most read").  Axis asks it beside the plain search, and a page of both
 * is three questions with the briefs (axis-meta-hardcover.c). */
#define AXIS_META_HARDCOVER_SEARCH_PAGE 20

/* 10. A book: id, title, subtitle, release_date ("YYYY-MM-DD"),
 * release_year, compilation, is_partial_book, canonical_id (set on a
 * duplicate merged into another: a search leaves such a duplicate out, an
 * ISBN's book is followed to it once, and a book asked for by its id is
 * kept as it is, so that a stored work is never answered by another),
 * image {url} (12), description,
 * contributions {contribution, author {id, name}} (contribution null or
 * "Author" for an author; "Editor", "Translator", "Illustrator" read as
 * such; anything else a contributor), book_series {position, details,
 * featured, series {id, name, primary_books_count}} and editions {id,
 * isbn_13, isbn_10, asin, title, edition_format, reading_format_id,
 * release_date, language {code2, code3}, publisher {name}}.  ASSUMED from
 * the schema pages; the query keeps within the depth of 3 the roadmap names
 * below each top-level field (book -> book_series -> series).  Every field
 * but the ids may be null (Hasura's columns can be), a null compilation
 * read as not one.  An entry of a list of another shape is left out with
 * its reason, the rest of the answer read (add-books-module, task 15.1). */
#define AXIS_META_HARDCOVER_EDITIONS 100

/* 11. reading_format_id: 1 printed, 2 audio, 3 both (read as printed), 4
 * ebook.  ASSUMED from the documentation's table. */
#define AXIS_META_HARDCOVER_FORMAT_PRINT 1
#define AXIS_META_HARDCOVER_FORMAT_AUDIO 2
#define AXIS_META_HARDCOVER_FORMAT_BOTH  3
#define AXIS_META_HARDCOVER_FORMAT_EBOOK 4

/* 12. Covers.  A book's image {url} (the images table: url, width, height
 * and more) is its cover, the cover of its default edition.  The
 * documentation names no host for the images (2026-12-15: no example answer
 * in its repository, now or in its history, has an image's url); Hardcover's
 * own SDK shows them on https://assets.hardcover.app, as
 * /editions/<id>/<file>.jpg (its tests' fixtures, 2026-12-03).  ASSUMED:
 * every cover is https on that host, at a path Axis can keep as a
 * reference; a url on any other host, of another form (a port, a query, a
 * fragment, a user), at a path of other characters, or at a path with "."
 * or ".." in it is not read, and the work has no cover of Hardcover's.  The image is fetched as any provider's: without
 * the Authorization header and without a token, at most
 * AXIS_META_ART_MAX_BYTES, JPEG, PNG or WebP only, no redirect followed (no
 * image_hosts), and only while Axis is signed in to Hardcover.  ASSUMED that
 * the image is served whole at that address (Axis asks for no smaller size)
 * and within the size limit; a larger one is refused and the work shows no
 * cover.  Hardcover's Getting Started page asks those who show its
 * user-uploaded images in public to keep a takedown policy: Axis shows them
 * only on its own pages, to people signed in to it.  Open Library's cover,
 * by one of the ISBNs Hardcover gave, stays for a work Hardcover gives no
 * cover of, and a cover Open Library gave a book is kept. */
#define AXIS_META_HARDCOVER_IMAGE_HOST   "assets.hardcover.app"
#define AXIS_META_HARDCOVER_IMAGE_ORIGIN "https://assets.hardcover.app"

/* 13. A series' works (add-books-module, stage 4, the follow of a series):
 * the top-level book_series, filtered by series_id and by the book's
 * canonical_id being null, ordered by position (unnumbered places last) and
 * then by the book's users_count, most read first, at most
 * AXIS_META_HARDCOVER_SERIES_WORKS entries; each entry position (a number,
 * or null), details ("1-3" for a compilation), compilation, series {id,
 * name, primary_books_count} and book (as 10, brief).  Read in the
 * documentation's guide "Getting All Books in a Series" and the book_series
 * schema page (2026-12-19), which filter and order the same way.  ASSUMED:
 * that read:catalog may read book_series at the top level, and that the
 * first book at a whole-number place is the series' book there (a second
 * one at that place, such as another edition entered as a book or a
 * translation, is read as not a main book).  One request of the day's
 * budget. */
#define AXIS_META_HARDCOVER_SERIES_WORKS 200

/* 14. An author's books (stage 5, the follow of an author): the top-level
 * contributions, filtered by author_id, contributable_type "Book" and the
 * book's canonical_id being null, ordered by the book's release_date (the
 * newest first, undated first), AXIS_META_HARDCOVER_AUTHOR_PAGE a page with
 * offset; each entry contribution (as 10) and book (as 10, brief, with its
 * five most read editions' id and language {code2, code3}).  Read in the
 * documentation's guide "Getting an Author's Books" and the contributions
 * schema page (2026-12-19), which page an author's contributions by limit
 * and offset because a list of them is capped.  ASSUMED: that read:catalog
 * may read contributions at the top level, and that a work's language is
 * that of its editions (a book has no language of its own in the schema).
 * A page is one request; at most AXIS_META_HARDCOVER_AUTHOR_PAGES pages are
 * read of one author. */
#define AXIS_META_HARDCOVER_AUTHOR_PAGE  100
#define AXIS_META_HARDCOVER_AUTHOR_PAGES 10

#endif /* AXIS_META_HARDCOVER_ASSUMED_H */
