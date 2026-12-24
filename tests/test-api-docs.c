/*
 * test-api-docs.c - the checked-in API reference is what the table writes
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-automation-api, slice A1, tasks 1.12 and 1.61.)  docs/api/ holds the
 * OpenAPI description (openapi.json) and the Markdown reference (README.md
 * and a page for each operation), written from src/api/axis-api-ops.c by
 * api/axis-api-doc.h.  This test fails when a file differs from what the
 * table writes now, or when a page that the table no longer writes is still
 * there; `make api-docs` writes them (AXIS_API_DOCS_WRITE=1).  The pages
 * written by hand (conventions.md, stability.md) carry no mark and are left
 * alone.
 *
 * Run from the top of the source tree, as `make test` runs it.
 */

#include <glib.h>
#include <glib/gstdio.h>
#include <string.h>

#include "api/axis-api-doc.h"

#define DOCS_DIR "docs/api"
#define MARK     "Written by `make api-docs`"

static gboolean
writing(void)
{
	return g_strcmp0(g_getenv("AXIS_API_DOCS_WRITE"), "1") == 0;
}

static void
check_file(
	const gchar *name,
	const gchar *expected
){
	g_autofree gchar *path = g_build_filename(DOCS_DIR, name, NULL);
	g_autofree gchar *found = NULL;
	g_autoptr(GError) error = NULL;

	if (writing()) {
		g_assert_true(g_file_set_contents(path, expected, -1, &error));
		g_assert_no_error(error);
		return;
	}
	if (!g_file_get_contents(path, &found, NULL, &error))
		g_error("%s is missing: run make api-docs (%s)", path, error->message);
	if (strcmp(found, expected) != 0)
		g_error("%s is not what the operation table writes now: run make api-docs", path);
}

static void
test_reference(void)
{
	g_autoptr(GHashTable) pages = axis_api_markdown_pages();
	g_autofree gchar *openapi = axis_api_openapi();
	g_autoptr(GDir) dir = NULL;
	GHashTableIter iter;
	gpointer key;
	gpointer value;
	const gchar *entry;

	if (writing())
		g_assert_cmpint(g_mkdir_with_parents(DOCS_DIR, 0755), ==, 0);
	if (!g_file_test(DOCS_DIR, G_FILE_TEST_IS_DIR) && !writing()) {
		g_test_skip("not run from the top of the source tree");
		return;
	}
	check_file("openapi.json", openapi);
	g_hash_table_iter_init(&iter, pages);
	while (g_hash_table_iter_next(&iter, &key, &value))
		check_file(key, value);
	/* A generated page the table no longer writes goes. */
	dir = g_dir_open(DOCS_DIR, 0, NULL);
	g_assert_nonnull(dir);
	while ((entry = g_dir_read_name(dir)) != NULL) {
		g_autofree gchar *path = NULL;
		g_autofree gchar *text = NULL;

		if (!g_str_has_suffix(entry, ".md") || g_hash_table_contains(pages, entry))
			continue;
		path = g_build_filename(DOCS_DIR, entry, NULL);
		if (!g_file_get_contents(path, &text, NULL, NULL) || strstr(text, MARK) == NULL)
			continue;
		if (writing())
			g_assert_cmpint(g_unlink(path), ==, 0);
		else
			g_error("%s was written by make api-docs for an operation that is gone: run make api-docs", path);
	}
}

int
main(
	int   argc,
	char *argv[]
){
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/api/describe/checked-in", test_reference);
	return g_test_run();
}
