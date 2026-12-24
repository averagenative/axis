/*
 * axis-api-read.c - the API's one strict reader of a request's input
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "api/axis-api-read.h"

#include <errno.h>
#include <string.h>

#include "probe/axis-probe-json.h"

/* The largest identifier: what a JSON number keeps exactly. */
#define ID_MAX G_GINT64_CONSTANT(9007199254740991)

typedef struct
{
	AxisApiType  type;
	gint64       integer;
	gboolean     boolean;
	gchar       *text;
	GArray      *ids;
	gchar      **words;
} Value;

struct _AxisApiInput
{
	GHashTable *values;	/* name -> Value* */
};

static void
value_free(gpointer data)
{
	Value *value = data;

	g_free(value->text);
	if (value->ids != NULL)
		g_array_unref(value->ids);
	g_strfreev(value->words);
	g_free(value);
}

void
axis_api_read_error_clear(AxisApiReadError *error)
{
	if (error == NULL)
		return;
	g_clear_pointer(&error->field, g_free);
	g_clear_pointer(&error->message, g_free);
	error->error = NULL;
}

void
axis_api_input_free(AxisApiInput *input)
{
	if (input == NULL)
		return;
	g_hash_table_unref(input->values);
	g_free(input);
}

static gboolean
refuse(
	AxisApiReadError *error,
	const gchar      *word,
	const gchar      *field,
	const gchar      *format,
	...
) G_GNUC_PRINTF(4, 5);

static gboolean
refuse(
	AxisApiReadError *error,
	const gchar      *word,
	const gchar      *field,
	const gchar      *format,
	...
){
	va_list args;

	axis_api_read_error_clear(error);
	error->error = word;
	error->field = g_strdup(field);
	va_start(args, format);
	error->message = g_strdup_vprintf(format, args);
	va_end(args);
	return FALSE;
}

static const AxisApiParam *
param_named(
	const AxisApiOperation *op,
	const gchar            *name,
	AxisApiPlace            place
){
	const AxisApiParam *p;

	for (p = op->params; p != NULL && p->name != NULL; p++) {
		if (p->place == place && strcmp(p->name, name) == 0)
			return p;
	}
	return NULL;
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

static gboolean
clean_text(const gchar *text)
{
	const gchar *p;

	if (!g_utf8_validate(text, -1, NULL))
		return FALSE;
	for (p = text; *p != '\0'; p = g_utf8_next_char(p)) {
		gunichar c = g_utf8_get_char(p);

		if (c < 0x20 || c == 0x7f || (c >= 0x80 && c < 0xa0) || c == 0x2028 || c == 0x2029)
			return FALSE;
	}
	return TRUE;
}

gchar *
axis_api_percent_decode(
	const gchar *text,
	gsize        length
){
	GString *out = g_string_sized_new(length);
	gsize i;

	for (i = 0; i < length; i++) {
		gchar c = text[i];

		if (c == '+') {
			g_string_append_c(out, ' ');
		} else if (c == '%') {
			gint hi;
			gint lo;

			/* Two hex digits must follow. */
			if (length - i < 3) {
				g_string_free(out, TRUE);
				return NULL;
			}
			hi = g_ascii_xdigit_value(text[i + 1]);
			lo = g_ascii_xdigit_value(text[i + 2]);
			if (hi < 0 || lo < 0) {
				g_string_free(out, TRUE);
				return NULL;
			}
			g_string_append_c(out, (gchar)((hi << 4) | lo));
			i += 2;
		} else if (c == '\0') {
			g_string_free(out, TRUE);
			return NULL;
		} else {
			g_string_append_c(out, c);
		}
	}
	/* A NUL that an escape made, bytes that are not UTF-8, a control
	 * character: refused. */
	if (strlen(out->str) != out->len || !clean_text(out->str)) {
		g_string_free(out, TRUE);
		return NULL;
	}
	return g_string_free(out, FALSE);
}

/* ── Values ────────────────────────────────────────────────────── */

static gboolean
read_scalar_text(
	const AxisApiParam *p,
	const gchar        *text,
	Value              *value,
	AxisApiReadError   *error
){
	gint64 n = 0;
	gchar *end = NULL;
	glong chars;

	switch (p->type) {
	case AXIS_API_TYPE_STRING:
		if (!clean_text(text))
			return refuse(error, "invalid", p->name, "The text holds a control character or is not UTF-8.");
		chars = g_utf8_strlen(text, -1);
		if (chars < p->min || chars > p->max)
			return refuse(error, "invalid", p->name, "The text is %" G_GINT64_FORMAT " to %" G_GINT64_FORMAT
				" characters long.", p->min, p->max);
		value->text = g_strdup(text);
		return TRUE;
	case AXIS_API_TYPE_WORD:
		if (!in_words(p->words, text))
			return refuse(error, "invalid", p->name, "The value is not one of the words this parameter takes.");
		value->text = g_strdup(text);
		return TRUE;
	case AXIS_API_TYPE_BOOLEAN:
		if (strcmp(text, "true") == 0)
			value->boolean = TRUE;
		else if (strcmp(text, "false") == 0)
			value->boolean = FALSE;
		else
			return refuse(error, "invalid", p->name, "The value is true or false.");
		return TRUE;
	case AXIS_API_TYPE_INTEGER:
	case AXIS_API_TYPE_ID:
		/* Digits only, with a minus for an integer: no '+', no spaces, no
		 * leading zero. */
		if (*text == '\0' || (text[0] == '0' && text[1] != '\0') ||
		    (p->type == AXIS_API_TYPE_ID && !g_ascii_isdigit(text[0])) ||
		    (text[0] == '-' && (text[1] == '\0' || text[1] == '0')))
			return refuse(error, "invalid", p->name, "The value is a whole number.");
		errno = 0;
		n = g_ascii_strtoll(text, &end, 10);
		if (errno != 0 || end == NULL || *end != '\0')
			return refuse(error, "invalid", p->name, "The value is a whole number.");
		if (p->type == AXIS_API_TYPE_ID && (n < 1 || n > ID_MAX))
			return refuse(error, "invalid", p->name, "An identifier is a number Axis gave, from 1.");
		if (p->type == AXIS_API_TYPE_INTEGER && (n < p->min || n > p->max))
			return refuse(error, "invalid", p->name, "The value is from %" G_GINT64_FORMAT " to %" G_GINT64_FORMAT ".",
				p->min, p->max);
		value->integer = n;
		return TRUE;
	default:
		return refuse(error, "invalid", p->name, "This parameter cannot be given here.");
	}
}

/* JSON text of a node, written again (numbers as they were written). */
static void
write_json(
	GString            *out,
	const AxisJsonNode *node
);

static void
write_json_string(
	GString     *out,
	const gchar *text
){
	const gchar *p;

	g_string_append_c(out, '"');
	for (p = text; *p != '\0'; p++) {
		guchar c = (guchar)*p;

		if (c == '"' || c == '\\')
			g_string_append_printf(out, "\\%c", c);
		else if (c < 0x20)
			g_string_append_printf(out, "\\u%04x", c);
		else
			g_string_append_c(out, (gchar)c);
	}
	g_string_append_c(out, '"');
}

static void
write_json(
	GString            *out,
	const AxisJsonNode *node
){
	gboolean b = FALSE;
	guint i;

	switch (axis_json_type(node)) {
	case AXIS_JSON_NULL:
		g_string_append(out, "null");
		break;
	case AXIS_JSON_BOOLEAN:
		axis_json_get_boolean(node, &b);
		g_string_append(out, b ? "true" : "false");
		break;
	case AXIS_JSON_NUMBER:
		g_string_append(out, axis_json_scalar_text(node));
		break;
	case AXIS_JSON_STRING:
		write_json_string(out, axis_json_string(node));
		break;
	case AXIS_JSON_ARRAY:
		g_string_append_c(out, '[');
		for (i = 0; i < axis_json_length(node); i++) {
			if (i > 0)
				g_string_append_c(out, ',');
			write_json(out, axis_json_element(node, i));
		}
		g_string_append_c(out, ']');
		break;
	case AXIS_JSON_OBJECT:
		g_string_append_c(out, '{');
		for (i = 0; i < axis_json_length(node); i++) {
			if (i > 0)
				g_string_append_c(out, ',');
			write_json_string(out, axis_json_member_name(node, i));
			g_string_append_c(out, ':');
			write_json(out, axis_json_member_value(node, i));
		}
		g_string_append_c(out, '}');
		break;
	}
}

/* An object whose members are not all different is refused at any depth:
 * the engine would read one of the two. */
static gboolean
names_unique(const AxisJsonNode *node)
{
	guint i;
	guint j;

	if (axis_json_type(node) == AXIS_JSON_ARRAY) {
		for (i = 0; i < axis_json_length(node); i++) {
			if (!names_unique(axis_json_element(node, i)))
				return FALSE;
		}
		return TRUE;
	}
	if (axis_json_type(node) != AXIS_JSON_OBJECT)
		return TRUE;
	for (i = 0; i < axis_json_length(node); i++) {
		for (j = 0; j < i; j++) {
			if (strcmp(axis_json_member_name(node, i), axis_json_member_name(node, j)) == 0)
				return FALSE;
		}
		if (!names_unique(axis_json_member_value(node, i)))
			return FALSE;
	}
	return TRUE;
}

static gboolean
read_json_item(
	const AxisApiParam *p,
	AxisApiType         type,
	const AxisJsonNode *node,
	Value              *value,
	gint64             *integer,
	const gchar       **word,
	AxisApiReadError   *error
){
	AxisJsonType jt = axis_json_type(node);

	switch (type) {
	case AXIS_API_TYPE_INTEGER:
	case AXIS_API_TYPE_ID:
		if (jt != AXIS_JSON_NUMBER ||
		    !axis_json_get_integer(node, type == AXIS_API_TYPE_ID ? 1 : (p->type == AXIS_API_TYPE_ARRAY ? G_MININT64 :
		                           p->min), type == AXIS_API_TYPE_ID ? ID_MAX : (p->type == AXIS_API_TYPE_ARRAY ?
		                           G_MAXINT64 : p->max), integer))
			return refuse(error, "invalid", p->name, type == AXIS_API_TYPE_ID ? "An identifier is a number Axis gave, "
				"from 1." : "The value is a whole number within its bounds.");
		return TRUE;
	case AXIS_API_TYPE_WORD:
		if (jt != AXIS_JSON_STRING || !in_words(p->words, axis_json_string(node)))
			return refuse(error, "invalid", p->name, "The value is not one of the words this parameter takes.");
		*word = axis_json_string(node);
		return TRUE;
	default:
		(void)value;
		return refuse(error, "invalid", p->name, "This parameter cannot be given here.");
	}
}

static gboolean
read_json_value(
	const AxisApiParam *p,
	const AxisJsonNode *node,
	Value              *value,
	AxisApiReadError   *error
){
	AxisJsonType jt = axis_json_type(node);
	gint64 n = 0;
	guint i;

	switch (p->type) {
	case AXIS_API_TYPE_STRING:
	case AXIS_API_TYPE_WORD:
		if (jt != AXIS_JSON_STRING)
			return refuse(error, "invalid", p->name, "The value is a JSON string.");
		return read_scalar_text(p, axis_json_string(node), value, error);
	case AXIS_API_TYPE_BOOLEAN:
		if (jt != AXIS_JSON_BOOLEAN)
			return refuse(error, "invalid", p->name, "The value is true or false.");
		axis_json_get_boolean(node, &value->boolean);
		return TRUE;
	case AXIS_API_TYPE_INTEGER:
	case AXIS_API_TYPE_ID:
		if (!read_json_item(p, p->type, node, value, &n, NULL, error))
			return FALSE;
		value->integer = n;
		return TRUE;
	case AXIS_API_TYPE_ARRAY:
		if (jt != AXIS_JSON_ARRAY)
			return refuse(error, "invalid", p->name, "The value is a JSON array.");
		if ((gint64)axis_json_length(node) < p->min || (gint64)axis_json_length(node) > p->max)
			return refuse(error, "invalid", p->name, "The list has %" G_GINT64_FORMAT " to %" G_GINT64_FORMAT " items.",
				p->min, p->max);
		if (p->item_type == AXIS_API_TYPE_WORD) {
			/* (The words are freed with the list when an item is refused.) */
			GPtrArray *words = g_ptr_array_new_with_free_func(g_free);

			for (i = 0; i < axis_json_length(node); i++) {
				const gchar *word = NULL;

				if (!read_json_item(p, AXIS_API_TYPE_WORD, axis_json_element(node, i), value, &n, &word, error)) {
					g_ptr_array_free(words, TRUE);
					return FALSE;
				}
				g_ptr_array_add(words, g_strdup(word));
			}
			g_ptr_array_add(words, NULL);
			value->words = (gchar **)g_ptr_array_free(words, FALSE);
			return TRUE;
		}
		value->ids = g_array_new(FALSE, FALSE, sizeof(gint64));
		for (i = 0; i < axis_json_length(node); i++) {
			if (!read_json_item(p, p->item_type, axis_json_element(node, i), value, &n, NULL, error))
				return FALSE;
			g_array_append_val(value->ids, n);
		}
		return TRUE;
	case AXIS_API_TYPE_DOCUMENT: {
		GString *out;

		if (jt != AXIS_JSON_OBJECT)
			return refuse(error, "invalid", p->name, "The value is a JSON object.");
		if (!names_unique(node))
			return refuse(error, "invalid", p->name, "The object has a member twice.");
		out = g_string_new(NULL);
		write_json(out, node);
		if (out->len > AXIS_API_DOCUMENT_MAX) {
			g_string_free(out, TRUE);
			return refuse(error, "invalid", p->name, "The object is larger than %d bytes.", AXIS_API_DOCUMENT_MAX);
		}
		value->text = g_string_free(out, FALSE);
		return TRUE;
	}
	default:
		return refuse(error, "invalid", p->name, "This parameter cannot be given here.");
	}
}

static gboolean
read_query(
	const AxisApiOperation *op,
	const gchar            *raw_query,
	GHashTable             *values,
	AxisApiReadError       *error
){
	g_auto(GStrv) pairs = NULL;
	guint i;

	if (raw_query == NULL || *raw_query == '\0')
		return TRUE;
	if (strlen(raw_query) > AXIS_API_MAX_QUERY)
		return refuse(error, "invalid", NULL, "The query string is longer than %d characters.", AXIS_API_MAX_QUERY);
	pairs = g_strsplit(raw_query, "&", -1);
	for (i = 0; pairs[i] != NULL; i++) {
		const gchar *eq = strchr(pairs[i], '=');
		g_autofree gchar *name = NULL;
		g_autofree gchar *text = NULL;
		const AxisApiParam *p;
		Value *value;

		if (*pairs[i] == '\0')
			return refuse(error, "invalid", NULL, "The query string has an empty part.");
		name = axis_api_percent_decode(pairs[i], eq != NULL ? (gsize)(eq - pairs[i]) : strlen(pairs[i]));
		if (name == NULL || *name == '\0')
			return refuse(error, "invalid", NULL, "A name in the query string is not readable.");
		p = param_named(op, name, AXIS_API_IN_QUERY);
		if (p == NULL)
			return refuse(error, "unknown-member", name, "This operation takes no parameter of that name.");
		if (g_hash_table_contains(values, name))
			return refuse(error, "invalid", name, "The parameter is given twice.");
		text = eq != NULL ? axis_api_percent_decode(eq + 1, strlen(eq + 1)) : g_strdup("");
		if (text == NULL)
			return refuse(error, "invalid", name, "The value is not readable text.");
		value = g_new0(Value, 1);
		value->type = p->type;
		if (!read_scalar_text(p, text, value, error)) {
			value_free(value);
			return FALSE;
		}
		g_hash_table_insert(values, g_strdup(name), value);
	}
	return TRUE;
}

static gboolean
read_body(
	const AxisApiOperation *op,
	const gchar            *body,
	gsize                   length,
	GHashTable             *values,
	AxisApiReadError       *error
){
	g_autoptr(GString) none = NULL;
	AxisJsonDoc *doc;
	const AxisJsonNode *root;
	gboolean ok = TRUE;
	guint i;

	if (body == NULL || length == 0)
		return TRUE;
	if (length > AXIS_API_MAX_BODY)
		return refuse(error, "invalid", NULL, "The body is larger than %d bytes.", AXIS_API_MAX_BODY);
	doc = axis_json_parse(body, length, NULL);
	if (doc == NULL)
		return refuse(error, "invalid", NULL, "The body is not one JSON value within the limits.");
	root = axis_json_doc_get_root(doc);
	if (axis_json_type(root) != AXIS_JSON_OBJECT) {
		axis_json_doc_free(doc);
		return refuse(error, "invalid", NULL, "The body is one JSON object.");
	}
	for (i = 0; ok && i < axis_json_length(root); i++) {
		const gchar *name = axis_json_member_name(root, i);
		const AxisApiParam *p = param_named(op, name, AXIS_API_IN_BODY);
		Value *value;

		if (p == NULL) {
			g_autofree gchar *shown = clean_text(name) && g_utf8_strlen(name, -1) <= 64 ? g_strdup(name) : NULL;

			ok = refuse(error, "unknown-member", shown, "This operation takes no member of that name.");
			break;
		}
		if (g_hash_table_contains(values, name)) {
			ok = refuse(error, "invalid", name, "The member is given twice.");
			break;
		}
		value = g_new0(Value, 1);
		value->type = p->type;
		if (!read_json_value(p, axis_json_member_value(root, i), value, error)) {
			value_free(value);
			ok = FALSE;
			break;
		}
		g_hash_table_insert(values, g_strdup(name), value);
	}
	axis_json_doc_free(doc);
	return ok;
}

AxisApiInput *
axis_api_read(
	const AxisApiOperation *op,
	GHashTable             *path_values,
	const gchar            *raw_query,
	const gchar            *body,
	gsize                   length,
	AxisApiReadError       *error
){
	g_autoptr(AxisApiInput) input = NULL;
	const AxisApiParam *p;

	g_return_val_if_fail(op != NULL && error != NULL, NULL);

	/* An error of an earlier call goes (the caller zeroed it once). */
	axis_api_read_error_clear(error);
	input = g_new0(AxisApiInput, 1);
	input->values = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, value_free);

	for (p = op->params; p != NULL && p->name != NULL; p++) {
		const gchar *text;
		Value *value;

		if (p->place != AXIS_API_IN_PATH)
			continue;
		text = path_values != NULL ? g_hash_table_lookup(path_values, p->name) : NULL;
		if (text == NULL) {
			refuse(error, "invalid", p->name, "The address lacks this identifier.");
			return NULL;
		}
		value = g_new0(Value, 1);
		value->type = p->type;
		if (!read_scalar_text(p, text, value, error)) {
			value_free(value);
			return NULL;
		}
		g_hash_table_insert(input->values, g_strdup(p->name), value);
	}
	if (!read_query(op, raw_query, input->values, error))
		return NULL;
	if (op->method == AXIS_API_POST) {
		if (!read_body(op, body, length, input->values, error))
			return NULL;
	} else if (body != NULL && length > 0) {
		refuse(error, "invalid", NULL, "A GET takes no body.");
		return NULL;
	}
	for (p = op->params; p != NULL && p->name != NULL; p++) {
		if (p->required && !g_hash_table_contains(input->values, p->name)) {
			refuse(error, "invalid", p->name, "This parameter is required.");
			return NULL;
		}
	}
	return g_steal_pointer(&input);
}

static const Value *
value_of(
	const AxisApiInput *input,
	const gchar        *name
){
	return input != NULL ? g_hash_table_lookup(input->values, name) : NULL;
}

gboolean
axis_api_input_has(
	const AxisApiInput *input,
	const gchar        *name
){
	return value_of(input, name) != NULL;
}

gboolean
axis_api_input_integer(
	const AxisApiInput *input,
	const gchar        *name,
	gint64             *value
){
	const Value *v = value_of(input, name);

	if (v == NULL || (v->type != AXIS_API_TYPE_INTEGER && v->type != AXIS_API_TYPE_ID))
		return FALSE;
	*value = v->integer;
	return TRUE;
}

gboolean
axis_api_input_boolean(
	const AxisApiInput *input,
	const gchar        *name,
	gboolean           *value
){
	const Value *v = value_of(input, name);

	if (v == NULL || v->type != AXIS_API_TYPE_BOOLEAN)
		return FALSE;
	*value = v->boolean;
	return TRUE;
}

const gchar *
axis_api_input_text(
	const AxisApiInput *input,
	const gchar        *name
){
	const Value *v = value_of(input, name);

	return v != NULL ? v->text : NULL;
}

GArray *
axis_api_input_ids(
	const AxisApiInput *input,
	const gchar        *name
){
	const Value *v = value_of(input, name);

	return v != NULL ? v->ids : NULL;
}

const gchar *const *
axis_api_input_words(
	const AxisApiInput *input,
	const gchar        *name
){
	const Value *v = value_of(input, name);

	return v != NULL ? (const gchar *const *)v->words : NULL;
}
