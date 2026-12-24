/*
 * axis-test-actions.h - the rule of a row of actions, checked of a page
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Spec (web-shell): "A row of actions has one look and one order".  A row of
 * actions is an element whose class is "actions" or ends in "-actions" (a
 * film's, a season's, a job's; not "title-actions", the area of a title's
 * page that holds its state and its rows), the one-step add ("quick-add"),
 * or a table cell of the actions or controls column.  What can be pressed
 * in it is a link (but a state's mark that is one, "mark-link"), a button,
 * or the summary of a disclosure that confirms (.film-confirm).  The rule,
 * as markup:
 *
 *  1. In a row that has a button, every link has the class "button": it is
 *     drawn as one.  No row mixes a bare link with buttons.
 *  2. What deletes, or cannot be undone, carries the class "button-danger"
 *     (a disclosure: .film-confirm-danger), and nothing that is not
 *     dangerous comes after it in its row.  What deletes is told by its
 *     label (axis_test_actions_label_is_destructive()).
 *  3. A card (an element of class "card", or a title's card in a list of
 *     titles, "title-card") holds at most one main button (class
 *     "button-primary").
 *  4. What edits the thing comes first: in a row, a link to the page's
 *     settings card ("#settings") is its first action.  Its label is not
 *     checked: it may be named for the card ("Movie settings"), the
 *     owner's exception to a label being a verb.
 *  5. The line of a title's state (.film-state-line, .series-profile-line)
 *     holds its mark and its words, and no link to a card of the same page
 *     ("#..."): that action is a button in the row of actions under it.
 *
 * Every whole page that a web test fetches with axis_test_web_request() is
 * checked: a page that breaks the rule fails the test, naming the page,
 * the rule and the row.
 */

#ifndef AXIS_TEST_ACTIONS_H
#define AXIS_TEST_ACTIONS_H

#include <glib.h>

G_BEGIN_DECLS

/*
 * Whether @label (a pressable's text) names an action that deletes or cannot
 * be undone: one that starts with "Remove", "Delete", "Block and delete",
 * "Cancel the run" and the like (the list is in the source).
 */
gboolean
axis_test_actions_label_is_destructive(const gchar *label);

/*
 * The breaks of the rule in @html, one line each ("rule: what, in row
 * <class>"), or %NULL when it holds.
 */
gchar *
axis_test_actions_find(const gchar *html);

/* Fails the test when @html breaks the rule, naming @path. */
void
axis_test_actions_assert(
	const gchar *path,
	const gchar *html
);

G_END_DECLS

#endif /* AXIS_TEST_ACTIONS_H */
