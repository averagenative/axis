/*
 * axis-meta-openlibrary.c - Open Library as a details provider of books
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "meta/axis-meta-openlibrary.h"

#include <string.h>

/* Where an image of covers.openlibrary.org is redirected to: the Internet
 * Archive's download host, then one of its storage hosts
 * (iaNNN.us.archive.org), confirmed on 2026-12-15. */
static const gchar *const image_hosts[] = { "archive.org", ".archive.org", NULL };

/* ── Requests ───────────────────────────────────────────────────── */

static gboolean
get(
	AxisMetaFetch  *fetch,
	const gchar    *path,
	GBytes        **body,
	const gchar   **data,
	gsize          *length,
	GError        **error
){
	if (!axis_meta_fetch_get(fetch, path, body, error))
		return FALSE;
	*data = g_bytes_get_data(*body, length);
	return TRUE;
}

/* What a search asks of each work. */
#define SEARCH_FIELDS "key,title,subtitle,author_name,author_key,first_publish_year,cover_i"

static gboolean
not_books(
	AxisMetaKind   kind,
	GError       **error
){
	if (kind == AXIS_META_KIND_BOOK)
		return FALSE;
	g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_INVALID, "Open Library knows about books only");
	return TRUE;
}

/* The words of a search as sent: no field of Open Library's query language
 * (a "name:" in what was typed is a word). */
static gchar *
query_of(const gchar *text)
{
	g_autofree gchar *plain = g_strdup(text);
	gchar *p;

	for (p = plain; *p != '\0'; p++) {
		if (*p == ':' || *p == '"' || *p == '\\')
			*p = ' ';
	}
	return g_uri_escape_string(plain, NULL, FALSE);
}

static gboolean
ol_search(
	const AxisMetaProviderInfo  *info,
	AxisMetaFetch               *fetch,
	AxisMetaKind                 kind,
	const gchar                 *text,
	gint                         year,
	guint                        page,
	GPtrArray                  **results,
	GError                     **error
){
	g_autofree gchar *query = NULL;
	g_autofree gchar *path = NULL;
	g_autoptr(GBytes) body = NULL;
	g_autoptr(GBytes) authored = NULL;
	GPtrArray *by_title = NULL;
	GPtrArray *by_author = NULL;
	gint64 title_found = -1;
	gint64 author_found = -1;
	const gchar *data = NULL;
	gsize length = 0;

	*results = NULL;
	if (not_books(kind, error))
		return FALSE;
	page = MAX(page, 1);
	query = query_of(text);
	/* One box for a title or an author: Open Library's q matches both ... */
	path = g_strdup_printf("/search.json?q=%s&fields=" SEARCH_FIELDS "&limit=%d&page=%u", query,
		AXIS_META_OPENLIBRARY_RESULTS, page);
	if (!get(fetch, path, &body, &data, &length, error) ||
	    !axis_meta_openlibrary_parse_search(data, length, &by_title, &title_found, error))
		return FALSE;
	/* ... and its author alone, most read first, puts an author's works
	 * ahead of the books with a word of the name in their titles. */
	if (year == 0) {
		g_free(path);
		path = g_strdup_printf("/search.json?author=%s&sort=readinglog&fields=" SEARCH_FIELDS "&limit=%d&page=%u",
			query, AXIS_META_OPENLIBRARY_RESULTS, page);
		if (!get(fetch, path, &authored, &data, &length, error) ||
		    !axis_meta_openlibrary_parse_search(data, length, &by_author, &author_found, error)) {
			g_ptr_array_unref(by_title);
			return FALSE;
		}
	}
	axis_meta_fetch_set_found(fetch, MAX(title_found, author_found),
		title_found > (gint64)page * AXIS_META_OPENLIBRARY_RESULTS ||
		author_found > (gint64)page * AXIS_META_OPENLIBRARY_RESULTS ||
		(title_found < 0 && by_title->len >= AXIS_META_OPENLIBRARY_RESULTS));
	*results = axis_meta_book_merge_search(text, by_title, by_author);
	/* A year narrows the results to works first published then. */
	if (year != 0) {
		guint i;

		for (i = (*results)->len; i > 0; i--) {
			const AxisMetaTitle *title = g_ptr_array_index(*results, i - 1);

			if (title->year != 0 && title->year != year)
				g_ptr_array_remove_index(*results, i - 1);
		}
	}
	return TRUE;
}

/* The work @id with its people and editions: its record, a search by its
 * key (which names its authors), and its editions' first page. */
static gboolean
work(
	AxisMetaFetch   *fetch,
	const gchar     *id,
	AxisMetaTitle  **title_out,
	GError         **error
){
	g_autoptr(AxisMetaTitle) title = NULL;
	g_autofree gchar *path = NULL;
	g_autoptr(GBytes) body = NULL;
	g_autoptr(GBytes) people = NULL;
	g_autoptr(GBytes) listed = NULL;
	g_autoptr(GPtrArray) editions = NULL;
	g_autofree gchar *problem = NULL;
	const gchar *data = NULL;
	gsize length = 0;

	*title_out = NULL;
	if (!axis_meta_openlibrary_key_valid(id, 'W')) {
		g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_INVALID, "that is not a work of Open Library's");
		return FALSE;
	}
	path = g_strdup_printf("/works/%s.json", id);
	if (!get(fetch, path, &body, &data, &length, error) ||
	    !axis_meta_openlibrary_parse_work(data, length, id, &title, error))
		return FALSE;
	g_free(path);
	path = g_strdup_printf("/search.json?q=key:/works/%s&fields=key,author_name,author_key,first_publish_year&limit=1",
		id);
	if (!get(fetch, path, &people, &data, &length, error) ||
	    !axis_meta_openlibrary_parse_people(data, length, id, title, error))
		return FALSE;
	g_free(path);
	path = g_strdup_printf("/works/%s/editions.json?limit=%d", id, AXIS_META_OPENLIBRARY_EDITIONS);
	if (!get(fetch, path, &listed, &data, &length, error) ||
	    !axis_meta_openlibrary_parse_editions(data, length, &editions, error))
		return FALSE;
	title->book->editions = g_steal_pointer(&editions);
	if (!axis_meta_title_check(title, AXIS_META_OPENLIBRARY_NAME, &problem)) {
		g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNREADABLE, "Open Library's answer cannot be read: %s",
			problem);
		return FALSE;
	}
	*title_out = g_steal_pointer(&title);
	return TRUE;
}

static gboolean
ol_title(
	const AxisMetaProviderInfo  *info,
	AxisMetaFetch               *fetch,
	AxisMetaKind                 kind,
	const gchar                 *id,
	AxisMetaTitle              **title,
	GError                     **error
){
	*title = NULL;
	if (not_books(kind, error))
		return FALSE;
	return work(fetch, id, title, error);
}

/* An edition by its ISBN: the work it belongs to, the edition among its
 * editions.  An ISBN Open Library does not know finds nothing. */
static gboolean
ol_find(
	const AxisMetaProviderInfo  *info,
	AxisMetaFetch               *fetch,
	AxisMetaKind                 kind,
	const gchar                 *scheme,
	const gchar                 *value,
	GPtrArray                  **results,
	GError                     **error
){
	g_autoptr(GPtrArray) out = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_title_free);
	g_autoptr(AxisMetaBookEdition) edition = NULL;
	g_autoptr(AxisMetaTitle) title = NULL;
	g_autoptr(GBytes) body = NULL;
	g_autoptr(GError) local = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *work_key = NULL;
	const gchar *data = NULL;
	gsize length = 0;
	guint i;

	*results = NULL;
	if (not_books(kind, error))
		return FALSE;
	if (strcmp(scheme, AXIS_META_ISBN_SCHEME) != 0 || !axis_meta_isbn13_valid(value)) {
		g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_INVALID, "Open Library cannot look a book up by a %s "
			"identifier", scheme);
		return FALSE;
	}
	path = g_strdup_printf("/isbn/%s.json", value);
	if (!get(fetch, path, &body, &data, &length, &local)) {
		if (!g_error_matches(local, AXIS_META_ERROR, AXIS_META_ERROR_NOT_FOUND)) {
			g_propagate_error(error, g_steal_pointer(&local));
			return FALSE;
		}
		*results = g_steal_pointer(&out);
		return TRUE;
	}
	if (!axis_meta_openlibrary_parse_edition(data, length, &edition, &work_key, error))
		return FALSE;
	if (!work(fetch, work_key, &title, error))
		return FALSE;
	/* A work without a cover shows that of the edition asked for. */
	if (title->poster_ref == NULL)
		title->poster_ref = g_steal_pointer(&edition->cover_ref);
	/* The edition asked for is among the work's editions, whatever page of
	 * them was read. */
	for (i = 0; i < title->book->editions->len; i++) {
		const AxisMetaBookEdition *other = g_ptr_array_index(title->book->editions, i);

		if (g_strcmp0(other->key, edition->key) == 0 || g_strcmp0(other->isbn13, value) == 0)
			break;
	}
	if (i == title->book->editions->len) {
		if (title->book->editions->len >= AXIS_META_BOOK_MAX_EDITIONS)
			g_ptr_array_remove_index(title->book->editions, title->book->editions->len - 1);
		if (edition->isbn13 == NULL) {
			edition->isbn13 = g_strdup(value);
			edition->isbn10 = axis_meta_isbn10_of(value);
		}
		g_ptr_array_add(title->book->editions, g_steal_pointer(&edition));
	}
	g_ptr_array_add(out, g_steal_pointer(&title));
	*results = g_steal_pointer(&out);
	return TRUE;
}

gchar *
axis_meta_openlibrary_image_path(
	const gchar     *ref,
	AxisMetaArtSize  size
){
	gchar letter;

	if (!axis_meta_openlibrary_cover_ref_valid(ref))
		return NULL;
	switch (size) {
	case AXIS_META_ART_POSTER_SMALL:
		letter = 'S';
		break;
	case AXIS_META_ART_POSTER:
		letter = 'M';
		break;
	case AXIS_META_ART_BACKDROP:
		letter = 'L';
		break;
	default:
		return NULL;
	}
	return g_strdup_printf("%s-%c.jpg", ref, letter);
}

static gchar *
ol_image_path(
	const AxisMetaProviderInfo *info,
	const gchar                *ref,
	AxisMetaArtSize             size
){
	return axis_meta_openlibrary_image_path(ref, size);
}

/* ── The provider ───────────────────────────────────────────────── */

static const AxisMetaProviderInfo openlibrary_info = {
	AXIS_META_OPENLIBRARY_NAME,
	"Open Library",
	AXIS_META_KIND_BIT(AXIS_META_KIND_BOOK),
	AXIS_META_OPENLIBRARY_ATTRIBUTION,
	AXIS_META_OPENLIBRARY_API_ORIGIN,
	AXIS_META_OPENLIBRARY_IMAGE_ORIGIN,
	AXIS_META_OPENLIBRARY_RATE,
	1,
	/* No key. */
	NULL,
	NULL,
	NULL,
	ol_search,
	ol_title,
	NULL,
	ol_find,
	ol_image_path,
	NULL,
	0,
	NULL,
	NULL,
	/* No lists, no genres. */
	NULL,
	NULL,
	0,
	0,
	FALSE,
	AXIS_META_OPENLIBRARY_ATTRIBUTION_URL,
	NULL,
	NULL,
	NULL,
	NULL,
	NULL,
	image_hosts,
	AXIS_META_OPENLIBRARY_CONTACT_SETTING,
	AXIS_META_OPENLIBRARY_RATE_ANONYMOUS,
	/* No sign-in. */
	NULL,
	/* No series' or authors' works. */
	NULL,
	NULL,
	FALSE,
	/* Not a provider of music; its own contact rule, its rate setting's
	 * maximum and the layer's limit of an answer. */
	NULL,
	NULL,
	FALSE,
	0.0,
	0,
	FALSE,
	FALSE
};

const AxisMetaProviderInfo *
axis_meta_openlibrary_get_info(void)
{
	return &openlibrary_info;
}
