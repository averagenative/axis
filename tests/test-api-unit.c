/*
 * test-api-unit.c - the API's one table, its strict reader, the check of
 * its answers, and the description and reference written from the table
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-automation-api, slice A1; add-conversion-api.)  No database, no
 * listener: what is pure is tested here, and tests/test-api.c tests the
 * listener with a database.
 */

#include <glib.h>
#include <json-glib/json-glib.h>
#include <string.h>

#include "api/axis-api-doc.h"
#include "api/axis-api-limits.h"
#include "api/axis-api-ops.h"
#include "api/axis-api-read.h"
#include "api/axis-api-tokens.h"
#include "api/axis-api-write.h"
#include "api/axis-api-private.h"
#include "core/axis-settings.h"
#include "transcode/axis-conversion.h"

/* ── The table ─────────────────────────────────────────────────── */

/* Every GET is read and every POST act; the table breaks none of its
 * rules (the scope, forbidden inputs, descriptions, examples). */
static void
test_table_rules(void)
{
	const AxisApiOperation *ops;
	g_autoptr(GPtrArray) problems = NULL;
	guint n;
	guint i;

	ops = axis_api_operations(&n);
	g_assert_cmpuint(n, >=, 15);
	for (i = 0; i < n; i++) {
		gboolean replaces = strcmp(ops[i].id, "prove_profile") == 0 ||
			strcmp(ops[i].id, "accept_folder_verdict") == 0;
		gboolean adds = strcmp(ops[i].id, "add_movie") == 0 || strcmp(ops[i].id, "add_series") == 0 ||
			strcmp(ops[i].id, "add_book") == 0 || strcmp(ops[i].id, "add_album") == 0;

		if (ops[i].method == AXIS_API_GET)
			g_assert_cmpint(ops[i].scope, ==, AXIS_API_SCOPE_READ);
		else
			g_assert_cmpint(ops[i].scope, ==, replaces ? AXIS_API_SCOPE_REPLACE : adds ? AXIS_API_SCOPE_ADD :
				AXIS_API_SCOPE_ACT);
	}
	problems = axis_api_table_problems(ops, n);
	for (i = 0; i < problems->len; i++)
		g_printerr("table: %s\n", (const gchar *)g_ptr_array_index(problems, i));
	g_assert_cmpuint(problems->len, ==, 0);
}

/* Every conversion setting is either one the API may change or one for the
 * Settings page only, so that a new one is placed on purpose; the programs'
 * paths and the safeguards are never the API's. */
static void
test_settings_lists(void)
{
	const AxisSettingInfo *table = axis_conversions_get_setting_table();
	static const gchar *const never[] = {
		"convert.ffmpeg_path", "convert.ffprobe_path", "convert.quick_checks", "convert.min_similarity",
		"convert.keep_original", "convert.prove_trials", "convert.any_picture", "convert.allow_network_fs",
		"convert.allow_other_owner", "convert.wait_after_start", "convert.run_pickup_limit", "convert.unsure",
		NULL
	};
	guint n = 0;
	guint i;

	for (i = 0; table[i].key != NULL; i++) {
		gboolean on_api = g_strv_contains(axis_api_conversion_settable, table[i].key);
		gboolean on_page = g_strv_contains(axis_api_conversion_page_only, table[i].key);

		if ((table[i].flags & AXIS_SETTING_SECRET) != 0)
			continue;
		if (on_api == on_page)
			g_printerr("conversion setting %s is on %s list\n", table[i].key, on_api ? "both" : "neither");
		g_assert_true(on_api != on_page);
		n++;
	}
	g_assert_cmpuint(n, ==, g_strv_length((gchar **)axis_api_conversion_settable) +
		g_strv_length((gchar **)axis_api_conversion_page_only));
	for (i = 0; never[i] != NULL; i++) {
		g_assert_false(g_strv_contains(axis_api_conversion_settable, never[i]));
		g_assert_true(g_strv_contains(axis_api_conversion_page_only, never[i]));
	}
}

static void
noop_handler(AxisApiCall *call)
{
	(void)call;
}

static const AxisApiMember tiny_members[] = {
	{ "ok", AXIS_API_TYPE_BOOLEAN, 0, NULL, FALSE, NULL, 0, "Whether it went." },
	{ NULL }
};

static const AxisApiSchema tiny_schema = { "Tiny", "A test's answer.", tiny_members };

static const AxisApiParam bad_params[] = {
	{ "file_path", AXIS_API_IN_BODY, AXIS_API_TYPE_STRING, TRUE, 1, 10, NULL, 0, NULL, "A path." },
	{ NULL }
};

/* A test's own table: what each missing part is called. */
static void
test_table_problems_named(void)
{
	static const AxisApiOperation table[] = {
		{ "no_example", AXIS_API_GET, "/api/v1/tiny", AXIS_API_SCOPE_READ, "Tests", "A summary.", "A description.",
		  "reads", NULL, 200, &tiny_schema, NULL, "", "/api/v1/tiny", NULL, "Nothing.", noop_handler },
		{ "wrong_scope", AXIS_API_POST, "/api/v1/tiny", AXIS_API_SCOPE_READ, "Tests", "A summary.",
		  "A description.", "reads", bad_params, 200, &tiny_schema, NULL, "{}", "/api/v1/tiny", "{\"ok\": true}",
		  "Nothing.", noop_handler },
	};
	g_autoptr(GPtrArray) problems = axis_api_table_problems(table, G_N_ELEMENTS(table));
	gboolean example = FALSE;
	gboolean scope = FALSE;
	gboolean forbidden = FALSE;
	guint i;

	for (i = 0; i < problems->len; i++) {
		const gchar *p = g_ptr_array_index(problems, i);

		example = example || (g_str_has_prefix(p, "no_example") && strstr(p, "example answer") != NULL);
		scope = scope || (g_str_has_prefix(p, "wrong_scope") && strstr(p, "scope") != NULL);
		forbidden = forbidden || (g_str_has_prefix(p, "wrong_scope") && strstr(p, "forbidden") != NULL);
	}
	g_assert_true(example);
	g_assert_true(scope);
	g_assert_true(forbidden);
}

static void
test_match(void)
{
	g_autoptr(GHashTable) values = NULL;
	const AxisApiOperation *op;
	gboolean other = FALSE;

	op = axis_api_operation_match("/api/v1/profiles/8/copy", AXIS_API_POST, &values, &other);
	g_assert_nonnull(op);
	g_assert_cmpstr(op->id, ==, "copy_profile");
	g_assert_cmpstr(g_hash_table_lookup(values, "profile_id"), ==, "8");
	g_clear_pointer(&values, g_hash_table_unref);
	/* Digits only in an identifier's place. */
	g_assert_null(axis_api_operation_match("/api/v1/profiles/8x/copy", AXIS_API_POST, NULL, NULL));
	g_assert_null(axis_api_operation_match("/api/v1/profiles/-1", AXIS_API_GET, NULL, NULL));
	g_assert_null(axis_api_operation_match("/api/v1/profiles/../token", AXIS_API_GET, NULL, NULL));
	/* The path of another method. */
	g_assert_null(axis_api_operation_match("/api/v1/token", AXIS_API_POST, NULL, &other));
	g_assert_true(other);
}

/* ── The reader ────────────────────────────────────────────────── */

static AxisApiInput *
read_body(
	const gchar      *op_id,
	const gchar      *path_id,
	const gchar      *query,
	const gchar      *body,
	AxisApiReadError *error
){
	const AxisApiOperation *op = axis_api_operation_by_id(op_id);
	g_autoptr(GHashTable) values = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	const AxisApiParam *p;

	g_assert_nonnull(op);
	for (p = op->params; p != NULL && p->name != NULL; p++) {
		if (p->place == AXIS_API_IN_PATH)
			g_hash_table_insert(values, g_strdup(p->name), g_strdup(path_id));
	}
	return axis_api_read(op, values, query, body, body != NULL ? strlen(body) : 0, error);
}

static void
test_read_unknown_member(void)
{
	g_auto(AxisApiReadError) error = { 0 };
	g_autoptr(AxisApiInput) input = read_body("copy_profile", "1", NULL, "{\"name\": \"A\", \"path\": \"/tmp\"}",
		&error);

	g_assert_null(input);
	g_assert_cmpstr(error.error, ==, "unknown-member");
	g_assert_cmpstr(error.field, ==, "path");
}

static void
test_read_twice(void)
{
	g_auto(AxisApiReadError) body_error = { 0 };
	g_auto(AxisApiReadError) query_error = { 0 };
	g_autoptr(AxisApiInput) a = read_body("copy_profile", "1", NULL, "{\"name\": \"A\", \"name\": \"B\"}",
		&body_error);
	g_autoptr(AxisApiInput) b = read_body("list_profiles", NULL, "archived=true&archived=false", NULL, &query_error);

	g_assert_null(a);
	g_assert_cmpstr(body_error.error, ==, "invalid");
	g_assert_cmpstr(body_error.field, ==, "name");
	g_assert_null(b);
	g_assert_cmpstr(query_error.field, ==, "archived");
}

static void
test_read_types(void)
{
	g_auto(AxisApiReadError) e1 = { 0 };
	g_auto(AxisApiReadError) e2 = { 0 };
	g_auto(AxisApiReadError) e3 = { 0 };
	g_auto(AxisApiReadError) e4 = { 0 };
	g_auto(AxisApiReadError) e5 = { 0 };
	g_auto(AxisApiReadError) e6 = { 0 };
	g_autoptr(AxisApiInput) a = NULL;
	g_autoptr(AxisApiInput) good = NULL;
	gboolean played = FALSE;
	GArray *ids;

	/* A boolean as a number, a number as a string, a word not in its
	 * list, an identifier of 0, a missing required member. */
	a = read_body("prove_profile", "8", NULL, "{\"version\": 2, \"trial_ids\": [1], \"played_them\": 1}", &e1);
	g_assert_null(a);
	g_assert_cmpstr(e1.field, ==, "played_them");
	a = read_body("prove_profile", "8", NULL, "{\"version\": \"2\", \"trial_ids\": [1], \"played_them\": true}", &e2);
	g_assert_null(a);
	g_assert_cmpstr(e2.field, ==, "version");
	a = read_body("plan_conversion_run", NULL, NULL, "{\"profile_id\": 8, \"scope\": \"everything\"}", &e3);
	g_assert_null(a);
	g_assert_cmpstr(e3.field, ==, "scope");
	a = read_body("prove_profile", "8", NULL, "{\"version\": 2, \"trial_ids\": [0], \"played_them\": true}", &e4);
	g_assert_null(a);
	g_assert_cmpstr(e4.field, ==, "trial_ids");
	a = read_body("prove_profile", "8", NULL, "{\"version\": 2, \"played_them\": true}", &e5);
	g_assert_null(a);
	g_assert_cmpstr(e5.field, ==, "trial_ids");
	/* An identifier in the path that is 0. */
	a = read_body("get_profile", "0", NULL, NULL, &e6);
	g_assert_null(a);
	g_assert_cmpstr(e6.field, ==, "profile_id");

	good = read_body("prove_profile", "8", NULL, "{\"version\": 2, \"trial_ids\": [311, 312], \"played_them\": true}",
		&e1);
	g_assert_nonnull(good);
	g_assert_true(axis_api_input_boolean(good, "played_them", &played));
	g_assert_true(played);
	ids = axis_api_input_ids(good, "trial_ids");
	g_assert_nonnull(ids);
	g_assert_cmpuint(ids->len, ==, 2);
	g_assert_cmpint(g_array_index(ids, gint64, 1), ==, 312);
}

static void
test_read_document(void)
{
	g_auto(AxisApiReadError) e1 = { 0 };
	g_auto(AxisApiReadError) e2 = { 0 };
	g_autoptr(AxisApiInput) a = NULL;
	g_autoptr(AxisApiInput) b = NULL;

	a = read_body("edit_profile", "8", NULL, "{\"version\": 1, \"definition\": {\"kind\": \"video\", \"quality\": "
		"{\"default\": 22, \"rules\": [{\"crf\": 24, \"resolution\": \"720p\"}]}}}", &e1);
	g_assert_nonnull(a);
	g_assert_cmpstr(axis_api_input_text(a, "definition"), ==, "{\"kind\":\"video\",\"quality\":{\"default\":22,"
		"\"rules\":[{\"crf\":24,\"resolution\":\"720p\"}]}}");
	/* A member twice at any depth is refused. */
	b = read_body("edit_profile", "8", NULL, "{\"version\": 1, \"definition\": {\"quality\": {\"default\": 22, "
		"\"default\": 30}}}", &e2);
	g_assert_null(b);
	g_assert_cmpstr(e2.field, ==, "definition");
}

static void
test_read_query(void)
{
	g_auto(AxisApiReadError) e1 = { 0 };
	g_auto(AxisApiReadError) e2 = { 0 };
	g_auto(AxisApiReadError) e3 = { 0 };
	g_autoptr(AxisApiInput) a = NULL;
	gboolean archived = FALSE;

	a = read_body("list_profiles", NULL, "archived=%74rue", NULL, &e1);
	g_assert_nonnull(a);
	g_assert_true(axis_api_input_boolean(a, "archived", &archived));
	g_assert_true(archived);
	g_clear_pointer(&a, axis_api_input_free);
	/* A broken escape, and a control character an escape makes. */
	a = read_body("list_profiles", NULL, "archived=%7", NULL, &e2);
	g_assert_null(a);
	a = read_body("list_profiles", NULL, "archived=tr%0Aue", NULL, &e3);
	g_assert_null(a);
	g_assert_null(axis_api_percent_decode("a%00b", 5));
	g_assert_null(axis_api_percent_decode("%ff", 3));
}

static void
test_read_get_body(void)
{
	g_auto(AxisApiReadError) error = { 0 };
	g_autoptr(AxisApiInput) a = read_body("get_token", NULL, NULL, "{}", &error);

	g_assert_null(a);
	g_assert_cmpstr(error.error, ==, "invalid");
}

/* ── Tokens' forms ─────────────────────────────────────────────── */

static void
test_token_forms(void)
{
	g_assert_true(axis_api_token_is_wellformed("axisapi_" "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"));
	g_assert_false(axis_api_token_is_wellformed("axisapi_" "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"));
	g_assert_false(axis_api_token_is_wellformed("AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"));
	g_assert_false(axis_api_token_is_wellformed("axisapi_" "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA+"));
	g_assert_true(axis_api_token_name_valid("home-agent"));
	g_assert_true(axis_api_token_name_valid("a"));
	g_assert_false(axis_api_token_name_valid("Home Agent!"));
	g_assert_false(axis_api_token_name_valid("1agent"));
	g_assert_false(axis_api_token_name_valid(""));
	g_assert_false(axis_api_token_name_valid("abcdefghijklmnopqrstuvwxyz0123456"));
}

/* ── The answers' check ────────────────────────────────────────── */

static JsonNode *
parse(const gchar *text)
{
	g_autoptr(JsonParser) parser = json_parser_new();

	g_assert_true(json_parser_load_from_data(parser, text, -1, NULL));
	return json_node_copy(json_parser_get_root(parser));
}

static void
test_write_undefined_member(void)
{
	const AxisApiOperation *op = axis_api_operation_by_id("get_token");
	g_autofree gchar *problem = NULL;
	g_autoptr(JsonNode) extra = parse("{\"token\": {\"id\": 1, \"name\": \"a\", \"scope\": \"read\", \"maker\": \"m\", "
		"\"actor\": \"m via API (a)\", \"created_at\": \"2031-03-01T09:30:00Z\", \"expires_at\": null, "
		"\"calls_a_minute\": 300, \"secret\": \"x\"}}");
	g_autoptr(JsonNode) missing = parse("{\"token\": {\"id\": 1}}");
	g_autoptr(JsonNode) wrong = parse("{\"token\": {\"id\": \"1\", \"name\": \"a\", \"scope\": \"read\", \"maker\": "
		"\"m\", \"actor\": \"x\", \"created_at\": \"2031-03-01T09:30:00Z\", \"expires_at\": null, "
		"\"calls_a_minute\": 300}}");
	g_autoptr(JsonNode) time = parse("{\"token\": {\"id\": 1, \"name\": \"a\", \"scope\": \"read\", \"maker\": \"m\", "
		"\"actor\": \"x\", \"created_at\": \"2031-03-01 09:30\", \"expires_at\": null, \"calls_a_minute\": 300}}");

	g_assert_false(axis_api_check_answer(op->answer, extra, &problem));
	g_assert_nonnull(strstr(problem, "token.secret"));
	g_clear_pointer(&problem, g_free);
	g_assert_false(axis_api_check_answer(op->answer, missing, &problem));
	g_clear_pointer(&problem, g_free);
	g_assert_false(axis_api_check_answer(op->answer, wrong, &problem));
	g_assert_nonnull(strstr(problem, "token.id"));
	g_clear_pointer(&problem, g_free);
	g_assert_false(axis_api_check_answer(op->answer, time, &problem));
	g_assert_nonnull(strstr(problem, "created_at"));
}

/* Every operation's example answer fits its own schema. */
static void
test_examples_fit(void)
{
	const AxisApiOperation *ops;
	guint n;
	guint i;

	ops = axis_api_operations(&n);
	for (i = 0; i < n; i++) {
		g_autoptr(JsonNode) node = NULL;
		g_autofree gchar *problem = NULL;

		if (strcmp(ops[i].id, "get_openapi") == 0)
			continue;
		node = parse(ops[i].example_answer);
		if (!axis_api_check_answer(ops[i].answer, node, &problem))
			g_error("the example answer of %s does not fit its schema: %s", ops[i].id, problem);
		if (ops[i].method == AXIS_API_POST) {
			g_auto(AxisApiReadError) error = { 0 };
			g_autoptr(AxisApiInput) input = read_body(ops[i].id, "1", NULL, ops[i].example_request, &error);

			if (input == NULL)
				g_error("the example request of %s is refused: %s (%s)", ops[i].id, error.message,
					error.field != NULL ? error.field : "-");
		}
	}
}

static void
test_time(void)
{
	g_assert_true(axis_api_time_valid("2026-11-28T14:03:07Z"));
	g_assert_false(axis_api_time_valid("2026-11-28T14:03:07+00:00"));
	g_assert_false(axis_api_time_valid("2026-11-28T14:03:07.1Z"));
}

/* ── The description and the reference ─────────────────────────── */

static void
test_openapi(void)
{
	g_autofree gchar *text = axis_api_openapi();
	g_autoptr(JsonNode) root = parse(text);
	JsonObject *paths;
	const AxisApiOperation *ops;
	guint n;
	guint i;

	g_assert_cmpstr(json_object_get_string_member(json_node_get_object(root), "openapi"), ==, "3.1.0");
	paths = json_object_get_object_member(json_node_get_object(root), "paths");
	ops = axis_api_operations(&n);
	/* Routes and description agree, both ways. */
	for (i = 0; i < n; i++) {
		JsonObject *item = json_object_get_object_member(paths, ops[i].path);
		JsonObject *operation;

		g_assert_nonnull(item);
		operation = json_object_get_object_member(item, ops[i].method == AXIS_API_POST ? "post" : "get");
		g_assert_nonnull(operation);
		g_assert_cmpstr(json_object_get_string_member(operation, "operationId"), ==, ops[i].id);
		g_assert_cmpstr(json_object_get_string_member(operation, "x-axis-scope"), ==,
			axis_api_scope_name(ops[i].scope));
	}
	{
		g_autoptr(GList) members = json_object_get_members(paths);
		GList *l;

		for (l = members; l != NULL; l = l->next) {
			gboolean known = FALSE;

			for (i = 0; i < n && !known; i++)
				known = strcmp(ops[i].path, l->data) == 0;
			g_assert_true(known);
		}
	}
}

static void
test_markdown(void)
{
	g_autoptr(GHashTable) pages = axis_api_markdown_pages();
	const AxisApiOperation *ops;
	guint n;
	guint i;

	ops = axis_api_operations(&n);
	g_assert_nonnull(g_hash_table_lookup(pages, "README.md"));
	for (i = 0; i < n; i++) {
		g_autofree gchar *name = g_strconcat(ops[i].id, ".md", NULL);
		const gchar *page = g_hash_table_lookup(pages, name);

		g_assert_nonnull(page);
		g_assert_nonnull(strstr(page, ops[i].path));
		g_assert_nonnull(strstr(page, "## Errors"));
		g_assert_nonnull(strstr(page, "Authorization: Bearer $AXIS_TOKEN"));
	}
}

/* The title searches of a minute: a token's own, those of all together, the
 * wait until the oldest counted is a minute old, and what is given back. */
static void
test_searches(void)
{
	AxisApiSearches *searches = axis_api_searches_new();
	gboolean all = TRUE;
	gint64 second = G_USEC_PER_SEC;
	guint i;

	for (i = 0; i < AXIS_API_TOKEN_SEARCHES_A_MINUTE; i++)
		g_assert_cmpint(axis_api_searches_take(searches, 1, (gint64)i * second, &all), ==, 0);
	g_assert_cmpint(axis_api_searches_take(searches, 1, 30 * second, &all), ==, 30 * second);
	g_assert_false(all);
	/* Another token's own; then all of them have none. */
	for (i = 0; i < AXIS_API_SEARCHES_A_MINUTE - AXIS_API_TOKEN_SEARCHES_A_MINUTE; i++)
		g_assert_cmpint(axis_api_searches_take(searches, 2, 31 * second, &all), ==, 0);
	g_assert_cmpint(axis_api_searches_take(searches, 3, 40 * second, &all), ==, 20 * second);
	g_assert_true(all);
	/* One that asked nobody makes room again, and only its own token's. */
	axis_api_searches_give_back(searches, 3, 31 * second);
	g_assert_cmpint(axis_api_searches_take(searches, 3, 40 * second, &all), >, 0);
	axis_api_searches_give_back(searches, 2, 31 * second);
	g_assert_cmpint(axis_api_searches_take(searches, 3, 40 * second, &all), ==, 0);
	/* In any 60 seconds no more than 30, however they are spread. */
	g_assert_cmpint(axis_api_searches_take(searches, 1, 60 * second, &all), ==, 0);
	g_assert_cmpint(axis_api_searches_take(searches, 1, 60 * second, &all), ==, second);
	axis_api_searches_free(searches);
}

int
main(
	int   argc,
	char *argv[]
){
	g_test_init(&argc, &argv, NULL);

	g_test_add_func("/api/table/scope-follows-method", test_table_rules);
	g_test_add_func("/api/describe/missing-example", test_table_problems_named);
	g_test_add_func("/api/table/match", test_match);
	g_test_add_func("/api/conversions/settings-lists", test_settings_lists);
	g_test_add_func("/api/read/unknown-member", test_read_unknown_member);
	g_test_add_func("/api/read/twice", test_read_twice);
	g_test_add_func("/api/read/types", test_read_types);
	g_test_add_func("/api/read/document", test_read_document);
	g_test_add_func("/api/read/query", test_read_query);
	g_test_add_func("/api/read/get-body", test_read_get_body);
	g_test_add_func("/api/tokens/forms", test_token_forms);
	g_test_add_func("/api/write/undefined-member", test_write_undefined_member);
	g_test_add_func("/api/write/examples-fit", test_examples_fit);
	g_test_add_func("/api/answer/time", test_time);
	g_test_add_func("/api/searches-a-minute", test_searches);
	g_test_add_func("/api/describe/routes-agree", test_openapi);
	g_test_add_func("/api/describe/markdown", test_markdown);

	return g_test_run();
}
