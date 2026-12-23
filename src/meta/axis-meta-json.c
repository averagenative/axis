/*
 * axis-meta-json.c - reading the fields of a provider's JSON answer
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Moved out of the TMDb parser when TheTVDB's became the second
 * (add-metadata-tvdb); what each reader accepts is unchanged.
 */

#include "meta/axis-meta-json.h"

#include <string.h>

#include "core/axis-http-blank.h"
#include "library/axis-library-name.h"

gboolean
axis_meta_json_unreadable(
	const gchar  *label,
	GError      **error,
	const gchar  *why
){
	g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNREADABLE, "%s's answer cannot be read: %s", label, why);
	return FALSE;
}

AxisJsonDoc *
axis_meta_json_parse(
	const gchar  *label,
	const gchar  *data,
	gsize         length,
	GError      **error
){
	g_autofree gchar *problem = NULL;
	AxisJsonDoc *doc;

	if (data == NULL || length == 0) {
		axis_meta_json_unreadable(label, error, "it is empty");
		return NULL;
	}
	doc = axis_json_parse(data, length, &problem);
	if (doc == NULL) {
		axis_meta_json_unreadable(label, error, problem != NULL ? problem : "it is not JSON");
		return NULL;
	}
	if (axis_json_type(axis_json_doc_get_root(doc)) != AXIS_JSON_OBJECT) {
		axis_json_doc_free(doc);
		axis_meta_json_unreadable(label, error, "it is not an object");
		return NULL;
	}
	return doc;
}

gchar *
axis_meta_json_text(
	const AxisJsonNode *object,
	const gchar        *name,
	guint               max_chars
){
	return axis_meta_clean_text(axis_json_string(axis_json_member(object, name)), max_chars);
}

gint
axis_meta_json_int(
	const AxisJsonNode *object,
	const gchar        *name,
	gint64              min,
	gint64              max
){
	const AxisJsonNode *node = axis_json_member(object, name);
	gint64 value = 0;

	if (axis_json_type(node) != AXIS_JSON_NUMBER || !axis_json_get_integer(node, min, max, &value))
		return 0;
	return (gint)value;
}

gchar *
axis_meta_json_date_of(const gchar *text)
{
	gsize n;

	if (text == NULL)
		return NULL;
	n = strlen(text);
	if (n < 10 || (n > 10 && text[10] != 'T'))
		return NULL;
	{
		g_autofree gchar *day = g_strndup(text, 10);

		return axis_meta_date_valid(day) ? g_steal_pointer(&day) : NULL;
	}
}

gchar *
axis_meta_json_date(
	const AxisJsonNode *object,
	const gchar        *name
){
	return axis_meta_json_date_of(axis_json_string(axis_json_member(object, name)));
}

gint
axis_meta_json_year_of(const gchar *date)
{
	gint year;

	if (date == NULL)
		return 0;
	year = (gint)g_ascii_strtoll(date, NULL, 10);
	return axis_meta_year_valid(year) ? year : 0;
}

/* ── A GraphQL answer's errors ──────────────────────────────────── */

/* An error's code, folded ("VALIDATION_FAILED" is "validation-failed"):
 * letters, digits and "-" only, at most 40; else %NULL. */
static gchar *
code_of(const gchar *text)
{
	gchar *code;
	gsize n;
	gsize i;

	if (text == NULL)
		return NULL;
	n = strlen(text);
	if (n < 1 || n > 40)
		return NULL;
	code = g_ascii_strdown(text, (gssize)n);
	for (i = 0; i < n; i++) {
		if (code[i] == '_')
			code[i] = '-';
		else if (!g_ascii_isalnum(code[i]) && code[i] != '-') {
			g_free(code);
			return NULL;
		}
	}
	return code;
}

/* Whether @code says the question does not fit the schema: GraphQL's own
 * (Apollo's GRAPHQL_VALIDATION_FAILED, GRAPHQL_PARSE_FAILED) and Hasura's,
 * which Hardcover runs on. */
static gboolean
schema_code(const gchar *code)
{
	static const gchar *const codes[] = { "validation-failed", "parse-failed", "graphql-validation-failed",
		"graphql-parse-failed", "not-supported", NULL };

	return code != NULL && g_strv_contains(codes, code);
}

/* Whether @code says the provider refused Axis's sign-in: Hasura's codes
 * for a token it does not take, which Hardcover answers with a 200. */
static gboolean
signin_code(const gchar *code)
{
	static const gchar *const codes[] = { "invalid-jwt", "access-denied", "invalid-headers", NULL };

	return code != NULL && g_strv_contains(codes, code);
}

/* What the provider said, as it may be kept: each of @secrets, and each part
 * of one of AXIS_META_SECRET_PART_BYTES or more, blanked out before the cut
 * to @max_chars (after it, a secret cut short would no longer be found). */
static gchar *
said_without(
	const gchar         *text,
	const gchar *const  *secrets,
	guint                max_chars
){
	gsize longest = 0;
	gchar *bounded;
	gchar *clean;
	guint i;

	if (text == NULL)
		return NULL;
	for (i = 0; secrets != NULL && secrets[i] != NULL; i++)
		longest = MAX(longest, strlen(secrets[i]));
	if (longest == 0)
		return axis_meta_clean_text(text, max_chars);
	/* (As far as axis_meta_clean_text() reads, and as far again as the
	 * longest secret is long.) */
	bounded = axis_library_text_clean(text, (guint)MIN((gsize)max_chars * 4 + 16 + longest, (gsize)G_MAXUINT / 8));
	for (i = 0; secrets[i] != NULL; i++)
		bounded = axis_http_blank_secret(bounded, secrets[i], AXIS_META_SECRET_PART_BYTES, FALSE);
	clean = axis_meta_clean_text(bounded, max_chars);
	memset(bounded, 0, strlen(bounded));
	g_free(bounded);
	return clean;
}

gboolean
axis_meta_json_graphql_refused(
	const gchar             *label,
	const AxisJsonNode      *root,
	const gchar *const      *secrets,
	AxisMetaGraphqlRefusal  *kind,
	GError                 **error
){
	const AxisJsonNode *errors = axis_json_member(root, "errors");
	const AxisJsonNode *first;
	const AxisJsonNode *extensions;
	g_autofree gchar *message = NULL;
	g_autofree gchar *code = NULL;

	if (kind != NULL)
		*kind = AXIS_META_GRAPHQL_ANSWERED;
	if (errors == NULL || axis_json_type(errors) == AXIS_JSON_NULL)
		return FALSE;
	if (axis_json_type(errors) != AXIS_JSON_ARRAY) {
		if (kind != NULL)
			*kind = AXIS_META_GRAPHQL_SCHEMA;
		axis_meta_json_unreadable(label, error, "its errors are not a list");
		return TRUE;
	}
	if (axis_json_length(errors) == 0)
		return FALSE;
	first = axis_json_element(errors, 0);
	if (axis_json_type(first) != AXIS_JSON_OBJECT) {
		if (kind != NULL)
			*kind = AXIS_META_GRAPHQL_SCHEMA;
		axis_meta_json_unreadable(label, error, "its first error is not an object");
		return TRUE;
	}
	message = said_without(axis_json_string(axis_json_member(first, "message")), secrets,
		AXIS_META_GRAPHQL_MESSAGE_MAX_CHARS);
	extensions = axis_json_member(first, "extensions");
	if (axis_json_type(extensions) == AXIS_JSON_OBJECT) {
		/* (A secret blanked out leaves "***", which is no code.) */
		g_autofree gchar *said = said_without(axis_json_string(axis_json_member(extensions, "code")), secrets, 40);

		code = said != NULL && g_strcmp0(said, axis_json_string(axis_json_member(extensions, "code"))) == 0 ?
			code_of(said) : NULL;
	}
	if (schema_code(code)) {
		g_autofree gchar *why = g_strdup_printf(AXIS_META_GRAPHQL_SCHEMA_WHY "%s: %s", label,
			message != NULL ? message : "it gave no message");

		if (kind != NULL)
			*kind = AXIS_META_GRAPHQL_SCHEMA;
		axis_meta_json_unreadable(label, error, why);
		return TRUE;
	}
	if (signin_code(code)) {
		if (kind != NULL)
			*kind = AXIS_META_GRAPHQL_SIGNIN;
		g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNAVAILABLE, "%s refused Axis's access token (%s): %s",
			label, code, message != NULL ? message : "it gave no message");
		return TRUE;
	}
	if (kind != NULL)
		*kind = AXIS_META_GRAPHQL_TROUBLE;
	g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNAVAILABLE, "%s could not answer the question just now%s%s%s: "
		"%s", label, code != NULL ? " (" : "", code != NULL ? code : "", code != NULL ? ")" : "",
		message != NULL ? message : "it gave no message");
	return TRUE;
}

gboolean
axis_meta_json_graphql_answered(
	const gchar             *label,
	const gchar             *data,
	gsize                    length,
	const gchar *const      *secrets,
	AxisMetaGraphqlRefusal  *kind,
	GError                 **error
){
	g_autofree gchar *problem = NULL;
	AxisJsonDoc *doc;
	gboolean refused;

	if (kind != NULL)
		*kind = AXIS_META_GRAPHQL_ANSWERED;
	/* Most answers hold no "errors" at all: they are parsed once, by their
	 * reader. */
	if (data == NULL || length == 0 || g_strstr_len(data, (gssize)length, "\"errors\"") == NULL)
		return TRUE;
	doc = axis_json_parse(data, length, &problem);
	if (doc == NULL)
		return TRUE;
	refused = axis_json_type(axis_json_doc_get_root(doc)) == AXIS_JSON_OBJECT &&
		axis_meta_json_graphql_refused(label, axis_json_doc_get_root(doc), secrets, kind, error);
	axis_json_doc_free(doc);
	return !refused;
}
