/*
 * axis-meta-oauth-parse.c - reading a sign-in's answers and the RateLimit
 * headers
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "meta/axis-meta-oauth-parse.h"

#include <string.h>

#include "probe/axis-probe-json.h"

/* ── Secrets ────────────────────────────────────────────────────── */

static void
wipe(gchar **text)
{
	if (*text == NULL)
		return;
	memset(*text, 0, strlen(*text));
	g_clear_pointer(text, g_free);
}

void
axis_meta_oauth_device_clear(AxisMetaOauthDevice *device)
{
	if (device == NULL)
		return;
	wipe(&device->device_code);
	g_clear_pointer(&device->user_code, g_free);
	g_clear_pointer(&device->verification_uri, g_free);
	g_clear_pointer(&device->verification_uri_complete, g_free);
	device->expires_in = 0;
	device->interval = 0;
}

void
axis_meta_oauth_tokens_clear(AxisMetaOauthTokens *tokens)
{
	if (tokens == NULL)
		return;
	wipe(&tokens->access_token);
	wipe(&tokens->refresh_token);
	tokens->expires_in = 0;
}

/* ── Values ─────────────────────────────────────────────────────── */

/* Printable ASCII without a space, a quote or a backslash, @min to @max
 * bytes: a code or a token as it may be sent again. */
static gchar *
secret_of(
	const AxisJsonNode *object,
	const gchar        *name,
	gsize               min,
	gsize               max
){
	const gchar *text = axis_json_string(axis_json_member(object, name));
	const gchar *p;
	gsize n;

	if (text == NULL)
		return NULL;
	n = strlen(text);
	if (n < min || n > max)
		return NULL;
	for (p = text; *p != '\0'; p++) {
		if ((guchar)*p <= 0x20 || (guchar)*p >= 0x7f || *p == '"' || *p == '\\')
			return NULL;
	}
	return g_strdup(text);
}

/* An https address of printable ASCII without a space, a quote, '<' or '>',
 * with a host. */
static gchar *
link_of(
	const AxisJsonNode *object,
	const gchar        *name
){
	const gchar *text = axis_json_string(axis_json_member(object, name));
	const gchar *p;

	if (text == NULL || strlen(text) > AXIS_META_OAUTH_MAX_LINK_BYTES || !g_str_has_prefix(text, "https://") ||
	    text[8] == '\0' || text[8] == '/')
		return NULL;
	for (p = text; *p != '\0'; p++) {
		if ((guchar)*p <= 0x20 || (guchar)*p >= 0x7f || strchr("\"'<>\\`", *p) != NULL)
			return NULL;
	}
	return g_strdup(text);
}

static gchar *
user_code_of(const AxisJsonNode *object)
{
	const gchar *text = axis_json_string(axis_json_member(object, "user_code"));
	const gchar *p;
	gsize n;

	if (text == NULL || (n = strlen(text)) == 0 || n > AXIS_META_OAUTH_MAX_USER_CODE)
		return NULL;
	for (p = text; *p != '\0'; p++) {
		if (!g_ascii_isdigit(*p) && !g_ascii_isupper(*p) && *p != '-')
			return NULL;
	}
	return g_strdup(text);
}

static gint
seconds_of(
	const AxisJsonNode *object,
	const gchar        *name,
	gint64              min,
	gint64              max,
	gint                fallback
){
	const AxisJsonNode *node = axis_json_member(object, name);
	gint64 value = 0;

	if (node == NULL)
		return fallback;
	if (!axis_json_get_integer(node, min, max, &value))
		return -1;
	return (gint)value;
}

static const AxisJsonNode *
root_object(
	AxisJsonDoc **doc,
	const gchar  *text,
	gsize         length
){
	const AxisJsonNode *root;

	*doc = text != NULL && length > 0 ? axis_json_parse(text, length, NULL) : NULL;
	if (*doc == NULL)
		return NULL;
	root = axis_json_doc_get_root(*doc);
	return axis_json_type(root) == AXIS_JSON_OBJECT ? root : NULL;
}

/* ── Answers ────────────────────────────────────────────────────── */

gboolean
axis_meta_oauth_parse_device(
	const gchar         *text,
	gsize                length,
	AxisMetaOauthDevice *device
){
	g_autoptr(AxisJsonDoc) doc = NULL;
	const AxisJsonNode *root = root_object(&doc, text, length);

	memset(device, 0, sizeof(*device));
	if (root == NULL)
		return FALSE;
	device->device_code = secret_of(root, "device_code", 1, AXIS_META_OAUTH_MAX_SECRET_BYTES);
	device->user_code = user_code_of(root);
	device->verification_uri = link_of(root, "verification_uri");
	if (axis_json_member(root, "verification_uri_complete") != NULL)
		device->verification_uri_complete = link_of(root, "verification_uri_complete");
	device->expires_in = seconds_of(root, "expires_in", 1, 86400, -1);
	device->interval = seconds_of(root, "interval", 1, 300, 5);
	if (device->device_code == NULL || device->user_code == NULL || device->verification_uri == NULL ||
	    device->expires_in < 1 || device->interval < 1) {
		axis_meta_oauth_device_clear(device);
		return FALSE;
	}
	return TRUE;
}

gboolean
axis_meta_oauth_parse_tokens(
	const gchar         *text,
	gsize                length,
	AxisMetaOauthTokens *tokens
){
	g_autoptr(AxisJsonDoc) doc = NULL;
	const AxisJsonNode *root = root_object(&doc, text, length);
	const AxisJsonNode *type;

	memset(tokens, 0, sizeof(*tokens));
	if (root == NULL)
		return FALSE;
	type = axis_json_member(root, "token_type");
	if (type != NULL && (axis_json_string(type) == NULL || g_ascii_strcasecmp(axis_json_string(type), "bearer") != 0))
		return FALSE;
	tokens->access_token = secret_of(root, "access_token", 8, AXIS_META_OAUTH_MAX_SECRET_BYTES);
	tokens->refresh_token = secret_of(root, "refresh_token", 8, AXIS_META_OAUTH_MAX_SECRET_BYTES);
	tokens->expires_in = seconds_of(root, "expires_in", 60, 31536000, 86400);
	if (tokens->access_token == NULL || tokens->refresh_token == NULL || tokens->expires_in < 60 ||
	    strcmp(tokens->access_token, tokens->refresh_token) == 0) {
		axis_meta_oauth_tokens_clear(tokens);
		return FALSE;
	}
	return TRUE;
}

static const struct
{
	const gchar        *code;
	AxisMetaOauthError  error;
} error_codes[] = {
	{ "authorization_pending", AXIS_META_OAUTH_ERROR_PENDING },
	{ "slow_down", AXIS_META_OAUTH_ERROR_SLOW_DOWN },
	{ "access_denied", AXIS_META_OAUTH_ERROR_DENIED },
	{ "expired_token", AXIS_META_OAUTH_ERROR_EXPIRED },
	{ "invalid_grant", AXIS_META_OAUTH_ERROR_INVALID_GRANT },
	{ "invalid_token", AXIS_META_OAUTH_ERROR_INVALID_TOKEN },
	{ "invalid_client", AXIS_META_OAUTH_ERROR_INVALID_CLIENT },
	{ "unauthorized_client", AXIS_META_OAUTH_ERROR_INVALID_CLIENT },
	{ "insufficient_scope", AXIS_META_OAUTH_ERROR_SCOPE },
	{ "invalid_scope", AXIS_META_OAUTH_ERROR_SCOPE },
	{ "request_exceeds_capacity", AXIS_META_OAUTH_ERROR_CAPACITY },
};

static AxisMetaOauthError
error_named(const gchar *code)
{
	guint i;

	if (code == NULL || code[0] == '\0')
		return AXIS_META_OAUTH_ERROR_NONE;
	for (i = 0; i < G_N_ELEMENTS(error_codes); i++) {
		if (strcmp(code, error_codes[i].code) == 0)
			return error_codes[i].error;
	}
	return AXIS_META_OAUTH_ERROR_OTHER;
}

/* The code after the first "error": in a body that is not whole JSON: a
 * word of lower-case letters and '_' in quotes. */
static AxisMetaOauthError
error_scanned(const gchar *text)
{
	const gchar *p = strstr(text, "\"error\"");
	gchar code[65];
	guint n = 0;

	/* Hardcover's own, in its list of errors (cut off after it). */
	if (p == NULL && strstr(text, "\"request_exceeds_capacity\"") != NULL)
		return AXIS_META_OAUTH_ERROR_CAPACITY;
	if (p == NULL)
		return AXIS_META_OAUTH_ERROR_NONE;
	p += 7;
	while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')
		p++;
	if (*p++ != ':')
		return AXIS_META_OAUTH_ERROR_NONE;
	while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')
		p++;
	if (*p++ != '"')
		return AXIS_META_OAUTH_ERROR_NONE;
	while (n < sizeof(code) - 1 && ((*p >= 'a' && *p <= 'z') || *p == '_'))
		code[n++] = *p++;
	code[n] = '\0';
	if (*p != '"' || n == 0)
		return AXIS_META_OAUTH_ERROR_OTHER;
	return error_named(code);
}

AxisMetaOauthError
axis_meta_oauth_error_of(const gchar *refusal)
{
	g_autoptr(AxisJsonDoc) doc = NULL;
	const AxisJsonNode *root;
	const AxisJsonNode *errors;
	const AxisJsonNode *first;

	if (refusal == NULL || refusal[0] == '\0')
		return AXIS_META_OAUTH_ERROR_NONE;
	root = root_object(&doc, refusal, strlen(refusal));
	if (root == NULL)
		return error_scanned(refusal);
	if (axis_json_member(root, "error") != NULL)
		return axis_json_string(axis_json_member(root, "error")) != NULL ?
			error_named(axis_json_string(axis_json_member(root, "error"))) : AXIS_META_OAUTH_ERROR_OTHER;
	errors = axis_json_member(root, "errors");
	if (axis_json_type(errors) != AXIS_JSON_ARRAY || axis_json_length(errors) == 0)
		return AXIS_META_OAUTH_ERROR_NONE;
	first = axis_json_element(errors, 0);
	/* Hardcover's errors are strings; a GraphQL error is an object whose
	 * extensions may name a code. */
	if (axis_json_type(first) == AXIS_JSON_STRING)
		return error_named(axis_json_string(first));
	return error_named(axis_json_string(axis_json_member(axis_json_member(first, "extensions"), "code")));
}

/* ── RateLimit headers ──────────────────────────────────────────── */

/* One item of a list: its name and its integer parameters q, w, burst, r
 * and t (-1 for each not given). */
typedef struct
{
	gchar  name[33];
	gint64 q;
	gint64 w;
	gint64 burst;
	gint64 r;
	gint64 t;
} Item;

static gboolean
read_item(
	const gchar *text,
	Item        *item
){
	g_auto(GStrv) params = NULL;
	const gchar *p = text;
	guint n = 0;
	guint i;

	item->name[0] = '\0';
	item->q = item->w = item->burst = item->r = item->t = -1;
	while (*p == ' ' || *p == '\t')
		p++;
	if (*p == '"') {
		p++;
		while (*p != '"' && *p != '\0' && n < sizeof(item->name) - 1)
			item->name[n++] = *p++;
		if (*p != '"')
			return FALSE;
		p++;
	} else {
		while ((g_ascii_isalnum(*p) || strchr("_-.*", *p) != NULL) && *p != '\0' && n < sizeof(item->name) - 1)
			item->name[n++] = *p++;
	}
	item->name[n] = '\0';
	if (n == 0)
		return FALSE;
	params = g_strsplit(p, ";", 16);
	for (i = 0; params[i] != NULL; i++) {
		gchar *param = g_strstrip(params[i]);
		gchar *equals = strchr(param, '=');
		gint64 *slot = NULL;
		gchar *end = NULL;
		guint64 value;

		if (i == 0) {
			/* What follows the name before its first ';': nothing. */
			if (param[0] != '\0')
				return FALSE;
			continue;
		}
		if (equals == NULL)
			continue;
		*equals = '\0';
		if (strcmp(param, "q") == 0)
			slot = &item->q;
		else if (strcmp(param, "w") == 0)
			slot = &item->w;
		else if (strcmp(param, "burst") == 0)
			slot = &item->burst;
		else if (strcmp(param, "r") == 0)
			slot = &item->r;
		else if (strcmp(param, "t") == 0)
			slot = &item->t;
		if (slot == NULL)
			continue;
		if (!g_ascii_isdigit(equals[1]) || strlen(equals + 1) > 12)
			return FALSE;
		value = g_ascii_strtoull(equals + 1, &end, 10);
		if (end == NULL || *end != '\0')
			return FALSE;
		*slot = (gint64)value;
	}
	return TRUE;
}

/* The items of a header, at most 8. */
static guint
read_items(
	const gchar *header,
	Item        *items,
	guint        max
){
	g_auto(GStrv) parts = NULL;
	guint n = 0;
	guint i;

	if (header == NULL || strlen(header) > 1024)
		return 0;
	parts = g_strsplit(header, ",", (gint)max + 1);
	for (i = 0; parts[i] != NULL && n < max; i++) {
		if (read_item(parts[i], &items[n]))
			n++;
	}
	return n;
}

gboolean
axis_meta_ratelimit_parse(
	const gchar       *policy,
	const gchar       *ratelimit,
	AxisMetaRatelimit *limits
){
	Item policies[8];
	Item states[8];
	guint n_policies = read_items(policy, policies, G_N_ELEMENTS(policies));
	guint n_states = read_items(ratelimit, states, G_N_ELEMENTS(states));
	const gchar *day_name = NULL;
	const gchar *plan_name = NULL;
	gboolean any = FALSE;
	guint i;

	limits->day_limit = limits->day_remaining = limits->day_reset_s = -1;
	limits->minute_limit = limits->minute_window_s = limits->burst = -1;
	limits->minute_remaining = limits->minute_reset_s = -1;
	for (i = 0; i < n_policies; i++) {
		gboolean daily = policies[i].w == 86400 || (policies[i].w < 0 && strcmp(policies[i].name, "daily") == 0);

		if (daily && day_name == NULL) {
			day_name = policies[i].name;
			limits->day_limit = policies[i].q;
			any = any || policies[i].q >= 0;
		} else if (!daily && plan_name == NULL && policies[i].w > 0) {
			plan_name = policies[i].name;
			limits->minute_limit = policies[i].q;
			limits->minute_window_s = policies[i].w;
			limits->burst = policies[i].burst;
			any = TRUE;
		}
	}
	for (i = 0; i < n_states; i++) {
		gboolean daily = day_name != NULL ? strcmp(states[i].name, day_name) == 0 :
			strcmp(states[i].name, "daily") == 0;

		if (daily) {
			limits->day_remaining = states[i].r;
			limits->day_reset_s = states[i].t;
			any = any || states[i].r >= 0;
		} else if (plan_name != NULL ? strcmp(states[i].name, plan_name) == 0 : limits->minute_remaining < 0) {
			limits->minute_remaining = states[i].r;
			limits->minute_reset_s = states[i].t;
			any = any || states[i].r >= 0;
		}
	}
	return any;
}
