/*
 * axis-test-epub.h - made-up EPUB files for the tests of the reader in the
 * browser: a ZIP of stored entries, "mimetype" first, with a package
 * document whose manifest and spine are the parts given
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef AXIS_TEST_EPUB_H
#define AXIS_TEST_EPUB_H

#include <glib.h>

G_BEGIN_DECLS

/**
 * AxisTestEpubPart:
 * @name: the entry's name, under "OEBPS/" to be in the manifest
 * @media_type: (nullable): its media type in the manifest, %NULL to leave
 *   it out of the manifest
 * @properties: (nullable): its properties ("nav")
 * @spine: whether it is in the spine
 * @not_linear: linear="no" in the spine
 * @data: (nullable): its bytes; %NULL for an item of the manifest with no
 *   entry in the file
 * @length: how many (0: strlen())
 */
typedef struct
{
	const gchar *name;
	const gchar *media_type;
	const gchar *properties;
	gboolean     spine;
	gboolean     not_linear;
	const gchar *data;
	gsize        length;
} AxisTestEpubPart;

/* An EPUB of "OEBPS/content.opf" titled @title, by Ann Example, with
 * rendition:layout @layout when not %NULL, the NCX the part whose media
 * type is application/x-dtbncx+xml, and @extra (an entry such as
 * "META-INF/rights.xml") when not %NULL.  Item i of @parts has the id
 * "item<i+1>".  Transfer full. */
GByteArray *
axis_test_epub_build(
	const gchar            *title,
	const gchar            *layout,
	const AxisTestEpubPart *parts,
	guint                   n_parts,
	const gchar            *extra
);

/* A chapter of XHTML whose body is @body, with a document type
 * declaration of HTML 5.  Transfer full. */
gchar *
axis_test_epub_chapter(const gchar *body);

G_END_DECLS

#endif /* AXIS_TEST_EPUB_H */
