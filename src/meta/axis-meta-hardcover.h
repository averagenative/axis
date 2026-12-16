/*
 * axis-meta-hardcover.h - Hardcover as the details provider of books, once
 * a person signs Axis in to it
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * add-books-module, stage 1a (task 1.3).  Hardcover answers GraphQL queries
 * at one address of its API (the pinned GraphQL request of core/axis-http.h),
 * with the access token of a sign-in that a person makes on the Book details
 * page (axis-meta-signin.c, AxisMetaProviderInfo.signin): a search of works
 * by title or author (its ids, then their brief records), a work with its
 * people, editions and series, and the work of an edition by ISBN.  Its
 * answers are read strictly (axis-meta-hardcover-parse.h).  No image of
 * Hardcover's is fetched: a work's cover comes from Open Library.  What Axis
 * takes as given about Hardcover is in axis-meta-hardcover-assumed.h.
 *
 * Without a sign-in Hardcover is not asked at all, and Open Library answers
 * for books as before (axis_meta_provider_ready()).
 */

#ifndef AXIS_META_HARDCOVER_H
#define AXIS_META_HARDCOVER_H

#include "meta/axis-meta-hardcover-assumed.h"
#include "meta/axis-meta-hardcover-parse.h"
#include "meta/axis-meta-provider.h"

G_BEGIN_DECLS

/* The setting that may replace the built-in client id (the Books
 * module's). */
#define AXIS_META_HARDCOVER_CLIENT_SETTING "books.hardcover_client_id"

/* The id of the Axis project's own client at Hardcover.  It is a public
 * client (no secret, the device authorization grant), so its id is no
 * secret either.  A build may blank it
 * (-DAXIS_BOOKS_HARDCOVER_CLIENT_ID='""'): with no id built in and none set,
 * Hardcover's sign-in is not offered and Open Library answers for books. */
#ifndef AXIS_BOOKS_HARDCOVER_CLIENT_ID
#define AXIS_BOOKS_HARDCOVER_CLIENT_ID "8d23e70d-7dec-48c1-9fc0-432f6d139a66"
#endif

/* The one scope Axis asks for: it reads the catalogue, and nothing of the
 * person's. */
#define AXIS_META_HARDCOVER_SCOPE "read:catalog"

#define AXIS_META_HARDCOVER_ATTRIBUTION     "Book details and covers from Hardcover."
#define AXIS_META_HARDCOVER_ATTRIBUTION_URL "https://hardcover.app"

const AxisMetaProviderInfo *
axis_meta_hardcover_get_info(void);

G_END_DECLS

#endif /* AXIS_META_HARDCOVER_H */
