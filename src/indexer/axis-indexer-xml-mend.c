/*
 * axis-indexer-xml-mend.c - the entry of the mending mode of the bounded XML
 * reader (see axis-indexer-xml-mend.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The mode's code is in axis-indexer-xml.c, behind the reader's @mend; this
 * file alone sets it.  Every symbol defined here begins with axis_xml_mend_.
 */

#include "indexer/axis-indexer-xml-mend.h"
#include "indexer/axis-indexer-xml-private.h"

#include <string.h>

AxisXmlReader *
axis_xml_mend_reader_new(
	const gchar         *data,
	gsize                length,
	const AxisXmlLimits *limits,
	guint                flags
){
	AxisXmlLimits own;
	AxisXmlReader *reader;

	if (limits != NULL)
		own = *limits;
	else
		memset(&own, 0, sizeof(own));
	own.xhtml = TRUE;
	reader = axis_xml_reader_new(data, length, &own);
	reader->mend = TRUE;
	reader->mend_no_windows_1252 = (flags & AXIS_XML_MEND_TEST_NO_WINDOWS_1252) != 0;
	return reader;
}

guint
axis_xml_mend_reader_get_mends(AxisXmlReader *reader)
{
	return reader->mends;
}

guint
axis_xml_mend_reader_get_c1_references(AxisXmlReader *reader)
{
	return reader->c1_references;
}

guint
axis_xml_mend_reader_get_elements(AxisXmlReader *reader)
{
	return reader->n_elements;
}

gboolean
axis_xml_mend_reader_end_mended(AxisXmlReader *reader)
{
	return reader->last == AXIS_XML_END && reader->end_mended;
}

const gchar *
axis_xml_mend_reader_mend_cause(AxisXmlReader *reader)
{
	return axis_xml_mend_reader_end_mended(reader) ? reader->mend_cause : NULL;
}

gboolean
axis_xml_mend_reader_past_bound(AxisXmlReader *reader)
{
	return reader->last == AXIS_XML_ERROR && reader->past_bound;
}
