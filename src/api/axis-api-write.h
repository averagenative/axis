/*
 * axis-api-write.h - every answer of the API is checked against its schema
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-automation-api, slice A1, task 1.5; design.md section 5, "The
 * writers".)  An answer is a json-glib tree that the operation's handler
 * builds; before it is sent, it is checked here against the schema of the
 * operation (api/axis-api-ops.h).  A member the schema does not define, a
 * member it defines that is missing, a value of another type, a word that
 * is not in a closed list, or a time not written as the API writes times,
 * is an internal error: the gate answers 500 "internal" and writes the
 * problem to the log, in every build.  So an answer never differs from its
 * description.
 *
 * Tests use the same check on every answer they receive.
 *
 * Pure: no I/O.
 */

#ifndef AXIS_API_WRITE_H
#define AXIS_API_WRITE_H

#include <glib.h>
#include <json-glib/json-glib.h>

#include "api/axis-api-ops.h"

G_BEGIN_DECLS

/**
 * axis_api_check_answer:
 * @schema: the operation's answer, or the error schema
 * @node: the answer
 * @problem: (out) (optional) (transfer full): what is wrong, naming the
 *   member by its path ("profile.definition")
 *
 * Returns: %TRUE when @node is an object exactly of @schema
 */
gboolean
axis_api_check_answer(
	const AxisApiSchema  *schema,
	JsonNode             *node,
	gchar               **problem
);

/* Whether @text is a time as the API writes it: 2026-11-28T14:03:07Z. */
gboolean
axis_api_time_valid(const gchar *text);

G_END_DECLS

#endif /* AXIS_API_WRITE_H */
