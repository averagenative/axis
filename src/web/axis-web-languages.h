/*
 * axis-web-languages.h - a list of languages chosen by name, one row for
 * each language
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The lists of languages (Region and language, the languages wanted in movie
 * and TV releases, Discover's first languages, a quality profile's own audio
 * languages) are stored as two-letter codes.  A person chooses them by name:
 * one select for each row, "First language", "Second language" and so on,
 * the order of the rows the order of preference, with no JavaScript.  The
 * rows are posted as <name>.1, <name>.2 and so on.
 */

#ifndef AXIS_WEB_LANGUAGES_H
#define AXIS_WEB_LANGUAGES_H

#include <htmx-glib.h>

G_BEGIN_DECLS

/* The fewest rows shown. */
#define AXIS_WEB_LANGUAGES_MIN_ROWS 4

/* The most rows read from a form. */
#define AXIS_WEB_LANGUAGES_MAX_ROWS 16

/* How many rows to show for @n_chosen languages, when at most @max may be
 * kept: one more than are set, at least four, at most @max. */
guint
axis_web_languages_row_count(
	guint n_chosen,
	guint max
);

/*
 * The rows, in a div: for each, a label ("First language") and a select of
 * the language names in alphabetical order, the chosen one selected.  Every
 * row but a required first one starts with "None".  A chosen code that Axis
 * has no name for is kept, shown as its code.
 *
 * @name: the field name; the rows are @name.1, @name.2 ...
 * @id: the id of the first row's select; the others follow as @id-2 ...
 * @chosen: (nullable): the codes chosen, in order, ended by %NULL
 * @max: the most rows
 * @first_required: the first row has no "None" and the browser asks for it
 * @described_by: (nullable): the id of the help text of the whole
 */
HtmxNode *
axis_web_languages_rows(
	const gchar        *name,
	const gchar        *id,
	const gchar *const *chosen,
	guint               max,
	gboolean            first_required,
	const gchar        *described_by
);

/* The codes of a text of codes, one on a line or separated by commas, each
 * once, as they are stored; an empty strv for none.  Free with
 * g_strfreev(). */
gchar **
axis_web_languages_split(const gchar *text);

/* One posted value of the form, or %NULL. */
typedef const gchar *(*AxisWebLanguagesGet)(
	const gchar *field,
	gpointer     user_data
);

/*
 * Reads the rows @name.1 ... of a form.  Returns %FALSE when the form has
 * none of them (the caller reads the field as before).  Otherwise the codes
 * of the rows in order, an empty row left out and a language that is named
 * twice counted once, are in @codes (a new strv).  A code that is not in
 * the list Axis offers is refused, unless it is one of @stored (a code
 * that was stored before and is posted back): @reason is then set to the
 * words to show, and @codes holds the others.
 */
gboolean
axis_web_languages_read(
	const gchar         *name,
	const gchar *const  *stored,
	AxisWebLanguagesGet  get,
	gpointer             user_data,
	gchar             ***codes,
	gchar              **reason
);

G_END_DECLS

#endif /* AXIS_WEB_LANGUAGES_H */
