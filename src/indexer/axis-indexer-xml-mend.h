/*
 * axis-indexer-xml-mend.h - the mending mode of the bounded XML reader, for
 * the normaliser of the MOBI converter alone
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * books, design.md section 6e, "The mending mode".  libmobi's output of a
 * Mobipocket book is HTML written in the shape of XML, so the mending mode
 * is the XHTML mode of indexer/axis-indexer-xml.h with three readings of
 * HTML and exactly three mends.
 *
 * The readings of HTML:
 *
 *  - the name of an element or of an attribute without a prefix is lowered
 *    to ASCII lower case as it is read, before anything else sees it; a
 *    prefixed name is left as it is; two attributes that are the same after
 *    lowering are refused as a repeated attribute;
 *  - the start tag of an element with no prefix named area, base, br, col,
 *    embed, hr, img, input, link, meta, param, source, track or wbr ends the
 *    element at once, as <br/> does, and its own end tag, when one comes, is
 *    skipped; neither is a mend, and neither is counted;
 *  - a numeric reference to 128 to 159 gives the character windows-1252 has
 *    at that byte, in text and in attribute values alike; the five values it
 *    leaves undefined (129, 141, 143, 144 and 157) give U+FFFD.
 *
 * The mends, at most AXIS_XML_MEND_MAX_MENDS in a document, each counted:
 *
 *  1. an XML declaration after the start of the document is skipped;
 *  2. an end tag that matches no open element is skipped;
 *  3. an end tag that matches an open element that is not the current one
 *     ends every element above that element, in order (one mend each, each
 *     end marked as made by a mend: axis_xml_mend_reader_end_mended()), and
 *     then that element, at its end tag.
 *
 * A mend never changes a text event.  Processing instructions are skipped
 * as in every mode, and are not counted.  Everything else is refused as the
 * XHTML mode refuses it.
 *
 * Only the normaliser (import/axis-book-normalise.c, in the helper
 * axis-book-normalise) links this file.  Every symbol it defines begins with
 * axis_xml_mend_, and none is in axisd, axis-worker or axis-portal
 * (make check-book-convert): the reader of section 6d, the repair of
 * section 6c and the indexers never read in this mode.
 *
 * GLib only, no I/O: in the fuzz library.
 */

#ifndef AXIS_INDEXER_XML_MEND_H
#define AXIS_INDEXER_XML_MEND_H

#include <glib.h>

#include "indexer/axis-indexer-xml.h"

G_BEGIN_DECLS

/* The flags of axis_xml_mend_reader_new(). */
typedef enum
{
	AXIS_XML_MEND_DEFAULT = 0,
	/* A test hook: a reference to 128 to 159 gives the C1 control that XML
	 * defines, as in the other modes (/book-normalise/c1-references). */
	AXIS_XML_MEND_TEST_NO_WINDOWS_1252 = 1 << 0
} AxisXmlMendFlags;

/**
 * axis_xml_mend_reader_new:
 * @data: the document; borrowed, it must outlive the reader
 * @limits: (nullable): the limits; the mode is the XHTML mode's whatever
 *   @limits->xhtml says
 * @flags: AxisXmlMendFlags
 *
 * Returns: (transfer full): a reader in the mending mode at the start of
 *   @data, read with axis_xml_reader_next() and the rest of the reader's
 *   functions
 */
AxisXmlReader *
axis_xml_mend_reader_new(
	const gchar         *data,
	gsize                length,
	const AxisXmlLimits *limits,
	guint                flags
);

/* How many mends the reader made so far. */
guint
axis_xml_mend_reader_get_mends(AxisXmlReader *reader);

/* How many numeric references gave a character U+0080 to U+009F so far
 * (none in the mending mode unless its rule is off). */
guint
axis_xml_mend_reader_get_c1_references(AxisXmlReader *reader);

/* How many elements the reader read so far. */
guint
axis_xml_mend_reader_get_elements(AxisXmlReader *reader);

/* For an end: whether a mend made it (mend 3), rather than its own end tag
 * or the end of an empty or void element. */
gboolean
axis_xml_mend_reader_end_mended(AxisXmlReader *reader);

/* For an end that a mend made: the name of the end tag that made the mend
 * (lowered as names are); %NULL otherwise. */
const gchar *
axis_xml_mend_reader_mend_cause(AxisXmlReader *reader);

/* After %AXIS_XML_ERROR: whether the reader stopped at a bound of the
 * document's size, its elements or its mends (the normaliser's
 * past_bound), rather than at something it refuses (part_refused). */
gboolean
axis_xml_mend_reader_past_bound(AxisXmlReader *reader);

G_END_DECLS

#endif /* AXIS_INDEXER_XML_MEND_H */
