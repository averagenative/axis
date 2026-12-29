/*
 * test-identify-books.c - the books already on disk, with a real database:
 * the files of a Books folder that Axis keeps identified, a Calibre library
 * read and never written, and the duplicates of books
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * add-books-module, stage 3, tasks 5.10 to 5.17, and the cases around them.
 * Open Library is a stand-in on loopback answering from the made-up
 * fixtures of tests/fixtures/openlibrary ("The Saltmere Ledger" by Ann
 * Example, with its paperback 9780000000019 and its ebook 9780000000026),
 * and, for a search with "harbor" in it, two made-up works of one title by
 * one author ("Harbor of Echoes" by Dee Sample, of 2001 and of 2015).  The
 * files are EPUBs the test makes (axis_test_books_epub()); the Calibre
 * library is folders of `Author/Title (id)/` with a metadata.opf the test
 * writes, beside a metadata.db that the test watches with inotify.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "axis-test-books.h"
#include "axis-test-case.h"
#include "axis-test-db.h"
#include "axis-test-library.h"
#include "axis-test-plex.h"
#include "axis-test-storage.h"
#include "core/axis-data-dir.h"
#include "core/axis-module-state.h"
#include "identify/axis-identify.h"
#include "import/axis-import.h"
#include "library/axis-library.h"
#include "meta/axis-meta.h"
#include "modules/books/axis-books.h"
#include "modules/books/axis-books-calibre.h"
#include "modules/books/axis-books-private.h"
#include "storage/axis-storage.h"

#define SHELF    "books"
#define INGEST   "ingest"
#define FILED    "Ann Example/The Saltmere Ledger/The Saltmere Ledger - Ann Example.epub"
#define FIXTURES "tests/fixtures/openlibrary/"

typedef struct
{
	AxisTestLibrary     *t;
	gchar               *disk;
	gchar               *disk2;
	gint64               volume_id;
	gint64               volume2_id;
	AxisDataDir         *data;
	AxisSettings        *settings;
	AxisMeta            *meta;
	AxisTestOpenLibrary *ol;
	AxisBooks           *books;
	AxisIdentify        *identify;
	AxisModuleRegistry  *registry;
	gint64               shelf;
	gint64               calibre;
	AxisBooksCalibreReport report;
} Fixture;

static AxisModuleInfo meta_stand_in;

/* ── The stand-in's answers ─────────────────────────────────────── */

static gchar *
read_fixture(
	const gchar *name,
	gsize       *length
){
	g_autofree gchar *path = g_build_filename(FIXTURES, name, NULL);
	gchar *text = NULL;

	if (!g_file_get_contents(path, &text, length, NULL))
		g_error("cannot read %s", path);
	return text;
}

#define HARBOR \
	"{\"numFound\": 2, \"start\": 0, \"docs\": [" \
	"{\"key\": \"/works/OL9200001W\", \"title\": \"Harbor of Echoes\", \"author_name\": [\"Dee Sample\"]," \
	" \"author_key\": [\"OL9200001A\"], \"first_publish_year\": 2001}," \
	"{\"key\": \"/works/OL9200002W\", \"title\": \"Harbor of Echoes\", \"author_name\": [\"Dee Sample\"]," \
	" \"author_key\": [\"OL9200001A\"], \"first_publish_year\": 2015}]}"

/* As the stand-in's own (tests/axis-test-books.c), and two works that fit
 * one title and author for a search with "harbor" in it. */
static void
handle(
	const AxisTestPlexRequest *request,
	AxisTestPlexAnswer        *answer,
	gpointer                   user_data
){
	g_autofree gchar *query = request->query != NULL ? g_ascii_strdown(request->query, -1) : g_strdup("");
	gsize length = 0;
	gchar *text;

	(void)user_data;
	if (strcmp(request->path, "/search.json") != 0) {
		answer->status = 404;
		return;
	}
	/* A search the provider never answers. */
	if (strstr(query, "silent") != NULL) {
		answer->status = 503;
		answer->content_type = g_strdup("text/plain");
		answer->body = g_bytes_new_static("down", 4);
		return;
	}
	if (strstr(query, "q=key:/works/ol9000001w") != NULL) {
		text = read_fixture("people-OL9000001W.json", &length);
	} else if (strstr(query, "harbor") != NULL) {
		text = g_strdup(HARBOR);
		length = strlen(text);
	} else if (strstr(query, "author=") != NULL) {
		text = g_strdup("{\"numFound\": 0, \"start\": 0, \"docs\": []}");
		length = strlen(text);
	} else {
		text = read_fixture("search-works.json", &length);
	}
	answer->status = 200;
	answer->content_type = g_strdup("application/json");
	answer->body = g_bytes_new_take(text, length);
}

/* A provider that answers nothing. */
static void
unavailable(
	const AxisTestPlexRequest *request,
	AxisTestPlexAnswer        *answer,
	gpointer                   user_data
){
	(void)request;
	(void)user_data;
	answer->status = 503;
	answer->content_type = g_strdup("text/plain");
	answer->body = g_bytes_new_static("down", 4);
}

/* ── The fixture ────────────────────────────────────────────────── */

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	AxisMetaTuning tuning;
	AxisIdentifyTuning identify_tuning;

	memset(fx, 0, sizeof(*fx));
	axis_test_log_init();
	axis_test_log_reset();
	fx->t = axis_test_library_new(12);
	if (fx->t == NULL)
		return;
	fx->disk = axis_test_library_disk(fx->t, "disk1");
	fx->volume_id = axis_test_library_add_volume(fx->t, fx->disk, "Disk one");
	fx->disk2 = axis_test_library_disk(fx->t, "disk2");
	fx->volume2_id = axis_test_library_add_volume_beside(fx->t, fx->disk2, "Calibre disk");
	path = g_build_filename(fx->t->dir, "data", NULL);
	fx->data = axis_data_dir_open(path, &error);
	g_assert_no_error(error);
	fx->settings = axis_settings_new();
	fx->meta = axis_meta_new(fx->t->pool, fx->settings, fx->data, &error);
	g_assert_no_error(error);
	fx->ol = axis_test_openlibrary_new();
	axis_test_plex_set_handler(fx->ol->api, handle, NULL);
	g_assert_true(axis_meta_add_provider(fx->meta, &fx->ol->info, &error));
	memset(&tuning, 0, sizeof(tuning));
	tuning.request_timeout_ms = 3000;
	tuning.background_ms = 8000;
	axis_meta_set_tuning(fx->meta, &tuning);
	fx->books = axis_books_new(fx->t->pool, fx->settings, fx->meta, NULL, NULL, fx->t->storage);
	fx->identify = axis_identify_new(fx->t->pool, fx->settings, fx->t->storage, fx->meta);
	memset(&identify_tuning, 0, sizeof(identify_tuning));
	identify_tuning.wait_ms = 6000;
	identify_tuning.budget_ms = 120000;
	identify_tuning.latest_year = 2026;
	axis_identify_set_tuning(fx->identify, &identify_tuning);
	axis_books_set_identify(fx->books, fx->identify);
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	g_assert_no_error(error);
	while (g_main_context_iteration(NULL, FALSE))
		;
	fx->registry = axis_module_registry_new();
	meta_stand_in.id = AXIS_META_MODULE_ID;
	meta_stand_in.name = "Metadata";
	g_assert_true(axis_module_registry_register(fx->registry, &meta_stand_in, NULL, &error));
	axis_test_books_register_dependencies(fx->registry);
	g_assert_true(axis_module_registry_register(fx->registry, axis_books_get_module(), fx->books, &error));
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_META_MODULE_ID, axis_meta_get_setting_table(fx->meta),
		&error));
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_IMPORT_MODULE_ID, axis_import_get_setting_table(),
		&error));
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_IDENTIFY_MODULE_ID, axis_identify_get_setting_table(),
		&error));
	g_assert_true(axis_settings_add_modules(fx->settings, fx->registry, &error));
	g_assert_true(axis_settings_load(fx->settings, fx->t->pool, &error));
	g_assert_true(axis_module_state_load(fx->registry, fx->t->pool, &error));
	g_assert_true(axis_module_registry_start_all(fx->registry, &error));
	g_assert_true(axis_module_registry_set_enabled(fx->registry, AXIS_BOOKS_MODULE_ID, TRUE, &error));
	g_assert_no_error(error);

	/* A Books folder Axis keeps, and a Calibre library at the top of a
	 * disk of its own. */
	fx->shelf = axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, SHELF, AXIS_MEDIA_BOOKS);
	g_assert_true(axis_storage_add_root_mode(fx->t->storage, fx->volume2_id, "", AXIS_MEDIA_BOOKS, "Calibre Library",
		AXIS_ROOT_MODE_CALIBRE, &fx->calibre, &error));
	g_assert_no_error(error);
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	if (fx->t == NULL) {
		axis_test_log_reset();
		return;
	}
	axis_books_stop(fx->books);
	axis_module_registry_stop_all(fx->registry);
	axis_meta_stop(fx->meta);
	while (g_main_context_iteration(NULL, FALSE))
		;
	axis_module_registry_free(fx->registry);
	axis_identify_unref(fx->identify);
	axis_books_unref(fx->books);
	axis_meta_unref(fx->meta);
	axis_test_openlibrary_free(fx->ol);
	axis_settings_unref(fx->settings);
	axis_data_dir_unref(fx->data);
	g_free(fx->disk);
	g_free(fx->disk2);
	axis_test_library_free(fx->t);
	axis_test_log_reset();
}

AXIS_TEST_DB_CASES(Fixture, fx->t != NULL)

/* ── Helpers ────────────────────────────────────────────────────── */

static gchar *
q(
	Fixture     *fx,
	const gchar *format,
	...
) G_GNUC_PRINTF(2, 3);

static gchar *
q(
	Fixture     *fx,
	const gchar *format,
	...
){
	g_autofree gchar *sql = NULL;
	va_list args;

	va_start(args, format);
	sql = g_strdup_vprintf(format, args);
	va_end(args);
	return axis_test_db_query(fx->t->db, sql);
}

static gint64
n(
	Fixture     *fx,
	const gchar *sql
){
	g_autofree gchar *text = axis_test_db_query(fx->t->db, sql);

	return text != NULL ? g_ascii_strtoll(text, NULL, 10) : -1;
}

#define expect_q(fx, want, ...) \
	G_STMT_START { \
		g_autofree gchar *expect_got = q((fx), __VA_ARGS__); \
		g_assert_cmpstr(expect_got, ==, (want)); \
	} G_STMT_END

#define expect_in(text, part) \
	G_STMT_START { \
		const gchar *expect_text = (text); \
		g_assert_nonnull(expect_text); \
		if (strstr(expect_text, (part)) == NULL) \
			g_error("\"%s\" is not in \"%s\"", (part), expect_text); \
	} G_STMT_END

static void
put_bytes(
	const gchar  *path,
	const guint8 *bytes,
	gsize         length
){
	g_autoptr(GError) error = NULL;
	g_autofree gchar *dir = g_path_get_dirname(path);

	g_assert_cmpint(g_mkdir_with_parents(dir, 0755), ==, 0);
	g_assert_true(g_file_set_contents(path, (const gchar *)bytes, (gssize)length, &error));
	g_assert_no_error(error);
}

/* An EPUB at books/@rel. */
static void
put_book(
	Fixture     *fx,
	const gchar *rel,
	const gchar *title,
	const gchar *author,
	const gchar *isbn,
	gchar        fill
){
	g_autoptr(GByteArray) epub = axis_test_books_epub(title, author, isbn, NULL, 2000, fill);
	g_autofree gchar *path = g_build_filename(fx->disk, SHELF, rel, NULL);

	put_bytes(path, epub->data, epub->len);
}

/* A Calibre package document. */
static gchar *
opf(
	const gchar *title,
	const gchar *author,
	const gchar *isbn,
	guint        id
){
	g_autofree gchar *isbn_line = isbn != NULL ? g_strdup_printf("    <dc:identifier opf:scheme=\"ISBN\">%s"
		"</dc:identifier>\n", isbn) : g_strdup("");

	return g_strdup_printf("<?xml version='1.0' encoding='utf-8'?>\n"
		"<package xmlns=\"http://www.idpf.org/2007/opf\" unique-identifier=\"uuid_id\" version=\"2.0\">\n"
		"  <metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\" xmlns:opf=\"http://www.idpf.org/2007/opf\">\n"
		"    <dc:identifier opf:scheme=\"calibre\" id=\"calibre_id\">%u</dc:identifier>\n"
		"    <dc:identifier opf:scheme=\"uuid\" id=\"uuid_id\">00000000-0000-4000-8000-%012u</dc:identifier>\n"
		"    <dc:title>%s</dc:title>\n"
		"    <dc:creator opf:role=\"aut\">%s</dc:creator>\n"
		"%s"
		"    <dc:language>eng</dc:language>\n"
		"  </metadata>\n"
		"  <guide><reference type=\"cover\" title=\"Cover\" href=\"cover.jpg\"/></guide>\n"
		"</package>\n", id, id, title, author, isbn_line);
}

/* A book folder of the Calibre library: @folder ("Ann Example/The Saltmere
 * Ledger (1)"), with its metadata.opf (@opf_text, nullable), a cover, and an
 * EPUB of @title by @author (nullable: none). */
static void
put_calibre_book(
	Fixture     *fx,
	const gchar *folder,
	const gchar *opf_text,
	const gchar *title,
	const gchar *author,
	const gchar *isbn
){
	g_autofree gchar *dir = g_build_filename(fx->disk2, folder, NULL);
	g_autofree gchar *cover = g_build_filename(dir, "cover.jpg", NULL);

	g_assert_cmpint(g_mkdir_with_parents(dir, 0755), ==, 0);
	put_bytes(cover, (const guint8 *)"not a picture", 13);
	if (opf_text != NULL) {
		g_autofree gchar *path = g_build_filename(dir, "metadata.opf", NULL);

		put_bytes(path, (const guint8 *)opf_text, strlen(opf_text));
	}
	if (title != NULL) {
		g_autoptr(GByteArray) epub = axis_test_books_epub(title, author, isbn, NULL, 2000, 'c');
		g_autofree gchar *name = g_strdup_printf("%s - %s.epub", title, author);
		g_autofree gchar *path = g_build_filename(dir, name, NULL);

		put_bytes(path, epub->data, epub->len);
	}
}

/* Calibre's own files at the library's top. */
static void
put_calibre_top(Fixture *fx)
{
	g_autofree gchar *db = g_build_filename(fx->disk2, "metadata.db", NULL);
	g_autofree gchar *prefs = g_build_filename(fx->disk2, "metadata_db_prefs_backup.json", NULL);

	put_bytes(db, (const guint8 *)"SQLite format 3\0made-up", 23);
	put_bytes(prefs, (const guint8 *)"{}", 2);
}

static void
scan(Fixture *fx)
{
	g_autoptr(AxisScanResult) result = axis_test_library_scan_expect(fx->t, fx->shelf, AXIS_SCAN_COMPLETE,
		AXIS_SCAN_REASON_NONE);

	g_assert_nonnull(result);
}

/* Identification of the Books folder until nothing is left. */
static void
identify(Fixture *fx)
{
	guint i;

	for (i = 0; i < 10; i++) {
		g_autoptr(GError) error = NULL;
		AxisIdentifyReport report;

		g_assert_true(axis_identify_run_root(fx->identify, fx->shelf, NULL, &report, &error));
		g_assert_no_error(error);
		if (report.skipped != NULL)
			g_error("identification passed the folder by: %s", report.skipped);
		g_assert_false(report.provider_down);
		if (report.pending == 0)
			return;
	}
	g_error("identification did not finish");
}

/* One read of the Calibre libraries that are due. */
static void
calibre(Fixture *fx)
{
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_books_calibre_run(fx->books, NULL, &fx->report, &error));
	g_assert_no_error(error);
}

/* A person's Read now, then the run. */
static void
calibre_again(Fixture *fx)
{
	g_autoptr(GError) error = NULL;

	g_usleep(10000);
	g_assert_true(axis_books_calibre_ask(fx->books, fx->calibre, "alice", &error));
	g_assert_no_error(error);
	calibre(fx);
}

/* The unit at books/@rel: "state confidence title how". */
static gchar *
unit(
	Fixture     *fx,
	const gchar *rel
){
	return q(fx, "SELECT i.state || ' ' || coalesce(i.confidence, '-') || ' ' || coalesce(t.title, '-') || ' ' ||"
		" coalesce(i.linked_how, '-') FROM library_identity i LEFT JOIN meta_title t ON t.id = i.title_id"
		" WHERE i.root_id = %" G_GINT64_FORMAT " AND i.rel_path = '%s'", fx->shelf, rel);
}

#define expect_unit(fx, rel, want) \
	G_STMT_START { \
		g_autofree gchar *expect_got = unit((fx), (rel)); \
		if (g_strcmp0(expect_got, (want)) != 0) { \
			g_autofree gchar *expect_why = q((fx), "SELECT reasons::text || ' | ' || coalesce(read_text, '')" \
				" FROM library_identity WHERE rel_path = '%s'", (rel)); \
			g_error("%s: expected '%s', got '%s' (%s)", (rel), (want), expect_got != NULL ? expect_got : \
				"no unit", expect_why != NULL ? expect_why : ""); \
		} \
	} G_STMT_END

static gint64
unit_id(
	Fixture     *fx,
	const gchar *rel
){
	g_autofree gchar *id = q(fx, "SELECT id FROM library_identity WHERE root_id = %" G_GINT64_FORMAT
		" AND rel_path = '%s'", fx->shelf, rel);

	g_assert_nonnull(id);
	return g_ascii_strtoll(id, NULL, 10);
}

static gint64
work_of(
	Fixture     *fx,
	const gchar *provider_id
){
	g_autofree gchar *id = q(fx, "SELECT id FROM meta_title WHERE kind = 'book' AND provider_id = '%s'",
		provider_id);

	g_assert_nonnull(id);
	return g_ascii_strtoll(id, NULL, 10);
}

/* The made-up work "The Saltmere Ledger", stored and managed. */
static gint64
add_saltmere(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	AxisMetaTitleAnswer answer;
	AxisBooksAdd add;
	gint64 book = 0;

	memset(&answer, 0, sizeof(answer));
	g_assert_true(axis_meta_lookup(fx->meta, fx->ol->info.name, AXIS_META_KIND_BOOK, AXIS_TEST_BOOKS_WORK, 5000,
		&answer, &error));
	g_assert_no_error(error);
	g_assert_nonnull(answer.title);
	memset(&add, 0, sizeof(add));
	add.title_id = answer.title->id;
	add.monitored = TRUE;
	axis_meta_title_answer_clear(&answer);
	g_assert_true(axis_books_add(fx->books, &add, "alice", &book, &error));
	g_assert_no_error(error);
	return book;
}

static gint
compare_names(
	gconstpointer a,
	gconstpointer b
){
	return strcmp(*(const gchar *const *)a, *(const gchar *const *)b);
}

/* Every name under @dir with its kind, size, mode, times, inode, link
 * target and content hash: equal digests mean nothing changed there. */
static void
digest_dir(
	const gchar *dir,
	const gchar *prefix,
	GString     *out
){
	g_autoptr(GDir) handle = g_dir_open(dir, 0, NULL);
	g_autoptr(GPtrArray) names = g_ptr_array_new_with_free_func(g_free);
	const gchar *name;
	guint i;

	g_assert_nonnull(handle);
	while ((name = g_dir_read_name(handle)) != NULL)
		g_ptr_array_add(names, g_strdup(name));
	g_ptr_array_sort(names, compare_names);
	for (i = 0; i < names->len; i++) {
		const gchar *entry = g_ptr_array_index(names, i);
		g_autofree gchar *path = g_build_filename(dir, entry, NULL);
		g_autofree gchar *rel = g_strconcat(prefix, "/", entry, NULL);
		struct stat st;

		g_assert_cmpint(lstat(path, &st), ==, 0);
		g_string_append_printf(out, "%s mode=%o size=%" G_GINT64_FORMAT " mtime=%" G_GINT64_FORMAT ".%ld ctime=%"
			G_GINT64_FORMAT ".%ld ino=%" G_GUINT64_FORMAT, rel, (guint)st.st_mode, (gint64)st.st_size,
			(gint64)st.st_mtim.tv_sec, st.st_mtim.tv_nsec, (gint64)st.st_ctim.tv_sec, st.st_ctim.tv_nsec,
			(guint64)st.st_ino);
		if (S_ISLNK(st.st_mode)) {
			g_autofree gchar *target = g_file_read_link(path, NULL);

			g_string_append_printf(out, " -> %s\n", target);
		} else if (S_ISREG(st.st_mode)) {
			g_autofree gchar *content = NULL;
			gsize length = 0;
			g_autofree gchar *sum = NULL;

			g_assert_true(g_file_get_contents(path, &content, &length, NULL));
			sum = g_compute_checksum_for_data(G_CHECKSUM_SHA256, (const guchar *)content, length);
			g_string_append_printf(out, " %s\n", sum);
		} else if (S_ISDIR(st.st_mode)) {
			g_string_append_c(out, '\n');
			digest_dir(path, rel, out);
		} else {
			g_string_append(out, " special\n");
		}
	}
}

static gchar *
digest(const gchar *dir)
{
	GString *out = g_string_new(NULL);

	digest_dir(dir, "", out);
	return g_string_free(out, FALSE);
}

/* ── 5.10, 5.11, 5.14: identification ───────────────────────────── */

/* 5.10: Linked by ISBN.  A filed EPUB that gives the ISBN of an edition of
 * the work its title names is linked by itself, sure, with what it says;
 * Add all manages its book, whose file it is (In library), and nothing on
 * the disk changes. */
static void
test_linked_by_isbn(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisBookFacts) facts = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	g_autofree gchar *reasons = NULL;
	g_autofree gchar *reason = NULL;
	guint added = 0;
	guint skipped = 0;
	gint64 book;

	put_book(fx, FILED, "The Saltmere Ledger", "Ann Example", AXIS_TEST_BOOKS_EBOOK, 'a');
	scan(fx);
	before = digest(fx->disk);
	identify(fx);
	expect_unit(fx, FILED, "linked sure The Saltmere Ledger auto");
	reasons = q(fx, "SELECT reasons::text FROM library_identity WHERE rel_path = '%s'", FILED);
	expect_in(reasons, "isbn");
	expect_q(fx, "epub ok The Saltmere Ledger|Ann Example|" AXIS_TEST_BOOKS_EBOOK,
		"SELECT format || ' ' || state || ' ' || said_title || '|' || said_authors || '|' || said_isbn"
		" FROM book_disk_file");
	/* Not managed yet: no book, no link. */
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book"), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_file"), ==, 0);

	g_assert_true(axis_identify_add_all(fx->identify, fx->shelf, 0, FALSE, "alice", &added, &skipped, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(added, ==, 1);
	g_assert_cmpuint(skipped, ==, 0);
	expect_q(fx, "identification true", "SELECT bf.came || ' ' || (bf.identity_id IS NOT NULL) FROM book_file bf");
	book = n(fx, "SELECT id FROM book");
	g_assert_true(axis_books_get(fx->books, book, &facts, &error));
	g_assert_no_error(error);
	g_assert_cmpint(axis_book_derive(facts, &reason), ==, AXIS_BOOK_IN_LIBRARY);
	/* Its history says where it was found. */
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_event WHERE kind = 'added'"), ==, 1);
	/* Nothing on the disk changed: no file moved, renamed or written. */
	after = digest(fx->disk);
	g_assert_cmpstr(before, ==, after);
	/* Its file is not converted by itself: it is the owner's. */
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_conversion"), ==, 0);
}

/* One run of books.covers brings the cover of the one book there is. */
static void
expect_cover_comes(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	AxisBooksCoversReport report;

	axis_test_books_lose_cover(fx->t->db);
	g_assert_true(axis_meta_skip_waits(fx->meta, "openlibrary"));
	g_assert_true(axis_books_covers_run(fx->books, NULL, &report, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(report.looked, ==, 1);
	g_assert_cmpuint(report.found, ==, 1);
	expect_q(fx, "openlibrary /b/id/9000001", "SELECT poster_provider || ' ' || poster_ref FROM meta_title"
		" WHERE provider = 'hardcover'");
}

/* A book found on disk, or in a Calibre library, that Axis does not manage
 * and whose record has no cover gets Open Library's. */
static void
test_cover_on_disk(Fixture *fx, gconstpointer data)
{
	put_book(fx, FILED, "The Saltmere Ledger", "Ann Example", AXIS_TEST_BOOKS_EBOOK, 'a');
	scan(fx);
	identify(fx);
	expect_unit(fx, FILED, "linked sure The Saltmere Ledger auto");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book"), ==, 0);
	/* Not one that waits for a person's word. */
	{
		g_autoptr(GError) error = NULL;
		AxisBooksCoversReport report;

		axis_test_books_lose_cover(fx->t->db);
		axis_test_db_exec(fx->t->db, "UPDATE library_identity SET state = 'review', linked_how = NULL");
		g_assert_cmpint(n(fx, "SELECT count(*) FROM library_identity WHERE title_id IS NOT NULL"), ==, 1);
		g_assert_true(axis_books_covers_run(fx->books, NULL, &report, &error));
		g_assert_no_error(error);
		g_assert_cmpuint(report.looked, ==, 0);
		axis_test_db_exec(fx->t->db, "UPDATE library_identity SET state = 'linked', linked_how = 'auto'");
	}
	expect_cover_comes(fx);
}

static void
test_cover_in_calibre(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *text = opf("The Saltmere Ledger", "Ann Example", AXIS_TEST_BOOKS_EBOOK, 1);

	put_calibre_top(fx);
	put_calibre_book(fx, "Ann Example/The Saltmere Ledger (1)", text, "The Saltmere Ledger", "Ann Example",
		AXIS_TEST_BOOKS_EBOOK);
	calibre(fx);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_calibre_book WHERE match_state = 'matched'"), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book"), ==, 0);
	expect_cover_comes(fx);
}

/* 5.11: Two works fit.  A file whose title and author two works fit waits
 * for a person with both as candidates and is linked to neither; the
 * person's choice links it. */
static void
test_two_works_fit(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	const gchar *rel = "Dee Sample/Harbor of Echoes/harbor.epub";
	gint64 chosen;

	put_book(fx, rel, "Harbor of Echoes", "Dee Sample", NULL, 'h');
	scan(fx);
	identify(fx);
	expect_unit(fx, rel, "review unknown - -");
	g_assert_cmpint(n(fx, "SELECT jsonb_array_length(candidates) FROM library_identity"), ==, 2);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_file"), ==, 0);
	expect_q(fx, "Harbor of Echoes", "SELECT read_title FROM library_identity");

	chosen = work_of(fx, "OL9200002W");
	g_assert_true(axis_identify_act(fx->identify, unit_id(fx, rel), AXIS_IDENTIFY_CHOOSE, chosen, "alice", &error));
	g_assert_no_error(error);
	expect_unit(fx, rel, "linked unknown Harbor of Echoes chosen");
	expect_q(fx, "2015", "SELECT t.year FROM library_identity i JOIN meta_title t ON t.id = i.title_id");
}

/* 5.14: A loose file.  A file at the folder's top is identified from inside
 * as a filed one is, without folder names, and is not moved when its book
 * is managed; one that says nothing of itself waits, never guessed; a
 * filed file that says nothing is offered by its folders' names, for a
 * person's word. */
static void
test_loose_file(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	g_autofree gchar *loose = g_build_filename(fx->disk, SHELF, "saltmere.epub", NULL);
	const gchar *untitled = "Ann Example/The Saltmere Ledger/untitled.epub";
	guint added = 0;

	put_book(fx, "saltmere.epub", "The Saltmere Ledger", "Ann Example", NULL, 'l');
	put_book(fx, "notes.epub", NULL, NULL, NULL, 'n');
	put_book(fx, untitled, NULL, NULL, NULL, 'u');
	/* Not filed as Author/Title/ at the folder's top: its folders' names
	 * are not a book's. */
	put_book(fx, "Ann Example - The Saltmere Ledger/untitled.epub", NULL, NULL, NULL, 'v');
	put_book(fx, "Shelf two/Ann Example/The Saltmere Ledger/untitled.epub", NULL, NULL, NULL, 'w');
	scan(fx);
	before = digest(fx->disk);
	identify(fx);
	expect_unit(fx, "saltmere.epub", "linked sure The Saltmere Ledger auto");
	expect_unit(fx, "notes.epub", "review unknown - -");
	expect_unit(fx, untitled, "review likely - -");
	expect_unit(fx, "Ann Example - The Saltmere Ledger/untitled.epub", "review unknown - -");
	expect_unit(fx, "Shelf two/Ann Example/The Saltmere Ledger/untitled.epub", "review unknown - -");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM library_identity WHERE rel_path LIKE '%/untitled.epub'"
		" AND jsonb_array_length(candidates) > 0"), ==, 1);
	expect_q(fx, "The Saltmere Ledger", "SELECT t.title FROM library_identity i, jsonb_array_elements(i.candidates) c"
		" JOIN meta_title t ON t.id = (c->>'id')::bigint WHERE i.rel_path = '%s'", untitled);
	g_assert_true(axis_identify_add_all(fx->identify, fx->shelf, 0, TRUE, "alice", &added, NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(added, ==, 1);
	/* The loose file is the book's, where it is. */
	expect_q(fx, "saltmere.epub", "SELECT lf.rel_path FROM book_file bf JOIN library_file lf ON lf.id = bf.file_id");
	g_assert_true(g_file_test(loose, G_FILE_TEST_IS_REGULAR));
	after = digest(fx->disk);
	g_assert_cmpstr(before, ==, after);
}

/* 19.19: A loose file that says nothing is offered by its own name, for a
 * person's word, and so is the work that comes close to a title with a slip
 * of the pen: neither is linked. */
static void
test_loose_by_name(Fixture *fx, gconstpointer data)
{
	const gchar *named = "Cy Placeholder - [TIDES 03] - Tidewater Almanac (v5.0).epub";

	put_book(fx, named, NULL, NULL, NULL, 'a');
	put_book(fx, "slip.epub", "Tidewater Almanack", "Cy Placeholder", NULL, 'b');
	scan(fx);
	identify(fx);
	expect_unit(fx, named, "review likely - -");
	expect_unit(fx, "slip.epub", "review unknown - -");
	expect_q(fx, "2 Tidewater Almanac", "SELECT count(*) || ' ' || min(t.title) FROM library_identity i,"
		" jsonb_array_elements(i.candidates) c JOIN meta_title t ON t.id = (c->>'id')::bigint%s", "");
}

/* A file identification already knows: one an import of Axis filed is its
 * book's by that import, and the module off stops the run with why. */
static void
test_imported_and_module_off(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisIdentifyReport report;
	gint64 book;

	put_book(fx, FILED, "The Saltmere Ledger", "Ann Example", NULL, 'i');
	scan(fx);
	book = add_saltmere(fx);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM library_file"), ==, 1);
	g_free(q(fx, "INSERT INTO book_file (book_id, file_id, format, size_bytes, came) SELECT %" G_GINT64_FORMAT
		", id, 'epub', size, 'import' FROM library_file RETURNING id", book));
	identify(fx);
	expect_unit(fx, FILED, "linked sure The Saltmere Ledger imported");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_file"), ==, 1);

	/* With the module off, the next file waits for it. */
	put_book(fx, "another.epub", "Tidewater Almanac", "Cy Placeholder", NULL, 't');
	scan(fx);
	axis_books_stop(fx->books);
	g_assert_true(axis_module_registry_set_enabled(fx->registry, AXIS_BOOKS_MODULE_ID, FALSE, &error));
	g_assert_no_error(error);
	g_assert_true(axis_identify_run_root(fx->identify, fx->shelf, NULL, &report, &error));
	g_assert_no_error(error);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM library_identity WHERE rel_path = 'another.epub' AND state = 'linked'"),
		==, 0);
}

/* ── 5.12, 5.13, 5.15: a Calibre library ────────────────────────── */

/* 5.12: Already in the library.  A managed book found in the Calibre
 * library by the ISBN of its metadata.opf is In library there, with the
 * evidence, is not searched for, and its history says so once. */
static void
test_already_there(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisBookFacts) facts = NULL;
	g_autofree gchar *text = opf("The Saltmere Ledger", "Ann Example", AXIS_TEST_BOOKS_PAPERBACK, 1);
	g_autofree gchar *reason = NULL;
	gint64 book;

	put_calibre_top(fx);
	put_calibre_book(fx, "Ann Example/The Saltmere Ledger (1)", text, "The Saltmere Ledger", "Ann Example", NULL);
	book = add_saltmere(fx);
	g_assert_true(axis_books_get(fx->books, book, &facts, &error));
	g_assert_cmpint(axis_book_derive(facts, NULL), ==, AXIS_BOOK_WANTED);
	g_clear_pointer(&facts, axis_book_facts_free);

	calibre(fx);
	g_assert_cmpuint(fx->report.libraries, ==, 1);
	g_assert_cmpuint(fx->report.read, ==, 1);
	g_assert_cmpuint(fx->report.matched, ==, 1);
	expect_q(fx, "Ann Example/The Saltmere Ledger (1) 1 true matched isbn " AXIS_TEST_BOOKS_PAPERBACK,
		"SELECT path || ' ' || calibre_id || ' ' || from_opf || ' ' || match_state || ' ' || matched_how || ' ' ||"
		" said_isbn FROM book_calibre_book");
	expect_q(fx, "[{\"name\": \"The Saltmere Ledger - Ann Example.epub\", \"size\": 1, \"format\": \"epub\"}]",
		"SELECT regexp_replace(files::text, '\"size\": [0-9]+', '\"size\": 1') FROM book_calibre_book");
	g_assert_true(axis_books_get(fx->books, book, &facts, &error));
	g_assert_no_error(error);
	g_assert_cmpint(axis_book_derive(facts, &reason), ==, AXIS_BOOK_IN_LIBRARY);
	expect_in(reason, "It is in the Calibre library Calibre Library, at Ann Example/The Saltmere Ledger (1) (found "
		"by its ISBN)");
	/* Not searched for: the scheduler's test says so. */
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book b WHERE " AXIS_BOOKS_IN_CALIBRE_SQL("b")), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_event WHERE kind = 'in_calibre' AND text LIKE"
		" 'Found in the Calibre library Calibre Library, at Ann Example/The Saltmere Ledger (1), by its ISBN%'"), ==, 1);
	/* A read again changes nothing, and says nothing twice. */
	calibre_again(fx);
	g_assert_cmpuint(fx->report.read, ==, 0);
	g_assert_cmpuint(fx->report.unchanged, ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_event WHERE kind = 'in_calibre'"), ==, 1);
	/* A book folder gone from the library is gone from Axis too (the
	 * library still lists another: one that lists none is not believed). */
	put_calibre_book(fx, "Cy Placeholder/Tidewater Almanac (2)", NULL, "Tidewater Almanac", "Cy Placeholder", NULL);
	{
		g_autofree gchar *dir = g_build_filename(fx->disk2, "Ann Example", NULL);
		g_autofree gchar *argv = g_strdup_printf("rm -rf '%s'", dir);

		g_assert_cmpint(system(argv), ==, 0);
	}
	calibre_again(fx);
	g_assert_cmpuint(fx->report.gone, ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_calibre_book"), ==, 1);
	expect_q(fx, "", "SELECT coalesce(problem, '') FROM book_calibre_library");
	g_clear_pointer(&facts, axis_book_facts_free);
	g_assert_true(axis_books_get(fx->books, book, &facts, &error));
	g_assert_cmpint(axis_book_derive(facts, NULL), ==, AXIS_BOOK_WANTED);
}

/* 5.13: A hand-over confirmed.  A hand-over taken from an ingest folder
 * whose application fills the Calibre library is confirmed once the read
 * finds the book there; one of an ingest folder that names no library is
 * not. */
static void
test_handover_confirmed(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *text = opf("The Saltmere Ledger", "Ann Example", AXIS_TEST_BOOKS_PAPERBACK, 3);
	g_autofree gchar *ingest_dir = g_build_filename(fx->disk, INGEST, NULL);
	gint64 ingest = 0;
	gint64 book;

	axis_test_storage_mkdir(ingest_dir);
	g_assert_true(axis_storage_add_root_mode(fx->t->storage, fx->volume_id, INGEST, AXIS_MEDIA_BOOKS, "Book ingest",
		AXIS_ROOT_MODE_HANDOVER, &ingest, &error));
	g_assert_no_error(error);
	book = add_saltmere(fx);
	g_free(q(fx, "INSERT INTO book_handover (book_id, root_id, volume_id, folder, folder_name, name, format,"
		" size_bytes, inode, sha256, state, taken_at) VALUES (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT ", %"
		G_GINT64_FORMAT ", 'ingest', 'Book ingest', 'The Saltmere Ledger - Ann Example.epub', 'epub', 1, 1, '%064d',"
		" 'taken', now()) RETURNING id", book, ingest, fx->volume_id, 0));
	put_calibre_book(fx, "Ann Example/The Saltmere Ledger (3)", text, "The Saltmere Ledger", "Ann Example", NULL);

	/* No library named for the ingest folder: found, not confirmed. */
	calibre(fx);
	g_assert_cmpuint(fx->report.matched, ==, 1);
	g_assert_cmpuint(fx->report.confirmed, ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_handover WHERE found_at IS NOT NULL"), ==, 0);

	/* Named: the next match confirms it, once. */
	g_assert_true(axis_books_calibre_set_ingest(fx->books, ingest, fx->calibre, "alice", &error));
	g_assert_no_error(error);
	expect_q(fx, "alice", "SELECT set_by FROM book_ingest_calibre");
	g_free(q(fx, "UPDATE book_calibre_book SET match_state = 'pending', matched_how = NULL, title_id = NULL"));
	calibre(fx);
	g_assert_cmpuint(fx->report.confirmed, ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_handover WHERE found_at IS NOT NULL"), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_event WHERE kind = 'handover_imported' AND text LIKE"
		" '%in the Calibre library Calibre Library, at Ann Example/The Saltmere Ledger (3).'"), ==, 1);
	g_free(q(fx, "UPDATE book_calibre_book SET match_state = 'pending', matched_how = NULL, title_id = NULL"));
	calibre(fx);
	g_assert_cmpuint(fx->report.confirmed, ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_event WHERE kind = 'handover_imported'"), ==, 1);

	/* Refused: a folder that is not an ingest folder, a library that is not
	 * a Calibre library. */
	g_assert_false(axis_books_calibre_set_ingest(fx->books, fx->shelf, fx->calibre, "alice", &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND);
	g_clear_error(&error);
	g_assert_false(axis_books_calibre_set_ingest(fx->books, ingest, fx->shelf, "alice", &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID);
	g_clear_error(&error);
	/* None: the choice goes. */
	g_assert_true(axis_books_calibre_set_ingest(fx->books, ingest, 0, "alice", &error));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_ingest_calibre"), ==, 0);
}

typedef struct
{
	gint    fd;
	GHashTable *dirs;	/* watch descriptor -> path */
} Watch;

static void
watch_dir(
	Watch       *watch,
	const gchar *dir
){
	g_autoptr(GDir) handle = g_dir_open(dir, 0, NULL);
	const gchar *name;
	gint wd;

	wd = inotify_add_watch(watch->fd, dir, IN_ALL_EVENTS | IN_DONT_FOLLOW);
	g_assert_cmpint(wd, >=, 0);
	g_hash_table_insert(watch->dirs, GINT_TO_POINTER(wd), g_strdup(dir));
	while (handle != NULL && (name = g_dir_read_name(handle)) != NULL) {
		g_autofree gchar *path = g_build_filename(dir, name, NULL);
		struct stat st;

		if (lstat(path, &st) == 0 && S_ISDIR(st.st_mode))
			watch_dir(watch, path);
	}
}

/* The events since the watch began, one line each: "dir/name MASK". */
static GPtrArray *
watch_read(Watch *watch)
{
	GPtrArray *lines = g_ptr_array_new_with_free_func(g_free);
	gchar buffer[65536] __attribute__((aligned(__alignof__(struct inotify_event))));

	for (;;) {
		gssize got = read(watch->fd, buffer, sizeof(buffer));
		gssize at = 0;

		if (got <= 0)
			break;
		while (at < got) {
			const struct inotify_event *event = (const struct inotify_event *)(buffer + at);
			const gchar *dir = g_hash_table_lookup(watch->dirs, GINT_TO_POINTER(event->wd));

			g_ptr_array_add(lines, g_strdup_printf("%s/%s %08x", dir != NULL ? dir : "?", event->len > 0 ?
				event->name : "", event->mask));
			at += (gssize)(sizeof(struct inotify_event) + event->len);
		}
	}
	return lines;
}

/* 5.15: Its database is never opened.  The library's metadata.db is never
 * opened or touched, nothing in the library changes (names, sizes, times,
 * inodes, contents), and the events of a watch of every folder of it are
 * opens and reads only; a package document with an entity or of 2 MiB is
 * refused, a book folder without one is read from its book file, and an
 * author folder that is a link is not followed. */
static void
test_metadata_db_untouched(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *good = opf("The Saltmere Ledger", "Ann Example", AXIS_TEST_BOOKS_PAPERBACK, 1);
	g_autofree gchar *entity = g_strdup("<?xml version='1.0'?>\n<!DOCTYPE package [<!ENTITY t \"The Saltmere "
		"Ledger\">]>\n<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"2.0\"><metadata "
		"xmlns:dc=\"http://purl.org/dc/elements/1.1/\"><dc:title>&t;</dc:title></metadata></package>\n");
	g_autofree gchar *outside = g_build_filename(fx->t->dir, "outside", NULL);
	g_autofree gchar *link = g_build_filename(fx->disk2, "Linked Author", NULL);
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	g_autoptr(GPtrArray) events = NULL;
	g_autoptr(GString) big = g_string_new("<?xml version='1.0'?>\n<package><metadata><!-- ");
	Watch watch;
	guint opened = 0;
	guint i;

	put_calibre_top(fx);
	put_calibre_book(fx, "Ann Example/The Saltmere Ledger (1)", good, "The Saltmere Ledger", "Ann Example", NULL);
	put_calibre_book(fx, "Ann Example/Entity (2)", entity, NULL, NULL, NULL);
	while (big->len < 2 * 1024 * 1024)
		g_string_append(big, "made-up padding ");
	g_string_append(big, "--></metadata></package>\n");
	put_calibre_book(fx, "Bo Sample/Too Large (4)", big->str, NULL, NULL, NULL);
	put_calibre_book(fx, "Cy Placeholder/Tidewater Almanac (5)", NULL, "Tidewater Almanac", "Cy Placeholder", NULL);
	put_calibre_book(fx, "Dee Sample/Nothing Here (6)", NULL, NULL, NULL, NULL);
	/* A link to a library outside: not followed. */
	{
		g_autofree gchar *far = g_build_filename(outside, "Far Book (7)", "metadata.opf", NULL);

		put_bytes(far, (const guint8 *)good, strlen(good));
		g_assert_cmpint(symlink(outside, link), ==, 0);
	}
	before = digest(fx->disk2);
	watch.fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	g_assert_cmpint(watch.fd, >=, 0);
	watch.dirs = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, g_free);
	watch_dir(&watch, fx->disk2);

	calibre(fx);
	calibre_again(fx);
	events = watch_read(&watch);
	close(watch.fd);
	g_hash_table_unref(watch.dirs);

	for (i = 0; i < events->len; i++) {
		const gchar *line = g_ptr_array_index(events, i);
		guint mask = (guint)g_ascii_strtoull(strrchr(line, ' ') + 1, NULL, 16);

		if (strstr(line, "/metadata.db ") != NULL)
			g_error("metadata.db was touched: %s", line);
		if ((mask & (IN_MODIFY | IN_ATTRIB | IN_CLOSE_WRITE | IN_CREATE | IN_DELETE | IN_DELETE_SELF |
		        IN_MOVED_FROM | IN_MOVED_TO | IN_MOVE_SELF)) != 0)
			g_error("the library was changed: %s", line);
		/* (The disk's marker, .axis-volume, is the volume guard's: a disk
		 * added read-only has none.) */
		if ((mask & IN_OPEN) != 0 && (mask & IN_ISDIR) == 0 && strstr(line, "/.axis-volume ") == NULL) {
			g_test_message("opened: %s", line);
			opened++;
		}
	}
	/* The files opened: two package documents (the entity's among them;
	 * one of 2 MiB is refused by its size, unopened) and one book file, on
	 * the first read only. */
	g_assert_cmpuint(opened, ==, 3);
	after = digest(fx->disk2);
	g_assert_cmpstr(before, ==, after);

	expect_q(fx, "Ann Example/Entity (2) unreadable false|Ann Example/The Saltmere Ledger (1) ok true|"
		"Bo Sample/Too Large (4) unreadable false|Cy Placeholder/Tidewater Almanac (5) ok true|"
		"Dee Sample/Nothing Here (6) no_book false",
		"SELECT string_agg(path || ' ' || state || ' ' || (problem IS NULL), '|' ORDER BY path)"
		" FROM book_calibre_book");
	expect_q(fx, "Ann Example/The Saltmere Ledger (1) matched|Cy Placeholder/Tidewater Almanac (5) matched|"
		"Dee Sample/Nothing Here (6) none",
		"SELECT string_agg(path || ' ' || match_state, '|' ORDER BY path) FROM book_calibre_book"
		" WHERE state IN ('ok', 'no_book')");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_calibre_book WHERE path LIKE 'Linked%' OR path LIKE 'Far%'"),
		==, 0);
	expect_q(fx, "5", "SELECT books FROM book_calibre_library");
	/* Its scan is refused, and nothing of it is in the library's index. */
	g_assert_cmpint(n(fx, "SELECT count(*) FROM library_file WHERE root_id = (SELECT id FROM library_root"
		" WHERE mode = 'calibre')"), ==, 0);
}

/* A Calibre library's kind: only for Books, allowed at a disk's top, never
 * scanned, never an import's destination, and not taken from a folder that
 * holds files Axis keeps. */
static void
test_calibre_kind(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *films = g_build_filename(fx->disk, "films", NULL);
	gint64 id = 0;

	axis_test_storage_mkdir(films);
	g_assert_false(axis_storage_add_root_mode(fx->t->storage, fx->volume_id, "films", AXIS_MEDIA_MOVIES, "Films",
		AXIS_ROOT_MODE_CALIBRE, &id, &error));
	g_assert_nonnull(error);
	expect_in(error->message, "Only a library folder for Books can be a Calibre library");
	g_clear_error(&error);
	/* The kept folder holds a file: it cannot become a Calibre library. */
	put_book(fx, "saltmere.epub", "The Saltmere Ledger", "Ann Example", NULL, 'k');
	scan(fx);
	g_assert_false(axis_storage_set_root_mode(fx->t->storage, fx->shelf, AXIS_ROOT_MODE_CALIBRE, &error));
	g_assert_nonnull(error);
	expect_in(error->message, "add the folder again as a Calibre library");
	g_clear_error(&error);
	/* A Calibre library is never scanned. */
	{
		g_autoptr(AxisScanResult) result = NULL;

		g_assert_false(axis_library_scan_root(fx->t->library, fx->calibre, NULL, &result, &error));
		g_assert_error(error, AXIS_LIBRARY_ERROR, AXIS_LIBRARY_ERROR_INVALID);
		expect_in(error->message, "is a Calibre library, which Axis does not scan");
		g_clear_error(&error);
	}
	/* A Calibre library stays one: never scanned, Axis knows none of its
	 * files, so it is not made a folder that Axis keeps (scanned, its files
	 * offered for deletion on Duplicates), an import folder (its books moved
	 * out) or an ingest folder. */
	put_calibre_top(fx);
	{
		static const AxisRootMode others[] = { AXIS_ROOT_MODE_KEEP, AXIS_ROOT_MODE_IMPORT, AXIS_ROOT_MODE_HANDOVER };
		guint k;

		for (k = 0; k < G_N_ELEMENTS(others); k++) {
			g_assert_false(axis_storage_set_root_mode(fx->t->storage, fx->calibre, others[k], &error));
			g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID);
			expect_in(error->message, "A Calibre library stays one");
			expect_in(error->message, "remove this library folder (nothing on the disk is deleted) and add the folder "
				"again");
			g_clear_error(&error);
		}
		expect_q(fx, "calibre", "SELECT mode FROM library_root WHERE id = %" G_GINT64_FORMAT, fx->calibre);
	}
	/* A folder that holds metadata.db at its top is added only as a
	 * Calibre library, and a folder Axis keeps that comes to hold one
	 * becomes no import or ingest folder. */
	{
		g_autofree gchar *copy = g_build_filename(fx->disk, "Library copy", NULL);
		g_autofree gchar *copy_db = g_build_filename(copy, "metadata.db", NULL);
		g_autofree gchar *shelf_db = g_build_filename(fx->disk, SHELF, "metadata.db", NULL);
		static const AxisRootMode refused[] = { AXIS_ROOT_MODE_KEEP, AXIS_ROOT_MODE_IMPORT, AXIS_ROOT_MODE_HANDOVER };
		gint64 made = 0;
		guint k;

		put_bytes(copy_db, (const guint8 *)"SQLite format 3\0made-up", 23);
		for (k = 0; k < G_N_ELEMENTS(refused); k++) {
			g_assert_false(axis_storage_add_root_mode(fx->t->storage, fx->volume_id, "Library copy", AXIS_MEDIA_BOOKS,
				"Library copy", refused[k], &made, &error));
			g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID);
			expect_in(error->message, "The folder holds metadata.db at its top: it is a Calibre library, which Axis "
				"only reads. Add it as \"A Calibre library that Axis only reads\"");
			g_clear_error(&error);
		}
		/* (Movies too: a folder of films is one Axis keeps.) */
		g_assert_false(axis_storage_add_root_mode(fx->t->storage, fx->volume_id, "Library copy", AXIS_MEDIA_MOVIES,
			"Library copy", AXIS_ROOT_MODE_KEEP, &made, &error));
		expect_in(error->message, "The folder holds metadata.db at its top");
		g_clear_error(&error);
		g_assert_true(axis_storage_add_root_mode(fx->t->storage, fx->volume_id, "Library copy", AXIS_MEDIA_BOOKS,
			"Library copy", AXIS_ROOT_MODE_CALIBRE, &made, &error));
		g_assert_no_error(error);
		g_assert_cmpint(made, >, 0);

		put_bytes(shelf_db, (const guint8 *)"SQLite format 3\0made-up", 23);
		g_assert_false(axis_storage_set_root_mode(fx->t->storage, fx->shelf, AXIS_ROOT_MODE_IMPORT, &error));
		expect_in(error->message, "The folder holds metadata.db at its top");
		g_clear_error(&error);
		g_assert_false(axis_storage_set_root_mode(fx->t->storage, fx->shelf, AXIS_ROOT_MODE_HANDOVER, &error));
		expect_in(error->message, "The folder holds metadata.db at its top");
		g_clear_error(&error);
		expect_q(fx, "keep", "SELECT mode FROM library_root WHERE id = %" G_GINT64_FORMAT, fx->shelf);
	}
}

/* ── 5.16, 5.17: Duplicates ─────────────────────────────────────── */

/* The rows of the duplicates, one line each: "group-number place path
 * by-work all-isbn". */
static gchar *
duplicates(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GString) out = g_string_new(NULL);
	const gchar *last = NULL;
	guint group = 0;
	guint i;

	g_assert_true(axis_books_duplicates_read(fx->books, &rows, &error));
	g_assert_no_error(error);
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		gboolean by_work = FALSE;
		gboolean all_isbn = FALSE;

		if (g_strcmp0(last, axis_db_result_get_text(rows, i, 0)) != 0)
			group++;
		last = axis_db_result_get_text(rows, i, 0);
		axis_db_result_get_boolean(rows, i, 12, &by_work);
		axis_db_result_get_boolean(rows, i, 13, &all_isbn);
		g_string_append_printf(out, "%u %s %s %d %d\n", group, axis_db_result_get_text(rows, i, 1),
			axis_db_result_get_text(rows, i, 4), by_work, all_isbn);
	}
	return g_string_free(g_steal_pointer(&out), FALSE);
}

/* 5.16: By ISBN.  Two files of a Books folder that Axis keeps that give
 * ISBNs of two editions of one work, and the work's book folder in the
 * Calibre library, are one group; a file of another work is not listed. */
static void
test_duplicates_by_isbn(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *text = opf("The Saltmere Ledger", "Ann Example", AXIS_TEST_BOOKS_PAPERBACK, 1);
	g_autofree gchar *got = NULL;

	put_book(fx, FILED, "The Saltmere Ledger", "Ann Example", AXIS_TEST_BOOKS_EBOOK, 'a');
	put_book(fx, "saltmere-paperback.epub", "The Saltmere Ledger", "Ann Example", AXIS_TEST_BOOKS_PAPERBACK, 'b');
	put_book(fx, "tidewater.epub", "Tidewater Almanac", "Cy Placeholder", NULL, 't');
	put_calibre_top(fx);
	put_calibre_book(fx, "Ann Example/The Saltmere Ledger (1)", text, "The Saltmere Ledger", "Ann Example", NULL);
	scan(fx);
	identify(fx);
	calibre(fx);
	got = duplicates(fx);
	g_assert_cmpstr(got, ==,
		"1 kept " FILED " 1 1\n"
		"1 kept saltmere-paperback.epub 1 1\n"
		"1 calibre Ann Example/The Saltmere Ledger (1) 1 1\n");
}

/* 5.17: By title and first author.  Files that no work fits are one group
 * when their titles without a subtitle and their first authors are the
 * same; another first author is not. */
static void
test_duplicates_by_title_author(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *got = NULL;

	put_book(fx, "Eve Placeholder/Lantern Hours/lantern.epub", "Lantern Hours: Stories", "Eve Placeholder", NULL,
		'e');
	put_book(fx, "lantern-2.epub", "Lantern Hours", "Eve Placeholder, Fay Example", NULL, 'f');
	put_book(fx, "lantern-other.epub", "Lantern Hours", "Gil Sample", NULL, 'g');
	scan(fx);
	identify(fx);
	expect_unit(fx, "lantern-2.epub", "review unknown - -");
	got = duplicates(fx);
	g_assert_cmpstr(got, ==,
		"1 kept Eve Placeholder/Lantern Hours/lantern.epub 0 0\n"
		"1 kept lantern-2.epub 0 0\n");
}

/* ── Review of stage 3: how titles and authors fit ──────────────── */

/* A title fits another folded whole, or when only one of them has a
 * subtitle; two different subtitles never fit.  A leading article on one
 * side only is no matter, nor is a trailing group that names a series, and
 * one author written "Last, First" is "First Last".  A note of the edition
 * is no matter on the file's side only, when its title as written fits no
 * work; one that marks a volume, a sample, an omnibus or a box set is
 * (add-books-module, tasks 15.15 and 15.25). */
static void
test_title_fits(void)
{
	static const gchar *const fit[][2] = {
		{ "Quiet Orchard", "The Quiet Orchard" },
		{ "The Quiet Orchard", "Quiet Orchard" },
		{ "A Quiet Orchard", "Quiet Orchard" },
		{ "An Ember Road", "the ember road" },
		{ "Lantern Hours: Stories", "Lantern Hours" },
		{ "Lantern Hours", "Lantern Hours: Stories" },
		{ "Ember Road: Book One", "Ember Road - Book One" },
		{ "The Ember Road: Book One", "Ember Road: Book One" },
		{ "The", "the" },
		/* A publisher's label is no subtitle. */
		{ "The Lanternwright: A Novel", "The Lanternwright" },
		{ "The Lanternwright: A Novel", "The Lanternwright: Embers" },
		{ "The Lanternwright", "The Lanternwright: a thriller" },
		/* A series tail is no part of the title. */
		{ "Grey (The Saltmere Cycle, Book 3)", "Grey" },
		{ "Grey (Saltmere Cycle #3) (The Lost Archive Chronicles)", "Grey" },
		{ "Grey [Saltmere 3]", "Grey" },
		{ "Grey", "Grey (Saltmere Bk 3)" },
		{ "Grey (Saltmere, #3)", "Grey" },
		{ "Grey (Saltmere Cycle, Book 3): Ashes", "Grey: Ashes" },
		/* A year alone is no part of the title. */
		{ "Grey (2019)", "Grey" },
		/* An article written last, and a position joined to its series. */
		{ "Quiet Orchard, The", "The Quiet Orchard" },
		{ "Grey (Saltmere3)", "Grey" }
	};
	static const gchar *const differ[][2] = {
		{ "The Lanternwright: Ashes", "The Lanternwright: Embers" },
		{ "Grey (Director's Cut)", "Grey" },
		/* A position alone tells one volume of a title from another. */
		{ "Grey (Part 2)", "Grey (Vol 1)" },
		{ "Grey (Part 1)", "Grey (Part 2)" },
		{ "Grey (Book 3)", "Grey" },
		{ "Grey (#2)", "Grey" },
		{ "Grey (No. 2)", "Grey" },
		{ "Grey (Book 3 of 5)", "Grey" },
		{ "Grey (19)", "Grey" },
		{ "Grey (Vol2)", "Grey" },
		{ "Grey (v2)", "Grey" },
		{ "Grey: Ashes (Saltmere Cycle, Book 3)", "Grey: Embers" },
		{ "Grey (Saltmere Cycle, Book 3)", "Silver" },
		{ "Ember Road: Book One", "Ember Road: Book Two" },
		{ "The Ember Road: Book One", "Ember Road: Book Two" },
		{ "Ember Road: Book One", "Ember Road: Book One: Notes" },
		{ "Ember Road", "Harbor of Echoes" },
		{ "The", "A" },
		{ "Quiet Orchard", "Quiet Orchards" },
		/* A note of the edition, as written, is part of the title. */
		{ "Grey (Movie Tie-in Edition)", "Grey" },
		{ "Grey", "Grey (Movie Tie-in Edition)" }
	};
	/* A file's title, as written or else without a note of its edition,
	 * and a provider's work, which is never cut. */
	static const gchar *const file_fit[][2] = {
		{ "The Lanternwright (with bonus short story The Copperfen Gate)", "The Lanternwright" },
		{ "The Lanternwright (with bonus short story The Copperfen Gate): A Novel", "The Lanternwright" },
		{ "The Lanternwright (Movie Tie-in Edition)", "The Lanternwright" },
		{ "The Lanternwright [Unabridged]", "The Lanternwright" },
		{ "The Lanternwright (Includes an Excerpt of Embers)", "The Lanternwright" },
		{ "The Lanternwright (10th Anniversary Edition) (Saltmere Cycle, Book 1)", "The Lanternwright" },
		{ "Grey (25th Anniversary Edition)", "Grey" },
		{ "Grey (2019 Edition)", "Grey" },
		{ "Grey (Complete & Uncut)", "Grey" },
		{ "Grey [html]", "Grey" },
		{ "Grey (Deluxe Edition): Ashes", "Grey: Ashes" },
		{ "Grey (Movie Tie-in Edition)", "Grey (Movie Tie-in Edition)" }
	};
	static const gchar *const file_differ[][2] = {
		/* A note on the work's side is part of its title. */
		{ "The Lanternwright", "The Lanternwright [Unabridged]" },
		{ "Grey", "Grey (Movie Tie-in Edition)" },
		/* A sample, an excerpt, a preview is another book than the whole. */
		{ "Grey (Sample)", "Grey" },
		{ "Grey (Excerpt)", "Grey" },
		{ "Grey (Free Preview)", "Grey" },
		/* A note with a mark of a volume or a number tells a volume. */
		{ "Grey (Deluxe Edition, Book Two)", "Grey" },
		{ "Grey (Illustrated, Part II)", "Grey" },
		{ "Grey (Unabridged, Volume Three)", "Grey" },
		{ "Grey (Deluxe Edition 2)", "Grey" },
		{ "Grey (Deluxe Edition, Part 2)", "Grey" },
		{ "Grey (with Notes) (Part 2)", "Grey" },
		/* "With" alone is no note of an edition. */
		{ "Grey (With Love)", "Grey" },
		/* An omnibus or a box set is another book. */
		{ "The Lanternwright (Omnibus Edition)", "The Lanternwright" },
		{ "The Lanternwright (Deluxe Box Set)", "The Lanternwright" },
		{ "Grey (Deluxe Edition): Ashes", "Grey: Embers" }
	};
	static const gchar *const bare[][2] = {
		{ "Grey (with bonus short story The Copperfen Gate)", "Grey" },
		{ "Grey (Movie Tie-in Edition)", "Grey" },
		{ "Grey (Deluxe Edition): Ashes", "Grey: Ashes" },
		{ "Grey (25th Anniversary Edition)", "Grey" },
		{ "Grey (Plus Bonus Content)", "Grey" },
		{ "Grey (Featuring a New Afterword)", "Grey" },
		{ "Grey", "Grey" },
		{ "Grey (Sample)", "Grey (Sample)" },
		{ "Grey (Deluxe Edition, Book Two)", "Grey (Deluxe Edition, Book Two)" },
		{ "Grey (Illustrated, Part II)", "Grey (Illustrated, Part II)" },
		{ "Grey (Unabridged, Volume Three)", "Grey (Unabridged, Volume Three)" },
		{ "Grey (Deluxe Edition 2)", "Grey (Deluxe Edition 2)" },
		{ "Grey (Deluxe Edition #2)", "Grey (Deluxe Edition #2)" },
		{ "Grey (Deluxe Edition No 2)", "Grey (Deluxe Edition No 2)" },
		{ "Grey (With Love)", "Grey (With Love)" },
		{ "Grey (Omnibus Edition)", "Grey (Omnibus Edition)" },
		{ "(Deluxe Edition)", "(Deluxe Edition)" }
	};
	static const gchar *const authors[][2] = {
		{ "Example, Ann", "Ann Example" },
		{ "Le Placeholder, Cy K.", "Cy K. Le Placeholder" },
		{ "Sample, D. E.", "D. E. Sample" },
		{ "Ann Example, Bo Sample", "Ann Example" },
		{ "Ann Example", "Ann Example" },
		{ "Example, Jr.", "Example" },
		{ "Ann Example;", "Ann Example" },
		{ "Example, Ann;", "Ann Example" },
		{ "; Ann Example, ", "Ann Example" },
		{ "Ann Example & Bo Sample", "Ann Example" },
		{ "Example, Ann; Sample, Bo", "Ann Example" },
		{ "Ann Example;Bo Sample", "Ann Example" }
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(fit); i++) {
		if (!axis_books_title_fits(fit[i][0], fit[i][1]))
			g_error("\"%s\" does not fit \"%s\"", fit[i][0], fit[i][1]);
	}
	for (i = 0; i < G_N_ELEMENTS(differ); i++) {
		if (axis_books_title_fits(differ[i][0], differ[i][1]))
			g_error("\"%s\" fits \"%s\"", differ[i][0], differ[i][1]);
	}
	for (i = 0; i < G_N_ELEMENTS(file_fit); i++) {
		g_autofree gchar *without = axis_books_bare_title(file_fit[i][0]);

		if (!axis_books_title_fits(file_fit[i][0], file_fit[i][1]) && !axis_books_title_fits(without, file_fit[i][1]))
			g_error("the file \"%s\" does not fit \"%s\"", file_fit[i][0], file_fit[i][1]);
	}
	for (i = 0; i < G_N_ELEMENTS(file_differ); i++) {
		g_autofree gchar *without = axis_books_bare_title(file_differ[i][0]);

		if (axis_books_title_fits(file_differ[i][0], file_differ[i][1]) ||
		    axis_books_title_fits(without, file_differ[i][1]))
			g_error("the file \"%s\" fits \"%s\"", file_differ[i][0], file_differ[i][1]);
	}
	for (i = 0; i < G_N_ELEMENTS(bare); i++) {
		g_autofree gchar *got = axis_books_bare_title(bare[i][0]);

		g_assert_cmpstr(got, ==, bare[i][1]);
	}
	for (i = 0; i < G_N_ELEMENTS(authors); i++) {
		g_autofree gchar *first = axis_books_first_author(authors[i][0]);

		g_assert_cmpstr(first, ==, authors[i][1]);
	}
	/* What Duplicates compares. */
	{
		g_autofree gchar *head = axis_books_title_key("The Quiet Orchard: Stories");
		g_autofree gchar *sub = axis_books_subtitle_key("The Quiet Orchard: Stories");
		g_autofree gchar *none = axis_books_subtitle_key("Quiet Orchard");
		g_autofree gchar *a = axis_books_author_key("Example, Ann");
		g_autofree gchar *b = axis_books_author_key("Ann Example");

		g_assert_cmpstr(head, ==, "quietorchard");
		g_assert_cmpstr(sub, ==, "stories");
		g_assert_null(none);
		g_assert_cmpstr(a, ==, b);
	}
	/* A title that starts with its author; one by another author keeps it. */
	{
		static const gchar *const cleaned[][3] = {
			{ "Example, Ann - The Lanternwright", "Ann Example", "The Lanternwright" },
			{ "Ann Example - The Lanternwright", "Ann Example", "The Lanternwright" },
			{ "Ann Example - The Lanternwright", "Example, Ann;", "The Lanternwright" },
			{ "Ann Example - The Lanternwright", "Bo Sample, Ann Example", "The Lanternwright" },
			{ "Ann Example - Notes", "Bo Sample", "Ann Example - Notes" },
			{ "Grey (Director's Cut)", "Ann Example", "Grey (Director's Cut)" },
			{ "Example, Ann - Grey (Saltmere Cycle #3)", "Ann Example", "Grey" },
			/* A label is left out of what the provider is asked for. */
			{ "The Lanternwright: A Novel", "Ann Example", "The Lanternwright" },
			{ "Grey: Ashes: a thriller (Saltmere Cycle #3)", "Ann Example", "Grey: Ashes" },
			{ "The Lanternwright: Embers", "Ann Example", "The Lanternwright: Embers" },
			{ "A Novel", "Ann Example", "A Novel" },
			/* A note of the edition stays: the title is first asked for as
			 * it is written (axis_books_bare_title() leaves it out). */
			{ "The Lanternwright (with bonus short story The Copperfen Gate): A Novel", "Example, Ann",
			  "The Lanternwright (with bonus short story The Copperfen Gate)" },
			{ "The Lanternwright (Movie Tie-in Edition)", "Ann Example", "The Lanternwright (Movie Tie-in Edition)" },
			{ "Grey (Saltmere Cycle, Book 3): A Novel", "Ann Example", "Grey" },
			{ "The Lanternwright (Omnibus Edition)", "Ann Example", "The Lanternwright (Omnibus Edition)" },
			{ "Grey (Part 2)", "Ann Example", "Grey (Part 2)" },
			{ "(Deluxe Edition)", "Ann Example", "(Deluxe Edition)" }
		};

		for (i = 0; i < G_N_ELEMENTS(cleaned); i++) {
			g_autofree gchar *got = axis_books_clean_title(cleaned[i][0], cleaned[i][1]);

			g_assert_cmpstr(got, ==, cleaned[i][2]);
		}
	}
	/* Hyphens in names are no matter, either way. */
	{
		g_autoptr(GPtrArray) families = g_ptr_array_new_with_free_func(g_free);
		g_autoptr(GPtrArray) seri = g_ptr_array_new_with_free_func(g_free);

		axis_books_add_family(families, "Bo Se-ri");
		axis_books_add_family(seri, "Bo Seri");
		g_assert_true(axis_books_names_family(families, "Bo Seri"));
		g_assert_true(axis_books_names_family(seri, "Bo Se-ri"));
		g_assert_true(axis_books_names_family(families, "Se-ri, Bo"));
		g_assert_true(axis_books_names_family(families, "Bo Se ri"));
		g_assert_false(axis_books_names_family(families, "Bo Sample"));
	}
}

/* What tells a file's own title from the series and the names around it
 * (add-books-module, tasks 16.1 to 16.4). */
static void
test_title_around(void)
{
	static const gchar *const ends[][2] = {
		{ "Saltmere 7 - Grey", "Grey" },
		{ "Ember - 01 - Mr.Grey", "The Mr Grey" },
		{ "Saltmere: Tides Trilogy: The Quiet Orchard", "Quiet Orchard" },
		{ "Saltmere: Tides Trilogy: The Quiet Orchard", "Tides Trilogy: The Quiet Orchard" }
	};
	static const gchar *const never[][2] = {
		{ "Grey", "Grey" },
		{ "Saltmere: Book Two", "Book Two" },
		{ "Saltmere: Part III", "Part III" },
		{ "Grey: A Novel", "A Novel" },
		{ "Saltmere Omnibus: Grey", "Grey" },
		{ "Saltmere Box Set - Grey", "Grey" },
		{ "Saltmere 7 - Grey", "Silver" },
		{ "Grey and the Quiet Orchard", "Quiet Orchard" }
	};
	static const gchar *const after[][2] = {
		{ "Saltmere 2 - Grey", "Grey" },
		{ "Ann Vale - 04 - Grey", "Grey" },
		{ "Saltmere Trilogy: Grey", "Grey" },
		{ "Saltmere - Grey", NULL },
		{ "Grey: Ashes", NULL },
		{ "Saltmere 2: A Novel", NULL },
		{ "Grey", NULL }
	};
	static const gchar *const names[][3] = {
		{ "List/008 Grey Harbor - Ann Example.epub", "Grey Harbor", "Ann Example" },
		{ "List/Ann Example - [SALTMERE 03] - Quiet Orchard, The.mobi", "The Quiet Orchard", "Ann Example" },
		{ "Ann Example - 1999 - Grey Harbor.epub", "Grey Harbor", "Ann Example" },
		{ "1912 - Ann Example.epub", "1912", NULL },
		{ "Grey Harbor.epub", "Grey Harbor", NULL },
		{ "Ann Example - Silver.epub", "Grey Harbor", NULL },
		{ "Ann Example - Bo Sample - Grey Harbor.epub", "Grey Harbor", NULL }
	};
	static const gchar *const swapped[][2] = {
		{ "Ann Example", "Ann Example" },
		{ "Example, Ann", "Ann Example" },
		{ "2004 - Ann Example", "Ann Example" },
		{ "Grey", NULL },
		{ "Saltmere 2 - Grey", NULL },
		{ "The Very Long Name of a Book", NULL }
	};
	static const gchar *const asked[][2] = {
		{ "D. E. F. Sample", "D.E.F. Sample" },
		{ "D.E. Sample", "D.E. Sample" },
		{ "Cy K. Placeholder", "Cy K. Placeholder" },
		{ "Ann Example", "Ann Example" }
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(ends); i++) {
		if (!axis_books_title_ends_with(ends[i][0], ends[i][1]))
			g_error("\"%s\" does not end with \"%s\"", ends[i][0], ends[i][1]);
	}
	for (i = 0; i < G_N_ELEMENTS(never); i++) {
		if (axis_books_title_ends_with(never[i][0], never[i][1]))
			g_error("\"%s\" ends with \"%s\"", never[i][0], never[i][1]);
	}
	for (i = 0; i < G_N_ELEMENTS(after); i++) {
		g_autofree gchar *got = axis_books_title_after_series(after[i][0]);

		g_assert_cmpstr(got, ==, after[i][1]);
	}
	for (i = 0; i < G_N_ELEMENTS(names); i++) {
		g_autofree gchar *got = axis_books_name_author(names[i][0], names[i][1]);

		g_assert_cmpstr(got, ==, names[i][2]);
	}
	for (i = 0; i < G_N_ELEMENTS(swapped); i++) {
		g_autofree gchar *got = axis_books_swapped_author(swapped[i][0]);

		g_assert_cmpstr(got, ==, swapped[i][1]);
	}
	for (i = 0; i < G_N_ELEMENTS(asked); i++) {
		g_autofree gchar *got = axis_books_query_author(asked[i][0]);

		g_assert_cmpstr(got, ==, asked[i][1]);
	}
	g_assert_true(axis_books_no_author(NULL));
	g_assert_true(axis_books_no_author("Unknown"));
	g_assert_true(axis_books_no_author("Various Authors"));
	g_assert_false(axis_books_no_author("Ann Example"));
}

/* A title that is a number is one title in digits and in words; one that
 * merely holds a number is not changed (add-books-module, task 19.8). */
static void
test_number_titles(void)
{
	/* The title, and the other way to write it. */
	static const gchar *const other[][2] = {
		{ "1931", "Nineteen Thirty-One" },
		{ "Nineteen Thirty-One", "1931" },
		{ "nineteen thirty one", "1931" },
		{ "Nineteen Hundred", "1900" },
		{ "1901", "Nineteen Hundred and One" },
		{ "Nineteen Oh One", "1901" },
		{ "Ten Sixty-Six", "1066" },
		{ "2021", "Twenty Twenty-One" },
		{ "Twenty Twenty-One", "2021" },
		{ "2001", "Two Thousand and One" },
		{ "Two Thousand and One", "2001" },
		{ "Two Thousand One", "2001" },
		{ "Three Hundred and Six", "306" },
		{ "306", "Three Hundred and Six" },
		{ "3006", "Three Thousand and Six" },
		{ "3412", "Three Thousand Four Hundred and Twelve" },
		{ "Forty-Two", "42" },
		{ "42", "Forty-Two" },
		{ "The Eleven", "11" },
		{ "Seven", "7" },
		{ "Ten Thousand", "10000" },
		{ "Nineteen Thirty-One: Ashes", "1931" },
		/* More than a number, or none that is plain. */
		{ "10000", NULL },
		{ "007", NULL },
		{ "Saltmere Two", NULL },
		{ "Two Harbors", NULL },
		{ "Nineteen Thirty-One and After", NULL },
		{ "1931 and After", NULL },
		{ "Nineteen Thirty-One Hours", NULL },
		{ "Thirty Eleven", NULL },
		{ "Hundred", NULL },
		{ "One and One", NULL },
		{ "3:10", NULL },
		{ "", NULL }
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(other); i++) {
		g_autofree gchar *got = axis_books_other_number(other[i][0]);

		if (g_strcmp0(got, other[i][1]) != 0)
			g_error("\"%s\" is \"%s\", not \"%s\"", other[i][0], got, other[i][1]);
	}
	for (i = 1; i < 10000; i++) {
		g_autofree gchar *digits = g_strdup_printf("%u", i);
		g_autofree gchar *words = axis_books_other_number(digits);
		g_autofree gchar *again = axis_books_other_number(words);

		if (g_strcmp0(again, digits) != 0)
			g_error("%s is \"%s\", which is %s", digits, words, again);
	}
	g_assert_true(axis_books_title_fits("1931", "Nineteen Thirty-One"));
	g_assert_true(axis_books_title_fits("Nineteen Thirty-One: A Novel", "1931"));
	g_assert_true(axis_books_title_fits("Nineteen Thirty-One: Ashes", "1931: Ashes"));
	g_assert_false(axis_books_title_fits("Nineteen Thirty-One: Ashes", "1931: Embers"));
	g_assert_false(axis_books_title_fits("1931", "Nineteen Thirty-Two"));
	g_assert_false(axis_books_title_fits("Saltmere 2", "Saltmere Two"));
	/* The key that is stored for Duplicates is as it was. */
	{
		g_autofree gchar *key = axis_books_title_key("Nineteen Thirty-One");

		g_assert_cmpstr(key, ==, "nineteenthirtyone");
	}
}

/* A slip of the pen, two books in one title, and a folder that is no
 * person's (add-books-module, tasks 19.5 to 19.7). */
static void
test_near_titles(void)
{
	static const gchar *const slips[][2] = {
		{ "Soulf of the Tide", "Soul of the Tide" },
		{ "The Soul of teh Tide", "Soul of the Tide" },
		{ "Soulf of the Tide", "Soul of the Tide: Embers" },
		{ "The Copperfin Gate", "The Copperfen Gate" },
		{ "Saltmere 2: Soulf of the Tide", "Saltmere 2: Soul of the Tide" }
	};
	static const gchar *const no_slips[][2] = {
		{ "Soul of the Tide", "Soul of the Tide" },
		{ "Soulfff of the Tide", "Soul of the Tide" },
		{ "Silvre", "Silver" },
		{ "Harbour", "Harbor" },
		{ "Saltmere 2", "Saltmere 3" },
		{ "Saltmere II", "Saltmere III" },
		{ "Saltmere Nine", "Saltmere Five" },
		{ "Saltmere: Book Two", "Saltmere: Book Ten" },
		{ "Saltmere: The Fifth", "Saltmere: The First" },
		{ "Lantern Hours: Ashes", "Lanterm Hours: Embers" },
		{ "Lantern Hours", "Lantern Hours Omnibus" }
	};
	static const gchar *const pairs[][2] = {
		{ "Grey and the Lantern", "Grey / The Lantern" },
		{ "Grey & Lantern Hours", "Grey/Lantern Hours" },
		{ "Salt and Grey and the Lantern", "Salt and Grey / Lantern" },
		{ "Grey + Silver", "Grey & Silver" }
	};
	static const gchar *const no_pairs[][2] = {
		{ "Grey and the Lantern", "Grey" },
		{ "Grey", "Grey / Lantern Hours" },
		{ "Grey and the Lantern", "Silver / The Lantern" },
		{ "Grey and the Lantern", "Grey / The Harbor" },
		{ "Grey and the Lantern", "Grey / The Lantern / Silver" },
		{ "Greyand the Lantern", "Grey / The Lantern" }
	};
	static const gchar *const no_persons[] = { "Top 100 Tales of the Sea", "Ebooks 2019", "Fantasy Pack", "Various",
		"Unknown Author", "Saltmere 1", "Sea Stories", "Kindle Library", "" };
	static const gchar *const persons[] = { "Ann Example", "Example, Ann", "Ann Example (1950-2019)", "Placeholder",
		"Ann Pack", "Edna Best", "D. E. F. Sample", "Ann Example & Bo Sample", "The Placeholder Brothers" };
	/* The path, and the author and the title of its folders. */
	static const gchar *const folders[][3] = {
		{ "Ann Example/Grey Harbor/x.epub", "Ann Example", "Grey Harbor" },
		{ "Ann Example - Grey Harbor/x.epub", "Ann Example", "Grey Harbor" },
		{ "Ann Example/Stand by Grey/x.epub", "Ann Example", "Stand by Grey" },
		{ "Top 100 Tales of the Sea/23. Grey Harbor by Ann Example/x.mobi", "Ann Example", "Grey Harbor" },
		{ "Fantasy Pack/Grey Harbor by Ann Example/x.mobi", "Ann Example", "Grey Harbor" },
		{ "Top 100 Tales of the Sea/Grey Harbor/x.epub", NULL, NULL },
		{ "Ebooks 2019/Grey Harbor/x.epub", NULL, NULL },
		{ "Fantasy Pack - Grey Harbor/x.epub", NULL, NULL },
		{ "Ann Example/x.epub", NULL, NULL },
		{ "Ann Example/Grey - A Tale/Grey - A Tale - Ann Example.epub", "Ann Example", "Grey: A Tale" },
		{ "Shelf/Ann Example - Grey/Ann Example - Grey.epub", "Ann Example", "Grey" },
		{ "x.epub", NULL, NULL }
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(slips); i++) {
		if (!axis_books_title_slip(slips[i][0], slips[i][1]) || !axis_books_title_slip(slips[i][1], slips[i][0]))
			g_error("\"%s\" is no slip of \"%s\"", slips[i][0], slips[i][1]);
	}
	for (i = 0; i < G_N_ELEMENTS(no_slips); i++) {
		if (axis_books_title_slip(no_slips[i][0], no_slips[i][1]))
			g_error("\"%s\" is a slip of \"%s\"", no_slips[i][0], no_slips[i][1]);
	}
	for (i = 0; i < G_N_ELEMENTS(pairs); i++) {
		if (!axis_books_title_pair(pairs[i][0], pairs[i][1]) || !axis_books_title_pair(pairs[i][1], pairs[i][0]))
			g_error("\"%s\" does not name the books of \"%s\"", pairs[i][0], pairs[i][1]);
	}
	for (i = 0; i < G_N_ELEMENTS(no_pairs); i++) {
		if (axis_books_title_pair(no_pairs[i][0], no_pairs[i][1]))
			g_error("\"%s\" names the books of \"%s\"", no_pairs[i][0], no_pairs[i][1]);
	}
	for (i = 0; i < G_N_ELEMENTS(no_persons); i++) {
		if (!axis_books_no_person(no_persons[i]))
			g_error("\"%s\" is a person", no_persons[i]);
	}
	for (i = 0; i < G_N_ELEMENTS(persons); i++) {
		if (axis_books_no_person(persons[i]))
			g_error("\"%s\" is no person", persons[i]);
	}
	for (i = 0; i < G_N_ELEMENTS(folders); i++) {
		g_autofree gchar *author = NULL;
		g_autofree gchar *title = NULL;

		axis_books_folder_names(folders[i][0], &author, &title);
		if (g_strcmp0(author, folders[i][1]) != 0 || g_strcmp0(title, folders[i][2]) != 0)
			g_error("the folders of \"%s\" name \"%s\" by \"%s\"", folders[i][0], title, author);
	}
}

/* What the name of a file says of its book (add-books-module, tasks 19.1
 * and 19.2): the author, the title, the series with its number, whether
 * nothing tells the author from the title, and whether the name may tell
 * another book than its title does. */
static void
test_read_name(void)
{
	static const struct
	{
		const gchar *name;
		const gchar *authors;
		const gchar *read;
	} names[] = {
		{ "Ann Example - [SALTMERE 06] - Grey Harbor (v5.0).mobi", NULL, "Grey Harbor|Ann Example|saltmere 6" },
		{ "[SALTMERE 06] - Grey Harbor.epub", NULL, "Grey Harbor||saltmere 6" },
		{ "Ann Example - [SALTMERE, THE 06] - Grey Harbor.epub", NULL, "Grey Harbor|Ann Example|saltmere 6" },
		{ "Example, Ann - [Saltmere 06] - Grey Harbor.epub", NULL, "Grey Harbor|Ann Example|saltmere 6" },
		{ "Ann Example - Saltmere 06 - Grey Harbor.epub", NULL, "Grey Harbor|Ann Example|saltmere 6" },
		{ "Saltmere 06 - Grey Harbor.epub", "Ann Example", "Grey Harbor||saltmere 6" },
		{ "Grey Harbor - [SALTMERE 06].epub", NULL, "Grey Harbor||saltmere 6" },
		{ "[SALTMERE 06] - Ann Example - Grey Harbor.epub", "Ann Example", "Grey Harbor|Ann Example|saltmere 6" },
		{ "Ann Example - Grey Harbor (Saltmere, Book 6).epub", "Ann Example", "Grey Harbor|Ann Example|saltmere 6" },
		{ "Ann Example - Grey Harbor (Saltmere 6).epub", "Ann Example", "Grey Harbor|Ann Example|saltmere 6" },
		{ "23. Grey Harbor by Ann Example.mobi", NULL, "Grey Harbor|Ann Example|" },
		{ "008 Grey Harbor by Ann Example.mobi", NULL, "Grey Harbor|Ann Example|" },
		{ "23 - Ann Example - Grey Harbor.epub", "Ann Example", "Grey Harbor|Ann Example|" },
		{ "Ann Example - 1999 - Grey Harbor.epub", NULL, "Grey Harbor|Ann Example|" },
		{ "Ann Example - Stories - 1999 - Grey Harbor.epub", NULL, "Grey Harbor|Ann Example|" },
		{ "Ann Example - Stories of 1999 - Grey Harbor.epub", NULL, "Stories of 1999 - Grey Harbor|Ann Example|" },
		/* As Axis names a book with a subtitle: the author, the one that the
		 * file names, is last. */
		{ "Grey Harbor - A Tale of Saltmere - Ann Example.epub", "Example, Ann",
		  "Grey Harbor: A Tale of Saltmere|Ann Example|" },
		{ "3001 - The Last Harbor - Ann Example.epub", "Ann Example", "3001: The Last Harbor|Ann Example|" },
		{ "Saltmere - The Grey Harbor #1 - Ann Example.epub", "Ann Example",
		  "Saltmere: The Grey Harbor #1|Ann Example|" },
		{ "Saltmere 06 - Grey Harbor - Ann Example.epub", "Ann Example", "Grey Harbor|Ann Example|saltmere 6" },
		/* A number is no author, even when the name gives none that the file
		 * names. */
		{ "3001 - Grey Harbor - Part One.epub", "Ann Example", "Grey Harbor - Part One||" },
		/* Which is the author: the file, a title's form or a name's tells. */
		{ "Ann Example - Grey Harbor.epub", NULL, "Grey Harbor|Ann Example||either" },
		{ "Ann Example - Grey Harbor.epub", "Example, Ann", "Grey Harbor|Ann Example|" },
		{ "Grey Harbor - Ann Example.epub", "Example, Ann", "Grey Harbor|Ann Example|" },
		{ "The Quiet Orchard - Ann Example.epub", NULL, "The Quiet Orchard|Ann Example|" },
		{ "Quiet Orchard, The - Ann Example.epub", NULL, "Quiet Orchard, The|Ann Example|" },
		{ "Grey Harbor - Example, Ann.epub", NULL, "Grey Harbor|Ann Example|" },
		{ "Ember 22 - Ann Example.epub", NULL, "Ember 22|Ann Example|" },
		{ "Ann Example - Ember 22.epub", NULL, "Ember 22|Ann Example|" },
		{ "Ann_Example_-_Grey_Harbor.epub", "Ann Example", "Grey Harbor|Ann Example|" },
		{ "Grey Harbor.epub", NULL, "Grey Harbor||" },
		{ "Unknown - Grey Harbor.epub", NULL, "Grey Harbor||" },
		/* A title that is a number. */
		{ "Ann Example - 1931.epub", NULL, "1931|Ann Example|" },
		{ "Ann Example - 1931 (retail).epub", NULL, "1931|Ann Example|" },
		{ "Ann Example - [SALTMERE 06] - 1931.epub", NULL, "1931|Ann Example|saltmere 6" },
		{ "1931 - Ann Example.epub", NULL, "1931|Ann Example|" },
		{ "1931 by Ann Example.epub", NULL, "1931|Ann Example|" },
		/* Endings in brackets that are no part of the title. */
		{ "Ann Example - Grey Harbor (2019) (retail) [html].epub", "Ann Example", "Grey Harbor|Ann Example|" },
		{ "Ann Example - Grey Harbor (Deluxe Edition).epub", "Ann Example", "Grey Harbor|Ann Example|" },
		{ "Ann Example - Grey Harbor (made by nobody).epub", "Ann Example", "Grey Harbor|Ann Example|" },
		/* Words that may tell another book. */
		{ "Ann Example - Grey Harbor (Part 2).epub", "Ann Example", "Grey Harbor|Ann Example||unsure" },
		{ "Ann Example - Grey Harbor (II).epub", "Ann Example", "Grey Harbor|Ann Example||unsure" },
		{ "Ann Example - Grey Harbor (v2).epub", "Ann Example", "Grey Harbor|Ann Example||unsure" },
		{ "Ann Example - Grey Harbor (Sample).epub", "Ann Example", "Grey Harbor|Ann Example||unsure" },
		{ "Ann Example - Grey Harbor (Graphic Novel).epub", "Ann Example", "Grey Harbor|Ann Example||unsure" },
		{ "Ann Example - Grey Harbor (Study Notes).epub", "Ann Example", "Grey Harbor|Ann Example||unsure" },
		{ "Ann Example - Grey Harbor (Saltmere 1-3).epub", "Ann Example", "Grey Harbor|Ann Example||unsure" },
		{ "[SALTMERE 01-03] - Grey Harbor.epub", NULL, "Grey Harbor|||unsure" },
		{ "Ann Example - Grey Harbor 1931.epub", "Ann Example", "Grey Harbor|Ann Example||unsure" },
		{ "Ann Example - Saltmere (Complete Series).epub", "Ann Example", "Saltmere|Ann Example||unsure" },
		{ "Ann Example - Saltmere (Trilogy).epub", "Ann Example", "Saltmere|Ann Example||unsure" },
		/* Words of the title stay in it. */
		{ "Ann Example - Grey Harbor (Omnibus).epub", "Ann Example", "Grey Harbor (Omnibus)|Ann Example|" },
		{ "Ann Example - Saltmere Omnibus.epub", "Ann Example", "Saltmere Omnibus|Ann Example|" }
	};
	AxisBooksNamed named;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(names); i++) {
		g_autofree gchar *path = g_strconcat("List/", names[i].name, NULL);
		g_autofree gchar *read = NULL;
		g_autofree gchar *series = NULL;

		if (!axis_books_read_name(path, names[i].authors, &named))
			g_error("\"%s\" gives no title", names[i].name);
		series = named.series != NULL ? g_strdup_printf("%s %u", named.series, named.number) : g_strdup("");
		read = g_strdup_printf("%s|%s|%s%s%s", named.title, named.author != NULL ? named.author : "", series,
			named.either_order ? "|either" : "", named.sure ? "" : "|unsure");
		if (strcmp(read, names[i].read) != 0)
			g_error("\"%s\" is read as \"%s\", not \"%s\"", names[i].name, read, names[i].read);
		axis_books_named_clear(&named);
	}
	g_assert_false(axis_books_read_name(NULL, NULL, &named));
	axis_books_named_clear(&named);
	g_assert_true(axis_books_path_names_book("Ann Example - Grey Harbor.epub", NULL));
	g_assert_true(axis_books_path_names_book("Grey Harbor.epub", "Ann Example"));
	g_assert_true(axis_books_path_names_book("Ann Example/Grey Harbor/x.epub", NULL));
	g_assert_false(axis_books_path_names_book("Grey Harbor.epub", "Unknown"));
	g_assert_false(axis_books_path_names_book("Fantasy Pack/Grey Harbor/x.epub", NULL));
}

/* (Attack on Books, part A, finding 7.)  Each "and" of one title is tried
 * with each of the other's: two made-up titles of a thousand bytes that are
 * all "and" are never read as two books, and take no time. */
static void
test_pair_bounded(void)
{
	GString *a = g_string_new(NULL);
	g_autofree gchar *b = NULL;
	gint64 began;

	while (a->len < 1000)
		g_string_append(a, "a and ");
	b = g_strconcat(a->str, "b", NULL);
	began = g_get_monotonic_time();
	g_assert_false(axis_books_title_pair(a->str, b));
	g_assert_false(axis_books_title_pair(b, a->str));
	g_assert_cmpint(g_get_monotonic_time() - began, <, G_USEC_PER_SEC / 5);
	/* (A pair within the bound still is one.) */
	g_assert_true(axis_books_title_pair("Grey and the Lantern", "Grey / The Lantern"));
	g_string_free(a, TRUE);
}

/* The processor's time that this thread has used, in microseconds: a pause
 * of the machine is none of it. */
static gint64
thread_time(void)
{
	struct timespec now;

	g_assert_cmpint(clock_gettime(CLOCK_THREAD_CPUTIME_ID, &now), ==, 0);
	return (gint64)now.tv_sec * G_USEC_PER_SEC + now.tv_nsec / 1000;
}

/* (Found by fuzz-books-copy.)  Every "/" of a title may part two books: two
 * made-up titles within the bound that are nearly all "/" are compared in no
 * time (it took seconds while the halves were read anew for each two places).
 * And what a title of nearly nothing but separators names is still found. */
static void
test_separators_bounded(void)
{
	g_autofree gchar *slashes = g_strnfill(380, '/');
	g_autofree gchar *colons = g_strnfill(900, ':');
	g_autofree gchar *a = g_strconcat("The Grey", slashes, "mn", NULL);
	g_autofree gchar *b = g_strconcat("The Lantern", slashes, "mn", NULL);
	g_autofree gchar *c = g_strconcat("Saltmere", colons, "Grey", NULL);
	g_autofree gchar *after = NULL;
	gint64 began = thread_time();

	g_assert_false(axis_books_title_pair(a, b));
	g_assert_false(axis_books_title_pair(b, a));
	g_assert_cmpint(thread_time() - began, <, G_USEC_PER_SEC);
	g_assert_false(axis_books_title_ends_with(c, "Lantern"));
	after = axis_books_title_after_series(c);
	g_assert_null(after);
	g_assert_true(axis_books_title_ends_with(c, "Grey"));
	g_assert_true(axis_books_title_pair("Grey///Lantern", "Grey and Lantern"));
}

/* (Attack on Books, part A, findings 1 and 2; design.md section 7, "Which
 * second copy goes by itself".)  The rule of a second copy, which is stricter
 * than the match: the table of the guide's page and of the design. */
static void
test_copy_of(void)
{
	static const struct
	{
		const gchar   *copy_title;
		const gchar   *copy_authors;
		const gchar   *copy_language;
		const gchar   *own_title;
		const gchar   *own_language;
		const gchar   *title;	/* the book's record */
		const gchar   *subtitle;
		AxisBooksCopy  is;
	} cases[] = {
		/* What goes by itself. */
		{ "The Saltmere Ledger", "Ann Example", "en", "The Saltmere Ledger", "en", "The Saltmere Ledger", NULL,
		  AXIS_BOOKS_COPY_YES },
		{ "Saltmere Ledger", "Ann Example", "en", "The Saltmere Ledger", "en", "The Saltmere Ledger", NULL,
		  AXIS_BOOKS_COPY_YES },
		{ "Saltmere Ledger, The", "Example, Ann", NULL, "The Saltmere Ledger", "en", "The Saltmere Ledger", NULL,
		  AXIS_BOOKS_COPY_YES },
		{ "The Saltmere Ledger: A Novel", "Ann Example", "en-GB", "The Saltmere Ledger", "eng", "The Saltmere Ledger",
		  NULL, AXIS_BOOKS_COPY_YES },
		{ "THE SALTMERE LEDGER", "Ann Example", "und", "The Saltmere Ledger", "en", "The Saltmere Ledger", NULL,
		  AXIS_BOOKS_COPY_YES },
		{ "The Saltmere Ledger", "Ann Example", "en", "The Saltmere Ledger", "en", "The Saltmere Ledger",
		  "An Account of the Harbour", AXIS_BOOKS_COPY_YES },
		{ "The Saltmere Ledger: An Account of the Harbour", "Ann Example", "en", "The Saltmere Ledger", "en",
		  "The Saltmere Ledger", "An Account of the Harbour", AXIS_BOOKS_COPY_YES },
		{ "The Saltmere Ledger: Book Two", "Ann Example", "en", "The Saltmere Ledger: Book Two", "en",
		  "The Saltmere Ledger", NULL, AXIS_BOOKS_COPY_YES },
		{ "A Quiet Orchard", "Ann Example; Bo Sample", "en", "A Quiet Orchard", "en", "A Quiet Orchard", NULL,
		  AXIS_BOOKS_COPY_YES },
		{ "Caf\xc3\xa9 Saltmere", "Ann Example", "fr", "Cafe Saltmere", "fr", "Caf\xc3\xa9 Saltmere", NULL,
		  AXIS_BOOKS_COPY_YES },
		/* What waits. */
		{ NULL, "Ann Example", "en", "The Saltmere Ledger", "en", "The Saltmere Ledger", NULL,
		  AXIS_BOOKS_COPY_SAYS_NOTHING },
		{ "Unknown", "Ann Example", "en", "The Saltmere Ledger", "en", "The Saltmere Ledger", NULL,
		  AXIS_BOOKS_COPY_SAYS_NOTHING },
		{ "The Saltmere Ledger", "Unknown", "en", "The Saltmere Ledger", "en", "The Saltmere Ledger", NULL,
		  AXIS_BOOKS_COPY_SAYS_NOTHING },
		{ "The Saltmere Ledger", NULL, "en", "The Saltmere Ledger", "en", "The Saltmere Ledger", NULL,
		  AXIS_BOOKS_COPY_SAYS_NOTHING },
		{ "The Saltmere Ledger", "Cy Placeholder", "en", "The Saltmere Ledger", "en", "The Saltmere Ledger", NULL,
		  AXIS_BOOKS_COPY_AUTHOR },
		{ "The Saltmere Ledger", "Ann Example", "en", NULL, "en", "The Saltmere Ledger", NULL,
		  AXIS_BOOKS_COPY_OWN_SILENT },
		{ "The Saltmere Ledger: Embers", "Ann Example", "en", "The Saltmere Ledger", "en", "The Saltmere Ledger", NULL,
		  AXIS_BOOKS_COPY_TITLE },
		{ "The Saltmere Ledger: Book Two", "Ann Example", "en", "The Saltmere Ledger", "en", "The Saltmere Ledger",
		  NULL, AXIS_BOOKS_COPY_TITLE },
		{ "The Saltmere Ledger", "Ann Example", "en", "The Saltmere Ledger: Book Two", "en", "The Saltmere Ledger",
		  NULL, AXIS_BOOKS_COPY_TITLE },
		{ "The Saltmere Ledger (The Saltmere Ledger #2)", "Ann Example", "en", "The Saltmere Ledger", "en",
		  "The Saltmere Ledger", NULL, AXIS_BOOKS_COPY_TITLE },
		{ "The Saltmere Ledger (Saltmere Series Part 2 of 2)", "Ann Example", "en", "The Saltmere Ledger", "en",
		  "The Saltmere Ledger", NULL, AXIS_BOOKS_COPY_TITLE },
		{ "The Saltmere Ledger 2", "Ann Example", "en", "The Saltmere Ledger", "en", "The Saltmere Ledger", NULL,
		  AXIS_BOOKS_COPY_TITLE },
		{ "The Saltmere Ledger II", "Ann Example", "en", "The Saltmere Ledger", "en", "The Saltmere Ledger", NULL,
		  AXIS_BOOKS_COPY_TITLE },
		{ "The Saltmere Ledger 1-2", "Ann Example", "en", "The Saltmere Ledger 12", "en", "The Saltmere Ledger", NULL,
		  AXIS_BOOKS_COPY_TITLE },
		{ "The Saltmere Ledger (Sample)", "Ann Example", "en", "The Saltmere Ledger", "en", "The Saltmere Ledger",
		  NULL, AXIS_BOOKS_COPY_TITLE },
		{ "The Saltmere Ledger: The Graphic Novel", "Ann Example", "en", "The Saltmere Ledger", "en",
		  "The Saltmere Ledger", NULL, AXIS_BOOKS_COPY_TITLE },
		{ "The Saltmere Ledger: Embers", "Ann Example", "en", "The Saltmere Ledger", "en", "The Saltmere Ledger",
		  "Embers", AXIS_BOOKS_COPY_YES },
		{ "The Saltmere Ledger: Embers", "Ann Example", "en", "The Saltmere Ledger: Ashes", "en",
		  "The Saltmere Ledger", "Embers", AXIS_BOOKS_COPY_TITLE },
		{ "C++ Ledger", "Ann Example", "en", "C Ledger", "en", "C Ledger", NULL, AXIS_BOOKS_COPY_TITLE },
		/* (Found by fuzz-books-copy: a label is the label word for word.) */
		{ "The Saltmere Ledger: A Nove\xef\xbf\xbdl", "Ann Example", "en", "The Saltmere Ledger", "en",
		  "The Saltmere Ledger", NULL, AXIS_BOOKS_COPY_TITLE },
		{ "The Saltmere Ledger", "Ann Example", "fr", "The Saltmere Ledger", "en", "The Saltmere Ledger", NULL,
		  AXIS_BOOKS_COPY_LANGUAGE },
		{ "The Saltmere Ledger", "Ann Example", "French", "The Saltmere Ledger", "eng", "The Saltmere Ledger", NULL,
		  AXIS_BOOKS_COPY_LANGUAGE },
		{ "The Saltmere Ledger", "Ann Example", "gsw", "The Saltmere Ledger", "de", "The Saltmere Ledger", NULL,
		  AXIS_BOOKS_COPY_LANGUAGE },
	};
	g_autoptr(GPtrArray) families = g_ptr_array_new_with_free_func(g_free);
	guint i;

	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		AxisBooksCopySaid copy = { cases[i].copy_title, cases[i].copy_authors, cases[i].copy_language };
		AxisBooksCopySaid own = { cases[i].own_title, "Ann Example", cases[i].own_language };
		AxisBooksCopy is;

		g_ptr_array_set_size(families, 0);
		axis_books_add_family(families, "Ann Example");
		if (strstr(cases[i].title, "Orchard") != NULL)
			axis_books_add_family(families, "Bo Sample");
		is = axis_books_copy_of(&copy, &own, cases[i].title, cases[i].subtitle, families);
		if (is != cases[i].is)
			g_error("\"%s\" by %s (%s) beside \"%s\" (%s): %d, not %d", cases[i].copy_title, cases[i].copy_authors,
				cases[i].copy_language, cases[i].own_title, cases[i].own_language, is, cases[i].is);
	}
	/* The length: counted the same way, a quarter more waits. */
	g_assert_false(axis_books_copy_longer(AXIS_BOOK_FORMAT_EPUB, 120, AXIS_BOOK_FORMAT_EPUB, 100));
	g_assert_false(axis_books_copy_longer(AXIS_BOOK_FORMAT_EPUB, 125, AXIS_BOOK_FORMAT_KEPUB, 100));
	g_assert_true(axis_books_copy_longer(AXIS_BOOK_FORMAT_EPUB, 126, AXIS_BOOK_FORMAT_EPUB, 100));
	g_assert_true(axis_books_copy_longer(AXIS_BOOK_FORMAT_AZW3, 300, AXIS_BOOK_FORMAT_MOBI, 30));
	g_assert_false(axis_books_copy_longer(AXIS_BOOK_FORMAT_MOBI, 300, AXIS_BOOK_FORMAT_EPUB, 30));
	g_assert_false(axis_books_copy_longer(AXIS_BOOK_FORMAT_EPUB, 300, AXIS_BOOK_FORMAT_EPUB, 0));
	g_assert_false(axis_books_copy_longer(AXIS_BOOK_FORMAT_EPUB, 0, AXIS_BOOK_FORMAT_EPUB, 30));
	g_assert_false(axis_books_copy_longer(AXIS_BOOK_FORMAT_PDF, 300, AXIS_BOOK_FORMAT_PDF, 30));
	/* A file's own name that says it is something else than its folder's
	 * book. */
	g_assert_true(axis_books_name_tells_other("Ann Example/The Saltmere Ledger/maps.pdf", "The Saltmere Ledger"));
	g_assert_true(axis_books_name_tells_other("Ann Example/The Saltmere Ledger/Map of Saltmere.pdf",
		"The Saltmere Ledger"));
	g_assert_true(axis_books_name_tells_other("Ann Example/The Saltmere Ledger/errata.pdf", "The Saltmere Ledger"));
	g_assert_true(axis_books_name_tells_other("Ann Example/The Saltmere Ledger/Ann Example - The Saltmere Ledger "
		"(Teacher's Guide).pdf", "The Saltmere Ledger"));
	g_assert_true(axis_books_name_tells_other("x/interview with the author.pdf", NULL));
	g_assert_false(axis_books_name_tells_other("Ann Example/The Map of Salt/The Map of Salt.pdf", "The Map of Salt"));
	g_assert_false(axis_books_name_tells_other("Ann Example/The Saltmere Ledger/The Saltmere Ledger.pdf",
		"The Saltmere Ledger"));
	g_assert_false(axis_books_name_tells_other("Ann Example/The Saltmere Ledger/Mapping Saltmere.pdf",
		"The Saltmere Ledger"));
	g_assert_false(axis_books_name_tells_other("Ann Example/The Saltmere Ledger/part 2.pdf", "The Saltmere Ledger"));
}

/* A text shorter than its bound is itself, and nothing after its end is
 * read (each in a block of its own, for the sanitizer). */
static void
test_cut_text(void)
{
	static const gchar *const cut[][2] = {
		{ "", "" },
		{ "grey", "grey" },
		{ "greys", "greys" },
		{ "greyer", "greye" },
		{ "\303\251\303\251\303\251\303\251\303\251\303\251", "\303\251\303\251\303\251\303\251\303\251" }
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(cut); i++) {
		g_autofree gchar *text = g_strdup(cut[i][0]);
		g_autofree gchar *got = axis_books_cut_text(text, 5);
		g_autofree gchar *whole = axis_books_cut_text(text, 1000);

		g_assert_cmpstr(got, ==, cut[i][1]);
		g_assert_cmpstr(whole, ==, cut[i][0]);
	}
	g_assert_null(axis_books_cut_text(NULL, 5));
}

/* From the import folder's first run on a real library: a file whose title
 * lacks the work's leading article, by an author written "Last, First", is
 * the work. */
static void
test_article_and_last_first(Fixture *fx, gconstpointer data)
{
	const gchar *rel = "Ann Example/Saltmere Ledger/saltmere.epub";

	put_book(fx, rel, "Saltmere Ledger", "Example, Ann", NULL, 'r');
	scan(fx);
	identify(fx);
	expect_unit(fx, rel, "linked sure The Saltmere Ledger auto");
}

/* A file whose lookup the provider does not answer waits with its own
 * back-off, and the run goes on with the others: the newest file does not
 * stop every run. */
static void
test_provider_silent(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisIdentifyReport report;

	put_book(fx, "tidewater.epub", "Tidewater Almanac", "Cy Placeholder", NULL, 't');
	scan(fx);
	g_usleep(20000);
	put_book(fx, "silent.epub", "Silent Tides", "Cy Placeholder", NULL, 's');
	scan(fx);
	g_assert_true(axis_identify_run_root(fx->identify, fx->shelf, NULL, &report, &error));
	g_assert_no_error(error);
	g_assert_false(report.provider_down);
	expect_unit(fx, "silent.epub", "waiting unknown - -");
	expect_unit(fx, "tidewater.epub", "linked sure Tidewater Almanac auto");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM library_identity WHERE rel_path = 'silent.epub'"
		" AND retry_at > now() AND tries = 1"), ==, 1);
	/* Not before its time: the next run leaves it. */
	g_assert_true(axis_identify_run_root(fx->identify, fx->shelf, NULL, &report, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(report.examined, ==, 0);
	expect_unit(fx, "silent.epub", "waiting unknown - -");
}

/* Duplicates: two books of a series ("Book One", "Book Two") are not one,
 * and neither is joined by the series' title alone; a leading article and
 * "Last, First" are no matter. */
static void
test_duplicates_siblings(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *got = NULL;

	put_book(fx, "Hal Example/Ember Road/ember-1.epub", "Ember Road: Book One", "Hal Example", NULL, '1');
	put_book(fx, "ember-2.epub", "Ember Road: Book Two", "Hal Example", NULL, '2');
	put_book(fx, "ember.epub", "Ember Road", "Hal Example", NULL, '3');
	put_book(fx, "orchard.epub", "The Quiet Orchard", "Ivy Placeholder", NULL, '4');
	put_book(fx, "orchard-2.epub", "Quiet Orchard", "Placeholder, Ivy", NULL, '5');
	scan(fx);
	identify(fx);
	got = duplicates(fx);
	g_assert_cmpstr(got, ==,
		"1 kept orchard-2.epub 0 0\n"
		"1 kept orchard.epub 0 0\n");
}

/* A read that did not see the whole library removes nothing: an author
 * folder that does not open, a library that lists no book folder while
 * Axis knew some, and a top folder cut at 10,000 entries; each says why. */
static void
test_calibre_read_incomplete(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisBookFacts) facts = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *ann = opf("The Saltmere Ledger", "Ann Example", AXIS_TEST_BOOKS_PAPERBACK, 1);
	g_autofree gchar *ann_dir = g_build_filename(fx->disk2, "Ann Example", NULL);
	g_autofree gchar *cy_dir = g_build_filename(fx->disk2, "Cy Placeholder", NULL);
	gint64 book;
	guint i;

	put_calibre_top(fx);
	put_calibre_book(fx, "Ann Example/The Saltmere Ledger (1)", ann, "The Saltmere Ledger", "Ann Example", NULL);
	put_calibre_book(fx, "Cy Placeholder/Tidewater Almanac (2)", NULL, "Tidewater Almanac", "Cy Placeholder", NULL);
	book = add_saltmere(fx);
	calibre(fx);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_calibre_book"), ==, 2);
	expect_q(fx, "", "SELECT coalesce(problem, '') FROM book_calibre_library");

	/* An author folder that does not open. */
	if (geteuid() != 0) {
		g_assert_cmpint(g_chmod(cy_dir, 0), ==, 0);
		calibre_again(fx);
		g_assert_cmpint(g_chmod(cy_dir, 0755), ==, 0);
		g_assert_cmpuint(fx->report.gone, ==, 0);
		g_assert_cmpint(n(fx, "SELECT count(*) FROM book_calibre_book"), ==, 2);
		expect_q(fx, "The last read did not finish: Axis could not read 1 folder of the library, the folder Cy "
			"Placeholder (Permission denied). It removed no book folder from the list, and reads the library again in "
			"an hour. true", "SELECT problem || ' ' || (retry_at > now()) FROM book_calibre_library");
	}

	/* A library that lists no book folder: a disk not ready, not an empty
	 * library.  The book stays In library. */
	for (i = 0; i < 2; i++) {
		g_autofree gchar *argv = g_strdup_printf("rm -rf '%s'", i == 0 ? ann_dir : cy_dir);

		g_assert_cmpint(system(argv), ==, 0);
	}
	calibre_again(fx);
	g_assert_cmpuint(fx->report.gone, ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_calibre_book"), ==, 2);
	expect_q(fx, "The last read did not finish: the library listed no book folder, though Axis knew 2 of them. It "
		"removed none of them from the list, and reads the library again in an hour.",
		"SELECT problem FROM book_calibre_library");
	g_assert_true(axis_books_get(fx->books, book, &facts, &error));
	g_assert_no_error(error);
	g_assert_cmpint(axis_book_derive(facts, NULL), ==, AXIS_BOOK_IN_LIBRARY);

	/* A top folder of more than 10,000 entries: cut, said, nothing
	 * removed. */
	put_calibre_book(fx, "Ann Example/The Saltmere Ledger (1)", ann, "The Saltmere Ledger", "Ann Example", NULL);
	for (i = 0; i <= AXIS_BOOKS_CALIBRE_MAX_ENTRIES; i++) {
		g_autofree gchar *name = g_strdup_printf("%s/made-up-%05u.txt", fx->disk2, i);
		gint fd = open(name, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);

		g_assert_cmpint(fd, >=, 0);
		close(fd);
	}
	calibre_again(fx);
	g_assert_cmpuint(fx->report.gone, ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_calibre_book"), ==, 2);
	expect_q(fx, "The last read was cut: the library's top folder holds more than 10,000 entries, and Axis read 10,000 "
		"of them. It removed no book folder from the list.|Read 2 book folders; the read was cut, so none was removed "
		"from the list.", "SELECT problem || '|' || read_text FROM book_calibre_library");
}

/* A book folder whose files change keeps its match until it is matched
 * again: with the provider not answering, the book stays In library and is
 * not searched for. */
static void
test_calibre_match_kept(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisBookFacts) facts = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *first = opf("The Saltmere Ledger", "Ann Example", NULL, 1);
	g_autofree gchar *edited = opf("Saltmere Ledger", "Ann Example", NULL, 1);
	g_autofree gchar *path = g_build_filename(fx->disk2, "Ann Example", "The Saltmere Ledger (1)", "metadata.opf",
		NULL);
	gint64 book;

	put_calibre_top(fx);
	put_calibre_book(fx, "Ann Example/The Saltmere Ledger (1)", first, "The Saltmere Ledger", "Ann Example", NULL);
	book = add_saltmere(fx);
	calibre(fx);
	expect_q(fx, "matched title false", "SELECT match_state || ' ' || matched_how || ' ' || rematch FROM book_calibre_book");

	axis_test_plex_set_handler(fx->ol->api, unavailable, NULL);
	g_usleep(10000);
	put_bytes(path, (const guint8 *)edited, strlen(edited));
	calibre_again(fx);
	g_assert_cmpuint(fx->report.read, ==, 1);
	expect_q(fx, "matched title true The Saltmere Ledger Saltmere Ledger", "SELECT c.match_state || ' ' || c.matched_how"
		" || ' ' || c.rematch || ' ' || t.title || ' ' || c.said_title FROM book_calibre_book c"
		" JOIN meta_title t ON t.id = c.title_id");
	g_assert_true(axis_books_get(fx->books, book, &facts, &error));
	g_assert_no_error(error);
	g_assert_cmpint(axis_book_derive(facts, NULL), ==, AXIS_BOOK_IN_LIBRARY);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book b WHERE " AXIS_BOOKS_IN_CALIBRE_SQL("b")), ==, 1);

	/* The provider back, its time come: matched again by what it says now. */
	axis_test_plex_set_handler(fx->ol->api, handle, NULL);
	g_free(q(fx, "UPDATE book_calibre_book SET retry_at = now() - interval '1 second' RETURNING id"));
	calibre(fx);
	expect_q(fx, "matched title false", "SELECT match_state || ' ' || matched_how || ' ' || rematch FROM book_calibre_book");
}

/* What Axis did not match is matched again on Read now and when a book is
 * added; a person's Choose the book matches it, and stands. */
static void
test_calibre_choose(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisBookFacts) facts = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *harbor = opf("Harbor of Echoes", "Dee Sample", NULL, 8);
	g_autofree gchar *stranger = opf("The Saltmere Ledger", "Zed Nobody", NULL, 9);
	g_autofree gchar *grown = g_build_filename(fx->disk2, "Zed Nobody", "The Saltmere Ledger (9)", "extra.epub", NULL);
	gint64 row;
	gint64 book;

	put_calibre_top(fx);
	put_calibre_book(fx, "Dee Sample/Harbor of Echoes (8)", harbor, NULL, NULL, NULL);
	put_calibre_book(fx, "Zed Nobody/The Saltmere Ledger (9)", stranger, NULL, NULL, NULL);
	calibre(fx);
	expect_q(fx, "Dee Sample/Harbor of Echoes (8) unsure|Zed Nobody/The Saltmere Ledger (9) none",
		"SELECT string_agg(path || ' ' || match_state, '|' ORDER BY path) FROM book_calibre_book");

	/* Read now: matched again. */
	g_free(q(fx, "UPDATE book_calibre_book SET match_text = 'made-up marker' RETURNING id"));
	calibre_again(fx);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_calibre_book WHERE match_text = 'made-up marker'"), ==, 0);
	expect_q(fx, "unsure|none", "SELECT string_agg(match_state, '|' ORDER BY path) FROM book_calibre_book");

	/* A book added: the book folder of its title is matched again, the
	 * other is not. */
	g_free(q(fx, "UPDATE book_calibre_book SET match_text = 'made-up marker' RETURNING id"));
	book = add_saltmere(fx);
	expect_q(fx, "unsure|pending", "SELECT string_agg(match_state, '|' ORDER BY path) FROM book_calibre_book");
	calibre(fx);
	expect_q(fx, "made-up marker|No book that the provider knows fits what it says.",
		"SELECT string_agg(match_text, '|' ORDER BY path) FROM book_calibre_book");
	g_assert_true(axis_books_get(fx->books, book, &facts, &error));
	g_assert_cmpint(axis_book_derive(facts, NULL), ==, AXIS_BOOK_WANTED);
	g_clear_pointer(&facts, axis_book_facts_free);

	/* Choose the book: the folder is the work, the book In library, its
	 * history says how. */
	row = n(fx, "SELECT id FROM book_calibre_book WHERE path LIKE 'Zed Nobody/%'");
	g_assert_true(axis_books_calibre_choose(fx->books, row, work_of(fx, AXIS_TEST_BOOKS_WORK), "alice", &error));
	g_assert_no_error(error);
	expect_q(fx, "matched person false Chosen by alice.", "SELECT match_state || ' ' || matched_how || ' ' || rematch ||"
		" ' ' || match_text FROM book_calibre_book WHERE id = %" G_GINT64_FORMAT, row);
	g_assert_true(axis_books_get(fx->books, book, &facts, &error));
	g_assert_cmpint(axis_book_derive(facts, NULL), ==, AXIS_BOOK_IN_LIBRARY);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_event WHERE kind = 'in_calibre' AND text LIKE"
		" 'Found in the Calibre library Calibre Library, at Zed Nobody/The Saltmere Ledger (9), as a person chose:%'"),
		==, 1);
	/* Chosen already: refused; no such work: refused. */
	g_assert_false(axis_books_calibre_choose(fx->books, row, work_of(fx, AXIS_TEST_BOOKS_WORK), "alice", &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND);
	g_clear_error(&error);
	g_assert_false(axis_books_calibre_choose(fx->books, n(fx, "SELECT id FROM book_calibre_book WHERE path LIKE"
		" 'Dee Sample/%'"), 999999999, "alice", &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND);
	g_clear_error(&error);
	/* Its files change: the person's word stands. */
	put_bytes(grown, (const guint8 *)"made-up", 7);
	calibre_again(fx);
	expect_q(fx, "matched person false", "SELECT match_state || ' ' || matched_how || ' ' || rematch FROM book_calibre_book"
		" WHERE id = %" G_GINT64_FORMAT, row);
}

/* A hand-over is confirmed only by a book folder that appeared or gained a
 * book file since it was handed over: a metadata edit of an older copy of
 * the work confirms nothing. */
static void
test_handover_older_copy(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *older = opf("The Saltmere Ledger", "Ann Example", AXIS_TEST_BOOKS_PAPERBACK, 1);
	g_autofree gchar *edited = opf("The Saltmere Ledger", "Ann Example", AXIS_TEST_BOOKS_EBOOK, 1);
	g_autofree gchar *newer = opf("The Saltmere Ledger", "Ann Example", AXIS_TEST_BOOKS_PAPERBACK, 4);
	g_autofree gchar *older_dir = g_build_filename(fx->disk2, "Ann Example", "The Saltmere Ledger (1)", NULL);
	g_autofree gchar *older_opf = g_build_filename(older_dir, "metadata.opf", NULL);
	g_autofree gchar *ingest_dir = g_build_filename(fx->disk, INGEST, NULL);
	g_autoptr(GDir) dir = NULL;
	const gchar *name;
	gint64 ingest = 0;
	gint64 book;

	axis_test_storage_mkdir(ingest_dir);
	g_assert_true(axis_storage_add_root_mode(fx->t->storage, fx->volume_id, INGEST, AXIS_MEDIA_BOOKS, "Book ingest",
		AXIS_ROOT_MODE_HANDOVER, &ingest, &error));
	g_assert_no_error(error);
	g_assert_true(axis_books_calibre_set_ingest(fx->books, ingest, fx->calibre, "alice", &error));
	g_assert_no_error(error);
	put_calibre_top(fx);
	put_calibre_book(fx, "Ann Example/The Saltmere Ledger (1)", older, "The Saltmere Ledger", "Ann Example", NULL);
	/* (Its files an hour old.) */
	dir = g_dir_open(older_dir, 0, NULL);
	g_assert_nonnull(dir);
	while ((name = g_dir_read_name(dir)) != NULL) {
		g_autofree gchar *path = g_build_filename(older_dir, name, NULL);
		struct timespec times[2];

		clock_gettime(CLOCK_REALTIME, &times[0]);
		times[0].tv_sec -= 3600;
		times[1] = times[0];
		g_assert_cmpint(utimensat(AT_FDCWD, path, times, 0), ==, 0);
	}
	book = add_saltmere(fx);
	calibre(fx);
	g_assert_cmpuint(fx->report.matched, ==, 1);
	g_free(q(fx, "INSERT INTO book_handover (book_id, root_id, volume_id, folder, folder_name, name, format,"
		" size_bytes, inode, sha256, state, taken_at) VALUES (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT ", %"
		G_GINT64_FORMAT ", 'ingest', 'Book ingest', 'The Saltmere Ledger - Ann Example.epub', 'epub', 1, 1, '%064d',"
		" 'taken', now()) RETURNING id", book, ingest, fx->volume_id, 0));

	/* Its metadata edited (another ISBN of the work): matched again, no
	 * hand-over confirmed. */
	g_usleep(10000);
	put_bytes(older_opf, (const guint8 *)edited, strlen(edited));
	calibre_again(fx);
	g_assert_cmpuint(fx->report.read, ==, 1);
	g_assert_cmpuint(fx->report.matched, ==, 1);
	g_assert_cmpuint(fx->report.confirmed, ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_handover WHERE found_at IS NOT NULL"), ==, 0);

	/* The application's new book folder of the work: confirmed. */
	put_calibre_book(fx, "Ann Example/The Saltmere Ledger (4)", newer, "The Saltmere Ledger", "Ann Example", NULL);
	calibre_again(fx);
	g_assert_cmpuint(fx->report.confirmed, ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_event WHERE kind = 'handover_imported' AND text LIKE"
		" '%in the Calibre library Calibre Library, at Ann Example/The Saltmere Ledger (4).'"), ==, 1);
}

/* Why a person is offered a book for a file: by the rules of the matcher, the
 * strongest first; and what tells nothing of it. */
static void
test_why_offered(void)
{
	static const struct
	{
		const gchar  *title;
		const gchar  *authors;
		const gchar  *path;
		const gchar  *work;
		gboolean      isbn;
		AxisBooksWhy  why;
	} cases[] = {
		{ "Grey", "Ann Example", "x.epub", "Lantern Hours", TRUE, AXIS_BOOKS_WHY_ISBN },
		{ "Grey", "Ann Example", "x.epub", "Grey", TRUE, AXIS_BOOKS_WHY_ISBN },
		{ "Grey", "Ann Example", "x.epub", "Grey", FALSE, AXIS_BOOKS_WHY_TITLE },
		{ "Grey (Deluxe Edition)", "Ann Example", "x.epub", "The Grey", FALSE, AXIS_BOOKS_WHY_TITLE },
		{ "Saltmere 7 - Grey", "Ann Example", "x.epub", "Grey", FALSE, AXIS_BOOKS_WHY_TITLE },
		{ "Nineteen Thirty-One", "Ann Example", "x.epub", "1931", FALSE, AXIS_BOOKS_WHY_TITLE },
		{ "Grey and the Lantern", "Ann Example", "x.epub", "Grey / The Lantern", FALSE, AXIS_BOOKS_WHY_BOTH },
		{ "Grey and the Lantern", "Ann Example", "x.epub", "Grey", FALSE, AXIS_BOOKS_WHY_SEARCH },
		{ "Soulf of the Tide", "Ann Example", "x.epub", "Soul of the Tide", FALSE, AXIS_BOOKS_WHY_SLIP },
		{ "Saltmere 2", "Ann Example", "x.epub", "Saltmere 3", FALSE, AXIS_BOOKS_WHY_SEARCH },
		{ "Saltmere VI, The", "Ann Example", "Ann Example - [SALTMERE, THE 06] - Grey Harbor (v5.0).mobi", "Grey Harbor",
		  FALSE, AXIS_BOOKS_WHY_NAME },
		{ NULL, NULL, "Ann Example - Grey Harbor.mobi", "Grey Harbor", FALSE, AXIS_BOOKS_WHY_NAME },
		{ NULL, NULL, "Grey Harbor - Lantern Hours.mobi", "Grey Harbor", FALSE, AXIS_BOOKS_WHY_NAME },
		{ NULL, NULL, "Ann Example/Grey Harbor/x.mobi", "Grey Harbor", FALSE, AXIS_BOOKS_WHY_FOLDERS },
		{ "Silver", "Ann Example", "Ann Example/Grey Harbor/x.mobi", "Grey Harbor", FALSE, AXIS_BOOKS_WHY_FOLDERS },
		{ NULL, NULL, "x.mobi", "Grey Harbor", FALSE, AXIS_BOOKS_WHY_SEARCH },
		{ "Grey", "Ann Example", "x.epub", NULL, FALSE, AXIS_BOOKS_WHY_SEARCH }
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		AxisBooksSaid said;
		AxisBooksWhy why;

		memset(&said, 0, sizeof(said));
		said.title = cases[i].title;
		said.authors = cases[i].authors;
		said.path = cases[i].path;
		why = axis_books_why_offered(&said, cases[i].work, cases[i].isbn);
		if (why != cases[i].why)
			g_error("case %u: %d, not %d", i, why, cases[i].why);
	}
}

/* What is looked for to find a file's book: its title before its ISBN, which
 * may be another book's; its name's, then its folders', when it gives none. */
static void
test_search_words(void)
{
	static const struct
	{
		const gchar *title;
		const gchar *authors;
		const gchar *isbn;
		const gchar *path;
		const gchar *words;
	} cases[] = {
		{ "Grey Harbor: A Novel", "Ann Example, Bo Sample", AXIS_TEST_BOOKS_EBOOK, "x.epub", "Grey Harbor Ann Example" },
		{ "Grey Harbor (Deluxe Edition)", "Example, Ann", NULL, "x.epub", "Grey Harbor Ann Example" },
		{ "Grey Harbor", NULL, NULL, "008 Grey Harbor - Ann Example.epub", "Grey Harbor Ann Example" },
		{ "Grey Harbor", "Unknown", NULL, "x.epub", "Grey Harbor" },
		{ "Saltmere VI, The", "Ann Example", NULL, "Ann Example - [SALTMERE, THE 06] - Grey Harbor (v5.0).mobi",
		  "Grey Harbor Ann Example" },
		{ NULL, NULL, AXIS_TEST_BOOKS_EBOOK, "Ann Example - [SALTMERE 06] - Grey Harbor.mobi", "Grey Harbor Ann Example" },
		{ NULL, NULL, NULL, "Ann Example/Grey Harbor/scan 1.pdf", "Grey Harbor Ann Example" },
		{ NULL, NULL, NULL, "Ann Example/Saltmere/Ann Example - Saltmere 3.pdf", "Saltmere 3 Ann Example" },
		{ NULL, NULL, AXIS_TEST_BOOKS_EBOOK, "scan 1.epub", AXIS_TEST_BOOKS_EBOOK },
		{ NULL, NULL, NULL, "scan 1.epub", "scan 1" },
		{ NULL, NULL, NULL, NULL, NULL }
	};
	g_autofree gchar *title = g_strdup("Grey");
	g_autofree gchar *words = NULL;
	AxisBooksSaid said;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autofree gchar *got = NULL;

		memset(&said, 0, sizeof(said));
		said.title = cases[i].title;
		said.authors = cases[i].authors;
		said.isbn = cases[i].isbn;
		said.path = cases[i].path;
		got = axis_books_search_words(&said);
		if (g_strcmp0(got, cases[i].words) != 0)
			g_error("case %u: \"%s\", not \"%s\"", i, got, cases[i].words);
	}
	/* A long title is cut after a whole word, and the author stays. */
	for (i = 0; i < 30; i++) {
		gchar *more = g_strconcat(title, " harbors", NULL);

		g_free(title);
		title = more;
	}
	memset(&said, 0, sizeof(said));
	said.title = title;
	said.authors = "Ann Example";
	said.path = "x.epub";
	words = axis_books_search_words(&said);
	g_assert_cmpint(g_utf8_strlen(words, -1), <=, AXIS_META_QUERY_MAX_CHARS);
	g_assert_true(g_str_has_prefix(words, "Grey harbors harbors"));
	g_assert_true(g_str_has_suffix(words, " harbors Ann Example"));
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);

	AXIS_TEST_ADD_DB_CASE("/identify/books/linked-by-isbn", Fixture, NULL, test_linked_by_isbn);
	AXIS_TEST_ADD_DB_CASE("/books/covers/on-disk", Fixture, NULL, test_cover_on_disk);
	AXIS_TEST_ADD_DB_CASE("/books/covers/in-calibre", Fixture, NULL, test_cover_in_calibre);
	AXIS_TEST_ADD_DB_CASE("/identify/books/two-works-fit", Fixture, NULL, test_two_works_fit);
	AXIS_TEST_ADD_DB_CASE("/identify/books/loose-file", Fixture, NULL, test_loose_file);
	AXIS_TEST_ADD_DB_CASE("/identify/books/loose-file-by-name", Fixture, NULL, test_loose_by_name);
	AXIS_TEST_ADD_DB_CASE("/identify/books/imported-and-module-off", Fixture, NULL, test_imported_and_module_off);
	AXIS_TEST_ADD_DB_CASE("/books/library-app/already-there", Fixture, NULL, test_already_there);
	AXIS_TEST_ADD_DB_CASE("/books/library-app/handover-confirmed", Fixture, NULL, test_handover_confirmed);
	AXIS_TEST_ADD_DB_CASE("/books/library-app/metadata-db-untouched", Fixture, NULL, test_metadata_db_untouched);
	AXIS_TEST_ADD_DB_CASE("/books/library-app/kind", Fixture, NULL, test_calibre_kind);
	AXIS_TEST_ADD_DB_CASE("/books/duplicates/by-isbn", Fixture, NULL, test_duplicates_by_isbn);
	AXIS_TEST_ADD_DB_CASE("/books/duplicates/by-title-author", Fixture, NULL, test_duplicates_by_title_author);
	g_test_add_func("/books/match/title-fits", test_title_fits);
	g_test_add_func("/books/match/title-around", test_title_around);
	g_test_add_func("/books/match/cut-text", test_cut_text);
	g_test_add_func("/books/match/pair-bounded", test_pair_bounded);
	g_test_add_func("/books/match/separators-bounded", test_separators_bounded);
	g_test_add_func("/books/match/copy-of", test_copy_of);
	g_test_add_func("/books/match/number-titles", test_number_titles);
	g_test_add_func("/books/match/near-titles", test_near_titles);
	g_test_add_func("/books/match/read-name", test_read_name);
	g_test_add_func("/books/match/why-offered", test_why_offered);
	g_test_add_func("/books/match/search-words", test_search_words);
	AXIS_TEST_ADD_DB_CASE("/identify/books/article-and-last-first", Fixture, NULL, test_article_and_last_first);
	AXIS_TEST_ADD_DB_CASE("/identify/books/provider-silent", Fixture, NULL, test_provider_silent);
	AXIS_TEST_ADD_DB_CASE("/books/duplicates/siblings", Fixture, NULL, test_duplicates_siblings);
	AXIS_TEST_ADD_DB_CASE("/books/library-app/read-incomplete", Fixture, NULL, test_calibre_read_incomplete);
	AXIS_TEST_ADD_DB_CASE("/books/library-app/match-kept", Fixture, NULL, test_calibre_match_kept);
	AXIS_TEST_ADD_DB_CASE("/books/library-app/choose", Fixture, NULL, test_calibre_choose);
	AXIS_TEST_ADD_DB_CASE("/books/library-app/handover-older-copy", Fixture, NULL, test_handover_older_copy);
	return g_test_run();
}
