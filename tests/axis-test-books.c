/*
 * axis-test-books.c - a stand-in Open Library for the Books module's tests
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "axis-test-books.h"

#include <string.h>

#include "axis-test-meta-fixture.h"
#include "meta/axis-meta-openlibrary.h"

#define DIR "tests/fixtures/openlibrary/"

/* The ebook's own record, in the shape of edition-OL9000101M.json. */
#define EBOOK_EDITION \
	"{\"key\": \"/books/OL9000102M\", \"title\": \"The Saltmere Ledger\", \"isbn_10\": [\"0000000027\"]," \
	" \"physical_format\": \"E-book\", \"works\": [{\"key\": \"/works/OL9000001W\"}]," \
	" \"type\": {\"key\": \"/type/edition\"}}"

static gchar *
read_fixture(
	const gchar *name,
	gsize       *length
){
	g_autofree gchar *path = g_strconcat(DIR, name, NULL);
	g_autoptr(GError) error = NULL;
	gchar *text = NULL;

	if (!g_file_get_contents(path, &text, length, &error))
		g_error("cannot read %s: %s", path, error->message);
	return text;
}

/* A search by a work's key answers its people; any other the search
 * fixture. */
static void
handle(
	const AxisTestPlexRequest *request,
	AxisTestPlexAnswer        *answer,
	gpointer                   user_data
){
	gsize length = 0;
	gchar *text;

	if (strcmp(request->path, "/search.json") != 0) {
		answer->status = 404;
		return;
	}
	if (request->query != NULL && strstr(request->query, "q=key:/works/OL9000001W") != NULL)
		text = read_fixture("people-OL9000001W.json", &length);
	else
		text = read_fixture("search-works.json", &length);
	answer->status = 200;
	answer->content_type = g_strdup("application/json");
	answer->body = g_bytes_new_take(text, length);
}

AxisTestOpenLibrary *
axis_test_openlibrary_new(void)
{
	AxisTestOpenLibrary *self = g_new0(AxisTestOpenLibrary, 1);
	g_autoptr(GBytes) png = axis_test_meta_png();
	g_autoptr(GBytes) ebook = g_bytes_new_static(EBOOK_EDITION, strlen(EBOOK_EDITION));

	self->api = axis_test_plex_new();
	self->images = axis_test_plex_new();
	self->api_origin = axis_test_plex_base(self->api);
	self->image_origin = axis_test_plex_base(self->images);
	self->info = *axis_meta_openlibrary_get_info();
	self->info.api_origin = self->api_origin;
	self->info.image_origin = self->image_origin;
	axis_test_plex_route(self->api, "/isbn/" AXIS_TEST_BOOKS_PAPERBACK ".json", -1, AXIS_TEST_PLEX_REDIRECT, 302,
		"/books/OL9000101M.json", 0);
	axis_test_plex_route(self->api, "/isbn/" AXIS_TEST_BOOKS_EBOOK ".json", -1, AXIS_TEST_PLEX_REDIRECT, 302,
		"/books/OL9000102M.json", 0);
	axis_test_plex_route_file(self->api, "/books/OL9000101M.json", -1, DIR "edition-OL9000101M.json");
	axis_test_plex_route_full(self->api, "/books/OL9000102M.json", 200, "application/json", ebook, NULL);
	axis_test_plex_route_file(self->api, "/works/OL9000001W.json", -1, DIR "work-OL9000001W.json");
	axis_test_plex_route_file(self->api, "/works/OL9000001W/editions.json", -1, DIR "editions-OL9000001W.json");
	axis_test_plex_set_handler(self->api, handle, NULL);
	axis_test_plex_route_full(self->images, "/b/id/9000001-S.jpg", 200, "image/png", png, NULL);
	axis_test_plex_route_full(self->images, "/b/id/9000001-M.jpg", 200, "image/png", png, NULL);
	axis_test_plex_route_full(self->images, "/b/id/9000001-L.jpg", 200, "image/png", png, NULL);
	return self;
}

void
axis_test_openlibrary_free(AxisTestOpenLibrary *self)
{
	if (self == NULL)
		return;
	axis_test_plex_free(self->api);
	axis_test_plex_free(self->images);
	g_free(self->api_origin);
	g_free(self->image_origin);
	g_free(self);
}

void
axis_test_books_register_dependencies(AxisModuleRegistry *registry)
{
	static AxisModuleInfo modules[3];
	static const gchar *const ids[] = { "indexers", "downloads", "quality" };
	static const gchar *const names[] = { "Indexers", "Downloads", "Quality" };
	guint i;

	for (i = 0; i < G_N_ELEMENTS(modules); i++) {
		g_autoptr(GError) error = NULL;

		modules[i].id = ids[i];
		modules[i].name = names[i];
		if (!axis_module_registry_register(registry, &modules[i], NULL, &error))
			g_error("cannot register the stand-in %s: %s", ids[i], error->message);
	}
}
