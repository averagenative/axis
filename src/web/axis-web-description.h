/*
 * axis-web-description.h - a provider's long description on a page
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Hardcover's descriptions carry Markdown's marks of emphasis.  They are
 * read into elements here, and every word of the text is set as text, which
 * htmx-glib escapes: nothing a provider wrote reaches a page as markup.
 */

#ifndef AXIS_WEB_DESCRIPTION_H
#define AXIS_WEB_DESCRIPTION_H

#include <glib.h>
#include <htmx-glib.h>

G_BEGIN_DECLS

/* A description longer than this many characters (about six lines of the
 * page's text) is folded. */
#define AXIS_WEB_DESCRIPTION_FOLD_CHARS 600

/**
 * axis_web_description_add_text:
 * @parent: the element to add to
 * @text: a provider's text
 *
 * Adds @text to @parent.  "**words**" and "__words__" become <strong>,
 * "*words*" and "_words_" <em>, "***words***" both; one may stand in
 * another.  A mark opens before a character that is no space and closes
 * after one, an underscore not within a word, and a run of more than three
 * is no mark.  A mark with no partner is printed as it is, and nothing else
 * of Markdown is read.
 */
void
axis_web_description_add_text(
	HtmxNode    *parent,
	const gchar *text
);

/**
 * axis_web_description_new:
 * @text: a provider's description
 *
 * The description as the first part of a card.  A long one is cut after six
 * lines by the stylesheet, with a "Show all" that needs no script (a
 * <details> of its own, before the text it opens).  The whole text is in the
 * page either way.
 *
 * Returns: (transfer full): the element
 */
HtmxNode *
axis_web_description_new(const gchar *text);

/**
 * axis_web_description_heading_has:
 * @heading: a title as a page's heading shows it
 * @subtitle: (nullable): its subtitle
 *
 * Returns: whether @heading ends with @subtitle, whole words of it, compared
 *   without case and without the punctuation around them
 */
gboolean
axis_web_description_heading_has(
	const gchar *heading,
	const gchar *subtitle
);

G_END_DECLS

#endif /* AXIS_WEB_DESCRIPTION_H */
