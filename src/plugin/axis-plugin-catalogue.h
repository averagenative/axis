/*
 * axis-plugin-catalogue.h - every event and every hook, and what each carries
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The one list.  The environment of a script, the pages, the checks of what a
 * plugin asks for and docs/PLUGIN-EVENTS.md all come from it, and tests hold
 * it against the triggers of migration 0101 and against that document.
 */

#ifndef AXIS_PLUGIN_CATALOGUE_H
#define AXIS_PLUGIN_CATALOGUE_H

#include <glib.h>

G_BEGIN_DECLS

typedef struct
{
	const gchar *name;
	const gchar *label;  /* "A download finished" */
	const gchar *fields; /* names, separated by spaces */
} AxisPluginEventInfo;

typedef enum
{
	AXIS_PLUGIN_POLICY_CARRY_ON, /* a plugin that fails is left out */
	AXIS_PLUGIN_POLICY_HOLD      /* the action waits for a person */
} AxisPluginPolicy;

typedef struct
{
	const gchar      *name;
	const gchar      *label;
	const gchar      *fields;
	const gchar      *settable; /* the fields an answer may change */
	AxisPluginPolicy  policy;
	gboolean          may_deny;
	gboolean          may_delay;
	gboolean          may_approve;
} AxisPluginHookInfo;

const AxisPluginEventInfo *
axis_plugin_catalogue_events(guint *n);

const AxisPluginHookInfo *
axis_plugin_catalogue_hooks(guint *n);

const AxisPluginEventInfo *
axis_plugin_catalogue_event(const gchar *name);

const AxisPluginHookInfo *
axis_plugin_catalogue_hook(const gchar *name);

/* Whether @field is one of the space separated @fields. */
gboolean
axis_plugin_catalogue_has(
	const gchar *fields,
	const gchar *field
);

/* Every field any event or hook has, sorted, NULL-terminated; kept. */
const gchar *const *
axis_plugin_catalogue_fields(void);

/* What one of Axis's own plugins is called and does, known without running it.
 * %FALSE when @id is none of them. */
gboolean
axis_plugin_catalogue_own(
	const gchar  *id,
	const gchar **name,
	const gchar **description
);

G_END_DECLS

#endif /* AXIS_PLUGIN_CATALOGUE_H */
