/*
 * axis-indexer-xml-private.h - the state of the bounded XML reader, shared
 * by axis-indexer-xml.c and the entry of its mending mode alone
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Included by axis-indexer-xml.c and axis-indexer-xml-mend.c and by nothing
 * else.  The mending mode (books, design.md section 6e) is turned on only by
 * setting @mend here, which only axis_xml_mend_reader_new() does: no
 * function of axis-indexer-xml.c turns it on, so a program that does not
 * link axis-indexer-xml-mend.c (axisd, axis-worker, axis-portal) cannot read
 * a document in that mode.
 */

#ifndef AXIS_INDEXER_XML_PRIVATE_H
#define AXIS_INDEXER_XML_PRIVATE_H

#include "indexer/axis-indexer-xml.h"

G_BEGIN_DECLS

/* The most mends the mending mode makes in one document. */
#define AXIS_XML_MEND_MAX_MENDS 10000

struct _AxisXmlReader
{
	const gchar   *data;
	gsize          length;
	gsize          pos;
	AxisXmlLimits  limits;
	gboolean       checked;	/* the bytes were looked at */
	gboolean       finished;	/* done or failed: nothing more */
	AxisXmlEvent   last;
	const gchar   *error;
	GPtrArray     *stack;	/* gchar *: the open elements */
	gboolean       root_seen;	/* the root element began */
	gboolean       root_closed;
	gboolean       pending_end;	/* an empty element's end is next */
	guint          n_elements;
	gchar         *name;	/* the current start's or end's */
	guint          depth;
	GArray        *attributes;	/* Attribute */
	GString       *text;
	GArray        *content_from;	/* gsize: where each open element's content begins */
	gsize          tag_from;	/* the current start's or end's tag */
	gsize          tag_to;
	gsize          content_start;	/* the current end's element's content */
	gsize          content_end;
	gboolean       doctype_seen;	/* XHTML mode: the one declaration was read */
	/* The error was past the size of the document, its elements or its
	 * mends (the normaliser's past_bound), not a refusal of its form. */
	gboolean       past_bound;
	/* Numeric references that gave a character U+0080 to U+009F. */
	guint          c1_references;

	/* The mending mode: the XHTML mode with the three readings of HTML and
	 * the three mends of design.md section 6e.  Set only by
	 * axis_xml_mend_reader_new(). */
	gboolean       mend;
	/* A test hook of the mending mode: references to 128 to 159 give the
	 * C1 controls that XML defines, as in the other modes. */
	gboolean       mend_no_windows_1252;
	guint          mends;	/* the mends made */
	/* Mend 3: the ends still to give above the element its end tag names
	 * (each made by the mend), then that element's own end. */
	guint          mend_ends;
	gboolean       mend_final;
	gsize          mend_tag_from;	/* that end tag */
	gsize          mend_tag_to;
	gchar         *mend_cause;	/* its name */
	gboolean       end_mended;	/* the current end was made by a mend */
};

G_END_DECLS

#endif /* AXIS_INDEXER_XML_PRIVATE_H */
