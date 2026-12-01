/*
 * axis-web-preview-private.h - shared by the files of the file preview
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef AXIS_WEB_PREVIEW_PRIVATE_H
#define AXIS_WEB_PREVIEW_PRIVATE_H

#include "web/axis-web-preview.h"

G_BEGIN_DECLS

#define AXIS_WEB_PREVIEW_KEY_BYTES 32

struct _AxisWebPreview
{
	gint             refs;		/* main loop */
	AxisStorage     *storage;
	AxisProbe       *probe;
	AxisConversions *conversions;	/* nullable */
	AxisImport      *import;	/* nullable: the files of imports */
	guint8           key[AXIS_WEB_PREVIEW_KEY_BYTES];	/* signs the links; this process's only */
	guint            max_streams;
	gsize            chunk_bytes;
	gint64           stall_us;
	guint            tick_ms;
	gint64           offset_s;	/* tests: the links' clock */
	guint            busy;		/* answers being opened or sent: what the cap counts */
	guint            link_busy;	/* of those, the ones asked for through a link */
	guint            opening;	/* openings on a thread */
	guint            reads;		/* reads on a thread */
	gboolean         stopping;
	GHashTable      *live;		/* the answers being sent (Stream *) */
	guint            tick_id;
};

/* Whether the file (or, with @trial, the conversion's trial file) @id
 * exists and is one the file handler would open, by its record alone:
 * %TRUE for it, %FALSE with no @error for "no such thing here", %FALSE with
 * @error for a failure.  Blocks on the database: not for the main loop. */
gboolean
axis_web_preview_qualifies(
	AxisWebPreview *self,
	gboolean        trial,
	gint64          id,
	GError        **error
);

/* Now, in seconds since 1970, by the links' clock. */
gint64
axis_web_preview_now_s(AxisWebPreview *self);

/* ── The pages (axis-web-preview-pages.c) ────────────────────────── */

/* POST .../play-link: the page with a new link for a media player to the
 * file (or, with @trial, the trial file) @id. */
HtmxResponse *
axis_web_preview_link_page(
	AxisWebPreview *self,
	HtmxRequest    *request,
	gboolean        trial,
	gint64          id
);

G_END_DECLS

#endif /* AXIS_WEB_PREVIEW_PRIVATE_H */
