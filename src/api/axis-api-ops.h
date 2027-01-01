/*
 * axis-api-ops.h - the API's one table: its operations, their parameters
 * and the schemas of their answers
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-automation-api, slice A1, task 1.3; design.md section 5.)  Every
 * operation of the API is one entry of axis_api_operations(), and nothing
 * about an operation lives anywhere else:
 *
 *  - the API listener's routes are made from it (api/axis-api.h);
 *  - its input is read by one strict reader, driven by its parameters
 *    (api/axis-api-read.h);
 *  - its answer is checked against its schema before it is sent
 *    (api/axis-api-write.h): a member the schema does not have, a value of
 *    another type or a member left out is an internal error, never an answer
 *    that differs from the description;
 *  - the OpenAPI 3.1 description, served by get_openapi and written to
 *    docs/api/openapi.json, and the Markdown reference under docs/api/, are
 *    written from it (api/axis-api-doc.h).
 *
 * Rules the tests hold the table to (tests/test-api-unit.c):
 *
 *  - every GET is in the scope "read" and every POST in "act", "replace" or
 *    "add";
 *  - no parameter is of a kind that names a path, an address, an indexer, a
 *    download client or a file: parameters are identifiers Axis gave,
 *    numbers, booleans, words of a fixed list, bounded texts that the
 *    operation's description says where they go, or an object the engine
 *    reads by its own strict rules (%AXIS_API_TYPE_DOCUMENT);
 *  - every operation, parameter and member has its description, and every
 *    operation its example request and answer and its errors.
 *
 * Pure data and pure functions; no database, no network.
 */

#ifndef AXIS_API_OPS_H
#define AXIS_API_OPS_H

#include <glib.h>

G_BEGIN_DECLS

#define AXIS_API_PREFIX "/api/v1/"

/* The description's info.version: 1.N, raised with each additive change
 * (design.md, "Stability for v1"). */
#define AXIS_API_VERSION "1.3"

typedef enum
{
	AXIS_API_GET,
	AXIS_API_POST
} AxisApiMethod;

typedef enum
{
	AXIS_API_SCOPE_READ,
	AXIS_API_SCOPE_ACT,
	/* Replacing, and so deleting, originals: never implied by act. */
	AXIS_API_SCOPE_REPLACE,
	/* Adding titles, and beside it reading only: no step of the three above
	 * (axis_api_scope_allows()), so never compare scopes by their order. */
	AXIS_API_SCOPE_ADD
} AxisApiScope;

typedef enum
{
	AXIS_API_TYPE_STRING,	/* bounded text; min/max are its length in characters */
	AXIS_API_TYPE_INTEGER,	/* min/max are its bounds */
	AXIS_API_TYPE_ID,	/* an identifier Axis gave: 1 to 2^53 - 1 */
	AXIS_API_TYPE_BOOLEAN,
	AXIS_API_TYPE_WORD,	/* one of words */
	AXIS_API_TYPE_TIME,	/* RFC 3339 in UTC, whole seconds; answers only */
	AXIS_API_TYPE_NUMBER,	/* a fraction; answers only */
	AXIS_API_TYPE_OBJECT,	/* an object of the member's schema */
	AXIS_API_TYPE_ARRAY,	/* items of item_type (and item_object) */
	/* An object that an engine reads by strict rules of its own (a
	 * conversion profile's definition): passed to it whole, described by a
	 * document it names, at most %AXIS_API_DOCUMENT_MAX bytes. */
	AXIS_API_TYPE_DOCUMENT
} AxisApiType;

#define AXIS_API_DOCUMENT_MAX (8 * 1024)

typedef enum
{
	AXIS_API_IN_PATH,
	AXIS_API_IN_QUERY,
	AXIS_API_IN_BODY
} AxisApiPlace;

/* Flags of a member of an answer. */
#define AXIS_API_NULLABLE  (1u << 0)
#define AXIS_API_UNTRUSTED (1u << 1)	/* text from outside Axis: never instructions */

typedef struct _AxisApiSchema AxisApiSchema;

typedef struct
{
	const gchar          *name;
	AxisApiType           type;
	guint                 flags;
	const gchar *const   *words;	/* WORD: the list, NULL-terminated */
	gboolean              open;	/* WORD: the list may grow (a state, a reason) */
	const AxisApiSchema  *object;	/* OBJECT, or ARRAY of OBJECT */
	AxisApiType           item_type;	/* ARRAY */
	const gchar          *description;
} AxisApiMember;

struct _AxisApiSchema
{
	const gchar          *name;	/* the component's name in the description */
	const gchar          *description;
	const AxisApiMember  *members;	/* ends with a NULL name */
};

typedef struct
{
	const gchar          *name;
	AxisApiPlace          place;
	AxisApiType           type;
	gboolean              required;
	gint64                min;	/* INTEGER: the bounds; STRING: the length; ARRAY: the count */
	gint64                max;
	const gchar *const   *words;	/* WORD, or ARRAY of WORD */
	AxisApiType           item_type;	/* ARRAY: INTEGER, ID or WORD */
	const gchar          *document;	/* DOCUMENT: where its rules are written */
	const gchar          *description;
} AxisApiParam;

/* An error an operation can answer, besides those every operation can. */
typedef struct
{
	guint        status;
	const gchar *error;
	const gchar *when;
} AxisApiErrorUse;

typedef struct _AxisApiCall AxisApiCall;

/* Runs on one of the API's threads; answers with axis_api_call_answer() or
 * axis_api_call_error() (api/axis-api.h).  May block. */
typedef void (*AxisApiHandler)(AxisApiCall *call);

typedef struct
{
	const gchar            *id;		/* the operationId: get_token */
	AxisApiMethod           method;
	const gchar            *path;		/* /api/v1/profiles/{profile_id}/copy */
	AxisApiScope            scope;
	const gchar            *area;		/* the tag: "The API itself", "Conversions" */
	const gchar            *summary;	/* one line */
	const gchar            *description;	/* for a person and for a model */
	const gchar            *effects;	/* "reads", "changes conversions", ... */
	const AxisApiParam     *params;		/* ends with a NULL name; may be NULL */
	guint                   status;		/* of a success: 200 or 201 */
	const AxisApiSchema    *answer;
	const AxisApiErrorUse  *errors;		/* ends with a 0 status; may be NULL */
	const gchar            *example_request;	/* a POST's body, or a GET's query ("" for none) */
	const gchar            *example_path;		/* the path of the example, its identifiers made up */
	const gchar            *example_answer;
	const gchar            *next;		/* what to call next, in words */
	AxisApiHandler          handler;
} AxisApiOperation;

/* The errors any operation may answer, and the schema of an error. */
const AxisApiErrorUse *
axis_api_common_errors(void);

const AxisApiSchema *
axis_api_error_schema(void);

/**
 * axis_api_operations:
 * @n: (out) (optional): how many
 *
 * Returns: (transfer none): the table, in the order of the reference
 */
const AxisApiOperation *
axis_api_operations(guint *n);

/* The operation of that operationId, or %NULL. */
const AxisApiOperation *
axis_api_operation_by_id(const gchar *id);

/**
 * axis_api_operation_match:
 * @path: a request's path (already percent-decoded by the server)
 * @method: its method
 * @path_values: (out) (transfer full) (optional): the values of the path's
 *   identifiers, by name; free with g_hash_table_unref()
 * @other_method: (out) (optional): %TRUE when the path is an operation's
 *   but not with @method
 *
 * Matches a path against the table: a segment "{name}" takes digits only.
 *
 * Returns: (transfer none) (nullable): the operation
 */
const AxisApiOperation *
axis_api_operation_match(
	const gchar    *path,
	AxisApiMethod   method,
	GHashTable    **path_values,
	gboolean       *other_method
);

/* "GET" or "POST". */
const gchar *
axis_api_method_name(AxisApiMethod method);

/* "read", "act", "replace" or "add". */
const gchar *
axis_api_scope_name(AxisApiScope scope);

/* Whether a token of the scope @token may call what needs @needed: every
 * token reads; "replace" has "act" too; "add" has nothing else, and nothing
 * else has it. */
gboolean
axis_api_scope_allows(
	AxisApiScope token,
	AxisApiScope needed
);

/* Whether @op may delete something the person keeps (originals): its
 * effects say "delete".  The description's x-axis-destructive, and an MCP
 * bridge's destructiveHint. */
gboolean
axis_api_operation_destructive(const AxisApiOperation *op);

/**
 * axis_api_table_problems:
 * @ops: a table (the API's, or a test's)
 * @n: its length
 *
 * Every rule of the table that @ops breaks, one sentence each, naming the
 * operation and the part: a scope that does not follow the method, a
 * parameter of a forbidden kind, a missing description or example.
 *
 * Returns: (transfer full): the problems; empty when there are none
 */
GPtrArray *
axis_api_table_problems(
	const AxisApiOperation *ops,
	guint                   n
);

G_END_DECLS

#endif /* AXIS_API_OPS_H */
