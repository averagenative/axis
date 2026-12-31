/*
 * axis-test-strand.c - test support: files of an import that can go neither
 * into the library nor back into the download
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "axis-test-strand.h"

#include <glib/gstdio.h>
#include <string.h>

#define THEIRS "a person's file"

/* @what of the file @id's row. */
static gchar *
of_row(
	const AxisTestStrand *self,
	const gchar          *what,
	gint64                id
){
	g_autofree gchar *sql = g_strdup_printf("SELECT %s FROM import_file WHERE id = %" G_GINT64_FORMAT, what, id);

	return axis_test_db_query(self->db, sql);
}

AxisImportHookVerdict
axis_test_strand_hook(
	const gchar *step,
	gint64       import_id,
	gint64       file_id,
	gpointer     data
){
	AxisTestStrand *self = data;
	g_autofree gchar *path = NULL;
	g_autofree gchar *dest = NULL;
	g_autofree gchar *source = NULL;
	g_autofree gchar *final = NULL;

	(void)import_id;
	if (strcmp(step, "copied") != 0)
		return AXIS_IMPORT_HOOK_GO;
	self->seen++;
	if (self->seen <= self->skip || self->seen > self->skip + self->count)
		return AXIS_IMPORT_HOOK_GO;
	path = of_row(self, "path", file_id);
	dest = of_row(self, "concat_ws('/', dest_dir, dest_name)", file_id);
	g_assert_nonnull(path);
	g_assert_nonnull(dest);
	source = g_build_filename(self->download, path, NULL);
	final = g_build_filename(self->root, dest, NULL);
	g_assert_false(g_file_test(source, G_FILE_TEST_EXISTS));
	g_assert_false(g_file_test(final, G_FILE_TEST_EXISTS));
	g_assert_true(g_file_set_contents(source, "another file in the download", -1, NULL));
	g_assert_true(g_file_set_contents(final, THEIRS, -1, NULL));
	return AXIS_IMPORT_HOOK_GO;
}

/* The rows that say that their files are under temporary names, each as
 * "folder|name in the library|temporary name|inode". */
static gchar **
rows_of(const AxisTestStrand *self)
{
	g_autofree gchar *text = axis_test_db_query(self->db, "SELECT string_agg(concat_ws('|', coalesce(dest_dir, ''),"
		" dest_name, temp_name, temp_inode), E'\\n' ORDER BY id) FROM import_file WHERE step = 'temp'");

	return g_strsplit(text != NULL ? text : "", "\n", -1);
}

void
axis_test_strand_assert(const AxisTestStrand *self)
{
	g_auto(GStrv) rows = rows_of(self);
	guint i;

	g_assert_cmpuint(g_strv_length(rows), ==, self->count);
	for (i = 0; rows[i] != NULL; i++) {
		g_auto(GStrv) row = g_strsplit(rows[i], "|", 4);
		g_autofree gchar *temp = NULL;
		g_autofree gchar *final = NULL;
		g_autofree gchar *now = NULL;
		GStatBuf st;

		g_assert_cmpuint(g_strv_length(row), ==, 4);
		temp = g_build_filename(self->root, row[0], row[2], NULL);
		final = g_build_filename(self->root, row[0], row[1], NULL);
		g_assert_cmpint(g_stat(temp, &st), ==, 0);
		g_assert_cmpuint((guint64)st.st_ino, ==, g_ascii_strtoull(row[3], NULL, 10));
		g_assert_true(g_file_get_contents(final, &now, NULL, NULL));
		g_assert_cmpstr(now, ==, THEIRS);
	}
}

void
axis_test_strand_make_room(const AxisTestStrand *self)
{
	g_auto(GStrv) rows = rows_of(self);
	guint i;

	for (i = 0; rows[i] != NULL; i++) {
		g_auto(GStrv) row = g_strsplit(rows[i], "|", 4);
		g_autofree gchar *final = g_build_filename(self->root, row[0], row[1], NULL);

		g_assert_cmpint(g_unlink(final), ==, 0);
	}
}
