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
	scan(fx);
	before = digest(fx->disk);
	identify(fx);
	expect_unit(fx, "saltmere.epub", "linked sure The Saltmere Ledger auto");
	expect_unit(fx, "notes.epub", "review unknown - -");
	expect_unit(fx, untitled, "review likely - -");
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
	/* A book folder gone from the library is gone from Axis too. */
	{
		g_autofree gchar *dir = g_build_filename(fx->disk2, "Ann Example", NULL);
		g_autofree gchar *argv = g_strdup_printf("rm -rf '%s'", dir);

		g_assert_cmpint(system(argv), ==, 0);
	}
	calibre_again(fx);
	g_assert_cmpuint(fx->report.gone, ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM book_calibre_book"), ==, 0);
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

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);

	AXIS_TEST_ADD_DB_CASE("/identify/books/linked-by-isbn", Fixture, NULL, test_linked_by_isbn);
	AXIS_TEST_ADD_DB_CASE("/identify/books/two-works-fit", Fixture, NULL, test_two_works_fit);
	AXIS_TEST_ADD_DB_CASE("/identify/books/loose-file", Fixture, NULL, test_loose_file);
	AXIS_TEST_ADD_DB_CASE("/identify/books/imported-and-module-off", Fixture, NULL, test_imported_and_module_off);
	AXIS_TEST_ADD_DB_CASE("/books/library-app/already-there", Fixture, NULL, test_already_there);
	AXIS_TEST_ADD_DB_CASE("/books/library-app/handover-confirmed", Fixture, NULL, test_handover_confirmed);
	AXIS_TEST_ADD_DB_CASE("/books/library-app/metadata-db-untouched", Fixture, NULL, test_metadata_db_untouched);
	AXIS_TEST_ADD_DB_CASE("/books/library-app/kind", Fixture, NULL, test_calibre_kind);
	AXIS_TEST_ADD_DB_CASE("/books/duplicates/by-isbn", Fixture, NULL, test_duplicates_by_isbn);
	AXIS_TEST_ADD_DB_CASE("/books/duplicates/by-title-author", Fixture, NULL, test_duplicates_by_title_author);
	return g_test_run();
}
