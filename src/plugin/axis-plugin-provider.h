/*
 * axis-plugin-provider.h - indexers, download clients and details providers
 * that plugins bring
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef AXIS_PLUGIN_PROVIDER_H
#define AXIS_PLUGIN_PROVIDER_H

#include "download/axis-download-kind.h"
#include "indexer/axis-indexer-kind.h"
#include "meta/axis-meta-provider.h"
#include "plugin/axis-plugin-manager.h"

G_BEGIN_DECLS

/* The kinds the active plugins bring, as the layers take them.  One that
 * cannot be taken (a name that is there already) is left out, with a line in
 * the log; it is not a reason not to start.  They live as long as the
 * process. */
void
axis_plugin_providers_add(
	AxisPluginManager  *manager,
	void              (*add_download)(const AxisDownloadKindInfo *info, gpointer data),
	void              (*add_indexer)(const AxisIndexerKindInfo *info, gpointer data),
	void              (*add_meta)(const AxisMetaProviderInfo *info, gpointer data),
	gpointer            data
);

/* How long an operation may take (0: %AXIS_PLUGIN_PROVIDE_MS); for the tests. */
void
axis_plugin_providers_set_timeout(guint timeout_ms);

G_END_DECLS

#endif /* AXIS_PLUGIN_PROVIDER_H */
