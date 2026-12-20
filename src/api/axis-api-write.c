/*
 * axis-api-write.c - every answer of the API is checked against its schema
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "api/axis-api-write.h"

#include <string.h>

#define ID_MAX G_GINT64_CONSTANT(9007199254740991)

static gboolean
fail(
	gchar       **problem,
	const gchar  *path,
	const gchar  *what
){
	if (problem != NULL && *problem == NULL)
		*problem = g_strdup_printf("%s: %s", path != NULL && *path != '\0' ? path : "(the answer)", what);
	return FALSE;
}

gboolean
axis_api_time_valid(const gchar *text)
{
	static const gchar shape[] = "dddd-dd-ddTdd:dd:ddZ";
	gsize i;

	if (text == NULL || strlen(text) != strlen(shape))
		return FALSE;
	for (i = 0; shape[i] != '\0'; i++) {
		if (shape[i] == 'd' ? !g_ascii_isdigit(text[i]) : text[i] != shape[i])
			return FALSE;
	}
	return TRUE;
}

/* An open list's word: lower case with hyphens. */
static gboolean
word_shaped(const gchar *text)
{
	const gchar *p;

	if (text == NULL || !g_ascii_islower(text[0]))
		return FALSE;
	for (p = text; *p != '\0'; p++) {
		if (!g_ascii_islower(*p) && !g_ascii_isdigit(*p) && *p != '-' && *p != '_')
			return FALSE;
	}
	return p - text <= 64;
}

static gboolean
in_words(
	const gchar *const *words,
	const gchar        *text
){
	guint i;

	for (i = 0; words != NULL && words[i] != NULL; i++) {
		if (strcmp(words[i], text) == 0)
			return TRUE;
	}
	return FALSE;
}

static gboolean check_object(const AxisApiSchema *schema, JsonNode *node, const gchar *path, gchar **problem);

static gboolean
check_value(
	AxisApiType          type,
	const AxisApiMember *member,
	JsonNode            *node,
	const gchar         *path,
	gchar              **problem
){
	GType vt;

	if (JSON_NODE_HOLDS_NULL(node))
		return (member->flags & AXIS_API_NULLABLE) != 0 ? TRUE : fail(problem, path, "is null and may not be");
	vt = JSON_NODE_HOLDS_VALUE(node) ? json_node_get_value_type(node) : G_TYPE_INVALID;

	switch (type) {
	case AXIS_API_TYPE_STRING:
		return vt == G_TYPE_STRING ? TRUE : fail(problem, path, "is not a string");
	case AXIS_API_TYPE_WORD:
		if (vt != G_TYPE_STRING)
			return fail(problem, path, "is not a string");
		if (member->open ? !word_shaped(json_node_get_string(node)) : !in_words(member->words,
		                                                                       json_node_get_string(node)))
			return fail(problem, path, "is not one of its words");
		return TRUE;
	case AXIS_API_TYPE_TIME:
		if (vt != G_TYPE_STRING || !axis_api_time_valid(json_node_get_string(node)))
			return fail(problem, path, "is not a time in UTC with whole seconds");
		return TRUE;
	case AXIS_API_TYPE_INTEGER:
		return vt == G_TYPE_INT64 ? TRUE : fail(problem, path, "is not a whole number");
	case AXIS_API_TYPE_ID:
		if (vt != G_TYPE_INT64 || json_node_get_int(node) < 1 || json_node_get_int(node) > ID_MAX)
			return fail(problem, path, "is not an identifier");
		return TRUE;
	case AXIS_API_TYPE_NUMBER:
		return vt == G_TYPE_DOUBLE || vt == G_TYPE_INT64 ? TRUE : fail(problem, path, "is not a number");
	case AXIS_API_TYPE_BOOLEAN:
		return vt == G_TYPE_BOOLEAN ? TRUE : fail(problem, path, "is not a boolean");
	case AXIS_API_TYPE_OBJECT:
		if (!JSON_NODE_HOLDS_OBJECT(node) || member->object == NULL)
			return fail(problem, path, "is not an object");
		return check_object(member->object, node, path, problem);
	case AXIS_API_TYPE_DOCUMENT:
		return JSON_NODE_HOLDS_OBJECT(node) ? TRUE : fail(problem, path, "is not an object");
	case AXIS_API_TYPE_ARRAY: {
		JsonArray *array;
		AxisApiMember item;
		guint i;

		if (!JSON_NODE_HOLDS_ARRAY(node))
			return fail(problem, path, "is not an array");
		array = json_node_get_array(node);
		item = *member;
		item.flags = 0;
		for (i = 0; i < json_array_get_length(array); i++) {
			g_autofree gchar *at = g_strdup_printf("%s[%u]", path, i);

			if (!check_value(member->item_type, &item, json_array_get_element(array, i), at, problem))
				return FALSE;
		}
		return TRUE;
	}
	}
	return fail(problem, path, "has a type the schema cannot hold");
}

static gboolean
check_object(
	const AxisApiSchema  *schema,
	JsonNode             *node,
	const gchar          *path,
	gchar               **problem
){
	JsonObject *object;
	g_autoptr(GList) names = NULL;
	const AxisApiMember *m;
	GList *l;

	if (!JSON_NODE_HOLDS_OBJECT(node))
		return fail(problem, path, "is not an object");
	object = json_node_get_object(node);
	/* Every member it defines is there, null at most... */
	for (m = schema->members; m != NULL && m->name != NULL; m++) {
		g_autofree gchar *at = *path != '\0' ? g_strdup_printf("%s.%s", path, m->name) : g_strdup(m->name);

		if (!json_object_has_member(object, m->name))
			return fail(problem, at, "is missing");
		if (!check_value(m->type, m, json_object_get_member(object, m->name), at, problem))
			return FALSE;
	}
	/* ...and nothing it does not define. */
	names = json_object_get_members(object);
	for (l = names; l != NULL; l = l->next) {
		gboolean known = FALSE;

		for (m = schema->members; m != NULL && m->name != NULL && !known; m++)
			known = strcmp(m->name, l->data) == 0;
		if (!known) {
			g_autofree gchar *at = *path != '\0' ? g_strdup_printf("%s.%s", path, (const gchar *)l->data) :
				g_strdup(l->data);

			return fail(problem, at, "is not in the schema");
		}
	}
	return TRUE;
}

gboolean
axis_api_check_answer(
	const AxisApiSchema  *schema,
	JsonNode             *node,
	gchar               **problem
){
	if (problem != NULL)
		*problem = NULL;
	g_return_val_if_fail(schema != NULL, FALSE);
	if (node == NULL)
		return fail(problem, "", "is missing");
	return check_object(schema, node, "", problem);
}
