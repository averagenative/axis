/*
 * axis-meta-json.h - reading the fields of a provider's JSON answer into the
 * metadata model's cleaned values, for every provider's parser
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Each reader takes what an answer says only in the form it should be in,
 * and leaves anything else out (%NULL or 0): a field missing, null, of the
 * wrong type, out of range or not clean text.  GLib only (and the GLib-only
 * JSON reader of probe/axis-probe-json.h), no I/O: the fuzz targets of the
 * providers' parsers read through it.
 */

#ifndef AXIS_META_JSON_H
#define AXIS_META_JSON_H

#include <glib.h>

#include "meta/axis-meta-provider.h"
#include "probe/axis-probe-json.h"

G_BEGIN_DECLS

/* Fails with %AXIS_META_ERROR_UNREADABLE: "<label>'s answer cannot be read:
 * <why>".  Returns: %FALSE */
gboolean
axis_meta_json_unreadable(
	const gchar  *label,
	GError      **error,
	const gchar  *why
);

/**
 * axis_meta_json_parse:
 * @label: the provider's name for people, for the message
 *
 * Returns: (transfer full) (nullable): the answer, when it is JSON whose
 *   root is an object; otherwise %NULL with %AXIS_META_ERROR_UNREADABLE
 */
AxisJsonDoc *
axis_meta_json_parse(
	const gchar  *label,
	const gchar  *data,
	gsize         length,
	GError      **error
);

/* A string member, cleaned (axis_meta_clean_text()) and cut to @max_chars. */
gchar *
axis_meta_json_text(
	const AxisJsonNode *object,
	const gchar        *name,
	guint               max_chars
);

/* A whole number member within [@min, @max], else 0.  Only a number counts:
 * a string that holds one is not. */
gint
axis_meta_json_int(
	const AxisJsonNode *object,
	const gchar        *name,
	gint64              min,
	gint64              max
);

/* "YYYY-MM-DD", alone or as the start of a date and time ("...T00:00:00Z"),
 * when it is a real date within the years believed; else %NULL. */
gchar *
axis_meta_json_date_of(const gchar *text);

/* A date member, as axis_meta_json_date_of(). */
gchar *
axis_meta_json_date(
	const AxisJsonNode *object,
	const gchar        *name
);

/* The year of a date "YYYY-...", when it is one believed; else 0. */
gint
axis_meta_json_year_of(const gchar *date);

/* ── A GraphQL answer's errors ──────────────────────────────────── */

/* The start of the reason of an answer refused because Axis's question no
 * longer fits the provider's schema: "Axis's question no longer fits
 * <label>: <its message>". */
#define AXIS_META_GRAPHQL_SCHEMA_WHY "Axis's question no longer fits "

/* The most characters of a provider's own message that are kept. */
#define AXIS_META_GRAPHQL_MESSAGE_MAX_CHARS 200

/**
 * axis_meta_json_graphql_refused:
 * @label: the provider's name for people
 * @root: the answer's top object
 *
 * Whether a GraphQL answer says the question was not answered: a list
 * "errors" that is not empty (null or an empty list is none).  Its first
 * error decides, by its message and its extensions.code: a code that says
 * the question does not fit the schema (GraphQL's or Hasura's
 * "validation-failed" and "parse-failed", and "not-supported") fails with
 * %AXIS_META_ERROR_UNREADABLE, "<label>'s answer cannot be read: Axis's
 * question no longer fits <label>: <message>"; any other error (a time-out,
 * a database error, throttling, no code at all) is the provider not
 * answering, %AXIS_META_ERROR_UNAVAILABLE, as a 5xx is.  A list of errors
 * that cannot be read is %AXIS_META_ERROR_UNREADABLE.  The message kept is
 * cleaned (valid UTF-8, no control characters) and cut to
 * %AXIS_META_GRAPHQL_MESSAGE_MAX_CHARS; the code to letters, digits and "-".
 *
 * Returns: %TRUE when it has errors (*@error then says what they mean)
 */
gboolean
axis_meta_json_graphql_refused(
	const gchar         *label,
	const AxisJsonNode  *root,
	GError             **error
);

/* The same for an answer as it came: %FALSE, with *@error, when it is JSON
 * whose top object has errors (axis_meta_json_graphql_refused()); %TRUE for
 * any other answer, which its reader reads (an answer that is not JSON is
 * the reader's to refuse).  Parses only an answer that holds "errors". */
gboolean
axis_meta_json_graphql_answered(
	const gchar  *label,
	const gchar  *data,
	gsize         length,
	GError      **error
);

G_END_DECLS

#endif /* AXIS_META_JSON_H */
