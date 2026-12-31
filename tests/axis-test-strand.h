/*
 * axis-test-strand.h - test support: files of an import that can go neither
 * into the library nor back into the download
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * An import that moves its files stops for a person when a file that it moved
 * out of the download can get neither its name in the library nor its old one
 * back: the file stays in the library's folder under a temporary name, and its
 * row of import_file names it.  axis_test_strand_hook() is the import's hook
 * that makes this happen to several files of one import, whatever it imports.
 */

#ifndef AXIS_TEST_STRAND_H
#define AXIS_TEST_STRAND_H

#include <glib.h>

#include "axis-test-db.h"
#include "import/axis-import.h"

G_BEGIN_DECLS

typedef struct
{
	AxisTestDb  *db;
	const gchar *download;	/* the download's folder on the disk */
	const gchar *root;	/* the library folder that it goes to */
	guint        skip;	/* so many files are let through first */
	guint        count;	/* and so many then stay under temporary names */
	guint        seen;
} AxisTestStrand;

/* For axis_import_set_hook(), with an #AxisTestStrand as its data: as soon as a
 * file was moved, another one has its name in the download, and one of a
 * person's has its name in the library. */
AxisImportHookVerdict
axis_test_strand_hook(
	const gchar *step,
	gint64       import_id,
	gint64       file_id,
	gpointer     data
);

/* Each of the @count files is on the disk under its temporary name, and has its
 * row that names it there; the person's files are as they were. */
void
axis_test_strand_assert(const AxisTestStrand *self);

/* The person takes their files out of the library again. */
void
axis_test_strand_make_room(const AxisTestStrand *self);

G_END_DECLS

#endif /* AXIS_TEST_STRAND_H */
