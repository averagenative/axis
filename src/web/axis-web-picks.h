/*
 * axis-web-picks.h - "Select all" and "Select none" for a list whose rows
 * have tick boxes (select-all)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * A list whose rows have tick boxes for one button ("Import the selected
 * anyway", "Stop monitoring the selected", "I removed these: forget them
 * now") reads "picks" from its own address: "all" ticks every row's box,
 * "none" ticks none, and anything else leaves each box as the list ticks it
 * by default.  It is a plain GET of the page: nothing is stored, and a post
 * takes the ticked boxes as it did.  A list writes "picks" into no address
 * of its own (its tabs, its pages, its forms): after a post the list is back
 * to its default.
 *
 * The heading of the boxes' column gets one box, ticked when every row's box
 * is.  Its change asks for the same page with "picks" the other way, and
 * htmx swaps the page's table for the one in the answer (hx-select), so that
 * the rest of the page, and the focus on the box (its id), stay.  No script
 * of ours is involved.  Without htmx, and on a phone, where a table's
 * headings are not drawn, the line of two links "Select all" and "Select
 * none" does the same with a page load.
 */

#ifndef AXIS_WEB_PICKS_H
#define AXIS_WEB_PICKS_H

#include <glib.h>
#include <htmx-glib.h>

G_BEGIN_DECLS

/* The address's parameter. */
#define AXIS_WEB_PICKS_PARAM "picks"

typedef enum
{
	AXIS_WEB_PICKS_DEFAULT,
	AXIS_WEB_PICKS_ALL,
	AXIS_WEB_PICKS_NONE
} AxisWebPicks;

/* "picks" of @request's address: "all", "none", else the default. */
AxisWebPicks
axis_web_picks_read(HtmxRequest *request);

/* Whether a row's box is ticked under @picks, when the list ticks it
 * @by_default otherwise. */
gboolean
axis_web_picks_ticked(
	AxisWebPicks picks,
	gboolean     by_default
);

/**
 * axis_web_picks_add:
 * @table: a table made by axis_web_table_new(), its headings there
 * @column: the boxes' column (0 for the first); its heading keeps its words
 * @id: an id for @table, the only one on the page; the box's is "@id-all"
 * @noun: what a row is, plural: "imports" names the box "Select all imports
 *   on this page" for a screen reader
 * @href: the list's own address with its filters, its tab and its page,
 *   without "picks" and without an anchor
 * @ticked: every row's box is ticked (so is this one)
 *
 * The box in the heading of @column, after its words (the stylesheet draws
 * it before them).
 */
void
axis_web_picks_add(
	HtmxNode    *table,
	guint        column,
	const gchar *id,
	const gchar *noun,
	const gchar *href,
	gboolean     ticked
);

/**
 * axis_web_picks_links:
 * @href: as for axis_web_picks_add()
 * @anchor: (nullable): the id of the card the page opens at
 *
 * Returns: (transfer full): the line of the links "Select all" and "Select
 *   none", @href with "picks=all" and "picks=none"
 */
HtmxNode *
axis_web_picks_links(
	const gchar *href,
	const gchar *anchor
);

G_END_DECLS

#endif /* AXIS_WEB_PICKS_H */
