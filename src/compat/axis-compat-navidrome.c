/*
 * axis-compat-navidrome.c - the parsers for Navidrome's Subsonic answers
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "compat/axis-compat-navidrome.h"

#include <string.h>

#include "library/axis-library-name.h"
#include "probe/axis-probe-json.h"

static gchar *
text_of(
	const AxisJsonNode *node,
	guint               max_chars
){
	const gchar *raw = axis_json_scalar_text(node);
	gchar *clean;

	if (raw == NULL)
		return NULL;
	clean = axis_library_text_clean(raw, max_chars);
	if (clean == NULL)
		return NULL;
	g_strstrip(clean);
	if (clean[0] == '\0') {
		g_free(clean);
		return NULL;
	}
	return clean;
}

static void
set_problem(
	gchar      **problem,
	const gchar *text
){
	if (problem != NULL)
		*problem = g_strdup(text);
}

void
axis_compat_navidrome_reply_clear(AxisCompatNavidromeReply *reply)
{
	if (reply == NULL)
		return;
	g_clear_pointer(&reply->server_type, g_free);
	g_clear_pointer(&reply->server_version, g_free);
	g_clear_pointer(&reply->api_version, g_free);
	memset(reply, 0, sizeof(*reply));
}

/* The answer's "subsonic-response" object, or %NULL. */
static const AxisJsonNode *
response_of(
	const gchar  *data,
	gsize         length,
	AxisJsonDoc **doc,
	gchar       **problem
){
	const AxisJsonNode *root;
	const AxisJsonNode *response;

	*doc = axis_json_parse(data, length, problem);
	if (*doc == NULL)
		return NULL;
	root = axis_json_doc_get_root(*doc);
	response = axis_json_member(root, "subsonic-response");
	if (axis_json_type(response) != AXIS_JSON_OBJECT) {
		g_clear_pointer(doc, axis_json_doc_free);
		set_problem(problem, "the answer is not from a Subsonic server");
		return NULL;
	}
	return response;
}

static void
read_reply(
	const AxisJsonNode       *response,
	AxisCompatNavidromeReply *reply
){
	const gchar *status = axis_json_string(axis_json_member(response, "status"));
	const AxisJsonNode *error = axis_json_member(response, "error");
	gint64 code = 0;
	gboolean open = FALSE;

	memset(reply, 0, sizeof(*reply));
	/* "ok" with an error beside it is not taken for ok. */
	reply->ok = g_strcmp0(status, "ok") == 0 && axis_json_type(error) != AXIS_JSON_OBJECT;
	if (axis_json_type(error) == AXIS_JSON_OBJECT &&
	    axis_json_get_integer(axis_json_member(error, "code"), 0, 100000, &code))
		reply->error_code = (gint)code;
	reply->server_type = text_of(axis_json_member(response, "type"), AXIS_COMPAT_NAVIDROME_TEXT_CHARS);
	reply->server_version = text_of(axis_json_member(response, "serverVersion"), AXIS_COMPAT_NAVIDROME_TEXT_CHARS);
	reply->api_version = text_of(axis_json_member(response, "version"), AXIS_COMPAT_NAVIDROME_TEXT_CHARS);
	if (axis_json_get_boolean(axis_json_member(response, "openSubsonic"), &open))
		reply->open_subsonic = open;
	/* A failure with no readable code is a failure all the same. */
	if (!reply->ok && reply->error_code == 0)
		reply->error_code = -1;
}

gboolean
axis_compat_navidrome_parse_reply(
	const gchar              *data,
	gsize                     length,
	AxisCompatNavidromeReply *reply,
	gchar                   **problem
){
	g_autoptr(AxisJsonDoc) doc = NULL;
	const AxisJsonNode *response = response_of(data, length, &doc, problem);

	if (response == NULL)
		return FALSE;
	read_reply(response, reply);
	return TRUE;
}

gboolean
axis_compat_navidrome_id_valid(const gchar *id)
{
	const gchar *p;

	if (id == NULL || id[0] == '\0' || strlen(id) > 64)
		return FALSE;
	for (p = id; *p != '\0'; p++) {
		if (!g_ascii_isalnum(*p) && *p != '-' && *p != '_')
			return FALSE;
	}
	return TRUE;
}

void
axis_compat_navidrome_folder_free(AxisCompatNavidromeFolder *folder)
{
	if (folder == NULL)
		return;
	g_free(folder->id);
	g_free(folder->name);
	g_free(folder);
}

GPtrArray *
axis_compat_navidrome_parse_folders(
	const gchar  *data,
	gsize         length,
	gchar       **problem
){
	g_autoptr(AxisJsonDoc) doc = NULL;
	const AxisJsonNode *response = response_of(data, length, &doc, problem);
	const AxisJsonNode *list;
	GPtrArray *folders;
	guint i;

	if (response == NULL)
		return NULL;
	list = axis_json_member(axis_json_member(response, "musicFolders"), "musicFolder");
	/* Navidrome lists its libraries as an array, even one alone (measured,
	 * 0.66.0): anything else is an answer without them. */
	if (axis_json_type(list) != AXIS_JSON_ARRAY) {
		set_problem(problem, "Navidrome answered without its libraries");
		return NULL;
	}
	folders = g_ptr_array_new_with_free_func((GDestroyNotify)axis_compat_navidrome_folder_free);
	for (i = 0; i < axis_json_length(list) && folders->len < AXIS_COMPAT_NAVIDROME_MAX_FOLDERS; i++) {
		const AxisJsonNode *entry = axis_json_element(list, i);
		AxisCompatNavidromeFolder *folder;
		const gchar *raw;

		if (axis_json_type(entry) != AXIS_JSON_OBJECT)
			continue;
		raw = axis_json_scalar_text(axis_json_member(entry, "id"));
		if (!axis_compat_navidrome_id_valid(raw))
			continue;
		folder = g_new0(AxisCompatNavidromeFolder, 1);
		folder->id = g_strdup(raw);
		folder->name = text_of(axis_json_member(entry, "name"), AXIS_COMPAT_NAVIDROME_TEXT_CHARS);
		if (folder->name == NULL)
			folder->name = g_strdup(raw);
		g_ptr_array_add(folders, folder);
	}
	if (folders->len == 0) {
		g_ptr_array_unref(folders);
		set_problem(problem, "Navidrome answered without its libraries");
		return NULL;
	}
	return folders;
}

gboolean
axis_compat_navidrome_parse_scan_status(
	const gchar  *data,
	gsize         length,
	gboolean     *scanning,
	gchar       **problem
){
	g_autoptr(AxisJsonDoc) doc = NULL;
	const AxisJsonNode *response = response_of(data, length, &doc, problem);

	*scanning = FALSE;
	if (response == NULL)
		return FALSE;
	if (!axis_json_get_boolean(axis_json_member(axis_json_member(response, "scanStatus"), "scanning"), scanning)) {
		set_problem(problem, "Navidrome did not say whether it is scanning");
		return FALSE;
	}
	return TRUE;
}

gboolean
axis_compat_navidrome_parse_user(
	const gchar  *data,
	gsize         length,
	gboolean     *admin,
	gchar       **problem
){
	g_autoptr(AxisJsonDoc) doc = NULL;
	const AxisJsonNode *response = response_of(data, length, &doc, problem);

	*admin = FALSE;
	if (response == NULL)
		return FALSE;
	if (!axis_json_get_boolean(axis_json_member(axis_json_member(response, "user"), "adminRole"), admin)) {
		set_problem(problem, "Navidrome did not say whether the user is an administrator");
		return FALSE;
	}
	return TRUE;
}

gboolean
axis_compat_navidrome_parse_token_info(
	const gchar  *data,
	gsize         length,
	gchar       **username,
	gchar       **problem
){
	g_autoptr(AxisJsonDoc) doc = NULL;
	const AxisJsonNode *response = response_of(data, length, &doc, problem);

	*username = NULL;
	if (response == NULL)
		return FALSE;
	*username = text_of(axis_json_member(axis_json_member(response, "tokenInfo"), "username"),
		AXIS_COMPAT_NAVIDROME_TEXT_CHARS);
	if (*username == NULL) {
		set_problem(problem, "Navidrome did not say whose API key it is");
		return FALSE;
	}
	return TRUE;
}

/* A number of at most six digits at *@p, which it passes. */
static gboolean
version_number(
	const gchar **p,
	guint        *number
){
	guint n = 0;
	guint digits = 0;

	while (g_ascii_isdigit(**p) && digits < 6) {
		n = n * 10 + (guint)(**p - '0');
		(*p)++;
		digits++;
	}
	*number = n;
	return digits > 0 && !g_ascii_isdigit(**p);
}

gboolean
axis_compat_navidrome_version_parse(
	const gchar *version,
	guint        numbers[3]
){
	const gchar *p = version;

	numbers[0] = numbers[1] = numbers[2] = 0;
	if (p == NULL)
		return FALSE;
	if (*p == 'v')
		p++;
	if (!version_number(&p, &numbers[0]) || *p != '.')
		return FALSE;
	p++;
	if (!version_number(&p, &numbers[1]))
		return FALSE;
	if (*p == '.') {
		p++;
		if (!version_number(&p, &numbers[2]))
			numbers[2] = 0;
	}
	return TRUE;
}

gboolean
axis_compat_navidrome_version_ok(
	const gchar *type,
	const gchar *version
){
	guint numbers[3];

	if (g_strcmp0(type, "navidrome") != 0 || !axis_compat_navidrome_version_parse(version, numbers))
		return FALSE;
	return numbers[0] > AXIS_COMPAT_NAVIDROME_MIN_MAJOR ||
		(numbers[0] == AXIS_COMPAT_NAVIDROME_MIN_MAJOR && numbers[1] >= AXIS_COMPAT_NAVIDROME_MIN_MINOR);
}

gboolean
axis_compat_navidrome_parse_extensions(
	const gchar                   *data,
	gsize                          length,
	AxisCompatNavidromeExtensions *extensions,
	gchar                        **problem
){
	g_autoptr(AxisJsonDoc) doc = NULL;
	const AxisJsonNode *response = response_of(data, length, &doc, problem);
	const AxisJsonNode *list;
	guint i;

	memset(extensions, 0, sizeof(*extensions));
	if (response == NULL)
		return FALSE;
	list = axis_json_member(response, "openSubsonicExtensions");
	for (i = 0; axis_json_type(list) == AXIS_JSON_ARRAY && i < axis_json_length(list) &&
	     i < AXIS_COMPAT_NAVIDROME_MAX_EXTENSIONS; i++) {
		const gchar *name = axis_json_string(axis_json_member(axis_json_element(list, i), "name"));

		if (g_strcmp0(name, "apiKeyAuthentication") == 0)
			extensions->api_key = TRUE;
		else if (g_strcmp0(name, "formPost") == 0)
			extensions->form_post = TRUE;
	}
	return TRUE;
}

gboolean
axis_compat_navidrome_error_is_credential(gint code)
{
	return code >= 40 && code <= 44;
}

gchar *
axis_compat_navidrome_error_text(gint code)
{
	if (axis_compat_navidrome_error_is_credential(code))
		return g_strdup("Navidrome refused the credential.");
	if (code == 50)
		return g_strdup("Navidrome says that this user may not do that: it needs a user that is an administrator.");
	if (code == 70)
		return g_strdup("Navidrome says that what was asked for is not there.");
	if (code > 0)
		return g_strdup_printf("Navidrome answered with an error (code %d).", code);
	return g_strdup("Navidrome answered with an error.");
}
