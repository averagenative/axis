/*
 * axis-web-imports.h - the import module: its jobs, its settings, the
 * Imports page (Activity), an import's page with its actions, the manual
 * import, the Naming page with its preview, and the dashboard's items
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 *   GET  /imports                   waiting, blocked, and recent imports with
 *                                   how each was placed
 *   POST /imports/anyway            import_anyway for every blocked import
 *                                   the page offered it for (ids=,
 *                                   confirm=yes; admin; import-all-anyway)
 *   GET  /imports/:id               one import: every file found with its
 *                                   decision and reasons, the actions
 *   POST /imports/:id/act           an action: import_anyway, choose_file
 *                                   (position), assign (owner), dismiss,
 *                                   retry (admin)
 *   GET  /imports/manual            the completed downloads and the folders
 *                                   of the downloads roots (admin); with
 *                                   ?for=series, for a series (by-hand)
 *   GET  /imports/manual/inspect    what Axis reads from one, and the film
 *                                   (or, for=series, the series) to choose
 *                                   (?download=N or ?root=N&path=P; admin)
 *   POST /imports/manual            import it for the film or the series
 *                                   chosen (for=series; admin)
 *   GET  /imports/:id/files/:position/play
 *                                   a file of the import, to watch before
 *                                   deciding (admin); its bytes are
 *                                   .../stream (axis-web-preview.h)
 *   GET  /imports/rename            what renaming a file linked by hand to
 *                                   match its link would do (?module=&owner=
 *                                   &file=; admin; by-hand)
 *   POST /imports/rename            rename it (digest=; admin)
 *   GET  /duplicates/recycled/restore  what putting a removed duplicate back
 *                                   would do (?row=N; admin; by-hand)
 *   POST /duplicates/recycled/restore  put it back (row=, digest=; admin)
 *   GET  /imports/naming            the naming settings with a preview of
 *                                   three sample films (admin)
 *   GET  /imports/naming/preview    the preview alone, for what is typed
 *                                   (htmx; admin)
 *   POST /imports/naming            save them (admin)
 *   GET  /library/file/:id/delete   what deleting a library file would do
 *                                   (?search=yes: and then search for a
 *                                   replacement; admin; writes nothing;
 *                                   file-delete-and-replace)
 *   POST /library/file/:id/delete   delete it into the recycle folder
 *                                   (confirm=yes, digest=, search=yes;
 *                                   admin)
 *   POST /library/file/:id/search   a missing file's title searched for
 *                                   now (admin)
 *   GET  /library/file/:id/forget   what removing a missing file's record
 *                                   does (admin; writes nothing)
 *   POST /library/file/:id/forget   remove it now (admin)
 *
 * Every action is an administrator's POST with the CSRF token, recorded
 * with the user by the import layer.
 */

#ifndef AXIS_WEB_IMPORTS_H
#define AXIS_WEB_IMPORTS_H

#include "core/axis-module.h"
#include "import/axis-import.h"
#include "library/axis-library.h"
#include "web/axis-web.h"
#include "web/axis-web-preview.h"

G_BEGIN_DECLS

typedef struct _AxisWebImports AxisWebImports;

/* @settings: where the Naming page saves (not owned; outlives the module) */
AxisWebImports *
axis_web_imports_new(
	AxisImport   *import,
	AxisSettings *settings
);

/* Lets an import's page play its files, through @preview's streaming and
 * limits (referenced; %NULL for none).  Call before the module starts. */
void
axis_web_imports_set_preview(
	AxisWebImports *self,
	AxisWebPreview *preview
);

/* Lets a missing file's page remove its record now, through @library
 * (referenced; %NULL: Remove this record now is not offered).  Call before
 * the module starts. */
void
axis_web_imports_set_library(
	AxisWebImports *self,
	AxisLibrary    *library
);

/*
 * The card "Delete or replace this file" on a library file's page
 * (web/axis-web-probe.h, axis_web_probe_add_file_card(); @user_data the
 * module): what the file is a file of and the actions an administrator may
 * take.  The collect reads on the page's thread; the render draws nothing
 * for someone who is not an administrator, nor while this module is off.
 */
gpointer
axis_web_imports_file_collect(
	gint64       file_id,
	const gchar *kind,
	gpointer     user_data
);

HtmxNode *
axis_web_imports_file_render(
	HtmxRequest *request,
	gint64       file_id,
	gpointer     figures,
	gpointer     user_data
);

void
axis_web_imports_file_free(gpointer figures);

/* Waits for the page work in flight (main loop). */
void
axis_web_imports_stop(AxisWebImports *self);

void
axis_web_imports_free(AxisWebImports *self);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisWebImports, axis_web_imports_free)

const AxisModuleInfo *
axis_web_imports_get_module(void);

/* The warnings of axis_import_volume_warnings() as a block for a page
 * (%NULL when there are none): the Download clients and Library roots pages
 * show it. */
HtmxNode *
axis_web_imports_volume_warnings(const GPtrArray *warnings);

G_END_DECLS

#endif /* AXIS_WEB_IMPORTS_H */
