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

/* The made-up Gus Mockname's 25 works ("Made-up Tale 01" to "25"), by how
 * many people read them, most first: tale numbers in an order that is not
 * theirs (as tests/tools/make-hardcover-fixtures.py makes Hardcover's). */
static guint
gus_read(guint rank)
{
	return ((rank * 7 + 3) % AXIS_TEST_BOOKS_GUS_WORKS) + 1;
}

static void
add_doc(
	GString     *out,
	const gchar *key,
	const gchar *title,
	const gchar *author,
	const gchar *author_key,
	guint        year
){
	g_string_append_printf(out, "%s{\"key\": \"/works/%s\", \"title\": \"%s\", \"author_name\": [\"%s\"],"
		" \"author_key\": [\"%s\"], \"first_publish_year\": %u}", out->str[out->len - 1] == '[' ? "" : ", ", key,
		title, author, author_key, year);
}

/* A page of 20 of a search with "gus" in it: by the authors' names (his
 * works, most read first, 25), or by every field (three books of other
 * people's with his words in their titles, then his works least read
 * first, 28). */
static gchar *
gus_page(
	gboolean by_author,
	guint    page
){
	static const struct
	{
		const gchar *key;
		const gchar *title;
		const gchar *author;
		const gchar *author_key;
		guint        year;
	} others[] = {
		{ "OL9100201W", "The Mockname Papers", "Ivy Sample", "OL9100011A", 2016 },
		{ "OL9100202W", "Gus and the Mockname Fair", "Jo Example", "OL9100012A", 2018 },
		{ "OL9100203W", "Gus Mockname", "Kit Placeholder", "OL9100013A", 2020 },
	};
	guint total = by_author ? AXIS_TEST_BOOKS_GUS_WORKS : AXIS_TEST_BOOKS_GUS_WORKS + G_N_ELEMENTS(others);
	GString *out = g_string_new(NULL);
	guint i;

	g_string_append_printf(out, "{\"numFound\": %u, \"start\": %u, \"docs\": [", total, (page - 1) * 20);
	for (i = (page - 1) * 20; i < page * 20 && i < total; i++) {
		guint tale;
		g_autofree gchar *key = NULL;
		g_autofree gchar *title = NULL;

		if (!by_author && i < G_N_ELEMENTS(others)) {
			add_doc(out, others[i].key, others[i].title, others[i].author, others[i].author_key, others[i].year);
			continue;
		}
		tale = by_author ? gus_read(i) : gus_read(total - 1 - i);
		key = g_strdup_printf("OL91003%02uW", tale);
		title = g_strdup_printf("Made-up Tale %02u", tale);
		add_doc(out, key, title, "Gus Mockname", "OL9100010A", 2000 + tale);
	}
	g_string_append(out, "]}");
	return g_string_free(out, FALSE);
}

/* A search by a work's key answers its people; one with "gus" in it a page
 * of Gus Mockname's (gus_page()); one by the authors' names alone nothing
 * else; any other the search fixture. */
static void
handle(
	const AxisTestPlexRequest *request,
	AxisTestPlexAnswer        *answer,
	gpointer                   user_data
){
	g_autoptr(GHashTable) params = NULL;
	const gchar *page_text;
	gboolean by_author;
	gsize length = 0;
	gchar *text;

	if (strcmp(request->path, "/search.json") != 0) {
		answer->status = 404;
		return;
	}
	params = request->query != NULL ? g_uri_parse_params(request->query, -1, "&", G_URI_PARAMS_NONE, NULL) : NULL;
	page_text = params != NULL ? g_hash_table_lookup(params, "page") : NULL;
	by_author = params != NULL && g_hash_table_lookup(params, "author") != NULL;
	if (request->query != NULL && strstr(request->query, "q=key:/works/OL9000001W") != NULL) {
		text = read_fixture("people-OL9000001W.json", &length);
	} else if (request->query != NULL && strstr(request->query, "q=key:/works/OL97") != NULL) {
		/* A work of axis_test_openlibrary_add_work(). */
		text = g_strdup("{\"numFound\": 0, \"docs\": []}");
		length = strlen(text);
	} else if (request->query != NULL && strstr(request->query, "gus") != NULL) {
		guint page = page_text != NULL ? (guint)g_ascii_strtoull(page_text, NULL, 10) : 1;

		text = page >= 1 && page <= 2 ? gus_page(by_author, page) : g_strdup("{\"numFound\": 0, \"docs\": []}");
		length = strlen(text);
	} else if (by_author) {
		text = g_strdup("{\"numFound\": 0, \"start\": 0, \"docs\": []}");
		length = strlen(text);
	} else {
		text = read_fixture("search-works.json", &length);
	}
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
axis_test_openlibrary_add_work(
	AxisTestOpenLibrary *self,
	guint                number,
	const gchar         *title,
	const gchar         *isbn,
	guint                work_cover,
	guint                edition_cover
){
	g_autofree gchar *isbn_path = g_strdup_printf("/isbn/%s.json", isbn);
	g_autofree gchar *work_path = g_strdup_printf("/works/OL97%05uW.json", number);
	g_autofree gchar *editions_path = g_strdup_printf("/works/OL97%05uW/editions.json", number);
	g_autofree gchar *edition = g_strdup_printf("{\"key\": \"/books/OL97%05uM\", \"title\": \"%s\", \"isbn_13\":"
		" [\"%s\"], \"covers\": [%d], \"works\": [{\"key\": \"/works/OL97%05uW\"}]}", number, title, isbn,
		edition_cover > 0 ? (gint)edition_cover : -1, number);
	g_autofree gchar *work = g_strdup_printf("{\"key\": \"/works/OL97%05uW\", \"title\": \"%s\", \"covers\": [%d]}",
		number, title, work_cover > 0 ? (gint)work_cover : -1);
	static const gchar entries[] = "{\"entries\": []}";
	g_autoptr(GBytes) edition_bytes = g_bytes_new(edition, strlen(edition));
	g_autoptr(GBytes) work_bytes = g_bytes_new(work, strlen(work));
	g_autoptr(GBytes) editions_bytes = g_bytes_new_static(entries, strlen(entries));

	axis_test_plex_route_full(self->api, isbn_path, 200, "application/json", edition_bytes, NULL);
	axis_test_plex_route_full(self->api, work_path, 200, "application/json", work_bytes, NULL);
	axis_test_plex_route_full(self->api, editions_path, 200, "application/json", editions_bytes, NULL);
}

void
axis_test_books_lose_cover(AxisTestDb *db)
{
	axis_test_db_exec(db, "DELETE FROM meta_external_id WHERE scheme = 'openlibrary'");
	axis_test_db_exec(db, "DELETE FROM meta_search");
	axis_test_db_exec(db, "UPDATE meta_title SET provider = 'hardcover', provider_id = '9100001', poster_ref = NULL,"
		" poster_provider = NULL WHERE provider = 'openlibrary' AND provider_id = '" AXIS_TEST_BOOKS_WORK "'");
	axis_test_db_exec(db, "INSERT INTO meta_external_id (title_id, kind, scheme, value) SELECT id, 'book', 'hardcover',"
		" provider_id FROM meta_title WHERE provider = 'hardcover' ON CONFLICT DO NOTHING");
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

/* ── A made-up EPUB ─────────────────────────────────────────────── */

static guint32
crc32_of(
	const guint8 *p,
	gsize         length
){
	guint32 crc = 0xffffffff;
	gsize i;
	guint k;

	for (i = 0; i < length; i++) {
		crc ^= p[i];
		for (k = 0; k < 8; k++)
			crc = (crc >> 1) ^ (0xedb88320 & (0 - (crc & 1)));
	}
	return ~crc;
}

static void
put16(
	GByteArray *out,
	guint       v
){
	guint8 b[2] = { (guint8)(v & 0xff), (guint8)((v >> 8) & 0xff) };

	g_byte_array_append(out, b, 2);
}

static void
put32(
	GByteArray *out,
	guint32     v
){
	guint8 b[4] = { (guint8)(v & 0xff), (guint8)((v >> 8) & 0xff), (guint8)((v >> 16) & 0xff), (guint8)(v >> 24) };

	g_byte_array_append(out, b, 4);
}

GByteArray *
axis_test_books_epub(
	const gchar *title,
	const gchar *author,
	const gchar *isbn,
	const gchar *extra,
	gsize        pad,
	gchar        fill
){
	g_autofree gchar *opf = g_strdup_printf("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<package "
		"xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\" unique-identifier=\"id\"><metadata "
		"xmlns:dc=\"http://purl.org/dc/elements/1.1/\"><dc:identifier id=\"id\">%s%s</dc:identifier>%s%s%s%s%s%s"
		"<dc:language>en</dc:language></metadata><manifest/><spine/></package>\n", isbn != NULL ? "urn:isbn:" :
		"urn:uuid:made-up-", isbn != NULL ? isbn : "0001", title != NULL ? "<dc:title>" : "", title != NULL ? title :
		"", title != NULL ? "</dc:title>" : "", author != NULL ? "<dc:creator>" : "", author != NULL ? author : "",
		author != NULL ? "</dc:creator>" : "");
	g_autofree gchar *notes = g_malloc(pad + 1);
	const gchar *names[5] = { "mimetype", "META-INF/container.xml", "OEBPS/content.opf", "OEBPS/notes.txt", extra };
	const gchar *datas[5];
	GByteArray *out = g_byte_array_new();
	g_autoptr(GByteArray) dir = g_byte_array_new();
	guint count = extra != NULL ? 5 : 4;
	guint32 offsets[5];
	guint i;

	memset(notes, fill, pad);
	notes[pad] = '\0';
	datas[0] = "application/epub+zip";
	datas[1] = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<container version=\"1.0\" "
		"xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\"><rootfiles><rootfile full-path=\"OEBPS/content.opf\" "
		"media-type=\"application/oebps-package+xml\"/></rootfiles></container>\n";
	datas[2] = opf;
	datas[3] = notes;
	datas[4] = "<rights/>";
	for (i = 0; i < count; i++) {
		gsize length = strlen(datas[i]);
		guint32 crc = crc32_of((const guint8 *)datas[i], length);

		offsets[i] = out->len;
		put32(out, 0x04034b50);
		put16(out, 20);
		put16(out, 0);
		put16(out, 0);
		put32(out, 0);
		put32(out, crc);
		put32(out, (guint32)length);
		put32(out, (guint32)length);
		put16(out, (guint)strlen(names[i]));
		put16(out, 0);
		g_byte_array_append(out, (const guint8 *)names[i], strlen(names[i]));
		g_byte_array_append(out, (const guint8 *)datas[i], length);
		put32(dir, 0x02014b50);
		put16(dir, 20);
		put16(dir, 20);
		put16(dir, 0);
		put16(dir, 0);
		put32(dir, 0);
		put32(dir, crc);
		put32(dir, (guint32)length);
		put32(dir, (guint32)length);
		put16(dir, (guint)strlen(names[i]));
		put16(dir, 0);
		put16(dir, 0);
		put16(dir, 0);
		put16(dir, 0);
		put32(dir, 0);
		put32(dir, offsets[i]);
		g_byte_array_append(dir, (const guint8 *)names[i], strlen(names[i]));
	}
	{
		guint32 at = out->len;

		g_byte_array_append(out, dir->data, dir->len);
		put32(out, 0x06054b50);
		put16(out, 0);
		put16(out, 0);
		put16(out, count);
		put16(out, count);
		put32(out, dir->len);
		put32(out, at);
		put16(out, 0);
	}
	return out;
}
