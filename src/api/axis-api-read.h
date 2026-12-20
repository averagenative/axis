/*
 * axis-api-read.h - the API's one strict reader of a request's input
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-automation-api, slice A1, task 1.4; design.md section 4, "Input".)
 * Reads any operation's path identifiers, raw query string and body by its
 * table of parameters (api/axis-api-ops.h), so that no operation has parsing
 * code of its own:
 *
 *  - a name the operation does not define, in the query or the body, is
 *    refused ("unknown-member", naming it);
 *  - a name given twice is refused ("invalid", naming it);
 *  - a value of another JSON type (a number in a string, 0 for false), out
 *    of its bounds, not one of its words, or missing when required, is
 *    refused ("invalid", naming it);
 *  - the query is percent-decoded here, strictly ('+' is a space; a broken
 *    escape, bytes that are not UTF-8 and control characters are refused);
 *  - a body is one JSON object of at most %AXIS_API_MAX_BODY bytes, read by
 *    the bounded reader of probe/axis-probe-json.h; an empty body is an
 *    empty object.
 *
 * GLib only, no I/O: read by the fuzz target tests/fuzz/fuzz-api-request.c.
 */

#ifndef AXIS_API_READ_H
#define AXIS_API_READ_H

#include <glib.h>

#include "api/axis-api-ops.h"

G_BEGIN_DECLS

#define AXIS_API_MAX_BODY  (16 * 1024)
#define AXIS_API_MAX_QUERY 2048

typedef struct _AxisApiInput AxisApiInput;

/* Why the input was refused. */
typedef struct
{
	const gchar *error;	/* "invalid" or "unknown-member" */
	gchar       *field;	/* the name at fault; nullable */
	gchar       *message;	/* Axis's sentence; never quotes the input */
} AxisApiReadError;

void
axis_api_read_error_clear(AxisApiReadError *error);

G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC(AxisApiReadError, axis_api_read_error_clear)

/**
 * axis_api_read:
 * @op: the operation
 * @path_values: (nullable): its path identifiers as matched, by name
 *   (axis_api_operation_match())
 * @raw_query: (nullable): the query string as sent, not decoded
 * @body: (nullable): a POST's body
 * @length: its length
 * @error: (out caller-allocates): why it was refused; zeroed by the caller
 *   before its first use (what an earlier call left there is freed)
 *
 * Returns: (transfer full) (nullable): the input, or %NULL with @error set
 */
AxisApiInput *
axis_api_read(
	const AxisApiOperation *op,
	GHashTable             *path_values,
	const gchar            *raw_query,
	const gchar            *body,
	gsize                   length,
	AxisApiReadError       *error
);

void
axis_api_input_free(AxisApiInput *input);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisApiInput, axis_api_input_free)

gboolean
axis_api_input_has(
	const AxisApiInput *input,
	const gchar        *name
);

gboolean
axis_api_input_integer(
	const AxisApiInput *input,
	const gchar        *name,
	gint64             *value
);

gboolean
axis_api_input_boolean(
	const AxisApiInput *input,
	const gchar        *name,
	gboolean           *value
);

/* A STRING, WORD or DOCUMENT (as JSON text), or %NULL. */
const gchar *
axis_api_input_text(
	const AxisApiInput *input,
	const gchar        *name
);

/* An ARRAY of INTEGER or ID, or %NULL. */
GArray *
axis_api_input_ids(
	const AxisApiInput *input,
	const gchar        *name
);

/* An ARRAY of WORD, or %NULL. */
const gchar *const *
axis_api_input_words(
	const AxisApiInput *input,
	const gchar        *name
);

/**
 * axis_api_percent_decode:
 * @text: a part of a query string, as sent
 * @length: its length
 *
 * Returns: (transfer full) (nullable): the text, or %NULL for a broken
 *   escape, bytes that are not UTF-8, a NUL or another control character
 */
gchar *
axis_api_percent_decode(
	const gchar *text,
	gsize        length
);

G_END_DECLS

#endif /* AXIS_API_READ_H */
