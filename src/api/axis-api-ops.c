/*
 * axis-api-ops.c - the API's one table
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Every operation is an entry of ops[] below; every schema an answer can
 * have is a static AxisApiSchema of this file or of the file of its area.
 * See api/axis-api-ops.h for what is made from the table, and the rules the
 * tests hold it to.
 */

#include "api/axis-api-ops.h"

#include <string.h>

#include "api/axis-api-private.h"

/* ── Errors every operation can answer ─────────────────────────── */

static const AxisApiErrorUse common_errors[] = {
	{ 400, "token-in-address", "The request's address holds an API token. That token is revoked." },
	{ 401, "unauthorized", "No token, a token that is not an API token, a revoked one, or one whose maker may not act "
		"now." },
	{ 401, "token-expired", "The token's time is over." },
	{ 403, "browser", "The request carries what a browser sends (Cookie, Origin or Sec-Fetch-Site)." },
	{ 403, "portal-address", "The request comes from, or for, one of the request portal's addresses." },
	{ 404, "not-found", "No such operation, or no such object." },
	{ 405, "method", "A method the path does not take." },
	{ 429, "throttled", "Too many wrong tokens from this address." },
	{ 429, "token-limit", "The token's budget for a minute is spent." },
	{ 503, "busy", "The daemon does not hold its database, or the API's queue is full." },
	{ 500, "internal", "A fault of Axis; the log has it." },
	{ 0, NULL, NULL }
};

const AxisApiErrorUse *
axis_api_common_errors(void)
{
	return common_errors;
}

static const AxisApiMember error_members[] = {
	{ "error", AXIS_API_TYPE_WORD, 0, NULL, TRUE, NULL, 0, "A word that says what is wrong, stable in v1." },
	{ "message", AXIS_API_TYPE_STRING, 0, NULL, FALSE, NULL, 0, "Axis's own sentence. It never quotes the input or "
		"text from outside Axis." },
	{ "field", AXIS_API_TYPE_STRING, AXIS_API_NULLABLE, NULL, FALSE, NULL, 0, "The parameter or member at fault." },
	{ "wait", AXIS_API_TYPE_INTEGER, AXIS_API_NULLABLE, NULL, FALSE, NULL, 0, "Seconds to wait before trying again; "
		"also sent as Retry-After." },
	{ "id", AXIS_API_TYPE_ID, AXIS_API_NULLABLE, NULL, FALSE, NULL, 0, "The object an error refers to, such as the "
		"profile that exists already." },
	{ NULL }
};

static const AxisApiSchema error_schema = {
	"Error", "Every refusal and failure of the API.", error_members
};

const AxisApiSchema *
axis_api_error_schema(void)
{
	return &error_schema;
}

/* ── The API itself ───────────────────────────────────────────── */

static const gchar *const scope_words[] = { "read", "act", "replace", "add", NULL };

static const AxisApiMember token_members[] = {
	{ "id", AXIS_API_TYPE_ID, 0, NULL, FALSE, NULL, 0, "The token's number." },
	{ "name", AXIS_API_TYPE_STRING, 0, NULL, FALSE, NULL, 0, "The name its maker gave it." },
	{ "scope", AXIS_API_TYPE_WORD, 0, scope_words, FALSE, NULL, 0, "\"read\": GET operations only. \"act\": GET and "
		"POST operations, except those that replace originals or add titles. \"replace\": what act may call, and "
		"also proving a profile, accepting a folder's verdict and starting a run that replaces originals. \"add\" "
		"(since 1.2): GET operations, add_movie and add_series, and since 1.3 add_book and add_album, and nothing "
		"else." },
	{ "maker", AXIS_API_TYPE_STRING, 0, NULL, FALSE, NULL, 0, "The administrator the token acts as." },
	{ "actor", AXIS_API_TYPE_STRING, 0, NULL, FALSE, NULL, 0, "What histories and the audit log say acted: "
		"\"<maker> via API (<name>)\"." },
	{ "created_at", AXIS_API_TYPE_TIME, 0, NULL, FALSE, NULL, 0, "When it was made." },
	{ "expires_at", AXIS_API_TYPE_TIME, AXIS_API_NULLABLE, NULL, FALSE, NULL, 0, "When it ends; null when it does not." },
	{ "calls_a_minute", AXIS_API_TYPE_INTEGER, 0, NULL, FALSE, NULL, 0, "How many calls a minute the token may make." },
	{ NULL }
};

static const AxisApiSchema token_schema = {
	"Token", "The token a request presented.", token_members
};

static const AxisApiMember token_answer_members[] = {
	{ "token", AXIS_API_TYPE_OBJECT, 0, NULL, FALSE, &token_schema, 0, "The token." },
	{ NULL }
};

const AxisApiSchema axis_api_schema_token_answer = {
	"TokenAnswer", "The answer of get_token.", token_answer_members
};

static const AxisApiMember openapi_members[] = {
	{ NULL }
};

/* get_openapi answers with the description itself, which is written from
 * this table and is not checked against a schema. */
static const AxisApiSchema openapi_schema = {
	"OpenApi", "The OpenAPI 3.1 description of this API.", openapi_members
};

#include "api/axis-api-ops-conversions.inc"
#include "api/axis-api-ops-titles.inc"

static const AxisApiOperation ops[] = {
	{
		"get_token", AXIS_API_GET, "/api/v1/token", AXIS_API_SCOPE_READ, "The API itself",
		"Read the token this request presents.",
		"Says which token the request presents, what it may do, whom it acts as and when it ends. Call it first "
		"to check that a token works. It reads nothing but the token.",
		"reads", NULL, 200, &axis_api_schema_token_answer, NULL,
		"", "/api/v1/token",
		"{\"token\": {\"id\": 3, \"name\": \"home-agent\", \"scope\": \"act\", \"maker\": \"alice\", "
		"\"actor\": \"alice via API (home-agent)\", \"created_at\": \"2031-03-01T09:30:00Z\", "
		"\"expires_at\": \"2031-05-30T09:30:00Z\", \"calls_a_minute\": 300}}",
		"get_openapi, to learn every operation.",
		axis_api_op_get_token
	},
	{
		"get_openapi", AXIS_API_GET, "/api/v1/openapi.json", AXIS_API_SCOPE_READ, "The API itself",
		"Read the OpenAPI 3.1 description of this API.",
		"Answers with the OpenAPI 3.1 description of every operation this Axis has, written from the same table "
		"that makes the routes, so it cannot differ from what Axis does. Point an agent or a client generator at "
		"it. Text that comes from outside Axis is marked x-axis-untrusted.",
		"reads", NULL, 200, &openapi_schema, NULL,
		"", "/api/v1/openapi.json",
		"{\"openapi\": \"3.1.0\", \"info\": {\"title\": \"Axis API\", \"version\": \"1.3\"}, \"paths\": {}}",
		"Any operation it lists.",
		axis_api_op_get_openapi
	},
	AXIS_API_CONVERSION_OPS,
	AXIS_API_TITLE_OPS
};

const AxisApiOperation *
axis_api_operations(guint *n)
{
	if (n != NULL)
		*n = G_N_ELEMENTS(ops);
	return ops;
}

const AxisApiOperation *
axis_api_operation_by_id(const gchar *id)
{
	guint i;

	for (i = 0; id != NULL && i < G_N_ELEMENTS(ops); i++) {
		if (strcmp(ops[i].id, id) == 0)
			return &ops[i];
	}
	return NULL;
}

const gchar *
axis_api_method_name(AxisApiMethod method)
{
	return method == AXIS_API_POST ? "POST" : "GET";
}

gboolean
axis_api_operation_destructive(const AxisApiOperation *op)
{
	return op != NULL && op->effects != NULL && strstr(op->effects, "delete") != NULL;
}

const gchar *
axis_api_scope_name(AxisApiScope scope)
{
	switch (scope) {
	case AXIS_API_SCOPE_ADD:
		return "add";
	case AXIS_API_SCOPE_REPLACE:
		return "replace";
	case AXIS_API_SCOPE_ACT:
		return "act";
	case AXIS_API_SCOPE_READ:
	default:
		return "read";
	}
}

gboolean
axis_api_scope_allows(
	AxisApiScope token,
	AxisApiScope needed
){
	switch (needed) {
	case AXIS_API_SCOPE_READ:
		return TRUE;
	case AXIS_API_SCOPE_ACT:
		return token == AXIS_API_SCOPE_ACT || token == AXIS_API_SCOPE_REPLACE;
	case AXIS_API_SCOPE_REPLACE:
	case AXIS_API_SCOPE_ADD:
		return token == needed;
	default:
		return FALSE;
	}
}

/* Whether @path matches @pattern; the identifiers' values into @values. */
static gboolean
path_matches(
	const gchar *pattern,
	const gchar *path,
	GHashTable  *values
){
	g_auto(GStrv) want = g_strsplit(pattern, "/", -1);
	g_auto(GStrv) have = g_strsplit(path, "/", -1);
	guint i;

	if (g_strv_length(want) != g_strv_length(have))
		return FALSE;
	for (i = 0; want[i] != NULL; i++) {
		gsize n = strlen(want[i]);

		if (n > 2 && want[i][0] == '{' && want[i][n - 1] == '}') {
			const gchar *p;

			if (*have[i] == '\0' || strlen(have[i]) > 16)
				return FALSE;
			for (p = have[i]; *p != '\0'; p++) {
				if (!g_ascii_isdigit(*p))
					return FALSE;
			}
			if (values != NULL)
				g_hash_table_insert(values, g_strndup(want[i] + 1, n - 2), g_strdup(have[i]));
		} else if (strcmp(want[i], have[i]) != 0) {
			return FALSE;
		}
	}
	return TRUE;
}

const AxisApiOperation *
axis_api_operation_match(
	const gchar    *path,
	AxisApiMethod   method,
	GHashTable    **path_values,
	gboolean       *other_method
){
	guint i;

	if (path_values != NULL)
		*path_values = NULL;
	if (other_method != NULL)
		*other_method = FALSE;
	if (path == NULL)
		return NULL;
	for (i = 0; i < G_N_ELEMENTS(ops); i++) {
		g_autoptr(GHashTable) values = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);

		if (!path_matches(ops[i].path, path, values))
			continue;
		if (ops[i].method != method) {
			if (other_method != NULL)
				*other_method = TRUE;
			continue;
		}
		if (path_values != NULL)
			*path_values = g_steal_pointer(&values);
		return &ops[i];
	}
	return NULL;
}

/* ── The table's rules ────────────────────────────────────────── */

static gboolean
blank(const gchar *text)
{
	return text == NULL || *text == '\0';
}

/* Names that would let an input name a path, an address, an indexer, a
 * download client or a file. */
static gboolean
forbidden_name(const gchar *name)
{
	static const gchar *const parts[] = {
		"path", "url", "uri", "address", "host", "file_name", "filename", "folder", "directory", "indexer",
		"client", "download_client", NULL
	};
	guint i;

	for (i = 0; parts[i] != NULL; i++) {
		if (strstr(name, parts[i]) != NULL)
			return TRUE;
	}
	return FALSE;
}

static void
check_schema(
	GPtrArray           *problems,
	const gchar         *op,
	const AxisApiSchema *schema,
	guint                depth
){
	const AxisApiMember *m;

	if (schema == NULL || depth > 8)
		return;
	if (blank(schema->description))
		g_ptr_array_add(problems, g_strdup_printf("%s: the schema %s has no description", op, schema->name));
	for (m = schema->members; m != NULL && m->name != NULL; m++) {
		if (blank(m->description))
			g_ptr_array_add(problems, g_strdup_printf("%s: the member %s of %s has no description", op, m->name,
				schema->name));
		if ((m->type == AXIS_API_TYPE_WORD || (m->type == AXIS_API_TYPE_ARRAY && m->item_type == AXIS_API_TYPE_WORD))
		    && !m->open && m->words == NULL)
			g_ptr_array_add(problems, g_strdup_printf("%s: the member %s of %s is a closed list without words", op,
				m->name, schema->name));
		if (m->type == AXIS_API_TYPE_OBJECT || (m->type == AXIS_API_TYPE_ARRAY && m->item_type == AXIS_API_TYPE_OBJECT))
			check_schema(problems, op, m->object, depth + 1);
	}
}

GPtrArray *
axis_api_table_problems(
	const AxisApiOperation *table,
	guint                   n
){
	GPtrArray *problems = g_ptr_array_new_with_free_func(g_free);
	guint i;

	for (i = 0; i < n; i++) {
		const AxisApiOperation *op = &table[i];
		const AxisApiParam *p;
		guint j;

		if (blank(op->id)) {
			g_ptr_array_add(problems, g_strdup_printf("operation %u has no id", i));
			continue;
		}
		for (j = 0; j < i; j++) {
			if (strcmp(table[j].id, op->id) == 0 ||
			    (strcmp(table[j].path, op->path) == 0 && table[j].method == op->method))
				g_ptr_array_add(problems, g_strdup_printf("%s: its id or its method and path are another "
					"operation's", op->id));
		}
		if ((op->method == AXIS_API_GET) != (op->scope == AXIS_API_SCOPE_READ))
			g_ptr_array_add(problems, g_strdup_printf("%s: its scope does not follow its method (GET is read, POST "
				"is act, replace or add)", op->id));
		if (!g_str_has_prefix(op->path, AXIS_API_PREFIX))
			g_ptr_array_add(problems, g_strdup_printf("%s: its path is not under %s", op->id, AXIS_API_PREFIX));
		if (blank(op->area))
			g_ptr_array_add(problems, g_strdup_printf("%s: it has no area", op->id));
		if (blank(op->summary))
			g_ptr_array_add(problems, g_strdup_printf("%s: it has no summary", op->id));
		if (blank(op->description))
			g_ptr_array_add(problems, g_strdup_printf("%s: it has no description", op->id));
		if (blank(op->effects))
			g_ptr_array_add(problems, g_strdup_printf("%s: it has no effects", op->id));
		if (op->example_request == NULL || blank(op->example_path))
			g_ptr_array_add(problems, g_strdup_printf("%s: it has no example request", op->id));
		if (blank(op->example_answer))
			g_ptr_array_add(problems, g_strdup_printf("%s: it has no example answer", op->id));
		if (blank(op->next))
			g_ptr_array_add(problems, g_strdup_printf("%s: it does not say what to call next", op->id));
		if (op->answer == NULL)
			g_ptr_array_add(problems, g_strdup_printf("%s: it has no answer schema", op->id));
		if (op->status != 200 && op->status != 201)
			g_ptr_array_add(problems, g_strdup_printf("%s: its status of success is not 200 or 201", op->id));
		if (op->handler == NULL)
			g_ptr_array_add(problems, g_strdup_printf("%s: it has no handler", op->id));
		check_schema(problems, op->id, op->answer, 0);
		for (p = op->params; p != NULL && p->name != NULL; p++) {
			g_autofree gchar *slot = g_strdup_printf("{%s}", p->name);

			if (blank(p->description))
				g_ptr_array_add(problems, g_strdup_printf("%s: the parameter %s has no description", op->id, p->name));
			if (forbidden_name(p->name))
				g_ptr_array_add(problems, g_strdup_printf("%s: the parameter %s is of a forbidden kind (a path, an "
					"address, an indexer, a client or a file)", op->id, p->name));
			if (p->type == AXIS_API_TYPE_TIME || p->type == AXIS_API_TYPE_NUMBER || p->type == AXIS_API_TYPE_OBJECT)
				g_ptr_array_add(problems, g_strdup_printf("%s: the parameter %s has a type an input cannot have", op->id,
					p->name));
			if (p->type == AXIS_API_TYPE_DOCUMENT && blank(p->document))
				g_ptr_array_add(problems, g_strdup_printf("%s: the document %s does not say where its rules are",
					op->id, p->name));
			if ((p->type == AXIS_API_TYPE_WORD || (p->type == AXIS_API_TYPE_ARRAY &&
			     p->item_type == AXIS_API_TYPE_WORD)) && p->words == NULL)
				g_ptr_array_add(problems, g_strdup_printf("%s: the parameter %s has no words", op->id, p->name));
			if (p->place == AXIS_API_IN_PATH && (p->type != AXIS_API_TYPE_ID || strstr(op->path, slot) == NULL))
				g_ptr_array_add(problems, g_strdup_printf("%s: the path parameter %s is not an identifier in its path",
					op->id, p->name));
			if (p->place == AXIS_API_IN_BODY && op->method != AXIS_API_POST)
				g_ptr_array_add(problems, g_strdup_printf("%s: a GET has a body member %s", op->id, p->name));
			if (p->place != AXIS_API_IN_BODY && (p->type == AXIS_API_TYPE_ARRAY || p->type == AXIS_API_TYPE_DOCUMENT))
				g_ptr_array_add(problems, g_strdup_printf("%s: the parameter %s is a list or an object outside the body",
					op->id, p->name));
		}
	}
	return problems;
}
