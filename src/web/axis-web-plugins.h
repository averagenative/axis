/*
 * axis-web-plugins.h - the Plugins pages
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Administrators only, but for the page a plugin itself may fill.  No page
 * takes code: a plugin comes as a file (plugin/axis-plugin-trust.h), and here
 * it is looked at, approved, configured and switched off.
 */

#ifndef AXIS_WEB_PLUGINS_H
#define AXIS_WEB_PLUGINS_H

#include "core/axis-module.h"
#include "plugin/axis-plugin-manager.h"

G_BEGIN_DECLS

#define AXIS_WEB_PLUGINS_MODULE_ID "plugins"

typedef struct _AxisWebPlugins AxisWebPlugins;

/* @manager may be %NULL: plugins are off, and the page says how to turn them
 * on.  Not owned. */
AxisWebPlugins *
axis_web_plugins_new(
	AxisPluginManager *manager,
	AxisDbPool        *pool
);

/* Waits for what is in flight. */
/* %FALSE when something still runs: what it uses must stay. */
gboolean
axis_web_plugins_stop(AxisWebPlugins *self);

void
axis_web_plugins_free(AxisWebPlugins *self);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisWebPlugins, axis_web_plugins_free)

const AxisModuleInfo *
axis_web_plugins_get_module(void);

G_END_DECLS

#endif /* AXIS_WEB_PLUGINS_H */
