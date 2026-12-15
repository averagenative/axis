/*
 * axis-meta-openlibrary.h - Open Library as a details provider of books
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * add-books-module, stage 1a.  Open Library answers without a key: a search
 * of works by title and author, a work with its authors and editions, the
 * work of an edition by ISBN (/isbn/<ISBN>.json, which redirects to the
 * edition on its own origin), and covers by cover id from its covers host
 * (covers.openlibrary.org), which serves them from the Internet Archive
 * behind two redirects (AxisMetaProviderInfo.image_hosts).  Covers are never
 * asked for by ISBN: that way is limited to 100 in five minutes.
 *
 * Open Library asks an application to name itself and a contact address in
 * its User-Agent, and allows 3 requests a second to one that does and 1 to
 * one that does not: the contact is the setting books.contact
 * (AXIS_META_OPENLIBRARY_CONTACT_SETTING), and without it the provider is
 * held to one request a second.
 */

#ifndef AXIS_META_OPENLIBRARY_H
#define AXIS_META_OPENLIBRARY_H

#include "meta/axis-meta-openlibrary-parse.h"
#include "meta/axis-meta-provider.h"

G_BEGIN_DECLS

#define AXIS_META_OPENLIBRARY_API_ORIGIN   "https://openlibrary.org"
#define AXIS_META_OPENLIBRARY_IMAGE_ORIGIN "https://covers.openlibrary.org"

/* The setting whose address goes in the User-Agent (the Books module's). */
#define AXIS_META_OPENLIBRARY_CONTACT_SETTING "books.contact"

/* Its requests a second with a contact, and without one. */
#define AXIS_META_OPENLIBRARY_RATE            3.0
#define AXIS_META_OPENLIBRARY_RATE_ANONYMOUS  1.0

#define AXIS_META_OPENLIBRARY_ATTRIBUTION     "Book details and covers from Open Library."
#define AXIS_META_OPENLIBRARY_ATTRIBUTION_URL "https://openlibrary.org"

const AxisMetaProviderInfo *
axis_meta_openlibrary_get_info(void);

/* The path on the image origin of cover @ref at @size, or %NULL. */
gchar *
axis_meta_openlibrary_image_path(
	const gchar     *ref,
	AxisMetaArtSize  size
);

G_END_DECLS

#endif /* AXIS_META_OPENLIBRARY_H */
