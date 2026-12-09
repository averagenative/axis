/*
 * axis-web-notify.h - the page Notices: where the Webhook notifier sends
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Administrators only.  A front for Axis's own plugin "webhook"
 * (plugins/webhook.c, whose head says what this page relies on): its
 * destinations are groups of the plugin's own settings, read and written
 * through the plugin manager as the plugin's own page does it, and the
 * plugin's page goes on showing and changing the same.  The Plugins pages'
 * module registers it, so it is there whenever they are, plugins on or off.
 */

#ifndef AXIS_WEB_NOTIFY_H
#define AXIS_WEB_NOTIFY_H

#include "web/axis-web.h"
#include "plugin/axis-plugin-manager.h"

G_BEGIN_DECLS

#define AXIS_WEB_NOTIFY_PAGE   "/admin/notices"
/* The plugin it is a front for, and how many destinations it has. */
#define AXIS_WEB_NOTIFY_PLUGIN "webhook"
#define AXIS_WEB_NOTIFY_MOST   5

typedef struct _AxisWebNotify AxisWebNotify;

/* @manager may be %NULL: plugins are off, and the page says how to turn them
 * on.  Neither is owned. */
AxisWebNotify *
axis_web_notify_new(
	AxisPluginManager *manager,
	AxisDbPool        *pool
);

/* Whether plugins are off where Axis runs (AXIS_PLUGINS_ENABLED), when
 * @manager is there all the same, to hold what one that is switched on has a
 * say in: the page then says that they are off. */
void
axis_web_notify_set_plugins_off(
	AxisWebNotify *self,
	gboolean       off
);

void
axis_web_notify_register(
	AxisWebNotify *self,
	AxisWeb       *web
);

/* From now on, everything is answered busy. */
void
axis_web_notify_stopping(AxisWebNotify *self);

/* How much of its work is still in flight. */
guint
axis_web_notify_pending(AxisWebNotify *self);

/* FOR TESTS ONLY: makes every Matrix sign-in that waits older by @us, as if
 * it had not been used for that long. */
void
axis_web_notify_age_setups(
	AxisWebNotify *self,
	gint64         us
);

/* Only once nothing is in flight. */
void
axis_web_notify_free(AxisWebNotify *self);

G_END_DECLS

#endif /* AXIS_WEB_NOTIFY_H */
