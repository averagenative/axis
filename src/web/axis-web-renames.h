/*
 * axis-web-renames.h - on a page: the albums that Rename albums has renamed
 * only in part, and where each of their files is
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef AXIS_WEB_RENAMES_H
#define AXIS_WEB_RENAMES_H

#include <htmx-glib.h>

#include "storage/axis-library-renames.h"

G_BEGIN_DECLS

/* The hidden field of a confirmation's form whose page has the card below: the
 * person was told what stays where. */
#define AXIS_WEB_RENAMES_TOLD "renames_told"
/* And which files and originals of Fix tags it listed
 * (axis_library_renames_listed()). */
#define AXIS_WEB_RENAMES_LISTED "tags_listed"

/* The files of @rename, each with its old name and where it is.  %NULL: every
 * one has the name that it had. */
HtmxNode *
axis_web_renames_files(const AxisLibraryRename *rename);

/* A card with every album of @renames (AxisLibraryRename), its folder and those
 * files, below @text. */
HtmxNode *
axis_web_renames_card(
	GPtrArray   *renames,
	const gchar *text
);

/* That card on the page that removes @what ("library folder", "disk", "album").
 * When one of them is not to be left behind: that it cannot be removed yet, and
 * what a person can do; else @text, what stays. */
HtmxNode *
axis_web_renames_remove_card(
	GPtrArray   *renames,
	gboolean     music_off,
	const gchar *what,
	const gchar *text
);

/* The cards about all of @renames (axis_library_renames_place()) on the page that
 * removes a library folder or a disk: one for each kind.  @gone: the disk is not
 * there, so that a person who says that it is gone for good waits for nothing.
 * %NULL for none. */
HtmxNode *
axis_web_renames_place_cards(
	GPtrArray   *renames,
	gboolean     music_off,
	gboolean     gone,
	const gchar *what
);

/* Those two fields, in the @form of the page that shows these cards. */
void
axis_web_renames_told(
	HtmxNode  *form,
	GPtrArray *renames
);

/* Whether one of them is not to be left behind: Axis finishes it, or puts it
 * back. */
gboolean
axis_web_renames_wait(GPtrArray *renames);

G_END_DECLS

#endif /* AXIS_WEB_RENAMES_H */
