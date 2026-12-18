/*
 * axis-web-imports-private.h - shared by the files of the import pages
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 *   axis-web-imports.c        the module: work off the main loop, the jobs,
 *                             the dashboard's items
 *   axis-web-imports-pages.c  the pages
 */

#ifndef AXIS_WEB_IMPORTS_PRIVATE_H
#define AXIS_WEB_IMPORTS_PRIVATE_H

#include <htmx-glib.h>

#include "web/axis-web.h"
#include "web/axis-web-preview.h"
#include "web/axis-web-imports.h"

G_BEGIN_DECLS

#define AXIS_WEB_IMPORTS_MAX_PENDING 16

struct _AxisWebImports
{
	AxisImport   *import;	/* owned reference */
	AxisSettings *settings;	/* (nullable) not owned */
	AxisWebPreview *preview;	/* (nullable) owned reference: playing a download's files */
	AxisLibrary  *library;	/* (nullable) owned reference: a missing file's record removed */
	AxisModuleRegistry *registry;	/* (nullable) not owned: which modules are on, from any thread */
	guint         pending;	/* (main loop) */
	gboolean      stopping;	/* (main loop) */
	/* (main loop) Leftovers: the reviews of a deletion of many that a person
	 * may still confirm, oldest first (axis-web-imports-leftovers.c), and the
	 * clients (gint64 *) with such a deletion in hand. */
	GPtrArray    *leftover_reviews;
	GHashTable   *leftover_runs;
	/* Cancelled by axis_web_imports_stop(): a deletion of many begins no
	 * entry after it. */
	GCancellable *cancellable;
};

typedef void (*AxisWebImportsWorkFunc)(AxisWebImports *self, gpointer data);

typedef HtmxResponse *(*AxisWebImportsDoneFunc)(
	AxisWebImports *self,
	HtmxRequest    *request,
	gpointer        data
);

/* As axis_web_downloads_dispatch(). */
HtmxResponse *
axis_web_imports_dispatch(
	AxisWebImports         *self,
	HtmxRequest            *request,
	AxisWebImportsWorkFunc  work,
	AxisWebImportsDoneFunc  done,
	gpointer                data,
	GDestroyNotify          free_data
);

void
axis_web_imports_register_pages(
	AxisWebImports *self,
	AxisWeb        *web
);

/* "Assign by hand" for an import (axis-web-imports-assign.c). */
void
axis_web_imports_register_assign(
	AxisWebImports *self,
	AxisWeb        *web
);

/* The player page of a file of an import (axis-web-imports-play.c). */
void
axis_web_imports_register_play(
	AxisWebImports *self,
	AxisWeb        *web
);

/* The "Play" link of a file in a list of an import's files, or %NULL when
 * none is offered: for an administrator only, with the preview set, an
 * import whose files are where it recorded them, and a video file that
 * plays alone.  No I/O.  @files_left: see AxisImportInfo. */
HtmxNode *
axis_web_imports_play_link(
	AxisWebImports *self,
	HtmxRequest    *request,
	gint64          import_id,
	gint            position,
	const gchar    *state,
	gboolean        files_left,
	const gchar    *kind,
	const gchar    *path
);

/* "Delete this download" for an import (axis-web-imports-delete.c). */
void
axis_web_imports_register_delete(
	AxisWebImports *self,
	AxisWeb        *web
);

/* One sentence on the blocklist for an import's page and its confirmation:
 * "This release is on the blocklist of <title> since <date>, by <who>.",
 * "This release is not on the blocklist.", or, for an import with no grab,
 * "No release to block: this import did not come from a search."
 * (axis-web-imports-delete.c). */
gchar *
axis_web_imports_block_sentence(
	const AxisImportBlockState *state,
	const gchar                *title
);

/* "/imports/<id>/delete-download" with the choice: @block adds block=yes. */
gchar *
axis_web_imports_delete_path(
	gint64    import_id,
	gboolean  block
);

/* Media -> Duplicates (axis-web-imports-duplicates.c). */
void
axis_web_imports_register_duplicates(
	AxisWebImports *self,
	AxisWeb        *web
);

/* (by-hand) A file renamed to match its link made by hand, and a removed
 * duplicate put back (axis-web-imports-byhand.c). */
void
axis_web_imports_register_byhand(
	AxisWebImports *self,
	AxisWeb        *web
);

/* Downloads -> Leftovers (axis-web-imports-leftovers.c). */
void
axis_web_imports_register_leftovers(
	AxisWebImports *self,
	AxisWeb        *web
);

/* A file's page: Delete this file, Delete and search for a replacement, and
 * for a missing file Search for a replacement and Remove this record now
 * (axis-web-imports-file.c; file-delete-and-replace). */
void
axis_web_imports_register_file(
	AxisWebImports *self,
	AxisWeb        *web
);

G_END_DECLS

#endif /* AXIS_WEB_IMPORTS_PRIVATE_H */
