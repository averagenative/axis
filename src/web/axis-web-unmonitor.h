/*
 * axis-web-unmonitor.h - "Stop monitoring" for many titles or episodes at
 * once, from the Wanted pages (stop-monitoring-from-wanted): the tick boxes,
 * the form's buttons, what a post names, and the notice after it
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The pages and the posts are the modules' (Movies, Wanted and TV, Wanted);
 * what they share is here.  A row's tick box is the field "pick_<id>" set
 * to "yes", one field a row (a form's fields are read by name, once).  The
 * form's two buttons are the field "which": "picked" for the ticked rows,
 * "all" for every one the page carried in the hidden field "all" ("12,15,
 * 40"): what the page listed, so that a post never takes one the person did
 * not see.  A post names at most AXIS_WEB_UNMONITOR_MAX of them.
 */

#ifndef AXIS_WEB_UNMONITOR_H
#define AXIS_WEB_UNMONITOR_H

#include <glib.h>
#include <htmx-glib.h>

G_BEGIN_DECLS

/* At most this many titles or episodes in one post. */
#define AXIS_WEB_UNMONITOR_MAX    500

#define AXIS_WEB_UNMONITOR_PICK   "pick_"

/* The place of the form on its page (the notice is drawn there). */
#define AXIS_WEB_UNMONITOR_PLACE  "wanted-list"

/* The tick box of a row, to put at the start of its first cell, named for
 * a screen reader (aria-label) "Select <@label>"; ticked when @ticked (the
 * list's "picks", axis-web-picks.h: none by default). */
HtmxNode *
axis_web_unmonitor_tick(
	gint64       id,
	const gchar *label,
	gboolean     ticked
);

/**
 * axis_web_unmonitor_posted:
 * @ids: (element-type gint64): the ids the post names are added here, each
 *   once
 * @all: (out): the button was the one for every one the page carried
 *
 * Returns: %FALSE for a post that names none, more than
 *   %AXIS_WEB_UNMONITOR_MAX, or anything that is not an id
 */
gboolean
axis_web_unmonitor_posted(
	HtmxRequest *request,
	GArray      *ids,
	gboolean    *all
);

/**
 * AxisWebUnmonitored:
 * @stopped: no longer monitored
 * @not_needed: no longer needed attention when the post was made
 * @other: needs attention for another reason now (the button for every
 *   one of a reason)
 * @in_flight: needs attention for what is in flight (a blocked import, a
 *   download left at its client), which stopping its monitoring does not end
 * @gone: removed since the page was drawn
 * @refused: Axis refused when it looked again
 *
 * What a post did, as its redirect carries it.
 */
typedef struct
{
	guint stopped;
	guint not_needed;
	guint other;
	guint in_flight;
	guint gone;
	guint refused;
} AxisWebUnmonitored;

/* @location, the page's address with its query, gets the counts. */
void
axis_web_unmonitor_counts_add(
	GString                  *location,
	const AxisWebUnmonitored *counts
);

/* The notice of a post, from the counts its redirect carries when "done" is
 * "unmonitored", else %NULL (transfer full).  @one and @many: "movie",
 * "movies". */
gchar *
axis_web_unmonitor_notice(
	HtmxRequest *request,
	const gchar *one,
	const gchar *many
);

/**
 * axis_web_unmonitor_buttons:
 * @form: the form, which holds the table
 * @n_ticks: how many rows have a tick box
 * @all_ids: (nullable): every one the second button stops ("12,15"), at
 *   most %AXIS_WEB_UNMONITOR_MAX; %NULL: no second button
 * @n_all: how many @all_ids names
 * @help: (nullable): a sentence after the buttons
 *
 * The help and the buttons "Stop monitoring the selected" and "Stop
 * monitoring all N that need attention for this reason".
 */
void
axis_web_unmonitor_buttons(
	HtmxNode    *form,
	guint        n_ticks,
	const gchar *all_ids,
	guint        n_all,
	const gchar *help
);

G_END_DECLS

#endif /* AXIS_WEB_UNMONITOR_H */
