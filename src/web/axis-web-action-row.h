/*
 * axis-web-action-row.h - a row of actions, the one way every page makes one
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The rule (web-shell, "A row of actions has one look and one order", and
 * openspec/project.md, "Pages"):
 *
 *  - Everything that can be pressed in a row of actions looks like a
 *    button: a link to another page (a GET, often to a form) as much as a
 *    post that acts at once.  A link that is an action stays an <a>, with
 *    the class "button" that draws it as one.  Underlined links are for
 *    navigation inside text and for a name that opens its thing.
 *  - Three looks, each with one meaning: MAIN is filled, the one main action
 *    of its page or card (at most one in a card); PLAIN is outlined, every
 *    other action; DANGER is outlined in the warning colour, for what
 *    deletes or cannot be undone.
 *  - One order: the row holds the actions in the order given (edit first,
 *    then what is done to the thing), and every DANGER action after them,
 *    the first of them set a little apart, so that it is not pressed by
 *    accident on a phone.
 *  - A DANGER action goes to its confirmation page, where the page has
 *    one; a reversible action acts at once.  The row does not change where
 *    an action goes or how: the caller gives the address and the method.
 *
 * A row:
 *
 *   AxisWebActionRow *row = axis_web_action_row_new(request);
 *
 *   axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, change, "Change");
 *   axis_web_action_row_post(row, AXIS_WEB_ACTION_PLAIN, test, "Send a test");
 *   axis_web_action_row_link(row, AXIS_WEB_ACTION_DANGER, ask, "Remove");
 *   add(cell, axis_web_action_row_end(row));
 *
 * makes <div class="actions"> with the link "Change" drawn as a button, a
 * post form with the session's CSRF token and the button "Send a test",
 * and the link "Remove" in the warning colour, last and apart.  Main loop.
 */

#ifndef AXIS_WEB_ACTION_ROW_H
#define AXIS_WEB_ACTION_ROW_H

#include <glib.h>
#include <htmx-glib.h>

G_BEGIN_DECLS

/**
 * AxisWebActionKind:
 * @AXIS_WEB_ACTION_PLAIN: outlined: an action that is not the main one
 * @AXIS_WEB_ACTION_MAIN: filled: the one main action of a page or card
 * @AXIS_WEB_ACTION_DANGER: outlined in the warning colour: it deletes, or
 *   cannot be undone; always last in its row
 */
typedef enum
{
	AXIS_WEB_ACTION_PLAIN,
	AXIS_WEB_ACTION_MAIN,
	AXIS_WEB_ACTION_DANGER
} AxisWebActionKind;

typedef struct _AxisWebActionRow AxisWebActionRow;

/*
 * A row with no action yet.  @request (nullable when the row has no post)
 * gives the session's CSRF token to every post of the row.
 */
AxisWebActionRow *
axis_web_action_row_new(HtmxRequest *request);

/*
 * Draws the links and buttons the row makes from now on in the small box
 * (class "button-small"), for a dense list; a table's row is small by
 * itself.
 */
void
axis_web_action_row_set_small(AxisWebActionRow *self);

/* A link to @href, drawn as a button of @kind, labelled @label. */
void
axis_web_action_row_link(
	AxisWebActionRow  *self,
	AxisWebActionKind  kind,
	const gchar       *href,
	const gchar       *label
);

/*
 * A form that posts to @action with the session's CSRF token, and its
 * button of @kind labelled @label.
 *
 * Returns: (transfer none): the form, to add hidden fields to
 */
HtmxNode *
axis_web_action_row_post(
	AxisWebActionRow  *self,
	AxisWebActionKind  kind,
	const gchar       *action,
	const gchar       *label
);

/*
 * @node (transfer full), made by the page: a disclosure that confirms, a
 * button that cannot be pressed while its work is in hand, a form with a
 * field.  @kind places it (a DANGER one last); the node keeps its own look,
 * which the page gives it by axis_web_action_class().
 */
void
axis_web_action_row_add(
	AxisWebActionRow  *self,
	AxisWebActionKind  kind,
	gpointer           node
);

/* Whether nothing was added to the row. */
gboolean
axis_web_action_row_is_empty(const AxisWebActionRow *self);

/*
 * The row: a <div class="actions"> with the actions in the order given and
 * the DANGER ones after them.  Frees @self.
 *
 * Returns: (transfer full): the row
 */
HtmxNode *
axis_web_action_row_end(AxisWebActionRow *self);

/* Frees a row that is not wanted after all, and every action in it. */
void
axis_web_action_row_free(AxisWebActionRow *self);

/*
 * The class of a <button> of @kind ("button-primary", "button-danger"), or
 * %NULL for PLAIN: for axis_web_auth_button() where a page makes a button
 * outside a row (a form's own Save) or for axis_web_action_row_add().
 */
const gchar *
axis_web_action_class(AxisWebActionKind kind);

/*
 * A link to @href drawn as a button of @kind, outside a row: a page's one
 * link that is an action, such as "Add a destination" under a table.
 *
 * Returns: (transfer full): the <a>
 */
HtmxNode *
axis_web_action_link_new(
	AxisWebActionKind  kind,
	const gchar       *href,
	const gchar       *label
);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisWebActionRow, axis_web_action_row_free)

G_END_DECLS

#endif /* AXIS_WEB_ACTION_ROW_H */
